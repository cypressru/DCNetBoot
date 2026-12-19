/* pop_layout.c - confine a payload's KOS instance to the payload region.
 *
 * KOS defines these weak (0x8d000000 / 0x8e000000, kernel/stack.c). startup.S
 * uses arch_stack_16m as the initial r15 and as __arch_mem_top, so overriding
 * it sets the main stack base, the sbrk ceiling, and the 32 MB probe address.
 * With the defaults, a payload's stack would grow down through the loader's
 * heap and the probe would hit the loader's stack via the 0x8DFFFFFF mirror.
 *
 * Both are set equal so the probe always sees a "mirror" and picks the 16m
 * value: payloads get the same map on 16 MB and 32 MB units. The loader keeps
 * the defaults and reports 32 MB via POP_FLAG_32MB.
 *
 * This TU must be extracted from libpop.a for the override to apply; the
 * linker won't pull it in for a weak symbol, so pop_init() calls
 * pop_arch_anchor(). Keep them in the same file.
 */

#include "pop_abi.h"
#include <stdint.h>

uintptr_t arch_stack_16m = POP_PAYLOAD_TOP;
uintptr_t arch_stack_32m = POP_PAYLOAD_TOP;

/* Called by pop_init() only to force this object to be linked. */
void pop_arch_anchor(void) { }
