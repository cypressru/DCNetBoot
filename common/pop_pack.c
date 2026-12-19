/* pop_pack.c - reader for the on-disc content-addressed pack. */

#include "pop_pack.h"

#include <stdlib.h>
#include <string.h>

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

pop_asset_id_t pop_asset_id_of(const void *data, size_t len) {
    uint8_t full[POP_BLAKE2S_LEN];
    pop_asset_id_t id;

    pop_blake2s(data, len, full);
    memcpy(id.b, full, POP_ASSET_ID_LEN);
    return id;
}

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

pop_asset_id_t pop_chunk_id_of(pop_asset_id_t whole_id, uint64_t file_size,
                               uint32_t chunk_index, const void *data,
                               uint32_t len) {
    static const uint8_t domain[] = "POPL-CHUNK-v1\0";
    uint8_t framed[16], full[POP_BLAKE2S_LEN];
    pop_asset_id_t out;
    pop_blake2s_t h;

    for(unsigned i = 0; i < 8; i++) framed[i] = (uint8_t)(file_size >> (i * 8));
    wr32le(framed + 8, chunk_index);
    wr32le(framed + 12, len);
    pop_blake2s_init(&h);
    pop_blake2s_update(&h, domain, sizeof domain - 1);
    pop_blake2s_update(&h, whole_id.b, sizeof whole_id.b);
    pop_blake2s_update(&h, framed, sizeof framed);
    pop_blake2s_update(&h, data, len);
    pop_blake2s_final(&h, full);
    memcpy(out.b, full, sizeof out.b);
    return out;
}

int pop_asset_id_parse(const char *hex, pop_asset_id_t *out) {
    for(int i = 0; i < POP_ASSET_ID_LEN; i++) {
        int v = 0;

        for(int k = 0; k < 2; k++) {
            char c = hex[i * 2 + k];
            int d;

            if(c >= '0' && c <= '9')      d = c - '0';
            else if(c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if(c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return -1;

            v = (v << 4) | d;
        }

        out->b[i] = (uint8_t)v;
    }

    return 0;
}

void pop_asset_id_format(pop_asset_id_t id, char out[33]) {
    static const char *H = "0123456789abcdef";

    for(int i = 0; i < POP_ASSET_ID_LEN; i++) {
        out[i * 2]     = H[id.b[i] >> 4];
        out[i * 2 + 1] = H[id.b[i] & 0xF];
    }

    out[32] = '\0';
}

int pop_pack_open(pop_pack_t *pk, const char *path) {
    memset(pk, 0, sizeof *pk);

    pk->fp = fopen(path, "rb");

    if(!pk->fp)
        return -1;

    uint8_t hdr[32];

    if(fread(hdr, 1, sizeof hdr, pk->fp) != sizeof hdr)
        goto fail;

    if(memcmp(hdr, POP_PACK_MAGIC, 4) != 0)
        goto fail;

    if(rd32le(hdr + 4) != POP_PACK_VERSION)
        goto fail;

    uint32_t count        = rd32le(hdr + 8);
    uint32_t index_offset = rd32le(hdr + 12);

    pk->data_offset = rd32le(hdr + 16);

    /* Untrusted count; cap it so a corrupt header can't force a huge
     * allocation. Far above any real pack. */
    if(count > 200000)
        goto fail;

    pk->count = count;

    if(count) {
        pk->index = calloc(count, sizeof *pk->index);

        if(!pk->index)
            goto fail;

        if(fseek(pk->fp, (long)index_offset, SEEK_SET) != 0)
            goto fail;

        for(uint32_t i = 0; i < count; i++) {
            uint8_t raw[16];

            if(fread(raw, 1, sizeof raw, pk->fp) != sizeof raw)
                goto fail;

            memcpy(pk->index[i].prefix, raw, 8);
            pk->index[i].offset = rd32le(raw + 8);
            pk->index[i].length = rd32le(raw + 12);
        }
    }

    return 0;

fail:
    pop_pack_close(pk);
    return -1;
}

void pop_pack_close(pop_pack_t *pk) {
    if(pk->fp)
        fclose(pk->fp);

    free(pk->index);
    memset(pk, 0, sizeof *pk);
}

const pop_pack_entry_t *pop_pack_find(const pop_pack_t *pk,
                                            pop_asset_id_t id) {
    if(!pk->count)
        return NULL;

    uint32_t lo = 0, hi = pk->count;

    while(lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        int c = memcmp(id.b, pk->index[mid].prefix, 8);

        if(c == 0)
            return &pk->index[mid];

        if(c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }

    return NULL;
}

/* Deliberately misaligned bounce buffer for disc reads.
 *
 * KOS 2.3's iso9660 fs_read uses a GD-ROM DMA streaming path for 32-byte
 * aligned destinations of >= 32 bytes, and that path returns bad data on a
 * file's partial-sector tail. A 1-byte offset forces the sector path.
 * If this regresses: intermittent "disc copy failed verification", masked by
 * the network fallback.
 */
#define PACK_BOUNCE 32768

/* Allocated on first disc read rather than in BSS, so network-only titles
 * don't pay 32 KB for it. */
static uint8_t *pack_bounce_store;

int pop_pack_read(const pop_pack_t *pk, const pop_pack_entry_t *e,
                     pop_asset_id_t id, void *buf, size_t buf_len) {
    if(!pk->fp || !e || e->length > buf_len)
        return -1;

    if(fseek(pk->fp, (long)(pk->data_offset + e->offset), SEEK_SET) != 0)
        return -1;

    if(!pack_bounce_store) {
        pack_bounce_store = malloc(PACK_BOUNCE + 32);

        if(!pack_bounce_store)
            return -1;
    }

    uint8_t *bounce = pack_bounce_store + 1;   /* never 32-byte aligned */
    uint8_t *out = buf;
    uint32_t left = e->length;

    while(left) {
        size_t chunk = left > PACK_BOUNCE ? PACK_BOUNCE : left;

        if(fread(bounce, 1, chunk, pk->fp) != chunk)
            return -1;

        memcpy(out, bounce, chunk);
        out  += chunk;
        left -= (uint32_t)chunk;
    }

    /* Checks the rest of the id and catches scratched or badly burned discs;
     * the caller falls back to the network on failure. */
    if(!pop_asset_id_eq(pop_asset_id_of(buf, e->length), id))
        return -1;

    return (int)e->length;
}
