/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The profiles the logon screen offers.
 *
 * There is no password here and there is not going to be one. This system has one kernel, one
 * filesystem and no isolation between the people who use it, so a password would be a pause and a
 * promise it cannot keep. A profile is a name and the settings that belong to it; the logon screen
 * is a chooser. What it does not do is keep anything secret - anyone who can read the disk can read
 * the list, and anyone who can run a program here can read it too.
 */
#ifndef CORE_PROFILE_H
#define CORE_PROFILE_H
#include <emberix/types.h>

#define EB_PROFILE_NAME_MAX 24
#define EB_PROFILE_MAX      8

struct eb_profile {
	char name[EB_PROFILE_NAME_MAX];  /* what the chooser shows, 1..23 characters */
	uint8_t theme;                   /* the desktop theme this profile starts with */
	bool admin;                      /* may change machine settings; not a security boundary */
};

/* The list is fixed at build time for now: the machine has one first-boot state and no writable
 * system volume yet. It becomes a file read when there is a volume to read it from. */
unsigned eb_profile_count(void);
const struct eb_profile *eb_profile_at(unsigned i);
int eb_profile_find(const char *name);           /* -1 when there is no such name */
bool eb_profile_valid_name(const char *name);
unsigned eb_profile_current(void);
bool eb_profile_choose(unsigned i);              /* false for an index that is not there */

#endif
