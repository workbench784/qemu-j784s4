/*
 * J784S4 NAVSS behaviours of TRM SPRUJ52E 10.2.4 (ring accelerator),
 * 10.2.5 (proxy), 10.2.6 (secure proxy) and 10.2.7 (interrupt
 * aggregator) that the earlier lists had no case for: the rows R, P, S
 * and I of TRM 10.2.
 *
 * Written from TI's documents: the TRM sections each case names, Table
 * 2-1 (addresses), the register workbook J784S4_Registers_Public_20250808
 * (sheets 193, 201, 203, 213: offsets and fields), TISCI's J784S4 secure
 * proxy and firewall pages (thread allocation, firewall 4704) and the
 * appendix interrupt sheet (GPIOMUX output 16 -> UDMASS INTA LEVI 116).
 * Where TI leaves the result open, the case says HW-VERIFY.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- NAVSS0 / MCU NAVSS ring accelerator and proxy (Table 2-1) ---- */
typedef struct Nav {
    uint64_t ra_cfg, ra_rt, ra_fifo, ra_gcfg, px_tgt;
    uint32_t nrings, ring;      /* rings; a free ring for the cases */
} Nav;

static const Nav nav_main = {
    .ra_cfg = 0x31080000, .ra_rt = 0x3c000000, .ra_fifo = 0x38000000,
    .ra_gcfg = 0x31160000, .px_tgt = 0x33000000,
    .nrings = 1024, .ring = 600,
};

static const Nav nav_mcu = {
    .ra_cfg = 0x28440000, .ra_rt = 0x2b800000, .ra_fifo = 0x2b000000,
    .ra_gcfg = 0x285d0000, .px_tgt = 0x2a500000,
    .nrings = 286, .ring = 200,
};

/* monitors (sheet 201 RINGACC0_CFG_MON: 0x1000 a monitor; Table 2-1) */
#define MAIN_MON(m)     (0x32000000ULL + 0x1000ULL * (m))
#define MON_CONTROL     0x0
#define MON_QUEUE       0x4
#define MON_DATA0       0x8
#define MON_DATA1       0xc
#define MON_WATERMARK   3

#define GCFG_OVRFLOW    0x20
#define GCFG_ERROR_EVT  0x40
#define GCFG_ERROR_LOG  0x44
#define ERROR_LOG_PUSH  (1u << 31)

enum { QM_RING = 0, QM_MSG = 1, QM_CRED = 2 };
enum { ES4 = 0, ES8 = 1, ES16 = 2 };

/* scratch DDR; a 48-bit address nothing decodes (dma-indep's bus error) */
#define MEM(i)          (0x90000000ULL + (uint64_t)(i) * 0x2000)
#define NOWHERE         0xfff000000000ULL

/* ---- MAIN UDMASS INTA (sheet 213; Table 2-1) ---- */
#define INTA_IMAP       0x30940000ULL       /* + 8 * event */
#define INTA_VINT       0x33d00000ULL       /* + 0x1000 * vint */
#define INTA_GEVI_MAP   0x31040000ULL       /* + 0x20 * counter */
#define INTA_L2G        0x31100000ULL       /* + 0x20 * LEVI */
#define INTA_COUNT      0x33800000ULL       /* + 0x1000 * counter */
#define VINT_ENSET      0x00
#define VINT_ENCLR      0x08
#define VINT_STSET      0x10
#define VINT_STCLR      0x18
#define VINT_STATUSM    0x20
#define GEVT(j)         (36864 + (j))       /* TISCI: UDMASS INTA GEVT */
#define L2G_RISING      (1u << 31)

/* GPIO0 pin 0 -> GPIOMUX_INTRTR0 input 145 -> output 16 -> LEVI 116 */
#define GPIO0           0x00600000ULL
#define GPIO_BINTEN     0x08
#define GPIO_SET_RIS01  0x24
#define GPIO_INTSTAT01  0x34
#define GPIOMUX_MUX(j)  (0x00a00000ULL + 4 + 4 * (j))
#define MUX_INT_ENABLE  (1u << 16)
#define LEVI            116

/* ---- NAVSS0 secure proxy (sheets 203/204; Table 2-1) ---- */
#define SP_RT           0x32400000ULL
#define SP_SCFG         0x32800000ULL
#define SP_TARGET       0x32c00000ULL
#define SP_THR(t)       (0x1000ULL * (t))
#define SP_STATUS(t)    (SP_RT + SP_THR(t))
#define SP_THRESH(t)    (SP_RT + SP_THR(t) + 4)
#define SP_CTL(t)       (SP_SCFG + 0x1000 + SP_THR(t))
#define SP_EVT_MAP(t)   (SP_SCFG + 0x1004 + SP_THR(t))
#define SP_DST(t)       (SP_SCFG + 0x1008 + SP_THR(t))
#define SP_DATA(t, w)   (SP_TARGET + SP_THR(t) + 4 * (w))
#define SP_CUR(v)       ((v) & 0xff)
#define SP_OUT          300     /* in no TISCI allocation */
#define SP_RX           11      /* A72_2's response thread (inbound) */
#define SP_QUEUE        0x55
#define SP_EXT          0x90100000ULL   /* scratch DDR: BUFFER_L/H */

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

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }
static uint64_t rd64(uint64_t a) { return qtest_readq(qts, a); }
static void wr64(uint64_t a, uint64_t v) { qtest_writeq(qts, a, v); }

/* A debug read: the monitor's x, a CPU debug access (emudbg) */
static uint32_t debug_rd(uint64_t a)
{
    g_autofree char *out = qtest_hmp(qts, "x /1wx 0x%" PRIx64, a);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
}

/* ---- ring helpers (workbook sheet 201: CFG 0x100 apart, RT 0x1000) ---- */
static uint64_t r_cfg(const Nav *n, uint32_t r) { return n->ra_cfg + 0x100ULL * r; }
static uint64_t r_rt(const Nav *n, uint32_t r) { return n->ra_rt + 0x1000ULL * r; }
static uint64_t r_fifo(const Nav *n, uint32_t r) { return n->ra_fifo + 0x1000ULL * r; }

static void ring_setup(const Nav *n, uint32_t r, uint64_t ba, int mode,
                       int es, uint32_t count)
{
    wr(r_cfg(n, r) + 0x40, (uint32_t)ba);
    wr(r_cfg(n, r) + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(r_cfg(n, r) + 0x48, ((uint32_t)mode << 30) | ((uint32_t)es << 24) |
       count);
}

static uint32_t ring_occ(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x18); }
static uint32_t ring_indx(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x1c); }
static uint32_t ring_hwocc(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x20); }
static uint32_t ring_hwindx(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x24); }
static void ring_db(const Nav *n, uint32_t r, int cnt)
{
    wr(r_rt(n, r) + 0x10, (uint32_t)cnt & 0xff);
}

/* 4-byte elements, right justified in each 512-byte space (Table 10-121) */
static void push_tail(const Nav *n, uint32_t r, uint32_t v) { wr(r_fifo(n, r) + 0x3fc, v); }
static uint32_t pop_head(const Nav *n, uint32_t r) { return rd(r_fifo(n, r) + 0x1fc); }

/* ---- proxy helpers (10.2.5.2.2: 4 KB a proxy; 10.2.5.2.5 address) ---- */
static uint64_t px(const Nav *n, int p) { return n->px_tgt + 0x1000ULL * p; }

static void px_ctl(const Nav *n, int p, uint32_t q, int mode, int es)
{
    wr(px(n, p), ((uint32_t)es << 24) | ((uint32_t)mode << 16) | q);
}

static uint64_t px_data(const Nav *n, int p, int bytes, int word)
{
    return px(n, p) + 0x200 + 512 - bytes + 4 * word;
}

static uint32_t px_error(const Nav *n, int p) { return rd(px(n, p) + 4) >> 31; }

/* ---- INTA helpers ---- */
static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    wr64(INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    wr64(INTA_VINT + 0x1000ULL * v + VINT_ENSET, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (rd64(INTA_VINT + 0x1000ULL * v + VINT_STSET) >> b) & 1;
}

/* GPIO0 pin 0 rising edges reach UDMASS INTA LEVI 116 */
static void levi_setup(void)
{
    wr(GPIO0 + GPIO_BINTEN, 1);
    wr(GPIO0 + GPIO_SET_RIS01, 1);
    wr(GPIOMUX_MUX(16), 145);
    wr(GPIOMUX_MUX(16), 145 | MUX_INT_ENABLE);
}

static void levi_pulse(void)
{
    qtest_set_irq_in(qts, "/machine/soc/main-gpio0", NULL, 0, 1);
    qtest_set_irq_in(qts, "/machine/soc/main-gpio0", NULL, 0, 0);
    wr(GPIO0 + GPIO_INTSTAT01, 1);
}

/* ---- secure proxy: SCFG and RT are TIFS's (firewall 4704) ---- */
static void as_tifs(bool on)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", on);
}

static void tifs_wr(uint64_t a, uint32_t v)
{
    as_tifs(true);
    wr(a, v);
    as_tifs(false);
}

/*
 * TIFS's set-up of a queue between two threads (10.2.6.2.8 resource,
 * 10.2.6.2.2.1 credits): free outbound thread 300 with 3 credits on queue
 * 0x55, inbound thread 11 reading queue 0x55, 300's destination 11.
 */
static void sp_route(void)
{
    uint32_t ctl_rx = rd(SP_CTL(SP_RX));

    tifs_wr(SP_CTL(SP_OUT), (3u << 16) | SP_QUEUE);
    tifs_wr(SP_CTL(SP_RX), (ctl_rx & ~0xffffu) | SP_QUEUE);
    tifs_wr(SP_DST(SP_OUT), SP_RX);
}

/* Words 1..15 of a 64-byte message; the last holds the completion byte */
static void sp_send(int t, uint32_t first)
{
    for (int i = 1; i < 16; i++) {
        wr(SP_DATA(t, i), first + i - 1);
    }
}

/* ====================================================================
 * 10.2.4 Ring accelerator
 * ==================================================================== */

/*
 * TRM 10.2.4.1.4 Table 10-119 (RINGACC_RST): a reset leaves every ring
 * unconfigured (SIZE 0, occupancy 0), its event 0xFFFF, no error log
 * pending (the next bus error is captured).
 * HW-VERIFY(dma): a warm system reset asserts RINGACC_RST of NAVSS0_RINGACC0; TI: Table 10-119 names the module's hardware reset, the reset tree's sources are in the device's reset chapter; check: from U-Boot configure ring 600 (RM_RING_CFG), push one element, `reset`, then md 0x31086048 (RING_SIZE) and 0x3c258018 (RINGRT_OCC): 0 both
 */
static void test_ring_reset(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    wr(r_cfg(n, r) + 0x4c, 4000);
    push_tail(n, r, 0x11);
    push_tail(n, r, 0x22);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    ring_setup(n, r + 1, NOWHERE, QM_MSG, ES4, 8);
    push_tail(n, r + 1, 1);                 /* a bus error, logged */

    qtest_system_reset(qts);
    g_assert_cmphex(rd(r_cfg(n, r) + 0x48), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmphex(rd(r_cfg(n, r) + 0x4c), ==, 0xffff);
    push_tail(n, r, 0x33);                  /* unconfigured: no push */
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    /* no log pending: a new bus error is captured */
    ring_setup(n, r + 2, NOWHERE, QM_MSG, ES4, 8);
    push_tail(n, r + 2, 1);
    g_assert_cmphex(rd(n->ra_gcfg + GCFG_ERROR_LOG), ==,
                    ERROR_LOG_PUSH | (r + 2));
    stop();
}

/*
 * TRM 10.2.4.2.2.1.1 and Table 10-121: in ring mode software owns one
 * side of the ring (memory and doorbell); a write of the head space
 * (push to head) and a read of the tail space (pop from tail) are not
 * ring-mode operations: no push, no pop.
 */
static void test_ring_mode_one_side(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_RING, ES4, 8);
    qtest_writel(qts, MEM(0), 0x11111111);
    ring_db(n, r, 1);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    wr(r_fifo(n, r) + 0x1fc, 0xaa);         /* push to head */
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 4), ==, 0);
    g_assert_cmphex(rd(r_fifo(n, r) + 0x3fc), ==, 0);   /* pop from tail */
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 0);
    g_assert_cmphex(pop_head(n, r), ==, 0x11111111);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/*
 * TRM 10.2.4.2.2.1.2: in messaging mode the ring accelerator holds
 * the queue's state and software has no doorbell control: doorbell writes
 * of either sign leave occupancy and indices alone.
 */
static void test_ring_msg_doorbell_ignored(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 5);
    ring_db(n, r, 3);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 1);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    ring_db(n, r, -1);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmphex(pop_head(n, r), ==, 5);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/*
 * TRM 10.2.4.2.2.1.3 and 10.2.4.2.2.2: the credentials field is the
 * word just before the message's first word; in credentials mode a push
 * that covers it stores the producer's credentials with the element and
 * a pop that covers it returns them to the consumer.
 */
static void test_ring_credentials_word(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;
    uint64_t v;

    start();
    ring_setup(n, r, MEM(0), QM_CRED, ES4, 8);
    wr64(r_fifo(n, r) + 0x3f8, (0x1111ULL << 32) | 0xc0de0001);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    wr64(r_fifo(n, r) + 0x3f8, (0x2222ULL << 32) | 0xc0de0002);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    v = rd64(r_fifo(n, r) + 0x1f8);
    g_assert_cmphex(v, ==, (0x1111ULL << 32) | 0xc0de0001);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    v = rd64(r_fifo(n, r) + 0x1f8);
    g_assert_cmphex(v, ==, (0x2222ULL << 32) | 0xc0de0002);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/*
 * TRM 10.2.4.2.2.9: accesses must be whole 32-bit words; byte-partial
 * accesses are not supported in any mode.
 * HW-VERIFY(dma): an 8- or 16-bit write of a ring's tail FIFO window pushes nothing and an 8- or 16-bit read of its head window pops nothing (RINGRT_OCC and the indices unchanged); TI: TRM 10.2.4.2.2.9 says partial bytes are not supported, the result of such an access is not said; check: on a message-mode ring r with 4-byte elements, from the A72 strb to 0x380003FF + r*0x1000 and ldrb from 0x380001FF + r*0x1000 (after one word push), then read RINGRT_OCC at 0x3C000018 + r*0x1000: unchanged means the model is right (a bus error on the core is fine too)
 */
static void test_ring_subword_refused(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    qtest_writeb(qts, r_fifo(n, r) + 0x3ff, 0x11);
    qtest_writew(qts, r_fifo(n, r) + 0x3fe, 0x2222);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 0);
    push_tail(n, r, 0x33);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    qtest_readb(qts, r_fifo(n, r) + 0x1ff);
    qtest_readw(qts, r_fifo(n, r) + 0x1fe);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmphex(pop_head(n, r), ==, 0x33);
    stop();
}

/*
 * R18-R20, TRM 10.2.4.2.4: once a bus error is logged no other is captured
 * until ERROR_LOG is read (the read sends the down event); a read with no
 * log pending sends no down event; a peek captures no bus error, a legal
 * pop does. The error event (GCFG ERROR_EVT) is seen in the UDMASS INTA.
 * The bus error: a ring whose base no target decodes (as dma-indep
 * main/ring/bus-error, with its HW-VERIFY).
 */
static void test_ring_bus_error_hold(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring, e = 4010, v = 201, b = 3, log;

    start();
    inta_map(e, v, b);
    wr(n->ra_gcfg + GCFG_ERROR_EVT, e);
    ring_setup(n, r, NOWHERE, QM_MSG, ES4, 8);
    ring_setup(n, r + 1, NOWHERE, QM_MSG, ES4, 8);
    push_tail(n, r, 1);
    g_assert_true(inta_bit(v, b));
    push_tail(n, r + 1, 2);                 /* not captured: one pending */
    log = rd(n->ra_gcfg + GCFG_ERROR_LOG);
    g_assert_cmphex(log, ==, ERROR_LOG_PUSH | r);
    g_assert_false(inta_bit(v, b));         /* the read's down event */

    /* nothing pending: a read sends no down event */
    wr64(INTA_VINT + 0x1000ULL * v + VINT_STSET, 1ULL << b);
    rd(n->ra_gcfg + GCFG_ERROR_LOG);
    g_assert_true(inta_bit(v, b));
    wr64(INTA_VINT + 0x1000ULL * v + VINT_STCLR, 1ULL << b);

    /* a peek of ring r+1 (one element counted) captures none */
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 1);
    rd(r_fifo(n, r + 1) + 0x5fc);
    g_assert_false(inta_bit(v, b));
    /* a pop does: the log names ring r+1, a pop (PUSH 0) */
    rd(r_fifo(n, r + 1) + 0x1fc);
    g_assert_true(inta_bit(v, b));
    log = rd(n->ra_gcfg + GCFG_ERROR_LOG);
    g_assert_cmphex(log, ==, r + 1);
    stop();
}

/*
 * TRM 10.2.4.2.5.5: an overflow puts two elements on the overflow ring
 * (the data, then the full ring's number), which must have room for them;
 * an overflow it cannot hold is lost, and so is an overflow of the
 * overflow ring itself.
 */
static void test_ring_overflow_lost(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring, q = n->ring + 1;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 2);
    ring_setup(n, q, MEM(1), QM_MSG, ES4, 2);
    wr(n->ra_gcfg + GCFG_OVRFLOW, q);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    push_tail(n, q, 0x77);                  /* room for one element only */
    push_tail(n, r, 0xc);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_cmphex(pop_head(n, q), ==, 0x77);

    push_tail(n, r, 0xd);                   /* room for both now */
    g_assert_cmpuint(ring_occ(n, q), ==, 2);
    push_tail(n, q, 0xe);                   /* the overflow ring is full */
    g_assert_cmpuint(ring_occ(n, q), ==, 2);
    g_assert_cmphex(pop_head(n, q), ==, 0xd);
    g_assert_cmphex(pop_head(n, q), ==, r);
    g_assert_cmpuint(ring_occ(n, q), ==, 0);
    stop();
}

/*
 * TRM 10.2.4.2.4 and 10.2.4.2.5.6: an emudbg read (here the monitor's
 * x, a CPU debug access) does not update the ring state and captures no
 * bus error. What it returns: HW-VERIFY in hw/dma/ti-k3-ringacc.c (the
 * element a pop would return).
 */
static void test_ring_debug_read(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring, e = 4011, v = 201, b = 4;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    g_assert_cmphex(debug_rd(r_fifo(n, r) + 0x1fc), ==, 0xa);
    g_assert_cmphex(debug_rd(r_fifo(n, r) + 0x1fc), ==, 0xa);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    g_assert_cmphex(pop_head(n, r), ==, 0xb);

    inta_map(e, v, b);
    wr(n->ra_gcfg + GCFG_ERROR_EVT, e);
    ring_setup(n, r + 1, NOWHERE, QM_MSG, ES4, 8);
    push_tail(n, r + 1, 1);                 /* a bus error */
    rd(n->ra_gcfg + GCFG_ERROR_LOG);        /* read out: none pending */
    g_assert_false(inta_bit(v, b));
    debug_rd(r_fifo(n, r + 1) + 0x1fc);
    g_assert_false(inta_bit(v, b));
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 1);
    stop();
}

/*
 * TRM 10.2.4.2.2.1.5 and Table 10-121: every mode but ring mode has
 * the peek; a read of a ring-mode ring's peek-head space (0x400-0x5FF)
 * pops nothing and moves nothing (what data it returns TI does not say,
 * so the case does not look at it); a messaging-mode ring peeks there.
 */
static void test_ring_mode_no_peek(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_RING, ES4, 8);
    qtest_writel(qts, MEM(0), 0x11111111);
    ring_db(n, r, 1);
    rd(r_fifo(n, r) + 0x5fc);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 1);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 0);
    g_assert_cmpuint(ring_indx(n, r), ==, 1);
    g_assert_cmphex(pop_head(n, r), ==, 0x11111111);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);

    ring_setup(n, r + 1, MEM(1), QM_MSG, ES4, 8);
    push_tail(n, r + 1, 0x22);
    g_assert_cmphex(rd(r_fifo(n, r + 1) + 0x5fc), ==, 0x22);
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 1);
    stop();
}

/*
 * TRM 10.2.4.2.2.1.6: in ring mode INDX follows the doorbells for a
 * ring of either direction: a ring software fills (doorbell +n) and one
 * the bus side fills and software empties (doorbell -n) both move INDX
 * on by n; the bus side's pushes move HWINDX only.
 */
static void test_ring_indx_either_direction(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_RING, ES8, 8);
    ring_db(n, r, 3);                       /* software produced 3 */
    g_assert_cmpuint(ring_indx(n, r), ==, 3);
    g_assert_cmpuint(ring_occ(n, r), ==, 3);

    ring_setup(n, r + 1, MEM(1), QM_RING, ES4, 8);
    push_tail(n, r + 1, 0xa);
    push_tail(n, r + 1, 0xb);
    push_tail(n, r + 1, 0xc);
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 3);
    g_assert_cmpuint(ring_hwindx(n, r + 1), ==, 3);
    g_assert_cmpuint(ring_indx(n, r + 1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MEM(1)), ==, 0xa);
    ring_db(n, r + 1, -2);                  /* software consumed 2 */
    g_assert_cmpuint(ring_indx(n, r + 1), ==, 2);
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 1);
    g_assert_cmpuint(ring_hwindx(n, r + 1), ==, 3);
    stop();
}

/*
 * TRM 10.2.4.2.2.7/8: in messaging mode a push moves the write
 * index (HWINDX) and both occupancies, a pop the read index (INDX) and
 * both occupancies, when the operation is processed (RINGRT OCC and
 * HWOCC, sheet 201).
 */
static void test_ring_msg_occupancies(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 1);
    push_tail(n, r, 2);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 2);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 2);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmphex(pop_head(n, r), ==, 1);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 1);
    g_assert_cmpuint(ring_indx(n, r), ==, 1);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 2);
    stop();
}

/*
 * TRM 10.2.4.2.5.2: after set-up (MON_QUEUE and MON_CONTROL mode 3)
 * both watermarks start at the queue's current element count; a new
 * set-up on another queue loads that queue's count.
 */
static void test_ring_mon_watermark_load(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;
    uint64_t m = MAIN_MON(9);

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 1);
    push_tail(n, r, 2);
    push_tail(n, r, 3);
    wr(m + MON_QUEUE, r);
    wr(m + MON_CONTROL, 0xffff0000 | MON_WATERMARK);
    g_assert_cmpuint(rd(m + MON_DATA0), ==, 3);
    g_assert_cmpuint(rd(m + MON_DATA1), ==, 3);

    ring_setup(n, r + 1, MEM(1), QM_MSG, ES4, 8);
    push_tail(n, r + 1, 4);
    wr(m + MON_QUEUE, r + 1);
    g_assert_cmpuint(rd(m + MON_DATA0), ==, 1);
    g_assert_cmpuint(rd(m + MON_DATA1), ==, 1);
    stop();
}

/* ====================================================================
 * 10.2.5 Proxy
 * ==================================================================== */

/*
 * TRM 10.2.5.1.2 Table 10-126 and 10.2.5.2.9: the NAVSS0 proxy's target
 * has 1024 channels, the MCU proxy's 286; a channel beyond them is an
 * illegal target, a proxy error; a channel within them works.
 */
static void test_proxy_illegal_target(const void *data)
{
    const Nav *n = data;

    start();
    px_ctl(n, 9, n->nrings, 1, ES4);
    wr(px_data(n, 9, 4, 0), 1);
    g_assert_cmpuint(px_error(n, 9), ==, 1);
    wr(px(n, 9) + 4, 0);
    g_assert_cmpuint(px_error(n, 9), ==, 0);
    ring_setup(n, n->ring, MEM(0), QM_MSG, ES4, 8);
    px_ctl(n, 9, n->ring, 1, ES4);
    wr(px_data(n, 9, 4, 0), 2);
    g_assert_cmpuint(px_error(n, 9), ==, 0);
    g_assert_cmpuint(ring_occ(n, n->ring), ==, 1);
    g_assert_cmphex(pop_head(n, n->ring), ==, 2);
    stop();
}

/*
 * TRM 10.2.5.1.4 Table 10-127 (PROXY_RST): a reset takes every proxy
 * back to idle with no error: a proxy left in the middle of a message
 * takes a new PROXY_CTL and a whole new message without an error.
 * HW-VERIFY(dma): a warm system reset asserts PROXY_RST of NAVSS0_PROXY0 (proxies idle, PROXY_STATUS 0, PROXY_CTL 0); TI: Table 10-127 names the module's hardware reset, the reset tree is not in 10.2.5; check: from U-Boot write PROXY_CTL of proxy 10 (0x3300A000) and one data word, `reset`, then md 0x3300A000 2 (both 0)
 */
static void test_proxy_reset(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 10, r, 1, ES16);
    wr(px_data(n, 10, 16, 0), 1);           /* write state */
    px_ctl(n, 11, n->nrings, 1, ES4);
    wr(px_data(n, 11, 4, 0), 1);            /* error */
    g_assert_cmpuint(px_error(n, 11), ==, 1);

    qtest_system_reset(qts);
    g_assert_cmphex(rd(px(n, 10)), ==, 0);
    g_assert_cmphex(rd(px(n, 11) + 4), ==, 0);
    ring_setup(n, r + 1, MEM(1), QM_MSG, ES16, 8);
    px_ctl(n, 10, r + 1, 1, ES16);
    for (int i = 0; i < 4; i++) {
        wr(px_data(n, 10, 16, i), 0x50 + i);
    }
    g_assert_cmpuint(px_error(n, 10), ==, 0);
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 1);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, MEM(1) + 4 * i), ==, 0x50 + i);
    }
    stop();
}

/*
 * TRM 10.2.5.2.6.1: a write to an already written place of the message
 * overwrites it; the final byte sends what the buffer then holds.
 */
static void test_proxy_overwrite(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 12, r, 1, ES16);
    wr(px_data(n, 12, 16, 0), 1);
    wr(px_data(n, 12, 16, 1), 2);
    wr(px_data(n, 12, 16, 0), 0x99);
    wr(px_data(n, 12, 16, 2), 3);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    wr(px_data(n, 12, 16, 3), 4);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(px_error(n, 12), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MEM(0)), ==, 0x99);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 4), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 8), ==, 3);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 12), ==, 4);
    stop();
}

/*
 * TRM 10.2.5.2.6.1 and .2: the proxy stores a write's enabled bytes at
 * their place in the buffer, so 1- and 2-byte writes build a message (a
 * byte written twice keeps the last value) and a 1-byte write of the last
 * byte sends it; 1- and 2-byte reads return the accessed bytes, and the
 * read covering the last byte ends the message.
 */
static void test_proxy_byte_enables(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;
    uint64_t d;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 16, r, 1, ES16);
    d = px_data(n, 16, 16, 0);
    qtest_writeb(qts, d + 0, 0x11);
    qtest_writeb(qts, d + 1, 0x22);
    qtest_writew(qts, d + 2, 0x4433);
    wr(d + 4, 0x88776655);
    qtest_writew(qts, d + 8, 0xaa99);
    qtest_writeb(qts, d + 10, 0xbb);
    qtest_writeb(qts, d + 11, 0xcc);
    qtest_writeb(qts, d + 1, 0x2f);         /* overwrites one byte only */
    qtest_writew(qts, d + 12, 0xeedd);
    qtest_writeb(qts, d + 14, 0xff);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    qtest_writeb(qts, d + 15, 0x01);        /* the last byte: one push */
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmpuint(px_error(n, 16), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MEM(0)), ==, 0x44332f11);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 4), ==, 0x88776655);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 8), ==, 0xccbbaa99);
    g_assert_cmphex(qtest_readl(qts, MEM(0) + 12), ==, 0x01ffeedd);

    px_ctl(n, 17, r, 0, ES16);
    d = px_data(n, 17, 16, 0);
    g_assert_cmphex(qtest_readb(qts, d + 0), ==, 0x11);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmphex(qtest_readw(qts, d + 2), ==, 0x4433);
    g_assert_cmphex(qtest_readb(qts, d + 1), ==, 0x2f);
    g_assert_cmphex(qtest_readl(qts, d + 4), ==, 0x88776655);
    g_assert_cmphex(qtest_readb(qts, d + 11), ==, 0xcc);
    g_assert_cmphex(qtest_readw(qts, d + 14), ==, 0x01ff);  /* ends it */
    g_assert_cmpuint(px_error(n, 17), ==, 0);
    /* idle again: a write now is a new message, no direction error */
    wr(d + 12, 0x5);
    g_assert_cmpuint(px_error(n, 17), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    stop();
}

/*
 * TRM 10.2.5.2.9: an access to a reserved place of a proxy's 4 KB is
 * no proxy error, it behaves as a reserved register (writes ignored,
 * reads 0), also in the middle of a message.
 */
static void test_proxy_reserved(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 13, r, 1, ES16);
    wr(px_data(n, 13, 16, 0), 1);
    wr(px(n, 13) + 0x100, 0xffffffff);
    g_assert_cmphex(rd(px(n, 13) + 0x100), ==, 0);
    g_assert_cmphex(rd(px(n, 13) + 0x8), ==, 0);
    wr(px(n, 13) + 0x800, 5);
    g_assert_cmphex(rd(px(n, 13) + 0x800), ==, 0);
    g_assert_cmpuint(px_error(n, 13), ==, 0);
    wr(px_data(n, 13, 16, 1), 2);
    wr(px_data(n, 13, 16, 2), 3);
    wr(px_data(n, 13, 16, 3), 4);
    g_assert_cmpuint(px_error(n, 13), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, MEM(0) + 4 * i), ==, 1 + i);
    }
    stop();
}

/*
 * TRM 10.2.5.2.10: a debug read (emudbg; here the monitor's x)
 * just reads the proxy's buffer and never makes a target read: idle, it
 * pops nothing; in the middle of a read it returns the buffer and the
 * message goes on as before. The place of the data: HW-VERIFY in
 * hw/dma/ti-k3-ringacc.c.
 */
static void test_proxy_debug_read(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 14, r, 1, ES16);
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 4; i++) {
            wr(px_data(n, 14, 16, i), 0x10 * (k + 1) + i);
        }
    }
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    px_ctl(n, 15, r, 0, ES16);
    debug_rd(px_data(n, 15, 16, 0));        /* idle: no target read */
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmphex(rd(px_data(n, 15, 16, 0)), ==, 0x10);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(debug_rd(px_data(n, 15, 16, 1)), ==, 0x11);
    g_assert_cmphex(debug_rd(px_data(n, 15, 16, 3)), ==, 0x13);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(rd(px_data(n, 15, 16, 1)), ==, 0x11);
    g_assert_cmphex(rd(px_data(n, 15, 16, 2)), ==, 0x12);
    g_assert_cmphex(rd(px_data(n, 15, 16, 3)), ==, 0x13);
    g_assert_cmpuint(px_error(n, 15), ==, 0);
    g_assert_cmphex(rd(px_data(n, 15, 16, 0)), ==, 0x20);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/*
 * TRM 10.2.5.2.9: each proxy has its own error status bit
 * (PROXY_STATUS ERROR, sheet 193): an error of one proxy leaves the
 * others' bits clear and the others working.
 */
static void test_proxy_status_per_proxy(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 20, n->nrings, 1, ES4);       /* an illegal target */
    wr(px_data(n, 20, 4, 0), 1);
    g_assert_cmpuint(px_error(n, 20), ==, 1);
    g_assert_cmpuint(px_error(n, 19), ==, 0);
    g_assert_cmpuint(px_error(n, 21), ==, 0);
    px_ctl(n, 21, r, 1, ES16);
    for (int i = 0; i < 4; i++) {
        wr(px_data(n, 21, 16, i), 0x210 + i);
    }
    g_assert_cmpuint(px_error(n, 21), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MEM(0)), ==, 0x210);
    g_assert_cmpuint(px_error(n, 20), ==, 1);
    stop();
}

/*
 * TRM 10.2.5.2.10: a debug read (emudbg; the monitor's x) returns
 * no bus error and puts the proxy in no error, also where a normal read
 * is a proxy error (a channel beyond the target's, 10.2.5.2.9).
 */
static void test_proxy_debug_read_no_error(void)
{
    const Nav *n = &nav_main;

    start();
    px_ctl(n, 22, n->nrings, 1, ES4);
    debug_rd(px_data(n, 22, 4, 0));         /* asserts a value came back */
    g_assert_cmpuint(px_error(n, 22), ==, 0);
    rd(px_data(n, 22, 4, 0));
    g_assert_cmpuint(px_error(n, 22), ==, 1);
    debug_rd(px_data(n, 22, 4, 0));
    stop();
}

/*
 * TRM 10.2.5.2.5: changing PROXY_CTL in the middle of a message is
 * a proxy error, the mode (tail -> head) and the element size (16 -> 8
 * bytes) as much as the channel: PROXY_STATUS ERROR set,
 * nothing reaches the ring.
 */
static void test_proxy_ctl_change_error(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->ring;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 23, r, 1, ES16);
    wr(px_data(n, 23, 16, 0), 1);           /* write state */
    px_ctl(n, 23, r, 0, ES16);              /* mode: head */
    wr(px_data(n, 23, 16, 1), 2);
    g_assert_cmpuint(px_error(n, 23), ==, 1);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);

    px_ctl(n, 24, r, 1, ES16);
    wr(px_data(n, 24, 16, 0), 1);
    px_ctl(n, 24, r, 1, ES8);               /* element size: 8 bytes */
    wr(px_data(n, 24, 8, 0), 2);
    g_assert_cmpuint(px_error(n, 24), ==, 1);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* ====================================================================
 * 10.2.6 Secure proxy
 * ==================================================================== */

/*
 * TRM 10.2.6.2.2.2: data written to the message's first word (the
 * private word) is ignored; the receiver's first word names the source
 * thread.
 */
static void test_sp_private_word_ignored(void)
{
    start();
    sp_route();
    wr(SP_DATA(SP_OUT, 0), 0xdeadbeef);
    g_assert_cmphex(rd(SP_STATUS(SP_OUT)) >> 31, ==, 0);
    sp_send(SP_OUT, 0x1000);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 0)), ==, SP_OUT);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x1000);
    rd(SP_DATA(SP_RX, 15));
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

/*
 * TRM 10.2.6.2.6.1: a write to an already written place of the message
 * overwrites it.
 */
static void test_sp_overwrite(void)
{
    start();
    sp_route();
    wr(SP_DATA(SP_OUT, 1), 0x1111);
    wr(SP_DATA(SP_OUT, 1), 0x2222);
    for (int i = 2; i < 16; i++) {
        wr(SP_DATA(SP_OUT, i), 0x3000 + i);
    }
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x2222);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 2)), ==, 0x3002);
    rd(SP_DATA(SP_RX, 15));
    stop();
}

/*
 * TRM 10.2.6.2.2 and 10.2.6.2.6.3 (10.2.6.2.6.1): with SCFG
 * BUFFER_L/H programmed, each host write of a thread's data is a write
 * to the thread's slot of the external buffer (one 64-byte message per
 * thread, thread 300 at BUFFER + 300 * 64), and a completed message is
 * read whole from there for the target: a byte the host never wrote is
 * the buffer's earlier data, and a change made there before the
 * completion byte (software breaking the private-buffer rule) is what
 * the target gets.
 */
static void test_sp_ext_buffer_write(void)
{
    uint64_t slot = SP_EXT + SP_OUT * 64ULL;

    start();
    sp_route();
    tifs_wr(SP_SCFG + 0x0, (uint32_t)SP_EXT);     /* BUFFER_L */
    tifs_wr(SP_SCFG + 0x4, 0);                    /* BUFFER_H */
    wr(slot + 4 * 3, 0x33333333);                 /* earlier data */
    for (int i = 1; i < 15; i++) {
        if (i != 3) {
            wr(SP_DATA(SP_OUT, i), 0x4000 + i);
        }
    }
    qtest_writeb(qts, SP_DATA(SP_OUT, 4) + 1, 0xab);  /* one byte lane */
    g_assert_cmphex(rd(slot + 4 * 1), ==, 0x4001);
    g_assert_cmphex(rd(slot + 4 * 4), ==, 0xab04);
    g_assert_cmphex(rd(slot + 4 * 14), ==, 0x400e);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    wr(slot + 4 * 2, 0x22222222);                 /* changed in memory */
    wr(SP_DATA(SP_OUT, 15), 0x400f);              /* completion byte */
    g_assert_cmphex(rd(slot + 4 * 15), ==, 0x400f);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    tifs_wr(SP_SCFG + 0x0, 0);                    /* read side as before */
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x4001);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 2)), ==, 0x22222222);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 3)), ==, 0x33333333);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 4)), ==, 0xab04);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 15)), ==, 0x400f);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

/*
 * TRM 10.2.6.2.6.2 and 10.2.6.2.6.3: the first read of an inbound
 * thread fetches its message and writes it whole to the thread's slot of
 * the external buffer (thread 11 at BUFFER + 11 * 64, word 0 SRC_THR);
 * the host's reads are served from there until the completion byte, and
 * the next message is written there on its own first read.
 */
static void test_sp_ext_buffer_read(void)
{
    uint64_t slot = SP_EXT + SP_RX * 64ULL;

    start();
    sp_route();
    sp_send(SP_OUT, 0x5000);
    sp_send(SP_OUT, 0x6000);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 2);
    for (int i = 0; i < 16; i++) {
        wr(slot + 4 * i, 0xeeeeeeee);
    }
    tifs_wr(SP_SCFG + 0x0, (uint32_t)SP_EXT);     /* BUFFER_L */
    g_assert_cmphex(rd(slot + 4 * 1), ==, 0xeeeeeeee); /* not before */
    g_assert_cmphex(rd(SP_DATA(SP_RX, 0)) & 0x3ff, ==, SP_OUT);
    g_assert_cmphex(rd(slot) & 0x3ff, ==, SP_OUT);
    for (int i = 1; i < 16; i++) {
        g_assert_cmphex(rd(slot + 4 * i), ==, 0x5000 + i - 1);
    }
    wr(slot + 4 * 5, 0x55555555);                 /* changed in memory */
    g_assert_cmphex(rd(SP_DATA(SP_RX, 5)), ==, 0x55555555);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 6)), ==, 0x5005);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 15)), ==, 0x500e);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_cmphex(rd(slot + 4 * 5), ==, 0x55555555); /* not yet */
    g_assert_cmphex(rd(SP_DATA(SP_RX, 5)), ==, 0x6004);
    g_assert_cmphex(rd(slot + 4 * 5), ==, 0x6004);
    rd(SP_DATA(SP_RX, 15));
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

/*
 * TRM 10.2.6.2.10: an outbound thread's threshold event is produced
 * while at least THR_CNT messages may be written (its credits); THR_CNT 0
 * gives none. THR_EVT (SCFG EVT_MAP 15:0) seen in the UDMASS INTA.
 */
static void test_sp_thr_outbound(void)
{
    uint32_t e = 4012, v = 202, b = 7;

    start();
    sp_route();
    inta_map(e, v, b);
    tifs_wr(SP_EVT_MAP(SP_OUT), 0xffff0000 | e);
    g_assert_false(inta_bit(v, b));         /* THR_CNT 0: no event */
    tifs_wr(SP_THRESH(SP_OUT), 3);          /* 3 credits: reached */
    g_assert_true(inta_bit(v, b));
    sp_send(SP_OUT, 0x100);                 /* 2 credits left */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 2);
    g_assert_false(inta_bit(v, b));
    rd(SP_DATA(SP_RX, 15));                 /* read: the credit returns */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 3);
    g_assert_true(inta_bit(v, b));
    tifs_wr(SP_THRESH(SP_OUT), 0);
    g_assert_false(inta_bit(v, b));
    stop();
}

/*
 * TRM 10.2.6.2.2.2 (several producers on one queue, 10.2.6.1.1):
 * reading a new message, the proxy gives the credit back to the thread
 * the message's private word names. Free outbound threads 300 (3
 * credits) and 301 (2 credits) both send to queue 0x55, read on inbound
 * thread 11: each completed read returns the credit to that message's
 * own sender.
 */
static void test_sp_credit_to_source(void)
{
    start();
    sp_route();
    tifs_wr(SP_CTL(SP_OUT + 1), (2u << 16) | SP_QUEUE);
    tifs_wr(SP_DST(SP_OUT + 1), SP_RX);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT + 1))), ==, 2);
    sp_send(SP_OUT, 0x100);
    sp_send(SP_OUT + 1, 0x200);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 2);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 2);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT + 1))), ==, 1);

    g_assert_cmphex(rd(SP_DATA(SP_RX, 0)) & 0x3ff, ==, SP_OUT);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x100);
    rd(SP_DATA(SP_RX, 15));                 /* 300's message read */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 3);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT + 1))), ==, 1);

    g_assert_cmphex(rd(SP_DATA(SP_RX, 0)) & 0x3ff, ==, SP_OUT + 1);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x200);
    rd(SP_DATA(SP_RX, 15));                 /* 301's message read */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT + 1))), ==, 2);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 3);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

/* ====================================================================
 * 10.2.7 Interrupt aggregator (UDMASS INTA)
 * ==================================================================== */

/*
 * TRM 10.2.7.1.1: 64-bit registers on a 64-bit slave; a 32-bit access
 * reaches one half of a register.
 */
static void test_inta_half_access(void)
{
    uint64_t b = INTA_VINT + 0x1000ULL * 203;

    start();
    wr(b + VINT_ENSET + 4, 1);
    g_assert_cmphex(rd64(b + VINT_ENSET), ==, 1ULL << 32);
    g_assert_cmphex(rd(b + VINT_ENSET), ==, 0);
    g_assert_cmphex(rd(b + VINT_ENSET + 4), ==, 1);
    wr(b + VINT_ENSET, 0x80000000);
    g_assert_cmphex(rd64(b + VINT_ENCLR), ==, (1ULL << 32) | 0x80000000);
    wr(b + VINT_ENCLR + 4, 1);
    g_assert_cmphex(rd64(b + VINT_ENSET), ==, 0x80000000);
    wr(b + VINT_STSET + 4, 0x10);
    g_assert_cmphex(rd64(b + VINT_STSET), ==, 0x10ULL << 32);
    g_assert_cmphex(rd(b + VINT_STATUSM + 4), ==, 0);
    stop();
}

/*
 * TRM 10.2.7.2.2.4: a write to ENABLE_SET or ENABLE_CLEAR acts on the
 * 1 bits within the written bytes only (8- and 16-bit writes); the status
 * registers alike.
 */
static void test_inta_byte_enables(void)
{
    uint64_t b = INTA_VINT + 0x1000ULL * 203;

    start();
    qtest_writeb(qts, b + VINT_ENSET + 2, 0xff);
    g_assert_cmphex(rd64(b + VINT_ENSET), ==, 0xffULL << 16);
    qtest_writew(qts, b + VINT_ENCLR + 2, 0x000f);
    g_assert_cmphex(rd64(b + VINT_ENSET), ==, 0xf0ULL << 16);
    qtest_writeb(qts, b + VINT_ENSET + 7, 0x80);
    g_assert_cmphex(rd64(b + VINT_ENSET), ==, (1ULL << 63) | (0xf0ULL << 16));
    g_assert_cmphex(qtest_readb(qts, b + VINT_ENSET + 2), ==, 0xf0);
    g_assert_cmphex(qtest_readb(qts, b + VINT_ENSET + 7), ==, 0x80);
    qtest_writeb(qts, b + VINT_STSET + 2, 0x30);
    g_assert_cmphex(rd64(b + VINT_STATUSM), ==, 0x30ULL << 16);
    qtest_writeb(qts, b + VINT_STCLR + 2, 0x10);
    g_assert_cmphex(rd64(b + VINT_STSET), ==, 0x20ULL << 16);
    stop();
}

/*
 * TRM 10.2.7.2.2.1: steering keeps one up/down condition per status
 * bit and counts nothing: two events mapped to one bit send up, up, then
 * one down, and the bit is clear. Up events: a LEVI pulse through L2G to
 * event e1 (10.2.7.2.2.7), then GEVI counter 5's 0 -> 1 event to e2
 * (10.2.7.2.2.6); the down: counter 5's 1 -> 0 event to e2.
 */
static void test_inta_no_count(void)
{
    uint32_t e1 = 80, e2 = 81, v = 204, b = 9, a = 5;

    start();
    levi_setup();
    wr64(INTA_IMAP + 8ULL * e1, ((uint64_t)v << 8) | b);
    wr64(INTA_IMAP + 8ULL * e2, ((uint64_t)v << 8) | b);
    wr64(INTA_GEVI_MAP + 0x20ULL * a, e2);
    wr64(INTA_L2G + 0x20ULL * LEVI, L2G_RISING | e1);
    levi_pulse();
    g_assert_true(inta_bit(v, b));
    wr64(INTA_L2G + 0x20ULL * LEVI, L2G_RISING | GEVT(a));
    levi_pulse();
    g_assert_cmphex(rd64(INTA_COUNT + 0x1000ULL * a), ==, 1);
    g_assert_true(inta_bit(v, b));
    wr64(INTA_COUNT + 0x1000ULL * a, 1);    /* 1 -> 0: the down event */
    g_assert_cmphex(rd64(INTA_COUNT + 0x1000ULL * a), ==, 0);
    g_assert_false(inta_bit(v, b));
    stop();
}

/*
 * TRM 10.2.7.2.2.6 and 10.2.7.2.1.3: counting ignores messages whose
 * UpDn flag is clear. Counter 6's egress events (GEVI_MAP 6) are fed back
 * into counter 7: its 0 -> 1 up event counts one there, its 1 -> 0 down
 * event changes nothing.
 */
static void test_inta_gevi_down_ignored(void)
{
    uint32_t a = 6, c = 7;

    start();
    levi_setup();
    wr64(INTA_GEVI_MAP + 0x20ULL * a, GEVT(c));
    wr64(INTA_L2G + 0x20ULL * LEVI, L2G_RISING | GEVT(a));
    levi_pulse();
    g_assert_cmphex(rd64(INTA_COUNT + 0x1000ULL * a), ==, 1);
    g_assert_cmphex(rd64(INTA_COUNT + 0x1000ULL * c), ==, 1);
    wr64(INTA_COUNT + 0x1000ULL * a, 1);
    g_assert_cmphex(rd64(INTA_COUNT + 0x1000ULL * a), ==, 0);
    g_assert_cmphex(rd64(INTA_COUNT + 0x1000ULL * c), ==, 1);
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }

    qtest_add_func("/j784s4-navss-doc-behav/ring/reset", test_ring_reset);
    qtest_add_func("/j784s4-navss-doc-behav/ring/ring-mode-one-side",
                   test_ring_mode_one_side);
    qtest_add_func("/j784s4-navss-doc-behav/ring/msg-doorbell-ignored",
                   test_ring_msg_doorbell_ignored);
    qtest_add_func("/j784s4-navss-doc-behav/ring/credentials-word",
                   test_ring_credentials_word);
    qtest_add_func("/j784s4-navss-doc-behav/ring/subword-refused",
                   test_ring_subword_refused);
    qtest_add_func("/j784s4-navss-doc-behav/ring/bus-error-hold",
                   test_ring_bus_error_hold);
    qtest_add_func("/j784s4-navss-doc-behav/ring/overflow-lost",
                   test_ring_overflow_lost);
    qtest_add_func("/j784s4-navss-doc-behav/ring/debug-read",
                   test_ring_debug_read);
    qtest_add_func("/j784s4-navss-doc-behav/ring/ring-mode-no-peek",
                   test_ring_mode_no_peek);
    qtest_add_func("/j784s4-navss-doc-behav/ring/indx-either-direction",
                   test_ring_indx_either_direction);
    qtest_add_func("/j784s4-navss-doc-behav/ring/msg-occupancies",
                   test_ring_msg_occupancies);
    qtest_add_func("/j784s4-navss-doc-behav/ring/mon-watermark-load",
                   test_ring_mon_watermark_load);
    qtest_add_data_func("/j784s4-navss-doc-behav/proxy/illegal-target/main",
                        &nav_main, test_proxy_illegal_target);
    qtest_add_data_func("/j784s4-navss-doc-behav/proxy/illegal-target/mcu",
                        &nav_mcu, test_proxy_illegal_target);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/reset", test_proxy_reset);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/overwrite",
                   test_proxy_overwrite);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/byte-enables",
                   test_proxy_byte_enables);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/reserved",
                   test_proxy_reserved);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/debug-read",
                   test_proxy_debug_read);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/status-per-proxy",
                   test_proxy_status_per_proxy);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/debug-read-no-error",
                   test_proxy_debug_read_no_error);
    qtest_add_func("/j784s4-navss-doc-behav/proxy/ctl-change-error",
                   test_proxy_ctl_change_error);
    qtest_add_func("/j784s4-navss-doc-behav/secproxy/private-word-ignored",
                   test_sp_private_word_ignored);
    qtest_add_func("/j784s4-navss-doc-behav/secproxy/overwrite",
                   test_sp_overwrite);
    qtest_add_func("/j784s4-navss-doc-behav/secproxy/ext-buffer-write",
                   test_sp_ext_buffer_write);
    qtest_add_func("/j784s4-navss-doc-behav/secproxy/ext-buffer-read",
                   test_sp_ext_buffer_read);
    qtest_add_func("/j784s4-navss-doc-behav/secproxy/thr-outbound",
                   test_sp_thr_outbound);
    qtest_add_func("/j784s4-navss-doc-behav/secproxy/credit-to-source",
                   test_sp_credit_to_source);
    qtest_add_func("/j784s4-navss-doc-behav/inta/half-access",
                   test_inta_half_access);
    qtest_add_func("/j784s4-navss-doc-behav/inta/byte-enables",
                   test_inta_byte_enables);
    qtest_add_func("/j784s4-navss-doc-behav/inta/no-count",
                   test_inta_no_count);
    qtest_add_func("/j784s4-navss-doc-behav/inta/gevi-down-ignored",
                   test_inta_gevi_down_ignored);
    return g_test_run();
}
