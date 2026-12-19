/* pop_blake2s.h - BLAKE2s-256 (RFC 7693).
 *
 * BLAKE2s uses 32-bit words, which suits the SH-4; Monocypher only ships the
 * 64-bit BLAKE2b. Full digests verify payloads; the first 128 bits are asset ids.
 */

#ifndef POP_BLAKE2S_H
#define POP_BLAKE2S_H

#include <stddef.h>
#include <stdint.h>

#define POP_BLAKE2S_LEN   32   /* full digest, bytes */
#define POP_ASSET_ID_LEN  16   /* truncated asset identifier, bytes */

typedef struct {
    uint8_t  buf[64];
    uint32_t h[8];
    uint64_t t;        /* bytes absorbed into compressed blocks */
    size_t   c;        /* bytes currently in buf */
} pop_blake2s_t;

void pop_blake2s_init(pop_blake2s_t *ctx);
void pop_blake2s_update(pop_blake2s_t *ctx, const void *in, size_t len);
void pop_blake2s_final(pop_blake2s_t *ctx, uint8_t out[POP_BLAKE2S_LEN]);

void pop_blake2s(const void *in, size_t len, uint8_t out[POP_BLAKE2S_LEN]);

/* Constant-time compare for digest verification. Returns 1 if equal. */
int pop_ct_eq(const void *a, const void *b, size_t len);

#endif /* POP_BLAKE2S_H */
