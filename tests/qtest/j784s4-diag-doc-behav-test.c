/*
 * QTest for TI's documented behaviours of
 * TRM 12.10: the TRM SPRUJ52E 12.10.1 DCC,
 * 12.10.3 MCRC, 12.10.4 LBIST and 12.10.5 PBIST behaviours that
 * the safety cases do not
 * show. Each case names its row (D, M, L, P) and TRM section; values
 * are TI's (TRM tables, register workbook sheets 77, 182, 216, 76).
 * Where TI leaves a reading open the case follows the model's
 * HW-VERIFY(safety) note in hw/misc/ti-k3-safety.c and says so.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"
#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"

#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

static QTestState *start(bool r5f)
{
    return qtest_init(r5f ? MACHINE ",mcu-r5f=on" : MACHINE);
}

/* a debugger's 32-bit read (monitor "x": MemTxAttrs.debug) */
static uint32_t debug_readl(QTestState *q, uint64_t addr)
{
    g_autofree char *out = qtest_hmp(q, "x /1wx 0x%" PRIx64, addr);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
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
#define DCC_GCTRL2      0x2c
#define DCC_STATUS2     0x30
#define DCC_ERRCNT      0x34
#define ERRFLG          0x1
#define DONEFLG         0x2

/* GCTRL: DONEENA 15:12, SINGLESHOT 11:8, ERRENA 7:4, DCCENA 3:0 */
#define GCTRL_SINGLE    0xaaaa      /* single shot (0xA), all enabled */
#define GCTRL_CONT      0xa5aa      /* continuous (SINGLESHOT 5) */
#define GCTRL_STOP      0xaaa5      /* DCCENA 5 */
/* GCTRL2: FIFO_NONERR 11:8, FIFO_READ 7:4, CONT_ON_ERR 3:0 (5: off) */
#define GCTRL2_CONT_ERR 0x55a
#define GCTRL2_READ     0x5a5
#define GCTRL2_NONERR   0xa55
#define GCTRL2_READ_CONT 0x5aa     /* FIFO_READ and CONT_ON_ERR */

/*
 * Clock0 CLK_12M_RC (CLKSRC0 2), Clock1 MCU_SYSCLK0/6 = 166.67 MHz
 * (CLKSRC1 9): COUNT0 12000 = 1 ms, VALID0 1200 = 0.1 ms, so COUNT1 must
 * run out in [1.0, 1.1] ms = [166667, 183333] Clock1 counts.
 */
#define CNT1_OK         175000      /* 1.05 ms: inside VALID0 */
#define CNT1_EARLY      100000      /* 0.6 ms: before COUNT0 reaches 0 */
#define CNT1_LATE       200000      /* 1.2 ms: after VALID0 */

static void dcc_setup(QTestState *q, uint32_t cnt1)
{
    qtest_writel(q, MCU_DCC0 + DCC_CLKSRC0, 0xa002);
    qtest_writel(q, MCU_DCC0 + DCC_CLKSRC1, 0xa009);
    qtest_writel(q, MCU_DCC0 + DCC_CNTSEED0, 12000);
    qtest_writel(q, MCU_DCC0 + DCC_VALIDSEED0, 1200);
    qtest_writel(q, MCU_DCC0 + DCC_CNTSEED1, cnt1);
}

static uint32_t dcc_r(QTestState *q, uint32_t off)
{
    return qtest_readl(q, MCU_DCC0 + off);
}

static void dcc_w(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, MCU_DCC0 + off, v);
}

/*
 * 12.10.1.2: each counter counts the source DCC_CLKSRCn selects with
 * KEY 1010b. Clock0: CLK_12M_RC (2) against CLK_32K (1); Clock1:
 * MCU_SYSCLK0/6 (9) against LFOSC 32768 Hz (7).
 */
static void test_dcc_clock_select(void)
{
    QTestState *q = start(false);
    uint32_t c0, c1;

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 100);
    c0 = 12000 - dcc_r(q, DCC_CNT0);
    c1 = CNT1_OK - dcc_r(q, DCC_CNT1);
    g_assert_cmpuint(c0, >=, 1150);               /* 1200 at 12 MHz */
    g_assert_cmpuint(c0, <=, 1250);
    g_assert_cmpuint(c1, >=, 16000);              /* 16667 at 166.67 MHz */
    g_assert_cmpuint(c1, <=, 17400);

    dcc_w(q, DCC_GCTRL, GCTRL_STOP);
    dcc_w(q, DCC_CLKSRC0, 0xa001);                /* CLK_32K */
    dcc_w(q, DCC_CLKSRC1, 0xa007);                /* LFOSC */
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 100);
    c0 = 12000 - dcc_r(q, DCC_CNT0);
    c1 = CNT1_OK - dcc_r(q, DCC_CNT1);
    g_assert_cmpuint(c0, <=, 4);                  /* 3.2 at 32 kHz */
    g_assert_cmpuint(c1, <=, 4);                  /* 3.3 at 32.768 kHz */
    qtest_quit(q);
}

/*
 * 12.10.1.2.1: Counter0 counts COUNT0 down, and only then VALID0;
 * Counter1 counts COUNT1 down meanwhile.
 */
static void test_dcc_valid0_window(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 500);
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmpuint(v, >=, 5900);                /* 6000 left */
    g_assert_cmpuint(v, <=, 6100);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 1200);   /* not started */
    v = dcc_r(q, DCC_CNT1);
    g_assert_cmpuint(v, >=, 90000);               /* 91667 left */
    g_assert_cmpuint(v, <=, 93500);
    STEP_US(q, 520);                              /* 1.02 ms */
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    v = dcc_r(q, DCC_VALID0);
    g_assert_cmpuint(v, >=, 900);                 /* 960 left */
    g_assert_cmpuint(v, <=, 1020);
    v = dcc_r(q, DCC_CNT1);
    g_assert_cmpuint(v, >=, 3000);                /* 5000 left */
    g_assert_cmpuint(v, <=, 7000);
    qtest_quit(q);
}

/*
 * 12.10.1.2.1: after an error the stopped counts tell the cause:
 * Clock1 too early leaves COUNT0 above 0 (and COUNT1 0); too late leaves
 * COUNT0 and VALID0 at 0 and COUNT1 above 0.
 */
static void test_dcc_error_cause(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);
    g_assert_cmphex(dcc_r(q, DCC_STATUS) & ERRFLG, ==, ERRFLG);
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmpuint(v, >=, 4700);                /* 4800: 0.6 ms in */
    g_assert_cmpuint(v, <=, 4900);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 1200);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);

    dcc_w(q, DCC_GCTRL, GCTRL_STOP);
    dcc_w(q, DCC_STATUS, ERRFLG);
    dcc_w(q, DCC_CNTSEED1, CNT1_LATE);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);
    g_assert_cmphex(dcc_r(q, DCC_STATUS) & ERRFLG, ==, ERRFLG);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 0);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 0);
    v = dcc_r(q, DCC_CNT1);
    g_assert_cmpuint(v, >=, 15000);               /* 16667 left at 1.1 ms */
    g_assert_cmpuint(v, <=, 18500);
    qtest_quit(q);
}

/*
 * 12.10.1.2.1: software restarting the module after an error reloads
 * the seeds and counting starts again.
 */
static void test_dcc_restart_after_error(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 1000);
    g_assert_cmphex(dcc_r(q, DCC_STATUS) & ERRFLG, ==, ERRFLG);
    v = dcc_r(q, DCC_CNT0);
    STEP_US(q, 500);
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, v);  /* stopped */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 1);

    dcc_w(q, DCC_STATUS, ERRFLG);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);              /* the restart */
    g_assert_cmpuint(dcc_r(q, DCC_CNT0), ==, 12000);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 1200);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, CNT1_EARLY);
    STEP_US(q, 100);
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmpuint(v, >=, 10750);               /* counting: 10800 */
    g_assert_cmpuint(v, <=, 10850);
    STEP_US(q, 600);
    g_assert_cmphex(dcc_r(q, DCC_STATUS) & ERRFLG, ==, ERRFLG);
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 2);
    qtest_quit(q);
}

/*
 * 12.10.1.2.3: every DCC register reads the same by a debugger read
 * as by a functional one (counters stopped after an error, so the values
 * hold still; one FIFO entry captured).
 */
static void test_dcc_debug_read_registers(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);
    for (uint32_t o = 0; o <= DCC_ERRCNT; o += 4) {
        g_assert_cmphex(debug_readl(q, MCU_DCC0 + o), ==, dcc_r(q, o));
    }
    g_assert_cmphex(debug_readl(q, MCU_DCC0 + DCC_STATUS), ==, ERRFLG);
    qtest_quit(q);
}

/*
 * 12.10.1.2.7.4: a debug access does not move the FIFO pointers: with
 * FIFO_READ a debugger read of DCCCNT0 shows the entry, the FIFO keeps it
 * and the functional read then takes it.
 */
static void test_dcc_debug_read_fifo(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);                             /* one error capture */
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0);
    v = debug_readl(q, MCU_DCC0 + DCC_CNT0);
    g_assert_cmpuint(v, >=, 4700);
    g_assert_cmpuint(v, <=, 4900);
    g_assert_cmphex(debug_readl(q, MCU_DCC0 + DCC_CNT0), ==, v);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x1, ==, 0);   /* not empty */
    g_assert_cmphex(dcc_r(q, DCC_CNT0), ==, v);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x1, ==, 0x1); /* now empty */
    qtest_quit(q);
}

/*
 * 12.10.1.2.4: a restart does not clear DONEFLG; software clears it
 * (W1C) before it restarts. The model's HW-VERIFY at dcc_written().
 */
static void test_dcc_done_restart(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_cmphex(dcc_r(q, DCC_GCTRL), ==, GCTRL_STOP);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);            /* restart, bit not cleared */
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    dcc_w(q, DCC_STATUS, DONEFLG);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);
    STEP_US(q, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    qtest_quit(q);
}

/* 12.10.1.2.7.1: a done event captures nothing into the FIFOs. */
static void test_dcc_fifo_done(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0x7);       /* all empty */
    qtest_quit(q);
}

/*
 * 12.10.1.2.7.2: FIFO_NONERR captures every window in continuous
 * mode, but not in single shot.
 */
static void test_dcc_fifo_nonerr_single(void)
{
    QTestState *q = start(false);

    dcc_setup(q, CNT1_OK);
    dcc_w(q, DCC_GCTRL2, GCTRL2_NONERR);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, DONEFLG);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0x7);       /* nothing */
    dcc_w(q, DCC_STATUS, DONEFLG);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS), ==, 0);          /* no error */
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0);   /* captured */
    qtest_quit(q);
}

/*
 * 12.10.1.2.7.3: a full FIFO takes nothing new until an entry is
 * read. Continue on error with an early Clock1: an error every 0.6 ms
 * (COUNT0 4800 at the error); four fill the FIFOs; COUNT1's seed is then
 * halved (0.3 ms, COUNT0 8400 at the error): those errors are counted
 * but not captured until one entry of each FIFO has been read.
 */
static void test_dcc_fifo_full(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL2, GCTRL2_CONT_ERR);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 2500);                             /* 0.6, 1.2, 1.8, 2.4 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 4);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0x38);      /* all full */
    dcc_w(q, DCC_CNTSEED1, CNT1_EARLY / 2);
    STEP_US(q, 1000);                             /* errors at 3.0, 3.3 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 6);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0x38);
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ_CONT);
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmpuint(v, >=, 4700);
    g_assert_cmpuint(v, <=, 4900);
    (void)dcc_r(q, DCC_VALID0);
    (void)dcc_r(q, DCC_CNT1);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0);         /* 3 each */
    STEP_US(q, 200);                              /* error at 3.6 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 7);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2), ==, 0x38);
    for (int i = 0; i < 3; i++) {                 /* the first fill */
        v = dcc_r(q, DCC_CNT0);
        g_assert_cmpuint(v, >=, 4700);
        g_assert_cmpuint(v, <=, 4900);
    }
    v = dcc_r(q, DCC_CNT0);                       /* the 3.6 ms error */
    g_assert_cmpuint(v, >=, 8300);
    g_assert_cmpuint(v, <=, 8500);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x1, ==, 0x1);
    qtest_quit(q);
}

/*
 * 12.10.1.2.8: a read of an empty FIFO returns the "last pointed
 * location" and leaves the FIFO empty. The model's reading (HW-VERIFY at
 * dcc_count_read()): the slot at the read pointer, 0 here as the FIFO has
 * not wrapped.
 */
static void test_dcc_fifo_empty_read(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ);
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmpuint(v, >=, 4700);
    g_assert_cmpuint(v, <=, 4900);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x9, ==, 0x1); /* empty */
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmphex(dcc_r(q, DCC_CNT0), ==, v);   /* the same location */
    g_assert_cmphex(v, ==, 0);                    /* the model's reading */
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x9, ==, 0x1); /* still empty */
    /* the next capture is read normally */
    dcc_w(q, DCC_STATUS, ERRFLG);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 2000);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x1, ==, 0);
    v = dcc_r(q, DCC_CNT0);
    g_assert_cmpuint(v, >=, 4700);
    g_assert_cmpuint(v, <=, 4900);
    qtest_quit(q);
}

/*
 * 12.10.1.2.8: with FIFO_READ off the FIFOs still take records on
 * their triggers, and the count registers read the counts (no pop).
 */
static void test_dcc_fifo_capture_no_read(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL2, GCTRL2_CONT_ERR);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 1300);                             /* errors at 0.6, 1.2 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 2);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0);
    v = dcc_r(q, DCC_CNT0);                       /* the running count */
    g_assert_cmpuint(v, >=, 10700);               /* 10800: 0.1 ms in */
    g_assert_cmpuint(v, <=, 10900);
    (void)dcc_r(q, DCC_CNT0);
    (void)dcc_r(q, DCC_CNT0);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0);   /* no pop */
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ_CONT);
    for (int i = 0; i < 2; i++) {
        v = dcc_r(q, DCC_CNT0);
        g_assert_cmpuint(v, >=, 4700);
        g_assert_cmpuint(v, <=, 4900);
    }
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x1, ==, 0x1);
    qtest_quit(q);
}

/*
 * 12.10.1.2.7.3: each count's FIFO is read through its own count
 * register and moves on its own. Two early-Clock1 errors are captured
 * (COUNT0 about 4800, VALID0 1200, COUNT1 0 each); two DCCCNT0 reads empty
 * the COUNT0 FIFO while the VALID0 and COUNT1 FIFOs keep both entries,
 * and VALID0 then reads its own first entry.
 */
static void test_dcc_fifo_own_pointers(void)
{
    QTestState *q = start(false);
    uint32_t v;

    dcc_setup(q, CNT1_EARLY);
    dcc_w(q, DCC_GCTRL2, GCTRL2_CONT_ERR);
    dcc_w(q, DCC_GCTRL, GCTRL_CONT);
    STEP_US(q, 1300);                             /* errors at 0.6, 1.2 ms */
    g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, 2);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0);
    dcc_w(q, DCC_GCTRL2, GCTRL2_READ_CONT);
    for (int i = 0; i < 2; i++) {
        v = dcc_r(q, DCC_CNT0);
        g_assert_cmpuint(v, >=, 4700);
        g_assert_cmpuint(v, <=, 4900);
    }
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0x1); /* COUNT0 only */
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0x1);
    g_assert_cmpuint(dcc_r(q, DCC_VALID0), ==, 1200);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0x3);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0x3);
    g_assert_cmpuint(dcc_r(q, DCC_CNT1), ==, 0);
    g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, 0x7);
    qtest_quit(q);
}

/* ---- MCRC (MCU_NAVSS0_MCRC, sheet 182) ---- */

#define MCU_MCRC        0x2a264000u
#define MCRC_CTRL0      0x00
#define MCRC_CTRL2      0x10
#define MCRC_INTS       0x18
#define MCRC_STATUS     0x28
#define MCRC_INT_OFFSET 0x30
#define MCRC_BUSY       0x38
#define CH(n)           (0x40u * (n))
#define PCOUNT          0x00
#define SCOUNT          0x04
#define CURSEC          0x08
#define WDTOPLD         0x0c
#define BCTOPLD         0x10
#define PSA             0x20
#define CRCREG          0x28
#define SECSIG          0x30
#define CPY(n)          (0x200u + 0x80u * ((n) - 1))
#define ST(n, f)        ((uint32_t)(f) << (8 * ((n) - 1)))
#define CCIT            0x01
#define FAIL            0x02
#define OVER            0x04
#define UNDER           0x08
#define TMO             0x10
#define M_CAPTURE       0
#define M_AUTO          1
#define M_SEMI          2
#define M_FULL          3

static uint32_t mr(QTestState *q, uint32_t off)
{
    return qtest_readl(q, MCU_MCRC + off);
}

static void mw(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, MCU_MCRC + off, v);
}

static void mode(QTestState *q, int n, int m)
{
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL2 + n - 1, m);
}

static void pattern(QTestState *q, int n, uint64_t d)
{
    qtest_writeq(q, MCU_MCRC + CH(n) + PSA, d);
}

/*
 * The CRC64 PSA step for one 64-bit pattern (x^64 + x^4 + x^3 + x + 1,
 * TRM 12.10.3.2.4 eq. 29), data bit 63 first: the bit order is the model's
 * HW-VERIFY reading at mcrc_compress().
 */
static uint64_t psa_ref(uint64_t sig, uint64_t data)
{
    for (int i = 63; i >= 0; i--) {
        bool fb = ((sig >> 63) ^ (data >> i)) & 1;

        sig = (sig << 1) ^ (fb ? 0x1bull : 0);
    }
    return sig;
}

/*
 * 12.10.3.1 (and 12.10.3.2.4 "each channel can be planted with a
 * different seed"): four channels in four modes at once, each with its
 * own seed, signature, counters and flags.
 */
static void test_mcrc_four_channels(void)
{
    QTestState *q = start(false);
    static const uint64_t seed[5] = {
        0, 0x1111111111111111ull, 0x2222222222222222ull,
        0x3333333333333333ull, 0x4444444444444444ull,
    };
    uint64_t s1, s2, s3;

    for (int n = 1; n <= 4; n++) {                /* data capture: seeds */
        pattern(q, n, seed[n]);
        g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(n) + PSA), ==, seed[n]);
    }
    mw(q, CH(2) + PCOUNT, 2);
    mw(q, CH(2) + SCOUNT, 1);
    mw(q, CH(3) + PCOUNT, 2);
    mw(q, CH(3) + SCOUNT, 1);
    s1 = psa_ref(psa_ref(seed[1], 0xa1), 0xa2);
    s2 = psa_ref(psa_ref(seed[2], 0xb1), 0xb2);
    s3 = psa_ref(psa_ref(seed[3], 0xc1), 0xc2);
    qtest_writeq(q, MCU_MCRC + CH(3) + CRCREG, s3);
    mw(q, MCRC_CTRL2, M_FULL | M_SEMI << 8 | M_AUTO << 16 | M_CAPTURE << 24);
    pattern(q, 1, 0xa1);
    pattern(q, 2, 0xb1);
    pattern(q, 3, 0xc1);
    pattern(q, 4, 0xd1);
    pattern(q, 1, 0xa2);
    pattern(q, 2, 0xb2);
    pattern(q, 3, 0xc2);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==, s1);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(2) + SECSIG), ==, s2);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(2) + PSA), ==, 0);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(3) + SECSIG), ==, s3);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(3) + PSA), ==, 0);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(4) + PSA), ==, 0xd1);
    /* only channel 2's compression complete; channel 3 matched */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(2, CCIT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.4: the AUTO compare is over all 64 bits: a difference in
 * the upper or the lower word alone fails. Zero data from a zero PSA
 * gives the signature 0 whatever the bit order.
 */
static void test_mcrc_compare_64(void)
{
    QTestState *q = start(false);
    static const uint64_t crc[3] = { 1ull << 32, 1, 0 };

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 1);
    mode(q, 1, M_AUTO);
    for (int i = 0; i < 3; i++) {
        qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, crc[i]);
        pattern(q, 1, 0);
        g_assert_cmphex(mr(q, MCRC_STATUS), ==, crc[i] ? ST(1, FAIL) : 0);
        (void)mr(q, CH(1) + CURSEC);              /* service the fail */
        mw(q, MCRC_STATUS, ST(1, FAIL));
    }
    qtest_quit(q);
}

/*
 * 12.10.3.2.6: in Semi-CPU and Full-CPU mode the controller leaves
 * CRC_REG as software wrote it.
 */
static void test_mcrc_crc_reg_kept(void)
{
    QTestState *q = start(false);
    const uint64_t v = 0x1122334455667788ull;

    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, v);
    qtest_writeq(q, MCU_MCRC + CH(2) + CRCREG, ~v);
    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 2);
    mw(q, MCRC_CTRL2, M_SEMI | M_FULL << 8);
    for (int i = 0; i < 4; i++) {
        pattern(q, 1, 0x100 + i);
        (void)qtest_readq(q, MCU_MCRC + CH(1) + SECSIG);
        pattern(q, 2, 0x200 + i);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, CCIT), ==, ST(1, CCIT));
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + CRCREG), ==, v);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(2) + CRCREG), ==, ~v);
    qtest_quit(q);
}

/* one AUTO sector of one pattern 0 against CRC_REG crc */
static void auto_sector(QTestState *q, uint64_t crc)
{
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, crc);
    pattern(q, 1, 0);
}

/*
 * 12.10.3.2.10: a failed sector's number stays in CURSEC until
 * software has read CURSEC and cleared CH1_CRC_FAIL; a fail before that
 * is an overrun and leaves CURSEC; after both, the next fail records its
 * sector. (Read-only or clear-only: the model's HW-VERIFY in
 * mcrc_pattern(), not tested here.)
 */
static void test_mcrc_cursec_freeze(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 8);
    mw(q, MCRC_INTS, ST(1, FAIL | OVER));
    mode(q, 1, M_AUTO);
    auto_sector(q, 1);                            /* sector 1 fails */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    auto_sector(q, 1);                            /* sector 2: unserviced */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL | OVER));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 1);
    mw(q, MCRC_STATUS, ST(1, FAIL | OVER));       /* read above, cleared */
    auto_sector(q, 1);                            /* sector 3 */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 3);
    qtest_quit(q);
}

/* 12.10.3.2.10: in Semi-CPU mode CURSEC holds the last sector done. */
static void test_mcrc_semi_cursec(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 3);
    mode(q, 1, M_SEMI);
    for (uint32_t s = 1; s <= 3; s++) {
        pattern(q, 1, s);
        g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
        g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, s);
        (void)qtest_readq(q, MCU_MCRC + CH(1) + SECSIG);
        mw(q, MCRC_STATUS, ST(1, CCIT));
    }
    qtest_quit(q);
}

/* 12.10.3.2.10: the PSA software reset clears CURSEC. */
static void test_mcrc_swreset_cursec(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 3);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 1);
    pattern(q, 1, 2);
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 2);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 1);    /* PSA_SWRE1 */
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 0);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 0);
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.10 (note): with PCOUNT or SCOUNT 0, their reset values,
 * the counters do not count: no sector ends, BUSY stays 0.
 */
static void test_mcrc_counters_inactive(void)
{
    QTestState *q = start(false);

    mode(q, 1, M_SEMI);
    for (int i = 0; i < 4; i++) {                 /* both 0 (reset) */
        pattern(q, 1, 1);
    }
    mw(q, CH(1) + SCOUNT, 1);                     /* PCOUNT 0 */
    for (int i = 0; i < 4; i++) {
        pattern(q, 1, 1);
    }
    mw(q, CH(1) + SCOUNT, 0);
    mw(q, CH(1) + PCOUNT, 1);                     /* SCOUNT 0 */
    for (int i = 0; i < 4; i++) {
        pattern(q, 1, 1);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 0);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, 0);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), !=, 0);
    mw(q, CH(1) + SCOUNT, 1);                     /* both 1: counting */
    pattern(q, 1, 1);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.1: compression complete only in Semi-CPU mode: an
 * AUTO sector end (CRC_REG matching) raises nothing.
 */
static void test_mcrc_ccit_semi_only(void)
{
    QTestState *q = start(false);

    mw(q, MCRC_INTS, 0x1f1f);
    for (int n = 1; n <= 2; n++) {
        mw(q, CH(n) + PCOUNT, 1);
        mw(q, CH(n) + SCOUNT, 1);
    }
    mw(q, MCRC_CTRL2, M_AUTO | M_SEMI << 8);
    auto_sector(q, 0);
    pattern(q, 2, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(2, CCIT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.2 and 12.10.3.2.11.4: CRC fail and underrun only
 * in AUTO mode: a Semi-CPU channel with a mismatching CRC_REG, and then
 * with none written, raises neither; the AUTO channel beside it both.
 */
static void test_mcrc_semi_no_fail(void)
{
    QTestState *q = start(false);

    mw(q, MCRC_INTS, 0x1f1f);
    for (int n = 1; n <= 2; n++) {
        mw(q, CH(n) + PCOUNT, 1);
        mw(q, CH(n) + SCOUNT, 4);
    }
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, 1);     /* mismatching */
    mw(q, MCRC_CTRL2, M_SEMI | M_AUTO << 8);
    pattern(q, 1, 0);                             /* CRC_REG written */
    (void)qtest_readq(q, MCU_MCRC + CH(1) + SECSIG);
    pattern(q, 1, 0);                             /* not rewritten */
    g_assert_cmphex(mr(q, MCRC_STATUS) & 0xff, ==, CCIT);
    pattern(q, 2, 0);                             /* AUTO, no CRC_REG */
    g_assert_cmphex(mr(q, MCRC_STATUS) & 0xff00, ==, ST(2, FAIL | UNDER));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: a block compressed before the timeout loads the
 * counter with WDTOPLD again. WDTOPLD 1000 and BCTOPLD 1000000 at FICLK
 * / 64 (the model's FICLK 125 MHz): 0.512 ms and 0.512 s.
 */
static void test_mcrc_timeout_reload(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 1);
    mw(q, CH(1) + WDTOPLD, 1000);
    mw(q, CH(1) + BCTOPLD, 1000000);
    mw(q, MCRC_INTS, ST(1, TMO));
    mode(q, 1, M_SEMI);                           /* WDTOPLD loaded */
    STEP_US(q, 100);
    pattern(q, 1, 1);                             /* BCTOPLD loaded */
    STEP_US(q, 800);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, TMO), ==, 0);
    pattern(q, 1, 2);                             /* block done: WDTOPLD */
    (void)qtest_readq(q, MCU_MCRC + CH(1) + SECSIG);
    STEP_US(q, 300);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, TMO), ==, 0);
    STEP_US(q, 500);
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, TMO), ==, ST(1, TMO));
    qtest_quit(q);
}

/*
 * 12.10.3.2.13: a read of an unimplemented MCRC location gives no
 * bus error (the monitor's physical read reports one as "Cannot access
 * memory").
 */
static void test_mcrc_unimplemented_read(void)
{
    QTestState *q = start(false);
    static const uint32_t off[] = { 0x004, 0x054, 0x150, 0x1fc };

    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        g_autofree char *out = qtest_hmp(q, "xp /1wx 0x%" PRIx32,
                                         MCU_MCRC + off[i]);

        g_assert_null(strstr(out, "Cannot access memory"));
        g_assert_nonnull(strstr(out, ": 0x00000000"));
    }
    qtest_quit(q);
}

/* one 128-byte burst to channel 1's block (16 patterns), as a DMA would */
static void burst(QTestState *q, const uint8_t *buf)
{
    qtest_memwrite(q, MCU_MCRC + CPY(1), buf, 128);
}

/*
 * 12.10.3.3.1, and 12.10.3.2.8.1: TI's AUTO example (1 KB
 * sectors of 128 doublewords, 2048 of them, BCTOPLD 15625, all
 * interrupts). The test stands in for the DMA: CRC_REG (L then H) per
 * sector and the data in 128-byte bursts to the PSA block. All data 0
 * (signature 0) but the first doubleword of sector 100. BUSY lasts the
 * block of PCOUNT x SCOUNT patterns; 9 ms in the block is past BCTOPLD
 * (15625 x 64 / 125 MHz = 8 ms).
 */
static void test_mcrc_example_auto_timer(void)
{
    QTestState *q = start(false);
    uint8_t zero[128] = { 0 }, bad[128] = { 1 };

    mw(q, CH(1) + PCOUNT, 128);
    mw(q, CH(1) + SCOUNT, 2048);
    mw(q, CH(1) + BCTOPLD, 15625);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    for (uint32_t s = 1; s <= 2048; s++) {
        qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, 0);
        for (int k = 0; k < 8; k++) {
            burst(q, s == 100 && !k ? bad : zero);
            if (s == 1 && !k) {
                g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 1);
            }
        }
        if (s == 100) {
            g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
            g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x01);
            g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 100);
        } else if (s == 1024) {
            STEP_US(q, 9000);
            g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
            g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x21);
        } else {
            g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
        }
        if (s < 2048) {
            g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 1);
        }
    }
    g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.3.2: TI's AUTO example without a timer: one 1 KB sector
 * (PCOUNT 128, SCOUNT 1), BCTOPLD left 0 (no timeout); the run is
 * repeated on the next request.
 */
static void test_mcrc_example_auto_sw(void)
{
    QTestState *q = start(false);
    uint8_t zero[128] = { 0 };

    mw(q, CH(1) + PCOUNT, 128);
    mw(q, CH(1) + SCOUNT, 1);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    for (int run = 0; run < 2; run++) {
        qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, 0);
        for (int k = 0; k < 8; k++) {
            burst(q, zero);
        }
        g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 0);
        STEP_US(q, 100000);
        g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    }
    qtest_quit(q);
}

/*
 * 12.10.3.3.3: TI's Semi-CPU example (PCOUNT 128, SCOUNT 2048,
 * BCTOPLD 15625): compression complete after every sector, the CPU reads
 * PSA_SECSIGREG; sector 7 holds data (its signature from psa_ref());
 * sector 500's signature is left unread, so sector 501 overruns.
 */
static void test_mcrc_example_semi(void)
{
    QTestState *q = start(false);
    uint8_t zero[128] = { 0 }, one[128] = { 1 };
    uint64_t sig7 = psa_ref(0, 1);

    for (int i = 1; i < 128; i++) {
        sig7 = psa_ref(sig7, 0);
    }
    mw(q, CH(1) + PCOUNT, 128);
    mw(q, CH(1) + SCOUNT, 2048);
    mw(q, CH(1) + BCTOPLD, 15625);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_SEMI);
    for (uint32_t s = 1; s <= 2048; s++) {
        for (int k = 0; k < 8; k++) {
            burst(q, s == 7 && !k ? one : zero);
        }
        g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x09);
        if (s == 501) {
            g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, OVER));
            g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x11);
        }
        g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
        if (s != 500) {
            g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==,
                            s == 7 ? sig7 : 0);
        }
    }
    g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.3.4: TI's Full-CPU example: control registers at reset,
 * only Full-CPU mode set; the CPU writes n patterns and reads the
 * signature from PSA_SIGREG; no flag, no counter.
 */
static void test_mcrc_example_full_cpu(void)
{
    QTestState *q = start(false);
    uint64_t sig = 0;

    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_FULL);
    for (uint64_t i = 1; i <= 16; i++) {
        uint64_t d = i * 0x0101010101010101ull;

        pattern(q, 1, d);
        sig = psa_ref(sig, d);
    }
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==, sig);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 0);
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 0);
    qtest_quit(q);
}

/*
 * The MCRC's DMA events (TRM Table 12-511: DMA_EVENT_INTR0-3 for channels
 * 1-4, pulses) are its sysbus outputs 0-3; the test counts their pulses.
 */
#define MCU_MCRC_QOM    "/machine/soc/mcu_navss0_mcrc0"

static void dma_watch(QTestState *q)
{
    qtest_irq_intercept_out_named(q, MCU_MCRC_QOM, "sysbus-irq");
}

static unsigned dma_req(QTestState *q, int n)
{
    return qtest_get_irq_raises(q, n - 1);
}

/*
 * 12.10.3.1.3 (Table 12-511) and 12.10.3.2.4/12.10.3.2.6: each
 * channel has its own DMA event, and selecting AUTO mode raises that
 * channel's request for the first sector's CRC value; Semi-CPU, Full-CPU
 * and data capture raise none.
 */
static void test_mcrc_dma_auto_select(void)
{
    QTestState *q = start(false);

    dma_watch(q);
    mw(q, MCRC_CTRL2, M_SEMI | M_FULL << 8 | M_SEMI << 16 | M_FULL << 24);
    mw(q, MCRC_CTRL2, 0);
    for (int k = 1; k <= 4; k++) {
        g_assert_cmpuint(dma_req(q, k), ==, 0);
    }
    for (int n = 1; n <= 4; n++) {
        mode(q, n, M_AUTO);
        for (int k = 1; k <= 4; k++) {
            g_assert_cmpuint(dma_req(q, k), ==, k <= n);
        }
    }
    qtest_quit(q);
}

/*
 * 12.10.3.2.4 (and 12.10.3.2.6, 12.10.3.2.8.1, 12.10.3.2.9,
 * 12.10.3.2.11.4): in AUTO mode the end of every sector's compression
 * raises the channel's DMA request for the next CRC value, none in the
 * middle of a sector; over a block's end into the next block as well.
 */
static void test_mcrc_dma_per_sector(void)
{
    QTestState *q = start(false);

    dma_watch(q);
    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 3);
    mode(q, 1, M_AUTO);
    g_assert_cmpuint(dma_req(q, 1), ==, 1);       /* the first CRC value */
    for (unsigned s = 1; s <= 4; s++) {           /* a block and one more */
        qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, 0);
        pattern(q, 1, 0);
        g_assert_cmpuint(dma_req(q, 1), ==, s);
        pattern(q, 1, 0);
        g_assert_cmpuint(dma_req(q, 1), ==, s + 1);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    for (int k = 2; k <= 4; k++) {
        g_assert_cmpuint(dma_req(q, k), ==, 0);
    }
    qtest_quit(q);
}

/*
 * 12.10.3.2.5 (and 12.10.3.2.8.3): in Semi-CPU mode the controller
 * raises no DMA request at a sector's end (nor in Full-CPU mode,
 * 12.10.3.2.3.3); the same channel put in AUTO does.
 */
static void test_mcrc_dma_semi_none(void)
{
    QTestState *q = start(false);

    dma_watch(q);
    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 4);
    mw(q, MCRC_CTRL2, M_SEMI | M_FULL << 8);
    for (int s = 1; s <= 4; s++) {
        pattern(q, 1, s);
        (void)qtest_readq(q, MCU_MCRC + CH(1) + SECSIG);
        pattern(q, 2, s);
    }
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    for (int k = 1; k <= 4; k++) {
        g_assert_cmpuint(dma_req(q, k), ==, 0);
    }
    mode(q, 1, M_AUTO);
    g_assert_cmpuint(dma_req(q, 1), ==, 1);
    qtest_quit(q);
}

/*
 * 12.10.3.2.4: in AUTO mode a sector's end copies the PSA signature
 * to PSA_SECSIGREG, clears the PSA to 0 and compares PSA_SECSIGREG with
 * CRC_REG; the next sector compresses from 0.
 */
static void test_mcrc_auto_secsig(void)
{
    QTestState *q = start(false);
    uint64_t s1 = psa_ref(psa_ref(0, 0x11), 0x12);
    uint64_t s2 = psa_ref(psa_ref(0, 0x21), 0x22);

    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 2);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, s1);
    pattern(q, 1, 0x11);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==,
                    psa_ref(0, 0x11));
    pattern(q, 1, 0x12);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, s1);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, s1);   /* not sector 2's */
    pattern(q, 1, 0x21);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==,
                    psa_ref(0, 0x21));
    pattern(q, 1, 0x22);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, s2);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 2);
    qtest_quit(q);
}

/*
 * 12.10.3.2.5: in Semi-CPU mode the PSA goes on with the next
 * sector's patterns before the CPU has answered, while PSA_SECSIGREG keeps
 * the finished sector's signature until the next sector ends; read in
 * time, no overrun.
 */
static void test_mcrc_semi_secsig_kept(void)
{
    QTestState *q = start(false);
    uint64_t s1 = psa_ref(psa_ref(0, 0x31), 0x32);
    uint64_t s2 = psa_ref(psa_ref(0, 0x41), 0x42);

    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 2);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 0x31);
    pattern(q, 1, 0x32);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    pattern(q, 1, 0x41);                          /* before the CPU reads */
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==,
                    psa_ref(0, 0x41));
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, s1);
    mw(q, MCRC_STATUS, ST(1, CCIT));
    pattern(q, 1, 0x42);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, s2);
    qtest_quit(q);
}

/*
 * 12.10.3.2.6: a CRC_REG update sets the "CRC_REG is current" flag
 * and the compare clears it: one write serves one sector, the next
 * sector without a new value underruns, a new write serves again.
 */
static void test_mcrc_crc_flag_cleared(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 4);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, psa_ref(0, 0x51));
    pattern(q, 1, 0x51);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    pattern(q, 1, 0x52);                          /* no new CRC_REG */
    g_assert_cmphex(mr(q, MCRC_STATUS) & ST(1, UNDER), ==, ST(1, UNDER));
    (void)mr(q, CH(1) + CURSEC);
    mw(q, MCRC_STATUS, 0x1f);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, psa_ref(0, 0x53));
    pattern(q, 1, 0x53);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.6 and 12.10.3.2.11.4: at an underrun the compare is not
 * used: a stale CRC_REG that equals the sector's signature still gives
 * CRC fail with the underrun (INT_OFFSET 1h, then 19h). The model's
 * reading of TI's two sections, HW-VERIFY in mcrc_pattern().
 */
static void test_mcrc_underrun_no_compare(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 4);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, psa_ref(0, 0x61));
    pattern(q, 1, 0x61);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    pattern(q, 1, 0x61);                          /* CRC_REG not updated */
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==,
                    qtest_readq(q, MCU_MCRC + CH(1) + CRCREG));
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL | UNDER));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x01);
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x19);
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.6: in AUTO mode CRC_REG is written low word then high
 * word (as TI has the DMA do it); the compare takes both: a right low
 * word under a wrong high word fails.
 */
static void test_mcrc_crc_reg_l_then_h(void)
{
    QTestState *q = start(false);
    const uint64_t d1 = 0x0123456789abcdefull, d2 = 0xfedcba9876543210ull;
    uint64_t s1 = psa_ref(0, d1), s2 = psa_ref(0, d2);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 4);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    mw(q, CH(1) + CRCREG, (uint32_t)s1);
    mw(q, CH(1) + CRCREG + 4, s1 >> 32);
    pattern(q, 1, d1);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    mw(q, CH(1) + CRCREG, (uint32_t)s2);
    mw(q, CH(1) + CRCREG + 4, ~(uint32_t)(s2 >> 32));
    pattern(q, 1, d2);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    qtest_quit(q);
}

/*
 * 12.10.3.2.10 (and 12.10.3.3.1.3: the operation starts over with the
 * next block): the sector counter counts a block's sectors and a fail
 * stores it in CURSEC; the model's reading (HW-VERIFY in mcrc_pattern()):
 * the first sector of a block is 1, the next block starts again at 1.
 */
static void test_mcrc_sector_count_per_block(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 2);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    auto_sector(q, 0);                            /* block 1, sector 1 */
    g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 1);
    auto_sector(q, 1);                            /* sector 2 fails */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 2);
    g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 0);
    mw(q, MCRC_STATUS, ST(1, FAIL));
    auto_sector(q, 1);                            /* block 2, sector 1 */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 1);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6 (Table 12-514 "Phantom"): with no interrupt pending
 * INT_OFFSET reads 0; a flag whose enable is off is not pending (the
 * model's HW-VERIFY at mcrc_int_offset()).
 */
static void test_mcrc_int_offset_phantom(void)
{
    QTestState *q = start(false);

    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0);
    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 4);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 1);                             /* CCIT, not enabled */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    mw(q, MCRC_INTS, ST(1, CCIT));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x09);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6: with several interrupts pending INT_OFFSET names
 * the one of highest priority, in Table 12-514's order (the model's
 * reading, HW-VERIFY at mcrc_int_offset(): the lowest offset first), and
 * its read clears that flag only. Channel 1 timeout (WDTOPLD 100: 51.2 us
 * at the model's FICLK 125 MHz), channel 2 CRC fail, channel 3
 * compression complete: 2h, Bh, 21h, then 0.
 */
static void test_mcrc_int_offset_priority(void)
{
    QTestState *q = start(false);

    for (int n = 1; n <= 3; n++) {
        mw(q, CH(n) + PCOUNT, 1);
        mw(q, CH(n) + SCOUNT, 4);
    }
    mw(q, CH(1) + WDTOPLD, 100);
    mw(q, MCRC_INTS, 0x1f1f1f);
    mw(q, MCRC_CTRL2, M_AUTO | M_AUTO << 8 | M_SEMI << 16);
    STEP_US(q, 100);
    qtest_writeq(q, MCU_MCRC + CH(2) + CRCREG, 1);
    pattern(q, 2, 0);
    pattern(q, 3, 0);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==,
                    ST(1, TMO) | ST(2, FAIL) | ST(3, CCIT));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x02);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO) | ST(3, CCIT));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x0b);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x21);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.3.1.3: TI's example block timeout: BCTOPLD 15625 is 5 ms
 * "if CRC is operating at 200 MHz" (5 ms / (64 FICLK periods)): the MCRC
 * clocked at 200 MHz (property clock-hz), the block's first pattern loads
 * BCTOPLD and the timeout comes at 5 ms.
 */
static void test_mcrc_example_timeout_200mhz(void)
{
    QTestState *q = qtest_init(MACHINE
                               " -global ti-k3-mcrc.clock-hz=200000000");

    mw(q, CH(1) + PCOUNT, 128);
    mw(q, CH(1) + SCOUNT, 2048);
    mw(q, CH(1) + BCTOPLD, 15625);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, 0);
    pattern(q, 1, 0);
    STEP_US(q, 4990);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 20);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    g_assert_cmpuint(mr(q, MCRC_INT_OFFSET), ==, 0x21);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.6 (and 12.10.3.2.11: an enable bit per interrupt):
 * the controller has one interrupt request for all channels and
 * conditions (INT_MCRC_INTR, its sysbus output 4): a flag whose enable is
 * off does not raise it, any enabled flag of any channel does.
 */
static void test_mcrc_one_interrupt(void)
{
    QTestState *q = start(false);

    dma_watch(q);
    for (int n = 1; n <= 4; n++) {
        mw(q, CH(n) + PCOUNT, 1);
        mw(q, CH(n) + SCOUNT, 4);
    }
    mw(q, MCRC_INTS, ST(4, CCIT));
    mw(q, MCRC_CTRL2, M_SEMI | M_SEMI << 24);
    pattern(q, 1, 1);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_false(qtest_get_irq(q, 4));          /* not enabled */
    pattern(q, 4, 1);
    g_assert_true(qtest_get_irq(q, 4));
    mw(q, MCRC_STATUS, ST(4, CCIT));
    g_assert_false(qtest_get_irq(q, 4));
    mw(q, MCRC_INTS, ST(1, CCIT));                /* channel 1's flag */
    g_assert_true(qtest_get_irq(q, 4));
    mw(q, MCRC_STATUS, ST(1, CCIT));
    g_assert_false(qtest_get_irq(q, 4));
    qtest_quit(q);
}

/*
 * 12.10.3.2.2 (a data pattern is 8, 16, 32 or 64 bits) and 12.10.3.2.4
 * (narrower writes padded with zeros): each write to PSA_SIGREG, whatever
 * its width, is one pattern for the pattern counter. Semi-CPU, PCOUNT 4:
 * a byte, a halfword, a word and a doubleword end the sector.
 */
static void test_mcrc_pattern_widths(void)
{
    QTestState *q = start(false);
    uint64_t sig = psa_ref(psa_ref(psa_ref(psa_ref(0, 0xa1), 0xb2c3),
                                   0xd4e5f607), 0x0123456789abcdefull);

    mw(q, CH(1) + PCOUNT, 4);
    mw(q, CH(1) + SCOUNT, 1);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_SEMI);
    qtest_writeb(q, MCU_MCRC + CH(1) + PSA, 0xa1);
    qtest_writew(q, MCU_MCRC + CH(1) + PSA, 0xb2c3);
    qtest_writel(q, MCU_MCRC + CH(1) + PSA, 0xd4e5f607);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);   /* three patterns */
    g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 1);
    pattern(q, 1, 0x0123456789abcdefull);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, sig);
    g_assert_cmphex(mr(q, MCRC_BUSY) & 1, ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.2: the CRC fail flag stays set until the CPU clears
 * it: sectors that pass after the failing one leave it set; once cleared,
 * a passing sector raises nothing.
 */
static void test_mcrc_fail_flag_kept(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 8);
    mw(q, MCRC_INTS, ST(1, FAIL));
    mode(q, 1, M_AUTO);
    auto_sector(q, 1);                            /* sector 1 fails */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 1);
    for (int s = 2; s <= 3; s++) {
        auto_sector(q, 0);                        /* sectors 2, 3 pass */
        g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    }
    mw(q, MCRC_STATUS, ST(1, FAIL));
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    auto_sector(q, 0);                            /* sector 4 passes */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: the timeout counter is loaded with WDTOPLD when
 * AUTO or Semi-CPU mode is selected and counts down from there; a
 * Full-CPU or data capture channel has none. WDTOPLD 1000 is 1000 x 64
 * FICLK = 512 us at the model's FICLK 125 MHz.
 */
static void test_mcrc_timeout_semi_select(void)
{
    QTestState *q = start(false);

    for (int n = 1; n <= 3; n++) {
        mw(q, CH(n) + PCOUNT, 4);
        mw(q, CH(n) + SCOUNT, 1);
        mw(q, CH(n) + WDTOPLD, 1000);
    }
    mw(q, MCRC_INTS, 0x1f1f1f);
    STEP_US(q, 1000);                             /* no mode yet */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    mw(q, MCRC_CTRL2, M_SEMI | M_FULL << 8 | M_CAPTURE << 16);
    STEP_US(q, 500);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 20);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    STEP_US(q, 10000);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.5: a data pattern before the counter expires loads it
 * with BCTOPLD: from then the block is timed from that pattern by BCTOPLD
 * and WDTOPLD no longer counts. WDTOPLD 1000 (512 us), BCTOPLD 4000
 * (2048 us); the block's first pattern at 400 us.
 */
static void test_mcrc_timeout_first_pattern(void)
{
    QTestState *q = start(false);

    mw(q, CH(1) + PCOUNT, 4);
    mw(q, CH(1) + SCOUNT, 1);
    mw(q, CH(1) + WDTOPLD, 1000);
    mw(q, CH(1) + BCTOPLD, 4000);
    mw(q, MCRC_INTS, ST(1, TMO));
    mode(q, 1, M_SEMI);
    STEP_US(q, 400);
    pattern(q, 1, 1);                             /* BCTOPLD from here */
    STEP_US(q, 1000);                             /* past WDTOPLD */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 1000);                             /* past 2048 us from select */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    STEP_US(q, 100);                              /* past 2048 us from it */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, TMO));
    qtest_quit(q);
}

/*
 * 12.10.3.2.11.7: TI's restart (byte writes: PSA software reset,
 * mode 0, the mode again, release) starts the channel anew: the half
 * sector written before it is dropped, the next sector is PCOUNT patterns
 * from the restart and is sector 1 of a new block.
 */
static void test_mcrc_restart_anew(void)
{
    QTestState *q = start(false);
    uint64_t s1 = psa_ref(psa_ref(0, 0x71), 0x72);

    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 4);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, s1);
    pattern(q, 1, 0x71);
    pattern(q, 1, 0x72);                          /* sector 1 passes */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    pattern(q, 1, 0x73);                          /* half of sector 2 */
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 1);    /* PSA_SWRE1 */
    mode(q, 1, M_CAPTURE);
    mode(q, 1, M_AUTO);
    qtest_writeb(q, MCU_MCRC + MCRC_CTRL0, 0);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==, 0);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, ~s1);
    pattern(q, 1, 0x71);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);   /* one pattern of two */
    pattern(q, 1, 0x72);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + SECSIG), ==, s1);
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 1);
    qtest_quit(q);
}

/*
 * 12.10.3.2.13: a read under emulation masks no event either: a
 * debugger's read of PSA_SECSIGREG returns the signature but is not the
 * CPU's read, so the next sector still overruns; after a functional read
 * it does not.
 */
static void test_mcrc_debug_secsig(void)
{
    QTestState *q = start(false);
    uint64_t sec = MCU_MCRC + CH(1) + SECSIG;
    uint64_t s1 = psa_ref(0, 0x81);

    mw(q, CH(1) + PCOUNT, 1);
    mw(q, CH(1) + SCOUNT, 8);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_SEMI);
    pattern(q, 1, 0x81);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    g_assert_cmphex(debug_readl(q, sec), ==, (uint32_t)s1);
    g_assert_cmphex(debug_readl(q, sec + 4), ==, (uint32_t)(s1 >> 32));
    mw(q, MCRC_STATUS, ST(1, CCIT));
    pattern(q, 1, 0x82);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT | OVER));
    mw(q, MCRC_STATUS, ST(1, CCIT | OVER));
    (void)qtest_readq(q, sec);
    pattern(q, 1, 0x83);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, CCIT));
    qtest_quit(q);
}

/*
 * 12.10.3.2.4 (in Full-CPU mode the CPU decides how many patterns
 * are compressed) and 12.10.3.2.3.3 (all counters disabled): with PCOUNT,
 * SCOUNT, WDTOPLD and BCTOPLD programmed, a Full-CPU channel ends no
 * sector: the PSA compresses on and is not cleared, no flag, no BUSY, no
 * CURSEC, no timeout.
 */
static void test_mcrc_full_cpu_no_sectors(void)
{
    QTestState *q = start(false);
    uint64_t sig = 0;

    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 1);
    mw(q, CH(1) + WDTOPLD, 100);
    mw(q, CH(1) + BCTOPLD, 100);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_FULL);
    for (uint64_t i = 1; i <= 5; i++) {
        pattern(q, 1, i);
        sig = psa_ref(sig, i);
    }
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + CH(1) + PSA), ==, sig);
    g_assert_cmphex(mr(q, MCRC_BUSY), ==, 0);
    g_assert_cmpuint(mr(q, CH(1) + CURSEC), ==, 0);
    STEP_US(q, 1000);                             /* 100 x 64 FICLK: 51 us */
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * 12.10.3.3.1.3 (the DMA updates CRC_REG "after some time", once the
 * sector's data has started) and 12.10.3.2.6 (the flag is checked at the
 * sector's end): a CRC_REG written after the sector's first pattern but
 * before its last serves that sector: no underrun, and the compare uses
 * it (a wrong one written so fails).
 */
static void test_mcrc_crc_reg_mid_sector(void)
{
    QTestState *q = start(false);
    uint64_t s1 = psa_ref(psa_ref(0, 0x91), 0x92);

    mw(q, CH(1) + PCOUNT, 2);
    mw(q, CH(1) + SCOUNT, 4);
    mw(q, MCRC_INTS, 0x1f);
    mode(q, 1, M_AUTO);
    pattern(q, 1, 0x91);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, s1);
    pattern(q, 1, 0x92);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, 0);
    pattern(q, 1, 0x91);
    qtest_writeq(q, MCU_MCRC + CH(1) + CRCREG, ~s1);
    pattern(q, 1, 0x92);
    g_assert_cmphex(mr(q, MCRC_STATUS), ==, ST(1, FAIL));
    qtest_quit(q);
}

/* ---- LBIST (sheet 76; TRM 12.10.4.2.4, 5.5.21.1.1) ---- */

#define CTRL_MMR0       0x00100000u
#define LB_C7X0         (CTRL_MMR0 + 0xc080)    /* DSP0 (C7X0) LBIST */
#define LB_CTRL         0x00
#define LB_PATCOUNT     0x04
#define LB_SEED0        0x08
#define LB_SEED1        0x0c
#define LB_SPARE0       0x10
#define LB_STAT         0x18
#define LB_MISR         0x1c
#define VIM_C7X0_LBIST  295                     /* appendix: C7X0 done */
#define C7X0_MISR       0x57b0478fu             /* TRM 5.5.21.1.1 */

/* TRM 12.10.4.2.4.2 steps 1-3d with TI's values (5.5.21.1.1.5) */
static void lbist_start(QTestState *q, uint32_t b)
{
    uint32_t base = (3u << 8) | (1u << 7) | 2;   /* DC_DEF 3, LOAD_DIV, 2 */

    qtest_writel(q, b + LB_CTRL, (3u << 8) | 2);
    qtest_writel(q, b + LB_CTRL, base);
    qtest_writel(q, b + LB_PATCOUNT, (0x3fc0u << 16) | (0xfu << 4) | 4);
    qtest_writel(q, b + LB_SEED0, 0xffffffff);
    qtest_writel(q, b + LB_SEED1, 0x1fffff);
    qtest_writel(q, b + LB_SPARE0, 1);           /* isolation */
    qtest_writel(q, b + LB_CTRL, base | (0xfu << 12));
    qtest_writel(q, b + LB_CTRL, base | (0xfu << 12) | (1u << 31));
    qtest_writel(q, b + LB_CTRL, base | (0xfu << 12) | (1u << 31) |
                 (0xfu << 24));
}

static void lbist_run(QTestState *q, uint32_t b)
{
    lbist_start(q, b);
    STEP_US(q, 1000);
}

#define LB_DONE         0x80000000u
#define LB_RUNNING      0x00008000u
#define LB_CTRL_RUN     ((3u << 8) | (1u << 7) | 2 | (0xfu << 12) | \
                         (1u << 31) | (0xfu << 24))

/*
 * 12.10.4.2.4.2 step 4: LBIST_STAT bist_running (bit 15) reads 1
 * while the run goes on (the model's run: "lbist-run-ns", 10 us), with
 * BIST_DONE 0 and no done interrupt; at its end bist_running 0, BIST_DONE
 * 1 and the done interrupt (step 5). A run stopped half-way by bist_reset
 * 0 (the macro back in reset) or by bist_run 0 ends neither way: no
 * BIST_DONE, no interrupt, however long one waits.
 */
static void test_lbist_running(void)
{
    QTestState *q = start(true);
    uint32_t b = LB_C7X0;

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_start(q, b);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & (LB_DONE | LB_RUNNING),
                    ==, LB_RUNNING);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    STEP_US(q, 5);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & (LB_DONE | LB_RUNNING),
                    ==, LB_RUNNING);
    /* a second bist_run Fh write while running restarts nothing */
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN);
    STEP_US(q, 6);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & (LB_DONE | LB_RUNNING),
                    ==, LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_writel(q, b + LB_STAT, 2u << 8);       /* compacted MISR */
    (void)qtest_readl(q, b + LB_STAT);
    g_assert_cmphex(qtest_readl(q, b + LB_MISR), ==, C7X0_MISR);

    /* exit, then a run stopped by bist_reset 0 (bist_run still Fh) */
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN & ~(0xfu << 24));
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN & ~(0xfu << 24 | 1u << 31));
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & (LB_DONE | LB_RUNNING),
                    ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN & ~(0xfu << 24));
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN);
    STEP_US(q, 2);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_RUNNING, ==,
                    LB_RUNNING);
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN & ~(1u << 31));
    STEP_US(q, 1000);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & (LB_DONE | LB_RUNNING),
                    ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));

    /* a run stopped by bist_run 0 */
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN & ~(0xfu << 24));
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN);
    STEP_US(q, 2);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_RUNNING, ==,
                    LB_RUNNING);
    qtest_writel(q, b + LB_CTRL, LB_CTRL_RUN & ~(0xfu << 24));
    STEP_US(q, 1000);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & (LB_DONE | LB_RUNNING),
                    ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_quit(q);
}

/*
 * 12.10.4.2.4.3: the exit sequence (bist_run 0, then bist_reset 0)
 * ends the test: BIST_DONE and the done interrupt drop (the model's
 * HW-VERIFY at the LBIST write), and the next run completes again.
 */
static void test_lbist_exit(void)
{
    QTestState *q = start(true);
    uint32_t base = (3u << 8) | (1u << 7) | 2 | (0xfu << 12);

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_run(q, LB_C7X0);
    g_assert_cmphex(qtest_readl(q, LB_C7X0 + LB_STAT) & 0x80008000u, ==,
                    0x80000000u);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_writel(q, LB_C7X0 + LB_STAT, 2u << 8);  /* compacted MISR */
    (void)qtest_readl(q, LB_C7X0 + LB_STAT);
    g_assert_cmphex(qtest_readl(q, LB_C7X0 + LB_MISR), ==, C7X0_MISR);
    qtest_writel(q, LB_C7X0 + LB_CTRL, base | (1u << 31));   /* run 0 */
    qtest_writel(q, LB_C7X0 + LB_CTRL, base);                /* reset 0 */
    g_assert_cmphex(qtest_readl(q, LB_C7X0 + LB_STAT) & 0x80000000u, ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
    lbist_run(q, LB_C7X0);
    g_assert_cmphex(qtest_readl(q, LB_C7X0 + LB_STAT) & 0x80000000u, ==,
                    0x80000000u);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
    qtest_quit(q);
}

/*
 * TRM 12.10.4.2.4.2 step 6 and sheet 76 LBIST_STAT: OUT_MUX_CTL (9:8) and
 * MISR_MUX_CTL (7:0) choose what LBIST_MISR shows. After a run, only
 * OUT_MUX_CTL 1x (2 and 3) with MISR_MUX_CTL 0 gives the compacted MISR;
 * the PID (00), the CTRL ID (01) and the segments 1-32 do not (the model
 * reads 0 for them: TI gives no values, HW-VERIFY). TI U-Boot's
 * lbist_get_misr() writes STAT 0x200 and reads LBIST_MISR at once.
 */
static void test_lbist_out_mux(void)
{
    QTestState *q = start(true);
    uint32_t b = LB_C7X0;
    static const uint32_t other[] = { 0x000, 0x100, 0x201, 0x220, 0x2ff,
                                      0x101 };

    lbist_run(q, b);
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, LB_DONE);
    qtest_writel(q, b + LB_STAT, 0x200);       /* U-Boot: no STAT read */
    g_assert_cmphex(qtest_readl(q, b + LB_MISR), ==, C7X0_MISR);
    for (int i = 0; i < ARRAY_SIZE(other); i++) {
        qtest_writel(q, b + LB_STAT, other[i]);
        g_assert_cmphex(qtest_readl(q, b + LB_STAT), ==, LB_DONE | other[i]);
        g_assert_cmphex(qtest_readl(q, b + LB_MISR), !=, C7X0_MISR);
    }
    qtest_writel(q, b + LB_STAT, 0x300);       /* 1x: 3 selects it too */
    (void)qtest_readl(q, b + LB_STAT);
    g_assert_cmphex(qtest_readl(q, b + LB_MISR), ==, C7X0_MISR);
    qtest_quit(q);
}

/* ---- PBIST (sheet 216; TRM 12.10.5.5, 5.5.27.1.1) ---- */

#define PBIST3          0x03370000u
#define PBIST14         0x033c0000u
#define MCU_PBIST0      0x40e00000u
#define VIM_PBIST3      307
#define VIM_MCU_PBIST0  47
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

/* TRM Table 5-148: common to the ROM tests (RF0L..RF4U), DLR bits 4, 8, 9 */
static const PbReg pb_rom_common[] = {
    { PB_L0, 0 }, { PB_DLR, 0x310 },
    { 0x000, 0x00000001 }, { 0x040, 0x00003123 },
    { 0x004, 0x0513fc02 }, { 0x044, 0x00000002 },
    { 0x008, 0x00000003 }, { 0x048, 0x00000000 },
    { 0x00c, 0x00000004 }, { 0x04c, 0x00000028 },
    { 0x010, 0x64000044 }, { 0x050, 0x00000000 },
};

/*
 * MCU_PBIST0's ROM vectors 0 and 2 (TRM Tables 5-169, 5-171): CA0-3,
 * CL0-3, I0-3 alike; RAMT, CSR, CMS (vector 2 gives none) and the MISR
 * (D = E) differ.
 */
static void pb_rom_vector(QTestState *q, uint32_t ramt, uint32_t csr,
                          int cms, uint32_t misr)
{
    static const PbReg r[] = {
        { PB_CA0 + 8, 0xfff }, { PB_CL0, 0xff }, { PB_CA0 + 12, 0 },
        { PB_I0, 1 }, { PB_CL0 + 4, 0xf }, { PB_I0 + 12, 0 },
        { PB_I0 + 8, 0xb }, { PB_CL0 + 8, 0xb }, { PB_CA0 + 4, 0xfff },
        { PB_CA0, 0 }, { PB_CL0 + 12, 0xfff }, { PB_I0 + 4, 0x10 },
    };

    qtest_writel(q, MCU_PBIST0 + PB_D, misr);
    qtest_writel(q, MCU_PBIST0 + PB_E, misr);
    pb_write(q, MCU_PBIST0, r, ARRAY_SIZE(r));
    qtest_writel(q, MCU_PBIST0 + PB_RAMT, ramt);
    qtest_writel(q, MCU_PBIST0 + PB_CSR, csr);
    if (cms >= 0) {
        qtest_writel(q, MCU_PBIST0 + PB_CMS, cms);
    }
}

/*
 * 12.10.5.2, and P9, 12.10.5.5.2.3 step 9: MCU_PBIST0 has more than
 * one ROM vector: the ROM program (RF0-RF4) is loaded once, each vector
 * is run with its control registers, the exit sequence between runs; each
 * run passes with its own MISR in FSRDL0.
 */
static void test_pbist_rom_two_vectors(void)
{
    QTestState *q = start(true);
    uint32_t b = MCU_PBIST0;

    qtest_irq_intercept_in(q, VIM_PATH);
    qtest_writel(q, b + PB_PACT, 1);
    qtest_writel(q, b + PB_MARGIN, 0x7);
    pb_write(q, b, pb_rom_common, ARRAY_SIZE(pb_rom_common));
    pb_rom_vector(q, 0x00002024, 0x00000001, 1, 0x9bd7c901);
    qtest_writel(q, b + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_MCU_PBIST0));
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, 0x9bd7c901);
    pbist_exit(q, b);
    g_assert_false(qtest_get_irq(q, VIM_MCU_PBIST0));

    /* vector 2: control registers only, the program stays */
    qtest_writel(q, b + PB_PACT, 1);
    qtest_writel(q, b + PB_MARGIN, 0x7);
    qtest_writel(q, b + PB_L0, 0);
    qtest_writel(q, b + PB_DLR, 0x310);
    pb_rom_vector(q, 0x00022024, 0x00000004, -1, 0x0978a750);
    qtest_writel(q, b + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_true(qtest_get_irq(q, VIM_MCU_PBIST0));
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, 0x0978a750);
    pbist_exit(q, b);
    qtest_quit(q);
}

/*
 * 12.10.5.5.2.1 step 13: PBIST3 has two positive-test vectors (TRM
 * Table 5-118): the test is run once per ALGO/RINFO pair (the exit
 * sequence between, so each run's done interrupt is seen); both pass.
 */
static void test_pbist_positive_two_vectors(void)
{
    QTestState *q = start(true);
    static const struct { uint32_t algo, rl, ru; } v[] = {
        { 0x5, 0x000155aa, 0 }, { 0xa, 0xc7240000, 0x000006ca },
    };
    uint32_t b = PBIST3;

    qtest_irq_intercept_in(q, VIM_PATH);
    for (int i = 0; i < ARRAY_SIZE(v); i++) {
        const PbReg r[] = {
            { PB_PACT, 1 }, { PB_CMS, 1 }, { PB_MARGIN, 0x7 }, { PB_L0, 0 },
            { PB_ALGO, v[i].algo }, { PB_RINFOL, v[i].rl },
            { PB_RINFOU, v[i].ru }, { PB_OVER, 0 },
            { PB_DLR, 0x14 },                    /* ROM-based, config */
        };

        g_assert_false(qtest_get_irq(q, VIM_PBIST3));
        pb_write(q, b, r, ARRAY_SIZE(r));
        STEP_US(q, 10000);
        g_assert_true(qtest_get_irq(q, VIM_PBIST3));
        g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + PB_FSRF1), ==, 0);
        pbist_exit(q, b);
    }
    qtest_quit(q);
}

/*
 * 12.10.5.4: the fail status registers are read-only: after TI's
 * negative test (Tables 5-87, 5-89: FSRF0/1 1, FSRDL0/1 FFFFFFFFh)
 * writes leave them.
 */
static void test_pbist_status_ro(void)
{
    QTestState *q = start(false);
    static const PbReg neg[] = {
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
        /* Table 5-89, PBIST14 */
        { PB_CA0, 0 }, { PB_CA0 + 4, 0x1ff }, { PB_CA0 + 8, 0x1ff },
        { PB_CA0 + 12, 0 }, { PB_CL0, 0x7f }, { PB_CL0 + 4, 3 },
        { PB_CL0 + 8, 8 }, { PB_CL0 + 12, 0x1ff }, { PB_I0, 1 },
        { PB_I0 + 4, 4 }, { PB_I0 + 8, 8 }, { PB_I0 + 12, 0 },
        { PB_RAMT, 0x011d2528 }, { PB_CSR, 0x20000000 }, { PB_CMS, 0 },
    };
    static const uint32_t ro[] = { PB_FSRF0, PB_FSRF1, PB_FSRDL0, PB_FSRDL1 };
    uint32_t b = PBIST14, before;

    qtest_writel(q, b + PB_PACT, 1);
    qtest_writel(q, b + PB_MARGIN, 0x7);
    pb_write(q, b, neg, ARRAY_SIZE(neg));
    qtest_writel(q, b + PB_STR, 1);
    STEP_US(q, 10000);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRF0), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + PB_FSRDL0), ==, 0xffffffff);
    for (int i = 0; i < ARRAY_SIZE(ro); i++) {
        before = qtest_readl(q, b + ro[i]);
        qtest_writel(q, b + ro[i], 0);
        g_assert_cmphex(qtest_readl(q, b + ro[i]), ==, before);
        qtest_writel(q, b + ro[i], 0x5a5a5a5a);
        g_assert_cmphex(qtest_readl(q, b + ro[i]), ==, before);
    }
    pbist_exit(q, b);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    static const struct { const char *path; void (*fn)(void); } t[] = {
        { "dcc/clock-select", test_dcc_clock_select },
        { "dcc/valid0-window", test_dcc_valid0_window },
        { "dcc/error-cause", test_dcc_error_cause },
        { "dcc/restart-after-error", test_dcc_restart_after_error },
        { "dcc/debug-read-registers", test_dcc_debug_read_registers },
        { "dcc/debug-read-fifo", test_dcc_debug_read_fifo },
        { "dcc/done-restart", test_dcc_done_restart },
        { "dcc/fifo-done", test_dcc_fifo_done },
        { "dcc/fifo-nonerr-single", test_dcc_fifo_nonerr_single },
        { "dcc/fifo-full", test_dcc_fifo_full },
        { "dcc/fifo-empty-read", test_dcc_fifo_empty_read },
        { "dcc/fifo-capture-no-read", test_dcc_fifo_capture_no_read },
        { "dcc/fifo-own-pointers", test_dcc_fifo_own_pointers },
        { "mcrc/four-channels", test_mcrc_four_channels },
        { "mcrc/compare-64", test_mcrc_compare_64 },
        { "mcrc/crc-reg-kept", test_mcrc_crc_reg_kept },
        { "mcrc/cursec-freeze", test_mcrc_cursec_freeze },
        { "mcrc/semi-cursec", test_mcrc_semi_cursec },
        { "mcrc/swreset-cursec", test_mcrc_swreset_cursec },
        { "mcrc/counters-inactive", test_mcrc_counters_inactive },
        { "mcrc/ccit-semi-only", test_mcrc_ccit_semi_only },
        { "mcrc/semi-no-fail", test_mcrc_semi_no_fail },
        { "mcrc/timeout-reload", test_mcrc_timeout_reload },
        { "mcrc/unimplemented-read", test_mcrc_unimplemented_read },
        { "mcrc/example-auto-timer", test_mcrc_example_auto_timer },
        { "mcrc/example-auto-sw", test_mcrc_example_auto_sw },
        { "mcrc/example-semi", test_mcrc_example_semi },
        { "mcrc/example-full-cpu", test_mcrc_example_full_cpu },
        { "mcrc/dma-auto-select", test_mcrc_dma_auto_select },
        { "mcrc/dma-per-sector", test_mcrc_dma_per_sector },
        { "mcrc/dma-semi-none", test_mcrc_dma_semi_none },
        { "mcrc/auto-secsig", test_mcrc_auto_secsig },
        { "mcrc/semi-secsig-kept", test_mcrc_semi_secsig_kept },
        { "mcrc/crc-flag-cleared", test_mcrc_crc_flag_cleared },
        { "mcrc/underrun-no-compare", test_mcrc_underrun_no_compare },
        { "mcrc/crc-reg-l-then-h", test_mcrc_crc_reg_l_then_h },
        { "mcrc/sector-count-per-block", test_mcrc_sector_count_per_block },
        { "mcrc/int-offset-phantom", test_mcrc_int_offset_phantom },
        { "mcrc/int-offset-priority", test_mcrc_int_offset_priority },
        { "mcrc/example-timeout-200mhz", test_mcrc_example_timeout_200mhz },
        { "mcrc/one-interrupt", test_mcrc_one_interrupt },
        { "mcrc/pattern-widths", test_mcrc_pattern_widths },
        { "mcrc/fail-flag-kept", test_mcrc_fail_flag_kept },
        { "mcrc/timeout-semi-select", test_mcrc_timeout_semi_select },
        { "mcrc/timeout-first-pattern", test_mcrc_timeout_first_pattern },
        { "mcrc/restart-anew", test_mcrc_restart_anew },
        { "mcrc/debug-secsig", test_mcrc_debug_secsig },
        { "mcrc/full-cpu-no-sectors", test_mcrc_full_cpu_no_sectors },
        { "mcrc/crc-reg-mid-sector", test_mcrc_crc_reg_mid_sector },
        { "lbist/exit", test_lbist_exit },
        { "lbist/out-mux", test_lbist_out_mux },
        { "lbist/running", test_lbist_running },
        { "pbist/rom-two-vectors", test_pbist_rom_two_vectors },
        { "pbist/positive-two-vectors", test_pbist_positive_two_vectors },
        { "pbist/status-ro", test_pbist_status_ro },
    };

    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        g_autofree char *p = g_strdup_printf("/j784s4-diag-doc-behav/%s",
                                             t[i].path);

        qtest_add_func(p, t[i].fn);
    }
    return g_test_run();
}
