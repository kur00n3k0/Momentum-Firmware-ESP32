/**
 * @file furi_esp.c
 * Replaces furi/furi.c and furi/core/critical.c on ESP-IDF
 */
#include <furi.h>
#include <core/thread_i.h>

#include <FreeRTOS.h>
#include <task.h>

#include <esp_log.h>
#include <esp_rom_sys.h>

#include "furi_esp.h"

/* Furi treats critical sections, the scheduler lock and "interrupts off" as system-wide
 * locks. With two cores ESP-IDF only applies the last two to the calling core. */
#ifndef CONFIG_FREERTOS_UNICORE
#error "The Furi port requires CONFIG_FREERTOS_UNICORE=y"
#endif

_Static_assert(configTICK_RATE_HZ == 1000, "Furi expects a 1 kHz tick");
_Static_assert(configMAX_PRIORITIES == FURI_CONFIG_THREAD_MAX_PRIORITIES, "Priority mismatch");
_Static_assert(
    configNUM_THREAD_LOCAL_STORAGE_POINTERS > FURI_CONFIG_THREAD_TLS_INDEX,
    "Not enough thread local storage slots");
/* 0: stream buffers, 1: thread flags, 2: event loop */
_Static_assert(configTASK_NOTIFICATION_ARRAY_ENTRIES >= 3, "Not enough notification slots");

static portMUX_TYPE furi_port_mux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool furi_port_irq_disabled = false;
static uint32_t furi_port_irq_state = 0;

uint32_t furi_port_get_ipsr(void) {
    return xPortInIsrContext() ? 1 : 0;
}

uint32_t furi_port_get_primask(void) {
    return furi_port_irq_disabled ? 1 : 0;
}

void furi_port_disable_irq(void) {
    const uint32_t state = portSET_INTERRUPT_MASK_FROM_ISR();
    if(!furi_port_irq_disabled) {
        furi_port_irq_state = state;
        furi_port_irq_disabled = true;
    }
}

void furi_port_enable_irq(void) {
    if(furi_port_irq_disabled) {
        furi_port_irq_disabled = false;
        portCLEAR_INTERRUPT_MASK_FROM_ISR(furi_port_irq_state);
    }
}

__FuriCriticalInfo __furi_critical_enter(void) {
    __FuriCriticalInfo info = {
        .isrm = 0,
        .from_isr = FURI_IS_ISR(),
        .kernel_running = (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING),
    };

    if(info.from_isr) {
        info.isrm = portSET_INTERRUPT_MASK_FROM_ISR();
    } else {
        /* Nests, and unlike on Cortex-M is safe with the scheduler suspended too */
        portENTER_CRITICAL(&furi_port_mux);
    }

    return info;
}

void __furi_critical_exit(__FuriCriticalInfo info) {
    if(info.from_isr) {
        portCLEAR_INTERRUPT_MASK_FROM_ISR(info.isrm);
    } else {
        portEXIT_CRITICAL(&furi_port_mux);
    }
}

static volatile bool furi_port_log_console = true;

void furi_port_log_set_console(bool enable) {
    furi_port_log_console = enable;
}

static void furi_port_log_callback(const uint8_t* data, size_t size, void* context) {
    UNUSED(context);
    if(!furi_port_log_console) return;

    if(FURI_IS_ISR()) {
        for(size_t i = 0; i < size; i++) {
            esp_rom_printf("%c", data[i]);
        }
    } else {
        fwrite(data, 1, size, stdout);
        fflush(stdout);
    }
}

/* The messages of ESP-IDF go straight to the console. Send them through the log of Furi while
 * the CLI uses the port, they would end up in the middle of its data. */
static int furi_port_log_vprintf(const char* format, va_list args) {
    if(furi_port_log_console) return vprintf(format, args);

    char line[128];
    const int size = vsnprintf(line, sizeof(line), format, args);
    furi_log_puts(line);
    return size;
}

void furi_init(void) {
    furi_check(!furi_kernel_is_irq_or_masked());
    /* On the Flipper the scheduler is started by furi_run(). Here app_main() is
     * already a task, so by the time we get control it has to be running. */
    furi_check(xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);

    furi_thread_init();
    furi_log_init();
    furi_record_init();

    const FuriLogHandler handler = {
        .callback = furi_port_log_callback,
        .context = NULL,
    };
    furi_log_add_handler(handler);
    esp_log_set_vprintf(furi_port_log_vprintf);
}

void furi_run(void) {
    /* Nothing to start, see furi_init() */
    furi_check(xTaskGetSchedulerState() == taskSCHEDULER_RUNNING);
}

void furi_background(void) {
    furi_thread_scrub();
}
