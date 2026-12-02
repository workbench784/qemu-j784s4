/*
 * QTest: J784S4 ECC behaviour cases (the
 * workbook sheet 163_NAVSS0 part 1: the NAVSS0 MSRAM and the channelized
 * firewall 4128 of the main ring accelerator's source FIFOs), their ECC
 * in the NAVSS0 UDMASS ECC aggregator (0x31001000; appendix
 * J784S4_Appendix_Public_20250628 sheet 009,
 * NAVSS0_NAVSS512J7AM_UDMASS_UDMASS_ECCAGGR0), whose levels are ESM0
 * events 162 (corrected) and 163 (uncorrected; appendix sheet 002).
 *
 * RAM ID 78 NAVSS512J7AM_UDMASS_MSRAM0_ECC0, the ECC wrapper of the
 *      64 KB NAVSS0 MSRAM at 0x30000000 (row 128 bits): an armed
 *      FORCE_SEC / FORCE_DED is seen on the next read of the RAM (TRM
 *      12.10.6.2.7.4.3), SEC corrected, DED with ECC_ERR_CTRL2's two bits
 *      flipped; RAM ID 79 NAVSS512J7AM_UDMASS_MSRAM0_EDC_CTRL_0, an EDC
 *      interconnect endpoint with only redundant and parity checkers
 *      (sheet 009: group 0 redundant 1 bit, groups 1-65 parity), which
 *      detect and do not correct (TRM 12.10.6.2.7.1).
 * RAM ID 128 RINGACC0_SRC_FW_CH_VBUSM_TABLE, 4128's channel table
 *      (an ECC wrapper on a RAM the model has no accesses of: the error
 *      at once), and RAM ID 146 EDC_CTRL_0 (group 1 EDC, 32 bits).
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* the NAVSS0 UDMASS ECC aggregator (TRM 12.10.6.3) */
#define AGGR            0x31001000ULL
#define EA_VECTOR       0x008
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EP_CTRL         0x14            /* ECC_CTRL / ECC_CBASS_CTRL */
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define CTRL_BASE       0x187           /* ECC_CTRL reset, ECC mode */
#define CTRL_FORCE_SEC  (1u << 3)
#define CTRL_FORCE_DED  (1u << 4)
#define CTRL_N_ROW      (1u << 5)
#define CTRL_ONCE       (1u << 6)
#define CBASS_CHECK     0x2
#define CBASS_FORCE_SE  0x8
#define CBASS_FORCE_DE  0x10

#define ESM0            0x00700000ULL
#define ESM_CORR        162
#define ESM_UNCORR      163

#define MSRAM           0x30000000ULL   /* NAVSS0_MSRAM0_SLV_RAM, 64 KB */
#define RAM_MSRAM       78      /* NAVSS512J7AM_UDMASS_MSRAM0_ECC0 */
#define RAM_MSRAM_EDC   79      /* NAVSS512J7AM_UDMASS_MSRAM0_EDC_CTRL_0 */
#define RAM_FW_TABLE    128     /* RINGACC0_SRC_FW_CH_VBUSM_TABLE */
#define RAM_EDC_CTRL    146     /* EDC_CTRL_0: group 1 is EDC, 32 bits */

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

static void ep_write(QTestState *q, uint32_t ram, uint32_t off, uint32_t v)
{
    qtest_writel(q, AGGR + EA_VECTOR, ram);
    qtest_writel(q, AGGR + off, v);
}

/* a serial read of an endpoint register (ECC_VECTOR RD_SVBUS, done bit 24) */
static uint32_t ep_read(QTestState *q, uint32_t ram, uint32_t off)
{
    qtest_writel(q, AGGR + EA_VECTOR, ram | (off << 16) | 0x8000);
    g_assert_cmphex(qtest_readl(q, AGGR + EA_VECTOR) & 0x01000000, ==,
                    0x01000000);
    return qtest_readl(q, AGGR + off);
}

static uint32_t status_bit(QTestState *q, uint64_t st0, uint32_t ram)
{
    return qtest_readl(q, AGGR + st0 + 4 * (ram / 32)) & (1u << (ram % 32));
}

static void enable_ram(QTestState *q, uint32_t ram)
{
    qtest_writel(q, AGGR + EA_SEC_EN_SET0 + 4 * (ram / 32), 1u << (ram % 32));
    qtest_writel(q, AGGR + EA_DED_EN_SET0 + 4 * (ram / 32), 1u << (ram % 32));
}

/*
 * RAM ID 78, the NAVSS0 MSRAM's wrapper: nothing until the RAM is
 * read, then the status bit and ESM0 162 / 163; SEC data corrected, DED
 * data with bits 5 and 9 flipped; ERROR_ONCE clears the force bit; the
 * stored data is unchanged.
 */
static void test_ecc_msram(void)
{
    QTestState *q = start();
    const uint32_t bit = 1u << (RAM_MSRAM % 32);
    const uint64_t a = MSRAM + 0xfff0;          /* the last 128-bit row */

    qtest_writel(q, a, 0x12345678);
    enable_ram(q, RAM_MSRAM);
    ep_write(q, RAM_MSRAM, EP_ERR_CTRL2, 5);
    ep_write(q, RAM_MSRAM, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_N_ROW |
                                    CTRL_ONCE);
    g_assert_cmphex(status_bit(q, EA_SEC_STATUS0, RAM_MSRAM), ==, 0);
    g_assert_false(esm_raw(q, ESM_CORR));
    g_assert_cmphex(qtest_readl(q, a), ==, 0x12345678);
    g_assert_cmphex(status_bit(q, EA_SEC_STATUS0, RAM_MSRAM), ==, bit);
    g_assert_cmphex(status_bit(q, EA_DED_STATUS0, RAM_MSRAM), ==, 0);
    g_assert_true(esm_raw(q, ESM_CORR));
    g_assert_false(esm_raw(q, ESM_UNCORR));
    g_assert_cmphex(ep_read(q, RAM_MSRAM, EP_CTRL) & CTRL_FORCE_SEC, ==, 0);

    ep_write(q, RAM_MSRAM, EP_ERR_CTRL2, 5 | (9u << 16));
    ep_write(q, RAM_MSRAM, EP_CTRL, CTRL_BASE | CTRL_FORCE_DED | CTRL_N_ROW |
                                    CTRL_ONCE);
    g_assert_false(esm_raw(q, ESM_UNCORR));
    g_assert_cmphex(qtest_readl(q, a), ==,
                    0x12345678 ^ (1u << 5) ^ (1u << 9));
    g_assert_cmphex(status_bit(q, EA_DED_STATUS0, RAM_MSRAM), ==, bit);
    g_assert_true(esm_raw(q, ESM_UNCORR));
    g_assert_cmphex(qtest_readl(q, a), ==, 0x12345678);
    qtest_quit(q);
}

/*
 * RAM ID 79, the MSRAM's EDC_CTRL_0: FORCE_SE on the redundant group 0
 * and on parity group 1 is an uncorrected error (no EDC group to correct).
 */
static void test_ecc_msram_edc(void)
{
    QTestState *q = start();
    const uint32_t bit = 1u << (RAM_MSRAM_EDC % 32);

    enable_ram(q, RAM_MSRAM_EDC);
    ep_write(q, RAM_MSRAM_EDC, EP_CTRL, CBASS_CHECK);
    ep_write(q, RAM_MSRAM_EDC, EP_ERR_CTRL1, 0);         /* group 0, bit 0 */
    ep_write(q, RAM_MSRAM_EDC, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    g_assert_cmphex(status_bit(q, EA_DED_STATUS0, RAM_MSRAM_EDC), ==, bit);
    g_assert_cmphex(status_bit(q, EA_SEC_STATUS0, RAM_MSRAM_EDC), ==, 0);
    g_assert_true(esm_raw(q, ESM_UNCORR));
    g_assert_false(esm_raw(q, ESM_CORR));
    /* ERR_GRP 0, one injected uncorrected error pending (bits 7:6) */
    g_assert_cmphex(ep_read(q, RAM_MSRAM_EDC, EP_ERR_STAT1) & 0xffff00c0, ==,
                    0x40);
    qtest_quit(q);
}

/* RAM ID 128, the channel table's ECC wrapper: FORCE_SEC, FORCE_DED */
static void test_ecc_fw_table(void)
{
    QTestState *q = start();
    const uint32_t bit = 1u << (RAM_FW_TABLE % 32);

    enable_ram(q, RAM_FW_TABLE);
    g_assert_cmphex(status_bit(q, EA_SEC_STATUS0, RAM_FW_TABLE), ==, 0);
    g_assert_false(esm_raw(q, ESM_CORR));
    ep_write(q, RAM_FW_TABLE, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC);
    g_assert_cmphex(status_bit(q, EA_SEC_STATUS0, RAM_FW_TABLE), ==, bit);
    g_assert_true(esm_raw(q, ESM_CORR));
    g_assert_false(esm_raw(q, ESM_UNCORR));
    ep_write(q, RAM_FW_TABLE, EP_CTRL, CTRL_BASE | CTRL_FORCE_DED);
    g_assert_cmphex(status_bit(q, EA_DED_STATUS0, RAM_FW_TABLE), ==, bit);
    g_assert_true(esm_raw(q, ESM_UNCORR));
    qtest_quit(q);
}

/* RAM ID 146, EDC_CTRL_0: FORCE_SE, FORCE_DE on its EDC group 1 */
static void test_ecc_edc_ctrl(void)
{
    QTestState *q = start();
    const uint32_t bit = 1u << (RAM_EDC_CTRL % 32);

    enable_ram(q, RAM_EDC_CTRL);
    ep_write(q, RAM_EDC_CTRL, EP_CTRL, CBASS_CHECK);
    ep_write(q, RAM_EDC_CTRL, EP_ERR_CTRL1, (7u << 16) | 1);
    ep_write(q, RAM_EDC_CTRL, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    g_assert_cmphex(status_bit(q, EA_SEC_STATUS0, RAM_EDC_CTRL), ==, bit);
    g_assert_cmphex(status_bit(q, EA_DED_STATUS0, RAM_EDC_CTRL), ==, 0);
    g_assert_true(esm_raw(q, ESM_CORR));
    g_assert_false(esm_raw(q, ESM_UNCORR));
    ep_write(q, RAM_EDC_CTRL, EP_CTRL, CBASS_CHECK | CBASS_FORCE_DE);
    g_assert_cmphex(status_bit(q, EA_DED_STATUS0, RAM_EDC_CTRL), ==, bit);
    g_assert_true(esm_raw(q, ESM_UNCORR));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-navss0-msram-ecc/ecc-msram", test_ecc_msram);
    qtest_add_func("/j784s4-navss0-msram-ecc/ecc-msram-edc",
                   test_ecc_msram_edc);
    qtest_add_func("/j784s4-navss0-msram-ecc/ecc-fw-table",
                   test_ecc_fw_table);
    qtest_add_func("/j784s4-navss0-msram-ecc/ecc-edc-ctrl",
                   test_ecc_edc_ctrl);
    return g_test_run();
}
