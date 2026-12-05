/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCM synthesis: the sound half of audio that needs no hardware. Integer only, no libm: a sine
 * from a 64-entry quarter-wave table (phase quantised to 256 steps), written as signed 16-bit mono.
 * Status, said plainly: nothing here reaches a speaker. audio.h has no stream path, so on the
 * machine the shell's `beep` renders the samples and says "unsupported" about playing them.
 */
#ifndef DRIVERS_PCM_H
#define DRIVERS_PCM_H
#include <emberix/types.h>

/* Fill n samples of a sine at freq Hz, sample rate rate, peak amplitude amp (0..32767). */
void pcm_sine(int16_t *out, size_t n, unsigned rate, unsigned freq, int amp);
/* Peak absolute value and the number of times the signal crosses zero going upward. */
void pcm_stats(const int16_t *s, size_t n, int *peak, unsigned *rising_zero_crossings);
#endif
