/**
 * @file furi_hal_display.h
 * ST7789 panel showing the 128x64 canvas at 2.5 times its size, over the full width
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Logical canvas */
#define FURI_HAL_DISPLAY_WIDTH  (128)
#define FURI_HAL_DISPLAY_HEIGHT (64)

/** Start the panel. Calls after the first one do nothing. */
void furi_hal_display_init(void);

/** Show a canvas, returns when the transfer has finished
 *
 * Only rows of tiles that have changed are sent.
 *
 * @param      buffer  1024 bytes in u8g2 order: 8 rows of 128 columns, bit 0 on top
 */
void furi_hal_display_commit(const uint8_t* buffer);

/** Set the color of the background, that is of unset pixels. Takes effect at once. */
void furi_hal_display_set_background(uint8_t red, uint8_t green, uint8_t blue);

/** Set the backlight
 *
 * @param      brightness  0 is off, 1 to 255 are spread over the 16 steps of the driver
 */
void furi_hal_display_set_backlight(uint8_t brightness);

/** Switch panel and backlight off, for power off. Only a reset brings them back. */
void furi_hal_display_sleep(void);

/** Copy the canvas shown last, for screenshots */
void furi_hal_display_get_buffer(uint8_t* buffer);

#ifdef __cplusplus
}
#endif
