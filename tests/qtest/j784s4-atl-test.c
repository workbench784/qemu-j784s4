/*
 * QTest: TI J784S4 ATL0, the Audio Tracking Logic (TRM SPRUJ52E 12.5.1,
 * register sheet 4_atl0; model hw/misc/ti-j784s4-atl.c)
 *
 * The 29 registers' resets and access masks, read-only REVISION and
 * BBSR, the ATCLK output (core / (INT_DIV + 1) adjusted by PPMR, gated by
 * SWEN, core clock by PCLKMUX), the measuring circuit (BBSR from the
 * AWSMUX/BWSMUX-selected port edges), SWEN's forcing of the measuring
 * state, and the LPSC module reset (PSC0 LPSC 4). The device-level word
 * select muxes before ports 0-3 (CTRL_MMR0 ATL_AWSn_SEL / ATL_BWSn_SEL,
 * TRM 5.5.2.3, sheet 76): their resets and masks, each source (McASP
 * AFSX/AFSR pads, AUDIO_EXT_REFCLK pads, tied-0 values), a McASP driving
 * its AFSX pin as a GPIO, and the pads' levels reaching McASP PDIN.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define ATL         0x031F0000ull
#define REVISION    0x000
#define INST(i)     (0x200 + 0x80 * (i))
#define PPMR        0x00
#define BBSR        0x04
#define ATLCR       0x08
#define SWEN        0x10
#define BWSMUX      0x14
#define AWSMUX      0x18
#define PCLKMUX     0x1C

#define ATL_PATH    "/machine/soc/atl0"
#define SOC_PATH    "/machine/soc"

/* CTRL_MMR0 (sheet 76): the ATL word select muxes, partition 2 */
#define CTRL_MMR0           0x00100000ull
#define BWS_SEL(n)          (CTRL_MMR0 + 0x82A0 + 4 * (n))
#define AWS_SEL(n)          (CTRL_MMR0 + 0x82B0 + 4 * (n))
#define AUDIO_REFCLK(n)     (CTRL_MMR0 + 0x82E0 + 4 * (n))
#define LOCK2_KICK0         (CTRL_MMR0 + 0x9008)
#define LOCK2_KICK1         (CTRL_MMR0 + 0x900C)
#define MCASP(n)            (0x02B00000ull + 0x10000ull * (n))
#define MCASP_PFUNC         0x10
#define MCASP_PDIR          0x14
#define MCASP_PDIN          0x1C    /* write: PDSET */
#define MCASP_PDCLR         0x20
#define MCASP_AFSX          (1u << 28)
#define MCASP_AFSR          (1u << 31)
#define VBUS_HZ     250000000ull
#define ATL_CLK_HZ  294912000ull

static const struct {
    uint32_t off, reset, mask;
} regs[] = {
    { PPMR, 0, 0x81FF }, { BBSR, 0, 0 }, { ATLCR, 0x18, 0x3F },
    { SWEN, 0, 1 }, { BWSMUX, 0, 0xF }, { AWSMUX, 0, 0xF },
    { PCLKMUX, 0, 1 },
};

static uint32_t rd(QTestState *q, int i, uint32_t off)
{
    return qtest_readl(q, ATL + INST(i) + off);
}

static void wr(QTestState *q, int i, uint32_t off, uint32_t v)
{
    qtest_writel(q, ATL + INST(i) + off, v);
}

static uint64_t atclk_period(QTestState *q, int i)
{
    g_autofree char *path = g_strdup_printf(ATL_PATH "/atclk%d", i);
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-get', 'arguments':"
                         " { 'path': %s, 'property': 'qtest-clock-period'} }",
                         path);
    uint64_t p;

    g_assert_false(qdict_haskey(r, "error"));
    p = qdict_get_int(r, "return");
    qobject_unref(r);
    return p;
}

/* expected period (2^-32 ns) for the core, divider and PPMR */
static double want_period(uint64_t core, uint32_t div, uint32_t ppmr)
{
    double ppm = (ppmr & 0x1FF) / 1048576.0;
    double f = (double)core / (div + 1) * (ppmr & 0x8000 ? 1 - ppm : 1 + ppm);

    return 4294967296.0 * 1e9 / f;
}

static void assert_period(QTestState *q, int i, uint64_t core, uint32_t div,
                          uint32_t ppmr)
{
    double w = want_period(core, div, ppmr);
    double d = (double)atclk_period(q, i) - w;

    g_assert_cmpfloat(d < 0 ? -d : d, <=, 1.0);
}

static void aws(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, ATL_PATH, "aws", n, level);
}

static void bws(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, ATL_PATH, "bws", n, level);
}

static void test_resets_masks(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    g_assert_cmphex(qtest_readl(q, ATL + REVISION), ==, 0x0A072100);
    qtest_writel(q, ATL + REVISION, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(q, ATL + REVISION), ==, 0x0A072100);
    for (int i = 0; i < 4; i++) {
        for (int r = 0; r < ARRAY_SIZE(regs); r++) {
            g_assert_cmphex(rd(q, i, regs[r].off), ==, regs[r].reset);
        }
    }
    /* masks, per instance, instances independent; SWEN left 0 */
    for (int i = 0; i < 4; i++) {
        for (int r = 0; r < ARRAY_SIZE(regs); r++) {
            if (regs[r].off == SWEN) {
                continue;
            }
            wr(q, i, regs[r].off, 0xFFFFFFFF);
            g_assert_cmphex(rd(q, i, regs[r].off), ==, regs[r].mask);
            for (int j = 0; j < 4; j++) {
                if (j != i) {
                    g_assert_cmphex(rd(q, j, regs[r].off), ==,
                                    regs[r].reset);
                }
            }
            wr(q, i, regs[r].off, regs[r].reset);
        }
    }
    wr(q, 2, SWEN, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, 2, SWEN), ==, 1);
    /* BBSR is read-only */
    wr(q, 2, BBSR, 0x1234);
    g_assert_cmphex(rd(q, 2, BBSR), ==, 0);
    /* reserved offsets read 0 */
    g_assert_cmphex(qtest_readl(q, ATL + 0x100), ==, 0);
    g_assert_cmphex(qtest_readl(q, ATL + INST(1) + 0x0C), ==, 0);
    qtest_quit(q);
}

static void test_atclk(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    /* stopped while SWEN = 0, also with a divider written */
    for (int i = 0; i < 4; i++) {
        g_assert_cmpuint(atclk_period(q, i), ==, 0);
    }
    wr(q, 0, ATLCR, 4);
    g_assert_cmpuint(atclk_period(q, 0), ==, 0);
    /* Linux's order: divider, then SWEN; vbus_clk core by default */
    wr(q, 0, SWEN, 1);
    assert_period(q, 0, VBUS_HZ, 4, 0);
    g_assert_cmphex(rd(q, 0, ATLCR), ==, 4);    /* kept over SWEN */
    /* reset INT_DIV 24 is divide-by-25 */
    wr(q, 1, SWEN, 1);
    assert_period(q, 1, VBUS_HZ, 24, 0);
    g_assert_cmpuint(atclk_period(q, 2), ==, 0);
    /* PCLKMUX: atl_clk */
    wr(q, 0, PCLKMUX, 1);
    assert_period(q, 0, ATL_CLK_HZ, 4, 0);
    assert_period(q, 1, VBUS_HZ, 24, 0);
    /* PPM: speed up, slow down by PPM_SET / 2^20 */
    wr(q, 0, PPMR, 511);
    assert_period(q, 0, ATL_CLK_HZ, 4, 511);
    g_assert_cmpuint(atclk_period(q, 0), <,
                     (uint64_t)want_period(ATL_CLK_HZ, 4, 0));
    wr(q, 0, PPMR, 0x8000 | 300);
    assert_period(q, 0, ATL_CLK_HZ, 4, 0x8000 | 300);
    g_assert_cmpuint(atclk_period(q, 0), >,
                     (uint64_t)want_period(ATL_CLK_HZ, 4, 0));
    /* INT_DIV 0: divide by 1; CLK_DIV_SEL does not touch ATCLK */
    wr(q, 0, ATLCR, 0x20);
    assert_period(q, 0, ATL_CLK_HZ, 0, 0x8000 | 300);
    /* SWEN = 0 stops it again */
    wr(q, 0, SWEN, 0);
    g_assert_cmpuint(atclk_period(q, 0), ==, 0);
    assert_period(q, 1, VBUS_HZ, 24, 0);
    qtest_quit(q);
}

static void test_bbsr(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, 3, AWSMUX, 3);
    wr(q, 3, BWSMUX, 5);
    /* disabled: edges measure nothing */
    aws(q, 3, 1);
    qtest_clock_step(q, 100);
    bws(q, 5, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 0);
    aws(q, 3, 0);
    bws(q, 5, 0);

    wr(q, 3, SWEN, 1);
    /* a BWS edge with no AWS edge before it: nothing */
    bws(q, 5, 1);
    bws(q, 5, 0);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 0);
    /* AWS -> 100 ns -> BWS: 25 vbus_clk cycles */
    aws(q, 3, 1);
    qtest_clock_step(q, 100);
    bws(q, 4, 1);                   /* not the selected BWS */
    aws(q, 2, 1);                   /* not the selected AWS */
    g_assert_cmphex(rd(q, 3, BBSR), ==, 0);
    bws(q, 5, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 25);
    /* a level held high is not a new edge */
    qtest_clock_step(q, 50);
    bws(q, 5, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 25);
    aws(q, 3, 0);
    bws(q, 5, 0);
    /* atl_clk core, 1 ms: 294912 cycles, modulo 2^16 = 32768 */
    wr(q, 3, PCLKMUX, 1);
    aws(q, 3, 1);
    qtest_clock_step(q, 1000000);
    bws(q, 5, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 294912 & 0xFFFF);
    aws(q, 3, 0);
    bws(q, 5, 0);
    /* other instances saw nothing */
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(q, i, BBSR), ==, 0);
    }
    /* SWEN = 0 forces BBSR to 0 and drops a measurement in progress */
    aws(q, 3, 1);
    wr(q, 3, SWEN, 0);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 0);
    wr(q, 3, SWEN, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 0);
    qtest_clock_step(q, 100);
    bws(q, 5, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 0);
    /* the software registers kept their values */
    g_assert_cmphex(rd(q, 3, AWSMUX), ==, 3);
    g_assert_cmphex(rd(q, 3, BWSMUX), ==, 5);
    g_assert_cmphex(rd(q, 3, PCLKMUX), ==, 1);
    qtest_quit(q);
}

static bool lpsc_set(QTestState *q, uint32_t next)
{
    const uint64_t psc = 0x00400000;    /* PSC0; ATL0: PD 0, LPSC 4 */

    qtest_writel(q, psc + 0x300, 1);
    qtest_writel(q, psc + 0xa00 + 4 * 4,
                 (qtest_readl(q, psc + 0xa00 + 4 * 4) & ~0x1fu) | next);
    qtest_writel(q, psc + 0x120, 1);
    return (qtest_readl(q, psc + 0x800 + 4 * 4) & 0x1f) == next;
}

static void test_lpsc_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    g_assert_true(lpsc_set(q, 3));
    for (uint32_t st = 0; st <= 2; st++) {
        bool reset = st < 2;    /* SwRstDisable, SyncReset; not Disable */

        for (int i = 0; i < 4; i++) {
            wr(q, i, PPMR, 0x8123);
            wr(q, i, ATLCR, 0x25);
            wr(q, i, AWSMUX, 7);
            wr(q, i, SWEN, 1);
        }
        g_assert_true(lpsc_set(q, st));
        g_assert_true(lpsc_set(q, 3));
        for (int i = 0; i < 4; i++) {
            g_assert_cmphex(rd(q, i, PPMR), ==, reset ? 0 : 0x8123);
            g_assert_cmphex(rd(q, i, ATLCR), ==, reset ? 0x18 : 0x25);
            g_assert_cmphex(rd(q, i, AWSMUX), ==, reset ? 0 : 7);
            g_assert_cmphex(rd(q, i, SWEN), ==, reset ? 0 : 1);
            if (reset) {
                g_assert_cmpuint(atclk_period(q, i), ==, 0);
            }
        }
    }
    qtest_quit(q);
}

static void test_system_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    QDict *r;

    wr(q, 1, ATLCR, 3);
    wr(q, 1, SWEN, 1);
    r = qtest_qmp(q, "{ 'execute': 'system_reset' }");
    qobject_unref(r);
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(rd(q, 1, ATLCR), ==, 0x18);
    g_assert_cmphex(rd(q, 1, SWEN), ==, 0);
    g_assert_cmpuint(atclk_period(q, 1), ==, 0);
    qtest_quit(q);
}

static void pin(QTestState *q, const char *name, int n, int level)
{
    qtest_set_irq_in(q, SOC_PATH, name, n, level);
}

static QTestState *ws_init(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, LOCK2_KICK0, 0x68EF3490);
    qtest_writel(q, LOCK2_KICK1, 0xD172BC5A);
    for (int i = 0; i < 4; i++) {
        wr(q, i, AWSMUX, i);    /* port i: device mux i */
        wr(q, i, BWSMUX, i);
        wr(q, i, SWEN, 1);
    }
    return q;
}

/* ATL @i's BBSR after AWS pad @a rises, 100 ns, BWS pad @b rises */
static uint32_t measure(QTestState *q, int i, const char *a, int an,
                        const char *b, int bn)
{
    uint32_t v;

    wr(q, i, SWEN, 0);          /* BBSR to 0 */
    wr(q, i, SWEN, 1);
    pin(q, a, an, 1);
    qtest_clock_step(q, 100);
    pin(q, b, bn, 1);
    v = rd(q, i, BBSR);
    pin(q, a, an, 0);
    pin(q, b, bn, 0);
    return v;
}

static void test_ws_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, LOCK2_KICK0, 0x68EF3490);
    qtest_writel(q, LOCK2_KICK1, 0xD172BC5A);
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(q, AWS_SEL(n)), ==, 0);
        g_assert_cmphex(qtest_readl(q, BWS_SEL(n)), ==, 0);
        qtest_writel(q, AWS_SEL(n), 0xFFFFFFFF);
        qtest_writel(q, BWS_SEL(n), 0xFFFFFFFF);
        g_assert_cmphex(qtest_readl(q, AWS_SEL(n)), ==, 0x1F);
        g_assert_cmphex(qtest_readl(q, BWS_SEL(n)), ==, 0x1F);
        /* the proxy copy (+0x2000) is the same register */
        qtest_writel(q, AWS_SEL(n) + 0x2000, 0x18 + (n & 1));
        g_assert_cmphex(qtest_readl(q, AWS_SEL(n)), ==, 0x18 + (n & 1));
    }
    qtest_quit(q);
}

static void test_ws_sources(void)
{
    QTestState *q = ws_init();

    /* reset: mux 0 is McASP0 AFSX (AWS), McASP0 AFSR (BWS) */
    g_assert_cmphex(measure(q, 0, "mcasp-afsx", 0, "mcasp-afsr", 0), ==, 25);
    /* mux 1 also resets to McASP0's pads */
    g_assert_cmphex(measure(q, 1, "mcasp-afsx", 0, "mcasp-afsr", 0), ==, 25);
    /* AWS 0-4 and 12-16: McASPn AFSX; BWS 0-4 AFSR, 12-16 AFSX */
    for (int m = 0; m < 5; m++) {
        qtest_writel(q, AWS_SEL(2), m);
        qtest_writel(q, BWS_SEL(2), m);
        g_assert_cmphex(measure(q, 2, "mcasp-afsx", m, "mcasp-afsr", m),
                        ==, 25);
        /* another McASP's pads do nothing */
        g_assert_cmphex(measure(q, 2, "mcasp-afsx", (m + 1) % 5,
                                "mcasp-afsr", m), ==, 0);
        qtest_writel(q, AWS_SEL(2), 12 + m);
        qtest_writel(q, BWS_SEL(2), 0x18);
        g_assert_cmphex(measure(q, 2, "mcasp-afsx", m, "audio-ext-refclk", 0),
                        ==, 25);
        qtest_writel(q, AWS_SEL(2), 0x19);
        qtest_writel(q, BWS_SEL(2), 12 + m);
        g_assert_cmphex(measure(q, 2, "audio-ext-refclk", 1, "mcasp-afsx", m),
                        ==, 25);
        /* BWS 0-4 is AFSR, not AFSX */
        qtest_writel(q, BWS_SEL(2), m);
        g_assert_cmphex(measure(q, 2, "audio-ext-refclk", 1, "mcasp-afsx", m),
                        ==, 0);
    }
    /* tied-0 values: 5-11, 17-23, 26-31 */
    qtest_writel(q, AWS_SEL(3), 0x18);
    for (uint32_t v = 5; v < 32; v++) {
        if ((v >= 12 && v <= 16) || v == 24 || v == 25) {
            continue;
        }
        qtest_writel(q, BWS_SEL(3), v);
        for (int m = 0; m < 5; m++) {
            g_assert_cmphex(measure(q, 3, "audio-ext-refclk", 0,
                                    "mcasp-afsx", m), ==, 0);
            g_assert_cmphex(measure(q, 3, "audio-ext-refclk", 0,
                                    "mcasp-afsr", m), ==, 0);
        }
        g_assert_cmphex(measure(q, 3, "audio-ext-refclk", 0,
                                "audio-ext-refclk", 1), ==, 0);
    }
    /* an AUDIO_EXT_REFCLK pad set as an output (CLKOUT_EN) gives 0 */
    qtest_writel(q, BWS_SEL(3), 0x19);
    g_assert_cmphex(measure(q, 3, "audio-ext-refclk", 0,
                            "audio-ext-refclk", 1), ==, 25);
    qtest_writel(q, AUDIO_REFCLK(1), 0x8018);
    g_assert_cmphex(measure(q, 3, "audio-ext-refclk", 0,
                            "audio-ext-refclk", 1), ==, 0);
    qtest_writel(q, AUDIO_REFCLK(1), 0x1F);
    g_assert_cmphex(measure(q, 3, "audio-ext-refclk", 0,
                            "audio-ext-refclk", 1), ==, 25);
    /* a WD_SEL change onto a high source is a rising edge */
    wr(q, 3, SWEN, 0);
    wr(q, 3, SWEN, 1);
    qtest_writel(q, AWS_SEL(3), 0);
    pin(q, "audio-ext-refclk", 0, 1);
    qtest_writel(q, AWS_SEL(3), 0x18);
    qtest_clock_step(q, 100);
    pin(q, "audio-ext-refclk", 1, 1);
    g_assert_cmphex(rd(q, 3, BBSR), ==, 25);
    pin(q, "audio-ext-refclk", 0, 0);
    pin(q, "audio-ext-refclk", 1, 0);
    qtest_quit(q);
}

static void test_ws_mcasp(void)
{
    QTestState *q = ws_init();

    /* the pads' levels reach McASP PDIN (pins inputs: PFUNC/PDIR 0) */
    pin(q, "mcasp-afsx", 1, 1);
    pin(q, "mcasp-afsr", 1, 1);
    g_assert_cmphex(qtest_readl(q, MCASP(1) + MCASP_PDIN) &
                    (MCASP_AFSX | MCASP_AFSR), ==, MCASP_AFSX | MCASP_AFSR);
    pin(q, "mcasp-afsx", 1, 0);
    pin(q, "mcasp-afsr", 1, 0);
    g_assert_cmphex(qtest_readl(q, MCASP(1) + MCASP_PDIN) &
                    (MCASP_AFSX | MCASP_AFSR), ==, 0);
    /* McASP1 drives AFSX as a GPIO: ATL0's AWS (ATL_AWS0_SEL = 1) */
    qtest_writel(q, AWS_SEL(0), 1);
    qtest_writel(q, BWS_SEL(0), 0x18);
    qtest_writel(q, MCASP(1) + MCASP_PFUNC, MCASP_AFSX);
    qtest_writel(q, MCASP(1) + MCASP_PDIR, MCASP_AFSX);
    wr(q, 0, SWEN, 0);
    wr(q, 0, SWEN, 1);
    qtest_writel(q, MCASP(1) + MCASP_PDIN, MCASP_AFSX);     /* PDSET */
    qtest_clock_step(q, 100);
    pin(q, "audio-ext-refclk", 0, 1);
    g_assert_cmphex(rd(q, 0, BBSR), ==, 25);
    pin(q, "audio-ext-refclk", 0, 0);
    qtest_writel(q, MCASP(1) + MCASP_PDCLR, MCASP_AFSX);
    /* driven low again: a later pad edge is a new AWS edge */
    g_assert_cmphex(measure(q, 0, "mcasp-afsx", 1, "audio-ext-refclk", 0),
                    ==, 25);
    /* AFSR driven as a GPIO feeds a BWS mux (ATL_BWS1_SEL = 1) */
    qtest_writel(q, BWS_SEL(1), 1);
    qtest_writel(q, AWS_SEL(1), 0x19);
    qtest_writel(q, MCASP(1) + MCASP_PFUNC, MCASP_AFSR);
    qtest_writel(q, MCASP(1) + MCASP_PDIR, MCASP_AFSR);
    wr(q, 1, SWEN, 0);
    wr(q, 1, SWEN, 1);
    pin(q, "audio-ext-refclk", 1, 1);
    qtest_clock_step(q, 100);
    qtest_writel(q, MCASP(1) + MCASP_PDIN, MCASP_AFSR);     /* PDSET */
    g_assert_cmphex(rd(q, 1, BBSR), ==, 25);
    qtest_quit(q);
}

static void test_ws_reset(void)
{
    QTestState *q = ws_init();
    QDict *r;

    qtest_writel(q, AWS_SEL(2), 0x18);
    r = qtest_qmp(q, "{ 'execute': 'system_reset' }");
    qobject_unref(r);
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(qtest_readl(q, AWS_SEL(2)), ==, 0);
    /* back on McASP0 AFSX after the reset */
    wr(q, 2, AWSMUX, 2);
    wr(q, 2, BWSMUX, 2);
    wr(q, 2, SWEN, 1);
    g_assert_cmphex(measure(q, 2, "audio-ext-refclk", 0, "mcasp-afsr", 0),
                    ==, 0);
    g_assert_cmphex(measure(q, 2, "mcasp-afsx", 0, "mcasp-afsr", 0), ==, 25);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-atl/resets-masks", test_resets_masks);
    qtest_add_func("/j784s4-atl/atclk", test_atclk);
    qtest_add_func("/j784s4-atl/bbsr", test_bbsr);
    qtest_add_func("/j784s4-atl/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-atl/system-reset", test_system_reset);
    qtest_add_func("/j784s4-atl/ws-regs", test_ws_regs);
    qtest_add_func("/j784s4-atl/ws-sources", test_ws_sources);
    qtest_add_func("/j784s4-atl/ws-mcasp", test_ws_mcasp);
    qtest_add_func("/j784s4-atl/ws-reset", test_ws_reset);
    return g_test_run();
}
