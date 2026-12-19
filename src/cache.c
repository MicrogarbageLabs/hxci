/* cache.c - see cache.h. */
#include "cache.h"

#include <stdlib.h>
#include <string.h>

#include "glob.h"
#include "json.h"
#include "plat.h"
#include "sha256.h"

/* Leftovers of an interrupted store are removed after this long. */
#define HX_ORPHAN_MS (60.0 * 60.0 * 1000.0)

static int cache_sort_str_(const void *pa, const void *pb)
{
    return strcmp(*(const char *const *)pa, *(const char *const *)pb);
}

/* Adds "input <name> <hash>" lines for one .inputs pattern. */
static void cache_add_inputs_(hx_sha256 *pctx, const char *root_dir,
                              const char *pattern)
{
    hx_vec found = { NULL, 0, 0 };
    char hash[65];
    const char *path;
    size_t root_len = strlen(root_dir);
    int i;

    hx_glob_expand(root_dir, pattern, &found);
    if (found.count == 0)
    {
        hx_sha256_add_str(pctx, "input ");
        hx_sha256_add_str(pctx, pattern);
        hx_sha256_add_str(pctx, " none\n");
        return;
    }
    if (found.count > 1)
        qsort(found.items, (size_t)found.count, sizeof(void *),
              cache_sort_str_);
    for (i = 0; i < found.count; i++)
    {
        path = (const char *)found.items[i];
        if (plat_is_dir(path))
            continue;
        if (hx_sha256_file(path, hash) != 0)
            strcpy(hash, "unreadable");

        /* Relative names, so a checkout elsewhere gives the same key. */
        if (strncmp(path, root_dir, root_len) == 0 && path[root_len] == '/')
            path += root_len + 1;
        hx_sha256_add_str(pctx, "input ");
        hx_sha256_add_str(pctx, path);
        hx_sha256_add_str(pctx, " ");
        hx_sha256_add_str(pctx, hash);
        hx_sha256_add_str(pctx, "\n");
    }
    hx_vec_free(&found);
}

char *hx_cache_key(const hx_graph *pgraph, const hx_test *ptest,
                   const char *root_dir, const char *assert_mode)
{
    hx_sha256 ctx;
    char hex[65];
    int i;

    hx_sha256_init(&ctx);
    hx_sha256_add_str(&ctx, "hxci-key 1\nbinary ");
    hx_sha256_add_str(&ctx, pgraph->bins[ptest->binary].hash
                                ? pgraph->bins[ptest->binary].hash
                                : "?");
    hx_sha256_add_str(&ctx, "\ntest ");
    hx_sha256_add_str(&ctx, ptest->id);
    hx_sha256_add_str(&ctx, "\nassert ");
    hx_sha256_add_str(&ctx, assert_mode ? assert_mode : "default");
    hx_sha256_add_str(&ctx, "\n");
    for (i = 0; i < ptest->ninputs; i++)
        cache_add_inputs_(&ctx, root_dir, ptest->inputs[i]);
    for (i = 0; i < ptest->ndeps; i++)
    {
        hx_sha256_add_str(&ctx, "dep ");
        hx_sha256_add_str(&ctx, pgraph->tests[ptest->deps[i]].key
                                    ? pgraph->tests[ptest->deps[i]].key
                                    : "?");
        hx_sha256_add_str(&ctx, "\n");
    }
    hx_sha256_hex(&ctx, hex);
    return hx_strdup(hex);
}

static char *cache_result_path_(const char *cache_dir, const char *key)
{
    return hx_printf("%s/results/%s.json", cache_dir, key);
}

static char *cache_outputs_path_(const char *cache_dir, const char *key)
{
    return hx_printf("%s/outputs/%s", cache_dir, key);
}

int hx_cache_lookup(const char *cache_dir, const hx_test *ptest,
                    const char *out_dir, char **prun, long *pms)
{
    hx_json *pdoc;
    char message[128];
    char *ppath = cache_result_path_(cache_dir, ptest->key);
    char *ptext = hx_read_file(ppath, NULL);
    char *pstored;
    const char *run;
    int hit = 0;

    pdoc = ptext ? hx_json_parse(ptext, message, sizeof message) : NULL;
    if (pdoc && hx_json_str(pdoc, "id") &&
        strcmp(hx_json_str(pdoc, "id"), ptest->id) == 0)
    {
        hit = 1;
        if (ptest->outputs)
        {
            pstored = cache_outputs_path_(cache_dir, ptest->key);
            if (!plat_is_dir(pstored) || hx_copy_tree(pstored, out_dir) != 0)
            {
                hit = 0;
                plat_rmtree(out_dir);
                plat_mkdirs(out_dir);
            }
            free(pstored);
        }
    }
    if (hit)
    {
        run = hx_json_str(pdoc, "run");
        *prun = hx_strdup(run ? run : "?");
        *pms = (long)hx_json_num(pdoc, "ms", 0);

        /* Rewritten so its time marks it as recently used. */
        hx_write_file(ppath, ptext);
    }
    hx_json_free(pdoc);
    free(ptext);
    free(ppath);
    return hit;
}

void hx_cache_store(const char *cache_dir, const hx_test *ptest,
                    const char *out_dir, const char *run_name)
{
    hx_buf text = { NULL, 0, 0 };
    char *presults = hx_path_join(cache_dir, "results");
    char *poutputs = hx_path_join(cache_dir, "outputs");
    char *ppath = cache_result_path_(cache_dir, ptest->key);
    char *ptmp = hx_printf("%s.%ld.tmp", ppath, plat_pid());
    char *pstored = cache_outputs_path_(cache_dir, ptest->key);
    char *pstaging;

    if (plat_mkdirs(presults) != 0 || plat_mkdirs(poutputs) != 0)
        goto done;

    /* Outputs first, so a result never points at outputs that are not
     * there yet. */
    if (ptest->outputs && !plat_is_dir(pstored))
    {
        pstaging = hx_printf("%s.%ld.tmp", pstored, plat_pid());
        plat_rmtree(pstaging);
        if (hx_copy_tree(out_dir, pstaging) != 0 ||
            plat_replace(pstaging, pstored) != 0)
        {
            plat_rmtree(pstaging);
            free(pstaging);
            goto done;
        }
        free(pstaging);
    }
    hx_buf_add(&text, "{\"id\":");
    hx_json_buf_str(&text, ptest->id);
    hx_buf_addf(&text, ",\"ms\":%ld,\"outputs\":%s,\"run\":", ptest->ms,
                ptest->outputs ? "true" : "false");
    hx_json_buf_str(&text, run_name);
    hx_buf_add(&text, "}\n");
    if (hx_write_file(ptmp, text.data) != 0 || plat_replace(ptmp, ppath) != 0)
        plat_remove(ptmp);
done:
    hx_buf_free(&text);
    free(presults);
    free(poutputs);
    free(ppath);
    free(ptmp);
    free(pstored);
}

/* -- trimming ------------------------------------------------------------ */

typedef struct cache_entry
{
    char *key;
    long long used_ns;
    long long bytes;
} cache_entry;

typedef struct cache_scan
{
    const char *cache_dir;
    cache_entry *pentries;
    int count;
    int cap;
} cache_scan;

static int cache_collect_(const char *name, int is_dir, void *puser)
{
    cache_scan *pscan = (cache_scan *)puser;
    plat_stat_info info;
    cache_entry *pentry;
    size_t len = strlen(name);
    char *ppath;
    char *pstored;

    if (is_dir || len != 64 + 5 || strcmp(name + 64, ".json") != 0)
        return 1;
    ppath = hx_printf("%s/results/%s", pscan->cache_dir, name);
    if (plat_stat(ppath, &info) == 0)
    {
        if (pscan->count == pscan->cap)
        {
            pscan->cap = pscan->cap ? pscan->cap * 2 : 64;
            pscan->pentries = (cache_entry *)hx_realloc(
                pscan->pentries, (size_t)pscan->cap * sizeof(cache_entry));
        }
        pentry = &pscan->pentries[pscan->count++];
        pentry->key = hx_strndup(name, 64);
        pentry->used_ns = info.mtime_ns;
        pstored = cache_outputs_path_(pscan->cache_dir, pentry->key);
        pentry->bytes = info.size + hx_tree_size(pstored);
        free(pstored);
    }
    free(ppath);
    return 1;
}

static int cache_sort_used_(const void *pa, const void *pb)
{
    const cache_entry *pleft = (const cache_entry *)pa;
    const cache_entry *pright = (const cache_entry *)pb;

    if (pleft->used_ns != pright->used_ns)
        return pleft->used_ns < pright->used_ns ? -1 : 1;
    return strcmp(pleft->key, pright->key);
}

static void cache_drop_(const char *cache_dir, const char *key)
{
    char *ppath = cache_result_path_(cache_dir, key);
    char *pstored = cache_outputs_path_(cache_dir, key);

    plat_remove(ppath);
    plat_rmtree(pstored);
    free(ppath);
    free(pstored);
}

typedef struct cache_orphans
{
    const char *cache_dir;
    hx_vec drop;
} cache_orphans;

/* Output directories with no result (and staging leftovers), if old. */
static int cache_find_orphan_(const char *name, int is_dir, void *puser)
{
    cache_orphans *porphans = (cache_orphans *)puser;
    plat_stat_info info;
    char *pstored;
    char *presult;
    char *pkey = hx_strndup(name, 64);

    (void)is_dir;
    pstored = hx_printf("%s/outputs/%s", porphans->cache_dir, name);
    presult = cache_result_path_(porphans->cache_dir, pkey);
    if ((strlen(name) != 64 || !plat_is_file(presult)) &&
        plat_stat(pstored, &info) == 0 &&
        (double)info.mtime_ns / 1e6 < plat_wall_ms() - HX_ORPHAN_MS)
        hx_vec_push(&porphans->drop, pstored);
    else
        free(pstored);
    free(presult);
    free(pkey);
    return 1;
}

void hx_cache_trim(const char *cache_dir, long long max_bytes, int max_days)
{
    cache_scan scan;
    cache_orphans orphans;
    char *presults = hx_path_join(cache_dir, "results");
    char *poutputs = hx_path_join(cache_dir, "outputs");
    long long now_ns = (long long)(plat_wall_ms() * 1e6);
    long long oldest_ns = now_ns - (long long)max_days * 86400LL * 1000000000LL;
    long long total = 0;
    int i;

    memset(&scan, 0, sizeof scan);
    scan.cache_dir = cache_dir;
    plat_list_dir(presults, cache_collect_, &scan);
    if (scan.count > 1)
        qsort(scan.pentries, (size_t)scan.count, sizeof(cache_entry),
              cache_sort_used_);
    for (i = 0; i < scan.count; i++)
        total += scan.pentries[i].bytes;
    for (i = 0; i < scan.count; i++)
    {
        if (scan.pentries[i].used_ns >= oldest_ns && total <= max_bytes)
            break;
        cache_drop_(cache_dir, scan.pentries[i].key);
        total -= scan.pentries[i].bytes;
    }
    for (i = 0; i < scan.count; i++)
        free(scan.pentries[i].key);
    free(scan.pentries);

    memset(&orphans, 0, sizeof orphans);
    orphans.cache_dir = cache_dir;
    plat_list_dir(poutputs, cache_find_orphan_, &orphans);
    for (i = 0; i < orphans.drop.count; i++)
        plat_rmtree((const char *)orphans.drop.items[i]);
    hx_vec_free(&orphans.drop);
    free(presults);
    free(poutputs);
}
