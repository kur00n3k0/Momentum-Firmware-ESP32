/**
 * @file furi_hal_core.c
 * Small HAL pieces, among them everything the Furi core needs
 */
#include <furi_hal_cortex.h>
#include <furi_hal_interrupt.h>
#include <furi_hal_random.h>
#include <core/check.h>

#include <esp_random.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>

void furi_hal_cortex_init_early(void) {
}

void furi_hal_cortex_delay_us(uint32_t microseconds) {
    esp_rom_delay_us(microseconds);
}

uint32_t furi_hal_cortex_instructions_per_microsecond(void) {
    return esp_rom_get_cpu_ticks_per_us();
}

/* Counts microseconds. The cycle counter would overflow after 17 s at 240 MHz, shorter than what
 * callers may ask for. */

static uint32_t furi_hal_cortex_timer_now(void) {
    return (uint32_t)esp_timer_get_time();
}

FuriHalCortexTimer furi_hal_cortex_timer_get(uint32_t timeout_us) {
    furi_check(timeout_us < UINT32_MAX);

    return (FuriHalCortexTimer){
        .start = furi_hal_cortex_timer_now(),
        /* The current microsecond has partly passed already */
        .value = timeout_us ? timeout_us + 1 : 0,
    };
}

bool furi_hal_cortex_timer_is_expired(FuriHalCortexTimer cortex_timer) {
    return !((furi_hal_cortex_timer_now() - cortex_timer.start) < cortex_timer.value);
}

void furi_hal_cortex_timer_wait(FuriHalCortexTimer cortex_timer) {
    while(!furi_hal_cortex_timer_is_expired(cortex_timer))
        ;
}

uint32_t furi_hal_interrupt_get_time_in_isr_total(void) {
    return 0;
}

/* esp_random() is a true random number generator only while a radio or the ADC is running,
 * otherwise a pseudo one seeded at boot. TODO before any key is made from it: enable the
 * entropy source. */

void furi_hal_random_init(void) {
}

uint32_t furi_hal_random_get(void) {
    return esp_random();
}

void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    furi_check(buf);
    furi_check(len);
    esp_fill_random(buf, len);
}

/* See furi_port_prefix.h */
int furi_port_rand(void);
int furi_port_rand(void) {
    return esp_random() & RAND_MAX;
}
