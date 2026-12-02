/*
 * QTest: the J784S4's unmodelled map
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A TRM-only block (DFTSS0, TRM SPRUJ52E Table 2-1, 0xd10000; STOG0 at
 * 0x780000 is modelled now), a block of
 * TI's dtb (pcie0_rc, 0x2900000) and a hole (0x800: nothing in Table 2-1
 * between PSRAM2KECC0_RAM and CTRL_MMR0_CFG0) are logged with their names
 * under -d unimp; the policies and their overrides show in the
 * "unmodelled-counts" property; "stop" pauses the VM (query-status
 * "debug"). qtest's own accesses ignore a bus error, so "fault" itself is
 * proven by tests/functional/aarch64/test_j784s4_unmodelled.py on an A72.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"

static char *counts(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': '/machine/soc',"
                         " 'property': 'unmodelled-counts' } }");
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static void expect(const char *text, const char *needle)
{
    if (!strstr(text, needle)) {
        g_printerr("missing \"%s\" in:\n%s\n", needle, text);
    }
    g_assert_nonnull(strstr(text, needle));
}

static void test_log(void)
{
    g_autofree char *log = NULL, *text = NULL, *c = NULL;
    QTestState *qts;
    int fd = g_file_open_tmp("j784s4-unmod-XXXXXX.log", &log, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS " -d unimp -D %s", log);
    g_assert_cmphex(qtest_readl(qts, 0xd10004), ==, 0);
    qtest_writel(qts, 0x2900010, 0x1234);
    g_assert_cmphex(qtest_readl(qts, 0x2900010), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x800), ==, 0);
    c = counts(qts);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    expect(text, "DFTSS0: unimplemented "
           "device read  (size 4, offset 0x004) unmodelled block at "
           "0xd10004 [log] by qtest\n");
    expect(text, "pcie0_rc: unimplemented device write (size 4, offset "
           "0x0010, value 0x00001234) unmodelled block at 0x2900010 (TRM ");
    expect(text, "[log] by qtest\n");
    expect(text, "hole: unmodelled read  (size 4, address 0x800) between "
           "PSRAM2KECC0_RAM and CTRL_MMR0_CFG0 [fault, null-err "
           "MAIN_CBASS0_ERR] by qtest\n");
    expect(c, "DFTSS0 0xd10000 block log reads 1 writes 0\n");
    expect(c, "pcie0_rc 0x2900000 block log reads 1 writes 1\n");
    expect(c, "hole 0x0 hole fault reads 1 writes 0\n");
}

static void test_override(void)
{
    g_autofree char *c = NULL;
    QTestState *qts = qtest_init(MACHINE_ARGS
        " -global ti-j784s4.unmodelled-policy=fault"
        " -global ti-j784s4.unmodelled-override=DFTSS*=log,hole=log,"
        "NAVSS0_DDR0_MEM=stop");

    qtest_readl(qts, 0xd10000);
    /* 0x2900000 is INTD REVISION, modelled by ti-j7-pcie; 0x10 falls back */
    qtest_readl(qts, 0x2900010);
    qtest_readl(qts, 0x800);
    c = counts(qts);
    qtest_quit(qts);
    expect(c, "DFTSS0 0xd10000 block log reads 1");
    expect(c, "pcie0_rc 0x2900000 block fault reads 1");
    expect(c, "hole 0x0 hole log reads 1");
}

static void test_stop(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
        " -global ti-j784s4.unmodelled-override=DFTSS*=stop");
    QDict *r;

    r = qtest_qmp(qts, "{ 'execute': 'query-status' }");
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(r, "return"), "status"),
                    ==, "running");
    qobject_unref(r);
    g_assert_cmphex(qtest_readl(qts, 0xd10008), ==, 0);
    r = qtest_qmp(qts, "{ 'execute': 'query-status' }");
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(r, "return"), "status"),
                    ==, "debug");
    g_assert_false(qdict_get_bool(qdict_get_qdict(r, "return"), "running"));
    qobject_unref(r);
    /* MAIN2MCU_LVL_INTRTR0_CFG stays at log: no second stop, the VM runs on after cont */
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    qtest_readl(qts, 0xa10000);
    r = qtest_qmp(qts, "{ 'execute': 'query-status' }");
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(r, "return"), "status"),
                    ==, "running");
    qobject_unref(r);
    qtest_quit(qts);
}

/*
 * The stubbed blocks read TI's reset values (ti-j784s4-stub-regs.c.inc,
 * from the register workbook J784S4_Registers_Public_20250808): R/W bits
 * keep a write, a field TI says reads 0 or clears itself reads 0, TI's
 * counters (R/WD, R/WI, R/WTD, R/WTC) are not RAM, a field table that
 * goes on in a second part of the sheet counts, and a system reset brings
 * TI's values back.
 */
static void test_stub_values(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* 245_USB0 USBSS_DEV TDL_FROM_TRB (0x06020084): bits 31:8 and, in the
     * sheet's part 2, bits 7:0 are R/W */
    qtest_writel(qts, 0x06020084, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x06020084), ==, 0xffffffff);
    /* 112_ELM0 ELM_SYSCONFIG (0x05380010): reset 11h; SOFTRESET (bit 1)
     * reads 0 */
    g_assert_cmphex(qtest_readl(qts, 0x05380010), ==, 0x11);
    qtest_writel(qts, 0x05380010, 0x13);
    g_assert_cmphex(qtest_readl(qts, 0x05380010), ==, 0x11);
    /* 198_NAVSS0_PVU_0 PVU0_SRC_TOG: TIMEOUT (0x30F90014, R/W, reset
     * 3FFFFFFFh); ERR_TM_INFO (0x30F90030) CNT, bits 1:0, is R/WTD: a
     * write does not set it (it would read 3 if stored). The stub served
     * the block; now ti-k3-pvu does, with the same
     * values (tests/qtest/j784s4-pvu-test.c) */
    g_assert_cmphex(qtest_readl(qts, 0x30f90014), ==, 0x3fffffff);
    qtest_writel(qts, 0x30f90014, 0x3);
    qtest_writel(qts, 0x30f90030, 0x3);
    g_assert_cmphex(qtest_readl(qts, 0x30f90014), ==, 0x3);
    g_assert_cmphex(qtest_readl(qts, 0x30f90030), ==, 0);
    /* 127_GPMC0 GPMC_CONFIG7_j, 30h per chip select: CS0 (0x05390078)
     * resets to F40h, CS1-CS7 to F00h; CS7 (0x053901C8) keeps a write
     * (ti-k3-gpmc's now, no longer stub rows) */
    g_assert_cmphex(qtest_readl(qts, 0x05390078), ==, 0xf40);
    g_assert_cmphex(qtest_readl(qts, 0x053900a8), ==, 0xf00);
    qtest_writel(qts, 0x053901c8, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x053901c8), ==, 0xf7f);
    /* Former holes: 205_NAVSS0_TIMERMGR_0 CFG_CONFIG PID
     * (0x30E80000, reset 66F82901h), and a 64-bit read over USB0's PID
     * (68226900h) and USB3P0SS_W1 (10000h), both ti-k3-usbss's now */
    g_assert_cmphex(qtest_readl(qts, 0x30e80000), ==, 0x66f82901);
    g_assert_cmphex(qtest_readq(qts, 0x04104000), ==, 0x0001000068226900ULL);
    /* back to TI's reset */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, 0x06020084), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x053901c8), ==, 0xf00);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-unmodelled/log", test_log);
    qtest_add_func("/j784s4-unmodelled/override", test_override);
    qtest_add_func("/j784s4-unmodelled/stop", test_stop);
    qtest_add_func("/j784s4-unmodelled/stub-values", test_stub_values);
    return g_test_run();
}
