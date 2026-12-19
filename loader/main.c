/* DCNetBoot bootloader.
 *
 * Links at POP_LOADER_BASE (-Wl,--defsym=LOAD_OFFSET, honoured by the stock KOS
 * ldscript) and keeps KOS's default arch_stack_16m, so its heap and stack sit
 * entirely above the payload region.
 *
 * Each cycle: fetch the signed manifest (or the payload the previous payload
 * selected), verify, write the image to POP_PAYLOAD_BASE through the P2 alias,
 * quiesce, call it, and pick up any selection it left in the resident block.
 */

#include "pop_abi.h"
#include "pop_quiesce.h"
#include "pop_blake2s.h"
#include "pop_rootkey.h"
#include "pop_http.h"
#include "manifest.h"
#include "pop_pack.h"
#include "pop_wire.h"
#include "pop_trap.h"

#include <arch/arch.h>
#include <arch/cache.h>
#include <arch/irq.h>
#include <arch/stack.h>
#include <arch/timer.h>
#include <kos/linker.h>
#include <kos/net.h>
#include <kos/dbgio.h>
#include <dc/asic.h>

#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Under dcload-ip, INIT_NET moves the console onto fs_dclsocket, which speaks
 * the legacy 1024-byte packet format; dcload.sh passes -l for that reason. */
KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

/* Compared against the manifest's min_loader_version. Bump only when the
 * manifest or handoff contract changes in a way old loaders cannot follow. */
#define LOADER_VERSION 1
#ifndef DCNETBOOT_SEMVER
#define DCNETBOOT_SEMVER "0.0.0-dev"
#endif

/* Overridden at boot by /cd/SERVER.TXT ("a.b.c.d[:port]"). */
#ifndef POP_SERVER_IP
#define POP_SERVER_IP   0xC0A80164u   /* 192.168.1.100 */
#endif
#ifndef POP_SERVER_PORT
#define POP_SERVER_PORT 9080
#endif
#ifndef POP_LOG_PORT
#define POP_LOG_PORT    9081
#endif

/* Development only: if the network path fails, run the payload baked into the
 * romdisk. That image is not checked against anything. Must be 0 to ship. */
#ifndef ALLOW_UNVERIFIED_FALLBACK
#define ALLOW_UNVERIFIED_FALLBACK 0
#endif

/* The first connect after a payload returns the adapter is sometimes refused;
 * a short retry recovers it. Verification failures are never retried. */
#define FETCH_ATTEMPTS 4

/* Recycle the network stack when the loader holds more than this. Recycling
 * every launch was not stable on hardware; roughly every fifth was. */
#define RECYCLE_ABOVE  (800u * 1024u)

/* Load/run cycles per boot. The BBA is hard-reset only before the last one,
 * because TCP does not survive net_shutdown()/net_init() in this KOS. */
#define LOAD_CYCLES    16

typedef void (*payload_entry_t)(void);

static uint32_t g_server_ip   = POP_SERVER_IP;
static uint16_t g_server_port = POP_SERVER_PORT;

/* Live-allocation counters exported by the patched KOS allocator. The weak
 * definitions keep the loader linkable against stock KOS, where they read 0. */
size_t   pop_malloc_live_bytes __attribute__((weak));
uint32_t pop_malloc_live_count __attribute__((weak));

static void load_server_config(const char *path) {
    FILE *f = fopen(path, "rb");

    if(!f) {
        printf("[loader] no %s; using built-in %lu.%lu.%lu.%lu:%u\n", path,
               (unsigned long)((g_server_ip >> 24) & 0xFF),
               (unsigned long)((g_server_ip >> 16) & 0xFF),
               (unsigned long)((g_server_ip >> 8) & 0xFF),
               (unsigned long)(g_server_ip & 0xFF), g_server_port);
        return;
    }

    char buf[64] = {0};
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);

    unsigned a, b, c, d, port = POP_SERVER_PORT;
    int got = sscanf(buf, "%u.%u.%u.%u:%u", &a, &b, &c, &d, &port);

    /* All or nothing: a half-parsed address is worse than the default. */
    if((got == 4 || got == 5) && a < 256 && b < 256 && c < 256 && d < 256
       && port > 0 && port < 65536) {
        g_server_ip = ((uint32_t)a << 24) | ((uint32_t)b << 16)
                    | ((uint32_t)c << 8) | (uint32_t)d;
        g_server_port = (uint16_t)port;
        printf("[loader] server %u.%u.%u.%u:%u (from %s)\n",
               a, b, c, d, port, path);
    }
    else {
        printf("[loader] %s is malformed (%u bytes); keeping built-in address\n",
               path, (unsigned)n);
    }
}

/* --- diagnostics --------------------------------------------------------- */

static void report_layout(void) {
    uintptr_t heap_base = ((uintptr_t)end + 3) & ~3u;
    uintptr_t heap_top  = _arch_mem_top - THD_KERNEL_STACK_SIZE;

    pop_wire_log("link base %08lx  end(sbrk) %08lx",
                 (unsigned long)POP_LOADER_BASE, (unsigned long)heap_base);
    printf("[loader] mem_top     %08lx  (%s console)\n",
           (unsigned long)_arch_mem_top,
           _arch_mem_top > 0x8D000000u ? "32MB" : "16MB");
    pop_wire_log("heap ceil %08lx -- %lu KB of loader heap",
                 (unsigned long)heap_top,
                 (unsigned long)((heap_top - heap_base) / 1024));

    if(heap_base <= POP_PAYLOAD_TOP)
        printf("[loader] FATAL: heap base is inside the payload region\n");
    else
        printf("[loader] heap is clear of the payload region\n");
}

static void report_net(void) {
    if(!net_default_dev) {
        printf("[loader] no network device\n");
        return;
    }

    pop_wire_init(g_server_ip, POP_LOG_PORT, "loader");

    const uint8_t *ip = net_default_dev->ip_addr;
    const uint8_t *mac = net_default_dev->mac_addr;

    printf("[loader] net %u.%u.%u.%u  mac %02x:%02x:%02x:%02x:%02x:%02x\n",
           ip[0], ip[1], ip[2], ip[3],
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    pop_wire_log("net %u.%u.%u.%u mac %02x:%02x:%02x:%02x:%02x:%02x",
                 ip[0], ip[1], ip[2], ip[3],
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static uint32_t current_ip(void) {
    if(!net_default_dev)
        return 0;

    const uint8_t *a = net_default_dev->ip_addr;
    return ((uint32_t)a[0] << 24) | ((uint32_t)a[1] << 16)
         | ((uint32_t)a[2] << 8)  |  (uint32_t)a[3];
}

/* --- network housekeeping ------------------------------------------------ */

/* net_shutdown() frees the buffers of sockets whose descriptors are already
 * closed. Re-init with the current address so it does not go back to DHCP. */
static void recycle_network(void) {
    uint32_t ip = current_ip();
    size_t before = mallinfo().uordblks;

    pop_wire_close();
    net_shutdown();

    if(net_init(ip) < 0) {
        printf("[loader] FATAL: network did not come back\n");
        return;
    }

    pop_wire_init(g_server_ip, POP_LOG_PORT, "loader");

    size_t after = mallinfo().uordblks;
    pop_wire_log("network recycled: %lu KB reclaimed (%lu -> %lu KB in use)",
                 (unsigned long)((before - after) / 1024),
                 (unsigned long)(before / 1024), (unsigned long)(after / 1024));
}

/* Give the last connection time to reach CLOSED before the adapter changes
 * hands. With the LAST_ACK fix in the patched KOS this takes one round trip. */
static void settle_sockets(unsigned max_ms) {
    size_t before = pop_malloc_live_bytes;

    for(unsigned waited = 0; waited < max_ms; waited += 5) {
        thd_sleep(5);

        if(pop_malloc_live_bytes < before) {
            pop_wire_log("sockets settled in %u ms (%lu KB released)",
                         waited + 5,
                         (unsigned long)((before - pop_malloc_live_bytes) / 1024));
            return;
        }
    }

    pop_wire_log("sockets did not settle in %u ms", max_ms);
}

/* --- payload loading ----------------------------------------------------- */

/* The previous payload ran with the operand cache on and may have left dirty
 * lines covering the payload region. The new image is written and hashed
 * through P2, which bypasses the cache, so any such line written back later
 * would silently replace verified bytes. Purge before every write. */
static volatile uint8_t *payload_dst(void) {
    arch_dcache_purge_all();
    return (volatile uint8_t *)POP_P2(POP_PAYLOAD_BASE);
}

static size_t load_romdisk_payload(const char *path) {
    FILE *f = fopen(path, "rb");

    if(!f) {
        printf("[loader] cannot open %s\n", path);
        return 0;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if(size <= 0 || (size_t)size > POP_PAYLOAD_MAX) {
        printf("[loader] bad payload size %ld (max %lu)\n",
               size, (unsigned long)POP_PAYLOAD_MAX);
        fclose(f);
        return 0;
    }

    void *dst = (void *)payload_dst();
    size_t got = fread(dst, 1, (size_t)size, f);
    fclose(f);

    if(got != (size_t)size) {
        printf("[loader] short read: %u of %ld\n", (unsigned)got, size);
        return 0;
    }

    printf("[loader] loaded %s: %ld bytes\n", path, size);
    return (size_t)size;
}

/* Manifest path. The signature chain is checked before any field is used, and
 * the payload hash before anything runs, so plain HTTP is acceptable. */
static size_t fetch_payload(void) {
    http_server_t srv = { .ip = g_server_ip, .port = g_server_port };
    static char mtext[2048];

    int mlen = http_get(&srv, "/manifest", mtext, sizeof mtext);

    if(mlen < 0) {
        printf("[loader] manifest fetch failed: %s\n", http_error());
        return 0;
    }

    pop_manifest_t man;

    if(manifest_verify(mtext, (size_t)mlen, POP_ROOT_PUBKEY, &man) != 0) {
        printf("[loader] MANIFEST REJECTED: %s\n", manifest_error());
        return 0;
    }

    if(man.min_loader_version > LOADER_VERSION) {
        printf("[loader] this boot disc is too old for the service\n"
               "[loader]   (disc provides loader v%d, service needs v%lu)\n",
               LOADER_VERSION, (unsigned long)man.min_loader_version);
        return 0;
    }

    if(man.payload_size == 0 || man.payload_size > POP_PAYLOAD_MAX) {
        printf("[loader] manifest declares an impossible payload size %lu\n",
               (unsigned long)man.payload_size);
        return 0;
    }

    volatile uint8_t *dst = payload_dst();
    int got = http_get_to(&srv, "/payload.bin", dst, man.payload_size);

    if(got < 0) {
        printf("[loader] payload fetch failed: %s\n", http_error());
        return 0;
    }

    if((uint32_t)got != man.payload_size) {
        printf("[loader] payload size mismatch: got %d, manifest says %lu\n",
               got, (unsigned long)man.payload_size);
        return 0;
    }

    uint8_t digest[POP_BLAKE2S_LEN];
    pop_blake2s((const void *)dst, (size_t)got, digest);

    if(!pop_ct_eq(digest, man.payload_hash, POP_BLAKE2S_LEN)) {
        printf("[loader] PAYLOAD REJECTED: hash does not match manifest\n");
        return 0;
    }

    printf("[loader] payload verified: %d bytes\n", got);
    pop_wire_log("REPORT verified");
    return (size_t)got;
}

/* Selection path: a payload (normally the launcher) named an asset id taken
 * from the signed catalogue. The id is the truncated BLAKE2s of the image, so
 * the fetched bytes are checked against it before anything runs. */
static size_t fetch_payload_by_id(const uint8_t id_bytes[16], uint32_t expect) {
    http_server_t srv = { .ip = g_server_ip, .port = g_server_port };

    if(expect > POP_PAYLOAD_MAX) {
        pop_wire_log("selected payload claims %lu bytes; refusing",
                     (unsigned long)expect);
        return 0;
    }

    pop_asset_id_t id;
    memcpy(id.b, id_bytes, 16);

    char hex[33];
    pop_asset_id_format(id, hex);

    char path[64];
    snprintf(path, sizeof path, "/asset/%s", hex);
    pop_wire_log("fetching selected payload %s", hex);

    volatile uint8_t *dst = payload_dst();
    int got = http_get_to(&srv, path, dst, expect ? expect : POP_PAYLOAD_MAX);

    if(got <= 0) {
        pop_wire_log("selected payload fetch failed: %s", http_error());
        return 0;
    }

    if(expect && (uint32_t)got != expect) {
        pop_wire_log("selected payload size %d, catalogue said %lu",
                     got, (unsigned long)expect);
        return 0;
    }

    if(!pop_asset_id_eq(pop_asset_id_of((const void *)dst, (size_t)got), id)) {
        pop_wire_log("SELECTED PAYLOAD REJECTED: hash mismatch");
        return 0;
    }

    pop_wire_log("selected payload verified, %d bytes", got);
    return (size_t)got;
}

static size_t fetch_with_retry(const uint8_t id_bytes[16], uint32_t expect) {
    for(int attempt = 1; attempt <= FETCH_ATTEMPTS; attempt++) {
        size_t got = fetch_payload_by_id(id_bytes, expect);

        if(got)
            return got;

        if(attempt < FETCH_ATTEMPTS) {
            pop_wire_log("fetch attempt %d/%d failed; retrying",
                         attempt, FETCH_ATTEMPTS);
            thd_sleep(400);
        }
    }

    return 0;
}

static void populate_resident(uint32_t cycle, const uint8_t *content,
                              uint32_t content_bytes) {
    volatile pop_resident_t *r = POP_RESIDENT;

    /* Nothing from the previous payload may leak into the next one. */
    memset((void *)r, 0, sizeof *r);

    r->magic          = POP_RESIDENT_MAGIC;
    r->abi_version    = POP_ABI_VERSION;
    r->loader_version = LOADER_VERSION;
    r->mem_top        = _arch_mem_top;

    uint32_t flags = 0;
    if(_arch_mem_top > 0x8D000000u)
        flags |= POP_FLAG_32MB;
    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR == POP_DCLOAD_MAGIC)
        flags |= POP_FLAG_DCLOAD;
    r->flags = flags;

    r->return_to_loader = NULL;
    r->server_ip   = g_server_ip;
    r->server_port = g_server_port;
    r->reserved[0] = cycle;

    /* Content for an engine payload is the one selection field the loader
     * passes through rather than consumes. */
    if(content && content_bytes) {
        memcpy((void *)r->next_content, content, 16);
        r->next_content_bytes = content_bytes;
    }
}

/* --- handoff ------------------------------------------------------------- */

/* Once, before the first handoff. Payloads idle what they initialised before
 * returning, and pvr_shutdown() is not safe to repeat. */
#define QUIESCE_ONCE  (POP_QUIESCE_PVR | POP_QUIESCE_SND | \
                       POP_QUIESCE_MAPLE | POP_QUIESCE_TRACE)

/* Every handoff. The image changes each cycle, so the icache must be synced
 * every time; interrupts must be masked at the call because _arch_real_exit
 * restores the SR captured at payload entry. Network quiesce is decided per
 * call in run_payload(). */
#define QUIESCE_EACH  (POP_QUIESCE_ICACHE | POP_QUIESCE_IRQ | \
                       POP_QUIESCE_ASIC | POP_QUIESCE_TRACE)

static int32_t run_payload(uint32_t cycle) {
    volatile uint32_t *dcload_magic = (volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR;
    uint32_t saved_magic = *dcload_magic;
    bool under_dcload = (saved_magic == POP_DCLOAD_MAGIC);
    bool final_handoff = (cycle + 1 >= LOAD_CYCLES);
    uint32_t saved_ip = current_ip();

    printf("[loader] calling payload at %08lx (dcload=%d)\n",
           (unsigned long)POP_PAYLOAD_BASE, (int)under_dcload);
    fflush(stdout);

    uint32_t quiesce = QUIESCE_EACH;

    /* Resetting the RTL8139 under dcload takes dcload down with it. */
    if(!under_dcload && final_handoff)
        quiesce |= POP_QUIESCE_NET;
    else if(under_dcload)
        quiesce |= POP_QUIESCE_MUTE;

    pop_wire_log("cycle %lu: quiesce %s BBA reset", (unsigned long)cycle,
                 (quiesce & POP_QUIESCE_NET) ? "WITH" : "without");

    pop_trap_here("loader: pre-handoff quiesce");
    pop_wire_close();
    pop_quiesce(quiesce);

    /* Called, not jumped to: the payload's startup.S saves SR, VBR, r15 and PR
     * and _arch_real_exit restores them. pop_call_payload preserves the rest of
     * the callee-saved state, which _arch_real_exit does not. */
    pop_trap_here("loader: payload running");
    int32_t code = pop_call_payload((payload_entry_t)POP_PAYLOAD_BASE);
    pop_trap_here("loader: returned from payload");

    /* The payload clears the dcload exit hook just before returning. */
    *dcload_magic = saved_magic;

    if(quiesce & POP_QUIESCE_NET) {
        /* net_init(0) skips DHCP if ip_addr is still set, and bba shutdown
         * never clears it. Asking for the old address takes the DHCP path. */
        net_init(saved_ip);
    }
    else {
        /* The adapter kept running; only its ASIC event was masked. */
        asic_evt_enable(ASIC_EVT_EXP_PCI, ASIC_IRQ_DEFAULT);
    }

    pop_wire_init(g_server_ip, POP_LOG_PORT, "loader");
    pop_wire_log("returned from payload (code %ld)", (long)code);
    pop_wire_log("REPORT returned");
    return code;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("loader");
    pop_trap_set_wire(g_server_ip, POP_LOG_PORT);

    /* No dcload means no host console. Without the framebuffer an exception
     * looks like an unexplained reboot loop. */
    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR != POP_DCLOAD_MAGIC) {
        dbgio_dev_select("fb");
        dbgio_enable();
    }

    printf("\n=== DCNetBoot %s (compat %d, ABI %d) ===\n",
           DCNETBOOT_SEMVER, LOADER_VERSION, POP_ABI_VERSION);
    load_server_config("/cd/SERVER.TXT");
    report_net();
    report_layout();

    printf("[loader] resident block at %08lx (%u bytes)\n",
           (unsigned long)POP_RESIDENT_BASE, (unsigned)sizeof(pop_resident_t));

    pop_trap_here("loader: one-time quiesce");
    pop_quiesce(QUIESCE_ONCE);

    static uint8_t  sel_payload[16];
    static uint32_t sel_bytes;
    static uint8_t  sel_content[16];
    static uint32_t sel_content_bytes;
    bool have_selection = false;
    uintptr_t brk_first = 0;

    for(uint32_t cycle = 0; cycle < LOAD_CYCLES; cycle++) {
        /* Before the fetch: the fetch is what needs the memory. */
        if(mallinfo().uordblks > RECYCLE_ABOVE)
            recycle_network();

        struct mallinfo mi = mallinfo();
        pop_wire_log("cycle %lu (in use %lu KB, free %lu KB, arena %lu KB, "
                     "headroom %lu KB, %lu blocks live)",
                     (unsigned long)cycle,
                     (unsigned long)(mi.uordblks / 1024),
                     (unsigned long)(mi.fordblks / 1024),
                     (unsigned long)(mi.arena / 1024),
                     (unsigned long)((_arch_mem_top - THD_KERNEL_STACK_SIZE
                                      - (uintptr_t)sbrk(0)) / 1024),
                     (unsigned long)pop_malloc_live_count);

        pop_trap_here("loader: fetch");
        size_t size = have_selection
                    ? fetch_with_retry(sel_payload, sel_bytes)
                    : fetch_payload();

        /* A bad selection falls back to the manifest payload (the launcher)
         * rather than stranding the console. */
        if(!size && have_selection) {
            pop_wire_log("selection failed; falling back to the launcher");
            have_selection = false;

            for(int attempt = 1; attempt <= FETCH_ATTEMPTS && !size; attempt++) {
                size = fetch_payload();

                if(!size && attempt < FETCH_ATTEMPTS)
                    thd_sleep(400);
            }
        }

        if(!size) {
            if(!ALLOW_UNVERIFIED_FALLBACK)
                return 1;

            printf("[loader] *** running the UNVERIFIED romdisk payload ***\n");

            if(!load_romdisk_payload("/rd/payload.bin"))
                return 1;
        }

        settle_sockets(200);

        populate_resident(cycle,
                          have_selection ? sel_content : NULL,
                          have_selection ? sel_content_bytes : 0);
        pop_quiesce_set_image_size(size);
        run_payload(cycle);

        volatile pop_resident_t *r = POP_RESIDENT;
        have_selection = false;

        for(int i = 0; i < 16; i++) {
            if(r->next_payload[i]) {
                have_selection = true;
                break;
            }
        }

        if(have_selection) {
            memcpy(sel_payload, (const void *)r->next_payload, 16);
            sel_bytes = r->next_payload_bytes;

            /* Zeros included, so a standalone title never inherits the
             * previous title's content. */
            memcpy(sel_content, (const void *)r->next_content, 16);
            sel_content_bytes = r->next_content_bytes;
            pop_wire_log("payload selected a successor (%lu bytes)",
                         (unsigned long)sel_bytes);
        }

        /* KOS's sbrk only grows; movement after cycle 0 means a leak. */
        uintptr_t brk_now = (uintptr_t)sbrk(0);

        if(cycle == 0)
            brk_first = brk_now;
        else if(brk_now != brk_first)
            printf("[loader] LEAK: sbrk moved %+ld bytes by cycle %lu\n",
                   (long)(brk_now - brk_first), (unsigned long)cycle);
    }

    pop_wire_log("REPORT all-cycles-complete");
    printf("[loader] completed %d cycles\n", LOAD_CYCLES);

    /* Returning would unwind into the stub and, on a disc boot, reset the
     * console and wipe the screen. Hold the final state instead. */
    printf("\n*** run complete; power off or reset to run again ***\n");

    for(;;) { }
}
