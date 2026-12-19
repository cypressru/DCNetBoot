/* pop_trap.c - catch fatal exceptions, print a register dump, and halt.
 *
 * KOS's default, arch_abort(), reboots when no host is attached, which on disc
 * means a reboot loop. Resolve the dumped PC/PR afterwards with:
 *
 *     sh-elf-addr2line -f -C -i -e loader/loader.elf <pc> <pr>
 *
 * Not KOS's GDB stub: that needs dcload or SCIF, which a disc boot lacks.
 */

#include "pop_trap.h"
#include "pop_wire.h"

#include <arch/irq.h>
#include <kos/irq.h>
#include <kos/dbgio.h>
#include <stdio.h>

static const char *g_tag = "?";
static const char *g_stage = "(none)";
static uint32_t    g_wire_ip;
static uint16_t    g_wire_port;

void pop_trap_here(const char *stage) {
    g_stage = stage ? stage : "(null)";
}

void pop_trap_set_wire(uint32_t server_ip, uint16_t port) {
    g_wire_ip = server_ip;
    g_wire_port = port;
}

static void trap_handler(irq_t code, irq_context_t *cxt, void *data) {
    (void)data;

    /* Terminal; a second fault here would overwrite the dump on screen. */
    irq_disable();

    /* Wire first: transmit works in states where nothing else does. Re-init
     * because the normal socket is closed across a handoff. */
    if(g_wire_ip) {
        pop_wire_init(g_wire_ip, g_wire_port, g_tag);
        pop_wire_log("*** UNHANDLED EXCEPTION during: %s", g_stage);
        pop_wire_log("evt %04lx pc %08lx pr %08lx sr %08lx",
                        (unsigned long)code, (unsigned long)cxt->pc,
                        (unsigned long)cxt->pr, (unsigned long)cxt->sr);

        for(int i = 0; i < 16; i += 4)
            pop_wire_log("r%-2d %08lx %08lx %08lx %08lx", i,
                            (unsigned long)cxt->r[i], (unsigned long)cxt->r[i + 1],
                            (unsigned long)cxt->r[i + 2], (unsigned long)cxt->r[i + 3]);
    }

    printf("\n*** %s: UNHANDLED EXCEPTION ***\n", g_tag);
    printf("during: %s\n", g_stage);
    printf("evt %04lx  pc %08lx  pr %08lx  sr %08lx\n",
           (unsigned long)code,
           (unsigned long)cxt->pc, (unsigned long)cxt->pr,
           (unsigned long)cxt->sr);

    for(int i = 0; i < 16; i += 4) {
        printf("r%-2d %08lx %08lx %08lx %08lx\n", i,
               (unsigned long)cxt->r[i], (unsigned long)cxt->r[i + 1],
               (unsigned long)cxt->r[i + 2], (unsigned long)cxt->r[i + 3]);
    }

    printf("\naddr2line -f -C -i -e <elf> %08lx %08lx\n",
           (unsigned long)cxt->pc, (unsigned long)cxt->pr);
    printf("*** halted; not rebooting ***\n");

    /* Returning would just fault again; rebooting loops. */
    for(;;) { }
}

void pop_trap_install(const char *tag) {
    if(tag)
        g_tag = tag;

    /* Not irq_set_global_handler(): on SH-4 that also sees routine external
     * interrupts (EXC_IRQD, timer, ASIC), so a halting handler there kills a
     * healthy boot on the first interrupt.
     *
     * EXC_UNHANDLED_EXC is what KOS dispatches when nothing claimed the
     * exception; EXC_DOUBLE_FAULT is a fault inside an ISR. */
    irq_set_handler(EXC_UNHANDLED_EXC, trap_handler, NULL);
    irq_set_handler(EXC_DOUBLE_FAULT, trap_handler, NULL);
}

void pop_dev_select_fb(void) {
    dbgio_dev_select("fb");
    dbgio_enable();
}
