/* impact.c - see impact.h. */
#include "impact.h"

#include <stdlib.h>
#include <string.h>

#include "glob.h"
#include "json.h"
#include "plat.h"

#define HX_GIT_TIMEOUT_MS 60000L

/* -- paths --------------------------------------------------------------- */

/* Absolute, cleaned, '/' separated. */
static char *impact_norm_(const char *base, const char *path)
{
    char *pcopy = hx_strdup(path);
    char *pscan;
    char *pabs;

    for (pscan = pcopy; *pscan; pscan++)
    {
        if (*pscan == '\\')
            *pscan = '/';
    }
    pabs = hx_path_abs(base, pcopy);
    free(pcopy);
    return pabs;
}

static int impact_lower_(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

static int impact_same_(const char *a, const char *b)
{
    if (!plat_paths_nocase())
        return strcmp(a, b) == 0;
    for (; *a && *b; a++, b++)
    {
        if (impact_lower_((unsigned char)*a) != impact_lower_((unsigned char)*b))
            return 0;
    }
    return *a == *b;
}

static int impact_in_(const hx_vec *pfiles, const char *path)
{
    int i;

    for (i = 0; i < pfiles->count; i++)
    {
        if (impact_same_((const char *)pfiles->items[i], path))
            return 1;
    }
    return 0;
}

/* A depfile target names a binary: the same path, give or take ".exe". */
static int impact_names_binary_(const char *target, const char *binary)
{
    size_t tlen = strlen(target);
    size_t blen = strlen(binary);
    char *pwith;
    int same;

    if (impact_same_(target, binary))
        return 1;
    if (blen == tlen + 4)
    {
        pwith = hx_printf("%s.exe", target);
        same = impact_same_(pwith, binary);
        free(pwith);
        return same;
    }
    return 0;
}

/* -- changed files ------------------------------------------------------- */

/* Runs git with argv; adds the NUL-separated paths it prints. */
static void impact_git_(const char **argv, const char *tmp_dir,
                        const char *base, hx_vec *pfiles)
{
    plat_spawn_opts opts;
    plat_exit result;
    plat_proc *pproc;
    char message[256];
    char *pout = hx_printf("%s/git-%ld.out", tmp_dir, plat_pid());
    char *perr = hx_printf("%s/git-%ld.err", tmp_dir, plat_pid());
    char *ptext;
    char *perr_text;
    size_t size = 0;
    size_t start;
    size_t i;

    if (plat_mkdirs(tmp_dir) != 0)
        hx_die("cannot create %s", tmp_dir);
    memset(&opts, 0, sizeof opts);
    opts.argv = argv;
    opts.out_path = pout;
    opts.err_path = perr;
    pproc = plat_spawn(&opts, message, sizeof message);
    if (!pproc)
        hx_die("cannot run git (%s); is it installed?", message);
    if (!plat_wait(pproc, HX_GIT_TIMEOUT_MS, &result))
    {
        plat_kill(pproc);
        plat_wait(pproc, -1, &result);
        hx_die("git %s did not finish within %ld s", argv[1],
               HX_GIT_TIMEOUT_MS / 1000);
    }
    plat_proc_free(pproc);
    ptext = hx_read_file(pout, &size);
    perr_text = hx_read_file(perr, NULL);
    plat_remove(pout);
    plat_remove(perr);
    if (result.signaled || result.code != 0)
    {
        plat_exit_text(&result, message, sizeof message);
        hx_die("git %s failed (%s)%s%s", argv[1], message,
               perr_text && perr_text[0] ? ":\n" : "",
               perr_text ? perr_text : "");
    }
    start = 0;
    for (i = 0; ptext && i <= size; i++)
    {
        if (i < size && ptext[i] != '\0')
            continue;
        if (i > start)
        {
            ptext[i < size ? i : size] = '\0';
            hx_vec_push(pfiles, impact_norm_(base, ptext + start));
        }
        start = i + 1;
    }
    free(ptext);
    free(perr_text);
    free(pout);
    free(perr);
}

void hx_changes_git(const char *since, const char *tmp_dir, hx_vec *pfiles)
{
    const char *diff[] = { "git",  "diff", "--name-only", "--relative", "-z",
                           since, "--",   NULL };
    const char *others[] = { "git",          "ls-files", "--others",
                             "--exclude-standard", "-z", NULL };
    char cwd[4096];

    if (plat_getcwd(cwd, sizeof cwd) != 0)
        hx_die("cannot read the current directory");
    impact_git_(diff, tmp_dir, cwd, pfiles);
    impact_git_(others, tmp_dir, cwd, pfiles);
}

void hx_changes_file(const char *path, const char *base, hx_vec *pfiles)
{
    hx_vec lines = { NULL, 0, 0 };
    char *ptext = hx_read_file(path, NULL);
    const char *pline;
    int i;

    if (!ptext)
        hx_die("cannot read %s", path);
    hx_split_lines(ptext, &lines);
    for (i = 0; i < lines.count; i++)
    {
        pline = (const char *)lines.items[i];
        while (*pline == ' ' || *pline == '\t')
            pline++;
        if (*pline)
            hx_vec_push(pfiles, impact_norm_(base, pline));
    }
    hx_vec_free(&lines);
    free(ptext);
}

/* -- interned paths ------------------------------------------------------ */

/*
 * Every path in the depfiles is stored once and named by its index, so
 * the parsed depfiles (and their cache) hold small numbers instead of the
 * same header names thousands of times.
 */
typedef struct impact_paths
{
    char **strs;
    int count;
    int cap;

    /* Open addressing: index + 1, 0 for an empty slot. */
    int *slots;
    int nslots;
} impact_paths;

static unsigned long impact_hash_(const char *text)
{
    unsigned long hash = 2166136261UL;
    int nocase = plat_paths_nocase();

    for (; *text; text++)
    {
        hash ^= (unsigned long)(nocase ? impact_lower_((unsigned char)*text)
                                       : (unsigned char)*text);
        hash = (hash * 16777619UL) & 0xffffffffUL;
    }
    return hash;
}

static void impact_place_(int *pslots, int nslots, unsigned long hash,
                          int index)
{
    int slot = (int)(hash & (unsigned long)(nslots - 1));

    while (pslots[slot])
        slot = (slot + 1) & (nslots - 1);
    pslots[slot] = index + 1;
}

static void impact_grow_(impact_paths *ppaths)
{
    int nslots = ppaths->nslots ? ppaths->nslots * 2 : 1024;
    int *pslots = (int *)hx_calloc((size_t)nslots, sizeof(int));
    int i;

    for (i = 0; i < ppaths->count; i++)
        impact_place_(pslots, nslots, impact_hash_(ppaths->strs[i]), i);
    free(ppaths->slots);
    ppaths->slots = pslots;
    ppaths->nslots = nslots;
}

/* Index of path, or -1. */
static int impact_find_(const impact_paths *ppaths, const char *path)
{
    int slot;
    int index;

    if (ppaths->nslots == 0)
        return -1;
    slot = (int)(impact_hash_(path) & (unsigned long)(ppaths->nslots - 1));
    while (ppaths->slots[slot])
    {
        index = ppaths->slots[slot] - 1;
        if (impact_same_(ppaths->strs[index], path))
            return index;
        slot = (slot + 1) & (ppaths->nslots - 1);
    }
    return -1;
}

/* Index of path, added if new. */
static int impact_intern_(impact_paths *ppaths, const char *path)
{
    int index = impact_find_(ppaths, path);

    if (index >= 0)
        return index;
    if ((ppaths->count + 1) * 2 > ppaths->nslots)
        impact_grow_(ppaths);
    if (ppaths->count == ppaths->cap)
    {
        ppaths->cap = ppaths->cap ? ppaths->cap * 2 : 1024;
        ppaths->strs = (char **)hx_realloc(
            ppaths->strs, (size_t)ppaths->cap * sizeof(char *));
    }
    ppaths->strs[ppaths->count] = hx_strdup(path);
    impact_place_(ppaths->slots, ppaths->nslots, impact_hash_(path),
                  ppaths->count);
    return ppaths->count++;
}

static void impact_paths_free_(impact_paths *ppaths)
{
    int i;

    for (i = 0; i < ppaths->count; i++)
        free(ppaths->strs[i]);
    free(ppaths->strs);
    free(ppaths->slots);
    memset(ppaths, 0, sizeof *ppaths);
}

/* -- parsed depfiles ----------------------------------------------------- */

/* "targets: prerequisites"; ids holds the targets, then the prereqs. */
typedef struct impact_rule
{
    int *ids;
    int ntargets;
    int nprereqs;
} impact_rule;

typedef struct impact_file
{
    int path;
    long long size;
    long long mtime_ns;

    /* The [[binaries]] table that found it this run. */
    int table;

    impact_rule *rules;
    int nrules;
    int cap;
} impact_file;

typedef struct impact_files
{
    impact_file *items;
    int count;
    int cap;
} impact_files;

static impact_file *impact_add_file_(impact_files *pfiles)
{
    impact_file *pfile;

    if (pfiles->count == pfiles->cap)
    {
        pfiles->cap = pfiles->cap ? pfiles->cap * 2 : 64;
        pfiles->items = (impact_file *)hx_realloc(
            pfiles->items, (size_t)pfiles->cap * sizeof(impact_file));
    }
    pfile = &pfiles->items[pfiles->count++];
    memset(pfile, 0, sizeof *pfile);
    return pfile;
}

static impact_rule *impact_add_rule_(impact_file *pfile, int ntargets,
                                     int nprereqs)
{
    impact_rule *prule;

    if (pfile->nrules == pfile->cap)
    {
        pfile->cap = pfile->cap ? pfile->cap * 2 : 4;
        pfile->rules = (impact_rule *)hx_realloc(
            pfile->rules, (size_t)pfile->cap * sizeof(impact_rule));
    }
    prule = &pfile->rules[pfile->nrules++];
    prule->ntargets = ntargets;
    prule->nprereqs = nprereqs;
    prule->ids = (int *)hx_calloc((size_t)(ntargets + nprereqs) + 1,
                                  sizeof(int));
    return prule;
}

static void impact_free_rules_(impact_file *pfile)
{
    int i;

    for (i = 0; i < pfile->nrules; i++)
        free(pfile->rules[i].ids);
    free(pfile->rules);
    pfile->rules = NULL;
    pfile->nrules = 0;
    pfile->cap = 0;
}

static void impact_files_free_(impact_files *pfiles)
{
    int i;

    for (i = 0; i < pfiles->count; i++)
        impact_free_rules_(&pfiles->items[i]);
    free(pfiles->items);
    memset(pfiles, 0, sizeof *pfiles);
}

/* Records a rule of string paths (already normalized). */
static void impact_keep_rule_(impact_paths *ppaths, impact_file *pfile,
                              const hx_vec *ptargets, const hx_vec *pprereqs)
{
    impact_rule *prule;
    int i;

    if (pprereqs->count == 0)
        return;
    prule = impact_add_rule_(pfile, ptargets->count, pprereqs->count);
    for (i = 0; i < ptargets->count; i++)
        prule->ids[i] =
            impact_intern_(ppaths, (const char *)ptargets->items[i]);
    for (i = 0; i < pprereqs->count; i++)
        prule->ids[ptargets->count + i] =
            impact_intern_(ppaths, (const char *)pprereqs->items[i]);
}

typedef struct impact_make
{
    impact_paths *ppaths;
    impact_file *pfile;
    const char *base;
    hx_vec targets;
    hx_vec prereqs;
    hx_buf word;
    int in_prereqs;
} impact_make;

static void impact_word_end_(impact_make *pmake)
{
    hx_buf *pword = &pmake->word;

    if (pword->len == 0)
        return;
    if (!pmake->in_prereqs && pword->data[pword->len - 1] == ':')
    {
        pword->data[--pword->len] = '\0';
        if (pword->len)
            hx_vec_push(&pmake->targets,
                        impact_norm_(pmake->base, pword->data));
        pmake->in_prereqs = 1;
    }
    else if (pmake->in_prereqs)
    {
        hx_vec_push(&pmake->prereqs, impact_norm_(pmake->base, pword->data));
    }
    else
    {
        hx_vec_push(&pmake->targets, impact_norm_(pmake->base, pword->data));
    }
    pword->len = 0;
    pword->data[0] = '\0';
}

static void impact_rule_end_(impact_make *pmake)
{
    if (pmake->in_prereqs)
        impact_keep_rule_(pmake->ppaths, pmake->pfile, &pmake->targets,
                          &pmake->prereqs);
    hx_vec_free(&pmake->targets);
    hx_vec_free(&pmake->prereqs);
    pmake->in_prereqs = 0;
}

/*
 * Make syntax as compilers write it: "targets: prerequisites", with
 * backslash-newline continuations, "\ " for a space in a name, "$$" for
 * '$' and '#' comments. A word ending in ':' ends the targets, so
 * "C:/x.c" stays one name. Other backslashes are kept (Windows paths).
 */
static void impact_parse_make_(impact_make *pmake, const char *ptext)
{
    const char *p = ptext;
    char c;

    for (;;)
    {
        c = *p;
        if (c == '\\' && (p[1] == '\n' || (p[1] == '\r' && p[2] == '\n')))
        {
            impact_word_end_(pmake);
            p += p[1] == '\r' ? 3 : 2;
        }
        else if (c == '\\' && (p[1] == ' ' || p[1] == '#'))
        {
            hx_buf_addn(&pmake->word, p + 1, 1);
            p += 2;
        }
        else if (c == '$' && p[1] == '$')
        {
            hx_buf_addn(&pmake->word, p, 1);
            p += 2;
        }
        else if (c == '#' && pmake->word.len == 0)
        {
            while (*p && *p != '\n')
                p++;
        }
        else if (c && c != ' ' && c != '\t' && c != '\r' && c != '\n')
        {
            hx_buf_addn(&pmake->word, p, 1);
            p++;
        }
        else
        {
            impact_word_end_(pmake);
            if (c == '\n' || c == '\0')
                impact_rule_end_(pmake);
            if (c == '\0')
                break;
            p++;
        }
    }
    hx_buf_free(&pmake->word);
}

/* MSVC /sourceDependencies: {"Data":{"Source":..,"Includes":[..]}}. */
static void impact_parse_msvc_(impact_make *pmake, const char *path,
                               const char *ptext)
{
    hx_vec prereqs = { NULL, 0, 0 };
    const hx_json *pdata;
    const hx_json *pincludes;
    const char *source;
    hx_json *pdoc;
    char message[128];
    int i;

    pdoc = hx_json_parse(ptext, message, sizeof message);
    pdata = pdoc ? hx_json_get(pdoc, "Data") : NULL;
    if (!pdata || pdata->kind != HX_JSON_OBJECT)
        hx_die("%s: not a depfile (%s)", path,
               pdoc ? "no Data object" : message);
    source = hx_json_str(pdata, "Source");
    if (source)
        hx_vec_push(&prereqs, impact_norm_(pmake->base, source));
    pincludes = hx_json_get(pdata, "Includes");
    for (i = 0; pincludes && pincludes->kind == HX_JSON_ARRAY &&
                i < pincludes->count;
         i++)
    {
        if (pincludes->items[i]->kind == HX_JSON_STRING)
            hx_vec_push(&prereqs, impact_norm_(pmake->base,
                                               pincludes->items[i]->string));
    }
    impact_keep_rule_(pmake->ppaths, pmake->pfile, &pmake->targets, &prereqs);
    hx_vec_free(&prereqs);
    hx_json_free(pdoc);
}

static void impact_parse_file_(impact_paths *ppaths, impact_file *pfile,
                               const char *path, const char *base)
{
    impact_make make;
    char *ptext = hx_read_file(path, NULL);
    const char *pstart;

    if (!ptext)
        hx_die("cannot read %s", path);
    memset(&make, 0, sizeof make);
    make.ppaths = ppaths;
    make.pfile = pfile;
    make.base = base;
    pstart = ptext;
    while (*pstart == ' ' || *pstart == '\t' || *pstart == '\r' ||
           *pstart == '\n')
        pstart++;
    if (*pstart == '{')
        impact_parse_msvc_(&make, path, pstart);
    else
        impact_parse_make_(&make, ptext);
    free(ptext);
}

/* -- the depfile cache --------------------------------------------------- */

/*
 * cache/impact.txt, written only when a depfile was added, changed or
 * removed:
 *
 *     hxci-impact 1
 *     written_ms <ms>
 *     paths <N>
 *     <path>                      N lines; index = line order
 *     files <M>
 *     f <size> <mtime_ns> <path index> <rules>
 *     r <targets> <prereqs> <path index>...
 *
 * A depfile whose size and mtime match its entry is not read; as in
 * graph.json, one changed within 2 s of the write is read anyway.
 */
#define HX_IMPACT_MAGIC "hxci-impact 1"
#define HX_IMPACT_RACY_MS 2000.0

typedef struct impact_reader
{
    char *p;
    int bad;
} impact_reader;

/* The next line, NUL-terminated in place; NULL at the end. */
static char *impact_line_(impact_reader *preader)
{
    char *pline = preader->p;
    char *pend;

    if (!pline || !*pline)
        return NULL;
    pend = strchr(pline, '\n');
    if (pend)
    {
        *pend = '\0';
        preader->p = pend + 1;
        if (pend > pline && pend[-1] == '\r')
            pend[-1] = '\0';
    }
    else
    {
        preader->p = pline + strlen(pline);
    }
    return pline;
}

static long long impact_num_(char **pp, impact_reader *preader)
{
    char *p = *pp;
    long long value = 0;
    int negative = 0;
    int digits = 0;

    while (*p == ' ')
        p++;
    if (*p == '-')
    {
        negative = 1;
        p++;
    }
    while (*p >= '0' && *p <= '9')
    {
        value = value * 10 + (*p - '0');
        p++;
        digits++;
    }
    if (!digits)
        preader->bad = 1;
    *pp = p;
    return negative ? -value : value;
}

/* A number after "word " on its own line. */
static long long impact_field_(impact_reader *preader, const char *word)
{
    char *pline = impact_line_(preader);
    size_t len = strlen(word);

    if (!pline || strncmp(pline, word, len) != 0 || pline[len] != ' ')
    {
        preader->bad = 1;
        return 0;
    }
    pline += len;
    return impact_num_(&pline, preader);
}

/*
 * Reads impact.txt into ppaths and pold. Anything wrong with it and the
 * cache is ignored: every depfile is read again.
 */
static double impact_load_(const char *path, impact_paths *ppaths,
                           impact_files *pold)
{
    impact_reader reader;
    impact_file *pfile;
    impact_rule *prule;
    char *ptext = hx_read_file(path, NULL);
    char *pline;
    double written;
    long long npaths;
    long long nfiles;
    long long nrules;
    long long ntargets;
    long long nprereqs;
    long long i;
    long long r;
    long long k;
    long long id;

    if (!ptext)
        return 0.0;
    reader.p = ptext;
    reader.bad = 0;
    pline = impact_line_(&reader);
    if (!pline || strcmp(pline, HX_IMPACT_MAGIC) != 0)
        reader.bad = 1;
    written = (double)impact_field_(&reader, "written_ms");
    npaths = impact_field_(&reader, "paths");
    for (i = 0; i < npaths && !reader.bad; i++)
    {
        pline = impact_line_(&reader);
        if (!pline || impact_intern_(ppaths, pline) != (int)i)
            reader.bad = 1;
    }
    nfiles = impact_field_(&reader, "files");
    for (i = 0; i < nfiles && !reader.bad; i++)
    {
        pline = impact_line_(&reader);
        if (!pline || pline[0] != 'f' || pline[1] != ' ')
        {
            reader.bad = 1;
            break;
        }
        pline++;
        pfile = impact_add_file_(pold);
        pfile->size = impact_num_(&pline, &reader);
        pfile->mtime_ns = impact_num_(&pline, &reader);
        pfile->path = (int)impact_num_(&pline, &reader);
        nrules = impact_num_(&pline, &reader);
        if (pfile->path < 0 || pfile->path >= npaths)
            reader.bad = 1;
        for (r = 0; r < nrules && !reader.bad; r++)
        {
            pline = impact_line_(&reader);
            if (!pline || pline[0] != 'r' || pline[1] != ' ')
            {
                reader.bad = 1;
                break;
            }
            pline++;
            ntargets = impact_num_(&pline, &reader);
            nprereqs = impact_num_(&pline, &reader);
            if (reader.bad || ntargets < 0 || nprereqs < 1 ||
                ntargets + nprereqs > npaths * 2 + 16)
            {
                reader.bad = 1;
                break;
            }
            prule = impact_add_rule_(pfile, (int)ntargets, (int)nprereqs);
            for (k = 0; k < ntargets + nprereqs && !reader.bad; k++)
            {
                id = impact_num_(&pline, &reader);
                if (id < 0 || id >= npaths)
                    reader.bad = 1;
                else
                    prule->ids[k] = (int)id;
            }
        }
    }
    free(ptext);
    if (reader.bad)
    {
        impact_files_free_(pold);
        impact_paths_free_(ppaths);
        return 0.0;
    }
    return written;
}

/* Writes the files and only the paths they use, renumbered. */
static void impact_save_(const char *path, const impact_paths *ppaths,
                         const impact_files *pfiles)
{
    const impact_file *pfile;
    const impact_rule *prule;
    int *pmap = (int *)hx_malloc(((size_t)ppaths->count + 1) * sizeof(int));
    int *porder = (int *)hx_malloc(((size_t)ppaths->count + 1) * sizeof(int));
    char *ptmp = hx_printf("%s.%ld.tmp", path, plat_pid());
    char *psize;
    char *pmtime;
    char *pwritten;
    FILE *pout;
    int used = 0;
    int i;
    int r;
    int k;

    for (i = 0; i < ppaths->count; i++)
        pmap[i] = -1;
    for (i = 0; i < pfiles->count; i++)
    {
        pfile = &pfiles->items[i];
        if (pmap[pfile->path] < 0)
        {
            pmap[pfile->path] = used;
            porder[used++] = pfile->path;
        }
        for (r = 0; r < pfile->nrules; r++)
        {
            prule = &pfile->rules[r];
            for (k = 0; k < prule->ntargets + prule->nprereqs; k++)
            {
                if (pmap[prule->ids[k]] < 0)
                {
                    pmap[prule->ids[k]] = used;
                    porder[used++] = prule->ids[k];
                }
            }
        }
    }
    pout = plat_fopen(ptmp, "wb");
    if (pout)
    {
        pwritten = hx_ll_text((long long)plat_wall_ms());
        fprintf(pout, "%s\nwritten_ms %s\npaths %d\n", HX_IMPACT_MAGIC,
                pwritten, used);
        free(pwritten);
        for (i = 0; i < used; i++)
            fprintf(pout, "%s\n", ppaths->strs[porder[i]]);
        fprintf(pout, "files %d\n", pfiles->count);
        for (i = 0; i < pfiles->count; i++)
        {
            pfile = &pfiles->items[i];
            psize = hx_ll_text(pfile->size);
            pmtime = hx_ll_text(pfile->mtime_ns);
            fprintf(pout, "f %s %s %d %d\n", psize, pmtime, pmap[pfile->path],
                    pfile->nrules);
            free(psize);
            free(pmtime);
            for (r = 0; r < pfile->nrules; r++)
            {
                prule = &pfile->rules[r];
                fprintf(pout, "r %d %d", prule->ntargets, prule->nprereqs);
                for (k = 0; k < prule->ntargets + prule->nprereqs; k++)
                    fprintf(pout, " %d", pmap[prule->ids[k]]);
                fputc('\n', pout);
            }
        }
    }
    if (!pout || fclose(pout) != 0 || plat_replace(ptmp, path) != 0)
        plat_remove(ptmp);
    free(ptmp);
    free(pmap);
    free(porder);
}

/* -- which binaries each rule speaks for --------------------------------- */

typedef struct impact_ctx
{
    hx_graph *pgraph;
    const impact_paths *ppaths;

    /* Per path index: a changed file. */
    const char *changed;

    /* Per binary: some depfile speaks for it; one of its inputs changed. */
    char *known;
    char *hit;
    char *pfor;
} impact_ctx;

/*
 * One rule: the binaries it speaks for are those its targets name, or the
 * whole table when the targets name none.
 */
static void impact_apply_(impact_ctx *pctx, const impact_rule *prule,
                          int table)
{
    hx_graph *pgraph = pctx->pgraph;
    int named = 0;
    int changed = 0;
    int b;
    int i;

    memset(pctx->pfor, 0, (size_t)pgraph->nbins + 1);
    for (i = 0; i < prule->ntargets; i++)
    {
        for (b = 0; b < pgraph->nbins; b++)
        {
            if (impact_names_binary_(pctx->ppaths->strs[prule->ids[i]],
                                     pgraph->bins[b].path))
            {
                pctx->pfor[b] = 1;
                named = 1;
            }
        }
    }
    if (!named)
    {
        for (b = 0; b < pgraph->nbins; b++)
            pctx->pfor[b] = pgraph->bins[b].table == table;
    }
    for (i = 0; i < prule->nprereqs && !changed; i++)
        changed = pctx->changed[prule->ids[prule->ntargets + i]];
    for (b = 0; b < pgraph->nbins; b++)
    {
        if (!pctx->pfor[b])
            continue;
        pctx->known[b] = 1;
        if (changed)
            pctx->hit[b] = 1;
    }
}

/*
 * The depfiles of every table: parsed now if new or changed, from the
 * cache otherwise. Returns 1 when the cache needs writing.
 */
static int impact_gather_(const hx_config *pconfig, const char *cache_path,
                          impact_paths *ppaths, impact_files *pcurrent,
                          hx_vec *pnotes)
{
    impact_files old = { NULL, 0, 0 };
    hx_vec found = { NULL, 0, 0 };
    plat_stat_info info;
    impact_file *pfile;
    impact_file *pcached;
    const char *path;
    double written = 0.0;
    int *pold_of;
    int nold_of;
    int reused = 0;
    int parsed = 0;
    int index;
    int i;
    int k;

    if (cache_path)
        written = impact_load_(cache_path, ppaths, &old);
    nold_of = ppaths->count;
    pold_of = (int *)hx_calloc((size_t)nold_of + 1, sizeof(int));
    for (i = 0; i < old.count; i++)
        pold_of[old.items[i].path] = i + 1;
    for (i = 0; i < pconfig->nbinaries; i++)
    {
        if (!pconfig->binaries[i].depfiles)
            continue;
        hx_glob_expand(pconfig->dir, pconfig->binaries[i].depfiles, &found);
        if (found.count == 0)
            hx_vec_push(pnotes, hx_printf("depfiles '%s' match no file",
                                          pconfig->binaries[i].depfiles));
        for (k = 0; k < found.count; k++)
        {
            path = (const char *)found.items[k];
            if (plat_stat(path, &info) != 0)
                hx_die("cannot read %s", path);
            index = impact_intern_(ppaths, path);
            pfile = impact_add_file_(pcurrent);
            pfile->path = index;
            pfile->size = info.size;
            pfile->mtime_ns = info.mtime_ns;
            pfile->table = i;
            pcached = index < nold_of && pold_of[index]
                          ? &old.items[pold_of[index] - 1]
                          : NULL;
            if (pcached && pcached->rules != NULL &&
                pcached->size == info.size &&
                pcached->mtime_ns == info.mtime_ns &&
                (double)info.mtime_ns / 1e6 < written - HX_IMPACT_RACY_MS)
            {
                pfile->rules = pcached->rules;
                pfile->nrules = pcached->nrules;
                pfile->cap = pcached->cap;
                pcached->rules = NULL;
                pcached->nrules = 0;
                pcached->cap = 0;
                reused++;
            }
            else
            {
                impact_parse_file_(ppaths, pfile, path, pconfig->dir);
                parsed++;
            }
        }
        hx_vec_free(&found);
    }
    i = old.count;
    impact_files_free_(&old);
    free(pold_of);
    return parsed > 0 || reused != i;
}

/* -- marking ------------------------------------------------------------- */

static int impact_input_hit_(const hx_config *pconfig, const hx_test *ptest,
                             const hx_vec *pfiles)
{
    char *ppattern;
    int hit = 0;
    int i;
    int k;

    for (i = 0; i < ptest->ninputs && !hit; i++)
    {
        ppattern = impact_norm_(pconfig->dir, ptest->inputs[i]);
        for (k = 0; k < pfiles->count && !hit; k++)
            hit = hx_glob_match(ppattern, (const char *)pfiles->items[k],
                                plat_paths_nocase());
        free(ppattern);
    }
    return hit;
}

static void impact_spread_(hx_graph *pgraph, int index)
{
    hx_test *ptest = &pgraph->tests[index];
    int i;

    for (i = 0; i < ptest->ndependents; i++)
    {
        if (pgraph->tests[ptest->dependents[i]].affected)
            continue;
        pgraph->tests[ptest->dependents[i]].affected = 1;
        impact_spread_(pgraph, ptest->dependents[i]);
    }
}

int hx_impact_mark(hx_graph *pgraph, const hx_config *pconfig,
                   const hx_vec *pfiles, const char *cache_dir,
                   hx_vec *pnotes)
{
    impact_paths paths;
    impact_files current = { NULL, 0, 0 };
    impact_ctx ctx;
    hx_test *ptest;
    char *pcache_path = cache_dir ? hx_path_join(cache_dir, "impact.txt")
                                  : NULL;
    char *pchanged;
    int count = 0;
    int index;
    int i;
    int r;

    memset(&paths, 0, sizeof paths);
    if (impact_gather_(pconfig, pcache_path, &paths, &current, pnotes) &&
        pcache_path && plat_mkdirs(cache_dir) == 0)
        impact_save_(pcache_path, &paths, &current);
    pchanged = (char *)hx_calloc((size_t)paths.count + 1, 1);
    for (i = 0; i < pfiles->count; i++)
    {
        index = impact_find_(&paths, (const char *)pfiles->items[i]);
        if (index >= 0)
            pchanged[index] = 1;
    }
    memset(&ctx, 0, sizeof ctx);
    ctx.pgraph = pgraph;
    ctx.ppaths = &paths;
    ctx.changed = pchanged;
    ctx.known = (char *)hx_calloc((size_t)pgraph->nbins + 1, 1);
    ctx.hit = (char *)hx_calloc((size_t)pgraph->nbins + 1, 1);
    ctx.pfor = (char *)hx_calloc((size_t)pgraph->nbins + 1, 1);
    for (i = 0; i < current.count; i++)
    {
        for (r = 0; r < current.items[i].nrules; r++)
            impact_apply_(&ctx, &current.items[i].rules[r],
                          current.items[i].table);
    }
    for (i = 0; i < pgraph->nbins; i++)
    {
        if (impact_in_(pfiles, pgraph->bins[i].path))
            ctx.hit[i] = 1;
        if (!ctx.known[i])
        {
            ctx.hit[i] = 1;
            hx_vec_push(pnotes,
                        hx_printf("no depfile names the inputs of %s: all its "
                                  "tests count as affected",
                                  pgraph->bins[i].path));
        }
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        ptest = &pgraph->tests[i];
        ptest->affected =
            ctx.hit[ptest->binary] || impact_input_hit_(pconfig, ptest, pfiles);
    }
    for (i = 0; i < pgraph->ntests; i++)
    {
        if (pgraph->tests[i].affected)
            impact_spread_(pgraph, i);
    }
    for (i = 0; i < pgraph->ntests; i++)
        count += pgraph->tests[i].affected;
    free(ctx.known);
    free(ctx.hit);
    free(ctx.pfor);
    free(pchanged);
    free(pcache_path);
    impact_files_free_(&current);
    impact_paths_free_(&paths);
    return count;
}
