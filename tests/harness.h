/* SPDX-License-Identifier: Apache-2.0 */
#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H
#include <stdio.h>
#include <stdlib.h>

static int t_fail, t_count;
#define CHECK(c) do { t_count++; if (!(c)) { t_fail++; \
	fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_STR(got, want) do { t_count++; if (strcmp((got), (want))) { t_fail++; \
	fprintf(stderr, "  FAIL %s:%d: got \"%s\" want \"%s\"\n", __FILE__, __LINE__, (got), (want)); } } while (0)
#define TEST_DONE() do { printf("  %d checks, %d failed\n", t_count, t_fail); return t_fail ? 1 : 0; } while (0)
#endif
