/*
 * impact.h - which tests a set of changed files affects.
 *
 * The depfiles of each [[binaries]] table say which sources and headers
 * went into its binaries. A depfile rule whose target is one of the
 * binaries counts for that binary only; any other rule counts for every
 * binary of its table. A binary no depfile speaks for has unknown inputs:
 * all its tests count as affected. Tests whose .inputs match a changed
 * file are affected too, and so is everything that depends on an affected
 * test.
 */
#ifndef HXCI_IMPACT_H
#define HXCI_IMPACT_H

#include "config.h"
#include "graph.h"
#include "util.h"

/*
 * Changed files from git, run in the current directory: what differs
 * between since and the working tree, plus untracked files that are not
 * ignored. Adds absolute paths to pfiles. Dies if git fails.
 */
void hx_changes_git(const char *since, const char *tmp_dir, hx_vec *pfiles);

/* Changed files listed one a line, relative to base. Dies if unreadable. */
void hx_changes_file(const char *path, const char *base, hx_vec *pfiles);

/*
 * Sets ptest->affected on every test the files affect and returns how many
 * there are. Lines worth telling the user (binaries with no known inputs,
 * depfile globs that match nothing) are added to pnotes.
 *
 * With cache_dir, parsed depfiles are kept in cache_dir/impact.txt: a
 * depfile whose size and mtime are unchanged is not read again, and the
 * file is only rewritten when a depfile was added, changed or removed.
 */
int hx_impact_mark(hx_graph *pgraph, const hx_config *pconfig,
                   const hx_vec *pfiles, const char *cache_dir,
                   hx_vec *pnotes);

#endif
