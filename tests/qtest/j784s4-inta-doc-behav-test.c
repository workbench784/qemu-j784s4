/*
 * J784S4 interrupt aggregators (INTR_AGGR, TRM SPRUJ52E 10.2.7), the main
 * NAVSS's interrupt flow (10.2.1) and the DMA overview's ring accelerator
 * and proxy statements (10.1.1): cases for the rows of
 * TRM 10.2.7 (A<n>, N<n>, D<n>) and
 * TRM 10.2.7 (G<n>), written from TI's
 * documents: the TRM, Table 10-136 (INTA parameters), Tables 10-100 to
 * 10-104 (the NAVSS interrupt example), the register workbook
 * J784S4_Registers_Public_20250808 (sheets 168, 186, 187, 193, 201, 212,
 * 213), the appendix interrupt-input sheet (which pin feeds which LEVI),
 * the appendix interrupt-output sheet (which host a NAVSS0_INTR_0 output
 * reaches) and TISCI 12.02.03 J784S4 "Global Events" (the event number
 * ranges).
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/*
 * The four INTAs (Table 2-1 region bases; sheets 186, 187, 212, 213; per
 * entry: IMAP 8 bytes, VINT 0x1000, GEVI_MAP / LEVI_MAP / GEVI_MCMAP 0x20,
 * COUNT 0x1000) with Table 10-136's parameters and their TISCI global
 * event bases (source, multicast, counted events).
 */
typedef struct Inta {
    const char *name;
    uint64_t cfg, imap, intr, gcntcfg, l2g, mcast, gcntrti;  /* 0: none */
    uint32_t vintr, sevi, gevi, levi, mevi;                  /* Table 10-136 */
    uint32_t sevt, mevt, gevt;                               /* TISCI */
} Inta;

static const Inta ia_main = {
    "udmass", 0x30802000ULL, 0x30940000ULL, 0x33d00000ULL, 0x31040000ULL,
    0x31100000ULL, 0x31110000ULL, 0x33800000ULL,
    256, 4608, 512, 132, 512, 0, 32768, 36864,
};
static const Inta ia_mcu = {
    "mcu", 0x283c0000ULL, 0x28560000ULL, 0x2a700000ULL, 0x28480000ULL,
    0x28570000ULL, 0x28580000ULL, 0x2a600000ULL,
    256, 1536, 256, 12, 128, 16384, 34816, 39936,
};
static const Inta ia_modss0 = {
    "modss0", 0x30800000ULL, 0x30900000ULL, 0x33c00000ULL, 0, 0, 0, 0,
    64, 1024, 0, 0, 0, 20480, 0, 0,
};
static const Inta ia_modss1 = {
    "modss1", 0x30801000ULL, 0x30908000ULL, 0x33c40000ULL, 0, 0, 0, 0,
    64, 1024, 0, 0, 0, 22528, 0, 0,
};
static const Inta *const intas[] = { &ia_main, &ia_mcu, &ia_modss0, &ia_modss1 };

#define INTCAP          0x08    /* VINTR_CNT 31:16, SEVT_CNT 15:0 */
#define AUXCAP          0x10    /* MEVI_CNT 47:32, LEVI_CNT 31:16, GEVI_CNT 15:0 */
#define VINT(ia, v)     ((ia)->intr + 0x1000ULL * (v))
#define ENABLE_SET      0x00
#define ENABLE_CLEAR    0x08
#define STATUS_SET      0x10
#define STATUS_CLEAR    0x18
#define STATUSM         0x20
#define IMAP(ia, e)     ((ia)->imap + 8ULL * (e))
#define GEVI_MAP(ia, j) ((ia)->gcntcfg + 0x20ULL * (j))
#define LEVI_MAP(ia, n) ((ia)->l2g + 0x20ULL * (n))
#define MCMAP(ia, k)    ((ia)->mcast + 0x20ULL * (k))
#define COUNT(ia, j)    ((ia)->gcntrti + 0x1000ULL * (j))
#define RISING          (1u << 31)          /* LEVI_MAP MODE */

/* Ring accelerators (sheets 201/202: CFG 0x100 per ring, RT and FIFOs
 * 0x1000 per ring; RING_SIZE QMODE 31:30, ELSIZE 26:24, count) */
typedef struct Ra {
    uint64_t cfg, rt, fifo;
} Ra;
static const Ra ra_main = { 0x31080000ULL, 0x3c000000ULL, 0x38000000ULL };
static const Ra ra_mcu = { 0x28440000ULL, 0x2b800000ULL, 0x2b000000ULL };
#define RING_EVENT      0x4c
#define RING_OCC        0x18
#define MEM             0x90000000ULL       /* DDR scratch */
enum { ES4 = 0, ES16 = 2, ES32 = 3 };

/* Interrupt routers (sheet 168: PID 0x0, MUXCNTL_j at 4 + 4j) */
#define NAVSS_IR        0x310e0000ULL
#define NAVSS_IR_QOM    "/machine/soc/main-navss-intr"
#define GPIOMUX         0x00a00000ULL
#define WKUP_GPIOMUX    0x42200000ULL
#define MUXCNTL(r, j)   ((r) + 4 + 4ULL * (j))
#define INT_ENABLE      (1u << 16)

/* Local event sources (appendix interrupt inputs): GPIO0 bank b is
 * GPIOMUX_INTRTR0 input 145 + b, its output 16 + k is UDMASS INTA LEVI
 * 116 + k; WKUP_GPIO0 bank 0 is WKUP_GPIOMUX input 103, its output
 * 12 + k is MCU INTA LEVI 4 + k; NAVSS0_MAILBOX_m user u is LEVI
 * 52 + 4m + u. */
#define GPIO0           0x00600000ULL
#define WKUP_GPIO0      0x42110000ULL
#define GPIO_BINTEN     0x08
#define GPIO_SET_RIS_TRIG01 0x24
#define GPIO_INTSTAT01  0x34
#define MBOX(m)         (0x31f80000ULL + 0x1000ULL * (m))
#define MBOX_MESSAGE(q) (0x40 + 4 * (q))
#define MBOX_IRQENABLE_SET(u) (0x108 + 0x10 * (u))

/* Proxy (sheet 193): PROXY_CTL ELSIZE 26:24, MODE 17:16 (0 head, 1 tail),
 * QUEUE 15:0; STATUS +4; the element right-justified in the window at
 * +200h, its completion byte at +3FFh. */
#define PROXY(p)        (0x33000000ULL + 0x1000ULL * (p))
#define PX_DATA(p, off) (PROXY(p) + 0x200 + (off))
#define PX_STATUS(p)    (PROXY(p) + 0x4)

static QTestState *qts;

static void start(void)
{
    qts = qtest_init("-machine j784s4-evm");
}

static void stop(void)
{
    qtest_quit(qts);
    qts = NULL;
}

static uint64_t rd64(uint64_t a) { return qtest_readq(qts, a); }
static void wr64(uint64_t a, uint64_t v) { qtest_writeq(qts, a, v); }
static uint32_t rd32(uint64_t a) { return qtest_readl(qts, a); }
static void wr32(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static uint64_t status(const Inta *ia, uint32_t v)
{
    return rd64(VINT(ia, v) + STATUS_SET);
}

static void imap(const Inta *ia, uint32_t e, uint32_t v, uint32_t b)
{
    wr64(IMAP(ia, e), ((uint64_t)v << 8) | b);
}

/* a 4-byte message-mode ring (count 8) sending its events to @gevt */
static void ring_setup(const Ra *ra, uint32_t r, uint64_t base, uint32_t es,
                       uint32_t gevt)
{
    wr32(ra->cfg + 0x100ULL * r + 0x40, (uint32_t)base);
    wr32(ra->cfg + 0x100ULL * r + 0x44, base >> 32);
    wr32(ra->cfg + 0x100ULL * r + 0x48, (1u << 30) | (es << 24) | 8);
    wr32(ra->cfg + 0x100ULL * r + RING_EVENT, gevt);
}

static void push(const Ra *ra, uint32_t r, uint32_t v)
{
    wr32(ra->fifo + 0x1000ULL * r + 0x3fc, v);      /* tail, 4-byte element */
}

static uint32_t pop(const Ra *ra, uint32_t r)
{
    return rd32(ra->fifo + 0x1000ULL * r + 0x1fc);  /* head */
}

static uint32_t occ(const Ra *ra, uint32_t r)
{
    return rd32(ra->rt + 0x1000ULL * r + RING_OCC);
}

/* TRM 9.3.1: INT_ENABLE 0, then the mux, then INT_ENABLE 1 */
static void route(uint64_t rtr, uint32_t out, uint32_t in)
{
    wr32(MUXCNTL(rtr, out), 0);
    wr32(MUXCNTL(rtr, out), in);
    wr32(MUXCNTL(rtr, out), in | INT_ENABLE);
}

/* GPIO0 pin @pin (banks 0/1) to GPIOMUX output 16 + k = UDMASS LEVI 116 + k */
static void gpio_levi(uint32_t pin, uint32_t k)
{
    wr32(GPIO0 + GPIO_BINTEN, rd32(GPIO0 + GPIO_BINTEN) | 1u << (pin / 16));
    wr32(GPIO0 + GPIO_SET_RIS_TRIG01, 1u << pin);
    route(GPIOMUX, 16 + k, 145 + pin / 16);
}

/* WKUP_GPIO0 pin 0 to WKUP_GPIOMUX output 12 + k = MCU INTA LEVI 4 + k */
static void wkup_gpio_levi(uint32_t k)
{
    wr32(WKUP_GPIO0 + GPIO_BINTEN, 1);
    wr32(WKUP_GPIO0 + GPIO_SET_RIS_TRIG01, 1);
    route(WKUP_GPIOMUX, 12 + k, 103);
}

/* a rising edge on the pin; the bank event is then acknowledged, so the
 * router output and the LEVI input go low again */
static void gpio_pulse(const char *qom, uint64_t gpio, uint32_t pin)
{
    qtest_set_irq_in(qts, qom, NULL, pin, 1);
    qtest_set_irq_in(qts, qom, NULL, pin, 0);
    wr32(gpio + GPIO_INTSTAT01, 1u << pin);
}

static void pulse_main(void)
{
    gpio_pulse("/machine/soc/main-gpio0", GPIO0, 0);
}

static void pulse_mcu(void)
{
    gpio_pulse("/machine/soc/wkup-gpio0", WKUP_GPIO0, 0);
}

/* ======================= 10.2.7.1.2: the parameters ======================= */

/*
 * INTCAP VINTR_CNT is the number of VINTs (Table 10-136): read it, and
 * the VINT it names last has working status and enable registers.
 */
static void test_caps_vintr(void)
{
    start();
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        const Inta *ia = intas[i];
        uint32_t nv = (rd64(ia->cfg + INTCAP) >> 16) & 0xffff;
        uint64_t b;

        g_assert_cmpuint(nv, ==, ia->vintr);
        b = VINT(ia, nv - 1);
        wr64(b + STATUS_SET, 1ULL << 63);
        g_assert_cmphex(rd64(b + STATUS_SET), ==, 1ULL << 63);
        g_assert_cmphex(rd64(b + STATUSM), ==, 0);
        wr64(b + ENABLE_SET, 1ULL << 63);
        g_assert_cmphex(rd64(b + STATUSM), ==, 1ULL << 63);
        wr64(b + STATUS_CLEAR, 1ULL << 63);
        g_assert_cmphex(rd64(b + STATUSM), ==, 0);
    }
    stop();
}

/*
 * INTCAP SEVT_CNT is the number of steerable events; the event
 * map has one entry per ordinal event 0..SEVT_CNT-1, each its own
 * register (the one before the last stays 0), and the last one steers:
 * a ring event at the last global event of the UDMASS and MCU ranges
 * sets the bit IMAP_(SEVT_CNT-1) names, and the ring's down event clears
 * it.
 */
static void test_caps_sevi(void)
{
    start();
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        const Inta *ia = intas[i];
        uint32_t ns = rd64(ia->cfg + INTCAP) & 0xffff;
        uint32_t last = ns - 1, v = ia->vintr - 1;

        g_assert_cmpuint(ns, ==, ia->sevi);
        imap(ia, last, v, 63);
        g_assert_cmphex(rd64(IMAP(ia, last)), ==, ((uint64_t)v << 8) | 63);
        g_assert_cmphex(rd64(IMAP(ia, last - 1)), ==, 0);
        if (ia == &ia_main || ia == &ia_mcu) {
            const Ra *ra = ia == &ia_main ? &ra_main : &ra_mcu;
            uint32_t r = ia == &ia_main ? 600 : 200;

            ring_setup(ra, r, MEM + 0x10000 * i, ES4, ia->sevt + last);
            push(ra, r, 1);
            g_assert_cmphex(status(ia, v), ==, 1ULL << 63);
            pop(ra, r);
            g_assert_cmphex(status(ia, v), ==, 0);
        }
    }
    stop();
}

/*
 * AUXCAP GEVI_CNT is the number of counted events (0 on the MODSS
 * INTAs); the last counter counts its global event (GEVT base + count - 1),
 * sent by a local event: UDMASS LEVI 116, MCU LEVI 4.
 */
static void test_caps_gevi(void)
{
    start();
    gpio_levi(0, 0);
    wkup_gpio_levi(0);
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        const Inta *ia = intas[i];
        uint32_t ng = rd64(ia->cfg + AUXCAP) & 0xffff;

        g_assert_cmpuint(ng, ==, ia->gevi);
        if (!ng) {
            continue;
        }
        g_assert_cmphex(rd64(COUNT(ia, ng - 1)), ==, 0);
        if (ia == &ia_main) {
            wr64(LEVI_MAP(ia, 116), RISING | (ia->gevt + ng - 1));
            pulse_main();
        } else {
            wr64(LEVI_MAP(ia, 4), RISING | (ia->gevt + ng - 1));
            pulse_mcu();
        }
        g_assert_cmphex(rd64(COUNT(ia, ng - 1)), ==, 1);
        g_assert_cmphex(rd64(COUNT(ia, ng - 2)), ==, 0);
    }
    stop();
}

/*
 * AUXCAP LEVI_CNT is the number of local event inputs (0 on the MODSS
 * INTAs); the last LEVI_MAP holds its value and its pin converts: UDMASS
 * LEVI 131 = GPIOMUX output 31, MCU LEVI 11 = WKUP_GPIOMUX output 19.
 */
static void test_caps_levi(void)
{
    start();
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        const Inta *ia = intas[i];
        uint32_t nl = (rd64(ia->cfg + AUXCAP) >> 16) & 0xffff;
        uint32_t e = ia->sevt + 72;

        g_assert_cmpuint(nl, ==, ia->levi);
        if (!nl) {
            continue;
        }
        g_assert_cmphex(rd64(LEVI_MAP(ia, nl - 1)), ==, 0xffff);
        imap(ia, 72, 43, 0);
        wr64(LEVI_MAP(ia, nl - 1), RISING | e);
        g_assert_cmphex(rd64(LEVI_MAP(ia, nl - 1)), ==, RISING | e);
        g_assert_cmphex(rd64(LEVI_MAP(ia, nl - 2)), ==, 0xffff);
        if (ia == &ia_main) {
            gpio_levi(0, nl - 1 - 116);
            pulse_main();
        } else {
            wkup_gpio_levi(nl - 1 - 4);
            pulse_mcu();
        }
        g_assert_cmphex(status(ia, 43), ==, 1);
    }
    stop();
}

/*
 * AUXCAP MEVI_CNT is the number of multicast events (0 on the MODSS
 * INTAs); the last GEVI_MCMAP sends its event on as both of its egress
 * events (here two source events of the same INTA).
 */
static void test_caps_mevi(void)
{
    start();
    gpio_levi(0, 0);
    wkup_gpio_levi(0);
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        const Inta *ia = intas[i];
        uint32_t nm = (rd64(ia->cfg + AUXCAP) >> 32) & 0xffff;

        g_assert_cmpuint(nm, ==, ia->mevi);
        if (!nm) {
            continue;
        }
        imap(ia, 73, 44, 0);
        imap(ia, 74, 44, 1);
        wr64(MCMAP(ia, nm - 1),
             ((uint64_t)(ia->sevt + 74) << 32) | (ia->sevt + 73));
        if (ia == &ia_main) {
            wr64(LEVI_MAP(ia, 116), RISING | (ia->mevt + nm - 1));
            pulse_main();
        } else {
            wr64(LEVI_MAP(ia, 4), RISING | (ia->mevt + nm - 1));
            pulse_mcu();
        }
        g_assert_cmphex(status(ia, 44), ==, 3);
    }
    stop();
}

/* ======================= 10.2.7.1.1, 10.2.7.2.2.6: counting ================ */

/*
 * with GEVI_MAP_j at its reset FFFFh the counter counts but sends no
 * event; an index written later is used at the next transition (here the
 * 0 -> non-zero after an ack to 0).
 */
static void test_gevi_map_disabled(void)
{
    const Inta *ia = &ia_main;

    start();
    gpio_levi(0, 0);
    imap(ia, 61, 8, 3);
    g_assert_cmphex(rd64(GEVI_MAP(ia, 5)), ==, 0xffff);
    wr64(LEVI_MAP(ia, 116), RISING | (ia->gevt + 5));
    pulse_main();
    pulse_main();
    g_assert_cmphex(rd64(COUNT(ia, 5)), ==, 2);
    g_assert_cmphex(status(ia, 8), ==, 0);
    wr64(GEVI_MAP(ia, 5), 61);
    pulse_main();                       /* 2 -> 3: no transition */
    g_assert_cmphex(rd64(COUNT(ia, 5)), ==, 3);
    g_assert_cmphex(status(ia, 8), ==, 0);
    wr64(COUNT(ia, 5), 3);              /* 3 -> 0: the down event */
    g_assert_cmphex(status(ia, 8), ==, 0);
    pulse_main();                       /* 0 -> 1: the up event to 61 */
    g_assert_cmphex(rd64(COUNT(ia, 5)), ==, 1);
    g_assert_cmphex(status(ia, 8), ==, 1ULL << 3);
    stop();
}

/*
 * a write to COUNT_j takes the written amount off the count; the
 * amount is taken off the current count, which grew after software read
 * it, and a count that stays non-zero sends no down event; the ack that
 * reaches 0 does.
 */
static void test_gevi_ack(void)
{
    const Inta *ia = &ia_main;

    start();
    gpio_levi(0, 0);
    imap(ia, 62, 8, 4);
    wr64(GEVI_MAP(ia, 6), 62);
    wr64(LEVI_MAP(ia, 116), RISING | (ia->gevt + 6));
    for (int i = 0; i < 5; i++) {
        pulse_main();
    }
    g_assert_cmphex(rd64(COUNT(ia, 6)), ==, 5);
    g_assert_cmphex(status(ia, 8), ==, 1ULL << 4);
    wr64(COUNT(ia, 6), 2);
    g_assert_cmphex(rd64(COUNT(ia, 6)), ==, 3);     /* software reads 3 */
    pulse_main();
    pulse_main();                                   /* two more: 5 */
    wr64(COUNT(ia, 6), 3);                          /* ack of what it read */
    g_assert_cmphex(rd64(COUNT(ia, 6)), ==, 2);
    g_assert_cmphex(status(ia, 8), ==, 1ULL << 4);  /* no down event */
    wr64(COUNT(ia, 6), 2);
    g_assert_cmphex(rd64(COUNT(ia, 6)), ==, 0);
    g_assert_cmphex(status(ia, 8), ==, 0);
    stop();
}

/* the counters sum per event index */
static void test_gevi_per_index(void)
{
    const Inta *ia = &ia_main;

    start();
    gpio_levi(0, 0);
    wr64(LEVI_MAP(ia, 116), RISING | (ia->gevt + 7));
    pulse_main();
    pulse_main();
    wr64(LEVI_MAP(ia, 116), RISING | (ia->gevt + 8));
    pulse_main();
    g_assert_cmphex(rd64(COUNT(ia, 7)), ==, 2);
    g_assert_cmphex(rd64(COUNT(ia, 8)), ==, 1);
    g_assert_cmphex(rd64(COUNT(ia, 6)), ==, 0);
    g_assert_cmphex(rd64(COUNT(ia, 9)), ==, 0);
    stop();
}

/*
 * the MCU UDMASS INTA has the counting and multicast blocks
 * too: MCU LEVI 4 -> MEVT 3 (34816 + 3) -> GEVI_MCMAP_3: GEVT 5 (39936 + 5)
 * and source event 85; counter 5's GEVI_MAP sends source event 86 on
 * 0 -> 1 and its down event on the ack to 0.
 */
static void test_mcu_mcast_count(void)
{
    const Inta *ia = &ia_mcu;

    start();
    wkup_gpio_levi(0);
    imap(ia, 85, 11, 1);
    imap(ia, 86, 11, 2);
    wr64(MCMAP(ia, 3), ((uint64_t)(ia->sevt + 85) << 32) | (ia->gevt + 5));
    wr64(GEVI_MAP(ia, 5), ia->sevt + 86);
    wr64(LEVI_MAP(ia, 4), RISING | (ia->mevt + 3));
    pulse_mcu();
    g_assert_cmphex(rd64(COUNT(ia, 5)), ==, 1);
    g_assert_cmphex(status(ia, 11), ==, 0x6);
    wr64(COUNT(ia, 5), 1);
    g_assert_cmphex(rd64(COUNT(ia, 5)), ==, 0);
    g_assert_cmphex(status(ia, 11), ==, 0x2);
    stop();
}

/* ======================= local events (10.2.7.2.1.4, 10.2.7.2.2.7) ======== */

/*
 * two LEVI pins, each with its own LEVI_MAP index: NAVSS0
 * mailbox 0 user 0 (LEVI 52, high while queue 0 holds a message) and
 * GPIO0 pin 0 (LEVI 116). An edge on one pin sends only that pin's event,
 * also while the other pin is high.
 */
static void test_levi_independent(void)
{
    const Inta *ia = &ia_main;

    start();
    gpio_levi(0, 0);
    imap(ia, 64, 9, 1);
    imap(ia, 65, 9, 2);
    wr64(LEVI_MAP(ia, 52), RISING | 64);
    wr64(LEVI_MAP(ia, 116), RISING | 65);
    wr32(MBOX(0) + MBOX_IRQENABLE_SET(0), 1);       /* NEWMSG queue 0 */
    wr32(MBOX(0) + MBOX_MESSAGE(0), 0x1234);
    g_assert_cmphex(status(ia, 9), ==, 1ULL << 1);
    wr64(VINT(ia, 9) + STATUS_CLEAR, ~0ULL);
    pulse_main();                                   /* LEVI 52 still high */
    g_assert_cmphex(status(ia, 9), ==, 1ULL << 2);
    wr64(VINT(ia, 9) + STATUS_CLEAR, ~0ULL);
    g_assert_cmphex(rd32(MBOX(0) + MBOX_MESSAGE(0)), ==, 0x1234);
    g_assert_cmphex(status(ia, 9), ==, 0);          /* a fall sends nothing */
    wr32(MBOX(0) + MBOX_MESSAGE(0), 0x5678);
    g_assert_cmphex(status(ia, 9), ==, 1ULL << 1);
    stop();
}

/*
 * one pin per source (appendix interrupt inputs): NAVSS0_MAILBOX_0
 * users 0 and 1 on LEVI 52 and 53, NAVSS0_MAILBOX_1 user 0 on LEVI 56,
 * GPIOMUX_INTRTR0 output 17 (GPIO0 bank 1) on LEVI 117: each source
 * reaches its own pin only.
 */
static void test_levi_sources(void)
{
    const Inta *ia = &ia_main;
    static const uint32_t levi[] = { 52, 53, 56, 117 };

    start();
    gpio_levi(16, 1);
    for (int i = 0; i < 4; i++) {
        imap(ia, 80 + i, 10, i);
        wr64(LEVI_MAP(ia, levi[i]), RISING | (80 + i));
    }
    wr32(MBOX(0) + MBOX_IRQENABLE_SET(0), 1);       /* user 0: queue 0 */
    wr32(MBOX(0) + MBOX_IRQENABLE_SET(1), 1u << 2); /* user 1: queue 1 */
    wr32(MBOX(1) + MBOX_IRQENABLE_SET(0), 1);
    wr32(MBOX(0) + MBOX_MESSAGE(0), 1);
    g_assert_cmphex(status(ia, 10), ==, 1);
    wr64(VINT(ia, 10) + STATUS_CLEAR, ~0ULL);
    wr32(MBOX(0) + MBOX_MESSAGE(1), 2);
    g_assert_cmphex(status(ia, 10), ==, 2);
    wr64(VINT(ia, 10) + STATUS_CLEAR, ~0ULL);
    wr32(MBOX(1) + MBOX_MESSAGE(0), 3);
    g_assert_cmphex(status(ia, 10), ==, 4);
    wr64(VINT(ia, 10) + STATUS_CLEAR, ~0ULL);
    gpio_pulse("/machine/soc/main-gpio0", GPIO0, 16);
    g_assert_cmphex(status(ia, 10), ==, 8);
    stop();
}

/* ======================= status bits (10.2.7.2.2.2, 10.2.7.2.2.5) ========== */

/*
 * an event changes only the bit its IMAP entry names: the other bits
 * of that VINT and the neighbouring VINTs keep their state; the bit is set
 * with its enable 0 (STATUSM shows only enabled bits).
 */
static void test_steer_one_bit(void)
{
    const Inta *ia = &ia_main;
    const uint64_t pat = 0x5555555555555555ULL;

    start();
    gpio_levi(0, 0);
    wr64(VINT(ia, 29) + STATUS_SET, pat);
    wr64(VINT(ia, 31) + STATUS_SET, pat);
    wr64(VINT(ia, 30) + STATUS_SET, 0x00000000ffff0001ULL);
    wr64(VINT(ia, 30) + ENABLE_SET, 1);
    imap(ia, 66, 30, 63);
    wr64(LEVI_MAP(ia, 116), RISING | 66);
    pulse_main();
    g_assert_cmphex(status(ia, 30), ==, 0x80000000ffff0001ULL);
    g_assert_cmphex(rd64(VINT(ia, 30) + STATUSM), ==, 1);
    g_assert_cmphex(status(ia, 29), ==, pat);
    g_assert_cmphex(status(ia, 31), ==, pat);
    stop();
}

/*
 * a local event (L2G) sends up events only: its bit stays set
 * after the pin falls; STATUS_CLEAR clears it and the next edge sets it
 * again.
 */
static void test_up_only_source(void)
{
    const Inta *ia = &ia_main;

    start();
    gpio_levi(0, 0);
    imap(ia, 67, 31, 7);
    wr64(LEVI_MAP(ia, 116), RISING | 67);
    qtest_set_irq_in(qts, "/machine/soc/main-gpio0", NULL, 0, 1);
    g_assert_cmphex(status(ia, 31), ==, 1ULL << 7);
    qtest_set_irq_in(qts, "/machine/soc/main-gpio0", NULL, 0, 0);
    wr32(GPIO0 + GPIO_INTSTAT01, 1);                /* the pin's event gone */
    g_assert_cmphex(status(ia, 31), ==, 1ULL << 7);
    wr64(VINT(ia, 31) + STATUS_CLEAR, 1ULL << 7);
    g_assert_cmphex(status(ia, 31), ==, 0);
    pulse_main();
    g_assert_cmphex(status(ia, 31), ==, 1ULL << 7);
    stop();
}

/*
 * the VINT output (VINTR_PEND, here NAVSS0_INTR_0 input 40 routed to
 * output 9) follows event-driven status: a ring's up event to an enabled
 * bit raises it, the ring's down event drops it.
 */
static void test_vint_out_events(void)
{
    const Inta *ia = &ia_main;

    start();
    qtest_irq_intercept_out(qts, NAVSS_IR_QOM);
    route(NAVSS_IR, 9, 40);
    imap(ia, 4000, 40, 5);
    wr64(VINT(ia, 40) + ENABLE_SET, 1ULL << 5);
    ring_setup(&ra_main, 600, MEM, ES4, 4000);
    g_assert_false(qtest_get_irq(qts, 9));
    push(&ra_main, 600, 1);
    g_assert_true(qtest_get_irq(qts, 9));
    pop(&ra_main, 600);
    g_assert_false(qtest_get_irq(qts, 9));
    stop();
}

/* ======================= global events (10.2.7.1, 10.2.7.2, 10.2.1.3) ===== */

/*
 * a global event is a number: a ring whose RING_EVENT is 70 and a
 * local event whose LEVI_MAP names 70 both act through IMAP_70.
 */
static void test_global_event_number(void)
{
    const Inta *ia = &ia_main;

    start();
    gpio_levi(0, 0);
    imap(ia, 70, 42, 3);
    ring_setup(&ra_main, 600, MEM, ES4, 70);
    push(&ra_main, 600, 1);
    g_assert_cmphex(status(ia, 42), ==, 1ULL << 3);
    pop(&ra_main, 600);
    g_assert_cmphex(status(ia, 42), ==, 0);
    wr64(LEVI_MAP(ia, 116), RISING | 70);
    pulse_main();
    g_assert_cmphex(status(ia, 42), ==, 1ULL << 3);
    stop();
}

/*
 * the event offset picks the INTA and is removed: global event 10
 * is IMAP_10 of the main UDMASS INTA (EO 0), global event 16384 + 10 is
 * IMAP_10 of the MCU UDMASS INTA (EO 16384, TISCI J784S4 "Global
 * Events"); each ring's event ends in the INTA of its NAVSS as a state
 * that stays while the ring holds elements.
 * HW-VERIFY(dma): global events 16384-17919 (0x4000-0x47FF) are the MCU UDMASS INTA's source events, not NAVSS0_UDMASS_INTA_0's; TI: TRM 10.2.1.3.1.1 gives "0x4000-0x47FF to NAVSS0_UDMASS_INTR_AGGR0, E# 0-0x7FF" as an example while TISCI 12.02.03 J784S4 "Global Events" gives 16384-17919 to MCU_NAVSS0_UDMASS_INTA_0 and Table 10-100 the main INTA 4608 source events: TISCI is followed; check: set an MCU ring's RING_EVENT (0x28440000 + 0x100 r + 0x4C) to 0x4000 + k with MCU INTA IMAP_k (0x28560000 + 8 k) mapped, push one element and read MCU INTA VINT STATUS (0x2A700010 + 0x1000 v): the bit set means TISCI is right
 */
static void test_event_offset(void)
{
    start();
    imap(&ia_main, 10, 50, 1);
    imap(&ia_mcu, 10, 50, 2);
    ring_setup(&ra_main, 600, MEM, ES4, 10);
    ring_setup(&ra_mcu, 200, MEM + 0x10000, ES4, 16384 + 10);
    push(&ra_main, 600, 1);
    g_assert_cmphex(status(&ia_main, 50), ==, 1ULL << 1);
    g_assert_cmphex(status(&ia_mcu, 50), ==, 0);
    pop(&ra_main, 600);
    g_assert_cmphex(status(&ia_main, 50), ==, 0);
    push(&ra_mcu, 200, 1);
    push(&ra_mcu, 200, 2);
    g_assert_cmphex(status(&ia_mcu, 50), ==, 1ULL << 2);
    g_assert_cmphex(status(&ia_main, 50), ==, 0);
    pop(&ra_mcu, 200);
    g_assert_cmphex(status(&ia_mcu, 50), ==, 1ULL << 2);   /* still 1 left */
    pop(&ra_mcu, 200);
    g_assert_cmphex(status(&ia_mcu, 50), ==, 0);
    stop();
}

/*
 * TRM 10.2.1.3.1.2, Table 10-104: UDMAP0 receive ring 16 = ring 356,
 * up/down event 10, SB# 200 = VINT 3 bit 8, A72 interrupt 7 = NAVSS0_INTR_0
 * output 7. The table's four writes; the router's MUXCNTL also has
 * INT_ENABLE (bit 16, reset 0, sheet 168; TRM 9.3.1), which the table
 * leaves out: without it output 7 stays low.
 */
static void test_app_example(void)
{
    const Inta *ia = &ia_main;

    start();
    qtest_irq_intercept_out(qts, NAVSS_IR_QOM);
    ring_setup(&ra_main, 356, MEM, ES4, 0xffff);
    wr32(ra_main.cfg + 0x100ULL * 356 + RING_EVENT, 10);     /* RING[356]_EVT */
    wr64(IMAP(ia, 10), 0x308);                               /* ENTRY[10]_INTMAP */
    wr64(VINT(ia, 3) + ENABLE_SET, 0x100);                   /* VINT[3]_ENABLE_SET */
    wr32(MUXCNTL(NAVSS_IR, 7), 3);                           /* INTERRUPT_CONTROL[7] */
    push(&ra_main, 356, 0xabc);
    g_assert_cmphex(status(ia, 3), ==, 0x100);
    g_assert_false(qtest_get_irq(qts, 7));
    wr32(MUXCNTL(NAVSS_IR, 7), 3 | INT_ENABLE);
    g_assert_true(qtest_get_irq(qts, 7));
    pop(&ra_main, 356);
    g_assert_cmphex(status(ia, 3), ==, 0);
    g_assert_false(qtest_get_irq(qts, 7));
    stop();
}

/*
 * the blocks of NAVSS0 (10.2.1.1: UDMASS, MODSS, NBSS, VirtSS) answer
 * at their Table 2-1 addresses with their workbook ID values.
 */
static void test_navss_blocks(void)
{
    static const struct { const char *what; uint64_t a; uint32_t id; } b[] = {
        { "NAVSS0_UDMAP_0 REVISION",         0x31150000ULL, 0x4e5a5a02 },
        { "NAVSS0_RINGACC_0 GCFG REVISION",  0x31160000ULL, 0x663c0101 },
        { "NAVSS0_TIMERMGR_0 PID",           0x30e80000ULL, 0x66f82901 },
        { "NAVSS0_TIMERMGR_1 PID",           0x30e81000ULL, 0x66f82901 },
        { "NAVSS0_PROXY_0 PID",              0x31120000ULL, 0x66349100 },
        { "NAVSS0_SEC_PROXY_0 PID",          0x31140000ULL, 0x66367100 },
        { "NAVSS0_MODSS_INTA_0 REVISION",    0x30800000ULL, 0x66961101 },
        { "NAVSS0_MODSS_INTA_1 REVISION",    0x30801000ULL, 0x66961101 },
        { "NAVSS0_UDMASS_INTA_0 REVISION",   0x30802000ULL, 0x66961101 },
        { "NAVSS0_INTR_0 PID",               0x310e0000ULL, 0x66948100 },
        { "NAVSS0_MAILBOX_0 REVISION",       0x31f80000ULL, 0x66fca100 },
        { "NAVSS0_SPINLOCK_0 REVISION",      0x30e00000ULL, 0x66fa6100 },
        { "NAVSS0_NBSS_0 PID",               0x03710000ULL, 0x66382100 },
        { "NAVSS0_PVU_0 PID",                0x30f80000ULL, 0x66888100 },
        { "NAVSS0_PVU_1 PID",                0x30f81000ULL, 0x66888100 },
    };

    start();
    for (size_t i = 0; i < ARRAY_SIZE(b); i++) {
        uint32_t v = rd32(b[i].a);

        if (v != b[i].id) {
            g_test_message("%s at 0x%" PRIx64 ": 0x%08x", b[i].what, b[i].a, v);
        }
        g_assert_cmphex(v, ==, b[i].id);
    }
    stop();
}

/* ======================= 10.1.1.2-10.1.1.3: ring accelerator, proxy ======= */

/*
 * each access to a ring's window is one whole operation: two 8-byte
 * writes into the window of a 16-byte-element ring are two pushes, not
 * one element.
 */
static void test_ra_burst(void)
{
    start();
    ring_setup(&ra_main, 611, MEM, ES16, 0xffff);
    qtest_writeq(qts, ra_main.fifo + 0x1000ULL * 611 + 0x3f0, 0x1111111111111111ULL);
    g_assert_cmpuint(occ(&ra_main, 611), ==, 1);
    qtest_writeq(qts, ra_main.fifo + 0x1000ULL * 611 + 0x3f8, 0x2222222222222222ULL);
    g_assert_cmpuint(occ(&ra_main, 611), ==, 2);
    g_assert_cmphex(qtest_readq(qts, MEM), ==, 0x1111111111111111ULL);
    stop();
}

static void proxy_ctl(int p, uint32_t elsize, uint32_t mode, uint32_t ring)
{
    wr32(PROXY(p), (elsize << 24) | (mode << 16) | ring);
}

/*
 * in a read burst software reads the buffered element at any offset,
 * in any order and again; only the completion byte's read ends it, and the
 * queue gives up one element per burst.
 */
static void test_proxy_read_any(void)
{
    start();
    ring_setup(&ra_main, 612, MEM, ES32, 0xffff);
    proxy_ctl(12, ES32, 1, 612);                    /* tail push */
    for (int m = 0; m < 2; m++) {
        for (int w = 0; w < 4; w++) {
            qtest_writeq(qts, PX_DATA(12, 0x1e0 + 8 * w), 0x10 * (m + 1) + w);
        }
    }
    g_assert_cmpuint(occ(&ra_main, 612), ==, 2);
    proxy_ctl(12, ES32, 0, 612);                    /* head pop */
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1e8)), ==, 0x11);
    g_assert_cmpuint(occ(&ra_main, 612), ==, 1);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1e0)), ==, 0x10);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1f0)), ==, 0x12);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1e8)), ==, 0x11);
    g_assert_cmpuint(occ(&ra_main, 612), ==, 1);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1f8)), ==, 0x13);
    g_assert_cmpuint(occ(&ra_main, 612), ==, 1);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1e0)), ==, 0x20);  /* next */
    g_assert_cmpuint(occ(&ra_main, 612), ==, 0);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(12, 0x1f8)), ==, 0x23);
    g_assert_cmphex(rd32(PX_STATUS(12)), ==, 0);
    stop();
}

/*
 * a write burst open on one proxy thread and a read burst on another
 * at the same time: neither disturbs the other.
 */
static void test_proxy_two_threads(void)
{
    start();
    ring_setup(&ra_main, 613, MEM, ES16, 0xffff);
    ring_setup(&ra_main, 614, MEM + 0x1000, ES16, 0xffff);
    proxy_ctl(14, ES16, 1, 614);
    qtest_writeq(qts, PX_DATA(14, 0x1f0), 0x41);
    qtest_writeq(qts, PX_DATA(14, 0x1f8), 0x42);
    g_assert_cmpuint(occ(&ra_main, 614), ==, 1);
    proxy_ctl(13, ES16, 1, 613);
    proxy_ctl(14, ES16, 0, 614);
    qtest_writeq(qts, PX_DATA(13, 0x1f0), 0x31);    /* write burst open */
    g_assert_cmphex(qtest_readq(qts, PX_DATA(14, 0x1f0)), ==, 0x41);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(14, 0x1f8)), ==, 0x42);
    g_assert_cmpuint(occ(&ra_main, 614), ==, 0);
    g_assert_cmpuint(occ(&ra_main, 613), ==, 0);
    qtest_writeq(qts, PX_DATA(13, 0x1f8), 0x32);    /* completion */
    g_assert_cmpuint(occ(&ra_main, 613), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MEM), ==, 0x31);
    g_assert_cmphex(qtest_readq(qts, MEM + 8), ==, 0x32);
    g_assert_cmphex(rd32(PX_STATUS(13)), ==, 0);
    g_assert_cmphex(rd32(PX_STATUS(14)), ==, 0);
    stop();
}

/* ======== the statements left (TRM 10.2.7) ============== */

/*
 * 10.2.7.1.1: one INTA passes event status to more than one host: an
 * event steered to VINT 60 and one steered to VINT 61, the VINTs routed by
 * NAVSS0_INTR_0 to output 5 (A72 GIC, appendix interrupt outputs: 0-191)
 * and output 200 (R5FSS0_CORE0, 192-223): each event raises only its own
 * host's output, and the first one's down event leaves the other host's.
 */
static void test_vint_hosts(void)
{
    const Inta *ia = &ia_main;

    start();
    qtest_irq_intercept_out(qts, NAVSS_IR_QOM);
    route(NAVSS_IR, 5, 60);
    route(NAVSS_IR, 200, 61);
    imap(ia, 90, 60, 0);
    imap(ia, 91, 61, 0);
    wr64(VINT(ia, 60) + ENABLE_SET, 1);
    wr64(VINT(ia, 61) + ENABLE_SET, 1);
    ring_setup(&ra_main, 620, MEM, ES4, 90);
    ring_setup(&ra_main, 621, MEM + 0x1000, ES4, 91);
    push(&ra_main, 620, 1);
    g_assert_true(qtest_get_irq(qts, 5));
    g_assert_false(qtest_get_irq(qts, 200));
    push(&ra_main, 621, 1);
    g_assert_true(qtest_get_irq(qts, 200));
    pop(&ra_main, 620);
    g_assert_false(qtest_get_irq(qts, 5));
    g_assert_true(qtest_get_irq(qts, 200));
    pop(&ra_main, 621);
    g_assert_false(qtest_get_irq(qts, 200));
    stop();
}

/*
 * 10.2.7.1.1, 10.2.7.2.2.2: status an event set is handled
 * through the standard interrupt registers, as a bit software set is.
 * VINT 33: bit 5 set by a local event (GPIO0 pin 0, LEVI 116, an up-only
 * source), bit 9 by a STATUS_SET write. STATUS_SET and STATUS_CLEAR both
 * read the raw bits, enabled or not (sheet 213: "raw state (not
 * enabled/masked)"), STATUSM the enabled ones only (status AND enable);
 * ENABLE_CLEAR masks the event's bit like any other; a write of 1 to one
 * bit of STATUS_CLEAR clears that bit, the bits written 0 keep their state.
 */
static void test_status_standard(void)
{
    const Inta *ia = &ia_main;
    const uint64_t ev = 1ULL << 5, sw = 1ULL << 9;
    const uint64_t b = VINT(ia, 33);

    start();
    gpio_levi(0, 0);
    imap(ia, 92, 33, 5);
    wr64(LEVI_MAP(ia, 116), RISING | 92);
    pulse_main();
    wr64(b + STATUS_SET, sw);
    g_assert_cmphex(rd64(b + STATUS_SET), ==, ev | sw);
    g_assert_cmphex(rd64(b + STATUS_CLEAR), ==, ev | sw);
    g_assert_cmphex(rd64(b + STATUSM), ==, 0);
    wr64(b + ENABLE_SET, ev | sw);
    g_assert_cmphex(rd64(b + STATUSM), ==, ev | sw);
    wr64(b + ENABLE_CLEAR, ev);
    g_assert_cmphex(rd64(b + STATUSM), ==, sw);
    g_assert_cmphex(rd64(b + STATUS_CLEAR), ==, ev | sw);
    wr64(b + STATUS_CLEAR, ev);
    g_assert_cmphex(rd64(b + STATUS_SET), ==, sw);
    g_assert_cmphex(rd64(b + STATUSM), ==, sw);
    wr64(b + STATUS_CLEAR, sw);
    g_assert_cmphex(rd64(b + STATUS_CLEAR), ==, 0);
    g_assert_cmphex(rd64(b + STATUSM), ==, 0);
    stop();
}

/*
 * 10.2.7.2: the INTA turns event messages into a level-sensitive
 * pending bit: VINT 41 routed to NAVSS0_INTR_0 output 11, rings 623 and
 * 624 (events 93, 94) steered to its bits 0 and 1, both enabled. The
 * output rises with the first up event, stays high with the second and
 * with the first ring's down event (bit 1 still set), and falls with the
 * last down event.
 */
static void test_vint_level(void)
{
    const Inta *ia = &ia_main;

    start();
    qtest_irq_intercept_out(qts, NAVSS_IR_QOM);
    route(NAVSS_IR, 11, 41);
    imap(ia, 93, 41, 0);
    imap(ia, 94, 41, 1);
    wr64(VINT(ia, 41) + ENABLE_SET, 3);
    ring_setup(&ra_main, 623, MEM, ES4, 93);
    ring_setup(&ra_main, 624, MEM + 0x1000, ES4, 94);
    g_assert_false(qtest_get_irq(qts, 11));
    push(&ra_main, 623, 1);
    g_assert_true(qtest_get_irq(qts, 11));
    push(&ra_main, 624, 1);
    g_assert_true(qtest_get_irq(qts, 11));
    pop(&ra_main, 623);
    g_assert_cmphex(status(ia, 41), ==, 2);
    g_assert_true(qtest_get_irq(qts, 11));
    pop(&ra_main, 624);
    g_assert_cmphex(status(ia, 41), ==, 0);
    g_assert_false(qtest_get_irq(qts, 11));
    stop();
}

/*
 * 10.2.7.2.2.7: in rising-edge mode a local event pin counts its
 * rising edges. NAVSS0_MAILBOX_0 user 0 is LEVI 52 (appendix interrupt
 * inputs), high while queue 0 holds a message (NEWMSG0 enabled); LEVI_MAP_52
 * (MODE rising edge) sends to counter 10 (GEVT 36864 + 10). The first
 * message raises the pin: count 1; a second message while the pin stays
 * high adds nothing; reading both lowers the pin, and the next message is
 * the next edge: count 2.
 */
static void test_levi_edge_count(void)
{
    const Inta *ia = &ia_main;

    start();
    wr64(LEVI_MAP(ia, 52), RISING | (ia->gevt + 10));
    wr32(MBOX(0) + MBOX_IRQENABLE_SET(0), 1);
    wr32(MBOX(0) + MBOX_MESSAGE(0), 1);
    g_assert_cmphex(rd64(COUNT(ia, 10)), ==, 1);
    wr32(MBOX(0) + MBOX_MESSAGE(0), 2);
    g_assert_cmphex(rd64(COUNT(ia, 10)), ==, 1);
    g_assert_cmphex(rd32(MBOX(0) + MBOX_MESSAGE(0)), ==, 1);
    g_assert_cmphex(rd64(COUNT(ia, 10)), ==, 1);
    g_assert_cmphex(rd32(MBOX(0) + MBOX_MESSAGE(0)), ==, 2);
    g_assert_cmphex(rd64(COUNT(ia, 10)), ==, 1);
    wr32(MBOX(0) + MBOX_MESSAGE(0), 3);
    g_assert_cmphex(rd64(COUNT(ia, 10)), ==, 2);
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-inta-doc-behav/caps/vintr", test_caps_vintr);
    qtest_add_func("/j784s4-inta-doc-behav/caps/sevi", test_caps_sevi);
    qtest_add_func("/j784s4-inta-doc-behav/caps/gevi", test_caps_gevi);
    qtest_add_func("/j784s4-inta-doc-behav/caps/levi", test_caps_levi);
    qtest_add_func("/j784s4-inta-doc-behav/caps/mevi", test_caps_mevi);
    qtest_add_func("/j784s4-inta-doc-behav/gevi/map-disabled",
                   test_gevi_map_disabled);
    qtest_add_func("/j784s4-inta-doc-behav/gevi/ack", test_gevi_ack);
    qtest_add_func("/j784s4-inta-doc-behav/gevi/per-index",
                   test_gevi_per_index);
    qtest_add_func("/j784s4-inta-doc-behav/mcu/mcast-count",
                   test_mcu_mcast_count);
    qtest_add_func("/j784s4-inta-doc-behav/levi/independent",
                   test_levi_independent);
    qtest_add_func("/j784s4-inta-doc-behav/levi/sources", test_levi_sources);
    qtest_add_func("/j784s4-inta-doc-behav/status/one-bit", test_steer_one_bit);
    qtest_add_func("/j784s4-inta-doc-behav/status/up-only", test_up_only_source);
    qtest_add_func("/j784s4-inta-doc-behav/status/vint-out",
                   test_vint_out_events);
    qtest_add_func("/j784s4-inta-doc-behav/event/number",
                   test_global_event_number);
    qtest_add_func("/j784s4-inta-doc-behav/event/offset", test_event_offset);
    qtest_add_func("/j784s4-inta-doc-behav/navss/app-example",
                   test_app_example);
    qtest_add_func("/j784s4-inta-doc-behav/navss/blocks", test_navss_blocks);
    qtest_add_func("/j784s4-inta-doc-behav/ra/burst", test_ra_burst);
    qtest_add_func("/j784s4-inta-doc-behav/proxy/read-any",
                   test_proxy_read_any);
    qtest_add_func("/j784s4-inta-doc-behav/proxy/two-threads",
                   test_proxy_two_threads);
    qtest_add_func("/j784s4-inta-doc-behav/vint/hosts", test_vint_hosts);
    qtest_add_func("/j784s4-inta-doc-behav/status/standard-regs",
                   test_status_standard);
    qtest_add_func("/j784s4-inta-doc-behav/vint/level", test_vint_level);
    qtest_add_func("/j784s4-inta-doc-behav/levi/edge-count",
                   test_levi_edge_count);
    return g_test_run();
}
