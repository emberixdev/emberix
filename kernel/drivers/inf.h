/* SPDX-License-Identifier: Apache-2.0 */
/*
 * INF files: what a driver says about itself, in a text file the system reads at boot.
 *
 * The format is the one Windows uses for the same job, cut down to the part that matters here:
 * sections in square brackets, keys as key=value, semicolons and hashes for comments. A driver
 * names itself, names the module that implements it, and says which device it is for:
 *
 *   ; the QEMU standard VGA adapter
 *   [driver]
 *   name=display-bochs
 *   module=display_bochs
 *   vendor=0x1234
 *   device=0x1111
 *   order=10
 *
 * Matching is by vendor and device id, or by class code when the ids are 0xFFFF (any). The
 * file lives in /System/Drivers and is a separate file: the shell can install one, list them,
 * and remove one, and the driver manager re-reads them at boot. What the file cannot do is
 * supply code: `module` must name a module the kernel already carries. A file that names one it
 * does not have is refused by name, in the log, rather than silently ignored.
 *
 * The parser is bounded and does not trust its input: every field has a maximum length, the
 * number of drivers is capped, and a line that does not parse is counted and skipped instead of
 * ending the boot. tests/test_inf.c feeds it truncations, garbage and over-long fields.
 */
#ifndef DRIVERS_INF_H
#define DRIVERS_INF_H

#include <emberix/types.h>

#define INF_MAX_DRIVERS 12
#define INF_NAME_MAX    24
#define INF_MODULE_MAX  24
#define INF_MODE_MAX    12
#define INF_MAX_ERRORS  6
#define INF_ERROR_MAX   56

struct inf_driver {
	char name[INF_NAME_MAX + 1];
	char module[INF_MODULE_MAX + 1];
	char source[INF_NAME_MAX + 1];       /* the file it came from */
	char mode[INF_MODE_MAX + 1];         /* display's requested mode, "1024x768", or empty */
	uint16_t vendor, device;             /* 0xFFFF in both means "any" */
	uint16_t class_code;                 /* class<<8 | subclass, 0xFFFF means "any" */
	unsigned order;                      /* lower binds first */
};

struct inf_set {
	struct inf_driver drv[INF_MAX_DRIVERS];
	unsigned count;
	unsigned errors;
	char error[INF_MAX_ERRORS][INF_ERROR_MAX];
};

/* Parses one file. `source` is the file's name, kept so a listing can say where a driver came
 * from. Returns how many drivers the text added; set->errors counts what was refused. */
unsigned inf_parse(struct inf_set *set, const char *text, size_t len, const char *source);
/* The best match for a device: lowest order among those whose ids or class fit. */
const struct inf_driver *inf_match(const struct inf_set *set, uint16_t vendor, uint16_t device,
				   uint16_t class_code);
/* The driver called `name`, or NULL. */
const struct inf_driver *inf_find(const struct inf_set *set, const char *name);
/* Writes one driver back out as INF text. Returns the length, or 0 when it does not fit. */
size_t inf_format(const struct inf_driver *d, char *out, size_t cap);
#endif
