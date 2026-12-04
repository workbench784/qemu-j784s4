/*
 * QTests for the J784S4 DM timers' registers (ti-k3-dmtimer-v2): reset
 * values and access of every register on all 30 instances, the interrupt
 * registers, posted writes (TWPS) and the two software resets.
 *
 * Values: TI's J784S4_Registers_Public_20250808.xlsx sheet 241_TIMER0
 * (TIDR 50003900h, TIOCP_CFG 8h, the rest 0h; TTGR reads as FFFFFFFFh
 * every time; TSICR READ_MODE / READ_AFTER_IDLE access W;
 * TOCR/TOWR 24 bits) and TRM SPRUJ52E 12.9.3.3.12 (posted writes and
 * the writes they discard).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm"

#define TIDR                0x00
#define TIOCP_CFG           0x10
#define IRQ_EOI             0x20
#define IRQSTATUS_RAW       0x24
#define IRQSTATUS           0x28
#define IRQSTATUS_SET       0x2c
#define IRQSTATUS_CLR       0x30
#define IRQWAKEEN           0x34
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TTGR                0x44
#define TWPS                0x48
#define TMAR                0x4c
#define TCAR1               0x50
#define TSICR               0x54
#define TCAR2               0x58
#define TPIR                0x5c
#define TNIR                0x60
#define TCVR                0x64
#define TOCR                0x68
#define TOWR                0x6c

#define US                  1000

static uint64_t timer_base(int i)
{
    /* main_timer0-19 at 0x02400000 + n 64 KiB, mcu_timer0-9 0x40400000 */
    return i < 20 ? 0x02400000ULL + 0x10000ULL * i
                  : 0x40400000ULL + 0x10000ULL * (i - 20);
}

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

static const struct {
    uint32_t off;
    uint32_t reset;
} reset_regs[] = {
    { TIDR, 0x50003900 }, { TIOCP_CFG, 0x8 }, { IRQ_EOI, 0 },
    { IRQSTATUS_RAW, 0 }, { IRQSTATUS, 0 }, { IRQSTATUS_SET, 0 },
    { IRQSTATUS_CLR, 0 }, { IRQWAKEEN, 0 }, { TCLR, 0 }, { TCRR, 0 },
    { TLDR, 0 }, { TTGR, 0xffffffff }, { TWPS, 0 }, { TMAR, 0 },
    { TCAR1, 0 }, { TSICR, 0 }, { TCAR2, 0 }, { TPIR, 0 }, { TNIR, 0 },
    { TCVR, 0 }, { TOCR, 0 }, { TOWR, 0 },
};

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < 30; i++) {
        for (int r = 0; r < ARRAY_SIZE(reset_regs); r++) {
            g_assert_cmphex(rd(qts, timer_base(i), reset_regs[r].off), ==,
                            reset_regs[r].reset);
        }
    }
    qtest_quit(qts);
}

/* Write all ones (or a pattern), read back the sheet's writable bits. */
static void test_access(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < 30; i++) {
        uint64_t b = timer_base(i);

        /* read-only: TIDR, TWPS, TCAR1/2 */
        wr(qts, b, TIDR, 0);
        wr(qts, b, TWPS, 0x3ff);
        wr(qts, b, TCAR1, 0x1234);
        wr(qts, b, TCAR2, 0x1234);
        g_assert_cmphex(rd(qts, b, TIDR), ==, 0x50003900);
        g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
        g_assert_cmphex(rd(qts, b, TCAR1), ==, 0);
        g_assert_cmphex(rd(qts, b, TCAR2), ==, 0);
        /* TIOCP_CFG 3:1 R/W (bit 0 SOFTRESET left alone) */
        wr(qts, b, TIOCP_CFG, 0xfffffffe);
        g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, 0xe);
        wr(qts, b, TIOCP_CFG, 0x8);
        wr(qts, b, IRQ_EOI, 0xffffffff);
        g_assert_cmphex(rd(qts, b, IRQ_EOI), ==, 0x1);
        wr(qts, b, IRQWAKEEN, 0xffffffff);
        g_assert_cmphex(rd(qts, b, IRQWAKEEN), ==, 0x7);
        /* TCLR 14:0 R/W (ST left 0) */
        wr(qts, b, TCLR, 0xfffffffe);
        g_assert_cmphex(rd(qts, b, TCLR), ==, 0x7ffe);
        wr(qts, b, TCLR, 0);
        /* 32-bit R/W */
        wr(qts, b, TCRR, 0xa5a5a5a5);
        g_assert_cmphex(rd(qts, b, TCRR), ==, 0xa5a5a5a5);
        wr(qts, b, TLDR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TLDR), ==, 0xffffffff);
        wr(qts, b, TMAR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TMAR), ==, 0xffffffff);
        wr(qts, b, TPIR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TPIR), ==, 0xffffffff);
        wr(qts, b, TNIR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TNIR), ==, 0xffffffff);
        wr(qts, b, TCVR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TCVR), ==, 0xffffffff);
        /* 24-bit */
        wr(qts, b, TOCR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TOCR), ==, 0xffffff);
        wr(qts, b, TOWR, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TOWR), ==, 0xffffff);
        /* TTGR: a write loads TLDR into TCRR, a read gives all ones */
        wr(qts, b, TTGR, 0);
        g_assert_cmphex(rd(qts, b, TCRR), ==, 0xffffffff);
        g_assert_cmphex(rd(qts, b, TTGR), ==, 0xffffffff);
        /* TSICR: POSTED R/W; READ_MODE, READ_AFTER_IDLE write-only */
        wr(qts, b, TSICR, 0x1c);
        g_assert_cmphex(rd(qts, b, TSICR), ==, 0x4);
        wr(qts, b, TSICR, 0);
        g_assert_cmphex(rd(qts, b, TSICR), ==, 0);
    }
    qtest_quit(qts);
}

static void test_irq_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = timer_base(3);

    /* RAW: W1 sets; IRQSTATUS is raw AND enable */
    wr(qts, b, IRQSTATUS_RAW, 0xffffffff);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0x7);
    g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0);
    /* SET / CLR: W1 sets / clears the enable, both read it */
    wr(qts, b, IRQSTATUS_SET, 0x5);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x5);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_CLR), ==, 0x5);
    g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x5);
    wr(qts, b, IRQSTATUS_CLR, 0x1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x4);
    g_assert_cmphex(rd(qts, b, IRQSTATUS), ==, 0x4);
    /* IRQSTATUS W1 clears the raw bit, enabled or not */
    wr(qts, b, IRQSTATUS, 0x3);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0x4);
    wr(qts, b, IRQSTATUS, 0x4);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    qtest_quit(qts);
}

/* TRM 12.9.3.3.12.1.1: W_PEND bits while a posted write synchronizes. */
static void test_posted(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = timer_base(5);
    static const struct { uint32_t off, bit; } wp[] = {
        { TCLR, 1 << 0 }, { TCRR, 1 << 1 }, { TLDR, 1 << 2 },
        { TTGR, 1 << 3 }, { TMAR, 1 << 4 }, { TPIR, 1 << 5 },
        { TNIR, 1 << 6 }, { TCVR, 1 << 7 }, { TOCR, 1 << 8 },
        { TOWR, 1 << 9 },
    };

    /* Non-posted (reset): no pending bit. */
    wr(qts, b, TLDR, 0x100);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    wr(qts, b, TSICR, 0x4);
    for (int i = 0; i < ARRAY_SIZE(wp); i++) {
        wr(qts, b, wp[i].off, 0);
        g_assert_cmphex(rd(qts, b, TWPS) & wp[i].bit, ==, wp[i].bit);
        /* 3 cycles of the 19.2 MHz functional clock: 157 ns */
        qtest_clock_step(qts, 1 * US);
        g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    }
    /* Interface-clock registers never pend. */
    wr(qts, b, IRQSTATUS_SET, 1);
    wr(qts, b, IRQWAKEEN, 1);
    wr(qts, b, TIOCP_CFG, 0x8);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    /* The write takes effect at once (only its status pends). */
    wr(qts, b, TLDR, 0x1234);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0x1234);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 1 << 2);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.12.1.1: in posted mode a write to a register whose earlier
 * write is still pending discards that earlier one; a TTGR write during a
 * pending TCRR write discards the TCRR value; a TPIR or TNIR write during
 * a pending TCVR write loses the TCVR write (Note; the model keeps the
 * TPIR/TNIR value, HW-VERIFY(dmtimer) in the model). qtest writes take
 * no virtual time, so back-to-back writes fall in the 3-cycle window.
 */
static void test_posted_discard(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = timer_base(6);     /* stopped: TCLR 0 */

    wr(qts, b, TSICR, 0x4);

    /* A second TLDR write while the first pends: the second is kept. */
    wr(qts, b, TLDR, 0x1111);
    wr(qts, b, TLDR, 0x2222);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 1 << 2);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0x2222);

    /* TTGR during a pending TCRR write: the counter takes TLDR. */
    wr(qts, b, TCRR, 0x5000);
    wr(qts, b, TTGR, 0);
    g_assert_cmphex(rd(qts, b, TWPS), ==, (1 << 1) | (1 << 3));
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0x2222);

    /* TPIR during a pending TCVR write: the TCVR write is lost. */
    wr(qts, b, TCVR, 0x11);
    qtest_clock_step(qts, 1 * US);
    wr(qts, b, TCVR, 0x55);
    wr(qts, b, TPIR, 0x66);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, b, TCVR), ==, 0x11);
    g_assert_cmphex(rd(qts, b, TPIR), ==, 0x66);

    /* The same with TNIR, after two pending TCVR writes. */
    wr(qts, b, TCVR, 0x55);
    wr(qts, b, TCVR, 0x56);
    wr(qts, b, TNIR, 0x77);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TCVR), ==, 0x11);
    g_assert_cmphex(rd(qts, b, TNIR), ==, 0x77);

    /* Once the TCVR write has landed, TPIR leaves it alone. */
    wr(qts, b, TCVR, 0x55);
    qtest_clock_step(qts, 1 * US);
    wr(qts, b, TPIR, 0x88);
    g_assert_cmphex(rd(qts, b, TCVR), ==, 0x55);

    /* Non-posted: nothing pends, nothing is lost. */
    qtest_clock_step(qts, 1 * US);
    wr(qts, b, TSICR, 0);
    wr(qts, b, TCVR, 0x99);
    wr(qts, b, TNIR, 0xaa);
    g_assert_cmphex(rd(qts, b, TCVR), ==, 0x99);
    g_assert_cmphex(rd(qts, b, TNIR), ==, 0xaa);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.10 CAUTION: a TCLR ST write has 2.5-3.5 functional clock
 * cycles of latency (the model: 3, in posted mode). 19.2 MHz functional
 * clock, PS 1: non-posted, 1 us after the start TCRR reads 19; posted,
 * the count starts 157 ns after the write, so it reads 0 at 100 ns and
 * 16 at 1 us.
 */
static void test_st_latency(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = timer_base(5);

    wr(qts, b, TCRR, 0);
    wr(qts, b, TCLR, 1);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 19);
    wr(qts, b, TCLR, 0);

    wr(qts, b, TSICR, 0x4);
    wr(qts, b, TCRR, 0);
    qtest_clock_step(qts, 1 * US);
    wr(qts, b, TCLR, 1);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0);
    g_assert_cmphex(rd(qts, b, TWPS) & 1, ==, 1);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0);
    qtest_clock_step(qts, 900);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 16);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);

    /* a posted stop: 3 more functional clocks of counting */
    wr(qts, b, TCLR, 0);
    g_assert_cmphex(rd(qts, b, TCLR), ==, 0);
    g_assert_cmphex(rd(qts, b, TWPS) & 1, ==, 1);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 16);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 18);
    qtest_clock_step(qts, 900);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 19);
    g_assert_cmphex(rd(qts, b, TWPS), ==, 0);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 19);

    /* a start over a pending stop keeps it counting */
    wr(qts, b, TCRR, 0);
    wr(qts, b, TCLR, 1);
    qtest_clock_step(qts, 1 * US);
    wr(qts, b, TCLR, 0);
    wr(qts, b, TCLR, 1);
    qtest_clock_step(qts, 2 * US);
    g_assert_cmphex(rd(qts, b, TCLR), ==, 1);
    g_assert_cmpuint(rd(qts, b, TCRR), >, 19);
    qtest_quit(qts);
}

static void test_soft_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = timer_base(25);    /* mcu_timer5 */

    /* TSICR SFT: the functional part only */
    wr(qts, b, IRQSTATUS_SET, 0x2);
    wr(qts, b, TSICR, 0x4);
    wr(qts, b, TLDR, 0x55);
    wr(qts, b, TMAR, 0x66);
    wr(qts, b, TPIR, 0x77);
    wr(qts, b, TOWR, 0x88);
    wr(qts, b, TCLR, 0x43);
    wr(qts, b, TSICR, 0x6);
    g_assert_cmphex(rd(qts, b, TSICR), ==, 0x4);
    g_assert_cmphex(rd(qts, b, TCLR), ==, 0);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0);
    g_assert_cmphex(rd(qts, b, TLDR), ==, 0);
    g_assert_cmphex(rd(qts, b, TMAR), ==, 0);
    g_assert_cmphex(rd(qts, b, TPIR), ==, 0);
    g_assert_cmphex(rd(qts, b, TOWR), ==, 0);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0x2);
    /* TIOCP_CFG SOFTRESET: everything, reads back done (0) */
    wr(qts, b, IRQWAKEEN, 0x7);
    wr(qts, b, TIOCP_CFG, 0x3);
    g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, 0x8);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_SET), ==, 0);
    g_assert_cmphex(rd(qts, b, IRQWAKEEN), ==, 0);
    g_assert_cmphex(rd(qts, b, TSICR), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-dmtimer/regs/reset", test_reset);
    qtest_add_func("/j784s4-dmtimer/regs/access", test_access);
    qtest_add_func("/j784s4-dmtimer/regs/irq", test_irq_regs);
    qtest_add_func("/j784s4-dmtimer/regs/posted", test_posted);
    qtest_add_func("/j784s4-dmtimer/regs/posted-discard",
                   test_posted_discard);
    qtest_add_func("/j784s4-dmtimer/regs/soft-resets", test_soft_resets);
    qtest_add_func("/j784s4-dmtimer/regs/st-latency", test_st_latency);

    return g_test_run();
}
