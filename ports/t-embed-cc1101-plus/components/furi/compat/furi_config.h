/**
 * @file furi_config.h
 * Furi configuration for the T-Embed CC1101 Plus (ESP32-S3, ESP-IDF FreeRTOS)
 */
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Has to match configMAX_PRIORITIES, which ESP-IDF fixes at 25 */
#define FURI_CONFIG_THREAD_MAX_PRIORITIES (25)

/* ESP-IDF pthreads own thread local storage slot 0 */
#define FURI_CONFIG_THREAD_TLS_INDEX (1)

/* Stack sizes in this code base are tuned for Cortex-M4. Xtensa needs more: register
 * windows spill to the stack, the interrupt frame is larger, and ESP-IDF places
 * thread local storage there. */
#define FURI_CONFIG_THREAD_STACK_SIZE(size) (((size) * 2u) + 1024u)

/* The kernel only accepts TCBs and stacks located in internal RAM */
void* furi_port_malloc_internal(size_t size);
#define FURI_CONFIG_THREAD_MALLOC(size) furi_port_malloc_internal(size)

#ifdef __cplusplus
}
#endif
