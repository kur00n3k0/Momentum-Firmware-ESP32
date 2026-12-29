/**
 * @file furi_hal_encoder.h
 * Rotary encoder with push button, presented as five buttons
 *
 *   turn                    Down, Up
 *   turn while pushed       Right, Left
 *   push without turning    Ok
 *
 * The input service reads the buttons as virtual, active low pins through the GPIO HAL
 * and does not know about the encoder.
 */
#pragma once

#include <furi_hal_gpio.h>

#ifdef __cplusplus
extern "C" {
#endif

/** First virtual pin number, far from the 49 real ones */
#define FURI_HAL_ENCODER_PIN_BASE (128)

typedef enum {
    FuriHalEncoderPinUp = FURI_HAL_ENCODER_PIN_BASE,
    FuriHalEncoderPinDown,
    FuriHalEncoderPinRight,
    FuriHalEncoderPinLeft,
    FuriHalEncoderPinOk,
    FuriHalEncoderPinEnd,
} FuriHalEncoderPin;

void furi_hal_encoder_init(void);

/* Used by furi_hal_gpio.c */

bool furi_hal_encoder_pin_read(uint8_t pin);

void furi_hal_encoder_pin_set_callback(uint8_t pin, GpioExtiCallback callback, void* context);

#ifdef __cplusplus
}
#endif
