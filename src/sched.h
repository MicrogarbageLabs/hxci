/*
 * sched.h - runs the selected tests of a graph: a ready queue fed to -j
 * worker threads, each running one test binary at a time as a child
 * process with a timeout.
 */
#ifndef HXCI_SCHED_H
#define HXCI_SCHED_H

#include <stdio.h>

#include "graph.h"
#include "runs.h"

typedef struct hx_sched_opts
{
    int jobs;
    int fail_fast;

    /* FLAKY counts as failed (exit 1). */
    int strict;
    int keep_outputs;

    /* Passed to tests as HXCI_ASSERT; NULL leaves the harness default. */
    const char *assert_mode;

    /* Absolute path for a JUnit XML copy, or NULL. */
    const char *junit;

    /* Summary JSON to stdout; the per-test lines go to stderr instead. */
    int json;

    /* --events: progress as JSON lines while the run goes, or NULL.
     * Opened by the caller; each line is flushed as it is written. */
    FILE *events;

    /* The result cache directory, or NULL for none; with cache_read 0
     * passes are stored but nothing is taken from it (--no-cache). */
    const char *cache_dir;
    int cache_read;

    /* Where tests run (the hxci.toml directory); .inputs are relative
     * to it. */
    const char *root_dir;
} hx_sched_opts;

/*
 * Prints a line per finished test and a summary; writes summary.json and
 * junit.xml in the run directory and updates <root>/durations.json.
 * Returns the exit code: 0 all passed, 1 anything else, 2 when the
 * --junit file cannot be written, 130 when interrupted.
 */
int hx_sched_run(hx_graph *pgraph, const hx_run *prun,
                 const hx_sched_opts *popts);

/* The last --events line, {"ev":"done",...}; hx_sched_run writes it, and
 * so does a run --affected that found nothing to run (counts NULL). */
void hx_sched_event_done(FILE *pfile, long ms, int code, const int *counts);

#endif
