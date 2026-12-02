/*
 * J784S4 MCU_FSS0_FSAS_0 register behaviours (ti-k3-fss): the FSAS
 * genregs' ECC capture stack and masks, and the OTFA registers (sheet 119
 * of TI's register workbook J784S4_Registers_Public_20250808; interrupt
 * appendix MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND_OUT_0 to GIC500SS SPI_IN
 * 875). The reset values of every FSAS and OTFA register are checked by
 * j784s4-fss-mmcsd-reset-test (generated table); the ECC write check and the FSAS
 * interrupt by indep/fss-indep-test. ecc-read-capture: what TRM SPRUJ52E
 * 12.3.1.4.2 says follows an ECC error detected on a read (the detection
 * itself is injected: the ECC layout, 12.3.1.3.2 "see ECC Calculation", is
 * not in SPRUJ52E).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define GEN             0x47010000ULL
#define G_SYSCONFIG     0x04
#define G_ECC_RGSTRT    0x30
#define G_ECC_RGSIZ     0x34
#define G_IRQ_RAW       0x14
#define G_IRQ_STATUS    0x18
#define G_IRQ_EN_SET    0x1c
#define G_IRQ_EN_CLR    0x20
#define G_ERR_ECC_ADR   0x70
#define G_ERR_ECC_TYPE  0x74

#define OTFA            0x47020000ULL
#define O_REVID         0x000
#define O_SCFG          0x004
#define O_ISR           0x008
#define O_IS            0x00c
#define O_IES           0x010
#define O_IEC           0x014
#define O_CCFG          0x018
#define O_CSTATUS       0x01c
#define O_RGCFG(r)      (0x020 + 0x80 * (r))
#define O_RGMACST(r)    (0x024 + 0x80 * (r))
#define O_RGST(r)       (0x028 + 0x80 * (r))
#define O_RGSI(r)       (0x02c + 0x80 * (r))
#define O_KEY(r, i)     (0x030 + 0x80 * (r) + 4 * (i))   /* 28 words */
#define O_IRQADDINFO0   0x220
#define O_RMWRMCNT      0x22c

#define GIC_OTFA        (875 - 32)
#define GIC_FSAS_ECC    (876 - 32)
#define MCU_ESM_RAW0    0x40800400ULL   /* MCU_ESM0 events 31:0 raw */

/* ERR_ECC_TYPE (sheet 119), as bits 37:32 of an injected error */
#define T_SEC           (1ULL << 32)
#define T_DED           (1ULL << 33)
#define T_DA0           (1ULL << 34)
#define T_DA1           (1ULL << 35)
#define T_MAC           (1ULL << 36)
#define T_ADR           (1ULL << 37)

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    return q;
}

static void inject_ecc(QTestState *q, uint64_t v)
{
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': {"
                         " 'path': '/machine/soc/mcu_fss0',"
                         " 'property': 'inject-fsas-ecc-error',"
                         " 'value': %"
                         PRIu64 " } }", v);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/* REVID: R 47500100h; the event counters and IRQADDINFO read-only */
static void test_otfa_readonly(void)
{
    QTestState *q = start();

    qtest_writel(q, OTFA + O_REVID, 0);
    g_assert_cmphex(qtest_readl(q, OTFA + O_REVID), ==, 0x47500100);
    qtest_writel(q, OTFA + O_CSTATUS, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_CSTATUS), ==, 0);
    qtest_writel(q, OTFA + O_IRQADDINFO0, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IRQADDINFO0), ==, 0);
    qtest_writel(q, OTFA + O_RMWRMCNT, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_RMWRMCNT), ==, 0);
    /* past RMWRMCNT: no register */
    qtest_writel(q, OTFA + 0x230, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + 0x230), ==, 0);
    qtest_quit(q);
}

/* SCFG, CCFG and each region's words: field masks, own storage */
static void test_otfa_stored(void)
{
    QTestState *q = start();

    qtest_writel(q, OTFA + O_SCFG, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_SCFG), ==, 0x3);
    qtest_writel(q, OTFA + O_CCFG, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_CCFG), ==, 0x8000037f);
    for (int r = 0; r < 4; r++) {
        qtest_writel(q, OTFA + O_RGCFG(r), 0xffffffff);
        qtest_writel(q, OTFA + O_RGMACST(r), 0xffffffff);
        qtest_writel(q, OTFA + O_RGST(r), 0xfff00000 | r);
        qtest_writel(q, OTFA + O_RGSI(r), 0xffffffff);
        for (int i = 0; i < 28; i++) {
            qtest_writel(q, OTFA + O_KEY(r, i), 0x01000000 * r + i);
        }
    }
    for (int r = 0; r < 4; r++) {
        g_assert_cmphex(qtest_readl(q, OTFA + O_RGCFG(r)), ==, 0x1f);
        g_assert_cmphex(qtest_readl(q, OTFA + O_RGMACST(r)), ==, 0xfffff);
        g_assert_cmphex(qtest_readl(q, OTFA + O_RGST(r)), ==, r);
        g_assert_cmphex(qtest_readl(q, OTFA + O_RGSI(r)), ==, 0xfffff);
        for (int i = 0; i < 28; i++) {
            g_assert_cmphex(qtest_readl(q, OTFA + O_KEY(r, i)), ==,
                            0x01000000 * r + i);
        }
    }
    /* the machine's reset brings TI's values back */
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, OTFA + O_SCFG), ==, 0x2);
    g_assert_cmphex(qtest_readl(q, OTFA + O_CCFG), ==, 0);
    g_assert_cmphex(qtest_readl(q, OTFA + O_KEY(3, 27)), ==, 0);
    qtest_quit(q);
}

/* ISR / IS / IES / IEC as a set / clear quartet, the line GIC SPI 875 */
static void test_otfa_irq(void)
{
    QTestState *q = start();

    qtest_writel(q, OTFA + O_ISR, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR), ==, 0xffff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IS), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));

    qtest_writel(q, OTFA + O_IES, 0x1010);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IES), ==, 0x1010);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IEC), ==, 0x1010);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IS), ==, 0x1010);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    g_assert_false(qtest_get_irq(q, GIC_FSAS_ECC));

    /* a 0 written to ISR sets nothing; a 1 written to IS clears */
    qtest_writel(q, OTFA + O_ISR, 0);
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR), ==, 0xffff);
    qtest_writel(q, OTFA + O_IS, 0x1000);
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR), ==, 0xefff);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IS), ==, 0x0010);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));

    /* IEC clears the enable: the line drops, the raw event stays */
    qtest_writel(q, OTFA + O_IEC, 0x0010);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IES), ==, 0x1000);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IS), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR), ==, 0xefff);

    /* reset drops events, enables and the line */
    qtest_writel(q, OTFA + O_IES, 0xffff);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, OTFA + O_ISR), ==, 0);
    g_assert_cmphex(qtest_readl(q, OTFA + O_IES), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    qtest_quit(q);
}

/*
 * FSAS genregs: SYSCONFIG R/W bits 8, 7, 6, 3, 0 (FSS_AES_EN_IPCFG R),
 * ECC region 19:0, the ECC capture stack: block address bits 31:5, the
 * type bits 5:0, VALID W1TC pops, four deep, empty reads 0.
 */
static void test_fsas_ecc_stack(void)
{
    QTestState *q = start();

    qtest_writel(q, GEN + G_SYSCONFIG, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, GEN + G_SYSCONFIG), ==, 0x1c9);
    qtest_writel(q, GEN + G_ECC_RGSTRT, 0xffffffff);
    qtest_writel(q, GEN + G_ECC_RGSIZ, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, GEN + G_ECC_RGSTRT), ==, 0xfffff);
    g_assert_cmphex(qtest_readl(q, GEN + G_ECC_RGSIZ), ==, 0xfffff);

    /* ERR_ECC_BLOCK_ADR is read-only */
    qtest_writel(q, GEN + G_ERR_ECC_ADR, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0);

    for (int i = 0; i < 5; i++) {
        /* bit 32 SEC (1-bit) or bit 33 DED (2-bit) */
        inject_ecc(q, ((uint64_t)(i & 1 ? 2 : 1) << 32) |
                   (0x1000 * (i + 1) + 0x1f));
    }
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_RAW), ==, 0x3);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==,
                        0x1000 * (i + 1));
        g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==,
                        0x80000000u | (i & 1 ? 2 : 1));
        /* a 0 written pops nothing */
        qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0);
        g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==,
                        0x1000 * (i + 1));
        qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0x80000000u);
    }
    /* the fifth capture found the stack full */
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 12.3.1.4.2: on a detected single-bit ECC error the FSAS records the
 * 32-byte block's address and the error bits and, when enabled, raises an
 * interrupt, from which the CPU's handler learns which error it was; a
 * double error works alike. Sheet 119:
 * ERR_ECC_BLOCK_ADR 31:5, the address of the 32-byte aligned block (4:0
 * reserved), ERR_ECC_TYPE 5 ADR, 4 MAC, 3 DA1, 2 DA0 (single error in that
 * field), 1 DED, 0 SEC, 31 ECC_ERR_VALID; IRQ_STATUS_RAW ECC_ERROR_1BIT
 * correctable, ECC_ERROR_2BIT not correctable; IRQ_STATUS the enabled
 * events; the line MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND to GIC SPI_IN 876 and
 * MCU_ESM0 event 31 (appendix). The set-up is 12.3.1.4.1's: ECC region,
 * ECC_EN, then the error interrupts.
 */
static void test_fsas_ecc_read_capture(void)
{
    QTestState *q = start();

    qtest_writel(q, GEN + G_ECC_RGSTRT, 0);
    qtest_writel(q, GEN + G_ECC_RGSIZ, 0x10);           /* 64 KB */
    qtest_writel(q, GEN + G_SYSCONFIG, 1);              /* ECC_EN */

    /* a single error in the low data word, interrupts not enabled yet */
    inject_ecc(q, T_SEC | T_DA0 | 0x1247);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0x1240);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0x80000005);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_RAW), ==, 0x1);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_STATUS), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_FSAS_ECC));

    /* enabled: the interrupt, at the GIC and at MCU_ESM0 event 31 */
    qtest_writel(q, GEN + G_IRQ_EN_SET, 0x3);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_STATUS), ==, 0x1);
    g_assert_true(qtest_get_irq(q, GIC_FSAS_ECC));
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 31), ==, 1u << 31);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));

    /* serviced: the capture popped, the event cleared, the line low */
    qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0x80000000u);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0);
    qtest_writel(q, GEN + G_IRQ_STATUS, 0x1);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_RAW), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_FSAS_ECC));

    /* a double error, enabled: stored and the interrupt at once */
    inject_ecc(q, T_DED | 0xffe0);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0xffe0);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0x80000002);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_RAW), ==, 0x2);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_STATUS), ==, 0x2);
    g_assert_true(qtest_get_irq(q, GIC_FSAS_ECC));
    qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0x80000000u);

    /* single errors in the high data word, the MAC and the address field */
    inject_ecc(q, T_SEC | T_DA1 | 0x2000);
    inject_ecc(q, T_SEC | T_MAC | 0x2020);
    inject_ecc(q, T_SEC | T_ADR | 0x2040);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_RAW), ==, 0x3);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0x2000);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0x80000009);
    qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0x80000000u);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0x2020);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0x80000011);
    qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0x80000000u);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_ADR), ==, 0x2040);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0x80000021);
    qtest_writel(q, GEN + G_ERR_ECC_TYPE, 0x80000000u);
    g_assert_cmphex(qtest_readl(q, GEN + G_ERR_ECC_TYPE), ==, 0);

    /* the enables cleared: the line drops, the raw events stay */
    qtest_writel(q, GEN + G_IRQ_EN_CLR, 0x3);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(q, GEN + G_IRQ_RAW), ==, 0x3);
    g_assert_false(qtest_get_irq(q, GIC_FSAS_ECC));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fsas/otfa/readonly", test_otfa_readonly);
    qtest_add_func("/j784s4-fsas/otfa/stored", test_otfa_stored);
    qtest_add_func("/j784s4-fsas/otfa/irq", test_otfa_irq);
    qtest_add_func("/j784s4-fsas/genregs/ecc-stack", test_fsas_ecc_stack);
    qtest_add_func("/j784s4-fsas/genregs/ecc-read-capture",
                   test_fsas_ecc_read_capture);
    return g_test_run();
}
