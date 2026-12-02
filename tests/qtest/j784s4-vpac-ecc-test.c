/*
 * QTest: the J784S4 VPAC VISS and LDC ECC aggregators' own registers
 * (TRM 6.7.3.1.13 for VISS, the aggregator registers of 12.10.6.3): the
 * serial read of a RAM wrapper's register through VECTOR (12.10.6.2.3)
 * and the aggregator's parity / serial bus timeout counts with their
 * enables and the non-correctable level into ESM0. The shape of
 * j784s4-periph-ecc-test's /j784s4-periph-ecc/cpsw2g-regs, here on
 * VPAC0 and VPAC1 (register workbook sheet 248; ESM0 events from TI's
 * appendix, 002-interrupts-outputs.csv).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM0            0x00700000ULL

/* aggregator registers (TRM 12.10.6.3) */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_RSV_SVBUS(o) (o)             /* 0x10-0x3B: the fetched register */
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c
#define VEC_RD_SVBUS    (1u << 15)
#define VEC_DONE        (1u << 24)
#define VEC_ADDR(a)     ((uint32_t)(a) << 16)
/* RAM wrapper registers by VECTOR (TRM 12.10.6.3.1 on) */
#define EP_REV          0x10
#define EP_ERR_CTRL1    0x18
#define EP_REV_VAL      0x66a49a02
/* AGGR_STATUS counts and AGGR_ENABLE bits */
#define AGGR_PARITY     0x1             /* count 1:0, enable bit 0 */
#define AGGR_TIMEOUT    0x4             /* count 3:2 */
#define AGGR_EN_PARITY  0x1
#define AGGR_EN_TIMEOUT 0x2

static const struct {
    const char *name;
    uint64_t addr;
    uint32_t rev, num_rams;
    int ded;                            /* ESM0 event */
} aggr[] = {
    { "vpac0_viss_ecc_aggr", 0x2a61000ULL, 0x66a03a01, 93, 223 },
    { "vpac0_ldc_ecc_aggr", 0x2a63000ULL, 0x66a02a01, 12, 227 },
    { "vpac1_viss_ecc_aggr", 0x2a65000ULL, 0x66a03a01, 93, 275 },
    { "vpac1_ldc_ecc_aggr", 0x2a67000ULL, 0x66a02a01, 12, 277 },
};

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) &
           (1u << (ev % 32));
}

/*
 * The event's level now: RAW latches (an ESM level group keeps the raw
 * status until STS_j is written 1, which latches a level still high
 * again), so clear it first.
 */
static bool esm_level(QTestState *q, int ev)
{
    qtest_writel(q, ESM0 + 0x404 + (ev / 32) * 0x20, 1u << (ev % 32));
    return esm_raw(q, ev);
}

/*
 * VECTOR: ECC_VECTOR selects a RAM, RD_SVBUS with RD_SVBUS_ADDRESS
 * fetches one of its wrapper's registers (the read completes at once in
 * the model: RD_SVBUS_DONE is set on the next read), the data reads at
 * that offset; a VECTOR write without RD_SVBUS (here: the one that
 * selects the RAM for a wrapper write) reads DONE 0 again.
 */
static void test_vector(void)
{
    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        QTestState *q = start();
        uint64_t b = aggr[i].addr;
        uint32_t rams[2] = { 0, aggr[i].num_rams - 1 };

        g_test_message("%s", aggr[i].name);
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, aggr[i].rev);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, aggr[i].num_rams);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0);
        for (int k = 0; k < ARRAY_SIZE(rams); k++) {
            uint32_t ram = rams[k], row = 0x2a + ram;

            /* the wrapper's REV (0x10) */
            qtest_writel(q, b + EA_VECTOR,
                         ram | VEC_RD_SVBUS | VEC_ADDR(EP_REV));
            g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) &
                            (VEC_DONE | 0xff07ff), ==,
                            VEC_DONE | VEC_ADDR(EP_REV) | ram);
            g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_REV)), ==,
                            EP_REV_VAL);
            /* select the RAM, no read: DONE 0; write its ERR_CTRL1 */
            qtest_writel(q, b + EA_VECTOR, ram);
            g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, ram);
            qtest_writel(q, b + EP_ERR_CTRL1, row);
            /* and fetch it back */
            qtest_writel(q, b + EA_VECTOR,
                         ram | VEC_RD_SVBUS | VEC_ADDR(EP_ERR_CTRL1));
            g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) &
                            (VEC_DONE | 0xff07ff), ==,
                            VEC_DONE | VEC_ADDR(EP_ERR_CTRL1) | ram);
            g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_ERR_CTRL1)),
                            ==, row);
        }
        /* the two RAMs kept their own ERR_CTRL1 */
        qtest_writel(q, b + EA_VECTOR,
                     rams[0] | VEC_RD_SVBUS | VEC_ADDR(EP_ERR_CTRL1));
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_ERR_CTRL1)), ==,
                        0x2a + rams[0]);
        qtest_quit(q);
    }
}

/*
 * AGGR_*: AGGR_STATUS_SET (R/WI) counts PARITY (1:0) and TIMEOUT (3:2) up
 * to 3 and no further, AGGR_STATUS_CLR (R/WD) counts them down to 0 and no
 * further, both read the counts; AGGR_ENABLE_SET / _CLR set and clear the
 * two enables, both read them; a non-zero count whose enable is set holds
 * the aggregator's non-correctable level (ESM0) until the enable is
 * cleared or the count is 0.
 */
static void test_aggr(void)
{
    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        QTestState *q = start();
        uint64_t b = aggr[i].addr;
        int ded = aggr[i].ded;

        g_test_message("%s", aggr[i].name);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);

        /* counts up: PARITY alone, then both; saturate at 3 */
        qtest_writel(q, b + EA_AGGR_ST_SET, AGGR_PARITY);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x1);
        qtest_writel(q, b + EA_AGGR_ST_SET, AGGR_PARITY | AGGR_TIMEOUT);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x6);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 0x6);
        for (int k = 0; k < 4; k++) {
            qtest_writel(q, b + EA_AGGR_ST_SET, AGGR_PARITY | AGGR_TIMEOUT);
        }
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0xf);

        /* not enabled: no event; PARITY enabled: the level */
        g_assert_false(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_EN_SET, AGGR_EN_PARITY);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==,
                        AGGR_EN_PARITY);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_CLR), ==,
                        AGGR_EN_PARITY);
        g_assert_true(esm_level(q, ded));
        /* until AGGR_ENABLE_CLR */
        qtest_writel(q, b + EA_AGGR_EN_CLR, AGGR_EN_PARITY);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);
        g_assert_false(esm_level(q, ded));

        /* TIMEOUT enabled: the level until its count is 0 */
        qtest_writel(q, b + EA_AGGR_EN_SET, AGGR_EN_TIMEOUT);
        g_assert_true(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, AGGR_TIMEOUT);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0xb);
        g_assert_true(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, AGGR_TIMEOUT);
        qtest_writel(q, b + EA_AGGR_ST_CLR, AGGR_TIMEOUT);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x3);
        g_assert_false(esm_level(q, ded));
        /* PARITY still counts 3: its enable brings the level back */
        qtest_writel(q, b + EA_AGGR_EN_SET, AGGR_EN_PARITY);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==,
                        AGGR_EN_PARITY | AGGR_EN_TIMEOUT);
        g_assert_true(esm_level(q, ded));

        /* counts down to 0 and no further */
        for (int k = 0; k < 4; k++) {
            qtest_writel(q, b + EA_AGGR_ST_CLR, AGGR_PARITY | AGGR_TIMEOUT);
        }
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        g_assert_false(esm_level(q, ded));
        qtest_quit(q);
    }
}

/* ---- the LUT RAMs behind the wrappers ------------------------------- */

#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EP_CTRL         0x14
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT2    0x24
#define CTRL_BASE       0x187           /* ECC_CTRL reset, ECC mode */
#define CTRL_FORCE_SEC  (1u << 3)
#define CTRL_FORCE_DED  (1u << 4)
#define CTRL_N_ROW      (1u << 5)
#define CTRL_ONCE       (1u << 6)

static void wrap_write(QTestState *q, uint64_t b, uint32_t ram, uint32_t off,
                       uint32_t v)
{
    qtest_writel(q, b + EA_VECTOR, ram);
    qtest_writel(q, b + off, v);
}

static uint32_t wrap_read(QTestState *q, uint64_t b, uint32_t ram,
                          uint32_t off)
{
    qtest_writel(q, b + EA_VECTOR, ram | VEC_RD_SVBUS | VEC_ADDR(off));
    g_assert_true(qtest_readl(q, b + EA_VECTOR) & VEC_DONE);
    return qtest_readl(q, b + off);
}

/*
 * A LUT window of sheet 248 and the sheet-9 RAM behind one half of its
 * words (ti-j784s4-vpac.c vpac_ecc_luts): word j is row j, the RAM's
 * bits at @sh, @width wide.
 */
static const struct {
    const char *what;
    uint64_t agg, lut;
    uint32_t ram, sh, width;
    int corr, uncorr;                   /* ESM0 events */
} lut[] = {
    { "vpac0 LDC DUALY_LUT LUT_1 (bank 1)", 0x2a63000ULL, 0x03820800ULL,
      1, 16, 12, 226, 227 },
    { "vpac0 LDC DUALC_LUT LUT_0 (bank 0)", 0x2a63000ULL, 0x03821000ULL,
      2, 0, 12, 226, 227 },
    { "vpac1 LDC DUALY_LUT LUT_0 (bank 0)", 0x2a67000ULL, 0x03c20800ULL,
      0, 0, 12, 276, 277 },
    { "vpac0 VISS PWL LUT1 DATA_L (RAM0)", 0x2a61000ULL, 0x03921800ULL,
      0, 0, 16, 222, 223 },
    { "vpac0 VISS H3A LUT DATA_U (RAM1)", 0x2a61000ULL, 0x03922800ULL,
      11, 16, 10, 222, 223 },
    { "vpac1 VISS LSC table (RAM)", 0x2a65000ULL, 0x03d28000ULL,
      9, 0, 32, 274, 275 },
    { "vpac1 VISS DPC LUT (RAM)", 0x2a65000ULL, 0x03d23000ULL,
      8, 0, 29, 274, 275 },
};

/*
 * TRM 12.10.6.2.7.4.3 (an injection is seen on the next access of the
 * armed row) on the VPAC LUT RAMs (6.7.3.1.13 VISS SECDED wrappers,
 * 6.7.3.2.2.4 Table 6-135 RAWFE LUTs, 6.7.4.2.4 Table 6-157 LDC ECC
 * events): FORCE_SEC on row 5 reports nothing until software reads LUT
 * word 5; a read of another word changes nothing; the read of word 5
 * returns the data corrected, counts ECC_SEC (read back in CLR_ECC_SEC too)
 * with ECC_BIT1 and the row in
 * ECC_ERR_STAT2, sets the RAM's SEC status and the aggregator's corrected
 * level into ESM0; ERROR_ONCE drops the force bit, so the next read counts
 * nothing. FORCE_DED with FORCE_N_ROW: the next read of any word returns
 * the RAM's half with ECC_ERR_CTRL2's two bits flipped (the other half as
 * stored), counts ECC_DED, sets the DED status and the uncorrected level;
 * the data itself stays as written.
 */
static void test_lut_inject(void)
{
    for (int i = 0; i < ARRAY_SIZE(lut); i++) {
        QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                                   "offscope-alarm=off");
        uint64_t b = lut[i].agg, w5 = lut[i].lut + 5 * 4;
        uint32_t ram = lut[i].ram, bit = 1u << ram;
        uint32_t fmask = (uint32_t)(((1ull << lut[i].width) - 1) <<
                                    lut[i].sh);
        uint32_t data = 0x0a5c0a5cu & (lut[i].width == 32 ? ~0u :
                                       lut[i].width > 16 ? 0x1fffffffu :
                                       0x03ff03ffu);
        uint32_t flip;

        g_test_message("%s", lut[i].what);
        qtest_writel(q, w5, data);
        qtest_writel(q, lut[i].lut + 7 * 4, data);
        qtest_writel(q, b + EA_SEC_EN_SET0, bit);
        qtest_writel(q, b + EA_DED_EN_SET0, bit);

        /* SEC on row 5, bit 3, error once: nothing before the read */
        wrap_write(q, b, ram, EP_ERR_CTRL1, 5);
        wrap_write(q, b, ram, EP_ERR_CTRL2, 3);
        wrap_write(q, b, ram, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC |
                                       CTRL_ONCE);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 0);
        g_assert_false(esm_level(q, lut[i].corr));
        g_assert_cmphex(qtest_readl(q, lut[i].lut + 7 * 4), ==, data);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 0);
        /* the read of row 5: corrected data, the SEC logged */
        g_assert_cmphex(qtest_readl(q, w5), ==, data);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, bit);
        g_assert_true(esm_level(q, lut[i].corr));
        g_assert_cmphex(wrap_read(q, b, ram, EP_ERR_STAT1), ==,
                        (3u << 16) | 0x101);
        g_assert_cmphex(wrap_read(q, b, ram, EP_ERR_STAT2), ==, 5);
        g_assert_cmphex(wrap_read(q, b, ram, EP_CTRL) & CTRL_FORCE_SEC,
                        ==, 0);
        g_assert_cmphex(qtest_readl(q, w5), ==, data);
        g_assert_cmphex(wrap_read(q, b, ram, EP_ERR_STAT1) & 3, ==, 1);

        /* DED on bits 1 and 9 of any row */
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
        g_assert_false(esm_level(q, lut[i].uncorr));
        wrap_write(q, b, ram, EP_ERR_CTRL2, 1 | (9u << 16));
        wrap_write(q, b, ram, EP_CTRL, CTRL_BASE | CTRL_FORCE_DED |
                                       CTRL_N_ROW | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
        flip = ((1u << 1) | (1u << 9)) << lut[i].sh;
        g_assert_cmphex(qtest_readl(q, lut[i].lut + 7 * 4), ==,
                        data ^ (flip & fmask));
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, bit);
        g_assert_true(esm_level(q, lut[i].uncorr));
        g_assert_cmphex(wrap_read(q, b, ram, EP_ERR_STAT1) & 0xc, ==, 0x4);
        g_assert_cmphex(wrap_read(q, b, ram, EP_ERR_STAT2), ==, 7);
        g_assert_cmphex(qtest_readl(q, lut[i].lut + 7 * 4), ==, data);
        qtest_quit(q);
    }
}

/*
 * A wrapper with no LUT window (GLBCE statistics memory, VISS RAM 12;
 * LDC mesh memory, LDC RAM 4): the model has no read of the RAM, so an
 * injection is reported at once, as before.
 */
static void test_nowindow_inject(void)
{
    static const struct {
        uint64_t agg;
        uint32_t ram;
        int corr;
    } nw[] = {
        { 0x2a61000ULL, 12, 222 },
        { 0x2a63000ULL, 4, 226 },
    };

    for (int i = 0; i < ARRAY_SIZE(nw); i++) {
        QTestState *q = start();
        uint64_t b = nw[i].agg;

        qtest_writel(q, b + EA_SEC_EN_SET0, 1u << nw[i].ram);
        wrap_write(q, b, nw[i].ram, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==,
                        1u << nw[i].ram);
        g_assert_true(esm_level(q, nw[i].corr));
        qtest_quit(q);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ecc/lut-inject", test_lut_inject);
    qtest_add_func("/j784s4-vpac-ecc/nowindow-inject", test_nowindow_inject);
    qtest_add_func("/j784s4-vpac-ecc/vector", test_vector);
    qtest_add_func("/j784s4-vpac-ecc/aggr", test_aggr);
    return g_test_run();
}
