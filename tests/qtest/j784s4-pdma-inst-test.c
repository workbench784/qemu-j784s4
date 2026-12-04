/*
 * QTest: data through each J784S4 PDMA instance that has a peripheral
 * model behind it (hw/dma/ti-k3-pdma.c, one device type for every PDMA)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TRM SPRUJ52E 10.3.1.1.1 gives every PDMA instance the same parts: one
 * write unit and one read unit (32-bit VBUSP masters towards the
 * peripherals), bursts in 64-byte windows on the channel types that
 * allow them, and an 8 x 128-bit data FIFO per channel.
 * tests/qtest/ti-k3-pdma-test.c shows them on PDMA13 (PDMA_USART_G0,
 * MAIN_UART0) and PDMA9 (PDMA_SPI_G0, MCSPI0); this file runs the same
 * shapes on the other instances, each on its first X-Y channel (thread
 * numbers: Table 5-71 and the channel tables of 10.3.2):
 *
 *   PDMA14  pdma-usart-g1     0x4702 / 0xc702  MAIN_UART2
 *   PDMA15  pdma-usart-g2     0x4704 / 0xc704  MAIN_UART4
 *   MCU_PDMA2 mcu-pdma-misc-g2 0x7300 / 0xf300 MCU_UART0
 *   MCU_PDMA0 mcu-pdma-misc-g0 0x7100 / 0xf100 MCU_MCSPI0 channel 0
 *   MCU_PDMA1 mcu-pdma-misc-g1 0x7200 / 0xf200 MCU_MCSPI1 channel 0
 *   PDMA10  pdma-spi-g1       0x4624 / 0xc624  MCSPI5 channel 0
 *   PDMA9   pdma-spi-g0       0x4600 / 0xc600  MCSPI0 channel 0 (the
 *           destination FIFO depth and the bursts only)
 *   PDMA13  pdma-usart-g0     0x4700 / 0xc700  MAIN_UART0 (the burst
 *           write only)
 *
 * The other channels of PDMA14 and PDMA15 (UART2-3 and UART4-9, one
 * channel each, 10.3.1.1.1.10-11) run the X-Y cases too: channel n of an
 * instance is its n-th request input ("dma-req" / "dma-req-tx" n), its
 * threads the instance's first + n, its FIFO the UART at the first one's
 * address + n * 0x10000 (10.3.2):
 *
 *   PDMA14  0x4703 / 0xc703  MAIN_UART3
 *   PDMA15  0x4705-0x4709 / 0xc705-0xc709  MAIN_UART5-9
 *
 * UART instances: the UART runs in internal loopback and not in DMA mode,
 * so the test drives the PDMA's request inputs ("dma-req" n, "dma-req-tx"
 * n) itself, as ti-k3-pdma/tx-xy and rx-xy do. McSPI instances: the xy
 * case lets the McSPI's own DMAW / DMAR requests move the data (an
 * spi-logger target answers), as ti-k3-pdma/mcspi0-xy does; the FIFO and
 * burst cases drive the request inputs with the McSPI channel disabled
 * (its request lines stay low then).
 *
 * Every thread is paired with a MAIN NAVSS UDMAP channel (tchan 0, rchan
 * 5; PSI-L is one thread space, Table 5-71), set up as TI's Linux does it
 * (k3-udma.c udma_start()): TISCI RM_UDMAP_*_CH_CFG and RM_PSIL_PAIR, the
 * static TR to PEER0 (X 26:24, Y 11:0, BURST 31), EN to RT_CTL, ENABLE to
 * PEER_RT_EN (PEER8). PEER4 is the PDMA thread's byte count.
 *
 * Burst mode (10.3.1.2.4.4.1.1) as the model has it (HW-VERIFY(dma) at
 * pdma_burst_access()): element k of a request at the FIFO address
 * + 4 * (k mod 16). The cases show the address increment on the
 * registers that follow the data register: a UART's IER after RHR / THR,
 * a McSPI's CH1CONF and CH1STAT after RX0 (TX0 + 8 = CH1CONF).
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

#define NAVSS_DEV           280
#define RINGACC_DEV         315
#define DEV_UDMAP           319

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
#define PEER_PAUSE          (1U << 29)
#define STATIC_XY(x, y)     (((uint32_t)(x) << 24) | (y))
#define STATIC_BURST        (1U << 31)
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

/* UART (TRM 12.1.6, 32-bit register stride) */
enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, DLH = 0x04, IER = 0x04, FCR = 0x08,
    EFR = 0x08, LCR = 0x0c, MCR = 0x10, LSR = 0x14, MDR1 = 0x20,
    RXFIFO_LVL = 0x64,
};
#define LSR_DR              0x01
/* a character at 115200 8N1 takes about 87 us; this lets 32 go */
#define CHARS_32_NS         (3 * 1000 * 1000)

/* McSPI (TRM 12.1.5) */
#define SPI_SYSCONFIG       0x110
#define SPI_MODULCTRL       0x128
#define SPI_CHCONF0         0x12c
#define SPI_CHSTAT0         0x130
#define SPI_CHCTRL0         0x134
#define SPI_TX0             0x138
#define SPI_RX0             0x13c
#define SPI_CHCONF1         0x140
#define SPI_CHSTAT1         0x144
#define SPI_FORCE           (1u << 20)
#define SPI_CONF            ((7u << 7) | (1u << 6) | (1u << 17) | (1u << 18) | \
                             SPI_FORCE)   /* WL 8, EPOL, DPE1, IS, FORCE */
#define SPI_DMAW            (1u << 14)
#define SPI_DMAR            (1u << 15)

typedef struct Inst {
    const char *name;           /* TRM instance name, lower case */
    const char *path;           /* the PDMA model */
    int line;                   /* the channel: request input number */
    uint32_t src;               /* its source thread */
    uint64_t base;              /* the peripheral */
    bool uart;
    const char *bus;            /* McSPI: its SSI bus */
} Inst;

static const Inst inst_pdma13 = {
    "pdma13", "/machine/soc/pdma-usart-g0", 0, 0x4700, 0x02800000ULL, true,
};
static const Inst inst_pdma14 = {
    "pdma14", "/machine/soc/pdma-usart-g1", 0, 0x4702, 0x02820000ULL, true,
};
static const Inst inst_pdma15 = {
    "pdma15", "/machine/soc/pdma-usart-g2", 0, 0x4704, 0x02840000ULL, true,
};
/* PDMA14 channel 1, PDMA15 channels 1-5 */
static const Inst inst_uart_chans[] = {
    { "pdma14-ch1", "/machine/soc/pdma-usart-g1", 1, 0x4703, 0x02830000ULL,
      true },
    { "pdma15-ch1", "/machine/soc/pdma-usart-g2", 1, 0x4705, 0x02850000ULL,
      true },
    { "pdma15-ch2", "/machine/soc/pdma-usart-g2", 2, 0x4706, 0x02860000ULL,
      true },
    { "pdma15-ch3", "/machine/soc/pdma-usart-g2", 3, 0x4707, 0x02870000ULL,
      true },
    { "pdma15-ch4", "/machine/soc/pdma-usart-g2", 4, 0x4708, 0x02880000ULL,
      true },
    { "pdma15-ch5", "/machine/soc/pdma-usart-g2", 5, 0x4709, 0x02890000ULL,
      true },
};
static const Inst inst_mcu_pdma2 = {
    "mcu-pdma2", "/machine/soc/mcu-pdma-misc-g2", 0, 0x7300, 0x40a00000ULL,
    true,
};
static const Inst inst_mcu_pdma0 = {
    "mcu-pdma0", "/machine/soc/mcu-pdma-misc-g0", 0, 0x7100, 0x40300000ULL,
    false, "mcu_spi0",
};
static const Inst inst_mcu_pdma1 = {
    "mcu-pdma1", "/machine/soc/mcu-pdma-misc-g1", 0, 0x7200, 0x40310000ULL,
    false, "mcu_spi1",
};
static const Inst inst_pdma9 = {
    "pdma9", "/machine/soc/pdma-spi-g0", 0, 0x4600, 0x02100000ULL,
    false, "main_spi0",
};
static const Inst inst_pdma10 = {
    "pdma10", "/machine/soc/pdma-spi-g1", 4, 0x4624, 0x02150000ULL,
    false, "main_spi5",
};

#define DST(p)              ((p)->src | 0x8000)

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

static QTestState *start(const char *more)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,offscope-alarm=off %s",
                                  more);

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

static void pattern(uint8_t *b, int n, uint8_t seed)
{
    for (int i = 0; i < n; i++) {
        b[i] = (uint8_t)(seed + 13 * i);
    }
}

/* 115200 8N1, 16x mode, FIFOs on and cleared, internal loopback */
static void uart_up(QTestState *qts, const Inst *p)
{
    qtest_writel(qts, p->base + LCR, 0x80);
    qtest_writel(qts, p->base + DLL, 26);
    qtest_writel(qts, p->base + DLH, 0);
    qtest_writel(qts, p->base + LCR, 0xbf);
    qtest_writel(qts, p->base + EFR, 0x10);
    qtest_writel(qts, p->base + LCR, 0x03);
    qtest_writel(qts, p->base + FCR, 0x07);
    qtest_writel(qts, p->base + MCR, 0x10);
    qtest_writel(qts, p->base + MDR1, 0);
}

/* @n bytes into THR; they loop back into the RX FIFO */
static void uart_loop_in(QTestState *qts, const Inst *p, const uint8_t *b,
                         int n)
{
    for (int i = 0; i < n; i++) {
        qtest_writel(qts, p->base + THR, b[i]);
    }
    qtest_clock_step(qts, CHARS_32_NS * ((n + 31) / 32));
}

static unsigned rx_level(QTestState *qts, const Inst *p)
{
    return qtest_readl(qts, p->base + RXFIFO_LVL) & 0xff;
}

/* what has looped back so far into @b (at most @max bytes) */
static int uart_drain(QTestState *qts, const Inst *p, uint8_t *b, int max)
{
    int n = 0;

    qtest_clock_step(qts, CHARS_32_NS);
    while (n < max && (qtest_readl(qts, p->base + LSR) & LSR_DR)) {
        b[n++] = qtest_readl(qts, p->base + RHR) & 0xff;
    }
    return n;
}

/* one rising edge on the channel's request input, the line left low */
static void pulse(QTestState *qts, const Inst *p, const char *line)
{
    qtest_set_irq_in(qts, p->path, line, p->line, 1);
    qtest_set_irq_in(qts, p->path, line, p->line, 0);
    qtest_clock_step(qts, 100000);
}

/* rchan RCH in TR mode paired with the source thread, static TR @xy */
static void rx_setup(QTestState *qts, const Inst *p, uint32_t xy)
{
    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, RCH, RXQ));
    g_assert_true(rx_flow_cfg(qts, RCH, RXQ, FDQ));
    g_assert_true(psil_pair(qts, p->src, 0x9000 + RCH));
    qtest_writel(qts, RCHANRT + RT_PEER0, xy);
    g_assert_cmphex(qtest_readl(qts, RCHANRT + RT_PEER0), ==, xy);
    qtest_writel(qts, RCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, RCHANRT + RT_PEER_RT_EN, PEER_EN);
}

/* tchan TCH (split TR) paired with the destination thread, static TR @xy */
static void tx_setup(QTestState *qts, const Inst *p, uint32_t xy,
                     uint32_t peer)
{
    g_assert_true(ring_cfg(qts, TCH, DMA_MEM + 0xa000));
    g_assert_true(ring_cfg(qts, TXCQ, DMA_MEM + 0xb000));
    g_assert_true(tx_tr_ch_cfg(qts, TCH, TXCQ));
    g_assert_true(psil_pair(qts, 0x1000 + TCH, DST(p)));
    qtest_writel(qts, TCHANRT + RT_PEER0, xy);
    g_assert_cmphex(qtest_readl(qts, TCHANRT + RT_PEER0), ==, xy);
    qtest_writel(qts, TCHANRT + RT_CTL, RT_CTL_EN);
    qtest_writel(qts, TCHANRT + RT_PEER_RT_EN, peer);
}

static uint32_t tx_bcnt(QTestState *qts)
{
    return qtest_readl(qts, TCHANRT + RT_BCNT);
}

static uint32_t tx_peer_bytes(QTestState *qts)
{
    return qtest_readl(qts, TCHANRT + RT_PEER4);
}

/*
 * The write unit and the destination channel's data FIFO (TRM 10.3.1.1.1:
 * one write unit, a 32-bit write-only master; an 8 x 128-bit FIFO per
 * destination channel; 10.3.1.2.4.4.1): what the tchan sends waits in the
 * channel's 128 bytes; each request writes Y = 16 elements of one byte to
 * the peripheral's data register. A second TR of 96 bytes does not fit
 * beside the first (96 + 96 > 128, and 48 + 96 > 128 after three
 * requests): the tchan holds it (BCNT stays 96) until the fourth request
 * has left 32 bytes. On a UART (loopback) the bytes written come back in
 * order; on a McSPI (channel disabled, nothing shifted) the thread's byte
 * count shows the writes.
 */
static void test_tx_xy(const void *opaque)
{
    const Inst *p = opaque;
    QTestState *qts = start("");
    uint8_t out[192], got[200];
    int n = 0;

    if (p->uart) {
        uart_up(qts, p);
    }
    tx_setup(qts, p, STATIC_XY(0, 16), PEER_EN);
    pattern(out, sizeof(out), 0x07 + p->line);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 2, SRC, 96, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);

    /* no request: the FIFO holds the first TR, the second waits */
    g_assert_cmpuint(tx_bcnt(qts), ==, 96);
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 0);
    if (p->uart) {
        n += uart_drain(qts, p, got + n, sizeof(got) - n);
        g_assert_cmpint(n, ==, 0);
    }

    /* three requests: 48 written, 48 held; 48 + 96 still does not fit */
    for (int i = 0; i < 3; i++) {
        pulse(qts, p, "dma-req-tx");
        if (p->uart) {
            n += uart_drain(qts, p, got + n, sizeof(got) - n);
        }
    }
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 48);
    g_assert_cmpuint(tx_bcnt(qts), ==, 96);
    /* the fourth: 32 held, the second TR goes in */
    pulse(qts, p, "dma-req-tx");
    if (p->uart) {
        n += uart_drain(qts, p, got + n, sizeof(got) - n);
    }
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 64);
    g_assert_cmpuint(tx_bcnt(qts), ==, 192);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);
    /* eight more: all 192 bytes written, nothing more after */
    for (int i = 0; i < 8; i++) {
        pulse(qts, p, "dma-req-tx");
        if (p->uart) {
            n += uart_drain(qts, p, got + n, sizeof(got) - n);
        }
    }
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 192);
    pulse(qts, p, "dma-req-tx");
    if (p->uart) {
        n += uart_drain(qts, p, got + n, sizeof(got) - n);
        g_assert_cmpint(n, ==, 192);
        g_assert_cmpmem(got, 192, out, 192);
    }
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 192);
    qtest_quit(qts);
}

/*
 * The read unit (TRM 10.3.1.1.1: one read unit, a 32-bit read-only
 * master; 10.3.1.2.5.3.1) on a UART instance: each request makes Y = 4
 * reads of one byte from RHR towards the rchan, byte-packed. With no TR
 * descriptor in the free queue the bursts stay in the source channel's
 * 128-byte FIFO (10.3.1.1.1): a second request is read in beside the
 * first; both go once the descriptor comes.
 */
static void test_uart_rx_xy(const void *opaque)
{
    const Inst *p = opaque;
    QTestState *qts = start("");
    uint8_t in[12], got[16];

    uart_up(qts, p);
    rx_setup(qts, p, STATIC_XY(0, 4));
    qtest_memset(qts, BUF, 0, 16);
    pattern(in, sizeof(in), 0x31 + p->src);
    uart_loop_in(qts, p, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts, p), ==, 12);

    /* no request yet: nothing read */
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts, p), ==, 12);

    /* no descriptor: both bursts taken into the channel's FIFO */
    pulse(qts, p, "dma-req");
    g_assert_cmpuint(rx_level(qts, p), ==, 8);
    pulse(qts, p, "dma-req");
    g_assert_cmpuint(rx_level(qts, p), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);

    /* a TR of 8 bytes: the two held bursts */
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts, p), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 8);
    qtest_memread(qts, BUF, got, 16);
    g_assert_cmpmem(got, 8, in, 8);
    g_assert_cmphex(got[8], ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);

    /* the last 4 bytes into a second TR */
    trpd_write(qts, DESC + 0x400, 1, BUF + 8, 4, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC + 0x400);
    pulse(qts, p, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts, p), ==, 0);
    qtest_memread(qts, BUF, got, 16);
    g_assert_cmpmem(got, 12, in, 12);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 12);
    qtest_quit(qts);
}

/*
 * A burst read on a UART instance (static TR BURST, TRM
 * 10.3.1.2.4.4.1.1): the address increments by one 32-bit data phase per
 * sample, in 64-byte windows that start again at the FIFO address. X 0
 * (1-byte samples), Y 17: sample 0 is RHR, sample 1 IER's low byte,
 * sample 16 RHR again: two characters leave the RX FIFO, where without
 * BURST all 17 reads would pop it.
 */
static void test_uart_rx_burst(const void *opaque)
{
    const Inst *p = opaque;
    QTestState *qts = start("");
    uint8_t in[20], got[20];

    uart_up(qts, p);
    qtest_writel(qts, p->base + IER, 0x05);
    rx_setup(qts, p, STATIC_BURST | STATIC_XY(0, 17));
    qtest_memset(qts, BUF, 0, sizeof(got));
    pattern(in, sizeof(in), 0x41 + p->src);
    uart_loop_in(qts, p, in, sizeof(in));
    g_assert_cmpuint(rx_level(qts, p), ==, 20);

    trpd_write(qts, DESC, 1, BUF, 17, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    pulse(qts, p, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(rx_level(qts, p), ==, 18);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 17);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmphex(got[0], ==, in[0]);
    g_assert_cmphex(got[1], ==, 0x05);
    g_assert_cmphex(got[16], ==, in[1]);
    g_assert_cmphex(got[17], ==, 0);
    qtest_quit(qts);
}

/*
 * A burst write on a UART instance: X 0, Y 2, one request. Sample 0 goes
 * to THR (one character loops back), sample 1 to the next data phase's
 * address, IER, in the low byte lane; without BURST both would go to
 * THR.
 */
static void test_uart_tx_burst(const void *opaque)
{
    const Inst *p = opaque;
    QTestState *qts = start("");
    static const uint8_t out[2] = { 0x5a, 0x05 };
    uint8_t got[4];
    int n;

    uart_up(qts, p);
    g_assert_cmphex(qtest_readl(qts, p->base + IER) & 0x0f, ==, 0);
    tx_setup(qts, p, STATIC_BURST | STATIC_XY(0, 2), PEER_EN);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC, 1, SRC, sizeof(out), TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(tx_bcnt(qts), ==, 2);
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 0);

    pulse(qts, p, "dma-req-tx");
    n = uart_drain(qts, p, got, sizeof(got));
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 2);
    g_assert_cmpint(n, ==, 1);
    g_assert_cmphex(got[0], ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, p->base + IER) & 0x0f, ==, 0x05);
    qtest_quit(qts);
}

/*
 * The write and the read unit of a McSPI instance, the McSPI's own DMA
 * requests the triggers (the shape of ti-k3-pdma/mcspi0-xy): channel 0
 * with DMAW and DMAR, 8 bytes queued on the tchan. While the destination
 * thread is paused the write request is counted and nothing is written;
 * unpaused, the 8 bytes go out in one select, in order, and the target's
 * 8 answers arrive in memory through the source thread.
 */
static void test_spi_xy(const void *opaque)
{
    const Inst *p = opaque;
    g_autofree char *more = g_strdup_printf(
        "-global ti-mcspi.bit-timing=off "
        "-device spi-logger,id=l0,bus=%s,cs=0,pattern=a1b2c3d4e5f60718",
        p->bus);
    g_autofree char *want = NULL;
    g_autofree char *tx = NULL;
    QTestState *qts = start(more);
    uint8_t out[8], got[12];
    static const uint8_t ans[8] = {
        0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6, 0x07, 0x18,
    };
    QDict *r;

    /* rchan RCH <- the source thread, an 8-byte TR */
    rx_setup(qts, p, STATIC_XY(0, 1));
    qtest_memset(qts, BUF, 0, sizeof(got));
    trpd_write(qts, DESC, 1, BUF, 8, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);

    /* tchan TCH -> the destination thread, paused, the 8 bytes queued */
    tx_setup(qts, p, STATIC_XY(0, 1), PEER_EN | PEER_PAUSE);
    pattern(out, sizeof(out), 0x5a + p->line);
    qtest_memwrite(qts, SRC, out, sizeof(out));
    trpd_write(qts, DESC + 0x400, 1, SRC, 8, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC + 0x400);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(tx_bcnt(qts), ==, 8);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 0);

    /* channel 0 with DMAW and DMAR: one write request, counted */
    qtest_writel(qts, p->base + SPI_SYSCONFIG, 0x15 | (1u << 1));
    qtest_writel(qts, p->base + SPI_MODULCTRL, 1);
    qtest_writel(qts, p->base + SPI_CHCONF0, SPI_CONF | SPI_DMAW | SPI_DMAR);
    qtest_writel(qts, p->base + SPI_CHCTRL0, 1);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(EVENTCNT(qtest_readl(qts, TCHANRT + RT_PEER3)), ==, 1);
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 0);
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
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 8);
    qtest_memread(qts, BUF, got, sizeof(got));
    g_assert_cmpmem(got, 8, ans, 8);
    g_assert_cmphex(got[8], ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(TXCQ) + RING_OCC), ==, 1);

    /* the target saw the 8 bytes in one select, in order */
    qtest_writel(qts, p->base + SPI_CHCONF0, SPI_CONF & ~SPI_FORCE);
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '/machine/peripheral/l0', "
                  "'property': 'last-tx'}}");
    tx = g_strdup(qdict_get_str(r, "return"));
    qobject_unref(r);
    want = g_strdup_printf("%02x%02x%02x%02x%02x%02x%02x%02x", out[0],
                           out[1], out[2], out[3], out[4], out[5], out[6],
                           out[7]);
    g_assert_cmpstr(tx, ==, want);
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '/machine/peripheral/l0', "
                  "'property': 'transactions'}}");
    g_assert_cmpint(qdict_get_int(r, "return"), ==, 1);
    qobject_unref(r);
    qtest_quit(qts);
}

/*
 * A burst read on a McSPI instance: X 3 (4-byte samples), Y 3, one
 * request (driven by the test; the channel is disabled, DMAR clear).
 * Sample 0 is RX0, samples 1 and 2 the next two data phases: CH1CONF and
 * CH1STAT. Without BURST all three would read RX0.
 */
static void test_spi_rx_burst(const void *opaque)
{
    const Inst *p = opaque;
    QTestState *qts = start("");
    uint32_t conf, stat;

    qtest_writel(qts, p->base + SPI_CHCONF1, SPI_CONF & ~SPI_FORCE);
    conf = qtest_readl(qts, p->base + SPI_CHCONF1);
    stat = qtest_readl(qts, p->base + SPI_CHSTAT1);
    g_assert_cmphex(conf, !=, 0);
    g_assert_cmphex(conf, !=, qtest_readl(qts, p->base + SPI_RX0));

    rx_setup(qts, p, STATIC_BURST | STATIC_XY(3, 3));
    qtest_memset(qts, BUF, 0, 16);
    trpd_write(qts, DESC, 1, BUF, 12, RXQ);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 0);

    pulse(qts, p, "dma-req");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_BCNT), ==, 12);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT + RT_PEER4), ==, 12);
    g_assert_cmphex(qtest_readl(qts, BUF + 4), ==, conf);
    g_assert_cmphex(qtest_readl(qts, BUF + 8), ==, stat);
    g_assert_cmphex(qtest_readl(qts, BUF + 12), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + RING_OCC), ==, 1);
    qtest_quit(qts);
}

/*
 * A burst write on a McSPI instance: X 3, Y 3, one request (driven by
 * the test; the channel is disabled, DMAW clear). Sample 0 goes to TX0,
 * sample 1 to the next data phase (RX0, read-only) and sample 2 to the
 * one after, CH1CONF, which then reads as when the same value is written
 * directly. Without BURST all three would go to TX0.
 */
static void test_spi_tx_burst(const void *opaque)
{
    const Inst *p = opaque;
    QTestState *qts = start("");
    const uint32_t v = SPI_CONF & ~SPI_FORCE;
    uint32_t conf;

    qtest_writel(qts, p->base + SPI_CHCONF1, v);
    conf = qtest_readl(qts, p->base + SPI_CHCONF1);
    qtest_writel(qts, p->base + SPI_CHCONF1, 0);
    g_assert_cmphex(qtest_readl(qts, p->base + SPI_CHCONF1), !=, conf);

    tx_setup(qts, p, STATIC_BURST | STATIC_XY(3, 3), PEER_EN);
    qtest_writel(qts, SRC, 0xa5);
    qtest_writel(qts, SRC + 4, 0);
    qtest_writel(qts, SRC + 8, v);
    trpd_write(qts, DESC, 1, SRC, 12, TXCQ);
    qtest_writeq(qts, RING_FIFO(TCH) + 0x200 + 0x1f8, DESC);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(tx_bcnt(qts), ==, 12);
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 0);
    g_assert_cmphex(qtest_readl(qts, p->base + SPI_CHCONF1), !=, conf);

    pulse(qts, p, "dma-req-tx");
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(tx_peer_bytes(qts), ==, 12);
    g_assert_cmphex(qtest_readl(qts, p->base + SPI_CHCONF1), ==, conf);
    qtest_quit(qts);
}

static void add(const Inst *p, const char *what, GTestDataFunc fn)
{
    g_autofree char *path = g_strdup_printf("j784s4-pdma-inst/%s/%s",
                                            p->name, what);

    qtest_add_data_func(path, p, fn);
}

int main(int argc, char **argv)
{
    static const Inst *const uarts[] = {
        &inst_pdma14, &inst_pdma15, &inst_mcu_pdma2,
    };
    static const Inst *const spis[] = {
        &inst_mcu_pdma0, &inst_mcu_pdma1, &inst_pdma10,
    };

    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < ARRAY_SIZE(uarts); i++) {
        add(uarts[i], "tx-xy", test_tx_xy);
        add(uarts[i], "rx-xy", test_uart_rx_xy);
        add(uarts[i], "rx-burst", test_uart_rx_burst);
        add(uarts[i], "tx-burst", test_uart_tx_burst);
    }
    add(&inst_pdma13, "tx-burst", test_uart_tx_burst);
    for (int i = 0; i < ARRAY_SIZE(inst_uart_chans); i++) {
        add(&inst_uart_chans[i], "tx-xy", test_tx_xy);
        add(&inst_uart_chans[i], "rx-xy", test_uart_rx_xy);
    }
    for (int i = 0; i < ARRAY_SIZE(spis); i++) {
        add(spis[i], "xy", test_spi_xy);
        add(spis[i], "tx-fifo", test_tx_xy);
        add(spis[i], "rx-burst", test_spi_rx_burst);
        add(spis[i], "tx-burst", test_spi_tx_burst);
    }
    add(&inst_pdma9, "tx-fifo", test_tx_xy);
    add(&inst_pdma9, "rx-burst", test_spi_rx_burst);
    add(&inst_pdma9, "tx-burst", test_spi_tx_burst);
    return g_test_run();
}
