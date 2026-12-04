/*
 * qtest for the J784S4 VPAC UTC DRUs (hw/dma/ti-k3-dru.c, wired by
 * ti_j784s4_realize_vpac_utc() in hw/arm/ti-j784s4.c).
 *
 * Values: TI's register workbook J784S4_Registers_Public_20250808 sheet
 * 248_VPAC0, regions VPAC_DRU_UTC_VPAC0 (UTC0) and VPAC_DRU_UTC_VPAC1
 * (UTC1), instances VPAC0 0x03A00000 / 0x03B00000, VPAC1 0x03E00000 /
 * 0x03F00000. Behaviour: TRM SPRUJ52E 6.7.2.6 (UTC0 32 channels, UTC1
 * 64), 6.7.2.4 Tables 6-125 / 6-126 (UTC events into the VPAC INTD),
 * 6.7.2.3 (MAIN_RST resets the UTCs), 10.4.3.1.2 (channel configuration),
 * 10.4.3.1.5 (teardown), 10.4.3.8 Table 10-236 (no direct TR submission);
 * the LOCALOUT events into the VPAC HTS DMA schedulers: 6.7.2.6 (UTC0
 * channel_number 64-95, UTC1 0-63), 6.7.2.13.2.1 / 6.7.2.13.2.2 (one
 * line per UTC trigger, DMA_CHANNEL_NO), sheet 248 HOP / PRODn fields.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define SPI_VPAC0(k)    (168 + (k))     /* SPI_IN 200 + k */

#define VPAC(i)         ((i) ? 0x03c00000ULL : 0x03800000ULL)
#define UTC(i, k)       (VPAC(i) + 0x200000 + (k) * 0x100000)

#define PID             0x0
#define CAPS            0x8
#define PRI_MASK0       0x40
#define SHARED_EVT_SET  0x4000
#define COMP_EVT_SET0   0x4040
#define ERR_EVT_SET0    0x4080
#define LOCAL_EVT_SET0  0x40c0
#define QCFG(j)         (0x8000 + (j) * 8)
#define QSTATUS(j)      (0x8040 + (j) * 8)
#define CHNRT_CFG(c)    (0x40000 + (c) * 0x100)
#define CHNRT_OES(c)    (0x40020 + (c) * 0x100)
#define CHNRT_SCHED(c)  (0x40060 + (c) * 0x100)
#define CHRT_CTL(c)     (0x60000 + (c) * 0x100)
#define CHRT_DET(c)     (0x60010 + (c) * 0x100)
#define CHRT_CNT(c)     (0x60018 + (c) * 0x100)
#define CURR_TR(c)      (0x80000 + (c) * 0x100)
#define CORE(c)         (0xa0000 + (c) * 0x100)    /* DRU0's set 0 */
#define CAUSE(y)        (0xe0000 + (y) * 8)

#define CTL_EN          0x80000000u
#define CTL_TDOWN       0x40000000u

/* VPAC INTD, line 0 level set: ENABLE / STATUS of group k */
#define INTD_EN_L(k)    (0x004100 + (k) * 4)
#define INTD_ST_L(k)    (0x004500 + (k) * 4)

/* MAIN PSC0: VPAC0 PD 29 LPSC 106, VPAC1 PD 34 LPSC 112 */
#define MAIN_PSC        0x00400000ULL
#define PSC_PTCMD       (MAIN_PSC + 0x120)
#define PSC_PDCTL(n)    (MAIN_PSC + 0x300 + 4 * (n))
#define PSC_MDSTAT(n)   (MAIN_PSC + 0x800 + 4 * (n))
#define PSC_MDCTL(n)    (MAIN_PSC + 0xa00 + 4 * (n))

static const uint64_t utc_pid[2] = { 0x662C1102, 0x662C0902 };
static const uint32_t utc_chans[2] = { 32, 64 };

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint64_t rq(QTestState *q, int i, int k, uint32_t off)
{
    return qtest_readq(q, UTC(i, k) + off);
}

static void wq(QTestState *q, int i, int k, uint32_t off, uint64_t v)
{
    qtest_writeq(q, UTC(i, k) + off, v);
}

/* The sheet's reset values, all four UTCs */
static void test_reset_values(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < 2; k++) {
            g_assert_cmphex(rq(q, i, k, PID), ==, utc_pid[k]);
            g_assert_cmphex(rq(q, i, k, CAPS), ==, 0x59000D0F00ULL);
            g_assert_cmphex(qtest_readl(q, UTC(i, k) + CAPS + 4), ==, 0x59);
            g_assert_cmphex(rq(q, i, k, PRI_MASK0), ==, 0);
            for (int j = 0; j < 5; j++) {
                g_assert_cmphex(rq(q, i, k, QCFG(j)), ==, 0);
                g_assert_cmphex(rq(q, i, k, QSTATUS(j)), ==, 0);
            }
            for (uint32_t c = 0; c < utc_chans[k]; c += utc_chans[k] - 1) {
                g_assert_cmphex(rq(q, i, k, CHNRT_CFG(c)), ==, 0);
                g_assert_cmphex(rq(q, i, k, CHNRT_OES(c)), ==, 0);
                g_assert_cmphex(rq(q, i, k, CHNRT_SCHED(c)), ==, 0);
                g_assert_cmphex(rq(q, i, k, CHRT_CTL(c)), ==, 0);
                g_assert_cmphex(rq(q, i, k, CHRT_DET(c)), ==, 0);
                g_assert_cmphex(rq(q, i, k, CHRT_CNT(c)), ==, 0);
                g_assert_cmphex(rq(q, i, k, CURR_TR(c)), ==, 0);
            }
            for (int y = 0; y < 4; y++) {
                g_assert_cmphex(rq(q, i, k, CAUSE(y)), ==, 0);
            }
            /* no MMU region (DRU0 reads MMU_PID 60F00000h there) */
            g_assert_cmphex(rq(q, i, k, 0xa000), ==, 0);
        }
    }
    qtest_quit(q);
}

/* R/W fields, R fields, queue and channel counts (sheet 248) */
static void test_access(void)
{
    QTestState *q = start();

    for (int k = 0; k < 2; k++) {
        uint32_t last = utc_chans[k] - 1;

        /* identity: R */
        wq(q, 0, k, PID, 0);
        wq(q, 0, k, CAPS, 0);
        g_assert_cmphex(rq(q, 0, k, PID), ==, utc_pid[k]);
        g_assert_cmphex(rq(q, 0, k, CAPS), ==, 0x59000D0F00ULL);
        /* PRI_MASK0: MASK63-0 R/W */
        wq(q, 0, k, PRI_MASK0, 0x8000000000000001ULL);
        g_assert_cmphex(rq(q, 0, k, PRI_MASK0), ==, 0x8000000000000001ULL);
        /* QUEUE_CFG_j, j 0-4: REARB_WAIT, CONSECUTIVE_TRANS, QOS,
         * ORDERID, PRI; QUEUE_STATUS_j R; no queue 5 */
        for (int j = 0; j < 5; j++) {
            wq(q, 0, k, QCFG(j), ~0ULL);
            g_assert_cmphex(rq(q, 0, k, QCFG(j)), ==, 0xFFFF07F7);
            wq(q, 0, k, QSTATUS(j), ~0ULL);
            g_assert_cmphex(rq(q, 0, k, QSTATUS(j)), ==, 0);
        }
        wq(q, 0, k, QCFG(5), ~0ULL);
        g_assert_cmphex(rq(q, 0, k, QCFG(5)), ==, 0);
        /* CHNRT CFG: PAUSE_ON_ERR, CHAN_TYPE_OWNER (no ATYPE); CHOES0
         * EVT_NUM; CHST_SCHED QUEUE */
        wq(q, 0, k, CHNRT_CFG(last), ~0ULL);
        g_assert_cmphex(rq(q, 0, k, CHNRT_CFG(last)), ==, 0x80080000);
        wq(q, 0, k, CHNRT_OES(last), ~0ULL);
        g_assert_cmphex(rq(q, 0, k, CHNRT_OES(last)), ==, 0xffff);
        wq(q, 0, k, CHNRT_SCHED(last), ~0ULL);
        g_assert_cmphex(rq(q, 0, k, CHNRT_SCHED(last)), ==, 7);
        /* no channel past the last one */
        wq(q, 0, k, CHNRT_OES(last + 1), 9);
        g_assert_cmphex(rq(q, 0, k, CHNRT_OES(last + 1)), ==, 0);
        /* enabled: the configuration takes no write (10.4.3.1.2.1) */
        wq(q, 0, k, CHNRT_CFG(1), 0);
        wq(q, 0, k, CHNRT_OES(1), 0x12);
        qtest_writel(q, UTC(0, k) + CHRT_CTL(1), CTL_EN);
        g_assert_cmphex(rq(q, 0, k, CHRT_CTL(1)), ==, CTL_EN);
        wq(q, 0, k, CHNRT_OES(1), 0x34);
        g_assert_cmphex(rq(q, 0, k, CHNRT_OES(1)), ==, 0x12);
        /* no direct TR submission (Table 10-236): no TR is taken */
        for (int w = 15; w >= 0; w--) {
            qtest_writel(q, UTC(0, k) + CORE(1) + 4 * w, w ? 0 : 8);
        }
        qtest_writeq(q, UTC(0, k) + CURR_TR(1), 8);
        g_assert_cmphex(rq(q, 0, k, CHRT_DET(1)), ==, 0);
        g_assert_cmphex(rq(q, 0, k, CURR_TR(1)), ==, 0);
        /* teardown of a channel with no TR: CHRT_CTL clears (10.4.3.1.5) */
        qtest_writel(q, UTC(0, k) + CHRT_CTL(1), CTL_EN | CTL_TDOWN);
        g_assert_cmphex(rq(q, 0, k, CHRT_CTL(1)), ==, 0);
        wq(q, 0, k, CHNRT_OES(1), 0x34);
        g_assert_cmphex(rq(q, 0, k, CHNRT_OES(1)), ==, 0x34);
    }
    /* each instance is its own */
    g_assert_cmphex(rq(q, 1, 0, PRI_MASK0), ==, 0);
    g_assert_cmphex(rq(q, 0, 1, CHNRT_OES(31)), ==, 0);
    g_assert_cmphex(rq(q, 0, 0, CHNRT_OES(31)), ==, 0xffff);
    qtest_quit(q);
}

/* Event SET registers into the VPAC INTD (Tables 6-125 / 6-126) */
static void test_events(void)
{
    QTestState *q = start();

    for (int g = 4; g < 8; g++) {
        qtest_writel(q, VPAC(0) + INTD_EN_L(g), 0xffffffff);
        qtest_writel(q, VPAC(1) + INTD_EN_L(g), 0xffffffff);
    }
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));

    /* LOCALOUT events reach no INTD bit */
    wq(q, 0, 0, LOCAL_EVT_SET0, 0xffffffff);
    wq(q, 0, 1, LOCAL_EVT_SET0, 0xffffffff);
    for (int g = 4; g < 8; g++) {
        g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(g)), ==, 0);
    }
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));

    /* UTC0 COMPLETE[n]: group 4 bit n */
    wq(q, 0, 0, COMP_EVT_SET0, BIT(5) | BIT(31));
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(4)), ==,
                    BIT(5) | BIT(31));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    /* UTC1 COMPLETE[n], n < 32: group 5 bit n */
    wq(q, 0, 1, COMP_EVT_SET0, BIT(7));
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(5)), ==, BIT(7));
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(6)), ==, 0);
    /* errors: group 7 bit 0 UTC0_ERR, 1 UTC1_ERR, 2/3 PROT_ERR */
    wq(q, 0, 0, ERR_EVT_SET0, BIT(3));
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(7)), ==, BIT(0));
    wq(q, 0, 1, ERR_EVT_SET0, BIT(9));
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(7)), ==,
                    BIT(0) | BIT(1));
    wq(q, 0, 0, SHARED_EVT_SET, 1);
    wq(q, 0, 1, SHARED_EVT_SET, 1);
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(7)), ==, 0xf);
    /* the SET registers read 0 and the channels are unchanged */
    g_assert_cmphex(rq(q, 0, 0, COMP_EVT_SET0), ==, 0);
    g_assert_cmphex(rq(q, 0, 0, CAUSE(0)), ==, 0);
    /* VPAC1's UTCs go to VPAC1's INTD only */
    g_assert_cmphex(qtest_readl(q, VPAC(1) + INTD_ST_L(4)), ==, 0);
    wq(q, 1, 0, COMP_EVT_SET0, BIT(2));
    g_assert_cmphex(qtest_readl(q, VPAC(1) + INTD_ST_L(4)), ==, BIT(2));
    g_assert_cmphex(qtest_readl(q, VPAC(0) + INTD_ST_L(4)), ==,
                    BIT(5) | BIT(31));
    qtest_quit(q);
}

/* VPAC0 HTS DMA schedulers DMA0 / DMA1 (sheet 248, region VPAC_HTS) */
#define HTS_PIPE(p)     (0x010000 + (p) * 4)
#define DMA_CTL(d)      (0x015740 + (d) * 0x40)
#define DMA_HOP(d)      (0x015744 + (d) * 0x40)
#define DMA_PCTL(d)     (0x015760 + (d) * 0x40)
#define DMA_PBUF(d)     (0x015764 + (d) * 0x40)
#define DMA_PCNT(d)     (0x015768 + (d) * 0x40)
#define TDONE(v)        (((v) >> 17) & 0x1fff)
#define PCOUNT(v)       ((v) >> 19)
#define FRAME_NS        100000      /* the VPAC's frame-ns property */

static uint32_t hts(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC(0) + off);
}

/*
 * A UTC channel's LOCALOUT is a task done of the HTS DMA scheduler whose
 * DMA_CHANNEL_NO names it while its pipeline runs: TDONE_COUNT + 1, the
 * producer COUNT + 1 up to DEPTH; UTC1 channel n is n, UTC0 channel n is
 * 64 + n; nothing before PIPE_EN or after the pipeline is done.
 */
static void test_hts_task_done(void)
{
    QTestState *q = start();

    /* DMA0 on UTC1 channel 5, DMA1 on UTC0 channel 5 (= 69), pipeline 0 */
    for (int d = 0; d < 2; d++) {
        uint32_t ch = d ? 64 + 5 : 5;

        qtest_writel(q, VPAC(0) + DMA_HOP(d), BIT(16) | (6 << 1) | 1);
        qtest_writel(q, VPAC(0) + DMA_PCTL(d), 1);         /* PROD_EN */
        /* COUNT_DEC 1, THRESHOLD 1, DEPTH 2 */
        qtest_writel(q, VPAC(0) + DMA_PBUF(d), 0x802002);
        /* COUNT_POSTLOAD 3, COUNT_PRELOAD 0 */
        qtest_writel(q, VPAC(0) + DMA_PCNT(d), 3 << 10);
        qtest_writel(q, VPAC(0) + DMA_CTL(d), (ch << 13) | 1);
    }
    g_assert_cmphex(hts(q, DMA_CTL(0)) & 0x1fe001, ==, (5 << 13) | 1);

    /* not running yet: no count */
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 0);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(0))), ==, 0);

    qtest_writel(q, VPAC(0) + HTS_PIPE(0), 1);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(0))), ==, 0);   /* preload */

    /* UTC1 channel 5: DMA0 only */
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 1);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(0))), ==, 1);
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(1))), ==, 0);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(1))), ==, 0);
    /* another channel of UTC1 counts for no one */
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(6));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 1);
    /* the producer count stops at DEPTH 2, TDONE_COUNT goes on */
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(5));
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 3);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(0))), ==, 2);

    /* UTC0 channel 5 is channel_number 69: DMA1 only */
    wq(q, 0, 0, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(1))), ==, 1);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(1))), ==, 1);
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 3);

    /* VPAC1's UTCs count for VPAC1's HTS only */
    wq(q, 1, 1, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 3);

    /* the frame's end: TDONE_COUNT the thread count, COUNT the postload */
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(hts(q, HTS_PIPE(0)) & 1, ==, 0);
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 6);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(0))), ==, 3);
    /* done: a LOCALOUT changes nothing */
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, DMA_HOP(0))), ==, 6);
    g_assert_cmpuint(PCOUNT(hts(q, DMA_PCNT(0))), ==, 3);
    qtest_quit(q);
}

/* HWA14 (sheet 248 offsets): an HWA scheduler with DMA_CHANNEL_NO */
#define H14_CTL         0x0122c0
#define H14_HOP         0x0122c4
#define H14_SKIP        0x0122d0
#define H14_PCTL(m)     (0x012360 + (m) * 0x20)
#define H14_PBUF(m)     (0x012364 + (m) * 0x20)
#define H14_PCNT(m)     (0x012368 + (m) * 0x20)

/*
 * An HWA14 scheduler with DMA_CHANNEL_NO takes its UTC channel's LOCALOUT
 * as a task done; SKIP_CONTROL (SKIP_TOP 1, SKIP_BOT 4) keeps the first
 * and the fourth-on task dones out of the SKIP_PEND_EN producer's count.
 */
static void test_hts_skip(void)
{
    QTestState *q = start();
    static const uint32_t p0[] = { 0, 1, 2, 2, 2 };

    qtest_writel(q, VPAC(0) + H14_HOP, BIT(16) | (8 << 1) | 1);
    qtest_writel(q, VPAC(0) + H14_PCTL(0), BIT(17) | 1);  /* SKIP_PEND_EN */
    qtest_writel(q, VPAC(0) + H14_PCTL(1), 1);
    qtest_writel(q, VPAC(0) + H14_PBUF(0), 0x802008);      /* DEPTH 8 */
    qtest_writel(q, VPAC(0) + H14_PBUF(1), 0x802008);
    qtest_writel(q, VPAC(0) + H14_SKIP, (4 << 16) | 1);
    g_assert_cmphex(hts(q, H14_SKIP), ==, (4 << 16) | 1);
    /* UTC1 channel 7, pipeline 1 */
    qtest_writel(q, VPAC(0) + H14_CTL, (7 << 13) | (1 << 1) | 1);
    qtest_writel(q, VPAC(0) + HTS_PIPE(1), 1);

    for (int k = 0; k < 5; k++) {
        wq(q, 0, 1, LOCAL_EVT_SET0, BIT(7));
        g_assert_cmpuint(TDONE(hts(q, H14_HOP)), ==, k + 1);
        g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(0))), ==, p0[k]);
        g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(1))), ==, k + 1);
    }

    /* TDONE_COUNT_EN off: nothing skipped, nothing counted in TDONE */
    qtest_writel(q, VPAC(0) + H14_HOP, (8 << 1) | 1);
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(7));
    g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(0))), ==, 3);
    g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(1))), ==, 6);
    qtest_quit(q);
}

#define H14_CSET(k)     (0x0122e0 + (k) * 4)

/*
 * CHANNEL_LINK_EN: HWA14 with DMA_CHANNEL_NO 4 takes its task dones from
 * channel 4 COUNT_SET0.COUNT0 times, then channel 5 COUNT1 times, then
 * set1's channels 6/7 (zero counts skipped), wrapping to channel 4, until
 * the HOP thread count; other channels' LOCALOUTs change nothing.
 */
static void test_hts_channel_link(void)
{
    QTestState *q = start();
    /* UTC1 channel of each LOCALOUT, and TDONE_COUNT after it */
    static const struct { int ch; uint32_t t; } seq[] = {
        { 5, 0 }, { 4, 1 }, { 4, 2 }, { 4, 2 }, { 5, 3 }, { 7, 4 },
        { 6, 4 }, { 7, 5 }, { 4, 6 }, { 5, 6 }, { 4, 7 }, { 5, 8 },
        { 7, 8 }, { 4, 8 },
    };

    qtest_writel(q, VPAC(0) + H14_HOP, BIT(16) | (8 << 1) | 1);
    qtest_writel(q, VPAC(0) + H14_PCTL(0), 1);
    qtest_writel(q, VPAC(0) + H14_PBUF(0), 0x802010);      /* DEPTH 16 */
    qtest_writel(q, VPAC(0) + H14_CSET(0), (1 << 16) | 2);  /* ch 4 x2, 5 x1 */
    qtest_writel(q, VPAC(0) + H14_CSET(1), (2 << 16) | 0);  /* ch 7 x2 */
    g_assert_cmphex(hts(q, H14_CSET(0)), ==, 0x10002);
    g_assert_cmphex(hts(q, H14_CSET(1)), ==, 0x20000);
    qtest_writel(q, VPAC(0) + H14_CTL, BIT(25) | (4 << 13) | (1 << 1) | 1);
    g_assert_cmphex(hts(q, H14_CTL) & BIT(25), ==, BIT(25));
    qtest_writel(q, VPAC(0) + HTS_PIPE(1), 1);

    for (unsigned k = 0; k < ARRAY_SIZE(seq); k++) {
        wq(q, 0, 1, LOCAL_EVT_SET0, BIT(seq[k].ch));
        g_assert_cmpuint(TDONE(hts(q, H14_HOP)), ==, seq[k].t);
        g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(0))), ==, seq[k].t);
    }

    /* CHANNEL_LINK_EN off: channel 4 only, past the thread count */
    qtest_writel(q, VPAC(0) + H14_CTL, (4 << 13) | (1 << 1) | 1);
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(5));
    g_assert_cmpuint(TDONE(hts(q, H14_HOP)), ==, 8);
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(4));
    g_assert_cmpuint(TDONE(hts(q, H14_HOP)), ==, 9);
    qtest_quit(q);
}

#define HTS_EVGEN(k)    (0x010054 + (k) * 4)

/*
 * BLOCK_PEND_EN: HWA14's producer 0 reads BLOCK_PEND_STATUS after its
 * pipeline 1's end and takes no task done while it is set; with
 * BLOCK_PEND_AUTOCLR_EN and CLRSELECT 2 the end of pipeline 2
 * (HTS_EVENT_GEN2 = pipeline_eop[2], index 26) clears it; producer 1
 * without BLOCK_PEND_EN counts on.
 */
static void test_hts_block_pend(void)
{
    QTestState *q = start();
    uint32_t pctl0 = BIT(15) | (2 << 11) | BIT(10) | 1;

    qtest_writel(q, VPAC(0) + HTS_EVGEN(2), 26);
    qtest_writel(q, VPAC(0) + H14_PCTL(0), pctl0);
    qtest_writel(q, VPAC(0) + H14_PCTL(1), 1);
    qtest_writel(q, VPAC(0) + H14_PBUF(0), 0x802008);      /* DEPTH 8 */
    qtest_writel(q, VPAC(0) + H14_PBUF(1), 0x802008);
    g_assert_cmphex(hts(q, H14_PCTL(0)), ==, pctl0);
    /* UTC1 channel 7, pipeline 1 */
    qtest_writel(q, VPAC(0) + H14_CTL, (7 << 13) | (1 << 1) | 1);
    qtest_writel(q, VPAC(0) + HTS_PIPE(1), 1);
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(7));
    g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(0))), ==, 1);
    g_assert_cmphex(hts(q, H14_PCTL(0)) & BIT(14), ==, 0);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(hts(q, HTS_PIPE(1)) & 1, ==, 0);
    g_assert_cmphex(hts(q, H14_PCTL(0)), ==, pctl0 | BIT(14));
    g_assert_cmphex(hts(q, H14_PCTL(1)), ==, 1);

    /* blocked: the next frame's task done leaves producer 0's COUNT */
    qtest_writel(q, VPAC(0) + HTS_PIPE(1), 1);
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(7));
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(7));
    g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(0))), ==, 0);
    g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(1))), ==, 2);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(hts(q, H14_PCTL(0)) & BIT(14), ==, BIT(14));

    /* pipeline 2's end, selected by EVENT_GEN2, clears it */
    qtest_writel(q, VPAC(0) + HTS_PIPE(2), 1);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(hts(q, HTS_PIPE(2)) & 1, ==, 0);
    g_assert_cmphex(hts(q, H14_PCTL(0)), ==, pctl0);

    /* without AUTOCLR_EN it stays until software writes it 0 */
    qtest_writel(q, VPAC(0) + H14_PCTL(0), BIT(15) | (2 << 11) | 1);
    qtest_writel(q, VPAC(0) + HTS_PIPE(1), 1);
    qtest_clock_step(q, FRAME_NS + 1);
    qtest_writel(q, VPAC(0) + HTS_PIPE(2), 1);
    qtest_clock_step(q, FRAME_NS + 1);
    g_assert_cmphex(hts(q, H14_PCTL(0)) & BIT(14), ==, BIT(14));
    qtest_writel(q, VPAC(0) + H14_PCTL(0), 1);
    qtest_writel(q, VPAC(0) + HTS_PIPE(1), 1);
    wq(q, 0, 1, LOCAL_EVT_SET0, BIT(7));
    g_assert_cmpuint(PCOUNT(hts(q, H14_PCNT(0))), ==, 1);
    qtest_quit(q);
}

static void dirty(QTestState *q, int i)
{
    for (int k = 0; k < 2; k++) {
        wq(q, i, k, PRI_MASK0, 0x5a);
        wq(q, i, k, QCFG(4), 0x701);
        wq(q, i, k, CHNRT_SCHED(3), 2);
        qtest_writel(q, UTC(i, k) + CHRT_CTL(3), CTL_EN);
    }
}

static bool clean(QTestState *q, int i)
{
    bool ok = true;

    for (int k = 0; k < 2; k++) {
        ok = ok && rq(q, i, k, PRI_MASK0) == 0 && rq(q, i, k, QCFG(4)) == 0 &&
             rq(q, i, k, CHNRT_SCHED(3)) == 0 && rq(q, i, k, CHRT_CTL(3)) == 0;
    }
    return ok;
}

static void psc_go(QTestState *q, int pd, int lpsc, uint32_t state)
{
    qtest_writel(q, PSC_MDCTL(lpsc), state);
    qtest_writel(q, PSC_PTCMD, 1u << pd);
    g_assert_cmphex(qtest_readl(q, PSC_MDSTAT(lpsc)) & 0x3f, ==, state);
}

/* System reset; MAIN_RST (the VPAC's LPSC module reset, 6.7.2.3) */
static void test_module_reset(void)
{
    QTestState *q = start();

    dirty(q, 0);
    dirty(q, 1);
    qtest_system_reset(q);
    g_assert_true(clean(q, 0));
    g_assert_true(clean(q, 1));

    qtest_writel(q, PSC_PDCTL(29), 1);
    psc_go(q, 29, 106, 3);
    dirty(q, 0);
    dirty(q, 1);
    g_assert_false(clean(q, 0));
    /* VPAC0's LPSC to SwRstDisable: VPAC0's UTCs reset, VPAC1's not */
    psc_go(q, 29, 106, 0);
    g_assert_true(clean(q, 0));
    g_assert_false(clean(q, 1));
    g_assert_cmphex(rq(q, 1, 1, PRI_MASK0), ==, 0x5a);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-utc/reset-values", test_reset_values);
    qtest_add_func("/j784s4-vpac-utc/access", test_access);
    qtest_add_func("/j784s4-vpac-utc/events", test_events);
    qtest_add_func("/j784s4-vpac-utc/module-reset", test_module_reset);
    qtest_add_func("/j784s4-vpac-utc/hts-task-done", test_hts_task_done);
    qtest_add_func("/j784s4-vpac-utc/hts-skip", test_hts_skip);
    qtest_add_func("/j784s4-vpac-utc/hts-channel-link",
                   test_hts_channel_link);
    qtest_add_func("/j784s4-vpac-utc/hts-block-pend", test_hts_block_pend);
    return g_test_run();
}
