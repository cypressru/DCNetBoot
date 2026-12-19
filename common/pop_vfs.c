/* pop_vfs.c - see pop_vfs.h and docs/verified-ranges.md. */

#include "pop_vfs.h"
#include "pop_pack.h"
#include "pop_transport.h"
#include "pop_wire.h"

#include <kos/fs.h>
#include <kos/mutex.h>
#include <kos/nmmgr.h>

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#define VFS_PATH_MAX    72
#define VFS_OPEN_MAX    8
#define VFS_CHUNK_SIZE  (256u * 1024u)
#define VFS_ENTRY_MAX   1024

/* Three 256 KiB slots. With a streaming reader (music) pinning one, two slots
 * left everything else with a single slot and every chunk boundary missed. */
#define VFS_CACHE_SLOTS 3

typedef struct {
    char            path[VFS_PATH_MAX];
    pop_asset_id_t  id;
    uint32_t        bytes;
    pop_asset_id_t *chunks;
    uint32_t        chunk_count;
} vfs_entry_t;

typedef struct {
    const vfs_entry_t *entry;
    size_t size;
    size_t pos;
    bool   used;
} vfs_file_t;

static vfs_entry_t    *g_entries;
static uint32_t        g_count;
static pop_asset_id_t *g_chunk_ids;
static vfs_file_t      g_files[VFS_OPEN_MAX];
static uint32_t        g_opens;
static bool            g_mounted;

static uint8_t *g_chunk_cache;
static struct {
    pop_asset_id_t file;
    uint32_t chunk;
    uint32_t len;
    uint32_t age;
    bool     valid;
} g_cache[VFS_CACHE_SLOTS];
static uint32_t g_cache_age;

/* More than one thread reads (e.g. audio streaming alongside texture loads).
 * The lock covers slot choice, fetch, verification and copy-out. */
static mutex_t g_cache_lock = MUTEX_INITIALIZER;

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

/* Relative, no empty, "." or ".." components, no NUL, backslash or space. */
static bool canonical_path(const uint8_t *p, size_t n) {
    if(!n || p[0] == '/' || p[n - 1] == '/')
        return false;

    size_t component = 0;

    for(size_t i = 0; i <= n; i++) {
        if(i == n || p[i] == '/') {
            size_t m = i - component;

            if(!m || (m == 1 && p[component] == '.')
               || (m == 2 && p[component] == '.' && p[component + 1] == '.'))
                return false;

            component = i + 1;
        }
        else if(p[i] == 0 || p[i] == '\\' || p[i] == ' ') {
            return false;
        }
    }

    return true;
}

static const vfs_entry_t *lookup(const char *fn) {
    while(*fn == '/')
        fn++;

    for(uint32_t i = 0; i < g_count; i++) {
        if(strcmp(g_entries[i].path, fn) == 0)
            return &g_entries[i];
    }

    return NULL;
}

/* --- chunk cache ---------------------------------------------------------- */

static bool slot_in_use(unsigned slot) {
    for(int f = 0; f < VFS_OPEN_MAX; f++) {
        if(g_files[f].used && g_files[f].entry
           && pop_asset_id_eq(g_files[f].entry->id, g_cache[slot].file))
            return true;
    }

    return false;
}

/* Least recently used, preferring slots no open handle is reading so that a
 * streaming reader keeps its working chunk. */
static unsigned choose_victim(void) {
    unsigned victim = VFS_CACHE_SLOTS;

    for(unsigned pass = 0; pass < 2 && victim == VFS_CACHE_SLOTS; pass++) {
        for(unsigned i = 0; i < VFS_CACHE_SLOTS; i++) {
            if(!g_cache[i].valid)
                return i;

            if(pass == 0 && slot_in_use(i))
                continue;

            if(victim == VFS_CACHE_SLOTS || g_cache[i].age < g_cache[victim].age)
                victim = i;
        }
    }

    return victim == VFS_CACHE_SLOTS ? 0 : victim;
}

/* Caller holds g_cache_lock. Returns a cache slot holding the verified chunk,
 * or NULL. Bytes from the network are not visible to readers until the whole
 * chunk matches the hash in the (already verified) index. */
static const uint8_t *get_chunk_locked(const vfs_entry_t *e, uint32_t chunk,
                                       uint32_t *out_len) {
    for(unsigned i = 0; i < VFS_CACHE_SLOTS; i++) {
        if(g_cache[i].valid && g_cache[i].chunk == chunk
           && pop_asset_id_eq(g_cache[i].file, e->id)) {
            g_cache[i].age = ++g_cache_age;
            *out_len = g_cache[i].len;
            return g_chunk_cache + i * VFS_CHUNK_SIZE;
        }
    }

    if(chunk >= e->chunk_count)
        return NULL;

    unsigned victim = choose_victim();

    /* Refetching the chunk just evicted is the signature of two readers
     * thrashing the cache. */
    static pop_asset_id_t last_evicted_file;
    static uint32_t last_evicted_chunk = 0xFFFFFFFFu;
    static uint32_t thrash_count;

    if(chunk == last_evicted_chunk && pop_asset_id_eq(e->id, last_evicted_file)) {
        if(++thrash_count % 8 == 1)
            pop_wire_log("vfs: thrash -- refetching %s:%lu (%lu times)",
                         e->path, (unsigned long)chunk,
                         (unsigned long)thrash_count);
    }

    last_evicted_file = g_cache[victim].file;
    last_evicted_chunk = g_cache[victim].valid ? g_cache[victim].chunk : 0xFFFFFFFFu;

    uint32_t off = chunk * VFS_CHUNK_SIZE;
    uint32_t len = e->bytes - off;
    if(len > VFS_CHUNK_SIZE)
        len = VFS_CHUNK_SIZE;

    uint8_t *dst = g_chunk_cache + victim * VFS_CHUNK_SIZE;
    g_cache[victim].valid = false;

    bool verified = false;

    for(unsigned attempt = 0; attempt < 3 && !verified; attempt++) {
        int got = pop_transport_get_range(e->id, e->bytes, off, dst, len);

        if(got != (int)len) {
            pop_wire_log("vfs: chunk %lu attempt %u: transport returned %d, "
                         "wanted %lu", (unsigned long)chunk, attempt + 1, got,
                         (unsigned long)len);
            continue;
        }

        verified = pop_asset_id_eq(pop_chunk_id_of(e->id, e->bytes, chunk, dst, len),
                                   e->chunks[chunk]);

        if(!verified)
            pop_wire_log("vfs: chunk %lu attempt %u: hash mismatch",
                         (unsigned long)chunk, attempt + 1);
    }

    if(!verified) {
        pop_wire_log("vfs: chunk %lu of %lu failed after 3 attempts",
                     (unsigned long)chunk, (unsigned long)e->chunk_count);
        return NULL;
    }

    g_cache[victim].file = e->id;
    g_cache[victim].chunk = chunk;
    g_cache[victim].len = len;
    g_cache[victim].age = ++g_cache_age;
    g_cache[victim].valid = true;
    *out_len = len;
    return dst;
}

/* Copy out under the lock; a pointer into the cache would only be valid until
 * another reader evicts the slot. */
static int chunk_copy(const vfs_entry_t *e, uint32_t chunk, uint32_t within,
                      uint8_t *out, uint32_t want) {
    mutex_lock(&g_cache_lock);

    uint32_t chunk_len = 0;
    const uint8_t *src = get_chunk_locked(e, chunk, &chunk_len);

    if(!src || within >= chunk_len) {
        mutex_unlock(&g_cache_lock);
        return -1;
    }

    uint32_t take = chunk_len - within;

    if(take > want)
        take = want;

    memcpy(out, src + within, take);
    mutex_unlock(&g_cache_lock);
    return (int)take;
}

/* --- vfs handler ---------------------------------------------------------- */

static void *pv_open(vfs_handler_t *vfs, const char *fn, int mode) {
    (void)vfs;

    /* Read-only and non-enumerable: the store is addressed by content hash. */
    if((mode & O_MODE_MASK) != O_RDONLY || (mode & O_DIR))
        return NULL;

    const vfs_entry_t *e = lookup(fn);

    if(!e) {
        pop_wire_log("vfs: miss %s", fn);
        return NULL;
    }

    mutex_lock(&g_cache_lock);

    int slot = -1;

    for(int i = 0; i < VFS_OPEN_MAX; i++) {
        if(!g_files[i].used) {
            slot = i;
            break;
        }
    }

    if(slot >= 0) {
        g_files[slot].entry = e;
        g_files[slot].size = e->bytes;
        g_files[slot].pos = 0;
        g_files[slot].used = true;
        g_opens++;
    }

    mutex_unlock(&g_cache_lock);

    if(slot < 0) {
        pop_wire_log("vfs: %s refused, all %d handles busy", fn, VFS_OPEN_MAX);
        return NULL;
    }

    /* KOS treats a 0 handle as failure, so bias by 1. */
    return (void *)(uintptr_t)(slot + 1);
}

static vfs_file_t *handle(void *hnd) {
    uintptr_t slot = (uintptr_t)hnd;

    if(slot == 0 || slot > VFS_OPEN_MAX)
        return NULL;

    vfs_file_t *f = &g_files[slot - 1];
    return f->used ? f : NULL;
}

static int pv_close(void *hnd) {
    vfs_file_t *f = handle(hnd);

    if(!f)
        return -1;

    mutex_lock(&g_cache_lock);
    f->used = false;
    mutex_unlock(&g_cache_lock);
    return 0;
}

static ssize_t pv_read(void *hnd, void *buffer, size_t cnt) {
    vfs_file_t *f = handle(hnd);

    if(!f)
        return -1;

    size_t left = f->size - f->pos;

    if(cnt > left)
        cnt = left;

    size_t done = 0;

    while(done < cnt) {
        uint32_t chunk = (uint32_t)(f->pos / VFS_CHUNK_SIZE);
        uint32_t within = (uint32_t)(f->pos % VFS_CHUNK_SIZE);
        int take = chunk_copy(f->entry, chunk, within,
                              (uint8_t *)buffer + done, (uint32_t)(cnt - done));

        if(take <= 0) {
            /* Loud, because many engine loaders ignore fs_read's return. */
            pop_wire_log("vfs: short read -- %lu of %lu bytes",
                         (unsigned long)done, (unsigned long)cnt);
            errno = EIO;
            return done ? (ssize_t)done : -1;
        }

        done += (size_t)take;
        f->pos += (size_t)take;
    }

    return (ssize_t)done;
}

static off_t pv_seek(void *hnd, off_t offset, int whence) {
    vfs_file_t *f = handle(hnd);

    if(!f)
        return -1;

    off_t base;

    switch(whence) {
        case SEEK_SET: base = 0;               break;
        case SEEK_CUR: base = (off_t)f->pos;   break;
        case SEEK_END: base = (off_t)f->size;  break;
        default:       return -1;
    }

    off_t want = base + offset;

    if(want < 0 || want > (off_t)f->size)
        return -1;

    f->pos = (size_t)want;
    return want;
}

static off_t pv_tell(void *hnd) {
    vfs_file_t *f = handle(hnd);
    return f ? (off_t)f->pos : -1;
}

static size_t pv_total(void *hnd) {
    vfs_file_t *f = handle(hnd);
    return f ? f->size : 0;
}

/* Designated initialisers: vfs_handler_t is long and KOS has added members
 * before. Everything not listed stays NULL. */
static vfs_handler_t g_vh = {
    .nmmgr = {
        .pathname = { 0 },      /* set by pop_vfs_mount */
        .pid      = 0,
        .version  = 0x00010000,
        .flags    = 0,          /* static, so not NMMGR_FLAGS_NEEDSFREE */
        .type     = NMMGR_TYPE_VFS,
        .list_ent = NMMGR_LIST_INIT
    },

    .cache    = 0,
    .privdata = NULL,

    .open  = pv_open,
    .close = pv_close,
    .read  = pv_read,
    .seek  = pv_seek,
    .tell  = pv_tell,
    .total = pv_total,
};

/* --- mount ---------------------------------------------------------------- */

static void free_index(void) {
    free(g_entries);
    free(g_chunk_ids);
    free(g_chunk_cache);
    g_entries = NULL;
    g_chunk_ids = NULL;
    g_chunk_cache = NULL;
    g_count = 0;
}

/* Parse a CIN2 index. Its authenticity is the caller's check (content id);
 * these checks keep a malformed index from causing out-of-bounds reads or
 * absurd allocations. */
static int parse_cin2(const uint8_t *b, size_t len) {
    if(len < 32 || memcmp(b, "CIN2", 4) != 0
       || rd16(b + 4) != 2 || rd16(b + 6) != 32
       || rd32(b + 8) != VFS_CHUNK_SIZE || rd32(b + 28) != len)
        return -1;

    uint32_t count = rd32(b + 12), records = rd32(b + 16);
    uint32_t hashes = rd32(b + 20), strings = rd32(b + 24);

    if(!count || count > VFS_ENTRY_MAX || records != 32
       || hashes < records || strings < hashes || strings > len
       || (uint64_t)records + (uint64_t)count * 40 > hashes)
        return -1;

    uint32_t hash_count = (strings - hashes) / 16;

    if(hashes + hash_count * 16 != strings)
        return -1;

    g_entries = calloc(count, sizeof *g_entries);
    g_chunk_ids = calloc(hash_count ? hash_count : 1, sizeof *g_chunk_ids);

    if(!g_entries || !g_chunk_ids)
        return -1;

    memcpy(g_chunk_ids, b + hashes, (size_t)hash_count * 16);

    for(uint32_t i = 0; i < count; i++) {
        const uint8_t *r = b + records + i * 40;
        uint32_t path_off = rd32(r);
        uint16_t path_len = rd16(r + 4), flags = rd16(r + 6);
        uint64_t size = rd64(r + 8);
        uint32_t first = rd32(r + 32), chunks = rd32(r + 36);
        uint64_t expected = (size + VFS_CHUNK_SIZE - 1) / VFS_CHUNK_SIZE;

        if(flags || !path_len || path_len >= VFS_PATH_MAX || size > UINT32_MAX
           || chunks != expected || first > hash_count || chunks > hash_count - first
           || path_off > len - strings || path_len > len - strings - path_off)
            return -1;

        const uint8_t *path = b + strings + path_off;

        if(!canonical_path(path, path_len))
            return -1;

        memcpy(g_entries[i].path, path, path_len);
        g_entries[i].path[path_len] = '\0';
        memcpy(g_entries[i].id.b, r + 16, 16);
        g_entries[i].bytes = (uint32_t)size;
        g_entries[i].chunks = g_chunk_ids + first;
        g_entries[i].chunk_count = chunks;

        for(uint32_t k = 0; k < i; k++) {
            if(strcmp(g_entries[k].path, g_entries[i].path) == 0)
                return -1;
        }
    }

    g_count = count;
    return (int)count;
}

int pop_vfs_mount(const char *mountpoint, const void *index, size_t len) {
    if(g_mounted)
        pop_vfs_unmount();

    if(parse_cin2(index, len) < 0) {
        pop_wire_log("vfs: invalid CIN2 index");
        goto fail;
    }

    g_chunk_cache = memalign(32, VFS_CACHE_SLOTS * VFS_CHUNK_SIZE);

    if(!g_chunk_cache)
        goto fail;

    memset(g_cache, 0, sizeof g_cache);

    strncpy(g_vh.nmmgr.pathname, mountpoint, NAME_MAX - 1);
    g_vh.nmmgr.pathname[NAME_MAX - 1] = '\0';

    if(nmmgr_handler_add(&g_vh.nmmgr) < 0) {
        pop_wire_log("vfs: could not register %s", mountpoint);
        goto fail;
    }

    memset(g_files, 0, sizeof g_files);
    g_opens = 0;
    g_mounted = true;

    pop_wire_log("vfs: %s serving %lu files", mountpoint, (unsigned long)g_count);
    return (int)g_count;

fail:
    free_index();
    return -1;
}

void pop_vfs_unmount(void) {
    if(!g_mounted)
        return;

    nmmgr_handler_remove(&g_vh.nmmgr);
    free_index();
    g_mounted = false;
}

uint32_t pop_vfs_opens(void) {
    return g_opens;
}
