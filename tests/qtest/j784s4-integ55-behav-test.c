/*
 * QTest: J784S4 module integration (TRM SPRUJ52E 5.5): each module's LPSC
 * gates it, and its interrupt lines reach the destinations TI names.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One case per group of behaviours of TRM 5.5
 * and -b.md (S55A-n / s5b-n in the comments). Expectations from TI's
 * documents only:
 *  - power domains and LPSCs: TRM 5.2.2 Tables 5-11 (PSC0, 0x00400000) and
 *    5-13 (WKUP_PSC0, 0x42000000);
 *  - window bases: TRM Tables 2-1, 2-2, 2-3;
 *  - the value read from an open window: the register's reset in workbook
 *    J784S4_Registers_Public_20250808 (sheet named per row);
 *  - interrupt destinations: appendix J784S4_Appendix_Public_20250628
 *    sheet 002-interrupts-outputs (GIC500SS_SPI_IN_n is interrupt ID n,
 *    the machine's GIC input n - 32; R5FSSx_COREy_INTR_IN_n is VIM input n;
 *    <router>_IN_IN_n is the router's input n).
 * The gate's behaviour on a closed window (reads 0, writes dropped) is the
 * machine's psc-gate=on choice (HW-VERIFY(psc) in
 * hw/arm/ti-j784s4-psc-gate.c); what is tested here is which LPSC and
 * power domain open each module.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define PSC0            0x00400000ULL
#define WKUP_PSC0       0x42000000ULL
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124
#define PSC_PDCTL(d)    (0x300 + 4 * (d))
#define PSC_MDSTAT(m)   (0x800 + 4 * (m))
#define PSC_MDCTL(m)    (0xa00 + 4 * (m))

#define ST_SWRSTDISABLE 0
#define ST_DISABLE      2
#define ST_ENABLE       3

/* PD @pd on, LPSC @lpsc to @next, GO; MDSTAT.STATE must follow */
static void psc_set(QTestState *q, uint64_t psc, int pd, int lpsc,
                    uint32_t next)
{
    uint32_t v = qtest_readl(q, psc + PSC_MDCTL(lpsc));

    qtest_writel(q, psc + PSC_PDCTL(pd), 1);
    qtest_writel(q, psc + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(q, psc + (pd < 32 ? PSC_PTCMD : PSC_PTCMD_H),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(q, psc + PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

/*
 * /j784s4-integ/lpsc-gate: with psc-gate=on, each window reads its
 * workbook reset while its LPSC is Enable (and its PD on), 0 in
 * SwRstDisable and in Disable, and the reset again once enabled.
 * S55A-1 ATL0 (LPSC_PER_ATL 4); S55A-7 CPSW1 (PD_CPSW2 37, LPSC 119);
 * S55A-14 CPSW9G (PD_9GSS 4, LPSC 63); S55A-18 CSI_RX_IF0-2 (PD_DSS 2,
 * LPSC 53-55); S55A-25 CSI_TX_IF0 (PD_DSS, 56) and IF1 (PD_DSI_1 36, 116);
 * S55A-34 DPHY_RX0-2 (PD_DSS, 58-60); S55A-38 DPHY_TX0 (PD_DSS, 57) and
 * TX1 (PD_DSI_1, 117); S55A-40 DSS_DSI0 (PD_DSS, LPSC_DSI 50), DSS_DSI1
 * (PD_DSI_1, 116); S55A-46/51 ECAP0-2, EPWM0-5 (LPSC_PER_motor 6, with
 * EQEP0-2); S55A-58 MCU_FSS0_OSPI_0/1 and HYPERBUS1P0_0 (WKUP_PSC0 LPSC
 * 10, 11, 12); s5b-15/17 MCAN0-17 (PD_mcanss 1, LPSC 34-39), MCU_MCAN0/1
 * (WKUP_PSC0 8, 9); s5b-39/44 UART0-9 (PD 1, LPSC 43-45), WKUP_UART0
 * (WKUP_PSC0 3).
 */
static const struct {
    const char *name;
    uint64_t addr;          /* a register in the module's window */
    uint32_t reset;         /* its workbook reset */
    uint64_t psc;
    int pd, lpsc;
} gate[] = {
    /* sheet 4_atl0 ATL_MMR_REVISION */
    { "ATL0", 0x031F0000, 0x0A072100, PSC0, 0, 4 },
    /* sheet 113_EPWM0 EPWM_PID, 103_ECAP0 ECAP_PID, 114_EQEP0 EQEP_REG_PID */
    { "EPWM0", 0x0300005C, 0x44D10903, PSC0, 0, 6 },
    { "EPWM1", 0x0301005C, 0x44D10903, PSC0, 0, 6 },
    { "EPWM2", 0x0302005C, 0x44D10903, PSC0, 0, 6 },
    { "EPWM3", 0x0303005C, 0x44D10903, PSC0, 0, 6 },
    { "EPWM4", 0x0304005C, 0x44D10903, PSC0, 0, 6 },
    { "EPWM5", 0x0305005C, 0x44D10903, PSC0, 0, 6 },
    { "ECAP0", 0x0310005C, 0x44D24100, PSC0, 0, 6 },
    { "ECAP1", 0x0311005C, 0x44D24100, PSC0, 0, 6 },
    { "ECAP2", 0x0312005C, 0x44D24100, PSC0, 0, 6 },
    { "EQEP0", 0x0320005C, 0x44D31903, PSC0, 0, 6 },
    { "EQEP1", 0x0321005C, 0x44D31903, PSC0, 0, 6 },
    { "EQEP2", 0x0322005C, 0x44D31903, PSC0, 0, 6 },
    /* sheets 69_CPSW1 / 70_cpsw_9xuss_j7am0 CPSW_NUSS_IDVER_REG */
    { "CPSW1", 0x0C200000, 0x6BA02102, PSC0, 37, 119 },
    { "CPSW9G", 0x0C000000, 0x6BA03102, PSC0, 4, 63 },
    /* sheet 74_csi_rx_if0 CSI_RX_IF_CSIRX_ID */
    { "CSI_RX_IF0", 0x04500000, 0x64700101, PSC0, 2, 53 },
    { "CSI_RX_IF1", 0x04510000, 0x64700101, PSC0, 2, 54 },
    { "CSI_RX_IF2", 0x04520000, 0x64700101, PSC0, 2, 55 },
    /* sheet 98 DPHY_RX0 K3_DPHY_RX_CMN0_CMN_DIG_TBIT2 */
    { "DPHY_RX0", 0x04580020, 0x28, PSC0, 2, 58 },
    { "DPHY_RX1", 0x04590020, 0x28, PSC0, 2, 59 },
    { "DPHY_RX2", 0x045A0020, 0x28, PSC0, 2, 60 },
    /* sheet 75_CSI_TX_IF0 CSI_TX_IF_..._CSITX_ID */
    { "CSI_TX_IF0", 0x04400000, 0x64781A00, PSC0, 2, 56 },
    { "CSI_TX_IF1", 0x04410000, 0x64781A00, PSC0, 36, 116 },
    /* sheet 99 DPHY_TX0 DPHY_TX_WIZ_CONFIG_MOD_VER */
    { "DPHY_TX0", 0x04480F00, 0x69923801, PSC0, 2, 57 },
    { "DPHY_TX1", 0x04481F00, 0x69923801, PSC0, 36, 117 },
    /* sheet 101_DSS_DSI0 DSI_TOP_VBUSP_CFG_DSI_0_DSI_ID_REG */
    { "DSS_DSI0", 0x048001FC, 0xCADD5131, PSC0, 2, 50 },
    { "DSS_DSI1", 0x049001FC, 0xCADD5131, PSC0, 36, 116 },
    /* sheets 121/122 OSPI_FLASH_CFG_MODULE_ID_REG, 120 HYPERBUS_SYSCFG_ */
    /* REVISION_REG */
    { "MCU_FSS0_OSPI_0", 0x470400FC, 0x03000300, WKUP_PSC0, 0, 10 },
    { "MCU_FSS0_OSPI_1", 0x470500FC, 0x03000300, WKUP_PSC0, 0, 11 },
    { "MCU_FSS0_HYPERBUS1P0_0", 0x47030000, 0x6860E900, WKUP_PSC0, 0, 12 },
    /* sheet 155_MCAN0 MCAN_PID */
    { "MCAN0", 0x02700000, 0x68E05101, PSC0, 1, 34 },
    { "MCAN1", 0x02710000, 0x68E05101, PSC0, 1, 35 },
    { "MCAN2", 0x02720000, 0x68E05101, PSC0, 1, 36 },
    { "MCAN3", 0x02730000, 0x68E05101, PSC0, 1, 37 },
    { "MCAN4", 0x02740000, 0x68E05101, PSC0, 1, 38 },
    { "MCAN5", 0x02750000, 0x68E05101, PSC0, 1, 38 },
    { "MCAN6", 0x02760000, 0x68E05101, PSC0, 1, 38 },
    { "MCAN7", 0x02770000, 0x68E05101, PSC0, 1, 38 },
    { "MCAN8", 0x02780000, 0x68E05101, PSC0, 1, 38 },
    { "MCAN9", 0x02790000, 0x68E05101, PSC0, 1, 38 },
    { "MCAN10", 0x027A0000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN11", 0x027B0000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN12", 0x027C0000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN13", 0x027D0000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN14", 0x02680000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN15", 0x02690000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN16", 0x026A0000, 0x68E05101, PSC0, 1, 39 },
    { "MCAN17", 0x026B0000, 0x68E05101, PSC0, 1, 39 },
    { "MCU_MCAN0", 0x40520000, 0x68E05101, WKUP_PSC0, 0, 8 },
    { "MCU_MCAN1", 0x40560000, 0x68E05101, WKUP_PSC0, 0, 9 },
    /* sheet 243_UART0 UART_MVR */
    { "UART0", 0x02800050, 0x47424E03, PSC0, 1, 43 },
    { "UART1", 0x02810050, 0x47424E03, PSC0, 1, 43 },
    { "UART2", 0x02820050, 0x47424E03, PSC0, 1, 44 },
    { "UART3", 0x02830050, 0x47424E03, PSC0, 1, 44 },
    { "UART4", 0x02840050, 0x47424E03, PSC0, 1, 45 },
    { "UART5", 0x02850050, 0x47424E03, PSC0, 1, 45 },
    { "UART6", 0x02860050, 0x47424E03, PSC0, 1, 45 },
    { "UART7", 0x02870050, 0x47424E03, PSC0, 1, 45 },
    { "UART8", 0x02880050, 0x47424E03, PSC0, 1, 45 },
    { "UART9", 0x02890050, 0x47424E03, PSC0, 1, 45 },
    { "WKUP_UART0", 0x42300050, 0x47424E03, WKUP_PSC0, 0, 3 },
};

static void test_lpsc_gate(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on");

    for (int i = 0; i < ARRAY_SIZE(gate); i++) {
        g_test_message("%s", gate[i].name);
        psc_set(q, gate[i].psc, gate[i].pd, gate[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, gate[i].reset);
        psc_set(q, gate[i].psc, gate[i].pd, gate[i].lpsc, ST_SWRSTDISABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, 0);
        psc_set(q, gate[i].psc, gate[i].pd, gate[i].lpsc, ST_DISABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, 0);
        psc_set(q, gate[i].psc, gate[i].pd, gate[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, gate[i].addr), ==, gate[i].reset);
    }
    qtest_quit(q);
}

/*
 * Interrupt routers (workbook sheets 149/150 MUXCNTL_j at 4h + 4j:
 * INT_ENABLE bit 16, ENABLE input in the low bits).
 */
#define LVL_ROUTER      0x00A10000ULL   /* MAIN2MCU_LVL_INTRTR0 */
#define PLS_ROUTER      0x00A20000ULL   /* MAIN2MCU_PLS_INTRTR0 */
#define MUXCNTL(j)      (0x4 + 4 * (j))
#define INT_ENABLE      (1u << 16)

#define GIC_PATH        "/machine/soc/gic"
#define GIC_IN(id)      ((id) - 32)

/*
 * /j784s4-integ/epwm-ecap-irq: S55A-53 EPWMn_EPWM_ETINT_OUT_0 to GIC
 * SPI_IN 310 + n, MAIN2MCU_PLS_INTRTR0 IN 1 + n, R5FSS0-2 CORE0/1 INTR_IN
 * 104 + n; EPWMn_EPWM_TRIPZINT_OUT_0 to 316 + n, IN 7 + n, INTR_IN
 * 110 + n. S55A-48 ECAPn_ECAP_INT_OUT_0 to 325 + n, IN 16 + n, INTR_IN
 * 354 + n (appendix 002, epwm0-5.md, ecap0-2.md). The lines are pulses
 * (TRM 12.4: ETINT, TRIPZINT and ECAP_INT are events), counted with
 * qtest_get_irq_raises(). One intercepted device per machine: the GIC,
 * the router (output k routed from the source's input), R5FSS0 core 0's
 * VIM and R5FSS2 core 1's VIM.
 */
#define EPWM(n)         (0x03000000ULL + 0x10000 * (n))
#define ECAP(n)         (0x03100000ULL + 0x10000 * (n))
#define EPWM_CTRL(n)    (0x00104140ULL + 4 * (n))   /* CTRL_MMR0, sheet 76 */
#define TZEINT          0x2a
#define TZFRC           0x30
#define ETSEL           0x32
#define ETPS            0x34
#define ETFRC           0x3a
#define ECINT_EN_FLG    0x2c
#define ECINT_CLR_FRC   0x30

enum { ETINT, TRIPZINT, ECAPINT };

static const struct {
    int kind, n;
    int spi, pls, vim;
} pwm_line[] = {
    { ETINT, 0, 310, 1, 104 }, { ETINT, 1, 311, 2, 105 },
    { ETINT, 2, 312, 3, 106 }, { ETINT, 3, 313, 4, 107 },
    { ETINT, 4, 314, 5, 108 }, { ETINT, 5, 315, 6, 109 },
    { TRIPZINT, 0, 316, 7, 110 }, { TRIPZINT, 1, 317, 8, 111 },
    { TRIPZINT, 2, 318, 9, 112 }, { TRIPZINT, 3, 319, 10, 113 },
    { TRIPZINT, 4, 320, 11, 114 }, { TRIPZINT, 5, 321, 12, 115 },
    { ECAPINT, 0, 325, 16, 354 }, { ECAPINT, 1, 326, 17, 355 },
    { ECAPINT, 2, 327, 18, 356 },
};

/* one event of the line (sheets 113_EPWM0 and 103_ECAP0) */
static void pwm_fire(QTestState *q, int i)
{
    int n = pwm_line[i].n;

    switch (pwm_line[i].kind) {
    case ETINT:     /* INTEN, INTSEL 1; INTPRD 1; ETFRC INT */
        qtest_writew(q, EPWM(n) + ETSEL, 0x9);
        qtest_writew(q, EPWM(n) + ETPS, 1);
        qtest_writew(q, EPWM(n) + ETFRC, 1);
        break;
    case TRIPZINT:  /* EALLOW (EPWMn_CTRL bit 4); OST enabled, forced */
        qtest_writel(q, EPWM_CTRL(n), 0x10);
        qtest_writew(q, EPWM(n) + TZEINT, 0x4);
        qtest_writew(q, EPWM(n) + TZFRC, 0x4);
        break;
    case ECAPINT:   /* ECEINT CEVT1, ECFRC CEVT1 */
        qtest_writel(q, ECAP(n) + ECINT_EN_FLG, 0x2);
        qtest_writel(q, ECAP(n) + ECINT_CLR_FRC, 0x2 << 16);
        break;
    }
}

/* each line fired in turn: only @dest(i) counts a raise, once */
static void pwm_check(QTestState *q, int (*dest)(int))
{
    for (int i = 0; i < ARRAY_SIZE(pwm_line); i++) {
        g_assert_cmpuint(qtest_get_irq_raises(q, dest(i)), ==, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(pwm_line); i++) {
        g_test_message("%s%d", pwm_line[i].kind == ETINT ? "ETINT" :
                       pwm_line[i].kind == TRIPZINT ? "TRIPZINT" : "ECAP",
                       pwm_line[i].n);
        pwm_fire(q, i);
        for (int k = 0; k < ARRAY_SIZE(pwm_line); k++) {
            g_assert_cmpuint(qtest_get_irq_raises(q, dest(k)), ==,
                             k <= i ? 1 : 0);
        }
    }
}

static int pwm_gic(int i)
{
    return GIC_IN(pwm_line[i].spi);
}

static int pwm_rtr(int i)
{
    return i;           /* router output i carries line i */
}

static int pwm_vim(int i)
{
    return pwm_line[i].vim;
}

static void test_epwm_ecap_irq(void)
{
    static const char *const vim[] = {
        "/machine/soc/main-r5f0-0-vim", "/machine/soc/main-r5f2-1-vim",
    };
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    pwm_check(q, pwm_gic);
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-pls-intr");
    for (int i = 0; i < ARRAY_SIZE(pwm_line); i++) {
        qtest_writel(q, PLS_ROUTER + MUXCNTL(i), INT_ENABLE | pwm_line[i].pls);
    }
    pwm_check(q, pwm_rtr);
    qtest_quit(q);

    for (int c = 0; c < ARRAY_SIZE(vim); c++) {
        q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,r5f=all");
        qtest_irq_intercept_in(q, vim[c]);
        pwm_check(q, pwm_vim);
        qtest_quit(q);
    }
}

/*
 * /j784s4-integ/cpsw-irq: S55A-9 CPSW1 STAT/MDIO/EVNT_PEND to GIC SPI_IN
 * 51/52/53 and MAIN2MCU_LVL_INTRTR0 IN 70/71/72, MCU_CPSW0 to 888/889/890
 * (and to no router); S55A-16 CPSW_9XUSS_J7AM0 (CPSW9G) to 46/47/48 and
 * IN 221/222/223 (appendix 002, cpsw1.md, mcu-cpsw0.md,
 * cpsw-9xuss-j7am0.md). The R5 VIM inputs are /j784s4-evm/r5/cpsw-vim-raw
 * (j784s4-r5cores-test). Sources as there: STAT_PEND by a write of
 * 80000001h to STAT_1 RXGOODFRAMES, MDIO_PEND by a user access with
 * USERINTMASK set, EVNT_PEND by the CPTS INT_TEST bit (sheets 69/70).
 */
static void cpsw_irq(QTestState *q, uint64_t b, int k, bool on)
{
    switch (k) {
    case 0:                 /* STAT_1 RXGOODFRAMES, direct write */
        qtest_writel(q, b + 0x3a200, on ? 0x80000001 : 0);
        break;
    case 1:                 /* MDIO: ENABLE, USER_INT_MASK_SET, GO */
        if (on) {
            qtest_writel(q, b + 0xf04, 1u << 30);
            qtest_writel(q, b + 0xf28, 1);
            qtest_writel(q, b + 0xf80, 0x80000000);
        } else {
            qtest_writel(q, b + 0xf20, 1);    /* USER_INT_RAW W1C */
            qtest_writel(q, b + 0xf2c, 1);
        }
        break;
    case 2:                 /* CPTS: CPTS_EN | INT_TEST, INT_ENABLE */
        if (on) {
            qtest_writel(q, b + 0x3d004, 3);
            qtest_writel(q, b + 0x3d028, 1);
            qtest_writel(q, b + 0x3d020, 1);
        } else {
            qtest_writel(q, b + 0x3d020, 0);
            qtest_writel(q, b + 0x3d028, 0);
            qtest_writel(q, b + 0x3d004, 0);
        }
        break;
    }
}

static const struct {
    const char *name;
    uint64_t base;
    int spi[3], lvl[3];     /* -1: no such destination */
} cpsw[] = {
    { "CPSW1", 0x0C200000, { 51, 52, 53 }, { 70, 71, 72 } },
    { "CPSW9G", 0x0C000000, { 46, 47, 48 }, { 221, 222, 223 } },
    { "MCU_CPSW0", 0x46000000, { 888, 889, 890 }, { -1, -1, -1 } },
};

/* @irq(i, k): the intercepted line of cpsw[i] line k, or -1 */
static void cpsw_check(QTestState *q, int (*irq)(int, int))
{
    for (int i = 0; i < ARRAY_SIZE(cpsw); i++) {
        for (int k = 0; k < 3; k++) {
            g_test_message("%s line %d", cpsw[i].name, k);
            cpsw_irq(q, cpsw[i].base, k, true);
            for (int j = 0; j < ARRAY_SIZE(cpsw); j++) {
                for (int l = 0; l < 3; l++) {
                    if (irq(j, l) >= 0) {
                        g_assert_cmpint(qtest_get_irq(q, irq(j, l)), ==,
                                        j == i && l == k);
                    }
                }
            }
            cpsw_irq(q, cpsw[i].base, k, false);
            if (irq(i, k) >= 0) {
                g_assert_false(qtest_get_irq(q, irq(i, k)));
            }
        }
    }
}

static int cpsw_gic(int i, int k)
{
    return GIC_IN(cpsw[i].spi[k]);
}

static int cpsw_rtr(int i, int k)
{
    return cpsw[i].lvl[k] < 0 ? -1 : 3 * i + k;
}

static void test_cpsw_irq(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, GIC_PATH);
    cpsw_check(q, cpsw_gic);
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm");
    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    for (int i = 0; i < ARRAY_SIZE(cpsw); i++) {
        for (int k = 0; k < 3; k++) {
            if (cpsw[i].lvl[k] >= 0) {
                qtest_writel(q, LVL_ROUTER + MUXCNTL(3 * i + k),
                             INT_ENABLE | cpsw[i].lvl[k]);
            }
        }
    }
    cpsw_check(q, cpsw_rtr);
    qtest_quit(q);
}

/*
 * /j784s4-integ/sync-chain: S55A-54 (TRM 5.5.13.3) EPWM0-2 are chained
 * from the EPWM0_SYNCI pin, EPWM3-5 from the EPWM3_SYNCI pin or from
 * EPWM2's SYNCO (CTRL_MMR0 EPWM3_CTRL SYNCIN_SEL 10:8, 0 the pin, 1
 * EPWM2, sheet 76); S55A-50 (TRM 5.5.12.3) ECAP0 is synced to EPWM5 and
 * the eCAPs are daisy-chained. Each EPWM passes its sync on (TBCTL
 * SYNCOSEL 0) and loads TBPHS (PHSEN, counter frozen); each ECAP passes
 * it on (ECCTL SYNCO_SEL 0) and loads CNTPHS (SYNCI_EN, counter stopped).
 * The pins are the SoC inputs "epwm-synci" 0 (EPWM0_SYNCI) and 1
 * (EPWM3_SYNCI), active on the rising edge.
 */
#define TBCTL           0x00
#define TBPHS           0x06
#define TBCNT           0x08
#define ECAP_TSCNT      0x00
#define ECAP_CNTPHS     0x04
#define ECCTL           0x28

static void sync_arm(QTestState *q)
{
    for (int n = 0; n < 6; n++) {
        qtest_writew(q, EPWM(n) + TBPHS, 100 + n);
        qtest_writew(q, EPWM(n) + TBCNT, 0);
        qtest_writew(q, EPWM(n) + TBCTL, 0x0008 | 0x4 | 3);
    }
    for (int n = 0; n < 3; n++) {
        qtest_writel(q, ECAP(n) + ECAP_CNTPHS, 0x1000 + n);
        qtest_writel(q, ECAP(n) + ECAP_TSCNT, 0);
        qtest_writel(q, ECAP(n) + ECCTL, 0x60000 | (1u << 21));
    }
}

/* @epwm: the EPWMs synced (bit n), @ecap: the ECAPs synced */
static void sync_expect(QTestState *q, unsigned epwm, unsigned ecap)
{
    for (int n = 0; n < 6; n++) {
        g_assert_cmpuint(qtest_readw(q, EPWM(n) + TBCNT), ==,
                         epwm & (1u << n) ? 100 + n : 0);
    }
    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(qtest_readl(q, ECAP(n) + ECAP_TSCNT), ==,
                        ecap & (1u << n) ? 0x1000 + n : 0);
    }
}

static void sync_pin(QTestState *q, int pin)
{
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", pin, 1);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", pin, 0);
}

static void test_sync_chain(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* SYNCIN_SEL 0 (reset): EPWM3-5 and the ECAPs from the second pin */
    sync_arm(q);
    sync_pin(q, 0);
    sync_expect(q, 0x07, 0);
    sync_arm(q);
    sync_pin(q, 1);
    sync_expect(q, 0x38, 0x7);
    /* SYNCIN_SEL 1: the second pin is not used, EPWM2 drives EPWM3 */
    qtest_writel(q, EPWM_CTRL(3), 0x100);
    sync_arm(q);
    sync_pin(q, 1);
    sync_expect(q, 0, 0);
    sync_pin(q, 0);
    sync_expect(q, 0x3f, 0x7);
    qtest_quit(q);
}

/*
 * /j784s4-integ/tz-pins: S55A-56 (TRM 5.5.13.3) trip-zone input n of
 * every EPWM is the common TZn pin (SoC inputs "epwm-tz" 0-5, active
 * low). With TZSEL OSHTn (bit 8 + n, under EALLOW) on all six EPWMs, TZn
 * low sets every EPWM's TZFLG OST; another pin does not.
 */
#define TZSEL           0x24
#define TZFLG           0x2c
#define TZCLR           0x2e

static void test_tz_pins(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int m = 0; m < 6; m++) {
        qtest_writel(q, EPWM_CTRL(m), 0x10);            /* EALLOW */
    }
    for (int n = 0; n < 6; n++) {
        int other = (n + 1) % 6;

        g_test_message("TZ%d", n);
        for (int m = 0; m < 6; m++) {
            qtest_writew(q, EPWM(m) + TZSEL, 1u << (8 + n));
        }
        qtest_set_irq_in(q, "/machine/soc", "epwm-tz", other, 0);
        for (int m = 0; m < 6; m++) {
            g_assert_cmphex(qtest_readw(q, EPWM(m) + TZFLG) & 0x4, ==, 0);
        }
        qtest_set_irq_in(q, "/machine/soc", "epwm-tz", other, 1);
        qtest_set_irq_in(q, "/machine/soc", "epwm-tz", n, 0);
        for (int m = 0; m < 6; m++) {
            g_assert_cmphex(qtest_readw(q, EPWM(m) + TZFLG) & 0x4, ==, 0x4);
        }
        qtest_set_irq_in(q, "/machine/soc", "epwm-tz", n, 1);
        for (int m = 0; m < 6; m++) {
            qtest_writew(q, EPWM(m) + TZCLR, 0x5);
            g_assert_cmphex(qtest_readw(q, EPWM(m) + TZFLG), ==, 0);
        }
    }
    qtest_quit(q);
}

/*
 * /j784s4-integ/cpts-lines: S55A-10 / S55A-16 (TRM 5.5.3.2, 5.5.4.2) the
 * CPTS of each CPSW (at +0x3d000, sheets 69/70 CPTS registers): COMP to
 * CMPEVENT_INTRTR0 IN 11 (CPSW1), 10 (MCU_CPSW0), 9 (CPSW_9XUSS_J7AM0);
 * GENF0/GENF1/SYNC to TIMESYNC_INTRTR0 IN 18/19/39, 16/17/38, 14/15/37;
 * TIMESYNC_INTRTR0 OUT 38/39 come back as CPSW1's HW3/HW4 push, OUT 24/25
 * as MCU_CPSW0's, OUT 26 + k as CPSW9G's HW(k + 1) (appendix 002,
 * cpsw1.md, mcu-cpsw0.md, cpsw-9xuss-j7am0.md, timesync-intrtr0.md).
 * Routers: CMPEVENT_INTRTR0 0x00A30000, TIMESYNC_INTRTR0 0x00A40000.
 */
#define CMP_ROUTER      0x00A30000ULL
#define TS_ROUTER       0x00A40000ULL
#define CPTS_OFF        0x3d000
#define C_CONTROL       0x04
#define C_TS_LOAD_VAL   0x10
#define C_TS_LOAD_EN    0x14
#define C_TS_COMP_VAL   0x18
#define C_TS_COMP_LEN   0x1c
#define C_INTSTAT_RAW   0x20
#define C_EVENT_POP     0x30
#define C_EVENT_1       0x38
#define C_TS_LOAD_HIGH  0x44
#define C_TS_COMP_HIGH  0x48
#define C_GENF(g)       (0xe0 + 0x20 * (g))     /* COMP_LOW; LENGTH +0xc */
#define C_EN_64         0x25    /* CPTS_EN, 64-bit mode, COMP polarity */
/* CONTROL TS_SYNC_SEL (31:28, reset 0): the TS_SYNC counter bit, 1 here */
#define C_SYNC_SEL1     (1u << 28)

static const struct {
    const char *name;
    uint64_t cpts;
    int comp_in, genf_in[2], sync_in;
    int hw_out[2], hw[2];   /* TIMESYNC outputs and the HW push numbers */
} cpts[] = {
    { "CPSW1", 0x0C200000 + CPTS_OFF, 11, { 18, 19 }, 39, { 38, 39 },
      { 3, 4 } },
    { "MCU_CPSW0", 0x46000000 + CPTS_OFF, 10, { 16, 17 }, 38, { 24, 25 },
      { 3, 4 } },
    { "CPSW9G", 0x0C000000 + CPTS_OFF, 9, { 14, 15 }, 37, { 26, 33 },
      { 1, 8 } },
};

/* count from 0 (TS_LOAD), enabled */
static void cpts_start(QTestState *q, uint64_t b, uint32_t control)
{
    qtest_writel(q, b + C_CONTROL, control);
    qtest_writel(q, b + C_TS_LOAD_HIGH, 0);
    qtest_writel(q, b + C_TS_LOAD_VAL, 0);
    qtest_writel(q, b + C_TS_LOAD_EN, 1);
}

static void test_cpts_lines(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    /* COMP: a compare 1000 counts on, 100 counts long */
    qtest_irq_intercept_out(q, "/machine/soc/cmpevent-intr");
    for (int i = 0; i < ARRAY_SIZE(cpts); i++) {
        qtest_writel(q, CMP_ROUTER + MUXCNTL(i), INT_ENABLE | cpts[i].comp_in);
    }
    for (int i = 0; i < ARRAY_SIZE(cpts); i++) {
        uint64_t b = cpts[i].cpts;

        g_test_message("%s COMP", cpts[i].name);
        cpts_start(q, b, C_EN_64);
        qtest_writel(q, b + C_TS_COMP_HIGH, 0);
        qtest_writel(q, b + C_TS_COMP_VAL, 1000);
        qtest_writel(q, b + C_TS_COMP_LEN, 100);
        qtest_clock_step(q, 1000000);
        for (int k = 0; k < ARRAY_SIZE(cpts); k++) {
            if (k <= i) {
                g_assert_cmpuint(qtest_get_irq_raises(q, k), >=, 1);
            } else {
                g_assert_cmpuint(qtest_get_irq_raises(q, k), ==, 0);
            }
        }
        qtest_writel(q, b + C_CONTROL, 0);
    }
    qtest_quit(q);

    /* GENF0/1 (period 2000 counts from 1000) and SYNC (TS_SYNC_SEL 1) */
    q = qtest_init("-machine j784s4-evm");
    qtest_irq_intercept_out(q, "/machine/soc/timesync-intr");
    for (int i = 0; i < ARRAY_SIZE(cpts); i++) {
        qtest_writel(q, TS_ROUTER + MUXCNTL(3 * i), INT_ENABLE |
                     cpts[i].genf_in[0]);
        qtest_writel(q, TS_ROUTER + MUXCNTL(3 * i + 1), INT_ENABLE |
                     cpts[i].genf_in[1]);
        qtest_writel(q, TS_ROUTER + MUXCNTL(3 * i + 2), INT_ENABLE |
                     cpts[i].sync_in);
    }
    for (int i = 0; i < ARRAY_SIZE(cpts); i++) {
        uint64_t b = cpts[i].cpts;

        g_test_message("%s GENF0/1, SYNC", cpts[i].name);
        for (int k = 3 * i; k < 3 * i + 3; k++) {
            g_assert_cmpuint(qtest_get_irq_raises(q, k), ==, 0);
        }
        cpts_start(q, b, C_EN_64 | C_SYNC_SEL1);
        for (int g = 0; g < 2; g++) {
            qtest_writel(q, b + C_GENF(g) + 4, 0);
            qtest_writel(q, b + C_GENF(g), 1000);
            qtest_writel(q, b + C_GENF(g) + 0xc, 2000);
        }
        qtest_clock_step(q, 20000000);
        for (int k = 3 * i; k < 3 * i + 3; k++) {
            g_assert_cmpuint(qtest_get_irq_raises(q, k), >=, 1);
        }
        for (int g = 0; g < 2; g++) {
            qtest_writel(q, b + C_GENF(g) + 0xc, 0);
        }
        qtest_writel(q, b + C_CONTROL, 0);
    }
    qtest_quit(q);

    /*
     * HW push: a TIMESYNC input driven high, routed to the CPSW's HW push
     * output; HWn_TS_PUSH_EN (CONTROL bit 7 + n): one event, type 3 (HW
     * push), port n (EVENT_1 23:20 type, 28:24 port)
     */
    q = qtest_init("-machine j784s4-evm");
    for (int i = 0; i < ARRAY_SIZE(cpts); i++) {
        for (int h = 0; h < 2; h++) {
            uint64_t b = cpts[i].cpts;
            int hw = cpts[i].hw[h];
            uint32_t ev1;

            g_test_message("%s HW%d from TIMESYNC OUT %d", cpts[i].name, hw,
                           cpts[i].hw_out[h]);
            cpts_start(q, b, C_EN_64 | 1u << (7 + hw));
            while (qtest_readl(q, b + C_INTSTAT_RAW) & 1) {
                qtest_writel(q, b + C_EVENT_POP, 1);
            }
            qtest_writel(q, TS_ROUTER + MUXCNTL(cpts[i].hw_out[h]),
                         INT_ENABLE | 0);
            qtest_set_irq_in(q, "/machine/soc/timesync-intr",
                             "unnamed-gpio-in", 0, 1);
            g_assert_cmphex(qtest_readl(q, b + C_INTSTAT_RAW) & 1, ==, 1);
            ev1 = qtest_readl(q, b + C_EVENT_1);
            g_assert_cmpuint(ev1 >> 20 & 0xf, ==, 3);
            g_assert_cmpuint(ev1 >> 24 & 0x1f, ==, hw);
            qtest_writel(q, b + C_EVENT_POP, 1);
            qtest_set_irq_in(q, "/machine/soc/timesync-intr",
                             "unnamed-gpio-in", 0, 0);
            qtest_writel(q, TS_ROUTER + MUXCNTL(cpts[i].hw_out[h]), 0);
            qtest_writel(q, b + C_CONTROL, 0);
        }
    }
    qtest_quit(q);
}

/*
 * /j784s4-integ/dcc-instances: S55A-30 (TRM 5.5.7, 5.2.2 Tables 5-11 and
 * 5-13) DCC0-9 at 0x00800000 + 0x4000 i (TRM Table 2-1) and MCU_DCC0-2
 * at 0x40100000 + 0x10000 i (Table 2-2; the appendix and Table 5-13 list
 * three, the 5.5.7 text says [1:0]) all answer with sheet 77's resets
 * (DCCGCTRL 5555h, DCCREV 40010300h), and they sit in the always-on
 * LPSC 0: with psc-gate=on and no other LPSC enabled they still answer.
 */
static void test_dcc_instances(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on");

    for (int i = 0; i < 13; i++) {
        uint64_t b = i < 10 ? 0x00800000ULL + 0x4000 * i :
                              0x40100000ULL + 0x10000 * (i - 10);

        g_test_message("%s%d", i < 10 ? "DCC" : "MCU_DCC",
                       i < 10 ? i : i - 10);
        g_assert_cmphex(qtest_readl(q, b + 0x00), ==, 0x5555);
        g_assert_cmphex(qtest_readl(q, b + 0x04), ==, 0x40010300);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-integ/dcc-instances", test_dcc_instances);
    qtest_add_func("/j784s4-integ/sync-chain", test_sync_chain);
    qtest_add_func("/j784s4-integ/tz-pins", test_tz_pins);
    qtest_add_func("/j784s4-integ/cpts-lines", test_cpts_lines);
    qtest_add_func("/j784s4-integ/lpsc-gate", test_lpsc_gate);
    qtest_add_func("/j784s4-integ/epwm-ecap-irq", test_epwm_ecap_irq);
    qtest_add_func("/j784s4-integ/cpsw-irq", test_cpsw_irq);
    return g_test_run();
}
