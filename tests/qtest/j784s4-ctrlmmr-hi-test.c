/*
 * QTest: J784S4 CTRL_MMR registers of the upper half of sheet 76's offset
 * range (0xF888-0x1F10C) whose whole function the model does: the DDR
 * frequency set point handshakes of CTRL_MMR0 partition 5 (the DDRSS
 * model's ctrl_mmr_lp4 window, sheet 76 l.26440-26515, TRM SPRUJ52E
 * 8.2.3.5) under the partition's kick lock and claims (TRM 5.1.2.3,
 * 5.1.2.4), their Proxy1 copies, the LOCK5/LOCK7_KICK0/1 Proxy1 copies,
 * and the WKUP_CTRL_MMR0 wake latches HYPERNET_WAKE_* / MCU_GEN_WAKE_*
 * (sheet 76 l.58776-58795) at Proxy0 and Proxy1.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "libqtest.h"

#define MAIN                0x00100000ULL
#define WKUP                0x43000000ULL
#define PROXY1              0x2000
#define KICK0(b, p)         ((b) + 0x4000 * (p) + 0x1008)
#define KICK1(b, p)         ((b) + 0x4000 * (p) + 0x100c)
#define KEY0                0x68ef3490
#define KEY1                0xd172bc5a
/* partition 0's interrupt and fault registers (TRM 5.1.2.5) */
#define INTR_RAW(b)         ((b) + 0x1010)
#define INTR_RAW_CLR(b)     ((b) + 0x1014)
#define FAULT_ADDR(b)       ((b) + 0x1024)
#define FAULT_CLR(b)        ((b) + 0x1030)
#define ERR_KICK            BIT(2)
#define ERR_PROXY           BIT(3)

/* CTRL_MMR0 partition 5 (sheet 76 l.26440-26515), n = DDRSS 0-3 */
#define CHNG_FSP_REQ(n)     (MAIN + 0x14000 + 0x10 * (n))
#define CHNG_FSP_ACK(n)     (MAIN + 0x14004 + 0x10 * (n))
#define FSP_CLKCHNG_REQ(n)  (MAIN + 0x14080 + 0x10 * (n))
#define FSP_CLKCHNG_ACK(n)  (MAIN + 0x140c0 + 0x10 * (n))
#define CLAIMREG_P5_R0      (MAIN + 0x15100)    /* writable at Proxy1 */
#define NDDR                4

/* WKUP_CTRL_MMR0 partition 6 */
#define HYPERNET_WAKE_CTRL  (WKUP + 0x18300)
#define MCU_GEN_WAKE_CTRL   (WKUP + 0x18310)
#define WAKE_STAT0(c)       ((c) + 8)
#define WAKE_STAT1(c)       ((c) + 0xc)

static void check_fsp_zero(QTestState *q, int n, uint64_t px)
{
    g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(n) + px), ==, 0);
    g_assert_cmphex(qtest_readl(q, CHNG_FSP_ACK(n) + px), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSP_CLKCHNG_REQ(n) + px), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSP_CLKCHNG_ACK(n) + px), ==, 0);
}

/*
 * The 16 handshake registers: reset 0 at Proxy0 and Proxy1; while
 * partition 5 is locked a write changes nothing and raises KICK_ERR
 * (TRM Table 5-4 LOCK_ERR) with the address latched; LOCK5_KICK0/1
 * unlock through their Proxy1 copies; then REQ takes REQ 8 and REQ_TYPE
 * 1:0 only (R/W), ACK and CLKCHNG_REQ are read-only, CLKCHNG_ACK takes
 * bit 0; a claim (CLAIMREG_P5_R0 bit 0 for CHNG_DDR4_FSP_REQ0) refuses
 * the Proxy0 write with PROXY_ERR and leaves the Proxy1 one; a reset
 * clears them and locks the partition again.
 */
static void test_fsp_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int n = 0; n < NDDR; n++) {
        check_fsp_zero(q, n, 0);
        check_fsp_zero(q, n, PROXY1);
    }
    /* partition 0 open, to read and clear its error registers */
    qtest_writel(q, KICK0(MAIN, 0), KEY0);
    qtest_writel(q, KICK1(MAIN, 0), KEY1);
    g_assert_cmphex(qtest_readl(q, INTR_RAW(MAIN)), ==, 0);

    /* locked: refused at both addresses */
    qtest_writel(q, CHNG_FSP_REQ(2), 0x3);
    qtest_writel(q, FSP_CLKCHNG_ACK(1) + PROXY1, 0x1);
    for (int n = 0; n < NDDR; n++) {
        check_fsp_zero(q, n, 0);
    }
    g_assert_cmphex(qtest_readl(q, INTR_RAW(MAIN)) & ERR_KICK, ==, ERR_KICK);
    g_assert_cmphex(qtest_readl(q, FAULT_ADDR(MAIN)), ==, 0x00114020);
    qtest_writel(q, FAULT_CLR(MAIN), 1);
    qtest_writel(q, INTR_RAW_CLR(MAIN), 0xf);
    g_assert_cmphex(qtest_readl(q, INTR_RAW(MAIN)), ==, 0);

    /* LOCK5_KICK0/1_PROXY (0x17008, 0x1700C) unlock partition 5 */
    qtest_writel(q, KICK0(MAIN, 5) + PROXY1, KEY0);
    qtest_writel(q, KICK1(MAIN, 5) + PROXY1, KEY1);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 5)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 5) + PROXY1) & 1, ==, 1);

    for (int n = 0; n < NDDR; n++) {
        qtest_writel(q, CHNG_FSP_REQ(n), 0xfffffefc);   /* reserved bits */
        g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(n)), ==, 0);
        qtest_writel(q, CHNG_FSP_REQ(n), 0x3);
        g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(n)), ==, 0x3);
        g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(n) + PROXY1), ==, 0x3);
        qtest_writel(q, CHNG_FSP_REQ(n) + PROXY1, 0x1);
        g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(n)), ==, 0x1);
        qtest_writel(q, CHNG_FSP_REQ(n), 0);
        qtest_writel(q, CHNG_FSP_ACK(n), 0xffffffff);
        qtest_writel(q, CHNG_FSP_ACK(n) + PROXY1, 0xffffffff);
        qtest_writel(q, FSP_CLKCHNG_REQ(n), 0xffffffff);
        qtest_writel(q, FSP_CLKCHNG_REQ(n) + PROXY1, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, CHNG_FSP_ACK(n)), ==, 0);
        g_assert_cmphex(qtest_readl(q, FSP_CLKCHNG_REQ(n)), ==, 0);
        qtest_writel(q, FSP_CLKCHNG_ACK(n), 0xffffffff);
        g_assert_cmphex(qtest_readl(q, FSP_CLKCHNG_ACK(n)), ==, 0x1);
        g_assert_cmphex(qtest_readl(q, FSP_CLKCHNG_ACK(n) + PROXY1), ==, 0x1);
        qtest_writel(q, FSP_CLKCHNG_ACK(n) + PROXY1, 0);
        g_assert_cmphex(qtest_readl(q, FSP_CLKCHNG_ACK(n)), ==, 0);
    }
    /* none of that was an error */
    g_assert_cmphex(qtest_readl(q, INTR_RAW(MAIN)), ==, 0);

    /* claimed: Proxy0 refused (PROXY_ERR), Proxy1 written */
    qtest_writel(q, CLAIMREG_P5_R0 + PROXY1, BIT(0));
    g_assert_cmphex(qtest_readl(q, CLAIMREG_P5_R0), ==, BIT(0));
    qtest_writel(q, CHNG_FSP_REQ(0), 0x2);
    g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, INTR_RAW(MAIN)), ==, ERR_PROXY);
    g_assert_cmphex(qtest_readl(q, FAULT_ADDR(MAIN)), ==, 0x00114000);
    qtest_writel(q, CHNG_FSP_REQ(0) + PROXY1, 0x2);
    g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(0)), ==, 0x2);
    /* the neighbour (REQ1, bit 4) is not claimed */
    qtest_writel(q, CHNG_FSP_REQ(1), 0x2);
    g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(1)), ==, 0x2);
    qtest_writel(q, CLAIMREG_P5_R0 + PROXY1, 0);
    qtest_writel(q, CHNG_FSP_REQ(0), 0);
    g_assert_cmphex(qtest_readl(q, CHNG_FSP_REQ(0)), ==, 0);
    qtest_writel(q, FSP_CLKCHNG_ACK(3), 1);

    qtest_system_reset(q);
    for (int n = 0; n < NDDR; n++) {
        check_fsp_zero(q, n, 0);
    }
    g_assert_cmphex(qtest_readl(q, KICK0(MAIN, 5)) & 1, ==, 0);
    qtest_quit(q);
}

/*
 * LOCK7_KICK0/1 of CTRL_MMR0 and LOCK5/LOCK7_KICK0/1 of WKUP_CTRL_MMR0
 * through their Proxy1 copies (sheet 76 *_PROXY rows at +0x2000): the
 * same kick, unlocking at both addresses; any other value locks again.
 */
static void test_kick_proxies(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    static const struct {
        uint64_t base;
        int p;
    } k[] = { { MAIN, 7 }, { WKUP, 5 }, { WKUP, 7 } };

    for (size_t i = 0; i < ARRAY_SIZE(k); i++) {
        uint64_t k0 = KICK0(k[i].base, k[i].p), k1 = KICK1(k[i].base, k[i].p);

        g_assert_cmphex(qtest_readl(q, k0 + PROXY1), ==, 0);
        g_assert_cmphex(qtest_readl(q, k1 + PROXY1), ==, 0);
        qtest_writel(q, k0 + PROXY1, KEY0);
        qtest_writel(q, k1 + PROXY1, KEY1);
        g_assert_cmphex(qtest_readl(q, k0), ==, KEY0 | 1);
        g_assert_cmphex(qtest_readl(q, k0 + PROXY1), ==, KEY0 | 1);
        g_assert_cmphex(qtest_readl(q, k1), ==, KEY1);
        qtest_writel(q, k0 + PROXY1, 0);
        g_assert_cmphex(qtest_readl(q, k0) & 1, ==, 0);
    }
    qtest_quit(q);
}

/*
 * HYPERNET_WAKE_CTRL and MCU_GEN_WAKE_CTRL with their STAT0/STAT1 (sheet
 * 76 l.58776-58795): reset 0; MW_LOAD_EN 0 to 1 latches MW into STAT0
 * and sets STAT1 bit 0 for the magic word 2AAAAAAAh; MW stays (CTRL and
 * STAT0) while MW_LOAD_EN is 1; MW_LOAD_EN 0 clears STAT0 bit 0 and STAT1; STAT0 and
 * STAT1 are read-only; the same at the Proxy1 copies.
 */
static void test_wake_latches(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    static const uint64_t ctrl[] = { HYPERNET_WAKE_CTRL, MCU_GEN_WAKE_CTRL };

    qtest_writel(q, KICK0(WKUP, 6), KEY0);
    qtest_writel(q, KICK1(WKUP, 6), KEY1);
    for (size_t i = 0; i < ARRAY_SIZE(ctrl); i++) {
        for (int px = 0; px <= PROXY1; px += PROXY1) {
            uint64_t c = ctrl[i] + px;

            g_assert_cmphex(qtest_readl(q, c), ==, 0);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT1(c)), ==, 0);
            qtest_writel(q, WAKE_STAT0(c), 0xffffffff);
            qtest_writel(q, WAKE_STAT1(c), 0xffffffff);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT1(c)), ==, 0);
            /* not the magic word: latched, no IO mode */
            qtest_writel(q, c, 0x12345679);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0x12345679);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT1(c)), ==, 0);
            qtest_writel(q, c, 0x12345678);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0x12345678);
            /* the magic word, as TI U-Boot's clear_isolation() writes it */
            qtest_writel(q, c, 0x55555554);
            qtest_writel(q, c, 0x55555555);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0x55555555);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT1(c)), ==, 1);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c ^ PROXY1)), ==,
                            0x55555555);
            qtest_writel(q, c, 0x12345679);     /* loaded: MW stays */
            g_assert_cmphex(qtest_readl(q, c), ==, 0x55555555);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0x55555555);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT1(c)), ==, 1);
            qtest_writel(q, c, 0x55555554);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT0(c)), ==, 0x55555554);
            g_assert_cmphex(qtest_readl(q, WAKE_STAT1(c)), ==, 0);
            qtest_writel(q, c, 0);
            qtest_system_reset(q);
            qtest_writel(q, KICK0(WKUP, 6), KEY0);
            qtest_writel(q, KICK1(WKUP, 6), KEY1);
        }
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ctrlmmr-hi/fsp-regs", test_fsp_regs);
    qtest_add_func("/j784s4-ctrlmmr-hi/kick-proxies", test_kick_proxies);
    qtest_add_func("/j784s4-ctrlmmr-hi/wake-latches", test_wake_latches);
    return g_test_run();
}
