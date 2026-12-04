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
 * 3.2.7.3.3.1 (re-issue while a count is left), flush mode, TIMER, and
 * unexpected responses (a timed-out target answering late, property
 * late-response).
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
#define STOG8           0x02616000ULL   /* ipphy_to_rti_gpu_stog8 */
#define STOG8_TARGET    0x022f0000ULL   /* RTI15_CFG, Table 5-197 */
#define STOG8_EVENT     411
#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PDCTL(n)    (0x300 + 4 * (n))
#define PSC_MDSTAT(n)   (0x800 + 4 * (n))
#define PSC_MDCTL(n)    (0xa00 + 4 * (n))
#define RTI15_PD        20
#define RTI15_LPSC      86
#define PSC_PTCMD_H     0x124
#define STOG2           0x02612000ULL   /* ac_cfg_to_ac_cfg_non_safe_stog2 */
#define STOG2_TARGET    0x0f400000ULL   /* DMPAC0, Table 5-197 */
#define STOG9           0x02614000ULL   /* stog9 */
#define STOG9_TARGET    0x04210000ULL   /* CODEC0, Table 5-197 */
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
    /* by default no target answers late: no unexpected response */
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 0);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "unexpected-count"), ==, 0);
    qtest_quit(qts);
}

/*
 * Unexpected responses (3.2.7.3.2.3, 3.2.7.3.3.2, 3.2.7.3.1): with
 * property late-response on, the target of a timed-out transaction still
 * answers, 64 gasket clocks (256 ns) after the access; the gasket holds
 * no transaction for it: ERR.UNEXP, ERR_UN_INFO, and the information
 * (ERR_VAL TYP 1, ERR_BYT) when no interrupt is outstanding. A second
 * while one is pending only counts; the service subtracts and re-issues;
 * in flush mode a late response is discarded, and a command flushed
 * (not forwarded) gets none.
 */
static void test_unexpected(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
                                 " -global ti-k3-stog.late-response=on");
    uint64_t b = STOG1;

    wr(qts, b, TIMEOUT, 1);
    wr(qts, b, ENABLE, 0xf);
    g_assert_cmphex(qtest_readl(qts, STOG1_TARGET + 0x10), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);        /* TIMEOUT */
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 0);
    /* service the timeout before the late response comes */
    wr(qts, b, ERR_TM_INFO, 1);
    wr(qts, b, ERR, 1);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    esm_clear(qts, ESM0, STOG1_EVENT);
    qtest_clock_step(qts, 100);                         /* not yet */
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);

    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 2);        /* UNEXP */
    g_assert_cmphex(rd(qts, b, ERR), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 3);    /* VAL, TYP, read */
    g_assert_cmphex(rd(qts, b, ERR_TAG), ==, 0);
    g_assert_cmphex(rd(qts, b, ERR_BYT), ==, 4);
    /* the address is not part of an unexpected response's record */
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x10);
    g_assert_true(esm_raw(qts, ESM0, STOG1_EVENT));
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "unexpected-count"), ==, 1);

    /* a timeout and its late response while UNEXP is pending: lost */
    qtest_writew(qts, STOG1_TARGET + 0x20, 0x1234);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 3);
    g_assert_cmphex(rd(qts, b, ERR_TM_INFO), ==, 1);
    g_assert_cmphex(rd(qts, b, ERR_ADDR_L), ==, STOG1_TARGET + 0x10);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 3);    /* still the read */
    g_assert_cmphex(rd(qts, b, ERR_BYT), ==, 4);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "unexpected-count"), ==, 2);

    /* 3.2.7.3.3.2: service one, the clear re-issues; then the rest */
    wr(qts, b, ERR_UN_INFO, 1);
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 1);
    wr(qts, b, ERR, 2);
    g_assert_cmphex(rd(qts, b, ERR), ==, 3);
    wr(qts, b, ERR_UN_INFO, 3);                         /* floor 0 */
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 0);
    wr(qts, b, ERR, 2);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);        /* TIMEOUT left */
    wr(qts, b, ERR_TM_INFO, 1);
    wr(qts, b, ERR, 1);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);

    /* a write's late response, logged: DIR 1 */
    qtest_writel(qts, STOG1_TARGET + 0x8, 1);
    wr(qts, b, ERR_TM_INFO, 1);
    wr(qts, b, ERR, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_VAL) & 7, ==, 7);    /* VAL, TYP, write */
    wr(qts, b, ERR_UN_INFO, 1);
    wr(qts, b, ERR, 2);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);

    /* 3.2.7.3.1: a late response arriving in flush mode is discarded */
    qtest_readl(qts, STOG1_TARGET);
    wr(qts, b, FLUSH, 0xf);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);        /* no UNEXP */
    g_assert_cmphex(rd(qts, b, ERR_UN_INFO), ==, 0);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "discarded-count"), ==, 1);
    wr(qts, b, ERR_TM_INFO, 1);
    wr(qts, b, ERR, 1);
    /* in flush mode the command is not forwarded: no late response */
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);
    wr(qts, b, FLUSH, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 1);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "unexpected-count"), ==, 3);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "discarded-count"), ==, 1);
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
 * Hardware flush (3.2.7.3, 3.2.7.3.4.2): the flush input from the
 * unprotected side's reset ("ext-flush") sets FLUSH.EXT_FL; while it is
 * high every access to the target is flushed by the gasket, with no
 * interrupt, whatever FL holds; FL stays software's; the input falling
 * ends the flush.
 */
static void test_ext_flush(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG1;

    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    qtest_set_irq_in(qts, "/machine/soc/ipphy-stog1", "ext-flush", 0, 1);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, STOG1_TARGET), ==, 0);
    qtest_writel(qts, STOG1_TARGET, 1);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    g_assert_false(esm_raw(qts, ESM0, STOG1_EVENT));
    /* EXT_FL is read-only; FL is software's and does not end it */
    wr(qts, b, FLUSH, 0xf);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0x8000000f);
    wr(qts, b, FLUSH, 0);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0x80000000);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 3);
    /* the input falls: accesses reach the target again */
    qtest_set_irq_in(qts, "/machine/soc/ipphy-stog1", "ext-flush", 0, 0);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    qtest_readl(qts, STOG1_TARGET);
    g_assert_cmpint(qom_u32(qts, "ipphy-stog1", "flushed-count"), ==, 3);
    qtest_quit(qts);
}

/* RTI15's LPSC (MAIN PSC0 86, power domain 20) to state @next by a GO */
static void rti15_lpsc(QTestState *qts, uint32_t next)
{
    wr(qts, PSC0, PSC_MDCTL(RTI15_LPSC), next);
    wr(qts, PSC0, PSC_PTCMD, 1u << RTI15_PD);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(RTI15_LPSC)) & 0x1f, ==, next);
}

/*
 * The flush input wired to the unprotected side's reset (3.2.7.3):
 * ipphy_to_rti_gpu_stog8's target RTI15 is on LPSC_gpucom (PSC0 LPSC 86,
 * Table 5-11). Out of a machine reset FLUSH reads 0; while the LPSC holds
 * the module reset (SwRstDisable or SyncReset, entered from Enable or
 * Disable) EXT_FL reads 1 and accesses to RTI15 are flushed, with no
 * error logged and no ESM event; leaving reset (Disable, Enable) ends it.
 */
static void test_ext_flush_lpsc(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = STOG8;
    const char *g = "ipphy-to-rti-gpu-stog8";

    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(RTI15_LPSC)) & 0x1f, ==, 0);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    wr(qts, PSC0, PSC_PDCTL(RTI15_PD), 1);
    rti15_lpsc(qts, 3);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    qtest_readl(qts, STOG8_TARGET);
    g_assert_cmpint(qom_u32(qts, g, "flushed-count"), ==, 0);

    rti15_lpsc(qts, 0);                     /* SwRstDisable: module reset */
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0x80000000);
    qtest_readl(qts, STOG8_TARGET);
    qtest_writel(qts, STOG8_TARGET + 0x90, 0);
    g_assert_cmpint(qom_u32(qts, g, "flushed-count"), ==, 2);
    g_assert_cmphex(rd(qts, b, ERR_RAW), ==, 0);
    g_assert_false(esm_raw(qts, ESM0, STOG8_EVENT));

    rti15_lpsc(qts, 2);                     /* Disable: reset released */
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    qtest_readl(qts, STOG8_TARGET);
    g_assert_cmpint(qom_u32(qts, g, "flushed-count"), ==, 2);

    rti15_lpsc(qts, 1);                     /* SyncReset: reset again */
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0x80000000);
    rti15_lpsc(qts, 3);
    g_assert_cmphex(rd(qts, b, FLUSH), ==, 0);
    qtest_readl(qts, STOG8_TARGET);
    g_assert_cmpint(qom_u32(qts, g, "flushed-count"), ==, 2);
    /* the other gaskets' inputs are not wired: still 0 */
    g_assert_cmphex(rd(qts, STOG1, FLUSH), ==, 0);
    qtest_quit(qts);
}

/* LPSC @lpsc of PSC0 in power domain @pd to state @next by a GO */
static void lpsc_go(QTestState *qts, unsigned pd, unsigned lpsc,
                    uint32_t next)
{
    wr(qts, PSC0, PSC_MDCTL(lpsc), next);
    wr(qts, PSC0, pd < 32 ? PSC_PTCMD : PSC_PTCMD_H, 1u << (pd % 32));
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

/*
 * The same wiring for the gaskets whose one self-test target sits on its
 * own LPSC (3.2.7.3, Table 5-197, Table 5-11): ac_cfg stog2 guards DMPAC0
 * (LPSC_DMPAC 103, PD 28), stog9 CODEC0 (LPSC 114, PD 35). Each LPSC's
 * module reset drives only its own gasket's EXT_FL; accesses to the target
 * are flushed (no error, no ESM event) until the LPSC leaves reset.
 */
static void test_ext_flush_lpsc_ac(void)
{
    static const struct {
        const char *name;
        uint64_t b, target, other;
        unsigned pd, lpsc;
        int event;
    } g[] = {
        { "ac-cfg-stog2", STOG2, STOG2_TARGET, STOG9, 28, 103, 410 },
        { "ac-cfg-stog9", STOG9, STOG9_TARGET, STOG2, 35, 114, 405 },
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(g); i++) {
        g_assert_cmphex(rd(qts, g[i].b, FLUSH), ==, 0);
        wr(qts, PSC0, PSC_PDCTL(g[i].pd), 1);
        lpsc_go(qts, g[i].pd, g[i].lpsc, 3);
        g_assert_cmphex(rd(qts, g[i].b, FLUSH), ==, 0);
        qtest_readl(qts, g[i].target);
        g_assert_cmpint(qom_u32(qts, g[i].name, "flushed-count"), ==, 0);

        lpsc_go(qts, g[i].pd, g[i].lpsc, 0);    /* SwRstDisable */
        g_assert_cmphex(rd(qts, g[i].b, FLUSH), ==, 0x80000000);
        g_assert_cmphex(rd(qts, g[i].other, FLUSH), ==, 0);
        qtest_readl(qts, g[i].target);
        g_assert_cmpint(qom_u32(qts, g[i].name, "flushed-count"), ==, 1);
        g_assert_cmphex(rd(qts, g[i].b, ERR_RAW), ==, 0);
        g_assert_false(esm_raw(qts, ESM0, g[i].event));

        lpsc_go(qts, g[i].pd, g[i].lpsc, 1);    /* SyncReset */
        g_assert_cmphex(rd(qts, g[i].b, FLUSH), ==, 0x80000000);
        lpsc_go(qts, g[i].pd, g[i].lpsc, 3);    /* Enable: released */
        g_assert_cmphex(rd(qts, g[i].b, FLUSH), ==, 0);
        qtest_readl(qts, g[i].target);
        g_assert_cmpint(qom_u32(qts, g[i].name, "flushed-count"), ==, 1);
    }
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
 * An initiator's MTOG is idle when it goes through reset (3.2.7.1,
 * 3.2.7.2): MAIN R5FSS0 core 0 (PSC0 LPSC 93, PD_Pulsar_0 24, Table 5-11)
 * behind the MAIN R5 MTOGs 16-23. Nothing is pending in QEMU, so IDLE_STAT
 * reads 1 before, during and after the module reset, the reset is not
 * held off (MDSTAT takes each state at the GO), and the initiator's reset
 * leaves the MTOG's control (CTRL_MMR0) and a forced timeout as they were.
 */
static void test_mtog_initiator_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    const uint64_t gsk16 = 0x00104640;
    static const uint32_t next[] = { 3, 1, 3, 0, 2, 3 };

    qtest_writel(qts, gsk16, 0x00958003);           /* EN 1, forced */
    g_assert_true(esm_raw(qts, MCU_ESM0, 44));
    for (size_t i = 0; i < ARRAY_SIZE(next); i++) {
        lpsc_go(qts, 24, 93, next[i]);
        for (int n = 16; n <= 23; n++) {
            g_assert_cmphex(qtest_readl(qts, 0x00104600 + 4 * n) >> 31,
                            ==, 1);                 /* IDLE_STAT */
        }
        g_assert_cmphex(qtest_readl(qts, gsk16) & 0x00ffffff, ==,
                        0x00958003);
        g_assert_true(esm_raw(qts, MCU_ESM0, 44));
    }
    qtest_writel(qts, gsk16, 0x00000003);           /* SDL_MTOG_reset */
    esm_clear(qts, MCU_ESM0, 44);
    g_assert_false(esm_raw(qts, MCU_ESM0, 44));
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
    qtest_add_func("/j784s4-stog/unexpected", test_unexpected);
    qtest_add_func("/j784s4-stog/cmd-timeout", test_cmd_timeout);
    qtest_add_func("/j784s4-stog/ext-flush", test_ext_flush);
    qtest_add_func("/j784s4-stog/ext-flush-lpsc", test_ext_flush_lpsc);
    qtest_add_func("/j784s4-stog/ext-flush-lpsc-ac", test_ext_flush_lpsc_ac);
    qtest_add_func("/j784s4-stog/mcu", test_mcu);
    qtest_add_func("/j784s4-stog/timer", test_timer);
    qtest_add_func("/j784s4-stog/mtog", test_mtog);
    qtest_add_func("/j784s4-stog/mtog-initiator-reset",
                   test_mtog_initiator_reset);
    qtest_add_func("/j784s4-stog/widths", test_widths);
    return g_test_run();
}
