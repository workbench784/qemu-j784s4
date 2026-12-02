/*
 * QTest: J784S4 module integration (TRM SPRUJ52E 5.5), the rows of
 * TRM 5.5 this fix covers:
 * module resets and LPSC gates (S55A-40 DSS0, DSI0/1, DPHY_TX0/1;
 * s5b-25 McASP0-4; s5b-31 PCIE0-3; s5b-51 USB0; s5b-55 CODEC0/1) and
 * interrupt copies to MAIN2MCU_LVL/PLS_INTRTR0 and the MAIN R5F VIMs
 * (s5b-31 PCIe, s5b-51 USB0).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expectations from TI's documents only: power domains and LPSCs from TRM
 * 5.2.2 Table 5-11 (PSC0 0x00400000); window bases from Table 2-1;
 * register resets from workbook J784S4_Registers_Public_20250808 (sheet
 * named per row); interrupt destinations from appendix
 * J784S4_Appendix_Public_20250628 sheet 002-interrupts-outputs
 * (GIC500SS_SPI_IN_n is the machine's GIC input n - 32,
 * R5FSSx_COREy_INTR_IN_n is VIM input n, <router>_IN_IN_n router input n).
 * The gate's closed-window behaviour (reads 0) is the machine's
 * psc-gate=on choice (HW-VERIFY(psc) in hw/arm/ti-j784s4-psc-gate.c).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124
#define PSC_PDCTL(d)    (0x300 + 4 * (d))
#define PSC_MDSTAT(m)   (0x800 + 4 * (m))
#define PSC_MDCTL(m)    (0xa00 + 4 * (m))

#define ST_SWRSTDISABLE 0
#define ST_DISABLE      2
#define ST_ENABLE       3

#define GIC_PATH        "/machine/soc/gic"
#define GIC_IN(id)      ((id) - 32)
#define VIM_PATH        "/machine/soc/main-r5f0-0-vim"
#define LVL_PATH        "/machine/soc/main2mcu-lvl-intr"
#define PLS_PATH        "/machine/soc/main2mcu-pls-intr"
#define LVL_ROUTER      0x00A10000ULL
#define PLS_ROUTER      0x00A20000ULL
#define MUXCNTL(j)      (0x4 + 4 * (j))
#define INT_ENABLE      (1u << 16)

static void psc_set(QTestState *q, int pd, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(q, PSC0 + PSC_MDCTL(lpsc));

    qtest_writel(q, PSC0 + PSC_PDCTL(pd), 1);
    qtest_writel(q, PSC0 + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(q, PSC0 + (pd < 32 ? PSC_PTCMD : PSC_PTCMD_H),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

/* Enable, SwRstDisable (the module reset), Enable */
static void psc_cycle(QTestState *q, int pd, int lpsc)
{
    psc_set(q, pd, lpsc, ST_ENABLE);
    psc_set(q, pd, lpsc, ST_SWRSTDISABLE);
    psc_set(q, pd, lpsc, ST_ENABLE);
}

/*
 * /j784s4-integ55-fix/lpsc-gate: with psc-gate=on, each window reads its
 * reset while its LPSC is Enable, 0 in SwRstDisable and Disable.
 */
static const struct {
    const char *name;
    uint64_t addr;
    uint32_t reset;
    int pd, lpsc;
} gate[] = {
    /* sheet 100_DSS0 DSS_DISPC_0_COMMON_M_DSS_REVISION */
    { "DSS0", 0x04A00004, 0x64003201, 2, 48 },
    /* CODEC0/1 +0x1044 product code (HW-VERIFY(codec) in ti-k3-wave521) */
    { "CODEC0", 0x04211044, 0x521c, 35, 114 },
    { "CODEC1", 0x04221044, 0x521c, 26, 99 },
    /* sheet 245_USB0: USBSS_CMN_PID, RAMS_INJ_CFG_PID, OTG DID, xHC CAP */
    { "USB0 CMN", 0x04104000, 0x68226900, 0, 20 },
    { "USB0 INJ", 0x02A10000, 0x60000001, 0, 20 },
    { "USB0 OTG", 0x06000000, 0x0004024e, 0, 20 },
    { "USB0 xHC", 0x06010000, 0x01000080, 0, 20 },
    /* sheet 156 MCASP_PID */
    { "MCASP0", 0x02B00000, 0x44307b02, 0, 3 },
    { "MCASP1", 0x02B10000, 0x44307b02, 0, 3 },
    { "MCASP2", 0x02B20000, 0x44307b02, 0, 3 },
    { "MCASP3", 0x02B30000, 0x44307b02, 0, 3 },
    { "MCASP4", 0x02B40000, 0x44307b02, 0, 3 },
    /* sheet 217: INTD REVISION, USER_CFG REVID */
    { "PCIE0 INTD", 0x02900000, 0x6690a200, 0, 28 },
    { "PCIE0 USER", 0x02907000, 0x68144100, 0, 28 },
    { "PCIE1 INTD", 0x02910000, 0x6690a200, 0, 29 },
    { "PCIE2 INTD", 0x02920000, 0x6690a200, 0, 30 },
    { "PCIE3 USER", 0x02937000, 0x68144100, 0, 31 },
};

static void test_lpsc_gate(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on,"
                               "offscope-alarm=off");

    for (int i = 0; i < ARRAY_SIZE(gate); i++) {
        g_test_message("%s", gate[i].name);
        psc_set(q, gate[i].pd, gate[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, gate[i].reset);
        psc_set(q, gate[i].pd, gate[i].lpsc, ST_SWRSTDISABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, 0);
        psc_set(q, gate[i].pd, gate[i].lpsc, ST_DISABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, 0);
        psc_set(q, gate[i].pd, gate[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, gate[i].reset);
    }
    qtest_quit(q);
}

/*
 * /j784s4-integ55-fix/module-reset: a register written, the module's
 * LPSC through SwRstDisable: back to its reset; a neighbour on another
 * LPSC keeps its value. DSS_DSI0 MCTL_DPHY_TIMEOUT1 (sheet 101, +0x014,
 * reset 0) on LPSC 50, DPHY_TX0 DL0_TX_DIG_TBIT20 (sheet 99, +0x26C,
 * reset 0) on 57; DSI1 / DPHY_TX1 on 116 / 117 (PD_DSI_1 36); CODEC0/1
 * REMAP_VADDR (sheet 28, +0x064, reset 0) on 114 / 99; PCIEn INTD
 * ENABLE_REG_SYS_0 (sheet 217, +0x100, reset 0) on 28 + n.
 */
static const struct {
    const char *name;
    uint64_t addr;
    uint32_t val;
    int pd, lpsc;
} mrst[] = {
    { "DSS_DSI0", 0x04800014, 0x1234, 2, 50 },
    { "DPHY_TX0", 0x0448026c, 0xa5a5a5a5, 2, 57 },
    { "DSS_DSI1", 0x04900014, 0x1234, 36, 116 },
    { "DPHY_TX1", 0x0448126c, 0xa5a5a5a5, 36, 117 },
    { "CODEC0", 0x04210064, 0x100000, 35, 114 },
    { "CODEC1", 0x04220064, 0x100000, 26, 99 },
    { "PCIE0", 0x02900100, 0x1, 0, 28 },
    { "PCIE1", 0x02910100, 0x1, 0, 29 },
    { "PCIE2", 0x02920100, 0x1, 0, 30 },
    { "PCIE3", 0x02930100, 0x1, 0, 31 },
};

static void test_module_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int i = 0; i < ARRAY_SIZE(mrst); i++) {
        psc_set(q, mrst[i].pd, mrst[i].lpsc, ST_ENABLE);
        qtest_writel(q, mrst[i].addr, mrst[i].val);
    }
    for (int i = 0; i < ARRAY_SIZE(mrst); i++) {
        g_test_message("%s", mrst[i].name);
        for (int k = i; k < ARRAY_SIZE(mrst); k++) {
            g_assert_cmphex(qtest_readl(q, mrst[k].addr), ==, mrst[k].val);
        }
        psc_cycle(q, mrst[i].pd, mrst[i].lpsc);
        g_assert_cmphex(qtest_readl(q, mrst[i].addr), ==, 0);
    }
    qtest_quit(q);
}

/*
 * /j784s4-integ55-fix/pcie-irq: s5b-31, appendix pcie0-3.md:
 * PCIEn_PCIE_LINK_STATE_PULSE_OUT_0 to MAIN2MCU_PLS_INTRTR0 IN 35 / 43 /
 * 51 / 59 and R5FSS0-2 COREy INTR_IN 142 / 307 / 434 / 68 (GIC SPI_IN
 * 350 + 12 n is /ti-j7-pcie/intd-pulses); PCIEn_PCIE_CPTS_PEND_OUT_0 to
 * MAIN2MCU_LVL_INTRTR0 IN 69 / 75 / 78 / 81 and INTR_IN 146 / 311 / 274 /
 * 222. Link state: CP_INTD ENABLE_REG_SYS_2 bit 10 and a write of 1 to
 * STATUS_REG_SYS_2 bit 10 (sheet 217); CPTS_PEND: CPTS_EN and INT_TEST
 * (CONTROL bits 0, 1), TS_PEND_RAW written 1 (INTSTAT_RAW) with
 * INT_ENABLE (sheet 217 CPTS_CFG).
 */
#define PCIE_INTD(n)    (0x02900000ULL + 0x10000 * (n))
#define PCIE_CPTS(n)    (0x02906000ULL + 0x10000 * (n))

static const struct {
    int link_pls, link_vim, cpts_lvl, cpts_vim;
} pcie[] = {
    { 35, 142, 69, 146 }, { 43, 307, 75, 311 },
    { 51, 434, 78, 274 }, { 59, 68, 81, 222 },
};

static void pcie_link(QTestState *q, int n)
{
    qtest_writel(q, PCIE_INTD(n) + 0x108, 1u << 10);
    qtest_writel(q, PCIE_INTD(n) + 0x508, 1u << 10);
    qtest_writel(q, PCIE_INTD(n) + 0x708, 1u << 10);    /* clear */
}

/*
 * CPTS_PEND high: INT_TEST only opens TS_PEND_RAW (INTSTAT_RAW +0x20 bit
 * 0, R/W on sheet 217) to a write; the write of 1 is what pends it.
 */
static void pcie_cpts(QTestState *q, int n, bool on)
{
    qtest_writel(q, PCIE_CPTS(n) + 0x04, 3);        /* CPTS_EN, INT_TEST */
    qtest_writel(q, PCIE_CPTS(n) + 0x20, on);       /* TS_PEND_RAW */
    qtest_writel(q, PCIE_CPTS(n) + 0x28, on);       /* TS_PEND_EN */
    g_assert_cmphex(qtest_readl(q, PCIE_CPTS(n) + 0x24), ==, on);
    if (!on) {
        qtest_writel(q, PCIE_CPTS(n) + 0x04, 0);
    }
}

static void test_pcie_irq(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    /* the PLS router: output n carries PCIEn's link-state pulse */
    qtest_irq_intercept_out(q, PLS_PATH);
    for (int n = 0; n < 4; n++) {
        qtest_writel(q, PLS_ROUTER + MUXCNTL(n), INT_ENABLE | pcie[n].link_pls);
    }
    for (int n = 0; n < 4; n++) {
        g_test_message("PCIE%d link state to PLS", n);
        pcie_link(q, n);
        for (int k = 0; k < 4; k++) {
            g_assert_cmpuint(qtest_get_irq_raises(q, k), ==, k <= n);
        }
    }
    qtest_quit(q);

    /* the LVL router: output n carries PCIEn's CPTS_PEND */
    q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    qtest_irq_intercept_out(q, LVL_PATH);
    for (int n = 0; n < 4; n++) {
        qtest_writel(q, LVL_ROUTER + MUXCNTL(n), INT_ENABLE | pcie[n].cpts_lvl);
    }
    for (int n = 0; n < 4; n++) {
        g_test_message("PCIE%d CPTS_PEND to LVL", n);
        pcie_cpts(q, n, true);
        for (int k = 0; k < 4; k++) {
            g_assert_cmpint(qtest_get_irq(q, k), ==, k == n);
        }
        pcie_cpts(q, n, false);
        g_assert_false(qtest_get_irq(q, n));
    }
    qtest_quit(q);

    /* R5FSS0 core 0's VIM */
    q = qtest_init("-machine j784s4-evm,offscope-alarm=off,r5f=all");
    qtest_irq_intercept_in(q, VIM_PATH);
    for (int n = 0; n < 4; n++) {
        g_test_message("PCIE%d to the VIM", n);
        g_assert_cmpuint(qtest_get_irq_raises(q, pcie[n].link_vim), ==, 0);
        pcie_link(q, n);
        g_assert_cmpuint(qtest_get_irq_raises(q, pcie[n].link_vim), ==, 1);
        pcie_cpts(q, n, true);
        g_assert_true(qtest_get_irq(q, pcie[n].cpts_vim));
        pcie_cpts(q, n, false);
        g_assert_false(qtest_get_irq(q, pcie[n].cpts_vim));
    }
    qtest_quit(q);
}

/*
 * /j784s4-integ55-fix/usb-irq: s5b-51, appendix usb0.md: USB0_IRQ_OUT_k
 * to MAIN2MCU_LVL_INTRTR0 IN 128 + k and R5FSS0-2 COREy INTR_IN 281 + k
 * (and GIC SPI_IN 128 + k). Line 7 is raised by USBSS_CMN DEVICE_CTRL
 * DEV_WAKEUP (sheet 245, +0x01C bit 0); line 0 by the xHC's interrupter
 * 0 on a port status change (a port reset of the keyboard on port 1).
 */
#define USB_KBD     " -device usb-kbd,port=1"
#define USBSS0_W1           0x04104004ULL
#define USBSS0_DEVICE_CTRL  0x0410401cULL
#define USB0                0x06000000ULL
#define OTGCMD              (USB0 + 0x10)
#define USBCMD              (USB0 + 0x10080)
#define USBSTS              (USB0 + 0x10084)
#define PORTSC1             (USB0 + 0x10480)
#define XHCI_RT             (USB0 + 0x12000)
#define IMAN0               (XHCI_RT + 0x20)
#define ERSTSZ0             (XHCI_RT + 0x28)
#define ERSTBA0_LO          (XHCI_RT + 0x30)
#define ERSTBA0_HI          (XHCI_RT + 0x34)
#define ERDP0_LO            (XHCI_RT + 0x38)
#define ERDP0_HI            (XHCI_RT + 0x3c)
#define DDR                 0x80000000ULL

/* TI's Linux: PWRUP_RST_N cycle, host mode; the xHC running, IE set */
static void usb_host_run(QTestState *q)
{
    uint32_t w1 = qtest_readl(q, USBSS0_W1) & ~1u;
    uint64_t erst = DDR + 0x100000, ring = DDR + 0x101000;

    qtest_writel(q, USBSS0_W1, w1);
    w1 = (w1 & ~0x00060000u) | 0x200;
    qtest_writel(q, USBSS0_W1, w1);
    qtest_writel(q, USBSS0_W1, w1 | 1);
    qtest_writel(q, OTGCMD, 0x2 | 0x8);         /* HOST_BUS_REQ, OTG_DIS */
    qtest_writel(q, erst, (uint32_t)ring);
    qtest_writel(q, erst + 4, ring >> 32);
    qtest_writel(q, erst + 8, 16);
    qtest_writel(q, erst + 12, 0);
    qtest_writel(q, ERSTSZ0, 1);
    qtest_writel(q, ERDP0_HI, ring >> 32);
    qtest_writel(q, ERDP0_LO, (uint32_t)ring);
    qtest_writel(q, ERSTBA0_LO, (uint32_t)erst);
    qtest_writel(q, ERSTBA0_HI, erst >> 32);
    qtest_writel(q, IMAN0, 0x2);
    qtest_writel(q, USBCMD, 0x5);
    qtest_writel(q, PORTSC1, (qtest_readl(q, PORTSC1) & 0x0e00c3e0) |
                 0x00fe0000);
    qtest_writel(q, USBSTS, 0x18);
    qtest_writel(q, IMAN0, 0x3);
}

/* @on: line 0 by a port reset (IMAN IP), off by IP's W1C */
static void usb_line0(QTestState *q, bool on)
{
    if (on) {
        qtest_writel(q, PORTSC1, (qtest_readl(q, PORTSC1) & 0x0e00c3e0) |
                     0x10);
    } else {
        qtest_writel(q, IMAN0, 0x3);
    }
}

static void usb_line7(QTestState *q, bool on)
{
    qtest_writel(q, USBSS0_DEVICE_CTRL, on);
}

static void test_usb_irq(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off"
                               USB_KBD);

    qtest_irq_intercept_out(q, LVL_PATH);
    qtest_writel(q, LVL_ROUTER + MUXCNTL(0), INT_ENABLE | 128);
    qtest_writel(q, LVL_ROUTER + MUXCNTL(1), INT_ENABLE | 135);
    usb_host_run(q);
    g_assert_false(qtest_get_irq(q, 0));
    usb_line0(q, true);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    usb_line0(q, false);
    g_assert_false(qtest_get_irq(q, 0));
    usb_line7(q, true);
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_false(qtest_get_irq(q, 0));
    usb_line7(q, false);
    g_assert_false(qtest_get_irq(q, 1));
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,offscope-alarm=off,r5f=all" USB_KBD);
    qtest_irq_intercept_in(q, VIM_PATH);
    usb_host_run(q);
    g_assert_false(qtest_get_irq(q, 281));
    usb_line0(q, true);
    g_assert_true(qtest_get_irq(q, 281));
    usb_line0(q, false);
    g_assert_false(qtest_get_irq(q, 281));
    usb_line7(q, true);
    g_assert_true(qtest_get_irq(q, 288));
    usb_line7(q, false);
    g_assert_false(qtest_get_irq(q, 288));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-integ55-fix/lpsc-gate", test_lpsc_gate);
    qtest_add_func("/j784s4-integ55-fix/module-reset", test_module_reset);
    qtest_add_func("/j784s4-integ55-fix/pcie-irq", test_pcie_irq);
    qtest_add_func("/j784s4-integ55-fix/usb-irq", test_usb_irq);
    return g_test_run();
}
