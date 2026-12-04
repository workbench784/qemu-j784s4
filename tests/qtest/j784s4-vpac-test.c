/*
 * qtest for the J784S4 VPAC configuration space model
 * (hw/misc/ti-j784s4-vpac.c). Values: TI's register workbook
 * J784S4_Registers_Public_20250808 sheet 248_VPAC0 (the records named in
 * hw/misc/ti-j784s4-vpac-regs.c.inc); interrupt lines: TI appendix
 * 002-interrupts-outputs.csv (VPAC0_VPAC_LEVEL_OUT_0 GIC SPI_IN 200,
 * VPAC1 654).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"

#define GIC_PATH        "/machine/soc/gic"
#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define SPI_VPAC0(k)    (168 + (k))     /* SPI_IN 200 + k */
#define SPI_VPAC1(k)    (622 + (k))     /* SPI_IN 654 + k */

#define ENABLE          0x000004
#define INTD_EN_L(n, k) (0x004100 + (n) * 0x20 + (k) * 4)
#define INTD_EN_P(n, k) (0x0041c0 + (n) * 0x20 + (k) * 4)
#define INTD_ENCLR_L(n, k) (0x004300 + (n) * 0x20 + (k) * 4)
#define INTD_ST_L(n, k) (0x004500 + (n) * 0x20 + (k) * 4)
#define INTD_ST_P(n, k) (0x0045c0 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_L(n, k) (0x004700 + (n) * 0x20 + (k) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA2_SCH        0x0105c0
#define HWA2_WDT        0x0105c8
#define HWA6_SCH        0x010f40
#define HWA6_HOP        0x010f44
#define DMA48_SCH       0x016340
#define DMA48_HOP       0x016344
#define DMA48_PROD0_CTL 0x016360
#define DMA48_PROD0_CNT 0x016368
#define LDC_CTRL        0x020008
#define LDC_CFG         0x02000c
#define LDC_ERR_STATUS  0x020200
#define LDC_LSE_STATUS_ERROR 0x020404
#define LDC_LSE_IDLE    0x020408
#define NF_CONTROL      0x0c2004
#define NF_CENTER_WEIGHT 0x0c2008
#define NF_WEIGHT_LUT(j) (0x0c2100 + (j) * 4)
#define NF_LSE_STATUS_ERROR 0x0c3004
#define NF_LSE_IDLE     0x0c3008
#define VISS_CNTL       0x100010
#define VISS_FREEPCLK   0x100014
#define VISS_GLBCECONFIG 0x100100
#define VISS_GLBCE_INT  0x100108
#define CTCR0           0x002a00
#define CTOWN0          0x002a80
#define PIPE_DBG_CNTL   0x010048
#define DBG_CNTL        0x010050
#define MSC_CONTROL     0x0c0004
#define CTINTVLR(n)     (0x002840 + (n) * 4)
#define CTGNBL0         0x0029f0
#define CTGRST0         0x0029f8
#define CTCR(n)         (0x002a00 + (n) * 4)
#define CTCNTR(n)       (0x002b80 + (n) * 4)
#define CTIRQSTAT_RAW   0x002c04
#define CTIRQEN_SET     0x002c0c
/* CTCRn: INPSEL k counts TRM Table 6-129 index k - 1 */
#define CT_EV(idx)      ((uint32_t)((idx) + 1) << 16)
#define CT_ENBL         BIT(0)
#define CT_RESET        BIT(1)
#define CT_INT          BIT(8)
#define VPAC0_SL2       0x4f00000000ULL
#define VPAC1_SL2       0x4f00400000ULL

/* MAIN PSC0: VPAC0 PD 29 LPSC 106, VPAC1 PD 34 LPSC 112 (TISCI 399 / 400) */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124
#define PSC_PDCTL(d)    (0x300 + (d) * 4)
#define PSC_MDSTAT(m)   (0x800 + (m) * 4)
#define PSC_MDCTL(m)    (0xa00 + (m) * 4)
#define VPAC_DBG_PATH   "/machine/soc/vpac0"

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

/* The sheet's reset values, both instances: PIDs, REVISIONs, LSE params */
static void test_reset(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? VPAC1 : VPAC0;

        g_assert_cmphex(rd(q, b, 0x000000), ==, 0x64c00300);  /* VPAC PID */
        g_assert_cmphex(rd(q, b, 0x002000), ==, 0x62800200);  /* CTSETID */
        g_assert_cmphex(rd(q, b, 0x004000), ==, 0x6690a200);  /* INTD */
        g_assert_cmphex(rd(q, b, 0x010040), ==, 0x64ca0200);  /* HTS PID */
        g_assert_cmphex(rd(q, b, 0x020000), ==, 0x64c60001);  /* LDC */
        g_assert_cmphex(rd(q, b, LDC_CTRL), ==, 0x00022090);
        g_assert_cmphex(rd(q, b, 0x020400), ==, 0x1602c101);  /* LDC LSE */
        g_assert_cmphex(rd(q, b, 0x0c0000), ==, 0x64c20100);  /* MSC */
        g_assert_cmphex(rd(q, b, 0x0c0800), ==, 0x466ac292);  /* MSC LSE */
        g_assert_cmphex(rd(q, b, 0x0c2000), ==, 0x64c81900);  /* NF */
        g_assert_cmphex(rd(q, b, NF_CENTER_WEIGHT), ==, 0xff);
        g_assert_cmphex(rd(q, b, 0x0c3000), ==, 0x466ac049);  /* NF LSE */
        g_assert_cmphex(rd(q, b, 0x100000), ==, 0x64c40100);  /* VISS */
        g_assert_cmphex(rd(q, b, 0x100400), ==, 0xe613055d);  /* VISS LSE */
        g_assert_cmphex(rd(q, b, 0x120400), ==, 0x4d010000);  /* H3A PID */
        g_assert_cmphex(rd(q, b, HWA6_SCH), ==, 0x1000);
        g_assert_cmphex(rd(q, b, 0x016364), ==, 0x00802000);  /* BUF_CTL */
        g_assert_cmphex(rd(q, b, LDC_LSE_STATUS_ERROR), ==, 0);
        g_assert_cmphex(rd(q, b, NF_LSE_STATUS_ERROR), ==, 0);
    }
    qtest_quit(q);
}

/* R/W bits stored, R and reserved bits kept, a gap reads 0 */
static void test_access(void)
{
    QTestState *q = start();

    wr(q, VPAC0, 0x000000, 0);                          /* PID: R */
    g_assert_cmphex(rd(q, VPAC0, 0x000000), ==, 0x64c00300);
    wr(q, VPAC0, ENABLE, 0xffffffff);                   /* R/W 0x35 */
    g_assert_cmphex(rd(q, VPAC0, ENABLE), ==, 0x35);
    wr(q, VPAC0, NF_CONTROL, 0xffffffff);               /* R/W 0xfffff83f */
    g_assert_cmphex(rd(q, VPAC0, NF_CONTROL), ==, 0xfffff83f);
    wr(q, VPAC0, NF_CENTER_WEIGHT, 0x1234);             /* 8:0 */
    g_assert_cmphex(rd(q, VPAC0, NF_CENTER_WEIGHT), ==, 0x34);
    for (int j = 0; j < 320; j += 319) {
        wr(q, VPAC0, NF_WEIGHT_LUT(j), 0xa5a50000 + j);
        g_assert_cmphex(rd(q, VPAC0, NF_WEIGHT_LUT(j)), ==, 0xa5a50000 + j);
    }
    /* LDC CTRL: BUSY (bit 2) is R, the rest of 0x01077ffb R/W */
    wr(q, VPAC0, LDC_CTRL, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, LDC_CTRL), ==, 0x01077ffb);
    /* VPAC1 is its own register file */
    g_assert_cmphex(rd(q, VPAC1, ENABLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, 0x000100), ==, 0);    /* not a register */
    wr(q, VPAC0, 0x000400, 0xffffffff);                 /* between regions */
    g_assert_cmphex(rd(q, VPAC0, 0x000400), ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, VPAC0, ENABLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_CENTER_WEIGHT), ==, 0xff);
    qtest_quit(q);
}

/* INTD: ENABLE / ENABLE_CLR views, STATUS set by software, the GIC line */
static void test_intd(void)
{
    QTestState *q = start();

    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0));
    g_assert_cmphex(rd(q, VPAC0, INTD_EN_L(0, 3)), ==, BIT(0));
    g_assert_cmphex(rd(q, VPAC0, INTD_ENCLR_L(0, 3)), ==, BIT(0));
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_ST_L(0, 3), BIT(0));             /* R/W1TS */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(0));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_ENCLR_L(0, 3), BIT(0));          /* masked */
    g_assert_cmphex(rd(q, VPAC0, INTD_EN_L(0, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_CLR_L(0, 3), BIT(0));            /* R/W1TC */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    /* pulse set of line 5 of VPAC1 */
    wr(q, VPAC1, INTD_EN_P(5, 1), BIT(6));
    wr(q, VPAC1, INTD_ST_P(5, 1), BIT(6));
    g_assert_true(qtest_get_irq(q, SPI_VPAC1(5)));
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(5)));
    qtest_quit(q);
}

/* An LDC frame on pipeline 0: BUSY while it runs, PIPE_DONE, LDC FR_DONE */
static void test_ldc_frame(void)
{
    QTestState *q = start();

    wr(q, VPAC0, ENABLE, BIT(2));                       /* LDC0 */
    wr(q, VPAC0, LDC_CTRL, 0x00022091);                 /* LDC_EN */
    wr(q, VPAC0, HWA2_SCH, 1);                          /* SCH_EN, pipe 0 */
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0) | BIT(9));     /* PIPE_DONE_0 */
    wr(q, VPAC0, INTD_EN_L(0, 1), BIT(6));              /* LDC FR_DONE */
    wr(q, VPAC0, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, LDC_CTRL), ==, 0x00022095);    /* BUSY */
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA2_SCH), 7, 4), ==, 1);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, LDC_CTRL), ==, 0x00022090);    /* one-shot */
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA2_SCH), 7, 4), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(0));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 1)), ==, BIT(6));
    g_assert_cmphex(rd(q, VPAC0, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, LDC_LSE_STATUS_ERROR), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, LDC_LSE_IDLE), ==, 0);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_CLR_L(0, 3), BIT(0));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));     /* FR_DONE left */
    wr(q, VPAC0, INTD_CLR_L(0, 1), BIT(6));
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_quit(q);
}

/* An NF frame on pipeline 1 fed by DMA48: TDONE and producer counts */
static void test_nf_frame(void)
{
    QTestState *q = start();

    wr(q, VPAC0, ENABLE, BIT(5));                       /* NF */
    wr(q, VPAC0, NF_CONTROL, 0);                        /* bypass off */
    wr(q, VPAC0, DMA48_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, VPAC0, DMA48_HOP, BIT(16) | (480 << 1) | 1);  /* head, 480 */
    wr(q, VPAC0, DMA48_PROD0_CTL, 1);
    wr(q, VPAC0, DMA48_PROD0_CNT, (7 << 10) | 5);       /* post 7, pre 5 */
    wr(q, VPAC0, HWA6_SCH, 0x1000 | 1 | (1 << 1));
    /* tdone_intr fires when tdone_count == hop_thread_count (sheet 248 HOP) */
    wr(q, VPAC0, HWA6_HOP, BIT(16) | (480 << 1));       /* not head */
    wr(q, VPAC0, INTD_EN_L(2, 2), BIT(8));              /* NF FRAME_DONE */
    wr(q, VPAC0, INTD_EN_L(2, 3), BIT(1) | BIT(13));    /* PIPE 1, TDONE6 */
    wr(q, VPAC0, PIPE_CTL(1), 1);
    g_assert_cmphex(extract32(rd(q, VPAC0, DMA48_PROD0_CNT), 19, 13), ==, 5);
    g_assert_cmphex(extract32(rd(q, VPAC0, DMA48_SCH), 7, 4), ==, 1);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_SCH), 7, 4), ==, 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, DMA48_SCH), 7, 4), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, DMA48_PROD0_CNT), 19, 13), ==, 7);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 480);
    g_assert_cmphex(extract32(rd(q, VPAC0, DMA48_HOP), 17, 13), ==, 480);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_SCH), 7, 4), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, BIT(8));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 3)), ==, BIT(1) | BIT(13));
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(2)));
    qtest_quit(q);
}

/* A gated LDC holds its pipeline; the HTS watchdog fires; enabling frees */
static void test_hold_wdt(void)
{
    QTestState *q = start();

    wr(q, VPAC0, LDC_CTRL, 0x00022091);                 /* LDC_EN, gated */
    wr(q, VPAC0, HWA2_SCH, 1 | (2 << 1));               /* pipe 2 */
    wr(q, VPAC0, HWA2_WDT, 1);                          /* 64K cycles */
    wr(q, VPAC0, INTD_EN_L(1, 3), BIT(22) | BIT(2));
    wr(q, VPAC0, PIPE_CTL(2), 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 1);  /* held */
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(1)));
    qtest_clock_step(q, 100000);                        /* +91 us */
    g_assert_cmphex(rd(q, VPAC0, HWA2_WDT), ==, 3);     /* STATUS */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, BIT(22));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(1)));
    wr(q, VPAC0, ENABLE, BIT(2));                       /* ungate LDC0 */
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, BIT(22) | BIT(2));
    qtest_quit(q);
}

/*
 * A released pipeline finishes frame-ns (100 us) after its release: the
 * writes software makes meanwhile, to any register, do not delay it.
 */
static void test_release_writes(void)
{
    QTestState *q = start();

    wr(q, VPAC0, LDC_CTRL, 0x00022091);                 /* LDC_EN, gated */
    wr(q, VPAC0, HWA2_SCH, 1 | (2 << 1));               /* pipe 2 */
    wr(q, VPAC0, INTD_EN_L(1, 3), BIT(2));              /* PIPE_DONE_2 */
    wr(q, VPAC0, PIPE_CTL(2), 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 1);  /* held */
    wr(q, VPAC0, ENABLE, BIT(2));                       /* released: t0 */
    for (int i = 0; i < 3; i++) {
        qtest_clock_step(q, 50000);
        wr(q, VPAC0, NF_CENTER_WEIGHT, 0x10 + i);
    }
    /* t0 + 150 us */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, BIT(2));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(1)));
    qtest_quit(q);
}

/*
 * PAUSE (SCHEDULER_CONTROL bit 6) of a scheduler of the pipeline holds
 * it, with every accelerator enabled; clearing PAUSE lets it finish.
 * Pipeline 1: DMA48 feeds HWA6 (NF); pipeline 0: HWA2 (LDC0).
 */
static void pause_case(QTestState *q, uint32_t paused, int p)
{
    uint32_t sch = rd(q, VPAC0, paused);

    wr(q, VPAC0, paused, sch | BIT(6));
    wr(q, VPAC0, PIPE_CTL(p), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(p)), ==, 1);  /* held */
    g_assert_cmphex(extract32(rd(q, VPAC0, paused), 7, 4), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)) & BIT(p), ==, 0);
    wr(q, VPAC0, paused, sch);                          /* PAUSE 0 */
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(p)), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, paused), 7, 4), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)) & BIT(p), ==, BIT(p));
    wr(q, VPAC0, INTD_CLR_L(0, 3), BIT(p));
}

static void test_pause(void)
{
    QTestState *q = start();

    wr(q, VPAC0, ENABLE, BIT(2) | BIT(5));              /* LDC0, NF */
    wr(q, VPAC0, LDC_CFG, 0x4);                         /* CNTU_MODE */
    wr(q, VPAC0, LDC_CTRL, 0x00022091);                 /* LDC_EN */
    wr(q, VPAC0, HWA2_SCH, 1);                          /* pipe 0 */
    wr(q, VPAC0, DMA48_SCH, 0x1000 | 1 | (1 << 1));     /* pipe 1 */
    wr(q, VPAC0, HWA6_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0) | BIT(1));     /* PIPE_DONE_0/1 */
    pause_case(q, DMA48_SCH, 1);
    pause_case(q, HWA6_SCH, 1);
    pause_case(q, HWA2_SCH, 0);
    qtest_quit(q);
}

/* VISS GLBCE warm-up on the free clock; FREEPCLK state; W1TC */
static void test_glbce(void)
{
    QTestState *q = start();

    wr(q, VPAC0, VISS_FREEPCLK, 0x00100001);
    g_assert_cmphex(rd(q, VPAC0, VISS_FREEPCLK), ==, 0x00100003);
    wr(q, VPAC0, VISS_FREEPCLK, 0);
    g_assert_cmphex(rd(q, VPAC0, VISS_FREEPCLK), ==, 0);
    wr(q, VPAC0, VISS_GLBCECONFIG, 1);                  /* GLBCE_EN off */
    g_assert_cmphex(rd(q, VPAC0, VISS_GLBCE_INT), ==, 0);
    wr(q, VPAC0, VISS_GLBCECONFIG, 0);
    wr(q, VPAC0, INTD_EN_L(3, 0), BIT(10));
    wr(q, VPAC0, VISS_CNTL, 1);
    wr(q, VPAC0, VISS_GLBCECONFIG, 1);
    g_assert_cmphex(rd(q, VPAC0, VISS_GLBCE_INT), ==, 0xc);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(3)));
    wr(q, VPAC0, VISS_GLBCE_INT, 0x8);                  /* R/W1TC */
    g_assert_cmphex(rd(q, VPAC0, VISS_GLBCE_INT), ==, 0x4);
    qtest_quit(q);
}

/* TISCI_MSG_CONFIGURE_ISC_IDS (0x9019): VPAC0, VPAC1, DMPAC; else NAK */
#define SP_TARGET(t)    (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)        (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX        11
#define TISCI_TX        13
#define MSG_BYTES       60

static bool isc_ids(QTestState *q, uint32_t subsys)
{
    static uint8_t seq;
    uint8_t m[MSG_BYTES] = { 0 };
    uint32_t flags;

    stw_le_p(&m[0], 0x9019);
    m[2] = 12;                      /* A72_2, Linux's host */
    m[3] = ++seq;
    stl_le_p(&m[4], 1U << 1);       /* ACK requested */
    stl_le_p(&m[8], subsys);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(q, SP_TARGET(TISCI_TX) + 4 + 4 * i, ldl_le_p(&m[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(q, SP_RT(TISCI_RX)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(q, SP_TARGET(TISCI_RX) + 4) & 0xffff, ==,
                    0x9019);
    flags = qtest_readl(q, SP_TARGET(TISCI_RX) + 8);
    for (int i = 2; i < MSG_BYTES / 4; i++) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 4 + 4 * i);    /* drain */
    }
    return flags & (1U << 1);
}

static void test_isc_ids(void)
{
    QTestState *q = start();

    g_assert_true(isc_ids(q, 0));
    g_assert_true(isc_ids(q, 1));
    g_assert_true(isc_ids(q, 2));
    g_assert_false(isc_ids(q, 3));
    qtest_quit(q);
}

/* PD @pd on, LPSC @lpsc to @next (0 SwRstDisable, 2 Disable, 3 Enable) */
static void psc_set(QTestState *q, int pd, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(q, PSC0 + PSC_MDCTL(lpsc));

    qtest_writel(q, PSC0 + PSC_PDCTL(pd), 1);
    qtest_writel(q, PSC0 + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(q, PSC0 + (pd < 32 ? PSC_PTCMD : PSC_PTCMD_H),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

/* Software state in every block of VPAC @b, a pipeline (2) held on LDC0 */
static void dirty(QTestState *q, uint64_t b)
{
    wr(q, b, LDC_CTRL, 0x00022091);                     /* LDC_EN, gated */
    wr(q, b, HWA2_SCH, 1 | (2 << 1));
    wr(q, b, INTD_EN_L(1, 3), BIT(2));                  /* PIPE_DONE_2 */
    wr(q, b, PIPE_CTL(2), 1);
    wr(q, b, NF_CENTER_WEIGHT, 0x12);
    wr(q, b, CTOWN0, 0x40000000);                       /* CTSET2 claim */
    wr(q, b, DBG_CNTL, 0x20);                           /* EMU0_EN */
    wr(q, b, INTD_EN_L(0, 0), BIT(3));
    wr(q, b, INTD_ST_L(0, 0), BIT(3));                  /* line 0 high */
}

static void check_dirty(QTestState *q, uint64_t b, int spi0)
{
    g_assert_cmphex(rd(q, b, PIPE_CTL(2)), ==, 1);
    g_assert_cmphex(rd(q, b, NF_CENTER_WEIGHT), ==, 0x12);
    g_assert_cmphex(rd(q, b, CTOWN0), ==, 0x70000000);
    g_assert_cmphex(rd(q, b, DBG_CNTL), ==, 0x20);
    g_assert_true(qtest_get_irq(q, spi0));
}

static void check_clean(QTestState *q, uint64_t b, int spi0, int spi1)
{
    g_assert_cmphex(rd(q, b, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(rd(q, b, HWA2_SCH), ==, 0);
    g_assert_cmphex(rd(q, b, LDC_CTRL), ==, 0x00022090);
    g_assert_cmphex(rd(q, b, NF_CENTER_WEIGHT), ==, 0xff);
    g_assert_cmphex(rd(q, b, CTOWN0), ==, 0x20000000);
    g_assert_cmphex(rd(q, b, DBG_CNTL), ==, 0);
    g_assert_cmphex(rd(q, b, INTD_EN_L(0, 0)), ==, 0);
    g_assert_cmphex(rd(q, b, INTD_ST_L(0, 0)), ==, 0);
    g_assert_false(qtest_get_irq(q, spi0));
    /* the held pipeline is gone: no PIPE_DONE_2 once LDC0 is ungated */
    wr(q, b, INTD_EN_L(1, 3), BIT(2));
    wr(q, b, ENABLE, BIT(2));
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, b, INTD_ST_L(1, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, spi1));
}

/*
 * TRM 6.7.2.3: MAIN_RST (HTS, INTD, ...), VISS0_RST, LDC0_RST, MSC_RST and
 * NF_RST; TRM 5.3.2 Table 5-28 drives all five of MAIN_VPAC_0 from the one
 * PSC module reset psc_mod_mnlp_vpac_rst (LPSC 106; VPAC1 LPSC 112). The
 * module reset (Disable or Enable -> SwRstDisable) brings the whole VPAC,
 * CTSET2 included, back to TI's resets and drops its running pipelines;
 * Disable keeps it; the other VPAC is not touched.
 */
static void test_lpsc_reset(void)
{
    QTestState *q = start();

    psc_set(q, 29, 106, 3);
    psc_set(q, 34, 112, 3);
    dirty(q, VPAC0);
    dirty(q, VPAC1);
    qtest_clock_step(q, 150000);
    check_dirty(q, VPAC0, SPI_VPAC0(0));
    psc_set(q, 29, 106, 2);                             /* Disable: kept */
    check_dirty(q, VPAC0, SPI_VPAC0(0));
    psc_set(q, 29, 106, 0);                             /* module reset */
    check_dirty(q, VPAC1, SPI_VPAC1(0));
    psc_set(q, 29, 106, 3);
    check_clean(q, VPAC0, SPI_VPAC0(0), SPI_VPAC0(1));
    check_dirty(q, VPAC1, SPI_VPAC1(0));
    psc_set(q, 34, 112, 0);
    psc_set(q, 34, 112, 3);
    check_clean(q, VPAC1, SPI_VPAC1(0), SPI_VPAC1(1));
    qtest_quit(q);
}

/*
 * TRM 6.7.2.11 item 7: while the VPAC is suspended on an error (pipeline 2
 * hung on a gated LDC0, its HTS watchdog fired) the host still reaches the
 * MMRs of every block and the LUT memories; the accesses neither end nor
 * disturb the suspension, and releasing the cause lets the frame finish.
 */
static void test_error_suspend_access(void)
{
    QTestState *q = start();

    wr(q, VPAC0, LDC_CTRL, 0x00022091);                 /* LDC_EN, gated */
    wr(q, VPAC0, HWA2_SCH, 1 | (2 << 1));
    wr(q, VPAC0, HWA2_WDT, 1);
    wr(q, VPAC0, INTD_EN_L(1, 3), BIT(22) | BIT(2));
    wr(q, VPAC0, PIPE_CTL(2), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, HWA2_WDT), ==, 3);     /* error */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, BIT(22));

    g_assert_cmphex(rd(q, VPAC0, 0x000000), ==, 0x64c00300);  /* VPAC */
    g_assert_cmphex(rd(q, VPAC0, 0x002000), ==, 0x62800200);  /* CTSET2 */
    wr(q, VPAC0, CTCR0, 0x1);
    g_assert_cmphex(rd(q, VPAC0, CTCR0), ==, 0x1);
    g_assert_cmphex(rd(q, VPAC0, 0x004000), ==, 0x6690a200);  /* INTD */
    g_assert_cmphex(rd(q, VPAC0, 0x010040), ==, 0x64ca0200);  /* HTS */
    wr(q, VPAC0, HWA6_HOP, 0x21);
    g_assert_cmphex(rd(q, VPAC0, HWA6_HOP), ==, 0x21);
    g_assert_cmphex(rd(q, VPAC0, 0x020000), ==, 0x64c60001);  /* LDC */
    g_assert_cmphex(rd(q, VPAC0, LDC_CTRL), ==, 0x00022095);  /* BUSY */
    g_assert_cmphex(rd(q, VPAC0, 0x0c0000), ==, 0x64c20100);  /* MSC */
    wr(q, VPAC0, MSC_CONTROL, 0);
    g_assert_cmphex(rd(q, VPAC0, MSC_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, 0x0c2000), ==, 0x64c81900);  /* NF */
    wr(q, VPAC0, NF_WEIGHT_LUT(7), 0x5a5a);                   /* LUT */
    g_assert_cmphex(rd(q, VPAC0, NF_WEIGHT_LUT(7)), ==, 0x5a5a);
    g_assert_cmphex(rd(q, VPAC0, 0x100000), ==, 0x64c40100);  /* VISS */
    g_assert_cmphex(rd(q, VPAC0, 0x120400), ==, 0x4d010000);  /* H3A */

    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 1);  /* still held */
    wr(q, VPAC0, ENABLE, BIT(2));
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, BIT(22) | BIT(2));
    qtest_quit(q);
}

static void dbg_in(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, VPAC_DBG_PATH, "hts-dbg-in", n, level);
}

/*
 * TRM 6.7.2.10, sheet 248 DBG_CNTL: an external halt (EMU0 falling edge
 * with DBG_EMU0_EN) halts like DBG_HALT, with DBG_HALT_EMU0; dbg_attn
 * (out 0) and the CTI halted trigger (out 1) go high; an external sync
 * (in 1, rising) resumes as a DBG_HALT 0 write does (DBG_RESTART); a
 * single step halts again with DBG_HALT_STEP; EMU0 out (out 2) follows
 * DBG_EMU0_CNTL 4 / 5. Pipelines held by the halt finish after the resume.
 */
static void test_dbg_triggers(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, VPAC_DBG_PATH, "hts-dbg-out");
    dbg_in(q, 0, 0);                                    /* EMU0_EN 0 */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0);
    dbg_in(q, 0, 1);
    wr(q, VPAC0, DBG_CNTL, 0x20);                       /* EMU0_EN */
    wr(q, VPAC0, ENABLE, BIT(2));                       /* LDC0 */
    wr(q, VPAC0, LDC_CTRL, 0x00022091);
    wr(q, VPAC0, HWA2_SCH, 1);                          /* pipe 0 */
    wr(q, VPAC0, PIPE_CTL(0), 1);
    dbg_in(q, 0, 0);                                    /* ext halt */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x10a1);  /* EMU0, EXE */
    g_assert_true(qtest_get_irq(q, 0));                 /* dbg_attn */
    g_assert_true(qtest_get_irq(q, 1));                 /* halted */
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);  /* halted */
    dbg_in(q, 0, 1);
    dbg_in(q, 0, 0);                                    /* halted: no-op */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x10a1);
    dbg_in(q, 1, 1);                                    /* ext sync */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x22);    /* RESTART */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);  /* finished */
    dbg_in(q, 1, 0);
    dbg_in(q, 1, 1);                                    /* not halted */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x22);

    /* user halt: DBG_HALT_USER; the CTI halted trigger stays low */
    wr(q, VPAC0, DBG_CNTL, 0x23);                       /* + RESTART W1C */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x8a1);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    /* single step: the resume halts again at once */
    wr(q, VPAC0, DBG_CNTL, 0x25);
    wr(q, VPAC0, DBG_CNTL, 0x24);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x4a7);   /* STEP, RESTART */
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, VPAC0, DBG_CNTL, 0x2);                        /* go, RESTART W1C */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x2);
    g_assert_false(qtest_get_irq(q, 0));

    /* EMU0 out 1 (Stopping): a pulse on each halt */
    wr(q, VPAC0, DBG_CNTL, 1 << 16);
    wr(q, VPAC0, DBG_CNTL, (1 << 16) | 1);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x10883);
    g_assert_cmpuint(qtest_get_irq_raises(q, 2), ==, 1);
    g_assert_false(qtest_get_irq(q, 2));
    wr(q, VPAC0, DBG_CNTL, 1 << 16);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x10002);
    g_assert_cmpuint(qtest_get_irq_raises(q, 2), ==, 1);
    /* EMU0 out: 4 drives high, 5 low */
    wr(q, VPAC0, DBG_CNTL, 4 << 16);
    g_assert_true(qtest_get_irq(q, 2));
    wr(q, VPAC0, DBG_CNTL, 5 << 16);
    g_assert_false(qtest_get_irq(q, 2));
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.2.4, Table 6-124: SPARE_DEC_0/1 (group 3 bits 14/15) are set
 * by software (R/W1TS); the external host's SPARE_PEND_n input of spare
 * scheduler n (6.7.2.8.5) drives the level event SPARE_PEND_n_LEVEL
 * (17 + 2n), whose STATUS follows the input: STATUS_CLR leaves it while
 * high. Sheet 248 makes bits 16-19 R in STATUS and RESERVED in
 * STATUS_CLR, so the INTD takes SPARE_PEND_n_PULSE (16 + 2n) as a level
 * input too: the HTS's one-cycle pulse is never latched (HW-VERIFY in
 * the model).
 */
static void spare_pend(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, VPAC_DBG_PATH, "hts-spare-pend", n, level);
}

static void test_spare_events(void)
{
    QTestState *q = start();

    wr(q, VPAC0, INTD_EN_L(0, 3), 0x3f << 14);         /* bits 14-19 */
    wr(q, VPAC0, INTD_ST_L(0, 3), BIT(15));             /* SPARE_DEC_1 */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(15));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_CLR_L(0, 3), BIT(15));
    wr(q, VPAC0, INTD_ST_L(0, 3), BIT(16) | BIT(17));   /* R: no effect */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));

    wr(q, VPAC0, INTD_EN_L(2, 3), BIT(16));             /* PULSE only */
    spare_pend(q, 0, 1);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(17));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(2)));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, 0);  /* not enabled */
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, INTD_CLR_L(0, 3), BIT(16) | BIT(17));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(17));  /* level */
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    spare_pend(q, 0, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));

    /* a level enabled while its input is high shows it at once */
    spare_pend(q, 1, 1);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(19));
    wr(q, VPAC0, INTD_EN_L(1, 3), BIT(19));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, BIT(19));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(1)));
    wr(q, VPAC0, INTD_ENCLR_L(1, 3), BIT(19));
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(1, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(1)));
    g_assert_cmphex(rd(q, VPAC1, INTD_ST_L(0, 3)), ==, 0);  /* VPAC0 only */
    qtest_quit(q);
}

/* NF pipeline 1: DMA48 feeds HWA6 (NF) */
static void nf_pipe1(QTestState *q)
{
    wr(q, VPAC0, ENABLE, BIT(5));                       /* NF */
    wr(q, VPAC0, DMA48_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, VPAC0, HWA6_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(1));              /* PIPE_DONE_1 */
}

/*
 * TRM 6.7.1.1 / 6.7.2.1: software suspends a pipeline (PAUSE) and then
 * aborts it (PIPE_EN 0): it stops without PIPE_DONE, its schedulers go
 * idle, and the next start runs a whole frame to PIPE_DONE.
 */
static void test_abort(void)
{
    QTestState *q = start();

    nf_pipe1(q);
    wr(q, VPAC0, HWA6_SCH, 0x1000 | BIT(6) | 1 | (1 << 1));  /* PAUSE */
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 1);  /* suspended */
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_SCH), 7, 4), ==, 1);
    wr(q, VPAC0, PIPE_CTL(1), 0);                       /* abort */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_SCH), 7, 4), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, DMA48_SCH), 7, 4), ==, 0);
    wr(q, VPAC0, HWA6_SCH, 0x1000 | 1 | (1 << 1));      /* PAUSE 0 */
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, 0);  /* no done */
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, VPAC0, PIPE_CTL(1), 1);                       /* next frame */
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_SCH), 7, 4), ==, 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(1));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_quit(q);
}

/* An NF frame on pipeline 1, DMA48 head of pipe with 480 tasks */
static void nf_frame_setup(QTestState *q)
{
    wr(q, VPAC0, ENABLE, BIT(5));                       /* NF */
    wr(q, VPAC0, NF_CONTROL, 0);
    wr(q, VPAC0, DMA48_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, VPAC0, DMA48_HOP, BIT(16) | (480 << 1) | 1);  /* head, 480 */
    wr(q, VPAC0, HWA6_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, VPAC0, HWA6_HOP, BIT(16) | (480 << 1));
}

/*
 * TRM 6.7.2.10 (CTSET: 8 counters, 4 timers, Table 6-129 events), sheet
 * 248 CTCRn / CTCNTRn / CTGNBL0 / CTGRST0 / CTINTVLRn: counters count the
 * VPAC events they select while enabled; RESET holds one at 0, CTGRST0
 * clears; an interval match with INT raises the CTSET interrupt, INTD
 * CTM_PULSE_INTR (group 7 bit 4, Table 6-127).
 */
static void test_ctset_count(void)
{
    QTestState *q = start();

    nf_frame_setup(q);
    wr(q, VPAC0, CTCR(0), CT_EV(56) | CT_INT | CT_ENBL);    /* NF done */
    wr(q, VPAC0, CTINTVLR(0), 2);
    wr(q, VPAC0, CTCR(1), CT_EV(101) | CT_ENBL);        /* pipe_done 1 */
    wr(q, VPAC0, CTCR(2), CT_EV(97) | CT_ENBL);         /* HWA6 done */
    wr(q, VPAC0, CTCR(3), CT_EV(56) | CT_ENBL);         /* ENBL alone */
    wr(q, VPAC0, CTCR(4), CT_EV(56) | CT_RESET | CT_ENBL);
    wr(q, VPAC0, CTCR(5), CT_EV(98) | CT_ENBL);         /* HWA6 init */
    wr(q, VPAC0, CTCR(6), CT_EV(100) | CT_ENBL);        /* pipe_done 0 */
    wr(q, VPAC0, CTCR(7), CT_EV(56));                   /* CTGNBL0 alone */
    wr(q, VPAC0, CTCR(8), CT_EV(56) | CT_ENBL);         /* no counter 8 */
    wr(q, VPAC0, CTGNBL0, 0xf7);
    wr(q, VPAC0, CTIRQEN_SET, 1);
    wr(q, VPAC0, INTD_EN_L(0, 7), BIT(4));              /* CTM_PULSE */

    wr(q, VPAC0, PIPE_CTL(1), 1);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(5)), ==, 1);    /* init at start */
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(0)), ==, 0);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(0)), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(1)), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(2)), ==, 480);  /* one per task */
    g_assert_cmphex(rd(q, VPAC0, CTIRQSTAT_RAW), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 7)), ==, 0);

    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(0)), ==, 2);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(1)), ==, 2);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(2)), ==, 960);
    /* ENBL or CTGNBL0 enables a counter (the ctset2 model's rule) */
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(3)), ==, 2);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(4)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(5)), ==, 2);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(6)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(7)), ==, 2);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(8)), ==, 0);    /* 8 counters */
    /* counter 0 reached CTINTVLR0 = 2 with INT: the CTSET interrupt */
    g_assert_cmphex(rd(q, VPAC0, CTIRQSTAT_RAW), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 7)), ==, BIT(4));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));

    wr(q, VPAC0, CTGRST0, BIT(1) | BIT(2));             /* self-clearing */
    g_assert_cmphex(rd(q, VPAC0, CTGRST0), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(2)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(0)), ==, 2);
    wr(q, VPAC0, CTCR(0), CT_EV(56) | CT_RESET | CT_ENBL);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(0)), ==, 0);
    /* the other VPAC's CTSET counts nothing of VPAC0 */
    g_assert_cmphex(rd(q, VPAC1, CTCNTR(0)), ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, VPAC0, CTCNTR(5)), ==, 0);
    qtest_quit(q);
}

/*
 * Sheet 248 PIPE_DBG_CNTL: DEBUG_STATE reads 1 while halted; ABORT_DEBUG
 * (W, reads 0) ends the halt without a resume: no DBG_RESTART, no step
 * halt; the pipeline the halt held finishes; not halted it does nothing.
 */
static void test_abort_debug(void)
{
    QTestState *q = start();

    nf_pipe1(q);
    wr(q, VPAC0, DBG_CNTL, 1);                          /* user halt */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x881);
    g_assert_cmphex(rd(q, VPAC0, PIPE_DBG_CNTL), ==, 1 << 17);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 1);  /* halted */
    wr(q, VPAC0, PIPE_DBG_CNTL, BIT(16));               /* ABORT_DEBUG */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0);     /* no RESTART */
    g_assert_cmphex(rd(q, VPAC0, PIPE_DBG_CNTL), ==, 0);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(1));

    /* with DBG_SINGLE_STEP_EN: the abort does not halt again */
    wr(q, VPAC0, DBG_CNTL, 5);
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x885);
    wr(q, VPAC0, PIPE_DBG_CNTL, BIT(16) | BIT(3));      /* + PIPE_DBG_DIS_3 */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x4);
    g_assert_cmphex(rd(q, VPAC0, PIPE_DBG_CNTL), ==, BIT(3));
    /* not halted: nothing */
    wr(q, VPAC0, PIPE_DBG_CNTL, BIT(16));
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x4);
    qtest_quit(q);
}

/*
 * TRM 6.7.2.10: a halt stops a debug-enabled pipeline without finishing
 * it (no thread start granted: PIPE_EN, scheduler STATE and LDC BUSY stay,
 * no PIPE_DONE) and the resume runs the rest of its frame (60 of 100 us
 * here); a pipeline with PIPE_DBG_DIS runs on through the halt.
 */
static void test_halt_boundary(void)
{
    QTestState *q = start();

    nf_frame_setup(q);
    wr(q, VPAC0, ENABLE, BIT(2) | BIT(5));              /* LDC0, NF */
    wr(q, VPAC0, LDC_CTRL, 0x00022091);
    wr(q, VPAC0, HWA2_SCH, 1);                          /* pipe 0 */
    wr(q, VPAC0, INTD_EN_L(0, 3), BIT(0) | BIT(1));
    wr(q, VPAC0, PIPE_DBG_CNTL, BIT(1));                /* pipe 1: no dbg */
    wr(q, VPAC0, PIPE_CTL(0), 1);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 40000);
    wr(q, VPAC0, DBG_CNTL, 1);                          /* user halt */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x881);
    qtest_clock_step(q, 500000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);  /* stopped */
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA2_SCH), 7, 4), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, LDC_CTRL), ==, 0x00022095);    /* BUSY */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);  /* ran on */
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(1));
    wr(q, VPAC0, DBG_CNTL, 0);                          /* resume */
    g_assert_cmphex(rd(q, VPAC0, DBG_CNTL), ==, 0x2);   /* RESTART */
    qtest_clock_step(q, 50000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);
    qtest_clock_step(q, 20000);                         /* 60 us left */
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(0, 3)), ==, BIT(0) | BIT(1));

    /* started while halted: none of the frame runs before the resume */
    wr(q, VPAC0, LDC_CTRL, 0x00022091);
    wr(q, VPAC0, DBG_CNTL, 3);                          /* halt, RESTART */
    wr(q, VPAC0, PIPE_CTL(0), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);
    wr(q, VPAC0, DBG_CNTL, 0);
    qtest_clock_step(q, 90000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 1);
    qtest_clock_step(q, 20000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(0)), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.1.1 (the HTS schedules the accelerators' tasks), sheet 248 HOP
 * TDONE_COUNT "current tdone count value": an HWA scheduler's count rises
 * task by task over its frame (frame-ns 100 us, 480 tasks), stays where a
 * debug halt stopped it, and reads 0 while a gated block holds the frame.
 */
static void test_hwa_task_progress(void)
{
    QTestState *q = start();
    uint32_t hop;

    nf_frame_setup(q);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 0);
    qtest_clock_step(q, 25000);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 120);
    qtest_clock_step(q, 25000);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 240);
    qtest_clock_step(q, 100000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 480);

    /* a debug halt keeps the count; the resume runs the rest */
    wr(q, VPAC0, PIPE_CTL(1), 1);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 0);
    qtest_clock_step(q, 30000);
    wr(q, VPAC0, DBG_CNTL, 1);                          /* user halt */
    qtest_clock_step(q, 100000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 1);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 144);
    wr(q, VPAC0, DBG_CNTL, 0);                          /* resume */
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 144);
    qtest_clock_step(q, 35000);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 312);
    qtest_clock_step(q, 50000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 480);

    /* NF gated: held at 0; the release runs the whole frame */
    wr(q, VPAC0, ENABLE, 0);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 50000);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 0);
    qtest_clock_step(q, 100000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 1);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 0);
    wr(q, VPAC0, ENABLE, BIT(5));                       /* NF */
    qtest_clock_step(q, 50000);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 240);
    qtest_clock_step(q, 60000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(extract32(rd(q, VPAC0, HWA6_HOP), 17, 13), ==, 480);

    /* without TDONE_COUNT_EN the count is not touched */
    wr(q, VPAC0, HWA6_HOP, 480 << 1);
    hop = rd(q, VPAC0, HWA6_HOP);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 50000);
    g_assert_cmphex(rd(q, VPAC0, HWA6_HOP), ==, hop);
    qtest_clock_step(q, 100000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    qtest_quit(q);
}

/* TRM Table 2-1, 6.7.2.5: each VPAC's SL2, 512 KB of RAM */
static void test_sl2(void)
{
    QTestState *q = start();

    qtest_writeq(q, VPAC0_SL2, 0x0123456789abcdefULL);
    qtest_writel(q, VPAC0_SL2 + 0x7fffc, 0xa5a5a5a5);
    qtest_writel(q, VPAC1_SL2, 0x5a5a5a5a);
    qtest_writeb(q, VPAC1_SL2 + 0x7ffff, 0x3c);
    g_assert_cmphex(qtest_readq(q, VPAC0_SL2), ==, 0x0123456789abcdefULL);
    g_assert_cmphex(qtest_readl(q, VPAC0_SL2 + 0x7fffc), ==, 0xa5a5a5a5);
    g_assert_cmphex(qtest_readl(q, VPAC1_SL2), ==, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readb(q, VPAC1_SL2 + 0x7ffff), ==, 0x3c);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac/reset", test_reset);
    qtest_add_func("/j784s4-vpac/access", test_access);
    qtest_add_func("/j784s4-vpac/intd", test_intd);
    qtest_add_func("/j784s4-vpac/ldc-frame", test_ldc_frame);
    qtest_add_func("/j784s4-vpac/nf-frame", test_nf_frame);
    qtest_add_func("/j784s4-vpac/hold-wdt", test_hold_wdt);
    qtest_add_func("/j784s4-vpac/release-writes", test_release_writes);
    qtest_add_func("/j784s4-vpac/pause", test_pause);
    qtest_add_func("/j784s4-vpac/glbce", test_glbce);
    qtest_add_func("/j784s4-vpac/isc-ids", test_isc_ids);
    qtest_add_func("/j784s4-vpac/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-vpac/error-suspend-access",
                   test_error_suspend_access);
    qtest_add_func("/j784s4-vpac/dbg-triggers", test_dbg_triggers);
    qtest_add_func("/j784s4-vpac/spare-events", test_spare_events);
    qtest_add_func("/j784s4-vpac/abort", test_abort);
    qtest_add_func("/j784s4-vpac/abort-debug", test_abort_debug);
    qtest_add_func("/j784s4-vpac/ctset-count", test_ctset_count);
    qtest_add_func("/j784s4-vpac/halt-boundary", test_halt_boundary);
    qtest_add_func("/j784s4-vpac/hwa-task-progress", test_hwa_task_progress);
    qtest_add_func("/j784s4-vpac/sl2", test_sl2);
    return g_test_run();
}
