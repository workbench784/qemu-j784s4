/*
 * QTest: behaviours of TRM SPRUJ52E 10.2.3 (NAVSS UDMA-P) on the J784S4's
 * main NAVSS UDMA (machine j784s4-evm) that no other case showed: a data
 * buffer of the largest size TI allows (10.2.3.1.1, "data buffers up to
 * 4 MB"; Table 10-3 word 0 21:0) and the Rx side of a split TR channel
 * running TR types 2 and 3 (10.2.3.2.5.4.1, "up to 4 nested loops").
 *
 * Expectations from TI's documents only: SPRUJ52E 10.2.3, 10.1.2 (Tables
 * 10-3, 10-22, 10-53..10-56) and the register workbook (sheets 209-211).
 * Strides and thread numbers the TRM leaves out are TI Linux 11.02.18's
 * (drivers/dma/ti/k3-udma.c: channel RT stride 0x1000, main NAVSS PSI-L
 * thread base 0x1000, destination threads | 0x8000; include/linux/dma/
 * ti-cppi5.h: TR descriptor layout).  The register helpers follow
 * tests/qtest/j784s4-dma-arch-behav-test.c (same documents).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE "-machine j784s4-evm"

/* main NAVSS (SPRUJ52E Table 2-1) */
#define RA_CFG      0x31080000ULL
#define RA_RT       0x3c000000ULL
#define UD_TCHAN    0x30b00000ULL
#define UD_RCHAN    0x30c00000ULL
#define UD_RFLOW    0x30d00000ULL
#define UD_TCHANRT  0x35000000ULL
#define UD_RCHANRT  0x34000000ULL
#define PSILCFG     0x31f78000ULL
#define PSIL_BASE   0x1000u     /* TI Linux k3-udma.c, main NAVSS */
#define CHAN        10          /* a normal capacity channel */
#define GP_RING     600         /* general purpose rings from here */

/* scratch memory in DDR */
#define MEM         0x90000000ULL
#define RINGMEM(i)  (MEM + (uint64_t)(i) * 0x2000)
#define DESC(i)     (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)      (MEM + 0x200000 + (uint64_t)(i) * 0x1000)

/* ring mode, 8-byte elements (10.2.4) */
enum { QM_RING = 0, ES8 = 1 };

/* TCHANRT_CTL / RCHANRT_CTL (workbook) */
#define CTL_EN      (1u << 31)

/* TR FLAGS (Table 10-51/52) */
#define TRF_TYPE(t)     ((uint32_t)(t))

static QTestState *qts;

static void start(void)
{
    qts = qtest_init(MACHINE);
}

static void stop(void)
{
    qtest_quit(qts);
    qts = NULL;
}

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static void run(int steps)
{
    for (int i = 0; i < steps; i++) {
        qtest_clock_step(qts, 10000);
    }
}

/* ---- ring accelerator (10.2.4; cfg stride 0x100, RT stride 0x1000) */
static void ring_setup(uint32_t r, uint64_t ba, int es, uint32_t count)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48, ((uint32_t)QM_RING << 30) |
       ((uint32_t)es << 24) | count);
}

static uint32_t ring_occ(uint32_t r) { return rd(RA_RT + r * 0x1000ULL + 0x18); }
static void ring_db(uint32_t r, int cnt)
{
    wr(RA_RT + r * 0x1000ULL + 0x10, (uint32_t)cnt & 0xff);
}

/* ---- UDMA-P (10.2.3; channel cfg stride 0x100, RT 0x1000, flow 0x40) */
static uint64_t tcfg(int c) { return UD_TCHAN + c * 0x100ULL; }
static uint64_t rcfg(int c) { return UD_RCHAN + c * 0x100ULL; }
static uint64_t trt(int c) { return UD_TCHANRT + c * 0x1000ULL; }
static uint64_t rrt(int c) { return UD_RCHANRT + c * 0x1000ULL; }
static uint64_t rflow(int f) { return UD_RFLOW + f * 0x40ULL; }

/* a byte pattern of @len bytes written in one transfer */
static void fill(uint64_t a, size_t len, uint8_t seed)
{
    g_autofree uint8_t *x = g_malloc(len);

    for (size_t i = 0; i < len; i++) {
        x[i] = (uint8_t)(seed + i * 7 + (i >> 12));
    }
    qtest_bufwrite(qts, a, x, len);
}

static bool same(uint64_t a, uint64_t b, size_t len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);

    qtest_bufread(qts, a, x, len);
    qtest_bufread(qts, b, y, len);
    return memcmp(x, y, len) == 0;
}

static bool all_bytes(uint64_t a, size_t len, uint8_t v)
{
    g_autofree uint8_t *x = g_malloc(len);

    qtest_bufread(qts, a, x, len);
    for (size_t i = 0; i < len; i++) {
        if (x[i] != v) {
            return false;
        }
    }
    return true;
}

/* ---- PSI-L configuration proxy (10.2.8.2.2.4, workbook sheet 195) */
static void psil_cmd(uint32_t thread, uint32_t addr, bool read, uint32_t *val)
{
    if (!read) {
        wr(PSILCFG + 0x108, *val);
    }
    wr(PSILCFG + 0x104, (0xfu << 28) | addr);
    wr(PSILCFG + 0x100, (1u << 31) | (read ? 1u << 30 : 0) | thread);
    for (int i = 0; i < 400 && (rd(PSILCFG + 0x100) & (1u << 31)); i++) {
        run(1);
    }
    g_assert_cmphex(rd(PSILCFG + 0x100) & ((1u << 31) | (1u << 29)), ==, 0);
    if (read) {
        *val = rd(PSILCFG + 0x140);
    }
}

/* pair a source to a destination thread as TISCI RM_PSIL_PAIR does */
static void psil_pair(uint32_t src, uint32_t dst)
{
    uint32_t cap = 0, v;

    psil_cmd(dst, 0x40, true, &cap);
    v = (cap & 0x1f000000) | dst;
    psil_cmd(src, 0x0, false, &v);
    v = cap & 0xff;
    psil_cmd(src, 0x1, false, &v);
    v = 0x80000000;
    psil_cmd(dst, 0x2, false, &v);
    psil_cmd(src, 0x2, false, &v);
}

/*
 * A Tx channel CHAN paired over PSI-L to Rx channel CHAN + 1, both of
 * channel type @type (2: packet, 10: split TR); the flow is the Rx
 * channel's default flow (10.1.3.15) with destination queue rq, free
 * queue fq; Tx completion queue tq; RCQ rcq.  Tx ring = channel number.
 */
typedef struct Pair {
    int tc, rc;
    uint32_t tq, rq, fq, rcq;
} Pair;

static void pair_setup(Pair *p, int type)
{
    p->tc = CHAN;
    p->rc = CHAN + 1;
    p->tq = GP_RING;
    p->rq = GP_RING + 1;
    p->fq = GP_RING + 2;
    p->rcq = GP_RING + 3;
    ring_setup(p->tc, RINGMEM(2), ES8, 64);
    ring_setup(p->tq, RINGMEM(3), ES8, 64);
    ring_setup(p->rq, RINGMEM(4), ES8, 64);
    ring_setup(p->fq, RINGMEM(5), ES8, 64);
    ring_setup(p->rcq, RINGMEM(6), ES8, 64);
    wr(rflow(p->rc) + 0x00, p->rq);
    wr(rflow(p->rc) + 0x0c, (p->fq << 16) | p->fq);
    wr(rflow(p->rc) + 0x10, (p->fq << 16) | p->fq);
    wr(tcfg(p->tc) + 0x00, ((uint32_t)type << 16) | (1u << 10) | 16);
    wr(tcfg(p->tc) + 0x14, p->tq);
    wr(tcfg(p->tc) + 0x68, (PSIL_BASE + p->rc) | 0x8000);
    wr(rcfg(p->rc) + 0x00, ((uint32_t)type << 16) | (1u << 10) | 16);
    wr(rcfg(p->rc) + 0x14, p->rcq);
    wr(rcfg(p->rc) + 0x68, PSIL_BASE + p->tc);
    psil_pair(PSIL_BASE + p->tc, (PSIL_BASE + p->rc) | 0x8000);
    wr(rrt(p->rc), CTL_EN);
    wr(trt(p->tc), CTL_EN);
}

/* one descriptor pointer on a ring whose memory is @mem, element 0 */
static void push(uint32_t ring, uint64_t mem, uint64_t d)
{
    qtest_writeq(qts, mem, d);
    ring_db(ring, 1);
}

/*
 * Host packet descriptor (Tables 10-3..10-14): word 0 type 1 (31:30),
 * packet length 21:0; word 1 flow 13:0; word 2 return queue 15:0; words
 * 6-7 buffer pointer; 8 buffer length; 9 original buffer length; 10-11
 * original buffer pointer.  48 bytes; no EPIB, no PS words.
 */
static void hpd_write(uint64_t d, uint32_t len, uint32_t retq, uint64_t buf,
                      uint32_t buflen)
{
    qtest_memset(qts, d, 0, 48);
    wr(d + 0, (1u << 30) | len);
    wr(d + 4, 0x3fff);
    wr(d + 8, retq & 0xffff);
    qtest_writeq(qts, d + 24, buf);
    wr(d + 32, buflen);
    wr(d + 36, buflen);
    qtest_writeq(qts, d + 40, buf);
}

/*
 * 10.2.3.1.1 "data buffers up to 4 MB", Table 10-3 word 0 21:0 (3FFFFFh:
 * no truncation, send the buffers' whole length): one 4M-1 byte buffer,
 * the largest a buffer length can carry, goes out as one packet into one
 * free descriptor's 4M-1 byte buffer, every byte, and the received packet
 * length says 4M-1.
 */
#define BIG         0x3fffffu
#define BIG_TX      (MEM + 0x1000000)
#define BIG_RX      (MEM + 0x1800000)

static void test_pkt_buf_4m(void)
{
    Pair p;

    start();
    pair_setup(&p, 2);
    fill(BIG_TX, BIG, 9);
    qtest_memset(qts, BIG_RX, 0xee, BIG + 64);
    hpd_write(DESC(8), 0, 0, BIG_RX, BIG);
    push(p.fq, RINGMEM(5), DESC(8));
    hpd_write(DESC(0), 0x3fffff, p.tq, BIG_TX, BIG);
    push(p.tc, RINGMEM(2), DESC(0));
    for (int i = 0; i < 20000 &&
         !(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1); i++) {
        run(1);
    }
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==,
                    DESC(0));
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4)) & 0xffffffffffffULL, ==,
                    DESC(8));
    g_assert_cmphex(rd(DESC(8)) & 0x3fffff, ==, BIG);
    g_assert_true(same(BIG_TX, BIG_RX, BIG));
    g_assert_true(all_bytes(BIG_RX + BIG, 64, 0xee));
    stop();
}

/* ---- split TR channels (CHAN_TYPE 10; TR descriptor Table 10-42) */

/* TR descriptor: type 3 (31:30), TR count - 1; record size code 26:24 */
static void trpd_write(uint64_t d, int ntr, int code, uint32_t retq)
{
    uint32_t rs = 16u << code;

    wr(d + 0, (3u << 30) | (uint32_t)(ntr - 1));
    wr(d + 4, ((uint32_t)code << 24) | 0x3fff);
    wr(d + 8, retq & 0xffff);
    wr(d + 12, 0);
    for (int i = 0; i < ntr; i++) {
        wr(d + rs * (1 + ntr) + 4 * i, 0xffffffff);
    }
}

static uint64_t trpd_tr(uint64_t d, int code, int i)
{
    return d + (16ULL << code) * (1 + i);
}

static uint32_t trpd_resp(uint64_t d, int ntr, int code, int i)
{
    return rd(d + (16ULL << code) * (1 + ntr) + 4 * i);
}

/* a split TR (types 0-3, Tables 10-53..10-56), in a 64-byte record */
static void trs_write(uint64_t a, uint32_t flags, uint64_t addr,
                      const uint16_t cnt[4], const int32_t dim[4])
{
    qtest_memset(qts, a, 0, 64);
    wr(a + 0, flags);
    wr(a + 4, cnt[0] | ((uint32_t)cnt[1] << 16));
    qtest_writeq(qts, a + 8, addr);
    wr(a + 16, (uint32_t)dim[1]);
    wr(a + 20, cnt[2] | ((uint32_t)cnt[3] << 16));
    wr(a + 24, (uint32_t)dim[2]);
    wr(a + 28, (uint32_t)dim[3]);
}

/*
 * 10.2.3.2.5.4.1: the Rx side of a split TR channel writes the incoming
 * stream through up to 4 nested loops (Tables 10-55, 10-56).  The Tx side
 * sends 96 bytes from one type 0 TR; the Rx descriptor holds a type 2 TR
 * (ICNT0 8, ICNT1 2, ICNT2 2; DIM1 16, DIM2 64: 32 bytes as 2 x 2 rows)
 * then a type 3 TR (ICNT0 8, ICNT1-3 2; DIM1 16, DIM2 64, DIM3 256: 64
 * bytes as 2 x 2 x 2 rows).  Each row lands at its own offset, the gaps
 * between rows stay untouched, and both Rx TRs answer 0 (complete).
 */
static void test_rx_tr_nested(void)
{
    static const uint16_t ct[4] = { 96, 1, 1, 1 };
    static const int32_t z[4] = { 0, 0, 0, 0 };
    static const uint16_t c2[4] = { 8, 2, 2, 7 };
    static const int32_t d2[4] = { 0, 16, 64, 0x400 };
    static const uint16_t c3[4] = { 8, 2, 2, 2 };
    static const int32_t d3[4] = { 0, 16, 64, 256 };
    uint64_t dst2 = BUF(1), dst3 = BUF(2), x = BUF(0);
    Pair p;

    start();
    pair_setup(&p, 10);
    fill(BUF(0), 96, 5);
    qtest_memset(qts, BUF(1), 0xee, 0x2000);
    trpd_write(DESC(8), 2, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(2), dst2, c2, d2);
    trs_write(trpd_tr(DESC(8), 2, 1), TRF_TYPE(3), dst3, c3, d3);
    push(p.fq, RINGMEM(5), DESC(8));
    trpd_write(DESC(0), 1, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(0), BUF(0), ct, z);
    push(p.tc, RINGMEM(2), DESC(0));
    for (int i = 0; i < 400 &&
         !(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1); i++) {
        run(1);
    }
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 1) & 0xff, ==, 0);
    for (int k = 0; k < 2; k++) {
        for (int j = 0; j < 2; j++) {
            uint64_t row = dst2 + k * 64 + j * 16;

            g_assert_true(same(x, row, 8));
            g_assert_true(all_bytes(row + 8, 8, 0xee));
            x += 8;
        }
    }
    g_assert_true(all_bytes(dst2 + 128, 0x1000 - 128, 0xee));
    for (int l = 0; l < 2; l++) {
        for (int k = 0; k < 2; k++) {
            for (int j = 0; j < 2; j++) {
                uint64_t row = dst3 + l * 256 + k * 64 + j * 16;

                g_assert_true(same(x, row, 8));
                g_assert_true(all_bytes(row + 8, 8, 0xee));
                x += 8;
            }
        }
    }
    g_assert_cmpuint(x - BUF(0), ==, 96);
    g_assert_true(all_bytes(dst3 + 512, 0x1000 - 512, 0xee));
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    qtest_add_func("/j784s4-udma/pkt-buf-4m", test_pkt_buf_4m);
    qtest_add_func("/j784s4-udma/rx-tr-nested", test_rx_tr_nested);
    return g_test_run();
}
