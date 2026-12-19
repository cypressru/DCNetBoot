# KallistiOS changes

`tools/setup-kos.sh` builds upstream KallistiOS at commit
`0dd8e8e889ec5554c4b1a7e417ac1e800c9d0d61` with
`patches/kos-dcnetboot.patch` applied, in `vendor/kos`. The system KOS install
is left alone.

| # | File | Kind |
|---|------|------|
| 1 | `kernel/net/net_tcp.c` | bug: passive close never reaches CLOSED |
| 2 | `kernel/net/net_tcp.c` | bug: `connect()` leaks buffers allocated by `setsockopt()` |
| 3 | `kernel/net/net_tcp.c` | policy: smaller default socket buffers |
| 4 | `kernel/libc/koslib/malloc.c` | diagnostic: live-allocation counters |

1 and 2 are candidates for upstream.

## 1. Passive close goes through TIME_WAIT

`close()` on a socket in CLOSE_WAIT (the peer closed first) set the state to
CLOSING, the simultaneous-close state, which routes through TIME_WAIT and
holds the socket and its buffers for 2*MSL (30 s). RFC 793 puts a passive
close in LAST_ACK, which goes straight to CLOSED on the final ACK. The
LAST_ACK receive handling already existed; nothing ever assigned the state.
Fixed in both the immediate and the deferred close paths.

The loader opens short-lived HTTP connections and is suspended while a
payload runs, so 30 s of loader time is many launches away. This alone cut
per-cycle heap growth from ~110 KB to ~82 KB.

## 2. connect() orphans socket buffers

`setsockopt(SO_RCVBUF/SO_SNDBUF)` allocates the buffer; `net_tcp_connect`
then allocated it again unconditionally, overwriting the pointer. One full
buffer leaked per connection for any program that sets sizes before
connecting. Found with the counters from change 4, after wrapping `malloc`
from outside missed the allocation.

## 3. Default buffer sizes

64 KB per direction per socket is a lot on a 16 MB console, and a 32 KB
receive window measured better on latency and throughput (see
`docs/transport.md`). Defaults are now 32 KB receive, 4 KB send. Upstream
would want this as a build option rather than a new default.

## 4. Allocation counters

`pop_malloc_live_bytes` and `pop_malloc_live_count`, updated from committed
chunk sizes so they agree with `mallinfo()`. The loader logs them per cycle
and polls them to see when a closing socket has released its buffers. Two
adds per allocation, one subtract per free. The loader has weak fallbacks, so
it still links against stock KOS (where they read zero).

## Result

Measured on hardware over six launch cycles after 1-3: held memory flat at
138 KB / 39 blocks (previously 138 -> 210 -> 283 -> 391 -> 464 KB), sockets
settling in ~5 ms. That let the loader region shrink from 2 MB to 1280 KB.
