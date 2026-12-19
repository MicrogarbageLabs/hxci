/* config.c - see config.h. */
#include "config.h"

#include <stdlib.h>
#include <string.h>

#include "plat.h"
#include "util.h"

enum
{
    CFG_STRING,
    CFG_INT,
    CFG_BOOL
};

typedef struct cfg_value
{
    int kind;
    char *text;
    long number;
} cfg_value;

static void cfg_strip_comment_(char *line)
{
    char *pscan;
    char quote = 0;

    for (pscan = line; *pscan; pscan++)
    {
        if (quote)
        {
            if (quote == '"' && *pscan == '\\' && pscan[1])
                pscan++;
            else if (*pscan == quote)
                quote = 0;
        }
        else if (*pscan == '"' || *pscan == '\'')
        {
            quote = *pscan;
        }
        else if (*pscan == '#')
        {
            *pscan = '\0';
            break;
        }
    }
}

static char *cfg_trim_(char *text)
{
    char *pend;

    while (*text == ' ' || *text == '\t')
        text++;
    pend = text + strlen(text);
    while (pend > text &&
           (pend[-1] == ' ' || pend[-1] == '\t' || pend[-1] == '\r'))
        pend--;
    *pend = '\0';
    return text;
}

static int cfg_key_char_(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c == '-';
}

static void cfg_after_value_(const char *path, int line, const char *rest)
{
    while (*rest == ' ' || *rest == '\t')
        rest++;
    if (*rest)
        hx_die("%s:%d: unexpected text after the value: %s", path, line,
               rest);
}

static void cfg_value_(const char *path, int line, const char *text,
                       cfg_value *pvalue)
{
    hx_buf out = { NULL, 0, 0 };
    const char *pscan;
    const char *pend;
    char *pnumber_end;

    memset(pvalue, 0, sizeof *pvalue);
    if (text[0] == '"')
    {
        hx_buf_addn(&out, "", 0);
        for (pscan = text + 1; *pscan && *pscan != '"'; pscan++)
        {
            if (*pscan != '\\')
            {
                hx_buf_addn(&out, pscan, 1);
                continue;
            }
            pscan++;
            if (*pscan == '\\' || *pscan == '"')
                hx_buf_addn(&out, pscan, 1);
            else if (*pscan == 'n')
                hx_buf_add(&out, "\n");
            else if (*pscan == 't')
                hx_buf_add(&out, "\t");
            else
                hx_die("%s:%d: unsupported escape in string (use '...' for "
                       "Windows paths, or forward slashes)",
                       path, line);
        }
        if (*pscan != '"')
            hx_die("%s:%d: unterminated string", path, line);
        cfg_after_value_(path, line, pscan + 1);
        pvalue->kind = CFG_STRING;
        pvalue->text = out.data;
        return;
    }
    if (text[0] == '\'')
    {
        pend = strchr(text + 1, '\'');
        if (!pend)
            hx_die("%s:%d: unterminated string", path, line);
        cfg_after_value_(path, line, pend + 1);
        pvalue->kind = CFG_STRING;
        pvalue->text = hx_strndup(text + 1, (size_t)(pend - text - 1));
        return;
    }
    if (strcmp(text, "true") == 0 || strcmp(text, "false") == 0)
    {
        pvalue->kind = CFG_BOOL;
        pvalue->number = text[0] == 't';
        return;
    }
    pvalue->number = strtol(text, &pnumber_end, 10);
    if (pnumber_end == text || *pnumber_end)
        hx_die("%s:%d: unsupported value '%s' (strings need quotes)", path,
               line, text);
    pvalue->kind = CFG_INT;
}

static const char *cfg_string_(const char *path, int line, const char *key,
                               const cfg_value *pvalue)
{
    if (pvalue->kind != CFG_STRING)
        hx_die("%s:%d: %s must be a string", path, line, key);
    return pvalue->text;
}

static int cfg_int_(const char *path, int line, const char *key,
                    const cfg_value *pvalue, long minimum)
{
    if (pvalue->kind != CFG_INT || pvalue->number < minimum ||
        pvalue->number > 1000000)
        hx_die("%s:%d: %s must be a whole number, at least %ld", path, line,
               key, minimum);
    return (int)pvalue->number;
}

static int cfg_bool_(const char *path, int line, const char *key,
                     const cfg_value *pvalue)
{
    if (pvalue->kind != CFG_BOOL)
        hx_die("%s:%d: %s must be true or false", path, line, key);
    return (int)pvalue->number;
}

static void cfg_set_(hx_config *pconfig, int binary, int line,
                     const char *key, const cfg_value *pvalue)
{
    const char *path = pconfig->path;
    hx_config_binary *pbinary;

    if (binary < 0)
    {
        if (strcmp(key, "temp") == 0)
            pconfig->temp = hx_strdup(cfg_string_(path, line, key, pvalue));
        else if (strcmp(key, "keep_runs") == 0)
            pconfig->keep_runs = cfg_int_(path, line, key, pvalue, 0);
        else if (strcmp(key, "jobs") == 0)
            pconfig->jobs = cfg_int_(path, line, key, pvalue, 1);
        else if (strcmp(key, "cache") == 0)
            pconfig->cache = cfg_bool_(path, line, key, pvalue);
        else if (strcmp(key, "cache_max_mb") == 0)
            pconfig->cache_max_mb = cfg_int_(path, line, key, pvalue, 1);
        else if (strcmp(key, "cache_days") == 0)
            pconfig->cache_days = cfg_int_(path, line, key, pvalue, 1);
        else
            hx_die("%s:%d: unknown key '%s' (temp, keep_runs, jobs, cache, "
                   "cache_max_mb, cache_days)",
                   path, line, key);
        return;
    }
    pbinary = &pconfig->binaries[binary];
    if (strcmp(key, "glob") == 0)
        pbinary->glob = hx_strdup(cfg_string_(path, line, key, pvalue));
    else if (strcmp(key, "depfiles") == 0)
        pbinary->depfiles = hx_strdup(cfg_string_(path, line, key, pvalue));
    else if (strcmp(key, "kind") == 0)
    {
        if (strcmp(cfg_string_(path, line, key, pvalue), "hxtests") == 0)
            pbinary->kind = HX_KIND_HXTESTS;
        else if (strcmp(pvalue->text, "libtest") == 0)
            pbinary->kind = HX_KIND_LIBTEST;
        else
            hx_die("%s:%d: kind is \"hxtests\" or \"libtest\", not '%s'",
                   path, line, pvalue->text);
    }
    else
        hx_die("%s:%d: unknown key '%s' in [[binaries]] (glob, depfiles, "
               "kind)",
               path, line, key);
}

void hx_config_load(hx_config *pconfig, const char *path)
{
    hx_vec lines = { NULL, 0, 0 };
    cfg_value value;
    char *ptext;
    char *pline;
    char *pequals;
    char *pkey;
    const char *pscan;
    int binary = -1;
    int line;
    int i;

    memset(pconfig, 0, sizeof *pconfig);
    pconfig->path = hx_strdup(path);
    pconfig->dir = hx_path_parent(path);
    pconfig->keep_runs = -1;
    pconfig->cache = 1;
    pconfig->cache_max_mb = 2048;
    pconfig->cache_days = 30;
    ptext = hx_read_file(path, NULL);
    if (!ptext)
        hx_die("cannot read %s", path);
    hx_split_lines(ptext, &lines);
    for (i = 0; i < lines.count; i++)
    {
        line = i + 1;
        pline = (char *)lines.items[i];
        if (i == 0 && hx_starts_with(pline, "\xEF\xBB\xBF"))
            pline += 3;
        cfg_strip_comment_(pline);
        pline = cfg_trim_(pline);
        if (pline[0] == '\0')
            continue;
        if (pline[0] == '[')
        {
            if (strcmp(pline, "[[binaries]]") != 0)
                hx_die("%s:%d: unknown table %s (hxci.toml has only "
                       "[[binaries]])",
                       path, line, pline);
            binary = pconfig->nbinaries++;
            pconfig->binaries = (hx_config_binary *)hx_realloc(
                pconfig->binaries,
                (size_t)pconfig->nbinaries * sizeof(hx_config_binary));
            memset(&pconfig->binaries[binary], 0, sizeof(hx_config_binary));
            pconfig->binaries[binary].line = line;
            continue;
        }
        pequals = strchr(pline, '=');
        if (!pequals)
            hx_die("%s:%d: expected key = value", path, line);
        *pequals = '\0';
        pkey = cfg_trim_(pline);
        for (pscan = pkey; *pscan; pscan++)
        {
            if (!cfg_key_char_((unsigned char)*pscan))
                break;
        }
        if (pkey[0] == '\0' || *pscan)
            hx_die("%s:%d: bad key '%s'", path, line, pkey);
        cfg_value_(path, line, cfg_trim_(pequals + 1), &value);
        cfg_set_(pconfig, binary, line, pkey, &value);
        free(value.text);
    }
    hx_vec_free(&lines);
    free(ptext);
    if (pconfig->nbinaries == 0)
        hx_die("%s: no [[binaries]] table says where the test binaries are",
               path);
    for (i = 0; i < pconfig->nbinaries; i++)
    {
        if (!pconfig->binaries[i].glob)
            hx_die("%s:%d: [[binaries]] needs a glob", path,
                   pconfig->binaries[i].line);
    }
}

char *hx_config_find(const char *dir)
{
    char *pdir = hx_strdup(dir);
    char *pparent;
    char *ppath;

    for (;;)
    {
        ppath = hx_path_join(pdir, "hxci.toml");
        if (plat_is_file(ppath))
        {
            free(pdir);
            return ppath;
        }
        free(ppath);
        pparent = hx_path_parent(pdir);
        if (strcmp(pparent, pdir) == 0)
        {
            free(pparent);
            free(pdir);
            return NULL;
        }
        free(pdir);
        pdir = pparent;
    }
}
