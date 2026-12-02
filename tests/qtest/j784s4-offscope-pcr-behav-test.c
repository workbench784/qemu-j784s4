/*
 * QTest: power, clock and reset of out-of-scope J784S4 blocks (eQEP,
 * DPHY_TX, the debug modules) through TI's PSC sequence
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * For the blocks the project keeps to their overall controls (power,
 * clock, reset; the rest n.a.), one case per behaviour TI
 * documents. Expectations from TI's documents only:
 *  - LPSCs and power domains: TRM SPRUJ52E 5.2.2 Tables 5-11 (PSC0,
 *    0x00400000) and 5-13 (WKUP_PSC0, 0x42000000); the PSC registers
 *    (MDCTL_j 0xA00 + 4j, MDSTAT_j 0x800 + 4j, PDCTL_j 0x300 + 4j,
 *    PDSTAT_j 0x200 + 4j, their fields and resets) from workbook
 *    J784S4_Registers_Public_20250808 sheet 221_PSC0 / 222_WKUP_PSC0;
 *    the sequence (PDCTL.NEXT, MDCTL.NEXT, PTCMD GO) as TI U-Boot's
 *    ti-power-domain.c drives it;
 *  - module resets: EQEP_RST (TRM Table 12-357), EPWM_RST (12-320),
 *    ECAP_RST (12-304), all three on LPSC_PER_motor 6; DPHY_TX_RST
 *    (12.8.1.2 Table 12-482) on LPSC_TX_DPHY 57 (DPHY_TX0) and 117
 *    (DPHY_TX1);
 *  - register resets from the workbook sheets 114_EQEP0, 113_EPWM0,
 *    103_ECAP0, 99_DPHY_TX0 and 239_STM0;
 *  - the debug modules (STM0, DEBUGSS_WRAP0, DEBUGSUSPENDRTR0 on
 *    LPSC_main_debug 13; WKUP LPSC_mcu_debug 7, LPSC_debug2dmsc 2) are
 *    not powered by default: TRM 13.3.12.
 * What a module in SwRstDisable or SyncReset keeps is TI's module reset:
 * its registers return to their workbook resets; in Disable the module is
 * out of reset (MDSTAT.MRSTZ) and keeps them. An access to a module whose
 * LPSC is off reads 0 only with the machine's psc-gate=on, a model choice
 * (HW-VERIFY(psc) in hw/arm/ti-j784s4-psc-gate.c).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define PSC0            0x00400000ULL
#define WKUP_PSC0       0x42000000ULL
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124
#define PSC_PDSTAT(d)   (0x200 + 4 * (d))
#define PSC_PDCTL(d)    (0x300 + 4 * (d))
#define PSC_MDSTAT(m)   (0x800 + 4 * (m))
#define PSC_MDCTL(m)    (0xa00 + 4 * (m))

/* sheet 221 MDSTAT_j / MDCTL_j / PDSTAT_j / PDCTL_j fields */
#define MDSTAT_EMUIHB   (1u << 17)
#define MDSTAT_EMURST   (1u << 16)
#define MDSTAT_MCKOUT   (1u << 12)
#define MDSTAT_MRSTZ    (1u << 10)
#define MDCTL_EMUIHBIE  (1u << 10)
#define MDCTL_EMURSTIE  (1u << 9)
#define PDSTAT_EMUIHB   (1u << 11)
#define PDCTL_EMUIHBIE  (1u << 9)

#define ST_SWRSTDISABLE 0
#define ST_SYNCRESET    1
#define ST_DISABLE      2
#define ST_ENABLE       3

/* PD @pd on, LPSC @lpsc to @next, GO; MDSTAT.STATE must follow */
static void psc_set(QTestState *q, uint64_t psc, int pd, int lpsc,
                    uint32_t next)
{
    uint32_t v = qtest_readl(q, psc + PSC_MDCTL(lpsc));

    qtest_writel(q, psc + PSC_PDCTL(pd),
                 qtest_readl(q, psc + PSC_PDCTL(pd)) | 1);
    qtest_writel(q, psc + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(q, psc + (pd < 32 ? PSC_PTCMD : PSC_PTCMD_H),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(q, psc + PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

/*
 * /j784s4-offscope-pcr/motor-lpsc-reset: LPSC_PER_motor 6
 * (PD 0) is the module reset of EQEP0-2, and of EPWM0-5 and ECAP0-2 with
 * them: SwRstDisable and SyncReset return every register to sheet 114's
 * reset (0h), EPWM TBCTL to 83h (sheet 113), ECAP ECCTL to 60000h (sheet
 * 103); Disable keeps what was written. CTRL_MMR0 EPWM0_CTRL (sheet 76,
 * 0x00104140) is no part of the LPSC: its TB_CLKEN (bit 0) still enables
 * EPWM0's time base after the reset (TBCNT counts in up mode).
 */
#define MOTOR_LPSC      6
#define EQEP(n)         (0x03200000ULL + 0x10000 * (n))
#define EQEP_QPOSINIT   0x04    /* R/W, reset 0h */
#define EQEP_QPOSMAX    0x08    /* R/W, reset 0h */
#define EQEP_QUPRD      0x20    /* R/W, reset 0h */
#define EPWM0           0x03000000ULL
#define EPWM_TBCTL      0x00    /* 16 bits, reset 83h */
#define EPWM_TBCNT      0x08
#define EPWM_TBPRD      0x0a
#define EPWM0_CTRL      0x00104140ULL       /* CTRL_MMR0, TB_CLKEN bit 0 */
#define ECAP0           0x03100000ULL
#define ECAP_ECCTL      0x28    /* reset 60000h; bit 0 CAP1POL R/W */

static void test_motor_lpsc_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    psc_set(q, PSC0, 0, MOTOR_LPSC, ST_ENABLE);
    for (uint32_t st = ST_SWRSTDISABLE; st <= ST_DISABLE; st++) {
        bool reset = st != ST_DISABLE;

        g_test_message("LPSC 6 through state %u", st);
        for (int n = 0; n < 3; n++) {
            qtest_writel(q, EQEP(n) + EQEP_QPOSINIT, 0x12345678 + n);
            qtest_writel(q, EQEP(n) + EQEP_QPOSMAX, 0xfedcba98);
            qtest_writel(q, EQEP(n) + EQEP_QUPRD, 0x00c0ffee);
            g_assert_cmphex(qtest_readl(q, EQEP(n) + EQEP_QPOSINIT), ==,
                            0x12345678 + n);
        }
        qtest_writew(q, EPWM0 + EPWM_TBCTL, 0x0003);
        g_assert_cmphex(qtest_readw(q, EPWM0 + EPWM_TBCTL), ==, 0x0003);
        qtest_writel(q, ECAP0 + ECAP_ECCTL, 0x60001);
        g_assert_cmphex(qtest_readl(q, ECAP0 + ECAP_ECCTL), ==, 0x60001);

        psc_set(q, PSC0, 0, MOTOR_LPSC, st);
        g_assert_cmphex(qtest_readl(q, PSC0 + PSC_MDSTAT(MOTOR_LPSC)) &
                        MDSTAT_MRSTZ, ==, reset ? 0 : MDSTAT_MRSTZ);
        psc_set(q, PSC0, 0, MOTOR_LPSC, ST_ENABLE);

        for (int n = 0; n < 3; n++) {
            g_assert_cmphex(qtest_readl(q, EQEP(n) + EQEP_QPOSINIT), ==,
                            reset ? 0 : 0x12345678 + n);
            g_assert_cmphex(qtest_readl(q, EQEP(n) + EQEP_QPOSMAX), ==,
                            reset ? 0 : 0xfedcba98);
            g_assert_cmphex(qtest_readl(q, EQEP(n) + EQEP_QUPRD), ==,
                            reset ? 0 : 0x00c0ffee);
        }
        g_assert_cmphex(qtest_readw(q, EPWM0 + EPWM_TBCTL), ==,
                        reset ? 0x83 : 0x0003);
        g_assert_cmphex(qtest_readl(q, ECAP0 + ECAP_ECCTL), ==,
                        reset ? 0x60000 : 0x60001);
    }

    /* TB_CLKEN set, LPSC 6 reset: the time base still runs */
    qtest_writel(q, EPWM0_CTRL, 1);
    psc_set(q, PSC0, 0, MOTOR_LPSC, ST_SWRSTDISABLE);
    psc_set(q, PSC0, 0, MOTOR_LPSC, ST_ENABLE);
    g_assert_cmphex(qtest_readl(q, EPWM0_CTRL) & 1, ==, 1);
    g_assert_cmphex(qtest_readw(q, EPWM0 + EPWM_TBCTL), ==, 0x83);
    qtest_writew(q, EPWM0 + EPWM_TBCTL, 0x000b);    /* PRDLD, stopped */
    qtest_writew(q, EPWM0 + EPWM_TBPRD, 0xffff);
    qtest_writew(q, EPWM0 + EPWM_TBCTL, 0x0008);    /* up-count */
    qtest_clock_step(q, 10000);
    g_assert_cmpuint(qtest_readw(q, EPWM0 + EPWM_TBCNT), >, 0);
    qtest_quit(q);
}

/*
 * /j784s4-offscope-pcr/dphy-tx-lpsc-reset (trm-12.8-dphy-tx 12.8-14):
 * DPHY_TX_RST is the module reset of LPSC_TX_DPHY 57 (DPHY_TX0, PD_DSS 2)
 * and LPSC 117 (DPHY_TX1, PD_DSI_1 36). A running PHY (PLL locked, CMN
 * ready) taken through SwRstDisable or SyncReset reads sheet 99's resets
 * again: WIZ PLL_CTRL 10FF0101h (PLL_LOCK 0), STATUS O_CMN_READY 0,
 * DIAG_TEST 0h; Disable keeps DIAG_TEST; the other PHY is untouched.
 */
#define DPHY_TX(n)      (0x04480000ULL + 0x1000 * (n))
#define DPHY_CMN_SSM    0x020
#define DPHY_CMN_PWM    0x040
#define DPHY_BAND_CFG   0xb00
#define WIZ_PLL_CTRL    0xf04   /* reset 10FF0101h; 31 PLL_LOCK */
#define WIZ_STATUS      0xf08   /* 31 O_CMN_READY, reset 0 */
#define WIZ_RST_CTRL    0xf0c
#define WIZ_PSM_FREQ    0xf10
#define WIZ_DIAG_TEST   0xffc   /* R/W, reset 0h */
#define PLL_LOCK        0x80000000u
#define CMN_READY       0x80000000u

/*
 * TI Linux cdns-dphy.c's power-up (as tests/qtest/j784s4-dsi-test.c
 * dphy_power_on): PSM divider, PLL dividers (IPDIV 2, OPDIV 2, FBDIV
 * 0x1b8 from a 19.2 MHz reference), lane reset released, band, SSM_EN |
 * TX_MODE_EN; 20 us calibration plus the lock time.
 */
static void dphy_power_on(QTestState *q, uint64_t dphy)
{
    qtest_writel(q, dphy + WIZ_PSM_FREQ, 19);
    qtest_writel(q, dphy + DPHY_CMN_PWM,
                 qtest_readl(q, dphy + DPHY_CMN_PWM) | 6 | (0x101 << 10) |
                 (8 << 20));
    qtest_writel(q, dphy + WIZ_PLL_CTRL, 2 | (2 << 8) | (0x1b8 << 16));
    qtest_writel(q, dphy + WIZ_RST_CTRL, 0x80000000u);
    qtest_writel(q, dphy + DPHY_BAND_CFG, 7 | (7 << 5));
    qtest_writel(q, dphy + DPHY_CMN_SSM,
                 (qtest_readl(q, dphy + DPHY_CMN_SSM) & 0x1fe) | 1 | (1 << 9));
    qtest_clock_step(q, 20000 + 10000);
}

static void test_dphy_tx_lpsc_reset(void)
{
    static const struct {
        int pd, lpsc;
    } lp[2] = { { 2, 57 }, { 36, 117 } };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int n = 0; n < 2; n++) {
        psc_set(q, PSC0, lp[n].pd, lp[n].lpsc, ST_ENABLE);
    }
    for (int n = 0; n < 2; n++) {
        for (uint32_t st = ST_SWRSTDISABLE; st <= ST_DISABLE; st++) {
            bool reset = st != ST_DISABLE;

            g_test_message("DPHY_TX%d, LPSC %d through state %u", n,
                           lp[n].lpsc, st);
            dphy_power_on(q, DPHY_TX(n));
            g_assert_true(qtest_readl(q, DPHY_TX(n) + WIZ_PLL_CTRL) &
                          PLL_LOCK);
            g_assert_true(qtest_readl(q, DPHY_TX(n) + WIZ_STATUS) &
                          CMN_READY);
            qtest_writel(q, DPHY_TX(n) + WIZ_DIAG_TEST, 0xa5c3e1f0);
            qtest_writel(q, DPHY_TX(1 - n) + WIZ_DIAG_TEST, 0x5a3c1e0f);

            psc_set(q, PSC0, lp[n].pd, lp[n].lpsc, st);
            psc_set(q, PSC0, lp[n].pd, lp[n].lpsc, ST_ENABLE);

            g_assert_cmphex(qtest_readl(q, DPHY_TX(n) + WIZ_DIAG_TEST), ==,
                            reset ? 0 : 0xa5c3e1f0);
            if (reset) {
                g_assert_cmphex(qtest_readl(q, DPHY_TX(n) + WIZ_PLL_CTRL),
                                ==, 0x10ff0101);
                g_assert_cmphex(qtest_readl(q, DPHY_TX(n) + WIZ_STATUS) &
                                CMN_READY, ==, 0);
                /* and it stays down: nothing restarts it */
                qtest_clock_step(q, 100000);
                g_assert_false(qtest_readl(q, DPHY_TX(n) + WIZ_PLL_CTRL) &
                               PLL_LOCK);
            }
            /* the other PHY's LPSC did not move */
            g_assert_cmphex(qtest_readl(q, DPHY_TX(1 - n) + WIZ_DIAG_TEST),
                            ==, 0x5a3c1e0f);
        }
    }
    qtest_quit(q);
}

/*
 * /j784s4-offscope-pcr/debug-lpsc: the debug modules are
 * not powered by default (TRM 13.3.12): PSC0 LPSC_main_debug 13 (STM0,
 * DEBUGSS_WRAP0, DEBUGSUSPENDRTR0), WKUP_PSC0 LPSC_mcu_debug 7 and
 * LPSC_debug2dmsc 2 read SwRstDisable with the module clock gated and the
 * module reset asserted (MDSTAT 0h, sheet 221/222 reset). TI's PSC
 * sequence powers each up (Enable: MCKOUT and MRSTZ) and back off. With
 * psc-gate=on STM0's window is reachable only while LPSC 13 is in Enable
 * (STMDEVARCH 47710A63h, sheet 239).
 */
#define STM0_DEVARCH    0x4C3D200FBCULL

static void test_debug_lpsc(void)
{
    static const struct {
        uint64_t psc;
        int lpsc;
    } dbg[] = { { PSC0, 13 }, { WKUP_PSC0, 7 }, { WKUP_PSC0, 2 } };
    QTestState *q = qtest_init("-machine j784s4-evm,psc-gate=on");

    for (int i = 0; i < ARRAY_SIZE(dbg); i++) {
        uint64_t st = dbg[i].psc + PSC_MDSTAT(dbg[i].lpsc);

        g_test_message("%s LPSC %d", dbg[i].psc == PSC0 ? "PSC0" : "WKUP",
                       dbg[i].lpsc);
        g_assert_cmphex(qtest_readl(q, st) & (0x1f | MDSTAT_MCKOUT |
                                              MDSTAT_MRSTZ), ==, 0);
        g_assert_cmphex(qtest_readl(q, dbg[i].psc +
                                    PSC_MDCTL(dbg[i].lpsc)) & 0x1f, ==, 0);
    }
    g_assert_cmphex(qtest_readl(q, STM0_DEVARCH), ==, 0);

    for (int i = 0; i < ARRAY_SIZE(dbg); i++) {
        uint64_t st = dbg[i].psc + PSC_MDSTAT(dbg[i].lpsc);

        psc_set(q, dbg[i].psc, 0, dbg[i].lpsc, ST_ENABLE);
        g_assert_cmphex(qtest_readl(q, st) & (MDSTAT_MCKOUT | MDSTAT_MRSTZ),
                        ==, MDSTAT_MCKOUT | MDSTAT_MRSTZ);
    }
    g_assert_cmphex(qtest_readl(q, STM0_DEVARCH), ==, 0x47710A63);

    for (int i = 0; i < ARRAY_SIZE(dbg); i++) {
        uint64_t st = dbg[i].psc + PSC_MDSTAT(dbg[i].lpsc);

        psc_set(q, dbg[i].psc, 0, dbg[i].lpsc, ST_SWRSTDISABLE);
        g_assert_cmphex(qtest_readl(q, st) & (MDSTAT_MCKOUT | MDSTAT_MRSTZ),
                        ==, 0);
    }
    g_assert_cmphex(qtest_readl(q, STM0_DEVARCH), ==, 0);
    qtest_quit(q);
}

/*
 * /j784s4-offscope-pcr/psc-emu: with no emulation
 * (debugger) altering a module or domain, the PSC's emulation status
 * reads 0 in every key state: MDSTAT EMUIHB (17), EMURST (16), PDSTAT
 * EMUIHB (11); the interrupt enables MDCTL EMUIHBIE (10), EMURSTIE (9)
 * and PDCTL EMUIHBIE (9) reset to 0 and are R/W (sheets 221/222). Shown
 * on the debug LPSCs and their PD 0, and on LPSC_PER_motor 6.
 */
static void test_psc_emu(void)
{
    static const struct {
        uint64_t psc;
        int lpsc;
    } m[] = { { PSC0, 13 }, { PSC0, MOTOR_LPSC }, { WKUP_PSC0, 7 } };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(m); i++) {
        uint64_t ctl = m[i].psc + PSC_MDCTL(m[i].lpsc);
        uint64_t st = m[i].psc + PSC_MDSTAT(m[i].lpsc);

        g_assert_cmphex(qtest_readl(q, ctl) &
                        (MDCTL_EMUIHBIE | MDCTL_EMURSTIE), ==, 0);
        qtest_writel(q, ctl, MDCTL_EMUIHBIE | MDCTL_EMURSTIE);
        g_assert_cmphex(qtest_readl(q, ctl), ==,
                        MDCTL_EMUIHBIE | MDCTL_EMURSTIE);
        for (uint32_t s = ST_SWRSTDISABLE; s <= ST_ENABLE; s++) {
            psc_set(q, m[i].psc, 0, m[i].lpsc, s);
            g_assert_cmphex(qtest_readl(q, st) &
                            (MDSTAT_EMUIHB | MDSTAT_EMURST), ==, 0);
            g_assert_cmphex(qtest_readl(q, ctl) &
                            (MDCTL_EMUIHBIE | MDCTL_EMURSTIE), ==,
                            MDCTL_EMUIHBIE | MDCTL_EMURSTIE);
        }
        psc_set(q, m[i].psc, 0, m[i].lpsc, ST_SWRSTDISABLE);
        qtest_writel(q, ctl, qtest_readl(q, ctl) &
                     ~(MDCTL_EMUIHBIE | MDCTL_EMURSTIE));
        g_assert_cmphex(qtest_readl(q, ctl), ==, 0);
    }
    for (int i = 0; i < 2; i++) {
        uint64_t psc = i ? WKUP_PSC0 : PSC0;

        g_assert_cmphex(qtest_readl(q, psc + PSC_PDCTL(0)) & PDCTL_EMUIHBIE,
                        ==, 0);
        qtest_writel(q, psc + PSC_PDCTL(0),
                     qtest_readl(q, psc + PSC_PDCTL(0)) | PDCTL_EMUIHBIE);
        g_assert_cmphex(qtest_readl(q, psc + PSC_PDCTL(0)) & PDCTL_EMUIHBIE,
                        ==, PDCTL_EMUIHBIE);
        qtest_writel(q, psc + PSC_PTCMD, 1);
        g_assert_cmphex(qtest_readl(q, psc + PSC_PDSTAT(0)) & PDSTAT_EMUIHB,
                        ==, 0);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-offscope-pcr/motor-lpsc-reset",
                   test_motor_lpsc_reset);
    qtest_add_func("/j784s4-offscope-pcr/dphy-tx-lpsc-reset",
                   test_dphy_tx_lpsc_reset);
    qtest_add_func("/j784s4-offscope-pcr/debug-lpsc", test_debug_lpsc);
    qtest_add_func("/j784s4-offscope-pcr/psc-emu", test_psc_emu);
    return g_test_run();
}
