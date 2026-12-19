/* payloads/rooms - asset store test game.
 *
 * Rooms of textures (defined by a server-side Lua script), walked with the
 * d-pad. Exercises arena reset between rooms, prefetch overlapping rendering,
 * and disc vs network backends in one session. The on-screen readout shows
 * which backend served each asset, since the store hides that from callers.
 */

#include "pop.h"
#include "pop_asset.h"
#include "pop_wire.h"
#include "pop_trap.h"
#include "pop_rooms.h"
#include "pop_script.h"

#include <arch/arch.h>
#include <dc/pvr.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/video.h>
#include <dc/biosfont.h>
#include <kos/dbgio.h>
#include <stdio.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

#ifndef POP_SERVER_IP
#define POP_SERVER_IP   0xC0A80164u   /* 192.168.1.100; standalone fallback */
#endif
#ifndef POP_SERVER_PORT
#define POP_SERVER_PORT 9080
#endif
#ifndef POP_LOG_PORT
#define POP_LOG_PORT    9081
#endif

static pop_roomset_t g_set;
static pop_script_t *g_script;

/* Draw layers. KOS polygon contexts default to PVR_DEPTHCMP_GREATER with depth
 * writes on, so a poly at the same z as what's already drawn is dropped. Each
 * layer needs a strictly higher z. */
#define Z_BACKGROUND 1.0f
#define Z_CONTENT    2.0f
#define Z_OVERLAY    3.0f

#define TEX_EDGE 512

/* VQ texture = 2048-byte codebook + one index byte per 2x2 texel block.
 * Don't forget the codebook: edge*edge/4 alone overruns into the next texture. */
#define VQ_CODEBOOK_BYTES 2048
#define TEX_VQ_BYTES      (VQ_CODEBOOK_BYTES + (TEX_EDGE / 2) * (TEX_EDGE / 2))

/* One VRAM texture per slot, allocated once and re-uploaded per room; per-room
 * allocation would fragment VRAM (no compaction). */
#define SLOTS 4

static pvr_ptr_t g_tex[SLOTS];
static int       g_tex_valid[SLOTS];

static int g_room = 0;

/* --- drawing -------------------------------------------------------------- */

static void draw_textured_quad(pvr_ptr_t tex, float x, float y, float w, float h) {
    pvr_poly_cxt_t cxt;
    pvr_poly_hdr_t hdr;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_VQ_ENABLE
                     | PVR_TXRFMT_TWIDDLED, TEX_EDGE, TEX_EDGE, tex, PVR_FILTER_BILINEAR);
    pvr_poly_compile(&hdr, &cxt);
    pvr_prim(&hdr, sizeof hdr);

    pvr_vertex_t v = {
        .flags = PVR_CMD_VERTEX, .z = Z_CONTENT,
        .argb = 0xFFFFFFFF, .oargb = 0,
    };

    v.x = x;     v.y = y + h; v.u = 0.0f; v.v = 1.0f; pvr_prim(&v, sizeof v);
    v.x = x;     v.y = y;     v.u = 0.0f; v.v = 0.0f; pvr_prim(&v, sizeof v);
    v.x = x + w; v.y = y + h; v.u = 1.0f; v.v = 1.0f; pvr_prim(&v, sizeof v);
    v.flags = PVR_CMD_VERTEX_EOL;
    v.x = x + w; v.y = y;     v.u = 1.0f; v.v = 0.0f; pvr_prim(&v, sizeof v);
}

static void draw_untextured_quad(float x, float y, float w, float h, uint32_t argb,
                                 float z) {
    pvr_poly_cxt_t cxt;
    pvr_poly_hdr_t hdr;

    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    pvr_poly_compile(&hdr, &cxt);
    pvr_prim(&hdr, sizeof hdr);

    pvr_vertex_t v = { .flags = PVR_CMD_VERTEX, .z = z, .argb = argb, .oargb = 0 };

    v.x = x;     v.y = y + h; pvr_prim(&v, sizeof v);
    v.x = x;     v.y = y;     pvr_prim(&v, sizeof v);
    v.x = x + w; v.y = y + h; pvr_prim(&v, sizeof v);
    v.flags = PVR_CMD_VERTEX_EOL;
    v.x = x + w; v.y = y;     pvr_prim(&v, sizeof v);
}

/* --- room loading --------------------------------------------------------- */

static void upload_room(const pop_room_t *r) {
    for(int i = 0; i < SLOTS; i++)
        g_tex_valid[i] = 0;

    for(int i = 0; i < (int)r->count && i < SLOTS; i++) {
        size_t len = 0;
        const void *data = pop_asset_get(r->ids[i], &len);

        if(!data)
            continue;   /* failed to load; the slot stays blank */

        /* Raw texture data: pop-assets strips the PVRT header at build time,
         * so the pointer keeps the arena's 32-byte alignment. Skipping a header
         * here instead would leave it 16-byte aligned and upload garbage. */
        const void *tex = data;
        size_t tex_len = len;

        /* Refuse rather than overrun: nothing bounds-checks VRAM, and an
         * oversized upload silently trashes neighbouring textures. */
        if(tex_len > TEX_VQ_BYTES) {
            pop_wire_log("  slot %d REJECTED: %lu bytes exceeds %lu of VRAM",
                            i, (unsigned long)tex_len, (unsigned long)TEX_VQ_BYTES);
            continue;
        }

        pvr_txr_load(tex, g_tex[i], tex_len);
        g_tex_valid[i] = 1;

        char hex[33];
        pop_asset_id_format(r->ids[i], hex);
        pop_wire_log("  slot %d %s  %-4s  %lums  %luB", i, hex,
                        pop_asset_src_name(pop_asset_source(r->ids[i])),
                        (unsigned long)pop_asset_load_ms(r->ids[i]),
                        (unsigned long)len);
    }
}

/* One frame of the loading screen. The store doesn't block, so the game keeps
 * drawing while assets arrive. */
static void draw_loading(const pop_room_t *r) {
    pop_asset_progress_t p;
    pop_asset_progress(&p);

    float frac = p.bytes_total ? (float)p.bytes_done / (float)p.bytes_total : 0.0f;

    if(frac > 1.0f)
        frac = 1.0f;

    pvr_wait_ready();
    pvr_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);

    draw_untextured_quad(0, 0, 640, 480, 0xFF101018, Z_BACKGROUND);
    draw_untextured_quad(120, 300, 400, 24, 0xFF303040, Z_CONTENT);
    draw_untextured_quad(122, 302, 396.0f * frac, 20, 0xFF40C0FF, Z_OVERLAY);

    pvr_list_finish();
    pvr_scene_finish();

    char line[96];
    snprintf(line, sizeof line, "Loading %s  %lu/%lu  %luK/%luK",
             r->title, (unsigned long)p.done, (unsigned long)p.total,
             (unsigned long)(p.bytes_done / 1024),
             (unsigned long)(p.bytes_total / 1024));
    bfont_draw_str(vram_s + 640 * 260 + 120, 640, 0, line);
}

static void enter_room(int idx) {
    const pop_room_t *r = &g_set.rooms[idx];

    pop_wire_log("=== entering room %d: %s (%lu bytes) ===",
                    idx, r->title, (unsigned long)r->bytes);

    /* Invalidates every asset pointer from the previous room. */
    pop_asset_arena_reset();
    pop_asset_expect_bytes(r->bytes);
    pop_asset_prefetch_many(r->ids, (size_t)r->count);

    while(!pop_asset_ready_all(r->ids, (size_t)r->count))
        draw_loading(r);

    upload_room(r);
    g_room = idx;

    size_t used, cap;
    pop_asset_arena_usage(&used, &cap);
    pop_wire_log("room %d ready; arena %luK/%luK, generation %lu",
                    idx, (unsigned long)(used / 1024), (unsigned long)(cap / 1024),
                    (unsigned long)pop_asset_generation());
}

/* --- main ----------------------------------------------------------------- */

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("rooms");

    /* Prefer the loader's server address over the compiled-in default. */
    uint32_t server_ip = POP_SERVER_IP;
    uint16_t server_port = POP_SERVER_PORT;

    if(POP_RESIDENT->magic == POP_RESIDENT_MAGIC && POP_RESIDENT->server_ip) {
        server_ip = POP_RESIDENT->server_ip;
        server_port = POP_RESIDENT->server_port;
    }

    pop_trap_set_wire(server_ip, POP_LOG_PORT);
    pop_wire_init(server_ip, POP_LOG_PORT, "rooms");

    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR != POP_DCLOAD_MAGIC) {
        pop_dev_select_fb();
    }

    pop_wire_log("room explorer starting");
    pop_init();

    pvr_init_defaults();

    for(int i = 0; i < SLOTS; i++) {
        g_tex[i] = pvr_mem_malloc(TEX_VQ_BYTES);

        if(!g_tex[i])
            pop_wire_log("VRAM alloc FAILED for slot %d", i);
    }

    pop_wire_log("vram: %lu bytes free after %d slot allocations",
                    (unsigned long)pvr_mem_available(), SLOTS);

    pop_asset_config_t cfg = {
        .pack_path   = "/cd/CONTENT.PAK",
        .server_ip   = server_ip,
        .server_port = server_port,
        .arena_bytes = 4 * 1024 * 1024,
        .max_entries = 256,
    };

    if(pop_asset_init(&cfg) != 0) {
        pop_wire_log("asset store failed to initialise");
        pop_return_to_loader(1);
    }

    /* Room definitions come from the server; no built-in fallback, so a
     * missing server fails loudly instead of showing stale content. */
    g_script = pop_script_new();

    if(!g_script) {
        pop_wire_log("script VM would not start");
        pop_return_to_loader(1);
    }

    if(pop_rooms_fetch_script(server_ip, server_port, "/rooms.lua",
                              g_script, &g_set) <= 0) {
        pop_wire_log("no rooms available; returning to loader");
        pop_return_to_loader(1);
    }

    pop_wire_log("script VM up, %lu KB", (unsigned long)pop_script_mem_kb(g_script));

    for(uint32_t i = 0; i < g_set.count; i++)
        pop_wire_log("  room %lu: %s, %lu assets, %lu bytes",
                     (unsigned long)i, g_set.rooms[i].title,
                     (unsigned long)g_set.rooms[i].count,
                     (unsigned long)g_set.rooms[i].bytes);

    enter_room(0);

    int prev_buttons = 0;

    for(;;) {
        maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        int buttons = 0;

        if(pad) {
            cont_state_t *st = maple_dev_status(pad);
            if(st)
                buttons = st->buttons;
        }

        int pressed = buttons & ~prev_buttons;
        prev_buttons = buttons;

        if(pressed & CONT_DPAD_RIGHT)
            enter_room((g_room + 1) % (int)g_set.count);
        else if(pressed & CONT_DPAD_LEFT)
            enter_room((g_room + (int)g_set.count - 1) % (int)g_set.count);
        else if(pressed & CONT_START)
            break;

        const pop_room_t *r = &g_set.rooms[g_room];

        pvr_wait_ready();
        pvr_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);

        draw_untextured_quad(0, 0, 640, 480,
                             0xFF000000 | ((uint32_t)r->tint.r << 16)
                             | ((uint32_t)r->tint.g << 8) | r->tint.b,
                             Z_BACKGROUND);

        /* 2x2 grid on a 640x480 frame. */
        for(int i = 0; i < SLOTS && i < (int)r->count; i++) {
            if(!g_tex_valid[i])
                continue;

            float x = 40.0f + (i % 2) * 300.0f;
            float y = 60.0f + (i / 2) * 200.0f;
            draw_textured_quad(g_tex[i], x, y, 260, 180);
        }


        pvr_list_finish();
        pvr_scene_finish();

        /* Fixed GC slice per frame: ~0.6 us/step, so ~60 us of a 33 ms frame.
         * The collector is otherwise stopped, avoiding multi-ms spikes. */
        pop_script_gc_step(g_script, 100);

        char line[128];
        snprintf(line, sizeof line, "%s  (%d/%d)  d-pad: move  start: exit",
                 r->title, g_room + 1, (int)g_set.count);
        bfont_draw_str(vram_s + 640 * 8 + 16, 640, 0, line);

        /* Which backend served each slot. */
        for(int i = 0; i < SLOTS && i < (int)r->count; i++) {
            snprintf(line, sizeof line, "%d:%-4s %3lums", i,
                     pop_asset_src_name(pop_asset_source(r->ids[i])),
                     (unsigned long)pop_asset_load_ms(r->ids[i]));
            bfont_draw_str(vram_s + 640 * (440 + i * 12) + 16, 640, 0, line);
        }
    }

    pop_wire_log("room explorer exiting");
    pop_script_free(g_script);
    pop_asset_shutdown();
    pop_return_to_loader(0);
}
