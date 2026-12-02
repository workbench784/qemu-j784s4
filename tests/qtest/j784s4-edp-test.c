/*
 * QTest for TI's parts of the J784S4 DSS_EDP0 around the MHDP8546
 * (ti-j784s4-edp): the reset values and write masks of TI's sheet
 * 102_DSS_EDP0 regions INTG_CFG_VP, SAPB and the APB's ASF/DSC banks
 * (0x30a40 up), and each behaviour the model claims (docs/j784s4/blocks/dss/registers.md).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct TIJ784S4EdpReg {
    uint32_t off;
    uint32_t reset;
    uint32_t wmask;
    const char *name;
} TIJ784S4EdpReg;

/* the model's table, generated from TI's workbook */
#include "../../hw/display/ti-j784s4-edp-regs.c.inc"

#define INTG        0x04f40000ULL
#define SAPB        0x04f48000ULL
#define APB         0x0a000000ULL
#define ESM0        0x00700000ULL
#define EDP_PATH    "/machine/soc/edp"

/* the outputs as intercepted, in sysbus IRQ order */
enum { SIRQ, ENC0, ENC1, ASF0, ASF1, ASF2, ASF3 };

static QTestState *start(bool intercept)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    if (intercept) {
        qtest_irq_intercept_out_named(q, EDP_PATH, "sysbus-irq");
    }
    return q;
}

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

/* registers whose reads or writes do more than store (tested apart) */
static bool special(uint64_t a)
{
    static const uint64_t list[] = {
        INTG + 0x04, INTG + 0x18, INTG + 0x1c,
        SAPB + 0x08, SAPB + 0x0c, SAPB + 0x10, SAPB + 0x14, SAPB + 0x18,
        SAPB + 0x38, SAPB + 0x70,
        APB + 0x30b00, APB + 0x30b04, APB + 0x30b0c, APB + 0x30b28,
        APB + 0x30b38, APB + 0x30b44, APB + 0x30dd0, APB + 0x30dd8,
        APB + 0x30ed0, APB + 0x30ed8, APB + 0x30f08, APB + 0x30f0c,
        APB + 0x30f30, APB + 0x30f34, APB + 0x30f00,
    };

    for (int i = 0; i < ARRAY_SIZE(list); i++) {
        if (list[i] == a) {
            return true;
        }
    }
    return false;
}

static void check_table(QTestState *q, uint64_t base,
                        const TIJ784S4EdpReg *t, int n, bool masks)
{
    for (int i = 0; i < n; i++) {
        uint64_t a = base + t[i].off;
        uint32_t v = qtest_readl(q, a);

        if (v != t[i].reset) {
            g_test_message("%s: 0x%08x, sheet 0x%08x", t[i].name, v,
                           t[i].reset);
        }
        g_assert_cmphex(v, ==, t[i].reset);
        if (masks && !special(a)) {
            qtest_writel(q, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, a), ==, t[i].reset | t[i].wmask);
            qtest_writel(q, a, 0);
            g_assert_cmphex(qtest_readl(q, a), ==, t[i].reset & ~t[i].wmask);
        }
    }
}

static void test_reset_values(void)
{
    QTestState *q = start(false);

    g_assert_cmpint(ARRAY_SIZE(edp_intg_regs), ==, 8);
    g_assert_cmpint(ARRAY_SIZE(edp_sapb_regs), ==, 25);
    g_assert_cmpint(ARRAY_SIZE(edp_ext_regs), ==, 97);
    check_table(q, INTG, edp_intg_regs, ARRAY_SIZE(edp_intg_regs), false);
    check_table(q, SAPB, edp_sapb_regs, ARRAY_SIZE(edp_sapb_regs), false);
    check_table(q, APB, edp_ext_regs, ARRAY_SIZE(edp_ext_regs), false);
    qtest_quit(q);
}

static void test_masks(void)
{
    QTestState *q = start(false);

    check_table(q, INTG, edp_intg_regs, ARRAY_SIZE(edp_intg_regs), true);
    check_table(q, SAPB, edp_sapb_regs, ARRAY_SIZE(edp_sapb_regs), true);
    check_table(q, APB, edp_ext_regs, ARRAY_SIZE(edp_ext_regs), true);
    /* the sheet's 0x640C4100 revision is read-only */
    qtest_writel(q, INTG, 0);
    g_assert_cmphex(qtest_readl(q, INTG), ==, 0x640c4100);
    qtest_quit(q);
}

/* TRM 12.6.5.2.2: VIF_CONN_STATUS from DPISECURE, VIF_n_SEL, SECURE_MODE */
static void test_vif_security(void)
{
    QTestState *q = start(false);

    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0);
    /* dpi_2 secure: vif_2 (dpi_2 selected by default) is blocked */
    qtest_set_irq_in(q, EDP_PATH, "dpi-secure", 2, 1);
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0x4);
    /* vif_0 picks dpi_2 (VIF_0_SEL): blocked too */
    qtest_writel(q, INTG + 0x10, 1 << 4);
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0x5);
    /* vif_0 made secure: allowed */
    qtest_writel(q, INTG + 0x14, 0x1);
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0x4);
    /* vif_2 picks dpi_4 (not secure): allowed */
    qtest_writel(q, INTG + 0x10, (1 << 4) | (1 << 6));
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0);
    qtest_set_irq_in(q, EDP_PATH, "dpi-secure", 5, 1);
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0);
    qtest_writel(q, INTG + 0x10, 1 << 7);           /* vif_3 <- dpi_5 */
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0xc);
    /* the read-only status keeps its value on a write */
    qtest_writel(q, INTG + 0x18, 0);
    g_assert_cmphex(qtest_readl(q, INTG + 0x18), ==, 0xc);
    /* PHY_CLK_STATUS VALID follows the PHY's data clock */
    g_assert_cmphex(qtest_readl(q, INTG + 0x1c), ==, 0);
    qtest_set_irq_in(q, EDP_PATH, "phy-clk-valid", 0, 1);
    g_assert_cmphex(qtest_readl(q, INTG + 0x1c), ==, 1);
    qtest_quit(q);
}

/* DPTX_IPCFG APB_SECURE_REG_BLOCK_EN closes IRAM/DRAM to the APB */
static void test_secure_block(void)
{
    QTestState *q = start(false);

    g_assert_cmphex(qtest_readl(q, INTG + 0x04), ==, 0x2);
    qtest_writel(q, APB + 0x10000, 0x11223344);
    qtest_writel(q, APB + 0x20000, 0x55667788);
    qtest_writel(q, INTG + 0x04, 0x3);
    g_assert_cmphex(qtest_readl(q, APB + 0x10000), ==, 0);
    qtest_writel(q, APB + 0x20000, 0);
    g_assert_cmphex(qtest_readl(q, APB + 0x0a0), ==, 0x8546);  /* CDNS_DID */
    qtest_writel(q, INTG + 0x04, 0x2);
    g_assert_cmphex(qtest_readl(q, APB + 0x10000), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(q, APB + 0x20000), ==, 0x55667788);
    /* a device reset opens it again */
    qtest_writel(q, INTG + 0x04, 0x3);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, INTG + 0x04), ==, 0x2);
    qtest_writel(q, APB + 0x10000, 0x1234);
    g_assert_cmphex(qtest_readl(q, APB + 0x10000), ==, 0x1234);
    qtest_quit(q);
}

/* SAPB: the secure mailbox fills, its interrupt chain to EDP_INTR[1] */
static void test_sapb_mailbox(void)
{
    QTestState *q = start(true);

    g_assert_cmphex(qtest_readl(q, SAPB + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x0c), ==, 1);
    for (int i = 0; i < 31; i++) {
        qtest_writel(q, SAPB + 0x10, i);
    }
    g_assert_cmphex(qtest_readl(q, SAPB + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x70), ==, 0);
    qtest_writel(q, SAPB + 0x10, 31);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x08), ==, 1);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x0c), ==, 1);    /* no reply */
    g_assert_cmphex(qtest_readl(q, SAPB + 0x70), ==, 1);
    /* APB_INT_MASK_S resets to 3: masked */
    g_assert_false(qtest_get_irq(q, SIRQ));
    qtest_writel(q, SAPB + 0x6c, 0x2);
    g_assert_true(qtest_get_irq(q, SIRQ));
    /* MAILBOX_INT_MASK_S full bit masks the status */
    qtest_writel(q, SAPB + 0x34, 0x2);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x70), ==, 0);
    g_assert_false(qtest_get_irq(q, SIRQ));
    qtest_writel(q, SAPB + 0x34, 0);
    g_assert_true(qtest_get_irq(q, SIRQ));
    /* MAILBOX_INT_STATUS_S clears on read */
    g_assert_cmphex(qtest_readl(q, SAPB + 0x38), ==, 0x2);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x38), ==, 0);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x70), ==, 0);
    g_assert_false(qtest_get_irq(q, SIRQ));
    /* still full; a 33rd byte is dropped; RD_DATA_S has nothing */
    qtest_writel(q, SAPB + 0x10, 0xaa);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x08), ==, 1);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x14), ==, 0);
    /* read-only registers keep their value */
    qtest_writel(q, SAPB + 0x18, 0xff);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x18), ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x08), ==, 0);
    qtest_quit(q);
}

/* KEEP_ALIVE_S reads the firmware's counter */
static void test_sapb_keep_alive(void)
{
    QTestState *q = start(false);

    qtest_writel(q, APB + 0x10000, 0x1);     /* IRAM: firmware loaded */
    qtest_writel(q, APB + 0x000, 0);         /* APB_CTRL: run */
    qtest_clock_step(q, 20 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, APB + 0x018), !=, 0);
    g_assert_cmphex(qtest_readl(q, SAPB + 0x18), ==,
                    qtest_readl(q, APB + 0x018) & 0xff);
    qtest_quit(q);
}

/* MHDPTX ASF: test, raw/masked status, W1C, fatal select, ESM0 230/231 */
static void test_asf(void)
{
    QTestState *q = start(false);

    qtest_writel(q, APB + 0x30b0c, 0x04);            /* DAP_ERR test */
    g_assert_cmphex(qtest_readl(q, APB + 0x30b04), ==, 0x04);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b00), ==, 0);   /* masked */
    g_assert_false(esm_raw(q, 230));
    qtest_writel(q, APB + 0x30b08, 0x7b);            /* unmask DAP */
    g_assert_cmphex(qtest_readl(q, APB + 0x30b00), ==, 0x04);
    g_assert_true(esm_raw(q, 230));                  /* fatal (sel 7Fh) */
    g_assert_false(esm_raw(q, 231));
    qtest_writel(q, APB + 0x30b10, 0x7b);            /* DAP non-fatal */
    g_assert_true(esm_raw(q, 231));
    /* a 1 written to the masked status clears both */
    qtest_writel(q, APB + 0x30b00, 0x04);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b04), ==, 0);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b00), ==, 0);
    /* and to the raw one */
    qtest_writel(q, APB + 0x30b0c, 0x41);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b04), ==, 0x41);
    qtest_writel(q, APB + 0x30b04, 0x01);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b04), ==, 0x40);
    /* SRAM_FAULT_STATUS clears on any write; fault statuses W1C */
    qtest_writel(q, APB + 0x30b28, 0x12345678);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b28), ==, 0);
    qtest_writel(q, APB + 0x30b38, 7);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b38), ==, 0);
    qtest_writel(q, APB + 0x30b44, 0xf);
    g_assert_cmphex(qtest_readl(q, APB + 0x30b44), ==, 0);
    qtest_quit(q);
}

/* DSC: ENCn_INT_TEST edges, _CLR, _MASK to EDP_INTR[2,3]; ENC ASF */
static void test_dsc(void)
{
    QTestState *q = start(true);

    for (int n = 0; n < 2; n++) {
        uint64_t e = APB + 0x100 * n;

        qtest_writel(q, e + 0x30dd8, 0x40);          /* FRAME_DONE test */
        g_assert_cmphex(qtest_readl(q, e + 0x30dcc), ==, 0x40);
        g_assert_false(qtest_get_irq(q, ENC0 + n));  /* mask 0: off */
        qtest_writel(q, e + 0x30dd4, 0x40);
        g_assert_true(qtest_get_irq(q, ENC0 + n));
        g_assert_false(qtest_get_irq(q, ENC1 - n));
        qtest_writel(q, e + 0x30dd0, 0x40);          /* clear */
        g_assert_cmphex(qtest_readl(q, e + 0x30dcc), ==, 0);
        g_assert_cmphex(qtest_readl(q, e + 0x30dd0), ==, 0);  /* self-clr */
        g_assert_false(qtest_get_irq(q, ENC0 + n));
        /* the test bit held at 1: no new edge */
        qtest_writel(q, e + 0x30dd8, 0x40);
        g_assert_cmphex(qtest_readl(q, e + 0x30dcc), ==, 0);
        qtest_writel(q, e + 0x30dd8, 0);
        qtest_writel(q, e + 0x30dd8, 0x41);
        g_assert_cmphex(qtest_readl(q, e + 0x30dcc), ==, 0x41);
        /* status is read-only */
        qtest_writel(q, e + 0x30dcc, 0);
        g_assert_cmphex(qtest_readl(q, e + 0x30dcc), ==, 0x41);
        /* FRAME_DONE (0x40) enabled: on; mask cleared: off, status kept */
        g_assert_true(qtest_get_irq(q, ENC0 + n));
        qtest_writel(q, e + 0x30dd4, 0);
        g_assert_false(qtest_get_irq(q, ENC0 + n));
        g_assert_cmphex(qtest_readl(q, e + 0x30dcc), ==, 0x41);
    }
    /* ENC ASF: corrected (bit 0) to ASF[3], uncorrected (bit 2) to ASF[2] */
    qtest_writel(q, APB + 0x30f0c, 0x01);
    g_assert_cmphex(qtest_readl(q, APB + 0x30f00), ==, 0x01);
    g_assert_false(qtest_get_irq(q, ASF3));
    qtest_writel(q, APB + 0x30f04, 0x1ff);
    g_assert_true(qtest_get_irq(q, ASF3));
    g_assert_false(qtest_get_irq(q, ASF2));
    qtest_writel(q, APB + 0x30f0c, 0x05);
    g_assert_true(qtest_get_irq(q, ASF2));
    qtest_writel(q, APB + 0x30f08, 0x05);
    g_assert_cmphex(qtest_readl(q, APB + 0x30f00), ==, 0);
    g_assert_false(qtest_get_irq(q, ASF2));
    g_assert_false(qtest_get_irq(q, ASF3));
    qtest_writel(q, APB + 0x30f08, 0);
    /* a corrupted expected CSR CRC raises ASF_CSR_ERR */
    qtest_writel(q, APB + 0x30f34, 0x1);
    g_assert_cmphex(qtest_readl(q, APB + 0x30f34), ==, 0x1);
    g_assert_cmphex(qtest_readl(q, APB + 0x30f00), ==, 0x100);
    g_assert_true(qtest_get_irq(q, ASF2));
    /* the encoder status registers keep their resets */
    g_assert_cmphex(qtest_readl(q, APB + 0x30dc0), ==, 0x18);
    g_assert_cmphex(qtest_readl(q, APB + 0x30ec0), ==, 0x18);
    qtest_quit(q);
}

/* ESM0 232/233 and GIC: the DSC ASF lines reach the ESM */
static void test_dsc_esm(void)
{
    QTestState *q = start(false);

    qtest_writel(q, APB + 0x30f04, 0x1ff);
    qtest_writel(q, APB + 0x30f0c, 0x10);            /* ENC1 SRAM corr */
    g_assert_true(esm_raw(q, 233));
    g_assert_false(esm_raw(q, 232));
    qtest_writel(q, APB + 0x30f0c, 0x30);            /* + ENC1 uncorr */
    g_assert_true(esm_raw(q, 232));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-edp/reset-values", test_reset_values);
    qtest_add_func("/j784s4-edp/masks", test_masks);
    qtest_add_func("/j784s4-edp/vif-security", test_vif_security);
    qtest_add_func("/j784s4-edp/secure-block", test_secure_block);
    qtest_add_func("/j784s4-edp/sapb-mailbox", test_sapb_mailbox);
    qtest_add_func("/j784s4-edp/sapb-keep-alive", test_sapb_keep_alive);
    qtest_add_func("/j784s4-edp/asf", test_asf);
    qtest_add_func("/j784s4-edp/dsc", test_dsc);
    qtest_add_func("/j784s4-edp/dsc-esm", test_dsc_esm);
    return g_test_run();
}
