/* pop_asset.h - content-addressed asset store.
 *
 * Assets are named by hash and resolve RAM -> disc -> network. Callers can't
 * tell which backend served a request; only load time differs.
 *
 * Threading: one fetch thread drains a queue. pop_asset_get() never blocks, so
 * a loading screen polls and keeps drawing:
 *
 *     pop_asset_prefetch_many(ids, n);
 *     while(!pop_asset_ready_all(ids, n)) {
 *         pop_asset_progress(&p);
 *         draw_loading_bar(p.bytes_done, p.bytes_total);
 *         present_frame();
 *     }
 *
 * Memory: asset bytes live in a bump arena. A pointer from pop_asset_get() is
 * valid only until the next pop_asset_arena_reset(). There's no MMU to trap a
 * stale pointer, so re-get after every reset.
 */

#ifndef POP_ASSET_H
#define POP_ASSET_H

#include "pop_pack.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *pack_path;    /* NULL to run with no disc backend        */
    uint32_t    server_ip;    /* host byte order; 0 disables network     */
    uint16_t    server_port;
    size_t      arena_bytes;  /* 0 for a sensible default                */
    uint32_t    max_entries;  /* 0 for a sensible default                */
} pop_asset_config_t;

typedef enum {
    POP_SRC_NONE = 0,
    POP_SRC_RAM,
    POP_SRC_DISC,
    POP_SRC_NET,
} pop_asset_src_t;

typedef struct {
    uint32_t done, total;
    uint32_t bytes_done, bytes_total;
    uint32_t failed;
} pop_asset_progress_t;

int  pop_asset_init(const pop_asset_config_t *cfg);
void pop_asset_shutdown(void);

/* Non-blocking. NULL means "not resident yet" -- prefetch it and come back. */
const void *pop_asset_get(pop_asset_id_t id, size_t *len);

/* Queue a fetch. Idempotent: repeated or concurrent requests for the same id
 * produce one in-flight fetch. */
void pop_asset_prefetch(pop_asset_id_t id);

/* Prefetch and wait. Returns NULL on timeout or failed fetch. For callers that
 * can't continue without the bytes (VFS open, boot-time index). */
const void *pop_asset_get_wait(pop_asset_id_t id, size_t *len,
                               uint32_t timeout_ms);
void pop_asset_prefetch_many(const pop_asset_id_t *ids, size_t n);

/* Set the byte total for the current batch. Sizes come from the caller's
 * manifest; the store doesn't know them. */
void pop_asset_expect_bytes(uint32_t bytes);

bool pop_asset_ready_all(const pop_asset_id_t *ids, size_t n);
void pop_asset_progress(pop_asset_progress_t *out);

/* Which backend served this id, and how long it took. Instrumentation only. */
pop_asset_src_t pop_asset_source(pop_asset_id_t id);
uint32_t           pop_asset_load_ms(pop_asset_id_t id);
const char        *pop_asset_src_name(pop_asset_src_t s);

/* Free everything and invalidate every outstanding pointer. */
void pop_asset_arena_reset(void);
uint32_t pop_asset_generation(void);
void pop_asset_arena_usage(size_t *used, size_t *capacity);

#endif /* POP_ASSET_H */
