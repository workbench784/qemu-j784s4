/*
 * QTest for the TRM 12.10.4 behaviours:
 * TRM SPRUJ52E 12.10.1 DCC, 12.10.4 LBIST and 12.10.5 PBIST behaviours that
 * the diagnostics and safety cases do not show.
 * Each case names its row (C, LB, PB; LS, PS) and TRM section; values are
 * TI's (TRM sections 5.4 clock tables, 5.5.21.1.1 LBIST data, 5.5.27.1.1
 * PBIST data; register workbook sheets 77 DCC, 76 CTRL_MMR0 LBIST and POST
 * status, 216 PBIST; Table 4-5 POST options; appendix interrupt rows).
 * Where TI leaves a reading open the case follows the model's HW-VERIFY
 * note (hw/misc/ti-k3-safety.c, hw/arm/ti-j784s4.c) and says so.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"
#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"

#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

static QTestState *start(bool r5f)
{
    return qtest_init(r5f ? MACHINE ",mcu-r5f=on" : MACHINE);
}

/* ---- DCC (MCU_DCC0, sheet 77; sources TRM Table 5-35 MCU_DCC_0) ---- */

#define MCU_DCC0        0x40100000u
#define DCC_GCTRL       0x00
#define DCC_CNTSEED0    0x08
#define DCC_VALIDSEED0  0x0c
#define DCC_CNTSEED1    0x10
#define DCC_STATUS      0x14
#define DCC_CNT0        0x18
#define DCC_VALID0      0x1c
#define DCC_CNT1        0x20
#define DCC_CLKSRC1     0x24
#define DCC_CLKSRC0     0x28
#define ERRFLG          0x1
#define DONEFLG         0x2

/* GCTRL: DONEENA 15:12, SINGLESHOT 11:8 (Ah), ERRENA 7:4, DCCENA 3:0 */
#define GCTRL_SINGLE    0xaaaa

/*
 * Clock0 CLK_12M_RC (CLKSRC0 2, 12 MHz), Clock1 MCU_SYSCLK0/6 = 166.67
 * MHz (CLKSRC1 9): COUNT0 12000 = 1 ms; Clock1 runs out after COUNT1 /
 * 166.67 MHz, which must fall in [1 ms, 1 ms + VALID0 / 12 MHz].
 */
static void dcc_shot(QTestState *q, uint32_t valid0, uint32_t cnt1)
{
    qtest_writel(q, MCU_DCC0 + DCC_STATUS, ERRFLG | DONEFLG);   /* W1C */
    qtest_writel(q, MCU_DCC0 + DCC_CLKSRC0, 0xa002);
    qtest_writel(q, MCU_DCC0 + DCC_CLKSRC1, 0xa009);
    qtest_writel(q, MCU_DCC0 + DCC_CNTSEED0, 12000);
    qtest_writel(q, MCU_DCC0 + DCC_VALIDSEED0, valid0);
    qtest_writel(q, MCU_DCC0 + DCC_CNTSEED1, cnt1);
    qtest_writel(q, MCU_DCC0 + DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 3000);
}

/*
 * 12.10.1.1: the accuracy checked is set by the seeds. Clock1 runs
 * out 1.08 ms after the start (COUNT1 180000): with VALID0 1200 (window
 * to 1.1 ms) or 3600 (to 1.3 ms) the window ends without error; with
 * VALID0 600 (to 1.05 ms) the same clocks give an error.
 */
static void test_dcc_accuracy_window(void)
{
    QTestState *q = start(false);

    dcc_shot(q, 1200, 180000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, DONEFLG);
    dcc_shot(q, 600, 180000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, ERRFLG);
    dcc_shot(q, 3600, 180000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, DONEFLG);
    qtest_quit(q);
}

static void assert_near(uint32_t v, uint32_t want, uint32_t tol)
{
    g_assert_cmpuint(v, >=, want - tol);
    g_assert_cmpuint(v, <=, want + tol);
}

/*
 * 12.10.1.2.7: the stopped counts give the size of the drift. Clock1
 * out too early at 0.6 ms (COUNT1 100000) leaves 12000 - 7200 = 4800 of
 * COUNT0, at 0.9 ms (150000) 1200; too late (VALID0 1200 ends at 1.1 ms,
 * 183333 Clock1 counts): COUNT1 200000 leaves about 16667, 250000 about
 * 66667, with COUNT0 and VALID0 at 0. Tolerances cover the clock-domain
 * delays of 12.10.1.2.1 (a few cycles).
 */
static void test_dcc_error_extent(void)
{
    QTestState *q = start(false);
    uint32_t a, b;

    dcc_shot(q, 1200, 100000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, ERRFLG);
    a = qtest_readl(q, MCU_DCC0 + DCC_CNT0);
    assert_near(a, 4800, 50);
    g_assert_cmpuint(qtest_readl(q, MCU_DCC0 + DCC_VALID0), ==, 1200);
    dcc_shot(q, 1200, 150000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, ERRFLG);
    b = qtest_readl(q, MCU_DCC0 + DCC_CNT0);
    assert_near(b, 1200, 50);
    g_assert_cmpuint(a, >, b);

    dcc_shot(q, 1200, 200000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, ERRFLG);
    g_assert_cmpuint(qtest_readl(q, MCU_DCC0 + DCC_CNT0), ==, 0);
    g_assert_cmpuint(qtest_readl(q, MCU_DCC0 + DCC_VALID0), ==, 0);
    a = qtest_readl(q, MCU_DCC0 + DCC_CNT1);
    assert_near(a, 16667, 500);
    dcc_shot(q, 1200, 250000);
    g_assert_cmphex(qtest_readl(q, MCU_DCC0 + DCC_STATUS), ==, ERRFLG);
    b = qtest_readl(q, MCU_DCC0 + DCC_CNT1);
    assert_near(b, 66667, 500);
    g_assert_cmpuint(b, >, a);
    qtest_quit(q);
}

/* ---- LBIST (sheet 76; TRM 12.10.4.2.4, 5.5.21.1.1) ---- */

#define CTRL_MMR0       0x00100000u
#define LB_DMPAC        (CTRL_MMR0 + 0xc040)
#define LB_C7X0         (CTRL_MMR0 + 0xc080)
#define LB_A72SS0_CORE0 (CTRL_MMR0 + 0xc500)
#define MCU_LBIST       0x40f0c000u             /* MCU_CTRL_MMR0 + C000h */
#define LB_CTRL         0x00
#define LB_PATCOUNT     0x04
#define LB_SEED0        0x08
#define LB_SEED1        0x0c
#define LB_SPARE0       0x10
#define LB_STAT         0x18
#define LB_DONE         0x80000000u
#define VIM_C7X0_LBIST  295                     /* appendix: BIST_DONE */
#define VIM_A72C0_LBIST 276

/* LBIST_CTRL after step 3c: DC_DEF 3, LOAD_DIV, ratio 2, mode Fh, reset 1 */
#define LB_CTRL_RUN0    ((3u << 8) | (1u << 7) | 2 | (0xfu << 12) | \
                         (1u << 31))

/* TRM 12.10.4.2.4.2 steps 1 to 3c with TI's values (5.5.21.1.1) */
static void lbist_prep(QTestState *q, uint32_t b, uint32_t static_pc)
{
    uint32_t base = (3u << 8) | (1u << 7) | 2;   /* DC_DEF 3, LOAD_DIV, 2 */

    qtest_writel(q, b + LB_CTRL, (3u << 8) | 2);
    qtest_writel(q, b + LB_CTRL, base);
    qtest_writel(q, b + LB_PATCOUNT, (static_pc << 16) | (0xfu << 4) | 4);
    qtest_writel(q, b + LB_SEED0, 0xffffffff);
    qtest_writel(q, b + LB_SEED1, 0x1fffff);
    qtest_writel(q, b + LB_SPARE0, 1);           /* isolation */
    qtest_writel(q, b + LB_CTRL, base | (0xfu << 12));
    qtest_writel(q, b + LB_CTRL, base | (0xfu << 12) | (1u << 31));
}

/* TRM 12.10.4.2.4.2 steps 1-3 with TI's values (5.5.21.1.1) */
static void lbist_run(QTestState *q, uint32_t b, uint32_t static_pc)
{
    lbist_prep(q, b, static_pc);
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN0 | (0xfu << 24));
    STEP_US(q, 1000);
}

/*
 * 12.10.4.1: one LBIST instance per core. A run of the C7X0 block
 * completes with its own done interrupt (MCU R5F0 VIM 295) while the
 * A72SS0 core 0, DMPAC and MCU blocks stay idle; then A72SS0 core 0's
 * run raises VIM 276 and C7X0's result stays.
 */
static void test_lbist_instances(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_run(q, LB_C7X0, 0x3fc0);
    g_assert_cmphex(qtest_readl(q, LB_C7X0 + LB_STAT) & LB_DONE, ==,
                    LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
    g_assert_cmphex(qtest_readl(q, LB_A72SS0_CORE0 + LB_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(q, LB_DMPAC + LB_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_LBIST + LB_STAT), ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_A72C0_LBIST));

    lbist_run(q, LB_A72SS0_CORE0, 0x13c0);
    g_assert_cmphex(qtest_readl(q, LB_A72SS0_CORE0 + LB_STAT) & LB_DONE, ==,
                    LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_A72C0_LBIST));
    g_assert_cmphex(qtest_readl(q, LB_C7X0 + LB_STAT) & LB_DONE, ==,
                    LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_quit(q);
}

/*
 * 12.10.4.2: the LBIST controls are registers of the central MMR
 * block, here CTRL_MMR0 partition 3: with the kick lock on (5.1.2.3) a
 * write to DMPAC's LBIST registers is refused until LOCK3_KICK0/1 hold
 * the keys; then the run is controlled and checked there.
 */
static void test_lbist_central_block(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=on");

    qtest_writel(q, LB_DMPAC + LB_PATCOUNT, 0x3fff0fff);
    g_assert_cmphex(qtest_readl(q, LB_DMPAC + LB_PATCOUNT), ==, 0);
    lbist_run(q, LB_DMPAC, 0x3fc0);
    g_assert_cmphex(qtest_readl(q, LB_DMPAC + LB_STAT), ==, 0);

    qtest_writel(q, CTRL_MMR0 + 0xd008, 0x68ef3490);     /* LOCK3_KICK0 */
    qtest_writel(q, CTRL_MMR0 + 0xd00c, 0xd172bc5a);     /* LOCK3_KICK1 */
    qtest_writel(q, LB_DMPAC + LB_PATCOUNT, 0x3fff0fff);
    g_assert_cmphex(qtest_readl(q, LB_DMPAC + LB_PATCOUNT), ==, 0x3fff0fff);
    lbist_run(q, LB_DMPAC, 0x3fc0);
    g_assert_cmphex(qtest_readl(q, LB_DMPAC + LB_STAT) & LB_DONE, ==,
                    LB_DONE);
    qtest_quit(q);
}

/* ---- PBIST (sheet 216; TRM 12.10.5.5, 5.5.27.1.1) ---- */

#define PBIST3          0x03370000u
#define PBIST14         0x033c0000u
#define MCU_PBIST0      0x40e00000u
#define VIM_PBIST3      307
#define VIM_PBIST14     311
#define VIM_MCU_PBIST0  47
#define PB_RF0L         0x000
#define PB_RF0U         0x040
#define PB_L0           0x110
#define PB_D            0x120
#define PB_E            0x124
#define PB_CA0          0x130
#define PB_CL0          0x140
#define PB_I0           0x150
#define PB_RAMT         0x160
#define PB_DLR          0x164
#define PB_CMS          0x168
#define PB_STR          0x16c
#define PB_CSR          0x178
#define PB_PACT         0x180
#define PB_PID          0x184
#define PB_OVER         0x188
#define PB_FSRF0        0x190
#define PB_FSRF1        0x194
#define PB_FSRDL0       0x1a8
#define PB_FSRDL1       0x1b0
#define PB_MARGIN       0x1b4
#define PB_ALGO         0x1c4
#define PB_RINFOL       0x1c8
#define PB_RINFOU       0x1cc

/* RFnL/U offset in the order of TI's tables (RF0L, RF0U, RF1L, ...) */
#define PB_RF(k)        (((k) & 1 ? PB_RF0U : PB_RF0L) + 4 * ((k) / 2))

typedef struct { uint32_t off, val; } PbReg;

static void pb_write(QTestState *q, uint32_t b, const PbReg *r, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_writel(q, b + r[i].off, r[i].val);
    }
}

/* 12.10.5.5.3: the soft reset, then the default state */
static void pbist_exit(QTestState *q, uint32_t b)
{
    static const PbReg r[] = {
        { PB_PACT, 1 }, { PB_L0, 0 }, { PB_PID, 0 }, { PB_OVER, 0xf },
        { PB_DLR, 0 }, { PB_CMS, 0 }, { PB_MARGIN, 0 }, { PB_RAMT, 0 },
        { PB_PACT, 0 },
    };

    pb_write(q, b, r, ARRAY_SIZE(r));
}

/* TRM Table 5-87: the failure-insertion program RF0L-RF10U, D = E */
static const uint32_t pb_neg_rf[22] = {
    0x00000001, 0x00003123, 0x0513fc02, 0x00000002, 0x00000003,
    0x00000000, 0x00000004, 0x00000028, 0x64000044, 0x00000000,
    0x0006a006, 0x00000000, 0x00000007, 0x0000a0a0, 0x00000008,
    0x00000064, 0x00000009, 0x0000a5a5, 0x0000000a, 0x00000079,
    0x00000000, 0x00000001,
};
#define PB_NEG_D        0xaaaaaaaau

/* TRM Table 5-89: PBIST14's negative-test memory programming */
static const PbReg pb14_neg[] = {
    { PB_CA0, 0 }, { PB_CA0 + 4, 0x1ff }, { PB_CA0 + 8, 0x1ff },
    { PB_CA0 + 12, 0 }, { PB_CL0, 0x7f }, { PB_CL0 + 4, 3 },
    { PB_CL0 + 8, 8 }, { PB_CL0 + 12, 0x1ff }, { PB_I0, 1 },
    { PB_I0 + 4, 4 }, { PB_I0 + 8, 8 }, { PB_I0 + 12, 0 },
    { PB_RAMT, 0x011d2528 }, { PB_CSR, 0x20000000 }, { PB_CMS, 0 },
};

/* TRM Table 5-148: the ROM program RF0L-RF4U */
static const uint32_t pb_rom_rf[10] = {
    0x00000001, 0x00003123, 0x0513fc02, 0x00000002, 0x00000003,
    0x00000000, 0x00000004, 0x00000028, 0x64000044, 0x00000000,
};

/* TRM Table 5-150: PBIST14's ROM vector, MISR F412605Eh */
static const PbReg pb14_rom[] = {
    { PB_CA0, 0 }, { PB_CA0 + 4, 0x7fff }, { PB_CA0 + 8, 0x7fff },
    { PB_CA0 + 12, 0 }, { PB_CL0, 0x3ff }, { PB_CL0 + 4, 0x1f },
    { PB_CL0 + 8, 0xe }, { PB_CL0 + 12, 0x7fff }, { PB_I0, 1 },
    { PB_I0 + 4, 0x20 }, { PB_I0 + 8, 0xe }, { PB_I0 + 12, 0 },
    { PB_RAMT, 0x08002020 }, { PB_CSR, 1 }, { PB_CMS, 1 },
};
#define PB14_ROM_MISR   0xf412605eu

/*
 * TI's negative test on PBIST14 up to, not including, step 7 (STR):
 * PACT, MARGIN_MODE (TI's 7h, or @margin), L0, DLR 10h (config mode), the
 * program, the memory programming (12.10.5.5.2.2 steps 1-6).
 */
static void pb14_neg_load_m(QTestState *q, uint32_t margin)
{
    uint32_t b = PBIST14;

    qtest_writel(q, b + PB_PACT, 1);
    qtest_writel(q, b + PB_MARGIN, margin);
    qtest_writel(q, b + PB_L0, 0);
    qtest_writel(q, b + PB_DLR, 0x10);
    for (int i = 0; i < 22; i++) {
        qtest_writel(q, b + PB_RF(i), pb_neg_rf[i]);
    }
    qtest_writel(q, b + PB_D, PB_NEG_D);
    qtest_writel(q, b + PB_E, PB_NEG_D);
    pb_write(q, b, pb14_neg, ARRAY_SIZE(pb14_neg));
}

static void pb14_neg_load(QTestState *q)
{
    pb14_neg_load_m(q, 0x7);
}

/* PBIST3's positive test, vector 0 of TRM Table 5-118 (DLR 14h starts it) */
static void pb3_positive(QTestState *q)
{
    static const PbReg r[] = {
        { PB_PACT, 1 }, { PB_CMS, 1 }, { PB_MARGIN, 0x7 }, { PB_L0, 0 },
        { PB_ALGO, 0x5 }, { PB_RINFOL, 0x000155aa }, { PB_RINFOU, 0 },
        { PB_OVER, 0 }, { PB_DLR, 0x14 },
    };

    pb_write(q, PBIST3, r, ARRAY_SIZE(r));
    STEP_US(q, 10000);
}

/*
 * 12.10.5.1: each PBIST instance tests its own memories with its own
 * registers, result and done interrupt: TI's negative test on PBIST14
 * fails there (FSRF0/1 1, FSRDL FFFFFFFFh, VIM 311) and leaves PBIST3 and
 * MCU_PBIST0 untouched (FSRF 0, no interrupt); PBIST3's positive test
 * then passes with its own interrupt (VIM 307) and PBIST14's result and
 * interrupt stay until PBIST14's own exit sequence.
 */
static void test_pbist_instances(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    pb14_neg_load(q);
    qtest_writel(q, PBIST14 + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRDL0), ==, 0xffffffff);

    qtest_writel(q, PBIST3 + PB_PACT, 1);
    qtest_writel(q, MCU_PBIST0 + PB_PACT, 1);
    g_assert_cmphex(qtest_readl(q, PBIST3 + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST3 + PB_FSRDL0), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + PB_FSRDL0), ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_PBIST3));
    g_assert_false(qtest_get_irq(q, VIM_MCU_PBIST0));

    pb3_positive(q);
    g_assert_true(qtest_get_irq(q, VIM_PBIST3));
    g_assert_cmphex(qtest_readl(q, PBIST3 + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST3 + PB_FSRF1), ==, 0);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF1), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRDL1), ==, 0xffffffff);

    pbist_exit(q, PBIST14);
    g_assert_false(qtest_get_irq(q, VIM_PBIST14));
    g_assert_true(qtest_get_irq(q, VIM_PBIST3));
    g_assert_false(qtest_get_irq(q, VIM_MCU_PBIST0));
    pbist_exit(q, PBIST3);
    qtest_quit(q);
}

/*
 * 12.10.5.5.2.2 step 4: DLR 10h (config mode) with the whole
 * negative-test program loaded starts nothing: no done interrupt, FSRF0
 * and FSRDL0 still 0, also after time passes; the STR write of step 7
 * runs it (FSRF0 1, the done interrupt).
 */
static void test_pbist_dlr_config(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    pb14_neg_load(q);
    STEP_US(q, 10000);
    g_assert_false(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_DLR), ==, 0x10);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRDL0), ==, 0);
    qtest_writel(q, PBIST14 + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 1);
    pbist_exit(q, PBIST14);
    qtest_quit(q);
}

/*
 * 12.10.5.5.2.2 / 12.10.5.5.2.3 step 7: STR bit 0 (START) starts the
 * loaded program; STR writes without it (0, STOP alone) start nothing.
 */
static void test_pbist_str_start(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    pb14_neg_load(q);
    qtest_writel(q, PBIST14 + PB_STR, 0);
    qtest_writel(q, PBIST14 + PB_STR, 0x4);
    STEP_US(q, 10000);
    g_assert_false(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 0);
    qtest_writel(q, PBIST14 + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF1), ==, 1);
    pbist_exit(q, PBIST14);
    qtest_quit(q);
}

/*
 * The ROM program (Table 5-148) and PBIST14's ROM vector (Table 5-150)
 * with D = E = @d, DLR @dlr, MARGIN_MODE @margin (TI's 7h), started by
 * STR (12.10.5.5.2.3 steps 1-7).
 */
static void pb14_rom_run_m(QTestState *q, uint32_t dlr, uint32_t d,
                           uint32_t margin)
{
    uint32_t b = PBIST14;

    qtest_writel(q, b + PB_PACT, 1);
    qtest_writel(q, b + PB_MARGIN, margin);
    qtest_writel(q, b + PB_L0, 0);
    qtest_writel(q, b + PB_DLR, dlr);
    for (int i = 0; i < 10; i++) {
        qtest_writel(q, b + PB_RF(i), pb_rom_rf[i]);
    }
    qtest_writel(q, b + PB_D, d);
    qtest_writel(q, b + PB_E, d);
    pb_write(q, b, pb14_rom, ARRAY_SIZE(pb14_rom));
    qtest_writel(q, b + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
}

static void pb14_rom_run(QTestState *q, uint32_t dlr, uint32_t d)
{
    pb14_rom_run_m(q, dlr, d, 0x7);
}

/*
 * 12.10.5.5.2.3 step 4: DLR bit 8 (MISR mode; bits 4 config, 9
 * go/no-go: DLR 310h) makes the run end with the ROM's signature in FSRDL0
 * and compare it with D/E: TI's MISR passes, another D/E fails with the
 * signature still in FSRDL0. The same program and vector with DLR 10h (no
 * MISR mode) runs as a plain test: it passes and leaves no signature
 * (FSRDL0 0, fail data only on a failure, 12.10.5.4).
 */
static void test_pbist_misr_mode(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    pb14_rom_run(q, 0x310, PB14_ROM_MISR);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRDL0), ==, PB14_ROM_MISR);
    pbist_exit(q, PBIST14);

    pb14_rom_run(q, 0x310, ~PB14_ROM_MISR);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRDL0), ==, PB14_ROM_MISR);
    pbist_exit(q, PBIST14);

    pb14_rom_run(q, 0x10, PB14_ROM_MISR);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRDL0), ==, 0);
    pbist_exit(q, PBIST14);
    qtest_quit(q);
}

/* ---- rows of TRM 12.10.4: LBIST, POST (LS) ---- */

#define WKUP_POST_STAT  0x4300c2c0u     /* sheet 76 WKUP_CTRL_MMR0 */
#define POST_SMS_LBIST  0x001u          /* POST_SMS_LBIST_DONE */
#define POST_MCU_LBIST  0x002u          /* POST_MCU_LBIST_DONE */
#define POST_MCU_PBIST  0x100u          /* POST_MCU_PBIST_DONE */
#define POST_DONE_ALL   (POST_SMS_LBIST | POST_MCU_LBIST | POST_MCU_PBIST)

/* the 20 MAIN *_LBIST blocks of sheet 76 (CTRL_MMR0 offsets) */
static const uint32_t lb_main_off[20] = {
    0xc000, 0xc020, 0xc040, 0xc060, 0xc080, 0xc0a0, 0xc0c0, 0xc0e0,
    0xc100, 0xc120, 0xc180, 0xc1a0, 0xc500, 0xc520, 0xc540, 0xc560,
    0xc580, 0xc5a0, 0xc5c0, 0xc5e0,
};

/*
 * 12.10.4.1: LBIST both as the hardware POST, read in POST_STAT (the
 * EVM's POST pins 00, option 1 of Table 4-5: MCU LBIST done), and as a
 * test software starts: the MCU instance's own block has not run (STAT
 * BIST_DONE 0; that the POST leaves it so is the model's HW-VERIFY at its
 * MCU LBIST block), TI's sequence (12.10.4.2.4.2, MAIN R5F values of
 * 5.5.21.1.1.3: TI gives none for the MCU instance) runs it to BIST_DONE,
 * and POST_STAT keeps the POST's result.
 */
static void test_lbist_post_and_software(void)
{
    QTestState *q = start(false);

    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT) & POST_MCU_LBIST, ==,
                    POST_MCU_LBIST);
    g_assert_cmphex(qtest_readl(q, MCU_LBIST + LB_STAT) & LB_DONE, ==, 0);
    lbist_run(q, MCU_LBIST, 0x3ac0);
    g_assert_cmphex(qtest_readl(q, MCU_LBIST + LB_STAT) & LB_DONE, ==,
                    LB_DONE);
    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT), ==, POST_DONE_ALL);
    qtest_quit(q);
}

/*
 * 12.10.4.1: the hardware runs the MCU and SMS LBIST at boot as the
 * POST: POST_STAT SMS and MCU LBIST done with option 1 (POST pins 00);
 * option 3 (pins 10b) runs the SMS LBIST alone (Table 4-5). None of the 20
 * MAIN instances has run: each LBIST_STAT reads 0 until software starts
 * it.
 */
static void test_lbist_post_mcu_sms(void)
{
    QTestState *q = start(false);

    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT) &
                    (POST_SMS_LBIST | POST_MCU_LBIST), ==,
                    POST_SMS_LBIST | POST_MCU_LBIST);
    for (int i = 0; i < ARRAY_SIZE(lb_main_off); i++) {
        g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + lb_main_off[i] + LB_STAT),
                        ==, 0);
    }
    qtest_quit(q);

    q = qtest_init(MACHINE ",mcu-bootmode=0x200");
    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT) & POST_DONE_ALL, ==,
                    POST_SMS_LBIST);
    qtest_quit(q);
}

/*
 * 12.10.4.2.2: the POST runs at power-up, before the ROM code: its
 * result is in POST_STAT before the clock has moved (no processor has
 * run), and again after a machine reset (the model's power-on reset).
 */
static void test_lbist_post_before_rom(void)
{
    QTestState *q = start(true);

    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT), ==, POST_DONE_ALL);
    STEP_US(q, 1000);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT), ==, POST_DONE_ALL);
    qtest_quit(q);
}

/*
 * 12.10.4.2.4.2 step 3d and sheet 76 BIST_RUN "Starts LBIST if all
 * bits are 1": after TI's steps 1 to 3c on the C7X0 block, a BIST_RUN of
 * 1h, 3h, 7h or Eh is stored but starts nothing (no BIST_DONE, no done
 * interrupt at the MCU R5F0 VIM 295); Fh runs it.
 */
static void test_lbist_run_all_ones(void)
{
    static const uint32_t part[] = { 0x1, 0x3, 0x7, 0xe };
    QTestState *q = start(true);
    uint32_t b = LB_C7X0;

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_prep(q, b, 0x3fc0);
    for (int i = 0; i < ARRAY_SIZE(part); i++) {
        qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN0 | (part[i] << 24));
        STEP_US(q, 1000);
        g_assert_cmphex(qtest_readl(q, b + LB_CTRL), ==,
                        LB_CTRL_RUN0 | (part[i] << 24));
        g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, 0);
        g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    }
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN0 | (0xfu << 24));
    STEP_US(q, 1000);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_quit(q);
}

/*
 * 12.10.4.2.4.2 step 3b and sheet 76 RUNBIST_MODE "Runbist mode enable if
 * all bits are 1" (LS11, LB4): on the C7X0 block after TI's steps 1 to 3c
 * with a RUNBIST_MODE of 0h, 7h or Eh, BIST_RUN Fh is stored but starts
 * nothing (no BIST_RUNNING, no BIST_DONE, no done interrupt at the MCU R5F0
 * VIM 295); writing mode Fh with bist_run Fh and bist_reset 1 starts the
 * run. A mode leaving Fh during a run stops it with neither BIST_RUNNING
 * nor BIST_DONE, as bist_reset 0 does (the model's HW-VERIFY reading).
 */
static void test_lbist_runbist_mode(void)
{
    static const uint32_t mode[] = { 0x0, 0x7, 0xe };
    uint32_t nomode = LB_CTRL_RUN0 & ~(0xfu << 12);
    QTestState *q = start(true);
    uint32_t b = LB_C7X0;

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_prep(q, b, 0x3fc0);
    for (int i = 0; i < ARRAY_SIZE(mode); i++) {
        uint32_t v = nomode | (mode[i] << 12) | (0xfu << 24);

        qtest_writel(q, b + LB_CTRL, v);
        g_assert_cmphex(qtest_readl(q, b + LB_STAT) & 0x80008000u, ==, 0);
        STEP_US(q, 1000);
        g_assert_cmphex(qtest_readl(q, b + LB_CTRL), ==, v);
        g_assert_cmphex(qtest_readl(q, b + LB_STAT) & 0x80008000u, ==, 0);
        g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    }
    /* mode Fh with bist_run Fh and bist_reset 1: the run starts */
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN0 | (0xfu << 24));
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & 0x80008000u, ==,
                    0x00008000u);
    STEP_US(q, 1000);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));

    /* exit and a second run stopped half-way by mode 0h */
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN0);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN0 | (0xfu << 24));
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & 0x80008000u, ==,
                    0x00008000u);
    qtest_writel(q, b + LB_CTRL, nomode | (0xfu << 24));
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & 0x80008000u, ==, 0);
    STEP_US(q, 1000);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & 0x80008000u, ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_quit(q);
}

/* ---- rows of TRM 12.10.4: PBIST (PS) ---- */

#define PBIST14_PATH    "/machine/soc/pbist14"

/* the model's test input: RAM groups of PBIST14 with a fault */
static void pb14_set_faults(QTestState *q, uint64_t groups)
{
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': 'test-fault-groups', "
                         "'value': %" PRIu64 " } }", PBIST14_PATH, groups);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * 12.10.5.1: PBIST may be run at any time between power-up and
 * power-down: PBIST3's positive test 2 s after the start completes with
 * its done interrupt and passes; after its exit and 5 s more, TI's
 * negative test on PBIST14 completes with TI's result, and PBIST3's
 * positive test then runs again.
 */
static void test_pbist_any_time(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    STEP_US(q, 2000000);
    pb3_positive(q);
    g_assert_true(qtest_get_irq(q, VIM_PBIST3));
    g_assert_cmphex(qtest_readl(q, PBIST3 + PB_FSRF0), ==, 0);
    pbist_exit(q, PBIST3);
    g_assert_false(qtest_get_irq(q, VIM_PBIST3));

    STEP_US(q, 5000000);
    pb14_neg_load(q);
    qtest_writel(q, PBIST14 + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, PBIST14 + PB_FSRF0), ==, 1);
    pbist_exit(q, PBIST14);
    pb3_positive(q);
    g_assert_true(qtest_get_irq(q, VIM_PBIST3));
    g_assert_cmphex(qtest_readl(q, PBIST3 + PB_FSRF0), ==, 0);
    pbist_exit(q, PBIST3);
    qtest_quit(q);
}

/*
 * 12.10.5.4: FSRF0 and FSRDL0 are port 0's, FSRF1 and FSRDL1 port
 * 1's. PBIST14's ROM test with a wrong D/E fails on port 0 only (FSRF0 1,
 * the MISR in FSRDL0; FSRF1 and FSRDL1 0); so does a positive test (TI's
 * data, Table 5-119) that meets a faulty RAM group, the model's
 * "test-fault-groups" input (port 0: HW-VERIFY at pbist_rom_run_fails());
 * TI's negative test fails on both ports (12.10.5.5.2.2: FSRF0/1 1,
 * FSRDL0/1 FFFFFFFFh).
 */
static void test_pbist_ports(void)
{
    static const PbReg pos[] = {
        { PB_PACT, 1 }, { PB_CMS, 1 }, { PB_MARGIN, 0x7 }, { PB_L0, 0 },
        { PB_ALGO, 0x3 }, { PB_RINFOL, 0x000ccccc }, { PB_RINFOU, 0 },
        { PB_OVER, 0 }, { PB_DLR, 0x14 },
    };
    QTestState *q = start(true);
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(q, VIM_PATH);
    pb14_rom_run(q, 0x310, ~PB14_ROM_MISR);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, PB14_ROM_MISR);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF1), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL1), ==, 0);
    pbist_exit(q, b);

    pb14_set_faults(q, 1ull << 2);
    pb_write(q, b, pos, ARRAY_SIZE(pos));
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_PBIST14));
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF1), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL1), ==, 0);
    pbist_exit(q, b);
    pb14_set_faults(q, 0);

    pb14_neg_load(q);
    qtest_writel(q, b + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF1), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL1), ==, 0xffffffff);
    pbist_exit(q, b);
    qtest_quit(q);
}

/*
 * 12.10.5.5.2.2, and 12.10.5.5.2.3: MARGIN_MODE bit 3 (the
 * algorithm subset) is not used by the negative or the ROM test: with
 * MARGIN_MODE 7h (TI's) and Fh alike, TI's negative test on PBIST14 fails
 * on both ports with FSRDL0/1 FFFFFFFFh, and the ROM test passes with TI's
 * MISR (Table 5-150) and fails with another D/E, FSRDL0 holding the MISR.
 */
static void test_pbist_margin3_unused(void)
{
    static const uint32_t margin[] = { 0x7, 0xf };
    QTestState *q = start(true);
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(q, VIM_PATH);
    for (int i = 0; i < ARRAY_SIZE(margin); i++) {
        pb14_neg_load_m(q, margin[i]);
        qtest_writel(q, b + PB_STR, 1);
        STEP_US(q, 10000);
        g_assert_true(qtest_get_irq(q, VIM_PBIST14));
        g_assert_cmphex(qtest_readl(q, b + PB_MARGIN), ==, margin[i]);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRF1), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRDL1), ==, 0xffffffff);
        pbist_exit(q, b);

        pb14_rom_run_m(q, 0x310, PB14_ROM_MISR, margin[i]);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, PB14_ROM_MISR);
        pbist_exit(q, b);
        pb14_rom_run_m(q, 0x310, ~PB14_ROM_MISR, margin[i]);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, PB14_ROM_MISR);
        pbist_exit(q, b);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    static const struct { const char *path; void (*fn)(void); } t[] = {
        { "dcc/accuracy-window", test_dcc_accuracy_window },
        { "dcc/error-extent", test_dcc_error_extent },
        { "lbist/instances", test_lbist_instances },
        { "lbist/central-block", test_lbist_central_block },
        { "pbist/instances", test_pbist_instances },
        { "pbist/dlr-config", test_pbist_dlr_config },
        { "pbist/str-start", test_pbist_str_start },
        { "pbist/misr-mode", test_pbist_misr_mode },
        { "lbist/post-and-software", test_lbist_post_and_software },
        { "lbist/post-mcu-sms", test_lbist_post_mcu_sms },
        { "lbist/post-before-rom", test_lbist_post_before_rom },
        { "lbist/run-all-ones", test_lbist_run_all_ones },
        { "lbist/runbist-mode", test_lbist_runbist_mode },
        { "pbist/any-time", test_pbist_any_time },
        { "pbist/ports", test_pbist_ports },
        { "pbist/margin3-unused", test_pbist_margin3_unused },
    };

    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        g_autofree char *p = g_strdup_printf("/j784s4-bist-doc-behav/%s",
                                             t[i].path);

        qtest_add_func(p, t[i].fn);
    }
    return g_test_run();
}
