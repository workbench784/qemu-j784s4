/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * qtest for the J784S4 VPAC0 / VPAC1 subsystem-level registers outside the
 * accelerators: VPAC_REGS, the INTD (CP_INTD) and the HTS scheduler
 * (hw/misc/ti-j784s4-vpac.c).  The CTSET2 at +0x2000 is the ti-k3-ctset2
 * model, measured by j784s4-ctset2-test (instances vpac0 / vpac1).
 *
 * The register rows are the model's own generated table
 * (hw/misc/ti-j784s4-vpac-regs.c.inc from TI's
 * register workbook J784S4_Registers_Public_20250808 sheet 248_VPAC0):
 * every word's reset and access masks, and the 81 HTS schedulers with their
 * HOP and producer-socket registers.
 *
 * - resets: every word of VPAC_REGS, INTD and HTS of both instances reads
 *   TI's reset (W-only bits 0), at power-on and after a system reset that
 *   follows the cases below.
 * - intd-views: for both instances, the level and pulse sets of the six
 *   lines and eight groups: ENABLE (W1TS) / ENABLE_CLR (W1TC) and STATUS
 *   (W1TS, software set) / STATUS_CLR (W1TC) are set and clear views of
 *   one register each, only TI's bits take a write, and line n
 *   (VPAC_LEVEL_OUT_n: GIC SPI 168 + n / 622 + n) is high exactly while
 *   STATUS & ENABLE of its sets is non-zero.
 * - hts-schedulers: each of the 81 schedulers alone on a pipeline: STATE
 *   1 while the pipeline runs and 0 after, every enabled producer socket's
 *   COUNT loaded with COUNT_PRELOAD at the start and COUNT_POSTLOAD at the
 *   end (a disabled socket's COUNT untouched), TDONE_COUNT = the head of
 *   pipe's HOP_THREAD_COUNT, PIPE_DONE, the TDONE event of the HWAs with an
 *   accelerator, and PAUSE holding the pipeline until it is cleared.
 * - hts-watchdog: the HTS watchdog of each HWA with an accelerator behind
 *   it (HWA0, 2, 4, 5, 6) whose block is gated: WDTIMER_STATUS and the
 *   WATCHDOGTIMER_ERR event after 64K (WDTIMER_MODE 0) or 128K (1) cycles
 *   of the 720 MHz MAIN_CLK, none when not enabled.
 * - hts-pattern-adapter: every producer socket with a pattern adapter (78
 *   of the 28 schedulers that have one): with PAm_CONTROL PA_ENABLE and
 *   PA_BUF_CNTL, PAm_PRODCOUNT PA_PSCOUNT takes COUNT_PRELOAD at the start
 *   and COUNT_POSTLOAD at the end and PRODm_COUNT COUNT keeps its value;
 *   with only one of the two bits COUNT is loaded as without an adapter and
 *   PA_PSCOUNT keeps its value; PAm_CONTROL stores its 23 bits,
 *   PA_COUNT_DEC its 6, PA_PSCOUNT takes no write; HTS DBG_CAP reads TI's
 *   constant 0x00d00020 and ignores writes.
 * - intd-map: the INTD event map written out from sheet 248's field lists
 *   (not from the generated table): for both instances, every line 0-5 and
 *   both sets, a write of all ones to ENABLE / STATUS of group k reads back
 *   exactly TI's event bits of k, the same for every line and set; every
 *   bit TI lists as RESERVED reads 0, and the R-only SPARE_PEND status bits
 *   (group 3, 19:16) read 0 though their ENABLE bits store (TRM 6.7.2.4).
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

typedef struct TIVpacRegDesc {
    uint32_t off;
    uint32_t reset;
    uint32_t rw;
    uint32_t w1c;
    uint32_t w1s;
    uint32_t wo;
    uint32_t ro;
    uint32_t stride;
    uint32_t count;
    uint32_t stride2;
    uint32_t count2;
} TIVpacRegDesc;

typedef struct TIVpacHtsSched {
    uint8_t dma;
    uint16_t num;
    uint32_t ctl;
    uint32_t hop;
    uint8_t nprod;
    uint32_t prod_ctl[12];
    uint32_t prod_cnt[12];
    uint16_t pa;
} TIVpacHtsSched;

#include "../../hw/misc/ti-j784s4-vpac-regs.c.inc"

#define GIC_PATH        "/machine/soc/gic"
#define FRAME_NS        100000          /* the model's frame-ns default */

static const struct {
    uint64_t base;
    int spi;
} vpacs[] = {
    { 0x03800000ULL, 168 },
    { 0x03c00000ULL, 622 },
};

/* the word ranges of this test: VPAC_REGS, INTD, HTS */
static const struct {
    uint32_t lo, hi;
} ranges[] = {
    { 0x000000, 0x001fff }, { 0x004000, 0x004fff }, { 0x010000, 0x01ffff },
};

#define ENABLE          0x000004
#define   EN_VISS0      BIT(0)
#define   EN_LDC0       BIT(2)
#define   EN_MSC        BIT(4)
#define   EN_NF         BIT(5)
#define INTD_EN(s, n, k)  (0x004100 + (s) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_ST(s, n, k)  (0x004500 + (s) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_CLR        0x200
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define SCH_EN          BIT(0)
#define SCH_PAUSE       BIT(6)
#define SCH_STATE(v)    extract32(v, 7, 4)
#define HOP_HOP         BIT(0)
#define HOP_TDONE_EN    BIT(16)
#define HOP_TDONE(v)    extract32(v, 17, 13)
#define PROD_EN         BIT(0)
#define COUNT(v)        extract32(v, 19, 13)
#define WDT_EN          BIT(0)
#define WDT_STATUS      BIT(1)
#define WDT_MODE        BIT(2)
#define LDC_CTRL        0x020008
#define LDC_CFG         0x02000c
#define   LDC_CNTU_MODE BIT(2)
#define MSC_CONTROL     0x0c0004
#define MSC_SRC_BUF_BA(t, k) (0x0c0820 + (t) * 0x20 + (k) * 4)
#define MSC_DST_BUF_CFG(j) (0x0c0850 + (j) * 0x10)
#define MSC_DST_BUF_BA(j) (0x0c085c + (j) * 0x10)
#define   BUF_EN        BIT(31)
#define   THREAD_MAP_1  BIT(7)
#define EV_HTS          3
#define EV_PIPE_DONE(p) BIT(p)

/* The HWAs with an accelerator: TDONE and WATCHDOGTIMER_ERR (group 3) */
static const struct {
    int hwa, tdone, wdt;
    uint32_t gate;              /* its VPAC_REGS ENABLE bit */
} accel[] = {
    { 0, 7, 20, EN_VISS0 }, { 2, 9, 22, EN_LDC0 }, { 4, 11, 24, EN_MSC },
    { 5, 12, 25, EN_MSC }, { 6, 13, 26, EN_NF },
};

static uint32_t rd(QTestState *q, uint64_t b, uint32_t off)
{
    return qtest_readl(q, b + off);
}

static void wr(QTestState *q, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(q, b + off, v);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static bool in_ranges(uint32_t off)
{
    for (int i = 0; i < ARRAY_SIZE(ranges); i++) {
        if (off >= ranges[i].lo && off <= ranges[i].hi) {
            return true;
        }
    }
    return false;
}

static const TIVpacRegDesc *desc_of(uint32_t off)
{
    for (int i = 0; i < ARRAY_SIZE(ti_vpac_regs); i++) {
        const TIVpacRegDesc *d = &ti_vpac_regs[i];

        for (uint32_t j = 0; j < d->count; j++) {
            for (uint32_t k = 0; k < d->count2; k++) {
                if (d->off + j * d->stride + k * d->stride2 == off) {
                    return d;
                }
            }
        }
    }
    g_assert_not_reached();
}

static void check_resets(QTestState *q, uint64_t b)
{
    unsigned n = 0;

    for (int i = 0; i < ARRAY_SIZE(ti_vpac_regs); i++) {
        const TIVpacRegDesc *d = &ti_vpac_regs[i];

        if (!in_ranges(d->off)) {
            continue;
        }
        for (uint32_t j = 0; j < d->count; j++) {
            for (uint32_t k = 0; k < d->count2; k++) {
                uint32_t off = d->off + j * d->stride + k * d->stride2;
                uint32_t v = rd(q, b, off);

                if (v != (d->reset & ~d->wo)) {
                    fprintf(stderr, "offset 0x%06x: 0x%08x, TI 0x%08x\n",
                            off, v, d->reset & ~d->wo);
                }
                g_assert_cmphex(v, ==, d->reset & ~d->wo);
                n++;
            }
        }
    }
    /* VPAC_REGS 5, INTD 399, HTS 1120 registers (sheet 248) */
    g_assert_cmpuint(n, ==, 5 + 399 + 1120);
}

static bool line(QTestState *q, int v, int n)
{
    return qtest_get_irq(q, vpacs[v].spi + n);
}

/*
 * INTD of instance @v: the four views of every enable / status register of
 * both sets, and the line they drive
 */
static void check_intd_views(QTestState *q, int v)
{
    uint64_t b = vpacs[v].base;

    for (int s = 0; s < 2; s++) {
        for (int n = 0; n < 6; n++) {
            for (int k = 0; k < 8; k++) {
                uint32_t en = INTD_EN(s, n, k), st = INTD_ST(s, n, k);
                uint32_t me = desc_of(en)->w1s, ms = desc_of(st)->w1s;

                /* TI's bits: the same in the set and clear views */
                g_assert_cmphex(desc_of(en + INTD_CLR)->w1c, ==, me);
                g_assert_cmphex(desc_of(st + INTD_CLR)->w1c, ==, ms);
                g_assert_cmphex(me & ms, ==, ms);
                g_assert_cmphex(ms, !=, 0);
                g_assert_false(line(q, v, n));

                wr(q, b, en, 0xffffffff);
                g_assert_cmphex(rd(q, b, en), ==, me);
                g_assert_cmphex(rd(q, b, en + INTD_CLR), ==, me);
                g_assert_false(line(q, v, n));          /* nothing pending */

                wr(q, b, st, 0xffffffff);               /* software set */
                g_assert_cmphex(rd(q, b, st), ==, ms);
                g_assert_cmphex(rd(q, b, st + INTD_CLR), ==, ms);
                g_assert_true(line(q, v, n));
                for (int m = 0; m < 6; m++) {
                    if (m != n) {
                        g_assert_false(line(q, v, m));
                    }
                }

                wr(q, b, en + INTD_CLR, ms & -ms);      /* one bit off */
                g_assert_cmphex(rd(q, b, en), ==, me & ~(ms & -ms));
                g_assert_true(line(q, v, n) == ((ms & ~(ms & -ms)) != 0));
                wr(q, b, en + INTD_CLR, 0xffffffff);    /* all off */
                g_assert_cmphex(rd(q, b, en), ==, 0);
                g_assert_cmphex(rd(q, b, st), ==, ms);  /* still pending */
                g_assert_false(line(q, v, n));

                wr(q, b, en, me);
                g_assert_true(line(q, v, n));
                wr(q, b, st, 0);                        /* 0 sets nothing */
                wr(q, b, st + INTD_CLR, 0);             /* nor clears */
                g_assert_cmphex(rd(q, b, st), ==, ms);
                wr(q, b, st + INTD_CLR, 0xffffffff);
                g_assert_cmphex(rd(q, b, st), ==, 0);
                g_assert_cmphex(rd(q, b, st + INTD_CLR), ==, 0);
                g_assert_false(line(q, v, n));
                wr(q, b, en + INTD_CLR, 0xffffffff);
                g_assert_cmphex(rd(q, b, en), ==, 0);
            }
        }
    }
}

static void test_resets(void)
{
    QTestState *q = start();

    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        check_resets(q, vpacs[v].base);
    }
    /* dirty both, then a system reset */
    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        uint64_t b = vpacs[v].base;

        for (int i = 0; i < ARRAY_SIZE(ti_vpac_regs); i++) {
            const TIVpacRegDesc *d = &ti_vpac_regs[i];

            /* every pipeline stays off: PIPELINE_CONTROL_0-6 not written */
            if (in_ranges(d->off) && (d->rw | d->w1s) &&
                !(d->off >= PIPE_CTL(0) && d->off <= PIPE_CTL(6))) {
                wr(q, b, d->off, d->rw | d->w1s);
            }
        }
    }
    qtest_system_reset(q);
    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        check_resets(q, vpacs[v].base);
    }
    qtest_quit(q);
}

static void test_intd_views(void)
{
    QTestState *q = start();

    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        check_intd_views(q, v);
    }
    qtest_quit(q);
}

/*
 * Sheet 248 ENABLE_REG_{LEVEL,PULSE}_VPAC_OUT_n_k fields, per group k:
 * k0 27 VISS events, k1 9 LDC, k2 MSC LSE 0-3 and NF 8-10, k3 PIPE_DONE
 * 0-6, TDONE 0/2/4/5/6 (7, 9, 11-13), SPARE_DEC 0-1 (14-15), SPARE_PEND
 * 16-19, WATCHDOGTIMER_ERR 0/2/4/5/6 (20, 22, 24-26), k4 UTC0 complete
 * 0-31, k5-k6 UTC1 complete 0-63, k7 UTC0/1 error, UTC0/1 prot error, CTM.
 * STATUS has the same bits but SPARE_PEND, which is R there.
 */
static const uint32_t intd_en_map[8] = {
    0x07ffffff, 0x000001ff, 0x0000070f, 0x075ffaff,
    0xffffffff, 0xffffffff, 0xffffffff, 0x0000001f,
};
#define INTD_SPARE_PEND (0xfu << 16)

static void test_intd_map(void)
{
    QTestState *q = start();

    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        uint64_t b = vpacs[v].base;

        for (int s = 0; s < 2; s++) {
            for (int n = 0; n < 6; n++) {
                for (int k = 0; k < 8; k++) {
                    uint32_t en = INTD_EN(s, n, k), st = INTD_ST(s, n, k);
                    uint32_t ms = intd_en_map[k] &
                                  (k == 3 ? ~INTD_SPARE_PEND : ~0u);

                    wr(q, b, en, 0xffffffff);
                    g_assert_cmphex(rd(q, b, en), ==, intd_en_map[k]);
                    g_assert_cmphex(rd(q, b, en + INTD_CLR), ==,
                                    intd_en_map[k]);
                    wr(q, b, st, 0xffffffff);
                    g_assert_cmphex(rd(q, b, st), ==, ms);
                    g_assert_cmphex(rd(q, b, st + INTD_CLR), ==, ms);
                    if (k == 3) {
                        g_assert_cmphex(rd(q, b, st) & INTD_SPARE_PEND, ==,
                                        0);
                    }
                    wr(q, b, st + INTD_CLR, 0xffffffff);
                    wr(q, b, en + INTD_CLR, 0xffffffff);
                    g_assert_cmphex(rd(q, b, st), ==, 0);
                    g_assert_cmphex(rd(q, b, en), ==, 0);
                }
            }
        }
        for (int n = 0; n < 6; n++) {
            g_assert_false(line(q, v, n));
        }
    }
    qtest_quit(q);
}

/* Every accelerator of instance @b enabled, as TI PDK's VHWA drivers do */
static void enable_all(QTestState *q, uint64_t b)
{
    wr(q, b, ENABLE, EN_VISS0 | EN_LDC0 | EN_MSC | EN_NF);
    wr(q, b, LDC_CFG, LDC_CNTU_MODE);           /* LDC_EN kept */
    wr(q, b, LDC_CTRL, 0x00022091);             /* LDC_EN */
    wr(q, b, MSC_CONTROL, 1);                   /* MSC_ENABLE */
    for (int t = 0; t < 2; t++) {               /* an input and an output */
        wr(q, b, MSC_SRC_BUF_BA(t, 0), BUF_EN | (0x1000 << t));
        wr(q, b, MSC_DST_BUF_CFG(t), t ? THREAD_MAP_1 : 0);
        wr(q, b, MSC_DST_BUF_BA(t), BUF_EN | (0x8000 << t));
    }
}

static int accel_of(const TIVpacHtsSched *h)
{
    for (int i = 0; i < ARRAY_SIZE(accel); i++) {
        if (!h->dma && h->num == accel[i].hwa) {
            return i;
        }
    }
    return -1;
}

/* Scheduler @h alone on pipeline @p of instance @b */
static void run_sched(QTestState *q, uint64_t b, const TIVpacHtsSched *h,
                      int p, int seq)
{
    uint32_t tc = 1 + (seq % 200), ctl = SCH_EN | (p << 1);
    int a = accel_of(h);

    g_assert_cmpuint(h->nprod, <=, 12);
    for (int m = 0; m < h->nprod; m++) {
        uint32_t pre = (seq + m) & 0x1ff, post = (0x1ff - seq - 2 * m) & 0x1ff;

        wr(q, b, h->prod_ctl[m], (m % 2) ? 0 : PROD_EN);
        wr(q, b, h->prod_cnt[m], pre | (post << 10));
    }
    if (h->hop) {
        wr(q, b, h->hop, HOP_HOP | (tc << 1) | HOP_TDONE_EN);
    }
    wr(q, b, INTD_EN(0, 0, EV_HTS), 0x7f | (a >= 0 ? BIT(accel[a].tdone) : 0));
    wr(q, b, h->ctl, ctl);
    g_assert_cmpuint(SCH_STATE(rd(q, b, h->ctl)), ==, 0);

    /* a run to done */
    wr(q, b, PIPE_CTL(p), 1);
    g_assert_cmpuint(SCH_STATE(rd(q, b, h->ctl)), ==, 1);
    for (int m = 0; m < h->nprod; m++) {
        uint32_t c = rd(q, b, h->prod_cnt[m]);

        g_assert_cmphex(COUNT(c), ==, (m % 2) ? 0 : (c & 0x1ff));
    }
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 0);
    g_assert_cmpuint(SCH_STATE(rd(q, b, h->ctl)), ==, 0);
    for (int m = 0; m < h->nprod; m++) {
        uint32_t c = rd(q, b, h->prod_cnt[m]);

        g_assert_cmphex(COUNT(c), ==, (m % 2) ? 0 : extract32(c, 10, 9));
    }
    if (h->hop) {
        g_assert_cmpuint(HOP_TDONE(rd(q, b, h->hop)), ==, tc);
    }
    g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)), ==,
                    EV_PIPE_DONE(p) | (a >= 0 ? BIT(accel[a].tdone) : 0));
    wr(q, b, INTD_ST(0, 0, EV_HTS) + INTD_CLR, 0xffffffff);

    /* PAUSE holds the pipeline until it is cleared */
    wr(q, b, h->ctl, ctl | SCH_PAUSE);
    wr(q, b, PIPE_CTL(p), 1);
    g_assert_cmpuint(SCH_STATE(rd(q, b, h->ctl)), ==, 1);
    qtest_clock_step(q, 3 * FRAME_NS);
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 1);
    g_assert_cmpuint(SCH_STATE(rd(q, b, h->ctl)), ==, 1);
    g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)) & EV_PIPE_DONE(p), ==, 0);
    wr(q, b, h->ctl, ctl);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 0);
    g_assert_cmpuint(SCH_STATE(rd(q, b, h->ctl)), ==, 0);
    g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)) & EV_PIPE_DONE(p), ==,
                    EV_PIPE_DONE(p));
    wr(q, b, INTD_ST(0, 0, EV_HTS) + INTD_CLR, 0xffffffff);

    wr(q, b, h->ctl, 0);                        /* out of the pipeline */
    if (h->hop) {
        wr(q, b, h->hop, 0);
    }
}

static void test_hts_schedulers(void)
{
    QTestState *q = start();

    g_assert_cmpuint(ARRAY_SIZE(ti_vpac_hts_sched), ==, 81);
    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        uint64_t b = vpacs[v].base;

        enable_all(q, b);
        for (int i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
            run_sched(q, b, &ti_vpac_hts_sched[i], (i + v) % 7, i);
        }
    }
    qtest_quit(q);
}

/* WDTIMER of the gated HWA accel[@a] on pipeline @p, mode @mode */
static void check_wdt(QTestState *q, uint64_t b, int a, int p, int mode)
{
    const TIVpacHtsSched *h = NULL;
    uint32_t wdt, cyc_ns = (mode ? 131072 : 65536) * 1000ULL / 720;

    for (int i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        if (accel_of(&ti_vpac_hts_sched[i]) == a) {
            h = &ti_vpac_hts_sched[i];
        }
    }
    g_assert_nonnull(h);
    wdt = h->ctl + 8;
    enable_all(q, b);
    wr(q, b, ENABLE, (EN_VISS0 | EN_LDC0 | EN_MSC | EN_NF) & ~accel[a].gate);
    wr(q, b, INTD_EN(0, 0, EV_HTS), BIT(accel[a].wdt) | EV_PIPE_DONE(p));
    wr(q, b, wdt, WDT_EN | (mode ? WDT_MODE : 0));
    g_assert_cmphex(rd(q, b, wdt) & WDT_STATUS, ==, 0);
    wr(q, b, h->ctl, SCH_EN | (p << 1));
    wr(q, b, PIPE_CTL(p), 1);
    /* held from its frame end on; the watchdog counts from there */
    qtest_clock_step(q, FRAME_NS + cyc_ns - 1000);
    g_assert_cmphex(rd(q, b, wdt) & WDT_STATUS, ==, 0);
    g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)), ==, 0);
    qtest_clock_step(q, 2000);
    g_assert_cmphex(rd(q, b, wdt) & WDT_STATUS, ==, WDT_STATUS);
    g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)), ==, BIT(accel[a].wdt));
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 1);
    /* enabling the block releases it */
    wr(q, b, ENABLE, EN_VISS0 | EN_LDC0 | EN_MSC | EN_NF);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 0);
    g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)), ==,
                    BIT(accel[a].wdt) | EV_PIPE_DONE(p));
    wr(q, b, INTD_ST(0, 0, EV_HTS) + INTD_CLR, 0xffffffff);
    wr(q, b, h->ctl, 0);
}

static void test_hts_watchdog(void)
{
    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        for (int a = 0; a < ARRAY_SIZE(accel); a++) {
            for (int mode = 0; mode < 2; mode++) {
                QTestState *q = start();
                uint64_t b = vpacs[v].base;
                int p = (a + mode) % 7;

                check_wdt(q, b, a, p, mode);
                qtest_quit(q);
            }
        }
        /* not enabled: a held HWA sets nothing */
        {
            QTestState *q = start();
            uint64_t b = vpacs[v].base;
            const TIVpacHtsSched *h = &ti_vpac_hts_sched[0];   /* HWA0 */

            g_assert_cmpint(accel_of(h), ==, 0);
            wr(q, b, INTD_EN(0, 0, EV_HTS), BIT(accel[0].wdt));
            wr(q, b, h->ctl, SCH_EN);
            wr(q, b, PIPE_CTL(0), 1);
            qtest_clock_step(q, FRAME_NS + 2 * 131072 * 1000ULL / 720);
            g_assert_cmphex(rd(q, b, h->ctl + 8) & WDT_STATUS, ==, 0);
            g_assert_cmphex(rd(q, b, INTD_ST(0, 0, EV_HTS)), ==, 0);
            g_assert_cmphex(rd(q, b, PIPE_CTL(0)) & 1, ==, 1);
            qtest_quit(q);
        }
    }
}

#define PA_CTL(pc)      ((pc) + 0xc)
#define PA_CNT(pc)      ((pc) + 0x10)
#define   PA_ENABLE     BIT(0)
#define   PA_BUF_CNTL   BIT(2)
#define PSCOUNT(v)      extract32(v, 6, 10)
#define HTS_DBG_CAP     0x01004c

/* The producer sockets of scheduler @h alone on pipeline @p of instance @b */
static void check_pa_sched(QTestState *q, uint64_t b, const TIVpacHtsSched *h,
                           int p, int seq)
{
    static const uint32_t mode[3] = {
        PA_ENABLE | PA_BUF_CNTL, PA_ENABLE, PA_BUF_CNTL,
    };
    uint32_t ctl = SCH_EN | (p << 1);
    uint32_t cnt0[12], ps0[12] = { 0 };

    wr(q, b, h->ctl, ctl);
    /* frame 1, no adapter in use: every COUNT and PA_PSCOUNT set apart */
    for (int m = 0; m < h->nprod; m++) {
        uint32_t post = (0x100 + seq * 7 + m * 13) & 0x1ff;

        wr(q, b, h->prod_ctl[m], PROD_EN);
        wr(q, b, h->prod_cnt[m], 0x11 | (post << 10));
        if (h->pa & BIT(m)) {
            /* PAm_CONTROL: R/W 22:0; PA_COUNT_DEC R/W 5:0, PA_PSCOUNT R */
            wr(q, b, PA_CTL(h->prod_ctl[m]), 0xffffffff);
            g_assert_cmphex(rd(q, b, PA_CTL(h->prod_ctl[m])), ==, 0x007fffff);
            wr(q, b, PA_CTL(h->prod_ctl[m]), 0);
            wr(q, b, PA_CNT(h->prod_ctl[m]), 0xffffffff);
            g_assert_cmphex(rd(q, b, PA_CNT(h->prod_ctl[m])), ==, 0x3f);
            wr(q, b, PA_CNT(h->prod_ctl[m]), 1);
        }
    }
    wr(q, b, PIPE_CTL(p), 1);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 0);
    for (int m = 0; m < h->nprod; m++) {
        cnt0[m] = COUNT(rd(q, b, h->prod_cnt[m]));
        g_assert_cmphex(cnt0[m], ==, (0x100 + seq * 7 + m * 13) & 0x1ff);
        if (h->pa & BIT(m)) {
            ps0[m] = PSCOUNT(rd(q, b, PA_CNT(h->prod_ctl[m])));
            g_assert_cmphex(ps0[m], ==, 0);
        }
    }

    /* frame 2: socket m in mode m % 3 (both bits, PA_ENABLE, PA_BUF_CNTL) */
    for (int m = 0; m < h->nprod; m++) {
        uint32_t pre = (0x30 + seq + m) & 0x1ff;
        uint32_t post = (0x1c0 - seq - 3 * m) & 0x1ff;

        wr(q, b, h->prod_cnt[m], pre | (post << 10));
        if (h->pa & BIT(m)) {
            wr(q, b, PA_CTL(h->prod_ctl[m]), mode[m % 3] | (60 << 3) |
               (32 << 13));             /* M 60 -> N 32, TRM 6.7.2.13.4.2 */
        }
    }
    wr(q, b, PIPE_CTL(p), 1);
    for (int m = 0; m < h->nprod; m++) {
        uint32_t pre = (0x30 + seq + m) & 0x1ff;
        bool both = (h->pa & BIT(m)) && m % 3 == 0;

        g_assert_cmphex(COUNT(rd(q, b, h->prod_cnt[m])), ==,
                        both ? cnt0[m] : pre);
        if (h->pa & BIT(m)) {
            g_assert_cmphex(PSCOUNT(rd(q, b, PA_CNT(h->prod_ctl[m]))), ==,
                            both ? pre : ps0[m]);
        }
    }
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(rd(q, b, PIPE_CTL(p)) & 1, ==, 0);
    for (int m = 0; m < h->nprod; m++) {
        uint32_t post = (0x1c0 - seq - 3 * m) & 0x1ff;
        bool both = (h->pa & BIT(m)) && m % 3 == 0;
        uint32_t pc;

        g_assert_cmphex(COUNT(rd(q, b, h->prod_cnt[m])), ==,
                        both ? cnt0[m] : post);
        if (h->pa & BIT(m)) {
            pc = rd(q, b, PA_CNT(h->prod_ctl[m]));
            g_assert_cmphex(PSCOUNT(pc), ==, both ? post : ps0[m]);
            g_assert_cmphex(pc & 0x3f, ==, 1);
            /* PA_PSCOUNT takes no write */
            wr(q, b, PA_CNT(h->prod_ctl[m]), 0x2);
            g_assert_cmphex(rd(q, b, PA_CNT(h->prod_ctl[m])), ==,
                            (pc & ~0x3fu) | 0x2);
        }
        wr(q, b, h->prod_ctl[m], 0);
        if (h->pa & BIT(m)) {
            wr(q, b, PA_CTL(h->prod_ctl[m]), 0);
        }
    }
    wr(q, b, INTD_ST(0, 0, EV_HTS) + INTD_CLR, 0xffffffff);
    wr(q, b, h->ctl, 0);                        /* out of the pipeline */
}

static void test_hts_pattern_adapter(void)
{
    QTestState *q = start();
    int npa = 0, nsched = 0;

    for (int i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
        if (ti_vpac_hts_sched[i].pa) {
            nsched++;
            npa += ctpop32(ti_vpac_hts_sched[i].pa);
        }
    }
    g_assert_cmpint(nsched, ==, 28);
    g_assert_cmpint(npa, ==, 78);
    for (int v = 0; v < ARRAY_SIZE(vpacs); v++) {
        uint64_t b = vpacs[v].base;

        g_assert_cmphex(rd(q, b, HTS_DBG_CAP), ==, 0x00d00020);
        wr(q, b, HTS_DBG_CAP, 0xffffffff);
        g_assert_cmphex(rd(q, b, HTS_DBG_CAP), ==, 0x00d00020);
        wr(q, b, HTS_DBG_CAP, 0);
        g_assert_cmphex(rd(q, b, HTS_DBG_CAP), ==, 0x00d00020);
        enable_all(q, b);
        for (int i = 0; i < ARRAY_SIZE(ti_vpac_hts_sched); i++) {
            if (ti_vpac_hts_sched[i].pa) {
                check_pa_sched(q, b, &ti_vpac_hts_sched[i], (i + v) % 7, i);
            }
        }
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-regs/resets", test_resets);
    qtest_add_func("/j784s4-vpac-regs/intd-views", test_intd_views);
    qtest_add_func("/j784s4-vpac-regs/intd-map", test_intd_map);
    qtest_add_func("/j784s4-vpac-regs/hts-schedulers", test_hts_schedulers);
    qtest_add_func("/j784s4-vpac-regs/hts-watchdog", test_hts_watchdog);
    qtest_add_func("/j784s4-vpac-regs/hts-pattern-adapter",
                   test_hts_pattern_adapter);
    return g_test_run();
}
