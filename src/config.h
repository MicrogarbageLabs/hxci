/*
 * config.h - hxci.toml. A small TOML subset: comments, top-level keys,
 * [[binaries]] tables, and string / integer / boolean values.
 *
 *     temp = "build"              # parent of hxci_temp (default: cwd)
 *     keep_runs = 5
 *     jobs = 8                    # default -j (default: CPU count)
 *     cache = true                # reuse earlier passes (default true)
 *     cache_max_mb = 2048         # result cache size limit
 *     cache_days = 30             # entries unused this long are dropped
 *
 *     [[binaries]]
 *     glob = "build/tests/run_tests_*"
 *     kind = "hxtests"            # or "libtest": plain cargo test binaries
 *     depfiles = "build/obj/x.d"  # a glob: Make-style or MSVC JSON
 */
#ifndef HXCI_CONFIG_H
#define HXCI_CONFIG_H

typedef enum hx_kind
{
    HX_KIND_HXTESTS,

    /* A Rust test binary built by cargo's own harness (libtest). */
    HX_KIND_LIBTEST
} hx_kind;

typedef struct hx_config_binary
{
    char *glob;
    char *depfiles;
    hx_kind kind;
    int line;
} hx_config_binary;

typedef struct hx_config
{
    /* Absolute path of the file and of its directory. */
    char *path;
    char *dir;

    /* NULL, -1 and 0 when not set. */
    char *temp;
    int keep_runs;
    int jobs;

    /* 1, 2048 and 30 when not set. */
    int cache;
    int cache_max_mb;
    int cache_days;

    hx_config_binary *binaries;
    int nbinaries;
} hx_config;

/* Absolute path of the nearest hxci.toml at or above dir, or NULL. */
char *hx_config_find(const char *dir);

/* Dies with "path:line: ..." on errors. */
void hx_config_load(hx_config *pconfig, const char *path);

#endif
