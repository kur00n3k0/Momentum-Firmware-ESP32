/**
 * @file furi_hal_interrupt.h
 * Interrupts are allocated by the ESP-IDF drivers, there is no table of handlers
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** For pulse receivers: before the drivers of ESP-IDF, which use 1, and the highest one that
 * may call Furi */
#define FURI_HAL_INTERRUPT_PRIORITY_CAPTURE (3)

/** Total time spent in interrupts. ESP-IDF does not account for it, always 0. */
uint32_t furi_hal_interrupt_get_time_in_isr_total(void);

#ifdef __cplusplus
}
#endif
