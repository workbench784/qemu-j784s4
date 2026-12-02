/*
 * QTest: J784S4 DMA behaviours of TRM SPRUJ52E 10.1.3 and 10.2.3 that the
 * model does and no case showed after j784s4-dma-op-tx-doc-behav-test.c
 * and j784s4-dma-op-rx-doc-behav-test.c: the last "todo: qtest" rows of
 * TRM 10.1.3 (D182, D189, D307) and row T3 of
 * TRM 10.2.  Written from TI's
 * text: TRM 10.1.3.18 (TR packet receive), 10.1.3.27 (BCDMA Tx teardown),
 * 10.2.3.2.5.2.5 and Table 10-91 (PAUSE_ON_ERR), Tables 10-42..10-45 (TR
 * descriptor), 10-85..10-90 (TR response); register offsets from the
 * workbook J784S4_Registers_Public_20250808 (sheets 165, 201, 209, 210).
 * Addresses, ring/channel numbering and helpers as
 * tests/qtest/j784s4-dma-op-rx-doc-behav-test.c has them.
 *
 * The UDMA cases run a split-TR Tx channel paired over PSI-L to a
 * split-TR Rx channel of the MAIN NAVSS (loopback: TCHAN 10 -> RCHAN 11).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE "-machine j784s4-evm"

/* MAIN NAVSS (SPRUJ52E Table 2-1, as dma-indep-test.c nav_main) */
#define RA_CFG      0x31080000ULL
#define RA_RT       0x3c000000ULL
#define RA_FIFO     0x38000000ULL
#define UD_TCHAN    0x30b00000ULL
#define UD_RCHAN    0x30c00000ULL
#define UD_RFLOW    0x30d00000ULL
#define UD_TCHANRT  0x35000000ULL
#define UD_RCHANRT  0x34000000ULL
#define PSILCFG     0x31f78000ULL
#define PSIL_BASE   0x1000      /* TI Linux k3-udma.c j721e main data */

/* scratch memory in DDR */
#define MEM         0x90000000ULL
#define RINGMEM(i)  (MEM + 0x00000 + (uint64_t)(i) * 0x2000)
#define DESC(i)     (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)      (MEM + 0x200000 + (uint64_t)(i) * 0x1000)

enum { QM_RING = 0, QM_MSG = 1 };
enum { ES4 = 0, ES8 = 1 };

/* TCHANRT_CTL / RCHANRT_CTL (sheet 209) */
#define CTL_EN      (1u << 31)
#define CTL_TDOWN   (1u << 30)
#define CTL_PAUSE   (1u << 29)
#define CTL_ERROR   (1u << 0)

/* TCHAN_TCFG (sheet 210) */
#define TCFG_PAUSE_ON_ERR (1u << 31)
#define CHAN_3RDP   10          /* third party (split TR), by reference */

#define TRF_TYPE(t)  ((uint32_t)(t))

/* TR response status (Tables 10-86..10-88) */
#define ST_ICNT0    0x03        /* submission error, ICNT0 was 0 */

static QTestState *qts;

static void start(void)
{
    qts = qtest_init(MACHINE);
}

static void stop(void)
{
    qtest_quit(qts);
    qts = NULL;
}

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static void run(int steps)
{
    for (int i = 0; i < steps; i++) {
        qtest_clock_step(qts, 10000);
    }
}

#define WAIT_FOR(cond) \
    do { for (int _i = 0; _i < 400 && !(cond); _i++) { run(1); } } while (0)

/* ---- rings (10.2.4; cfg stride 0x100, RT stride 0x1000) */
static void ring_setup(uint32_t r, uint64_t ba, int mode, int es, uint32_t count)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48, ((uint32_t)mode << 30) |
       ((uint32_t)es << 24) | count);
}

/* a message-mode ring's tail FIFO window (10.2.4.2.2.1.2; the 8-byte
 * element at the window's end) */
static void msg_ring_push(uint32_t r, uint64_t v)
{
    qtest_writeq(qts, RA_FIFO + r * 0x1000ULL + 0x200 + 0x1f8, v);
}

static uint32_t ring_occ(uint32_t r) { return rd(RA_RT + r * 0x1000ULL + 0x18); }
static void ring_db(uint32_t r, int cnt)
{
    wr(RA_RT + r * 0x1000ULL + 0x10, (uint32_t)cnt & 0xff);
}

/* entry i of the ring-mode ring whose memory is RINGMEM(m) */
static uint64_t ring_entry(int m, int i)
{
    return qtest_readq(qts, RINGMEM(m) + 8 * i) & 0xffffffffffffULL;
}

/* ---- UDMA channel registers (sheet 209/210) */
static uint64_t tcfg(int c) { return UD_TCHAN + c * 0x100ULL; }
static uint64_t rcfg(int c) { return UD_RCHAN + c * 0x100ULL; }
static uint64_t trt(int c) { return UD_TCHANRT + c * 0x1000ULL; }
static uint64_t rrt(int c) { return UD_RCHANRT + c * 0x1000ULL; }
static uint64_t rflow(int f) { return UD_RFLOW + f * 0x40ULL; }

/* ---- PSI-L configuration proxy (10.2.2; dma-indep-test.c psil_cmd) */
static uint32_t psil_cmd(uint32_t thread, uint32_t addr, bool read, uint32_t val)
{
    if (!read) {
        wr(PSILCFG + 0x108, val);
    }
    wr(PSILCFG + 0x104, (0xfu << 28) | addr);
    wr(PSILCFG + 0x100, (1u << 31) | (read ? 1u << 30 : 0) | thread);
    for (int i = 0; i < 400 && (rd(PSILCFG + 0x100) & (1u << 31)); i++) {
        run(1);
    }
    g_assert_cmphex(rd(PSILCFG + 0x100) & ((1u << 31) | (1u << 29)), ==, 0);
    return read ? rd(PSILCFG + 0x140) : 0;
}

static void psil_pair(uint32_t src, uint32_t dst)
{
    uint32_t cap = psil_cmd(dst, 0x40, true, 0);

    psil_cmd(src, 0x0, false, (cap & 0x1f000000) | dst);
    psil_cmd(src, 0x1, false, cap & 0xff);
    psil_cmd(dst, 0x2, false, 0x80000000);
    psil_cmd(src, 0x2, false, 0x80000000);
}

static void fill(uint64_t a, int len, uint8_t seed)
{
    for (int i = 0; i < len; i++) {
        qtest_writeb(qts, a + i, (uint8_t)(seed + i * 7));
    }
}

static bool same(uint64_t a, uint64_t b, int len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);

    qtest_memread(qts, a, x, len);
    qtest_memread(qts, b, y, len);
    return memcmp(x, y, len) == 0;
}

/*
 * The loopback pair.  Tx ring = TCHAN number (Table 10-112) in
 * RINGMEM(2); Tx return queue tq (RINGMEM(3)); the flow's destination
 * queue rq (RINGMEM(4)); free queue fq (RINGMEM(5), message mode: the
 * hardware pops it); the Rx channel's completion queue cq (RINGMEM(6));
 * a spare queue xq (RINGMEM(7)).  The Rx channel's default flow = its
 * number (10.1.3.15).
 */
typedef struct Pair {
    int tc, rc;
    uint32_t tq, rq, fq, cq, xq;
    int ntx;
} Pair;

static void pair_setup(Pair *p, uint32_t tcfg_extra)
{
    p->tc = 10;
    p->rc = 11;
    p->tq = 600;
    p->rq = 601;
    p->fq = 602;
    p->cq = 603;
    p->xq = 604;
    p->ntx = 0;
    ring_setup(p->tc, RINGMEM(2), QM_RING, ES8, 64);
    ring_setup(p->tq, RINGMEM(3), QM_RING, ES8, 64);
    ring_setup(p->rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(p->fq, RINGMEM(5), QM_MSG, ES8, 64);
    ring_setup(p->cq, RINGMEM(6), QM_RING, ES4, 64);
    ring_setup(p->xq, RINGMEM(7), QM_RING, ES8, 64);
    wr(rflow(p->rc) + 0x00, p->rq);                     /* RFA: dest queue */
    wr(rflow(p->rc) + 0x0c, (p->fq << 16) | p->fq);     /* RFD: FDQ0, FDQ1 */
    wr(rflow(p->rc) + 0x10, (p->fq << 16) | p->fq);     /* RFE: FDQ2, FDQ3 */
    wr(tcfg(p->tc) + 0x00, tcfg_extra | ((uint32_t)CHAN_3RDP << 16) |
       (1u << 10) | 16);
    wr(tcfg(p->tc) + 0x14, p->tq);
    wr(tcfg(p->tc) + 0x68, (PSIL_BASE + p->rc) | 0x8000);
    wr(rcfg(p->rc) + 0x00, ((uint32_t)CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(rcfg(p->rc) + 0x14, p->cq);
    wr(rcfg(p->rc) + 0x68, PSIL_BASE + p->tc);
    psil_pair(PSIL_BASE + p->tc, (PSIL_BASE + p->rc) | 0x8000);
    wr(rrt(p->rc), CTL_EN);
    wr(trt(p->tc), CTL_EN);
}

static void tx_push(Pair *p, uint64_t d)
{
    qtest_writeq(qts, RINGMEM(2) + 8 * p->ntx++, d);
    ring_db(p->tc, 1);
}

/*
 * TR packet descriptor (Tables 10-42..10-45): word 0 type 3, last entry;
 * word 1 64-byte records (code 2), packet ID 23:14, flow ID 13:0; word 2
 * the return queue; TRs from +64, then the responses (set to all ones
 * here, so a written one shows).
 */
static uint32_t trpd_w1(uint32_t pkt_id)
{
    return (2u << 24) | (pkt_id << 14) | 0x3fff;
}

static void trpd(uint64_t d, int ntr, uint32_t retq, uint32_t pkt_id)
{
    qtest_memset(qts, d, 0, 0x400);
    wr(d + 0, (3u << 30) | (uint32_t)(ntr - 1));
    wr(d + 4, trpd_w1(pkt_id));
    wr(d + 8, retq & 0xffff);
    for (int i = 0; i < ntr; i++) {
        wr(d + 64 + 64 * ntr + 4 * i, 0xffffffff);
    }
}

static uint32_t trpd_resp(uint64_t d, int ntr, int i)
{
    return rd(d + 64 + 64 * ntr + 4 * i);
}

/* TR i of a descriptor: type 1, ICNT0 bytes in one row at addr */
static void trpd_tr(uint64_t d, int i, uint64_t addr, uint16_t icnt0)
{
    uint64_t a = d + 64 + 64 * i;

    wr(a + 0, TRF_TYPE(1));
    wr(a + 4, icnt0 | (1u << 16));
    qtest_writeq(qts, a + 8, addr);
}

/* an Rx TR descriptor of one TR placing len bytes at dst, on the free
 * queue */
static void rx_tr(Pair *p, uint64_t d, uint64_t dst, uint16_t len,
                  uint32_t retq, uint32_t pkt_id)
{
    trpd(d, 1, retq, pkt_id);
    trpd_tr(d, 0, dst, len);
    msg_ring_push(p->fq, d);
}

/* a Tx TR descriptor of one TR reading len bytes at src: its last TR,
 * so EOP comes with its last byte (Table 10-92 note 4) */
static void tx_tr(Pair *p, uint64_t d, uint64_t src, uint16_t len)
{
    trpd(d, 1, p->tq, 0);
    trpd_tr(d, 0, src, len);
    tx_push(p, d);
}

/*
 * D182.  10.1.3.18 step 1: the host sets the packet ID of an Rx TR
 * descriptor (Table 10-43, word 1 23:14) "to a value that can be used to
 * correlate the packet" when it comes back: two Rx descriptors with
 * different IDs each take a packet and come back on the destination
 * queue with word 1 as the host wrote it.
 */
static void test_rx_tr_pkt_id(void)
{
    static const uint32_t id[2] = { 0x155, 0x2aa };
    Pair p;

    start();
    pair_setup(&p, 0);
    for (unsigned k = 0; k < 2; k++) {
        fill(BUF(k), 64, 1 + 40 * k);
        rx_tr(&p, DESC(8 + k), BUF(8 + k), 64, p.rq, id[k]);
    }
    for (unsigned k = 0; k < 2; k++) {
        tx_tr(&p, DESC(k), BUF(k), 64);
        WAIT_FOR(ring_occ(p.rq) == k + 1);
        g_assert_cmpuint(ring_occ(p.rq), ==, k + 1);
    }
    for (unsigned k = 0; k < 2; k++) {
        uint64_t d = ring_entry(4, k);

        g_assert_cmphex(d, ==, DESC(8 + k));
        g_assert_cmphex(trpd_resp(d, 1, 0) & 0xff, ==, 0);
        g_assert_true(same(BUF(k), BUF(8 + k), 64));
        g_assert_cmphex((rd(d + 4) >> 14) & 0x3ff, ==, id[k]);
        g_assert_cmphex(rd(d + 4), ==, trpd_w1(id[k]));
    }
    stop();
}

/*
 * D189.  10.1.3.18 step 1 / Table 10-44: a return queue of FFFFh in the
 * Rx TR descriptor sends it, completed, to the Rx flow's destination
 * queue (RFLOW_RFA DEST_QNUM); any other value names the queue.  The
 * first descriptor (FFFFh) comes back on the flow's queue rq, the second
 * (the spare queue xq) on xq and not on rq.
 */
static void test_rx_tr_retq_ffff(void)
{
    Pair p;

    start();
    pair_setup(&p, 0);
    fill(BUF(0), 64, 5);
    fill(BUF(1), 64, 77);
    rx_tr(&p, DESC(8), BUF(8), 64, 0xffff, 0);
    rx_tr(&p, DESC(9), BUF(9), 64, p.xq, 0);

    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(ring_occ(p.xq), ==, 0);
    g_assert_cmphex(ring_entry(4, 0), ==, DESC(8));
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_cmphex(rd(DESC(8) + 8) & 0xffff, ==, 0xffff);

    tx_tr(&p, DESC(1), BUF(1), 64);
    WAIT_FOR(ring_occ(p.xq) == 1);
    g_assert_cmpuint(ring_occ(p.xq), ==, 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(ring_entry(7, 0), ==, DESC(9));
    g_assert_true(same(BUF(1), BUF(9), 64));
    stop();
}

/*
 * T3.  10.2.3.2.5.2.5 / Table 10-91 note 1 / sheet 210 TCHAN_TCFG bit 31:
 * with PAUSE_ON_ERR 1 an error stops the channel where it is, and
 * TCHANRT_CTL reads ERROR together with PAUSE (and EN).  A Tx TR with
 * ICNT0 0 is trapped (response 03h); the descriptor queued behind it
 * does not run until the host writes CTL with PAUSE 0 (which, written
 * with bit 0 = 0, also clears TX_ERROR: sheet 209).  With PAUSE_ON_ERR 0
 * the same error sets ERROR alone and the next descriptor runs.
 */
static void pause_on_err_run(Pair *p, uint32_t tcfg_extra)
{
    pair_setup(p, tcfg_extra);
    fill(BUF(1), 64, 9);
    qtest_memset(qts, BUF(8), 0xee, 64);
    rx_tr(p, DESC(8), BUF(8), 64, p->rq, 0);
    tx_tr(p, DESC(0), BUF(0), 0);
    tx_tr(p, DESC(1), BUF(1), 64);
    WAIT_FOR(trpd_resp(DESC(0), 1, 0) != 0xffffffff);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, ST_ICNT0);
}

static void test_tx_pause_on_err_ctl(void)
{
    Pair p;

    start();
    pause_on_err_run(&p, TCFG_PAUSE_ON_ERR);
    run(50);
    g_assert_cmphex(rd(trt(p.tc)), ==, CTL_EN | CTL_PAUSE | CTL_ERROR);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    g_assert_cmphex(trpd_resp(DESC(1), 1, 0), ==, 0xffffffff);
    g_assert_cmphex(qtest_readb(qts, BUF(8)), ==, 0xee);
    wr(trt(p.tc), CTL_EN);
    g_assert_cmphex(rd(trt(p.tc)) & (CTL_PAUSE | CTL_ERROR), ==, 0);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(1), BUF(8), 64));
    g_assert_cmphex(rd(trt(p.tc)), ==, CTL_EN);
    stop();

    start();
    pause_on_err_run(&p, 0);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(1), BUF(8), 64));
    g_assert_cmphex(rd(trt(p.tc)), ==, CTL_EN | CTL_ERROR);
    stop();
}

/* ====================================================================
 * BCDMA (sheet 165): split Tx channel j, ring j
 * ==================================================================== */

#define BC_RING(j)      (0x35900000ULL + (j) * 0x100ULL)
#define BC_TCHANRT(j)   (0x35c00000ULL + (j) * 0x1000ULL)
#define BC_RINGRT(j)    (0x35e00000ULL + (j) * 0x2000ULL)
#define RR_FDB          0x0010
#define RR_FOCC         0x0018
#define RR_RDB          0x1010
#define RR_ROCC         0x1018
#define ROCC_TDOWN      (1u << 31)

/*
 * D307.  10.1.3.27 graceful step 8: after a Tx teardown with the reverse
 * occupancy not 0 the host writes the reverse doorbell with minus the
 * occupancy "to clear the remaining work", and the forward side is not
 * reset by it (a ring configuration write would be).  The model has no
 * BCDMA Tx data path, so nothing completes on a tchan's ring: the case
 * makes the reverse occupancy itself with a positive reverse doorbell
 * (sheet 165: ENTRY_CNT is a signed count added to the occupancy), which
 * shows the doorbell arithmetic around the teardown marker and that the
 * forward occupancy is kept, not a transfer left over by a teardown.
 */
static void test_bc_tx_teardown_rdb(void)
{
    const int j = 4;
    const uint64_t rr = BC_RINGRT(j), rt = BC_TCHANRT(j);

    start();
    wr(BC_RING(j) + 0x40, (uint32_t)RINGMEM(0));
    wr(BC_RING(j) + 0x44, 0);
    wr(BC_RING(j) + 0x48, 16);
    wr(rt, CTL_EN);
    wr(rr + RR_FDB, 3);
    wr(rr + RR_RDB, 2);
    g_assert_cmphex(rd(rr + RR_FOCC), ==, 3);
    g_assert_cmphex(rd(rr + RR_ROCC), ==, 2);

    wr(rt, CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(rt) & CTL_EN));
    g_assert_cmphex(rd(rt) & CTL_EN, ==, 0);
    g_assert_cmphex(rd(rr + RR_ROCC), ==, ROCC_TDOWN | 2);
    wr(rr + RR_RDB, 0xfe);                  /* minus the occupancy */
    g_assert_cmphex(rd(rr + RR_ROCC), ==, ROCC_TDOWN);
    g_assert_cmphex(rd(rr + RR_FOCC), ==, 3);
    wr(rr + RR_RDB, ROCC_TDOWN);            /* TDOWN_ACK */
    g_assert_cmphex(rd(rr + RR_ROCC), ==, 0);
    g_assert_cmphex(rd(rr + RR_FOCC), ==, 3);
    stop();
}

#define ADD(path, fn) qtest_add_func("/j784s4-dma-op-todo/" path, fn)

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    /* D182 */
    ADD("udma/rx-tr-pkt-id", test_rx_tr_pkt_id);
    /* D189 */
    ADD("udma/rx-tr-retq-ffff", test_rx_tr_retq_ffff);
    /* T3 */
    ADD("udma/tx-pause-on-err-ctl", test_tx_pause_on_err_ctl);
    /* D307 */
    ADD("bcdma/tx-teardown-rdb", test_bc_tx_teardown_rdb);
    return g_test_run();
}
