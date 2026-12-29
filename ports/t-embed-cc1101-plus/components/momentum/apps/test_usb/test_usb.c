/**
 * Switch the USB port to a keyboard and back
 *
 * No keys are pressed. The CLI session ends with the serial port, so there is a copy of the
 * result on the card.
 */
#include <applications/debug/unit_tests/tests/test.h>

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_usb_hid.h>
#include <storage/storage.h>
#include <toolbox/stream/file_stream.h>

#define RESULT_PATH EXT_PATH("apps_data/unit_tests/usb.txt")

/* In milliseconds */
#define TIMEOUT  (5000)
#define DURATION (3000)

static volatile uint32_t test_events[4];

static void test_state_callback(FuriHalUsbStateEvent state, void* context) {
    UNUSED(context);
    if(state < COUNT_OF(test_events)) test_events[state] = test_events[state] + 1;
}

/** @return time until the host has configured the device, or 0 */
static uint32_t test_connect(Stream* stream) {
    memset((void*)test_events, 0, sizeof(test_events));
    furi_hal_usb_set_state_callback(test_state_callback, NULL);
    FuriHalUsbInterface* previous = furi_hal_usb_get_config();
    const uint32_t start = furi_get_tick();
    if(!furi_hal_usb_set_config(&usb_hid, NULL)) return 0;
    uint32_t time = 0;
    while(time == 0 && furi_get_tick() - start < TIMEOUT) {
        furi_delay_ms(1);
        if(furi_hal_hid_is_connected()) time = furi_get_tick() - start;
    }
    if(time) furi_delay_ms(DURATION);
    const bool stable = furi_hal_hid_is_connected();
    furi_check(furi_hal_usb_set_config(previous, NULL));
    furi_hal_usb_set_state_callback(NULL, NULL);
    stream_write_format(
        stream,
        "connected after %lu ms, %s, %lu resets, %lu descriptor requests, %lu suspends, "
        "%lu wake-ups\n",
        time,
        stable ? "stable" : "lost",
        test_events[FuriHalUsbStateEventReset],
        test_events[FuriHalUsbStateEventDescriptorRequest],
        test_events[FuriHalUsbStateEventSuspend],
        test_events[FuriHalUsbStateEventWakeup]);
    return stable ? time : 0;
}

MU_TEST(test_keyboard) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    Stream* stream = file_stream_alloc(storage);
    bool success = file_stream_open(stream, RESULT_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS);
    const size_t free_before = memmgr_get_free_heap();
    for(size_t i = 0; i < 2 && success; i++) {
        success = test_connect(stream);
    }
    stream_write_format(
        stream,
        "%s, heap changed by %d\n",
        success ? "passed" : "failed",
        (int)(memmgr_get_free_heap() - free_before));
    stream_free(stream);
    furi_record_close(RECORD_STORAGE);
    mu_check(success);
}

MU_TEST_SUITE(test_usb) {
    MU_RUN_TEST(test_keyboard);
}

int run_minunit_test_usb(void) {
    MU_RUN_SUITE(test_usb);
    return MU_EXIT_CODE;
}

TEST_API_DEFINE(run_minunit_test_usb)
