/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Who may do what, in one place.
 *
 * A capability is granted by the path the person started the program from, and by nothing else.
 * That is the only fact the launcher has: the shell resolved a name to a file on the volume, and
 * the person asked for that file. The alternatives are worse. A grant read out of the program's
 * own bytes is a grant the program can rewrite, which is the hole this file closes. A grant keyed
 * by "whatever the shell started" is what let every program rewrite the settings store, and it
 * cannot tell the settings editor from a text editor.
 *
 * Nothing is granted by default. A path that is not in a table below gets what it takes to be a
 * program at all - its own memory, the clock, the screen it draws on, and the files it was given
 * to work on - and nothing more. setting.* then answers PROHIBITED, which the program can report
 * rather than being killed for asking.
 */
#include <kernel.h>
#include <emberix/spark.h>
#include "grants.h"

/* The settings editor: the one program that may rewrite the store, because rewriting the store is
 * its whole job. A program added here is a program the person can use to change the machine's
 * settings from inside a Cup, so the list stays short and every entry is a decision. */
static const char *const setting_editors[] = {
	"/Apps/reg.exe",
	"/Apps/regedit.exe",
};

/* The Win32 imports that reach a file, and so answer to SPARK_CAP_FILE. An import not in this
 * table answers to no capability: it is a window call, a clock call, a string call. */
static const struct {
	const char *dll, *name;
} file_bindings[] = {
	{ "kernel32.dll", "CreateFileW" },
	{ "kernel32.dll", "ReadFile" },
	{ "kernel32.dll", "WriteFile" },
	{ "kernel32.dll", "SetFilePointer" },
	{ "kernel32.dll", "CloseHandle" },
};

/* A path compare that does not care about case: the volume gives back what it stored, and a person
 * types what they like. It compares whole names, so /Apps/xreg.exe is not /Apps/reg.exe. */
static bool same_path(const char *a, const char *b)
{
	if (!a || !b)
		return false;
	while (*a && *b) {
		char x = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
		char y = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
		if (x != y)
			return false;
		a++;
		b++;
	}
	return *a == *b;
}

/* The bit a capability is, the same one cup_cap_bit makes and cup_has_cap reads. Spelled here so
 * this table and its test do not need the scheduler to be linked in. */
static uint32_t bit(uint8_t cap) { return 1u << cap; }

bool win32_program_may_set_setting(const char *path)
{
	for (unsigned i = 0; i < sizeof setting_editors / sizeof setting_editors[0]; i++)
		if (same_path(path, setting_editors[i]))
			return true;
	return false;
}

uint32_t win32_program_caps(const char *path)
{
	uint32_t caps = bit(SPARK_CAP_FILE) | bit(SPARK_CAP_TIME) | bit(SPARK_CAP_CUP);
	if (win32_program_may_set_setting(path))
		caps |= bit(SPARK_CAP_SETTING);
	return caps;
}

uint8_t win32_binding_cap(const char *dll, const char *name)
{
	if (!dll || !name)
		return SPARK_CAP_NONE;
	for (unsigned i = 0; i < sizeof file_bindings / sizeof file_bindings[0]; i++)
		if (!strcmp(file_bindings[i].dll, dll) && !strcmp(file_bindings[i].name, name))
			return SPARK_CAP_FILE;
	return SPARK_CAP_NONE;
}
