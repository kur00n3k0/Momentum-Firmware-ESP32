/**
 * @file check_esp.c
 * Replaces furi/core/check.c on ESP-IDF
 *
 * Registers, backtrace and core dump are left to the ESP-IDF panic handler. This part
 * adds the Furi context and keeps the message in RTC memory across the reboot.
 */
#include <core/check.h>
#include <core/common_defines.h>

#include <FreeRTOS.h>
#include <task.h>

#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_rom_sys.h>
#include <esp_system.h>

#include "furi_esp.h"

#define FURI_PORT_CRASH_MAGIC (0xF0121C7Au)

typedef struct {
    uint32_t magic;
    char message[96];
} FuriPortCrash;

static RTC_NOINIT_ATTR FuriPortCrash furi_port_crash;

const char* furi_port_crash_get_message(void) {
    if(furi_port_crash.magic != FURI_PORT_CRASH_MAGIC) return NULL;
    furi_port_crash.message[sizeof(furi_port_crash.message) - 1] = '\0';
    return furi_port_crash.message;
}

void furi_port_crash_clear(void) {
    furi_port_crash.magic = 0;
}

static FURI_NORETURN void
    furi_port_die(const char* kind, const void* message, const char* default_message) {
    __disable_irq();

    const char* text = message;
    if(message == NULL) {
        text = default_message;
#ifndef __FURI_TRACE
    } else if(message == (const void*)__FURI_ASSERT_MESSAGE_FLAG) {
        text = "furi_assert failed";
    } else if(message == (const void*)__FURI_CHECK_MESSAGE_FLAG) {
        text = "furi_check failed";
#endif
    }

    const bool isr = FURI_IS_IRQ_MODE();
    const char* name = isr ? "ISR" : pcTaskGetName(NULL);

    size_t i = 0;
    for(; text[i] && i < sizeof(furi_port_crash.message) - 1; i++) {
        furi_port_crash.message[i] = text[i];
    }
    furi_port_crash.message[i] = '\0';
    furi_port_crash.magic = FURI_PORT_CRASH_MAGIC;

    /* ROM printf: no locks, no heap, works in any context */
    esp_rom_printf("\r\n\033[0;31m[%s][%s] %s\033[0m\r\n", kind, name, text);
    if(!isr) {
        esp_rom_printf("\tstack watermark: %u\r\n", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
    esp_rom_printf(
        "\t      heap free: %u\r\n\t heap watermark: %u\r\n",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));

    esp_system_abort(furi_port_crash.message);
}

FURI_NORETURN void __furi_crash_implementation(const void* message) {
    furi_port_die("CRASH", message, "Fatal Error");
}

FURI_NORETURN void __furi_halt_implementation(const void* message) {
    /* There is no debugger-friendly halt here: the watchdog would reset us anyway */
    furi_port_die("HALT", message, "System halt requested.");
}
