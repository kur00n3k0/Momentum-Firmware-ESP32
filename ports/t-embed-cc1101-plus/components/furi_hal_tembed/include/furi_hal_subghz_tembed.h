/**
 * @file furi_hal_subghz_tembed.h
 * Additions to furi_hal_subghz.h
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Test mode without radio
 *
 * The CC1101 stays asleep, asynchronous transmission and reception can run at the same time
 * and are connected through the data pin. Nothing is radiated, so the region does not
 * matter.
 *
 * @param      enabled  only change it while no transfer is active
 */
void furi_hal_subghz_set_loopback(bool enabled);

/** Edges that came too fast for the interrupt since the last start of a reception */
uint32_t furi_hal_subghz_get_missed_edges(void);

#ifdef __cplusplus
}
#endif
