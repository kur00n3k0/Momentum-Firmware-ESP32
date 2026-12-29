/**
 * @file cmsis_compiler.h
 * Stand-in for the CMSIS header that furi/core/common_defines.h expects.
 *
 * Only the intrinsics Furi builds FURI_IS_ISR() and friends on are provided.
 * They keep the Cortex-M meaning:
 * - __get_IPSR() is non-zero in interrupt context;
 * - __get_PRIMASK() is non-zero only after __disable_irq(), NOT inside a FreeRTOS
 *   critical section. On Cortex-M those raise BASEPRI and leave PRIMASK alone, and
 *   Furi relies on calling the task-context kernel API from within them.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint32_t furi_port_get_ipsr(void);
uint32_t furi_port_get_primask(void);
void furi_port_disable_irq(void);
void furi_port_enable_irq(void);

#define __get_IPSR()    furi_port_get_ipsr()
#define __get_PRIMASK() furi_port_get_primask()
#define __disable_irq() furi_port_disable_irq()
#define __enable_irq()  furi_port_enable_irq()

#ifdef __cplusplus
}
#endif
