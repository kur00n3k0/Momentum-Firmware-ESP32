/**
 * @file furi_hal_light_tembed.h
 * Additions of the port to furi_hal_light.h
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Set the color of all LEDs of the ring
 *
 * It stays until the next call, notifications do not change it. The values go to the LEDs as
 * they are: 255 for all three is blinding and draws about 0.4 A.
 *
 * @param      red    0 to 255
 * @param      green  0 to 255
 * @param      blue   0 to 255
 */
void furi_hal_light_ring_set(uint8_t red, uint8_t green, uint8_t blue);

#ifdef __cplusplus
}
#endif
