/* SPDX-License-Identifier: Apache-2.0 */
/* CMOS real-time clock. Bounded loops: a missing or stuck RTC returns false, never hangs. */
#include <kernel.h>
#include "cpu.h"
#include "../../time/etime.h"

static uint8_t cmos(uint8_t reg)
{
	outb(0x70, reg);
	return inb(0x71);
}

static bool update_in_progress(void)
{
	return cmos(0x0A) & 0x80;
}

static void read_once(struct rtc_raw *r)
{
	r->sec = cmos(0x00); r->min = cmos(0x02); r->hour = cmos(0x04);
	r->day = cmos(0x07); r->month = cmos(0x08); r->year = cmos(0x09);
	r->century = cmos(0x32); r->status_b = cmos(0x0B);
}

bool rtc_read(struct ember_date *out)
{
	struct rtc_raw a, b;
	for (int tries = 0; tries < 10; tries++) {
		for (int spin = 0; spin < 100000 && update_in_progress(); spin++)
			cpu_relax();
		read_once(&a);
		for (int spin = 0; spin < 100000 && update_in_progress(); spin++)
			cpu_relax();
		read_once(&b);
		if (!memcmp(&a, &b, sizeof(a)))
			return etime_from_rtc(&a, out);
	}
	return false;
}
