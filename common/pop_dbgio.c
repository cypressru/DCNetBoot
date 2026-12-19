/* pop_dbgio.c - dbgio device that forwards console output to pop_wire.
 *
 * On disc boot there's no dcload, so printf() output is discarded. This lets
 * third-party code (engines, Lua tracebacks) show up on the UDP console.
 */

#include "pop_wire.h"

#include <kos/dbgio.h>
#include <kos/dbglog.h>
#include <string.h>

/* Buffer a line at a time; a datagram per char floods the link and interleaves
 * with other threads' output. */
static char   g_line[400];
static size_t g_used;

static void flush_line(void) {
    if(!g_used)
        return;

    g_line[g_used] = '\0';
    g_used = 0;
    pop_wire_log("%s", g_line);
}

static int pd_detected(void)                { return 1; }
static int pd_init(void)                    { return 0; }
static int pd_shutdown(void)                { flush_line(); return 0; }
static int pd_set_irq_usage(int mode)       { (void)mode; return 0; }
static int pd_flush(void)                   { flush_line(); return 0; }
static int pd_read_buffer(uint8_t *d, int l){ (void)d; (void)l; return -1; }

static int pd_write_buffer(const uint8_t *data, int len, int xlat) {
    (void)xlat;

    for(int i = 0; i < len; i++) {
        char c = (char)data[i];

        if(c == '\n') {
            flush_line();
            continue;
        }

        if(c == '\r')
            continue;

        /* Split over-long lines rather than drop them. */
        if(g_used + 1 >= sizeof g_line)
            flush_line();

        g_line[g_used++] = c;
    }

    return len;
}

static dbgio_handler_t g_dev = {
    .name          = "pop-wire",
    .detected      = pd_detected,
    .init          = pd_init,
    .shutdown      = pd_shutdown,
    .set_irq_usage = pd_set_irq_usage,
    .flush         = pd_flush,
    .write_buffer  = pd_write_buffer,
    .read_buffer   = pd_read_buffer,
};

int pop_wire_capture_stdout(void) {
    if(dbgio_add_handler(&g_dev) < 0)
        return -1;

    if(dbgio_dev_select("pop-wire") < 0)
        return -1;

    /* KOS filters dbglog by level before the device sees it, and engines often
     * lower it for slow serial consoles. UDP has the bandwidth; take it all. */
    dbglog_set_level(DBG_KDEBUG);

    pop_wire_log("console captured: printf now arrives here");
    return 0;
}
