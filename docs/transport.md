# Session transport

One TCP connection per session, four channels, framed as:

```
[ length:u16 LE ][ channel:u8 ][ flags:u8 ][ payload ]     payload <= 1400 bytes
```

| # | Channel  | Owner    | Use |
|---|----------|----------|-----|
| 0 | CONTROL  | platform | hello, ping/pong |
| 1 | RPC      | game     | requests, actions |
| 2 | PRESENCE | game     | room state, latest-wins |
| 3 | BULK     | platform | asset ranges |

`common/pop_transport.h` is the API. `tools/pop-serve` implements the server
side and relays RPC/PRESENCE frames to every other connected session;
`tools/pop-peer` is a PC client for testing without a second console.

## Bulk is pulled, not pushed

Bytes already handed to TCP cannot be preempted, so a control frame queued
behind an asset waits for the asset whatever its channel. The console therefore
requests bulk data in windows (`BULK_REQ id offset length`) and the server
sends only what was asked for, in order, as `BULK_DATA` frames.

The window is resized after each transfer to about 0.25 s of measured
bandwidth, capped at 32 KB by default and 256 KB in bulk mode
(`pop_transport_bulk_mode`). `pop_transport_pause_bulk` stops requests
entirely for latency-sensitive moments.

Every `BULK_DATA` frame is checked against the request in flight: matching
object id, offset exactly where the previous frame ended, and within the
destination buffer. Content is then verified by hash (whole blob or CIN2
chunk) before anyone reads it.

## Measured on hardware

Retail Dreamcast with a Broadband Adapter, one session connection:

| condition                       | 256 KB window | 32 KB window |
|---------------------------------|---------------|--------------|
| control RTT during bulk (max)   | 216 ms        | 5 ms         |
| control RTT during bulk (avg)   | 3 ms          | 1 ms         |
| bulk throughput                 | 3400 KB/s     | 6778 KB/s    |
| repeat fetch, live connection   | 210 ms        | 10 ms        |

The smaller window was better on both axes: large bursts filled queues, which
added delay and lowered throughput. With bulk paused, worst-case control RTT
was 1 ms.

Before the persistent connection, the first fetch after boot cost ~2000 ms
against ~29 ms afterwards (connection setup), and the loader ran out of
sockets after about three load cycles (TIME_WAIT).

## Game messages

```c
pop_transport_send(POP_CH_RPC, buf, len);          /* 0, or -1 */

uint8_t ch; uint8_t msg[1400];
int n;
while((n = pop_transport_recv(&ch, msg, sizeof msg)) > 0)
    handle(ch, msg, n);
```

- Up to 1400 bytes per message; larger sends fail rather than truncate.
- Received messages queue in a 32 KB ring drained by the game. When it fills,
  new messages are dropped and `pop_transport_dropped()` counts them.
- Ordering is TCP's. There is no acknowledgement or retry above that, and the
  sender's own messages are not echoed back.
- The reader thread never runs game code; it also services asset fetches.
