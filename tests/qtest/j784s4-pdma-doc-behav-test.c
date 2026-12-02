/*
 * QTest: TRM SPRUJ52E 10.3.1 (PDMA Controller) behaviours of
 * TRM 10.3.1 that no case showed: the rows
 * P7-P97 of 10.3.1.2 (functional description) and the per-PDMA feature
 * statements PF1-PF82 of 10.3.1.1.1.1-11, one case per PDMA instance
 * (hw/dma/ti-k3-pdma.c; the PDMA table j784s4_pdma[] in
 * hw/arm/ti-j784s4.c).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The channels are set up as TI's Linux does it (k3-udma.c udma_start(),
 * udma_stop()): TISCI RM_UDMAP_*_CH_CFG and RM_PSIL_PAIR on the MAIN
 * NAVSS (also for the MCU PDMAs: PSI-L is one thread space, Table 5-71),
 * the static TR to the UDMA channel's PEER0 (STATIC_TR: BURST 31, X
 * 26:24, Y 11:0; Tables 10-166 / 10-192), PEER1 the source thread's
 * STATIC_TR_Z, EN to RT_CTL and ENABLE to PEER_RT_EN (PEER8). PEERn is
 * the paired thread's word 0x400 + n (PEER2 DEBUG_1, PEER3 DEBUG_2, PEER4
 * BYTE_COUNT). The thread's global ENABLE (word 0x2) is reached through
 * the MAIN NAVSS PSI-L configuration proxy (0x31F78000).
 *
 * The X-Y channels' FIFO addresses are TI's channel tables of 10.3.2: a
 * UART's THR/RHR at its base (Tables 10-211/10-212, 10-222 to 10-227), a
 * McSPI channel c's TXc/RXc at base + 0x138/0x13c + 0x14 c (Tables
 * 10-207 to 10-210, 10-218 to 10-221), an ADC FIFO's DMA window (Table
 * 10-213), a McASP's DATA port (Tables 10-216/10-217); an MCAN mode
 * channel's buffer in its MCAN's message RAM (Tables 10-207/208,
 * 10-211/212, 10-214/215). Except where a peripheral's own request is
 * the point, the test drives the PDMA's request inputs ("dma-req" n of
 * source channel n, "dma-req-tx" n of destination channel n) itself, one
 * rising edge each (TRM 10.3.1.2.3.2; every X-Y input is "Edge", 10.3.2),
 * with the peripheral not in DMA mode.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE             "-machine j784s4-evm,offscope-alarm=off"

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

/* the MAIN NAVSS UDMAP's channel realtime registers */
#define TCHANRT(c)          (0x35000000ULL + (c) * 0x1000)
#define RCHANRT(c)          (0x34000000ULL + (c) * 0x1000)
#define RT_CTL              0x000
#define RT_CTL_EN           (1U << 31)
#define RT_CTL_TDOWN        (1U << 30)
#define RT_PEER0            0x200
#define RT_PEER1            0x204
#define RT_PEER2            0x208
#define RT_PEER3            0x20c
#define RT_PEER4            0x210
#define RT_PEER_RT_EN       0x220
#define RT_BCNT             0x408
#define PEER_EN             (1U << 31)
#define PEER_TDOWN          (1U << 30)
#define PEER_PAUSE          (1U << 29)
#define STATIC_XY(x, y)     (((uint32_t)(x) << 24) | (y))
#define STATIC_BURST        (1U << 31)
#define EVENTCNT(d2)        (((d2) >> 16) & 0xf)
/* DEBUG_2 of a destination thread (Table 10-196) */
#define D2_INEVENT          (1U << 31)
#define D2_DATA             (1U << 28)

/*
 * Host A72_2's resources (TI rm-cfg.yaml, hw/misc/ti-dmsc-j784s4-rm.c):
 * tchans and their TX rings 0 and 4, rchans 5 and 6 (each with its
 * default flow), general purpose rings from 878.
 */
#define FDQ                 878
#define RXQ                 879
#define TXCQ                880
#define FDQ2                883
#define RXQ2                884
#define TXCQ2               885

#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_OCC            0x18

#define DMA_MEM             0x90000000ULL
#define DESC(i)             (DMA_MEM + 0x400ULL * (i))
#define RING_MEM(r)         (DMA_MEM + 0x8000 + ((r) % 32) * 0x200ULL)
#define BUF                 (DMA_MEM + 0x10000)
#define SRC                 (DMA_MEM + 0x20000)

/* the MAIN NAVSS PSI-L configuration proxy (register workbook sheet 194) */
#define PSILCFG             0x31f78000ULL

/* the PDMAs (TRM 10.3.1.1.1) */
#define USART_G0            "/machine/soc/pdma-usart-g0"
#define USART_G1            "/machine/soc/pdma-usart-g1"
#define USART_G2            "/machine/soc/pdma-usart-g2"
#define SPI_G0              "/machine/soc/pdma-spi-g0"
#define SPI_G1              "/machine/soc/pdma-spi-g1"
#define MCU_PDMA0           "/machine/soc/mcu-pdma-misc-g0"
#define MCU_PDMA1           "/machine/soc/mcu-pdma-misc-g1"
#define MCU_PDMA2           "/machine/soc/mcu-pdma-misc-g2"

/* UARTs (TRM 12.1.6, 32-bit register stride) */
#define UART0               0x02800000ULL
#define UART1               0x02810000ULL
#define UART2               0x02820000ULL
#define UART4               0x02840000ULL
#define UART9               0x02890000ULL
#define MCU_UART0           0x40a00000ULL
enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, IER = 0x04, DLH = 0x04, FCR = 0x08,
    EFR = 0x08, LCR = 0x0c, MCR = 0x10, LSR = 0x14, MDR1 = 0x20,
    RXFIFO_LVL = 0x64,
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

/* the machine, the boot-time TISCI messages read away */
static QTestState *boot(const char *args)
{
    QTestState *qts = qtest_init(args);

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static bool psil_pair(QTestState *qts, uint32_t src, uint32_t dst)
{
    Msg m = msg(PSIL_PAIR);

    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return xfer(qts, &m);
}

static bool ring_cfg(QTestState *qts, uint16_t ring)
{
    Msg m = msg(RM_RING_CFG);
    uint64_t base = RING_MEM(ring);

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

/*
 * tchan @tch (its TX ring of the same number, completion queue @cq)
 * paired with destination thread @dst: static TR @tr, PEER_RT_EN @peer
 */
static void tx_open(QTestState *qts, int tch, uint16_t cq, uint32_t dst,
                    uint32_t tr, uint32_t peer)
{
    g_assert_true(ring_cfg(qts, tch));
    g_assert_true(ring_cfg(qts, cq));
    g_assert_true(tx_tr_ch_cfg(qts, tch, cq));
    g_assert_true(psil_pair(qts, 0x1000 + tch, dst));
    qtest_writel(qts, TCHANRT(tch) + RT_PEER0, tr);
    qtest_writel(qts, TCHANRT(tch) + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT(tch) + RT_PEER_RT_EN, peer);
}

/* @len bytes at @src through tchan @tch in one TR descriptor @d */
static void tx_send(QTestState *qts, int tch, uint16_t cq, uint64_t d,
                    uint64_t src, uint16_t len)
{
    trpd_write(qts, d, 1, src, len, cq);
    ring_push(qts, tch, d);
    qtest_clock_step(qts, 100000);
}

/*
 * rchan @rch in TR mode (its default flow: free queue @fdq, receive queue
 * @rxq) paired with source thread @src: static TR @tr, PEER_RT_EN @peer
 */
static void rx_open(QTestState *qts, int rch, uint16_t fdq, uint16_t rxq,
                    uint32_t src, uint32_t tr, uint32_t peer)
{
    g_assert_true(ring_cfg(qts, fdq));
    g_assert_true(ring_cfg(qts, rxq));
    g_assert_true(rx_tr_ch_cfg(qts, rch, rxq));
    g_assert_true(rx_flow_cfg(qts, rch, rxq, fdq));
    g_assert_true(psil_pair(qts, src, 0x9000 + rch));
    qtest_writel(qts, RCHANRT(rch) + RT_PEER0, tr);
    qtest_writel(qts, RCHANRT(rch) + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT(rch) + RT_PEER_RT_EN, peer);
}

/* a TR of @len bytes at @buf for the rchan of free queue @fdq */
static void rx_give(QTestState *qts, uint16_t fdq, uint16_t rxq, uint64_t d,
                    uint64_t buf, uint16_t len)
{
    trpd_write(qts, d, 1, buf, len, rxq);
    ring_push(qts, fdq, d);
}

/* a PSI-L configuration write / read of a thread through the proxy */
static void psilcfg_wr(QTestState *qts, uint32_t thread, uint32_t addr,
                       uint32_t v)
{
    qtest_writel(qts, PSILCFG + 0x108, v);
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | addr);
    qtest_writel(qts, PSILCFG + 0x100, (1U << 31) | thread);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100) & (7U << 29), ==, 0);
}

static uint32_t psilcfg_rd(QTestState *qts, uint32_t thread, uint32_t addr)
{
    qtest_writel(qts, PSILCFG + 0x104, (0xfU << 28) | addr);
    qtest_writel(qts, PSILCFG + 0x100, (3U << 30) | thread);
    g_assert_cmphex(qtest_readl(qts, PSILCFG + 0x100) & (7U << 29), ==,
                    1U << 30);
    return qtest_readl(qts, PSILCFG + 0x140);
}

/* one rising edge on request input @line @n of @pdma, the line left low */
static void pulse(QTestState *qts, const char *pdma, const char *line, int n)
{
    qtest_set_irq_in(qts, pdma, line, n, 1);
    qtest_set_irq_in(qts, pdma, line, n, 0);
    qtest_clock_step(qts, 100000);
}

static void pattern(uint8_t *b, int n, uint8_t seed)
{
    for (int i = 0; i < n; i++) {
        b[i] = (uint8_t)(seed + 13 * i);
    }
}

/* 115200 8N1, 16x mode, FIFOs on and cleared, internal loopback */
static void uart_up(QTestState *qts, uint64_t u)
{
    qtest_writel(qts, u + LCR, 0x80);
    qtest_writel(qts, u + DLL, 26);
    qtest_writel(qts, u + DLH, 0);
    qtest_writel(qts, u + LCR, 0xbf);
    qtest_writel(qts, u + EFR, 0x10);
    qtest_writel(qts, u + LCR, 0x03);
    qtest_writel(qts, u + FCR, 0x07);
    qtest_writel(qts, u + MCR, 0x10);
    qtest_writel(qts, u + MDR1, 0);
}

/* @n bytes into THR; they loop back into the RX FIFO */
static void uart_loop_in(QTestState *qts, uint64_t u, const uint8_t *b, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_writel(qts, u + THR, b[i]);
    }
    qtest_clock_step(qts, CHARS_32_NS * ((n + 31) / 32));
}

static unsigned rx_level(QTestState *qts, uint64_t u)
{
    return qtest_readl(qts, u + RXFIFO_LVL) & 0xff;
}

/* what has looped back so far into @b (at most @max bytes) */
static int uart_drain(QTestState *qts, uint64_t u, uint8_t *b, int max)
{
    int n = 0;

    qtest_clock_step(qts, CHARS_32_NS);
    while (n < max && (qtest_readl(qts, u + LSR) & LSR_DR)) {
        b[n++] = qtest_readl(qts, u + RHR) & 0xff;
    }
    return n;
}

/*
 * (TRM 10.3.1.2.1.4): only threads whose target can take data, and
 * that hold data, enter the Rx arbitration. PDMA_SPI_G0 source channels
 * 0 and 1 (threads 0x4600 / 0x4601, McSPI0 RX0 / RX1, Table 10-218),
 * X 3 Y 2 (8 bytes a request), paired with rchans 5 and 6; rchan 5 has no
 * TR descriptor, rchan 6 has one of 16 bytes. Two requests on each: the
 * thread of rchan 6 moves both, the thread of rchan 5 reads one burst and
 * keeps it (BYTE_COUNT 8, nothing in rchan 5) and its second request
 * waits (EVENTCNT 1) without holding the other back. A descriptor for
 * rchan 5: the kept burst, then the waiting request.
 */
static void test_rx_arbitration(void)
{
    QTestState *qts = boot(MACHINE);

    rx_open(qts, 5, FDQ, RXQ, 0x4600, STATIC_XY(3, 2), PEER_EN);
    rx_open(qts, 6, FDQ2, RXQ2, 0x4601, STATIC_XY(3, 2), PEER_EN);
    rx_give(qts, FDQ2, RXQ2, DESC(1), BUF + 0x100, 16);
    for (int i = 0; i < 2; i++) {
        pulse(qts, SPI_G0, "dma-req", 0);
        pulse(qts, SPI_G0, "dma-req", 1);
    }
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(6) + RT_BCNT), ==, 16);
    g_assert_cmpuint(ring_occ(qts, RXQ2), ==, 1);
    g_assert_cmphex(ring_pop(qts, RXQ2), ==, DESC(1));
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT(5) + RT_PEER3)), ==,
                     1);

    rx_give(qts, FDQ, RXQ, DESC(0), BUF, 16);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 16);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 16);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT(5) + RT_PEER3)), ==,
                     0);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.3.1): a destination channel sees no data but its
 * paired source channel's. PDMA_USART_G0 destination channels 0 and 1
 * (threads 0xc700 / 0xc701, MAIN_UART0 / MAIN_UART1 THR, Table 10-223)
 * paired with tchans 0 and 4. What tchan 4 sends is held by 0xc701 only
 * (DEBUG_2 DATA) and written on 0xc701's request to UART1; 0xc700's
 * request writes nothing to UART0. The other way round alike.
 */
static void test_tx_paired_only(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[24], got[32];

    uart_up(qts, UART0);
    uart_up(qts, UART1);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_XY(0, 16), PEER_EN);
    tx_open(qts, 4, TXCQ2, 0xc701, STATIC_XY(0, 16), PEER_EN);
    pattern(out, sizeof(out), 0x21);
    qtest_memwrite(qts, SRC, out, sizeof(out));

    tx_send(qts, 4, TXCQ2, DESC(0), SRC, 16);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(4) + RT_BCNT), ==, 16);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_DATA, ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(4) + RT_PEER3) & D2_DATA, ==,
                    D2_DATA);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);
    pulse(qts, USART_G0, "dma-req-tx", 1);
    g_assert_cmpint(uart_drain(qts, UART1, got, sizeof(got)), ==, 16);
    g_assert_cmpmem(got, 16, out, 16);

    tx_send(qts, 0, TXCQ, DESC(1), SRC + 16, 8);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(4) + RT_PEER3) & D2_DATA, ==, 0);
    pulse(qts, USART_G0, "dma-req-tx", 1);
    g_assert_cmpint(uart_drain(qts, UART1, got, sizeof(got)), ==, 0);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 8);
    g_assert_cmpmem(got, 8, out + 16, 8);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.3.3): a destination thread takes data only once
 * enabled; a disabled thread discards the data phases sent to it yet still
 * hands their credits back correctly. UART0's destination thread
 * 0xc700: with RT_ENABLE.ENABLE clear (PEER_RT_EN 0) the tchan's 16 bytes
 * go (its descriptor completes) and the enabled channel then has none to
 * write. With the global ENABLE (word 0x2) clear, RT_ENABLE.ENABLE cannot
 * be set (Table 10-206) and data is dropped alike. Both enabled: taken,
 * and written on the requests.
 */
static void test_tx_enable_gate(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[48], got[32];

    uart_up(qts, UART0);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_XY(0, 8), 0);
    pattern(out, sizeof(out), 0x35);
    qtest_memwrite(qts, SRC, out, sizeof(out));

    tx_send(qts, 0, TXCQ, DESC(0), SRC, 16);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 16);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC(0));
    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, PEER_EN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_DATA, ==, 0);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);

    /* the global ENABLE cleared: RT_ENABLE.ENABLE stays 0, data dropped */
    psilcfg_wr(qts, 0xc700, 0x2, 0);
    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, PEER_EN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER_RT_EN) & PEER_EN,
                    ==, 0);
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 16, 16);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC(1));
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_DATA, ==, 0);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);

    /* enabled both ways (the reset took the static TR too) */
    psilcfg_wr(qts, 0xc700, 0x2, 0x80000000);
    qtest_writel(qts, TCHANRT(0) + RT_PEER0, STATIC_XY(0, 8));
    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, PEER_EN);
    tx_send(qts, 0, TXCQ, DESC(2), SRC + 32, 16);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_DATA, ==,
                    D2_DATA);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 16);
    g_assert_cmpmem(got, 16, out + 32, 16);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.4.1): the Y writes of a request go "as fast as the
 * data is available in the channel FIFO". UART0's thread 0xc700, X 0
 * Y 8: a request with nothing held is taken (DEBUG_2 INEVENT) and waits,
 * DEBUG_1 Y 8 (Table 10-194: the current Y count); 3 bytes come: written,
 * Y 5; 5 more: written, Y 0, the request done.
 */
static void test_tx_element_waits(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[8], got[16];

    uart_up(qts, UART0);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_XY(0, 8), PEER_EN);
    pattern(out, sizeof(out), 0x47);
    qtest_memwrite(qts, SRC, out, sizeof(out));

    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER2) & 0xffff, ==, 8);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_INEVENT, ==,
                    D2_INEVENT);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);

    tx_send(qts, 0, TXCQ, DESC(0), SRC, 3);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 3);
    g_assert_cmpmem(got, 3, out, 3);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER2) & 0xffff, ==, 5);

    tx_send(qts, 0, TXCQ, DESC(1), SRC + 3, 5);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 5);
    g_assert_cmpmem(got, 5, out + 3, 5);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER2) & 0xffff, ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_INEVENT, ==,
                    0);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.4.1.1): "Cannot burst 64-bit samples on a 32-bit
 * bus". UART0's thread 0xc700 with BURST and X 4 (8-byte samples), Y 1:
 * the sample is not burst, both its 32-bit words go to the FIFO address
 * (THR takes the low byte of each; IER, at FIFO + 4, is not written; the
 * model's choice, HW-VERIFY in pdma_fifo_access()). With 4-byte samples
 * (X 3) BURST does step: sample 1 lands at FIFO + 4 (IER).
 */
static void test_burst_64bit(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t s64[8] = { 0x41, 0x00, 0x00, 0x00, 0x5a, 0x00, 0x00, 0x00 };
    uint8_t s32[8] = { 0x63, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00 };
    uint8_t got[16];

    uart_up(qts, UART0);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_BURST | STATIC_XY(4, 1), PEER_EN);
    qtest_memwrite(qts, SRC, s64, sizeof(s64));
    qtest_memwrite(qts, SRC + 8, s32, sizeof(s32));
    tx_send(qts, 0, TXCQ, DESC(0), SRC, 8);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 2);
    g_assert_cmphex(got[0], ==, 0x41);
    g_assert_cmphex(got[1], ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, UART0 + IER), ==, 0);

    qtest_writel(qts, TCHANRT(0) + RT_PEER0, STATIC_BURST | STATIC_XY(3, 2));
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 8, 8);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 1);
    g_assert_cmphex(got[0], ==, 0x63);
    g_assert_cmphex(qtest_readl(qts, UART0 + IER), ==, 0x05);
    qtest_quit(qts);
}

/*
 * The MCANs (TRM 12.4.4; register offsets of the M_CAN core): main MCAN0
 * and MCAN1, MCU_MCAN0 and MCU_MCAN1, TI's message RAM layout (Tx Buffers
 * from 0, Rx Buffers from 900h, 64-byte data fields: 72-byte elements;
 * the PDMA's buffer addresses of Tables 10-207/208, 10-211/212,
 * 10-214/215).
 */
#define MCAN_CORE(n)        (0x02701000ULL + (n) * 0x10000)
#define MCAN_MRAM(n)        (0x02708000ULL + (n) * 0x10000)
#define MCU_MCAN_CORE(n)    (0x40528000ULL + (n) * 0x40000)
#define MCU_MCAN_MRAM(n)    (0x40500000ULL + (n) * 0x40000)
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

/* an MCAN configured with @lss standard filters @sf, then running */
static void mcan_up(QTestState *qts, uint64_t core, uint64_t mram,
                    const uint32_t *sf, int lss)
{
    qtest_writel(qts, core + M_CCCR, 1);
    qtest_writel(qts, core + M_CCCR, 3);
    qtest_writel(qts, core + M_SIDFC, M_SIDF | lss << 16);
    qtest_writel(qts, core + M_RXF0C, M_RXF0 | 16 << 16);
    qtest_writel(qts, core + M_RXBC, M_RXB);
    qtest_writel(qts, core + M_RXESC, 0x777);
    qtest_writel(qts, core + M_TXBC, 0 | 3 << 16);
    qtest_writel(qts, core + M_TXESC, 7);
    for (int i = 0; i < lss; i++) {
        qtest_writel(qts, mram + M_SIDF + 4 * i, sf[i]);
    }
    qtest_writel(qts, core + M_CCCR, 0);
}

/* a frame of ID @id, 4 data bytes @d0, sent by the CPU from Tx Buffer @b */
static void mcan_send(QTestState *qts, uint64_t core, uint64_t mram, int b,
                      uint32_t id, uint32_t d0)
{
    uint64_t e = mram + b * M_ELEM;

    qtest_writel(qts, e, M_STD(id));
    qtest_writel(qts, e + 4, M_DLC(4));
    qtest_writel(qts, e + 8, d0);
    qtest_writel(qts, core + M_TXBAR, 1U << b);
    qtest_clock_step(qts, 100000);
}

#define MCAN_MACHINE(a, b) \
    "-object can-bus,id=canbus " MACHINE "," a "=canbus," b "=canbus " \
    "-global m_can.timing=instant"

/*
 * Each MCAN-mode fragment after the first is written in a bottom half
 * after the MCAN's TX event (hw/dma/ti-k3-pdma.c pdma_mcan_ev_bh()),
 * which runs between qtest commands: give the chain its rounds until the
 * tchan's thread BYTE_COUNT (PEER4) reaches @want.
 */
static void mcan_tx_wait(QTestState *qts, int tch, uint32_t want)
{
    for (int i = 0; i < 100 &&
         qtest_readl(qts, TCHANRT(tch) + RT_PEER4) != want; i++) {
        qtest_clock_step(qts, 1000);
    }
}

/*
 * (TRM 10.3.1.2.4.4.2.1, 10.3.1.1.1.5; Table 10-192 Y in MCAN
 * mode: "less than 16 is treated as 16, and ... greater than 72 is
 * treated as 72"): PDMA_MCAN Tx channel 0 (thread 0xc70a, MCAN0's Tx
 * Buffer 0 at 0x02708000, Table 10-214), Y 100: a 136-byte packet (header
 * + 128 bytes) goes as fragments of 72 and 64 bytes, linear 32-bit word
 * writes into the 72-byte buffer, the second after the 8-byte header;
 * Tx Buffer 1 (+48h) is never written. MCAN1 on the same bus takes the two
 * frames (DLC 8) into its Rx FIFO 0: their data are packet bytes 8-15 and
 * 72-79, so the first fragment was 72 bytes. Then Y 8 (as 16): a 24-byte
 * packet goes as 16 + 8, frames with data bytes 8-15 and 16-23.
 */
static void test_mcan_tx_y_max(void)
{
    QTestState *qts = boot(MCAN_MACHINE("mcan-main0-bus", "mcan-main1-bus"));
    uint8_t pkt[160];
    uint64_t f0 = MCAN_MRAM(1) + M_RXF0;

    mcan_up(qts, MCAN_CORE(0), MCAN_MRAM(0), NULL, 0);
    mcan_up(qts, MCAN_CORE(1), MCAN_MRAM(1), NULL, 0);
    tx_open(qts, 0, TXCQ, 0xc70a, STATIC_XY(0, 100), PEER_EN);
    pattern(pkt, sizeof(pkt), 0x11);
    stl_le_p(pkt, M_STD(5));
    stl_le_p(pkt + 4, M_DLC(8));
    stl_le_p(pkt + 136, M_STD(7));
    stl_le_p(pkt + 140, M_DLC(8));
    qtest_memwrite(qts, SRC, pkt, sizeof(pkt));

    tx_send(qts, 0, TXCQ, DESC(0), SRC, 136);
    qtest_clock_step(qts, 100000);
    mcan_tx_wait(qts, 0, 136);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_PEER4), ==, 136);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBTO), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(0) + M_TXBRP), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0)), ==, M_STD(5));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 72));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 68), ==,
                    (uint32_t)ldl_le_p(pkt + 132));
    g_assert_cmphex(qtest_readl(qts, MCAN_MRAM(0) + 72), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_RXF0S) & 0x7f, ==, 2);
    g_assert_cmphex(qtest_readl(qts, f0 + 8), ==, (uint32_t)ldl_le_p(pkt + 8));
    g_assert_cmphex(qtest_readl(qts, f0 + M_ELEM + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 72));

    qtest_writel(qts, TCHANRT(0) + RT_PEER0, STATIC_XY(0, 8));
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 136, 24);
    qtest_clock_step(qts, 100000);
    mcan_tx_wait(qts, 0, 160);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_PEER4), ==, 160);
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_RXF0S) & 0x7f, ==, 4);
    g_assert_cmphex(qtest_readl(qts, f0 + 2 * M_ELEM) & 0x1fffffff, ==,
                    M_STD(7));
    g_assert_cmphex(qtest_readl(qts, f0 + 2 * M_ELEM + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 144));
    g_assert_cmphex(qtest_readl(qts, f0 + 3 * M_ELEM + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 152));
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.5.3.2.1, 10.3.1.1.1.5; Table 10-166 Y in MCAN
 * mode, as for Tx): PDMA_MCAN Rx channel 3 (thread 0x470d, MCAN1's FE_0,
 * its Rx Buffers 0/1 at 0x02718900 / + 72, Table 10-215), Z 1. MCAN0
 * sends ID 5 (MCAN1's filter: Rx Buffer 0, event code 2) with Y 100: one
 * packet of 72 bytes, the whole buffer (header + 64-byte data field),
 * read in linear 32-bit words; then ID 6 (Rx Buffer 1, code 3) with Y 4:
 * 16 bytes. Each buffer goes back to the MCAN (NDAT1 cleared).
 */
static void test_mcan_rx_y_max(void)
{
    QTestState *qts = boot(MCAN_MACHINE("mcan-main0-bus", "mcan-main1-bus"));
    const uint32_t sf[] = { M_SF_RXB(5, 2, 0), M_SF_RXB(6, 3, 1) };
    uint8_t got[16];

    mcan_up(qts, MCAN_CORE(0), MCAN_MRAM(0), NULL, 0);
    mcan_up(qts, MCAN_CORE(1), MCAN_MRAM(1), sf, 2);
    rx_open(qts, 5, FDQ, RXQ, 0x470d, STATIC_XY(0, 100), PEER_EN);
    qtest_writel(qts, RCHANRT(5) + RT_PEER1, 1);
    qtest_memset(qts, BUF, 0, 0x200);
    rx_give(qts, FDQ, RXQ, DESC(0), BUF, 72);
    rx_give(qts, FDQ, RXQ, DESC(1), BUF + 0x100, 16);

    mcan_send(qts, MCAN_CORE(0), MCAN_MRAM(0), 0, 5, 0x55555555);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 72);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 72);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, RXQ), ==, DESC(0));
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_NDAT1), ==, 0);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(5));
    g_assert_cmphex((uint32_t)ldl_le_p(got + 8), ==, 0x55555555);

    qtest_writel(qts, RCHANRT(5) + RT_PEER0, STATIC_XY(0, 4));
    mcan_send(qts, MCAN_CORE(0), MCAN_MRAM(0), 1, 6, 0x66666666);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 88);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 88);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, RXQ), ==, DESC(1));
    g_assert_cmphex(qtest_readl(qts, MCAN_CORE(1) + M_NDAT1), ==, 0);
    qtest_memread(qts, BUF + 0x100, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(6));
    g_assert_cmphex((uint32_t)ldl_le_p(got + 8), ==, 0x66666666);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.6, Table 10-206 ENABLE: "When disabled, it discards
 * all held data ... A 'hard teardown' can be performed by directly
 * clearing this bit"): UART0's thread 0xc700 holds the first 96 bytes of
 * two TRs, the second waiting at the tchan (128-byte FIFO, 10.3.1.1.1);
 * ENABLE cleared directly: the held data goes, the tchan sends the rest
 * (dropped), its descriptor completes; enabled again, a request writes
 * nothing.
 */
static void test_tx_disable(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[192], got[32];

    uart_up(qts, UART0);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_XY(0, 16), PEER_EN);
    pattern(out, sizeof(out), 0x13);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC(0), 2, SRC, 96, TXCQ);
    ring_push(qts, 0, DESC(0));
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 96);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 0);

    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, 0);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 192);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC(0));
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER3) & D2_DATA, ==, 0);
    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, PEER_EN);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_PEER4), ==, 0);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.6): after a teardown nothing more is processed until
 * the host sets the channel up again. UART0's thread 0xc700: 8 bytes
 * written, the tchan torn down (RT_CTL TDOWN): the PDMA's ENABLE clears,
 * TDOWN stays. The tchan enabled again sends 8 more: dropped (the
 * descriptor completes), a request counts nothing and writes nothing.
 * The host enables the thread (PEER_RT_EN): new data is written again.
 */
static void test_tx_teardown_idle(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[24], got[32];
    uint32_t occ;

    uart_up(qts, UART0);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_XY(0, 8), PEER_EN);
    pattern(out, sizeof(out), 0x2b);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    tx_send(qts, 0, TXCQ, DESC(0), SRC, 8);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 8);
    g_assert_cmpmem(got, 8, out, 8);

    qtest_writel(qts, TCHANRT(0) + RT_CTL, RT_CTL_EN | RT_CTL_TDOWN);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_PEER_RT_EN) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL) & RT_CTL_EN, ==, 0);
    occ = ring_occ(qts, TXCQ);
    for (uint32_t i = 0; i < occ; i++) {
        ring_pop(qts, TXCQ);
    }

    qtest_writel(qts, TCHANRT(0) + RT_CTL, RT_CTL_EN);
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 8, 8);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC(1));
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT(0) + RT_PEER3)), ==,
                     0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);

    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, PEER_EN);
    tx_send(qts, 0, TXCQ, DESC(2), SRC + 16, 8);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 8);
    g_assert_cmpmem(got, 8, out + 16, 8);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.4.7): a destination channel is reset by clearing its
 * global ENABLE (word 0x2, bit 31): "fully resets the channel including
 * TR and pairing registers". UART0's thread 0xc700 holds 24 of 32 bytes
 * after one request of Y 8; word 0x2 1 -> 0 through the configuration
 * proxy: STATIC_TR, RT_ENABLE, BYTE_COUNT read 0, nothing is held and a
 * request writes nothing. Set up again (word 0x2, the TR, ENABLE): only
 * the new data goes out.
 */
static void test_tx_chan_reset(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[40], got[48];

    uart_up(qts, UART0);
    tx_open(qts, 0, TXCQ, 0xc700, STATIC_XY(0, 8), PEER_EN);
    pattern(out, sizeof(out), 0x3d);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    tx_send(qts, 0, TXCQ, DESC(0), SRC, 32);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 8);
    g_assert_cmpuint(psilcfg_rd(qts, 0xc700, 0x404), ==, 8);
    g_assert_cmphex(psilcfg_rd(qts, 0xc700, 0x403) & D2_DATA, ==, D2_DATA);

    psilcfg_wr(qts, 0xc700, 0x2, 0);
    g_assert_cmphex(psilcfg_rd(qts, 0xc700, 0x400), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, 0xc700, 0x408), ==, 0);
    g_assert_cmpuint(psilcfg_rd(qts, 0xc700, 0x404), ==, 0);
    g_assert_cmphex(psilcfg_rd(qts, 0xc700, 0x403) & D2_DATA, ==, 0);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 0);

    psilcfg_wr(qts, 0xc700, 0x2, 0x80000000);
    qtest_writel(qts, TCHANRT(0) + RT_PEER0, STATIC_XY(0, 8));
    qtest_writel(qts, TCHANRT(0) + RT_PEER_RT_EN, PEER_EN);
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 32, 8);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    pulse(qts, USART_G0, "dma-req-tx", 0);
    g_assert_cmpint(uart_drain(qts, UART0, got, sizeof(got)), ==, 8);
    g_assert_cmpmem(got, 8, out + 32, 8);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.2.5.5): an Rx teardown stops only at a FIFO
 * boundary, the event in service finishing its Y count, and after it
 * nothing more is processed until the host sets the channel up again.
 * UART0's source thread 0x4700, X 0 Y 4: one request moves 4 bytes;
 * paused, two more are counted; the teardown as TI Linux asks it
 * (PEER_RT_EN = ENABLE | TEARDOWN): ENABLE clears, TDOWN stays, the
 * counted events are not started (the UART keeps its 8 bytes, the byte
 * count stays at the one whole Y), the teardown marker ends the rchan's
 * queue. Later requests: nothing read. Set up again (RT_CTL EN,
 * PEER_RT_EN ENABLE, a new TR): a request reads the next 4 bytes.
 */
static void test_rx_teardown_boundary(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t in[12], got[8];
    uint32_t occ;
    uint64_t last = 0;

    uart_up(qts, UART0);
    rx_open(qts, 5, FDQ, RXQ, 0x4700, STATIC_XY(0, 4), PEER_EN);
    rx_give(qts, FDQ, RXQ, DESC(0), BUF, 16);
    pattern(in, sizeof(in), 0x19);
    uart_loop_in(qts, UART0, in, sizeof(in));
    pulse(qts, USART_G0, "dma-req", 0);
    g_assert_cmpuint(rx_level(qts, UART0), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 4);

    qtest_writel(qts, RCHANRT(5) + RT_PEER_RT_EN, PEER_EN | PEER_PAUSE);
    pulse(qts, USART_G0, "dma-req", 0);
    pulse(qts, USART_G0, "dma-req", 0);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT(5) + RT_PEER3)), ==,
                     2);
    qtest_writel(qts, RCHANRT(5) + RT_PEER_RT_EN, PEER_EN | PEER_TDOWN);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(5) + RT_PEER_RT_EN) &
                    (PEER_EN | PEER_TDOWN), ==, PEER_TDOWN);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, RCHANRT(5) + RT_PEER3)), ==,
                     0);
    g_assert_cmpuint(rx_level(qts, UART0), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 4);
    occ = ring_occ(qts, RXQ);
    g_assert_cmpuint(occ, >=, 1);
    for (uint32_t i = 0; i < occ; i++) {
        last = ring_pop(qts, RXQ);
    }
    g_assert_cmphex(last, ==, (5 << 4) | 1);

    pulse(qts, USART_G0, "dma-req", 0);
    pulse(qts, USART_G0, "dma-req", 0);
    g_assert_cmpuint(rx_level(qts, UART0), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 4);

    qtest_memset(qts, BUF + 0x100, 0, sizeof(got));
    rx_give(qts, FDQ, RXQ, DESC(1), BUF + 0x100, 4);
    qtest_writel(qts, RCHANRT(5) + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT(5) + RT_PEER_RT_EN, PEER_EN);
    pulse(qts, USART_G0, "dma-req", 0);
    g_assert_cmpuint(rx_level(qts, UART0), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_PEER4), ==, 8);
    qtest_memread(qts, BUF + 0x100, got, sizeof(got));
    g_assert_cmpmem(got, 4, in + 4, 4);
    qtest_quit(qts);
}

/*
 * A UART's PDMA channel @ch (@pdma; source thread @src, destination @src |
 * 0x8000), the UART at @u (TRM 10.3.1.1.1.3, .9-.11: the destination
 * channels write its THR, the source channels read its RHR, through the
 * PDMA's 32-bit write-only and read-only VBUSP masters; an 8 x 128-bit
 * data FIFO per destination channel; bursts of up to 64 bytes):
 *  - 192 bytes from two TRs of 96, Y 16: the channel's FIFO takes the
 *    first 96 and the second waits at the tchan until 32 are left; every
 *    byte reaches THR (and loops back), in order;
 *  - a write burst (BURST, X 0, Y 2): sample 0 to THR, sample 1 to FIFO +
 *    4 (IER);
 *  - Y 4 reads of RHR on each request;
 *  - a read burst (BURST, X 0, Y 17): sample 0 RHR, sample 1 IER, sample
 *    16 RHR again (64-byte windows, 10.3.1.2.4.4.1.1; HW-VERIFY in
 *    pdma_burst_access()).
 */
static void uart_channel(const char *pdma, int ch, uint32_t src, uint64_t u)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[192], got[200], in[10], wb[2] = { 0x3c, 0x05 }, b[25];
    int n = 0;

    uart_up(qts, u);
    tx_open(qts, 0, TXCQ, src | 0x8000, STATIC_XY(0, 16), PEER_EN);
    pattern(out, sizeof(out), 0x07 + ch);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC(0), 2, SRC, 96, TXCQ);
    ring_push(qts, 0, DESC(0));
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 96);
    for (int i = 0; i < 3; i++) {
        pulse(qts, pdma, "dma-req-tx", ch);
        n += uart_drain(qts, u, got + n, sizeof(got) - n);
    }
    g_assert_cmpint(n, ==, 48);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 96);
    pulse(qts, pdma, "dma-req-tx", ch);
    n += uart_drain(qts, u, got + n, sizeof(got) - n);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 192);
    for (int i = 0; i < 8; i++) {
        pulse(qts, pdma, "dma-req-tx", ch);
        n += uart_drain(qts, u, got + n, sizeof(got) - n);
    }
    g_assert_cmpint(n, ==, 192);
    g_assert_cmpmem(got, 192, out, 192);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC(0));

    qtest_writel(qts, TCHANRT(0) + RT_PEER0, STATIC_BURST | STATIC_XY(0, 2));
    qtest_memwrite(qts, SRC + 0x200, wb, sizeof(wb));
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 0x200, 2);
    pulse(qts, pdma, "dma-req-tx", ch);
    g_assert_cmpint(uart_drain(qts, u, got, sizeof(got)), ==, 1);
    g_assert_cmphex(got[0], ==, 0x3c);
    g_assert_cmphex(qtest_readl(qts, u + IER), ==, 0x05);
    qtest_writel(qts, u + IER, 0);

    rx_open(qts, 5, FDQ, RXQ, src, STATIC_XY(0, 4), PEER_EN);
    qtest_memset(qts, BUF, 0, sizeof(b) + 4);
    rx_give(qts, FDQ, RXQ, DESC(2), BUF, sizeof(b));
    pattern(in, sizeof(in), 0x51 + ch);
    uart_loop_in(qts, u, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts, u), ==, 10);
    pulse(qts, pdma, "dma-req", ch);
    pulse(qts, pdma, "dma-req", ch);
    g_assert_cmpuint(rx_level(qts, u), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 8);

    qtest_writel(qts, u + IER, 0x05);
    qtest_writel(qts, RCHANRT(5) + RT_PEER0, STATIC_BURST | STATIC_XY(0, 17));
    pulse(qts, pdma, "dma-req", ch);
    g_assert_cmpuint(rx_level(qts, u), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 25);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    qtest_memread(qts, BUF, b, sizeof(b));
    g_assert_cmpmem(b, 8, in, 8);
    g_assert_cmphex(b[8], ==, in[8]);
    g_assert_cmphex(b[9], ==, 0x05);
    g_assert_cmphex(b[24], ==, in[9]);
    qtest_quit(qts);
}

/* PDMA13 (PDMA_USART_G0) channel 0, MAIN_UART0 */
static void test_usart_g0_uart0(void)
{
    uart_channel(USART_G0, 0, 0x4700, UART0);
}

/* PDMA14 (PDMA_USART_G1) channel 0, MAIN_UART2 */
static void test_usart_g1_uart2(void)
{
    uart_channel(USART_G1, 0, 0x4702, UART2);
}

/* PDMA15 (PDMA_USART_G2) channel 0, MAIN_UART4 */
static void test_usart_g2_uart4(void)
{
    uart_channel(USART_G2, 0, 0x4704, UART4);
}

/* PDMA15 (PDMA_USART_G2) channel 5, MAIN_UART9 */
static void test_usart_g2_uart9(void)
{
    uart_channel(USART_G2, 5, 0x4709, UART9);
}

/* PF15-PF17: MCU_PDMA2 (MCU_PDMA_MISC_G2) X-Y channel 0, MCU_UART0 */
static void test_mcu_pdma2_uart(void)
{
    uart_channel(MCU_PDMA2, 0, 0x7300, MCU_UART0);
}

/*
 * A McSPI's PDMA channel @ch (@pdma; source thread @src, destination
 * @src | 0x8000) on McSPI channel 0 of the McSPI at @base, controller,
 * single channel, 8-bit words, its select held by FORCE, bit timing off
 * (each TX0 write shifts at once), an spi-logger target on its bus @bus
 * (TRM 10.3.1.1.1.1, .2, .7, .8: the destination channels write its TX
 * registers, the source channels read its RX registers, 32-bit VBUSP
 * masters, a 128-byte FIFO per destination channel, bursts in 64-byte
 * windows). Transmit-only for the writes (no received word to read),
 * transmit-receive for the reads:
 *  - 192 bytes from two TRs of 96, Y 16: the second TR waits until 32 are
 *    left; the logger sees all 192 in one select, in order;
 *  - a write burst (BURST, X 3, Y 3): sample 0 to TX0 (one word shifted),
 *    sample 2 to TX0 + 8 = CH1CONF;
 *  - Y 1 reads of RX0: the logger's answers;
 *  - a read burst (BURST, X 3, Y 2): sample 1 from RX0 + 4 = CH1CONF.
 */
#define SPI_SYSCONFIG       0x110
#define SPI_MODULCTRL       0x128
#define SPI_CHCONF(n)       (0x12c + 0x14 * (n))
#define SPI_CHCTRL(n)       (0x134 + 0x14 * (n))
#define SPI_TX(n)           (0x138 + 0x14 * (n))
#define SPI_RX(n)           (0x13c + 0x14 * (n))
/* WL 8, EPOL (select active low), DPE1, IS */
#define SPI_CONF            ((7u << 7) | (1u << 6) | (1u << 17) | (1u << 18))
#define SPI_FORCE           (1u << 20)
#define SPI_TX_ONLY         (2u << 12)
#define SPI_V1              0x00010380u     /* CH1CONF: DPE0, WL 8 */
#define SPI_V2              0x00020384u     /* CH1CONF: DPE1, WL 8, CLKD 1 */

static int64_t qom_int(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                         "{'path': %s, 'property': %s}}", path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static char *qom_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                         "{'path': %s, 'property': %s}}", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static char *hex(const uint8_t *b, int n)
{
    char *s = g_malloc0(2 * n + 1);

    for (int i = 0; i < n; i++) {
        sprintf(s + 2 * i, "%02x", b[i]);
    }
    return s;
}

static void spi_channel(const char *bus, uint64_t base, const char *pdma,
                        int ch, uint32_t src)
{
    QTestState *qts = qtest_initf(
        MACHINE " -global ti-mcspi.bit-timing=off "
        "-device spi-logger,id=l0,bus=%s,cs=0,pattern=a1b2c3d4e5f60718", bus);
    uint8_t out[192], b[10];
    uint32_t wb[3] = { 0xa7, 0x11111111, SPI_V1 };
    g_autofree char *want = NULL;
    g_autofree char *tx = NULL;
    g_autofree char *tx2 = NULL;

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    qtest_writel(qts, base + SPI_SYSCONFIG, 0x15 | (1u << 1));
    qtest_writel(qts, base + SPI_MODULCTRL, 1);
    qtest_writel(qts, base + SPI_CHCONF(0),
                 SPI_CONF | SPI_TX_ONLY | SPI_FORCE);
    qtest_writel(qts, base + SPI_CHCTRL(0), 1);

    tx_open(qts, 0, TXCQ, src | 0x8000, STATIC_XY(0, 16), PEER_EN);
    pattern(out, sizeof(out), 0x0b + ch);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC(0), 2, SRC, 96, TXCQ);
    ring_push(qts, 0, DESC(0));
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 96);
    for (int i = 0; i < 3; i++) {
        pulse(qts, pdma, "dma-req-tx", ch);
    }
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 96);
    pulse(qts, pdma, "dma-req-tx", ch);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 192);
    for (int i = 0; i < 8; i++) {
        pulse(qts, pdma, "dma-req-tx", ch);
    }
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_PEER4), ==, 192);
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmphex(ring_pop(qts, TXCQ), ==, DESC(0));
    qtest_writel(qts, base + SPI_CHCONF(0), SPI_CONF | SPI_TX_ONLY);
    g_assert_cmpint(qom_int(qts, "/machine/peripheral/l0", "transactions"),
                    ==, 1);
    tx = qom_str(qts, "/machine/peripheral/l0", "last-tx");
    want = hex(out, sizeof(out));
    g_assert_cmpstr(tx, ==, want);

    qtest_writel(qts, base + SPI_CHCONF(0),
                 SPI_CONF | SPI_TX_ONLY | SPI_FORCE);
    qtest_writel(qts, TCHANRT(0) + RT_PEER0, STATIC_BURST | STATIC_XY(3, 3));
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, SRC + 0x200 + 4 * i, wb[i]);
    }
    tx_send(qts, 0, TXCQ, DESC(1), SRC + 0x200, 12);
    pulse(qts, pdma, "dma-req-tx", ch);
    g_assert_cmphex(qtest_readl(qts, base + SPI_CHCONF(1)), ==, SPI_V1);
    qtest_writel(qts, base + SPI_CHCONF(0), SPI_CONF | SPI_TX_ONLY);
    g_assert_cmpint(qom_int(qts, "/machine/peripheral/l0", "transactions"),
                    ==, 2);
    tx2 = qom_str(qts, "/machine/peripheral/l0", "last-tx");
    g_assert_cmpstr(tx2, ==, "a7");

    /* transmit-receive, the channel disabled around the change */
    qtest_writel(qts, base + SPI_CHCTRL(0), 0);
    qtest_writel(qts, base + SPI_CHCONF(0), SPI_CONF | SPI_FORCE);
    qtest_writel(qts, base + SPI_CHCTRL(0), 1);
    rx_open(qts, 5, FDQ, RXQ, src, STATIC_XY(0, 1), PEER_EN);
    qtest_memset(qts, BUF, 0, sizeof(b) + 4);
    rx_give(qts, FDQ, RXQ, DESC(2), BUF, sizeof(b));
    qtest_writel(qts, base + SPI_TX(0), 0x11);
    pulse(qts, pdma, "dma-req", ch);
    qtest_writel(qts, base + SPI_TX(0), 0x22);
    pulse(qts, pdma, "dma-req", ch);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 2);

    qtest_writel(qts, base + SPI_CHCONF(1), SPI_V2);
    qtest_writel(qts, RCHANRT(5) + RT_PEER0, STATIC_BURST | STATIC_XY(3, 2));
    pulse(qts, pdma, "dma-req", ch);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 10);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    qtest_memread(qts, BUF, b, sizeof(b));
    g_assert_cmphex(b[0], ==, 0xa1);
    g_assert_cmphex(b[1], ==, 0xb2);
    g_assert_cmphex((uint32_t)ldl_le_p(b + 6), ==, SPI_V2);
    qtest_writel(qts, base + SPI_CHCONF(0), SPI_CONF);
    qtest_quit(qts);
}

/* PDMA9 (PDMA_SPI_G0) channel 0, MAIN_MCSPI0 */
static void test_spi_g0_mcspi0(void)
{
    spi_channel("main_spi0", 0x02100000ULL, SPI_G0, 0, 0x4600);
}

/* PDMA10 (PDMA_SPI_G1) channel 4, MAIN_MCSPI5 */
static void test_spi_g1_mcspi5(void)
{
    spi_channel("main_spi5", 0x02150000ULL, SPI_G1, 4, 0x4624);
}

/* PF1-PF3: MCU_PDMA0 (MCU_PDMA_MISC_G0) X-Y channel 0, MCU_MCSPI0 */
static void test_mcu_pdma0_mcspi0(void)
{
    spi_channel("mcu_spi0", 0x40300000ULL, MCU_PDMA0, 0, 0x7100);
}

/* MCU_PDMA1 (MCU_PDMA_MISC_G1) channel 0, MCU_MCSPI1 */
static void test_mcu_pdma1_mcspi1(void)
{
    spi_channel("mcu_spi1", 0x40310000ULL, MCU_PDMA1, 0, 0x7200);
}

/*
 * MCU_PDMA1 channel 4 (threads 0xf204 / 0x7204) on
 * MCU_MCSPI2's channel 0 (TX0 0x40320138, RX0 0x4032013c; Tables
 * 10-209/10-210), MCU_MCSPI2 the initiator of MAIN_MCSPI4 over the SoC's
 * internal link (TRM 5.5.25.3): the PDMA's write of 0xa5 to TX0 is the
 * word MCSPI4 receives, and the PDMA's read of RX0 is the word MCSPI4
 * sent back (0x3c).
 */
static void test_mcu_pdma1_mcspi2(void)
{
    QTestState *qts = boot(MACHINE " -global ti-mcspi.bit-timing=off");
    const uint64_t m2 = 0x40320000ULL, s4 = 0x02140000ULL;
    uint8_t one = 0xa5, b[4];

    qtest_writel(qts, m2 + SPI_SYSCONFIG, 0x15 | (1u << 1));
    qtest_writel(qts, s4 + SPI_SYSCONFIG, 0x15 | (1u << 1));
    qtest_writel(qts, s4 + SPI_CHCONF(0), SPI_CONF);
    qtest_writel(qts, s4 + SPI_CHCTRL(0), 1);
    qtest_writel(qts, s4 + SPI_TX(0), 0x3c);
    qtest_writel(qts, m2 + SPI_MODULCTRL, 1);
    qtest_writel(qts, m2 + SPI_CHCONF(0), SPI_CONF | SPI_FORCE);
    qtest_writel(qts, m2 + SPI_CHCTRL(0), 1);

    tx_open(qts, 0, TXCQ, 0xf204, STATIC_XY(0, 1), PEER_EN);
    rx_open(qts, 5, FDQ, RXQ, 0x7204, STATIC_XY(0, 1), PEER_EN);
    qtest_memset(qts, BUF, 0, sizeof(b));
    rx_give(qts, FDQ, RXQ, DESC(1), BUF, 1);
    qtest_memwrite(qts, SRC, &one, 1);
    tx_send(qts, 0, TXCQ, DESC(0), SRC, 1);
    pulse(qts, MCU_PDMA1, "dma-req-tx", 4);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_PEER4), ==, 1);
    g_assert_cmphex(qtest_readl(qts, s4 + SPI_RX(0)), ==, 0xa5);
    pulse(qts, MCU_PDMA1, "dma-req", 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 1);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    qtest_memread(qts, BUF, b, sizeof(b));
    g_assert_cmphex(b[0], ==, 0x3c);
    qtest_writel(qts, m2 + SPI_CHCONF(0), SPI_CONF);
    qtest_quit(qts);
}

/*
 * PF1-PF3, PF15-PF17, the MCAN mode channels of MCU_PDMA0 (MCU_MCAN0: Tx
 * thread 0xf104 to its Tx Buffer 0, Rx thread 0x7104 from its Rx Buffers
 * 0/1; Tables 10-207/10-208) and MCU_PDMA2 (MCU_MCAN1: Tx 0xf301, Rx
 * 0x7301; Tables 10-211/10-212), the two MCANs on one bus. Each way a
 * 24-byte packet (header + 16 bytes), Y 16: two fragments written in
 * linear 32-bit words into the sender's Tx Buffer 0 (the header once),
 * each handed to the MCAN (TXBTO); the receiver's filter puts ID 5 / 6
 * into Rx Buffer 0 with event code 2 (channel offset 0, Table 10-155);
 * its PDMA, Y 16 Z 2, reads both buffers into one 24-byte packet (the
 * second's header skipped) and gives them back (NDAT1 0).
 */
static void mcu_mcan_way(QTestState *qts, int tch, uint16_t cq,
                         uint32_t tx_thread, int rch, uint16_t fdq,
                         uint16_t rxq, uint32_t rx_thread, int from,
                         uint32_t id, int k)
{
    uint8_t pkt[24], got[32];
    uint64_t buf = BUF + 0x100 * k;

    rx_open(qts, rch, fdq, rxq, rx_thread, STATIC_XY(0, 16), PEER_EN);
    qtest_writel(qts, RCHANRT(rch) + RT_PEER1, 2);
    qtest_memset(qts, buf, 0, sizeof(got));
    rx_give(qts, fdq, rxq, DESC(2 * k + 1), buf, 24);
    tx_open(qts, tch, cq, tx_thread, STATIC_XY(0, 16), PEER_EN);
    stl_le_p(pkt, M_STD(id));
    stl_le_p(pkt + 4, M_DLC(8));
    pattern(pkt + 8, 16, 0x41 + k);
    qtest_memwrite(qts, SRC + 0x100 * k, pkt, sizeof(pkt));
    tx_send(qts, tch, cq, DESC(2 * k), SRC + 0x100 * k, sizeof(pkt));
    qtest_clock_step(qts, 100000);
    /*
     * The second frame comes a bottom-half chain after the first (the TX
     * event, ti-k3-pdma pdma_mcan_ev_bh()), between qtest commands
     */
    for (int i = 0; i < 100 &&
         qtest_readl(qts, RCHANRT(rch) + RT_BCNT) != 24; i++) {
        qtest_clock_step(qts, 1000);
    }

    g_assert_cmpuint(qtest_readl(qts, TCHANRT(tch) + RT_PEER4), ==, 24);
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_CORE(from) + M_TXBTO), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_MRAM(from)), ==, M_STD(id));
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_MRAM(from) + 8), ==,
                    (uint32_t)ldl_le_p(pkt + 16));
    g_assert_cmphex(qtest_readl(qts, MCU_MCAN_CORE(1 - from) + M_NDAT1), ==,
                    0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(rch) + RT_BCNT), ==, 24);
    g_assert_cmpuint(ring_occ(qts, rxq), ==, 1);
    qtest_memread(qts, buf, got, sizeof(got));
    g_assert_cmphex((uint32_t)ldl_le_p(got) & 0x1fffffff, ==, M_STD(id));
    g_assert_cmpmem(got + 8, 16, pkt + 8, 16);
    g_assert_cmphex(got[24], ==, 0);
}

static void test_mcu_mcan(void)
{
    QTestState *qts = boot(MCAN_MACHINE("mcan-mcu0-bus", "mcan-mcu1-bus"));
    const uint32_t sf0[] = { M_SF_RXB(6, 2, 0) };
    const uint32_t sf1[] = { M_SF_RXB(5, 2, 0) };

    mcan_up(qts, MCU_MCAN_CORE(0), MCU_MCAN_MRAM(0), sf0, 1);
    mcan_up(qts, MCU_MCAN_CORE(1), MCU_MCAN_MRAM(1), sf1, 1);
    /* MCU_MCAN0 -> MCU_MCAN1: MCU_PDMA0 writes, MCU_PDMA2 reads */
    mcu_mcan_way(qts, 0, TXCQ, 0xf104, 5, FDQ, RXQ, 0x7301, 0, 5, 0);
    /* MCU_MCAN1 -> MCU_MCAN0: MCU_PDMA2 writes, MCU_PDMA0 reads */
    mcu_mcan_way(qts, 4, TXCQ2, 0xf301, 6, FDQ2, RXQ2, 0x7104, 1, 6, 1);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.1.1.4): MCU_PDMA3 read bursts. Source channel 1
 * (thread 0x7401) reads MCU_ADC0's FIFO1 through its DMA window at
 * 0x40208200 (Table 10-213), static TR BURST, X 1 (16-bit samples), Y 20:
 * the burst's addresses step across the window, 64-byte sub-bursts, one
 * sample per 32-bit data phase (10.3.1.2.4.4.1.1). The ADC (TRM 12.1.1)
 * runs steps 0-7 continuously, AIN0-7 at different levels, into FIFO1,
 * with a DMA request at 20 words: the 20 samples arrive in step order,
 * none skipped or doubled.
 */
#define ADC0                0x40200000ULL
#define ADC_DMAENABLE_SET   0x038
#define ADC_CONTROL         0x040
#define ADC_STEPENABLE      0x054
#define ADC_STEPCONFIG(j)   (0x064 + 8 * (j))
#define ADC_FIFO1DMAREQ     0x0f8
#define ADC_CTL_ENABLE      (1U << 0)
#define ADC_CFG_INP(n)      ((uint32_t)(n) << 19)
#define ADC_CFG_SE          (8U << 15)          /* INM = REFN */
#define ADC_CFG_FIFO1       (1U << 26)
#define ADC_CFG_CONT        1U
#define ADC_T_STEP          250

static void test_mcu_pdma3_adc_burst(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t b[44];
    int i;

    rx_open(qts, 5, FDQ, RXQ, 0x7401, STATIC_BURST | STATIC_XY(1, 20),
            PEER_EN);
    qtest_memset(qts, BUF, 0, sizeof(b));
    rx_give(qts, FDQ, RXQ, DESC(0), BUF, 40);
    for (int j = 0; j < 8; j++) {
        g_autofree char *prop = g_strdup_printf("adc-ch%d", j);
        QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': '/machine/soc/mcu-adc0', "
                             "'property': %s, 'value': %d } }", prop,
                             0x100 * (j + 1) + j);

        g_assert(qdict_haskey(r, "return"));
        qobject_unref(r);
    }
    qtest_writel(qts, ADC0 + ADC_CONTROL, ADC_CTL_ENABLE);
    qtest_writel(qts, ADC0 + ADC_FIFO1DMAREQ, 19);
    qtest_writel(qts, ADC0 + ADC_DMAENABLE_SET, 0x2);
    for (int j = 0; j < 8; j++) {
        qtest_writel(qts, ADC0 + ADC_STEPCONFIG(j), ADC_CFG_SE |
                     ADC_CFG_INP(j) | ADC_CFG_FIFO1 | ADC_CFG_CONT);
    }
    qtest_writel(qts, ADC0 + ADC_STEPENABLE, 0x1fe);
    for (i = 0; i < 200 && !ring_occ(qts, RXQ); i++) {
        qtest_clock_step(qts, 4 * ADC_T_STEP);
    }
    g_assert_cmpint(i, <, 200);
    qtest_writel(qts, ADC0 + ADC_STEPENABLE, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, 40);
    g_assert_cmphex(ring_pop(qts, RXQ), ==, DESC(0));
    qtest_memread(qts, BUF, b, sizeof(b));
    for (int k = 0; k < 20; k++) {
        g_assert_cmphex(lduw_le_p(b + 2 * k), ==,
                        0x100 * (k % 8 + 1) + k % 8);
    }
    g_assert_cmphex(lduw_le_p(b + 40), ==, 0);
    qtest_quit(qts);
}

/*
 * (TRM 10.3.1.1.1.6): PDMA6 (PDMA_MCASP_G0) write and read
 * bursts, the use TI names for them (10.3.1.2.4.4.1.1: a burst "across a
 * FIFO region", e.g. a McASP's). Tx channel 0 (thread 0xc400) and Rx
 * channel 0 (0x4400) on McASP0's DATA port 0x02B08000 (Tables
 * 10-216/10-217), static TR BURST, X 3, Y 20: each request is 20 words
 * at addresses stepping over 64-byte windows of the DATA port, which
 * takes any of them as the port (TRM 12.5.2.3.11.1.3; HW-VERIFY in
 * hw/audio/ti-mcasp.c). McASP0 in loopback (serializer 0 to serializer
 * 1), the AFIFO on with WNUMEVT = RNUMEVT = 20: 40 words from memory go
 * out and come back in order, with no DMA error.
 */
#define MCASP0              0x02b00000ULL
#define MCASP_SLOT_NS       31250
#define MCASP_WORDS         40

static void test_mcasp_burst(void)
{
    QTestState *qts = boot(MACHINE);
    uint8_t out[MCASP_WORDS * 4], got[MCASP_WORDS * 4 + 4];
    const uint32_t tr = STATIC_BURST | STATIC_XY(3, 20);

    tx_open(qts, 0, TXCQ, 0xc400, tr, PEER_EN);
    rx_open(qts, 5, FDQ, RXQ, 0x4400, tr, PEER_EN);
    pattern(out, sizeof(out), 0x5a);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC(0), 1, SRC, sizeof(out), TXCQ);
    ring_push(qts, 0, DESC(0));
    rx_give(qts, FDQ, RXQ, DESC(1), BUF, sizeof(out));
    qtest_clock_step(qts, 1000);

    /* serializer 0 TX, 1 RX, loopback, 2-slot 32-bit frames */
    qtest_writel(qts, MCASP0 + 0x180, 0x1);             /* SRCTL0 */
    qtest_writel(qts, MCASP0 + 0x184, 0x2);             /* SRCTL1 */
    qtest_writel(qts, MCASP0 + 0x04c, 0x7);             /* DLBCTL */
    qtest_writel(qts, MCASP0 + 0x0b0, 0x20);            /* ACLKXCTL */
    qtest_writel(qts, MCASP0 + 0x0b4, 0x8000 | 23);     /* AHCLKXCTL */
    qtest_writel(qts, MCASP0 + 0x0ac, (2 << 7) | 0x2);  /* AFSXCTL */
    qtest_writel(qts, MCASP0 + 0x06c, (2 << 7) | 0x2);  /* AFSRCTL */
    qtest_writel(qts, MCASP0 + 0x0b8, 0x3);             /* XTDM */
    qtest_writel(qts, MCASP0 + 0x078, 0x3);             /* RTDM */
    qtest_writel(qts, MCASP0 + 0x0a8, 0x80f0);          /* XFMT */
    qtest_writel(qts, MCASP0 + 0x068, 0x80f0);          /* RFMT */
    qtest_writel(qts, MCASP0 + 0x0a4, 0xffffffff);      /* XMASK */
    qtest_writel(qts, MCASP0 + 0x064, 0xffffffff);      /* RMASK */
    /* WFIFOCTL / RFIFOCTL: ENA, NUMEVT 20, NUMDMA 1 */
    qtest_writel(qts, MCASP0 + 0x1000, (1 << 16) | (20 << 8) | 1);
    qtest_writel(qts, MCASP0 + 0x1008, (1 << 16) | (20 << 8) | 1);
    qtest_clock_step(qts, 1000);
    /* the Write FIFO's first request: one burst of 20 words came */
    g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x1004), >=, 20);
    qtest_writel(qts, MCASP0 + 0x0a0, 0x300);           /* XGBLCTL clocks */
    qtest_writel(qts, MCASP0 + 0x060, 0x7);             /* RGBLCTL */
    qtest_writel(qts, MCASP0 + 0x0a0, 0x700);           /* XSRCLR */
    qtest_clock_step(qts, 1000);
    qtest_writel(qts, MCASP0 + 0x060, 0xf);             /* RSMRST */
    qtest_writel(qts, MCASP0 + 0x0a0, 0xf00);           /* XSMRST */
    qtest_writel(qts, MCASP0 + 0x0a0, 0x1f00);          /* XFRST */
    for (int i = 0; i < MCASP_WORDS + 24; i++) {
        qtest_clock_step(qts, MCASP_SLOT_NS);
    }

    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(out), out, sizeof(out));
    g_assert_cmphex(got[sizeof(out)], ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, sizeof(out));
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(5) + RT_BCNT), ==, sizeof(out));
    g_assert_cmpuint(ring_occ(qts, TXCQ), ==, 1);
    g_assert_cmpuint(ring_occ(qts, RXQ), ==, 1);
    /* no DMA error either way (XSTAT / RSTAT DMAERR) */
    g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x0c0) & 0x80, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCASP0 + 0x080) & 0x80, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-pdma-doc-behav/rx-arbitration",
                   test_rx_arbitration);
    qtest_add_func("j784s4-pdma-doc-behav/tx-paired-only",
                   test_tx_paired_only);
    qtest_add_func("j784s4-pdma-doc-behav/tx-enable-gate",
                   test_tx_enable_gate);
    qtest_add_func("j784s4-pdma-doc-behav/tx-element-waits",
                   test_tx_element_waits);
    qtest_add_func("j784s4-pdma-doc-behav/burst-64bit", test_burst_64bit);
    qtest_add_func("j784s4-pdma-doc-behav/mcan-tx-y-max",
                   test_mcan_tx_y_max);
    qtest_add_func("j784s4-pdma-doc-behav/mcan-rx-y-max",
                   test_mcan_rx_y_max);
    qtest_add_func("j784s4-pdma-doc-behav/tx-disable", test_tx_disable);
    qtest_add_func("j784s4-pdma-doc-behav/tx-teardown-idle",
                   test_tx_teardown_idle);
    qtest_add_func("j784s4-pdma-doc-behav/tx-chan-reset",
                   test_tx_chan_reset);
    qtest_add_func("j784s4-pdma-doc-behav/rx-teardown-boundary",
                   test_rx_teardown_boundary);
    qtest_add_func("j784s4-pdma-doc-behav/usart-g0-uart0",
                   test_usart_g0_uart0);
    qtest_add_func("j784s4-pdma-doc-behav/usart-g1-uart2",
                   test_usart_g1_uart2);
    qtest_add_func("j784s4-pdma-doc-behav/usart-g2-uart4",
                   test_usart_g2_uart4);
    qtest_add_func("j784s4-pdma-doc-behav/usart-g2-uart9",
                   test_usart_g2_uart9);
    qtest_add_func("j784s4-pdma-doc-behav/mcu-pdma2-uart",
                   test_mcu_pdma2_uart);
    qtest_add_func("j784s4-pdma-doc-behav/spi-g0-mcspi0",
                   test_spi_g0_mcspi0);
    qtest_add_func("j784s4-pdma-doc-behav/spi-g1-mcspi5",
                   test_spi_g1_mcspi5);
    qtest_add_func("j784s4-pdma-doc-behav/mcu-pdma0-mcspi0",
                   test_mcu_pdma0_mcspi0);
    qtest_add_func("j784s4-pdma-doc-behav/mcu-pdma1-mcspi1",
                   test_mcu_pdma1_mcspi1);
    qtest_add_func("j784s4-pdma-doc-behav/mcu-pdma1-mcspi2",
                   test_mcu_pdma1_mcspi2);
    qtest_add_func("j784s4-pdma-doc-behav/mcu-mcan", test_mcu_mcan);
    qtest_add_func("j784s4-pdma-doc-behav/mcu-pdma3-adc-burst",
                   test_mcu_pdma3_adc_burst);
    qtest_add_func("j784s4-pdma-doc-behav/mcasp-burst", test_mcasp_burst);
    return g_test_run();
}
