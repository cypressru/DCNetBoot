/* pop_signed.c - see pop_signed.h. */

#include "pop_signed.h"

#include "monocypher-ed25519.h"

#include <string.h>

static const char *g_error = "no error";

const char *pop_signed_error(void) {
    return g_error;
}

static int hexval(char c) {
    if(c >= '0' && c <= '9') return c - '0';
    if(c >= 'a' && c <= 'f') return c - 'a' + 10;
    if(c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int pop_parse_hex(const char *src, size_t len, uint8_t *dst, size_t bytes) {
    if(len != bytes * 2)
        return -1;

    for(size_t i = 0; i < bytes; i++) {
        int hi = hexval(src[i * 2]);
        int lo = hexval(src[i * 2 + 1]);

        if(hi < 0 || lo < 0)
            return -1;

        dst[i] = (uint8_t)((hi << 4) | lo);
    }

    return 0;
}

int pop_parse_u32(const char *src, size_t len, uint32_t *out) {
    uint32_t v = 0;

    if(len == 0 || len > 10)
        return -1;

    for(size_t i = 0; i < len; i++) {
        if(src[i] < '0' || src[i] > '9')
            return -1;

        uint32_t d = (uint32_t)(src[i] - '0');

        if(v > (UINT32_MAX - d) / 10)
            return -1;

        v = v * 10 + d;
    }

    *out = v;
    return 0;
}

static size_t line_end(const char *t, size_t len, size_t from) {
    for(size_t i = from; i < len; i++) {
        if(t[i] == '\n')
            return i;
    }
    return len;
}

int pop_signed_open(const char *text, size_t len,
                    const uint8_t root_pubkey[32],
                    const char **body_out, size_t *body_len_out) {
    static const char CERT[] = "pop-cert ";
    static const char SIG[]  = "pop-sig ";
    enum { CERT_LEN = sizeof CERT - 1 + 64 + 1 + 128,
           SIG_LEN  = sizeof SIG - 1 + 128 };

    uint8_t release_pubkey[32];
    uint8_t cert_sig[64];
    uint8_t body_sig[64];

    /* Both header lines have a fixed length; anything else is malformed. */
    size_t l1_end = line_end(text, len, 0);

    if(l1_end != CERT_LEN || memcmp(text, CERT, sizeof CERT - 1) != 0
       || text[sizeof CERT - 1 + 64] != ' '
       || pop_parse_hex(text + sizeof CERT - 1, 64, release_pubkey, 32) != 0
       || pop_parse_hex(text + sizeof CERT - 1 + 65, 128, cert_sig, 64) != 0) {
        g_error = "malformed pop-cert line";
        return -1;
    }

    size_t l2_start = l1_end + 1;
    size_t l2_end = line_end(text, len, l2_start);

    if(l2_end >= len || l2_end - l2_start != SIG_LEN
       || memcmp(text + l2_start, SIG, sizeof SIG - 1) != 0
       || pop_parse_hex(text + l2_start + sizeof SIG - 1, 128, body_sig, 64) != 0) {
        g_error = "malformed pop-sig line";
        return -1;
    }

    const char *body = text + l2_end + 1;
    size_t body_len = len - (l2_end + 1);

    /* A release key root never signed makes everything beneath it worthless. */
    if(crypto_ed25519_check(cert_sig, root_pubkey, release_pubkey, 32) != 0) {
        g_error = "release key is not signed by root";
        return -1;
    }

    if(crypto_ed25519_check(body_sig, release_pubkey,
                            (const uint8_t *)body, body_len) != 0) {
        g_error = "document signature is invalid";
        return -1;
    }

    *body_out = body;
    *body_len_out = body_len;
    g_error = "ok";
    return 0;
}
