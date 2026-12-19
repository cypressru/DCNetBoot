/* pop.h - payload-facing toolkit API.
 *
 * Link libpop into a payload and call pop_init() before anything else.
 */

#ifndef POP_H
#define POP_H

#include "pop_abi.h"
#include <stdbool.h>

/* Validate and latch the resident block. Returns false if there's no loader
 * or the ABI differs; pop_resident() then returns NULL and the payload is
 * running standalone (e.g. straight from dcload). Continuing is allowed. */
bool pop_init(void);

/* NULL when there is no valid loader handoff. */
const pop_resident_t *pop_resident(void);

/* Human-readable reason pop_init() failed. Never NULL. */
const char *pop_init_error(void);

/* Return to the loader with an exit code. Uses the resident block's
 * return_to_loader if set, otherwise returns to the loader's call site via
 * the context startup.S saved at payload entry. Does not return. */
void pop_return_to_loader(int exit_code) __attribute__((noreturn));

#endif /* POP_H */
