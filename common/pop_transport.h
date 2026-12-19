/* pop_transport.h - one persistent connection carrying four channels.
 *
 * A connection per fetch cost ~2000 ms on the first fetch after boot and ran
 * out of sockets after a few payload cycles (KOS parks closed sockets in
 * TIME_WAIT). One session-long connection avoids both.
 *
 * Frame: [ length:u16 ][ channel:u8 ][ flags:u8 ][ payload ]
 *
 * Channels, highest priority first:
 *   0 CONTROL   session, heartbeat, RTT probes
 *   1 RPC       game messages
 *   2 PRESENCE  game state, latest-wins
 *   3 BULK      asset streaming, preemptible
 *
 * Bytes already in the socket can't be preempted, so bulk data is pulled in
 * bounded windows rather than pushed. The window size bounds how much bulk
 * data can queue ahead of a control frame.
 */

#ifndef POP_TRANSPORT_H
#define POP_TRANSPORT_H

#include "pop_pack.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    POP_CH_CONTROL  = 0,
    POP_CH_RPC      = 1,
    POP_CH_PRESENCE = 2,
    POP_CH_BULK     = 3,
};

/* Control opcodes, first payload byte on channel 0. */
enum {
    POP_CTL_PING = 1,   /* u32 seq; echoed back as PONG                      */
    POP_CTL_PONG = 2,
    POP_CTL_HELLO = 3,
};

/* Bulk opcodes, first payload byte on channel 3. */
enum {
    POP_BULK_REQ   = 1,  /* id:16, offset:u32, length:u32 -- a window        */
    POP_BULK_DATA  = 2,  /* id:16, offset:u32, bytes                         */
    POP_BULK_SIZE  = 3,  /* id:16, total:u32  -- reply before any DATA       */
    POP_BULK_MISS  = 4,  /* id:16 -- server does not have it                 */
};

typedef struct {
    uint32_t rtt_ms;            /* most recent control round trip           */
    uint32_t rtt_worst_ms;      /* worst seen, which is what a player feels  */
    uint32_t bandwidth_kbps;    /* measured on bulk traffic                  */
    uint32_t bytes_in, bytes_out;
    uint32_t frames_in, frames_out;
    uint32_t window_bytes;      /* current bulk window, from the 0.25s rule  */
    bool     bulk_paused;
} pop_transport_stats_t;

int  pop_transport_connect(uint32_t ip, uint16_t port);
void pop_transport_close(void);
bool pop_transport_up(void);

/* Fetch one asset over the bulk channel. Blocks the caller; control traffic
 * keeps flowing meanwhile. Returns bytes, or -1. */
int  pop_transport_get_asset(pop_asset_id_t id, void *buf, size_t cap);

/* Fetch exactly one byte range into buf[0..length). The returned SIZE frame
 * must agree with expected_total. Returns length, or -1. */
int  pop_transport_get_range(pop_asset_id_t id, uint32_t expected_total,
                             uint32_t offset, void *buf, uint32_t length);

/* Send a control ping and wait for its echo. Returns RTT in ms, or -1. */
int  pop_transport_ping(uint32_t timeout_ms);

/* Stop requesting bulk windows, e.g. around latency-sensitive gameplay. */
void pop_transport_pause_bulk(bool paused);

/* Allow large bulk windows (throughput over latency), for loading screens and
 * menus. Off by default: a 0.25 s window measured 216 ms worst-case control
 * latency, so forgetting to turn it off would stutter gameplay. */
void pop_transport_bulk_mode(bool on);

void pop_transport_stats(pop_transport_stats_t *out);

/* --- game messaging ------------------------------------------------------
 *
 * RPC and PRESENCE are for titles; CONTROL and BULK are the platform's.
 * Send is synchronous and thread-safe. Receive is a queue the caller drains,
 * so game code never runs on the reader thread and can't stall streaming.
 */

/* Queue depth in bytes; sized for a few dozen small messages per frame. */
#define POP_MSG_QUEUE_BYTES 32768

/* POP_CH_RPC or POP_CH_PRESENCE only. Returns 0, or -1 if the link is down,
 * the channel is not a game channel, or the message exceeds a frame. */
int pop_transport_send(uint8_t channel, const void *data, size_t len);

/* Pop one queued message. Returns its length and sets *channel, 0 when the
 * queue is empty, or -1 if it didn't fit in `cap` (the message is dropped). */
int pop_transport_recv(uint8_t *channel, void *buf, size_t cap);

/* Cumulative count of messages dropped on a full queue. Non-zero means the
 * game isn't draining fast enough. */
uint32_t pop_transport_dropped(void);

#endif /* POP_TRANSPORT_H */
