/* pop_blake2s.c - BLAKE2s-256, RFC 7693. Unkeyed, 32-byte digest only. */

#include "pop_blake2s.h"

#include <string.h>

static const uint32_t BLAKE2S_IV[8] = {
    0x6A09E667u, 0xBB67AE85u, 0x3C6EF372u, 0xA54FF53Au,
    0x510E527Fu, 0x9B05688Cu, 0x1F83D9ABu, 0x5BE0CD19u
};

static const uint8_t SIGMA[10][16] = {
    {  0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15 },
    { 14, 10,  4,  8,  9, 15, 13,  6,  1, 12,  0,  2, 11,  7,  5,  3 },
    { 11,  8, 12,  0,  5,  2, 15, 13, 10, 14,  3,  6,  7,  1,  9,  4 },
    {  7,  9,  3,  1, 13, 12, 11, 14,  2,  6,  5, 10,  4,  0, 15,  8 },
    {  9,  0,  5,  7,  2,  4, 10, 15, 14,  1, 11, 12,  6,  8,  3, 13 },
    {  2, 12,  6, 10,  0, 11,  8,  3,  4, 13,  7,  5, 15, 14,  1,  9 },
    { 12,  5,  1, 15, 14, 13,  4, 10,  0,  7,  6,  3,  9,  2,  8, 11 },
    { 13, 11,  7, 14, 12,  1,  3,  9,  5,  0, 15,  4,  8,  6,  2, 10 },
    {  6, 15, 14,  9, 11,  3,  0,  8, 12,  2, 13,  7,  1,  4, 10,  5 },
    { 10,  2,  8,  4,  7,  6,  1,  5, 15, 11,  9, 14,  3, 12, 13,  0 }
};

static inline uint32_t rotr32(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32 - n));
}

/* Byte-wise because the input buffer has no alignment guarantee. */
static inline uint32_t load32le(const uint8_t *p) {
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

#define G(a, b, c, d, x, y)                 \
    do {                                    \
        v[a] = v[a] + v[b] + (x);           \
        v[d] = rotr32(v[d] ^ v[a], 16);     \
        v[c] = v[c] + v[d];                 \
        v[b] = rotr32(v[b] ^ v[c], 12);     \
        v[a] = v[a] + v[b] + (y);           \
        v[d] = rotr32(v[d] ^ v[a], 8);      \
        v[c] = v[c] + v[d];                 \
        v[b] = rotr32(v[b] ^ v[c], 7);      \
    } while(0)

static void compress(pop_blake2s_t *ctx, int last) {
    uint32_t v[16];
    uint32_t m[16];

    for(int i = 0; i < 8; i++)
        v[i] = ctx->h[i];

    for(int i = 0; i < 8; i++)
        v[i + 8] = BLAKE2S_IV[i];

    v[12] ^= (uint32_t)(ctx->t & 0xFFFFFFFFu);
    v[13] ^= (uint32_t)(ctx->t >> 32);

    if(last)
        v[14] = ~v[14];

    for(int i = 0; i < 16; i++)
        m[i] = load32le(ctx->buf + i * 4);

    for(int r = 0; r < 10; r++) {
        const uint8_t *s = SIGMA[r];

        G(0, 4,  8, 12, m[s[0]],  m[s[1]]);
        G(1, 5,  9, 13, m[s[2]],  m[s[3]]);
        G(2, 6, 10, 14, m[s[4]],  m[s[5]]);
        G(3, 7, 11, 15, m[s[6]],  m[s[7]]);
        G(0, 5, 10, 15, m[s[8]],  m[s[9]]);
        G(1, 6, 11, 12, m[s[10]], m[s[11]]);
        G(2, 7,  8, 13, m[s[12]], m[s[13]]);
        G(3, 4,  9, 14, m[s[14]], m[s[15]]);
    }

    for(int i = 0; i < 8; i++)
        ctx->h[i] ^= v[i] ^ v[i + 8];
}

void pop_blake2s_init(pop_blake2s_t *ctx) {
    memset(ctx, 0, sizeof *ctx);

    for(int i = 0; i < 8; i++)
        ctx->h[i] = BLAKE2S_IV[i];

    /* Parameter block: digest length 32, key length 0, fanout 1, depth 1. */
    ctx->h[0] ^= 0x01010000u ^ (uint32_t)POP_BLAKE2S_LEN;
}

void pop_blake2s_update(pop_blake2s_t *ctx, const void *in, size_t len) {
    const uint8_t *p = in;

    while(len > 0) {
        /* Flush a full buffer only once more input follows: the last block
         * must go through the final compression, even when the message length
         * is an exact multiple of 64. */
        if(ctx->c == 64) {
            ctx->t += 64;
            compress(ctx, 0);
            ctx->c = 0;
        }

        size_t n = 64 - ctx->c;

        if(n > len)
            n = len;

        memcpy(ctx->buf + ctx->c, p, n);
        ctx->c += n;
        p      += n;
        len    -= n;
    }
}

void pop_blake2s_final(pop_blake2s_t *ctx, uint8_t out[POP_BLAKE2S_LEN]) {
    ctx->t += ctx->c;

    while(ctx->c < 64)
        ctx->buf[ctx->c++] = 0;

    compress(ctx, 1);

    for(int i = 0; i < POP_BLAKE2S_LEN; i++)
        out[i] = (uint8_t)(ctx->h[i >> 2] >> (8 * (i & 3)));
}

void pop_blake2s(const void *in, size_t len, uint8_t out[POP_BLAKE2S_LEN]) {
    pop_blake2s_t ctx;

    pop_blake2s_init(&ctx);
    pop_blake2s_update(&ctx, in, len);
    pop_blake2s_final(&ctx, out);
}

int pop_ct_eq(const void *a, const void *b, size_t len) {
    const uint8_t *x = a, *y = b;
    uint8_t diff = 0;

    for(size_t i = 0; i < len; i++)
        diff |= (uint8_t)(x[i] ^ y[i]);

    return diff == 0;
}
