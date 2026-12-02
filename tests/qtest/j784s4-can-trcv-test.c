/*
 * QTest: a CAN transceiver (NXP TJA1043, -M j784s4-evm,mcan-mcu0-trcv=
 * tja1043) and a wake-up pad (wake-pads=52, PADCONFIG52, ti-k3-pad-wake),
 * wired by gpio-wire
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Transceiver 0 serves mcu_mcan0, its STB_N, EN and ERR_N on wkup_gpio0
 * 69, 70, 66 (WKUP_PADCONFIG42, 43, 96, GPIO mode at reset; 69 is the
 * EVM's mcu_mcan0 PHY standby pin in TI's k3-j784s4-evm.dtb, the others
 * made up; 71-86 are the ADC's input-only pads); start() clears TX_DIS
 * on the two output pads as a board's pinmux would (sheet 76 PADCONFIGn
 * TX_DIS, 1 at reset). main_mcan16 has none and sits on the same bus
 * directly. The pad drives main_gpio0 65. shared-err and
 * wired-and-bare: 12 transceivers' ERR_N on one wired-AND gpio-wire.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define TRCV0       "/machine/mcan-mcu0-transceiver"
#define WAKE        "/machine/pad-wake52"
#define WKUP_GPIO0  0x42110000ULL
#define MAIN_GPIO0  0x00600000ULL
#define GSET(k)     (0x10 + 0x28 * (k))     /* DIR, OUT, SET, CLR, IN */
#define PADCFG52    0x0011c0d0ULL
#define WKUP_PAD(n) (0x4301c000ULL + 4 * (n))
#define PAD_TX_DIS  (1u << 21)

/* MCAN: mcu_mcan0 = 18, main_mcan16 = 16 (as ti-mcan-test numbers them) */
static uint64_t SS(int n)
{
    return n < 14 ? 0x02700000ULL + n * 0x10000 :
           n < 18 ? 0x02680000ULL + (n - 14) * 0x10000 :
                    0x40520000ULL + (n - 18) * 0x40000;
}
#define CORE(n)     (SS(n) + ((n) < 18 ? 0x1000 : 0x8000))
#define MRAM(n)     ((n) < 18 ? SS(n) + 0x8000 : SS(n) - 0x20000)
#define CCCR    0x18
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF0A   0xa8
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXBAR   0xd0
#define TXBTO   0xd8
#define RXF0_OFF 0x0400
#define TXB_OFF  0x3b00
#define ELEM     72

/*
 * force-ack=on: the cases count the frames a transceiver that is not in
 * Normal drops; without it each such frame ends in an ACK error at its
 * sender and is retransmitted once the transceiver is back in Normal.
 */
static QTestState *start(void)
{
    QTestState *q = qtest_init("-global m_can.force-ack=on "
                      "-object can-bus,id=canbus "
                      "-machine j784s4-evm,ctrlmmr-lock=off,mcan-mcu0-bus=canbus,"
                      "mcan-main16-bus=canbus,mcan-mcu0-trcv=tja1043,"
                      "wake-pads=52 "
                      "-device gpio-wire,from=/machine/soc/wkup-gpio0:69,"
                      "to=" TRCV0 ":stb-n:0 "
                      "-device gpio-wire,from=/machine/soc/wkup-gpio0:70,"
                      "to=" TRCV0 ":en:0 "
                      "-device gpio-wire,from=" TRCV0 ":err-n:0,"
                      "to=/machine/soc/wkup-gpio0:66 "
                      "-device gpio-wire,from=" WAKE ":0,"
                      "to=/machine/soc/main-gpio0:65 "
                      "-global m_can.timing=instant");

    /* STB_N and EN pads: driver on (TX_DIS 0) */
    for (int pad = 42; pad <= 43; pad++) {
        qtest_writel(q, WKUP_PAD(pad),
                     qtest_readl(q, WKUP_PAD(pad)) & ~PAD_TX_DIS);
    }
    return q;
}

static char *mode(QTestState *q)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':" "'" TRCV0 "','property':'mode'}}");
    char *m = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return m;
}

static void assert_mode(QTestState *q, const char *want)
{
    g_autofree char *m = mode(q);

    g_assert_cmpstr(m, ==, want);
}

static int64_t qom_int(QTestState *q, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':%s}}", path, prop);
    QObject *v = qdict_get(r, "return");
    int64_t x = qobject_type(v) == QTYPE_QBOOL ? qdict_get_bool(r, "return")
                                                : qdict_get_int(r, "return");

    qobject_unref(r);
    return x;
}

static void qom_bool(QTestState *q, const char *path, const char *prop,
                     bool v)
{
    qobject_unref(qtest_qmp(q, "{'execute':'qom-set','arguments':{"
                            "'path':%s,'property':%s,'value':%i}}",
                            path, prop, v));
}

/* wkup_gpio0 set 2 (pins 64-95): 69 STB_N, 70 EN outputs, 66 ERR_N in */
static void pins(QTestState *q, int stb_n, int en)
{
    qtest_writel(q, WKUP_GPIO0 + GSET(2), ~((1u << 5) | (1u << 6)));
    /*
     * One pin at a time, in the order that passes through no other mode
     * than Standby or Go-to-Sleep (a write changing both sends the lines
     * in bit order, STB_N first): to STB_N low STB_N first, else EN first.
     */
    uint64_t r = WKUP_GPIO0 + GSET(2);

    if (!stb_n) {
        qtest_writel(q, r + 12, 1u << 5);
    }
    qtest_writel(q, r + (en ? 8 : 12), 1u << 6);
    if (stb_n) {
        qtest_writel(q, r + 8, 1u << 5);
    }
}

static bool err_n_pin(QTestState *q)
{
    return qtest_readl(q, WKUP_GPIO0 + GSET(2) + 0x10) & (1u << 2);
}

static void mcan_up(QTestState *q, int n)
{
    qtest_writel(q, CORE(n) + CCCR, 1);
    qtest_writel(q, CORE(n) + CCCR, 3);
    qtest_writel(q, CORE(n) + SIDFC, 0);
    qtest_writel(q, CORE(n) + XIDFC, 0x200);
    qtest_writel(q, CORE(n) + RXF0C, RXF0_OFF | 64 << 16);
    qtest_writel(q, CORE(n) + TXBC, TXB_OFF | 32 << 24);
    qtest_writel(q, CORE(n) + 0xbc, 0x777);        /* RXESC: 64 bytes */
    qtest_writel(q, CORE(n) + 0xc8, 7);            /* TXESC */
    qtest_writel(q, CORE(n) + CCCR, 0);
}

static void mcan_tx(QTestState *q, int n, uint32_t id)
{
    int put = (qtest_readl(q, CORE(n) + TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, id << 18);
    qtest_writel(q, a + 4, 1 << 16);
    qtest_writel(q, a + 8, 0x5a);
    qtest_writel(q, CORE(n) + TXBAR, 1u << put);
}

/* frames in RX FIFO0 of n; pops them, returns the last ID */
static int mcan_rx(QTestState *q, int n, uint32_t *id)
{
    uint32_t s = qtest_readl(q, CORE(n) + RXF0S);
    int fill = s & 0x7f;

    for (int i = 0; i < fill; i++) {
        int gi = (qtest_readl(q, CORE(n) + RXF0S) >> 8) & 0x3f;

        *id = (qtest_readl(q, MRAM(n) + RXF0_OFF + gi * ELEM) >> 18) & 0x7ff;
        qtest_writel(q, CORE(n) + RXF0A, gi);
    }
    return fill;
}

static void test_modes(void)
{
    QTestState *q = start();

    /* power-on: STB_N = EN = 0, Pwon, Wake and Wake-up source set */
    assert_mode(q, "standby");
    g_assert_cmpint(qom_int(q, TRCV0, "flags"), ==, 7);
    g_assert_false(qom_int(q, TRCV0, "err-n"));
    g_assert_false(err_n_pin(q));
    g_assert_true(qom_int(q, TRCV0, "inh"));
    /* Go-to-Sleep needs Wake cleared: Standby still */
    pins(q, 0, 1);
    assert_mode(q, "standby");
    /* Listen-only from Standby shows Pwon */
    pins(q, 1, 0);
    assert_mode(q, "listen-only");
    g_assert_false(err_n_pin(q));
    /* Normal clears Pwon and Wake, shows Wake-up source */
    pins(q, 1, 1);
    assert_mode(q, "normal");
    g_assert_cmpint(qom_int(q, TRCV0, "flags"), ==, 4);
    g_assert_false(err_n_pin(q));
    /* Listen-only from Normal shows Local failure (clear); source gone */
    pins(q, 1, 0);
    assert_mode(q, "listen-only");
    g_assert_cmpint(qom_int(q, TRCV0, "flags"), ==, 0);
    g_assert_true(err_n_pin(q));
    pins(q, 0, 0);
    assert_mode(q, "standby");
    g_assert_true(err_n_pin(q));
    /* Go-to-Sleep, Sleep after th = 50 us; INH floats */
    pins(q, 0, 1);
    assert_mode(q, "go-to-sleep");
    qtest_clock_step(q, 49000);
    assert_mode(q, "go-to-sleep");
    g_assert_true(qom_int(q, TRCV0, "inh"));
    qtest_clock_step(q, 2000);
    assert_mode(q, "sleep");
    g_assert_false(qom_int(q, TRCV0, "inh"));
    /* Sleep stays with STB_N low whatever EN does */
    pins(q, 0, 0);
    assert_mode(q, "sleep");
    /* an EN change in Go-to-Sleep stops the hold */
    pins(q, 1, 1);
    assert_mode(q, "normal");
    pins(q, 0, 1);
    qtest_clock_step(q, 30000);
    pins(q, 0, 0);
    qtest_clock_step(q, 30000);
    assert_mode(q, "standby");
    qtest_quit(q);
}

static void test_frames(void)
{
    QTestState *q = start();
    uint32_t id = 0;

    mcan_up(q, 18);
    mcan_up(q, 16);
    /* Standby: nothing either way; the bus frame wakes (flag only) */
    pins(q, 1, 1);
    pins(q, 0, 0);                  /* Wake cleared by Normal */
    g_assert_true(err_n_pin(q));
    mcan_tx(q, 18, 0x101);
    g_assert_cmpint(mcan_rx(q, 16, &id), ==, 0);
    g_assert_cmpint(qom_int(q, TRCV0, "dropped-tx"), ==, 1);
    mcan_tx(q, 16, 0x202);
    g_assert_cmpint(mcan_rx(q, 18, &id), ==, 0);
    g_assert_cmpint(qom_int(q, TRCV0, "dropped-rx"), ==, 1);
    g_assert_cmpint(qom_int(q, TRCV0, "flags"), ==, 2);    /* Wake */
    g_assert_false(err_n_pin(q));
    /* Normal: both ways */
    pins(q, 1, 1);
    mcan_tx(q, 18, 0x103);
    g_assert_cmpint(mcan_rx(q, 16, &id), ==, 1);
    g_assert_cmphex(id, ==, 0x103);
    mcan_tx(q, 16, 0x204);
    g_assert_cmpint(mcan_rx(q, 18, &id), ==, 1);
    g_assert_cmphex(id, ==, 0x204);
    /* Listen-only: receive only */
    pins(q, 1, 0);
    mcan_tx(q, 16, 0x205);
    g_assert_cmpint(mcan_rx(q, 18, &id), ==, 1);
    g_assert_cmphex(id, ==, 0x205);
    mcan_tx(q, 18, 0x106);
    g_assert_cmpint(mcan_rx(q, 16, &id), ==, 0);
    g_assert_cmpint(qom_int(q, TRCV0, "dropped-tx"), ==, 2);
    /* Sleep: a bus frame wakes it to Standby, INH high again */
    pins(q, 1, 1);
    pins(q, 0, 1);
    qtest_clock_step(q, 60000);
    assert_mode(q, "sleep");
    mcan_tx(q, 16, 0x207);
    assert_mode(q, "standby");
    g_assert_true(qom_int(q, TRCV0, "inh"));
    g_assert_cmpint(qom_int(q, TRCV0, "flags"), ==, 2);
    g_assert_cmpint(mcan_rx(q, 18, &id), ==, 0);
    qtest_quit(q);
}

static void test_wake_pin(void)
{
    QTestState *q = start();

    pins(q, 1, 1);
    pins(q, 0, 1);
    qtest_clock_step(q, 60000);
    assert_mode(q, "sleep");
    /* a glitch shorter than twake = 5 us wakes nothing */
    qom_bool(q, TRCV0, "wake", true);
    qtest_clock_step(q, 3000);
    qom_bool(q, TRCV0, "wake", false);
    qtest_clock_step(q, 10000);
    assert_mode(q, "sleep");
    /* an edge held 5 us does: Wake and Wake-up source */
    qom_bool(q, TRCV0, "wake", true);
    qtest_clock_step(q, 4000);
    assert_mode(q, "sleep");
    qtest_clock_step(q, 1000);
    assert_mode(q, "standby");
    g_assert_cmpint(qom_int(q, TRCV0, "flags"), ==, 6);
    g_assert_false(err_n_pin(q));
    /* Normal shows the source until the first frame */
    pins(q, 1, 1);
    g_assert_false(err_n_pin(q));
    mcan_up(q, 18);
    mcan_tx(q, 18, 0x111);
    g_assert_true(err_n_pin(q));
    qtest_quit(q);
}

static bool gpio65(QTestState *q)
{
    return qtest_readl(q, MAIN_GPIO0 + GSET(2) + 0x10) & (1u << 1);
}

static void test_padcfg(void)
{
    QTestState *q = start();
    const uint32_t evt = 1u << 30, en = 1u << 29, lvl_en = 1u << 7,
                   pol = 1u << 8;

    g_assert_cmphex(qtest_readl(q, PADCFG52), ==, 0x08214007);
    /*
     * the neighbour is the CTRL_MMR0's PADCONFIG53: sheet 76 reset
     * 0x08214007, R/W mask 0xbffff9bf (bits 30, 10:9 and 6 are not R/W)
     */
    g_assert_cmphex(qtest_readl(q, PADCFG52 + 4), ==, 0x08214007);
    qtest_writel(q, PADCFG52 + 4, 0x1234);
    g_assert_cmphex(qtest_readl(q, PADCFG52 + 4), ==, 0x1034);
    /* the level reaches GPIO0_65; no wake without WKUP_EN */
    qom_bool(q, WAKE, "level", true);
    g_assert_true(gpio65(q));
    g_assert_cmphex(qtest_readl(q, PADCFG52) & evt, ==, 0);
    /* edge mode: any change latches; WKUP_EVT is read-only */
    qtest_writel(q, PADCFG52, 0x00214007 | en);
    g_assert_cmphex(qtest_readl(q, PADCFG52), ==, 0x00214007 | en);
    qom_bool(q, WAKE, "level", false);
    g_assert_false(gpio65(q));
    g_assert_cmphex(qtest_readl(q, PADCFG52), ==, 0x00214007 | en | evt);
    qtest_writel(q, PADCFG52, 0x00214007 | en);
    g_assert_cmphex(qtest_readl(q, PADCFG52) & evt, ==, evt);
    /* cleared by WKUP_EN = 0 */
    qtest_writel(q, PADCFG52, 0x00214007);
    g_assert_cmphex(qtest_readl(q, PADCFG52) & evt, ==, 0);
    /* level mode, active high: low does nothing, high latches */
    qtest_writel(q, PADCFG52, 0x00214007 | en | lvl_en | pol);
    g_assert_cmphex(qtest_readl(q, PADCFG52) & evt, ==, 0);
    qom_bool(q, WAKE, "level", true);
    g_assert_cmphex(qtest_readl(q, PADCFG52) & evt, ==, evt);
    /* level mode, active low armed while low: latches at the write */
    qtest_writel(q, PADCFG52, 0x00214007);
    qom_bool(q, WAKE, "level", false);
    qtest_writel(q, PADCFG52, 0x00214007 | en | lvl_en);
    g_assert_cmphex(qtest_readl(q, PADCFG52) & evt, ==, evt);
    qtest_quit(q);
}

/*
 * A shared CAN error line, as a board may wire it: the ERR_N outputs of 12
 * MAIN-domain transceivers (main_mcan0-11) on one open-drain net, a gpio-wire
 * with wired-and=on, to main_gpio0 45 (a made-up pin for this test). A
 * transceiver's pins are driven by qtest set_irq_in, not by GPIO wires.
 */
#define ERR_PIN     45
#define N_TRCV      12

static QTestState *start_shared_err(void)
{
    GString *cmd = g_string_new("-machine j784s4-evm,ctrlmmr-lock=off");
    g_autofree char *args = NULL;

    for (int i = 0; i < N_TRCV; i++) {
        g_string_append_printf(cmd, ",mcan-main%d-trcv=tja1043", i);
    }
    g_string_append(cmd, " -device gpio-wire,id=can-err,wired-and=on");
    for (int i = 0; i < N_TRCV; i++) {
        g_autofree char *key = i ? g_strdup_printf("from%d", i) :
                                   g_strdup("from");

        g_string_append_printf(cmd, ",%s=/machine/mcan-main%d-"
                               "transceiver:err-n:0", key, i);
    }
    g_string_append_printf(cmd, ",to=/machine/soc/main-gpio0:%d", ERR_PIN);
    /* a bare wired-AND of two inputs nothing is wired to, on pin 46 */
    g_string_append(cmd, " -device gpio-wire,id=bare,wired-and=on,inputs=2,"
                    "to=/machine/soc/main-gpio0:46");
    args = g_string_free(cmd, false);
    return qtest_init(args);
}

static bool main_pin(QTestState *q, int pin)
{
    return qtest_readl(q, MAIN_GPIO0 + GSET(pin / 32) + 0x10) &
           (1u << (pin % 32));
}

static void trcv_pin(QTestState *q, int i, const char *name, int level)
{
    g_autofree char *path =
        g_strdup_printf("/machine/mcan-main%d-transceiver", i);

    qtest_set_irq_in(q, path, name, 0, level);
}

static bool trcv_err_n(QTestState *q, int i)
{
    g_autofree char *path =
        g_strdup_printf("/machine/mcan-main%d-transceiver", i);

    return qom_int(q, path, "err-n");
}

/*
 * Release ERR_N: Normal (clears Pwon and Wake), then Listen-only entered
 * from Normal, which shows Local failure, never set (Table 6).
 */
static void trcv_release(QTestState *q, int i)
{
    trcv_pin(q, i, "stb-n", 1);
    trcv_pin(q, i, "en", 1);
    trcv_pin(q, i, "en", 0);
    g_assert_true(trcv_err_n(q, i));
}

/*
 * Pull ERR_N low: Standby, then a local wake (an edge on WAKE held twake)
 * sets Wake (7.3.4), shown in Standby
 */
static void trcv_pull(QTestState *q, int i)
{
    g_autofree char *path =
        g_strdup_printf("/machine/mcan-main%d-transceiver", i);

    trcv_pin(q, i, "stb-n", 0);
    g_assert_true(trcv_err_n(q, i));
    qom_bool(q, path, "wake", !qom_int(q, path, "wake"));
    qtest_clock_step(q, 10000);
    g_assert_false(trcv_err_n(q, i));
}

static void test_shared_err(void)
{
    QTestState *q = start_shared_err();

    /* power-on: every transceiver shows Wake in Standby, the net is low */
    g_assert_false(main_pin(q, ERR_PIN));
    for (int i = 0; i < N_TRCV; i++) {
        trcv_release(q, i);
        /* low until the last one lets go */
        g_assert_cmpint(main_pin(q, ERR_PIN), ==, i == N_TRCV - 1);
    }
    /* any one pulling low shows low, its release high again */
    for (int i = 0; i < N_TRCV; i++) {
        trcv_pull(q, i);
        g_assert_false(main_pin(q, ERR_PIN));
        trcv_release(q, i);
        g_assert_true(main_pin(q, ERR_PIN));
    }
    /* two pulling: low until both release */
    trcv_pull(q, 3);
    trcv_pull(q, 11);
    trcv_release(q, 3);
    g_assert_false(main_pin(q, ERR_PIN));
    trcv_release(q, 11);
    g_assert_true(main_pin(q, ERR_PIN));
    qtest_quit(q);
}

/* inputs=2 without from=: high from realize (the pull-up), low per input */
static void test_wired_and_bare(void)
{
    QTestState *q = start_shared_err();
    const char *w = "/machine/peripheral/bare";

    g_assert_true(main_pin(q, 46));
    qtest_set_irq_in(q, w, "unnamed-gpio-in", 1, 0);
    g_assert_false(main_pin(q, 46));
    qtest_set_irq_in(q, w, "unnamed-gpio-in", 0, 0);
    qtest_set_irq_in(q, w, "unnamed-gpio-in", 1, 1);
    g_assert_false(main_pin(q, 46));
    qtest_set_irq_in(q, w, "unnamed-gpio-in", 0, 1);
    g_assert_true(main_pin(q, 46));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-can-trcv/modes", test_modes);
    qtest_add_func("/j784s4-can-trcv/frames", test_frames);
    qtest_add_func("/j784s4-can-trcv/wake-pin", test_wake_pin);
    qtest_add_func("/j784s4-can-trcv/wake-pad", test_padcfg);
    qtest_add_func("/j784s4-can-trcv/shared-err", test_shared_err);
    qtest_add_func("/j784s4-can-trcv/wired-and-bare", test_wired_and_bare);
    return g_test_run();
}
