/* payloads/launcher - title-selection frontend.
 *
 * Grid of titles from the server catalogue with cover art from the asset store;
 * d-pad to move, A to launch. An ordinary payload, so it updates from the
 * server like any game.
 *
 * It can't load a game itself: it lives at 0x8C010000, where the game goes.
 * Instead it writes the chosen asset ids into the resident block and returns
 * to the loader, which fetches, verifies and runs the game, then comes back.
 */

#include "pop.h"
#include "pop_wire.h"
#include "pop_trap.h"
#include "pop_asset.h"
#include "pop_catalogue.h"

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

#define COVER_EDGE  256
#define COVER_BYTES (2048 + (COVER_EDGE / 2) * (COVER_EDGE / 2))

#define COLS 3
#define ROWS 2
#define VISIBLE (COLS * ROWS)

#define Z_BG      1.0f
#define Z_CARD    2.0f
#define Z_SEL     3.0f

static pop_catalogue_t g_cat;
static pvr_ptr_t g_cover[VISIBLE];
static int       g_cover_ok[VISIBLE];
static int       g_sel;
static int       g_page;

static uint32_t g_server_ip = POP_SERVER_IP;
static uint16_t g_server_port = POP_SERVER_PORT;

/* --- drawing -------------------------------------------------------------- */

static void quad(float x, float y, float w, float h, uint32_t argb, float z) {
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

static void textured(pvr_ptr_t tex, float x, float y, float w, float h, float z) {
    pvr_poly_cxt_t cxt;
    pvr_poly_hdr_t hdr;

    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY,
                     PVR_TXRFMT_RGB565 | PVR_TXRFMT_VQ_ENABLE | PVR_TXRFMT_TWIDDLED,
                     COVER_EDGE, COVER_EDGE, tex, PVR_FILTER_BILINEAR);
    pvr_poly_compile(&hdr, &cxt);
    pvr_prim(&hdr, sizeof hdr);

    pvr_vertex_t v = { .flags = PVR_CMD_VERTEX, .z = z,
                       .argb = 0xFFFFFFFF, .oargb = 0 };

    v.x = x;     v.y = y + h; v.u = 0.0f; v.v = 1.0f; pvr_prim(&v, sizeof v);
    v.x = x;     v.y = y;     v.u = 0.0f; v.v = 0.0f; pvr_prim(&v, sizeof v);
    v.x = x + w; v.y = y + h; v.u = 1.0f; v.v = 1.0f; pvr_prim(&v, sizeof v);
    v.flags = PVR_CMD_VERTEX_EOL;
    v.x = x + w; v.y = y;     v.u = 1.0f; v.v = 0.0f; pvr_prim(&v, sizeof v);
}

/* --- cover art ------------------------------------------------------------ */

static void load_page(int page) {
    pop_asset_id_t want[VISIBLE];
    uint32_t bytes = 0;
    int n = 0;

    for(int i = 0; i < VISIBLE; i++) {
        g_cover_ok[i] = 0;

        uint32_t idx = (uint32_t)(page * VISIBLE + i);

        if(idx < g_cat.count && g_cat.titles[idx].has_cover) {
            want[n++] = g_cat.titles[idx].cover;
            bytes += g_cat.titles[idx].cover_bytes;
        }
    }

    /* Covers are per-page; free the previous page's. */
    pop_asset_arena_reset();
    pop_asset_expect_bytes(bytes);
    pop_asset_prefetch_many(want, (size_t)n);

    /* Keep drawing while covers arrive; give up after ~600 frames and show
     * placeholders for whatever is missing. */
    uint32_t spins = 0;

    while(!pop_asset_ready_all(want, (size_t)n) && spins < 600) {
        pvr_wait_ready();
        pvr_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);
        quad(0, 0, 640, 480, 0xFF101018, Z_BG);
        pvr_list_finish();
        pvr_scene_finish();
        bfont_draw_str(vram_s + 640 * 230 + 250, 640, 0, "loading covers");
        spins++;
    }

    for(int i = 0; i < VISIBLE; i++) {
        uint32_t idx = (uint32_t)(page * VISIBLE + i);

        if(idx >= g_cat.count || !g_cat.titles[idx].has_cover)
            continue;

        size_t len = 0;
        const void *data = pop_asset_get(g_cat.titles[idx].cover, &len);

        if(!data || len > COVER_BYTES)
            continue;

        pvr_txr_load(data, g_cover[i], len);
        g_cover_ok[i] = 1;
    }

    g_page = page;
}

/* --- launching ------------------------------------------------------------ */

static void launch(const pop_title_t *t) {
    if(!t->has_payload) {
        pop_wire_log("'%s' has no runnable payload", t->slug);
        return;
    }

    volatile pop_resident_t *r = POP_RESIDENT;

    memcpy((void *)r->next_payload, t->payload.b, 16);
    r->next_payload_bytes = t->payload_bytes;

    if(t->content_bytes) {
        memcpy((void *)r->next_content, t->content.b, 16);
        r->next_content_bytes = t->content_bytes;
    }

    pop_wire_log("launching '%s' (%s, %lu bytes)", t->name,
                 t->engine[0] ? t->engine : "standalone",
                 (unsigned long)t->payload_bytes);

    pop_return_to_loader(0);
}

/* --- main ----------------------------------------------------------------- */

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("launcher");

    if(POP_RESIDENT->magic == POP_RESIDENT_MAGIC && POP_RESIDENT->server_ip) {
        g_server_ip = POP_RESIDENT->server_ip;
        g_server_port = POP_RESIDENT->server_port;
    }

    pop_trap_set_wire(g_server_ip, POP_LOG_PORT);
    pop_wire_init(g_server_ip, POP_LOG_PORT, "launcher");

    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR != POP_DCLOAD_MAGIC)
        pop_dev_select_fb();

    pop_init();

    /* Clear any previous selection, or returning would relaunch it forever. */
    volatile pop_resident_t *r = POP_RESIDENT;
    memset((void *)r->next_payload, 0, 16);
    r->next_payload_bytes = 0;
    memset((void *)r->next_content, 0, 16);
    r->next_content_bytes = 0;

    pop_wire_log("=== DCNetBoot launcher ===");

    pvr_init_defaults();

    for(int i = 0; i < VISIBLE; i++)
        g_cover[i] = pvr_mem_malloc(COVER_BYTES);

    pop_asset_config_t cfg = {
        .pack_path   = "/cd/CONTENT.PAK",
        .server_ip   = g_server_ip,
        .server_port = g_server_port,
        .arena_bytes = 4 * 1024 * 1024,
        .max_entries = 256,
    };

    if(pop_asset_init(&cfg) != 0) {
        pop_wire_log("asset store failed to start");
        pop_return_to_loader(1);
    }

    if(pop_catalogue_fetch(g_server_ip, g_server_port, "/catalogue", &g_cat) <= 0) {
        pop_wire_log("no catalogue; nothing to show");
        pop_return_to_loader(1);
    }

    for(uint32_t i = 0; i < g_cat.count; i++)
        pop_wire_log("  %lu: %-24s %s", (unsigned long)i, g_cat.titles[i].name,
                     g_cat.titles[i].engine[0] ? g_cat.titles[i].engine
                                               : "standalone");

    load_page(0);

    int prev = 0;

    for(;;) {
        maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
        int buttons = 0;

        if(pad) {
            cont_state_t *st = maple_dev_status(pad);
            if(st)
                buttons = st->buttons;
        }

        int pressed = buttons & ~prev;
        prev = buttons;

        int total = (int)g_cat.count;

        if(pressed & CONT_DPAD_RIGHT) g_sel++;
        if(pressed & CONT_DPAD_LEFT)  g_sel--;
        if(pressed & CONT_DPAD_DOWN)  g_sel += COLS;
        if(pressed & CONT_DPAD_UP)    g_sel -= COLS;

        if(g_sel < 0) g_sel = 0;
        if(g_sel >= total) g_sel = total - 1;

        int page = g_sel / VISIBLE;

        if(page != g_page)
            load_page(page);

        if((pressed & CONT_A) && g_sel < total)
            launch(&g_cat.titles[g_sel]);

        pvr_wait_ready();
        pvr_scene_begin();
        pvr_list_begin(PVR_LIST_OP_POLY);

        quad(0, 0, 640, 480, 0xFF14141C, Z_BG);

        for(int i = 0; i < VISIBLE; i++) {
            int idx = g_page * VISIBLE + i;

            if(idx >= total)
                break;

            float x = 24.0f + (float)(i % COLS) * 200.0f;
            float y = 70.0f + (float)(i / COLS) * 180.0f;

            if(idx == g_sel)
                quad(x - 6, y - 6, 188, 152, 0xFF40C0FF, Z_CARD);

            if(g_cover_ok[i])
                textured(g_cover[i], x, y, 176, 140, Z_SEL);
            else
                quad(x, y, 176, 140, 0xFF303040, Z_SEL);
        }

        pvr_list_finish();
        pvr_scene_finish();

        char line[128];
        snprintf(line, sizeof line, "DCNETBOOT   %d titles", total);
        bfont_draw_str(vram_s + 640 * 12 + 20, 640, 0, line);

        if(g_sel < total) {
            snprintf(line, sizeof line, "%s", g_cat.titles[g_sel].name);
            bfont_draw_str(vram_s + 640 * 430 + 20, 640, 0, line);
            snprintf(line, sizeof line, "A: play    %s",
                     g_cat.titles[g_sel].engine[0] ? g_cat.titles[g_sel].engine
                                                   : "standalone");
            bfont_draw_str(vram_s + 640 * 452 + 20, 640, 0, line);
        }
    }
}
