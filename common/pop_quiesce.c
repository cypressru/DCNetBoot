/* pop_quiesce.c - put the hardware in a known-idle state before handing
 * control to a payload.
 *
 * A bus-mastering device left running keeps writing into buffers the payload
 * knows nothing about; the damage shows up much later, somewhere unrelated,
 * and doesn't reproduce under Flycast.
 */

#include "pop_quiesce.h"

#include <dc/pvr.h>
#include <dc/sound/sound.h>
#include <dc/maple.h>
#include <dc/g2bus.h>
#include <dc/asic.h>
#include <dc/net/broadband_adapter.h>
#include <arch/irq.h>
#include <arch/cache.h>
#include <kos/net.h>
#include <kos/dbgio.h>
#include <stdio.h>
#include <stddef.h>

/* Mirrors broadband_adapter.c's private accessors; the driver does not export
 * a register window. */
#define GAPS_BASE 0xa1000000
#define NIC(ADDR) (GAPS_BASE + 0x1700 + (ADDR))

void pop_bba_hard_quiesce(void) {
    /* bba_shutdown() only clears RXCONFIG and detaches the ASIC handler; it
     * leaves CHIPCMD RX/TX enabled and the TX DMA engine untouched, so the
     * chip can still master the bus. Only a soft reset guarantees it's idle. */
    net_shutdown();

    g2_write_8(NIC(RT_CHIPCMD), RT_CMD_RESET);

    /* Reset bit self-clears. Bounded so a missing/wedged adapter can't hang. */
    for(int i = 0; i < 1000; i++) {
        if(!(g2_read_8(NIC(RT_CHIPCMD)) & RT_CMD_RESET))
            return;
    }

    printf("[quiesce] WARNING: RTL8139 reset did not clear\n");
}

/* Under dcload each write is a syscall and any step can kill the console, so
 * traces are flushed before the step runs: the last line is the one that hung. */
static uint32_t g_opts;
static size_t   g_icache_len;

void pop_quiesce_set_image_size(size_t len) {
    g_icache_len = len;
}

static void step(const char *what) {
    if(!(g_opts & POP_QUIESCE_TRACE))
        return;

    printf("[quiesce] %s\n", what);
    fflush(stdout);
}

void pop_quiesce(uint32_t opts) {
    g_opts = opts;

    /* Order matters: stop DMA engines while interrupts are still live so their
     * completion paths can run, then mask interrupts, then transfer. */

    if(opts & POP_QUIESCE_PVR) {
        step("pvr_shutdown");
        pvr_shutdown();      /* stop PVR DMA and the TA */
    }

    if(opts & POP_QUIESCE_SND) {
        step("snd_shutdown");
        snd_shutdown();      /* quiet AICA, halt the ARM7 */
    }

    if(opts & POP_QUIESCE_MAPLE) {
        step("maple_shutdown");
        maple_shutdown();    /* stop the maple DMA ring */
    }

    if(opts & POP_QUIESCE_NET) {
        step("bba hard reset");

        if(opts & POP_QUIESCE_MUTE)
            dbgio_disable();

        pop_bba_hard_quiesce();
    }

    /* Critical for a two-KOS handoff; done by the side about to lose control.
     * Each instance's ASIC handler table lives in its own BSS, but the event
     * enable masks are shared hardware and survive the transfer. Left set, the
     * next event (e.g. the BBA raising ASIC_EVT_EXP_PCI) dispatches through the
     * new VBR into a table that never registered it: a jsr to a null handler
     * inside _after_vbr.
     *
     * The loader must also mask interrupts across the call: _arch_real_exit
     * restores the SR captured at payload entry, so the loader's interrupt
     * state at the call site is what the return re-establishes. */
    if(opts & POP_QUIESCE_ASIC) {
        step("asic_evt_disable_all");
        asic_evt_disable_all();
    }

    /* The image was written through P2 (uncached), so there's no dcache to
     * write back, but the icache may hold lines from a previous payload. */
    if(opts & POP_QUIESCE_ICACHE) {
        /* Only the bytes written: the full 13.8 MB region is ~430k line ops. */
        size_t n = g_icache_len ? g_icache_len : POP_PAYLOAD_MAX;

        step("icache sync");
        arch_icache_sync_range(POP_PAYLOAD_BASE, n);
    }

    /* Optional: startup.S sets SR.IMASK=0xf as its first instruction anyway.
     * Leaving interrupts on keeps the dcload console alive up to the transfer. */
    if(opts & POP_QUIESCE_IRQ) {
        step("irq_disable");
        irq_disable();
    }

    step("done");
}
