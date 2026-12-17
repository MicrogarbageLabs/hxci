/*
 * runs.h - run directories under <temp>/hxci_temp:
 *
 *     last_run.txt          name of the latest run
 *     pinned.txt            run names that are never deleted, one a line
 *     runs/<name>/          one per run; running.lock while it runs
 *     tmp/                  scratch files (listings)
 */
#ifndef HXCI_RUNS_H
#define HXCI_RUNS_H

typedef struct hx_run
{
    /* Absolute paths: .../hxci_temp and .../hxci_temp/runs/<name>. */
    char *root;
    char *name;
    char *dir;
} hx_run;

/*
 * Creates the run directory and its lock, records it in last_run.txt, then
 * deletes old runs so that keep_runs remain (0 keeps all). Runs that are
 * pinned or still hold running.lock are never deleted.
 */
void hx_run_start(hx_run *prun, const char *root, int keep_runs);
void hx_run_finish(hx_run *prun);

#endif
