/* SPDX-License-Identifier: Apache-2.0 */
/* Needs the compiled Shapes in build/shapes (the Makefile builds them with --var user=Sam first). */
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <kernel.h>
#include "../kernel/route/route.h"
#include "harness.h"

static uint8_t *slurp(const char *path, size_t *n)
{
	FILE *f = fopen(path, "rb");
	if (!f) { fprintf(stderr, "cannot open %s (run via make test)\n", path); exit(2); }
	fseek(f, 0, SEEK_END);
	*n = (size_t)ftell(f);
	rewind(f);
	uint8_t *b = malloc(*n);
	if (fread(b, 1, *n, f) != *n) exit(2);
	fclose(f);
	return b;
}

static char tgt[PATH_MAX_LEN + 8];

static struct route_result look(const struct route_table *t, const char *raw, bool bs, unsigned access)
{
	char np[PATH_MAX_LEN + 1];
	size_t n;
	struct route_result r;
	enum path_err e = path_normalize(raw, strlen(raw), bs, np, sizeof(np), &n);
	CHECK(e == PATH_OK);
	CHECK(route_lookup(t, np, n, access, &r, tgt, sizeof(tgt)));
	CHECK(r.reason != NULL);
	return r;
}

#define EXPECT_ROUTE(t, raw, bs, acc, want) do { struct route_result r_ = look(t, raw, bs, acc); \
	CHECK(r_.action == ROUTE_ROUTE); CHECK_STR(tgt, want); CHECK(r_.target_len == strlen(want)); } while (0)
#define EXPECT_ACTION(t, raw, bs, acc, act) do { struct route_result r_ = look(t, raw, bs, acc); \
	CHECK(r_.action == (act)); } while (0)

static uint32_t fnv_blob(const uint8_t *b, size_t n)
{
	uint32_t h = 0x811C9DC5u;
	for (size_t i = 0; i < n; i++) h = (h ^ ((i >= 12 && i < 16) ? 0 : b[i])) * 0x01000193u;
	return h;
}

static uint64_t rs = 4242;
static uint64_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return rs; }

int main(void)
{
	size_t wn, un;
	uint8_t *wb = slurp("build/shapes/windows-classic.flxt", &wn);
	uint8_t *ub = slurp("build/shapes/unix-style.flxt", &un);
	struct route_table w, u;
	CHECK(route_table_load(&w, wb, wn) == ROUTE_E_OK);
	CHECK(route_table_load(&u, ub, un) == ROUTE_E_OK);
	CHECK_STR(w.name, "Windows Classic");
	CHECK(w.rules == 8);

	/* The four examples from the manifesto. */
	EXPECT_ACTION(&w, "C:\\Windows\\System32\\example.dll", true, ACCESS_READ, ROUTE_DENY);
	EXPECT_ROUTE(&w, "C:\\Users\\Sam\\Documents\\Letter.txt", true, ACCESS_READ, "/Home/Sam/Documents/Letter.txt");
	{
		struct route_result r = look(&w, "C:\\Windows\\explorer.exe", true, ACCESS_WRITE);
		CHECK(r.action == ROUTE_SYNTH);
		CHECK_STR(r.synth, "desktop-shell");
	}
	{
		struct route_result r = look(&w, "HKCU\\Software\\Acme\\Prefs\\Theme", true, ACCESS_WRITE);
		CHECK(r.action == ROUTE_ROUTE && (r.flags & RT_F_LAYERED));
		CHECK_STR(tgt, "/Settings/apps/Acme/Prefs/Theme");
	}
	/* Case-insensitive match, case-preserving output. */
	EXPECT_ROUTE(&w, "c:\\USERS\\sam\\Pictures\\Cat.PNG", true, ACCESS_READ, "/Home/Sam/Pictures/Cat.PNG");
	/* A different user is not Sam: no rule, default deny, with an honest reason. */
	{
		struct route_result r = look(&w, "C:\\Users\\Eve\\Documents\\x.txt", true, ACCESS_READ);
		CHECK(r.action == ROUTE_DENY && strstr(r.reason, "default-deny"));
	}
	/* Most specific wins: System32 deny beats the broader C:\Windows route. */
	EXPECT_ACTION(&w, "C:\\Windows\\System32", true, ACCESS_READ, ROUTE_DENY);
	EXPECT_ACTION(&w, "C:\\Windows\\system32\\drivers\\x.sys", true, ACCESS_READ, ROUTE_DENY);
	EXPECT_ROUTE(&w, "C:\\Windows\\Fonts\\a.ttf", true, ACCESS_READ, "/Core/Windows/Fonts/a.ttf");
	/* Policy floor: reading /Core is fine, writing is PROHIBITED whatever the Shape says. */
	{
		struct route_result r = look(&w, "C:\\Windows\\Fonts\\a.ttf", true, ACCESS_WRITE);
		CHECK(r.action == ROUTE_DENY && strstr(r.reason, "PROHIBITED") && tgt[0] == 0);
	}
	/* Prefix rule also matches the folder itself; '..' tricks cannot dodge a deny. */
	EXPECT_ROUTE(&w, "C:\\Users\\Sam", true, ACCESS_READ, "/Home/Sam");
	EXPECT_ACTION(&w, "C:\\Users\\Sam\\..\\..\\Windows\\System32\\x.dll", true, ACCESS_READ, ROUTE_DENY);
	EXPECT_ROUTE(&w, "C:\\Users\\Sam\\Docs\\..\\Music\\a.mp3", true, ACCESS_READ, "/Home/Sam/Music/a.mp3");
	EXPECT_ACTION(&w, "HKLM\\SYSTEM\\Foo", true, ACCESS_WRITE, ROUTE_DENY);
	EXPECT_ACTION(&w, "D:\\anything", true, ACCESS_READ, ROUTE_DENY);
	EXPECT_ACTION(&w, "", true, ACCESS_READ, ROUTE_DENY);

	/* Unix-style shape. */
	EXPECT_ROUTE(&u, "/home/Sam/notes.md", false, ACCESS_WRITE, "/Home/Sam/notes.md");
	EXPECT_ROUTE(&u, "/usr/bin/ls", false, ACCESS_READ, "/Core/Unix/usr/bin/ls");
	EXPECT_ACTION(&u, "/usr/bin/ls", false, ACCESS_WRITE, ROUTE_DENY);
	EXPECT_ACTION(&u, "/dev/null", false, ACCESS_READ, ROUTE_SYNTH);
	EXPECT_ACTION(&u, "/root/.ssh/id_rsa", false, ACCESS_READ, ROUTE_DENY);
	{
		struct route_result r = look(&u, "/etc/hosts", false, ACCESS_WRITE);
		CHECK(r.action == ROUTE_ROUTE && (r.flags & RT_F_LAYERED));
		CHECK_STR(tgt, "/Settings/unix/hosts");
	}
	/* Output buffer too small is an error, never an overflow. */
	{
		char np[] = "home/Sam/a-very-long-file-name.txt";
		char tiny[8];
		struct route_result r;
		CHECK(!route_lookup(&u, np, strlen(np), ACCESS_READ, &r, tiny, sizeof(tiny)));
	}

	/* ---- the kernel refuses bad tables ---- */
	struct route_table t;
	CHECK(route_table_load(&t, wb, 10) == ROUTE_E_TOO_SMALL);
	CHECK(route_table_load(&t, NULL, 100) == ROUTE_E_TOO_SMALL);
	uint8_t *m = malloc(wn);
	memcpy(m, wb, wn); m[0] = 'X';
	CHECK(route_table_load(&t, m, wn) == ROUTE_E_MAGIC);
	memcpy(m, wb, wn); m[4] = 2;
	CHECK(route_table_load(&t, m, wn) == ROUTE_E_VERSION);
	memcpy(m, wb, wn);
	CHECK(route_table_load(&t, m, wn - 1) == ROUTE_E_SIZE);
	memcpy(m, wb, wn); m[wn - 3] ^= 1;
	CHECK(route_table_load(&t, m, wn) == ROUTE_E_CHECKSUM);

	/* Fuzz: random damage with the checksum repaired, so the deeper checks run. The loader may
	 * accept or reject, but must never crash, and every accepted table must answer lookups safely. */
	int accepted = 0, rejected = 0;
	for (int round = 0; round < 60000; round++) {
		const uint8_t *src = (round & 1) ? ub : wb;
		size_t sn = (round & 1) ? un : wn;
		memcpy(m, src, sn);
		int edits = 1 + (int)(rnd() % 4);
		for (int k = 0; k < edits; k++) {
			size_t pos = (size_t)(rnd() % sn);
			switch (rnd() % 3) {
			case 0: m[pos] ^= (uint8_t)(1u << (rnd() % 8)); break;
			case 1: m[pos] = (uint8_t)rnd(); break;
			default: m[pos] = (uint8_t)(rnd() % 4); break;
			}
		}
		uint32_t sum = fnv_blob(m, sn);
		memcpy(m + 12, &sum, 4);
		enum route_err e = route_table_load(&t, m, sn);
		if (e != ROUTE_E_OK) { rejected++; continue; }
		accepted++;
		static const char *const probes[] = { "c:/windows/system32/x", "c:/users/sam/a/b/c", "usr/bin/x",
			"home/sam/q", "", "etc/hosts", "dev/tty", "hkcu/software/a" };
		for (size_t pi = 0; pi < sizeof(probes) / sizeof(probes[0]); pi++) {
			struct route_result r;
			char out[PATH_MAX_LEN + 8];
			bool ok = route_lookup(&t, probes[pi], strlen(probes[pi]), (unsigned)(rnd() & 3), &r, out, sizeof(out));
			if (ok && r.action == ROUTE_ROUTE) {
				CHECK(r.target_len == strlen(out) && out[0] == '/');
				CHECK(route_valid_target(out + 1, r.target_len - 1));
			}
		}
	}
	printf("  fuzz: %d rejected, %d accepted (still valid) of 60000 mutations\n", rejected, accepted);
	CHECK(rejected > 30000);

	/* Truncations at every length must be rejected. */
	for (size_t cut = 0; cut < wn; cut++)
		CHECK(route_table_load(&t, wb, cut) != ROUTE_E_OK);
	free(m); free(wb); free(ub);
	TEST_DONE();
}
