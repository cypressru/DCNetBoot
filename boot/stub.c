/* boot/stub.c - the disc's 1ST_READ.BIN (stage 1).
 *
 * A disc boot loads 1ST_READ.BIN at 0x8C010000, which is where payloads live,
 * so the loader (linked at POP_LOADER_BASE) can't be booted directly. This
 * reads LOADER.BIN off the disc, writes it high through P2, and jumps.
 *
 * Stage 2 comes from the same read-only disc, so it isn't signature-checked;
 * its embedded root key is what verifies everything fetched over the network.
 */

#include "pop_abi.h"
#include "pop_quiesce.h"

#include <arch/arch.h>
#include <arch/cache.h>
#include <kos/init.h>
#include <kos/dbgio.h>
#include "pop_trap.h"

#include <stdio.h>
#include <stdint.h>
#include <dirent.h>

KOS_INIT_FLAGS(INIT_DEFAULT);

/* Where the loader is staged. Must match the loader's LOAD_OFFSET. */
#define STAGE2_BASE  POP_LOADER_BASE
#define STAGE2_MAX   0x00140000u   /* 1280 KB: the loader's whole region */

typedef void (*stage2_entry_t)(void);

static size_t load_stage2(const char *path) {
    FILE *f = fopen(path, "rb");

    if(!f) {
        printf("[stub] cannot open %s\n", path);
        return 0;
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if(size <= 0 || (size_t)size > STAGE2_MAX) {
        printf("[stub] stage 2 is %ld bytes; region holds %lu\n",
               size, (unsigned long)STAGE2_MAX);
        fclose(f);
        return 0;
    }

    /* Write through P2 so no dirty dcache lines cover it; only the icache
     * then needs syncing. */
    void *dst = (void *)POP_P2(STAGE2_BASE);
    size_t got = fread(dst, 1, (size_t)size, f);
    fclose(f);

    if(got != (size_t)size) {
        printf("[stub] short read: %u of %ld\n", (unsigned)got, size);
        return 0;
    }

    return (size_t)size;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("stub");

    /* No dcload and no network yet: the framebuffer is the only console, and
     * without it every failure is a black screen. The loader moves to UDP. */
    dbgio_dev_select("fb");
    dbgio_enable();

    printf("\n=== DCNetBoot boot stub ===\n");

    size_t size = load_stage2("/cd/LOADER.BIN");

    if(!size) {
        printf("[stub] no loader at /cd/LOADER.BIN\n");
        printf("[stub] contents of /cd:\n");

        /* Usually a disc-layout mistake; show what's there. */
        DIR *d = opendir("/cd");

        if(d) {
            struct dirent *e;

            while((e = readdir(d)))
                printf("[stub]   %s\n", e->d_name);

            closedir(d);
        }
        else {
            printf("[stub]   (cannot open /cd at all)\n");
        }

        printf("[stub] halting\n");

        for(;;) { }
    }

    printf("[stub] staged %u bytes at %08lx, jumping\n",
           (unsigned)size, (unsigned long)STAGE2_BASE);

    /* Can't be stale on a cold boot, but it's cheap and the failure would be
     * silent. */
    arch_icache_sync_range(STAGE2_BASE, size);

    /* Via pop_call_payload, not a plain call: the loader can return (e.g. on
     * a rejected manifest), and that return only restores SR, VBR, r15 and
     * PR. See pop_handoff.s. */
    stage2_entry_t entry = (stage2_entry_t)STAGE2_BASE;
    int32_t code = pop_call_payload(entry);

    printf("[stub] loader returned (code %ld); halting\n", (long)code);

    for(;;) { }
}
