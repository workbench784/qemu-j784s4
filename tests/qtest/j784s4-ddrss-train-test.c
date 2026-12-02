/*
 * QTest for the J784S4 DDRSS model's training status: the PHY observation
 * words TI U-Boot's lpddr4_getdebuginitinfo() checks after the init (PLL
 * ready, IO calibration, CA training, RX calibration lock), and the
 * software leveling requests of the controller (WRLVL_REQ, RDLVL_GATE_REQ,
 * RDLVL_REQ, CALVL_REQ: INT_STATUS_0 bit 25 LEVELING_DONE, the CONTROLLER
 * interrupt) and of the PI (PI_SEQUENTIAL_LVL_REQ, PI_WRLVL_REQ,
 * PI_RDLVL_GATE_REQ, PI_RDLVL_REQ, PI_CALVL_REQ, PI_WDQLVL_REQ:
 * PI_INT_STATUS bit 14 LVL_DONE). The I/O pad calibration controls
 * (PHY_1330: PHY_CAL_MODE_0 bit 0, PHY_CAL_START_0, PHY_CAL_CLEAR_0; TRM
 * SPRUJ52E 8.2.3.7.11) and the RX calibration start (SC_PHY_RX_CAL_START_s,
 * PHY_66/322/578/834).
 *
 * TI: register workbook sheet 79 (DDRSS0: CTL_293-298, CTL_328, CTL_339,
 * CTL_359, PI_25, PI_26, PI_34, PI_53, PI_68, PI_79-81, PHY_74/330/586/842,
 * PHY_66/322/578/834, PHY_1043, PHY_1312, PHY_1315, PHY_1330, PHY_1333,
 * PHY_1334, PHY_1341); interrupt
 * appendix (DDRn_DDRSS_CONTROLLER, GIC SPI 248/252/276/566); TI U-Boot
 * drivers/ram/k3-ddrss/lpddr4.c, lpddr4.h, lpddr4_j721e.c and
 * j721e/lpddr4_j721e_if.h for the bit meanings.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define NDDR                4
#define CTL(n)              (0x02990000ULL + (n) * 0x20000)
#define C(k)                (4 * (k))
#define PI(k)               (0x2000 + 4 * (k))
#define PHY(k)              (0x4000 + 4 * (k))

#define INT_STATUS_0        C(293)
#define INT_STATUS_1        C(294)
#define INT_ACK_0           C(295)
#define INT_ACK_1           C(296)
#define INT_MASK_0          C(297)
#define INT_MASK_1          C(298)
#define PI_INT_STATUS       PI(79)
#define PI_INT_ACK          PI(80)
#define LEVELING_DONE       (1u << 25)
#define LVL_DONE            (1u << 14)
#define MC_INIT_DONE        (1u << 9)

#define FSP_CLKCHNG_REQ(n)  (0x00114080ULL + 0x10 * (n))
#define FSP_CLKCHNG_ACK(n)  (0x001140c0ULL + 0x10 * (n))

/* QEMU GIC inputs: the appendix's SPI_IN_n (INTID n) less 32, as in j784s4-ddrss-bridge-test */
static const int spi_controller[NDDR] = { 248 - 32, 252 - 32, 276 - 32, 566 - 32 };

/* the PHY observation words and their bits after the init */
static const struct {
    const char *name;
    uint32_t off, bits;
} obs[] = {
    { "PHY_1312 PHY_PLL_OBS_0", PHY(1312), 0x3 },
    { "PHY_1315 PHY_PLL_OBS_1", PHY(1315), 0x3 },
    { "PHY_1333 PHY_CAL_RESULT_OBS_0", PHY(1333), 1u << 23 },
    { "PHY_1334 PHY_CAL_RESULT2_OBS_0", PHY(1334), 1u << 23 },
    { "PHY_1341 PHY_CAL_RESULT3_OBS_0", PHY(1341), 0xbu << 28 },
    { "PHY_1043 PHY_ADR_CALVL_OBS1_0", PHY(1043), 3u << 4 },
    { "PHY_74 PHY_RX_CAL_LOCK_OBS_0", PHY(74), 1u << 20 },
    { "PHY_330 PHY_RX_CAL_LOCK_OBS_1", PHY(330), 1u << 20 },
    { "PHY_586 PHY_RX_CAL_LOCK_OBS_2", PHY(586), 1u << 20 },
    { "PHY_842 PHY_RX_CAL_LOCK_OBS_3", PHY(842), 1u << 20 },
};

/* the leveling request fields: register, bit, PI (else controller) */
static const struct {
    const char *name;
    uint32_t off, bit;
    bool pi;
} lvl[] = {
    { "CTL_328 WRLVL_REQ", C(328), 1u << 24, false },
    { "CTL_339 RDLVL_GATE_REQ", C(339), 1u << 24, false },
    { "CTL_339 RDLVL_REQ", C(339), 1u << 16, false },
    { "CTL_359 CALVL_REQ", C(359), 1u << 0, false },
    { "PI_25 PI_SEQUENTIAL_LVL_REQ", PI(25), 1u << 16, true },
    { "PI_26 PI_WRLVL_REQ", PI(26), 1u << 24, true },
    { "PI_34 PI_RDLVL_GATE_REQ", PI(34), 1u << 8, true },
    { "PI_34 PI_RDLVL_REQ", PI(34), 1u << 0, true },
    { "PI_53 PI_CALVL_REQ", PI(53), 1u << 16, true },
    { "PI_68 PI_WDQLVL_REQ", PI(68), 1u << 0, true },
};

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* CTRL_MMR0 partition 5 (the DDR registers) unlocked */
    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static uint32_t rd(QTestState *qts, int n, uint32_t off)
{
    return qtest_readl(qts, CTL(n) + off);
}

static void wr(QTestState *qts, int n, uint32_t off, uint32_t v)
{
    qtest_writel(qts, CTL(n) + off, v);
}

static void check_obs(QTestState *qts, int n, bool done)
{
    for (size_t k = 0; k < G_N_ELEMENTS(obs); k++) {
        uint32_t v = rd(qts, n, obs[k].off);

        if (v != (done ? obs[k].bits : 0)) {
            g_error("DDRSS%d %s: 0x%08x, expected 0x%08x", n, obs[k].name, v,
                    done ? obs[k].bits : 0);
        }
    }
}

/* DRAM_CLASS 0xa (not LPDDR4): the init is done at once */
static void init_now(QTestState *qts, int n)
{
    wr(qts, n, C(0), 0xa00);
    wr(qts, n, C(0), 0xa01);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0) & MC_INIT_DONE, ==,
                    MC_INIT_DONE);
}

/* the PHY observation words: 0 before START, "no error" after, R */
static void test_obs(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        check_obs(qts, n, false);
        init_now(qts, n);
        check_obs(qts, n, true);
        /* R: a write changes nothing */
        for (size_t k = 0; k < G_N_ELEMENTS(obs); k++) {
            wr(qts, n, obs[k].off, 0);
            wr(qts, n, obs[k].off, 0xffffffff);
        }
        check_obs(qts, n, true);
        for (int o = n + 1; o < NDDR; o++) {
            check_obs(qts, o, false);
        }
    }
    qtest_quit(qts);
}

/* LPDDR4: 0 from START through the frequency handshakes, set at the end */
static void test_obs_lpddr4(void)
{
    QTestState *qts = start();

    for (int round = 0; round < 2; round++) {
        int hs = 0;

        wr(qts, 0, C(0), 0xb00);
        wr(qts, 0, C(0), 0xb01);
        while (qtest_readl(qts, FSP_CLKCHNG_REQ(0)) & 0x80) {
            g_assert_cmpint(hs, <, 8);
            /* a second START cleared the first init's words */
            check_obs(qts, 0, false);
            qtest_writel(qts, FSP_CLKCHNG_ACK(0), 1);
            qtest_writel(qts, FSP_CLKCHNG_ACK(0), 0);
            hs++;
        }
        g_assert_cmpint(hs, ==, 5);
        g_assert_cmphex(rd(qts, 0, PI_INT_STATUS) & 1, ==, 1);
        check_obs(qts, 0, true);
    }
    qtest_quit(qts);
}

/*
 * Controller requests: LEVELING_DONE, cleared by INT_ACK_0 bit 25; the
 * request bits read 0 and the register's R/W fields keep their values;
 * DDRn_DDRSS_CONTROLLER follows bit 25 under INT_MASK_0.
 */
static void test_lvl_ctl(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        wr(qts, n, INT_MASK_0, ~LEVELING_DONE);
        wr(qts, n, INT_MASK_1, 0x1fff);
        wr(qts, n, INT_ACK_0, 0xffffffff);
        wr(qts, n, INT_ACK_1, 0xfff);
        wr(qts, n, PI_INT_ACK, 0x7ffffff);
        g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));

        for (size_t k = 0; k < G_N_ELEMENTS(lvl); k++) {
            uint32_t before;

            if (lvl[k].pi) {
                continue;
            }
            before = rd(qts, n, lvl[k].off);
            /* the R/W fields alone: no request */
            wr(qts, n, lvl[k].off, before);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);

            wr(qts, n, lvl[k].off, before | lvl[k].bit);
            if (rd(qts, n, INT_STATUS_0) != LEVELING_DONE) {
                g_error("DDRSS%d %s: INT_STATUS_0 0x%08x", n, lvl[k].name,
                        rd(qts, n, INT_STATUS_0));
            }
            g_assert_cmphex(rd(qts, n, lvl[k].off), ==, before);
            g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
            /* INT_STATUS_1 bit 12: the OR of the others */
            g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, 1u << 12);
            g_assert_true(qtest_get_irq(qts, spi_controller[n]));
            for (int o = 0; o < NDDR; o++) {
                if (o != n) {
                    g_assert_false(qtest_get_irq(qts, spi_controller[o]));
                }
            }
            /* masked: the line drops, the status stays */
            wr(qts, n, INT_MASK_0, 0xffffffff);
            g_assert_false(qtest_get_irq(qts, spi_controller[n]));
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, LEVELING_DONE);
            wr(qts, n, INT_MASK_0, ~LEVELING_DONE);
            g_assert_true(qtest_get_irq(qts, spi_controller[n]));
            /* the ack of another bit leaves it, INT_ACK_0 bit 25 clears */
            wr(qts, n, INT_ACK_0, MC_INIT_DONE);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, LEVELING_DONE);
            wr(qts, n, INT_ACK_0, LEVELING_DONE);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
            g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, 0);
            g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        }
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, INT_STATUS_0), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* PI requests: LVL_DONE, cleared by PI_INT_ACK bit 14 */
static void test_lvl_pi(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        wr(qts, n, INT_MASK_0, 0xffffffff);
        wr(qts, n, INT_MASK_1, 0x1fff);
        wr(qts, n, INT_ACK_0, 0xffffffff);
        wr(qts, n, PI_INT_ACK, 0x7ffffff);
        g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);

        for (size_t k = 0; k < G_N_ELEMENTS(lvl); k++) {
            uint32_t before;

            if (!lvl[k].pi) {
                continue;
            }
            before = rd(qts, n, lvl[k].off);
            wr(qts, n, lvl[k].off, before);
            g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);

            wr(qts, n, lvl[k].off, before | lvl[k].bit);
            if (rd(qts, n, PI_INT_STATUS) != LVL_DONE) {
                g_error("DDRSS%d %s: PI_INT_STATUS 0x%08x", n, lvl[k].name,
                        rd(qts, n, PI_INT_STATUS));
            }
            g_assert_cmphex(rd(qts, n, lvl[k].off), ==, before);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
            /* the ack of another bit leaves it, bit 14 clears */
            wr(qts, n, PI_INT_ACK, 1);
            g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, LVL_DONE);
            wr(qts, n, PI_INT_ACK, LVL_DONE);
            g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
        }
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, PI_INT_STATUS), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* a request before the init is done at once too (HW-VERIFY in the model) */
static void test_lvl_before_init(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==, 0);
    wr(qts, 0, C(328), 1u << 24);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==, LEVELING_DONE);
    wr(qts, 0, PI(53), 1u << 16);
    g_assert_cmphex(rd(qts, 0, PI_INT_STATUS), ==, LVL_DONE);
    check_obs(qts, 0, false);
    qtest_quit(qts);
}

/* the observation words of the I/O pad calibration: obs[2..4] */
#define IO_CAL_FIRST        2
#define IO_CAL_LAST         4
#define PHY_CAL             PHY(1330)
#define CAL_START           (1u << 24)
#define CAL_CLEAR           (1u << 16)

static void check_io_cal(QTestState *qts, int n, bool done)
{
    for (int k = IO_CAL_FIRST; k <= IO_CAL_LAST; k++) {
        uint32_t v = rd(qts, n, obs[k].off);

        if (v != (done ? obs[k].bits : 0)) {
            g_error("DDRSS%d %s: 0x%08x, expected 0x%08x", n, obs[k].name, v,
                    done ? obs[k].bits : 0);
        }
    }
}

/*
 * PHY_1330: PHY_CAL_MODE_0 (12:0) stored, bit 0 keeps the init from
 * calibrating; PHY_CAL_CLEAR_0 clears the results, PHY_CAL_START_0 sets
 * them (both: clear, then start); the W bits read 0; nothing else changes
 */
static void test_io_cal(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        g_assert_cmphex(rd(qts, n, PHY_CAL), ==, 0);
        /* by hand before the init */
        wr(qts, n, PHY_CAL, CAL_START | 0x74);
        g_assert_cmphex(rd(qts, n, PHY_CAL), ==, 0x74);
        check_io_cal(qts, n, true);
        g_assert_cmphex(rd(qts, n, obs[0].off), ==, 0);
        wr(qts, n, PHY_CAL, CAL_CLEAR | 0x74);
        check_io_cal(qts, n, false);
        /* bit 0: the init does not calibrate, the other words are set */
        wr(qts, n, PHY_CAL, 0x75);
        init_now(qts, n);
        check_io_cal(qts, n, false);
        g_assert_cmphex(rd(qts, n, obs[0].off), ==, obs[0].bits);
        wr(qts, n, PHY_CAL, CAL_START | CAL_CLEAR | 0x75);
        check_io_cal(qts, n, true);
        wr(qts, n, PHY_CAL, CAL_CLEAR | 0x1fff);
        g_assert_cmphex(rd(qts, n, PHY_CAL), ==, 0x1fff);
        check_io_cal(qts, n, false);
        /* bit 0 clear: the init calibrates */
        wr(qts, n, PHY_CAL, 0x74);
        init_now(qts, n);
        check_obs(qts, n, true);
    }
    qtest_quit(qts);
}

/* SC_PHY_RX_CAL_START_s: slice s's RX_CAL_DONE, the others unchanged */
static void test_rx_cal(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        for (int sl = 0; sl < 4; sl++) {
            uint32_t start_reg = PHY(66 + 256 * sl);

            wr(qts, n, start_reg, 0x00010104);
            g_assert_cmphex(rd(qts, n, start_reg), ==, 0x104);
            for (int o = 0; o < 4; o++) {
                g_assert_cmphex(rd(qts, n, obs[6 + o].off), ==,
                                o <= sl ? obs[6 + o].bits : 0);
            }
        }
        g_assert_cmphex(rd(qts, n, obs[0].off), ==, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-train/obs", test_obs);
    qtest_add_func("/j784s4-ddrss-train/obs-lpddr4", test_obs_lpddr4);
    qtest_add_func("/j784s4-ddrss-train/lvl-ctl", test_lvl_ctl);
    qtest_add_func("/j784s4-ddrss-train/lvl-pi", test_lvl_pi);
    qtest_add_func("/j784s4-ddrss-train/io-cal", test_io_cal);
    qtest_add_func("/j784s4-ddrss-train/rx-cal", test_rx_cal);
    qtest_add_func("/j784s4-ddrss-train/lvl-before-init",
                   test_lvl_before_init);
    return g_test_run();
}
