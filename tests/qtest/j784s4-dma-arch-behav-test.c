/*
 * QTest: behaviours of TRM SPRUJ52E 10.1 (DMA architecture: descriptors,
 * buffers, TR records, TR responses, return policies, split TR receive,
 * teardown) on the J784S4's main NAVSS UDMA-P (machine j784s4-evm), the
 * behaviours no other case showed.
 *
 * Expectations from TI's documents only: SPRUJ52E 10.1.2 (Tables 10-3,
 * 10-5, 10-22, 10-42, 10-51/52, 10-53..10-56, 10-87, 10.1.2.1,
 * 10.1.2.3.5.16, 10.1.2.4.1.1.6), 10.1.3.3-10.1.3.20 and the register
 * workbook (sheets 209-211: TCHAN/RCHAN/RFLOW, RT registers).  Strides and
 * thread numbers the TRM leaves out are TI Linux 11.02.18's
 * (drivers/dma/ti/k3-udma.c: channel RT stride 0x1000, main NAVSS PSI-L
 * thread base 0x1000, destination threads | 0x8000; include/linux/dma/
 * ti-cppi5.h: TR descriptor layout, the TR array after one record of
 * header, the record size code of word 1 26:24).  The register helpers
 * follow tests/qtest/indep/dma-indep-test.c (same documents).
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

/* MAIN UDMASS INTA (workbook sheet 214): IMAP, VINT registers */
#define INTA_IMAP   0x30940000ULL
#define INTA_VINT   0x33d00000ULL

/* scratch memory in DDR */
#define MEM         0x90000000ULL
#define RINGMEM(i)  (MEM + (uint64_t)(i) * 0x2000)
#define DESC(i)     (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)      (MEM + 0x200000 + (uint64_t)(i) * 0x1000)
#define DDR_HI      0x880000000ULL      /* TRM Table 2-1 DDR high region */

enum { QM_RING = 0 };
enum { ES4 = 0, ES8 = 1, ES64 = 4 };

/* TCHANRT_CTL / RCHANRT_CTL (workbook) */
#define CTL_EN      (1u << 31)
#define CTL_TDOWN   (1u << 30)
#define CTL_FTDOWN  (1u << 28)
#define CTL_ERROR   (1u << 0)

/* TR FLAGS (Table 10-51/52) */
#define TRF_TYPE(t)     ((uint32_t)(t))
#define TRF_WAIT        (1u << 5)
#define TRF_TRIG0(t)    ((uint32_t)(t) << 8)
#define TRF_TRIG0T(t)   ((uint32_t)(t) << 10)
#define TRF_SUPR_EVT    (1u << 26)          /* CSF bit 2, Table 10-65 */
#define TRF_EOL(a)      ((uint32_t)(a) << 28)   /* CSF EOL 6:4, Table 10-65 */

static QTestState *qts;

static void start_args(const char *extra)
{
    qts = qtest_initf(MACHINE " %s", extra);
}

static void start(void)
{
    start_args("");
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

#define WAIT_FOR(cond) \
    do { for (int _i = 0; _i < 400 && !(cond); _i++) { run(1); } } while (0)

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

/* an 8-byte element of a ring-mode ring, the 48-bit address bits */
static uint64_t ring_ptr(uint64_t mem, int i)
{
    return qtest_readq(qts, mem + 8ULL * i) & 0xffffffffffffULL;
}

/* ---- INTA, to see channel events */
static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    qtest_writeq(qts, INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    qtest_writeq(qts, INTA_VINT + 0x1000ULL * v + 0x00, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (qtest_readq(qts, INTA_VINT + 0x1000ULL * v + 0x10) >> b) & 1;
}

/* ---- UDMA-P (10.2.3; channel cfg stride 0x100, RT 0x1000, flow 0x40) */
static uint64_t tcfg(int c) { return UD_TCHAN + c * 0x100ULL; }
static uint64_t rcfg(int c) { return UD_RCHAN + c * 0x100ULL; }
static uint64_t trt(int c) { return UD_TCHANRT + c * 0x1000ULL; }
static uint64_t rrt(int c) { return UD_RCHANRT + c * 0x1000ULL; }
static uint64_t rflow(int f) { return UD_RFLOW + f * 0x40ULL; }

static void fill(uint64_t a, int len, uint8_t seed)
{
    for (int i = 0; i < len; i++) {
        qtest_writeb(qts, a + i, (uint8_t)(seed + i * 7));
    }
}

static bool same(uint64_t a, uint64_t b, int len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);

    qtest_memread(qts, a, x, len);
    qtest_memread(qts, b, y, len);
    return memcmp(x, y, len) == 0;
}

static bool all_bytes(uint64_t a, int len, uint8_t v)
{
    g_autofree uint8_t *x = g_malloc(len);

    qtest_memread(qts, a, x, len);
    for (int i = 0; i < len; i++) {
        if (x[i] != v) {
            return false;
        }
    }
    return true;
}

/* a type 15 TR (Table 10-63), 64 bytes */
static void tr15_write(uint64_t a, uint32_t flags, uint64_t src, uint64_t dst,
                       const uint16_t icnt[4], const uint16_t dicnt[4])
{
    qtest_memset(qts, a, 0, 64);
    wr(a + 0, flags);
    wr(a + 4, icnt[0] | ((uint32_t)icnt[1] << 16));
    qtest_writeq(qts, a + 8, src);
    wr(a + 20, icnt[2] | ((uint32_t)icnt[3] << 16));
    qtest_writeq(qts, a + 40, dst);
    wr(a + 56, dicnt[0] | ((uint32_t)dicnt[1] << 16));
    wr(a + 60, dicnt[2] | ((uint32_t)dicnt[3] << 16));
}

static void tr15_copy(uint64_t a, uint32_t flags, uint64_t src, uint64_t dst,
                      uint16_t len)
{
    const uint16_t cnt[4] = { len, 1, 1, 1 };

    tr15_write(a, TRF_TYPE(15) | flags, src, dst, cnt, cnt);
}

/*
 * TR descriptor (Table 10-42..10-46; ti-cppi5.h): word 0 type 3 (31:30),
 * last entry 13:0; word 1 record size code 26:24 (16 << code bytes); word
 * 2 return queue.  The TR array starts one record after the descriptor's
 * start, the 4-byte responses follow the array, same index.
 */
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

/* Tx ring = channel number (Table 10-112), ring-mode, in RINGMEM(2) */
static int txq_count;
static void txq_init(int c)
{
    ring_setup(c, RINGMEM(2), ES8, 64);
    txq_count = 0;
}

static void txq_push(int c, uint64_t ptr)
{
    qtest_writeq(qts, RINGMEM(2) + 8 * txq_count++, ptr);
    ring_db(c, 1);
}

/* block copy pair, pass by reference (TCFG/RCFG CHAN_TYPE 12, 10.1.3.3) */
static void bcopy_setup(int c, uint32_t cq)
{
    txq_init(c);
    ring_setup(cq, RINGMEM(3), ES8, 64);
    wr(tcfg(c) + 0x00, (12u << 16) | (1u << 10) | 16);
    wr(tcfg(c) + 0x14, cq);
    wr(rcfg(c) + 0x00, (12u << 16) | (1u << 10) | 16);
    wr(rcfg(c) + 0x14, cq);
    wr(rrt(c), CTL_EN);
    wr(trt(c), CTL_EN);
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
 * channel type @type (2: packet, 10: third party / split TR); the flow
 * is the Rx channel's default flow (10.1.3.15) with destination queue
 * rq, free queues fq; Tx completion queue tq; RCQ rcq.
 */
typedef struct Pair {
    int tc, rc;
    uint32_t tq, rq, fq, rcq;
    int fq_count;
} Pair;

static void pair_setup(Pair *p, int type, uint32_t rfa_extra)
{
    p->tc = CHAN;
    p->rc = CHAN + 1;
    p->tq = GP_RING;
    p->rq = GP_RING + 1;
    p->fq = GP_RING + 2;
    p->rcq = GP_RING + 3;
    p->fq_count = 0;
    txq_init(p->tc);
    ring_setup(p->tq, RINGMEM(3), ES8, 64);
    ring_setup(p->rq, RINGMEM(4), ES8, 64);
    ring_setup(p->fq, RINGMEM(5), ES8, 64);
    ring_setup(p->rcq, RINGMEM(6), ES8, 64);
    wr(rflow(p->rc) + 0x00, rfa_extra | p->rq);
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

static void fq_push(Pair *p, uint64_t d)
{
    qtest_writeq(qts, RINGMEM(5) + 8 * p->fq_count++, d);
    ring_db(p->fq, 1);
}

/*
 * Host packet descriptor (Tables 10-3..10-14): word 0 type 1 (31:30),
 * packet length 21:0; word 1 flow 13:0; word 2 return queue 15:0 (return
 * policy bit 18, Table 10-5); words 4-5 next descriptor; 6-7 buffer
 * pointer; 8 buffer length; 9 original buffer length; 10-11 original
 * buffer pointer.  48 bytes; no EPIB, no PS words.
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

/* host buffer descriptor (Tables 10-22..10-31): the same buffer words */
static void hbd_write(uint64_t d, uint32_t retq, uint64_t buf, uint32_t buflen)
{
    qtest_memset(qts, d, 0, 48);
    wr(d + 8, retq & 0xffff);
    qtest_writeq(qts, d + 24, buf);
    wr(d + 32, buflen);
    wr(d + 36, buflen);
    qtest_writeq(qts, d + 40, buf);
}

static uint32_t pktlen(uint64_t d) { return rd(d) & 0x3fffff; }

/*
 * 10.1.2.1: "Data buffers may be allocated anywhere within the 64-bit
 * memory space", 1 to 4M-1 valid bytes: a one-byte buffer in the DDR
 * high region (above 4 GB) sent as a host packet, received in low DDR.
 */
static void test_buf_anywhere(void)
{
    Pair p;
    uint64_t hi = DDR_HI + 0x100;

    start_args("-m 4G");
    pair_setup(&p, 2, 0);
    qtest_writeb(qts, hi, 0x5c);
    qtest_memset(qts, BUF(8), 0xee, 64);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    hpd_write(DESC(0), 1, p.tq, hi, 1);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmpuint(pktlen(DESC(8)), ==, 1);
    g_assert_cmphex(qtest_readb(qts, BUF(8)), ==, 0x5c);
    g_assert_cmphex(qtest_readb(qts, BUF(8) + 1), ==, 0xee);
    stop();
}

/*
 * 10.1.2.2.1 (Table 10-3 and the text after it): words after the defined
 * host descriptor words (here from byte 48: no EPIB, no PS words) are the
 * host's software data, never written by the DMA: on the Tx descriptor
 * and on the received descriptor.
 */
static void test_host_swdata(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    qtest_memset(qts, DESC(8) + 48, 0x5a, 80);
    fq_push(&p, DESC(8));
    fill(BUF(0), 100, 4);
    hpd_write(DESC(0), 100, p.tq, BUF(0), 100);
    qtest_memset(qts, DESC(0) + 48, 0xa5, 80);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(pktlen(DESC(8)), ==, 100);
    g_assert_true(same(BUF(0), BUF(8), 100));
    g_assert_true(all_bytes(DESC(0) + 48, 80, 0xa5));
    g_assert_true(all_bytes(DESC(8) + 48, 80, 0x5a));
    stop();
}

/*
 * Table 10-3 word 0 21:0: a packet length below the sum of the buffer
 * lengths truncates the packet: 60 of a 100-byte buffer are sent.
 */
static void test_pkt_len_truncate(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    qtest_memset(qts, BUF(8), 0xee, 512);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 100, 6);
    hpd_write(DESC(0), 60, p.tq, BUF(0), 100);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(pktlen(DESC(8)), ==, 60);
    g_assert_true(same(BUF(0), BUF(8), 60));
    g_assert_true(all_bytes(BUF(8) + 60, 64, 0xee));
    stop();
}

/*
 * Table 10-3 word 0 21:0: 3FFFFFh means "send every buffer's length, no
 * truncation": a packet descriptor buffer of 40 bytes and a linked
 * buffer descriptor of 60 arrive as one 100-byte packet.
 */
static void test_pkt_len_all(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 40, 1);
    fill(BUF(1), 60, 2);
    hpd_write(DESC(0), 0x3fffff, p.tq, BUF(0), 40);
    hbd_write(DESC(1), p.tq, BUF(1), 60);
    qtest_writeq(qts, DESC(0) + 16, DESC(1));
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(pktlen(DESC(8)), ==, 100);
    g_assert_true(same(BUF(0), BUF(8), 40));
    g_assert_true(same(BUF(1), BUF(8) + 40, 60));
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(ring_ptr(RINGMEM(3), 0), ==, DESC(0));
    stop();
}

/*
 * Table 10-3 word 0 21:0: packet length 0, "the port will not actually
 * transmit any information. Instead, the port will perform buffer/
 * descriptor reclamation as instructed in the return information": the
 * descriptor comes back, the Rx side receives nothing and its free
 * descriptor stays queued.
 */
static void test_pkt_len_zero(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 64, 3);
    hpd_write(DESC(0), 0, p.tq, BUF(0), 64);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1);
    run(50);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(ring_ptr(RINGMEM(3), 0), ==, DESC(0));
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    g_assert_cmpuint(ring_occ(p.fq), ==, 1);
    stop();
}

/*
 * Return policy 1 (Table 10-5 word 2 bit 18; 10.1.3.6 steps 10-12): each
 * buffer descriptor goes to the queue of its own word 2 as it is emptied;
 * when the packet length is done and the chain goes on, the DMA walks the
 * rest of it returning each buffer descriptor; the packet descriptor is
 * written last.  One queue for all: the order is HBD1, HBD2, HPD; HBD2's
 * buffer is beyond the packet length (64 + 36 = 100) and is not sent.
 */
static void test_retpolicy1_order(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    qtest_memset(qts, BUF(8), 0xee, 512);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    fq_push(&p, DESC(8));
    fill(BUF(0), 64, 2);
    fill(BUF(1), 36, 3);
    fill(BUF(2), 20, 4);
    hpd_write(DESC(0), 100, p.tq, BUF(0), 64);
    wr(DESC(0) + 8, (1u << 18) | p.tq);
    hbd_write(DESC(1), p.tq, BUF(1), 36);
    hbd_write(DESC(2), p.tq, BUF(2), 20);
    qtest_writeq(qts, DESC(0) + 16, DESC(1));
    qtest_writeq(qts, DESC(1) + 16, DESC(2));
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 3);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(pktlen(DESC(8)), ==, 100);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_true(same(BUF(1), BUF(8) + 64, 36));
    g_assert_true(all_bytes(BUF(8) + 100, 20, 0xee));
    g_assert_cmpuint(ring_occ(p.tq), ==, 3);
    g_assert_cmphex(ring_ptr(RINGMEM(3), 0), ==, DESC(1));
    g_assert_cmphex(ring_ptr(RINGMEM(3), 1), ==, DESC(2));
    g_assert_cmphex(ring_ptr(RINGMEM(3), 2), ==, DESC(0));
    stop();
}

/*
 * 10.1.3.3: descriptor types may be mixed freely on one Tx queue: a host
 * packet descriptor, then a monolithic one (Table 10-32: type 2, data at
 * the data offset of word 2 26:18), on the same ring, arrive in order.
 */
static void test_mixed_desc_types(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    hpd_write(DESC(9), 0, 0, BUF(9), 512);
    fq_push(&p, DESC(8));
    fq_push(&p, DESC(9));
    fill(BUF(0), 40, 5);
    hpd_write(DESC(0), 40, p.tq, BUF(0), 40);
    qtest_memset(qts, DESC(1), 0, 64);
    wr(DESC(1) + 0, (2u << 30) | 24);
    wr(DESC(1) + 4, 0x3fff);
    wr(DESC(1) + 8, (16u << 18) | p.tq);
    fill(DESC(1) + 16, 24, 9);
    txq_push(p.tc, DESC(0));
    txq_push(p.tc, DESC(1));
    WAIT_FOR(ring_occ(p.rq) == 2 && ring_occ(p.tq) == 2);
    g_assert_cmpuint(ring_occ(p.rq), ==, 2);
    g_assert_cmpuint(ring_occ(p.tq), ==, 2);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 0), ==, DESC(8));
    g_assert_cmphex(ring_ptr(RINGMEM(4), 1), ==, DESC(9));
    g_assert_cmpuint(pktlen(DESC(8)), ==, 40);
    g_assert_cmpuint(pktlen(DESC(9)), ==, 24);
    g_assert_true(same(BUF(0), BUF(8), 40));
    g_assert_true(same(DESC(1) + 16, BUF(9), 24));
    g_assert_cmphex(ring_ptr(RINGMEM(3), 0), ==, DESC(0));
    g_assert_cmphex(ring_ptr(RINGMEM(3), 1), ==, DESC(1));
    stop();
}

/*
 * Tables 10-42..10-46: the TR array at a stride of the record size (word
 * 1 26:24, code 3 = 128 bytes), the responses after the array at the
 * TR's index.  A type 15 TR is 64 bytes: the second half of record 0 holds
 * a decoy TR (where a 64-byte stride would put TR 1) that must not run.
 */
static void test_tr_record_128(void)
{
    uint64_t d = DESC(0);
    uint32_t q = GP_RING;

    start();
    fill(BUF(0), 64, 1);
    fill(BUF(2), 32, 2);
    qtest_memset(qts, BUF(5), 0, 64);
    bcopy_setup(CHAN, q);
    trpd_write(d, 2, 3, q);
    tr15_copy(trpd_tr(d, 3, 0), 0, BUF(0), BUF(1), 64);
    tr15_copy(trpd_tr(d, 3, 0) + 64, 0, BUF(0), BUF(5), 64);
    tr15_copy(trpd_tr(d, 3, 1), 0, BUF(2), BUF(3), 32);
    txq_push(CHAN, d);
    WAIT_FOR(ring_occ(q) == 1);
    g_assert_cmpuint(ring_occ(q), ==, 1);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_true(same(BUF(2), BUF(3), 32));
    g_assert_true(all_bytes(BUF(5), 64, 0));
    g_assert_cmphex(trpd_resp(d, 2, 3, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(d, 2, 3, 1) & 0xff, ==, 0);
    stop();
}

/*
 * Table 10-52 WAIT (bit 5, type 15): the next TR is not triggered until
 * all write status of this TR has landed: TR 1 reads what TR 0 wrote.
 */
static void test_tr_wait(void)
{
    uint64_t d = DESC(0);
    uint32_t q = GP_RING;

    start();
    fill(BUF(0), 256, 3);
    qtest_memset(qts, BUF(1), 0, 256);
    qtest_memset(qts, BUF(2), 0, 256);
    bcopy_setup(CHAN, q);
    trpd_write(d, 2, 2, q);
    tr15_copy(trpd_tr(d, 2, 0), TRF_WAIT, BUF(0), BUF(1), 256);
    tr15_copy(trpd_tr(d, 2, 1), 0, BUF(1), BUF(2), 256);
    txq_push(CHAN, d);
    WAIT_FOR(ring_occ(q) == 1);
    g_assert_cmpuint(ring_occ(q), ==, 1);
    g_assert_true(same(BUF(0), BUF(2), 256));
    g_assert_cmphex(trpd_resp(d, 2, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(d, 2, 2, 1) & 0xff, ==, 0);
    stop();
}

/*
 * 10.1.2.3.5.16: DICNT0 x DICNT1 x DICNT2 x DICNT3 must equal ICNT0 x
 * ICNT1 x ICNT2 x ICNT3, where zero counts are left out of both
 * products: ICNT1-3 = 0 against DICNT1-3 = 1, and
 * DICNT1-3 = 0 against ICNT1 = 2, are valid TRs (64 = 64).
 */
static void test_zero_counts(void)
{
    static const uint16_t i_a[4] = { 64, 0, 0, 0 }, d_a[4] = { 64, 1, 1, 1 };
    static const uint16_t i_b[4] = { 32, 2, 1, 1 }, d_b[4] = { 64, 0, 0, 0 };
    uint64_t d = DESC(0);
    uint32_t q = GP_RING;

    start();
    fill(BUF(0), 64, 7);
    qtest_memset(qts, BUF(1), 0, 64);
    qtest_memset(qts, BUF(2), 0, 64);
    bcopy_setup(CHAN, q);
    trpd_write(d, 2, 2, q);
    tr15_write(trpd_tr(d, 2, 0), TRF_TYPE(15), BUF(0), BUF(1), i_a, d_a);
    tr15_write(trpd_tr(d, 2, 1), TRF_TYPE(15), BUF(0), BUF(2), i_b, d_b);
    wr(trpd_tr(d, 2, 1) + 16, 32);                  /* DIM1 */
    txq_push(CHAN, d);
    WAIT_FOR(ring_occ(q) == 1);
    g_assert_cmpuint(ring_occ(q), ==, 1);
    g_assert_cmphex(trpd_resp(d, 2, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(d, 2, 2, 1) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_true(same(BUF(0), BUF(2), 64));
    stop();
}

/*
 * 10.1.3.10.2, Table 10-91: an unsupported TR type is answered at once
 * (04h), no data, no event output (not even the end of TR), only that TR
 * flushed, the channel's error flag set; the descriptor's next TR runs.
 * The next TR has SUPR_EVT (Table 10-65), so no event may come at all.
 */
static void test_tr_unsupported_flush(void)
{
    uint64_t d = DESC(0);
    uint32_t q = GP_RING, e = 4007, v = 201, b = 4;

    start();
    inta_map(e, v, b);
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    qtest_memset(qts, BUF(2), 0, 64);
    wr(tcfg(CHAN) + 0x20, e);
    wr(rcfg(CHAN) + 0x20, e);
    bcopy_setup(CHAN, q);
    trpd_write(d, 2, 2, q);
    tr15_copy(trpd_tr(d, 2, 0), 0, BUF(0), BUF(1), 64);
    wr(trpd_tr(d, 2, 0), TRF_TYPE(8));
    tr15_copy(trpd_tr(d, 2, 1), TRF_SUPR_EVT, BUF(0), BUF(2), 64);
    txq_push(CHAN, d);
    WAIT_FOR(ring_occ(q) == 1);
    run(5);
    g_assert_cmpuint(ring_occ(q), ==, 1);
    g_assert_cmphex(trpd_resp(d, 2, 2, 0) & 0xff, ==, 0x04);
    g_assert_cmphex(trpd_resp(d, 2, 2, 1) & 0xff, ==, 0);
    g_assert_true(all_bytes(BUF(1), 64, 0));
    g_assert_true(same(BUF(0), BUF(2), 64));
    g_assert_false(inta_bit(v, b));
    g_assert_cmphex((rd(trt(CHAN)) | rd(rrt(CHAN))) & CTL_ERROR, ==, CTL_ERROR);
    stop();
}

/* ---- split TR channels (TCFG/RCFG CHAN_TYPE 10, 10.1.3.8, 10.1.3.18) */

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
 * Tables 10-53..10-56: each TR type needs only its words, the others are
 * reserved: a type 0 TR (ICNT0, ADDR) with ICNT1 = 5 and DIM1 set reads 16
 * bytes; a type 2 TR (ICNT0-2, DIM1-2) with ICNT3 = 7 and DIM3 set reads
 * 2 x 2 rows; a type 3 TR (ICNT0-3, DIM1-3) reads 2 x 2 x 2 rows.  The Tx
 * side gathers onto PSI-L, the Rx side's one type 0 TR (with garbage in
 * its reserved words) writes the 16 + 32 + 64 bytes in a row.
 */
static void test_split_tr_types(void)
{
    static const uint16_t c0[4] = { 16, 5, 9, 9 };
    static const int32_t d0[4] = { 0, 0x100, 0x200, 0x300 };
    static const uint16_t c2[4] = { 8, 2, 2, 7 };
    static const int32_t d2[4] = { 0, 16, 64, 0x400 };
    static const uint16_t c3[4] = { 8, 2, 2, 2 };
    static const int32_t d3[4] = { 0, 16, 64, 256 };
    static const uint16_t cr[4] = { 112, 3, 3, 3 };
    static const int32_t dr[4] = { 0, 0x40, 0x80, 0xc0 };
    Pair p;
    uint64_t dst = BUF(1), x;

    start();
    pair_setup(&p, 10, 0);
    fill(BUF(0), 1024, 7);
    qtest_memset(qts, dst, 0xee, 256);
    trpd_write(DESC(8), 1, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(0), dst, cr, dr);
    fq_push(&p, DESC(8));
    trpd_write(DESC(0), 3, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(0), BUF(0), c0, d0);
    trs_write(trpd_tr(DESC(0), 2, 1), TRF_TYPE(2), BUF(0) + 0x100, c2, d2);
    trs_write(trpd_tr(DESC(0), 2, 2), TRF_TYPE(3), BUF(0) + 0x200, c3, d3);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1 && ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(trpd_resp(DESC(0), 3, 2, i) & 0xff, ==, 0);
    }
    g_assert_cmphex(trpd_resp(DESC(8), 1, 2, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), dst, 16));
    x = dst + 16;
    for (int k = 0; k < 2; k++) {
        for (int j = 0; j < 2; j++) {
            g_assert_true(same(BUF(0) + 0x100 + k * 64 + j * 16, x, 8));
            x += 8;
        }
    }
    for (int l = 0; l < 2; l++) {
        for (int k = 0; k < 2; k++) {
            for (int j = 0; j < 2; j++) {
                g_assert_true(same(BUF(0) + 0x200 + l * 256 + k * 64 + j * 16, x, 8));
                x += 8;
            }
        }
    }
    g_assert_cmpuint(x - dst, ==, 112);
    g_assert_true(all_bytes(dst + 112, 64, 0xee));
    stop();
}

/*
 * A split Rx channel with a TR descriptor fetched and part done: the Rx
 * descriptor has two 64-byte TRs; the Tx descriptor sends TR 0's 64 bytes
 * (not its last TR: no EOP, Table 10-92 note 4), then its TR 1 waits on
 * global trigger 0 (Table 10-52, TRIGGER0 = 1, the whole TR), which never
 * comes.  Rx TR 0 is complete, TR 1 prefetched and waiting.
 */
static void split_part_done(Pair *p)
{
    static const uint16_t c[4] = { 64, 1, 1, 1 };
    static const int32_t z[4] = { 0, 0, 0, 0 };

    pair_setup(p, 10, 0);
    fill(BUF(0), 128, 3);
    qtest_memset(qts, BUF(1), 0xee, 256);
    trpd_write(DESC(8), 2, 2, p->rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(0), BUF(1), c, z);
    trs_write(trpd_tr(DESC(8), 2, 1), TRF_TYPE(0), BUF(1) + 64, c, z);
    fq_push(p, DESC(8));
    trpd_write(DESC(0), 2, 2, p->tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(0), BUF(0), c, z);
    trs_write(trpd_tr(DESC(0), 2, 1), TRF_TYPE(0) | TRF_TRIG0(1) | TRF_TRIG0T(3),
              BUF(0) + 64, c, z);
    txq_push(p->tc, DESC(0));
    WAIT_FOR(trpd_resp(DESC(8), 2, 2, 0) != 0xffffffff);
    run(20);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 1), ==, 0xffffffff);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_cmpuint(ring_occ(p->rq), ==, 0);
}

/*
 * 10.1.2.4.1.1.6 (teardown flush) and 10.1.3.12 (graceful Rx teardown):
 * at the teardown the split Rx channel returns its prefetched TR with
 * status type 6 (Table 10-87) to the descriptor's return queue; the
 * teardown record (bit 31 = 0, channel 13:4, 3:0 = 1) goes to the RCQ.
 */
static void test_split_tdown_flush(void)
{
    Pair p;

    start();
    split_part_done(&p);
    wr(rrt(p.rc), CTL_EN | CTL_TDOWN);
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.rcq) == 1);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_EN, ==, 0);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 0), ==, DESC(8));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 1) & 0xff, ==, 0x06);
    g_assert_true(all_bytes(BUF(1) + 64, 64, 0xee));
    g_assert_cmpuint(ring_occ(p.rcq), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(6)), ==, ((uint32_t)p.rc << 4) | 1);
    stop();
}

/*
 * 10.1.3.12 forced Rx teardown: EN cleared, the descriptor in progress
 * returned with what it holds (TR 0's data and response), the teardown
 * record with bit 31 = 1 on the RCQ.
 */
static void test_split_rx_forced_tdown(void)
{
    Pair p;

    start();
    split_part_done(&p);
    wr(rrt(p.rc), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.rcq) == 1);
    g_assert_cmphex(rd(rrt(p.rc)) & CTL_EN, ==, 0);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 0), ==, DESC(8));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_true(all_bytes(BUF(1) + 64, 64, 0xee));
    g_assert_cmpuint(ring_occ(p.rcq), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(6)), ==,
                    0x80000000u | ((uint32_t)p.rc << 4) | 1);
    stop();
}

/*
 * 10.1.2.4.1.1.1 (transfer error) and 10.1.3.10.3 / Table 10-91 (bus
 * error): a TR whose read returns an error status ends with a response
 * of STATUS_TYPE 1 whose STATUS_INFO upper bit says read (1), a write
 * error the same with 0 (the 3-bit CBA status below it: TI gives no
 * encoding, not checked); the transfer goes on and the TR's completion
 * event is still produced.  An address in no region of Table 2-1 is
 * taken to answer with an error, as the independent DMA test does
 * (HW-VERIFY: TI gives no answer for it).
 */
#define NOWHERE 0x700000000000ULL
static void test_tr_bus_error_resp(void)
{
    uint64_t d = DESC(0), d1 = DESC(1);
    uint32_t q = GP_RING, e = 4008, v = 201, b = 5;
    uint32_t r;

    start();
    inta_map(e, v, b);
    fill(BUF(0), 64, 1);
    wr(tcfg(CHAN) + 0x20, e);
    wr(rcfg(CHAN) + 0x20, e);
    bcopy_setup(CHAN, q);
    trpd_write(d, 1, 2, q);
    tr15_copy(trpd_tr(d, 2, 0), 0, NOWHERE, BUF(1), 64);
    txq_push(CHAN, d);
    WAIT_FOR(ring_occ(q) == 1);
    run(5);
    g_assert_cmpuint(ring_occ(q), ==, 1);
    r = trpd_resp(d, 1, 2, 0);
    g_assert_cmphex(r & 0xf, ==, 1);
    g_assert_cmphex((r >> 7) & 1, ==, 1);
    g_assert_true(inta_bit(v, b));
    qtest_writeq(qts, INTA_VINT + 0x1000ULL * v + 0x18, 1ULL << b);
    g_assert_false(inta_bit(v, b));
    trpd_write(d1, 1, 2, q);
    tr15_copy(trpd_tr(d1, 2, 0), 0, BUF(0), NOWHERE, 64);
    txq_push(CHAN, d1);
    WAIT_FOR(ring_occ(q) == 2);
    run(5);
    g_assert_cmpuint(ring_occ(q), ==, 2);
    r = trpd_resp(d1, 1, 2, 0);
    g_assert_cmphex(r & 0xf, ==, 1);
    g_assert_cmphex((r >> 7) & 1, ==, 0);
    g_assert_true(inta_bit(v, b));
    stop();
}

/*
 * 10.1.3.13: RX_PAUSE takes the Rx channel out of arbitration, the flow
 * of data halts; clearing it puts the channel back, nothing else lost:
 * a packet sent while paused is not received, then arrives once.
 */
static void test_rx_pause(void)
{
    Pair p;

    start();
    pair_setup(&p, 2, 0);
    wr(rrt(p.rc), CTL_EN | (1u << 29));
    hpd_write(DESC(8), 0, 0, BUF(8), 512);
    hpd_write(DESC(9), 0, 0, BUF(9), 512);
    fq_push(&p, DESC(8));
    fq_push(&p, DESC(9));
    fill(BUF(0), 80, 8);
    hpd_write(DESC(0), 80, p.tq, BUF(0), 80);
    txq_push(p.tc, DESC(0));
    run(100);
    g_assert_cmpuint(ring_occ(p.rq), ==, 0);
    wr(rrt(p.rc), CTL_EN);
    WAIT_FOR(ring_occ(p.rq) == 1 && ring_occ(p.tq) == 1);
    run(50);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmpuint(pktlen(DESC(8)), ==, 80);
    g_assert_true(same(BUF(0), BUF(8), 80));
    stop();
}

/*
 * Table 10-65 CSF EOP (bit 7, FLAGS bit 31): the DMA sets EOP with the
 * last data of this TR; the next TR's data starts a new packet.  The Tx
 * descriptor's TR 0 (64 bytes) has CSF EOP, its TR 1 (64 bytes) is the
 * last.  The first Rx descriptor's one TR expects 128 bytes: it gets 64
 * and the EOP, a short packet (Table 10-90: STATUS_TYPE 5, INFO 0, the
 * rest of its buffer untouched, 10.1.3.20.2.5); TR 1's data lands in the
 * next Rx descriptor.
 */
static void test_split_csf_eop(void)
{
    static const uint16_t c64[4] = { 64, 1, 1, 1 };
    static const uint16_t c128[4] = { 128, 1, 1, 1 };
    static const int32_t z[4] = { 0, 0, 0, 0 };
    Pair p;

    start();
    pair_setup(&p, 10, 0);
    fill(BUF(0), 128, 5);
    qtest_memset(qts, BUF(1), 0xee, 256);
    qtest_memset(qts, BUF(2), 0xee, 256);
    trpd_write(DESC(8), 1, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(0), BUF(1), c128, z);
    trpd_write(DESC(9), 1, 2, p.rq);
    trs_write(trpd_tr(DESC(9), 2, 0), TRF_TYPE(0), BUF(2), c64, z);
    fq_push(&p, DESC(8));
    fq_push(&p, DESC(9));
    trpd_write(DESC(0), 2, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(0) | (1u << 31), BUF(0), c64, z);
    trs_write(trpd_tr(DESC(0), 2, 1), TRF_TYPE(0), BUF(0) + 64, c64, z);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.rq) == 2 && ring_occ(p.tq) == 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmpuint(ring_occ(p.rq), ==, 2);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 0), ==, DESC(8));
    g_assert_cmphex(ring_ptr(RINGMEM(4), 1), ==, DESC(9));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 2, 0) & 0xff, ==, 0x05);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_true(all_bytes(BUF(1) + 64, 64, 0xee));
    g_assert_cmphex(trpd_resp(DESC(9), 1, 2, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0) + 64, BUF(2), 64));
    stop();
}

/*
 * 10.1.3.20.2.6 (long packet) with Table 10-92 note 4 ("EOP on TR is
 * true for all PBV TRs, the final TR in a PBR, or if the user specified
 * EOP in the TR flags"): the Rx descriptor's one TR (64 bytes, CSF EOP
 * 0) is its final TR, so EOP on TR; the Tx packet is 128 bytes.  The TR
 * takes the first 64, ends with STATUS_TYPE 5, INFO 1 (Table 10-90), the
 * rest of the packet is discarded up to its EOP (the next Rx descriptor
 * stays on the free queue, its buffer untouched); a new TR starts with
 * the next packet, which lands in that next descriptor whole.
 */
static void test_split_long_final_tr(void)
{
    static const uint16_t c64[4] = { 64, 1, 1, 1 };
    static const uint16_t c128[4] = { 128, 1, 1, 1 };
    static const int32_t z[4] = { 0, 0, 0, 0 };
    Pair p;

    start();
    pair_setup(&p, 10, 0);
    fill(BUF(0), 256, 9);
    qtest_memset(qts, BUF(1), 0xee, 256);
    qtest_memset(qts, BUF(2), 0xee, 256);
    trpd_write(DESC(8), 1, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(0), BUF(1), c64, z);
    trpd_write(DESC(9), 1, 2, p.rq);
    trs_write(trpd_tr(DESC(9), 2, 0), TRF_TYPE(0), BUF(2), c64, z);
    fq_push(&p, DESC(8));
    fq_push(&p, DESC(9));
    trpd_write(DESC(0), 1, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(0), BUF(0), c128, z);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1 && ring_occ(p.rq) == 1);
    run(50);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 2, 0) & 0xff, ==, 0);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 0), ==, DESC(8));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 2, 0) & 0xff, ==, 0x15);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_true(all_bytes(BUF(1) + 64, 64, 0xee));
    g_assert_true(all_bytes(BUF(2), 128, 0xee));
    g_assert_cmphex(trpd_resp(DESC(9), 1, 2, 0), ==, 0xffffffff);

    /* the next packet starts a new TR: DESC(9) takes it whole */
    trpd_write(DESC(1), 1, 2, p.tq);
    trs_write(trpd_tr(DESC(1), 2, 0), TRF_TYPE(0), BUF(0) + 128, c64, z);
    txq_push(p.tc, DESC(1));
    WAIT_FOR(ring_occ(p.tq) == 2 && ring_occ(p.rq) == 2);
    g_assert_cmpuint(ring_occ(p.rq), ==, 2);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 1), ==, DESC(9));
    g_assert_cmphex(trpd_resp(DESC(9), 1, 2, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0) + 128, BUF(2), 64));
    g_assert_true(all_bytes(BUF(2) + 64, 64, 0xee));
    stop();
}

/*
 * Table 10-65 CSF EOL (6:4) at the levels above the line, with
 * 10.1.3.20.2.4 ("Each EOL that is received will cause the TR to advance
 * to the next specified loop iteration breaking as many intermediate loops
 * as are required") and Table 10-90 code 2 (an EOL early: short line,
 * response 25h).  The Tx split TR makes the EOLs (source encodings 2-4:
 * "SOL/EOL boundaries are each ICNT0 x ICNT1 [x ICNT2 [x ICNT3]] bytes",
 * 0: "SOL/EOL match SOP/EOP"), the Rx split TR takes them (destination
 * encodings 2-4: clear the rest of ICNT0/1 [/2] and increment ICNT2
 * [ICNT3], 4: "Move on to next TR").  The trunk cases
 * /j784s4-dma-op-rx/udma/rx-tr-eol-* show encodings 0 and 1.
 */
static const int32_t lin8[4] = { 0, 8, 16, 32 };

/*
 * Tx EOL 2: a type 2 TR of 8 x 2 x 3 bytes in a row puts an EOL after
 * each 16 bytes (not each 8).  Rx TR 0, type 2, EOL 2: planes of ICNT0 16
 * x ICNT1 2 (rows 16 apart), ICNT2 2 planes 64 apart.  Each 16 bytes and
 * its EOL fill row 0 of a plane; the EOL clears row 1 and goes on to the
 * next plane: 25h, rows 1 untouched; TR 0 has no plane left, so the third
 * line (and the EOP) goes to TR 1.
 */
static void test_split_eol_adv2(void)
{
    static const uint16_t ct[4] = { 8, 2, 3, 1 };
    static const uint16_t cr[4] = { 16, 2, 2, 1 };
    static const int32_t dr[4] = { 0, 16, 64, 0 };
    static const uint16_t c16[4] = { 16, 1, 1, 1 };
    static const int32_t z[4] = { 0, 0, 0, 0 };
    Pair p;

    start();
    pair_setup(&p, 10, 0);
    fill(BUF(0), 64, 11);
    qtest_memset(qts, BUF(1), 0xee, 256);
    qtest_memset(qts, BUF(2), 0xee, 256);
    trpd_write(DESC(8), 2, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(2) | TRF_EOL(2), BUF(1), cr, dr);
    trs_write(trpd_tr(DESC(8), 2, 1), TRF_TYPE(0), BUF(2), c16, z);
    fq_push(&p, DESC(8));
    trpd_write(DESC(0), 1, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(2) | TRF_EOL(2), BUF(0), ct, lin8);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1 && ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 2, 0) & 0xff, ==, 0);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(ring_ptr(RINGMEM(4), 0), ==, DESC(8));
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0x25);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 1) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 16));
    g_assert_true(all_bytes(BUF(1) + 16, 48, 0xee));
    g_assert_true(same(BUF(0) + 16, BUF(1) + 64, 16));
    g_assert_true(all_bytes(BUF(1) + 80, 176, 0xee));
    g_assert_true(same(BUF(0) + 32, BUF(2), 16));
    g_assert_true(all_bytes(BUF(2) + 16, 240, 0xee));
    stop();
}

/*
 * Tx EOL 3: a type 3 TR of 8 x 2 x 2 x 3 bytes in a row puts an EOL after
 * each 32 bytes.  Rx TR 0, type 3, EOL 3: cubes of 16 x 2 x 2 (64 bytes
 * in a row), ICNT3 2 cubes 128 apart.  Each 32 bytes and its EOL fill
 * half a cube; the EOL clears the rest and goes on to the next cube: 25h;
 * the third 32 bytes go to TR 1.  (Taken as EOL 2, the first 32 bytes
 * would be a whole plane and the second would land at byte 32.)
 */
static void test_split_eol_adv3(void)
{
    static const uint16_t ct[4] = { 8, 2, 2, 3 };
    static const uint16_t cr[4] = { 16, 2, 2, 2 };
    static const int32_t dr[4] = { 0, 16, 32, 128 };
    static const uint16_t c32[4] = { 32, 1, 1, 1 };
    static const int32_t z[4] = { 0, 0, 0, 0 };
    Pair p;

    start();
    pair_setup(&p, 10, 0);
    fill(BUF(0), 96, 13);
    qtest_memset(qts, BUF(1), 0xee, 512);
    qtest_memset(qts, BUF(2), 0xee, 256);
    trpd_write(DESC(8), 2, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(3) | TRF_EOL(3), BUF(1), cr, dr);
    trs_write(trpd_tr(DESC(8), 2, 1), TRF_TYPE(0), BUF(2), c32, z);
    fq_push(&p, DESC(8));
    trpd_write(DESC(0), 1, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(3) | TRF_EOL(3), BUF(0), ct, lin8);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1 && ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 2, 0) & 0xff, ==, 0);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0x25);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 1) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 32));
    g_assert_true(all_bytes(BUF(1) + 32, 96, 0xee));
    g_assert_true(same(BUF(0) + 32, BUF(1) + 128, 32));
    g_assert_true(all_bytes(BUF(1) + 160, 352, 0xee));
    g_assert_true(same(BUF(0) + 64, BUF(2), 32));
    g_assert_true(all_bytes(BUF(2) + 32, 224, 0xee));
    stop();
}

/*
 * EOL 4 both sides, and Tx EOL 0.  Tx TR 0 (16 bytes, EOL 4) puts an EOL
 * at its end; Tx TR 1 (8 x 4 bytes, EOL 0) none before its EOP.  Rx TR 0
 * (64 bytes, EOL 4) ends at the EOL after 16 bytes ("Move on to next
 * TR"): 25h, bytes 16-63 untouched; Rx TR 1 (16 x 2, EOL 4) takes the 32
 * bytes whole (an EOL every 8 bytes would have ended it after 8): 0.
 */
static void test_split_eol_adv4(void)
{
    static const uint16_t ct0[4] = { 16, 1, 1, 1 };
    static const uint16_t ct1[4] = { 8, 4, 1, 1 };
    static const uint16_t cr0[4] = { 64, 1, 1, 1 };
    static const uint16_t cr1[4] = { 16, 2, 1, 1 };
    static const int32_t d16[4] = { 0, 16, 0, 0 };
    Pair p;

    start();
    pair_setup(&p, 10, 0);
    fill(BUF(0), 64, 17);
    qtest_memset(qts, BUF(1), 0xee, 256);
    qtest_memset(qts, BUF(2), 0xee, 256);
    trpd_write(DESC(8), 2, 2, p.rq);
    trs_write(trpd_tr(DESC(8), 2, 0), TRF_TYPE(0) | TRF_EOL(4), BUF(1), cr0, lin8);
    trs_write(trpd_tr(DESC(8), 2, 1), TRF_TYPE(1) | TRF_EOL(4), BUF(2), cr1, d16);
    fq_push(&p, DESC(8));
    trpd_write(DESC(0), 2, 2, p.tq);
    trs_write(trpd_tr(DESC(0), 2, 0), TRF_TYPE(0) | TRF_EOL(4), BUF(0), ct0, lin8);
    trs_write(trpd_tr(DESC(0), 2, 1), TRF_TYPE(1), BUF(0) + 16, ct1, lin8);
    txq_push(p.tc, DESC(0));
    WAIT_FOR(ring_occ(p.tq) == 1 && ring_occ(p.rq) == 1);
    g_assert_cmpuint(ring_occ(p.tq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 2, 1) & 0xff, ==, 0);
    g_assert_cmpuint(ring_occ(p.rq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 0) & 0xff, ==, 0x25);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 2, 1) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 16));
    g_assert_true(all_bytes(BUF(1) + 16, 240, 0xee));
    g_assert_true(same(BUF(0) + 16, BUF(2), 32));
    g_assert_true(all_bytes(BUF(2) + 32, 224, 0xee));
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    qtest_add_func("/j784s4-dma-arch/buf-anywhere", test_buf_anywhere);
    qtest_add_func("/j784s4-dma-arch/host-swdata", test_host_swdata);
    qtest_add_func("/j784s4-dma-arch/pkt-len-truncate", test_pkt_len_truncate);
    qtest_add_func("/j784s4-dma-arch/pkt-len-all", test_pkt_len_all);
    qtest_add_func("/j784s4-dma-arch/pkt-len-zero", test_pkt_len_zero);
    qtest_add_func("/j784s4-dma-arch/retpolicy1-order", test_retpolicy1_order);
    qtest_add_func("/j784s4-dma-arch/mixed-desc-types", test_mixed_desc_types);
    qtest_add_func("/j784s4-dma-arch/tr-record-128", test_tr_record_128);
    qtest_add_func("/j784s4-dma-arch/tr-wait", test_tr_wait);
    qtest_add_func("/j784s4-dma-arch/zero-counts", test_zero_counts);
    qtest_add_func("/j784s4-dma-arch/tr-unsupported-flush", test_tr_unsupported_flush);
    qtest_add_func("/j784s4-dma-arch/split-tr-types", test_split_tr_types);
    qtest_add_func("/j784s4-dma-arch/split-tdown-flush", test_split_tdown_flush);
    qtest_add_func("/j784s4-dma-arch/split-rx-forced-tdown", test_split_rx_forced_tdown);
    qtest_add_func("/j784s4-dma-arch/tr-bus-error-resp", test_tr_bus_error_resp);
    qtest_add_func("/j784s4-dma-arch/rx-pause", test_rx_pause);
    qtest_add_func("/j784s4-dma-arch/split-csf-eop", test_split_csf_eop);
    qtest_add_func("/j784s4-dma-arch/split-long-final-tr", test_split_long_final_tr);
    qtest_add_func("/j784s4-dma-arch/split-eol-adv2", test_split_eol_adv2);
    qtest_add_func("/j784s4-dma-arch/split-eol-adv3", test_split_eol_adv3);
    qtest_add_func("/j784s4-dma-arch/split-eol-adv4", test_split_eol_adv4);
    return g_test_run();
}
