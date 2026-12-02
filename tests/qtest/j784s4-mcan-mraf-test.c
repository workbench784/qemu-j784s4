/*
 * QTests of J784S4 MCAN behaviour:
 * a Tx Handler Message RAM read failure (IR.MRAF) puts the node into
 * Restricted Operation (CCCR.ASM), TRM SPRUJ52E 12.4.4.3.3.5 and
 * register workbook sheet 155 MCAN_IR[17].
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_mcan0 sends, main_mcan1 receives (one can-bus); the message RAM
 * layout is j784s4-mcan-func-test's apart from main_mcan0's Tx buffers.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static uint64_t SS(int n)
{
    return 0x02700000ULL + n * 0x10000;
}

static uint64_t CORE(int n)
{
    return SS(n) + 0x1000;
}

static uint64_t MRAM(int n)
{
    return SS(n) + 0x8000;
}

#define CCCR    0x18
#define NBTP    0x1c
#define IR      0x50
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXBC    0xac
#define RXF1C   0xb0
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
#define ASM     0x4

#define IR_MRAF (1u << 17)

#define SIDF_OFF 0x0000
#define XIDF_OFF 0x0200
#define RXF0_OFF 0x0400
#define RXF1_OFF 0x1600
#define RXB_OFF  0x2800
#define TXE_OFF  0x3a00
#define TXB_OFF  0x3b00
#define ELEM     72             /* T0, T1 and 64 data bytes (TXESC 7) */

/* the RAM: 4352 32-bit words (sheet 155 MCAN_MSGMEM_RAM_RAM_REG_j) */
#define MRAM_END 0x4400
/* two dedicated Tx buffers: 0 whole in the RAM, 1 with T0/T1 only inside */
#define TXB_EDGE (MRAM_END - 8 - ELEM)

/* 500 kbit/s at the 80 MHz cclk: NBRP 0, NTSEG1 138, NTSEG2 19 (160 tq) */
#define NBTP_500K   (138 << 8 | 19)

#define STD(id)     ((uint32_t)(id) << 18)
#define DLC(n)      ((uint32_t)(n) << 16)

static QTestState *start(void)
{
    return qtest_init("-object can-bus,id=canbus "
                      "-machine j784s4-evm,mcan-main0-bus=canbus,"
                      "mcan-main1-bus=canbus -global m_can.timing=instant");
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

/* configuration with the given Tx buffers, then normal operation */
static void config_run(QTestState *q, int n, uint32_t txbc)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, SIDFC, SIDF_OFF);
    wr(q, n, XIDFC, XIDF_OFF);
    wr(q, n, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, n, RXF1C, RXF1_OFF | 64 << 16);
    wr(q, n, RXBC, RXB_OFF);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXEFC, TXE_OFF | 32 << 16);
    wr(q, n, TXBC, txbc);
    wr(q, n, TXESC, 7);
    wr(q, n, CCCR, 0);
}

/*
 * IR.MRAF is set as well when the Tx Handler fails to fetch a
 * message from the Message RAM; the frame is then not sent and the MCAN
 * enters Restricted Operation Mode, which the host leaves by clearing
 * CCCR.ASM (sheet 155 IR[17]; TRM 12.4.4.3.3.5). Buffer 1
 * lies with its data field past the RAM (HW-VERIFY at m_can_tx_ram_fail():
 * the request stays pending); buffer 0, just below it, is sent as usual.
 */
static void test_tx_mraf_asm(void)
{
    QTestState *q = start();
    uint64_t b0 = MRAM(0) + TXB_EDGE, b1 = b0 + ELEM;

    config_run(q, 0, TXB_EDGE | 2 << 16);
    config_run(q, 1, TXB_OFF | 32 << 24);
    g_assert_cmphex(rd(q, 0, TXBC), ==, TXB_EDGE | 2 << 16);

    /* buffer 0 lies in the RAM: sent, no failure */
    qtest_writel(q, b0, STD(0x120));
    qtest_writel(q, b0 + 4, DLC(8));
    qtest_writel(q, b0 + 8, 0x44332211);
    qtest_writel(q, b0 + 12, 0x88776655);
    wr(q, 0, TXBAR, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & ASM, ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);

    /* buffer 1: T0/T1 in the RAM, its data field past it */
    qtest_writel(q, b1, STD(0x121));
    qtest_writel(q, b1 + 4, DLC(8));
    wr(q, 0, TXBAR, 2);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, IR_MRAF);
    g_assert_cmphex(rd(q, 0, CCCR) & (ASM | INIT), ==, ASM);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 2);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);    /* nothing sent */

    /* the host resets ASM: the Tx Handler retries and fails again */
    wr(q, 0, IR, IR_MRAF);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, 0);
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, IR_MRAF);
    g_assert_cmphex(rd(q, 0, CCCR) & ASM, ==, ASM);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 2);

    /* cancelled: ASM reset by the host now stays reset */
    wr(q, 0, TXBCR, 2);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 2);
    wr(q, 0, IR, IR_MRAF);
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & ASM, ==, 0);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, 0);

    /* and buffer 0 is sent again outside Restricted Operation */
    wr(q, 0, TXBAR, 1);
    g_assert_cmphex(rd(q, 0, TXBTO) & 1, ==, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_machine("j784s4-evm")) {
        qtest_add_func("/j784s4-mcan-mraf/tx-mraf-asm", test_tx_mraf_asm);
    }
    return g_test_run();
}
