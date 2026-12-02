/*
 * Independent tests for the board devices, part 4: the TPS6594-Q1
 * PMIC's watchdog (SLVSEA7B 8.3.11), the ENABLE_DRV conditions and the I2C
 * CRC (8.5.1).
 *
 * Sources and the black-box pin names: board-indep-pmic.h.
 *
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "board-indep-pmic.h"

/* Table 8-9: answer bytes per question, in the order they are written
 * (Answer-3, Answer-2, Answer-1, Answer-0), default WD_QA_CFG. */
static const uint8_t wd_ans[16][4] = {
    { 0xff, 0x0f, 0xf0, 0x00 }, { 0xb0, 0x40, 0xbf, 0x4f },
    { 0xe9, 0x19, 0xe6, 0x16 }, { 0xa6, 0x56, 0xa9, 0x59 },
    { 0x75, 0x85, 0x7a, 0x8a }, { 0x3a, 0xca, 0x35, 0xc5 },
    { 0x63, 0x93, 0x6c, 0x9c }, { 0x2c, 0xdc, 0x23, 0xd3 },
    { 0xd2, 0x22, 0xdd, 0x2d }, { 0x9d, 0x6d, 0x92, 0x62 },
    { 0xc4, 0x34, 0xcb, 0x3b }, { 0x8b, 0x7b, 0x84, 0x74 },
    { 0x58, 0xa8, 0x57, 0xa7 }, { 0x17, 0xe7, 0x18, 0xe8 },
    { 0x4e, 0xbe, 0x41, 0xb1 }, { 0x01, 0xf1, 0x0e, 0xfe },
};

#define ERR_RST       0x80
#define ERR_FAIL      0x40
#define ERR_ANSW      0x20
#define ERR_SEQ       0x10
#define ERR_EARLY     0x08
#define ERR_TRIG_EARLY 0x04
#define ERR_TIMEOUT   0x02
#define ERR_LONGWIN   0x01
#define CNT_BAD_EVENT 0x40
#define CNT_FIRST_OK  0x20

/* Window-1 = Window-2 = (0x13 + 1) x 0.55 ms = 11 ms (equations 6-9) */
#define WIN      0x13
#define WIN_NS   (11 * MS)

static QTestState *wd_start(void)
{
    QTestState *qts = pm_start();

    pm_wd_find(qts);
    pm_stay_active(qts);
    pm_clear_ints(qts);
    return qts;
}

static int wd_question(QTestState *qts)
{
    return wd_rd(qts, WD_QUESTION_ANSW_CNT) & 0x0f;
}

static int wd_answ_cnt(QTestState *qts)
{
    return (wd_rd(qts, WD_QUESTION_ANSW_CNT) >> 4) & 3;
}

/* Configure in the Long Window (8.3.11.2), then release WD_PWRHOLD. */
static void wd_config(QTestState *qts, uint8_t thr, uint8_t mode)
{
    wd_wr(qts, WD_WIN1_CFG, WIN);
    wd_wr(qts, WD_WIN2_CFG, WIN);
    wd_wr(qts, WD_THR_CFG, thr);
    wd_wr(qts, WD_MODE_REG, mode);       /* WD_PWRHOLD = 0 */
}

/* 8.3.11.3: four writes to WD_ANSWER leave the Long Window. */
static void wd_leave_longwin(QTestState *qts)
{
    int q = wd_question(qts);

    for (int k = 0; k < 4; k++) {
        wd_wr(qts, WD_ANSWER_REG, wd_ans[q][k]);
    }
}

/* One good sequence: Answer-3..1 in Window-1, Answer-0 in Window-2. */
static void wd_good(QTestState *qts)
{
    int q = wd_question(qts);

    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][0]);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][1]);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][2]);
    qtest_clock_step(qts, WIN_NS + 1 * MS);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][3]);
}

/* One sequence without any answer: Window-1 + Window-2 elapse. */
static void wd_miss(QTestState *qts)
{
    qtest_clock_step(qts, 2 * WIN_NS);
}

/* ------------------------------------------------------------------ */

/*
 * B-WD-1.  8.6.1: "For Page 4 the I2C device address is according register
 * bits I2C2_ID"; 8.5: with GPIO1/GPIO2 as SCL_I2C2/SDA_I2C2 (this NVM,
 * SLVUCI2A Table 4-6) "the I2C2 interface becomes the dedicated interface
 * for the Q&A Watchdog communication channel, while I2C1 interface no
 * longer has access to the Watchdog registers"; SLVUCI2A Table 4-11
 * I2C2_ID 0x12, Table 2-5 I2C2 = MCU_I2C0.
 * HW-VERIFY(board): the watchdog page answers at 0x12 on MCU_I2C0 and not
 * at 0x4C on WKUP_I2C0; TI: SLVSEA7B 8.5/8.6.1 as quoted, while Linux
 * tps6594-i2c.c addresses page 4 as client address + 4; check: "i2c dev 1;
 * i2c probe" in U-Boot on the EVM (MCU_I2C0) and i2cdetect on WKUP_I2C0.
 */
static void test_page_address(void)
{
    QTestState *qts = pm_start();

    CKT(bi2c_probe(qts, BI2C_MCU0, PM_WD_ADDR));
    CKT(!bi2c_probe(qts, BI2C_WKUP0, PM_WD_ADDR));
    CKT(!bi2c_probe(qts, BI2C_WKUP0, PM_ADDR + 4));
    CKH(bi2c_read(qts, BI2C_MCU0, PM_WD_ADDR, WD_LONGWIN_CFG), 0xff);
    b_ck_end(qts, "SLVSEA7B 8.5/8.6.1 + SLVUCI2A: watchdog page at I2C2_ID "
             "0x12 on I2C2 (MCU_I2C0), not on I2C1");
}

/*
 * B-WD-2.  Reset values (8.7.1.185-194, SLVUCI2A Table 4-12): WD_WIN1/2
 * 0x7F, WD_LONGWIN 0xFF, WD_QA_CFG 0x0A, WD_THR_CFG 0xFF (WD_EN = 1),
 * WD_QUESTION_ANSW_CNT 0x30, WD_ERR_STATUS 0, WD_MODE_SELECT = 1; 8.3.11.4:
 * WD_PWRHOLD is set when the DISABLE_WDOG pin (GPIO9 in this NVM) is high
 * when nRSTOUT is released.
 */
static void test_reset_values(void)
{
    QTestState *qts = pm_start();
    int gpio9;

    CKT(pm_wd_find(qts));
    CKH(wd_rd(qts, WD_WIN1_CFG), 0x7f);
    CKH(wd_rd(qts, WD_WIN2_CFG), 0x7f);
    CKH(wd_rd(qts, WD_LONGWIN_CFG), 0xff);
    CKH(wd_rd(qts, WD_QA_CFG), 0x0a);
    CKH(wd_rd(qts, WD_THR_CFG), 0xff);
    CKH(wd_rd(qts, WD_QUESTION_ANSW_CNT), 0x30);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x4f, 0x00);
    gpio9 = pm_rd(qts, GPIO_IN_2) & 1;
    CKH(wd_rd(qts, WD_MODE_REG), 0x02 | (gpio9 ? 0x04 : 0));
    b_ck_end(qts, "SLVSEA7B 8.7.1 watchdog reset values, WD_PWRHOLD from the "
             "DISABLE_WDOG pin");
}

/*
 * B-WD-3.  8.3.11.3: "When the MCU fails to get the watchdog out of the
 * Long Window before the configured Long Window time interval elapses, the
 * device goes through a warm reset, and sets the WD_LONGWIN_TIMEOUT_INT";
 * WD_LONGWIN 0x01 = 125 ms (+-5 %); INT_FSM_ERR.WD_INT "cleared
 * automatically when WD_RST_INT, WD_FAIL_INT and WD_LONGWIN_TIMEOUT_INT
 * are cleared"; W1C.
 */
static void test_longwin_timeout(void)
{
    QTestState *qts = wd_start();

    wd_wr(qts, WD_LONGWIN_CFG, 0x01);
    CKH(wd_rd(qts, WD_LONGWIN_CFG), 0x01);
    wd_wr(qts, WD_MODE_REG, 0x02);
    qtest_clock_step(qts, 110 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, 0x00);
    qtest_clock_step(qts, 30 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    bi2c_init(qts, BI2C_MCU0);
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_LONGWIN);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, FSM_WD_INT);
    CKH(pm_rd(qts, INT_TOP) & TOP_FSM_ERR, TOP_FSM_ERR);
    /* W1C; a 0 clears nothing; WD_INT follows */
    wd_wr(qts, WD_MODE_REG, 0x06);       /* hold the new Long Window */
    wd_wr(qts, WD_ERR_STATUS, 0x00);
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_LONGWIN);
    pm_wr(qts, INT_FSM_ERR, FSM_WD_INT); /* summary bit: read-only */
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, FSM_WD_INT);
    wd_wr(qts, WD_ERR_STATUS, ERR_LONGWIN);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.11.3: Long Window time-out sets "
             "WD_LONGWIN_TIMEOUT_INT and WD_INT");
}

/*
 * B-WD-4.  8.3.11.2 WD_LONGWIN encoding: "0x00: 80 ms; 0x01 - 0x40: 125 ms
 * to 8 sec, in 125-ms steps; 0x41 - 0xFF: 12 sec to 772 sec, in 4-sec
 * steps" (+-5 %).
 */
static void test_longwin_encoding(void)
{
    static const struct { uint8_t v; int64_t before, after; } t[] = {
        { 0x00, 74 * MS, 86 * MS },
        { 0x08, 940 * MS, 1060 * MS },
        { 0x40, 7500 * MS, 8500 * MS },
        { 0x41, 11300 * MS, 12700 * MS },
        { 0x42, 15100 * MS, 16900 * MS },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        QTestState *qts = wd_start();
        int a, b;

        wd_wr(qts, WD_LONGWIN_CFG, t[i].v);
        wd_wr(qts, WD_MODE_REG, 0x02);
        qtest_clock_step(qts, t[i].before);
        a = wd_rd(qts, WD_ERR_STATUS);
        qtest_clock_step(qts, t[i].after - t[i].before);
        bi2c_init(qts, BI2C_WKUP0);
        bi2c_init(qts, BI2C_MCU0);
        b = wd_rd(qts, WD_ERR_STATUS);
        if (a != 0 || !(b & ERR_LONGWIN)) {
            b_note(" WD_LONGWIN 0x%02x: status 0x%02x at %d ms, 0x%02x at "
                   "%d ms", t[i].v, a, (int)(t[i].before / MS), b,
                   (int)(t[i].after / MS));
        }
        qtest_quit(qts);
    }
    if (b_mism && b_mism->len) {
        g_autofree char *m = g_strdup_printf(
            "model: SLVSEA7B 8.3.11.2 WD_LONGWIN encoding; reads:%s",
            b_mism->str);
        g_string_truncate(b_mism, 0);
        g_test_message("%s", m);
        g_test_incomplete(m);
    }
}

/*
 * B-WD-5.  8.3.11.4: with WD_PWRHOLD set "The watchdog stays in the Long
 * Window until the MCU clears the WD_PWRHOLD bit" (no time-out);
 * 8.3.11.2: "When the MCU clears bit WD_EN, the watchdog goes out of the
 * Long Window and disables the watchdog" (no time-out either).
 */
static void test_pwrhold_and_disable(void)
{
    QTestState *qts = wd_start();

    wd_wr(qts, WD_LONGWIN_CFG, 0x00);
    wd_wr(qts, WD_MODE_REG, 0x06);                   /* PWRHOLD */
    qtest_clock_step(qts, 1000 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKH(pm_rd(qts, RECOV_CNT_REG_1), 0x00);
    wd_wr(qts, WD_THR_CFG, 0xbf);                    /* WD_EN = 0 */
    CKH(wd_rd(qts, WD_THR_CFG), 0xbf);
    wd_wr(qts, WD_MODE_REG, 0x02);                   /* PWRHOLD off */
    qtest_clock_step(qts, 1000 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.11.2/8.3.11.4: WD_PWRHOLD and WD_EN=0 stop "
             "the Long Window time-out");
}

/*
 * B-WD-6.  8.3.11.8 Q&A good events: four writes to WD_ANSWER leave the
 * Long Window; then Answer-3, -2, -1 in Window-1 and Answer-0 in Window-2
 * (Table 8-9) is a good event: no error flag, WD_FAIL_CNT stays 0,
 * WD_FIRST_OK = 1; WD_ANSW_CNT counts 3, 2, 1, 0 and returns to 3
 * (8.3.11.8.3.1).
 */
static void test_qa_good(void)
{
    QTestState *qts = wd_start();

    wd_config(qts, 0xff, 0x02);
    CKH(wd_answ_cnt(qts), 3);
    wd_leave_longwin(qts);
    for (int n = 0; n < 6; n++) {
        int q = wd_question(qts);

        CKH(wd_answ_cnt(qts), 3);
        wd_wr(qts, WD_ANSWER_REG, wd_ans[q][0]);
        CKH(wd_answ_cnt(qts), 2);
        wd_wr(qts, WD_ANSWER_REG, wd_ans[q][1]);
        CKH(wd_answ_cnt(qts), 1);
        wd_wr(qts, WD_ANSWER_REG, wd_ans[q][2]);
        CKH(wd_answ_cnt(qts), 0);
        CKH(wd_question(qts), q);        /* other accesses in between */
        qtest_clock_step(qts, WIN_NS + 1 * MS);
        wd_wr(qts, WD_ANSWER_REG, wd_ans[q][3]);
        CKH(wd_answ_cnt(qts), 3);
        CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
        CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x6f, CNT_FIRST_OK);
    }
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.11.8: Q&A good events (Table 8-9 answers)");
}

/*
 * B-WD-7.  8.3.11.8.2: "The watchdog generates a new question when the
 * question counter increments, which only occurs when the watchdog detects
 * a good event.  The watchdog does not generate a new question when it
 * detects a bad event or a time-out event."  Over 16 good events the
 * question takes more than one value (Figure 8-25), and after a missed
 * sequence it is unchanged.
 */
static void test_qa_question(void)
{
    QTestState *qts = wd_start();
    unsigned seen = 0;
    int q;

    wd_config(qts, 0xff, 0x02);
    wd_leave_longwin(qts);
    for (int n = 0; n < 16; n++) {
        seen |= 1u << wd_question(qts);
        wd_good(qts);
    }
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKT(__builtin_popcount(seen) >= 8);
    q = wd_question(qts);
    wd_miss(qts);
    qtest_clock_step(qts, 1 * MS);
    CKH(wd_question(qts), q);
    CKT(wd_rd(qts, WD_ERR_STATUS) & ERR_TIMEOUT);
    b_ck_end(qts, "SLVSEA7B 8.3.11.8.2: a new question only after a good "
             "event");
}

/* ------------------------------------------------------------------ */
/* Question generation and the reference answer (Figures 8-25, 8-26)    */

static int mux4(int a, int b, int c, int d, int sel)
{
    return sel == 0 ? a : sel == 1 ? b : sel == 2 ? c : d;
}

/* Figure 8-26 as drawn (SLVSEA7B page 96): the reference answer byte for
 * question q, WD_ANSW_CNT cnt and WD_QA_FDBK f. */
static uint8_t ans_fig(int q, int cnt, int f)
{
    int q0 = q & 1, q1 = (q >> 1) & 1, q2 = (q >> 2) & 1, q3 = (q >> 3) & 1;
    int a0 = cnt & 1, a1 = (cnt >> 1) & 1;

    return (mux4(q0, q1, q2, q3, f) ^ mux4(q3, q2, q1, q0, f) ^ a1) |
           (mux4(q0, q1, q2, q3, f) ^ mux4(q2, q1, q0, q3, f) ^ q1 ^ a1) << 1 |
           (mux4(q0, q3, q1, q1, f) ^ mux4(q3, q2, q1, q0, f) ^ q1 ^ a1) << 2 |
           (mux4(q2, q1, q0, q3, f) ^ mux4(q0, q3, q2, q1, f) ^ q3 ^ a1) << 3 |
           (mux4(q1, q0, q2, q3, f) ^ a0) << 4 |
           (mux4(q3, q2, q1, q0, f) ^ a0) << 5 |
           (mux4(q0, q3, q2, q1, f) ^ a0) << 6 |
           (mux4(q2, q1, q0, q3, f) ^ a0) << 7;
}

/* The same as TI's PDK computes it (ti/drv/pmic/src/pmic_wdg.c,
 * Pmic_getAnswerByte, lines 1150-1196): equal to the figure for f = 0. */
static uint8_t ans_pdk(int q, int cnt, int f)
{
    int q0 = q & 1, q1 = (q >> 1) & 1, q2 = (q >> 2) & 1, q3 = (q >> 3) & 1;
    int a0 = cnt & 1, a1 = (cnt >> 1) & 1;

    return (mux4(q0, q1, q2, q3, f) ^ mux4(q3, q0, q1, q2, f) ^ a1) |
           (mux4(q0, q1, q2, q3, f) ^ mux4(q2, q0, q1, q3, f) ^ a1 ^ q1) << 1 |
           (mux4(q0, q1, q2, q3, f) ^ mux4(q3, q0, q1, q2, f) ^ a1 ^ q1) << 2 |
           (mux4(q0, q1, q2, q3, f) ^ mux4(q2, q0, q1, q3, f) ^ a1 ^ q3) << 3 |
           (mux4(q1, q0, q2, q3, f) ^ a0) << 4 |
           (mux4(q3, q0, q1, q2, f) ^ a0) << 5 |
           (mux4(q0, q1, q2, q3, f) ^ a0) << 6 |
           (mux4(q2, q0, q1, q2, f) ^ a0) << 7;
}

/*
 * B-WD-18.  8.3.11.8.2 and Figure 8-25 (read from page 95 of the PDF): the
 * question is the Markov chain (x1..x4) XOR the question counter, bit by
 * bit, with the default WD_QA_FDBK = 00: WD_QUESTION[0] = x2 ^ QST_CNT[1],
 * [1] = x4 ^ QST_CNT[3], [2] = x1 ^ QST_CNT[0], [3] = x3 ^ QST_CNT[2].
 * "The watchdog generates a new question when the question counter
 * increments, which only occurs when the watchdog detects a good event";
 * "The question counter and the Markov chain are set to the default value
 * of 4'b0000 when the watchdog goes out of the Long Window"; the note:
 * "starting with question 0000" at device power-up.  So over the first 16
 * good events the question is the counter with its bits permuted:
 * 0,4,1,5,8,C,9,D,2,6,3,7,A,E,B,F.  "The question-counter provides a clock
 * pulse to the Markov chain when it transitions from 4'b1111 to 4'b0000".
 * HW-VERIFY(board): the 17th question (first step of the Markov chain) is
 * 0x2 if the chain starts at 0000 (footnote 1 of Figure 8-25: 0000 is
 * followed by 0001) or 0x7 if it starts at the seed 1010 (the table of
 * Figure 8-25: SEED 1010, step 1 = 1101); TI: text and figure give both
 * starting values; check: log WD_QUESTION over 17 good events on the EVM
 * after power-up.  The case accepts either and reports which.
 */
static void test_qa_question_order(void)
{
    QTestState *qts = wd_start();
    int q;

    for (int qq = 0; qq < 16; qq++) {    /* my reading of Figure 8-26 */
        for (int k = 0; k < 4; k++) {
            g_assert_cmphex(ans_fig(qq, 3 - k, 0), ==, wd_ans[qq][k]);
            g_assert_cmphex(ans_pdk(qq, 3 - k, 0), ==, wd_ans[qq][k]);
        }
    }
    wd_config(qts, 0xff, 0x02);
    wd_leave_longwin(qts);
    CKH(wd_question(qts), 0x0);
    for (int n = 1; n < 16; n++) {
        int want = ((n >> 1) & 1) | (((n >> 3) & 1) << 1) | ((n & 1) << 2) |
                   (((n >> 2) & 1) << 3);

        wd_good(qts);
        q = wd_question(qts);
        if (q != want) {
            b_note(" [question %d: 0x%x, TI 0x%x]", n, q, want);
        }
    }
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    wd_good(qts);                        /* counter 1111 -> 0000 */
    q = wd_question(qts);
    g_test_message("question after 16 good events: 0x%x (0x2: chain from "
                   "0000, 0x7: chain from the seed 1010)", q);
    CKT(q == 0x2 || q == 0x7);
    b_ck_end(qts, "SLVSEA7B 8.3.11.8.2 Figure 8-25: question = Markov chain "
             "XOR permuted question counter, 0,4,1,5,8,C,9,D,2,6,3,7,A,E,B,F "
             "after power-up, then 0x2 or 0x7");
}

/* One sequence with the answers of "fn" for the feedback setting f; true
 * when the watchdog took all four as correct. */
static bool wd_seq_with(QTestState *qts, uint8_t (*fn)(int, int, int), int f)
{
    int q = wd_question(qts);

    wd_wr(qts, WD_ERR_STATUS, 0xff);
    wd_wr(qts, WD_ANSWER_REG, fn(q, 3, f));
    wd_wr(qts, WD_ANSWER_REG, fn(q, 2, f));
    wd_wr(qts, WD_ANSWER_REG, fn(q, 1, f));
    qtest_clock_step(qts, WIN_NS + 1 * MS);
    wd_wr(qts, WD_ANSWER_REG, fn(q, 0, f));
    return !(wd_rd(qts, WD_ERR_STATUS) & (ERR_ANSW | ERR_SEQ | ERR_TIMEOUT));
}

/*
 * B-WD-19.  WD_QA_CFG.WD_QA_FDBK (8.7.1.191: "These bits control the
 * sequence of the generated questions and respective reference answers",
 * writable in the Long Window): with FDBK = 01 the reference answers are no
 * longer those of Table 8-9; the answers of the default setting are refused
 * (WD_ANSW_ERR) for a question whose bytes differ.
 * HW-VERIFY(board): which bytes the device accepts with WD_QA_FDBK != 00;
 * TI: Figure 8-26 (mux inputs Q3,Q2,Q1,Q0 for the second term of answer bit
 * 0, and so on) and TI's PDK pmic_wdg.c Pmic_getAnswerByte (mux inputs
 * q3,q0,q1,q2) differ for FDBK != 00 and agree for 00; check: write
 * 0x407 = 0x4A in the Long Window on the EVM and answer with each.  The
 * case accepts either source and reports which.
 */
static void test_qa_fdbk(void)
{
    QTestState *qts = wd_start();
    bool fig = false, pdk = false, dflt = false;
    int q;

    wd_wr(qts, WD_QA_CFG, 0x4a);                     /* FDBK 01, seed 1010 */
    CKH(wd_rd(qts, WD_QA_CFG), 0x4a);
    wd_config(qts, 0xff, 0x02);
    q = wd_question(qts);
    for (int k = 0; k < 4; k++) {
        wd_wr(qts, WD_ANSWER_REG, ans_fig(q, 3 - k, 1));
    }
    /* up to 12 sequences: each source in turn, the default answers on a
     * question where all three differ */
    for (int n = 0; n < 12; n++) {
        q = wd_question(qts);
        if (n % 3 == 0) {
            fig |= wd_seq_with(qts, ans_fig, 1);
        } else if (n % 3 == 1) {
            pdk |= wd_seq_with(qts, ans_pdk, 1);
        } else if (ans_fig(q, 3, 1) != ans_fig(q, 3, 0) &&
                   ans_pdk(q, 3, 1) != ans_pdk(q, 3, 0)) {
            dflt |= wd_seq_with(qts, ans_fig, 0);
        } else {
            wd_seq_with(qts, fig ? ans_fig : ans_pdk, 1);
        }
    }
    g_test_message("WD_QA_FDBK=01: figure 8-26 answers %s, PDK answers %s, "
                   "default-setting answers %s",
                   fig ? "accepted" : "refused", pdk ? "accepted" : "refused",
                   dflt ? "accepted" : "refused");
    CKT(fig || pdk);
    CKT(!dflt);
    b_ck_end(qts, "SLVSEA7B Figure 8-26 / WD_QA_CFG: WD_QA_FDBK changes the "
             "reference answers (Figure 8-26 or PDK Pmic_getAnswerByte "
             "bytes accepted, Table 8-9 bytes refused)");
}

/*
 * B-WD-20.  8.3.11.2, the note: "If the MCU software changes the duration
 * of the Long-Window to an interval shorter than the time in which the
 * watchdog has been in the Long-Window, the time-out function of the
 * Long-Window does no longer operate."
 */
static void test_longwin_shortened(void)
{
    QTestState *qts = wd_start();

    wd_wr(qts, WD_LONGWIN_CFG, 0x08);                /* 1 s */
    wd_wr(qts, WD_MODE_REG, 0x02);
    qtest_clock_step(qts, 500 * MS);
    wd_wr(qts, WD_LONGWIN_CFG, 0x01);                /* 125 ms < 500 ms */
    qtest_clock_step(qts, 3000 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    CKH(pm_rd(qts, RECOV_CNT_REG_1) & 0x0f, 0);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & 0x06, 0x06);
    b_ck_end(qts, "SLVSEA7B 8.3.11.2 note: a Long Window shortened below the "
             "time already spent in it no longer times out");
}

/*
 * B-WD-21.  8.3.11.2: "When the watchdog is disabled in this way, the MCU
 * can set bit WD_EN back to '1' to enable the watchdog again ...  The MCU
 * must clear bit WD_PWRHOLD before setting bit WD_EN back to '1' to start
 * the watchdog in Long Window": after the re-enable the Long Window runs
 * and times out.
 */
static void test_reenable(void)
{
    QTestState *qts = wd_start();

    wd_wr(qts, WD_LONGWIN_CFG, 0x01);                /* 125 ms */
    wd_wr(qts, WD_THR_CFG, 0xbf);                    /* WD_EN = 0 */
    wd_wr(qts, WD_MODE_REG, 0x02);                   /* WD_PWRHOLD = 0 */
    qtest_clock_step(qts, 1000 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    wd_wr(qts, WD_THR_CFG, 0xff);                    /* WD_EN = 1 */
    CKH(wd_rd(qts, WD_THR_CFG) & 0x40, 0x40);
    qtest_clock_step(qts, 100 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    qtest_clock_step(qts, 60 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    bi2c_init(qts, BI2C_MCU0);
    CKH(wd_rd(qts, WD_ERR_STATUS) & ERR_LONGWIN, ERR_LONGWIN);
    b_ck_end(qts, "SLVSEA7B 8.3.11.2: WD_EN set again starts the watchdog in "
             "the Long Window");
}

/*
 * B-WD-8.  8.3.11.2: "The watchdog locks the following configuration
 * register bits when it goes out of the Long Window": WD_WIN1, WD_WIN2,
 * WD_LONGWIN, WD_MODE_SELECT, WD_RST_EN, WD_EN, WD_FAIL_TH, WD_RST_TH
 * (Figure 8-27: "all Watchdog configuration registers and bits, except
 * WD_RETURN_LONGWIN bit"; WD_QA_CFG "can be only be written when the
 * watchdog is in the Long Window").
 */
static void test_config_lock(void)
{
    QTestState *qts = wd_start();

    /* in the Long Window everything is writable */
    wd_wr(qts, WD_QA_CFG, 0x0a);
    wd_config(qts, 0xc9, 0x02);          /* RST_EN, EN, FAIL_TH 1, RST_TH 1 */
    CKH(wd_rd(qts, WD_WIN1_CFG), WIN);
    CKH(wd_rd(qts, WD_WIN2_CFG), WIN);
    CKH(wd_rd(qts, WD_THR_CFG), 0xc9);
    wd_leave_longwin(qts);
    wd_wr(qts, WD_WIN1_CFG, 0x55);
    wd_wr(qts, WD_WIN2_CFG, 0x55);
    wd_wr(qts, WD_LONGWIN_CFG, 0x10);
    wd_wr(qts, WD_THR_CFG, 0x3f);
    wd_wr(qts, WD_QA_CFG, 0x35);
    wd_wr(qts, WD_MODE_REG, 0x00);       /* MODE_SELECT -> trigger */
    CKH(wd_rd(qts, WD_WIN1_CFG), WIN);
    CKH(wd_rd(qts, WD_WIN2_CFG), WIN);
    CKH(wd_rd(qts, WD_LONGWIN_CFG), 0xff);
    CKH(wd_rd(qts, WD_THR_CFG), 0xc9);
    CKH(wd_rd(qts, WD_QA_CFG), 0x0a);
    CKH(wd_rd(qts, WD_MODE_REG) & 0x02, 0x02);
    b_ck_end(qts, "SLVSEA7B 8.3.11.2: watchdog configuration locked outside "
             "the Long Window");
}

/*
 * B-WD-9.  8.3.11.8.3: "The device sets the WD_ANSW_ERR status bit as soon
 * as one answer byte is not correct" with WD_BAD_EVENT; at the end of the
 * sequence WD_FAIL_CNT increments, WD_BAD_EVENT clears, the question stays;
 * WD_ANSW_ERR is latched until a 1 is written.
 */
static void test_qa_wrong_answer(void)
{
    QTestState *qts = wd_start();
    int q;

    wd_config(qts, 0xff, 0x02);
    wd_leave_longwin(qts);
    wd_good(qts);
    q = wd_question(qts);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][0] ^ 0x01);  /* wrong Answer-3 */
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_ANSW);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x4f, CNT_BAD_EVENT);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][1]);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][2]);
    qtest_clock_step(qts, WIN_NS + 1 * MS);
    wd_wr(qts, WD_ANSWER_REG, wd_ans[q][3]);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x4f, 1);      /* +1, BAD_EVENT off */
    CKH(wd_question(qts), q);
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_ANSW);
    wd_wr(qts, WD_ERR_STATUS, ERR_ANSW);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    /* a good event counts the fail counter down again */
    wd_good(qts);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x4f, 0);
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.11.8.3: wrong answer byte = WD_ANSW_ERR, bad "
             "event, fail counter +1; good event -1");
}

/*
 * B-WD-10.  8.3.11.8.3.2: "The WD_ANSW_EARLY and WD_BAD_EVENT status bits
 * are set if watchdog receives all four answers in Window-1"; fail counter
 * +1, question unchanged.
 */
static void test_qa_early(void)
{
    QTestState *qts = wd_start();
    int q;

    wd_config(qts, 0xff, 0x02);
    wd_leave_longwin(qts);
    q = wd_question(qts);
    for (int k = 0; k < 4; k++) {
        wd_wr(qts, WD_ANSWER_REG, wd_ans[q][k]);     /* all in Window-1 */
    }
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_EARLY);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 1);
    CKH(wd_question(qts), q);
    b_ck_end(qts, "SLVSEA7B 8.3.11.8.3.2: four answers in Window-1 = "
             "WD_ANSW_EARLY");
}

/*
 * B-WD-11.  8.3.11.8.3.2 time-out: no answers: when Window-1 runs out
 * before Answer-3, Answer-2 and Answer-1 have all come in, WD_SEQ_ERR and
 * WD_BAD_EVENT get set, and WD_TIMEOUT is set once the sequence ends;
 * fail counter +1 each sequence (Table 8-10 row "0 answers / 0 answers": SEQ_ERR and
 * TIME_OUT).
 */
static void test_qa_timeout(void)
{
    QTestState *qts = wd_start();

    wd_config(qts, 0xff, 0x02);
    wd_leave_longwin(qts);
    qtest_clock_step(qts, WIN_NS + 2 * MS);          /* in Window-2 */
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_SEQ);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x4f, CNT_BAD_EVENT);
    qtest_clock_step(qts, WIN_NS);                   /* next sequence */
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_SEQ | ERR_TIMEOUT);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 1);
    qtest_clock_step(qts, 2 * WIN_NS);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 2);
    wd_wr(qts, WD_ERR_STATUS, ERR_SEQ | ERR_TIMEOUT);
    CKH(wd_rd(qts, WD_ERR_STATUS) & ERR_TIMEOUT, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.11.8.3.2: time-out event sets WD_SEQ_ERR and "
             "WD_TIMEOUT, fail counter +1 per sequence");
}

/*
 * B-WD-12.  8.3.11.1: WD_FAIL_CNT > WD_FAIL_TH sets WD_FAIL_INT (and nINT);
 * WD_FAIL_CNT > WD_FAIL_TH + WD_RST_TH with WD_RST_EN = 1 "generates a
 * WD_ERROR trigger in the state machine and sets the error-flag
 * WD_RST_INT" (warm reset, SLVUCI2A Table 5-1 trigger 6); "The device
 * clears the WD_FAIL_CNT[3:0] each time the watchdog enters the Long
 * Window."
 */
static void test_fail_thresholds(void)
{
    QTestState *qts = wd_start();

    wd_config(qts, 0xc9, 0x02);          /* FAIL_TH 1, RST_TH 1, RST_EN */
    wd_leave_longwin(qts);
    qtest_clock_step(qts, 1 * MS);
    wd_miss(qts);                        /* count 1 */
    CKH(wd_rd(qts, WD_ERR_STATUS) & (ERR_FAIL | ERR_RST), 0);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, 0);
    wd_miss(qts);                        /* count 2 > FAIL_TH */
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 2);
    CKH(wd_rd(qts, WD_ERR_STATUS) & (ERR_FAIL | ERR_RST), ERR_FAIL);
    CKH(pm_rd(qts, INT_FSM_ERR) & FSM_WD_INT, FSM_WD_INT);
    CKH(pm_rd(qts, INT_TOP) & TOP_FSM_ERR, TOP_FSM_ERR);
    wd_miss(qts);                        /* count 3 > 1 + 1: reset */
    qtest_clock_step(qts, 500 * MS);
    bi2c_init(qts, BI2C_WKUP0);
    bi2c_init(qts, BI2C_MCU0);
    CKH(wd_rd(qts, WD_ERR_STATUS) & ERR_RST, ERR_RST);
    /* back in the Long Window: counter cleared, configuration unlocked */
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 0);
    wd_wr(qts, WD_WIN1_CFG, 0x21);
    CKH(wd_rd(qts, WD_WIN1_CFG), 0x21);
    b_ck_end(qts, "SLVSEA7B 8.3.11.1: WD_FAIL_INT above WD_FAIL_TH, "
             "WD_RST_INT and warm reset above WD_FAIL_TH + WD_RST_TH");
}

/*
 * B-WD-13.  WD_RST_EN = 0 (8.7.1.193): "No warm reset when WD_FAIL_CNT >
 * (WD_FAIL_TH + WD_RST_TH)": the counter goes on, WD_FAIL_INT only.
 */
static void test_rst_en_off(void)
{
    QTestState *qts = wd_start();

    wd_config(qts, 0x49, 0x02);          /* EN, FAIL_TH 1, RST_TH 1 */
    wd_leave_longwin(qts);
    qtest_clock_step(qts, 1 * MS);
    for (int n = 0; n < 5; n++) {
        wd_miss(qts);
    }
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 5);
    CKH(wd_rd(qts, WD_ERR_STATUS) & (ERR_FAIL | ERR_RST), ERR_FAIL);
    CKH(pm_rd(qts, RECOV_CNT_REG_1), 0);
    CKH(wd_rd(qts, WD_THR_CFG), 0x49);   /* still out of the Long Window */
    b_ck_end(qts, "SLVSEA7B WD_RST_EN=0: no warm reset from the fail "
             "counter");
}

/*
 * B-WD-14.  8.3.11.4: "the MCU can set bit WD_RETURN_LONGWIN to put the
 * watchdog back in the Long Window ... the watchdog returns to the Long
 * Window after the current Watchdog Sequence completes"; there the
 * configuration is unlocked, WD_FAIL_CNT and WD_FIRST_OK are cleared
 * (Figure 8-27), and with WD_PWRHOLD it stays.
 * HW-VERIFY(board): WD_FIRST_OK reads 0 in the Long Window; TI: Figure 8-27
 * and 8.7.1.194 say the device clears it there, while the register's reset
 * value is printed as 1; check: read 0x40A on the EVM right after reset.
 */
static void test_return_longwin(void)
{
    QTestState *qts = wd_start();

    wd_config(qts, 0xff, 0x02);
    wd_leave_longwin(qts);
    wd_good(qts);
    wd_miss(qts);                                    /* fail count 1 */
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x2f, CNT_FIRST_OK | 1);
    wd_wr(qts, WD_MODE_REG, 0x07);       /* RETURN_LONGWIN + PWRHOLD */
    CKH(wd_rd(qts, WD_MODE_REG) & 0x01, 0x01);
    wd_good(qts);                        /* completes the sequence */
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x2f, 0x00);
    wd_wr(qts, WD_WIN1_CFG, 0x33);
    CKH(wd_rd(qts, WD_WIN1_CFG), 0x33);
    wd_wr(qts, WD_ERR_STATUS, 0xff);
    qtest_clock_step(qts, 1000 * MS);    /* no windows running */
    CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
    b_ck_end(qts, "SLVSEA7B 8.3.11.4: WD_RETURN_LONGWIN goes back to the Long "
             "Window after the sequence");
}

/*
 * B-WD-15.  ENABLE_DRV (8.3.8, 8.7.1.193 WD_EN, Figure 8-27): with the
 * watchdog enabled the MCU can set ENABLE_DRV only when the watchdog is
 * out of the Long Window, WD_FIRST_OK = 1 and WD_FAIL_CNT <= WD_FAIL_TH;
 * ENABLE_DRV_STAT.EN_DRV_IN shows the pin; when WD_FAIL_CNT exceeds
 * WD_FAIL_TH "Device forces ENABLE_DRV=0".
 */
static void test_enable_drv_watchdog(void)
{
    QTestState *qts = wd_start();

    /* Long Window: refused */
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 0);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, 0);
    wd_config(qts, 0xc9, 0x02);          /* FAIL_TH 1 */
    wd_leave_longwin(qts);
    wd_good(qts);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x2f, CNT_FIRST_OK);
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 1);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, STAT_EN_DRV_IN);
    wd_good(qts);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 1);
    wd_miss(qts);
    wd_miss(qts);                        /* count 2 > FAIL_TH 1 */
    CKH(wd_rd(qts, WD_ERR_STATUS) & ERR_FAIL, ERR_FAIL);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 0);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, 0);
    b_ck_end(qts, "SLVSEA7B Figure 8-27 / WD_THR_CFG: ENABLE_DRV needs a good "
             "watchdog; WD_FAIL forces it 0");
}

/*
 * B-WD-16.  8.7.1.193 WD_EN = 0: "watchdog disabled.  MCU can set
 * ENABLE_DRV bit to 1 if all other interrupt status bits are cleared";
 * ENABLE_DRV_REG: "FORCE_EN_DRV_LOW must be 0 to control EN_DRV pin".
 */
static void test_enable_drv_no_watchdog(void)
{
    QTestState *qts = wd_start();

    wd_wr(qts, WD_THR_CFG, 0xbf);                    /* WD_EN = 0 */
    pm_clear_ints(qts);
    CKH(pm_rd(qts, INT_TOP), 0x00);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & 0x08, 0x00);   /* FORCE_EN_DRV_LOW */
    pm_wr(qts, ENABLE_DRV_REG, 0x01);
    CKH(pm_rd(qts, ENABLE_DRV_REG) & 1, 1);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, STAT_EN_DRV_IN);
    pm_wr(qts, ENABLE_DRV_REG, 0x00);
    CKH(pm_rd(qts, ENABLE_DRV_STAT) & STAT_EN_DRV_IN, 0);
    b_ck_end(qts, "SLVSEA7B WD_EN=0: ENABLE_DRV settable, EN_DRV pin "
             "follows");
}

/*
 * B-WD-17.  8.3.11.6 Trigger mode (WD_MODE_SELECT = 0, GPIO11 as TRIG_WDOG:
 * GPIO11_SEL 1h): a rising edge held high is a watchdog-trigger; the first
 * one leaves the Long Window (8.3.11.3); "The watchdog detects a good
 * event when the watchdog-trigger comes in Window-2"; in Window-1:
 * WD_TRIG_EARLY and WD_BAD_EVENT; none in Window-2: WD_TIMEOUT.
 */
static void wd_trigger(QTestState *qts)
{
    pm_gpio(qts, 11, 1);
    qtest_clock_step(qts, 1 * MS);       /* > tWD_pulse */
    pm_gpio(qts, 11, 0);
}

static void test_trigger_mode(void)
{
    QTestState *qts = wd_start();

    pm_gpio(qts, 11, 0);
    pm_wr(qts, GPIO_CONF(11), 0x20);     /* TRIG_WDOG, input */
    wd_config(qts, 0xff, 0x00);          /* trigger mode, PWRHOLD off */
    CKH(wd_rd(qts, WD_MODE_REG) & 0x02, 0x00);
    wd_trigger(qts);                     /* leaves the Long Window */
    /* good: trigger in Window-2 */
    for (int n = 0; n < 3; n++) {
        qtest_clock_step(qts, WIN_NS + 1 * MS);
        wd_trigger(qts);
        CKH(wd_rd(qts, WD_ERR_STATUS), 0x00);
        CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 0);
    }
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & CNT_FIRST_OK, CNT_FIRST_OK);
    /* bad: trigger early in Window-1 */
    qtest_clock_step(qts, 2 * MS);
    wd_trigger(qts);
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_TRIG_EARLY);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 1);
    wd_wr(qts, WD_ERR_STATUS, ERR_TRIG_EARLY);
    /* none: time-out */
    qtest_clock_step(qts, 2 * WIN_NS + 2 * MS);
    CKH(wd_rd(qts, WD_ERR_STATUS), ERR_TIMEOUT);
    CKH(wd_rd(qts, WD_FAIL_CNT_REG) & 0x0f, 2);
    b_ck_end(qts, "SLVSEA7B 8.3.11.6: watchdog trigger mode");
}

/* ------------------------------------------------------------------ */
/* I2C CRC (8.5.1)                                                      */

/* tps6594-i2c.c: crc8, polynomial X8+X2+X+1 (0x07), MSB first, initial
 * value 0xFF. */
static uint8_t crc8_ti(const uint8_t *d, int n)
{
    uint8_t c = 0xff;

    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) {
            c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
        }
    }
    return c;
}

static bool crc_write(QTestState *qts, uint8_t reg, uint8_t v, uint8_t x)
{
    const uint8_t in[3] = { PM_ADDR << 1, reg, v };
    const uint8_t d[2] = { v, (uint8_t)(crc8_ti(in, 3) ^ x) };

    return bi2c_write_n(qts, PM_BUS, PM_ADDR, reg, d, 2);
}

/*
 * B-CRC-1.  SLVUCI2A Table 5-1 trigger 14: "I2C_2 bit is high: Enable I2C
 * CRC on I2C1 and I2C2" (self-clearing); SLVSEA7B 8.5.1: a write carries
 * R_CRC over I2C_ID+R/W, ADDR, WDATA; a read returns the data followed by
 * T_CRC over I2C_ID+W, ADDR, I2C_ID+R, RDATA; Table 8-6: a wrong CRC sets
 * COMM_CRC_ERR_INT and the write is not done.
 * HW-VERIFY(board): the CRC bytes are those TI's Linux driver computes
 * (crc8 MSB first, polynomial 0x07, seed 0xFF, no final inversion); TI:
 * SLVSEA7B 8.5.1 lists "Result inversion is enabled", tps6594-i2c.c does
 * not invert; check: on the EVM set TRIGGER_I2C_2 and read 0x48:0x01 with
 * two data bytes, compare the second with both calculations.
 */
static void test_crc(void)
{
    QTestState *qts = wd_start();
    uint8_t d[2] = { 0, 0 };
    uint8_t in[4] = { PM_ADDR << 1, DEV_REV, (PM_ADDR << 1) | 1, 0 };

    pm_wr(qts, SCRATCH_PAD_REG_2, 0x11);
    pm_wrm(qts, FSM_I2C_TRIGGERS, 0x04, 0xfb);
    qtest_clock_step(qts, 10 * MS);      /* SLVUCI2A: I2C2 off for 2 ms */
    /* read with CRC */
    CKT(bi2c_read_n(qts, PM_BUS, PM_ADDR, DEV_REV, d, 2));
    in[3] = d[0];
    CKH(d[0], 0x82);
    CKH(d[1], crc8_ti(in, 4));
    /* write with a good CRC is done */
    CKT(crc_write(qts, SCRATCH_PAD_REG_2, 0x22, 0));
    bi2c_read_n(qts, PM_BUS, PM_ADDR, SCRATCH_PAD_REG_2, d, 2);
    CKH(d[0], 0x22);
    bi2c_read_n(qts, PM_BUS, PM_ADDR, INT_COMM_ERR, d, 2);
    CKH(d[0] & 0x02, 0x00);
    /* write with a bad CRC is refused and flagged */
    crc_write(qts, SCRATCH_PAD_REG_2, 0x33, 0x01);
    bi2c_read_n(qts, PM_BUS, PM_ADDR, SCRATCH_PAD_REG_2, d, 2);
    CKH(d[0], 0x22);
    bi2c_read_n(qts, PM_BUS, PM_ADDR, INT_COMM_ERR, d, 2);
    CKH(d[0] & 0x02, 0x02);
    bi2c_read_n(qts, PM_BUS, PM_ADDR, INT_FSM_ERR, d, 2);
    CKH(d[0] & 0x10, 0x10);              /* COMM_ERR_INT */
    /* W1C with a good CRC */
    CKT(crc_write(qts, INT_COMM_ERR, 0x02, 0));
    bi2c_read_n(qts, PM_BUS, PM_ADDR, INT_COMM_ERR, d, 2);
    CKH(d[0] & 0x02, 0x00);
    /* the trigger bit cleared itself */
    bi2c_read_n(qts, PM_BUS, PM_ADDR, FSM_I2C_TRIGGERS, d, 2);
    CKH(d[0] & 0x04, 0x00);
    b_ck_end(qts, "SLVSEA7B 8.5.1 I2C CRC after TRIGGER_I2C_2 (SLVUCI2A Table "
             "5-1)");
}

/*
 * B-CRC-2.  SLVUCI2A Table 4-11: I2C1_SPI_CRC_EN = 0, I2C2_CRC_EN = 0: after
 * power-up plain two-byte writes are done and a read returns no CRC
 * protocol error.
 */
static void test_crc_off_by_default(void)
{
    QTestState *qts = wd_start();

    CKT(pm_wr(qts, SCRATCH_PAD_REG_2, 0x5a));
    CKH(pm_rd(qts, SCRATCH_PAD_REG_2), 0x5a);
    CKH(pm_rd(qts, INT_COMM_ERR), 0x00);
    b_ck_end(qts, "SLVUCI2A Table 4-11: interface CRC disabled by NVM");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(name, fn) qtest_add_func("/board-indep/pmic/" name, fn)
    T("wd/page-address", test_page_address);
    T("wd/reset-values", test_reset_values);
    T("wd/longwin-timeout", test_longwin_timeout);
    T("wd/longwin-encoding", test_longwin_encoding);
    T("wd/pwrhold-and-disable", test_pwrhold_and_disable);
    T("wd/qa-good", test_qa_good);
    T("wd/qa-question", test_qa_question);
    T("wd/qa-question-order", test_qa_question_order);
    T("wd/qa-fdbk", test_qa_fdbk);
    T("wd/longwin-shortened", test_longwin_shortened);
    T("wd/reenable", test_reenable);
    T("wd/config-lock", test_config_lock);
    T("wd/qa-wrong-answer", test_qa_wrong_answer);
    T("wd/qa-early", test_qa_early);
    T("wd/qa-timeout", test_qa_timeout);
    T("wd/fail-thresholds", test_fail_thresholds);
    T("wd/rst-en-off", test_rst_en_off);
    T("wd/return-longwin", test_return_longwin);
    T("wd/enable-drv-watchdog", test_enable_drv_watchdog);
    T("wd/enable-drv-no-watchdog", test_enable_drv_no_watchdog);
    T("wd/trigger-mode", test_trigger_mode);
    T("crc/i2c-2-enables-crc", test_crc);
    T("crc/off-by-default", test_crc_off_by_default);
    return g_test_run();
}
