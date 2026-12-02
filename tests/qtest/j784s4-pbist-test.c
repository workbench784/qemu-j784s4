/*
 * QTest for the J784S4 PBIST programs (ti-k3-safety PBIST, TRM SPRUJ52E
 * 12.10.5.5.2.2 / 12.10.5.5.2.3 with the test data of 5.5.27.1.1):
 * - the negative test fails only with TI's failure-insertion program
 *   (Table 5-87: RF0L-RF10U, D, E); each of those registers, changed
 *   alone, makes it a program without inserted failure (pass);
 * - the ROM test takes TI's MISR only for TI's program (RF0L-RF4U of Table
 *   5-148, TI SDL or U-Boot) with a ROM vector of Tables 5-149..5-190
 *   (RAMT, CSR, CMS, CA0-3, CL0-3, I0-3): a wrong D/E fails; each of those
 *   registers, changed alone, leaves no known MISR (the model passes with
 *   the MISR of D);
 * - FSRA (not used on the device, 12.10.5.4) reads 0 after every run and
 *   takes no write.
 * - the positive (ROM-based) test runs the ROM algorithms and RAM groups
 *   that ROM, OVER, ALGO and RINFOL/U select (12.10.5.5.2.1 steps 5-8):
 *   with a RAM group given a fault (the model's "test-fault-groups" test
 *   input) it fails only when that group and some algorithm are selected;
 *   nothing selected still ends with the done interrupt; SCR is not used
 *   (steps 9-10); WRENZ and PAGE_PGS read 0 and take no write.
 * - the PBIST CPU's own program registers no documented run uses beyond a
 *   write (RF11L-RF15U, A0-A3, L0-L3, FDLY, PID, MARGIN_MODE; 12.10.5.2,
 *   12.10.5.3, sheet 216): sheet reset, the fields' R/W bits, the PACT
 *   gate, back to reset with a system reset, and no change in any run's
 *   result whatever they hold (the model runs no PBIST instruction).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define PBIST14     0x033c0000u
#define PBIST3      0x03370000u
#define MCU_PBIST0  0x40e00000u

#define RF0L        0x000
#define RF0U        0x040
#define D           0x120
#define E           0x124
#define CA0         0x130
#define CL0         0x140
#define I0          0x150
#define RAMT        0x160
#define DLR         0x164
#define CMS         0x168
#define STR         0x16c
#define CSR         0x178
#define PACT        0x180
#define FSRF0       0x190
#define FSRF1       0x194
#define FSRA0       0x1a0
#define FSRA1       0x1a4
#define FSRDL0      0x1a8
#define FSRDL1      0x1b0
#define MARGIN      0x1b4
#define L0          0x110
#define SCR         0x170
#define PID         0x184
#define OVER        0x188
#define WRENZ       0x1b8
#define PAGE_PGS    0x1bc
#define ROM         0x1c0
#define ALGO        0x1c4
#define RINFOL      0x1c8
#define RINFOU      0x1cc

#define PBIST14_PATH    "/machine/soc/pbist14"
#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"
#define VIM_PBIST14     311     /* DFT_PBIST_CPU of PBIST14 */

/* RFnL/U offset in the order of TI's tables (RF0L, RF0U, RF1L, ...) */
#define RF(k)       (((k) & 1 ? RF0U : RF0L) + 4 * ((k) / 2))

/* Table 5-87 */
static const uint32_t neg_rf[22] = {
    0x00000001, 0x00003123, 0x0513fc02, 0x00000002, 0x00000003,
    0x00000000, 0x00000004, 0x00000028, 0x64000044, 0x00000000,
    0x0006a006, 0x00000000, 0x00000007, 0x0000a0a0, 0x00000008,
    0x00000064, 0x00000009, 0x0000a5a5, 0x0000000a, 0x00000079,
    0x00000000, 0x00000001,
};
#define NEG_D       0xaaaaaaaau

/* Table 5-89, PBIST14's negative-test memory programming */
static const struct { uint32_t off, val; } pbist14_neg[] = {
    { CA0, 0 }, { CA0 + 4, 0x1ff }, { CA0 + 8, 0x1ff }, { CA0 + 12, 0 },
    { CL0, 0x7f }, { CL0 + 4, 3 }, { CL0 + 8, 8 }, { CL0 + 12, 0x1ff },
    { I0, 1 }, { I0 + 4, 4 }, { I0 + 8, 8 }, { I0 + 12, 0 },
    { RAMT, 0x011d2528 }, { CSR, 0x20000000 }, { CMS, 0 },
};

/* ROM programs RF0L-RF4U: TRM Table 5-148, TI SDL, U-Boot */
static const uint32_t rom_rf[3][10] = {
    { 0x00000001, 0x00003123, 0x0513fc02, 0x00000002, 0x00000003,
      0x00000000, 0x00000004, 0x00000028, 0x64000044, 0x00000000 },
    { 0x00000001, 0x00003123, 0x7a400183, 0x00000060, 0x00000184,
      0x00000000, 0x7b600181, 0x00000061, 0x00000000, 0x00000001 },
    { 0x00000001, 0x00003123, 0x7a400183, 0x00000060, 0x00000184,
      0x00000000, 0x7b600181, 0x00000061, 0x00000000, 0x00000000 },
};

/* Table 5-150, PBIST14's ROM vector; MISR F412605Eh */
typedef struct { uint32_t off, val; } Reg;
static const Reg pbist14_rom[] = {
    { CA0, 0 }, { CA0 + 4, 0x7fff }, { CA0 + 8, 0x7fff }, { CA0 + 12, 0 },
    { CL0, 0x3ff }, { CL0 + 4, 0x1f }, { CL0 + 8, 0xe }, { CL0 + 12, 0x7fff },
    { I0, 1 }, { I0 + 4, 0x20 }, { I0 + 8, 0xe }, { I0 + 12, 0 },
    { RAMT, 0x08002020 }, { CSR, 1 }, { CMS, 1 },
};
#define PBIST14_MISR 0xf412605eu

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static void begin(QTestState *q, uint32_t b, uint32_t dlr)
{
    qtest_writel(q, b + PACT, 1);
    qtest_writel(q, b + MARGIN, 0xf);
    qtest_writel(q, b + L0, 0);
    qtest_writel(q, b + DLR, dlr);
}

static void go(QTestState *q, uint32_t b)
{
    qtest_writel(q, b + STR, 9);
    qtest_writel(q, b + STR, 1);
}

/*
 * TI's negative test on PBIST14 with one register changed (off/val; off
 * ~0: none). Returns FSRF0.
 */
static uint32_t neg_run(QTestState *q, uint32_t off, uint32_t val)
{
    uint32_t b = PBIST14;

    begin(q, b, 0x10);
    for (int i = 0; i < 22; i++) {
        qtest_writel(q, b + RF(i), neg_rf[i]);
    }
    qtest_writel(q, b + D, NEG_D);
    qtest_writel(q, b + E, NEG_D);
    for (int i = 0; i < ARRAY_SIZE(pbist14_neg); i++) {
        qtest_writel(q, b + pbist14_neg[i].off, pbist14_neg[i].val);
    }
    if (off != ~0u) {
        qtest_writel(q, b + off, val);
    }
    go(q, b);
    return qtest_readl(q, b + FSRF0);
}

static void test_negative_program(void)
{
    QTestState *q = start();
    uint32_t b = PBIST14;

    /* TI's program: TRM 12.10.5.5.2.2 step 8 */
    g_assert_cmphex(neg_run(q, ~0u, 0), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + FSRF1), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + FSRDL1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + FSRA0), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + FSRA1), ==, 0);

    /* each instruction word, D and E: one bit off is not TI's program */
    for (int i = 0; i < 22; i++) {
        g_assert_cmphex(neg_run(q, RF(i), neg_rf[i] ^ 0x100), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + FSRF1), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + FSRDL1), ==, 0);
    }
    g_assert_cmphex(neg_run(q, D, NEG_D ^ 1), ==, 0);
    g_assert_cmphex(neg_run(q, E, NEG_D ^ 1), ==, 0);
    /* and back: TI's program fails again */
    g_assert_cmphex(neg_run(q, ~0u, 0), ==, 1);
    qtest_quit(q);
}

/*
 * The ROM test on PBIST14: program @prog, Table 5-150 with one register
 * changed (off/val; off ~0: none), D = E = @d. Returns FSRF0.
 */
static uint32_t rom_run(QTestState *q, int prog, uint32_t off, uint32_t val,
                        uint32_t d)
{
    uint32_t b = PBIST14;

    begin(q, b, 0x310);
    for (int i = 0; i < 10; i++) {
        qtest_writel(q, b + RF(i), rom_rf[prog][i]);
    }
    qtest_writel(q, b + D, d);
    qtest_writel(q, b + E, d);
    for (int i = 0; i < ARRAY_SIZE(pbist14_rom); i++) {
        qtest_writel(q, b + pbist14_rom[i].off, pbist14_rom[i].val);
    }
    if (off != ~0u) {
        qtest_writel(q, b + off, val);
    }
    go(q, b);
    return qtest_readl(q, b + FSRF0);
}

static void test_rom_program(void)
{
    QTestState *q = start();
    uint32_t b = PBIST14;
    uint32_t bad = ~PBIST14_MISR;

    /* TI's three programs: TI's MISR passes, FSRDL0 holds it; another fails */
    for (int p = 0; p < 3; p++) {
        g_assert_cmphex(rom_run(q, p, ~0u, 0, PBIST14_MISR), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, PBIST14_MISR);
        g_assert_cmphex(rom_run(q, p, ~0u, 0, bad), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, PBIST14_MISR);
        g_assert_cmphex(qtest_readl(q, b + FSRA0), ==, 0);
    }
    /* D and E unequal fail */
    g_assert_cmphex(rom_run(q, 1, E, PBIST14_MISR ^ 1, PBIST14_MISR), ==, 1);

    /*
     * Each of RF0L-RF4U and the 15 vector registers, changed alone: not
     * TI's vector any more, so the wrong D no longer fails (no known MISR,
     * FSRDL0 = D)
     */
    for (int i = 0; i < 10; i++) {
        g_assert_cmphex(rom_run(q, 1, RF(i), rom_rf[1][i] ^ 0x2, bad), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, bad);
    }
    for (int i = 0; i < ARRAY_SIZE(pbist14_rom); i++) {
        g_assert_cmphex(rom_run(q, 1, pbist14_rom[i].off,
                                pbist14_rom[i].val ^ 0x2, bad), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, bad);
    }
    qtest_quit(q);
}

/*
 * Another instance's vector: Table 5-149 (PBIST3, CMS 4, MISR CAC88E74h)
 * on PBIST3; Table 5-170 (Vector 1, no CMS in the table: any CMS, MISR
 * 2936BA4Bh) on MCU_PBIST0 with CMS 7.
 */
static void test_rom_other_vectors(void)
{
    QTestState *q = start();
    static const Reg pbist3[] = {
        { CA0, 0 }, { CA0 + 4, 0x7fff }, { CA0 + 8, 0x7fff }, { CA0 + 12, 0 },
        { CL0, 0x3ff }, { CL0 + 4, 0x1f }, { CL0 + 8, 0xe },
        { CL0 + 12, 0x7fff }, { I0, 1 }, { I0 + 4, 0x20 }, { I0 + 8, 0xe },
        { I0 + 12, 0 }, { RAMT, 0x4c002020 }, { CSR, 1 }, { CMS, 4 },
    };
    uint32_t b = PBIST3;

    for (int pass = 0; pass < 2; pass++) {
        uint32_t d = pass ? 0xcac88e74 : 0xcac88e75;

        begin(q, b, 0x310);
        for (int i = 0; i < 10; i++) {
            qtest_writel(q, b + RF(i), rom_rf[1][i]);
        }
        qtest_writel(q, b + D, d);
        qtest_writel(q, b + E, d);
        for (int i = 0; i < ARRAY_SIZE(pbist3); i++) {
            qtest_writel(q, b + pbist3[i].off, pbist3[i].val);
        }
        go(q, b);
        g_assert_cmphex(qtest_readl(q, b + FSRF0), ==, pass ? 0 : 1);
        g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, 0xcac88e74);
    }

    static const Reg vec1[] = {
        { CA0, 0 }, { CA0 + 4, 0x7fff }, { CA0 + 8, 0x7fff }, { CA0 + 12, 0 },
        { CL0, 0x3ff }, { CL0 + 4, 0x1f }, { CL0 + 8, 0xe },
        { CL0 + 12, 0x7fff }, { I0, 1 }, { I0 + 4, 0x10 }, { I0 + 8, 0xe },
        { I0 + 12, 0 }, { RAMT, 0x10002020 }, { CSR, 1 }, { CMS, 7 },
    };
    b = MCU_PBIST0;
    begin(q, b, 0x310);
    for (int i = 0; i < 10; i++) {
        qtest_writel(q, b + RF(i), rom_rf[2][i]);
    }
    qtest_writel(q, b + D, 0);
    qtest_writel(q, b + E, 0);
    for (int i = 0; i < ARRAY_SIZE(vec1); i++) {
        qtest_writel(q, b + vec1[i].off, vec1[i].val);
    }
    go(q, b);
    g_assert_cmphex(qtest_readl(q, b + FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + FSRDL0), ==, 0x2936ba4b);
    qtest_quit(q);
}

static void test_fsra(void)
{
    QTestState *q = start();
    uint32_t b = PBIST14;

    qtest_writel(q, b + PACT, 1);
    qtest_writel(q, b + FSRA0, 0xffffffff);
    qtest_writel(q, b + FSRA1, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + FSRA0), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + FSRA1), ==, 0);
    neg_run(q, ~0u, 0);
    g_assert_cmphex(qtest_readq(q, b + FSRA0), ==, 0);
    rom_run(q, 1, ~0u, 0, ~PBIST14_MISR);
    g_assert_cmphex(qtest_readq(q, b + FSRA0), ==, 0);
    qtest_quit(q);
}

/* the model's test input: RAM groups of PBIST14 with a fault */
static void set_faults(QTestState *q, uint64_t groups)
{
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': 'test-fault-groups', "
                         "'value': %" PRIu64 " } }", PBIST14_PATH, groups);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/* TRM 12.10.5.5.3: soft reset, then the default state */
static void pbist_exit(QTestState *q, uint32_t b)
{
    qtest_writel(q, b + PACT, 1);
    qtest_writel(q, b + L0, 0);
    qtest_writel(q, b + PID, 0);
    qtest_writel(q, b + OVER, 0xf);
    qtest_writel(q, b + DLR, 0);
    qtest_writel(q, b + CMS, 0);
    qtest_writel(q, b + MARGIN, 0);
    qtest_writel(q, b + RAMT, 0);
    qtest_writel(q, b + PACT, 0);
}

/*
 * The positive test on PBIST14 (TRM 12.10.5.5.2.1) with ROM, OVER, ALGO
 * and RINFO as given; TI's data (Table 5-119) is ROM 3 (reset), OVER 0,
 * ALGO 3, RINFO CCCCCh. Returns FSRF0; checks FSRF1 0, the done interrupt
 * and WRENZ/PAGE_PGS 0, then runs the exit sequence.
 */
static uint32_t pos_run(QTestState *q, uint32_t rom, uint32_t over,
                        uint32_t algo, uint64_t rinfo)
{
    uint32_t b = PBIST14, fsrf0;

    qtest_writel(q, b + PACT, 1);
    qtest_writel(q, b + CMS, 1);
    qtest_writel(q, b + MARGIN, 0x7);
    qtest_writel(q, b + L0, 0);
    qtest_writel(q, b + ROM, rom);
    qtest_writel(q, b + ALGO, algo);
    qtest_writel(q, b + RINFOL, (uint32_t)rinfo);
    qtest_writel(q, b + RINFOU, (uint32_t)(rinfo >> 32));
    qtest_writel(q, b + OVER, over);
    g_assert_false(qtest_get_irq(q, VIM_PBIST14));
    qtest_writel(q, b + DLR, 0x14);            /* ROM-based, config mode */
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    fsrf0 = qtest_readl(q, b + FSRF0);
    g_assert_cmphex(qtest_readl(q, b + FSRF1), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + WRENZ), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PAGE_PGS), ==, 0);
    pbist_exit(q, b);
    g_assert_false(qtest_get_irq(q, VIM_PBIST14));
    return fsrf0;
}

#define TI_ALGO     0x3u
#define TI_RINFO    0xcccccull

static void test_positive_select(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                               "mcu-r5f=on");

    qtest_irq_intercept_in(q, VIM_PATH);

    /* fault-free memories: TI's data and everything else pass */
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO), ==, 0);
    g_assert_cmphex(pos_run(q, 3, 0xf, ~0u, ~0ull), ==, 0);

    /* RAM group 2 (in TI's CCCCCh) faulty */
    set_faults(q, 1ull << 2);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + FSRF0), ==, 0);   /* PACT 0 */
    /* group 2 not selected; selected alone; with one algorithm alone */
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO & ~4ull), ==, 0);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, 4), ==, 1);
    g_assert_cmphex(pos_run(q, 3, 0, 0x2, TI_RINFO), ==, 1);
    /* no algorithm or no RAM group: nothing runs, done with no fail */
    g_assert_cmphex(pos_run(q, 3, 0, 0, TI_RINFO), ==, 0);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, 0), ==, 0);
    /* OVER RINFO (bit 0) / ALGO (bit 3): the mask is overridden: all run */
    g_assert_cmphex(pos_run(q, 3, 0x1, TI_ALGO, 0), ==, 1);
    g_assert_cmphex(pos_run(q, 3, 0x8, 0, TI_RINFO), ==, 1);
    g_assert_cmphex(pos_run(q, 3, 0x9, 0, 0), ==, 1);
    /* OVER MM (bit 2) and READ (bit 1) leave the masks in force */
    g_assert_cmphex(pos_run(q, 3, 0x6, TI_ALGO, TI_RINFO & ~4ull), ==, 0);
    /* ROM: bit 1 algorithms, bit 0 RAM groups from the ROM */
    g_assert_cmphex(pos_run(q, 2, 0, TI_ALGO, TI_RINFO), ==, 0);
    g_assert_cmphex(pos_run(q, 1, 0, TI_ALGO, TI_RINFO), ==, 0);
    g_assert_cmphex(pos_run(q, 0, 0xf, TI_ALGO, TI_RINFO), ==, 0);

    /* a group of RINFOU (U1, bit 40) */
    set_faults(q, 1ull << 40);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO), ==, 0);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, 1ull << 40), ==, 1);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, 1ull << 8), ==, 0);

    /*
     * after the exit sequence (OVER Fh, both overrides) a run started
     * with no other setting reaches every RAM group (here group 63)
     */
    set_faults(q, 1ull << 63);
    qtest_writel(q, PBIST14 + PACT, 1);
    qtest_writel(q, PBIST14 + DLR, 0x14);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + FSRF0), ==, 1);
    pbist_exit(q, PBIST14);

    /* the fault taken away: TI's data passes again */
    set_faults(q, 0);
    g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO), ==, 0);
    qtest_quit(q);
}

/* SCR: "not used on TDA4VH device" (12.10.5.5.2.1 steps 9-10) */
static void test_scr_unused(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                               "mcu-r5f=on");
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(q, VIM_PATH);
    set_faults(q, 1ull << 2);
    for (int i = 0; i < 2; i++) {
        uint64_t scr = i ? 0 : 0xfedcba9876543210ull;

        qtest_writel(q, b + PACT, 1);
        qtest_writeq(q, b + SCR, scr);
        g_assert_cmphex(qtest_readq(q, b + SCR), ==, scr);
        g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO), ==, 1);
        g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO & ~4ull), ==, 0);
        qtest_writel(q, b + PACT, 1);
        qtest_writeq(q, b + SCR, scr);
        g_assert_cmphex(neg_run(q, ~0u, 0), ==, 1);
        g_assert_cmphex(rom_run(q, 1, ~0u, 0, PBIST14_MISR), ==, 0);
        g_assert_cmphex(rom_run(q, 1, ~0u, 0, ~PBIST14_MISR), ==, 1);
        pbist_exit(q, b);
    }
    qtest_quit(q);
}

/* WRENZ, PAGE_PGS: read-only, 0 whenever software reads them */
static void test_wrenz_pgs(void)
{
    QTestState *q = start();
    uint32_t b = PBIST14;

    qtest_writel(q, b + PACT, 1);
    qtest_writel(q, b + WRENZ, 0xffffffff);
    qtest_writel(q, b + PAGE_PGS, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + WRENZ), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PAGE_PGS), ==, 0);
    neg_run(q, ~0u, 0);
    g_assert_cmphex(qtest_readl(q, b + WRENZ), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PAGE_PGS), ==, 0);
    rom_run(q, 1, ~0u, 0, PBIST14_MISR);
    g_assert_cmphex(qtest_readl(q, b + WRENZ), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PAGE_PGS), ==, 0);
    qtest_quit(q);
}

/*
 * The PBIST CPU's program registers TI gives only in sheet 216 (offset,
 * sheet reset, R/W field mask): TI's sequences write L0, PID and
 * MARGIN_MODE (12.10.5.5.2, 12.10.5.5.3) but state no effect of them.
 */
static const struct { uint32_t off, reset, mask; } prog_regs[] = {
    { 0x02c, 0, ~0u }, { 0x030, 0, ~0u }, { 0x034, 0, ~0u },    /* RF11-13L */
    { 0x038, 0, ~0u }, { 0x03c, 0, ~0u },                       /* RF14-15L */
    { 0x06c, 0, ~0u }, { 0x070, 0, ~0u }, { 0x074, 0, ~0u },    /* RF11-13U */
    { 0x078, 0, ~0u }, { 0x07c, 0, ~0u },                       /* RF14-15U */
    { 0x100, 0, 0xffff }, { 0x104, 0, 0xffff },                 /* A0, A1 */
    { 0x108, 0, 0xffff }, { 0x10c, 0, 0xffff },                 /* A2, A3 */
    { 0x110, 0, 0xffff }, { 0x114, 0, 0xffff },                 /* L0, L1 */
    { 0x118, 0, 0xffff }, { 0x11c, 0, 0xffff },                 /* L2, L3 */
    { 0x17c, 0x68, 0xff },                                      /* FDLY */
    { 0x184, 0, 0x1f },                                         /* PID */
    { MARGIN, 0, 0xf },                                         /* MARGIN_MODE */
};

static void prog_regs_check(QTestState *q, uint32_t b, bool written)
{
    for (int i = 0; i < ARRAY_SIZE(prog_regs); i++) {
        g_assert_cmphex(qtest_readl(q, b + prog_regs[i].off), ==,
                        written ? prog_regs[i].mask : prog_regs[i].reset);
    }
}

static void prog_regs_fill(QTestState *q, uint32_t b, uint32_t v)
{
    for (int i = 0; i < ARRAY_SIZE(prog_regs); i++) {
        qtest_writel(q, b + prog_regs[i].off, v);
    }
}

static void test_program_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                               "mcu-r5f=on");
    const uint32_t inst[] = { PBIST14, PBIST3, MCU_PBIST0 };

    qtest_irq_intercept_in(q, VIM_PATH);
    for (int k = 0; k < ARRAY_SIZE(inst); k++) {
        uint32_t b = inst[k];

        /* PACT 0: the access does not go through (12.10.5.5.2.1 step 1) */
        prog_regs_fill(q, b, ~0u);
        qtest_writel(q, b + PACT, 1);
        prog_regs_check(q, b, false);
        /* R/W within the sheet's fields; reserved bits read 0 */
        prog_regs_fill(q, b, ~0u);
        prog_regs_check(q, b, true);
        qtest_writel(q, b + PACT, 0);
        g_assert_cmphex(qtest_readl(q, b + 0x17c), ==, 0);
        qtest_writel(q, b + PACT, 1);
        prog_regs_check(q, b, true);
        prog_regs_fill(q, b, 0);
        for (int i = 0; i < ARRAY_SIZE(prog_regs); i++) {
            g_assert_cmphex(qtest_readl(q, b + prog_regs[i].off), ==, 0);
        }
        prog_regs_fill(q, b, ~0u);
    }

    /* mod_g_rst_n: the sheet's resets again */
    qtest_system_reset(q);
    for (int k = 0; k < ARRAY_SIZE(inst); k++) {
        qtest_writel(q, inst[k] + PACT, 1);
        prog_regs_check(q, inst[k], false);
    }

    /* no run's result depends on them (no PBIST instruction runs) */
    set_faults(q, 1ull << 2);
    for (int i = 0; i < 2; i++) {
        uint32_t v = i ? 0x5a5a5a5au : ~0u;

        qtest_writel(q, PBIST14 + PACT, 1);
        prog_regs_fill(q, PBIST14, v);
        g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO), ==, 1);
        qtest_writel(q, PBIST14 + PACT, 1);
        prog_regs_fill(q, PBIST14, v);
        g_assert_cmphex(pos_run(q, 3, 0, TI_ALGO, TI_RINFO & ~4ull), ==, 0);
        qtest_writel(q, PBIST14 + PACT, 1);
        prog_regs_fill(q, PBIST14, v);
        g_assert_cmphex(neg_run(q, ~0u, 0), ==, 1);
        prog_regs_fill(q, PBIST14, v);
        g_assert_cmphex(rom_run(q, 1, ~0u, 0, PBIST14_MISR), ==, 0);
        g_assert_cmphex(qtest_readl(q, PBIST14 + FSRDL0), ==, PBIST14_MISR);
        prog_regs_fill(q, PBIST14, v);
        g_assert_cmphex(rom_run(q, 1, ~0u, 0, ~PBIST14_MISR), ==, 1);
        pbist_exit(q, PBIST14);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/pbist/negative-program", test_negative_program);
    qtest_add_func("/j784s4/pbist/rom-program", test_rom_program);
    qtest_add_func("/j784s4/pbist/rom-other-vectors", test_rom_other_vectors);
    qtest_add_func("/j784s4/pbist/fsra", test_fsra);
    qtest_add_func("/j784s4/pbist/positive-select", test_positive_select);
    qtest_add_func("/j784s4/pbist/scr-unused", test_scr_unused);
    qtest_add_func("/j784s4/pbist/wrenz-pgs", test_wrenz_pgs);
    qtest_add_func("/j784s4/pbist/program-regs", test_program_regs);
    return g_test_run();
}
