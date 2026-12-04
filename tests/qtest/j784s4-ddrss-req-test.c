/*
 * QTest for the J784S4 DDRSS model's requests that end at once: the
 * controller's ZQ_REQ, AREFRESH (and the performance counts of both),
 * CTRLUPD_REQ, ECC_SCRUB_START,
 * INHIBIT_DRAM_CMD and software leveling (CTL_326/327), the PI's software
 * leveling (PI_17, PI_20-25), PI_BIST_GO and PI_SREF_ENTRY_REQ, the PHY's
 * observation snapshot requests, and the FSP set point switch of a
 * processor initiated frequency change with DFS_ENABLE (CTL_192,
 * INT_STATUS_1 bit 7).
 *
 * TI: register workbook sheet 79 (DDRSS0: CTL_59, CTL_149, CTL_192,
 * CTL_206, CTL_221, CTL_222, CTL_264, CTL_278, CTL_289, CTL_293-298,
 * CTL_326, CTL_327, PI_17, PI_20-25, PI_79-81, PI_94, PI_95, PI_135,
 * PHY_13/269/525/781, PHY_1028, PHY_1294, PHY_1310); TRM SPRUJ52E
 * 8.2.3.5 and 8.2.3.6.10.1.3; TI U-Boot drivers/ram/k3-ddrss/
 * j721e/lpddr4_j721e_if.h for the interrupt numbers (6 ECC_SCRUB_DONE,
 * 25 LEVELING_DONE, 35 INHIBIT_DRAM_DONE, 39 DFS_DONE; PI 14 LVL_DONE,
 * 15 BIST_DONE).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define NDDR                4
#define CTL(n)              (0x02990000ULL + (n) * 0x20000)
#define SS(n)               (0x02980000ULL + (n) * 0x20000)
#define AGGR(n)             (0x4d200b0000ULL + (n) * 0xc00)
#define C(k)                (4 * (k))
#define PI(k)               (0x2000 + 4 * (k))
#define PHY(k)              (0x4000 + 4 * (k))

#define PERF_CNT_SEL        0x100       /* SS(n) */
#define PERF_CNT(k)         (0x100 + 4 * (k))
#define INT_STATUS_0        C(293)
#define INT_STATUS_1        C(294)
#define INT_ACK_0           C(295)
#define INT_ACK_1           C(296)
#define INT_MASK_0          C(297)
#define INT_MASK_1          C(298)
#define PI_INT_STATUS       PI(79)
#define PI_INT_ACK          PI(80)
#define MC_INIT_DONE        (1u << 9)
#define ECC_SCRUB_DONE      (1u << 6)
#define LEVELING_DONE       (1u << 25)
#define INHIBIT_DRAM_DONE_1 (1u << 3)   /* interrupt 35 */
#define DFS_DONE_1          (1u << 7)   /* interrupt 39 */
#define INT_LOR_1           (1u << 12)  /* INT_STATUS_1: OR of the others */
#define LVL_DONE            (1u << 14)  /* PI_INT_STATUS */
#define PI_BIST_DONE        (1u << 15)
#define BIST_DONE           (1u << 11)  /* INT_STATUS_0 */
#define BIST_DATA_CHECK     (1u << 24)  /* CTL_194 */
#define BIST_RET_STATE      (1u << 8)   /* CTL_205 */

#define FSP_OP_CURRENT      (1u << 16)  /* CTL_192 */
#define FSP_WR_CURRENT      (1u << 24)
#define FSP_STATUS          (1u << 8)
#define DFS_ENABLE          (1u << 24)  /* CTL_149 */

#define FSP_CLKCHNG_REQ(n)  (0x00114080ULL + 0x10 * (n))
#define FSP_CLKCHNG_ACK(n)  (0x001140c0ULL + 0x10 * (n))
#define CHNG_FSP_REQ(n)     (0x00114000ULL + 0x10 * (n))
#define CHNG_FSP_ACK(n)     (0x00114004ULL + 0x10 * (n))

/* QEMU GIC inputs: the appendix's SPI_IN_n (INTID n) less 32, as in j784s4-ddrss-bridge-test */
static const int spi_controller[NDDR] = { 248 - 32, 252 - 32, 276 - 32, 566 - 32 };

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

/* DRAM_CLASS 0xa (not LPDDR4): the init is done at once */
static void init_now(QTestState *qts, int n)
{
    wr(qts, n, C(0), 0xa00);
    wr(qts, n, C(0), 0xa01);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0) & MC_INIT_DONE, ==,
                    MC_INIT_DONE);
}

/* LPDDR4: START, then the five frequency handshakes */
static void init_lpddr4(QTestState *qts, int n)
{
    int hs = 0;

    wr(qts, n, C(0), 0xb00);
    wr(qts, n, C(0), 0xb01);
    while (qtest_readl(qts, FSP_CLKCHNG_REQ(n)) & 0x80) {
        g_assert_cmpint(hs, <, 8);
        qtest_writel(qts, FSP_CLKCHNG_ACK(n), 1);
        qtest_writel(qts, FSP_CLKCHNG_ACK(n), 0);
        hs++;
    }
    g_assert_cmpint(hs, ==, 5);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0) & MC_INIT_DONE, ==,
                    MC_INIT_DONE);
}

/* every status bit acknowledged and masked */
static void quiet(QTestState *qts, int n)
{
    wr(qts, n, INT_MASK_0, 0xffffffff);
    wr(qts, n, INT_MASK_1, 0x1fff);
    wr(qts, n, INT_ACK_0, 0xffffffff);
    wr(qts, n, INT_ACK_1, 0xfff);
    wr(qts, n, PI_INT_ACK, 0x7ffffff);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, 0);
    g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
}

static void no_status(QTestState *qts, int n)
{
    g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, 0);
    g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
}

/* ZQ_REQ, AREFRESH, CTRLUPD_REQ: done at once, no status, R bits 0 */
static void test_ctl_plain(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        for (uint32_t zq = 1; zq <= 8; zq++) {
            /* TZQLAT_F2 (6:0) R/W kept, ZQ_REQ W, ZQ_REQ_PENDING 0 */
            wr(qts, n, C(264), (zq << 16) | 0x40);
            g_assert_cmphex(rd(qts, n, C(264)), ==, 0x40);
        }
        wr(qts, n, C(59), (1u << 16) | 1);  /* TREF_ENABLE, AREFRESH */
        g_assert_cmphex(rd(qts, n, C(59)), ==, 1u << 16);
        wr(qts, n, C(289), (1u << 16) | 3); /* CTRLUPD_REQ, WR_ORDER_REQ */
        g_assert_cmphex(rd(qts, n, C(289)), ==, 3);
        no_status(qts, n);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
    }
    qtest_quit(qts);
}

/*
 * PERF_CNT_SEL (sheet 79 100h): 9h Auto Refresh, Ah ZQ Calib Long, Bh ZQ
 * Calib Short count the software AREFRESH (CTL_59 bit 0) and ZQ_REQ
 * (CTL_264 19:16) 2 (ZQCL) and 1 (ZQCS); ZQ Start, Latch, Init, Reset and
 * AREFRESH written 0 count nothing
 */
static void test_perf_cmds(void)
{
    QTestState *qts = start();
    static const uint32_t add[4] = { 2, 2, 2, 1 };
    uint32_t base[NDDR][4];

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        /* counters 1 and 2 Auto Refresh, 3 ZQCL, 4 ZQCS */
        qtest_writel(qts, SS(n) + PERF_CNT_SEL, 0x0b0a0909);
        for (int k = 0; k < 4; k++) {
            base[n][k] = qtest_readl(qts, SS(n) + PERF_CNT(k + 1));
        }
    }
    for (int n = 0; n < NDDR; n++) {
        wr(qts, n, C(59), 1u << 16);        /* TREF_ENABLE, no AREFRESH */
        wr(qts, n, C(59), (1u << 16) | 1);
        wr(qts, n, C(59), (1u << 16) | 1);
        for (uint32_t zq = 1; zq <= 8; zq++) {
            wr(qts, n, C(264), zq << 16);
        }
        wr(qts, n, C(264), 2u << 16);
        /* this controller's counters moved, the others' did not */
        for (int m = 0; m < NDDR; m++) {
            for (int k = 0; k < 4; k++) {
                g_assert_cmphex(qtest_readl(qts, SS(m) + PERF_CNT(k + 1)), ==,
                                base[m][k] + (m <= n ? add[k] : 0));
            }
        }
    }
    qtest_quit(qts);
}

/* ECC_SCRUB_START: ECC_SCRUB_DONE (bit 6) only with ECC_ENABLE */
static void test_ecc_scrub(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        wr(qts, n, C(221), 1u << 24);
        no_status(qts, n);
        g_assert_cmphex(rd(qts, n, C(221)), ==, 0);

        wr(qts, n, C(206), 3u << 16);       /* ECC_ENABLE 3 */
        wr(qts, n, INT_MASK_0, ~ECC_SCRUB_DONE);
        wr(qts, n, C(221), (1u << 24) | (1u << 16));
        g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, ECC_SCRUB_DONE);
        g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, INT_LOR_1);
        /* the R/W field stored, the request bit reads 0 */
        g_assert_cmphex(rd(qts, n, C(221)), ==, 1u << 16);
        g_assert_cmphex(rd(qts, n, C(222)) & 1, ==, 0);
        g_assert_true(qtest_get_irq(qts, spi_controller[n]));
        for (int o = 0; o < NDDR; o++) {
            if (o != n) {
                g_assert_false(qtest_get_irq(qts, spi_controller[o]));
            }
        }
        wr(qts, n, INT_ACK_0, ECC_SCRUB_DONE);
        no_status(qts, n);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        wr(qts, n, INT_MASK_0, 0xffffffff);
    }
    qtest_quit(qts);
}

/* INHIBIT_DRAM_CMD: a change to a non-zero value, INT_STATUS_1 bit 3 */
static void test_inhibit(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        wr(qts, n, INT_MASK_1, 0x1fff & ~INHIBIT_DRAM_DONE_1);
        for (uint32_t v = 1; v < 4; v++) {
            wr(qts, n, C(278), (1u << 16) | (v << 8));
            g_assert_cmphex(rd(qts, n, C(278)), ==, (1u << 16) | (v << 8));
            g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==,
                            INHIBIT_DRAM_DONE_1 | INT_LOR_1);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
            g_assert_true(qtest_get_irq(qts, spi_controller[n]));
            wr(qts, n, INT_ACK_1, INHIBIT_DRAM_DONE_1);
            g_assert_false(qtest_get_irq(qts, spi_controller[n]));
            /* the same value again, then 0: nothing */
            wr(qts, n, C(278), (1u << 16) | (v << 8));
            no_status(qts, n);
            wr(qts, n, C(278), 1u << 16);
            no_status(qts, n);
        }
    }
    qtest_quit(qts);
}

/* controller software leveling: SWLVL_OP_DONE, EXIT gives LEVELING_DONE */
static void test_swlvl_ctl(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        /* SW_LEVELING_MODE 0 (none): no operation */
        wr(qts, n, C(326), 1u << 24);
        g_assert_cmphex(rd(qts, n, C(327)), ==, 0);

        for (uint32_t mode = 1; mode <= 3; mode++) {
            wr(qts, n, C(326), mode << 8);
            g_assert_cmphex(rd(qts, n, C(327)), ==, 0);
            wr(qts, n, C(326), (mode << 8) | (1u << 24));    /* START */
            g_assert_cmphex(rd(qts, n, C(326)), ==, mode << 8);
            g_assert_cmphex(rd(qts, n, C(327)), ==, 1u << 8);
            wr(qts, n, C(326), (mode << 8) | (1u << 16));    /* LOAD */
            g_assert_cmphex(rd(qts, n, C(327)), ==, 1u << 8);
            no_status(qts, n);
            wr(qts, n, C(327), 1);                           /* EXIT */
            g_assert_cmphex(rd(qts, n, C(327)), ==, 0);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, LEVELING_DONE);
            g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
            wr(qts, n, INT_ACK_0, LEVELING_DONE);
            no_status(qts, n);
        }
    }
    qtest_quit(qts);
}

/* PI software leveling: PI_SWLVL_OP_DONE (PI_17 bit 16), EXIT LVL_DONE */
static void test_swlvl_pi(void)
{
    static const struct {
        uint32_t off, bit;
    } steps[] = {
        { PI(20), 1u << 8 },    /* PI_SWLVL_START */
        { PI(17), 1u << 8 },    /* PI_SWLVL_LOAD */
        { PI(20), 1u << 24 },   /* PI_SWLVL_WR_SLICE_0 */
        { PI(21), 1u << 0 },    /* PI_SWLVL_RD_SLICE_0 */
        { PI(22), 1u << 8 },    /* PI_SWLVL_VREF_UPDATE_SLICE_1 */
        { PI(23), 1u << 24 },   /* PI_SWLVL_WR_SLICE_3 */
        { PI(24), 1u << 24 },   /* PI_SWLVL_SM2_START */
        { PI(25), 1u << 8 },    /* PI_SWLVL_SM2_RD */
        { PI(25), 1u << 0 },    /* PI_SWLVL_SM2_WR */
    };
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        for (size_t k = 0; k < G_N_ELEMENTS(steps); k++) {
            g_assert_cmphex(rd(qts, n, PI(17)), ==, 0);
            wr(qts, n, steps[k].off, steps[k].bit);
            if (rd(qts, n, PI(17)) != 1u << 16) {
                g_error("DDRSS%d step %zu: PI_17 0x%08x", n, k,
                        rd(qts, n, PI(17)));
            }
            /* the request bits read 0 */
            g_assert_cmphex(rd(qts, n, steps[k].off) & steps[k].bit, ==, 0);
            no_status(qts, n);
            wr(qts, n, PI(20), 1u << 16);                   /* EXIT */
            g_assert_cmphex(rd(qts, n, PI(17)), ==, 0);
            g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, LVL_DONE);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
            wr(qts, n, PI_INT_ACK, LVL_DONE);
            no_status(qts, n);
        }
    }
    qtest_quit(qts);
}

/* PI_BIST_GO: result per enabled check, PI BIST_DONE on the 0 to 1 edge */
static void test_pi_bist(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        wr(qts, n, PI(95), 1);                      /* PI_BIST_ADDR_CHECK */
        wr(qts, n, PI(94), (1u << 24) | (8u << 16) | 1);
        g_assert_cmphex(rd(qts, n, PI(94)), ==,
                        (1u << 24) | (8u << 16) | (3u << 8) | 1);
        g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, PI_BIST_DONE);
        g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
        wr(qts, n, PI_INT_ACK, PI_BIST_DONE);
        /* written 1 again: no new run */
        wr(qts, n, PI(94), (1u << 24) | 1);
        no_status(qts, n);
        /* address check alone */
        wr(qts, n, PI(94), 0);
        wr(qts, n, PI(94), 1);
        g_assert_cmphex(rd(qts, n, PI(94)), ==, (2u << 8) | 1);
        g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, PI_BIST_DONE);
        wr(qts, n, PI_INT_ACK, PI_BIST_DONE);
        /* no check enabled: the result reads 0 */
        wr(qts, n, PI(95), 0);
        wr(qts, n, PI(94), 0);
        wr(qts, n, PI(94), 1);
        g_assert_cmphex(rd(qts, n, PI(94)), ==, 1);
        g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, PI_BIST_DONE);
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, PI(94)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* PI_SREF_ENTRY_REQ: PI_DATA_RETENTION (PI_17 bit 0) until START */
static void test_pi_sref(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        g_assert_cmphex(rd(qts, n, PI(17)), ==, 0);
        wr(qts, n, PI(135), (1u << 16) | 1);    /* PI_NO_MRW_INIT kept */
        g_assert_cmphex(rd(qts, n, PI(135)), ==, 1u << 16);
        g_assert_cmphex(rd(qts, n, PI(17)), ==, 1);
        /* R: a write does not clear it */
        wr(qts, n, PI(17), 0);
        g_assert_cmphex(rd(qts, n, PI(17)), ==, 1);
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, PI(17)), ==, 0);
        }
        init_now(qts, n);
        g_assert_cmphex(rd(qts, n, PI(17)), ==, 0);
    }
    qtest_quit(qts);
}

/* the PHY snapshot requests: read 0, the observation words unchanged */
static void test_phy_snap(void)
{
    static const struct {
        uint32_t off, bit;
    } snap[] = {
        { PHY(13), 1u << 24 }, { PHY(269), 1u << 24 },
        { PHY(525), 1u << 24 }, { PHY(781), 1u << 24 },
        { PHY(1028), 1u << 16 }, { PHY(1294), 1u << 8 },
        { PHY(1310), 3u << 24 },
    };
    QTestState *qts = start();

    init_now(qts, 0);
    quiet(qts, 0);
    for (size_t k = 0; k < G_N_ELEMENTS(snap); k++) {
        uint32_t before = rd(qts, 0, snap[k].off);

        wr(qts, 0, snap[k].off, before | snap[k].bit);
        g_assert_cmphex(rd(qts, 0, snap[k].off), ==, before);
    }
    g_assert_cmphex(rd(qts, 0, PHY(1312)), ==, 0x3);        /* PLL_OBS_0 */
    g_assert_cmphex(rd(qts, 0, PHY(74)), ==, 1u << 20);     /* RX_CAL */
    no_status(qts, 0);
    qtest_quit(qts);
}

static void proc_change(QTestState *qts, int n, uint32_t type)
{
    qtest_writel(qts, CHNG_FSP_REQ(n), type);
    qtest_writel(qts, CHNG_FSP_REQ(n), 0x100 | type);
    g_assert_cmphex(qtest_readl(qts, CHNG_FSP_ACK(n)), ==, 0x80);
    qtest_writel(qts, CHNG_FSP_REQ(n), type);
    g_assert_cmphex(qtest_readl(qts, CHNG_FSP_ACK(n)), ==, 0);
}

/*
 * A processor initiated change with DFS_ENABLE on LPDDR4: FSP_OP_CURRENT
 * toggles, FSP_WR_CURRENT the other set point, FSP_STATUS, DFS_DONE.
 * DDRSS1 without DFS_ENABLE and DDRSS2 not LPDDR4: unchanged.
 */
static void test_fsp_dfs(void)
{
    QTestState *qts = start();

    for (int n = 0; n < 3; n++) {
        if (n != 1) {
            wr(qts, n, C(149), DFS_ENABLE);
        }
        if (n == 2) {
            init_now(qts, n);
        } else {
            init_lpddr4(qts, n);
        }
        /* the init's handshakes leave CTL_192 */
        g_assert_cmphex(rd(qts, n, C(192)), ==, 0);
        quiet(qts, n);
    }

    wr(qts, 0, INT_MASK_1, 0x1fff & ~DFS_DONE_1);
    proc_change(qts, 0, 1);
    g_assert_cmphex(rd(qts, 0, C(192)), ==, FSP_OP_CURRENT | FSP_STATUS);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==, DFS_DONE_1 | INT_LOR_1);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==, 0);
    g_assert_true(qtest_get_irq(qts, spi_controller[0]));
    wr(qts, 0, INT_ACK_1, DFS_DONE_1);
    g_assert_false(qtest_get_irq(qts, spi_controller[0]));
    /* FSP_STATUS is R/W: software clears it; DFS_ALWAYS_WRITE_FSP kept */
    wr(qts, 0, C(192), FSP_OP_CURRENT | 1);
    g_assert_cmphex(rd(qts, 0, C(192)), ==, FSP_OP_CURRENT | 1);
    proc_change(qts, 0, 2);
    g_assert_cmphex(rd(qts, 0, C(192)), ==, FSP_WR_CURRENT | FSP_STATUS | 1);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==, DFS_DONE_1 | INT_LOR_1);
    wr(qts, 0, INT_ACK_1, DFS_DONE_1);
    proc_change(qts, 0, 0);
    g_assert_cmphex(rd(qts, 0, C(192)), ==, FSP_OP_CURRENT | FSP_STATUS | 1);

    for (int n = 1; n < 3; n++) {
        proc_change(qts, n, 1);
        g_assert_cmphex(rd(qts, n, C(192)), ==, 0);
        no_status(qts, n);
    }
    qtest_quit(qts);
}

/*
 * BIST_GO (CTL_194): standard mode ends at once with BIST_DONE (bit 11)
 * and the result of the enabled checks; BIST_TEST_MODE (CTL_200) 2 and 3
 * wait in retention (CTL_205 BIST_RET_STATE bit 8) until
 * BIST_RET_STATE_EXIT (CTL_205 bit 0, W); BIST_ERR_COUNT (CTL_206 11:0,
 * R) 0. Sheet 79 CTL_194, CTL_195, CTL_200, CTL_205, CTL_206.
 */
static void test_bist_ret(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        init_now(qts, n);
        quiet(qts, n);
        wr(qts, n, INT_MASK_0, ~BIST_DONE);
        /* the R and W fields of CTL_205/206 neither stored nor set */
        wr(qts, n, C(205), 0xffffffff);
        g_assert_cmphex(rd(qts, n, C(205)), ==, 0x0fff0000);  /* ERR_STOP */
        wr(qts, n, C(206), 0xffffffff);
        g_assert_cmphex(rd(qts, n, C(206)), ==, 0x07030000);
        wr(qts, n, C(200), 0xffffffff);
        g_assert_cmphex(rd(qts, n, C(200)), ==, 7);

        /* standard mode: done at once, data check passes */
        wr(qts, n, C(200), 0);
        qtest_writel(qts, CTL(n) + C(194), BIST_DATA_CHECK | 1);
        g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, BIST_DONE);
        g_assert_cmphex(rd(qts, n, C(194)), ==, BIST_DATA_CHECK | (1u << 8));
        g_assert_cmphex(rd(qts, n, C(205)) & BIST_RET_STATE, ==, 0);
        g_assert_true(qtest_get_irq(qts, spi_controller[n]));
        wr(qts, n, INT_ACK_0, BIST_DONE);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        /* an exit outside the wait does nothing (ERR_STOP 27:16 kept) */
        wr(qts, n, C(205), 0x0fff0000 | 1);
        g_assert_cmphex(rd(qts, n, C(205)), ==, 0x0fff0000);

        for (uint32_t mode = 2; mode <= 3; mode++) {
            wr(qts, n, C(200), mode);
            wr(qts, n, C(195), 1);                  /* BIST_ADDR_CHECK */
            wr(qts, n, C(194), 1);                  /* waits: no status */
            g_assert_cmphex(rd(qts, n, C(205)), ==,
                            0x0fff0000 | BIST_RET_STATE);
            g_assert_false(qtest_get_irq(qts, spi_controller[n]));
            /* BIST_RET_STATE_EXIT; the R/W ERR_STOP (27:16) written as is */
            qtest_writel(qts, CTL(n) + C(205), 0x0fff0000 | 1);
            g_assert_cmphex(rd(qts, n, C(205)), ==, 0x0fff0000);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, BIST_DONE);
            g_assert_cmphex(rd(qts, n, C(194)), ==, 2u << 8);
            g_assert_cmphex(rd(qts, n, C(206)) & 0xfff, ==, 0);
            g_assert_true(qtest_get_irq(qts, spi_controller[n]));
            wr(qts, n, INT_ACK_0, BIST_DONE);
            wr(qts, n, C(195), 0);
        }
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, C(205)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * Read-only identification words, with the sheet's field resets and
 * writes ignored: SS_ID_REV_REG (ss_cfg 0h: MOD_ID 6804h, RTL_VER ah,
 * MAJ_REV 1h), the three ECC aggregators' rev (66a03a01h) and stat
 * (NUM_RAMS 6, 1, 6); CTL_149's R/W fields (DFS_ENABLE 24, MC_RESERVED18
 * 23:16, PCPCS_PD_MASK 9:8, PCPCS_PD_ENTER_TIMER 7:0) stored.
 */
static void test_id_regs(void)
{
    QTestState *qts = start();
    static const uint32_t num_rams[3] = { 6, 1, 6 };

    for (int n = 0; n < NDDR; n++) {
        uint64_t ss = SS(n), aggr = AGGR(n);

        g_assert_cmphex(qtest_readl(qts, ss), ==, 0x68045100);
        qtest_writel(qts, ss, 0);
        g_assert_cmphex(qtest_readl(qts, ss), ==, 0x68045100);
        for (int a = 0; a < 3; a++) {
            g_assert_cmphex(qtest_readl(qts, aggr + 0x400 * a), ==,
                            0x66a03a01);
            g_assert_cmphex(qtest_readl(qts, aggr + 0x400 * a + 0xc), ==,
                            num_rams[a]);
            qtest_writel(qts, aggr + 0x400 * a, 0);
            qtest_writel(qts, aggr + 0x400 * a + 0xc, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, aggr + 0x400 * a), ==,
                            0x66a03a01);
            g_assert_cmphex(qtest_readl(qts, aggr + 0x400 * a + 0xc), ==,
                            num_rams[a]);
        }
        g_assert_cmphex(rd(qts, n, C(149)), ==, 0);
        wr(qts, n, C(149), 0xffffffff);
        g_assert_cmphex(rd(qts, n, C(149)), ==, 0x01ff03ff);
        wr(qts, n, C(149), 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-req/ctl-plain", test_ctl_plain);
    qtest_add_func("/j784s4-ddrss-req/perf-cmds", test_perf_cmds);
    qtest_add_func("/j784s4-ddrss-req/ecc-scrub", test_ecc_scrub);
    qtest_add_func("/j784s4-ddrss-req/inhibit", test_inhibit);
    qtest_add_func("/j784s4-ddrss-req/swlvl-ctl", test_swlvl_ctl);
    qtest_add_func("/j784s4-ddrss-req/swlvl-pi", test_swlvl_pi);
    qtest_add_func("/j784s4-ddrss-req/pi-bist", test_pi_bist);
    qtest_add_func("/j784s4-ddrss-req/pi-sref", test_pi_sref);
    qtest_add_func("/j784s4-ddrss-req/phy-snap", test_phy_snap);
    qtest_add_func("/j784s4-ddrss-req/fsp-dfs", test_fsp_dfs);
    qtest_add_func("/j784s4-ddrss-req/bist-ret", test_bist_ret);
    qtest_add_func("/j784s4-ddrss-req/id-regs", test_id_regs);
    return g_test_run();
}
