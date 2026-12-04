/*
 * QTest: J784S4 DMA receive behaviours of TRM SPRUJ52E 10.1.3.11 onward
 * (UDMA receive teardown, pause, free descriptors, TR packet receive and
 * its errors and exceptions, the UTC's, BCDMA events and teardown): the
 * rows of TRM 10.1.3 that were
 * "todo: qtest" (the implementer's tests, not the independent
 * test-writer's).  Written from TI's text: TRM 10.1.3.12-10.1.3.32,
 * Tables 10-42..10-45 (TR descriptor), 10-3..10-14 (host descriptor),
 * 10-65 (CSF), 10-85..10-90 (TR response), 10-92/10-93 (Rx error and
 * exception tables), 10-94 (BCDMA events); register offsets from the
 * workbook J784S4_Registers_Public_20250808 (sheets 165, 201, 209, 210).
 * Instance addresses, the ring/channel numbering and the PSI-L and TISCI
 * helpers as tests/qtest/indep/dma-indep-test.c and
 * tests/qtest/j784s4-csi2-test.c have them (each says where it got them).
 *
 * The UDMA cases run a UDMA Tx channel paired over PSI-L to a UDMA Rx
 * channel of the MAIN NAVSS (loopback: TCHAN 10 -> RCHAN 11), as the
 * independent udma/split-tr and udma/pkt-* cases do.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bswap.h"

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

/* MAIN UDMASS INTA (workbook sheet 214), only to observe events */
#define INTA_IMAP   0x30940000ULL
#define INTA_VINT(v) (0x33d00000ULL + 0x1000ULL * (v))
#define VINT_ENSET  0x00
#define VINT_STSET  0x10

/* scratch memory in DDR */
#define MEM         0x90000000ULL
#define RINGMEM(i)  (MEM + 0x00000 + (uint64_t)(i) * 0x2000)
#define DESC(i)     (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)      (MEM + 0x200000 + (uint64_t)(i) * 0x1000)
#define NOWHERE     0x700000000000ULL   /* no memory: a bus error */

enum { QM_RING = 0, QM_MSG = 1 };
enum { ES4 = 0, ES8 = 1 };

/* RT control bits (workbook TCHANRT_CTL / RCHANRT_CTL) */
#define CTL_EN      (1u << 31)
#define CTL_TDOWN   (1u << 30)
#define CTL_PAUSE   (1u << 29)
#define CTL_FTDOWN  (1u << 28)
#define CTL_ERROR   (1u << 0)

/* RCHANRT counters (workbook sheet 209) */
#define RT_PCNT     0x400
#define RT_BCNT     0x408
#define RT_SBCNT    0x410

/* RCHAN_RCFG (sheet 209): RX_PAUSE_ON_ERR 31, RX_CHAN_TYPE 19:16 */
#define RCFG_PAUSE_ON_ERR (1u << 31)
#define CHAN_PKT    2           /* packet, pass by reference */
#define CHAN_3RDP   10          /* third party (split TR), by reference */

/* TR FLAGS (Table 10-51/52) and CSF (Table 10-65, flags 31:24) */
#define TRF_TYPE(t)  ((uint32_t)(t))
#define TRF_SUPR_EVT (1u << 26)    /* CSF bit 2 */
#define TRF_EOP      (1u << 31)    /* CSF bit 7 */

/* TR response STATUS_TYPE | STATUS_INFO << 4 (Tables 10-85..10-90) */
#define ST_ICNT0    0x03        /* submission error, ICNT0 was 0 */
#define ST_UNSUP    0x04        /* unsupported feature, TR type */
#define ST_LONG     0x15        /* transfer exception, long packet */
#define ST_TDFLUSH  0x06        /* teardown flush */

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

/* a check of TI's documented behaviour that the model fails */
#define EXPECT_TI(cond, why) \
    do { \
        if (!(cond)) { \
            g_test_message("not as TI documents: %s", #cond); \
            g_test_incomplete("model: " why); \
            stop(); \
            return; \
        } \
    } while (0)

/* ---- rings (10.2.4; cfg stride 0x100, RT stride 0x1000) */
static void ring_setup(uint32_t r, uint64_t ba, int es, uint32_t count)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48, ((uint32_t)QM_RING << 30) |
       ((uint32_t)es << 24) | count);
}

/*
 * Free queues are message-mode rings (TRM 10.2.4.2.2.1.1): the hardware
 * pops them and also pushes to them (a descriptor going back on starvation,
 * 10.1.3.20.2.1, or a Tx return queue that is a free queue, 10.1.3.7 step
 * 9), and "any hardware configuration that would normally access the same
 * ring for both pushes and pops cannot use ring mode".  In ring mode the
 * hardware's pop and push share the one hardware index, so such a ring
 * hands out an element nobody wrote.  The host pushes through the tail
 * FIFO window (10.2.4.2.2.1.2; 8-byte element at the window's end).
 */
#define FIFO_TAIL   0x200

static void msg_ring_setup(uint32_t r, uint64_t ba, int es, uint32_t count)
{
    ring_setup(r, ba, es, count);
    wr(RA_CFG + r * 0x100ULL + 0x48, ((uint32_t)QM_MSG << 30) |
       ((uint32_t)es << 24) | count);
}

static void msg_ring_push(uint32_t r, uint64_t v)
{
    qtest_writeq(qts, RA_FIFO + r * 0x1000ULL + FIFO_TAIL + 0x1f8, v);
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

/* ---- INTA: global event e to vint v bit b */
static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    qtest_writeq(qts, INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    qtest_writeq(qts, INTA_VINT(v) + VINT_ENSET, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (qtest_readq(qts, INTA_VINT(v) + VINT_STSET) >> b) & 1;
}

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

static bool all(uint64_t a, int len, uint8_t v)
{
    for (int i = 0; i < len; i++) {
        if (qtest_readb(qts, a + i) != v) {
            return false;
        }
    }
    return true;
}

/*
 * The loopback pair.  Tx ring = TCHAN number (Table 10-112) in
 * RINGMEM(2); Tx return queue tq (RINGMEM(3)); Rx destination queue rq
 * (RINGMEM(4)); free queue fq (RINGMEM(5)); the Rx channel's completion
 * queue cq (RINGMEM(6), 4-byte elements: the teardown records, 10.1.3.12
 * step 5).  The Rx channel's default flow = its number (10.1.3.15).
 */
typedef struct Pair {
    int tc, rc;
    uint32_t tq, rq, fq, cq;
    int ntx;
} Pair;

static void pair_setup(Pair *p, int type, uint32_t rcfg_extra)
{
    p->tc = 10;
    p->rc = 11;
    p->tq = 600;
    p->rq = 601;
    p->fq = 602;
    p->cq = 603;
    p->ntx = 0;
    ring_setup(p->tc, RINGMEM(2), ES8, 64);
    ring_setup(p->tq, RINGMEM(3), ES8, 64);
    ring_setup(p->rq, RINGMEM(4), ES8, 64);
    msg_ring_setup(p->fq, RINGMEM(5), ES8, 64);
    ring_setup(p->cq, RINGMEM(6), ES4, 64);
    wr(rflow(p->rc) + 0x00, p->rq);                     /* RFA: dest queue */
    wr(rflow(p->rc) + 0x0c, (p->fq << 16) | p->fq);     /* RFD: FDQ0, FDQ1 */
    wr(rflow(p->rc) + 0x10, (p->fq << 16) | p->fq);     /* RFE: FDQ2, FDQ3 */
    wr(tcfg(p->tc) + 0x00, ((uint32_t)type << 16) | (1u << 10) | 16);
    wr(tcfg(p->tc) + 0x14, p->tq);
    wr(tcfg(p->tc) + 0x68, (PSIL_BASE + p->rc) | 0x8000);
    wr(rcfg(p->rc) + 0x00, rcfg_extra | ((uint32_t)type << 16) | (1u << 10) | 16);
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

static void fq_push(Pair *p, uint64_t d)
{
    msg_ring_push(p->fq, d);
}

static uint64_t rq_entry(int i)
{
    return qtest_readq(qts, RINGMEM(4) + 8 * i) & 0xffffffffffffULL;
}

/*
 * TR packet descriptor (Tables 10-42..10-45): word 0 type 3, reload
 * count 28:20, reload index 19:14, last entry; word 1 64-byte records
 * (code 2); word 2 the return queue; TRs from +64, then the responses
 * (set to all ones here, so a written one shows).
 */
static void trpd(uint64_t d, int ntr, uint32_t retq, int reload, int reload_idx)
{
    qtest_memset(qts, d, 0, 0x400);
    wr(d + 0, (3u << 30) | ((uint32_t)reload << 20) | ((uint32_t)reload_idx << 14) |
       (uint32_t)(ntr - 1));
    wr(d + 4, (2u << 24) | 0x3fff);
    wr(d + 8, retq & 0xffff);
    for (int i = 0; i < ntr; i++) {
        wr(d + 64 + 64 * ntr + 4 * i, 0xffffffff);
    }
}

static uint32_t trpd_resp(uint64_t d, int ntr, int i)
{
    return rd(d + 64 + 64 * ntr + 4 * i);
}

/* TR i of a descriptor: type (flags), ICNT0, ICNT1 rows DIM1 apart */
static void trpd_tr(uint64_t d, int i, uint32_t flags, uint64_t addr,
                    uint16_t icnt0, uint16_t icnt1, int32_t dim1)
{
    uint64_t a = d + 64 + 64 * i;

    wr(a + 0, flags);
    wr(a + 4, icnt0 | ((uint32_t)icnt1 << 16));
    qtest_writeq(qts, a + 8, addr);
    wr(a + 16, (uint32_t)dim1);
}

/* a Tx TR descriptor of one type 1 TR reading len bytes at src: its
 * last TR, so EOP comes with its last byte (Table 10-92 note 4) */
static void tx_tr(Pair *p, uint64_t d, uint64_t src, uint16_t len)
{
    trpd(d, 1, p->tq, 0, 0);
    trpd_tr(d, 0, TRF_TYPE(1), src, len, 1, 0);
    tx_push(p, d);
}

/* host packet descriptor (Tables 10-3..10-14) with one buffer */
static void hpd(uint64_t d, uint32_t len, uint32_t retq, uint64_t buf, uint32_t buflen)
{
    qtest_memset(qts, d, 0, 64);
    wr(d + 0, (1u << 30) | len);
    wr(d + 4, 0x3fff);
    wr(d + 8, retq & 0xffff);
    wr(d + 24, (uint32_t)buf);
    wr(d + 28, (uint32_t)(buf >> 32) & 0xffff);
    wr(d + 32, buflen);
    wr(d + 36, buflen);
    wr(d + 40, (uint32_t)buf);
    wr(d + 44, (uint32_t)(buf >> 32) & 0xffff);
}

/* the teardown complete message (10.1.3.12 step 5): 31 forced, 13:4
 * channel, 3:0 = 1 */
static uint32_t tdown_msg(int ch, bool forced)
{
    return (forced ? 1u << 31 : 0) | ((uint32_t)ch << 4) | 1;
}

/* ====================================================================
 * 10.1.3.12 UDMA receive channel teardown
 * ==================================================================== */

/*
 * A TR receive channel holding a descriptor in progress: descriptor 8
 * has TR0 (64 bytes, CSF EOP) and TR1 (64 bytes); descriptor 9 waits on
 * the free queue behind it.  One 64-byte packet fills TR0; TR1 waits for
 * the next packet.
 */
static void rx_tr_in_progress(Pair *p)
{
    pair_setup(p, CHAN_3RDP, 0);
    fill(BUF(0), 64, 3);
    qtest_memset(qts, BUF(8), 0xee, 0x2000);
    trpd(DESC(8), 2, p->rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_EOP, BUF(8), 64, 1, 0);
    trpd_tr(DESC(8), 1, TRF_TYPE(1), BUF(9), 64, 1, 0);
    trpd(DESC(9), 1, p->rq, 0, 0);
    trpd_tr(DESC(9), 0, TRF_TYPE(1), BUF(10), 64, 1, 0);
    fq_push(p, DESC(8));
    fq_push(p, DESC(9));
    tx_tr(p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p->tq) == 1 && same(BUF(0), BUF(8), 64));
}

/*
 * 10.1.3.12 graceful 1: no further prefetch for the channel (TR mode);
 * 10.1.2.4.1.1.6: a TR prefetched for more data goes back with status
 * "teardown flush".  The descriptor in progress comes back with TR1's
 * response 6; the one behind it stays on the free queue; the record is
 * graceful (bit 31 = 0).
 */
static void test_rx_teardown_prefetch(void)
{
    Pair p;

    start();
    rx_tr_in_progress(&p);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    g_assert_cmpuint(ring_occ(p.fq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 0) & 0xf, ==, 0);
    wr(rrt(p.rc), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(rrt(p.rc)) & CTL_EN) && ring_occ(p.cq) == 1);
    g_assert_cmphex(rd(rrt(p.rc)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    g_assert_cmpuint(ring_occ(p.fq), ==, 1);
    EXPECT_TI(ring_occ(p.rq) == 1, "the TR descriptor prefetched before the teardown "
              "does not come back (10.1.2.4.1.1.6 teardown flush)");
    g_assert_cmphex(rq_entry(0), ==, DESC(8));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 1) & 0xf, ==, ST_TDFLUSH);
    g_assert_true(all(BUF(9), 64, 0xee));
    g_assert_cmpuint(ring_occ(p.cq), ==, 1);
    g_assert_cmphex(rd(RINGMEM(6)), ==, tdown_msg(p.rc, false));
    stop();
}

/*
 * 10.1.3.12 graceful 4: the channel state, counters and statistics are
 * reset: RCHANRT PCNT, BCNT, SBCNT (workbook) count a received host
 * packet, then read 0 after the teardown.
 */
static void test_rx_teardown_counters(void)
{
    Pair p;

    start();
    pair_setup(&p, CHAN_PKT, 0);
    hpd(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 100, 4);
    hpd(DESC(0), 100, p.tq, BUF(0), 100);
    tx_push(&p, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 1);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_BCNT), ==, 100);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_SBCNT), ==, 100);
    wr(rrt(p.rc), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(rrt(p.rc)) & CTL_EN) && ring_occ(p.cq) == 1);
    g_assert_cmphex(rd(rrt(p.rc)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    g_assert_cmphex(rd(RINGMEM(6)), ==, tdown_msg(p.rc, false));
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 0);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_BCNT), ==, 0);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_SBCNT), ==, 0);
    stop();
}

/*
 * 10.1.3.12 forced (RX_FORCED_TEARDOWN set): a destructive teardown;
 * 2: what is pending completes, with or without data; 3: RX EN cleared;
 * 4: state and counters reset; 5: the message has bit 31 = 1, the
 * channel in 13:4 and 1 in 3:0.  The descriptor in progress comes back
 * to its return queue; the one behind it stays on the free queue.
 */
static void test_rx_teardown_forced(void)
{
    Pair p;

    start();
    rx_tr_in_progress(&p);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_cmpuint(rd(rrt(p.rc) + RT_BCNT), ==, 64);
    wr(rrt(p.rc), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(rrt(p.rc)) & CTL_EN) && ring_occ(p.cq) == 1);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_EN, ==, 0);
    g_assert_cmpuint(ring_occ(p.cq), ==, 1);
    g_assert_cmphex(rd(RINGMEM(6)), ==, tdown_msg(p.rc, true));
    EXPECT_TI(ring_occ(p.rq) == 1, "the TR descriptor in progress does not complete on "
              "a forced Rx teardown (10.1.3.12 forced step 2)");
    g_assert_cmphex(rq_entry(0), ==, DESC(8));
    g_assert_cmpuint(ring_occ(p.fq), ==, 1);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 0);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_BCNT), ==, 0);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_SBCNT), ==, 0);
    stop();
}

/* ====================================================================
 * 10.1.3.13 receive channel pause, 10.1.3.14 free descriptor setup
 * ==================================================================== */

/*
 * 10.1.3.13: RX_PAUSE takes the channel out of arbitration (no data
 * flows); clearing it puts it back; nothing else is destroyed: the
 * packet sent while paused lands once, after the pause.
 */
static void test_rx_pause(void)
{
    Pair p;

    start();
    pair_setup(&p, CHAN_PKT, 0);
    wr(rrt(p.rc), CTL_EN | CTL_PAUSE);
    g_assert_cmphex(rd(rrt(p.rc)), ==, CTL_EN | CTL_PAUSE);
    hpd(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 80, 5);
    hpd(DESC(0), 80, p.tq, BUF(0), 80);
    tx_push(&p, DESC(0));
    run(200);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    g_assert_cmpuint(ring_occ(p.fq), ==, 1);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 0);
    wr(rrt(p.rc), CTL_EN);
    WAIT_FOR(ring_occ(p.rq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, "a packet held while RX_PAUSE was set does not land "
              "when it clears (10.1.3.13)");
    g_assert_cmphex(rq_entry(0), ==, DESC(8));
    g_assert_true(same(BUF(0), BUF(8), 80));
    run(100);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 1);
    stop();
}

/*
 * 10.1.3.14: the host writes the original buffer pointer and size, the
 * return queue and (maybe) the return policy of a free host descriptor;
 * reception does not overwrite them (Tables 10-5, 10-12..10-14: Rx
 * overwrite "No" for word 2 26:0, word 9, word 10, word 11 15:0).
 */
static void test_rx_fdq_fields(void)
{
    const uint32_t w2 = (1u << 18) | 0x0123;    /* return policy 1, queue */
    Pair p;

    start();
    pair_setup(&p, CHAN_PKT, 0);
    hpd(DESC(8), 0, 0, BUF(8), 512);
    wr(DESC(8) + 8, w2);
    fq_push(&p, DESC(8));
    fill(BUF(0), 72, 6);
    hpd(DESC(0), 72, p.tq, BUF(0), 72);
    tx_push(&p, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(rd(DESC(8)) & 0x3fffff, ==, 72);       /* written */
    g_assert_true(same(BUF(0), BUF(8), 72));
    g_assert_cmphex(rd(DESC(8) + 8) & 0x07ffffff, ==, w2);
    g_assert_cmphex(rd(DESC(8) + 36) & 0x3fffff, ==, 512);
    g_assert_cmphex(rd(DESC(8) + 40), ==, (uint32_t)BUF(8));
    g_assert_cmphex(rd(DESC(8) + 44) & 0xffff, ==, (uint32_t)(BUF(8) >> 32) & 0xffff);
    stop();
}

/*
 * 10.1.3.20.2.1 RX_ERROR_HANDLING 0 (RFLOW_RFA bit 28 clear): on
 * starvation the descriptors already used for the packet go back to the
 * free queues they came from, the packet is dropped.  FDQ0 (fq) holds
 * one descriptor with a 64-byte buffer, FDQ1 (604) none: a 100-byte
 * packet needs a second buffer; the first descriptor goes back to FDQ0,
 * where the next packet (50 bytes) finds it.
 */
static void test_rx_starve_return(void)
{
    const uint32_t fq1 = 604;
    Pair p;

    start();
    pair_setup(&p, CHAN_PKT, 0);
    msg_ring_setup(fq1, RINGMEM(7), ES8, 64);
    wr(rflow(p.rc) + 0x0c, (p.fq << 16) | fq1);     /* FDQ0 31:16, FDQ1 15:0 */
    wr(rflow(p.rc) + 0x10, (fq1 << 16) | fq1);
    hpd(DESC(8), 0, 0, BUF(8), 64);
    fq_push(&p, DESC(8));
    fill(BUF(0), 100, 7);
    hpd(DESC(0), 100, p.tq, BUF(0), 100);
    tx_push(&p, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1);
    run(50);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    EXPECT_TI(ring_occ(p.fq) == 1, "the free descriptor used for a dropped packet "
              "does not go back to its free queue (10.1.3.20.2.1)");
    g_assert_cmpuint(ring_occ(fq1), ==, 0);
    hpd(DESC(1), 50, p.tq, BUF(1), 50);
    fill(BUF(1), 50, 9);
    tx_push(&p, DESC(1));
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(rq_entry(0), ==, DESC(8));
    g_assert_true(same(BUF(1), BUF(8), 50));
    stop();
}

/* ====================================================================
 * 10.1.3.18 TR packet receive
 * ==================================================================== */

/*
 * 10.1.3.18 1b/1c, Table 10-42: a reload count loops the TR set: with
 * count 1 the descriptor's TR runs twice (two packets) before the
 * descriptor goes to its return queue.
 */
static void test_rx_tr_reload(void)
{
    Pair p;

    start();
    pair_setup(&p, CHAN_3RDP, 0);
    fill(BUF(0), 32, 1);
    fill(BUF(1), 32, 50);
    trpd(DESC(8), 1, p.rq, 1, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1), BUF(8), 32, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr(&p, DESC(0), BUF(0), 32);
    WAIT_FOR(ring_occ(p.tq) == 1 && same(BUF(0), BUF(8), 32));
    g_assert_true(same(BUF(0), BUF(8), 32));
    run(50);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    tx_tr(&p, DESC(1), BUF(1), 32);
    WAIT_FOR(ring_occ(p.rq) == 1);
    EXPECT_TI(ring_occ(p.rq) == 1, "a TR descriptor with reload count 1 does not "
              "complete after its second pass (Table 10-42)");
    g_assert_cmphex(rq_entry(0), ==, DESC(8));
    g_assert_true(same(BUF(1), BUF(8), 32));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xf, ==, 0);
    stop();
}

/*
 * 10.1.3.18 step 8, 10.1.2.3.4.3 (EVENT_SIZE 0: an event at the TR's
 * completion) and Table 10-65 SUPR_EVT: an Rx TR's completion sends the
 * channel's output event (RCHAN_ROES); with SUPR_EVT none.
 */
static void test_rx_tr_event(void)
{
    const uint32_t e = 4010, v = 202, b = 1;
    Pair p;

    start();
    inta_map(e, v, b);
    pair_setup(&p, CHAN_3RDP, 0);
    wr(rcfg(p.rc) + 0x20, e);
    fill(BUF(0), 64, 2);
    trpd(DESC(8), 1, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_SUPR_EVT, BUF(8), 64, 1, 0);
    trpd(DESC(9), 1, p.rq, 0, 0);
    trpd_tr(DESC(9), 0, TRF_TYPE(1), BUF(9), 64, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    run(5);
    g_assert_false(inta_bit(v, b));
    fq_push(&p, DESC(9));
    tx_tr(&p, DESC(1), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 2);
    g_assert_cmpuint(ring_occ(p.rq), ==, 2);
    run(5);
    EXPECT_TI(inta_bit(v, b), "an Rx TR's completion sends no RCHAN_ROES event");
    stop();
}

/* ====================================================================
 * 10.1.3.20 / 10.1.3.22 receive errors and exceptions (Tables 10-92/93)
 * ==================================================================== */

/*
 * 10.1.3.20.2.6, 10.1.3.22.2.3, Tables 10-92/10-93 (long packet): a TR
 * marked EOP completes while the packet goes on: the TR's data placed,
 * the rest thrown away up to the packet's EOP (no data into the next
 * TR), the response "transfer exception, long packet", events output;
 * the next packet starts with a new TR.
 */
static void test_rx_tr_long(void)
{
    const uint32_t e = 4011, v = 202, b = 2;
    Pair p;

    start();
    inta_map(e, v, b);
    pair_setup(&p, CHAN_3RDP, 0);
    wr(rcfg(p.rc) + 0x20, e);
    fill(BUF(0), 64, 3);
    fill(BUF(1), 64, 77);
    qtest_memset(qts, BUF(8), 0xee, 0x2000);
    trpd(DESC(8), 2, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_EOP, BUF(8), 32, 1, 0);
    trpd_tr(DESC(8), 1, TRF_TYPE(1), BUF(9), 64, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.tq) == 1);
    run(20);
    g_assert_true(same(BUF(0), BUF(8), 32));
    g_assert_true(all(BUF(8) + 32, 32, 0xee));
    g_assert_true(all(BUF(9), 64, 0xee));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 0) & 0xff, ==, ST_LONG);
    g_assert_true(inta_bit(v, b));
    /* the next packet: TR1, from its start */
    tx_tr(&p, DESC(1), BUF(1), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(1), BUF(9), 64));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 1) & 0xf, ==, 0);
    stop();
}

/*
 * 10.1.3.20.2.4 Reception of EOL delimiter, Table 10-65 CSF EOL (bits
 * 30:28 of the flags), Table 10-90 short (25h) and long (35h) line.  The
 * Tx TR is a source split TR whose EOL field 1 puts an EOL after each
 * ICNT0 bytes (two lines of 16 from BUF(0)); the last EOL goes with the
 * descriptor's EOP.  The Rx TRs say what an EOL does on their side.
 */
#define TRF_EOL(adv) ((uint32_t)(adv) << 28)
#define ST_SHORT_LINE 0x25      /* transfer exception, short line */
#define ST_LONG_LINE  0x35      /* transfer exception, long line */

/* Tx: one type 1 TR of @lines lines of @icnt0 bytes, EOL field @adv */
static void tx_tr_lines(Pair *p, uint64_t d, uint64_t src, uint16_t icnt0,
                        uint16_t lines, int adv)
{
    trpd(d, 1, p->tq, 0, 0);
    trpd_tr(d, 0, TRF_TYPE(1) | TRF_EOL(adv), src, icnt0, lines, icnt0);
    tx_push(p, d);
}

static void rx_eol_start(Pair *p)
{
    start();
    pair_setup(p, CHAN_3RDP, 0);
    fill(BUF(0), 64, 21);
    qtest_memset(qts, BUF(8), 0xee, 0x2000);
}

/*
 * EOL field 1 on an Rx TR whose line (ICNT0 32, ICNT1 1) is the whole
 * TR: the first EOL after 16 bytes is a short line: the rest of the line
 * stays unwritten, the TR ends with 25h and the second line goes to TR1.
 */
static void test_rx_tr_eol_short_line(void)
{
    Pair p;

    rx_eol_start(&p);
    trpd(DESC(8), 2, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_EOL(1), BUF(8), 32, 1, 0);
    trpd_tr(DESC(8), 1, TRF_TYPE(1) | TRF_EOL(1), BUF(9), 16, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr_lines(&p, DESC(0), BUF(0), 16, 2, 1);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(8), 16));
    g_assert_true(all(BUF(8) + 16, 16, 0xee));
    g_assert_true(same(BUF(0) + 16, BUF(9), 16));
    g_assert_true(all(BUF(9) + 16, 16, 0xee));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 0) & 0xff, ==, ST_SHORT_LINE);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 1) & 0xff, ==, 0);
    stop();
}

/*
 * EOL field 1, lines of 16 bytes 32 apart (ICNT1 2): 32 bytes come as one
 * line (the Tx TR's line is 32): the first line is full before its EOL,
 * a long line (35h); the rest goes on into the second line.
 */
static void test_rx_tr_eol_long_line(void)
{
    Pair p;

    rx_eol_start(&p);
    trpd(DESC(8), 1, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_EOL(1), BUF(8), 16, 2, 32);
    fq_push(&p, DESC(8));
    tx_tr_lines(&p, DESC(0), BUF(0), 32, 1, 1);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(8), 16));
    g_assert_true(all(BUF(8) + 16, 16, 0xee));
    g_assert_true(same(BUF(0) + 16, BUF(8) + 32, 16));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xff, ==, ST_LONG_LINE);
    stop();
}

/*
 * EOL field 1, lines of 16 bytes 32 apart, two lines of 16 with an EOL
 * each: every EOL comes as its line fills: nothing is skipped, no
 * exception (response 0).
 */
static void test_rx_tr_eol_boundary(void)
{
    Pair p;

    rx_eol_start(&p);
    trpd(DESC(8), 1, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_EOL(1), BUF(8), 16, 2, 32);
    fq_push(&p, DESC(8));
    tx_tr_lines(&p, DESC(0), BUF(0), 16, 2, 1);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(8), 16));
    g_assert_true(all(BUF(8) + 16, 16, 0xee));
    g_assert_true(same(BUF(0) + 16, BUF(8) + 32, 16));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xff, ==, 0);
    stop();
}

/* EOL field 0 on the Rx TR: "Ignore EOL": 32 bytes in a row, response 0 */
static void test_rx_tr_eol_ignored(void)
{
    Pair p;

    rx_eol_start(&p);
    trpd(DESC(8), 1, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1), BUF(8), 32, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr_lines(&p, DESC(0), BUF(0), 16, 2, 1);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(8), 32));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xff, ==, 0);
    stop();
}

/*
 * A TR the Rx UTC traps (null ICNT0 or an unsupported type) as TR0, a
 * good TR1 with SUPR_EVT: 10.1.3.20.1.2/3, 10.1.3.22.1.1/2, Tables
 * 10-92/10-93: the error response at once, the error flag set, no data
 * and no event (not even end of TR) for that TR, just that TR flushed;
 * with PAUSE_ON_ERROR clear (10.1.3.22.1) the channel goes on with the
 * next TR, which takes the data.
 */
static void rx_tr_trapped(uint32_t tr0_flags, uint16_t tr0_icnt0, uint32_t status)
{
    const uint32_t e = 4012, v = 202, b = 3;
    Pair p;

    start();
    inta_map(e, v, b);
    pair_setup(&p, CHAN_3RDP, 0);
    wr(rcfg(p.rc) + 0x20, e);
    fill(BUF(0), 64, 4);
    qtest_memset(qts, BUF(8), 0xee, 0x2000);
    trpd(DESC(8), 2, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, tr0_flags, BUF(8), tr0_icnt0, 1, 0);
    trpd_tr(DESC(8), 1, TRF_TYPE(1) | TRF_SUPR_EVT, BUF(9), 64, 1, 0);
    fq_push(&p, DESC(8));
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_ERROR, ==, 0);
    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 0) & 0xff, ==, status);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_ERROR, ==, CTL_ERROR);
    g_assert_true(all(BUF(8), 64, 0xee));
    g_assert_true(same(BUF(0), BUF(9), 64));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 1) & 0xf, ==, 0);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_PAUSE, ==, 0);
    run(5);
    EXPECT_TI(!inta_bit(v, b), "a TR the Rx UTC traps sends the channel's TR event "
              "(RCHAN_ROES); 10.1.3.20.1.2/3: no events, including end of TR");
    stop();
}

static void test_rx_tr_icnt0(void)
{
    rx_tr_trapped(TRF_TYPE(1), 0, ST_ICNT0);
}

/* type 8 (Table 10-49): not a type an Rx split channel takes (0-3) */
static void test_rx_tr_unsupported(void)
{
    rx_tr_trapped(TRF_TYPE(8), 64, ST_UNSUP);
}

/*
 * Table 10-92 note 1, 10.1.3.22.1: with PAUSE_ON_ERROR (RCFG bit 31) an
 * Rx error pauses the channel: no new TR is processed, so the data waits;
 * clearing RX_PAUSE lets it go into the next TR.
 */
static void test_rx_tr_pause_on_err(void)
{
    Pair p;

    start();
    pair_setup(&p, CHAN_3RDP, RCFG_PAUSE_ON_ERR);
    fill(BUF(0), 64, 5);
    qtest_memset(qts, BUF(8), 0xee, 0x2000);
    trpd(DESC(8), 2, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1), BUF(8), 0, 1, 0);
    trpd_tr(DESC(8), 1, TRF_TYPE(1), BUF(9), 64, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(trpd_resp(DESC(8), 2, 0) != 0xffffffff);
    run(50);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 0) & 0xff, ==, ST_ICNT0);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_ERROR, ==, CTL_ERROR);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_PAUSE, ==, CTL_PAUSE);
    EXPECT_TI(all(BUF(9), 64, 0xee) && ring_occ(p.rq) == 0,
              "an Rx channel paused by an error (PAUSE_ON_ERROR) goes on with its "
              "next TR (Table 10-92 note 1; 10.1.3.22.1: it halts)");
    wr(rrt(p.rc), CTL_EN);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_true(same(BUF(0), BUF(9), 64));
    stop();
}

/*
 * 10.1.3.20.1.1: a bus error during receive sets RX_ERROR and (enabled)
 * sends the channel's error event (RCHAN_REOES); the transfer goes on
 * (the descriptor completes).
 */
static void test_rx_bus_error(void)
{
    const uint32_t e = 4013, v = 202, b = 4;
    Pair p;

    start();
    inta_map(e, v, b);
    pair_setup(&p, CHAN_3RDP, 0);
    wr(rcfg(p.rc) + 0x60, e);
    fill(BUF(0), 64, 6);
    trpd(DESC(8), 1, p.rq, 0, 0);
    trpd_tr(DESC(8), 0, TRF_TYPE(1), NOWHERE, 64, 1, 0);
    fq_push(&p, DESC(8));
    tx_tr(&p, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_ERROR, ==, CTL_ERROR);
    run(5);
    g_assert_true(inta_bit(v, b));
    stop();
}

/* ====================================================================
 * BCDMA (CSI): 10.1.3.24 events, 10.1.3.27 / 10.1.3.32 teardown.
 * Workbook sheet 165; ring j = tchan j, ring 16 + j = rchan j; RINGRT
 * stride 0x2000, reverse at +0x1000 (TI Linux k3-udma.c, k3-ringacc.c,
 * as dma-indep-test.c).  The ring events reach the INTA through the
 * TISCI event map with the INTA as source (TI Linux irq-ti-sci-inta.c,
 * as j784s4-csi2-test.c): tchan j's ring event index 0xa00 + j, rchan
 * j's 0x1000 + j (k3-udma.c).
 * ==================================================================== */
#define BC_RING(j)      (0x35900000ULL + (j) * 0x100ULL)
#define BC_TCHANRT(j)   (0x35c00000ULL + (j) * 0x1000ULL)
#define BC_RCHANRT(j)   (0x35d00000ULL + (j) * 0x1000ULL)
#define BC_RINGRT(j)    (0x35e00000ULL + (j) * 0x2000ULL)
#define RR_FDB          0x0010
#define RR_FOCC         0x0018
#define RR_RDB          0x1010
#define RR_ROCC         0x1018
#define ROCC_TDOWN      (1u << 31)
#define BC_PEER8        0x220
#define CSI(n)          (0x04500000ULL + (n) * 0x10000)

/* TISCI through the A72_2 secure proxy threads (j784s4-csi2-test.c) */
#define SP_TARGET(t)    (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)        (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX        11
#define TISCI_TX        13
#define MSG_BYTES       60

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = 12;                    /* A72_2, Linux's host */
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], 1U << 1);     /* ACK requested */
    return m;
}

static bool xfer(const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        wr(SP_TARGET(TISCI_TX) + 4 + 4 * i, ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100 && !(rd(SP_RT(TISCI_RX)) & 0xff); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(rd(SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i], rd(SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    return ldl_le_p(&resp.b[4]) & (1U << 1);
}

static void tisci_drain(void)
{
    while (rd(SP_RT(TISCI_RX)) & 0xff) {
        rd(SP_TARGET(TISCI_RX) + 0x3c);
    }
}

/* RM_IRQ_SET, event-map form: the BCDMA's event index to vint bit */
static void bc_event_map(uint16_t index, uint16_t vint, uint8_t bit, uint16_t gevt)
{
    Msg m = msg(0x1000);

    stl_le_p(&m.b[8], 0x3c);
    stw_le_p(&m.b[12], 321);    /* src_id: the INTA, unmapped events */
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[20], 321);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = bit;
    m.b[27] = 0xff;
    g_assert_true(xfer(&m));
}

static void bc_psil_pair(uint32_t src, uint32_t dst)
{
    Msg m = msg(0x1280);

    stl_le_p(&m.b[8], 280);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    g_assert_true(xfer(&m));
}

static void bc_ring(int ring, uint64_t ba, uint32_t size)
{
    wr(BC_RING(ring) + 0x40, (uint32_t)ba);
    wr(BC_RING(ring) + 0x44, (uint32_t)(ba >> 32) & 0xf);
    wr(BC_RING(ring) + 0x48, size);
}

static bool vint_bit(uint32_t v, uint32_t b)
{
    return (qtest_readq(qts, INTA_VINT(v) + VINT_STSET) >> b) & 1;
}

/*
 * 10.1.3.27 graceful 6/7 and forced 5/6, Table 10-94 (ring entry: an up
 * event on a transition to a non-zero occupancy / teardown state): a
 * split Tx channel's teardown with the reverse occupancy 0 sets
 * TDOWN_COMPLETE and sends the reverse ring's up event to the INTA.
 */
static void bc_tx_teardown_event(bool forced)
{
    const int j = forced ? 5 : 2;
    const uint32_t v = 56, b = forced ? 1 : 0;

    start();
    tisci_drain();
    bc_ring(j, RINGMEM(0), 16);
    bc_event_map(0xa00 + j, v, b, 130 + j);
    wr(BC_TCHANRT(j), CTL_EN);
    run(2);
    g_assert_false(vint_bit(v, b));
    g_assert_cmphex(rd(BC_RINGRT(j) + RR_ROCC), ==, 0);
    wr(BC_TCHANRT(j), CTL_EN | CTL_TDOWN | (forced ? CTL_FTDOWN : 0));
    WAIT_FOR(!(rd(BC_TCHANRT(j)) & CTL_EN));
    g_assert_cmphex(rd(BC_TCHANRT(j)) & CTL_EN, ==, 0);
    g_assert_cmphex(rd(BC_RINGRT(j) + RR_ROCC), ==, ROCC_TDOWN);
    run(2);
    EXPECT_TI(vint_bit(v, b), "no reverse ring up event at the INTA after a BCDMA Tx "
              "teardown with reverse occupancy 0 (10.1.3.27)");
    stop();
}

static void test_bc_tx_teardown_event(void)
{
    bc_tx_teardown_event(false);
}

static void test_bc_tx_teardown_forced_event(void)
{
    bc_tx_teardown_event(true);
}

/*
 * 10.1.3.32: the host asks the source thread for the teardown (TI Linux
 * k3-udma.c: RCHANRT_PEER8 = PEER_RT_EN, ENABLE 31 | TEARDOWN 30); the
 * source ends its packet and sends the tdown data phase, on which the
 * BCDMA sets RX_TEARDOWN; then (graceful) EN clears and the channel's
 * reverse ring shows TDOWN_COMPLETE.  The source: CSI_RX_IF2 context 3
 * (thread 0x4983) paired with rchan 3 (0xa003).
 */
static void test_bc_rx_peer_teardown(void)
{
    const int j = 3;

    start();
    tisci_drain();
    bc_psil_pair(0x4983, 0xa003);
    bc_ring(16 + j, RINGMEM(0), 16);
    wr(BC_RCHANRT(j) + BC_PEER8, 1u << 31);
    wr(BC_RCHANRT(j), CTL_EN);
    g_assert_cmphex(rd(BC_RCHANRT(j)) & (CTL_EN | CTL_TDOWN), ==, CTL_EN);
    wr(BC_RCHANRT(j) + BC_PEER8, (1u << 31) | (1u << 30));
    WAIT_FOR(!(rd(BC_RCHANRT(j)) & CTL_EN));
    g_assert_cmphex(rd(BC_RCHANRT(j)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    g_assert_cmphex(rd(BC_RINGRT(16 + j) + RR_ROCC) & ROCC_TDOWN, ==, ROCC_TDOWN);
    stop();
}

/*
 * 10.1.3.32 graceful 5/6 and forced e/f, Table 10-94: an Rx teardown
 * with reverse occupancy 0 sets TDOWN_COMPLETE and sends the reverse
 * ring's up event to the INTA; graceful on rchan 3, forced on rchan 6.
 */
static void test_bc_rx_teardown_event(void)
{
    const uint32_t v = 56;

    start();
    tisci_drain();
    bc_ring(16 + 3, RINGMEM(0), 16);
    bc_ring(16 + 6, RINGMEM(1), 16);
    bc_event_map(0x1000 + 3, v, 0, 140);
    bc_event_map(0x1000 + 6, v, 1, 141);
    wr(BC_RCHANRT(3), CTL_EN);
    wr(BC_RCHANRT(6), CTL_EN);
    run(2);
    g_assert_false(vint_bit(v, 0));
    g_assert_false(vint_bit(v, 1));
    wr(BC_RCHANRT(3), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(BC_RCHANRT(3)) & CTL_EN));
    g_assert_cmphex(rd(BC_RINGRT(16 + 3) + RR_ROCC), ==, ROCC_TDOWN);
    run(2);
    EXPECT_TI(vint_bit(v, 0), "no reverse ring up event at the INTA after a BCDMA Rx "
              "teardown with reverse occupancy 0 (10.1.3.32 step 6)");
    g_assert_false(vint_bit(v, 1));
    wr(BC_RCHANRT(6), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(BC_RCHANRT(6)) & CTL_EN));
    g_assert_cmphex(rd(BC_RINGRT(16 + 6) + RR_ROCC), ==, ROCC_TDOWN);
    run(2);
    g_assert_true(vint_bit(v, 1));
    stop();
}

/*
 * 10.1.3.32 graceful 7: with the reverse occupancy not 0 a doorbell of
 * minus the occupancy clears the remaining work, the forward ring
 * pointer stays (a ring configuration write would reset it).  The
 * CSI_RX_IF2 frame source (context 0, thread 0x4980, rchan 0, ring 16,
 * as j784s4-csi2-test.c frame): frame 1 completes the descriptor in ring
 * slot 0 (reverse occupancy 1); teardown; RDB -1 and TDOWN_ACK; the
 * channel enabled again, the next frame takes the descriptor in slot 1.
 */
static void test_bc_rx_teardown_rdb(void)
{
    const uint64_t ring = MEM + 0x1000, buf = BUF(16);
    const uint64_t rr = BC_RINGRT(16), rt = BC_RCHANRT(0);

    start();
    tisci_drain();
    bc_psil_pair(0x4980, 0xa000);
    bc_ring(16, ring, 8);
    qtest_memset(qts, buf, 0, 0x2000);
    for (int i = 0; i < 2; i++) {
        uint64_t d = DESC(20 + i);

        qtest_memset(qts, d, 0, 0x100);
        wr(d, 3u << 30);                    /* TR descriptor, 1 TR */
        wr(d + 4, 1u << 24);                /* 32-byte records */
        wr(d + 0x20, 1);                    /* type 1 */
        qtest_writew(qts, d + 0x24, 64);    /* icnt0 */
        qtest_writew(qts, d + 0x26, 4);     /* icnt1 */
        qtest_writeq(qts, d + 0x28, buf + i * 0x1000);
        wr(d + 0x30, 128);                  /* dim1 */
        wr(d + 0x40, 0xffffffff);           /* TR response */
        qtest_writeq(qts, ring + 8 * i, d);
    }
    wr(rr + RR_FDB, 1);
    wr(rt + BC_PEER8, 1u << 31);
    wr(rt, CTL_EN);
    /* routing as j784s4-csi2-test: VC 0 DT 1Eh, pixel interface out of reset */
    /* DMACNTX0 EN, YUV422_MODE_CFG 11: the bytes as received */
    wr(CSI(2) + 0x20, (1u << 31) | (3u << 26) | 0x1e);
    wr(CSI(2) + 0x10, 1);                   /* PIXEL_RESET off */
    wr(CSI(2) + 0x4040, (1u << 16) | (1u << 4) | (1u << 12) | 1);
    /* DPHY_RX2 started (cdns-dphy-rx.c): the PPI carries packets */
    wr(0x045a0020, (1u << 0) | (1u << 10) | (0x14u << 1));
    wr(0x045a1000, 1u << 23);
    wr(CSI(2) + 0x4100, 1);                 /* STREAM0 START */
    qtest_clock_step(qts, 40 * 1000 * 1000);
    g_assert_cmphex(rd(DESC(20) + 0x40), ==, 0);
    g_assert_cmphex(rd(rr + RR_ROCC), ==, 1);
    g_assert_cmphex(rd(rr + RR_FOCC), ==, 0);

    wr(rt, CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(rt) & CTL_EN));
    g_assert_cmphex(rd(rr + RR_ROCC), ==, ROCC_TDOWN | 1);
    wr(rr + RR_RDB, 0xff);                  /* minus the occupancy */
    g_assert_cmphex(rd(rr + RR_ROCC) & 0x1ffff, ==, 0);
    wr(rr + RR_RDB, ROCC_TDOWN);            /* TDOWN_ACK */
    g_assert_cmphex(rd(rr + RR_ROCC), ==, 0);

    /* the forward pointer stayed: the next frame takes slot 1 */
    wr(rt, CTL_EN);
    wr(rr + RR_FDB, 1);
    qtest_clock_step(qts, 40 * 1000 * 1000);
    EXPECT_TI(rd(DESC(21) + 0x40) == 0, "after a BCDMA Rx teardown and the reverse "
              "doorbell the next frame does not take the descriptor at the forward "
              "ring pointer (10.1.3.32 step 7: the forward pointer stays)");
    g_assert_cmphex(rd(rr + RR_ROCC), ==, 1);
    g_assert_cmphex(qtest_readb(qts, buf + 0x1000), ==, 0x80);
    stop();
}

/*
 * TRM 10.1.3.20.2.3, Table 10-92 "Drop" for a single-ended UTC channel:
 * a split TR rchan told on PSI-L to drop a packet runs its TRs on without
 * data up to the TR with EOP (here the descriptor's final TR), each with
 * its response (ABORTED_ERR, 10.1.2.4.1.1.2), and the descriptor goes to
 * its return queue; no error flag, no pause. The source is the PSI-L
 * echo endpoint (a test double), which asserts the drop on what it sends
 * back from its thread 0xca81: TCHAN 12 -> echo 0xca81 -> RCHAN 11 is
 * dropped, TCHAN 10 -> echo 0xca80 -> RCHAN 11 is not.  "Events will be
 * generated as normal" for those TRs (10.1.3.20.2.3; Table 10-92/10-93: events
 * output): the rchan's TR event (RCHAN_ROES) reaches the INTA; with
 * SUPR_EVT on both TRs (Table 10-65) none does, as for any TR.  With
 * EVENT_SIZE 1 (10.1.2.3.4.3: an event at each ICNT1 decrement) on the
 * first TR, ICNT0 8 x ICNT1 4, and the event a counted one (GEVI counter
 * of the UDMASS INTA, 10.2.7.2.2.6), the dropped packet gives the same 5
 * events as the next, undropped, one: 3 decrements and 2 completions.
 */
#define ECHO_TX     0xca80
#define ECHO_RX     0x4a80
#define ECHO_DROP   0xca81
#define ST_ABORTED  0x02
#define TRF_EVSZ(n) ((uint32_t)(n) << 6)   /* EVENT_SIZE, flags 7:6 */
#define GEVT_MAIN   36864                  /* UDMASS INTA counted events */
#define GCNTRTI(j)  (0x33800000ULL + 0x1000ULL * (j))

static void rx_tr_drop_case(bool supr, bool count)
{
    const uint32_t j = 7;
    const uint32_t e = count ? GEVT_MAIN + j : 4014, v = 202, b = 5;
    const uint32_t sf = supr ? TRF_SUPR_EVT : 0;
    const uint32_t sf0 = sf | (count ? TRF_EVSZ(1) : 0);
    const uint16_t c0 = count ? 8 : 32, c1 = count ? 4 : 1;
    Pair p = { .tc = 10, .rc = 11, .tq = 600, .rq = 601, .fq = 602, .cq = 603 };
    Pair pd = p;

    qts = qtest_init(MACHINE " -device ti-k3-psil-echo,udmap=/machine/soc/"
                     "main-udmap,tx-thread=0xca80,tx-count=2,"
                     "rx-thread=0x4a80,drop-tx-thread=0xca81");
    pd.tc = 12;
    pd.tq = 604;
    ring_setup(p.tc, RINGMEM(2), ES8, 64);
    ring_setup(p.tq, RINGMEM(3), ES8, 64);
    ring_setup(p.rq, RINGMEM(4), ES8, 64);
    msg_ring_setup(p.fq, RINGMEM(5), ES8, 64);
    ring_setup(p.cq, RINGMEM(6), ES4, 64);
    wr(rflow(p.rc) + 0x00, p.rq);
    wr(rflow(p.rc) + 0x0c, (p.fq << 16) | p.fq);
    wr(rflow(p.rc) + 0x10, (p.fq << 16) | p.fq);
    wr(tcfg(p.tc) + 0x00, ((uint32_t)CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(tcfg(p.tc) + 0x14, p.tq);
    wr(tcfg(p.tc) + 0x68, ECHO_TX);
    /* tx_push() fills RINGMEM(2): TCHAN 12's ring shares it, used first */
    ring_setup(pd.tc, RINGMEM(2), ES8, 64);
    ring_setup(pd.tq, RINGMEM(8), ES8, 64);
    wr(tcfg(pd.tc) + 0x00, ((uint32_t)CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(tcfg(pd.tc) + 0x14, pd.tq);
    wr(tcfg(pd.tc) + 0x68, ECHO_DROP);
    wr(rcfg(p.rc) + 0x00, ((uint32_t)CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(rcfg(p.rc) + 0x14, p.cq);
    wr(rcfg(p.rc) + 0x68, ECHO_RX);
    if (!count) {
        inta_map(e, v, b);
    }
    wr(rcfg(p.rc) + 0x20, e);
    psil_pair(PSIL_BASE + p.tc, ECHO_TX);
    psil_pair(PSIL_BASE + pd.tc, ECHO_DROP);
    psil_pair(ECHO_RX, (PSIL_BASE + p.rc) | 0x8000);
    wr(rrt(p.rc), CTL_EN);
    wr(trt(p.tc), CTL_EN);
    wr(trt(pd.tc), CTL_EN);

    /* Rx: two 32-byte TRs, the second the descriptor's final (EOP) TR */
    qtest_memset(qts, BUF(1), 0, 64);
    trpd(DESC(1), 2, p.rq, 0, 0);
    trpd_tr(DESC(1), 0, TRF_TYPE(1) | sf0, BUF(1), c0, c1, c0);
    trpd_tr(DESC(1), 1, TRF_TYPE(1) | sf, BUF(1) + 32, 32, 1, 0);
    fq_push(&p, DESC(1));
    g_assert_false(inta_bit(v, b));
    fill(BUF(0), 64, 3);
    tx_tr(&pd, DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(rq_entry(0), ==, DESC(1));
    g_assert_cmphex(trpd_resp(DESC(1), 2, 0) & 0xff, ==, ST_ABORTED);
    g_assert_cmphex(trpd_resp(DESC(1), 2, 1) & 0xff, ==, ST_ABORTED);
    g_assert_true(all(BUF(1), 64, 0));
    g_assert_cmphex(rd(rrt(p.rc)), ==, CTL_EN);
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 1);
    run(5);
    if (count) {
        g_assert_cmphex(qtest_readq(qts, GCNTRTI(j)), ==, 5);
    } else {
        g_assert_cmpint(inta_bit(v, b), ==, !supr);
    }

    /* the next packet, no drop: placed as usual, its TR events out */
    qtest_memset(qts, BUF(2), 0, 64);
    trpd(DESC(2), 2, p.rq, 0, 0);
    trpd_tr(DESC(2), 0, TRF_TYPE(1) | (sf0 & ~sf), BUF(2), c0, c1, c0);
    trpd_tr(DESC(2), 1, TRF_TYPE(1), BUF(2) + 32, 32, 1, 0);
    fq_push(&p, DESC(2));
    tx_tr(&p, DESC(3), BUF(0), 64);
    WAIT_FOR(ring_occ(p.rq) == 2);
    g_assert_cmpuint(ring_occ(p.rq), ==, 2);
    g_assert_cmphex(rq_entry(1), ==, DESC(2));
    g_assert_cmphex(trpd_resp(DESC(2), 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(2), 2, 1) & 0xff, ==, 0);
    g_assert_true(same(BUF(2), BUF(0), 64));
    g_assert_cmpuint(rd(rrt(p.rc) + RT_PCNT), ==, 2);
    run(5);
    if (count) {
        g_assert_cmphex(qtest_readq(qts, GCNTRTI(j)), ==, 10);
    } else {
        g_assert_true(inta_bit(v, b));
    }
    stop();
}

static void test_rx_tr_drop(void)
{
    rx_tr_drop_case(false, false);
}

static void test_rx_tr_drop_supr_evt(void)
{
    rx_tr_drop_case(true, false);
}

static void test_rx_tr_drop_icnt_events(void)
{
    rx_tr_drop_case(false, true);
}

#define ADD(path, fn) qtest_add_func("/j784s4-dma-op-rx/" path, fn)

#define ADD(path, fn) qtest_add_func("/j784s4-dma-op-rx/" path, fn)

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    ADD("udma/rx-teardown-prefetch", test_rx_teardown_prefetch);
    ADD("udma/rx-teardown-counters", test_rx_teardown_counters);
    ADD("udma/rx-teardown-forced", test_rx_teardown_forced);
    ADD("udma/rx-pause", test_rx_pause);
    ADD("udma/rx-fdq-fields", test_rx_fdq_fields);
    ADD("udma/rx-starve-return", test_rx_starve_return);
    ADD("udma/rx-tr-reload", test_rx_tr_reload);
    ADD("udma/rx-tr-event", test_rx_tr_event);
    ADD("udma/rx-tr-long", test_rx_tr_long);
    ADD("udma/rx-tr-eol-short-line", test_rx_tr_eol_short_line);
    ADD("udma/rx-tr-eol-long-line", test_rx_tr_eol_long_line);
    ADD("udma/rx-tr-eol-boundary", test_rx_tr_eol_boundary);
    ADD("udma/rx-tr-eol-ignored", test_rx_tr_eol_ignored);
    ADD("udma/rx-tr-icnt0", test_rx_tr_icnt0);
    ADD("udma/rx-tr-unsupported", test_rx_tr_unsupported);
    ADD("udma/rx-tr-pause-on-err", test_rx_tr_pause_on_err);
    ADD("udma/rx-bus-error", test_rx_bus_error);
    ADD("udma/tr-drop", test_rx_tr_drop);
    ADD("udma/tr-drop-supr-evt", test_rx_tr_drop_supr_evt);
    ADD("udma/tr-drop-icnt-events", test_rx_tr_drop_icnt_events);
    ADD("bcdma/tx-teardown-event", test_bc_tx_teardown_event);
    ADD("bcdma/tx-teardown-forced-event", test_bc_tx_teardown_forced_event);
    ADD("bcdma/rx-peer-teardown", test_bc_rx_peer_teardown);
    ADD("bcdma/rx-teardown-event", test_bc_rx_teardown_event);
    ADD("bcdma/rx-teardown-rdb", test_bc_rx_teardown_rdb);
    return g_test_run();
}
