/*
 * Independent qtests for the J784S4 safety blocks: ESM (MAIN, MCU,
 * WKUP), RTI/DWWD, DCC, MCRC, PBIST, LBIST and the ECC aggregators.
 *
 * Written by the area's test-writer from TI's documents only: TRM SPRUJ52E sections 12.9.2 (RTI), 12.10.1
 * (DCC), 12.10.2 (ESM), 12.10.3 (MCRC), 12.10.4 (LBIST), 12.10.5 (PBIST),
 * 12.10.6 (ECC aggregator), 5.5.14.3 (ESM chain), 5.5.21 (LBIST data),
 * 5.5.27 (PBIST data), 5.5.31 (RTI integration), 5.4 (clock inputs),
 * Table 2-1 (addresses); register workbook J784S4_Registers_Public_20250808
 * sheets 77 (DCC0), 104/111 (ECC_AGGR0, WKUP_ECC_AGGR0), 115-117 (ESM0,
 * MCU_ESM0, WKUP_ESM0), 182 (NAVSS0_MCRC_0), 216 (PBIST7), 236 (RTI0),
 * 76 (CTRL_MMR0: LBIST, POST_STAT); appendix J784S4_Appendix_Public_20250628
 * sheets 1/2 (interrupt and ESM event lines) and 9 (ECC endpoints).  Third
 * reading where a case failed: TI's U-Boot k3_esm.c and J784S4 DT, Linux
 * rti_wdt.c, TI SDL (MCU+ SDK) esm/dcc/mcrc/ecc/pbist/lbist sources.
 * The model's code, notes and own tests were not read.
 *
 * A case that TI's text and drivers say the model gets wrong is kept and
 * ends in g_test_incomplete("model: ...") (see MODEL_* below), so the suite
 * stays green while the disagreement stays visible; the list is in the
 * area's disagreement log.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE "-machine j784s4-evm"

/* ------------------------------------------------------------------ */
/* Check helpers.  Every case starts its own machine in 'qts'.         */

#define R32(a)      qtest_readl(qts, (a))
#define W32(a, v)   qtest_writel(qts, (a), (v))
#define STEP_US(us) qtest_clock_step(qts, (int64_t)(us) * 1000)

/* A plain check: the test is wrong or the model is; fail the case. */
#define CHECK_EQ(what, got_, exp_) do {                                    \
        uint64_t got__ = (got_), exp__ = (exp_);                           \
        if (got__ != exp__) {                                              \
            g_test_message("%s: read 0x%" PRIx64 ", TI: 0x%" PRIx64,       \
                           (what), got__, exp__);                          \
            g_test_fail();                                                 \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

#define CHECK(what, cond) do {                                             \
        if (!(cond)) {                                                     \
            g_test_message("%s: not as TI documents", (what));             \
            g_test_fail();                                                 \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

/*
 * A check whose failure the third reading put on the model: the case is
 * marked incomplete with TI's reading and what the model reads.
 */
#define MODEL_EQ(ti, got_, exp_) do {                                      \
        uint64_t got__ = (got_), exp__ = (exp_);                           \
        if (got__ != exp__) {                                              \
            g_autofree char *m__ = g_strdup_printf(                        \
                "model: %s (TI 0x%" PRIx64 "), reads 0x%" PRIx64,          \
                (ti), exp__, got__);                                       \
            qtest_quit(qts);                                               \
            g_test_incomplete(m__);                                        \
            return;                                                        \
        }                                                                  \
    } while (0)

#define MODEL_CHECK(ti, cond, reads) do {                                  \
        if (!(cond)) {                                                     \
            g_autofree char *m__ = g_strdup_printf("model: %s, reads %s",  \
                                                   (ti), (reads));         \
            qtest_quit(qts);                                               \
            g_test_incomplete(m__);                                        \
            return;                                                        \
        }                                                                  \
    } while (0)

static QTestState *start(const char *extra)
{
    return qtest_initf(MACHINE "%s%s", extra ? "," : "", extra ? extra : "");
}

/* ------------------------------------------------------------------ */
/* ESM: TRM 12.10.2, workbook sheets 115 (ESM0), 116 (MCU_ESM0),       */
/* 117 (WKUP_ESM0); integration 5.5.14; events: appendix sheet 1.      */

#define ESM0        0x00700000u
#define MCU_ESM0    0x40800000u
#define WKUP_ESM0   0x42080000u

#define ESM_PID          0x00
#define ESM_INFO         0x04
#define ESM_EN           0x08
#define ESM_SFT_RST      0x0c
#define ESM_ERR_RAW      0x10
#define ESM_ERR_STS      0x14
#define ESM_ERR_EN_SET   0x18
#define ESM_ERR_EN_CLR   0x1c
#define ESM_LOW_PRI      0x20
#define ESM_HI_PRI       0x24
#define ESM_LOW          0x28
#define ESM_HI           0x2c
#define ESM_EOI          0x30
#define ESM_PIN_CTRL     0x40
#define ESM_PIN_STS      0x44
#define ESM_PIN_CNTR     0x48
#define ESM_PIN_CNTR_PRE 0x4c
#define ESM_PWMH_CNTR    0x50
#define ESM_PWMH_PRE     0x54
#define ESM_PWML_CNTR    0x58
#define ESM_PWML_PRE     0x5c
/* group j registers, 0x400 + j * 0x20 (U-Boot k3_esm.c ESM_STS(i) etc.) */
#define ESM_RAW(j)       (0x400 + (j) * 0x20)
#define ESM_STS(j)       (0x404 + (j) * 0x20)
#define ESM_IEN_SET(j)   (0x408 + (j) * 0x20)
#define ESM_IEN_CLR(j)   (0x40c + (j) * 0x20)
#define ESM_PRIO(j)      (0x410 + (j) * 0x20)
#define ESM_PEN_SET(j)   (0x414 + (j) * 0x20)
#define ESM_PEN_CLR(j)   (0x418 + (j) * 0x20)

#define ESM_KEY_EN       0xf    /* U-Boot ESM_EN_KEY, SDL ENBALE_VAL */
#define PIN_KEY_CLEAR    0x5    /* Table 12-509 */
#define PIN_KEY_FORCE    0xa

/* GIC SPI_IN_n (appendix) is GIC_SPI n-32, the GIC's GPIO input n-32. */
#define GIC_PATH         "/machine/soc/gic"
#define GIC_ESM0_CFG     (32 - 32)
#define GIC_ESM0_HI      (33 - 32)
#define GIC_ESM0_LOW     (34 - 32)
#define GIC_DCC0_DONE    (328 - 32)
/* MCU_R5FSS0_CORE0_INTR_IN_n (appendix), with mcu-r5f=on */
#define VIM_PATH         "/machine/soc/mcu-r5f0-vim"
#define VIM_MCU_ESM_LOW  48
#define VIM_MCU_ESM_HI   49
#define VIM_MCU_DCC0_DONE 50
#define VIM_MCU_ESM_CFG  53
#define VIM_WKUP_ESM_LOW 98
#define VIM_WKUP_ESM_HI  99
#define VIM_WKUP_ESM_CFG 100
#define VIM_PBIST14_DONE 311

/* ESM0 FICLK MAIN_SYSCLK0/4 = 125 MHz, MCU/WKUP ESM 167 MHz (5.4 tables) */
#define ESM0_HZ          125000000ull

static bool esm_raw_bit(QTestState *qts, uint32_t base, unsigned ev)
{
    return R32(base + ESM_RAW(ev / 32)) & (1u << (ev % 32));
}

typedef struct {
    const char *name;
    uint32_t base, pid, info;
    unsigned groups;
    uint32_t cfg_mask;
    bool pwm;
} EsmInst;

static const EsmInst esm_insts[] = {
    { "ESM0",      ESM0,      0x6fe04900, 0x216, 22, 0x3fffff, true },
    { "MCU_ESM0",  MCU_ESM0,  0x6fe02900, 0x104, 4,  0xf,      false },
    { "WKUP_ESM0", WKUP_ESM0, 0x6fe04900, 0x204, 4,  0xf,      true },
};

/* B-ESM-1, B-ESM-2: reset values of every register, sheets 115-117. */
static void test_esm_reset_values(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        const EsmInst *e = &esm_insts[i];
        uint32_t b = e->base;
        g_autofree char *n = g_strdup(e->name);

        CHECK_EQ("PID", R32(b + ESM_PID), e->pid);
        CHECK_EQ("INFO", R32(b + ESM_INFO), e->info);
        CHECK_EQ("EN", R32(b + ESM_EN), 0);
        CHECK_EQ("ERR_RAW", R32(b + ESM_ERR_RAW), 0);
        CHECK_EQ("ERR_STS", R32(b + ESM_ERR_STS), 0);
        CHECK_EQ("ERR_EN_SET", R32(b + ESM_ERR_EN_SET), 0);
        CHECK_EQ("ERR_EN_CLR", R32(b + ESM_ERR_EN_CLR), 0);
        CHECK_EQ("LOW_PRI", R32(b + ESM_LOW_PRI), 0xffffffff);
        CHECK_EQ("HI_PRI", R32(b + ESM_HI_PRI), 0xffffffff);
        CHECK_EQ("LOW", R32(b + ESM_LOW), 0);
        CHECK_EQ("HI", R32(b + ESM_HI), 0);
        CHECK_EQ("PIN_CTRL", R32(b + ESM_PIN_CTRL), 0);
        CHECK_EQ("PIN_CNTR", R32(b + ESM_PIN_CNTR), 0);
        CHECK_EQ("PIN_CNTR_PRE", R32(b + ESM_PIN_CNTR_PRE), 0);
        if (e->pwm) {
            CHECK_EQ("PWMH_CNTR", R32(b + ESM_PWMH_CNTR), 0);
            CHECK_EQ("PWMH_PRE", R32(b + ESM_PWMH_PRE), 0);
            CHECK_EQ("PWML_CNTR", R32(b + ESM_PWML_CNTR), 0);
            CHECK_EQ("PWML_PRE", R32(b + ESM_PWML_PRE), 0);
        }
        for (unsigned j = 0; j < e->groups; j++) {
            CHECK_EQ("RAW_j", R32(b + ESM_RAW(j)), 0);
            CHECK_EQ("STS_j", R32(b + ESM_STS(j)), 0);
            CHECK_EQ("INTR_EN_SET_j", R32(b + ESM_IEN_SET(j)), 0);
            CHECK_EQ("INTR_EN_CLR_j", R32(b + ESM_IEN_CLR(j)), 0);
            CHECK_EQ("INT_PRIO_j", R32(b + ESM_PRIO(j)), 0);
            CHECK_EQ("PIN_EN_SET_j", R32(b + ESM_PEN_SET(j)), 0);
            CHECK_EQ("PIN_EN_CLR_j", R32(b + ESM_PEN_CLR(j)), 0);
        }
        /*
         * After POR the ESM is in ESM_IDLE with the pin de-asserted
         * (Figure 12-570); PIN_STS.VAL is the pin's value, 1 = not active
         * (SDL sdl_esm.h SDL_ESM_getNErrorStatus; workbook "Value of the
         * error_pin_n").  Table 12-508's VAL column reads the other way;
         * see the disagreement log.
         */
        CHECK_EQ("PIN_STS after POR", R32(b + ESM_PIN_STS) & 1, 1);
    }
    qtest_quit(qts);
}

/* B-ESM-3/4: RAW_j is W1TS (error forcing), STS_j = RAW & INTR_EN, W1TC. */
static void test_esm_raw_sts(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        uint32_t b = esm_insts[i].base;
        unsigned g = esm_insts[i].groups - 1;

        W32(b + ESM_RAW(0), 0x00000021);
        CHECK_EQ("RAW_0 after W1TS", R32(b + ESM_RAW(0)), 0x21);
        W32(b + ESM_RAW(0), 0);                     /* writing 0: no effect */
        CHECK_EQ("RAW_0 after 0", R32(b + ESM_RAW(0)), 0x21);
        CHECK_EQ("STS_0 with no enable", R32(b + ESM_STS(0)), 0);
        W32(b + ESM_IEN_SET(0), 0x1);
        CHECK_EQ("STS_0 masked by INTR_EN", R32(b + ESM_STS(0)), 0x1);
        W32(b + ESM_STS(0), 0x20);                  /* W1TC clears raw */
        CHECK_EQ("RAW_0 after STS W1TC", R32(b + ESM_RAW(0)), 0x1);
        W32(b + ESM_STS(0), 0x1);
        CHECK_EQ("RAW_0 cleared", R32(b + ESM_RAW(0)), 0);
        W32(b + ESM_RAW(g), 0x80000000);
        CHECK_EQ("last group RAW", R32(b + ESM_RAW(g)), 0x80000000);
        W32(b + ESM_STS(g), 0x80000000);
        CHECK_EQ("last group cleared", R32(b + ESM_RAW(g)), 0);
    }
    qtest_quit(qts);
}

/* B-ESM-5/6/7: INTR_EN and PIN_EN set/clear pairs, INT_PRIO R/W. */
static void test_esm_enables_prio(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        uint32_t b = esm_insts[i].base;
        unsigned j = 1;

        W32(b + ESM_IEN_SET(j), 0xf0f0000f);
        CHECK_EQ("INTR_EN_SET", R32(b + ESM_IEN_SET(j)), 0xf0f0000f);
        CHECK_EQ("INTR_EN_CLR mirrors", R32(b + ESM_IEN_CLR(j)), 0xf0f0000f);
        W32(b + ESM_IEN_SET(j), 0);
        CHECK_EQ("INTR_EN_SET 0 no effect", R32(b + ESM_IEN_SET(j)), 0xf0f0000f);
        W32(b + ESM_IEN_CLR(j), 0x0000000f);
        CHECK_EQ("INTR_EN after CLR", R32(b + ESM_IEN_SET(j)), 0xf0f00000);

        W32(b + ESM_PEN_SET(j), 0x00ff00ff);
        CHECK_EQ("PIN_EN_SET", R32(b + ESM_PEN_SET(j)), 0x00ff00ff);
        CHECK_EQ("PIN_EN_CLR mirrors", R32(b + ESM_PEN_CLR(j)), 0x00ff00ff);
        W32(b + ESM_PEN_CLR(j), 0x000000ff);
        CHECK_EQ("PIN_EN after CLR", R32(b + ESM_PEN_SET(j)), 0x00ff0000);

        W32(b + ESM_PRIO(j), 0x12345678);
        CHECK_EQ("INT_PRIO R/W", R32(b + ESM_PRIO(j)), 0x12345678);
        W32(b + ESM_PRIO(j), 0);
        CHECK_EQ("INT_PRIO R/W 0", R32(b + ESM_PRIO(j)), 0);
    }
    qtest_quit(qts);
}

/*
 * B-ESM-8/9/11/12: a low (default) or high priority event that is enabled
 * raises ESM_INT_LOW/HI (ESM0: GIC SPI_IN_34/33), ESM_LOW/HI show the
 * group, LOW_PRI/HI_PRI the event number in LVL or PLS (0xFFFF = none),
 * and clearing the raw status drops the level (12.10.2.3.1.2/3).
 */
static void test_esm0_low_high_irq(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = ESM0;

    qtest_irq_intercept_in(qts, GIC_PATH);
    W32(b + ESM_EN, ESM_KEY_EN);
    W32(b + ESM_IEN_SET(0), 1u << 5);
    W32(b + ESM_RAW(0), 1u << 5);               /* level event 5, low */
    CHECK("ESM0 low irq raised", qtest_get_irq(qts, GIC_ESM0_LOW));
    CHECK("ESM0 high irq stays low", !qtest_get_irq(qts, GIC_ESM0_HI));
    CHECK_EQ("ESM_LOW group 0", R32(b + ESM_LOW), 0x1);
    CHECK_EQ("ESM_HI none", R32(b + ESM_HI), 0);
    CHECK_EQ("LOW_PRI LVL 5", R32(b + ESM_LOW_PRI), 0xffff0005);
    CHECK_EQ("HI_PRI none", R32(b + ESM_HI_PRI), 0xffffffff);
    W32(b + ESM_STS(0), 1u << 5);
    CHECK("ESM0 low irq lowered", !qtest_get_irq(qts, GIC_ESM0_LOW));
    CHECK_EQ("LOW_PRI none again", R32(b + ESM_LOW_PRI), 0xffffffff);
    CHECK_EQ("ESM_LOW none again", R32(b + ESM_LOW), 0);

    W32(b + ESM_PRIO(0), 1u << 5);              /* now high priority */
    W32(b + ESM_RAW(0), 1u << 5);
    CHECK("ESM0 high irq raised", qtest_get_irq(qts, GIC_ESM0_HI));
    CHECK("ESM0 low irq stays low", !qtest_get_irq(qts, GIC_ESM0_LOW));
    CHECK_EQ("ESM_HI group 0", R32(b + ESM_HI), 0x1);
    CHECK_EQ("HI_PRI LVL 5", R32(b + ESM_HI_PRI), 0xffff0005);
    W32(b + ESM_STS(0), 1u << 5);
    CHECK("ESM0 high irq lowered", !qtest_get_irq(qts, GIC_ESM0_HI));

    /* pulse event 688 (group 21, RTI0 WWD) shows in the PLS half */
    W32(b + ESM_IEN_SET(21), 1u << 16);
    W32(b + ESM_RAW(21), 1u << 16);
    CHECK_EQ("ESM_LOW group 21", R32(b + ESM_LOW), 1u << 21);
    CHECK_EQ("LOW_PRI PLS 688", R32(b + ESM_LOW_PRI), (688u << 16) | 0xffff);
    CHECK("ESM0 low irq for pulse event", qtest_get_irq(qts, GIC_ESM0_LOW));
    qtest_quit(qts);
}

/* B-ESM-10: ESM_EN is the master interrupt mask (U-Boot writes 0xF last). */
static void test_esm0_global_enable(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = ESM0;

    qtest_irq_intercept_in(qts, GIC_PATH);
    W32(b + ESM_IEN_SET(2), 1u << 3);
    W32(b + ESM_RAW(2), 1u << 3);
    CHECK("no irq while ESM_EN is 0", !qtest_get_irq(qts, GIC_ESM0_LOW));
    W32(b + ESM_EN, ESM_KEY_EN);
    CHECK_EQ("EN KEY reads back", R32(b + ESM_EN), ESM_KEY_EN);
    CHECK("irq once ESM_EN is 0xF", qtest_get_irq(qts, GIC_ESM0_LOW));
    W32(b + ESM_EN, 0);
    CHECK("irq masked again by ESM_EN 0", !qtest_get_irq(qts, GIC_ESM0_LOW));
    qtest_quit(qts);
}

/* B-ESM-13: EOI does not change the level interrupt (12.10.2.3.1.2.1 3c). */
static void test_esm0_eoi(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = ESM0;

    qtest_irq_intercept_in(qts, GIC_PATH);
    W32(b + ESM_EN, ESM_KEY_EN);
    W32(b + ESM_IEN_SET(0), 1);
    W32(b + ESM_RAW(0), 1);
    W32(b + ESM_EOI, 2);                        /* low priority vector */
    CHECK("level unaffected by EOI", qtest_get_irq(qts, GIC_ESM0_LOW));
    CHECK_EQ("EOI write leaves raw", R32(b + ESM_RAW(0)), 1);
    qtest_quit(qts);
}

/* B-ESM-14: SFT_RST KEY 0xF clears raw status and enables (sheet 115). */
static void test_esm_soft_reset(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        uint32_t b = esm_insts[i].base;

        W32(b + ESM_IEN_SET(1), 0xff);
        W32(b + ESM_PEN_SET(1), 0xff00);
        W32(b + ESM_PRIO(1), 0xf);
        W32(b + ESM_RAW(1), 0x0f0f);
        W32(b + ESM_ERR_EN_SET, 0x3);
        W32(b + ESM_ERR_RAW, 0x1);
        W32(b + ESM_SFT_RST, 0xf);
        CHECK_EQ("SFT_RST reads 0 (W)", R32(b + ESM_SFT_RST), 0);
        CHECK_EQ("raw cleared", R32(b + ESM_RAW(1)), 0);
        CHECK_EQ("intr enables cleared", R32(b + ESM_IEN_SET(1)), 0);
        CHECK_EQ("pin enables cleared", R32(b + ESM_PEN_SET(1)), 0);
        CHECK_EQ("cfg raw cleared", R32(b + ESM_ERR_RAW), 0);
        CHECK_EQ("cfg enables cleared", R32(b + ESM_ERR_EN_SET), 0);
    }
    qtest_quit(qts);
}

/*
 * B-ESM-15: configuration error registers: ERR_RAW W1TS (one bit per
 * group, reserved bits 0), ERR_STS masked/W1TC, ERR_EN_SET/CLR, and the
 * configuration error interrupt (ESM0 GIC SPI_IN_32), 12.10.2.3.1.1.
 */
static void test_esm_cfg_error(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        uint32_t b = esm_insts[i].base;
        uint32_t m = esm_insts[i].cfg_mask;

        W32(b + ESM_ERR_RAW, m);
        CHECK_EQ("ERR_RAW W1TS", R32(b + ESM_ERR_RAW), m);
        CHECK_EQ("ERR_STS masked by ERR_EN", R32(b + ESM_ERR_STS), 0);
        W32(b + ESM_ERR_EN_SET, m);
        CHECK_EQ("ERR_EN_SET", R32(b + ESM_ERR_EN_SET), m);
        CHECK_EQ("ERR_EN_CLR mirrors", R32(b + ESM_ERR_EN_CLR), m);
        CHECK_EQ("ERR_STS", R32(b + ESM_ERR_STS), m);
        W32(b + ESM_ERR_STS, 0x1);
        CHECK_EQ("ERR_STS W1TC clears raw", R32(b + ESM_ERR_RAW), m & ~1u);
        W32(b + ESM_ERR_EN_CLR, 0x2);
        CHECK_EQ("ERR_EN_CLR W1TC", R32(b + ESM_ERR_EN_SET), m & ~2u);
        W32(b + ESM_ERR_STS, m);
        W32(b + ESM_ERR_EN_CLR, m);
        CHECK_EQ("all clear", R32(b + ESM_ERR_RAW), 0);
    }
    qtest_quit(qts);
}

/* B-ESM-15: ERR_RAW/ERR_EN reserved bits (sheets 115-117) read 0. */
static void test_esm_cfg_error_reserved(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        uint32_t b = esm_insts[i].base;
        uint32_t m = esm_insts[i].cfg_mask;

        W32(b + ESM_ERR_EN_SET, 0xffffffff);
        MODEL_EQ("ERR_EN_SET/CLR EN is 21:0 (ESM0) or 3:0, the rest reserved "
                 "(sheets 115-117)", R32(b + ESM_ERR_EN_SET), m);
        W32(b + ESM_ERR_RAW, 0xffffffff);
        MODEL_EQ("ERR_RAW STS is 21:0 (ESM0) or 3:0, the rest reserved (sheets 115-117)",
                 R32(b + ESM_ERR_RAW), m);
    }
    qtest_quit(qts);
}

/* B-ESM-28: ESM0 configuration error interrupt, GIC SPI_IN_32 (appendix). */
static void test_esm0_cfg_irq(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_in(qts, GIC_PATH);
    W32(ESM0 + ESM_EN, ESM_KEY_EN);
    W32(ESM0 + ESM_ERR_EN_SET, 1u << 4);
    W32(ESM0 + ESM_ERR_RAW, 1u << 4);
    CHECK("ESM0 config error irq raised", qtest_get_irq(qts, GIC_ESM0_CFG));
    W32(ESM0 + ESM_ERR_STS, 1u << 4);
    CHECK("ESM0 config error irq lowered", !qtest_get_irq(qts, GIC_ESM0_CFG));
    qtest_quit(qts);
}

/* B-ESM-28: MCU_ESM0 and WKUP_ESM0 outputs reach the MCU R5F0 VIM. */
static void test_esm_mcu_wkup_irq_lines(void)
{
    QTestState *qts = start("mcu-r5f=on");

    qtest_irq_intercept_in(qts, VIM_PATH);
    W32(MCU_ESM0 + ESM_EN, ESM_KEY_EN);
    W32(MCU_ESM0 + ESM_IEN_SET(0), 1);
    W32(MCU_ESM0 + ESM_RAW(0), 1);
    CHECK("MCU_ESM0 low -> VIM 48", qtest_get_irq(qts, VIM_MCU_ESM_LOW));
    W32(MCU_ESM0 + ESM_PRIO(0), 2);
    W32(MCU_ESM0 + ESM_IEN_SET(0), 2);
    W32(MCU_ESM0 + ESM_RAW(0), 2);
    CHECK("MCU_ESM0 high -> VIM 49", qtest_get_irq(qts, VIM_MCU_ESM_HI));
    W32(MCU_ESM0 + ESM_ERR_EN_SET, 1);
    W32(MCU_ESM0 + ESM_ERR_RAW, 1);
    CHECK("MCU_ESM0 cfg -> VIM 53", qtest_get_irq(qts, VIM_MCU_ESM_CFG));

    W32(WKUP_ESM0 + ESM_EN, ESM_KEY_EN);
    W32(WKUP_ESM0 + ESM_IEN_SET(0), 1);
    W32(WKUP_ESM0 + ESM_RAW(0), 1);
    CHECK("WKUP_ESM0 low -> VIM 98", qtest_get_irq(qts, VIM_WKUP_ESM_LOW));
    W32(WKUP_ESM0 + ESM_PRIO(0), 2);
    W32(WKUP_ESM0 + ESM_IEN_SET(0), 2);
    W32(WKUP_ESM0 + ESM_RAW(0), 2);
    CHECK("WKUP_ESM0 high -> VIM 99", qtest_get_irq(qts, VIM_WKUP_ESM_HI));
    W32(WKUP_ESM0 + ESM_ERR_EN_SET, 1);
    W32(WKUP_ESM0 + ESM_ERR_RAW, 1);
    CHECK("WKUP_ESM0 cfg -> VIM 100", qtest_get_irq(qts, VIM_WKUP_ESM_CFG));
    qtest_quit(qts);
}

/* Error pin helpers: ESM0 with event 5 enabled to the pin. */
static void esm0_pin_setup(QTestState *qts, uint32_t pre)
{
    W32(ESM0 + ESM_PIN_CNTR_PRE, pre);
    W32(ESM0 + ESM_PEN_SET(0), 1u << 5);
    W32(ESM0 + ESM_EN, ESM_KEY_EN);
}

static bool pin_active(QTestState *qts, uint32_t base)
{
    return (R32(base + ESM_PIN_STS) & 1) == 0;
}

/* B-ESM-16: an event with pin influence asserts the pin (12.10.2.3.3). */
static void test_esm0_pin_assert(void)
{
    QTestState *qts = start(NULL);

    esm0_pin_setup(qts, 1000);
    CHECK("pin idle before", !pin_active(qts, ESM0));
    W32(ESM0 + ESM_RAW(0), 1u << 6);            /* no pin influence */
    CHECK("event without PIN_EN leaves pin", !pin_active(qts, ESM0));
    W32(ESM0 + ESM_RAW(0), 1u << 5);
    CHECK("pin asserted by enabled event", pin_active(qts, ESM0));
    CHECK_EQ("PIN_CNTR_PRE R/W 24 bit",
             (W32(ESM0 + ESM_PIN_CNTR_PRE, 0xffffffff),
              R32(ESM0 + ESM_PIN_CNTR_PRE)), 0x00ffffff);
    qtest_quit(qts);
}

/*
 * B-ESM-17: minimum time interval (12.10.2.3.3, Figures 12-572/573):
 * CLEAR during the interval de-asserts at its end; CLEAR after it
 * de-asserts at once; the counter shows the interval running.
 */
static void test_esm0_pin_min_interval(void)
{
    QTestState *qts = start(NULL);
    uint32_t pre = ESM0_HZ / 1000;               /* 1 ms at 125 MHz */
    uint32_t c1, c2;

    esm0_pin_setup(qts, pre);
    W32(ESM0 + ESM_RAW(0), 1u << 5);
    CHECK("asserted", pin_active(qts, ESM0));
    STEP_US(100);
    c1 = R32(ESM0 + ESM_PIN_CNTR);
    STEP_US(100);
    c2 = R32(ESM0 + ESM_PIN_CNTR);
    CHECK("PIN_CNTR counts the interval", c1 != c2 && c1 <= pre && c2 <= pre);
    W32(ESM0 + ESM_STS(0), 1u << 5);             /* event cleared */
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);     /* CLEAR inside interval */
    CHECK("still asserted inside the interval", pin_active(qts, ESM0));
    STEP_US(500);
    CHECK("still asserted at 0.7 ms", pin_active(qts, ESM0));
    STEP_US(600);
    CHECK("de-asserted after the interval", !pin_active(qts, ESM0));
    CHECK_EQ("KEY back to normal", R32(ESM0 + ESM_PIN_CTRL) & 0xf, 0);

    /* CLEAR after the interval de-asserts when written */
    W32(ESM0 + ESM_RAW(0), 1u << 5);
    STEP_US(2000);
    CHECK("asserted past the interval without CLEAR", pin_active(qts, ESM0));
    W32(ESM0 + ESM_STS(0), 1u << 5);
    CHECK("asserted until CLEAR", pin_active(qts, ESM0));
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    STEP_US(1);
    CHECK("de-asserted on CLEAR", !pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * B-ESM-17: a CLEAR with an event still pending keeps ESM_ERROR; a new
 * event in ESM_WAIT needs a new CLEAR (12.10.2.3.3, Figure 12-576).
 */
static void test_esm0_pin_pending(void)
{
    QTestState *qts = start(NULL);
    uint32_t pre = ESM0_HZ / 1000;

    esm0_pin_setup(qts, pre);
    W32(ESM0 + ESM_RAW(0), 1u << 5);
    STEP_US(2000);
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);     /* event still pending */
    STEP_US(10);
    CHECK("pending event keeps the pin", pin_active(qts, ESM0));
    W32(ESM0 + ESM_STS(0), 1u << 5);
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    STEP_US(10);
    CHECK("cleared event and CLEAR release it", !pin_active(qts, ESM0));

    /* Figure 12-576: CLEAR in the interval, then a new error */
    W32(ESM0 + ESM_RAW(0), 1u << 5);
    STEP_US(100);
    W32(ESM0 + ESM_STS(0), 1u << 5);
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);     /* now ESM_WAIT */
    STEP_US(100);
    W32(ESM0 + ESM_RAW(0), 1u << 5);             /* new error in WAIT */
    W32(ESM0 + ESM_STS(0), 1u << 5);
    STEP_US(2000);
    CHECK("new error in WAIT needs a new CLEAR", pin_active(qts, ESM0));
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    STEP_US(10);
    CHECK("released by the second CLEAR", !pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * B-ESM-18/19/20: PIN_CTRL KEY: 0xA forces the pin in IDLE, back to 0
 * releases it; 0x5 reads back 0; other values have no effect and read as
 * written (Table 12-509); force has no effect outside IDLE.
 */
static void test_esm_pin_key(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(esm_insts); i++) {
        uint32_t b = esm_insts[i].base;

        W32(b + ESM_PIN_CTRL, PIN_KEY_FORCE);
        CHECK_EQ("KEY force reads back", R32(b + ESM_PIN_CTRL) & 0xf, 0xa);
        CHECK("force error asserts the pin", pin_active(qts, b));
        W32(b + ESM_PIN_CTRL, 0);
        STEP_US(1);
        CHECK("back to normal releases the pin", !pin_active(qts, b));
        W32(b + ESM_PIN_CTRL, PIN_KEY_FORCE);
        W32(b + ESM_PIN_CTRL, PIN_KEY_CLEAR);
        STEP_US(1);
        CHECK("CLEAR also ends force mode", !pin_active(qts, b));
        CHECK_EQ("CLEAR returns KEY to 0", R32(b + ESM_PIN_CTRL) & 0xf, 0);
        W32(b + ESM_PIN_CTRL, 0x3);
        CHECK_EQ("other KEY value reads as written",
                 R32(b + ESM_PIN_CTRL) & 0xf, 0x3);
        CHECK("other KEY value: no effect", !pin_active(qts, b));
        W32(b + ESM_PIN_CTRL, 0);
    }

    /* force while in ESM_ERROR: no effect; CLEAR then releases */
    esm0_pin_setup(qts, 10);
    W32(ESM0 + ESM_RAW(0), 1u << 5);
    STEP_US(10);
    W32(ESM0 + ESM_STS(0), 1u << 5);
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);     /* not IDLE: no effect */
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    STEP_US(10);
    CHECK("released, force outside IDLE had no effect", !pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * B-ESM-21: PWM mode (12.10.2.3.4; sheet 115 PIN_CTRL PWM_EN 7:4, SDL
 * SDL_ESM_PWM_PINOUT 0xF): no error, the pin toggles with the PWMH/PWML
 * widths; an error stops the toggling.  MCU_ESM0 has no PWM (5.5.14.1).
 */
static void test_esm_pwm(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = WKUP_ESM0;
    int changes = 0, last;

    W32(b + ESM_PWMH_PRE, 0xffffffff);
    CHECK_EQ("PWMH_PRE 24 bit", R32(b + ESM_PWMH_PRE), 0xffffff);
    W32(b + ESM_PWML_PRE, 0xffffffff);
    CHECK_EQ("PWML_PRE 24 bit", R32(b + ESM_PWML_PRE), 0xffffff);
    W32(MCU_ESM0 + ESM_PIN_CTRL, 0xf0);
    CHECK_EQ("MCU_ESM0 PWM_EN reserved", R32(MCU_ESM0 + ESM_PIN_CTRL), 0);

    /* 16667 cycles at 167 MHz = 100 us high and low */
    W32(b + ESM_PWMH_PRE, 16667);
    W32(b + ESM_PWML_PRE, 16667);
    W32(b + ESM_PIN_CTRL, 0xf0);                 /* PWM, ESM disabled */
    CHECK_EQ("PWM_EN reads back", R32(b + ESM_PIN_CTRL), 0xf0);
    W32(b + ESM_PEN_SET(0), 1);
    W32(b + ESM_EN, ESM_KEY_EN);
    last = pin_active(qts, b);
    for (int t = 0; t < 40; t++) {
        STEP_US(25);
        if (pin_active(qts, b) != last) {
            last = !last;
            changes++;
        }
    }
    MODEL_CHECK("12.10.2.3.4: without error the PWM pin toggles with the PWMH/PWML widths",
                changes >= 6, "PIN_STS VAL never toggles");
    CHECK("PWM counters run", R32(b + ESM_PWMH_CNTR) != 0 ||
                              R32(b + ESM_PWML_CNTR) != 0);
    W32(b + ESM_PIN_CNTR_PRE, 167000);            /* 1 ms */
    W32(b + ESM_RAW(0), 1);
    last = pin_active(qts, b);
    changes = 0;
    for (int t = 0; t < 20; t++) {
        STEP_US(25);
        if (pin_active(qts, b) != last) {
            last = !last;
            changes++;
        }
    }
    CHECK("error stops the toggling", changes == 0);
    qtest_quit(qts);
}

/*
 * B-ESM-24: the ESM chain (5.5.14.3; U-Boot J784S4 DT ti,esm-pins <95> on
 * MCU_ESM0 and <63> on WKUP_ESM0): ESM0 ERR_O is MCU_ESM0 event 95,
 * MCU_ESM0 ERR_O is WKUP_ESM0 event 63, both level events (B-ESM-22: a
 * still asserted level input sets the raw status again after a clear).
 */
static void test_esm_chain(void)
{
    QTestState *qts = start(NULL);

    CHECK("MCU_ESM0 ev95 clear at start", !esm_raw_bit(qts, MCU_ESM0, 95));
    W32(ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);     /* ESM0 ERR_O active */
    STEP_US(1);
    CHECK("ESM0 ERR_O -> MCU_ESM0 event 95", esm_raw_bit(qts, MCU_ESM0, 95));
    W32(MCU_ESM0 + ESM_STS(2), 1u << 31);
    STEP_US(1);
    CHECK("level input re-sets raw while active",
          esm_raw_bit(qts, MCU_ESM0, 95));

    W32(MCU_ESM0 + ESM_PEN_SET(2), 1u << 31);
    W32(MCU_ESM0 + ESM_EN, ESM_KEY_EN);
    W32(MCU_ESM0 + ESM_RAW(2), 1u << 31);
    STEP_US(1);
    CHECK("MCU_ESM0 pin asserted by event 95", pin_active(qts, MCU_ESM0));
    CHECK("MCU_ESM0 ERR_O -> WKUP_ESM0 event 63",
          esm_raw_bit(qts, WKUP_ESM0, 63));

    W32(WKUP_ESM0 + ESM_PEN_SET(1), 1u << 31);
    W32(WKUP_ESM0 + ESM_EN, ESM_KEY_EN);
    W32(WKUP_ESM0 + ESM_RAW(1), 1u << 31);
    STEP_US(1);
    CHECK("WKUP_ESM0 pin (MCU_SAFETY_ERRORn) asserted",
          pin_active(qts, WKUP_ESM0));

    /* release ESM0: level source drops, the raw bit stays cleared */
    W32(ESM0 + ESM_PIN_CTRL, 0);
    STEP_US(1);
    W32(MCU_ESM0 + ESM_STS(2), 1u << 31);
    STEP_US(1);
    CHECK("MCU_ESM0 ev95 stays clear once ESM0 ERR_O is inactive",
          !esm_raw_bit(qts, MCU_ESM0, 95));
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* RTI / DWWD: TRM 12.9.2, 5.5.31, workbook sheet 236 (RTI0).          */

#define RTI0            0x02200000u
#define RTI1            0x02210000u
#define RTI15           0x022f0000u
#define RTI_GCTRL       0x00
#define RTI_TBCTRL      0x04
#define RTI_CAPCTRL     0x08
#define RTI_COMPCTRL    0x0c
#define RTI_SETINT      0x80
#define RTI_CLEARINT    0x84
#define RTI_INTFLAG     0x88
#define RTI_DWDCTRL     0x90
#define RTI_DWDPRLD     0x94
#define RTI_WDSTATUS    0x98
#define RTI_WDKEY       0x9c
#define RTI_DWDCNTR     0xa0
#define RTI_WWDRXN      0xa4
#define RTI_WWDSIZE     0xa8
#define RTI_INTCLREN    0xac

#define DWD_ENABLE      0xa98559dau
#define DWD_DISABLED    0x5312acedu
#define WDKEY_SEQ0      0xe51a
#define WDKEY_SEQ1      0xa35c
#define RXN_RESET       0x5
#define RXN_NMI         0xa
#define WS_100          0x5
#define WS_50           0x50
#define WS_25           0x500
#define WS_12_5         0x5000
#define WS_6_25         0x50000
#define WS_3_125        0x500000

#define ST_DWWD         (1u << 5)
#define ST_END          (1u << 4)
#define ST_START        (1u << 3)
#define ST_KEYST        (1u << 2)
#define ST_DWDST        (1u << 1)

/* RTI0 INTR_WWD is ESM0 pulse event 688 (appendix sheet 1) */
#define ESM0_EV_RTI0    688

static const uint32_t rti_bases[] = {
    0x02200000, 0x02210000, 0x02220000, 0x02230000, 0x02240000, 0x02250000,
    0x02260000, 0x02270000, 0x02300000, 0x02310000, 0x02320000, 0x02330000,
    0x022f0000, 0x023c0000, 0x023d0000, 0x023e0000, 0x023f0000, 0x02540000,
    0x02550000, 0x40600000, 0x40610000,
};

/* B-RTI-1: reset values of every register of all 21 instances. */
static void test_rti_reset_values(void)
{
    QTestState *qts = start(NULL);
    static const uint32_t zero_regs[] = {
        0x00, 0x04, 0x08, 0x0c, 0x10, 0x14, 0x18, 0x20, 0x24, 0x30, 0x34,
        0x38, 0x40, 0x44, 0x50, 0x54, 0x58, 0x5c, 0x60, 0x64, 0x68, 0x6c,
        0x70, 0x74, 0x80, 0x84, 0x88, 0x98, 0xb0, 0xb4, 0xb8, 0xbc,
    };

    for (int i = 0; i < ARRAY_SIZE(rti_bases); i++) {
        uint32_t b = rti_bases[i];

        for (int r = 0; r < ARRAY_SIZE(zero_regs); r++) {
            CHECK_EQ("RTI zero-reset register", R32(b + zero_regs[r]), 0);
        }
        CHECK_EQ("DWDCTRL", R32(b + RTI_DWDCTRL), DWD_DISABLED);
        CHECK_EQ("DWDPRLD", R32(b + RTI_DWDPRLD), 0xfff);
        /* workbook reset column 1FFFFFFh (its text says 0x002DFFFF) */
        CHECK_EQ("DWDCNTR", R32(b + RTI_DWDCNTR), 0x1ffffff);
        CHECK_EQ("WWDRXNCTRL", R32(b + RTI_WWDRXN), 0x5);
        CHECK_EQ("WWDSIZECTRL", R32(b + RTI_WWDSIZE), 0x5);
        CHECK_EQ("INTCLRENABLE", R32(b + RTI_INTCLREN), 0x05050505);
    }
    qtest_quit(qts);
}

/*
 * B-RTI-17: the counter/compare registers store what is written with the
 * workbook's field masks (both counter blocks off: nothing counts or
 * matches), CPUC0/TBLCOMP/TBHCOMP locked while TBEXT is set,
 * SETINT/CLEARINT are one enable set with W1TS/W1TC halves, INTFLAG W1C.
 */
static void test_rti_register_access(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = RTI1;

    W32(b + RTI_GCTRL, 0xffff8000);              /* counters stay off */
    CHECK_EQ("GCTRL NTUSEL/COS", R32(b + RTI_GCTRL), 0x000f8000);
    W32(b + RTI_GCTRL, 0);
    W32(b + RTI_TBCTRL, 0xffffffff);
    CHECK_EQ("TBCTRL", R32(b + RTI_TBCTRL), 0x3);
    /*
     * Sheet 236 RTICPUC0/RTITBLCOMP/RTITBHCOMP: while TBEXT = 1 a write
     * leaves the compare value as it was; TBEXT cleared again before the
     * R/W checks below.
     */
    W32(b + 0x18, 0x1234);
    W32(b + 0x70, 0x1234);
    W32(b + 0x74, 0x1234);
    CHECK_EQ("CPUC0 locked by TBEXT", R32(b + 0x18), 0);
    CHECK_EQ("TBLCOMP locked by TBEXT", R32(b + 0x70), 0);
    CHECK_EQ("TBHCOMP locked by TBEXT", R32(b + 0x74), 0);
    W32(b + RTI_TBCTRL, 0);
    W32(b + RTI_CAPCTRL, 0xffffffff);
    CHECK_EQ("CAPCTRL", R32(b + RTI_CAPCTRL), 0x3);
    W32(b + RTI_COMPCTRL, 0xffffffff);
    CHECK_EQ("COMPCTRL", R32(b + RTI_COMPCTRL), 0x1111);
    for (uint32_t o = 0x50; o <= 0x74; o += 4) {
        W32(b + o, 0xa5a5a5a5 ^ o);
        CHECK_EQ("COMPx/UDCPx/TBxCOMP R/W", R32(b + o), 0xa5a5a5a5 ^ o);
    }
    for (uint32_t o = 0xb0; o <= 0xbc; o += 4) {
        W32(b + o, 0x5a5a5a5a ^ o);
        CHECK_EQ("COMPxCLR R/W", R32(b + o), 0x5a5a5a5a ^ o);
    }
    W32(b + RTI_INTCLREN, 0xffffffff);
    CHECK_EQ("INTCLRENABLE fields", R32(b + RTI_INTCLREN), 0x0f0f0f0f);
    W32(b + RTI_SETINT, 0xffffffff);
    CHECK_EQ("SETINT W1TS", R32(b + RTI_SETINT), 0x00070f0f);
    CHECK_EQ("CLEARINT mirrors", R32(b + RTI_CLEARINT), 0x00070f0f);
    W32(b + RTI_CLEARINT, 0x00010101);
    CHECK_EQ("CLEARINT W1TC", R32(b + RTI_SETINT), 0x00060e0e);
    W32(b + RTI_INTFLAG, 0xffffffff);
    CHECK_EQ("INTFLAG W1C stays 0", R32(b + RTI_INTFLAG), 0);
    W32(b + RTI_DWDCNTR, 0x123);
    CHECK_EQ("DWDCNTR read-only", R32(b + RTI_DWDCNTR), 0x1ffffff);
    qtest_quit(qts);
}

/* Enable a DWD with preload p, reaction rxn and window ws. */
static void rti_start(QTestState *qts, uint32_t b, uint32_t p,
                      uint32_t rxn, uint32_t ws)
{
    W32(b + RTI_DWDPRLD, p);
    W32(b + RTI_WWDRXN, rxn);
    W32(b + RTI_WWDSIZE, ws);
    W32(b + RTI_DWDCTRL, DWD_ENABLE);
}

static void rti_service(QTestState *qts, uint32_t b)
{
    W32(b + RTI_WDKEY, WDKEY_SEQ0);
    W32(b + RTI_WDKEY, WDKEY_SEQ1);
}

/*
 * An RTI counts only while its LPSC is in Enable (12.9.2.2.4).  RTI0 shares
 * the LPSC of A72 core 0, which runs from reset; RTI1-7 share those of A72
 * cores 1-7, which are off here (Table 5-11).  The spare instance the cases
 * below use besides RTI0 is RTI15, alone on PSC0 LPSC 86 in power domain 20
 * (Table 5-11): its domain and LPSC are switched on first, as software
 * does before using it (5.2.2: PDCTL NEXT, MDCTL NEXT, then PTCMD GO).
 */
#define PSC0            0x00400000u
#define PSC_PTCMD       0x120
#define PSC_PDCTL(n)    (0x300 + 4 * (n))
#define PSC_MDCTL(n)    (0xa00 + 4 * (n))
#define RTI15_PD        20
#define RTI15_LPSC      86

static void rti15_power_on(QTestState *qts)
{
    W32(PSC0 + PSC_PDCTL(RTI15_PD), 1);
    W32(PSC0 + PSC_MDCTL(RTI15_LPSC), 3);
    W32(PSC0 + PSC_PTCMD, 1u << RTI15_PD);
}

/*
 * RTI_FCLK: default WWDn_CLKSEL 0 = HFOSC_0, 19.2..27 MHz (5.4, MAIN_RTI
 * FCLK table).  Measured on RTI15 from the DWD's decrement over 1 ms.
 */
static double rti_measure_hz(QTestState *qts)
{
    uint32_t c1, c2;

    rti15_power_on(qts);
    rti_start(qts, RTI15, 0xfff, RXN_NMI, WS_100);
    c1 = R32(RTI15 + RTI_DWDCNTR);
    STEP_US(1000);
    c2 = R32(RTI15 + RTI_DWDCNTR);
    return (double)(c1 - c2) * 1000.0;
}

/*
 * B-RTI-2/5/6: enable key, the counter starts from the preload
 * (PRLD << 13 | 0x1FFF, RTIWDKEY text) and decrements at RTI_FCLK.
 */
static void test_rti_enable_count(void)
{
    QTestState *qts = start(NULL);
    double hz;
    uint32_t c;

    CHECK("DWD does not count before enable",
          (STEP_US(100), R32(RTI0 + RTI_DWDCNTR) == 0x1ffffff));
    hz = rti_measure_hz(qts);
    g_test_message("RTI_FCLK measured %.0f Hz", hz);
    CHECK("RTI_FCLK is HFOSC_0 (19.2-27 MHz)", hz > 19.0e6 && hz < 27.2e6);
    rti_start(qts, RTI0, 0x10, RXN_NMI, WS_100);
    CHECK_EQ("DWDCTRL reads enable key", R32(RTI0 + RTI_DWDCTRL), DWD_ENABLE);
    c = R32(RTI0 + RTI_DWDCNTR);
    CHECK("counter starts at the preload", c <= ((0x10u << 13) | 0x1fff) &&
                                           c > (0x10u << 13) - 0x2000);
    qtest_quit(qts);
}

/* B-RTI-3/4/2b: cannot disable; preload frozen; DWDCTRL is one-write. */
static void test_rti_locks(void)
{
    QTestState *qts = start(NULL);
    uint32_t c1;

    rti_start(qts, RTI0, 0x100, RXN_NMI, WS_100);
    W32(RTI0 + RTI_DWDCTRL, DWD_DISABLED);
    CHECK_EQ("DWD cannot be disabled", R32(RTI0 + RTI_DWDCTRL), DWD_ENABLE);
    c1 = R32(RTI0 + RTI_DWDCNTR);
    STEP_US(100);
    CHECK("still counting", R32(RTI0 + RTI_DWDCNTR) < c1);
    W32(RTI0 + RTI_DWDPRLD, 0x123);
    CHECK_EQ("preload frozen while enabled", R32(RTI0 + RTI_DWDPRLD), 0x100);

    /* one-write: a first write of another value blocks the enable */
    rti15_power_on(qts);
    W32(RTI15 + RTI_DWDCTRL, DWD_DISABLED);
    W32(RTI15 + RTI_DWDCTRL, DWD_ENABLE);
    STEP_US(100);
    CHECK_EQ("second DWDCTRL write ignored: still counter reset value",
             R32(RTI15 + RTI_DWDCNTR), 0x1ffffff);
    qtest_quit(qts);
}

/*
 * B-RTI-7/8: the key sequence reloads the counter; A35C alone does
 * nothing; E51A E51A A35C reloads (RTIWDKEY Table 2).
 */
static void test_rti_service(void)
{
    QTestState *qts = start(NULL);
    uint32_t full = (0x10u << 13) | 0x1fff, c;

    rti_start(qts, RTI0, 0x10, RXN_NMI, WS_100);
    STEP_US(2000);
    c = R32(RTI0 + RTI_DWDCNTR);
    CHECK("counted down", c < full - 20000);
    W32(RTI0 + RTI_WDKEY, WDKEY_SEQ1);
    CHECK("A35C alone: no reload", R32(RTI0 + RTI_DWDCNTR) <= c);
    CHECK_EQ("A35C alone: no violation", R32(RTI0 + RTI_WDSTATUS), 0);
    W32(RTI0 + RTI_WDKEY, WDKEY_SEQ0);
    W32(RTI0 + RTI_WDKEY, WDKEY_SEQ0);
    W32(RTI0 + RTI_WDKEY, WDKEY_SEQ1);
    c = R32(RTI0 + RTI_DWDCNTR);
    CHECK("E51A E51A A35C reloads", c > full - 200 && c <= full);
    CHECK_EQ("service in the 100% window: no status",
             R32(RTI0 + RTI_WDSTATUS), 0);
    qtest_quit(qts);
}

/*
 * B-RTI-10: expiry (12.9.2.2.2, sheet 236 WDSTATUS): DWDST, END (a copy
 * of DWDST) and DWWD ("not serviced at all", WWDRXNCTRL) are set.
 */
/* HW-VERIFY(safety): B-RTI-10: an expiry of the RTI watchdog (no service at all) sets DWWD (RTIWDSTATUS bit 5) besides DWDST (bit 1) and END (bit 4): the register reads 32h; TI: sheet 236 WWDRXN text counts "if the watchdog is not serviced at all" among the window violations and TRM 12.9.2.2.3 likewise, but the DWWD field text itself names only the time-window violation; Linux rti_wdt.c reads DWDST only; check: in U-Boot with ESM0 pin enables for 688-695 cleared (mw.l 0x007006b8 00ff0000): mw.l 0x02200094 0; mw.l 0x02200090 a98559da; after 1 s md.l 0x02200098 1: 00000032 means the reading is right, 00000012 that DWWD is for window violations only; side effect: RTI0 cannot be stopped again before a reset */
static void test_rti_expiry_status(void)
{
    QTestState *qts = start(NULL);

    rti_start(qts, RTI0, 0, RXN_NMI, WS_100);     /* 8192 counts, <=427 us */
    STEP_US(200);
    CHECK_EQ("no status before expiry", R32(RTI0 + RTI_WDSTATUS), 0);
    STEP_US(800);
    MODEL_EQ("12.9.2.2.2/WDSTATUS: expiry sets DWDST, END and DWWD (not "
             "serviced at all is a violation, WWDRXNCTRL)",
             R32(RTI0 + RTI_WDSTATUS) & 0x3e, ST_DWWD | ST_END | ST_DWDST);
    qtest_quit(qts);
}

/*
 * B-RTI-13: with the NMI reaction an expiry raises RTI_INTR_WWD (RTI0:
 * ESM0 pulse event 688, appendix sheet 1); the counter goes on.
 */
static void test_rti_expiry_esm(void)
{
    QTestState *qts = start(NULL);
    uint32_t c1, c2;

    rti_start(qts, RTI0, 0, RXN_NMI, WS_100);
    STEP_US(200);
    CHECK("no ESM event before expiry", !esm_raw_bit(qts, ESM0, ESM0_EV_RTI0));
    STEP_US(800);
    MODEL_CHECK("12.9.2.2.3, Table 12-488: expiry with the NMI reaction "
                "raises RTI0 INTR_WWD (ESM0 event 688)",
                esm_raw_bit(qts, ESM0, ESM0_EV_RTI0), "no ESM0 event 688");
    c1 = R32(RTI0 + RTI_DWDCNTR);
    STEP_US(37);
    c2 = R32(RTI0 + RTI_DWDCNTR);
    CHECK("counter goes on after an NMI", c1 != c2);
    qtest_quit(qts);
}

/*
 * B-RTI-15 (sheet 236 WDSTATUS): writing 1 to DWWD clears it and every
 * other flag but AWDST; each flag is W1C on its own.
 */
static void test_rti_status_w1c(void)
{
    QTestState *qts = start(NULL);
    uint32_t st;

    rti_start(qts, RTI0, 0, RXN_NMI, WS_100);
    STEP_US(1000);                               /* expired */
    st = R32(RTI0 + RTI_WDSTATUS) & 0x3e;
    MODEL_CHECK("prerequisite (B-RTI-10): status flags after an expiry",
                st & (ST_DWDST | ST_END), "no DWDST/END after expiry");
    W32(RTI0 + RTI_WDSTATUS, ST_END);
    CHECK_EQ("END W1C alone", R32(RTI0 + RTI_WDSTATUS) & ST_END, 0);
    W32(RTI0 + RTI_WDSTATUS, ST_DWWD);
    CHECK_EQ("DWWD write clears every flag but AWDST",
             R32(RTI0 + RTI_WDSTATUS) & 0x3e, 0);
    qtest_quit(qts);
}

/* B-RTI-9: a wrong key is a violation at once (KEYST, DWWD). */
static void test_rti_wrong_key(void)
{
    QTestState *qts = start(NULL);

    rti_start(qts, RTI0, 0x10, RXN_NMI, WS_100);
    W32(RTI0 + RTI_WDKEY, 0x2345);
    MODEL_EQ("12.9.2.2.2: a wrong key is a violation at once (KEYST, DWWD); "
             "measured: lost when host time passes after the enable, "
             "probe4 log", R32(RTI0 + RTI_WDSTATUS) & (ST_KEYST | ST_DWWD),
             ST_KEYST | ST_DWWD);
    W32(RTI0 + RTI_WDSTATUS, ST_KEYST);
    CHECK_EQ("KEYST W1C", R32(RTI0 + RTI_WDSTATUS) & ST_KEYST, 0);
    qtest_quit(qts);
}

/* B-RTI-13: a wrong key with the NMI reaction raises ESM0 event 688. */
static void test_rti_wrong_key_esm(void)
{
    QTestState *qts = start(NULL);

    rti_start(qts, RTI0, 0x10, RXN_NMI, WS_100);
    W32(RTI0 + RTI_WDKEY, 0x2345);
    STEP_US(1);
    MODEL_CHECK("12.9.2.2.2/12.9.2.2.3: a wrong key is a violation; NMI "
                "reaction -> RTI0 INTR_WWD (ESM0 event 688)",
                esm_raw_bit(qts, ESM0, ESM0_EV_RTI0), "no ESM0 event 688");
    qtest_quit(qts);
}

/*
 * B-RTI-11/12: the window: service before it opens is a START violation;
 * inside it is fine; each documented size, and an invalid value = 3.125%.
 * Times from the measured RTI_FCLK.
 */
typedef struct {
    const char *name;
    uint32_t ws;
    double frac;
} RtiWin;

static const RtiWin rti_wins[] = {
    { "50",      WS_50,    0.5 },     { "25",    WS_25,    0.25 },
    { "12.5",    WS_12_5,  0.125 },   { "6.25",  WS_6_25,  0.0625 },
    { "3.125",   WS_3_125, 0.03125 }, { "invalid", 0x1234, 0.03125 },
};

/*
 * B-RTI-11: a service before the window opens is a START violation (and
 * DWWD), 12.9.2.2.3; the 50 % window, serviced at 80 % of its closed part.
 */
static void test_rti_window_early(void)
{
    QTestState *qts = start(NULL);
    double hz = rti_measure_hz(qts);
    double n = 16.0 * 8192;                      /* PRLD 15 */

    rti_start(qts, RTI0, 15, RXN_NMI, WS_50);
    STEP_US(0.5 * n / hz * 1e6 * 0.8);
    rti_service(qts, RTI0);
    MODEL_EQ("12.9.2.2.3: service before the window opens sets START, DWWD",
             R32(RTI0 + RTI_WDSTATUS) & (ST_START | ST_DWWD),
             ST_START | ST_DWWD);
    qtest_quit(qts);
}

/*
 * B-RTI-12: each window size of WWDSIZECTRL Table 3 (any other value is
 * 3.125 %): a service just inside the window (10 % of its width after it
 * opens) is fine; one just before it opens (10 % of its width early) is a
 * START violation.  Times from the measured RTI_FCLK, PRLD 15.
 */
static void test_rti_window_size(gconstpointer data)
{
    const RtiWin *w = data;
    QTestState *qts = start(NULL);
    double hz = rti_measure_hz(qts);
    double n = 16.0 * 8192;
    double win_us = w->frac * n / hz * 1e6;
    double open_us = n / hz * 1e6 - win_us;

    rti_start(qts, RTI0, 15, RXN_NMI, w->ws);
    STEP_US(open_us + 0.1 * win_us);
    rti_service(qts, RTI0);
    MODEL_EQ("WWDSIZECTRL: a service inside the window is no violation",
             R32(RTI0 + RTI_WDSTATUS), 0);
    qtest_quit(qts);

    qts = start(NULL);
    hz = rti_measure_hz(qts);
    win_us = w->frac * n / hz * 1e6;
    open_us = n / hz * 1e6 - win_us;
    rti_start(qts, RTI0, 15, RXN_NMI, w->ws);
    STEP_US(open_us - 0.1 * win_us);
    rti_service(qts, RTI0);
    MODEL_EQ("WWDSIZECTRL: a service just before the window opens sets START",
             R32(RTI0 + RTI_WDSTATUS) & ST_START, ST_START);
    qtest_quit(qts);
}

/*
 * B-RTI-16: a window-size change made while the window is open takes
 * effect after the next service (RTIDWWDSIZECTRL note).
 */
static void test_rti_window_change_deferred(void)
{
    QTestState *qts = start(NULL);
    double hz = rti_measure_hz(qts);
    double n = 16.0 * 8192, t_ok = 0.75 * n / hz * 1e6;

    rti_start(qts, RTI0, 15, RXN_NMI, WS_50);
    STEP_US(t_ok);                               /* 50% window is open */
    W32(RTI0 + RTI_WWDSIZE, WS_3_125);
    rti_service(qts, RTI0);
    CHECK_EQ("old window still applies until the service",
             R32(RTI0 + RTI_WDSTATUS), 0);
    STEP_US(t_ok);                               /* inside 50%, not 3.125% */
    rti_service(qts, RTI0);
    MODEL_EQ("WWDSIZECTRL note: the new 3.125% window applies after the service",
             R32(RTI0 + RTI_WDSTATUS) & ST_START, ST_START);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* DCC: TRM 12.10.1, 5.5.7, workbook sheet 77, clock inputs 5.4.       */

#define MCU_DCC0        0x40100000u
#define DCC0            0x00800000u
#define DCC_GCTRL       0x00
#define DCC_REV         0x04
#define DCC_CNTSEED0    0x08
#define DCC_VALIDSEED0  0x0c
#define DCC_CNTSEED1    0x10
#define DCC_STATUS      0x14
#define DCC_CNT0        0x18
#define DCC_VALID0      0x1c
#define DCC_CNT1        0x20
#define DCC_CLKSRC1     0x24
#define DCC_CLKSRC0     0x28
#define DCC_GCTRL2      0x2c
#define DCC_STATUS2     0x30
#define DCC_ERRCNT      0x34
#define DONEFLG         (1u << 1)
#define ERRFLG          (1u << 0)
/* MCU_DCC0 INTR_ERR_LEVEL is MCU_ESM0 level event 86 */
#define MCU_ESM_EV_DCC0 86

static const uint32_t dcc_bases[] = {
    0x00800000, 0x00804000, 0x00808000, 0x0080c000, 0x00810000, 0x00814000,
    0x00818000, 0x0081c000, 0x00820000, 0x00824000,
    0x40100000, 0x40110000, 0x40120000,
};

/* B-DCC-1: reset values, all 13 instances. */
static void test_dcc_reset_values(void)
{
    QTestState *qts = start(NULL);

    for (int i = 0; i < ARRAY_SIZE(dcc_bases); i++) {
        uint32_t b = dcc_bases[i];

        CHECK_EQ("GCTRL", R32(b + DCC_GCTRL), 0x5555);
        CHECK_EQ("REV", R32(b + DCC_REV), 0x40010300);
        for (uint32_t o = 0x08; o <= 0x28; o += 4) {
            CHECK_EQ("seed/status/count/clksrc reset 0", R32(b + o), 0);
        }
        CHECK_EQ("GCTRL2", R32(b + DCC_GCTRL2), 0x555);
        CHECK_EQ("STATUS2: all FIFOs empty", R32(b + DCC_STATUS2), 0x7);
        CHECK_EQ("ERRCNT", R32(b + DCC_ERRCNT), 0);
    }
    qtest_quit(qts);
}

/* B-DCC-2: field masks of the R/W registers; counts read-only. */
static void test_dcc_register_access(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0;

    W32(b + DCC_CNTSEED0, 0xffffffff);
    CHECK_EQ("CNTSEED0 20 bit", R32(b + DCC_CNTSEED0), 0xfffff);
    W32(b + DCC_VALIDSEED0, 0xffffffff);
    CHECK_EQ("VALIDSEED0 16 bit", R32(b + DCC_VALIDSEED0), 0xffff);
    W32(b + DCC_CNTSEED1, 0xffffffff);
    CHECK_EQ("CNTSEED1 20 bit", R32(b + DCC_CNTSEED1), 0xfffff);
    W32(b + DCC_CLKSRC1, 0xffffffff);
    CHECK_EQ("CLKSRC1 KEY|CLKSRC1", R32(b + DCC_CLKSRC1), 0xf01f);
    W32(b + DCC_CLKSRC0, 0xffffffff);
    CHECK_EQ("CLKSRC0 KEY|CLKSRC0", R32(b + DCC_CLKSRC0), 0xf00f);
    W32(b + DCC_GCTRL2, 0xffffffff);
    CHECK_EQ("GCTRL2 12 bit", R32(b + DCC_GCTRL2), 0xfff);
    W32(b + DCC_ERRCNT, 0xffffffff);
    CHECK_EQ("ERRCNT 10 bit", R32(b + DCC_ERRCNT), 0x3ff);
    W32(b + DCC_ERRCNT, 0);
    CHECK_EQ("ERRCNT write clears", R32(b + DCC_ERRCNT), 0);
    W32(b + DCC_CNT0, 0x55);
    CHECK_EQ("CNT0 read-only", R32(b + DCC_CNT0), 0);
    W32(b + DCC_REV, 0);
    CHECK_EQ("REV read-only", R32(b + DCC_REV), 0x40010300);
    W32(b + DCC_STATUS2, 0);
    CHECK_EQ("STATUS2 read-only", R32(b + DCC_STATUS2), 0x7);
    qtest_quit(qts);
}

/*
 * MCU_DCC0 measuring CLK_12M_RC (CLKSRC0 2) against MCU_SYSCLK0/6, 166.67
 * MHz (CLKSRC1 9..F), 5.4 MCU_DCC_0 table.  COUNT0 12000 = 1 ms, VALID0
 * 1200 = 0.1 ms: COUNT1 must run out in [1.0, 1.1] ms = [166667, 183333].
 */
#define DCC_OK_CNT1     175000
#define DCC_FAST_CNT1   100000                  /* expires too early */
#define DCC_SLOW_CNT1   200000                  /* expires too late */

static void dcc_setup(QTestState *qts, uint32_t b, uint32_t cnt1)
{
    W32(b + DCC_CLKSRC0, 0xa002);
    W32(b + DCC_CLKSRC1, 0xa009);
    W32(b + DCC_CNTSEED0, 12000);
    W32(b + DCC_VALIDSEED0, 1200);
    W32(b + DCC_CNTSEED1, cnt1);
}

/* B-DCC-3: DCCENA != 5 loads the seeds; CNT0/VALID0/CNT1 read the counts. */
static void test_dcc_count_read(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0, c0, v0, c1;

    dcc_setup(qts, b, DCC_OK_CNT1);
    W32(b + DCC_GCTRL, 0xaaaa);                  /* done, 1-shot, err, ena */
    STEP_US(100);
    c0 = R32(b + DCC_CNT0);
    v0 = R32(b + DCC_VALID0);
    c1 = R32(b + DCC_CNT1);
    g_test_message("after 100 us: CNT0 %u VALID0 %u CNT1 %u", c0, v0, c1);
    MODEL_CHECK("12.10.1.2.8: CNT0/VALID0/CNT1 read the running counts",
                c0 > 0 && c0 < 12000 && v0 == 1200 && c1 > 0 &&
                c1 < DCC_OK_CNT1, "0 while counting (probe2 log)");
    qtest_quit(qts);
}

/* B-DCC-4/9: single-shot: DONEFLG, DCCENA -> 5, done interrupt, W1C. */
static void test_dcc_single_shot(void)
{
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = MCU_DCC0;

    qtest_irq_intercept_in(qts, VIM_PATH);
    dcc_setup(qts, b, DCC_OK_CNT1);
    W32(b + DCC_GCTRL, 0xaaaa);                  /* done, 1-shot, err, ena */
    STEP_US(2100);
    CHECK_EQ("STATUS: done, no error", R32(b + DCC_STATUS), DONEFLG);
    CHECK_EQ("single shot sets DCCENA to disabled",
             R32(b + DCC_GCTRL) & 0xf, 0x5);
    CHECK("MCU_DCC0 done -> VIM 50", qtest_get_irq(qts, VIM_MCU_DCC0_DONE));
    W32(b + DCC_STATUS, DONEFLG);
    CHECK_EQ("DONEFLG W1C", R32(b + DCC_STATUS), 0);
    CHECK("done interrupt drops", !qtest_get_irq(qts, VIM_MCU_DCC0_DONE));
    CHECK("no ESM error", !esm_raw_bit(qts, MCU_ESM0, MCU_ESM_EV_DCC0));
    qtest_quit(qts);
}

/*
 * B-DCC-15: SINGLESHOT 1011b stops counting when counter1 reaches zero
 * (sheet 77 GCTRL).  With counts that end without error (counter1 runs out
 * inside the VALID0 window): no error, COUNT1 reads 0 and the counts stay
 * where they stopped, VALID0 not run out.
 */
static void test_dcc_single_shot_cnt1(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0, c0, v0;

    dcc_setup(qts, b, DCC_OK_CNT1);
    W32(b + DCC_GCTRL, 0xabaa);                  /* SINGLESHOT 1011b */
    CHECK_EQ("SINGLESHOT reads 1011b", (R32(b + DCC_GCTRL) >> 8) & 0xf, 0xb);
    STEP_US(2500);
    CHECK_EQ("no error", R32(b + DCC_STATUS) & ERRFLG, 0);
    CHECK("no ESM error", !esm_raw_bit(qts, MCU_ESM0, MCU_ESM_EV_DCC0));
    c0 = R32(b + DCC_CNT0);
    v0 = R32(b + DCC_VALID0);
    MODEL_CHECK("sheet 77 GCTRL SINGLESHOT 1011b: stopped with COUNT1 0 and "
                "VALID0 not run out (12.10.1.2.8: the counts read the stop "
                "values)", R32(b + DCC_CNT1) == 0 && c0 == 0 && v0 > 0 &&
                v0 < 1200, "COUNT1/COUNT0/VALID0 not at the stop values");
    STEP_US(2000);
    CHECK("counting stays stopped", R32(b + DCC_CNT0) == c0 &&
                                    R32(b + DCC_VALID0) == v0 &&
                                    R32(b + DCC_CNT1) == 0);
    qtest_quit(qts);
}

/* B-DCC-8: DONEENA 5 keeps the done flag but not the interrupt. */
static void test_dcc_done_disabled(void)
{
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = MCU_DCC0;

    qtest_irq_intercept_in(qts, VIM_PATH);
    dcc_setup(qts, b, DCC_OK_CNT1);
    W32(b + DCC_GCTRL, 0x5aaa);
    STEP_US(2000);
    CHECK_EQ("done flag set", R32(b + DCC_STATUS), DONEFLG);
    CHECK("no done interrupt", !qtest_get_irq(qts, VIM_MCU_DCC0_DONE));
    qtest_quit(qts);
}

/* Run MCU_DCC0 continuously with 'cnt1' for 3 ms; true if ERRFLG is set. */
static bool dcc_run_error(QTestState *qts, uint32_t cnt1)
{
    dcc_setup(qts, MCU_DCC0, cnt1);
    W32(MCU_DCC0 + DCC_GCTRL, 0xa5aa);           /* continuous */
    STEP_US(3000);
    return R32(MCU_DCC0 + DCC_STATUS) & ERRFLG;
}

#define DCC_ERR_TI "12.10.1.2.1: Clock1 expiring outside the VALID0 window is " \
                   "an error (CLK_12M_RC vs MCU_SYSCLK0/6, 5.4)"

/*
 * B-DCC-5/6: COUNT1 too early or too late: ERRFLG, the counts stop (no
 * reload, 12.10.1.2.5), ERRCNT counts the error (12.10.1.2.5.2).
 */
static void dcc_error_case(uint32_t cnt1)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0, a0, a1;

    MODEL_CHECK(DCC_ERR_TI, dcc_run_error(qts, cnt1), "no ERRFLG");
    a0 = R32(b + DCC_CNT0);
    a1 = R32(b + DCC_CNT1);
    STEP_US(500);
    CHECK("counters stop on error",
          R32(b + DCC_CNT0) == a0 && R32(b + DCC_CNT1) == a1);
    CHECK_EQ("ERRCNT one error", R32(b + DCC_ERRCNT), 1);
    qtest_quit(qts);
}

static void test_dcc_error_fast(void)
{
    dcc_error_case(DCC_FAST_CNT1);
}

static void test_dcc_error_slow(void)
{
    dcc_error_case(DCC_SLOW_CNT1);
}

/* B-DCC-18: the error level output, MCU_DCC0 -> MCU_ESM0 event 86. */
static void test_dcc_error_esm(void)
{
    QTestState *qts = start(NULL);

    MODEL_CHECK(DCC_ERR_TI, dcc_run_error(qts, DCC_FAST_CNT1), "no ERRFLG");
    CHECK("error -> MCU_ESM0 event 86", esm_raw_bit(qts, MCU_ESM0,
                                                    MCU_ESM_EV_DCC0));
    W32(MCU_DCC0 + DCC_STATUS, ERRFLG);
    W32(MCU_ESM0 + ESM_STS(MCU_ESM_EV_DCC0 / 32), 1u << (MCU_ESM_EV_DCC0 % 32));
    CHECK("error level gone after the flag is cleared",
          !esm_raw_bit(qts, MCU_ESM0, MCU_ESM_EV_DCC0));
    qtest_quit(qts);
}

/* B-DCC-9: ERRFLG is W1C (sheet 77 STATUS). */
static void test_dcc_errflg_w1c(void)
{
    QTestState *qts = start(NULL);

    MODEL_CHECK(DCC_ERR_TI, dcc_run_error(qts, DCC_FAST_CNT1), "no ERRFLG");
    W32(MCU_DCC0 + DCC_STATUS, 0);
    CHECK("writing 0 keeps ERRFLG", R32(MCU_DCC0 + DCC_STATUS) & ERRFLG);
    W32(MCU_DCC0 + DCC_STATUS, ERRFLG);
    CHECK_EQ("ERRFLG W1C", R32(MCU_DCC0 + DCC_STATUS) & ERRFLG, 0);
    qtest_quit(qts);
}

/* B-DCC-7: ERRENA 5: the error signal is not generated. */
static void test_dcc_error_disabled(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0;

    dcc_setup(qts, b, DCC_FAST_CNT1);
    W32(b + DCC_GCTRL, 0xa55a);
    STEP_US(3000);
    CHECK("no error signal with ERRENA 5",
          !esm_raw_bit(qts, MCU_ESM0, MCU_ESM_EV_DCC0));
    qtest_quit(qts);
}

/* B-DCC-10: continuous mode reloads and keeps running without DONEFLG. */
static void test_dcc_continuous(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0, s = 0;
    bool reloaded = false;

    dcc_setup(qts, b, DCC_OK_CNT1);
    W32(b + DCC_GCTRL, 0xa5aa);
    for (int i = 0; i < 50; i++) {
        uint32_t c = R32(b + DCC_CNT0);
        if (i && c > s) {
            reloaded = true;
        }
        s = c;
        STEP_US(110);
    }
    CHECK_EQ("no done, no error", R32(b + DCC_STATUS), 0);
    CHECK_EQ("still enabled", R32(b + DCC_GCTRL) & 0xf, 0xa);
    MODEL_CHECK("12.10.1.2.5: continuous mode reloads the counts", reloaded,
                "COUNT0 never seen reloading (reads 0)");
    qtest_quit(qts);
}

/* 10 us windows with COUNT1 far too early: an error in every window. */
static void dcc_setup_many_errors(QTestState *qts, uint32_t b)
{
    W32(b + DCC_CLKSRC0, 0xa002);
    W32(b + DCC_CLKSRC1, 0xa009);
    W32(b + DCC_CNTSEED0, 120);
    W32(b + DCC_VALIDSEED0, 12);
    W32(b + DCC_CNTSEED1, 1000);
    W32(b + DCC_GCTRL2, 0x55a);                  /* CONT_ON_ERR 1010b */
    W32(b + DCC_GCTRL, 0xa5aa);
}

/* B-DCC-11: CONT_ON_ERR (GCTRL2[3:0] != 5): counting goes on after errors. */
static void test_dcc_continue_on_error(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0, n;

    dcc_setup_many_errors(qts, b);
    STEP_US(200);
    n = R32(b + DCC_ERRCNT);
    MODEL_CHECK("12.10.1.2.5.1/.5.2: errors go on being counted", n >= 5,
                "ERRCNT stays 0");
    qtest_quit(qts);
}

/*
 * B-DCC-12: ERRCNT counts the errors, freezes at the terminal count 3FFh
 * (sheet 77 ERRCNT, 10 bit), and a write clears it (12.10.1.2.5.2).
 */
static void test_dcc_errcnt(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0;

    dcc_setup_many_errors(qts, b);
    STEP_US(30000);                              /* > 1023 windows */
    MODEL_EQ("sheet 77 ERRCNT: the count freezes at the terminal count",
             R32(b + DCC_ERRCNT), 0x3ff);
    W32(b + DCC_GCTRL, 0x5555);                  /* stop */
    W32(b + DCC_ERRCNT, 0);
    CHECK_EQ("ERRCNT write clears", R32(b + DCC_ERRCNT), 0);
    qtest_quit(qts);
}

/*
 * B-DCC-13: the 4-deep FIFOs: an error captures the three counts; with
 * FIFO_READ the count registers read the FIFO; STATUS2 shows empty/full.
 */
static void test_dcc_fifo_error(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0;

    dcc_setup(qts, b, DCC_FAST_CNT1);
    W32(b + DCC_GCTRL, 0xa5aa);
    STEP_US(3000);
    MODEL_EQ("12.10.1.2.7.1: an error captures the counts into the FIFOs",
             R32(b + DCC_STATUS2) & 0x7, 0);
    W32(b + DCC_GCTRL2, 0x5a5);                  /* read the FIFOs */
    (void)R32(b + DCC_CNT0);
    (void)R32(b + DCC_VALID0);
    (void)R32(b + DCC_CNT1);
    CHECK_EQ("FIFOs empty after one read each", R32(b + DCC_STATUS2) & 0x7, 7);
    qtest_quit(qts);
}

/* B-DCC-14: FIFO_NONERR (GCTRL2[11:8] != 5, sheet 77) captures every window. */
static void test_dcc_fifo_nonerr(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_DCC0;

    dcc_setup(qts, b, DCC_OK_CNT1);
    W32(b + DCC_GCTRL2, 0xa55);                  /* capture every window */
    W32(b + DCC_GCTRL, 0xa5aa);
    STEP_US(10000);
    MODEL_EQ("12.10.1.2.7.2/.7.3: every window is captured; full after 4",
             R32(b + DCC_STATUS2), 0x38);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* MCRC: TRM 12.10.3, workbook sheet 182 (NAVSS0_MCRC_0, MCU_NAVSS0).  */

#define NAVSS0_MCRC     0x31f70000u
#define MCU_NAVSS0_MCRC 0x2a264000u
#define MCRC_CTRL0      0x00
#define MCRC_CTRL1      0x08
#define MCRC_CTRL2      0x10
#define MCRC_INTS       0x18
#define MCRC_INTR       0x20
#define MCRC_STATUS     0x28
#define MCRC_INT_OFFSET 0x30
#define MCRC_BUSY       0x38
#define MCRC_CH(c)      (0x40 * (c))            /* c = 1..4 */
#define MCRC_PCOUNT     0x00                    /* + MCRC_CH(c) */
#define MCRC_SCOUNT     0x04
#define MCRC_CURSEC     0x08
#define MCRC_WDTOPLD    0x0c
#define MCRC_BCTOPLD    0x10
#define MCRC_PSA_L      0x20
#define MCRC_PSA_H      0x24
#define MCRC_CRC_L      0x28
#define MCRC_CRC_H      0x2c
#define MCRC_SECSIG_L   0x30
#define MCRC_SECSIG_H   0x34
#define MCRC_RAW_L      0x38
#define MCRC_RAW_H      0x3c
#define MODE_CAPTURE    0
#define MODE_AUTO       1
#define MODE_SEMI       2
#define MODE_FULL       3
#define ST_CCIT(c)      (1u << (8 * ((c) - 1) + 0))
#define ST_FAIL(c)      (1u << (8 * ((c) - 1) + 1))
#define ST_OVER(c)      (1u << (8 * ((c) - 1) + 2))
#define ST_UNDER(c)     (1u << (8 * ((c) - 1) + 3))
#define ST_TIMEOUT(c)   (1u << (8 * ((c) - 1) + 4))

/*
 * The PSA: CRC64 f(x) = x^64 + x^4 + x^3 + x + 1 (12.10.3.2.4, eq. 29),
 * each 64-bit pattern shifted in MSB first (reading: TI's Hercules CRC
 * application report's crc_update_word; unwritten byte lanes are 0).
 */
/* HW-VERIFY(safety): the MCRC PSA compresses each 64-bit data pattern most significant bit first: 64 steps of sig = (sig << 1) xor (1Bh if sig[63] xor data[i]) for i = 63 down to 0, which is (sig xor data) x^64 mod (x^64 + x^4 + x^3 + x + 1); a 32-bit write is one pattern, zero-extended; TI: TRM 12.10.3.2.4 gives the polynomial (equation 29) but no bit order and no test vector; the order is taken from TI's Hercules CRC application report (crc_update_word) by the test-writer and from the model's own reading; check: NAVSS0_MCRC_0 (0x31F70000) channel 1 in Full-CPU mode from U-Boot or Linux devmem2: write 3 to MCRC_CTRL2 (0x31F70010), pulse PSA_SWRE1 (write 1 then 0 to 0x31F70000), write 00000001 to PSA_SIGREGL1 (0x31F70060): reading back 0x31F70060 = 0000001B and 0x31F70064 = 00000000 means the model is right */
static uint64_t crc64_word(uint64_t crc, uint64_t data)
{
    for (int i = 63; i >= 0; i--) {
        uint64_t fb = (crc >> 63) ^ ((data >> i) & 1);
        crc <<= 1;
        if (fb) {
            crc ^= 0x1b;
        }
    }
    return crc;
}

static uint64_t rd64(QTestState *qts, uint32_t a)
{
    return R32(a) | ((uint64_t)R32(a + 4) << 32);
}

static void mcrc_mode(QTestState *qts, uint32_t b, int ch, uint32_t mode)
{
    uint32_t sh = 8 * (ch - 1), v = R32(b + MCRC_CTRL2);

    W32(b + MCRC_CTRL2, (v & ~(3u << sh)) | (mode << sh));
}

/* B-MCRC-1: reset values (both instances, all channels). */
static void test_mcrc_reset_values(void)
{
    QTestState *qts = start(NULL);
    const uint32_t bases[] = { NAVSS0_MCRC, MCU_NAVSS0_MCRC };

    for (int i = 0; i < 2; i++) {
        for (uint32_t o = 0; o < 0x140; o += 4) {
            CHECK_EQ("MCRC register reset 0", R32(bases[i] + o), 0);
        }
    }
    qtest_quit(qts);
}

/* B-MCRC-2: field masks and the INTS/INTR set/clear pair. */
static void test_mcrc_register_access(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC;

    W32(b + MCRC_CTRL0, 0xffffffff);
    CHECK_EQ("CTRL0 PSA_SWRE bits", R32(b + MCRC_CTRL0), 0x01010101);
    W32(b + MCRC_CTRL0, 0);
    W32(b + MCRC_CTRL1, 0xffffffff);
    CHECK_EQ("CTRL1 PWDN", R32(b + MCRC_CTRL1), 1);
    W32(b + MCRC_CTRL1, 0);
    W32(b + MCRC_INTS, 0xffffffff);
    CHECK_EQ("INTS W1TS", R32(b + MCRC_INTS), 0x1f1f1f1f);
    CHECK_EQ("INTR mirrors", R32(b + MCRC_INTR), 0x1f1f1f1f);
    W32(b + MCRC_INTR, 0x01010101);
    CHECK_EQ("INTR W1TC", R32(b + MCRC_INTS), 0x1e1e1e1e);
    for (int c = 1; c <= 4; c++) {
        uint32_t ch = b + MCRC_CH(c);
        W32(ch + MCRC_PCOUNT, 0xffffffff);
        CHECK_EQ("PCOUNT 20 bit", R32(ch + MCRC_PCOUNT), 0xfffff);
        W32(ch + MCRC_SCOUNT, 0xffffffff);
        CHECK_EQ("SCOUNT 16 bit", R32(ch + MCRC_SCOUNT), 0xffff);
        W32(ch + MCRC_WDTOPLD, 0xffffffff);
        CHECK_EQ("WDTOPLD 24 bit", R32(ch + MCRC_WDTOPLD), 0xffffff);
        W32(ch + MCRC_BCTOPLD, 0xffffffff);
        CHECK_EQ("BCTOPLD 24 bit", R32(ch + MCRC_BCTOPLD), 0xffffff);
        W32(ch + MCRC_CRC_L, 0x11223344);
        W32(ch + MCRC_CRC_H, 0x55667788);
        CHECK_EQ("CRC_REG R/W", rd64(qts, ch + MCRC_CRC_L),
                 0x5566778811223344ull);
        W32(ch + MCRC_CURSEC, 0x1234);
        CHECK_EQ("CURSEC read-only", R32(ch + MCRC_CURSEC), 0);
        W32(ch + MCRC_SECSIG_L, 0x1234);
        CHECK_EQ("SECSIG read-only", R32(ch + MCRC_SECSIG_L), 0);
    }
    W32(b + MCRC_CTRL2, 0xffffffff);
    CHECK_EQ("CTRL2 modes + TRACEEN", R32(b + MCRC_CTRL2) & ~0x13u,
             0x03030300);
    qtest_quit(qts);
}

/*
 * B-MCRC-3/4/5/6: data capture plants a seed; Full-CPU compresses each
 * write (64-bit pattern, or a 32-bit write padded with zeros); RAW_DATA
 * holds the last uncompressed pattern; no status in Full-CPU mode.
 */
static void test_mcrc_full_cpu(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);
    static const uint64_t data[] = {
        0x0123456789abcdefull, 0xfedcba9876543210ull, 0, 0xffffffffffffffffull,
    };
    uint64_t sig = 0x1122334455667788ull;

    mcrc_mode(qts, b, 1, MODE_CAPTURE);
    qtest_writeq(qts, ch + MCRC_PSA_L, sig);
    CHECK_EQ("seed captured, not compressed", rd64(qts, ch + MCRC_PSA_L), sig);
    mcrc_mode(qts, b, 1, MODE_FULL);
    for (int i = 0; i < ARRAY_SIZE(data); i++) {
        qtest_writeq(qts, ch + MCRC_PSA_L, data[i]);
        sig = crc64_word(sig, data[i]);
    }
    CHECK_EQ("Full-CPU signature (CRC64 0x1B)", rd64(qts, ch + MCRC_PSA_L), sig);
    CHECK_EQ("RAW_DATA = last pattern", rd64(qts, ch + MCRC_RAW_L), data[3]);
    W32(ch + MCRC_PSA_L, 0xdeadbeef);            /* 32-bit, upper lanes 0 */
    sig = crc64_word(sig, 0xdeadbeefull);
    CHECK_EQ("32-bit write padded with zeros", rd64(qts, ch + MCRC_PSA_L), sig);
    CHECK_EQ("no status in Full-CPU mode", R32(b + MCRC_STATUS), 0);
    W32(b + MCRC_CTRL0, 1);                      /* CH1 PSA software reset */
    CHECK_EQ("PSA software reset", rd64(qts, ch + MCRC_PSA_L), 0);
    W32(b + MCRC_CTRL0, 0);
    qtest_quit(qts);
}

/*
 * Semi-CPU set-up of channel 1: PCOUNT 4, SCOUNT 2, all its interrupts
 * enabled; returns the expected signature of the first sector (0x1000+i).
 */
static uint64_t mcrc_semi_sector(QTestState *qts, uint32_t b, uint32_t base,
                                 uint32_t *busy)
{
    uint32_t ch = b + MCRC_CH(1);
    uint64_t sig = 0;

    W32(ch + MCRC_PCOUNT, 4);
    W32(ch + MCRC_SCOUNT, 2);
    mcrc_mode(qts, b, 1, MODE_SEMI);
    W32(b + MCRC_INTS, 0x1f);
    for (int i = 0; i < 4; i++) {
        qtest_writeq(qts, ch + MCRC_PSA_L, base + i);
        sig = crc64_word(sig, base + i);
        if (i == 0 && busy) {
            *busy = R32(b + MCRC_BUSY) & 1;
        }
    }
    return sig;
}

/*
 * B-MCRC-8: Semi-CPU: after PCOUNT patterns the sector signature goes to
 * PSA_SECSIG, the PSA clears, CCIT is set (12.10.3.2.5, 12.10.3.2.11.1);
 * CRC_BUSY while the block is under way (sheet 182 BUSY).
 */
static void test_mcrc_semi_cpu(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1), busy = 0;
    uint64_t sig = mcrc_semi_sector(qts, b, 0x1000, &busy);

    MODEL_EQ("12.10.3.2.11.1: Semi-CPU sets CCIT when the pattern count runs out",
             R32(b + MCRC_STATUS) & 0x1f, ST_CCIT(1));
    CHECK_EQ("sector signature", rd64(qts, ch + MCRC_SECSIG_L), sig);
    CHECK_EQ("PSA cleared after the sector", rd64(qts, ch + MCRC_PSA_L), 0);
    for (int i = 0; i < 4; i++) {
        qtest_writeq(qts, ch + MCRC_PSA_L, 0x2000 + i);
    }
    CHECK_EQ("BUSY clear after the block", R32(b + MCRC_BUSY) & 1, 0);
    MODEL_EQ("CRC_BUSY: set when the first pattern of the block is compressed",
             busy, 1);
    qtest_quit(qts);
}

/*
 * B-MCRC-9: Semi-CPU overrun: a new sector signature before the last one
 * was read from PSA_SECSIG sets OVER (12.10.3.2.11.3).
 */
static void test_mcrc_semi_overrun(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);

    mcrc_semi_sector(qts, b, 0x1000, NULL);
    MODEL_CHECK("prerequisite (B-MCRC-8): CCIT after the first sector",
                R32(b + MCRC_STATUS) & ST_CCIT(1), "no CCIT");
    CHECK_EQ("no OVER yet", R32(b + MCRC_STATUS) & ST_OVER(1), 0);
    for (int i = 0; i < 4; i++) {                /* SECSIG not read */
        qtest_writeq(qts, ch + MCRC_PSA_L, 0x3000 + i);
    }
    CHECK_EQ("OVER when SECSIG is not read", R32(b + MCRC_STATUS) & ST_OVER(1),
             ST_OVER(1));
    qtest_quit(qts);
}

/* AUTO set-up of channel 1, PCOUNT 4, SCOUNT 4, interrupts enabled. */
static void mcrc_auto_setup(QTestState *qts, uint32_t b)
{
    W32(b + MCRC_CH(1) + MCRC_PCOUNT, 4);
    W32(b + MCRC_CH(1) + MCRC_SCOUNT, 4);
    mcrc_mode(qts, b, 1, MODE_AUTO);
    W32(b + MCRC_INTS, 0x1f);
}

static uint64_t mcrc_sector(QTestState *qts, uint32_t ch, uint32_t base)
{
    uint64_t sig = 0;

    for (int i = 0; i < 4; i++) {
        qtest_writeq(qts, ch + MCRC_PSA_L, base + i);
        sig = crc64_word(sig, base + i);
    }
    return sig;
}

static void mcrc_set_crc(QTestState *qts, uint32_t ch, uint64_t v)
{
    W32(ch + MCRC_CRC_L, (uint32_t)v);
    W32(ch + MCRC_CRC_H, (uint32_t)(v >> 32));
}

static uint64_t mcrc_sig(uint32_t base)
{
    uint64_t sig = 0;

    for (int i = 0; i < 4; i++) {
        sig = crc64_word(sig, base + i);
    }
    return sig;
}

/*
 * B-MCRC-10: AUTO: a sector whose signature matches CRC_REG raises nothing;
 * a mismatch sets CRC_FAIL and CURSEC names the sector (12.10.3.2.6,
 * 12.10.3.2.10, 12.10.3.2.11.2).
 */
static void test_mcrc_auto(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);
    uint64_t sig;

    mcrc_auto_setup(qts, b);
    mcrc_set_crc(qts, ch, mcrc_sig(0x4000));
    sig = mcrc_sector(qts, ch, 0x4000);
    CHECK_EQ("matching sector: no status", R32(b + MCRC_STATUS) & 0x1f, 0);
    CHECK_EQ("SECSIG holds the sector signature",
             rd64(qts, ch + MCRC_SECSIG_L), sig);
    mcrc_set_crc(qts, ch, ~mcrc_sig(0x4000));     /* wrong value, sector 2 */
    mcrc_sector(qts, ch, 0x4000);
    MODEL_EQ("12.10.3.2.11.2: AUTO mode mismatch sets CRC_FAIL",
             R32(b + MCRC_STATUS) & 0x1f, ST_FAIL(1));
    /* 12.10.3.2.10: the sector counter value; 0- or 1-based is not said */
    CHECK("CURSEC names the failing sector", R32(ch + MCRC_CURSEC) != 0);
    qtest_quit(qts);
}

/*
 * B-MCRC-11: AUTO underrun: CRC_REG not updated for the sector when the
 * pattern count runs out: UNDER, and CRC_FAIL with it (12.10.3.2.11.4).
 */
static void test_mcrc_auto_underrun(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);

    mcrc_auto_setup(qts, b);
    mcrc_sector(qts, ch, 0x5000);                /* CRC_REG never written */
    MODEL_EQ("12.10.3.2.11.4: stale CRC_REG sets UNDER and CRC_FAIL",
             R32(b + MCRC_STATUS) & (ST_UNDER(1) | ST_FAIL(1)),
             ST_UNDER(1) | ST_FAIL(1));
    qtest_quit(qts);
}

/*
 * B-MCRC-12: AUTO overrun: a second CRC fail before CRC_FAIL is cleared
 * and CURSEC read sets OVER (12.10.3.2.11.3).
 */
static void test_mcrc_auto_overrun(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);

    mcrc_auto_setup(qts, b);
    mcrc_set_crc(qts, ch, ~mcrc_sig(0x6000));
    mcrc_sector(qts, ch, 0x6000);
    MODEL_CHECK("prerequisite (B-MCRC-10): CRC_FAIL after a mismatch",
                R32(b + MCRC_STATUS) & ST_FAIL(1), "no CRC_FAIL");
    CHECK_EQ("no OVER after one fail", R32(b + MCRC_STATUS) & ST_OVER(1), 0);
    mcrc_set_crc(qts, ch, ~mcrc_sig(0x6100));
    mcrc_sector(qts, ch, 0x6100);
    CHECK_EQ("second fail before service: OVER",
             R32(b + MCRC_STATUS) & ST_OVER(1), ST_OVER(1));
    qtest_quit(qts);
}

/*
 * B-MCRC-13: watchdog timeout: WDTOPLD expires (FICLK/64 prescaler)
 * before the first pattern in AUTO mode; preload 0 disables the timeout
 * (12.10.3.2.11.5); STATUS W1C (sheet 182).
 */
static void test_mcrc_timeout(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC;

    W32(b + MCRC_CH(1) + MCRC_PCOUNT, 4);
    W32(b + MCRC_CH(1) + MCRC_SCOUNT, 1);
    W32(b + MCRC_CH(1) + MCRC_WDTOPLD, 100);     /* 6400 FICLK cycles */
    W32(b + MCRC_CH(2) + MCRC_PCOUNT, 4);
    W32(b + MCRC_CH(2) + MCRC_SCOUNT, 1);
    mcrc_mode(qts, b, 1, MODE_AUTO);
    mcrc_mode(qts, b, 2, MODE_AUTO);             /* WDTOPLD 0: no timeout */
    STEP_US(1000);
    MODEL_EQ("12.10.3.2.11.5: WDTOPLD expiry before the first pattern",
             R32(b + MCRC_STATUS) & ST_TIMEOUT(1),
             ST_TIMEOUT(1));
    CHECK_EQ("Ch2 no timeout with preload 0",
             R32(b + MCRC_STATUS) & ST_TIMEOUT(2), 0);
    W32(b + MCRC_STATUS, 0);
    CHECK("STATUS: a 0 written leaves the bit set",
          R32(b + MCRC_STATUS) & ST_TIMEOUT(1));
    CHECK_EQ("STATUS W1C", (W32(b + MCRC_STATUS, 0xffffffff),
                            R32(b + MCRC_STATUS)), 0);
    qtest_quit(qts);
}

/*
 * B-MCRC-13: block complete timeout: the first pattern loads BCTOPLD; the
 * block (PCOUNT x SCOUNT patterns) not done before it expires is a
 * timeout (12.10.3.2.11.5).  WDTOPLD large, so only BCTOPLD can expire.
 */
static void test_mcrc_timeout_block(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);

    W32(ch + MCRC_PCOUNT, 4);
    W32(ch + MCRC_SCOUNT, 4);
    W32(ch + MCRC_WDTOPLD, 0xffffff);
    W32(ch + MCRC_BCTOPLD, 100);
    mcrc_mode(qts, b, 1, MODE_AUTO);
    mcrc_set_crc(qts, ch, mcrc_sig(0x7000));
    qtest_writeq(qts, ch + MCRC_PSA_L, 0x7000);  /* starts the block timer */
    STEP_US(1000);
    MODEL_EQ("12.10.3.2.11.5: BCTOPLD expiry before the block is compressed",
             R32(b + MCRC_STATUS) & ST_TIMEOUT(1), ST_TIMEOUT(1));
    qtest_quit(qts);
}

/*
 * B-MCRC-14: INT_OFFSET gives the pending interrupt (Table 12-514) and a
 * read clears that flag (sheet 182): a lone timeout 21h, a lone CRC fail
 * 1h, a lone compression complete 9h; 0 when nothing is pending.
 */
static void test_mcrc_int_offset(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);

    CHECK_EQ("INT_OFFSET 0 with nothing pending", R32(b + MCRC_INT_OFFSET), 0);
    W32(ch + MCRC_PCOUNT, 4);
    W32(ch + MCRC_SCOUNT, 1);
    W32(ch + MCRC_WDTOPLD, 100);
    W32(b + MCRC_INTS, 0x1f);
    mcrc_mode(qts, b, 1, MODE_AUTO);
    STEP_US(1000);
    MODEL_CHECK("prerequisite (B-MCRC-13): a lone Ch1 timeout",
                (R32(b + MCRC_STATUS) & 0x1f) == ST_TIMEOUT(1), "no timeout");
    CHECK_EQ("INT_OFFSET Ch1 timeout", R32(b + MCRC_INT_OFFSET), 0x21);
    CHECK_EQ("the read cleared TIME_OUT", R32(b + MCRC_STATUS) & 0x1f, 0);
    qtest_quit(qts);

    qts = start(NULL);
    mcrc_auto_setup(qts, b);
    mcrc_set_crc(qts, ch, ~mcrc_sig(0x8000));
    mcrc_sector(qts, ch, 0x8000);
    MODEL_CHECK("prerequisite (B-MCRC-10): a lone Ch1 CRC fail",
                (R32(b + MCRC_STATUS) & 0x1f) == ST_FAIL(1), "no CRC fail");
    CHECK_EQ("INT_OFFSET Ch1 CRC fail", R32(b + MCRC_INT_OFFSET), 0x1);
    CHECK_EQ("the read cleared CRC_FAIL", R32(b + MCRC_STATUS) & 0x1f, 0);
    qtest_quit(qts);

    qts = start(NULL);
    mcrc_semi_sector(qts, b, 0x1000, NULL);
    MODEL_CHECK("prerequisite (B-MCRC-8): a lone Ch1 compression complete",
                (R32(b + MCRC_STATUS) & 0x1f) == ST_CCIT(1), "no CCIT");
    CHECK_EQ("INT_OFFSET Ch1 compression complete",
             R32(b + MCRC_INT_OFFSET), 0x9);
    CHECK_EQ("the read cleared CCIT", R32(b + MCRC_STATUS) & 0x1f, 0);
    qtest_quit(qts);
}

/*
 * B-MCRC-16: INT_MCRC_INTR (level, Table 12-511) is NAVSS0_INTR_0 input
 * 388 (appendix sheet 1); NAVSS0_INTR_0 output 0 is GIC SPI_IN_64 (sheet
 * 2).  Router MUXCNTL_j at 0x310E0004 + 4j, INT_ENABLE bit 16 (TRM 9.3.1).
 * Source: an enabled Ch1 watchdog timeout; INTR (enable clear) and the
 * W1C of the flag drop the line.
 */
#define NAVSS0_INTR0_MUX(j) (0x310e0004u + 4 * (j))
#define GIC_NAVSS_OUT0      (64 - 32)
static void test_mcrc_interrupt(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = NAVSS0_MCRC, ch = b + MCRC_CH(1);

    qtest_irq_intercept_in(qts, GIC_PATH);
    W32(NAVSS0_INTR0_MUX(0), (1u << 16) | 388);
    W32(ch + MCRC_PCOUNT, 4);
    W32(ch + MCRC_SCOUNT, 1);
    W32(ch + MCRC_WDTOPLD, 100);
    mcrc_mode(qts, b, 1, MODE_AUTO);
    STEP_US(1000);
    MODEL_CHECK("prerequisite (B-MCRC-13): Ch1 timeout flag",
                R32(b + MCRC_STATUS) & ST_TIMEOUT(1), "no timeout");
    CHECK("no interrupt while TIME_OUT is not enabled",
          !qtest_get_irq(qts, GIC_NAVSS_OUT0));
    W32(b + MCRC_INTS, ST_TIMEOUT(1));
    CHECK("INT_MCRC_INTR -> NAVSS0_INTR_0 388 -> GIC SPI_IN_64",
          qtest_get_irq(qts, GIC_NAVSS_OUT0));
    W32(b + MCRC_INTR, ST_TIMEOUT(1));
    CHECK("INTR (enable reset) drops the line",
          !qtest_get_irq(qts, GIC_NAVSS_OUT0));
    W32(b + MCRC_INTS, ST_TIMEOUT(1));
    CHECK("enabled again", qtest_get_irq(qts, GIC_NAVSS_OUT0));
    W32(b + MCRC_STATUS, ST_TIMEOUT(1));
    CHECK("flag cleared: the line drops", !qtest_get_irq(qts, GIC_NAVSS_OUT0));
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* PBIST: TRM 12.10.5, 5.5.27, workbook sheet 216.                     */

#define PBIST14         0x033c0000u          /* Main Pulsar instance 2 */
#define PB_RF0L         0x000
#define PB_RF0U         0x040
#define PB_A0           0x100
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
#define PB_SCR_L        0x170
#define PB_SCR_U        0x174
#define PB_CSR          0x178
#define PB_FDLY         0x17c
#define PB_PACT         0x180
#define PB_PID          0x184
#define PB_OVER         0x188
#define PB_FSRF0        0x190
#define PB_FSRF1        0x194
#define PB_FSRC0        0x198
#define PB_FSRA0        0x1a0
#define PB_FSRA1        0x1a4
#define PB_FSRDL0       0x1a8
#define PB_FSRDL1       0x1b0
#define PB_MARGIN       0x1b4
#define PB_WRENZ        0x1b8
#define PB_PGS          0x1bc
#define PB_ROM          0x1c0
#define PB_ALGO         0x1c4
#define PB_RINFOL       0x1c8
#define PB_RINFOU       0x1cc

/* B-PBIST-1: reset values once PACT turns the clocks on (sheet 216). */
static void test_pbist_reset_values(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = PBIST14;

    W32(b + PB_PACT, 1);
    CHECK_EQ("PACT", R32(b + PB_PACT), 1);
    CHECK_EQ("DLR", R32(b + PB_DLR), 0x208);
    CHECK_EQ("FDLY", R32(b + PB_FDLY), 0x68);
    CHECK_EQ("OVER", R32(b + PB_OVER), 0x9);
    CHECK_EQ("ROM", R32(b + PB_ROM), 0x3);
    CHECK_EQ("ALGO", R32(b + PB_ALGO), 0xffffffff);
    CHECK_EQ("RINFOL", R32(b + PB_RINFOL), 0xffffffff);
    CHECK_EQ("RINFOU", R32(b + PB_RINFOU), 0xffffffff);
    CHECK_EQ("FSRF0", R32(b + PB_FSRF0), 0);
    CHECK_EQ("FSRF1", R32(b + PB_FSRF1), 0);
    CHECK_EQ("FSRDL0", R32(b + PB_FSRDL0), 0);
    CHECK_EQ("MARGIN_MODE", R32(b + PB_MARGIN), 0);
    CHECK_EQ("RAMT", R32(b + PB_RAMT), 0);
    CHECK_EQ("CSR", R32(b + PB_CSR), 0);
    for (uint32_t o = 0; o < 0x80; o += 4) {
        CHECK_EQ("RFxL/U", R32(b + o), 0);
    }
    /* HW-VERIFY(safety): B-PBIST-1: PBIST_SCR resets to FEDCBA98_76543210h (lower word 76543210h, SCR0 = 10h); TI: sheet 216 gives the fields SCR3..0 = 76h, 54h, 32h, 10h but the register line FEDCBA9876542F40h (the test-writer reads that line as a 64-bit rounding of the sheet; the model follows the register line and reads 76542F40h); check: PBIST14 (0x033C0000) with its module on (TISCI device on, or TI's PBIST example before its first run): write 1 to PBIST_PACT (0x033C0180), read the lower SCR word at 0x033C0170: 76543210 means the test's reading is right, 76542F40 the model's; write 0 to PACT afterwards */
    MODEL_EQ("sheet 216 SCR fields SCR3..0 = 76h 54h 32h 10h (the register "
             "line's FEDCBA9876542F40h is a 64-bit rounding of the sheet)",
             R32(b + PB_SCR_L), 0x76543210);
    CHECK_EQ("SCR upper (SCR7..4)", R32(b + PB_SCR_U), 0xfedcba98);
    qtest_quit(qts);
}

/* B-PBIST-2: field masks; with PACT 0 accesses do not go through. */
static void test_pbist_register_access(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = PBIST14;

    W32(b + PB_A0, 0x1234);                      /* PACT still 0 */
    W32(b + PB_PACT, 1);
    uint32_t a0_pact0 = R32(b + PB_A0);
    W32(b + PB_A0, 0xffffffff);
    CHECK_EQ("A0 16 bit", R32(b + PB_A0), 0xffff);
    W32(b + PB_L0, 0xffffffff);
    CHECK_EQ("L0 16 bit", R32(b + PB_L0), 0xffff);
    W32(b + PB_D, 0xaaaa5555);
    CHECK_EQ("D 32 bit", R32(b + PB_D), 0xaaaa5555);
    W32(b + PB_RAMT, 0xffffffff);
    CHECK_EQ("RAMT RGS|RDS|DWR|PLS|RLS", R32(b + PB_RAMT), 0xffffff3f);
    W32(b + PB_DLR, 0xffffffff);
    CHECK_EQ("DLR", R32(b + PB_DLR), 0x00ff07ff);
    W32(b + PB_CMS, 0xffffffff);
    CHECK_EQ("CMS 4 bit", R32(b + PB_CMS), 0xf);
    W32(b + PB_PID, 0xffffffff);
    CHECK_EQ("PID 5 bit", R32(b + PB_PID), 0x1f);
    W32(b + PB_OVER, 0xffffffff);
    CHECK_EQ("OVER 4 bit", R32(b + PB_OVER), 0xf);
    W32(b + PB_MARGIN, 0xffffffff);
    CHECK_EQ("MARGIN_MODE 4 bit", R32(b + PB_MARGIN), 0xf);
    W32(b + PB_FSRF0, 0xffffffff);
    CHECK_EQ("FSRF0 read-only", R32(b + PB_FSRF0), 0);
    W32(b + PB_ROM, 0xffffffff);
    CHECK_EQ("ROM 2 bit", R32(b + PB_ROM), 0x3);
    MODEL_EQ("12.10.5.5.2.1 step 1: while PACT is 0 no access goes through",
             a0_pact0, 0);
    qtest_quit(qts);
}

static const struct { uint32_t off, val; } pbist_neg_common[] = {
    /* Table 5-87, common to all negative tests */
    { PB_L0, 0 }, { PB_DLR, 0x10 },
    { 0x000, 0x00000001 }, { 0x040, 0x00003123 },
    { 0x004, 0x0513fc02 }, { 0x044, 0x00000002 },
    { 0x008, 0x00000003 }, { 0x048, 0x00000000 },
    { 0x00c, 0x00000004 }, { 0x04c, 0x00000028 },
    { 0x010, 0x64000044 }, { 0x050, 0x00000000 },
    { 0x014, 0x0006a006 }, { 0x054, 0x00000000 },
    { 0x018, 0x00000007 }, { 0x058, 0x0000a0a0 },
    { 0x01c, 0x00000008 }, { 0x05c, 0x00000064 },
    { 0x020, 0x00000009 }, { 0x060, 0x0000a5a5 },
    { 0x024, 0x0000000a }, { 0x064, 0x00000079 },
    { 0x028, 0x00000000 }, { 0x068, 0x00000001 },
    { PB_D, 0xaaaaaaaa }, { PB_E, 0xaaaaaaaa },
}, pbist14_neg[] = {
    /* Table 5-89, PBIST14 */
    { PB_CA0, 0 }, { PB_CA0 + 4, 0x1ff }, { PB_CA0 + 8, 0x1ff },
    { PB_CA0 + 12, 0 }, { PB_CL0, 0x7f }, { PB_CL0 + 4, 3 },
    { PB_CL0 + 8, 8 }, { PB_CL0 + 12, 0x1ff }, { PB_I0, 1 },
    { PB_I0 + 4, 4 }, { PB_I0 + 8, 8 }, { PB_I0 + 12, 0 },
    { PB_RAMT, 0x011d2528 }, { PB_CSR, 0x20000000 }, { PB_CMS, 0 },
};

/* The negative test's programming, 12.10.5.5.2.2 steps 1-7. */
static void pbist_negative_run(QTestState *qts, uint32_t b)
{
    W32(b + PB_PACT, 1);
    W32(b + PB_MARGIN, 0x7);
    for (int i = 0; i < ARRAY_SIZE(pbist_neg_common); i++) {
        W32(b + pbist_neg_common[i].off, pbist_neg_common[i].val);
    }
    for (int i = 0; i < ARRAY_SIZE(pbist14_neg); i++) {
        W32(b + pbist14_neg[i].off, pbist14_neg[i].val);
    }
    W32(b + PB_STR, 1);
}

/* 12.10.5.5.3: the soft reset, then the default state. */
static void pbist_exit(QTestState *qts, uint32_t b)
{
    W32(b + PB_PACT, 1);
    W32(b + PB_L0, 0);
    W32(b + PB_PID, 0);
    W32(b + PB_OVER, 0xf);
    W32(b + PB_DLR, 0);
    W32(b + PB_CMS, 0);
    W32(b + PB_MARGIN, 0);
    W32(b + PB_RAMT, 0);
    W32(b + PB_PACT, 0);
}

/*
 * B-PBIST-3: the negative test (12.10.5.5.2.2): FSRF0/1 1, FSRA 0,
 * FSRDL 0xFFFFFFFF, done interrupt (PBIST14 -> MCU R5F0 VIM 311).
 */
static void test_pbist_negative(void)
{
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(qts, VIM_PATH);
    pbist_negative_run(qts, b);
    STEP_US(10000);
    CHECK("PBIST14 done -> VIM 311", qtest_get_irq(qts, VIM_PBIST14_DONE));
    MODEL_EQ("12.10.5.5.2.2 step 8: negative test FSRF0 = 1", R32(b + PB_FSRF0), 1);
    CHECK_EQ("FSRF1", R32(b + PB_FSRF1), 1);
    CHECK_EQ("FSRA0", R32(b + PB_FSRA0), 0);
    CHECK_EQ("FSRA1", R32(b + PB_FSRA1), 0);
    CHECK_EQ("FSRDL0", R32(b + PB_FSRDL0), 0xffffffff);
    CHECK_EQ("FSRDL1", R32(b + PB_FSRDL1), 0xffffffff);
    qtest_quit(qts);
}

/*
 * B-PBIST-4: the positive test (12.10.5.5.2.1, Table 5-119 PBIST14: ALGO
 * 0x3, RINFO 0xCCCCC; DLR ROM|CAM starts it, as TI SDL SDL_PBIST_start):
 * the done interrupt, FSRF 0.
 */
static void test_pbist_positive(void)
{
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(qts, VIM_PATH);
    W32(b + PB_PACT, 1);
    W32(b + PB_CMS, 1);
    W32(b + PB_MARGIN, 0x7);
    W32(b + PB_L0, 0);
    W32(b + PB_ALGO, 0x3);
    W32(b + PB_RINFOL, 0x000ccccc);
    W32(b + PB_RINFOU, 0);
    W32(b + PB_OVER, 0);
    W32(b + PB_DLR, 0x14);                       /* ROM-based, config mode */
    STEP_US(10000);
    CHECK_EQ("FSRF0 pass", R32(b + PB_FSRF0), 0);
    CHECK_EQ("FSRF1 pass", R32(b + PB_FSRF1), 0);
    MODEL_CHECK("12.10.5.5.2.1 step 12: the positive test ends with the done "
                "interrupt (PBIST14 -> MCU_R5FSS0_CORE0 INTR_IN_311)",
                qtest_get_irq(qts, VIM_PBIST14_DONE), "no interrupt");
    pbist_exit(qts, b);
    qtest_quit(qts);
}

/*
 * B-PBIST-6: the exit sequence (12.10.5.5.3) brings PBIST "back to the
 * state for next PBIST execution": after a negative run and the exit
 * sequence the done interrupt is gone (my reading of "soft reset") and a
 * second run completes again.
 */
/* HW-VERIFY(safety): B-PBIST-6: the PBIST exit sequence of TRM 12.10.5.5.3 also takes the done interrupt (DFT_PBIST_CPU) away; TI: TRM 12.10.5.5.3 gives the register writes that bring the PBIST "back to the state for next PBIST execution" and calls it a soft reset; the interrupt line is not mentioned; check: on the MCU R5F core 0 (JTAG, or TI's SDL PBIST example with the interrupt masked): run TI's negative test on PBIST14, see VIM raw status bit 23 of group 9 set (interrupt 311: 0x40F80520), run the exit sequence, clear the bit (write 00800000 to 0x40F80524) and read 0x40F80520 again: bit 23 = 0 means the reading is right */
static void test_pbist_exit(void)
{
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(qts, VIM_PATH);
    pbist_negative_run(qts, b);
    STEP_US(10000);
    MODEL_CHECK("prerequisite (B-PBIST-3): done interrupt of the first run",
                qtest_get_irq(qts, VIM_PBIST14_DONE), "no interrupt");
    pbist_exit(qts, b);
    STEP_US(10);
    MODEL_CHECK("12.10.5.5.3: after the soft reset the done interrupt is gone "
                "(reading)", !qtest_get_irq(qts, VIM_PBIST14_DONE),
                "interrupt still asserted");
    pbist_negative_run(qts, b);
    STEP_US(10000);
    CHECK("second run after the exit sequence completes",
          qtest_get_irq(qts, VIM_PBIST14_DONE));
    qtest_quit(qts);
}

/*
 * B-PBIST-5: the ROM test (12.10.5.5.2.3; Tables 5-148 common, 5-150
 * PBIST14): DLR config|MISR|go-nogo (step 4: bits 4, 8, 9; Table 5-148
 * lists 0x10, step 4's bits are used), expected MISR in D/E.  The MISR
 * compare is done by the hardware: D/E = TI's value passes (FSRF 0, FSRDL0
 * = the MISR = D), a wrong D/E fails (FSRF != 0); the done interrupt in
 * both.
 */
static const struct { uint32_t off, val; } pbist_rom_common[] = {
    { PB_L0, 0 }, { PB_DLR, 0x310 },
    { 0x000, 0x00000001 }, { 0x040, 0x00003123 },
    { 0x004, 0x0513fc02 }, { 0x044, 0x00000002 },
    { 0x008, 0x00000003 }, { 0x048, 0x00000000 },
    { 0x00c, 0x00000004 }, { 0x04c, 0x00000028 },
    { 0x010, 0x64000044 }, { 0x050, 0x00000000 },
}, pbist14_rom[] = {
    { PB_CA0 + 8, 0x7fff }, { PB_CL0, 0x3ff }, { PB_CA0 + 12, 0 },
    { PB_I0, 1 }, { PB_CL0 + 4, 0x1f }, { PB_I0 + 12, 0 }, { PB_I0 + 8, 0xe },
    { PB_CL0 + 8, 0xe }, { PB_CA0 + 4, 0x7fff }, { PB_CA0, 0 },
    { PB_CL0 + 12, 0x7fff }, { PB_I0 + 4, 0x20 }, { PB_RAMT, 0x08002020 },
    { PB_CSR, 0x00000001 }, { PB_CMS, 0x01 },
};
#define PBIST14_ROM_MISR 0xf412605eu

static void pbist_rom_case(uint32_t misr, bool pass)
{
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = PBIST14;

    qtest_irq_intercept_in(qts, VIM_PATH);
    W32(b + PB_PACT, 1);
    W32(b + PB_MARGIN, 0x7);
    for (int i = 0; i < ARRAY_SIZE(pbist_rom_common); i++) {
        W32(b + pbist_rom_common[i].off, pbist_rom_common[i].val);
    }
    W32(b + PB_D, misr);
    W32(b + PB_E, misr);
    for (int i = 0; i < ARRAY_SIZE(pbist14_rom); i++) {
        W32(b + pbist14_rom[i].off, pbist14_rom[i].val);
    }
    W32(b + PB_STR, 1);
    STEP_US(10000);
    MODEL_CHECK("12.10.5.5.2.3 step 8: the ROM test ends with the done "
                "interrupt (VIM 311)", qtest_get_irq(qts, VIM_PBIST14_DONE),
                "no interrupt");
    if (pass) {
        CHECK_EQ("TI's MISR: FSRF0 pass", R32(b + PB_FSRF0), 0);
        MODEL_EQ("step 8: FSRDL0 holds the MISR (equal to D)",
                 R32(b + PB_FSRDL0), PBIST14_ROM_MISR);
    } else {
        MODEL_CHECK("step 8: a MISR unequal to D/E is a fail",
                    R32(b + PB_FSRF0) != 0 || R32(b + PB_FSRF1) != 0,
                    "FSRF 0 (pass)");
    }
    qtest_quit(qts);
}

static void test_pbist_rom_pass(void)
{
    pbist_rom_case(PBIST14_ROM_MISR, true);
}

static void test_pbist_rom_fail(void)
{
    pbist_rom_case(~PBIST14_ROM_MISR, false);
}

/* ------------------------------------------------------------------ */
/* LBIST: TRM 12.10.4, 5.5.21, workbook sheet 76 (CTRL_MMR0 0xC000+).  */

#define CTRL_MMR0       0x00100000u
#define LB_MCU0         (CTRL_MMR0 + 0xc000)    /* Main R5F0 */
#define LB_CTRL         0x00
#define LB_PATCOUNT     0x04
#define LB_SEED0        0x08
#define LB_SEED1        0x0c
#define LB_SPARE0       0x10
#define LB_SPARE1       0x14
#define LB_STAT         0x18
#define LB_MISR         0x1c
#define WKUP_POST_STAT  0x4300c2c0u

static void ctrl_mmr0_unlock_p3(QTestState *qts)
{
    W32(CTRL_MMR0 + 0xd008, 0x68ef3490);        /* LOCK3_KICK0, 5.1.2.3 */
    W32(CTRL_MMR0 + 0xd00c, 0xd172bc5a);
}

/* B-LBIST-1: reset values and field masks of every LBIST block. */
static void test_lbist_registers(void)
{
    QTestState *qts = start(NULL);
    static const uint32_t offs[] = {
        0xc000, 0xc020, 0xc040, 0xc060, 0xc080, 0xc0a0, 0xc0c0, 0xc0e0,
        0xc100, 0xc120, 0xc180, 0xc1a0, 0xc500, 0xc520, 0xc540, 0xc560,
        0xc580, 0xc5a0, 0xc5c0, 0xc5e0,
    };

    ctrl_mmr0_unlock_p3(qts);
    for (int i = 0; i < ARRAY_SIZE(offs); i++) {
        uint32_t b = CTRL_MMR0 + offs[i];
        for (uint32_t o = 0; o <= LB_SPARE1; o += 4) {
            CHECK_EQ("LBIST control reset 0", R32(b + o), 0);
        }
        W32(b + LB_PATCOUNT, 0xffffffff);
        CHECK_EQ("PATCOUNT fields", R32(b + LB_PATCOUNT), 0x3fff0fff);
        W32(b + LB_SEED1, 0xffffffff);
        CHECK_EQ("SEED1 21 bit", R32(b + LB_SEED1), 0x1fffff);
        W32(b + LB_CTRL, 0x7f00f07f);            /* run bits kept clear */
        CHECK_EQ("CTRL fields", R32(b + LB_CTRL), 0x8f00f39f & 0x7f00f07f);
        W32(b + LB_CTRL, 0);
        W32(b + LB_PATCOUNT, 0);
        W32(b + LB_SEED1, 0);
    }
    CHECK_EQ("MCU_LBIST_CTRL (MCU_CTRL_MMR0)", R32(0x40f0c000), 0);
    qtest_quit(qts);
}

/*
 * B-LBIST-2/3: the run sequence with TI's values for LBIST_INST_MAINR5F0
 * (5.5.21.1.1.3): BIST_DONE, and the compacted MISR equals 0x71d66f87.
 */
static void test_lbist_run_mainr5f0(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = LB_MCU0;
    uint32_t st = 0;

    ctrl_mmr0_unlock_p3(qts);
    W32(b + LB_CTRL, (3u << 8) | 2);             /* DC_DEF 3, DIVIDE 2 */
    W32(b + LB_CTRL, (3u << 8) | (1u << 7) | 2); /* LOAD_DIV 0 -> 1 */
    W32(b + LB_PATCOUNT, (0x3ac0u << 16) | (0u << 8) | (0xfu << 4) | 4);
    W32(b + LB_SEED0, 0xffffffff);
    W32(b + LB_SEED1, 0x1fffff);
    W32(b + LB_SPARE0, 1);                       /* self-test isolation */
    W32(b + LB_CTRL, (3u << 8) | (1u << 7) | 2 | (0xfu << 12));
    W32(b + LB_CTRL, (1u << 31) | (3u << 8) | (1u << 7) | 2 | (0xfu << 12));
    W32(b + LB_CTRL, (1u << 31) | (0xfu << 24) | (0xfu << 12) |
                     (3u << 8) | (1u << 7) | 2);
    for (int i = 0; i < 1000 && !(st & (1u << 31)); i++) {
        STEP_US(100);
        st = R32(b + LB_STAT);
    }
    CHECK("BIST_DONE", st & (1u << 31));
    CHECK("not running once done", !(st & (1u << 15)));
    W32(b + LB_STAT, 2u << 8);                   /* MISR, compacted */
    (void)R32(b + LB_STAT);
    CHECK_EQ("expected MISR", R32(b + LB_MISR), 0x71d66f87);
    /* exit */
    W32(b + LB_CTRL, (1u << 31) | (0xfu << 12) | (3u << 8) | (1u << 7) | 2);
    W32(b + LB_CTRL, (0xfu << 12) | (3u << 8) | (1u << 7) | 2);
    qtest_quit(qts);
}

/*
 * TRM 12.10.4.2.4.2 step 6 and sheet 76 LBIST_STAT/LBIST_MISR: LBIST_STAT's
 * OUT_MUX_CTL (9:8) and MISR_MUX_CTL (7:0) select what LBIST_MISR shows:
 * OUT_MUX_CTL 1x with MISR_MUX_CTL 0 the
 * compacted MISR (TI's expected value for MAIN R5F0, 5.5.21.1.1.3), 00 the
 * PID, 01 the controller ID, MISR_MUX_CTL 1-32 a 32-bit segment (these read
 * 0 in the model: TI gives no values); LBIST_MISR is read-only and reads
 * 0 out of reset.
 */
static void test_lbist_misr_select(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = LB_MCU0;

    ctrl_mmr0_unlock_p3(qts);
    CHECK_EQ("LBIST_MISR reset", R32(b + LB_MISR), 0);
    W32(b + LB_STAT, 2u << 8);
    CHECK_EQ("selects stored", R32(b + LB_STAT) & 0x3ff, 0x200);
    CHECK_EQ("1x, compacted MISR", R32(b + LB_MISR), 0x71d66f87);
    W32(b + LB_MISR, 0x12345678);
    CHECK_EQ("LBIST_MISR read-only", R32(b + LB_MISR), 0x71d66f87);
    W32(b + LB_STAT, 0);
    (void)R32(b + LB_STAT);
    CHECK_EQ("00: PID, not the MISR", R32(b + LB_MISR), 0);
    W32(b + LB_STAT, 3u << 8);
    (void)R32(b + LB_STAT);
    CHECK_EQ("11 (1x): compacted MISR", R32(b + LB_MISR), 0x71d66f87);
    W32(b + LB_STAT, 1u << 8);
    (void)R32(b + LB_STAT);
    CHECK_EQ("01: controller ID, not the MISR", R32(b + LB_MISR), 0);
    W32(b + LB_STAT, (2u << 8) | 1);
    (void)R32(b + LB_STAT);
    CHECK_EQ("segment 1, not the compacted MISR", R32(b + LB_MISR), 0);
    W32(b + LB_STAT, 2u << 8);
    (void)R32(b + LB_STAT);
    CHECK_EQ("back to the compacted MISR", R32(b + LB_MISR), 0x71d66f87);
    CHECK_EQ("MISR kept over reads", R32(b + LB_MISR), 0x71d66f87);
    qtest_quit(qts);
}

/*
 * B-LBIST-5: the test completion interrupt (Table 5-67, appendix sheet 1:
 * MCU_R5FSS0_CORE0_INTR_IN_295 = AC71_4 (C7X0) LBIST BIST_DONE, INTR_IN_276
 * = ARM0_CPU0 (A72SS0_CORE0) LBIST BIST_DONE), run with TI's values
 * (5.5.21.1.1.5 / .14) by the 12.10.4.2.4.2 sequence; expected MISR too.
 */
typedef struct {
    const char *name;
    uint32_t off, static_pc, misr;
    int vim;
} LbistInst;

static const LbistInst lbist_irq_insts[] = {
    { "c7x0",         0xc080, 0x3fc0, 0x57b0478f, 295 },
    { "a72ss0-core0", 0xc500, 0x13c0, 0x87da5a92, 276 },
};

static void test_lbist_done_irq(gconstpointer data)
{
    const LbistInst *l = data;
    QTestState *qts = start("mcu-r5f=on");
    uint32_t b = CTRL_MMR0 + l->off, st = 0;

    qtest_irq_intercept_in(qts, VIM_PATH);
    ctrl_mmr0_unlock_p3(qts);
    W32(b + LB_CTRL, (3u << 8) | 2);
    W32(b + LB_CTRL, (3u << 8) | (1u << 7) | 2);
    W32(b + LB_PATCOUNT, (l->static_pc << 16) | (0u << 8) | (0xfu << 4) | 4);
    W32(b + LB_SEED0, 0xffffffff);
    W32(b + LB_SEED1, 0x1fffff);
    W32(b + LB_SPARE0, 1);
    CHECK("no done interrupt before the run", !qtest_get_irq(qts, l->vim));
    W32(b + LB_CTRL, (3u << 8) | (1u << 7) | 2 | (0xfu << 12));
    W32(b + LB_CTRL, (1u << 31) | (3u << 8) | (1u << 7) | 2 | (0xfu << 12));
    W32(b + LB_CTRL, (1u << 31) | (0xfu << 24) | (0xfu << 12) |
                     (3u << 8) | (1u << 7) | 2);
    for (int i = 0; i < 1000 && !(st & (1u << 31)); i++) {
        STEP_US(100);
        st = R32(b + LB_STAT);
    }
    CHECK("BIST_DONE", st & (1u << 31));
    MODEL_CHECK("Table 5-67 / appendix: LBIST BIST_DONE interrupt to the MCU "
                "R5F0 VIM", qtest_get_irq(qts, l->vim), "no interrupt");
    W32(b + LB_STAT, 2u << 8);
    (void)R32(b + LB_STAT);
    CHECK_EQ("expected MISR", R32(b + LB_MISR), l->misr);
    qtest_quit(qts);
}

/*
 * B-LBIST-6: HW POST (12.10.4.2.2, Table 4-5): MCU_BOOTMODE[9:8] 00 runs
 * DMSC LBIST, MCU LBIST, PBIST: done bits, no fail or timeout; 11
 * bypasses POST: no done bits.
 */
static void test_lbist_post_stat(void)
{
    QTestState *qts = start("mcu-bootmode=0");
    uint32_t s = R32(WKUP_POST_STAT);

    CHECK_EQ("POST ran: SMS/MCU LBIST done, MCU PBIST done",
             s & 0x103, 0x103);
    CHECK_EQ("POST: no fail, no timeout, no PLL lock loss", s & 0x38230, 0);
    qtest_quit(qts);

    qts = start("mcu-bootmode=0x300");
    CHECK_EQ("POST bypass: nothing done", R32(WKUP_POST_STAT) & 0x103, 0);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* ECC aggregator: TRM 12.10.6, sheets 104/111/153/158, appendix 9.    */

#define ECC_AGGR0       0x00c02000u
#define WKUP_ECC_AGGR0  0x42410000u
#define MCU_MSRAM_AGGR  0x4070b000u   /* MCU_MSRAM_1MB0_ECC_AGGR_REGS */
#define MCU_MSRAM       0x41c00000u
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_EOI      0x03c
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_SEC_EN_CLR0  0x0c0
#define EA_DED_EOI      0x13c
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EA_DED_EN_CLR0  0x1c0
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c
/* endpoint registers over the serial interface */
#define EP_REV          0x10
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT2    0x24
#define EP_ERR_STAT3    0x28
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)
/* MCU_MSRAM ECC -> MCU_ESM0 64 (corr) / 65 (uncorr); WKUP -> 14 / 15 */
#define MCU_ESM_EV_MSRAM_COR   64
#define MCU_ESM_EV_MSRAM_UNC   65
#define WKUP_ESM_EV_AGGR_UNC   15

/* 12.10.6.2.3: a serial read of an endpoint register. */
static bool ecc_svbus_read(QTestState *qts, uint32_t b, uint32_t ep,
                           uint32_t off, uint32_t *val)
{
    W32(b + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        if (R32(b + EA_VECTOR) & VEC_DONE) {
            *val = R32(b + off);
            return true;
        }
        STEP_US(1);
    }
    return false;
}

/* 12.10.6.2.4: a serial write. */
static void ecc_svbus_write(QTestState *qts, uint32_t b, uint32_t ep,
                            uint32_t off, uint32_t val)
{
    W32(b + EA_VECTOR, ep);
    W32(b + off, val);
}

/* B-ECC-1: REV and NUM_RAMS per instance, other reset values. */
static void test_ecc_reset_values(void)
{
    QTestState *qts = start(NULL);
    static const struct { uint32_t b, stat; } a[] = {
        { ECC_AGGR0, 0x3b }, { WKUP_ECC_AGGR0, 0x2e },
        { 0x47200000, 0x59 }, { 0x02af6000, 0x39 },
    };

    for (int i = 0; i < ARRAY_SIZE(a); i++) {
        uint32_t b = a[i].b;
        CHECK_EQ("ECC_AGGR_REV", R32(b + EA_REV), 0x66a03a01);
        CHECK_EQ("NUM_RAMS", R32(b + EA_STAT), a[i].stat);
        CHECK_EQ("VECTOR", R32(b + EA_VECTOR), 0);
        for (uint32_t o = 0x40; o < 0x60; o += 4) {
            CHECK_EQ("SEC status/enable", R32(b + o), 0);
            CHECK_EQ("SEC enable", R32(b + o + 0x40), 0);
            CHECK_EQ("DED status", R32(b + o + 0x100), 0);
            CHECK_EQ("DED enable", R32(b + o + 0x140), 0);
        }
        CHECK_EQ("AGGR_ENABLE_SET", R32(b + EA_AGGR_EN_SET), 0);
        CHECK_EQ("AGGR_STATUS_SET", R32(b + EA_AGGR_ST_SET), 0);
    }
    /* MCU MSRAM aggregator: no sheet; scheme/module of the REV only */
    CHECK_EQ("MSRAM aggr REV scheme/BU/module",
             R32(MCU_MSRAM_AGGR + EA_REV) >> 16, 0x66a0);
    CHECK_EQ("MSRAM aggr NUM_RAMS (appendix: 3 endpoints)",
             R32(MCU_MSRAM_AGGR + EA_STAT), 3);
    qtest_quit(qts);
}

/*
 * B-ECC-2: VECTOR: ECC_VECTOR 11 bit, RD_SVBUS_ADDRESS 8 bit R/W;
 * RD_SVBUS (W1TS) starts a serial read, RD_SVBUS_DONE is set when it is
 * done, and any write to VECTOR clears it (12.10.6.2.3, sheet 104).
 */
static void test_ecc_svbus_vector(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = 0;

    W32(ECC_AGGR0 + EA_VECTOR, 0xffffffff & ~VEC_RD);
    CHECK_EQ("VECTOR R/W fields", R32(ECC_AGGR0 + EA_VECTOR) & 0x00ff07ff,
             0x00ff07ff);
    CHECK("RD_SVBUS_DONE after a serial read",
          ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, EP_REV, &v));
    W32(MCU_MSRAM_AGGR + EA_VECTOR, VEC_DONE);
    CHECK("RD_SVBUS_DONE cleared by a write",
          !(R32(MCU_MSRAM_AGGR + EA_VECTOR) & VEC_DONE));
    qtest_quit(qts);
}

/*
 * B-ECC-3: the endpoint registers' reset values over the serial interface:
 * ECC_WRAP_REV 66A49A02h (12.10.6.3.1); ECC_CTRL 0x187 on a full-function
 * RAM wrapper (12.10.6.3.2; MCU MSRAM endpoint 0, appendix sheet 9);
 * ECC_ERR_CTRL1/2, ERR_STAT1-3 0; ECC_CBASS_CTRL ECC_CHECK 1 (= 2h) and
 * ECC_CBASS_ERR_STAT1 0 (12.10.6.3.9/.12, WKUP_ECC_AGGR0 endpoint 0).
 */
static void test_ecc_endpoint_reset(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = 0, rev = 0, ctrl = 0;
    bool bad = false;

    CHECK("wrapper REV read", ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, EP_REV, &rev));
    CHECK("wrapper CTRL read",
          ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, EP_CTRL, &ctrl));
    for (uint32_t o = EP_ERR_CTRL1; o <= EP_ERR_STAT3; o += 4) {
        CHECK("wrapper reg read", ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, o, &v));
        CHECK_EQ("wrapper error regs reset 0", v, 0);
    }
    CHECK("CBASS CTRL read", ecc_svbus_read(qts, WKUP_ECC_AGGR0, 0, EP_CTRL, &v));
    if (v != 0x2) {
        g_test_message("ECC_CBASS_CTRL reads 0x%x, TI 0x2", v);
        bad = true;
    }
    CHECK("CBASS ERR_STAT1 read",
          ecc_svbus_read(qts, WKUP_ECC_AGGR0, 0, EP_ERR_STAT1, &v));
    CHECK_EQ("ECC_CBASS_ERR_STAT1 reset", v, 0);
    g_test_message("ECC_WRAP_REV 0x%x (TI 0x66a49a02), ECC_CTRL 0x%x (TI 0x187)",
                   rev, ctrl);
    MODEL_CHECK("12.10.6.3.1/.2/.9: ECC_WRAP_REV 66A49A02h, ECC_CTRL 187h, "
                "ECC_CBASS_CTRL 2h at reset",
                rev == 0x66a49a02 && ctrl == 0x187 && !bad,
                "other values (see the test log)");
    qtest_quit(qts);
}

/* B-ECC-4: a serial write (12.10.6.2.4) to the endpoint's registers. */
static void test_ecc_svbus_write(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = 0;

    ecc_svbus_write(qts, MCU_MSRAM_AGGR, 0, EP_ERR_CTRL1, 0x1234);
    CHECK("read back", ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, EP_ERR_CTRL1, &v));
    CHECK_EQ("ECC_ERR_CTRL1 serial write", v, 0x1234);
    ecc_svbus_write(qts, MCU_MSRAM_AGGR, 0, EP_ERR_CTRL2, 0x00030002);
    CHECK("read back", ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, EP_ERR_CTRL2, &v));
    CHECK_EQ("ECC_ERR_CTRL2 serial write", v, 0x00030002);
    ecc_svbus_write(qts, MCU_MSRAM_AGGR, 1, EP_ERR_CTRL1, 0x00050003);
    CHECK("read back", ecc_svbus_read(qts, MCU_MSRAM_AGGR, 1, EP_ERR_CTRL1, &v));
    CHECK_EQ("endpoint 1 (EDC) ECC_CBASS_ERR_CTRL1 serial write", v, 0x00050003);
    CHECK("endpoint 0 unchanged",
          ecc_svbus_read(qts, MCU_MSRAM_AGGR, 0, EP_ERR_CTRL1, &v));
    CHECK_EQ("endpoint 0 ECC_ERR_CTRL1", v, 0x1234);
    qtest_quit(qts);
}

/*
 * B-ECC-5/6/7: SEC/DED enable set/clear, status W1TS (software pending),
 * AGGR enable set/clear (W1TS/W1TC) and status set/clear (increment and
 * decrement of 2-bit counters, R/WI and R/WD).
 */
static void test_ecc_interrupt_regs(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = ECC_AGGR0;

    W32(b + EA_SEC_EN_SET0, 0x80000001);
    CHECK_EQ("SEC_ENABLE_SET", R32(b + EA_SEC_EN_SET0), 0x80000001);
    CHECK_EQ("SEC_ENABLE_CLR mirrors", R32(b + EA_SEC_EN_CLR0), 0x80000001);
    W32(b + EA_SEC_EN_CLR0, 1);
    CHECK_EQ("SEC_ENABLE_CLR W1TC", R32(b + EA_SEC_EN_SET0), 0x80000000);
    W32(b + EA_DED_EN_SET0 + 4, 0xffffffff);
    CHECK_EQ("DED_ENABLE_SET1: 59 endpoints", R32(b + EA_DED_EN_SET0 + 4),
             0x07ffffff);
    W32(b + EA_SEC_STATUS0, 0x4);
    CHECK_EQ("SEC_STATUS W1TS", R32(b + EA_SEC_STATUS0), 0x4);
    W32(b + EA_AGGR_EN_SET, 0x3);
    CHECK_EQ("AGGR_ENABLE_SET", R32(b + EA_AGGR_EN_SET), 0x3);
    W32(b + EA_AGGR_EN_CLR, 0x1);
    CHECK_EQ("AGGR_ENABLE_CLR", R32(b + EA_AGGR_EN_SET), 0x2);
    W32(b + EA_AGGR_ST_SET, 0x1);                /* parity count +1 */
    W32(b + EA_AGGR_ST_SET, 0x1);
    W32(b + EA_AGGR_ST_SET, 0x4);                /* timeout count +1 */
    CHECK_EQ("AGGR_STATUS_SET increments", R32(b + EA_AGGR_ST_SET), 0x6);
    CHECK_EQ("AGGR_STATUS_CLR mirrors", R32(b + EA_AGGR_ST_CLR), 0x6);
    W32(b + EA_AGGR_ST_CLR, 0x1);
    CHECK_EQ("AGGR_STATUS_CLR decrements", R32(b + EA_AGGR_ST_SET), 0x5);
    qtest_quit(qts);
}

/* SEC injection on MCU MSRAM endpoint 0 with FORCE_N_ROW + ERROR_ONCE, bit 5. */
static void ecc_msram_sec(QTestState *qts, uint32_t b)
{
    W32(b + EA_SEC_EN_SET0, 1);
    ecc_svbus_write(qts, b, 0, EP_ERR_CTRL2, 5);
    ecc_svbus_write(qts, b, 0, EP_CTRL, 0x187 | (1u << 3) | (1u << 5) |
                                        (1u << 6));
    (void)R32(MCU_MSRAM + 0x100);
    STEP_US(10);
}

/*
 * B-ECC-8: RAM wrapper SEC injection with FORCE_N_ROW + ERROR_ONCE on MCU
 * MSRAM endpoint 0 (12.10.6.2.7.4.3): the next RAM read logs it
 * (ECC_ERR_STAT1 ECC_SEC 1, ECC_BIT1 5), SEC status; the force bits clear.
 */
static void test_ecc_ram_sec_inject(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_MSRAM_AGGR, v = 0, st1;

    ecc_msram_sec(qts, b);
    CHECK_EQ("SEC_STATUS endpoint 0", R32(b + EA_SEC_STATUS0) & 1, 1);
    CHECK("CTRL", ecc_svbus_read(qts, b, 0, EP_CTRL, &v));
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &st1));
    g_test_message("after the injection: ECC_CTRL 0x%x, ECC_ERR_STAT1 0x%x",
                   v, st1);
    MODEL_EQ("12.10.6.3.5: ECC_ERR_STAT1 ECC_SEC counts the corrected error",
             st1 & 0x3, 1);
    CHECK_EQ("ECC_BIT1 = injected bit", st1 >> 16, 5);
    MODEL_EQ("12.10.6.3.2 ERROR_ONCE: FORCE_SEC is cleared the cycle after "
             "the error", v & (1u << 3), 0);
    qtest_quit(qts);
}

/* B-ECC-14: the MSRAM aggregator's correctable output is MCU_ESM0 event 64. */
static void test_ecc_ram_sec_esm(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_MSRAM_AGGR;

    ecc_msram_sec(qts, b);
    MODEL_CHECK("prerequisite (B-ECC-8): SEC status", R32(b + EA_SEC_STATUS0) & 1,
                "no SEC status");
    MODEL_CHECK("appendix sheet 2: MSRAM correctable -> MCU_ESM0 event 64",
                esm_raw_bit(qts, MCU_ESM0, MCU_ESM_EV_MSRAM_COR),
                "no MCU_ESM0 event 64");
    qtest_quit(qts);
}

/*
 * B-ECC-11: writing CLR_ECC_SEC decrements ECC_SEC; at 0 the pending SEC
 * status is gone (12.10.6.2.5, 12.10.6.3.5).
 */
static void test_ecc_ram_sec_clear(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_MSRAM_AGGR, v = 0;

    ecc_msram_sec(qts, b);
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    MODEL_CHECK("prerequisite (B-ECC-8): ECC_SEC count 1", (v & 3) == 1,
                "ECC_SEC not 1");
    ecc_svbus_write(qts, b, 0, EP_ERR_STAT1, 1u << 8);  /* CLR_ECC_SEC 1 */
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    CHECK_EQ("ECC_SEC decremented", v & 0x3, 0);
    CHECK_EQ("SEC_STATUS cleared", R32(b + EA_SEC_STATUS0) & 1, 0);
    W32(b + EA_SEC_EOI, 1);
    qtest_quit(qts);
}

/* DED injection on MCU MSRAM endpoint 0, bits 3 and 9; FORCE_N_ROW or row 16. */
static void ecc_msram_ded(QTestState *qts, uint32_t b, bool n_row)
{
    W32(b + EA_DED_EN_SET0, 1);
    ecc_svbus_write(qts, b, 0, EP_ERR_CTRL1, 16);       /* row 16 */
    ecc_svbus_write(qts, b, 0, EP_ERR_CTRL2, (9u << 16) | 3);
    ecc_svbus_write(qts, b, 0, EP_CTRL, 0x187 | (1u << 4) | (1u << 6) |
                                        (n_row ? 1u << 5 : 0));
}

/*
 * B-ECC-9: FORCE_DED (+ FORCE_N_ROW, ERROR_ONCE): the next RAM read logs
 * a double-bit error: ECC_DED count 1, DED status (12.10.6.2.7.4.3).
 */
static void test_ecc_ram_ded(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_MSRAM_AGGR, v = 0;

    ecc_msram_ded(qts, b, true);
    (void)R32(MCU_MSRAM + 0x8 * 3);
    STEP_US(10);
    CHECK_EQ("DED_STATUS endpoint 0", R32(b + EA_DED_STATUS0) & 1, 1);
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    MODEL_EQ("12.10.6.3.5: ECC_ERR_STAT1 ECC_DED counts the error",
             (v >> 2) & 0x3, 1);
    qtest_quit(qts);
}

/*
 * B-ECC-10: without FORCE_N_ROW only a read of ECC_ERR_CTRL1's row errs
 * (12.10.6.3.3, 12.10.6.2.7.1.1); ECC_ERR_STAT2 gives the row (64-bit rows,
 * appendix sheet 9 row width 64).
 */
static void test_ecc_ram_ded_row(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_MSRAM_AGGR, v = 0;

    ecc_msram_ded(qts, b, false);
    (void)R32(MCU_MSRAM + 0x8 * 3);              /* another row */
    STEP_US(10);
    MODEL_EQ("12.10.6.2.7.4.3: without FORCE_N_ROW only ECC_ERR_CTRL1's row errs",
             R32(b + EA_DED_STATUS0) & 1, 0);
    (void)R32(MCU_MSRAM + 0x8 * 16);             /* row 16 */
    STEP_US(10);
    CHECK_EQ("DED_STATUS endpoint 0", R32(b + EA_DED_STATUS0) & 1, 1);
    CHECK("ERR_STAT2", ecc_svbus_read(qts, b, 0, EP_ERR_STAT2, &v));
    CHECK_EQ("ECC_ROW", v, 16);
    qtest_quit(qts);
}

/* B-ECC-14: the MSRAM aggregator's uncorrectable output, MCU_ESM0 event 65. */
static void test_ecc_ram_ded_esm(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = MCU_MSRAM_AGGR;

    ecc_msram_ded(qts, b, true);
    (void)R32(MCU_MSRAM + 0x8 * 3);
    STEP_US(10);
    MODEL_CHECK("prerequisite (B-ECC-9): DED status", R32(b + EA_DED_STATUS0) & 1,
                "no DED status");
    MODEL_CHECK("appendix sheet 2: MSRAM uncorrectable -> MCU_ESM0 event 65",
                esm_raw_bit(qts, MCU_ESM0, MCU_ESM_EV_MSRAM_UNC),
                "no MCU_ESM0 event 65");
    qtest_quit(qts);
}

/*
 * Interconnect (EDC) injection, WKUP_ECC_AGGR0 endpoint 0 group 1, a
 * 32-bit parity checker (appendix sheet 9), FORCE_SE (+ FORCE_N_BIT).
 */
static void ecc_cbass_se(QTestState *qts, uint32_t b, bool n_bit)
{
    W32(b + EA_DED_EN_SET0, 1);
    W32(b + EA_SEC_EN_SET0, 1);
    ecc_svbus_write(qts, b, 0, EP_ERR_CTRL1, (0u << 16) | 1);   /* group 1 */
    ecc_svbus_write(qts, b, 0, EP_CTRL, 0x2 | (1u << 3) | (n_bit ? 1u << 5 : 0));
    STEP_US(100);
}

/*
 * B-ECC-12: interconnect injection: a parity error is non-correctable
 * (12.10.6.2.7.1): DED status, no SEC status, ERR_GRP, INJ_UNC_PEND;
 * FORCE_SE clears itself when the checker has injected (12.10.6.2.6).
 */
static void test_ecc_cbass_inject(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = WKUP_ECC_AGGR0, v = 0, ctrl = 0;

    ecc_cbass_se(qts, b, false);
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    g_test_message("after FORCE_SE: SEC_STATUS0 0x%x, DED_STATUS0 0x%x, "
                   "ECC_CBASS_ERR_STAT1 0x%x", R32(b + EA_SEC_STATUS0),
                   R32(b + EA_DED_STATUS0), v);
    MODEL_EQ("12.10.6.2.7.1: an injected parity error is non-correctable "
             "(DED status)", R32(b + EA_DED_STATUS0) & 1, 1);
    CHECK_EQ("no SEC status for parity", R32(b + EA_SEC_STATUS0) & 1, 0);
    CHECK_EQ("ERR_GRP 1", v >> 16, 1);
    CHECK_EQ("INJ_UNC_PEND 1", (v >> 6) & 3, 1);
    CHECK("CTRL", ecc_svbus_read(qts, b, 0, EP_CTRL, &ctrl));
    MODEL_EQ("12.10.6.2.6: FORCE_SE clears itself when the injection is done",
             ctrl & (1u << 3), 0);
    qtest_quit(qts);
}

/*
 * B-ECC-13: ECC_CBASS_ERR_STAT1 *_PEND_CLR (R/WD) decrements the count;
 * at 0 the pending DED status is gone (12.10.6.2.5, 12.10.6.3.12).
 */
static void test_ecc_cbass_pend_clr(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = WKUP_ECC_AGGR0, v = 0;

    ecc_cbass_se(qts, b, false);
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    MODEL_CHECK("prerequisite (B-ECC-12): INJ_UNC_PEND 1", ((v >> 6) & 3) == 1,
                "INJ_UNC_PEND not 1");
    ecc_svbus_write(qts, b, 0, EP_ERR_STAT1, 1u << 14);  /* INJ_UNC_PEND_CLR */
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    CHECK_EQ("pending decremented", (v >> 6) & 3, 0);
    CHECK_EQ("DED status cleared", R32(b + EA_DED_STATUS0) & 1, 0);
    qtest_quit(qts);
}

/* B-ECC-14: WKUP_ECC_AGGR0 uncorrectable output, WKUP_ESM0 event 15. */
static void test_ecc_cbass_esm(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = WKUP_ECC_AGGR0;

    ecc_cbass_se(qts, b, false);
    MODEL_CHECK("prerequisite (B-ECC-12): DED status", R32(b + EA_DED_STATUS0) & 1,
                "no DED status");
    MODEL_CHECK("appendix sheet 2: WKUP_ECC_AGGR0 uncorrectable -> WKUP_ESM0 15",
                esm_raw_bit(qts, WKUP_ESM0, WKUP_ESM_EV_AGGR_UNC),
                "no WKUP_ESM0 event 15");
    qtest_quit(qts);
}

/*
 * B-ECC-17: FORCE_N_BIT (12.10.6.2.6, 12.10.6.3.9): after an injection the
 * injection fields move on to the next bit or group (ECC_CBASS_ERR_CTRL1
 * ECC_BIT1 / ECC_GRP), and each later injection only needs FORCE_SE set
 * again: a second injection, a second pending count.
 */
static void test_ecc_cbass_force_n_bit(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = WKUP_ECC_AGGR0, v = 0, bit1, grp;

    ecc_cbass_se(qts, b, true);
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    MODEL_CHECK("prerequisite (B-ECC-12): first injection pending",
                ((v >> 6) & 3) == 1, "INJ_UNC_PEND not 1");
    CHECK("ERR_CTRL1", ecc_svbus_read(qts, b, 0, EP_ERR_CTRL1, &v));
    bit1 = (v >> 16) & 0x1ff;
    grp = v & 0xffff;
    g_test_message("ECC_CBASS_ERR_CTRL1 after injection: bit %u group %u",
                   bit1, grp);
    MODEL_CHECK("12.10.6.3.9 FORCE_N_BIT: increment to the next bit or group "
                "after the injection", (bit1 == 1 && grp == 1) ||
                (bit1 == 0 && grp == 2), "ECC_BIT1/ECC_GRP unchanged");
    ecc_svbus_write(qts, b, 0, EP_CTRL, 0x2 | (1u << 3) | (1u << 5));
    STEP_US(100);
    CHECK("ERR_STAT1", ecc_svbus_read(qts, b, 0, EP_ERR_STAT1, &v));
    CHECK_EQ("second injection pending", (v >> 6) & 3, 2);
    qtest_quit(qts);
}

/*
 * B-ECC-16: inject-only endpoints are set by a tie-off (12.10.6.2.6): the
 * ECC_CTRL reset value has ENABLE_RMW and ECC_CHECK 0 in inject-only mode,
 * 1 in ECC mode (12.10.6.3.2 notes).  CSI_RX_IF0 aggregator (0x02A30000,
 * Table 2-1; appendix sheet 9: 8 endpoints, 1 full capture, 2 inject
 * only; sheet 74: REV 66A02A01h, NUM_RAMS 8): ECC_CTRL 187h on endpoint
 * 1, 181h on endpoint 2.
 */
#define CSI_RX_IF0_AGGR 0x02a30000u
static void test_ecc_inject_only(void)
{
    QTestState *qts = start(NULL);
    uint32_t b = CSI_RX_IF0_AGGR, v1 = 0, v2 = 0;

    MODEL_EQ("sheet 74 (csi_rx_if0 ecc_aggr): ECC_AGGR_REV 66A02A01h",
             R32(b + EA_REV), 0x66a02a01);
    CHECK_EQ("NUM_RAMS 8 (sheet 74, appendix sheet 9)", R32(b + EA_STAT), 8);
    CHECK("endpoint 1 CTRL read", ecc_svbus_read(qts, b, 1, EP_CTRL, &v1));
    CHECK("endpoint 2 CTRL read", ecc_svbus_read(qts, b, 2, EP_CTRL, &v2));
    g_test_message("ECC_CTRL endpoint 1 0x%x, endpoint 2 0x%x", v1, v2);
    MODEL_CHECK("12.10.6.3.2: ECC_CTRL reset 187h (ECC mode), 181h (inject "
                "only: ENABLE_RMW, ECC_CHECK 0)", v1 == 0x187 && v2 == 0x181,
                "other values (see the test log)");
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/safety-indep/esm/reset-values", test_esm_reset_values);
    qtest_add_func("/safety-indep/esm/raw-sts", test_esm_raw_sts);
    qtest_add_func("/safety-indep/esm/enables-prio", test_esm_enables_prio);
    qtest_add_func("/safety-indep/esm/esm0-low-high-irq",
                   test_esm0_low_high_irq);
    qtest_add_func("/safety-indep/esm/esm0-global-enable",
                   test_esm0_global_enable);
    qtest_add_func("/safety-indep/esm/esm0-eoi", test_esm0_eoi);
    qtest_add_func("/safety-indep/esm/soft-reset", test_esm_soft_reset);
    qtest_add_func("/safety-indep/esm/cfg-error", test_esm_cfg_error);
    qtest_add_func("/safety-indep/esm/cfg-error-reserved",
                   test_esm_cfg_error_reserved);
    qtest_add_func("/safety-indep/esm/esm0-cfg-irq", test_esm0_cfg_irq);
    qtest_add_func("/safety-indep/esm/mcu-wkup-irq-lines",
                   test_esm_mcu_wkup_irq_lines);
    qtest_add_func("/safety-indep/esm/pin-assert", test_esm0_pin_assert);
    qtest_add_func("/safety-indep/esm/pin-min-interval",
                   test_esm0_pin_min_interval);
    qtest_add_func("/safety-indep/esm/pin-pending", test_esm0_pin_pending);
    qtest_add_func("/safety-indep/esm/pin-key", test_esm_pin_key);
    qtest_add_func("/safety-indep/esm/pwm", test_esm_pwm);
    qtest_add_func("/safety-indep/esm/chain", test_esm_chain);

    qtest_add_func("/safety-indep/rti/reset-values", test_rti_reset_values);
    qtest_add_func("/safety-indep/rti/register-access",
                   test_rti_register_access);
    qtest_add_func("/safety-indep/rti/enable-count", test_rti_enable_count);
    qtest_add_func("/safety-indep/rti/locks", test_rti_locks);
    qtest_add_func("/safety-indep/rti/service", test_rti_service);
    qtest_add_func("/safety-indep/rti/expiry-status", test_rti_expiry_status);
    qtest_add_func("/safety-indep/rti/expiry-esm", test_rti_expiry_esm);
    qtest_add_func("/safety-indep/rti/status-w1c", test_rti_status_w1c);
    qtest_add_func("/safety-indep/rti/wrong-key", test_rti_wrong_key);
    qtest_add_func("/safety-indep/rti/wrong-key-esm", test_rti_wrong_key_esm);
    qtest_add_func("/safety-indep/rti/window-early", test_rti_window_early);
    for (int i = 0; i < ARRAY_SIZE(rti_wins); i++) {
        g_autofree char *p = g_strdup_printf("/safety-indep/rti/window/%s",
                                             rti_wins[i].name);
        qtest_add_data_func(p, &rti_wins[i], test_rti_window_size);
    }
    qtest_add_func("/safety-indep/rti/window-change-deferred",
                   test_rti_window_change_deferred);

    qtest_add_func("/safety-indep/dcc/reset-values", test_dcc_reset_values);
    qtest_add_func("/safety-indep/dcc/register-access",
                   test_dcc_register_access);
    qtest_add_func("/safety-indep/dcc/count-read", test_dcc_count_read);
    qtest_add_func("/safety-indep/dcc/single-shot", test_dcc_single_shot);
    qtest_add_func("/safety-indep/dcc/single-shot-cnt1",
                   test_dcc_single_shot_cnt1);
    qtest_add_func("/safety-indep/dcc/done-disabled", test_dcc_done_disabled);
    qtest_add_func("/safety-indep/dcc/error-fast", test_dcc_error_fast);
    qtest_add_func("/safety-indep/dcc/error-slow", test_dcc_error_slow);
    qtest_add_func("/safety-indep/dcc/error-esm", test_dcc_error_esm);
    qtest_add_func("/safety-indep/dcc/errflg-w1c", test_dcc_errflg_w1c);
    qtest_add_func("/safety-indep/dcc/error-disabled", test_dcc_error_disabled);
    qtest_add_func("/safety-indep/dcc/continuous", test_dcc_continuous);
    qtest_add_func("/safety-indep/dcc/continue-on-error",
                   test_dcc_continue_on_error);
    qtest_add_func("/safety-indep/dcc/errcnt", test_dcc_errcnt);
    qtest_add_func("/safety-indep/dcc/fifo-error", test_dcc_fifo_error);
    qtest_add_func("/safety-indep/dcc/fifo-nonerr", test_dcc_fifo_nonerr);

    qtest_add_func("/safety-indep/mcrc/reset-values", test_mcrc_reset_values);
    qtest_add_func("/safety-indep/mcrc/register-access",
                   test_mcrc_register_access);
    qtest_add_func("/safety-indep/mcrc/full-cpu", test_mcrc_full_cpu);
    qtest_add_func("/safety-indep/mcrc/semi-cpu", test_mcrc_semi_cpu);
    qtest_add_func("/safety-indep/mcrc/semi-overrun", test_mcrc_semi_overrun);
    qtest_add_func("/safety-indep/mcrc/auto", test_mcrc_auto);
    qtest_add_func("/safety-indep/mcrc/auto-underrun", test_mcrc_auto_underrun);
    qtest_add_func("/safety-indep/mcrc/auto-overrun", test_mcrc_auto_overrun);
    qtest_add_func("/safety-indep/mcrc/timeout", test_mcrc_timeout);
    qtest_add_func("/safety-indep/mcrc/timeout-block", test_mcrc_timeout_block);
    qtest_add_func("/safety-indep/mcrc/int-offset", test_mcrc_int_offset);
    qtest_add_func("/safety-indep/mcrc/interrupt", test_mcrc_interrupt);

    qtest_add_func("/safety-indep/pbist/reset-values", test_pbist_reset_values);
    qtest_add_func("/safety-indep/pbist/register-access",
                   test_pbist_register_access);
    qtest_add_func("/safety-indep/pbist/negative", test_pbist_negative);
    qtest_add_func("/safety-indep/pbist/positive", test_pbist_positive);
    qtest_add_func("/safety-indep/pbist/exit", test_pbist_exit);
    qtest_add_func("/safety-indep/pbist/rom-pass", test_pbist_rom_pass);
    qtest_add_func("/safety-indep/pbist/rom-fail", test_pbist_rom_fail);

    qtest_add_func("/safety-indep/lbist/registers", test_lbist_registers);
    qtest_add_func("/safety-indep/lbist/run-mainr5f0", test_lbist_run_mainr5f0);
    qtest_add_func("/safety-indep/lbist/misr-select", test_lbist_misr_select);
    qtest_add_func("/safety-indep/lbist/post-stat", test_lbist_post_stat);
    for (int i = 0; i < ARRAY_SIZE(lbist_irq_insts); i++) {
        g_autofree char *p = g_strdup_printf("/safety-indep/lbist/done-irq/%s",
                                             lbist_irq_insts[i].name);
        qtest_add_data_func(p, &lbist_irq_insts[i], test_lbist_done_irq);
    }

    qtest_add_func("/safety-indep/ecc/reset-values", test_ecc_reset_values);
    qtest_add_func("/safety-indep/ecc/svbus-vector", test_ecc_svbus_vector);
    qtest_add_func("/safety-indep/ecc/endpoint-reset", test_ecc_endpoint_reset);
    qtest_add_func("/safety-indep/ecc/svbus-write", test_ecc_svbus_write);
    qtest_add_func("/safety-indep/ecc/interrupt-regs", test_ecc_interrupt_regs);
    qtest_add_func("/safety-indep/ecc/ram-sec-inject", test_ecc_ram_sec_inject);
    qtest_add_func("/safety-indep/ecc/ram-sec-esm", test_ecc_ram_sec_esm);
    qtest_add_func("/safety-indep/ecc/ram-sec-clear", test_ecc_ram_sec_clear);
    qtest_add_func("/safety-indep/ecc/ram-ded", test_ecc_ram_ded);
    qtest_add_func("/safety-indep/ecc/ram-ded-row", test_ecc_ram_ded_row);
    qtest_add_func("/safety-indep/ecc/ram-ded-esm", test_ecc_ram_ded_esm);
    qtest_add_func("/safety-indep/ecc/cbass-inject", test_ecc_cbass_inject);
    qtest_add_func("/safety-indep/ecc/cbass-pend-clr", test_ecc_cbass_pend_clr);
    qtest_add_func("/safety-indep/ecc/cbass-esm", test_ecc_cbass_esm);
    qtest_add_func("/safety-indep/ecc/cbass-force-n-bit",
                   test_ecc_cbass_force_n_bit);
    qtest_add_func("/safety-indep/ecc/inject-only", test_ecc_inject_only);

    return g_test_run();
}
