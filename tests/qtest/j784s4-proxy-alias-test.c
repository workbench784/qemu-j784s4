/*
 * QTest: the J784S4 main secure proxy (NAVSS0_SEC_PROXY_0, register
 * workbook J784S4_Registers_Public_20250808 sheets 203/204) through every
 * copy of its registers: the base windows, VIRT_ALIAS_0-15 and ALIAS64K
 * (ti_j784s4_sec_proxy_aliases() in hw/arm/ti-j784s4.c, forwarded by
 * address by ti_j784s4_navss_fwd()). The ring proxy's windows are mapped
 * by trunk's TRM alias piece and tested there.
 *
 * Addresses: TRM SPRUJ52E Table 2-1 (NAVSS0_ALIAS64K_SEC_PROXY0_CFG_RT
 * 0x4A24000000, _SCFG 0x4A28000000, _SRC_TARGET_DATA 0x4A2C000000;
 * NAVSS0_VIRT_ALIAS_n_* at 0x4B00000000 + 0x10000000 n + (base -
 * 0x30000000)). The ALIAS64K layout is the model's (its HW-VERIFY in
 * hw/arm/ti-j784s4.c): thread j's 4 KB of RT and target data in 64 KB
 * page j; in SCFG the global registers at 0 and thread j's at 64 KB j +
 * 4 KB. Resets: every alias row of the workbook has the base row's.
 *
 * Complements j784s4-secproxy-regs-test (a few views, a TISCI round trip,
 * the completion byte, debug reads): here every one of the 18 copies for
 * the resets, a write through each copy read through all the others, the
 * boot firewalls through each copy, the window ends and the error state.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SP_MMRS         0x31140000ULL
#define SP_RT           0x32400000ULL
#define SP_SCFG         0x32800000ULL
#define SP_DATA         0x32c00000ULL
#define SP_RT_A64       0x4a24000000ULL
#define SP_SCFG_A64     0x4a28000000ULL
#define SP_DATA_A64     0x4a2c000000ULL

#define VA(n, base)     (0x4b00000000ULL + 0x10000000ULL * (n) + \
                         ((base) - 0x30000000ULL))
#define A64(a64, page)  ((a64) + 0x10000ULL * (page))
#define THR(t)          (0x1000ULL * (t))
#define FREE_THR        200     /* in no TISCI allocation */
#define NCOPIES         18

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/* qtest as a host on the proxy's firewalls ("4688,4704,...") or none */
static void host_fwls(QTestState *qts, const char *v)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc/fwl', 'property': "
                         "'qtest-host-fwls', 'value': %s } }", v);

    g_assert_false(qdict_haskey(r, "error"));
    qobject_unref(r);
}

/*
 * Every copy of a base address: the base, VIRT_ALIAS_0-15 and, when the
 * region has one (@a64 not 0), its ALIAS64K address.
 */
static int copies(uint64_t base, uint64_t region, uint64_t a64,
                  uint64_t *out)
{
    uint64_t off = base - region;
    int k = 0;

    out[k++] = base;
    for (int n = 0; n < 16; n++) {
        out[k++] = VA(n, base);
    }
    if (a64 == SP_SCFG_A64 && off >= 0x1000) {
        /* thread j's SCFG (base 0x1000 + 4 KB j) at 64 KB j + 4 KB */
        out[k++] = A64(a64, off / 0x1000 - 1) + 0x1000 + off % 0x1000;
    } else if (a64) {
        out[k++] = A64(a64, off / 0x1000) + off % 0x1000;
    }
    return k;
}

typedef struct Reset {
    uint64_t base, region, a64;
    uint32_t val;
    const char *name;
} Reset;

/* workbook resets of every register kind, through every copy */
static void test_resets(void)
{
    static const Reset r[] = {
        { SP_MMRS + 0x0, SP_MMRS, 0, 0x66367100, "SEC_PROXY0_CFG_MMRS_PID" },
        { SP_MMRS + 0x4, SP_MMRS, 0, 0x00400172, "SEC_PROXY0_CFG_MMRS_CONFIG" },
        { SP_MMRS + 0x14, SP_MMRS, 0, 0xffff, "SEC_PROXY0_CFG_MMRS_GLB_EVT" },
        { SP_RT + THR(FREE_THR), SP_RT, SP_RT_A64, 0, "THREAD_STATUS" },
        { SP_RT + THR(FREE_THR) + 4, SP_RT, SP_RT_A64, 0, "THREAD_THR" },
        { SP_SCFG + 0x0, SP_SCFG, SP_SCFG_A64, 0, "BUFFER_L" },
        { SP_SCFG + 0x4, SP_SCFG, SP_SCFG_A64, 0, "BUFFER_H" },
        { SP_SCFG + 0x8, SP_SCFG, SP_SCFG_A64, 0x38300000, "TARGET_L" },
        { SP_SCFG + 0xc, SP_SCFG, SP_SCFG_A64, 0, "TARGET_H" },
        { SP_SCFG + 0x10, SP_SCFG, SP_SCFG_A64, 0, "ORDERID" },
        { SP_SCFG + 0x1000 + THR(FREE_THR), SP_SCFG, SP_SCFG_A64, 0,
          "THREAD_CTL" },
        { SP_SCFG + 0x1004 + THR(FREE_THR), SP_SCFG, SP_SCFG_A64, 0xffffffff,
          "THREAD_EVT_MAP" },
        { SP_SCFG + 0x1008 + THR(FREE_THR), SP_SCFG, SP_SCFG_A64, 0,
          "THREAD_DST" },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        uint64_t a[NCOPIES];
        int k = copies(r[i].base, r[i].region, r[i].a64, a);

        for (int j = 0; j < k; j++) {
            uint32_t v = qtest_readl(qts, a[j]);

            if (v != r[i].val) {
                g_test_message("%s at 0x%" PRIx64 ": 0x%x, workbook 0x%x",
                               r[i].name, a[j], v, r[i].val);
            }
            g_assert_cmphex(v, ==, r[i].val);
        }
    }
    /* allocated threads: every copy reads what TIFS set up at the base */
    for (int t = 10; t < 15; t++) {
        uint64_t a[NCOPIES];
        int k = copies(SP_SCFG + 0x1000 + THR(t), SP_SCFG, SP_SCFG_A64, a);
        uint32_t ctl = qtest_readl(qts, a[0]);

        g_assert_cmphex(ctl, !=, 0);
        for (int j = 1; j < k; j++) {
            g_assert_cmphex(qtest_readl(qts, a[j]), ==, ctl);
        }
        k = copies(SP_RT + THR(t), SP_RT, SP_RT_A64, a);
        for (int j = 1; j < k; j++) {
            g_assert_cmphex(qtest_readl(qts, a[j]), ==,
                            qtest_readl(qts, a[0]));
        }
    }
    /*
     * The private word and word 1 of an empty inbound thread (A72_2's
     * notify, 10): 0 through every copy, no side effect (only the
     * completion byte, 0x3f, takes a message)
     */
    for (int w = 0; w < 2; w++) {
        uint64_t a[NCOPIES];
        int k = copies(SP_DATA + THR(10) + 4 * w, SP_DATA, SP_DATA_A64, a);

        for (int j = 0; j < k; j++) {
            g_assert_cmphex(qtest_readl(qts, a[j]), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* a write through one copy is read through every other */
static void check_same(QTestState *qts, uint64_t base, uint64_t region,
                       uint64_t a64, uint32_t v1, uint32_t v2)
{
    uint64_t a[NCOPIES];
    int k = copies(base, region, a64, a);

    for (int w = 0; w < k; w++) {
        uint32_t v = (w & 1) ? v1 : v2;

        qtest_writel(qts, a[w], v);
        for (int j = 0; j < k; j++) {
            g_assert_cmphex(qtest_readl(qts, a[j]), ==, v);
        }
    }
}

static void test_same_register(void)
{
    QTestState *qts = start();

    /* read-only through the aliases too */
    qtest_writel(qts, VA(9, SP_MMRS + 4), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SP_MMRS + 4), ==, 0x00400172);

    /*
     * With qtest not playing a host on the proxy's firewalls; the last
     * write (through ALIAS64K, or VIRT_ALIAS_15) puts the reset back.
     */
    host_fwls(qts, "");
    check_same(qts, SP_MMRS + 0x14, SP_MMRS, 0, 0x4321, 0xffff);
    check_same(qts, SP_RT + THR(FREE_THR) + 4, SP_RT, SP_RT_A64, 0, 3);
    check_same(qts, SP_SCFG + 0x0, SP_SCFG, SP_SCFG_A64, 0, 0x80001000);
    check_same(qts, SP_SCFG + 0x1004 + THR(FREE_THR), SP_SCFG, SP_SCFG_A64,
               0xffffffff, 0x00050006);
    qtest_quit(qts);
}

/*
 * The base's firewalls check an alias access as a base one: with qtest a
 * host (the default qtest-host-fwls), its writes to RT and SCFG land
 * neither at the base nor through any copy.
 */
static void test_firewall(void)
{
    QTestState *qts = start();
    uint64_t thr = SP_RT + THR(14) + 4;     /* A72_2 notify_resp THR */
    uint64_t ctl = SP_SCFG + 0x1000 + THR(13);
    uint32_t v = qtest_readl(qts, thr);
    uint64_t a[NCOPIES];
    int k = copies(thr, SP_RT, SP_RT_A64, a);

    for (int j = 0; j < k; j++) {
        qtest_writel(qts, a[j], v ^ 0x1f);
        g_assert_cmphex(qtest_readl(qts, thr), ==, v);
    }
    v = qtest_readl(qts, ctl);
    k = copies(ctl, SP_SCFG, SP_SCFG_A64, a);
    for (int j = 0; j < k; j++) {
        qtest_writel(qts, a[j], 0);
        g_assert_cmphex(qtest_readl(qts, ctl), ==, v);
    }
    qtest_quit(qts);
}

/* the ends of the ALIAS64K windows: the last thread, and past it */
static void test_alias64k_ends(void)
{
    QTestState *qts = start();

    /* thread 369, the last: THREAD_EVT_MAP_369 in SCFG page 369 */
    g_assert_cmphex(qtest_readl(qts, A64(SP_SCFG_A64, 369) + 0x1004), ==,
                    0xffffffff);
    g_assert_cmphex(qtest_readl(qts, A64(SP_SCFG_A64, 369) + 0x1004), ==,
                    qtest_readl(qts, SP_SCFG + 0x1004 + THR(369)));
    /* page 511 of the 32 MB: no thread, reads 0 */
    g_assert_cmphex(qtest_readl(qts, A64(SP_RT_A64, 511) + 0x800), ==, 0);
    g_assert_cmphex(qtest_readl(qts, A64(SP_SCFG_A64, 511) + 0x1004), ==, 0);
    g_assert_cmphex(qtest_readl(qts, A64(SP_DATA_A64, 511) + 4), ==, 0);
    qtest_quit(qts);
}

/* the error state through the aliases: a read of an outbound thread */
static void test_error(void)
{
    QTestState *qts = start();
    uint32_t st;

    g_assert_cmphex(qtest_readl(qts, SP_RT + THR(FREE_THR)) >> 30, ==, 0);
    qtest_readl(qts, A64(SP_DATA_A64, FREE_THR) + 4);
    st = qtest_readl(qts, VA(15, SP_RT) + THR(FREE_THR));
    g_assert_cmphex(st >> 31, ==, 1);
    g_assert_cmphex(qtest_readl(qts, SP_RT + THR(FREE_THR)), ==, st);
    g_assert_cmphex(qtest_readl(qts, A64(SP_RT_A64, FREE_THR)), ==, st);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/proxy-alias/resets", test_resets);
    qtest_add_func("/j784s4/proxy-alias/same-register", test_same_register);
    qtest_add_func("/j784s4/proxy-alias/firewall", test_firewall);
    qtest_add_func("/j784s4/proxy-alias/alias64k-ends", test_alias64k_ends);
    qtest_add_func("/j784s4/proxy-alias/error", test_error);
    return g_test_run();
}
