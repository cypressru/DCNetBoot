/* pop_rooms.h - room definitions fetched at runtime.
 *
 * Rooms come from a server document (or a room script), so adding or editing
 * a room needs no rebuild. Line-oriented, parsed with no heap:
 *
 *   room <title>
 *   tint <r> <g> <b>
 *   asset <32-hex id> <bytes>
 *   asset <32-hex id> <bytes>
 *   room <next title>
 *   ...
 *
 * Unknown lines are ignored so the server can add fields older payloads
 * don't know about.
 */

#ifndef POP_ROOMS_H
#define POP_ROOMS_H

#include "pop_asset.h"

typedef struct pop_script pop_script_t;

#define POP_ROOM_MAX_ASSETS 8
#define POP_ROOM_MAX        32
#define POP_ROOM_TITLE_MAX  32

typedef struct {
    char           title[POP_ROOM_TITLE_MAX];
    pop_asset_id_t ids[POP_ROOM_MAX_ASSETS];
    uint32_t       count;
    uint32_t       bytes;                    /* denominator for a loading bar */
    struct { uint8_t r, g, b; } tint;
} pop_room_t;

typedef struct {
    pop_room_t rooms[POP_ROOM_MAX];
    uint32_t   count;
} pop_roomset_t;

/* Parse a room document. Returns the number of rooms, or -1.
 * `text` need not be NUL-terminated; malformed lines are skipped. */
int pop_rooms_parse(const char *text, size_t len, pop_roomset_t *out);

/* Fetch and parse in one step. Returns rooms parsed, or -1. */
int pop_rooms_fetch(uint32_t server_ip, uint16_t port, const char *path,
                    pop_roomset_t *out);

/* Run a room script that calls room(title, r, g, b, {ids}). Returns rooms
 * declared, or -1. One script->C crossing per room; the asset list is read
 * from the table on the C side. */
int pop_rooms_run_script(pop_script_t *s, const char *src, size_t len,
                         pop_roomset_t *out);

int pop_rooms_fetch_script(uint32_t server_ip, uint16_t port, const char *path,
                           pop_script_t *s, pop_roomset_t *out);

#endif /* POP_ROOMS_H */
