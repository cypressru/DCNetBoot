/* pop_trap.h - fatal exception handler: dump state and halt instead of reboot. */

#ifndef POP_TRAP_H
#define POP_TRAP_H

#include <stdint.h>

/* Install a handler that dumps processor state and halts. `tag` labels the
 * dump (loader vs payload). Call once, early. Without it a fault reaches
 * arch_abort(), which reboots when no host is attached: a reboot loop on disc. */
void pop_trap_install(const char *tag);

/* Record the current stage; the panic dump prints the latest one.
 * One pointer store, so call it freely. */
void pop_trap_here(const char *stage);

/* Also send panic dumps to this UDP endpoint. Transmit doesn't need the RX
 * interrupt, so it works in states where nothing else can report. */
void pop_trap_set_wire(uint32_t server_ip, uint16_t port);

/* Put the console on the framebuffer. On disc boot there's no dcload and dbgio
 * auto-selects nothing useful, so without this a fault looks like a hang. */
void pop_dev_select_fb(void);

#endif /* POP_TRAP_H */
