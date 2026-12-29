/**
 * Infrared transmitter and receiver
 *
 * The receiver sees the light of the transmitter next to it, directly or reflected by whatever
 * is in front of the board.
 */
#include <applications/debug/unit_tests/tests/test.h>

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_infrared.h>
#include <furi_hal_infrared_tembed.h>

#include <infrared.h>
#include <infrared_transmit.h>

#define TAG "TestLoopbackIr"

#define SILENCE_US (30000)

typedef struct {
    FuriStreamBuffer* stream;
    volatile bool silence;
} TestReceiver;

static void test_capture_callback(void* context, bool level, uint32_t duration) {
    TestReceiver* receiver = context;
    const LevelDuration pulse = level_duration_make(level, duration);
    furi_stream_buffer_send(receiver->stream, &pulse, sizeof(pulse), 0);
}

static void test_timeout_callback(void* context) {
    TestReceiver* receiver = context;
    receiver->silence = true;
}

static TestReceiver* test_receiver_start(void) {
    TestReceiver* receiver = malloc(sizeof(TestReceiver));
    receiver->stream =
        furi_stream_buffer_alloc(1024 * sizeof(LevelDuration), sizeof(LevelDuration));
    furi_hal_infrared_set_loopback(true);
    furi_hal_infrared_async_rx_set_capture_isr_callback(test_capture_callback, receiver);
    furi_hal_infrared_async_rx_set_timeout_isr_callback(test_timeout_callback, receiver);
    furi_hal_infrared_async_rx_start();
    furi_hal_infrared_async_rx_set_timeout(SILENCE_US);
    return receiver;
}

static void test_receiver_stop(TestReceiver* receiver) {
    furi_hal_infrared_async_rx_stop();
    furi_hal_infrared_async_rx_set_capture_isr_callback(NULL, NULL);
    furi_hal_infrared_async_rx_set_timeout_isr_callback(NULL, NULL);
    furi_hal_infrared_set_loopback(false);
    furi_stream_buffer_free(receiver->stream);
    free(receiver);
}

/* The carrier, at the pin of the LED */

static FuriHalInfraredTxGetDataState
    test_mark_callback(void* context, uint32_t* duration, bool* level) {
    UNUSED(context);
    *duration = 20000;
    *level = true;
    return FuriHalInfraredTxGetDataStateLastDone;
}

static bool test_carrier_at(uint32_t frequency, float duty_cycle) {
    uint32_t periods = 0;
    uint32_t samples = 0;
    uint32_t samples_high = 0;

    furi_hal_infrared_set_loopback(true);
    furi_hal_infrared_async_tx_set_data_isr_callback(test_mark_callback, NULL);
    furi_hal_infrared_async_tx_start(frequency, duty_cycle);
    furi_delay_ms(2);

    FURI_CRITICAL_ENTER();
    bool level = furi_hal_gpio_read(&gpio_infrared_tx);
    const FuriHalCortexTimer window = furi_hal_cortex_timer_get(5000);
    while(!furi_hal_cortex_timer_is_expired(window)) {
        const bool now = furi_hal_gpio_read(&gpio_infrared_tx);
        if(now && !level) periods++;
        level = now;
        samples++;
        if(now) samples_high++;
    }
    FURI_CRITICAL_EXIT();

    furi_hal_infrared_async_tx_wait_termination();
    furi_hal_infrared_set_loopback(false);
    const bool dark = !furi_hal_gpio_read(&gpio_infrared_tx);

    const uint32_t measured_frequency = periods * 200;
    const uint32_t duty = samples_high * 100 / samples;
    printf(
        "%lu Hz %lu%%: measured %lu Hz, %lu%%\r\n",
        frequency,
        (uint32_t)(duty_cycle * 100),
        measured_frequency,
        duty);
    return dark && ABS((int32_t)(measured_frequency - frequency)) <= 400 &&
           ABS((int32_t)(duty - (uint32_t)(duty_cycle * 100))) <= 3;
}

MU_TEST(test_carrier) {
    mu_check(test_carrier_at(38000, 0.33f));
    mu_check(test_carrier_at(36000, 0.33f));
    mu_check(test_carrier_at(40000, 0.33f));
    mu_check(test_carrier_at(56000, 0.5f));
}

/* Pulse lengths, including one that does not fit into the RMT at once */

MU_TEST(test_raw) {
    static const uint32_t timings[] = {
        9000, 4500, 560, 560, 560, 1690, 560, 20000, 1000, 1000, 600, 600, 2400, 600};
    TestReceiver* receiver = test_receiver_start();
    const uint32_t start = furi_get_tick();
    infrared_send_raw(timings, COUNT_OF(timings), true);
    const uint32_t elapsed = furi_get_tick() - start;
    furi_delay_ms(SILENCE_US / 1000 + 20);

    bool success = receiver->silence;
    size_t count = 0;
    LevelDuration pulse;
    while(furi_stream_buffer_receive(receiver->stream, &pulse, sizeof(pulse), 0)) {
        const bool level = level_duration_get_level(pulse);
        const uint32_t duration = level_duration_get_duration(pulse);
        if(count == 0 && !level) continue;
        const uint32_t expected = count < COUNT_OF(timings) ? timings[count] : 0;
        printf("%s%lu/%lu ", level ? "+" : "-", duration, expected);
        /* The filters of a receiver change the length by several periods of the carrier */
        if(level != (count % 2 == 0) || ABS((int32_t)(duration - expected)) > 250) {
            success = false;
        }
        count++;
    }
    printf("\r\n%lu ms\r\n", elapsed);
    /* The last space has no end */
    if(count != COUNT_OF(timings) - 1 || furi_hal_infrared_get_missed_edges()) success = false;
    test_receiver_stop(receiver);
    mu_check(success);
}

/* All protocols of the library */

static bool test_message(const InfraredMessage* message) {
    TestReceiver* receiver = test_receiver_start();
    InfraredDecoderHandler* decoder = infrared_alloc_decoder();
    infrared_send(message, 1);
    furi_delay_ms(SILENCE_US / 1000 + 20);

    size_t pulses = 0;
    size_t matches = 0;
    size_t others = 0;
    LevelDuration pulse;
    const InfraredMessage* decoded;
    while(true) {
        if(furi_stream_buffer_receive(receiver->stream, &pulse, sizeof(pulse), 0)) {
            const uint32_t duration = level_duration_get_duration(pulse);
            decoded = NULL;
            if(duration >= SILENCE_US) decoded = infrared_check_decoder_ready(decoder);
            if(!decoded) {
                decoded = infrared_decode(decoder, level_duration_get_level(pulse), duration);
            }
            pulses++;
        } else {
            decoded = infrared_check_decoder_ready(decoder);
            if(!decoded) break;
        }
        if(!decoded) continue;
        if(decoded->protocol == message->protocol && decoded->address == message->address &&
           decoded->command == message->command) {
            matches++;
        } else {
            others++;
        }
    }
    infrared_free_decoder(decoder);
    test_receiver_stop(receiver);
    printf(
        "%s: %zu pulses, %zu messages, %zu wrong\r\n",
        infrared_get_protocol_name(message->protocol),
        pulses,
        matches,
        others);
    return matches && !others;
}

MU_TEST(test_protocols) {
    static const InfraredMessage messages[] = {
        {.protocol = InfraredProtocolNEC, .address = 0x5A, .command = 0x3C},
        {.protocol = InfraredProtocolNECext, .address = 0x5AC3, .command = 0x1234},
        {.protocol = InfraredProtocolNEC42, .address = 0x05A5, .command = 0x3C},
        {.protocol = InfraredProtocolNEC42ext, .address = 0x025A5A5A, .command = 0x1234},
        {.protocol = InfraredProtocolSamsung32, .address = 0x5A, .command = 0x3C},
        {.protocol = InfraredProtocolRC6, .address = 0x5A, .command = 0x3C},
        {.protocol = InfraredProtocolRC5, .address = 0x15, .command = 0x2A},
        {.protocol = InfraredProtocolRC5X, .address = 0x15, .command = 0x2A},
        {.protocol = InfraredProtocolSIRC, .address = 0x15, .command = 0x2A},
        {.protocol = InfraredProtocolSIRC15, .address = 0x5A, .command = 0x2A},
        {.protocol = InfraredProtocolSIRC20, .address = 0x0A5A, .command = 0x2A},
        {.protocol = InfraredProtocolKaseikyo, .address = 0x01200234, .command = 0x0123},
        {.protocol = InfraredProtocolRCA, .address = 0x05, .command = 0x3C},
        {.protocol = InfraredProtocolPioneer, .address = 0x5A, .command = 0x3C},
    };
    size_t failed = 0;
    for(size_t i = 0; i < COUNT_OF(messages); i++) {
        if(!test_message(&messages[i])) failed++;
    }
    mu_assert_int_eq(0, failed);
}

MU_TEST_SUITE(test_loopback_ir) {
    MU_RUN_TEST(test_carrier);
    MU_RUN_TEST(test_raw);
    MU_RUN_TEST(test_protocols);
}

int run_minunit_test_loopback_ir(void) {
    MU_RUN_SUITE(test_loopback_ir);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_loopback_ir)
