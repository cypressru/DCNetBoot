/* pop_wire.h - UDP log console, used by loader and payloads once the BBA has
 * been reset and dcload's console is gone.
 *
 * UDP rather than TCP: no connection state to carry across a handoff (it would
 * live in the sender's BSS), and no retransmit stalls blocking the code being
 * logged. Dropped lines are acceptable.
 *
 * Development instrumentation only; a release loader can omit it.
 */

#ifndef POP_WIRE_H
#define POP_WIRE_H

#include <stdint.h>

/* Open the log channel. `tag` prefixes every line. Safe to call again after
 * the network is re-initialised; it reopens the socket. */
void pop_wire_init(uint32_t server_ip, uint16_t port, const char *tag);

/* Send one line. Never blocks or reports errors; no-op if not opened. */
void pop_wire_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Close the socket before tearing down the network stack. */
void pop_wire_close(void);

/* Register a dbgio device that forwards printf()/dbglog() output to the UDP
 * console. Call after pop_wire_init(). Returns 0 on success. */
int pop_wire_capture_stdout(void);

#endif /* POP_WIRE_H */
