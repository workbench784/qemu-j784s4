/*
 * QTest for the J784S4 DDRSS model's frequency change work and DQS
 * interval oscillator: CURRENT_REG_COPY and the DFS PHY register write
 * (DFS_PHY_REG_WRITE_EN/ADDR/DATA_F0-F2/MASK) at the init's frequency
 * handshakes and at a processor initiated change; the DQS oscillator's
 * base values at the end of the init and after a frequency change
 * (INT_STATUS_0 bit 31), a software request (DQS_OSC_REQUEST: bit 30, or
 * INT_STATUS_1 bit 1 out of OSC_VARIANCE_LIMIT), the periodic timer
 * (DQS_OSC_NORM/HIGH_THRESHOLD, DQS_OSC_TIMEOUT, LONG_COUNT_MASK),
 * DQS_OSC_ENABLE, CS_MAP and REDUC; and the controller's and PI's read only version and parameter
 * words.
 *
 * TI: register workbook sheet 79 (DDRSS0: CTL_1-6, CTL_26-34, CTL_153-158,
 * CTL_278, CTL_293-298, PI_1-4, PHY_1280, PHY_1331); TRM SPRUJ52E 8.2.3.5
 * (the frequency change handshakes), 8.2.3.6.10.5 and 8.2.3.6.10.5.1 (the
 * DQS oscillator, its interrupt bits 30, 31, 33).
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

#define DQS_OSC_EN_REG      C(26)
#define DQS_OSC_ENABLE      (1u << 16)
#define OSC_LIMIT_REG       C(29)       /* OSC_VARIANCE_LIMIT 31:16 */
#define OSC_REQ_REG         C(30)       /* DQS_OSC_REQUEST 0 */
#define OSC_THRESH_REG      C(28)       /* HIGH 31:24, NORM 23:16 */
#define LONG_COUNT_REG      C(227)      /* LONG_COUNT_MASK 12:8 */
#define CS_MAP_REG          C(278)      /* REDUC 24, CS_MAP 17:16 */
#define REDUC               (1u << 24)
#define DFS_CTL             C(153)      /* WRITE_EN 8, CURRENT_REG_COPY 1:0 */
#define DFS_ADDR            C(154)
#define DFS_DATA(f)         C(155 + (f))
#define DFS_MASK            C(158)      /* WAIT 23:8, MASK 3:0 */
#define INT_STATUS_0        C(293)
#define INT_STATUS_1        C(294)
#define INT_ACK_0           C(295)
#define INT_ACK_1           C(296)
#define INT_MASK_0          C(297)
#define INT_MASK_1          C(298)
#define PI_INT_STATUS       PI(79)
#define MC_INIT_DONE        (1u << 9)
#define SW_DQS_COMPLETE     (1u << 30)
#define DQS_OSC_BV_UPDATED  (1u << 31)
#define DQS_OSC_VAR_OUT_1   (1u << 1)   /* interrupt 33 */
#define INT_LOR_1           (1u << 12)  /* INT_STATUS_1: OR of the others */

#define OSC_COUNT           0x100u      /* the model's measured count */

#define FSP_CLKCHNG_REQ(n)  (0x00114080ULL + 0x10 * (n))
#define FSP_CLKCHNG_ACK(n)  (0x001140c0ULL + 0x10 * (n))
#define CHNG_FSP_REQ(n)     (0x00114000ULL + 0x10 * (n))
#define CHNG_FSP_ACK(n)     (0x00114004ULL + 0x10 * (n))

/* QEMU GIC inputs: the appendix's SPI_IN_n (INTID n) less 32, as in j784s4-ddrss-bridge-test */
static const int spi_controller[NDDR] = { 248 - 32, 252 - 32, 276 - 32, 566 - 32 };

/* read only words: their sheet 79 values */
static const struct {
    const char *name;
    uint32_t off, val;
} ids[] = {
    { "CTL_1 CONTROLLER_VERSION_0", C(1), 0x67433a40 },
    { "CTL_2 CONTROLLER_VERSION_1", C(2), 0x22117a20 },
    { "CTL_3 READ_DATA_FIFO_DEPTH, MAX_CS/COL/ROW_REG", C(3), 0x402e0c11 },
    { "CTL_4 WRITE_DATA_FIFO_*, READ_DATA_FIFO_PTR_WIDTH", C(4), 0x88052006 },
    { "CTL_5 ASYNC_CDC_STAGES, MEMCD_RMODW_FIFO_*", C(5), 0x02050020 },
    { "CTL_6 AXI0_*_LOG2_DEPTH", C(6), 0x03070101 },
    { "PI_1 PI_VERSION_0", PI(1), 0xcb1e3f21 },
    { "PI_2 PI_VERSION_1", PI(2), 0x078d9209 },
    { "PI_3 PI_ID", PI(3), 0x00001387 },
    { "PI_4 DDRSS_PI_UNUSED_REG_0", PI(4), 0 },
};

/* OSC_BASE_VALUE_<dev>_CS<cs>, index cs * 4 + dev: word, shift */
static const struct {
    uint32_t off;
    unsigned shift;
} base[8] = {
    { C(30), 8 }, { C(31), 0 }, { C(31), 16 }, { C(32), 0 },
    { C(32), 16 }, { C(33), 0 }, { C(33), 16 }, { C(34), 0 },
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

static uint32_t base_val(QTestState *qts, int n, int k)
{
    return (rd(qts, n, base[k].off) >> base[k].shift) & 0xffff;
}

/* the base values: @set bits (cs * 4 + dev) hold OSC_COUNT, others 0 */
static void check_base(QTestState *qts, int n, unsigned set)
{
    for (int k = 0; k < 8; k++) {
        uint32_t want = set & (1u << k) ? OSC_COUNT : 0;

        if (base_val(qts, n, k) != want) {
            g_error("DDRSS%d OSC_BASE_VALUE_%d_CS%d: 0x%x, expected 0x%x", n,
                    k % 4, k / 4, base_val(qts, n, k), want);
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

static void ack_all(QTestState *qts, int n)
{
    wr(qts, n, INT_ACK_0, 0xffffffff);
    wr(qts, n, INT_ACK_1, 0xfff);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, 0);
}

/* the version and parameter words: their values, R */
static void test_ids(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        for (int pass = 0; pass < 2; pass++) {
            for (size_t k = 0; k < G_N_ELEMENTS(ids); k++) {
                uint32_t v;

                wr(qts, n, ids[k].off, 0xffffffff);
                wr(qts, n, ids[k].off, 0);
                v = rd(qts, n, ids[k].off);
                if (v != ids[k].val) {
                    g_error("DDRSS%d %s: 0x%08x, expected 0x%08x", n,
                            ids[k].name, v, ids[k].val);
                }
            }
            /* the same after an init */
            init_now(qts, n);
        }
    }
    qtest_quit(qts);
}

/* the init's run: every device of the chip selects in CS_MAP, bit 31 */
static void test_osc_init(void)
{
    QTestState *qts = start();

    /* DDRSS0: both chip selects, four devices */
    wr(qts, 0, CS_MAP_REG, 3u << 16);
    wr(qts, 0, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    check_base(qts, 0, 0);
    init_now(qts, 0);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==,
                    MC_INIT_DONE | DQS_OSC_BV_UPDATED);
    check_base(qts, 0, 0xff);
    /* R: writes change nothing, the R/W fields beside them are kept */
    for (int k = 0; k < 8; k++) {
        wr(qts, 0, base[k].off, 0);
    }
    check_base(qts, 0, 0xff);
    wr(qts, 0, C(34), 0x7f7fffff);
    g_assert_cmphex(rd(qts, 0, C(34)), ==, 0x7f7f0000 | OSC_COUNT);
    for (int o = 1; o < NDDR; o++) {
        check_base(qts, o, 0);
    }

    /* DDRSS1: chip select 0, REDUC: devices 0 and 1 */
    wr(qts, 1, CS_MAP_REG, REDUC | 1u << 16);
    wr(qts, 1, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    init_now(qts, 1);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_0), ==,
                    MC_INIT_DONE | DQS_OSC_BV_UPDATED);
    check_base(qts, 1, 0x03);

    /* DDRSS2: chip select 1 only */
    wr(qts, 2, CS_MAP_REG, 2u << 16);
    wr(qts, 2, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    init_now(qts, 2);
    check_base(qts, 2, 0xf0);

    /* DDRSS3: DQS_OSC_ENABLE clear: no run, no bit 31 */
    wr(qts, 3, CS_MAP_REG, 3u << 16);
    init_now(qts, 3);
    g_assert_cmphex(rd(qts, 3, INT_STATUS_0), ==, MC_INIT_DONE);
    check_base(qts, 3, 0);
    qtest_quit(qts);
}

/* software requests: bit 30 within the variance limit, else interrupt 33 */
static void test_osc_request(void)
{
    QTestState *qts = start();

    /* DDRSS0: after the init's run every count is the base value */
    wr(qts, 0, CS_MAP_REG, 3u << 16);
    wr(qts, 0, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    init_now(qts, 0);
    ack_all(qts, 0);
    wr(qts, 0, INT_MASK_0, ~SW_DQS_COMPLETE);
    wr(qts, 0, INT_MASK_1, 0x1fff);
    g_assert_false(qtest_get_irq(qts, spi_controller[0]));
    wr(qts, 0, OSC_REQ_REG, 1);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==, SW_DQS_COMPLETE);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==, INT_LOR_1);
    g_assert_true(qtest_get_irq(qts, spi_controller[0]));
    /* the request bit is write only */
    g_assert_cmphex(rd(qts, 0, OSC_REQ_REG), ==, OSC_COUNT << 8);
    check_base(qts, 0, 0xff);
    wr(qts, 0, INT_ACK_0, SW_DQS_COMPLETE);
    g_assert_false(qtest_get_irq(qts, spi_controller[0]));

    /*
     * DDRSS1: enabled after the init, so the base values are 0; limit
     * 0xff: every count is out of variance and replaces its base value
     */
    wr(qts, 1, CS_MAP_REG, 1u << 16);
    init_now(qts, 1);
    wr(qts, 1, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    wr(qts, 1, OSC_LIMIT_REG, 0xffu << 16);
    ack_all(qts, 1);
    wr(qts, 1, OSC_REQ_REG, 1);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_1), ==,
                    DQS_OSC_VAR_OUT_1 | INT_LOR_1);
    check_base(qts, 1, 0x0f);
    wr(qts, 1, INT_ACK_1, DQS_OSC_VAR_OUT_1);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_1), ==, 0);
    /* the same request again: now within the limit */
    wr(qts, 1, OSC_REQ_REG, 1);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_0), ==, SW_DQS_COMPLETE);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_1), ==, INT_LOR_1);

    /* DDRSS2: a difference equal to the limit is within it */
    wr(qts, 2, CS_MAP_REG, 1u << 16);
    init_now(qts, 2);
    wr(qts, 2, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    wr(qts, 2, OSC_LIMIT_REG, OSC_COUNT << 16);
    ack_all(qts, 2);
    wr(qts, 2, OSC_REQ_REG, 1);
    g_assert_cmphex(rd(qts, 2, INT_STATUS_0), ==, SW_DQS_COMPLETE);
    check_base(qts, 2, 0);

    /* DDRSS3: DQS_OSC_ENABLE clear: the request does nothing */
    wr(qts, 3, CS_MAP_REG, 3u << 16);
    init_now(qts, 3);
    ack_all(qts, 3);
    wr(qts, 3, OSC_REQ_REG, 1);
    g_assert_cmphex(rd(qts, 3, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, 3, INT_STATUS_1), ==, 0);
    check_base(qts, 3, 0);
    qtest_quit(qts);
}

/*
 * The periodic timer: a run after the first non-zero of NORM, HIGH,
 * TIMEOUT long counts (1024 >> popcount(LONG_COUNT_MASK) cycles of the
 * model's 1066 MHz controller clock), compared as a request is, no bit 30
 */
static void test_osc_periodic(void)
{
    QTestState *qts = start();

    /*
     * DDRSS0: enabled after the init (base values 0, limit 0); all three
     * thresholds 0: no periodic run
     */
    wr(qts, 0, CS_MAP_REG, 1u << 16);
    init_now(qts, 0);
    wr(qts, 0, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    ack_all(qts, 0);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==, 0);
    check_base(qts, 0, 0);
    /* DQS_OSC_TIMEOUT 2 alone: 2048 cycles, 1921 ns */
    wr(qts, 0, OSC_LIMIT_REG, 2);
    qtest_clock_step(qts, 1900);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==, 0);
    qtest_clock_step(qts, 50);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==,
                    DQS_OSC_VAR_OUT_1 | INT_LOR_1);
    check_base(qts, 0, 0x0f);
    /* the base values now hold the count: no further interrupt */
    wr(qts, 0, INT_ACK_1, DQS_OSC_VAR_OUT_1);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, 0, INT_STATUS_1), ==, 0);

    /*
     * DDRSS1: NORM_THRESHOLD 1 before HIGH_THRESHOLD 0xff, LONG_COUNT_MASK
     * 0x1f: 32 cycles, 30 ns
     */
    wr(qts, 1, CS_MAP_REG, 1u << 16);
    init_now(qts, 1);
    wr(qts, 1, LONG_COUNT_REG, 0x1fu << 8);
    wr(qts, 1, OSC_THRESH_REG, 0xffu << 24 | 1u << 16);
    ack_all(qts, 1);
    wr(qts, 1, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    qtest_clock_step(qts, 25);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_1), ==, 0);
    qtest_clock_step(qts, 10);
    g_assert_cmphex(rd(qts, 1, INT_STATUS_1), ==,
                    DQS_OSC_VAR_OUT_1 | INT_LOR_1);
    check_base(qts, 1, 0x0f);

    /* DDRSS2: DQS_OSC_ENABLE clear: the timer does nothing */
    wr(qts, 2, CS_MAP_REG, 1u << 16);
    init_now(qts, 2);
    wr(qts, 2, OSC_THRESH_REG, 1u << 16);
    ack_all(qts, 2);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(rd(qts, 2, INT_STATUS_1), ==, 0);
    check_base(qts, 2, 0);

    /* DDRSS3: limit 0x100: base values 0 are within it, no run shows */
    wr(qts, 3, CS_MAP_REG, 1u << 16);
    init_now(qts, 3);
    wr(qts, 3, OSC_LIMIT_REG, OSC_COUNT << 16 | 1);
    wr(qts, 3, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
    ack_all(qts, 3);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(rd(qts, 3, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, 3, INT_STATUS_1), ==, 0);
    check_base(qts, 3, 0);
    qtest_quit(qts);
}

/* PHY_1331 (PHY_CAL_INTERVAL_COUNT_0, 32 bits R/W, one copy) */
#define TARGET              PHY(1331)
#define TARGET_INIT         0x11223344u

static uint32_t dfs_data(unsigned f)
{
    return 0xa0b0c000u | f;
}

/* what the write of copy @f leaves in TARGET with byte mask 0x5 */
static uint32_t dfs_expect(unsigned f)
{
    return (TARGET_INIT & 0x00ff00ffu) | (dfs_data(f) & 0xff00ff00u);
}

static void dfs_config(QTestState *qts, int n, bool en)
{
    wr(qts, n, DFS_ADDR, TARGET / 4);
    for (unsigned f = 0; f < 3; f++) {
        wr(qts, n, DFS_DATA(f), dfs_data(f));
    }
    wr(qts, n, DFS_MASK, 0x10u << 8 | 0x5);
    wr(qts, n, DFS_CTL, en ? 0x100 : 0);
    wr(qts, n, TARGET, TARGET_INIT);
}

/*
 * The init's frequency handshakes: after each one CURRENT_REG_COPY reads
 * the request's frequency set and the PHY register write is done
 */
static void test_dfs_init(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, 0, DFS_CTL), ==, 0);
    dfs_config(qts, 0, true);
    dfs_config(qts, 1, false);
    for (int n = 0; n < 2; n++) {
        int hs = 0;

        wr(qts, n, C(0), 0xb00);
        wr(qts, n, C(0), 0xb01);
        while (qtest_readl(qts, FSP_CLKCHNG_REQ(n)) & 0x80) {
            uint32_t t = qtest_readl(qts, FSP_CLKCHNG_REQ(n)) & 3;

            g_assert_cmpint(hs, <, 8);
            qtest_writel(qts, FSP_CLKCHNG_ACK(n), 1);
            qtest_writel(qts, FSP_CLKCHNG_ACK(n), 0);
            g_assert_cmphex(rd(qts, n, DFS_CTL), ==,
                            (n == 0 ? 0x100 : 0) | t);
            g_assert_cmphex(rd(qts, n, TARGET), ==,
                            n == 0 ? dfs_expect(t) : TARGET_INIT);
            hs++;
        }
        g_assert_cmpint(hs, ==, 5);
        g_assert_cmphex(rd(qts, n, PI_INT_STATUS) & 1, ==, 1);
        /* TI's five handshakes end on frequency set 2 */
        g_assert_cmphex(rd(qts, n, DFS_CTL) & 3, ==, 2);
        /* CURRENT_REG_COPY is R */
        wr(qts, n, DFS_CTL, 0x101);
        g_assert_cmphex(rd(qts, n, DFS_CTL), ==, 0x102);
        wr(qts, n, DFS_CTL, n == 0 ? 0x100 : 0);
    }

    /* an address outside the PHY is not written (CTL_7, R/W 23:0) */
    wr(qts, 2, C(7), 0x123456);
    wr(qts, 2, DFS_ADDR, 7);
    wr(qts, 2, DFS_DATA(1), 0xffffff);
    wr(qts, 2, DFS_DATA(2), 0xffffff);
    wr(qts, 2, DFS_CTL, 0x100);
    wr(qts, 2, C(0), 0xb00);
    wr(qts, 2, C(0), 0xb01);
    while (qtest_readl(qts, FSP_CLKCHNG_REQ(2)) & 0x80) {
        qtest_writel(qts, FSP_CLKCHNG_ACK(2), 1);
        qtest_writel(qts, FSP_CLKCHNG_ACK(2), 0);
    }
    g_assert_cmphex(rd(qts, 2, C(7)), ==, 0x123456);
    g_assert_cmphex(rd(qts, 2, DFS_CTL), ==, 0x102);
    qtest_quit(qts);
}

/*
 * A processor initiated change (TRM 8.2.3.5): CURRENT_REG_COPY, the PHY
 * register write and, with DQS_OSC_ENABLE, the base values (bit 31)
 */
static void test_dfs_processor(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        bool en = n & 1, osc = n & 2;

        dfs_config(qts, n, en);
        wr(qts, n, CS_MAP_REG, 1u << 16);
        init_now(qts, n);
        if (osc) {
            wr(qts, n, DQS_OSC_EN_REG, DQS_OSC_ENABLE);
        }
        ack_all(qts, n);
        g_assert_cmphex(rd(qts, n, DFS_CTL) & 3, ==, 0);
        for (unsigned t = 1; t < 4; t++) {
            qtest_writel(qts, CHNG_FSP_REQ(n), t);
            qtest_writel(qts, CHNG_FSP_REQ(n), 0x100 | t);
            g_assert_cmphex(qtest_readl(qts, CHNG_FSP_ACK(n)), ==, 0x80);
            g_assert_cmphex(rd(qts, n, DFS_CTL), ==, (en ? 0x100 : 0) | t);
            /* no DATA_F3: a change to set 3 writes nothing */
            g_assert_cmphex(rd(qts, n, TARGET), ==,
                            en ? dfs_expect(t < 3 ? t : 2) : TARGET_INIT);
            g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==,
                            osc ? DQS_OSC_BV_UPDATED : 0);
            check_base(qts, n, osc ? 0x0f : 0);
            qtest_writel(qts, CHNG_FSP_REQ(n), t);
            g_assert_cmphex(qtest_readl(qts, CHNG_FSP_ACK(n)), ==, 0);
            ack_all(qts, n);
        }
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, DFS_CTL), ==, 0);
        }
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-dfs/ids", test_ids);
    qtest_add_func("/j784s4-ddrss-dfs/osc-init", test_osc_init);
    qtest_add_func("/j784s4-ddrss-dfs/osc-request", test_osc_request);
    qtest_add_func("/j784s4-ddrss-dfs/osc-periodic", test_osc_periodic);
    qtest_add_func("/j784s4-ddrss-dfs/dfs-init", test_dfs_init);
    qtest_add_func("/j784s4-ddrss-dfs/dfs-processor", test_dfs_processor);
    return g_test_run();
}
