/* glob.c - see glob.h. */
#include "glob.h"

#include <stdlib.h>
#include <string.h>

#include "plat.h"

typedef struct glob_ctx
{
    char **segs;
    int nsegs;
    int nocase;
    hx_vec *presults;
} glob_ctx;

typedef struct glob_names
{
    hx_vec names;
    int dirs_only;
} glob_names;

static int glob_lower_(int c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A' + 'a';
    return c;
}

int hx_glob_match(const char *pattern, const char *text, int nocase)
{
    const char *pstar = NULL;
    const char *pmark = NULL;

    while (*text)
    {
        if (*pattern == '*')
        {
            pstar = pattern++;
            pmark = text;
            continue;
        }
        if (*pattern == '?' ||
            (*pattern &&
             (nocase ? glob_lower_((unsigned char)*pattern) ==
                           glob_lower_((unsigned char)*text)
                     : *pattern == *text)))
        {
            pattern++;
            text++;
            continue;
        }
        if (!pstar)
            return 0;

        /* Let the last '*' swallow one more character and retry. */
        pattern = pstar + 1;
        text = ++pmark;
    }
    while (*pattern == '*')
        pattern++;
    return *pattern == '\0';
}

int hx_glob_has_wild(const char *pattern)
{
    return strpbrk(pattern, "*?") != NULL;
}

static int glob_collect_(const char *name, int is_dir, void *puser)
{
    glob_names *pnames = (glob_names *)puser;

    if (is_dir || !pnames->dirs_only)
        hx_vec_push(&pnames->names, hx_strdup(name));
    return 1;
}

static void glob_walk_(glob_ctx *pctx, const char *dir, int index)
{
    glob_names listing;
    const char *seg;
    const char *name;
    char *path;
    int last = index + 1 == pctx->nsegs;
    int i;

    if (index == pctx->nsegs)
    {
        hx_vec_push(pctx->presults, hx_strdup(dir));
        return;
    }
    seg = pctx->segs[index];
    memset(&listing, 0, sizeof listing);
    if (strcmp(seg, "**") == 0)
    {
        glob_walk_(pctx, dir, index + 1);
        listing.dirs_only = 1;
        plat_list_dir(dir, glob_collect_, &listing);
        for (i = 0; i < listing.names.count; i++)
        {
            name = (const char *)listing.names.items[i];
            if (name[0] == '.')
                continue;
            path = hx_path_join(dir, name);
            glob_walk_(pctx, path, index);
            free(path);
        }
        hx_vec_free(&listing.names);
        return;
    }
    if (!hx_glob_has_wild(seg))
    {
        path = hx_path_join(dir, seg);
        if (last ? plat_is_file(path) || plat_is_dir(path)
                 : plat_is_dir(path))
            glob_walk_(pctx, path, index + 1);
        free(path);
        return;
    }
    plat_list_dir(dir, glob_collect_, &listing);
    for (i = 0; i < listing.names.count; i++)
    {
        name = (const char *)listing.names.items[i];
        if (name[0] == '.' && seg[0] != '.')
            continue;
        if (!hx_glob_match(seg, name, pctx->nocase))
            continue;
        path = hx_path_join(dir, name);
        if (last || plat_is_dir(path))
            glob_walk_(pctx, path, index + 1);
        free(path);
    }
    hx_vec_free(&listing.names);
}

static int glob_sort_(const void *pa, const void *pb)
{
    return strcmp(*(const char *const *)pa, *(const char *const *)pb);
}

void hx_glob_expand(const char *root, const char *pattern, hx_vec *presults)
{
    glob_ctx ctx;
    hx_vec found = { NULL, 0, 0 };
    char *pcopy;
    char *pscan;
    char *pstart;
    char *pbase;
    int i;

    /* Absolute patterns start from their own root ("/", "C:/"). */
    pcopy = hx_path_clean(pattern);
    if (plat_is_absolute(pcopy))
    {
        pstart = strchr(pcopy, '/') + 1;
        pbase = hx_strndup(pcopy, (size_t)(pstart - pcopy));
    }
    else
    {
        pstart = pcopy;
        pbase = hx_strdup(root);
    }
    memset(&ctx, 0, sizeof ctx);
    ctx.segs = (char **)hx_calloc(strlen(pcopy) + 1, sizeof(char *));
    ctx.nocase = plat_paths_nocase();
    ctx.presults = &found;
    for (pscan = pstart;; pscan++)
    {
        if (*pscan != '/' && *pscan != '\0')
            continue;
        if (pscan > pstart)
            ctx.segs[ctx.nsegs++] = pstart;
        if (*pscan == '\0')
            break;
        *pscan = '\0';
        pstart = pscan + 1;
    }
    if (ctx.nsegs > 0)
        glob_walk_(&ctx, pbase, 0);
    if (found.count > 1)
        qsort(found.items, (size_t)found.count, sizeof(void *), glob_sort_);
    for (i = 0; i < found.count; i++)
    {
        if (i > 0 && strcmp((char *)found.items[i],
                            (char *)found.items[i - 1]) == 0)
        {
            free(found.items[i]);
            continue;
        }
        hx_vec_push(presults, found.items[i]);
    }
    free(found.items);
    free(ctx.segs);
    free(pcopy);
    free(pbase);
}
