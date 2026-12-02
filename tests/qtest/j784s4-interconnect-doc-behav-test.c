/*
 * QTest: behaviours of TRM SPRUJ52E 3.1 (System Interconnect Overview)
 * and 3.2.7 (Timeout Gasket) that no other case shows.
 * Expectations
 * from TI's documents only.
 *
 * - domains: 3.1, every memory-mapped access
 *   between modules goes through the system interconnect, which carries
 *   data and configuration, and the MAIN, MCU and WKUP interconnects are
 *   linked (Figure 3-1), so an initiator reaches the targets of every
 *   domain. A72 core 0 (an initiator in VD_CORE) reads the PID of
 *   CTRL_MMR0 (MAIN, 0x00100000, TRM Table 2-1), MCU_CTRL_MMR0 (MCU,
 *   0x40F00000, Table 2-2) and WKUP_CTRL_MMR0 (WKUP, 0x43000000, Table
 *   2-3): register workbook sheet 76 CTRL_MMR_CFG0_PID, reset 61800214h
 *   for all three instances; the targets answer, no abort. Its data store
 *   to DDR (0x80000000, Table 2-1) lands. The A72's accesses come from the
 *   cbass-indep EL3 stub (indep/cbass-indep-stub.h: one 32-bit access per
 *   GO, an abort reported with its ESR).
 * - stog-flush-not-forwarded (3.2.7 T16a): 3.2.7.3.1, in flush mode new
 *   commands are not forwarded to the destination and are flushed;
 *   3.2.7.3.4.2, software leaves flush mode by writing the Flush
 *   register. ipphy_to_ipphy_stog1 (0x0260A000; workbook sheet 135:
 *   FLUSH +10h, FL 3:0, ERR_RAW +20h) guards RTI0_CFG (self-test target
 *   0x02200000, TRM 5.5.32.1 Table 5-197). RTI0's RTICPUC0 (+18h, workbook
 *   sheet 236: R/W, reset 0) written in flush mode keeps its reset value
 *   after flush mode ends; the flushed accesses raise no transaction
 *   error (3.2.7.3.3: its three causes are a timeout, an unexpected
 *   response and a command timeout, none of which a flush is); written
 *   again with flush mode off, it takes the value.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "indep/cbass-indep-stub.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

/* the three CTRL_MMR blocks (TRM Tables 2-1 to 2-3), PID at +0 */
#define CTRL_MMR0       0x00100000ULL
#define MCU_CTRL_MMR0   0x40f00000ULL
#define WKUP_CTRL_MMR0  0x43000000ULL
#define CTRL_MMR_PID    0x61800214u     /* workbook sheet 76 reset */

#define DDR_DATA        0x80300000ULL   /* DDR, TRM Table 2-1 */

/* ipphy_to_ipphy_stog1 and its self-test target RTI0_CFG */
#define STOG1           0x0260a000ULL
#define STOG_FLUSH      0x10
#define STOG_ERR_RAW    0x20
#define FL_ALL          0xfu
#define RTI0            0x02200000ULL
#define RTICPUC0        (RTI0 + 0x18)

/* the A72 stub (indep/cbass-indep-stub.h), loaded at FWS_BASE */
static char *stub_path;

static QTestState *a72_start(void)
{
    QTestState *qts;
    gint64 end;

    qts = qtest_initf(MACHINE_ARGS " -accel tcg -device loader,file=%s,"
                      "addr=0x%" PRIx64 ",cpu-num=0", stub_path,
                      (uint64_t)FWS_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, FWS_MBOX + FWS_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

typedef struct {
    bool done;          /* completed */
    bool fault;         /* an abort was taken */
    uint32_t val;       /* a read's value */
    uint32_t esr;
} A72Access;

/* One 32-bit access by A72 core 0 at S-EL3 (the stub's mode 0) */
static A72Access a72_access(QTestState *qts, bool write, uint64_t addr,
                            uint32_t value)
{
    A72Access r = { 0 };
    uint32_t st = 0;
    gint64 end;

    qtest_writel(qts, FWS_MBOX + FWS_STATUS, 0);
    qtest_writel(qts, FWS_MBOX + FWS_MODE, 0);
    qtest_writel(qts, FWS_MBOX + FWS_OP, write);
    qtest_writel(qts, FWS_MBOX + FWS_VALUE, value);
    qtest_writeq(qts, FWS_MBOX + FWS_ADDR, addr);
    qtest_writel(qts, FWS_MBOX + FWS_GO, 1);
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!st && g_get_monotonic_time() < end) {
        g_usleep(1000);
        st = qtest_readl(qts, FWS_MBOX + FWS_STATUS);
    }
    g_assert(st);
    /* the stub clears GO before it waits for the next one */
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (qtest_readl(qts, FWS_MBOX + FWS_GO) &&
           g_get_monotonic_time() < end) {
        g_usleep(1000);
    }
    r.done = st == 1;
    r.fault = st == 0xFA17;
    r.val = qtest_readl(qts, FWS_MBOX + FWS_RDVAL);
    r.esr = qtest_readl(qts, FWS_MBOX + FWS_ESR);
    return r;
}

/* one interconnect, every domain reached */
static void test_domains(void)
{
    static const struct {
        const char *domain;
        uint64_t base;
    } mmr[] = {
        { "MAIN CTRL_MMR0", CTRL_MMR0 },
        { "MCU_CTRL_MMR0", MCU_CTRL_MMR0 },
        { "WKUP_CTRL_MMR0", WKUP_CTRL_MMR0 },
    };
    QTestState *qts = a72_start();
    A72Access a;

    /* configuration: the targets of the three domains answer the A72 */
    for (int i = 0; i < ARRAY_SIZE(mmr); i++) {
        g_test_message("%s PID", mmr[i].domain);
        a = a72_access(qts, false, mmr[i].base, 0);
        g_assert_true(a.done);
        g_assert_false(a.fault);
        g_assert_cmphex(a.val, ==, CTRL_MMR_PID);
    }

    /* data: the A72's store to DDR lands, and it reads it back */
    qtest_writel(qts, DDR_DATA, 0);
    a = a72_access(qts, true, DDR_DATA, 0x5a5aa5a5u);
    g_assert_true(a.done);
    g_assert_cmphex(qtest_readl(qts, DDR_DATA), ==, 0x5a5aa5a5u);
    a = a72_access(qts, false, DDR_DATA, 0);
    g_assert_true(a.done);
    g_assert_cmphex(a.val, ==, 0x5a5aa5a5u);
    qtest_quit(qts);
}

/* 3.2.7: a command arriving in flush mode is not forwarded */
static void test_stog_flush_not_forwarded(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, RTICPUC0), ==, 0);

    qtest_writel(qts, STOG1 + STOG_FLUSH, FL_ALL);
    g_assert_cmphex(qtest_readl(qts, STOG1 + STOG_FLUSH) & FL_ALL, ==,
                    FL_ALL);
    qtest_writel(qts, RTICPUC0, 0x5a);
    qtest_readl(qts, RTICPUC0);
    g_assert_cmphex(qtest_readl(qts, STOG1 + STOG_ERR_RAW), ==, 0);

    /* software ends flush mode: the write made in it did not land */
    qtest_writel(qts, STOG1 + STOG_FLUSH, 0);
    g_assert_cmphex(qtest_readl(qts, RTICPUC0), ==, 0);

    /* forwarded again: the same write reaches RTI0 */
    qtest_writel(qts, RTICPUC0, 0x5a);
    g_assert_cmphex(qtest_readl(qts, RTICPUC0), ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, STOG1 + STOG_ERR_RAW), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("interconnect-doc-behav-stub-XXXXXX", &stub_path,
                         &err);
    g_assert_no_error(err);
    g_assert(write(fd, fws_code, sizeof(fws_code)) == sizeof(fws_code));
    close(fd);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-interconnect-doc-behav/domains",
                       test_domains);
    }
    qtest_add_func("/j784s4-interconnect-doc-behav/stog-flush-not-forwarded",
                   test_stog_flush_not_forwarded);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
