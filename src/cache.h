/*
 * cache.h - the result cache under hxci_temp/cache:
 *
 *     results/<key>.json    a pass: id, duration, run
 *     outputs/<key>/        out/ of a passed test with .outputs = true
 *
 * A key is the SHA-256 of everything that decides a test's result as far
 * as hxci can see: its binary's hash, its id, the assert mode, the
 * contents of its .inputs files and the keys of its dependencies. Only
 * passes are stored.
 */
#ifndef HXCI_CACHE_H
#define HXCI_CACHE_H

#include "graph.h"

/*
 * The key of ptest; the keys of its dependencies must be set. Input globs
 * are relative to root_dir. assert_mode may be NULL.
 */
char *hx_cache_key(const hx_graph *pgraph, const hx_test *ptest,
                   const char *root_dir, const char *assert_mode);

/*
 * 1 when ptest's key has a stored pass, with what it was in prun (a new
 * string) and pms. For a test with outputs, the stored out/ is copied into
 * out_dir; if that fails, it is a miss.
 */
int hx_cache_lookup(const char *cache_dir, const hx_test *ptest,
                    const char *out_dir, char **prun, long *pms);

/* Stores a pass; for a test with outputs, a copy of out_dir as well. */
void hx_cache_store(const char *cache_dir, const hx_test *ptest,
                    const char *out_dir, const char *run_name);

/*
 * Drops entries unused for max_days, then the least recently used until
 * the cache holds at most max_bytes.
 */
void hx_cache_trim(const char *cache_dir, long long max_bytes, int max_days);

#endif
