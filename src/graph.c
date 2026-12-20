/* graph.c - see graph.h. */
#include "graph.h"

#include <stdlib.h>
#include <string.h>

#include "glob.h"
#include "json.h"
#include "plat.h"
#include "sha256.h"

#define HX_LIST_TIMEOUT_MS 30000L

/* Files changed this close to when graph.json was written are hashed. */
#define HX_RACY_MS 2000.0

const char *hx_status_name(hx_status status)
{
    static const char *const names[HX_STATUS_COUNT] = {
        "pending", "ready",   "running", "pass",    "cached",  "flaky",
        "fail",    "crash",   "timeout", "error",   "blocked", "skipped",
        "notrun",  "interrupted"
    };

    return status < HX_STATUS_COUNT ? names[status] : "?";
}

static char *graph_dup_or_null_(const char *text)
{
    return text ? hx_strdup(text) : NULL;
}

/* Copies the strings of a JSON array; dies on anything but strings. */
static char **graph_strings_(const hx_json *parray, int *pcount,
                             const char *path, const char *what)
{
    char **pstrings;
    int i;

    *pcount = 0;
    if (!parray || parray->kind == HX_JSON_NULL)
        return NULL;
    if (parray->kind != HX_JSON_ARRAY)
        hx_die("%s --hxci-list: %s is not an array", path, what);
    pstrings = (char **)hx_calloc((size_t)parray->count + 1, sizeof(char *));
    for (i = 0; i < parray->count; i++)
    {
        if (parray->items[i]->kind != HX_JSON_STRING)
            hx_die("%s --hxci-list: %s holds a non-string", path, what);
        pstrings[i] = hx_strdup(parray->items[i]->string);
    }
    *pcount = parray->count;
    return pstrings;
}

static void graph_add_test_(hx_graph *pgraph, int *pcap, int binary,
                            const hx_json *pitem)
{
    const char *path = pgraph->bins[binary].path;
    const char *name;
    const char *suite;
    hx_test *ptest;

    if (!pitem || pitem->kind != HX_JSON_OBJECT)
        hx_die("%s --hxci-list: a test entry is not an object", path);
    name = hx_json_str(pitem, "name");
    if (!name || !name[0])
        hx_die("%s --hxci-list: a test entry has no name", path);
    suite = hx_json_str(pitem, "suite");
    if (!suite)
        suite = pgraph->bins[binary].suite;
    if (pgraph->ntests == *pcap)
    {
        *pcap = *pcap ? *pcap * 2 : 64;
        pgraph->tests = (hx_test *)hx_realloc(
            pgraph->tests, (size_t)*pcap * sizeof(hx_test));
    }
    ptest = &pgraph->tests[pgraph->ntests++];
    memset(ptest, 0, sizeof *ptest);
    ptest->id = hx_printf("%s/%s", suite, name);
    ptest->suite = hx_strdup(suite);
    ptest->name = hx_strdup(name);
    ptest->run_name = graph_dup_or_null_(hx_json_str(pitem, "run"));
    ptest->file = graph_dup_or_null_(hx_json_str(pitem, "file"));
    ptest->line = (int)hx_json_num(pitem, "line", 0);
    ptest->binary = binary;
    ptest->dep_ids = graph_strings_(hx_json_get(pitem, "deps"),
                                    &ptest->ndeps, path, "deps");
    ptest->timeout_ms = (long)hx_json_num(pitem, "timeout_ms", 60000);
    if (ptest->timeout_ms <= 0)
        ptest->timeout_ms = 60000;
    ptest->slots = (int)hx_json_num(pitem, "slots", 1);
    ptest->lock = graph_dup_or_null_(hx_json_str(pitem, "lock"));
    ptest->outputs = hx_json_bool(pitem, "outputs", 0);
    ptest->inputs = graph_strings_(hx_json_get(pitem, "inputs"),
                                   &ptest->ninputs, path, "inputs");
    ptest->retries = (int)hx_json_num(pitem, "retries", 0);
    if (ptest->retries < 0 || ptest->retries > 3)
        hx_die("%s --hxci-list: %s: retries must be 0 to 3", path,
               ptest->id);
}

/* Runs "binary --hxci-list"; returns its output. */
static char *graph_run_list_(const char *path, const char *tmp_dir,
                             int binary)
{
    const char *argv[3];
    plat_spawn_opts opts;
    plat_exit result;
    plat_proc *pproc;
    char message[256];
    char *pout;
    char *perr;
    char *ptext;
    char *perr_text;

    pout = hx_printf("%s/list-%ld-%d.json", tmp_dir, plat_pid(), binary);
    perr = hx_printf("%s/list-%ld-%d.err", tmp_dir, plat_pid(), binary);
    argv[0] = path;
    argv[1] = "--hxci-list";
    argv[2] = NULL;
    memset(&opts, 0, sizeof opts);
    opts.argv = argv;
    opts.env_strip = "HXCI_";
    opts.out_path = pout;
    opts.err_path = perr;
    pproc = plat_spawn(&opts, message, sizeof message);
    if (!pproc)
        hx_die("%s", message);
    if (!plat_wait(pproc, HX_LIST_TIMEOUT_MS, &result))
    {
        plat_kill(pproc);
        plat_wait(pproc, -1, &result);
        hx_die("%s --hxci-list did not finish within %ld s", path,
               HX_LIST_TIMEOUT_MS / 1000);
    }
    plat_proc_free(pproc);
    ptext = hx_read_file(pout, NULL);
    perr_text = hx_read_file(perr, NULL);
    plat_remove(pout);
    plat_remove(perr);
    if (result.signaled || result.code != 0)
    {
        plat_exit_text(&result, message, sizeof message);
        hx_die("%s --hxci-list failed (%s)%s%s", path, message,
               perr_text && perr_text[0] ? ":\n" : "",
               perr_text ? perr_text : "");
    }
    free(perr_text);
    free(pout);
    free(perr);
    return ptext ? ptext : hx_strdup("");
}

/* Runs "binary --list --format terse [--ignored]"; returns its output. */
static char *graph_run_libtest_(const char *path, const char *tmp_dir,
                                int binary, int ignored)
{
    const char *argv[6];
    plat_spawn_opts opts;
    plat_exit result;
    plat_proc *pproc;
    char message[256];
    char *pout;
    char *ptext;

    pout = hx_printf("%s/libtest-%ld-%d-%d.txt", tmp_dir, plat_pid(), binary,
                     ignored);
    argv[0] = path;
    argv[1] = "--list";
    argv[2] = "--format";
    argv[3] = "terse";
    argv[4] = ignored ? "--ignored" : NULL;
    argv[5] = NULL;
    memset(&opts, 0, sizeof opts);
    opts.argv = argv;
    opts.env_strip = "HXCI_";
    opts.out_path = pout;
    opts.err_path = pout;
    pproc = plat_spawn(&opts, message, sizeof message);
    if (!pproc)
        hx_die("%s", message);
    if (!plat_wait(pproc, HX_LIST_TIMEOUT_MS, &result))
    {
        plat_kill(pproc);
        plat_wait(pproc, -1, &result);
        hx_die("%s --list did not finish within %ld s", path,
               HX_LIST_TIMEOUT_MS / 1000);
    }
    plat_proc_free(pproc);
    ptext = hx_read_file(pout, NULL);
    plat_remove(pout);
    if (result.signaled || result.code != 0)
    {
        plat_exit_text(&result, message, sizeof message);
        hx_die("%s --list failed (%s); is it a cargo test binary?%s%s", path,
               message, ptext && ptext[0] ? "\n" : "", ptext ? ptext : "");
    }
    free(pout);
    return ptext ? ptext : hx_strdup("");
}

/*
 * The suite of a cargo test binary: its file name without ".exe", the
 * "-<hash>" cargo adds and a leading "run_tests_".
 */
static char *graph_libtest_suite_(const char *path)
{
    const char *pbase = hx_path_name(path);
    size_t len = strlen(pbase);
    size_t dash;
    size_t i;
    char *psuite;

    if (len > 4 && (strcmp(pbase + len - 4, ".exe") == 0 ||
                    strcmp(pbase + len - 4, ".EXE") == 0))
        len -= 4;
    for (dash = len; dash > 0 && pbase[dash - 1] != '-'; dash--)
        ;
    if (dash > 1 && len - dash == 16)
    {
        for (i = dash; i < len && strchr("0123456789abcdef", pbase[i]); i++)
            ;
        if (i == len)
            len = dash - 1;
    }
    if (len > 10 && strncmp(pbase, "run_tests_", 10) == 0)
    {
        pbase += 10;
        len -= 10;
    }
    if (len > 64)
        len = 64;
    psuite = hx_strndup(pbase, len);
    for (i = 0; i < len; i++)
    {
        if (!strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                    "0123456789_.-",
                    psuite[i]))
            psuite[i] = '_';
    }
    return psuite;
}

/* "a::b::c" as "a.b.c", and anything unsafe in a file name as '_'. */
static char *graph_libtest_name_(const char *name)
{
    hx_buf text = { NULL, 0, 0 };
    const char *p;

    for (p = name; *p; p++)
    {
        if (p[0] == ':' && p[1] == ':')
        {
            hx_buf_add(&text, ".");
            p++;
        }
        else if (strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                        "0123456789_.-",
                        *p))
        {
            hx_buf_addn(&text, p, 1);
        }
        else
        {
            hx_buf_add(&text, "_");
        }
    }
    return text.data ? text.data : hx_strdup("_");
}

/* Lines "name: test" of a libtest listing, as names. */
static void graph_libtest_names_(const char *ptext, hx_vec *pnames)
{
    hx_vec lines = { NULL, 0, 0 };
    const char *pline;
    size_t len;
    int i;

    hx_split_lines(ptext, &lines);
    for (i = 0; i < lines.count; i++)
    {
        pline = (const char *)lines.items[i];
        len = strlen(pline);
        if (len > 6 && strcmp(pline + len - 6, ": test") == 0)
            hx_vec_push(pnames, hx_strndup(pline, len - 6));
    }
    hx_vec_free(&lines);
}

/*
 * Lists a cargo test binary and writes the result as an hxtests listing,
 * so the cache and the parser treat both kinds alike. Ignored tests are
 * left out, as cargo test leaves them out.
 */
static char *graph_list_libtest_(const char *path, const char *tmp_dir,
                                 int binary)
{
    hx_vec all = { NULL, 0, 0 };
    hx_vec ignored = { NULL, 0, 0 };
    hx_buf out = { NULL, 0, 0 };
    char *ptext;
    char *psuite = graph_libtest_suite_(path);
    char *pname;
    const char *name;
    int first = 1;
    int i;
    int k;
    int skip;

    ptext = graph_run_libtest_(path, tmp_dir, binary, 0);
    graph_libtest_names_(ptext, &all);
    free(ptext);
    ptext = graph_run_libtest_(path, tmp_dir, binary, 1);
    graph_libtest_names_(ptext, &ignored);
    free(ptext);
    hx_buf_addf(&out, "{\"hxtests\":%d,\"suite\":", HXCI_PROTOCOL);
    hx_json_buf_str(&out, psuite);
    hx_buf_add(&out, ",\"lang\":\"libtest\",\"tests\":[");
    for (i = 0; i < all.count; i++)
    {
        name = (const char *)all.items[i];
        skip = 0;
        for (k = 0; k < ignored.count && !skip; k++)
            skip = strcmp(name, (const char *)ignored.items[k]) == 0;
        if (skip)
            continue;
        pname = graph_libtest_name_(name);
        hx_buf_add(&out, first ? "\n{\"name\":" : ",\n{\"name\":");
        first = 0;
        hx_json_buf_str(&out, pname);
        hx_buf_add(&out, ",\"run\":");
        hx_json_buf_str(&out, name);
        hx_buf_add(&out, ",\"deps\":[]}");
        free(pname);
    }
    hx_buf_add(&out, "]}\n");
    hx_vec_free(&all);
    hx_vec_free(&ignored);
    free(psuite);
    return out.data;
}

/* Adds the tests of a --hxci-list output. */
static void graph_parse_listing_(hx_graph *pgraph, int *pcap, int binary,
                                 const char *ptext)
{
    const char *path = pgraph->bins[binary].path;
    const hx_json *ptests;
    hx_json *plisting;
    char message[256];
    const char *suite;
    int i;

    plisting = hx_json_parse(ptext, message, sizeof message);
    if (!plisting || plisting->kind != HX_JSON_OBJECT)
        hx_die("%s --hxci-list: not a test listing (%s). Is it built with "
               "hxtests?",
               path, plisting ? "not an object" : message);
    if (hx_json_num(plisting, "hxtests", 0) != HXCI_PROTOCOL)
        hx_die("%s speaks hxtests protocol %g; this hxci speaks %d", path,
               hx_json_num(plisting, "hxtests", 0), HXCI_PROTOCOL);
    suite = hx_json_str(plisting, "suite");
    pgraph->bins[binary].suite = hx_strdup(suite ? suite : "tests");
    ptests = hx_json_get(plisting, "tests");
    if (!ptests || ptests->kind != HX_JSON_ARRAY)
        hx_die("%s --hxci-list: no tests array", path);
    for (i = 0; i < ptests->count; i++)
        graph_add_test_(pgraph, pcap, binary, ptests->items[i]);
    hx_json_free(plisting);
}

/* The graph.json entry for a binary path, or NULL. */
static const hx_json *graph_cached_(const hx_json *pcache, const char *path)
{
    const hx_json *pbins = pcache ? hx_json_get(pcache, "binaries") : NULL;
    const char *other;
    int i;

    if (!pbins || pbins->kind != HX_JSON_ARRAY)
        return NULL;
    for (i = 0; i < pbins->count; i++)
    {
        other = hx_json_str(pbins->items[i], "path");
        if (other && strcmp(other, path) == 0)
            return pbins->items[i];
    }
    return NULL;
}

/*
 * The listing of one binary, from graph.json when the binary is unchanged.
 * Sets the binary's hash; adds its entry for the new graph.json to pnew.
 */
static char *graph_listing_(hx_graph *pgraph, int binary, const char *tmp_dir,
                            const hx_json *pcache, hx_buf *pnew)
{
    hx_binary *pbin = &pgraph->bins[binary];
    const hx_json *pentry = graph_cached_(pcache, pbin->path);
    const char *old_hash = pentry ? hx_json_str(pentry, "hash") : NULL;
    const char *old_listing = pentry ? hx_json_str(pentry, "listing") : NULL;
    double written = pcache ? hx_json_num(pcache, "written_ms", 0) : 0;
    plat_stat_info info;
    char hash[65];
    char *ptext = NULL;
    char *psize;
    char *pmtime;

    if (plat_stat(pbin->path, &info) != 0)
        hx_die("cannot read %s", pbin->path);
    if (pentry && (int)hx_json_num(pentry, "kind", 0) != (int)pbin->kind)
        old_hash = old_listing = NULL;
    if (old_hash && old_listing &&
        hx_text_ll(hx_json_str(pentry, "size"), -1) == info.size &&
        hx_text_ll(hx_json_str(pentry, "mtime_ns"), -1) == info.mtime_ns &&
        (double)info.mtime_ns / 1e6 < written - HX_RACY_MS)
    {
        pbin->hash = hx_strdup(old_hash);
        ptext = hx_strdup(old_listing);
    }
    else
    {
        if (hx_sha256_file(pbin->path, hash) != 0)
            hx_die("cannot read %s", pbin->path);
        pbin->hash = hx_strdup(hash);
        if (old_hash && old_listing && strcmp(old_hash, hash) == 0)
            ptext = hx_strdup(old_listing);
    }
    if (!ptext && pbin->kind == HX_KIND_LIBTEST)
        ptext = graph_list_libtest_(pbin->path, tmp_dir, binary);
    else if (!ptext)
        ptext = graph_run_list_(pbin->path, tmp_dir, binary);
    psize = hx_ll_text(info.size);
    pmtime = hx_ll_text(info.mtime_ns);
    hx_buf_add(pnew, pnew->len ? ",\n{\"path\":" : "\n{\"path\":");
    hx_json_buf_str(pnew, pbin->path);
    hx_buf_addf(pnew, ",\"kind\":%d,\"size\":\"%s\",\"mtime_ns\":\"%s\","
                      "\"hash\":\"%s\",\"listing\":",
                (int)pbin->kind, psize, pmtime, pbin->hash);
    hx_json_buf_str(pnew, ptext);
    hx_buf_add(pnew, "}");
    free(psize);
    free(pmtime);
    return ptext;
}

/* Writes graph.json through a temporary file. */
static void graph_save_cache_(const char *cache_dir, const hx_buf *pentries)
{
    char *ppath = hx_path_join(cache_dir, "graph.json");
    char *ptmp = hx_printf("%s.%ld.tmp", ppath, plat_pid());
    char *pwritten = hx_ll_text((long long)plat_wall_ms());
    hx_buf text = { NULL, 0, 0 };

    hx_buf_addf(&text, "{\"hxci\":\"%s\",\"written_ms\":%s,\"binaries\":[",
                HXCI_VERSION, pwritten);
    if (pentries->len)
        hx_buf_add(&text, pentries->data);
    hx_buf_add(&text, "]}\n");
    if (plat_mkdirs(cache_dir) != 0 || hx_write_file(ptmp, text.data) != 0 ||
        plat_replace(ptmp, ppath) != 0)
        plat_remove(ptmp);
    hx_buf_free(&text);
    free(pwritten);
    free(ptmp);
    free(ppath);
}

static int graph_sort_id_(const void *pa, const void *pb)
{
    const hx_test *pleft = *(const hx_test *const *)pa;
    const hx_test *pright = *(const hx_test *const *)pb;

    return strcmp(pleft->id, pright->id);
}

static int graph_find_id_(const void *pkey, const void *pitem)
{
    return strcmp((const char *)pkey, (*(const hx_test *const *)pitem)->id);
}

int hx_graph_find(const hx_graph *pgraph, const char *id)
{
    hx_test **pfound;

    if (pgraph->ntests == 0)
        return -1;
    pfound = (hx_test **)bsearch(id, pgraph->byid, (size_t)pgraph->ntests,
                                 sizeof(hx_test *), graph_find_id_);
    return pfound ? (int)(*pfound - pgraph->tests) : -1;
}

static void graph_cycle_(hx_graph *pgraph, int index, char *color)
{
    hx_test *ptest = &pgraph->tests[index];
    int dep;
    int other;

    color[index] = 1;
    for (dep = 0; dep < ptest->ndeps; dep++)
    {
        other = ptest->deps[dep];
        if (color[other] == 1)
            hx_die("dependency cycle: %s depends on %s, which leads back to "
                   "it",
                   ptest->id, pgraph->tests[other].id);
        if (color[other] == 0)
            graph_cycle_(pgraph, other, color);
    }
    color[index] = 2;
}

static void graph_link_(hx_graph *pgraph)
{
    hx_test *ptest;
    hx_test *pother;
    char *color;
    int *pfill;
    int i;
    int dep;
    int other;

    pgraph->byid =
        (hx_test **)hx_calloc((size_t)pgraph->ntests + 1, sizeof(hx_test *));
    for (i = 0; i < pgraph->ntests; i++)
        pgraph->byid[i] = &pgraph->tests[i];
    if (pgraph->ntests > 1)
        qsort(pgraph->byid, (size_t)pgraph->ntests, sizeof(hx_test *),
              graph_sort_id_);
    for (i = 1; i < pgraph->ntests; i++)
    {
        ptest = pgraph->byid[i];
        pother = pgraph->byid[i - 1];
        if (strcmp(ptest->id, pother->id) == 0)
            hx_die("duplicate test id '%s' in %s and %s", ptest->id,
                   pgraph->bins[pother->binary].path,
                   pgraph->bins[ptest->binary].path);
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        ptest->deps = (int *)hx_calloc((size_t)ptest->ndeps + 1, sizeof(int));
        for (dep = 0; dep < ptest->ndeps; dep++)
        {
            other = hx_graph_find(pgraph, ptest->dep_ids[dep]);
            if (other < 0)
                hx_die("%s (%s:%d): unknown dependency '%s'", ptest->id,
                       ptest->file ? ptest->file : "?", ptest->line,
                       ptest->dep_ids[dep]);
            ptest->deps[dep] = other;
            pgraph->tests[other].ndependents++;
        }
    }
    pfill = (int *)hx_calloc((size_t)pgraph->ntests + 1, sizeof(int));
    for (i = 0; i < pgraph->ntests; i++)
        pgraph->tests[i].dependents = (int *)hx_calloc(
            (size_t)pgraph->tests[i].ndependents + 1, sizeof(int));
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        for (dep = 0; dep < ptest->ndeps; dep++)
        {
            other = ptest->deps[dep];
            pgraph->tests[other].dependents[pfill[other]++] = i;
        }
    }
    free(pfill);
    color = (char *)hx_calloc((size_t)pgraph->ntests + 1, 1);
    for (i = 0; i < pgraph->ntests; i++)
    {
        if (color[i] == 0)
            graph_cycle_(pgraph, i, color);
    }
    free(color);
}

void hx_graph_discover(hx_graph *pgraph, const hx_config *pconfig,
                       const char *tmp_dir, const char *cache_dir)
{
    hx_vec found = { NULL, 0, 0 };
    hx_vec paths = { NULL, 0, 0 };
    hx_vec tables = { NULL, 0, 0 };
    hx_buf entries = { NULL, 0, 0 };
    hx_json *pcache = NULL;
    const char *path;
    char message[128];
    char *pcache_path;
    char *pcache_text = NULL;
    const char *version;
    char *ptext;
    int cap = 0;
    int i;
    int k;
    int j;
    int known;

    memset(pgraph, 0, sizeof *pgraph);
    for (i = 0; i < pconfig->nbinaries; i++)
    {
        hx_glob_expand(pconfig->dir, pconfig->binaries[i].glob, &found);
        for (k = 0; k < found.count; k++)
        {
            path = (const char *)found.items[k];
            if (!plat_is_executable(path))
                continue;

            /* Two globs may find the same binary: the first table wins. */
            known = 0;
            for (j = 0; j < paths.count && !known; j++)
                known = strcmp((const char *)paths.items[j], path) == 0;
            if (!known)
            {
                hx_vec_push(&paths, hx_strdup(path));
                hx_vec_push(&tables, hx_printf("%d", i));
            }
        }
        hx_vec_free(&found);
    }
    if (paths.count == 0)
        hx_die("no test binaries match the globs in %s (are they built?)",
               pconfig->path);
    if (plat_mkdirs(tmp_dir) != 0)
        hx_die("cannot create %s", tmp_dir);
    if (cache_dir)
    {
        pcache_path = hx_path_join(cache_dir, "graph.json");
        pcache_text = hx_read_file(pcache_path, NULL);
        free(pcache_path);
        if (pcache_text)
            pcache = hx_json_parse(pcache_text, message, sizeof message);
        version = pcache ? hx_json_str(pcache, "hxci") : NULL;
        if (pcache && (!version || strcmp(version, HXCI_VERSION) != 0))
        {
            /* Written by another hxci version: list every binary again. */
            hx_json_free(pcache);
            pcache = NULL;
        }
    }
    pgraph->nbins = paths.count;
    pgraph->bins =
        (hx_binary *)hx_calloc((size_t)paths.count, sizeof(hx_binary));
    for (i = 0; i < paths.count; i++)
    {
        pgraph->bins[i].path = hx_strdup((char *)paths.items[i]);
        pgraph->bins[i].table = atoi((const char *)tables.items[i]);
        pgraph->bins[i].kind =
            pconfig->binaries[pgraph->bins[i].table].kind;
        ptext = graph_listing_(pgraph, i, tmp_dir, pcache, &entries);
        graph_parse_listing_(pgraph, &cap, i, ptext);
        free(ptext);
    }
    if (cache_dir)
        graph_save_cache_(cache_dir, &entries);
    hx_buf_free(&entries);
    hx_json_free(pcache);
    free(pcache_text);
    hx_vec_free(&paths);
    hx_vec_free(&tables);
    graph_link_(pgraph);
}

static int graph_matches_(const char *selector, const hx_test *ptest)
{
    size_t len = strlen(selector);

    if (len > 0 && selector[len - 1] == '/')
        return strncmp(ptest->id, selector, len) == 0;
    if (hx_glob_has_wild(selector))
        return hx_glob_match(selector, ptest->id, 0);
    if (strchr(selector, '/'))
        return strcmp(selector, ptest->id) == 0;
    return strcmp(selector, ptest->name) == 0;
}

static void graph_mark_(hx_graph *pgraph, int index)
{
    hx_test *ptest = &pgraph->tests[index];
    int dep;

    if (ptest->selected)
        return;
    ptest->selected = 1;
    for (dep = 0; dep < ptest->ndeps; dep++)
        graph_mark_(pgraph, ptest->deps[dep]);
}

void hx_graph_close(hx_graph *pgraph)
{
    char *pwanted = (char *)hx_calloc((size_t)pgraph->ntests + 1, 1);
    int i;

    for (i = 0; i < pgraph->ntests; i++)
    {
        pwanted[i] = (char)pgraph->tests[i].selected;
        pgraph->tests[i].selected = 0;
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        if (pwanted[i])
            graph_mark_(pgraph, i);
    }
    free(pwanted);
}

int hx_graph_select(hx_graph *pgraph, char **selectors, int nselectors,
                    int closure)
{
    char *pwanted = (char *)hx_calloc((size_t)pgraph->ntests + 1, 1);
    int matched;
    int count = 0;
    int i;
    int k;

    for (i = 0; i < pgraph->ntests; i++)
        pgraph->tests[i].selected = 0;
    if (nselectors == 0)
        memset(pwanted, 1, (size_t)pgraph->ntests);
    for (k = 0; k < nselectors; k++)
    {
        matched = 0;
        for (i = 0; i < pgraph->ntests; i++)
        {
            if (graph_matches_(selectors[k], &pgraph->tests[i]))
            {
                pwanted[i] = 1;
                matched++;
            }
        }
        if (!matched)
            hx_die("'%s' matches no test (see hxci list)", selectors[k]);
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        if (!pwanted[i])
            continue;
        if (closure)
            graph_mark_(pgraph, i);
        else
            pgraph->tests[i].selected = 1;
    }
    free(pwanted);
    for (i = 0; i < pgraph->ntests; i++)
        count += pgraph->tests[i].selected;
    return count;
}
