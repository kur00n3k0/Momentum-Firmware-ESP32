/**
 * @file furi_esp.h
 * Furi port: things only ESP32-specific code needs to know about
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Get the message of the crash that caused the last reboot
 *
 * @return     message, or NULL if the last reboot was not a Furi crash
 */
const char* furi_port_crash_get_message(void);

/** Forget the stored crash message */
void furi_port_crash_clear(void);

/** Show the log on the console, on by default. Off while the CLI uses the same port. */
void furi_port_log_set_console(bool enable);

/** Get memory for code that is loaded at runtime, release it with aligned_free()
 *
 * The result is for writing. Code runs at furi_port_code_address(), after a call of
 * furi_port_code_sync().
 */
void* furi_port_code_alloc(size_t size);

/** Convert a pointer into such a block to the address on the instruction bus
 *
 * Only for instruction fetches and aligned 32-bit reads.
 */
void* furi_port_code_address(void* ptr);

/** Make written code visible for instruction fetches */
void furi_port_code_sync(void* ptr, size_t size);

#ifdef __cplusplus
}
#endif
