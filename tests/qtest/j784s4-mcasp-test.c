/*
 * QTest of the J784S4 McASP CFG port model (ti-mcasp)
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One case per behaviour of hw/audio/ti-mcasp.c, from TI's register
 * workbook sheet 156_MCASP0 and TRM SPRUJ52E 12.5.2: every register's
 * reset on MCASP0-4 and its R/W, R/W1TC and W fields (the 111 rows of the
 * sheet, tests/qtest/j784s4-mcasp-regs.h generated
 * from it), the GBLCTL aliases, transmit data ready
 * (XSRCLR, XRDY, XBUF writes, SRMOD, XDATA), the status registers' W1C and
 * XERR, the transmit interrupt line (GIC SPI 544 + 2 n, TI's dtb), the
 * pins as GPIO (PDOUT, PDSET, PDCLR, PDIN) and their qdev lines
 * ("pin-out" n, "pin-in" n), XBUF/RBUF as one buffer, byte access, and
 * the machine's system reset (qtest_system_reset); the data path: the
 * DATA port, slots, loopback, underrun/overrun and the DMA errors, the
 * format units, the Write and Read FIFOs and the DMA requests (the PDMA
 * end of it: ti-k3-pdma-test.c mcasp-*); the clock failure check
 * (XCNT/RCNT, XCKFAIL; interface clock 250 MHz).
 */

#include "qemu/osdep.h"
#include "libqtest.h"
/* generated */
#include "j784s4-mcasp-regs.h"

#define MCASP(n)        (0x02b00000ULL + 0x10000ULL * (n))
#define NINST           5
#define SPI_TX(n)       (544 + 2 * (n))
#define SPI_RX(n)       (545 + 2 * (n))

#define PID             0x000
#define PWRIDLE         0x004
#define PFUNC           0x010
#define PDIR            0x014
#define PDOUT           0x018
#define PDIN            0x01c   /* write: PDSET */
#define PDCLR           0x020
#define GBLCTL          0x044
#define RGBLCTL         0x060
#define RMASK           0x064
#define ACLKRCTL        0x070
#define AHCLKRCTL       0x074
#define RINTCTL         0x07c
#define RSTAT           0x080
#define RSLOT           0x084
#define XGBLCTL         0x0a0
#define ACLKXCTL        0x0b0
#define AHCLKXCTL       0x0b4
#define XINTCTL         0x0bc
#define XSTAT           0x0c0
#define XSLOT           0x0c4
#define SRCTL(k)        (0x180 + 4 * (k))
#define XBUF(k)         (0x200 + 4 * (k))
#define RBUF(k)         (0x280 + 4 * (k))
#define WFIFOCTL        0x1000
#define WFIFOSTS        0x1004
#define RFIFOCTL        0x1008

#define XSRCLR          (1u << 10)
#define XDATA           (1u << 5)
#define XRDY            (1u << 4)

#define DAT(n)          (MCASP(n) + 0x8000)
#define DLBCTL          0x04c
#define RFMT            0x068
#define AFSRCTL         0x06c
#define RTDM            0x078
#define PIDTCTL         0x08c
#define XMASK           0x0a4
#define XFMT            0x0a8
#define AFSXCTL         0x0ac
#define XTDM            0x0b8
#define XEVTCTL         0x0cc
#define RFIFOSTS        0x100c
#define RCLKCHK         0x088
#define XCLKCHK         0x0c8

#define RRDY            (1u << 5)
#define UNDRN           (1u << 0)   /* XUNDRN / ROVRN */
#define LAST            (1u << 4)
#define STAFRM          (1u << 6)
#define DMAERR          (1u << 7)
#define ERR             (1u << 8)
#define FIFO_ENA        (1u << 16)
#define CKFAIL          (1u << 2)   /* XCKFAIL / RCKFAIL */

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-display none");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static uint32_t rd(QTestState *qts, int n, uint32_t off)
{
    return qtest_readl(qts, MCASP(n) + off);
}

static void wr(QTestState *qts, int n, uint32_t off, uint32_t v)
{
    qtest_writel(qts, MCASP(n) + off, v);
}

static void check_resets(QTestState *qts)
{
    for (int n = 0; n < NINST; n++) {
        g_assert_cmphex(rd(qts, n, PID), ==, 0x44307b02);
        g_assert_cmphex(rd(qts, n, PWRIDLE), ==, 0x2);
        g_assert_cmphex(rd(qts, n, PFUNC), ==, 0);
        g_assert_cmphex(rd(qts, n, PDIR), ==, 0);
        g_assert_cmphex(rd(qts, n, PDOUT), ==, 0);
        g_assert_cmphex(rd(qts, n, GBLCTL), ==, 0);
        g_assert_cmphex(rd(qts, n, ACLKRCTL), ==, 0x20);
        g_assert_cmphex(rd(qts, n, AHCLKRCTL), ==, 0x8000);
        g_assert_cmphex(rd(qts, n, ACLKXCTL), ==, 0x60);
        g_assert_cmphex(rd(qts, n, AHCLKXCTL), ==, 0x8000);
        g_assert_cmphex(rd(qts, n, XSTAT), ==, 0);
        g_assert_cmphex(rd(qts, n, RSTAT), ==, 0);
        g_assert_cmphex(rd(qts, n, XSLOT), ==, 0x17f);
        g_assert_cmphex(rd(qts, n, RSLOT), ==, 0);
        g_assert_cmphex(rd(qts, n, SRCTL(0)), ==, 0);
        g_assert_cmphex(rd(qts, n, XBUF(0)), ==, 0);
        g_assert_cmphex(rd(qts, n, WFIFOCTL), ==, 0x1004);
        g_assert_cmphex(rd(qts, n, RFIFOCTL), ==, 0x1004);
        g_assert_cmphex(rd(qts, n, WFIFOSTS), ==, 0);
        g_assert_false(qtest_get_irq(qts, SPI_TX(n)));
        g_assert_false(qtest_get_irq(qts, SPI_RX(n)));
    }
}

/* TI's resets on all five instances; read-only registers keep them */
static void test_reset(void)
{
    QTestState *qts = start();

    check_resets(qts);
    wr(qts, 2, PID, 0);
    wr(qts, 2, XSLOT, 0);
    wr(qts, 2, WFIFOSTS, 0xff);
    g_assert_cmphex(rd(qts, 2, PID), ==, 0x44307b02);
    g_assert_cmphex(rd(qts, 2, XSLOT), ==, 0x17f);
    g_assert_cmphex(rd(qts, 2, WFIFOSTS), ==, 0);
    /* R/W fields only: reserved bits read 0 */
    wr(qts, 2, PWRIDLE, 0xffffffff);
    g_assert_cmphex(rd(qts, 2, PWRIDLE), ==, 0x3f);
    wr(qts, 2, RMASK, 0x12345678);
    g_assert_cmphex(rd(qts, 2, RMASK), ==, 0x12345678);
    wr(qts, 2, WFIFOCTL, 0xffffffff);
    g_assert_cmphex(rd(qts, 2, WFIFOCTL), ==, 0x1ffff);
    qtest_quit(qts);
}

/*
 * Every register of TI's sheet 156_MCASP0 (the generated table): TI's
 * reset on all five instances; then on MCASP4 a write of all ones and one
 * of zero, each read back: R/W bits as written, R bits at their reset, W
 * bits (the one-shot CLKxADJ/HCLKxADJ) 0, R/W1TC flags cleared. Where the
 * sheet's Access column is not what a read gives (the model's readings,
 * hw/audio/ti-mcasp.c): XERR/RERR (bit 8, typed R/W) is the OR of the
 * error flags (none here: 0); PDIN (0x1C) reads the pin levels (no pin
 * driven: 0) and a write there is PDSET (sets PDOUT bits); PDCLR reads 0
 * and a write clears PDOUT bits. XBUFn takes CFG writes only with XFMT
 * XBUSEL 1 (sheet XFMT XBUSEL 0: "Writes to XRBUF[n] on configuration bus
 * are ignored"), so XFMT is 8 around the XBUF rows.
 */
static void test_regs(void)
{
    QTestState *qts = start();
    const int n = 4;
    unsigned bad = 0;

    g_assert_cmpuint(ARRAY_SIZE(mcasp_regs), ==, 111);
    for (int i = 0; i < NINST; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(mcasp_regs); k++) {
            const McaspReg *r = &mcasp_regs[k];
            uint32_t v = rd(qts, i, r->off);

            if (v != r->reset) {
                g_test_message("mcasp%d %s: 0x%08x, TI reset 0x%08x", i,
                               r->name, v, r->reset);
                bad++;
            }
        }
    }
    for (size_t k = 0; k < ARRAY_SIZE(mcasp_regs); k++) {
        const McaspReg *r = &mcasp_regs[k];
        uint32_t rw = r->rw, fixed, ones, got1, got0;

        if (r->off == RSTAT || r->off == XSTAT) {
            rw &= ~ERR;
        }
        fixed = r->reset & ~(rw | r->w1tc | r->wo);
        ones = fixed | rw;
        if (r->off == PDIN || r->off == PDCLR) {
            ones = fixed = 0;
        }
        if (r->off >= XBUF(0) && r->off <= XBUF(15)) {
            wr(qts, n, XFMT, 0x8);
        }
        wr(qts, n, r->off, 0xffffffff);
        got1 = rd(qts, n, r->off);
        if (r->off == PDIN) {
            /* PDSET: every PDOUT bit set */
            g_assert_cmphex(rd(qts, n, PDOUT), ==, r->rw);
        } else if (r->off == PDCLR) {
            g_assert_cmphex(rd(qts, n, PDOUT), ==, 0);
        }
        wr(qts, n, r->off, 0);
        got0 = rd(qts, n, r->off);
        if (r->off >= XBUF(0) && r->off <= XBUF(15)) {
            wr(qts, n, XFMT, 0);
        }
        if (got1 != ones || got0 != fixed) {
            g_test_message("mcasp%d %s: ones read 0x%08x (TI 0x%08x), zero "
                           "read 0x%08x (TI 0x%08x)", n, r->name, got1, ones,
                           got0, fixed);
            bad++;
        }
    }
    g_assert_cmpuint(bad, ==, 0);
    qtest_quit(qts);
}

/* GBLCTL, RGBLCTL (bits 4:0) and XGBLCTL (bits 12:8): one register */
static void test_gblctl(void)
{
    QTestState *qts = start();

    wr(qts, 0, GBLCTL, 0xffffffff);
    g_assert_cmphex(rd(qts, 0, GBLCTL), ==, 0x1f1f);
    wr(qts, 0, XGBLCTL, 0);                 /* receive half kept */
    g_assert_cmphex(rd(qts, 0, GBLCTL), ==, 0x001f);
    g_assert_cmphex(rd(qts, 0, XGBLCTL), ==, 0x001f);
    g_assert_cmphex(rd(qts, 0, RGBLCTL), ==, 0x001f);
    wr(qts, 0, RGBLCTL, 0x1f00);            /* transmit bits ignored */
    g_assert_cmphex(rd(qts, 0, GBLCTL), ==, 0);
    /* Linux's mcasp_set_ctl_reg(): set one bit, read it back at once */
    wr(qts, 0, XGBLCTL, rd(qts, 0, XGBLCTL) | 0x200);
    g_assert_cmphex(rd(qts, 0, XGBLCTL) & 0x200, ==, 0x200);
    wr(qts, 0, RGBLCTL, rd(qts, 0, RGBLCTL) | 0x1);
    g_assert_cmphex(rd(qts, 0, GBLCTL), ==, 0x201);
    /* the other instances are untouched */
    g_assert_cmphex(rd(qts, 1, GBLCTL), ==, 0);
    qtest_quit(qts);
}

/* XSRCLR 0 to 1: XRDY of the transmitters, XDATA; XBUF writes clear them */
static void test_xdata(void)
{
    QTestState *qts = start();

    wr(qts, 0, XFMT, 0x8);                  /* XBUSEL 1: XBUF by CFG */
    wr(qts, 0, SRCTL(3), 0x1);              /* the EVM's serial-dir: TX */
    wr(qts, 0, SRCTL(4), 0x2);              /* RX */
    wr(qts, 0, SRCTL(5), 0xd);              /* TX, DISMOD 3 */
    wr(qts, 0, XGBLCTL, XSRCLR);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, XDATA);
    g_assert_cmphex(rd(qts, 0, SRCTL(3)), ==, 0x1 | XRDY);
    g_assert_cmphex(rd(qts, 0, SRCTL(4)), ==, 0x2);
    g_assert_cmphex(rd(qts, 0, SRCTL(5)), ==, 0xd | XRDY);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0);
    /* one of two ready serializers written: XDATA stays */
    wr(qts, 0, XBUF(3), 0xaaaa5555);
    g_assert_cmphex(rd(qts, 0, SRCTL(3)), ==, 0x1);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, XDATA);
    wr(qts, 0, XBUF(5), 0x12345678);
    g_assert_cmphex(rd(qts, 0, SRCTL(5)), ==, 0xd);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    /* XRBUFn: XBUFn and RBUFn are one buffer */
    g_assert_cmphex(rd(qts, 0, XBUF(3)), ==, 0xaaaa5555);
    g_assert_cmphex(rd(qts, 0, RBUF(3)), ==, 0xaaaa5555);
    /* again: clear, set; XDATA W1C; XRDY stays until written or cleared */
    wr(qts, 0, XGBLCTL, 0);
    wr(qts, 0, XGBLCTL, XSRCLR);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, XDATA);
    wr(qts, 0, XSTAT, XDATA);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    g_assert_cmphex(rd(qts, 0, SRCTL(3)), ==, 0x1 | XRDY);
    /* a receiver-mode serializer never shows XRDY */
    wr(qts, 0, SRCTL(3), 0x2);
    g_assert_cmphex(rd(qts, 0, SRCTL(3)), ==, 0x2);
    /*
     * leaving transmit cleared XRDY ("or SRMOD bit is changed to receive
     * [2h] or inactive [0]", sheet SRCTL0): back in transmit it stays 0,
     * as does an inactive serializer's
     */
    wr(qts, 0, SRCTL(3), 0x1);
    g_assert_cmphex(rd(qts, 0, SRCTL(3)), ==, 0x1);
    wr(qts, 0, SRCTL(5), 0xc);
    wr(qts, 0, SRCTL(5), 0xd);
    g_assert_cmphex(rd(qts, 0, SRCTL(5)), ==, 0xd);
    /* XRDY comes back with XSRCLR 0 to 1 (no slot runs here) */
    wr(qts, 0, XGBLCTL, 0);
    wr(qts, 0, XGBLCTL, XSRCLR);
    g_assert_cmphex(rd(qts, 0, SRCTL(3)), ==, 0x1 | XRDY);
    g_assert_cmphex(rd(qts, 0, SRCTL(5)), ==, 0xd | XRDY);
    wr(qts, 0, XSTAT, XDATA);
    /* XSRCLR to 0 clears XRDY */
    wr(qts, 0, XGBLCTL, 0);
    g_assert_cmphex(rd(qts, 0, SRCTL(5)), ==, 0xd);
    /* the receive half does not set XDATA */
    wr(qts, 0, RGBLCTL, 0x1f);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    g_assert_cmphex(rd(qts, 0, RSTAT), ==, 0);
    qtest_quit(qts);
}

/* XSTAT/RSTAT: W1C flags, XERR/RERR read-only (the OR of the errors) */
static void test_stat(void)
{
    QTestState *qts = start();

    wr(qts, 1, XSTAT, 0xffffffff);
    wr(qts, 1, RSTAT, 0xffffffff);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, 0);
    g_assert_cmphex(rd(qts, 1, RSTAT), ==, 0);
    wr(qts, 1, XGBLCTL, XSRCLR);
    /* writing 0 leaves a flag; XERR stays 0 without an error */
    wr(qts, 1, XSTAT, 0);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, XDATA);
    wr(qts, 1, XSTAT, 0x100);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, XDATA);
    qtest_quit(qts);
}

/* the transmit interrupt: XSTAT flags enabled in XINTCTL, level */
static void test_irq(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NINST; n++) {
        wr(qts, n, XINTCTL, 0xbf & ~XDATA);   /* all but XDATA */
        wr(qts, n, RINTCTL, 0xbf);
        wr(qts, n, XGBLCTL, XSRCLR);
        g_assert_false(qtest_get_irq(qts, SPI_TX(n)));
        wr(qts, n, XINTCTL, XDATA);
        g_assert_true(qtest_get_irq(qts, SPI_TX(n)));
        g_assert_false(qtest_get_irq(qts, SPI_RX(n)));
        /* only instance n's line */
        for (int m = n + 1; m < NINST; m++) {
            g_assert_false(qtest_get_irq(qts, SPI_TX(m)));
        }
        wr(qts, n, XINTCTL, 0);
        g_assert_false(qtest_get_irq(qts, SPI_TX(n)));
        wr(qts, n, XINTCTL, XDATA);
        g_assert_true(qtest_get_irq(qts, SPI_TX(n)));
        wr(qts, n, XSTAT, XDATA);               /* serviced */
        g_assert_false(qtest_get_irq(qts, SPI_TX(n)));
    }
    qtest_quit(qts);
}

/* pins as GPIO: PDOUT, PDSET (0x1C), PDCLR, PDIN */
static void test_gpio(void)
{
    QTestState *qts = start();

    wr(qts, 0, PDOUT, 0xffffffff);
    g_assert_cmphex(rd(qts, 0, PDOUT), ==, 0xfe00000f);
    g_assert_cmphex(rd(qts, 0, PDIN), ==, 0);   /* no pin is an output */
    wr(qts, 0, PDCLR, 0x80000005);
    g_assert_cmphex(rd(qts, 0, PDOUT), ==, 0x7e00000a);
    wr(qts, 0, PDIN, 0x00000001);               /* PDSET */
    g_assert_cmphex(rd(qts, 0, PDOUT), ==, 0x7e00000b);
    /* GPIO outputs show their PDOUT bit in PDIN */
    wr(qts, 0, PDIR, 0xfe00ffff);
    g_assert_cmphex(rd(qts, 0, PDIR), ==, 0xfe00ffff);
    g_assert_cmphex(rd(qts, 0, PDIN), ==, 0);   /* McASP function */
    wr(qts, 0, PFUNC, 0x04000003);              /* ACLKX, AXR1:0 GPIO */
    g_assert_cmphex(rd(qts, 0, PDIN), ==, 0x04000003);
    wr(qts, 0, PDCLR, 0x1);
    g_assert_cmphex(rd(qts, 0, PDIN), ==, 0x04000002);
    /* an input pin does not show PDOUT */
    wr(qts, 0, PDIR, 0);
    g_assert_cmphex(rd(qts, 0, PDIN), ==, 0);
    g_assert_cmphex(rd(qts, 0, PDOUT), ==, 0x7e00000a);
    qtest_quit(qts);
}

/*
 * The pins' qdev lines: "pin-out" n follows the PDOUT bit of a GPIO output
 * (PFUNC 1, PDIR 1) and falls when the pin stops being one; PDIN shows
 * "pin-in" n for a pin that is not a GPIO output; the system reset
 * releases a driven line.
 */
static void test_pin_lines(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-display none");
    const char *dev = "/machine/soc/mcasp1";

    qtest_irq_intercept_out_named(qts, dev, "pin-out");
    wr(qts, 1, PDOUT, 0x84000002);              /* AFSR, ACLKX, AXR1 */
    wr(qts, 1, PFUNC, 0x84000003);
    g_assert_false(qtest_get_irq(qts, 1));      /* GPIO inputs */
    wr(qts, 1, PDIR, 0x84000003);
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_true(qtest_get_irq(qts, 26));
    g_assert_true(qtest_get_irq(qts, 31));
    g_assert_false(qtest_get_irq(qts, 0));      /* its PDOUT bit is 0 */
    wr(qts, 1, PDIN, 0x1);                      /* PDSET AXR0 */
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, 1, PDCLR, 0x80000002);
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_false(qtest_get_irq(qts, 31));
    g_assert_true(qtest_get_irq(qts, 26));
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, 1, PFUNC, 0);                       /* McASP function again */
    g_assert_false(qtest_get_irq(qts, 26));
    g_assert_false(qtest_get_irq(qts, 0));
    /* inputs */
    wr(qts, 1, PDIR, 0);
    qtest_set_irq_in(qts, dev, "pin-in", 2, 1);
    qtest_set_irq_in(qts, dev, "pin-in", 28, 1);    /* AFSX */
    g_assert_cmphex(rd(qts, 1, PDIN), ==, 0x10000004);
    g_assert_cmphex(rd(qts, 0, PDIN), ==, 0);       /* MCASP1's pins only */
    /* a GPIO output shows its PDOUT bit (0), not the input */
    wr(qts, 1, PFUNC, 0x4);
    wr(qts, 1, PDIR, 0x4);
    g_assert_cmphex(rd(qts, 1, PDIN), ==, 0x10000000);
    qtest_set_irq_in(qts, dev, "pin-in", 28, 0);
    g_assert_cmphex(rd(qts, 1, PDIN), ==, 0);
    wr(qts, 1, PDIN, 0x4);                      /* PDSET AXR2: drives 1 */
    g_assert_true(qtest_get_irq(qts, 2));
    g_assert_cmphex(rd(qts, 1, PDIN), ==, 0x4);
    qtest_system_reset(qts);
    g_assert_false(qtest_get_irq(qts, 2));
    qtest_quit(qts);
}

/* byte and halfword accesses see and change their lanes only */
static void test_widths(void)
{
    QTestState *qts = start();

    wr(qts, 3, RMASK, 0x11223344);
    g_assert_cmphex(qtest_readb(qts, MCASP(3) + RMASK + 1), ==, 0x33);
    g_assert_cmphex(qtest_readw(qts, MCASP(3) + RMASK + 2), ==, 0x1122);
    qtest_writeb(qts, MCASP(3) + RMASK + 2, 0xab);
    g_assert_cmphex(rd(qts, 3, RMASK), ==, 0x11ab3344);
    g_assert_cmphex(qtest_readq(qts, MCASP(3) + PID), ==,
                    0x0000000244307b02ULL);
    /* a byte write to XSTAT's high byte clears no flag */
    wr(qts, 3, XGBLCTL, XSRCLR);
    qtest_writeb(qts, MCASP(3) + XSTAT + 1, 0xff);
    g_assert_cmphex(rd(qts, 3, XSTAT), ==, XDATA);
    qtest_quit(qts);
}

/* the machine's system reset brings back TI's values, lowers the lines */
static void test_system_reset(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NINST; n++) {
        wr(qts, n, GBLCTL, 0x1f1f);
        wr(qts, n, XINTCTL, XDATA);
        wr(qts, n, PDOUT, 0xf);
        wr(qts, n, ACLKXCTL, 0x1234);
        wr(qts, n, WFIFOCTL, 0x10101);
        g_assert_true(qtest_get_irq(qts, SPI_TX(n)));
    }
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_quit(qts);
}

/* PSC0 LPSC 3 (LPSC_per_audio, PD 0) to state @next */
static void lpsc3_set(QTestState *qts, uint32_t next)
{
    const uint64_t psc = 0x00400000;

    qtest_writel(qts, psc + 0x300, 1);
    qtest_writel(qts, psc + 0xa00 + 4 * 3, next);
    qtest_writel(qts, psc + 0x120, 1);
    g_assert_cmphex(qtest_readl(qts, psc + 0x800 + 4 * 3) & 0x1f, ==, next);
}

/*
 * TRM 5.2.2 Table 5-11: McASP0-4 are LPSC_per_audio 3. Disable keeps the
 * registers; SwRstDisable (the module reset) resets all five McASPs.
 */
static void test_lpsc_reset(void)
{
    QTestState *qts = start();

    lpsc3_set(qts, 3);
    for (int n = 0; n < NINST; n++) {
        wr(qts, n, PWRIDLE, 0);             /* force-idle: see test_idle */
        wr(qts, n, GBLCTL, 0x1f1f);
        wr(qts, n, XINTCTL, XDATA);
        wr(qts, n, PDOUT, 0xf);
        wr(qts, n, ACLKXCTL, 0x1234);
        wr(qts, n, WFIFOCTL, 0x10101);
        g_assert_true(qtest_get_irq(qts, SPI_TX(n)));
    }
    lpsc3_set(qts, 2);
    for (int n = 0; n < NINST; n++) {
        g_assert_cmphex(rd(qts, n, PDOUT), ==, 0xf);
        g_assert_true(qtest_get_irq(qts, SPI_TX(n)));
    }
    lpsc3_set(qts, 3);
    lpsc3_set(qts, 0);
    lpsc3_set(qts, 3);
    check_resets(qts);
    qtest_quit(qts);
}

/* a GO of PSC0 LPSC 3 to @next; returns PTSTAT bit 0 (PD 0 still moving) */
static uint32_t lpsc3_go(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, 0x00400000 + 0xa00 + 4 * 3, next);
    qtest_writel(qts, 0x00400000 + 0x120, 1);
    return qtest_readl(qts, 0x00400000 + 0x128) & 1;
}

static uint32_t lpsc3_state(QTestState *qts)
{
    return qtest_readl(qts, 0x00400000 + 0x800 + 4 * 3) & 0x1f;
}

static uint32_t ptstat0(QTestState *qts)
{
    return qtest_readl(qts, 0x00400000 + 0x128) & 1;
}

/*
 * TRM 12.5.2.3.9 Table 12-383, sheet PWRIDLESYSCONFIG IDLEMODE: before
 * LPSC 3 stops the clock every McASP must acknowledge; force-idle does at
 * once, no-idle never (the LPSC stays in Enable, PTSTAT busy), smart-idle
 * (the reset value) once no state machine runs and no interrupt is up.
 */
static void test_idle(void)
{
    QTestState *qts = start();

    lpsc3_set(qts, 3);
    /* all smart-idle and nothing running: the clock stops at once */
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 0);
    g_assert_cmphex(lpsc3_state(qts), ==, 2);
    lpsc3_set(qts, 3);

    /* no-idle on MCASP2 holds the LPSC; a GO back to Enable withdraws */
    wr(qts, 2, PWRIDLE, 1);
    g_assert_cmphex(rd(qts, 2, PWRIDLE), ==, 1);
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 1);
    g_assert_cmphex(lpsc3_state(qts), ==, 3);
    lpsc3_set(qts, 3);
    g_assert_cmpuint(ptstat0(qts), ==, 0);
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 1);
    /* force-idle acknowledges the pending request */
    wr(qts, 2, PWRIDLE, 0);
    g_assert_cmphex(lpsc3_state(qts), ==, 2);
    g_assert_cmpuint(ptstat0(qts), ==, 0);
    lpsc3_set(qts, 3);

    /* force-idle even with both state machines out of reset */
    wr(qts, 2, GBLCTL, 0x0808);
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 0);
    g_assert_cmphex(lpsc3_state(qts), ==, 2);
    lpsc3_set(qts, 3);
    wr(qts, 2, GBLCTL, 0);
    wr(qts, 2, PWRIDLE, 2);

    /* smart-idle: a transmit state machine out of reset holds it */
    wr(qts, 0, GBLCTL, 0x0800);
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 1);
    g_assert_cmphex(lpsc3_state(qts), ==, 3);
    wr(qts, 0, XGBLCTL, 0);
    g_assert_cmphex(lpsc3_state(qts), ==, 2);
    g_assert_cmpuint(ptstat0(qts), ==, 0);
    lpsc3_set(qts, 3);

    /* smart-idle: so does a receive one, on another instance */
    wr(qts, 4, RGBLCTL, 0x08);
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 1);
    wr(qts, 4, GBLCTL, 0);
    g_assert_cmphex(lpsc3_state(qts), ==, 2);
    lpsc3_set(qts, 3);

    /* smart-idle: a raised interrupt (XDATA enabled after XSRCLR) too */
    wr(qts, 0, GBLCTL, 0x0400);
    wr(qts, 0, XINTCTL, XDATA);
    g_assert_cmpuint(lpsc3_go(qts, 2), ==, 1);
    wr(qts, 0, XINTCTL, 0);
    g_assert_cmphex(lpsc3_state(qts), ==, 2);
    g_assert_cmpuint(ptstat0(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * Appendix 002-interrupts-outputs mcasp0-4: XMIT/REC_INTR_PEND_OUT_0 also
 * go to MAIN2MCU_LVL_INTRTR0 IN_176 + 2n / 177 + 2n. Router output n
 * (MUXCNTL n at 0x00A10004 + 4n) is set to the McASP's input.
 */
static void test_router(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -display none");
    const uint64_t muxcntl = 0x00a10004;

    qtest_irq_intercept_out(qts, "/machine/soc/main2mcu-lvl-intr");
    for (int n = 0; n < NINST; n++) {
        qtest_writel(qts, muxcntl + 4 * (2 * n), (1u << 16) | (176 + 2 * n));
        qtest_writel(qts, muxcntl + 4 * (2 * n + 1),
                     (1u << 16) | (177 + 2 * n));
    }
    for (int n = 0; n < NINST; n++) {
        g_assert_false(qtest_get_irq(qts, 2 * n));
        wr(qts, n, XGBLCTL, XSRCLR);
        wr(qts, n, XINTCTL, XDATA);
        g_assert_true(qtest_get_irq(qts, 2 * n));
        g_assert_false(qtest_get_irq(qts, 2 * n + 1));
        for (int m = n + 1; m < NINST; m++) {
            g_assert_false(qtest_get_irq(qts, 2 * m));
        }
        wr(qts, n, XINTCTL, 0);
        g_assert_false(qtest_get_irq(qts, 2 * n));
    }
    qtest_quit(qts);
}

/* ---------------- the data path ---------------- */


/*
 * AUXCLK 24.576 MHz / 24 (HCLKXDIV 23) = 1.024 MHz ACLKX, a 32-bit slot
 * 31.25 us (ACLKXCTL CLKXM 1, CLKXDIV 0, ASYNC 0: the receiver runs on
 * the transmit clock and frame sync)
 */
#define SLOT_NS         31250

/*
 * MCASP@n, I2S-like: 2-slot TDM (XMOD 2), both slots active, 32-bit
 * slots, MSB first (XRVRS/RRVRS), full masks; serializer 0 transmits to
 * serializer 1 in loopback (DLBEN, ORD 1). Clocks and serializers out of
 * reset as TI's Linux does it (davinci-mcasp.c mcasp_start_tx()); the
 * state machines and frame sync are left to the caller.
 */
static void dp_setup(QTestState *qts, int n, bool fifo)
{
    wr(qts, n, SRCTL(0), 0x1);
    wr(qts, n, SRCTL(1), 0x2);
    wr(qts, n, DLBCTL, 0x7);                /* DLBEN, ORD 1, MODE 1 */
    wr(qts, n, ACLKXCTL, 0x20);             /* CLKXM 1, ASYNC 0 */
    wr(qts, n, AHCLKXCTL, 0x8000 | 23);
    wr(qts, n, AFSXCTL, (2 << 7) | 0x2);
    wr(qts, n, AFSRCTL, (2 << 7) | 0x2);
    wr(qts, n, XTDM, 0x3);
    wr(qts, n, RTDM, 0x3);
    wr(qts, n, XFMT, 0x80f0);
    wr(qts, n, RFMT, 0x80f0);
    wr(qts, n, XMASK, 0xffffffff);
    wr(qts, n, RMASK, 0xffffffff);
    /*
     * clock checks that pass: AHCLKX 1.024 MHz, 7812 interface clocks per
     * 32 periods, / 256 (XPS 8) = 30; AHCLKR 24.576 MHz (reset), 325, / 4
     * (RPS 2) = 81
     */
    wr(qts, n, XCLKCHK, 0x00301008);
    wr(qts, n, RCLKCHK, 0x00604002);
    if (fifo) {
        wr(qts, n, WFIFOCTL, FIFO_ENA | (4 << 8) | 1);
        wr(qts, n, RFIFOCTL, FIFO_ENA | (4 << 8) | 1);
    }
    wr(qts, n, XGBLCTL, 0x300);             /* XHCLKRST, XCLKRST */
    wr(qts, n, RGBLCTL, 0x3);
    wr(qts, n, RGBLCTL, 0x7);               /* RSRCLR */
}

static void dp_run(QTestState *qts, int n)
{
    wr(qts, n, RGBLCTL, 0xf);               /* RSMRST */
    wr(qts, n, XGBLCTL, 0xf00);             /* XSRCLR, XSMRST */
    wr(qts, n, XGBLCTL, 0x1f00);            /* XFRST: the slots run */
}

static void slot(QTestState *qts)
{
    qtest_clock_step(qts, SLOT_NS);
}

/*
 * The DATA port, the serializers and the slots, by the CPU
 * (12.5.2.3.11.1.3, 12.5.2.3.16): a word written at the DATA port goes
 * out in the next active slot and, in loopback, comes back at the DATA
 * port; XSLOT/RSLOT count the 2-slot frame, XSTAFRM at slot 0, XLAST at
 * slot 1; an unwritten slot underruns (zeros go out), an unread one
 * overruns; one word too many is XDMAERR, one read too many RDMAERR;
 * XINT follows the enabled error flags.
 */
static void test_dataport(void)
{
    QTestState *qts = start();

    /* in reset: the DATA port drops a write, a read gives 0, no flags */
    qtest_writel(qts, DAT(0), 0x11111111);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    g_assert_cmphex(rd(qts, 0, RSTAT), ==, 0);

    dp_setup(qts, 0, false);
    wr(qts, 0, XGBLCTL, 0x700);             /* XSRCLR: ser 0 ready */
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, XDATA);
    /* XBUSEL 0: a CFG write of XBUF0 is ignored */
    wr(qts, 0, XBUF(0), 0xdeadbeef);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0x1 | XRDY);
    qtest_writel(qts, DAT(0), 0x12345678);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0x1);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    /* nothing moves before the frame sync generator runs */
    qtest_clock_step(qts, 10 * SLOT_NS);
    g_assert_cmphex(rd(qts, 0, XSLOT), ==, 0x17f);
    g_assert_cmphex(rd(qts, 0, SRCTL(1)), ==, 0x2);

    dp_run(qts, 0);
    slot(qts);                              /* slot 0 */
    g_assert_cmphex(rd(qts, 0, XSLOT), ==, 0);
    g_assert_cmphex(rd(qts, 0, RSLOT), ==, 0);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, XDATA | STAFRM);
    g_assert_cmphex(rd(qts, 0, RSTAT), ==, XDATA | STAFRM);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0x1 | XRDY);
    g_assert_cmphex(rd(qts, 0, SRCTL(1)), ==, 0x2 | RRDY);
    wr(qts, 0, XSTAT, 0xff);
    wr(qts, 0, RSTAT, 0xff);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x12345678);
    g_assert_cmphex(rd(qts, 0, SRCTL(1)), ==, 0x2);
    qtest_writel(qts, DAT(0), 0xcafef00d);

    slot(qts);                              /* slot 1, the frame's last */
    g_assert_cmphex(rd(qts, 0, XSLOT), ==, 1);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, XDATA | LAST);
    g_assert_cmphex(rd(qts, 0, RSTAT), ==, XDATA | LAST);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0xcafef00d);
    /* one read too many: RDMAERR, RERR */
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0);
    g_assert_cmphex(rd(qts, 0, RSTAT) & (DMAERR | ERR), ==, DMAERR | ERR);
    /* one word now, a second too many: XDMAERR */
    qtest_writel(qts, DAT(0), 0x0000abcd);
    qtest_writel(qts, DAT(0), 0x0000ffff);
    g_assert_cmphex(rd(qts, 0, XSTAT) & (DMAERR | ERR), ==, DMAERR | ERR);
    wr(qts, 0, XSTAT, 0xff);
    wr(qts, 0, RSTAT, 0xff);

    /* slot 0 of frame 2: 0xabcd goes out; then nothing written: underrun */
    wr(qts, 0, XINTCTL, UNDRN);
    slot(qts);
    g_assert_cmphex(rd(qts, 0, XSLOT), ==, 0);
    g_assert_cmphex(rd(qts, 0, XSTAT) & UNDRN, ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_TX(0)));
    slot(qts);
    g_assert_cmphex(rd(qts, 0, XSTAT) & (UNDRN | ERR), ==, UNDRN | ERR);
    g_assert_true(qtest_get_irq(qts, SPI_TX(0)));
    /* the receiver was not read: overrun, the newest word kept (zeros) */
    wr(qts, 0, RINTCTL, UNDRN);
    g_assert_cmphex(rd(qts, 0, RSTAT) & (UNDRN | ERR), ==, UNDRN | ERR);
    g_assert_true(qtest_get_irq(qts, SPI_RX(0)));
    g_assert_cmphex(rd(qts, 0, RBUF(1)), ==, 0);
    wr(qts, 0, XSTAT, UNDRN);
    g_assert_false(qtest_get_irq(qts, SPI_TX(0)));

    /* the state machine back in reset: XSLOT 383 again, no more slots */
    wr(qts, 0, XGBLCTL, 0x300);
    wr(qts, 0, RGBLCTL, 0x3);
    g_assert_cmphex(rd(qts, 0, XSLOT), ==, 0x17f);
    g_assert_cmphex(rd(qts, 0, RSLOT), ==, 0);
    wr(qts, 0, XSTAT, 0xff);
    qtest_clock_step(qts, 10 * SLOT_NS);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    qtest_quit(qts);
}

/*
 * The format units (12.5.2.3.5): 16-bit words in 32-bit slots, left
 * justified, MSB first, as TI's Linux sets them (davinci_config_channel_
 * size(): XROT 16 bits, RROT 16 bits, masks 0xffff): the word comes back;
 * XPAD 1 pads the masked bits with ones, which RMASK drops again; with
 * RMASK all ones the pad shows below the word after the receive rotate.
 */
static void test_format(void)
{
    QTestState *qts = start();

    dp_setup(qts, 0, false);
    wr(qts, 0, XFMT, 0x80f4 | (1 << 13));   /* XROT 4: 16 bits, XPAD 1 */
    wr(qts, 0, RFMT, 0x80f4);
    wr(qts, 0, XMASK, 0xffff);
    wr(qts, 0, RMASK, 0xffff);
    wr(qts, 0, XGBLCTL, 0x700);
    qtest_writel(qts, DAT(0), 0xaaaa1234);
    dp_run(qts, 0);
    slot(qts);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x1234);
    wr(qts, 0, RMASK, 0xffffffff);
    qtest_writel(qts, DAT(0), 0x00008001);
    slot(qts);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0xffff8001);
    /* LSB first both ways, no rotate: the word as written */
    wr(qts, 0, XFMT, 0x00f0);
    wr(qts, 0, RFMT, 0x00f0);
    wr(qts, 0, XMASK, 0xffffffff);
    qtest_writel(qts, DAT(0), 0x87654321);
    slot(qts);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x87654321);
    /* 16-bit slots, MSB first, no rotate either way: the low half */
    wr(qts, 0, XFMT, 0x8074 | (0 << 13));
    wr(qts, 0, RFMT, 0x8070);
    qtest_writel(qts, DAT(0), 0x0000beef);
    slot(qts);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0xbeef);
    qtest_quit(qts);
}

/*
 * The Write FIFO (12.5.2.3.12.1; sheets WFIFOCTL, WFIFOSTS): enabling it
 * asks the host at once (one AXEVT); a further request once WNUMEVT
 * words have come and there is room; XSRCLR's request takes WNUMDMA words
 * into the serializer; each slot one more; a full FIFO drops a word;
 * WENA 0 flushes. AXEVT ("dma-tx") is counted at the McASP's output.
 */
static void test_wfifo(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-display none");
    const char *path = "/machine/soc/mcasp0";

    qtest_irq_intercept_out_named(qts, path, "dma-tx");
    dp_setup(qts, 0, false);
    wr(qts, 0, WFIFOCTL, (4 << 8) | 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);
    wr(qts, 0, WFIFOCTL, FIFO_ENA | (4 << 8) | 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, DAT(0), 0x100 + i);
    }
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 3);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    qtest_writel(qts, DAT(0), 0x103);       /* the 4th word: next event */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    /* XSRCLR: the McASP's request takes WNUMDMA (1) word */
    wr(qts, 0, XGBLCTL, 0x700);
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 3);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0x1);
    g_assert_cmphex(rd(qts, 0, XSTAT), ==, 0);
    dp_run(qts, 0);
    for (int i = 0; i < 4; i++) {
        slot(qts);
        g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x100 + i);
    }
    /* empty after the 4th slot's refill attempt: ser 0 waits (XRDY) */
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 0);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0x1 | XRDY);
    g_assert_cmphex(rd(qts, 0, XSTAT) & UNDRN, ==, 0);
    /* a word arrives before the next slot: the waiting request takes it */
    qtest_writel(qts, DAT(0), 0x200);
    g_assert_cmphex(rd(qts, 0, SRCTL(0)), ==, 0x1);
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 0);
    slot(qts);
    g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x200);
    slot(qts);                              /* nothing came: underrun */
    g_assert_cmphex(rd(qts, 0, XSTAT) & UNDRN, ==, UNDRN);

    /* stopped, then 70 words into the FIFO: 64 kept, the rest dropped */
    wr(qts, 0, XGBLCTL, 0x300);
    for (int i = 0; i < 70; i++) {
        qtest_writel(qts, DAT(0), i);
    }
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 0x40);
    g_assert_cmphex(rd(qts, 0, XSTAT) & DMAERR, ==, 0);
    /* WENA 0 flushes; XBUSEL 1: the DATA port's writes are ignored */
    wr(qts, 0, WFIFOCTL, (4 << 8) | 1);
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 0);
    wr(qts, 0, XFMT, 0x80f8);
    wr(qts, 0, WFIFOCTL, FIFO_ENA | (4 << 8) | 1);
    qtest_writel(qts, DAT(0), 1);
    g_assert_cmphex(rd(qts, 0, WFIFOSTS), ==, 0);
    qtest_quit(qts);
}

/*
 * The Read FIFO (12.5.2.3.12.2): each slot's word goes in (RNUMDMA 1);
 * AREVT ("dma-rx") once RNUMEVT (4) words are in, the next once those 4
 * are read and 4 more are in; a full FIFO leaves the receiver's word
 * waiting (RRDY) and the next slot overruns; RENA 0 flushes.
 */
static void test_rfifo(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-display none");

    qtest_irq_intercept_out_named(qts, "/machine/soc/mcasp0", "dma-rx");
    dp_setup(qts, 0, false);
    wr(qts, 0, RFIFOCTL, FIFO_ENA | (4 << 8) | 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);
    wr(qts, 0, XGBLCTL, 0x700);
    dp_run(qts, 0);
    for (int i = 0; i < 6; i++) {
        qtest_writel(qts, DAT(0), 0x300 + i);
        slot(qts);
        g_assert_cmphex(rd(qts, 0, RFIFOSTS), ==, i + 1);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, i >= 3);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x300 + i);
    }
    /* 2 left, below RNUMEVT: no event yet */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    qtest_writel(qts, DAT(0), 0x306);
    slot(qts);
    qtest_writel(qts, DAT(0), 0x307);
    slot(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    for (int i = 4; i < 8; i++) {
        g_assert_cmphex(qtest_readl(qts, DAT(0)), ==, 0x300 + i);
    }
    /* fill it: 64 words, then one waits in RBUF1, then an overrun */
    wr(qts, 0, RSTAT, 0xff);
    wr(qts, 0, XSTAT, 0xff);
    for (int i = 0; i < 66; i++) {
        slot(qts);
    }
    g_assert_cmphex(rd(qts, 0, RFIFOSTS), ==, 0x40);
    g_assert_cmphex(rd(qts, 0, SRCTL(1)), ==, 0x2 | RRDY);
    g_assert_cmphex(rd(qts, 0, RSTAT) & UNDRN, ==, UNDRN);
    /* RENA 0 flushes */
    wr(qts, 0, RFIFOCTL, (4 << 8) | 1);
    g_assert_cmphex(rd(qts, 0, RFIFOSTS), ==, 0);
    qtest_quit(qts);
}

/*
 * Without the AFIFO the McASP asks the PDMA itself (12.5.2.3.14): one
 * AXEVT at XSRCLR and one per slot that moved data, none in an inactive
 * slot (XTDM bit 1 clear) and none with XDATDMA set.
 */
static void test_dma_events(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off "
                                 "-display none");

    qtest_irq_intercept_out_named(qts, "/machine/soc/mcasp0", "dma-tx");
    dp_setup(qts, 0, false);
    wr(qts, 0, XTDM, 0x1);
    wr(qts, 0, XGBLCTL, 0x700);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    qtest_writel(qts, DAT(0), 1);
    dp_run(qts, 0);
    slot(qts);                              /* slot 0: moved */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    qtest_writel(qts, DAT(0), 2);
    slot(qts);                              /* slot 1: inactive */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    slot(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 3);
    wr(qts, 0, XEVTCTL, 1);
    slot(qts);
    slot(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 3);
    qtest_quit(qts);
}

/*
 * Clock failure detection (12.5.2.3.16.6): with the high-frequency divider
 * out of reset, 32 AHCLKX periods after a change the interface clocks
 * (250 MHz) counted, prescaled, land in XCNT and XCKFAIL rises outside
 * XMIN..XMAX; a W1C of XCKFAIL starts the next measurement. AHCLKX
 * 24.576 MHz / 6 (HCLKXDIV 5) = 4.096 MHz: 32 periods 7812 ns, 1953
 * counts, / 16 (XPS 4) = 122 (7Ah).
 */
#define CHK_NS          7813

static void test_clkchk(void)
{
    QTestState *qts = start();

    wr(qts, 1, AHCLKXCTL, 0x8005);
    wr(qts, 1, XCLKCHK, 0x00807004);        /* XMAX 80h, XMIN 70h, /16 */
    wr(qts, 1, XINTCTL, CKFAIL);
    qtest_clock_step(qts, 4 * CHK_NS);      /* divider in reset: no check */
    g_assert_cmphex(rd(qts, 1, XCLKCHK), ==, 0x00807004);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, 0);
    wr(qts, 1, XGBLCTL, 0x200);             /* XHCLKRST */
    qtest_clock_step(qts, CHK_NS);
    g_assert_cmphex(rd(qts, 1, XCLKCHK), ==, 0x7a807004);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_TX(1)));
    /* XMAX below the count: XCKFAIL, XERR, the interrupt */
    wr(qts, 1, XCLKCHK, 0x00797004);
    qtest_clock_step(qts, CHK_NS);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, ERR | CKFAIL);
    g_assert_true(qtest_get_irq(qts, SPI_TX(1)));
    /* W1C: the next measurement sets it again */
    wr(qts, 1, XSTAT, CKFAIL);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_TX(1)));
    qtest_clock_step(qts, CHK_NS);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, ERR | CKFAIL);
    /* in range again */
    wr(qts, 1, XCLKCHK, 0x00807004);
    wr(qts, 1, XSTAT, CKFAIL);
    qtest_clock_step(qts, CHK_NS);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, 0);
    /* a count above 255 reads FFh and fails against any XMAX */
    wr(qts, 1, XCLKCHK, 0x00ff0000);
    qtest_clock_step(qts, CHK_NS);
    g_assert_cmphex(rd(qts, 1, XCLKCHK), ==, 0xffff0000);
    g_assert_cmphex(rd(qts, 1, XSTAT), ==, ERR | CKFAIL);
    /* receive: AHCLKR 24.576 MHz (reset), 32 periods 1302 ns, 325 / 2 */
    wr(qts, 1, RCLKCHK, 0x00ff0001);
    wr(qts, 1, RGBLCTL, 0x2);               /* RHCLKRST */
    qtest_clock_step(qts, 1400);
    g_assert_cmphex(rd(qts, 1, RCLKCHK), ==, 0xa2ff0001);
    g_assert_cmphex(rd(qts, 1, RSTAT), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcasp/reset", test_reset);
    qtest_add_func("/j784s4-mcasp/regs", test_regs);
    qtest_add_func("/j784s4-mcasp/gblctl", test_gblctl);
    qtest_add_func("/j784s4-mcasp/xdata", test_xdata);
    qtest_add_func("/j784s4-mcasp/stat", test_stat);
    qtest_add_func("/j784s4-mcasp/irq", test_irq);
    qtest_add_func("/j784s4-mcasp/gpio", test_gpio);
    qtest_add_func("/j784s4-mcasp/pin-lines", test_pin_lines);
    qtest_add_func("/j784s4-mcasp/widths", test_widths);
    qtest_add_func("/j784s4-mcasp/system-reset", test_system_reset);
    qtest_add_func("/j784s4-mcasp/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-mcasp/idle", test_idle);
    qtest_add_func("/j784s4-mcasp/router", test_router);
    qtest_add_func("/j784s4-mcasp/dataport", test_dataport);
    qtest_add_func("/j784s4-mcasp/format", test_format);
    qtest_add_func("/j784s4-mcasp/wfifo", test_wfifo);
    qtest_add_func("/j784s4-mcasp/rfifo", test_rfifo);
    qtest_add_func("/j784s4-mcasp/dma-events", test_dma_events);
    qtest_add_func("/j784s4-mcasp/clkchk", test_clkchk);
    return g_test_run();
}
