/*
 * QTest: J784S4 behaviour cases (TRM SPRUJ52E
 * 12.5.2.4, the McASP programming guide), the overall controls:
 *
 * - P1: GBLCTL's release bits, transmit XFRST [12], XSMRST [11], XSRCLR
 *   [10] (and the clock bits 9:8), receive RFRST [4], RSMRST [3], RSRCLR
 *   [2] (1:0); a section's software reset is its half of GBLCTL = 0
 *   (12.5.2.4.1.1.1, 12.5.2.4.1.2.1, Figures 12-354/356);
 * - P2: each release bit reads back 1 once it took effect, and software
 *   polls it (Figures 12-354..357; TI Linux davinci-mcasp.c
 *   mcasp_set_ctl_reg() polls up to 1000 reads);
 * - P3: XSTAT[8:0] / RSTAT[8:0] = FFh clears the status (W1C);
 * - P7: XLAST / RLAST are set on a frame's last slot and cleared by
 *   writing 1 (12.5.2.4.1.1.1, 12.5.2.4.1.3.1, Figures 12-358/359).
 *
 * The model is hw/audio/ti-mcasp.c; the wider register and data-path
 * cases are in tests/qtest/j784s4-mcasp-test.c.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCASP(n)        (0x02b00000ULL + 0x10000ULL * (n))
#define DAT(n)          (MCASP(n) + 0x8000)

#define GBLCTL          0x044
#define DLBCTL          0x04c
#define RGBLCTL         0x060
#define RMASK           0x064
#define RFMT            0x068
#define AFSRCTL         0x06c
#define RTDM            0x078
#define RSTAT           0x080
#define RSLOT           0x084
#define RCLKCHK         0x088
#define XGBLCTL         0x0a0
#define XMASK           0x0a4
#define XFMT            0x0a8
#define AFSXCTL         0x0ac
#define ACLKXCTL        0x0b0
#define AHCLKXCTL       0x0b4
#define XTDM            0x0b8
#define XSTAT           0x0c0
#define XSLOT           0x0c4
#define XCLKCHK         0x0c8
#define SRCTL(k)        (0x180 + 4 * (k))

/* GBLCTL */
#define RCLKRST         (1u << 0)
#define RHCLKRST        (1u << 1)
#define RSRCLR          (1u << 2)
#define RSMRST          (1u << 3)
#define RFRST           (1u << 4)
#define XCLKRST         (1u << 8)
#define XHCLKRST        (1u << 9)
#define XSRCLR          (1u << 10)
#define XSMRST          (1u << 11)
#define XFRST           (1u << 12)

/* XSTAT / RSTAT */
#define UNDRN           (1u << 0)   /* XUNDRN / ROVRN */
#define LAST            (1u << 4)
#define DATA            (1u << 5)
#define STAFRM          (1u << 6)
#define ERR             (1u << 8)

/* SRCTLn */
#define XRDY            (1u << 4)
#define RRDY            (1u << 5)

/* AUXCLK / 24 = 1.024 MHz bit clock, 32-bit slots */
#define SLOT_NS         31250

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,offscope-alarm=off "
                      "-display none");
}

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, MCASP(0) + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, MCASP(0) + off, v);
}

static void slot(QTestState *qts)
{
    qtest_clock_step(qts, SLOT_NS);
}

/*
 * Set @bit through the alias @reg as TI's Linux does (read, or in the bit,
 * write, then poll GBLCTL up to 1000 times): the bit reads back 1 on the
 * first poll.
 */
static void release(QTestState *qts, uint32_t reg, uint32_t bit)
{
    int i;

    wr(qts, reg, rd(qts, reg) | bit);
    for (i = 0; i < 1000; i++) {
        if (rd(qts, GBLCTL) & bit) {
            break;
        }
    }
    g_assert_cmpint(i, ==, 0);
    g_assert_cmphex(rd(qts, reg) & bit, ==, bit);
}

/*
 * MCASP0, I2S-like: 2-slot TDM, 32-bit slots, MSB first, full masks;
 * serializer 0 transmits to serializer 1 in loopback (DLBEN, ORD 1);
 * receiver synchronous to the transmitter (ACLKXCTL ASYNC 0). All of
 * GBLCTL left in reset.
 * The clock failure checks get a window their counts fall in: at reset
 * XMAX/RMAX are 0, so the first measurement 32 AHCLK periods after
 * XHCLKRST/RHCLKRST would set XCKFAIL/RCKFAIL and XERR/RERR
 * (12.5.2.3.16.6.1: an error until a measurement is in range). XPS/RPS
 * /256, MIN 0, MAX FFh: the 250 MHz interface clock over 32 AHCLKX
 * periods (divide 24) counts 30, over 32 AHCLKR periods (divide 1) 1.
 */
static void setup(QTestState *qts)
{
    wr(qts, SRCTL(0), 0x1);
    wr(qts, SRCTL(1), 0x2);
    wr(qts, DLBCTL, 0x7);
    wr(qts, ACLKXCTL, 0x20);
    wr(qts, AHCLKXCTL, 0x8000 | 23);
    wr(qts, AFSXCTL, (2 << 7) | 0x2);
    wr(qts, AFSRCTL, (2 << 7) | 0x2);
    wr(qts, XTDM, 0x3);
    wr(qts, RTDM, 0x3);
    wr(qts, XFMT, 0x80f0);
    wr(qts, RFMT, 0x80f0);
    wr(qts, XMASK, 0xffffffff);
    wr(qts, RMASK, 0xffffffff);
    wr(qts, XCLKCHK, 0x00ff0008);
    wr(qts, RCLKCHK, 0x00ff0008);
}

/* both sections out of reset in Figure 12-354/356's order, no data written */
static void run_unfed(QTestState *qts)
{
    setup(qts);
    wr(qts, RGBLCTL, RHCLKRST | RCLKRST);
    wr(qts, RGBLCTL, RHCLKRST | RCLKRST | RSRCLR);
    wr(qts, XGBLCTL, XHCLKRST | XCLKRST);
    wr(qts, XGBLCTL, XHCLKRST | XCLKRST | XSRCLR);
    wr(qts, XSTAT, 0xff);
    wr(qts, RSTAT, 0xff);
    wr(qts, RGBLCTL, RHCLKRST | RCLKRST | RSRCLR | RSMRST);
    wr(qts, XGBLCTL, XHCLKRST | XCLKRST | XSRCLR | XSMRST);
    wr(qts, XGBLCTL, XHCLKRST | XCLKRST | XSRCLR | XSMRST | XFRST);
}

/*
 * P1, P2: the release bits one by one, each polled back, each with its
 * effect; then each section's software reset (its half of GBLCTL = 0).
 */
static void test_release(void)
{
    QTestState *qts = start();

    setup(qts);
    g_assert_cmphex(rd(qts, GBLCTL), ==, 0);

    /* receive section (Figure 12-356): clocks, serializers, state machine */
    release(qts, RGBLCTL, RHCLKRST);
    release(qts, RGBLCTL, RCLKRST);
    release(qts, RGBLCTL, RSRCLR);
    release(qts, RGBLCTL, RSMRST);
    release(qts, RGBLCTL, RFRST);
    g_assert_cmphex(rd(qts, GBLCTL), ==, 0x001f);

    /* transmit section (Figure 12-354) */
    release(qts, XGBLCTL, XHCLKRST);
    release(qts, XGBLCTL, XCLKRST);
    g_assert_cmphex(rd(qts, XSTAT), ==, 0);
    release(qts, XGBLCTL, XSRCLR);
    /* serializers out of reset: the transmit buffer is empty */
    g_assert_cmphex(rd(qts, SRCTL(0)), ==, 0x1 | XRDY);
    g_assert_cmphex(rd(qts, XSTAT), ==, DATA);
    /* slot 0 active: the word is written before the state machine runs */
    qtest_writel(qts, DAT(0), 0x5a5aa5a5);
    g_assert_cmphex(rd(qts, SRCTL(0)), ==, 0x1);
    g_assert_cmphex(rd(qts, XSTAT), ==, 0);
    release(qts, XGBLCTL, XSMRST);
    /* no frame sync yet: no slot */
    qtest_clock_step(qts, 4 * SLOT_NS);
    g_assert_cmphex(rd(qts, XSLOT), ==, 0x17f);
    release(qts, XGBLCTL, XFRST);
    g_assert_cmphex(rd(qts, GBLCTL), ==, 0x1f1f);
    g_assert_cmphex(rd(qts, XGBLCTL), ==, 0x1f1f);
    g_assert_cmphex(rd(qts, RGBLCTL), ==, 0x1f1f);

    /* the frame runs: the word goes out in slot 0 and comes back */
    slot(qts);
    g_assert_cmphex(rd(qts, XSLOT), ==, 0);
    g_assert_cmphex(rd(qts, XSTAT), ==, STAFRM | DATA);
    g_assert_cmphex(rd(qts, RSTAT), ==, STAFRM | DATA);
    g_assert_cmphex(rd(qts, SRCTL(1)), ==, 0x2 | RRDY);

    /* transmit software reset: GBLCTL[12:8] = 0, the receive half kept */
    wr(qts, XGBLCTL, 0);
    g_assert_cmphex(rd(qts, GBLCTL), ==, 0x001f);
    g_assert_cmphex(rd(qts, XSLOT), ==, 0x17f);
    g_assert_cmphex(rd(qts, SRCTL(0)), ==, 0x1);
    g_assert_cmphex(rd(qts, SRCTL(1)), ==, 0x2 | RRDY);
    wr(qts, XSTAT, 0xff);
    wr(qts, RSTAT, 0xff);
    qtest_clock_step(qts, 4 * SLOT_NS);
    g_assert_cmphex(rd(qts, XSTAT), ==, 0);
    /* synchronous receiver: no transmit frame sync, no receive slot */
    g_assert_cmphex(rd(qts, RSTAT), ==, 0);

    /* receive software reset: GBLCTL[4:0] = 0 flushes the receiver */
    wr(qts, RGBLCTL, 0);
    g_assert_cmphex(rd(qts, GBLCTL), ==, 0);
    g_assert_cmphex(rd(qts, SRCTL(1)), ==, 0x2);
    g_assert_cmphex(rd(qts, RSLOT), ==, 0);
    qtest_quit(qts);
}

/* P3: XSTAT/RSTAT = FFh clears every flag the slots set, 0 clears none */
static void test_stat_ff(void)
{
    QTestState *qts = start();

    run_unfed(qts);
    slot(qts);                              /* slot 0: nothing written */
    slot(qts);                              /* slot 1, the last */
    g_assert_cmphex(rd(qts, XSLOT), ==, 1);
    g_assert_cmphex(rd(qts, XSTAT), ==,
                    ERR | STAFRM | DATA | LAST | UNDRN);
    /* RBUF1 not read after slot 0: overrun in slot 1 */
    g_assert_cmphex(rd(qts, RSTAT), ==,
                    ERR | STAFRM | DATA | LAST | UNDRN);
    wr(qts, XSTAT, 0);
    wr(qts, RSTAT, 0);
    g_assert_cmphex(rd(qts, XSTAT), ==,
                    ERR | STAFRM | DATA | LAST | UNDRN);
    g_assert_cmphex(rd(qts, RSTAT), ==,
                    ERR | STAFRM | DATA | LAST | UNDRN);
    wr(qts, XSTAT, 0xff);
    wr(qts, RSTAT, 0xff);
    g_assert_cmphex(rd(qts, XSTAT), ==, 0);
    g_assert_cmphex(rd(qts, RSTAT), ==, 0);
    qtest_quit(qts);
}

/* P7: XLAST/RLAST on the frame's last slot only, W1C on their own */
static void test_last(void)
{
    QTestState *qts = start();

    run_unfed(qts);
    slot(qts);                              /* slot 0 */
    g_assert_cmphex(rd(qts, XSTAT) & LAST, ==, 0);
    g_assert_cmphex(rd(qts, RSTAT) & LAST, ==, 0);
    slot(qts);                              /* slot 1 */
    g_assert_cmphex(rd(qts, XSTAT) & LAST, ==, LAST);
    g_assert_cmphex(rd(qts, RSTAT) & LAST, ==, LAST);
    wr(qts, XSTAT, LAST);
    wr(qts, RSTAT, LAST);
    g_assert_cmphex(rd(qts, XSTAT), ==, ERR | STAFRM | DATA | UNDRN);
    g_assert_cmphex(rd(qts, RSTAT), ==, ERR | STAFRM | DATA | UNDRN);
    slot(qts);                              /* slot 0 of frame 2 */
    g_assert_cmphex(rd(qts, XSLOT), ==, 0);
    g_assert_cmphex(rd(qts, XSTAT) & LAST, ==, 0);
    g_assert_cmphex(rd(qts, RSTAT) & LAST, ==, 0);
    slot(qts);                              /* slot 1 again */
    g_assert_cmphex(rd(qts, XSTAT) & LAST, ==, LAST);
    g_assert_cmphex(rd(qts, RSTAT) & LAST, ==, LAST);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-12.5.2.4-mcasp/p1-p2-release", test_release);
    qtest_add_func("/j784s4-trm-12.5.2.4-mcasp/p3-stat-ff", test_stat_ff);
    qtest_add_func("/j784s4-trm-12.5.2.4-mcasp/p7-last", test_last);
    return g_test_run();
}
