/*
 * qtest for behaviours of TRM SPRUJ52E 10.1.3 (DMA operational
 * description) that the UDMA-P model (hw/dma/ti-k3-udmap-engine.c) does
 * and no other case checks: the rows "todo: qtest" of the docs repo's
 * TRM 10.1.3 that this file turns into
 * implemented.  MAIN NAVSS only; block copy channels, no PSI-L peer.
 *
 * The ring, channel and TR helpers follow tests/qtest/indep/dma-indep-test.c
 * (that file is the independent test-writer's and is not edited): the
 * same addresses (SPRUJ52E Table 2-1, Tables 10-100/108/117), the same
 * descriptor layout (Tables 10-42..10-45, 10-49, 10-63).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define RA_CFG      0x31080000ULL
#define RA_RT       0x3c000000ULL
#define UD_TCHAN    0x30b00000ULL
#define UD_RCHAN    0x30c00000ULL
#define UD_TCHANRT  0x35000000ULL
#define UD_RCHANRT  0x34000000ULL

#define CHAN        10      /* a normal capacity channel */
#define CQ          600     /* a general purpose ring */

#define MEM         0x90000000ULL
#define RINGMEM(i)  (MEM + 0x00000 + (uint64_t)(i) * 0x2000)
#define DESC(i)     (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)      (MEM + 0x200000 + (uint64_t)(i) * 0x1000)

#define CTL_EN      (1u << 31)
#define CTL_TDOWN   (1u << 30)
#define CTL_PAUSE   (1u << 29)
#define CTL_FTDOWN  (1u << 28)
#define CTL_ERROR   (1u << 0)

#define RT_PCNT     0x400
#define RT_BCNT     0x408
#define RT_SBCNT    0x410

enum { QM_RING = 0 };
enum { ES4 = 0, ES8 = 1, ES64 = 4 };

static QTestState *qts;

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

static uint64_t tcfg(int c) { return UD_TCHAN + c * 0x100ULL; }
static uint64_t rcfg(int c) { return UD_RCHAN + c * 0x100ULL; }
static uint64_t trt(int c) { return UD_TCHANRT + c * 0x1000ULL; }
static uint64_t rrt(int c) { return UD_RCHANRT + c * 0x1000ULL; }

static void ring_setup(uint32_t r, uint64_t ba, int es, uint32_t count)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48,
       ((uint32_t)QM_RING << 30) | ((uint32_t)es << 24) | count);
}

static uint32_t ring_occ(uint32_t r) { return rd(RA_RT + r * 0x1000ULL + 0x18); }
static void ring_db(uint32_t r, int cnt)
{
    wr(RA_RT + r * 0x1000ULL + 0x10, (uint32_t)cnt & 0xff);
}

/* a type 15 TR (Tables 10-49, 10-63): a plain copy of @len bytes */
static void tr_copy_write(uint64_t a, uint32_t flags, uint64_t src,
                          uint64_t dst, uint16_t len)
{
    uint32_t w[16] = {
        flags, len | (1u << 16), (uint32_t)src, (uint32_t)(src >> 32), 0,
        1 | (1u << 16), 0, 0, 0, 0, (uint32_t)dst, (uint32_t)(dst >> 32),
        0, 0, len | (1u << 16), 1 | (1u << 16),
    };
    for (int i = 0; i < 16; i++) {
        wr(a + 4 * i, w[i]);
    }
}

#define TRF_TYPE(t)  ((uint32_t)(t))
#define TRF_CMDID(c) ((uint32_t)(c) << 16)

/* TR packet descriptor: 16-byte header, 64-byte TRs from +64, responses */
static void trpd_write(uint64_t d, int ntr, uint32_t retq)
{
    wr(d + 0, (3u << 30) | (uint32_t)(ntr - 1));
    wr(d + 4, (2u << 24) | 0x3fff);
    wr(d + 8, retq & 0xffff);
    wr(d + 12, 0);
    for (int i = 0; i < ntr; i++) {
        wr(d + 64 + 64 * ntr + 4 * i, 0xffffffff);
    }
}

static uint64_t trpd_tr(uint64_t d, int i) { return d + 64 + 64 * i; }
static uint32_t trpd_resp(uint64_t d, int ntr, int i)
{
    return rd(d + 64 + 64 * ntr + 4 * i);
}

/* block copy pair, TCFG/RCFG CHAN_TYPE @type, completion queue @cq */
static void bcopy_setup(int c, int type, uint32_t cq)
{
    wr(tcfg(c) + 0x00, ((uint32_t)type << 16) | (1u << 10) | 16);
    wr(tcfg(c) + 0x14, cq);
    wr(rcfg(c) + 0x00, ((uint32_t)type << 16) | (1u << 10) | 16);
    wr(rcfg(c) + 0x14, cq);
    wr(rrt(c), CTL_EN);
    wr(trt(c), CTL_EN);
}

/* the Tx ring of channel @c in ring mode, memory RINGMEM(2) */
static int txq_count;
static void txq_init(int c)
{
    ring_setup(c, RINGMEM(2), ES8, 64);
    txq_count = 0;
}
static void txq_push(int c, uint64_t ptr)
{
    qtest_writeq(qts, RINGMEM(2) + 8 * txq_count++, ptr);
    ring_db(c, 1);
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
 * 10.1.3.4 graceful teardown step 1: no further prefetch.  Two
 * descriptors wait on a paused channel's ring; a teardown (which clears
 * the pause) ends the channel without popping them: the Tx ring keeps
 * both, no data moves, the TCQ gets only the teardown record.
 */
static void test_tx_teardown_no_prefetch(void)
{
    qts = qtest_init("-machine j784s4-evm");
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    qtest_memset(qts, BUF(2), 0, 64);
    txq_init(CHAN);
    ring_setup(CQ, RINGMEM(3), ES4, 64);
    bcopy_setup(CHAN, 12, CQ);
    wr(trt(CHAN), CTL_EN | CTL_PAUSE);
    for (int k = 0; k < 2; k++) {
        trpd_write(DESC(k), 1, CQ);
        tr_copy_write(trpd_tr(DESC(k), 0), TRF_TYPE(15), BUF(0), BUF(1 + k), 64);
        txq_push(CHAN, DESC(k));
    }
    run(50);
    g_assert_cmpuint(ring_occ(CHAN), ==, 2);
    wr(trt(CHAN), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(trt(CHAN)) & CTL_EN));
    g_assert_cmphex(rd(trt(CHAN)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(ring_occ(CQ) >= 1);
    run(50);
    g_assert_cmpuint(ring_occ(CQ), ==, 1);
    g_assert_cmphex(rd(RINGMEM(3)), ==, ((uint32_t)CHAN << 4) | 1);
    g_assert_cmpuint(ring_occ(CHAN), ==, 2);
    g_assert_cmphex(rd(BUF(1)), ==, 0);
    g_assert_cmphex(rd(BUF(2)), ==, 0);
    qtest_quit(qts);
}

/*
 * 10.1.3.4 forced teardown step 4: the channel's counters are reset
 * (PCNT, BCNT, SBCNT 0 after a forced teardown), and the record has bit
 * 31 set.
 */
static void test_tx_teardown_forced_reset(void)
{
    qts = qtest_init("-machine j784s4-evm");
    fill(BUF(0), 256, 1);
    txq_init(CHAN);
    ring_setup(CQ, RINGMEM(3), ES8, 64);
    bcopy_setup(CHAN, 12, CQ);
    trpd_write(DESC(0), 1, CQ);
    tr_copy_write(trpd_tr(DESC(0), 0), TRF_TYPE(15), BUF(0), BUF(1), 256);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(CQ) == 1);
    g_assert_true(same(BUF(0), BUF(1), 256));
    g_assert_cmpuint(rd(trt(CHAN) + RT_PCNT), ==, 1);
    g_assert_cmpuint(rd(trt(CHAN) + RT_BCNT), ==, 256);
    wr(trt(CHAN), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(trt(CHAN)) & CTL_EN));
    g_assert_cmpuint(rd(trt(CHAN) + RT_PCNT), ==, 0);
    g_assert_cmpuint(rd(trt(CHAN) + RT_BCNT), ==, 0);
    g_assert_cmpuint(rd(trt(CHAN) + RT_SBCNT), ==, 0);
    WAIT_FOR(ring_occ(CQ) == 2);
    g_assert_cmpuint(ring_occ(CQ), ==, 2);
    g_assert_cmphex(rd(RINGMEM(3) + 8), ==,
                    0x80000000u | ((uint32_t)CHAN << 4) | 1);
    qtest_quit(qts);
}

/*
 * 10.1.3.12 forced Rx teardown (the host writes RX_TEARDOWN with
 * RX_FORCED_TEARDOWN): EN cleared, RX_TEARDOWN reads 1, the record on the
 * Rx channel's completion queue has bit 31 set (not graceful), the
 * channel in 13:4 and the teardown marker 1 in 3:0.
 */
static void test_rx_teardown_forced(void)
{
    int c = CHAN + 1;

    qts = qtest_init("-machine j784s4-evm");
    ring_setup(CQ, RINGMEM(3), ES4, 64);
    wr(rcfg(c) + 0x00, (2u << 16) | (1u << 10) | 16);
    wr(rcfg(c) + 0x14, CQ);
    wr(rrt(c), CTL_EN);
    wr(rrt(c), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(rrt(c)) & CTL_EN));
    g_assert_cmphex(rd(rrt(c)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(ring_occ(CQ) >= 1);
    g_assert_cmpuint(ring_occ(CQ), ==, 1);
    g_assert_cmphex(rd(RINGMEM(3)), ==, 0x80000000u | ((uint32_t)c << 4) | 1);
    qtest_quit(qts);
}

/*
 * Table 10-91 "TR Flush: just that TR", 10.1.3.22.1 (PAUSE_ON_ERROR
 * clear: the channel goes on with the next TR): a descriptor of three
 * TRs, an unsupported type (8), an ICNT0 = 0 copy, a good copy.  The
 * first two get their error responses (4 unsupported, 3 submission) and
 * move nothing, the third runs; the channel's error flag is set (Table
 * 10-91 "Error Flag Set: Yes" for both); the descriptor comes back once.
 */
static void test_tr_error_flush(void)
{
    qts = qtest_init("-machine j784s4-evm");
    fill(BUF(0), 64, 3);
    qtest_memset(qts, BUF(1), 0, 64);
    qtest_memset(qts, BUF(2), 0, 64);
    qtest_memset(qts, BUF(3), 0, 64);
    txq_init(CHAN);
    ring_setup(CQ, RINGMEM(3), ES8, 64);
    bcopy_setup(CHAN, 12, CQ);
    trpd_write(DESC(0), 3, CQ);
    tr_copy_write(trpd_tr(DESC(0), 0), TRF_TYPE(8), BUF(0), BUF(1), 64);
    tr_copy_write(trpd_tr(DESC(0), 1), TRF_TYPE(15), BUF(0), BUF(2), 0);
    tr_copy_write(trpd_tr(DESC(0), 2), TRF_TYPE(15), BUF(0), BUF(3), 64);
    txq_push(CHAN, DESC(0));
    WAIT_FOR(ring_occ(CQ) == 1);
    g_assert_cmpuint(ring_occ(CQ), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    g_assert_cmphex(trpd_resp(DESC(0), 3, 0) & 0xff, ==, 0x04);
    g_assert_cmphex(trpd_resp(DESC(0), 3, 1) & 0xff, ==, 0x03);
    g_assert_cmphex(trpd_resp(DESC(0), 3, 2) & 0xff, ==, 0x00);
    g_assert_cmphex(rd(BUF(1)), ==, 0);
    g_assert_cmphex(rd(BUF(2)), ==, 0);
    g_assert_true(same(BUF(0), BUF(3), 64));
    g_assert_cmphex((rd(trt(CHAN)) | rd(rrt(CHAN))) & CTL_ERROR, ==, CTL_ERROR);
    g_assert_cmphex(rd(trt(CHAN)) & CTL_PAUSE, ==, 0);
    qtest_quit(qts);
}

/*
 * 10.1.3.9 step 6: direct TR (pass by value, CHAN_TYPE 13): two TRs on
 * the ring, their responses enter the completion ring in TR order (CMD
 * ID in bits 23:16, Table 10-85).
 */
static void test_pbv_order(void)
{
    qts = qtest_init("-machine j784s4-evm");
    fill(BUF(0), 128, 5);
    ring_setup(CHAN, RINGMEM(2), ES64, 8);
    ring_setup(CQ, RINGMEM(3), ES4, 64);
    bcopy_setup(CHAN, 13, CQ);
    tr_copy_write(RINGMEM(2), TRF_TYPE(15) | TRF_CMDID(0x21), BUF(0), BUF(1), 128);
    tr_copy_write(RINGMEM(2) + 64, TRF_TYPE(15) | TRF_CMDID(0x42), BUF(0), BUF(2), 128);
    ring_db(CHAN, 2);
    WAIT_FOR(ring_occ(CQ) == 2);
    g_assert_cmpuint(ring_occ(CQ), ==, 2);
    g_assert_cmphex((rd(RINGMEM(3)) >> 16) & 0xff, ==, 0x21);
    g_assert_cmphex((rd(RINGMEM(3) + 4) >> 16) & 0xff, ==, 0x42);
    g_assert_true(same(BUF(0), BUF(1), 128));
    g_assert_true(same(BUF(0), BUF(2), 128));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    qtest_add_func("/j784s4-dma-op/tx-teardown-no-prefetch",
                   test_tx_teardown_no_prefetch);
    qtest_add_func("/j784s4-dma-op/tx-teardown-forced-reset",
                   test_tx_teardown_forced_reset);
    qtest_add_func("/j784s4-dma-op/rx-teardown-forced", test_rx_teardown_forced);
    qtest_add_func("/j784s4-dma-op/tr-error-flush", test_tr_error_flush);
    qtest_add_func("/j784s4-dma-op/pbv-order", test_pbv_order);
    return g_test_run();
}
