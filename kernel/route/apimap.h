/* SPDX-License-Identifier: Apache-2.0 */
/*
 * API-map engine: where a foreign API's calls go.
 *
 * A Shape says what a Cup sees of the filesystem. An API map says what it sees of the
 * system calls, using the manifesto's three answers for every call:
 *   DENY        the app gets SPARK_E_PROHIBITED and nothing else happens
 *   ROUTE       the call becomes exactly one Spark call, chosen when the map is compiled
 *   SYNTHESIZE  a named stand-in provider answers inside the Cup
 *
 * A map is compiled by tools/apimapc.py into one flat binary, "FLXM":
 *   header (64 B) | open-addressing table of 20-byte entries | NUL-terminated string pool
 * apimap_load() validates every field (bounds, limits, hash, probe placement, action, the
 * Spark number and its name) and refuses anything malformed. A lookup is one folded-name
 * hash and one probe: no allocation, no locks, no interpreter, so a call decision costs the
 * same at the millionth call as at the first.
 *
 * A name that is not in the map is a DENY: an unknown import is not a licence to guess.
 */
#ifndef ROUTE_APIMAP_H
#define ROUTE_APIMAP_H
#include <emberix/types.h>
#include <emberix/spark.h>

#define FLXM_MAGIC      "FLXM"
#define FLXM_VERSION    1
#define FLXM_MAX_CALLS  512
#define FLXM_MAX_SLOTS  2048
#define FLXM_HDR_SIZE   64
#define FLXM_ENT_SIZE   20
#define FLXM_NAME_MAX   24

enum apimap_action { APIMAP_DENY = 0, APIMAP_ROUTE = 1, APIMAP_SYNTH = 2 };

struct flxm_header {
	char magic[4];
	uint16_t version;
	uint16_t flags;
	uint32_t total_size;
	uint32_t checksum;        /* FNV-1a over the whole blob with this field zeroed */
	uint32_t call_count;
	uint32_t slots;           /* power of two */
	uint32_t table_off;
	uint32_t strings_off;
	uint32_t strings_len;
	uint32_t api_off;         /* where the API name ("win32") starts in the pool */
	char name[FLXM_NAME_MAX]; /* NUL padded, e.g. "Win32" */
} __packed;

struct flxm_entry {
	uint32_t hash;            /* FNV-1a of the ASCII-folded call name */
	uint32_t name_off;
	uint16_t name_len;
	uint8_t action;
	uint8_t spark;            /* Spark call id for ROUTE, 0 otherwise */
	uint32_t to_off;          /* Spark call name, provider name, or deny reason */
	uint16_t to_len;
	uint8_t flags;
	uint8_t pad;
} __packed;

_Static_assert(sizeof(struct flxm_header) == FLXM_HDR_SIZE, "FLXM header layout");
_Static_assert(sizeof(struct flxm_entry) == FLXM_ENT_SIZE, "FLXM entry layout");

enum apimap_err {
	APIMAP_E_OK = 0, APIMAP_E_TOO_SMALL, APIMAP_E_MAGIC, APIMAP_E_VERSION, APIMAP_E_SIZE,
	APIMAP_E_CHECKSUM, APIMAP_E_LIMITS, APIMAP_E_LAYOUT, APIMAP_E_ENTRY, APIMAP_E_STRING,
	APIMAP_E_HASH, APIMAP_E_PLACEMENT, APIMAP_E_DUPLICATE, APIMAP_E_COUNT, APIMAP_E_SPARK,
};
const char *apimap_err_str(enum apimap_err e);

struct apimap {
	const uint8_t *blob;
	size_t size;
	const struct flxm_entry *tab;
	const char *str;
	uint32_t mask;
	uint32_t calls;
	char name[FLXM_NAME_MAX + 1];
	const char *api;
};

enum apimap_err apimap_load(struct apimap *m, const void *blob, size_t size);

struct apimap_result {
	enum apimap_action action;
	const struct spark_call *spark;   /* set for APIMAP_ROUTE */
	const char *detail;               /* provider name, deny reason, or Spark call name */
	size_t detail_len;
};

/*
 * One folded-name probe. Returns false when the map has no such call; the caller must then
 * answer DENY (maps are default-deny). No allocation, no locks, read-only table.
 */
bool apimap_resolve(const struct apimap *m, const char *name, size_t len, struct apimap_result *r);

uint32_t apimap_hash_fold(const char *s, size_t n);
const char *apimap_action_name(enum apimap_action a);

#endif
