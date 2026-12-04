/*
 * QTest: J784S4 behaviour cases of TRM SPRUJ52E 10.1.3 (DMA operational
 * description) for rows of TRM 10.1.3
 * that were missing: 10.1.3.19, UDMA receive by direct TR (pass by
 * value, rows D192-D196).  Written from TI's text (10.1.3.19 steps 1-7,
 * Tables 10-85..10-88 for the TR response); register offsets from the
 * workbook J784S4_Registers_Public_20250808 (sheets 165, 201, 209, 210).
 * Addresses, ring/channel numbering and helpers as
 * tests/qtest/j784s4-dma-op-todo-test.c has them.
 *
 * A split-TR Tx channel (type 10) of the MAIN NAVSS sends over PSI-L to a
 * split-TR Rx channel of type 11 (by value: TCHAN 10 -> RCHAN 11).  The
 * Rx channel's TR queue is its default flow's FDQ0 (a ring-mode ring of
 * 64-byte elements: one TR record each); its responses go to the flow's
 * destination queue (a ring of 4-byte elements).  Ring events are observed
 * in the MAIN UDMASS INTA (row D197).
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

enum { QM_RING = 0 };
enum { ES4 = 0, ES8 = 1, ES32 = 3, ES64 = 4 };

/* TCHANRT_CTL / RCHANRT_CTL (sheet 209) */
#define CTL_EN      (1u << 31)
#define CTL_ERROR   (1u << 0)

/* TCHAN_TCFG (sheet 210) */
#define CHAN_3RDP   10          /* third party (split TR), by reference */
#define CHAN_3RDP_PBV 11        /* third party (split TR), by value */

#define TRF_TYPE(t)  ((uint32_t)(t))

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

/* MAIN UDMASS INTA (workbook sheet 214), only to observe events */
#define INTA_IMAP   0x30940000ULL
#define INTA_VINT(v) (0x33d00000ULL + 0x1000ULL * (v))
#define VINT_ENSET  0x00
#define VINT_STSET  0x10

static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    qtest_writeq(qts, INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    qtest_writeq(qts, INTA_VINT(v) + VINT_ENSET, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (qtest_readq(qts, INTA_VINT(v) + VINT_STSET) >> b) & 1;
}

/* ---- rings (10.2.4; cfg stride 0x100, RT stride 0x1000) */
static void ring_setup(uint32_t r, uint64_t ba, int mode, int es, uint32_t count)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48, ((uint32_t)mode << 30) |
       ((uint32_t)es << 24) | count);
}

static uint32_t ring_occ(uint32_t r) { return rd(RA_RT + r * 0x1000ULL + 0x18); }
static void ring_db(uint32_t r, int cnt)
{
    wr(RA_RT + r * 0x1000ULL + 0x10, (uint32_t)cnt & 0xff);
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
 * queue rq (RINGMEM(4), 4-byte elements: the TR responses); the flow's
 * FDQ0 fq (RINGMEM(5), ring mode, 64-byte elements: the Rx TR queue of
 * TR records); the Rx channel's completion queue cq (RINGMEM(6));
 * a spare queue xq (RINGMEM(7)).  The Rx channel's default flow = its
 * number (10.1.3.15).
 */
typedef struct Pair {
    int tc, rc;
    uint32_t tq, rq, fq, cq, xq;
    int ntx;
} Pair;

static void pair_setup(Pair *p)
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
    ring_setup(p->rq, RINGMEM(4), QM_RING, ES4, 64);
    ring_setup(p->fq, RINGMEM(5), QM_RING, ES64, 64);
    ring_setup(p->cq, RINGMEM(6), QM_RING, ES4, 64);
    ring_setup(p->xq, RINGMEM(7), QM_RING, ES8, 64);
    wr(rflow(p->rc) + 0x00, p->rq);                     /* RFA: dest queue */
    wr(rflow(p->rc) + 0x0c, (p->fq << 16) | p->fq);     /* RFD: FDQ0, FDQ1 */
    wr(rflow(p->rc) + 0x10, (p->fq << 16) | p->fq);     /* RFE: FDQ2, FDQ3 */
    wr(tcfg(p->tc) + 0x00, ((uint32_t)CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(tcfg(p->tc) + 0x14, p->tq);
    wr(tcfg(p->tc) + 0x68, (PSIL_BASE + p->rc) | 0x8000);
    wr(rcfg(p->rc) + 0x00, ((uint32_t)CHAN_3RDP_PBV << 16) | (1u << 10) | 16);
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

/* TR i of a descriptor: type 1, ICNT0 bytes in one row at addr */
static void trpd_tr(uint64_t d, int i, uint64_t addr, uint16_t icnt0)
{
    uint64_t a = d + 64 + 64 * i;

    wr(a + 0, TRF_TYPE(1));
    wr(a + 4, icnt0 | (1u << 16));
    qtest_writeq(qts, a + 8, addr);
}

/* a Tx TR descriptor of one TR reading len bytes at src: its last TR,
 * so EOP comes with its last byte (Table 10-92 note 4) */
static void tx_tr(Pair *p, uint64_t d, uint64_t src, uint16_t len)
{
    trpd(d, 1, p->tq, 0);
    trpd_tr(d, 0, src, len);
    tx_push(p, d);
}

/* TR record flags word: type, CMD_ID (23:16, Table 10-29) */
#define TRF_CMD_ID(c) ((uint32_t)(c) << 16)

/* RCHANRT_PCNT (sheet 209) */
#define RT_PCNT     0x400

/* the Rx TR queue's element k (RINGMEM(5), 64 bytes): a type 1 TR placing
 * icnt0 bytes at addr, then its doorbell */
static void rx_pbv_tr(Pair *p, int k, uint64_t addr, uint16_t icnt0,
                      uint8_t cmd_id)
{
    uint64_t a = RINGMEM(5) + 64ULL * k;

    qtest_memset(qts, a, 0, 64);
    wr(a + 0, TRF_TYPE(1) | TRF_CMD_ID(cmd_id));
    wr(a + 4, icnt0 | (1u << 16));
    qtest_writeq(qts, a + 8, addr);
    ring_db(p->fq, 1);
}

/* response k of the completion queue (RINGMEM(4), 4-byte elements) */
static uint32_t rx_pbv_resp(int k)
{
    return rd(RINGMEM(4) + 4ULL * k);
}

/*
 * D192, D194, D195, D196.  10.1.3.19 steps 1, 4-6: the host writes TR
 * records to the Rx TR queue; each is read from the ring in one move (no
 * descriptor), its data written, and its response written into the next
 * entry of the completion queue, in TR order.  Two TRs with CMD_IDs 11h
 * and 22h: the two packets land at their TRs' addresses, the queue holds
 * two responses, status 0, CMD_ID 11h then 22h; the TR queue is empty;
 * RCHANRT_PCNT counts two.
 */
static void test_rx_pbv_run(void)
{
    Pair p;

    start();
    pair_setup(&p);
    for (int k = 0; k < 2; k++) {
        fill(BUF(k), 64, 3 + 50 * k);
        qtest_memset(qts, BUF(8 + k), 0, 64);
        rx_pbv_tr(&p, k, BUF(8 + k), 64, k ? 0x22 : 0x11);
    }
    g_assert_cmpuint(ring_occ(p.fq), ==, 2);
    for (int k = 0; k < 2; k++) {
        tx_tr(&p, DESC(k), BUF(k), 64);
        WAIT_FOR(ring_occ(p.rq) == k + 1);
        g_assert_cmpuint(ring_occ(p.rq), ==, k + 1);
    }
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_true(same(BUF(1), BUF(9), 64));
    g_assert_cmphex(rx_pbv_resp(0) & 0xff, ==, 0);
    g_assert_cmphex((rx_pbv_resp(0) >> 16) & 0xff, ==, 0x11);
    g_assert_cmphex(rx_pbv_resp(1) & 0xff, ==, 0);
    g_assert_cmphex((rx_pbv_resp(1) >> 16) & 0xff, ==, 0x22);
    g_assert_cmpuint(ring_occ(p.fq), ==, 0);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 2);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_ERROR, ==, 0);
    stop();
}

/*
 * D193.  10.1.3.19 step 2: the TR queue's level status says TRs are
 * waiting and the channel is scheduled by it.  The Tx side sends a packet
 * while the Rx TR queue is empty: nothing lands and no response comes;
 * once the host adds a TR record (its doorbell raises the level), the
 * held packet lands and its response comes.
 */
static void test_rx_pbv_level(void)
{
    Pair p;

    start();
    pair_setup(&p);
    fill(BUF(0), 64, 9);
    qtest_memset(qts, BUF(8), 0, 64);
    tx_tr(&p, DESC(0), BUF(0), 64);
    run(50);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    g_assert_false(same(BUF(0), BUF(8), 64));
    rx_pbv_tr(&p, 0, BUF(8), 64, 0x33);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_cmphex(rx_pbv_resp(0), ==, 0x33u << 16);
    stop();
}

/*
 * D197.  10.1.3.19 step 7: the ring accelerator signals the Rx completion
 * queue's state to the INTA.  The flow's destination queue (the
 * completion queue of the responses) has a ring event (RING_EVENT, cfg
 * +0x4c, 10.2.4.2.3): no event while it is empty; the response the
 * channel writes into it sends the up event (the INTA status bit sets);
 * the host's pop of that one response (doorbell -1) empties it and sends
 * the down event (the bit clears).
 */
static void test_rx_pbv_cq_event(void)
{
    const uint32_t e = 4020, v = 203, b = 3;
    Pair p;

    start();
    inta_map(e, v, b);
    pair_setup(&p);
    wr(RA_CFG + p.rq * 0x100ULL + 0x4c, e);
    fill(BUF(0), 64, 21);
    qtest_memset(qts, BUF(8), 0, 64);
    rx_pbv_tr(&p, 0, BUF(8), 64, 0x44);
    run(5);
    g_assert_false(inta_bit(v, b));
    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_cmphex(rx_pbv_resp(0), ==, 0x44u << 16);
    run(2);
    g_assert_true(inta_bit(v, b));
    ring_db(p.rq, -1);
    run(2);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    g_assert_false(inta_bit(v, b));
    stop();
}

/*
 * Element k of a 32-byte-element Rx TR queue (RINGMEM(5)): one TR record
 * of type 0-3 (Table 10-47: type 0 fills 16 bytes, types 1-3 32) with the
 * given counts and strides, CMD_ID cmd_id, then its doorbell.
 */
static void rx_pbv_tr32(Pair *p, int k, unsigned type, uint64_t addr,
                        const uint16_t *icnt, const int32_t *dim,
                        uint8_t cmd_id)
{
    uint64_t a = RINGMEM(5) + 32ULL * k;

    qtest_memset(qts, a, 0, 32);
    wr(a + 0, TRF_TYPE(type) | TRF_CMD_ID(cmd_id));
    wr(a + 4, icnt[0] | (type >= 1 ? (uint32_t)icnt[1] << 16 : 0));
    qtest_writeq(qts, a + 8, addr);
    if (type >= 1) {
        wr(a + 16, (uint32_t)dim[1]);
    }
    if (type >= 2) {
        wr(a + 20, icnt[2] | (type >= 3 ? (uint32_t)icnt[3] << 16 : 0));
        wr(a + 24, (uint32_t)dim[2]);
    }
    if (type >= 3) {
        wr(a + 28, (uint32_t)dim[3]);
    }
    ring_db(p->fq, 1);
}

/*
 * 10.1.2.7.2 (Figure 10-7): a pass by
 * value queue holds whole TRs in its entries, of mixed types.  The Rx TR
 * queue is a ring of 32-byte elements holding a type 0, a type 1, a type
 * 2 and a type 3 TR, each placing 48 bytes in its own pattern (one row of
 * 48; 3 rows of 16 at a 32-byte pitch; 3 planes of 16 at 64; 3 cubes of
 * 2 rows of 8 at 16, cube pitch 128).  The Tx side sends four 48-byte
 * packets: each lands in its TR's pattern, the four responses come in
 * order with status 0 and the TRs' CMD_IDs, the TR queue is empty.
 */
static void test_pbv_mixed_types(void)
{
    static const uint16_t icnt[4][4] = {
        { 48, 1, 1, 1 }, { 16, 3, 1, 1 }, { 16, 1, 3, 1 }, { 8, 2, 1, 3 },
    };
    static const int32_t dim[4][4] = {
        { 0, 0, 0, 0 }, { 0, 32, 0, 0 }, { 0, 0, 64, 0 }, { 0, 16, 0, 128 },
    };
    Pair p;

    start();
    pair_setup(&p);
    ring_setup(p.fq, RINGMEM(5), QM_RING, ES32, 64);
    for (int k = 0; k < 4; k++) {
        fill(BUF(k), 48, 5 + 40 * k);
        qtest_memset(qts, BUF(8 + k), 0, 0x200);
        rx_pbv_tr32(&p, k, k, BUF(8 + k), icnt[k], dim[k], 0x10 + k);
    }
    g_assert_cmpuint(ring_occ(p.fq), ==, 4);
    for (int k = 0; k < 4; k++) {
        tx_tr(&p, DESC(k), BUF(k), 48);
        WAIT_FOR(ring_occ(p.rq) == k + 1);
        g_assert_cmpuint(ring_occ(p.rq), ==, k + 1);
    }
    /* type 0: one row */
    g_assert_true(same(BUF(0), BUF(8), 48));
    /* type 1: rows of 16 at 0, 32, 64 */
    for (int j = 0; j < 3; j++) {
        g_assert_true(same(BUF(1) + 16 * j, BUF(9) + 32 * j, 16));
    }
    g_assert_cmphex(qtest_readb(qts, BUF(9) + 16), ==, 0);
    /* type 2: planes of 16 at 0, 64, 128 */
    for (int j = 0; j < 3; j++) {
        g_assert_true(same(BUF(2) + 16 * j, BUF(10) + 64 * j, 16));
    }
    g_assert_cmphex(qtest_readb(qts, BUF(10) + 16), ==, 0);
    /* type 3: cubes at 0, 128, 256, each 2 rows of 8 at 0 and 16 */
    for (int j = 0; j < 3; j++) {
        g_assert_true(same(BUF(3) + 16 * j, BUF(11) + 128 * j, 8));
        g_assert_true(same(BUF(3) + 16 * j + 8, BUF(11) + 128 * j + 16, 8));
    }
    g_assert_cmphex(qtest_readb(qts, BUF(11) + 8), ==, 0);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rx_pbv_resp(k), ==, (uint32_t)(0x10 + k) << 16);
    }
    g_assert_cmpuint(ring_occ(p.fq), ==, 0);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 4);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_ERROR, ==, 0);
    stop();
}

#define ADD(path, fn) \
    qtest_add_func("/j784s4-trm-10.1.3-dma-op/" path, fn)

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    /* D192, D194, D195, D196 */
    ADD("udma/rx-pbv-run", test_rx_pbv_run);
    /* D193 */
    ADD("udma/rx-pbv-level", test_rx_pbv_level);
    /* D197 */
    ADD("udma/rx-pbv-cq-event", test_rx_pbv_cq_event);
    /* 10.1.2.7.2 */
    ADD("udma/pbv-mixed-types", test_pbv_mixed_types);
    return g_test_run();
}
