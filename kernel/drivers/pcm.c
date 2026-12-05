/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "pcm.h"

/* sin(i * 90 / 64 degrees) * 32767 for i = 0..64, from the series; generated with Python's math */
static const int16_t quarter[65] = {
	0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
	12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787,
	21403, 22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683,
	28105, 28510, 28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113, 31356, 31580, 31785,
	31971, 32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757, 32767
};

static int sin256(unsigned phase)      /* phase 0..255 is one turn */
{
	unsigned q = (phase >> 6) & 3, i = phase & 63;
	int v = quarter[(q & 1) ? 64 - i : i];
	return q >= 2 ? -v : v;
}

void pcm_sine(int16_t *out, size_t n, unsigned rate, unsigned freq, int amp)
{
	if (amp > 32767)
		amp = 32767;
	if (amp < 0)
		amp = 0;
	uint64_t acc = 0;                  /* phase in 1/2^32 of a turn */
	uint64_t step = rate ? ((uint64_t)freq << 32) / rate : 0;
	for (size_t i = 0; i < n; i++) {
		unsigned top = (unsigned)(acc >> 24) & 0xFF;     /* 8 bits of phase */
		out[i] = (int16_t)(((int64_t)sin256(top) * amp) / 32767);
		acc += step;
	}
}

void pcm_stats(const int16_t *s, size_t n, int *peak, unsigned *rz)
{
	int pk = 0;
	unsigned z = 0;
	for (size_t i = 0; i < n; i++) {
		int a = s[i] < 0 ? -s[i] : s[i];
		if (a > pk)
			pk = a;
		if (i && s[i - 1] < 0 && s[i] >= 0)
			z++;
	}
	if (peak)
		*peak = pk;
	if (rz)
		*rz = z;
}
