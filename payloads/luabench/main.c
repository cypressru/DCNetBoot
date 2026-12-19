/* payloads/luabench - Lua benchmarks on real SH-4 hardware.
 *
 * Measures raw VM throughput, table-heavy work, C<->Lua call cost, entity
 * update shapes (per-entity C call vs batched vs pure Lua), and GC step cost.
 * Results go to the UDP console.
 */

#include "pop.h"
#include "pop_wire.h"
#include "pop_trap.h"

#include <arch/arch.h>
#include <arch/timer.h>
#include <kos/dbgio.h>
#include <lua/lua.h>
#include <lua/lauxlib.h>
#include <lua/lualib.h>
#include <stdio.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

#ifndef POP_SERVER_IP
#define POP_SERVER_IP   0xC0A80164u   /* 192.168.1.100; standalone fallback */
#endif
#ifndef POP_LOG_PORT
#define POP_LOG_PORT    9081
#endif

static uint64_t now_ms(void) {
    return timer_ms_gettime64();
}

/* Trivial on purpose: times the boundary crossing, not the work. */
static int c_noop(lua_State *L) {
    lua_pushinteger(L, lua_tointeger(L, 1) + 1);
    return 1;
}

/* --- entity simulation, three ways ---
 *
 * A Lua->C crossing measured ~440 cycles, so crossing count matters more than
 * VM speed. Same per-entity work in each; only the number of crossings varies:
 *   fine-grained  one C call per entity per frame
 *   batched       one C call per frame; C walks the array
 *   pure Lua      no crossings
 */
#define ENT_MAX 4096

static struct { float x, y, vx, vy; int hp; } g_ent[ENT_MAX];

static void ent_reset(int n) {
    for(int i = 0; i < n && i < ENT_MAX; i++) {
        g_ent[i].x = (float)(i % 640);
        g_ent[i].y = (float)(i % 480);
        g_ent[i].vx = 1.0f;
        g_ent[i].vy = 0.5f;
        g_ent[i].hp = 100;
    }
}

static void ent_step_one(int i) {
    g_ent[i].x += g_ent[i].vx;
    g_ent[i].y += g_ent[i].vy;

    if(g_ent[i].x < 0.0f || g_ent[i].x > 640.0f) g_ent[i].vx = -g_ent[i].vx;
    if(g_ent[i].y < 0.0f || g_ent[i].y > 480.0f) g_ent[i].vy = -g_ent[i].vy;

    if(g_ent[i].hp < 100) g_ent[i].hp++;
}

/* One crossing per entity. */
static int c_ent_step(lua_State *L) {
    int i = (int)lua_tointeger(L, 1);

    if(i >= 0 && i < ENT_MAX)
        ent_step_one(i);

    return 0;
}

/* One crossing for the whole set. */
static int c_ent_step_all(lua_State *L) {
    int n = (int)lua_tointeger(L, 1);

    if(n > ENT_MAX)
        n = ENT_MAX;

    for(int i = 0; i < n; i++)
        ent_step_one(i);

    return 0;
}

static void run(lua_State *L, const char *label, const char *src,
                double ops_per_iter, long iters) {
    if(luaL_loadstring(L, src) != LUA_OK) {
        pop_wire_log("%-22s COMPILE ERROR: %s", label, lua_tostring(L, -1));
        lua_pop(L, 1);
        return;
    }

    lua_pushinteger(L, iters);

    uint64_t t0 = now_ms();
    int rc = lua_pcall(L, 1, 0, 0);
    uint64_t ms = now_ms() - t0;

    if(rc != LUA_OK) {
        pop_wire_log("%-22s RUNTIME ERROR: %s", label, lua_tostring(L, -1));
        lua_pop(L, 1);
        return;
    }

    if(ms == 0)
        ms = 1;   /* below timer resolution */

    double total = ops_per_iter * (double)iters;
    unsigned long per_sec = (unsigned long)(total / ((double)ms / 1000.0));

    pop_wire_log("%-22s %6lu ms  %8lu ops/sec  (%lu per 33ms frame)",
                 label, (unsigned long)ms, per_sec,
                 (unsigned long)(per_sec / 30));
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("luabench");

    uint32_t ip = POP_SERVER_IP;

    if(POP_RESIDENT->magic == POP_RESIDENT_MAGIC && POP_RESIDENT->server_ip)
        ip = POP_RESIDENT->server_ip;

    pop_trap_set_wire(ip, POP_LOG_PORT);
    pop_wire_init(ip, POP_LOG_PORT, "luabench");

    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR != POP_DCLOAD_MAGIC)
        pop_dev_select_fb();

    pop_init();

    pop_wire_log("=== Lua on SH-4: measuring before designing ===");
    pop_wire_log("lua %s, LUA_INTEGER=%u bytes, LUA_NUMBER=%u bytes",
                 LUA_RELEASE, (unsigned)sizeof(lua_Integer),
                 (unsigned)sizeof(lua_Number));

    lua_State *L = luaL_newstate();

    if(!L) {
        pop_wire_log("luaL_newstate FAILED -- out of memory?");
        pop_return_to_loader(1);
    }

    luaL_openlibs(L);

    lua_pushcfunction(L, c_noop);
    lua_setglobal(L, "cnoop");
    lua_pushcfunction(L, c_ent_step);
    lua_setglobal(L, "ent_step");
    lua_pushcfunction(L, c_ent_step_all);
    lua_setglobal(L, "ent_step_all");

    /* 1. Raw VM throughput: ~4 VM instructions per iteration (loop test, add,
     *    multiply, store). */
    run(L, "arithmetic loop",
        "local n = ...\n"
        "local s = 0\n"
        "for i = 1, n do s = s + i * 2 end\n"
        "return s\n", 4.0, 200000);

    /* 2. Table field reads/writes, closer to real gameplay code. */
    run(L, "table field update",
        "local n = ...\n"
        "local e = { x = 0, y = 0, hp = 100, state = 1 }\n"
        "for i = 1, n do\n"
        "  e.x = e.x + 1\n"
        "  e.y = e.y + e.x\n"
        "  if e.hp < 50 then e.state = 2 end\n"
        "end\n", 6.0, 100000);

    /* 3. Lua -> C call cost. */
    run(L, "lua -> C call",
        "local n = ...\n"
        "local f = cnoop\n"
        "local v = 0\n"
        "for i = 1, n do v = f(v) end\n", 1.0, 100000);

    /* 4. Method dispatch through a metatable. */
    run(L, "method dispatch",
        "local n = ...\n"
        "local mt = {}\n"
        "mt.__index = mt\n"
        "function mt:tick() self.x = self.x + 1 end\n"
        "local e = setmetatable({x=0}, mt)\n"
        "for i = 1, n do e:tick() end\n", 3.0, 100000);

    /* --- entity shapes, reported as entities per 33 ms frame --- */
    pop_wire_log("--- entity ticks per 33ms frame (same work, different shapes) ---");

    ent_reset(ENT_MAX);

    struct { const char *label; const char *src; } shapes[] = {
        { "fine-grained C call",
          "local n = ...\n"
          "local f = ent_step\n"
          "for frame = 1, 60 do\n"
          "  for i = 0, n - 1 do f(i) end\n"
          "end\n" },
        { "batched C call",
          "local n = ...\n"
          "local f = ent_step_all\n"
          "for frame = 1, 60 do f(n) end\n" },
        { "pure Lua tables",
          "local n = ...\n"
          "local e = {}\n"
          "for i = 1, n do e[i] = {x=i%640, y=i%480, vx=1.0, vy=0.5, hp=100} end\n"
          "for frame = 1, 60 do\n"
          "  for i = 1, n do\n"
          "    local t = e[i]\n"
          "    t.x = t.x + t.vx\n"
          "    t.y = t.y + t.vy\n"
          "    if t.x < 0 or t.x > 640 then t.vx = -t.vx end\n"
          "    if t.y < 0 or t.y > 480 then t.vy = -t.vy end\n"
          "    if t.hp < 100 then t.hp = t.hp + 1 end\n"
          "  end\n"
          "end\n" },
    };

    const int ENTS = 1000;

    for(unsigned k = 0; k < sizeof shapes / sizeof shapes[0]; k++) {
        if(luaL_loadstring(L, shapes[k].src) != LUA_OK) {
            pop_wire_log("%-22s COMPILE ERROR: %s", shapes[k].label,
                         lua_tostring(L, -1));
            lua_pop(L, 1);
            continue;
        }

        lua_pushinteger(L, ENTS);

        uint64_t t0 = now_ms();
        int rc = lua_pcall(L, 1, 0, 0);
        uint64_t ms = now_ms() - t0;

        if(rc != LUA_OK) {
            pop_wire_log("%-22s ERROR: %s", shapes[k].label, lua_tostring(L, -1));
            lua_pop(L, 1);
            continue;
        }

        if(ms == 0)
            ms = 1;

        /* 60 simulated frames of ENTS entities. */
        double ent_per_ms = (double)(60 * ENTS) / (double)ms;

        pop_wire_log("%-22s %5lu ms for 60 frames x %d  ->  %lu entities/frame",
                     shapes[k].label, (unsigned long)ms, ENTS,
                     (unsigned long)(ent_per_ms * 33.0));
    }

    /* 5. Cost of a manual GC step with garbage to collect, for sizing a fixed
     *    per-frame GC budget instead of letting the collector self-schedule. */
    lua_gc(L, LUA_GCCOLLECT);

    if(luaL_dostring(L,
        "garbage = {}\n"
        "for i = 1, 20000 do garbage[i] = { id = i, name = 'e' .. i } end\n"
        "garbage = nil\n") != LUA_OK) {
        pop_wire_log("gc setup failed: %s", lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    uint64_t t0 = now_ms();
    int steps = 0;

    while(lua_gc(L, LUA_GCSTEP, 1) == 0 && steps < 10000)
        steps++;

    uint64_t gc_ms = now_ms() - t0;

    pop_wire_log("%-22s %6lu ms over %d steps (%lu us/step)",
                 "gc: collect 20k objs", (unsigned long)gc_ms, steps,
                 steps ? (unsigned long)(gc_ms * 1000 / (unsigned)steps) : 0);

    /* VM footprint matters on a 16 MB console. */
    int kb = lua_gc(L, LUA_GCCOUNT);
    pop_wire_log("lua heap after run: %d KB", kb);

    lua_close(L);

    pop_wire_log("=== done ===");
    pop_return_to_loader(0);
}
