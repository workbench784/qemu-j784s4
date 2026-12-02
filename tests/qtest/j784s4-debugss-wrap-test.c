/*
 * QTest: the J784S4's DEBUGSS_WRAP0 (workbook sheet 082, TRM 13.3, 13.6.1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every register of the sheet reads TI's reset (the claim tags' SET
 * words read the implemented tag bits, Fh); the read-only constants
 * (ROM table entries, ID and capability words) keep it under a write.
 * Then the behaviours of hw/arm/ti-j784s4-debugss-wrap.c.inc in both
 * sets: claim tags of the trace port, funnel and CTI, the CTI's
 * application channels, no software lock, the Power-AP's DBGCON guard
 * and its sticky bits (write-1-to-clear: a 1 written does not set them).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct DbgwReg {
    uint64_t addr;
    uint32_t reset, ro, expect;
    int constant;
    const char *name;
} DbgwReg;

static const DbgwReg regs[] = {
#include "j784s4-debugss-wrap-regs.h"
};

#define SET1            0x40000000ULL       /* the _1 set: 0x4C40.., 0x4C60.. */
#define AP              0x4C00000000ULL
#define CS              0x4C20000000ULL
#define CTI             (CS + 0x1000)
#define TPIU            (CS + 0x4000)
#define FUNNEL          (CS + 0x5000)
#define CORE_PRECREG0   (AP + 0x2300)
#define SYS_PRECREG     (AP + 0x23F0)

#define CLAIMSET        0xFA0
#define CLAIMCLR        0xFA4
#define LAR             0xFB0
#define LSR             0xFB4
#define CTICONTROL      0x000
#define CTIINTACK       0x010
#define CTIAPPSET       0x014
#define CTIAPPCLR       0x018
#define CTIAPPPULSE     0x01C
#define CTIOUTEN(n)     (0x0A0 + 4 * (n))
#define CTITRIGINSTAT   0x130
#define CTITRIGOUTSTAT  0x134
#define CTICHINSTAT     0x138
#define CTICHOUTSTAT    0x13C

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (size_t i = 0; i < G_N_ELEMENTS(regs); i++) {
        uint32_t v = rd(qts, regs[i].addr);

        if (v != regs[i].expect) {
            g_test_message("%s 0x%" PRIx64 ": 0x%x, expected 0x%x",
                           regs[i].name, regs[i].addr, v, regs[i].expect);
        }
        g_assert_cmphex(v, ==, regs[i].expect);
    }
    qtest_quit(qts);
}

static void test_constants(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    unsigned n = 0;

    for (size_t i = 0; i < G_N_ELEMENTS(regs); i++) {
        if (!regs[i].constant) {
            continue;
        }
        g_assert_cmphex(regs[i].ro, ==, 0xFFFFFFFF);
        wr(qts, regs[i].addr, ~regs[i].reset);
        g_assert_cmphex(rd(qts, regs[i].addr), ==, regs[i].reset);
        wr(qts, regs[i].addr, 0);
        g_assert_cmphex(rd(qts, regs[i].addr), ==, regs[i].reset);
        n++;
    }
    g_assert_cmpuint(n, >, 300);
    qtest_quit(qts);
}

static void claim(QTestState *qts, uint64_t b)
{
    g_assert_cmphex(rd(qts, b + CLAIMSET), ==, 0xF);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0);
    wr(qts, b + CLAIMSET, 0x5);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0x5);
    wr(qts, b + CLAIMSET, 0xF2);            /* bits above the tag dropped */
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0x7);
    wr(qts, b + CLAIMCLR, 0x1);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0x6);
    g_assert_cmphex(rd(qts, b + CLAIMSET), ==, 0xF);
    wr(qts, b + CLAIMCLR, 0xF);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0);
}

static void test_claim_lock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int set = 0; set < 2; set++) {
        uint64_t o = set * SET1;
        uint64_t blk[] = { CTI + o, TPIU + o, FUNNEL + o };

        for (size_t i = 0; i < G_N_ELEMENTS(blk); i++) {
            claim(qts, blk[i]);
            /* no software lock (TI: LSR reset 0): LAR changes nothing */
            g_assert_cmphex(rd(qts, blk[i] + LSR), ==, 0);
            wr(qts, blk[i] + LAR, 0);
            g_assert_cmphex(rd(qts, blk[i] + LSR), ==, 0);
            wr(qts, blk[i] + LAR, 5);           /* LAR keeps nothing */
            g_assert_cmphex(rd(qts, blk[i] + LAR), ==, 0);
            wr(qts, blk[i] + CLAIMSET, 0x8);    /* writes still land */
            g_assert_cmphex(rd(qts, blk[i] + CLAIMCLR), ==, 0x8);
            wr(qts, blk[i] + CLAIMCLR, 0x8);
        }
    }
    qtest_quit(qts);
}

static void test_cti(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int set = 0; set < 2; set++) {
        uint64_t b = CTI + set * SET1;

        wr(qts, b + CTIOUTEN(0), 0x1);
        wr(qts, b + CTIOUTEN(5), 0x2);
        wr(qts, b + CTIAPPSET, 0xFF);       /* four channels */
        g_assert_cmphex(rd(qts, b + CTIAPPSET), ==, 0xF);
        /* GLBEN 0: nothing goes out */
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);
        wr(qts, b + CTICONTROL, 1);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, (1u << 0) | (1u << 5));
        /* CTIGATE is read-only 0 in TI's sheet: no channel leaves */
        g_assert_cmphex(rd(qts, b + CTICHOUTSTAT), ==, 0);
        wr(qts, b + CTIAPPCLR, 0x1);
        g_assert_cmphex(rd(qts, b + CTIAPPCLR), ==, 0);
        g_assert_cmphex(rd(qts, b + CTIAPPSET), ==, 0xE);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 1u << 5);
        wr(qts, b + CTIAPPCLR, 0xF);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);
        /* no trigger inputs, no CTM */
        g_assert_cmphex(rd(qts, b + CTITRIGINSTAT), ==, 0);
        g_assert_cmphex(rd(qts, b + CTICHINSTAT), ==, 0);
        wr(qts, b + CTIAPPSET, 0x2);
        wr(qts, b + CTICONTROL, 0);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);

        /* each of the 8 trigger outputs: CTIOUTENn & the channels */
        wr(qts, b + CTIAPPCLR, 0xF);
        for (int n = 0; n < 8; n++) {
            wr(qts, b + CTIOUTEN(n), 1u << (n % 4));
            g_assert_cmphex(rd(qts, b + CTIOUTEN(n)), ==, 1u << (n % 4));
        }
        wr(qts, b + CTICONTROL, 1);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);
        wr(qts, b + CTIAPPSET, 0x1);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0x11);
        wr(qts, b + CTIAPPSET, 0x4);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0x55);
        wr(qts, b + CTIAPPSET, 0xA);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0xFF);
        /* CTIAPPPULSE, CTIINTACK: nothing to read, the channels stay */
        wr(qts, b + CTIAPPPULSE, 0xF);
        g_assert_cmphex(rd(qts, b + CTIAPPPULSE), ==, 0);
        wr(qts, b + CTIINTACK, 0xFF);
        g_assert_cmphex(rd(qts, b + CTIINTACK), ==, 0);
        g_assert_cmphex(rd(qts, b + CTIAPPSET), ==, 0xF);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0xFF);
        wr(qts, b + CTIAPPCLR, 0x5);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0xAA);
        wr(qts, b + CTICONTROL, 0);
        g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);
    }
    qtest_quit(qts);
}

static void test_power_ap(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int set = 0; set < 2; set++) {
        uint64_t sys = SYS_PRECREG + set * SET1;
        uint64_t core = CORE_PRECREG0 + set * SET1;

        g_assert_cmphex(rd(qts, sys), ==, 0);
        /* DBGCON without its write enable: kept */
        wr(qts, sys, 0x00090000);
        g_assert_cmphex(rd(qts, sys), ==, 0);
        /* with DBGCON_WE: taken (the enable bit is R/W in TI's sheet) */
        wr(qts, sys, 0x00190000);
        g_assert_cmphex(rd(qts, sys), ==, 0x00190000);
        /* another value without WE: DBGCON stays 9, WE stored 0 */
        wr(qts, sys, 0x00030040);
        g_assert_cmphex(rd(qts, sys), ==, 0x00090040);
        /*
         * RST_OCCURED 14 (TI: write 1 clears): a 1 written does not set
         * it as an R/W bit would; nothing sets it in the model, so the
         * clearing itself is not shown
         */
        wr(qts, sys, 0x00094040);
        g_assert_cmphex(rd(qts, sys), ==, 0x00090040);
        wr(qts, sys, 0x00100000);               /* WE, DBGCON 0 */
        g_assert_cmphex(rd(qts, sys), ==, 0x00100000);
        /* byte lanes: byte 2 holds DBGCON and DBGCON_WE */
        qtest_writeb(qts, sys + 2, 0x09);       /* no WE: kept */
        g_assert_cmphex(rd(qts, sys), ==, 0);
        qtest_writeb(qts, sys + 2, 0x19);
        g_assert_cmphex(rd(qts, sys), ==, 0x00190000);
        qtest_writeb(qts, sys, 0x41);           /* byte 0 leaves DBGCON */
        g_assert_cmphex(rd(qts, sys), ==, 0x00190041);
        qtest_writew(qts, sys, 0x4000);         /* RST_OCCURED not set */
        g_assert_cmphex(rd(qts, sys), ==, 0x00190000);
        qtest_writew(qts, sys + 2, 0x0003);     /* upper half, no WE */
        g_assert_cmphex(rd(qts, sys), ==, 0x00090000);

        /*
         * CORE_PRECREG0: RST_OCCURED 22, PWR_LOSS_DET 21 (TI: write 1
         * clears) are not set by a 1 written; FORCE_ACTIVE 3 is stored
         */
        g_assert_cmphex(rd(qts, core), ==, 0);
        wr(qts, core, (1u << 22) | (1u << 21) | (1u << 3));
        g_assert_cmphex(rd(qts, core), ==, 1u << 3);    /* FORCE_ACTIVE */
        /* read-only status bits (POWERED 5, PRESENT 0) stay 0 */
        wr(qts, core, (1u << 5) | 1u);
        g_assert_cmphex(rd(qts, core), ==, 0);
        /* byte 2: DEBUG_POWER 19 stored, bits 22 and 21 not set */
        qtest_writeb(qts, core + 2, 0x68);
        g_assert_cmphex(rd(qts, core), ==, 1u << 19);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-debugss-wrap/resets", test_resets);
    qtest_add_func("/j784s4-debugss-wrap/constants", test_constants);
    qtest_add_func("/j784s4-debugss-wrap/claim-lock", test_claim_lock);
    qtest_add_func("/j784s4-debugss-wrap/cti", test_cti);
    qtest_add_func("/j784s4-debugss-wrap/power-ap", test_power_ap);
    return g_test_run();
}
