/* pop_http.h - minimal HTTP/1.1 GET client for the loader and payloads.
 *
 * No TLS, chunked encoding, redirects or keep-alive: this ships in a loader
 * that cannot be patched, so the surface stays small. Plain HTTP is fine
 * because nothing fetched is trusted for where it came from; the manifest and
 * catalogue are signed and everything else is checked against a hash.
 */

#ifndef POP_HTTP_H
#define POP_HTTP_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t ip;        /* host byte order */
    uint16_t port;
} http_server_t;

/* Fetch `path` into `buf`. Returns body bytes, or -1. A body larger than
 * `buf_len` is an error, not a truncation. */
int http_get(const http_server_t *srv, const char *path,
             void *buf, size_t buf_len);

/* As http_get, for a destination that must not be bounced through another
 * buffer (the payload image, written straight to its P2 address). */
int http_get_to(const http_server_t *srv, const char *path,
                volatile void *dst, size_t max_len);

/* Reason the last call failed. Never NULL. */
const char *http_error(void);

#endif /* POP_HTTP_H */
