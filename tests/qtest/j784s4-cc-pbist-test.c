/*
 * QTest for the J784S4 compute cluster's 13 PBISTs (COMPUTE_CLUSTER0_CFG_
 * WRAP_0, TI's register workbook sheet 57; TRM SPRUJ52E Table 5-86) with
 * TI's test data of TRM 5.5.27.1.1 for each instance:
 * - the ROM test (12.10.5.5.2.3) with the instance's own vector (Tables
 *   5-156..5-190) and TI SDL's program: D = E = the table's MISR passes
 *   with that MISR in FSRDL0, another D/E fails (FSRDL0 after a failure is
 *   not checked: the model takes any instance's table, and several
 *   instances share this programming with other MISRs);
 * - the negative test (12.10.5.5.2.2, Table 5-87): FSRF0/1 1, FSRA 0
 *   (not used, 12.10.5.4: takes no write), FSRDL0/1 FFFFFFFFh;
 * - the positive test (12.10.5.5.2.1, Tables 5-125..5-147, DLR ROM | CAM)
 *   ends with the done line, which reaches MCU_R5FSS0_CORE0 INTR_IN 290
 *   (the CLEC's MSMC_PBIST_CPU_INTR_OUT_0, appendix sheet 2) and falls
 *   with PACT 0 (12.10.5.5.3) once no instance holds it;
 * - PACT gates every other access (12.10.5.5.2.1 step 1).
 * - sheet 57's resets and access of the registers TI's sequences only
 *   program (A0-A3, L0-L3, SCR, FDLY, PID, OVER, MARGIN_MODE, ROM, ALGO,
 *   RINFO; WRENZ and PAGE_PGS read-only 0), again after a system reset;
 *   SCR resets to 76543210_FEDCBA98h here (sheet 57), not sheet 216's;
 * - the positive test on each instance runs what ROM, OVER, ALGO and
 *   RINFO select (12.10.5.5.2.1 steps 5-8): with a RAM group given a
 *   fault (the model's "test-fault-groups" input) it fails only when that
 *   group and some algorithm are selected, whatever A0-L3, SCR, FDLY,
 *   PID and MARGIN_MODE hold.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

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
#define A0          0x100
#define L0          0x110
#define SCR         0x170
#define FDLY        0x17c
#define PID         0x184
#define OVER        0x188
#define MARGIN      0x1b4
#define WRENZ       0x1b8
#define PAGE_PGS    0x1bc
#define ROM         0x1c0
#define ALGO        0x1c4
#define RINFOL      0x1c8
#define RINFOU      0x1cc

#define RF(k)       (((k) & 1 ? RF0U : RF0L) + 4 * ((k) / 2))

#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"
#define VIM_CC_PBIST    290     /* MCU_R5FSS0_CORE0_INTR_IN_290 */

/* a vector of 16-bit-wide memories (CA 3FFFh) or of 32-bit ones (7FFFh) */
enum { NARROW, WIDE };

static const struct {
    const char *name;
    const char *qom;        /* /machine/soc/<qom> */
    uint64_t base;          /* TRM Table 5-86 */
    int vec;                /* NARROW or WIDE */
    uint32_t cms;
    uint32_t misr;          /* the ROM table's D = E */
    uint32_t algo;          /* the positive test's first vector */
    uint64_t rinfo;
} pb[] = {
    /* Tables 5-157 and 5-126 */
    { "MSMC_PBIST0", "msmc_pbist0", 0x4d10000000ull, NARROW, 2, 0x7057da95,
      0x5, 0x00000000000103f5ull },
    /* A72SS0: 5-166/5-135, 5-165/5-134 */
    { "ARM_PBIST0_0", "a72_0_pbist0", 0x4d10010000ull, NARROW, 1, 0x4a7baf9e,
      0x3, 0x00fffc000fffc000ull },
    { "ARM_PBIST0_1", "a72_0_pbist1", 0x4d10010400ull, NARROW, 1, 0xb322706b,
      0x3, 0x0000000000f0ff00ull },
    /* A72SS1: 5-156/5-125, 5-167/5-136 */
    { "ARM_PBIST1_0", "a72_1_pbist0", 0x4d10020000ull, WIDE, 1, 0x4a7baf9e,
      0x3, 0x00fffc000fffc000ull },
    { "ARM_PBIST1_1", "a72_1_pbist1", 0x4d10020400ull, NARROW, 1, 0xb322706b,
      0x3, 0x0000000000f0ff00ull },
    /* C71SS0-3: 5-163/5-132, 5-186/5-143, 5-181/5-138, 5-190/5-147 */
    { "DSP0_PBIST", "c7x_0_pbist", 0x4d10050000ull, NARROW, 1, 0x5406b518,
      0x3, 0x000000000001d0cdull },
    { "DSP1_PBIST", "c7x_1_pbist", 0x4d10060000ull, NARROW, 1, 0x5406b518,
      0x3, 0x000000000001d0cdull },
    { "DSP2_PBIST", "c7x_2_pbist", 0x4d10070000ull, NARROW, 1, 0x5406b518,
      0x3, 0x000000000001d0cdull },
    { "AW7_DSP_PBIST7", "c7x_3_pbist", 0x4d10080000ull, NARROW, 1, 0x5406b518,
      0x3, 0x000000000001d0cdull },
    /* AW4-7 MSMC1: 5-159/5-128, 5-185/5-142, 5-161/5-130, 5-182/5-139 */
    { "AW4_MSMC1_PBIST4", "c7x_0_msmc_pbist", 0x4d10090000ull,
      WIDE, 2, 0xde2b0487, 0x5, 0x0000000000000005ull },
    { "AW5_MSMC1_PBIST5", "c7x_1_msmc_pbist", 0x4d100a0000ull,
      NARROW, 2, 0xde2b0487, 0x5, 0x0000000000000005ull },
    { "AW6_MSMC1_PBIST6", "c7x_2_msmc_pbist", 0x4d100b0000ull,
      NARROW, 2, 0xde2b0487, 0x5, 0x0000000000000005ull },
    { "AW7_MSMC1_PBIST7", "c7x_3_msmc_pbist", 0x4d100c0000ull,
      NARROW, 2, 0xde2b0487, 0x5, 0x0000000000000005ull },
};

/* CA0-3, CL0-3, I0-3 and RAMT of the two vector kinds of the tables */
static const struct {
    uint32_t ca[4], cl[4], inc[4], ramt;
} vecs[] = {
    [NARROW] = { { 0x0, 0x3fff, 0x3fff, 0x0 }, { 0x3ff, 0xf, 0xd, 0x3fff },
                 { 0x1, 0x10, 0xd, 0x0 }, 0xff002010 },
    [WIDE]   = { { 0x0, 0x7fff, 0x7fff, 0x0 }, { 0x3ff, 0x1f, 0xe, 0x7fff },
                 { 0x1, 0x20, 0xe, 0x0 }, 0xff002010 },
};

/* TI SDL SDL_PBIST_startROMTest(): RF0L, RF0U, ... RF4L, RF4U */
static const uint32_t rom_rf[10] = {
    0x00000001, 0x00003123, 0x7a400183, 0x00000060, 0x00000184,
    0x00000000, 0x7b600181, 0x00000061, 0x00000000, 0x00000001,
};

/* Table 5-87, the failure-insertion program: RF0L..RF10U, D = E */
static const uint32_t neg_rf[22] = {
    0x00000001, 0x00003123, 0x0513fc02, 0x00000002, 0x00000003,
    0x00000000, 0x00000004, 0x00000028, 0x64000044, 0x00000000,
    0x0006a006, 0x00000000, 0x00000007, 0x0000a0a0, 0x00000008,
    0x00000064, 0x00000009, 0x0000a5a5, 0x0000000a, 0x00000079,
    0x00000000, 0x00000001,
};
#define NEG_D       0xaaaaaaaau

static uint32_t rd(QTestState *q, int i, uint32_t off)
{
    return qtest_readl(q, pb[i].base + off);
}

static void wr(QTestState *q, int i, uint32_t off, uint32_t v)
{
    qtest_writel(q, pb[i].base + off, v);
}

/* ROM test of instance i with D = E = de; returns FSRF0 */
static uint32_t rom_run(QTestState *q, int i, uint32_t de)
{
    int v = pb[i].vec;

    wr(q, i, PACT, 1);
    for (int k = 0; k < 10; k++) {
        wr(q, i, RF(k), rom_rf[k]);
    }
    for (int k = 0; k < 4; k++) {
        wr(q, i, CA0 + 4 * k, vecs[v].ca[k]);
        wr(q, i, CL0 + 4 * k, vecs[v].cl[k]);
        wr(q, i, I0 + 4 * k, vecs[v].inc[k]);
    }
    wr(q, i, RAMT, vecs[v].ramt);
    wr(q, i, CSR, 1);
    wr(q, i, CMS, pb[i].cms);
    wr(q, i, D, de);
    wr(q, i, E, de);
    wr(q, i, DLR, 0x310);               /* MISR mode, as SDL and U-Boot */
    wr(q, i, STR, 1);
    return rd(q, i, FSRF0);
}

/* TRM 12.10.5.5.2.3 with each instance's ROM vector */
static void test_rom(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        g_test_message("%s ROM test", pb[i].name);
        g_assert_cmphex(rom_run(q, i, pb[i].misr), ==, 0);
        g_assert_cmphex(rd(q, i, FSRDL0), ==, pb[i].misr);
        g_assert_cmphex(rom_run(q, i, pb[i].misr ^ 1), ==, 1);
        wr(q, i, PACT, 0);
    }
    qtest_quit(q);
}

/* TRM 12.10.5.5.2.2 on each instance */
static void test_negative(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        g_test_message("%s negative test", pb[i].name);
        wr(q, i, PACT, 1);
        for (int k = 0; k < 22; k++) {
            wr(q, i, RF(k), neg_rf[k]);
        }
        wr(q, i, D, NEG_D);
        wr(q, i, E, NEG_D);
        wr(q, i, DLR, 0x10);
        wr(q, i, STR, 1);
        g_assert_cmphex(rd(q, i, FSRF0), ==, 1);
        g_assert_cmphex(rd(q, i, FSRF1), ==, 1);
        g_assert_cmphex(rd(q, i, FSRA0), ==, 0);
        g_assert_cmphex(rd(q, i, FSRA1), ==, 0);
        g_assert_cmphex(rd(q, i, FSRDL0), ==, 0xffffffff);
        g_assert_cmphex(rd(q, i, FSRDL1), ==, 0xffffffff);
        wr(q, i, FSRA0, 0x1234);        /* not used (12.10.5.4): read only */
        g_assert_cmphex(rd(q, i, FSRA0), ==, 0);
        wr(q, i, PACT, 0);
    }
    qtest_quit(q);
}

static void positive_start(QTestState *q, int i)
{
    wr(q, i, PACT, 1);
    wr(q, i, ALGO, pb[i].algo);
    wr(q, i, RINFOL, (uint32_t)pb[i].rinfo);
    wr(q, i, RINFOU, (uint32_t)(pb[i].rinfo >> 32));
    wr(q, i, DLR, 0x14);                /* ROM-based, config mode: starts */
}

/*
 * The positive test's done line (12.10.5.5.2.1 step 12) of every instance
 * to MCU_R5FSS0_CORE0 INTR_IN 290; PACT 0 (12.10.5.5.3) takes it away.
 */
static void test_done_line(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,mcu-r5f=on");

    qtest_irq_intercept_in(q, VIM_PATH);
    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        g_test_message("%s positive test", pb[i].name);
        g_assert_false(qtest_get_irq(q, VIM_CC_PBIST));
        positive_start(q, i);
        g_assert_cmphex(rd(q, i, FSRF0), ==, 0);
        g_assert_cmphex(rd(q, i, FSRF1), ==, 0);
        g_assert_true(qtest_get_irq(q, VIM_CC_PBIST));
        wr(q, i, PACT, 0);
        g_assert_false(qtest_get_irq(q, VIM_CC_PBIST));
    }
    /* two instances done: the line stays up until both leave */
    positive_start(q, 1);
    positive_start(q, 12);
    g_assert_true(qtest_get_irq(q, VIM_CC_PBIST));
    wr(q, 1, PACT, 0);
    g_assert_true(qtest_get_irq(q, VIM_CC_PBIST));
    wr(q, 12, PACT, 0);
    g_assert_false(qtest_get_irq(q, VIM_CC_PBIST));
    qtest_quit(q);
}

/* 12.10.5.5.2.1 step 1: with PACT 0 no access goes through */
static void test_pact_gate(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        g_assert_cmphex(rd(q, i, ALGO), ==, 0);
        wr(q, i, ALGO, 0x3);                /* dropped */
        wr(q, i, PACT, 1);
        g_assert_cmphex(rd(q, i, ALGO), ==, 0xffffffff);    /* sheet 57 */
        g_assert_cmphex(rd(q, i, DLR), ==, 0x208);
        wr(q, i, ALGO, 0x3);
        g_assert_cmphex(rd(q, i, ALGO), ==, 0x3);
        wr(q, i, PACT, 0);
    }
    qtest_quit(q);
}

/*
 * Sheet 57's program registers of each instance: offset, reset, R/W bits
 * (reserved bits read 0). TI's sequences write them (12.10.5.5.2) and the
 * positive test's selection reads ROM, OVER, ALGO and RINFO; WRENZ and
 * PAGE_PGS are read-only.
 */
static const struct { uint32_t off, reset, mask; } prog[] = {
    { A0, 0, 0xffff }, { A0 + 4, 0, 0xffff },
    { A0 + 8, 0, 0xffff }, { A0 + 12, 0, 0xffff },
    { L0, 0, 0xffff }, { L0 + 4, 0, 0xffff },
    { L0 + 8, 0, 0xffff }, { L0 + 12, 0, 0xffff },
    { SCR, 0xfedcba98, ~0u }, { SCR + 4, 0x76543210, ~0u },  /* sheet 57 */
    { FDLY, 0x68, 0xff }, { PID, 0, 0x1f }, { OVER, 0x9, 0xf },
    { MARGIN, 0, 0xf }, { WRENZ, 0, 0 }, { PAGE_PGS, 0, 0 },
    { ROM, 0x3, 0x3 }, { ALGO, ~0u, ~0u },
    { RINFOL, ~0u, ~0u }, { RINFOU, ~0u, ~0u },
};

static void prog_check(QTestState *q, int i, int how)
{
    for (int k = 0; k < ARRAY_SIZE(prog); k++) {
        uint32_t want = how < 0 ? prog[k].reset : how ? prog[k].mask : 0;

        g_assert_cmphex(rd(q, i, prog[k].off), ==, want);
    }
}

static void prog_fill(QTestState *q, int i, uint32_t v)
{
    for (int k = 0; k < ARRAY_SIZE(prog); k++) {
        wr(q, i, prog[k].off, v);
    }
}

static void test_program_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        g_test_message("%s program registers", pb[i].name);
        prog_fill(q, i, ~0u);               /* PACT 0: dropped */
        wr(q, i, PACT, 1);
        prog_check(q, i, -1);
        prog_fill(q, i, ~0u);
        prog_check(q, i, 1);
        prog_fill(q, i, 0);
        prog_check(q, i, 0);
        prog_fill(q, i, ~0u);
        wr(q, i, PACT, 0);
    }
    /* mod_g_rst_n: the sheet's resets again */
    qtest_system_reset(q);
    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        wr(q, i, PACT, 1);
        prog_check(q, i, -1);
        wr(q, i, PACT, 0);
    }
    qtest_quit(q);
}

static void set_faults(QTestState *q, int i, uint64_t groups)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/%s", pb[i].qom);
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': 'test-fault-groups', "
                         "'value': %" PRIu64 " } }", path, groups);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * The positive test of instance i (12.10.5.5.2.1) with ROM, OVER, ALGO and
 * RINFO as given, the other program registers all ones or all zeros
 * (fill); returns FSRF0 after checking the done line, then leaves (PACT 0).
 */
static uint32_t pos_run(QTestState *q, int i, uint32_t rom, uint32_t over,
                        uint32_t algo, uint64_t rinfo, uint32_t fill)
{
    uint32_t fsrf0;

    wr(q, i, PACT, 1);
    for (int k = 0; k < ARRAY_SIZE(prog); k++) {
        if (prog[k].off != OVER && prog[k].off != ROM &&
            prog[k].off != ALGO && prog[k].off != RINFOL &&
            prog[k].off != RINFOU) {
            wr(q, i, prog[k].off, fill);
        }
    }
    wr(q, i, CMS, pb[i].cms);
    wr(q, i, ROM, rom);
    wr(q, i, ALGO, algo);
    wr(q, i, RINFOL, (uint32_t)rinfo);
    wr(q, i, RINFOU, (uint32_t)(rinfo >> 32));
    wr(q, i, OVER, over);
    g_assert_false(qtest_get_irq(q, VIM_CC_PBIST));
    wr(q, i, DLR, 0x14);                /* ROM-based, config mode */
    g_assert_true(qtest_get_irq(q, VIM_CC_PBIST));
    fsrf0 = rd(q, i, FSRF0);
    g_assert_cmphex(rd(q, i, FSRF1), ==, 0);
    g_assert_cmphex(rd(q, i, WRENZ), ==, 0);
    g_assert_cmphex(rd(q, i, PAGE_PGS), ==, 0);
    wr(q, i, OVER, 0x9);
    wr(q, i, DLR, 0);
    wr(q, i, PACT, 0);
    g_assert_false(qtest_get_irq(q, VIM_CC_PBIST));
    return fsrf0;
}

/* 12.10.5.5.2.1 steps 5-8 on each instance, with its own Table 5-12x data */
static void test_positive_select(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,mcu-r5f=on");

    qtest_irq_intercept_in(q, VIM_PATH);
    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        uint64_t ri = pb[i].rinfo, g = ri & -ri;     /* a group TI selects */
        uint32_t al = pb[i].algo;

        g_test_message("%s positive test selection", pb[i].name);
        /* fault-free: TI's data and everything else pass */
        g_assert_cmphex(pos_run(q, i, 3, 0, al, ri, 0), ==, 0);
        g_assert_cmphex(pos_run(q, i, 3, 0xf, ~0u, ~0ull, ~0u), ==, 0);
        set_faults(q, i, g);
        for (int f = 0; f < 2; f++) {
            uint32_t fill = f ? ~0u : 0;

            g_assert_cmphex(pos_run(q, i, 3, 0, al, ri, fill), ==, 1);
            g_assert_cmphex(pos_run(q, i, 3, 0, al, ri & ~g, fill), ==, 0);
            g_assert_cmphex(pos_run(q, i, 3, 0, al, g, fill), ==, 1);
            /* no algorithm / no RAM group: nothing runs, done, no fail */
            g_assert_cmphex(pos_run(q, i, 3, 0, 0, ri, fill), ==, 0);
            g_assert_cmphex(pos_run(q, i, 3, 0, al, 0, fill), ==, 0);
            /* OVER ALGO (bit 3), RINFO (bit 0): masks overridden */
            g_assert_cmphex(pos_run(q, i, 3, 0x9, 0, 0, fill), ==, 1);
            /* OVER MM, READ leave the masks in force */
            g_assert_cmphex(pos_run(q, i, 3, 0x6, al, ri & ~g, fill), ==, 0);
        }
        set_faults(q, i, 0);
        g_assert_cmphex(pos_run(q, i, 3, 0, al, ri, 0), ==, 0);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/cc-pbist/rom", test_rom);
    qtest_add_func("/j784s4/cc-pbist/negative", test_negative);
    qtest_add_func("/j784s4/cc-pbist/done-line", test_done_line);
    qtest_add_func("/j784s4/cc-pbist/pact-gate", test_pact_gate);
    qtest_add_func("/j784s4/cc-pbist/program-regs", test_program_regs);
    qtest_add_func("/j784s4/cc-pbist/positive-select", test_positive_select);
    return g_test_run();
}
