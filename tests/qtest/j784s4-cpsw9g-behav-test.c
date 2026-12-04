/*
 * QTests of CPSW9G (CPSW0, CPSW_9XUSS_J7AM0 at 0x0C000000) behaviours of
 * TI's TRM SPRUJ52E 12.2.2 that a TDA4VP88 board's Ethernet uses (MAC
 * ports and a switch uplink on CPSW9G ports)
 * and that no other case shows: the CPTS outputs, the SerDes-side link
 * status registers and OUI deny / accept at the host port.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.2.2.3.7.9-11
 * (CPTS_COMP, CPTS_SYNC, CPTS_GENFn), 12.2.2.3.6.1.3 and
 * 12.2.2.3.6.1.17.3 (OUI deny / accept, egress process), Table 12-152
 * (OUI entry), 12.2.2.3.8 (host port), Table 2-1; the register workbook
 * J784S4_Registers_Public_20250808 sheet 71 (cpsw_9xuss_j7am0: CPTS
 * CONTROL, GENFn registers, QSGMII_STATUS, STATUS_XGMII_LINK,
 * STATUS_SGMII_LINK, PCSR_RX_STATUS) and sheet 242 (TIMESYNC_INTRTR0);
 * the appendix J784S4_Appendix_Public_20250628 (CPSW_9XUSS_J7AM0 CPTS
 * GENF0/1 -> TIMESYNC_INTRTR0 IN_14/15, SYNC -> IN_37, OUT_26-33 ->
 * CPTS HW1-8_PUSH, COMP -> CMPEVENT_INTRTR0 IN_9). The UDMA set-up of the
 * host receive path follows tests/qtest/indep/cpsw-indep-host-test.c
 * (main NAVSS, host 12's resources in TI's rm-cfg.yaml).
 *
 * Where TI states a delay the model does not have (CPTS_COMP rises three
 * RCLK after the compare, CPTS_SYNC is two RCLK after the count), the
 * cases accept both: they bound the edge from the compare / count on.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"
#include "qobject/qdict.h"

#define C9              0x0c000000ULL

/* ---- CPTS (sheet 71, CPSW_NU_CPTS at 3D000h) ---- */

#define CPTS            (C9 + 0x3d000)
#define CONTROL         0x04
#define   CTL_EN            (1u << 0)
#define   CTL_COMP_POL      (1u << 2)
#define   CTL_MODE64        (1u << 5)
#define   CTL_COMP_TOG      (1u << 6)
#define   CTL_HW_EN(n)      (1u << (7 + (n)))      /* HWn_TS_PUSH_EN */
#define   CTL_SYNC_SEL(v)   ((uint32_t)(v) << 28)
#define TS_PUSH         0x0c
#define TS_LOAD_VAL     0x10
#define TS_LOAD_EN      0x14
#define TS_COMP_VAL     0x18
#define TS_COMP_LEN     0x1c
#define INTSTAT_RAW     0x20
#define INTSTAT_MASKED  0x24
#define INT_ENABLE      0x28
#define TS_COMP_NUDGE   0x2c
#define EVENT_POP       0x30
#define EVENT_0         0x34
#define EVENT_1         0x38
#define EVENT_3         0x40
#define TS_LOAD_HIGH    0x44
#define TS_COMP_HIGH    0x48
/* GENFn at 3D0E0h; stride 20h (TI Linux am65-cpts.c, the sheet's j) */
#define GENF(i, r)      (0xe0 + 0x20 * (i) + (r))
#define G_COMP_LO       0x00
#define G_COMP_HI       0x04
#define G_CONTROL       0x08
#define   G_PPM_DIR         (1u << 0)
#define   G_POL_INV         (1u << 1)
#define G_LENGTH        0x0c
#define G_PPM_LO        0x10
#define G_NUDGE         0x18

#define EV_PUSH         0
#define EV_HW           3
#define EV_COMP         6

#define BASE_CTL        (CTL_EN | CTL_COMP_POL | CTL_MODE64)

/* event routers (Table 2-1; sheet 242 MUXCNTL_j at 4h + 4j) */
#define CMPEVENT        0x00a30000ULL
#define CMPEVENT_PATH   "/machine/soc/cmpevent-intr"
#define TIMESYNC        0x00a40000ULL
#define MUXCNTL(j)      (0x4 + 4 * (j))
#define MUX_EN          (1u << 16)
#define TS_IN_GENF(i)   (14 + (i))
#define TS_IN_SYNC      37
#define TS_OUT_HW(n)    (25 + (n))                  /* OUT_26 = HW1 */
#define CE_IN_COMP      9
#define MAIN_CPTS       0x310d0000ULL       /* NAVSS0_CPTS_0, sheet 165 */
#define CE_IN_MAIN_COMP 8                   /* its COMP: CMPEVENT IN_8 */
#define MAIN_IN_GENF(i) (4 + (i))           /* its GENFn: TIMESYNC IN_4.. */
#define MAIN_OUT_HW(n)  ((n) - 1)           /* TIMESYNC OUT_0..7: its HWn */
#define TS_IN_GTC       1                   /* GTC0 push event: IN_1 */
#define CTL_GENF_CLR_EN (1u << 17)          /* NAVSS0 CPTS CONTROL[17] */

/* GTC0 (sheet 129: GTC_CFG0 PUSHEVT, GTC_CFG1 CNTCR / CNTCV) */
#define GTC_PUSHEVT     0x00a80008ULL
#define GTC_CNTCR       0x00a90000ULL
#define GTC_CNTCV_LO    0x00a90008ULL
#define GTC_CNTCV_HI    0x00a9000cULL

typedef struct Ev {
    unsigned type, port;
    uint64_t ts;
} Ev;

/* the CPTS under test: CPSW9G's, or NAVSS0_CPTS_0 (main_cpts) */
static uint64_t cpts_base = CPTS;

static uint32_t crd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, cpts_base + off);
}

static void cwr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, cpts_base + off, v);
}

/* Pop every event of the FIFO (12.2.2.3.7.16), the first @max kept. */
static int pop_all(QTestState *q, Ev *ev, int max)
{
    int n = 0;

    while (crd(q, INTSTAT_RAW) & 1) {
        uint32_t e1 = crd(q, EVENT_1);
        uint64_t ts = crd(q, EVENT_0) | (uint64_t)crd(q, EVENT_3) << 32;

        cwr(q, EVENT_POP, 1);
        if (n < max) {
            ev[n].type = e1 >> 20 & 0xf;
            ev[n].port = e1 >> 24 & 0x1f;
            ev[n].ts = ts;
        }
        n++;
        g_assert_cmpint(n, <, 64);
    }
    return n;
}

/* The time stamp now, by a TS_PUSH event (the FIFO empty before). */
static uint64_t now(QTestState *q)
{
    Ev e;

    cwr(q, TS_PUSH, 1);
    g_assert_cmpint(pop_all(q, &e, 1), ==, 1);
    g_assert_cmpuint(e.type, ==, EV_PUSH);
    return e.ts;
}

static void step(QTestState *q, unsigned tns, uint64_t ticks)
{
    if (ticks) {
        qtest_clock_step(q, ticks * tns);
    }
}

/*
 * The machine with the CPSW9G CPTS counting in 64-bit mode, ADD_VAL 0
 * (one count per CPTS_RFT_CLK, as CPTS_COMP needs: 12.2.2.3.7.9), and
 * @tns the RCLK period in ns, measured over 1 ms.
 */
static QTestState *cpts_start_at(uint64_t base, unsigned *tns)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    cpts_base = base;
    cwr(q, CONTROL, BASE_CTL);
    t1 = now(q);
    qtest_clock_step(q, 1000000);
    t2 = now(q);
    g_assert_cmpuint(t2 - t1, >, 0);
    *tns = 1000000 / (t2 - t1);
    g_assert_cmpuint((uint64_t)*tns * (t2 - t1), ==, 1000000);
    return q;
}

static QTestState *cpts_start(unsigned *tns)
{
    return cpts_start_at(CPTS, tns);
}

static void route(QTestState *q, uint64_t router, int out, int in)
{
    qtest_writel(q, router + MUXCNTL(out), MUX_EN | in);
}

/* @n HW push events of input @hw, in order; their time stamps in @ts. */
static void get_hw(QTestState *q, unsigned hw, int n, uint64_t *ts)
{
    Ev ev[64];
    int k = pop_all(q, ev, 64);

    g_assert_cmpint(k, ==, n);
    for (int i = 0; i < n; i++) {
        g_assert_cmpuint(ev[i].type, ==, EV_HW);
        g_assert_cmpuint(ev[i].port, ==, hw);
        ts[i] = ev[i].ts;
    }
}

/* All HW push events (input @hw only), at most @max; their number. */
static int hw_events(QTestState *q, unsigned hw, uint64_t *ts, int max)
{
    Ev ev[64];
    int k = pop_all(q, ev, 64);

    g_assert_cmpint(k, <=, max);
    for (int i = 0; i < k; i++) {
        g_assert_cmpuint(ev[i].type, ==, EV_HW);
        g_assert_cmpuint(ev[i].port, ==, hw);
        ts[i] = ev[i].ts;
    }
    return k;
}

/*
 * CPTS_GENFn (12.2.2.3.7.11, .11.1, .11.2) through TIMESYNC_INTRTR0
 * into the CPSW9G CPTS's own HW1/HW2 push inputs (12.2.2.3.7.13.4: a HW
 * push event on the rising edge, PORT_NUMBER the input): a cycle of
 * LENGTH RCLK from the 64-bit compare, repeating; no events of its own;
 * the nudge changes one cycle; PPM adds (PPM_DIR 0) or removes (1) one
 * RCLK per PPM count; LENGTH 0 stops it; POLARITY_INV inverts it.
 *
 * HW-VERIFY(cpts): the CPSW9G's GENFn output polarity is set by its GENFn_CONTROL POLARITY_INV (bit 1) alone, the first part of each cycle high with it 0 whatever CPTS_CONTROL TS_COMP_POLARITY holds, and its nudge register is GENFn_NUDGE (3D0F8h + 20h n), not TS_COMP_NUDGE; TI: 12.2.2.3.7.11 says "the first cycle after comparison is active high when the CPSW_CPTS_CONTROL_REG[2] TS_COMP_POLARITY bit is low" and 12.2.2.3.7.11.1 nudges GENFn through CPSW_CPTS_TS_COMP_NUDGE_REG, while sheet 71 gives each GENFn its own POLARITY_INV and NUDGE register and 11.1.2.8 names TS_GENFn_POLARITY; check: on the EVM, CPSW0 CPTS 0x0C03D000 CONTROL 0x04 = 0x125 (HW1 push on), TIMESYNC_INTRTR0 MUXCNTL_26 (0x00A4006C) = 0x1000E, GENF0 COMP 0x0C03D0E0/E4 = a count 1 s ahead, LENGTH 0x0C03D0EC = 250000: the HW1 events (EVENT_1 type 3, port 1) fall on the compare value plus multiples of LENGTH with CONTROL bit 2 = 1 (the reset); repeat with CONTROL bit 2 = 0: events still on those counts mean TS_COMP_POLARITY has no part in GENF
 */
static void test_cpts_genf(void)
{
    unsigned tns;
    QTestState *q = cpts_start(&tns);
    const uint32_t len = 1000;
    uint64_t t0, ts[16], sum;
    int nudged, n;

    route(q, TIMESYNC, TS_OUT_HW(1), TS_IN_GENF(0));
    route(q, TIMESYNC, TS_OUT_HW(2), TS_IN_GENF(1));
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1) | CTL_HW_EN(2));

    /* the upper word first, LENGTH last (12.2.2.3.7.11) */
    t0 = now(q) + 2 * len;
    cwr(q, GENF(0, G_COMP_HI), t0 >> 32);
    cwr(q, GENF(0, G_COMP_LO), t0);
    cwr(q, GENF(0, G_LENGTH), len);
    step(q, tns, 2 * len - 1);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);    /* not yet compared */
    step(q, tns, 5 * len + len / 2 + 1);
    get_hw(q, 1, 6, ts);
    /* first rising edge at the compare value (a few RCLK of latency) */
    g_assert_cmpuint(ts[0], >=, t0);
    g_assert_cmpuint(ts[0], <=, t0 + 16);
    for (int i = 1; i < 6; i++) {
        g_assert_cmpuint(ts[i] - ts[i - 1], ==, len);
    }

    /* nudge +5: one cycle of LENGTH + 5, the register cleared after */
    cwr(q, GENF(0, G_NUDGE), 5);
    g_assert_cmphex(crd(q, GENF(0, G_NUDGE)), ==, 5);
    ts[0] = ts[5];
    step(q, tns, 3 * len);
    get_hw(q, 1, 3, ts + 1);
    sum = 0, nudged = 0;
    for (int i = 1; i <= 3; i++) {
        uint64_t d = ts[i] - ts[i - 1];

        g_assert_true(d == len || d == len + 5);
        nudged += d == len + 5;
        sum += d;
    }
    g_assert_cmpint(nudged, ==, 1);
    g_assert_cmpuint(sum, ==, 3 * len + 5);
    g_assert_cmphex(crd(q, GENF(0, G_NUDGE)), ==, 0);
    /* nudge FBh (-5) */
    cwr(q, GENF(0, G_NUDGE), 0xfb);
    ts[0] = ts[3];
    step(q, tns, 3 * len);
    get_hw(q, 1, 3, ts + 1);
    g_assert_cmpuint(ts[3] - ts[0], ==, 3 * len - 5);
    g_assert_cmphex(crd(q, GENF(0, G_NUDGE)), ==, 0);

    /*
     * PPM 100 (12.2.2.3.7.11.2, one RCLK per 100): PPM_DIR 0 adds, a
     * lower frequency; 1 removes. The cycles after two of settling: 1010
     * (990) RCLK each, or up to one more (less) where the PPM count runs
     * over the adjusted cycle.
     */
    cwr(q, GENF(0, G_PPM_LO), 100);
    step(q, tns, 2 * len + 20);
    pop_all(q, NULL, 0);
    step(q, tns, 10 * len);
    n = hw_events(q, 1, ts, 16);
    g_assert_cmpint(n, >=, 8);
    g_assert_cmpuint(ts[n - 1] - ts[0], >=, (n - 1) * (len + len / 100));
    g_assert_cmpuint(ts[n - 1] - ts[0], <=, (n - 1) * (len + len / 100) + 2);
    cwr(q, GENF(0, G_CONTROL), G_PPM_DIR);
    step(q, tns, 2 * len + 20);
    pop_all(q, NULL, 0);
    step(q, tns, 10 * len);
    n = hw_events(q, 1, ts, 16);
    g_assert_cmpint(n, >=, 8);
    g_assert_cmpuint(ts[n - 1] - ts[0], <=, (n - 1) * (len - len / 100));
    g_assert_cmpuint(ts[n - 1] - ts[0], >=, (n - 1) * (len - len / 100) - 2);
    cwr(q, GENF(0, G_PPM_LO), 0);
    cwr(q, GENF(0, G_CONTROL), 0);

    /* LENGTH 0 stops the generator: no more edges */
    cwr(q, GENF(0, G_LENGTH), 0);
    pop_all(q, NULL, 0);
    step(q, tns, 5 * len);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);

    /*
     * GENF1 on HW2, inverted: the rising edges come where the
     * non-inverted output falls, at half a cycle (the model's duty
     * cycle: HW-VERIFY(cpts) in hw/timer/ti-k3-cpts.c). HW2 push is off
     * while the polarity is set, so the idle level's change is not seen.
     */
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1));
    cwr(q, GENF(1, G_CONTROL), G_POL_INV);
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1) | CTL_HW_EN(2));
    t0 = now(q) + 2 * len;
    cwr(q, GENF(1, G_COMP_HI), t0 >> 32);
    cwr(q, GENF(1, G_COMP_LO), t0);
    cwr(q, GENF(1, G_LENGTH), len);
    step(q, tns, 2 * len + 3 * len + len / 4);
    get_hw(q, 2, 3, ts);
    g_assert_cmpuint(ts[0], >=, t0 + len / 2 - 1);
    g_assert_cmpuint(ts[0], <=, t0 + len / 2 + 16);
    g_assert_cmpuint(ts[1] - ts[0], ==, len);
    g_assert_cmpuint(ts[2] - ts[1], ==, len);
    cwr(q, GENF(1, G_LENGTH), 0);
    qtest_quit(q);
}

/*
 * CPTS_SYNC (12.2.2.3.7.10) through TIMESYNC_INTRTR0 IN_37 into
 * HW1: counter bit 16 + TS_SYNC_SEL (one of bits 17-31), disabled at 0;
 * no rising edge when the bit is 1 as TS_SYNC_SEL is written, the first
 * on its next transition to 1 (two RCLK late: up to 8 counts accepted);
 * zero written before another value; no events of its own.
 */
static void test_cpts_sync(void)
{
    unsigned tns;
    QTestState *q = cpts_start(&tns);
    uint64_t ts[4];

    route(q, TIMESYNC, TS_OUT_HW(1), TS_IN_SYNC);
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1));
    step(q, tns, 0x80000);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);    /* TS_SYNC_SEL 0 */

    /* bit 17 is 1 at the write: no edge then, the first at 60000h */
    cwr(q, TS_LOAD_HIGH, 0);
    cwr(q, TS_LOAD_VAL, 0x30000);
    cwr(q, TS_LOAD_EN, 1);
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1) | CTL_SYNC_SEL(1));
    step(q, tns, 0x2ffff);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);
    step(q, tns, 0x8000 + 0x80000);
    get_hw(q, 1, 3, ts);
    for (int i = 0; i < 3; i++) {
        g_assert_cmpuint(ts[i] - (0x60000 + 0x40000 * i), <=, 8);
    }

    /* 0 first, then 2: bit 18, a rising edge every 80000h counts */
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1));
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1) | CTL_SYNC_SEL(2));
    pop_all(q, NULL, 0);
    step(q, tns, 0x100000 + 0x1000);
    get_hw(q, 1, 2, ts);
    g_assert_cmpuint((ts[0] & 0x7ffff) - 0x40000, <=, 8);
    g_assert_cmpuint(ts[1] - ts[0], ==, 0x80000);

    /* no events of its own: with HW1 push off the FIFO stays empty */
    cwr(q, CONTROL, BASE_CTL | CTL_SYNC_SEL(2));
    step(q, tns, 0x100000);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/* Step one RCLK at a time until CMPEVENT output 0 is @level; the count. */
static unsigned until(QTestState *q, unsigned tns, bool level, unsigned max)
{
    for (unsigned i = 1; i <= max; i++) {
        step(q, tns, 1);
        if (qtest_get_irq(q, 0) == level) {
            return i;
        }
    }
    g_assert_not_reached();
    return 0;
}

static void comp_arm(QTestState *q, uint64_t t)
{
    cwr(q, TS_COMP_HIGH, t >> 32);
    cwr(q, TS_COMP_VAL, t);
}

/*
 * CPTS_COMP (12.2.2.3.7.9.1-.4) through CMPEVENT_INTRTR0 IN_9 to its
 * output 0: non-toggle, asserted for TS_COMP_LEN RCLK when the 64-bit
 * time stamp compares (the rising edge three RCLK after: 1-4 RCLK on
 * accepted), a compare event (type 6) and EVNT_PEND; TS_COMP_POLARITY 0
 * asserts low; toggle mode (TS_COMP_TOG set before TS_COMP_VAL) toggles
 * every TS_COMP_LEN RCLK with no events, and TS_COMP_NUDGE (two's
 * complement) changes a single high or low time and reads 0 after.
 * The same for NAVSS0_CPTS_0 (main_cpts, TRM 11.1.2.6.1/.2, its COMP on
 * CMPEVENT_INTRTR0 IN_8): the same CPTS (TRM 11.1).
 */
typedef struct CompCase {
    uint64_t base;
    int in;
} CompCase;

static const CompCase comp_9g = { CPTS, CE_IN_COMP };
static const CompCase comp_main = { MAIN_CPTS, CE_IN_MAIN_COMP };

static void test_cpts_comp(gconstpointer data)
{
    const CompCase *c = data;
    unsigned tns, r, h1, h2;
    QTestState *q = cpts_start_at(c->base, &tns);
    const uint32_t len = 100;
    uint64_t t0;
    Ev ev[4];

    qtest_irq_intercept_out(q, CMPEVENT_PATH);
    route(q, CMPEVENT, 0, c->in);
    cwr(q, INT_ENABLE, 1);
    g_assert_false(qtest_get_irq(q, 0));

    /* non-toggle, TS_COMP_POLARITY 1 (its reset): high while asserted */
    t0 = now(q) + 1000;
    cwr(q, TS_COMP_LEN, len);
    comp_arm(q, t0);
    step(q, tns, 999);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(crd(q, INTSTAT_MASKED), ==, 0);
    r = until(q, tns, true, 8);
    g_assert_cmpuint(r, >=, 1);
    g_assert_cmpuint(r, <=, 4);
    g_assert_cmpuint(until(q, tns, false, 2 * len), ==, len);
    g_assert_cmphex(crd(q, INTSTAT_MASKED), ==, 1);
    g_assert_cmpint(pop_all(q, ev, 4), ==, 1);
    g_assert_cmpuint(ev[0].type, ==, EV_COMP);
    g_assert_cmpuint(ev[0].ts - t0, <=, 4);
    step(q, tns, 3 * len);
    g_assert_false(qtest_get_irq(q, 0));

    /* TS_COMP_POLARITY 0: idle high, low while asserted */
    cwr(q, CONTROL, CTL_EN | CTL_MODE64);
    g_assert_true(qtest_get_irq(q, 0));
    t0 = now(q) + 1000;
    comp_arm(q, t0);
    step(q, tns, 999);
    g_assert_true(qtest_get_irq(q, 0));
    r = until(q, tns, false, 8);
    g_assert_cmpuint(r, <=, 4);
    g_assert_cmpuint(until(q, tns, true, 2 * len), ==, len);
    g_assert_cmpint(pop_all(q, ev, 4), ==, 1);
    g_assert_cmpuint(ev[0].type, ==, EV_COMP);

    /* toggle mode, polarity 1: asserted LEN, then toggling every LEN */
    cwr(q, CONTROL, BASE_CTL | CTL_COMP_TOG);
    g_assert_false(qtest_get_irq(q, 0));
    t0 = now(q) + 1000;
    comp_arm(q, t0);
    step(q, tns, 999);
    g_assert_false(qtest_get_irq(q, 0));
    r = until(q, tns, true, 8);
    g_assert_cmpuint(r, <=, 4);
    g_assert_cmpuint(until(q, tns, false, 2 * len), ==, len);
    g_assert_cmpuint(until(q, tns, true, 2 * len), ==, len);
    g_assert_cmpuint(until(q, tns, false, 2 * len), ==, len);
    /* no compare events, no EVNT_PEND in toggle mode */
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);
    /* nudge +10 at the start of a low time: one of the next two +10 */
    cwr(q, TS_COMP_NUDGE, 10);
    h1 = until(q, tns, true, 2 * len);
    h2 = until(q, tns, false, 2 * len);
    g_assert_true((h1 == len + 10 && h2 == len) ||
                  (h1 == len && h2 == len + 10));
    g_assert_cmphex(crd(q, TS_COMP_NUDGE), ==, 0);
    h1 = until(q, tns, true, 2 * len);
    g_assert_cmpuint(h1, ==, len);
    /* FFh: one RCLK less */
    cwr(q, TS_COMP_NUDGE, 0xff);
    h1 = until(q, tns, false, 2 * len);
    h2 = until(q, tns, true, 2 * len);
    g_assert_true((h1 == len - 1 && h2 == len) ||
                  (h1 == len && h2 == len - 1));
    g_assert_cmphex(crd(q, TS_COMP_NUDGE), ==, 0);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/*
 * NAVSS0_CPTS_0 (main_cpts, sheet 165, TRM 11.1.2.8)
 * GENFn through TIMESYNC_INTRTR0 (GENF0 IN_4, GENF1 IN_5) into its own
 * HW1 / HW2 push (OUT_0 / OUT_1): LENGTH 0 stops the generator; with
 * CONTROL TS_GENF_CLR_EN clear the output holds its level (stopped
 * while high, a restart's compare gives no rising edge, the first comes
 * a cycle later), with it set the output goes inactive (low; high with
 * POLARITY_INV, a rising edge at the stop). POLARITY_INV: the rising
 * edges at half a cycle. The level kept and the half-cycle duty are the
 * model's readings (HW-VERIFY(cpts) in hw/timer/ti-k3-cpts.c).
 */
static void test_main_cpts_genf(void)
{
    unsigned tns;
    QTestState *q = cpts_start_at(MAIN_CPTS, &tns);
    const uint32_t len = 1000;
    uint64_t t0, ts[4];

    route(q, TIMESYNC, MAIN_OUT_HW(1), MAIN_IN_GENF(0));
    route(q, TIMESYNC, MAIN_OUT_HW(2), MAIN_IN_GENF(1));
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1));

    /* GENF0 running: rising edges at the compare and every LENGTH */
    t0 = now(q) + 2 * len;
    cwr(q, GENF(0, G_COMP_HI), t0 >> 32);
    cwr(q, GENF(0, G_COMP_LO), t0);
    cwr(q, GENF(0, G_LENGTH), len);
    step(q, tns, 2 * len + 2 * len + len / 4);
    get_hw(q, 1, 3, ts);
    g_assert_cmpuint(ts[0], >=, t0);
    g_assert_cmpuint(ts[0], <=, t0 + 16);
    g_assert_cmpuint(ts[1] - ts[0], ==, len);
    g_assert_cmpuint(ts[2] - ts[1], ==, len);

    /* stopped a quarter into a high time, TS_GENF_CLR_EN clear: held */
    cwr(q, GENF(0, G_LENGTH), 0);
    step(q, tns, 2 * len);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);
    t0 = now(q) + 2 * len;
    cwr(q, GENF(0, G_COMP_HI), t0 >> 32);
    cwr(q, GENF(0, G_COMP_LO), t0);
    cwr(q, GENF(0, G_LENGTH), len);
    step(q, tns, 2 * len + len + len / 4);
    get_hw(q, 1, 1, ts);
    g_assert_cmpuint(ts[0], >=, t0 + len);
    g_assert_cmpuint(ts[0], <=, t0 + len + 16);

    /* TS_GENF_CLR_EN set: stopped while high, the output goes low */
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1) | CTL_GENF_CLR_EN);
    cwr(q, GENF(0, G_LENGTH), 0);
    t0 = now(q) + 2 * len;
    cwr(q, GENF(0, G_COMP_HI), t0 >> 32);
    cwr(q, GENF(0, G_COMP_LO), t0);
    cwr(q, GENF(0, G_LENGTH), len);
    step(q, tns, 2 * len + len / 4);
    get_hw(q, 1, 1, ts);
    g_assert_cmpuint(ts[0], >=, t0);
    g_assert_cmpuint(ts[0], <=, t0 + 16);
    cwr(q, GENF(0, G_LENGTH), 0);

    /*
     * GENF1 with POLARITY_INV on HW2 (enabled after the polarity, so the
     * idle level's change is not seen): rising edges at half a cycle;
     * stopped in its active (low) half with TS_GENF_CLR_EN: inactive,
     * high, a rising edge at the stop.
     */
    cwr(q, GENF(1, G_CONTROL), G_POL_INV);
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1) | CTL_HW_EN(2) |
        CTL_GENF_CLR_EN);
    pop_all(q, NULL, 0);
    t0 = now(q) + 2 * len;
    cwr(q, GENF(1, G_COMP_HI), t0 >> 32);
    cwr(q, GENF(1, G_COMP_LO), t0);
    cwr(q, GENF(1, G_LENGTH), len);
    step(q, tns, 2 * len + 3 * len + len / 4);
    get_hw(q, 2, 3, ts);
    g_assert_cmpuint(ts[0], >=, t0 + len / 2 - 1);
    g_assert_cmpuint(ts[0], <=, t0 + len / 2 + 16);
    g_assert_cmpuint(ts[1] - ts[0], ==, len);
    g_assert_cmpuint(ts[2] - ts[1], ==, len);
    cwr(q, GENF(1, G_LENGTH), 0);
    get_hw(q, 2, 1, ts);
    g_assert_cmpuint(ts[0], >=, t0 + 3 * len + len / 4);
    g_assert_cmpuint(ts[0], <=, t0 + 3 * len + len / 4 + 16);
    qtest_quit(q);
}

static uint64_t gtc_cv(QTestState *q)
{
    uint32_t hi, lo;

    do {
        hi = qtest_readl(q, GTC_CNTCV_HI);
        lo = qtest_readl(q, GTC_CNTCV_LO);
    } while (hi != qtest_readl(q, GTC_CNTCV_HI));
    return (uint64_t)hi << 32 | lo;
}

/* The rising edges of count bit @s as the count goes from @a to @b. */
static int64_t bit_rises(uint64_t a, uint64_t b, unsigned s)
{
    uint64_t half = 1ull << s;

    return (int64_t)(((b + half) >> (s + 1)) - ((a + half) >> (s + 1)));
}

/*
 * The GTC push event (TRM 12.9.1.2.4: counter bit
 * EXPBIT_SEL, GTC_PUSHEVT, through a 64:1 mux) is TIMESYNC_INTRTR0 IN_1
 * (appendix), routed to OUT_0, NAVSS0_CPTS_0 HW1 (11.1.2.9.4: a HW push
 * event, PORT_NUMBER 1, per rising edge): one event per rising edge of
 * the selected GTC bit, evenly spaced; one bit higher, half as many;
 * none with the GTC stopped (CNTCR EN 0). Bits that hold a level for
 * less than 1 us are not modelled (hw/misc/ti-k3-gtc.c): the case uses
 * a bit of 20-40 us period.
 */
static void test_gtc_push(void)
{
    unsigned tns, s = 0;
    QTestState *q = cpts_start_at(MAIN_CPTS, &tns);
    uint64_t g0, g1, gper, ts[32];
    double want;
    int n;

    route(q, TIMESYNC, MAIN_OUT_HW(1), TS_IN_GTC);
    cwr(q, CONTROL, BASE_CTL | CTL_HW_EN(1));
    qtest_writel(q, GTC_CNTCR, 1);
    g0 = gtc_cv(q);
    qtest_clock_step(q, 20000);
    gper = gtc_cv(q) - g0;                      /* GTC ticks in 20 us */
    g_assert_cmpuint(gper, >=, 100);
    while ((2ull << s) < gper) {
        s++;                                    /* period 20-40 us */
    }
    for (int k = 0; k < 2; k++) {
        qtest_writel(q, GTC_PUSHEVT, s + k);
        pop_all(q, NULL, 0);
        g0 = gtc_cv(q);
        qtest_clock_step(q, 400000);
        g1 = gtc_cv(q);
        n = hw_events(q, 1, ts, 32);
        g_assert_cmpint(n, >=, bit_rises(g0, g1, s + k) - 1);
        g_assert_cmpint(n, <=, bit_rises(g0, g1, s + k) + 1);
        g_assert_cmpint(n, >=, k ? 4 : 9);
        /* CPTS counts per period: 2^(s+k+1) GTC ticks */
        want = (double)(2ull << (s + k)) * 20000.0 / gper / tns;
        for (int i = 1; i < n; i++) {
            double d = ts[i] - ts[i - 1];

            g_assert_cmpfloat(d, >=, want * 0.99 - 1);
            g_assert_cmpfloat(d, <=, want * 1.01 + 1);
            g_assert_cmpint(llabs((int64_t)(ts[i] - ts[i - 1]) -
                                  (int64_t)(ts[1] - ts[0])), <=, 1);
        }
    }

    /* the GTC stopped: its bits hold, no push events */
    qtest_writel(q, GTC_CNTCR, 0);
    pop_all(q, NULL, 0);
    qtest_clock_step(q, 400000);
    g_assert_cmphex(crd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/* ---- link status registers (sheet 71 SS region, PCSR) ---- */

#define QSGMII_STATUS       0x064
#define STATUS_XGMII_LINK   0x074
#define STATUS_SGMII_LINK   0x078
#define PCSR_RX_STATUS      0x210c
#define   RX_BLOCK_LOCK         (1u << 30)
#define SERDES1             0x05070000ULL
#define SERDES2             0x05020000ULL

static uint32_t c9rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, C9 + off);
}

static void set_link(QTestState *q, const char *name, bool up)
{
    QDict *r = qtest_qmp(q, "{'execute': 'set_link', 'arguments': "
                         "{'name': %s, 'up': %i}}", name, up);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * The SerDes lanes up as TI's sequence leaves them (Linux phy-j721e-wiz.c:
 * WIZ LANECTL0-3 P_ENABLE, then SERDES_RST PHY_RESET_N), so that the
 * cases hold whether or not a status waits for the lane.
 */
static void serdes_up(QTestState *q, uint64_t serdes)
{
    for (int l = 0; l < 4; l++) {
        qtest_writel(q, serdes + 0x480 + 0x40 * l, 1u << 31);
    }
    qtest_writel(q, serdes + 0x40c, 1u << 31);
}

/*
 * QSGMII_STATUS Q0/Q1_RX_SYNC ("QSGMII0/1 RX Sync Detected"),
 * STATUS_XGMII_LINK / STATUS_SGMII_LINK ("Port 1/2 XGMII / SGMII Link
 * Indicator") and PCSR_RX_STATUS RX_BLOCK_LOCK ("PCSR Receive Block
 * Lock") on a board with port 1 USXGMII (a 2.5G PHY), port 2 2500BASE-X
 * (an MVQ324x PHY: SGMII at 2.5G, 12.2.2.1.1), port 3 QSGMII and
 * the EVM's ports 5-8 QSGMII. Which ports each QSGMII interface carries
 * (Q0 ports 1-4, Q1 ports 5-8) and that the PCS block lock follows the
 * link are the model's readings (HW-VERIFY(cpsw) in hw/net/ti-k3-cpsw.c).
 */
static void test_link_status(void)
{
    g_autoptr(GString) a = g_string_new("-machine j784s4-evm,"
        "cpsw9g-port1-phy=c45-multigig,cpsw9g-port1-phy-addr=1,"
        "cpsw9g-port1-mode=usxgmii,"
        "cpsw9g-port2-phy=mvq324x,cpsw9g-port2-phy-addr=2,"
        "cpsw9g-port2-speed=2500,cpsw9g-port2-master=on,"
        "cpsw9g-port2-mode=2500base-x,"
        "cpsw9g-port3-phy=none,cpsw9g-port3-mode=qsgmii"
        " -nic user,id=mcunet -nic user,id=mainnet");
    QTestState *q;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(a, " -nic user,id=c9p%d", n);
    }
    q = qtest_init(a->str);
    serdes_up(q, SERDES1);
    serdes_up(q, SERDES2);

    g_assert_cmphex(c9rd(q, QSGMII_STATUS), ==, 3);
    g_assert_cmphex(c9rd(q, STATUS_XGMII_LINK), ==, 1);
    g_assert_cmphex(c9rd(q, STATUS_SGMII_LINK), ==, 2);
    g_assert_cmphex(c9rd(q, PCSR_RX_STATUS) & RX_BLOCK_LOCK, ==,
                    RX_BLOCK_LOCK);
    /* read-only: writes change nothing */
    qtest_writel(q, C9 + STATUS_XGMII_LINK, 0);
    qtest_writel(q, C9 + STATUS_SGMII_LINK, 0);
    qtest_writel(q, C9 + QSGMII_STATUS, 0);
    g_assert_cmphex(c9rd(q, QSGMII_STATUS), ==, 3);
    g_assert_cmphex(c9rd(q, STATUS_XGMII_LINK), ==, 1);
    g_assert_cmphex(c9rd(q, STATUS_SGMII_LINK), ==, 2);

    /* the USXGMII port's link down: no XGMII link, no block lock */
    set_link(q, "c9p1", false);
    g_assert_cmphex(c9rd(q, STATUS_XGMII_LINK), ==, 0);
    g_assert_cmphex(c9rd(q, PCSR_RX_STATUS) & RX_BLOCK_LOCK, ==, 0);
    g_assert_cmphex(c9rd(q, STATUS_SGMII_LINK), ==, 2);
    set_link(q, "c9p1", true);
    g_assert_cmphex(c9rd(q, STATUS_XGMII_LINK), ==, 1);
    g_assert_cmphex(c9rd(q, PCSR_RX_STATUS) & RX_BLOCK_LOCK, ==,
                    RX_BLOCK_LOCK);
    /* the 2500BASE-X port's link down */
    set_link(q, "c9p2", false);
    g_assert_cmphex(c9rd(q, STATUS_SGMII_LINK), ==, 0);
    g_assert_cmphex(c9rd(q, STATUS_XGMII_LINK), ==, 1);
    set_link(q, "c9p2", true);
    g_assert_cmphex(c9rd(q, STATUS_SGMII_LINK), ==, 2);
    qtest_quit(q);
}

/* ---- host port receive (CPPI egress) through the main UDMA ---- */

#define NSLOT           10              /* -nic: MCU, CPSW1, 9G ports 1-8 */
#define SLOT_9G(p)      (1 + (p))

#define NU              (C9 + 0x20000)
#define NU_CONTROL      0x004
#define   NU_CTL_P0_ENABLE  (1u << 2)
#define   NU_CTL_P0_RX_PAD  (1u << 14)
#define NU_STAT_PORT_EN 0x014
#define P0_FLOW_ID_OFFSET (C9 + 0x21008)
#define PN_MAC_CONTROL(n) (C9 + 0x22000 + 0x1000 * ((n) - 1) + 0x330)
#define   MAC_UP            ((1u << 0) | (1u << 5) | (1u << 7))
#define ALE             (C9 + 0x3e000)
#define ALE_CONTROL     0x008
#define   ALE_ENABLE        (1u << 31)
#define   ALE_CLEAR_TABLE   (1u << 30)
#define   ALE_EN_OUI_DENY   (1u << 5)
#define   ALE_BYPASS        (1u << 4)
#define ALE_TBLCTL      0x020
#define   TBLCTL_WRITE      (1u << 31)
#define ALE_TBLW2       0x034
#define ALE_TBLW1       0x038
#define ALE_TBLW0       0x03c
#define ALE_PORTCTL(p)  (0x040 + 4 * (p))
#define   PORTSTATE_FORWARD 3

#define UDMAP_RCHAN     0x30c00000ULL
#define UDMAP_RFLOW     0x30d00000ULL
#define UDMAP_RCHANRT   0x34000000ULL
#define RA_CFG          0x31080000ULL
#define RA_RT           0x3c000000ULL
#define RCHAN(c)        (UDMAP_RCHAN + 0x100 * (c))
#define RFLOW(f)        (UDMAP_RFLOW + 0x40 * (f))
#define RCHANRT(c)      (UDMAP_RCHANRT + 0x1000 * (c))
#define RING_CFG(r)     (RA_CFG + 0x100 * (r))
#define RING_RT(r)      (RA_RT + 0x1000 * (r))
#define U_CFG           0x00
#define   CFG_PKT_BURST64   ((2u << 16) | (1u << 10))
#define U_CQ            0x14
#define U_RFLOW_RNG     0xf0
#define RT_CTL          0x000
#define   RT_EN             (1u << 31)
#define RT_PEER8        0x220
#define RFA             0x00
#define   RFA_PSINFO        (1u << 29)
#define RFB             0x04
#define RFC             0x08
#define RFD             0x0c
#define RFE             0x10
#define RING_BA_LO      0x40
#define RING_BA_HI      0x44
#define RING_SIZE       0x48
#define   RSIZE_ELSIZE8     (1u << 24)
#define RT_DB           0x10
#define RT_OCC          0x18

/* host 12's resources (rm-cfg.yaml): rx channel 4, flows 82-97, rings */
#define RXCH            4
#define FLOW0           82
#define NFLOW           16
#define R_FDQ           901
#define R_RX            902
#define RING_N          16
#define NDESC           16
#define MEM             0x90000000ULL
#define RMEM(r)         (MEM + 0x1000 * ((r) == R_FDQ ? 2 : 3))
#define RXDESC(i)       (MEM + 0x20000 + 0x100 * (i))
#define RXBUF(i)        (MEM + 0x200000 + 0x800 * (i))
#define RXBUFLEN        2048
#define PD_TYPE_HOST    (1u << 30)

/* PSI-L threads (TRM Table 10-141; UDMA rx channel n: 1000h + n) */
#define CPSW9G_THREAD   0x4a00
#define UDMA_THREAD(c)  (0x1000 + (c))
#define DST(t)          ((t) | 0x8000)

/* TISCI on NAVSS0_SEC_PROXY_0, host 12 (threads 13 out, 11 in) */
#define SP_DATA         0x32c00000ULL
#define SP_RT           0x32400000ULL
#define SP_TX           13
#define SP_RX           11
#define TISCI_HOST      12
#define MSG_RM_PSIL_PAIR 0x1280
#define DEV_NAVSS0      280

typedef struct Host {
    QTestState *q;
    int fd[NSLOT];
    unsigned rxi;
} Host;

static void run(Host *h, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_clock_step(h->q, 100000);
    }
}

static bool tisci(Host *h, uint16_t type, const uint32_t *pl, int nw)
{
    static uint8_t seq = 0x40;
    uint32_t m[15] = { 0 };

    seq++;
    m[0] = type | (TISCI_HOST << 16) | ((uint32_t)seq << 24);
    m[1] = 1u << 1;                             /* flags: AOP */
    for (int i = 0; i < nw; i++) {
        m[2 + i] = pl[i];
    }
    for (int i = 0; i < 15; i++) {
        qtest_writel(h->q, SP_DATA + 0x1000 * SP_TX + 4 + 4 * i, m[i]);
    }
    for (int i = 0; i < 50; i++) {
        if (qtest_readl(h->q, SP_RT + 0x1000 * SP_RX) & 0xff) {
            uint32_t r0 = qtest_readl(h->q, SP_DATA + 0x1000 * SP_RX + 4);
            uint32_t r1 = qtest_readl(h->q, SP_DATA + 0x1000 * SP_RX + 8);

            for (int k = 2; k < 15; k++) {
                qtest_readl(h->q, SP_DATA + 0x1000 * SP_RX + 4 + 4 * k);
            }
            return (r0 >> 24) == seq && (r1 & (1u << 1));
        }
        qtest_clock_step(h->q, 100000);
    }
    return false;
}

static void ring_setup(Host *h, int r)
{
    qtest_memset(h->q, RMEM(r), 0, 8 * RING_N);
    qtest_writel(h->q, RING_CFG(r) + RING_BA_LO, (uint32_t)RMEM(r));
    qtest_writel(h->q, RING_CFG(r) + RING_BA_HI, (uint32_t)(RMEM(r) >> 32));
    qtest_writel(h->q, RING_CFG(r) + RING_SIZE, RSIZE_ELSIZE8 | RING_N);
}

/*
 * The machine with socket netdevs on CPSW9G ports 1 and 2, CPSW9G set up
 * for host traffic (12.2.2.4.1: port 0 enabled, MACs up, ALE cleared and
 * enabled, ports forwarding) and a host receive path: free descriptors
 * on R_FDQ, received packets on R_RX, flows FLOW0.. (P0_FLOW_ID_OFFSET),
 * the CPSW9G source thread paired to rx channel RXCH by TISCI.
 */
static void host_start(Host *h)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        ",cpsw9g-port1-phy=dp83867,cpsw9g-port1-phy-addr=0"
        ",cpsw9g-port2-phy=dp83867,cpsw9g-port2-phy-addr=1"
        " -m 4G -nodefaults");
    uint32_t pl[3] = { DEV_NAVSS0, CPSW9G_THREAD, DST(UDMA_THREAD(RXCH)) };
    int sv[2];
    QTestState *q;

    memset(h, 0, sizeof(*h));
    for (int i = 0; i < NSLOT; i++) {
        h->fd[i] = -1;
        if (i == SLOT_9G(1) || i == SLOT_9G(2)) {
            g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
            h->fd[i] = sv[0];
            g_string_append_printf(cmd, " -nic socket,id=nic%d,fd=%d", i,
                                   sv[1]);
        } else {
            g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d",
                                   i, 60 + i);
        }
    }
    h->q = q = qtest_init(cmd->str);

    qtest_writel(q, NU + NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD);
    qtest_writel(q, NU + NU_STAT_PORT_EN, 0x1ff);
    qtest_writel(q, PN_MAC_CONTROL(1), MAC_UP);
    qtest_writel(q, PN_MAC_CONTROL(2), MAC_UP);
    qtest_writel(q, ALE + ALE_CONTROL, ALE_CLEAR_TABLE);
    for (int i = 0; i < 100 &&
         (qtest_readl(q, ALE + ALE_CONTROL) & ALE_CLEAR_TABLE); i++) {
        qtest_clock_step(q, 10000);
    }
    qtest_writel(q, ALE + ALE_CONTROL, ALE_ENABLE);
    for (int p = 0; p <= 2; p++) {
        qtest_writel(q, ALE + ALE_PORTCTL(p), PORTSTATE_FORWARD);
    }

    ring_setup(h, R_FDQ);
    ring_setup(h, R_RX);
    for (int f = FLOW0 - 1; f < FLOW0 + NFLOW; f++) {
        int fl = f < FLOW0 ? RXCH : f;

        qtest_writel(q, RFLOW(fl) + RFA, RFA_PSINFO | R_RX);
        qtest_writel(q, RFLOW(fl) + RFB, 0);
        qtest_writel(q, RFLOW(fl) + RFC, (4u << 24) | (2u << 16));
        qtest_writel(q, RFLOW(fl) + RFD, (R_FDQ << 16) | R_FDQ);
        qtest_writel(q, RFLOW(fl) + RFE, (R_FDQ << 16) | R_FDQ);
    }
    for (int i = 0; i < NDESC; i++) {
        uint64_t d = RXDESC(i);

        qtest_memset(q, d, 0, 0x100);
        qtest_writel(q, d + 0, PD_TYPE_HOST);
        qtest_writel(q, d + 8, R_FDQ);
        qtest_writel(q, d + 36, RXBUFLEN);
        qtest_writel(q, d + 40, (uint32_t)RXBUF(i));
        qtest_writel(q, d + 44, (uint32_t)(RXBUF(i) >> 32));
        qtest_writeq(q, RMEM(R_FDQ) + 8 * i, d);
    }
    qtest_writel(q, RING_RT(R_FDQ) + RT_DB, NDESC);
    qtest_writel(q, RCHAN(RXCH) + U_CFG, CFG_PKT_BURST64 | 16);
    qtest_writel(q, RCHAN(RXCH) + U_CQ, R_RX);
    qtest_writel(q, RCHAN(RXCH) + U_RFLOW_RNG, (NFLOW << 16) | FLOW0);
    g_assert_true(tisci(h, MSG_RM_PSIL_PAIR, pl, 3));
    qtest_writel(q, RCHANRT(RXCH) + RT_PEER8, 1u << 31);
    qtest_writel(q, RCHANRT(RXCH) + RT_CTL, RT_EN);
    qtest_writel(q, P0_FLOW_ID_OFFSET, FLOW0);
    qtest_clock_step(q, 10000000);
}

static void host_end(Host *h)
{
    qtest_quit(h->q);
    for (int i = 0; i < NSLOT; i++) {
        if (h->fd[i] >= 0) {
            close(h->fd[i]);
        }
    }
}

static void sock_send(Host *h, int slot, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd[slot], &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd[slot], f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

/* A frame the machine sent on @slot: its source address in @sa. */
static bool sock_recv(Host *h, int slot, uint8_t *sa)
{
    uint8_t buf[2048];
    uint32_t be;

    for (int i = 0; i < 30; i++) {
        if (recv(h->fd[slot], &be, 4, MSG_DONTWAIT) == 4) {
            uint32_t len = be32_to_cpu(be);

            g_assert_cmpuint(len, <=, sizeof(buf));
            g_assert_cmpint(recv(h->fd[slot], buf, len, MSG_WAITALL), ==,
                            len);
            memcpy(sa, buf + 6, 6);
            return true;
        }
        qtest_clock_step(h->q, 100000);
    }
    return false;
}

/* A packet the host received (R_RX): its source address in @sa. */
static bool host_recv(Host *h, uint8_t *sa)
{
    uint64_t d, b;

    for (int i = 0; i < 30 &&
         !(qtest_readl(h->q, RING_RT(R_RX) + RT_OCC) & 0x1fffff); i++) {
        qtest_clock_step(h->q, 100000);
    }
    if (!(qtest_readl(h->q, RING_RT(R_RX) + RT_OCC) & 0x1fffff)) {
        return false;
    }
    d = qtest_readq(h->q, RMEM(R_RX) + 8 * (h->rxi++ % RING_N)) &
        0xffffffffffffULL;
    qtest_writel(h->q, RING_RT(R_RX) + RT_DB, 0xff);
    b = qtest_readl(h->q, d + 24) |
        ((uint64_t)(qtest_readl(h->q, d + 28) & 0xffff) << 32);
    qtest_memread(h->q, b + 6, sa, 6);
    return true;
}

static void ale_write(Host *h, int idx, uint32_t w0, uint32_t w1, uint32_t w2)
{
    qtest_writel(h->q, ALE + ALE_TBLW0, w0);
    qtest_writel(h->q, ALE + ALE_TBLW1, w1);
    qtest_writel(h->q, ALE + ALE_TBLW2, w2);
    qtest_writel(h->q, ALE + ALE_TBLCTL, TBLCTL_WRITE | idx);
}

/*
 * Send a frame to @da from @sa into port 1; whether the host and port 2
 * got it (by its source address).
 */
static void oui_send(Host *h, const uint8_t *da, const uint8_t *sa,
                     bool to_host, bool to_p2)
{
    uint8_t f[64] = { 0 }, got[6];

    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    stw_be_p(f + 12, 0x88b5);                   /* local experimental */
    sock_send(h, SLOT_9G(1), f, sizeof(f));
    if (to_host) {
        g_assert_true(host_recv(h, got));
        g_assert_cmpmem(got, 6, sa, 6);
    } else {
        g_assert_false(host_recv(h, got));
    }
    if (to_p2) {
        g_assert_true(sock_recv(h, SLOT_9G(2), got));
        g_assert_cmpmem(got, 6, sa, 6);
    } else {
        g_assert_false(sock_recv(h, SLOT_9G(2), got));
    }
}

/*
 * OUI deny / accept (12.2.2.3.6.1.3; egress process 12.2.2.3.6.1.17.3:
 * only the host port is cleared from the port mask). With
 * ENABLE_OUI_DENY 0 a source matching an OUI entry (Table 12-152:
 * UNICAST_TYPE 2, ENTRY_TYPE 1, UNICAST_OUI 47:24) does not reach the
 * host; with it 1 a source with no OUI entry does not, unless the
 * destination is a multicast entry with SUPER; in ALE bypass OUI is not
 * applied (12.2.2.3.6.1.2: Ethernet frames to the host only).
 */
static void test_oui(void)
{
    static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t mc[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x42 };
    static const uint8_t sa_in[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x01 };
    static const uint8_t sa_out[6] = { 0x06, 0x11, 0x22, 0x33, 0x44, 0x02 };
    const uint32_t oui = 0x021122;
    Host h;

    host_start(&h);
    /* no OUI entry, accept mode: the broadcast reaches host and port 2 */
    oui_send(&h, bc, sa_in, true, true);
    oui_send(&h, bc, sa_out, true, true);

    /* an OUI entry for 02-11-22: its sources no longer reach the host */
    ale_write(&h, 1000, (oui & 0xff) << 24,
              (2u << 30) | (1u << 28) | (oui >> 8), 0);
    oui_send(&h, bc, sa_in, false, true);
    oui_send(&h, bc, sa_out, true, true);

    /* ENABLE_OUI_DENY: only sources with an OUI entry reach the host */
    qtest_writel(h.q, ALE + ALE_CONTROL, ALE_ENABLE | ALE_EN_OUI_DENY);
    oui_send(&h, bc, sa_out, false, true);
    oui_send(&h, bc, sa_in, true, true);

    /* ... unless the destination is a multicast entry with SUPER */
    ale_write(&h, 1001, ldl_be_p(mc + 2),
              lduw_be_p(mc) | (1u << 28) | (3u << 30), 2 | (0x7u << 2));
    oui_send(&h, mc, sa_out, true, true);

    /* ALE bypass: to the host only, OUI not applied */
    qtest_writel(h.q, ALE + ALE_CONTROL,
                 ALE_ENABLE | ALE_EN_OUI_DENY | ALE_BYPASS);
    oui_send(&h, bc, sa_out, true, false);
    host_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpsw9g/cpts-genf", test_cpts_genf);
    qtest_add_func("/j784s4-cpsw9g/cpts-sync", test_cpts_sync);
    qtest_add_data_func("/j784s4-cpsw9g/cpts-comp", &comp_9g,
                        test_cpts_comp);
    qtest_add_data_func("/j784s4-cpsw9g/main-cpts-comp", &comp_main,
                        test_cpts_comp);
    qtest_add_func("/j784s4-cpsw9g/main-cpts-genf", test_main_cpts_genf);
    qtest_add_func("/j784s4-cpsw9g/gtc-push", test_gtc_push);
    qtest_add_func("/j784s4-cpsw9g/link-status", test_link_status);
    qtest_add_func("/j784s4-cpsw9g/oui", test_oui);
    return g_test_run();
}
