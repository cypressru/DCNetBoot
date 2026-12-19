/* pop_wire.c - UDP log console. */

#include "pop_wire.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static int  g_sock = -1;
static struct sockaddr_in g_dst;
static char g_tag[16];

void pop_wire_init(uint32_t server_ip, uint16_t port, const char *tag) {
    pop_wire_close();

    snprintf(g_tag, sizeof g_tag, "%s", tag ? tag : "?");

    memset(&g_dst, 0, sizeof g_dst);
    g_dst.sin_family = AF_INET;
    g_dst.sin_port   = htons(port);
    g_dst.sin_addr.s_addr = htonl(server_ip);

    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
}

void pop_wire_close(void) {
    if(g_sock >= 0) {
        close(g_sock);
        g_sock = -1;
    }
}

void pop_wire_log(const char *fmt, ...) {
    if(g_sock < 0)
        return;

    char line[512];
    int n = snprintf(line, sizeof line, "[%s] ", g_tag);

    if(n < 0 || n >= (int)sizeof line)
        return;

    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);

    if(m < 0)
        return;

    size_t len = (size_t)n + (size_t)m;

    if(len > sizeof line - 1)
        len = sizeof line - 1;   /* truncate rather than drop */

    /* Best effort; a lost datagram must not affect the run. */
    (void)sendto(g_sock, line, len, 0,
                 (struct sockaddr *)&g_dst, sizeof g_dst);
}
