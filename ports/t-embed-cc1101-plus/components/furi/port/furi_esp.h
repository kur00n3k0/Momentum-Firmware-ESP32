/**
 * @file furi_esp.h
 * Furi port: things only ESP32-specific code needs to know about
 */
#pragma once

#include <stdbool.h>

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

#ifdef __cplusplus
}
#endif
