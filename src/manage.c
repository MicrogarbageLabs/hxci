/* manage.c - see manage.h. */
#include "manage.h"

#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "plat.h"
#include "util.h"

#define HX_GIT_CHECK_MS 10000L

typedef enum manage_state
{
    MANAGE_DONE,
    MANAGE_RUNNING,
    MANAGE_STALE
} manage_state;

static int manage_collect_(const char *name, int is_dir, void *puser)
{
    if (is_dir)
        hx_vec_push((hx_vec *)puser, hx_strdup(name));
    return 1;
}

static int manage_sort_newest_(const void *pa, const void *pb)
{
    return strcmp(*(const char *const *)pb, *(const char *const *)pa);
}

/* Run names, newest first. */
static void manage_list_(const char *root, hx_vec *pnames)
{
    char *pruns = hx_path_join(root, "runs");

    plat_list_dir(pruns, manage_collect_, pnames);
    if (pnames->count > 1)
        qsort(pnames->items, (size_t)pnames->count, sizeof(void *),
              manage_sort_newest_);
    free(pruns);
}

static void manage_pinned_(const char *root, hx_vec *ppinned)
{
    char *ppath = hx_path_join(root, "pinned.txt");
    char *ptext = hx_read_file(ppath, NULL);
    hx_vec lines = { NULL, 0, 0 };
    int i;

    if (ptext)
        hx_split_lines(ptext, &lines);
    for (i = 0; i < lines.count; i++)
    {
        if (((const char *)lines.items[i])[0])
            hx_vec_push(ppinned, hx_strdup((const char *)lines.items[i]));
    }
    hx_vec_free(&lines);
    free(ptext);
    free(ppath);
}

static int manage_has_(const hx_vec *pnames, const char *name)
{
    int i;

    for (i = 0; i < pnames->count; i++)
    {
        if (strcmp((const char *)pnames->items[i], name) == 0)
            return 1;
    }
    return 0;
}

static void manage_save_pinned_(const char *root, const hx_vec *ppinned)
{
    hx_buf text = { NULL, 0, 0 };
    char *ppath = hx_path_join(root, "pinned.txt");
    int i;

    for (i = 0; i < ppinned->count; i++)
        hx_buf_addf(&text, "%s\n", (const char *)ppinned->items[i]);
    if (hx_write_file(ppath, text.data ? text.data : "") != 0)
        hx_die("cannot write %s", ppath);
    hx_buf_free(&text);
    free(ppath);
}

/* A run with running.lock is going if the process named in it is. */
static manage_state manage_state_(const char *root, const char *name)
{
    char *plock = hx_printf("%s/runs/%s/running.lock", root, name);
    char *ptext = hx_read_file(plock, NULL);
    manage_state state = MANAGE_DONE;
    long pid;

    if (ptext)
    {
        pid = strtol(ptext, NULL, 10);
        state = pid > 0 && plat_pid_alive(pid) ? MANAGE_RUNNING : MANAGE_STALE;
    }
    free(ptext);
    free(plock);
    return state;
}

char *hx_manage_last_run(const char *root)
{
    char *ppath = hx_path_join(root, "last_run.txt");
    char *ptext = hx_read_file(ppath, NULL);
    size_t len;

    free(ppath);
    if (!ptext)
        return NULL;
    len = strcspn(ptext, "\r\n");
    ptext[len] = '\0';
    if (len == 0)
    {
        free(ptext);
        return NULL;
    }
    return ptext;
}

/* "8 passed, 1 failed" from a run's summary.json, or NULL. */
static char *manage_results_(const char *root, const char *name)
{
    static const struct
    {
        const char *key;
        const char *word;
    } parts[] = { { "pass", "passed" },       { "cached", "cached" },
                  { "flaky", "flaky" },
                  { "fail", "failed" },       { "crash", "crashed" },
                  { "timeout", "timed out" }, { "error", "could not run" },
                  { "blocked", "blocked" },   { "skipped", "skipped" },
                  { "notrun", "not run" },    { "interrupted", "interrupted" } };
    const hx_json *pcounts;
    hx_json *pdoc;
    hx_buf text = { NULL, 0, 0 };
    char message[128];
    char *ppath = hx_printf("%s/runs/%s/summary.json", root, name);
    char *ptext = hx_read_file(ppath, NULL);
    size_t i;
    int count;

    free(ppath);
    if (!ptext)
        return NULL;
    pdoc = hx_json_parse(ptext, message, sizeof message);
    free(ptext);
    pcounts = pdoc ? hx_json_get(pdoc, "counts") : NULL;
    for (i = 0; pcounts && i < sizeof parts / sizeof parts[0]; i++)
    {
        count = (int)hx_json_num(pcounts, parts[i].key, 0);
        if (count || i == 0)
            hx_buf_addf(&text, "%s%d %s", text.len ? ", " : "", count,
                        parts[i].word);
    }
    hx_json_free(pdoc);
    return text.data;
}

int hx_manage_runs(const char *root)
{
    hx_vec names = { NULL, 0, 0 };
    hx_vec pinned = { NULL, 0, 0 };
    const char *name;
    const char *state;
    char *plast = hx_manage_last_run(root);
    char *presults;
    int npinned = 0;
    int i;

    manage_list_(root, &names);
    manage_pinned_(root, &pinned);
    for (i = 0; i < names.count; i++)
    {
        name = (const char *)names.items[i];
        switch (manage_state_(root, name))
        {
        case MANAGE_RUNNING:
            state = "running";
            break;
        case MANAGE_STALE:
            state = "stale";
            break;
        default:
            state = "";
            break;
        }
        presults = manage_results_(root, name);
        if (manage_has_(&pinned, name))
            npinned++;
        printf("%-26s %-7s %-8s %s%s\n", name,
               manage_has_(&pinned, name) ? "pinned" : "", state,
               presults ? presults : "",
               plast && strcmp(plast, name) == 0 ? "  (last)" : "");
        free(presults);
    }
    printf("hxci: %d run%s, %d pinned, in %s/runs\n", names.count,
           names.count == 1 ? "" : "s", npinned, root);
    hx_vec_free(&names);
    hx_vec_free(&pinned);
    free(plast);
    return 0;
}

/* A run by name, unique prefix, or "last"; dies if there is none. */
static char *manage_find_(const char *root, const char *run)
{
    hx_vec names = { NULL, 0, 0 };
    const char *found = NULL;
    char *presult;
    size_t len;
    int matches = 0;
    int i;

    if (!run || strcmp(run, "last") == 0)
    {
        presult = hx_manage_last_run(root);
        if (!presult)
            hx_die("no runs yet in %s", root);
        return presult;
    }
    manage_list_(root, &names);
    len = strlen(run);
    for (i = 0; i < names.count; i++)
    {
        if (strcmp((const char *)names.items[i], run) == 0)
        {
            found = (const char *)names.items[i];
            matches = 1;
            break;
        }
        if (strncmp((const char *)names.items[i], run, len) == 0)
        {
            found = (const char *)names.items[i];
            matches++;
        }
    }
    if (matches == 0)
        hx_die("no run '%s' in %s/runs (see hxci runs)", run, root);
    if (matches > 1)
        hx_die("'%s' names %d runs; give more of the name", run, matches);
    presult = hx_strdup(found);
    hx_vec_free(&names);
    return presult;
}

int hx_manage_pin(const char *root, const char *run, int pin)
{
    hx_vec pinned = { NULL, 0, 0 };
    hx_vec kept = { NULL, 0, 0 };
    char *pname;
    int i;

    /* Unpinning a run that is gone is fine: it names a pinned.txt line. */
    manage_pinned_(root, &pinned);
    if (!pin && run && manage_has_(&pinned, run))
        pname = hx_strdup(run);
    else
        pname = manage_find_(root, run);
    if (pin)
    {
        if (manage_has_(&pinned, pname))
        {
            printf("hxci: %s is already pinned\n", pname);
        }
        else
        {
            hx_vec_push(&pinned, hx_strdup(pname));
            manage_save_pinned_(root, &pinned);
            printf("hxci: pinned %s\n", pname);
        }
    }
    else if (!manage_has_(&pinned, pname))
    {
        printf("hxci: %s was not pinned\n", pname);
    }
    else
    {
        for (i = 0; i < pinned.count; i++)
        {
            if (strcmp((const char *)pinned.items[i], pname) != 0)
                hx_vec_push(&kept, hx_strdup((const char *)pinned.items[i]));
        }
        manage_save_pinned_(root, &kept);
        printf("hxci: unpinned %s\n", pname);
    }
    hx_vec_free(&pinned);
    hx_vec_free(&kept);
    free(pname);
    return 0;
}

static int manage_remove_(const char *root, const char *name)
{
    char *pdir = hx_printf("%s/%s", root, name);
    int removed = 0;

    if (plat_is_dir(pdir) || plat_is_file(pdir))
    {
        if (plat_rmtree(pdir) != 0)
            fprintf(stderr, "hxci: warning: could not remove all of %s\n",
                    pdir);
        removed = 1;
    }
    free(pdir);
    return removed;
}

int hx_manage_clean(const char *root, int stale, int cache, int all)
{
    hx_vec names = { NULL, 0, 0 };
    hx_vec pinned = { NULL, 0, 0 };
    hx_buf said = { NULL, 0, 0 };
    const char *name;
    char *pdir;
    char *plast;
    manage_state state;
    int runs = 0;
    int kept = 0;
    int i;

    if (!plat_is_dir(root))
    {
        printf("hxci: nothing to clean: %s does not exist\n", root);
        return 0;
    }
    manage_list_(root, &names);
    manage_pinned_(root, &pinned);
    for (i = 0; i < names.count; i++)
    {
        name = (const char *)names.items[i];
        state = manage_state_(root, name);
        if (manage_has_(&pinned, name) || state == MANAGE_RUNNING)
        {
            kept++;
            continue;
        }
        if (all || (stale && state == MANAGE_STALE))
        {
            pdir = hx_printf("runs/%s", name);
            runs += manage_remove_(root, pdir);
            free(pdir);
        }
    }
    hx_buf_addf(&said, "removed %d run%s", runs, runs == 1 ? "" : "s");
    if ((cache || all) && manage_remove_(root, "cache"))
        hx_buf_add(&said, ", the cache");
    if (all)
    {
        if (manage_remove_(root, "durations.json"))
            hx_buf_add(&said, ", durations");
        manage_remove_(root, "tmp");
        manage_remove_(root, "standalone");
        plast = hx_manage_last_run(root);
        pdir = plast ? hx_printf("%s/runs/%s", root, plast) : NULL;
        if (pdir && !plat_is_dir(pdir))
            manage_remove_(root, "last_run.txt");
        free(pdir);
        free(plast);
    }
    printf("hxci: %s; kept %d pinned or running\n", said.data, kept);
    hx_buf_free(&said);
    hx_vec_free(&names);
    hx_vec_free(&pinned);
    return 0;
}

void hx_manage_git_check(const char *root, const char *tmp_dir)
{
    const char *argv[5];
    plat_spawn_opts opts;
    plat_exit result;
    plat_proc *pproc;
    char message[128];
    char *pout;

    if (plat_mkdirs(tmp_dir) != 0)
        return;
    pout = hx_printf("%s/git-check-%ld.txt", tmp_dir, plat_pid());
    argv[0] = "git";
    argv[1] = "check-ignore";
    argv[2] = "-q";
    argv[3] = root;
    argv[4] = NULL;
    memset(&opts, 0, sizeof opts);
    opts.argv = argv;
    opts.out_path = pout;
    opts.err_path = pout;
    pproc = plat_spawn(&opts, message, sizeof message);
    if (pproc)
    {
        if (!plat_wait(pproc, HX_GIT_CHECK_MS, &result))
        {
            plat_kill(pproc);
            plat_wait(pproc, -1, &result);
            result.code = 0;
        }
        plat_proc_free(pproc);

        /* 0: ignored. 1: in a work tree, not ignored. 128: no work tree. */
        if (!result.signaled && result.code == 1)
            fprintf(stderr,
                    "hxci: warning: %s is in a git work tree but not ignored; "
                    "add hxci_temp/ to .gitignore\n",
                    root);
    }
    plat_remove(pout);
    free(pout);
}
