/* pop_transport.c - session connection: framing, reader thread, windowed bulk
 * pulls and the game message queue. */

#include "pop_transport.h"
#include "pop_wire.h"

#include <sys/socket.h>
#include <netinet/in.h>
#include <kos/thread.h>
#include <kos/mutex.h>
#include <kos/sem.h>
#include <arch/timer.h>
#include <unistd.h>

#include <string.h>
#include <stdio.h>

#define FRAME_MAX   1400          /* comfortably inside an Ethernet MTU     */
#define HDR_LEN     4

/* Small bulk chunks so a control frame never waits long behind one. */
#define CHUNK       1024

/* Window bounds. A 0.25 s window measured 216 ms worst-case control latency
 * under sustained bulk, so the default caps at 32 KB: ~9 ms of queue at the
 * measured 3.4 MB/s, ~12 ms worst case with base RTT, for ~20% less
 * throughput. Bulk mode lifts the cap.
 */
#define WINDOW_MIN       (8 * 1024)
#define WINDOW_RESPONSIVE (32 * 1024)     /* default: latency first */
#define WINDOW_MAX       (256 * 1024)     /* bulk mode: throughput first */

static struct {
    int      sock;
    bool     up;
    bool     bulk_paused;
    bool     bulk_mode;      /* true: throughput first, for loading screens */

    mutex_t  send_lock;

    /* One bulk transfer at a time; there is only one fetch thread. */
    mutex_t     bulk_lock;      /* one request at a time                  */
    mutex_t     bulk_state;     /* bulk_* fields, shared with the reader  */
    semaphore_t bulk_done;
    pop_asset_id_t bulk_id;
    uint8_t    *bulk_buf;
    uint32_t    bulk_cap;
    uint32_t    bulk_total;
    uint32_t    bulk_got;
    uint32_t    bulk_req_end;   /* end offset of the window in flight */
    uint32_t    bulk_base;      /* asset offset represented by buf[0] */
    bool        bulk_miss;
    bool        bulk_active;

    semaphore_t pong;
    uint32_t    ping_seq;
    uint32_t    pong_seq;
    uint64_t    ping_sent_ms;

    kthread_t  *reader;
    volatile bool stop;

    pop_transport_stats_t st;

    /* Game messages: byte ring of [len:2][channel:1][payload], not fixed
     * slots, since message sizes vary from tens to hundreds of bytes. */
    uint8_t  msg[POP_MSG_QUEUE_BYTES];
    uint32_t msg_head, msg_tail;
    uint32_t msg_dropped;
    mutex_t  msg_lock;
} T;

static uint64_t now_ms(void) {
    return timer_ms_gettime64();
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;         p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static int send_frame(uint8_t ch, uint8_t flags, const void *payload, size_t len);

/* Arm a bulk request. Caller holds bulk_lock. */
static void bulk_begin(pop_asset_id_t id, void *buf, uint32_t cap,
                       uint32_t base, uint32_t req_end) {
    mutex_lock(&T.bulk_state);
    T.bulk_id = id;
    T.bulk_buf = buf;
    T.bulk_cap = cap;
    T.bulk_base = base;
    T.bulk_total = 0;
    T.bulk_got = 0;
    T.bulk_miss = false;
    T.bulk_req_end = req_end;
    T.bulk_active = true;
    mutex_unlock(&T.bulk_state);

    /* Drop wakeups left over from a previous request that timed out. */
    while(sem_trywait(&T.bulk_done) == 0)
        ;
}

/* Disarm. After this returns the reader will not touch the caller's buffer. */
static void bulk_end(void) {
    mutex_lock(&T.bulk_state);
    T.bulk_active = false;
    T.bulk_buf = NULL;
    mutex_unlock(&T.bulk_state);
}

static int send_bulk_req(pop_asset_id_t id, uint32_t offset, uint32_t length) {
    uint8_t req[25];

    req[0] = POP_BULK_REQ;
    memcpy(req + 1, id.b, 16);
    wr32le(req + 17, offset);
    wr32le(req + 21, length);
    return send_frame(POP_CH_BULK, 0, req, sizeof req);
}

/* --- framing -------------------------------------------------------------- */

static int send_all(const void *p, size_t n) {
    const uint8_t *b = p;
    size_t sent = 0;

    while(sent < n) {
        ssize_t k = send(T.sock, b + sent, n - sent, 0);

        if(k <= 0)
            return -1;

        sent += (size_t)k;
    }

    return 0;
}

static int send_frame(uint8_t ch, uint8_t flags, const void *payload, size_t len) {
    if(len > FRAME_MAX)
        return -1;

    uint8_t hdr[HDR_LEN] = {
        (uint8_t)(len & 0xFF), (uint8_t)(len >> 8), ch, flags
    };

    mutex_lock(&T.send_lock);

    int rc = send_all(hdr, sizeof hdr);

    if(rc == 0 && len)
        rc = send_all(payload, len);

    if(rc == 0) {
        T.st.bytes_out += (uint32_t)(HDR_LEN + len);
        T.st.frames_out++;
    }

    mutex_unlock(&T.send_lock);
    return rc;
}

static int recv_all(void *p, size_t n) {
    uint8_t *b = p;
    size_t got = 0;

    while(got < n) {
        ssize_t k = recv(T.sock, b + got, n - got, 0);

        if(k <= 0)
            return -1;

        got += (size_t)k;
    }

    return 0;
}

/* --- reader thread -------------------------------------------------------- */

static void handle_control(const uint8_t *p, size_t len) {
    if(len < 1)
        return;

    if(p[0] == POP_CTL_PONG && len >= 5) {
        T.pong_seq = (uint32_t)p[1] | ((uint32_t)p[2] << 8)
                   | ((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 24);

        uint32_t rtt = (uint32_t)(now_ms() - T.ping_sent_ms);
        T.st.rtt_ms = rtt;

        if(rtt > T.st.rtt_worst_ms)
            T.st.rtt_worst_ms = rtt;

        sem_signal(&T.pong);
    }
    else if(p[0] == POP_CTL_PING && len >= 5) {
        uint8_t reply[5] = { POP_CTL_PONG, p[1], p[2], p[3], p[4] };
        send_frame(POP_CH_CONTROL, 0, reply, sizeof reply);
    }
}

/* Runs on the reader thread: must not block on game-owned state or allocate. */
static void queue_message(uint8_t ch, const uint8_t *p, size_t len) {
    /* Drop empty messages so recv() returning 0 always means "queue empty". */
    if(len == 0 || len > FRAME_MAX)
        return;

    mutex_lock(&T.msg_lock);

    uint32_t used = T.msg_head - T.msg_tail;
    uint32_t need = (uint32_t)len + 3;

    if(need > POP_MSG_QUEUE_BYTES - used) {
        /* Drop the newest, not the oldest: older messages are ones the game
         * hasn't seen yet. Counted in pop_transport_dropped(). */
        T.msg_dropped++;
        mutex_unlock(&T.msg_lock);
        return;
    }

    uint8_t hdr[3] = { (uint8_t)(len & 0xFF), (uint8_t)(len >> 8), ch };

    for(unsigned i = 0; i < 3; i++)
        T.msg[(T.msg_head + i) % POP_MSG_QUEUE_BYTES] = hdr[i];

    for(size_t i = 0; i < len; i++)
        T.msg[(T.msg_head + 3 + i) % POP_MSG_QUEUE_BYTES] = p[i];

    T.msg_head += need;
    mutex_unlock(&T.msg_lock);
}

/* Runs on the reader thread. The server is untrusted until the caller hashes
 * the result, so frames must match the in-flight id and DATA must continue
 * exactly where the last frame ended. That also keeps bulk_got a count of
 * distinct bytes, so replayed frames can't fake a complete transfer. */
static void handle_bulk(const uint8_t *p, size_t len) {
    if(len < 17)
        return;

    mutex_lock(&T.bulk_state);

    if(!T.bulk_active || memcmp(p + 1, T.bulk_id.b, 16) != 0) {
        mutex_unlock(&T.bulk_state);
        return;
    }

    bool wake = false;

    if(p[0] == POP_BULK_SIZE && len >= 21) {
        T.bulk_total = rd32le(p + 17);
    }
    else if(p[0] == POP_BULK_MISS) {
        T.bulk_miss = true;
        wake = true;
    }
    else if(p[0] == POP_BULK_DATA && len >= 21) {
        uint32_t off = rd32le(p + 17);
        uint32_t n = (uint32_t)(len - 21);

        if(off == T.bulk_base + T.bulk_got && n <= T.bulk_cap - T.bulk_got) {
            memcpy(T.bulk_buf + T.bulk_got, p + 21, n);
            T.bulk_got += n;
        }

        /* Wake per satisfied window, not just at end of object, or the
         * requester never sends the next window. */
        if((T.bulk_req_end && T.bulk_got >= T.bulk_req_end - T.bulk_base)
           || (T.bulk_total && T.bulk_got >= T.bulk_total))
            wake = true;
    }

    mutex_unlock(&T.bulk_state);

    if(wake)
        sem_signal(&T.bulk_done);
}

static void *reader_thread(void *arg) {
    (void)arg;

    static uint8_t payload[FRAME_MAX];

    while(!T.stop) {
        uint8_t hdr[HDR_LEN];

        if(recv_all(hdr, sizeof hdr) != 0)
            break;

        size_t len = (size_t)hdr[0] | ((size_t)hdr[1] << 8);
        uint8_t ch = hdr[2];

        if(len > FRAME_MAX)
            break;      /* desynchronised; the stream is no longer parseable */

        if(len && recv_all(payload, len) != 0)
            break;

        T.st.bytes_in += (uint32_t)(HDR_LEN + len);
        T.st.frames_in++;

        switch(ch) {
            case POP_CH_CONTROL: handle_control(payload, len); break;
            case POP_CH_BULK:    handle_bulk(payload, len);    break;
            case POP_CH_RPC:
            case POP_CH_PRESENCE:
                queue_message(ch, payload, len);
                break;

            default: break;
        }
    }

    T.up = false;

    /* Release waiters so a dropped connection is an error, not a hang. */
    sem_signal(&T.bulk_done);
    sem_signal(&T.pong);
    return NULL;
}

/* --- public --------------------------------------------------------------- */

int pop_transport_connect(uint32_t ip, uint16_t port) {
    if(T.up)
        return 0;

    pop_transport_close();      /* reap a reader whose connection dropped */

    memset(&T, 0, sizeof T);

    T.sock = socket(AF_INET, SOCK_STREAM, 0);

    if(T.sock < 0)
        return -1;

    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(port) };
    addr.sin_addr.s_addr = htonl(ip);

    if(connect(T.sock, (struct sockaddr *)&addr, sizeof addr) < 0) {
        close(T.sock);
        T.sock = -1;
        return -1;
    }

    mutex_init(&T.send_lock, MUTEX_TYPE_NORMAL);
    mutex_init(&T.bulk_lock, MUTEX_TYPE_NORMAL);
    mutex_init(&T.bulk_state, MUTEX_TYPE_NORMAL);
    mutex_init(&T.msg_lock, MUTEX_TYPE_NORMAL);

    /* Don't surface the previous session's messages after a reconnect. */
    T.msg_head = T.msg_tail = 0;
    sem_init(&T.bulk_done, 0);
    sem_init(&T.pong, 0);

    T.st.window_bytes = WINDOW_MIN;
    T.bulk_mode = false;
    T.up = true;
    T.stop = false;
    T.reader = thd_create(0, reader_thread, NULL);

    uint8_t hello = POP_CTL_HELLO;
    send_frame(POP_CH_CONTROL, 0, &hello, 1);

    pop_wire_log("transport: connected, window %lu bytes",
                 (unsigned long)T.st.window_bytes);
    return 0;
}

void pop_transport_close(void) {
    if(!T.reader)
        return;

    T.stop = true;

    if(T.sock >= 0) {
        shutdown(T.sock, SHUT_RDWR);
        close(T.sock);
        T.sock = -1;
    }

    thd_join(T.reader, NULL);
    T.reader = NULL;
    T.up = false;
}

bool pop_transport_up(void) {
    return T.up;
}

void pop_transport_pause_bulk(bool paused) {
    T.bulk_paused = paused;
    T.st.bulk_paused = paused;
}

int pop_transport_ping(uint32_t timeout_ms) {
    if(!T.up)
        return -1;

    uint32_t seq = ++T.ping_seq;
    uint8_t msg[5] = {
        POP_CTL_PING,
        (uint8_t)seq, (uint8_t)(seq >> 8), (uint8_t)(seq >> 16), (uint8_t)(seq >> 24)
    };

    T.ping_sent_ms = now_ms();

    if(send_frame(POP_CH_CONTROL, 0, msg, sizeof msg) != 0)
        return -1;

    if(sem_wait_timed(&T.pong, (int)timeout_ms) < 0)
        return -1;

    return (int)T.st.rtt_ms;
}

int pop_transport_get_asset(pop_asset_id_t id, void *buf, size_t cap) {
    if(!T.up || cap > INT32_MAX)
        return -1;

    mutex_lock(&T.bulk_lock);
    bulk_begin(id, buf, (uint32_t)cap, 0, 0);

    uint64_t t0 = now_ms();
    int result = -1;
    uint32_t requested = 0;

    /* Pull in windows; each bounds how much the server can queue ahead of a
     * control frame. */
    for(;;) {
        while(T.bulk_paused && T.up)
            thd_sleep(10);

        if(!T.up)
            break;

        mutex_lock(&T.bulk_state);
        uint32_t total = T.bulk_total, got = T.bulk_got;
        bool miss = T.bulk_miss;
        mutex_unlock(&T.bulk_state);

        if(miss || (total && total > cap))
            break;

        if(total && got >= total) {
            result = (int)got;
            break;
        }

        uint32_t want = T.st.window_bytes;

        if(total)
            want = (requested < total) ? total - requested : 0;
        if(want > T.st.window_bytes)
            want = T.st.window_bytes;
        if(want > cap - requested)
            want = (uint32_t)cap - requested;

        if(want) {
            mutex_lock(&T.bulk_state);
            T.bulk_req_end = requested + want;
            mutex_unlock(&T.bulk_state);

            if(send_bulk_req(id, requested, want) != 0)
                break;

            requested += want;
        }
        else if(!total) {
            break;      /* buffer full and the server never said how big */
        }

        if(sem_wait_timed(&T.bulk_done, 10000) < 0)
            break;
    }

    bulk_end();

    /* Resize the window to ~0.25 s of measured bandwidth, capped by mode. */
    uint32_t ms = (uint32_t)(now_ms() - t0);

    if(result > 0 && ms > 0) {
        uint32_t kbps = (uint32_t)((uint64_t)result * 8 / ms);
        uint32_t w = (uint32_t)((uint64_t)kbps * 1000 / 8 / 4);
        uint32_t ceiling = T.bulk_mode ? WINDOW_MAX : WINDOW_RESPONSIVE;

        if(w < WINDOW_MIN) w = WINDOW_MIN;
        if(w > ceiling)    w = ceiling;

        T.st.bandwidth_kbps = kbps;
        T.st.window_bytes = w;
    }

    mutex_unlock(&T.bulk_lock);
    return result;
}

int pop_transport_get_range(pop_asset_id_t id, uint32_t expected_total,
                            uint32_t offset, void *buf, uint32_t length) {
    if(!T.up || !length || length > INT32_MAX || offset > expected_total
       || length > expected_total - offset)
        return -1;

    mutex_lock(&T.bulk_lock);
    bulk_begin(id, buf, length, offset, offset + length);

    int result = -1;

    if(send_bulk_req(id, offset, length) == 0
       && sem_wait_timed(&T.bulk_done, 10000) == 0) {
        mutex_lock(&T.bulk_state);

        if(!T.bulk_miss && T.bulk_total == expected_total && T.bulk_got == length)
            result = (int)length;

        mutex_unlock(&T.bulk_state);
    }

    bulk_end();
    mutex_unlock(&T.bulk_lock);
    return result;
}

int pop_transport_send(uint8_t channel, const void *data, size_t len) {
    if(!T.up || len > FRAME_MAX
       || (channel != POP_CH_RPC && channel != POP_CH_PRESENCE))
        return -1;

    return send_frame(channel, 0, data, len);
}

int pop_transport_recv(uint8_t *channel, void *buf, size_t cap) {
    mutex_lock(&T.msg_lock);

    if(T.msg_head == T.msg_tail) {
        mutex_unlock(&T.msg_lock);
        return 0;
    }

    uint32_t len = (uint32_t)T.msg[T.msg_tail % POP_MSG_QUEUE_BYTES]
                 | ((uint32_t)T.msg[(T.msg_tail + 1) % POP_MSG_QUEUE_BYTES] << 8);
    uint8_t ch = T.msg[(T.msg_tail + 2) % POP_MSG_QUEUE_BYTES];

    if(len > cap) {
        /* Consume it anyway, or it wedges the head of the queue. */
        T.msg_tail += len + 3;
        mutex_unlock(&T.msg_lock);
        return -1;
    }

    for(uint32_t i = 0; i < len; i++)
        ((uint8_t *)buf)[i] = T.msg[(T.msg_tail + 3 + i) % POP_MSG_QUEUE_BYTES];

    T.msg_tail += len + 3;
    mutex_unlock(&T.msg_lock);

    if(channel)
        *channel = ch;

    return (int)len;
}

uint32_t pop_transport_dropped(void) {
    return T.msg_dropped;
}

void pop_transport_bulk_mode(bool on) {
    T.bulk_mode = on;

    if(!on && T.st.window_bytes > WINDOW_RESPONSIVE)
        T.st.window_bytes = WINDOW_RESPONSIVE;   /* shrink immediately */
}

void pop_transport_stats(pop_transport_stats_t *out) {
    *out = T.st;
}
