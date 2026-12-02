/*
 * QTest: TI J784S4 TRM chapter 1 (Introduction) feature lines by
 * behaviour, those modelled
 * that had no case: device identification (1.3, Table 1-2), the I2C
 * (1.2.18), UART (1.2.21) and Timer (1.2.34) feature lists.
 *
 * Sources: TRM SPRUJ52E 1.3 Table 1-2 (WKUP_CTRL_MMR_CFG0_JTAGID 4300
 * 0014h: VARIANT 0, PARTNO BB80h, MFG 17h, LSB 1; JTAG_USER_ID 4300 0018h
 * PKG 5 = J784S4 ALY, 7 = J742S2 AND); 1.2.18 (standard/fast mode, 7-bit
 * addressing, built-in FIFOs of 8 to 64 bytes, 8-bit-wide data access);
 * 1.2.21 (dual 64-byte FIFOs, up to 3.6 Mbps with the 48 MHz functional
 * clock); 1.2.34 (Timer: free-running 32-bit upward counter, 1 ms tick
 * with a 32.768 kHz functional clock, interrupts on overflow, compare and
 * capture, auto-reload, 2^n divider n = 0-8, on-the-fly read/write);
 * register workbook J784S4_Registers_Public_20250808 sheets 76 (TIMER0_
 * CLKSEL value 7 LFXOSC_CLKOUT, TIMER0_CTRL CAP_SEL), 131 (I2C BUFSTAT
 * FIFODEPTH), 241 (TIMER0), 243 (UART0).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define US                  1000LL
#define MS                  1000000LL
#define SEC                 1000000000LL

/* ---- 1.3 Device identification ---- */

#define WKUP_JTAGID         0x43000014ULL
#define WKUP_JTAG_USER_ID   0x43000018ULL

static void check_ids(const char *machine, uint32_t pkg, uint32_t dev_id)
{
    QTestState *qts = qtest_initf("-machine %s,ctrlmmr-lock=off", machine);
    uint32_t id = qtest_readl(qts, WKUP_JTAGID);
    uint32_t uid = qtest_readl(qts, WKUP_JTAG_USER_ID);

    g_assert_cmphex(id >> 28, ==, 0x0);             /* VARIANT: SR1.0 */
    g_assert_cmphex((id >> 12) & 0xffff, ==, 0xbb80);   /* PARTNO */
    g_assert_cmphex((id >> 1) & 0x7ff, ==, 0x17);   /* MFG: TI */
    g_assert_cmphex(id & 1, ==, 1);                 /* LSB: always 1 */
    g_assert_cmphex(uid & 7, ==, pkg);              /* PKG */
    g_assert_cmphex(uid >> 16, ==, dev_id);         /* DEVICE_ID */
    /* Both read-only, even with the partitions unlocked */
    qtest_writel(qts, WKUP_JTAGID, 0);
    qtest_writel(qts, WKUP_JTAG_USER_ID, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAGID), ==, id);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, uid);
    qtest_quit(qts);
}

static void test_device_id(void)
{
    check_ids("j784s4-evm", 5, 0x2bc0);     /* TDA4VH88, ALY 31 mm */
    check_ids("j742s2-evm", 7, 0x2b25);     /* J742S2, AND 27 mm */
}

/* ---- 1.2.34 Timer (main_timer0 on LFXOSC, 32.768 kHz) ---- */

#define TIMER0              0x02400000ULL
#define CTRL_MMR0           0x00100000ULL
#define TIMER0_CTRL         (CTRL_MMR0 + 0x4200)
#define TIMER0_CLKSEL       (CTRL_MMR0 + 0x8100)
#define CLKSEL_LFXOSC       7

#define IRQSTATUS_RAW       0x24
#define IRQSTATUS           0x28
#define IRQSTATUS_SET       0x2c
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TMAR                0x4c
#define TCAR1               0x50
#define TPIR                0x5c
#define TNIR                0x60
#define TOCR                0x68
#define TOWR                0x6c

#define IRQ_MAT             (1u << 0)
#define IRQ_OVF             (1u << 1)
#define IRQ_TCAR            (1u << 2)
#define ST                  (1u << 0)
#define AR                  (1u << 1)
#define PTV(n)              ((n) << 2)
#define PRE                 (1u << 5)
#define CE                  (1u << 6)
#define TCM(n)              ((n) << 8)
#define GPO_CFG             (1u << 14)

static uint32_t trd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, TIMER0 + off);
}

static void twr(QTestState *qts, uint32_t off, uint32_t val)
{
    qtest_writel(qts, TIMER0 + off, val);
}

#define assert_near(v, want) do {                                       \
        uint32_t v_ = (v), w_ = (want);                                 \
        g_assert_cmpuint(v_, >=, w_ - 1);                               \
        g_assert_cmpuint(v_, <=, w_ + 1);                               \
    } while (0)

static void test_timer(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t v;

    /* Partition 2's lock keys (not modelled: logged, harmless) */
    qtest_writel(qts, CTRL_MMR0 + 0x9008, 0x68ef3490);
    qtest_writel(qts, CTRL_MMR0 + 0x900c, 0xd172bc5a);
    qtest_writel(qts, TIMER0_CLKSEL, CLKSEL_LFXOSC);
    g_assert_cmphex(qtest_readl(qts, TIMER0_CLKSEL), ==, CLKSEL_LFXOSC);

    /* Free-running upward counter: 32768 counts a second */
    twr(qts, TCRR, 0);
    twr(qts, TCLR, ST);
    qtest_clock_step(qts, SEC);
    assert_near(trd(qts, TCRR), 32768);
    /* On-the-fly write and read while counting */
    twr(qts, TCRR, 0x1000);
    qtest_clock_step(qts, SEC / 2);
    assert_near(trd(qts, TCRR), 0x1000 + 16384);
    g_assert_cmphex(trd(qts, TCLR) & ST, ==, ST);

    /* Divider 2^(PTV + 1) with PRE: PTV 7 is 2^8, PTV 0 is 2^1 */
    twr(qts, TCLR, 0);
    twr(qts, TCRR, 0);
    twr(qts, TCLR, ST | PRE | PTV(7));
    qtest_clock_step(qts, SEC);
    assert_near(trd(qts, TCRR), 128);
    twr(qts, TCLR, 0);
    twr(qts, TCRR, 0);
    twr(qts, TCLR, ST | PRE | PTV(0));
    qtest_clock_step(qts, SEC);
    assert_near(trd(qts, TCRR), 16384);
    twr(qts, TCLR, 0);

    /* Overflow interrupt with auto-reload from TLDR */
    twr(qts, IRQSTATUS_SET, IRQ_OVF | IRQ_MAT | IRQ_TCAR);
    twr(qts, TLDR, 0xffffffff - 31);
    twr(qts, TCRR, 0xffffffff - 31);
    twr(qts, TCLR, ST | AR);
    qtest_clock_step(qts, 900 * US);                /* 29.5 counts */
    g_assert_cmphex(trd(qts, IRQSTATUS), ==, 0);
    qtest_clock_step(qts, 100 * US);                /* 32.8 counts */
    g_assert_cmphex(trd(qts, IRQSTATUS), ==, IRQ_OVF);
    v = trd(qts, TCRR);
    g_assert_cmphex(v, >=, 0xffffffff - 31);        /* reloaded */
    g_assert_cmphex(trd(qts, TCLR) & ST, ==, ST);   /* and running */
    twr(qts, TCLR, 0);
    twr(qts, IRQSTATUS, 0x7);

    /* Compare interrupt at TMAR */
    twr(qts, TCRR, 0);
    twr(qts, TMAR, 100);
    twr(qts, TCLR, ST | CE);
    qtest_clock_step(qts, 3000 * US);               /* 98.3 counts */
    g_assert_cmphex(trd(qts, IRQSTATUS), ==, 0);
    qtest_clock_step(qts, 100 * US);                /* 101.6 counts */
    g_assert_cmphex(trd(qts, IRQSTATUS), ==, IRQ_MAT);
    twr(qts, TCLR, 0);
    twr(qts, IRQSTATUS, 0x7);

    /* Capture interrupt from the dedicated input (CAP_SEL: TIMERIO5) */
    qtest_writel(qts, TIMER0_CTRL, 5);
    twr(qts, TCRR, 0);
    twr(qts, TCLR, ST | GPO_CFG | TCM(1));
    qtest_clock_step(qts, 10 * MS);                 /* 327.7 counts */
    qtest_set_irq_in(qts, "/machine/soc", "timer-io", 5, 1);
    g_assert_cmphex(trd(qts, IRQSTATUS), ==, IRQ_TCAR);
    assert_near(trd(qts, TCAR1), 328);
    qtest_set_irq_in(qts, "/machine/soc", "timer-io", 5, 0);
    twr(qts, TCLR, 0);
    twr(qts, IRQSTATUS, 0x7);

    /*
     * The 1 ms tick: TLDR FFFFFFE0h, TPIR 232000, TNIR -768000 give a
     * mean period of 32.768 counts; TOWR FFFFFFh holds the interrupt back,
     * TOCR counts the overflows: 1000 in one second.
     */
    twr(qts, TLDR, 0xffffffe0);
    twr(qts, TCRR, 0xffffffe0);
    twr(qts, TPIR, 232000);
    twr(qts, TNIR, (uint32_t)-768000);
    twr(qts, TOWR, 0xffffff);
    twr(qts, TOCR, 0);
    twr(qts, TCLR, ST | AR);
    qtest_clock_step(qts, SEC - 1);
    v = trd(qts, TOCR);
    g_assert_cmpuint(v, >=, 999);
    g_assert_cmpuint(v, <=, 1000);
    g_assert_cmphex(trd(qts, IRQSTATUS_RAW), ==, 0);
    qtest_quit(qts);
}

/* ---- 1.2.18 I2C (wkup_i2c0: PMIC-A at 48h) ---- */

#define I2C                 0x42120000ULL
#define I2C_IRQSTATUS_RAW   0x24
#define I2C_IRQSTATUS       0x28
#define I2C_SYSC            0x10
#define I2C_BUF             0x94
#define I2C_CNT             0x98
#define I2C_DATA            0x9c
#define I2C_CON             0xa4
#define I2C_SA              0xac
#define I2C_BUFSTAT         0xc0

#define ST_ARDY             (1 << 2)
#define ST_AERR             (1 << 7)
#define BUF_RXFIFO_CLR      (1 << 14)
#define BUF_TXFIFO_CLR      (1 << 6)
#define CON_EN              (1 << 15)
#define CON_MST             (1 << 10)
#define CON_TRX             (1 << 9)
#define CON_STP             (1 << 1)
#define CON_STT             (1 << 0)

#define PMIC                0x48
#define DEV_REV             0x01        /* TPS6594 DEV_REV reads 82h */

static uint16_t ird(QTestState *qts, uint32_t off)
{
    return qtest_readw(qts, I2C + off);
}

static void iwr(QTestState *qts, uint32_t off, uint16_t v)
{
    qtest_writew(qts, I2C + off, v);
}

static void check_i2c_fifo(unsigned depth, unsigned code)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm "
                                  "-global ti-k3-i2c.bus-timing=off "
                                  "-global ti-k3-i2c.fifo-depth=%u", depth);

    iwr(qts, I2C_SYSC, 2);
    iwr(qts, I2C_CON, CON_EN);
    g_assert_cmphex(ird(qts, I2C_BUFSTAT) >> 14, ==, code);  /* FIFODEPTH */
    /* The TX FIFO takes @depth bytes; one more is an access error */
    iwr(qts, I2C_BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    iwr(qts, I2C_IRQSTATUS, 0xffff);
    for (unsigned i = 0; i < depth; i++) {
        iwr(qts, I2C_DATA, i);
    }
    g_assert_cmphex(ird(qts, I2C_IRQSTATUS_RAW) & ST_AERR, ==, 0);
    iwr(qts, I2C_DATA, 0xff);
    g_assert_cmphex(ird(qts, I2C_IRQSTATUS_RAW) & ST_AERR, ==, ST_AERR);
    qtest_quit(qts);
}

static void test_i2c(void)
{
    QTestState *qts;

    /* Built-in FIFOs of 8 to 64 bytes (the device's own: 32, code 2) */
    check_i2c_fifo(8, 0);
    check_i2c_fifo(16, 1);
    check_i2c_fifo(64, 3);

    /*
     * A 7-bit addressed write of the register pointer, a repeated START
     * and a one-byte read, through the 8-bit DATA endpoint.
     */
    qts = qtest_init("-machine j784s4-evm -global ti-k3-i2c.bus-timing=off");
    iwr(qts, I2C_SYSC, 2);
    iwr(qts, I2C_CON, CON_EN);
    g_assert_cmphex(ird(qts, I2C_BUFSTAT) >> 14, ==, 2);
    iwr(qts, I2C_BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    iwr(qts, I2C_IRQSTATUS, 0xffff);
    iwr(qts, I2C_SA, PMIC);
    iwr(qts, I2C_CNT, 1);
    iwr(qts, I2C_CON, CON_EN | CON_MST | CON_TRX | CON_STT);
    iwr(qts, I2C_DATA, DEV_REV);
    g_assert_cmphex(ird(qts, I2C_IRQSTATUS_RAW) & ST_ARDY, ==, ST_ARDY);
    iwr(qts, I2C_IRQSTATUS, 0xffff);
    iwr(qts, I2C_CNT, 1);
    iwr(qts, I2C_CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(ird(qts, I2C_DATA), ==, 0x82);
    g_assert_cmphex(ird(qts, I2C_IRQSTATUS_RAW) & (ST_ARDY | ST_AERR), ==,
                    ST_ARDY);
    qtest_quit(qts);
}

/* ---- 1.2.21 UART (main_uart8, serial_hd(0), 48 MHz) ---- */

#define UART                0x02880000ULL

enum {
    RHR = 0x00, THR = 0x00, DLL = 0x00, IER = 0x04, DLH = 0x04,
    FCR = 0x08, EFR = 0x08, LCR = 0x0c, MCR = 0x10, LSR = 0x14,
    MDR1 = 0x20, RXFIFO_LVL = 0x64,
};

static void ub(QTestState *qts, unsigned off, uint8_t v)
{
    qtest_writel(qts, UART + off, v);
}

static uint8_t urb(QTestState *qts, unsigned off)
{
    return qtest_readl(qts, UART + off);
}

static void test_uart(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-intro-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/con", dir);
    g_autofree char *in = g_strdup_printf("%s.in", path);
    g_autofree char *out = g_strdup_printf("%s.out", path);
    QTestState *qts;
    int fin, fout;
    uint8_t buf[4];
    ssize_t r;

    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    qts = qtest_initf("-machine j784s4-evm -chardev pipe,id=con,path=%s "
                      "-serial chardev:con", path);
    fin = open(in, O_WRONLY | O_NONBLOCK);
    fout = open(out, O_RDONLY | O_NONBLOCK);
    g_assert_cmpint(fin, >=, 0);
    g_assert_cmpint(fout, >=, 0);

    /*
     * 3.6 Mbps from the 48 MHz functional clock: divisor 1 in 13x mode,
     * 3.692 Mbaud; an 8N1 character is 10 bits, 2.708 us.
     */
    ub(qts, LCR, 0x80);
    ub(qts, DLL, 1);
    ub(qts, DLH, 0);
    ub(qts, LCR, 0xbf);
    ub(qts, EFR, 0x10);                 /* ENHANCED_EN */
    ub(qts, LCR, 0x03);
    ub(qts, FCR, 0x07);
    ub(qts, MDR1, 3);                   /* UART 13x */
    g_assert_cmphex(urb(qts, LSR) & 0x60, ==, 0x60);
    ub(qts, THR, 'x');
    g_assert_cmphex(urb(qts, LSR) & 0x60, ==, 0x20);
    qtest_clock_step(qts, 2600);
    g_assert_cmphex(urb(qts, LSR) & 0x60, ==, 0x20);
    qtest_clock_step(qts, 250);
    g_assert_cmphex(urb(qts, LSR) & 0x60, ==, 0x60);
    urb(qts, IER);                      /* a turn of the main loop */
    r = read(fout, buf, sizeof(buf));
    g_assert_cmpint(r, ==, 1);
    g_assert_cmphex(buf[0], ==, 'x');

    /* A 64-byte receive FIFO: 64 characters in loopback, no overrun */
    ub(qts, MCR, 0x10);
    ub(qts, FCR, 0x07);
    for (int i = 0; i < 64; i++) {
        ub(qts, THR, i + 1);
    }
    qtest_clock_step(qts, MS);          /* 64 x 2.708 us = 173 us */
    g_assert_cmpuint(urb(qts, RXFIFO_LVL), ==, 64);
    g_assert_cmphex(urb(qts, LSR) & 0x03, ==, 0x01);    /* data, no OE */
    for (int i = 0; i < 64; i++) {
        g_assert_cmphex(urb(qts, RHR), ==, i + 1);
    }
    g_assert_cmpuint(urb(qts, RXFIFO_LVL), ==, 0);
    g_assert_cmphex(urb(qts, LSR) & 0x01, ==, 0);

    close(fin);
    close(fout);
    qtest_quit(qts);
    unlink(in);
    unlink(out);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-intro-behav/device-id", test_device_id);
    qtest_add_func("/j784s4-intro-behav/timer", test_timer);
    qtest_add_func("/j784s4-intro-behav/i2c", test_i2c);
    qtest_add_func("/j784s4-intro-behav/uart", test_uart);
    return g_test_run();
}
