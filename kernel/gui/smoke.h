/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The boot self-test. It runs when the desktop starts, with no typing, and says on the desktop
 * which layers work on THIS machine: the Cinder machine on a program from /Apps, the Ember API
 * and the rasteriser drawing into real pixel buffers, the personality gate on the DLL layer, and
 * the PE loader binding a real program's imports through the kernel's own path.
 *
 * Every line is PASS, FAIL or UNSUPPORTED. UNSUPPORTED means this build does not have that path
 * on the machine (for example it never starts the ring-3 program by itself, and it has no
 * network or sound stream); it is never counted as a pass. The host build of the same file runs
 * the PE's own code through the tested path and so reports PASS for the lines the kernel cannot.
 */
#ifndef GUI_SMOKE_H
#define GUI_SMOKE_H
#include <emberix/types.h>

/* A check that could not run says so in its own words and counts as neither a pass nor a
 * failure: a screen that reads FAIL when nothing is wrong is worse than one that reads NOT RUN. */
enum smoke_state { SMOKE_PASS = 0, SMOKE_FAIL, SMOKE_UNSUPPORTED, SMOKE_NOT_RUN };

struct smoke_line {
	char name[12];
	enum smoke_state state;
	char detail[88];
};

#define SMOKE_LINES 20

/* What a ring 3 line observed, and the judgement it makes from it. Kept apart from the running so
 * the host suite can check every branch of the judgement without a CPU that has a ring 3. */
struct smoke_ring3_facts {
	bool started;      /* the Cup took the program */
	bool finished;     /* it left, one way or the other */
	bool faulted;      /* it left through the fault path rather than an exit */
	int exit_code;
	unsigned frames;
	char why[64];      /* why it did not start, when started is false */
};

/* want_fault: the line's program is meant to fault. Fills `detail` and returns the state. */
enum smoke_state smoke_ring3_verdict(const struct smoke_ring3_facts *f, bool want_fault,
				     const char *path, char *detail, size_t cap);

struct smoke_report {
	struct smoke_line line[SMOKE_LINES];
	unsigned n, pass, fail, unsupported, notrun;
	unsigned imports, denied;      /* the PE's imports bound / refused by the kernel loader */
	unsigned steps;                /* Cinder instructions run for the /Apps program */
	unsigned lamps;                /* Lights Out squares drawn through Ember */
	unsigned triangles;            /* the rasteriser's triangles for the cube */
	unsigned paints, glyphs;       /* host build only: what the PE's GDI calls drew */
	bool host;
	char summary[160];
};

void smoke_run(struct smoke_report *r);
/* Open the "Boot self-test" window and set the status line from a finished report. */
void smoke_show(const struct smoke_report *r);
const struct smoke_report *smoke_last(void);
/* Run, show and log: what the desktop calls at startup and the `smoke` command repeats. */
void smoke_boot(void);

#endif
