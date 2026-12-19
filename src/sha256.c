/* sha256.c - see sha256.h. */
#include "sha256.h"

#include <stdio.h>
#include <string.h>

#include "plat.h"

#define SHA_ROR(x, n) ((((x) >> (n)) | ((x) << (32 - (n)))) & 0xffffffffUL)

static const unsigned long sha_k_[64] = {
    0x428a2f98UL, 0x71374491UL, 0xb5c0fbcfUL, 0xe9b5dba5UL, 0x3956c25bUL,
    0x59f111f1UL, 0x923f82a4UL, 0xab1c5ed5UL, 0xd807aa98UL, 0x12835b01UL,
    0x243185beUL, 0x550c7dc3UL, 0x72be5d74UL, 0x80deb1feUL, 0x9bdc06a7UL,
    0xc19bf174UL, 0xe49b69c1UL, 0xefbe4786UL, 0x0fc19dc6UL, 0x240ca1ccUL,
    0x2de92c6fUL, 0x4a7484aaUL, 0x5cb0a9dcUL, 0x76f988daUL, 0x983e5152UL,
    0xa831c66dUL, 0xb00327c8UL, 0xbf597fc7UL, 0xc6e00bf3UL, 0xd5a79147UL,
    0x06ca6351UL, 0x14292967UL, 0x27b70a85UL, 0x2e1b2138UL, 0x4d2c6dfcUL,
    0x53380d13UL, 0x650a7354UL, 0x766a0abbUL, 0x81c2c92eUL, 0x92722c85UL,
    0xa2bfe8a1UL, 0xa81a664bUL, 0xc24b8b70UL, 0xc76c51a3UL, 0xd192e819UL,
    0xd6990624UL, 0xf40e3585UL, 0x106aa070UL, 0x19a4c116UL, 0x1e376c08UL,
    0x2748774cUL, 0x34b0bcb5UL, 0x391c0cb3UL, 0x4ed8aa4aUL, 0x5b9cca4fUL,
    0x682e6ff3UL, 0x748f82eeUL, 0x78a5636fUL, 0x84c87814UL, 0x8cc70208UL,
    0x90befffaUL, 0xa4506cebUL, 0xbef9a3f7UL, 0xc67178f2UL
};

static void sha_block_(hx_sha256 *pctx, const unsigned char *p)
{
    unsigned long w[64];
    unsigned long a, b, c, d, e, f, g, h, t1, t2, s0, s1;
    int i;

    for (i = 0; i < 16; i++)
        w[i] = ((unsigned long)p[i * 4] << 24) |
               ((unsigned long)p[i * 4 + 1] << 16) |
               ((unsigned long)p[i * 4 + 2] << 8) | (unsigned long)p[i * 4 + 3];
    for (i = 16; i < 64; i++)
    {
        s0 = SHA_ROR(w[i - 15], 7) ^ SHA_ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        s1 = SHA_ROR(w[i - 2], 17) ^ SHA_ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = (w[i - 16] + s0 + w[i - 7] + s1) & 0xffffffffUL;
    }
    a = pctx->state[0];
    b = pctx->state[1];
    c = pctx->state[2];
    d = pctx->state[3];
    e = pctx->state[4];
    f = pctx->state[5];
    g = pctx->state[6];
    h = pctx->state[7];
    for (i = 0; i < 64; i++)
    {
        s1 = SHA_ROR(e, 6) ^ SHA_ROR(e, 11) ^ SHA_ROR(e, 25);
        t1 = (h + s1 + ((e & f) ^ (~e & g)) + sha_k_[i] + w[i]) & 0xffffffffUL;
        s0 = SHA_ROR(a, 2) ^ SHA_ROR(a, 13) ^ SHA_ROR(a, 22);
        t2 = (s0 + ((a & b) ^ (a & c) ^ (b & c))) & 0xffffffffUL;
        h = g;
        g = f;
        f = e;
        e = (d + t1) & 0xffffffffUL;
        d = c;
        c = b;
        b = a;
        a = (t1 + t2) & 0xffffffffUL;
    }
    pctx->state[0] = (pctx->state[0] + a) & 0xffffffffUL;
    pctx->state[1] = (pctx->state[1] + b) & 0xffffffffUL;
    pctx->state[2] = (pctx->state[2] + c) & 0xffffffffUL;
    pctx->state[3] = (pctx->state[3] + d) & 0xffffffffUL;
    pctx->state[4] = (pctx->state[4] + e) & 0xffffffffUL;
    pctx->state[5] = (pctx->state[5] + f) & 0xffffffffUL;
    pctx->state[6] = (pctx->state[6] + g) & 0xffffffffUL;
    pctx->state[7] = (pctx->state[7] + h) & 0xffffffffUL;
}

void hx_sha256_init(hx_sha256 *pctx)
{
    static const unsigned long start[8] = {
        0x6a09e667UL, 0xbb67ae85UL, 0x3c6ef372UL, 0xa54ff53aUL,
        0x510e527fUL, 0x9b05688cUL, 0x1f83d9abUL, 0x5be0cd19UL
    };

    memcpy(pctx->state, start, sizeof start);
    pctx->length = 0;
    pctx->used = 0;
}

void hx_sha256_add(hx_sha256 *pctx, const void *pdata, size_t len)
{
    const unsigned char *p = (const unsigned char *)pdata;
    size_t take;

    pctx->length += len;
    while (len > 0)
    {
        take = 64 - pctx->used;
        if (take > len)
            take = len;
        memcpy(pctx->block + pctx->used, p, take);
        pctx->used += take;
        p += take;
        len -= take;
        if (pctx->used == 64)
        {
            sha_block_(pctx, pctx->block);
            pctx->used = 0;
        }
    }
}

void hx_sha256_add_str(hx_sha256 *pctx, const char *text)
{
    hx_sha256_add(pctx, text, strlen(text));
}

void hx_sha256_hex(hx_sha256 *pctx, char hex[65])
{
    static const char digits[] = "0123456789abcdef";
    unsigned long long bits = pctx->length * 8;
    unsigned char pad = 0x80;
    unsigned char zero = 0;
    unsigned char tail[8];
    unsigned long word;
    unsigned int byte;
    int i;

    hx_sha256_add(pctx, &pad, 1);
    while (pctx->used != 56)
        hx_sha256_add(pctx, &zero, 1);
    for (i = 0; i < 8; i++)
        tail[i] = (unsigned char)(bits >> (56 - i * 8));
    hx_sha256_add(pctx, tail, 8);
    for (i = 0; i < 32; i++)
    {
        word = pctx->state[i / 4];
        byte = (unsigned int)(word >> (24 - (i % 4) * 8)) & 0xff;
        hex[i * 2] = digits[byte >> 4];
        hex[i * 2 + 1] = digits[byte & 15];
    }
    hex[64] = '\0';
}

int hx_sha256_file(const char *path, char hex[65])
{
    unsigned char buffer[65536];
    hx_sha256 ctx;
    FILE *pfile = plat_fopen(path, "rb");
    size_t got;
    int failed;

    if (!pfile)
        return -1;
    hx_sha256_init(&ctx);
    while ((got = fread(buffer, 1, sizeof buffer, pfile)) > 0)
        hx_sha256_add(&ctx, buffer, got);
    failed = ferror(pfile);
    fclose(pfile);
    if (failed)
        return -1;
    hx_sha256_hex(&ctx, hex);
    return 0;
}
