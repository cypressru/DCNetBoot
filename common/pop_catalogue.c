/* pop_catalogue.c - fetch, verify and parse the title list. */

#include "pop_catalogue.h"
#include "pop_http.h"
#include "pop_wire.h"
#include "pop_signed.h"
#include "pop_rootkey.h"

#include <string.h>
#include <stdio.h>

static size_t line_end(const char *t, size_t len, size_t from) {
    for(size_t i = from; i < len; i++) {
        if(t[i] == '\n')
            return i;
    }
    return len;
}

static int kw(const char *s, size_t len, const char *k, size_t *rest) {
    size_t n = strlen(k);

    if(len <= n || strncmp(s, k, n) != 0 || s[n] != ' ')
        return 0;

    *rest = n + 1;
    return 1;
}

static void copy_field(char *dst, size_t cap, const char *src, size_t len) {
    if(len >= cap)
        len = cap - 1;

    memcpy(dst, src, len);
    dst[len] = '\0';
}

/* "<32 hex id> <bytes>". The size is optional and reads as 0 when absent. */
static int parse_ref(const char *s, size_t len, pop_asset_id_t *id,
                     uint32_t *bytes) {
    if(len < 32 || pop_parse_hex(s, 32, id->b, POP_ASSET_ID_LEN) != 0)
        return -1;

    *bytes = 0;

    if(len == 32)
        return 0;

    if(s[32] != ' ' || pop_parse_u32(s + 33, len - 33, bytes) != 0)
        return -1;

    return 0;
}

int pop_catalogue_parse(const char *text, size_t len, pop_catalogue_t *out) {
    memset(out, 0, sizeof *out);

    pop_title_t *cur = NULL;
    size_t pos = 0;

    while(pos < len) {
        size_t end = line_end(text, len, pos);
        const char *l = text + pos;
        size_t llen = end - pos;
        size_t rest;

        if(llen && l[llen - 1] == '\r')
            llen--;

        if(kw(l, llen, "title", &rest)) {
            if(out->count >= POP_TITLE_MAX) {
                pop_wire_log("catalogue: more than %d titles, ignoring the rest",
                             POP_TITLE_MAX);
                break;
            }

            cur = &out->titles[out->count++];
            memset(cur, 0, sizeof *cur);
            copy_field(cur->slug, sizeof cur->slug, l + rest, llen - rest);
        }
        else if(cur && kw(l, llen, "name", &rest)) {
            copy_field(cur->name, sizeof cur->name, l + rest, llen - rest);
        }
        else if(cur && kw(l, llen, "engine", &rest)) {
            copy_field(cur->engine, sizeof cur->engine, l + rest, llen - rest);
        }
        else if(cur && kw(l, llen, "cover", &rest)) {
            if(parse_ref(l + rest, llen - rest, &cur->cover, &cur->cover_bytes) == 0)
                cur->has_cover = true;
            else
                pop_wire_log("catalogue: '%s' has a bad cover ref", cur->slug);
        }
        else if(cur && kw(l, llen, "payload", &rest)) {
            if(parse_ref(l + rest, llen - rest, &cur->payload,
                         &cur->payload_bytes) == 0)
                cur->has_payload = true;
            else
                pop_wire_log("catalogue: '%s' has a bad payload ref", cur->slug);
        }
        else if(cur && kw(l, llen, "content", &rest)) {
            parse_ref(l + rest, llen - rest, &cur->content, &cur->content_bytes);
        }
        /* Unknown lines are ignored on purpose. */

        pos = end + 1;
    }

    /* Resolve engine-hosted titles to their engine's payload so every
     * consumer sees a directly runnable title. */
    for(uint32_t i = 0; i < out->count; i++) {
        pop_title_t *t = &out->titles[i];

        if(t->has_payload || !t->engine[0])
            continue;

        const pop_title_t *eng = pop_catalogue_find(out, t->engine);

        if(eng && eng->has_payload) {
            t->payload = eng->payload;
            t->payload_bytes = eng->payload_bytes;
            t->has_payload = true;
        }
        else {
            pop_wire_log("catalogue: '%s' wants engine '%s', which is not listed",
                         t->slug, t->engine);
        }
    }

    return (int)out->count;
}

const pop_title_t *pop_catalogue_find(const pop_catalogue_t *c, const char *slug) {
    for(uint32_t i = 0; i < c->count; i++) {
        if(strcmp(c->titles[i].slug, slug) == 0)
            return &c->titles[i];
    }

    return NULL;
}

int pop_catalogue_fetch(uint32_t server_ip, uint16_t port, const char *path,
                        pop_catalogue_t *out) {
    static char buf[16384];

    http_server_t srv = { .ip = server_ip, .port = port };
    int n = http_get(&srv, path, buf, sizeof buf);

    if(n < 0) {
        pop_wire_log("catalogue: fetch failed: %s", http_error());
        return -1;
    }

    /* Verify the signature before parsing, with no unsigned fallback: payload
     * hashes come from here, so a forged catalogue defeats payload checks. */
    const char *body;
    size_t body_len;

    if(pop_signed_open(buf, (size_t)n, POP_ROOT_PUBKEY, &body, &body_len) != 0) {
        pop_wire_log("CATALOGUE REJECTED: %s", pop_signed_error());
        return -1;
    }

    int titles = pop_catalogue_parse(body, body_len, out);
    pop_wire_log("catalogue: %d bytes verified -> %d titles", n, titles);
    return titles;
}
