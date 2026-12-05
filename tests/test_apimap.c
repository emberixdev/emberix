/* SPDX-License-Identifier: Apache-2.0 */
/*
 * API-map loader and resolver, against the maps this tree actually ships.
 * The compiled maps are read from build/maps (override the folder with EMBERIX_MAPS).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <emberix/spark.h>
#include "../kernel/route/apimap.h"
#include "harness.h"

#define MAXBLOB (64 * 1024)
static uint8_t bufs[2][MAXBLOB];

static uint8_t *load_file(const char *name, size_t *size)
{
	static int which;
	const char *dir = getenv("EMBERIX_MAPS");
	char path[512];
	snprintf(path, sizeof(path), "%s/%s.flxm", dir ? dir : "build/maps", name);
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "  cannot open %s (run make apimaps first)\n", path);
		exit(1);
	}
	uint8_t *b = bufs[which++ & 1];
	*size = fread(b, 1, MAXBLOB, f);
	fclose(f);
	return b;
}

/* Recompute the checksum after a deliberate edit, so the test reaches the check it wants. */
static void reseal(uint8_t *b, size_t size)
{
	uint32_t h = 0x811C9DC5u;
	for (size_t i = 12; i < 16; i++)
		b[i] = 0;
	for (size_t i = 0; i < size; i++)
		h = (h ^ b[i]) * 0x01000193u;
	memcpy(b + 12, &h, 4);
}

int main(void)
{
	size_t n = 0;
	uint8_t *blob = load_file("win32", &n);
	struct apimap m;
	enum apimap_err e = apimap_load(&m, blob, n);
	CHECK(e == APIMAP_E_OK);
	if (e != APIMAP_E_OK) {
		fprintf(stderr, "  %s\n", apimap_err_str(e));
		TEST_DONE();
	}
	CHECK_STR(m.name, "Win32");
	CHECK_STR(m.api, "win32");
	CHECK(m.calls == 34);

	struct apimap_result r;
	CHECK(apimap_resolve(&m, "CreateFileW", 11, &r));
	CHECK(r.action == APIMAP_ROUTE);
	CHECK(r.spark == spark_call_by_id(SPARK_FILE_OPEN));
	CHECK(r.detail_len == 9 && !memcmp(r.detail, "file.open", 9));
	CHECK(apimap_resolve(&m, "createfilew", 11, &r));      /* Windows names are case-insensitive */
	CHECK(r.spark == spark_call_by_id(SPARK_FILE_OPEN));

	CHECK(apimap_resolve(&m, "RegSetValueExW", 14, &r));
	CHECK(r.action == APIMAP_ROUTE && r.spark == spark_call_by_id(SPARK_SETTING_SET));

	CHECK(apimap_resolve(&m, "GetTickCount64", 14, &r));
	CHECK(r.action == APIMAP_SYNTH);
	CHECK(r.spark == NULL);
	CHECK(r.detail_len == 9 && !memcmp(r.detail, "cup-clock", 9));

	CHECK(apimap_resolve(&m, "OpenProcess", 11, &r));
	CHECK(r.action == APIMAP_DENY);
	CHECK(r.detail_len > 10);
	CHECK(r.spark == NULL);

	CHECK(!apimap_resolve(&m, "NotARealApi", 11, &r));
	CHECK(!apimap_resolve(&m, "", 0, &r));
	CHECK(!apimap_resolve(&m, "CreateFile", 10, &r));

	/* Every route entry must name a Spark call, and all three answers must appear. */
	unsigned routes = 0, synths = 0, denies = 0;
	for (unsigned i = 0; i <= m.mask; i++) {
		const struct flxm_entry *ent = &m.tab[i];
		if (!ent->name_len)
			continue;
		switch ((enum apimap_action)ent->action) {
		case APIMAP_ROUTE: routes++; CHECK(ent->spark != 0); break;
		case APIMAP_SYNTH: synths++; CHECK(ent->spark == 0); break;
		case APIMAP_DENY: denies++; CHECK(ent->spark == 0); break;
		default: CHECK(0); break;
		}
	}
	CHECK(routes + synths + denies == 34);
	CHECK(routes > synths && synths > 0 && denies > 0);

	/* The POSIX map shares the engine and points at the same Spark numbers. */
	size_t pn = 0;
	uint8_t *pblob = load_file("posix", &pn);
	struct apimap pm;
	CHECK(apimap_load(&pm, pblob, pn) == APIMAP_E_OK);
	CHECK_STR(pm.api, "posix");
	CHECK(apimap_resolve(&pm, "fork", 4, &r));
	CHECK(r.spark == spark_call_by_id(SPARK_CUP_CREATE));
	CHECK(apimap_resolve(&pm, "ptrace", 6, &r));
	CHECK(r.action == APIMAP_DENY);

	/* Malformed input is refused, not trusted. */
	struct apimap junk;
	CHECK(apimap_load(&junk, blob, 8) == APIMAP_E_TOO_SMALL);
	CHECK(apimap_load(&junk, blob, n - 1) == APIMAP_E_SIZE);
	uint8_t *bad = bufs[1];
	memcpy(bad, blob, n);
	bad[0] ^= 0xFF;
	CHECK(apimap_load(&junk, bad, n) == APIMAP_E_MAGIC);
	memcpy(bad, blob, n);
	bad[n - 3] ^= 0x20;                                  /* a byte of the string pool */
	CHECK(apimap_load(&junk, bad, n) == APIMAP_E_CHECKSUM);

	/* Change one letter of a stored call name and reseal: the kernel must catch it by hash,
	 * not trust the checksum alone. */
	uint32_t first_name = 0;
	for (unsigned i = 0; i <= m.mask; i++)
		if (m.tab[i].name_len) {
			first_name = m.tab[i].name_off;
			break;
		}
	CHECK(first_name > 0);
	memcpy(bad, blob, n);
	struct flxm_header *bh = (struct flxm_header *)(void *)bad;
	bad[bh->strings_off + first_name] = 'z';
	reseal(bad, n);
	CHECK(apimap_load(&junk, bad, n) == APIMAP_E_HASH);

	memcpy(bad, blob, n);
	bad[FLXM_HDR_SIZE + 6] = 9;                          /* first entry: action = 9 */
	reseal(bad, n);
	CHECK(apimap_load(&junk, bad, n) == APIMAP_E_ENTRY);

	memcpy(bad, blob, n);
	struct flxm_header *h = (struct flxm_header *)(void *)bad;
	h->slots = 7;                                        /* not a power of two */
	reseal(bad, n);
	CHECK(apimap_load(&junk, bad, n) == APIMAP_E_LIMITS);

	TEST_DONE();
}
