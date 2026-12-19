/* runs.c - see runs.h. */
#include "runs.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "plat.h"
#include "util.h"

/* Sorts by time: 20261217-143022-517-a3f1 (date, time, ms, random). */
static char *runs_new_name_(void)
{
    double wall = plat_wall_ms();
    time_t seconds = (time_t)(wall / 1000.0);
    int ms = (int)(wall - (double)seconds * 1000.0);
    struct tm *plocal = localtime(&seconds);
    char stamp[32] = "00000000-000000";

    if (plocal)
        strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", plocal);
    return hx_printf("%s-%03d-%04x", stamp, ms < 0 ? 0 : ms % 1000,
                     (unsigned)rand() & 0xffffu);
}

static int runs_collect_(const char *name, int is_dir, void *puser)
{
    if (is_dir)
        hx_vec_push((hx_vec *)puser, hx_strdup(name));
    return 1;
}

static int runs_sort_newest_(const void *pa, const void *pb)
{
    return strcmp(*(const char *const *)pb, *(const char *const *)pa);
}

static int runs_is_pinned_(const hx_vec *ppinned, const char *name)
{
    int i;

    for (i = 0; i < ppinned->count; i++)
    {
        if (strcmp((const char *)ppinned->items[i], name) == 0)
            return 1;
    }
    return 0;
}

static void runs_prune_(const hx_run *prun, const char *runs_dir,
                        int keep_runs)
{
    hx_vec names = { NULL, 0, 0 };
    hx_vec pinned = { NULL, 0, 0 };
    const char *name;
    char *ptext;
    char *pdir;
    char *plock;
    int kept = 1;
    int i;

    if (keep_runs <= 0)
        return;
    pdir = hx_path_join(prun->root, "pinned.txt");
    ptext = hx_read_file(pdir, NULL);
    free(pdir);
    if (ptext)
        hx_split_lines(ptext, &pinned);
    free(ptext);
    plat_list_dir(runs_dir, runs_collect_, &names);
    if (names.count > 1)
        qsort(names.items, (size_t)names.count, sizeof(void *),
              runs_sort_newest_);

    /* The new run counts as the first one kept. */
    for (i = 0; i < names.count; i++)
    {
        name = (const char *)names.items[i];
        if (strcmp(name, prun->name) == 0 || runs_is_pinned_(&pinned, name))
            continue;
        if (kept < keep_runs)
        {
            kept++;
            continue;
        }
        pdir = hx_path_join(runs_dir, name);
        plock = hx_path_join(pdir, "running.lock");

        /* Running, or a run that crashed: someone may want to look. */
        if (!plat_is_file(plock))
            plat_rmtree(pdir);
        free(plock);
        free(pdir);
    }
    hx_vec_free(&names);
    hx_vec_free(&pinned);
}

void hx_run_start(hx_run *prun, const char *root, int keep_runs)
{
    char *runs_dir = hx_path_join(root, "runs");
    char *ppath;
    char *ptext;
    int tries;

    memset(prun, 0, sizeof *prun);
    prun->root = hx_strdup(root);
    if (plat_mkdirs(runs_dir) != 0)
        hx_die("cannot create %s", runs_dir);
    for (tries = 0; tries < 20; tries++)
    {
        prun->name = runs_new_name_();
        prun->dir = hx_path_join(runs_dir, prun->name);
        if (!plat_is_dir(prun->dir) && plat_mkdir(prun->dir) == 0)
            break;
        free(prun->name);
        free(prun->dir);
        prun->name = NULL;
        prun->dir = NULL;
    }
    if (!prun->dir)
        hx_die("cannot create a run directory in %s", runs_dir);
    ppath = hx_path_join(prun->dir, "running.lock");
    ptext = hx_printf("%ld\n", plat_pid());
    hx_write_file(ppath, ptext);
    free(ppath);
    free(ptext);
    ppath = hx_path_join(root, "last_run.txt");
    ptext = hx_printf("%s\n", prun->name);
    hx_write_file(ppath, ptext);
    free(ppath);
    free(ptext);
    runs_prune_(prun, runs_dir, keep_runs);
    free(runs_dir);
}

void hx_run_finish(hx_run *prun)
{
    char *plock = hx_path_join(prun->dir, "running.lock");

    plat_remove(plock);
    free(plock);
}
