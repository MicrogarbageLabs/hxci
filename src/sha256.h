/* sha256.h - SHA-256 (FIPS 180-4) for content hashes and cache keys. */
#ifndef HXCI_SHA256_H
#define HXCI_SHA256_H

#include <stddef.h>

typedef struct hx_sha256
{
    unsigned long state[8];
    unsigned long long length;
    unsigned char block[64];
    size_t used;
} hx_sha256;

void hx_sha256_init(hx_sha256 *pctx);
void hx_sha256_add(hx_sha256 *pctx, const void *pdata, size_t len);
void hx_sha256_add_str(hx_sha256 *pctx, const char *text);

/* Writes 64 lowercase hex digits and a NUL to hex. */
void hx_sha256_hex(hx_sha256 *pctx, char hex[65]);

/* Hash of a file's contents. 0 on success. */
int hx_sha256_file(const char *path, char hex[65]);

#endif
