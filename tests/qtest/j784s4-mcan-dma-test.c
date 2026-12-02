/*
 * QTests of the J784S4 MCAN DMA requests: the Extension Interface's
 * filter event pins and TX DMA requests (TRM SPRUJ52E 12.4.4.3.2.2), the
 * MCANSS's named GPIO outputs "fe" 0-2 and "tx-dma" 0-2. Each is a single
 * pulse, counted here by its rises (qtest_get_irq_raises()).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_mcan0 sends, main_mcan1 receives (one can-bus). The message RAM is
 * laid out as TI's PDMA_MCAN data FIFOs expect (TRM Tables 10-214 and
 * 10-215): Tx Buffers 0-2 at +0x000/0x048/0x090, Rx Buffers 0-5 from
 * +0x900 (channel k's ping-pong pair at +0x900 + k * 0x90), 64-byte data
 * fields (72-byte elements). Filters and the FIFOs above them.
 *
 * The pdma-* cases follow the pulses to the PDMAs' inputs (TRM 10.3.2,
 * the SoC's ti_j784s4_mcan_pdma()): each is counted in the PDMA thread's
 * DEBUG_2 EVENTCNT, read through the MAIN NAVSS PSI-L configuration proxy.
 * Index n 2 and 3 are mcu_mcan0 and mcu_mcan1 there.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static uint64_t SS(int n)
{
    return n < 2 ? 0x02700000ULL + n * 0x10000 :
                   0x40520000ULL + (n - 2) * 0x40000;
}

static uint64_t CORE(int n)
{
    return SS(n) + (n < 2 ? 0x1000 : 0x8000);
}

static uint64_t MRAM(int n)
{
    return n < 2 ? SS(n) + 0x8000 : SS(n) - 0x20000;
}

static const char *const PATH[] = {
    "/machine/soc/main-mcan0", "/machine/soc/main-mcan1",
};

#define CCCR    0x18
#define GFC     0x80
#define SIDFC   0x84
#define XIDFC   0x88
#define NDAT1   0x98
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXBC    0xac
#define RXESC   0xbc
#define TXBC    0xc0
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBCR   0xd4
#define TXBTO   0xd8
#define TXBCF   0xdc
#define TXEFC   0xf0

#define INIT    0x1
#define CCE     0x2
#define DAR     0x40

#define TXB_OFF  0x0000     /* TI's Tx data FIFOs, Table 10-214 */
#define RXB_OFF  0x0900     /* TI's Rx data FIFOs, Table 10-215 */
#define SIDF_OFF 0x1000
#define XIDF_OFF 0x1200
#define RXF0_OFF 0x1400
#define TXE_OFF  0x2c00
#define ELEM     72

#define STD(id)  ((uint32_t)(id) << 18)
#define XTD      (1u << 30)
#define DLC(n)   ((uint32_t)(n) << 16)

/* Standard filter element (TRM Table 12-374), SFEC 7: Rx Buffer */
#define SF_RXB(id, code, buf) \
    (7u << 27 | (uint32_t)(id) << 16 | (uint32_t)(code) << 6 | (buf))

static QTestState *start(int watch, const char *gpio)
{
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus "
                               "-global m_can.timing=instant");

    qtest_irq_intercept_out_named(q, PATH[watch], gpio);
    return q;
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

static uint32_t ram(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, MRAM(n) + off);
}

static void ram_wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, MRAM(n) + off, v);
}

/*
 * Configuration mode, TI's PDMA layout; lss/lse standard/extended filter
 * counts; 4 dedicated Tx Buffers, no Tx FIFO. Stays in INIT | CCE.
 */
static void config(QTestState *q, int n, unsigned lss, unsigned lse)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, SIDFC, SIDF_OFF | lss << 16);
    wr(q, n, XIDFC, XIDF_OFF | lse << 16);
    wr(q, n, RXF0C, RXF0_OFF | 16 << 16);
    wr(q, n, RXBC, RXB_OFF);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXEFC, TXE_OFF | 8 << 16);
    wr(q, n, TXBC, TXB_OFF | 4 << 16);
    wr(q, n, TXESC, 7);
}

static void run(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, cccr & ~(INIT | CCE));
}

/* one frame in dedicated Tx Buffer b, EFC set, then TXBAR */
static void txb(QTestState *q, int n, int b, uint32_t t0, uint32_t d0)
{
    ram_wr(q, n, TXB_OFF + b * ELEM, t0);
    ram_wr(q, n, TXB_OFF + b * ELEM + 4, 1u << 23 | DLC(4));
    ram_wr(q, n, TXB_OFF + b * ELEM + 8, d0);
    wr(q, n, TXBAR, 1u << b);
}

static void fe_count(QTestState *q, unsigned f0, unsigned f1, unsigned f2)
{
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, f0);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, f1);
    g_assert_cmpuint(qtest_get_irq_raises(q, 2), ==, f2);
    /* single pulses: each pin is low again */
    for (int k = 0; k < 3; k++) {
        g_assert_false(qtest_get_irq(q, k));
    }
}

/*
 * TI's ping-pong example (TRM Table 10-156): filter 0 and 1 both match ID
 * 5, filter event code 0x2 (FE1: PDMA channel offset 0, Rx buffer 0) and
 * 0x3 (FE1 | FE0: Rx buffer 1, Table 10-155). The pulse comes with the
 * frame stored in its buffer at TI's data FIFO address (12.4.4.3.7.1); a
 * buffer whose NDAT is set doesn't match (12.4.4.3.7.3), so the next
 * frame goes to the other one, and with both full to the Rx FIFO 0 (GFC
 * ANFS = 0) with no pulse. Clearing NDAT (the PDMA's hand-back,
 * 10.3.1.2.5.3.2) frees the buffer.
 */
static void test_fe_ping_pong(void)
{
    QTestState *q = start(1, "fe");

    config(q, 0, 0, 0);
    config(q, 1, 2, 0);
    ram_wr(q, 1, SIDF_OFF, SF_RXB(5, 2, 0));
    ram_wr(q, 1, SIDF_OFF + 4, SF_RXB(5, 3, 1));
    run(q, 0, 0);
    run(q, 1, 0);
    fe_count(q, 0, 0, 0);

    txb(q, 0, 0, STD(5), 0x11111111);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0x1);
    g_assert_cmphex(ram(q, 1, RXB_OFF), ==, STD(5));
    g_assert_cmphex(ram(q, 1, RXB_OFF + 8), ==, 0x11111111);
    fe_count(q, 0, 1, 0);

    txb(q, 0, 0, STD(5), 0x22222222);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0x3);
    g_assert_cmphex(ram(q, 1, RXB_OFF + ELEM + 8), ==, 0x22222222);
    fe_count(q, 1, 2, 0);

    /* both buffers full: no filter matches, Rx FIFO 0, no pulse */
    txb(q, 0, 0, STD(5), 0x33333333);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 8), ==, 0x33333333);
    fe_count(q, 1, 2, 0);

    /* buffer 0 handed back (NDAT1 bit 0 written 1): ping again */
    wr(q, 1, NDAT1, 0x1);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0x2);
    txb(q, 0, 0, STD(5), 0x44444444);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0x3);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 8), ==, 0x44444444);
    fe_count(q, 1, 3, 0);
    qtest_quit(q);
}

/*
 * EFID2[8:6] of an extended EFEC 7 element (TRM Table 12-375): code 0x4
 * (FE2, channel offset 1, Rx buffer 2) and code 0x7 (all three pins, Rx
 * buffer 5). SFID2[8:6] of an element that isn't SFEC 7 is part of the
 * second ID, no event; a debug message element (SFID2[10:9] != 0, "Debug
 * feature is not supported") rejects the frame, stores nothing and gives
 * no pulse (HW-VERIFY in m_can.c).
 */
static void test_fe_codes(void)
{
    QTestState *q = start(1, "fe");

    config(q, 0, 0, 0);
    config(q, 1, 2, 2);
    /* standard 0: range 0x10-0x1ff to FIFO 0 (SFID2 bits 8:6 all set) */
    ram_wr(q, 1, SIDF_OFF, 0u << 30 | 1u << 27 | 0x10 << 16 | 0x1ff);
    /* standard 1: ID 0x300, Rx Buffer, debug message A, code 0x7 */
    ram_wr(q, 1, SIDF_OFF + 4, 7u << 27 | 0x300 << 16 | 1 << 9 | 7 << 6);
    /* extended 0: ID 0x1234567, buffer 2, code 0x4 */
    ram_wr(q, 1, XIDF_OFF, 7u << 29 | 0x1234567);
    ram_wr(q, 1, XIDF_OFF + 4, 4 << 6 | 2);
    /* extended 1: ID 0x0abcdef, buffer 5, code 0x7 */
    ram_wr(q, 1, XIDF_OFF + 8, 7u << 29 | 0x0abcdef);
    ram_wr(q, 1, XIDF_OFF + 12, 7 << 6 | 5);
    run(q, 0, 0);
    run(q, 1, 0);

    txb(q, 0, 0, STD(0x20), 0x01010101);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    fe_count(q, 0, 0, 0);

    txb(q, 0, 1, STD(0x300), 0x02020202);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    fe_count(q, 0, 0, 0);

    txb(q, 0, 2, XTD | 0x1234567, 0x03030303);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1u << 2);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 2 * ELEM), ==, XTD | 0x1234567);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 2 * ELEM + 8), ==, 0x03030303);
    fe_count(q, 0, 0, 1);

    txb(q, 0, 3, XTD | 0x0abcdef, 0x04040404);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1u << 2 | 1u << 5);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM + 8), ==, 0x04040404);
    fe_count(q, 1, 1, 2);
    qtest_quit(q);
}

/*
 * TX DMA request k: "a pending message is transmitted (see MCAN_TXBRP)"
 * (TRM 12.4.4.3.2.2), one pulse per frame sent from Tx Buffer 0-2; Tx
 * Buffer 3 has none ("TX DMA channels [31:3]" not supported, 12.4.4.1.2).
 * The PDMA's refill and TXBAR write send the buffer again (10.3.1.2.4.4.2).
 * A cancelled request (TXBCF) and a DAR transmission without an
 * acknowledge (TXBCF, no TXBTO) give no pulse (HW-VERIFY in m_can.c).
 */
static void test_tx_dma(void)
{
    QTestState *q = start(0, "tx-dma");

    config(q, 0, 0, 0);
    config(q, 1, 0, 0);
    run(q, 0, 0);
    run(q, 1, 0);

    for (int b = 0; b < 4; b++) {
        txb(q, 0, b, STD(0x40 + b), 0x10101010 * b);
        g_assert_cmphex(rd(q, 0, TXBTO) & (1u << b), ==, 1u << b);
    }
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 4);
    fe_count(q, 1, 1, 1);

    /* the refill of buffer 1 and TXBAR: sent again, a second pulse */
    txb(q, 0, 1, STD(0x51), 0x5a5a5a5a);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 5);
    fe_count(q, 1, 2, 1);

    /* a cancelled request: TXBCF, no pulse */
    wr(q, 0, CCCR, INIT);
    txb(q, 0, 0, STD(0x60), 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0x1);
    wr(q, 0, TXBCR, 0x1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBCF) & 0x1, ==, 0x1);
    run(q, 0, 0);
    fe_count(q, 1, 2, 1);

    /* DAR with nobody to acknowledge (main_mcan1 in INIT): no pulse */
    wr(q, 1, CCCR, INIT);
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, CCCR, INIT | CCE | DAR);
    run(q, 0, DAR);
    txb(q, 0, 2, STD(0x62), 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO) & 0x4, ==, 0);
    g_assert_cmphex(rd(q, 0, TXBCF) & 0x4, ==, 0x4);
    fe_count(q, 1, 2, 1);
    qtest_quit(q);
}

/*
 * The PDMA side: the MAIN NAVSS's PSI-L configuration proxy (CMDA 0x100,
 * CMDB 0x104, WDATA 0x108, RDATA 0x140), the thread's global enable
 * (word 0x2), RT_ENABLE (word 0x408) and DEBUG_2 (word 0x403, EVENTCNT
 * 19:16; TRM Tables 10-172 / 10-196).
 */
#define PSILCFG         0x31f78000ULL
#define PSIL_GO         (1u << 31)
#define PSIL_READ       (1u << 30)
#define PEER_ENABLE     0x2
#define PDMA_DEBUG_2    0x403
#define PDMA_RT_ENABLE  0x408
#define PDMA_EN         (1u << 31)
#define DST             0x8000
/* PDMA_MCAN (PDMA5) thread of Rx channel c is 0x470a + c */
#define PDMA_MCAN(c)    (0x470a + (c))
#define MISC_G0(c)      (0x7100 + (c))     /* MCU_PDMA0 */
#define MISC_G2(c)      (0x7300 + (c))     /* MCU_PDMA2 */

static QTestState *start_bus(const char *a, const char *b)
{
    return qtest_initf("-object can-bus,id=canbus "
                       "-machine j784s4-evm,mcan-%s-bus=canbus,"
                       "mcan-%s-bus=canbus -global m_can.timing=instant",
                       a, b);
}

static void psil_wr(QTestState *q, uint32_t thread, uint32_t word,
                    uint32_t v)
{
    qtest_writel(q, PSILCFG + 0x104, 0xfu << 28 | word);
    qtest_writel(q, PSILCFG + 0x108, v);
    qtest_writel(q, PSILCFG + 0x100, PSIL_GO | thread);
    g_assert_cmphex(qtest_readl(q, PSILCFG + 0x100), ==, thread);
}

static uint32_t psil_rd(QTestState *q, uint32_t thread, uint32_t word)
{
    qtest_writel(q, PSILCFG + 0x104, 0xfu << 28 | word);
    qtest_writel(q, PSILCFG + 0x100, PSIL_GO | PSIL_READ | thread);
    g_assert_cmphex(qtest_readl(q, PSILCFG + 0x100), ==, PSIL_READ | thread);
    return qtest_readl(q, PSILCFG + 0x140);
}

/* thread on: global enable, then RT_ENABLE.ENABLE (Table 10-182/10-206) */
static void pdma_on(QTestState *q, uint32_t thread)
{
    psil_wr(q, thread, PEER_ENABLE, PDMA_EN);
    psil_wr(q, thread, PDMA_RT_ENABLE, PDMA_EN);
    g_assert_cmphex(psil_rd(q, thread, PDMA_RT_ENABLE) & PDMA_EN, ==,
                    PDMA_EN);
}

static unsigned evcnt(QTestState *q, uint32_t thread)
{
    return (psil_rd(q, thread, PDMA_DEBUG_2) >> 16) & 0xf;
}

static void ev3(QTestState *q, uint32_t t, unsigned e0, unsigned e1,
                unsigned e2)
{
    g_assert_cmpuint(evcnt(q, t), ==, e0);
    g_assert_cmpuint(evcnt(q, t + 1), ==, e1);
    g_assert_cmpuint(evcnt(q, t + 2), ==, e2);
}

/*
 * main_mcan0 sends, main_mcan1 receives. main_mcan0's TX_DMA_OUT_k to
 * PDMA_MCAN Tx channel 0x8000 + k (Table 10-214), main_mcan1's FE_OUT_k
 * to Rx channel 3 + k (Table 10-215). Filter 0: ID 5, code 0x2 (FE1),
 * Rx Buffer 0; filter 1: ID 6, code 0x7 (FE2-0), Rx Buffer 1. Each pulse
 * is one counted request (TRM 10.3.1.2.3.2, trigger "Pulse"); on the Rx
 * side the pins of a filter event are one code, counted on the channel
 * it names (Table 10-155: 0x2 channel offset 0, 0x7 offset 2); a thread
 * whose RT_ENABLE.ENABLE is clear "ignores all future DMA events" (Table
 * 10-206): Tx channel 0x8002 is left off until the last frame.
 */
static void test_pdma_main(void)
{
    QTestState *q = start_bus("main0", "main1");

    pdma_on(q, DST | PDMA_MCAN(0));
    pdma_on(q, DST | PDMA_MCAN(1));
    for (int k = 0; k < 3; k++) {
        pdma_on(q, PDMA_MCAN(3 + k));
    }
    config(q, 0, 0, 0);
    config(q, 1, 2, 0);
    ram_wr(q, 1, SIDF_OFF, SF_RXB(5, 2, 0));
    ram_wr(q, 1, SIDF_OFF + 4, SF_RXB(6, 7, 1));
    run(q, 0, 0);
    run(q, 1, 0);
    ev3(q, DST | PDMA_MCAN(0), 0, 0, 0);
    ev3(q, PDMA_MCAN(3), 0, 0, 0);

    /* Tx Buffer 0, ID 5: TX_DMA_OUT_0 and main_mcan1's FE_OUT_1 */
    txb(q, 0, 0, STD(5), 0x11111111);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0x1);
    ev3(q, DST | PDMA_MCAN(0), 1, 0, 0);
    ev3(q, PDMA_MCAN(3), 1, 0, 0);
    /* main_mcan0's own Rx channels 0-2 saw nothing (not enabled either) */
    ev3(q, PDMA_MCAN(0), 0, 0, 0);

    /* Tx Buffer 1, ID 6: TX_DMA_OUT_1; code 0x7: all three FE pins */
    txb(q, 0, 1, STD(6), 0x22222222);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0x3);
    ev3(q, DST | PDMA_MCAN(0), 1, 1, 0);
    ev3(q, PDMA_MCAN(3), 1, 0, 1);

    /* Tx Buffer 2 while its PDMA thread is off: the pulse is ignored */
    txb(q, 0, 2, STD(0x70), 0x33333333);
    g_assert_cmphex(rd(q, 0, TXBTO) & 0x4, ==, 0x4);
    ev3(q, DST | PDMA_MCAN(0), 1, 1, 0);
    pdma_on(q, DST | PDMA_MCAN(2));
    txb(q, 0, 2, STD(0x71), 0x44444444);
    ev3(q, DST | PDMA_MCAN(0), 1, 1, 1);
    qtest_quit(q);
}

/*
 * mcu_mcan0 and mcu_mcan1 on one bus. MCU_MCAN0: TX_DMA_OUT_k to
 * MCU_PDMA_MISC_G0 Tx channel 0x8004 + k (Table 10-207), FE_OUT_k to Rx
 * channel 4 + k (Table 10-208); MCU_MCAN1: MCU_PDMA_MISC_G2 Tx 0x8001 + k
 * (Table 10-211), Rx 1 + k (Table 10-212). mcu_mcan0 sends ID 5 from Tx
 * Buffer 0, mcu_mcan1 takes it with code 0x4 (FE2: channel offset 1,
 * Table 10-155); mcu_mcan1 sends ID 6 from Tx Buffer 1, mcu_mcan0 takes it
 * with code 0x2 (FE1: channel offset 0).
 */
static void test_pdma_mcu(void)
{
    QTestState *q = start_bus("mcu0", "mcu1");

    for (int k = 0; k < 3; k++) {
        pdma_on(q, DST | MISC_G0(4 + k));
        pdma_on(q, MISC_G0(4 + k));
        pdma_on(q, DST | MISC_G2(1 + k));
        pdma_on(q, MISC_G2(1 + k));
    }
    config(q, 2, 1, 0);
    config(q, 3, 1, 0);
    ram_wr(q, 2, SIDF_OFF, SF_RXB(6, 2, 0));
    ram_wr(q, 3, SIDF_OFF, SF_RXB(5, 4, 2));
    run(q, 2, 0);
    run(q, 3, 0);

    txb(q, 2, 0, STD(5), 0x55555555);
    g_assert_cmphex(rd(q, 3, NDAT1), ==, 0x4);
    g_assert_cmphex(ram(q, 3, RXB_OFF + 2 * ELEM + 8), ==, 0x55555555);
    ev3(q, DST | MISC_G0(4), 1, 0, 0);
    ev3(q, MISC_G2(1), 0, 1, 0);
    ev3(q, DST | MISC_G2(1), 0, 0, 0);
    ev3(q, MISC_G0(4), 0, 0, 0);

    txb(q, 3, 1, STD(6), 0x66666666);
    g_assert_cmphex(rd(q, 2, NDAT1), ==, 0x1);
    ev3(q, DST | MISC_G2(1), 0, 1, 0);
    ev3(q, MISC_G0(4), 1, 0, 0);
    ev3(q, DST | MISC_G0(4), 1, 0, 0);
    ev3(q, MISC_G2(1), 0, 1, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-dma/fe-ping-pong", test_fe_ping_pong);
    qtest_add_func("/j784s4-mcan-dma/fe-codes", test_fe_codes);
    qtest_add_func("/j784s4-mcan-dma/tx-dma", test_tx_dma);
    qtest_add_func("/j784s4-mcan-dma/pdma-main", test_pdma_main);
    qtest_add_func("/j784s4-mcan-dma/pdma-mcu", test_pdma_mcu);
    return g_test_run();
}
