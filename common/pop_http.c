/* pop_http.c - see pop_http.h. */

#include "pop_http.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static const char *g_error = "no error";

const char *http_error(void) {
    return g_error;
}

/* Socket buffer sizes come from the patched KOS defaults rather than
 * setsockopt(); see patches/kos-dcnetboot.patch. */
static int http_begin(const http_server_t *srv, const char *path) {
    int sock = socket(AF_INET, SOCK_STREAM, 0);

    if(sock < 0) {
        g_error = "socket() failed";
        return -1;
    }

    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port   = htons(srv->port),
    };
    addr.sin_addr.s_addr = htonl(srv->ip);

    if(connect(sock, (struct sockaddr *)&addr, sizeof addr) < 0) {
        g_error = "connect() failed -- is pop-serve running?";
        close(sock);
        return -1;
    }

    char req[256];
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\n"
                     "Host: %lu.%lu.%lu.%lu\r\n"
                     "Connection: close\r\n"
                     "\r\n",
                     path,
                     (unsigned long)((srv->ip >> 24) & 0xFF),
                     (unsigned long)((srv->ip >> 16) & 0xFF),
                     (unsigned long)((srv->ip >> 8) & 0xFF),
                     (unsigned long)(srv->ip & 0xFF));

    if(n <= 0 || n >= (int)sizeof req) {
        g_error = "request path too long";
        close(sock);
        return -1;
    }

    if(send(sock, req, (size_t)n, 0) != n) {
        g_error = "send() failed";
        close(sock);
        return -1;
    }

    return sock;
}

/* Read up to the end of the headers and require a 200. The first body bytes
 * usually share a segment with the last header bytes; they are returned via
 * `leftover`. */
static int http_headers(int sock, char *hdr, size_t hdr_len,
                        const char **leftover, size_t *leftover_len) {
    size_t used = 0;
    char *split = NULL;

    while(used + 1 < hdr_len) {
        ssize_t got = recv(sock, hdr + used, hdr_len - used - 1, 0);

        if(got <= 0) {
            g_error = "connection closed inside headers";
            return -1;
        }

        used += (size_t)got;
        hdr[used] = '\0';

        split = strstr(hdr, "\r\n\r\n");
        if(split)
            break;
    }

    if(!split) {
        g_error = "response headers too large";
        return -1;
    }

    /* "HTTP/1.x 200 ..." and nothing else. */
    if(strncmp(hdr, "HTTP/1.", 7) != 0 || hdr[7] == '\0' || hdr[8] != ' ') {
        g_error = "not an HTTP response";
        return -1;
    }

    int status = (int)strtol(hdr + 9, NULL, 10);

    if(status != 200) {
        static char buf[48];
        snprintf(buf, sizeof buf, "HTTP status %d", status);
        g_error = buf;
        return -1;
    }

    const char *body = split + 4;
    *leftover = body;
    *leftover_len = used - (size_t)(body - hdr);
    return 0;
}

/* Read the body of an open response into out[0..max). Closes the socket. */
static int http_body(int sock, uint8_t *out, size_t max) {
    char hdr[1024];
    const char *pre;
    size_t pre_len;

    if(http_headers(sock, hdr, sizeof hdr, &pre, &pre_len) < 0) {
        close(sock);
        return -1;
    }

    if(pre_len > max || max > (size_t)INT32_MAX) {
        g_error = "response larger than buffer";
        close(sock);
        return -1;
    }

    memcpy(out, pre, pre_len);
    size_t total = pre_len;

    for(;;) {
        if(total == max) {
            /* Full: one more byte means the body did not fit. */
            char probe;

            if(recv(sock, &probe, 1, 0) > 0) {
                g_error = "response larger than buffer";
                close(sock);
                return -1;
            }
            break;
        }

        ssize_t got = recv(sock, out + total, max - total, 0);

        if(got < 0) {
            g_error = "recv() failed";
            close(sock);
            return -1;
        }

        if(got == 0)
            break;      /* Connection: close marks the end of the body */

        total += (size_t)got;
    }

    close(sock);
    return (int)total;
}

int http_get(const http_server_t *srv, const char *path,
             void *buf, size_t buf_len) {
    int sock = http_begin(srv, path);
    return sock < 0 ? -1 : http_body(sock, buf, buf_len);
}

int http_get_to(const http_server_t *srv, const char *path,
                volatile void *dst, size_t max_len) {
    /* dst is a P2 (uncached) address. Uncachedness is a property of the
     * address, so plain stores through a cast are correct. */
    int sock = http_begin(srv, path);
    return sock < 0 ? -1 : http_body(sock, (uint8_t *)dst, max_len);
}
