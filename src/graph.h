/*
 * graph.h - the test graph: every test from every binary, linked by its
 * dependencies, plus the state of the current run.
 */
#ifndef HXCI_GRAPH_H
#define HXCI_GRAPH_H

#include "config.h"
#include "util.h"

typedef enum hx_status
{
    HX_PENDING,
    HX_READY,
    HX_RUNNING,
    HX_PASS,
    HX_CACHED,

    /* Failed, then passed on a retry. */
    HX_FLAKY,
    HX_FAIL,
    HX_CRASH,
    HX_TIMEOUT,
    HX_ERROR,
    HX_BLOCKED,

    /* The test skipped itself (hxtests_skip), or a dependency did. */
    HX_SKIPPED,

    /* Not started: the run stopped first (--fail-fast, Ctrl+C). */
    HX_NOT_RUN,
    HX_INTERRUPTED,
    HX_STATUS_COUNT
} hx_status;

typedef struct hx_binary
{
    char *path;
    char *suite;

    /* SHA-256 of the file; the [[binaries]] table that found it. */
    char *hash;
    int table;
    hx_kind kind;
} hx_binary;

typedef struct hx_test
{
    char *id;
    char *suite;
    char *name;

    /* The name to pass the binary when it differs ("mod::test" for libtest
     * where the id says "mod.test"), or NULL. */
    char *run_name;
    char *file;
    int line;
    int binary;

    /* Dependencies as listed, then resolved to test indexes. */
    char **dep_ids;
    int *deps;
    int ndeps;
    int *dependents;
    int ndependents;

    long timeout_ms;
    int slots;
    char *lock;
    int outputs;
    char **inputs;
    int ninputs;

    /* Extra attempts after a failure (0 to 3). */
    int retries;

    /* Result cache key (sched.c), or NULL. */
    char *key;

    /* Marked by hx_impact_mark. */
    int affected;

    /* Run state. */
    int selected;
    int waiting;
    hx_status status;
    long ms;
    char *detail;

    /* When it started and ended, in ms from the start of the run. */
    long start_ms;
    long end_ms;

    /* Expected duration (earlier runs) and the critical path from here. */
    double expected;
    double priority;
    int fanout;

    /* Workers it holds while running: slots clamped to -j. */
    int taken;

    /* Attempts made, the last one's duration, and how the first failed. */
    int attempts;
    long attempt_ms;
    hx_status first_status;
    char *first_detail;

    /* Lines shown under a result that is not a pass. */
    hx_vec report;
} hx_test;

typedef struct hx_graph
{
    hx_binary *bins;
    int nbins;
    hx_test *tests;
    int ntests;

    /* Tests sorted by id, for lookups. */
    hx_test **byid;
} hx_graph;

/*
 * Finds the binaries, lists their tests and links the graph. tmp_dir holds
 * the listings while they are read. Dies on any error: a binary that will
 * not list, a duplicate id, an unknown dependency, a cycle.
 *
 * With cache_dir, cache_dir/graph.json keeps each binary's size, mtime,
 * hash and listing: a binary whose size and mtime are unchanged is neither
 * hashed nor listed again, and one whose hash is unchanged is not listed.
 */
void hx_graph_discover(hx_graph *pgraph, const hx_config *pconfig,
                       const char *tmp_dir, const char *cache_dir);

/* Index of the test with this id, or -1. */
int hx_graph_find(const hx_graph *pgraph, const char *id);

/*
 * Marks the tests the selectors name (all when there are none) and, with
 * closure, everything they depend on. Returns how many are selected. Dies
 * on a selector that matches nothing.
 *
 * Selectors: "suite/name", "name" (in any suite), "suite/" (whole suite),
 * or a pattern with '*' / '?' matched against "suite/name".
 */
int hx_graph_select(hx_graph *pgraph, char **selectors, int nselectors,
                    int closure);

/* Adds everything the selected tests depend on to the selection. */
void hx_graph_close(hx_graph *pgraph);

const char *hx_status_name(hx_status status);

#endif
