/*
 * QTest for the J784S4 BOLTON_PSC0 (workbook 5_bolt_psc_wrap0, 0x00420000):
 * every register's reset and access from TI's register workbook (table
 * generated), the PTCMD GO transitions of
 * PDCTL/MDCTL into PDSTAT/MDSTAT for all six key module states, and the
 * error/interrupt registers (pending, W1TC clear, INTEVAL, "psc-int").
 * The model: hw/misc/ti-k3-psc.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-psc-regs.h"

#define BOLT        0x00420000ULL
#define BOLT_PATH   "/machine/soc/main-psc1"
#define PTCMD       0x120
#define PTSTAT      0x128
#define INTEVAL     0x018
#define PDSTAT(p)   (0x200 + 4 * (p))
#define PDCTL(p)    (0x300 + 4 * (p))
#define PDCFG(p)    (0x400 + 4 * (p))
#define MDCFG(m)    (0x600 + 4 * (m))
#define MDSTAT(m)   (0x800 + 4 * (m))
#define MDCTL(m)    (0xa00 + 4 * (m))

/* TRM SPRUJ52E Table 5-12: the power domain of BOLTON_PSC0 LPSC 0-26 */
static unsigned bolt_pd(unsigned m)
{
    static const uint8_t first[8] = { 0, 8, 10, 12, 14, 17, 20, 23 };
    unsigned pd = 0;

    for (unsigned i = 0; i < 8; i++) {
        if (m >= first[i]) {
            pd = i;
        }
    }
    return pd;
}

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static uint32_t want_reset(const J784S4PscReg *r, unsigned j)
{
    if (!strcmp(r->name, "MDCFG_j")) {
        return bolt_pd(j) << 16;        /* PWRDOM 20:16 */
    }
    /* PD 0 and PD 3 always on (Table 5-12 "PD can be disabled: No") */
    if (j == 0 || j == 3) {
        if (!strcmp(r->name, "PDSTAT_j")) {
            return 0x301;
        }
        if (!strcmp(r->name, "PDCTL_j")) {
            return 1;
        }
    }
    return r->reset;
}

/* Every register and index of the sheet reads its reset value */
static void test_reset(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_psc_regs_bolt); i++) {
        const J784S4PscReg *r = &j784s4_psc_regs_bolt[i];

        for (unsigned j = 0; j < r->n; j++) {
            uint32_t v = qtest_readl(qts, BOLT + r->off + 4 * j);

            if (v != want_reset(r, j)) {
                g_test_message("%s[%u] = %08x, want %08x", r->name, j, v,
                               want_reset(r, j));
            }
            g_assert_cmphex(v, ==, want_reset(r, j));
        }
    }
    qtest_quit(qts);
}

/*
 * Access per the sheet: R/W fields store exactly their mask; read-only
 * registers ignore writes; W/W1TC/W1TS registers keep no storage and read
 * 0. PTCMD is left out here (a write is a GO, test_transitions).
 */
static void test_access(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_psc_regs_bolt); i++) {
        const J784S4PscReg *r = &j784s4_psc_regs_bolt[i];

        if (!strcmp(r->name, "PTCMD")) {
            continue;
        }
        for (unsigned j = 0; j < r->n; j++) {
            uint64_t a = BOLT + r->off + 4 * j;
            uint32_t before = qtest_readl(qts, a);

            qtest_writel(qts, a, 0xffffffff);
            if (r->rw) {
                g_assert_cmphex(qtest_readl(qts, a), ==, r->rw);
                qtest_writel(qts, a, 0);
                g_assert_cmphex(qtest_readl(qts, a), ==, 0);
            } else if (r->w) {
                g_assert_cmphex(qtest_readl(qts, a), ==, 0);
            } else {
                g_assert_cmphex(qtest_readl(qts, a), ==, before);
            }
        }
    }
    qtest_quit(qts);
}

static void go(QTestState *qts, unsigned pd)
{
    qtest_writel(qts, BOLT + PTCMD, 1u << pd);
    /* instant: no transition in flight once the GO is written */
    g_assert_cmphex(qtest_readl(qts, BOLT + PTSTAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BOLT + PTCMD), ==, 0);
}

static void md(QTestState *qts, unsigned m, uint32_t ctl, unsigned pd,
               uint32_t want)
{
    qtest_writel(qts, BOLT + MDCTL(m), ctl);
    go(qts, pd);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDSTAT(m)), ==, want);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDCTL(m)), ==, ctl & 0x80001f1f);
}

/*
 * PD 1 (PD_GPUCOM1, LPSCs 8 and 9): PDCTL.NEXT and MDCTL.NEXT taken at a
 * GO of the domain only; MDSTAT per state: 0 SwRstDisable 0A00h, 1
 * SyncReset 1A01h, 2 Disable 0E02h, 3 Enable 1E03h (1F03h with LRSTZ), 4
 * AutoSleep 0E04h, 5 AutoWake 1E05h; reserved NEXT 6-31 -> SwRstDisable.
 */
static void test_transitions(void)
{
    QTestState *qts = start();

    qtest_writel(qts, BOLT + PDCTL(1), 1);
    qtest_writel(qts, BOLT + MDCTL(10), 3);         /* PD 2: not in the GO */
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(1)), ==, 0);  /* no GO */
    md(qts, 8, 3, 1, 0x1e03);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(1)), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDSTAT(9)), ==, 0x0a00);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDSTAT(10)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(2)), ==, 0);
    md(qts, 9, 1, 1, 0x1a01);
    md(qts, 8, 0x103, 1, 0x1f03);
    md(qts, 8, 2, 1, 0x0e02);
    md(qts, 8, 4, 1, 0x0e04);
    md(qts, 8, 5, 1, 0x1e05);
    md(qts, 8, 6, 1, 0x0a00);
    md(qts, 8, 0x1f, 1, 0x0a00);
    /* stored-only fields do not change the state */
    md(qts, 8, 0x80001e03, 1, 0x1e03);
    /* domain off: modules to SwRstDisable, PDSTAT 0 */
    qtest_writel(qts, BOLT + MDCTL(8), 0);
    qtest_writel(qts, BOLT + MDCTL(9), 0);
    qtest_writel(qts, BOLT + PDCTL(1), 0);
    go(qts, 1);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDSTAT(8)), ==, 0x0a00);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDSTAT(9)), ==, 0x0a00);
    /* PD 2 by its own GO */
    qtest_writel(qts, BOLT + PDCTL(2), 1);
    go(qts, 2);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(2)), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDSTAT(10)), ==, 0x1e03);
    /* PDCFG and MDCFG stay constant through the transitions */
    g_assert_cmphex(qtest_readl(qts, BOLT + PDCFG(2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BOLT + MDCFG(10)), ==, 2 << 16);
    qtest_quit(qts);
}

/*
 * Errors and interrupts: no IcePick emulation in QEMU, so nothing pends:
 * MERRPR/PERRPR/EPCPR 0, clears read 0; INTEVAL *SET bits each pulse
 * "psc-int", the *EV bits re-evaluate and, nothing pending, do not.
 */
static void test_interrupts(void)
{
    QTestState *qts = start();
    static const uint32_t set[] = { 1u << 17, 1u << 18, 1u << 19 };

    qtest_irq_intercept_out_named(qts, BOLT_PATH, "psc-int");
    qtest_writel(qts, BOLT + INTEVAL, 0x7);         /* ALLEV, ERREV, EPCEV */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);
    for (unsigned i = 0; i < ARRAY_SIZE(set); i++) {
        qtest_writel(qts, BOLT + INTEVAL, set[i]);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, i + 1);
        g_assert_false(qtest_get_irq(qts, 0));       /* a pulse */
        g_assert_cmphex(qtest_readl(qts, BOLT + INTEVAL), ==, 0);
    }
    for (uint32_t off = 0x40; off < 0x80; off += 0x8) {
        qtest_writel(qts, BOLT + off, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, BOLT + off), ==, 0);
    }
    /* a GO raises no interrupt by itself */
    qtest_writel(qts, BOLT + PDCTL(1), 1);
    go(qts, 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 3);
    qtest_quit(qts);
}

/*
 * The same model at PSC0 (0x00400000) and WKUP_PSC0 (0x42000000): the
 * global, rail, error and transition-command registers below 200h read
 * their reset and keep the sheet's access (the per-domain and per-LPSC
 * ones hold the boot state the SoC gives them, ti-k3-pll-psc-test);
 * PDCFG_0.ALWAYSON 1 ("alwayson" PSCs), PDCFG_1 0; PDCFG and MDCFG
 * read-only.
 */
static void others(QTestState *qts, uint64_t base, const J784S4PscReg *t,
                   size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const J784S4PscReg *r = &t[i];

        if (r->off >= 0x200 || !strcmp(r->name, "PTCMD_j") ||
            !strcmp(r->name, "PTCMD")) {
            continue;
        }
        for (unsigned j = 0; j < r->n; j++) {
            uint64_t a = base + r->off + 4 * j;

            g_assert_cmphex(qtest_readl(qts, a), ==, r->reset);
            qtest_writel(qts, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, a), ==,
                            r->rw ? r->rw : (r->w ? 0 : r->reset));
            qtest_writel(qts, a, 0);
        }
    }
    g_assert_cmphex(qtest_readl(qts, base + PDCFG(0)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, base + PDCFG(1)), ==, 0);
    qtest_writel(qts, base + PDCFG(0), 0);
    g_assert_cmphex(qtest_readl(qts, base + PDCFG(0)), ==, 1);
    qtest_writel(qts, base + MDCFG(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + MDCFG(0)), ==, 0);
}

static void test_others(void)
{
    QTestState *qts = start();

    others(qts, 0x00400000, j784s4_psc_regs_psc0,
           ARRAY_SIZE(j784s4_psc_regs_psc0));
    others(qts, 0x42000000, j784s4_psc_regs_wkup,
           ARRAY_SIZE(j784s4_psc_regs_wkup));
    qtest_quit(qts);
}

/*
 * GBLSTAT (14h, read-only): EF_SMRFLEX (27:16) shows the eFuse SmartReflex
 * class 0 bits ("efuse-smrflex", 12 bits wide), OVRIDE (0) reads 0, in
 * all three PSCs; a write changes nothing. Without the property it reads
 * the sheet's reset 0 (test_reset, test_others).
 */
static void test_gblstat(void)
{
    static const uint64_t base[] = { BOLT, 0x00400000, 0x42000000 };
    QTestState *qts = qtest_init("-global ti-k3-psc.efuse-smrflex=0x1abc "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    for (size_t i = 0; i < ARRAY_SIZE(base); i++) {
        g_assert_cmphex(qtest_readl(qts, base[i] + 0x14), ==, 0x0abc0000);
        qtest_writel(qts, base[i] + 0x14, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, base[i] + 0x14), ==, 0x0abc0000);
        qtest_writel(qts, base[i] + 0x14, 0);
        g_assert_cmphex(qtest_readl(qts, base[i] + 0x14), ==, 0x0abc0000);
    }
    qtest_quit(qts);
}

/*
 * Always-on PD 0 (GP_Core_CTL) and PD 3 (PD_DDR3), TRM SPRUJ52E Table
 * 5-12 "PD can be disabled: No": on from reset (PDSTAT 301h, PDCTL.NEXT
 * 1); a GO with NEXT 0 leaves PDSTAT on (NEXT reads the 0 written); their
 * LPSCs still move (DDR3's 12/13 to Enable and back); PDCFG keeps the
 * workbook's 0. A switchable domain (PD 1) still goes off.
 */
static void test_aon(void)
{
    QTestState *qts = start();
    static const unsigned aon[] = { 0, 3 };

    for (unsigned i = 0; i < ARRAY_SIZE(aon); i++) {
        unsigned pd = aon[i];

        g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(pd)), ==, 0x301);
        g_assert_cmphex(qtest_readl(qts, BOLT + PDCTL(pd)), ==, 1);
        g_assert_cmphex(qtest_readl(qts, BOLT + PDCFG(pd)), ==, 0);
        qtest_writel(qts, BOLT + PDCTL(pd), 0);
        go(qts, pd);
        g_assert_cmphex(qtest_readl(qts, BOLT + PDCTL(pd)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(pd)), ==, 0x301);
    }
    /* U-Boot's psc 1 LPSC 12/13 (emif_data_3/emif_cfg_3) in PD 3 */
    md(qts, 12, 3, 3, 0x1e03);
    md(qts, 13, 3, 3, 0x1e03);
    md(qts, 12, 0, 3, 0x0a00);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(3)), ==, 0x301);
    /* PD 1 is no always-on domain */
    qtest_writel(qts, BOLT + PDCTL(1), 1);
    go(qts, 1);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(1)), ==, 0x301);
    qtest_writel(qts, BOLT + PDCTL(1), 0);
    go(qts, 1);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(1)), ==, 0);
    /* a system reset brings PD 0/3 back with NEXT 1 */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDCTL(0)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, BOLT + PDSTAT(3)), ==, 0x301);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-bolt-psc/reset", test_reset);
    qtest_add_func("/j784s4-bolt-psc/access", test_access);
    qtest_add_func("/j784s4-bolt-psc/transitions", test_transitions);
    qtest_add_func("/j784s4-bolt-psc/interrupts", test_interrupts);
    qtest_add_func("/j784s4-bolt-psc/others", test_others);
    qtest_add_func("/j784s4-bolt-psc/gblstat", test_gblstat);
    qtest_add_func("/j784s4-bolt-psc/aon", test_aon);
    return g_test_run();
}
