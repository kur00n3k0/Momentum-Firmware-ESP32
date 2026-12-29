/**
 * @file furi_hal_interrupt.h
 * Interrupts are allocated by the ESP-IDF drivers, there is no table of handlers
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Total time spent in interrupts. ESP-IDF does not account for it, always 0. */
uint32_t furi_hal_interrupt_get_time_in_isr_total(void);

#ifdef __cplusplus
}
#endif
