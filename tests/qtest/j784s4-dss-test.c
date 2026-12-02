/*
 * QTest for the J784S4 DSS0 DISPC registers (hw/display/ti-k3-dss.c):
 * TI's reset values and field access of every register of sheet
 * 101-100-dss0, and the behaviour the model has: the resets, the two
 * interrupt levels of the four hosts and their lines, the video ports'
 * frames on the virtual clock (VSYNC, VSYNC_ODD and the odd field's
 * DELTA_LPP, the programmed line,
 * FRAMEDONE, idle status), GO and the timings it takes, pipe GO and
 * VIDENDWINDOW, the DMA thread and buffer size status, the video ports'
 * safety regions (MISR signatures of the background, data check and
 * freeze frame events) and their DISPC_SAFETY_ERROR_IRQ lines.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm"
#define GIC             "/machine/soc/gic"

#define DSS             0x04a00000ULL
/* COMMON region of host h: COMMON_M, S0, S1, S2 */
static const uint64_t common[4] = {
    DSS, DSS + 0x10000, DSS + 0x100000, DSS + 0x110000,
};
#define REVISION        (DSS + 0x004)
#define SYSCONFIG       (DSS + 0x008)
#define SYSSTATUS       (DSS + 0x020)
#define OUTPUT_ENABLE   (DSS + 0x09c)
#define GLOBAL_BUFFER   (DSS + 0x0a0)
#define CBA_CFG         (DSS + 0x0a4)
#define THREADSIZE      (DSS + 0x0f0)
#define THREADSTATUS    (DSS + 0x0f4)
/* per host */
#define IRQ_RAW         0x28
#define IRQSTATUS       0x2c
#define IRQEN_SET       0x30
#define IRQEN_CLR       0x34
#define VID_IRQEN(n)    (0x38 + 4 * (n))
#define VID_IRQST(n)    (0x48 + 4 * (n))
#define VP_IRQEN(n)     (0x58 + 4 * (n))
#define VP_IRQST(n)     (0x68 + 4 * (n))
#define IRQ_ALL         0x1c0ffu

#define VIDL1           (DSS + 0x20000)
#define VIDL2           (DSS + 0x30000)
#define VID1            (DSS + 0x50000)
#define VID2            (DSS + 0x60000)
#define OVR1            (DSS + 0x70000)
#define VP(v)           (DSS + 0x80000 + 0x20000 * (v))
#define WB              (DSS + 0xf0000)
#define BUF_STATUS      0x38
#define PIPE_GO         0x2c8
#define VID1_PIPE_GO    (VID1 + PIPE_GO)
#define GOBITMODE       (DSS + 0x0f8)
#define OVR_ATTR(v, l)  (DSS + 0x70000 + 0x20000 * (v) + 0x20 + 4 * (l))
#define VP_CONFIG(v)    VP(v)
#define VP_LINE(v)      (VP(v) + 0x44)
#define VP_SIZE(v)      (VP(v) + 0x50)
#define VP_TIMING_H(v)  (VP(v) + 0x54)
#define VP_TIMING_V(v)  (VP(v) + 0x58)
/* VP_IRQSTATUS events */
#define EV_FRAMEDONE    (1u << 0)
#define EV_VSYNC        (1u << 1)
#define EV_VSYNC_ODD    (1u << 2)
#define EV_LINE         (1u << 3)
#define EV_VPSYNC       (1u << 11)
/* reset timings: 8 pixel clocks, sent as the model's shortest frame */
#define MIN_FRAME_NS    100000
#define WB_ATTRIBUTES   (WB + 0x20)
#define DMA_BUFSIZE     0x2bc
#define VP_CONTROL(v)   (VP(v) + 4)

/* INTID 634-645 of TI's appendix: GIC SPI 602-613 */
#define SPI_FUNC(h)     (602 + (h))
#define SPI_LAST        613
#define SW_MAIN_POR     0x43018170ULL

typedef struct DssReg {
    uint32_t off, reset, rw, w1tc, w1ts, raz;
    const char *name;
} DssReg;

static const DssReg regs[] = {
#include "../../hw/display/ti-k3-dss-regs.c.inc"
};

static uint32_t rd(QTestState *q, uint64_t a)
{
    return qtest_readl(q, a);
}

static void wr(QTestState *q, uint64_t a, uint32_t v)
{
    qtest_writel(q, a, v);
}

/* TI's reset values, written here from the sheet, not from the table */
static void test_reset_values(void)
{
    static const struct {
        uint64_t addr;
        uint32_t val;
    } t[] = {
        { REVISION, 0x64003201 }, { SYSCONFIG, 0x11 }, { SYSSTATUS, 0x21f },
        { DSS + 0x028, 0 }, { DSS + 0x030, 0 }, { GLOBAL_BUFFER, 0x4688 },
        { CBA_CFG, 0xc }, { THREADSIZE, 0x10 }, { THREADSTATUS, 0x10 },
        { DSS + 0x10028, 0 }, { DSS + 0x100030, 0 }, { DSS + 0x110068, 0 },
        { VIDL1 + 0x3c, 0x0fff0ff8 }, { VIDL1 + 0x1fc, 0xff },
        { VIDL1 + 0x210, 1 }, { VIDL1 + 0x21c, 1 }, { VIDL1 + 0x2bc, 4 },
        { VIDL2 + 0x3c, 0x0fff0ff8 }, { VID1 + 0x3c, 0x0fff0ff8 },
        { VID1 + 0x38, 0x1000 }, { VIDL1 + 0x38, 0x1000 },
        { VID2 + 0x38, 0x1000 }, { VIDL2 + 0x38, 0x1000 },
        { WB + 0x38, 0x1000 }, { WB + 0x3c, 0x0fff0ff8 }, { WB + 0x224, 1 },
        { OVR1 + 0x008, 0 }, { VP(0) + 0, 0 }, { VP_CONTROL(0), 0x40 },
        { VP_CONTROL(3), 0x40 },
    };
    QTestState *q = qtest_init(MACHINE);

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        g_assert_cmphex(rd(q, t[i].addr), ==, t[i].val);
    }
    /* and every register of the sheet */
    g_assert_cmpint(ARRAY_SIZE(regs), ==, 1115);
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        uint32_t got = rd(q, DSS + regs[i].off);

        if (got != regs[i].reset) {
            g_test_message("%s", regs[i].name);
        }
        g_assert_cmphex(got, ==, regs[i].reset);
    }
    qtest_quit(q);
}

/* registers whose write does more than store: tested by their own cases */
static bool is_special(uint32_t off)
{
    uint32_t rg = off & ~0xffffu, r = off & 0xffff;

    if (rg == 0 || rg == 0x10000 || rg == 0x100000 || rg == 0x110000) {
        if (r >= IRQ_RAW && r <= VP_IRQST(3)) {
            return true;
        }
        if (rg == 0 && (r == 0x08 || r == 0x20 || r == 0x9c || r == 0xa0 ||
                        r == 0xf0 || r == 0xf4)) {
            return true;
        }
    }
    if (rg >= 0x80000 && rg <= 0xe0000 && !(rg & 0x10000) && r == 4) {
        return true;                            /* VP_CONTROL */
    }
    if (rg == 0x20000 || rg == 0x30000 || rg == 0x50000 || rg == 0x60000) {
        return r == BUF_STATUS || r == DMA_BUFSIZE || r == PIPE_GO;
    }
    return rg == 0xf0000 && r == BUF_STATUS;
}

/* every other register: all ones, then zero, against its fields' access */
static void test_write_readback(void)
{
    QTestState *q = qtest_init(MACHINE);
    int n = 0;

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const DssReg *r = &regs[i];
        uint32_t want;

        if (is_special(r->off)) {
            continue;
        }
        wr(q, DSS + r->off, 0xffffffff);
        want = ((r->reset | r->rw) & ~r->w1tc) | r->w1ts;
        if (rd(q, DSS + r->off) != (want & ~r->raz)) {
            g_test_message("%s: ones", r->name);
        }
        g_assert_cmphex(rd(q, DSS + r->off), ==, want & ~r->raz);
        wr(q, DSS + r->off, 0);
        want &= ~r->rw | r->w1ts;
        if (rd(q, DSS + r->off) != (want & ~r->raz)) {
            g_test_message("%s: zero", r->name);
        }
        g_assert_cmphex(rd(q, DSS + r->off), ==, want & ~r->raz);
        n++;
    }
    g_assert_cmpint(n, >, 900);

    /* hand-picked: a R/W register keeps, a read-only one does not */
    wr(q, OVR1 + 0x008, 0x00ff00ff);
    g_assert_cmphex(rd(q, OVR1 + 0x008), ==, 0x00ff00ff);
    wr(q, VIDL1 + 0x1fc, 0x80);
    g_assert_cmphex(rd(q, VIDL1 + 0x1fc), ==, 0x80);
    wr(q, REVISION, 0);
    g_assert_cmphex(rd(q, REVISION), ==, 0x64003201);
    wr(q, REVISION, 0xffffffff);
    g_assert_cmphex(rd(q, REVISION), ==, 0x64003201);
    wr(q, SYSSTATUS, 0);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x21f);

    /*
     * the GO bits of a stopped port and of a pipe stay 1, a write of 0
     * leaves them; the write-back's reads 0
     */
    wr(q, VP_CONTROL(0), 0x60);
    g_assert_cmphex(rd(q, VP_CONTROL(0)), ==, 0x60);
    wr(q, VP_CONTROL(0), 0x40);
    g_assert_cmphex(rd(q, VP_CONTROL(0)), ==, 0x60);
    wr(q, VID1_PIPE_GO, 1);
    g_assert_cmphex(rd(q, VID1_PIPE_GO), ==, 1);
    wr(q, VID1_PIPE_GO, 0);
    g_assert_cmphex(rd(q, VID1_PIPE_GO), ==, 1);
    wr(q, OUTPUT_ENABLE, 0xf0000);
    g_assert_cmphex(rd(q, OUTPUT_ENABLE), ==, 0xf0000);
    wr(q, OUTPUT_ENABLE, 0);
    g_assert_cmphex(rd(q, OUTPUT_ENABLE), ==, 0xf0000);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x21f);
    wr(q, WB_ATTRIBUTES, 1u << 20 | 1u << 11);
    g_assert_cmphex(rd(q, WB_ATTRIBUTES), ==, 1u << 11);

    /* 8-, 16- and 64-bit accesses act on the bytes they cover */
    wr(q, OVR1 + 0x008, 0x11223344);
    qtest_writeb(q, OVR1 + 0x009, 0xaa);
    g_assert_cmphex(rd(q, OVR1 + 0x008), ==, 0x1122aa44);
    qtest_writew(q, OVR1 + 0x00a, 0xbbcc);
    g_assert_cmphex(rd(q, OVR1 + 0x008), ==, 0xbbccaa44);
    g_assert_cmphex(qtest_readb(q, OVR1 + 0x00b), ==, 0xbb);
    g_assert_cmphex(qtest_readw(q, REVISION + 2), ==, 0x6400);
    qtest_writeq(q, OVR1 + 0x008, 0x0000000500000007ULL);
    g_assert_cmphex(qtest_readq(q, OVR1 + 0x008), ==, 0x0000000500000007ULL);
    /* an offset with no register, in a region and between regions */
    wr(q, DSS + 0x000, 0xffffffff);
    g_assert_cmphex(rd(q, DSS + 0x000), ==, 0);
    wr(q, DSS + 0x40000, 0xffffffff);
    g_assert_cmphex(rd(q, DSS + 0x40000), ==, 0);
    qtest_quit(q);
}

static void assert_lines(QTestState *q, unsigned func)
{
    for (int spi = SPI_FUNC(0); spi <= SPI_LAST; spi++) {
        int h = spi - SPI_FUNC(0);
        bool want = h < 4 && (func & (1u << h));

        g_assert_cmpint(qtest_get_irq(q, spi), ==, want);
    }
}

/* first level: RAW, STATUS, ENABLE_SET/CLR and each host's line */
static void test_irq_first_level(void)
{
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);
    for (int h = 0; h < 4; h++) {
        uint64_t c = common[h];

        /* RAW is set by a 1 though not enabled; a 0 clears nothing */
        wr(q, c + IRQ_RAW, 0xffffffff);
        g_assert_cmphex(rd(q, c + IRQ_RAW), ==, IRQ_ALL);
        wr(q, c + IRQ_RAW, 0);
        g_assert_cmphex(rd(q, c + IRQ_RAW), ==, IRQ_ALL);
        g_assert_cmphex(rd(q, c + IRQSTATUS), ==, 0);
        assert_lines(q, 0);
        /* one enable, seen through SET and CLR */
        wr(q, c + IRQEN_SET, 0x4001);
        wr(q, c + IRQEN_SET, 0x10);
        g_assert_cmphex(rd(q, c + IRQEN_SET), ==, 0x4011);
        g_assert_cmphex(rd(q, c + IRQEN_CLR), ==, 0x4011);
        g_assert_cmphex(rd(q, c + IRQSTATUS), ==, 0x4011);
        assert_lines(q, 1u << h);
        /* the other hosts are untouched */
        for (int o = h + 1; o < 4; o++) {
            g_assert_cmphex(rd(q, common[o] + IRQ_RAW), ==, 0);
            g_assert_cmphex(rd(q, common[o] + IRQEN_SET), ==, 0);
        }
        /* STATUS W1C clears RAW, of a disabled bit too */
        wr(q, c + IRQSTATUS, 0x4003);
        g_assert_cmphex(rd(q, c + IRQ_RAW), ==, IRQ_ALL & ~0x4003);
        g_assert_cmphex(rd(q, c + IRQSTATUS), ==, 0x10);
        assert_lines(q, 1u << h);
        /* CLR disables; the line drops with no status left */
        wr(q, c + IRQEN_CLR, 0x10);
        g_assert_cmphex(rd(q, c + IRQEN_SET), ==, 0x4001);
        g_assert_cmphex(rd(q, c + IRQSTATUS), ==, 0);
        assert_lines(q, 0);
        wr(q, c + IRQEN_SET, 0xffffffff);
        g_assert_cmphex(rd(q, c + IRQEN_CLR), ==, IRQ_ALL);
        assert_lines(q, 1u << h);
        /* EOI: write-only, changes nothing (level lines) */
        wr(q, c + 0x80, 1);
        g_assert_cmphex(rd(q, c + 0x80), ==, 0);
        assert_lines(q, 1u << h);
        wr(q, c + IRQSTATUS, 0xffffffff);
        g_assert_cmphex(rd(q, c + IRQ_RAW), ==, 0);
        assert_lines(q, 0);
        wr(q, c + IRQEN_CLR, 0xffffffff);
        g_assert_cmphex(rd(q, c + IRQEN_SET), ==, 0);
    }
    qtest_quit(q);
}

/* video port enable, idle status, FRAMEDONE through both levels */
static void test_vp_framedone(void)
{
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);
    for (int v = 0; v < 4; v++) {
        uint32_t bit = 1u << v;

        /* host M takes FRAMEDONE, host S0 only sees the second level */
        wr(q, common[0] + VP_IRQEN(v), EV_FRAMEDONE);
        wr(q, common[0] + IRQEN_SET, bit);
        wr(q, common[1] + IRQEN_SET, bit);
        wr(q, VP_CONTROL(v), 0x41);
        g_assert_cmphex(rd(q, VP_CONTROL(v)), ==, 0x41);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x1f);
        for (int h = 0; h < 4; h++) {
            g_assert_cmphex(rd(q, common[h] + VP_IRQST(v)), ==, 0);
        }
        assert_lines(q, 0);

        /* disabled: the frame is finished first, then FRAMEDONE */
        qtest_clock_step(q, MIN_FRAME_NS / 2);
        wr(q, VP_CONTROL(v), 0x40);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x1f);
        g_assert_cmphex(rd(q, common[0] + VP_IRQST(v)), ==, 0);
        qtest_clock_step(q, MIN_FRAME_NS / 2 - 1);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x1f);
        assert_lines(q, 0);
        qtest_clock_step(q, 1);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x21f);
        for (int h = 0; h < 4; h++) {
            g_assert_cmphex(rd(q, common[h] + VP_IRQST(v)), ==,
                            EV_FRAMEDONE | EV_VSYNC);
        }
        g_assert_cmphex(rd(q, common[0] + IRQ_RAW), ==, bit);
        g_assert_cmphex(rd(q, common[0] + IRQSTATUS), ==, bit);
        g_assert_cmphex(rd(q, common[1] + IRQ_RAW), ==, 0);
        assert_lines(q, 1);
        /* the second level's W1C leaves the first level's bit */
        wr(q, common[0] + VP_IRQST(v), 0);
        g_assert_cmphex(rd(q, common[0] + VP_IRQST(v)), ==, 3);
        wr(q, common[0] + VP_IRQST(v), 3);
        g_assert_cmphex(rd(q, common[0] + VP_IRQST(v)), ==, 0);
        g_assert_cmphex(rd(q, common[1] + VP_IRQST(v)), ==, 3);
        g_assert_cmphex(rd(q, common[0] + IRQ_RAW), ==, bit);
        assert_lines(q, 1);
        wr(q, common[0] + IRQSTATUS, bit);
        assert_lines(q, 0);
        /* stopped: no more frames, writing the disabled value is no event */
        wr(q, VP_CONTROL(v), 0x40);
        qtest_clock_step(q, 10 * MIN_FRAME_NS);
        g_assert_cmphex(rd(q, common[0] + VP_IRQST(v)), ==, 0);
        for (int h = 0; h < 4; h++) {
            wr(q, common[h] + VP_IRQST(v), 0xffffffff);
            wr(q, common[h] + IRQEN_CLR, bit);
        }
        wr(q, common[0] + VP_IRQEN(v), 0);

        /* re-enabled before the frame end: no FRAMEDONE */
        wr(q, VP_CONTROL(v), 0x41);
        wr(q, VP_CONTROL(v), 0x40);
        wr(q, VP_CONTROL(v), 0x41);
        qtest_clock_step(q, MIN_FRAME_NS);
        g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==, EV_VSYNC);
        wr(q, VP_CONTROL(v), 0x40);
        qtest_clock_step(q, MIN_FRAME_NS);
        g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==,
                        EV_VSYNC | EV_FRAMEDONE);
        for (int h = 0; h < 4; h++) {
            wr(q, common[h] + VP_IRQST(v), 0xffffffff);
        }

        /* DISPC_GLOBAL_OUTPUT_ENABLE enables too: either bit is enough */
        wr(q, common[3] + VP_IRQEN(v), EV_FRAMEDONE);
        wr(q, common[3] + IRQEN_SET, bit);
        wr(q, OUTPUT_ENABLE, bit);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x1f);
        wr(q, VP_CONTROL(v), 0x41);
        wr(q, OUTPUT_ENABLE, 0);
        qtest_clock_step(q, 2 * MIN_FRAME_NS);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x1f);
        g_assert_cmphex(rd(q, common[3] + VP_IRQST(v)), ==, EV_VSYNC);
        wr(q, OUTPUT_ENABLE, bit);
        wr(q, VP_CONTROL(v), 0x40);
        qtest_clock_step(q, 2 * MIN_FRAME_NS);
        g_assert_cmphex(rd(q, common[3] + VP_IRQST(v)), ==, EV_VSYNC);
        assert_lines(q, 0);
        wr(q, OUTPUT_ENABLE, 0);
        qtest_clock_step(q, MIN_FRAME_NS);
        g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x21f);
        g_assert_cmphex(rd(q, common[3] + VP_IRQST(v)), ==,
                        EV_VSYNC | EV_FRAMEDONE);
        assert_lines(q, 1u << 3);
        wr(q, common[3] + IRQSTATUS, bit);
        assert_lines(q, 0);
        wr(q, common[3] + IRQEN_CLR, bit);
        wr(q, common[3] + VP_IRQEN(v), 0);
        for (int h = 0; h < 4; h++) {
            wr(q, common[h] + VP_IRQST(v), 0xffffffff);
        }
        /* not enabled at the second level: no first-level bit */
        wr(q, VP_CONTROL(v), 0x41);
        wr(q, VP_CONTROL(v), 0x40);
        qtest_clock_step(q, MIN_FRAME_NS);
        for (int h = 0; h < 4; h++) {
            g_assert_cmphex(rd(q, common[h] + VP_IRQST(v)), ==,
                            EV_VSYNC | EV_FRAMEDONE);
            g_assert_cmphex(rd(q, common[h] + IRQ_RAW), ==, 0);
            wr(q, common[h] + VP_IRQST(v), 0xffffffff);
        }
    }
    /* idle only with every port stopped */
    wr(q, VP_CONTROL(0), 0x41);
    wr(q, VP_CONTROL(2), 0x41);
    wr(q, VP_CONTROL(0), 0x40);
    qtest_clock_step(q, MIN_FRAME_NS);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x1f);
    wr(q, VP_CONTROL(2), 0x40);
    qtest_clock_step(q, MIN_FRAME_NS);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x21f);
    /* VP_IRQENABLE keeps its fields */
    wr(q, common[2] + VP_IRQEN(1), 0xffffffff);
    g_assert_cmphex(rd(q, common[2] + VP_IRQEN(1)), ==, 0x1ffff);
    qtest_quit(q);
}

/*
 * VP1 at 100x100 with blanking to 150 x 150 pixel clocks: 22500 at the
 * model's 148.5 MHz is 151515 ns
 */
#define T_PPL           100
#define T_LPP           100
#define FRAME_NS        151515ULL

static void set_timings(QTestState *q, int v, unsigned lpp)
{
    wr(q, VP_SIZE(v), (lpp - 1) << 16 | (T_PPL - 1));
    /* HSW 10, HFP 10, HBP 30 */
    wr(q, VP_TIMING_H(v), 29u << 20 | 9u << 8 | 9u);
    /* VSW 5, VFP 10, VBP 35 */
    wr(q, VP_TIMING_V(v), 35u << 20 | 10u << 8 | 4u);
}

static void clear_vp(QTestState *q, int v)
{
    for (int h = 0; h < 4; h++) {
        wr(q, common[h] + VP_IRQST(v), 0xffffffff);
        wr(q, common[h] + IRQSTATUS, 0xffffffff);
    }
}

/* frames: VSYNC each frame end from the timings, its interrupt path */
static void test_frames(void)
{
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);
    for (int v = 0; v < 4; v++) {
        set_timings(q, v, T_LPP);
        wr(q, common[2] + VP_IRQEN(v), EV_VSYNC);
        wr(q, common[2] + IRQEN_SET, 1u << v);
        wr(q, VP_CONTROL(v), 0x41);
        for (int f = 0; f < 3; f++) {
            qtest_clock_step(q, FRAME_NS - 1);
            g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==, 0);
            assert_lines(q, 0);
            qtest_clock_step(q, 1);
            g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==, EV_VSYNC);
            g_assert_cmphex(rd(q, common[2] + IRQSTATUS), ==, 1u << v);
            assert_lines(q, 1u << 2);
            clear_vp(q, v);
            assert_lines(q, 0);
        }
        /* the timings are shadowed: a new LPP waits for GO */
        set_timings(q, v, 250);     /* 300 lines: 2 frames long */
        qtest_clock_step(q, FRAME_NS);
        g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==, EV_VSYNC);
        clear_vp(q, v);
        wr(q, VP_CONTROL(v), 0x61);
        g_assert_cmphex(rd(q, VP_CONTROL(v)), ==, 0x61);
        qtest_clock_step(q, FRAME_NS);
        g_assert_cmphex(rd(q, VP_CONTROL(v)), ==, 0x41);
        g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==,
                        EV_VSYNC | EV_VPSYNC);
        clear_vp(q, v);
        /* the next frame is 300 lines: 2 x 151515 ns */
        qtest_clock_step(q, 2 * FRAME_NS - 1);
        g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==, 0);
        qtest_clock_step(q, 1);
        g_assert_cmphex(rd(q, common[2] + VP_IRQST(v)), ==, EV_VSYNC);
        clear_vp(q, v);
        wr(q, VP_CONTROL(v), 0x40);
        qtest_clock_step(q, 2 * FRAME_NS);
        clear_vp(q, v);
        wr(q, common[2] + IRQEN_CLR, 1u << v);
    }

    /* interlaced, even field first: VSYNC, then VSYNC_ODD, by turns */
    set_timings(q, 0, T_LPP);
    wr(q, VP_CONFIG(0), 1u << 22);
    wr(q, VP_CONTROL(0), 0x41);
    for (int f = 0; f < 4; f++) {
        qtest_clock_step(q, FRAME_NS);
        g_assert_cmphex(rd(q, DSS + VP_IRQST(0)), ==,
                        f & 1 ? EV_VSYNC_ODD : EV_VSYNC);
        clear_vp(q, 0);
    }
    wr(q, VP_CONTROL(0), 0x40);
    qtest_clock_step(q, FRAME_NS);
    clear_vp(q, 0);
    /* odd field first */
    wr(q, VP_CONFIG(0), 3u << 22);
    wr(q, VP_CONTROL(0), 0x41);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, DSS + VP_IRQST(0)), ==, EV_VSYNC_ODD);
    clear_vp(q, 0);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, DSS + VP_IRQST(0)), ==, EV_VSYNC);
    qtest_quit(q);
}

/*
 * interlaced, DELTA_LPP: the odd field 151 lines (22650 pixel clocks,
 * 152525 ns) or 149 lines (22350, 150505 ns); the even field 150
 */
#define ODD_PLUS_NS     152525ULL
#define ODD_MINUS_NS    150505ULL

static void test_fields(void)
{
    QTestState *q = qtest_init(MACHINE);
    uint64_t st = DSS + VP_IRQST(2);

    set_timings(q, 2, T_LPP);
    wr(q, VP_SIZE(2), (T_LPP - 1) << 16 | 1u << 14 | (T_PPL - 1));
    g_assert_cmphex(rd(q, VP_SIZE(2)),
                    ==, (T_LPP - 1) << 16 | 1u << 14 | (T_PPL - 1));
    wr(q, VP_CONFIG(2), 1u << 22);          /* even field first */
    wr(q, VP_CONTROL(2), 0x41);
    qtest_clock_step(q, FRAME_NS - 1);
    g_assert_cmphex(rd(q, st), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, st), ==, EV_VSYNC);
    clear_vp(q, 2);
    qtest_clock_step(q, ODD_PLUS_NS - 1);
    g_assert_cmphex(rd(q, st), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, st), ==, EV_VSYNC_ODD);
    clear_vp(q, 2);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, st), ==, EV_VSYNC);
    clear_vp(q, 2);

    /* one line less, taken at the GO, at the end of this odd field */
    wr(q, VP_SIZE(2), (T_LPP - 1) << 16 | 2u << 14 | (T_PPL - 1));
    wr(q, VP_CONTROL(2), 0x61);
    qtest_clock_step(q, ODD_PLUS_NS);
    g_assert_cmphex(rd(q, st), ==, EV_VSYNC_ODD | EV_VPSYNC);
    clear_vp(q, 2);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, st), ==, EV_VSYNC);
    clear_vp(q, 2);
    qtest_clock_step(q, ODD_MINUS_NS - 1);
    g_assert_cmphex(rd(q, st), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, st), ==, EV_VSYNC_ODD);
    clear_vp(q, 2);
    wr(q, VP_CONTROL(2), 0x40);
    qtest_clock_step(q, FRAME_NS);
    clear_vp(q, 2);

    /* progressive: DELTA_LPP changes nothing */
    wr(q, VP_CONFIG(2), 0);
    wr(q, VP_CONTROL(2), 0x41);
    for (int f = 0; f < 2; f++) {
        qtest_clock_step(q, FRAME_NS - 1);
        g_assert_cmphex(rd(q, st), ==, 0);
        qtest_clock_step(q, 1);
        g_assert_cmphex(rd(q, st), ==, EV_VSYNC);
        clear_vp(q, 2);
    }
    qtest_quit(q);
}

/* GO: held until the frame end, VPSYNC, global VP_GO, a stopped port */
static void test_go(void)
{
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);
    set_timings(q, 1, T_LPP);
    wr(q, common[1] + VP_IRQEN(1), EV_VPSYNC);
    wr(q, common[1] + IRQEN_SET, 2);

    /* stopped: GO stays until the first frame end after enable */
    wr(q, VP_CONTROL(1), 0x60);
    qtest_clock_step(q, 10 * FRAME_NS);
    g_assert_cmphex(rd(q, VP_CONTROL(1)), ==, 0x60);
    g_assert_cmphex(rd(q, common[1] + VP_IRQST(1)), ==, 0);
    wr(q, VP_CONTROL(1), 0x61);
    qtest_clock_step(q, FRAME_NS - 1);
    g_assert_cmphex(rd(q, VP_CONTROL(1)), ==, 0x61);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, VP_CONTROL(1)), ==, 0x41);
    g_assert_cmphex(rd(q, common[1] + VP_IRQST(1)), ==,
                    EV_VSYNC | EV_VPSYNC);
    assert_lines(q, 1u << 1);
    clear_vp(q, 1);
    assert_lines(q, 0);

    /* no GO: no VPSYNC */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, common[1] + VP_IRQST(1)), ==, EV_VSYNC);
    clear_vp(q, 1);

    /* the global VP_GO bit of the port: the same, both clear */
    wr(q, OUTPUT_ENABLE, 2u << 16);
    g_assert_cmphex(rd(q, OUTPUT_ENABLE), ==, 2u << 16);
    qtest_clock_step(q, FRAME_NS / 2);
    wr(q, VP_CONTROL(1), 0x61);
    qtest_clock_step(q, FRAME_NS - FRAME_NS / 2);
    g_assert_cmphex(rd(q, OUTPUT_ENABLE), ==, 0);
    g_assert_cmphex(rd(q, VP_CONTROL(1)), ==, 0x41);
    g_assert_cmphex(rd(q, common[1] + VP_IRQST(1)), ==,
                    EV_VSYNC | EV_VPSYNC);
    clear_vp(q, 1);
    /* another port's VP_GO stays: VP3 is stopped */
    wr(q, OUTPUT_ENABLE, 4u << 16);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, OUTPUT_ENABLE), ==, 4u << 16);
    qtest_quit(q);
}

/* the programmed line: once a frame, or at its multiples in modulo mode */
static void test_line(void)
{
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);
    set_timings(q, 3, T_LPP);           /* 150 lines of 1010.1 ns */
    wr(q, VP_LINE(3), 50);
    wr(q, common[0] + VP_IRQEN(3), EV_LINE);
    wr(q, common[0] + IRQEN_SET, 8);
    wr(q, VP_CONTROL(3), 0x41);
    for (int f = 0; f < 2; f++) {
        qtest_clock_step(q, FRAME_NS * 50 / 150 - 1);
        g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, 0);
        qtest_clock_step(q, 1);
        g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, EV_LINE);
        assert_lines(q, 1);
        clear_vp(q, 3);
        qtest_clock_step(q, FRAME_NS - FRAME_NS * 50 / 150 - 1);
        g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, 0);
        qtest_clock_step(q, 1);
        g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, EV_VSYNC);
        clear_vp(q, 3);
    }
    /* modulo: lines 50 and 100 */
    wr(q, VP_CONTROL(3), 0x43);
    for (int l = 50; l < 150; l += 50) {
        qtest_clock_step(q, FRAME_NS * l / 150 - FRAME_NS * (l - 50) / 150);
        g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, EV_LINE);
        clear_vp(q, 3);
    }
    qtest_clock_step(q, FRAME_NS - FRAME_NS * 100 / 150);
    g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, EV_VSYNC);
    clear_vp(q, 3);
    /* a line past the frame, and line 0 (the reset): none */
    wr(q, VP_LINE(3), 150);
    wr(q, VP_CONTROL(3), 0x41);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, EV_VSYNC);
    clear_vp(q, 3);
    wr(q, VP_LINE(3), 0);
    wr(q, VP_CONTROL(3), 0x43);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, DSS + VP_IRQST(3)), ==, EV_VSYNC);
    qtest_quit(q);
}

/* the pipes on the port's overlay: VIDENDWINDOW and PIPE_GO */
static void test_pipes(void)
{
    static const uint64_t pipe[4] = { VID1, VIDL1, VID2, VIDL2 };
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);
    set_timings(q, 0, T_LPP);
    /* VP1's overlay: layer 0 VID2 (2), layer 3 VIDL1 (1) */
    wr(q, OVR_ATTR(0, 0), 2u << 1 | 1);
    wr(q, OVR_ATTR(0, 3), 1u << 1 | 1);
    wr(q, OVR_ATTR(0, 4), 3u << 1);     /* VIDL2: layer not enabled */
    for (int p = 0; p < 4; p++) {
        wr(q, pipe[p] + 0x20, 1);
        wr(q, common[0] + VID_IRQEN(p), 2);
        wr(q, pipe[p] + PIPE_GO, 1);
    }
    wr(q, common[0] + IRQEN_SET, 0xf0);
    wr(q, VP_CONTROL(0), 0x41);
    qtest_clock_step(q, FRAME_NS);
    for (int p = 0; p < 4; p++) {
        bool on = p == 1 || p == 2;

        g_assert_cmphex(rd(q, DSS + VID_IRQST(p)), ==, on ? 2 : 0);
        /* GOBITMODE 0: a pipe's GO waits for the port's GO */
        g_assert_cmphex(rd(q, pipe[p] + PIPE_GO), ==, 1);
    }
    g_assert_cmphex(rd(q, DSS + IRQ_RAW), ==, 0x60);
    assert_lines(q, 1);
    for (int p = 0; p < 4; p++) {
        wr(q, DSS + VID_IRQST(p), 0x1f);
    }
    wr(q, DSS + IRQSTATUS, 0xff);
    assert_lines(q, 0);
    /* a disabled pipe: no event */
    wr(q, VID2 + 0x20, 0);
    wr(q, VP_CONTROL(0), 0x61);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rd(q, DSS + VID_IRQST(2)), ==, 0);
    g_assert_cmphex(rd(q, DSS + VID_IRQST(1)), ==, 2);
    for (int p = 0; p < 4; p++) {
        bool on = p == 1 || p == 2;

        g_assert_cmphex(rd(q, pipe[p] + PIPE_GO), ==, on ? 0 : 1);
    }
    /* GOBITMODE 1: a pipe's GO at every frame end of its port */
    clear_vp(q, 0);
    wr(q, GOBITMODE, 1);
    g_assert_cmphex(rd(q, GOBITMODE), ==, 1);
    wr(q, VIDL1 + PIPE_GO, 1);
    qtest_clock_step(q, FRAME_NS - 1);
    g_assert_cmphex(rd(q, VIDL1 + PIPE_GO), ==, 1);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, VIDL1 + PIPE_GO), ==, 0);
    g_assert_cmphex(rd(q, VID1 + PIPE_GO), ==, 1);
    g_assert_cmphex(rd(q, DSS + VP_IRQST(0)) & EV_VPSYNC, ==, 0);
    qtest_quit(q);
}

/* hosts 0 and 1: MAIN2MCU_LVL_INTRTR0 and the MAIN R5Fs */
static void test_irq_routes(void)
{
    for (int h = 0; h < 2; h++) {
        QTestState *q = qtest_init(MACHINE ",r5f=all");

        qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
        wr(q, common[h] + IRQEN_SET, 1);
        g_assert_false(qtest_get_irq(q, 52 + h));
        wr(q, common[h] + IRQ_RAW, 1);
        g_assert_true(qtest_get_irq(q, 52 + h));
        g_assert_false(qtest_get_irq(q, 53 - h));
        wr(q, common[h] + IRQSTATUS, 1);
        g_assert_false(qtest_get_irq(q, 52 + h));
        qtest_quit(q);

        /* MAIN2MCU_LVL IN 226 + h to output 0: MCU R5F VIM input 160 */
        q = qtest_init(MACHINE ",r5f=all");
        qtest_irq_intercept_in(q, "/machine/soc/mcu-r5f0-vim");
        wr(q, 0x00a10004, (226 + h) | (1u << 16));
        wr(q, common[h] + IRQEN_SET, 1);
        g_assert_false(qtest_get_irq(q, 160));
        wr(q, common[h] + IRQ_RAW, 1);
        g_assert_true(qtest_get_irq(q, 160));
        wr(q, common[h] + IRQSTATUS, 1);
        g_assert_false(qtest_get_irq(q, 160));
        qtest_quit(q);
    }
}

static void test_threadsize(void)
{
    QTestState *q = qtest_init(MACHINE);
    uint32_t all = 4 | 3 << 5 | 2 << 10 | 1 << 15 | 5 << 20;

    /* every port off: taken at once */
    wr(q, THREADSIZE, all);
    g_assert_cmphex(rd(q, THREADSIZE), ==, all);
    g_assert_cmphex(rd(q, THREADSTATUS), ==, all);
    wr(q, THREADSTATUS, 0);
    g_assert_cmphex(rd(q, THREADSTATUS), ==, all);
    /* VP2 sends frames: its thread takes the value at the frame end */
    wr(q, VP_CONTROL(1), 0x41);
    wr(q, THREADSIZE, 0x01ffffff);
    g_assert_cmphex(rd(q, THREADSTATUS), ==,
                    (0x01ffffff & ~(0x1fu << 5)) | 3 << 5);
    qtest_clock_step(q, MIN_FRAME_NS - 1);
    g_assert_cmphex(rd(q, THREADSTATUS), ==,
                    (0x01ffffff & ~(0x1fu << 5)) | 3 << 5);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, THREADSTATUS), ==, 0x01ffffff);
    /* disabled: until its last frame ends */
    wr(q, VP_CONTROL(1), 0x40);
    wr(q, THREADSIZE, all);
    g_assert_cmphex(rd(q, THREADSTATUS), ==,
                    (all & ~(0x1fu << 5)) | 0x1f << 5);
    qtest_clock_step(q, MIN_FRAME_NS);
    g_assert_cmphex(rd(q, THREADSTATUS), ==, all);
    qtest_quit(q);
}

static void test_buffer_size(void)
{
    static const uint64_t pipe[4] = { VID1, VIDL1, VID2, VIDL2 };
    QTestState *q = qtest_init(MACHINE);

    /* not shared: 64 KiB (1000h) for each GLOBAL_BUFFER field naming it */
    wr(q, GLOBAL_BUFFER, 0 | 0 << 3 | 2 << 6 | 2 << 9 | 2 << 12);
    g_assert_cmphex(rd(q, VID1 + BUF_STATUS), ==, 0x2000);
    g_assert_cmphex(rd(q, VIDL1 + BUF_STATUS), ==, 0);
    g_assert_cmphex(rd(q, VID2 + BUF_STATUS), ==, 0x3000);
    g_assert_cmphex(rd(q, VIDL2 + BUF_STATUS), ==, 0);
    g_assert_cmphex(rd(q, WB + BUF_STATUS), ==, 0);
    /* DMA_BUFSIZE counts only with shared buffers */
    wr(q, VID1 + DMA_BUFSIZE, 8);
    g_assert_cmphex(rd(q, VID1 + BUF_STATUS), ==, 0x2000);
    wr(q, GLOBAL_BUFFER, 0x40004688);
    g_assert_cmphex(rd(q, GLOBAL_BUFFER), ==, 0x40004688);
    g_assert_cmphex(rd(q, VID1 + BUF_STATUS), ==, 0x2000);
    g_assert_cmphex(rd(q, VIDL1 + BUF_STATUS), ==, 0x1000);
    for (int i = 0; i < 4; i++) {
        wr(q, pipe[i] + DMA_BUFSIZE, 0x1f - i);
        g_assert_cmphex(rd(q, pipe[i] + DMA_BUFSIZE), ==, 0x1f - i);
        g_assert_cmphex(rd(q, pipe[i] + BUF_STATUS), ==, (0x1f - i) * 0x400);
        wr(q, pipe[i] + BUF_STATUS, 0);
        g_assert_cmphex(rd(q, pipe[i] + BUF_STATUS), ==, (0x1f - i) * 0x400);
    }
    g_assert_cmphex(rd(q, WB + BUF_STATUS), ==, 0x1000);
    qtest_quit(q);
}

static void dirty(QTestState *q)
{
    wr(q, OVR1 + 0x008, 0x123);
    wr(q, THREADSIZE, 0x21);
    wr(q, GLOBAL_BUFFER, 0x40000000);
    for (int h = 0; h < 4; h++) {
        wr(q, common[h] + VID_IRQEN(0), 0x1f);
        wr(q, common[h] + VP_IRQEN(0), 1);
        wr(q, common[h] + IRQEN_SET, 1);
    }
    wr(q, VP_CONTROL(0), 0x41);
    wr(q, VP_CONTROL(0), 0x40);
    qtest_clock_step(q, MIN_FRAME_NS);  /* FRAMEDONE */
    wr(q, VP_CONTROL(1), 0x41);
}

static void assert_at_reset(QTestState *q)
{
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        g_assert_cmphex(rd(q, DSS + regs[i].off), ==, regs[i].reset);
    }
    assert_lines(q, 0);
}

static void test_resets(void)
{
    QTestState *q = qtest_init(MACHINE);

    qtest_irq_intercept_in(q, GIC);

    /* SOFTRESET: everything back, reads 0, reset done at once */
    dirty(q);
    assert_lines(q, 0xf);
    wr(q, SYSCONFIG, 0x2);
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0x11);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0x21f);
    assert_at_reset(q);

    /* WARMRESET: the status goes, the configuration stays */
    dirty(q);
    assert_lines(q, 0xf);
    wr(q, SYSCONFIG, 0x20 | 0x10);
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0x10);
    assert_lines(q, 0);
    g_assert_cmphex(rd(q, OVR1 + 0x008), ==, 0x123);
    g_assert_cmphex(rd(q, THREADSIZE), ==, 0x21);
    g_assert_cmphex(rd(q, GLOBAL_BUFFER), ==, 0x40000000);
    g_assert_cmphex(rd(q, VP_CONTROL(1)), ==, 0x41);
    for (int h = 0; h < 4; h++) {
        g_assert_cmphex(rd(q, common[h] + IRQ_RAW), ==, 0);
        g_assert_cmphex(rd(q, common[h] + VP_IRQST(0)), ==, 0);
        g_assert_cmphex(rd(q, common[h] + VID_IRQEN(0)), ==, 0x1f);
        g_assert_cmphex(rd(q, common[h] + VP_IRQEN(0)), ==, 1);
        g_assert_cmphex(rd(q, common[h] + IRQEN_SET), ==, 1);
        g_assert_cmphex(rd(q, common[h] + VID_IRQST(0)), ==, 0);
    }

    /* the machine's reset */
    dirty(q);
    qtest_system_reset(q);
    assert_at_reset(q);
    qtest_quit(q);

    /* a MAIN-domain reset (SW_MAIN_POR): DSS0 is a MAIN block */
    q = qtest_init(MACHINE ",ctrlmmr-lock=off");
    qtest_irq_intercept_in(q, GIC);
    dirty(q);
    assert_lines(q, 0xf);
    wr(q, SW_MAIN_POR, 0x60000);
    qtest_clock_step(q, 1000);
    assert_at_reset(q);
    qtest_quit(q);
}

/* ---- the video ports' internal diagnostic (safety) regions ---- */

#define OVR_DEFCOLOR(v)     (DSS + 0x70000 + 0x20000 * (v) + 0x08)
#define OVR_DEFCOLOR2(v)    (DSS + 0x70000 + 0x20000 * (v) + 0x0c)
#define SAFE_ATTR(v, r)     (VP(v) + 0x70 + 4 * (r))
#define SAFE_CAPT(v, r)     (VP(v) + 0x90 + 4 * (r))
#define SAFE_POS(v, r)      (VP(v) + 0xb0 + 4 * (r))
#define SAFE_REF(v, r)      (VP(v) + 0xd0 + 4 * (r))
#define SAFE_SIZE(v, r)     (VP(v) + 0xf0 + 4 * (r))
#define SAFE_SEED(v)        (VP(v) + 0x110)
#define SAFE_EN             (1u << 0)
#define SAFE_DATACHECK      (1u << 1)
#define SAFE_SEEDSEL        (1u << 2)
#define SAFE_THRESHOLD(n)   ((n) << 3)
#define SAFE_SKIP_ODD       (2u << 11)
/* SAFETYREGION_IRQ bits 9-6 (regions 0-3), SAFETYREGION1_IRQ 16-13 */
#define EV_SAFETY(r)        (1u << ((r) < 4 ? 6 + (r) : 9 + (r)))
/* INTID 642-645 of TI's appendix: GIC SPI 610-613; ESM0 events 192-195 */
#define SPI_SAFETY(h)       (610 + (h))
#define ESM0_RAW(ev)        (0x00700400ULL + ((ev) / 32) * 0x20)

/* the background, ARGB 12 bits each (TI Linux tidss argb12121212) */
#define BG_A    0xfffull
#define BG_R    0xabcull
#define BG_G    0x123ull
#define BG_B    0xfedull
#define BG2_R   0x010ull
#define BG2_G   0xfffull
#define BG2_B   0x804ull

static void set_background(QTestState *q, int v, uint64_t r, uint64_t g,
                           uint64_t b)
{
    uint64_t c = BG_A << 36 | r << 24 | g << 12 | b;

    wr(q, OVR_DEFCOLOR(v), (uint32_t)c);
    wr(q, OVR_DEFCOLOR2(v), c >> 32);
}

/* the MISR's data word: {2'b0, R, G, B}, the 10 MSBs of each */
static uint32_t misr_data(uint64_t r, uint64_t g, uint64_t b)
{
    return (r >> 2) << 20 | (g >> 2) << 10 | (b >> 2);
}

/* TI's algorithm (TRM 12.6.3.12.2), pixel by pixel */
static uint32_t misr(uint32_t q, uint32_t data, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        uint32_t d = data ^ (q >> 1);

        if (q & 1) {
            d ^= 0xe0000200;
        }
        q = d;
    }
    return q;
}

static void set_region(QTestState *q, int v, int r, unsigned x, unsigned y,
                       unsigned w, unsigned h, uint32_t attr)
{
    wr(q, SAFE_POS(v, r), y << 16 | x);
    wr(q, SAFE_SIZE(v, r), (h - 1) << 16 | (w - 1));
    wr(q, SAFE_ATTR(v, r), attr);
}

static void assert_safety_lines(QTestState *q, unsigned hosts)
{
    for (int h = 0; h < 4; h++) {
        g_assert_cmpint(qtest_get_irq(q, SPI_SAFETY(h)), ==,
                        !!(hosts & (1u << h)));
        g_assert_false(qtest_get_irq(q, SPI_FUNC(h)));
    }
}

/*
 * One frame of VP1 (100 x 100 active, see set_timings()): its safety
 * events, in every host's VP_IRQSTATUS_0, none in DISPC_IRQSTATUS_RAW;
 * the safety line of each host enabling one of them; then clear.
 */
static void safety_frame(QTestState *q, uint32_t ev, uint32_t en0,
                         uint32_t en1)
{
    unsigned lines = (ev & en0 ? 1 : 0) | (ev & en1 ? 2 : 0);

    qtest_clock_step(q, FRAME_NS);
    for (int h = 0; h < 4; h++) {
        g_assert_cmphex(rd(q, common[h] + VP_IRQST(0)) & ~EV_VPSYNC, ==,
                        EV_VSYNC | ev);
        g_assert_cmphex(rd(q, common[h] + IRQ_RAW), ==, 0);
    }
    assert_safety_lines(q, lines);
    clear_vp(q, 0);
    assert_safety_lines(q, 0);
}

static void test_safety(void)
{
    QTestState *q = qtest_init(MACHINE);
    uint32_t d1 = misr_data(BG_R, BG_G, BG_B);
    uint32_t d2 = misr_data(BG2_R, BG2_G, BG2_B);
    uint32_t s0 = misr(0xffffffff, d1, 16 * 8);
    uint32_t s1 = misr(0x12345678, d1, 10 * 5);
    uint32_t s4 = misr(0xffffffff, d1, 100 * 100);
    uint32_t s5 = misr(0xffffffff, d1, 1);
    uint32_t en0 = EV_SAFETY(0) | EV_SAFETY(4), en1 = EV_SAFETY(5);

    g_assert_cmphex(s0, !=, 0);
    g_assert_cmphex(s5, !=, 0);
    qtest_irq_intercept_in(q, GIC);
    set_timings(q, 0, T_LPP);
    set_background(q, 0, BG_R, BG_G, BG_B);
    /* data check: a wrong reference (0) */
    set_region(q, 0, 0, 10, 20, 16, 8, SAFE_EN | SAFE_DATACHECK);
    /* past the right and bottom edges: 10 x 5 pixels; the port's seed */
    wr(q, SAFE_SEED(0), 0x12345678);
    wr(q, SAFE_REF(0, 1), s1);
    set_region(q, 0, 1, 90, 95, 20, 20,
               SAFE_EN | SAFE_DATACHECK | SAFE_SEEDSEL);
    /* wholly outside: no pixel, the signature is the seed */
    wr(q, SAFE_REF(0, 2), 0xffffffff);
    set_region(q, 0, 2, 200, 0, 4, 4, SAFE_EN | SAFE_DATACHECK);
    /* freeze frame, threshold 2; and data check skipping odd frames */
    set_region(q, 0, 4, 0, 0, 100, 100, SAFE_EN | SAFE_THRESHOLD(2));
    set_region(q, 0, 5, 0, 0, 1, 1,
               SAFE_EN | SAFE_DATACHECK | SAFE_SKIP_ODD);
    /* registers read back; nothing captured before the port runs */
    g_assert_cmphex(rd(q, SAFE_POS(0, 1)), ==, 95u << 16 | 90);
    g_assert_cmphex(rd(q, SAFE_SIZE(0, 4)), ==, 99u << 16 | 99);
    g_assert_cmphex(rd(q, SAFE_ATTR(0, 5)), ==, 0x1003);
    g_assert_cmphex(rd(q, SAFE_SEED(0)), ==, 0x12345678);
    wr(q, SAFE_CAPT(0, 0), 0xffffffff);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 0)), ==, 0);
    wr(q, common[0] + VP_IRQEN(0), en0);
    wr(q, common[1] + VP_IRQEN(0), en1);
    assert_safety_lines(q, 0);

    wr(q, VP_CONTROL(0), 0x41);
    /* frame 1: region 5 skips it, region 4 saves its first signature */
    safety_frame(q, EV_SAFETY(0), en0, en1);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 0)), ==, s0);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 1)), ==, s1);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 2)), ==, 0xffffffff);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 3)), ==, 0);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 4)), ==, s4);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 5)), ==, 0);
    /* ESM0 took host 0's line */
    g_assert_cmphex(qtest_readl(q, ESM0_RAW(192)) & 0xf, ==, 1);
    /* frames 2-4: region 5 on even frames, region 4 at 3 equal frames */
    safety_frame(q, EV_SAFETY(0) | EV_SAFETY(5), en0, en1);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 5)), ==, s5);
    safety_frame(q, EV_SAFETY(0), en0, en1);
    safety_frame(q, EV_SAFETY(0) | EV_SAFETY(4) | EV_SAFETY(5), en0, en1);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 4)), ==, s4);
    /* the count restarts after the event */
    safety_frame(q, EV_SAFETY(0), en0, en1);
    safety_frame(q, EV_SAFETY(0) | EV_SAFETY(5), en0, en1);

    /* shadow registers: a new background and region 0 off wait for GO */
    set_background(q, 0, BG2_R, BG2_G, BG2_B);
    wr(q, SAFE_ATTR(0, 0), 0);
    safety_frame(q, EV_SAFETY(0) | EV_SAFETY(4), en0, en1);   /* 7 */
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 0)), ==, s0);
    wr(q, VP_CONTROL(0), 0x61);
    /* frame 8 is checked as before, then GO takes the new values */
    safety_frame(q, EV_SAFETY(0) | EV_SAFETY(5), en0, en1);
    g_assert_cmphex(rd(q, VP_CONTROL(0)), ==, 0x41);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 0)), ==, 0);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 4)), ==, s4);
    /*
     * frame 9: the new colour; region 1's reference is the old colour's,
     * region 4's signature is new: no freeze
     */
    safety_frame(q, EV_SAFETY(1), en0, en1);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 0)), ==, 0);
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 4)), ==,
                    misr(0xffffffff, d2, 100 * 100));
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 1)), ==, misr(0x12345678, d2, 50));

    /* a layer on the overlay: pixels the model does not have */
    wr(q, OVR_ATTR(0, 0), 1);
    wr(q, VP_CONTROL(0), 0x61);
    safety_frame(q, EV_SAFETY(1) | EV_SAFETY(5), en0, en1);   /* 10 */
    for (int f = 0; f < 4; f++) {
        safety_frame(q, 0, en0, en1);
    }
    g_assert_cmphex(rd(q, SAFE_CAPT(0, 4)), ==,
                    misr(0xffffffff, d2, 100 * 100));
    qtest_quit(q);

    /* hosts 0 and 1 also reach the MAIN R5Fs' INTR_IN_54/55 */
    for (int h = 0; h < 2; h++) {
        q = qtest_init(MACHINE ",r5f=all");
        qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
        set_timings(q, 0, T_LPP);
        set_region(q, 0, 7, 0, 0, 2, 2, SAFE_EN | SAFE_DATACHECK);
        wr(q, common[h] + VP_IRQEN(0), EV_SAFETY(7));
        wr(q, VP_CONTROL(0), 0x41);
        qtest_clock_step(q, FRAME_NS);
        g_assert_true(qtest_get_irq(q, 54 + h));
        g_assert_false(qtest_get_irq(q, 55 - h));
        g_assert_false(qtest_get_irq(q, 52 + h));
        wr(q, common[h] + VP_IRQST(0), EV_SAFETY(7));
        g_assert_false(qtest_get_irq(q, 54 + h));
        qtest_quit(q);
    }
}

/* the registers are under -d unimp, naming DSS0: no pipeline behind them */
static void test_log(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-dss-XXXXXX", NULL);
    g_autofree char *log = g_build_filename(dir, "log", NULL);
    g_autofree char *txt = NULL;
    QTestState *q = qtest_initf(MACHINE " -d unimp -D %s", log);

    wr(q, OVR1 + 0x008, 0x5a);
    rd(q, DSS + 0x40000);
    qtest_quit(q);
    g_assert_true(g_file_get_contents(log, &txt, NULL, NULL));
    g_assert_nonnull(strstr(txt, "DSS0 write DSS_OVR1_DEFAULT_COLOR"));
    g_assert_nonnull(strstr(txt, "DSS0 read of 0x040000, no register"));
    unlink(log);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dss/reset-values", test_reset_values);
    qtest_add_func("/j784s4-dss/write-readback", test_write_readback);
    qtest_add_func("/j784s4-dss/irq-first-level", test_irq_first_level);
    qtest_add_func("/j784s4-dss/vp-framedone", test_vp_framedone);
    qtest_add_func("/j784s4-dss/frames", test_frames);
    qtest_add_func("/j784s4-dss/fields", test_fields);
    qtest_add_func("/j784s4-dss/go", test_go);
    qtest_add_func("/j784s4-dss/line", test_line);
    qtest_add_func("/j784s4-dss/pipes", test_pipes);
    qtest_add_func("/j784s4-dss/irq-routes", test_irq_routes);
    qtest_add_func("/j784s4-dss/threadsize", test_threadsize);
    qtest_add_func("/j784s4-dss/buffer-size", test_buffer_size);
    qtest_add_func("/j784s4-dss/resets", test_resets);
    qtest_add_func("/j784s4-dss/safety", test_safety);
    qtest_add_func("/j784s4-dss/log", test_log);
    return g_test_run();
}
