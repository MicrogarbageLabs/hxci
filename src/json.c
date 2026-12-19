/* json.c - see json.h. */
#include "json.h"

#include <stdlib.h>
#include <string.h>

#include "util.h"

#define HX_JSON_MAX_DEPTH 64

typedef struct hx_json_parser
{
    const char *start;
    const char *pos;
    char *err;
    size_t errsize;
    int failed;
    int depth;
} hx_json_parser;

static hx_json *json_value_(hx_json_parser *pparser);

static void json_fail_(hx_json_parser *pparser, const char *what)
{
    if (pparser->failed)
        return;
    pparser->failed = 1;
    snprintf(pparser->err, pparser->errsize, "%s at offset %ld", what,
             (long)(pparser->pos - pparser->start));
}

static void json_space_(hx_json_parser *pparser)
{
    while (*pparser->pos == ' ' || *pparser->pos == '\t' ||
           *pparser->pos == '\n' || *pparser->pos == '\r')
        pparser->pos++;
}

static hx_json *json_new_(hx_json_kind kind)
{
    hx_json *pjson = (hx_json *)hx_calloc(1, sizeof *pjson);

    pjson->kind = kind;
    return pjson;
}

static int json_hex_(const char *text, unsigned *pvalue)
{
    unsigned value = 0;
    int i;
    char c;

    for (i = 0; i < 4; i++)
    {
        c = text[i];
        value <<= 4;
        if (c >= '0' && c <= '9')
            value |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            value |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            value |= (unsigned)(c - 'A' + 10);
        else
            return 0;
    }
    *pvalue = value;
    return 1;
}

static void json_utf8_(hx_buf *pbuf, unsigned code)
{
    char bytes[4];
    size_t len;

    if (code < 0x80)
    {
        bytes[0] = (char)code;
        len = 1;
    }
    else if (code < 0x800)
    {
        bytes[0] = (char)(0xc0 | (code >> 6));
        bytes[1] = (char)(0x80 | (code & 0x3f));
        len = 2;
    }
    else if (code < 0x10000)
    {
        bytes[0] = (char)(0xe0 | (code >> 12));
        bytes[1] = (char)(0x80 | ((code >> 6) & 0x3f));
        bytes[2] = (char)(0x80 | (code & 0x3f));
        len = 3;
    }
    else
    {
        bytes[0] = (char)(0xf0 | (code >> 18));
        bytes[1] = (char)(0x80 | ((code >> 12) & 0x3f));
        bytes[2] = (char)(0x80 | ((code >> 6) & 0x3f));
        bytes[3] = (char)(0x80 | (code & 0x3f));
        len = 4;
    }
    hx_buf_addn(pbuf, bytes, len);
}

/* Reads a string literal; pos is at the opening quote. */
static char *json_string_(hx_json_parser *pparser)
{
    hx_buf text = { NULL, 0, 0 };
    unsigned code;
    unsigned low;
    char c;

    hx_buf_addn(&text, "", 0);
    pparser->pos++;
    for (;;)
    {
        c = *pparser->pos;
        if (c == '"')
        {
            pparser->pos++;
            return text.data;
        }
        if (c == '\0' || (unsigned char)c < 0x20)
        {
            json_fail_(pparser, "unterminated string");
            break;
        }
        if (c != '\\')
        {
            hx_buf_addn(&text, &c, 1);
            pparser->pos++;
            continue;
        }
        c = pparser->pos[1];
        if (c == '\0')
        {
            json_fail_(pparser, "unterminated string");
            break;
        }
        pparser->pos += 2;
        switch (c)
        {
        case '"':
            hx_buf_add(&text, "\"");
            break;
        case '\\':
            hx_buf_add(&text, "\\");
            break;
        case '/':
            hx_buf_add(&text, "/");
            break;
        case 'b':
            hx_buf_add(&text, "\b");
            break;
        case 'f':
            hx_buf_add(&text, "\f");
            break;
        case 'n':
            hx_buf_add(&text, "\n");
            break;
        case 'r':
            hx_buf_add(&text, "\r");
            break;
        case 't':
            hx_buf_add(&text, "\t");
            break;
        case 'u':
            if (!json_hex_(pparser->pos, &code))
            {
                json_fail_(pparser, "bad \\u escape");
                break;
            }
            pparser->pos += 4;

            /* A surrogate pair is two escapes. */
            if (code >= 0xd800 && code < 0xdc00 && pparser->pos[0] == '\\' &&
                pparser->pos[1] == 'u' &&
                json_hex_(pparser->pos + 2, &low) && low >= 0xdc00 &&
                low < 0xe000)
            {
                code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
                pparser->pos += 6;
            }
            json_utf8_(&text, code);
            break;
        default:
            json_fail_(pparser, "bad escape");
            break;
        }
        if (pparser->failed)
            break;
    }
    hx_buf_free(&text);
    return NULL;
}

static hx_json *json_number_(hx_json_parser *pparser)
{
    const char *pscan = pparser->pos;
    char *pend;
    hx_json *pjson;

    if (*pscan == '-')
        pscan++;
    if (*pscan < '0' || *pscan > '9')
    {
        json_fail_(pparser, "bad number");
        return NULL;
    }
    pjson = json_new_(HX_JSON_NUMBER);
    pjson->number = strtod(pparser->pos, &pend);
    pparser->pos = pend;
    return pjson;
}

static void json_add_(hx_json *pjson, int *pcap, char *key, hx_json *pitem)
{
    if (pjson->count == *pcap)
    {
        *pcap = *pcap ? *pcap * 2 : 8;
        pjson->items = (hx_json **)hx_realloc(
            pjson->items, (size_t)*pcap * sizeof(hx_json *));
        if (pjson->kind == HX_JSON_OBJECT)
            pjson->keys = (char **)hx_realloc(pjson->keys,
                                              (size_t)*pcap * sizeof(char *));
    }
    if (pjson->kind == HX_JSON_OBJECT)
        pjson->keys[pjson->count] = key;
    pjson->items[pjson->count++] = pitem;
}

static hx_json *json_container_(hx_json_parser *pparser, int object)
{
    hx_json *pjson = json_new_(object ? HX_JSON_OBJECT : HX_JSON_ARRAY);
    hx_json *pitem;
    char *pkey = NULL;
    int cap = 0;
    char close = object ? '}' : ']';

    if (++pparser->depth > HX_JSON_MAX_DEPTH)
    {
        json_fail_(pparser, "nested too deeply");
        return pjson;
    }
    pparser->pos++;
    json_space_(pparser);
    if (*pparser->pos == close)
    {
        pparser->pos++;
        pparser->depth--;
        return pjson;
    }
    while (!pparser->failed)
    {
        json_space_(pparser);
        if (object)
        {
            if (*pparser->pos != '"')
            {
                json_fail_(pparser, "expected a key");
                break;
            }
            pkey = json_string_(pparser);
            if (!pkey)
                break;
            json_space_(pparser);
            if (*pparser->pos != ':')
            {
                free(pkey);
                json_fail_(pparser, "expected ':'");
                break;
            }
            pparser->pos++;
        }
        pitem = json_value_(pparser);
        if (!pitem)
        {
            free(pkey);
            break;
        }
        json_add_(pjson, &cap, pkey, pitem);
        pkey = NULL;
        json_space_(pparser);
        if (*pparser->pos == ',')
        {
            pparser->pos++;
            continue;
        }
        if (*pparser->pos == close)
        {
            pparser->pos++;
            break;
        }
        json_fail_(pparser, object ? "expected ',' or '}'"
                                   : "expected ',' or ']'");
    }
    pparser->depth--;
    return pjson;
}

static hx_json *json_value_(hx_json_parser *pparser)
{
    hx_json *pjson = NULL;
    char *ptext;

    json_space_(pparser);
    switch (*pparser->pos)
    {
    case '{':
        pjson = json_container_(pparser, 1);
        break;
    case '[':
        pjson = json_container_(pparser, 0);
        break;
    case '"':
        ptext = json_string_(pparser);
        if (ptext)
        {
            pjson = json_new_(HX_JSON_STRING);
            pjson->string = ptext;
        }
        break;
    case 't':
    case 'f':
        if (strncmp(pparser->pos, "true", 4) == 0 ||
            strncmp(pparser->pos, "false", 5) == 0)
        {
            pjson = json_new_(HX_JSON_BOOL);
            pjson->boolean = *pparser->pos == 't';
            pparser->pos += pjson->boolean ? 4 : 5;
        }
        else
        {
            json_fail_(pparser, "unexpected text");
        }
        break;
    case 'n':
        if (strncmp(pparser->pos, "null", 4) == 0)
        {
            pjson = json_new_(HX_JSON_NULL);
            pparser->pos += 4;
        }
        else
        {
            json_fail_(pparser, "unexpected text");
        }
        break;
    default:
        pjson = json_number_(pparser);
        break;
    }
    if (pparser->failed && pjson)
    {
        hx_json_free(pjson);
        pjson = NULL;
    }
    return pjson;
}

hx_json *hx_json_parse(const char *text, char *err, size_t errsize)
{
    hx_json_parser parser;
    hx_json *pjson;

    memset(&parser, 0, sizeof parser);
    parser.start = text;
    parser.pos = text;
    parser.err = err;
    parser.errsize = errsize;
    pjson = json_value_(&parser);
    if (pjson)
    {
        json_space_(&parser);
        if (*parser.pos != '\0')
        {
            json_fail_(&parser, "text after the value");
            hx_json_free(pjson);
            pjson = NULL;
        }
    }
    else
    {
        json_fail_(&parser, "no value");
    }
    return pjson;
}

void hx_json_free(hx_json *pjson)
{
    int i;

    if (!pjson)
        return;
    for (i = 0; i < pjson->count; i++)
    {
        hx_json_free(pjson->items[i]);
        if (pjson->keys)
            free(pjson->keys[i]);
    }
    free(pjson->items);
    free(pjson->keys);
    free(pjson->string);
    free(pjson);
}

const hx_json *hx_json_get(const hx_json *pobject, const char *key)
{
    int i;

    if (!pobject || pobject->kind != HX_JSON_OBJECT)
        return NULL;
    for (i = 0; i < pobject->count; i++)
    {
        if (strcmp(pobject->keys[i], key) == 0)
            return pobject->items[i];
    }
    return NULL;
}

const char *hx_json_str(const hx_json *pobject, const char *key)
{
    const hx_json *pitem = hx_json_get(pobject, key);

    return pitem && pitem->kind == HX_JSON_STRING ? pitem->string : NULL;
}

double hx_json_num(const hx_json *pobject, const char *key, double fallback)
{
    const hx_json *pitem = hx_json_get(pobject, key);

    return pitem && pitem->kind == HX_JSON_NUMBER ? pitem->number : fallback;
}

int hx_json_bool(const hx_json *pobject, const char *key, int fallback)
{
    const hx_json *pitem = hx_json_get(pobject, key);

    return pitem && pitem->kind == HX_JSON_BOOL ? pitem->boolean : fallback;
}

void hx_json_buf_str(hx_buf *pbuf, const char *text)
{
    const unsigned char *pscan;
    char escape[8];

    if (!text)
    {
        hx_buf_add(pbuf, "null");
        return;
    }
    hx_buf_add(pbuf, "\"");
    for (pscan = (const unsigned char *)text; *pscan; pscan++)
    {
        if (*pscan == '"')
            hx_buf_add(pbuf, "\\\"");
        else if (*pscan == '\\')
            hx_buf_add(pbuf, "\\\\");
        else if (*pscan == '\n')
            hx_buf_add(pbuf, "\\n");
        else if (*pscan == '\r')
            hx_buf_add(pbuf, "\\r");
        else if (*pscan == '\t')
            hx_buf_add(pbuf, "\\t");
        else if (*pscan < 0x20)
        {
            snprintf(escape, sizeof escape, "\\u%04x", *pscan);
            hx_buf_add(pbuf, escape);
        }
        else
            hx_buf_addn(pbuf, (const char *)pscan, 1);
    }
    hx_buf_add(pbuf, "\"");
}

void hx_json_write_str(FILE *pfile, const char *text)
{
    hx_buf buf = { NULL, 0, 0 };

    hx_json_buf_str(&buf, text);
    fputs(buf.data, pfile);
    hx_buf_free(&buf);
}
