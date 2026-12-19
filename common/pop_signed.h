/* pop_signed.h - the signed-document envelope.
 *
 *     pop-cert <64 hex release pubkey> <128 hex root signature over it>
 *     pop-sig <128 hex release signature over the body>
 *     <body>
 *
 * The root key is compiled into the loader and only ever signs release public
 * keys; the release key signs documents and can be rotated from the server.
 * Used for the manifest and the catalogue. The catalogue must be signed too:
 * it supplies the hashes game payloads are checked against.
 *
 * The tokens are wire format for a loader on read-only media. Do not rename
 * them; add fields to the body instead.
 */

#ifndef POP_SIGNED_H
#define POP_SIGNED_H

#include <stddef.h>
#include <stdint.h>

/* Verify the envelope. On success `body`/`body_len` point at the signed bytes.
 * `text` is untrusted and need not be NUL-terminated. Both signatures are
 * checked before the body is exposed. Returns 0 on success. */
int pop_signed_open(const char *text, size_t len,
                    const uint8_t root_pubkey[32],
                    const char **body, size_t *body_len);

const char *pop_signed_error(void);

/* Bounded parsers shared by the line-oriented documents. Both return 0 on
 * success and require the whole field to be consumed. */
int pop_parse_hex(const char *src, size_t len, uint8_t *dst, size_t bytes);
int pop_parse_u32(const char *src, size_t len, uint32_t *out);

#endif /* POP_SIGNED_H */
