/* pop_script.h - small, VM-agnostic scripting API.
 *
 * No Lua types leak through, so the VM can be swapped by replacing one .c file.
 * Shaped by measurement (docs/lua-measurements.md):
 *   - A C boundary crossing costs ~440 cycles, so the API is coarse: no
 *     per-property setters or per-entity ticks.
 *   - Script runs ~45x slower than C, so C owns data and hot loops and script
 *     orchestrates; script should touch tens of things per frame, not thousands.
 *   - A GC step costs ~0.6 us, so GC runs on a fixed per-frame budget and never
 *     schedules itself.
 */

#ifndef POP_SCRIPT_H
#define POP_SCRIPT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct pop_script pop_script_t;

/* A native function callable from script. Arguments are read with the arg_*
 * accessors below; return the number of values pushed. */
typedef int (*pop_script_fn_t)(pop_script_t *s, void *user);

/* --- lifecycle ------------------------------------------------------------ */

pop_script_t *pop_script_new(void);
void          pop_script_free(pop_script_t *s);

/* Human-readable reason the last call failed. Never NULL. */
const char   *pop_script_error(const pop_script_t *s);

/* --- loading -------------------------------------------------------------- */

/* Compile and run a source chunk. `name` appears in error messages. Source,
 * not bytecode: bytecode isn't portable across toolchains, and parsing happens
 * once per area, not per frame. */
int pop_script_run(pop_script_t *s, const char *src, size_t len,
                   const char *name);

/* --- binding -------------------------------------------------------------- */

void pop_script_register(pop_script_t *s, const char *name,
                         pop_script_fn_t fn, void *user);

/* Call a global function by name. `sig` lists the argument types: 'i' int,
 * 'n' double, 's' string. Don't call this per entity. */
int pop_script_call(pop_script_t *s, const char *fn, const char *sig, ...);

/* True if a global function of that name exists (for optional hooks). */
bool pop_script_has(pop_script_t *s, const char *fn);

/* --- arguments, inside a native function ---------------------------------- */

int         pop_script_argc(pop_script_t *s);
int64_t     pop_script_arg_int(pop_script_t *s, int idx);
double      pop_script_arg_num(pop_script_t *s, int idx);
const char *pop_script_arg_str(pop_script_t *s, int idx);

/* Read elements of a list argument, 1-based. */
int         pop_script_arg_len(pop_script_t *s, int idx);
const char *pop_script_arg_item_str(pop_script_t *s, int idx, int i);

void        pop_script_push_int(pop_script_t *s, int64_t v);
void        pop_script_push_str(pop_script_t *s, const char *v);

/* --- housekeeping --------------------------------------------------------- */

/* Run a bounded slice of GC. Call once per frame with a fixed budget; the
 * collector never runs on its own, avoiding multi-millisecond spikes. */
void   pop_script_gc_step(pop_script_t *s, int steps);
size_t pop_script_mem_kb(pop_script_t *s);

#endif /* POP_SCRIPT_H */
