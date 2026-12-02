/*
 * QTest for the J784S4 main secure proxy's register views
 * (NAVSS0_SEC_PROXY_0, hw/misc/ti-sec-proxy.c): its ALIAS64K and
 * VIRT_ALIAS_0-15 windows (register workbook J784S4_Registers_Public_20250808
 * sheet 204, the ALIAS64K and VIRT_ALIAS_n rows; TRM SPRUJ52E Table 2-1),
 * the completion byte (TRM 10.2.6.2.2.3), the debug read
 * (TRM 10.2.6.2.13) and the queue route of SCFG THREAD_CTL QUEUE/MAX_CNT
 * and THREAD_DST (TRM 10.2.6.2.1.1, 10.2.6.2.2.1-2).
 *
 * Threads (TISCI 12.02.03 J784S4 sec_proxy page,
 * hw/arm/ti-j784s4-secproxy.c.inc):
 * A72_2 (host 12) sends on thread 13 (low_priority, 20 messages) and is
 * answered on thread 11 (response, 22 messages).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

/* base windows */
#define MMRS            0x31140000ULL
#define RT              0x32400000ULL
#define SCFG            0x32800000ULL
#define TARGET          0x32c00000ULL
/* ALIAS64K windows: thread j in 64 KB page j */
#define A64K_RT         0x4a24000000ULL
#define A64K_SCFG       0x4a28000000ULL
#define A64K_TARGET     0x4a2c000000ULL
/* VIRT_ALIAS_n view of a base address */
#define VA(n, a)        (0x4b00000000ULL + 0x10000000ULL * (n) + \
                         ((a) - 0x30000000ULL))

#define THR(t)          (0x1000ULL * (t))
#define THR64(t)        (0x10000ULL * (t))

/* rt and scfg registers of thread t in a base window */
#define STATUS(t)       (RT + THR(t))
#define THRESH(t)       (RT + THR(t) + 4)
#define CTL(t)          (SCFG + 0x1000 + THR(t))
#define EVT_MAP(t)      (SCFG + 0x1004 + THR(t))
#define DST(t)          (SCFG + 0x1008 + THR(t))
/* the same through ALIAS64K */
#define A_STATUS(t)     (A64K_RT + THR64(t))
#define A_THRESH(t)     (A64K_RT + THR64(t) + 4)
#define A_CTL(t)        (A64K_SCFG + 0x1000 + THR64(t))
#define A_EVT_MAP(t)    (A64K_SCFG + 0x1004 + THR64(t))
#define A_DST(t)        (A64K_SCFG + 0x1008 + THR64(t))

#define ST_DIR          (1u << 30)
#define ST_MAX(v)       (((v) >> 16) & 0xff)
#define ST_CUR(v)       ((v) & 0xff)
#define CTL_DIR         (1u << 31)

#define TX              13
#define RX              11
#define HOST            12
#define MSG_VERSION     0x0002
#define FLAG_AOP        (1u << 1)
#define FLAG_ACK        (1u << 1)

static const unsigned virt_n[] = { 0, 5, 15 };

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/* A TISCI VERSION request from A72_2: 15 words, word 1 the header */
static void version_msg(uint32_t *m, uint8_t seq)
{
    memset(m, 0, 15 * sizeof(*m));
    m[0] = MSG_VERSION | HOST << 16 | (uint32_t)seq << 24;
    m[1] = FLAG_AOP;
}

/* Write words 1..14 of a message to a thread's data window at @w */
static void put_body(QTestState *qts, uint64_t w, const uint32_t *m)
{
    for (int i = 0; i < 14; i++) {
        qtest_writel(qts, w + 4 + 4 * i, m[i]);
    }
}

static bool wait_cur(QTestState *qts, uint64_t status, unsigned want)
{
    for (int i = 0; i < 50; i++) {
        if (ST_CUR(qtest_readl(qts, status)) == want) {
            return true;
        }
        qtest_clock_step(qts, 100000);
    }
    return false;
}

/* MMRS through VIRT_ALIAS_n: PID, CONFIG and GLB_EVT resets (sheet 204) */
static void test_virt_mmrs(void)
{
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(virt_n); i++) {
        unsigned n = virt_n[i];

        g_assert_cmphex(qtest_readl(qts, VA(n, MMRS)), ==, 0x66367100);
        g_assert_cmphex(qtest_readl(qts, VA(n, MMRS + 0x4)), ==, 0x00400172);
        g_assert_cmphex(qtest_readl(qts, VA(n, MMRS + 0x14)), ==, 0xffff);
        /* the same register as the base window's */
        g_assert_cmphex(qtest_readl(qts, VA(n, MMRS + 0x14)), ==,
                        qtest_readl(qts, MMRS + 0x14));
    }
    qtest_quit(qts);
}

/* SCFG globals and per-thread registers through every view */
static void test_scfg_views(void)
{
    QTestState *qts = start();
    const int thr[] = { TX, RX, 200, 369 };
    uint64_t glb[] = { A64K_SCFG, VA(0, SCFG), VA(5, SCFG), VA(15, SCFG) };

    for (int i = 0; i < ARRAY_SIZE(glb); i++) {
        g_assert_cmphex(qtest_readl(qts, glb[i] + 0x0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, glb[i] + 0x4), ==, 0);
        g_assert_cmphex(qtest_readl(qts, glb[i] + 0x8), ==, 0x38300000);
        g_assert_cmphex(qtest_readl(qts, glb[i] + 0xc), ==, 0);
        g_assert_cmphex(qtest_readl(qts, glb[i] + 0x10), ==, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(thr); i++) {
        int t = thr[i];

        g_assert_cmphex(qtest_readl(qts, A_CTL(t)), ==,
                        qtest_readl(qts, CTL(t)));
        g_assert_cmphex(qtest_readl(qts, A_EVT_MAP(t)), ==,
                        qtest_readl(qts, EVT_MAP(t)));
        g_assert_cmphex(qtest_readl(qts, A_DST(t)), ==,
                        qtest_readl(qts, DST(t)));
        for (int v = 0; v < ARRAY_SIZE(virt_n); v++) {
            g_assert_cmphex(qtest_readl(qts, VA(virt_n[v], CTL(t))), ==,
                            qtest_readl(qts, CTL(t)));
        }
    }
    /* TIFS's setup: thread 11 inbound, 22 deep; thread 13 outbound, 20 */
    g_assert_cmphex(qtest_readl(qts, A_CTL(RX)) & CTL_DIR, ==, CTL_DIR);
    g_assert_cmphex((qtest_readl(qts, A_CTL(RX)) >> 16) & 0xff, ==, 22);
    g_assert_cmphex(qtest_readl(qts, A_CTL(TX)) & CTL_DIR, ==, 0);
    g_assert_cmphex((qtest_readl(qts, A_CTL(TX)) >> 16) & 0xff, ==, 20);
    g_assert_cmphex(qtest_readl(qts, A_EVT_MAP(200)), ==, 0xffffffff);
    /* page 1 below thread 1's registers is not the global window */
    g_assert_cmphex(qtest_readl(qts, A64K_SCFG + THR64(1) + 0x8), ==, 0);
    /* past thread j's 4 KB in its 64 KB page: no register */
    g_assert_cmphex(qtest_readl(qts, A_CTL(RX) + 0x1000), ==, 0);
    qtest_quit(qts);
}

/* RT STATUS / THR through the views: direction, max and current count */
static void test_rt_views(void)
{
    QTestState *qts = start();
    uint32_t st;

    st = qtest_readl(qts, A_STATUS(RX));
    g_assert_cmphex(st, ==, qtest_readl(qts, STATUS(RX)));
    g_assert_cmphex(st & ST_DIR, ==, ST_DIR);
    g_assert_cmpuint(ST_MAX(st), ==, 22);
    g_assert_cmpuint(ST_CUR(st), ==, 0);
    st = qtest_readl(qts, A_STATUS(TX));
    g_assert_cmphex(st & ST_DIR, ==, 0);
    g_assert_cmpuint(ST_MAX(st), ==, 20);
    g_assert_cmpuint(ST_CUR(st), ==, 20);
    for (int v = 0; v < ARRAY_SIZE(virt_n); v++) {
        g_assert_cmphex(qtest_readl(qts, VA(virt_n[v], STATUS(TX))), ==, st);
        g_assert_cmphex(qtest_readl(qts, VA(virt_n[v], THRESH(TX))), ==,
                        qtest_readl(qts, THRESH(TX)));
    }
    /* an unallocated thread reads 0 everywhere */
    g_assert_cmphex(qtest_readl(qts, A_STATUS(200)), ==, 0);
    /* the rest of a 64 KB page has no register */
    g_assert_cmphex(qtest_readl(qts, A_STATUS(TX) + 0x1000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, A_STATUS(TX) + 0xfffc), ==, 0);
    qtest_quit(qts);
}

/*
 * A host write to RT or SCFG through a view gets what the same write to
 * the base window gets (the TIFS boot firewalls 4688/4704 hold for the
 * views too): whatever the base write does, the alias write does.
 */
static void test_views_firewalled(void)
{
    QTestState *qts = start();
    uint32_t b, a;

    qtest_writel(qts, THRESH(200), 5);
    b = qtest_readl(qts, THRESH(200));
    qtest_writel(qts, A_THRESH(201), 5);
    a = qtest_readl(qts, THRESH(201));
    g_assert_cmphex(a, ==, b);
    qtest_writel(qts, VA(3, THRESH(202)), 5);
    g_assert_cmphex(qtest_readl(qts, THRESH(202)), ==, b);

    qtest_writel(qts, DST(200), 7);
    b = qtest_readl(qts, DST(200));
    qtest_writel(qts, A_DST(201), 7);
    g_assert_cmphex(qtest_readl(qts, DST(201)), ==, b);
    qtest_writel(qts, VA(9, DST(202)), 7);
    g_assert_cmphex(qtest_readl(qts, DST(202)), ==, b);
    qtest_quit(qts);
}

/*
 * A TISCI round trip through the views: the request written through
 * ALIAS64K, the response counted and read through VIRT_ALIAS_3; the
 * private word carries the DM's source thread, the counts come back.
 */
static void test_tisci_via_views(void)
{
    QTestState *qts = start();
    uint32_t m[15];
    uint32_t r[15];

    version_msg(m, 0x51);
    put_body(qts, A64K_TARGET + THR64(TX), m);
    qtest_writel(qts, A64K_TARGET + THR64(TX) + 0x3c, m[14]);
    g_assert_true(wait_cur(qts, A_STATUS(RX), 1));
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, VA(3, STATUS(RX)))), ==, 1);
    for (int i = 0; i < 15; i++) {
        r[i] = qtest_readl(qts, VA(3, TARGET + THR(RX) + 4 + 4 * i));
    }
    g_assert_cmphex(r[0] & 0xffff, ==, MSG_VERSION);
    g_assert_cmphex((r[0] >> 16) & 0xff, ==, HOST);
    g_assert_cmphex(r[0] >> 24, ==, 0x51);
    g_assert_cmphex(r[1] & FLAG_ACK, ==, FLAG_ACK);
    /* the completion byte read through the view took the message */
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_true(wait_cur(qts, STATUS(TX), 20));
    qtest_quit(qts);
}

/*
 * The completion byte (TRM 10.2.6.2.2.3): a message is sent when byte
 * 0x3f is written and taken when byte 0x3f is read, by any access size;
 * lower bytes of the last word only store or read data.
 */
static void test_completion_byte(void)
{
    QTestState *qts = start();
    uint64_t tx = TARGET + THR(TX), rx = TARGET + THR(RX);
    uint32_t m[15];

    version_msg(m, 0x52);
    put_body(qts, tx, m);
    qtest_writeb(qts, tx + 0x3c, 0);
    qtest_writeb(qts, tx + 0x3d, 0);
    qtest_writew(qts, tx + 0x3c, 0);
    qtest_clock_step(qts, 5000000);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(TX))), ==, 20);
    qtest_writeb(qts, tx + 0x3f, 0);
    g_assert_true(wait_cur(qts, STATUS(RX), 1));

    /* read side: 0x3c, 0x3d, 0x3e by byte and 0x3c by halfword keep it */
    g_assert_cmphex(qtest_readl(qts, rx + 4) & 0xffff, ==, MSG_VERSION);
    qtest_readb(qts, rx + 0x3c);
    qtest_readb(qts, rx + 0x3d);
    qtest_readb(qts, rx + 0x3e);
    qtest_readw(qts, rx + 0x3c);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 1);
    g_assert_cmphex(qtest_readl(qts, rx + 4) & 0xffff, ==, MSG_VERSION);
    /* the halfword holding 0x3f takes it */
    qtest_readw(qts, rx + 0x3e);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmphex(qtest_readl(qts, rx + 4), ==, 0);
    qtest_quit(qts);
}

/* Read a word through the monitor's x (a CPU debug access, emudbg set) */
static uint32_t debug_readl(QTestState *qts, uint64_t addr)
{
    g_autofree char *out = qtest_hmp(qts, "x /1wx 0x%" PRIx64, addr);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
}

/*
 * A debug read has no side effect (TRM 10.2.6.2.13): reading the
 * completion byte of a pending message does not take it, reading an
 * outbound thread does not put it in error.
 */
static void test_debug_read(void)
{
    QTestState *qts = start();
    uint64_t rx = TARGET + THR(RX);
    uint32_t m[15];

    version_msg(m, 0x53);
    put_body(qts, TARGET + THR(TX), m);
    qtest_writel(qts, TARGET + THR(TX) + 0x3c, 0);
    g_assert_true(wait_cur(qts, STATUS(RX), 1));

    g_assert_cmphex(debug_readl(qts, rx + 4) & 0xffff, ==, MSG_VERSION);
    debug_readl(qts, rx + 0x3c);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 1);
    /* through a view too */
    debug_readl(qts, A64K_TARGET + THR64(RX) + 0x3c);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 1);
    /* the outbound thread's buffer, no error */
    g_assert_cmphex(debug_readl(qts, TARGET + THR(TX) + 4) & 0xffff, ==,
                    MSG_VERSION);
    g_assert_cmphex(qtest_readl(qts, STATUS(TX)) >> 31, ==, 0);
    /* the message is still there for the host */
    g_assert_cmphex(qtest_readl(qts, rx + 4) & 0xffff, ==, MSG_VERSION);
    qtest_readl(qts, rx + 0x3c);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    qtest_quit(qts);
}

/* SCFG writes as TIFS (Priv ID 202): its boot firewalls let only TIFS in */
static void as_tifs(QTestState *qts, bool on)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", on);
}

static void tifs_writel(QTestState *qts, uint64_t a, uint32_t v)
{
    as_tifs(qts, true);
    qtest_writel(qts, a, v);
    as_tifs(qts, false);
}

/* Write a whole message (words 1..15, the last completes) to thread t */
static void send_msg(QTestState *qts, int t, uint32_t first)
{
    for (int i = 0; i < 15; i++) {
        qtest_writel(qts, TARGET + THR(t) + 4 + 4 * i, first + i);
    }
}

/*
 * The queue route (TRM 10.2.6.2.1.1, 10.2.6.2.2.1-2, 10.2.6.2.6.1; sheet
 * 204 THREAD_CTL_j MAX_CNT/QUEUE, THREAD_DST_j THREAD): TIFS gives free
 * outbound thread 300 three credits (MAX_CNT) and queue 0x55, and makes
 * A72_2's response thread 11 (inbound, 22 deep) read queue 0x55 with
 * thread 300's THREAD_DST naming it. A message completed on 300 is then
 * thread 11's (CUR_CNT 1, private word SRC_THR 300), 300's credit comes
 * back when it is read; with no credit left a completion keeps the
 * message, which goes when it is completed again; a QUEUE that differs
 * from the destination's sends nothing there, the credit kept. A reset
 * takes the thread back to TI's allocation (unallocated: STATUS 0).
 */
static void test_queue_route(void)
{
    QTestState *qts = start();
    const int out = 300;
    uint32_t ctl_rx;

    g_assert_cmphex(qtest_readl(qts, STATUS(out)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CTL(out)), ==, 0);
    tifs_writel(qts, CTL(out), (3u << 16) | 0x55);
    g_assert_cmphex(qtest_readl(qts, CTL(out)), ==, 0x00030055);
    g_assert_cmphex(qtest_readl(qts, STATUS(out)), ==, 0x00030003);
    ctl_rx = qtest_readl(qts, CTL(RX));
    g_assert_cmphex(ctl_rx & CTL_DIR, ==, CTL_DIR);
    tifs_writel(qts, CTL(RX), (ctl_rx & ~0xffffu) | 0x55);
    g_assert_cmphex(qtest_readl(qts, CTL(RX)), ==,
                    (ctl_rx & ~0xffffu) | 0x55);
    tifs_writel(qts, DST(out), RX);
    g_assert_cmphex(qtest_readl(qts, DST(out)), ==, RX);

    /* one message: thread 11 has it, the private word names 300 */
    send_msg(qts, out, 0x1000);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 1);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 2);
    g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX)), ==, out);
    g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX) + 4), ==, 0x1000);
    g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX) + 0x3c), ==, 0x100e);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 3);

    /* three spend the credits; the fourth stays in thread 300 */
    for (int n = 0; n < 4; n++) {
        send_msg(qts, out, 0x2000 + 0x100 * n);
    }
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 3);
    g_assert_cmphex(qtest_readl(qts, STATUS(out)) >> 31, ==, 0);
    /* reading the first gives a credit back; completing again sends it */
    g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX) + 4), ==, 0x2000);
    qtest_readl(qts, TARGET + THR(RX) + 0x3c);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 1);
    qtest_writel(qts, TARGET + THR(out) + 0x3c, 0x230e);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 3);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 0);
    for (int n = 1; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX)), ==, out);
        g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX) + 4), ==,
                        0x2000 + 0x100 * n);
        qtest_readl(qts, TARGET + THR(RX) + 0x3c);
    }
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 3);

    /* another queue: thread 11 no longer reads it */
    tifs_writel(qts, CTL(RX), (ctl_rx & ~0xffffu) | 0x56);
    send_msg(qts, out, 0x3000);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(out))), ==, 3);

    /* the reset: TI's allocation again, no route */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, STATUS(out)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CTL(out)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DST(out)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CTL(RX)), ==, ctl_rx);
    qtest_quit(qts);
}

/*
 * A thread of TI's allocation that the DMSC serves keeps its routing:
 * A72_2's write thread 13 given a QUEUE and THREAD_DST 11 still sends its
 * TISCI requests to the DMSC (the response comes on 11 from the DM's
 * thread, not the request itself).
 */
static void test_queue_route_fw_thread(void)
{
    QTestState *qts = start();
    uint32_t m[15];
    uint32_t ctl_rx = qtest_readl(qts, CTL(RX));

    tifs_writel(qts, CTL(TX), (qtest_readl(qts, CTL(TX)) & ~0xffffu) | 0x55);
    tifs_writel(qts, CTL(RX), (ctl_rx & ~0xffffu) | 0x55);
    tifs_writel(qts, DST(TX), RX);
    version_msg(m, 0x54);
    put_body(qts, TARGET + THR(TX), m);
    qtest_writel(qts, TARGET + THR(TX) + 0x3c, m[14]);
    g_assert_true(wait_cur(qts, STATUS(RX), 1));
    g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX)), !=, TX);
    g_assert_cmphex(qtest_readl(qts, TARGET + THR(RX) + 8) & FLAG_ACK, ==,
                    FLAG_ACK);
    qtest_readl(qts, TARGET + THR(RX) + 0x3c);
    g_assert_true(wait_cur(qts, STATUS(TX), 20));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-secproxy-regs/virt-mmrs", test_virt_mmrs);
    qtest_add_func("/j784s4-secproxy-regs/scfg-views", test_scfg_views);
    qtest_add_func("/j784s4-secproxy-regs/rt-views", test_rt_views);
    qtest_add_func("/j784s4-secproxy-regs/views-firewalled",
                   test_views_firewalled);
    qtest_add_func("/j784s4-secproxy-regs/tisci-via-views",
                   test_tisci_via_views);
    qtest_add_func("/j784s4-secproxy-regs/completion-byte",
                   test_completion_byte);
    qtest_add_func("/j784s4-secproxy-regs/debug-read", test_debug_read);
    qtest_add_func("/j784s4-secproxy-regs/queue-route", test_queue_route);
    qtest_add_func("/j784s4-secproxy-regs/queue-route-fw-thread",
                   test_queue_route_fw_thread);
    return g_test_run();
}
