/*
 * QTest: target timeout gasket behaviour cases (TRM SPRUJ52E 3.2.7):
 * what an initiator CPU sees of an access a target timeout gasket ends.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * j784s4-stog-test drives the gaskets from qtest, whose accesses ignore
 * the bus response, so it cannot show the "error status back to the
 * initiator" of TRM SPRUJ52E 3.2.7 / "appropriate response" of 3.2.7.3.3
 * Here the A72 makes the access: it runs the
 * firewall-indep EL3 stub (tests/qtest/indep/gen-firewall-indep-stub.py,
 * mode 0: secure EL3, MMU off) and loads or stores one word in
 * ipphy_to_ipphy_stog1's self-test target (RTI0_CFG 0x02200000, TRM Table
 * 5-197):
 *   - gasket idle (reset): the load completes (RTI0 answers);
 *   - flush mode (FLUSH.FL 0xF, 3.2.7.3.1): the load and a store each take
 *     a synchronous external abort (ESR_EL3 EC 25h, DFSC 10h; WnR as the
 *     access), no transaction error interrupt (ERR_RAW 0, ESM0 401 clear);
 *   - transaction timeout (ENABLE 0xF, TIMEOUT 1 as TI SDL's tog test,
 *     3.2.7.3.3.1): the load aborts the same way, the gasket logs it
 *     (ERR_RAW.TIMEOUT, ERR_TM_INFO 1, ERR_VAL valid read, ERR_BYT 4,
 *     ERR_ADDR_L the address) and raises ESM0 event 401.
 * The bus-error reading has its HW-VERIFY(bus) mark at
 * stog_window_access() in hw/misc/ti-k3-stog.c (the A72's view of it:
 * the abort class, as j784s4-fwl-test's a72-abort case).
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "indep/firewall-indep-stub.h"

#define FLUSH           0x10
#define ENABLE          0x0c
#define TIMEOUT         0x14
#define ERR_RAW         0x20
#define ERR_TM_INFO     0x30
#define ERR_VAL         0x38
#define ERR_BYT         0x40
#define ERR_ADDR_L      0x48

#define ESM0            0x00700000ULL
#define ESM_RAW(ev)     (0x400 + 0x20 * ((ev) / 32))

#define STOG1           0x0260a000ULL   /* ipphy_to_ipphy_stog1 */
#define STOG1_TARGET    0x02200000ULL   /* RTI0_CFG, Table 5-197 */
#define STOG1_EVENT     401

#define ST_DONE         1u
#define ST_ABORT        0xfa17u

enum { GASKET_IDLE, GASKET_FLUSH, GASKET_TIMEOUT };

static char *a72_stub;

static bool esm_raw(QTestState *qts, int ev)
{
    return (qtest_readl(qts, ESM0 + ESM_RAW(ev)) >> (ev % 32)) & 1;
}

static int64_t stog1_count(QTestState *qts, const char *prop)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': '/machine/soc/ipphy-stog1', "
                           "'property': %s } }", prop);
    int64_t v = qdict_get_int(rsp, "return");

    qobject_unref(rsp);
    return v;
}

static QTestState *a72_start(void)
{
    QTestState *qts;
    gint64 end;

    qts = qtest_initf("-machine j784s4-evm -accel tcg -device loader,"
                      "file=%s,addr=0x%" PRIx64 ",cpu-num=0", a72_stub,
                      (uint64_t)FWS_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, FWS_MBOX + FWS_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

/* one 32-bit access by the A72 at S-EL3; returns the stub's STATUS */
static uint32_t a72_access(QTestState *qts, bool is_write, uint64_t addr,
                           uint32_t value, uint32_t *esr, uint32_t *val)
{
    uint32_t st = 0;
    gint64 end;

    qtest_writel(qts, FWS_MBOX + FWS_MODE, 0);          /* S-EL3 */
    qtest_writel(qts, FWS_MBOX + FWS_OP, is_write);
    qtest_writel(qts, FWS_MBOX + FWS_VALUE, value);
    qtest_writeq(qts, FWS_MBOX + FWS_ADDR, addr);
    qtest_writel(qts, FWS_MBOX + FWS_GO, 1);
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!st && g_get_monotonic_time() < end) {
        g_usleep(1000);
        st = qtest_readl(qts, FWS_MBOX + FWS_STATUS);
    }
    *esr = qtest_readl(qts, FWS_MBOX + FWS_ESR);
    *val = qtest_readl(qts, FWS_MBOX + FWS_RDVAL);
    return st;
}

static void run_case(int mode, bool is_write)
{
    QTestState *qts = a72_start();
    uint32_t st, esr, val;

    if (mode == GASKET_FLUSH) {
        qtest_writel(qts, STOG1 + FLUSH, 0xf);
    } else if (mode == GASKET_TIMEOUT) {
        qtest_writel(qts, STOG1 + TIMEOUT, 1);
        qtest_writel(qts, STOG1 + ENABLE, 0xf);
    }
    st = a72_access(qts, is_write, STOG1_TARGET, 0, &esr, &val);

    if (mode == GASKET_IDLE) {
        g_assert_cmphex(st, ==, ST_DONE);
        g_assert_cmpint(stog1_count(qts, "flushed-count"), ==, 0);
        g_assert_cmpint(stog1_count(qts, "timed-out-count"), ==, 0);
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_RAW), ==, 0);
        qtest_quit(qts);
        return;
    }

    /* the ended access: a synchronous external abort at EL3 */
    g_assert_cmphex(st, ==, ST_ABORT);
    g_assert_cmphex(esr >> 26, ==, 0x25);
    g_assert_cmphex(esr & 0x3f, ==, 0x10);
    g_assert_cmphex(!!(esr & (1u << 6)), ==, is_write);    /* WnR */

    if (mode == GASKET_FLUSH) {
        g_assert_cmpint(stog1_count(qts, "flushed-count"), ==, 1);
        g_assert_cmpint(stog1_count(qts, "timed-out-count"), ==, 0);
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_RAW), ==, 0);
        g_assert_false(esm_raw(qts, STOG1_EVENT));
    } else {
        g_assert_cmpint(stog1_count(qts, "timed-out-count"), ==, 1);
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_RAW), ==, 1);
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_TM_INFO), ==, 1);
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_VAL) & 5, ==,
                        is_write ? 5 : 1);                 /* VAL, DIR */
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_BYT) & 0x3ff, ==, 4);
        g_assert_cmphex(qtest_readl(qts, STOG1 + ERR_ADDR_L), ==,
                        (uint32_t)STOG1_TARGET);
        g_assert_true(esm_raw(qts, STOG1_EVENT));
    }
    qtest_quit(qts);
}

static void test_idle_completes(void)
{
    run_case(GASKET_IDLE, false);
}

static void test_flush_read_aborts(void)
{
    run_case(GASKET_FLUSH, false);
}

static void test_flush_write_aborts(void)
{
    run_case(GASKET_FLUSH, true);
}

static void test_timeout_read_aborts(void)
{
    run_case(GASKET_TIMEOUT, false);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-gasket-stub-XXXXXX", &a72_stub, &err);
    g_assert_no_error(err);
    g_assert(write(fd, fws_code, sizeof(fws_code)) == sizeof(fws_code));
    close(fd);
    qtest_add_func("/j784s4-timeout-gasket/a72-idle-completes",
                   test_idle_completes);
    qtest_add_func("/j784s4-timeout-gasket/a72-flush-read-aborts",
                   test_flush_read_aborts);
    qtest_add_func("/j784s4-timeout-gasket/a72-flush-write-aborts",
                   test_flush_write_aborts);
    qtest_add_func("/j784s4-timeout-gasket/a72-timeout-read-aborts",
                   test_timeout_read_aborts);
    ret = g_test_run();
    unlink(a72_stub);
    g_free(a72_stub);
    return ret;
}
