/* pop_rooms.c - room document parser and room-script binding. */

#include "pop_rooms.h"
#include "pop_http.h"
#include "pop_wire.h"
#include "pop_script.h"
#include "pop_signed.h"
#include "pop_rootkey.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

/* Buffer is not NUL-terminated. */
static size_t line_end(const char *t, size_t len, size_t from) {
    for(size_t i = from; i < len; i++) {
        if(t[i] == '\n')
            return i;
    }
    return len;
}

static int starts_with(const char *s, size_t len, const char *kw, size_t *rest) {
    size_t n = strlen(kw);

    if(len <= n || strncmp(s, kw, n) != 0 || s[n] != ' ')
        return 0;

    *rest = n + 1;
    return 1;
}

static uint32_t parse_u32(const char *s, size_t len, size_t *used) {
    uint32_t v = 0;
    size_t i = 0;

    while(i < len && s[i] == ' ')
        i++;

    for(; i < len && s[i] >= '0' && s[i] <= '9'; i++)
        v = v * 10 + (uint32_t)(s[i] - '0');

    if(used)
        *used = i;

    return v;
}

int pop_rooms_parse(const char *text, size_t len, pop_roomset_t *out) {
    memset(out, 0, sizeof *out);

    pop_room_t *cur = NULL;
    size_t pos = 0;

    while(pos < len) {
        size_t end = line_end(text, len, pos);
        const char *l = text + pos;
        size_t llen = end - pos;
        size_t rest;

        /* Trim a trailing CR so the document survives being edited on Windows. */
        if(llen && l[llen - 1] == '\r')
            llen--;

        if(starts_with(l, llen, "room", &rest)) {
            if(out->count >= POP_ROOM_MAX) {
                pop_wire_log("rooms: more than %d rooms, ignoring the rest",
                             POP_ROOM_MAX);
                break;
            }

            cur = &out->rooms[out->count++];
            memset(cur, 0, sizeof *cur);

            size_t n = llen - rest;

            if(n >= POP_ROOM_TITLE_MAX)
                n = POP_ROOM_TITLE_MAX - 1;

            memcpy(cur->title, l + rest, n);
            cur->title[n] = '\0';
        }
        else if(cur && starts_with(l, llen, "tint", &rest)) {
            size_t u = 0;
            const char *p = l + rest;
            size_t remain = llen - rest;

            cur->tint.r = (uint8_t)parse_u32(p, remain, &u); p += u; remain -= u;
            cur->tint.g = (uint8_t)parse_u32(p, remain, &u); p += u; remain -= u;
            cur->tint.b = (uint8_t)parse_u32(p, remain, &u);
        }
        else if(cur && starts_with(l, llen, "asset", &rest)) {
            if(cur->count >= POP_ROOM_MAX_ASSETS) {
                pop_wire_log("rooms: '%s' has more than %d assets, ignoring",
                             cur->title, POP_ROOM_MAX_ASSETS);
            }
            else if(llen - rest < 32) {
                pop_wire_log("rooms: '%s' has a truncated asset id", cur->title);
            }
            else if(pop_asset_id_parse(l + rest, &cur->ids[cur->count]) != 0) {
                pop_wire_log("rooms: '%s' has an unparseable asset id", cur->title);
            }
            else {
                cur->bytes += parse_u32(l + rest + 32, llen - rest - 32, NULL);
                cur->count++;
            }
        }
        /* Unknown lines are ignored on purpose; see the header. */

        pos = end + 1;
    }

    return (int)out->count;
}

int pop_rooms_fetch(uint32_t server_ip, uint16_t port, const char *path,
                    pop_roomset_t *out) {
    static char buf[16384];

    http_server_t srv = { .ip = server_ip, .port = port };
    int n = http_get(&srv, path, buf, sizeof buf);

    if(n < 0) {
        pop_wire_log("rooms: fetch failed: %s", http_error());
        return -1;
    }

    const char *body;
    size_t body_len;

    if(pop_signed_open(buf, (size_t)n, POP_ROOT_PUBKEY, &body, &body_len) != 0) {
        pop_wire_log("ROOMS REJECTED: %s", pop_signed_error());
        return -1;
    }

    int rooms = pop_rooms_parse(body, body_len, out);
    pop_wire_log("rooms: fetched %d bytes, parsed %d rooms", n, rooms);
    return rooms;
}

/* --- script-defined rooms -------------------------------------------------
 *
 *   room("Entrance", 48, 32, 96, {
 *     "4bb18c91626a883e1942097710fac692 67584",
 *     ...
 *   })
 *
 * Ids are opaque hex strings to the script; it never sees filenames.
 */

static int script_room(pop_script_t *s, void *user) {
    pop_roomset_t *set = user;

    if(set->count >= POP_ROOM_MAX) {
        pop_wire_log("rooms: more than %d rooms declared, ignoring", POP_ROOM_MAX);
        return 0;
    }

    pop_room_t *r = &set->rooms[set->count];
    memset(r, 0, sizeof *r);

    snprintf(r->title, sizeof r->title, "%s", pop_script_arg_str(s, 1));
    r->tint.r = (uint8_t)pop_script_arg_int(s, 2);
    r->tint.g = (uint8_t)pop_script_arg_int(s, 3);
    r->tint.b = (uint8_t)pop_script_arg_int(s, 4);

    int n = pop_script_arg_len(s, 5);

    for(int i = 1; i <= n && r->count < POP_ROOM_MAX_ASSETS; i++) {
        const char *entry = pop_script_arg_item_str(s, 5, i);

        if(!entry || strlen(entry) < 32) {
            pop_wire_log("rooms: '%s' asset %d is malformed", r->title, i);
            continue;
        }

        if(pop_asset_id_parse(entry, &r->ids[r->count]) != 0) {
            pop_wire_log("rooms: '%s' asset %d is not a valid id", r->title, i);
            continue;
        }

        /* Optional size after the id, for the loading bar total. */
        r->bytes += (uint32_t)strtoul(entry + 32, NULL, 10);
        r->count++;
    }

    set->count++;
    return 0;
}

int pop_rooms_run_script(pop_script_t *s, const char *src, size_t len,
                         pop_roomset_t *out) {
    memset(out, 0, sizeof *out);

    pop_script_register(s, "room", script_room, out);

    if(pop_script_run(s, src, len, "=rooms.lua") != 0) {
        pop_wire_log("rooms: script error: %s", pop_script_error(s));
        return -1;
    }

    return (int)out->count;
}

int pop_rooms_fetch_script(uint32_t server_ip, uint16_t port, const char *path,
                           pop_script_t *s, pop_roomset_t *out) {
    static char buf[32768];

    http_server_t srv = { .ip = server_ip, .port = port };
    int n = http_get(&srv, path, buf, sizeof buf);

    if(n < 0) {
        pop_wire_log("rooms: fetch failed: %s", http_error());
        return -1;
    }

    /* The script runs on the console, so it must be signed like the
     * catalogue. */
    const char *body;
    size_t body_len;

    if(pop_signed_open(buf, (size_t)n, POP_ROOT_PUBKEY, &body, &body_len) != 0) {
        pop_wire_log("ROOM SCRIPT REJECTED: %s", pop_signed_error());
        return -1;
    }

    int rooms = pop_rooms_run_script(s, body, body_len, out);
    pop_wire_log("rooms: %d bytes of script -> %d rooms", n, rooms);
    return rooms;
}
