/*
 * CAN bus host bridge over a QEMU chardev: can-host-chardev
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A can-bus client that speaks a small framed binary protocol over any
 * chardev, so mocks and loggers on the host (Python, C++) take part in
 * an emulated CAN bus without a host CAN interface (no vcan, no network
 * change), e.g.
 *
 *   -object can-bus,id=can0
 *   -chardev socket,id=cm,path=/tmp/can0.sock,server=on,wait=off
 *   -object can-host-chardev,id=cmh,canbus=can0,chardev=cm
 *
 * (or socket,host=127.0.0.1,port=N: bind the loopback address only).
 * The bridge refuses a chardev that could be reachable from off the PC:
 * a socket chardev is accepted only on a UNIX socket or a loopback inet
 * address (127.0.0.0/8, ::1, "localhost"; listening or connecting), and
 * the local kinds (pipe, file, stdio, pty, serial, parallel, null,
 * ringbuf/memory) are accepted; tcp on any other or an empty address,
 * udp, fd, vsock, mux and the rest are refused. allow-non-local=on lifts
 * this. It is DANGEROUS: frame injection into the guest's CAN bus and
 * its traffic would then be open to whoever reaches the address. Note
 * that a listening chardev has already bound when the bridge refuses
 * it: the refusal makes QEMU exit (command line) or the object-add fail
 * and nothing is ever bridged, but the chardev itself is not removed.
 * Written for the J784S4 MCAN model; new code, no code taken.
 *
 * Protocol, version 1.0, all little-endian. Every message:
 *   u16 len (bytes after this field, >= 10), u8 type, u8 flags,
 *   u64 vtime_ns (QEMU_CLOCK_VIRTUAL), body[len - 10]
 * Types:
 *   0x01 HELLO, both ways, first message: u16 major, u16 minor, u32 caps
 *        (bit 0 FD, 1 ERROR events, 2 scheduled injection, 3 TX echo),
 *        u8 name_len, name. QEMU sends it on connect with the bridge's
 *        name (property name, else the can-bus id); the client's caps
 *        enable TX echo. A client may skip it.
 *   0x02 FRAME: u32 can_id (SocketCAN: bit 31 EFF, 30 RTR, 29 ERR),
 *        u8 len (0-8, FD 0-64 valid lengths), u8 fflags (0x01 BRS,
 *        0x02 ESI, 0x04 FDF), u16 src, data[len]. QEMU -> client: vtime
 *        when the frame went on the bus, src = the sender's index on the
 *        bus. Client -> QEMU: vtime 0 = now, else the virtual time at
 *        which to put it on the bus (late: at once).
 *        Header flags QEMU -> client: 0x01 ECHO (the client's own frame,
 *        echoed at its injection time, caps bit 3), 0x02 LATE (it came
 *        after its requested vtime).
 *   0x03 ERROR: u32 state (0 error active/restart, 1 warning, 2 error
 *        passive, 3 bus-off), u8 target (bus index, 0xFF all), and
 *        optionally u8 tec, u8 rec (else 0/96/128/255 and 0). Client ->
 *        QEMU: put the controller(s) in that state (now or at vtime);
 *        QEMU -> client: controller target changed its state.
 *   0x04 TIME: client -> QEMU asks for the virtual time, QEMU answers
 *        with a TIME; an optional u64 period_ns in the request (0 stops)
 *        makes QEMU send one every period_ns of virtual time.
 *   0x05 DROP, QEMU -> client: u32 count of frames from the bus dropped
 *        since the last DROP (no client connected, or the queue full).
 *        Header flag 0x04 REFUSED: instead the count of the client's own
 *        FRAME/ERROR messages refused because 4096 scheduled ones are
 *        pending (sent at once).
 * TIME periods below 1 us (virtual) are raised to 1 us. A client's
 * pending scheduled messages are discarded when it disconnects.
 * Unknown types are skipped by their length.
 *
 * The guest is never blocked: frames to the client go through a bounded
 * queue (64 KiB) written without blocking; what doesn't fit is dropped
 * and counted. One client per chardev; several bridges can sit on one
 * can-bus (a mock and a logger). While a client is connected the bridge
 * acknowledges frames (a controller's no-ack-error sees a receiver).
 *
 * Limits: no migration state; while a bridge is attached it registers a
 * migration blocker, so migrate and savevm fail with its reason. No lockstep: a mock slower
 * than its own deadline gets its frame in late (flag LATE in the echo).
 */

#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/timer.h"
#include "qemu/bswap.h"
#include "qapi/error.h"
#include "chardev/char.h"
#include "chardev/char-fe.h"
#include "qapi/qapi-visit-sockets.h"
#include "qapi/qobject-input-visitor.h"
#include "qapi/visitor.h"
#include "qobject/qobject.h"
#include "qom/qom-qobject.h"
#include "migration/blocker.h"
#include "qom/object_interfaces.h"
#include "net/can_emu.h"
#include "net/can_host.h"

#define TYPE_CAN_HOST_CHARDEV "can-host-chardev"
OBJECT_DECLARE_SIMPLE_TYPE(CanHostChardev, CAN_HOST_CHARDEV)

#define QCAN_MAJOR          1
#define QCAN_MINOR          0
#define QCAN_HELLO          0x01
#define QCAN_FRAME          0x02
#define QCAN_ERROR          0x03
#define QCAN_TIME           0x04
#define QCAN_DROP           0x05
#define QCAN_CAP_FD         0x1
#define QCAN_CAP_ERROR      0x2
#define QCAN_CAP_SCHED      0x4
#define QCAN_CAP_ECHO       0x8
#define QCAN_F_ECHO         0x01
#define QCAN_F_LATE         0x02
#define QCAN_F_REFUSED      0x04
#define QCAN_SCHED_MAX      4096
#define QCAN_PERIOD_MIN     1000    /* ns of virtual time: 1 us */
#define QCAN_FF_BRS         0x01
#define QCAN_FF_ESI         0x02
#define QCAN_FF_FDF         0x04
#define QCAN_HDR            12      /* len, type, flags, vtime */
#define QCAN_MSG_MAX        (QCAN_HDR + 8 + 64 + 255)
#define QCAN_TXQ_SIZE       65536

typedef struct QCanSched {
    int64_t vtime;
    uint8_t type;           /* QCAN_FRAME or QCAN_ERROR */
    qemu_can_frame frame;
    CanBusErrorState st;
    int target;
    uint8_t tec, rec;
} QCanSched;

struct CanHostChardev {
    CanHostState parent;

    CharFrontend chr;
    char *chr_name;
    char *name;
    bool fd;
    bool allow_non_local;

    bool connected;
    bool warned;
    uint32_t peer_caps;
    uint8_t txq[QCAN_TXQ_SIZE];
    uint32_t txq_head, txq_len;
    guint watch;
    uint32_t dropped;

    uint8_t rx[QCAN_MSG_MAX];
    uint32_t rxlen;
    uint32_t skip;

    GQueue sched;           /* QCanSched, sorted by vtime */
    uint32_t refused;       /* client messages refused, not yet told */
    Error *migration_blocker;
    QEMUTimer *sched_timer;
    QEMUTimer *time_timer;
    int64_t time_period;
};

static int64_t qcan_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static void qcan_warn(CanHostChardev *s, const char *msg)
{
    if (!s->warned) {
        warn_report("can-host-chardev %s: %s (further warnings of this "
                    "connection suppressed)", s->chr_name, msg);
        s->warned = true;
    }
}

static void qcan_flush(CanHostChardev *s);

static gboolean qcan_watch_cb(void *do_not_use, GIOCondition cond,
                              void *opaque)
{
    CanHostChardev *s = opaque;

    s->watch = 0;
    qcan_flush(s);
    return G_SOURCE_REMOVE;
}

static void qcan_flush(CanHostChardev *s)
{
    while (s->connected && s->txq_len) {
        uint32_t chunk = MIN(s->txq_len, QCAN_TXQ_SIZE - s->txq_head);
        int n = qemu_chr_fe_write(&s->chr, s->txq + s->txq_head, chunk);

        if (n <= 0) {
            break;
        }
        s->txq_head = (s->txq_head + n) % QCAN_TXQ_SIZE;
        s->txq_len -= n;
    }
    if (s->connected && s->txq_len && !s->watch) {
        s->watch = qemu_chr_fe_add_watch(&s->chr, G_IO_OUT | G_IO_HUP,
                                         qcan_watch_cb, s);
    }
}

static bool qcan_enqueue(CanHostChardev *s, const uint8_t *msg, uint32_t len)
{
    if (!s->connected || QCAN_TXQ_SIZE - s->txq_len < len) {
        return false;
    }
    for (uint32_t i = 0; i < len; i++) {
        s->txq[(s->txq_head + s->txq_len + i) % QCAN_TXQ_SIZE] = msg[i];
    }
    s->txq_len += len;
    return true;
}

/* Build a message in buf; returns its total size. */
static uint32_t qcan_msg(uint8_t *buf, uint8_t type, uint8_t flags,
                         int64_t vtime, const uint8_t *body, uint32_t blen)
{
    stw_le_p(buf, 10 + blen);
    buf[2] = type;
    buf[3] = flags;
    stq_le_p(buf + 4, vtime);
    if (blen) {     /* body may be NULL then; memcpy's never is (UBSan) */
        memcpy(buf + QCAN_HDR, body, blen);
    }
    return QCAN_HDR + blen;
}

static bool qcan_send_t(CanHostChardev *s, uint8_t type, uint8_t flags,
                        int64_t vtime, const uint8_t *body, uint32_t blen)
{
    uint8_t buf[QCAN_MSG_MAX];
    uint32_t n = qcan_msg(buf, type, flags, vtime, body, blen);
    bool ok = qcan_enqueue(s, buf, n);

    qcan_flush(s);
    return ok;
}

static bool qcan_send(CanHostChardev *s, uint8_t type, uint8_t flags,
                      const uint8_t *body, uint32_t blen)
{
    return qcan_send_t(s, type, flags, qcan_now(), body, blen);
}

/* A client message refused because QCAN_SCHED_MAX are pending. */
static void qcan_send_refused(CanHostChardev *s)
{
    uint8_t b[4];

    s->refused++;
    stl_le_p(b, s->refused);
    if (qcan_send(s, QCAN_DROP, QCAN_F_REFUSED, b, 4)) {
        s->refused = 0;
    }
}

static void qcan_send_drop(CanHostChardev *s)
{
    uint8_t b[4];

    stl_le_p(b, s->dropped);
    if (qcan_send(s, QCAN_DROP, 0, b, 4)) {
        s->dropped = 0;
    }
}

/* A frame to the client; counted as dropped if it can't be queued. */
static void qcan_send_frame(CanHostChardev *s, const qemu_can_frame *f,
                            uint16_t src, uint8_t flags, int64_t vtime)
{
    uint8_t b[8 + 64];
    uint8_t len = MIN(f->can_dlc, (f->flags & QEMU_CAN_FRMF_TYPE_FD) ?
                                  64 : 8);
    uint8_t ff = 0;

    if (s->dropped && s->connected) {
        qcan_send_drop(s);
    }
    if (f->flags & QEMU_CAN_FRMF_BRS) {
        ff |= QCAN_FF_BRS;
    }
    if (f->flags & QEMU_CAN_FRMF_ESI) {
        ff |= QCAN_FF_ESI;
    }
    if (f->flags & QEMU_CAN_FRMF_TYPE_FD) {
        ff |= QCAN_FF_FDF;
    }
    stl_le_p(b, f->can_id);
    b[4] = len;
    b[5] = ff;
    stw_le_p(b + 6, src);
    memcpy(b + 8, f->data, len);
    if (s->dropped || !qcan_send_t(s, QCAN_FRAME, flags, vtime, b,
                                   8 + len)) {
        s->dropped++;
    }
}

static void qcan_send_hello(CanHostChardev *s)
{
    uint8_t b[9 + 255];
    const char *name = s->name;
    const char *busname;
    size_t nlen;

    if (!name) {
        busname = object_get_canonical_path_component(OBJECT(s->parent.bus));
        name = busname ? busname : "";
    }
    nlen = MIN(strlen(name), 255);
    stw_le_p(b, QCAN_MAJOR);
    stw_le_p(b + 2, QCAN_MINOR);
    stl_le_p(b + 4, (s->fd ? QCAN_CAP_FD : 0) | QCAN_CAP_ERROR |
             QCAN_CAP_SCHED | QCAN_CAP_ECHO);
    b[8] = nlen;
    memcpy(b + 9, name, nlen);
    qcan_send(s, QCAN_HELLO, 0, b, 9 + nlen);
}

static void qcan_send_time(CanHostChardev *s)
{
    qcan_send(s, QCAN_TIME, 0, NULL, 0);
}

/* ---- the can-bus side ---- */

static bool qcan_can_receive(CanBusClientState *client)
{
    return true;
}

static ssize_t qcan_receive(CanBusClientState *client,
                            const qemu_can_frame *frames, size_t cnt)
{
    CanHostChardev *s = container_of(client, CanHostChardev,
                                     parent.bus_client);
    CanBusClientState *sender = can_bus_current_sender(client->bus);
    int src = sender ? can_bus_client_index(sender) : -1;

    for (size_t i = 0; i < cnt; i++) {
        if ((frames[i].flags & QEMU_CAN_FRMF_TYPE_FD) && !s->fd) {
            continue;
        }
        qcan_send_frame(s, &frames[i], src < 0 ? 0xffff : src, 0,
                        can_bus_current_send_vtime(client->bus));
    }
    return s->connected ? 1 : 0;
}

static void qcan_error_state_changed(CanBusClientState *client,
                                     CanBusClientState *from,
                                     CanBusErrorState st, uint8_t tec,
                                     uint8_t rec)
{
    CanHostChardev *s = container_of(client, CanHostChardev,
                                     parent.bus_client);
    int idx = can_bus_client_index(from);
    uint8_t b[7];

    stl_le_p(b, st);
    b[4] = idx < 0 ? 0xff : idx;
    b[5] = tec;
    b[6] = rec;
    qcan_send(s, QCAN_ERROR, 0, b, 7);
}

static CanBusClientInfo qcan_bus_client_info = {
    .can_receive = qcan_can_receive,
    .receive = qcan_receive,
    .error_state_changed = qcan_error_state_changed,
};

/* ---- the client side ---- */

static void qcan_apply(CanHostChardev *s, QCanSched *e, bool late)
{
    CanBusClientState *bc = &s->parent.bus_client;
    int64_t now = qcan_now();

    if (e->type == QCAN_ERROR) {
        can_bus_inject_error_state(bc, e->target, e->st, e->tec, e->rec);
        return;
    }

    can_bus_client_send(bc, &e->frame, 1);
    if (s->peer_caps & QCAN_CAP_ECHO) {
        int idx = can_bus_client_index(bc);

        qcan_send_frame(s, &e->frame, idx < 0 ? 0xffff : idx,
                        QCAN_F_ECHO | (late ? QCAN_F_LATE : 0), now);
    }
}

static gint qcan_sched_cmp(gconstpointer a, gconstpointer b, gpointer opaque)
{
    const QCanSched *x = a, *y = b;

    return x->vtime < y->vtime ? -1 : x->vtime > y->vtime;
}

static void qcan_sched_arm(CanHostChardev *s)
{
    if (!g_queue_is_empty(&s->sched)) {
        timer_mod(s->sched_timer,
                  ((QCanSched *)g_queue_peek_head(&s->sched))->vtime);
    } else {
        timer_del(s->sched_timer);
    }
}

static void qcan_sched_timer(void *opaque)
{
    CanHostChardev *s = opaque;
    int64_t now = qcan_now();

    while (!g_queue_is_empty(&s->sched) &&
           ((QCanSched *)g_queue_peek_head(&s->sched))->vtime <= now) {
        QCanSched *e = g_queue_pop_head(&s->sched);

        qcan_apply(s, e, false);
        g_free(e);
    }
    qcan_sched_arm(s);
}

static void qcan_submit(CanHostChardev *s, QCanSched *e)
{
    int64_t now = qcan_now();
    QCanSched *tail;

    if (e->vtime == 0 || e->vtime <= now) {
        qcan_apply(s, e, e->vtime != 0 && e->vtime < now);
        g_free(e);
        return;
    }
    if (s->sched.length >= QCAN_SCHED_MAX) {
        qcan_warn(s, "schedule full (4096 pending), message refused");
        qcan_send_refused(s);
        g_free(e);
        return;
    }
    tail = g_queue_peek_tail(&s->sched);
    if (!tail || tail->vtime <= e->vtime) {
        g_queue_push_tail(&s->sched, e);    /* the usual case: O(1) */
    } else {
        g_queue_insert_sorted(&s->sched, e, qcan_sched_cmp, NULL);
    }
    qcan_sched_arm(s);
}

static void qcan_rx_frame(CanHostChardev *s, int64_t vtime,
                          const uint8_t *b, uint32_t blen)
{
    QCanSched *e;
    uint8_t len, ff;

    if (blen < 8) {
        qcan_warn(s, "FRAME too short");
        return;
    }
    len = b[4];
    ff = b[5];
    if (blen < 8u + len || len > 64 ||
        (!(ff & QCAN_FF_FDF) && len > 8) ||
        can_dlc2len(can_len2dlc(len)) != len) {
        qcan_warn(s, "FRAME with a bad length");
        return;
    }
    if ((ff & QCAN_FF_FDF) && !s->fd) {
        qcan_warn(s, "FD FRAME with fd=off");
        return;
    }
    e = g_new0(QCanSched, 1);
    e->type = QCAN_FRAME;
    e->vtime = vtime;
    e->frame.can_id = ldl_le_p(b);
    e->frame.can_dlc = len;
    if (ff & QCAN_FF_FDF) {
        e->frame.flags |= QEMU_CAN_FRMF_TYPE_FD;
        if (ff & QCAN_FF_BRS) {
            e->frame.flags |= QEMU_CAN_FRMF_BRS;
        }
        if (ff & QCAN_FF_ESI) {
            e->frame.flags |= QEMU_CAN_FRMF_ESI;
        }
    }
    memcpy(e->frame.data, b + 8, len);
    qcan_submit(s, e);
}

static void qcan_rx_error(CanHostChardev *s, int64_t vtime,
                          const uint8_t *b, uint32_t blen)
{
    static const uint8_t def_tec[] = { 0, 96, 128, 255 };
    QCanSched *e;
    uint32_t st;

    st = blen >= 5 ? ldl_le_p(b) : UINT32_MAX;
    if (st > CAN_BUS_ERR_BUS_OFF) {
        qcan_warn(s, "bad ERROR");
        return;
    }
    e = g_new0(QCanSched, 1);
    e->type = QCAN_ERROR;
    e->vtime = vtime;
    e->st = st;
    e->target = b[4] == 0xff ? -1 : b[4];
    e->tec = blen >= 7 ? b[5] : def_tec[st];
    e->rec = blen >= 7 ? b[6] : 0;
    qcan_submit(s, e);
}

static void qcan_time_timer(void *opaque)
{
    CanHostChardev *s = opaque;

    qcan_send_time(s);
    if (s->time_period) {
        timer_mod(s->time_timer, qcan_now() + s->time_period);
    }
}

static void qcan_rx_msg(CanHostChardev *s, const uint8_t *m, uint32_t n)
{
    uint8_t type = m[2];
    int64_t vtime = ldq_le_p(m + 4);
    const uint8_t *b = m + QCAN_HDR;
    uint32_t blen = n - QCAN_HDR;

    switch (type) {
    case QCAN_HELLO:
        if (blen >= 8) {
            if (lduw_le_p(b) != QCAN_MAJOR) {
                qcan_warn(s, "client protocol major version is not 1");
            }
            s->peer_caps = ldl_le_p(b + 4);
        }
        break;
    case QCAN_FRAME:
        qcan_rx_frame(s, vtime, b, blen);
        break;
    case QCAN_ERROR:
        qcan_rx_error(s, vtime, b, blen);
        break;
    case QCAN_TIME:
        qcan_send_time(s);
        if (blen >= 8) {
            s->time_period = ldq_le_p(b);
            if (s->time_period > 0) {
                s->time_period = MAX(s->time_period, QCAN_PERIOD_MIN);
                timer_mod(s->time_timer, qcan_now() + s->time_period);
            } else {
                s->time_period = 0;
                timer_del(s->time_timer);
            }
        }
        break;
    default:
        break;      /* unknown: skipped */
    }
}

static int qcan_chr_can_read(void *opaque)
{
    CanHostChardev *s = opaque;

    return s->skip ? MIN(s->skip, 4096) : sizeof(s->rx) - s->rxlen;
}

static void qcan_chr_read(void *opaque, const uint8_t *buf, int size)
{
    CanHostChardev *s = opaque;

    while (size > 0) {
        uint32_t need, take;

        if (s->skip) {
            take = MIN(s->skip, (uint32_t)size);
            s->skip -= take;
            buf += take;
            size -= take;
            continue;
        }
        need = s->rxlen < 2 ? 2 : 2 + lduw_le_p(s->rx);
        take = MIN(need - s->rxlen, (uint32_t)size);
        memcpy(s->rx + s->rxlen, buf, take);
        s->rxlen += take;
        buf += take;
        size -= take;
        if (s->rxlen < 2) {
            continue;
        }
        need = 2 + lduw_le_p(s->rx);
        if (need < QCAN_HDR || need > sizeof(s->rx)) {
            if (need < QCAN_HDR) {
                qcan_warn(s, "message shorter than its header");
            }
            s->skip = need - s->rxlen;
            s->rxlen = 0;
            continue;
        }
        if (s->rxlen == need) {
            qcan_rx_msg(s, s->rx, need);
            s->rxlen = 0;
        }
    }
}

static void qcan_chr_event(void *opaque, QEMUChrEvent event)
{
    CanHostChardev *s = opaque;

    switch (event) {
    case CHR_EVENT_OPENED:
        s->connected = true;
        s->warned = false;
        s->peer_caps = 0;
        s->txq_head = s->txq_len = 0;
        s->rxlen = s->skip = 0;
        qcan_send_hello(s);
        if (s->dropped) {
            qcan_send_drop(s);
        }
        break;
    case CHR_EVENT_CLOSED:
        s->connected = false;
        s->txq_len = 0;
        s->time_period = 0;
        timer_del(s->time_timer);
        /* the client's scheduled frames and errors die with it */
        g_queue_clear_full(&s->sched, g_free);
        timer_del(s->sched_timer);
        s->refused = 0;
        if (s->watch) {
            g_source_remove(s->watch);
            s->watch = 0;
        }
        break;
    default:
        break;
    }
}

/* ---- the object ---- */

static bool qcan_host_is_loopback(const char *host)
{
    struct in_addr a4;
    struct in6_addr a6;

    if (!host || !*host) {
        return false;           /* empty: every interface */
    }
    if (!strcmp(host, "localhost")) {
        return true;
    }
    if (inet_pton(AF_INET, host, &a4) == 1) {
        return (ntohl(a4.s_addr) >> 24) == 127;
    }
    if (inet_pton(AF_INET6, host, &a6) == 1) {
        if (IN6_IS_ADDR_LOOPBACK(&a6)) {
            return true;
        }
        return IN6_IS_ADDR_V4MAPPED(&a6) && a6.s6_addr[12] == 127;
    }
    return false;               /* any other name: could resolve anywhere */
}

/* True if @chr cannot be reached from off the PC; else sets @errp. */
static bool qcan_chr_is_local(Chardev *chr, Error **errp)
{
    static const char *const local_types[] = {
        TYPE_CHARDEV_PIPE, TYPE_CHARDEV_FILE, TYPE_CHARDEV_STDIO,
        TYPE_CHARDEV_PTY, TYPE_CHARDEV_SERIAL, TYPE_CHARDEV_PARALLEL,
        TYPE_CHARDEV_NULL, TYPE_CHARDEV_RINGBUF,
    };
    const char *id = chr->label;
    QObject *qobj;
    Visitor *v;
    SocketAddress *addr = NULL;
    bool ok = false;
    size_t i;

    for (i = 0; i < ARRAY_SIZE(local_types); i++) {
        if (object_dynamic_cast(OBJECT(chr), local_types[i])) {
            return true;
        }
    }
    if (!object_dynamic_cast(OBJECT(chr), TYPE_CHARDEV_SOCKET)) {
        error_setg(errp, "can-host-chardev: chardev '%s' (%s) could be "
                   "reachable from off this PC; use a UNIX socket or "
                   "host=127.0.0.1 (allow-non-local=on overrides this, "
                   "dangerous)", id, object_get_typename(OBJECT(chr)));
        return false;
    }
    qobj = object_property_get_qobject(OBJECT(chr), "addr", NULL);
    if (qobj) {
        v = qobject_input_visitor_new(qobj);
        visit_type_SocketAddress(v, NULL, &addr, NULL);
        visit_free(v);
        qobject_unref(qobj);
    }
    if (addr) {
        switch (addr->type) {
        case SOCKET_ADDRESS_TYPE_UNIX:
            ok = true;
            break;
        case SOCKET_ADDRESS_TYPE_INET:
            ok = qcan_host_is_loopback(addr->u.inet.host);
            break;
        default:
            break;              /* fd, vsock: unknown reach */
        }
    }
    if (!ok) {
        error_setg(errp, "can-host-chardev: socket chardev '%s' is not on "
                   "a UNIX socket or a loopback address (127.0.0.0/8, ::1) "
                   "and could be reachable from off this PC; use "
                   "host=127.0.0.1 or path=... (allow-non-local=on "
                   "overrides this, dangerous)", id);
    }
    qapi_free_SocketAddress(addr);
    return ok;
}

static void can_host_chardev_connect(CanHostState *ch, Error **errp)
{
    CanHostChardev *s = CAN_HOST_CHARDEV(ch);
    Chardev *chr;

    if (!s->chr_name) {
        error_setg(errp, "can-host-chardev: 'chardev' property not set");
        return;
    }
    chr = qemu_chr_find(s->chr_name);
    if (!chr) {
        error_setg(errp, "can-host-chardev: chardev '%s' not found",
                   s->chr_name);
        return;
    }
    if (!s->allow_non_local && !qcan_chr_is_local(chr, errp)) {
        return;
    }
    if (s->allow_non_local) {
        warn_report("can-host-chardev: allow-non-local=on: the CAN bus "
                    "behind chardev '%s' may be reachable from off this PC",
                    s->chr_name);
    }
    if (!qemu_chr_fe_init(&s->chr, chr, errp)) {
        return;
    }
    ch->bus_client.info = &qcan_bus_client_info;
    ch->bus_client.fd_mode = s->fd;
    s->sched_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, qcan_sched_timer, s);
    s->time_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, qcan_time_timer, s);
    error_setg(&s->migration_blocker, "can-host-chardev '%s' has no "
               "migration state (its client connection, scheduled frames "
               "and queue would be lost)", s->chr_name);
    if (migrate_add_blocker(&s->migration_blocker, errp) < 0) {
        qemu_chr_fe_deinit(&s->chr, false);
        timer_free(s->sched_timer);
        timer_free(s->time_timer);
        s->sched_timer = s->time_timer = NULL;
        return;
    }
    qemu_chr_fe_set_handlers(&s->chr, qcan_chr_can_read, qcan_chr_read,
                             qcan_chr_event, NULL, s, NULL, true);
}

static void can_host_chardev_disconnect(CanHostState *ch)
{
    CanHostChardev *s = CAN_HOST_CHARDEV(ch);

    if (s->watch) {
        g_source_remove(s->watch);
        s->watch = 0;
    }
    qemu_chr_fe_deinit(&s->chr, false);
    if (s->sched_timer) {
        timer_free(s->sched_timer);
        s->sched_timer = NULL;
    }
    if (s->time_timer) {
        timer_free(s->time_timer);
        s->time_timer = NULL;
    }
    g_queue_clear_full(&s->sched, g_free);
    s->connected = false;
    migrate_del_blocker(&s->migration_blocker);
}

static char *qcan_get_chardev(Object *obj, Error **errp)
{
    return g_strdup(CAN_HOST_CHARDEV(obj)->chr_name);
}

static void qcan_set_chardev(Object *obj, const char *value, Error **errp)
{
    CanHostChardev *s = CAN_HOST_CHARDEV(obj);

    if (qemu_chr_fe_backend_connected(&s->chr)) {
        error_setg(errp, "can-host-chardev: chardev already connected");
        return;
    }
    g_free(s->chr_name);
    s->chr_name = g_strdup(value);
}

static char *qcan_get_name(Object *obj, Error **errp)
{
    return g_strdup(CAN_HOST_CHARDEV(obj)->name);
}

static void qcan_set_name(Object *obj, const char *value, Error **errp)
{
    CanHostChardev *s = CAN_HOST_CHARDEV(obj);

    g_free(s->name);
    s->name = g_strdup(value);
}

static bool qcan_get_fd(Object *obj, Error **errp)
{
    return CAN_HOST_CHARDEV(obj)->fd;
}

static void qcan_set_fd(Object *obj, bool value, Error **errp)
{
    CAN_HOST_CHARDEV(obj)->fd = value;
}

static bool qcan_get_anl(Object *obj, Error **errp)
{
    return CAN_HOST_CHARDEV(obj)->allow_non_local;
}

static void qcan_set_anl(Object *obj, bool value, Error **errp)
{
    CAN_HOST_CHARDEV(obj)->allow_non_local = value;
}

static void can_host_chardev_instance_init(Object *obj)
{
    CAN_HOST_CHARDEV(obj)->fd = true;
}

static void can_host_chardev_finalize(Object *obj)
{
    CanHostChardev *s = CAN_HOST_CHARDEV(obj);

    g_free(s->chr_name);
    g_free(s->name);
}

static void can_host_chardev_class_init(ObjectClass *klass,
                                        const void *class_data G_GNUC_UNUSED)
{
    CanHostClass *chc = CAN_HOST_CLASS(klass);

    object_class_property_add_str(klass, "chardev", qcan_get_chardev,
                                  qcan_set_chardev);
    object_class_property_add_str(klass, "name", qcan_get_name,
                                  qcan_set_name);
    object_class_property_add_bool(klass, "fd", qcan_get_fd, qcan_set_fd);
    object_class_property_add_bool(klass, "allow-non-local", qcan_get_anl,
                                   qcan_set_anl);
    object_class_property_set_description(klass, "allow-non-local",
        "DANGEROUS: accept a chardev that may be reachable from off this "
        "PC (tcp on a non-loopback address, udp, ...)");
    chc->connect = can_host_chardev_connect;
    chc->disconnect = can_host_chardev_disconnect;
}

static const TypeInfo can_host_chardev_info = {
    .parent = TYPE_CAN_HOST,
    .name = TYPE_CAN_HOST_CHARDEV,
    .instance_size = sizeof(CanHostChardev),
    .instance_init = can_host_chardev_instance_init,
    .instance_finalize = can_host_chardev_finalize,
    .class_init = can_host_chardev_class_init,
};

static void can_host_chardev_register_types(void)
{
    type_register_static(&can_host_chardev_info);
}

type_init(can_host_chardev_register_types);
