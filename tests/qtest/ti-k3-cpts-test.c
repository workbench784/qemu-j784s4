/*
 * QTest for the TI K3 CPTS model (main_cpts on j784s4-evm)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CPTS            0x310d0000ULL
#define DEV             "/machine/soc/main_cpts"
#define IDVER           0x00
#define CONTROL         0x04
#define TS_PUSH         0x0c
#define TS_LOAD_VAL     0x10
#define TS_LOAD_EN      0x14
#define TS_COMP_VAL     0x18
#define TS_COMP_LEN     0x1c
#define INTSTAT_RAW     0x20
#define INTSTAT_MASKED  0x24
#define INT_ENABLE      0x28
#define EVENT_POP       0x30
#define EVENT_0         0x34
#define EVENT_1         0x38
#define EVENT_3         0x40
#define TS_LOAD_HIGH    0x44
#define TS_COMP_HIGH    0x48
#define TS_COMP_NUDGE   0x2c
#define TS_ADD_VAL      0x4c
#define TS_PPM_LOW      0x50
#define TS_NUDGE        0x58
#define TS_CONFIG       0xd0
#define GENF0           0xe0
#define EN_64           0x25    /* CPTS_EN, MODE, TS_COMP_POLARITY */

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, CPTS + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, CPTS + off, v);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, TS_ADD_VAL, 3);           /* 250 MHz RCLK, 1 ns per count */
    wr(q, CONTROL, EN_64);
    return q;
}

/* Pop one event: its type and 64-bit time stamp. */
static unsigned pop(QTestState *q, uint64_t *ts, unsigned *port)
{
    unsigned ev1 = rd(q, EVENT_1);

    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 1);
    *ts = rd(q, EVENT_0) | (uint64_t)rd(q, EVENT_3) << 32;
    if (port) {
        *port = ev1 >> 24 & 0x1f;
    }
    wr(q, EVENT_POP, 1);
    return ev1 >> 20 & 0xf;
}

static uint64_t now(QTestState *q)
{
    uint64_t t;

    wr(q, TS_PUSH, 1);
    g_assert_cmpuint(pop(q, &t, NULL), ==, 0);
    return t;
}

static void test_regs_rate(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    g_assert_cmphex(rd(q, IDVER), ==, 0x4e8a010c);
    g_assert_cmphex(rd(q, CONTROL), ==, 4);
    g_assert_cmphex(rd(q, TS_CONFIG), ==, 0x2007);
    wr(q, TS_PUSH, 1);                      /* CPTS_EN 0: no event */
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    wr(q, CONTROL, EN_64);
    /* ADD_VAL 0: one count per 4 ns RCLK tick (250 MHz) */
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 250000);
    g_assert_cmpuint(t2 - t1, <=, 250001);
    wr(q, TS_ADD_VAL, 3);
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 1000000);
    g_assert_cmpuint(t2 - t1, <=, 1000004);
    /* TS_LOAD, 64 bits */
    wr(q, TS_LOAD_HIGH, 0x12);
    wr(q, TS_LOAD_VAL, 0x34000000);
    wr(q, TS_LOAD_EN, 1);
    t1 = now(q);
    g_assert_cmphex(t1 >> 32, ==, 0x12);
    g_assert_cmpuint((uint32_t)t1 - 0x34000000u, <, 100);
    /* CPTS_EN 0 resets the counter to 0 */
    wr(q, CONTROL, 4);
    wr(q, CONTROL, EN_64);
    g_assert_cmpuint(now(q), <, 100);
    qtest_quit(q);
}

static void test_fifo(void)
{
    QTestState *q = start();
    uint64_t t, prev = 0;

    for (int i = 0; i < 0x21; i++) {        /* depth 0x20, one dropped */
        wr(q, TS_PUSH, 1);
        qtest_clock_step(q, 100);
    }
    for (int i = 0; i < 0x20; i++) {
        g_assert_cmpuint(pop(q, &t, NULL), ==, 0);
        g_assert_cmpuint(t, >=, prev);
        prev = t;
    }
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    /* INT_TEST: TS_PEND_RAW writable while set */
    wr(q, INT_ENABLE, 1);
    wr(q, INTSTAT_RAW, 1);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    wr(q, CONTROL, EN_64 | 2);
    wr(q, INTSTAT_RAW, 1);
    g_assert_cmphex(rd(q, INTSTAT_MASKED), ==, 1);
    wr(q, CONTROL, EN_64);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

static void test_comp(void)
{
    QTestState *q = start();
    uint64_t t0, t;

    qtest_irq_intercept_out_named(q, DEV, "ts-comp");
    wr(q, INT_ENABLE, 1);
    t0 = now(q) + 10000;
    wr(q, TS_COMP_HIGH, t0 >> 32);
    wr(q, TS_COMP_VAL, t0);
    wr(q, TS_COMP_LEN, 250);                /* 1 us of RCLK */
    qtest_clock_step(q, 5000);
    g_assert_cmphex(rd(q, INTSTAT_MASKED), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 5100);
    g_assert_cmphex(rd(q, INTSTAT_MASKED), ==, 1);
    g_assert_true(qtest_get_irq(q, 0));     /* polarity 1: high active */
    g_assert_cmpuint(pop(q, &t, NULL), ==, 6);
    g_assert_cmpuint(t - t0, <, 4);
    qtest_clock_step(q, 1000);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

static void test_genf(void)
{
    QTestState *q = start();
    uint64_t t0;

    qtest_irq_intercept_out_named(q, DEV, "genf");
    t0 = now(q) + 10000;
    wr(q, GENF0 + 4, t0 >> 32);
    wr(q, GENF0, t0);
    wr(q, GENF0 + 0xc, 2500);               /* 10 us cycles */
    qtest_clock_step(q, 9000);
    g_assert_false(qtest_get_irq(q, 0));
    for (int c = 0; c < 3; c++) {
        qtest_clock_step(q, 2000);          /* 1 us into the cycle */
        g_assert_true(qtest_get_irq(q, 0));
        qtest_clock_step(q, 5000);          /* 6 us: second half */
        g_assert_false(qtest_get_irq(q, 0));
        qtest_clock_step(q, 3000);
    }
    /* POLARITY_INV, 9 us into a cycle (low), then 1 us into the next */
    wr(q, GENF0 + 8, 2);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 2000);
    g_assert_false(qtest_get_irq(q, 0));
    /* length 0 with TS_GENF_CLR_EN: inactive */
    wr(q, CONTROL, EN_64 | (1 << 17));
    wr(q, GENF0 + 0xc, 0);
    g_assert_true(qtest_get_irq(q, 0));     /* inverted inactive level */
    qtest_quit(q);
}

static void test_ppm_nudge(void)
{
    QTestState *q = start();
    uint64_t t1, t2;

    /* 100 ppm: one count per 10000 ticks, + with TS_PPM_DIR 0 */
    wr(q, TS_PPM_LOW, 10000);
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpint(t2 - t1, >=, 1000000 + 24);
    g_assert_cmpint(t2 - t1, <=, 1000000 + 30);
    wr(q, CONTROL, EN_64 | 0x80);           /* TS_PPM_DIR: decrease */
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpint(t2 - t1, >=, 1000000 - 26);
    g_assert_cmpint(t2 - t1, <=, 1000000 - 20);
    wr(q, TS_PPM_LOW, 0);
    /* nudge +0x40, then -1: once each, the register reads 0 after */
    t1 = now(q);
    wr(q, TS_NUDGE, 0x40);
    g_assert_cmphex(rd(q, TS_NUDGE), ==, 0);
    qtest_clock_step(q, 1000);
    t2 = now(q);
    g_assert_cmpint(t2 - t1, >=, 1000 + 0x40);
    g_assert_cmpint(t2 - t1, <=, 1000 + 0x40 + 8);
    qtest_quit(q);
}

static void test_hw_push_roll(void)
{
    QTestState *q = start();
    uint64_t t;
    unsigned port;

    qtest_set_irq_in(q, DEV, "hw-ts-push", 2, 1);   /* HW3 disabled */
    qtest_set_irq_in(q, DEV, "hw-ts-push", 2, 0);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    wr(q, CONTROL, EN_64 | (1 << 10));              /* HW3_TS_PUSH_EN */
    qtest_set_irq_in(q, DEV, "hw-ts-push", 2, 1);
    g_assert_cmpuint(pop(q, &t, &port), ==, 3);
    g_assert_cmpuint(port, ==, 3);
    qtest_set_irq_in(q, DEV, "hw-ts-push", 2, 1);   /* no edge */
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    /* 32-bit mode: half rollover, then rollover */
    wr(q, CONTROL, 0x5);
    wr(q, TS_ADD_VAL, 0);
    wr(q, TS_LOAD_VAL, 0x7fffff00);
    wr(q, TS_LOAD_EN, 1);
    qtest_clock_step(q, 2000);
    g_assert_cmpuint(pop(q, &t, NULL), ==, 2);
    g_assert_cmphex(t, ==, 0x80000000);
    wr(q, TS_LOAD_VAL, 0xffffff00);
    wr(q, TS_LOAD_EN, 1);
    qtest_clock_step(q, 2000);
    g_assert_cmpuint(pop(q, &t, NULL), ==, 1);
    g_assert_cmphex(t, ==, 0);
    qtest_quit(q);
}

/*
 * SoC wiring (TI appendix sheet 2, 002-interrupts-outputs.csv): main_cpts
 * GENF0 is TIMESYNC_INTRTR0 IN_4 (l.5240); OUT_0 is main_cpts HW1_PUSH,
 * OUT_26 CPSW_9XUSS_J7AM0's HW1_PUSH (l.2294, 2308); COMP is
 * CMPEVENT_INTRTR0 IN_8 (l.5239). MUXCNTL_j at 0x4 + 4j, INT_ENABLE 16.
 */
#define TIMESYNC        0x00a40000ULL
#define CMPEVENT_PATH   "/machine/soc/cmpevent-intr"
#define MUXCNTL(j)      (0x4 + 4 * (j))
#define MUX_INT_EN      (1u << 16)
#define C9_CPTS         (0x0c000000ULL + 0x3d000)

static void test_wiring(void)
{
    QTestState *q = start();
    uint64_t t, t0;
    unsigned port, ev1;

    qtest_writel(q, TIMESYNC + MUXCNTL(0), MUX_INT_EN | 4);
    qtest_writel(q, TIMESYNC + MUXCNTL(26), MUX_INT_EN | 4);
    wr(q, CONTROL, EN_64 | (1 << 8));               /* HW1_TS_PUSH_EN */
    qtest_writel(q, C9_CPTS + TS_ADD_VAL, 3);
    qtest_writel(q, C9_CPTS + CONTROL, EN_64 | (1 << 8));
    t0 = now(q) + 1000;
    wr(q, GENF0 + 4, t0 >> 32);
    wr(q, GENF0, t0);
    wr(q, GENF0 + 0xc, 2500);
    qtest_clock_step(q, 1000);
    /* GENF0's first rising edge: a HW1 push in both CPTS */
    g_assert_cmpuint(pop(q, &t, &port), ==, 3);
    g_assert_cmpuint(port, ==, 1);
    g_assert_cmpuint(t, ==, t0);
    g_assert_cmphex(qtest_readl(q, C9_CPTS + INTSTAT_RAW), ==, 1);
    ev1 = qtest_readl(q, C9_CPTS + EVENT_1);
    g_assert_cmphex(ev1 >> 20 & 0xf, ==, 3);
    g_assert_cmphex(ev1 >> 24 & 0x1f, ==, 1);
    qtest_writel(q, C9_CPTS + EVENT_POP, 1);
    /* the falling edge pushes nothing, the next rise does (10 us on) */
    qtest_clock_step(q, 5000);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    qtest_clock_step(q, 5000);
    g_assert_cmpuint(pop(q, &t, &port), ==, 3);
    g_assert_cmpuint(t, ==, t0 + 10000);
    wr(q, GENF0 + 0xc, 0);
    qtest_quit(q);

    /* TS_COMP to CMPEVENT_INTRTR0 output 0 (GIC SPI 544) */
    q = start();
    qtest_irq_intercept_out(q, CMPEVENT_PATH);
    qtest_writel(q, 0x00a30000ULL + MUXCNTL(0), MUX_INT_EN | 8);
    t0 = now(q) + 1000;
    wr(q, TS_COMP_HIGH, t0 >> 32);
    wr(q, TS_COMP_VAL, t0);
    wr(q, TS_COMP_LEN, 100);                        /* 400 ns */
    g_assert_false(qtest_get_irq(q, 0));
    /* 11.1.2.6.1: the rising edge three RCLK (12 ns) after the match */
    qtest_clock_step(q, 1004);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 8);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 400);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(pop(q, &t, NULL), ==, 6);      /* the compare event */
    qtest_quit(q);
}

/*
 * The 16 NAVSS0_VIRT_ALIAS_n copies at 0x4B010D0000 + 0x10000000 n (TRM
 * memory map l.1391-2857), and 8-byte accesses (TI Linux 11.02.18
 * am65_cpts_suspend's memcpy_fromio of GENF/ESTF): split in two words.
 */
static void test_alias_64bit(void)
{
    QTestState *q = start();

    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(q, 0x4b010d0000ULL + 0x10000000ULL * n +
                                    IDVER), ==, 0x4e8a010c);
    }
    qtest_writel(q, 0x4b710d0000ULL + GENF0 + 4, 0x12345678);
    g_assert_cmphex(rd(q, GENF0 + 4), ==, 0x12345678);
    wr(q, GENF0, 0x9abcdef0);
    g_assert_cmphex(qtest_readq(q, CPTS + GENF0), ==, 0x123456789abcdef0ULL);
    qtest_writeq(q, CPTS + GENF0 + 0x10, 0x00000155deadbeefULL);
    g_assert_cmphex(rd(q, GENF0 + 0x10), ==, 0xdeadbeef);
    g_assert_cmphex(rd(q, GENF0 + 0x14), ==, 0x155);
    qtest_quit(q);
}

/*
 * RFTCLK_SEL (08h, 4:0 R/W, reset 0): TRM 11.1.2.1 has it drive the RCLK
 * mux outside the CPTS, 11.1.2.2 has software write it while CPTS_EN is
 * 0. On the J784S4 that mux is CTRL_MMR NAVSS_CLKSEL CPTS_CLKSEL (the
 * clock engine's "rclk"), so the select is stored, read back in every
 * view, and leaves the counter's rate (250 MHz RCLK) as it is.
 */
static void test_rftclk_sel(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    g_assert_cmphex(rd(q, 0x08), ==, 0);
    wr(q, 0x08, 0xffffffff);
    g_assert_cmphex(rd(q, 0x08), ==, 0x1f);
    wr(q, 0x08, 0x0b);
    g_assert_cmphex(rd(q, 0x08), ==, 0x0b);
    g_assert_cmphex(qtest_readl(q, 0x4b710d0000ULL + 0x08), ==, 0x0b);
    qtest_writel(q, 0x4b010d0000ULL + 0x08, 0x15);
    g_assert_cmphex(rd(q, 0x08), ==, 0x15);
    /* the TRM's order: select with CPTS_EN 0, then enable */
    wr(q, TS_ADD_VAL, 3);           /* 1 ns per count at 250 MHz */
    wr(q, CONTROL, EN_64);
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 1000000);
    g_assert_cmpuint(t2 - t1, <=, 1000004);
    /* a change while counting: still the same rate */
    wr(q, 0x08, 0);
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 1000000);
    g_assert_cmpuint(t2 - t1, <=, 1000004);
    g_assert_cmphex(rd(q, 0x08), ==, 0);
    qtest_quit(q);
}

/*
 * Behaviour rows of TRM 11.1.2 (TRM SPRUJ52E
 * 11.1.2): the cases below each name the subsection they check.
 */

/* 11.1.2.3: 32-bit mode, ADD_VAL 0: one count per 4 ns RCLK tick. */
static void start32(QTestState *q, uint32_t load)
{
    wr(q, TS_ADD_VAL, 0);
    wr(q, CONTROL, 0x5);                    /* CPTS_EN, polarity, 32-bit */
    wr(q, TS_LOAD_VAL, load);
    wr(q, TS_LOAD_EN, 1);
}

/*
 * 11.1.2.3: the 32-bit value counts each RCLK, TS_LOAD writes it, clearing
 * CPTS_EN resets it; nudge and PPM do nothing in 32-bit mode. 11.1.2.9:
 * a 32-bit event is three words (EVENT_3 reads 0).
 */
static void test_mode32(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    wr(q, TS_LOAD_HIGH, 0x55);              /* ignored in 32-bit mode */
    start32(q, 0x1000);
    t1 = now(q);
    g_assert_cmphex(t1, ==, 0x1000);        /* EVENT_3 0: 32 bits */
    qtest_clock_step(q, 4000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 999);     /* 1000 RCLK ticks */
    g_assert_cmpuint(t2 - t1, <=, 1001);
    /* no nudge, no PPM in 32-bit mode */
    t1 = now(q);
    wr(q, TS_NUDGE, 0x40);
    g_assert_cmpuint(now(q), ==, t1);
    wr(q, TS_PPM_LOW, 100);                 /* would be +10 in 64-bit */
    t1 = now(q);
    qtest_clock_step(q, 4000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 999);
    g_assert_cmpuint(t2 - t1, <=, 1001);
    wr(q, TS_PPM_LOW, 0);
    wr(q, TS_NUDGE, 0);
    /* CPTS_EN 0 then 1: from 0 */
    qtest_clock_step(q, 4000);
    wr(q, CONTROL, 0x4);
    wr(q, CONTROL, 0x5);
    g_assert_cmpuint(now(q), ==, 0);
    qtest_quit(q);
}

/*
 * 11.1.2.4.1: TS_NUDGE_VAL is two's complement: FFh one RCLK less, 01h
 * one more (ADD_VAL 0: one count per RCLK), once, and the register reads
 * 0 after the nudge.
 */
static void test_nudge_one(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    wr(q, CONTROL, EN_64);
    qtest_clock_step(q, 4000);
    t1 = now(q);
    wr(q, TS_NUDGE, 0xff);
    g_assert_cmphex(rd(q, TS_NUDGE), ==, 0);
    g_assert_cmpuint(now(q), ==, t1 - 1);
    t1 = now(q);
    wr(q, TS_NUDGE, 0x01);
    g_assert_cmphex(rd(q, TS_NUDGE), ==, 0);
    g_assert_cmpuint(now(q), ==, t1 + 1);
    t1 = now(q);                            /* once only */
    qtest_clock_step(q, 4000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 999);
    g_assert_cmpuint(t2 - t1, <=, 1001);
    qtest_quit(q);
}

/*
 * 11.1.2.6.1 / 11.1.2.10 in 32-bit mode: the low 32 bits compare with
 * TS_COMP_VAL; length 0 gives nothing; a non-zero length gives the event
 * (type 6, stamped with the compare value) and asserts TS_COMP.
 */
static void test_comp32(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t;

    qtest_irq_intercept_out_named(q, DEV, "ts-comp");
    start32(q, 0x1000);
    wr(q, INT_ENABLE, 1);
    wr(q, TS_COMP_HIGH, 0x77);              /* not compared in 32-bit */
    wr(q, TS_COMP_VAL, 0x1000 + 2500);      /* 10 us ahead */
    qtest_clock_step(q, 20000);             /* length 0: nothing */
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, TS_COMP_LEN, 0);                  /* the TRM's order: value, */
    wr(q, TS_COMP_VAL, 0x1000 + 10000);     /* then a non-zero length */
    wr(q, TS_COMP_LEN, 25);                 /* 100 ns */
    qtest_clock_step(q, 15000);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    qtest_clock_step(q, 5050);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmpuint(pop(q, &t, NULL), ==, 6);
    g_assert_cmphex(t, ==, 0x1000 + 10000);
    g_assert_cmphex(rd(q, EVENT_3), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * 11.1.2.6.2: toggle mode (TS_COMP_TOG set before the length): TS_COMP
 * toggles every TS_COMP_LEN RCLK from the match, TS_COMP_NUDGE changes
 * one high or low time once and is cleared, no compare event, no
 * interrupt. 11.1.2.6.1: TS_COMP_POLARITY 0 drives the output low when
 * asserted.
 */
static void test_comp_toggle(void)
{
    QTestState *q = start();
    uint64_t t0;

    qtest_irq_intercept_out_named(q, DEV, "ts-comp");
    wr(q, INT_ENABLE, 1);
    wr(q, CONTROL, EN_64 | 0x40);           /* TS_COMP_TOG */
    t0 = now(q) + 10000;
    wr(q, TS_COMP_HIGH, t0 >> 32);
    wr(q, TS_COMP_VAL, t0);
    wr(q, TS_COMP_NUDGE, 0x40);             /* +64 RCLK = 256 ns once */
    wr(q, TS_COMP_LEN, 250);                /* 1 us */
    qtest_clock_step(q, 9900);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 200);               /* t0 + 100: high */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, TS_COMP_NUDGE), ==, 0x40);
    qtest_clock_step(q, 1000);              /* t0 + 1100: low (nudged) */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, TS_COMP_NUDGE), ==, 0);
    qtest_clock_step(q, 1000);              /* t0 + 2100: still low */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 300);               /* t0 + 2400: high */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 800);               /* t0 + 3200: high */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 200);               /* t0 + 3400: low */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    g_assert_cmphex(rd(q, INTSTAT_MASKED), ==, 0);
    /* length 0 stops it; polarity 0: the idle output is high */
    wr(q, TS_COMP_LEN, 0);
    wr(q, CONTROL, 0x21);
    g_assert_true(qtest_get_irq(q, 0));
    t0 = now(q) + 10000;                    /* non-toggle, low active */
    wr(q, TS_COMP_HIGH, t0 >> 32);
    wr(q, TS_COMP_VAL, t0);
    wr(q, TS_COMP_LEN, 250);
    qtest_clock_step(q, 10100);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 1);
    qtest_clock_step(q, 1000);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * 11.1.2.7: TS_SYNC follows counter bit 16 + TS_SYNC_SEL; 0 disables it;
 * with the bit 1 when SEL is written no rising edge until its next
 * transition to 1; no events. Bit 17 (SEL 1) at 1 count per ns.
 */
static void test_ts_sync(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, DEV, "ts-sync");
    wr(q, TS_LOAD_HIGH, 0);
    wr(q, TS_LOAD_VAL, 0x30000);            /* bit 17 = 1 */
    wr(q, TS_LOAD_EN, 1);
    wr(q, CONTROL, EN_64 | (1u << 28));
    g_assert_false(qtest_get_irq(q, 0));    /* no edge while bit is 1 */
    qtest_clock_step(q, 0x8000);            /* ~0x38000 */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 0x10000);           /* ~0x48000: bit 0 */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 0x20000);           /* ~0x68000: bit 1, rise */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 0x20000);           /* ~0x88000: bit 0 */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 0x20000);           /* ~0xa8000: bit 1 */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    /* SEL 0: disabled */
    wr(q, CONTROL, EN_64);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 0x80000);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * 11.1.2.8 / .8.1 / .8.2 through the SoC loop GENF0 -> TIMESYNC_INTRTR0
 * OUT_0 -> HW1 push (sheet 2; test_wiring), whose stamps give each rising
 * edge exactly (4 counts per RCLK): GENF nudge FFh/01h once and cleared,
 * GENF PPM (one RCLK per PPM count, PPM_DIR 1 subtracts); GENF alone makes
 * no event.
 */
static uint64_t genf_rise(QTestState *q)
{
    uint64_t t;
    unsigned port;

    g_assert_cmpuint(pop(q, &t, &port), ==, 3);
    g_assert_cmpuint(port, ==, 1);
    return t;
}

static void test_genf_adjust(void)
{
    QTestState *q = start();
    uint64_t t0, t;

    /* unrouted: no events, no interrupt */
    wr(q, INT_ENABLE, 1);
    t0 = now(q) + 1000;
    wr(q, GENF0 + 4, t0 >> 32);
    wr(q, GENF0, t0);
    wr(q, GENF0 + 0xc, 2500);
    qtest_clock_step(q, 30000);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    wr(q, GENF0 + 0xc, 0);
    /* routed: nudge FFh on the next cycle (M = the match) */
    qtest_writel(q, TIMESYNC + MUXCNTL(0), MUX_INT_EN | 4);
    wr(q, CONTROL, EN_64 | (1 << 8));               /* HW1_TS_PUSH_EN */
    t0 = now(q) + 1000;
    wr(q, GENF0 + 4, t0 >> 32);
    wr(q, GENF0, t0);
    wr(q, GENF0 + 0xc, 2500);                       /* 10 us */
    qtest_clock_step(q, 1000);                      /* M */
    g_assert_cmpuint(genf_rise(q), ==, t0);
    wr(q, GENF0 + 0x18, 0xff);
    qtest_clock_step(q, 5000);
    g_assert_cmphex(rd(q, GENF0 + 0x18), ==, 0xff); /* not used yet */
    qtest_clock_step(q, 5100);                      /* M + 10100 */
    g_assert_cmpuint(genf_rise(q), ==, t0 + 10000);
    g_assert_cmphex(rd(q, GENF0 + 0x18), ==, 0);    /* used, cleared */
    qtest_clock_step(q, 10000);                     /* M + 20100 */
    t = genf_rise(q);
    g_assert_cmpuint(t, ==, t0 + 20000 - 4);        /* one RCLK less */
    wr(q, GENF0 + 0x18, 0x01);
    qtest_clock_step(q, 10000);                     /* M + 30100 */
    g_assert_cmpuint(genf_rise(q), ==, t + 10000);
    qtest_clock_step(q, 10000);                     /* M + 40100 */
    g_assert_cmpuint(genf_rise(q), ==, t + 20000 + 4); /* one more */
    qtest_clock_step(q, 6000);                      /* low half */
    wr(q, GENF0 + 0xc, 0);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    /* PPM 1000: 2500-RCLK cycles get 2 RCLK more (PPM_DIR 0) */
    wr(q, GENF0 + 0x10, 1000);
    wr(q, GENF0 + 0x14, 0);
    t0 = now(q) + 1000;
    wr(q, GENF0 + 4, t0 >> 32);
    wr(q, GENF0, t0);
    wr(q, GENF0 + 0xc, 2500);
    qtest_clock_step(q, 1000);
    g_assert_cmpuint(genf_rise(q), ==, t0);
    qtest_clock_step(q, 10100);
    g_assert_cmpuint(genf_rise(q), ==, t0 + 10000 + 8);
    qtest_clock_step(q, 6000);                      /* low half */
    wr(q, GENF0 + 0xc, 0);
    /* PPM_DIR 1: 2 RCLK less */
    wr(q, GENF0 + 8, 1);
    t0 = now(q) + 1000;
    wr(q, GENF0 + 4, t0 >> 32);
    wr(q, GENF0, t0);
    wr(q, GENF0 + 0xc, 2500);
    qtest_clock_step(q, 1000);
    g_assert_cmpuint(genf_rise(q), ==, t0);
    qtest_clock_step(q, 10000);
    g_assert_cmpuint(genf_rise(q), ==, t0 + 10000 - 8);
    qtest_quit(q);
}

/*
 * 11.1.2.11: TS_PEND_EN gates EVNT_PEND; the handler reads EVENT_0-3,
 * pops, and re-reads TS_PEND_RAW until the FIFO is empty; the line
 * drops with the last pop.
 */
static void test_evnt_pend(void)
{
    QTestState *q = start();
    uint64_t t;
    int n = 0;

    qtest_irq_intercept_out_named(q, DEV, "sysbus-irq");
    wr(q, TS_PUSH, 1);
    wr(q, TS_PUSH, 1);
    wr(q, TS_PUSH, 1);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 1);
    g_assert_cmphex(rd(q, INTSTAT_MASKED), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, INT_ENABLE, 1);                   /* step 1 */
    g_assert_true(qtest_get_irq(q, 0));
    do {                                    /* steps 2-5 */
        g_assert_true(qtest_get_irq(q, 0));
        g_assert_cmpuint(pop(q, &t, NULL), ==, 0);
        n++;
        qtest_clock_step(q, 100);
    } while (rd(q, INTSTAT_RAW) & 1);
    g_assert_cmpint(n, ==, 3);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, EVENT_1), ==, 0);
    qtest_quit(q);
}

/*
 * 11.1.2.7, the TS_SYNC output
 * follows the selected counter bit two RCLK late, on both edges.  ADD_VAL 3
 * (start): 4 counts per 4 ns RCLK, counter 0 at virtual 0; TS_SYNC_SEL 1
 * picks bit 17, which becomes 1 at count 0x20000 (131072 ns) and 0 at
 * 0x40000 (262144 ns): the output rises at 131080 and falls at 262152.
 */
static void test_ts_sync_lag(void)
{
    QTestState *q = start();
    uint64_t t;

    qtest_irq_intercept_out_named(q, DEV, "ts-sync");
    wr(q, CONTROL, EN_64 | (1u << 28));     /* bit 17 is 0 now */
    qtest_clock_step(q, 131079);
    t = now(q);
    g_assert_cmphex(t & 0x20000, ==, 0x20000);  /* the bit is already 1 */
    g_assert_false(qtest_get_irq(q, 0));        /* the output not yet */
    qtest_clock_step(q, 1);                     /* two RCLK after it */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 262151 - 131080);
    t = now(q);
    g_assert_cmphex(t & 0x20000, ==, 0);        /* the bit is 0 again */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0); /* no events */
    qtest_quit(q);
}

/*
 * 11.1.2.6.1 non-toggle mode with
 * TS_COMP_POLARITY 0: TS_COMP idles high and is asserted low; it asserts
 * three RCLK (12 ns) after the count reaches TS_COMP_VAL, for TS_COMP_LEN
 * RCLK, and the compare event enters the FIFO when it asserts, not at the
 * match.
 */
static void test_comp_delay_pol(void)
{
    QTestState *q = start();
    uint64_t t0, t;

    qtest_irq_intercept_out_named(q, DEV, "ts-comp");
    wr(q, CONTROL, 0x21);                   /* CPTS_EN, 64-bit, polarity 0 */
    g_assert_true(qtest_get_irq(q, 0));     /* deasserted = high */
    t0 = now(q) + 1000;
    wr(q, TS_COMP_HIGH, t0 >> 32);
    wr(q, TS_COMP_VAL, t0);
    wr(q, TS_COMP_LEN, 100);                /* 100 RCLK = 400 ns */
    qtest_clock_step(q, 1011);              /* match + 11 ns */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0); /* no event yet */
    qtest_clock_step(q, 1);                 /* match + 3 RCLK */
    g_assert_false(qtest_get_irq(q, 0));    /* asserted low */
    g_assert_cmpuint(pop(q, &t, NULL), ==, 6);
    g_assert_cmpuint(t, ==, t0);
    qtest_clock_step(q, 399);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);                 /* TS_COMP_LEN RCLK later */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/*
 * 11.1.2.3 wants TS_ADD_VAL 0 in 32-bit mode.
 * HW-VERIFY(cpts): a non-zero value still adds TS_ADD_VAL + 1 per RCLK
 * (a logged guest error); TI: 11.1.2.3 "must be zero in 32-bit mode",
 * silent on a non-zero value; check: the model's comment at the
 * TS_ADD_VAL write in hw/timer/ti-k3-cpts.c.  Clearing it gives one count
 * per RCLK again.
 */
static void test_mode32_add_val(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    start32(q, 0x1000);
    wr(q, TS_ADD_VAL, 3);
    g_assert_cmphex(rd(q, TS_ADD_VAL), ==, 3);
    t1 = now(q);
    qtest_clock_step(q, 4000);              /* 1000 RCLK */
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 3996);
    g_assert_cmpuint(t2 - t1, <=, 4004);
    g_assert_cmphex(t2 >> 32, ==, 0);       /* 32-bit stamps */
    wr(q, TS_ADD_VAL, 0);
    t1 = now(q);
    qtest_clock_step(q, 4000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >=, 999);
    g_assert_cmpuint(t2 - t1, <=, 1001);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpts/regs-rate", test_regs_rate);
    qtest_add_func("/ti-k3-cpts/fifo-int-test", test_fifo);
    qtest_add_func("/ti-k3-cpts/comp", test_comp);
    qtest_add_func("/ti-k3-cpts/genf", test_genf);
    qtest_add_func("/ti-k3-cpts/ppm-nudge", test_ppm_nudge);
    qtest_add_func("/ti-k3-cpts/hw-push-roll", test_hw_push_roll);
    qtest_add_func("/ti-k3-cpts/wiring", test_wiring);
    qtest_add_func("/ti-k3-cpts/alias-64bit", test_alias_64bit);
    qtest_add_func("/ti-k3-cpts/rftclk-sel", test_rftclk_sel);
    qtest_add_func("/ti-k3-cpts/mode32", test_mode32);
    qtest_add_func("/ti-k3-cpts/nudge-one", test_nudge_one);
    qtest_add_func("/ti-k3-cpts/comp32", test_comp32);
    qtest_add_func("/ti-k3-cpts/comp-toggle", test_comp_toggle);
    qtest_add_func("/ti-k3-cpts/ts-sync", test_ts_sync);
    qtest_add_func("/ti-k3-cpts/genf-adjust", test_genf_adjust);
    qtest_add_func("/ti-k3-cpts/evnt-pend", test_evnt_pend);
    qtest_add_func("/ti-k3-cpts/ts-sync-lag", test_ts_sync_lag);
    qtest_add_func("/ti-k3-cpts/comp-delay-pol", test_comp_delay_pol);
    qtest_add_func("/ti-k3-cpts/mode32-add-val", test_mode32_add_val);
    return g_test_run();
}
