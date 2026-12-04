/*
 * QTests for two J784S4 DM timer behaviours (ti-k3-dmtimer-v2 and the
 * SoC's wiring of the timers' module resets):
 *
 * - 16-bit register access (TRM SPRUJ52E 12.9.3.3.12, 12.9.3.3.12.2): the
 *   LSB16 read of TCRR, TCAR1 and TCAR2 captures the upper half for the
 *   MSB16 read that follows; a 16-bit write to a functional register is
 *   complete, and takes effect, with its MSB half;
 * - the module reset (TRM 5.3.2: timer_mod_g_rst_n from the PSCs; LPSCs
 *   of 5.2.2 Tables 5-11 and 5-13: PSC0 LPSC 70-73 TIMER0-3, 0 TIMER4-7,
 *   11 TIMER8-19; WKUP_PSC0 LPSC 0 the MCU timers): SwRstDisable and
 *   SyncReset reset the timers of the LPSC and no other; Disable does not.
 *
 * - the CPTS GENF clock sources (sheet 76 TIMERn_CLKSEL CLK_SEL 12
 *   CPTS_GENF2, 13 CPTS_GENF3, 14 CPSW2G_CPTS_GENF0, 15 CPSW9G_CPTS_GENF0;
 *   MCU_TIMERn_CLKSEL 6 CPSW_GENF0; TRM Table 5-35): the timer counts one
 *   per rising edge of the selected GENF output, the edges the same line
 *   gives TIMESYNC_INTRTR0 (appendix sheet 2: main_cpts GENF0-5 IN_4-9,
 *   CPSW9G GENF0/1 IN_14/15, MCU_CPSW0 IN_16/17, CPSW1 IN_18/19);
 * - the McASP frame sync clock (sheet 76 TIMER16-19_CLKSEL AFS_SRC_EN,
 *   AFS_SRC_SEL): the timer counts the selected AFSR/AFSX pin's rising
 *   edges; CASCADE_EN of TIMER17/19 overrides it.
 *
 * Where TI is silent the cases follow the model's HW-VERIFY(dmtimer)
 * choices and say so.
 *
 * All timers count at 19.2 MHz after reset (HFOSC0): a tick is 52.083 ns.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm,ctrlmmr-lock=off"

#define TIMER(n)            (0x02400000ULL + 0x10000ULL * (n))
#define MCU_TIMER(n)        (0x40400000ULL + 0x10000ULL * (n))
#define CTRL_MMR0           0x00100000ULL
#define TIMER_CTRL(n)       (0x4200 + 4 * (n))

#define TIDR                0x00
#define TIOCP_CFG           0x10
#define IRQSTATUS_RAW       0x24
#define IRQSTATUS           0x28
#define IRQSTATUS_SET       0x2c
#define IRQSTATUS_CLR       0x30
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TMAR                0x4c
#define TCAR1               0x50

#define IRQ_OVF             (1u << 1)
#define IRQ_TCAR            (1u << 2)
#define ST                  (1u << 0)
#define AR                  (1u << 1)
#define TCM(n)              ((n) << 8)
#define GPO_CFG             (1u << 14)

#define US                  1000

/* PSCs (sheets 221 PSC0, WKUP_PSC0): PDCTL_j, PTCMD, MDSTAT_j, MDCTL_j */
#define MAIN_PSC            0x00400000ULL
#define WKUP_PSC            0x42000000ULL
#define ST_SWRSTDISABLE     0
#define ST_SYNCRESET        1
#define ST_DISABLE          2
#define ST_ENABLE           3

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

/* the LSB (@msb false) or MSB half of the register at @off */
static uint16_t rd16(QTestState *qts, uint64_t base, uint32_t off, bool msb)
{
    return qtest_readw(qts, base + off + (msb ? 2 : 0));
}

static void wr16(QTestState *qts, uint64_t base, uint32_t off, bool msb,
                 uint16_t val)
{
    qtest_writew(qts, base + off + (msb ? 2 : 0), val);
}

/* TRM 12.9.3.3.12: the halves of a register; complete 16-bit writes */
static void test_16bit_halves(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(3);

    /* reads: the two halves of the 32-bit value */
    g_assert_cmphex(rd16(qts, b, TIDR, false), ==, rd(qts, b, TIDR) & 0xffff);
    g_assert_cmphex(rd16(qts, b, TIDR, true), ==, rd(qts, b, TIDR) >> 16);
    wr(qts, b, TLDR, 0x12345678);
    g_assert_cmphex(rd16(qts, b, TLDR, false), ==, 0x5678);
    g_assert_cmphex(rd16(qts, b, TLDR, true), ==, 0x1234);

    /* a functional register is written when its MSB half is written */
    wr16(qts, b, TLDR, false, 0xbeef);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0x12345678);
    wr16(qts, b, TLDR, true, 0xdead);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0xdeadbeef);
    /* the upper half must be written too, even when its bits are unused */
    wr16(qts, b, TMAR, false, 0x4321);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0);
    wr16(qts, b, TMAR, true, 0);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0x4321);

    /* TCLR: the timer starts with the MSB half, not the LSB half */
    wr(qts, b, TCRR, 0x1000);
    wr16(qts, b, TCLR, false, ST | AR);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(rd(qts, b, TCLR), ==, 0);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0x1000);
    wr16(qts, b, TCLR, true, 0);
    g_assert_cmphex(rd(qts, b, TCLR), ==, ST | AR);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmpuint(rd(qts, b, TCRR), >=, 0x1000 + 1900);
    wr(qts, b, TCLR, 0);

    /*
     * The model's choice where TI is silent (HW-VERIFY(dmtimer)): an MSB
     * half with no LSB half of the same register before it is dropped, so
     * interleaved writes lose the first register's.
     */
    wr16(qts, b, TMAR, true, 0x1111);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0x4321);
    wr16(qts, b, TLDR, false, 0x0001);
    wr16(qts, b, TMAR, false, 0x0002);
    wr16(qts, b, TLDR, true, 0x0003);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0xdeadbeef);
    wr16(qts, b, TMAR, true, 0x0004);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0x00040002);

    /*
     * The registers outside the "must be complete" list (interface and
     * interrupt registers, bits in the lower half): the LSB half is the
     * write.
     */
    wr16(qts, b, IRQSTATUS_SET, false, 0x7);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x7);
    wr16(qts, b, IRQSTATUS_CLR, false, 0x2);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x5);
    wr16(qts, b, IRQSTATUS_CLR, true, 0x5);     /* reserved half: nothing */
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x5);
    wr16(qts, b, IRQSTATUS_RAW, false, IRQ_OVF);
    g_assert_cmphex(rd16(qts, b, IRQSTATUS_RAW, false), ==, IRQ_OVF);
    wr16(qts, b, IRQSTATUS, false, IRQ_OVF);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    wr16(qts, b, TIOCP_CFG, false, 0x4);
    g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, 0x4);
    qtest_quit(qts);
}

/* TRM 12.9.3.3.12.2: LSB16 first, atomic LSB16 + MSB16 capture of TCRR */
static void test_16bit_tcrr_capture(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(3);
    uint32_t lo, v;

    wr(qts, b, TCRR, 0x0000ff00);
    wr(qts, b, TCLR, ST | AR);
    lo = rd16(qts, b, TCRR, false);
    g_assert_cmpuint(lo, >=, 0xff00);
    g_assert_cmpuint(lo, <, 0xff40);
    /* 100 us = 1920 ticks: the counter carries into bit 16 */
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(rd16(qts, b, TCRR, true), ==, 0x0000);
    v = rd(qts, b, TCRR);
    g_assert_cmpuint(v, >=, 0x10000);
    g_assert_cmpuint(v, <, 0x10800);
    /* a 32-bit read is the live value; so is a new LSB16 + MSB16 pair */
    lo = rd16(qts, b, TCRR, false);
    g_assert_cmpuint(lo, <, 0x0800);
    g_assert_cmphex(rd16(qts, b, TCRR, true), ==, 0x0001);

    /*
     * The capture is used once, and one register at a time (the Note:
     * LSB/MSB accesses of two registers cannot be interleaved). The
     * model's choice (HW-VERIFY(dmtimer)): an MSB16 read with no capture
     * of its register gives the live upper half.
     */
    lo = rd16(qts, b, TCRR, false);             /* captures 0x0001 */
    g_assert_cmphex(rd16(qts, b, TCAR1, false), ==, 0);
    /* 3.5 ms = 67200 ticks: the upper half goes on to 2 */
    qtest_clock_step(qts, 3500 * US);
    g_assert_cmphex(rd16(qts, b, TCRR, true), ==, 0x0002);
    g_assert_cmphex(rd16(qts, b, TCAR1, true), ==, 0);
    qtest_quit(qts);
}

static void cap_pin(QTestState *qts, int pin, int level)
{
    qtest_set_irq_in(qts, "/machine/soc", "timer-io", pin, level);
}

/* TRM 12.9.3.3.12.2: "also performed for the TIMER_TCAR1 and TIMER_TCAR2" */
static void test_16bit_tcar_capture(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    uint32_t lo, v;

    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(2), 3);    /* TIMERIO3 */
    wr(qts, b, TCRR, 0x0000ff00);
    wr(qts, b, TCLR, ST | GPO_CFG | TCM(1));
    cap_pin(qts, 3, 1);                         /* rising edge: TCAR1 */
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    lo = rd16(qts, b, TCAR1, false);
    g_assert_cmpuint(lo, >=, 0xff00);
    g_assert_cmpuint(lo, <, 0xff40);
    /* a second capture, past the carry, between the two halves' reads */
    wr(qts, b, IRQSTATUS, IRQ_TCAR);
    cap_pin(qts, 3, 0);
    qtest_clock_step(qts, 100 * US);
    cap_pin(qts, 3, 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    g_assert_cmphex(rd16(qts, b, TCAR1, true), ==, 0x0000);
    v = rd(qts, b, TCAR1);
    g_assert_cmpuint(v, >=, 0x10000);
    g_assert_cmpuint(v, <, 0x10800);
    g_assert_cmphex(rd16(qts, b, TCAR1, false), ==, v & 0xffff);
    g_assert_cmphex(rd16(qts, b, TCAR1, true), ==, 0x0001);
    qtest_quit(qts);
}

/* Takes LPSC @lpsc (of power domain @pd) of the PSC at @psc to @next. */
static void lpsc_set(QTestState *qts, uint64_t psc, int pd, int lpsc,
                     uint32_t next)
{
    qtest_writel(qts, psc + 0x300 + pd * 4, 1);
    qtest_writel(qts, psc + 0xa00 + lpsc * 4,
                 (qtest_readl(qts, psc + 0xa00 + lpsc * 4) & ~0x1fu) | next);
    qtest_writel(qts, psc + 0x120, 1u << pd);
    g_assert_cmphex(qtest_readl(qts, psc + 0x800 + lpsc * 4) & 0x1f, ==,
                    next);
}

static void set_regs(QTestState *qts, uint64_t b)
{
    wr(qts, b, TIOCP_CFG, 0x4);
    wr(qts, b, IRQSTATUS_SET, 0x7);
    wr(qts, b, TLDR, 0x12345678);
    wr(qts, b, TMAR, 0x9abcdef0);
    wr(qts, b, TCRR, 0x100);
    wr(qts, b, TCLR, ST | AR);
}

static void assert_set(QTestState *qts, uint64_t b)
{
    g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, 0x4);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x7);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0x12345678);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0x9abcdef0);
    g_assert_cmphex(rd(qts, b, TCLR), ==, ST | AR);
    g_assert_cmpuint(rd(qts, b, TCRR), >=, 0x100);
}

/* sheet 241 reset values; the counter is stopped at 0 */
static void assert_reset(QTestState *qts, uint64_t b)
{
    g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, 0x8);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0);
    g_assert_cmphex(rd(qts, b, TCLR), ==, 0);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0);
}

/* TRM 5.3.2 (timer_mod_g_rst_n), 5.2.2 Tables 5-11 and 5-13 */
static void test_lpsc_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const struct {
        uint64_t psc;
        int pd, lpsc;
    } l[] = {
        { MAIN_PSC, 11, 70 }, { MAIN_PSC, 11, 71 }, { MAIN_PSC, 11, 72 },
        { MAIN_PSC, 11, 73 }, { MAIN_PSC, 0, 11 },
    };
    uint64_t t0 = TIMER(0), t1 = TIMER(1), t5 = TIMER(5), t8 = TIMER(8);
    uint64_t t19 = TIMER(19), m2 = MCU_TIMER(2), m9 = MCU_TIMER(9);
    uint64_t all[] = { t0, t1, t5, t8, t19, m2, m9 };
    uint32_t cmmr;

    /* LPSC 0 of both PSCs is in Enable from reset (alwayson) */
    for (int k = 0; k < ARRAY_SIZE(l); k++) {
        lpsc_set(qts, l[k].psc, l[k].pd, l[k].lpsc, ST_ENABLE);
    }
    for (int k = 0; k < ARRAY_SIZE(all); k++) {
        set_regs(qts, all[k]);
    }
    /* CTRL_MMR's timer controls are not the timer's: kept */
    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(8), 3);
    cmmr = qtest_readl(qts, CTRL_MMR0 + TIMER_CTRL(8));
    g_assert_cmphex(cmmr & 0x7, ==, 3);

    /* LPSC_Dmtimer_1 to SwRstDisable: TIMER1 and no other */
    lpsc_set(qts, MAIN_PSC, 11, 71, ST_SWRSTDISABLE);
    assert_reset(qts, t1);
    assert_set(qts, t0);
    assert_set(qts, t8);
    lpsc_set(qts, MAIN_PSC, 11, 71, ST_ENABLE);
    assert_reset(qts, t1);

    /* Disable (clock off, the module reset released) keeps the registers */
    lpsc_set(qts, MAIN_PSC, 11, 70, ST_DISABLE);
    assert_set(qts, t0);
    lpsc_set(qts, MAIN_PSC, 11, 70, ST_ENABLE);
    assert_set(qts, t0);
    /* SyncReset resets */
    lpsc_set(qts, MAIN_PSC, 11, 70, ST_SYNCRESET);
    assert_reset(qts, t0);
    lpsc_set(qts, MAIN_PSC, 11, 70, ST_ENABLE);

    /* LPSC_PER_spare0: TIMER8-19 */
    lpsc_set(qts, MAIN_PSC, 0, 11, ST_SWRSTDISABLE);
    assert_reset(qts, t8);
    assert_reset(qts, t19);
    assert_set(qts, t5);
    assert_set(qts, m2);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + TIMER_CTRL(8)), ==, cmmr);
    lpsc_set(qts, MAIN_PSC, 0, 11, ST_ENABLE);

    /* LPSC_main_alwayson: TIMER4-7 */
    lpsc_set(qts, MAIN_PSC, 0, 0, ST_SYNCRESET);
    assert_reset(qts, t5);
    assert_set(qts, m2);
    assert_set(qts, m9);
    lpsc_set(qts, MAIN_PSC, 0, 0, ST_ENABLE);

    /* LPSC_wkup_alwayson: the MCU timers (MCU_TIMER2: HW-VERIFY(dmtimer)) */
    set_regs(qts, t8);
    lpsc_set(qts, WKUP_PSC, 0, 0, ST_SWRSTDISABLE);
    assert_reset(qts, m2);
    assert_reset(qts, m9);
    assert_set(qts, t8);
    lpsc_set(qts, WKUP_PSC, 0, 0, ST_ENABLE);

    /* a timer is usable again after its reset */
    set_regs(qts, t1);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmpuint(rd(qts, t1, TCRR), >=, 0x100 + 1900);
    qtest_quit(qts);
}

/*
 * GENF as the functional clock. Each source's GENF runs (CPTS 64-bit
 * mode from count 0, GENFn compare 1000 counts, LENGTH 2000) while its
 * timer, started at 0 with auto-reload, counts; TIMESYNC_INTRTR0 output k
 * (MUXCNTL_k 4h + 4k, INT_ENABLE bit 16, workbook sheet 242) carries the
 * same GENF line, so its rising edges are the count the timer must show.
 * Back on CLK_SEL 0 (HFOSC0, 19.2 MHz) the timer counts time again.
 */
#define MCU_CTRL_MMR0       0x40f00000ULL
#define CLKSEL(n)           (0x8100 + 4 * (n))
#define TS_ROUTER           0x00a40000ULL
#define TS_MUXCNTL(k)       (0x4 + 4 * (k))
#define TS_INT_ENABLE       (1u << 16)
#define C_CONTROL           0x04
#define C_TS_LOAD_VAL       0x10
#define C_TS_LOAD_EN        0x14
#define C_TS_LOAD_HIGH      0x44
/* GENFn: COMP_LOW at +0, COMP_HIGH +4h, LENGTH +Ch (sheets 69/70/165) */
#define C_GENF(g)           (0xe0 + 0x20 * (g))
#define C_EN_64             0x25    /* CPTS_EN, TS_COMP_POLARITY, 64-bit */

static void test_genf_clock(void)
{
    static const struct {
        const char *what;
        uint64_t timer, clksel, cpts;
        uint32_t sel;
        int genf, ts_in;
    } src[] = {
        { "TIMER2 CPTS_GENF2", TIMER(2), CTRL_MMR0 + CLKSEL(2),
          0x310d0000ULL, 12, 2, 6 },
        { "TIMER3 CPTS_GENF3", TIMER(3), CTRL_MMR0 + CLKSEL(3),
          0x310d0000ULL, 13, 3, 7 },
        { "TIMER4 CPSW2G_CPTS_GENF0", TIMER(4), CTRL_MMR0 + CLKSEL(4),
          0x0c200000ULL + 0x3d000, 14, 0, 18 },
        { "TIMER5 CPSW9G_CPTS_GENF0", TIMER(5), CTRL_MMR0 + CLKSEL(5),
          0x0c000000ULL + 0x3d000, 15, 0, 14 },
        { "MCU_TIMER1 CPSW_GENF0", MCU_TIMER(1), MCU_CTRL_MMR0 + CLKSEL(1),
          0x46000000ULL + 0x3d000, 6, 0, 16 },
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out(qts, "/machine/soc/timesync-intr");
    for (int k = 0; k < ARRAY_SIZE(src); k++) {
        uint64_t c = src[k].cpts, t = src[k].timer;
        uint32_t raises, n;

        g_test_message("%s", src[k].what);
        qtest_writel(qts, TS_ROUTER + TS_MUXCNTL(k),
                     TS_INT_ENABLE | src[k].ts_in);
        qtest_writel(qts, src[k].clksel, src[k].sel);
        g_assert_cmphex(qtest_readl(qts, src[k].clksel), ==, src[k].sel);
        wr(qts, t, TCLR, ST | AR);
        /* no GENF yet: the timer stands still */
        qtest_clock_step(qts, 100 * US);
        g_assert_cmpuint(rd(qts, t, TCRR), ==, 0);
        /* the GENF output runs */
        qtest_writel(qts, c + C_CONTROL, C_EN_64);
        qtest_writel(qts, c + C_TS_LOAD_HIGH, 0);
        qtest_writel(qts, c + C_TS_LOAD_VAL, 0);
        qtest_writel(qts, c + C_TS_LOAD_EN, 1);
        qtest_writel(qts, c + C_GENF(src[k].genf) + 4, 0);
        qtest_writel(qts, c + C_GENF(src[k].genf), 1000);
        qtest_writel(qts, c + C_GENF(src[k].genf) + 0xc, 2000);
        qtest_clock_step(qts, 2000 * US);
        raises = qtest_get_irq_raises(qts, k);
        n = rd(qts, t, TCRR);
        g_assert_cmpuint(raises, >=, 10);
        g_assert_cmpuint(n, ==, raises);
        /* CLK_SEL 0: time again (19.2 MHz), GENF edges no longer count */
        qtest_writel(qts, src[k].clksel, 0);
        qtest_clock_step(qts, 100 * US);
        g_assert_cmpuint(rd(qts, t, TCRR), >=, n + 1918);
        g_assert_cmpuint(rd(qts, t, TCRR), <=, n + 1922);
        wr(qts, t, TCLR, 0);
        qtest_writel(qts, c + C_GENF(src[k].genf) + 0xc, 0);
        qtest_writel(qts, c + C_CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TIMER16-19_CLKSEL AFS_SRC_EN (sheet 76 CTRL_MMR0 TIMERn_CLKSEL 8100h +
 * 4n: AFS_SRC_EN 23 "Use AFS input selected by afs_src_sel value",
 * AFS_SRC_SEL 19:16, 2m McASPm_AFSR, 2m + 1 McASPm_AFSX, 10-15 "0"; for
 * TIMER17 and TIMER19 overridden by TIMERn_CTRL CASCADE_EN): the timer
 * counts the selected frame sync pin's rising edges, here driven from
 * outside through the SoC's "mcasp-afsx" / "mcasp-afsr" inputs.
 */
#define AFS_SRC_EN          (1u << 23)
#define AFS_SRC_SEL(v)      ((v) << 16)
#define CASCADE_EN          (1u << 8)

static void afs_pulses(QTestState *qts, const char *pin, int m, int n)
{
    for (int k = 0; k < n; k++) {
        qtest_set_irq_in(qts, "/machine/soc", pin, m, 1);
        qtest_clock_step(qts, US);
        qtest_set_irq_in(qts, "/machine/soc", pin, m, 0);
        qtest_clock_step(qts, US);
    }
}

static void test_afs_clock(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t n;

    /* TIMER16 on McASP1_AFSX (3): ten rising edges, ten counts */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(16), AFS_SRC_EN | AFS_SRC_SEL(3));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(16)), ==,
                    AFS_SRC_EN | AFS_SRC_SEL(3));
    wr(qts, TIMER(16), TCLR, ST | AR);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmpuint(rd(qts, TIMER(16), TCRR), ==, 0);
    afs_pulses(qts, "mcasp-afsx", 1, 10);
    g_assert_cmpuint(rd(qts, TIMER(16), TCRR), ==, 10);
    /* another pin's edges do not count: McASP1_AFSR, McASP2_AFSX */
    afs_pulses(qts, "mcasp-afsr", 1, 4);
    afs_pulses(qts, "mcasp-afsx", 2, 4);
    g_assert_cmpuint(rd(qts, TIMER(16), TCRR), ==, 10);
    /* AFS_SRC_SEL 2: McASP1_AFSR now counts */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(16), AFS_SRC_EN | AFS_SRC_SEL(2));
    afs_pulses(qts, "mcasp-afsr", 1, 5);
    g_assert_cmpuint(rd(qts, TIMER(16), TCRR), ==, 15);
    /* AFS_SRC_SEL 10: "0", nothing counts */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(16), AFS_SRC_EN | AFS_SRC_SEL(10));
    afs_pulses(qts, "mcasp-afsr", 1, 3);
    afs_pulses(qts, "mcasp-afsx", 4, 3);
    g_assert_cmpuint(rd(qts, TIMER(16), TCRR), ==, 15);
    /* AFS_SRC_EN 0: CLK_SEL 0's clock again (19.2 MHz) */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(16), AFS_SRC_SEL(3));
    qtest_clock_step(qts, 100 * US);
    n = rd(qts, TIMER(16), TCRR);
    g_assert_cmpuint(n, >=, 15 + 1918);
    g_assert_cmpuint(n, <=, 15 + 1922 + 40);
    wr(qts, TIMER(16), TCLR, 0);

    /* TIMER17 on McASP4_AFSX (9) counts it ... */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(17), AFS_SRC_EN | AFS_SRC_SEL(9));
    wr(qts, TIMER(17), TCLR, ST | AR);
    afs_pulses(qts, "mcasp-afsx", 4, 6);
    g_assert_cmpuint(rd(qts, TIMER(17), TCRR), ==, 6);
    /* ... until CASCADE_EN: TIMER16's PWM (stopped) is its clock */
    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(17), CASCADE_EN);
    afs_pulses(qts, "mcasp-afsx", 4, 6);
    g_assert_cmpuint(rd(qts, TIMER(17), TCRR), ==, 6);
    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(17), 0);
    afs_pulses(qts, "mcasp-afsx", 4, 2);
    g_assert_cmpuint(rd(qts, TIMER(17), TCRR), ==, 8);
    wr(qts, TIMER(17), TCLR, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dmtimer-gaps/16bit-halves", test_16bit_halves);
    qtest_add_func("/j784s4-dmtimer-gaps/16bit-tcrr-capture",
                   test_16bit_tcrr_capture);
    qtest_add_func("/j784s4-dmtimer-gaps/16bit-tcar-capture",
                   test_16bit_tcar_capture);
    qtest_add_func("/j784s4-dmtimer-gaps/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-dmtimer-gaps/genf-clock", test_genf_clock);
    qtest_add_func("/j784s4-dmtimer-gaps/afs-clock", test_afs_clock);
    return g_test_run();
}
