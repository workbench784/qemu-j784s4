/*
 * QTest: TRM chapter 2 (Memory Maps) as the model's catch-all shows it.
 *
 * TI's text: TRM SPRUJ52E 2.1 Table 2-1 (MAIN), 2.2 Table 2-2 (MCU), 2.3
 * Table 2-3 (WKUP): region names, start addresses and sizes, many of
 * them overlapping or listed twice under two names; 2.4: locations not
 * in the tables are not to be accessed (3.2.5: the interconnect's null
 * slave answers them and logs a null error in the CBASS's _ERR block of
 * the domain); 2.4/2.5: Tables 2-1..2-3 are the view of the
 * COMPUTE_CLUSTER0 (A72) processors. qtest's accesses go through the
 * A72s' address space (system memory).
 *
 * What the cases look at: the -d unimp line of each access (the region's
 * name, "(TRM NAME+offset)" where a TI device-tree bus window covers the
 * TRM region, or "hole: ... between NAME and NAME [fault, null-err
 * CBASS]") and the "unmodelled-counts" property.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

static char *counts(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': '/machine/soc',"
                         " 'property': 'unmodelled-counts' } }");
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

/* a line of @text holding @a and, after it, @b */
static void expect_line(const char *text, const char *a, const char *b)
{
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);

    for (int i = 0; lines[i]; i++) {
        const char *p = strstr(lines[i], a);

        if (p && (!b || strstr(p, b))) {
            return;
        }
    }
    g_printerr("no line with \"%s\" then \"%s\" in:\n%s\n", a, b ? b : "",
               text);
    g_assert_not_reached();
}

static void expect_none(const char *text, const char *a)
{
    if (strstr(text, a)) {
        g_printerr("unexpected \"%s\" in:\n%s\n", a, text);
    }
    g_assert_null(strstr(text, a));
}

typedef struct Run {
    QTestState *qts;
    char *log;
} Run;

static void run_start(Run *r, const char *extra)
{
    int fd = g_file_open_tmp("j784s4-memmap-XXXXXX.log", &r->log, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    r->qts = qtest_initf("-machine j784s4-evm %s -d unimp -D %s", extra,
                         r->log);
}

/* quit, return the log text and the counts */
static void run_end(Run *r, char **text, char **c)
{
    *c = counts(r->qts);
    qtest_quit(r->qts);
    g_assert_true(g_file_get_contents(r->log, text, NULL, NULL));
    unlink(r->log);
    g_free(r->log);
}

/*
 * Rows 1-3: regions of Table 2-1 (DFTSS0 0xD10000; the last row,
 * VUSR_DUAL0_VUSR_PORTAL, 4 GB at 0x58_0000_0000), Table 2-2
 * (MCU_R5FSS0_CORE0_ICACHE at 0x54_0000_0000; MAIN2MCU_LVL_INTRTR0_CFG
 * at 0xA10000 is the interrupt router model's) and Table 2-3 (WKUP_SMS0_HSM_WDT_RTI 0x4393_5000, in
 * TI's WKUP_PERIPHERALS bus window) that no model takes are logged and
 * counted by their TRM names.
 */
static void test_trm_tables(void)
{
    g_autofree char *text = NULL, *c = NULL;
    Run r;

    run_start(&r, "");
    g_assert_cmphex(qtest_readl(r.qts, 0xd10004), ==, 0);
    g_assert_cmphex(qtest_readl(r.qts, 0x5800001000ULL), ==, 0);
    qtest_readl(r.qts, 0x5400000100ULL);
    qtest_readl(r.qts, 0x43935000);
    run_end(&r, &text, &c);

    expect_line(text, "DFTSS0: unimplemented device read ",
                "unmodelled block at 0xd10004 [log] by qtest");
    expect_line(text, "VUSR_DUAL0_VUSR_PORTAL: unimplemented device read ",
                "unmodelled block at 0x5800001000 [log] by qtest");
    expect_line(text, "MCU_R5FSS0_CORE0_ICACHE: unimplemented device read ",
                "unmodelled block at 0x5400000100 ");
    expect_line(text, "unmodelled block at 0x43935000 "
                "(TRM WKUP_SMS0_HSM_WDT_RTI+0x0)", NULL);
    expect_line(c, "DFTSS0 0xd10000 block log reads 1 writes 0", NULL);
    expect_line(c, "VUSR_DUAL0_VUSR_PORTAL 0x5800000000 block log reads 1",
                NULL);
    expect_line(c, "MCU_R5FSS0_CORE0_ICACHE 0x5400000000 block log reads 1",
                NULL);
}

/*
 * Row 5: where TRM regions overlap, the smallest names the address
 * (MCU_SA3_SS0_INTAGGR_CFG_UNMAP inside WKUP_SMS0_TIFS_DMSS_HSM, which
 * names the rest), and of two of one size the first in table order
 * (MCU_SA3_SS0_ECCAGGR_CFG before WKUP_SMS0_TIFS_DMSS_HSM_ECC, the same
 * 1 KB at 0x4370_2000; NAVSS0_DDR0_MEM1 before NAVSS0_DDR1_MEM1).
 * Row 7: DDR is RAM where -m puts it (2 GB at 0x8000_0000, the rest at
 * 0x8_8000_0000); past it the DDR window is "external" (the access
 * leaves the SoC).
 */
static void test_overlap_external(void)
{
    g_autofree char *text = NULL, *c = NULL;
    Run r;

    run_start(&r, "-m 4G");
    qtest_readl(r.qts, 0x44840000);
    qtest_readl(r.qts, 0x44a00000);
    qtest_readl(r.qts, 0x43702000);
    qtest_writel(r.qts, 0x80000000, 0x5eed0001);
    qtest_writel(r.qts, 0xfffffffc, 0x5eed0002);
    qtest_writel(r.qts, 0x880000000ULL, 0x5eed0003);
    qtest_writel(r.qts, 0x8fffffffcULL, 0x5eed0004);
    g_assert_cmphex(qtest_readl(r.qts, 0x80000000), ==, 0x5eed0001);
    g_assert_cmphex(qtest_readl(r.qts, 0xfffffffc), ==, 0x5eed0002);
    g_assert_cmphex(qtest_readl(r.qts, 0x880000000ULL), ==, 0x5eed0003);
    g_assert_cmphex(qtest_readl(r.qts, 0x8fffffffcULL), ==, 0x5eed0004);
    qtest_writel(r.qts, 0x900000000ULL, 0x5eed0005);
    g_assert_cmphex(qtest_readl(r.qts, 0x900000000ULL), ==, 0);
    run_end(&r, &text, &c);

    expect_line(text, "unmodelled block at 0x44840000 "
                "(TRM MCU_SA3_SS0_INTAGGR_CFG_UNMAP+0x0)", NULL);
    expect_line(text, "unmodelled block at 0x44a00000 "
                "(TRM WKUP_SMS0_TIFS_DMSS_HSM+0x200000)", NULL);
    expect_line(text, "unmodelled block at 0x43702000 "
                "(TRM MCU_SA3_SS0_ECCAGGR_CFG+0x0)", NULL);
    expect_none(text, "WKUP_SMS0_TIFS_DMSS_HSM_ECC");
    expect_line(text, "NAVSS0_DDR0_MEM1: unimplemented device write ",
                "unmodelled external at 0x900000000 [log] by qtest");
    expect_line(c, "NAVSS0_DDR0_MEM1 0x800000000 external log reads 1 "
                "writes 1", NULL);
    expect_none(c, "NAVSS0_DDR1_MEM1");
}

/*
 * Rows 3, 9, 10: addresses in no region of Tables 2-1..2-3 are holes:
 * a fault (the null slave's error) and a null error captured in the
 * CBASS _ERR of the domain whose regions surround it, or of the one
 * sub-CBASS both neighbours hang off (appendix 20250628 sheets 005/006;
 * ti-j784s4-unmodelled.c hole_sub_cbass(), HW-VERIFY(bus) there):
 * CBASS_INFRA_NON_SAFE0 for 0xA18000 (between MAIN2MCU_LVL_ and
 * _PLS_INTRTR0_CFG, Table 2-2, both its targets), MCU for 0x40F8_0000
 * (where the MCU R5's own view has its VIM, TRM 2.4.4; the A72s' view,
 * Tables 2-1..2-3, has nothing there), WKUP for 0x4200_4000
 * (between WKUP_PSC0 and WKUP_PLLCTRL0, Table 2-3), MAIN for 0x800.
 */
static void test_holes(void)
{
    g_autofree char *text = NULL, *c = NULL;
    Run r;

    run_start(&r, "");
    g_assert_cmphex(qtest_readl(r.qts, 0x800), ==, 0);
    g_assert_cmphex(qtest_readl(r.qts, 0xa18000), ==, 0);
    g_assert_cmphex(qtest_readl(r.qts, 0x42004000), ==, 0);
    g_assert_cmphex(qtest_readl(r.qts, 0x40f80000), ==, 0);
    run_end(&r, &text, &c);

    expect_line(text, "hole: unmodelled read  (size 4, address 0x800) "
                "between PSRAM2KECC0_RAM and CTRL_MMR0_CFG0 [fault, null-err ",
                "MAIN_CBASS0_ERR] by qtest");
    expect_line(text, "hole: unmodelled read  (size 4, address 0xa18000) "
                "between MAIN2MCU_LVL_INTRTR0_CFG and MAIN2MCU_PLS_INTRTR0_CFG"
                " [fault, null-err ", "CBASS_INFRA_NON_SAFE0_ERR] by qtest");
    expect_line(text, "hole: unmodelled read  (size 4, address 0x42004000) "
                "between WKUP_PSC0 and WKUP_PLLCTRL0 [fault, null-err ",
                "WKUP_CBASS0_ERR] by qtest");
    expect_line(text, "hole: unmodelled read  (size 4, address 0x40f80000) "
                "between MCU_CTRL_MMR0_CFG0 and MCU_R5FSS0_CORE0_ATCM "
                "[fault, null-err ", "MCU_CBASS0_ERR] by qtest");
    expect_line(c, "hole 0x0 hole fault reads 4 writes 0", NULL);
}

/*
 * Row 8: COMPUTE_CLUSTERHP0_MSMC_SRAM is a 64 MB window at 0x7000_0000;
 * the MSMC SRAM in it is 8 MB (TRM Table 8-6): RAM to 0x707F_FFFF, the
 * rest of the window holds nothing.
 */
static void test_msmc_window(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, 0x70000000, 0x11112222);
    qtest_writel(qts, 0x707ffffc, 0x33334444);
    qtest_writel(qts, 0x70800000, 0x55556666);
    qtest_writel(qts, 0x73fffffc, 0x77778888);
    g_assert_cmphex(qtest_readl(qts, 0x70000000), ==, 0x11112222);
    g_assert_cmphex(qtest_readl(qts, 0x707ffffc), ==, 0x33334444);
    g_assert_cmphex(qtest_readl(qts, 0x70800000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x73fffffc), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-memmap-behav/trm-tables", test_trm_tables);
    qtest_add_func("/j784s4-memmap-behav/overlap-external",
                   test_overlap_external);
    qtest_add_func("/j784s4-memmap-behav/holes", test_holes);
    qtest_add_func("/j784s4-memmap-behav/msmc-window", test_msmc_window);
    return g_test_run();
}
