/*
 * QTest: the J784S4's CoreSight debug components (compute cluster debug
 * wrapper, DEBUGSS0, CCDEBUGSS0)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The cluster ROM table (workbook sheet 061, 0x4C30000000) is walked as
 * a debugger walks it: each entry's 4 KB offset (bits 31:12, signed)
 * from the table's base, 32-bit format (bit 1), up to the zero entry;
 * TI's resets give PRESENT (bit 0) = 0 in every entry, so the walk does
 * not test it (HW-VERIFY(debug) in ti-j784s4-unmodelled.c). The
 * components found show their CIDR/PIDR; a C71x ROM table is walked one
 * level down. The cluster's CTI0, AN_4's CTI0, DEBUGSS0's ARM_CTI_0 and
 * CCDEBUGSS0's ARM_CTI_0 show the CoreSight lock (LAR/LSR, LSR reading 0
 * for a debugger), the claim tag (CLAIMSET/CLAIMCLR) and the CTI
 * application channels; the DEBUGSS0 and CCDEBUGSS0 ATB replicators the
 * lock and claim tag.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CC_ROM          0x4C30000000ULL
#define CC_CTI0         0x4C30102000ULL
#define AN4_ROM         0x4C30004000ULL
#define AN4_CTI0        0x4C33002000ULL
#define DBG_CTI0        0x4C3C026000ULL
#define CCDBG0_CTI0     0x4C3C006000ULL
#define DBG_REPL        0x4C3C024000ULL
#define CCDBG0_REPL     0x4C3C004000ULL

#define CIDR(n)         (0xFF0 + 4 * (n))
#define PIDR(n)         (0xFE0 + 4 * (n))
#define DEVTYPE         0xFCC
#define CLAIMSET        0xFA0
#define CLAIMCLR        0xFA4
#define LAR             0xFB0
#define LSR             0xFB4
#define KEY             0xC5ACCE55u

#define CTICONTROL      0x000
#define CTIAPPSET       0x014
#define CTIAPPCLEAR     0x018
#define CTIOUTEN(n)     (0x0A0 + 4 * (n))
#define CTITRIGOUTSTAT  0x134
#define CTICHOUTSTAT    0x13C
#define CTIGATE         0x140

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

/* a debugger's 32-bit read (HMP x: MemTxAttrs.debug, PADDRDBG31 = 1) */
static uint32_t debug_rd(QTestState *qts, uint64_t a)
{
    g_autofree char *out = qtest_hmp(qts, "x /1wx 0x%" PRIx64, a);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
}

/* the component class (CIDR1 7:4), -1 if no CoreSight preamble */
static int cs_class(QTestState *qts, uint64_t b)
{
    if (rd(qts, b + CIDR(0)) != 0x0D || rd(qts, b + CIDR(2)) != 0x05) {
        return -1;
    }
    return (rd(qts, b + CIDR(1)) >> 4) & 0xf;
}

/* walk the ROM table at @rom into @out; returns the entry count */
static int walk(QTestState *qts, uint64_t rom, uint64_t *out, int max)
{
    int n;

    for (n = 0; n < max; n++) {
        uint32_t e = rd(qts, rom + 4 * n);

        if (!e) {
            break;
        }
        g_assert_cmphex(e & 2, ==, 2);          /* 32-bit format */
        out[n] = rom + (int64_t)(int32_t)(e & 0xFFFFF000u);
    }
    return n;
}

static void test_rom_walk(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t comp[64], sub[64];
    int n, m, cti = 0, roms = 0;

    /* the cluster ROM table: class 1, TI's IDs */
    g_assert_cmpint(cs_class(qts, CC_ROM), ==, 1);
    g_assert_cmphex(rd(qts, CC_ROM + CIDR(3)), ==, 0xB1);
    g_assert_cmphex(rd(qts, CC_ROM + PIDR(0)), ==, 0xD2);
    g_assert_cmphex(rd(qts, CC_ROM + PIDR(1)), ==, 0x7E);
    g_assert_cmphex(rd(qts, CC_ROM + PIDR(2)), ==, 0x09);
    /* read-only: a write leaves TI's value */
    wr(qts, CC_ROM, 0);
    wr(qts, CC_ROM + CIDR(0), 0);
    g_assert_cmphex(rd(qts, CC_ROM), ==, 0x00102002);
    g_assert_cmphex(rd(qts, CC_ROM + CIDR(0)), ==, 0x0D);

    n = walk(qts, CC_ROM, comp, 64);
    g_assert_cmpint(n, ==, 19);                 /* ENTRY0-18, ENTRY19 0 */
    g_assert_cmphex(comp[0], ==, CC_CTI0);
    for (int i = 0; i < n; i++) {
        int cls = cs_class(qts, comp[i]);

        if (cls == 9 && rd(qts, comp[i] + DEVTYPE) == 0x14) {
            cti++;
        } else if (cls == 1) {
            roms++;
        }
    }
    /* CTI0-5, CTI7 (entries 0-5, 7), CTI8 (18); the C71x ROMs 12-15 */
    g_assert_cmpint(cti, ==, 8);
    g_assert_cmpint(roms, ==, 4);

    /* CTI0's IDs as TI gives them */
    g_assert_cmphex(rd(qts, CC_CTI0 + CIDR(1)), ==, 0x90);
    g_assert_cmphex(rd(qts, CC_CTI0 + PIDR(0)), ==, 0x06);
    g_assert_cmphex(rd(qts, CC_CTI0 + PIDR(1)), ==, 0x09);
    g_assert_cmphex(rd(qts, CC_CTI0 + PIDR(2)), ==, 0x48);
    g_assert_cmphex(rd(qts, CC_CTI0 + 0xFC8), ==, 0x00040800);

    /* one level down: AN_4's ROM, entry 0 is AN_4's CTI0 */
    g_assert_cmphex(comp[12], ==, AN4_ROM);
    m = walk(qts, AN4_ROM, sub, 64);
    g_assert_cmpint(m, ==, 16);
    g_assert_cmphex(sub[0], ==, AN4_CTI0);
    g_assert_cmpint(cs_class(qts, AN4_CTI0), ==, 9);
    g_assert_cmphex(rd(qts, AN4_CTI0 + DEVTYPE), ==, 0x14);
    qtest_quit(qts);
}

/*
 * LAR/LSR and CLAIMSET/CLAIMCLR of the component at @b; @reg is one of
 * its R/W registers (reset @rst, @val a different value) whose write
 * the lock blocks.
 */
static void lock_claim_reg(QTestState *qts, uint64_t b, uint32_t reg,
                           uint32_t rst, uint32_t val)
{
    g_assert_cmphex(rd(qts, b + LSR), ==, 3);     /* SLI, locked */
    g_assert_cmphex(debug_rd(qts, b + LSR), ==, 0);   /* TI: 0 for it */
    g_assert_cmphex(rd(qts, b + reg), ==, rst);
    wr(qts, b + reg, val);                        /* locked: ignored */
    g_assert_cmphex(rd(qts, b + reg), ==, rst);
    wr(qts, b + CLAIMSET, 1);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0);

    wr(qts, b + LAR, KEY);
    g_assert_cmphex(rd(qts, b + LSR), ==, 1);
    g_assert_cmphex(debug_rd(qts, b + LSR), ==, 0);
    g_assert_cmphex(rd(qts, b + LAR), ==, 0);     /* write-only */
    wr(qts, b + reg, val);
    g_assert_cmphex(rd(qts, b + reg), ==, val);
    wr(qts, b + reg, rst);

    g_assert_cmphex(rd(qts, b + CLAIMSET), ==, 0xF); /* implemented bits */
    wr(qts, b + CLAIMSET, 0x5);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0x5);
    g_assert_cmphex(rd(qts, b + CLAIMSET), ==, 0xF);
    wr(qts, b + CLAIMSET, 0x2);
    wr(qts, b + CLAIMCLR, 0x1);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0x6);
    wr(qts, b + CLAIMCLR, 0xF);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0);

    wr(qts, b + LAR, 0);                          /* any other value locks */
    g_assert_cmphex(rd(qts, b + LSR), ==, 3);
    wr(qts, b + CLAIMSET, 1);
    g_assert_cmphex(rd(qts, b + CLAIMCLR), ==, 0);
}

/* a CTI: CTIGATE (reset Fh) */
static void lock_claim(QTestState *qts, uint64_t b)
{
    lock_claim_reg(qts, b, CTIGATE, 0xF, 0);
}

static void test_lock_claim(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    lock_claim(qts, CC_CTI0);
    lock_claim(qts, AN4_CTI0);
    lock_claim(qts, DBG_CTI0);
    lock_claim(qts, CCDBG0_CTI0);
    /* the ATB replicators (sheets 081, 025): IDFILTER0 (reset 0) */
    lock_claim_reg(qts, DBG_REPL, 0x000, 0, 0xFF);
    lock_claim_reg(qts, CCDBG0_REPL, 0x000, 0, 0xFF);
    /* a system reset locks again and drops the tag */
    wr(qts, CC_CTI0 + LAR, KEY);
    wr(qts, CC_CTI0 + CLAIMSET, 0x8);
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, CC_CTI0 + LSR), ==, 3);
    g_assert_cmphex(rd(qts, CC_CTI0 + CLAIMCLR), ==, 0);
    qtest_quit(qts);
}

/* the application channels of the CTI at @b (unlocked first) */
static void cti_channels(QTestState *qts, uint64_t b)
{
    wr(qts, b + LAR, KEY);
    wr(qts, b + CTIOUTEN(2), 1u << 1);            /* channel 1 -> trig 2 */
    wr(qts, b + CTIOUTEN(5), 1u << 3);            /* channel 3 -> trig 5 */
    wr(qts, b + CTIAPPSET, 0x2);
    g_assert_cmphex(rd(qts, b + CTIAPPSET), ==, 0x2);
    /* GLBEN 0: no channel or trigger output */
    g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);
    g_assert_cmphex(rd(qts, b + CTICHOUTSTAT), ==, 0);
    wr(qts, b + CTICONTROL, 1);
    g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 1u << 2);
    g_assert_cmphex(rd(qts, b + CTICHOUTSTAT), ==, 0x2); /* gate Fh */
    wr(qts, b + CTIGATE, 0xD);                    /* gate off channel 1 */
    g_assert_cmphex(rd(qts, b + CTICHOUTSTAT), ==, 0);
    g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 1u << 2);
    wr(qts, b + CTIAPPSET, 0x18);                 /* only 4 channels */
    g_assert_cmphex(rd(qts, b + CTIAPPSET), ==, 0xA);
    g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, (1u << 2) | (1u << 5));
    g_assert_cmphex(rd(qts, b + CTICHOUTSTAT), ==, 0x8);
    wr(qts, b + CTIAPPCLEAR, 0x2);
    g_assert_cmphex(rd(qts, b + CTIAPPCLEAR), ==, 0);   /* write-only */
    g_assert_cmphex(rd(qts, b + CTIAPPSET), ==, 0x8);
    g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 1u << 5);
    wr(qts, b + CTIAPPCLEAR, 0xF);
    g_assert_cmphex(rd(qts, b + CTITRIGOUTSTAT), ==, 0);
    g_assert_cmphex(rd(qts, b + CTICHOUTSTAT), ==, 0);
}

static void test_cti(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    cti_channels(qts, CC_CTI0);
    cti_channels(qts, AN4_CTI0);
    cti_channels(qts, DBG_CTI0);
    cti_channels(qts, CCDBG0_CTI0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-coresight/rom-walk", test_rom_walk);
    qtest_add_func("/j784s4-coresight/lock-claim", test_lock_claim);
    qtest_add_func("/j784s4-coresight/cti", test_cti);
    return g_test_run();
}
