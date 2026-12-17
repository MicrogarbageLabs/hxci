/* json.h - a small JSON reader (DOM) and string writer for hxci. */
#ifndef HXCI_JSON_H
#define HXCI_JSON_H

#include <stddef.h>
#include <stdio.h>

struct hx_buf;

typedef enum hx_json_kind
{
    HX_JSON_NULL,
    HX_JSON_BOOL,
    HX_JSON_NUMBER,
    HX_JSON_STRING,
    HX_JSON_ARRAY,
    HX_JSON_OBJECT
} hx_json_kind;

typedef struct hx_json
{
    hx_json_kind kind;
    int boolean;
    double number;
    char *string;

    /* Array items, or object values in the order they appeared. */
    struct hx_json **items;

    /* Object keys, parallel to items; NULL for arrays. */
    char **keys;
    int count;
} hx_json;

/* NULL on error, with the reason in err. */
hx_json *hx_json_parse(const char *text, char *err, size_t errsize);
void hx_json_free(hx_json *pjson);

/* Member of an object, or NULL. */
const hx_json *hx_json_get(const hx_json *pobject, const char *key);

/* Typed members with fallbacks when missing or of another type. */
const char *hx_json_str(const hx_json *pobject, const char *key);
double hx_json_num(const hx_json *pobject, const char *key, double fallback);
int hx_json_bool(const hx_json *pobject, const char *key, int fallback);

/* Writes text as a JSON string literal; NULL writes null. */
void hx_json_write_str(FILE *pfile, const char *text);
void hx_json_buf_str(struct hx_buf *pbuf, const char *text);

#endif
