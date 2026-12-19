/* util.h - memory, strings, buffers, files and paths for hxci. */
#ifndef HXCI_UTIL_H
#define HXCI_UTIL_H

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

#define HXCI_VERSION "0.7"
#define HXCI_PROTOCOL 1

#if defined(__MINGW_PRINTF_FORMAT)
#define HX_PRINTF_(fmt, args) \
    __attribute__((format(__MINGW_PRINTF_FORMAT, fmt, args)))
#elif defined(__GNUC__)
#define HX_PRINTF_(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define HX_PRINTF_(fmt, args)
#endif

/* Prints "hxci: error: ..." and exits 2. Main thread only. */
void hx_die(const char *fmt, ...) HX_PRINTF_(1, 2);

/* Allocation that cannot fail (dies instead). */
void *hx_malloc(size_t size);
void *hx_calloc(size_t count, size_t size);
void *hx_realloc(void *pold, size_t size);
char *hx_strdup(const char *text);
char *hx_strndup(const char *text, size_t len);
char *hx_printf(const char *fmt, ...) HX_PRINTF_(1, 2);
char *hx_vprintf(const char *fmt, va_list args);

typedef struct hx_buf
{
    char *data;
    size_t len;
    size_t cap;
} hx_buf;

void hx_buf_add(hx_buf *pbuf, const char *text);
void hx_buf_addn(hx_buf *pbuf, const char *text, size_t len);
void hx_buf_addf(hx_buf *pbuf, const char *fmt, ...) HX_PRINTF_(2, 3);
void hx_buf_free(hx_buf *pbuf);

typedef struct hx_vec
{
    void **items;
    int count;
    int cap;
} hx_vec;

void hx_vec_push(hx_vec *pvec, void *pitem);

/* Frees the items too. */
void hx_vec_free(hx_vec *pvec);

/* The whole file, NUL-terminated; NULL if it cannot be read. */
char *hx_read_file(const char *path, size_t *psize);
int hx_write_file(const char *path, const char *text);

/* Splits text into lines (without \r\n); the pieces are new strings. */
void hx_split_lines(const char *text, hx_vec *plines);

int hx_starts_with(const char *text, const char *prefix);

/* Decimal text of a long long (printf's %lld is not portable to old C
 * runtimes), and back; hx_text_ll returns fallback on bad text. */
char *hx_ll_text(long long value);
long long hx_text_ll(const char *text, long long fallback);

/* Copies a file; 0 on success. */
int hx_copy_file(const char *from, const char *to);

/* Copies a directory tree into to (created); 0 on success. */
int hx_copy_tree(const char *from, const char *to);

/* Total size of the files under path (or of path itself). */
long long hx_tree_size(const char *path);

/* Paths: '/' separated; results are new strings. */
char *hx_path_join(const char *base, const char *name);
char *hx_path_clean(const char *path);
char *hx_path_abs(const char *base, const char *path);
char *hx_path_parent(const char *path);
const char *hx_path_name(const char *path);

#endif
