/*
 * QTest for can-host-chardev, the CAN bus bridge over a chardev
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * j784s4-evm with main_mcan0 on can-bus can0 and a can-host-chardev on
 * a UNIX socket in a temp dir (QEMU listens, the test connects). The
 * test is the host client: HELLO, DROP for a frame sent while nobody was
 * connected, a frame injected into main_mcan0's RX FIFO0 (and its echo),
 * main_mcan0's frame at the vtime of clock_step, scheduled injection at
 * the requested vtime, a late one flagged, ERROR bus-off to PSR.BO and
 * the state change reported back.
 *
 * /local: the bridge refuses a chardev that could be reachable from off
 * the PC. Chardevs are added over QMP on -machine none and the bridge
 * by object-add: a UNIX socket, tcp listening on 127.0.0.1 and tcp
 * connecting to 127.0.0.1 or ::1 are accepted; tcp connecting to 0.0.0.0
 * or to an empty host, and udp (on loopback), are refused unless
 * allow-non-local=on. No case listens on a non-loopback address: a
 * listening chardev binds before the bridge sees it, so the refused tcp
 * cases are clients (reconnect-ms, nothing is bound or reached off the
 * PC: 0.0.0.0 and "" connect to this host).
 */

#include "qemu/osdep.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qjson.h"
#include "qapi/error.h"

#define CORE        (0x02700000ULL + 0x1000)
#define MRAM        (0x02700000ULL + 0x8000)
#define CCCR    0x18
#define PSR     0x44
#define IE      0x54
#define ILE     0x5c
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF0A   0xa8
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBAR   0xd0
#define RXF0_OFF 0x0400
#define TXB_OFF  0x3b00
#define ELEM     72

enum { HELLO = 1, FRAME, ERROR, TIME, DROP };

typedef struct Msg {
    uint8_t type, flags;
    uint64_t vtime;
    uint8_t body[512];
    unsigned blen;
} Msg;

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE + off, v);
}

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, CORE + off);
}

static void mcan_setup(QTestState *q)
{
    wr(q, CCCR, 1);
    wr(q, CCCR, 3);
    wr(q, SIDFC, 0);
    wr(q, XIDFC, 0x200);
    wr(q, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, RXESC, 0x777);
    wr(q, TXBC, TXB_OFF | 32 << 24);
    wr(q, TXESC, 7);
    wr(q, IE, 0x3fffffff);
    wr(q, ILE, 1);
    wr(q, CCCR, 0);
}

static void mcan_tx(QTestState *q, uint32_t id, uint32_t data)
{
    int put = (rd(q, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM + TXB_OFF + put * ELEM;

    qtest_writel(q, a, id << 18);
    qtest_writel(q, a + 4, 4 << 16);
    qtest_writel(q, a + 8, data);
    wr(q, TXBAR, 1u << put);
}

static void readn(int fd, void *buf, size_t n)
{
    uint8_t *p = buf;

    while (n) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        ssize_t r;

        g_assert_cmpint(poll(&pfd, 1, 10000), ==, 1);
        r = read(fd, p, n);
        g_assert_cmpint(r, >, 0);
        p += r;
        n -= r;
    }
}

static void recv_msg(int fd, Msg *m)
{
    uint8_t h[12];
    unsigned len;

    readn(fd, h, 12);
    len = lduw_le_p(h);
    g_assert_cmpuint(len, >=, 10);
    m->type = h[2];
    m->flags = h[3];
    m->vtime = ldq_le_p(h + 4);
    m->blen = len - 10;
    g_assert_cmpuint(m->blen, <=, sizeof(m->body));
    readn(fd, m->body, m->blen);
}

static void send_msg(int fd, uint8_t type, uint64_t vtime,
                     const uint8_t *body, unsigned blen)
{
    uint8_t b[12 + 80];

    stw_le_p(b, 10 + blen);
    b[2] = type;
    b[3] = 0;
    stq_le_p(b + 4, vtime);
    if (blen) {     /* body is NULL then: memcpy's is never-null (UBSan) */
        memcpy(b + 12, body, blen);
    }
    g_assert_cmpint(write(fd, b, 12 + blen), ==, 12 + blen);
}

static void send_frame(int fd, uint64_t vtime, uint32_t id, uint32_t data)
{
    uint8_t b[12] = { 0 };

    stl_le_p(b, id);
    b[4] = 4;
    stl_le_p(b + 8, data);
    send_msg(fd, FRAME, vtime, b, 12);
}

/* TIME round trip: QEMU has handled everything sent before it. */
static uint64_t sync_time(int fd)
{
    Msg m;

    send_msg(fd, TIME, 0, NULL, 0);
    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, TIME);
    return m.vtime;
}

/* bus indexes: the order of insertion, set by QEMU's creation order */
static int bridge_idx = -1;

static void check_echo(int fd, uint32_t id, uint64_t vtime, uint8_t flags)
{
    Msg m;

    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, FRAME);
    g_assert_cmphex(m.flags, ==, flags);
    g_assert_cmphex((uint32_t)ldl_le_p(m.body), ==, id);
    if (bridge_idx < 0) {
        bridge_idx = lduw_le_p(m.body + 6);
    }
    g_assert_cmpuint(lduw_le_p(m.body + 6), ==, bridge_idx);
    if (vtime) {
        g_assert_cmpuint(m.vtime, ==, vtime);
    }
}

static void test_bridge(void)
{
    g_autofree char *dir = g_dir_make_tmp("can-host-chardev-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/can0.sock", dir);
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    QTestState *q;
    uint8_t b[16];
    uint64_t t;
    Msg m;
    int fd, mcan_idx;

    q = qtest_initf("-object can-bus,id=can0 "
                    "-machine j784s4-evm,mcan-main0-bus=can0 "
                    "-global m_can.timing=instant "
                    /*
                     * force-ack: the first frame goes out before a client
                     * is connected (the DROP count below); without it the
                     * frame would be retransmitted until one connects
                     */
                    "-global m_can.force-ack=on "
                    "-chardev socket,id=cm,path=%s,server=on,wait=off "
                    "-object can-host-chardev,id=cmh,canbus=can0,"
                    "chardev=cm,name=testbus", path);
    mcan_setup(q);

    /* nobody connected: dropped and counted */
    mcan_tx(q, 0x100, 0x11111111);

    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    g_assert_cmpint(fd, >=, 0);
    g_strlcpy(sa.sun_path, path, sizeof(sa.sun_path));
    g_assert_cmpint(connect(fd, (struct sockaddr *)&sa, sizeof(sa)), ==, 0);

    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, HELLO);
    g_assert_cmpuint(lduw_le_p(m.body), ==, 1);
    g_assert_cmpuint(lduw_le_p(m.body + 2), ==, 0);
    g_assert_cmphex((uint32_t)ldl_le_p(m.body + 4), ==, 0xf);
    g_assert_cmpuint(m.body[8], ==, 7);
    g_assert_true(!memcmp(m.body + 9, "testbus", 7));
    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, DROP);
    g_assert_cmpuint((uint32_t)ldl_le_p(m.body), ==, 1);

    /* client HELLO asking for TX echo */
    memset(b, 0, sizeof(b));
    stw_le_p(b, 1);
    stl_le_p(b + 4, 0x8);
    b[8] = 4;
    memcpy(b + 9, "test", 4);
    send_msg(fd, HELLO, 0, b, 13);

    /* inject now: in main_mcan0's RX FIFO0 */
    send_frame(fd, 0, 0x321, 0xcafef00d);
    check_echo(fd, 0x321, 0, 0x01);
    sync_time(fd);
    g_assert_cmphex(rd(q, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(qtest_readl(q, MRAM + RXF0_OFF), ==, 0x321 << 18);
    g_assert_cmphex(qtest_readl(q, MRAM + RXF0_OFF + 4) >> 16 & 0xf, ==, 4);
    g_assert_cmphex(qtest_readl(q, MRAM + RXF0_OFF + 8), ==, 0xcafef00d);
    wr(q, RXF0A, 0);

    /* the guest's frame, stamped with the virtual time */
    t = qtest_clock_step(q, 1000000);
    mcan_tx(q, 0x123, 0xefbeadde);
    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, FRAME);
    g_assert_cmpuint(m.flags, ==, 0);
    g_assert_cmpuint(m.vtime, ==, t);
    g_assert_cmphex((uint32_t)ldl_le_p(m.body), ==, 0x123);
    g_assert_cmpuint(m.body[4], ==, 4);
    g_assert_cmpuint(m.body[5], ==, 0);
    mcan_idx = lduw_le_p(m.body + 6);
    g_assert_cmpint(mcan_idx, !=, bridge_idx);
    g_assert_cmpint(mcan_idx, <, 2);
    g_assert_cmphex((uint32_t)ldl_le_p(m.body + 8), ==, 0xefbeadde);

    /* scheduled injection 500 us after the request */
    send_frame(fd, t + 500000, 0x7e8, 0x01020304);
    g_assert_cmpuint(sync_time(fd), ==, t);
    g_assert_cmphex(rd(q, RXF0S) & 0x7f, ==, 0);
    qtest_clock_step(q, 499999);
    g_assert_cmphex(rd(q, RXF0S) & 0x7f, ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(qtest_readl(q, MRAM + RXF0_OFF + ELEM), ==, 0x7e8 << 18);
    check_echo(fd, 0x7e8, t + 500000, 0x01);

    /* asked for the past: at once, flagged late */
    send_frame(fd, 1, 0x7e9, 0);
    check_echo(fd, 0x7e9, t + 500000, 0x03);
    sync_time(fd);
    g_assert_cmphex(rd(q, RXF0S) & 0x7f, ==, 2);

    /* ERROR bus-off to main_mcan0 (its bus index from its frame) */
    g_assert_cmphex(rd(q, PSR) & 0xe0, ==, 0);
    memset(b, 0, sizeof(b));
    stl_le_p(b, 3);
    b[4] = mcan_idx;
    send_msg(fd, ERROR, 0, b, 5);
    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, ERROR);
    g_assert_cmpuint((uint32_t)ldl_le_p(m.body), ==, 3);
    g_assert_cmpuint(m.body[4], ==, mcan_idx);
    g_assert_cmpuint(m.body[5], ==, 255);
    g_assert_cmphex(rd(q, PSR) & 0xe0, ==, 0xe0);
    g_assert_cmphex(rd(q, CCCR) & 1, ==, 1);
    g_assert_cmphex(rd(q, 0x40) & 0xff, ==, 255);      /* ECR.TEC */

    /*
     * the guest's recovery (INIT cleared, then 129 x 11 bits of 200 ns,
     * m_can_boff_timer()) is reported as error active
     */
    wr(q, CCCR, 0);
    g_assert_cmphex(rd(q, PSR) & 0x80, ==, 0x80);
    qtest_clock_step(q, 1000000);
    recv_msg(fd, &m);
    g_assert_cmpuint(m.type, ==, ERROR);
    g_assert_cmpuint((uint32_t)ldl_le_p(m.body), ==, 0);
    g_assert_cmphex(rd(q, PSR) & 0xe0, ==, 0);

    close(fd);
    qtest_quit(q);
    unlink(path);
    rmdir(dir);
}

static void add_chardev(QTestState *q, const char *id, const char *backend)
{
    QDict *r = qtest_qmp(q, "{'execute':'chardev-add','arguments':"
                         "{'id':%s,'backend':%p}}", id,
                         qobject_from_json(backend, &error_abort));
    g_assert(!qdict_haskey(r, "error"));
    qobject_unref(r);
}

/* object-add a bridge on @chr; true if it was accepted */
static bool add_bridge(QTestState *q, const char *id, const char *chr,
                       bool anl)
{
    QDict *r = qtest_qmp(q, "{'execute':'object-add','arguments':"
                         "{'qom-type':'can-host-chardev','id':%s,"
                         "'canbus':'can0','chardev':%s,"
                         "'allow-non-local':%i}}", id, chr, anl);
    bool ok = !qdict_haskey(r, "error");

    if (!ok) {
        const char *d = qdict_get_str(qdict_get_qdict(r, "error"), "desc");
        g_test_message("%s: %s", id, d);
        g_assert(strstr(d, "off this PC"));
    }
    qobject_unref(r);
    return ok;
}

static void test_local(void)
{
    g_autofree char *dir = g_dir_make_tmp("can-host-chardev-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/l.sock", dir);
    g_autofree char *ux = g_strdup_printf(
        "{'type':'socket','data':{'addr':{'type':'unix','data':"
        "{'path':'%s'}},'server':true,'wait':false}}", path);
    QTestState *q;

    q = qtest_init("-machine none -object can-bus,id=can0");
    add_chardev(q, "ux", ux);
    g_assert(add_bridge(q, "b-ux", "ux", false));
    add_chardev(q, "lo4", "{'type':'socket','data':{'addr':{'type':'inet',"
                "'data':{'host':'127.0.0.1','port':'0'}},'server':true,"
                "'wait':false}}");
    g_assert(add_bridge(q, "b-lo4", "lo4", false));
    add_chardev(q, "cl4", "{'type':'socket','data':{'addr':{'type':'inet',"
                "'data':{'host':'127.0.0.1','port':'1'}},'server':false,"
                "'reconnect-ms':100000}}");
    g_assert(add_bridge(q, "b-cl4", "cl4", false));
    add_chardev(q, "cl6", "{'type':'socket','data':{'addr':{'type':'inet',"
                "'data':{'host':'::1','port':'1'}},'server':false,"
                "'reconnect-ms':100000}}");
    g_assert(add_bridge(q, "b-cl6", "cl6", false));
    add_chardev(q, "any", "{'type':'socket','data':{'addr':{'type':'inet',"
                "'data':{'host':'0.0.0.0','port':'1'}},'server':false,"
                "'reconnect-ms':100000}}");
    g_assert(!add_bridge(q, "b-any", "any", false));
    add_chardev(q, "nohost", "{'type':'socket','data':{'addr':{'type':"
                "'inet','data':{'host':'','port':'1'}},'server':false,"
                "'reconnect-ms':100000}}");
    g_assert(!add_bridge(q, "b-nohost", "nohost", false));
    add_chardev(q, "udp", "{'type':'udp','data':{'remote':{'type':'inet',"
                "'data':{'host':'127.0.0.1','port':'1'}},'local':{'type':"
                "'inet','data':{'host':'127.0.0.1','port':'0'}}}}");
    g_assert(!add_bridge(q, "b-udp", "udp", false));
    /* the opt-in */
    g_assert(add_bridge(q, "b-any2", "any", true));
    qtest_quit(q);
    unlink(path);
    rmdir(dir);
}

static int unix_connect(const char *path)
{
    struct sockaddr_un sa = { .sun_family = AF_UNIX };
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    g_assert_cmpint(fd, >=, 0);
    g_strlcpy(sa.sun_path, path, sizeof(sa.sun_path));
    g_assert_cmpint(connect(fd, (struct sockaddr *)&sa, sizeof(sa)), ==, 0);
    return fd;
}

static bool pending(int fd, int ms)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };

    return poll(&pfd, 1, ms) == 1;
}

/*
 * /limits: TIME periods are clamped to 1 us, the schedule holds 4096
 * pending messages and refuses more with DROP flag 0x04, a client's
 * scheduled frames are discarded when it disconnects, and an attached
 * bridge blocks migration. Bridge A schedules, bridge B observes.
 */
static void test_limits(void)
{
    g_autofree char *dir = g_dir_make_tmp("can-host-chardev-XXXXXX", NULL);
    g_autofree char *pa = g_strdup_printf("%s/a.sock", dir);
    g_autofree char *pb = g_strdup_printf("%s/b.sock", dir);
    g_autofree char *mig = g_strdup_printf("unix:%s/mig.sock", dir);
    QTestState *q;
    uint8_t b[8];
    uint64_t t;
    QDict *r;
    Msg m;
    int fa, fb, n, i;

    q = qtest_initf("-machine none -object can-bus,id=can0 "
                    "-chardev socket,id=ca,path=%s,server=on,wait=off "
                    "-object can-host-chardev,id=ha,canbus=can0,chardev=ca "
                    "-chardev socket,id=cb,path=%s,server=on,wait=off "
                    "-object can-host-chardev,id=hb,canbus=can0,chardev=cb",
                    pa, pb);
    fa = unix_connect(pa);
    fb = unix_connect(pb);
    recv_msg(fa, &m);
    g_assert_cmpuint(m.type, ==, HELLO);
    recv_msg(fb, &m);
    g_assert_cmpuint(m.type, ==, HELLO);

    /* a 1 ns period is raised to 1 us: 10 us of virtual time, 10 TIMEs */
    stq_le_p(b, 1);
    send_msg(fa, TIME, 0, b, 8);
    recv_msg(fa, &m);
    g_assert_cmpuint(m.type, ==, TIME);
    t = m.vtime;
    qtest_clock_step(q, 10000);
    stq_le_p(b, 0);
    send_msg(fa, TIME, 0, b, 8);
    for (n = 0; ; n++) {
        recv_msg(fa, &m);
        g_assert_cmpuint(m.type, ==, TIME);
        if (m.vtime == t + 10000 && !pending(fa, 200)) {
            break;
        }
    }
    g_test_message("periodic TIMEs in 10 us with period 1 ns: %d", n);
    g_assert_cmpint(n, >=, 9);
    g_assert_cmpint(n, <=, 10);

    /* a scheduled frame reaches the bus (B sees it) at its vtime */
    t = sync_time(fa);
    send_frame(fa, t + 100000, 0x123, 0xaabbccdd);
    sync_time(fa);
    qtest_clock_step(q, 200000);
    recv_msg(fb, &m);
    g_assert_cmpuint(m.type, ==, FRAME);
    g_assert_cmphex((uint32_t)ldl_le_p(m.body), ==, 0x123);
    g_assert_cmpuint(m.vtime, ==, t + 100000);

    /* 4096 pending, the 4097th refused: DROP, flag 0x04, count 1 */
    t = sync_time(fa);
    for (i = 0; i < 4097; i++) {
        /* out of order for some, to exercise the sorted insert */
        send_frame(fa, t + 1000000 + ((i % 7) ? i : 4097 - i) * 10,
                   0x200 + (i & 0xff), i);
    }
    recv_msg(fa, &m);
    g_assert_cmpuint(m.type, ==, DROP);
    g_assert_cmphex(m.flags, ==, 0x04);
    g_assert_cmpuint((uint32_t)ldl_le_p(m.body), ==, 1);
    sync_time(fa);

    /* migration is blocked while a bridge is attached */
    r = qtest_qmp(q, "{'execute':'migrate','arguments':{'uri':%s}}", mig);
    g_assert(qdict_haskey(r, "error"));
    g_test_message("migrate: %s",
                   qdict_get_str(qdict_get_qdict(r, "error"), "desc"));
    g_assert(strstr(qdict_get_str(qdict_get_qdict(r, "error"), "desc"),
                    "can-host-chardev"));
    qobject_unref(r);

    /* A disconnects: its 4096 frames are discarded, B sees none */
    close(fa);
    g_usleep(100000);               /* let QEMU's main loop see the hangup */
    qtest_clock_step(q, 10000);
    qtest_clock_step(q, 2000000);
    t = sync_time(fb);
    g_assert(!pending(fb, 200));

    close(fb);
    qtest_quit(q);
    unlink(pa);
    unlink(pb);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/can-host-chardev/bridge", test_bridge);
    qtest_add_func("/can-host-chardev/local", test_local);
    qtest_add_func("/can-host-chardev/limits", test_limits);
    return g_test_run();
}
