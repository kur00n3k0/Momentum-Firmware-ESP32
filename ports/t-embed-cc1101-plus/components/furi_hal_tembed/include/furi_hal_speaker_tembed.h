/**
 * @file furi_hal_speaker_tembed.h
 * Additions to furi_hal_speaker.h
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Play a digital signal, for instance the one of the radio
 *
 * On the Flipper the signal goes to the pin of the buzzer. The caller has to own the speaker.
 * furi_hal_speaker_stop() ends it as well.
 */
void furi_hal_speaker_signal_start(void);

void furi_hal_speaker_signal_stop(void);

/** Add a pulse to the signal. For interrupts, does nothing while no signal is played. */
void furi_hal_speaker_signal_push(bool level, uint32_t duration_us);

#ifdef __cplusplus
}
#endif
