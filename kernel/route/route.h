/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Route-table engine (the heart of a Cup's file policy).
 *
 * A Shape is compiled (userspace, tools/shapec.py today) into one flat binary, "FLXT":
 *   header (68 B) | open-addressing hash table of 20-byte entries | NUL-terminated string pool
 * The kernel loads it with route_table_load(), which validates EVERY field (bounds, limits,
 * hash values, probe placement, path syntax, targets) and refuses anything malformed.
 * After that a decision is O(path depth): one rolling hash, one probe per path level,
 * no allocation, no locks, no interpreter. The table is immutable, so any number of CPUs
 * can read it without synchronisation.
 *
 * Matching: the deepest matching prefix rule wins ("most specific"); an exact rule beats a
 * prefix rule on the same path; no match means DENY (Shapes are default-deny).
 * Tie-break while compiling the same pattern twice: deny beats synthesize beats route.
 */
#ifndef ROUTE_ROUTE_H
#define ROUTE_ROUTE_H
#include <emberix/types.h>
#include "path.h"

#define FLXT_MAGIC      "FLXT"
#define FLXT_VERSION    1
#define FLXT_MAX_RULES  1024
#define FLXT_MAX_SLOTS  4096
#define FLXT_HDR_SIZE   68
#define FLXT_ENT_SIZE   20

enum route_action { ROUTE_DENY = 0, ROUTE_ROUTE = 1, ROUTE_SYNTH = 2 };
enum { RT_KIND_EMPTY = 0, RT_KIND_EXACT = 1, RT_KIND_PREFIX = 2 };
enum { RT_F_LAYERED = 1, RT_F_STAR = 2 };

struct flxt_header {
	char magic[4];
	uint16_t version;
	uint16_t flags;
	uint32_t total_size;
	uint32_t checksum;        /* FNV-1a over the whole blob with this field zeroed */
	uint32_t rule_count;
	uint32_t slots;           /* power of two */
	uint32_t table_off;
	uint32_t strings_off;
	uint32_t strings_len;
	char name[32];            /* NUL padded */
} __packed;

struct flxt_entry {
	uint32_t hash;            /* FNV-1a of the lower-cased prefix */
	uint32_t prefix_off;
	uint16_t prefix_len;
	uint8_t kind;
	uint8_t action;
	uint32_t to_off;
	uint16_t to_len;
	uint8_t flags;
	uint8_t depth;
} __packed;

_Static_assert(sizeof(struct flxt_header) == FLXT_HDR_SIZE, "FLXT header layout");
_Static_assert(sizeof(struct flxt_entry) == FLXT_ENT_SIZE, "FLXT entry layout");

enum route_err {
	ROUTE_E_OK = 0, ROUTE_E_TOO_SMALL, ROUTE_E_MAGIC, ROUTE_E_VERSION, ROUTE_E_SIZE,
	ROUTE_E_CHECKSUM, ROUTE_E_LIMITS, ROUTE_E_LAYOUT, ROUTE_E_ENTRY, ROUTE_E_STRING,
	ROUTE_E_PATH, ROUTE_E_HASH, ROUTE_E_PLACEMENT, ROUTE_E_DUPLICATE, ROUTE_E_COUNT,
};
const char *route_err_str(enum route_err e);

struct route_table {
	const uint8_t *blob;
	size_t size;
	const struct flxt_entry *tab;
	const char *str;
	uint32_t mask;
	uint32_t rules;
	char name[33];
};

enum route_err route_table_load(struct route_table *t, const void *blob, size_t size);

#define ACCESS_READ  1u
#define ACCESS_WRITE 2u

struct route_result {
	enum route_action action;
	uint8_t flags;            /* RT_F_LAYERED: edits must go through the undo journal */
	const char *reason;       /* static, human-readable; set for every answer */
	const char *synth;        /* provider name for ROUTE_SYNTH, may be "" */
	size_t target_len;        /* for ROUTE_ROUTE: strlen of the path written to target */
};

/*
 * path must already be normalized (path_normalize). For ROUTE_ROUTE the real path, such as
 * "/Home/Sam/Documents/a.txt", is written to target. Writes to anything under /Core are
 * denied here no matter what the Shape says (the policy floor).
 */
bool route_lookup(const struct route_table *t, const char *path, size_t len, unsigned access,
		  struct route_result *r, char *target, size_t tsize);

uint32_t route_hash_fold(const char *s, size_t n);
bool route_valid_target(const char *s, size_t n);

#endif
