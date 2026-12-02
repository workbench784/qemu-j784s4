/*
 * QTest: the J784S4 main NAVSS's UDMAP, ring accelerator (and its proxy),
 * PSILCFG, MCRC and DMA_VIRTID alias windows
 * (ALIAS64K, VIRT_ALIAS_0-15), hw/arm/ti-j784s4-navss-alias.c and
 * ti_j784s4_navss_virt_alias()
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
/* generated */
#include "j784s4-navss-alias-regs.h"

/*
 * Every alias register of sheets 209, 201 and 195 (j = k = 0) reads TI's
 * reset, as does its base register. Reads of the ring FIFOs of an empty,
 * unconfigured ring return 0 (TI's reset) and change nothing.
 */
static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    unsigned bad = 0;

    /*
     * Pass 0 reads every row but the channels' PEERn registers, pass 1 the
     * PEERn rows: a PEERn read of an unpaired channel sets GCFG
     * PSIL_TO.TOUT (hw/dma/ti-k3-udmap.c, HW-VERIFY), so PSIL_TO is read
     * at its reset before any PEERn read.
     */
    for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < ARRAY_SIZE(navss_alias_regs); i++) {
        const NavssAliasReg *r = &navss_alias_regs[i];
        uint32_t a, b;

        if ((strstr(r->name, "_PEER") != NULL) != pass) {
            continue;
        }
        a = qtest_readl(qts, r->addr);
        b = qtest_readl(qts, r->base);

        if (a != r->reset || b != r->reset) {
            g_test_message("%s: alias 0x%" PRIx64 " = 0x%08x, base 0x%"
                           PRIx64 " = 0x%08x, TI reset 0x%08x", r->name,
                           r->addr, a, r->base, b, r->reset);
            bad++;
        }
    }
    }
    g_assert_cmpuint(ARRAY_SIZE(navss_alias_regs), ==, 1520 + 381 + 102);
    g_assert_cmpuint(bad, ==, 0);
    qtest_quit(qts);
}

#define VA(n, base)     (0x4b00000000ULL + 0x10000000ULL * (n) + \
                         ((base) - 0x30000000))

/*
 * The 16 VIRT_ALIAS RCHANRT windows, 24 rows each (rchan 0): a row whose
 * reset is 0 reads 0 from the SoC's catch-all too, so the resets alone do
 * not show the windows mapped. Each row that keeps a value is written
 * through its alias and read at its base: CTL (PAUSE with EN 0: stored,
 * nothing starts), PEER0-15 (rchan 0's THREAD names tchan 0's own thread,
 * a UDMA channel, so the channel keeps the values; bits 31:30 left 0: no
 * enable, no teardown) and PCNT/BCNT/SBCNT (write-to-decrement: 1 written
 * reads one less, -1 written at the base gives the value back). SWTRIG
 * (write-only), STATUS0/1 and STDATA (read 0) give nothing back: they read
 * 0 through the same alias of the RCHANRT region (one alias per region and
 * window, ti_j784s4_navss_virt_alias()).
 */
static void test_rchanrt_mapped(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const char *rt = "_RCHANRT_RCHANRT_";
    unsigned rows = 0, checked = 0;

    qtest_writel(qts, 0x30c00068, 0x1000);      /* RCHAN_THREAD_0 */
    for (size_t i = 0; i < ARRAY_SIZE(navss_alias_regs); i++) {
        const NavssAliasReg *r = &navss_alias_regs[i];
        const char *t = strstr(r->name, rt);
        uint32_t win, v;

        if (!t || !strstr(r->name, "_VIRT_ALIAS_")) {
            continue;
        }
        rows++;
        t += strlen(rt);
        win = (r->addr - 0x4b00000000ULL) / 0x10000000ULL;
        if (!strcmp(t, "CTL_j")) {
            qtest_writel(qts, r->addr, 0x20000000);
            g_assert_cmphex(qtest_readl(qts, r->base), ==, 0x20000000);
            qtest_writel(qts, r->base, 0);
            g_assert_cmphex(qtest_readl(qts, r->addr), ==, 0);
        } else if (g_str_has_prefix(t, "PEER")) {
            v = 0x00a50000 | win << 8 | (r->addr & 0xff);
            qtest_writel(qts, r->addr, v);
            g_assert_cmphex(qtest_readl(qts, r->base), ==, v);
            qtest_writel(qts, r->base, 0);
            g_assert_cmphex(qtest_readl(qts, r->addr), ==, 0);
        } else if (!strcmp(t, "PCNT_j") || !strcmp(t, "BCNT_j") ||
                   !strcmp(t, "SBCNT_j")) {
            v = qtest_readl(qts, r->base);
            qtest_writel(qts, r->addr, 1);
            g_assert_cmphex(qtest_readl(qts, r->base), ==, v - 1);
            qtest_writel(qts, r->base, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, r->addr), ==, v);
        } else {
            g_assert_cmphex(qtest_readl(qts, r->addr), ==, 0);
            continue;
        }
        checked++;
    }
    g_assert_cmpuint(rows, ==, 16 * 24);
    g_assert_cmpuint(checked, ==, 16 * 20);
    qtest_quit(qts);
}

static void test_write_through(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    /* UDMAP TCHAN_TPRI_CTRL_j of tchan 3 (0x100 per channel, 0x64) */
    uint64_t tpri = 0x30b00000 + 3 * 0x100 + 0x64;
    /* UDMAP RFLOW_RFC_j of flow 5 (0x40 per flow, 0x8) */
    uint64_t rfc = 0x30d00000 + 5 * 0x40 + 0x8;
    /* ring accelerator RING_BA_LO_j of ring 7 (0x100 per ring, 0x40) */
    uint64_t balo = 0x31080000 + 7 * 0x100 + 0x40;
    /* UDMAP GCFG EMU_CTRL (0x8), ring accelerator GCFG OVRFLOW (0x20) */
    uint64_t emu = 0x31150008, ovr = 0x31160020;
    uint32_t old;

    /* VIRT_ALIAS_0 and _15: a write through one is the base's and back */
    qtest_writel(qts, VA(0, tpri), 0x30070005);
    g_assert_cmphex(qtest_readl(qts, tpri), ==, 0x30070005);
    qtest_writel(qts, tpri, 0x10010002);
    g_assert_cmphex(qtest_readl(qts, VA(15, tpri)), ==, 0x10010002);
    g_assert_cmphex(qtest_readl(qts, VA(7, tpri)), ==, 0x10010002);

    old = qtest_readl(qts, rfc);
    qtest_writel(qts, VA(15, rfc), old ^ 0x1);
    g_assert_cmphex(qtest_readl(qts, rfc), ==, old ^ 0x1);
    g_assert_cmphex(qtest_readl(qts, VA(0, rfc)), ==, old ^ 0x1);

    qtest_writel(qts, VA(3, balo), 0x12345000);
    g_assert_cmphex(qtest_readl(qts, balo), ==, 0x12345000);
    g_assert_cmphex(qtest_readl(qts, VA(12, balo)), ==, 0x12345000);

    old = qtest_readl(qts, emu);
    qtest_writel(qts, VA(9, emu), old ^ 0x1);
    g_assert_cmphex(qtest_readl(qts, emu), ==, old ^ 0x1);
    g_assert_cmphex(qtest_readl(qts, VA(2, emu)), ==, old ^ 0x1);
    qtest_writel(qts, VA(14, ovr), 0x1234);
    g_assert_cmphex(qtest_readl(qts, ovr), ==, 0x1234);

    /* PSILCFG PSIL_TO (TOUT_CNT 15:0) through VIRT_ALIAS_4 and ALIAS64K */
    qtest_writel(qts, VA(4, 0x31f78010), 0x0000abcd);
    g_assert_cmphex(qtest_readl(qts, 0x31f78010), ==, 0x0000abcd);
    g_assert_cmphex(qtest_readl(qts, 0x4a1f780010ULL), ==, 0x0000abcd);
    qtest_writel(qts, 0x4a1f780010ULL, 0x00001234);
    g_assert_cmphex(qtest_readl(qts, 0x31f78010), ==, 0x00001234);
    /* past the 512 B of registers in the 8 KB window: no register */
    g_assert_cmphex(qtest_readl(qts, 0x4a1f780200ULL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x4a1f781000ULL), ==, 0);

    /*
     * ALIAS64K: channel/ring/monitor n at 64 KB * n. UDMAP TCHANRT_PCNT_j
     * (0x400) of tchan 2 decrements by the value written.
     */
    qtest_writel(qts, 0x4a50000000ULL + 2 * 0x10000 + 0x400, 5);
    g_assert_cmphex(qtest_readl(qts, 0x35000000 + 2 * 0x1000 + 0x400), !=, 0);
    g_assert_cmphex(qtest_readl(qts, 0x4a50000000ULL + 2 * 0x10000 + 0x400),
                    ==, qtest_readl(qts, 0x35000000 + 2 * 0x1000 + 0x400));
    g_assert_cmphex(qtest_readl(qts, 0x35000000 + 3 * 0x1000 + 0x400), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x35000000 + 1 * 0x1000 + 0x400), ==, 0);
    /* the same register through VIRT_ALIAS_6 */
    g_assert_cmphex(qtest_readl(qts, VA(6, 0x35000000 + 2 * 0x1000 + 0x400)),
                    ==, qtest_readl(qts, 0x35000000 + 2 * 0x1000 + 0x400));
    /* the rest of a 64 KB page has no register */
    g_assert_cmphex(qtest_readl(qts, 0x4a50000000ULL + 2 * 0x10000 + 0x1400),
                    ==, 0);
    /* RCHANRT_BCNT_j (0x408) of rchan 1 */
    qtest_writel(qts, 0x4a40000000ULL + 1 * 0x10000 + 0x408, 3);
    g_assert_cmphex(qtest_readl(qts, 0x34000000 + 1 * 0x1000 + 0x408), ==,
                    qtest_readl(qts, 0x4a40000000ULL + 0x10000 + 0x408));
    g_assert_cmphex(qtest_readl(qts, 0x34000000 + 1 * 0x1000 + 0x408), !=, 0);

    /* ring accelerator MON_QUEUE_j (0x4, QUEUE 15:0) of monitor 2 */
    qtest_writel(qts, 0x4a20000000ULL + 2 * 0x10000 + 0x4, 0x0123);
    g_assert_cmphex(qtest_readl(qts, 0x32000000 + 2 * 0x1000 + 0x4), ==,
                    0x0123);
    g_assert_cmphex(qtest_readl(qts, VA(10, 0x32002004)), ==, 0x0123);
    g_assert_cmphex(qtest_readl(qts, 0x32000000 + 1 * 0x1000 + 0x4), ==, 0);

    /*
     * Ring 9 (BA 0x80000000, ELSIZE 1: 8-byte elements, 4 of them, ring
     * mode; RING_SIZE QMODE 31:30, ELSIZE 26:24, ELCNT): a
     * doorbell through the RT ALIAS64K window is the base's: RINGRT_OCC_j
     * counts it, through every window.
     */
    qtest_writel(qts, 0x80000000, 0xcafe0001);
    qtest_writel(qts, 0x31080000 + 9 * 0x100 + 0x40, 0x80000000);
    qtest_writel(qts, 0x31080000 + 9 * 0x100 + 0x48, 0x01000004);
    qtest_writel(qts, 0x4ac0000000ULL + 9 * 0x10000 + 0x10, 1);
    g_assert_cmphex(qtest_readl(qts, 0x3c000000 + 9 * 0x1000 + 0x18), ==,
                    qtest_readl(qts, 0x4ac0000000ULL + 9 * 0x10000 + 0x18));
    g_assert_cmphex(qtest_readl(qts, VA(1, 0x3c000000 + 9 * 0x1000 + 0x18)),
                    ==, qtest_readl(qts, 0x3c000000 + 9 * 0x1000 + 0x18));
    g_assert_cmphex(qtest_readl(qts, 0x3c000000 + 9 * 0x1000 + 0x18), !=, 0);
    /*
     * FIFO window: ring 10 in messaging mode (QMODE 1, ELSIZE 1, 4
     * elements). TI: a peek or tail pop is not for ring mode, and the
     * data is right-justified in each 512 B space, so an 8-byte element
     * sits at 0x1f8 of it. A push at the tail through the ALIAS64K FIFO
     * window (64 KB * 10 + 0x3f8) is the base ring's: OCC 1, the head
     * peeked through the base and VIRT_ALIAS_5 (0x400 + 0x1f8), then
     * popped through ALIAS64K's head space (0x1f8), OCC 0.
     */
    qtest_writel(qts, 0x31080000 + 10 * 0x100 + 0x40, 0x80001000);
    qtest_writel(qts, 0x31080000 + 10 * 0x100 + 0x48, 0x41000004);
    qtest_writeq(qts, 0x4a80000000ULL + 10 * 0x10000 + 0x3f8,
                 0x12345678cafe0002ULL);
    g_assert_cmphex(qtest_readl(qts, 0x3c000000 + 10 * 0x1000 + 0x18), ==, 1);
    g_assert_cmphex(qtest_readq(qts, 0x38000000 + 10 * 0x1000 + 0x5f8), ==,
                    0x12345678cafe0002ULL);
    g_assert_cmphex(qtest_readq(qts, VA(5, 0x38000000 + 10 * 0x1000 +
                                        0x5f8)), ==, 0x12345678cafe0002ULL);
    g_assert_cmphex(qtest_readq(qts, 0x4a80000000ULL + 10 * 0x10000 + 0x1f8),
                    ==, 0x12345678cafe0002ULL);
    g_assert_cmphex(qtest_readl(qts, 0x3c000000 + 10 * 0x1000 + 0x18), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x80001000), ==, 0x12345678cafe0002ULL);
    qtest_quit(qts);
}

/*
 * The other main NAVSS alias windows (TRM SPRUJ52E 2.1 memory map;
 * workbook sheets 166/167, 183, 193): the MCRC, the ring accelerator's
 * proxy and the DMA_VIRTID blocks (the PSILSS's: ti-k3-psilss-test.c,
 * fix-psilss; the secure proxy's: j784s4-secproxy-regs-test.c,
 * fix-sec-proxy).
 * A64K(a, k) is page k of base address a in its ALIAS64K window.
 */
#define A64K(a, k)      (0x4a00000000ULL + 16ULL * ((a) - 0x30000000) + \
                         0x10000ULL * (k))

#define MCRC            0x31f70000
#define PROXY_GCFG      0x31120000
#define PROXY_TARGET    0x33000000
#define PROXY_EVT       0x33400000
#define VIRTID0         0x30a02000

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

/* sheet 183: VIRT_ALIAS_15 of NAVSS0_MCRC_0, MCRC_BUS_SEL (0x140) reset 7 */
static void test_mcrc(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, VA(15, MCRC) + 0x140), ==, 7);
    qtest_writel(q, VA(15, MCRC) + 0x140, 0);
    g_assert_cmphex(qtest_readl(q, MCRC + 0x140), ==, 0);
    g_assert_cmphex(qtest_readl(q, VA(0, MCRC) + 0x140), ==, 0);
    qtest_writel(q, A64K(MCRC, 0) + 0x140, 3);
    g_assert_cmphex(qtest_readl(q, MCRC + 0x140), ==, 3);
    /* the rest of the 64 KB page has no register */
    g_assert_cmphex(qtest_readl(q, A64K(MCRC, 0) + 0x1140), ==, 0);
    qtest_quit(q);
}

/*
 * sheet 193: the proxy's GCFG PID through VIRT_ALIAS_4; proxy 2's
 * PROXY_CTL (0x0) through its ALIAS64K page and VIRT_ALIAS_8; proxy 3's
 * PROXY_EVT_REG (reset FFFFh) through ALIAS64K and VIRT_ALIAS_5
 */
static void test_proxy(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, VA(4, PROXY_GCFG)), ==, 0x66349100);
    qtest_writel(q, A64K(PROXY_TARGET, 2), 0x00010005);
    g_assert_cmphex(qtest_readl(q, PROXY_TARGET + 0x2000), ==, 0x00010005);
    g_assert_cmphex(qtest_readl(q, VA(8, PROXY_TARGET) + 0x2000), ==,
                    0x00010005);
    g_assert_cmphex(qtest_readl(q, PROXY_TARGET + 0x1000), ==, 0);
    g_assert_cmphex(qtest_readl(q, A64K(PROXY_EVT, 3)), ==, 0xffff);
    qtest_writel(q, VA(5, PROXY_EVT) + 0x3000, 0x1234);
    g_assert_cmphex(qtest_readl(q, PROXY_EVT + 0x3000), ==, 0x1234);
    g_assert_cmphex(qtest_readl(q, A64K(PROXY_EVT, 3)), ==, 0x1234);
    qtest_quit(q);
}

/* sheets 166/167: the VIRT_ALIAS copies are the base WINDOW_j registers */
static void test_dma_virtid(void)
{
    QTestState *q = start();

    qtest_writel(q, VA(3, VIRTID0) + 0x10, 5);
    g_assert_cmphex(qtest_readl(q, VIRTID0 + 0x10), ==, 5);
    g_assert_cmphex(qtest_readl(q, VA(15, VIRTID0) + 0x10), ==, 5);
    qtest_writel(q, VIRTID0 + 0x1000 + 0x14, 0x7);       /* DMA_VIRTID_1 */
    g_assert_cmphex(qtest_readl(q, VA(0, VIRTID0 + 0x1000) + 0x14), ==, 7);
    g_assert_cmphex(qtest_readl(q, VA(0, VIRTID0)), ==, 0x66382100);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/navss-alias/resets", test_resets);
    qtest_add_func("/j784s4/navss-alias/write-through", test_write_through);
    qtest_add_func("/j784s4/navss-alias/rchanrt-mapped", test_rchanrt_mapped);
    qtest_add_func("/j784s4/navss-alias/mcrc", test_mcrc);
    qtest_add_func("/j784s4/navss-alias/proxy", test_proxy);
    qtest_add_func("/j784s4/navss-alias/dma-virtid", test_dma_virtid);
    return g_test_run();
}
