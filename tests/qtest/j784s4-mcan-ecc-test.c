/*
 * QTests of the J784S4 MCAN message RAM ECC aggregators and of the MCAN
 * interrupt lines to the R5 cores' VIMs.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * /j784s4-mcan-ecc/inject: through each instance's aggregator (TI
 * register workbook sheet 155 ECC_AGGR_*: REV 66A03A01h, NUM_RAMS 2,
 * RAM 0 MSGMEM, RAM 1 CTRL_EDC_VBUSS), a RAM wrapper ECC_CTRL write
 * (0x14, FORCE_SEC b3 / FORCE_DED b4 with the reset 0x187 and FORCE_N_ROW
 * b5, ERROR_ONCE b6; TRM 12.10.6.3.2) is met on the next access of the
 * message RAM (TRM 12.10.6.2.7.4.3 step 4), not before: a single-bit error
 * reads corrected and sets the SEC pending bit, the enabled level output
 * reaches its ESM event (TI appendix 002-interrupts-outputs.csv: MCAN0
 * ESM0 312/313 l.4320-4321, MCAN16 ESM0 140/141, MCU_MCAN1 MCU_ESM0
 * 18/19); a double-bit error met by the host sets the DED bit but not
 * IR.BEU, met by the core's Tx handler IR.BEU and CCCR.INIT, the frame
 * not sent (workbook MCAN_CORE_IR[21], TRM 12.4.4.3.3.1); RAM 1 (EDC, no
 * memory) at once, no core effect.
 * /j784s4-mcan-ecc/vim-main, vim-mcu: with r5f=all, main_mcan0's int0
 * reaches MAIN R5FSS0 core 0's VIM input 120, int1 121; mcu_mcan1's int0
 * MCU R5FSS0 core 0's input 2 and MAIN R5FSS2 core 1's input 377 (the
 * appendix, l.4337-4346, 5011-5021).
 * /j784s4-mcan-ecc/svbus: the aggregator's ECC_AGGR_RESERVED_SVBUS_j window
 * (0x10-0x2C, sheet 155) read through the serial read of TRM 12.10.6.2.3
 * (ECC_VECTOR RD_SVBUS with RD_SVBUS_ADDRESS, RD_SVBUS_DONE set, the
 * register at its offset; any VECTOR write clears DONE): the message RAM
 * wrapper's REV (TRM 12.10.6.3.1), its ECC_CTRL reset 187h and the EDC
 * endpoint's 2h, ECC_ERR_CTRL2 as written, and after a single-bit
 * injection met by the host with ERROR_ONCE (TRM 12.10.6.3.2, 12.10.6.3.5)
 * FORCE_SEC cleared, ERR_STAT1 SEC count and pending (bits 1:0, 9:8) with
 * ECC_BIT1, ERR_STAT2 the row (32-bit rows: byte 40h is row 10h), the
 * count cleared by the pending clear field.
 * /j784s4-mcan-ecc/regs: the aggregator's interrupt registers (sheet 155
 * ecc_aggr): SEC/DED ENABLE_SET (W1S) and ENABLE_CLR (W1C) both read the
 * enable, bits 1:0 only (NUM_RAMS 2); STATUS_REG0 R/W1TS; AGGR_ENABLE
 * SET/CLR for parity (bit 0) and timeout (bit 1); AGGR_STATUS_SET/CLR
 * increment / decrement the 2-bit PARITY (1:0) and SVBUS_TIMEOUT (3:2)
 * counts, saturating at 3 and 0.
 * /j784s4-mcan-ecc/esm: every instance's ECC_CORR / ECC_UNCORR level
 * (enabled, pending set by W1TS) reaches its ESM event (appendix 002:
 * MCAN0-15 ESM0 312 + 2n / 313 + 2n, MCAN16-17 ESM0 140 + 2(n - 16),
 * MCU_MCAN0-1 MCU_ESM0 16 + 2n).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static uint64_t SS(int n)
{
    return n < 14 ? 0x02700000ULL + n * 0x10000 :
           n < 18 ? 0x02680000ULL + (n - 14) * 0x10000 :
                    0x40520000ULL + (n - 18) * 0x40000;
}

static uint64_t CORE(int n)
{
    return SS(n) + (n < 18 ? 0x1000 : 0x8000);
}

static uint64_t ECC(int n)
{
    return n < 8 ? 0x02a78000ULL + n * 0x1000 :
           n < 18 ? 0x02a40000ULL + (n - 8) * 0x1000 :
                    0x40700000ULL + (n - 18) * 0x1000;
}

#define VECTOR          0x008
#define WRAP_CTRL       0x014
#define ERR_CTRL2       0x01c
#define SEC_EOI         0x03c
#define SEC_STATUS      0x040
#define SEC_EN_SET      0x080
#define SEC_EN_CLR      0x0c0
#define DED_EOI         0x13c
#define DED_STATUS      0x140
#define DED_EN_SET      0x180
#define DED_EN_CLR      0x1c0
#define AGGR_EN_SET     0x200
#define AGGR_EN_CLR     0x204
#define AGGR_ST_SET     0x208
#define AGGR_ST_CLR     0x20c
#define FORCE_SEC       (1u << 3)
#define FORCE_DED       (1u << 4)

#define MAIN_ESM        0x00700000ULL
#define MCU_ESM         0x40800000ULL
#define ESM_RAW(e)      (0x400 + ((e) / 32) * 0x20)

#define CCCR    0x18
#define IR      0x50
#define IE      0x54
#define ILE     0x5c
#define IR_BEU  (1u << 21)

static bool esm_raw(QTestState *q, uint64_t esm, int ev)
{
    return qtest_readl(q, esm + ESM_RAW(ev)) & (1u << (ev % 32));
}

/* the message RAM (workbook MCAN_MSGMEM_RAM; MCU_MCANn's below its wrapper) */
static uint64_t RAM(int n)
{
    return n < 18 ? SS(n) + 0x8000 : SS(n) - 0x20000;
}

#define CTRL_RESET      0x187
#define RD_SVBUS        (1u << 15)
#define RD_SVBUS_DONE   (1u << 24)
#define WRAP_REV        0x66a49a02u
#define FORCE_N_ROW     (1u << 5)
#define ERROR_ONCE      (1u << 6)
#define TXBC    0xc0
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBTO   0xd8
#define TXESC   0xc8

static void inject_one(QTestState *q, int n, uint64_t esm, int ev)
{
    uint64_t a = ECC(n);

    /* the core running, its IR.BEU enabled */
    qtest_writel(q, CORE(n) + CCCR, 0);
    g_assert_cmphex(qtest_readl(q, CORE(n) + CCCR) & 1, ==, 0);
    qtest_writel(q, CORE(n) + IE, IR_BEU);
    qtest_writel(q, CORE(n) + ILE, 1);

    qtest_writel(q, a + SEC_EN_SET, 3);
    qtest_writel(q, a + DED_EN_SET, 3);
    g_assert_cmphex(qtest_readl(q, a + SEC_EN_SET), ==, 3);
    g_assert_cmphex(qtest_readl(q, a + SEC_EN_CLR), ==, 3);
    g_assert_false(esm_raw(q, esm, ev));
    g_assert_false(esm_raw(q, esm, ev + 1));

    /* message RAM, single bit: nothing until the RAM is read */
    qtest_writel(q, RAM(n) + 0x40, 0x13572468);
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + WRAP_CTRL,
                 CTRL_RESET | FORCE_SEC | FORCE_N_ROW | ERROR_ONCE);
    g_assert_cmphex(qtest_readl(q, a + SEC_STATUS), ==, 0);
    g_assert_false(esm_raw(q, esm, ev));
    /* the host's read: corrected; the core goes on */
    g_assert_cmphex(qtest_readl(q, RAM(n) + 0x40), ==, 0x13572468);
    g_assert_cmphex(qtest_readl(q, a + SEC_STATUS), ==, 1);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 0);
    g_assert_true(esm_raw(q, esm, ev));
    g_assert_false(esm_raw(q, esm, ev + 1));
    g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, 0);
    g_assert_cmphex(qtest_readl(q, CORE(n) + CCCR) & 1, ==, 0);

    /*
     * EDC of the TX DMA events (RAM 1, one parity checker group, appendix
     * sheet 9): a double-bit injection causes no failure on parity (TRM
     * 12.10.6.2.7.3); a single-bit one is detected, not corrected: at
     * once, no core effect
     */
    qtest_writel(q, a + VECTOR, 1);
    qtest_writel(q, a + WRAP_CTRL, CTRL_RESET | FORCE_DED);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 0);
    g_assert_false(esm_raw(q, esm, ev + 1));
    qtest_writel(q, a + VECTOR, 1);
    qtest_writel(q, a + WRAP_CTRL, CTRL_RESET | FORCE_SEC);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 2);
    g_assert_true(esm_raw(q, esm, ev + 1));
    g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, 0);

    /*
     * message RAM, double bit, read by the host: the two bits ECC_ERR_CTRL2
     * names (ECC_BIT1 3, ECC_BIT2 5) read flipped; DED, no IR.BEU
     */
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + ERR_CTRL2, 5u << 16 | 3);
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + WRAP_CTRL,
                 CTRL_RESET | FORCE_DED | FORCE_N_ROW | ERROR_ONCE);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 2);
    g_assert_cmphex(qtest_readl(q, RAM(n) + 0x40), ==, 0x13572468 ^ 0x28);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 3);
    g_assert_cmphex(qtest_readl(q, CORE(n) + IR), ==, 0);
    g_assert_cmphex(qtest_readl(q, CORE(n) + CCCR) & 1, ==, 0);
    /* ERROR_ONCE: the next read is good again */
    g_assert_cmphex(qtest_readl(q, RAM(n) + 0x40), ==, 0x13572468);

    /*
     * message RAM, double bit, read by the Tx handler: IR.BEU and
     * CCCR.INIT, the frame not sent (Tx buffer 0 at 0, 8 data bytes)
     */
    qtest_writel(q, CORE(n) + CCCR, 1);
    qtest_writel(q, CORE(n) + CCCR, 3);
    qtest_writel(q, CORE(n) + TXBC, 0x00010000);   /* 1 dedicated, at 0 */
    qtest_writel(q, CORE(n) + TXESC, 0);
    qtest_writel(q, CORE(n) + CCCR, 0);
    qtest_writel(q, RAM(n) + 0, 0x123u << 18);
    qtest_writel(q, RAM(n) + 4, 8u << 16);
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + WRAP_CTRL,
                 CTRL_RESET | FORCE_DED | FORCE_N_ROW | ERROR_ONCE);
    qtest_writel(q, CORE(n) + TXBAR, 1);
    qtest_clock_step(q, 2000000);
    g_assert_cmphex(qtest_readl(q, CORE(n) + IR) & IR_BEU, ==, IR_BEU);
    g_assert_cmphex(qtest_readl(q, CORE(n) + CCCR) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(q, CORE(n) + TXBRP), ==, 1);
    g_assert_cmphex(qtest_readl(q, CORE(n) + TXBTO), ==, 0);

    /*
     * the status cleared (W1TS sheet), through the RAMs' ERR_STAT1 pending
     * count clear fields: the message RAM's wrapper bits 11:8 (TRM
     * 12.10.6.3.5); RAM 1 is an EDC interconnect endpoint
     * (ECC_CBASS_ERR_STAT1, Table 12-530), whose injected errors count in
     * INJ_COR_PEND / INJ_UNC_PEND, cleared by bits 15:12
     */
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + 0x20, 0xf00);
    qtest_writel(q, a + VECTOR, 1);
    qtest_writel(q, a + 0x20, 0xff00);
    g_assert_cmphex(qtest_readl(q, a + SEC_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 0);
    qtest_writel(q, a + SEC_EN_CLR, 3);
    g_assert_cmphex(qtest_readl(q, a + SEC_EN_SET), ==, 0);
}

static void test_inject(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    inject_one(q, 0, MAIN_ESM, 312);
    inject_one(q, 7, MAIN_ESM, 326);
    inject_one(q, 15, MAIN_ESM, 342);
    inject_one(q, 16, MAIN_ESM, 140);
    inject_one(q, 18, MCU_ESM, 16);
    inject_one(q, 19, MCU_ESM, 18);
    qtest_quit(q);
}

/* a serial read of wrapper register @off of RAM @ram (TRM 12.10.6.2.3) */
static uint32_t svbus_read(QTestState *q, int n, int ram, uint32_t off)
{
    uint64_t a = ECC(n);
    uint32_t v = off << 16 | RD_SVBUS | ram;

    qtest_writel(q, a + VECTOR, v);
    g_assert_cmphex(qtest_readl(q, a + VECTOR), ==, v | RD_SVBUS_DONE);
    return qtest_readl(q, a + off);
}

static void svbus_one(QTestState *q, int n)
{
    uint64_t a = ECC(n);

    /* reset values: the RAM wrapper's REV and ECC_CTRL, the EDC's ECC_CTRL */
    g_assert_cmphex(svbus_read(q, n, 0, 0x10), ==, WRAP_REV);
    g_assert_cmphex(svbus_read(q, n, 0, WRAP_CTRL), ==, CTRL_RESET);
    g_assert_cmphex(svbus_read(q, n, 1, WRAP_CTRL), ==, 0x2);
    g_assert_cmphex(svbus_read(q, n, 0, 0x20), ==, 0);

    /* RD_SVBUS_DONE: cleared by a VECTOR write */
    qtest_writel(q, a + VECTOR, 0);
    g_assert_cmphex(qtest_readl(q, a + VECTOR), ==, 0);

    /* writes reach the selected wrapper: ECC_ERR_CTRL2 reads back */
    qtest_writel(q, a + ERR_CTRL2, 5u << 16 | 3);
    g_assert_cmphex(svbus_read(q, n, 0, ERR_CTRL2), ==, 5u << 16 | 3);

    /* a single-bit error met by the host's read, ERROR_ONCE */
    qtest_writel(q, RAM(n) + 0x40, 0x2468ace0);
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + WRAP_CTRL,
                 CTRL_RESET | FORCE_SEC | FORCE_N_ROW | ERROR_ONCE);
    g_assert_cmphex(svbus_read(q, n, 0, WRAP_CTRL), ==,
                    CTRL_RESET | FORCE_SEC | FORCE_N_ROW | ERROR_ONCE);
    g_assert_cmphex(qtest_readl(q, RAM(n) + 0x40), ==, 0x2468ace0);
    /* FORCE_N_ROW goes with it (TRM 12.10.6.2.7.4.3 field table) */
    g_assert_cmphex(svbus_read(q, n, 0, WRAP_CTRL), ==,
                    CTRL_RESET | ERROR_ONCE);
    g_assert_cmphex(svbus_read(q, n, 0, 0x20), ==, 3u << 16 | 0x101);
    g_assert_cmphex(svbus_read(q, n, 0, 0x24), ==, 0x10);

    /* CLR_ECC_SEC (bits 9:8) takes the count and the pending bit back */
    qtest_writel(q, a + VECTOR, 0);
    qtest_writel(q, a + 0x20, 0x100);
    g_assert_cmphex(svbus_read(q, n, 0, 0x20) & 0xffff, ==, 0);
    g_assert_cmphex(qtest_readl(q, a + SEC_STATUS), ==, 0);
}

static void test_svbus(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    svbus_one(q, 0);
    svbus_one(q, 12);
    svbus_one(q, 18);
    qtest_quit(q);
}

static void regs_one(QTestState *q, int n)
{
    uint64_t a = ECC(n);

    /* SEC / DED enables: SET and CLR both read them, two RAMs */
    qtest_writel(q, a + SEC_EN_SET, 3);
    g_assert_cmphex(qtest_readl(q, a + SEC_EN_SET), ==, 3);
    g_assert_cmphex(qtest_readl(q, a + SEC_EN_CLR), ==, 3);
    qtest_writel(q, a + SEC_EN_CLR, 1);
    g_assert_cmphex(qtest_readl(q, a + SEC_EN_SET), ==, 2);
    qtest_writel(q, a + DED_EN_SET, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, a + DED_EN_SET), ==, 3);
    qtest_writel(q, a + DED_EN_CLR, 3);
    g_assert_cmphex(qtest_readl(q, a + DED_EN_CLR), ==, 0);

    /* pending status: R/W1TS, a 0 written leaves it */
    qtest_writel(q, a + SEC_STATUS, 1);
    g_assert_cmphex(qtest_readl(q, a + SEC_STATUS), ==, 1);
    qtest_writel(q, a + SEC_STATUS, 0);
    g_assert_cmphex(qtest_readl(q, a + SEC_STATUS), ==, 1);
    qtest_writel(q, a + DED_STATUS, 2);
    g_assert_cmphex(qtest_readl(q, a + DED_STATUS), ==, 2);

    /* AGGR enables */
    qtest_writel(q, a + AGGR_EN_SET, 3);
    g_assert_cmphex(qtest_readl(q, a + AGGR_EN_SET), ==, 3);
    qtest_writel(q, a + AGGR_EN_CLR, 2);
    g_assert_cmphex(qtest_readl(q, a + AGGR_EN_CLR), ==, 1);
    qtest_writel(q, a + AGGR_EN_CLR, 1);
    g_assert_cmphex(qtest_readl(q, a + AGGR_EN_SET), ==, 0);

    /* AGGR status counts: +1 / -1 per field written, 0..3 */
    qtest_writel(q, a + AGGR_ST_SET, 1);
    g_assert_cmphex(qtest_readl(q, a + AGGR_ST_SET), ==, 1);
    qtest_writel(q, a + AGGR_ST_SET, 4);
    g_assert_cmphex(qtest_readl(q, a + AGGR_ST_SET), ==, 5);
    qtest_writel(q, a + AGGR_ST_CLR, 1);
    g_assert_cmphex(qtest_readl(q, a + AGGR_ST_CLR), ==, 4);
    for (int i = 0; i < 4; i++) {
        qtest_writel(q, a + AGGR_ST_SET, 5);
    }
    g_assert_cmphex(qtest_readl(q, a + AGGR_ST_SET), ==, 0xf);
    for (int i = 0; i < 4; i++) {
        qtest_writel(q, a + AGGR_ST_CLR, 5);
    }
    g_assert_cmphex(qtest_readl(q, a + AGGR_ST_SET), ==, 0);
}

static void test_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    regs_one(q, 0);
    regs_one(q, 17);
    regs_one(q, 19);
    qtest_quit(q);
}

static void test_esm(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int n = 0; n < 20; n++) {
        uint64_t a = ECC(n), esm = n < 18 ? MAIN_ESM : MCU_ESM;
        int ev = n < 16 ? 312 + 2 * n : n < 18 ? 140 + 2 * (n - 16) :
                 16 + 2 * (n - 18);

        g_assert_false(esm_raw(q, esm, ev));
        g_assert_false(esm_raw(q, esm, ev + 1));
        qtest_writel(q, a + SEC_EN_SET, 1);
        qtest_writel(q, a + SEC_STATUS, 1);
        g_assert_true(esm_raw(q, esm, ev));
        g_assert_false(esm_raw(q, esm, ev + 1));
        qtest_writel(q, a + DED_EN_SET, 1);
        qtest_writel(q, a + DED_STATUS, 1);
        g_assert_true(esm_raw(q, esm, ev + 1));
    }
    qtest_quit(q);
}

/* main_mcan0 or mcu_mcan1 raises int0 (TX complete) then int1 */
static void raise_lines(QTestState *q, int n)
{
    uint64_t mram = n < 18 ? SS(n) + 0x8000 : SS(n) - 0x20000;

    qtest_writel(q, CORE(n) + CCCR, 1);
    qtest_writel(q, CORE(n) + CCCR, 3);
    qtest_writel(q, CORE(n) + 0x80, 0x3f);              /* GFC: reject */
    qtest_writel(q, CORE(n) + 0xc0, 0x100 | 1 << 16);   /* one buffer */
    qtest_writel(q, CORE(n) + 0x18, 0);
    qtest_writel(q, CORE(n) + 0xe0, 1);                 /* TXBTIE */
    qtest_writel(q, CORE(n) + IE, 1 << 9);              /* TC */
    qtest_writel(q, CORE(n) + ILE, 3);
    qtest_writel(q, mram + 0x100, 0x123 << 18);
    qtest_writel(q, mram + 0x104, 0);
    qtest_writel(q, CORE(n) + 0xd0, 1);                 /* TXBAR */
}

static void check_vim(const char *vim, int n, int in0)
{
    /* a lone node raises the lines: force-ack (see m_can.c's property) */
    QTestState *q = qtest_init("-machine j784s4-evm,r5f=all "
                               "-global m_can.timing=instant "
                               "-global m_can.force-ack=on");

    qtest_irq_intercept_in(q, vim);
    g_assert_false(qtest_get_irq(q, in0));
    raise_lines(q, n);
    g_assert_true(qtest_get_irq(q, in0));
    g_assert_false(qtest_get_irq(q, in0 + 1));
    qtest_writel(q, CORE(n) + 0x58, 0xffffffff);        /* ILS: line 1 */
    g_assert_false(qtest_get_irq(q, in0));
    g_assert_true(qtest_get_irq(q, in0 + 1));
    qtest_writel(q, CORE(n) + IR, 0xffffffff);
    g_assert_false(qtest_get_irq(q, in0 + 1));
    qtest_quit(q);
}

static void test_vim_main(void)
{
    check_vim("/machine/soc/main-r5f0-0-vim", 0, 120);
    check_vim("/machine/soc/main-r5f2-1-vim", 16, 26);
}

static void test_vim_mcu(void)
{
    check_vim("/machine/soc/mcu-r5f0-vim", 19, 2);
    check_vim("/machine/soc/main-r5f2-1-vim", 19, 377);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-ecc/inject", test_inject);
    qtest_add_func("/j784s4-mcan-ecc/vim-main", test_vim_main);
    qtest_add_func("/j784s4-mcan-ecc/vim-mcu", test_vim_mcu);
    qtest_add_func("/j784s4-mcan-ecc/svbus", test_svbus);
    qtest_add_func("/j784s4-mcan-ecc/regs", test_regs);
    qtest_add_func("/j784s4-mcan-ecc/esm", test_esm);
    return g_test_run();
}
