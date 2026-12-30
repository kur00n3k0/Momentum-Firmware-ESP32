/**
 * @file fap_compat.h
 * Force-included into every external application by faps.py, after furi_port_prefix.h
 *
 * Small things of the Flipper that applications use without the API.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
/* furi_port_prefix.h turns std::malloc into these */
namespace std {
using ::furi_port_calloc;
using ::furi_port_free;
using ::furi_port_malloc;
using ::furi_port_realloc;
}
#endif

/** The cycle counter of the Cortex-M4, mostly the seed for random numbers
 *
 * Counts at the clock of this CPU, which furi_hal_cortex_instructions_per_microsecond() returns.
 */
typedef struct {
    uint32_t CTRL;
    uint32_t CYCCNT;
} FuriPortDwt;

static inline __attribute__((unused)) FuriPortDwt* furi_port_dwt(void) {
    static FuriPortDwt dwt;
    __asm__ volatile("rsr.ccount %0" : "=a"(dwt.CYCCNT));
    return &dwt;
}

#define DWT furi_port_dwt()

/** The unique number of the chip, 8 bytes */
#define UID64_BASE (furi_hal_version_uid())

/* The apps of the Flipper power the ESP board over the 5 V boost of the charger (OTG). This
 * board has no such connector and the radio is its own chip, so the ramp is pointless here.
 * The Marauder app does it before it opens its view and waits with a mutex held: on this
 * power driver the boost never reports back enabled, which stalls the app on its first frame.
 * Neutralize the calls after the header declared them; true keeps callers that check it going. */
#include <furi_hal_power.h>

static inline __attribute__((unused)) bool furi_port_otg_stub(void) {
    return true;
}

#define furi_hal_power_enable_otg()    furi_port_otg_stub()
#define furi_hal_power_disable_otg()   ((void)0)
#define furi_hal_power_is_otg_enabled() true
