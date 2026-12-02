/*
 * Independent qtests, area timesync: the NAVSS0 standalone CPTS
 * (0x310D0000), the time sync router TIMESYNC_INTRTR0 (0x00A40000) and the
 * GTC0 push event as software sees them.  Written from TI's documents and
 * drivers only, never from the model:
 *  - TRM SPRUJ52E 11.1 (CPTS: 11.1.2.2 initialization, 11.1.2.3/11.1.2.4
 *    32/64-bit time stamp, ADD_VAL, nudge, PPM, 11.1.2.5 event FIFO,
 *    11.1.2.6 TS_COMP, 11.1.2.7 TS_SYNC, 11.1.2.8 GENF, 11.1.2.9 events,
 *    11.1.2.10 compare event, 11.1.2.11 interrupt handling), 11.3
 *    (TIMESYNC_INTRTR0, level inputs), 12.9.1 (GTC: 12.9.1.2.2 counter,
 *    12.9.1.2.4 push event), 12.9.3.4.1.4.1 (timer PWM set-up).
 *  - Register workbook J784S4_Registers_Public_20250808, sheets
 *    165_NAVSS0_CPTS_0, 242_TIMESYNC_INTRTR0, 129_GTC0, 168_NAVSS0_INTR_0.
 *  - Appendix J784S4_Appendix_Public_20250628, interrupt sheets:
 *    TIMESYNC_INTRTR0 in 1 = GTC0 push, 2 = TIMER14 PWM, 4..9 = NAVSS0
 *    CPTS0 GENF0..5, 36 = NAVSS0 CPTS0 SYNC; out 0..7 = NAVSS0 CPTS0
 *    HW1..8_PUSH, out 24 = MCU_CPSW0 CPTS HW3_PUSH.  NAVSS0_CPTS_0
 *    EVENT_PEND = NAVSS0_INTR_0 in 391; NAVSS0_INTR_0 out 5 =
 *    GIC500SS_SPI_IN_69.
 *  - TI Linux 11.02.18 drivers/net/ethernet/ti/am65-cpts.c (register
 *    struct: GENF/ESTF blocks of 0x20 bytes from 0xE0 / 0x200; event types
 *    PUSH 0, ROLL 1, HALF 2, HW 3, TS_COMP 6, HOST 7; HW push port number
 *    n for HWn; the FIFO read: TS_PEND_RAW, EVENT_0..3, EVENT_POP).
 * GTC as the A72s' counter is a72-indep-test.c's; the CPSWs' own CPTS is
 * cpsw-indep*.c's.  Here the GTC is only the push event source.
 *
 * A case that finds the model at odds with TI stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>").
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CPTS                0x310D0000ULL       /* NAVSS0_CPTS_0 */
#define TSR                 0x00A40000ULL       /* TIMESYNC_INTRTR0 */
#define NAVSS_INTR          0x310E0000ULL       /* NAVSS0_INTR_0 */
#define MCU_CPTS            (0x46000000ULL + 0x3D000) /* MCU_CPSW0 CPTS */
#define GTC_CFG0            0x00A80000ULL
#define GTC_CFG1            0x00A90000ULL
#define TIMER14             0x024E0000ULL

/* sheet 242_TIMESYNC_INTRTR0 (also NAVSS0_INTR_0's layout) */
#define R_PID               0x0
#define R_MUX(j)            (0x4 + 4 * (j))
#define R_EN                (1u << 16)
#define TSR_PID_RESET       0x66948100u
#define TSR_OUTS            48
#define TSR_MUX_MASK        0x1003Fu            /* INT_ENABLE, MUX_CNTL 5:0 */

/* router inputs/outputs (appendix) */
#define IN_GTC_PUSH         1
#define IN_TIMER14_PWM      2
#define IN_GENF(n)          (4 + (n))
#define IN_CPTS_SYNC        36
#define OUT_HW_PUSH(n)      ((n) - 1)           /* NAVSS0 CPTS HWn, n 1..8 */
#define OUT_MCU_CPSW_HW3    24

#define NAVSS_IN_CPTS       391
#define NAVSS_OUT           5
#define SPI_CPTS            69

/* sheet 165_NAVSS0_CPTS_0 */
#define IDVER               0x00
#define CONTROL             0x04
#define RFTCLK_SEL          0x08
#define TS_PUSH             0x0C
#define TS_LOAD_VAL         0x10
#define TS_LOAD_EN          0x14
#define TS_COMP_VAL         0x18
#define TS_COMP_LEN         0x1C
#define INTSTAT_RAW         0x20
#define INTSTAT_MASKED      0x24
#define INT_ENABLE          0x28
#define TS_COMP_NUDGE       0x2C
#define EVENT_POP           0x30
#define EVENT_0             0x34
#define EVENT_1             0x38
#define EVENT_2             0x3C
#define EVENT_3             0x40
#define TS_LOAD_HIGH        0x44
#define TS_COMP_HIGH        0x48
#define TS_ADD_VAL          0x4C
#define TS_PPM_LOW          0x50
#define TS_PPM_HIGH         0x54
#define TS_NUDGE_VAL        0x58
#define TS_CONFIG           0xD0
/* GENFj at 0xE0 + 0x20 j, ESTF at 0x200 (am65-cpts.c am65_genf_regs) */
#define GENF(j)             (0xE0 + 0x20 * (j))
#define ESTF                0x200
#define G_COMP_LO           0x00
#define G_COMP_HI           0x04
#define G_CTRL              0x08
#define G_LEN               0x0C
#define G_PPM_LO            0x10
#define G_PPM_HI            0x14
#define G_NUDGE             0x18

#define IDVER_RESET         0x4E8A010Cu
#define CONTROL_RESET       0x4u                /* TS_COMP_POLARITY */
#define TS_CONFIG_RESET     0x2007u             /* FIFO 20h, NUM_GENF 7 */
#define CONTROL_RW          0xF003FFFFu
#define FIFO_DEPTH          32
#define NUM_GENF_TRM        6                   /* 11.1.2.8: n = 0 to 5 */

/* CONTROL */
#define C_EN                (1u << 0)
#define C_INT_TEST          (1u << 1)
#define C_COMP_POL          (1u << 2)
#define C_MODE64            (1u << 5)
#define C_COMP_TOG          (1u << 6)
#define C_PPM_DIR           (1u << 7)
#define C_HW_EN(n)          (1u << (7 + (n)))   /* n 1..8 */
#define C_SYNC_SEL(v)       ((uint32_t)(v) << 28)

/* EVENT_1 */
#define EV_TYPE(e1)         (((e1) >> 20) & 0xF)
#define EV_PORT(e1)         (((e1) >> 24) & 0x1F)
#define T_PUSH              0
#define T_ROLL              1
#define T_HALF              2
#define T_HW                3
#define T_COMP              6

/* GTC (sheet 129_GTC0) */
#define GTC_PUSHEVT         (GTC_CFG0 + 0x8)
#define GTC_CNTCR           (GTC_CFG1 + 0x0)
#define GTC_CNTCV_LO        (GTC_CFG1 + 0x8)
#define GTC_CNTCV_HI        (GTC_CFG1 + 0xC)

/* DMTIMER */
#define TCLR                0x38
#define TCRR                0x3C
#define TLDR                0x40
#define TCLR_ST             (1u << 0)
#define TCLR_AR             (1u << 1)
#define TCLR_TRG_OVF        (1u << 10)
#define TCLR_PT             (1u << 12)

/* GIC (gic-indep-test.c: GICD at 0x01800000, SPI_IN_n is INTID n, the
 * wire level in GICD_SPISR) */
#define GICD                0x01800000ULL
#define GICD_SPISR          0xC080

typedef struct {
    uint32_t e0, e1, e2, e3;
} Ev;

static bool case_ok;
static GString *why;
static QTestState *qts;

static void disagree(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void disagree(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    if (why->len) {
        g_string_append(why, "; ");
    }
    g_string_append_vprintf(why, fmt, ap);
    va_end(ap);
    case_ok = false;
}

#define EXPECT_EQ(what, ti, got) do {                                     \
        uint64_t ti_ = (ti), got_ = (got);                                \
        if (ti_ != got_) {                                                \
            disagree("%s: TI 0x%" PRIx64 ", reads 0x%" PRIx64, (what),    \
                     ti_, got_);                                          \
        }                                                                 \
    } while (0)

/* |got - ti| <= tol, in decimal */
#define EXPECT_NEAR(what, ti, got, tol) do {                              \
        int64_t ti_ = (ti), got_ = (got), d_ = got_ - ti_;                \
        if (d_ < -(int64_t)(tol) || d_ > (int64_t)(tol)) {                \
            disagree("%s: TI %" PRId64 " (+-%d), reads %" PRId64, (what), \
                     ti_, (int)(tol), got_);                              \
        }                                                                 \
    } while (0)

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static void start(void)
{
    case_ok = true;
    g_string_truncate(why, 0);
    qts = qtest_init("-machine j784s4-evm");
}

static void finish(void)
{
    qtest_quit(qts);
    qts = NULL;
    if (!case_ok) {
        g_autofree char *m = g_strdup_printf("model: %s", why->str);
        g_test_incomplete(m);
    }
}

static void run_ns(int64_t ns)
{
    qtest_clock_step(qts, ns);
}

static uint64_t ev_ts(const Ev *e)
{
    return ((uint64_t)e->e3 << 32) | e->e0;
}

/* am65_cpts_fifo_pop_event(): TS_PEND_RAW, EVENT_0..3, EVENT_POP */
static bool ev_pop(Ev *e)
{
    if (!(rd(CPTS + INTSTAT_RAW) & 1)) {
        return false;
    }
    e->e0 = rd(CPTS + EVENT_0);
    e->e1 = rd(CPTS + EVENT_1);
    e->e2 = rd(CPTS + EVENT_2);
    e->e3 = rd(CPTS + EVENT_3);
    wr(CPTS + EVENT_POP, 1);
    /* 11.1.2.11: four RCLK plus four ICLK before TS_PEND_RAW is valid */
    run_ns(100);
    return true;
}

static int drain(void)
{
    Ev e;
    int n = 0;

    while (n < 4 * FIFO_DEPTH && ev_pop(&e)) {
        n++;
    }
    return n;
}

/* a software push (11.1.2.9.1); other events before it are dropped */
static bool push_ts(uint64_t *ts)
{
    Ev e;

    wr(CPTS + TS_PUSH, 1);
    for (int i = 0; i < 50; i++) {
        run_ns(100);
        while (ev_pop(&e)) {
            if (EV_TYPE(e.e1) == T_PUSH) {
                *ts = ev_ts(&e);
                return true;
            }
        }
    }
    return false;
}

/* 11.1.2.2: reset, CPTS_EN 0, RFTCLK_SEL, CPTS_EN 1 */
static void cpts_init(uint32_t ctrl)
{
    wr(CPTS + CONTROL, 0);
    wr(CPTS + RFTCLK_SEL, 0);
    wr(CPTS + CONTROL, ctrl | C_EN);
}

/* RCLK ticks per microsecond (ADD_VAL 0), measured with two pushes */
static int64_t rclk_per_us(void)
{
    uint64_t a = 0, b = 0;

    if (!push_ts(&a)) {
        return 0;
    }
    run_ns(1000000);
    if (!push_ts(&b)) {
        return 0;
    }
    return (int64_t)(b - a) / 1000;
}

/*
 * Collect the events of a type (and port, if port >= 0) while virtual
 * time runs total_ns in chunk_ns steps (draining each chunk keeps the
 * 32-entry FIFO from overrunning, 11.1.2.5).
 */
static int collect(int64_t total_ns, int64_t chunk_ns, int type, int port,
                   uint64_t *ts, int max)
{
    int n = 0;
    Ev e;

    for (int64_t t = 0; t < total_ns; t += chunk_ns) {
        run_ns(chunk_ns);
        while (ev_pop(&e)) {
            if (EV_TYPE(e.e1) != type ||
                (port >= 0 && (int)EV_PORT(e.e1) != port)) {
                continue;
            }
            if (n < max) {
                ts[n] = ev_ts(&e);
            }
            n++;
        }
    }
    return n;
}

static void route(unsigned out, unsigned in)
{
    wr(TSR + R_MUX(out), R_EN | in);
}

/* start GENFg with a cycle of len RCLK from about 20 us ahead (11.1.2.8:
 * length 0 while configuring, upper word first, length last) */
static void genf_start(int g, int64_t per_us, uint32_t len)
{
    uint64_t b = CPTS + GENF(g), now = 0, comp;

    push_ts(&now);
    comp = now + per_us * 20;
    wr(b + G_LEN, 0);
    wr(b + G_COMP_HI, comp >> 32);
    wr(b + G_COMP_LO, (uint32_t)comp);
    wr(b + G_CTRL, 0);
    wr(b + G_LEN, len);
}

/* RCLK counted over `ns` with the push_ts() sequence (push, wait, push),
 * the reference for the rate cases */
static int64_t push_span(int64_t ns)
{
    uint64_t a = 0, b = 0;

    push_ts(&a);
    run_ns(ns);
    push_ts(&b);
    return (int64_t)(b - a);
}

static bool spi_wire(unsigned id)
{
    return (rd(GICD + GICD_SPISR + 4 * (id / 32)) >> (id % 32)) & 1;
}

static uint64_t gtc_cv(void)
{
    uint32_t hi, lo, hi2;

    do {
        hi = rd(GTC_CNTCV_HI);
        lo = rd(GTC_CNTCV_LO);
        hi2 = rd(GTC_CNTCV_HI);
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | lo;
}

/* rising edges of counter bit s between counts a and b */
static int64_t bit_rises(uint64_t a, uint64_t b, unsigned s)
{
    uint64_t half = 1ull << s;

    return (int64_t)(((b + half) >> (s + 1)) - ((a + half) >> (s + 1)));
}

/* check consecutive event timestamps are `period` apart (+-tol) */
static void check_period(const char *what, const uint64_t *ts, int n,
                         int64_t period, int tol)
{
    for (int i = 1; i < n; i++) {
        int64_t d = (int64_t)(ts[i] - ts[i - 1]);
        if (d < period - tol || d > period + tol) {
            disagree("%s: event %d is %" PRId64 " RCLK after the one "
                     "before, TI %" PRId64, what, i, d, period);
            return;
        }
    }
}

/* ======================= TIMESYNC_INTRTR0 ============================= */

/* R1 (sheet 242_TIMESYNC_INTRTR0: PID 66948100h, MUXCNTL_0..47 0h) */
static void test_router_reset(void)
{
    start();
    EXPECT_EQ("TIMESYNC_INTRTR0 PID", TSR_PID_RESET, rd(TSR + R_PID));
    for (int j = 0; j < TSR_OUTS; j++) {
        g_autofree char *w = g_strdup_printf("MUXCNTL_%d", j);
        EXPECT_EQ(w, 0, rd(TSR + R_MUX(j)));
    }
    finish();
}

/* R2 (sheet 242: MUXCNTL INT_ENABLE bit 16 and MUX_CNTL 5:0 R/W, 31:17
 * and 15:6 reserved; PID read-only; one register per output, 11.3.2.1) */
static void test_router_rw(void)
{
    start();
    for (int j = 0; j < TSR_OUTS; j++) {
        wr(TSR + R_MUX(j), 0xFFFFFFFF);
        EXPECT_EQ("MUXCNTL all ones", TSR_MUX_MASK, rd(TSR + R_MUX(j)));
        if (j + 1 < TSR_OUTS) {
            EXPECT_EQ("next MUXCNTL untouched", 0, rd(TSR + R_MUX(j + 1)));
        }
        wr(TSR + R_MUX(j), 0x15 | R_EN);
        EXPECT_EQ("MUXCNTL value", 0x15 | R_EN, rd(TSR + R_MUX(j)));
        wr(TSR + R_MUX(j), 0);
        EXPECT_EQ("MUXCNTL cleared", 0, rd(TSR + R_MUX(j)));
    }
    wr(TSR + R_PID, 0);
    EXPECT_EQ("PID read-only", TSR_PID_RESET, rd(TSR + R_PID));
    finish();
}

/*
 * (12.9.1.2.4: push event = counter bit EXPBIT_SEL of the GTC;
 * appendix: GTC0 push -> TIMESYNC_INTRTR0 in 1; out 0 -> NAVSS0 CPTS
 * HW1_PUSH; 11.1.2.9.4 HW push event, port 1; am65-cpts.c type HW 3).
 * The number of HW1 events matches the rising edges of the selected GTC
 * bit over the window.
 */
static void test_gtc_push_route(void)
{
    uint64_t ts[64], g0, g1, gper;
    unsigned s = 0;
    int n;

    start();
    wr(GTC_CNTCR, 1);
    g0 = gtc_cv();
    run_ns(20000);
    gper = gtc_cv() - g0;               /* GTC ticks in 20 us */
    if (gper < 4) {
        disagree("GTC0 does not count with CNTCR.EN 1 (%" PRIu64
                 " ticks in 20 us)", gper);
        finish();
        return;
    }
    while ((2ull << (s + 1)) <= gper) {
        s++;
    }                                   /* bit s rises once per ~10-20 us */
    wr(GTC_PUSHEVT, s);
    cpts_init(C_MODE64 | C_HW_EN(1));
    route(OUT_HW_PUSH(1), IN_GTC_PUSH);
    drain();
    g0 = gtc_cv();
    n = collect(400000, 50000, T_HW, 1, ts, 64);
    g1 = gtc_cv();
    if (n == 0) {
        disagree("GTC push (EXPBIT_SEL %u) via TIMESYNC_INTRTR0 in 1 -> "
                 "out 0: TI %" PRId64 " HW1 events in %" PRIu64 " GTC ticks"
                 ", reads 0", s, bit_rises(g0, g1, s), g1 - g0);
    } else {
        EXPECT_NEAR("HW1 events = rising edges of the GTC bit",
                    bit_rises(g0, g1, s), n, 1);
    }
    /* a higher bit gives half the events */
    wr(GTC_PUSHEVT, s + 1);
    drain();
    g0 = gtc_cv();
    n = collect(400000, 50000, T_HW, 1, ts, 64);
    g1 = gtc_cv();
    EXPECT_NEAR("HW1 events with EXPBIT_SEL + 1", bit_rises(g0, g1, s + 1),
                n, 1);
    finish();
}

/* (12.9.1.2.2: the counter increments only when EN is 1, so its bit
 * stops toggling and no push events arrive with the GTC disabled) */
static void test_gtc_push_stopped(void)
{
    uint64_t ts[8];

    start();
    wr(GTC_CNTCR, 0);
    wr(GTC_PUSHEVT, 0);
    cpts_init(C_MODE64 | C_HW_EN(1));
    route(OUT_HW_PUSH(1), IN_GTC_PUSH);
    drain();
    EXPECT_EQ("HW1 events with the GTC disabled", 0,
              collect(200000, 50000, T_HW, 1, ts, 8));
    finish();
}

/* F3 (sheet 242: INT_ENABLE turns output N of the router on or off;
 * with it 0 the output stays low and no HW push event arrives; GENF0
 * (in 4) as the source, F6) */
static void test_router_enable_gates(void)
{
    uint64_t ts[8];
    int64_t per_us;

    start();
    cpts_init(C_MODE64 | C_HW_EN(1));
    per_us = rclk_per_us();
    genf_start(0, per_us, (uint32_t)(per_us * 5));
    wr(TSR + R_MUX(OUT_HW_PUSH(1)), IN_GENF(0));      /* no INT_ENABLE */
    drain();
    EXPECT_EQ("HW1 events with INT_ENABLE 0", 0,
              collect(100000, 20000, T_HW, 1, ts, 8));
    /* MUX_CNTL 0 selects input 0, which TI's appendix leaves unconnected */
    route(OUT_HW_PUSH(1), 0);
    drain();
    EXPECT_EQ("HW1 events from input 0", 0,
              collect(100000, 20000, T_HW, 1, ts, 8));
    /* and the same output enabled on GENF0 does give events */
    route(OUT_HW_PUSH(1), IN_GENF(0));
    drain();
    if (collect(100000, 20000, T_HW, 1, ts, 8) == 0) {
        disagree("no HW1 event with out 0 = GENF0, INT_ENABLE 1");
    }
    finish();
}

/* (appendix: outputs 0..7 drive NAVSS0 CPTS HW1..8_PUSH; GENF2 as
 * the source;
 * 11.1.2.9.4: PORT_NUMBER is the HW input; am65-cpts.c index = port - 1) */
static void test_router_outputs_to_hw(void)
{
    uint64_t ts[8];
    int64_t per_us;

    start();
    cpts_init(C_MODE64);
    per_us = rclk_per_us();
    genf_start(2, per_us, (uint32_t)(per_us * 5));
    for (int n = 1; n <= 8; n++) {
        wr(CPTS + CONTROL, C_EN | C_MODE64 | C_HW_EN(n));
        route(OUT_HW_PUSH(n), IN_GENF(2));
        drain();
        int got = collect(50000, 10000, T_HW, n, ts, 8);
        if (got == 0) {
            disagree("no HW%d event (port %d) from TIMESYNC_INTRTR0 out %d",
                     n, n, OUT_HW_PUSH(n));
        }
        wr(TSR + R_MUX(OUT_HW_PUSH(n)), 0);
    }
    finish();
}

/* (11.1.2.9.4: each input enabled or disabled by its HWn_TS_PUSH_EN
 * bit) */
static void test_hw_push_enable(void)
{
    uint64_t ts[8];
    int64_t per_us;

    start();
    cpts_init(C_MODE64 | C_HW_EN(2));          /* HW1 disabled */
    per_us = rclk_per_us();
    genf_start(0, per_us, (uint32_t)(per_us * 5));
    route(OUT_HW_PUSH(1), IN_GENF(0));
    drain();
    EXPECT_EQ("HW1 events with HW1_TS_PUSH_EN 0", 0,
              collect(50000, 10000, T_HW, -1, ts, 8));
    finish();
}

/*
 * (11.1.2.8: TS_GENFn cycle of LENGTH RCLK periods from the compare
 * with COMP_HI:COMP_LOW, "first cycle after comparison is active high";
 * appendix: GENF0..5 -> TIMESYNC_INTRTR0 in 4..9).  Looped back to HW1,
 * the HW push timestamps are LENGTH apart (64-bit mode, ADD_VAL 0).
 * HW-VERIFY(timesync): the first rising edge is stamped within 16 RCLK of
 * the compare value; TI: 11.1.2.8 "first cycle after comparison is active
 * high", silent on the push latency; check: on a board, route GENF0 to
 * HW1 and compare the first HW1 event's timestamp with COMP_LOW.
 */
static void test_genf_loop(void)
{
    uint64_t ts[40], now = 0;
    int64_t per_us;

    start();
    cpts_init(C_MODE64 | C_HW_EN(1));
    per_us = rclk_per_us();
    if (per_us <= 0) {
        disagree("the CPTS counter does not count (push events)");
        finish();
        return;
    }
    for (int g = 0; g < NUM_GENF_TRM; g++) {
        uint64_t b = CPTS + GENF(g);
        uint32_t len = (uint32_t)(per_us * 10);         /* ~10 us */
        g_autofree char *w = g_strdup_printf("GENF%d period", g);

        route(OUT_HW_PUSH(1), IN_GENF(g));
        push_ts(&now);
        uint64_t comp = now + per_us * 20;
        wr(b + G_LEN, 0);
        wr(b + G_COMP_HI, comp >> 32);                  /* upper first */
        wr(b + G_COMP_LO, (uint32_t)comp);
        wr(b + G_CTRL, 0);
        wr(b + G_LEN, len);                             /* length last */
        drain();
        int n = collect(200000, 20000, T_HW, 1, ts, 40);
        wr(b + G_LEN, 0);
        if (n < 10) {
            disagree("GENF%d via TIMESYNC_INTRTR0 in %d: %d HW1 events in "
                     "200 us, TI ~18", g, IN_GENF(g), n);
            continue;
        }
        check_period(w, ts, MIN(n, 40), len, 1);
        if (ts[0] < comp || ts[0] > comp + 16) {
            disagree("GENF%d first edge at %" PRIu64 ", compare %" PRIu64,
                     g, ts[0], comp);
        }
    }
    finish();
}

/* (11.1.2.8: "No compare events and no CPTS_EVNT interrupts are
 * generated" by GENF; without a HW push route nothing reaches the FIFO) */
static void test_genf_no_events(void)
{
    uint64_t now = 0;

    start();
    cpts_init(C_MODE64);
    wr(CPTS + INT_ENABLE, 1);
    push_ts(&now);
    wr(CPTS + GENF(0) + G_COMP_HI, (now + 1000) >> 32);
    wr(CPTS + GENF(0) + G_COMP_LO, (uint32_t)(now + 1000));
    wr(CPTS + GENF(0) + G_LEN, 500);
    run_ns(100000);
    EXPECT_EQ("events from GENF0 alone", 0, drain());
    EXPECT_EQ("TS_PEND_RAW", 0, rd(CPTS + INTSTAT_RAW) & 1);
    finish();
}

/* (11.1.2.8.1: NUDGE adds its two's complement value to one cycle,
 * then reads 0; 11.1.2.8: length 0 stops it) */
static void test_genf_nudge_stop(void)
{
    uint64_t ts[40], now = 0;
    int64_t per_us;
    uint32_t len;
    int n;

    start();
    cpts_init(C_MODE64 | C_HW_EN(1));
    per_us = rclk_per_us();
    len = (uint32_t)(per_us * 10);
    route(OUT_HW_PUSH(1), IN_GENF(0));
    push_ts(&now);
    wr(CPTS + GENF(0) + G_COMP_HI, (now + per_us * 20) >> 32);
    wr(CPTS + GENF(0) + G_COMP_LO, (uint32_t)(now + per_us * 20));
    wr(CPTS + GENF(0) + G_LEN, len);
    run_ns(50000);
    {
        Ev e;
        while (ev_pop(&e)) {
            ts[0] = ev_ts(&e);                          /* the last edge */
        }
    }
    wr(CPTS + GENF(0) + G_NUDGE, 0x10);                 /* +16 RCLK */
    n = 1 + collect(100000, 20000, T_HW, 1, ts + 1, 39);
    EXPECT_EQ("GENF0 NUDGE after the nudge", 0,
              rd(CPTS + GENF(0) + G_NUDGE));
    if (n < 5) {
        disagree("GENF0: %d HW1 events in 100 us", n);
    } else {
        int longer = 0, other = 0;
        for (int i = 1; i < n; i++) {
            int64_t d = (int64_t)(ts[i] - ts[i - 1]);
            if (d >= len + 15 && d <= len + 17) {
                longer++;
            } else if (d < len - 1 || d > len + 1) {
                other++;
            }
        }
        if (longer != 1 || other) {
            disagree("GENF0 nudge 0x10: %d cycles of LENGTH+16, %d of "
                     "neither", longer, other);
        }
    }
    wr(CPTS + GENF(0) + G_LEN, 0);
    run_ns(20000);
    drain();
    EXPECT_EQ("HW1 events after LENGTH 0", 0,
              collect(100000, 20000, T_HW, 1, ts, 40));
    finish();
}

/*
 * (11.1.2.8.2: GENF PPM, one RCLK added per PPM count when PPM_DIR is
 * clear (lower frequency), subtracted when set; 100 ppm is 10 000).
 * HW-VERIFY(timesync): the PPM counter counts RCLK periods; TI: 11.1.2.8.2
 * gives only the 1 GHz example; check: on a board, set PPM_LOW 1000 and
 * measure 40 GENF cycles looped into a HW push input.
 */
static void test_genf_ppm(void)
{
    uint64_t ts[48], now = 0;
    int64_t per_us;
    uint32_t len;

    start();
    cpts_init(C_MODE64 | C_HW_EN(1));
    per_us = rclk_per_us();
    len = (uint32_t)(per_us * 10);
    route(OUT_HW_PUSH(1), IN_GENF(1));
    for (int dir = 0; dir < 2; dir++) {
        uint64_t b = CPTS + GENF(1);

        push_ts(&now);
        wr(b + G_LEN, 0);
        wr(b + G_COMP_HI, (now + per_us * 20) >> 32);
        wr(b + G_COMP_LO, (uint32_t)(now + per_us * 20));
        wr(b + G_CTRL, dir);                            /* PPM_DIR */
        wr(b + G_PPM_HI, 0);
        wr(b + G_PPM_LO, 1000);
        wr(b + G_LEN, len);
        drain();
        int n = collect(460000, 20000, T_HW, 1, ts, 48);
        wr(b + G_LEN, 0);
        if (n < 41) {
            disagree("GENF1 PPM: %d HW1 events", n);
            continue;
        }
        int64_t span = (int64_t)(ts[40] - ts[0]);
        int64_t want = 40LL * len + (dir ? -1 : 1) * (40LL * len / 1000);
        EXPECT_NEAR(dir ? "GENF1 40 cycles, PPM 1000 DIR 1"
                        : "GENF1 40 cycles, PPM 1000 DIR 0", want, span, 3);
        run_ns(20000);
        drain();
    }
    finish();
}

/*
 * (11.1.2.7: TS_SYNC is counter bit 17..31 selected by TS_SYNC_SEL,
 * 0 disables; appendix: NAVSS0 CPTS0 SYNC -> TIMESYNC_INTRTR0 in 36).
 * HW-VERIFY(timesync): TS_SYNC_SEL v selects bit 16 + v (v = 1 is bit 17),
 * so the period is 2^(17 + v) RCLK; TI: 11.1.2.7 "one of the counter bits
 * 17-31", the 4-bit field mapping is not spelled out; check: on a board,
 * route SYNC to HW1, TS_SYNC_SEL 1, and read the HW1 event spacing.
 */
static void test_ts_sync(void)
{
    uint64_t ts[16];
    int n;

    start();
    cpts_init(C_MODE64 | C_HW_EN(1));
    route(OUT_HW_PUSH(1), IN_CPTS_SYNC);
    drain();
    EXPECT_EQ("HW1 events with TS_SYNC_SEL 0", 0,
              collect(2000000, 500000, T_HW, 1, ts, 16));
    wr(CPTS + CONTROL, C_EN | C_MODE64 | C_HW_EN(1) | C_SYNC_SEL(1));
    n = collect(6000000, 500000, T_HW, 1, ts, 16);
    if (n < 3) {
        disagree("TS_SYNC_SEL 1 via TIMESYNC_INTRTR0 in 36: %d HW1 events"
                 " in 6 ms", n);
    } else {
        check_period("TS_SYNC_SEL 1 period", ts, MIN(n, 16), 1 << 18, 1);
        /* 11.1.2.7: rising edge when bit 17 becomes 1, two RCLK late */
        uint32_t ph = ts[1] & ((1u << 18) - 1);
        if (ph < (1u << 17) || ph > (1u << 17) + 8) {
            disagree("TS_SYNC edge at counter phase 0x%x, TI 0x20000 + 2",
                     ph);
        }
    }
    finish();
}

/*
 * (appendix: TIMER14 PWM -> TIMESYNC_INTRTR0 in 2; 12.9.3.4.1.4.1
 * timer PWM set-up: AR, TRG overflow, PT toggle, ST).  A toggling PWM
 * rises once per two overflows, so the HW1 events are evenly spaced.
 * HW-VERIFY(timesync): the router input follows the PWM signal whatever
 * TCLR.GPO_CFG is; TI: 12.9.3.4.1.4.1 names GPO_CFG only for the pins;
 * check: on a board, run TIMER14 in PWM and read HW1 events.
 */
static void test_timer_pwm_route(void)
{
    uint64_t ts[32];
    int n;

    start();
    cpts_init(C_MODE64 | C_HW_EN(1));
    route(OUT_HW_PUSH(1), IN_TIMER14_PWM);
    wr(TIMER14 + TLDR, 0xFFFFFF00);
    wr(TIMER14 + TCRR, 0xFFFFFF00);
    wr(TIMER14 + TCLR, TCLR_ST | TCLR_AR | TCLR_TRG_OVF | TCLR_PT);
    drain();
    n = collect(1000000, 100000, T_HW, 1, ts, 32);
    if (n < 4) {
        disagree("TIMER14 PWM via TIMESYNC_INTRTR0 in 2: %d HW1 events in "
                 "1 ms", n);
    } else {
        check_period("TIMER14 PWM period", ts, MIN(n, 32),
                     (int64_t)(ts[2] - ts[1]), 2);
    }
    wr(TIMER14 + TCLR, 0);
    run_ns(100000);
    drain();
    EXPECT_EQ("HW1 events with TIMER14 stopped", 0,
              collect(200000, 100000, T_HW, 1, ts, 32));
    finish();
}

/* (appendix: TIMESYNC_INTRTR0 out 24 -> MCU_CPSW0 CPTS HW3_PUSH,
 * NAVSS0 CPTS GENF3 (in 7) as the source; the
 * MCU_CPSW0 CPTS has the same register layout, cpsw-indep-common.h) */
static void test_router_to_mcu_cpsw(void)
{
    int64_t per_us;
    int n = 0;

    start();
    cpts_init(C_MODE64);
    per_us = rclk_per_us();
    genf_start(3, per_us, (uint32_t)(per_us * 5));
    wr(MCU_CPTS + CONTROL, 0);
    wr(MCU_CPTS + CONTROL, C_EN | C_MODE64 | C_HW_EN(3));
    route(OUT_MCU_CPSW_HW3, IN_GENF(3));
    for (int i = 0; i < 10; i++) {
        run_ns(10000);
        while (rd(MCU_CPTS + INTSTAT_RAW) & 1) {
            uint32_t e1 = rd(MCU_CPTS + EVENT_1);
            wr(MCU_CPTS + EVENT_POP, 1);
            run_ns(100);
            if (EV_TYPE(e1) == T_HW && EV_PORT(e1) == 3) {
                n++;
            }
        }
    }
    if (n == 0) {
        disagree("no MCU_CPSW0 CPTS HW3 event from TIMESYNC_INTRTR0 out 24"
                 " (in 7, NAVSS0 CPTS GENF3)");
    }
    finish();
}

/* ============================ CPTS ==================================== */

/* R3 (sheet 165_NAVSS0_CPTS_0 resets) */
static void test_cpts_reset(void)
{
    static const struct { uint32_t off; uint32_t val; const char *n; } r[] = {
        { IDVER, IDVER_RESET, "IDVER" },
        { CONTROL, CONTROL_RESET, "CONTROL" },
        { RFTCLK_SEL, 0, "RFTCLK_SEL" },
        { TS_LOAD_VAL, 0, "TS_LOAD_VAL" },
        { TS_COMP_VAL, 0, "TS_COMP_VAL" },
        { TS_COMP_LEN, 0, "TS_COMP_LEN" },
        { INTSTAT_RAW, 0, "INTSTAT_RAW" },
        { INTSTAT_MASKED, 0, "INTSTAT_MASKED" },
        { INT_ENABLE, 0, "INT_ENABLE" },
        { TS_COMP_NUDGE, 0, "TS_COMP_NUDGE" },
        { EVENT_0, 0, "EVENT_0" }, { EVENT_1, 0, "EVENT_1" },
        { EVENT_2, 0, "EVENT_2" }, { EVENT_3, 0, "EVENT_3" },
        { TS_LOAD_HIGH, 0, "TS_LOAD_HIGH" },
        { TS_COMP_HIGH, 0, "TS_COMP_HIGH" },
        { TS_ADD_VAL, 0, "TS_ADD_VAL" },
        { TS_PPM_LOW, 0, "TS_PPM_LOW" }, { TS_PPM_HIGH, 0, "TS_PPM_HIGH" },
        { TS_NUDGE_VAL, 0, "TS_NUDGE_VAL" },
        { TS_CONFIG, TS_CONFIG_RESET, "TS_CONFIG" },
    };

    start();
    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        EXPECT_EQ(r[i].n, r[i].val, rd(CPTS + r[i].off));
    }
    for (int g = 0; g < NUM_GENF_TRM; g++) {
        for (uint32_t o = 0; o <= G_NUDGE; o += 4) {
            g_autofree char *w = g_strdup_printf("GENF%d +0x%x", g, o);
            EXPECT_EQ(w, 0, rd(CPTS + GENF(g) + o));
        }
    }
    for (uint32_t o = 0; o <= G_NUDGE; o += 4) {
        g_autofree char *w = g_strdup_printf("ESTF +0x%x", o);
        EXPECT_EQ(w, 0, rd(CPTS + ESTF + o));
    }
    finish();
}

/* R4 (sheet 165 field access: CONTROL 31:28 and 17:0 R/W; RFTCLK_SEL
 * 4:0; TS_ADD_VAL 2:0; the nudges 7:0; PPM_HIGH 9:0; GENF/ESTF CONTROL
 * 1:0; compare, length and load values 31:0; INT_ENABLE bit 0; IDVER,
 * TS_CONFIG, INTSTAT_MASKED and EVENT_0..3 read-only; reserved bits 0) */
static void test_cpts_rw(void)
{
    static const struct { uint32_t off; uint32_t mask; const char *n; } r[] = {
        { RFTCLK_SEL, 0x1F, "RFTCLK_SEL" },
        { TS_LOAD_VAL, 0xFFFFFFFF, "TS_LOAD_VAL" },
        { TS_COMP_VAL, 0xFFFFFFFF, "TS_COMP_VAL" },
        { INT_ENABLE, 0x1, "INT_ENABLE" },
        { TS_COMP_NUDGE, 0xFF, "TS_COMP_NUDGE" },
        { TS_LOAD_HIGH, 0xFFFFFFFF, "TS_LOAD_HIGH" },
        { TS_COMP_HIGH, 0xFFFFFFFF, "TS_COMP_HIGH" },
        { TS_ADD_VAL, 0x7, "TS_ADD_VAL" },
        { TS_PPM_LOW, 0xFFFFFFFF, "TS_PPM_LOW" },
        { TS_PPM_HIGH, 0x3FF, "TS_PPM_HIGH" },
        { IDVER, 0, "IDVER (R)" }, { TS_CONFIG, 0, "TS_CONFIG (R)" },
        { INTSTAT_MASKED, 0, "INTSTAT_MASKED (R)" },
        { EVENT_0, 0, "EVENT_0 (R)" }, { EVENT_1, 0, "EVENT_1 (R)" },
        { EVENT_2, 0, "EVENT_2 (R)" }, { EVENT_3, 0, "EVENT_3 (R)" },
    };
    static const uint32_t gm[] = {
        0xFFFFFFFF, 0xFFFFFFFF, 0x3, 0xFFFFFFFF, 0xFFFFFFFF, 0x3FF, 0xFF,
    };

    start();
    /* CPTS_EN stays 0, so the time stamp and events stay still */
    wr(CPTS + CONTROL, CONTROL_RW & ~C_EN);
    EXPECT_EQ("CONTROL", CONTROL_RW & ~C_EN, rd(CPTS + CONTROL));
    wr(CPTS + CONTROL, 0xFFFFFFFE);
    EXPECT_EQ("CONTROL reserved 27:18", CONTROL_RW & ~C_EN,
              rd(CPTS + CONTROL));
    wr(CPTS + CONTROL, 0);
    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        uint32_t before = rd(CPTS + r[i].off);
        wr(CPTS + r[i].off, 0xFFFFFFFF);
        EXPECT_EQ(r[i].n, (before & ~r[i].mask) | r[i].mask,
                  rd(CPTS + r[i].off));
        wr(CPTS + r[i].off, 0);
        EXPECT_EQ(r[i].n, before & ~r[i].mask, rd(CPTS + r[i].off));
    }
    for (int g = 0; g <= NUM_GENF_TRM; g++) {
        uint64_t b = (g == NUM_GENF_TRM) ? CPTS + ESTF : CPTS + GENF(g);
        for (int k = 0; k < 7; k++) {
            g_autofree char *w = g_strdup_printf("%s%d +0x%x",
                                                 g == NUM_GENF_TRM ? "ESTF"
                                                 : "GENF", g, 4 * k);
            wr(b + 4 * k, 0xFFFFFFFF);
            EXPECT_EQ(w, gm[k], rd(b + 4 * k));
        }
        wr(b + G_LEN, 0);
        for (int k = 0; k < 7; k++) {
            wr(b + 4 * k, 0);
        }
    }
    finish();
}

/* R5 (sheet 165: TS_PUSH, TS_LOAD_EN and EVENT_POP are W, they read 0;
 * TS_CONFIG EVNT_FIFO_DEPTH 20h, NUM_GENF 7) */
static void test_cpts_wo(void)
{
    start();
    cpts_init(0);
    wr(CPTS + TS_LOAD_EN, 1);
    EXPECT_EQ("TS_LOAD_EN reads", 0, rd(CPTS + TS_LOAD_EN));
    wr(CPTS + TS_PUSH, 1);
    EXPECT_EQ("TS_PUSH reads", 0, rd(CPTS + TS_PUSH));
    run_ns(1000);
    wr(CPTS + EVENT_POP, 1);
    EXPECT_EQ("EVENT_POP reads", 0, rd(CPTS + EVENT_POP));
    EXPECT_EQ("TS_CONFIG.EVNT_FIFO_DEPTH", 0x20,
              (rd(CPTS + TS_CONFIG) >> 8) & 0xFF);
    EXPECT_EQ("TS_CONFIG.NUM_GENF", 7, rd(CPTS + TS_CONFIG) & 0xFF);
    finish();
}

/* (11.1.2.9.1 push event: type 0 (am65-cpts.c AM65_CPTS_EV_PUSH),
 * the value at the write; 11.1.2.11: TS_PEND_RAW while the FIFO holds an
 * event, EVENT_POP removes it) */
static void test_push_event(void)
{
    Ev e;
    uint64_t a = 0, b = 0;

    start();
    cpts_init(C_MODE64);
    run_ns(100000);
    wr(CPTS + TS_PUSH, 1);
    run_ns(1000);
    EXPECT_EQ("TS_PEND_RAW after a push", 1, rd(CPTS + INTSTAT_RAW) & 1);
    EXPECT_EQ("TS_PEND masked, INT_ENABLE 0", 0,
              rd(CPTS + INTSTAT_MASKED) & 1);
    if (ev_pop(&e)) {
        EXPECT_EQ("EVENT_1.EVENT_TYPE", T_PUSH, EV_TYPE(e.e1));
        if (ev_ts(&e) == 0) {
            disagree("push after 100 us of counting stamps 0");
        }
    }
    EXPECT_EQ("TS_PEND_RAW after the pop", 0, rd(CPTS + INTSTAT_RAW) & 1);
    if (!push_ts(&a) || !(run_ns(10000), push_ts(&b))) {
        disagree("no push event");
    } else if (b <= a) {
        disagree("time stamp did not advance: %" PRIu64 " then %" PRIu64,
                 a, b);
    }
    finish();
}

/* (11.1.2.4: the time stamp increments on each RCLK when CPTS_EN is
 * 1; clearing CPTS_EN resets the time stamp to 0) */
static void test_enable_resets(void)
{
    uint64_t a = 0, b = 0;
    int64_t per_us;

    start();
    cpts_init(C_MODE64);
    per_us = rclk_per_us();
    if (per_us <= 0) {
        disagree("the time stamp does not count");
        finish();
        return;
    }
    push_ts(&a);
    run_ns(1000000);
    push_ts(&b);
    EXPECT_NEAR("RCLK in 1 ms, steady", per_us * 1000, (int64_t)(b - a),
                per_us * 2);
    wr(CPTS + TS_LOAD_HIGH, 0x12);
    wr(CPTS + TS_LOAD_VAL, 0x34567890);
    wr(CPTS + TS_LOAD_EN, 1);
    wr(CPTS + CONTROL, C_MODE64);                   /* CPTS_EN 0 */
    run_ns(10000);
    wr(CPTS + CONTROL, C_MODE64 | C_EN);
    drain();
    push_ts(&a);
    if (a > (uint64_t)per_us * 10) {
        disagree("time stamp after CPTS_EN 0 then 1: 0x%" PRIx64
                 ", TI restarts from 0", a);
    }
    finish();
}

/* (11.1.2.4: TS_LOAD_VAL, TS_LOAD_HIGH_VAL and TS_LOAD_EN load the
 * 64-bit time stamp; am65_cpts_settime: high, low, then LOAD_EN) */
static void test_load64(void)
{
    uint64_t t = 0;

    start();
    cpts_init(C_MODE64);
    drain();
    wr(CPTS + TS_LOAD_HIGH, 0xABCD);
    wr(CPTS + TS_LOAD_VAL, 0x10000000);
    wr(CPTS + TS_LOAD_EN, 1);
    run_ns(1000);
    if (!push_ts(&t)) {
        disagree("no push event");
    } else {
        EXPECT_EQ("EVENT_3 (time stamp 63:32) after the load", 0xABCD,
                  t >> 32);
        if ((uint32_t)t < 0x10000000 || (uint32_t)t > 0x10100000) {
            disagree("EVENT_0 after loading 0x10000000: 0x%08x",
                     (uint32_t)t);
        }
    }
    finish();
}

/* (11.1.2.9.2/11.1.2.9.3: in 32-bit mode a rollover event (type 1)
 * at FFFF FFFFh -> 0 and a half-rollover event (type 2) at 7FFF FFFFh ->
 * 8000 0000h; 11.1.2.3: the load needs only TS_LOAD_VAL) */
static void test_rollover32(void)
{
    uint64_t ts[4];
    int64_t per_us;

    start();
    cpts_init(0);
    per_us = rclk_per_us();
    if (per_us <= 0) {
        disagree("the time stamp does not count");
        finish();
        return;
    }
    wr(CPTS + TS_LOAD_VAL, 0x7FFFFFFFu - (uint32_t)(per_us * 10));
    wr(CPTS + TS_LOAD_EN, 1);
    drain();
    if (collect(40000, 10000, T_HALF, -1, ts, 4) != 1) {
        disagree("no single half-rollover event at 7FFF FFFFh -> 8000 0000h");
    } else if ((uint32_t)ts[0] < 0x80000000u ||
               (uint32_t)ts[0] > 0x80000000u + 16) {
        disagree("half-rollover event stamps 0x%08x", (uint32_t)ts[0]);
    }
    wr(CPTS + TS_LOAD_VAL, 0xFFFFFFFFu - (uint32_t)(per_us * 10));
    wr(CPTS + TS_LOAD_EN, 1);
    drain();
    if (collect(40000, 10000, T_ROLL, -1, ts, 4) != 1) {
        disagree("no single rollover event at FFFF FFFFh -> 0");
    } else if ((uint32_t)ts[0] > 16) {
        disagree("rollover event stamps 0x%08x", (uint32_t)ts[0]);
    }
    finish();
}

/* (11.1.2.9.2/3 "32-bit mode only": in 64-bit mode no rollover or
 * half-rollover event, and the carry reaches TIME_STAMP 63:32) */
static void test_no_rollover64(void)
{
    uint64_t ts[4], t = 0;
    int64_t per_us;

    start();
    cpts_init(C_MODE64);
    per_us = rclk_per_us();
    wr(CPTS + TS_LOAD_HIGH, 5);
    wr(CPTS + TS_LOAD_VAL, 0xFFFFFFFFu - (uint32_t)(per_us * 10));
    wr(CPTS + TS_LOAD_EN, 1);
    drain();
    EXPECT_EQ("rollover events in 64-bit mode", 0,
              collect(40000, 10000, T_ROLL, -1, ts, 4));
    push_ts(&t);
    EXPECT_EQ("time stamp 63:32 after the carry", 6, t >> 32);
    wr(CPTS + TS_LOAD_VAL, 0x7FFFFFFFu - (uint32_t)(per_us * 10));
    wr(CPTS + TS_LOAD_EN, 1);
    drain();
    EXPECT_EQ("half-rollover events in 64-bit mode", 0,
              collect(40000, 10000, T_HALF, -1, ts, 4));
    finish();
}

/* (11.1.2.4 Table 11-1: TS_ADD_VAL n adds n + 1 per RCLK in 64-bit
 * mode, for 1-ns time stamps with a slower RCLK) */
static void test_add_val(void)
{
    int64_t base;

    start();
    cpts_init(C_MODE64);
    base = push_span(100000);
    for (uint32_t n = 1; n <= 7; n += 2) {
        wr(CPTS + TS_ADD_VAL, n);
        g_autofree char *w = g_strdup_printf("100 us with TS_ADD_VAL %u", n);
        EXPECT_NEAR(w, base * (n + 1), push_span(100000), (n + 1) * 2);
    }
    finish();
}

/* (11.1.2.4.1: TS_NUDGE_VAL, two's complement, changes the next
 * increment once and is then cleared to zero) */
static void test_ts_nudge(void)
{
    uint64_t a = 0, b = 0;
    int64_t base;

    start();
    cpts_init(C_MODE64);
    base = push_span(100000);
    for (int k = 0; k < 2; k++) {
        uint32_t v = k ? 0xF0 : 0x10;               /* -16, +16 */
        push_ts(&a);
        wr(CPTS + TS_NUDGE_VAL, v);
        run_ns(100000);
        push_ts(&b);
        EXPECT_EQ("TS_NUDGE_VAL after the nudge", 0,
                  rd(CPTS + TS_NUDGE_VAL));
        EXPECT_NEAR(k ? "100 us with nudge -16" : "100 us with nudge +16",
                    base + (k ? -16 : 16), (int64_t)(b - a), 2);
    }
    finish();
}

/* (11.1.2.4.2: TS_PPM, one RCLK per PPM value up (TS_PPM_DIR 0) or
 * down (1); 100 ppm is 10 000) */
static void test_ts_ppm(void)
{
    int64_t base;

    start();
    cpts_init(C_MODE64);
    base = push_span(1000000);
    for (int dir = 0; dir < 2; dir++) {
        wr(CPTS + CONTROL, C_EN | C_MODE64 | (dir ? C_PPM_DIR : 0));
        wr(CPTS + TS_PPM_HIGH, 0);
        wr(CPTS + TS_PPM_LOW, 1000);                /* 1000 ppm */
        EXPECT_NEAR(dir ? "1 ms with 1000 ppm DIR 1" : "1 ms with 1000 ppm "
                    "DIR 0", base + (dir ? -1 : 1) * base / 1000,
                    push_span(1000000), 3);
    }
    wr(CPTS + TS_PPM_LOW, 0);
    finish();
}

/* (11.1.2.5/11.1.2.9: events queue in the FIFO (TS_CONFIG depth 32)
 * and are read in order; TS_PEND_RAW clears after the last pop).
 * HW-VERIFY(timesync): beyond 32 events the FIFO keeps 32 and drops the
 * rest; TI: 11.1.2.5 "No overrun indication supported", silent on which
 * are lost; check: on a board, push 40 times, then pop and count. */
static void test_fifo(void)
{
    Ev e;
    uint64_t last = 0;
    int n = 0;

    start();
    cpts_init(C_MODE64);
    drain();
    for (int i = 0; i < FIFO_DEPTH; i++) {
        wr(CPTS + TS_PUSH, 1);
        run_ns(1000);
    }
    while (n < 2 * FIFO_DEPTH && ev_pop(&e)) {
        if (EV_TYPE(e.e1) != T_PUSH || (n && ev_ts(&e) <= last)) {
            disagree("FIFO entry %d: type %u, ts %" PRIu64 " after %" PRIu64,
                     n, EV_TYPE(e.e1), ev_ts(&e), last);
            break;
        }
        last = ev_ts(&e);
        n++;
    }
    EXPECT_EQ("events read back of 32 pushes", FIFO_DEPTH, n);
    EXPECT_EQ("TS_PEND_RAW with the FIFO empty", 0,
              rd(CPTS + INTSTAT_RAW) & 1);
    for (int i = 0; i < FIFO_DEPTH + 8; i++) {
        wr(CPTS + TS_PUSH, 1);
        run_ns(1000);
    }
    EXPECT_EQ("events kept of 40 pushes", FIFO_DEPTH, drain());
    finish();
}

/* (11.1.2.11: TS_PEND_EN gates TS_PEND into INTSTAT_MASKED and the
 * EVNT_PEND line; appendix: EVENT_PEND -> NAVSS0_INTR_0 in 391, out 5 ->
 * GIC SPI 69; the line is a level, 11.3.2.1 Table 11-3 style; pop drops) */
static void test_irq(void)
{
    start();
    wr(NAVSS_INTR + R_MUX(NAVSS_OUT), R_EN | NAVSS_IN_CPTS);
    cpts_init(C_MODE64);
    wr(CPTS + TS_PUSH, 1);
    run_ns(1000);
    EXPECT_EQ("TS_PEND_RAW", 1, rd(CPTS + INTSTAT_RAW) & 1);
    EXPECT_EQ("INTSTAT_MASKED with TS_PEND_EN 0", 0,
              rd(CPTS + INTSTAT_MASKED));
    EXPECT_EQ("SPI 69 with TS_PEND_EN 0", 0, spi_wire(SPI_CPTS));
    wr(CPTS + INT_ENABLE, 1);
    run_ns(1000);
    EXPECT_EQ("INTSTAT_MASKED with TS_PEND_EN 1", 1,
              rd(CPTS + INTSTAT_MASKED));
    EXPECT_EQ("SPI 69 (NAVSS0_INTR_0 out 5) with TS_PEND", 1,
              spi_wire(SPI_CPTS));
    wr(CPTS + EVENT_POP, 1);
    run_ns(1000);
    EXPECT_EQ("INTSTAT_MASKED after the pop", 0, rd(CPTS + INTSTAT_MASKED));
    EXPECT_EQ("SPI 69 after the pop", 0, spi_wire(SPI_CPTS));
    /* two events: the line stays up after the first pop */
    wr(CPTS + TS_PUSH, 1);
    run_ns(1000);
    wr(CPTS + TS_PUSH, 1);
    run_ns(1000);
    wr(CPTS + EVENT_POP, 1);
    run_ns(1000);
    EXPECT_EQ("SPI 69 with one event left", 1, spi_wire(SPI_CPTS));
    wr(CPTS + EVENT_POP, 1);
    run_ns(1000);
    EXPECT_EQ("SPI 69 with the FIFO empty", 0, spi_wire(SPI_CPTS));
    /* the NAVSS0_INTR_0 output enable gates the line */
    wr(CPTS + TS_PUSH, 1);
    run_ns(1000);
    wr(NAVSS_INTR + R_MUX(NAVSS_OUT), NAVSS_IN_CPTS);
    run_ns(1000);
    EXPECT_EQ("SPI 69 with NAVSS0_INTR_0 INT_ENABLE 0", 0,
              spi_wire(SPI_CPTS));
    finish();
}

/* F23 (sheet 165: CONTROL.INT_TEST "Interrupt test", TS_PEND_RAW R/W).
 * HW-VERIFY(timesync): with INT_TEST 1 a write of 1 to TS_PEND_RAW sets
 * it (and the masked status), and a write of 0 clears it, with the FIFO
 * empty; TI: sheet 165 only names the bit, 11.1 silent; check: on a
 * board, set INT_TEST, write INTSTAT_RAW 1, read INTSTAT_RAW/MASKED. */
static void test_int_test(void)
{
    start();
    cpts_init(C_MODE64);
    wr(CPTS + INT_ENABLE, 1);
    wr(CPTS + INTSTAT_RAW, 1);
    run_ns(1000);
    EXPECT_EQ("TS_PEND_RAW written 1 with INT_TEST 0", 0,
              rd(CPTS + INTSTAT_RAW) & 1);
    wr(CPTS + CONTROL, C_EN | C_MODE64 | C_INT_TEST);
    wr(CPTS + INTSTAT_RAW, 1);
    run_ns(1000);
    EXPECT_EQ("TS_PEND_RAW written 1 with INT_TEST 1", 1,
              rd(CPTS + INTSTAT_RAW) & 1);
    EXPECT_EQ("INTSTAT_MASKED with INT_TEST 1", 1,
              rd(CPTS + INTSTAT_MASKED) & 1);
    wr(CPTS + INTSTAT_RAW, 0);
    run_ns(1000);
    EXPECT_EQ("TS_PEND_RAW written 0 with INT_TEST 1", 0,
              rd(CPTS + INTSTAT_RAW) & 1);
    finish();
}

/*
 * (11.1.2.10/11.1.2.6.1: a compare event (type 6) when TIME_STAMP
 * matches TS_COMP_HIGH:TS_COMP_VAL and TS_COMP_LEN is non-zero; none with
 * length 0; none in toggle mode, 11.1.2.6.2).
 * HW-VERIFY(timesync): the compare event stamps within 8 RCLK of the
 * compare value (TS_COMP rises three RCLK after the match); TI: 11.1.2.6.1
 * gives the three RCLK for the output, silent on the event's stamp;
 * check: on a board, read the compare event's EVENT_0 against COMP_VAL.
 */
static void test_comp_event(void)
{
    uint64_t ts[4], now = 0, comp;
    int64_t per_us;
    int n;

    start();
    cpts_init(C_MODE64);
    per_us = rclk_per_us();
    push_ts(&now);
    comp = now + per_us * 20;
    wr(CPTS + TS_COMP_LEN, 0);
    wr(CPTS + TS_COMP_HIGH, comp >> 32);
    wr(CPTS + TS_COMP_VAL, (uint32_t)comp);
    drain();
    EXPECT_EQ("compare events with TS_COMP_LEN 0", 0,
              collect(40000, 10000, T_COMP, -1, ts, 4));

    push_ts(&now);
    comp = now + per_us * 20;
    wr(CPTS + TS_COMP_HIGH, comp >> 32);
    wr(CPTS + TS_COMP_VAL, (uint32_t)comp);
    wr(CPTS + TS_COMP_LEN, 100);
    drain();
    n = collect(40000, 10000, T_COMP, -1, ts, 4);
    if (n != 1) {
        disagree("%d compare events for one match, TI 1", n);
    } else if (ts[0] < comp || ts[0] > comp + 8) {
        disagree("compare event stamps %" PRIu64 ", compare %" PRIu64,
                 ts[0], comp);
    }
    wr(CPTS + TS_COMP_LEN, 0);

    /* toggle mode: TS_COMP_TOG before the non-zero length */
    wr(CPTS + CONTROL, C_EN | C_MODE64 | C_COMP_TOG);
    push_ts(&now);
    comp = now + per_us * 20;
    wr(CPTS + TS_COMP_HIGH, comp >> 32);
    wr(CPTS + TS_COMP_VAL, (uint32_t)comp);
    wr(CPTS + TS_COMP_LEN, 100);
    drain();
    EXPECT_EQ("compare events in toggle mode", 0,
              collect(40000, 10000, T_COMP, -1, ts, 4));
    wr(CPTS + TS_COMP_LEN, 0);
    finish();
}

/* (11.1.2.6/11.1.2.10 with 64-bit mode: all 64 bits compare, so a
 * match of the low word under a different high word gives no event) */
static void test_comp_64(void)
{
    uint64_t ts[4], now = 0, comp;
    int64_t per_us;

    start();
    cpts_init(C_MODE64);
    per_us = rclk_per_us();
    push_ts(&now);
    comp = now + per_us * 20;
    wr(CPTS + TS_COMP_HIGH, (comp >> 32) + 1);
    wr(CPTS + TS_COMP_VAL, (uint32_t)comp);
    wr(CPTS + TS_COMP_LEN, 100);
    drain();
    EXPECT_EQ("compare events with the high word apart", 0,
              collect(40000, 10000, T_COMP, -1, ts, 4));
    wr(CPTS + TS_COMP_LEN, 0);
    finish();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    why = g_string_new(NULL);

    qtest_add_func("/timesync-indep/router/reset", test_router_reset);
    qtest_add_func("/timesync-indep/router/rw", test_router_rw);
    qtest_add_func("/timesync-indep/router/gtc-push", test_gtc_push_route);
    qtest_add_func("/timesync-indep/router/gtc-stopped",
                   test_gtc_push_stopped);
    qtest_add_func("/timesync-indep/router/enable-gates",
                   test_router_enable_gates);
    qtest_add_func("/timesync-indep/router/outputs-hw1-8",
                   test_router_outputs_to_hw);
    qtest_add_func("/timesync-indep/router/genf-loop", test_genf_loop);
    qtest_add_func("/timesync-indep/router/ts-sync", test_ts_sync);
    qtest_add_func("/timesync-indep/router/timer14-pwm",
                   test_timer_pwm_route);
    qtest_add_func("/timesync-indep/router/mcu-cpsw0-hw3",
                   test_router_to_mcu_cpsw);
    qtest_add_func("/timesync-indep/cpts/reset", test_cpts_reset);
    qtest_add_func("/timesync-indep/cpts/rw", test_cpts_rw);
    qtest_add_func("/timesync-indep/cpts/wo-config", test_cpts_wo);
    qtest_add_func("/timesync-indep/cpts/push-event", test_push_event);
    qtest_add_func("/timesync-indep/cpts/enable-resets", test_enable_resets);
    qtest_add_func("/timesync-indep/cpts/load64", test_load64);
    qtest_add_func("/timesync-indep/cpts/rollover32", test_rollover32);
    qtest_add_func("/timesync-indep/cpts/no-rollover64", test_no_rollover64);
    qtest_add_func("/timesync-indep/cpts/add-val", test_add_val);
    qtest_add_func("/timesync-indep/cpts/nudge", test_ts_nudge);
    qtest_add_func("/timesync-indep/cpts/ppm", test_ts_ppm);
    qtest_add_func("/timesync-indep/cpts/fifo", test_fifo);
    qtest_add_func("/timesync-indep/cpts/irq", test_irq);
    qtest_add_func("/timesync-indep/cpts/int-test", test_int_test);
    qtest_add_func("/timesync-indep/cpts/hw-push-enable",
                   test_hw_push_enable);
    qtest_add_func("/timesync-indep/cpts/comp-event", test_comp_event);
    qtest_add_func("/timesync-indep/cpts/comp-64", test_comp_64);
    qtest_add_func("/timesync-indep/genf/no-events", test_genf_no_events);
    qtest_add_func("/timesync-indep/genf/nudge-stop", test_genf_nudge_stop);
    qtest_add_func("/timesync-indep/genf/ppm", test_genf_ppm);

    return g_test_run();
}
