/* manifest.h - the signed manifest that names the default payload.
 *
 * A pop_signed envelope (see pop_signed.h) around a body of the form:
 *
 *     pop-manifest 1
 *     min_loader_version <n>
 *     payload <64 hex BLAKE2s-256> <bytes>
 */

#ifndef POP_MANIFEST_H
#define POP_MANIFEST_H

#include "pop_blake2s.h"

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t  payload_hash[POP_BLAKE2S_LEN];
    uint32_t payload_size;
    uint32_t min_loader_version;
} pop_manifest_t;

/* Verify the signature chain, then parse the body. The body parser is never
 * reached without a key that chains to root. Returns 0 on success. */
int manifest_verify(const char *text, size_t len,
                    const uint8_t root_pubkey[32],
                    pop_manifest_t *out);

/* Reason the last verify failed. Never NULL. */
const char *manifest_error(void);

#endif /* POP_MANIFEST_H */
