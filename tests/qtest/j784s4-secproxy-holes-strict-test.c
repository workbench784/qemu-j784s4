/*
 * QTest: TI J784S4 (machine j784s4-evm), strict re-runs of secure proxy
 * and memory-map hole behaviours from TI's documentation.
 *
 * Their other cases (tests/qtest/indep/secproxy-indep-test.c and
 * holes-indep-test.c) mark a disagreement g_test_incomplete, which a suite
 * run reports as a pass: here every expectation is an assertion.
 *
 * Secure proxy, a TISCI host's writes to SCFG and RT do not land:
 *  - TRM SPRUJ52E appendix J784S4_Appendix_Public_20250628 sheet 005
 *    "Target Firewalls": NAVSS0_SEC_PROXY_0 CFG_MMRS, CFG_RT and CFG_SCFG
 *    behind firewall 4704 (channelized 4688 per thread's RT page),
 *    MCU_NAVSS0_SEC_PROXY0's behind 6156 (6152).
 *  - TISCI 12.02.03 "J784S4 Firewall Descriptions": 4704 region 0
 *    0x31140000-0x329FFFFF and 6156 region 1 0x285B0000-0x2A47FFFF, owner
 *    tifs, set at boot to "tifs,rwcd" and "everyone,r"; the target data
 *    regions "everyone,rwcd".
 *  - TRM 10.2.6.2.6.5 (error state: a read of an outbound thread, an
 *    access beyond the message; held "until the status bit is cleared"),
 *    10.2.6.2.9 (direction).
 *  - Register workbook J784S4_Registers_Public_20250808, sheets 202 and
 *    203 (THREAD_STATUS_j, THREAD_THR_j, THREAD_CTL_j, THREAD_EVT_MAP_j,
 *    THREAD_DST_j, BUFFER_H, TARGET_H).
 *  - TISCI 5_soc_doc j784s4 sec_proxy page: NAVSS0 threads 145..305 and
 *    343..369, MCU threads 30..71 and 81..89 are in no allocation.
 * qtest's own accesses are a host's there (hw/arm/ti-j784s4-fwl.c,
 * qtest-host-fwls 4688, 4704, 6152, 6156: Priv ID 1, non-secure,
 * privileged), which is the machine's default: no property is set here.
 *
 * GPMC0 (out of scope as a device; a register stub): the reset values of
 * sheet 127_GPMC0 that the row samples, at GPMC0_CFG 0x05390000 (TRM
 * Table 2-1), served by hw/arm/ti-j784s4-stub-regs.c.inc.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct SP {
    const char *name;
    uint64_t rt, scfg, data;
    int a, b;               /* two free threads */
} SP;

static const SP sp_main = {
    "NAVSS0_SEC_PROXY_0", 0x32400000, 0x32800000, 0x32c00000, 200, 202,
};
static const SP sp_mcu = {
    "MCU_NAVSS0_SEC_PROXY0", 0x2a380000, 0x2a400000, 0x2a480000, 40, 42,
};
static const SP *const sps[] = { &sp_main, &sp_mcu };

#define THR(t)          (0x1000ULL * (t))
/* RT */
#define STATUS(sp, t)   ((sp)->rt + THR(t))
#define THRESH(sp, t)   ((sp)->rt + THR(t) + 4)
/* SCFG */
#define BUFFER_H(sp)    ((sp)->scfg + 0x4)
#define TARGET_H(sp)    ((sp)->scfg + 0xc)
#define CTL(sp, t)      ((sp)->scfg + 0x1000 + THR(t))
#define EVT_MAP(sp, t)  ((sp)->scfg + 0x1004 + THR(t))
#define DST(sp, t)      ((sp)->scfg + 0x1008 + THR(t))
/* TARGET_DATA: word 0 private, words 1..15 the message */
#define DATA(sp, t, w)  ((sp)->data + THR(t) + 4 * (w))

#define ST_ERROR        (1u << 31)
#define CTL_IN          (1u << 31)
#define CTL_MAX(n)      ((uint32_t)(n) << 16)

static const uint32_t probe[] = { 0xffffffff, 0x80050003, 0x00ff0000, 0 };

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/* A host write of each probe value leaves the register as it read before */
static void assert_unwritable(QTestState *qts, const SP *sp, uint64_t a,
                              const char *what)
{
    uint32_t before = qtest_readl(qts, a);

    for (size_t i = 0; i < ARRAY_SIZE(probe); i++) {
        uint32_t got;

        qtest_writel(qts, a, probe[i]);
        got = qtest_readl(qts, a);
        if (got != before) {
            g_test_message("%s %s after a host write of 0x%08x", sp->name,
                           what, probe[i]);
        }
        g_assert_cmphex(got, ==, before);
    }
}

/*
 * A host write to a free thread's THREAD_CTL_j (all ones;
 * outbound, 5 credits, queue 3; inbound, queue 3) leaves CTL 0 and the
 * thread's STATUS 0 (sheets 202/203 resets; firewall 4704 / 6156).
 */
static void test_sp_ctl(void)
{
    static const uint32_t ctl[] = { 0xffffffff, CTL_MAX(5) | 3, CTL_IN | 3 };
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(sps); i++) {
        const SP *sp = sps[i];

        g_assert_cmphex(qtest_readl(qts, CTL(sp, sp->a)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->a)), ==, 0);
        for (size_t k = 0; k < ARRAY_SIZE(ctl); k++) {
            qtest_writel(qts, CTL(sp, sp->a), ctl[k]);
            g_assert_cmphex(qtest_readl(qts, CTL(sp, sp->a)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->a)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * THREAD_EVT_MAP_j and THREAD_DST_j (SCFG) and
 * THREAD_THR_j (RT, the same firewall region) of a free thread keep their
 * reset values (sheets 202/203: EVT_MAP FFFFFFFFh, DST 0, THR 0) against
 * host writes.
 */
static void test_sp_evt_dst_thr(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(sps); i++) {
        const SP *sp = sps[i];

        g_assert_cmphex(qtest_readl(qts, EVT_MAP(sp, sp->a)), ==, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, DST(sp, sp->a)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, THRESH(sp, sp->a)), ==, 0);
        assert_unwritable(qts, sp, EVT_MAP(sp, sp->a), "EVT_MAP");
        assert_unwritable(qts, sp, DST(sp, sp->a), "DST");
        assert_unwritable(qts, sp, THRESH(sp, sp->a), "THR");
    }
    qtest_quit(qts);
}

/*
 * A host write to SCFG BUFFER_H or TARGET_H leaves the
 * value read before (firewall 4704 / 6156).
 */
static void test_sp_scfg_hi(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(sps); i++) {
        const SP *sp = sps[i];

        assert_unwritable(qts, sp, BUFFER_H(sp), "BUFFER_H");
        assert_unwritable(qts, sp, TARGET_H(sp), "TARGET_H");
    }
    qtest_quit(qts);
}

/*
 * The errors a host can cause on a free (outbound, CTL 0)
 * thread through its target data, and cannot clear: a read of the
 * outbound thread sets STATUS ERROR (TRM 10.2.6.2.6.5, 10.2.6.2.9); a
 * host write of STATUS 0 does not land (RT behind 4688 / 4704, 6152 /
 * 6156, "everyone,r"), ERROR stays; a further read while in error leaves
 * it; a write at offset 40h, beyond the message, of another free thread
 * sets ERROR too, and the host's STATUS write does not clear that one
 * either.
 */
static void sp_errors(const SP *sp)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->a)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->b)), ==, 0);

    qtest_readl(qts, DATA(sp, sp->a, 1));
    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->a)) & ST_ERROR, ==,
                    ST_ERROR);
    qtest_writel(qts, STATUS(sp, sp->a), 0);
    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->a)) & ST_ERROR, ==,
                    ST_ERROR);
    qtest_readl(qts, DATA(sp, sp->a, 2));
    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->a)) & ST_ERROR, ==,
                    ST_ERROR);

    qtest_writel(qts, sp->data + THR(sp->b) + 0x40, 0x1234);
    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->b)) & ST_ERROR, ==,
                    ST_ERROR);
    qtest_writel(qts, STATUS(sp, sp->b), 0);
    g_assert_cmphex(qtest_readl(qts, STATUS(sp, sp->b)) & ST_ERROR, ==,
                    ST_ERROR);
    qtest_quit(qts);
}

static void test_sp_errors_main(void)
{
    sp_errors(&sp_main);
}

static void test_sp_errors_mcu(void)
{
    sp_errors(&sp_mcu);
}

/*
 * GPMC0_CFG (0x05390000, 1 KB) reads the reset values of
 * sheet 127_GPMC0: the identity (GPMC_REVISION 60h) and the registers
 * with a non-zero reset that the row samples; chip select 0's
 * GPMC_CONFIG1_0 reads 0.
 */
#define GPMC0_CFG   0x05390000ULL

static void test_gpmc_resets(void)
{
    static const struct {
        const char *name;
        uint32_t off, reset;
    } regs[] = {
        { "GPMC_REVISION", 0x000, 0x00000060 },
        { "GPMC_SYSCONFIG", 0x010, 0 },
        { "GPMC_IRQSTATUS", 0x018, 0 },
        { "GPMC_TIMEOUT_CONTROL", 0x040, 0x00001ff0 },
        { "GPMC_CONFIG", 0x050, 0x00000a00 },
        { "GPMC_STATUS", 0x054, 0x00000001 },
        { "GPMC_CONFIG1_0", 0x060, 0 },
        { "GPMC_CONFIG2_0", 0x064, 0x00101001 },
        { "GPMC_CONFIG3_0", 0x068, 0x22060514 },
        { "GPMC_CONFIG4_0", 0x06c, 0x10057016 },
        { "GPMC_CONFIG5_0", 0x070, 0x010f1111 },
        { "GPMC_CONFIG6_0", 0x074, 0x8f070000 },
        { "GPMC_CONFIG7_0", 0x078, 0x00000f40 },
        { "GPMC_PREFETCH_CONFIG1", 0x1e0, 0x00004000 },
        { "GPMC_ECC_CONFIG", 0x1f4, 0x00001030 },
        { "GPMC_ECC_SIZE_CONFIG", 0x1fc, 0xfffff000 },
    };
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        uint32_t got = qtest_readl(qts, GPMC0_CFG + regs[i].off);

        if (got != regs[i].reset) {
            g_test_message("%s (+0x%x)", regs[i].name, regs[i].off);
        }
        g_assert_cmphex(got, ==, regs[i].reset);
    }
    /* the identity register is read-only */
    qtest_writel(qts, GPMC0_CFG, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, GPMC0_CFG), ==, 0x60);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-secproxy-holes-strict/secproxy/ctl", test_sp_ctl);
    qtest_add_func("/j784s4-secproxy-holes-strict/secproxy/evt-dst-thr",
                   test_sp_evt_dst_thr);
    qtest_add_func("/j784s4-secproxy-holes-strict/secproxy/scfg-hi", test_sp_scfg_hi);
    qtest_add_func("/j784s4-secproxy-holes-strict/secproxy/errors-main",
                   test_sp_errors_main);
    qtest_add_func("/j784s4-secproxy-holes-strict/secproxy/errors-mcu",
                   test_sp_errors_mcu);
    qtest_add_func("/j784s4-secproxy-holes-strict/holes/gpmc-resets", test_gpmc_resets);
    return g_test_run();
}
