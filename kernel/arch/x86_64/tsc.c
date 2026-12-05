/* SPDX-License-Identifier: Apache-2.0 */
/* TSC calibration against PIT channel 2 (~10 ms gate). Bounded: returns 0 on failure. */
#include <kernel.h>
#include "cpu.h"

#define PIT_HZ 1193182ULL
#define PIT_COUNT 11932u   /* ~10.0 ms */

uint64_t tsc_calibrate_khz(void)
{
	uint8_t gate = inb(0x61);
	outb(0x61, (gate & 0xFC) | 0x01);       /* gate on, speaker off */
	outb(0x43, 0xB0);                        /* ch2, lobyte/hibyte, mode 0 */
	outb(0x42, PIT_COUNT & 0xFF);
	outb(0x42, PIT_COUNT >> 8);

	/* Restart the count: pulse the gate low then high. */
	outb(0x61, inb(0x61) & 0xFE);
	outb(0x61, inb(0x61) | 0x01);

	uint64_t t0 = rdtsc();
	uint64_t spins = 0;
	while (!(inb(0x61) & 0x20)) {
		if (++spins > 50000000ULL) {
			outb(0x61, gate);
			return 0;
		}
	}
	uint64_t t1 = rdtsc();
	outb(0x61, gate);
	return (t1 - t0) * PIT_HZ / PIT_COUNT / 1000;
}
