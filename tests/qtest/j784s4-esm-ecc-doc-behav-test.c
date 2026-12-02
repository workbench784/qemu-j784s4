/*
 * QTest: J784S4 ESM (TRM SPRUJ52E 12.10.2) and ECC aggregator (12.10.6)
 * behaviours as TI documents them in
 * TRM 12.10.2 and
 * TRM 12.10.6.
 *
 * Expectations from TI's documents only: the TRM text of 12.10.2.3 to
 * 12.10.2.3.5 and 12.10.6.2.4 to 12.10.6.2.7.4.4 (each case names its
 * paragraph), the register workbook J784S4_Registers_Public_20250808
 * (sheets 115-117 ESM0 / MCU_ESM0 / WKUP_ESM0, 95 dom0_ecc_aggr20, 158 the
 * MCU MSRAM aggregator), the appendix (sheet 2: ESM0's interrupts on GIC
 * SPI_IN_32 / 33 / 34 = configuration error / high / low, ESM0 event 688
 * = RTI0's pulse input, MCU_ESM0 event 64 = the MCU MSRAM aggregator's
 * corrected level; sheet 9: dom0_ecc_aggr20 endpoint 14, group 1 an EDC
 * checker) and TRM 5.4.3 for the ESM clocks (ESM_FICLK: ESM0
 * MAIN_SYSCLK0 / 4 = 125 MHz, MCU_ESM0 and WKUP_ESM0 MCU_SYSCLK0 / 6 =
 * 166.67 MHz).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

/* ESM (sheets 115-117) */
#define ESM0            0x00700000ULL
#define MCU_ESM0        0x40800000ULL
#define WKUP_ESM0       0x42080000ULL
#define ESM_EN          0x08
#define ESM_ERR_RAW     0x10
#define ESM_ERR_STS     0x14
#define ESM_ERR_EN_SET  0x18
#define ESM_LOW_PRI     0x20
#define ESM_HI_PRI      0x24
#define ESM_LOW         0x28
#define ESM_HI          0x2c
#define ESM_EOI         0x30
#define ESM_PIN_CTRL    0x40
#define ESM_PIN_STS     0x44
#define ESM_PIN_CNTR    0x48
#define ESM_PIN_CNTR_PRE 0x4c
#define ESM_RAW(j)      (0x400 + (j) * 0x20)
#define ESM_STS(j)      (0x404 + (j) * 0x20)
#define ESM_IEN_SET(j)  (0x408 + (j) * 0x20)
#define ESM_IEN_CLR(j)  (0x40c + (j) * 0x20)
#define ESM_PRIO(j)     (0x410 + (j) * 0x20)
#define ESM_PEN_SET(j)  (0x414 + (j) * 0x20)
#define ESM_PEN_CLR(j)  (0x418 + (j) * 0x20)
#define EN_KEY          0xf
#define PIN_KEY_CLEAR   0x5

/* ESM0's interrupt requests on the GIC (appendix sheet 2), SPI n - 32 */
#define GIC_PATH        "/machine/soc/gic"
#define GIC_ESM0_CFG    (32 - 32)
#define GIC_ESM0_HI     (33 - 32)
#define GIC_ESM0_LOW    (34 - 32)

/* ECC aggregator (sheets 95, 158; TRM 12.10.6.3) */
#define MSRAM_AGGR      0x4070b000ULL   /* MCU_MSRAM_1MB0, endpoint 0 */
#define MSRAM           0x41c00000ULL
#define DOM0_AGGR       0x02ae0000ULL   /* dom0_ecc_aggr20 */
#define DOM0_EP         14
#define EA_VECTOR       0x008
#define EA_SEC_EOI      0x03c
#define EA_SEC_STATUS   0x040
#define EA_SEC_EN_SET   0x080
#define EA_DED_STATUS   0x140
#define EA_DED_EN_SET   0x180
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)
/* endpoint registers over the serial interface */
#define EP_CTRL         0x14            /* ECC_CTRL / ECC_CBASS_CTRL */
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT3    0x28
#define CTRL_RESET      0x187           /* ECC_CTRL reset, ECC mode */
#define CTRL_FORCE_SEC  (1u << 3)
#define CTRL_FORCE_DED  (1u << 4)
#define CTRL_N_ROW      (1u << 5)
#define CTRL_ONCE       (1u << 6)
#define CBASS_CHECK     (1u << 1)       /* ECC_CBASS_CTRL ECC_CHECK */
#define CBASS_FORCE_SE  (1u << 3)
#define CBASS_FORCE_DE  (1u << 4)

#define US              1000LL

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

static bool pin_active(QTestState *qts, uint64_t esm)
{
    return !(rd(qts, esm + ESM_PIN_STS) & 1);   /* VAL: the pin level */
}

static void esm0_line(QTestState *qts, unsigned n, int level)
{
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, n, level);
}

static bool gic(QTestState *qts, int n)
{
    return qtest_get_irq(qts, n);
}

/* TRM 12.10.6.2.3: a serial read of endpoint @ep's register at @off */
static uint32_t svbus_read(QTestState *qts, uint64_t b, uint32_t ep,
                           uint32_t off)
{
    wr(qts, b + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        if (rd(qts, b + EA_VECTOR) & VEC_DONE) {
            return rd(qts, b + off);
        }
        qtest_clock_step(qts, 1000);
    }
    g_assert_not_reached();
    return 0;
}

/* TRM 12.10.6.2.4: a serial write (the endpoint in ECC_VECTOR, RD_SVBUS 0) */
static void svbus_write(QTestState *qts, uint64_t b, uint32_t ep,
                        uint32_t off, uint32_t v)
{
    wr(qts, b + EA_VECTOR, ep);
    wr(qts, b + off, v);
}

/*
 * TRM 12.10.2.3: each error input may be set to drive the error
 * pin, to interrupt a CPU, or to do both. ESM0 level event 7: interrupt enable only -> the low
 * interrupt (INT_PRIO 0, the default), the pin stays; pin influence only
 * -> the pin, no interrupt (ESM_LOW / ESM_HI 0, both lines low).
 */
static void test_esm_response(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t b = 1u << 7;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_EN, EN_KEY);
    wr(qts, ESM0 + ESM_PIN_CNTR_PRE, 125);      /* 1 us */

    /* the interrupt only */
    wr(qts, ESM0 + ESM_IEN_SET(0), b);
    esm0_line(qts, 7, 1);
    g_assert_true(gic(qts, GIC_ESM0_LOW));
    g_assert_cmphex(rd(qts, ESM0 + ESM_LOW), ==, 1);
    g_assert_false(pin_active(qts, ESM0));
    esm0_line(qts, 7, 0);
    wr(qts, ESM0 + ESM_STS(0), b);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & b, ==, 0);
    g_assert_false(gic(qts, GIC_ESM0_LOW));

    /* the pin only */
    wr(qts, ESM0 + ESM_IEN_CLR(0), b);
    wr(qts, ESM0 + ESM_PEN_SET(0), b);
    esm0_line(qts, 7, 1);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & b, ==, b);
    g_assert_true(pin_active(qts, ESM0));
    g_assert_false(gic(qts, GIC_ESM0_LOW));
    g_assert_false(gic(qts, GIC_ESM0_HI));
    g_assert_cmphex(rd(qts, ESM0 + ESM_LOW), ==, 0);
    g_assert_cmphex(rd(qts, ESM0 + ESM_HI), ==, 0);
    esm0_line(qts, 7, 0);
    wr(qts, ESM0 + ESM_STS(0), b);
    qtest_clock_step(qts, 10 * US);
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.1 steps 4 and 5: groups 0 and 1 of ESM0 with
 * a configuration error (ESM_ERR_RAW forced, ESM_ERR_EN_SET for both):
 * the configuration error interrupt (SPI_IN_32) is not changed by EOI;
 * a 1 written to one group's ESM_ERR_STS bit clears its raw status while
 * the other keeps the interrupt; it goes low with the last one.
 */
static void test_esm_cfg_service(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_EN, EN_KEY);
    wr(qts, ESM0 + ESM_ERR_EN_SET, 0x3);
    g_assert_false(gic(qts, GIC_ESM0_CFG));
    wr(qts, ESM0 + ESM_ERR_RAW, 0x3);
    g_assert_cmphex(rd(qts, ESM0 + ESM_ERR_STS), ==, 0x3);
    g_assert_true(gic(qts, GIC_ESM0_CFG));
    for (uint32_t k = 0; k < 3; k++) {
        wr(qts, ESM0 + ESM_EOI, k);
        g_assert_true(gic(qts, GIC_ESM0_CFG));
        g_assert_cmphex(rd(qts, ESM0 + ESM_ERR_RAW), ==, 0x3);
    }
    wr(qts, ESM0 + ESM_ERR_STS, 0x1);
    g_assert_cmphex(rd(qts, ESM0 + ESM_ERR_RAW), ==, 0x2);
    g_assert_true(gic(qts, GIC_ESM0_CFG));
    wr(qts, ESM0 + ESM_ERR_STS, 0x2);
    g_assert_cmphex(rd(qts, ESM0 + ESM_ERR_RAW), ==, 0);
    g_assert_false(gic(qts, GIC_ESM0_CFG));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.2 / 12.10.2.3.1.3: every error event may go
 * to either the low or the high priority error interrupt. Every event of the three ESMs (ESM_INFO
 * GROUPS: 22 / 4 / 4, sheets 115-117), one at a time: enabled
 * (ESM_INTR_EN_SET_j), raw set (ESM_RAW_j forced), low priority (INT_PRIO
 * 0): its group in ESM_LOW and the event in ESM_LOW_PRI (as its PLS or
 * LVL field); INT_PRIO 1: the same in ESM_HI / ESM_HI_PRI, ESM_LOW empty.
 * On ESM0 also the GIC lines (low SPI_IN_34, high SPI_IN_33).
 */
static void esm_any_event(QTestState *qts, uint64_t esm, unsigned groups)
{
    wr(qts, esm + ESM_EN, EN_KEY);
    for (unsigned n = 0; n < groups * 32; n++) {
        unsigned g = n / 32;
        uint32_t b = 1u << (n % 32), p;

        wr(qts, esm + ESM_IEN_SET(g), b);
        wr(qts, esm + ESM_RAW(g), b);
        g_assert_cmphex(rd(qts, esm + ESM_LOW), ==, 1u << g);
        g_assert_cmphex(rd(qts, esm + ESM_HI), ==, 0);
        p = rd(qts, esm + ESM_LOW_PRI);
        g_assert_true((p & 0xffff) == n || (p >> 16) == n);
        if (esm == ESM0) {
            g_assert_true(gic(qts, GIC_ESM0_LOW));
            g_assert_false(gic(qts, GIC_ESM0_HI));
        }
        wr(qts, esm + ESM_PRIO(g), b);
        g_assert_cmphex(rd(qts, esm + ESM_HI), ==, 1u << g);
        g_assert_cmphex(rd(qts, esm + ESM_LOW), ==, 0);
        p = rd(qts, esm + ESM_HI_PRI);
        g_assert_true((p & 0xffff) == n || (p >> 16) == n);
        g_assert_cmphex(rd(qts, esm + ESM_LOW_PRI), ==, 0xffffffff);
        if (esm == ESM0) {
            g_assert_true(gic(qts, GIC_ESM0_HI));
            g_assert_false(gic(qts, GIC_ESM0_LOW));
        }
        wr(qts, esm + ESM_PRIO(g), 0);
        wr(qts, esm + ESM_IEN_CLR(g), b);
        wr(qts, esm + ESM_STS(g), b);
        g_assert_cmphex(rd(qts, esm + ESM_HI), ==, 0);
        g_assert_cmphex(rd(qts, esm + ESM_LOW), ==, 0);
    }
}

static void test_esm_any_event(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    esm_any_event(qts, ESM0, 22);
    esm_any_event(qts, MCU_ESM0, 4);
    esm_any_event(qts, WKUP_ESM0, 4);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.2.2 step 2 / 12.10.2.3.1.3.2 step 2a: with a
 * pulse event pending an EOI leaves the level interrupt asserted. ESM0
 * event 688 (RTI0's pulse input, appendix), group 21 bit 16; the EOI
 * vector values 0, 1, 2.
 */
#define PLS_EV          688
#define PLS_G           (PLS_EV / 32)
#define PLS_B           (1u << (PLS_EV % 32))

static void pulse(QTestState *qts)
{
    esm0_line(qts, PLS_EV, 1);
    esm0_line(qts, PLS_EV, 0);
}

static void test_esm_pulse_eoi(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_EN, EN_KEY);
    wr(qts, ESM0 + ESM_IEN_SET(PLS_G), PLS_B);
    for (int hi = 0; hi < 2; hi++) {
        int line = hi ? GIC_ESM0_HI : GIC_ESM0_LOW;

        wr(qts, ESM0 + ESM_PRIO(PLS_G), hi ? PLS_B : 0);
        pulse(qts);
        g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(PLS_G)) & PLS_B, ==, PLS_B);
        g_assert_true(gic(qts, line));
        for (uint32_t k = 0; k < 3; k++) {
            wr(qts, ESM0 + ESM_EOI, k);
            g_assert_true(gic(qts, line));
            g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(PLS_G)) & PLS_B, ==,
                            PLS_B);
        }
        wr(qts, ESM0 + ESM_STS(PLS_G), PLS_B);
        g_assert_false(gic(qts, line));
    }
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.2.2 / 12.10.2.3.1.3.2 step 3: after the clear
 * in the ESM "The source may generate a new pulse which will show up as a
 * new error event at the ESM": raw status and the low / high interrupt
 * again, cleared again by its STS_j bit.
 */
static void test_esm_pulse_new(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_EN, EN_KEY);
    wr(qts, ESM0 + ESM_IEN_SET(PLS_G), PLS_B);
    for (int hi = 0; hi < 2; hi++) {
        int line = hi ? GIC_ESM0_HI : GIC_ESM0_LOW;

        wr(qts, ESM0 + ESM_PRIO(PLS_G), hi ? PLS_B : 0);
        pulse(qts);
        g_assert_true(gic(qts, line));
        wr(qts, ESM0 + ESM_STS(PLS_G), PLS_B);
        g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(PLS_G)) & PLS_B, ==, 0);
        g_assert_false(gic(qts, line));
        pulse(qts);
        g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(PLS_G)) & PLS_B, ==, PLS_B);
        g_assert_true(gic(qts, line));
        wr(qts, ESM0 + ESM_STS(PLS_G), PLS_B);
        g_assert_false(gic(qts, line));
    }
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3: an error event counts as pending for the pin
 * when its raw state is set and its pin influence is on. ESM0 event 8 forced raw without pin influence: the pin stays high; its
 * influence enabled afterwards: the pin asserts. No interrupt enable is
 * set, no interrupt line rises.
 */
static void test_esm_pin_pending(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t b = 1u << 8;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_EN, EN_KEY);
    wr(qts, ESM0 + ESM_PIN_CNTR_PRE, 125);      /* 1 us */
    wr(qts, ESM0 + ESM_RAW(0), b);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & b, ==, b);
    g_assert_false(pin_active(qts, ESM0));
    wr(qts, ESM0 + ESM_PEN_SET(0), b);
    g_assert_true(pin_active(qts, ESM0));
    g_assert_false(gic(qts, GIC_ESM0_LOW));
    g_assert_false(gic(qts, GIC_ESM0_HI));
    wr(qts, ESM0 + ESM_STS(0), b);
    qtest_clock_step(qts, 10 * US);
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3, Figure 12-574: "Multiple error events when in the
 * ESM_ERROR state do not reset the minimum time interval counter." ESM0
 * at 125 MHz (5.4.3), ESM_PIN_CNTR_PRE 125000 (1 ms): event 5 at 0, event
 * 6 at 0.4 ms; PIN_CNTR keeps counting down from the first; both cleared
 * and a CLEAR at 0.7 ms (ESM_WAIT), the pin is high at 1.05 ms (a counter
 * restarted at 0.4 ms would hold it to 1.4 ms).
 */
static void test_esm_interval_no_restart(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint32_t c1, c2, c3;

    wr(qts, ESM0 + ESM_PIN_CNTR_PRE, 125000);
    wr(qts, ESM0 + ESM_PEN_SET(0), (1u << 5) | (1u << 6));
    wr(qts, ESM0 + ESM_RAW(0), 1u << 5);
    g_assert_true(pin_active(qts, ESM0));
    qtest_clock_step(qts, 400 * US);
    c1 = rd(qts, ESM0 + ESM_PIN_CNTR);
    g_assert_cmpuint(c1, >, 74000);
    g_assert_cmpuint(c1, <=, 75000);
    wr(qts, ESM0 + ESM_RAW(0), 1u << 6);
    g_assert_true(pin_active(qts, ESM0));
    c2 = rd(qts, ESM0 + ESM_PIN_CNTR);
    g_assert_cmpuint(c2, <=, c1);
    qtest_clock_step(qts, 300 * US);
    c3 = rd(qts, ESM0 + ESM_PIN_CNTR);
    g_assert_cmpuint(c3, >, 36500);
    g_assert_cmpuint(c3, <=, 37500);
    wr(qts, ESM0 + ESM_STS(0), (1u << 5) | (1u << 6));
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_true(pin_active(qts, ESM0));
    qtest_clock_step(qts, 350 * US);
    g_assert_false(pin_active(qts, ESM0));
    g_assert_cmpuint(rd(qts, ESM0 + ESM_PIN_CNTR), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.5: the minimum time interval counter counts ESM
 * clock cycles, so the interval follows from ESM_PIN_CNTR_PRE and the
 * ESM's clock rate. MCU_ESM0 and WKUP_ESM0 run at MCU_SYSCLK0 / 6 = 166.67 MHz (TRM
 * 5.4.3): 166667 cycles are 1 ms. The event cleared and a CLEAR at once
 * (ESM_WAIT): the pin is still low at 0.99 ms, PIN_CNTR about 1667 left,
 * and high by 1.01 ms.
 */
static void esm_interval_clock(QTestState *qts, uint64_t esm)
{
    const uint32_t b = 1u << 2;
    uint32_t c;

    wr(qts, esm + ESM_PIN_CNTR_PRE, 166667);
    wr(qts, esm + ESM_PEN_SET(0), b);
    wr(qts, esm + ESM_RAW(0), b);
    g_assert_true(pin_active(qts, esm));
    wr(qts, esm + ESM_STS(0), b);
    g_assert_cmphex(rd(qts, esm + ESM_RAW(0)) & b, ==, 0);
    wr(qts, esm + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    qtest_clock_step(qts, 990 * US);
    g_assert_true(pin_active(qts, esm));
    c = rd(qts, esm + ESM_PIN_CNTR);
    g_assert_cmpuint(c, >, 1500);
    g_assert_cmpuint(c, <, 1800);
    qtest_clock_step(qts, 20 * US);
    g_assert_false(pin_active(qts, esm));
    wr(qts, esm + ESM_PEN_CLR(0), b);
}

static void test_esm_interval_clock(void)
{
    QTestState *qts = qtest_init(MACHINE);

    esm_interval_clock(qts, MCU_ESM0);
    esm_interval_clock(qts, WKUP_ESM0);
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.4: for a serial write "The ECC_VECTOR[23-16]
 * RD_SVBUS_ADDRESS field is a don't care but the ECC_VECTOR[15] RD_SVBUS
 * bit must be set to 0x0": with RD_SVBUS_ADDRESS 10h and FCh the writes
 * reach ECC_ERR_CTRL1 / ECC_ERR_CTRL2 of the MCU MSRAM's endpoint 0 (both
 * R/W, 12.10.6.3.3 / 12.10.6.3.4).
 */
static void test_ecc_serial_write(void)
{
    QTestState *qts = qtest_init(MACHINE);

    wr(qts, MSRAM_AGGR + EA_VECTOR, 0 | (0x10u << 16));
    wr(qts, MSRAM_AGGR + EP_ERR_CTRL1, 0x1234);
    wr(qts, MSRAM_AGGR + EA_VECTOR, 0 | (0xfcu << 16));
    wr(qts, MSRAM_AGGR + EP_ERR_CTRL2, 0x00090003);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_CTRL1), ==, 0x1234);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_CTRL2), ==,
                    0x00090003);
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.5: ECC_CBASS_ERR_STAT1 captures no new error until
 * every field of it is 0. dom0_ecc_aggr20 endpoint 14: FORCE_SE on group 0 (ERR_GRP 0),
 * then on group 1: ERR_GRP stays 0; the *_PEND_CLR values read written
 * back (all counts 0); FORCE_SE on group 1 again: ERR_GRP 1
 * (12.10.6.3.12: ERR_GRP names the checker that reported it).
 */
static void dom0_inject(QTestState *qts, uint32_t grp)
{
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, CBASS_CHECK);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_ERR_CTRL1, grp);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    g_assert_cmphex(svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_CTRL) &
                    CBASS_FORCE_SE, ==, 0);     /* done (12.10.6.2.6) */
}

static void test_ecc_cbass_capture(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint32_t v;

    dom0_inject(qts, 0);
    v = svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1);
    g_assert_cmphex(v & 0xff, !=, 0);
    g_assert_cmphex(v >> 16, ==, 0);
    dom0_inject(qts, 1);
    v = svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1);
    g_assert_cmphex(v >> 16, ==, 0);            /* no further capture */
    /* read, then the *_PEND_CLR values written back */
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1, v & 0xff00);
    v = svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1);
    g_assert_cmphex(v & 0xffff, ==, 0);
    dom0_inject(qts, 1);
    v = svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1);
    g_assert_cmphex(v >> 16, ==, 1);
    g_assert_cmphex((v >> 4) & 3, ==, 1);       /* INJ_COR_PEND: EDC */
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.5: once the error is handled, software clears its
 * status bits in ECC_ERR_STAT1 and ECC_ERR_STAT3; 12.10.6.3.7:
 * SVBUS_TIMEOUT_ERR R/W1S, and a 1 to CLR_SVBUS_TIMEOUT_ERR clears both
 * it and SVBUS_TIMEOUT_ERR. MCU MSRAM endpoint 0.
 */
static void test_ecc_stat3_clear(void)
{
    QTestState *qts = qtest_init(MACHINE);

    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT3, 1u << 1);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT3) & 0x202, ==,
                    0x2);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT3, 1u << 9);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT3) & 0x202, ==,
                    0);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_DED_STATUS) & 1, ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.7.3: "The ECC self-test for SEC injects a single-bit
 * error that is corrected in-line." MCU MSRAM (direct read access) word
 * at 200h, FORCE_SEC with FORCE_N_ROW and ERROR_ONCE, ECC_BIT1 3
 * (ECC_ERR_CTRL2, 12.10.6.3.4): the read returns the stored data,
 * ECC_ERR_STAT1 ECC_SEC 1 and the SEC status bit (12.10.6.2.5).
 */
static void test_ecc_sec_inline(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint32_t v;

    wr(qts, MSRAM + 0x200, 0x13572468);
    wr(qts, MSRAM_AGGR + EA_SEC_EN_SET, 1);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_CTRL2, 3);
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL,
                CTRL_RESET | CTRL_FORCE_SEC | CTRL_N_ROW | CTRL_ONCE);
    g_assert_cmphex(rd(qts, MSRAM + 0x200), ==, 0x13572468);
    v = svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1);
    g_assert_cmphex(v & 3, ==, 1);              /* ECC_SEC */
    g_assert_cmphex((v >> 2) & 3, ==, 0);       /* ECC_DED */
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 1);
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.7.4.3 (ECC_CTRL field table, error_once): after a
 * forced double-bit error FORCE_DED clears on the next cycle, and so does
 * FORCE_N_ROW; later reads are not forced. MCU
 * MSRAM word at 300h, ECC_BIT1 3 and ECC_BIT2 9 (ECC_ERR_CTRL2): the read
 * returns both bits flipped (detected, not corrected: 12.10.6.2.7.1),
 * ECC_CTRL reads back without FORCE_DED and FORCE_N_ROW, ECC_DED counts 1
 * and the next read is clean.
 */
static void test_ecc_error_once_ded(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint32_t v;

    wr(qts, MSRAM + 0x300, 0);
    wr(qts, MSRAM_AGGR + EA_DED_EN_SET, 1);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_CTRL2, (9u << 16) | 3);
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL,
                CTRL_RESET | CTRL_FORCE_DED | CTRL_N_ROW | CTRL_ONCE);
    g_assert_cmphex(rd(qts, MSRAM + 0x300), ==, (1u << 3) | (1u << 9));
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_CTRL), ==,
                    CTRL_RESET | CTRL_ONCE);
    g_assert_cmphex(rd(qts, MSRAM + 0x300), ==, 0);
    v = svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1);
    g_assert_cmphex((v >> 2) & 3, ==, 1);       /* ECC_DED */
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_DED_STATUS) & 1, ==, 1);
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.7.4.4: "To clear the ECC error event, clear the
 * pending status of the ECC error events" in the endpoint (step 2), EOI
 * (step 3), then "Clear the ESM error interrupt using the ESM registers"
 * (step 4). The MCU MSRAM aggregator's corrected level is MCU_ESM0 level
 * event 64 (appendix sheet 2), here a low priority interrupt: an ESM
 * clear before step 2 does not stick (the level is still high,
 * 12.10.2.3.1.2.1 step 2a); after it the raw status and ESM_LOW clear.
 */
static void test_ecc_handling_order(void)
{
    QTestState *qts = qtest_init(MACHINE);

    wr(qts, MCU_ESM0 + ESM_EN, EN_KEY);
    wr(qts, MCU_ESM0 + ESM_IEN_SET(2), 1);
    wr(qts, MSRAM_AGGR + EA_SEC_EN_SET, 1);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_CTRL2, 3);
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL,
                CTRL_RESET | CTRL_FORCE_SEC | CTRL_N_ROW | CTRL_ONCE);
    rd(qts, MSRAM + 0x400);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_RAW(2)) & 1, ==, 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_LOW), ==, 1u << 2);
    /* the ESM first: the event is captured again */
    wr(qts, MCU_ESM0 + ESM_STS(2), 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_RAW(2)) & 1, ==, 1);
    /* step 2: the endpoint's pending status (CLR_ECC_SEC 1) */
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT1, 1u << 8);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1) & 3, ==, 0);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    /* step 3, step 4 */
    wr(qts, MSRAM_AGGR + EA_SEC_EOI, 1);
    wr(qts, MCU_ESM0 + ESM_STS(2), 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_RAW(2)) & 1, ==, 0);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_LOW), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.10.6.2.7.4.2 (ECC_CHECK 1 in ECC_CBASS_CTRL turns on
 * ECC checking for interconnect endpoints) and 12.10.6.2.7.4.3
 * interconnect step 1 (zeros to ECC_CBASS_CTRL's fields clear any error
 * injection still pending). dom0_ecc_aggr20 endpoint 14 group 1 (EDC): FORCE_SE with
 * ECC_CHECK 0 is not reported (no count, no SEC status); a write of 0
 * leaves FORCE_SE and FORCE_DE at 0 and nothing reported; with ECC_CHECK
 * 1 the same injection is reported (INJ_COR_PEND 1, SEC status).
 */
static void test_ecc_cbass_check(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t eb = 1u << DOM0_EP;

    wr(qts, DOM0_AGGR + EA_SEC_EN_SET, eb);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, 0);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_ERR_CTRL1, 1);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, CBASS_FORCE_SE);
    g_assert_cmphex(svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1) & 0xff,
                    ==, 0);
    g_assert_cmphex(rd(qts, DOM0_AGGR + EA_SEC_STATUS) & eb, ==, 0);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, 0);
    g_assert_cmphex(svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_CTRL) &
                    (CBASS_FORCE_SE | CBASS_FORCE_DE), ==, 0);
    g_assert_cmphex(svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1) & 0xff,
                    ==, 0);
    g_assert_cmphex(rd(qts, DOM0_AGGR + EA_SEC_STATUS) & eb, ==, 0);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, CBASS_CHECK);
    svbus_write(qts, DOM0_AGGR, DOM0_EP, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    g_assert_cmphex((svbus_read(qts, DOM0_AGGR, DOM0_EP, EP_ERR_STAT1) >> 4) &
                    3, ==, 1);
    g_assert_cmphex(rd(qts, DOM0_AGGR + EA_SEC_STATUS) & eb, ==, eb);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-response",
                   test_esm_response);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-cfg-service",
                   test_esm_cfg_service);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-any-event",
                   test_esm_any_event);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-pulse-eoi",
                   test_esm_pulse_eoi);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-pulse-new",
                   test_esm_pulse_new);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-pin-pending",
                   test_esm_pin_pending);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-interval-no-restart",
                   test_esm_interval_no_restart);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/esm-interval-clock",
                   test_esm_interval_clock);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-serial-write",
                   test_ecc_serial_write);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-cbass-capture",
                   test_ecc_cbass_capture);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-stat3-clear",
                   test_ecc_stat3_clear);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-sec-inline",
                   test_ecc_sec_inline);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-error-once-ded",
                   test_ecc_error_once_ded);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-handling-order",
                   test_ecc_handling_order);
    qtest_add_func("/j784s4-esm-ecc-doc-behav/ecc-cbass-check",
                   test_ecc_cbass_check);
    return g_test_run();
}
