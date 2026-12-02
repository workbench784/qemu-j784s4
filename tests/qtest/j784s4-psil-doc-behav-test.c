/*
 * QTest: PSI-L thread behaviours of TRM SPRUJ52E 10.2.8 and 10.2.9 that
 * the PSI-L docs rows name (TRM 10.2.8;
 * TRM 10.2.9)
 *
 * Expectations from TI's documents only:
 * - 10.2.8.2.2.2: source threads 0x0000-0x7FFF, destination threads from
 *   0x8000; a source thread only transfers to a destination thread,
 *   transfers between threads of the same type do not occur;
 * - 10.2.8.2.2.4 and 10.2.8.2.2.4.1.1: each thread has registers that
 *   pair it and enable its data flow, written by configuration messages
 *   from the configuration proxy (CFG_PROXY); a source thread sends to
 *   the one target its pairing registers name;
 * - 10.2.3.2.2.8: PSI-L threads must be enabled to transfer data; a
 *   disabled thread drops the data phases sent to it;
 * - 10.3.1.3.2 Tables 10-187/188 (PDMA_PSILCFG_TX_ENABLE): a disabled
 *   PDMA TX channel discards all ingress data, and a one-to-zero
 *   transition of ENABLE fully resets the channel; Table 10-186 (the TX
 *   static TR, X 26:24, Y 11:0), the TX RT_ENABLE at 0x408;
 * - 10.2.9.2.3: the PSILSS tracks the links that went down (DOWN), and
 *   the hardware does not clean up the traffic: software idles it before
 *   an endpoint reset and cleans up connections after a link went down;
 * - register workbook J784S4_Registers_Public_20250808 sheet 195
 *   NAVSS0_PSILCFG_0 (PROXY_CMDA BUSY 31, DIR 30 (1 read), TOUT 29,
 *   THREAD_ID 15:0; CMDB; WDATA; RDATA), sheet 154 MAIN_USART_PSILSS0
 *   (LINK 0x20, DOWN 0x40 W1C);
 * - Table 10-141: PDMA_USART_G0 thread 0x4700 (its TX destination thread
 *   0xC700).
 *
 * Path: the main UDMAP's split-TR tchan TCH (PSI-L source thread 0x1000 +
 * TCH, configured by TISCI RM_RING_CFG / RM_UDMAP_TX_CH_CFG as TI's Linux
 * does) sends to PDMA_USART_G0's TX destination thread 0xC700, which
 * writes X-Y elements to MAIN_UART0's THR on each rising edge of its
 * request input ("dma-req-tx", driven by the test); the UART loops the
 * bytes back to its RX FIFO, where the test counts them. The pairing and
 * enables are written through the CFG_PROXY only (no RM_PSIL_PAIR).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

/* TISCI over the secure proxy, host 12 (as ti-k3-pdma-test.c) */
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60
#define AOP                 (1U << 1)
#define ACK                 (1U << 1)
#define RM_RING_CFG         0x1110
#define TX_CH_CFG           0x1205
#define RINGACC_DEV         315
#define DEV_UDMAP           319

#define PDMA_PATH           "/machine/soc/pdma-usart-g0"
#define PSILSS_PATH         "/machine/soc/usart-psilss"
#define PSILSS              0x03400000ULL       /* MAIN_USART_PSILSS0 */
#define PSILSS_DOWN         0x40
#define PSILSS_EPS          5

#define SRC_RX_THREAD       0x4700              /* Table 10-141 */
#define DST_THREAD          0xc700
#define TCH                 0
#define TCH_THREAD          (0x1000 + TCH)
#define TCHANRT             (0x35000000ULL + TCH * 0x1000)
#define RT_CTL              0x000
#define RT_CTL_EN           (1U << 31)
#define RT_CTL_TDOWN        (1U << 30)

/* PSI-L thread configuration registers (Tables 10-158, 10-185) */
#define PSIL_PEER           0x000
#define PSIL_ENABLE         0x002
#define PSIL_STATIC_TR      0x400
#define PSIL_RT_ENABLE      0x408
#define PSIL_EN             (1U << 31)
#define STATIC_XY(x, y)     (((uint32_t)(x) << 24) | (y))

/* NAVSS0_PSILCFG_0 (sheet 195) */
#define PSILCFG             0x31f78000ULL
#define CMDA                0x100
#define CMDB                0x104
#define WDATA               0x108
#define RDATA               0x140
#define CMDA_BUSY           (1U << 31)
#define CMDA_DIR_RD         (1U << 30)
#define CMDA_TOUT           (1U << 29)

#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_OCC            0x18
#define TXCQ                880

#define DMA_MEM             0x90000000ULL
#define DESC                DMA_MEM
#define SRC                 (DMA_MEM + 0x2000)

/* MAIN_UART0 (TRM 12.1.6, 32-bit register stride) */
#define UART                0x02800000ULL
enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, DLH = 0x04, FCR = 0x08, EFR = 0x08,
    LCR = 0x0c, MCR = 0x10, LSR = 0x14, MDR1 = 0x20,
};
#define LSR_DR              0x01
#define CHARS_32_NS         (3 * 1000 * 1000)

#define Y                   16                  /* elements per request */
#define TR_LEN              32                  /* two requests */

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool xfer(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    return ldl_le_p(&resp.b[4]) & ACK;
}

static bool ring_cfg(QTestState *qts, uint16_t ring, uint64_t base)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], 16);
    m.b[28] = 1;                        /* MESSAGE mode */
    m.b[29] = 1;                        /* 8-byte elements */
    return xfer(qts, &m);
}

/* RM_UDMAP_TX_CH_CFG, type 10 (3RDP_PBRR): a split TR tchan */
static bool tx_tr_ch_cfg(QTestState *qts, uint16_t index, uint16_t cq)
{
    Msg m = msg(TX_CH_CFG);

    stl_le_p(&m.b[8], 0x4e1f);
    stw_le_p(&m.b[12], DEV_UDMAP);
    stw_le_p(&m.b[14], index);
    m.b[20] = 10;                       /* tx_chan_type */
    stw_le_p(&m.b[22], 4);              /* tx_fetch_size */
    stw_le_p(&m.b[25], cq);             /* txcq_qnum */
    m.b[33] = 3;
    return xfer(qts, &m);
}

/* one configuration message through the CFG_PROXY (sheet 195) */
static uint32_t cfg(QTestState *qts, uint16_t thread, uint16_t addr,
                    bool wr, uint32_t val)
{
    uint32_t a;

    qtest_writel(qts, PSILCFG + CMDB, (0xfU << 28) | addr);
    qtest_writel(qts, PSILCFG + WDATA, val);
    qtest_writel(qts, PSILCFG + CMDA,
                 CMDA_BUSY | (wr ? 0 : CMDA_DIR_RD) | thread);
    a = qtest_readl(qts, PSILCFG + CMDA);
    g_assert_false(a & CMDA_BUSY);
    g_assert_false(a & CMDA_TOUT);
    return wr ? 0 : qtest_readl(qts, PSILCFG + RDATA);
}

static void cfg_wr(QTestState *qts, uint16_t thread, uint16_t addr,
                   uint32_t val)
{
    cfg(qts, thread, addr, true, val);
}

static uint32_t cfg_rd(QTestState *qts, uint16_t thread, uint16_t addr)
{
    return cfg(qts, thread, addr, false, 0);
}

/* 115200 8N1, 16x mode, FIFOs on and cleared, internal loopback */
static void uart_up(QTestState *qts)
{
    qtest_writel(qts, UART + LCR, 0x80);
    qtest_writel(qts, UART + DLL, 26);
    qtest_writel(qts, UART + DLH, 0);
    qtest_writel(qts, UART + LCR, 0xbf);
    qtest_writel(qts, UART + EFR, 0x10);
    qtest_writel(qts, UART + LCR, 0x03);
    qtest_writel(qts, UART + FCR, 0x07);
    qtest_writel(qts, UART + MCR, 0x10);
    qtest_writel(qts, UART + MDR1, 0);
}

/* what has looped back so far into @b (at most @max bytes) */
static int uart_drain(QTestState *qts, uint8_t *b, int max)
{
    int n = 0;

    qtest_clock_step(qts, CHARS_32_NS);
    while (n < max && (qtest_readl(qts, UART + LSR) & LSR_DR)) {
        b[n++] = qtest_readl(qts, UART + RHR) & 0xff;
    }
    return n;
}

/* @k write requests of PDMA_USART_G0; the bytes that came out */
static int requests(QTestState *qts, int k, uint8_t *b, int max)
{
    int n = 0;

    for (int i = 0; i < k; i++) {
        qtest_set_irq_in(qts, PDMA_PATH, "dma-req-tx", 0, 1);
        qtest_set_irq_in(qts, PDMA_PATH, "dma-req-tx", 0, 0);
        qtest_clock_step(qts, 1000);
        n += uart_drain(qts, b + n, max - n);
    }
    return n;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    uart_up(qts);
    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    return qts;
}

/* PDMA_USART_G0's TX thread enabled, static TR X 0 (1 byte), Y elements */
static void pdma_tx_on(QTestState *qts)
{
    cfg_wr(qts, DST_THREAD, PSIL_ENABLE, PSIL_EN);
    cfg_wr(qts, DST_THREAD, PSIL_STATIC_TR, STATIC_XY(0, Y));
    cfg_wr(qts, DST_THREAD, PSIL_RT_ENABLE, PSIL_EN);
}

/* the tchan's source thread enabled and paired with @peer */
static void tchan_pair(QTestState *qts, uint16_t peer)
{
    cfg_wr(qts, TCH_THREAD, PSIL_ENABLE, PSIL_EN);
    cfg_wr(qts, TCH_THREAD, PSIL_PEER, peer);
    g_assert_cmphex(cfg_rd(qts, TCH_THREAD, PSIL_PEER) & 0xffff, ==, peer);
}

/*
 * A TR descriptor (TRM Table 10-42: type 3, 64-byte TR records) with
 * @ntr type 1 TRs of @len bytes each at @buf + i * @len, returning to
 * TXCQ, pushed to the tchan's ring at @d.
 */
static void send_tr(QTestState *qts, uint64_t d, uint32_t ntr, uint64_t buf,
                    uint16_t len)
{
    uint8_t z[64 * 4] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, (3U << 30) | (ntr - 1));
    qtest_writel(qts, d + 4, (2U << 24) | 0x3fff);
    qtest_writel(qts, d + 8, TXCQ);
    for (uint32_t i = 0; i < ntr; i++) {
        uint64_t t = d + 64 * (1 + i);

        qtest_writel(qts, t, 1);        /* type 1 */
        qtest_writew(qts, t + 4, len);
        qtest_writew(qts, t + 6, 1);
        qtest_writeq(qts, t + 8, buf + (uint64_t)i * len);
        qtest_writel(qts, t + 16, len);
    }
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, d);
    qtest_clock_step(qts, 100000);
}

static void pattern(QTestState *qts, uint64_t a, uint8_t *b, int n,
                    uint8_t seed)
{
    for (int i = 0; i < n; i++) {
        b[i] = (uint8_t)(seed + 13 * i);
    }
    qtest_memwrite(qts, a, b, n);
}

/*
 * 10.2.8.2.2.2: transfers between threads of the same type do not occur.
 * The tchan's source thread paired with PDMA_USART_G0's source thread
 * 0x4700 (both enabled): nothing reaches the PDMA's TX channel, so its
 * requests write nothing. Paired with the destination thread 0xC700 the
 * same channel moves data (the control).
 */
static void test_source_to_source(void)
{
    QTestState *qts = start();
    uint8_t out[TR_LEN], got[2 * TR_LEN];

    pdma_tx_on(qts);
    cfg_wr(qts, SRC_RX_THREAD, PSIL_ENABLE, PSIL_EN);
    tchan_pair(qts, SRC_RX_THREAD);
    pattern(qts, SRC, out, TR_LEN, 0x11);
    send_tr(qts, DESC, 1, SRC, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, 0);

    tchan_pair(qts, DST_THREAD);
    pattern(qts, SRC + 0x100, out, TR_LEN, 0x52);
    send_tr(qts, DESC + 0x400, 1, SRC + 0x100, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, 2 * Y);
    qtest_quit(qts);
}

/*
 * 10.2.8.2.2.4, 10.2.3.2.2.8, Tables 10-187/188: data flows only while
 * both threads are enabled. Destination disabled: the PDMA TX channel
 * discards what is sent, and coming back (its 1-to-0 transition reset
 * the channel: static TR and RT enable written again) it writes only
 * what is sent after. Source disabled: the source does not transfer.
 */
static void test_enable(void)
{
    QTestState *qts = start();
    uint8_t out[TR_LEN], got[2 * TR_LEN];

    pdma_tx_on(qts);
    tchan_pair(qts, DST_THREAD);

    /* both enabled: the data comes out */
    pattern(qts, SRC, out, TR_LEN, 0x01);
    send_tr(qts, DESC, 1, SRC, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, TR_LEN);
    g_assert_cmpmem(got, TR_LEN, out, TR_LEN);

    /* destination disabled: discarded */
    cfg_wr(qts, DST_THREAD, PSIL_ENABLE, 0);
    g_assert_cmphex(cfg_rd(qts, DST_THREAD, PSIL_ENABLE), ==, 0);
    pattern(qts, SRC + 0x100, out, TR_LEN, 0x40);
    send_tr(qts, DESC + 0x400, 1, SRC + 0x100, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, 0);

    /* enabled again: only what is sent now comes out */
    pdma_tx_on(qts);
    pattern(qts, SRC + 0x200, out, TR_LEN, 0x80);
    send_tr(qts, DESC + 0x800, 1, SRC + 0x200, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, TR_LEN);
    g_assert_cmpmem(got, TR_LEN, out, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, 0);

    /* source disabled: nothing is transferred */
    cfg_wr(qts, TCH_THREAD, PSIL_ENABLE, 0);
    g_assert_cmphex(cfg_rd(qts, TCH_THREAD, PSIL_ENABLE), ==, 0);
    pattern(qts, SRC + 0x300, out, TR_LEN, 0xc0);
    send_tr(qts, DESC + 0xc00, 1, SRC + 0x300, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, 0);

    /* enabled again: data flows */
    cfg_wr(qts, TCH_THREAD, PSIL_ENABLE, PSIL_EN);
    pattern(qts, SRC + 0x400, out, TR_LEN, 0xe0);
    send_tr(qts, DESC + 0x1000, 1, SRC + 0x400, TR_LEN);
    g_assert_cmpint(requests(qts, 2, got, sizeof(got)), ==, TR_LEN);
    qtest_quit(qts);
}

/*
 * 10.2.9.2.3: links going down are tracked (DOWN), but the hardware does
 * not clean up the traffic. A descriptor of two 96-byte TRs is in flight
 * on the paired threads: the first in the PDMA TX channel's 128-byte
 * FIFO (10.3.1.1.1), the second waiting for room, nothing written out
 * yet. Every link of MAIN_USART_PSILSS0 goes up and down: DOWN shows them
 * all, and the pairing, both thread enables, the tchan's enable and the
 * in-flight descriptor (not on its completion queue) stay; on the PDMA's
 * requests all 192 bytes still come out in order, and the descriptor
 * then completes.
 */
#define BIG_TR              96

static void test_link_down_no_cleanup(void)
{
    QTestState *qts = start();
    uint8_t out[2 * BIG_TR], got[2 * BIG_TR + 32];

    pdma_tx_on(qts);
    tchan_pair(qts, DST_THREAD);
    pattern(qts, SRC, out, 2 * BIG_TR, 0x23);
    send_tr(qts, DESC, 2, SRC, BIG_TR);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 0);

    for (int ep = 0; ep < PSILSS_EPS; ep++) {
        qtest_set_irq_in(qts, PSILSS_PATH, "link", ep, 1);
    }
    g_assert_cmphex(qtest_readl(qts, PSILSS + PSILSS_DOWN), ==, 0);
    for (int ep = 0; ep < PSILSS_EPS; ep++) {
        qtest_set_irq_in(qts, PSILSS_PATH, "link", ep, 0);
    }
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, PSILSS + PSILSS_DOWN), ==,
                    (1u << PSILSS_EPS) - 1);

    /* nothing cleaned up */
    g_assert_cmphex(cfg_rd(qts, TCH_THREAD, PSIL_PEER) & 0xffff, ==,
                    DST_THREAD);
    g_assert_cmphex(cfg_rd(qts, TCH_THREAD, PSIL_ENABLE), ==, PSIL_EN);
    g_assert_cmphex(cfg_rd(qts, DST_THREAD, PSIL_ENABLE), ==, PSIL_EN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_CTL) &
                    (RT_CTL_EN | RT_CTL_TDOWN), ==, RT_CTL_EN);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 0);

    /* the traffic goes on */
    g_assert_cmpint(requests(qts, 2 * BIG_TR / Y + 1, got, sizeof(got)), ==,
                    2 * BIG_TR);
    g_assert_cmpmem(got, 2 * BIG_TR, out, 2 * BIG_TR);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-psil-doc-behav/psil/source-to-source",
                   test_source_to_source);
    qtest_add_func("/j784s4-psil-doc-behav/psil/enable", test_enable);
    qtest_add_func("/j784s4-psil-doc-behav/psilss/link-down-no-cleanup",
                   test_link_down_no_cleanup);
    return g_test_run();
}
