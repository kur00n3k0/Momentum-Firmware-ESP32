/**
 * @file furi_hal_infrared_tembed.h
 * Additions of the port to furi_hal_infrared.h
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Allow reception during a transmission
 *
 * For tests: the receiver of the board sees the light of its own transmitter.
 */
void furi_hal_infrared_set_loopback(bool enabled);

/** Edges the receiver lost since the start of the reception */
uint32_t furi_hal_infrared_get_missed_edges(void);

#ifdef __cplusplus
}
#endif
