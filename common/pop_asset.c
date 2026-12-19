/* pop_asset.c - content-addressed asset store. Threading and memory contracts
 * are in the header. */

#include "pop_asset.h"
#include "pop_http.h"
#include "pop_wire.h"

#include <kos/thread.h>
#include <kos/mutex.h>
#include <kos/sem.h>
#include <arch/timer.h>

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define DEFAULT_ARENA   (6 * 1024 * 1024)
#define DEFAULT_ENTRIES 512
#define QUEUE_CAP       256

typedef enum {
    ST_EMPTY = 0,
    ST_QUEUED,
    ST_LOADING,
    ST_READY,
    ST_FAILED,
} state_t;

typedef struct {
    pop_asset_id_t  id;
    void              *data;
    uint32_t           len;
    uint32_t           generation;
    state_t            state;
    pop_asset_src_t src;
    uint32_t           load_ms;
} entry_t;

static struct {
    bool                  up;
    pop_asset_config_t cfg;

    /* Bump arena: areas are loaded and discarded wholesale, so no per-asset
     * free and no fragmentation. */
    uint8_t  *arena_raw;   /* what malloc returned, for free()             */
    uint8_t  *arena;       /* 32-byte aligned view used for allocations     */
    size_t    arena_cap;
    size_t    arena_used;
    uint32_t  generation;

    entry_t  *entries;
    uint32_t  entry_cap;

    pop_pack_t pack;
    bool          pack_open;

    pop_asset_id_t queue[QUEUE_CAP];
    uint32_t          q_head, q_tail;

    mutex_t   lock;
    semaphore_t work;
    kthread_t *thread;
    volatile bool stop;

    uint32_t stat_bytes_done, stat_bytes_total;
    uint32_t stat_done, stat_total, stat_failed;
} S;

const char *pop_asset_src_name(pop_asset_src_t s) {
    switch(s) {
        case POP_SRC_RAM:  return "ram";
        case POP_SRC_DISC: return "disc";
        case POP_SRC_NET:  return "net";
        default:              return "-";
    }
}

/* --- table ---------------------------------------------------------------- */

static uint32_t id_hash(pop_asset_id_t id) {
    /* The id is already a hash; its first word is a fine bucket index. */
    return ((uint32_t)id.b[0]) | ((uint32_t)id.b[1] << 8)
         | ((uint32_t)id.b[2] << 16) | ((uint32_t)id.b[3] << 24);
}

/* Caller holds the lock. Returns an existing entry for `id`, or a free slot,
 * or NULL when the table is full. */
static entry_t *lookup(pop_asset_id_t id, bool claim) {
    uint32_t mask = S.entry_cap - 1;
    uint32_t i = id_hash(id) & mask;

    for(uint32_t n = 0; n < S.entry_cap; n++, i = (i + 1) & mask) {
        entry_t *e = &S.entries[i];

        if(e->state == ST_EMPTY) {
            if(!claim)
                return NULL;

            memset(e, 0, sizeof *e);
            e->id = id;
            return e;
        }

        if(pop_asset_id_eq(e->id, id))
            return e;
    }

    return NULL;
}

/* --- backends ------------------------------------------------------------- */

/* Disc, then network. Returns bytes written, or -1. */
static int fetch_blob(pop_asset_id_t id, void *buf, size_t cap,
                      pop_asset_src_t *src) {
    if(S.pack_open) {
        const pop_pack_entry_t *e = pop_pack_find(&S.pack, id);

        if(e) {
            int n = pop_pack_read(&S.pack, e, id, buf, cap);

            if(n >= 0) {
                *src = POP_SRC_DISC;
                return n;
            }

            /* Scratch or bad burn: fall through to the network. */
            pop_wire_log("asset: disc copy failed verification, trying net");
        }
    }

    if(S.cfg.server_ip) {
        char path[64];
        char hex[33];

        pop_asset_id_format(id, hex);
        snprintf(path, sizeof path, "/asset/%s", hex);

        http_server_t srv = { .ip = S.cfg.server_ip, .port = S.cfg.server_port };
        int n = http_get_to(&srv, path, buf, cap);

        if(n >= 0) {
            /* The id is the checksum; verify network data too. */
            if(!pop_asset_id_eq(pop_asset_id_of(buf, (size_t)n), id)) {
                pop_wire_log("asset: network copy failed verification");
                return -1;
            }

            *src = POP_SRC_NET;
            return n;
        }
    }

    return -1;
}

/* --- fetch thread --------------------------------------------------------- */

static void *fetch_thread(void *arg) {
    (void)arg;

    while(!S.stop) {
        sem_wait(&S.work);

        if(S.stop)
            break;

        mutex_lock(&S.lock);

        if(S.q_head == S.q_tail) {
            mutex_unlock(&S.lock);
            continue;
        }

        pop_asset_id_t id = S.queue[S.q_head];
        S.q_head = (S.q_head + 1) % QUEUE_CAP;

        entry_t *e = lookup(id, false);

        if(e)
            e->state = ST_LOADING;

        /* Fetch straight into the arena's free tail, so asset size is bounded
         * only by free arena. Safe without reserving: this is the only thread
         * that writes the arena or moves the bump pointer, one fetch at a time.
         * A reset mid-transfer is caught by the generation check below. */
        size_t   off = (S.arena_used + 31) & ~(size_t)31;
        uint8_t *dst = (off < S.arena_cap) ? S.arena + off : NULL;
        size_t   cap = (off < S.arena_cap) ? S.arena_cap - off : 0;

        uint32_t gen = S.generation;
        mutex_unlock(&S.lock);

        uint64_t t0 = timer_ms_gettime64();
        pop_asset_src_t src = POP_SRC_NONE;
        int n = dst ? fetch_blob(id, dst, cap, &src) : -1;
        uint32_t ms = (uint32_t)(timer_ms_gettime64() - t0);

        mutex_lock(&S.lock);

        /* Arena was reset while in flight; drop the stale result. */
        if(gen != S.generation) {
            mutex_unlock(&S.lock);
            continue;
        }

        e = lookup(id, true);

        if(!e) {
            mutex_unlock(&S.lock);
            continue;
        }

        if(n < 0) {
            e->state = ST_FAILED;
            S.stat_failed++;
            S.stat_done++;
        }
        else {
            /* Written in place; commit the space. */
            S.arena_used = off + (((size_t)n + 31) & ~(size_t)31);

            e->data = dst;
            e->len = (uint32_t)n;
            e->generation = S.generation;
            e->state = ST_READY;
            e->src = src;
            e->load_ms = ms;
            S.stat_bytes_done += (uint32_t)n;
            S.stat_done++;
        }

        mutex_unlock(&S.lock);
    }

    return NULL;
}

/* --- public --------------------------------------------------------------- */

int pop_asset_init(const pop_asset_config_t *cfg) {
    if(S.up)
        return 0;

    memset(&S, 0, sizeof S);
    S.cfg = *cfg;
    S.arena_cap = cfg->arena_bytes ? cfg->arena_bytes : DEFAULT_ARENA;

    uint32_t cap = cfg->max_entries ? cfg->max_entries : DEFAULT_ENTRIES;
    uint32_t p2 = 1;

    while(p2 < cap)      /* power of two, so the probe mask is a bitwise and */
        p2 <<= 1;

    S.entry_cap = p2;

    /* Align the arena base to 32, not just allocation sizes. malloc only
     * guarantees 8, and pvr_txr_load silently uploads garbage from a
     * misaligned source. */
    S.arena_raw = malloc(S.arena_cap + 32);
    S.entries = calloc(S.entry_cap, sizeof *S.entries);

    if(!S.arena_raw || !S.entries) {
        free(S.arena_raw);
        free(S.entries);
        return -1;
    }

    S.arena = (uint8_t *)(((uintptr_t)S.arena_raw + 31) & ~(uintptr_t)31);

    S.generation = 1;

    if(cfg->pack_path && pop_pack_open(&S.pack, cfg->pack_path) == 0) {
        S.pack_open = true;
        pop_wire_log("asset: pack %s open, %u entries",
                        cfg->pack_path, (unsigned)S.pack.count);
    }
    else if(cfg->pack_path) {
        pop_wire_log("asset: no pack at %s; disc backend disabled",
                        cfg->pack_path);
    }

    mutex_init(&S.lock, MUTEX_TYPE_NORMAL);
    sem_init(&S.work, 0);
    S.stop = false;
    S.thread = thd_create(0, fetch_thread, NULL);
    S.up = true;
    return 0;
}

void pop_asset_shutdown(void) {
    if(!S.up)
        return;

    S.stop = true;
    sem_signal(&S.work);

    if(S.thread)
        thd_join(S.thread, NULL);

    if(S.pack_open)
        pop_pack_close(&S.pack);

    mutex_destroy(&S.lock);
    sem_destroy(&S.work);
    free(S.arena_raw);
    free(S.entries);
    memset(&S, 0, sizeof S);
}

void pop_asset_prefetch(pop_asset_id_t id) {
    if(!S.up)
        return;

    mutex_lock(&S.lock);

    entry_t *e = lookup(id, true);

    /* Coalesce: anything queued, in flight or resident gets no second
     * request. Duplicate prefetches from several threads are normal. */
    if(!e || e->state != ST_EMPTY) {
        mutex_unlock(&S.lock);
        return;
    }

    uint32_t next = (S.q_tail + 1) % QUEUE_CAP;

    if(next == S.q_head) {
        /* Mark it failed rather than leaving it EMPTY, so a loading loop
         * waiting on pop_asset_ready_all() still finishes. */
        e->state = ST_FAILED;
        S.stat_total++;
        S.stat_done++;
        S.stat_failed++;
        mutex_unlock(&S.lock);
        pop_wire_log("asset: prefetch queue full, dropping request");
        return;
    }

    e->state = ST_QUEUED;
    S.queue[S.q_tail] = id;
    S.q_tail = next;
    S.stat_total++;

    mutex_unlock(&S.lock);
    sem_signal(&S.work);
}

void pop_asset_expect_bytes(uint32_t bytes) {
    mutex_lock(&S.lock);
    S.stat_bytes_total = bytes;
    mutex_unlock(&S.lock);
}

void pop_asset_prefetch_many(const pop_asset_id_t *ids, size_t n) {
    for(size_t i = 0; i < n; i++)
        pop_asset_prefetch(ids[i]);
}

const void *pop_asset_get(pop_asset_id_t id, size_t *len) {
    if(!S.up)
        return NULL;

    mutex_lock(&S.lock);

    entry_t *e = lookup(id, false);
    const void *p = NULL;

    if(e && e->state == ST_READY && e->generation == S.generation) {
        p = e->data;

        if(len)
            *len = e->len;
    }

    mutex_unlock(&S.lock);
    return p;
}

const void *pop_asset_get_wait(pop_asset_id_t id, size_t *len,
                               uint32_t timeout_ms) {
    const void *p = pop_asset_get(id, len);

    if(p)
        return p;

    pop_asset_prefetch(id);

    /* Sleep, don't spin: a busy loop starves the fetch thread. */
    for(uint32_t waited = 0; waited < timeout_ms; waited += 2) {
        if(pop_asset_ready_all(&id, 1))
            break;

        thd_sleep(2);
    }

    /* ready_all() treats failure as settled, so NULL here means unavailable. */
    return pop_asset_get(id, len);
}

bool pop_asset_ready_all(const pop_asset_id_t *ids, size_t n) {
    if(!S.up)
        return false;

    bool all = true;

    mutex_lock(&S.lock);

    for(size_t i = 0; i < n; i++) {
        entry_t *e = lookup(ids[i], false);

        /* Failed counts as settled, so a missing asset can't hang a loading
         * screen. */
        if(!e || (e->state != ST_READY && e->state != ST_FAILED)) {
            all = false;
            break;
        }
    }

    mutex_unlock(&S.lock);
    return all;
}

void pop_asset_progress(pop_asset_progress_t *out) {
    mutex_lock(&S.lock);
    out->done        = S.stat_done;
    out->total       = S.stat_total;
    out->bytes_done  = S.stat_bytes_done;
    out->bytes_total = S.stat_bytes_total;
    out->failed      = S.stat_failed;
    mutex_unlock(&S.lock);
}

pop_asset_src_t pop_asset_source(pop_asset_id_t id) {
    mutex_lock(&S.lock);
    entry_t *e = lookup(id, false);
    pop_asset_src_t s = e ? e->src : POP_SRC_NONE;
    mutex_unlock(&S.lock);
    return s;
}

uint32_t pop_asset_load_ms(pop_asset_id_t id) {
    mutex_lock(&S.lock);
    entry_t *e = lookup(id, false);
    uint32_t ms = e ? e->load_ms : 0;
    mutex_unlock(&S.lock);
    return ms;
}

void pop_asset_arena_reset(void) {
    mutex_lock(&S.lock);

    /* Bumping the generation invalidates all outstanding pointers and entries. */
    S.generation++;
    S.arena_used = 0;
    memset(S.entries, 0, S.entry_cap * sizeof *S.entries);

    /* Queued ids belong to the old generation; drop them. */
    S.q_head = S.q_tail;

    S.stat_done = S.stat_total = 0;
    S.stat_bytes_done = S.stat_bytes_total = 0;
    S.stat_failed = 0;

    mutex_unlock(&S.lock);
}

uint32_t pop_asset_generation(void) {
    return S.generation;
}

void pop_asset_arena_usage(size_t *used, size_t *capacity) {
    mutex_lock(&S.lock);

    if(used)
        *used = S.arena_used;

    if(capacity)
        *capacity = S.arena_cap;

    mutex_unlock(&S.lock);
}
