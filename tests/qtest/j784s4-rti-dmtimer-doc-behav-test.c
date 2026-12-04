/*
 * QTest: TI J784S4 RTI (TRM SPRUJ52E 12.9.2) and DMTimer (12.9.3)
 * behaviours that had no row or case: the rows of
 * TRM 12.9 and TRM 12.9.
 *
 * Sources: TRM SPRUJ52E 12.9.2.2.1 (capture: a CAFRCx read latches CAUCx
 * for the pair; a second capture before the reads overwrites the first),
 * 12.9.2.2.2 (with RTI_FCLK off the DWD stops and cannot raise its
 * reset), 12.9.2.2.3 (the RTI_INTR_WWD handler clears the violation flags
 * and services the watchdog, which reloads the counter from the preload;
 * window size and reaction can still be changed once enabled, the preload
 * not), 12.9.2.2.4 (an RTI whose LPSC is not in Enable cannot count),
 * 12.9.3.3.6 (a capture raises the interrupt when TCAR_EN is set),
 * 12.9.3.3.7 (CE with TMAR at its reset value matches at once: write TMAR
 * before CE), 12.9.3.3.9 (a match triggers the PWM output only with CE
 * set; SCPWM 1 gives the inverted waveform of Figure 12-562; with TRG 2 in
 * toggle mode the first toggle is an overflow, note), 12.9.3.3.5 (an
 * overflow interrupt when OVF_EN_FLAG is set), 12.9.3.3.12.1.2 (with
 * POSTED 0 a read after a write to the same register is coherent);
 * register workbook J784S4_Registers_Public_20250808 sheets 236
 * (RTI0), 241 (TIMER0), 76 (CTRL_MMR0 TIMERn_CTRL CAP_SEL, TIMERIOn_CTRL);
 * TRM Table 5-11/5-13 (RTI15 on PSC0 LPSC 86, power domain 20); appendix
 * J784S4_Appendix_Public_20250628 sheet 1 (TIMERn to GIC SPI_IN 256 + n).
 *
 * The RTIs and timers count at their reset clock, HFOSC0 (19.2 MHz on the
 * EVM): a tick is 52.083 ns.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm,ctrlmmr-lock=off"

/* ---- RTI (sheet 236) ---- */
#define RTI0                0x02200000ULL
#define RTI15               0x022f0000ULL

#define RTIGCTRL            0x00
#define RTICAPCTRL          0x08
#define RTICPUC0            0x18
#define RTICAFRC0           0x20
#define RTICAUC0            0x24
#define RTIDWDCTRL          0x90
#define RTIDWDPRLD          0x94
#define RTIWDSTATUS         0x98
#define RTIWDKEY            0x9c
#define RTIDWDCNTR          0xa0
#define RTIDWWDRXNCTRL      0xa4
#define RTIDWWDSIZECTRL     0xa8

#define DWDCTRL_ON          0xa98559da
#define KEY_ARM             0xe51a
#define KEY_SERVICE         0xa35c
#define RXN_RESET           0x5
#define RXN_NMI             0xa
#define WIN_100             0x5
#define WIN_50              0x50

#define ST_DWDST            (1u << 1)
#define ST_KEYST            (1u << 2)
#define ST_START            (1u << 3)
#define ST_END              (1u << 4)
#define ST_DWWD             (1u << 5)
#define ST_EXPIRED          (ST_DWDST | ST_END | ST_DWWD)

#define PSC0                0x00400000ULL
#define PSC_PTCMD           0x120
#define PSC_PTCMD_H         0x124   /* GO of domains 32-63 */
#define PSC_PDCTL(n)        (0x300 + 4 * (n))
#define PSC_MDSTAT(n)       (0x800 + 4 * (n))
#define PSC_MDCTL(n)        (0xa00 + 4 * (n))
#define RTI15_PD            20
#define RTI15_LPSC          86

/* ---- DMTimers (sheet 241) ---- */
#define TIMER(n)            (0x02400000ULL + 0x10000ULL * (n))
#define TIMER_GIC(n)        (256 + (n) - 32)    /* GIC SPI_IN_(256 + n) */
#define CTRL_MMR0           0x00100000ULL
#define TIMER_CTRL(n)       (0x4200 + 4 * (n))
#define TIMERIO_CTRL(n)     (0x4280 + 4 * (n))

#define IRQSTATUS_RAW       0x24
#define IRQSTATUS           0x28
#define IRQSTATUS_SET       0x2c
#define IRQSTATUS_CLR       0x30
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TWPS                0x48
#define TMAR                0x4c
#define TSICR               0x54

#define IRQ_MAT             (1u << 0)
#define IRQ_OVF             (1u << 1)
#define IRQ_TCAR            (1u << 2)
#define ST                  (1u << 0)
#define AR                  (1u << 1)
#define CE                  (1u << 6)
#define SCPWM               (1u << 7)
#define TCM(n)              ((n) << 8)
#define TRG(n)              ((n) << 10)
#define PT                  (1u << 12)
#define GPO_CFG             (1u << 14)
#define TSICR_POSTED        (1u << 2)
#define WP_TLDR             (1u << 2)

#define US                  1000LL
#define MS                  1000000LL
#define TICK_NS(k)          (((k) * 1000000000ULL + 19199999) / 19200000)

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

static void service(QTestState *qts, uint64_t rti)
{
    wr(qts, rti, RTIWDKEY, KEY_ARM);
    wr(qts, rti, RTIWDKEY, KEY_SERVICE);
}

static void wdt_start(QTestState *qts, uint64_t rti, uint32_t prld,
                      uint32_t rxn, uint32_t size)
{
    wr(qts, rti, RTIDWDPRLD, prld);
    wr(qts, rti, RTIDWWDRXNCTRL, rxn);
    wr(qts, rti, RTIDWWDSIZECTRL, size);
    wr(qts, rti, RTIDWDCTRL, DWDCTRL_ON);
}

/* RTIDWDCNTR right after a load: PRLD in the upper 12 bits, 13 ones */
static uint32_t loaded(uint32_t prld)
{
    return (prld << 13) | 0x1fff;
}

/*
 * A read at the instant of a (re)load: the loaded value, or one less (the
 * RTI clock is not a whole number of nanoseconds per tick, so the model's
 * first tick can fall within the same nanosecond; on the board a read
 * comes some cycles after the load: TI gives no exact value there).
 */
static void assert_reloaded(QTestState *qts, uint64_t rti, uint32_t full)
{
    uint32_t c = rd(qts, rti, RTIDWDCNTR);

    g_assert_cmphex(c, <=, full);
    g_assert_cmphex(c, >=, full - 1);
}

/* Capture event source n of RTI0 (unwired on the SoC: driven here) */
static void rti0_capture(QTestState *qts, int n)
{
    qtest_set_irq_in(qts, "/machine/soc/watchdog0", "capture", n, 1);
    qtest_set_irq_in(qts, "/machine/soc/watchdog0", "capture", n, 0);
}

/*
 * 12.9.2.2.1: read CAFRC0 first, then CAUC0; the CAFRC0 read latches
 * CAUC0, so a capture between the two reads does not tear the pair; a
 * second capture before the first is read overwrites it. Block 0 steps
 * FRC0 every 192 ticks (RTICPUC0 191): 10 us.
 */
static void test_rti_capture_overwrite(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t fa, ua, fb, ub, fd;

    wr(qts, RTI0, RTICPUC0, 191);
    wr(qts, RTI0, RTICAPCTRL, 0);           /* block 0 on source 0 */
    wr(qts, RTI0, RTIGCTRL, 1);             /* CNT0EN */
    qtest_clock_step(qts, 105 * US);
    rti0_capture(qts, 0);                   /* A */
    fa = rd(qts, RTI0, RTICAFRC0);
    g_assert_cmpuint(fa, >=, 9);
    g_assert_cmpuint(fa, <=, 11);
    ua = rd(qts, RTI0, RTICAUC0);

    /* B lands between a CAFRC0 read and the CAUC0 read: A's pair holds */
    qtest_clock_step(qts, 103 * US);
    rti0_capture(qts, 0);                   /* B */
    g_assert_cmphex(rd(qts, RTI0, RTICAUC0), ==, ua);
    fb = rd(qts, RTI0, RTICAFRC0);
    ub = rd(qts, RTI0, RTICAUC0);
    g_assert_cmpuint(fb - fa, >=, 9);
    g_assert_cmpuint(fb - fa, <=, 11);
    g_assert_cmphex(ub, !=, ua);

    /* C is not read before D: D overwrites it */
    qtest_clock_step(qts, 103 * US);
    rti0_capture(qts, 0);                   /* C */
    qtest_clock_step(qts, 103 * US);
    rti0_capture(qts, 0);                   /* D */
    fd = rd(qts, RTI0, RTICAFRC0);
    g_assert_cmpuint(fd - fb, >=, 20);
    g_assert_cmpuint(fd - fb, <=, 22);
    qtest_quit(qts);
}

static void rti15_lpsc(QTestState *qts, uint32_t next)
{
    wr(qts, PSC0, PSC_MDCTL(RTI15_LPSC), next);
    wr(qts, PSC0, PSC_PTCMD, 1u << RTI15_PD);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(RTI15_LPSC)) & 0x1f, ==, next);
}

/*
 * 12.9.2.2.2 / 12.9.2.2.4: RTI15's LPSC (PSC0 86) is off after reset, so
 * its RTI_FCLK does not reach it: enabled with the shortest preload (8192
 * ticks, 426.7 us) it holds its count and raises no violation however
 * long; with the LPSC in Enable it expires one period later.
 */
static void test_rti_fclk_off_no_violation(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(RTI15_LPSC)) & 0x1f, ==, 0);
    wdt_start(qts, RTI15, 0, RXN_NMI, WIN_100);
    g_assert_cmphex(rd(qts, RTI15, RTIDWDCTRL), ==, DWDCTRL_ON);
    qtest_clock_step(qts, 10 * MS);
    g_assert_cmphex(rd(qts, RTI15, RTIWDSTATUS), ==, 0);
    assert_reloaded(qts, RTI15, loaded(0));     /* held since the enable */

    wr(qts, PSC0, PSC_PDCTL(RTI15_PD), 1);
    rti15_lpsc(qts, 3);
    qtest_clock_step(qts, 400 * US);
    g_assert_cmphex(rd(qts, RTI15, RTIWDSTATUS), ==, 0);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(rd(qts, RTI15, RTIWDSTATUS), ==, ST_EXPIRED);
    qtest_quit(qts);
}

/*
 * TRM 5.2.2 Table 5-11: LPSC_gpucom (PSC0 LPSC 86) controls
 * "GPU_BXS464_WRAP0_GPU_SS_0, RTI15": its module reset (Enable, then
 * SwRstDisable) resets RTI15 too: the watchdog's control, preload,
 * reaction and window read their reset values again, the count stops.
 */
static void test_rti15_lpsc_mrst(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t ctrl0 = rd(qts, RTI15, RTIDWDCTRL);
    uint32_t prld0 = rd(qts, RTI15, RTIDWDPRLD);
    uint32_t rxn0 = rd(qts, RTI15, RTIDWWDRXNCTRL);
    uint32_t win0 = rd(qts, RTI15, RTIDWWDSIZECTRL);

    g_assert_cmphex(ctrl0, !=, DWDCTRL_ON);
    wr(qts, PSC0, PSC_PDCTL(RTI15_PD), 1);
    rti15_lpsc(qts, 3);
    wdt_start(qts, RTI15, 3, RXN_NMI, WIN_50);
    g_assert_cmphex(rd(qts, RTI15, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmphex(rd(qts, RTI15, RTIDWDPRLD), ==, 3);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmpuint(rd(qts, RTI15, RTIDWDCNTR), <, loaded(3));

    rti15_lpsc(qts, 0);                     /* SwRstDisable: module reset */
    /*
     * In reset RTI15 is behind its gasket's hardware flush (TRM 3.2.7.3:
     * ipphy_to_rti_gpu_stog8 FLUSH.EXT_FL); read it back in Enable.
     */
    g_assert_cmphex(rd(qts, 0x02616000ULL, 0x10), ==, 0x80000000);
    rti15_lpsc(qts, 3);
    g_assert_cmphex(rd(qts, RTI15, RTIDWDCTRL), ==, ctrl0);
    g_assert_cmphex(rd(qts, RTI15, RTIDWDPRLD), ==, prld0);
    g_assert_cmphex(rd(qts, RTI15, RTIDWWDRXNCTRL), ==, rxn0);
    g_assert_cmphex(rd(qts, RTI15, RTIDWWDSIZECTRL), ==, win0);
    g_assert_cmphex(rd(qts, RTI15, RTIWDSTATUS), ==, 0);

    /* back in Enable: the reset watchdog stays off, no violation */
    qtest_clock_step(qts, 10 * MS);
    g_assert_cmphex(rd(qts, RTI15, RTIDWDCTRL), ==, ctrl0);
    g_assert_cmphex(rd(qts, RTI15, RTIWDSTATUS), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 5.2.2 Tables 5-11 and 5-13: each RTI sits on the LPSC of the core it
 * watches (the TISCI device table gives the same LPSCs); the module reset
 * of that LPSC (Enable, then SwRstDisable) resets the RTI: its running
 * watchdog stops, control, preload, reaction and window read their reset
 * values again. RTI15 (LPSC 86, the GPU's) has its own case above.
 */
#define WKUP_PSC0           0x42000000ULL

typedef struct RtiLpsc {
    const char *name;
    uint64_t rti, psc;
    uint32_t pd, lpsc;
} RtiLpsc;

static const RtiLpsc rti_a72[] = {
    { "RTI0", 0x02200000, PSC0, 15, 80 },
    { "RTI1", 0x02210000, PSC0, 16, 81 },
    { "RTI2", 0x02220000, PSC0, 30, 108 },
    { "RTI3", 0x02230000, PSC0, 31, 109 },
    { "RTI4", 0x02240000, PSC0, 18, 84 },
    { "RTI5", 0x02250000, PSC0, 19, 85 },
    { "RTI6", 0x02260000, PSC0, 32, 110 },
    { "RTI7", 0x02270000, PSC0, 33, 111 },
};

static const RtiLpsc rti_dsp[] = {
    { "RTI16", 0x02300000, PSC0, 12, 74 },
    { "RTI17", 0x02310000, PSC0, 13, 76 },
    { "RTI18", 0x02320000, PSC0, 22, 89 },
    { "RTI19", 0x02330000, PSC0, 23, 91 },
};

/* pairs: an RTI and its core pair's other RTI (same domain, next LPSC) */
static const RtiLpsc rti_r5[] = {
    { "RTI28", 0x023c0000, PSC0, 24, 93 },
    { "RTI29", 0x023d0000, PSC0, 24, 94 },
    { "RTI30", 0x023e0000, PSC0, 25, 96 },
    { "RTI31", 0x023f0000, PSC0, 25, 97 },
    { "RTI32", 0x02540000, PSC0, 39, 122 },
    { "RTI33", 0x02550000, PSC0, 39, 123 },
};

static const RtiLpsc rti_mcu[] = {
    { "MCU_RTI0", 0x40600000, WKUP_PSC0, 1, 19 },
    { "MCU_RTI1", 0x40610000, WKUP_PSC0, 1, 20 },
};

/*
 * The A72 RTIs' LPSCs are the A72 cores' own (RTIn on core n's LPSC,
 * Table 5-11). Without the MCU R5F the machine runs A72 core 0 from reset
 * and no boot software writes PSC0, so the DMSC model keeps each core's
 * LPSC where its core is (core 0's in Enable, cores 1-7's off; ti-dmsc.c
 * ti_dmsc_psc_follow_core()) and a register write there does not hold.
 * With mcu-r5f=on (all A72s off, the boot software's PSC writes act, as
 * TI's SBL starts cores 1-7 by writing PSC0: ti-j784s4.c
 * ti_j784s4_a72_lpsc()) the LPSC goes where the write puts it.
 */
#define A72_LPSC_MACHINE    "-machine j784s4-evm,mcu-r5f=on"

static void lpsc_go(QTestState *qts, const RtiLpsc *r, uint32_t next)
{
    wr(qts, r->psc, PSC_PDCTL(r->pd), 1);
    wr(qts, r->psc, PSC_MDCTL(r->lpsc), next);
    /* PTCMD GOs domains 0-31, PTCMD_H 32-63 (RTI6/7 PD 32/33, RTI32/33 39) */
    wr(qts, r->psc, r->pd < 32 ? PSC_PTCMD : PSC_PTCMD_H, 1u << (r->pd % 32));
    g_assert_cmphex(rd(qts, r->psc, PSC_MDSTAT(r->lpsc)) & 0x1f, ==, next);
}

/* RTI @r on and armed in its LPSC's Enable; @prld its preload */
static void rti_arm(QTestState *qts, const RtiLpsc *r, uint32_t prld)
{
    lpsc_go(qts, r, 3);
    wdt_start(qts, r->rti, prld, RXN_NMI, WIN_50);
    g_assert_cmphex(rd(qts, r->rti, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmphex(rd(qts, r->rti, RTIDWDPRLD), ==, prld);
}

static void rti_assert_reset(QTestState *qts, const RtiLpsc *r,
                             const uint32_t *reset)
{
    g_test_message("%s", r->name);
    g_assert_cmphex(rd(qts, r->rti, RTIDWDCTRL), ==, reset[0]);
    g_assert_cmphex(rd(qts, r->rti, RTIDWDPRLD), ==, reset[1]);
    g_assert_cmphex(rd(qts, r->rti, RTIDWWDRXNCTRL), ==, reset[2]);
    g_assert_cmphex(rd(qts, r->rti, RTIDWWDSIZECTRL), ==, reset[3]);
    g_assert_cmphex(rd(qts, r->rti, RTIWDSTATUS), ==, 0);
}

static void rti_group_lpsc_rst(const char *machine, const RtiLpsc *g,
                               size_t n)
{
    QTestState *qts = qtest_init(machine);
    uint32_t reset[4] = {
        rd(qts, g[0].rti, RTIDWDCTRL), rd(qts, g[0].rti, RTIDWDPRLD),
        rd(qts, g[0].rti, RTIDWWDRXNCTRL), rd(qts, g[0].rti, RTIDWWDSIZECTRL),
    };

    g_assert_cmphex(reset[0], ==, 0x5312aced);      /* sheet 236 */
    for (size_t i = 0; i < n; i++) {
        rti_arm(qts, &g[i], 0x7ff);
    }
    for (size_t i = 0; i < n; i++) {
        lpsc_go(qts, &g[i], 0);                 /* SwRstDisable */
        rti_assert_reset(qts, &g[i], reset);
        /* the RTIs of the other LPSCs not yet reset keep running */
        for (size_t j = i + 1; j < n; j++) {
            g_assert_cmphex(rd(qts, g[j].rti, RTIDWDCTRL), ==, DWDCTRL_ON);
            g_assert_cmphex(rd(qts, g[j].rti, RTIDWDPRLD), ==, 0x7ff);
        }
        /* back in Enable: the reset watchdog stays off, no violation */
        lpsc_go(qts, &g[i], 3);
    }
    qtest_clock_step(qts, 10 * MS);
    for (size_t i = 0; i < n; i++) {
        rti_assert_reset(qts, &g[i], reset);
    }
    qtest_quit(qts);
}

static void test_rti_a72_lpsc_rst(void)
{
    rti_group_lpsc_rst(A72_LPSC_MACHINE, rti_a72, ARRAY_SIZE(rti_a72));
}

static void test_rti_dsp_lpsc_rst(void)
{
    rti_group_lpsc_rst("-machine j784s4-evm", rti_dsp, ARRAY_SIZE(rti_dsp));
}

static void test_rti_r5_lpsc_rst(void)
{
    rti_group_lpsc_rst("-machine j784s4-evm", rti_r5, ARRAY_SIZE(rti_r5));
}

static void test_rti_mcu_lpsc_rst(void)
{
    rti_group_lpsc_rst("-machine j784s4-evm", rti_mcu, ARRAY_SIZE(rti_mcu));
}

/*
 * A Disable (module reset not asserted, TRM sheet 221 MDSTAT.MRSTZ 1) is
 * no module reset: RTI0's watchdog keeps its configuration over it.
 */
static void test_rti_lpsc_disable_keeps(void)
{
    QTestState *qts = qtest_init(A72_LPSC_MACHINE);
    const RtiLpsc *r = &rti_a72[0];

    rti_arm(qts, r, 0x7ff);
    lpsc_go(qts, r, 2);                         /* Disable */
    g_assert_cmphex(rd(qts, r->rti, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmphex(rd(qts, r->rti, RTIDWDPRLD), ==, 0x7ff);
    g_assert_cmphex(rd(qts, r->rti, RTIDWWDRXNCTRL), ==, RXN_NMI);
    g_assert_cmphex(rd(qts, r->rti, RTIDWWDSIZECTRL), ==, WIN_50);
    qtest_quit(qts);
}

/*
 * 12.9.2.2.3: with the non-maskable interrupt reaction the counter goes
 * on after a violation; the RTI_INTR_WWD handler clears the violation
 * flags, then services the watchdog with the key sequence, which reloads
 * the counter from the preload: a full period follows.
 */
static void test_rti_nmi_handler(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    wdt_start(qts, RTI0, 0, RXN_NMI, WIN_100);  /* 8192 ticks, 426.7 us */
    qtest_clock_step(qts, 500 * US);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_EXPIRED);
    /* the handler: flags, then the key sequence */
    wr(qts, RTI0, RTIWDSTATUS, ST_EXPIRED);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    service(qts, RTI0);
    assert_reloaded(qts, RTI0, loaded(0));
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    qtest_clock_step(qts, 400 * US);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    g_assert_cmpuint(rd(qts, RTI0, RTIDWDCNTR), <, loaded(0));
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_EXPIRED);
    qtest_quit(qts);
}

/*
 * 12.9.2.2.3: once the watchdog is enabled the window size and the
 * reaction can still be written; the preload cannot.
 */
static void test_rti_config_after_enable(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    wdt_start(qts, RTI0, 3, RXN_NMI, WIN_100);
    wr(qts, RTI0, RTIDWWDSIZECTRL, WIN_50);
    g_assert_cmphex(rd(qts, RTI0, RTIDWWDSIZECTRL), ==, WIN_50);
    wr(qts, RTI0, RTIDWWDRXNCTRL, RXN_RESET);
    g_assert_cmphex(rd(qts, RTI0, RTIDWWDRXNCTRL), ==, RXN_RESET);
    wr(qts, RTI0, RTIDWDPRLD, 0x100);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDPRLD), ==, 3);
    qtest_quit(qts);
}

/*
 * 12.9.3.3.7: the counter is compared with TMAR whenever CE is set, so
 * CE set with TMAR still at its reset value (0) and the counter at 0
 * matches at once: TI's order is TMAR first, then CE.
 */
static void test_dmtimer_compare_reset_match(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(3), c = TIMER(4);

    g_assert_cmphex(rd(qts, b, TMAR), ==, 0);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0);
    wr(qts, b, TCLR, CE);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW) & IRQ_MAT, ==, IRQ_MAT);

    /* TMAR first: no match until the counter reaches it */
    wr(qts, c, TMAR, 192);
    wr(qts, c, TCLR, CE);
    g_assert_cmphex(rd(qts, c, IRQSTATUS_RAW), ==, 0);
    wr(qts, c, TCLR, CE | ST);
    qtest_clock_step(qts, 5 * US);              /* 96 ticks */
    g_assert_cmphex(rd(qts, c, IRQSTATUS_RAW), ==, 0);
    qtest_clock_step(qts, 6 * US);              /* 211 ticks */
    g_assert_cmphex(rd(qts, c, IRQSTATUS_RAW), ==, IRQ_MAT);
    qtest_quit(qts);
}

/* qtest has no clock read: step 1 ns and take the result */
static int64_t clock_now(QTestState *qts)
{
    return qtest_clock_step(qts, 1);
}

static void step_to(QTestState *qts, int64_t t0, int64_t ns)
{
    qtest_clock_set(qts, t0 + ns);
}

/*
 * 12.9.3.3.9: with TRG 2 (overflow and match) a match drives the PWM
 * output only when compare mode (CE) is on. TIMER2 on TIMERIO0, toggle
 * mode, period 192 ticks, TMAR 96 ticks into it, CE off: the line toggles
 * at the overflows only, and no match event is raised.
 */
static void test_dmtimer_pwm_match_needs_ce(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    const uint32_t ldr = 0xffffffff - 191;
    int64_t t0;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    wr(qts, b, TLDR, ldr);
    wr(qts, b, TMAR, ldr + 95);
    wr(qts, b, TCLR, TRG(2) | PT | AR);
    wr(qts, b, TCRR, 0xfffffffe);
    g_assert_false(qtest_get_irq(qts, 0));
    t0 = clock_now(qts);
    wr(qts, b, TCLR, TRG(2) | PT | AR | ST);
    step_to(qts, t0, TICK_NS(1));               /* the first overflow */
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(98));              /* past TMAR: no toggle */
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW) & IRQ_MAT, ==, 0);
    step_to(qts, t0, TICK_NS(193) - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(193));             /* the next overflow */
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * 12.9.3.3.6: a captured edge sets TCAR_IT_FLAG and raises the timer's
 * interrupt only when TCAR_EN is set (IRQSTATUS_SET bit 2). TIMER2
 * captures from TIMERIO3 (CAP_SEL), rising edges.
 */
static void test_dmtimer_capture_interrupt(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(2), 3);
    wr(qts, b, IRQSTATUS_SET, IRQ_TCAR);
    wr(qts, b, TCLR, ST | GPO_CFG | TCM(1));
    qtest_clock_step(qts, 10 * US);
    g_assert_false(qtest_get_irq(qts, TIMER_GIC(2)));
    qtest_set_irq_in(qts, "/machine/soc", "timer-io", 3, 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    g_assert_true(qtest_get_irq(qts, TIMER_GIC(2)));
    wr(qts, b, IRQSTATUS, IRQ_TCAR);
    g_assert_false(qtest_get_irq(qts, TIMER_GIC(2)));

    /* TCAR_EN cleared: the flag, no interrupt */
    wr(qts, b, IRQSTATUS_CLR, IRQ_TCAR);
    qtest_set_irq_in(qts, "/machine/soc", "timer-io", 3, 0);
    qtest_clock_step(qts, 10 * US);
    qtest_set_irq_in(qts, "/machine/soc", "timer-io", 3, 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    g_assert_false(qtest_get_irq(qts, TIMER_GIC(2)));
    qtest_quit(qts);
}

/*
 * 12.9.3.3.5: an overflow raises the timer's interrupt when OVF_EN_FLAG is
 * set in IRQSTATUS_SET; with it clear the overflow sets OVF_IT_FLAG only.
 * TIMER5, GIC SPI_IN_261 (appendix sheet 1); the counter starts 9 ticks
 * before FFFFFFFFh and reloads a 192-tick period.
 */
static void test_dmtimer_overflow_interrupt(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(5);
    int64_t t0;

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    wr(qts, b, IRQSTATUS_SET, IRQ_OVF);
    wr(qts, b, TLDR, 0xffffffff - 191);
    wr(qts, b, TCRR, 0xffffffff - 9);
    t0 = clock_now(qts);
    wr(qts, b, TCLR, AR | ST);
    step_to(qts, t0, TICK_NS(9) - 1);
    g_assert_false(qtest_get_irq(qts, TIMER_GIC(5)));
    step_to(qts, t0, TICK_NS(9));               /* TCRR FFFFFFFFh */
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_OVF);
    g_assert_true(qtest_get_irq(qts, TIMER_GIC(5)));
    wr(qts, b, IRQSTATUS, IRQ_OVF);
    g_assert_false(qtest_get_irq(qts, TIMER_GIC(5)));

    /* OVF_EN_FLAG cleared: the next overflow sets the flag only */
    wr(qts, b, IRQSTATUS_CLR, IRQ_OVF);
    step_to(qts, t0, TICK_NS(9 + 192));
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_OVF);
    g_assert_false(qtest_get_irq(qts, TIMER_GIC(5)));
    qtest_quit(qts);
}

/*
 * 12.9.3.3.9, Figures 12-561/12-562: SCPWM sets the output's level while
 * the timer is stopped, and the toggles start from it, so SCPWM 1 gives
 * the SCPWM 0 waveform inverted. TIMER2 on TIMERIO0, TRG 2 (overflow and
 * match), toggle, period 192 ticks, the match 96 ticks after the overflow,
 * started at FFFFFFFEh: high until the first overflow, low until the
 * match, high again until the next overflow.
 */
static void test_dmtimer_pwm_scpwm_inverted(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    const uint32_t ldr = 0xffffffff - 191;
    int64_t t0;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    wr(qts, b, TLDR, ldr);
    wr(qts, b, TMAR, ldr + 95);
    wr(qts, b, TCLR, SCPWM | TRG(2) | PT | AR | CE);
    wr(qts, b, TCRR, 0xfffffffe);
    g_assert_true(qtest_get_irq(qts, 0));       /* stopped: SCPWM 1 */
    t0 = clock_now(qts);
    wr(qts, b, TCLR, SCPWM | TRG(2) | PT | AR | CE | ST);
    step_to(qts, t0, TICK_NS(1) - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(1));               /* the first overflow */
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(97) - 1);
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(97));              /* the match */
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(193) - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(193));             /* the next overflow */
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * 12.9.3.3.9 note: in toggle mode with TRG 2 (overflow and match) the
 * first event that toggles the output is an overflow. Started at TLDR,
 * below TMAR, the match comes first (tick 95): it raises the match event
 * but leaves the line; the overflow (tick 191) sets it, the next match
 * (tick 287) clears it.
 */
static void test_dmtimer_pwm_trg2_first_overflow(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    const uint32_t ldr = 0xffffffff - 191;
    int64_t t0;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    wr(qts, b, TLDR, ldr);
    wr(qts, b, TMAR, ldr + 95);
    wr(qts, b, TCLR, TRG(2) | PT | AR | CE);
    wr(qts, b, TCRR, ldr);
    g_assert_false(qtest_get_irq(qts, 0));
    t0 = clock_now(qts);
    wr(qts, b, TCLR, TRG(2) | PT | AR | CE | ST);
    step_to(qts, t0, TICK_NS(95) - 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW) & IRQ_MAT, ==, 0);
    step_to(qts, t0, TICK_NS(95));              /* the match: no toggle */
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW) & IRQ_MAT, ==, IRQ_MAT);
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(191) - 1);
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(191));             /* the first overflow */
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(287) - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(287));             /* the next match */
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * 12.9.3.3.12.1.2: with TSICR POSTED 0 a write is acknowledged only once
 * it has taken effect, so a read of the register right after its write
 * returns the written value and no write is pending in TWPS, the counter
 * included while it counts. With POSTED 1 the same writes show their
 * W_PEND bits until they reach the timer clock (12.9.3.3.12.1.1, T21).
 */
static void test_dmtimer_nonposted_read_after_write(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(6);

    wr(qts, b, TSICR, 0);
    g_assert_cmphex(rd(qts, b, TSICR), ==, 0);
    wr(qts, b, TLDR, 0x12345678);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0x12345678);
    wr(qts, b, TMAR, 0xabcd0000);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0xabcd0000);
    wr(qts, b, TCLR, AR | ST);
    qtest_clock_step(qts, 10 * US);
    wr(qts, b, TCRR, 0x1000);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0x1000);

    /* posted: pending for a few timer clocks, then landed */
    wr(qts, b, TSICR, TSICR_POSTED);
    g_assert_cmphex(rd(qts, b, TSICR), ==, TSICR_POSTED);
    wr(qts, b, TLDR, 0x0badf00d);
    g_assert_cmphex(rd(qts, b, TWPS) & WP_TLDR, ==, WP_TLDR);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0x0badf00d);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/capture-overwrite",
                   test_rti_capture_overwrite);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/fclk-off-no-violation",
                   test_rti_fclk_off_no_violation);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/rti15-lpsc-mrst",
                   test_rti15_lpsc_mrst);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/a72-lpsc-rst",
                   test_rti_a72_lpsc_rst);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/dsp-lpsc-rst",
                   test_rti_dsp_lpsc_rst);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/r5-lpsc-rst",
                   test_rti_r5_lpsc_rst);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/mcu-lpsc-rst",
                   test_rti_mcu_lpsc_rst);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/lpsc-disable-keeps",
                   test_rti_lpsc_disable_keeps);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/nmi-handler",
                   test_rti_nmi_handler);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/rti/config-after-enable",
                   test_rti_config_after_enable);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/compare-reset-match",
                   test_dmtimer_compare_reset_match);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/pwm-match-needs-ce",
                   test_dmtimer_pwm_match_needs_ce);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/capture-interrupt",
                   test_dmtimer_capture_interrupt);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/overflow-interrupt",
                   test_dmtimer_overflow_interrupt);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/pwm-scpwm-inverted",
                   test_dmtimer_pwm_scpwm_inverted);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/pwm-trg2-first-ovf",
                   test_dmtimer_pwm_trg2_first_overflow);
    qtest_add_func("/j784s4-rti-dmtimer-doc-behav/dmtimer/nonposted-coherent",
                   test_dmtimer_nonposted_read_after_write);
    return g_test_run();
}
