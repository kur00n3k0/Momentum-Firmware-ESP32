/**
 * lib/nfc/nfc.c for the PN532
 *
 * The protocols of lib/nfc make their frames themselves, with CRC and for Mifare Classic with
 * encrypted parity bits. The PN532 has commands for complete transactions, but can also just
 * exchange a frame, with these parts switched off in the registers of its radio.
 *
 * Differences to the ST25R3916 of the Flipper:
 *  - Only ISO14443A. With other technologies the poller never gets an answer. ISO15693 is
 *    impossible, type B and FeliCa would need a card to test with.
 *  - A frame takes some milliseconds instead of microseconds. The guard times between frames
 *    are kept without any effort.
 *  - The target mode is limited, see the second half.
 */
#include <lib/nfc/nfc.h>
#include <lib/nfc/helpers/iso14443_crc.h>

#include <furi.h>
#include <furi_hal_nfc.h>
#include <pn532.h>

#define TAG "Nfc"

#define NFC_BUFFER_SIZE (256)

/* Bits in the registers */
#define MODE_DETECTOR_OFF         (0x04)
#define TX_AUTO_FORCE_100_ASK     (0x40)
#define MANUAL_RCV_PARITY_DISABLE (0x10)
#define CONTROL_INITIATOR         (0x10)
#define CONTROL_RX_LAST_BITS      (0x07)

#define STATUS_MASK (0x3F)

/* The time the chip waits for a card is 100 us * 2^(n-1) */
#define TIMEOUT_CODE_MIN (4)
#define TIMEOUT_CODE_MAX (16)

/* In milliseconds, on top of the time for the card */
#define HOST_TIMEOUT (100)

typedef enum {
    NfcStateIdle,
    NfcStateConfigured,
    NfcStateRunning,
} NfcState;

struct Nfc {
    NfcState state;
    NfcMode mode;
    NfcTech tech;
    bool chip_ready;
    uint32_t guard_time_us;

    NfcEventCallback callback;
    void* context;
    FuriThread* worker_thread;

    uint8_t tx_buffer[NFC_BUFFER_SIZE];
    uint8_t rx_buffer[NFC_BUFFER_SIZE];

    /* What the chip is set to */
    uint8_t manual_rcv;
    uint8_t tx_last_bits;
    uint8_t timeout_code;

    /* Listener */
    volatile bool abort;
    uint8_t uid[10];
    uint8_t uid_len;
    uint8_t atqa[2];
    uint8_t sak;
};

static bool nfc_in_use;

/* Poller */

static bool nfc_poller_setup(Nfc* instance) {
    uint8_t tx_auto;
    uint8_t control;
    if(!pn532_read_register(Pn532RegisterTxAuto, &tx_auto) ||
       !pn532_read_register(Pn532RegisterControl, &control) ||
       !pn532_read_register(Pn532RegisterManualRcv, &instance->manual_rcv)) {
        return false;
    }
    instance->manual_rcv &= ~MANUAL_RCV_PARITY_DISABLE;
    instance->tx_last_bits = 0;
    instance->timeout_code = 0;

    /* ISO14443A with 106 kBit/s, no CRC */
    const Pn532RegisterValue registers[] = {
        {Pn532RegisterTxMode, 0x00},
        {Pn532RegisterRxMode, 0x00},
        {Pn532RegisterTxAuto, tx_auto | TX_AUTO_FORCE_100_ASK},
        {Pn532RegisterControl, control | CONTROL_INITIATOR},
        {Pn532RegisterManualRcv, instance->manual_rcv},
        {Pn532RegisterBitFraming, 0x00},
    };
    return pn532_write_registers(registers, COUNT_OF(registers)) && pn532_set_field(true);
}

static bool nfc_poller_set_timeout(Nfc* instance, uint32_t fwt_fc) {
    const uint32_t time_us = (uint64_t)fwt_fc * 100 / 1356;
    uint8_t code = TIMEOUT_CODE_MIN;
    while(code < TIMEOUT_CODE_MAX && (100UL << (code - 1)) < time_us) {
        code++;
    }
    if(code == instance->timeout_code) return true;
    const uint8_t data[] = {0x02, 0x00, 0x0B, code};
    if(!pn532_command(
           Pn532CommandRfConfiguration, data, sizeof(data), NULL, NULL, HOST_TIMEOUT)) {
        return false;
    }
    instance->timeout_code = code;
    return true;
}

static bool nfc_poller_set_framing(Nfc* instance, uint8_t last_bits, bool own_parity) {
    Pn532RegisterValue registers[2];
    size_t count = 0;
    const uint8_t manual_rcv = (instance->manual_rcv & ~MANUAL_RCV_PARITY_DISABLE) |
                               (own_parity ? MANUAL_RCV_PARITY_DISABLE : 0);
    if(manual_rcv != instance->manual_rcv) {
        registers[count++] = (Pn532RegisterValue){Pn532RegisterManualRcv, manual_rcv};
    }
    if(last_bits != instance->tx_last_bits) {
        registers[count++] = (Pn532RegisterValue){Pn532RegisterBitFraming, last_bits};
    }
    if(count && !pn532_write_registers(registers, count)) return false;
    instance->manual_rcv = manual_rcv;
    instance->tx_last_bits = last_bits;
    return true;
}

/** Bits in the received frame. The chip only tells the number of bytes. */
static bool nfc_poller_get_rx_bits(size_t bytes, bool own_parity, size_t* bits) {
    if(own_parity) {
        /* There is only one possible number of complete bytes with parity */
        *bits = bytes * 8 / 9 * 9;
        if(*bits > (bytes - 1) * 8) return true;
    } else if(bytes > 1) {
        *bits = bytes * 8;
        return true;
    }
    /* Short answers like ACK */
    uint8_t control;
    if(!pn532_read_register(Pn532RegisterControl, &control)) return false;
    const uint8_t last_bits = control & CONTROL_RX_LAST_BITS;
    *bits = bytes * 8 - (last_bits ? 8 - last_bits : 0);
    return true;
}

/** Send instance->tx_buffer and receive to instance->rx_buffer */
static NfcError nfc_poller_exchange_frame(
    Nfc* instance,
    size_t tx_bits,
    size_t* rx_bits,
    uint32_t fwt,
    bool own_parity) {
    if(!instance->chip_ready || instance->tech != NfcTechIso14443a) {
        furi_delay_ms(1);
        return NfcErrorTimeout;
    }

    const size_t tx_size = (tx_bits + 7) / 8;
    if(tx_size == 0 || tx_size > PN532_DATA_MAX) return NfcErrorInternal;
    if(!nfc_poller_set_timeout(instance, fwt) ||
       !nfc_poller_set_framing(instance, tx_bits % 8, own_parity)) {
        return NfcErrorInternal;
    }

    size_t rx_size = sizeof(instance->rx_buffer);
    if(!pn532_command(
           Pn532CommandInCommunicateThru,
           instance->tx_buffer,
           tx_size,
           instance->rx_buffer,
           &rx_size,
           (100UL << (instance->timeout_code - 1)) / 1000 + HOST_TIMEOUT) ||
       rx_size == 0) {
        return NfcErrorInternal;
    }

    const uint8_t status = instance->rx_buffer[0] & STATUS_MASK;
    if(status == Pn532StatusTimeout) return NfcErrorTimeout;
    if(status != Pn532StatusOk) {
        FURI_LOG_D(TAG, "Status %02X", status);
        return NfcErrorDataFormat;
    }
    rx_size--;
    if(rx_size == 0) return NfcErrorTimeout;
    memmove(instance->rx_buffer, instance->rx_buffer + 1, rx_size);
    return nfc_poller_get_rx_bits(rx_size, own_parity, rx_bits) ? NfcErrorNone :
                                                                   NfcErrorInternal;
}

/** Beginning of a frame for the log */
static const char* nfc_frame_to_text(char text[3 * 12 + 1], const uint8_t* data, size_t bits) {
    text[0] = '\0';
    const size_t bytes = MIN((bits + 7) / 8, 12u);
    for(size_t i = 0; i < bytes; i++) {
        snprintf(text + 3 * i, 4, " %02X", data[i]);
    }
    return text;
}

static NfcError nfc_poller_exchange(
    Nfc* instance,
    size_t tx_bits,
    size_t* rx_bits,
    uint32_t fwt,
    bool own_parity) {
    *rx_bits = 0;
    const NfcError error = nfc_poller_exchange_frame(instance, tx_bits, rx_bits, fwt, own_parity);
    if(furi_log_get_level() >= FuriLogLevelTrace) {
        char tx[3 * 12 + 1];
        char rx[3 * 12 + 1];
        FURI_LOG_T(
            TAG,
            "%zu:%s -> %zu:%s, error %d",
            tx_bits,
            nfc_frame_to_text(tx, instance->tx_buffer, tx_bits),
            *rx_bits,
            nfc_frame_to_text(rx, instance->rx_buffer, *rx_bits),
            error);
    }
    return error;
}

NfcError
    nfc_poller_trx(Nfc* instance, const BitBuffer* tx_buffer, BitBuffer* rx_buffer, uint32_t fwt) {
    furi_check(instance);
    furi_check(tx_buffer);
    furi_check(rx_buffer);
    furi_check(instance->state == NfcStateRunning);

    size_t rx_bits;
    bit_buffer_write_bytes(tx_buffer, instance->tx_buffer, sizeof(instance->tx_buffer));
    const NfcError error =
        nfc_poller_exchange(instance, bit_buffer_get_size(tx_buffer), &rx_bits, fwt, false);
    if(error == NfcErrorNone) bit_buffer_copy_bits(rx_buffer, instance->rx_buffer, rx_bits);
    return error;
}

NfcError nfc_iso14443a_poller_trx_short_frame(
    Nfc* instance,
    NfcIso14443aShortFrame frame,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    furi_check(instance);
    furi_check(rx_buffer);
    furi_check(instance->state == NfcStateRunning);

    size_t rx_bits;
    /* As on the Flipper: the protocols want WUPA with "SensReq", it also wakes halted cards */
    instance->tx_buffer[0] = frame == NfcIso14443aShortFrameAllReqa ? 0x26 : 0x52;
    const NfcError error = nfc_poller_exchange(instance, 7, &rx_bits, fwt, false);
    if(error == NfcErrorNone) bit_buffer_copy_bits(rx_buffer, instance->rx_buffer, rx_bits);
    return error;
}

NfcError nfc_iso14443a_poller_trx_sdd_frame(
    Nfc* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    return nfc_poller_trx(instance, tx_buffer, rx_buffer, fwt);
}

NfcError nfc_iso14443a_poller_trx_custom_parity(
    Nfc* instance,
    const BitBuffer* tx_buffer,
    BitBuffer* rx_buffer,
    uint32_t fwt) {
    furi_check(instance);
    furi_check(tx_buffer);
    furi_check(rx_buffer);
    furi_check(instance->state == NfcStateRunning);

    size_t tx_bits;
    size_t rx_bits;
    bit_buffer_write_bytes_with_parity(
        tx_buffer, instance->tx_buffer, sizeof(instance->tx_buffer), &tx_bits);
    const NfcError error = nfc_poller_exchange(instance, tx_bits, &rx_bits, fwt, true);
    if(error != NfcErrorNone) return error;
    if(rx_bits >= 9 && rx_bits % 9 != 0) return NfcErrorDataFormat;
    bit_buffer_copy_bytes_with_parity(rx_buffer, instance->rx_buffer, rx_bits);
    return NfcErrorNone;
}

static int32_t nfc_worker_poller(void* context) {
    Nfc* instance = context;
    const bool supported = instance->chip_ready && instance->tech == NfcTechIso14443a;

    NfcCommand command = NfcCommandReset;
    while(command != NfcCommandStop) {
        if(command == NfcCommandReset) {
            if(supported) {
                /* Off first, the card may have to forget its state */
                pn532_set_field(false);
                furi_delay_ms(10);
                if(!nfc_poller_setup(instance)) FURI_LOG_E(TAG, "Setup failed");
            }
            furi_delay_us(instance->guard_time_us);
        }
        command = instance->callback(
            (NfcEvent){.type = NfcEventTypePollerReady}, instance->context);
    }

    if(supported) pn532_set_field(false);
    /* Time for the card to lose its power */
    furi_delay_ms(10);
    return 0;
}

/* Listener
 *
 * The chip answers the selection itself and only hands over the frames after it. This has limits:
 *  - The UID always has four bytes and starts with 08, only the other three can be set.
 *  - It adds and checks parity and CRC itself, so there is no Mifare Classic, and no answers of
 *    four bits. A reader takes a missing NAK as an error as well, but writing to an emulated tag
 *    fails without the ACK.
 */

#define TARGET_PASSIVE_ONLY (0x01)

/* Bit in the first byte of ATQA for the longer UID, that the chip does not have */
#define ATQA_UID_SIZE_MASK (0xC0)

/* The chip shall not answer RATS or handle blocks of ISO14443-4 itself */
#define PARAMETERS_NONE (0x00)

static size_t nfc_target_params(const Nfc* instance, uint8_t params[37]) {
    memset(params, 0, 37);
    params[0] = TARGET_PASSIVE_ONLY;
    params[1] = instance->atqa[0] & ~ATQA_UID_SIZE_MASK;
    params[2] = instance->atqa[1];
    if(instance->uid_len >= 3) memcpy(&params[3], &instance->uid[instance->uid_len - 3], 3);
    params[6] = instance->sak;
    /* The rest is for FeliCa and NFC-DEP */
    return 37;
}

/** Hand a received frame to the protocol, with the CRC that the chip removed */
static NfcCommand
    nfc_listener_frame(Nfc* instance, BitBuffer* buffer, const uint8_t* data, size_t size) {
    if(size == 0 || size > NFC_BUFFER_SIZE - ISO14443_CRC_SIZE) return NfcCommandContinue;
    bit_buffer_copy_bytes(buffer, data, size);
    iso14443_crc_append(Iso14443CrcTypeA, buffer);
    if(furi_log_get_level() >= FuriLogLevelTrace) {
        char text[3 * 12 + 1];
        FURI_LOG_T(TAG, "Reader %zu:%s", size, nfc_frame_to_text(text, data, size * 8));
    }
    return instance->callback(
        (NfcEvent){.type = NfcEventTypeRxEnd, .data.buffer = buffer}, instance->context);
}

static void nfc_listener_event(Nfc* instance, NfcEventType type) {
    instance->callback((NfcEvent){.type = type}, instance->context);
}

/** From the selection by a reader until it goes away or lets the card sleep
 *
 * @return false to stop
 */
static bool nfc_listener_session(Nfc* instance, BitBuffer* buffer) {
    uint8_t params[37];
    const size_t params_size = nfc_target_params(instance, params);
    size_t size = sizeof(instance->rx_buffer);
    if(!pn532_command(
           Pn532CommandTgInitAsTarget,
           params,
           params_size,
           instance->rx_buffer,
           &size,
           FuriWaitForever) ||
       size < 1) {
        /* Also when aborted. Does not matter for the reader. */
        furi_delay_ms(1);
        return true;
    }

    nfc_listener_event(instance, NfcEventTypeFieldOn);
    nfc_listener_event(instance, NfcEventTypeListenerActivated);
    /* The first byte has the bit rate, or the status */
    NfcCommand command = nfc_listener_frame(instance, buffer, instance->rx_buffer + 1, size - 1);
    while(command == NfcCommandContinue || command == NfcCommandReset) {
        if(instance->abort) return true;
        size = sizeof(instance->rx_buffer);
        if(!pn532_command(
               Pn532CommandTgGetInitiatorCommand,
               NULL,
               0,
               instance->rx_buffer,
               &size,
               FuriWaitForever) ||
           size < 1) {
            break;
        }
        const uint8_t status = instance->rx_buffer[0] & STATUS_MASK;
        if(status != Pn532StatusOk) {
            FURI_LOG_D(TAG, "Reader left, status %02X", status);
            break;
        }
        command = nfc_listener_frame(instance, buffer, instance->rx_buffer + 1, size - 1);
    }
    if(command == NfcCommandStop) return false;
    if(command != NfcCommandSleep) nfc_listener_event(instance, NfcEventTypeFieldOff);
    return true;
}

static int32_t nfc_worker_listener(void* context) {
    Nfc* instance = context;
    BitBuffer* buffer = bit_buffer_alloc(NFC_BUFFER_SIZE);

    bool supported = instance->chip_ready && instance->tech == NfcTechIso14443a;
    if(supported) {
        const uint8_t parameters = PARAMETERS_NONE;
        uint8_t mode;
        supported = pn532_command(
                        Pn532CommandSetParameters,
                        &parameters,
                        sizeof(parameters),
                        NULL,
                        NULL,
                        HOST_TIMEOUT) &&
                    pn532_read_register(Pn532RegisterMode, &mode);
        if(supported) {
            /* Otherwise the chip also answers to FeliCa readers, and a phone takes it for such a
             * card */
            const Pn532RegisterValue value = {Pn532RegisterMode, mode | MODE_DETECTOR_OFF};
            supported = pn532_write_registers(&value, 1);
        }
        if(!supported) FURI_LOG_E(TAG, "Setup failed");
    }

    bool running = true;
    while(running && !instance->abort) {
        if(supported) {
            running = nfc_listener_session(instance, buffer);
        } else {
            furi_delay_ms(10);
        }
    }
    if(running) nfc_listener_event(instance, NfcEventTypeUserAbort);

    bit_buffer_free(buffer);
    return 0;
}

NfcError nfc_listener_tx(Nfc* instance, const BitBuffer* tx_buffer) {
    furi_check(instance);
    furi_check(tx_buffer);

    const size_t bits = bit_buffer_get_size(tx_buffer);
    if(bits % 8 != 0 || bits <= ISO14443_CRC_SIZE * 8) return NfcErrorInternal;
    /* The chip adds the CRC */
    const size_t size = bits / 8 - ISO14443_CRC_SIZE;
    if(size > PN532_DATA_MAX) return NfcErrorInternal;

    uint8_t status;
    size_t status_size = sizeof(status);
    if(!pn532_command(
           Pn532CommandTgResponseToInitiator,
           bit_buffer_get_data(tx_buffer),
           size,
           &status,
           &status_size,
           HOST_TIMEOUT) ||
       status_size != 1) {
        return NfcErrorInternal;
    }
    if(furi_log_get_level() >= FuriLogLevelTrace) {
        char text[3 * 12 + 1];
        FURI_LOG_T(
            TAG,
            "Answer %zu:%s, status %02X",
            size,
            nfc_frame_to_text(text, bit_buffer_get_data(tx_buffer), size * 8),
            status);
    }
    return (status & STATUS_MASK) == Pn532StatusOk ? NfcErrorNone : NfcErrorInternal;
}

NfcError nfc_iso14443a_listener_tx_custom_parity(Nfc* instance, const BitBuffer* tx_buffer) {
    furi_check(instance);
    furi_check(tx_buffer);
    return NfcErrorInternal;
}

NfcError nfc_iso14443a_listener_set_col_res_data(
    Nfc* instance,
    uint8_t* uid,
    uint8_t uid_len,
    uint8_t* atqa,
    uint8_t sak) {
    furi_check(instance);
    furi_check(uid_len <= sizeof(instance->uid));
    memcpy(instance->uid, uid, uid_len);
    instance->uid_len = uid_len;
    memcpy(instance->atqa, atqa, sizeof(instance->atqa));
    instance->sak = sak;
    return NfcErrorNone;
}

NfcError nfc_iso15693_listener_tx_sof(Nfc* instance) {
    furi_check(instance);
    return NfcErrorInternal;
}

NfcError nfc_felica_listener_set_sensf_res_data(
    Nfc* instance,
    const uint8_t* idm,
    const uint8_t idm_len,
    const uint8_t* pmm,
    const uint8_t pmm_len,
    const uint16_t sys_code) {
    furi_check(instance);
    UNUSED(idm);
    UNUSED(idm_len);
    UNUSED(pmm);
    UNUSED(pmm_len);
    UNUSED(sys_code);
    return NfcErrorInternal;
}

void nfc_felica_listener_timer_anticol_start(Nfc* instance, uint8_t target_time_slot) {
    furi_check(instance);
    UNUSED(target_time_slot);
}

void nfc_felica_listener_timer_anticol_stop(Nfc* instance) {
    furi_check(instance);
}

/* Common part */

static void nfc_restart_chip(Nfc* instance) {
    pn532_stop();
    instance->chip_ready = pn532_start();
    if(!instance->chip_ready) FURI_LOG_E(TAG, "No answer from the PN532");
}

Nfc* nfc_alloc(void) {
    FURI_CRITICAL_ENTER();
    const bool available = !nfc_in_use;
    nfc_in_use = true;
    FURI_CRITICAL_EXIT();
    furi_check(available);

    Nfc* instance = malloc(sizeof(Nfc));
    instance->worker_thread = furi_thread_alloc();
    furi_thread_set_name(instance->worker_thread, "NfcWorker");
    furi_thread_set_context(instance->worker_thread, instance);
    furi_thread_set_priority(instance->worker_thread, FuriThreadPriorityHighest);
    furi_thread_set_stack_size(instance->worker_thread, 8 * 1024);

    nfc_restart_chip(instance);
    return instance;
}

void nfc_free(Nfc* instance) {
    furi_check(instance);
    furi_check(instance->state != NfcStateRunning);
    pn532_stop();
    furi_thread_free(instance->worker_thread);
    free(instance);
    nfc_in_use = false;
}

void nfc_config(Nfc* instance, NfcMode mode, NfcTech tech) {
    furi_check(instance);
    furi_check(mode < NfcModeNum);
    furi_check(tech < NfcTechNum);
    furi_check(instance->state == NfcStateIdle);
    instance->mode = mode;
    instance->tech = tech;
    instance->state = NfcStateConfigured;
}

void nfc_start(Nfc* instance, NfcEventCallback callback, void* context) {
    furi_check(instance);
    furi_check(callback);
    furi_check(instance->state == NfcStateConfigured);

    instance->callback = callback;
    instance->context = context;
    instance->abort = false;
    /* Without the changes of the other mode */
    if(instance->mode == NfcModeListener) nfc_restart_chip(instance);
    instance->state = NfcStateRunning;
    furi_thread_set_callback(
        instance->worker_thread,
        instance->mode == NfcModePoller ? nfc_worker_poller : nfc_worker_listener);
    furi_thread_start(instance->worker_thread);
}

void nfc_stop(Nfc* instance) {
    furi_check(instance);
    furi_check(instance->state == NfcStateRunning);

    if(instance->mode == NfcModeListener) {
        instance->abort = true;
        pn532_abort();
    }
    furi_thread_join(instance->worker_thread);
    if(instance->mode == NfcModeListener) nfc_restart_chip(instance);
    instance->state = NfcStateIdle;
}

void nfc_set_guard_time_us(Nfc* instance, uint32_t guard_time_us) {
    furi_check(instance);
    instance->guard_time_us = guard_time_us;
}

/* The times between frames are always longer than these */

void nfc_set_fdt_poll_fc(Nfc* instance, uint32_t fdt_poll_fc) {
    furi_check(instance);
    UNUSED(fdt_poll_fc);
}

void nfc_set_fdt_listen_fc(Nfc* instance, uint32_t fdt_listen_fc) {
    furi_check(instance);
    UNUSED(fdt_listen_fc);
}

void nfc_set_mask_receive_time_fc(Nfc* instance, uint32_t mask_rx_time_fc) {
    furi_check(instance);
    UNUSED(mask_rx_time_fc);
}

void nfc_set_fdt_poll_poll_us(Nfc* instance, uint32_t fdt_poll_poll_us) {
    furi_check(instance);
    UNUSED(fdt_poll_poll_us);
}

/* What the application uses of the hardware layer directly: a check at the start, and the test
 * that only switches the field on */

FuriHalNfcError furi_hal_nfc_is_hal_ready(void) {
    if(nfc_in_use) return FuriHalNfcErrorBusy;
    const bool ready = pn532_start();
    pn532_stop();
    return ready ? FuriHalNfcErrorNone : FuriHalNfcErrorCommunication;
}

FuriHalNfcError furi_hal_nfc_low_power_mode_start(void) {
    pn532_stop();
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_low_power_mode_stop(void) {
    return pn532_start() ? FuriHalNfcErrorNone : FuriHalNfcErrorCommunication;
}

FuriHalNfcError furi_hal_nfc_poller_field_on(void) {
    return pn532_set_field(true) ? FuriHalNfcErrorNone : FuriHalNfcErrorCommunication;
}
