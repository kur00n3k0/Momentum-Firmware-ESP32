/**
 * The PN532 and the I2C bus that it shares with the gauge. Works with and without a card.
 */
#include <applications/debug/unit_tests/tests/test.h>

#include <furi.h>
#include <furi_hal.h>
#include <pn532.h>

#include <lib/nfc/nfc.h>

/* In milliseconds */
#define LOAD_TIME (5000)

/* 4.4 ms, what the protocols allow a Mifare Classic card */
#define FRAME_TIME_FC (60000)

MU_TEST(test_version) {
    uint8_t version[4] = {};
    mu_assert(pn532_start(), "no answer");
    mu_check(pn532_get_version(version));
    printf(
        "PN5%02x, firmware %u.%u, support %02x\r\n", version[0], version[1], version[2], version[3]);
    pn532_stop();
    mu_assert_int_eq(0x32, version[0]);
}

MU_TEST(test_restart) {
    for(size_t i = 0; i < 20; i++) {
        mu_check(pn532_start());
        pn532_stop();
    }
}

MU_TEST(test_long_frame) {
    /* More than what the driver reads at once: registers of the radio, twice the same */
    uint8_t request[2 * 30];
    uint8_t answers[2][30];
    for(size_t i = 0; i < 30; i++) {
        request[2 * i] = 0x63;
        request[2 * i + 1] = 0x01 + i;
    }
    mu_check(pn532_start());
    for(size_t i = 0; i < 2; i++) {
        size_t size = sizeof(answers[i]);
        mu_check(pn532_command(
            Pn532CommandReadRegister, request, sizeof(request), answers[i], &size, 100));
        mu_assert_int_eq(sizeof(answers[i]), size);
    }
    pn532_stop();
    mu_assert_mem_eq(answers[0], answers[1], 6);
}

MU_TEST(test_abort) {
    /* As a card that no reader looks for */
    static const uint8_t target[37] = {0x01, 0x04, 0x00, 0x12, 0x34, 0x56, 0x00};
    mu_check(pn532_start());
    size_t size = 0;
    const uint32_t start = furi_get_tick();
    uint8_t version[4];
    mu_check(!pn532_command(Pn532CommandTgInitAsTarget, target, sizeof(target), NULL, &size, 200));
    mu_check(furi_get_tick() - start >= 200);
    mu_check(pn532_get_version(version));
    /* These are left at once */
    for(size_t i = 0; i < 10; i++) {
        pn532_abort();
        mu_check(!pn532_command(
            Pn532CommandTgInitAsTarget, target, sizeof(target), NULL, &size, FuriWaitForever));
        mu_check(pn532_get_version(version));
    }
    pn532_stop();
}

typedef struct {
    volatile bool running;
    size_t reads;
    size_t errors;
    uint32_t longest;
} TestGauge;

static int32_t test_gauge_thread(void* context) {
    TestGauge* gauge = context;
    while(gauge->running) {
        const uint32_t start = furi_get_tick();
        const float voltage = furi_hal_power_get_battery_voltage(FuriHalPowerICFuelGauge);
        const uint32_t time = furi_get_tick() - start;
        if(time > gauge->longest) gauge->longest = time;
        if(voltage < 2.5f || voltage > 4.5f) gauge->errors++;
        gauge->reads++;
        furi_delay_ms(1);
    }
    return 0;
}

typedef struct {
    Nfc* nfc;
    BitBuffer* rx;
    uint32_t end;
    size_t frames;
    size_t answers;
    size_t timeouts;
    size_t errors;
} TestPoller;

static NfcCommand test_poller_callback(NfcEvent event, void* context) {
    TestPoller* poller = context;
    if(event.type != NfcEventTypePollerReady) return NfcCommandContinue;
    const NfcError error = nfc_iso14443a_poller_trx_short_frame(
        poller->nfc, NfcIso14443aShortFrameAllReqa, poller->rx, FRAME_TIME_FC);
    poller->frames++;
    if(error == NfcErrorNone) {
        poller->answers++;
    } else if(error == NfcErrorTimeout) {
        poller->timeouts++;
    } else {
        poller->errors++;
    }
    return furi_get_tick() < poller->end ? NfcCommandContinue : NfcCommandStop;
}

MU_TEST(test_shared_bus) {
    TestGauge gauge = {.running = true};
    FuriThread* thread = furi_thread_alloc_ex("TestGauge", 2048, test_gauge_thread, &gauge);
    furi_thread_start(thread);

    Nfc* nfc = nfc_alloc();
    TestPoller poller = {
        .nfc = nfc,
        .rx = bit_buffer_alloc(32),
        .end = furi_get_tick() + LOAD_TIME,
    };
    nfc_config(nfc, NfcModePoller, NfcTechIso14443a);
    nfc_set_guard_time_us(nfc, 5000);
    nfc_start(nfc, test_poller_callback, &poller);
    nfc_stop(nfc);
    nfc_free(nfc);
    bit_buffer_free(poller.rx);

    gauge.running = false;
    furi_thread_join(thread);
    furi_thread_free(thread);

    printf(
        "%zu frames, %zu answers, %zu timeouts, %zu errors, %lu us each\r\n",
        poller.frames,
        poller.answers,
        poller.timeouts,
        poller.errors,
        LOAD_TIME * 1000 / poller.frames);
    printf(
        "%zu gauge reads, %zu errors, longest %lu ms\r\n",
        gauge.reads,
        gauge.errors,
        gauge.longest);
    mu_check(poller.answers + poller.timeouts > 100);
    /* A card that moves may cause a few */
    mu_check(poller.errors <= poller.frames / 100);
    mu_check(gauge.errors == 0 && gauge.longest < 50);
}

MU_TEST_SUITE(test_nfc) {
    MU_RUN_TEST(test_version);
    MU_RUN_TEST(test_restart);
    MU_RUN_TEST(test_long_frame);
    MU_RUN_TEST(test_abort);
    MU_RUN_TEST(test_shared_bus);
}

int run_minunit_test_nfc(void) {
    MU_RUN_SUITE(test_nfc);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_nfc)
