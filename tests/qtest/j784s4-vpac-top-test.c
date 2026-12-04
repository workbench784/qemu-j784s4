/*
 * qtest for the J784S4 VPAC subsystem-level behaviour outside the
 * accelerators (hw/misc/ti-j784s4-vpac-top.c.inc): CTSET2, INTD vectors,
 * HTS hardware pipeline enable and HTS debug halt.  Values: TI's register
 * workbook J784S4_Registers_Public_20250808 sheet 248_VPAC0; INTD events:
 * TRM SPRUJ52E 6.7.2.4 Tables 6-124 and 6-127; VPAC0_VPAC_LEVEL_OUT_0 is
 * GIC SPI 168.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define SPI_VPAC0(k)    (168 + (k))

#define ENABLE          0x000004
#define CTSETID         0x002000
#define CTGRST0         0x0029f8
#define CTCR0           0x002a00
#define CTOWN0          0x002a80
#define CTIRQSTAT_RAW   0x002c04
#define CTIRQSTAT       0x002c08
#define CTIRQEN_SET     0x002c0c
#define CTIRQEN_CLR     0x002c10
#define SPI_VPAC1(k)    (622 + (k))
#define INTD_EN_L(n, k) (0x004100 + (n) * 0x20 + (k) * 4)
#define INTD_EN_P(n, k) (0x0041c0 + (n) * 0x20 + (k) * 4)
#define INTD_ST_L(n, k) (0x004500 + (n) * 0x20 + (k) * 4)
#define INTD_ST_P(n, k) (0x0045c0 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_L(n, k) (0x004700 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_P(n, k) (0x0047c0 + (n) * 0x20 + (k) * 4)
#define INTD_VEC_L(n)   (0x004a80 + (n) * 4)
#define INTD_VEC_P(n)   (0x004a98 + (n) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define PIPE_DBG_CNTL   0x010048
#define DBG_CNTL        0x010050
#define EVENT_GEN(k)    (0x010054 + (k) * 4)
#define HWA0_SCH        0x010100
#define HWA2_SCH        0x0105c0
#define LDC_CTRL        0x020008

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, uint64_t b, uint32_t off)
{
    return qtest_readl(q, b + off);
}

static void wr(QTestState *q, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(q, b + off, v);
}

/* An LDC0 frame on pipeline @p (HWA2), as TI PDK's LDC driver sets it up */
static void ldc_pipeline(QTestState *q, int p)
{
    wr(q, VPAC0, ENABLE, BIT(2));                       /* LDC0 */
    wr(q, VPAC0, LDC_CTRL, 0x00022091);                 /* LDC_EN */
    wr(q, VPAC0, HWA2_SCH, 1 | (p << 1));               /* SCH_EN */
}

/* CTSET2: TI's block, its own state per VPAC, its CTM interrupt to INTD */
static void test_ctset2(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, VPAC0, CTSETID), ==, 0x62800200);
    g_assert_cmphex(rd(q, VPAC0, CTOWN0), ==, 0x20000000);  /* Available */
    wr(q, VPAC0, CTOWN0, 0x40000000);                   /* claim */
    g_assert_cmphex(rd(q, VPAC0, CTOWN0), ==, 0x70000000);  /* app owner */
    wr(q, VPAC0, CTOWN0, 0x80000000);                   /* enable */
    g_assert_cmphex(rd(q, VPAC0, CTOWN0), ==, 0xb0000000);
    g_assert_cmphex(rd(q, VPAC1, CTOWN0), ==, 0x20000000);  /* own state */
    wr(q, VPAC0, CTCR0, 0xc001);                        /* MODESEL: debug */
    g_assert_cmphex(rd(q, VPAC0, CTCR0), ==, 0x1);
    wr(q, VPAC0, CTGRST0, 0xff);                        /* self-clearing */
    g_assert_cmphex(rd(q, VPAC0, CTGRST0), ==, 0);

    /* CTM_PULSE_INTR: INTD group 7 bit 4, pulse set of line 0 */
    wr(q, VPAC0, INTD_EN_P(0, 7), BIT(4));
    wr(q, VPAC0, CTIRQEN_SET, 1);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, CTIRQSTAT_RAW, 1);
    g_assert_cmphex(rd(q, VPAC0, CTIRQSTAT), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_P(0, 7)), ==, BIT(4));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 7)), ==, 0);  /* not enabled */
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_CLR_P(0, 7), BIT(4));
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, CTIRQSTAT_RAW, 1);                     /* still high: */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_P(0, 7)), ==, 0);  /* no pulse */
    wr(q, VPAC0, CTIRQSTAT, 1);                         /* W1C */
    g_assert_cmphex(rd(q, VPAC0, CTIRQSTAT_RAW), ==, 0);
    wr(q, VPAC0, CTIRQSTAT_RAW, 1);                     /* a new edge */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_P(0, 7)), ==, BIT(4));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));

    qtest_system_reset(q);
    g_assert_cmphex(rd(q, VPAC0, CTOWN0), ==, 0x20000000);
    g_assert_cmphex(rd(q, VPAC0, CTIRQSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/*
 * Sheet 248 CTIRQENABLE_SET / CTIRQENABLE_CLR / CTIRQSTAT on VPAC1: one
 * enable state read through both, CTIRQSTAT = CTIRQSTAT_RAW masked by it;
 * clearing an enable drops the CTSET line (CTM_PULSE_INTR, INTD group 7
 * bit 4) without clearing the raw status, and setting it again raises a
 * new edge.  VPAC0's set keeps its own enables.
 */
static void test_ctset2_irq_enable(void)
{
    QTestState *q = start();

    wr(q, VPAC1, INTD_EN_P(0, 7), BIT(4));
    wr(q, VPAC1, CTIRQEN_SET, BIT(0) | BIT(1));
    g_assert_cmphex(rd(q, VPAC1, CTIRQEN_SET), ==, 3);
    g_assert_cmphex(rd(q, VPAC1, CTIRQEN_CLR), ==, 3);
    g_assert_cmphex(rd(q, VPAC0, CTIRQEN_SET), ==, 0);
    wr(q, VPAC1, CTIRQSTAT_RAW, BIT(0) | BIT(1));
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT), ==, 3);
    g_assert_cmphex(rd(q, VPAC1, INTD_ST_P(0, 7)), ==, BIT(4));
    g_assert_true(qtest_get_irq(q, SPI_VPAC1(0)));

    wr(q, VPAC1, CTIRQEN_CLR, BIT(0));
    g_assert_cmphex(rd(q, VPAC1, CTIRQEN_SET), ==, 2);
    g_assert_cmphex(rd(q, VPAC1, CTIRQEN_CLR), ==, 2);
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT), ==, 2);
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT_RAW), ==, 3);
    wr(q, VPAC1, INTD_CLR_P(0, 7), BIT(4));
    g_assert_false(qtest_get_irq(q, SPI_VPAC1(0)));

    wr(q, VPAC1, CTIRQEN_CLR, BIT(1));                  /* line drops */
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT), ==, 0);
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT_RAW), ==, 3);
    g_assert_cmphex(rd(q, VPAC1, INTD_ST_P(0, 7)), ==, 0);
    wr(q, VPAC1, CTIRQEN_SET, BIT(0));                  /* a new edge */
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT), ==, 1);
    g_assert_cmphex(rd(q, VPAC1, INTD_ST_P(0, 7)), ==, BIT(4));
    g_assert_true(qtest_get_irq(q, SPI_VPAC1(0)));
    g_assert_cmphex(rd(q, VPAC0, CTIRQSTAT_RAW), ==, 0);

    qtest_system_reset(q);
    g_assert_cmphex(rd(q, VPAC1, CTIRQEN_SET), ==, 0);
    g_assert_cmphex(rd(q, VPAC1, CTIRQSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/* INTR_VECTOR_REG_LEVEL/PULSE_VPAC_OUT_n: lowest enabled pending event */
static void test_intd_vector(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_L(0)), ==, 0);
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(9));
    wr(q, VPAC0, INTD_EN_L(0, 1), BIT(6));
    wr(q, VPAC0, INTD_ST_L(0, 3), BIT(9));
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_L(0)), ==, 3 * 32 + 9);
    wr(q, VPAC0, INTD_ST_L(0, 1), BIT(6));
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_L(0)), ==, 1 * 32 + 6);
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_P(0)), ==, 0);    /* other set */
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_L(1)), ==, 0);    /* other line */
    wr(q, VPAC0, INTD_CLR_L(0, 1), BIT(6));
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_L(0)), ==, 3 * 32 + 9);
    wr(q, VPAC0, INTD_EN_P(5, 2), BIT(8));
    wr(q, VPAC0, INTD_ST_P(5, 2), BIT(8));
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_P(5)), ==, 2 * 32 + 8);
    wr(q, VPAC0, INTD_VEC_P(5), 0);                     /* R */
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC_P(5)), ==, 2 * 32 + 8);
    qtest_quit(q);
}

/*
 * PIPELINE_CONTROL HW_EN: pipeline 1 on HTS_EVENT_GEN0 = pipeline_eop[0]
 * (bus index 24), pipeline 2 on HTS_EVENT_GEN3 = hwa_init[2] (index 2).
 */
static void test_hw_enable(void)
{
    QTestState *q = start();

    ldc_pipeline(q, 0);
    wr(q, VPAC0, EVENT_GEN(0), 24);
    wr(q, VPAC0, EVENT_GEN(3), 2);
    g_assert_cmphex(rd(q, VPAC0, EVENT_GEN(3)), ==, 2);
    wr(q, VPAC0, PIPE_CTL(1), BIT(1));                  /* HW_EN, gen 0 */
    wr(q, VPAC0, PIPE_CTL(2), BIT(1) | (3 << 2));       /* HW_EN, gen 3 */
    wr(q, VPAC0, PIPE_CTL(3), 3 << 2);                  /* no HW_EN */
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0) | BIT(1) | BIT(2));
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x2);
    wr(q, VPAC0, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0xf);   /* hwa_init[2] */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x2);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(3)), ==, 0xc);
    qtest_clock_step(q, 150000);                        /* frame 100 us */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0xe);   /* done */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x3);   /* eop[0] */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(0) | BIT(2));
    qtest_clock_step(q, 100000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x2);   /* HW_EN kept */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==,
                    BIT(0) | BIT(1) | BIT(2));
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(3)), ==, 0xc);
    qtest_quit(q);
}

/*
 * HTS_EVENT_GENk = hwa_eop[2] (bus index 11 + 2): the LDC scheduler's end
 * of pipe starts pipeline 1 when the LDC frame is done; hwa_eop[4] (MSC0,
 * index 15) never fires while only LDC runs, so pipeline 2 stays idle.
 */
static void test_hw_enable_hwa_eop(void)
{
    QTestState *q = start();

    ldc_pipeline(q, 0);
    wr(q, VPAC0, EVENT_GEN(0), 13);
    wr(q, VPAC0, EVENT_GEN(1), 15);
    wr(q, VPAC0, PIPE_CTL(1), BIT(1));                  /* HW_EN, gen 0 */
    wr(q, VPAC0, PIPE_CTL(2), BIT(1) | (1 << 2));       /* HW_EN, gen 1 */
    wr(q, VPAC0, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x2);   /* not yet */
    qtest_clock_step(q, 50000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);     /* mid-frame */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x2);
    qtest_clock_step(q, 100000);                        /* frame 100 us */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0x3);   /* hwa_eop[2] */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0x6);   /* no MSC eop */
    qtest_quit(q);
}

/* Every HTS_EVENT_GENk, every pipeline 1-6: hwa_init[2] starts it */
static void test_hw_enable_all(void)
{
    QTestState *q = start();

    ldc_pipeline(q, 0);
    for (int k = 0; k < 8; k++) {
        int p = 1 + k % 6;
        uint32_t ctl = BIT(1) | (k << 2);

        wr(q, VPAC0, EVENT_GEN(k), 2);
        wr(q, VPAC0, PIPE_CTL(p), ctl);
        wr(q, VPAC0, LDC_CTRL, 0x00022091);             /* one-shot: again */
        wr(q, VPAC0, PIPE_CTL(0), 1);
        g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(p)), ==, ctl | 1);
        qtest_clock_step(q, 150000);
        g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
        g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(p)), ==, ctl);
        wr(q, VPAC0, PIPE_CTL(p), 0);                   /* disarm */
    }
    qtest_quit(q);
}

/* DBG_CNTL.DBG_HALT holds the pipelines, PIPE_DBG_DIS_p exempts one */
static void test_dbg_halt(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, VPAC0, 0x01004c), ==, 0x00d00020);   /* DBG_CAP */
    wr(q, VPAC0, DBG_CNTL, BIT(1));                     /* never sets */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0);
    wr(q, VPAC0, DBG_CNTL, 1);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x881);   /* USER, EXE */
    ldc_pipeline(q, 0);
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0) | BIT(1));
    wr(q, VPAC0, PIPE_CTL(0), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);    /* halted */
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, DBG_CNTL, 0);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x2);     /* RESTART */
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(0));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, DBG_CNTL, BIT(1));                     /* W1C */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0);

    /* pipeline 1 has PIPE_DBG_DIS_1: it runs through a halt */
    wr(q, VPAC0, PIPE_DBG_CNTL, BIT(1));
    g_assert_cmphex(rd(q, VPAC0, PIPE_DBG_CNTL), ==, BIT(1));
    wr(q, VPAC0, DBG_CNTL, 1);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(0) | BIT(1));
    qtest_quit(q);
}

/*
 * TRM 6.7.2.10: VISS in memory-to-memory mode can be halted.  A VISS0
 * pipeline (HWA0 on pipeline 3) holds under DBG_HALT: no LSE frame done
 * (INTD 0.20), no PIPE_DONE_3; released, it finishes with both.
 */
static void test_dbg_halt_viss(void)
{
    QTestState *q = start();

    wr(q, VPAC0, ENABLE, BIT(0));                       /* VISS0 */
    wr(q, VPAC0, HWA0_SCH, 1 | (3 << 1));               /* SCH_EN, pipe 3 */
    wr(q, VPAC0, INTD_EN_L(0, 0), BIT(20));             /* LSE FR_DONE */
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(3));              /* PIPE_DONE_3 */
    wr(q, VPAC0, DBG_CNTL, 1);
    wr(q, VPAC0, PIPE_CTL(3), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(3)), ==, 1);    /* halted */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 0)) & BIT(20), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, DBG_CNTL, 0);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(3)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 0)) & BIT(20), ==, BIT(20));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(3));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-top/ctset2", test_ctset2);
    qtest_add_func("/j784s4-vpac-top/ctset2-irq-enable",
                   test_ctset2_irq_enable);
    qtest_add_func("/j784s4-vpac-top/intd-vector", test_intd_vector);
    qtest_add_func("/j784s4-vpac-top/hw-enable", test_hw_enable);
    qtest_add_func("/j784s4-vpac-top/hw-enable-all", test_hw_enable_all);
    qtest_add_func("/j784s4-vpac-top/hw-enable-hwa-eop",
                   test_hw_enable_hwa_eop);
    qtest_add_func("/j784s4-vpac-top/dbg-halt", test_dbg_halt);
    qtest_add_func("/j784s4-vpac-top/dbg-halt-viss", test_dbg_halt_viss);
    return g_test_run();
}
