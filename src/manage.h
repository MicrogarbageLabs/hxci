/*
 * manage.h - looking after <temp>/hxci_temp: listing runs, pinning them,
 * cleaning up, and the one-time check that git ignores the folder.
 */
#ifndef HXCI_MANAGE_H
#define HXCI_MANAGE_H

/* Prints the runs, newest first, with their state and results. */
int hx_manage_runs(const char *root);

/*
 * Pins (or unpins) a run: its name, a unique prefix of it, or NULL / "last"
 * for the latest. Pinned runs are never deleted.
 */
int hx_manage_pin(const char *root, const char *run, int pin);

/*
 * stale: runs whose process is gone. cache: the cache folder. all: every
 * unpinned run that is not still going, the cache, durations and scratch
 * files. Pinned runs and running runs always stay.
 */
int hx_manage_clean(const char *root, int stale, int cache, int all);

/*
 * When hxci_temp has just been created inside a git work tree that does
 * not ignore it, prints a warning. Quiet when git is missing or the folder
 * is not in a work tree.
 */
void hx_manage_git_check(const char *root, const char *tmp_dir);

/* The latest run's name from last_run.txt, or NULL. */
char *hx_manage_last_run(const char *root);

#endif
