/*
 * QTest for the TRM SPRUJ52E 12.10.1 Dual Clock
 * Comparator behaviours that the other DCC cases (TRM 12.10,
 * 12.10.1 and 12.10.4) do not show. Each case names its row (E1-E10) and TRM
 * section; values are TI's (TRM 12.10.1, Table 12-504, Table 5-35,
 * register workbook sheet 77 DCC0, appendix interrupt / ESM event sheets).
 * These are what TI's SDL DCC driver relies on: seeds loaded at a start,
 * single shot against continuous, SDL_DCC_disable, the done interrupt
 * and the error event to the ESM.
 *
 * MCU_DCC0 counts CLK_12M_RC (DCC_CLKSRC0 2, 12 MHz) against MCU_SYSCLK0/6
 * (DCC_CLKSRC1 9, 166.67 MHz; Table 5-35 MCU_DCC_0): COUNT0 12000 = 1 ms,
 * VALID0 1200 = 0.1 ms, so Clock1 has to run out in [1.0, 1.1] ms, that
 * is COUNT1 in [166667, 183333]. Its done request is MCU R5F0 VIM line 50,
 * its error request MCU_ESM0 level event 86 (appendix).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm"
#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"
#define VIM_MCU_DCC0_DONE 50

#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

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
#define DCC_GCTRL2      0x2c
#define DCC_STATUS2     0x30
#define DCC_ERRCNT      0x34
#define ERRFLG          0x1
#define DONEFLG         0x2

/* GCTRL: DONEENA 15:12, SINGLESHOT 11:8, ERRENA 7:4, DCCENA 3:0 (5: off) */
#define GCTRL_SINGLE    0xaaaa      /* single shot 1010b, all enabled */
#define GCTRL_SINGLE_STOPPED 0xaaa5 /* the same, DCCENA 0101 */
#define GCTRL_CONT      0xa5aa      /* continuous (SINGLESHOT 0101) */
#define GCTRL_CONT_STOP 0xa5a5      /* the same, DCCENA 0101 */
/* GCTRL2: FIFO_NONERR 11:8, FIFO_READ 7:4, CONT_ON_ERR 3:0 (5: off) */
#define GCTRL2_CONT_ERR 0x55a
#define GCTRL2_READ_CONT 0x5aa

/* STATUS2: COUNT0/VALID0/COUNT1 FIFO empty bits 0-2, full bits 3-5 */
#define ST2_EMPTY       0x07
#define ST2_FULL        0x38

#define CNT0_SEED       12000       /* 1 ms */
#define VALID0_SEED     1200        /* 0.1 ms */
#define CNT1_OK         175000      /* 1.05 ms: inside VALID0 */
#define CNT1_EARLY      100000      /* 0.6 ms: before COUNT0 reaches 0 */
#define CNT1_LATE       200000      /* 1.2 ms: after VALID0 reached 0 */

/* MCU_ESM0 (sheet 116): RAW / STS of group j; event 86 = group 2 bit 22 */
#define MCU_ESM0        0x40800000u
#define ESM_RAW(j)      (0x400 + (j) * 0x20)
#define ESM_STS(j)      (0x404 + (j) * 0x20)
#define ESM_EV_DCC0     86

static QTestState *start(bool r5f)
{
    return qtest_init(r5f ? MACHINE ",mcu-r5f=on" : MACHINE);
}

static uint32_t dcc_r(QTestState *q, uint32_t off)
{
    return qtest_readl(q, MCU_DCC0 + off);
}

static void dcc_w(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, MCU_DCC0 + off, v);
}

static void dcc_setup(QTestState *q, uint32_t cnt1)
{
    dcc_w(q, DCC_CLKSRC0, 0xa002);
    dcc_w(q, DCC_CLKSRC1, 0xa009);
    dcc_w(q, DCC_CNTSEED0, CNT0_SEED);
    dcc_w(q, DCC_VALIDSEED0, VALID0_SEED);
    dcc_w(q, DCC_CNTSEED1, cnt1);
}

static bool esm_event(QTestState *q)
{
    return qtest_readl(q, MCU_ESM0 + ESM_RAW(ESM_EV_DCC0 / 32)) &
           (1u << (ESM_EV_DCC0 % 32));
}

static void esm_clear(QTestState *q)
{
    qtest_writel(q, MCU_ESM0 + ESM_STS(ESM_EV_DCC0 / 32),
                 1u << (ESM_EV_DCC0 % 32));
}

#define assert_in(v, lo, hi) do {                                          \
        uint32_t v__ = (v);                                                \
        g_assert_cmpuint(v__, >=, (lo));                                   \
        g_assert_cmpuint(v__, <=, (hi));                                   \
    } while (0)

/*
 * 12.10.1.2.1: each count starts from its own seed register (COUNT0
 * DCC_CNTSEED0, VALID0 DCC_VALIDSEED0, COUNT1 DCC_CNTSEED1), and the seeds
 * are loaded only at a start or a reload: seeds written while a window
 * runs leave it alone and take effect when it ends without error.
 */
static void test_seed_load(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, CNT0_SEED);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, VALID0_SEED);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, CNT1_OK);
    STEP_US(q, 500);
    dcc_w(q, DCC_CNTSEED0, 6000);                 /* 0.5 ms */
    dcc_w(q, DCC_VALIDSEED0, 600);                /* 0.05 ms */
    dcc_w(q, DCC_CNTSEED1, 87500);                /* 0.525 ms: inside */
    assert_in(dcc_r(q, DCC_CNT0), 5900, 6100);    /* 6000 left */
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, VALID0_SEED);
    assert_in(dcc_r(q, DCC_CNT1), 90000, 93500);  /* 91667 left */
    STEP_US(q, 700);                              /* 1.2 ms */
    /* the first window ended at 1.1 ms without error: the new seeds */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
    assert_in(dcc_r(q, DCC_CNT0), 4700, 4900);    /* 6000 - 1200 */
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 600);
    assert_in(dcc_r(q, DCC_CNT1), 70000, 71700);  /* 87500 - 16667 */
    qtest_quit(q);
}

/*
 * 12.10.1.2.1: Counter1 running out is a one-cycle event checked
 * against VALID0. Too early (before COUNT0 reaches 0) the error comes at
 * that moment; too late the error comes as VALID0 reaches 0, before
 * Counter1 has run out.
 */
static void test_error_moment(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_EARLY);                     /* Counter1 out at 0.6 ms */
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 550);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
    g_assert_false(esm_event(q));
    STEP_US(q, 100);                              /* 0.65 ms */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_true(esm_event(q));
    assert_in(dcc_r(q, DCC_CNT0), 4700, 4900);    /* 4800 left at 0.6 ms */
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    qtest_quit(q);

    q = start(false);
    dcc_setup(q, CNT1_LATE);                      /* Counter1 out at 1.2 ms */
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1050);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
    g_assert_false(esm_event(q));
    STEP_US(q, 100);                              /* 1.15 ms */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_true(esm_event(q));
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 0);
    assert_in(dcc_r(q, DCC_CNT1), 15000, 18500);  /* 16667 left at 1.1 ms */
    qtest_quit(q);
}

/*
 * 12.10.1.2.4 (and 12.10.1.2.8): a single shot stops when COUNT0 and
 * VALID0 have both reached 0, not when Counter1 runs out inside the
 * window; then DONEFLG, DCCENA disabled, and the count registers hold
 * where counting stopped.
 */
static void test_single_shot_end(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1060);                             /* Counter1 out at 1.05 ms */
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    assert_in(dcc_r(q, DCC_VALID0), 400, 560);    /* 480 left */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
    g_assert_cmphex(dcc_r(q, DCC_GCTRL), ==, GCTRL_SINGLE);
    STEP_US(q, 50);                               /* 1.11 ms */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_cmphex(dcc_r(q, DCC_GCTRL), ==, GCTRL_SINGLE_STOPPED);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    STEP_US(q, 3000);                             /* no further counting */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 0);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, ST2_EMPTY);
    qtest_quit(q);
}

/*
 * 12.10.1.2.4 and sheet 77 GCTRL DCCENA ("0101 = stop counters and
 * error-checking"): software disabling the DCC (SDL_DCC_disable) stops
 * the counts where they are; the error the window was heading for never
 * comes. Started again, the seeds are loaded and counting resumes.
 */
static void test_disable_stops(void)
{
    QTestState *q = start(false);
    uint32_t c0, c1;

    dcc_setup(q, CNT1_EARLY);                     /* an error at 0.6 ms */
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 500);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT_STOP);
    c0 = dcc_r(q, DCC_CNT0);
    c1 = dcc_r(q, DCC_CNT1);
    assert_in(c0, 5900, 6100);                    /* 6000 left */
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, VALID0_SEED);
    assert_in(c1, 15000, 18500);                  /* 16667 left */
    STEP_US(q, 3000);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, c0);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, VALID0_SEED);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, c1);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 0);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, ST2_EMPTY);
    g_assert_false(esm_event(q));
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);              /* started again */
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, CNT0_SEED);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, CNT1_EARLY);
    STEP_US(q, 650);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 1);
    qtest_quit(q);
}

/*
 * 12.10.1.2.4 and sheet 77 GCTRL SINGLESHOT: 1010b is the single shot
 * (one window, then done); any value but 1010b and 1011b repeats the
 * window until an error.
 */
static void test_singleshot_values(void)
{
    static const uint32_t cont[] = { 0x0, 0x3, 0x9, 0xc, 0xf };
    QTestState *q;

    for (int i = 0; i < ARRAY_SIZE(cont); i++) {
        g_test_message("SINGLESHOT %xh", cont[i]);
        q = start(false);
        dcc_setup(q, CNT1_OK);
        dcc_w(q, DCC_GCTRL, 0xa0aa | cont[i] << 8);
        STEP_US(q, 2400);                         /* windows end 1.1, 2.2 ms */
        g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
        g_assert_cmphex(dcc_r(q, DCC_GCTRL) & 0xf, ==, 0xa);
        assert_in(dcc_r(q, DCC_CNT0), 9500, 9700); /* reloaded: 9600 left */
        qtest_quit(q);
    }
    q = start(false);
    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2400);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_cmphex(dcc_r(q, DCC_GCTRL) & 0xf, ==, 0x5);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.1.2.4: DONEFLG and the done interrupt come only at the end of
 * a single shot that no error stopped; a single shot that ends in an
 * error leaves DONEFLG clear and raises no done interrupt, only ERRFLG
 * and the error event.
 */
static void test_single_shot_error(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);                             /* past 1.1 ms */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_false(qtest_get_irq(q, VIM_MCU_DCC0_DONE));
    g_assert_true(esm_event(q));
    assert_in(dcc_r(q, DCC_CNT0), 4700, 4900);    /* stopped at 0.6 ms */
    STEP_US(q, 3000);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_false(qtest_get_irq(q, VIM_MCU_DCC0_DONE));
    qtest_quit(q);
}

/*
 * 12.10.1.1.3 Table 12-504: both interrupt requests are levels. The
 * done request stays up while DONEFLG is set; the error request while
 * ERRFLG is set, so the ESM takes the event again when its status is
 * cleared, until ERRFLG has been cleared.
 */
static void test_levels(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, VIM_PATH);
    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_true(qtest_get_irq(q, VIM_MCU_DCC0_DONE));
    STEP_US(q, 5000);
    g_assert_true(qtest_get_irq(q, VIM_MCU_DCC0_DONE));
    dcc_w(q, DCC_STATUS, DONEFLG);
    g_assert_false(qtest_get_irq(q, VIM_MCU_DCC0_DONE));

    dcc_w(q, DCC_CNTSEED1, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1000);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_true(esm_event(q));
    esm_clear(q);
    g_assert_true(esm_event(q));                  /* the level is still up */
    STEP_US(q, 5000);
    esm_clear(q);
    g_assert_true(esm_event(q));
    dcc_w(q, DCC_STATUS, ERRFLG);
    esm_clear(q);
    g_assert_false(esm_event(q));
    g_assert_false(qtest_get_irq(q, VIM_MCU_DCC0_DONE));
    qtest_quit(q);
}

/*
 * 12.10.1.2.7: the record of a transient survives it. With continue on
 * error, three errors (Clock1 early) and then good windows (COUNT1 back
 * in range): ERRFLG stays set, ERRCNT holds 3, and the FIFOs still hold
 * the three errors' counts; the good windows capture and overwrite
 * nothing (FIFO_NONERR off).
 */
static void test_error_trace(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL2, GCTRL2_CONT_ERR);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 1300);                             /* errors at 0.6, 1.2 ms */
    dcc_w(q, DCC_CNTSEED1, CNT1_OK);              /* loaded at 1.8 ms */
    STEP_US(q, 6700);                             /* 8.0 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 3);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, ERRFLG);
    g_assert_cmphex(dcc_r(q, DCC_GCTRL), ==, GCTRL_CONT);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0);  /* 3 records each */
    /* good windows of 1.1 ms from 1.8 ms: 0.7 ms into the sixth */
    assert_in(dcc_r(q, DCC_CNT0), 3500, 3700);
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ_CONT);
    for (int i = 0; i < 3; i++) {
        assert_in(dcc_r(q, DCC_CNT0), 4700, 4900);
        g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, VALID0_SEED);
        g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    }
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, ST2_EMPTY);
    qtest_quit(q);
}

/*
 * 12.10.1.2.7.3: a new record goes into every FIFO that is not full.
 * Four early-Clock1 errors fill the three FIFOs; one entry is read from
 * the COUNT0 FIFO only; the next error, a late one (COUNT0 0, VALID0 0,
 * COUNT1 16667), goes into the COUNT0 FIFO, while the full VALID0 and
 * COUNT1 FIFOs keep their four early entries.
 */
static void test_fifo_non_full(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL2, GCTRL2_CONT_ERR);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 2000);                             /* errors 0.6, 1.2, 1.8 */
    dcc_w(q, DCC_CNTSEED1, CNT1_LATE);            /* loaded at 2.4 ms */
    STEP_US(q, 500);                              /* 2.5 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 4);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, ST2_FULL);
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ_CONT);
    assert_in(dcc_r(q, DCC_CNT0), 4700, 4900);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0x30);  /* VALID0, COUNT1 full */
    STEP_US(q, 1100);                             /* the late error at 3.5 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 5);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, ST2_FULL);
    for (int i = 0; i < 3; i++) {
        assert_in(dcc_r(q, DCC_CNT0), 4700, 4900);
    }
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);   /* the late error */
    for (int i = 0; i < 4; i++) {
        g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, VALID0_SEED);
        g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    }
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, ST2_EMPTY);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dcc-doc-behav/seed-load", test_seed_load);
    qtest_add_func("/j784s4-dcc-doc-behav/error-moment", test_error_moment);
    qtest_add_func("/j784s4-dcc-doc-behav/single-shot-end",
                   test_single_shot_end);
    qtest_add_func("/j784s4-dcc-doc-behav/disable-stops", test_disable_stops);
    qtest_add_func("/j784s4-dcc-doc-behav/singleshot-values",
                   test_singleshot_values);
    qtest_add_func("/j784s4-dcc-doc-behav/single-shot-error",
                   test_single_shot_error);
    qtest_add_func("/j784s4-dcc-doc-behav/levels", test_levels);
    qtest_add_func("/j784s4-dcc-doc-behav/error-trace", test_error_trace);
    qtest_add_func("/j784s4-dcc-doc-behav/fifo-non-full", test_fifo_non_full);
    return g_test_run();
}
