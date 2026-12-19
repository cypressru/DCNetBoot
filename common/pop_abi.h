/* pop_abi.h - contract between the loader and every payload.
 *
 * Compiled into the loader (read-only media) and into libpop. Any change to
 * pop_resident_t must bump POP_ABI_VERSION.
 *
 * Memory map. KOS's sbrk grows up from the binary's `end` and is capped at
 * _arch_mem_top - THD_KERNEL_STACK_SIZE, and _arch_mem_top comes from the
 * weak symbol arch_stack_16m. So each KOS instance is bounded by where it is
 * linked and what arch_stack_16m says, and neither needs patching:
 *
 *   0x8C000000  BIOS / dcload                       64 KB, never touched
 *   0x8C010000  payload text/data/bss/heap  ->
 *            <- payload stack                       down from POP_PAYLOAD_TOP
 *   0x8CEA0000  resident block                      128 KB
 *   0x8CEC0000  loader text/data/bss/heap   ->
 *            <- loader stack                        down from _arch_mem_top
 *   0x8D000000  end of 16 MB
 *
 * The loader links at POP_LOADER_BASE with KOS's default stack. Payloads link
 * at the normal 0x8C010000 and libpop overrides arch_stack_16m/32m to
 * POP_PAYLOAD_TOP (toolkit/pop_layout.c). Everything is anchored to the
 * bottom of RAM: on a 32 MB console _arch_mem_top is 0x8E000000.
 */

#ifndef POP_ABI_H
#define POP_ABI_H

#include <stdint.h>

/* --- memory map ---------------------------------------------------------- */

#define POP_PAYLOAD_BASE   0x8C010000u
#define POP_PAYLOAD_TOP    0x8CEA0000u
#define POP_RESIDENT_BASE  0x8CEA0000u
#define POP_RESIDENT_SIZE  0x00020000u
#define POP_LOADER_BASE    0x8CEC0000u

/* The loader region is 1280 KB: on hardware the image measured ~710 KB with a
 * heap high-water of ~223 KB. Measure again before shrinking it. */

/* Largest image the loader will write. The payload's 64 KB stack comes out of
 * the same region, so this is a write bound, not a usable size. */
#define POP_PAYLOAD_MAX    (POP_PAYLOAD_TOP - POP_PAYLOAD_BASE)

/* P2: uncached, untranslated alias of a P1 address. */
#define POP_P2(addr)       (((uintptr_t)(addr) & 0x1FFFFFFFu) | 0xA0000000u)

/* --- resident block ------------------------------------------------------ */

#define POP_RESIDENT_MAGIC 0x44435031u  /* 'DCP1' */

/* libpop refuses to run on a mismatch. With no MMU, a near miss is silent
 * corruption. */
#define POP_ABI_VERSION    3

enum {
    POP_FLAG_32MB     = 1u << 0,  /* loader detected a 32 MB console */
    POP_FLAG_DCLOAD   = 1u << 1,  /* running under dcload            */
    POP_FLAG_NET_UP   = 1u << 2,
};

typedef struct {
    uint32_t magic;
    uint16_t abi_version;
    uint16_t loader_version;      /* informational */

    uint32_t flags;               /* POP_FLAG_* */
    uint32_t mem_top;             /* loader's _arch_mem_top */

    /* Reserved for a session credential. Sockets cannot cross the handoff
     * (KOS network state lives in the loader's BSS), so a payload reconnects
     * on its own. The loader currently leaves these zero. */
    uint8_t  session_token[32];
    uint8_t  account_id[16];
    uint32_t server_ip;           /* host byte order */
    uint16_t server_port;
    uint16_t _pad0;

    /* Disc pack index, if one was mounted. */
    void    *asset_index;
    uint32_t asset_index_count;
    uint32_t _pad1;

    /* Chain-loading. A payload cannot load its successor itself (it would
     * overwrite itself at 0x8C010000), so it writes the successor's asset id
     * here and returns. The loader fetches and verifies it. All-zero means
     * "no selection": the loader runs the manifest payload (the launcher). */
    uint8_t  next_payload[16];
    uint32_t next_payload_bytes;
    uint8_t  next_content[16];    /* content index for an engine payload */
    uint32_t next_content_bytes;

    /* Unused: calling the payload already gives a return path. */
    void   (*return_to_loader)(int32_t exit_code);

    uint32_t reserved[16];        /* [0] = load cycle number */
} pop_resident_t;

/* Always through P2, so neither side can read a stale cache line. */
#define POP_RESIDENT \
    ((volatile pop_resident_t *)POP_P2(POP_RESIDENT_BASE))

_Static_assert(sizeof(pop_resident_t) <= POP_RESIDENT_SIZE,
               "resident block overflows its reserved region");

/* --- dcload ------------------------------------------------------------- */

/* When this word holds the magic, KOS's exit path calls dcload's EXIT syscall
 * instead of returning. Payloads clear it just before returning to the
 * loader; the loader restores it. */
#define POP_DCLOAD_MAGIC_ADDR 0x8C004004u
#define POP_DCLOAD_MAGIC      0xDEADBEEFu

#endif /* POP_ABI_H */
