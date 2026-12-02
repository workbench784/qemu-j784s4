/*
 * QTest: the J784S4's security accelerators as registers (ti-sa2ul,
 * ti-sa2ul-trng, two ti-k3-safety ECC aggregators;
 * docs/j784s4/blocks/dmsc-security/model.md)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The windows are TI's (TRM SPRUJ52E Tables 2-1/2-2: SA2_UL0 0x04e00000,
 * SA2_UL0_MMRA 0x04e01000, SA2_UL0_EIP_76 0x04e10000, SA2_UL0_ECC_AGGR
 * 0x02a23000; MCU_SA3_SS0_REGS 0x40900000, _MMRA 0x40901000, _EIP_76
 * 0x40910000, _ECC_AGGR 0x4070c000), as are the aggregators' RAM counts
 * (appendix sheet 9: 12 each, all ECC wrappers) and LPSC_SAUL (Table 5-11,
 * PSC0 LPSC 32, PD 0). The registers inside the SA2UL windows have no TI
 * sheet: ENGINE_STATUS (+0x0008) and ENGINE_ENABLE_CONTROL (+0x1000) are
 * as TI's Linux sa2ul.c and OP-TEE's plat-k3 sa2ul.c use them, the EIP-76
 * registers as OP-TEE's sa2ul_rng.c and Linux's omap-rng.c (eip76) do;
 * those readings carry HW-VERIFY(sa2ul) marks in the model.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCU_SA3UL       0x40900000ULL
#define MAIN_SA2UL      0x04e00000ULL
#define MCU_TRNG        0x40910000ULL
#define MAIN_TRNG       0x04e10000ULL
#define MAIN_ECC        0x02a23000ULL
#define MCU_ECC         0x4070c000ULL

#define ENGINE_STATUS   0x0008
#define ENGINE_ENABLE   0x1000
#define EEC_TRNG_EN     (1u << 3)
#define EEC_ALL         0x00000a9bu     /* the seven enables */
#define EEC_LINUX       0x00000a8bu     /* Linux sa2ul.c's probe value */

/* EIP-76 */
#define RNG_OUTPUT(n)   (4 * (n))
#define RNG_STATUS      0x10            /* write: INTACK */
#define RNG_CONTROL     0x14
#define RNG_CONFIG      0x18
#define RNG_FROENABLE   0x20
#define RNG_FRODETUNE   0x24
#define RNG_REV         0x7c
#define RNG_ENABLE      (1u << 10)
#define RNG_READY       (1u << 0)

/* ECC aggregator (TRM 12.10.6.3) */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EP_CTRL         0x14
#define CTRL_BASE       0x187
#define CTRL_FORCE_SEC  (1u << 3)

#define ESM0            0x00700000ULL
#define MCU_ESM0        0x40800000ULL

/* PSC0 (MAIN) */
#define PSC0            0x00400000ULL
#define PTCMD           0x120
#define MDSTAT(n)       (0x800 + 4 * (n))
#define MDCTL(n)        (0xa00 + 4 * (n))
#define LPSC_SAUL       32

static const uint64_t sa2ul[] = { MCU_SA3UL, MAIN_SA2UL };

/* reset: every enable clear, STATUS 0, on both */
static void test_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        g_assert_cmphex(qtest_readl(qts, sa2ul[i] + ENGINE_ENABLE), ==, 0);
        g_assert_cmphex(qtest_readl(qts, sa2ul[i] + ENGINE_STATUS), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * ENGINE_ENABLE_CONTROL keeps the seven enable bits, STATUS shows them and
 * is read-only; the two instances are separate; a system reset clears
 */
static void test_enable(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        uint64_t b = sa2ul[i], other = sa2ul[!i];

        qtest_writel(qts, b + ENGINE_ENABLE, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + ENGINE_ENABLE), ==, EEC_ALL);
        g_assert_cmphex(qtest_readl(qts, b + ENGINE_STATUS), ==, EEC_ALL);
        g_assert_cmphex(qtest_readl(qts, other + ENGINE_ENABLE), ==, 0);
        qtest_writel(qts, b + ENGINE_STATUS, 0);
        g_assert_cmphex(qtest_readl(qts, b + ENGINE_STATUS), ==, EEC_ALL);
        qtest_writel(qts, b + ENGINE_ENABLE, 0x2);
        g_assert_cmphex(qtest_readl(qts, b + ENGINE_STATUS), ==, 0x2);
        qtest_writel(qts, b + ENGINE_ENABLE, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        qtest_writel(qts, sa2ul[i] + ENGINE_ENABLE, EEC_ALL);
    }
    qtest_system_reset(qts);
    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        g_assert_cmphex(qtest_readl(qts, sa2ul[i] + ENGINE_ENABLE), ==, 0);
        g_assert_cmphex(qtest_readl(qts, sa2ul[i] + ENGINE_STATUS), ==, 0);
    }
    qtest_quit(qts);
}

/* every other word of MMRS and MMRA reads 0 and keeps no write */
static void test_unmodelled(void)
{
    static const uint32_t off[] = {
        0x0000, 0x0004, 0x000c, 0x0ffc, 0x1004, 0x11fc,
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        for (int k = 0; k < ARRAY_SIZE(off); k++) {
            qtest_writel(qts, sa2ul[i] + off[k], 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, sa2ul[i] + off[k]), ==, 0);
        }
        g_assert_cmphex(qtest_readl(qts, sa2ul[i] + ENGINE_ENABLE), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * OP-TEE's start on the MCU SA3UL (plat-k3 sa2ul.c, then sa2ul_rng.c):
 * read ENGINE_ENABLE_CONTROL, TRNG_EN clear -> set it with a
 * read-modify-write, then CONFIG, FRODETUNE, FROENABLE and CONTROL
 * ENABLE_TRNG on the TRNG; READY, 16 bytes, INTACK. The main SA2UL and
 * its TRNG are left as they were.
 */
static void test_optee_start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t v[8], eec;
    bool nonzero = false;

    eec = qtest_readl(qts, MCU_SA3UL + ENGINE_ENABLE);
    g_assert_cmphex(eec & EEC_TRNG_EN, ==, 0);
    qtest_writel(qts, MCU_SA3UL + ENGINE_ENABLE, eec | EEC_TRNG_EN);
    g_assert_cmphex(qtest_readl(qts, MCU_SA3UL + ENGINE_ENABLE), ==,
                    EEC_TRNG_EN);
    g_assert_cmphex(qtest_readl(qts, MCU_SA3UL + ENGINE_STATUS), ==,
                    EEC_TRNG_EN);
    g_assert_cmphex(qtest_readl(qts, MAIN_SA2UL + ENGINE_ENABLE), ==, 0);

    g_assert_cmphex(qtest_readl(qts, MCU_TRNG + RNG_STATUS) & RNG_READY,
                    ==, 0);
    qtest_writel(qts, MCU_TRNG + RNG_CONFIG, 0x00220005);
    qtest_writel(qts, MCU_TRNG + RNG_FRODETUNE, 0);
    qtest_writel(qts, MCU_TRNG + RNG_FROENABLE, 0x00ffffff);
    qtest_writel(qts, MCU_TRNG + RNG_CONTROL, RNG_ENABLE);
    g_assert_cmphex(qtest_readl(qts, MCU_TRNG + RNG_CONFIG), ==, 0x00220005);
    g_assert_cmphex(qtest_readl(qts, MCU_TRNG + RNG_FROENABLE), ==,
                    0x00ffffff);
    for (int round = 0; round < 2; round++) {
        g_assert_cmphex(qtest_readl(qts, MCU_TRNG + RNG_STATUS) & RNG_READY,
                        ==, RNG_READY);
        for (int i = 0; i < 4; i++) {
            v[4 * round + i] = qtest_readl(qts, MCU_TRNG + RNG_OUTPUT(i));
            nonzero |= v[4 * round + i] != 0;
        }
        qtest_writel(qts, MCU_TRNG + RNG_STATUS, RNG_READY);    /* INTACK */
    }
    g_assert_true(nonzero);
    g_assert_true(memcmp(v, v + 4, 16) != 0);
    /* the main TRNG is another block: still off */
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_STATUS) & RNG_READY,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_OUTPUT(0)), ==, 0);
    qtest_quit(qts);
}

/*
 * TI's Linux on the main SA2UL: sa2ul.c's probe reads STATUS and, a wanted
 * bit missing, writes 0xa8b; the rng child (omap-rng, eip76): CONTROL =
 * 0x2, CONTROL bit 10 clear -> CONFIG, FRODETUNE, FROENABLE, CONTROL =
 * 0x400, REV at 0x7c; 16 bytes as two 64-bit reads after READY, INTACK;
 * cleanup CONTROL &= ~0x400: no READY, outputs 0
 */
static void test_linux_probe(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t q[4];

    if (EEC_LINUX & ~qtest_readl(qts, MAIN_SA2UL + ENGINE_STATUS)) {
        qtest_writel(qts, MAIN_SA2UL + ENGINE_ENABLE, EEC_LINUX);
    }
    g_assert_cmphex(qtest_readl(qts, MAIN_SA2UL + ENGINE_STATUS), ==,
                    EEC_LINUX);
    g_assert_cmphex(qtest_readl(qts, MCU_SA3UL + ENGINE_STATUS), ==, 0);

    qtest_writel(qts, MAIN_TRNG + RNG_CONTROL, 0x2);
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_CONTROL) & RNG_ENABLE,
                    ==, 0);
    qtest_writel(qts, MAIN_TRNG + RNG_CONFIG, 0x00220005);
    qtest_writel(qts, MAIN_TRNG + RNG_FRODETUNE, 0);
    qtest_writel(qts, MAIN_TRNG + RNG_FROENABLE, 0x00ffffff);
    qtest_writel(qts, MAIN_TRNG + RNG_CONTROL, RNG_ENABLE);
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_REV), ==, 0);
    for (int round = 0; round < 2; round++) {
        g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_STATUS) & RNG_READY,
                        ==, RNG_READY);
        q[2 * round] = qtest_readq(qts, MAIN_TRNG + RNG_OUTPUT(0));
        q[2 * round + 1] = qtest_readq(qts, MAIN_TRNG + RNG_OUTPUT(2));
        qtest_writel(qts, MAIN_TRNG + RNG_STATUS, RNG_READY);
    }
    g_assert_true(q[0] || q[1]);
    g_assert_true(q[0] != q[2] || q[1] != q[3]);
    /* the MCU TRNG is untouched */
    g_assert_cmphex(qtest_readl(qts, MCU_TRNG + RNG_STATUS) & RNG_READY,
                    ==, 0);
    qtest_writel(qts, MAIN_TRNG + RNG_CONTROL,
                 qtest_readl(qts, MAIN_TRNG + RNG_CONTROL) & ~RNG_ENABLE);
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_STATUS) & RNG_READY,
                    ==, 0);
    g_assert_cmphex(qtest_readq(qts, MAIN_TRNG + RNG_OUTPUT(0)), ==, 0);
    qtest_quit(qts);
}

/*
 * The TRNGs do not follow ENGINE_ENABLE_CONTROL.TRNG_EN (HW-VERIFY(sa2ul)
 * in ti-j784s4.c): READY with TRNG_EN clear, and none from TRNG_EN alone
 */
static void test_trng_independent(void)
{
    static const uint64_t trng[] = { MCU_TRNG, MAIN_TRNG };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        qtest_writel(qts, sa2ul[i] + ENGINE_ENABLE, EEC_TRNG_EN);
        g_assert_cmphex(qtest_readl(qts, trng[i] + RNG_STATUS) & RNG_READY,
                        ==, 0);
        qtest_writel(qts, sa2ul[i] + ENGINE_ENABLE, 0);
        qtest_writel(qts, trng[i] + RNG_CONTROL, RNG_ENABLE);
        g_assert_cmphex(qtest_readl(qts, trng[i] + RNG_STATUS) & RNG_READY,
                        ==, RNG_READY);
    }
    qtest_quit(qts);
}

static void esm_raw(QTestState *qts, uint32_t *out)
{
    for (int g = 0; g < 22; g++) {
        out[g] = qtest_readl(qts, ESM0 + 0x400 + 0x20 * g);
    }
    for (int g = 0; g < 4; g++) {
        out[22 + g] = qtest_readl(qts, MCU_ESM0 + 0x400 + 0x20 * g);
    }
}

/*
 * The two SA_UL ECC aggregators: REV, NUM_RAMS 12 (appendix sheet 9); a
 * forced SEC on a wrapper (RAM 0, the packet RAM, and RAM 11) reports at
 * once in SEC_STATUS_REG0, and no ESM event of either ESM follows; RAM
 * 11's status bits exist and RAM 12's do not
 */
static void test_ecc(void)
{
    static const uint64_t aggr[] = { MAIN_ECC, MCU_ECC };
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t before[26], after[26];

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i];

        g_assert_cmphex(qtest_readl(qts, b + EA_REV), ==, 0x66a02a01);
        g_assert_cmpuint(qtest_readl(qts, b + EA_STAT) & 0x7ff, ==, 12);
        g_assert_cmphex(qtest_readl(qts, b + EA_SEC_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + EA_DED_STATUS0), ==, 0);

        esm_raw(qts, before);
        qtest_writel(qts, b + EA_SEC_EN_SET0, 0xfff);
        g_assert_cmphex(qtest_readl(qts, b + EA_SEC_EN_SET0), ==, 0xfff);
        qtest_writel(qts, b + EA_VECTOR, 0);
        qtest_writel(qts, b + EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC);
        g_assert_cmphex(qtest_readl(qts, b + EA_SEC_STATUS0), ==, 1);
        qtest_writel(qts, b + EA_VECTOR, 11);
        qtest_writel(qts, b + EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC);
        g_assert_cmphex(qtest_readl(qts, b + EA_SEC_STATUS0), ==,
                        1 | (1u << 11));
        esm_raw(qts, after);
        g_assert_true(memcmp(before, after, sizeof(before)) == 0);
        /* W1TS: the twelve RAMs' bits only */
        qtest_writel(qts, b + EA_SEC_STATUS0, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + EA_SEC_STATUS0), ==, 0xfff);
        qtest_writel(qts, b + EA_DED_STATUS0, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + EA_DED_STATUS0), ==, 0xfff);
    }
    qtest_quit(qts);
}

/*
 * psc-gate=on: SA2_UL0's windows (MMRS+MMRA, EIP-76) answer only while
 * LPSC_SAUL (PSC0 LPSC 32, PD 0) is in Enable: off from reset, the write
 * dropped and 0 read; after NEXT = Enable and a GO of PD 0 they answer;
 * the MCU SA3UL (WKUP_PSC0's always-on LPSC 0) always answers
 */
static void test_psc_gate(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,psc-gate=on");

    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(LPSC_SAUL)) & 0x1f, ==, 0);
    qtest_writel(qts, MAIN_SA2UL + ENGINE_ENABLE, EEC_ALL);
    g_assert_cmphex(qtest_readl(qts, MAIN_SA2UL + ENGINE_ENABLE), ==, 0);
    qtest_writel(qts, MAIN_TRNG + RNG_CONTROL, RNG_ENABLE);
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_CONTROL), ==, 0);
    qtest_writel(qts, MCU_SA3UL + ENGINE_ENABLE, EEC_TRNG_EN);
    g_assert_cmphex(qtest_readl(qts, MCU_SA3UL + ENGINE_ENABLE), ==,
                    EEC_TRNG_EN);

    qtest_writel(qts, PSC0 + MDCTL(LPSC_SAUL), 3);
    qtest_writel(qts, PSC0 + PTCMD, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(LPSC_SAUL)) & 0x1f, ==, 3);
    qtest_writel(qts, MAIN_SA2UL + ENGINE_ENABLE, EEC_ALL);
    g_assert_cmphex(qtest_readl(qts, MAIN_SA2UL + ENGINE_STATUS), ==,
                    EEC_ALL);
    qtest_writel(qts, MAIN_TRNG + RNG_CONTROL, RNG_ENABLE);
    g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_STATUS) & RNG_READY,
                    ==, RNG_READY);
    qtest_quit(qts);
}

/*
 * SA2_UL0's module reset (TRM 5.3.2 Table 5-28, MAIN_PSC_0
 * psc_mod_mnlp_saul_rst_mod_g_rst_n): LPSC 32 from Enable to SwRstDisable
 * (and to SyncReset) resets the main SA2UL and its TRNG; the MCU SA3UL and
 * the SA2_UL0 ECC aggregator keep their state
 */
static void lpsc_saul(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, PSC0 + MDCTL(LPSC_SAUL), next);
    qtest_writel(qts, PSC0 + PTCMD, 1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + MDSTAT(LPSC_SAUL)) & 0x1f, ==,
                    next);
}

static void test_lpsc_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (uint32_t rst = 0; rst < 2; rst++) {    /* SwRstDisable, SyncReset */
        lpsc_saul(qts, 3);
        qtest_writel(qts, MAIN_SA2UL + ENGINE_ENABLE, EEC_LINUX);
        qtest_writel(qts, MAIN_TRNG + RNG_CONFIG, 0x00220005);
        qtest_writel(qts, MAIN_TRNG + RNG_CONTROL, RNG_ENABLE);
        qtest_writel(qts, MCU_SA3UL + ENGINE_ENABLE, EEC_TRNG_EN);
        qtest_writel(qts, MAIN_ECC + EA_SEC_EN_SET0, 1);
        g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_STATUS) & RNG_READY,
                        ==, RNG_READY);
        lpsc_saul(qts, rst);
        g_assert_cmphex(qtest_readl(qts, MAIN_SA2UL + ENGINE_ENABLE), ==, 0);
        g_assert_cmphex(qtest_readl(qts, MAIN_SA2UL + ENGINE_STATUS), ==, 0);
        g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_CONTROL), ==, 0);
        g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_CONFIG), ==, 0);
        g_assert_cmphex(qtest_readl(qts, MAIN_TRNG + RNG_STATUS) & RNG_READY,
                        ==, 0);
        g_assert_cmphex(qtest_readl(qts, MCU_SA3UL + ENGINE_ENABLE), ==,
                        EEC_TRNG_EN);
        g_assert_cmphex(qtest_readl(qts, MAIN_ECC + EA_SEC_EN_SET0), ==, 1);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-sa2ul/regs/reset", test_reset);
    qtest_add_func("/j784s4-sa2ul/regs/enable", test_enable);
    qtest_add_func("/j784s4-sa2ul/regs/unmodelled", test_unmodelled);
    qtest_add_func("/j784s4-sa2ul/boot/optee-start", test_optee_start);
    qtest_add_func("/j784s4-sa2ul/linux/probe", test_linux_probe);
    qtest_add_func("/j784s4-sa2ul/trng/independent", test_trng_independent);
    qtest_add_func("/j784s4-sa2ul/ecc", test_ecc);
    qtest_add_func("/j784s4-sa2ul/psc-gate", test_psc_gate);
    qtest_add_func("/j784s4-sa2ul/lpsc-reset", test_lpsc_reset);

    return g_test_run();
}
