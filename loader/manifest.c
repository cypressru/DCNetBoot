/* manifest.c - see manifest.h. */

#include "manifest.h"
#include "pop_signed.h"

#include <string.h>

static const char *g_error = "no error";

const char *manifest_error(void) {
    return g_error;
}

/* Find "<key> <value>" at the start of a line. Returns the value, or NULL. */
static const char *body_field(const char *body, size_t len,
                              const char *key, size_t *out_len) {
    size_t klen = strlen(key);
    size_t pos = 0;

    while(pos < len) {
        size_t end = pos;

        while(end < len && body[end] != '\n')
            end++;

        if(end - pos > klen && memcmp(body + pos, key, klen) == 0
           && body[pos + klen] == ' ') {
            *out_len = end - (pos + klen + 1);
            return body + pos + klen + 1;
        }

        pos = end + 1;
    }

    return NULL;
}

int manifest_verify(const char *text, size_t len,
                    const uint8_t root_pubkey[32],
                    pop_manifest_t *out) {
    const char *body;
    size_t body_len;

    if(pop_signed_open(text, len, root_pubkey, &body, &body_len) != 0) {
        g_error = pop_signed_error();
        return -1;
    }

    memset(out, 0, sizeof *out);

    size_t flen;
    const char *f = body_field(body, body_len, "min_loader_version", &flen);

    if(!f || pop_parse_u32(f, flen, &out->min_loader_version) != 0) {
        g_error = "manifest missing min_loader_version";
        return -1;
    }

    /* "payload <hash> <size>" */
    f = body_field(body, body_len, "payload", &flen);
    size_t hex_len = POP_BLAKE2S_LEN * 2;

    if(!f || flen < hex_len + 2 || f[hex_len] != ' '
       || pop_parse_hex(f, hex_len, out->payload_hash, POP_BLAKE2S_LEN) != 0
       || pop_parse_u32(f + hex_len + 1, flen - hex_len - 1,
                        &out->payload_size) != 0) {
        g_error = "manifest missing or malformed payload line";
        return -1;
    }

    g_error = "ok";
    return 0;
}
