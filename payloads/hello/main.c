/* payloads/hello - minimal payload exercising the loader handoff.
 *
 * A normal KOS program at 0x8C010000; linking libpop (its arch_stack_16m
 * override) is what keeps stack and heap below the resident block.
 */

#include "pop.h"

#include <arch/arch.h>
#include <arch/stack.h>
#include <kos/linker.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include "pop_trap.h"

#include <stdio.h>
#include <kos/dbgio.h>

/* No INIT_NET: under dcload that would mean two KOS instances plus dcload
 * contending for one adapter. Payloads that need networking bring up their own
 * stack; the loader's netif/TCP state lives in its BSS and can't be inherited. */
KOS_INIT_FLAGS(INIT_DEFAULT);

#ifndef POP_SERVER_IP
#define POP_SERVER_IP 0xC0A80164u   /* 192.168.1.100; standalone fallback */
#endif
#ifndef POP_LOG_PORT
#define POP_LOG_PORT  9081
#endif

static void report_layout(void) {
    uintptr_t heap_base = ((uintptr_t)end + 3) & ~3u;
    uintptr_t heap_top  = _arch_mem_top - THD_KERNEL_STACK_SIZE;

    printf("[payload] end (sbrk) %08lx\n", (unsigned long)heap_base);
    printf("[payload] mem_top    %08lx  (expect %08lx)\n",
           (unsigned long)_arch_mem_top, (unsigned long)POP_PAYLOAD_TOP);
    printf("[payload] heap ceil  %08lx  (%lu KB usable)\n",
           (unsigned long)heap_top,
           (unsigned long)((heap_top - heap_base) / 1024));

    /* If pop_layout.o wasn't linked, mem_top reverts to the top of RAM and the
     * payload's stack sits on the loader. */
    if(_arch_mem_top != POP_PAYLOAD_TOP)
        printf("[payload] FATAL: arch_stack_16m override did not take effect\n");
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("payload");
    pop_trap_set_wire(POP_SERVER_IP, POP_LOG_PORT);
    pop_trap_here("payload: early main");

    /* Without dcload the framebuffer is the only console. */
    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR != POP_DCLOAD_MAGIC) {
        dbgio_dev_select("fb");
        dbgio_enable();
    }

    printf("\n[payload] alive at %08lx\n", (unsigned long)POP_PAYLOAD_BASE);
    report_layout();

    /* A cycle number above 0 shows the previous payload returned to the loader. */
    printf("[payload] load cycle %lu\n",
           (unsigned long)POP_RESIDENT->reserved[0]);

    if(!pop_init()) {
        printf("[payload] pop_init: %s\n", pop_init_error());
        printf("[payload] continuing standalone\n");
    }
    else {
        const pop_resident_t *r = pop_resident();
        printf("[payload] handoff ok: loader v%u, abi v%u, flags %08lx\n",
               (unsigned)r->loader_version, (unsigned)r->abi_version,
               (unsigned long)r->flags);
        printf("[payload] loader saw mem_top %08lx%s\n",
               (unsigned long)r->mem_top,
               (r->flags & POP_FLAG_32MB) ? " (32MB console)" : "");
    }

    printf("[payload] returning to loader\n");
    pop_trap_here("payload: pop_return_to_loader");
    pop_return_to_loader(0);
}
