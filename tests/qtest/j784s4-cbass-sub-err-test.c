/*
 * QTest: null errors (TRM SPRUJ52E 3.2.5) of holes inside a sub-CBASS,
 * captured in that CBASS's _ERR block, and the interrupt routes of the
 * sub-CBASS _ERR blocks (the implementer's tests).
 *
 * TI's text: TRM 3.2.5 (a transaction that addresses no slave of the
 * address map is captured with its Route ID and address, one at a time,
 * and raises an interrupt); the register workbook's _ERR sheets (offsets,
 * PID 6600D101h, RAW_STAT W1TS, ENABLED_STAT W1TC, ENABLE_SET/CLR); the
 * appendix 20250628 target firewall sheets 005/006 (column IP: which
 * CBASS each target hangs off; a hole between two targets of one CBASS is
 * taken as that CBASS's, see the HW-VERIFY(bus) mark at hole_sub_cbass()
 * in hw/arm/ti-j784s4-unmodelled.c) and interrupt inputs sheet 001
 * (<CBASS>_DEFAULT_ERR_INTR_OUT_0: GIC500SS_SPI_IN 792/793/921/953, the
 * MAIN R5FSSn cores' INTR_IN 364/362/482/483, MAIN2MCU_LVL_INTRTR0 IN
 * 168/156, the MCU R5FSS0 cores' INTR_IN 149/150).
 *
 * /j784s4-cbass-sub-err/pulsar1-window: PULSAR1_MEM_CBASS0 (workbook
 * 228_pulsar1_mem_cbass0, _ERR at 0x02A92000): the holes inside the
 * windows of the NAVSS0 VIRTSS slave port AC_SLV2 (appendix sheet 006,
 * AC_SLV2__MEM0-5), all of whose targets are PULSAR1_MEM_CBASS0's
 * (sheet 005, column IP), are its null errors (HW-VERIFY(bus) mark at
 * hole_sub_cbass()): every log register, held, the clear, EOI, the
 * interrupt on GIC SPI 761; a hole just past a window stays
 * MAIN_CBASS0_ERR's.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MAIN_ERR        0x00b00000ULL
#define ERR_PID         0x00
#define ERR_DEST_ID     0x04
#define HDR0            0x24
#define HDR1            0x28
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define DATA3           0x38
#define RAW             0x50
#define ENABLED         0x54
#define ENABLE_SET      0x58
#define ENABLE_CLR      0x5c
#define EOI             0x60
#define D2_WRITE        (1u << 13)
#define D2_READ         (1u << 12)

/*
 * One hole a sub-CBASS: TRM Tables 2-1 has nothing there, and the TRM
 * regions on both sides are targets of that CBASS in the appendix. All
 * but the first and the last lie under TI's DT bus window
 * CBASS_MAIN_PERIPHERALS (0x01000000-0x0e000000), which the model answers
 * with: still a hole of the TRM map, so still a null error. CBASS_HC2_0's
 * _ERR block is the workbook's other version (PID 66000902h, sheet
 * 018-17-cbass-hc2-0).
 */
static const struct {
    const char *cbass;
    uint64_t err;       /* its _ERR block */
    uint32_t pid;       /* workbook PID reset */
    uint64_t hole;
    int spi;            /* the QEMU GIC input of its OR gate */
} sub[] = {
    { "CBASS_INFRA_NON_SAFE0", 0x00b04000, 0x6600d101, 0x00ada000, 760 }, /* GTC0 CFG3 .. MAIN_CBASS0_ERR */
    { "CBASS_AC_CFG0",         0x02a84000, 0x6600d101, 0x03328000, 761 }, /* PBIST8 .. PBIST5 */
    { "CBASS_DATADEBUG0",      0x02a86000, 0x6600d101, 0x08806000, 761 }, /* CCDEBUGSS2_SYS .. STM0 */
    { "CBASS_CSI0",            0x02a88000, 0x6600d101, 0x04554000, 761 }, /* CSI_RX_IF2 INTD .. DPHY_RX0 */
    { "CBASS_HC_CFG0",         0x02a89000, 0x6600d101, 0x04e58000, 761 }, /* SA2_UL0 EIP_29T2 .. UFS0 */
    { "CBASS_RC0",             0x02a8c000, 0x6600d101, 0x053c0000, 761 }, /* GPMC0_CFG .. EFUSE0 */
    { "CBASS_RC_CFG0",         0x02a8d000, 0x6600d101, 0x04fb4000, 761 }, /* MMCSD1 CTL .. SS */
    { "CBASS_IPPHY0",          0x02a8f000, 0x6600d101, 0x021b8000, 761 }, /* MCSPI7 .. RTI0 */
    { "PULSAR0_SLV_CBASS0",    0x02a91000, 0x6600d101, 0x05a8c000, 761 }, /* R5FSS2 core 1 BTCM .. R5FSS0 COMPARE */
    { "CBASS_IPPHY_SAFE0",     0x02a94000, 0x6600d101, 0x030a8000, 761 }, /* EPWM5 .. ECAP0 */
    { "CBASS_AC_CFG_NONSAFE0", 0x02a97000, 0x6600d101, 0x04790000, 761 }, /* DSI1 wrapper .. DSI0 */
    { "CBASS_HC2_0",           0x02a83000, 0x66000902, 0x05030000, 761 }, /* WIZ16B8M4CT3_2 .. _4 */
    { "CBASS_AC_NONSAFE0",     0x02a85000, 0x6600d101, 0x4f00080000ULL, 761 }, /* VPAC0 .. VPAC1 MSRAM */
};

static uint32_t rd(QTestState *qts, uint64_t base, unsigned off)
{
    return qtest_readl(qts, base + off);
}

/*
 * Each sub-CBASS: its _ERR block at reset (PID, the rest 0), then a write
 * to a hole between two of its targets is logged there (HEADER0 TYPE_F 7
 * and DESTINATION_ID, DATA0/1 the address, DATA2 the write bit, DATA3
 * the byte count) and not in MAIN_CBASS0_ERR; ENABLED_STAT W1TC clears.
 */
static void test_capture(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(sub); i++) {
        uint64_t e = sub[i].err;

        g_test_message("%s: hole 0x%" PRIx64, sub[i].cbass, sub[i].hole);
        g_assert_cmphex(rd(qts, e, ERR_PID), ==, sub[i].pid);
        for (unsigned off = ERR_DEST_ID; off <= EOI; off += 4) {
            g_assert_cmphex(rd(qts, e, off), ==, 0);
        }
        qtest_writel(qts, e + ERR_DEST_ID, 0x100 | i);
        g_assert_cmphex(rd(qts, e, ERR_DEST_ID), ==, i);

        qtest_writel(qts, sub[i].hole, 0x12345678);
        g_assert_cmphex(rd(qts, e, RAW), ==, 1);
        g_assert_cmphex(rd(qts, e, HDR0), ==, 0x07000000 | i);
        g_assert_cmphex(rd(qts, e, HDR1), ==, 0);
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)sub[i].hole);
        g_assert_cmphex(rd(qts, e, DATA1), ==, sub[i].hole >> 32);
        g_assert_cmphex(rd(qts, e, DATA2), ==, D2_WRITE);
        g_assert_cmphex(rd(qts, e, DATA3), ==, 4);
        g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);

        qtest_writel(qts, e + ENABLED, 1);
        g_assert_cmphex(rd(qts, e, RAW), ==, 0);
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)sub[i].hole);
    }
    /* a hole between targets of different CBASSes: MAIN_CBASS0_ERR */
    qtest_writel(qts, 0x800, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, 0x800);
    for (int i = 0; i < ARRAY_SIZE(sub); i++) {
        g_assert_cmphex(rd(qts, sub[i].err, RAW), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * One error at a time (3.2.5): a second hole access of the same CBASS
 * while one is held is not logged; the clear rearms the capture; a read
 * is logged with the read bit and its size. Another sub-CBASS captures
 * its own error meanwhile.
 */
static void test_held(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t e = 0x02a94000, h = 0x030a8000;    /* CBASS_IPPHY_SAFE0 */
    uint64_t e2 = 0x02a8f000, h2 = 0x021b8000;  /* CBASS_IPPHY0 */

    qtest_writel(qts, h, 1);
    g_assert_cmphex(qtest_readw(qts, h + 0x10), ==, 0);
    g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)h);
    g_assert_cmphex(rd(qts, e, DATA2), ==, D2_WRITE);
    g_assert_cmphex(qtest_readb(qts, h2), ==, 0);
    g_assert_cmphex(rd(qts, e2, RAW), ==, 1);
    g_assert_cmphex(rd(qts, e2, DATA0), ==, (uint32_t)h2);
    g_assert_cmphex(rd(qts, e2, DATA2), ==, D2_READ);
    g_assert_cmphex(rd(qts, e2, DATA3), ==, 1);

    qtest_writel(qts, e + ENABLED, 1);
    g_assert_cmphex(qtest_readw(qts, h + 0x10), ==, 0);
    g_assert_cmphex(rd(qts, e, RAW), ==, 1);
    g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)(h + 0x10));
    g_assert_cmphex(rd(qts, e, DATA2), ==, D2_READ);
    g_assert_cmphex(rd(qts, e, DATA3), ==, 2);
    qtest_quit(qts);
}

/* a capture with the interrupt enabled, then cleared */
static void err_irq_on(QTestState *q, uint64_t err, uint64_t hole)
{
    qtest_writel(q, err + ENABLE_SET, 1);
    qtest_writel(q, hole, 0);
    g_assert_cmphex(rd(q, err, ENABLED), ==, 1);
}

static void err_irq_off(QTestState *q, uint64_t err)
{
    qtest_writel(q, err + ENABLED, 1);
    qtest_writel(q, err + ENABLE_CLR, 1);
}

/*
 * The routes of each OR gate's line, one intercepted device a run: the
 * GIC, the MAIN R5FSS0 core 0 VIM (r5f=all), and MAIN2MCU_LVL_INTRTR0
 * (760, 761) or the MCU R5FSS0 core 0 VIM (889, 921). For 760 and 761 a
 * captured hole access drives the line; for 889 and 921 (CBASS_DEBUG0,
 * CBASS_FW0: no hole of theirs in the TRM map) a RAW_STAT write.
 */
static void test_routes(void)
{
    static const struct {
        uint64_t err, hole;     /* hole 0: set RAW_STAT */
        int spi, main_vim, lvl, mcu_vim;
    } r[] = {
        { 0x00b04000, 0x00ada000, 760, 364, 168, -1 },
        { 0x02a94000, 0x030a8000, 761, 362, 156, -1 },
        { 0x02a80000, 0, 889, 482, -1, 149 },
        { 0x00b08000, 0, 921, 483, -1, 150 },
    };

    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        static const char *const dev[] = {
            "/machine/soc/gic", "/machine/soc/main-r5f0-0-vim",
            "/machine/soc/main2mcu-lvl-intr", "/machine/soc/mcu-r5f0-vim",
        };
        int line[] = { r[i].spi, r[i].main_vim, r[i].lvl, r[i].mcu_vim };

        for (int d = 0; d < ARRAY_SIZE(dev); d++) {
            QTestState *q;

            if (line[d] < 0) {
                continue;
            }
            q = qtest_init("-machine j784s4-evm,r5f=all");
            qtest_irq_intercept_in(q, dev[d]);
            g_assert_false(qtest_get_irq(q, line[d]));
            if (r[i].hole) {
                err_irq_on(q, r[i].err, r[i].hole);
            } else {
                qtest_writel(q, r[i].err + ENABLE_SET, 1);
                qtest_writel(q, r[i].err + RAW, 1);
            }
            g_assert_true(qtest_get_irq(q, line[d]));
            err_irq_off(q, r[i].err);
            g_assert_false(qtest_get_irq(q, line[d]));
            qtest_quit(q);
        }
    }
}

/*
 * PULSAR1_MEM_CBASS0's window holes: AC_SLV2__MEM4 past its own _ERR
 * block, MEM3 past PULSAR1_PERIPH_SWITCH_CBASS0's _ERR block, MEM1 past
 * MSRAM_512K2 and MEM2 (no target at all).
 */
static void test_pulsar1_window(void)
{
    static const struct {
        uint64_t hole;
        bool write;
        unsigned size;
    } h[] = {
        { 0x02a92400ULL, true, 4 },     /* AC_SLV2__MEM4 */
        { 0x02a92ffcULL, false, 4 },
        { 0x02a95400ULL, true, 2 },     /* AC_SLV2__MEM3 */
        { 0x02a95fffULL, false, 1 },
        { 0x4f02180000ULL, true, 4 },   /* AC_SLV2__MEM1 past MSRAM_512K2 */
        { 0x4f023ffff8ULL, false, 4 },  /* AC_SLV2__MEM2 */
    };
    const uint64_t e = 0x02a92000ULL, periph = 0x02a95000ULL;
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    g_assert_cmphex(rd(qts, e, ERR_PID), ==, 0x6600d101);
    for (unsigned off = ERR_DEST_ID; off <= EOI; off += 4) {
        g_assert_cmphex(rd(qts, e, off), ==, 0);
    }
    qtest_writel(qts, e + ERR_DEST_ID, 0xff5a);
    g_assert_cmphex(rd(qts, e, ERR_DEST_ID), ==, 0x5a);
    qtest_writel(qts, e + EOI, 0x12345);
    g_assert_cmphex(rd(qts, e, EOI), ==, 0x2345);
    qtest_writel(qts, e + ENABLE_SET, 1);
    g_assert_false(qtest_get_irq(qts, 761));

    for (int i = 0; i < ARRAY_SIZE(h); i++) {
        uint64_t a = h[i].hole;

        g_test_message("PULSAR1_MEM_CBASS0: hole 0x%" PRIx64, a);
        if (h[i].write) {
            if (h[i].size == 4) {
                qtest_writel(qts, a, 0x12345678);
            } else {
                qtest_writew(qts, a, 0x1234);
            }
        } else if (h[i].size == 4) {
            qtest_readl(qts, a);
        } else {
            qtest_readb(qts, a);
        }
        g_assert_cmphex(rd(qts, e, RAW), ==, 1);
        g_assert_cmphex(rd(qts, e, ENABLED), ==, 1);
        g_assert_true(qtest_get_irq(qts, 761));
        g_assert_cmphex(rd(qts, e, HDR0), ==, 0x0700005a);
        g_assert_cmphex(rd(qts, e, HDR1), ==, 0);
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)a);
        g_assert_cmphex(rd(qts, e, DATA1), ==, a >> 32);
        g_assert_cmphex(rd(qts, e, DATA2), ==,
                        h[i].write ? D2_WRITE : D2_READ);
        g_assert_cmphex(rd(qts, e, DATA3), ==, h[i].size);
        g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
        g_assert_cmphex(rd(qts, periph, RAW), ==, 0);

        /* one at a time: a second hole access is not logged */
        qtest_writel(qts, 0x02a92800ULL, 0);
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)a);

        /* ENABLED_STAT W1TC clears and drops the line; the log stays */
        qtest_writel(qts, e + ENABLED, 1);
        g_assert_cmphex(rd(qts, e, RAW), ==, 0);
        g_assert_false(qtest_get_irq(qts, 761));
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)a);
    }

    /* past the window (0x02A93000, before CBASS_IPPHY_SAFE0_ERR): MAIN */
    qtest_writel(qts, 0x02a93000ULL, 1);
    g_assert_cmphex(rd(qts, e, RAW), ==, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, 0x02a93000);
    qtest_quit(qts);
}

/*
 * CBASS_HC2_0 and CBASS_AC_NONSAFE0 (appendix 20250628 sheet 005, column
 * IP): every hole of the TRM map whose two neighbours are targets of the
 * one CBASS is its null error (HW-VERIFY(bus) at hole_sub_cbass()):
 * HC2_0's three (HC2_TO_HC_CFG_STOG5 .. RC_TO_HC2_STOG7, WIZ16B8M4CT3_2 ..
 * _4, PCIE2_DAT0 .. PCIE3_DAT0) and AC_NONSAFE0's one (VPAC0 .. VPAC1
 * MSRAM); the hole's last byte too. A hole with one neighbour not
 * HC2_0's stays MAIN_CBASS0_ERR's: 0x02606400, between RC_TO_HC2_STOG7
 * (CBASS_HC2_0's) and RC_TO_RC_CFG_STOG3 (no row of sheet 005).
 */
static void test_hc2_ac_nonsafe(void)
{
    static const struct {
        uint64_t err, lo, hi;   /* the hole, inclusive */
    } h[] = {
        { 0x02a83000ULL, 0x02604400ULL, 0x02605fffULL },
        { 0x02a83000ULL, 0x05030000ULL, 0x0504ffffULL },
        { 0x02a83000ULL, 0x4408000000ULL, 0x440fffffffULL },
        { 0x02a85000ULL, 0x4f00080000ULL, 0x4f003fffffULL },
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(h); i++) {
        uint64_t e = h[i].err;

        g_test_message("hole 0x%" PRIx64 "-0x%" PRIx64, h[i].lo, h[i].hi);
        qtest_writel(qts, h[i].lo, 0);
        g_assert_cmphex(rd(qts, e, RAW), ==, 1);
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)h[i].lo);
        g_assert_cmphex(rd(qts, e, DATA1), ==, h[i].lo >> 32);
        g_assert_cmphex(rd(qts, e, DATA2), ==, D2_WRITE);
        qtest_writel(qts, e + ENABLED, 1);
        g_assert_cmphex(qtest_readb(qts, h[i].hi), ==, 0);
        g_assert_cmphex(rd(qts, e, RAW), ==, 1);
        g_assert_cmphex(rd(qts, e, DATA0), ==, (uint32_t)h[i].hi);
        g_assert_cmphex(rd(qts, e, DATA1), ==, h[i].hi >> 32);
        g_assert_cmphex(rd(qts, e, DATA2), ==, D2_READ);
        g_assert_cmphex(rd(qts, e, DATA3), ==, 1);
        qtest_writel(qts, e + ENABLED, 1);
        g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    }
    qtest_writel(qts, 0x02606400, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, 0x02606400);
    g_assert_cmphex(rd(qts, 0x02a83000, RAW), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-sub-err/capture", test_capture);
    qtest_add_func("/j784s4-cbass-sub-err/held", test_held);
    qtest_add_func("/j784s4-cbass-sub-err/routes", test_routes);
    qtest_add_func("/j784s4-cbass-sub-err/pulsar1-window",
                   test_pulsar1_window);
    qtest_add_func("/j784s4-cbass-sub-err/hc2-ac-nonsafe",
                   test_hc2_ac_nonsafe);
    return g_test_run();
}
