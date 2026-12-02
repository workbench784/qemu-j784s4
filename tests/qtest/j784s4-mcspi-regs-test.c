/*
 * QTest: J784S4 McSPI registers (ti-mcspi), every instance: TI's reset
 * values and access types (register workbook J784S4_Registers_Public_
 * 20250808, sheet 157 MCSPI0), soft resets, sub-word accesses, the
 * system test register's SSB and IRQSTATUS write-1-to-clear.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define HL_REV          0x000
#define HL_HWINFO       0x004
#define HL_SYSCONFIG    0x010
#define REVISION        0x100
#define SYSCONFIG       0x110
#define SYSSTATUS       0x114
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define WAKEUPENABLE    0x120
#define SYST            0x124
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))
#define XFERLEVEL       0x17c
#define DAFTX           0x180
#define DAFRX           0x1a0

/* TRM SPRUJ52E Table 2-1: MCSPI0-7_CFG, MCU_MCSPI0-2_CFG */
static const uint64_t bases[] = {
    0x02100000, 0x02110000, 0x02120000, 0x02130000, 0x02140000,
    0x02150000, 0x02160000, 0x02170000,
    0x40300000, 0x40310000, 0x40320000,
};

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

/* The sheet's reset values, every register of one instance */
static void check_reset(QTestState *qts, uint64_t b)
{
    g_assert_cmphex(rd(qts, b, HL_REV), ==, 0x40301a0b);
    g_assert_cmphex(rd(qts, b, HL_HWINFO), ==, 0x9);
    g_assert_cmphex(rd(qts, b, HL_SYSCONFIG), ==, 0x8);
    g_assert_cmphex(rd(qts, b, REVISION), ==, 0x2b);
    g_assert_cmphex(rd(qts, b, SYSCONFIG), ==, 0x15);
    g_assert_cmphex(rd(qts, b, SYSSTATUS), ==, 0x1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, b, IRQENABLE), ==, 0);
    g_assert_cmphex(rd(qts, b, WAKEUPENABLE), ==, 0);
    g_assert_cmphex(rd(qts, b, SYST), ==, 0);
    g_assert_cmphex(rd(qts, b, MODULCTRL), ==, 0x4);
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(rd(qts, b, CHCONF(n)), ==, 0x60000);
        g_assert_cmphex(rd(qts, b, CHSTAT(n)), ==, 0);
        g_assert_cmphex(rd(qts, b, CHCTRL(n)), ==, 0);
        g_assert_cmphex(rd(qts, b, TX(n)), ==, 0);
        g_assert_cmphex(rd(qts, b, RX(n)), ==, 0);
    }
    g_assert_cmphex(rd(qts, b, XFERLEVEL), ==, 0);
    g_assert_cmphex(rd(qts, b, DAFTX), ==, 0);
    g_assert_cmphex(rd(qts, b, DAFRX), ==, 0);
}

static void test_reset_values(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        check_reset(qts, bases[i]);
    }
    qtest_quit(qts);
}

/*
 * Access per field: R/W bits read back what was written, R and reserved
 * bits read their reset value; SPIENSLV (CHCONF bits 22:21) exists on
 * channel 0 only (R 0 on channels 1-3).
 */
static void test_access(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        uint64_t b = bases[i];

        /* read-only registers ignore writes */
        wr(qts, b, HL_REV, 0);
        wr(qts, b, HL_HWINFO, 0xffffffff);
        wr(qts, b, REVISION, 0);
        wr(qts, b, SYSSTATUS, 0);
        g_assert_cmphex(rd(qts, b, HL_REV), ==, 0x40301a0b);
        g_assert_cmphex(rd(qts, b, HL_HWINFO), ==, 0x9);
        g_assert_cmphex(rd(qts, b, REVISION), ==, 0x2b);
        g_assert_cmphex(rd(qts, b, SYSSTATUS), ==, 1);

        /* HL_SYSCONFIG 3:0 R/W, SOFTRESET reads 0 */
        wr(qts, b, HL_SYSCONFIG, 0xfffffffe);
        g_assert_cmphex(rd(qts, b, HL_SYSCONFIG), ==, 0xe);
        /* SYSCONFIG 9:8, 4:2, 0 R/W, SOFTRESET reads 0 */
        wr(qts, b, SYSCONFIG, 0xfffffffd);
        g_assert_cmphex(rd(qts, b, SYSCONFIG), ==, 0x31d);
        wr(qts, b, SYSCONFIG, 0x15);
        wr(qts, b, IRQENABLE, 0xffffffff);
        g_assert_cmphex(rd(qts, b, IRQENABLE), ==, 0x3777f);
        wr(qts, b, IRQENABLE, 0);
        wr(qts, b, WAKEUPENABLE, 0xffffffff);
        g_assert_cmphex(rd(qts, b, WAKEUPENABLE), ==, 1);
        /*
         * SPIDATDIR0/1 input: SPIDAT_0/1 keep their stored 0 and read the
         * lines, which nothing drives (sheet 157 MCSPI_SYST: "a write into
         * this bit has no effect")
         */
        wr(qts, b, SYST, 0xffffffff & ~(1u << 10));
        g_assert_cmphex(rd(qts, b, SYST), ==, 0xbcf);
        wr(qts, b, SYST, 0xfffffcff & ~(1u << 10));   /* all outputs */
        g_assert_cmphex(rd(qts, b, SYST), ==, 0x8ff);
        wr(qts, b, SYST, 0);
        wr(qts, b, XFERLEVEL, 0xffffffff);
        g_assert_cmphex(rd(qts, b, XFERLEVEL), ==, 0xffffffff);
        wr(qts, b, XFERLEVEL, 0);
        for (int n = 0; n < 4; n++) {
            wr(qts, b, CHCONF(n), 0xffffffff);
            g_assert_cmphex(rd(qts, b, CHCONF(n)), ==,
                            n ? 0x3f9fffff : 0x3fffffff);
            wr(qts, b, CHCONF(n), 0x60000);
            /*
             * TX: R/W. In target mode (MS = 1, the reset) a write to a
             * channel other than 0 has no effect (TRM 12.1.5.3.4.1 Note;
             * it was stored before the area fixer's round).
             */
            wr(qts, b, TX(n), 0xdeadbeef);
            g_assert_cmphex(rd(qts, b, TX(n)), ==, n ? 0 : 0xdeadbeef);
            wr(qts, b, MODULCTRL, 0);
            wr(qts, b, TX(n), 0xdeadbeef);
            g_assert_cmphex(rd(qts, b, TX(n)), ==, 0xdeadbeef);
            wr(qts, b, MODULCTRL, 0x4);
            wr(qts, b, CHSTAT(n), 0xffffffff);      /* read-only */
            g_assert_cmphex(rd(qts, b, CHSTAT(n)), ==, 0);
        }
        /*
         * CHCTRL 15:8 EXTCLK, 0 EN. MS = 1 (the reset, peripheral mode):
         * a write to channel 1-3 has no effect (TRM 12.1.5.3.4.1 and its
         * Note); MS = 0: R/W (in system test mode: TX1 holds a word,
         * nothing moves). MS back to 1 clears EN of channels 1-3.
         */
        wr(qts, b, CHCTRL(1), 0xffffffff);
        g_assert_cmphex(rd(qts, b, CHCTRL(1)), ==, 0);
        wr(qts, b, MODULCTRL, 0x8);
        wr(qts, b, CHCTRL(1), 0xffffffff);
        g_assert_cmphex(rd(qts, b, CHCTRL(1)), ==, 0xff01);
        wr(qts, b, MODULCTRL, 0x4);
        g_assert_cmphex(rd(qts, b, CHCTRL(1)), ==, 0xff00);
        wr(qts, b, MODULCTRL, 0x8);
        wr(qts, b, CHCTRL(1), 0);
        wr(qts, b, MODULCTRL, 0x4);
        /* MODULCTRL 8:0 */
        wr(qts, b, MODULCTRL, 0xffffffff & ~(1u << 3));
        g_assert_cmphex(rd(qts, b, MODULCTRL), ==, 0x1f7);
        /* SYSCONFIG.SOFTRESET: everything but SYSCONFIG to reset */
        wr(qts, b, SYSCONFIG, 0x309);
        wr(qts, b, SYSCONFIG, 0x309 | 0x2);
        g_assert_cmphex(rd(qts, b, SYSCONFIG), ==, 0x309);
        g_assert_cmphex(rd(qts, b, MODULCTRL), ==, 0x4);
        g_assert_cmphex(rd(qts, b, TX(0)), ==, 0);
        g_assert_cmphex(rd(qts, b, CHCONF(3)), ==, 0x60000);
        g_assert_cmphex(rd(qts, b, WAKEUPENABLE), ==, 0);
        /* HL_SYSCONFIG.SOFTRESET: SYSCONFIG too */
        wr(qts, b, HL_SYSCONFIG, 0x4);
        wr(qts, b, HL_SYSCONFIG, 0x1);
        check_reset(qts, b);
    }
    qtest_quit(qts);
}

/*
 * IRQSTATUS: write 1 to clear. SYST.SSB sets every status bit and holds
 * them while set (sheet 157 MCSPI_SYST[11]: "Writing 1 into this bit sets
 * to 1 all status bits", no condition on the mode; this test took SSB to
 * work in system test mode only before the area fixer's round: the
 * reading is marked HW-VERIFY in ti-mcspi.c).
 */
static void test_irqstatus_ssb(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        uint64_t b = bases[i];

        /* SSB outside system test mode too */
        wr(qts, b, SYST, 1u << 11);
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x3777f);
        wr(qts, b, IRQSTATUS, 0xffffffff);        /* held while SSB = 1 */
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x3777f);
        wr(qts, b, MODULCTRL, 0x8 | 0x4);         /* SYSTEM_TEST */
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x3777f);
        wr(qts, b, IRQSTATUS, 0xffffffff);        /* held while SSB = 1 */
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x3777f);
        wr(qts, b, SYST, 0);
        wr(qts, b, IRQSTATUS, 1u << 17);          /* EOW only */
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x1777f);
        wr(qts, b, IRQSTATUS, 0x0000ffff);
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x10000);
        wr(qts, b, IRQSTATUS, 0xffffffff);
        g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0);
        wr(qts, b, MODULCTRL, 0x4);
    }
    qtest_quit(qts);
}

/*
 * 8- and 16-bit accesses: reads take bytes of the register, writes merge
 * into it; write-1-to-clear bits only for the bytes written.
 */
static void test_subword(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t b = bases[0];

    g_assert_cmphex(qtest_readb(qts, b + HL_REV), ==, 0x0b);
    g_assert_cmphex(qtest_readb(qts, b + HL_REV + 1), ==, 0x1a);
    g_assert_cmphex(qtest_readw(qts, b + HL_REV + 2), ==, 0x4030);
    qtest_writeb(qts, b + CHCONF(0) + 1, 0x03);     /* WL bits 8, 9 */
    g_assert_cmphex(rd(qts, b, CHCONF(0)), ==, 0x60300);
    qtest_writew(qts, b + CHCONF(0) + 2, 0x0004);   /* bit 18 only */
    g_assert_cmphex(rd(qts, b, CHCONF(0)), ==, 0x40300);
    wr(qts, b, CHCONF(0), 0x60000);
    qtest_writeb(qts, b + TX(0), 0xa5);
    g_assert_cmphex(rd(qts, b, TX(0)), ==, 0xa5);

    wr(qts, b, MODULCTRL, 0xc);
    wr(qts, b, SYST, 1u << 11);
    wr(qts, b, SYST, 0);
    qtest_writeb(qts, b + IRQSTATUS + 2, 0x02);     /* EOW */
    g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x1777f);
    qtest_writeb(qts, b + IRQSTATUS, 0xff);
    g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x17700);
    qtest_quit(qts);
}

/* Reserved offsets inside the 1 KB region read 0, writes are dropped. */
static void test_reserved(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const uint32_t offs[] = { 0x008, 0x00c, 0x014, 0x0fc, 0x104,
                                     0x10c, 0x184, 0x19c, 0x1a4, 0x3fc };

    for (int i = 0; i < ARRAY_SIZE(offs); i++) {
        wr(qts, bases[3], offs[i], 0xffffffff);
        g_assert_cmphex(rd(qts, bases[3], offs[i]), ==, 0);
    }
    check_reset(qts, bases[3]);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi/regs/reset-values", test_reset_values);
    qtest_add_func("/j784s4-mcspi/regs/access", test_access);
    qtest_add_func("/j784s4-mcspi/regs/irqstatus-ssb", test_irqstatus_ssb);
    qtest_add_func("/j784s4-mcspi/regs/subword", test_subword);
    qtest_add_func("/j784s4-mcspi/regs/reserved", test_reserved);
    return g_test_run();
}
