/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Spark table lookups. Startup only: a Cup's Shape is compiled to numbers before it runs,
 * so nothing on the hot path calls these. They exist so the kernel can verify a Shape's
 * compiled calls, print a readable name, and refuse a number it does not know.
 * No libc here on purpose: this file is linked into both the kernel and the host tests.
 */
#include <emberix/spark.h>

static bool same_name(const char *a, const char *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return a[n] == '\0';
}

const struct spark_call *spark_call_by_name(const char *name, size_t len)
{
	if (!name || len == 0 || len > 31)
		return NULL;
	for (unsigned i = 0; i < SPARK_CALL_COUNT; i++)
		if (same_name(spark_calls[i].name, name, len))
			return &spark_calls[i];
	return NULL;
}

const struct spark_call *spark_call_by_id(unsigned id)
{
	if (id == 0 || id > SPARK_CALL_COUNT)
		return NULL;
	return &spark_calls[id - 1];      /* ids are contiguous from 1, in table order */
}

const char *spark_error_name(unsigned code)
{
	return code < SPARK_ERROR_COUNT ? spark_errors[code].name : "UNKNOWN";
}

const char *spark_error_text(unsigned code)
{
	return code < SPARK_ERROR_COUNT ? spark_errors[code].text : "an error this build does not know";
}

const char *spark_cost_name(uint8_t cost)
{
	switch (cost) {
	case SPARK_COST_CONSTANT: return "constant";
	case SPARK_COST_PATH: return "path";
	case SPARK_COST_BLOCK: return "block";
	}
	return "?";
}
