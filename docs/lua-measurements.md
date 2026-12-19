# Lua on the SH-4

Measured with `payloads/luabench` on a retail Dreamcast: KallistiOS, Lua 5.5.0
from kos-ports built with `LUA_32BITS` (4-byte integers and floats).

| workload               | throughput      | per 33 ms frame |
|------------------------|-----------------|-----------------|
| arithmetic on locals   | 5,633,802 ops/s | 187,793         |
| table field update     | 1,648,351 ops/s | 54,945          |
| method dispatch        |   588,235 ops/s | 19,607          |
| Lua -> C call          |   456,621 /s    | 15,220 (~2.2 us each) |

A fresh VM with a few tables loaded uses about 14 KB.

## Binding shape

The same per-entity work, three ways:

| binding                             | entities per 33 ms frame |
|-------------------------------------|--------------------------|
| one C call per frame (batched)      | 165,000                  |
| one C call per entity               | 17,837                   |
| pure Lua, no C calls                | 3,639                    |

- Batching makes the boundary cost irrelevant.
- Pure Lua is the slowest shape, 45x behind batched C and 5x behind even a
  per-entity binding. Keep data and hot loops in C; let script decide.
- Gameplay code is table- and method-shaped, so budget ~55k table operations
  or ~20k method calls per frame, not the arithmetic figure.
- A C call costs ~440 cycles round trip, which is why `common/pop_script.h`
  is deliberately coarse.
- One GC step costs ~0.6 us, so a fixed per-frame step budget is cheap.

## Caveats

- The GC figure is per step; a full collection was not timed.
- All workloads are synthetic.
- Run-to-run variance was 10-20% on the smaller workloads.
