/**
 * @file fap_compat.h
 * Force-included into every external application by faps.py, after furi_port_prefix.h
 *
 * Small things of the Flipper that applications use without the API.
 */
#pragma once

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
