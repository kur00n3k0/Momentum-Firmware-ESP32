/**
 * @file furi_hal_gpio.h
 * GPIO HAL API, ESP32-S3 version
 *
 * Source compatible with targets/f7 for everything but the STM32-specific parts:
 * GpioPin holds a GPIO number instead of port and mask, and there are no alternate
 * functions because peripherals are routed through the GPIO matrix.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Interrupt callback prototype, called from ISR */
typedef void (*GpioExtiCallback)(void* ctx);

/** Gpio modes */
typedef enum {
    GpioModeInput,
    GpioModeOutputPushPull,
    GpioModeOutputOpenDrain,
    GpioModeAnalog,
    GpioModeInterruptRise,
    GpioModeInterruptFall,
    GpioModeInterruptRiseFall,
} GpioMode;

/** Gpio pull modes */
typedef enum {
    GpioPullNo,
    GpioPullUp,
    GpioPullDown,
} GpioPull;

/** Gpio speed modes, mapped to drive strength */
typedef enum {
    GpioSpeedLow,
    GpioSpeedMedium,
    GpioSpeedHigh,
    GpioSpeedVeryHigh,
} GpioSpeed;

/** For pins of the Flipper without a counterpart. All functions ignore it. */
#define FURI_HAL_GPIO_PIN_NC (0xFF)

/** Gpio structure */
typedef struct {
    uint8_t pin; /**< GPIO number, or a virtual pin, see furi_hal_encoder.h */
} GpioPin;

void furi_hal_gpio_init_simple(const GpioPin* gpio, const GpioMode mode);

void furi_hal_gpio_init(
    const GpioPin* gpio,
    const GpioMode mode,
    const GpioPull pull,
    const GpioSpeed speed);

/** Add and enable interrupt, the pin must already be in one of GpioModeInterrupt* */
void furi_hal_gpio_add_int_callback(const GpioPin* gpio, GpioExtiCallback cb, void* ctx);

void furi_hal_gpio_enable_int_callback(const GpioPin* gpio);

void furi_hal_gpio_disable_int_callback(const GpioPin* gpio);

void furi_hal_gpio_remove_int_callback(const GpioPin* gpio);

void furi_hal_gpio_write(const GpioPin* gpio, const bool state);

bool furi_hal_gpio_read(const GpioPin* gpio);

#ifdef __cplusplus
}
#endif
