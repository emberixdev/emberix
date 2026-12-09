/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The grant table: the settings store answers to a named program and to nothing else, the file
 * surface answers to a capability bit, and a program that is in neither table gets neither.
 *
 * This is the rule the launcher applies when it builds a Cup, tested where it is written down
 * rather than through a boot: the table is a list and a bit test, and a list is provable here.
 */
#include <stdio.h>
#include <string.h>
#include <emberix/spark.h>
#include "../kernel/core/grants.h"
#include "harness.h"

#define BIT(c) (1u << (c))
#define BASE (BIT(SPARK_CAP_FILE) | BIT(SPARK_CAP_TIME) | BIT(SPARK_CAP_CUP))

int main(void)
{
	/* The settings editor: the store, on top of what a program needs anyway. */
	CHECK(win32_program_may_set_setting("/Apps/reg.exe"));
	CHECK(win32_program_caps("/Apps/reg.exe") == (BASE | BIT(SPARK_CAP_SETTING)));

	/* The window on the same store is the same authority, and its own row: a program added to
	 * this table is a decision, so the table names both of them and neither stands in for the
	 * other. */
	CHECK(win32_program_may_set_setting("/Apps/regedit.exe"));
	CHECK(win32_program_caps("/Apps/regedit.exe") == (BASE | BIT(SPARK_CAP_SETTING)));
	CHECK(!win32_program_may_set_setting("/Apps/regedit.exe.bak"));
	CHECK(!win32_program_may_set_setting("/Apps/reged.exe"));

	/* The same file as a person might type it: case does not decide a grant. */
	CHECK(win32_program_may_set_setting("/apps/REG.EXE"));
	CHECK(win32_program_caps("/apps/Reg.Exe") == (BASE | BIT(SPARK_CAP_SETTING)));

	/* Everything else: a program, no store. Whole-name compares, so a neighbour is not a match. */
	CHECK(!win32_program_may_set_setting("/Apps/notepad.exe"));
	CHECK(!win32_program_may_set_setting("/Apps/xreg.exe"));
	CHECK(!win32_program_may_set_setting("/Apps/reg.exe.bak"));
	CHECK(!win32_program_may_set_setting("/Home/reg.exe"));
	CHECK(!win32_program_may_set_setting("/Apps/"));
	CHECK(!win32_program_may_set_setting(""));
	CHECK(!win32_program_may_set_setting(NULL));
	CHECK(win32_program_caps("/Apps/notepad.exe") == BASE);
	CHECK((win32_program_caps("/Apps/notepad.exe") & BIT(SPARK_CAP_SETTING)) == 0);
	/* A program the kernel starts by name, with no path on the volume, is not the editor. */
	CHECK(!win32_program_may_set_setting("api2.exe"));
	CHECK(win32_program_caps(NULL) == BASE);

	/* The file surface answers to SPARK_CAP_FILE, by name. */
	CHECK(win32_binding_cap("kernel32.dll", "CreateFileW") == SPARK_CAP_FILE);
	CHECK(win32_binding_cap("kernel32.dll", "ReadFile") == SPARK_CAP_FILE);
	CHECK(win32_binding_cap("kernel32.dll", "WriteFile") == SPARK_CAP_FILE);
	CHECK(win32_binding_cap("kernel32.dll", "SetFilePointer") == SPARK_CAP_FILE);
	CHECK(win32_binding_cap("kernel32.dll", "CloseHandle") == SPARK_CAP_FILE);

	/* A window call, a clock call and a string call answer to nothing, so the gate stays out of
	 * their way; and a file call under another library is not the file call we granted. */
	CHECK(win32_binding_cap("user32.dll", "MessageBoxW") == SPARK_CAP_NONE);
	CHECK(win32_binding_cap("kernel32.dll", "GetTickCount") == SPARK_CAP_NONE);
	CHECK(win32_binding_cap("msvcrt.dll", "fopen") == SPARK_CAP_NONE);
	CHECK(win32_binding_cap("user32.dll", "CreateFileW") == SPARK_CAP_NONE);
	CHECK(win32_binding_cap(NULL, "ReadFile") == SPARK_CAP_NONE);
	CHECK(win32_binding_cap("kernel32.dll", NULL) == SPARK_CAP_NONE);
	TEST_DONE();
}
