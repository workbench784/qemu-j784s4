/*
 * QTest: J784S4 CODEC0/CODEC1 VBUSM write and read bandwidth limiters
 * (ti-k3-bwlim)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI's register workbook J784S4_Registers_Public_20250808, sheets
 * 26_cnm_wave521cl_main_0_pri_m_v (0x48001000) and
 * 27_cnm_wave521cl_main_1_pri_m_v (0x4800F000): every register's reset,
 * its R/W bits, the WINDOW / LIMIT zero rules, CLR, EN, the window
 * counters against virtual time (250 MHz interface clock, the model's
 * HW-VERIFY assumption), the transaction threshold counters with no
 * traffic, OVERFLOW on a counter wrap, and a system reset.
 * The read limiters (0x48000000, 0x4800E000; no sheet of their own, the
 * layout of sheet 133_Igpu_main_0_m0_vbusm_r_asyn: RD_ blocks 0x100
 * below the WR_ ones) get the same register checks at their offsets.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm"

/* CODEC0, CODEC1 write limiters; CODEC0, CODEC1 read limiters */
#define NLIM 4
static const uint64_t bases[NLIM] = {
    0x48001000ULL, 0x4800f000ULL, 0x48000000ULL, 0x4800e000ULL,
};

/*
 * Offset, reset, R/W bits (TI's sheets 26/27; a read limiter's RD_
 * register is at the offset less 0x100 when it is 0x200 or above).
 */
static const struct {
    const char *name;
    uint32_t off, reset, rw;
} regs[] = {
    { "PID",                    0x000, 0x66602100, 0 },
    { "CTRL",                   0x004, 0,          0x0000001f },
    { "WR_BW_CIR",              0x200, 0,          0xffffffff },
    { "WR_BW_PIR",              0x204, 0,          0xffffffff },
    { "WR_BW_BURST_OFFSET",     0x208, 0,          0x0000ffff },
    { "WR_BW_INFO",             0x20c, 0,          0 },
    { "WR_BW_STATS",            0x220, 0x04000000, 0xffff0001 },
    { "WR_BW_STATS_THRSHLD",    0x224, 0,          0xffffffff },
    { "WR_BW_WINDOWS_CNT",      0x228, 0,          0 },
    { "WR_BW_STATS_CIR",        0x22c, 0,          0 },
    { "WR_BW_STATS_PIR",        0x230, 0,          0 },
    { "WR_BW_THRSHLD_CNT",      0x234, 0,          0 },
    { "WR_BYTES_MAX",           0x238, 0,          0 },
    { "WR_TXN",                 0x400, 0x00000040, 0x0000ffff },
    { "WR_TXN_INFO",            0x40c, 0,          0 },
    { "WR_TXN_STATS",           0x420, 0x04000000, 0xffff0001 },
    { "WR_TXN_STATS_THRSHLD",   0x424, 0,          0x0000ffff },
    { "WR_TXN_WINDOWS_CNT",     0x428, 0,          0 },
    { "WR_TXN_LIMIT_CNT",       0x42c, 0,          0 },
    { "WR_TXN_THRESHOLD_CNT",   0x430, 0,          0 },
    { "WR_TXN_LIMIT_TOTAL",     0x434, 0,          0 },
    { "WR_TXN_THRESHOLD_TOTAL", 0x438, 0,          0 },
    { "WR_TXN_MAX",             0x43c, 0,          0 },
};

enum {
    BW_STATS = 0x220, BW_THR = 0x224, BW_WIN = 0x228, BW_CIR = 0x22c,
    BW_PIR = 0x230, BW_THRCNT = 0x234, BYTES_MAX = 0x238,
    TXN = 0x400, TXN_STATS = 0x420, TXN_THR = 0x424, TXN_WIN = 0x428,
    TXN_LIMCNT = 0x42c, TXN_THRCNT = 0x430, TXN_LIMTOT = 0x434,
    TXN_THRTOT = 0x438, TXN_MAX = 0x43c,
};

/* 1024 cycles at 250 MHz */
#define WIN_NS  4096

/* the offset in limiter @i of the register at write-layout offset @off */
static uint32_t at(int i, uint32_t off)
{
    return i >= 2 && off >= 0x200 ? off - 0x100 : off;
}

static uint32_t rd(QTestState *qts, int i, uint32_t off)
{
    return qtest_readl(qts, bases[i] + at(i, off));
}

static void wr(QTestState *qts, int i, uint32_t off, uint32_t val)
{
    qtest_writel(qts, bases[i] + at(i, off), val);
}

static void check_resets(QTestState *qts)
{
    for (int i = 0; i < NLIM; i++) {
        for (int r = 0; r < ARRAY_SIZE(regs); r++) {
            uint32_t v = rd(qts, i, regs[r].off);

            if (v != regs[r].reset) {
                g_test_message("limiter %d %s: 0x%08x, want 0x%08x", i,
                               regs[r].name, v, regs[r].reset);
            }
            g_assert_cmphex(v, ==, regs[r].reset);
        }
    }
}

static void test_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_resets(qts);
    /* offsets TI does not name read 0 and ignore writes */
    wr(qts, 0, 0x008, 0xffffffff);
    g_assert_cmphex(rd(qts, 0, 0x008), ==, 0);
    g_assert_cmphex(rd(qts, 0, 0x210), ==, 0);
    g_assert_cmphex(rd(qts, 1, 0xffc), ==, 0);
    /*
     * A read limiter: the write layout's 0x200 and 0x400 blocks are
     * reserved (raw offsets here, not moved).
     */
    for (int i = 2; i < NLIM; i++) {
        qtest_writel(qts, bases[i] + 0x200, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x200), ==, 0);
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x220), ==, 0);
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x400), ==, 0);
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x420), ==, 0);
        /* and the RD_ registers are where sheet 133 puts them */
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x120), ==, 0x04000000);
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x300), ==, 0x40);
        g_assert_cmphex(qtest_readl(qts, bases[i] + 0x320), ==, 0x04000000);
    }
    qtest_quit(qts);
}

/* Write all ones, then zero: the R/W bits follow, the rest keep reset. */
static void test_rw_bits(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < NLIM; i++) {
        for (int r = 0; r < ARRAY_SIZE(regs); r++) {
            uint32_t off = regs[r].off, rw = regs[r].rw;
            uint32_t keep = regs[r].reset & ~rw;
            uint32_t zero = keep;

            if (off == BW_STATS || off == TXN_STATS) {
                zero = 0x04000000;      /* WINDOW 0 written gives 1024 */
            } else if (off == TXN) {
                zero = 0x40;            /* LIMIT 0 written gives 64 */
            }
            wr(qts, i, off, 0xffffffff);
            g_assert_cmphex(rd(qts, i, off), ==, keep | rw);
            wr(qts, i, off, 0);
            g_assert_cmphex(rd(qts, i, off), ==, zero);
        }
    }
    /* the instances are separate */
    wr(qts, 0, 0x200, 0x12345678);
    g_assert_cmphex(rd(qts, 1, 0x200), ==, 0);
    g_assert_cmphex(rd(qts, 2, 0x200), ==, 0);
    wr(qts, 2, 0x200, 0x9abcdef0);
    g_assert_cmphex(rd(qts, 0, 0x200), ==, 0x12345678);
    g_assert_cmphex(rd(qts, 3, 0x200), ==, 0);
    qtest_quit(qts);
}

static void test_windows(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* EN clear: no windows */
    qtest_clock_step(qts, 10 * WIN_NS);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 0);

    wr(qts, 0, BW_STATS, 0x04000001);   /* window 1024, EN */
    qtest_clock_step(qts, 10 * WIN_NS);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 10);
    qtest_clock_step(qts, WIN_NS / 2);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 10);
    qtest_clock_step(qts, WIN_NS / 2);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 11);
    /* no traffic: the byte counters stay 0 (threshold 0: 0 > 0 false) */
    g_assert_cmpuint(rd(qts, 0, BW_CIR), ==, 0);
    g_assert_cmpuint(rd(qts, 0, BW_PIR), ==, 0);
    g_assert_cmpuint(rd(qts, 0, BW_THRCNT), ==, 0);
    g_assert_cmpuint(rd(qts, 0, BYTES_MAX), ==, 0);
    /* the transaction block and the other instance did not count */
    g_assert_cmpuint(rd(qts, 0, TXN_WIN), ==, 0);
    g_assert_cmpuint(rd(qts, 1, BW_WIN), ==, 0);

    /* EN off freezes the count */
    wr(qts, 0, BW_STATS, 0x04000000);
    qtest_clock_step(qts, 5 * WIN_NS);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 11);

    /* a smaller window: 256 cycles = 1024 ns */
    wr(qts, 0, BW_STATS, 0x01000001);
    qtest_clock_step(qts, 4 * 1024);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 15);

    /* CLR zeroes the counters, reads 0, EN stays as written */
    wr(qts, 0, BW_STATS, 0x01000101);
    g_assert_cmphex(rd(qts, 0, BW_STATS), ==, 0x01000001);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 0);
    qtest_clock_step(qts, 3 * 1024);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 3);

    /* CODEC1's limiter counts the same way */
    wr(qts, 1, TXN_STATS, 0x04000001);
    qtest_clock_step(qts, 2 * WIN_NS);
    g_assert_cmpuint(rd(qts, 1, TXN_WIN), ==, 2);

    /*
     * CODEC0's read limiter: RD_BW_STATS (0x120) and RD_BW_WINDOWS_CNT
     * (0x128) count the same way; the write limiter is untouched.
     */
    qtest_writel(qts, bases[2] + 0x120, 0x04000001);
    qtest_clock_step(qts, 7 * WIN_NS);
    g_assert_cmpuint(qtest_readl(qts, bases[2] + 0x128), ==, 7);
    g_assert_cmpuint(rd(qts, 2, BW_WIN), ==, 7);
    g_assert_cmpuint(rd(qts, 2, TXN_WIN), ==, 0);
    g_assert_cmpuint(rd(qts, 3, BW_WIN), ==, 0);
    qtest_writel(qts, bases[2] + 0x120, 0x04000101);
    g_assert_cmpuint(qtest_readl(qts, bases[2] + 0x128), ==, 0);
    qtest_quit(qts);
}

static void test_txn_threshold(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* threshold 0 (reset): 0 outstanding >= 0 in every window and cycle */
    wr(qts, 0, TXN_STATS, 0x04000001);
    qtest_clock_step(qts, 5 * WIN_NS);
    g_assert_cmpuint(rd(qts, 0, TXN_WIN), ==, 5);
    g_assert_cmpuint(rd(qts, 0, TXN_THRCNT), ==, 5);
    g_assert_cmpuint(rd(qts, 0, TXN_THRTOT), ==, 5 * 1024);
    /* no transactions: the limit (at least 1) is never reached */
    g_assert_cmpuint(rd(qts, 0, TXN_LIMCNT), ==, 0);
    g_assert_cmpuint(rd(qts, 0, TXN_LIMTOT), ==, 0);
    g_assert_cmpuint(rd(qts, 0, TXN_MAX), ==, 0);

    /* threshold 1: 0 outstanding never reaches it */
    wr(qts, 0, TXN_THR, 1);
    qtest_clock_step(qts, 5 * WIN_NS);
    g_assert_cmpuint(rd(qts, 0, TXN_WIN), ==, 10);
    g_assert_cmpuint(rd(qts, 0, TXN_THRCNT), ==, 5);
    g_assert_cmpuint(rd(qts, 0, TXN_THRTOT), ==, 5 * 1024);

    /*
     * Back to 0 half way through a window: that window saw the threshold
     * reached, the cycles count from the write.
     */
    qtest_clock_step(qts, WIN_NS / 2);
    wr(qts, 0, TXN_THR, 0);
    qtest_clock_step(qts, WIN_NS / 2);
    g_assert_cmpuint(rd(qts, 0, TXN_WIN), ==, 11);
    g_assert_cmpuint(rd(qts, 0, TXN_THRCNT), ==, 6);
    g_assert_cmpuint(rd(qts, 0, TXN_THRTOT), ==, 5 * 1024 + 512);

    /* a threshold above the limit reads back as written */
    wr(qts, 0, TXN_THR, 0x100);
    g_assert_cmphex(rd(qts, 0, TXN_THR), ==, 0x100);
    g_assert_cmphex(rd(qts, 0, TXN), ==, 0x40);

    /* CLR clears the block's counters */
    wr(qts, 0, TXN_STATS, 0x04000101);
    g_assert_cmpuint(rd(qts, 0, TXN_WIN), ==, 0);
    g_assert_cmpuint(rd(qts, 0, TXN_THRCNT), ==, 0);
    g_assert_cmpuint(rd(qts, 0, TXN_THRTOT), ==, 0);
    qtest_quit(qts);
}

static void test_overflow(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* window of 1 cycle (4 ns): 2^32 + 3 windows wrap the counter */
    wr(qts, 0, BW_STATS, 0x00010001);
    qtest_clock_step(qts, 4 * ((1ULL << 32) + 3));
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 3);
    g_assert_cmphex(rd(qts, 0, BW_STATS), ==, 0x00010201);
    /* OVERFLOW is read-only: a write without CLR keeps it */
    wr(qts, 0, BW_STATS, 0x00010001);
    g_assert_cmphex(rd(qts, 0, BW_STATS) & 0x200, ==, 0x200);
    /* the transaction block did not overflow */
    g_assert_cmphex(rd(qts, 0, TXN_STATS), ==, 0x04000000);
    /* CLR clears it */
    wr(qts, 0, BW_STATS, 0x00010100);
    g_assert_cmphex(rd(qts, 0, BW_STATS), ==, 0x00010000);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 0);
    qtest_quit(qts);
}

static void test_system_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < NLIM; i++) {
        wr(qts, i, 0x004, 0x1f);
        wr(qts, i, 0x200, 0xdeadbeef);
        wr(qts, i, TXN, 0x10);
        wr(qts, i, BW_STATS, 0x00080001);
    }
    qtest_clock_step(qts, 100 * WIN_NS);
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_clock_step(qts, 10 * WIN_NS);
    g_assert_cmpuint(rd(qts, 0, BW_WIN), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/bwlim/resets", test_resets);
    qtest_add_func("/j784s4/bwlim/rw-bits", test_rw_bits);
    qtest_add_func("/j784s4/bwlim/windows", test_windows);
    qtest_add_func("/j784s4/bwlim/txn-threshold", test_txn_threshold);
    qtest_add_func("/j784s4/bwlim/overflow", test_overflow);
    qtest_add_func("/j784s4/bwlim/system-reset", test_system_reset);
    return g_test_run();
}
