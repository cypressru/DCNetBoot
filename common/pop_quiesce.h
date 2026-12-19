#ifndef POP_QUIESCE_H
#define POP_QUIESCE_H

#include "pop_abi.h"
#include <stdint.h>
#include <stddef.h>

/* Pre-handoff quiesce: put hardware in a known-idle state before a control
 * transfer between two KallistiOS instances. */

/* Each device is opt-in: shutting down a subsystem KOS never initialised isn't
 * always harmless, and under dcload-ip some of them carry dcload itself. */
enum {
    POP_QUIESCE_PVR   = 1u << 0,
    POP_QUIESCE_SND   = 1u << 1,
    POP_QUIESCE_MAPLE = 1u << 2,

    /* Hard-reset the BBA. Only when KOS owns the adapter (INIT_NET); under
     * dcload-ip this kills dcload's console and fileserver. */
    POP_QUIESCE_NET   = 1u << 3,

    /* Optional: startup.S masks interrupts on entry anyway. */
    POP_QUIESCE_IRQ    = 1u << 4,

    /* Invalidate icache over the payload region. Loader only: a previous
     * payload may have left lines cached at the same addresses. */
    POP_QUIESCE_ICACHE = 1u << 5,

    /* Trace each step to stdout. Leave off if the console is about to go
     * away; a dead console device can hang the writer. */
    POP_QUIESCE_TRACE  = 1u << 6,

    /* Clear the shared ASIC event enable masks. Required on whichever side
     * is handing over control. */
    POP_QUIESCE_ASIC   = 1u << 7,

    /* Detach dbgio before the BBA reset. Needed under dcload, where console
     * writes are syscalls driving the chip being reset. Don't use on disc
     * boot: the framebuffer console survives and is the only place a later
     * panic message can show up. */
    POP_QUIESCE_MUTE   = 1u << 8,

    /* What the loader does before handing control to a payload. */
    POP_QUIESCE_HANDOFF = POP_QUIESCE_PVR | POP_QUIESCE_SND |
                             POP_QUIESCE_MAPLE | POP_QUIESCE_ASIC |
                             POP_QUIESCE_ICACHE | POP_QUIESCE_IRQ,

    /* What a payload does before returning. Not via KOS's arch_shutdown();
     * see pop_return_to_loader. */
    POP_QUIESCE_RETURN  = POP_QUIESCE_PVR | POP_QUIESCE_SND |
                             POP_QUIESCE_MAPLE,
};

/* Explicitly reset the RTL8139. Safe to call on its own. */
void pop_bba_hard_quiesce(void);

/* Tell the quiesce how many bytes of payload were actually written, so the
 * icache invalidation covers the image rather than the whole region. */
void pop_quiesce_set_image_size(size_t len);

/* Full pre-handoff quiesce. Leaves interrupts disabled if POP_QUIESCE_IRQ. */
void pop_quiesce(uint32_t opts);

/* Call a payload entry point and return its exit code.
 * Don't call a payload through a plain function pointer: the return path only
 * restores SR, VBR, r15 and PR, so callee-saved registers come back trashed.
 * See pop_handoff.s. */
int32_t pop_call_payload(void (*entry)(void));

#endif /* POP_QUIESCE_H */
