/*
 * QTest: the J784S4 PDMA X-Y data path (hw/dma/ti-k3-pdma.c), driven
 * from the PDMA end
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * PDMA_USART_G0 channel 0 (source thread 0x4700, destination thread
 * 0xc700; TRM SPRUJ52E 10.3.2, Linux k3-psil-j784s4.c) reads and writes
 * MAIN_UART0's data FIFO (0x02800000). The UART runs in internal
 * loopback (MCR[4]) and NOT in DMA mode, so it drives no DMA request of
 * its own; the test drives the PDMA's request inputs ("dma-req" n for a
 * source thread, "dma-req-tx" n for a destination thread) itself with
 * qtest_set_irq_in. The SoC makes every X-Y channel edge-triggered (TRM
 * 10.3.1.2.3.2): one rising edge, one X-Y transfer of Y elements of X
 * bytes (10.3.1.2.3.1.1, 10.3.1.2.4.4.1).
 *
 * The channels are set up as TI's Linux does it (k3-udma.c udma_start()):
 * TISCI RM_UDMAP_*_CH_CFG and RM_PSIL_PAIR, the static TR to PEER0
 * (STATIC_TR_XY, X 26:24, Y 11:0), EN to the channel's RT_CTL and ENABLE
 * to PEER_RT_EN (PEER8). PEERn is the paired thread's word 0x400 + n
 * (DEBUG_2 = PEER3: EVENTCNT 19:16).
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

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
#define RX_CH_CFG           0x1215
#define FLOW_CFG            0x1230
#define PSIL_PAIR           0x1280
#define PSIL_UNPAIR         0x1281
/* MAIN NAVSS by default; the MCU NAVSS tests switch them (mcu_navss()) */
static uint32_t navss_dev = 280, ringacc_dev = 315, udmap_dev = 319;
#define NAVSS_DEV           navss_dev
#define RINGACC_DEV         ringacc_dev
#define DEV_UDMAP           udmap_dev

#define PDMA_PATH           "/machine/soc/pdma-usart-g0"
#define SRC_THREAD          0x4700
#define DST_THREAD          0xc700

#define TCH                 0
#define RCH                 5
#define TCHANRT             (0x35000000ULL + TCH * 0x1000)
#define RCHANRT             (0x34000000ULL + RCH * 0x1000)
#define RT_CTL              0x000
#define RT_CTL_EN           (1U << 31)
#define RT_PEER0            0x200
#define RT_PEER3            0x20c
#define RT_PEER4            0x210
#define RT_PEER_RT_EN       0x220
#define RT_BCNT             0x408
#define PEER_EN             (1U << 31)
#define PEER_TDOWN          (1U << 30)
#define PEER_PAUSE          (1U << 29)
#define PEER_FLUSH          (1U << 28)
#define RT_CTL_TDOWN        (1U << 30)
#define STATIC_XY(x, y)     (((uint32_t)(x) << 24) | (y))
#define EVENTCNT(d2)        (((d2) >> 16) & 0xf)

#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_OCC            0x18
#define FDQ                 878
#define RXQ                 879
#define TXCQ                880

#define DMA_MEM             0x90000000ULL
#define DESC                DMA_MEM
#define BUF                 (DMA_MEM + 0x1000)
#define SRC                 (DMA_MEM + 0x2000)

/* MAIN_UART0 (TRM 12.1.6, 32-bit register stride) */
#define UART                0x02800000ULL
enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, DLH = 0x04, FCR = 0x08, EFR = 0x08,
    LCR = 0x0c, MCR = 0x10, LSR = 0x14, MDR1 = 0x20, RXFIFO_LVL = 0x64,
};
#define LSR_DR              0x01
/* a character at 115200 8N1 takes about 87 us; this lets 32 go */
#define CHARS_32_NS         (3 * 1000 * 1000)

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
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return ldl_le_p(&resp.b[4]) & ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    navss_dev = 280;
    ringacc_dev = 315;
    udmap_dev = 319;

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static bool psil(QTestState *qts, uint16_t type, uint32_t src, uint32_t dst)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return xfer(qts, &m);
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

/* RM_UDMAP_RX_CH_CFG, type 10 (3RDP_PBRR): a TR-mode rchan */
static bool rx_tr_ch_cfg(QTestState *qts, uint16_t index, uint16_t cq)
{
    Msg m = msg(RX_CH_CFG);

    stl_le_p(&m.b[8], 0x5e1f);
    stw_le_p(&m.b[12], DEV_UDMAP);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[16], 4);              /* rx_fetch_size */
    stw_le_p(&m.b[18], cq);
    m.b[30] = 10;
    m.b[33] = 3;
    return xfer(qts, &m);
}

static bool rx_flow_cfg(QTestState *qts, uint16_t flow, uint16_t dest,
                        uint16_t fdq)
{
    Msg m = msg(FLOW_CFG);

    stl_le_p(&m.b[8], (1U << 5) | (0xfU << 14));
    stw_le_p(&m.b[12], DEV_UDMAP);
    stw_le_p(&m.b[14], flow);
    stw_le_p(&m.b[22], dest);
    for (int i = 0; i < 4; i++) {
        stw_le_p(&m.b[32 + 2 * i], fdq);
    }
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

/*
 * A TR descriptor (TRM Table 10-42: type 3, 64-byte TR records) with
 * @ntr type 1 TRs of @len bytes each, at @buf + i * @len, EVENT_SIZE
 * completion, returning to @ring.
 */
static void trpd_write(QTestState *qts, uint64_t d, uint32_t ntr,
                       uint64_t buf, uint16_t len, uint16_t ring)
{
    uint8_t z[64 * 4] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, (3U << 30) | (ntr - 1));
    qtest_writel(qts, d + 4, (2U << 24) | 0x3fff);
    qtest_writel(qts, d + 8, ring);
    for (uint32_t i = 0; i < ntr; i++) {
        uint64_t t = d + 64 * (1 + i);

        qtest_writel(qts, t, 1);        /* type 1 */
        qtest_writew(qts, t + 4, len);
        qtest_writew(qts, t + 6, 1);
        qtest_writeq(qts, t + 8, buf + (uint64_t)i * len);
        qtest_writel(qts, t + 16, len);
    }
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

/* @n bytes into THR; they loop back into the RX FIFO */
static void uart_loop_in(QTestState *qts, const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_writel(qts, UART + THR, b[i]);
    }
    qtest_clock_step(qts, CHARS_32_NS * ((n + 31) / 32));
}

static unsigned rx_level(QTestState *qts)
{
    return qtest_readl(qts, UART + RXFIFO_LVL) & 0xff;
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

/* one rising edge on a request input, the line left low */
static void pulse(QTestState *qts, const char *line)
{
    qtest_set_irq_in(qts, PDMA_PATH, line, 0, 1);
    qtest_set_irq_in(qts, PDMA_PATH, line, 0, 0);
    qtest_clock_step(qts, 1000);
}

static void pattern(uint8_t *b, int n, uint8_t seed)
{
    for (int i = 0; i < n; i++) {
        b[i] = (uint8_t)(seed + 13 * i);
    }
}

/* RM_PSIL_PAIR of the X-Y threads with a data path: ACK (it was NAK) */
static void test_psil_pair(void)
{
    QTestState *qts = start();

    /* UART0 RX/TX, McSPI0 channel 0 RX/TX, MCU_UART0 RX */
    g_assert_true(psil(qts, PSIL_PAIR, 0x4700, 0x9000 + RCH));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, 0xc700));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9006));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1004, 0xc600));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7300, 0x9007));
    /* the same thread to another peer: NAK */
    g_assert_false(psil(qts, PSIL_PAIR, 0x4700, 0x9008));
    /* the debug PDMA has no data path (cfg-only): NAK */
    g_assert_false(psil(qts, PSIL_PAIR, 0x4300, 0x9008));
    /* McASP0's X-Y threads pair: ACK, then unpair */
    g_assert_true(psil(qts, PSIL_PAIR, 0x4400, 0x9009));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x4400, 0x9009));
    /* PDMA_MCAN's MCAN mode channels move data: ACK */
    g_assert_true(psil(qts, PSIL_PAIR, 0x470a, 0x9008));
    /* UNPAIR ACKs once */
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x4700, 0x9000 + RCH));
    g_assert_false(psil(qts, PSIL_UNPAIR, 0x4700, 0x9000 + RCH));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x1000 + TCH, 0xc700));
    qtest_quit(qts);
}

/* rchan RCH in TR mode paired with thread 0x4700, static TR @x, @y */
static void rx_setup(QTestState *qts, uint32_t x, uint32_t y, uint32_t peer)
{
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, SRC_THREAD, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(x, y));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, peer);
}

/*
 * RX X-Y (TRM 10.3.1.2.3.1.1, 10.3.1.2.5.3.1): each request edge makes Y
 * reads of X bytes from the UART's RHR towards the rchan. Back-pressure:
 * with no TR descriptor in the free queue the bursts stay in the source
 * channel's 128-byte FIFO (TRM 10.3.1.1.1), a second request is read in
 * beside the first; both go once the descriptor comes.
 */
static void test_rx_xy(void)
{
    QTestState *qts = start();
    uint8_t in[12], got[16];

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);       /* X 0: 1 byte, Y 4 */
    qtest_memset(qts, BUF, 0, 16);
    pattern(in, sizeof(in), 0x31);
    uart_loop_in(qts, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts), ==, 12);

    /* no request yet: nothing read */
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 12);

    /* no descriptor: both bursts taken into the channel's FIFO */
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 8);
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 8);

    /* a TR of 8 bytes: the two held bursts */
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 8);
    qtest_memread(qts, BUF, got, 16);
    g_assert_cmpmem(got, 8, in, 8);
    g_assert_cmphex(got[8], ==, 0);
    /* the TR done, the descriptor back in its ring */
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);

    /* the last 4 bytes into a second TR */
    trpd_write(qts, DESC + 0x400, 1, BUF + 8, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 0);
    qtest_memread(qts, BUF, got, 16);
    g_assert_cmpmem(got, 12, in, 12);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 12);
    qtest_quit(qts);
}

/*
 * Edge requests (TRM 10.3.1.2.3.2): a level held high is one request; a
 * paused channel counts edges (DEBUG_2 EVENTCNT) without acting, up to
 * the 2-bit counter's 3 (HW-VERIFY in the model); unpaused, exactly that
 * many bursts run; a disabled channel counts none. Run on PDMA_SPI_G0
 * channel 0 (thread 0x4600, McSPI0 channel 0's RX register 0x0210013c):
 * its request input is wired to McSPI0's "dma-rx" 0, which stays low
 * while CH0CONF.DMAR is clear, so only the test drives it (a UART's update
 * drives its own line low, which would make every high a new edge; the
 * McSPI drives its line only when it changes). X 3: 4-byte elements, Y 2;
 * what McSPI0 returns does not matter, the bytes are counted.
 */
#define SPI_PDMA_PATH       "/machine/soc/pdma-spi-g0"

static void spi_req(QTestState *qts, int level)
{
    qtest_set_irq_in(qts, SPI_PDMA_PATH, "dma-req", 0, level);
    qtest_clock_step(qts, 100000);
}

static uint32_t rx_bcnt(QTestState *qts)
{
    return qtest_readl(qts, RCHANRT + RT_BCNT);
}

static void test_rx_edge(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(3, 2));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);

    /* disabled (PEER_RT_EN 0): an edge is not counted */
    spi_req(qts, 1);
    spi_req(qts, 0);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 0);

    /* high and held: one burst of 8; high again (no edge): none */
    spi_req(qts, 1);
    g_assert_cmpuint(rx_bcnt(qts), ==, 8);
    spi_req(qts, 1);
    g_assert_cmpuint(rx_bcnt(qts), ==, 8);
    spi_req(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 8);

    /* paused: five edges count three, nothing moves */
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    for (int i = 0; i < 5; i++) {
        spi_req(qts, 1);
        spi_req(qts, 0);
    }
    g_assert_cmpuint(rx_bcnt(qts), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 3);
    /* unpaused: three bursts */
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 32);
    qtest_quit(qts);
}

/*
 * Emulation suspend (TRM 10.3.1.2.2.3): with the PDMA's EMUSUSP input
 * high, a channel with RT_ENABLE.FREE 0 stops at its next X-Y boundary:
 * its request edges are counted as under PAUSE and served on the resume;
 * with FREE 1 it runs on regardless.
 */
#define PEER_FREE           (1U << 0)

static void spi_suspend(QTestState *qts, int level)
{
    qtest_set_irq_in(qts, SPI_PDMA_PATH, "emususp", 0, level);
    qtest_clock_step(qts, 100000);
}

static void test_emususp(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(3, 2));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);

    /* running: one burst of 8 */
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 8);

    /* suspended, FREE 0: two edges counted, nothing moves */
    spi_suspend(qts, 1);
    spi_req(qts, 1);
    spi_req(qts, 0);
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER_RT_EN) & PEER_PAUSE,
                    ==, 0);

    /* resumed: the two counted bursts go */
    spi_suspend(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 24);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);

    /* FREE 1: the suspend is not honoured */
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_FREE);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER_RT_EN) & PEER_FREE,
                    ==, PEER_FREE);
    spi_suspend(qts, 1);
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);

    /* FREE cleared while suspended: the channel stops from there */
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 1);
    spi_suspend(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 40);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 40);
    qtest_quit(qts);
}

/*
 * Pulses (MCAN TX_DMA_OUT, TRM Tables 10-207..221 "Edge"; McSPI DMA
 * events "Pulse", Table 12-32): the request is latched at its rising
 * edge, so a pulse that is over before the PDMA's bottom half runs is
 * still one request, as is a drop and re-raise of a held line (McSPI's
 * request dropped at a TXn/RXn access and raised again, TRM 12.1.5.3.8)
 * with no clock step in between.
 */
static void test_rx_pulse(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(3, 2));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);

    /* two pulses, back to back, the line low before any step: two bursts */
    for (int i = 0; i < 2; i++) {
        qtest_set_irq_in(qts, SPI_PDMA_PATH, "dma-req", 0, 1);
        qtest_set_irq_in(qts, SPI_PDMA_PATH, "dma-req", 0, 0);
    }
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 16);

    /* held high: one burst; dropped and raised again at once: one more */
    spi_req(qts, 1);
    g_assert_cmpuint(rx_bcnt(qts), ==, 24);
    qtest_set_irq_in(qts, SPI_PDMA_PATH, "dma-req", 0, 0);
    qtest_set_irq_in(qts, SPI_PDMA_PATH, "dma-req", 0, 1);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);
    /* a repeated high level is no edge */
    spi_req(qts, 1);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);
    spi_req(qts, 0);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    qtest_quit(qts);
}

/* tchan TCH (split TR) paired with thread 0xc700, static TR X 0, @y */
static void tx_setup(QTestState *qts, uint32_t y)
{
    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, DST_THREAD));
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_XY(0, y));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
}

/*
 * TX X-Y (TRM 10.3.1.2.4.4.1): what the tchan sends waits in the PDMA's
 * channel FIFO (128 bytes, 10.3.1.1.1); each request edge writes Y
 * elements to the UART's THR. Back-pressure: a second TR of 96 bytes does
 * not fit beside the first (96 + 96 > 128) and the tchan holds it (BCNT
 * stays at 96) until the FIFO has drained to 32 bytes.
 */
static void test_tx_xy(void)
{
    QTestState *qts = start();
    uint8_t out[192], got[200];
    int n = 0;

    uart_up(qts);
    tx_setup(qts, 16);
    pattern(out, sizeof(out), 0x07);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 2, SRC, 96, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);

    /* no request: the FIFO holds the first TR, the second waits */
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 96);
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);

    /* three requests: 48 written, 48 held; 48 + 96 still does not fit */
    for (int i = 0; i < 3; i++) {
        pulse(qts, "dma-req-tx");
        n += uart_drain(qts, got + n, sizeof(got) - n);
    }
    g_assert_cmpint(n, ==, 48);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 96);
    /* the fourth: 32 held, the second TR goes in */
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 64);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 192);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);
    /* eight more: all 192 bytes out, in order, nothing more after */
    for (int i = 0; i < 8; i++) {
        pulse(qts, "dma-req-tx");
        n += uart_drain(qts, got + n, sizeof(got) - n);
    }
    g_assert_cmpint(n, ==, 192);
    g_assert_cmpmem(got, 192, out, 192);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 192);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 192);
    qtest_quit(qts);
}

/*
 * TX pause and teardown (Table 10-206, 10.3.1.2.4.6): PAUSE stops at a
 * request boundary (requests still counted); the tchan's teardown
 * completes once the held data is written: the PDMA's ENABLE clears and
 * its TDOWN stays.
 */
static void test_tx_pause_teardown(void)
{
    QTestState *qts = start();
    uint8_t out[32], got[40];
    int n = 0;

    uart_up(qts);
    tx_setup(qts, 8);
    pattern(out, sizeof(out), 0x99);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 1, SRC, 32, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);

    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    pulse(qts, "dma-req-tx");
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 24);

    /* teardown with 8 bytes held: waits for them */
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN | (1U << 30));
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER_RT_EN) & PEER_EN, ==,
                    PEER_EN);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 32);
    g_assert_cmpmem(got, 32, out, 32);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER_RT_EN) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    qtest_quit(qts);
}

/*
 * The AASRC words of a thread (TRM 10.3.1.3.1.9-11 source, 10.3.1.3.2
 * destination: 405h FIFO_CONFIG, 406h/407h ORDER_TABLE0/1), through the
 * paired channel's PEER5-7. No J784S4 PDMA has an AASRC channel
 * (10.3.1.1.1), so they are storage only: reset values, FIFO_CONFIG's
 * reserved 29:24 read 0, DMAREQRESET (30) self-clears (reads 0), the
 * order tables hold all 32 bits; a write moves no data.
 */
#define RT_PEER5            0x214
#define RT_PEER6            0x218
#define RT_PEER7            0x21c

static void aasrc_check(QTestState *qts, uint64_t rt, const char *what)
{
    g_test_message("%s", what);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER5), ==, 0);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER6), ==, 0x76543210);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER7), ==, 0xfedcba98);
    qtest_writel(qts, rt + RT_PEER5, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER5), ==, 0x80ffffff);
    qtest_writel(qts, rt + RT_PEER5, 0x4031a5a5);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER5), ==, 0x0031a5a5);
    qtest_writel(qts, rt + RT_PEER6, 0x01234567);
    qtest_writel(qts, rt + RT_PEER7, 0x89abcdef);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER6), ==, 0x01234567);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER7), ==, 0x89abcdef);
    qtest_writel(qts, rt + RT_PEER6, 0);
    g_assert_cmphex(qtest_readl(qts, rt + RT_PEER6), ==, 0);
}

static void test_aasrc_regs(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, SRC_THREAD, 0x9000 + RCH));
    aasrc_check(qts, RCHANRT, "source thread 0x4700 (RX AASRC words)");

    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0xb000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, DST_THREAD));
    aasrc_check(qts, TCHANRT, "destination thread 0xc700 (TX AASRC words)");

    /* storage only: nothing reached the channels */
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 0);
    qtest_quit(qts);
}

/*
 * TX teardown with a peripheral that does not request (TRM 10.3.1.2.4.6):
 * McASP0's destination thread 0xc400 (PDMA_MCASP_G0; McASP0 is not
 * started, so it raises no DMA request, as one TI Linux stopped before
 * its dmaengine terminate) holds what its tchan sends up to its FIFO, 128
 * bytes (10.3.1.1.1.6, "8x128-bit word deep data FIFO for each
 * destination channel"), and the tchan holds the rest. TI Linux
 * udma_stop() for MEM_TO_DEV: PEER_RT_EN = ENABLE | FLUSH, then RT_CTL =
 * EN | TDOWN. FLUSH discards the held data from that write on and frees
 * the tchan (the rest is sent and dropped, the descriptor completes); the
 * teardown then completes: the tchan's EN clears with TX_TEARDOWN set and
 * its teardown-complete message follows the descriptor in the completion
 * ring; the PDMA channel's ENABLE clears and its TDOWN stays (PEER8).
 */
static void test_tx_teardown_flush(void)
{
    QTestState *qts = start();
    uint8_t out[192];

    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, 0xc400));
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_XY(3, 1));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    pattern(out, sizeof(out), 0x31);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 2, SRC, 96, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);

    /* the FIFO holds the first TR, the second waits; nothing drains */
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 96);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 96);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 0);

    /* FLUSH: the tchan sends the rest, dropped; the descriptor is done */
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_FLUSH);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 192);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);

    /* the teardown completes */
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN | RT_CTL_TDOWN);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_CTL) &
                    (RT_CTL_EN | RT_CTL_TDOWN), ==, RT_CTL_TDOWN);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(TXCQ) + 0x1f8), ==, DESC);
    /* teardown-complete: channel 13:4, marker 3:0 = 1 (graceful) */
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(TXCQ) + 0x1f8), ==,
                    (TCH << 4) | 1);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER_RT_EN) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    qtest_quit(qts);
}

/*
 * MCAN mode (TRM 10.3.1.2.3.1.2, 10.3.1.2.4.4.2, 10.3.1.2.5.3.2) on
 * PDMA_MCAN: main_mcan0 sends, main_mcan1 receives (one CAN bus, the two
 * nodes ack each other). Tx channel 0x8000 (thread 0xc70a) writes MCAN0's
 * Tx Buffer 0 at its "Data FIFO Address" 0x02708000 (Table 10-214), Rx
 * channel 3 (thread 0x470d, MCAN1's FE_0) reads MCAN1's Rx Buffers 0/1 at
 * 0x02718900 / + 72 (Table 10-215). The MCANs use TI's layout: Tx
 * Buffers from message RAM 0, Rx Buffers from 900h, 64-byte data fields
 * (72-byte elements).
 */
#define MCAN_SS(n)          (0x02700000ULL + (n) * 0x10000)
#define MCAN_CORE(n)        (MCAN_SS(n) + 0x1000)
#define MCAN_MRAM(n)        (MCAN_SS(n) + 0x8000)
#define M_CCCR              0x18
#define M_SIDFC             0x84
#define M_NDAT1             0x98
#define M_RXF0C             0xa0
#define M_RXF0S             0xa4
#define M_RXBC              0xac
#define M_RXESC             0xbc
#define M_TXBC              0xc0
#define M_TXESC             0xc8
#define M_TXBRP             0xcc
#define M_TXBAR             0xd0
#define M_TXBTO             0xd8
#define M_RXB               0x900
#define M_SIDF              0x1000
#define M_RXF0              0x1400
#define M_ELEM              72
#define M_STD(id)           ((uint32_t)(id) << 18)
#define M_DLC(n)            ((uint32_t)(n) << 16)
/* standard filter element (TRM Table 12-374), SFEC 7: Rx Buffer @buf */
#define M_SF_RXB(id, code, buf) \
    (7U << 27 | (uint32_t)(id) << 16 | (uint32_t)(code) << 6 | (buf))

#define MCAN_TX_THREAD      0xc70a
#define MCAN_RX_THREAD      0x470d
#define RT_PEER1            0x204
#define RT_PEER2            0x208

/*
 * STATIC_TR_Z EOL (TRM Table 10-168: "the PDMA will instead trigger an
 * EOL at the completion of Z") into a TR-mode rchan (10.1.3.20.2.4): Z 1,
 * each burst of Y 4 one-byte elements ends with an EOL. The TR's CSF EOL
 * field 1 (Table 10-65, flags bits 30:28) makes a line of ICNT0 8 bytes:
 * each EOL after 4 bytes is a short line (Table 10-90, 25h), the rest of
 * the line stays unwritten and the next burst starts the next line. Two
 * bursts fill the TR (ICNT1 2); the third waits for a descriptor.
 */
#define STATIC_Z_EOL        (1U << 31)

static void test_rx_eol(void)
{
    QTestState *qts = start();
    uint8_t in[12], got[16], ee[4];

    uart_up(qts);
    rx_setup(qts, 0, 4, 0);             /* X 0: 1 byte, Y 4 */
    qtest_writel(qts, RCHANRT + RT_PEER1, STATIC_Z_EOL | 1);
    qtest_memset(qts, BUF, 0xee, 16);
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writel(qts, DESC + 64, 1 | (1U << 28));   /* type 1, EOL 1 */
    qtest_writew(qts, DESC + 64 + 6, 2);            /* ICNT1 2 */
    qtest_writel(qts, DESC + 64 + 16, 8);           /* DIM1 8 */
    qtest_writel(qts, DESC + 128, 0xffffffff);      /* its response */
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    pattern(in, sizeof(in), 0x51);
    uart_loop_in(qts, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts), ==, 12);

    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 0);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    qtest_memread(qts, BUF, got, 16);
    memset(ee, 0xee, sizeof(ee));
    g_assert_cmpmem(got, 4, in, 4);
    g_assert_cmpmem(got + 4, 4, ee, 4);
    g_assert_cmpmem(got + 8, 4, in + 4, 4);
    g_assert_cmpmem(got + 12, 4, ee, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    /* the TR done by the second EOL: short line, the descriptor back */
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0x25);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);
    qtest_quit(qts);
}

/*
 * The same STATIC_TR_Z EOL into a packet-mode rchan (TISCI RX_CH_CFG chan
 * type 2, host descriptors): TRM Table 10-92 "EOL Asserted Prematurely"
 * on a packet channel is an error: error flag set (RCHANRT_CTL RX_ERROR,
 * bit 0), the channel paused when RX_PAUSE_ON_ERR is set, no data
 * transfer, the data flushed, no event. First Z 1 without EOL: one 4-byte
 * packet arrives (the path works); then Z 1 with EOL: the burst is read
 * from the UART, no descriptor is used, nothing is written.
 */
#define RT_CTL_PAUSE        (1U << 29)
#define RT_CTL_ERROR        (1U << 0)

static bool rx_pkt_ch_cfg(QTestState *qts, uint16_t index, uint16_t cq,
                          bool pause_on_err)
{
    Msg m = msg(RX_CH_CFG);

    stl_le_p(&m.b[8], 0x5e1f);
    stw_le_p(&m.b[12], DEV_UDMAP);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[16], 16);             /* rx_fetch_size */
    stw_le_p(&m.b[18], cq);
    m.b[28] = pause_on_err;             /* rx_pause_on_err */
    m.b[30] = 2;                        /* rx_chan_type: packet, PBRR */
    m.b[33] = 3;
    return xfer(qts, &m);
}

/* a host packet descriptor (TRM Table 10-3) with one buffer, all zero */
static void hpd_write(QTestState *qts, uint64_t d, uint64_t buf,
                      uint32_t buflen)
{
    uint8_t z[64] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, 1U << 30);
    qtest_writel(qts, d + 4, 0x3fff);
    qtest_writel(qts, d + 8, RXQ);
    qtest_writel(qts, d + 24, (uint32_t)buf);
    qtest_writel(qts, d + 32, buflen);
    qtest_writel(qts, d + 36, buflen);
    qtest_writel(qts, d + 40, (uint32_t)buf);
}

static void rx_eol_packet(bool pause_on_err)
{
    QTestState *qts = start();
    uint8_t in[12], got[8], ee[8];
    uint32_t ctl, rxq_occ;

    uart_up(qts);
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_pkt_ch_cfg(qts, RCH, RXQ, pause_on_err));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, SRC_THREAD, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(0, 4));
    qtest_writel(qts, RCHANRT + RT_PEER1, 1);       /* Z 1, no EOL */
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_memset(qts, BUF, 0xee, 0x200);
    memset(ee, 0xee, sizeof(ee));
    hpd_write(qts, DESC, BUF, 8);
    hpd_write(qts, DESC + 0x100, BUF + 0x100, 8);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x100);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    pattern(in, sizeof(in), 0x71);
    uart_loop_in(qts, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts), ==, 12);

    /* Z 1 without EOL: a packet of the 4 bytes, no error */
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);
    g_assert_cmpuint(qtest_readl(qts, DESC) & 0x3fffff, ==, 4);
    qtest_memread(qts, BUF, got, 4);
    g_assert_cmpmem(got, 4, in, 4);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_CTL) & RT_CTL_ERROR, ==, 0);
    rxq_occ = qtest_readl(qts, RING_RT(RXQ) + RING_OCC);

    /* Z 1 with EOL: an error, no data placed, no descriptor taken */
    qtest_writel(qts, RCHANRT + RT_PEER1, STATIC_Z_EOL | 1);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    ctl = qtest_readl(qts, RCHANRT + RT_CTL);
    g_test_message("RCHANRT_CTL after the EOL: %08x", ctl);
    g_assert_cmphex(ctl & RT_CTL_ERROR, ==, RT_CTL_ERROR);
    g_assert_cmphex(ctl & RT_CTL_EN, ==, RT_CTL_EN);
    g_assert_cmphex(ctl & RT_CTL_PAUSE, ==, pause_on_err ? RT_CTL_PAUSE : 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, rxq_occ);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(FDQ) + RING_OCC), ==, 1);
    qtest_memread(qts, BUF + 0x100, got, 8);
    g_assert_cmpmem(got, 8, ee, 8);
    g_assert_cmpuint(qtest_readl(qts, DESC + 0x100) & 0x3fffff, ==, 0);
    qtest_quit(qts);
}

static void test_rx_eol_packet(void)
{
    rx_eol_packet(false);
}

static void test_rx_eol_packet_pause(void)
{
    rx_eol_packet(true);
}

static QTestState *start_mcan(void)
{
    QTestState *qts = qtest_init("-object can-bus,id=canbus "
                                 "-machine j784s4-evm,offscope-alarm=off,"
                                 "mcan-main0-bus=canbus,"
                                 "mcan-main1-bus=canbus "
                                 "-global m_can.timing=instant");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

/* MCAN @n configured with @lss standard filters @sf, then running */
static void mcan_up(QTestState *qts, int n, const uint32_t *sf, int lss)
{
    qtest_writel(qts, MCAN_CORE(n) + M_CCCR, 1);
    qtest_writel(qts, MCAN_CORE(n) + M_CCCR, 3);
    qtest_writel(qts, MCAN_CORE(n) + M_SIDFC, M_SIDF | lss << 16);
    qtest_writel(qts, MCAN_CORE(n) + M_RXF0C, M_RXF0 | 16 << 16);
    qtest_writel(qts, MCAN_CORE(n) + M_RXBC, M_RXB);
    qtest_writel(qts, MCAN_CORE(n) + M_RXESC, 0x777);
    qtest_writel(qts, MCAN_CORE(n) + M_TXBC, 0 | 3 << 16);
    qtest_writel(qts, MCAN_CORE(n) + M_TXESC, 7);
    for (int i = 0; i < lss; i++) {
        qtest_writel(qts, MCAN_MRAM(n) + M_SIDF + 4 * i, sf[i]);
    }
    qtest_writel(qts, MCAN_CORE(n) + M_CCCR, 0);
}

/* tchan TCH paired with the MCAN Tx thread, static TR Y = @y */
static void mcan_tx_setup(QTestState *qts, uint32_t y, uint32_t peer)
{
    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, MCAN_TX_THREAD));
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_XY(0, y));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, peer);
}

/* rchan RCH in TR mode paired with the MCAN Rx thread: Y @y, Z @z */
static void mcan_rx_setup(QTestState *qts, uint32_t y, uint32_t z,
                          uint32_t peer)
{
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0xb000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, MCAN_RX_THREAD, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(0, y));
    qtest_writel(qts, RCHANRT + RT_PEER1, z);
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, peer);
}

/*
 * A CAN frame by memory: a 24-byte packet (MCAN Tx element header T0 ID
 * 5, T1 DLC 8, then 16 data bytes) through the tchan; Tx Y = 16 (header
 * + 8 bytes) splits it into two frames, the second reusing the first's
 * header in the buffer ("skip over the 8-byte MCAN header, leaving the
 * original contents"), sent only after the MCAN's TX event for the first.
 * MCAN1 takes ID 5 into Rx Buffer 0 with filter event code 2 (channel
 * offset 0, buffer 0, Table 10-155); Rx Y = 16, Z = 2 joins the two
 * buffers into one 24-byte packet, the second's header skipped. Each
 * buffer goes back to its MCAN: TXBAR by the PDMA (TXBTO), NDAT1 cleared.
 * The Tx channel starts paused: the packet waits, nothing is written.
 */
static void test_mcan_frame(void)
{
    QTestState *qts = start_mcan();
    const uint32_t sf[] = { M_SF_RXB(5, 2, 0) };
    uint8_t pkt[24], got[32];

    mcan_up(qts, 0, NULL, 0);
    mcan_up(qts, 1, sf, 1);
    mcan_rx_setup(qts, 16, 2, PEER_EN);
    mcan_tx_setup(qts, 16, PEER_EN | PEER_PAUSE);
    stl_le_p(pkt, M_STD(5));
    stl_le_p(pkt + 4, M_DLC(8));
    pattern(pkt + 8, 16, 0x41);
    qtest_memwrite(qts, SRC, pkt, sizeof(pkt));
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC + 0x400, 1, BUF, 24, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);
    trpd_write(qts, DESC, 1, SRC, 24, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);

    /* paused: taken from the tchan, not written, no TXBAR */
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 24);
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBTO), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 0);

    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    /* both fragments out of Tx Buffer 0: its header, the last 8 bytes */
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBTO), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBRP), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0)), ==, M_STD(5));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 16));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 12), ==,
                    (uint32_t)ldl_le_p(pkt + 20));
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 24);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);

    /* MCAN1: both frames in Rx Buffer 0, none in Rx FIFO 0, NDAT clear */
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_NDAT1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(1) + M_RXB + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 16));
    /* one packet of 16 + 8 bytes: header, the 16 data bytes in order */
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 24);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 24);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(5));
    g_assert_cmphex(((uint32_t)ldl_le_p(got + 4) >> 16) & 0xf, ==, 8);
    g_assert_cmpmem(got + 8, 16, pkt + 8, 16);
    g_assert_cmphex(got[24], ==, 0);
    /* nothing pending; DEBUG_1 of the Rx thread: Z 0 (packet closed) */
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER2), ==, 0);
    qtest_quit(qts);
}

/*
 * Rx ping-pong (Table 10-156): ID 5 to Rx Buffer 0 with code 2, ID 6 to
 * Rx Buffer 1 with code 3, both for channel offset 0; ID 7 with code 1
 * ("Not used", Table 10-155) is no event. With the Rx channel paused the
 * two events are counted (EVENTCNT 2) and both buffers stay the MCAN's
 * New Data; unpaused, Z = 2: one packet of buffer 0 (with its header)
 * then buffer 1's data, both NDAT bits cleared, Rx Buffer 2's kept.
 * MCAN0 sends from its Tx Buffers by the CPU (TXBAR).
 */
static void mcan_send(QTestState *qts, int b, uint32_t id, uint32_t d0)
{
    uint64_t e = MCAN_MRAM(0) + b * M_ELEM;

    qtest_writel(qts, e, M_STD(id));
    qtest_writel(qts, e + 4, M_DLC(4));
    qtest_writel(qts, e + 8, d0);
    qtest_writel(qts, MCAN_CORE(0) + M_TXBAR, 1U << b);
    qtest_clock_step(qts, 100000);
}

static void test_mcan_rx_ping_pong(void)
{
    QTestState *qts = start_mcan();
    const uint32_t sf[] = {
        M_SF_RXB(5, 2, 0), M_SF_RXB(6, 3, 1), M_SF_RXB(7, 1, 2),
    };
    uint8_t got[32];

    mcan_up(qts, 0, NULL, 0);
    mcan_up(qts, 1, sf, 3);
    mcan_rx_setup(qts, 16, 2, PEER_EN | PEER_PAUSE);
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC + 0x400, 1, BUF, 24, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);

    mcan_send(qts, 0, 5, 0x55555555);
    mcan_send(qts, 1, 6, 0x66666666);
    mcan_send(qts, 2, 7, 0x77777777);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_NDAT1), ==, 0x7);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_NDAT1), ==, 0x4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 24);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(5));
    g_assert_cmphex((uint32_t)ldl_le_p(got + 8), ==, 0x55555555);
    g_assert_cmphex((uint32_t)ldl_le_p(got + 16), ==, 0x66666666);
    qtest_quit(qts);
}

/*
 * McSPI0 channel 0 and PDMA_SPI_G0 channel 0 together (TRM SPRUJ52E
 * Tables 10-218/10-219: source thread 0x4600 SPI_MAIN_0_RX_0, destination
 * thread 0xc600 SPI_MAIN_0_TX_0; the SoC wires McSPI0's "dma-rx" 0 and
 * "dma-tx" 0 to them). McSPI0 is the controller, single channel,
 * transmit-receive, 8-bit words, no FIFO, CH0CONF.DMAW and DMAR set (TRM
 * 12.1.5.3.8), with an spi-logger target answering a fixed pattern; bit
 * timing off, so each word shifts at the TX0 write. The tchan sends 8
 * bytes, the PDMA writes one byte to TX0 (0x02100138) per write request
 * (static TR X 0: 1-byte elements, Y 1); the rchan takes one byte from RX0
 * (0x0210013c) per read request into an 8-byte TR. The requests come from
 * the McSPI only: the test never drives the PDMA's inputs.
 *
 * First the tchan's thread is paused: enabling the McSPI channel (TX0
 * empty) is one write request, counted by the PDMA (DEBUG_2 EVENTCNT,
 * PEER3 19:16), and nothing is written. Unpaused, the 8 bytes go out in
 * order, the 8 answers arrive in memory, both channels count 8 bytes
 * (BCNT, PEER4), the TR descriptors return and nothing is left pending.
 */
#define SPI0                0x02100000ULL
#define SPI_CHCONF0         0x12c
#define SPI_CHSTAT0         0x130
#define SPI_CHCTRL0         0x134
#define SPI_SYSCONFIG       0x110
#define SPI_MODULCTRL       0x128
#define SPI_CONF            ((7u << 7) | (1u << 6) | (1u << 17) | (1u << 18) | \
                             (1u << 20))  /* WL 8, EPOL, DPE1, IS, FORCE */
#define SPI_DMAW            (1u << 14)
#define SPI_DMAR            (1u << 15)
#define SPI_RCH             RCH
#define SPI_TCH             TCH
#define SPI_TXQ             881
#define SPI_TXCQ            882

static void test_mcspi0_xy(void)
{
    QTestState *qts = qtest_initf(
        "-machine j784s4-evm,offscope-alarm=off "
        "-global ti-mcspi.bit-timing=off "
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=a1b2c3d4e5f60718");
    uint8_t out[8], got[12];
    static const uint8_t ans[8] = {
        0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6, 0x07, 0x18,
    };
    g_autofree char *tx = NULL;
    QDict *r;

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }

    /* rchan RCH <- thread 0x4600, an 8-byte TR */
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, SPI_RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, SPI_RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + SPI_RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(0, 1));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);

    /* tchan TCH -> thread 0xc600, paused, the 8 bytes queued */
    g_assert_true(ring_cfg(qts, SPI_TCH, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, SPI_TXCQ, DMA_MEM + 0xb000));
    g_assert_true(tx_tr_ch_cfg(qts, SPI_TCH, SPI_TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + SPI_TCH, 0xc600));
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_XY(0, 1));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    pattern(out, sizeof(out), 0x5a);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC + 0x400, 1, SRC, 8, SPI_TXCQ);
    qtest_writeq(qts, RING_FIFO(SPI_TCH) + 0x200 + 0x1f8, DESC + 0x400);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 0);

    /* McSPI0 channel 0 with DMAW and DMAR: one write request, counted */
    qtest_writel(qts, SPI0 + SPI_SYSCONFIG, 0x15 | (1u << 1));
    qtest_writel(qts, SPI0 + SPI_MODULCTRL, 1);
    qtest_writel(qts, SPI0 + SPI_CHCONF0, SPI_CONF | SPI_DMAW | SPI_DMAR);
    qtest_writel(qts, SPI0 + SPI_CHCTRL0, 1);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 1);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '/machine/peripheral/l0', "
                  "'property': 'transactions'}}");
    g_assert_cmpint(qdict_get_int(r, "return"), ==, 0);
    qobject_unref(r);

    /* unpaused: the 8 bytes out, the 8 answers in */
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(qts, 100000);
    }
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 8);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, 8, ans, 8);
    g_assert_cmphex(got[8], ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(SPI_TXCQ) + RING_OCC), ==, 1);
    /*
     * nothing read is pending; TX0 empty again: that request was taken
     * and waits for data (DEBUG_2 INEVENT 31 set, EVENTCNT 0)
     */
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & 0x800f0000, ==,
                    0x80000000);
    g_assert_false(qtest_readl(qts, SPI0 + SPI_CHSTAT0) & 1);   /* RXS */

    /* the target saw the 8 bytes in one select, in order */
    qtest_writel(qts, SPI0 + SPI_CHCONF0, SPI_CONF & ~(1u << 20));
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '/machine/peripheral/l0', "
                  "'property': 'last-tx'}}");
    tx = g_strdup(qdict_get_str(r, "return"));
    qobject_unref(r);
    {
        g_autofree char *want = g_strdup_printf(
            "%02x%02x%02x%02x%02x%02x%02x%02x", out[0], out[1], out[2],
            out[3], out[4], out[5], out[6], out[7]);
        g_assert_cmpstr(tx, ==, want);
    }
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '/machine/peripheral/l0', "
                  "'property': 'transactions'}}");
    g_assert_cmpint(qdict_get_int(r, "return"), ==, 1);
    qobject_unref(r);
    qtest_quit(qts);
}

/*
 * Two DMA transfers one after the other, as TI's Linux makes them
 * (spi-omap2-mcspi.c omap2_mcspi_transfer_one(), _txrx_dma(); its spidev
 * with dmas showed the fault): the FIFO (FFEW, FFER, XFERLEVEL WCNT = the
 * words, AEL = AFL = 0), the channel enabled, then DMAW and DMAR; EOW; DMAW
 * and DMAR cleared, the channel disabled. The PDMA channels stay paired
 * and enabled from one transfer to the next, the tchan's second TR queued
 * after DMAW is set. 40 bytes each, bit timing on, so the 32-byte TX FIFO
 * fills: a write request after the last word of the first transfer would
 * write a word of the second ahead and overrun the FIFO (a word lost, no
 * EOW). Each transfer: its 40 bytes out in one select, the 40 answers in
 * memory, EOW.
 */
#define SPI_XFERLEVEL       0x17c
#define SPI_IRQSTATUS       0x118
#define SPI_FFEW            (1u << 27)
#define SPI_FFER            (1u << 28)
#define TWICE_LEN           40

static void test_mcspi0_fifo_twice(void)
{
    QTestState *qts = qtest_initf(
        "-machine j784s4-evm,offscope-alarm=off "
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=a1b2c3d4e5");
    static const uint8_t pat[5] = { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5 };
    uint32_t conf = SPI_CONF | SPI_FFEW | SPI_FFER;
    uint8_t out[2][TWICE_LEN], got[TWICE_LEN + 4];

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, SPI_RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, SPI_RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + SPI_RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(0, 1));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    g_assert_true(ring_cfg(qts, SPI_TCH, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, SPI_TXCQ, DMA_MEM + 0xb000));
    g_assert_true(tx_tr_ch_cfg(qts, SPI_TCH, SPI_TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + SPI_TCH, 0xc600));
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_XY(0, 1));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_memset(qts, BUF, 0, 0x200);
    for (int k = 0; k < 2; k++) {
        trpd_write(qts, DESC + 0x800 * k, 1, BUF + 0x100 * k, TWICE_LEN,
                   RXQ);
        qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x800 * k);
        pattern(out[k], TWICE_LEN, 0x10 + 0x40 * k);
        qtest_memwrite(qts, SRC + 0x100 * k, out[k], TWICE_LEN);
    }
    qtest_writel(qts, SPI0 + SPI_SYSCONFIG, 0x15 | (1u << 1));
    qtest_writel(qts, SPI0 + SPI_MODULCTRL, 1);

    for (int k = 0; k < 2; k++) {
        g_autofree char *want = NULL;
        g_autofree char *tx = NULL;
        QDict *r;
        int i;

        qtest_writel(qts, SPI0 + SPI_CHCONF0, SPI_CONF & ~(1u << 20));
        qtest_writel(qts, SPI0 + SPI_XFERLEVEL, TWICE_LEN << 16);
        qtest_writel(qts, SPI0 + SPI_CHCONF0, conf);
        qtest_writel(qts, SPI0 + SPI_CHCTRL0, 1);
        qtest_writel(qts, SPI0 + SPI_IRQSTATUS, 0xffffffff);
        qtest_writel(qts, SPI0 + SPI_CHCONF0, conf | SPI_DMAW);
        trpd_write(qts, DESC + 0x400 + 0x800 * k, 1, SRC + 0x100 * k,
                   TWICE_LEN, SPI_TXCQ);
        qtest_writeq(qts, RING_FIFO(SPI_TCH) + 0x200 + 0x1f8,
                     DESC + 0x400 + 0x800 * k);
        qtest_writel(qts, SPI0 + SPI_CHCONF0, conf | SPI_DMAW | SPI_DMAR);
        for (i = 0; i < 100; i++) {
            qtest_clock_step(qts, 1000);
            if (qtest_readl(qts, SPI0 + SPI_IRQSTATUS) & (1u << 17)) {
                break;
            }
        }
        g_assert_cmpint(i, <, 100);                     /* EOW */
        qtest_clock_step(qts, 100000);
        qtest_writel(qts, SPI0 + SPI_CHCONF0, conf);
        qtest_writel(qts, SPI0 + SPI_CHCTRL0, 0);
        qtest_writel(qts, SPI0 + SPI_CHCONF0, SPI_CONF & ~(1u << 20));

        g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==,
                         TWICE_LEN * (k + 1));
        g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==,
                         TWICE_LEN * (k + 1));
        qtest_memread(qts, BUF + 0x100 * k, got, sizeof(got));
        for (i = 0; i < TWICE_LEN; i++) {
            g_assert_cmphex(got[i], ==, pat[i % 5]);
        }
        g_assert_cmphex(got[TWICE_LEN], ==, 0);
        r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                      "{'path': '/machine/peripheral/l0', "
                      "'property': 'last-tx'}}");
        tx = g_strdup(qdict_get_str(r, "return"));
        qobject_unref(r);
        want = g_malloc0(2 * TWICE_LEN + 1);
        for (i = 0; i < TWICE_LEN; i++) {
            sprintf(want + 2 * i, "%02x", out[k][i]);
        }
        g_assert_cmpstr(tx, ==, want);
    }
    /* no request taken ahead: nothing waits on either thread */
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & 0x800f0000, ==, 0);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    qtest_quit(qts);
}

/*
 * Every McSPI DMA request line reaches its PDMA input (appendix 20250628
 * 002-interrupts-outputs.csv, the 88 MCSPIn_DMA_READ/WRITE_EVENT_OUT_c
 * rows; channel tables TRM 10-207..10-210, 10-218..10-221; thread
 * numbers Table 5-71, Linux k3-psil-j784s4.c). One request at a time:
 * the expected thread alone is paired (rchan RCH for a source thread,
 * tchan TCH for a destination thread) and enabled PAUSEd, so the request
 * is counted (DEBUG_2 EVENTCNT, read as the channel's PEER3) and never
 * served; a line wired elsewhere would reach an unpaired, disabled thread
 * and count nothing. A write request: DMAW on an enabled channel, TXc
 * empty; a read request: DMAR, one word received. main_spi4 is a target
 * only (channels 1-3 of a target make no requests): its channel 0
 * receives from mcu_spi2, its initiator.
 */
#define N_SPI               11

static const uint64_t spi_base[N_SPI] = {
    0x02100000, 0x02110000, 0x02120000, 0x02130000,
    0x02140000, 0x02150000, 0x02160000, 0x02170000,
    0x40300000, 0x40310000, 0x40320000,
};

/* The source thread of McSPI @i's channel @c (its read request) */
static uint32_t spi_thread(int i, int c)
{
    if (i < 8) {
        return 0x4600 + (i >= 4 ? 0x20 : 0) + 4 * (i % 4) + c;
    }
    return (i == 8 ? 0x7100 : 0x7200) + (i == 10 ? 4 : 0) + c;
}

static void spi_w(QTestState *qts, int i, uint32_t off, uint32_t v)
{
    qtest_writel(qts, spi_base[i] + off, v);
}

/* Pair and enable (paused) the thread of McSPI @i channel @c, @rx way */
static void spi_arm(QTestState *qts, int i, int c, bool rx)
{
    uint32_t t = spi_thread(i, c);
    uint64_t rt = rx ? RCHANRT : TCHANRT;

    if (rx) {
        g_assert_true(psil(qts, PSIL_PAIR, t, 0x9000 + RCH));
    } else {
        g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, t | 0x8000));
    }
    qtest_writel(qts, rt + RT_PEER0, STATIC_XY(0, 1));
    qtest_writel(qts, rt + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, rt + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, rt + RT_PEER3)), ==, 0);
}

/* The request counted once by the armed thread; disarm it */
static void spi_check(QTestState *qts, int i, int c, bool rx)
{
    uint32_t t = spi_thread(i, c);
    uint64_t rt = rx ? RCHANRT : TCHANRT;

    qtest_clock_step(qts, 1000);
    g_assert_cmphex(EVENTCNT(qtest_readl(qts, rt + RT_PEER3)) | (t << 8) |
                    (rx ? 0 : 0x800000), ==,
                    1 | (t << 8) | (rx ? 0 : 0x800000));
    qtest_writel(qts, rt + RT_PEER_RT_EN, 0);
    qtest_writel(qts, rt + RT_CTL, 0);
    if (rx) {
        g_assert_true(psil(qts, PSIL_UNPAIR, t, 0x9000 + RCH));
    } else {
        g_assert_true(psil(qts, PSIL_UNPAIR, 0x1000 + TCH, t | 0x8000));
    }
}

static void test_mcspi_wiring(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-global ti-mcspi.bit-timing=off");
    const uint32_t tconf = (7u << 7) | (1u << 6) | (1u << 17) | (1u << 18);

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0xb000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));

    for (int i = 0; i < N_SPI; i++) {
        if (i == 4) {
            continue;
        }
        spi_w(qts, i, SPI_MODULCTRL, 1);    /* controller, single channel */
        for (int c = 0; c < 4; c++) {
            /* write request: enabled with TXc empty */
            spi_arm(qts, i, c, false);
            spi_w(qts, i, SPI_CHCONF0 + 0x14 * c, SPI_CONF | SPI_DMAW);
            spi_w(qts, i, SPI_CHCTRL0 + 0x14 * c, 1);
            spi_check(qts, i, c, false);
            spi_w(qts, i, SPI_CHCTRL0 + 0x14 * c, 0);
            /* read request: one word shifted in */
            spi_arm(qts, i, c, true);
            spi_w(qts, i, SPI_CHCONF0 + 0x14 * c, SPI_CONF | SPI_DMAR);
            spi_w(qts, i, SPI_CHCTRL0 + 0x14 * c, 1);
            spi_w(qts, i, 0x138 + 0x14 * c, 0x5a);
            spi_check(qts, i, c, true);
            spi_w(qts, i, SPI_CHCTRL0 + 0x14 * c, 0);
            spi_w(qts, i, SPI_CHCONF0 + 0x14 * c, SPI_CONF);
        }
    }

    /* main_spi4, the target (MS = 1 after reset): channel 0 */
    spi_arm(qts, 4, 0, false);
    spi_w(qts, 4, SPI_CHCONF0, tconf | SPI_DMAW);
    spi_w(qts, 4, SPI_CHCTRL0, 1);
    spi_check(qts, 4, 0, false);
    spi_w(qts, 4, SPI_CHCTRL0, 0);
    spi_arm(qts, 4, 0, true);
    spi_w(qts, 4, SPI_CHCONF0, tconf | SPI_DMAR);
    spi_w(qts, 4, SPI_CHCTRL0, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    /* mcu_spi2 sends one word on its select 0 */
    spi_w(qts, 10, SPI_CHCONF0, tconf | (1u << 20));
    spi_w(qts, 10, SPI_CHCTRL0, 1);
    spi_w(qts, 10, 0x138, 0xa5);
    spi_check(qts, 4, 0, true);
    g_assert_cmphex(qtest_readl(qts, spi_base[4] + 0x13c), ==, 0xa5);
    qtest_quit(qts);
}

/*
 * The MCU NAVSS (TISCI 323; UDMAP 329, ring accelerator 328; TRM SPRUJ52E
 * 10.2) and MCU_PDMA_MISC_G2 channel 0 (MCU_UART0, threads 0x7300 /
 * 0xf300, Table 10-211/10-212). PSI-L is one thread space (Table 5-71):
 * TI's PDK pairs an MCU UDMAP tchan with 0xf300 on mcu1_0 (its UART DMA
 * test apps). Host A72_2 owns MCU tchan 2 (TX ring 2) and GP ring 96.
 */
#define MCU_TCH             2
#define MCU_RCH             2
#define MCU_TXCQ            96
#define MCU_TCHANRT         (0x2aa00000ULL + MCU_TCH * 0x1000)
#define MCU_RING_FIFO(r)    (0x2b000000ULL + (r) * 0x1000)
#define MCU_RING_RT(r)      (0x2b800000ULL + (r) * 0x1000)
#define MCU_UART            0x40a00000ULL
#define FCR_DMA             0x08

static void mcu_navss(void)
{
    navss_dev = 323;
    ringacc_dev = 328;
    udmap_dev = 329;
}

/* RM_PSIL_PAIR on the MCU NAVSS of MCU_UART0's PDMA threads: ACK */
static void test_mcu_psil_pair(void)
{
    QTestState *qts = start();

    mcu_navss();
    g_assert_true(psil(qts, PSIL_PAIR, 0x6000 + MCU_TCH, 0xf300));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7300, 0xe000 + MCU_RCH));
    /* the same thread to another MCU tchan: NAK */
    g_assert_false(psil(qts, PSIL_PAIR, 0x6003, 0xf300));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x6000 + MCU_TCH, 0xf300));
    g_assert_false(psil(qts, PSIL_UNPAIR, 0x6000 + MCU_TCH, 0xf300));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x7300, 0xe000 + MCU_RCH));
    /* unpaired, the MAIN NAVSS pairs it as before */
    navss_dev = 280;
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCH, 0xf300));
    qtest_quit(qts);
}

/*
 * RM_PSIL_PAIR on the MCU NAVSS of MCU_PDMA_ADC's source threads (TI's
 * PDK udma_adc_test on mcu1_0 pairs 0x7400 with an MCU UDMAP rchan;
 * k3-psil-j784s4.c ADC threads 0x7400-0x7403): ACK, one rchan each.
 */
static void test_mcu_adc_psil_pair(void)
{
    QTestState *qts = start();

    mcu_navss();
    g_assert_true(psil(qts, PSIL_PAIR, 0x7400, 0xe000 + MCU_RCH));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7403, 0xe000 + MCU_RCH + 1));
    /* a thread already paired, to another rchan: NAK */
    g_assert_false(psil(qts, PSIL_PAIR, 0x7400, 0xe000 + MCU_RCH + 2));
    /* past MCU_PDMA_ADC's four threads: NAK */
    g_assert_false(psil(qts, PSIL_PAIR, 0x7404, 0xe000 + MCU_RCH + 2));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x7400, 0xe000 + MCU_RCH));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x7403, 0xe000 + MCU_RCH + 1));
    qtest_quit(qts);
}

/*
 * A UART byte stream moved by the PDMA from an MCU UDMAP tchan, the
 * UART's own TX DMA request the trigger (TRM 12.1.6.3.6.4.2 DMA mode 1:
 * FCR[3]; the request while the TX FIFO has room): one
 * burst of Y = 8 (the TX trigger); internal loopback brings the bytes
 * back to RHR.
 */
static void test_mcu_uart_tx_dma(void)
{
    QTestState *qts = start();
    uint8_t out[32], got[40];
    int n = 0;

    mcu_navss();
    qtest_writel(qts, MCU_UART + LCR, 0x80);
    qtest_writel(qts, MCU_UART + DLL, 26);
    qtest_writel(qts, MCU_UART + DLH, 0);
    qtest_writel(qts, MCU_UART + LCR, 0x03);
    qtest_writel(qts, MCU_UART + FCR, 0x07);
    qtest_writel(qts, MCU_UART + MCR, 0x10);
    qtest_writel(qts, MCU_UART + MDR1, 0);

    g_assert_true(ring_cfg(qts, MCU_TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, MCU_TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, MCU_TCH, MCU_TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x6000 + MCU_TCH, 0xf300));
    /* Y = 8 = the TX trigger (FCR[5:4] 0), as PDK UART_dma.c sets it */
    qtest_writel(qts, MCU_TCHANRT + RT_PEER0, STATIC_XY(0, 8));
    qtest_writel(qts, MCU_TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, MCU_TCHANRT + RT_PEER_RT_EN, PEER_EN);

    pattern(out, sizeof(out), 0x41);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 1, SRC, sizeof(out), MCU_TXCQ);
    qtest_writeq(qts, MCU_RING_FIFO(MCU_TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, MCU_TCHANRT + RT_BCNT), ==, 32);
    /* not in DMA mode: no request, nothing written */
    g_assert_cmpuint(qtest_readl(qts, MCU_UART + LSR) & LSR_DR, ==, 0);

    /* DMA mode 1: the TX request moves the bytes one by one */
    qtest_writel(qts, MCU_UART + FCR, 0x07 | FCR_DMA);
    for (int i = 0; i < 8 && n < 32; i++) {
        qtest_clock_step(qts, CHARS_32_NS);
        while (n < (int)sizeof(got) &&
               (qtest_readl(qts, MCU_UART + LSR) & LSR_DR)) {
            got[n++] = qtest_readl(qts, MCU_UART + RHR) & 0xff;
        }
    }
    /* four bursts of 8, each on the UART's re-raised request */
    g_assert_cmpint(n, ==, 32);
    g_assert_cmpmem(got, 32, out, 32);
    g_assert_cmpuint(qtest_readl(qts, MCU_TCHANRT + RT_PEER4), ==, 32);
    g_assert_cmpuint(qtest_readl(qts, MCU_RING_RT(MCU_TXCQ) + RING_OCC),
                     ==, 1);
    qtest_quit(qts);
}

/*
 * TI's PDK order (UART_v1.c l.868-880 at UART_open, then UART_dma.c):
 * the UART in DMA mode 1 first, its TX request high (FIFO empty) before
 * the channel is enabled; the enable takes the held request as one
 * (HW-VERIFY in the model, pdma_rt_enable_write()).
 */
static void test_mcu_uart_tx_dma_mode_first(void)
{
    QTestState *qts = start();
    uint8_t out[8], got[16];
    int n = 0;

    mcu_navss();
    qtest_writel(qts, MCU_UART + LCR, 0x80);
    qtest_writel(qts, MCU_UART + DLL, 26);
    qtest_writel(qts, MCU_UART + DLH, 0);
    qtest_writel(qts, MCU_UART + LCR, 0x03);
    qtest_writel(qts, MCU_UART + FCR, 0x07 | FCR_DMA);
    qtest_writel(qts, MCU_UART + MCR, 0x10);
    qtest_writel(qts, MCU_UART + MDR1, 0);

    g_assert_true(ring_cfg(qts, MCU_TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, MCU_TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, MCU_TCH, MCU_TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x6000 + MCU_TCH, 0xf300));
    qtest_writel(qts, MCU_TCHANRT + RT_PEER0, STATIC_XY(0, 8));
    pattern(out, sizeof(out), 0x61);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    qtest_writel(qts, MCU_TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, MCU_TCHANRT + RT_PEER_RT_EN, PEER_EN);
    trpd_write(qts, DESC, 1, SRC, sizeof(out), MCU_TXCQ);
    qtest_writeq(qts, MCU_RING_FIFO(MCU_TCH) + 0x200 + 0x1f8, DESC);
    for (int i = 0; i < 4 && n < 8; i++) {
        qtest_clock_step(qts, CHARS_32_NS);
        while (n < (int)sizeof(got) &&
               (qtest_readl(qts, MCU_UART + LSR) & LSR_DR)) {
            got[n++] = qtest_readl(qts, MCU_UART + RHR) & 0xff;
        }
    }
    g_assert_cmpint(n, ==, 8);
    g_assert_cmpmem(got, 8, out, 8);
    qtest_quit(qts);
}

/*
 * X-Y burst mode (static TR BURST, TRM 10.3.1.2.4.4.1.1): the address
 * increments by one 32-bit data phase per sample, in 64-byte windows that
 * start again at the FIFO address (HW-VERIFY in the model). UART0 RX,
 * X 0 (1-byte samples), Y 17: sample 0 is RHR, samples 1-15 the UART's
 * registers 0x04-0x3c (sample 1 IER's low byte), sample 16 RHR again: two
 * characters leave the RX FIFO, where without BURST all 17 reads pop it.
 */
#define IER                 0x04
#define STATIC_BURST        (1U << 31)

/*
 * The MCAN mode channels of MCU_PDMA0 (channels 4-6, MCU_MCAN0; TRM
 * Tables 10-207/10-208) and MCU_PDMA2 (channels 1-3, MCU_MCAN1; Tables
 * 10-211/10-212) move data (10.3.1.1.1.1, 10.3.1.1.1.3): the first Tx
 * channel of each (threads 0xf104 / 0xf301) on MCU UDMAP tchan 2 takes a
 * 24-byte packet (T0 ID 5, T1 DLC 8, 16 data bytes) with Y = 16 into the
 * MCAN's Tx Buffer 0 (its message RAM + 0) as two frames, the second
 * reusing the first's header, each sent by the PDMA's TXBAR write
 * (TXBTO); the other MCU MCAN on the same CAN bus takes both frames into
 * its Rx FIFO 0.
 */
#define MCU_MCAN_SS(n)      (0x40520000ULL + (n) * 0x40000)
#define MCU_MCAN_CORE(n)    (MCU_MCAN_SS(n) + 0x8000)
#define MCU_MCAN_MRAM(n)    (MCU_MCAN_SS(n) - 0x20000)

static void mcu_mcan_up(QTestState *qts, int n)
{
    uint64_t c = MCU_MCAN_CORE(n);

    qtest_writel(qts, c + M_CCCR, 1);
    qtest_writel(qts, c + M_CCCR, 3);
    qtest_writel(qts, c + M_RXF0C, M_RXF0 | 16 << 16);
    qtest_writel(qts, c + M_RXESC, 0x777);
    qtest_writel(qts, c + M_TXBC, 0 | 3 << 16);
    qtest_writel(qts, c + M_TXESC, 7);
    qtest_writel(qts, c + M_CCCR, 0);
}

static void mcu_mcan_tx_one(int n, uint32_t thread)
{
    QTestState *qts = qtest_init("-object can-bus,id=canbus "
                                 "-machine j784s4-evm,offscope-alarm=off,"
                                 "mcan-mcu0-bus=canbus,"
                                 "mcan-mcu1-bus=canbus "
                                 "-global m_can.timing=instant");
    uint64_t tx = MCU_MCAN_CORE(n), rx = MCU_MCAN_CORE(!n);
    uint8_t pkt[24];

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    mcu_navss();
    mcu_mcan_up(qts, 0);
    mcu_mcan_up(qts, 1);
    g_assert_true(ring_cfg(qts, MCU_TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, MCU_TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, MCU_TCH, MCU_TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x6000 + MCU_TCH, thread));
    qtest_writel(qts, MCU_TCHANRT + RT_PEER0, STATIC_XY(0, 16));
    qtest_writel(qts, MCU_TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, MCU_TCHANRT + RT_PEER_RT_EN, PEER_EN);

    stl_le_p(pkt, M_STD(5));
    stl_le_p(pkt + 4, M_DLC(8));
    pattern(pkt + 8, 16, 0x61 + n);
    qtest_memwrite(qts, SRC, pkt, sizeof(pkt));
    trpd_write(qts, DESC, 1, SRC, sizeof(pkt), MCU_TXCQ);
    qtest_writeq(qts, MCU_RING_FIFO(MCU_TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    qtest_clock_step(qts, 100000);

    /* Tx Buffer 0: the header, the last 8 bytes; sent, nothing pending */
    g_assert_cmphex(qtest_readl(qts, tx + M_TXBTO), ==, 1);
    g_assert_cmphex(qtest_readl(qts, tx + M_TXBRP), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_MRAM(n)), ==, M_STD(5));
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_MRAM(n) + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 16));
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_MRAM(n) + 12), ==,
                    (uint32_t)ldl_le_p(pkt + 20));
    g_assert_cmpuint(qtest_readl(qts, MCU_TCHANRT + RT_BCNT), ==, 24);
    g_assert_cmpuint(qtest_readl(qts, MCU_TCHANRT + RT_PEER4), ==, 24);
    g_assert_cmpuint(qtest_readl(qts, MCU_RING_RT(MCU_TXCQ) + RING_OCC),
                     ==, 1);
    /* the other MCU MCAN: both frames, in order, in Rx FIFO 0 */
    g_assert_cmpuint(qtest_readl(qts, rx + M_RXF0S) & 0x7f, ==, 2);
    for (int f = 0; f < 2; f++) {
        uint64_t e = MCU_MCAN_MRAM(!n) + M_RXF0 + f * M_ELEM;

        g_assert_cmphex(qtest_readl(qts, e) & 0x1fffffff, ==, M_STD(5));
        g_assert_cmphex((qtest_readl(qts, e + 4) >> 16) & 0xf, ==, 8);
        g_assert_cmphex(qtest_readl(qts, e + 8), ==,
                        (uint32_t)ldl_le_p(pkt + 8 + 8 * f));
        g_assert_cmphex(qtest_readl(qts, e + 12), ==,
                        (uint32_t)ldl_le_p(pkt + 12 + 8 * f));
    }
    qtest_quit(qts);
}

static void test_mcu_mcan_tx(void)
{
    mcu_mcan_tx_one(0, 0xf104);         /* MCU_PDMA0 channel 4 */
    mcu_mcan_tx_one(1, 0xf301);         /* MCU_PDMA2 channel 1 */
}

/*
 * MCAN Rx on the MCU PDMAs (TRM 10.3.1.1.1.1, 10.3.1.1.1.3,
 * 10.3.1.2.5.3.2): MCU_MCAN0's FE1 goes to MCU_PDMA0 Rx channel 4
 * (thread 0x7104), MCU_MCAN1's to MCU_PDMA2 Rx channel 1 (0x7301). The
 * receiving MCAN takes ID 5 into Rx Buffer 0 with filter event code 2
 * (channel offset 0, buffer 0, Table 10-155); a MAIN rchan in TR mode,
 * Y 16, Z 1, paired with the thread. Paused, the event is counted and
 * the buffer stays the MCAN's New Data; unpaused, the PDMA copies the
 * 16-byte element (header, DLC 8, the data) into one packet and gives
 * the buffer back (NDAT1 cleared).
 */
static void mcu_mcan_rx_one(int n, uint32_t thread)
{
    QTestState *qts = qtest_init("-object can-bus,id=canbus "
                                 "-machine j784s4-evm,offscope-alarm=off,"
                                 "mcan-mcu0-bus=canbus,"
                                 "mcan-mcu1-bus=canbus "
                                 "-global m_can.timing=instant");
    uint64_t rx = MCU_MCAN_CORE(n), tx = MCU_MCAN_CORE(!n);
    uint64_t te = MCU_MCAN_MRAM(!n);
    uint8_t got[24];

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    navss_dev = 280;
    ringacc_dev = 315;
    udmap_dev = 319;
    mcu_mcan_up(qts, !n);
    qtest_writel(qts, rx + M_CCCR, 1);
    qtest_writel(qts, rx + M_CCCR, 3);
    qtest_writel(qts, rx + M_SIDFC, M_SIDF | 1 << 16);
    qtest_writel(qts, rx + M_RXF0C, M_RXF0 | 16 << 16);
    qtest_writel(qts, rx + M_RXBC, M_RXB);
    qtest_writel(qts, rx + M_RXESC, 0x777);
    qtest_writel(qts, MCU_MCAN_MRAM(n) + M_SIDF, M_SF_RXB(5, 2, 0));
    qtest_writel(qts, rx + M_CCCR, 0);

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0xb000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, thread, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(0, 16));
    qtest_writel(qts, RCHANRT + RT_PEER1, 1);
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC + 0x400, 1, BUF, 16, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);

    /* the other MCU MCAN sends ID 5 from its Tx Buffer 0 */
    qtest_writel(qts, te, M_STD(5));
    qtest_writel(qts, te + 4, M_DLC(8));
    qtest_writel(qts, te + 8, 0x11223344 + n);
    qtest_writel(qts, te + 12, 0x55667788 + n);
    qtest_writel(qts, tx + M_TXBAR, 1);
    qtest_clock_step(qts, 100000);

    /* paused: the event counted, nothing read, the buffer still New Data */
    g_assert_cmphex(qtest_readl(qts, rx + M_NDAT1), ==, 0x1);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, rx + M_NDAT1), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 16);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 16);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(5));
    g_assert_cmphex(((uint32_t)ldl_le_p(got + 4) >> 16) & 0xf, ==, 8);
    g_assert_cmphex((uint32_t)ldl_le_p(got + 8), ==, 0x11223344 + n);
    g_assert_cmphex((uint32_t)ldl_le_p(got + 12), ==, 0x55667788 + n);
    g_assert_cmphex(got[16], ==, 0);
    qtest_quit(qts);
}

static void test_mcu_mcan_rx(void)
{
    mcu_mcan_rx_one(0, 0x7104);         /* MCU_PDMA0 channel 4 */
    mcu_mcan_rx_one(1, 0x7301);         /* MCU_PDMA2 channel 1 */
}

/*
 * X-Y burst reads on MCU_PDMA3 (MCU_PDMA_ADC, TRM 10.3.1.1.1.4): MCU ADC1
 * puts eight one-shot samples (step id tagged) into FIFO0; channel 2
 * (thread 0x7402, FIFO 0x40218100) with static TR BURST, X 32-bit, Y 8
 * reads them as one 32-byte burst over the 64-byte window (each word of
 * the window is the same FIFO): the eight words land in order in the TR,
 * FIFO0 is empty. The request line is driven by the test (Level, as
 * adc-level), and the channel goes on reading the empty FIFO into its
 * 128-byte Rx FIFO while it is high.
 */
#define MCU_ADC1            0x40210000ULL
#define ADC_PDMA_PATH       "/machine/soc/mcu-pdma-adc"

static void test_mcu_adc_burst(void)
{
    QTestState *qts = start();
    uint8_t got[36];

    qtest_clock_step(qts, 100000);              /* the FIFO RAM init */
    qtest_writel(qts, MCU_ADC1 + 0x40, 0x6);    /* CONTROL: STEP_ID_TAG */
    for (int j = 0; j < 8; j++) {
        char name[16];

        snprintf(name, sizeof(name), "adc-ch%d", j);
        qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments':"
                                 " { 'path': '/machine/soc/mcu-adc1',"
                                 " 'property': %s, 'value': %d } }",
                                 name, 0x100 + 0x11 * j);
        /* one-shot, FIFO0, INP j, INM VREFN */
        qtest_writel(qts, MCU_ADC1 + 0x64 + 8 * j, (j << 19) | (8U << 15));
    }
    qtest_writel(qts, MCU_ADC1 + 0x40, 0x7);    /* then MODULE_ENABLE */
    qtest_writel(qts, MCU_ADC1 + 0x54, 0x1fe);  /* STEPENABLE steps 0-7 */
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, MCU_ADC1 + 0xe4), ==, 8);

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7402, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_BURST | STATIC_XY(3, 8));
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER0), ==,
                    STATIC_BURST | STATIC_XY(3, 8));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC, 1, BUF, 32, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);

    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 2, 1);
    qtest_clock_step(qts, 1000000);
    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 2, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MCU_ADC1 + 0xe4), ==, 0);
    qtest_memread(qts, BUF, got, sizeof(got));
    for (int j = 0; j < 8; j++) {
        g_assert_cmphex((uint32_t)ldl_le_p(got + 4 * j), ==,
                        (uint32_t)j << 16 | (0x100 + 0x11 * j));
    }
    g_assert_cmphex((uint32_t)ldl_le_p(got + 32), ==, 0);
    qtest_quit(qts);
}

static void test_rx_burst(void)
{
    QTestState *qts = start();
    uint8_t in[20], got[20];

    uart_up(qts);
    qtest_writel(qts, UART + IER, 0x05);
    rx_setup(qts, 0, 17, PEER_EN);
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_BURST | STATIC_XY(0, 17));
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER0), ==,
                    STATIC_BURST | STATIC_XY(0, 17));
    qtest_memset(qts, BUF, 0, sizeof(got));
    pattern(in, sizeof(in), 0x41);
    uart_loop_in(qts, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts), ==, 20);

    trpd_write(qts, DESC, 1, BUF, 17, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 18);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 17);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex(got[0], ==, in[0]);
    g_assert_cmphex(got[1], ==, 0x05);
    g_assert_cmphex(got[16], ==, in[1]);
    g_assert_cmphex(got[17], ==, 0);
    qtest_quit(qts);
}

/*
 * The PDMAs' ECC aggregators (register workbook sheet 218: PDMA5, PDMA6,
 * PDMA7 at 0x027E0000 + n * 0x1000; TRM 10.3.1.2.6, 12.10.6): REV, STAT
 * NUM_RAMS 4, the enable set/clear pairs, an error injected through the
 * selected RAM's ECC wrapper (VECTOR, ECC_CTRL FORCE_SEC / FORCE_DED,
 * read back serially by RD_SVBUS) sets the SEC / DED pending bit and the
 * enabled level goes to ESM0 (appendix 002: PDMA5 120 / 121, PDMA6
 * 416 / 417, PDMA7 418 / 419), the wrapper's CLR field clears it, the AGGR
 * enable pair and counters.
 */
#define PDMA_ECC(n)         (0x027e0000ULL + 0x1000ULL * ((n) - 5))
#define ECC_VECTOR          0x08
#define ECC_STAT            0x0c
#define ECC_CTRL            0x14
#define ECC_ERR_STAT1       0x20
#define ECC_SEC_STATUS      0x40
#define ECC_SEC_EN_SET      0x80
#define ECC_SEC_EN_CLR      0xc0
#define ECC_DED             0x100
#define ECC_AGGR_EN_SET     0x200
#define ECC_AGGR_EN_CLR     0x204
#define ECC_AGGR_ST_SET     0x208
#define ECC_AGGR_ST_CLR     0x20c
#define VEC_RD_SVBUS        (1U << 15)
#define VEC_RD_DONE         (1U << 24)
#define CTRL_RESET          0x187       /* TRM 12.10.6.3.2 */
#define CTRL_FORCE_SEC      0x08
#define CTRL_FORCE_DED      0x10
#define CTRL_ONCE           0x40
#define ESM0                0x00700000ULL

static bool esm_raw(QTestState *qts, int ev)
{
    return qtest_readl(qts, ESM0 + 0x400 + (ev / 32) * 0x20) &
           (1u << (ev % 32));
}

/* a serial read of ECC wrapper register @off of RAM @ram */
static uint32_t ecc_svbus(QTestState *qts, uint64_t b, uint32_t ram,
                          uint32_t off)
{
    qtest_writel(qts, b + ECC_VECTOR, (off << 16) | VEC_RD_SVBUS | ram);
    g_assert_true(qtest_readl(qts, b + ECC_VECTOR) & VEC_RD_DONE);
    return qtest_readl(qts, b + off);
}

static void test_ecc_aggr(void)
{
    static const int ev[3][2] = { { 120, 121 }, { 416, 417 }, { 418, 419 } };
    QTestState *qts = start();

    for (int n = 5; n <= 7; n++) {
        uint64_t b = PDMA_ECC(n);
        int sec = ev[n - 5][0], ded = ev[n - 5][1];

        /* resets; REV and STAT read-only */
        g_assert_cmphex(qtest_readl(qts, b), ==, 0x66a01a01);
        g_assert_cmphex(qtest_readl(qts, b + ECC_STAT), ==, 4);
        g_assert_cmphex(qtest_readl(qts, b + ECC_VECTOR), ==, 0);
        qtest_writel(qts, b, 0);
        qtest_writel(qts, b + ECC_STAT, 0);
        g_assert_cmphex(qtest_readl(qts, b), ==, 0x66a01a01);
        g_assert_cmphex(qtest_readl(qts, b + ECC_STAT), ==, 4);
        for (uint32_t o = 0; o < 0x200; o += 0x40) {
            if (o) {
                g_assert_cmphex(qtest_readl(qts, b + o), ==, 0);
            }
        }
        g_assert_cmphex(ecc_svbus(qts, b, 3, ECC_CTRL), ==, CTRL_RESET);
        g_assert_false(esm_raw(qts, sec));
        g_assert_false(esm_raw(qts, ded));

        /* enable set / clear pairs: four RAMs, bits 3:0 */
        qtest_writel(qts, b + ECC_SEC_EN_SET, 0xffffffff);
        qtest_writel(qts, b + ECC_SEC_EN_CLR, 0x5);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_EN_SET), ==, 0xa);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_EN_CLR), ==, 0xa);
        g_assert_cmphex(qtest_readl(qts, b + ECC_DED + ECC_SEC_EN_SET), ==,
                        0);

        /* SEC injected into RAM 1 (enabled): pending, ESM level */
        qtest_writel(qts, b + ECC_VECTOR, 1);
        qtest_writel(qts, b + ECC_CTRL, CTRL_RESET | CTRL_FORCE_SEC);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_STATUS), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, b + ECC_DED + ECC_SEC_STATUS), ==,
                        0);
        g_assert_true(esm_raw(qts, sec));
        g_assert_false(esm_raw(qts, ded));
        g_assert_cmphex(ecc_svbus(qts, b, 1, ECC_ERR_STAT1) & 0x3, ==, 1);
        /* the wrapper's CLR_ECC_SEC drops the count and the pending bit */
        qtest_writel(qts, b + ECC_VECTOR, 1);
        qtest_writel(qts, b + ECC_CTRL, CTRL_RESET);
        qtest_writel(qts, b + ECC_ERR_STAT1, 0x100);
        g_assert_cmphex(ecc_svbus(qts, b, 1, ECC_ERR_STAT1) & 0x3, ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_STATUS), ==, 0);

        /* SEC into RAM 0 (not enabled): pending, no new level */
        qtest_writel(qts, b + ECC_VECTOR, 0);
        qtest_writel(qts, b + ECC_CTRL,
                     CTRL_RESET | CTRL_FORCE_SEC | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_STATUS), ==, 0x1);
        qtest_writel(qts, b + ECC_ERR_STAT1, 0x100);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_STATUS), ==, 0);

        /* DED once into RAM 3: DED pending, ESM level, FORCE_DED drops */
        qtest_writel(qts, b + ECC_DED + ECC_SEC_EN_SET, 0x8);
        qtest_writel(qts, b + ECC_VECTOR, 3);
        qtest_writel(qts, b + ECC_CTRL,
                     CTRL_RESET | CTRL_FORCE_DED | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(qts, b + ECC_DED + ECC_SEC_STATUS), ==,
                        0x8);
        g_assert_true(esm_raw(qts, ded));
        g_assert_cmphex(ecc_svbus(qts, b, 3, ECC_CTRL) & CTRL_FORCE_DED, ==,
                        0);
        g_assert_cmphex(ecc_svbus(qts, b, 3, ECC_ERR_STAT1) & 0xc, ==, 0x4);
        qtest_writel(qts, b + ECC_VECTOR, 3);
        qtest_writel(qts, b + ECC_ERR_STAT1, 0x400);
        g_assert_cmphex(qtest_readl(qts, b + ECC_DED + ECC_SEC_STATUS), ==,
                        0);

        /* status W1TS by software */
        qtest_writel(qts, b + ECC_SEC_STATUS, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + ECC_SEC_STATUS), ==, 0xf);

        /* AGGR enable pair; status counters 2 bits each, +1 / -1 */
        qtest_writel(qts, b + ECC_AGGR_EN_SET, 0x3);
        qtest_writel(qts, b + ECC_AGGR_EN_CLR, 0x1);
        g_assert_cmphex(qtest_readl(qts, b + ECC_AGGR_EN_SET), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, b + ECC_AGGR_EN_CLR), ==, 0x2);
        qtest_writel(qts, b + ECC_AGGR_ST_SET, 0x1);
        qtest_writel(qts, b + ECC_AGGR_ST_SET, 0x5);
        g_assert_cmphex(qtest_readl(qts, b + ECC_AGGR_ST_SET), ==, 0x6);
        qtest_writel(qts, b + ECC_AGGR_ST_CLR, 0x4);
        g_assert_cmphex(qtest_readl(qts, b + ECC_AGGR_ST_CLR), ==, 0x2);
    }
    qtest_quit(qts);
}

/*
 * McASP0 through PDMA_MCASP_G0 (TRM SPRUJ52E Tables 10-216/10-217): Tx
 * channel 0 (thread 0xc400) writes McASP0's DATA port 0x02B08000 on its
 * AXEVT, Rx channel 0 (thread 0x4400) reads it on AREVT. McASP0 in
 * loopback (serializer 0 transmits to serializer 1, 2-slot frames of 32
 * bits at a 1.024 MHz bit clock: 31.25 us a slot), set up as TI's Linux
 * davinci-mcasp does (DMA first, then FIFO enable, clocks, XSRCLR, state
 * machines, frame sync). 32 words from memory go out through the tchan,
 * the PDMA, the Write FIFO (or none) and serializer 0, come back through
 * serializer 1, the Read FIFO (or none), the PDMA and the rchan, in
 * order. With the AFIFO each request is WNUMEVT = RNUMEVT = 4 words (the
 * static TR's Y), without it one word a slot (Y 1).
 */
#define MCASP0              0x02b00000ULL
#define MCASP_TCH           TCH
#define MCASP_RCH           RCH
#define MCASP_TCHANRT       (0x35000000ULL + MCASP_TCH * 0x1000)
#define MCASP_RCHANRT       (0x34000000ULL + MCASP_RCH * 0x1000)
#define MCASP_SLOT_NS       31250
#define MCASP_WORDS         32

static void mcasp_wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, MCASP0 + off, v);
}

static void mcasp_loop(bool fifo, uint32_t burst)
{
    QTestState *qts = start();
    uint32_t y = fifo ? 4 : 1;
    uint8_t out[MCASP_WORDS * 4], got[MCASP_WORDS * 4 + 4];

    /* the tchan: split TR, its submit ring and completion queue */
    g_assert_true(ring_cfg(qts, MCASP_TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, MCASP_TCH, TXCQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + MCASP_TCH, 0xc400));
    qtest_writel(qts, MCASP_TCHANRT + RT_PEER0, burst | STATIC_XY(3, y));
    qtest_writel(qts, MCASP_TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, MCASP_TCHANRT + RT_PEER_RT_EN, PEER_EN);
    /* the rchan: TR mode, its flow's free queue and receive queue */
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0xb000));
    g_assert_true(rx_tr_ch_cfg(qts, MCASP_RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, MCASP_RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4400, 0x9000 + MCASP_RCH));
    qtest_writel(qts, MCASP_RCHANRT + RT_PEER0, burst | STATIC_XY(3, y));
    qtest_writel(qts, MCASP_RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, MCASP_RCHANRT + RT_PEER_RT_EN, PEER_EN);

    pattern(out, sizeof(out), 0x5a);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC, 1, SRC, sizeof(out), TXCQ);
    qtest_writeq(qts, RING_FIFO(MCASP_TCH) + 0x200 + 0x1f8, DESC);
    trpd_write(qts, DESC + 0x400, 1, BUF, sizeof(out), RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);
    qtest_clock_step(qts, 1000);

    /* McASP0: serializer 0 TX, 1 RX, loopback ORD 1, I2S-like frames */
    mcasp_wr(qts, 0x180, 0x1);              /* SRCTL0 */
    mcasp_wr(qts, 0x184, 0x2);              /* SRCTL1 */
    mcasp_wr(qts, 0x04c, 0x7);              /* DLBCTL */
    mcasp_wr(qts, 0x0b0, 0x20);             /* ACLKXCTL: CLKXM, ASYNC 0 */
    mcasp_wr(qts, 0x0b4, 0x8000 | 23);      /* AHCLKXCTL: /24 */
    mcasp_wr(qts, 0x0ac, (2 << 7) | 0x2);   /* AFSXCTL: XMOD 2, FSXM */
    mcasp_wr(qts, 0x06c, (2 << 7) | 0x2);   /* AFSRCTL */
    mcasp_wr(qts, 0x0b8, 0x3);              /* XTDM */
    mcasp_wr(qts, 0x078, 0x3);              /* RTDM */
    mcasp_wr(qts, 0x0a8, 0x80f0);           /* XFMT: 32-bit, MSB first */
    mcasp_wr(qts, 0x068, 0x80f0);           /* RFMT */
    mcasp_wr(qts, 0x0a4, 0xffffffff);       /* XMASK */
    mcasp_wr(qts, 0x064, 0xffffffff);       /* RMASK */
    if (fifo) {
        mcasp_wr(qts, 0x1000, (1 << 16) | (4 << 8) | 1);   /* WFIFOCTL */
        mcasp_wr(qts, 0x1008, (1 << 16) | (4 << 8) | 1);   /* RFIFOCTL */
        qtest_clock_step(qts, 1000);
        /* the Write FIFO's first request: 4 words came */
        g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x1004), >=, 4);
    }
    mcasp_wr(qts, 0x0a0, 0x300);            /* XGBLCTL: clocks */
    mcasp_wr(qts, 0x060, 0x7);              /* RGBLCTL: clocks, RSRCLR */
    mcasp_wr(qts, 0x0a0, 0x700);            /* XSRCLR */
    qtest_clock_step(qts, 1000);
    /* serializer 0 has its first word: XDATA cleared */
    g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x0c0) & 0x20, ==, 0);
    mcasp_wr(qts, 0x060, 0xf);              /* RSMRST */
    mcasp_wr(qts, 0x0a0, 0xf00);            /* XSMRST */
    mcasp_wr(qts, 0x0a0, 0x1f00);           /* XFRST */
    for (int i = 0; i < MCASP_WORDS + 8; i++) {
        qtest_clock_step(qts, MCASP_SLOT_NS);
    }

    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(out), out, sizeof(out));
    g_assert_cmphex(got[sizeof(out)], ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MCASP_TCHANRT + RT_BCNT), ==,
                     sizeof(out));
    g_assert_cmpuint(qtest_readl(qts, MCASP_RCHANRT + RT_BCNT), ==,
                     sizeof(out));
    /* both descriptors back in their completion queues */
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    /* no DMA error either way; the stream underran once the data ended */
    g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x0c0) & 0x81, ==, 0x01);
    g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x080) & 0x80, ==, 0);
    qtest_quit(qts);
}

static void test_mcasp_afifo(void)
{
    mcasp_loop(true, 0);
}

static void test_mcasp_direct(void)
{
    mcasp_loop(false, 0);
}

/*
 * PDMA6 (PDMA_MCASP_G0, TRM 10.3.1.1.1.6): read and write bursts of up to
 * 64 bytes. The same McASP0 AFIFO loop with BURST set in both static TRs
 * (10.3.1.2.4.4.1.1): each event's 4 samples go to and come from the DATA
 * port as one burst of 32-bit data phases at incrementing addresses
 * (02B08000h + 4 k, every offset of the 4 KiB window being the one port),
 * and every word arrives in order both ways.
 */
static void test_mcasp_afifo_burst(void)
{
    mcasp_loop(true, STATIC_BURST);
}

/*
 * The thread registers through the MAIN NAVSS PSI-L configuration proxy
 * (TRM 10.2.8: CMDB 0x104 byte enables 31:28 and word, WDATA 0x108, CMDA
 * 0x100 GO 31, READ 30, TIMEOUT 29 and thread, RDATA 0x140); the model
 * completes a command at once.
 */
#define PSILCFG             0x31f78000ULL

static void psilcfg_wr(QTestState *qts, uint32_t thread, uint32_t word,
                       uint32_t v)
{
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | word);
    qtest_writel(qts, PSILCFG + 0x108, v);
    qtest_writel(qts, PSILCFG + 0x100, (1U << 31) | thread);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100), ==, thread);
}

static uint32_t psilcfg_rd(QTestState *qts, uint32_t thread, uint32_t word)
{
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | word);
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | thread);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100), ==,
                    (1U << 30) | thread);
    return qtest_readl(qts, PSILCFG + 0x140);
}

/*
 * Channel reset (TRM 10.3.1.2.4.7, 10.3.1.2.5.6): clearing a thread's
 * global ENABLE (PSI-L word 0x2) resets the whole channel, "including TR
 * and pairing registers": STATIC_TR (0x400), BYTE_COUNT (0x404) and
 * RT_ENABLE (0x408) read 0, the destination's held data is gone, and
 * RT_ENABLE.ENABLE cannot be set while the global enable is 0. The
 * pairing words 0x0/0x1 (held by the UDMAP): ti-k3-pdma/chan-reset-pairing.
 */
static void test_chan_reset(void)
{
    QTestState *qts = start();
    uint8_t in[8], out[16], got[24];
    int n = 0;

    uart_up(qts);

    /* source thread: one request of Y 4 moved */
    rx_setup(qts, 0, 4, PEER_EN);
    trpd_write(qts, DESC, 1, BUF, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    pattern(in, sizeof(in), 0x51);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x2), ==, 0x80000000);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x400), ==, STATIC_XY(0, 4));
    g_assert_cmpuint(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 4);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408) & PEER_EN, ==,
                    PEER_EN);

    psilcfg_wr(qts, SRC_THREAD, 0x2, 0);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x2), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x400), ==, 0);
    g_assert_cmpuint(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408) &
                    (PEER_EN | PEER_TDOWN | PEER_PAUSE), ==, 0);
    psilcfg_wr(qts, SRC_THREAD, 0x408, PEER_EN);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408) & PEER_EN, ==, 0);
    /* a request is not served */
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    qtest_quit(qts);

    /* destination thread: 16 bytes held, one request of Y 8 written */
    qts = start();
    uart_up(qts);
    tx_setup(qts, 8);
    pattern(out, sizeof(out), 0x61);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 1, SRC, 16, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);
    g_assert_cmpmem(got, 8, out, 8);
    g_assert_cmphex(psilcfg_rd(qts, DST_THREAD, 0x400), ==, STATIC_XY(0, 8));
    g_assert_cmpuint(psilcfg_rd(qts, DST_THREAD, 0x404), ==, 8);

    psilcfg_wr(qts, DST_THREAD, 0x2, 0);
    g_assert_cmphex(psilcfg_rd(qts, DST_THREAD, 0x400), ==, 0);
    g_assert_cmpuint(psilcfg_rd(qts, DST_THREAD, 0x404), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, DST_THREAD, 0x408) &
                    (PEER_EN | PEER_TDOWN | PEER_PAUSE | PEER_FLUSH), ==, 0);
    /* the 8 bytes held are gone: a request writes nothing */
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);
    qtest_quit(qts);
}

/*
 * Rx channel reset, the pairing words (TRM 10.3.1.2.5.6: the one-to-zero
 * transition of ENABLE "fully resets the channel ... including TR and
 * pairing registers"; Tables 10-160/162: PEER_THREAD_ID and PEER_CREDIT
 * reset 0h). After RM_PSIL_PAIR word 0x0 names the rchan's thread; once
 * word 0x2 is cleared, 0x0 and 0x1 read 0 and setting ENABLE again does
 * not link the thread back: a request reads nothing from the UART until
 * the thread is paired again. The reset is local: "it does not reset the
 * paired-DMA peer", so the rchan's own PSI-L thread keeps its global
 * enable and the rchan stays enabled (RT_CTL EN).
 */
static void test_chan_reset_pairing(void)
{
    QTestState *qts = start();
    uint8_t in[8], got[4];
    uint32_t peer_en;

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);
    trpd_write(qts, DESC, 1, BUF, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x0) & 0xffff, ==,
                    0x9000 + RCH);
    pattern(in, sizeof(in), 0x35);
    uart_loop_in(qts, in, sizeof(in));
    peer_en = psilcfg_rd(qts, 0x9000 + RCH, 0x2);

    psilcfg_wr(qts, SRC_THREAD, 0x2, 0);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x0), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x1), ==, 0);
    /* the paired-DMA peer is not reset */
    g_assert_cmphex(psilcfg_rd(qts, 0x9000 + RCH, 0x2), ==, peer_en);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_CTL) & RT_CTL_EN, ==,
                    RT_CTL_EN);

    /* enabled again, unpaired: the request is not served */
    psilcfg_wr(qts, SRC_THREAD, 0x2, 0x80000000);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x0), ==, 0);
    psilcfg_wr(qts, SRC_THREAD, 0x400, STATIC_XY(0, 4));
    psilcfg_wr(qts, SRC_THREAD, 0x408, PEER_EN);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    /* RT_ENABLE.ENABLE off: an event counted meanwhile is dropped */
    psilcfg_wr(qts, SRC_THREAD, 0x408, 0);

    /* paired again (the firmware's RM_PSIL_PAIR): served */
    g_assert_true(psil(qts, PSIL_PAIR, SRC_THREAD, 0x9000 + RCH));
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x0) & 0xffff, ==,
                    0x9000 + RCH);
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(0, 4));
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, 4, in, 4);
    qtest_quit(qts);
}

/*
 * Rx teardown (TRM 10.3.1.2.5.5), as TI's Linux udma_stop() asks it for
 * DEV_TO_MEM: PEER_RT_EN (the thread's RT_ENABLE) = ENABLE | TDOWN. The
 * event in service is finished (here: served whole before the write),
 * then the PDMA clears ENABLE and TDOWN stays set; later requests read
 * nothing from the peripheral.
 */
static void test_rx_teardown(void)
{
    QTestState *qts = start();
    uint8_t in[12], got[4];

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);
    trpd_write(qts, DESC, 1, BUF, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    pattern(in, sizeof(in), 0x71);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, 4, in, 4);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_TDOWN);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER_RT_EN) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    qtest_quit(qts);
}

/*
 * Tx non-synchronised teardown (TRM 10.3.1.2.4.6): clearing RT_ENABLE's
 * ENABLE directly (PEER_RT_EN = 0) stops the channel at once and drops
 * what it holds ("When disabled, it discards all held data", Table
 * 10-206): no write on a later request, nor after ENABLE is set again.
 */
static void test_tx_disable(void)
{
    QTestState *qts = start();
    uint8_t out[32], got[40];
    int n = 0;

    uart_up(qts);
    tx_setup(qts, 8);
    pattern(out, sizeof(out), 0x23);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 1, SRC, 32, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);

    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, 0);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER_RT_EN) & PEER_EN, ==,
                    0);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);

    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 8);
    g_assert_cmpmem(got, 8, out, 8);
    qtest_quit(qts);
}

/*
 * ---- PDMA behaviours no case showed ----
 *
 * A configuration proxy access that may time out: false with CMDA.TOUT
 * (bit 29), as for a thread no PSI-L endpoint answers.
 */
static bool psilcfg_try(QTestState *qts, uint32_t thread, uint32_t word)
{
    uint32_t a;

    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | word);
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | thread);
    for (int i = 0; i < 100 && (qtest_readl(qts, PSILCFG + 0x100) >> 31);
         i++) {
        qtest_clock_step(qts, 10000);
    }
    a = qtest_readl(qts, PSILCFG + 0x100);
    g_assert_cmphex(a >> 31, ==, 0);
    return !(a & (1U << 29));
}

/*
 * TRM 10.3.1.1.1.1-11, 10.3.2, Tables 10-141, 10-207..10-227:
 * the channel counts, Tx (destination thread, 0x8000 set) / Rx (source
 * thread): PDMA_MCASP_G0 5/5 (TI Linux; HW-VERIFY at j784s4_pdma[] in
 * hw/arm/ti-j784s4.c), PDMA_SPI_G0/G1 16/16, PDMA_USART_G0/G1 2/2, G2
 * 6/6, PDMA_MCAN 54/54, MCU_PDMA_MISC_G0 7/7, G1 8/8, G2 4/4,
 * MCU_PDMA_ADC 0/4: the first and the last thread answer, the one after
 * the last does not (where no other PDMA follows).
 */
static void test_channel_counts(void)
{
    static const struct {
        uint32_t first, ntx, nrx;
        bool gap_after;
    } p[] = {
        { 0x4400,  5,  5, true },       /* PDMA_MCASP_G0 */
        { 0x4600, 16, 16, true },       /* PDMA_SPI_G0 */
        { 0x4620, 16, 16, true },       /* PDMA_SPI_G1 */
        { 0x4700,  2,  2, false },      /* PDMA_USART_G0 (G1 follows) */
        { 0x4702,  2,  2, false },      /* PDMA_USART_G1 (G2 follows) */
        { 0x4704,  6,  6, false },      /* PDMA_USART_G2 (MCAN follows) */
        { 0x470a, 54, 54, true },       /* PDMA_MCAN */
        { 0x7100,  7,  7, true },       /* MCU_PDMA_MISC_G0 */
        { 0x7200,  8,  8, true },       /* MCU_PDMA_MISC_G1 */
        { 0x7300,  4,  4, true },       /* MCU_PDMA_MISC_G2 */
        { 0x7400,  0,  4, true },       /* MCU_PDMA_ADC */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(p); i++) {
        uint32_t rx = p[i].first, tx = p[i].first | 0x8000;

        g_test_message("PDMA threads 0x%04x: %u Tx, %u Rx", rx, p[i].ntx,
                       p[i].nrx);
        g_assert_true(psilcfg_try(qts, rx, 0x2));
        g_assert_true(psilcfg_try(qts, rx + p[i].nrx - 1, 0x2));
        if (p[i].ntx) {
            g_assert_true(psilcfg_try(qts, tx, 0x2));
            g_assert_true(psilcfg_try(qts, tx + p[i].ntx - 1, 0x2));
        } else {
            g_assert_false(psilcfg_try(qts, tx, 0x2));
        }
        if (p[i].gap_after) {
            g_assert_false(psilcfg_try(qts, rx + p[i].nrx, 0x2));
            g_assert_false(psilcfg_try(qts, tx + MAX(p[i].ntx, 1), 0x2));
        }
    }
    qtest_quit(qts);
}

/*
 * Tables 10-182, 10-206: RT_ENABLE.IDLE is read-only and "can
 * only become set if PAUSE is set or ENABLE is cleared": a source thread
 * globally enabled reads IDLE while disabled and while paused, not while
 * it runs; writing the bit changes nothing. With the global ENABLE 0 (the
 * reset state) it reads 0 (HW-VERIFY at pdma_rt_enable_read()).
 */
static void test_idle(void)
{
    QTestState *qts = start();

    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408), ==, 0);
    psilcfg_wr(qts, SRC_THREAD, 0x2, 0x80000000);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408), ==, 1U << 1);
    psilcfg_wr(qts, SRC_THREAD, 0x408, PEER_EN | (1U << 1));
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408), ==, PEER_EN);
    psilcfg_wr(qts, SRC_THREAD, 0x408, PEER_EN | PEER_PAUSE);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408), ==,
                    PEER_EN | PEER_PAUSE | (1U << 1));
    psilcfg_wr(qts, SRC_THREAD, 0x408, 0);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408), ==, 1U << 1);
    qtest_quit(qts);
}

/*
 * Tables 10-174, 10-198: BYTE_COUNT counts the bytes moved,
 * a write decrements it by the value written, it wraps (HW-VERIFY at
 * the model's BYTE_COUNT: below 0 modulo 2^32), a channel reset (global
 * ENABLE 1 -> 0) clears it.
 */
static void test_byte_count(void)
{
    QTestState *qts = start();
    uint8_t in[8];

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    pattern(in, sizeof(in), 0x11);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 4);
    psilcfg_wr(qts, SRC_THREAD, 0x404, 3);
    g_assert_cmpuint(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 1);
    psilcfg_wr(qts, SRC_THREAD, 0x404, 6);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 0xfffffffb);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 0xffffffff);
    psilcfg_wr(qts, SRC_THREAD, 0x2, 0);
    g_assert_cmpuint(psilcfg_rd(qts, SRC_THREAD, 0x404), ==, 0);
    qtest_quit(qts);
}

/*
 * Tables 10-166, 10-192: static TR X codes 0-4 are elements of
 * 8, 16, 24, 32 and 64 bits; 5-7 are reserved. On PDMA_SPI_G0 channel 0
 * (as rx-edge) one request with Y 2 moves 2, 4, 6, 8, 16 bytes; with X 5
 * the request moves nothing (logged as a guest error).
 */
static void test_x_codes(void)
{
    static const uint32_t bytes[] = { 1, 2, 3, 4, 8 };
    QTestState *qts = start();
    uint32_t total = 0;

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);

    for (uint32_t x = 0; x < 5; x++) {
        qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(x, 2));
        spi_req(qts, 1);
        spi_req(qts, 0);
        total += 2 * bytes[x];
        g_assert_cmpuint(rx_bcnt(qts), ==, total);
    }
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(5, 2));
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER0), ==, STATIC_XY(5, 2));
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(rx_bcnt(qts), ==, total);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, total);
    qtest_quit(qts);
}

/*
 * Table 10-213: MCU ADC1's FIFO0 request is a Level trigger:
 * MCU_PDMA_ADC channel 2 (thread 0x7402, ADC1 FIFO0 0x40218100) runs
 * burst after burst while the line is high (here until its 16-byte TR is
 * full and then until the channel's 128-byte Rx FIFO is full, TRM
 * 10.3.1.1.1.4: 16 + 128 bytes read), and nothing more once it is low.
 * The line is driven by the test; the ADC is idle.
 */
static void test_adc_level(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7402, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(3, 1));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    trpd_write(qts, DESC, 1, BUF, 16, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);

    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 2, 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 16);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 16 + 128);

    /* low: the held bytes go to the next TR, nothing more is read */
    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 2, 0);
    trpd_write(qts, DESC + 0x400, 1, BUF + 0x100, 16, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 32);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 16 + 128);
    qtest_quit(qts);
}

/*
 * TRM 10.3.1.2.1.4: all source threads share the Rx PSI-L interface by
 * round-robin arbitration. MCU_PDMA_ADC channels 2 and 3 (ADC1 FIFO0 and
 * FIFO1, both Level triggers, Table 10-213) are raised one after the
 * other. Channel 2's rchan has a TR that never fills (ICNT0 0xfffc,
 * ICNT1 0xffff, DIM1 0: about 4 GiB into one 64 KiB buffer, away from
 * the rings and descriptors), so its line asks
 * for burst after burst; channel 3, raised second, still gets its turns:
 * its 16-byte TR fills and completes while channel 2 keeps going. In
 * channel order with no rotation it would wait for channel 2 forever.
 */
#define RCH_B               (RCH + 1)
#define RCHANRT_B           (0x34000000ULL + RCH_B * 0x1000)
#define FDQ_B               881
#define RXQ_B               882

static void test_rx_round_robin(void)
{
    QTestState *qts = start();
    uint64_t tr = DESC + 0x800 + 64;
    uint32_t a = 0;
    int n;

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(ring_cfg(qts, FDQ_B, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, RXQ_B, DMA_MEM + 0xb000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH_B, RXQ_B));
    g_assert_true(rx_flow_cfg(qts, RCH_B, RXQ_B, FDQ_B));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7402, 0x9000 + RCH));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7403, 0x9000 + RCH_B));

    /* channel 2: one TR that never fills */
    trpd_write(qts, DESC + 0x800, 1, DMA_MEM + 0x100000, 4, RXQ);
    qtest_writew(qts, tr + 4, 0xfffc);
    qtest_writew(qts, tr + 6, 0xffff);
    qtest_writel(qts, tr + 16, 0);
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(3, 1));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x800);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);

    /* channel 3: a 16-byte TR */
    trpd_write(qts, DESC, 1, BUF, 16, RXQ_B);
    qtest_writel(qts, RCHANRT_B + RT_PEER0, STATIC_XY(3, 1));
    qtest_writel(qts, RCHANRT_B + RT_CTL, RT_CTL_EN);
    qtest_writeq(qts, RING_FIFO(FDQ_B) + 0x200 + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT_B + RT_PEER_RT_EN, PEER_EN);

    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 2, 1);
    qtest_clock_step(qts, 1000);
    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 3, 1);
    for (n = 0; n < 1000; n++) {
        qtest_clock_step(qts, 1000);
        if (qtest_readl(qts, RING_RT(RXQ_B) + RING_OCC) == 1) {
            break;
        }
    }
    g_assert_cmpuint(qtest_readl(qts, RCHANRT_B + RT_BCNT), ==, 16);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ_B) + RING_OCC), ==, 1);
    /* channel 2 ran all along and runs on: its TR is still open */
    a = rx_bcnt(qts);
    g_assert_cmpuint(a, >, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(rx_bcnt(qts), >, a);

    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 2, 0);
    qtest_set_irq_in(qts, ADC_PDMA_PATH, "dma-req", 3, 0);
    qtest_clock_step(qts, 1000);
    qtest_quit(qts);
}

/*
 * 10.3.1.2.4.3.3: a destination thread whose RT_ENABLE.ENABLE
 * is clear drops what its tchan sends but returns the credits: the tchan
 * still moves its whole TR (BCNT, the descriptor completes) and nothing
 * reaches the UART on a request. (The source side, a disabled thread
 * ignoring requests, is rx-edge's first step.)
 */
static void test_tx_disabled_drops(void)
{
    QTestState *qts = start();
    uint8_t out[192], got[8];

    uart_up(qts);
    tx_setup(qts, 8);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, 0);
    pattern(out, sizeof(out), 0x45);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 2, SRC, 96, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 192);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);
    pulse(qts, "dma-req-tx");
    g_assert_cmpint(uart_drain(qts, got, sizeof(got)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 0);
    qtest_quit(qts);
}

/*
 * Table 10-206: FLUSH "will also override 'pause'": a paused
 * destination thread holding 96 bytes with a second TR waiting; FLUSH set
 * with PAUSE still set drops them and the tchan's whole 192 bytes go
 * through (dropped); a request writes nothing to the UART.
 */
static void test_flush_over_pause(void)
{
    QTestState *qts = start();
    uint8_t out[192], got[8];

    uart_up(qts);
    tx_setup(qts, 8);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    pattern(out, sizeof(out), 0x56);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 2, SRC, 96, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 96);

    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN,
                 PEER_EN | PEER_PAUSE | PEER_FLUSH);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 192);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);
    pulse(qts, "dma-req-tx");
    g_assert_cmpint(uart_drain(qts, got, sizeof(got)), ==, 0);
    qtest_quit(qts);
}

/*
 * Table 10-182 PAUSE: "Pause will not stop teardown from
 * completing": a paused source thread torn down by its rchan
 * (PEER_RT_EN = ENABLE | PAUSE | TDOWN) clears ENABLE, TDOWN stays.
 */
static void test_rx_pause_teardown(void)
{
    QTestState *qts = start();

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN | PEER_PAUSE);
    trpd_write(qts, DESC, 1, BUF, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN,
                 PEER_EN | PEER_PAUSE | PEER_TDOWN);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    qtest_quit(qts);
}

/*
 * Table 10-182 ENABLE: a source thread with ENABLE cleared
 * without a teardown ignores requests, keeps its credit handshake with the
 * rchan and does not close the open packet: Z 3 per packet, one FIFO
 * operation done (DEBUG_1 Z 1); disabled, a request reads nothing and
 * the packet stays open (Z 1, TDOWN 0); enabled again, the next request
 * goes on into the same TR and the same packet (Z 2).
 */
static void test_rx_disable_open_packet(void)
{
    QTestState *qts = start();
    uint8_t in[12], got[8];

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);
    qtest_writel(qts, RCHANRT + RT_PEER1, 3);
    trpd_write(qts, DESC, 1, BUF, 12, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    pattern(in, sizeof(in), 0x67);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER2), ==, 1U << 16);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, 0);
    qtest_clock_step(qts, 100000);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER2), ==, 1U << 16);
    g_assert_cmphex(psilcfg_rd(qts, SRC_THREAD, 0x408) &
                    (PEER_EN | PEER_TDOWN), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 0);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 4);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER2), ==, 2U << 16);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, 8, in, 8);
    qtest_quit(qts);
}

/*
 * Tables 10-166, 10-192: an MCAN mode Y below 16 is taken as
 * 16 and one above 72 as 72. MCAN0 stays in its reset (INIT) state, so
 * no Tx event gives the buffer back and the PDMA stops after its first
 * fragment: BYTE_COUNT (PEER4) is that fragment's size, 16 for Y 8 of a
 * 24-byte packet and 72 for Y FFFh of an 88-byte one.
 */
static void test_mcan_y_clamp(void)
{
    static const struct { uint32_t y, len, first; } c[] = {
        { 8, 24, 16 }, { 0xfff, 88, 72 },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = start_mcan();
        uint8_t pkt[88];

        mcan_tx_setup(qts, c[i].y, PEER_EN);
        pattern(pkt, sizeof(pkt), 0x21);
        stl_le_p(pkt, M_STD(5));
        stl_le_p(pkt + 4, M_DLC(8));
        qtest_memwrite(qts, SRC, pkt, c[i].len);
        trpd_write(qts, DESC, 1, SRC, c[i].len, TXCQ);
        qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
        qtest_clock_step(qts, 100000);
        g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, c[i].len);
        g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==,
                         c[i].first);
        g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0)), ==, M_STD(5));
        qtest_quit(qts);
    }
}


/*
 * TRM 10.3.1.2.4.4.1.1, Table 10-192: X-Y burst mode on a
 * destination thread: "The VBUSP address will increment throughout the
 * burst", one sample per 32-bit data phase. UART0 TX, X 0, Y 2, BURST: one
 * request writes sample 0 to THR (0x02800000) and sample 1 to the next
 * data phase, IER (0x02800004); without BURST both go to THR. One
 * character loops back, IER holds the second byte.
 */
static void test_tx_burst(void)
{
    QTestState *qts = start();
    uint8_t out[2] = { 0x5a, 0x05 }, got[4];
    int n;

    uart_up(qts);
    tx_setup(qts, 2);
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_BURST | STATIC_XY(0, 2));
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER0), ==,
                    STATIC_BURST | STATIC_XY(0, 2));
    g_assert_cmphex(qtest_readl(qts, UART + IER) & 0xff, ==, 0);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 1, SRC, 2, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 2);

    pulse(qts, "dma-req-tx");
    n = uart_drain(qts, got, sizeof(got));
    g_assert_cmpint(n, ==, 1);
    g_assert_cmphex(got[0], ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, UART + IER) & 0xff, ==, 0x05);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 2);
    qtest_quit(qts);
}

/*
 * Table 10-172: a source thread's DEBUG_2 (PEER3). INEVENT (31)
 * is set while the PDMA is "in the middle of processing a FIFO event":
 * UART0 RX X 0 Y 4 with no TR descriptor, one request takes 4 bytes and
 * holds them; SPACE (28) and XSPACE (27) stay set, 124 of the channel's
 * 128 FIFO bytes free (ti-k3-pdma/rx-fifo-full shows them clear). With a
 * descriptor the held bytes go to the rchan: INEVENT clears.
 */
#define DBG2_INEVENT        (1U << 31)
#define DBG2_SPACE          (1U << 28)
#define DBG2_XSPACE         (1U << 27)
#define DBG2_BUFFER         (1U << 26)

static void test_rx_inevent(void)
{
    QTestState *qts = start();
    uint8_t in[8];

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);
    pattern(in, sizeof(in), 0x61);
    uart_loop_in(qts, in, sizeof(in));
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER3) &
                    (DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE), ==,
                    DBG2_SPACE | DBG2_XSPACE);

    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 4);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER3) &
                    (DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE), ==,
                    DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE);

    trpd_write(qts, DESC, 1, BUF, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 4);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER3) &
                    (DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE), ==,
                    DBG2_SPACE | DBG2_XSPACE);
    qtest_quit(qts);
}

/*
 * The source channel's FIFO, "8 x 128-bit data FIFO per source channel"
 * (TRM 10.3.1.1.1.7, PDMA9; 10.3.1.2.1.4 the Rx buffers' fill decides when
 * reads backfill them; 10.3.1.2.5.3.1 reads go "as quickly as possible
 * given availability of data in the Rx channelized FIFO"). McSPI0
 * channel 0's source thread 0x4600 (edge requests, as rx-edge), X 3
 * (4-byte elements), Y 8 (32 bytes an event), no TR descriptor: four
 * events fill the 128 bytes (BYTE_COUNT, PEER4); DEBUG_2 (Table 10-172)
 * then has INEVENT set and SPACE ("a non-zero amount of internal FIFO
 * space") and XSPACE ("enough ... to start servicing a peripheral DMA
 * event") clear; a fifth event stays counted (EVENTCNT 1), nothing read.
 * A 256-byte TR takes the 128 bytes, then the fifth event's 32.
 */
static void rx_spi_setup(QTestState *qts, uint32_t y)
{
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x4600, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(3, y));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
}

static void test_rx_fifo_full(void)
{
    QTestState *qts = start();
    uint32_t d2;

    rx_spi_setup(qts, 8);
    for (int i = 1; i <= 4; i++) {
        spi_req(qts, 1);
        spi_req(qts, 0);
        g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 32 * i);
        d2 = qtest_readl(qts, RCHANRT + RT_PEER3);
        g_assert_cmphex(d2 & (DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE), ==,
                        i < 4 ? DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE :
                        DBG2_INEVENT);
    }
    g_assert_cmpuint(rx_bcnt(qts), ==, 0);

    /* full: a fifth event is counted, not served */
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 128);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 1);

    /* a descriptor: the FIFO drains, the counted event is served */
    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 160);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 160);
    d2 = qtest_readl(qts, RCHANRT + RT_PEER3);
    g_assert_cmphex(d2 & (DBG2_INEVENT | DBG2_SPACE | DBG2_XSPACE), ==,
                    DBG2_SPACE | DBG2_XSPACE);
    g_assert_cmpuint(EVENTCNT(d2), ==, 0);
    qtest_quit(qts);
}

/*
 * An event larger than the FIFO: Y 40 of 4 bytes (160 bytes), no TR
 * descriptor. The event starts on the empty FIFO and its elements are
 * read while there is room: 32 of them (128 bytes); DEBUG_1 (PEER2,
 * Table 10-170) Y "the number of X sized samples yet to be read from the
 * peripheral for the DMA event being serviced" reads 8, Z 0. With a
 * 256-byte TR the rest is read: 160 bytes, Y 0, Z 1 (one FIFO operation
 * complete).
 */
static void test_rx_fifo_event_split(void)
{
    QTestState *qts = start();

    rx_spi_setup(qts, 40);
    spi_req(qts, 1);
    spi_req(qts, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 128);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER2), ==, 8);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER3) &
                    (DBG2_INEVENT | DBG2_SPACE), ==, DBG2_INEVENT);

    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_bcnt(qts), ==, 160);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 160);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER2), ==, 1U << 16);
    qtest_quit(qts);
}

/*
 * The line ends kept in the FIFO: as rx-eol (STATIC_TR_Z EOL, Z 1, Y 4
 * one-byte elements; a TR of 8-byte lines, CSF EOL 1, ICNT1 2), but both
 * requests come before the descriptor: the 8 bytes wait in the channel's
 * FIFO with an EOL after each 4, and the TR then gets two short lines,
 * exactly as when it was there first.
 */
static void test_rx_fifo_eol(void)
{
    QTestState *qts = start();
    uint8_t in[8], got[16], ee[4];

    uart_up(qts);
    rx_setup(qts, 0, 4, PEER_EN);
    qtest_writel(qts, RCHANRT + RT_PEER1, STATIC_Z_EOL | 1);
    qtest_memset(qts, BUF, 0xee, 16);
    pattern(in, sizeof(in), 0x71);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    pulse(qts, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);

    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writel(qts, DESC + 64, 1 | (1U << 28));   /* type 1, EOL 1 */
    qtest_writew(qts, DESC + 64 + 6, 2);            /* ICNT1 2 */
    qtest_writel(qts, DESC + 64 + 16, 8);           /* DIM1 8 */
    qtest_writel(qts, DESC + 128, 0xffffffff);      /* its response */
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    qtest_memread(qts, BUF, got, 16);
    memset(ee, 0xee, sizeof(ee));
    g_assert_cmpmem(got, 4, in, 4);
    g_assert_cmpmem(got + 4, 4, ee, 4);
    g_assert_cmpmem(got + 8, 4, in + 4, 4);
    g_assert_cmpmem(got + 12, 4, ee, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0x25);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    qtest_quit(qts);
}

/*
 * Table 10-172: DEBUG_2 BUFFER (26), "the current RX buffer
 * (0/1) for the current MCAN receive operation". MCAN1's filters put ID 6
 * in Rx Buffer 1 (event code 3) and ID 5 in Rx Buffer 0 (code 2). The Rx
 * channel paused: after ID 6 BUFFER reads 1 (EVENTCNT 1); after ID 5 too,
 * buffer 1's operation still the current one (EVENTCNT 2). Unpaused, both
 * are served (Z 2: one 24-byte packet, buffer 1 first) and BUFFER reads 0.
 */
static void test_mcan_rx_buffer(void)
{
    QTestState *qts = start_mcan();
    const uint32_t sf[] = { M_SF_RXB(6, 3, 1), M_SF_RXB(5, 2, 0) };
    uint8_t got[24];
    uint32_t d2;

    mcan_up(qts, 0, NULL, 0);
    mcan_up(qts, 1, sf, 2);
    mcan_rx_setup(qts, 16, 2, PEER_EN | PEER_PAUSE);
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC + 0x400, 1, BUF, 24, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER3) & DBG2_BUFFER, ==,
                    0);

    mcan_send(qts, 0, 6, 0x66666666);
    d2 = qtest_readl(qts, RCHANRT + RT_PEER3);
    g_assert_cmpuint(EVENTCNT(d2), ==, 1);
    g_assert_cmphex(d2 & DBG2_BUFFER, ==, DBG2_BUFFER);
    mcan_send(qts, 1, 5, 0x55555555);
    d2 = qtest_readl(qts, RCHANRT + RT_PEER3);
    g_assert_cmpuint(EVENTCNT(d2), ==, 2);
    g_assert_cmphex(d2 & DBG2_BUFFER, ==, DBG2_BUFFER);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    qtest_clock_step(qts, 100000);
    d2 = qtest_readl(qts, RCHANRT + RT_PEER3);
    g_assert_cmpuint(EVENTCNT(d2), ==, 0);
    g_assert_cmphex(d2 & DBG2_BUFFER, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 24);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(6));
    g_assert_cmphex((uint32_t)ldl_le_p(got + 8), ==, 0x66666666);
    g_assert_cmphex((uint32_t)ldl_le_p(got + 16), ==, 0x55555555);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ti-k3-pdma/psil-pair", test_psil_pair);
    qtest_add_func("ti-k3-pdma/mcu-adc-psil-pair", test_mcu_adc_psil_pair);
    qtest_add_func("ti-k3-pdma/rx-xy", test_rx_xy);
    qtest_add_func("ti-k3-pdma/rx-edge", test_rx_edge);
    qtest_add_func("ti-k3-pdma/rx-pulse", test_rx_pulse);
    qtest_add_func("ti-k3-pdma/rx-eol", test_rx_eol);
    qtest_add_func("ti-k3-pdma/rx-eol-packet", test_rx_eol_packet);
    qtest_add_func("ti-k3-pdma/rx-eol-packet-pause", test_rx_eol_packet_pause);
    qtest_add_func("ti-k3-pdma/tx-xy", test_tx_xy);
    qtest_add_func("ti-k3-pdma/tx-pause-teardown", test_tx_pause_teardown);
    qtest_add_func("ti-k3-pdma/aasrc-regs", test_aasrc_regs);
    qtest_add_func("ti-k3-pdma/tx-teardown-flush", test_tx_teardown_flush);
    qtest_add_func("ti-k3-pdma/mcan-frame", test_mcan_frame);
    qtest_add_func("ti-k3-pdma/mcan-rx-ping-pong", test_mcan_rx_ping_pong);
    qtest_add_func("ti-k3-pdma/mcspi0-xy", test_mcspi0_xy);
    qtest_add_func("ti-k3-pdma/mcspi0-fifo-twice", test_mcspi0_fifo_twice);
    qtest_add_func("ti-k3-pdma/mcspi-wiring", test_mcspi_wiring);
    qtest_add_func("ti-k3-pdma/mcu-psil-pair", test_mcu_psil_pair);
    qtest_add_func("ti-k3-pdma/mcu-uart-tx-dma", test_mcu_uart_tx_dma);
    qtest_add_func("ti-k3-pdma/mcu-uart-tx-dma-mode-first",
                   test_mcu_uart_tx_dma_mode_first);
    qtest_add_func("ti-k3-pdma/rx-burst", test_rx_burst);
    qtest_add_func("ti-k3-pdma/ecc-aggr", test_ecc_aggr);
    qtest_add_func("ti-k3-pdma/mcasp-afifo", test_mcasp_afifo);
    qtest_add_func("ti-k3-pdma/mcasp-direct", test_mcasp_direct);
    qtest_add_func("ti-k3-pdma/mcasp-afifo-burst", test_mcasp_afifo_burst);
    qtest_add_func("ti-k3-pdma/mcu-mcan-tx", test_mcu_mcan_tx);
    qtest_add_func("ti-k3-pdma/mcu-mcan-rx", test_mcu_mcan_rx);
    qtest_add_func("ti-k3-pdma/mcu-adc-burst", test_mcu_adc_burst);
    qtest_add_func("ti-k3-pdma/chan-reset", test_chan_reset);
    qtest_add_func("ti-k3-pdma/chan-reset-pairing",
                   test_chan_reset_pairing);
    qtest_add_func("ti-k3-pdma/rx-teardown", test_rx_teardown);
    qtest_add_func("ti-k3-pdma/tx-disable", test_tx_disable);
    qtest_add_func("ti-k3-pdma/channel-counts", test_channel_counts);
    qtest_add_func("ti-k3-pdma/idle", test_idle);
    qtest_add_func("ti-k3-pdma/byte-count", test_byte_count);
    qtest_add_func("ti-k3-pdma/x-codes", test_x_codes);
    qtest_add_func("ti-k3-pdma/adc-level", test_adc_level);
    qtest_add_func("ti-k3-pdma/rx-round-robin", test_rx_round_robin);
    qtest_add_func("ti-k3-pdma/tx-disabled-drops",
                   test_tx_disabled_drops);
    qtest_add_func("ti-k3-pdma/flush-over-pause",
                   test_flush_over_pause);
    qtest_add_func("ti-k3-pdma/rx-pause-teardown",
                   test_rx_pause_teardown);
    qtest_add_func("ti-k3-pdma/rx-disable-open-packet",
                   test_rx_disable_open_packet);
    qtest_add_func("ti-k3-pdma/mcan-y-clamp", test_mcan_y_clamp);
    qtest_add_func("ti-k3-pdma/tx-burst", test_tx_burst);
    qtest_add_func("ti-k3-pdma/rx-inevent", test_rx_inevent);
    qtest_add_func("ti-k3-pdma/mcan-rx-buffer", test_mcan_rx_buffer);
    qtest_add_func("ti-k3-pdma/rx-fifo-full", test_rx_fifo_full);
    qtest_add_func("ti-k3-pdma/rx-fifo-event-split", test_rx_fifo_event_split);
    qtest_add_func("ti-k3-pdma/rx-fifo-eol", test_rx_fifo_eol);
    qtest_add_func("ti-k3-pdma/emususp", test_emususp);
    return g_test_run();
}
