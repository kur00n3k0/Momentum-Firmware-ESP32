/**
 * @file furi_hal_minimal.c
 * What the Furi core needs from the drivers that only the firmware itself contains
 */
#include <furi_hal_rtc.h>

static FuriHalRtcHeapTrackMode furi_hal_rtc_heap_track_mode = FuriHalRtcHeapTrackModeNone;

void furi_hal_rtc_set_heap_track_mode(FuriHalRtcHeapTrackMode mode) {
    furi_hal_rtc_heap_track_mode = mode;
}

FuriHalRtcHeapTrackMode furi_hal_rtc_get_heap_track_mode(void) {
    return furi_hal_rtc_heap_track_mode;
}
