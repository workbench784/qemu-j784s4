/*
 * QTest: J784S4 module integration (TRM SPRUJ52E 5.5), rows of
 * TRM 5.5: s5b-13, MCU_I3C0/1
 * resets (TRM 5.5.20.2 points to 5.3.2): WKUP_PSC0 LPSC 13 / 14
 * (LPSC_MCU_I3C_0 / _1, TRM 5.2.2 Table 5-13, PD 0 GP_CORE_CTL_wkup) in
 * SwRstDisable resets the controller's interrupt block; Disable does not.
 * The GPU's module reset (s5b-7) is /j784s4-gpu/module-reset.
 * Also s5b-3 and s5b-7: the MMIO gate (machine psc-gate=on,
 * hw/arm/ti-j784s4-psc-gate.c) of GPMC0 (register file and data window)
 * and ELM0 on MAIN PSC0 LPSC 8 (LPSC_main_gpmc, PD 0) and of the GPU
 * wrapper on LPSC 86 (LPSC_gpucom, PD 20), TRM 5.2.2 Table 5-11; and
 * s5b-3's interrupt copies: GPMC0_GPMC_SINTERRUPT_OUT_0 to
 * MAIN2MCU_LVL_INTRTR0 input 8 and R5FSSx_COREy INTR_IN 278 (appendix
 * J784S4_Appendix_Public_20250628 002-interrupts-outputs, GPMC0).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Register offsets from workbook J784S4_Registers_Public_20250808 sheet
 * 132 (MCU_I3C0 core 0x40B88000, MCU_I3C1 0x40B98000; MST_IER 0x20 write 1
 * enables, MST_IDR 0x24 write 1 disables, MST_IMR 0x28 reads the enables;
 * SLV_IER/IDR/IMR at 0x40/0x44/0x48).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP_PSC        0x42000000ULL
#define PSC_PTCMD       (WKUP_PSC + 0x120)
#define PSC_MDSTAT(m)   (WKUP_PSC + 0x800 + 4 * (m))
#define PSC_MDCTL(m)    (WKUP_PSC + 0xa00 + 4 * (m))

#define ST_SWRSTDISABLE 0
#define ST_DISABLE      2
#define ST_ENABLE       3

#define MST_IER         0x20
#define MST_IDR         0x24
#define MST_IMR         0x28
#define SLV_IER         0x40
#define SLV_IDR         0x44
#define SLV_IMR         0x48

static const struct {
    uint64_t core;
    int lpsc;
} i3c[] = {
    { 0x40b88000ULL, 13 },
    { 0x40b98000ULL, 14 },
};

static void lpsc_set(QTestState *qts, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(qts, PSC_MDCTL(lpsc));

    qtest_writel(qts, PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(qts, PSC_PTCMD, 1);                    /* GO0 */
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

static void i3c_arm(QTestState *qts, int n, uint32_t mst, uint32_t slv)
{
    qtest_writel(qts, i3c[n].core + MST_IER, mst);
    qtest_writel(qts, i3c[n].core + SLV_IER, slv);
    g_assert_cmphex(qtest_readl(qts, i3c[n].core + MST_IMR), ==, mst);
    g_assert_cmphex(qtest_readl(qts, i3c[n].core + SLV_IMR), ==, slv);
}

/*
 * /j784s4-trm-5.5-integration-b/i3c-module-reset: each LPSC resets its own I3C's
 * enables; the other instance keeps its own.
 */
static void test_i3c_module_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int n = 0; n < 2; n++) {
        int other = !n;

        lpsc_set(qts, i3c[0].lpsc, ST_ENABLE);
        lpsc_set(qts, i3c[1].lpsc, ST_ENABLE);
        i3c_arm(qts, n, 0x00000021, 0x00000003);
        i3c_arm(qts, other, 0x00004000, 0x00200000);
        lpsc_set(qts, i3c[n].lpsc, ST_DISABLE);         /* no reset */
        g_assert_cmphex(qtest_readl(qts, i3c[n].core + MST_IMR), ==, 0x21);
        lpsc_set(qts, i3c[n].lpsc, ST_SWRSTDISABLE);    /* module reset */
        g_assert_cmphex(qtest_readl(qts, i3c[n].core + MST_IMR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, i3c[n].core + SLV_IMR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, i3c[other].core + MST_IMR), ==,
                        0x4000);
        g_assert_cmphex(qtest_readl(qts, i3c[other].core + SLV_IMR), ==,
                        0x200000);
        lpsc_set(qts, i3c[n].lpsc, ST_ENABLE);
        i3c_arm(qts, n, 0x00000001, 0);                 /* works again */
        /* clear both for the next round */
        qtest_writel(qts, i3c[n].core + MST_IDR, 0xffffffff);
        qtest_writel(qts, i3c[other].core + MST_IDR, 0xffffffff);
        qtest_writel(qts, i3c[other].core + SLV_IDR, 0xffffffff);
    }
    qtest_quit(qts);
}

/* MAIN PSC0 (TRM Table 2-1 PSC0 0x00400000; sheet PSC0 PDCTL/MDCTL) */
#define PSC0            0x00400000ULL
#define PSC0_PTCMD      (PSC0 + 0x120)
#define PSC0_PDCTL(d)   (PSC0 + 0x300 + 4 * (d))
#define PSC0_MDSTAT(m)  (PSC0 + 0x800 + 4 * (m))
#define PSC0_MDCTL(m)   (PSC0 + 0xa00 + 4 * (m))

static void psc0_set(QTestState *qts, int pd, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(qts, PSC0_MDCTL(lpsc));

    qtest_writel(qts, PSC0_PDCTL(pd), 1);               /* PD on */
    qtest_writel(qts, PSC0_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(qts, PSC0_PTCMD, 1u << pd);            /* GOn, pd < 32 */
    g_assert_cmphex(qtest_readl(qts, PSC0_MDSTAT(lpsc)) & 0x1f, ==, next);
}

#define GPMC0           0x05390000ULL   /* sheet 127_GPMC0 */
#define GPMC0_DATA      0x20000000ULL
#define GPMC_IRQSTATUS  (GPMC0 + 0x018)
#define GPMC_IRQENABLE  (GPMC0 + 0x01c)
#define GPMC_ERR_TYPE   (GPMC0 + 0x048)
#define ELM0            0x05380000ULL
#define GPU0            0x4e20000000ULL
#define LPSC_GPMC       8
#define PD_GPU          20
#define LPSC_GPU        86

/*
 * /j784s4-trm-5.5-integration-b/lpsc-gate: with psc-gate=on each window reads its
 * reset while its LPSC is Enable and 0 in SwRstDisable or Disable:
 * GPMC_REVISION 60h (sheet 127), ELM_REVISION 20h (sheet 126), the GPU's
 * PRODUCT_ID low word 08470000h (sheet 133, j784s4-gpu-regs.h).
 */
static const struct {
    const char *name;
    uint64_t addr;
    uint32_t reset;
    int pd, lpsc;
} gate[] = {
    { "GPMC0", GPMC0, 0x60, 0, LPSC_GPMC },
    { "ELM0", ELM0, 0x20, 0, LPSC_GPMC },
    { "GPU0", GPU0 + 0x18, 0x08470000, PD_GPU, LPSC_GPU },
};

static void test_lpsc_gate(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on,"
                               "offscope-alarm=off");

    for (int i = 0; i < ARRAY_SIZE(gate); i++) {
        g_test_message("%s", gate[i].name);
        psc0_set(q, gate[i].pd, gate[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, gate[i].reset);
        psc0_set(q, gate[i].pd, gate[i].lpsc, ST_SWRSTDISABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, 0);
        psc0_set(q, gate[i].pd, gate[i].lpsc, ST_DISABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, 0);
        psc0_set(q, gate[i].pd, gate[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, gate[i].reset);
    }

    /*
     * The data window is gated too: with LPSC 8 in Disable a read of
     * 0x20000000 (CS0 resets valid at base 0, so no chip-select has it)
     * does not reach the GPMC, which logs nothing; Enable, the same read
     * logs ERRORNOTSUPPADD (GPMC_ERR_TYPE 211h, TRM 12.3.4.3.7.4).
     */
    psc0_set(q, 0, LPSC_GPMC, ST_DISABLE);
    g_assert_cmphex(qtest_readl(q, GPMC0_DATA), ==, 0);
    psc0_set(q, 0, LPSC_GPMC, ST_ENABLE);
    g_assert_cmphex(qtest_readl(q, GPMC_ERR_TYPE), ==, 0);
    qtest_readl(q, GPMC0_DATA);
    g_assert_cmphex(qtest_readl(q, GPMC_ERR_TYPE), ==, 0x211);
    qtest_quit(q);
}

/*
 * /j784s4-trm-5.5-integration-b/gpmc-irq-routes: the GPMC0 level line (WAIT0 edge
 * detection, GPMC_IRQENABLE bit 8, TRM Table 12-230) reaches
 * MAIN2MCU_LVL_INTRTR0 input 8 (router output 0 selects it) and R5FSS0
 * core 0's VIM input 278, and drops with GPMC_IRQSTATUS bit 8 written 1.
 */
#define LVL_PATH        "/machine/soc/main2mcu-lvl-intr"
#define LVL_ROUTER      0x00A10000ULL
#define LVL_MUXCNTL(j)  (LVL_ROUTER + 0x4 + 4 * (j))
#define LVL_INT_ENABLE  (1u << 16)
#define VIM_PATH        "/machine/soc/main-r5f0-0-vim"
#define GPMC_LVL_IN     8
#define GPMC_VIM_IN     278

static void gpmc_line(QTestState *q, bool on)
{
    if (on) {
        qtest_writel(q, GPMC_IRQENABLE, 0x100);
        qtest_set_irq_in(q, "/machine/soc/gpmc0", "wait", 0, 1);
    } else {
        qtest_writel(q, GPMC_IRQSTATUS, 0x100);
        qtest_writel(q, GPMC_IRQENABLE, 0);
        qtest_set_irq_in(q, "/machine/soc/gpmc0", "wait", 0, 0);
    }
}

static void test_gpmc_irq_routes(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_out(q, LVL_PATH);
    qtest_writel(q, LVL_MUXCNTL(0), LVL_INT_ENABLE | GPMC_LVL_IN);
    g_assert_false(qtest_get_irq(q, 0));
    gpmc_line(q, true);
    g_assert_true(qtest_get_irq(q, 0));
    gpmc_line(q, false);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,offscope-alarm=off,r5f=all");
    qtest_irq_intercept_in(q, VIM_PATH);
    g_assert_false(qtest_get_irq(q, GPMC_VIM_IN));
    gpmc_line(q, true);
    g_assert_true(qtest_get_irq(q, GPMC_VIM_IN));
    gpmc_line(q, false);
    g_assert_false(qtest_get_irq(q, GPMC_VIM_IN));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-5.5-integration-b/i3c-module-reset",
                   test_i3c_module_reset);
    qtest_add_func("/j784s4-trm-5.5-integration-b/lpsc-gate",
                   test_lpsc_gate);
    qtest_add_func("/j784s4-trm-5.5-integration-b/gpmc-irq-routes",
                   test_gpmc_irq_routes);
    return g_test_run();
}
