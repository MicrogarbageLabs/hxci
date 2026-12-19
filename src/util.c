/* util.c - see util.h. */
#include "util.h"

#include <stdlib.h>
#include <string.h>

#include "plat.h"

void hx_die(const char *fmt, ...)
{
    va_list args;

    fflush(stdout);
    fputs("hxci: error: ", stderr);
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    fputc('\n', stderr);
    exit(2);
}

void *hx_malloc(size_t size)
{
    void *pmem = malloc(size ? size : 1);

    if (!pmem)
        hx_die("out of memory");
    return pmem;
}

void *hx_calloc(size_t count, size_t size)
{
    void *pmem = calloc(count ? count : 1, size ? size : 1);

    if (!pmem)
        hx_die("out of memory");
    return pmem;
}

void *hx_realloc(void *pold, size_t size)
{
    void *pmem = realloc(pold, size ? size : 1);

    if (!pmem)
        hx_die("out of memory");
    return pmem;
}

char *hx_strdup(const char *text)
{
    return hx_strndup(text, strlen(text));
}

char *hx_strndup(const char *text, size_t len)
{
    char *pcopy = (char *)hx_malloc(len + 1);

    memcpy(pcopy, text, len);
    pcopy[len] = '\0';
    return pcopy;
}

char *hx_vprintf(const char *fmt, va_list args)
{
    va_list copy;
    char *ptext;
    int len;

    va_copy(copy, args);
    len = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (len < 0)
        hx_die("bad format string '%s'", fmt);
    ptext = (char *)hx_malloc((size_t)len + 1);
    vsnprintf(ptext, (size_t)len + 1, fmt, args);
    return ptext;
}

char *hx_printf(const char *fmt, ...)
{
    va_list args;
    char *ptext;

    va_start(args, fmt);
    ptext = hx_vprintf(fmt, args);
    va_end(args);
    return ptext;
}

/* -- buffers and vectors ------------------------------------------------- */

void hx_buf_addn(hx_buf *pbuf, const char *text, size_t len)
{
    size_t want = pbuf->len + len + 1;

    if (want > pbuf->cap)
    {
        if (want < pbuf->cap * 2)
            want = pbuf->cap * 2;
        if (want < 64)
            want = 64;
        pbuf->data = (char *)hx_realloc(pbuf->data, want);
        pbuf->cap = want;
    }
    memcpy(pbuf->data + pbuf->len, text, len);
    pbuf->len += len;
    pbuf->data[pbuf->len] = '\0';
}

void hx_buf_add(hx_buf *pbuf, const char *text)
{
    hx_buf_addn(pbuf, text, strlen(text));
}

void hx_buf_addf(hx_buf *pbuf, const char *fmt, ...)
{
    va_list args;
    char *ptext;

    va_start(args, fmt);
    ptext = hx_vprintf(fmt, args);
    va_end(args);
    hx_buf_add(pbuf, ptext);
    free(ptext);
}

void hx_buf_free(hx_buf *pbuf)
{
    free(pbuf->data);
    pbuf->data = NULL;
    pbuf->len = 0;
    pbuf->cap = 0;
}

void hx_vec_push(hx_vec *pvec, void *pitem)
{
    if (pvec->count == pvec->cap)
    {
        pvec->cap = pvec->cap ? pvec->cap * 2 : 8;
        pvec->items = (void **)hx_realloc(pvec->items,
                                          (size_t)pvec->cap * sizeof(void *));
    }
    pvec->items[pvec->count++] = pitem;
}

void hx_vec_free(hx_vec *pvec)
{
    int i;

    for (i = 0; i < pvec->count; i++)
        free(pvec->items[i]);
    free(pvec->items);
    pvec->items = NULL;
    pvec->count = 0;
    pvec->cap = 0;
}

/* -- files --------------------------------------------------------------- */

char *hx_read_file(const char *path, size_t *psize)
{
    FILE *pfile = plat_fopen(path, "rb");
    hx_buf text = { NULL, 0, 0 };
    char chunk[4096];
    size_t got;

    if (!pfile)
        return NULL;
    hx_buf_addn(&text, "", 0);
    while ((got = fread(chunk, 1, sizeof chunk, pfile)) > 0)
        hx_buf_addn(&text, chunk, got);
    fclose(pfile);
    if (psize)
        *psize = text.len;
    return text.data;
}

int hx_write_file(const char *path, const char *text)
{
    FILE *pfile = plat_fopen(path, "wb");
    size_t len = strlen(text);
    int ok;

    if (!pfile)
        return -1;
    ok = fwrite(text, 1, len, pfile) == len;
    if (fclose(pfile) != 0)
        ok = 0;
    return ok ? 0 : -1;
}

void hx_split_lines(const char *text, hx_vec *plines)
{
    const char *pstart = text;
    const char *pscan;
    size_t len;

    for (pscan = text;; pscan++)
    {
        if (*pscan != '\n' && *pscan != '\0')
            continue;
        len = (size_t)(pscan - pstart);
        if (len > 0 && pstart[len - 1] == '\r')
            len--;
        if (*pscan != '\0' || len > 0)
            hx_vec_push(plines, hx_strndup(pstart, len));
        if (*pscan == '\0')
            break;
        pstart = pscan + 1;
    }
}

int hx_starts_with(const char *text, const char *prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

/* -- paths --------------------------------------------------------------- */

static size_t hx_path_root_len_(const char *path)
{
    if (path[0] == '/' && path[1] == '/')
        return 2;
    if (((path[0] >= 'A' && path[0] <= 'Z') ||
         (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':' && path[2] == '/')
        return 3;
    if (path[0] == '/')
        return 1;
    return 0;
}

char *hx_path_join(const char *base, const char *name)
{
    size_t len = strlen(base);

    if (len == 0)
        return hx_strdup(name);
    if (base[len - 1] == '/' || base[len - 1] == '\\')
        return hx_printf("%s%s", base, name);
    return hx_printf("%s/%s", base, name);
}

static void hx_path_push_(char **psegs, int *pcount, char *pseg,
                          size_t root)
{
    if (pseg[0] == '\0' || strcmp(pseg, ".") == 0)
        return;
    if (strcmp(pseg, "..") == 0)
    {
        if (*pcount > 0 && strcmp(psegs[*pcount - 1], "..") != 0)
        {
            (*pcount)--;
            return;
        }

        /* "/.." is "/". */
        if (root > 0)
            return;
    }
    psegs[(*pcount)++] = pseg;
}

/* Backslashes to '/', and "." / ".." / repeated '/' resolved by text. */
char *hx_path_clean(const char *path)
{
    hx_buf out = { NULL, 0, 0 };
    char *pcopy = hx_strdup(path);
    char **psegs;
    char *pscan;
    char *pseg;
    size_t root;
    int count = 0;
    int done = 0;
    int i;

    for (pscan = pcopy; *pscan; pscan++)
    {
        if (*pscan == '\\')
            *pscan = '/';
    }
    root = hx_path_root_len_(pcopy);
    psegs = (char **)hx_malloc((strlen(pcopy) + 1) * sizeof(char *));
    pseg = pcopy + root;
    pscan = pseg;
    while (!done)
    {
        if (*pscan != '/' && *pscan != '\0')
        {
            pscan++;
            continue;
        }
        done = *pscan == '\0';
        *pscan = '\0';
        hx_path_push_(psegs, &count, pseg, root);
        pscan++;
        pseg = pscan;
    }
    hx_buf_addn(&out, pcopy, root);
    for (i = 0; i < count; i++)
    {
        if (i > 0)
            hx_buf_add(&out, "/");
        hx_buf_add(&out, psegs[i]);
    }
    if (out.len == 0)
        hx_buf_add(&out, ".");
    free(psegs);
    free(pcopy);
    return out.data;
}

char *hx_path_abs(const char *base, const char *path)
{
    char *pjoined;
    char *pclean;

    if (plat_is_absolute(path))
        return hx_path_clean(path);
    pjoined = hx_path_join(base, path);
    pclean = hx_path_clean(pjoined);
    free(pjoined);
    return pclean;
}

char *hx_path_parent(const char *path)
{
    size_t root = hx_path_root_len_(path);
    const char *pslash = strrchr(path, '/');
    size_t len;

    if (!pslash)
        return hx_strdup(".");
    len = (size_t)(pslash - path);

    /* "C:/a" and "C:/" both have "C:/" as parent; "/a" has "/". */
    if (len < root)
        return hx_strndup(path, root);
    return hx_strndup(path, len);
}

const char *hx_path_name(const char *path)
{
    const char *pslash = strrchr(path, '/');

    return pslash ? pslash + 1 : path;
}

static char *hx_reverse_(const char *digits, int len)
{
    char *ptext = (char *)hx_malloc((size_t)len + 1);
    int i;

    for (i = 0; i < len; i++)
        ptext[i] = digits[len - 1 - i];
    ptext[len] = '\0';
    return ptext;
}

char *hx_ll_text(long long value)
{
    char digits[32];
    unsigned long long magnitude;
    int len = 0;
    int negative = value < 0;

    magnitude = negative ? 0ULL - (unsigned long long)value
                         : (unsigned long long)value;
    do
    {
        digits[len++] = (char)('0' + (int)(magnitude % 10));
        magnitude /= 10;
    } while (magnitude);
    if (negative)
        digits[len++] = '-';
    return hx_reverse_(digits, len);
}

long long hx_text_ll(const char *text, long long fallback)
{
    long long value = 0;
    int negative = 0;

    if (!text || !*text)
        return fallback;
    if (*text == '-')
    {
        negative = 1;
        text++;
    }
    if (!*text)
        return fallback;
    for (; *text; text++)
    {
        if (*text < '0' || *text > '9')
            return fallback;
        value = value * 10 + (*text - '0');
    }
    return negative ? -value : value;
}

int hx_copy_file(const char *from, const char *to)
{
    char buffer[65536];
    FILE *pin = plat_fopen(from, "rb");
    FILE *pout;
    size_t got;
    int failed = 0;

    if (!pin)
        return -1;
    pout = plat_fopen(to, "wb");
    if (!pout)
    {
        fclose(pin);
        return -1;
    }
    while ((got = fread(buffer, 1, sizeof buffer, pin)) > 0)
    {
        if (fwrite(buffer, 1, got, pout) != got)
        {
            failed = 1;
            break;
        }
    }
    if (ferror(pin))
        failed = 1;
    fclose(pin);
    if (fclose(pout) != 0)
        failed = 1;
    return failed ? -1 : 0;
}

typedef struct util_copy
{
    const char *from;
    const char *to;
    int failed;
} util_copy;

static int util_copy_entry_(const char *name, int is_dir, void *puser)
{
    util_copy *pcopy = (util_copy *)puser;
    char *pfrom = hx_path_join(pcopy->from, name);
    char *pto = hx_path_join(pcopy->to, name);

    if (is_dir ? hx_copy_tree(pfrom, pto) != 0
               : hx_copy_file(pfrom, pto) != 0)
        pcopy->failed = 1;
    free(pfrom);
    free(pto);
    return !pcopy->failed;
}

int hx_copy_tree(const char *from, const char *to)
{
    util_copy copy;

    copy.from = from;
    copy.to = to;
    copy.failed = 0;
    if (plat_mkdirs(to) != 0 || plat_list_dir(from, util_copy_entry_, &copy) != 0)
        return -1;
    return copy.failed ? -1 : 0;
}

typedef struct util_size
{
    const char *dir;
    long long total;
} util_size;

static int util_size_entry_(const char *name, int is_dir, void *puser)
{
    util_size *psize = (util_size *)puser;
    char *ppath = hx_path_join(psize->dir, name);

    (void)is_dir;
    psize->total += hx_tree_size(ppath);
    free(ppath);
    return 1;
}

long long hx_tree_size(const char *path)
{
    plat_stat_info info;
    util_size size;

    if (!plat_is_dir(path))
        return plat_stat(path, &info) == 0 ? info.size : 0;
    size.dir = path;
    size.total = 0;
    plat_list_dir(path, util_size_entry_, &size);
    return size.total;
}
