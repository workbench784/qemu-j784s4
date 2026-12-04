/*
 * QTest: the J784S4's DMPAC0 hardware thread scheduler
 * (hw/misc/ti-j784s4-dmpac-hts.c)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The register layout, reset values and writable bits are written out here
 * by scheduler and socket from TI's register workbook
 * J784S4_Registers_Public_20250808, sheet 91_DMPAC0_HTS_0, apart from the
 * model's generated table, and checked over all 679 registers. Then the
 * behaviour the sheet's field descriptions give: a scheduler's start and
 * its producer counts, PROD_DEC, the debug halt, and the resets; frames
 * run to done or held, their DMPAC0_INTD_0 events, the HWA0 watchdog and
 * the BW limiter; producer buffers (DEPTH, THRESHOLD) and consumer pends
 * (CONS_EN, the spare consumers' EHWA_PROD and SET_PEND) at frame level.
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"

#define HTS             0x0f408000ULL
#define PIPE(n)         (HTS + 4 * (n))
#define PIPE_DBG_CNTL   (HTS + 0x2650)
#define DBG_CAP         (HTS + 0x2654)
#define DBG_CNTL        (HTS + 0x2658)

#define MAIN_PSC        0x00400000ULL
#define PSC_PTCMD       (MAIN_PSC + 0x120)
#define PSC_PDCTL(n)    (MAIN_PSC + 0x300 + 4 * (n))
#define PSC_MDSTAT(n)   (MAIN_PSC + 0x800 + 4 * (n))
#define PSC_MDCTL(n)    (MAIN_PSC + 0xa00 + 4 * (n))
#define DMPAC_PD        28
#define DMPAC_LPSC      103
#define SDE_LPSC        104     /* LPSC_SDE: DMPAC0_SDE_0, same PD_DMPAC */
#define HWA0_HOP        (HTS + 0x54)

/*
 * A scheduler: SCHEDULER_CONTROL at base, HOP at base + 4 (not for a
 * consumer DMA channel), WDTIMER and BW_LIMITER (HWA0-8), the consumer
 * sockets from base + 0x10, then a 0x14 step per producer socket:
 * PRODn_CONTROL, BUF_CONTROL, COUNT and, for the first npa sockets,
 * PAn_CONTROL and PRODCOUNT.
 */
typedef struct Sch {
    bool dma;
    int n;
    uint32_t base;
    int ncons, nprod, npa;
} Sch;

static const Sch schs[] = {
    { false, 0, 0x050, 6, 7, 2 },   { false, 1, 0x104, 6, 7, 2 },
    { false, 2, 0x1b8, 3, 8, 7 },   { false, 3, 0x274, 3, 8, 7 },
    { false, 4, 0x330, 2, 11, 0 },  { false, 5, 0x424, 2, 11, 0 },
    { false, 6, 0x518, 2, 2, 0 },   { false, 7, 0x558, 5, 5, 4 },
    { false, 8, 0x5e0, 5, 5, 4 },
    { false, 12, 0x668, 2, 4, 3 },  { false, 13, 0x6d0, 2, 4, 3 },
    { false, 14, 0x738, 2, 4, 3 },  { false, 15, 0x7a0, 2, 4, 3 },
    { false, 16, 0x808, 2, 4, 3 },  { false, 17, 0x870, 2, 4, 3 },
    { false, 18, 0x8d8, 2, 4, 3 },  { false, 19, 0x940, 2, 4, 3 },
    { true, 0, 0x9a8, 0, 1, 0 },    { true, 1, 0x9c4, 0, 1, 0 },
    { true, 2, 0x9e0, 0, 1, 0 },    { true, 3, 0x9fc, 0, 1, 0 },
    { true, 4, 0xa18, 0, 1, 0 },    { true, 8, 0xa88, 0, 1, 1 },
    { true, 9, 0xaac, 0, 1, 1 },    { true, 10, 0xad0, 0, 1, 1 },
    { true, 32, 0xd40, 0, 1, 0 },   { true, 40, 0xe20, 0, 1, 0 },
    { true, 48, 0xf00, 0, 1, 0 },   { true, 56, 0xfe0, 0, 1, 0 },
    { true, 57, 0xffc, 0, 1, 0 },   { true, 58, 0x1018, 0, 1, 0 },
    { true, 59, 0x1034, 0, 1, 0 },  { true, 64, 0x10c0, 0, 1, 0 },
    { true, 65, 0x10dc, 0, 1, 0 },  { true, 66, 0x10f8, 0, 1, 0 },
    { true, 67, 0x1114, 0, 1, 0 },
};

/* the consumer DMA channels, 0x14 apart from DMA240 at 0x21b4 */
#define CONS_DMA_BASE   0x21b4
#define CONS_DMA_NUM    39

static uint64_t prod_addr(const Sch *s, int i)
{
    return HTS + s->base + 0x10 + 4 * s->ncons + 0x14 * i;
}

static const Sch *find_sch(bool dma, int n)
{
    for (int i = 0; i < ARRAY_SIZE(schs); i++) {
        if (schs[i].dma == dma && schs[i].n == n) {
            return &schs[i];
        }
    }
    g_assert_not_reached();
}

static uint32_t sch_reset(bool dma, int n)
{
    return dma || n >= 4 ? 0x1000 : 0;
}

static uint32_t sch_mask(bool dma, int n)
{
    if (dma) {
        return 0x001ff06f;
    }
    if (n >= 12) {
        return 0x009ff06f;
    }
    return n == 2 || n == 3 ? 0x0040106f : 0x0000106f;
}

static uint32_t prod_mask(bool dma, int n, int p)
{
    uint32_t m = 0x1ff;

    if (dma) {
        return m;
    }
    if ((n == 2 || n == 3) && p < 4) {
        m |= 0x00fc0000;        /* PARTIAL_BPR_TRIGMODE, _COUNT */
    } else if (((n == 2 || n == 3) && p >= 4) ||
               ((n == 7 || n == 8) && p == 4)) {
        m |= 0x03000000;        /* MASK_SELECT 25:24 */
    } else if (n <= 1 && p == 6) {
        m |= 0x07000000;        /* MASK_SELECT 26:24 */
    } else if ((n == 4 || n == 5) && p == 10) {
        m |= 0x0f000000;        /* MASK_SELECT 27:24 */
    } else if ((n == 12 || n == 13) && p == 0) {
        m |= 0x80000000;        /* EHWA_CONS (PROD_DEC reads 0) */
    }
    return m;
}

static unsigned n_regs;

/*
 * One register: its reset value, then all ones and all zeros written and
 * read back (@ones, @zeros), then left at zero.
 */
static void check_rw(QTestState *qts, uint64_t a, uint32_t reset,
                     uint32_t ones, uint32_t zeros)
{
    uint32_t v = qtest_readl(qts, a);

    if (v != reset) {
        g_test_message("0x%" PRIx64 ": reset", a);
    }
    g_assert_cmphex(v, ==, reset);
    qtest_writel(qts, a, 0xffffffff);
    v = qtest_readl(qts, a);
    if (v != ones) {
        g_test_message("0x%" PRIx64 ": after all ones", a);
    }
    g_assert_cmphex(v, ==, ones);
    qtest_writel(qts, a, 0);
    v = qtest_readl(qts, a);
    if (v != zeros) {
        g_test_message("0x%" PRIx64 ": after zero", a);
    }
    g_assert_cmphex(v, ==, zeros);
    n_regs++;
}

static void test_registers(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t holes[] = { 0x1c, 0x4c, 0xb0, 0x265c, 0x7ffc };

    n_regs = 0;
    for (int i = 0; i < 7; i++) {
        check_rw(qts, PIPE(i), 0, 1, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(schs); i++) {
        const Sch *s = &schs[i];
        uint64_t b = HTS + s->base;

        check_rw(qts, b, sch_reset(s->dma, s->n), sch_mask(s->dma, s->n), 0);
        check_rw(qts, b + 4, 0, 0x3fff, 0);             /* HOP */
        if (!s->dma && s->n <= 8) {
            check_rw(qts, b + 8, 0, 0x5, 0);            /* WDTIMER */
            check_rw(qts, b + 12, 0, 0x007fff1f, 0);    /* BW_LIMITER */
        }
        for (int c = 0; c < s->ncons; c++) {
            /* HWA12/13 CONS0: EHWA_PROD stored, SET_PEND reads 0 */
            bool ehwa = (s->n == 12 || s->n == 13) && c == 0;

            check_rw(qts, b + 0x10 + 4 * c, 0, ehwa ? 0x800003ff : 0x3ff, 0);
        }
        for (int p = 0; p < s->nprod; p++) {
            uint64_t pa = prod_addr(s, p);

            check_rw(qts, pa, 0, prod_mask(s->dma, s->n, p), 0);
            check_rw(qts, pa + 4, 0x00202000, 0x07ffffff, 0);
            /* COUNT 28:16 is read only */
            check_rw(qts, pa + 8, 0, 0xffff, 0);
            if (p < s->npa) {
                check_rw(qts, pa + 12, 0, 0x007fffff, 0);
                /* PA_PSCOUNT 15:6 is read only */
                check_rw(qts, pa + 16, 1, 0x3f, 0);
            }
        }
    }
    for (int i = 0; i < CONS_DMA_NUM; i++) {
        uint64_t b = HTS + CONS_DMA_BASE + 0x14 * i;

        check_rw(qts, b, 0x1000, 0x001ff06f, 0);
        check_rw(qts, b + 0x10, 0, 0x3ff, 0);
    }
    /* ABORT_DEBUG reads 0, DEBUG_STATE is read only */
    check_rw(qts, PIPE_DBG_CNTL, 0, 0x7f, 0);
    check_rw(qts, DBG_CAP, 0x00d00020, 0x00d00020, 0x00d00020);
    /*
     * All ones halts (DBG_HALT, DBG_HALT_USER, DBG_EXE_STAT beside the
     * stored bits); zero resumes, which sets DBG_RESTART.
     */
    check_rw(qts, DBG_CNTL, 0, 0x000f08a5, 0x00000002);
    g_assert_cmpuint(n_regs, ==, 679);

    for (int i = 0; i < ARRAY_SIZE(holes); i++) {
        qtest_writel(qts, HTS + holes[i], 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, HTS + holes[i]), ==, 0);
    }
    qtest_quit(qts);
}

static uint32_t count(QTestState *qts, const Sch *s, int p)
{
    return extract32(qtest_readl(qts, prod_addr(s, p) + 8), 16, 13);
}

static uint32_t pscount(QTestState *qts, const Sch *s, int p)
{
    return extract32(qtest_readl(qts, prod_addr(s, p) + 16), 6, 10);
}

#define SCH_CTL(pipe)   (0x1001 | (pipe) << 1)

/*
 * Every producer scheduler: it starts when SCH_EN and its pipeline's
 * PIPE_EN are both set; each enabled socket's COUNT takes COUNT_PRELOAD.
 */
static void test_start_all(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(schs); i++) {
        const Sch *s = &schs[i];

        for (int p = 0; p < s->nprod; p++) {
            qtest_writel(qts, prod_addr(s, p) + 8, 0x4400 | (p + 1));
            qtest_writel(qts, prod_addr(s, p), 1);          /* PROD_EN */
        }
        qtest_writel(qts, HTS + s->base, SCH_CTL(i % 7));
    }
    for (int i = 0; i < ARRAY_SIZE(schs); i++) {
        for (int p = 0; p < schs[i].nprod; p++) {
            g_assert_cmpuint(count(qts, &schs[i], p), ==, 0);
        }
    }
    for (int pipe = 0; pipe < 7; pipe++) {
        qtest_writel(qts, PIPE(pipe), 1);
        g_assert_cmphex(qtest_readl(qts, PIPE(pipe)), ==, 1);
        for (int i = 0; i < ARRAY_SIZE(schs); i++) {
            for (int p = 0; p < schs[i].nprod; p++) {
                g_assert_cmpuint(count(qts, &schs[i], p), ==,
                                 i % 7 <= pipe ? p + 1 : 0);
            }
        }
    }
    /* the other fields of COUNT are as written */
    g_assert_cmphex(qtest_readl(qts, prod_addr(&schs[0], 2) + 8), ==,
                    0x00034403);
    qtest_quit(qts);
}

static void test_start_rules(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const Sch *s = find_sch(false, 4), *d = find_sch(true, 67);
    uint64_t ctl = HTS + s->base;

    qtest_writel(qts, prod_addr(s, 0) + 8, 9);
    qtest_writel(qts, prod_addr(s, 1) + 8, 7);
    qtest_writel(qts, prod_addr(s, 0), 1);      /* socket 1 left disabled */

    /* the pipeline first, then the scheduler */
    qtest_writel(qts, PIPE(3), 1);
    qtest_writel(qts, ctl, 0x1000 | 3 << 1);    /* not enabled */
    g_assert_cmpuint(count(qts, s, 0), ==, 0);
    qtest_writel(qts, ctl, SCH_CTL(2));         /* another pipeline */
    g_assert_cmpuint(count(qts, s, 0), ==, 0);
    qtest_writel(qts, ctl, SCH_CTL(7));         /* there is no pipeline 7 */
    g_assert_cmpuint(count(qts, s, 0), ==, 0);
    qtest_writel(qts, ctl, SCH_CTL(3));
    g_assert_cmpuint(count(qts, s, 0), ==, 9);
    g_assert_cmpuint(count(qts, s, 1), ==, 0);

    /* running: a new preload or PROD_EN waits for the next start */
    qtest_writel(qts, prod_addr(s, 0) + 8, 20);
    qtest_writel(qts, prod_addr(s, 1), 1);
    qtest_writel(qts, ctl, SCH_CTL(3));
    g_assert_cmpuint(count(qts, s, 0), ==, 9);
    g_assert_cmpuint(count(qts, s, 1), ==, 0);
    /* stopped: the counts stay */
    qtest_writel(qts, ctl, 0x1000 | 3 << 1);
    g_assert_cmpuint(count(qts, s, 0), ==, 9);
    qtest_writel(qts, ctl, SCH_CTL(3));
    g_assert_cmpuint(count(qts, s, 0), ==, 20);
    g_assert_cmpuint(count(qts, s, 1), ==, 7);
    /* the pipeline off and on again restarts its schedulers */
    qtest_writel(qts, prod_addr(s, 0) + 8, 255);
    qtest_writel(qts, PIPE(3), 0);
    g_assert_cmphex(qtest_readl(qts, PIPE(3)), ==, 0);
    g_assert_cmpuint(count(qts, s, 0), ==, 20);
    qtest_writel(qts, PIPE(3), 1);
    g_assert_cmpuint(count(qts, s, 0), ==, 255);
    /* PROD_EN off: the next start clears the count */
    qtest_writel(qts, prod_addr(s, 0), 0);
    qtest_writel(qts, PIPE(3), 0);
    qtest_writel(qts, PIPE(3), 1);
    g_assert_cmpuint(count(qts, s, 0), ==, 0);

    /* a DMA scheduler, enabled by a byte write */
    qtest_writel(qts, prod_addr(d, 0) + 8, 4);
    qtest_writel(qts, prod_addr(d, 0), 1);
    qtest_writeb(qts, HTS + d->base, SCH_CTL(3) & 0xff);
    g_assert_cmpuint(count(qts, d, 0), ==, 4);
    qtest_quit(qts);
}

/* PA_ENABLE with PA_BUF_CNTL: the preload is the pattern adapter's count */
static void test_pattern_adapter(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const struct {
        uint32_t pa_ctl;
        bool on_pa;
    } cases[] = {
        { 0x0, false }, { 0x1, false }, { 0x4, false }, { 0x5, true },
        { 0x0, false },
    };

    qtest_writel(qts, PIPE(0), 1);
    for (int i = 0; i < ARRAY_SIZE(schs); i++) {
        const Sch *s = &schs[i];

        for (int p = 0; p < s->npa; p++) {
            qtest_writel(qts, prod_addr(s, p) + 8, 100 + p);
            qtest_writel(qts, prod_addr(s, p), 1);
        }
        for (int c = 0; s->npa && c < ARRAY_SIZE(cases); c++) {
            bool on_pa = cases[c].on_pa;

            for (int p = 0; p < s->npa; p++) {
                qtest_writel(qts, prod_addr(s, p) + 12, cases[c].pa_ctl);
            }
            qtest_writel(qts, HTS + s->base, 0x1000);
            qtest_writel(qts, HTS + s->base, SCH_CTL(0));
            for (int p = 0; p < s->npa; p++) {
                g_assert_cmpuint(count(qts, s, p), ==, on_pa ? 0 : 100 + p);
                g_assert_cmpuint(pscount(qts, s, p), ==,
                                 on_pa ? 100 + p : 0);
                /* PA_COUNT_DEC is as it was */
                g_assert_cmphex(qtest_readl(qts, prod_addr(s, p) + 16) & 0x3f,
                                ==, 1);
            }
        }
    }
    qtest_quit(qts);
}

#define PROD_DEC        0x40000000u

static void test_prod_dec(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_writel(qts, PIPE(1), 1);
    for (int n = 12; n <= 13; n++) {
        const Sch *s = find_sch(false, n);
        uint64_t p0 = prod_addr(s, 0);

        qtest_writel(qts, p0 + 8, 10);
        qtest_writel(qts, prod_addr(s, 1) + 8, 10);
        qtest_writel(qts, p0, 1);
        qtest_writel(qts, prod_addr(s, 1), 1);
        qtest_writel(qts, HTS + s->base, SCH_CTL(1));
        g_assert_cmpuint(count(qts, s, 0), ==, 10);
        /* COUNT_DEC resets to 1 */
        qtest_writel(qts, p0, PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s, 0), ==, 9);
        g_assert_cmphex(qtest_readl(qts, p0), ==, 1);
        /* a write without the bit takes nothing off */
        qtest_writel(qts, p0, 1);
        g_assert_cmpuint(count(qts, s, 0), ==, 9);
        qtest_writel(qts, p0 + 4, 4 << 21 | 1 << 13);
        qtest_writel(qts, p0, PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s, 0), ==, 5);
        /* a byte write of the top byte, and the low bits stay */
        qtest_writeb(qts, p0 + 3, 0x40);
        g_assert_cmpuint(count(qts, s, 0), ==, 1);
        g_assert_cmphex(qtest_readl(qts, p0), ==, 1);
        /* not below 0 */
        qtest_writel(qts, p0, PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s, 0), ==, 0);
        qtest_writel(qts, p0, PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s, 0), ==, 0);
        /* only socket 0 has the bit */
        qtest_writel(qts, prod_addr(s, 1), PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s, 1), ==, 10);
    }
    /* HWA14 has no PROD_DEC; SET_PEND (HWA12 CONS0 bit 30) is not it */
    {
        const Sch *s = find_sch(false, 14), *s12 = find_sch(false, 12);

        qtest_writel(qts, prod_addr(s, 0) + 8, 10);
        qtest_writel(qts, prod_addr(s, 0), 1);
        qtest_writel(qts, HTS + s->base, SCH_CTL(1));
        qtest_writel(qts, prod_addr(s, 0), PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s, 0), ==, 10);
        qtest_writel(qts, prod_addr(s12, 0) + 8, 3);
        qtest_writel(qts, HTS + s12->base, 0x1000);
        qtest_writel(qts, HTS + s12->base, SCH_CTL(1));
        qtest_writel(qts, HTS + s12->base + 0x10, PROD_DEC | 1);
        g_assert_cmpuint(count(qts, s12, 0), ==, 3);
    }
    qtest_quit(qts);
}

#define HALT            0x001u
#define RESTART         0x002u
#define STEP_EN         0x004u
#define HALTED          0x881u  /* HALT_USER, EXE_STAT, HALT */
#define STEPPED         0x481u  /* HALT_STEP, EXE_STAT, HALT */
#define RESET_OCC       0x04000000u

static void test_debug(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0);
    /* writing 0 or the restart bit while running does nothing */
    qtest_writel(qts, DBG_CNTL, 0);
    qtest_writel(qts, DBG_CNTL, RESTART);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0);
    qtest_writel(qts, DBG_CNTL, HALT);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, HALTED);
    /* the status bits are read only; a byte write above keeps the halt */
    qtest_writeb(qts, DBG_CNTL + 2, 0x3);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0x00030000 | HALTED);
    qtest_writeb(qts, DBG_CNTL + 1, 0);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0x00030000 | HALTED);
    qtest_writel(qts, DBG_CNTL, 0);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, RESTART);
    /* DBG_RESTART is sticky: a 0 keeps it, a 1 clears it */
    qtest_writel(qts, DBG_CNTL, 0);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, RESTART);
    qtest_writel(qts, DBG_CNTL, RESTART);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0);
    /* halted, a clear of DBG_RESTART keeps the halt */
    qtest_writel(qts, DBG_CNTL, HALT);
    qtest_writel(qts, DBG_CNTL, HALT | RESTART);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, HALTED);

    /*
     * Single step: a resume with DBG_SINGLE_STEP_EN halts again at once,
     * by the step (DBG_HALT_STEP), DBG_RESTART set by the resume.
     */
    qtest_writel(qts, DBG_CNTL, HALT | STEP_EN);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, HALTED | STEP_EN);
    qtest_writel(qts, DBG_CNTL, STEP_EN);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==,
                    STEPPED | STEP_EN | RESTART);
    /* halted: clear DBG_RESTART (DBG_HALT kept 1), then step again */
    qtest_writel(qts, DBG_CNTL, HALT | STEP_EN | RESTART);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, STEPPED | STEP_EN);
    qtest_writel(qts, DBG_CNTL, STEP_EN);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==,
                    STEPPED | STEP_EN | RESTART);
    /* a resume without the step runs; DBG_RESTART set again by it */
    qtest_writel(qts, DBG_CNTL, 0);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, RESTART);
    qtest_writel(qts, DBG_CNTL, RESTART);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0);
    /* DBG_RESET_OCC (R/W1TC, never set here): a 1 leaves it 0 */
    qtest_writel(qts, DBG_CNTL, RESET_OCC);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0);

    g_assert_cmphex(qtest_readl(qts, DBG_CAP), ==, 0x00d00020);
    qtest_writel(qts, DBG_CAP, 0);
    g_assert_cmphex(qtest_readl(qts, DBG_CAP), ==, 0x00d00020);
    qtest_quit(qts);
}

static void test_widths(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t buf = prod_addr(find_sch(false, 0), 0) + 4;

    g_assert_cmphex(qtest_readb(qts, buf + 2), ==, 0x20);
    g_assert_cmphex(qtest_readw(qts, buf), ==, 0x2000);
    qtest_writew(qts, buf, 0x1234);
    g_assert_cmphex(qtest_readl(qts, buf), ==, 0x00201234);
    qtest_writeb(qts, buf + 3, 0xff);           /* bits 26:24 writable */
    g_assert_cmphex(qtest_readl(qts, buf), ==, 0x07201234);
    /* 64 bits: PIPELINE_CONTROL_0 and _1 */
    qtest_writeq(qts, PIPE(0), 0x0000000100000001ULL);
    g_assert_cmphex(qtest_readq(qts, PIPE(0)), ==, 0x0000000100000001ULL);
    qtest_quit(qts);
}

/* a value, a count and a halt, for a reset to take away */
static void dirty(QTestState *qts)
{
    const Sch *s = find_sch(false, 0);

    qtest_writel(qts, prod_addr(s, 0) + 8, 5);
    qtest_writel(qts, prod_addr(s, 0), 1);
    qtest_writel(qts, HTS + s->base, SCH_CTL(0));
    qtest_writel(qts, PIPE(0), 1);
    qtest_writel(qts, prod_addr(s, 0) + 4, 0);
    qtest_writel(qts, DBG_CNTL, HALT);
    g_assert_cmpuint(count(qts, s, 0), ==, 5);
}

static void check_clean(QTestState *qts)
{
    const Sch *s = find_sch(false, 0);

    g_assert_cmphex(qtest_readl(qts, PIPE(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HTS + s->base), ==, 0);
    g_assert_cmphex(qtest_readl(qts, prod_addr(s, 0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, prod_addr(s, 0) + 4), ==, 0x00202000);
    g_assert_cmphex(qtest_readl(qts, prod_addr(s, 0) + 8), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DBG_CNTL), ==, 0);
}

static void psc_go_lpsc(QTestState *qts, int lpsc, uint32_t state)
{
    qtest_writel(qts, PSC_MDCTL(lpsc), state);
    qtest_writel(qts, PSC_PTCMD, 1u << DMPAC_PD);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(lpsc)) & 0x3f, ==, state);
}

static void psc_go(QTestState *qts, uint32_t state)
{
    psc_go_lpsc(qts, DMPAC_LPSC, state);
}

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    dirty(qts);
    qtest_system_reset(qts);
    check_clean(qts);

    /* DMPAC0's LPSC: Enable, then SwRstDisable asserts the module reset */
    qtest_writel(qts, PSC_PDCTL(DMPAC_PD), 1);
    psc_go(qts, 3);
    dirty(qts);
    psc_go(qts, 0);
    check_clean(qts);

    /*
     * The board check of the HW-VERIFY(dmpac) mark in ti-j784s4.c: TRM
     * 5.2.2 puts no HTS under any LPSC; the model takes LPSC_DMPAC (103),
     * so LPSC_SDE (104) in the same domain leaves HWA0_HOP alone and 103
     * clears it (sheet 91: reset 0h, reset source srstn).
     */
    psc_go(qts, 3);
    psc_go_lpsc(qts, SDE_LPSC, 3);
    qtest_writel(qts, HWA0_HOP, 0x3);
    g_assert_cmphex(qtest_readl(qts, HWA0_HOP), ==, 0x3);
    psc_go_lpsc(qts, SDE_LPSC, 0);
    psc_go_lpsc(qts, SDE_LPSC, 3);
    g_assert_cmphex(qtest_readl(qts, HWA0_HOP), ==, 0x3);
    psc_go(qts, 0);
    psc_go(qts, 3);
    g_assert_cmphex(qtest_readl(qts, HWA0_HOP), ==, 0);
    qtest_quit(qts);
}

/*
 * Frames. DMPAC0_INTD_0 (0x0F401000) level set, line 0: group 1 has
 * PIPE_DONE 0-3 (bits 0-3) and TDONE of HWA 0, 1, 7, 8 (bits 24-27),
 * group 2 WDTIMER_ERR of HWA 0, 1, 7, 8 (bits 0-3).
 */
#define INTD            0x0f401000ULL
#define INTD_ENABLE(k)  (INTD + 0x100 + 4 * (k))
#define INTD_STATUS(k)  (INTD + 0x500 + 4 * (k))
#define INTD_CLR(k)     (INTD + 0x700 + 4 * (k))
#define FRAME_NS        50000       /* the model's frame-ns */
#define STATE(v)        extract32(v, 7, 4)

static uint32_t sch_ctl(QTestState *qts, const Sch *s)
{
    return qtest_readl(qts, HTS + s->base);
}

/* PRODn_BUF_CONTROL: COUNT_DEC, THRESHOLD, DEPTH */
#define BUF(dec, thr, depth)    ((dec) << 21 | (thr) << 13 | (depth))

/* DMA0 as the head of pipe of @pipe, @threads tasks */
static void head_of_pipe(QTestState *qts, int pipe, uint32_t threads)
{
    const Sch *d = find_sch(true, 0);

    qtest_writel(qts, HTS + d->base + 4, threads << 1 | 1);
    qtest_writel(qts, HTS + d->base, SCH_CTL(pipe));
}

static void intd_on(QTestState *qts)
{
    qtest_writel(qts, INTD_ENABLE(1), 0x0f00000f);
    qtest_writel(qts, INTD_ENABLE(2), 0x0000000f);
}

/* A frame of DMA0 -> HWA1 (SDE) runs to done after frame-ns */
static void test_frame_done(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const Sch *h1 = find_sch(false, 1), *h7 = find_sch(false, 7);

    intd_on(qts);
    head_of_pipe(qts, 2, 16);
    qtest_writel(qts, prod_addr(h1, 0) + 8, 7 << 8 | 2); /* post 7, pre 2 */
    qtest_writel(qts, prod_addr(h1, 0) + 4, BUF(1, 1, 4));
    qtest_writel(qts, prod_addr(h1, 0), 1);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(2));
    qtest_writel(qts, HTS + h7->base, SCH_CTL(2));
    g_assert_cmpuint(STATE(sch_ctl(qts, h1)), ==, 0);   /* not yet */
    qtest_writel(qts, PIPE(2), 1);
    g_assert_cmpuint(STATE(sch_ctl(qts, h1)), ==, 1);
    g_assert_cmpuint(STATE(sch_ctl(qts, find_sch(true, 0))), ==, 1);
    g_assert_cmpuint(count(qts, h1, 0), ==, 2);
    qtest_clock_step(qts, FRAME_NS - 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(2)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(2)), ==, 0);
    g_assert_cmpuint(STATE(sch_ctl(qts, h1)), ==, 0);
    g_assert_cmphex(sch_ctl(qts, h1), ==, SCH_CTL(2));  /* STATE 0 */
    g_assert_cmpuint(count(qts, h1, 0), ==, 7);         /* postload */
    /* PIPE_DONE_2, TDONE of HWA1 and HWA7 */
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==,
                    BIT(2) | BIT(25) | BIT(26));
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, 0);
    /* the next frame */
    qtest_writel(qts, INTD_CLR(1), 0xffffffff);
    qtest_writel(qts, PIPE(2), 1);
    g_assert_cmpuint(count(qts, h1, 0), ==, 2);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==,
                    BIT(2) | BIT(25) | BIT(26));
    /* pipeline 5 has no PIPE_DONE input: it ends all the same */
    qtest_writel(qts, INTD_CLR(1), 0xffffffff);
    head_of_pipe(qts, 5, 1);
    qtest_writel(qts, PIPE(5), 1);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(5)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==, 0);
    qtest_quit(qts);
}

/* What holds a frame, and its release */
static void test_frame_held(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const Sch *h1 = find_sch(false, 1), *d = find_sch(true, 0);

    intd_on(qts);
    /* no head of pipe: no task, no end */
    qtest_writel(qts, HTS + h1->base, SCH_CTL(1));
    qtest_writel(qts, PIPE(1), 1);
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 1);
    g_assert_cmpuint(STATE(sch_ctl(qts, h1)), ==, 1);
    /* HOP without a thread count is none either */
    qtest_writel(qts, HTS + d->base + 4, 1);
    qtest_writel(qts, HTS + d->base, SCH_CTL(1));
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 1);
    /* a head of pipe: it ends frame-ns after the release */
    qtest_writel(qts, HTS + d->base + 4, 8 << 1 | 1);
    qtest_clock_step(qts, FRAME_NS - 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 1);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==, BIT(1) | BIT(25));

    /* PAUSE holds; clearing it releases */
    qtest_writel(qts, INTD_CLR(1), 0xffffffff);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(1) | BIT(6));
    qtest_writel(qts, PIPE(1), 1);
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 1);
    g_assert_cmpuint(STATE(sch_ctl(qts, h1)), ==, 1);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(1));
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);

    /* a debug halt holds, unless the pipeline's PIPE_DBG_DIS is set */
    qtest_writel(qts, DBG_CNTL, HALT);
    qtest_writel(qts, PIPE(1), 1);
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 1);
    qtest_writel(qts, PIPE_DBG_CNTL, BIT(1));
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);
    qtest_writel(qts, PIPE_DBG_CNTL, 0);
    qtest_writel(qts, PIPE(1), 1);
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 1);
    qtest_writel(qts, DBG_CNTL, 0);                     /* resume */
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);

    /* PIPE_EN 0 on a running frame stops it: no done */
    qtest_writel(qts, INTD_CLR(1), 0xffffffff);
    qtest_writel(qts, PIPE(1), 1);
    qtest_writel(qts, PIPE(1), 0);
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==, 0);
    g_assert_cmpuint(STATE(sch_ctl(qts, h1)), ==, 0);
    qtest_quit(qts);
}

/* @pipe's frame is still held after a long wait: no PIPE_DONE */
static void assert_held(QTestState *qts, int pipe)
{
    qtest_clock_step(qts, 10 * FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(pipe)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)) & BIT(pipe), ==, 0);
}

/* @pipe's frame ends frame-ns from now, with its PIPE_DONE */
static void assert_ends(QTestState *qts, int pipe)
{
    qtest_clock_step(qts, FRAME_NS - 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(pipe)), ==, 1);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(pipe)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)) & BIT(pipe), ==,
                    BIT(pipe));
    qtest_writel(qts, INTD_CLR(1), 0xffffffff);
}

/*
 * Producer buffers and consumer pends at frame level: an enabled producer
 * socket with DEPTH 0 (the reset value) or THRESHOLD above DEPTH, or an
 * enabled consumer socket with nothing to pend it, holds the frame.
 */
static void test_sockets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const Sch *h1 = find_sch(false, 1), *h7 = find_sch(false, 7);
    const Sch *h12 = find_sch(false, 12), *d0 = find_sch(true, 0);
    uint64_t p1 = prod_addr(h1, 0), c7 = HTS + h7->base + 0x10;
    uint64_t c12 = HTS + h12->base + 0x10;

    intd_on(qts);
    head_of_pipe(qts, 2, 4);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(2));
    /* the reset BUF_CONTROL: DEPTH 0, no buffer */
    qtest_writel(qts, p1, 1);
    g_assert_cmphex(qtest_readl(qts, p1 + 4), ==, BUF(1, 1, 0));
    qtest_writel(qts, PIPE(2), 1);
    assert_held(qts, 2);
    qtest_writel(qts, p1 + 4, BUF(1, 1, 4));
    assert_ends(qts, 2);
    /* THRESHOLD above DEPTH: no pend; equal to it is fine */
    qtest_writel(qts, p1 + 4, BUF(1, 5, 4));
    qtest_writel(qts, PIPE(2), 1);
    assert_held(qts, 2);
    qtest_writel(qts, p1 + 4, BUF(1, 4, 4));
    assert_ends(qts, 2);
    /* a disabled socket's buffer does not matter */
    qtest_writel(qts, p1 + 4, BUF(1, 1, 0));
    qtest_writel(qts, p1, 0);
    qtest_writel(qts, PIPE(2), 1);
    assert_ends(qts, 2);
    /* nor a socket of a scheduler of another pipeline */
    qtest_writel(qts, p1, 1);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(3));
    qtest_writel(qts, PIPE(2), 1);
    assert_ends(qts, 2);

    /* a consumer with no producer elsewhere in the pipeline: no pend */
    qtest_writel(qts, p1 + 4, BUF(1, 1, 4));
    qtest_writel(qts, HTS + h7->base, SCH_CTL(2));
    qtest_writel(qts, c7, 5 << 1 | 1);                 /* CONS_EN */
    qtest_writel(qts, prod_addr(h7, 0) + 4, BUF(1, 1, 4));
    qtest_writel(qts, prod_addr(h7, 0), 1);            /* its own: no */
    qtest_writel(qts, PIPE(2), 1);
    assert_held(qts, 2);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(2));     /* HWA1 joins */
    assert_ends(qts, 2);
    qtest_writel(qts, c7, 5 << 1);                     /* CONS_EN off */
    qtest_writel(qts, HTS + h1->base, SCH_CTL(5));
    qtest_writel(qts, PIPE(2), 1);
    assert_ends(qts, 2);

    /* HWA12's spare consumer with EHWA_PROD waits for the host's pend */
    head_of_pipe(qts, 3, 1);
    qtest_writel(qts, HTS + h12->base, SCH_CTL(3));
    qtest_writel(qts, c12, 0x80000001);
    qtest_writel(qts, PIPE(3), 1);
    assert_held(qts, 3);
    qtest_writel(qts, c12, 0xc0000001);                /* SET_PEND */
    g_assert_cmphex(qtest_readl(qts, c12), ==, 0x80000001);
    assert_ends(qts, 3);
    /* used up by that frame; a pend set before PIPE_EN waits for it */
    qtest_writel(qts, PIPE(3), 1);
    assert_held(qts, 3);
    qtest_writel(qts, PIPE(3), 0);
    qtest_writel(qts, c12, 0xc0000001);
    qtest_writel(qts, PIPE(3), 1);
    assert_ends(qts, 3);
    /* without EHWA_PROD it is an ordinary consumer: DMA0's producer */
    qtest_writel(qts, c12, 1);
    qtest_writel(qts, PIPE(3), 1);
    assert_held(qts, 3);
    qtest_writel(qts, prod_addr(d0, 0) + 4, BUF(1, 1, 2));
    qtest_writel(qts, prod_addr(d0, 0), 1);
    assert_ends(qts, 3);
    /* a reset drops a pending SET_PEND */
    qtest_writel(qts, c12, 0xc0000001);
    qtest_system_reset(qts);
    intd_on(qts);
    head_of_pipe(qts, 3, 1);
    qtest_writel(qts, HTS + h12->base, SCH_CTL(3));
    qtest_writel(qts, c12, 0x80000001);
    qtest_writel(qts, PIPE(3), 1);
    assert_held(qts, 3);
    qtest_quit(qts);
}

/* HWA0 (DOF) never ends a task: the frame holds and its watchdog fires */
static void test_watchdog(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const Sch *h0 = find_sch(false, 0), *h1 = find_sch(false, 1);
    uint64_t wdt0 = HTS + h0->base + 8, wdt1 = HTS + h1->base + 8;

    intd_on(qts);
    head_of_pipe(qts, 0, 4);
    qtest_writel(qts, HTS + h0->base, SCH_CTL(0));
    qtest_writel(qts, HTS + h1->base, SCH_CTL(0));
    qtest_writel(qts, wdt0, 1);                         /* 64K */
    qtest_writel(qts, wdt1, 1);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 1);     /* no frame */
    qtest_writel(qts, PIPE(0), 1);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 3);     /* active */
    /* 1000 ns at 720 MHz */
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 720 << 8 | 3);
    g_assert_cmphex(qtest_readl(qts, wdt1), ==, 3);
    /* 65536 cycles: 91022.2 ns from the start */
    qtest_clock_step(qts, 90022 - 1000);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 0x10000 << 8 | 1);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, PIPE(0)), ==, 1);  /* held */
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==, 0);
    /* once per frame */
    qtest_writel(qts, INTD_CLR(2), 0xffffffff);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, 0);
    /* the frame stopped: the counts stay, the timers are inactive */
    qtest_writel(qts, PIPE(0), 0);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 0x10000 << 8 | 1);
    g_assert_cmphex(qtest_readl(qts, wdt1), ==, 1);
    /* 128K: the 17-bit count stops at 1FFFFh, after 182044.4 ns */
    qtest_writel(qts, wdt0, 5);
    qtest_writel(qts, PIPE(0), 1);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 7);
    qtest_clock_step(qts, 182043);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 0x1ffff << 8 | 5);
    /* without WDTIMER_EN nothing counts: the last count stays */
    qtest_writel(qts, PIPE(0), 0);
    qtest_writel(qts, INTD_CLR(2), 0xffffffff);
    qtest_writel(qts, wdt0, 0);
    qtest_writel(qts, PIPE(0), 1);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readl(qts, wdt0), ==, 0x1ffff << 8);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(2)), ==, 0);
    qtest_quit(qts);
}

/* The BW limiter: a frame of N tasks takes N x BW_CYCLE_COUNT cycles */
static void test_bw_limiter(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const Sch *h1 = find_sch(false, 1);

    head_of_pipe(qts, 3, 10);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(3));
    /* 10 x 7200 cycles at 720 MHz: 100 us */
    qtest_writel(qts, HTS + h1->base + 12, 7200 << 8 | 2 << 1 | 1);
    qtest_writel(qts, PIPE(3), 1);
    qtest_clock_step(qts, 100000 - 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(3)), ==, 1);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(3)), ==, 0);
    /* shorter than frame-ns: frame-ns */
    qtest_writel(qts, HTS + h1->base + 12, 72 << 8 | 1);
    qtest_writel(qts, PIPE(3), 1);
    qtest_clock_step(qts, FRAME_NS - 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(3)), ==, 1);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, PIPE(3)), ==, 0);
    /* disabled: frame-ns */
    qtest_writel(qts, HTS + h1->base + 12, 7200 << 8);
    qtest_writel(qts, PIPE(3), 1);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(3)), ==, 0);
    qtest_quit(qts);
}

/*
 * The HTS runs the SDE: a frame of a pipeline holding HWA1 gives the SDE
 * its init at the start and one task start per task at the end, through
 * the DMPAC top block's enables; the SDE's block and frame done reach
 * DMPAC0_INTD_0 inputs 16 and 17
 */
#define TOP_ENABLE      0x0f400018ULL
#define SDE_CTRL        0x0f500004ULL
#define SDE_STATUS      0x0f500008ULL
#define SDE_IMGRES      0x0f50000cULL
#define SDE_SDEEN       0x2u
#define SDE_IDLE        0x400u
#define SDE_RUN         0x151u
#define SDE_BLK_DONE    BIT(16)
#define SDE_FRAME_DONE  BIT(17)

static void sde_pipe(QTestState *qts, int pipe, uint32_t tasks)
{
    const Sch *h1 = find_sch(false, 1), *h7 = find_sch(false, 7);

    head_of_pipe(qts, pipe, tasks);
    qtest_writel(qts, prod_addr(h1, 0) + 4, BUF(1, 1, 4));
    qtest_writel(qts, prod_addr(h1, 0), 1);
    qtest_writel(qts, HTS + h1->base, SCH_CTL(pipe));
    qtest_writel(qts, HTS + h7->base, SCH_CTL(pipe));
}

static void test_sde_engine(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    intd_on(qts);
    qtest_writel(qts, INTD_ENABLE(0), SDE_BLK_DONE | SDE_FRAME_DONE);
    qtest_writel(qts, TOP_ENABLE, 0x5);             /* DMPAC_EN, SDE_EN */
    qtest_writel(qts, SDE_IMGRES, 0);               /* 128x64: 2 x 7 blocks */
    qtest_writel(qts, SDE_CTRL, SDE_SDEEN);

    /* 14 tasks cover the 14 blocks: the SDE's frame is done */
    sde_pipe(qts, 1, 14);
    g_assert_cmphex(qtest_readl(qts, SDE_STATUS), ==, SDE_IDLE);
    qtest_writel(qts, PIPE(1), 1);
    g_assert_cmphex(qtest_readl(qts, SDE_STATUS), ==, SDE_RUN);  /* init */
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(0)), ==, 0);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SDE_STATUS), ==, SDE_IDLE);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(0)), ==,
                    SDE_BLK_DONE | SDE_FRAME_DONE);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(1)), ==,
                    BIT(1) | BIT(25) | BIT(26));     /* PIPE_DONE_1, TDONE */

    /* 13 tasks: blocks done, the SDE's frame not */
    qtest_writel(qts, INTD_CLR(0), 0xffffffff);
    qtest_writel(qts, INTD_CLR(1), 0xffffffff);
    head_of_pipe(qts, 1, 13);
    qtest_writel(qts, PIPE(1), 1);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SDE_STATUS), ==, SDE_RUN);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(0)), ==, SDE_BLK_DONE);

    /* SDE_EN 0 in the top block: the HTS's lines are dropped */
    qtest_writel(qts, SDE_CTRL, 0);                 /* ends the SDE frame */
    qtest_writel(qts, SDE_CTRL, SDE_SDEEN);
    qtest_writel(qts, TOP_ENABLE, 0x1);
    qtest_writel(qts, INTD_CLR(0), 0xffffffff);
    head_of_pipe(qts, 1, 14);
    qtest_writel(qts, PIPE(1), 1);
    g_assert_cmphex(qtest_readl(qts, SDE_STATUS), ==, SDE_IDLE);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, PIPE(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(0)), ==, 0);

    /* a pipeline without HWA1 does not start the SDE */
    qtest_writel(qts, TOP_ENABLE, 0x5);
    qtest_writel(qts, HTS + find_sch(false, 1)->base, SCH_CTL(2));
    qtest_writel(qts, HTS + find_sch(false, 7)->base, SCH_CTL(2));
    head_of_pipe(qts, 1, 14);
    qtest_writel(qts, PIPE(1), 1);
    g_assert_cmphex(qtest_readl(qts, SDE_STATUS), ==, SDE_IDLE);
    qtest_clock_step(qts, FRAME_NS);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(0)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dmpac-hts/registers", test_registers);
    qtest_add_func("/j784s4-dmpac-hts/start-all", test_start_all);
    qtest_add_func("/j784s4-dmpac-hts/start-rules", test_start_rules);
    qtest_add_func("/j784s4-dmpac-hts/pattern-adapter", test_pattern_adapter);
    qtest_add_func("/j784s4-dmpac-hts/prod-dec", test_prod_dec);
    qtest_add_func("/j784s4-dmpac-hts/debug", test_debug);
    qtest_add_func("/j784s4-dmpac-hts/widths", test_widths);
    qtest_add_func("/j784s4-dmpac-hts/reset", test_reset);
    qtest_add_func("/j784s4-dmpac-hts/frame-done", test_frame_done);
    qtest_add_func("/j784s4-dmpac-hts/frame-held", test_frame_held);
    qtest_add_func("/j784s4-dmpac-hts/watchdog", test_watchdog);
    qtest_add_func("/j784s4-dmpac-hts/bw-limiter", test_bw_limiter);
    qtest_add_func("/j784s4-dmpac-hts/sockets", test_sockets);
    qtest_add_func("/j784s4-dmpac-hts/sde-engine", test_sde_engine);
    return g_test_run();
}
