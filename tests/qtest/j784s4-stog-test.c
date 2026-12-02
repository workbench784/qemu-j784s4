/*
 * QTest: the J784S4's target timeout gaskets (ti-k3-stog; TRM SPRUJ52E
 * 3.2.7.3, 5.5.32.1 Table 5-197; docs/j784s4/blocks/interconnect/model.md)
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every gasket's reset values (the register workbook's sheets), the
 * register functions (W1TS/W1TC pairs, the subtracting INFO counts), the
 * error interrupt to ESM0 / MCU_ESM0 (seen in the ESM's raw status), a
 * transaction timeout in a gasket's target window (TIMEOUT 1, as TI SDL's
 * self-test does) with its logged information and the service sequence of
 * 3.2.7.3.3.1 (re-issue while a count is left), flush mode, and TIMER.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

#define PID             0x00
#define CFG             0x04
#define INFO            0x08
#define ENABLE          0x0c
#define FLUSH           0x10
#define TIMEOUT         0x14
#define TIMER           0x18
#define ERR_RAW         0x20
#define ERR             0x24
#define ERR_MSK_SET     0x28
#define ERR_MSK_CLR     0x2c
#define ERR_TM_INFO     0x30
#define ERR_UN_INFO     0x34
#define ERR_VAL         0x38
#define ERR_TAG         0x3c
#define ERR_BYT         0x40
#define ERR_ADDR_U      0x44
#define ERR_ADDR_L      0x48

#define ESM0            0x00700000ULL
#define MCU_ESM0        0x40800000ULL
#define ESM_RAW(ev)     (0x400 + 0x20 * ((ev) / 32))

#define STOG1           0x0260a000ULL   /* ipphy_to_ipphy_stog1 */
#define STOG1_TARGET    0x02200000ULL   /* RTI0_CFG, Table 5-197 */
#define STOG1_EVENT     401
#define B3              0x40736000ULL   /* MCU_TIMEOUT_64B3 */
#define B3_TARGET       0x50000000ULL   /* MCU_FSS0 data, Table 5-197 */
#define B3_EVENT        48

static const struct {
    const char *name;
    uint64_t base;
    uint32_t pid;
    uint32_t cfg;
    uint64_t esm;
    int event;
} gaskets[] = {
    { "main-infra-stog0", 0x00780000, 0x66066100, 0x00040004, ESM0, 400 },
    { "ipphy-stog1", 0x0260a000, 0x66066100, 0x00200004, ESM0, 401 },
    { "rc-to-rc-cfg-stog3", 0x02608000, 0x66066100, 0x00200004, ESM0, 402 },
    { "hc2-to-hc-cfg-stog5", 0x02604000, 0x66066100, 0x00200004, ESM0, 403 },
    { "navss-to-ac-stog4", 0x02610000, 0x66066100, 0x00200020, ESM0, 404 },
    { "ac-cfg-stog2", 0x02612000, 0x66066100, 0x00200004, ESM0, 410 },
    { "ac-cfg-stog9", 0x02614000, 0x66066100, 0x00200004, ESM0, 405 },
    { "rc-to-hc2-stog7", 0x02606000, 0x66066900, 0x00800080, ESM0, 406 },
    { "rc-to-hc2-stog6", 0x0260c000, 0x66066900, 0x00800080, ESM0, 407 },
    { "ipphy-to-rti-gpu-stog8", 0x02616000, 0x66066100, 0x00200004,
      ESM0, 411 },
    { "mcu-timeout-64b2", 0x40730000, 0x66062100, 0x0009000f, MCU_ESM0, 76 },
    { "mcu-timeout-64b3", 0x40736000, 0x66062100, 0x0009000f, MCU_ESM0, 48 },
    { "mcu-timeout-64b4", 0x40737000, 0x66062100, 0x0009000f, MCU_ESM0, 49 },
};

static uint32_t rd(QTestState *qts, uint64_t base, unsigned off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, unsigned off, uint32_t v)
{
    qtest_writel(qts, base + off, v);
}

static bool esm_raw(QTestState *qts, uint64_t esm, int ev)
{
    return (qtest_readl(qts, esm + ESM_RAW(ev)) >> (ev % 32)) & 1;
}

/* the group's STS (raw + 4) is write-1-to-clear; RAW is write-1-to-set */
static void esm_clear(QTestState *qts, uint64_t esm, int ev)
{
    qtest_writel(qts, esm + ESM_RAW(ev) + 4, 1u << (ev % 32));
}

static int64_t qom_u32(QTestState *qts, const char *name, const char *prop)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/%s", name);
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v = qdict_get_int(rsp, "return");

    qobject_unref(rsp);
    return v;
}

/* Every gasket: the sheet's reset values; the rest reads 0. */
static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(gaskets); i++) {
        uint64_t b = gaskets[i].base;

        g_test_message("%s", gaskets[i].name);
        g_assert_cmphex(rd(qts, b, PID), ==, gaskets[i].pid);
        g_assert_cmphex(rd(qts, b, CFG), ==, gaskets[i].cfg);
        g_assert_cmphex(rd(qts, b, INFO), ==, 0);
        g_assert_cmphex(rd(qts, b, ENABLE), ==, 0);
        g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
        g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x3fffffff);
        g_assert_cmphex(rd(qts, b, TIMER), ==, 0);
        g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
        g_assert_cmphex(rd(qts, b, ERR), ==, 0);
        g_assert_cmphex(rd(qts, b, ERR_MSK_SET), ==, 7);
        g_assert_cmphex(rd(qts, b, ERR_MSK_CLR), ==, 7);
        for (unsigned off = ERR_TM_INFO; off <= ERR_ADDR_L; off += 4) {
            g_assert_cmphex(rd(qts, b, off), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* Field widths, read-only registers, and a system reset back to reset. */
static void test_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG1;

    wr(qts, b, ENABLE, 0xffffffff);
    g_assert_cmphex(rd(qts, b, ENABLE), ==, 0xf);
    wr(qts, b, FLUSH, 0xffffffff);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0xf);    /* EXT_FL not wired */
    wr(qts, b, FLUSH, 0);
    wr(qts, b, TIMEOUT, 0xffffffff);
    g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x3fffffff);
    wr(qts, b, TIMEOUT, 0x12345678);
    g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x12345678);
    for (unsigned off = PID; off <= INFO; off += 4) {
        uint32_t v = rd(qts, b, off);

        wr(qts, b, off, ~v);
        g_assert_cmphex(rd(qts, b, off), ==, v);
    }
    for (unsigned off = ERR_VAL; off <= ERR_ADDR_L; off += 4) {
        wr(qts, b, off, 0xffffffff);
        g_assert_cmphex(rd(qts, b, off), ==, 0);
    }
    /* the masks: one enable set, two views */
    wr(qts, b, ERR_MSK_CLR, 0xfffffffa);
    g_assert_cmphex(rd(qts, b, ERR_MSK_SET), ==, 5);
    g_assert_cmphex(rd(qts, b, ERR_MSK_CLR), ==, 5);
    wr(qts, b, ERR_MSK_SET, 2);
    g_assert_cmphex(rd(qts, b, ERR_MSK_CLR), ==, 7);

    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(rd(qts, b, ENABLE), ==, 0);
    g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x3fffffff);
    qtest_quit(qts);
}

/*
 * ERR_RAW (W1TS, TI SDL's SDL_TOG_setIntrPending) -> ERR (raw & masks;
 * SDL_TOG_verifyConfig reads it back) -> the instance's ESM event; ERR
 * W1TC clears; a masked bit stays in ERR_RAW only. Every gasket.
 */
static void test_esm(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(gaskets); i++) {
        uint64_t b = gaskets[i].base, esm = gaskets[i].esm;
        int ev = gaskets[i].event;

        g_test_message("%s -> event %d", gaskets[i].name, ev);
        g_assert_false(esm_raw(qts, esm, ev));
        wr(qts, b, ERR_MSK_CLR, 7);
        wr(qts, b, ERR_RAW, 0xffffffff);
        g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 7);
        g_assert_cmphex(rd(qts, b, ERR), ==, 0);
        g_assert_false(esm_raw(qts, esm, ev));
        wr(qts, b, ERR_MSK_SET, 7);
        g_assert_cmphex(rd(qts, b, ERR), ==, 7);
        g_assert_true(esm_raw(qts, esm, ev));
        wr(qts, b, ERR, 3);
        g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 4);
        g_assert_cmphex(rd(qts, b, ERR), ==, 4);
        wr(qts, b, ERR, 4);
        g_assert_cmphex(rd(qts, b, ERR), ==, 0);
        esm_clear(qts, esm, ev);
        g_assert_false(esm_raw(qts, esm, ev));
    }
    qtest_quit(qts);
}

/*
 * A transaction timeout (TRM 3.2.7.3.2.1, 3.2.7.3.3.1): stog1 enabled
 * with TIMEOUT 1 (TI SDL's self-test value), a read of its self-test
 * target ends there: the information is logged, CNT counts and
 * saturates, a second timeout keeps the first's information, and the
 * service sequence re-issues the interrupt while a count is left.
 */
static void test_timeout(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG1;

    /* disabled, or enabled with the reset timeout: the target answers */
    wr(qts, b, TIMEOUT, 1);
    qtest_readl(qts, STOG1_TARGET);
    wr(qts, b, TIMEOUT, 0x3fffffff);
    wr(qts, b, ENABLE, 0xf);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "timed-out-count"), ==, 0);

    wr(qts, b, TIMEOUT, 1);
    g_assert_cmphex(qtest_readl(qts, STOG1_TARGET + 0x10), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 1);    /* VAL, read */
    g_assert_cmphex(rd(qts, b, ERR_BYT), ==, 4);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_U), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x10);
    g_assert_true(esm_raw(qts, ESM0, STOG1_EVENT));
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "timed-out-count"), ==, 1);

    /* a second one while pending: counted, its information lost */
    qtest_writew(qts, STOG1_TARGET + 0x20, 0x1234);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x10);
    qtest_readl(qts, STOG1_TARGET);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 3);    /* saturated */

    /* service one: the count is left, so the clear re-issues */
    wr(qts, b, ERR_TM_INFO, 1);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 2);
    wr(qts, b, ERR, 1);
    g_assert_cmphex(rd(qts, b, ERR), ==, 1);
    /* service the rest (a larger value does not wrap) */
    wr(qts, b, ERR_TM_INFO, 3);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 0);
    wr(qts, b, ERR, 1);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    esm_clear(qts, ESM0, STOG1_EVENT);
    g_assert_false(esm_raw(qts, ESM0, STOG1_EVENT));

    /* the next one logs again: a write this time */
    qtest_writel(qts, STOG1_TARGET + 0x8, 1);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 5);    /* VAL, write */
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x8);

    /* back to TI's working value: the target answers again */
    wr(qts, b, TIMEOUT, 0x10000000);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "timed-out-count"), ==, 5);
    qtest_quit(qts);
}

/*
 * Flush mode (3.2.7.3.1): FL 0xF answers every access without the
 * target and without an interrupt; any other value is normal.
 */
static void test_flush(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG1;

    wr(qts, b, FLUSH, 0xe);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 0);
    wr(qts, b, FLUSH, 0xf);
    g_assert_cmphex(qtest_readl(qts, STOG1_TARGET), ==, 0);
    qtest_writel(qts, STOG1_TARGET, 1);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    g_assert_false(esm_raw(qts, ESM0, STOG1_EVENT));
    /* flush and a timeout together (TI SDL's self-test): a timeout */
    wr(qts, b, TIMEOUT, 1);
    wr(qts, b, ENABLE, 0xf);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);
    g_assert_true(esm_raw(qts, ESM0, STOG1_EVENT));
    wr(qts, b, FLUSH, 0);
    wr(qts, b, ENABLE, 0);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 2);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "timed-out-count"), ==, 1);
    qtest_quit(qts);
}

/*
 * A command timeout (3.2.7.3.1, 3.2.7.3.2.2, 3.2.7.3.3.3): a destination
 * that takes 128 gasket clocks to accept a command (property
 * accept-latency; QEMU's targets accept at once by default) with
 * TIMEOUT.TO 100 (at or above the 64 clocks a target takes to answer, so
 * no transaction timeout by itself). The access is ended with two
 * interrupts, ERR.CMD (the command onto the timeout queue) and
 * ERR.TIMEOUT (the transaction timing out from it, its information
 * recorded), and the gasket enters software flush (FLUSH.FL 0xF): the
 * next access is flushed. Service: clear ERR.CMD (the gasket stays in
 * flush), service the timeout, clear FL to re-enable.
 */
static void test_cmd_timeout(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
                                 " -global ti-k3-stog.accept-latency=128");
    uint64_t b = STOG1;

    /* disabled: the target answers, nothing logged */
    wr(qts, b, TIMEOUT, 100);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);

    wr(qts, b, ENABLE, 0xf);
    g_assert_cmphex(qtest_readl(qts, STOG1_TARGET + 0x10), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 5);        /* CMD, TIMEOUT */
    g_assert_cmphex(rd(qts, b, ERR), ==, 5);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0xf);        /* software flush */
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 1);    /* VAL, read */
    g_assert_cmphex(rd(qts, b, ERR_BYT), ==, 4);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_U), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x10);
    g_assert_true(esm_raw(qts, ESM0, STOG1_EVENT));
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "cmd-timed-out-count"),
                    ==, 1);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "timed-out-count"), ==, 1);

    /* in flush mode the next command is not forwarded: flushed */
    qtest_writel(qts, STOG1_TARGET + 0x8, 1);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 1);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "cmd-timed-out-count"),
                    ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x10);

    /* 3.2.7.3.3.3: clear ERR.CMD; the gasket stays in flush */
    wr(qts, b, ERR, 4);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0xf);
    /* 3.2.7.3.3.1: the timeout's service */
    wr(qts, b, ERR_TM_INFO, 1);
    wr(qts, b, ERR, 1);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    esm_clear(qts, ESM0, STOG1_EVENT);
    g_assert_false(esm_raw(qts, ESM0, STOG1_EVENT));

    /* re-enabled (FL cleared): the hung destination times out again */
    wr(qts, b, FLUSH, 0);
    qtest_writel(qts, STOG1_TARGET + 0x8, 1);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 5);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0xf);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 5);    /* VAL, write */
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x8);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "cmd-timed-out-count"),
                    ==, 2);

    /* a timeout above the accept time: the target answers again */
    wr(qts, b, ERR_TM_INFO, 1);
    wr(qts, b, ERR, 5);
    wr(qts, b, TIMEOUT, 0x10000000);
    wr(qts, b, FLUSH, 0);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "cmd-timed-out-count"),
                    ==, 2);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 1);
    qtest_quit(qts);
}

/* An MCU gasket on the FSS0 data window, to MCU_ESM0 event 48. */
static void test_mcu(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = B3;

    wr(qts, b, ENABLE, 0xf);
    wr(qts, b, TIMEOUT, 1);
    qtest_readq(qts, B3_TARGET + 0x100);
    g_assert_cmphex(rd(qts, b, ERR), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_BYT), ==, 8);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, B3_TARGET + 0x100);
    g_assert_true(esm_raw(qts, MCU_ESM0, B3_EVENT));
    qtest_quit(qts);
}

/*
 * TIMER: CNTR counts the gasket clock while enabled, wraps at TO, EON
 * counts the wraps (2 bits); a write clears.
 */
static void test_timer(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG1;
    uint32_t t;

    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, TIMER), ==, 0);      /* disabled */
    wr(qts, b, TIMEOUT, 1000);                      /* 4 us per eon */
    wr(qts, b, ENABLE, 0xf);
    qtest_clock_step(qts, 2000);                    /* 500 clocks */
    t = rd(qts, b, TIMER);
    g_assert_cmphex(t >> 30, ==, 0);
    g_assert_cmpuint(t & 0x3fffffff, ==, 500);
    qtest_clock_step(qts, 8000);                    /* 2500 clocks */
    t = rd(qts, b, TIMER);
    g_assert_cmphex(t >> 30, ==, 2);
    g_assert_cmpuint(t & 0x3fffffff, ==, 500);
    qtest_clock_step(qts, 8000);                    /* 4500: EON wraps */
    t = rd(qts, b, TIMER);
    g_assert_cmphex(t >> 30, ==, 0);
    g_assert_cmpuint(t & 0x3fffffff, ==, 500);
    wr(qts, b, ENABLE, 0);
    qtest_clock_step(qts, 8000);
    g_assert_cmphex(rd(qts, b, TIMER), ==, t);      /* stopped */
    wr(qts, b, TIMER, 0);                           /* SDL_TOG_reset */
    g_assert_cmphex(rd(qts, b, TIMER), ==, 0);
    qtest_quit(qts);
}

/*
 * The MTOGs' self-test (sheet 76 MAIN_MTOGn_CTRL / MCU_MTOG0_CTRL; TI
 * SDL SDL_MTOG_start / forceTimeout / reset): FORCE_TIMEOUT 0x95 with
 * TIMEOUT_EN 1 raises the gasket's ESM event until TIMEOUT_EN is 0;
 * without TIMEOUT_EN, or another value, nothing.
 */
static void test_mtog(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    const uint64_t main0 = 0x00104600, gsk16 = 0x00104640;
    const uint64_t mcu0 = 0x40f04300;

    qtest_writel(qts, main0, 0x00950000);           /* EN 0: ignored */
    g_assert_false(esm_raw(qts, ESM0, 382));
    qtest_writel(qts, main0, 0x00008003);           /* SDL_MTOG_start */
    qtest_writel(qts, main0, 0x00948003);
    g_assert_false(esm_raw(qts, ESM0, 382));
    qtest_writel(qts, main0, 0x00958003);           /* forceTimeout */
    g_assert_true(esm_raw(qts, ESM0, 382));
    qtest_writel(qts, main0, 0x00008003);           /* FORCE 0, EN 1 */
    esm_clear(qts, ESM0, 382);
    g_assert_true(esm_raw(qts, ESM0, 382));         /* still timed out */
    qtest_writel(qts, main0, 0x00000003);           /* SDL_MTOG_reset */
    esm_clear(qts, ESM0, 382);
    g_assert_false(esm_raw(qts, ESM0, 382));

    qtest_writel(qts, gsk16, 0x00958000);           /* MAIN R5: MCU_ESM0 */
    g_assert_true(esm_raw(qts, MCU_ESM0, 44));
    g_assert_false(esm_raw(qts, ESM0, 382));
    qtest_writel(qts, mcu0, 0x00958000);
    g_assert_true(esm_raw(qts, MCU_ESM0, 39));

    /* a reset brings TIMEOUT_EN back to 0: no timeout left held */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    qtest_writel(qts, gsk16, 0x00008000);           /* EN 1, FORCE 0 */
    qtest_writel(qts, mcu0, 0x00008000);
    g_assert_false(esm_raw(qts, MCU_ESM0, 44));
    g_assert_false(esm_raw(qts, MCU_ESM0, 39));
    qtest_quit(qts);
}

/*
 * 8- and 16-bit accesses reach only their bytes, a 64-bit one two
 * registers (the HW-VERIFY(bus) reading in ti-k3-stog.c).
 */
static void test_widths(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG1;

    g_assert_cmphex(qtest_readb(qts, b + PID + 1), ==, 0x61);
    g_assert_cmphex(qtest_readw(qts, b + PID + 2), ==, 0x6606);
    g_assert_cmphex(qtest_readq(qts, b + PID), ==, 0x0020000466066100ULL);
    qtest_writeb(qts, b + TIMEOUT, 0x5a);
    g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x3fffff5a);
    qtest_writew(qts, b + TIMEOUT + 2, 0x0001);
    g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x0001ff5a);
    qtest_writeq(qts, b + FLUSH, 0x123456780000000fULL);   /* + TIMEOUT */
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0xf);
    g_assert_cmphex(rd(qts, b, TIMEOUT), ==, 0x12345678);
    /* a byte of W1TS / W1TC: the other bytes write 0, no change */
    wr(qts, b, ERR_RAW, 7);
    qtest_writeb(qts, b + ERR + 1, 0xff);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 7);
    qtest_writeb(qts, b + ERR, 0x2);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 5);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-stog/reset", test_reset);
    qtest_add_func("/j784s4-stog/regs", test_regs);
    qtest_add_func("/j784s4-stog/esm", test_esm);
    qtest_add_func("/j784s4-stog/timeout", test_timeout);
    qtest_add_func("/j784s4-stog/flush", test_flush);
    qtest_add_func("/j784s4-stog/cmd-timeout", test_cmd_timeout);
    qtest_add_func("/j784s4-stog/mcu", test_mcu);
    qtest_add_func("/j784s4-stog/timer", test_timer);
    qtest_add_func("/j784s4-stog/mtog", test_mtog);
    qtest_add_func("/j784s4-stog/widths", test_widths);
    return g_test_run();
}
