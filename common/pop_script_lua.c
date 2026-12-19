/* pop_script_lua.c - Lua 5.5 implementation of pop_script.h.
 *
 * The only file that knows about Lua. Uses the kos-ports build with
 * LUA_32BITS (32-bit ints, single floats): the SH-4 FPU is slow at double.
 */

#include "pop_script.h"
#include "pop_wire.h"

#include <lua/lua.h>
#include <lua/lauxlib.h>
#include <lua/lualib.h>

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct pop_script {
    lua_State *L;
    char       error[192];
};

/* Lua -> native trampoline. fn, state and userdata ride as upvalues. */
static int native_trampoline(lua_State *L) {
    pop_script_fn_t fn = (pop_script_fn_t)lua_touserdata(L, lua_upvalueindex(1));
    pop_script_t *s     = (pop_script_t *)lua_touserdata(L, lua_upvalueindex(2));
    void *user          = lua_touserdata(L, lua_upvalueindex(3));

    return fn(s, user);
}

pop_script_t *pop_script_new(void) {
    pop_script_t *s = calloc(1, sizeof *s);

    if(!s)
        return NULL;

    s->L = luaL_newstate();

    if(!s->L) {
        free(s);
        return NULL;
    }

    /* Base, table, string, math and utf8 only: no io, os, package or debug,
     * and no loading code from files. */
    static const luaL_Reg libs[] = {
        { LUA_GNAME,       luaopen_base },
        { LUA_TABLIBNAME,  luaopen_table },
        { LUA_STRLIBNAME,  luaopen_string },
        { LUA_MATHLIBNAME, luaopen_math },
        { LUA_UTF8LIBNAME, luaopen_utf8 },
    };

    for(size_t i = 0; i < sizeof libs / sizeof libs[0]; i++) {
        luaL_requiref(s->L, libs[i].name, libs[i].func, 1);
        lua_pop(s->L, 1);
    }

    lua_pushnil(s->L);
    lua_setglobal(s->L, "dofile");
    lua_pushnil(s->L);
    lua_setglobal(s->L, "loadfile");
    snprintf(s->error, sizeof s->error, "no error");

    /* Stop automatic GC; the default incremental mode causes 5-20 ms spikes.
     * Collection is driven by pop_script_gc_step. */
    lua_gc(s->L, LUA_GCSTOP);

    return s;
}

void pop_script_free(pop_script_t *s) {
    if(!s)
        return;

    if(s->L)
        lua_close(s->L);

    free(s);
}

const char *pop_script_error(const pop_script_t *s) {
    return s ? s->error : "no script state";
}

static void capture_error(pop_script_t *s) {
    const char *m = lua_tostring(s->L, -1);
    snprintf(s->error, sizeof s->error, "%s", m ? m : "(unknown)");
    lua_pop(s->L, 1);
}

int pop_script_run(pop_script_t *s, const char *src, size_t len,
                   const char *name) {
    if(luaL_loadbuffer(s->L, src, len, name ? name : "=chunk") != LUA_OK) {
        capture_error(s);
        return -1;
    }

    if(lua_pcall(s->L, 0, 0, 0) != LUA_OK) {
        capture_error(s);
        return -1;
    }

    return 0;
}

void pop_script_register(pop_script_t *s, const char *name,
                         pop_script_fn_t fn, void *user) {
    lua_pushlightuserdata(s->L, (void *)fn);
    lua_pushlightuserdata(s->L, s);
    lua_pushlightuserdata(s->L, user);
    lua_pushcclosure(s->L, native_trampoline, 3);
    lua_setglobal(s->L, name);
}

bool pop_script_has(pop_script_t *s, const char *fn) {
    lua_getglobal(s->L, fn);
    bool ok = lua_isfunction(s->L, -1);
    lua_pop(s->L, 1);
    return ok;
}

int pop_script_call(pop_script_t *s, const char *fn, const char *sig, ...) {
    lua_getglobal(s->L, fn);

    if(!lua_isfunction(s->L, -1)) {
        lua_pop(s->L, 1);
        snprintf(s->error, sizeof s->error, "no such function: %s", fn);
        return -1;
    }

    int argc = 0;
    va_list ap;
    va_start(ap, sig);

    for(const char *p = sig ? sig : ""; *p; p++) {
        switch(*p) {
            case 'i': lua_pushinteger(s->L, (lua_Integer)va_arg(ap, int)); break;
            case 'n': lua_pushnumber(s->L, (lua_Number)va_arg(ap, double)); break;
            case 's': lua_pushstring(s->L, va_arg(ap, const char *)); break;
            default:
                va_end(ap);
                lua_pop(s->L, 1 + argc);
                snprintf(s->error, sizeof s->error, "bad signature '%c'", *p);
                return -1;
        }
        argc++;
    }

    va_end(ap);

    if(lua_pcall(s->L, argc, 0, 0) != LUA_OK) {
        capture_error(s);
        return -1;
    }

    return 0;
}

/* --- argument access ------------------------------------------------------ */

int pop_script_argc(pop_script_t *s) {
    return lua_gettop(s->L);
}

int64_t pop_script_arg_int(pop_script_t *s, int idx) {
    return (int64_t)lua_tointeger(s->L, idx);
}

double pop_script_arg_num(pop_script_t *s, int idx) {
    return (double)lua_tonumber(s->L, idx);
}

const char *pop_script_arg_str(pop_script_t *s, int idx) {
    const char *v = lua_tostring(s->L, idx);
    return v ? v : "";
}

int pop_script_arg_len(pop_script_t *s, int idx) {
    if(!lua_istable(s->L, idx))
        return 0;

    return (int)lua_rawlen(s->L, idx);
}

const char *pop_script_arg_item_str(pop_script_t *s, int idx, int i) {
    if(!lua_istable(s->L, idx))
        return NULL;

    lua_rawgeti(s->L, idx, i);
    const char *v = lua_tostring(s->L, -1);

    /* After the pop, `v` is unanchored. It survives only because automatic GC
     * is stopped and callers copy it immediately. */
    lua_pop(s->L, 1);
    return v;
}

void pop_script_push_int(pop_script_t *s, int64_t v) {
    lua_pushinteger(s->L, (lua_Integer)v);
}

void pop_script_push_str(pop_script_t *s, const char *v) {
    lua_pushstring(s->L, v ? v : "");
}

/* --- housekeeping --------------------------------------------------------- */

void pop_script_gc_step(pop_script_t *s, int steps) {
    for(int i = 0; i < steps; i++) {
        if(lua_gc(s->L, LUA_GCSTEP, 1) != 0)
            break;      /* cycle finished; nothing more to do this frame */
    }
}

size_t pop_script_mem_kb(pop_script_t *s) {
    return (size_t)lua_gc(s->L, LUA_GCCOUNT);
}
