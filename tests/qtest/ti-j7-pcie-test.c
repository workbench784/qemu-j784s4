/*
 * QTest for the J784S4 PCIe subsystem step 1 (hw/pci-host/ti-j7-pcie.c):
 * LTSSM and LINKSTATUS with no device, the SERDES PLL access gate, the
 * CP_INTD aggregator and its pulse outputs, EOI; the CPTS and its lines.
 *
 * TI: TRM SPRUJ52E 12.2.3.3.1.3, 12.2.3.3.4.1, 12.2.3.3.10 (Table
 * 12-178), 12.2.3.3.14; workbook sheet 217_PCIE0; appendix sheets 1/2
 * (PCIEn CPTS lines); TI Linux pci-j721e.c (the sequence it uses).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS        "-machine j784s4-evm,offscope-alarm=off," \
                            "ctrlmmr-lock=off"

#define INTD(n)             (0x02900000ULL + 0x10000 * (n))
#define USER(n)             (0x02907000ULL + 0x10000 * (n))
#define CORE(n)             (0x0d000000ULL + 0x800000ULL * (n))

#define INTD_REVISION       0x000
#define INTD_ENABLE(k)      (0x100 + 4 * (k))
#define INTD_ENABLE_CLR(k)  (0x300 + 4 * (k))
#define INTD_STATUS(k)      (0x500 + 4 * (k))
#define INTD_STATUS_CLR_2   0x708
#define INTD_INTR_VECTOR    0xa80
#define LINK_DOWN           (1u << 10)      /* j784s4: J7200_LINK_DOWN */

#define USER_REVID          0x00
#define USER_CMD_STATUS     0x04
#define USER_RSTCMD         0x08
#define USER_INITCFG        0x0c
#define USER_LINKSTATUS     0x14
#define USER_EOI_VECTOR     0xc8

/* CPTS_CFG (sheet 217) */
#define CPTS(n)             (0x02906000ULL + 0x10000 * (n))
#define CPTS_IDVER          0x00
#define CPTS_CONTROL        0x04
#define CPTS_TS_PUSH        0x0c
#define CPTS_TS_LOAD_VAL    0x10
#define CPTS_INTSTAT_RAW    0x20
#define CPTS_INTSTAT_MASKED 0x24
#define CPTS_INT_ENABLE     0x28
#define CPTS_EVENT_POP      0x30
#define CPTS_EVENT_0        0x34
#define CPTS_EVENT_1        0x38
#define CPTS_TS_PPM_LOW     0x50
#define CPTS_GENF_COMP_LOW  0xe0
#define CPTS_GENF_COMP_HIGH 0xe4
#define CPTS_GENF_CONTROL   0xe8
#define CPTS_GENF_LENGTH    0xec
#define CPTS_EN             (1u << 0)
#define HW2_TS_PUSH_EN      (1u << 9)
#define TS_SYNC_SEL(b)      ((uint32_t)(b) << 28)
#define EV_TYPE(e1)         (((e1) >> 20) & 0xf)
#define EV_PORT(e1)         (((e1) >> 24) & 0x1f)
#define IRQ_CPTS            10              /* PCIE_CPTS_PEND, GIC 354 */

/* TIMESYNC_INTRTR0 (sheet 242): MUXCNTL_j at 4 + 4 j, INT_ENABLE bit 16 */
#define TSR_MUX(j)          (0x00a40000ULL + 4 + 4 * (j))
#define TSR_EN              (1u << 16)

#define RC_VENDOR_DEVICE    0x000
#define RC_CLASS            0x008
#define RC_BAR(k)           (0x010 + 4 * (k))
#define RC_IO_BASE_LIMIT    0x01c
#define RC_PREF_BASE_LIMIT  0x024
#define RC_PREF_BASE_UPPER  0x028
#define RC_PREF_LIMIT_UPPER 0x02c
#define RC_IO_UPPER         0x030
#define LM_PL_CONFIG_0      0x100000
#define LM_VENDOR_ID        0x100044
#define LM_RC_BAR_CFG       0x100300
#define LM_VIEW             0x200000        /* TI Linux CDNS_PCIE_RP_BASE */
/* RC_BAR_CONFIG_REG */
#define BAR0C(c)            ((uint32_t)(c) << 6)
#define BAR0A(a)            ((uint32_t)(a) << 0)
#define BAR1C(c)            ((uint32_t)(c) << 14)
#define BAR1A(a)            ((uint32_t)(a) << 9)
#define PME                 (1u << 17)
#define PMS                 (1u << 18)
#define PIE                 (1u << 19)
#define PIS                 (1u << 20)

/* SERDES (ti-j7-serdes10g-test.c) */
#define SERDES0             0x05060000ULL
#define SERDES1             0x05070000ULL
#define WIZ_SERDES_CTRL     0x404
#define WIZ_SERDES_RST      0x40c
#define WIZ_LANECTL(n)      (0x480 + 0x40 * (n))
#define PHY_RESET_N         (1u << 31)
#define PMA_CMN_CTRL1       0xe000
#define CTRL_MMR0           0x00100000ULL
#define SERDES_LN_CTRL(i)   (0x4080 + 4 * (i))

static void rmw(QTestState *qts, uint64_t a, uint32_t clr, uint32_t set)
{
    qtest_writel(qts, a, (qtest_readl(qts, a) & ~clr) | set);
}

/*
 * The SERDES for PCIe (TRM Table 12-196: SERDES1 lanes 0-1 IP1 PCIe0,
 * SERDES0 lanes 0-1 IP1 PCIe1): lane select, POR, PHY reset release,
 * PLL lock (as TI's Torrent driver and CSL do).
 */
static void serdes_pcie_up(QTestState *qts, uint64_t b, unsigned first_lane)
{
    rmw(qts, b + WIZ_SERDES_CTRL, 0, 1u << 31);
    rmw(qts, b + WIZ_SERDES_CTRL, 1u << 31, 0);
    for (int l = 0; l < 2; l++) {
        rmw(qts, CTRL_MMR0 + SERDES_LN_CTRL(first_lane + l), 3, 1);
    }
    rmw(qts, b + WIZ_SERDES_RST, PHY_RESET_N, 0);
    for (int l = 0; l < 2; l++) {
        rmw(qts, b + WIZ_LANECTL(l), 0xfu << 28, 0x8u << 28);
    }
    rmw(qts, b + WIZ_SERDES_RST, 0, PHY_RESET_N);
    g_assert_cmphex(qtest_readl(qts, b + PMA_CMN_CTRL1) & (1u << 22),
                    ==, 1u << 22);
}

static uint32_t pulses(QTestState *qts, unsigned n, const char *out)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/pcie%u", n);
    g_autofree char *prop = g_strdup_printf("pulse-count-%s", out);
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': %s, 'property': %s } }", path, prop);
    uint32_t v;

    g_assert(qdict_haskey(rsp, "return"));
    v = qdict_get_int(rsp, "return");
    qobject_unref(rsp);
    return v;
}

/*
 * The SERDES gate (12.2.3.3.1.3): the controller's registers answer only
 * once its SERDES PLL is locked; before, the access ends in an error (a
 * read returns 0 to qtest) and a write is lost. USER_CFG and INTD_CFG
 * are not gated.
 */
static void test_serdes_gate(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, CORE(0) + RC_VENDOR_DEVICE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_VENDOR_DEVICE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_REVID), ==, 0x68144100);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_REVISION), ==,
                    0x6690a200);

    /* SERDES0 lanes 0-1 IP1: PCIe1 only */
    serdes_pcie_up(qts, SERDES0, 0);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_VENDOR_DEVICE), ==,
                    0x010017cd);
    g_assert_cmphex(qtest_readl(qts, CORE(0) + RC_VENDOR_DEVICE), ==, 0);
    /* SERDES1 lanes 0-1 IP1: PCIe0 */
    serdes_pcie_up(qts, SERDES1, 4);
    g_assert_cmphex(qtest_readl(qts, CORE(0) + RC_VENDOR_DEVICE), ==,
                    0x010017cd);
    /* PHY reset again: the PLL is off, the gate closes */
    rmw(qts, SERDES1 + WIZ_SERDES_RST, PHY_RESET_N, 0);
    g_assert_cmphex(qtest_readl(qts, CORE(0) + RC_VENDOR_DEVICE), ==, 0);
    qtest_quit(qts);

    /* serdes-gate=off: the controller answers at once */
    qts = qtest_init(MACHINE_ARGS " -global ti-j7-pcie.serdes-gate=off");
    g_assert_cmphex(qtest_readl(qts, CORE(2) + RC_VENDOR_DEVICE), ==,
                    0x010017cd);
    qtest_quit(qts);
}

/*
 * The controller's straps (sheet 217 RC LINK_CAP MLW/MLS, LINK_CAP_2
 * SLSV: "hardwired" from LANE_COUNT_IN and PCIE_GENERATION_SEL) are
 * CTRL_MMR0 PCIEn_CTRL LANE_COUNT 9:8 and GENERATION_SEL 1:0 (sheet 76,
 * 0x00104070 + 4n, reset 2h), as TI Linux's j721e_pcie_set_lane_count()
 * and j721e_pcie_set_link_speed() write them: MLS = GENERATION_SEL + 1,
 * MLW 1, 2 or 4 lanes, SLSV one bit per speed up to the selected one;
 * the other fields keep the registers' resets. Every instance has its own.
 */
#define RC_LINK_CAP         0x0cc
#define RC_LINK_CAP_2       0x0ec
#define PCIE_CTRL(n)        (CTRL_MMR0 + 0x4070 + 4 * (n))

static void test_link_cap_straps(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
                                 " -global ti-j7-pcie.serdes-gate=off");

    for (int n = 0; n < 4; n++) {
        /* PCIEn_CTRL at reset: Gen3, one lane */
        g_assert_cmphex(qtest_readl(qts, PCIE_CTRL(n)), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, CORE(n) + RC_LINK_CAP), ==,
                        0x0061ac13);
        g_assert_cmphex(qtest_readl(qts, CORE(n) + RC_LINK_CAP_2), ==,
                        0x0180000e);
    }
    /* PCIe1: two lanes, Gen2 (Linux: num-lanes 2, max-link-speed 2) */
    qtest_writel(qts, PCIE_CTRL(1), 0x181);
    g_assert_cmphex(qtest_readl(qts, PCIE_CTRL(1)), ==, 0x181);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP), ==, 0x0061ac22);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP_2), ==,
                    0x01800006);
    g_assert_cmphex(qtest_readw(qts, CORE(1) + RC_LINK_CAP), ==, 0xac22);
    g_assert_cmphex(qtest_readb(qts, CORE(1) + RC_LINK_CAP + 2), ==, 0x61);
    g_assert_cmphex(qtest_readl(qts, CORE(0) + RC_LINK_CAP), ==, 0x0061ac13);
    /* four lanes (1xb) and strap 11b: the registers' resets */
    qtest_writel(qts, PCIE_CTRL(1), 0x283);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP), ==, 0x0061ac44);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP_2), ==,
                    0x0180001e);
    qtest_writel(qts, PCIE_CTRL(1), 0x300);         /* Gen1 */
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP), ==, 0x0061ac41);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP_2), ==,
                    0x01800002);
    /* the fields are read-only */
    qtest_writel(qts, CORE(1) + RC_LINK_CAP, 0);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_LINK_CAP) & 0x3ff, ==,
                    0x41);
    qtest_quit(qts);
}

/*
 * TI Linux's start (j721e_pcie_start_link(), cdns_pcie_host_wait_for_link())
 * with nothing on the link: LTSSM Detect.Quiet / Detect.Active, LINK_STATUS
 * 00b "No receivers detected", LM PL_CONFIG_0 LS 0.
 */
static void test_link_down(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t pl;

    serdes_pcie_up(qts, SERDES1, 4);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_CMD_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);
    /* training disabled: Detect.Quiet for ever */
    qtest_clock_step(qts, 13 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);

    qtest_writel(qts, USER(0) + USER_CMD_STATUS, 1);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_CMD_STATUS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);
    /* 12 ms Detect.Quiet, then Detect.Active (01h), no receiver */
    qtest_clock_step(qts, 12 * 1000 * 1000 + 5000);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==,
                    0x01000000);
    pl = qtest_readl(qts, CORE(0) + LM_PL_CONFIG_0);
    g_assert_cmphex(pl & 0x3f000001, ==, 0x01000000);
    /* LTD 1 (Root Port), NLC 10b: the sheet's reset (24h) */
    g_assert_cmphex(pl & 0xff, ==, 0x24);
    /* back to Detect.Quiet; the link never comes up */
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);
    for (int i = 0; i < 40; i++) {
        qtest_clock_step(qts, 997 * 1000);
        g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS) & 3,
                        ==, 0);
    }
    /* no PLL: no receiver detection either */
    rmw(qts, SERDES1 + WIZ_SERDES_RST, PHY_RESET_N, 0);
    for (int i = 0; i < 30; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);
    }
    rmw(qts, SERDES1 + WIZ_SERDES_RST, 0, PHY_RESET_N);
    /* training off again: Detect.Quiet */
    qtest_writel(qts, USER(0) + USER_CMD_STATUS, 0);
    for (int i = 0; i < 30; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);
    }
    /* RSTCMD INIT_HOT_RESET is R/W (bit 0 only); the link stays down */
    qtest_writel(qts, USER(0) + USER_RSTCMD, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_RSTCMD), ==, 1);
    qtest_writel(qts, USER(0) + USER_RSTCMD, 0);
    /* LINKSTATUS is read-only */
    qtest_writel(qts, USER(0) + USER_LINKSTATUS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_LINKSTATUS), ==, 0);
    /* the other user registers keep TI's resets (INITCFG 01C41FFDh) */
    g_assert_cmphex(qtest_readl(qts, USER(0) + USER_INITCFG), ==, 0x01c41ffd);
    qtest_quit(qts);
}

/* CP_INTD: one enable per word, set by ENABLE, cleared by ENABLE_CLR */
static void test_intd_enable(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t mask[3] = { 0x3f, 0x7ffffff, 0xfff };

    for (int k = 0; k < 3; k++) {
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_ENABLE(k)), ==, 0);
        qtest_writel(qts, INTD(0) + INTD_ENABLE(k), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_ENABLE(k)), ==,
                        mask[k]);
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_ENABLE_CLR(k)), ==,
                        mask[k]);
        /* a 0 written to the set word clears nothing */
        qtest_writel(qts, INTD(0) + INTD_ENABLE(k), 0);
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_ENABLE(k)), ==,
                        mask[k]);
        qtest_writel(qts, INTD(0) + INTD_ENABLE_CLR(k), 1);
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_ENABLE(k)), ==,
                        mask[k] & ~1u);
        qtest_writel(qts, INTD(0) + INTD_ENABLE_CLR(k), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_ENABLE_CLR(k)), ==,
                        0);
        /* status words 0/1 follow the controller's levels: none */
        g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_STATUS(k)), ==, 0);
    }
    /* the level status words are read-only */
    qtest_writel(qts, INTD(0) + INTD_STATUS(1), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_STATUS(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_INTR_VECTOR), ==, 0);
    /* the instances are separate */
    qtest_writel(qts, INTD(3) + INTD_ENABLE(2), LINK_DOWN);
    g_assert_cmphex(qtest_readl(qts, INTD(3) + INTD_ENABLE(2)), ==,
                    LINK_DOWN);
    g_assert_cmphex(qtest_readl(qts, INTD(2) + INTD_ENABLE(2)), ==, 0);
    qtest_quit(qts);
}

/*
 * SYS_2 (pulse signals, Table 12-183): STATUS latches, a write of 1 sets
 * it, STATUS_CLR clears; the aggregated output pulses when its enabled
 * status goes from none to some. TI Linux's link-down handler: read
 * STATUS_REG_SYS_2 bit 10, write it to STATUS_CLR_REG_SYS_2.
 */
static void test_intd_pulses(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const struct {
        uint32_t bit;
        const char *out;
    } sys2[] = {
        { 1u << 0, "dpa" }, { 1u << 5, "dpa" }, { 1u << 6, "error" },
        { 1u << 8, "error" }, { 1u << 9, "hot-reset" },
        { 1u << 10, "link-state" }, { 1u << 11, "ptm" },
    };

    /* not enabled: status latches, no pulse */
    qtest_writel(qts, INTD(0) + INTD_STATUS(2), LINK_DOWN);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_STATUS(2)), ==,
                    LINK_DOWN);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_STATUS_CLR_2), ==, 0);
    g_assert_cmpuint(pulses(qts, 0, "link-state"), ==, 0);
    /* j721e_pcie_config_link_irq(): enable over a pending status pulses */
    qtest_writel(qts, INTD(0) + INTD_ENABLE(2),
                 qtest_readl(qts, INTD(0) + INTD_ENABLE(2)) | LINK_DOWN);
    g_assert_cmpuint(pulses(qts, 0, "link-state"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_STATUS_CLR_2), ==,
                    LINK_DOWN);
    /* set again while pending: no second pulse */
    qtest_writel(qts, INTD(0) + INTD_STATUS(2), LINK_DOWN);
    g_assert_cmpuint(pulses(qts, 0, "link-state"), ==, 1);
    /* the handler's clear, then a new event pulses again */
    qtest_writel(qts, INTD(0) + INTD_STATUS_CLR_2, LINK_DOWN);
    g_assert_cmphex(qtest_readl(qts, INTD(0) + INTD_STATUS(2)), ==, 0);
    qtest_writel(qts, INTD(0) + INTD_STATUS(2), LINK_DOWN);
    g_assert_cmpuint(pulses(qts, 0, "link-state"), ==, 2);
    qtest_writel(qts, INTD(0) + INTD_STATUS_CLR_2, LINK_DOWN);
    /* PCIE1's output is its own */
    g_assert_cmpuint(pulses(qts, 1, "link-state"), ==, 0);

    /* every SYS_2 bit to its output (Table 12-183) */
    qtest_writel(qts, INTD(1) + INTD_ENABLE(2), 0xfff);
    for (int i = 0; i < ARRAY_SIZE(sys2); i++) {
        uint32_t before = pulses(qts, 1, sys2[i].out);

        qtest_writel(qts, INTD(1) + INTD_STATUS(2), sys2[i].bit);
        g_assert_cmpuint(pulses(qts, 1, sys2[i].out), ==, before + 1);
        qtest_writel(qts, INTD(1) + INTD_STATUS_CLR_2, sys2[i].bit);
    }
    /* two bits of one group: one pulse while either is pending */
    qtest_writel(qts, INTD(1) + INTD_STATUS(2), 1u << 6);
    qtest_writel(qts, INTD(1) + INTD_STATUS(2), 1u << 7);
    g_assert_cmpuint(pulses(qts, 1, "error"), ==, 3);
    qtest_writel(qts, INTD(1) + INTD_STATUS_CLR_2, 1u << 6);
    qtest_writel(qts, INTD(1) + INTD_STATUS(2), 1u << 8);
    g_assert_cmpuint(pulses(qts, 1, "error"), ==, 3);
    qtest_writel(qts, INTD(1) + INTD_STATUS_CLR_2, 0xfff);
    g_assert_cmphex(qtest_readl(qts, INTD(1) + INTD_STATUS(2)), ==, 0);
    /* reserved bits do not set */
    qtest_writel(qts, INTD(1) + INTD_STATUS(2), 0xfffff000);
    g_assert_cmphex(qtest_readl(qts, INTD(1) + INTD_STATUS(2)), ==, 0);

    /* EOI 0-3 re-trigger a level group only while one is asserted: none */
    qtest_writel(qts, INTD(1) + INTD_ENABLE(0), 0x3f);
    qtest_writel(qts, INTD(1) + INTD_ENABLE(1), 0x7ffffff);
    for (int v = 0; v < 4; v++) {
        qtest_writel(qts, USER(1) + USER_EOI_VECTOR, v);
        g_assert_cmphex(qtest_readl(qts, USER(1) + USER_EOI_VECTOR), ==, v);
    }
    g_assert_cmpuint(pulses(qts, 1, "downstream"), ==, 0);
    g_assert_cmpuint(pulses(qts, 1, "flr"), ==, 0);
    g_assert_cmpuint(pulses(qts, 1, "legacy"), ==, 0);
    g_assert_cmpuint(pulses(qts, 1, "pwr-state"), ==, 0);
    /* EOI has no effect on the pulse group SYS_2 */
    qtest_writel(qts, INTD(1) + INTD_STATUS(2), LINK_DOWN);
    g_assert_cmpuint(pulses(qts, 1, "link-state"), ==, 2);
    for (int v = 0; v < 256; v += 17) {
        qtest_writel(qts, USER(1) + USER_EOI_VECTOR, v);
    }
    g_assert_cmpuint(pulses(qts, 1, "link-state"), ==, 2);

    /* system reset: enables and status back to 0 */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, INTD(1) + INTD_ENABLE(2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD(1) + INTD_STATUS(2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, USER(1) + USER_EOI_VECTOR), ==, 0);
    qtest_quit(qts);
}

/* one event from the PCIe CPTS FIFO: EVENT_1 returned, EVENT_0 in *ts */
static uint32_t cpts_pop(QTestState *qts, unsigned n, uint32_t *ts)
{
    uint32_t e1 = qtest_readl(qts, CPTS(n) + CPTS_EVENT_1);

    *ts = qtest_readl(qts, CPTS(n) + CPTS_EVENT_0);
    qtest_writel(qts, CPTS(n) + CPTS_EVENT_POP, 1);
    return e1;
}

/*
 * The CPTS (12.2.3.3.10, sheet 217 CPTS_CFG): TI's IDVER and CONTROL
 * resets in all four instances, the counter at RCLK (250 MHz), TS_PUSH
 * events, the FIFO, INTSTAT and PCIE_CPTS_PEND, register widths.
 */
static void test_cpts(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t t0, t1, e1;

    qtest_irq_intercept_out_named(qts, "/machine/soc/pcie0", "sysbus-irq");
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, CPTS(n) + CPTS_IDVER), ==,
                        0x4e8a010b);
        g_assert_cmphex(qtest_readl(qts, CPTS(n) + CPTS_CONTROL), ==, 4);
        g_assert_cmphex(qtest_readl(qts, CPTS(n) + CPTS_INTSTAT_RAW), ==, 0);
    }
    /* IDVER is read-only; narrower reads see the register's bytes */
    qtest_writel(qts, CPTS(0) + CPTS_IDVER, 0);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_IDVER), ==, 0x4e8a010b);
    g_assert_cmphex(qtest_readb(qts, CPTS(0) + CPTS_IDVER), ==, 0x0b);
    g_assert_cmphex(qtest_readw(qts, CPTS(0) + CPTS_IDVER + 2), ==, 0x4e8a);

    /* CPTS_EN 0: a push makes no event */
    qtest_writel(qts, CPTS(0) + CPTS_INT_ENABLE, 1);
    qtest_writel(qts, CPTS(0) + CPTS_TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INTSTAT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, IRQ_CPTS));

    /* CPTS_EN: two pushes 1 ms apart are 250 000 RCLK ticks apart */
    qtest_writel(qts, CPTS(0) + CPTS_CONTROL, 4 | CPTS_EN);
    qtest_writel(qts, CPTS(0) + CPTS_TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INTSTAT_RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INTSTAT_MASKED), ==, 1);
    g_assert_true(qtest_get_irq(qts, IRQ_CPTS));
    qtest_clock_step(qts, 1000 * 1000);
    qtest_writel(qts, CPTS(0) + CPTS_TS_PUSH, 1);
    e1 = cpts_pop(qts, 0, &t0);
    g_assert_cmpuint(EV_TYPE(e1), ==, 0);                /* TS_PUSH */
    g_assert_true(qtest_get_irq(qts, IRQ_CPTS));         /* one left */
    e1 = cpts_pop(qts, 0, &t1);
    g_assert_cmpuint(EV_TYPE(e1), ==, 0);
    g_assert_cmpuint(t1 - t0, ==, 250000);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INTSTAT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, IRQ_CPTS));
    /* INT_ENABLE 0: the raw status only */
    qtest_writel(qts, CPTS(0) + CPTS_INT_ENABLE, 0);
    qtest_writel(qts, CPTS(0) + CPTS_TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INTSTAT_RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INTSTAT_MASKED), ==, 0);
    g_assert_false(qtest_get_irq(qts, IRQ_CPTS));
    cpts_pop(qts, 0, &t0);
    /* the other instances are separate */
    g_assert_cmphex(qtest_readl(qts, CPTS(1) + CPTS_INTSTAT_RAW), ==, 0);

    /* a byte write is dropped; 64-bit accesses are two 32-bit ones */
    qtest_writeb(qts, CPTS(0) + CPTS_INT_ENABLE, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_INT_ENABLE), ==, 0);
    qtest_writeq(qts, CPTS(0) + CPTS_TS_PPM_LOW, 0x0000000500000003ULL);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_TS_PPM_LOW), ==, 3);
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_TS_PPM_LOW + 4), ==, 5);
    g_assert_cmphex(qtest_readq(qts, CPTS(0) + CPTS_TS_PPM_LOW), ==,
                    0x0000000500000003ULL);
    qtest_writeq(qts, CPTS(0) + CPTS_TS_PPM_LOW, 0);
    g_assert_cmphex(qtest_readq(qts, CPTS(0) + CPTS_TS_LOAD_VAL), ==, 0);

    /* system reset: CONTROL back to 4h, the FIFO empty */
    qtest_writel(qts, CPTS(2) + CPTS_CONTROL, 4 | CPTS_EN);
    qtest_writel(qts, CPTS(2) + CPTS_TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(qts, CPTS(2) + CPTS_INTSTAT_RAW), ==, 1);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, CPTS(0) + CPTS_CONTROL), ==, 4);
    g_assert_cmphex(qtest_readl(qts, CPTS(2) + CPTS_CONTROL), ==, 4);
    g_assert_cmphex(qtest_readl(qts, CPTS(2) + CPTS_INTSTAT_RAW), ==, 0);
    qtest_quit(qts);
}

/*
 * The CPTS lines through TIMESYNC_INTRTR0 (appendix): PCIEn GENF0 -> IN
 * 10 + n, SYNC -> IN 32 + n, OUT 20 + n -> PCIEn HW2_TS_PUSH. Routed back
 * to the CPTS itself, each makes HW2 events (type 3, port 2).
 */
static void test_cpts_lines(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t now, e1, ts;
    unsigned events = 0;

    for (unsigned n = 1; n < 4; n += 2) {
        uint64_t c = CPTS(n);

        qtest_writel(qts, c + CPTS_CONTROL, 4 | CPTS_EN | HW2_TS_PUSH_EN);
        qtest_writel(qts, c + CPTS_TS_PUSH, 1);
        cpts_pop(qts, n, &now);
        /* GENF0: 10 us cycles from 10 us ahead (length 0 while set up) */
        qtest_writel(qts, c + CPTS_GENF_LENGTH, 0);
        qtest_writel(qts, c + CPTS_GENF_COMP_HIGH, 0);
        qtest_writel(qts, c + CPTS_GENF_COMP_LOW, now + 2500);
        qtest_writel(qts, c + CPTS_GENF_CONTROL, 0);
        qtest_writel(qts, c + CPTS_GENF_LENGTH, 2500);
        /* not routed: no HW2 event */
        qtest_clock_step(qts, 50 * 1000);
        g_assert_cmphex(qtest_readl(qts, c + CPTS_INTSTAT_RAW), ==, 0);
        /* OUT 20 + n = IN 10 + n (GENF0) */
        qtest_writel(qts, TSR_MUX(20 + n), TSR_EN | (10 + n));
        qtest_clock_step(qts, 50 * 1000);
        events = 0;
        while (qtest_readl(qts, c + CPTS_INTSTAT_RAW)) {
            e1 = cpts_pop(qts, n, &ts);
            g_assert_cmpuint(EV_TYPE(e1), ==, 3);
            g_assert_cmpuint(EV_PORT(e1), ==, 2);
            events++;
        }
        /* edges at +60 .. +100 us, and one at the switch if GENF0 is high */
        g_assert_cmpuint(events, >=, 4);
        g_assert_cmpuint(events, <=, 7);
        /* another instance's HW2 saw nothing */
        g_assert_cmphex(qtest_readl(qts, CPTS(n - 1) + CPTS_INTSTAT_RAW), ==,
                        0);

        /* OUT 20 + n = IN 32 + n (SYNC: TS_SYNC_SEL 1, counter bit 17) */
        qtest_writel(qts, c + CPTS_GENF_LENGTH, 0);
        qtest_writel(qts, c + CPTS_CONTROL,
                     TS_SYNC_SEL(1) | 4 | CPTS_EN | HW2_TS_PUSH_EN);
        qtest_writel(qts, TSR_MUX(20 + n), TSR_EN | (32 + n));
        while (qtest_readl(qts, c + CPTS_INTSTAT_RAW)) {
            cpts_pop(qts, n, &ts);
        }
        /* bit 17 rises every 262144 ticks (1.048576 ms at 250 MHz) */
        qtest_clock_step(qts, 5 * 1000 * 1000);
        events = 0;
        while (qtest_readl(qts, c + CPTS_INTSTAT_RAW)) {
            e1 = cpts_pop(qts, n, &ts);
            g_assert_cmpuint(EV_TYPE(e1), ==, 3);
            g_assert_cmpuint(EV_PORT(e1), ==, 2);
            /* TRM 11.1.2.7: TS_SYNC two RCLK after the count */
            g_assert_cmphex(ts & 0x3ffff, ==, 0x20002);
            events++;
        }
        g_assert_cmpuint(events, >=, 4);
        g_assert_cmpuint(events, <=, 5);
        qtest_writel(qts, TSR_MUX(20 + n), 0);
    }
    qtest_quit(qts);
}

/*
 * The Root Port's header words that LM registers shape (sheet 217 RC_I_RC,
 * LM VENDOR_ID_REG, RC_BAR_CONFIG_REG), in TI Linux's order
 * (cdns_pcie_host_init_root_port()) and as the PCI core sizes them.
 */
static void test_rc_header(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
                                 " -global ti-j7-pcie.serdes-gate=off");
    uint64_t c = CORE(0);

    /* resets */
    g_assert_cmphex(qtest_readl(qts, c + LM_VENDOR_ID), ==, 0x17cd17cd);
    g_assert_cmphex(qtest_readl(qts, c + LM_RC_BAR_CFG), ==, 0x2914);
    g_assert_cmphex(qtest_readl(qts, c + RC_VENDOR_DEVICE), ==, 0x010017cd);
    g_assert_cmphex(qtest_readl(qts, c + RC_CLASS), ==, 0);
    for (int k = 0; k < 2; k++) {
        g_assert_cmphex(qtest_readl(qts, c + RC_BAR(k)), ==, 0);
    }
    for (uint64_t o = RC_IO_BASE_LIMIT; o <= RC_IO_UPPER; o += 4) {
        g_assert_cmphex(qtest_readl(qts, c + o), ==, 0);
    }

    /* reset BAR config: BAR0 32-bit memory, 4 MB; BAR1 disabled */
    qtest_writel(qts, c + RC_BAR(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(0)), ==, 0xffc00000);
    qtest_writel(qts, c + RC_BAR(1), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(1)), ==, 0);
    /* BAR0 64-bit prefetchable 8 GB: BAR1 is its upper half */
    qtest_writel(qts, c + LM_RC_BAR_CFG, BAR0C(7) | BAR0A(0x1f));
    qtest_writel(qts, c + RC_BAR(0), 0xffffffff);
    qtest_writel(qts, c + RC_BAR(1), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(0)), ==, 0x0000000c);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(1)), ==, 0xfffffffe);
    g_assert_cmphex(qtest_readq(qts, c + RC_BAR(0)), ==,
                    0xfffffffe0000000cULL);
    /* BAR0 I/O 64 B, BAR1 32-bit prefetchable 1 MB */
    qtest_writel(qts, c + LM_RC_BAR_CFG,
                 BAR0C(1) | BAR0A(4) | BAR1C(5) | BAR1A(0x12));
    qtest_writel(qts, c + RC_BAR(0), 0xffffffff);
    qtest_writel(qts, c + RC_BAR(1), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(0)), ==, 0xffffffc1);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(1)), ==, 0xfff00008);
    /* the BAR bytes as a byte write and read */
    qtest_writeb(qts, c + RC_BAR(1) + 3, 0x12);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(1)), ==, 0x12f00008);
    g_assert_cmphex(qtest_readb(qts, c + RC_BAR(1) + 3), ==, 0x12);

    /* Linux: both BARs off, prefetchable 64-bit and I/O 32-bit windows */
    qtest_writel(qts, c + LM_RC_BAR_CFG, PME | PMS | PIE | PIS);
    g_assert_cmphex(qtest_readl(qts, c + LM_RC_BAR_CFG), ==,
                    PME | PMS | PIE | PIS);
    qtest_writel(qts, c + LM_RC_BAR_CFG, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + LM_RC_BAR_CFG), ==, 0x801fffff);
    qtest_writel(qts, c + LM_RC_BAR_CFG, PME | PMS | PIE | PIS);
    for (int k = 0; k < 2; k++) {
        qtest_writel(qts, c + RC_BAR(k), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, c + RC_BAR(k)), ==, 0);
    }
    /* pci_read_bridge_windows(): I/O, then prefetchable, then upper */
    qtest_writew(qts, c + RC_IO_BASE_LIMIT, 0xe0f0);
    g_assert_cmphex(qtest_readw(qts, c + RC_IO_BASE_LIMIT), ==, 0xe1f1);
    qtest_writel(qts, c + RC_IO_UPPER, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_UPPER), ==, 0xffffffff);
    qtest_writel(qts, c + RC_PREF_BASE_LIMIT, 0xffe0fff0);
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_BASE_LIMIT), ==,
                    0xffe1fff1);
    qtest_writel(qts, c + RC_PREF_BASE_LIMIT, 0);
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_BASE_LIMIT), ==,
                    0x00010001);
    qtest_writel(qts, c + RC_PREF_BASE_UPPER, 0xffffffff);
    qtest_writel(qts, c + RC_PREF_LIMIT_UPPER, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_BASE_UPPER), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_LIMIT_UPPER), ==,
                    0x12345678);
    /* 32-bit windows: the upper words read 0 and do not take writes */
    qtest_writel(qts, c + LM_RC_BAR_CFG, PME | PIE);
    /* prefetchable 32-bit: the stored 0 base/limit, type nibbles 0 */
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_BASE_LIMIT), ==, 0);
    /* I/O 16-bit: IOBS1/2 read 0 */
    g_assert_cmphex(qtest_readw(qts, c + RC_IO_BASE_LIMIT), ==, 0xe0f0);
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_BASE_UPPER), ==, 0);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_UPPER), ==, 0);
    qtest_writel(qts, c + RC_IO_UPPER, 0x5);
    /* windows off: hardwired 0, writes lost */
    qtest_writel(qts, c + LM_RC_BAR_CFG, 0);
    qtest_writel(qts, c + RC_PREF_BASE_LIMIT, 0xfff0fff0);
    qtest_writew(qts, c + RC_IO_BASE_LIMIT, 0xf0f0);
    g_assert_cmphex(qtest_readl(qts, c + RC_PREF_BASE_LIMIT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_BASE_LIMIT), ==, 0);
    qtest_writel(qts, c + LM_RC_BAR_CFG, PME | PMS | PIE | PIS);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_UPPER), ==, 0xffffffff);
    g_assert_cmphex(qtest_readw(qts, c + RC_IO_BASE_LIMIT), ==, 0xe1f1);

    /* the secondary status bits: forced through the LM view, W1TC */
    qtest_writel(qts, c + LM_VIEW + RC_IO_BASE_LIMIT, 0xff00e0f0);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_BASE_LIMIT), ==, 0xf900e1f1);
    qtest_writel(qts, c + RC_IO_BASE_LIMIT, 0x8000e0f0);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_BASE_LIMIT), ==, 0x7900e1f1);
    qtest_writeb(qts, c + RC_IO_BASE_LIMIT + 3, 0xff);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_BASE_LIMIT), ==, 0x0000e1f1);

    /* the IDs: LM VENDOR_ID_REG gives VID; DID only via the LM view */
    qtest_writel(qts, c + LM_VENDOR_ID, 0x104c104c);
    g_assert_cmphex(qtest_readl(qts, c + LM_VENDOR_ID), ==, 0x104c104c);
    g_assert_cmphex(qtest_readl(qts, c + RC_VENDOR_DEVICE), ==, 0x0100104c);
    qtest_writel(qts, c + RC_VENDOR_DEVICE, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_VENDOR_DEVICE), ==, 0x0100104c);
    qtest_writew(qts, c + LM_VIEW + RC_VENDOR_DEVICE + 2, 0xb012);
    qtest_writew(qts, c + LM_VIEW + RC_VENDOR_DEVICE, 0x1234);
    g_assert_cmphex(qtest_readl(qts, c + RC_VENDOR_DEVICE), ==, 0xb012104c);
    g_assert_cmphex(qtest_readw(qts, c + RC_VENDOR_DEVICE + 2), ==, 0xb012);
    g_assert_cmphex(qtest_readl(qts, c + LM_VIEW + RC_VENDOR_DEVICE), ==,
                    0xb012104c);
    /* the class code: read-only, written through the LM view (Linux) */
    qtest_writel(qts, c + RC_CLASS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, c + RC_CLASS), ==, 0);
    qtest_writeb(qts, c + LM_VIEW + RC_CLASS, 0);
    qtest_writeb(qts, c + LM_VIEW + RC_CLASS + 1, 0);
    qtest_writew(qts, c + LM_VIEW + RC_CLASS + 2, 0x0604);
    g_assert_cmphex(qtest_readl(qts, c + RC_CLASS), ==, 0x06040000);
    g_assert_cmphex(qtest_readw(qts, c + RC_CLASS + 2), ==, 0x0604);
    /* the other instances keep their own */
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_VENDOR_DEVICE), ==,
                    0x010017cd);
    g_assert_cmphex(qtest_readl(qts, CORE(1) + RC_CLASS), ==, 0);

    /* system reset: TI's values again */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, c + LM_VENDOR_ID), ==, 0x17cd17cd);
    g_assert_cmphex(qtest_readl(qts, c + LM_RC_BAR_CFG), ==, 0x2914);
    g_assert_cmphex(qtest_readl(qts, c + RC_VENDOR_DEVICE), ==, 0x010017cd);
    g_assert_cmphex(qtest_readl(qts, c + RC_CLASS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, c + RC_BAR(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, c + RC_IO_BASE_LIMIT), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-j7-pcie/serdes-gate", test_serdes_gate);
    qtest_add_func("/ti-j7-pcie/link-cap-straps", test_link_cap_straps);
    qtest_add_func("/ti-j7-pcie/link-down", test_link_down);
    qtest_add_func("/ti-j7-pcie/intd-enable", test_intd_enable);
    qtest_add_func("/ti-j7-pcie/intd-pulses", test_intd_pulses);
    qtest_add_func("/ti-j7-pcie/cpts", test_cpts);
    qtest_add_func("/ti-j7-pcie/cpts-lines", test_cpts_lines);
    qtest_add_func("/ti-j7-pcie/rc-header", test_rc_header);
    return g_test_run();
}
