/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The INF reader: a good file, a hostile one, and the match rule that decides which driver a
 * device gets. Everything here is text, so the cases are the ones a person could actually type.
 */
#include <stdio.h>
#include <string.h>
#include "../kernel/drivers/inf.h"
#include "harness.h"

static unsigned parse(struct inf_set *set, const char *text)
{
	memset(set, 0, sizeof(*set));
	return inf_parse(set, text, strlen(text), "test.inf");
}

int main(void)
{
	struct inf_set set;

	/* the shape the system ships */
	const char *good =
		"; a comment\n"
		"# another\n"
		"\n"
		"[driver]\n"
		"name=display-bochs\n"
		"module=display_bochs\n"
		"vendor=0x1234\n"
		"device=0x1111\n"
		"order=10\n"
		"mode=1024x768\n"
		"\n"
		"[driver]\n"
		"name=display-generic\n"
		"module=display_generic\n"
		"class=0x0300\n"
		"order=100\n";
	CHECK(parse(&set, good) == 2);
	CHECK(set.errors == 0);
	CHECK(set.count == 2);
	CHECK(strcmp(set.drv[0].name, "display-bochs") == 0);
	CHECK(strcmp(set.drv[0].module, "display_bochs") == 0);
	CHECK(set.drv[0].vendor == 0x1234 && set.drv[0].device == 0x1111);
	CHECK(set.drv[0].order == 10);
	CHECK(strcmp(set.drv[0].mode, "1024x768") == 0);
	CHECK(strcmp(set.drv[0].source, "test.inf") == 0);
	CHECK(set.drv[1].vendor == 0xFFFF && set.drv[1].device == 0xFFFF);
	CHECK(set.drv[1].class_code == 0x0300);

	/* matching: the exact device wins over the class rule, whatever the order */
	const struct inf_driver *m = inf_match(&set, 0x1234, 0x1111, 0x0300);
	CHECK(m && strcmp(m->name, "display-bochs") == 0);
	m = inf_match(&set, 0x1002, 0x5555, 0x0300);
	CHECK(m && strcmp(m->name, "display-generic") == 0);
	CHECK(inf_match(&set, 0x1002, 0x5555, 0x0200) == NULL);
	CHECK(inf_find(&set, "display-generic") == m);
	CHECK(inf_find(&set, "nothing") == NULL);

	/* order decides between two class rules */
	const char *orders =
		"[driver]\nname=slow\nmodule=a\nclass=0x0300\norder=50\n"
		"[driver]\nname=fast\nmodule=b\nclass=0x0300\norder=5\n";
	CHECK(parse(&set, orders) == 2);
	m = inf_match(&set, 1, 2, 0x0300);
	CHECK(m && strcmp(m->name, "fast") == 0);

	/* CRLF line endings, and no newline at the end of the file */
	const char *crlf = "[driver]\r\nname=x\r\nmodule=y\r\nvendor=1\r\ndevice=2\r\n";
	CHECK(parse(&set, crlf) == 1);
	CHECK(strcmp(set.drv[0].name, "x") == 0);
	CHECK(set.drv[0].vendor == 1 && set.drv[0].device == 2);

	/* a driver with no module is refused, and says so */
	const char *nomod = "[driver]\nname=lonely\nvendor=1\ndevice=2\n";
	CHECK(parse(&set, nomod) == 0);
	CHECK(set.errors == 1);

	/* a name that does not fit is refused, not truncated */
	const char *toolong =
		"[driver]\nname=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\nmodule=m\n";
	CHECK(parse(&set, toolong) == 0);
	CHECK(set.errors >= 1);

	/* numbers that are not numbers, and values past 16 bits */
	const char *badnum = "[driver]\nname=a\nmodule=m\nvendor=0x10000\ndevice=abc\norder=x\n";
	CHECK(parse(&set, badnum) == 1);        /* the driver still parses: only its keys failed */
	CHECK(set.errors == 3);
	CHECK(set.drv[0].vendor == 0xFFFF && set.drv[0].device == 0xFFFF);

	/* an unknown key is reported and ignored, not fatal */
	const char *unknown = "[driver]\nname=a\nmodule=m\ncolour=blue\n";
	CHECK(parse(&set, unknown) == 1);
	CHECK(set.errors == 1);
	CHECK(set.count == 1);

	/* a line with no '=' is a refusal, and the file still yields its driver */
	const char *junk = "this is not a driver file\n[driver]\nname=a\nmodule=m\n";
	CHECK(parse(&set, junk) == 1);
	CHECK(set.errors == 1);

	/* keys outside [driver] are ignored: someone else's section */
	const char *other = "[strings]\nname=not-a-driver\n[driver]\nname=a\nmodule=m\n";
	CHECK(parse(&set, other) == 1);
	CHECK(strcmp(set.drv[0].name, "a") == 0);

	/* the cap holds: 40 drivers in, INF_MAX_DRIVERS out, and the rest counted */
	char many[4096];
	size_t used = 0;
	for (unsigned i = 0; i < 40; i++)
		used += (size_t)snprintf(many + used, sizeof(many) - used,
					 "[driver]\nname=d%u\nmodule=m\n", i);
	CHECK(parse(&set, many) == INF_MAX_DRIVERS);
	CHECK(set.errors >= 1);

	/* the format writes a file that parses back to the same driver */
	const char *round = "[driver]\nname=display-bochs\nmodule=display_bochs\n"
			    "vendor=0x1234\ndevice=0x1111\norder=10\nmode=800x600\n";
	CHECK(parse(&set, round) == 1);
	char out[256];
	size_t n = inf_format(&set.drv[0], out, sizeof(out));
	CHECK(n > 0);
	struct inf_set again;
	memset(&again, 0, sizeof(again));
	CHECK(inf_parse(&again, out, n, "written.inf") == 1);
	CHECK(strcmp(again.drv[0].name, "display-bochs") == 0);
	CHECK(strcmp(again.drv[0].module, "display_bochs") == 0);
	CHECK(again.drv[0].vendor == 0x1234 && again.drv[0].device == 0x1111);
	CHECK(again.drv[0].order == 10);
	CHECK(strcmp(again.drv[0].mode, "800x600") == 0);
	CHECK(strcmp(again.drv[0].source, "written.inf") == 0);

	/* a buffer too small for the file yields nothing rather than half a driver */
	CHECK(inf_format(&set.drv[0], out, 8) == 0);
	TEST_DONE();
}
