/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Spark: the kernel interface every Shape routes to (FLUX manifesto, Part IV).
 *
 * Spark is defined ONCE, in core/lua/ember/spark.lua. tools/sparkgen.py turns that file
 * into build/gen/spark_ids.h (numbers) and build/gen/spark_table.c (this table), so the
 * kernel, the Shape compiler, the Cinder compiler and every script share one list. If the
 * two ever disagree the build stops; there is no second copy to keep in step.
 *
 * A call is described by four numbers and a name: how many arguments, how many results,
 * what it costs, and which capability a Cup must hold to use it. Cost classes come
 * straight from the manifesto's speed rule:
 *   SPARK_COST_CONSTANT  no allocation, no loop over user data: a register-level answer
 *   SPARK_COST_PATH      one route-table probe per path level: O(path depth), no locks
 *   SPARK_COST_BLOCK     may wait for a device or another Cup; may return SPARK_E_AGAIN
 * Nothing in this table interprets Lua: by the time a Cup runs, its Shape is a flat table.
 */
#ifndef EMBERIX_SPARK_H
#define EMBERIX_SPARK_H
#include <emberix/types.h>

#define SPARK_ARGS_MAX 6
#define SPARK_RETS_MAX 3

enum spark_cap {
	SPARK_CAP_NONE = 0, SPARK_CAP_CUP, SPARK_CAP_MEM, SPARK_CAP_FILE,
	SPARK_CAP_SETTING, SPARK_CAP_MESSAGE, SPARK_CAP_TIME, SPARK_CAP_DEVICE,
};

enum spark_cost { SPARK_COST_CONSTANT = 0, SPARK_COST_PATH = 1, SPARK_COST_BLOCK = 2 };

struct spark_call {
	const char *name;         /* "file.open" */
	uint8_t args, rets, cost, cap;
};

struct spark_error {
	const char *name;         /* "PROHIBITED" */
	const char *text;         /* one plain sentence for a person */
};

extern const struct spark_call spark_calls[];
extern const struct spark_error spark_errors[];
extern const char *const spark_group_names[];

const struct spark_call *spark_call_by_name(const char *name, size_t len);
const struct spark_call *spark_call_by_id(unsigned id);
const char *spark_error_name(unsigned code);
const char *spark_error_text(unsigned code);
const char *spark_cost_name(uint8_t cost);

#include "spark_ids.h"    /* build/gen/spark_ids.h: enum spark_call_id, enum spark_error_code */

#endif
