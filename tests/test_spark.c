/* SPDX-License-Identifier: Apache-2.0 */
/* Spark table: the generated C table must describe exactly the Lua definition it came from. */
#include <string.h>
#include <emberix/spark.h>
#include "harness.h"

static int group_index(const char *name)
{
	const char *dot = strchr(name, '.');
	if (!dot)
		return -1;
	size_t glen = (size_t)(dot - name);
	for (unsigned i = 0; i < SPARK_GROUP_COUNT; i++) {
		if (strlen(spark_group_names[i]) == glen && !memcmp(spark_group_names[i], name, glen))
			return (int)i;
	}
	return -1;
}

int main(void)
{
	/* 60 calls in 11 groups: the console group (gui.console, con.write, con.key, con.release)
	 * was added with the text-mode shell, which owns the screen instead of a window. */
	CHECK(SPARK_CALL_COUNT == 60);
	CHECK(SPARK_ERROR_COUNT == 16);
	CHECK(SPARK_GROUP_COUNT == 11);

	int last_group = -1, costs[3] = { 0, 0, 0 };
	for (unsigned i = 1; i <= SPARK_CALL_COUNT; i++) {
		const struct spark_call *c = spark_call_by_id(i);
		CHECK(c == &spark_calls[i - 1]);
		CHECK(c && c->name && c->name[0]);
		if (!c)
			continue;
		CHECK(c->args <= SPARK_ARGS_MAX);
		CHECK(c->rets <= SPARK_RETS_MAX);
		CHECK(c->cost <= SPARK_COST_BLOCK);
		CHECK(c->cap <= SPARK_CAP_DEVICE);
		if (c->cost <= SPARK_COST_BLOCK)
			costs[c->cost]++;
		int gi = group_index(c->name);
		CHECK(gi >= 0);
		CHECK(gi >= last_group);                       /* ids are in group order */
		last_group = gi;
		CHECK(strchr(c->name, '.') != NULL);           /* group.action */
		for (const char *p = c->name; *p; p++)
			CHECK(!(*p >= 'A' && *p <= 'Z'));      /* names are lower case */
		for (unsigned j = 1; j <= SPARK_CALL_COUNT; j++)          /* names are unique */
			if (j != i)
				CHECK(strcmp(c->name, spark_calls[j - 1].name) != 0);
	}
	CHECK(costs[0] + costs[1] + costs[2] == (int)SPARK_CALL_COUNT);
	CHECK(costs[SPARK_COST_CONSTANT] >= 8);            /* the fast answers really are common */

	CHECK(spark_call_by_id(0) == NULL);
	CHECK(spark_call_by_id(SPARK_CALL_COUNT + 1) == NULL);

	CHECK(spark_call_by_name("file.open", 9) == &spark_calls[SPARK_FILE_OPEN - 1]);
	CHECK(spark_call_by_name("time.now", 8) == &spark_calls[SPARK_TIME_NOW - 1]);
	CHECK(spark_call_by_name("file.open", 8) == NULL);      /* a prefix is not a name */
	CHECK(spark_call_by_name("FILE.OPEN", 9) == NULL);      /* Spark names are exact */
	CHECK(spark_call_by_name("file.openn", 10) == NULL);
	CHECK(spark_call_by_name("", 0) == NULL);
	CHECK(spark_call_by_name(NULL, 3) == NULL);

	CHECK_STR(spark_error_name(SPARK_E_PROHIBITED), "PROHIBITED");
	CHECK_STR(spark_error_name(SPARK_E_OK), "OK");
	CHECK(strlen(spark_error_text(SPARK_E_PROHIBITED)) > 10);
	CHECK_STR(spark_error_name(SPARK_ERROR_COUNT + 5), "UNKNOWN");
	CHECK_STR(spark_error_text(SPARK_ERROR_COUNT + 5), "an error this build does not know");
	for (unsigned i = 0; i < SPARK_ERROR_COUNT; i++) {
		CHECK(spark_errors[i].name[0] >= 'A' && spark_errors[i].name[0] <= 'Z');
		CHECK(strlen(spark_errors[i].text) > 5);
	}

	CHECK_STR(spark_cost_name(SPARK_COST_CONSTANT), "constant");
	CHECK_STR(spark_cost_name(SPARK_COST_PATH), "path");
	CHECK_STR(spark_cost_name(SPARK_COST_BLOCK), "block");
	CHECK_STR(spark_cost_name(9), "?");

	/* The calls the route story rests on must exist and cost what the design says. */
	CHECK(spark_call_by_id(SPARK_ROUTE_DECIDE)->cost == SPARK_COST_PATH);
	CHECK(spark_call_by_id(SPARK_FILE_OPEN)->cap == SPARK_CAP_FILE);
	CHECK(spark_call_by_id(SPARK_TIME_MONO)->cap == SPARK_CAP_NONE);

	TEST_DONE();
}
