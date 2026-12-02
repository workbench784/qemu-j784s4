/*
 * QTest: J784S4 McSPI behaviours of TRM SPRUJ52E 12.1.5 listed in
 * TRM 12.1.5 that the other McSPI
 * tests do not show.
 *
 * - 12.1.5.3.3.5.2: with EPOL 1 a FORCE 1 write drives SPIEN[i]
 *   low and FORCE 0 drives it high (the EPOL 0 half is the other way
 *   round). The level is read at the far end of the SoC's internal link
 *   MCU_MCSPI2 (controller) -> MCSPI4 (TRM 5.5.25.3): MCSPI4 in system
 *   test mode with SPIENDIR input reads the SPIEN lines in SYST[3:0].
 * - 12.1.5.3.3.5: single-channel 4-pin controller: SPIEN[i] is
 *   software's (FORCE); a word sent with FORCE 0 goes out with no select,
 *   so a 4-pin peripheral takes nothing.
 * - 12.1.5.3.3.5.2: in force mode each word moved from the shift
 *   register to RX sets RXx_FULL, while SPIEN[i] stays active over all
 *   the words (one select on the bus).
 * - 12.1.5.3.9.1: with SYSCONFIG AUTOIDLE 1 (the reset value) an
 *   access and a select by the external controller end the autogating:
 *   the controller and the peripheral transfer as with AUTOIDLE 0.
 * - 12.1.5.4.1.1.9.3, Table 12-64: transmit-only polling procedure:
 *   start the channel, write TX, wait for CHSTAT EOT, stop the channel;
 *   with bit timing on, EOT is 0 while the word shifts.
 *
 * Expectations from TI's documents only.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MCSPI4          0x02140000ULL
#define MCU_MCSPI2      0x40320000ULL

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

#define SYST_SPIENDIR   (1u << 10)

#define WL(b)           (((b) - 1) << 7)
#define EPOL            (1u << 6)
#define TRM_TX_ONLY     (2u << 12)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define FORCE           (1u << 20)
#define PINS            (IS | DPE1)     /* D0 out, D1 in */

#define RXS             (1u << 0)
#define TXS             (1u << 1)
#define EOT             (1u << 2)

#define I_RX_FULL(n)    (1u << (4 * (n) + 2))

#define TLOG            "/machine/peripheral/tlog"

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static QTestState *start(const char *extra, bool timing)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm %s %s",
                                  timing ? "" :
                                  "-global ti-mcspi.bit-timing=off",
                                  extra ? extra : "");

    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_SINGLE);     /* single controller */
    return qts;
}

static int64_t qom_int(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static void assert_last_tx(QTestState *qts, const char *path, const char *hex)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': 'last-tx' } }", path);

    g_assert_cmpstr(qdict_get_str(r, "return"), ==, hex);
    qobject_unref(r);
}

/* SPIEN[0] of the MCU_MCSPI2 -> MCSPI4 link as MCSPI4's SYST reads it */
static unsigned spien0(QTestState *qts)
{
    return rd(qts, MCSPI4, SYST) & 1;
}

/* FORCE drives SPIEN[i] to the level EPOL makes active */
static void test_force_levels(void)
{
    QTestState *qts = start(NULL, false);
    const uint32_t conf = WL(8) | PINS;

    wr(qts, MCSPI4, MODULCTRL, MOD_MS | MOD_SYSTEST);
    wr(qts, MCSPI4, SYST, SYST_SPIENDIR);

    /* EPOL 1 (active low) */
    wr(qts, MCU_MCSPI2, CHCONF(0), conf | EPOL);
    g_assert_cmpuint(spien0(qts), ==, 1);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf | EPOL | FORCE);
    g_assert_cmpuint(spien0(qts), ==, 0);           /* FORCE 1: low */
    wr(qts, MCU_MCSPI2, CHCONF(0), conf | EPOL);
    g_assert_cmpuint(spien0(qts), ==, 1);           /* FORCE 0: high */

    /* EPOL 0 (active high): the other way round */
    wr(qts, MCU_MCSPI2, CHCONF(0), conf);
    g_assert_cmpuint(spien0(qts), ==, 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf | FORCE);
    g_assert_cmpuint(spien0(qts), ==, 1);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf);
    g_assert_cmpuint(spien0(qts), ==, 0);
    qtest_quit(qts);
}

/* MCSPI4 as the 4-pin peripheral on SPIEN0, active low, channel 0 */
static void periph(QTestState *qts, uint32_t tx)
{
    g_assert_cmphex(rd(qts, MCSPI4, MODULCTRL), ==, MOD_MS);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, TX(0), tx);
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
}

/* One controller word on MCU_MCSPI2 channel 0 with the given CHCONF. */
static uint32_t ctrl_word(QTestState *qts, uint32_t conf, uint32_t tx)
{
    uint32_t rx;

    wr(qts, MCU_MCSPI2, CHCONF(0), conf);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, TX(0), tx);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & EOT);
    rx = rd(qts, MCU_MCSPI2, RX(0));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf & ~FORCE);
    return rx;
}

/* single channel, 4-pin: no select unless software forces it */
static void test_single_no_auto_select(void)
{
    QTestState *qts = start(NULL, false);
    const uint32_t conf = WL(8) | EPOL | PINS;

    periph(qts, 0x5a);
    /* FORCE 0: the word is shifted (EOT) but SPIEN0 stays inactive */
    g_assert_cmphex(ctrl_word(qts, conf, 0x11), ==, 0);
    g_assert_cmphex(rd(qts, MCSPI4, CHSTAT(0)) & (RXS | EOT), ==, 0);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
    /* FORCE 1: the peripheral is selected and exchanges the word */
    g_assert_cmphex(ctrl_word(qts, conf | FORCE, 0x22), ==, 0x5a);
    g_assert_cmphex(rd(qts, MCSPI4, CHSTAT(0)) & (RXS | EOT), ==, RXS | EOT);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x22);
    qtest_quit(qts);
}

/* force mode, RXx_FULL at each word, one select over all of them */
static void test_force_rx_full_per_word(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=a1b2c3", false);
    const uint32_t conf = WL(8) | EPOL | PINS;
    static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3 };

    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, IRQSTATUS, 0xffffffff);
    for (int i = 0; i < 3; i++) {
        g_assert_false(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(1));
        wr(qts, MCU_MCSPI2, TX(1), 0x10 * (i + 1));
        g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(1));
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_RX_FULL(1));
    }
    g_assert_cmpint(qom_int(qts, TLOG, "transactions"), ==, 0);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);           /* SPIEN inactive */
    g_assert_cmpint(qom_int(qts, TLOG, "transactions"), ==, 1);
    assert_last_tx(qts, TLOG, "102030");
    qtest_quit(qts);
}

/* AUTOIDLE 1 (reset) and 0 alike: accesses and selects work */
static void test_autoidle(void)
{
    for (int autoidle = 1; autoidle >= 0; autoidle--) {
        QTestState *qts = start(NULL, false);
        const uint32_t sc = 0x14 | autoidle;    /* SIDLEMODE 2, ENAWAKEUP */

        g_assert_cmphex(rd(qts, MCU_MCSPI2, SYSCONFIG), ==, 0x15);
        g_assert_cmphex(rd(qts, MCSPI4, SYSCONFIG), ==, 0x15);
        wr(qts, MCU_MCSPI2, SYSCONFIG, sc);
        wr(qts, MCSPI4, SYSCONFIG, sc);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, SYSCONFIG), ==, sc);
        g_assert_cmphex(rd(qts, MCSPI4, SYSCONFIG), ==, sc);
        periph(qts, 0x3c);
        g_assert_cmphex(ctrl_word(qts, WL(8) | EPOL | PINS | FORCE, 0x44),
                        ==, 0x3c);
        g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x44);
        qtest_quit(qts);
    }
}

/* Table 12-64, transmit-only polling, bit timing on */
static void test_tx_only_poll(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=ff", true);
    const uint32_t conf = WL(8) | EPOL | PINS | TRM_TX_ONLY;

    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);   /* configure (12-40) */
    for (int i = 0; i < 3; i++) {
        wr(qts, MCU_MCSPI2, CHCTRL(1), 1);          /* start */
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXS);
        wr(qts, MCU_MCSPI2, TX(1), 0xc1 + i);       /* write TX */
        g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
        for (int t = 0; t < 1000 &&
             !(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT); t++) {
            qtest_clock_step(qts, 1000);            /* wait for EOT */
        }
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
        g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        wr(qts, MCU_MCSPI2, CHCTRL(1), 0);          /* stop */
    }
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);
    g_assert_cmpint(qom_int(qts, TLOG, "transactions"), ==, 1);
    assert_last_tx(qts, TLOG, "c1c2c3");
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi-t2/force-levels", test_force_levels);
    qtest_add_func("/j784s4-mcspi-t2/single-no-auto-select",
                   test_single_no_auto_select);
    qtest_add_func("/j784s4-mcspi-t2/force-rx-full-per-word",
                   test_force_rx_full_per_word);
    qtest_add_func("/j784s4-mcspi-t2/autoidle", test_autoidle);
    qtest_add_func("/j784s4-mcspi-t2/tx-only-poll", test_tx_only_poll);
    return g_test_run();
}
