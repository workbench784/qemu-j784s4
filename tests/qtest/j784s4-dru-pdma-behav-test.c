/*
 * QTest: behaviours of TRM SPRUJ52E 10.3 (PDMA) and 10.4.3 (DRU) that
 * ti-k3-pdma-test, ti-k3-navss-test and j784s4-dru-test do not show.
 * PDMA, on the J784S4's PDMAs (hw/dma/ti-k3-pdma.c) driven through a main
 * NAVSS UDMAP channel as TI's Linux does it
 * (k3-udma.c udma_start(), udma_stop()):
 *  - the static TR's X element sizes 0-4 (Tables 10-166 / 10-192);
 *  - a disabled destination thread drops what its tchan sends and returns
 *    the credits (10.3.1.2.4.3.3), and a direct ENABLE clear is a hard
 *    teardown that discards held data and clears the event counts (Table
 *    10-206 ENABLE);
 *  - FLUSH discards, free runs without requests and overrides PAUSE
 *    (Table 10-206 FLUSH, 10.3.1.2.4.6);
 *  - the source thread's teardown: request counts cleared, later requests
 *    ignored, ENABLE cleared with TDOWN kept, the teardown passed to the
 *    rchan, and PAUSE does not stop it (10.3.1.2.5.5, Table 10-182 TDOWN
 *    and PAUSE);
 *  - a source thread's ENABLE cleared without a teardown: requests
 *    ignored, the open transfer not closed (Table 10-182 ENABLE);
 *  - a channel reset (global ENABLE 1 -> 0) clears BYTE_COUNT, not the
 *    peer (10.3.1.2.5.6, Table 10-174);
 *  - MCAN mode Y below 16 is taken as 16 and above 72 as 72 (Tables
 *    10-166 / 10-192).
 * DRU0 (hw/dma/ti-k3-dru.c, 10.4.3.1): a channel is reusable after its
 * teardown, and channels are triggered independently.
 * Expectations come from the TRM text; the channels are those of TRM
 * 10.3.2 (PDMA_USART_G0 channel 0 on MAIN_UART0, PDMA_SPI_G0 channel 0 on
 * McSPI0, PDMA_MCAN channel 0 on MCAN0).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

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
#define NAVSS_DEV           280
#define RINGACC_DEV         315
#define DEV_UDMAP           319

#define UART_PDMA           "/machine/soc/pdma-usart-g0"
#define SPI_PDMA            "/machine/soc/pdma-spi-g0"
#define UART_SRC            0x4700
#define UART_DST            0xc700
#define SPI_SRC             0x4600

#define TCH                 0
#define RCH                 5
#define TCHANRT             (0x35000000ULL + TCH * 0x1000)
#define RCHANRT             (0x34000000ULL + RCH * 0x1000)
#define RT_CTL              0x000
#define RT_CTL_EN           (1U << 31)
#define RT_CTL_TDOWN        (1U << 30)
#define RT_PEER0            0x200
#define RT_PEER3            0x20c
#define RT_PEER4            0x210
#define RT_PEER_RT_EN       0x220
#define RT_BCNT             0x408
#define PEER_EN             (1U << 31)
#define PEER_TDOWN          (1U << 30)
#define PEER_PAUSE          (1U << 29)
#define PEER_FLUSH          (1U << 28)
#define STATIC_XY(x, y)     (((uint32_t)(x) << 24) | (y))
#define EVENTCNT(d2)        (((d2) >> 16) & 0xf)
#define D2_TX_FLUSH         (1U << 30)
#define D2_TX_DATA          (1U << 28)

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

/* the MAIN NAVSS PSI-L configuration proxy (sheet 194) */
#define PSILCFG             0x31f78000ULL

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

static QTestState *boot(const char *args)
{
    QTestState *qts = qtest_init(args);

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static QTestState *start(void)
{
    return boot("-machine j784s4-evm");
}

static bool psil_pair(QTestState *qts, uint32_t src, uint32_t dst)
{
    Msg m = msg(PSIL_PAIR);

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
 * @ntr type 1 TRs of @len bytes each, at @buf + i * @len, returning to
 * @ring.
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

static void ring_push(QTestState *qts, uint16_t ring, uint64_t d)
{
    qtest_writeq(qts, RING_FIFO(ring) + 0x200 + 0x1f8, d);
}

static uint64_t ring_pop(QTestState *qts, uint16_t ring)
{
    return qtest_readq(qts, RING_FIFO(ring) + 0x1f8);
}

static uint32_t ring_occ(QTestState *qts, uint16_t ring)
{
    return qtest_readl(qts, RING_RT(ring) + RING_OCC);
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

/* one rising edge on request input @line 0 of @pdma, the line left low */
static void pulse_on(QTestState *qts, const char *pdma, const char *line)
{
    qtest_set_irq_in(qts, pdma, line, 0, 1);
    qtest_set_irq_in(qts, pdma, line, 0, 0);
    qtest_clock_step(qts, 100000);
}

static void pulse(QTestState *qts, const char *line)
{
    pulse_on(qts, UART_PDMA, line);
}

static void pattern(uint8_t *b, int n, uint8_t seed)
{
    for (int i = 0; i < n; i++) {
        b[i] = (uint8_t)(seed + 13 * i);
    }
}

/* rchan RCH in TR mode paired with source thread @src, static TR @x, @y */
static void rx_setup(QTestState *qts, uint32_t src, uint32_t x, uint32_t y,
                     uint32_t peer)
{
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil_pair(qts, src, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(x, y));
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, peer);
}

/* tchan TCH (split TR) paired with destination thread @dst, X 0, Y @y */
static void tx_setup(QTestState *qts, uint32_t dst, uint32_t y, uint32_t peer)
{
    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0x9000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    g_assert_true(psil_pair(qts, 0x1000 + TCH, dst));
    qtest_writel(qts, TCHANRT + RT_PEER0, STATIC_XY(0, y));
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, peer);
}

/* a PSI-L configuration read / write of a thread through the proxy */
static uint32_t psilcfg_rd(QTestState *qts, uint32_t thread, uint32_t addr)
{
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | addr);
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | thread);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100) & (3U << 29), ==,
                    1U << 30);
    return qtest_readl(qts, PSILCFG + 0x140);
}

static void psilcfg_wr(QTestState *qts, uint32_t thread, uint32_t addr,
                       uint32_t v)
{
    qtest_writel(qts, PSILCFG + 0x108, v);
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | addr);
    qtest_writel(qts, PSILCFG + 0x100, (1U << 31) | thread);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100) & (3U << 29), ==, 0);
}

/*
 * X codes (Tables 10-166 / 10-192: 0-4 are 8, 16, 24, 32 and 64-bit
 * elements, 5-7 reserved and not used here): each request on PDMA_SPI_G0
 * channel 0 (thread 0x4600, McSPI0 channel 0's RX0 0x0210013c, Table
 * 10-218) is Y = 2 reads of X bytes, so the rchan gets 2, 4, 6, 8 and 16
 * bytes. The static TR is changed with the channel disabled (10.3.1.2.5.2:
 * pair, TR, then enable). What McSPI0 returns does not matter; the bytes
 * are counted (rchan RT_BCNT, the thread's BYTE_COUNT through PEER4).
 */
static void test_x_codes(void)
{
    static const uint32_t bytes[5] = { 1, 2, 3, 4, 8 };
    QTestState *qts = start();
    uint32_t total = 0;

    rx_setup(qts, SPI_SRC, 0, 2, 0);
    trpd_write(qts, DESC, 1, BUF, 256, RXQ);
    ring_push(qts, FDQ, DESC);
    for (uint32_t x = 0; x < 5; x++) {
        qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, 0);
        qtest_writel(qts, RCHANRT + RT_PEER0, STATIC_XY(x, 2));
        g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER0), ==,
                        STATIC_XY(x, 2));
        qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
        pulse_on(qts, SPI_PDMA, "dma-req");
        total += 2 * bytes[x];
        g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, total);
        g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, total);
    }
    g_assert_cmpuint(total, ==, 36);
    qtest_quit(qts);
}

/*
 * A disabled destination thread "must drop any data phases which are sent
 * but properly return the credits" (10.3.1.2.4.3.3): with PEER_RT_EN 0
 * the tchan's 32 bytes all go (its descriptor completes) and none reaches
 * the UART, and the enabled channel then holds none of it. Then a hard teardown
 * (Table 10-206 ENABLE: "When disabled, it discards all held data. It
 * clears DMA event counts ... A 'hard teardown' can be performed by
 * directly clearing this bit"): a paused channel holding 32 bytes with two
 * requests counted, ENABLE cleared and set again: nothing held, no request
 * counted, a request writes nothing.
 */
static void test_tx_disabled(void)
{
    QTestState *qts = start();
    uint8_t out[64], got[64];
    int n = 0;

    uart_up(qts);
    tx_setup(qts, UART_DST, 8, 0);
    pattern(out, sizeof(out), 0x21);
    qtest_memwrite(qts, SRC, out, sizeof(out));

    /* disabled: dropped, the credits returned, the descriptor done */
    trpd_write(qts, DESC, 1, SRC, 32, TXCQ);
    ring_push(qts, TCH, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 32);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);
    /* enabled: nothing was kept */
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & D2_TX_DATA, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 0);

    /* paused, 32 bytes held, two requests counted */
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    trpd_write(qts, DESC + 0x400, 1, SRC + 32, 32, TXCQ);
    ring_push(qts, TCH, DESC + 0x400);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 64);
    pulse(qts, "dma-req-tx");
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & D2_TX_DATA, ==,
                    D2_TX_DATA);

    /* hard teardown: ENABLE cleared, then set again */
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, 0);
    qtest_clock_step(qts, 100000);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & D2_TX_DATA, ==, 0);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, 0);
    qtest_quit(qts);
}

/*
 * FLUSH (Table 10-206: TX channel data is thrown away rather than sent
 * to the peripheral, so the TX engine runs on with no DMA request from
 * it, PAUSE notwithstanding; 10.3.1.2.4.6): a paused channel holding
 * the first 96 bytes of two TRs (the second does not fit its 128-byte
 * FIFO, 10.3.1.1.1) with a request counted; FLUSH with PAUSE still set:
 * the held data and the rest of the tchan's go, nothing to the UART, the
 * descriptor completes. FLUSH and PAUSE cleared: data is again held until
 * the UART's requests write it, in order.
 */
static void test_tx_flush_pause(void)
{
    QTestState *qts = start();
    uint8_t out[208], got[64];
    int n = 0;

    uart_up(qts);
    tx_setup(qts, UART_DST, 8, PEER_EN | PEER_PAUSE);
    pattern(out, sizeof(out), 0x55);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 2, SRC, 96, TXCQ);
    ring_push(qts, TCH, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 96);
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 1);

    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN,
                 PEER_EN | PEER_PAUSE | PEER_FLUSH);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & D2_TX_FLUSH, ==,
                    D2_TX_FLUSH);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 192);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC);
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER3) & D2_TX_DATA, ==, 0);

    /* FLUSH and PAUSE off: held again, written on the requests */
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, PEER_EN);
    trpd_write(qts, DESC + 0x400, 1, SRC + 192, 16, TXCQ);
    ring_push(qts, TCH, DESC + 0x400);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_BCNT), ==, 208);
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 0);
    pulse(qts, "dma-req-tx");
    pulse(qts, "dma-req-tx");
    n += uart_drain(qts, got + n, sizeof(got) - n);
    g_assert_cmpint(n, ==, 16);
    g_assert_cmpmem(got, 16, out + 192, 16);
    qtest_quit(qts);
}

/*
 * Rx teardown (10.3.1.2.5.5; Table 10-182 TDOWN: the PDMA zeroes the DMA
 * event count, from then on disregards the peripheral's DMA events, sends
 * the UDMA-P a teardown message and, when the teardown is done, clears
 * ENABLE; PAUSE: a paused channel still finishes its teardown), as TI Linux udma_stop() asks for it
 * (the rchan's PEER_RT_EN = ENABLE | TEARDOWN, here with PAUSE kept): UART0
 * RX paused with two requests counted; the teardown completes: ENABLE 0,
 * TDOWN 1, no request counted, the teardown-complete message in the
 * rchan's completion queue (TRM 10.1.3.12) and its EN clear; the UART's 8
 * bytes stay unread and a later request reads none.
 */
static void test_rx_teardown(void)
{
    QTestState *qts = start();
    uint8_t in[8];
    uint32_t occ;
    uint64_t last = 0;

    uart_up(qts);
    rx_setup(qts, UART_SRC, 0, 4, PEER_EN | PEER_PAUSE);
    trpd_write(qts, DESC, 1, BUF, 16, RXQ);
    ring_push(qts, FDQ, DESC);
    pattern(in, sizeof(in), 0x61);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 2);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN,
                 PEER_EN | PEER_TDOWN | PEER_PAUSE);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER_RT_EN) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT + RT_PEER3)), ==, 0);
    g_assert_cmpuint(rx_level(qts), ==, 8);
    /* the teardown reached the rchan: its marker last in its queue */
    occ = ring_occ(qts, RXQ);
    g_assert_cmpuint(occ, >=, 1);
    for (uint32_t i = 0; i < occ; i++) {
        last = ring_pop(qts, RXQ);
    }
    g_assert_cmphex(last, ==, (RCH << 4) | 1);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_CTL) & RT_CTL_EN, ==, 0);

    /* later requests: ignored */
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 0);
    qtest_quit(qts);
}

/*
 * Rx ENABLE cleared without a teardown (Table 10-182 ENABLE: the channel
 * disregards the peripheral's DMA events but keeps its transfers with the
 * UDMA-P correct; the packet in progress stays open, which teardown would
 * close): UART0 RX, Y = 4, into one TR
 * of 8 bytes. One request: 4 bytes in, the TR open. ENABLE cleared: a
 * request reads nothing and the TR stays open (nothing in the completion
 * queue). Enabled again: the next request completes the TR with all 8
 * bytes in order.
 */
static void test_rx_disable(void)
{
    QTestState *qts = start();
    uint8_t in[12], got[16];

    uart_up(qts);
    rx_setup(qts, UART_SRC, 0, 4, PEER_EN);
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    ring_push(qts, FDQ, DESC);
    pattern(in, sizeof(in), 0x71);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 4);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 0);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, 0);
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 8);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER_RT_EN) & PEER_TDOWN,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_CTL) & RT_CTL_EN, ==,
                    RT_CTL_EN);

    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, RXQ), ==, DESC);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, 8, in, 8);
    g_assert_cmphex(got[8], ==, 0);
    qtest_quit(qts);
}

/*
 * Channel reset (10.3.1.2.5.6: a one-to-zero transition of the global
 * ENABLE "fully resets the channel"; Table 10-174 BYTE_COUNT "cleared on
 * channel reset"): UART0 RX moves 8 bytes (BYTE_COUNT 8 through the
 * rchan's PEER4); the global ENABLE (word 0x2) cleared through the NAVSS
 * configuration proxy: BYTE_COUNT, STATIC_TR and RT_ENABLE read 0; the
 * paired rchan (the peer) keeps its EN and its byte count.
 */
static void test_chan_reset(void)
{
    QTestState *qts = start();
    uint8_t in[8];

    uart_up(qts);
    rx_setup(qts, UART_SRC, 0, 4, PEER_EN);
    trpd_write(qts, DESC, 1, BUF, 64, RXQ);
    ring_push(qts, FDQ, DESC);
    pattern(in, sizeof(in), 0x11);
    uart_loop_in(qts, in, sizeof(in));
    pulse(qts, "dma-req");
    pulse(qts, "dma-req");
    g_assert_cmpuint(rx_level(qts), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 8);
    g_assert_cmpuint(psilcfg_rd(qts, UART_SRC, 0x404), ==, 8);
    g_assert_cmphex(psilcfg_rd(qts, UART_SRC, 0x2) >> 31, ==, 1);

    psilcfg_wr(qts, UART_SRC, 0x2, 0);
    g_assert_cmpuint(psilcfg_rd(qts, UART_SRC, 0x404), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, UART_SRC, 0x400), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, UART_SRC, 0x408), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_CTL) & RT_CTL_EN, ==,
                    RT_CTL_EN);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    qtest_quit(qts);
}

/*
 * MCAN mode Y (Tables 10-166 / 10-192 Y: in MCAN mode the bytes per MCAN
 * buffer; "less than 16 is treated as 16, and ... greater than 72 is
 * treated as 72"; 10.3.1.2.4.4.2: later fragments skip the 8-byte header)
 * on PDMA_MCAN Tx channel 0 (thread 0xc70a, MCAN0 Tx Buffer 0 at
 * 0x02708000, Table 10-214). MCAN0 and MCAN1 share one bus (MCAN1 acks).
 *  - Y 4 (as 16), a 24-byte packet (header + 16): two fragments, the
 *    second's 8 bytes over the first's data in Tx Buffer 0.
 *  - Y 100 (as 72), an 80-byte packet (header + 72): a first fragment of
 *    72 bytes (the whole Tx Buffer 0), a second of 8; Tx Buffer 1 (+48h)
 *    never written.
 */
#define MCAN_SS(n)          (0x02700000ULL + (n) * 0x10000)
#define MCAN_CORE(n)        (MCAN_SS(n) + 0x1000)
#define MCAN_MRAM(n)        (MCAN_SS(n) + 0x8000)
#define M_CCCR              0x18
#define M_SIDFC             0x84
#define M_RXF0C             0xa0
#define M_RXBC              0xac
#define M_RXESC             0xbc
#define M_TXBC              0xc0
#define M_TXESC             0xc8
#define M_TXBRP             0xcc
#define M_TXBTO             0xd8
#define M_RXB               0x900
#define M_SIDF              0x1000
#define M_RXF0              0x1400
#define M_STD(id)           ((uint32_t)(id) << 18)
#define M_DLC(n)            ((uint32_t)(n) << 16)
#define MCAN_TX_THREAD      0xc70a

static void mcan_up(QTestState *qts, int n)
{
    qtest_writel(qts, MCAN_CORE(n) + M_CCCR, 1);
    qtest_writel(qts, MCAN_CORE(n) + M_CCCR, 3);
    qtest_writel(qts, MCAN_CORE(n) + M_SIDFC, M_SIDF);
    qtest_writel(qts, MCAN_CORE(n) + M_RXF0C, M_RXF0 | 16 << 16);
    qtest_writel(qts, MCAN_CORE(n) + M_RXBC, M_RXB);
    qtest_writel(qts, MCAN_CORE(n) + M_RXESC, 0x777);
    qtest_writel(qts, MCAN_CORE(n) + M_TXBC, 0 | 3 << 16);
    qtest_writel(qts, MCAN_CORE(n) + M_TXESC, 7);
    qtest_writel(qts, MCAN_CORE(n) + M_CCCR, 0);
}

static void mcan_y_case(uint32_t y, int len)
{
    QTestState *qts = boot("-object can-bus,id=canbus "
                           "-machine j784s4-evm,mcan-main0-bus=canbus,"
                           "mcan-main1-bus=canbus "
                           "-global m_can.timing=instant");
    uint8_t pkt[80];
    int first = y < 16 ? 16 : 72;

    mcan_up(qts, 0);
    mcan_up(qts, 1);
    tx_setup(qts, MCAN_TX_THREAD, y, PEER_EN);
    stl_le_p(pkt, M_STD(5));
    stl_le_p(pkt + 4, M_DLC(8));
    pattern(pkt + 8, len - 8, 0x41);
    qtest_memwrite(qts, SRC, pkt, len);
    trpd_write(qts, DESC, 1, SRC, len, TXCQ);
    ring_push(qts, TCH, DESC);
    qtest_clock_step(qts, 100000);
    /*
     * Each fragment after the first is written in a bottom half after the
     * MCAN's TX event (hw/dma/ti-k3-pdma.c pdma_mcan_ev_bh()), which runs
     * between qtest commands: give the chain its rounds.
     */
    for (int i = 0; i < 100 &&
         qtest_readl(qts, TCHANRT + RT_PEER4) != (uint32_t)len; i++) {
        qtest_clock_step(qts, 1000);
    }

    g_assert_cmpuint(qtest_readl(qts, TCHANRT + RT_PEER4), ==, len);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBTO), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBRP), ==, 0);
    /* the header once; the second fragment's 8 bytes after it */
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0)), ==, M_STD(5));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 8), ==,
                    (uint32_t)ldl_le_p(pkt + first));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 12), ==,
                    (uint32_t)ldl_le_p(pkt + first + 4));
    if (first == 72) {
        /* the first fragment's tail kept: bytes 16-71 of the packet */
        g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 68), ==,
                        (uint32_t)ldl_le_p(pkt + 68));
        g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 72), ==, 0);
        g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 76), ==, 0);
    } else {
        g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 16), ==, 0);
    }
    qtest_quit(qts);
}

static void test_mcan_y_clamp(void)
{
    mcan_y_case(4, 24);
    mcan_y_case(100, 80);
}

/*
 * COMPUTE_CLUSTER0 DRU0 (0x6D000000, hw/dma/ti-k3-dru.c), TRM 10.4.3.1:
 * channels set up and TRs submitted as TI's PDK does it (Udma_chConfigUtc,
 * Udma_chEnable, CSL_druChSubmitTr: 32-bit words 1-15, then word 0 of a
 * nonatomic CHCORE set submits; 10.4.3.1.3.1). CHOES0 FFFFh: no global
 * event (HW-VERIFY in the model).
 */
#define DRU                 0x6D000000ULL
#define CHNRT_CFG(c)        (DRU + 0x40000 + (c) * 0x100)
#define CHNRT_OES(c)        (DRU + 0x40020 + (c) * 0x100)
#define CHNRT_SCHED(c)      (DRU + 0x40060 + (c) * 0x100)
#define CHRT_CTL(c)         (DRU + 0x60000 + (c) * 0x100)
#define CHRT_SWTRIG(c)      (DRU + 0x60008 + (c) * 0x100)
#define CHRT_DET(c)         (DRU + 0x60010 + (c) * 0x100)
#define CORE(c, k)          (DRU + 0xA0000 + (c) * 0x100 + (k) * 0x40)
#define CTL_EN              0x80000000u
#define CTL_TDOWN           0x40000000u
#define DRU_SRC             0x80100000ULL
#define DRU_DST             0x80200000ULL
/* TR FLAGS (Table 10-52): TRIGGER0 9:8, TRIGGER0_TYPE 11:10 */
#define TR_TRIG0_GLOBAL0    (1u << 8)
#define TR_TRIG0_WHOLE      (3u << 10)

/* A type 8 block move of @n bytes, one row (Table 10-59) */
static void dru_submit(QTestState *qts, int ch, uint32_t flags,
                       uint64_t src, uint64_t dst, uint16_t n)
{
    uint8_t b[64] = { 0 };

    stl_le_p(b + 0, 8 | flags);
    stw_le_p(b + 4, n);                 /* ICNT0 */
    stw_le_p(b + 6, 1);
    stq_le_p(b + 8, src);
    stl_le_p(b + 16, n);
    stw_le_p(b + 20, 1);
    stw_le_p(b + 22, 1);
    stl_le_p(b + 24, n);
    stl_le_p(b + 28, n);
    stl_le_p(b + 36, n);
    stq_le_p(b + 40, dst);
    stl_le_p(b + 48, n);
    stl_le_p(b + 52, n);
    stw_le_p(b + 56, n);                /* DICNT0 */
    stw_le_p(b + 58, 1);
    stw_le_p(b + 60, 1);
    stw_le_p(b + 62, 1);
    for (int i = 1; i < 16; i++) {
        qtest_writel(qts, CORE(ch, 2) + 4 * i, ldl_le_p(b + 4 * i));
    }
    qtest_writel(qts, CORE(ch, 2), ldl_le_p(b));
}

/* the TRs in the channel's FIFO (CHRT_STATUS_DET 23:16) */
static uint32_t dru_trs(QTestState *qts, int ch)
{
    return (qtest_readq(qts, CHRT_DET(ch)) >> 16) & 0xff;
}

static void dru_open(QTestState *qts, int ch, uint32_t queue)
{
    qtest_writeq(qts, CHNRT_CFG(ch), 0);
    qtest_writeq(qts, CHNRT_OES(ch), 0xffff);
    qtest_writeq(qts, CHNRT_SCHED(ch), queue);
    qtest_writel(qts, CHRT_CTL(ch), CTL_EN);
}

static bool dru_same(QTestState *qts, uint64_t a, uint64_t b, size_t n)
{
    g_autofree uint8_t *x = g_malloc(n);
    g_autofree uint8_t *y = g_malloc(n);

    qtest_memread(qts, a, x, n);
    qtest_memread(qts, b, y, n);
    return !memcmp(x, y, n);
}

/*
 * 10.4.3.1.5.1: once the TR FIFO is empty after a TEARDOWN, hardware
 * clears TEARDOWN and ENABLE and "the channel is now back at the channel
 * configuration process" (10.4.3.1.2.1), reusable: while enabled CFG,
 * CHST_SCHED and CHOES0 take no write; torn down they do; enabled again
 * the channel runs a TR.
 */
static void test_dru_teardown_reuse(void)
{
    QTestState *qts = start();
    uint8_t b[32];

    pattern(b, sizeof(b), 0x23);
    qtest_memwrite(qts, DRU_SRC, b, sizeof(b));
    dru_open(qts, 9, 3);
    qtest_writeq(qts, CHNRT_SCHED(9), 1);
    qtest_writeq(qts, CHNRT_OES(9), 0x1234);
    g_assert_cmphex(qtest_readq(qts, CHNRT_SCHED(9)), ==, 3);
    g_assert_cmphex(qtest_readq(qts, CHNRT_OES(9)), ==, 0xffff);
    dru_submit(qts, 9, 0, DRU_SRC, DRU_DST, 16);
    g_assert_true(dru_same(qts, DRU_SRC, DRU_DST, 16));
    g_assert_cmpuint(dru_trs(qts, 9), ==, 0);

    qtest_writel(qts, CHRT_CTL(9), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(9)), ==, 0);
    /* back at configuration */
    qtest_writeq(qts, CHNRT_SCHED(9), 1);
    qtest_writeq(qts, CHNRT_OES(9), 0xfffe);
    qtest_writeq(qts, CHNRT_CFG(9), 1ULL << 31);
    g_assert_cmphex(qtest_readq(qts, CHNRT_SCHED(9)), ==, 1);
    g_assert_cmphex(qtest_readq(qts, CHNRT_OES(9)), ==, 0xfffe);
    g_assert_cmphex(qtest_readq(qts, CHNRT_CFG(9)), ==, 1ULL << 31);
    /* a TR before ENABLE is refused; enabled, the channel runs again */
    qtest_writeq(qts, CHNRT_OES(9), 0xffff);
    dru_submit(qts, 9, 0, DRU_SRC + 16, DRU_DST + 16, 16);
    g_assert_cmpuint(dru_trs(qts, 9), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_DST + 16), ==, 0);
    qtest_writel(qts, CHRT_CTL(9), CTL_EN);
    dru_submit(qts, 9, 0, DRU_SRC + 16, DRU_DST + 16, 16);
    g_assert_true(dru_same(qts, DRU_SRC, DRU_DST, 32));
    qtest_quit(qts);
}

/*
 * 10.4.3.1.2: the channels share the hardware and run side by side, each
 * with its own trigger; 10.4.3.1: a TR waits for the trigger its
 * TRIGGER0 names (0: always triggered). Channel 10 (queue 0) holds a TR on
 * global trigger 0 (whole TR); channel 11 (the same queue) runs its own
 * untriggered TR meanwhile; channel 11's software trigger does not start
 * channel 10's TR, channel 10's does.
 */
static void test_dru_channels_independent(void)
{
    QTestState *qts = start();
    uint8_t b[64];

    pattern(b, sizeof(b), 0x47);
    qtest_memwrite(qts, DRU_SRC, b, sizeof(b));
    dru_open(qts, 10, 0);
    dru_open(qts, 11, 0);
    dru_submit(qts, 10, TR_TRIG0_GLOBAL0 | TR_TRIG0_WHOLE, DRU_SRC,
               DRU_DST, 32);
    dru_submit(qts, 11, 0, DRU_SRC + 32, DRU_DST + 32, 32);
    g_assert_true(dru_same(qts, DRU_SRC + 32, DRU_DST + 32, 32));
    g_assert_cmpuint(dru_trs(qts, 11), ==, 0);
    g_assert_cmpuint(dru_trs(qts, 10), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DRU_DST), ==, 0);

    qtest_writeq(qts, CHRT_SWTRIG(11), 1);      /* GLOBAL_TRIGGER0 of 11 */
    g_assert_cmpuint(dru_trs(qts, 10), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DRU_DST), ==, 0);
    qtest_writeq(qts, CHRT_SWTRIG(10), 1);
    g_assert_cmpuint(dru_trs(qts, 10), ==, 0);
    g_assert_true(dru_same(qts, DRU_SRC, DRU_DST, 64));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-dru-pdma-behav/pdma-x-codes", test_x_codes);
    qtest_add_func("/j784s4-dru-pdma-behav/pdma-tx-disabled",
                   test_tx_disabled);
    qtest_add_func("/j784s4-dru-pdma-behav/pdma-tx-flush-pause",
                   test_tx_flush_pause);
    qtest_add_func("/j784s4-dru-pdma-behav/pdma-rx-teardown",
                   test_rx_teardown);
    qtest_add_func("/j784s4-dru-pdma-behav/pdma-rx-disable",
                   test_rx_disable);
    qtest_add_func("/j784s4-dru-pdma-behav/pdma-chan-reset",
                   test_chan_reset);
    qtest_add_func("/j784s4-dru-pdma-behav/pdma-mcan-y-clamp",
                   test_mcan_y_clamp);
    qtest_add_func("/j784s4-dru-pdma-behav/dru-teardown-reuse",
                   test_dru_teardown_reuse);
    qtest_add_func("/j784s4-dru-pdma-behav/dru-channels-independent",
                   test_dru_channels_independent);
    return g_test_run();
}
