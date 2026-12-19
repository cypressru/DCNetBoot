/* payloads/nettest - does control traffic stay fast during a bulk transfer?
 *
 * Bytes already handed to TCP can't be preempted, so the console pulls bulk
 * data in windows of ~0.25 s of measured bandwidth to bound what can queue
 * ahead of a control frame. This compares control-channel RTT idle, during a
 * sustained transfer, and with bulk paused.
 */

#include "pop.h"
#include "pop_wire.h"
#include "pop_trap.h"
#include "pop_transport.h"
#include "pop_rooms.h"
#include "pop_script.h"

#include <arch/arch.h>
#include <arch/timer.h>
#include <kos/thread.h>
#include <stdio.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT | INIT_NET);

#ifndef POP_SERVER_IP
#define POP_SERVER_IP   0xC0A80164u   /* 192.168.1.100; standalone fallback */
#endif
#ifndef POP_SERVER_PORT
#define POP_SERVER_PORT 9080
#endif
#ifndef POP_LOG_PORT
#define POP_LOG_PORT    9081
#endif
#ifndef POP_TRANSPORT_PORT
#define POP_TRANSPORT_PORT 9082
#endif

static volatile bool g_probing;
static uint32_t g_probe_min = 0xFFFFFFFF, g_probe_max, g_probe_sum, g_probe_n;

/* Pings the control channel from its own thread, like a heartbeat or input
 * handler would, while the main thread pulls assets. */
static void *probe_thread(void *arg) {
    (void)arg;

    while(g_probing) {
        int rtt = pop_transport_ping(2000);

        if(rtt >= 0) {
            if((uint32_t)rtt < g_probe_min) g_probe_min = (uint32_t)rtt;
            if((uint32_t)rtt > g_probe_max) g_probe_max = (uint32_t)rtt;
            g_probe_sum += (uint32_t)rtt;
            g_probe_n++;
        }

        thd_sleep(10);
    }

    return NULL;
}

static void probe_reset(void) {
    g_probe_min = 0xFFFFFFFF;
    g_probe_max = g_probe_sum = g_probe_n = 0;
}

static void probe_report(const char *label) {
    if(!g_probe_n) {
        pop_wire_log("%-28s no samples", label);
        return;
    }

    pop_wire_log("%-28s min %lu ms  avg %lu ms  MAX %lu ms  (%lu samples)",
                 label, (unsigned long)g_probe_min,
                 (unsigned long)(g_probe_sum / g_probe_n),
                 (unsigned long)g_probe_max, (unsigned long)g_probe_n);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;

    pop_trap_install("nettest");

    uint32_t ip = POP_SERVER_IP;
    uint16_t http_port = POP_SERVER_PORT;

    if(POP_RESIDENT->magic == POP_RESIDENT_MAGIC && POP_RESIDENT->server_ip) {
        ip = POP_RESIDENT->server_ip;
        http_port = POP_RESIDENT->server_port;
    }

    pop_trap_set_wire(ip, POP_LOG_PORT);
    pop_wire_init(ip, POP_LOG_PORT, "nettest");

    if(*(volatile uint32_t *)POP_DCLOAD_MAGIC_ADDR != POP_DCLOAD_MAGIC)
        pop_dev_select_fb();

    pop_init();

    pop_wire_log("=== nettest: control latency during bulk transfer ===");

    /* Take asset ids from the room script rather than hardcoding them.
     * Done before the transport connect: with the transport as the first
     * socket after boot, connect() hung; HTTP-first matches the rooms payload. */
    pop_wire_log("step: fetching room script over HTTP");

    pop_script_t *sc = pop_script_new();
    pop_roomset_t set;

    if(!sc || pop_rooms_fetch_script(ip, http_port, "/rooms.lua", sc, &set) <= 0
       || set.count == 0 || set.rooms[0].count == 0) {
        pop_wire_log("could not get an asset id to test with");
        pop_return_to_loader(1);
    }

    pop_asset_id_t id = set.rooms[0].ids[0];

    pop_wire_log("step: connecting transport to port %d", POP_TRANSPORT_PORT);

    if(pop_transport_connect(ip, POP_TRANSPORT_PORT) != 0) {
        pop_wire_log("transport connect FAILED");
        pop_return_to_loader(1);
    }

    pop_wire_log("step: transport connected");

    /* --- baseline: idle RTT --- */

    probe_reset();
    g_probing = true;
    kthread_t *t = thd_create(0, probe_thread, NULL);
    thd_sleep(2000);
    g_probing = false;
    thd_join(t, NULL);
    probe_report("control RTT, idle");

    /* --- RTT during a transfer --- */

    static uint8_t buf[512 * 1024];

    probe_reset();
    g_probing = true;
    t = thd_create(0, probe_thread, NULL);

    /* Sustain it for seconds: one 67 KB asset takes ~13 ms, too short to get
     * more than one RTT sample. */
    uint64_t t0 = timer_ms_gettime64();
    uint64_t total = 0;
    int n = 0;
    int fetches = 0;

    while(timer_ms_gettime64() - t0 < 4000) {
        /* Rotate assets so the server isn't serving one blob from cache. */
        pop_asset_id_t which = set.rooms[0].ids[fetches % set.rooms[0].count];

        n = pop_transport_get_asset(which, buf, sizeof buf);

        if(n < 0)
            break;

        total += (uint64_t)n;
        fetches++;
    }

    uint64_t ms = timer_ms_gettime64() - t0;

    g_probing = false;
    thd_join(t, NULL);

    if(n < 0)
        pop_wire_log("bulk transfer FAILED after %d fetches", fetches);
    else
        pop_wire_log("bulk: %lu bytes over %d fetches in %lu ms (%lu KB/s)",
                     (unsigned long)total, fetches, (unsigned long)ms,
                     ms ? (unsigned long)(total / ms) : 0);

    probe_report("control RTT, during bulk");

    /* --- RTT with bulk paused via pop_transport_pause_bulk --- */

    pop_transport_pause_bulk(true);
    probe_reset();
    g_probing = true;
    t = thd_create(0, probe_thread, NULL);
    thd_sleep(1500);
    g_probing = false;
    thd_join(t, NULL);
    probe_report("control RTT, bulk paused");
    pop_transport_pause_bulk(false);

    pop_transport_stats_t st;
    pop_transport_stats(&st);

    pop_wire_log("window %lu bytes, measured %lu kbit/s, worst RTT %lu ms",
                 (unsigned long)st.window_bytes,
                 (unsigned long)st.bandwidth_kbps,
                 (unsigned long)st.rtt_worst_ms);
    pop_wire_log("frames in %lu / out %lu, bytes in %lu / out %lu",
                 (unsigned long)st.frames_in, (unsigned long)st.frames_out,
                 (unsigned long)st.bytes_in, (unsigned long)st.bytes_out);

    /* Refetch on the live connection: no new handshake. */
    uint64_t t1 = timer_ms_gettime64();
    int n2 = pop_transport_get_asset(id, buf, sizeof buf);
    uint64_t ms2 = timer_ms_gettime64() - t1;

    pop_wire_log("same asset again on the live connection: %d bytes in %lu ms",
                 n2, (unsigned long)ms2);

    pop_transport_close();
    pop_script_free(sc);

    pop_wire_log("=== done ===");
    pop_return_to_loader(0);
}
