/* pop_pack.h - on-disc content-addressed pack format and reader.
 *
 * Ships on read-only media, so the format can't be revised later.
 *
 *   [header  32 bytes]
 *   [index   count * 16 bytes, sorted by prefix]
 *   [data    concatenated blobs]
 *
 * The index stays resident (10,000 assets = 160 KB); GD-ROM seeks are ~100 ms.
 * Entries store only an 8-byte id prefix: callers hold the full id and every
 * read is verified against it, so a prefix collision can't return wrong data.
 * Integers are little-endian and read byte-wise.
 */

#ifndef POP_PACK_H
#define POP_PACK_H

#include "pop_blake2s.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define POP_PACK_MAGIC   "DCPK"
#define POP_PACK_VERSION 1

/* An asset's identity: BLAKE2s-256 truncated to 128 bits. */
typedef struct {
    uint8_t b[POP_ASSET_ID_LEN];
} pop_asset_id_t;

typedef struct {
    uint8_t  prefix[8];
    uint32_t offset;      /* from the pack's data_offset */
    uint32_t length;
} pop_pack_entry_t;

typedef struct {
    FILE                *fp;
    pop_pack_entry_t *index;      /* resident, sorted by prefix */
    uint32_t             count;
    uint32_t             data_offset;
} pop_pack_t;

/* Open a pack and load its index. Returns 0 on success. */
int pop_pack_open(pop_pack_t *pk, const char *path);

void pop_pack_close(pop_pack_t *pk);

/* Locate an asset. Returns the entry, or NULL if this pack does not have it.
 * A hit is provisional: the blob still has to hash to `id`. */
const pop_pack_entry_t *pop_pack_find(const pop_pack_t *pk,
                                            pop_asset_id_t id);

/* Read an entry's bytes into buf and verify them against `id`. Returns bytes
 * read, or -1. Verification is per read rather than whole-pack at boot, which
 * would take minutes of disc reads. */
int pop_pack_read(const pop_pack_t *pk, const pop_pack_entry_t *e,
                     pop_asset_id_t id, void *buf, size_t buf_len);

/* Parse a 32-character hex id. Returns 0 on success. */
int pop_asset_id_parse(const char *hex, pop_asset_id_t *out);

/* Write a 32-character hex id plus NUL into out[33]. */
void pop_asset_id_format(pop_asset_id_t id, char out[33]);

/* Identity of a blob: the first 128 bits of its BLAKE2s-256. */
pop_asset_id_t pop_asset_id_of(const void *data, size_t len);

/* Authenticate one fixed-position range named by a verified content index. */
pop_asset_id_t pop_chunk_id_of(pop_asset_id_t whole_id, uint64_t file_size,
                               uint32_t chunk_index, const void *data,
                               uint32_t len);

static inline int pop_asset_id_eq(pop_asset_id_t a, pop_asset_id_t b) {
    return pop_ct_eq(a.b, b.b, POP_ASSET_ID_LEN);
}

#endif /* POP_PACK_H */
