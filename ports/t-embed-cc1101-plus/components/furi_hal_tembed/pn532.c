/* Frames as in the user manual UM0701-02 of NXP, chapter 6.2 */
#include "pn532.h"

#include <board_pins.h>
#include <furi.h>
#include <furi_hal_gpio.h>
#include <furi_hal_i2c.h>
#include <furi_hal_resources.h>

#define TAG "Pn532"

#define PN532_ADDRESS (BOARD_I2C_ADDR_PN532 << 1)
#define PN532_BUS     (&furi_hal_i2c_handle_external)

#define FRAME_TO_CHIP   (0xD4)
#define FRAME_FROM_CHIP (0xD5)
/* 00 00 FF LEN LCS, TFI and command code. DCS 00 */
#define FRAME_HEADER  (5)
#define FRAME_PREFIX  (FRAME_HEADER + 2)
#define FRAME_POSTFIX (2)

/* Read at once. Most answers fit, longer ones are requested again. */
#define FIRST_READ (32)

/* In milliseconds */
#define BUS_TIMEOUT     (20)
#define ACK_TIMEOUT     (20)
#define COMMAND_TIMEOUT (100)
#define START_TIME      (5)

#define WRITE_ATTEMPTS (10)

#define FLAG_IRQ   (1UL << 0)
#define FLAG_ABORT (1UL << 1)

static const uint8_t frame_ack[] = {0x00, 0x00, 0xFF, 0x00, 0xFF, 0x00};
static const uint8_t frame_nack[] = {0x00, 0x00, 0xFF, 0xFF, 0x00, 0x00};

static struct {
    FuriEventFlag* events;
    uint8_t buffer[1 + FRAME_PREFIX + PN532_DATA_MAX + FRAME_POSTFIX];
} pn532;

static void pn532_irq(void* context) {
    UNUSED(context);
    furi_event_flag_set(pn532.events, FLAG_IRQ);
}

/** The chip ignores its address while it wakes up and right after it accepted a command */
static bool pn532_write(const uint8_t* data, size_t size) {
    for(size_t i = 0; i < WRITE_ATTEMPTS; i++) {
        if(i) furi_delay_ms(1);
        furi_hal_i2c_acquire(PN532_BUS);
        const bool success = furi_hal_i2c_tx(PN532_BUS, PN532_ADDRESS, data, size, BUS_TIMEOUT);
        furi_hal_i2c_release(PN532_BUS);
        if(success) return true;
    }
    return false;
}

/** Wait until the chip has something to read */
static bool pn532_wait(uint32_t timeout, bool abortable) {
    const uint32_t start = furi_get_tick();
    while(furi_hal_gpio_read(&gpio_nfc_irq)) {
        const uint32_t elapsed = furi_get_tick() - start;
        if(timeout != FuriWaitForever && elapsed >= timeout) return false;
        const uint32_t flags = furi_event_flag_wait(
            pn532.events,
            FLAG_IRQ | (abortable ? FLAG_ABORT : 0),
            FuriFlagWaitAny,
            timeout == FuriWaitForever ? FuriWaitForever : timeout - elapsed);
        /* The result has all flags, not only those that were waited for */
        if(abortable && !(flags & FuriFlagError) && (flags & FLAG_ABORT)) return false;
    }
    return true;
}

/** Wait for a frame and read it
 *
 * @return the bytes after the status byte, or NULL
 */
static const uint8_t* pn532_read(size_t size, uint32_t timeout, bool abortable) {
    /* The IRQ pin can still be active from the frame before, then there is nothing to read */
    for(size_t i = 0; i < 5; i++) {
        if(!pn532_wait(timeout, abortable)) return NULL;
        furi_event_flag_clear(pn532.events, FLAG_IRQ);
        furi_hal_i2c_acquire(PN532_BUS);
        const bool success =
            furi_hal_i2c_rx(PN532_BUS, PN532_ADDRESS, pn532.buffer, size + 1, BUS_TIMEOUT);
        furi_hal_i2c_release(PN532_BUS);
        if(!success) return NULL;
        if(pn532.buffer[0] & 1) return pn532.buffer + 1;
    }
    return NULL;
}

static bool pn532_send(uint8_t command, const uint8_t* data, size_t size) {
    const uint8_t length = size + 2;
    uint8_t* frame = pn532.buffer;
    uint8_t sum = FRAME_TO_CHIP + command;
    frame[0] = 0x00;
    frame[1] = 0x00;
    frame[2] = 0xFF;
    frame[3] = length;
    frame[4] = -length;
    frame[5] = FRAME_TO_CHIP;
    frame[6] = command;
    for(size_t i = 0; i < size; i++) {
        frame[FRAME_PREFIX + i] = data[i];
        sum += data[i];
    }
    frame[FRAME_PREFIX + size] = -sum;
    frame[FRAME_PREFIX + size + 1] = 0x00;
    furi_event_flag_clear(pn532.events, FLAG_IRQ);
    if(!pn532_write(frame, FRAME_PREFIX + size + FRAME_POSTFIX)) return false;

    const uint8_t* ack = pn532_read(sizeof(frame_ack), ACK_TIMEOUT, false);
    return ack && memcmp(ack, frame_ack, sizeof(frame_ack)) == 0;
}

static bool
    pn532_parse(const uint8_t* frame, uint8_t command, uint8_t* data, size_t* size) {
    if(frame[0] != 0x00 || frame[1] != 0x00 || frame[2] != 0xFF) return false;
    const uint8_t length = frame[3];
    if((uint8_t)(length + frame[4]) != 0 || length < 2) return false;

    const size_t total = FRAME_HEADER + length + 1;
    if(total > FIRST_READ) {
        /* The rest is lost at the end of the transfer, ask for a repetition */
        if(!pn532_write(frame_nack, sizeof(frame_nack))) return false;
        frame = pn532_read(total, ACK_TIMEOUT, false);
        if(!frame || frame[3] != length) return false;
    }

    uint8_t sum = 0;
    for(size_t i = 0; i < length + 1u; i++) {
        sum += frame[FRAME_HEADER + i];
    }
    if(sum != 0 || frame[5] != FRAME_FROM_CHIP || frame[6] != command + 1) return false;

    const size_t received = length - 2;
    if(size) {
        if(received > *size) return false;
        if(data) memcpy(data, frame + FRAME_PREFIX, received);
        *size = received;
    }
    return true;
}

bool pn532_command(
    uint8_t command,
    const uint8_t* tx,
    size_t tx_size,
    uint8_t* rx,
    size_t* rx_size,
    uint32_t timeout) {
    furi_check(tx_size <= PN532_DATA_MAX);

    if(!pn532_send(command, tx, tx_size)) {
        FURI_LOG_W(TAG, "Command %02X not accepted", command);
        return false;
    }
    const uint8_t* frame = pn532_read(FIRST_READ, timeout, true);
    if(!frame) {
        /* An ACK from the host ends the command */
        pn532_write(frame_ack, sizeof(frame_ack));
        furi_delay_ms(1);
        return false;
    }
    if(!pn532_parse(frame, command, rx, rx_size)) {
        FURI_LOG_W(TAG, "Invalid answer to command %02X", command);
        return false;
    }
    return true;
}

void pn532_abort(void) {
    furi_event_flag_set(pn532.events, FLAG_ABORT);
}

bool pn532_write_registers(const Pn532RegisterValue* registers, size_t count) {
    uint8_t data[3 * 8];
    furi_check(count <= sizeof(data) / 3);
    for(size_t i = 0; i < count; i++) {
        data[3 * i] = registers[i].address >> 8;
        data[3 * i + 1] = registers[i].address & 0xFF;
        data[3 * i + 2] = registers[i].value;
    }
    return pn532_command(
        Pn532CommandWriteRegister, data, 3 * count, NULL, NULL, COMMAND_TIMEOUT);
}

bool pn532_read_register(uint16_t address, uint8_t* value) {
    const uint8_t data[] = {address >> 8, address & 0xFF};
    size_t size = 1;
    return pn532_command(
               Pn532CommandReadRegister, data, sizeof(data), value, &size, COMMAND_TIMEOUT) &&
           size == 1;
}

bool pn532_set_field(bool on) {
    const uint8_t data[] = {0x01, on ? 0x01 : 0x00};
    return pn532_command(
        Pn532CommandRfConfiguration, data, sizeof(data), NULL, NULL, COMMAND_TIMEOUT);
}

bool pn532_get_version(uint8_t version[4]) {
    size_t size = 4;
    return pn532_command(
               Pn532CommandGetFirmwareVersion, NULL, 0, version, &size, COMMAND_TIMEOUT) &&
           size == 4;
}

void pn532_init(void) {
    pn532.events = furi_event_flag_alloc();
    furi_hal_gpio_write(&gpio_nfc_reset, false);
    furi_hal_gpio_init_simple(&gpio_nfc_reset, GpioModeOutputPushPull);
    furi_hal_gpio_init(&gpio_nfc_irq, GpioModeInterruptFall, GpioPullUp, GpioSpeedLow);
    furi_hal_gpio_add_int_callback(&gpio_nfc_irq, pn532_irq, NULL);
}

bool pn532_start(void) {
    furi_event_flag_clear(pn532.events, FLAG_IRQ | FLAG_ABORT);
    furi_hal_gpio_write(&gpio_nfc_reset, true);
    furi_delay_ms(START_TIME);

    /* Normal mode without a SAM, signal answers on the IRQ pin */
    static const uint8_t sam[] = {0x01, 0x00, 0x01};
    for(size_t i = 0; i < 3; i++) {
        if(pn532_command(
               Pn532CommandSamConfiguration, sam, sizeof(sam), NULL, NULL, COMMAND_TIMEOUT)) {
            return true;
        }
        furi_delay_ms(START_TIME);
    }
    furi_hal_gpio_write(&gpio_nfc_reset, false);
    return false;
}

void pn532_stop(void) {
    furi_hal_gpio_write(&gpio_nfc_reset, false);
}
