/*
 * QTest: J784S4 small register gaps (unit small-regs-t3)
 *
 * - WKUP_DDPA0 (register workbook J784S4_Registers_Public_20250808 sheet
 *   78; TRM SPRUJ52E 13.3.7): DEBUGSS_<kind>_REQ_STAT shows the power-AP
 *   request levels, a level change raises the port's REQ_SET flag, the
 *   enabled flags drive the interrupt; PSC_INHIBITSLEEP/FORCEACTIVE_STAT_j
 *   show the PSC's ack of PSC_<kind>_SET_j; BYPASS_OVERRIDE hands the
 *   power-AP requests to the PSC and its acks back.
 * - MCU_ROM0 (sheet 235): ROM_REG_j read TI's reset 0h and are read-only.
 * - MCU_I3C0 (sheet 132, TRM 12.1.4.3.4): MST_STATUS0 resets to 5003Fh
 *   and reads IDLE 1 after DEV_EN is cleared (the disable handshake).
 * - PCIE0 (sheet 217): USER_CFG RSTCMD INIT_HOT_RESET holds the LTSSM in
 *   Detect.Quiet and its release starts link training again.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off," \
                        "ctrlmmr-lock=off"
#define DDPA_PATH       "/machine/soc/wkup_ddpa0"

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

/* ---- WKUP_DDPA0 ---- */

#define DDPA            0x42060000ULL
#define DDPA_BYPASS     0x244
#define DDPA_INT_EN_SET 0x248
#define DDPA_INT_EN_CLR 0x258

static const char *const ddpa_in[] = {
    "power-ap-inhibitsleep", "power-ap-forceactive",
    "power-ap-blockreset", "power-ap-assertreset",
};

static const struct {
    uint32_t stat, set, clr;
} dbg[] = {
    { 0x04, 0x14, 0x24 }, { 0x54, 0x64, 0x74 },
    { 0xa4, 0xb4, 0xc4 }, { 0xd4, 0xe4, 0xf4 },
};

/* PSC_<kind>_SET_0, PSC_<kind>_STAT_0 */
static const struct {
    uint32_t set, clr, stat;
} psc[] = {
    { 0x104, 0x124, 0x144 }, { 0x164, 0x184, 0x1a4 },
};

/*
 * DEBUGSS_<kind>_REQ_STAT: the level of each power-AP port's request,
 * read-only; each change of a level raises the port's flag in REQ_SET
 * (raw) and, enabled by DDPA_INT_EN, in REQ_CLR and on the interrupt.
 */
static void test_ddpa_req_stat(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, DDPA_PATH, "intr");
    for (int k = 0; k < ARRAY_SIZE(dbg); k++) {
        uint64_t stat = DDPA + dbg[k].stat;
        uint64_t set = DDPA + dbg[k].set, clr = DDPA + dbg[k].clr;
        int port = 3 + 9 * k;

        g_assert_cmphex(rd(qts, stat), ==, 0);
        qtest_set_irq_in(qts, DDPA_PATH, ddpa_in[k], port, 1);
        g_assert_cmphex(rd(qts, stat), ==, 1u << port);
        /* read-only */
        wr(qts, stat, 0);
        g_assert_cmphex(rd(qts, stat), ==, 1u << port);
        /* the other kinds see nothing */
        for (int o = 0; o < ARRAY_SIZE(dbg); o++) {
            if (o != k) {
                g_assert_cmphex(rd(qts, DDPA + dbg[o].stat), ==, 0);
                g_assert_cmphex(rd(qts, DDPA + dbg[o].set), ==, 0);
            }
        }
        /* raw flag, masked view 0 and no interrupt until enabled */
        g_assert_cmphex(rd(qts, set), ==, 1u << port);
        g_assert_cmphex(rd(qts, clr), ==, 0);
        g_assert_false(qtest_get_irq(qts, 0));
        wr(qts, DDPA + DDPA_INT_EN_SET, 1u << port);
        g_assert_cmphex(rd(qts, clr), ==, 1u << port);
        g_assert_true(qtest_get_irq(qts, 0));
        /* the firmware clears the flag: the line drops, the level stays */
        wr(qts, clr, 1u << port);
        g_assert_cmphex(rd(qts, set), ==, 0);
        g_assert_false(qtest_get_irq(qts, 0));
        g_assert_cmphex(rd(qts, stat), ==, 1u << port);
        /* the request is dropped: a new flag */
        qtest_set_irq_in(qts, DDPA_PATH, ddpa_in[k], port, 0);
        g_assert_cmphex(rd(qts, stat), ==, 0);
        g_assert_cmphex(rd(qts, set), ==, 1u << port);
        g_assert_true(qtest_get_irq(qts, 0));
        wr(qts, clr, 1u << port);
        wr(qts, DDPA + DDPA_INT_EN_CLR, 1u << port);
        g_assert_false(qtest_get_irq(qts, 0));
    }
    /* a flag written to REQ_SET raises the line as well */
    wr(qts, DDPA + DDPA_INT_EN_SET, 0x80000000u);
    wr(qts, DDPA + dbg[2].set, 0x80000000u);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, DDPA + dbg[2].clr, 0x80000000u);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * PSC_INHIBITSLEEP/FORCEACTIVE_STAT_j: the PSC's ack of the request the
 * firmware puts on the PSC port (PSC_<kind>_SET_j / CLR_j); read-only;
 * the ACK_SET/CLR acknowledgement goes out to the power-AP.
 */
static void test_ddpa_psc_stat(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, DDPA_PATH,
                                  "power-ap-forceactive-ack");
    for (int k = 0; k < ARRAY_SIZE(psc); k++) {
        for (int j = 0; j < 2; j++) {
            uint64_t s = DDPA + psc[k].set + 4 * j;
            uint64_t c = DDPA + psc[k].clr + 4 * j;
            uint64_t st = DDPA + psc[k].stat + 4 * j;

            g_assert_cmphex(rd(qts, st), ==, 0);
            wr(qts, s, 0x00810001u << j);
            g_assert_cmphex(rd(qts, st), ==, 0x00810001u << j);
            wr(qts, st, 0);
            g_assert_cmphex(rd(qts, st), ==, 0x00810001u << j);
            wr(qts, c, 0x00010001u << j);
            g_assert_cmphex(rd(qts, st), ==, 0x00800000u << j);
            wr(qts, c, 0xffffffffu);
            g_assert_cmphex(rd(qts, st), ==, 0);
        }
    }
    /* the BLOCKRESET / ASSERTRESET requests have no STAT: apart */
    wr(qts, DDPA + 0x1c4, 1);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat), ==, 0);
    g_assert_cmphex(rd(qts, DDPA + psc[1].stat), ==, 0);
    wr(qts, DDPA + 0x1e4, 1);

    /* FORCEACTIVE_ACK_SET / CLR drive the power-AP's ack of port 5 */
    g_assert_false(qtest_get_irq(qts, 5));
    wr(qts, DDPA + 0x84, 1u << 5);
    g_assert_true(qtest_get_irq(qts, 5));
    wr(qts, DDPA + 0x94, 1u << 5);
    g_assert_false(qtest_get_irq(qts, 5));
    qtest_quit(qts);
}

/*
 * BYPASS_OVERRIDE PORT 1: the power-AP's requests reach the PSC without
 * the firmware (PSC port n of word 0) and the PSC's ack returns to the
 * power-AP; PORT 0: only the firmware's requests and acks count.
 */
static void test_ddpa_bypass(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, DDPA_PATH,
                                  "power-ap-inhibitsleep-ack");
    qtest_set_irq_in(qts, DDPA_PATH, "power-ap-inhibitsleep", 7, 1);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat), ==, 0);
    g_assert_false(qtest_get_irq(qts, 7));

    wr(qts, DDPA + DDPA_BYPASS, 0xffffffffu);
    g_assert_cmphex(rd(qts, DDPA + DDPA_BYPASS), ==, 1);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat), ==, 1u << 7);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat + 4), ==, 0);
    g_assert_cmphex(rd(qts, DDPA + psc[1].stat), ==, 0);
    g_assert_true(qtest_get_irq(qts, 7));
    /* the firmware's own words still add theirs; SET_j reads its own */
    wr(qts, DDPA + psc[0].set, 1);
    g_assert_cmphex(rd(qts, DDPA + psc[0].set), ==, 1);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat), ==, (1u << 7) | 1);
    wr(qts, DDPA + psc[0].clr, 1);
    /* the power-AP drops the request: ack and PSC request go */
    qtest_set_irq_in(qts, DDPA_PATH, "power-ap-inhibitsleep", 7, 0);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat), ==, 0);
    g_assert_false(qtest_get_irq(qts, 7));

    /* bypass off again: the request stays with the firmware */
    qtest_set_irq_in(qts, DDPA_PATH, "power-ap-inhibitsleep", 7, 1);
    g_assert_true(qtest_get_irq(qts, 7));
    wr(qts, DDPA + DDPA_BYPASS, 0);
    g_assert_cmphex(rd(qts, DDPA + psc[0].stat), ==, 0);
    g_assert_false(qtest_get_irq(qts, 7));

    /* a reset clears BYPASS_OVERRIDE and the PSC requests */
    wr(qts, DDPA + DDPA_BYPASS, 1);
    wr(qts, DDPA + psc[1].set, 0xf0);
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, DDPA + DDPA_BYPASS), ==, 0);
    g_assert_cmphex(rd(qts, DDPA + psc[1].stat), ==, 0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_SET), ==, 0);
    g_assert_cmphex(rd(qts, DDPA), ==, 0x6a200100);
    qtest_quit(qts);
}

/* ---- MCU_ROM0 ---- */

#define MCU_ROM0        0x41800000ULL

/* ROM_ROM_REG_j, j 0-49151: TI's reset 0h, read-only (R) */
static void test_mcu_rom(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t j[] = { 0, 1, 0x1000, 49151 };

    for (int i = 0; i < ARRAY_SIZE(j); i++) {
        uint64_t a = MCU_ROM0 + 4ULL * j[i];

        g_assert_cmphex(rd(qts, a), ==, 0);
        wr(qts, a, 0xa5a5a5a5u);
        g_assert_cmphex(rd(qts, a), ==, 0);
    }
    qtest_quit(qts);
}

/* ---- MCU_I3C0 ---- */

#define I3C0            0x40b88000ULL
#define I3C_CTRL        0x10
#define I3C_MST_STATUS0 0x34
#define CTRL_DEV_EN     (1u << 31)
#define ST_IDLE         (1u << 18)
#define ST_HALTED       (1u << 17)

/*
 * MST_STATUS0 (sheet 132): reset 5003Fh (IDLE, OP_MODE, every FIFO
 * empty), read-only but HALTED (R/W1TC, 0). TRM 12.1.4.3.4 and Linux
 * cdns_i3c_master_disable(): clear CTRL DEV_EN, then IDLE reads 1 once no
 * bus operation is pending, at once with no command queued.
 */
static void test_i3c_status(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(rd(qts, I3C0 + I3C_MST_STATUS0), ==, 0x5003f);
    g_assert_cmphex(rd(qts, I3C0 + I3C_CTRL), ==, 0xc0);
    wr(qts, I3C0 + I3C_MST_STATUS0, 0);
    g_assert_cmphex(rd(qts, I3C0 + I3C_MST_STATUS0), ==, 0x5003f);
    wr(qts, I3C0 + I3C_MST_STATUS0, ST_HALTED);
    g_assert_cmphex(rd(qts, I3C0 + I3C_MST_STATUS0), ==, 0x5003f);

    wr(qts, I3C0 + I3C_CTRL, 0xc0 | CTRL_DEV_EN);
    g_assert_cmphex(rd(qts, I3C0 + I3C_CTRL), ==, 0xc0 | CTRL_DEV_EN);
    wr(qts, I3C0 + I3C_CTRL, 0xc0);
    g_assert_cmphex(rd(qts, I3C0 + I3C_CTRL) & CTRL_DEV_EN, ==, 0);
    g_assert_cmphex(rd(qts, I3C0 + I3C_MST_STATUS0) & ST_IDLE, ==, ST_IDLE);
    qtest_quit(qts);
}

/* ---- PCIE0 USER_CFG RSTCMD ---- */

#define USER0           0x02907000ULL
#define USER_CMD_STATUS 0x04
#define USER_RSTCMD     0x08
#define USER_LINKSTATUS 0x14
#define LTSSM_ACTIVE    0x01000000u     /* Detect.Active */
#define SERDES1         0x05070000ULL
#define WIZ_SERDES_CTRL 0x404
#define WIZ_SERDES_RST  0x40c
#define WIZ_LANECTL(n)  (0x480 + 0x40 * (n))
#define PHY_RESET_N     (1u << 31)
#define PMA_CMN_CTRL1   0xe000
#define CTRL_MMR0       0x00100000ULL
#define SERDES_LN_CTRL(i) (0x4080 + 4 * (i))

static void rmw(QTestState *qts, uint64_t a, uint32_t clr, uint32_t set)
{
    wr(qts, a, (rd(qts, a) & ~clr) | set);
}

/* SERDES1 lanes 0-1 for PCIE0 (as ti-j7-pcie-test.c serdes_pcie_up) */
static void serdes1_pcie_up(QTestState *qts)
{
    rmw(qts, SERDES1 + WIZ_SERDES_CTRL, 0, 1u << 31);
    rmw(qts, SERDES1 + WIZ_SERDES_CTRL, 1u << 31, 0);
    for (int l = 0; l < 2; l++) {
        rmw(qts, CTRL_MMR0 + SERDES_LN_CTRL(4 + l), 3, 1);
    }
    rmw(qts, SERDES1 + WIZ_SERDES_RST, PHY_RESET_N, 0);
    for (int l = 0; l < 2; l++) {
        rmw(qts, SERDES1 + WIZ_LANECTL(l), 0xfu << 28, 0x8u << 28);
    }
    rmw(qts, SERDES1 + WIZ_SERDES_RST, 0, PHY_RESET_N);
    g_assert_cmphex(rd(qts, SERDES1 + PMA_CMN_CTRL1) & (1u << 22),
                    ==, 1u << 22);
}

/*
 * RSTCMD INIT_HOT_RESET (sheet 217): the link is kept in hot reset while
 * it is 1 (no device: the LTSSM stays in Detect.Quiet), and link training
 * starts again when it is cleared (12 ms Detect.Quiet, then Detect.Active).
 */
static void test_pcie_rstcmd(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    serdes1_pcie_up(qts);
    wr(qts, USER0 + USER_CMD_STATUS, 1);
    qtest_clock_step(qts, 12 * 1000 * 1000 + 5000);
    g_assert_cmphex(rd(qts, USER0 + USER_LINKSTATUS), ==, LTSSM_ACTIVE);

    wr(qts, USER0 + USER_RSTCMD, 0xffffffffu);
    g_assert_cmphex(rd(qts, USER0 + USER_RSTCMD), ==, 1);
    g_assert_cmphex(rd(qts, USER0 + USER_LINKSTATUS), ==, 0);
    for (int i = 0; i < 30; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(rd(qts, USER0 + USER_LINKSTATUS), ==, 0);
    }
    /* released: training starts over from Detect.Quiet */
    qtest_clock_step(qts, 3 * 1000 * 1000);
    wr(qts, USER0 + USER_RSTCMD, 0);
    g_assert_cmphex(rd(qts, USER0 + USER_RSTCMD), ==, 0);
    qtest_clock_step(qts, 11 * 1000 * 1000);
    g_assert_cmphex(rd(qts, USER0 + USER_LINKSTATUS), ==, 0);
    qtest_clock_step(qts, 1000 * 1000 + 5000);
    g_assert_cmphex(rd(qts, USER0 + USER_LINKSTATUS), ==, LTSSM_ACTIVE);

    /* with training disabled the release starts nothing */
    wr(qts, USER0 + USER_CMD_STATUS, 0);
    wr(qts, USER0 + USER_RSTCMD, 1);
    wr(qts, USER0 + USER_RSTCMD, 0);
    for (int i = 0; i < 30; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(rd(qts, USER0 + USER_LINKSTATUS), ==, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-small-regs/ddpa-req-stat", test_ddpa_req_stat);
    qtest_add_func("/j784s4-small-regs/ddpa-psc-stat", test_ddpa_psc_stat);
    qtest_add_func("/j784s4-small-regs/ddpa-bypass", test_ddpa_bypass);
    qtest_add_func("/j784s4-small-regs/mcu-rom", test_mcu_rom);
    qtest_add_func("/j784s4-small-regs/i3c-status", test_i3c_status);
    qtest_add_func("/j784s4-small-regs/pcie-rstcmd", test_pcie_rstcmd);
    return g_test_run();
}
