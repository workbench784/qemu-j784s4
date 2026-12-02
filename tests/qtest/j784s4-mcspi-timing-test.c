/*
 * QTest: J784S4 McSPI (ti-mcspi) word timing and arbitration in virtual
 * time, the PSC's module reset, and SYST.SSB, against TI TRM SPRUJ52E
 * 12.1.5 and the register workbook sheet 157:
 * - a word takes its bits' SPICLK periods (12.1.5.3.3.8, Table 12-35:
 *   FCLK 50 MHz / 2^CLKD; 12.1.5.3.3.8.1, CLKG: / (EXTCLK:CLKD + 1));
 * - the start bit is one more period (12.1.5.3.3.6);
 * - automatic chip select adds TCS + 0.5 periods at each end
 *   (12.1.5.3.3.7, Figure 12-39);
 * - INITDLY's 4/8/16/32 periods before the first word after the enable,
 *   single-channel mode only (12.1.5.3.6.5);
 * - one shift register, round-robin (12.1.5.3.3.2), TXn_UNDERFLOW for a
 *   channel passed over with an empty TX register (rule 2);
 * - EOT is cleared when the shift register is loaded, not at the TX write
 *   (sheet 157 CHSTAT[2]);
 * - a word under way ends although its channel was disabled (TI Linux
 *   spi-omap2-mcspi.c, turbo receive);
 * - LPSC 41 / 42 of MAIN_PSC_0 reset MCSPI0-3 / MCSPI4-7 (5.3 Table 5-28);
 * - the "bit-timing" property off: words end at once;
 * - a word under way survives a migration.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SPI(n)          (0x02100000ULL + 0x10000ULL * (n))
#define SPI0            SPI(0)

#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
#define SYST            0x124
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))

#define MOD_SINGLE      (1u << 0)
#define MOD_MS          (1u << 2)
#define MOD_SYSTEST     (1u << 3)
#define MOD_INITDLY(n)  ((uint32_t)(n) << 4)

#define CLKD(n)         ((uint32_t)(n) << 2)
#define WL(bits)        (((uint32_t)(bits) - 1) << 7)
#define TRM_RX          (1u << 12)
#define TRM_TX          (2u << 12)
#define PINS            (3u << 17)      /* IS, DPE1: the reset pins */
#define TURBO           (1u << 19)
#define FORCE           (1u << 20)
#define SBE             (1u << 23)
#define TCS(n)          ((uint32_t)(n) << 25)
#define CLKG            (1u << 29)
#define EXTCLK(n)       ((uint32_t)(n) << 8)

#define ST_RXS          (1u << 0)
#define ST_TXS          (1u << 1)
#define ST_EOT          (1u << 2)

#define I_TXE(n)        (1u << (4 * (n)))
#define I_TXU(n)        (1u << (4 * (n) + 1))
#define I_RXF(n)        (1u << (4 * (n) + 2))
#define IRQ_ALL         0x0003777fu

#define FCLK_NS         20      /* 50 MHz (Table 12-35) */

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init(
        "-machine j784s4-evm "
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=c3 "
        "-device spi-logger,id=l1,bus=main_spi0,cs=1,pattern=5a");

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    return qts;
}

/*
 * A word written now on channel ch ends after exactly ns: EOT is 0 one
 * nanosecond before and 1 at ns.
 */
static void word_takes(QTestState *qts, int ch, uint32_t word, uint64_t ns)
{
    wr(qts, SPI0, TX(ch), word);
    g_assert_false(rd(qts, SPI0, CHSTAT(ch)) & ST_EOT);
    qtest_clock_step(qts, ns - 1);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(ch)) & (ST_EOT | ST_RXS), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(ch)) & (ST_EOT | ST_RXS), ==,
                    ST_EOT | ST_RXS);
    (void)rd(qts, SPI0, RX(ch));
}

/* bits x 2^CLKD x 20 ns, every CLKD and some word lengths */
static void test_clkd(void)
{
    static const unsigned wls[] = { 4, 8, 13, 16, 32 };
    QTestState *qts = start();

    for (unsigned clkd = 0; clkd < 16; clkd++) {
        for (unsigned i = 0; i < ARRAY_SIZE(wls); i++) {
            wr(qts, SPI0, CHCONF(0), PINS | WL(wls[i]) | CLKD(clkd) | FORCE);
            wr(qts, SPI0, CHCTRL(0), 1);
            word_takes(qts, 0, 0x55, (uint64_t)wls[i] * FCLK_NS << clkd);
            wr(qts, SPI0, CHCTRL(0), 0);
        }
    }
    qtest_quit(qts);
}

/* CLKG: the ratio is the 12-bit EXTCLK:CLKD + 1 */
static void test_clkg(void)
{
    static const struct { unsigned ext, clkd; } t[] = {
        { 0, 0 }, { 0, 1 }, { 0, 15 }, { 1, 0 }, { 0x12, 0x3 }, { 0xff, 0xf },
    };
    QTestState *qts = start();

    for (unsigned i = 0; i < ARRAY_SIZE(t); i++) {
        uint64_t ratio = ((t[i].ext << 4) | t[i].clkd) + 1;

        wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKG | CLKD(t[i].clkd));
        wr(qts, SPI0, CHCTRL(0), EXTCLK(t[i].ext) | 1);
        word_takes(qts, 0, 0xa5, 8 * ratio * FCLK_NS);
        wr(qts, SPI0, CHCTRL(0), EXTCLK(t[i].ext));
    }
    qtest_quit(qts);
}

/* the start bit: one more SPICLK period */
static void test_start_bit(void)
{
    QTestState *qts = start();

    wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(4) | SBE);
    wr(qts, SPI0, CHCTRL(0), 1);
    word_takes(qts, 0, 0x11, 9 * 16 * FCLK_NS);
    qtest_quit(qts);
}

/*
 * Automatic chip select (multi-channel mode): TCS + 0.5 periods before
 * the first clock edge and after the last; none in single-channel mode.
 */
static void test_tcs(void)
{
    QTestState *qts = start();

    for (unsigned tcs = 0; tcs < 4; tcs++) {
        wr(qts, SPI0, MODULCTRL, 0);
        wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(6) | TCS(tcs));
        wr(qts, SPI0, CHCTRL(0), 1);
        word_takes(qts, 0, 0x22, (8 + 2 * tcs + 1) * 64 * FCLK_NS);
        wr(qts, SPI0, CHCTRL(0), 0);
        wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
        wr(qts, SPI0, CHCTRL(0), 1);
        word_takes(qts, 0, 0x22, 8 * 64 * FCLK_NS);
        wr(qts, SPI0, CHCTRL(0), 0);
    }
    qtest_quit(qts);
}

/*
 * INITDLY 1-4: 4, 8, 16, 32 periods before the first word after the
 * enable, not before the second; 0 and the reserved 5-7: none; none in
 * multi-channel mode.
 */
static void test_initdly(void)
{
    static const unsigned cyc[8] = { 0, 4, 8, 16, 32, 0, 0, 0 };
    QTestState *qts = start();

    wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(5));
    for (unsigned d = 0; d < 8; d++) {
        wr(qts, SPI0, MODULCTRL, MOD_SINGLE | MOD_INITDLY(d));
        g_assert_cmphex(rd(qts, SPI0, MODULCTRL), ==,
                        MOD_SINGLE | MOD_INITDLY(d));
        wr(qts, SPI0, CHCTRL(0), 1);
        word_takes(qts, 0, 1, (8 + cyc[d]) * 32 * FCLK_NS);
        word_takes(qts, 0, 2, 8 * 32 * FCLK_NS);
        wr(qts, SPI0, CHCTRL(0), 0);
    }
    /* multi-channel mode: no initial delay (8 bits + TCS 0's one period) */
    wr(qts, SPI0, MODULCTRL, MOD_INITDLY(4));
    wr(qts, SPI0, CHCTRL(0), 1);
    word_takes(qts, 0, 3, 9 * 32 * FCLK_NS);
    qtest_quit(qts);
}

/*
 * One shift register: channels 0 and 1 written together are served one
 * after the other, in the rotation's order; a third word written to
 * channel 0 while channel 1's is under way follows it.
 */
static void test_round_robin(void)
{
    const uint64_t t = 9 * 4096 * FCLK_NS;      /* 8 bits + TCS 0, CLKD 12 */
    QTestState *qts = start();

    wr(qts, SPI0, MODULCTRL, 0);
    for (int n = 0; n < 2; n++) {
        wr(qts, SPI0, CHCONF(n), PINS | WL(8) | CLKD(12));
        wr(qts, SPI0, CHCTRL(n), 1);
    }
    wr(qts, SPI0, TX(1), 0x01);         /* idle: starts at once */
    wr(qts, SPI0, TX(0), 0x02);         /* waits for the shift register */
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & ST_TXS);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & ST_TXS);
    qtest_clock_step(qts, t - 1);
    g_assert_false(rd(qts, SPI0, CHSTAT(1)) & ST_EOT);
    qtest_clock_step(qts, 1);
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & ST_EOT);
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x5a);
    /* channel 0's word was loaded when channel 1's ended */
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & ST_TXS);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & ST_EOT);
    wr(qts, SPI0, TX(1), 0x03);
    qtest_clock_step(qts, t - 1);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & ST_RXS);
    g_assert_false(rd(qts, SPI0, CHSTAT(1)) & ST_TXS);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xc3);
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & ST_TXS);
    qtest_clock_step(qts, t);
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x5a);
    qtest_quit(qts);
}

/*
 * TXn_UNDERFLOW in controller mode (rule 2): for an enabled channel whose
 * TX register is empty (and was loaded since its enable) when the arbiter
 * passes it over for another channel; never for a channel that was never
 * loaded, a receive-only channel, or one channel working alone.
 */
static void test_underflow(void)
{
    const uint64_t t = 9 * 16 * FCLK_NS;
    QTestState *qts = start();

    wr(qts, SPI0, MODULCTRL, 0);
    wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(4) | TRM_TX);
    wr(qts, SPI0, CHCONF(1), PINS | WL(8) | CLKD(4) | TRM_TX);
    wr(qts, SPI0, CHCONF(2), PINS | WL(8) | CLKD(4) | TRM_TX);
    wr(qts, SPI0, CHCONF(3), PINS | WL(8) | CLKD(4) | TRM_RX);
    for (int n = 0; n < 4; n++) {
        wr(qts, SPI0, CHCTRL(n), 1);
    }
    wr(qts, SPI0, IRQSTATUS, IRQ_ALL);
    /* channel 0 alone: three words, never an underflow */
    for (int w = 0; w < 3; w++) {
        wr(qts, SPI0, TX(0), w);
        qtest_clock_step(qts, 4 * t);
    }
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & 0x2222, ==, 0);
    /*
     * channel 1's word: the rotation goes 1 at once (after 0): nothing
     * passed over; its second word passes 2 (never loaded), 3 (receive-
     * only, no dummy word) and 0 (loaded, empty): TX0_UNDERFLOW only
     */
    wr(qts, SPI0, TX(1), 0x10);
    qtest_clock_step(qts, 4 * t);
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & 0x2222, ==, 0);
    wr(qts, SPI0, TX(1), 0x11);
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & 0x2222, ==, I_TXU(0));
    qtest_clock_step(qts, 4 * t);
    /* write 1 clears it; a disabled channel is not marked */
    wr(qts, SPI0, IRQSTATUS, I_TXU(0));
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, TX(1), 0x12);
    qtest_clock_step(qts, 4 * t);
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & 0x2222, ==, 0);
    qtest_quit(qts);
}

/*
 * EOT: 1 after a word, kept while the next word waits in TX for RX to be
 * read (rule 3), 0 from the load of the shift register to the word's end.
 */
static void test_eot(void)
{
    const uint64_t t = 8 * 256 * FCLK_NS;
    QTestState *qts = start();

    wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(8) | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_TXS);
    wr(qts, SPI0, TX(0), 0x31);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_TXS);
    qtest_clock_step(qts, t);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_TXS | ST_EOT | ST_RXS);
    wr(qts, SPI0, TX(0), 0x32);         /* RX full: not scheduled */
    qtest_clock_step(qts, 10 * t);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_EOT | ST_RXS);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xc3);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_TXS);
    qtest_clock_step(qts, t);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_TXS | ST_EOT | ST_RXS);
    qtest_quit(qts);
}

/*
 * Turbo receive-only as TI's Linux ends it: with RX full the next word is
 * shifted; the channel is disabled while that word is under way, RX is
 * read, and the word still arrives (RXS) at its time.
 */
static void test_disable_under_way(void)
{
    const uint64_t t = 8 * 1024 * FCLK_NS;
    QTestState *qts = start();

    wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(10) | TRM_RX | TURBO |
       FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0);
    qtest_clock_step(qts, t);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & ST_RXS);
    qtest_clock_step(qts, t / 2);       /* the 2nd word half way */
    wr(qts, SPI0, CHCTRL(0), 0);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xc3);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & ST_RXS);
    qtest_clock_step(qts, t / 2 - 1);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & ST_RXS);
    qtest_clock_step(qts, 1);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & ST_RXS);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xc3);
    /* disabled: nothing more comes */
    qtest_clock_step(qts, 10 * t);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & ST_RXS);
    qtest_quit(qts);
}

/* a soft reset ends the word under way: nothing arrives afterwards */
static void test_softreset_under_way(void)
{
    const uint64_t t = 8 * 1024 * FCLK_NS;
    QTestState *qts = start();

    wr(qts, SPI0, CHCONF(0), PINS | WL(8) | CLKD(10));
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x44);
    qtest_clock_step(qts, t / 2);
    wr(qts, SPI0, SYSCONFIG, 0x15 | 0x2);
    qtest_clock_step(qts, 4 * t);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, 0);
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, 0);
    /* and the controller works again */
    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, CHCONF(0), PINS | WL(8));
    wr(qts, SPI0, CHCTRL(0), 1);
    word_takes(qts, 0, 0x45, 8 * FCLK_NS);
    qtest_quit(qts);
}

/* MAIN_PSC_0 (workbook sheet 221): PD 1 PD_mcanss, LPSC 41 and 42 */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       (PSC0 + 0x120)
#define PSC_MDSTAT(j)   (PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)    (PSC0 + 0xa00 + 4 * (j))

static void lpsc(QTestState *qts, int m, uint32_t next)
{
    qtest_writel(qts, PSC_MDCTL(m),
                 (qtest_readl(qts, PSC_MDCTL(m)) & ~0x1fu) | next);
    qtest_writel(qts, PSC_PTCMD, 1u << 1);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(m)) & 0x1f, ==, next);
}

/*
 * Force-idle (SYSCONFIG SIDLEMODE 0, AUTOIDLE and ENAWAKEUP as reset;
 * HL_SYSCONFIG IDLEMODE 0, since the acknowledge needs both):
 * the LPSC's clock stop request is acknowledged with the word under way
 * (TRM 12.1.5.3.9.2), so a GO to SwRstDisable or Disable completes.
 */
#define SYSCONFIG_FORCE_IDLE    0x05
#define HL_SYSCONFIG            0x010   /* IDLEMODE (3:2) 0: force-idle */

static void dirty(QTestState *qts, int n)
{
    wr(qts, SPI(n), HL_SYSCONFIG, 0);
    wr(qts, SPI(n), SYSCONFIG, SYSCONFIG_FORCE_IDLE);
    wr(qts, SPI(n), MODULCTRL, MOD_SINGLE | MOD_INITDLY(2));
    wr(qts, SPI(n), CHCONF(1), PINS | WL(16) | CLKD(12));
    wr(qts, SPI(n), CHCTRL(1), 1);
    wr(qts, SPI(n), TX(1), 0x1234);     /* a word under way */
}

static bool is_reset(QTestState *qts, int n)
{
    return rd(qts, SPI(n), MODULCTRL) == MOD_MS &&
           rd(qts, SPI(n), CHCONF(1)) == 0x60000 &&
           rd(qts, SPI(n), CHCTRL(1)) == 0 && rd(qts, SPI(n), TX(1)) == 0 &&
           rd(qts, SPI(n), IRQSTATUS) == 0 && rd(qts, SPI(n), SYSCONFIG) == 0x15;
}

/*
 * LPSC 41 resets MCSPI0-3, LPSC 42 MCSPI4-7 (TRM 5.3 Table 5-28, 5.2.2):
 * on SyncReset (1) and SwRstDisable (0), the states with the module reset
 * asserted; not on Disable (2: clock off, out of reset).
 */
static void test_lpsc_reset(void)
{
    QTestState *qts = start();

    lpsc(qts, 41, 3);
    lpsc(qts, 42, 3);
    for (int next = 0; next < 3; next++) {
        for (int grp = 0; grp < 2; grp++) {
            for (int n = 0; n < 8; n++) {
                dirty(qts, n);
            }
            lpsc(qts, 41 + grp, next);
            lpsc(qts, 41 + grp, 3);
            qtest_clock_step(qts, 100 * 1000 * 1000);
            for (int n = 0; n < 8; n++) {
                bool want = next < 2 && n / 4 == grp;

                if (is_reset(qts, n) != want) {
                    g_test_message("LPSC %d to %d: MCSPI%d reset %d, want %d",
                                   41 + grp, next, n, !want, want);
                    g_test_fail();
                }
                (void)rd(qts, SPI(n), RX(1));
                wr(qts, SPI(n), IRQSTATUS, IRQ_ALL);
            }
        }
    }
    qtest_quit(qts);
}

/*
 * SYST.SSB (sheet 157 MCSPI_SYST[11]) sets every IRQSTATUS bit and holds
 * them while it is 1, in system test mode and outside it (the model's
 * reading, marked HW-VERIFY in ti-mcspi.c); writing 0 leaves them; then
 * a write of 1 clears.
 */
static void test_ssb(void)
{
    QTestState *qts = start();

    for (int pass = 0; pass < 2; pass++) {
        wr(qts, SPI0, MODULCTRL, pass ? MOD_SYSTEST : MOD_SINGLE);
        wr(qts, SPI0, SYST, 1u << 11);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, IRQ_ALL);
        wr(qts, SPI0, IRQSTATUS, IRQ_ALL);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, IRQ_ALL);
        wr(qts, SPI0, SYST, 0);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, IRQ_ALL);
        wr(qts, SPI0, IRQSTATUS, I_RXF(1));
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, IRQ_ALL & ~I_RXF(1));
        wr(qts, SPI0, IRQSTATUS, IRQ_ALL);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, 0);
    }
    qtest_quit(qts);
}

/* "bit-timing" off: a word ends the moment it is loaded */
static void test_timing_off(void)
{
    QTestState *qts = qtest_init(
        "-machine j784s4-evm -global ti-mcspi.bit-timing=off "
        "-device spi-logger,bus=main_spi0,cs=0,pattern=c3");

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE | MOD_INITDLY(4));
    wr(qts, SPI0, CHCONF(0), PINS | WL(32) | CLKD(15) | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)), ==, ST_TXS | ST_EOT | ST_RXS);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xc3c3c3c3);
    qtest_quit(qts);
}

static void wait_migration(QTestState *qts)
{
    for (int i = 0; i < 1000; i++) {
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
        QDict *ret = qdict_get_qdict(rsp, "return");
        const char *st = qdict_haskey(ret, "status") ?
                         qdict_get_str(ret, "status") : "";
        bool done = !strcmp(st, "completed");

        g_assert_cmpstr(st, !=, "failed");
        qobject_unref(rsp);
        if (done) {
            return;
        }
        g_usleep(10 * 1000);
    }
    g_assert_not_reached();
}

/*
 * vmstate: a word under way (its timer, the word, the channel), a second
 * channel's word waiting for the shift register and the rotation survive
 * a migration; both words end at their times on the destination.
 */
#define MIG_ARGS "-machine j784s4-evm " \
                 "-device spi-logger,bus=main_spi0,cs=0,pattern=c3 " \
                 "-device spi-logger,bus=main_spi0,cs=1,pattern=5a"

static void test_vmstate(void)
{
    const uint64_t t = 9 * 4096 * FCLK_NS;
    g_autofree char *dir = g_dir_make_tmp("mcspi-timing-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;

    g_assert(dir);
    src = qtest_init(MIG_ARGS);
    dst = qtest_init(MIG_ARGS " -incoming defer");
    wr(src, SPI0, MODULCTRL, 0);
    for (int n = 0; n < 2; n++) {
        wr(src, SPI0, CHCONF(n), PINS | WL(8) | CLKD(12));
        wr(src, SPI0, CHCTRL(n), 1);
    }
    wr(src, SPI0, TX(1), 0x01);
    wr(src, SPI0, TX(0), 0x02);
    qtest_clock_step(src, t / 4);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    g_assert_cmphex(rd(dst, SPI0, CHSTAT(1)), ==, ST_TXS);
    g_assert_cmphex(rd(dst, SPI0, CHSTAT(0)), ==, 0);
    /* the word ends at its absolute time (the qtest clock starts at 0) */
    qtest_clock_set(dst, t - 1);
    g_assert_cmphex(rd(dst, SPI0, CHSTAT(1)), ==, ST_TXS);
    qtest_clock_set(dst, t);
    g_assert_cmphex(rd(dst, SPI0, CHSTAT(1)), ==, ST_TXS | ST_EOT | ST_RXS);
    g_assert_cmphex(rd(dst, SPI0, RX(1)), ==, 0x5a);
    g_assert_cmphex(rd(dst, SPI0, CHSTAT(0)), ==, ST_TXS);
    qtest_clock_set(dst, 2 * t - 1);
    g_assert_cmphex(rd(dst, SPI0, CHSTAT(0)), ==, ST_TXS);
    qtest_clock_set(dst, 2 * t);
    g_assert_cmphex(rd(dst, SPI0, CHSTAT(0)), ==, ST_TXS | ST_EOT | ST_RXS);
    g_assert_cmphex(rd(dst, SPI0, RX(0)), ==, 0xc3);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi/timing/clkd", test_clkd);
    qtest_add_func("/j784s4-mcspi/timing/clkg", test_clkg);
    qtest_add_func("/j784s4-mcspi/timing/start-bit", test_start_bit);
    qtest_add_func("/j784s4-mcspi/timing/tcs", test_tcs);
    qtest_add_func("/j784s4-mcspi/timing/initdly", test_initdly);
    qtest_add_func("/j784s4-mcspi/timing/round-robin", test_round_robin);
    qtest_add_func("/j784s4-mcspi/timing/underflow", test_underflow);
    qtest_add_func("/j784s4-mcspi/timing/eot", test_eot);
    qtest_add_func("/j784s4-mcspi/timing/disable-under-way",
                   test_disable_under_way);
    qtest_add_func("/j784s4-mcspi/timing/softreset-under-way",
                   test_softreset_under_way);
    qtest_add_func("/j784s4-mcspi/timing/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-mcspi/timing/ssb", test_ssb);
    qtest_add_func("/j784s4-mcspi/timing/off", test_timing_off);
    qtest_add_func("/j784s4-mcspi/timing/vmstate", test_vmstate);
    return g_test_run();
}
