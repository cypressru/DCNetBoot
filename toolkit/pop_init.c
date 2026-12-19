/* pop_init.c - payload-side handoff validation and return path. */

#include "pop.h"
#include "pop_quiesce.h"

#include <arch/arch.h>
#include <stdio.h>
#include <stdlib.h>

void pop_arch_anchor(void);   /* pop_layout.c */

/* Set to 0 to leave dcload's exit hook alone, so the payload exits to the host
 * instead of the loader. Debug aid for the exit path. */
#ifndef POP_STEAL_DCLOAD_EXIT
#define POP_STEAL_DCLOAD_EXIT 1
#endif

static const pop_resident_t *g_resident;
static const char *g_error = "not initialised";

bool pop_init(void) {
    /* Pulls pop_layout.o out of the archive so its strong arch_stack_16m
     * overrides KOS's weak default. Without it the payload's stack lands at
     * the top of RAM, on top of the loader. */
    pop_arch_anchor();

    volatile pop_resident_t *r = POP_RESIDENT;

    if(r->magic != POP_RESIDENT_MAGIC) {
        g_error = "no loader handoff (running standalone)";
        return false;
    }

    if(r->abi_version != POP_ABI_VERSION) {
        static char buf[96];
        snprintf(buf, sizeof buf,
                 "ABI mismatch: loader speaks v%u, payload built for v%u",
                 (unsigned)r->abi_version, (unsigned)POP_ABI_VERSION);
        g_error = buf;
        return false;
    }

    g_resident = (const pop_resident_t *)r;
    g_error = "ok";
    return true;
}

const pop_resident_t *pop_resident(void) {
    return g_resident;
}

const char *pop_init_error(void) {
    return g_error;
}

void pop_return_to_loader(int exit_code) {
    if(g_resident && g_resident->return_to_loader)
        g_resident->return_to_loader(exit_code);

    /* Idle our devices while the console still works. Replaces KOS's
     * arch_shutdown(); see below. */
    pop_quiesce(POP_QUIESCE_RETURN | POP_QUIESCE_TRACE);

    fflush(stdout);

    /* dcload only: _arch_real_exit sees the dcload magic and calls dcload's
     * EXIT syscall, dropping to the host instead of the loader. Clear it here,
     * not in the loader before the call: KOS's console and fs check the same
     * word at init, so clearing it earlier mutes the payload's stdout. The
     * loader restores it on return. No-op on disc boot. */
    if(POP_STEAL_DCLOAD_EXIT &&
       g_resident && (g_resident->flags & POP_FLAG_DCLOAD))
        *(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR = 0;

    /* arch_return(), not exit(). exit() ends up in KOS's arch_shutdown(),
     * which (1) starts with a dbglog that hangs now the dcload magic is
     * cleared, and (2) tears down state shared with the loader (irq, TMU)
     * that the loader's KOS still believes is live.
     *
     * arch_return() goes straight to _arch_real_exit, which restores the
     * loader's SR, VBR, r15 and PR captured at entry and rts's to its call
     * site. */
    arch_set_exit_path(ARCH_EXIT_RETURN);
    arch_return(exit_code);
}
