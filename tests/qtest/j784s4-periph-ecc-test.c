/*
 * QTest: the J784S4 ECC aggregators of the register workbook's peripheral
 * sheets: every instance at its address with its
 * REV and NUM_RAMS, its corrected / uncorrected levels into the ESM
 * events of TI's appendix (interrupt outputs sheet), injection on the
 * next access of the RAMs the model has (MSRAM_512K0-2, PSRAMECC0,
 * PSRAM2KECC0), at once on a FIFO RAM (MMCSD0 RXMEM); the CPSW
 * aggregators' SEC / DED levels into MCU_ESM0 / ESM0.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM0        0x00700000ULL
#define MCU_ESM0    0x40800000ULL

/* aggregator registers (TRM 12.10.6.3) */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EA_SVBUS        0x010           /* RESERVED_SVBUS_j: serial read data */
#define EA_SEC_EOI      0x03c
#define EA_DED_EOI      0x13c
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c
#define VEC_RD_SVBUS    (1u << 15)
#define VEC_RD_DONE     (1u << 24)
/* RAM wrapper registers by VECTOR */
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define CTRL_BASE       0x187           /* ECC_CTRL reset, ECC mode */
#define CTRL_FORCE_SEC  (1u << 3)
#define CTRL_FORCE_DED  (1u << 4)
#define CTRL_N_ROW      (1u << 5)
#define CTRL_ONCE       (1u << 6)

static const struct {
    const char *name;
    uint64_t addr;
    uint32_t rev, num_rams;
    uint64_t esm;
    int corr, uncorr;
} aggr[] = {
    { "pcie0_ecc_aggr0", 0x2a00000ULL, 0x66a02a01, 5, ESM0, 369, 370 },
    { "pcie0_ecc_aggr1", 0x2a01000ULL, 0x66a02a01, 4, ESM0, -1, 371 },
    { "pcie1_ecc_aggr0", 0x2915000ULL, 0x66a02a01, 5, ESM0, 373, 374 },
    { "pcie1_ecc_aggr1", 0x2a02000ULL, 0x66a02a01, 4, ESM0, -1, 375 },
    { "pcie2_ecc_aggr0", 0x2a04000ULL, 0x66a02a01, 5, ESM0, 144, 145 },
    { "pcie2_ecc_aggr1", 0x2a05000ULL, 0x66a02a01, 4, ESM0, -1, 146 },
    { "pcie3_ecc_aggr0", 0x2a06000ULL, 0x66a02a01, 5, ESM0, 149, 150 },
    { "pcie3_ecc_aggr1", 0x2a07000ULL, 0x66a02a01, 4, ESM0, -1, 151 },
    { "mmcsd0_ecc_aggr0", 0x2a24000ULL, 0x66a0ea00, 1, ESM0, 176, 177 },
    { "mmcsd0_ecc_aggr1", 0x2a25000ULL, 0x66a0ea00, 1, ESM0, 178, 179 },
    { "mmcsd1_ecc_aggr0", 0x2a26000ULL, 0x66a0ea00, 1, ESM0, 180, 181 },
    { "mmcsd1_ecc_aggr1", 0x2a27000ULL, 0x66a0ea00, 1, ESM0, 182, 183 },
    { "ufs0_ecc_aggr", 0x2a28000ULL, 0x66a0ea00, 20, ESM0, 96, 97 },
    { "usb0_ecc_aggr", 0x2a13000ULL, 0x66a01a01, 1, ESM0, 126, 127 },
    { "vpac0_ecc_aggr", 0x2a60000ULL, 0x66a03a01, 14, ESM0, 220, 221 },
    { "vpac0_viss_ecc_aggr", 0x2a61000ULL, 0x66a03a01, 93, ESM0, 222, 223 },
    { "vpac0_ldc_ecc_aggr", 0x2a63000ULL, 0x66a02a01, 12, ESM0, 226, 227 },
    { "vpac1_ecc_aggr", 0x2a64000ULL, 0x66a03a01, 14, ESM0, 272, 273 },
    { "vpac1_viss_ecc_aggr", 0x2a65000ULL, 0x66a03a01, 93, ESM0, 274, 275 },
    { "vpac1_ldc_ecc_aggr", 0x2a67000ULL, 0x66a02a01, 12, ESM0, 276, 277 },
    { "dss_dsi0_ecc_aggr", 0x4700000ULL, 0x66a0ea00, 1, ESM0, -1, 246 },
    { "dss_dsi1_ecc_aggr", 0x4701000ULL, 0x66a0ea00, 1, ESM0, -1, 249 },
    { "dss_edp0_core_ecc_aggr", 0x2ac0000ULL, 0x66a0ea00, 3, ESM0, -1, 234 },
    { "dss_edp0_phy_ecc_aggr", 0x2ac1000ULL, 0x66a0ea00, 5, ESM0, -1, 235 },
    { "dss_edp0_dsc_ecc_aggr", 0x2ac2000ULL, 0x66a0ea00, 8, ESM0, -1, 236 },
    { "csi_tx_if0_ecc_aggr", 0x2a38000ULL, 0x66a02a01, 3, ESM0, 216, 217 },
    { "csi_tx_if0_byte_ecc_aggr", 0x2a38400ULL, 0x66a02a01, 2, ESM0, 214, 215 },
    { "csi_tx_if1_ecc_aggr", 0x2a39000ULL, 0x66a02a01, 3, ESM0, 282, 283 },
    { "csi_tx_if1_byte_ecc_aggr", 0x2a39400ULL, 0x66a02a01, 2, ESM0, 280, 281 },
    { "mcu_i3c0_p_ecc_aggr", 0x40720000ULL, 0x66a0ea00, 1, MCU_ESM0, -1, 20 },
    { "mcu_i3c0_s_ecc_aggr", 0x40721000ULL, 0x66a0ea00, 9, MCU_ESM0, -1, 21 },
    { "mcu_i3c1_p_ecc_aggr", 0x40722000ULL, 0x66a0ea00, 1, MCU_ESM0, -1, 22 },
    { "mcu_i3c1_s_ecc_aggr", 0x40723000ULL, 0x66a0ea00, 9, MCU_ESM0, -1, 23 },
    { "mcu_fss0_hbmc_ecc_aggr", 0x47060000ULL, 0x66a0ea00, 15, MCU_ESM0, 28, 29 },
    { "mcu_fss0_ospi0_ecc_aggr", 0x47068000ULL, 0x66a0ea00, 1, MCU_ESM0, 24, 25 },
    { "mcu_fss0_ospi1_ecc_aggr", 0x47064000ULL, 0x66a0ea00, 1, MCU_ESM0, 26, 27 },
    { "msram_512k0_ecc_aggr", 0x2a2f000ULL, 0x66a03a01, 3, ESM0, 170, 171 },
    { "msram_512k1_ecc_aggr", 0x2afc000ULL, 0x66a03a01, 3, ESM0, 228, 229 },
    { "msram_512k2_ecc_aggr", 0x2aff000ULL, 0x66a03a01, 3, ESM0, 286, 287 },
    { "psramecc0_ecc_aggr", 0xc00000ULL, 0x66a03a01, 3, ESM0, 172, 173 },
    { "psram2kecc0_ecc_aggr", 0xc01000ULL, 0x66a03a01, 3, ESM0, 174, 175 },
    { "compute_cluster0_a72ss0_common_ecc_aggr", 0x4d20010000ULL, 0x66a03a01, 47, 0, -1, -1 },
    { "compute_cluster0_a72ss0_core0_ecc_aggr", 0x4d20010400ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss0_core1_ecc_aggr", 0x4d20010800ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss0_core2_ecc_aggr", 0x4d20010c00ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss0_core3_ecc_aggr", 0x4d20011000ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss1_common_ecc_aggr", 0x4d20020000ULL, 0x66a03a01, 47, 0, -1, -1 },
    { "compute_cluster0_a72ss1_core0_ecc_aggr", 0x4d20020400ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss1_core1_ecc_aggr", 0x4d20020800ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss1_core2_ecc_aggr", 0x4d20020c00ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_a72ss1_core3_ecc_aggr", 0x4d20021000ULL, 0x66a03a01, 25, 0, -1, -1 },
    { "compute_cluster0_cfg_wrap_0_ecc_aggr", 0x4d200c0000ULL, 0x66a03a01, 6, 0, -1, -1 },
};

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static bool esm_raw(QTestState *q, uint64_t esm, int ev)
{
    return qtest_readl(q, esm + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

static void test_reset(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        g_test_message("%s @0x%" PRIx64, aggr[i].name, aggr[i].addr);
        g_assert_cmphex(qtest_readl(q, aggr[i].addr + EA_REV), ==,
                        aggr[i].rev);
        g_assert_cmpuint(qtest_readl(q, aggr[i].addr + EA_STAT) & 0x7ff, ==,
                         aggr[i].num_rams);
        g_assert_cmphex(qtest_readl(q, aggr[i].addr + EA_SEC_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(q, aggr[i].addr + EA_DED_STATUS0), ==, 0);
    }
    qtest_quit(q);
}

/* the level outputs: pending (R/W1TS status) and enabled -> ESM event */
static void test_esm(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;

        if (!aggr[i].esm) {
            continue;
        }
        g_test_message("%s -> %s %d / %d", aggr[i].name,
                       aggr[i].esm == ESM0 ? "ESM0" : "MCU_ESM0",
                       aggr[i].corr, aggr[i].uncorr);
        if (aggr[i].corr >= 0) {
            g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].corr));
            qtest_writel(q, b + EA_SEC_STATUS0, 1);
            g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].corr));
            qtest_writel(q, b + EA_SEC_EN_SET0, 1);
            g_assert_true(esm_raw(q, aggr[i].esm, aggr[i].corr));
        }
        g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].uncorr));
        qtest_writel(q, b + EA_DED_STATUS0, 1);
        qtest_writel(q, b + EA_DED_EN_SET0, 1);
        g_assert_true(esm_raw(q, aggr[i].esm, aggr[i].uncorr));
    }
    qtest_quit(q);
}

static void wrap_write(QTestState *q, uint64_t b, uint32_t ram, uint32_t off,
                       uint32_t v)
{
    qtest_writel(q, b + EA_VECTOR, ram);
    qtest_writel(q, b + off, v);
}

/*
 * A forced error on a RAM the model has: nothing until the RAM is read
 * (TRM 12.10.6.2.7.4.3), then the status bit, the ESM event; a SEC read
 * returns the data corrected, a DED read with the two bits of ECC_ERR_CTRL2
 * flipped.
 */
static void ram_inject(uint64_t b, uint32_t ram, uint64_t mem, int cev,
                       int uev)
{
    QTestState *q = start();
    uint32_t v;

    qtest_writel(q, mem + 0x40, 0x12345678);
    qtest_writel(q, b + EA_SEC_EN_SET0, 1u << ram);
    qtest_writel(q, b + EA_DED_EN_SET0, 1u << ram);
    /* SEC on bit 5 of the row of 0x40, error once */
    wrap_write(q, b, ram, EP_ERR_CTRL2, 5);
    wrap_write(q, b, ram, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_N_ROW |
                                   CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 0);
    g_assert_false(esm_raw(q, ESM0, cev));
    v = qtest_readl(q, mem + 0x40);
    g_assert_cmphex(v, ==, 0x12345678);
    g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1u << ram);
    g_assert_true(esm_raw(q, ESM0, cev));
    /* ERROR_ONCE: the force bit is gone */
    qtest_writel(q, b + EA_VECTOR, ram | (EP_CTRL << 16) | (1u << 15));
    g_assert_cmphex(qtest_readl(q, b + EP_CTRL) & CTRL_FORCE_SEC, ==, 0);
    /* DED on bits 5 and 9 */
    wrap_write(q, b, ram, EP_ERR_CTRL2, 5 | (9u << 16));
    wrap_write(q, b, ram, EP_CTRL, CTRL_BASE | CTRL_FORCE_DED | CTRL_N_ROW |
                                   CTRL_ONCE);
    g_assert_false(esm_raw(q, ESM0, uev));
    v = qtest_readl(q, mem + 0x40);
    g_assert_cmphex(v, ==, 0x12345678 ^ (1u << 5) ^ (1u << 9));
    g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 1u << ram);
    g_assert_true(esm_raw(q, ESM0, uev));
    /* the data itself was not changed */
    g_assert_cmphex(qtest_readl(q, mem + 0x40), ==, 0x12345678);
    qtest_quit(q);
}

static void test_msram(void)
{
    for (int n = 0; n < 3; n++) {
        static const int ev[3] = { 170, 228, 286 };
        static const uint64_t agg[3] = { 0x02a2f000, 0x02afc000, 0x02aff000 };

        ram_inject(agg[n], 0, 0x4f02000000ULL + n * 0x80000, ev[n],
                   ev[n] + 1);
    }
}

static void test_psram(void)
{
    ram_inject(0x00c00000, 1, 0x00200000, 172, 173);    /* PSRAMECC0 */
    ram_inject(0x00c01000, 1, 0x00000000, 174, 175);    /* PSRAM2KECC0 */
}

/* MSRAM_512K0_RAM is RAM now (was an unimplemented window) */
static void test_msram_ram(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        uint64_t a = 0x4f02000000ULL + n * 0x80000;

        qtest_writel(q, a, 0xa5a50000 + n);
        qtest_writel(q, a + 0x7fffc, 0x5a5a0000 + n);
    }
    for (int n = 0; n < 3; n++) {
        uint64_t a = 0x4f02000000ULL + n * 0x80000;

        g_assert_cmphex(qtest_readl(q, a), ==, 0xa5a50000 + n);
        g_assert_cmphex(qtest_readl(q, a + 0x7fffc), ==, 0x5a5a0000 + n);
    }
    qtest_quit(q);
}

/* a FIFO RAM (not memory): the injection reports at once */
static void test_fifo(void)
{
    QTestState *q = start();
    uint64_t b = 0x02a24000;    /* MMCSD0 RXMEM */

    qtest_writel(q, b + EA_SEC_EN_SET0, 1);
    wrap_write(q, b, 0, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC);
    g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1);
    g_assert_true(esm_raw(q, ESM0, 176));
    qtest_quit(q);
}

/*
 * The CPSW ECC aggregators (MCU_CPSW0, CPSW1, CPSW9G = CPSW_9XUSS_J7AM0):
 * an injection into a RAM that is not a packet header RAM (the 9G's ALE
 * RAM 0, the 2G's EST RAM 19; the header RAMs need P0_CONTROL
 * RX/TX_ECC_ERR_EN, ti-k3-cpsw9g-fc-test.c), not memory in the model: at
 * once, sets the
 * SEC / DED status; enabled, its level reaches the ESM event of TI's
 * appendix 002-interrupts-outputs.csv (ECC_SEC_PEND / ECC_DED_PEND rows).
 */
static void test_cpsw(void)
{
    static const struct {
        const char *name;
        uint64_t addr, esm;
        int sec, ded, ram;
    } cpsw[] = {
        { "mcu_cpsw0", 0x40709000ULL, MCU_ESM0, 14, 15, 19 },
        { "main_cpsw1", 0x02a22000ULL, ESM0, 38, 39, 19 },
        { "main_cpsw0 (CPSW9G)", 0x02a21000ULL, ESM0, 306, 307, 0 },
    };

    for (int i = 0; i < ARRAY_SIZE(cpsw); i++) {
        QTestState *q = start();
        uint64_t b = cpsw[i].addr;

        g_test_message("%s -> %s %d / %d", cpsw[i].name,
                       cpsw[i].esm == ESM0 ? "ESM0" : "MCU_ESM0",
                       cpsw[i].sec, cpsw[i].ded);
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].sec));
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        /* SEC, not enabled: the status only */
        wrap_write(q, b, cpsw[i].ram, EP_CTRL,
                   CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==,
                        1u << cpsw[i].ram);
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].sec));
        qtest_writel(q, b + EA_SEC_EN_SET0, 1u << cpsw[i].ram);
        g_assert_true(esm_raw(q, cpsw[i].esm, cpsw[i].sec));
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        /* DED, enabled first */
        qtest_writel(q, b + EA_DED_EN_SET0, 1u << cpsw[i].ram);
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        wrap_write(q, b, cpsw[i].ram, EP_CTRL,
                   CTRL_BASE | CTRL_FORCE_DED | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==,
                        1u << cpsw[i].ram);
        g_assert_true(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        qtest_quit(q);
    }
}

/*
 * The CPSW aggregators' own registers (TRM 12.10.6.2.3, 12.10.6.2.5,
 * 12.10.6.2.7.4; sheets 69 / 70 CPSW_ECC_*): REV and NUM_RAMS (20); a
 * serial read by ECC_VECTOR RD_SVBUS completes (RD_SVBUS_DONE) and
 * RESERVED_SVBUS at the fetched offset gives the wrapper register (ECC_CTRL,
 * reset 187h), 0 at the other offsets, nothing after a VECTOR write without
 * RD_SVBUS; the status registers set by software (W1TS) and their level
 * into the ESM once enabled; EOI reads 0 and leaves the status; the
 * aggregator's PARITY / TIMEOUT counts count up by AGGR_STATUS_SET and down
 * by AGGR_STATUS_CLR (both read the counts) and, enabled by
 * AGGR_ENABLE_SET, are an uncorrected error.
 */
static void test_cpsw_regs(void)
{
    static const struct {
        uint64_t addr, esm;
        uint32_t rev;
        int sec, ded;
    } cpsw[] = {
        { 0x40709000ULL, MCU_ESM0, 0x66a02a01, 14, 15 },
        { 0x02a22000ULL, ESM0, 0x66a02a01, 38, 39 },
        { 0x02a21000ULL, ESM0, 0x66a03a01, 306, 307 },
    };

    for (int i = 0; i < ARRAY_SIZE(cpsw); i++) {
        QTestState *q = start();
        uint64_t b = cpsw[i].addr;

        g_test_message("CPSW ECC aggregator @0x%" PRIx64, b);
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, cpsw[i].rev);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, 0x14);
        qtest_writel(q, b + EA_REV, 0);
        qtest_writel(q, b + EA_STAT, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, cpsw[i].rev);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, 0x14);

        /* serial read of RAM 3's ECC_CTRL */
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0);
        qtest_writel(q, b + EA_VECTOR, 3 | (EP_CTRL << 16) | VEC_RD_SVBUS);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==,
                        VEC_RD_DONE | (EP_CTRL << 16) | VEC_RD_SVBUS | 3);
        g_assert_cmphex(qtest_readl(q, b + EP_CTRL), ==, CTRL_BASE);
        g_assert_cmphex(qtest_readl(q, b + EA_SVBUS), ==, 0);
        qtest_writel(q, b + EA_VECTOR, 3);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 3);
        g_assert_cmphex(qtest_readl(q, b + EP_CTRL), ==, 0);

        /* status by software, EOI */
        qtest_writel(q, b + EA_SEC_STATUS0, 1);
        qtest_writel(q, b + EA_DED_STATUS0, 2);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 2);
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].sec));
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        qtest_writel(q, b + EA_SEC_EN_SET0, 1);
        g_assert_true(esm_raw(q, cpsw[i].esm, cpsw[i].sec));
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        qtest_writel(q, b + EA_SEC_EOI, 1);
        qtest_writel(q, b + EA_DED_EOI, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 2);
        qtest_quit(q);

        /* the aggregator's own error counts */
        q = start();
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        qtest_writel(q, b + EA_AGGR_ST_SET, 1);
        qtest_writel(q, b + EA_AGGR_ST_SET, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 2);
        qtest_writel(q, b + EA_AGGR_ST_CLR, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 1);
        qtest_writel(q, b + EA_AGGR_ST_SET, 4);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 5);
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        qtest_writel(q, b + EA_AGGR_EN_SET, 2);
        g_assert_true(esm_raw(q, cpsw[i].esm, cpsw[i].ded));
        g_assert_false(esm_raw(q, cpsw[i].esm, cpsw[i].sec));
        qtest_writel(q, b + EA_AGGR_EN_CLR, 2);
        qtest_writel(q, b + EA_AGGR_ST_CLR, 5);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        qtest_quit(q);
    }
}

/*
 * The CPSW2G aggregators (MCU_CPSW0 and CPSW1: register workbook sheet 69
 * CPSW_ECC, TRM SPRUJ52E 12.10.6.2-3) register by register: REV and
 * NUM_RAMS read-only; VECTOR selects a RAM wrapper, RD_SVBUS with
 * RD_SVBUS_ADDRESS fetches one of its registers into RESERVED_SVBUS
 * (12.10.6.2.3) with RD_SVBUS_DONE, which a VECTOR write clears (W1TC
 * "write of any value"); SEC/DED_STATUS_REG0 are R/W1TS pending bits
 * whose enabled level reaches the ESM, EOI reads 0 and leaves them;
 * AGGR_STATUS_SET counts an aggregator error up (R/WI, 2 bits),
 * AGGR_STATUS_CLR down (R/WD), the enabled count drives the DED level.
 */
#define EA_RSV_SVBUS(o) (o)             /* 0x10-0x3B: the fetched register */
#define VEC_DONE        (1u << 24)
#define VEC_ADDR(a)     ((uint32_t)(a) << 16)

/*
 * The event's level now: RAW latches (an ESM level group keeps the raw
 * status until STS_j is written 1, which latches a level still high
 * again), so clear it first.
 */
static bool esm_level(QTestState *q, uint64_t esm, int ev)
{
    qtest_writel(q, esm + 0x404 + (ev / 32) * 0x20, 1u << (ev % 32));
    return esm_raw(q, esm, ev);
}

static void test_cpsw_ecc_regs(gconstpointer data)
{
    static const struct {
        const char *name;
        uint64_t addr, esm;
        int sec, ded;
        uint32_t rev;
    } all[] = {
        { "mcu_cpsw0", 0x40709000ULL, MCU_ESM0, 14, 15, 0x66a02a01 },
        { "main_cpsw1", 0x02a22000ULL, ESM0, 38, 39, 0x66a02a01 },
        /* sheet 70 CPSW_9XUSS_J7AM ECC: REVRTL 7h */
        { "main_cpsw0 (CPSW9G)", 0x02a21000ULL, ESM0, 306, 307, 0x66a03a01 },
    };
    bool g9 = GPOINTER_TO_INT(data);
    typeof(all[0]) *c = g9 ? &all[2] : &all[0];
    int n = g9 ? 1 : 2;

    for (int i = 0; i < n; i++) {
        QTestState *q = start();
        uint64_t b = c[i].addr;

        g_test_message("%s", c[i].name);
        /* REV (66A02A01h, the 9G 66A03A01h), STAT NUM_RAMS 14h: read-only */
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, c[i].rev);
        qtest_writel(q, b + EA_REV, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, c[i].rev);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, 0x14);
        qtest_writel(q, b + EA_STAT, 0x7ff);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, 0x14);

        /* serial read of RAM 19's wrapper: REV (0x10), ERR_CTRL1 (0x18) */
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0);
        qtest_writel(q, b + EA_VECTOR, 19 | VEC_RD_SVBUS | VEC_ADDR(0x10));
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) &
                        (VEC_DONE | 0xff07ff), ==,
                        VEC_DONE | VEC_ADDR(0x10) | 19);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(0x10)), ==,
                        0x66a49a02);
        wrap_write(q, b, 19, EP_ERR_CTRL1, 0x2a);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & VEC_DONE, ==, 0);
        qtest_writel(q, b + EA_VECTOR, 19 | VEC_RD_SVBUS | VEC_ADDR(0x18));
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & VEC_DONE, ==,
                        VEC_DONE);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(0x18)), ==, 0x2a);

        /* status W1TS, enabled level to the ESM, EOI reads 0, keeps it */
        qtest_writel(q, b + EA_SEC_STATUS0, 1u << 19);
        qtest_writel(q, b + EA_DED_STATUS0, 1u << 7);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1u << 19);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 1u << 7);
        g_assert_false(esm_raw(q, c[i].esm, c[i].sec));
        qtest_writel(q, b + EA_SEC_EN_SET0, 1u << 19);
        qtest_writel(q, b + EA_DED_EN_SET0, 1u << 7);
        g_assert_true(esm_raw(q, c[i].esm, c[i].sec));
        g_assert_true(esm_raw(q, c[i].esm, c[i].ded));
        qtest_writel(q, b + EA_SEC_EOI, 1);
        qtest_writel(q, b + EA_DED_EOI, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1u << 19);
        g_assert_true(esm_level(q, c[i].esm, c[i].sec));
        g_assert_true(esm_level(q, c[i].esm, c[i].ded));
        qtest_quit(q);

        /* aggregator errors: count up and down, the DED level */
        q = start();
        qtest_writel(q, b + EA_AGGR_ST_SET, 0x1);       /* PARITY +1 */
        qtest_writel(q, b + EA_AGGR_ST_SET, 0x5);       /* both +1 */
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x6);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 0x6);
        g_assert_false(esm_raw(q, c[i].esm, c[i].ded));
        qtest_writel(q, b + EA_AGGR_EN_SET, 0x1);       /* PARITY */
        g_assert_true(esm_raw(q, c[i].esm, c[i].ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x5);
        g_assert_true(esm_level(q, c[i].esm, c[i].ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x4);
        g_assert_false(esm_level(q, c[i].esm, c[i].ded));
        for (int k = 0; k < 4; k++) {                   /* saturates at 3 */
            qtest_writel(q, b + EA_AGGR_ST_SET, 0x4);
        }
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0xc);
        qtest_quit(q);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-periph-ecc/reset", test_reset);
    qtest_add_func("/j784s4-periph-ecc/esm", test_esm);
    qtest_add_func("/j784s4-periph-ecc/msram-ram", test_msram_ram);
    qtest_add_func("/j784s4-periph-ecc/msram-inject", test_msram);
    qtest_add_func("/j784s4-periph-ecc/psram-inject", test_psram);
    qtest_add_func("/j784s4-periph-ecc/fifo-inject", test_fifo);
    qtest_add_func("/j784s4-periph-ecc/cpsw-esm", test_cpsw);
    qtest_add_data_func("/j784s4-periph-ecc/cpsw2g-regs", GINT_TO_POINTER(0),
                        test_cpsw_ecc_regs);
    qtest_add_data_func("/j784s4-periph-ecc/cpsw9g-regs", GINT_TO_POINTER(1),
                        test_cpsw_ecc_regs);
    qtest_add_func("/j784s4-periph-ecc/cpsw-regs", test_cpsw_regs);
    return g_test_run();
}
