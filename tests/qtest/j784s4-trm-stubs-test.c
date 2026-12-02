/*
 * QTest: J784S4 register stubs closed from the TRM readers' gaps:
 * MCU_I3C0/1, the claim tags and
 * locks of every COMPUTE_CLUSTER0 debug wrapper CTI and of the CTIs TI
 * names alike (the debug wrapper model, by address), WKUP_DDPA0's linked
 * SET/CLR views and the mailbox's partial accesses.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Values from TI's register workbook J784S4_Registers_Public_20250808
 * (sheets 132 MCU_I3C0, 60 COMPUTE_CLUSTER0_DEBUG_WRAP_0, 24 CCDEBUGSS0,
 * 78 WKUP_DDPA0, NAVSS0_MAILBOX_0) and TRM SPRUJ52E 7.1.1.1.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"

#define I3C0_CORE   0x40b88000
#define I3C1_CORE   0x40b98000
#define I3C0_MMR    0x40b80000


/*
 * The name of the region the flat view of address space "memory" gives
 * for @addr, NULL if none: "start-end (prio N, kind): name[ @offset]"
 */
static char *flat_name(const char *mtree, uint64_t addr)
{
    const char *p = strstr(mtree, "AS \"memory\"");
    const char *end = p ? strstr(p, "FlatView #") : NULL;
    g_auto(GStrv) lines = NULL;
    g_autofree char *view = NULL;

    g_assert_nonnull(p);
    view = end ? g_strndup(p, end - p) : g_strdup(p);
    lines = g_strsplit(view, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        unsigned long long lo, hi;
        const char *n = strstr(lines[i], "): ");

        if (!n || sscanf(lines[i], " %llx-%llx", &lo, &hi) != 2 ||
            addr < lo || addr > hi) {
            continue;
        }
        return g_strstrip(g_strdup(n + 3));
    }
    return NULL;
}

static void test_i3c(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    g_autofree char *mtree = qtest_hmp(qts, "info mtree -f");

    /* the interrupt windows lie over the stub, the words around do not */
    for (int k = 0; k < 2; k++) {
        uint64_t c = k ? I3C1_CORE : I3C0_CORE;
        g_autofree char *m0 = flat_name(mtree, c + 0x20);
        g_autofree char *m1 = flat_name(mtree, c + 0x30);
        g_autofree char *s0 = flat_name(mtree, c + 0x40);
        g_autofree char *s1 = flat_name(mtree, c + 0x50);
        g_autofree char *st = flat_name(mtree, c + 0x34);
        g_autofree char *cm = flat_name(mtree, c + 0x38);
        g_autofree char *sl = flat_name(mtree, c + 0x54);

        g_assert_cmpstr(m0, ==, "ti-k3-i3c.mst-int");
        g_assert_cmpstr(m1, ==, "ti-k3-i3c.mst-int");
        g_assert_cmpstr(s0, ==, "ti-k3-i3c.slv-int");
        g_assert_cmpstr(s1, ==, "ti-k3-i3c.slv-int");
        g_assert_nonnull(st);
        g_assert_null(strstr(st, "ti-k3-i3c"));
        g_assert_null(strstr(cm, "ti-k3-i3c"));
        g_assert_null(strstr(sl, "ti-k3-i3c"));
    }

    for (int k = 0; k < 2; k++) {
        uint64_t c = k ? I3C1_CORE : I3C0_CORE;

        /* sheet 132 resets: DEV_ID, CONF_STATUS0/1, REV_ID, CTRL */
        g_assert_cmphex(qtest_readl(qts, c + 0x00), ==, 0x5034);
        g_assert_cmphex(qtest_readl(qts, c + 0x04), ==, 0x7f01016b);
        g_assert_cmphex(qtest_readl(qts, c + 0x08), ==, 0xacc61127);
        g_assert_cmphex(qtest_readl(qts, c + 0x0c), ==, 0xcad13c25);
        g_assert_cmphex(qtest_readl(qts, c + 0x10), ==, 0xc0);
        /* MST_STATUS0: idle, every FIFO empty */
        g_assert_cmphex(qtest_readl(qts, c + 0x34), ==, 0x5003f);
        /* retaining registers at 0xC0 (sheet; TRM text says 0x80) */
        g_assert_cmphex(qtest_readl(qts, c + 0xc0), ==, 0x210);
        g_assert_cmphex(qtest_readl(qts, c + 0xc4), ==, 0x2040000);
        g_assert_cmphex(qtest_readl(qts, c + 0xd0), ==, 0x213);
        g_assert_cmphex(qtest_readl(qts, c + 0x170), ==, 0x226);
        g_assert_cmphex(qtest_readl(qts, c + 0x180), ==, 0xfe00fe);
        /* R/W fields keep a write: PRESCL_CTRL0 31:16, 9:0 */
        qtest_writel(qts, c + 0x14, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, c + 0x14), ==, 0xffff03ff);
    }
    g_assert_cmphex(qtest_readl(qts, I3C0_MMR), ==, 0x68a06100);
    g_assert_cmphex(qtest_readl(qts, I3C0_MMR + 0x10000), ==, 0x68a06100);

    /* MST_IER / MST_IDR set and clear MST_IMR; the W registers read 0 */
    qtest_irq_intercept_out_named(qts, "/machine/soc/mcu_i3c0", "sysbus-irq");
    qtest_writel(qts, I3C0_CORE + 0x20, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x28), ==, 0x7dfff);
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x20), ==, 0);
    qtest_writel(qts, I3C0_CORE + 0x24, 0x00020021);
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x28), ==, 0x5dfde);
    /* no bus, so no status, so no interrupt */
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x30), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    /* the target side: SLV_IER / SLV_IMR, 21:0 */
    qtest_writel(qts, I3C0_CORE + 0x40, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x48), ==, 0x3fffff);
    qtest_writel(qts, I3C0_CORE + 0x44, 0x3fffff);
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x48), ==, 0);
    /* SLV_STATUS1 (0x58), after the target window, is the stub's */
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x58), ==, 0x61133);
    /* the other instance is apart */
    g_assert_cmphex(qtest_readl(qts, I3C1_CORE + 0x28), ==, 0);

    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x28), ==, 0);
    g_assert_cmphex(qtest_readl(qts, I3C0_CORE + 0x14), ==, 0x7c0004);
    qtest_quit(qts);
}

/* the cluster debug wrapper's CTIs (sheet 061): cluster, AN 4 cells */
static const uint64_t dbg_cti[] = {
    0x4c30102000ULL, 0x4c30103000ULL, 0x4c30106000ULL, 0x4c30107000ULL,
    0x4c30109000ULL, 0x4c3010a000ULL, 0x4c33002000ULL, 0x4c33003000ULL,
    0x4c33102000ULL, 0x4c33103000ULL, 0x4c33202000ULL, 0x4c33203000ULL,
    0x4c33302000ULL, 0x4c33303000ULL,
};

#define CLAIMSET    0xfa0
#define CLAIMCLR    0xfa4
#define LAR         0xfb0
#define LSR         0xfb4

/*
 * Claim tags and lock of each CTI, paired by offset within its own 4 KB
 * block: CLAIMSET (0xFA0) reads the implemented tags and sets, CLAIMCLR
 * (0xFA4) reads the tags and clears; LAR (0xFB0) moves LSR (0xFB4). A
 * tag or an unlock on one instance shows on no other.
 */
static void test_debug_wrap(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    g_autofree char *mtree = qtest_hmp(qts, "info mtree -f");

    /*
     * nothing is mapped over the debug wrapper but its firewall and the
     * unmodelled map's stub rows: the flat view gives firewall 2465
     * (DEBUGSS_WRAP0 EXT_APB0, 0x4C30000000-0x4C3FFFFFFF,
     * ti-j784s4-fwl.c.inc) at every CTI while it guards the wrapper, and
     * the stub row itself once the firewall is open to every host (TI's
     * after-boot firewall state maps no
     * interceptor over an open firewall); no other firewall's region
     */
    for (size_t i = 0; i < G_N_ELEMENTS(dbg_cti); i++) {
        g_autofree char *n = flat_name(mtree, dbg_cti[i] + CLAIMSET);
        g_autofree char *n0 = flat_name(mtree, dbg_cti[i]);

        g_assert_nonnull(n);
        g_test_message("CTI 0x%" PRIx64 ": %s", dbg_cti[i], n);
        g_assert_true(g_str_has_prefix(n, "fwl-2465-") ||
                      !g_str_has_prefix(n, "fwl-"));
        g_assert_cmpstr(n0, ==, n);
    }

    for (size_t i = 0; i < G_N_ELEMENTS(dbg_cti); i++) {
        uint64_t b = dbg_cti[i];

        /* a CTI: DEVTYPE 14h, CIDR0 0Dh, locked at reset */
        g_assert_cmphex(qtest_readl(qts, b + 0xfcc), ==, 0x14);
        g_assert_cmphex(qtest_readl(qts, b + 0xff0), ==, 0x0d);
        g_assert_cmphex(qtest_readl(qts, b + LSR), ==, 0x3);
        /* locked: a claim is ignored */
        qtest_writel(qts, b + CLAIMSET, 0x1);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, 0);
        qtest_writel(qts, b + LAR, 0xc5acce55);
        g_assert_cmphex(qtest_readl(qts, b + LSR), ==, 0x1);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMSET), ==, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, 0);
        /* a tag pattern of its own: i + 1, then clear its lowest bit */
        qtest_writel(qts, b + CLAIMSET, (i % 15) + 1);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, (i % 15) + 1);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMSET), ==, 0xf);
    }
    /* each kept its own tag; CLAIMCLR clears only the bits written 1 */
    for (size_t i = 0; i < G_N_ELEMENTS(dbg_cti); i++) {
        uint64_t b = dbg_cti[i];
        uint32_t t = (i % 15) + 1;

        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, t);
        qtest_writel(qts, b + CLAIMCLR, t & -t);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, t & (t - 1));
    }
    /* locking the third (tag 3, now 2) leaves its neighbours open */
    qtest_writel(qts, dbg_cti[2] + LAR, 0);
    g_assert_cmphex(qtest_readl(qts, dbg_cti[2] + LSR), ==, 0x3);
    g_assert_cmphex(qtest_readl(qts, dbg_cti[1] + LSR), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, dbg_cti[3] + LSR), ==, 0x1);
    /* and a write to its CLAIMCLR is ignored while locked */
    qtest_writel(qts, dbg_cti[2] + CLAIMCLR, 0xf);
    g_assert_cmphex(qtest_readl(qts, dbg_cti[2] + CLAIMCLR), ==, 0x2);

    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    for (size_t i = 0; i < G_N_ELEMENTS(dbg_cti); i++) {
        g_assert_cmphex(qtest_readl(qts, dbg_cti[i] + CLAIMCLR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, dbg_cti[i] + LSR), ==, 0x3);
    }
    qtest_quit(qts);
}

/*
 * CTIs whose registers TI names alike (sheet 061's
 * COMPUTE_CLUSTER_DEBUG_WRAP_0_CSCTI_* six times, sheet 025's
 * CCDEBUGSS_ARM_CTI_0_CFG_CSCTI_CFG_* three times):
 * CLAIMSET and CLAIMCLR pair by address (CLAIMSET = CLAIMCLR - 4, in
 * the same 4 KB block), never by name, so each keeps its own tag and lock
 */
static const uint64_t same_name_cti[] = {
    0x4c30104000ULL, 0x4c30105000ULL, 0x4c33004000ULL, 0x4c33104000ULL,
    0x4c33204000ULL, 0x4c33304000ULL,
    0x4c3c006000ULL, 0x4c3c016000ULL, 0x4c3c036000ULL,
};

static void test_debug_wrap_same_name(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const size_t n = G_N_ELEMENTS(same_name_cti);

    for (size_t i = 0; i < n; i++) {
        uint64_t b = same_name_cti[i];

        /* a CTI with 4 claim tags, locked at reset */
        g_assert_cmphex(qtest_readl(qts, b + 0xfcc), ==, 0x14);
        g_assert_cmphex(qtest_readl(qts, b + 0xff0), ==, 0x0d);
        g_assert_cmphex(qtest_readl(qts, b + LSR), ==, 0x3);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, 0);
        qtest_writel(qts, b + LAR, 0xc5acce55);
        g_assert_cmphex(qtest_readl(qts, b + LSR), ==, 0x1);
        qtest_writel(qts, b + CLAIMSET, i + 1);
    }
    /* clearing all of one instance's tags leaves every other one's */
    for (size_t i = 0; i < n; i++) {
        uint64_t b = same_name_cti[i];

        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, i + 1);
        qtest_writel(qts, b + CLAIMCLR, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMSET), ==, 0xf);
        for (size_t j = 0; j < n; j++) {
            if (j != i) {
                g_assert_cmphex(qtest_readl(qts, same_name_cti[j] + CLAIMCLR),
                                ==, j + 1);
            }
        }
        qtest_writel(qts, b + CLAIMSET, i + 1);
    }
    /* a lock on the second cluster CTI and the second cell's CTI 0 only */
    qtest_writel(qts, same_name_cti[1] + LAR, 0);
    qtest_writel(qts, same_name_cti[7] + LAR, 0);
    for (size_t i = 0; i < n; i++) {
        uint64_t b = same_name_cti[i];
        bool locked = i == 1 || i == 7;

        g_assert_cmphex(qtest_readl(qts, b + LSR), ==, locked ? 0x3 : 0x1);
        qtest_writel(qts, b + CLAIMCLR, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + CLAIMCLR), ==,
                        locked ? i + 1 : 0);
    }

    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    for (size_t i = 0; i < n; i++) {
        g_assert_cmphex(qtest_readl(qts, same_name_cti[i] + CLAIMCLR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, same_name_cti[i] + LSR), ==, 0x3);
    }
    qtest_quit(qts);
}

#define DDPA        0x42060000

static void test_ddpa(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, DDPA), ==, 0x6a200100);
    /* INT_EN_SET / INT_EN_CLR: one enable */
    qtest_writel(qts, DDPA + 0x248, 0x3);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x258), ==, 0x3);
    qtest_writel(qts, DDPA + 0x258, 0x1);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x248), ==, 0x2);
    /* INHIBITSLEEP_REQ_SET raw, REQ_CLR masked by the enable */
    qtest_writel(qts, DDPA + 0x14, 0xf);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x14), ==, 0xf);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x24), ==, 0x2);
    qtest_writel(qts, DDPA + 0x24, 0x3);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x14), ==, 0xc);
    /* the other kinds are apart */
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x64), ==, 0);
    /* ACK_SET / ACK_CLR */
    qtest_writel(qts, DDPA + 0x34, 0x10);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x44), ==, 0x10);
    /* PSC_INHIBITSLEEP_SET_j / CLR_j, both words */
    qtest_writel(qts, DDPA + 0x108, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x128), ==, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x124), ==, 0);
    qtest_writel(qts, DDPA + 0x128, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x108), ==, 0);
    /* STAT: no power-AP request comes in */
    g_assert_cmphex(qtest_readl(qts, DDPA + 0x4), ==, 0);
    qtest_quit(qts);
}

#define MBOX0       0x31f80000

static void test_mailbox_partial(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* REVISION 66FCA100h: byte and halfword reads give their part */
    g_assert_cmphex(qtest_readb(qts, MBOX0 + 3), ==, 0x66);
    g_assert_cmphex(qtest_readw(qts, MBOX0 + 2), ==, 0x66fc);
    g_assert_cmphex(qtest_readb(qts, MBOX0 + 1), ==, 0xa1);
    /* a partial write to MESSAGE_0 does not queue anything */
    qtest_writeb(qts, MBOX0 + 0x40, 0x12);
    qtest_writew(qts, MBOX0 + 0x40, 0x1234);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + 0xc0), ==, 0);
    /* nor does one to IRQ_ENABLE_SET_0 enable */
    qtest_writeb(qts, MBOX0 + 0x108, 0x1);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + 0x108), ==, 0);
    /* a partial read of MESSAGE_0 leaves the message queued */
    qtest_writel(qts, MBOX0 + 0x40, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + 0xc0), ==, 1);
    g_assert_cmphex(qtest_readb(qts, MBOX0 + 0x41), ==, 0xbe);
    g_assert_cmphex(qtest_readw(qts, MBOX0 + 0x42), ==, 0xdead);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + 0xc0), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + 0x40), ==, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + 0xc0), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-stubs/i3c", test_i3c);
    qtest_add_func("/j784s4-trm-stubs/debug-wrap", test_debug_wrap);
    qtest_add_func("/j784s4-trm-stubs/debug-wrap-same-name",
                   test_debug_wrap_same_name);
    qtest_add_func("/j784s4-trm-stubs/ddpa", test_ddpa);
    qtest_add_func("/j784s4-trm-stubs/mailbox-partial", test_mailbox_partial);
    return g_test_run();
}
