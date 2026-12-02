/*
 * QTest: J784S4 behaviours of the McSPI target modes and
 * the PDMA (TRM SPRUJ52E 10.3) that no other qtest showed.
 *
 * The PDMA thread registers are reached as software reaches them: through
 * the MAIN NAVSS PSI-L configuration proxy (TRM 10.2.8.2.2.4, workbook
 * PSILCFG: CMDA 0x100 BUSY 31 / DIR 30 (read) / TOUT 29 / thread 15:0,
 * CMDB 0x104 byte enables 31:28 / word 15:0, WDATA 0x108, RDATA 0x140); a
 * thread that does not exist ends the transaction with CMDA.TOUT.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- PDMA through the PSI-L configuration proxy ---- */

#define PSILCFG         0x31f78000ULL
#define CMDA            0x100
#define CMDB            0x104
#define WDATA           0x108
#define RDATA           0x140
#define CMDA_BUSY       (1u << 31)
#define CMDA_READ       (1u << 30)
#define CMDA_TOUT       (1u << 29)

/* PDMA thread words (TRM 10.3.1.3, Tables 10-164..10-206) */
#define W_ENABLE        0x2         /* global ENABLE, bit 31 */
#define W_STATIC_TR     0x400
#define W_BYTE_COUNT    0x404
#define W_RT_ENABLE     0x408
#define RT_ENABLE       (1u << 31)
#define RT_PAUSE        (1u << 29)
#define RT_IDLE         (1u << 1)

/* PDMA_USART_G0 channel 0: source thread 0x4700 (TRM Table 10-141) */
#define USART_SRC       0x4700

static bool psil(QTestState *qts, uint32_t thread, uint32_t word, bool read,
                 uint32_t *val)
{
    uint32_t a;

    if (!read) {
        qtest_writel(qts, PSILCFG + WDATA, *val);
    }
    qtest_writel(qts, PSILCFG + CMDB, (0xfu << 28) | word);
    qtest_writel(qts, PSILCFG + CMDA, CMDA_BUSY | (read ? CMDA_READ : 0) |
                 thread);
    for (int i = 0; i < 100 && (qtest_readl(qts, PSILCFG + CMDA) & CMDA_BUSY);
         i++) {
        qtest_clock_step(qts, 10000);
    }
    a = qtest_readl(qts, PSILCFG + CMDA);
    g_assert_cmphex(a & CMDA_BUSY, ==, 0);
    if (read && !(a & CMDA_TOUT)) {
        *val = qtest_readl(qts, PSILCFG + RDATA);
    }
    return !(a & CMDA_TOUT);
}

static uint32_t psil_rd(QTestState *qts, uint32_t thread, uint32_t word)
{
    uint32_t v = 0;

    g_assert_true(psil(qts, thread, word, true, &v));
    return v;
}

static void psil_wr(QTestState *qts, uint32_t thread, uint32_t word,
                    uint32_t v)
{
    g_assert_true(psil(qts, thread, word, false, &v));
}

static bool thread_exists(QTestState *qts, uint32_t thread)
{
    uint32_t v = 0;

    return psil(qts, thread, W_ENABLE, true, &v);
}

/*
 * TRM 10.3.1.1.1.1-11, 10.3.2, Tables 10-141, 10-207..10-227:
 * the channel counts of the PDMAs, Tx (destination thread | 0x8000) / Rx
 * (source thread): PDMA_MCASP_G0 5/5, PDMA_SPI_G0 and G1 16/16,
 * PDMA_USART_G0 2/2, G1 2/2, G2 (PDMA15) 6/6, PDMA_MCAN (PDMA5) 54/54,
 * MCU_PDMA_MISC_G0 7/7, G1 8/8, G2 4/4, MCU_PDMA_ADC 0/4: the first and
 * last thread of each answer, the thread after the last does not.
 * HW-VERIFY(dma): PDMA_MCASP_G0 has 5 channels each way (0x4400-0x4404);
 * TI: Tables 10-216/10-217 list 3, 10.3.1.1.1.6 leaves the count blank,
 * TI Linux 11.02.18 k3-psil-j784s4.c lists McASP0-4; check: PSILCFG proxy
 * read of word 0x2 of threads 0x4404 and 0x4405 (TOUT on the absent one).
 */
static void test_pdma_channel_counts(void)
{
    static const struct {
        uint32_t first, ntx, nrx;
        bool gap_after;     /* the next thread belongs to no PDMA */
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
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(p); i++) {
        uint32_t rx = p[i].first, tx = p[i].first | 0x8000;

        g_test_message("PDMA threads 0x%04x: %u Tx, %u Rx", p[i].first,
                       p[i].ntx, p[i].nrx);
        g_assert_true(thread_exists(qts, rx));
        g_assert_true(thread_exists(qts, rx + p[i].nrx - 1));
        if (p[i].ntx) {
            g_assert_true(thread_exists(qts, tx));
            g_assert_true(thread_exists(qts, tx + p[i].ntx - 1));
        } else {
            g_assert_false(thread_exists(qts, tx));
        }
        if (p[i].gap_after) {
            g_assert_false(thread_exists(qts, rx + p[i].nrx));
            g_assert_false(thread_exists(qts, tx + MAX(p[i].ntx, 1)));
        }
    }
    qtest_quit(qts);
}

/*
 * Tables 10-182, 10-206 RT_ENABLE.IDLE, read-only: IDLE "can
 * only become set if PAUSE is set or ENABLE is cleared": a source thread,
 * globally enabled, reads IDLE while RT ENABLE is 0 and while it is
 * paused, not while it runs; a write of the bit does not stick.
 * HW-VERIFY(dma): IDLE reads 0 while the thread's global ENABLE (word 0x2)
 * is 0 (its reset value 0h); TI: Tables 10-182/10-206 give the reset 0h,
 * silent on IDLE with the global enable off; check: PSILCFG proxy read of
 * word 0x408 of thread 0x4700 after reset, then after word 0x2 = 80000000h.
 */
static void test_pdma_idle(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==, 0);
    psil_wr(qts, USART_SRC, W_ENABLE, 0x80000000);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==, RT_IDLE);
    psil_wr(qts, USART_SRC, W_RT_ENABLE, RT_ENABLE | RT_IDLE);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==, RT_ENABLE);
    psil_wr(qts, USART_SRC, W_RT_ENABLE, RT_ENABLE | RT_PAUSE);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==,
                    RT_ENABLE | RT_PAUSE | RT_IDLE);
    psil_wr(qts, USART_SRC, W_RT_ENABLE, 0);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==, RT_IDLE);
    psil_wr(qts, USART_SRC, W_ENABLE, 0);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==, 0);
    qtest_quit(qts);
}

/*
 * Tables 10-174/10-198 BYTE_COUNT: write-to-decrement, the
 * count wraps; (10.3.1.2.5.6, Table 10-164): a 1 -> 0 of the global
 * ENABLE resets the channel: BYTE_COUNT, STATIC_TR and RT_ENABLE read 0.
 * HW-VERIFY(dma): BYTE_COUNT wraps modulo 2^32 on a decrement past 0;
 * TI: Tables 10-174/10-198 "write-to-decrement", silent on going below
 * 0; check: PSILCFG proxy write of 5 to word 0x404 of thread 0x4700 after
 * reset, then read it (FFFFFFFBh).
 */
static void test_pdma_byte_count(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(psil_rd(qts, USART_SRC, W_BYTE_COUNT), ==, 0);
    psil_wr(qts, USART_SRC, W_ENABLE, 0x80000000);
    psil_wr(qts, USART_SRC, W_BYTE_COUNT, 5);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_BYTE_COUNT), ==, 0xfffffffb);
    psil_wr(qts, USART_SRC, W_BYTE_COUNT, 0xfffffff0);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_BYTE_COUNT), ==, 0xb);
    psil_wr(qts, USART_SRC, W_BYTE_COUNT, 0xb);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_BYTE_COUNT), ==, 0);

    /* channel reset by the global ENABLE's fall */
    psil_wr(qts, USART_SRC, W_BYTE_COUNT, 0x10);
    psil_wr(qts, USART_SRC, W_STATIC_TR, 0x03000004);
    psil_wr(qts, USART_SRC, W_RT_ENABLE, RT_ENABLE | RT_PAUSE);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_STATIC_TR), ==, 0x03000004);
    psil_wr(qts, USART_SRC, W_ENABLE, 0);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_BYTE_COUNT), ==, 0);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_STATIC_TR), ==, 0);
    g_assert_cmphex(psil_rd(qts, USART_SRC, W_RT_ENABLE), ==, 0);
    qtest_quit(qts);
}

/* ---- McSPI target (peripheral) mode over the internal link ---- */

/*
 * MCSPI3 is the initiator of MCU_MCSPI1 (TRM 5.5.25.3, MCU_SPI1_CTRL
 * SPI1_LINKDIS 0 at reset); registers TRM 12.1.5.5, workbook sheet 157.
 */
#define MCSPI3          0x02130000ULL
#define MCU_MCSPI1      0x40310000ULL

#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))

#define MOD_SINGLE      (1u << 0)
#define WL(b)           (((b) - 1) << 7)
#define EPOL            (1u << 6)
#define RX_ONLY         (1u << 12)
#define TX_ONLY         (2u << 12)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define FORCE           (1u << 20)
#define PINS            (IS | DPE1)

#define EOT             (1u << 2)
#define I_TX_UNDERFLOW0 (1u << 1)

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static QTestState *spi_start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-mcspi.bit-timing=off");

    wr(qts, MCSPI3, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI1, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    return qts;
}

/* One 8-bit word from MCSPI3 channel 0, its select held by FORCE. */
static uint32_t iword(QTestState *qts, uint32_t tx)
{
    uint32_t conf = WL(8) | EPOL | PINS, rx;

    wr(qts, MCSPI3, CHCONF(0), conf | FORCE);
    wr(qts, MCSPI3, CHCTRL(0), 1);
    wr(qts, MCSPI3, TX(0), tx);
    rx = rd(qts, MCSPI3, RX(0));
    wr(qts, MCSPI3, CHCTRL(0), 0);
    wr(qts, MCSPI3, CHCONF(0), conf);
    return rx;
}

/*
 * TRM 12.1.5.3.4.3, peripheral transmit-only, CHCONF TRM 2:
 * each word written to TX0 goes out to the initiator; EOT at each word.
 */
static void test_target_tx_only(void)
{
    QTestState *qts = spi_start();

    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | EPOL | PINS | TX_ONLY);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI1, TX(0), 0x5a);
    g_assert_cmphex(iword(qts, 0x11), ==, 0x5a);
    g_assert_true(rd(qts, MCU_MCSPI1, CHSTAT(0)) & EOT);
    wr(qts, MCU_MCSPI1, TX(0), 0xa5);
    g_assert_cmphex(iword(qts, 0x22), ==, 0xa5);
    g_assert_true(rd(qts, MCU_MCSPI1, CHSTAT(0)) & EOT);
    qtest_quit(qts);
}

/*
 * TRM 12.1.5.3.4.4, peripheral receive-only, CHCONF TRM 1: the
 * words from the initiator reach RX0; TX0 is loaded into the shift
 * register at every word, the same word again when TX0 was not written,
 * which raises TX0_UNDERFLOW without stopping the reception.
 */
static void test_target_rx_only(void)
{
    QTestState *qts = spi_start();

    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | EPOL | PINS | RX_ONLY);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI1, TX(0), 0x77);
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    g_assert_cmphex(iword(qts, 0x11), ==, 0x77);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x11);
    g_assert_false(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_UNDERFLOW0);
    g_assert_cmphex(iword(qts, 0x12), ==, 0x77);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_UNDERFLOW0);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x12);
    g_assert_cmphex(iword(qts, 0x13), ==, 0x77);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x13);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-mcspi-target-pdma/pdma/channel-counts",
                   test_pdma_channel_counts);
    qtest_add_func("/j784s4-mcspi-target-pdma/pdma/idle", test_pdma_idle);
    qtest_add_func("/j784s4-mcspi-target-pdma/pdma/byte-count", test_pdma_byte_count);
    qtest_add_func("/j784s4-mcspi-target-pdma/mcspi/target-tx-only",
                   test_target_tx_only);
    qtest_add_func("/j784s4-mcspi-target-pdma/mcspi/target-rx-only",
                   test_target_rx_only);
    return g_test_run();
}
