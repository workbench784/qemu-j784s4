/*
 * QTest: J784S4 ELM0 (TRM SPRUJ52E 12.3.5, register workbook sheet
 * 112_ELM0): every register's reset, the write masks, SOFTRESET and
 * RESETDONE, the LPSC 8 module reset, IRQSTATUS W1C and the level line,
 * the BCH error location in continuous and page mode with TI's worked
 * examples (12.3.5.3.2, 12.3.5.3.3), early completion keeping the
 * locations, too many errors, the ECC_SIZE limit, the line at the GIC.
 *
 * Extra vectors (BCH4) are remainders of x^(p + 52) summed over the
 * error bit addresses p, modulo the BCH4 generator over GF(2^13)
 * (x^13 + x^4 + x^3 + x + 1), made offline; the same computation gives
 * TI's 12.3.5.3.2 polynomial for its four addresses.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"

#define ELM             0x05380000ULL
#define PSC             0x00400000ULL   /* MAIN PSC0 */
#define LPSC_GPMC_ELM   8

#define REVISION        0x000
#define SYSCONFIG       0x010
#define SYSSTS          0x014
#define IRQSTS          0x018
#define IRQEN           0x01c
#define LOCCFG          0x020
#define PAGE_CTRL       0x080
#define FRAG(i, k)      (0x400 + 0x40 * (i) + 4 * (k))
#define LOCSTS(i)       (0x800 + 0x100 * (i))
#define ERRLOC(i, n)    (0x880 + 0x100 * (i) + 4 * (n))

#define VALID           (1u << 16)
#define CORRECTABLE     0x100

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, ELM + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, ELM + off, v);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_out_named(q, "/machine/soc/elm0", "sysbus-irq");
    return q;
}

/* fragments 0..6 of context @i, then SYNDROME_VALID */
static void load(QTestState *q, int i, const uint32_t f[7])
{
    for (int k = 0; k < 6; k++) {
        wr(q, FRAG(i, k), f[k]);
    }
    wr(q, FRAG(i, 6), f[6]);
    g_assert_cmphex(rd(q, FRAG(i, 6)), ==, f[6]);
    wr(q, FRAG(i, 6), f[6] | VALID);
}

/* sheet 112: every register reads TI's reset */
static void test_reset(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, REVISION), ==, 0x20);
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0x11);
    g_assert_cmphex(rd(q, SYSSTS), ==, 0);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0);
    g_assert_cmphex(rd(q, IRQEN), ==, 0);
    g_assert_cmphex(rd(q, LOCCFG), ==, 0);
    g_assert_cmphex(rd(q, PAGE_CTRL), ==, 0);
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 7; k++) {
            g_assert_cmphex(rd(q, FRAG(i, k)), ==, 0);
        }
        g_assert_cmphex(rd(q, LOCSTS(i)), ==, 0);
        for (int n = 0; n < 16; n++) {
            g_assert_cmphex(rd(q, ERRLOC(i, n)), ==, 0);
        }
    }
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* sheet 112 field access: R/W bits stick, R and reserved bits do not */
static void test_masks(void)
{
    QTestState *q = start();

    wr(q, REVISION, 0xffffffff);
    g_assert_cmphex(rd(q, REVISION), ==, 0x20);
    wr(q, SYSCONFIG, 0xfffffffd);               /* all but SOFTRESET */
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0x119);
    wr(q, SYSSTS, 0xffffffff);
    g_assert_cmphex(rd(q, SYSSTS), ==, 0);
    wr(q, LOCCFG, 0xffffffff);
    g_assert_cmphex(rd(q, LOCCFG), ==, 0x07ff0003);
    wr(q, PAGE_CTRL, 0xffffffff);
    g_assert_cmphex(rd(q, PAGE_CTRL), ==, 0xff);
    wr(q, PAGE_CTRL, 0);
    wr(q, IRQEN, 0xffffffff);
    g_assert_cmphex(rd(q, IRQEN), ==, 0x1ff);
    for (int i = 0; i < 8; i++) {
        for (int k = 0; k < 6; k++) {
            wr(q, FRAG(i, k), 0xffffffff);
            g_assert_cmphex(rd(q, FRAG(i, k)), ==, 0xffffffff);
        }
        wr(q, FRAG(i, 6), 0xfffeffff);          /* all but VALID */
        g_assert_cmphex(rd(q, FRAG(i, 6)), ==, 0xffff);
        wr(q, LOCSTS(i), 0xffffffff);
        wr(q, ERRLOC(i, 0), 0xffffffff);
        g_assert_cmphex(rd(q, LOCSTS(i)), ==, 0);
        g_assert_cmphex(rd(q, ERRLOC(i, 0)), ==, 0);
    }
    /* sub-word writes merge into the register */
    qtest_writeb(q, ELM + PAGE_CTRL, 0x5a);
    g_assert_cmphex(rd(q, PAGE_CTRL), ==, 0x5a);
    qtest_writew(q, ELM + FRAG(0, 0) + 2, 0x1234);
    g_assert_cmphex(rd(q, FRAG(0, 0)), ==, 0x1234ffff);
    g_assert_cmphex(qtest_readb(q, ELM + FRAG(0, 0) + 2), ==, 0x34);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* 12.3.5.2.1 / Table 12-283 steps 1-2: SOFTRESET resets all, RESETDONE */
static void test_softreset(void)
{
    QTestState *q = start();

    wr(q, SYSCONFIG, 0x18);
    wr(q, LOCCFG, 0x04200001);
    wr(q, PAGE_CTRL, 0x0f);
    wr(q, IRQEN, 0x100);
    wr(q, FRAG(3, 2), 0xdeadbeef);
    wr(q, SYSCONFIG, 0x2);
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0x11);    /* SOFTRESET reads 0 */
    g_assert_cmphex(rd(q, SYSSTS), ==, 1);          /* RESETDONE */
    g_assert_cmphex(rd(q, LOCCFG), ==, 0);
    g_assert_cmphex(rd(q, PAGE_CTRL), ==, 0);
    g_assert_cmphex(rd(q, IRQEN), ==, 0);
    g_assert_cmphex(rd(q, FRAG(3, 2)), ==, 0);
    qtest_quit(q);
}

static void psc_go(QTestState *q, unsigned lpsc, unsigned state)
{
    uint32_t v = qtest_readl(q, PSC + 0xa00 + 4 * lpsc);

    qtest_writel(q, PSC + 0xa00 + 4 * lpsc, (v & ~0x1f) | state);
    qtest_writel(q, PSC + 0x120, 1);                /* PTCMD: domain 0 */
    g_assert_cmphex(qtest_readl(q, PSC + 0x800 + 4 * lpsc) & 0x1f, ==,
                    state);
}

/* Table 12-275 ELM_RST: LPSC 8 in SwRstDisable resets the module */
static void test_module_reset(void)
{
    QTestState *q = start();

    psc_go(q, LPSC_GPMC_ELM, 3);
    wr(q, LOCCFG, 0x04200001);
    wr(q, IRQEN, 0x1);
    load(q, 0, (const uint32_t[7]){ 0 });
    g_assert_cmphex(rd(q, IRQSTS), ==, 1);
    g_assert_true(qtest_get_irq(q, 0));
    psc_go(q, LPSC_GPMC_ELM, 2);                    /* disable keeps */
    g_assert_cmphex(rd(q, LOCCFG), ==, 0x04200001);
    psc_go(q, LPSC_GPMC_ELM, 0);
    psc_go(q, LPSC_GPMC_ELM, 3);
    g_assert_cmphex(rd(q, LOCCFG), ==, 0);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0);
    g_assert_cmphex(rd(q, LOCSTS(0)), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * The level line at the A72 GIC (appendix interrupt outputs, ELM0:
 * GIC500SS_SPI_IN_41, INTID 41): GICD_ISPENDR1 bit 9 follows it (a level
 * SPI reads pending while high); INTID 73 (GICD_ISPENDR2 bit 9, NAVSS0
 * router output 9's line) stays clear. No intercept here: it would take
 * the line off the GIC. No EL3, so the GIC has no security and the
 * qtest's Non-secure reads see Group 0.
 */
#define GICD_ISPENDR(n) (0x01800200ULL + 4 * (n))

static void test_gic_line(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                               "-global ti-j784s4.a72-has-el3=off");

    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(1)) & BIT(9), ==, 0);
    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(2)) & BIT(9), ==, 0);
    wr(q, LOCCFG, 0x04200001);
    wr(q, IRQEN, 0x1);
    load(q, 0, (const uint32_t[7]){ 0 });
    g_assert_cmphex(rd(q, IRQSTS), ==, 1);
    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(1)) & BIT(9), ==, BIT(9));
    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(2)) & BIT(9), ==, 0);
    wr(q, IRQSTS, 0x1);                             /* W1C: line down */
    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(1)) & BIT(9), ==, 0);
    qtest_quit(q);
}

/* TI 12.3.5.3.2 Table 12-283: BCH8, continuous mode, polynomial 0 */
static const uint32_t ti_cont[7] = {
    0xFB0D0980, 0xE44F767B, 0x16ABE115, 0x0000000A, 0, 0, 0,
};

static void test_continuous(void)
{
    QTestState *q = start();

    wr(q, SYSCONFIG, 0x2);
    g_assert_cmphex(rd(q, SYSSTS), ==, 1);
    wr(q, SYSCONFIG, 0x10);                         /* smart idle */
    wr(q, LOCCFG, (0x420 << 16) | 1);               /* 528 bytes, BCH8 */
    wr(q, PAGE_CTRL, 0);
    wr(q, IRQEN, 0x1);
    load(q, 0, ti_cont);
    g_assert_cmphex(rd(q, FRAG(0, 6)) & VALID, ==, 0);  /* done: cleared */
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x1);        /* no PAGE_VALID */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, LOCSTS(0)), ==, CORRECTABLE | 4);
    g_assert_cmphex(rd(q, ERRLOC(0, 0)), ==, 0x1AF);
    g_assert_cmphex(rd(q, ERRLOC(0, 1)), ==, 0x426);
    g_assert_cmphex(rd(q, ERRLOC(0, 2)), ==, 0x775);
    g_assert_cmphex(rd(q, ERRLOC(0, 3)), ==, 0xD7C);
    g_assert_cmphex(rd(q, ERRLOC(0, 4)), ==, 0);
    /* the fragments themselves are kept */
    g_assert_cmphex(rd(q, FRAG(0, 0)), ==, 0xFB0D0980);
    /* W1C: writing 0 changes nothing, 1 clears and drops the line */
    wr(q, IRQSTS, 0x1fe);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x1);
    wr(q, IRQSTS, 0x1);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));

    /*
     * 12.3.5.2.5: no error completes early, ERROR_LOCATION unchanged;
     * a context whose LOCATION_MASK is 0 sets LOC_VALID without the line
     */
    load(q, 0, (const uint32_t[7]){ 0 });
    g_assert_cmphex(rd(q, LOCSTS(0)), ==, CORRECTABLE);
    g_assert_cmphex(rd(q, ERRLOC(0, 0)), ==, 0x1AF);
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, IRQSTS, 0x1);
    load(q, 5, ti_cont);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x20);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, LOCSTS(5)), ==, CORRECTABLE | 4);
    g_assert_cmphex(rd(q, ERRLOC(5, 3)), ==, 0xD7C);
    wr(q, IRQEN, 0x21);                             /* enable: line up */
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, IRQEN, 0x1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* BCH4 vectors (see the head comment) */
static void test_bch4(void)
{
    QTestState *q = start();

    wr(q, LOCCFG, (0x420 << 16) | 0);               /* 528 bytes, BCH4 */
    wr(q, IRQEN, 0xff);
    /* three errors at 7, 100, 4000 */
    load(q, 1, (const uint32_t[7]){ 0xd34ca7b7, 0x3fee9, 0, 0, 0, 0, 0 });
    g_assert_cmphex(rd(q, LOCSTS(1)), ==, CORRECTABLE | 3);
    g_assert_cmphex(rd(q, ERRLOC(1, 0)), ==, 7);
    g_assert_cmphex(rd(q, ERRLOC(1, 1)), ==, 100);
    g_assert_cmphex(rd(q, ERRLOC(1, 2)), ==, 4000);
    /* six errors at 1-6: more than four, not correctable */
    load(q, 2, (const uint32_t[7]){ 0x1668685a, 0x726b9, 0, 0, 0, 0, 0 });
    g_assert_cmphex(rd(q, LOCSTS(2)) & CORRECTABLE, ==, 0);
    g_assert_cmphex(rd(q, ERRLOC(2, 0)), ==, 0);
    /* errors at 10 and 5000: 5000 is past ECC_SIZE (4224 bits) */
    load(q, 3, (const uint32_t[7]){ 0x3df58fb0, 0x5a51d, 0, 0, 0, 0, 0 });
    g_assert_cmphex(rd(q, LOCSTS(3)), ==, 2);       /* not correctable */
    /* the same with ECC_SIZE 7FFh nibbles covers 5000 */
    wr(q, LOCCFG, (0x7ff << 16) | 0);
    load(q, 3, (const uint32_t[7]){ 0x3df58fb0, 0x5a51d, 0, 0, 0, 0, 0 });
    g_assert_cmphex(rd(q, LOCSTS(3)), ==, CORRECTABLE | 2);
    g_assert_cmphex(rd(q, ERRLOC(3, 0)), ==, 10);
    g_assert_cmphex(rd(q, ERRLOC(3, 1)), ==, 5000);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x0e);
    qtest_quit(q);
}

/* TI 12.3.5.3.3 Table 12-285: BCH16, page mode, polynomials 0-3 */
static const uint32_t ti_page[4][7] = {
    { 0xE0B718EF, 0xA329AA05, 0x8330B5CC, 0xB0693DB2, 0x318E05BE,
      0x12ADDB5A, 0xE8B0 },
    { 0xE5F935EB, 0x79C6BA10, 0xBE093336, 0x0948DF08, 0xC22E6669,
      0x49A0D932, 0xBAD0 },
    { 0x60BA3189, 0x1579EF7D, 0x54556EA0, 0xA6498FEE, 0xEC3697FA,
      0xB86ABCD5, 0x69D9 },
    { 0 },
};

static void test_page(void)
{
    QTestState *q = start();

    wr(q, SYSCONFIG, 0x2);
    wr(q, SYSCONFIG, 0x10);
    wr(q, LOCCFG, (0x420 << 16) | 2);               /* 528 bytes, BCH16 */
    wr(q, PAGE_CTRL, 0x0f);
    wr(q, IRQEN, 0x100);
    for (int i = 0; i < 4; i++) {
        for (int k = 0; k < 7; k++) {
            wr(q, FRAG(i, k), ti_page[i][k]);
        }
    }
    for (int i = 0; i < 4; i++) {
        g_assert_false(qtest_get_irq(q, 0));
        wr(q, FRAG(i, 6), ti_page[i][6] | VALID);
        g_assert_cmphex(rd(q, IRQSTS) & 0xff, ==, (2u << i) - 1);
    }
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x10f);      /* PAGE_VALID */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, LOCSTS(0)), ==, CORRECTABLE | 4);
    g_assert_cmphex(rd(q, ERRLOC(0, 0)), ==, 0x1FE);
    g_assert_cmphex(rd(q, ERRLOC(0, 1)), ==, 0x617);
    g_assert_cmphex(rd(q, ERRLOC(0, 2)), ==, 0x650);
    g_assert_cmphex(rd(q, ERRLOC(0, 3)), ==, 0xA83);
    /* polynomial 1: see HW-VERIFY(elm) in ti-k3-elm.c; not compared */
    g_assert_cmphex(rd(q, LOCSTS(2)), ==, CORRECTABLE | 1);
    g_assert_cmphex(rd(q, ERRLOC(2, 0)), ==, 0x3E8);
    g_assert_cmphex(rd(q, LOCSTS(3)), ==, CORRECTABLE);
    /* an untagged context is processed, raises nothing (12.3.5.2.6) */
    load(q, 6, ti_page[2]);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x14f);
    g_assert_cmphex(rd(q, LOCSTS(6)), ==, CORRECTABLE | 1);
    wr(q, IRQSTS, 0x1ff);                           /* one atomic write */
    g_assert_cmphex(rd(q, IRQSTS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* BCH16 at its limit: 16 errors at 3 + 260 n located; 17 are too many */
static void test_bch16_full(void)
{
    QTestState *q = start();

    wr(q, LOCCFG, (0x420 << 16) | 2);               /* 528 bytes, BCH16 */
    load(q, 7, (const uint32_t[7]){ 0xb96d5fc2, 0x3fa3a013, 0xe5e65905,
                                    0x83f79b53, 0x411500a1, 0x9521307f,
                                    0x1d66 });
    g_assert_cmphex(rd(q, LOCSTS(7)), ==, CORRECTABLE | 16);
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(rd(q, ERRLOC(7, n)), ==, 3 + 260 * n);
    }
    /* the same 16 and one at 4200: not correctable, nothing located */
    load(q, 4, (const uint32_t[7]){ 0x32697edf, 0x0e5c61d8, 0x928668b7,
                                    0x60a6f6e9, 0x2bb1bc5c, 0x12d8317e,
                                    0xf85f });
    g_assert_cmphex(rd(q, LOCSTS(4)) & CORRECTABLE, ==, 0);
    g_assert_cmphex(rd(q, ERRLOC(4, 0)), ==, 0);
    g_assert_cmphex(rd(q, IRQSTS), ==, 0x90);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/elm/reset", test_reset);
    qtest_add_func("/j784s4/elm/masks", test_masks);
    qtest_add_func("/j784s4/elm/softreset", test_softreset);
    qtest_add_func("/j784s4/elm/module-reset", test_module_reset);
    qtest_add_func("/j784s4/elm/continuous", test_continuous);
    qtest_add_func("/j784s4/elm/gic-line", test_gic_line);
    qtest_add_func("/j784s4/elm/bch4", test_bch4);
    qtest_add_func("/j784s4/elm/page", test_page);
    qtest_add_func("/j784s4/elm/bch16-full", test_bch16_full);
    return g_test_run();
}
