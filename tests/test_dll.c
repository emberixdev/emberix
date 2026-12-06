/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The system DLL registry, against the table this tree actually builds:
 * build/gen/dll_builtin.c, compiled from core/lua/dll/<name>.lua by apimapc.py and dlltable.py.
 *
 * The point of these checks is the three answers staying distinct. A program that asks for a
 * library this system does not have must get "module not found"; a program that asks a real
 * library for an export it does not have must get "procedure not found"; a program that calls
 * something the map refuses must get the map's refusal, not a missing-export error.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/core/dll.h"
#include "harness.h"

static struct dll_registry reg;

static const char *canon(const char *in)
{
	static char out[DLL_NAME_MAX];
	if (!dll_canon(in, strlen(in), out, sizeof(out)))
		return "<refused>";
	return out;
}

static enum dll_status one_import(const char *mod, const char *proc, struct apimap_result *r)
{
	struct dll_module *m = NULL;
	return dll_resolve(&reg, mod, strlen(mod), proc, strlen(proc), r, &m);
}

int main(void)
{
	/* ---------- the registry the kernel image is built with ---------- */
	CHECK(dll_registry_init(&reg, dll_builtin, dll_builtin_count));
	CHECK(reg.count == 2);
	if (!reg.count) {
		fprintf(stderr, "  %s\n", reg.why ? reg.why : "?");
		TEST_DONE();
	}
	CHECK_STR(reg.mod[0].name, "kernel32.dll");
	CHECK_STR(reg.mod[1].name, "user32.dll");
	/* 23 names plus the four console names the shell path needed: AllocConsole, GetStdHandle,
	 * ReadConsoleInputW and FreeConsole (WriteConsoleW was already one of the 23). */
	CHECK(dll_export_count(&reg.mod[0]) == 27);
	CHECK(dll_export_count(&reg.mod[1]) == 7);
	CHECK(reg.mod[0].refs == 0);

	/* ---------- how a name is matched ---------- */
	CHECK_STR(canon("kernel32"), "kernel32.dll");
	CHECK_STR(canon("KERNEL32.DLL"), "kernel32.dll");
	CHECK_STR(canon("Kernel32.dll"), "kernel32.dll");
	CHECK_STR(canon("C:\\Windows\\System32\\kernel32.dll"), "kernel32.dll");
	CHECK_STR(canon("system32/user32"), "user32.dll");
	CHECK_STR(canon("api-ms-win-core-file-l1-1-0"), "api-ms-win-core-file-l1-1-0.dll");
	CHECK_STR(canon("a b.dll"), "<refused>");
	CHECK_STR(canon(""), "<refused>");
	CHECK_STR(canon("kernel32.dll*"), "<refused>");
	CHECK_STR(canon("this-name-is-far-too-long-to-be-a-library"), "<refused>");

	/* the same module however the program spells it */
	CHECK(dll_find(&reg, "kernel32", 8) == &reg.mod[0]);
	CHECK(dll_find(&reg, "KERNEL32.DLL", 12) == &reg.mod[0]);
	CHECK(dll_find(&reg, "C:\\x\\Kernel32.dll", strlen("C:\\x\\Kernel32.dll")) == &reg.mod[0]);
	CHECK(dll_find(&reg, "user32.dll", 10) == &reg.mod[1]);
	CHECK(dll_find(&reg, "ntdll.dll", 9) == NULL);

	/* ---------- loading: references, and the missing library ---------- */
	enum dll_status st = DLL_OK;
	struct dll_module *m = dll_load(&reg, "kernel32", 8, &st);
	CHECK(m == &reg.mod[0] && st == DLL_OK && m->refs == 1);
	CHECK(dll_load(&reg, "KERNEL32.DLL", 12, &st) == &reg.mod[0] && m->refs == 2);
	dll_unload(m);
	dll_unload(m);
	CHECK(m->refs == 0);
	dll_unload(m);
	CHECK(m->refs == 0);

	st = DLL_OK;
	CHECK(dll_load(&reg, "shell32.dll", 11, &st) == NULL);
	CHECK(st == DLL_E_NOT_FOUND);
	CHECK(dll_status_error(st) == DLL_WIN_MOD_NOT_FOUND);
	CHECK(dll_status_error(st) == 126);

	st = DLL_OK;
	CHECK(dll_load(&reg, "bad name", 8, &st) == NULL);
	CHECK(st == DLL_E_BAD_NAME);
	CHECK(dll_status_error(st) == 126);

	/* ---------- exports: the three answers stay distinct ---------- */
	struct apimap_result r;
	CHECK(one_import("kernel32.dll", "CreateFileW", &r) == DLL_OK);
	CHECK(r.action == APIMAP_ROUTE);
	CHECK(r.spark != NULL);
	CHECK(r.detail_len == 9 && memcmp(r.detail, "file.open", 9) == 0);

	CHECK(one_import("KERNEL32", "GetCurrentProcessId", &r) == DLL_OK);
	CHECK(r.action == APIMAP_SYNTH);
	CHECK(r.detail_len == 6 && memcmp(r.detail, "cup-id", 6) == 0);

	CHECK(one_import("kernel32.dll", "CreateProcessW", &r) == DLL_OK);
	CHECK(r.action == APIMAP_DENY);

	/* a real library, an export it does not have */
	st = one_import("kernel32.dll", "Frobnicate", &r);
	CHECK(st == DLL_E_PROC_NOT_FOUND);
	CHECK(dll_status_error(st) == DLL_WIN_PROC_NOT_FOUND);
	CHECK(dll_status_error(st) == 127);

	/* a library this system does not have at all */
	st = one_import("shell32.dll", "ShellExecuteW", &r);
	CHECK(st == DLL_E_NOT_FOUND);
	CHECK(dll_status_error(st) == 126);

	/* known module, nothing implemented in it: the module loads, the export does not */
	struct dll_module *u = dll_load(&reg, "user32", 6, &st);
	CHECK(u == &reg.mod[1]);
	CHECK(one_import("user32.dll", "OpenWindowStationW", &r) == DLL_E_PROC_NOT_FOUND);
	CHECK(one_import("user32.dll", "MessageBoxW", &r) == DLL_OK);
	CHECK(r.action == APIMAP_SYNTH);
	dll_unload(u);
	CHECK(u->refs == 0);

	/* a refused call is still a successful resolution: the map decides, not the registry */
	CHECK(one_import("user32.dll", "CreateWindowExW", &r) == DLL_OK);
	CHECK(r.action == APIMAP_DENY);
	CHECK(r.detail_len > 0);

	/* ---------- the last error belongs to the program, not the library ---------- */
	struct app_state a, b;
	app_state_init(&a, 3);
	app_state_init(&b, 4);
	CHECK(app_last_error(&a) == 0 && app_last_error(&b) == 0);
	app_set_last_error(&a, 126);
	CHECK(app_last_error(&a) == 126);
	CHECK(app_last_error(&b) == 0);
	app_set_last_error(&b, -1);
	CHECK(app_last_error(&b) == -1 && app_last_error(&a) == 126);
	CHECK(app_last_error(NULL) == 0);
	app_set_last_error(NULL, 5);

	/* ---------- a corrupt module table is refused, and says which ---------- */
	uint8_t junk[8] = { 'F', 'L', 'X', 'M', 1, 0, 0, 0 };
	struct dll_builtin bad[1] = { { "kernel32.dll", junk, sizeof(junk) } };
	struct dll_registry r2;
	CHECK(!dll_registry_init(&r2, bad, 1));
	CHECK(r2.why != NULL);
	CHECK_STR(r2.failed, "kernel32.dll");
	CHECK(!dll_registry_init(&r2, NULL, 0));
	CHECK(r2.why != NULL);

	/* an empty table is refused, and so is a registry that was never given one */
	CHECK(!dll_registry_init(&r2, dll_builtin, 0));
	CHECK(r2.why != NULL);

	TEST_DONE();
}
