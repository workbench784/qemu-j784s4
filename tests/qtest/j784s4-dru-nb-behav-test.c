/*
 * QTest: behaviours of TRM SPRUJ52E 10.1.1 and 10.4 (DRU) that
 * j784s4-dru-test and ti-k3-navss-test do not show. On the J784S4's
 * COMPUTE_CLUSTER0 DRU0 (hw/dma/ti-k3-dru.c):
 * circular addressing (FMTFLAGS AMODE 1: 10.1.2.3.6.1.2, 10.1.2.3.6.2,
 * 10.1.2.3.6.6.1, Tables 10-79 to 10-82, 10.4.3.5.2) on either side of a
 * block move, the reserved AMx value (Table 10-89 INFO 8), and the
 * independent 48-bit source and destination addresses of 10.4.1 (DDR
 * above 4 GB). On the main NAVSS ring accelerator (hw/dma/ti-k3-ringacc.c,
 * 10.1.1.2-10.1.1.3): proxy bursts, independent proxy threads, element
 * sizes 4 to 256 bytes. On the main NAVSS INTA (10.1.1.5): multicast.
 *
 * Expectations come from the TRM's address_add() and mask computation
 * code; the TRs are written as TI's PDK CSL_druChSubmitTr() writes them
 * (32-bit words 1-15, then word 0 submits; TRM 10.4.3.1.3.1).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define DRU                 0x6D000000ULL
#define CHNRT_CFG(c)        (DRU + 0x40000 + (c) * 0x100)
#define CHNRT_OES(c)        (DRU + 0x40020 + (c) * 0x100)
#define CHNRT_SCHED(c)      (DRU + 0x40060 + (c) * 0x100)
#define CHRT_CTL(c)         (DRU + 0x60000 + (c) * 0x100)
#define CHRT_DET(c)         (DRU + 0x60010 + (c) * 0x100)
#define CORE(c, k)          (DRU + 0xA0000 + (c) * 0x100 + (k) * 0x40)

#define CTL_EN              0x80000000u

/* FMTFLAGS (Table 10-68) and its circular AMODE SPECIFIC field (10-79) */
#define FMT_CIRC            0x1u                /* AMODE 1 */
#define FMT_DIR_DST         0x8u                /* DIR 1: destination */
#define FMT_CBK0(v)         ((uint32_t)(v) << 16)
#define FMT_CBK1(v)         ((uint32_t)(v) << 20)
#define FMT_AM(l, v)        ((uint32_t)(v) << (24 + 2 * (l)))

#define SRC                 0x80300000ULL       /* DDR, below 4 GB */
#define DST                 0x80400000ULL
#define HI                  0x880000000ULL      /* DDR bank 2 (-m 3G) */

typedef struct TR {
    uint32_t flags;
    uint16_t icnt[4];
    int32_t dim[4];
    uint64_t addr;
    uint32_t fmt;
    uint16_t dicnt[4];
    int32_t ddim[4];
    uint64_t daddr;
} TR;

/* TRM Tables 10-59 (type 8) and 10-60 (type 9): the 64-byte record */
static void submit(QTestState *qts, int ch, int set, const TR *t)
{
    uint8_t b[64];

    memset(b, 0, sizeof(b));
    stl_le_p(b + 0, t->flags);
    stw_le_p(b + 4, t->icnt[0]);
    stw_le_p(b + 6, t->icnt[1]);
    stq_le_p(b + 8, t->addr);
    stl_le_p(b + 16, t->dim[1]);
    stw_le_p(b + 20, t->icnt[2]);
    stw_le_p(b + 22, t->icnt[3]);
    stl_le_p(b + 24, t->dim[2]);
    stl_le_p(b + 28, t->dim[3]);
    stl_le_p(b + 32, t->fmt);
    stl_le_p(b + 36, t->ddim[1]);
    stq_le_p(b + 40, t->daddr);
    stl_le_p(b + 48, t->ddim[2]);
    stl_le_p(b + 52, t->ddim[3]);
    stw_le_p(b + 56, t->dicnt[0]);
    stw_le_p(b + 58, t->dicnt[1]);
    stw_le_p(b + 60, t->dicnt[2]);
    stw_le_p(b + 62, t->dicnt[3]);
    for (int i = 1; i < 16; i++) {
        qtest_writel(qts, CORE(ch, set) + 4 * i, ldl_le_p(b + 4 * i));
    }
    qtest_writel(qts, CORE(ch, set), ldl_le_p(b));
}

/* A direct-TR channel (CHAN_TYPE_OWNER 0) on queue 0, no event, enabled */
static void chan_open(QTestState *qts, int ch)
{
    qtest_writel(qts, CHRT_CTL(ch), 0);
    qtest_writeq(qts, CHNRT_CFG(ch), 0);
    qtest_writeq(qts, CHNRT_OES(ch), 0xffff);
    qtest_writeq(qts, CHNRT_SCHED(ch), 0);
    qtest_writel(qts, CHRT_CTL(ch), CTL_EN);
}

/* Type 8 (4D block move), one row of @n bytes, no trigger, no event */
static TR tr_row(uint64_t src, uint64_t dst, uint16_t n, uint32_t fmt)
{
    TR t = {
        .flags = 8, .icnt = { n, 1, 1, 1 }, .addr = src, .fmt = fmt,
        .daddr = dst,
    };

    return t;
}

static void fill(QTestState *qts, uint64_t a, uint8_t seed, size_t n)
{
    g_autofree uint8_t *b = g_malloc(n);

    for (size_t i = 0; i < n; i++) {
        b[i] = seed + i * 7 + (i >> 8) * 3;
    }
    qtest_memwrite(qts, a, b, n);
}

static uint8_t det(QTestState *qts, int ch)
{
    return qtest_readq(qts, CHRT_DET(ch)) & 0xff;
}

/*
 * Source side, ICNT0 loop on circular block 0 (CBK0 0: 512 bytes): a
 * 1024-byte row read from 0x100 into its 512-byte block goes to the
 * block's end, wraps to its start, and so on; the bytes past the block
 * are never read; the destination stays linear (DIR 0).
 */
static void test_circular_src(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint8_t src[1024], got[1024], want[1024];
    TR t = tr_row(SRC + 0x100, DST, 1024,
                  FMT_CIRC | FMT_CBK0(0) | FMT_AM(0, 1));

    fill(qts, SRC, 1, 1024);
    qtest_memread(qts, SRC, src, sizeof(src));
    chan_open(qts, 0);
    submit(qts, 0, 2, &t);
    g_assert_cmphex(det(qts, 0), ==, 0);
    memcpy(want, src + 0x100, 0x100);
    memcpy(want + 0x100, src, 0x200);
    memcpy(want + 0x300, src, 0x100);
    qtest_memread(qts, DST, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), want, sizeof(want));

    /* AMODE 0, the same TR: linear, the 1024 bytes from 0x100 */
    t.fmt = 0;
    t.daddr = DST + 0x1000;
    submit(qts, 0, 2, &t);
    qtest_memread(qts, DST + 0x1000, got, 0x300);
    g_assert_cmpmem(got, 0x300, src + 0x100, 0x300);
    qtest_quit(qts);
}

/*
 * Destination side (DIR 1), the ICNT1 loop on circular block 1 (CBK0 0,
 * CBK1 0: 1 KB), ICNT0 linear: 24 rows of 64 bytes, DDIM1 128, from 0x40
 * into a 1 KB block: rows 0-7 at 0x40 + 128 i, rows 8-15 and 16-23 over
 * them again; the gaps and everything past the block untouched; the
 * source linear.
 */
static void test_circular_dst_level1(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint8_t src[24 * 64], got[0x500], want[0x500];
    TR t = {
        .flags = 8,
        .icnt = { 64, 24, 1, 1 }, .dim = { 0, 64, 0, 0 }, .addr = SRC,
        .fmt = FMT_CIRC | FMT_DIR_DST | FMT_CBK0(0) | FMT_CBK1(0) |
               FMT_AM(1, 2),
        .ddim = { 0, 128, 0, 0 }, .daddr = DST + 0x40,
    };

    fill(qts, SRC, 5, sizeof(src));
    qtest_memread(qts, SRC, src, sizeof(src));
    chan_open(qts, 1);
    submit(qts, 1, 0, &t);
    g_assert_cmphex(det(qts, 1), ==, 0);
    memset(want, 0, sizeof(want));
    for (int i = 0; i < 24; i++) {
        memcpy(want + 0x40 + 128 * (i % 8), src + 64 * i, 64);
    }
    qtest_memread(qts, DST, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), want, sizeof(want));

    /*
     * Both: ICNT0 on block 0 (512 bytes) and ICNT1 on block 1 (CBK1 1:
     * 2^(0 + 1 + 10) = 2 KB), source side: row 0 reads 0x1C0-0x1FF then
     * 0x000-0x03F of its 512-byte block (128 bytes), row 1 starts at
     * 0x1C0 + 0x400 = 0x5C0 in the 2 KB block, wraps at 0x600 to 0x400
     */
    fill(qts, SRC, 9, 0x800);
    qtest_memread(qts, SRC, src, 0x600);
    t = (TR) {
        .flags = 8,
        .icnt = { 128, 2, 1, 1 }, .dim = { 0, 0x400, 0, 0 },
        .addr = SRC + 0x1c0,
        .fmt = FMT_CIRC | FMT_CBK0(0) | FMT_CBK1(1) | FMT_AM(0, 1) |
               FMT_AM(1, 2),
        .ddim = { 0, 128, 0, 0 }, .daddr = DST + 0x2000,
    };
    submit(qts, 1, 0, &t);
    g_assert_cmphex(det(qts, 1), ==, 0);
    memcpy(want, src + 0x1c0, 0x40);
    memcpy(want + 0x40, src, 0x40);
    memcpy(want + 0x80, src + 0x5c0, 0x40);
    memcpy(want + 0xc0, src + 0x400, 0x40);
    qtest_memread(qts, DST + 0x2000, got, 0x100);
    g_assert_cmpmem(got, 0x100, want, 0x100);
    qtest_quit(qts);
}

/*
 * A reserved AMx (11b, Table 10-82) in a circular TR: unsupported
 * feature (STATUS_TYPE 4), INFO 8 "AMODE SPECIFIC Field not supported"
 * (Table 10-89), no data; AMODE 2 (reserved, beyond DRU_CAPABILITIES'
 * AMODE field 1): INFO 4 "AMODE not supported"
 */
static void test_circular_reserved(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t = tr_row(SRC, DST, 64, FMT_CIRC | FMT_AM(2, 3));

    fill(qts, SRC, 3, 64);
    chan_open(qts, 2);
    submit(qts, 2, 1, &t);
    g_assert_cmphex(det(qts, 2), ==, 0x84);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_writel(qts, CHRT_CTL(2), CTL_EN | 0x40000000u);   /* teardown */
    chan_open(qts, 2);
    t.fmt = 2;
    submit(qts, 2, 1, &t);
    g_assert_cmphex(det(qts, 2), ==, 0x44);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_quit(qts);
}

/*
 * 10.4.1 "Independent 48-bit address fields for source and destinations"
 * and independent indices: low DDR to DDR above 4 GB (0x8_8000_0000,
 * the EVM's bank 2), then a type 9 repack from there to there, and back
 * down
 */
static void test_addr48(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -m 3G");
    uint8_t src[256], got[64], want[64];
    TR t = tr_row(SRC, HI + 0x1000, 256, 0);

    fill(qts, SRC, 11, sizeof(src));
    qtest_memread(qts, SRC, src, sizeof(src));
    chan_open(qts, 3);
    submit(qts, 3, 2, &t);
    g_assert_cmphex(det(qts, 3), ==, 0);
    qtest_memread(qts, HI + 0x1000, got, 64);
    g_assert_cmpmem(got, 64, src, 64);
    qtest_memread(qts, HI + 0x10c0, got, 64);
    g_assert_cmpmem(got, 64, src + 0xc0, 64);

    /* type 9: 4 x 16 bytes at stride 64 above 4 GB, packed above 4 GB */
    t = (TR) {
        .flags = 9,
        .icnt = { 16, 4, 1, 1 }, .dim = { 0, 64, 0, 0 },
        .addr = HI + 0x1000,
        .dicnt = { 64, 1, 1, 1 }, .ddim = { 0, 64, 0, 0 },
        .daddr = HI + 0x20000,
    };
    submit(qts, 3, 2, &t);
    g_assert_cmphex(det(qts, 3), ==, 0);
    for (int r = 0; r < 4; r++) {
        memcpy(want + 16 * r, src + 64 * r, 16);
    }
    qtest_memread(qts, HI + 0x20000, got, 64);
    g_assert_cmpmem(got, 64, want, 64);

    /* and down below 4 GB again */
    t = tr_row(HI + 0x20000, DST, 64, 0);
    submit(qts, 3, 2, &t);
    g_assert_cmphex(det(qts, 3), ==, 0);
    qtest_memread(qts, DST, got, 64);
    g_assert_cmpmem(got, 64, want, 64);
    qtest_quit(qts);
}

/*
 * TRM 10.1.1.2-10.1.1.3 (the ring accelerator and its proxy, details in
 * 10.2.4/10.2.5; workbook sheet 201 RING_SIZE, sheet 193 PROXY_CTL): the
 * main NAVSS ringacc, rings configured through CFG as the firmware does
 * (RING_BA_LO/HI, RING_SIZE: QMODE 31:30 1 message, ELSIZE 26:24 4 << n
 * bytes, count), its proxy threads (PROXY_CTL ELSIZE 26:24, MODE 17:16
 * 0 head 1 tail, QUEUE 15:0; the element right-justified in the 512-byte
 * window at +200h, ending at its completion byte +3FFh).
 */
#define RA_CFG(r)           (0x31080000ULL + 0x100ULL * (r))
#define RA_RT(r)            (0x3c000000ULL + 0x1000ULL * (r))
#define RA_PROXY(p)         (0x33000000ULL + 0x1000ULL * (p))
#define PX_DATA(p, off)     (RA_PROXY(p) + 0x200 + (off))
#define PX_STATUS(p)        (RA_PROXY(p) + 0x4)
#define RING_MEM            0x80600000ULL

static void ring_setup(QTestState *qts, int ring, uint64_t base,
                       uint32_t elsize, uint32_t count)
{
    qtest_writel(qts, RA_CFG(ring) + 0x40, (uint32_t)base);
    qtest_writel(qts, RA_CFG(ring) + 0x44, base >> 32);
    qtest_writel(qts, RA_CFG(ring) + 0x48,
                 (1U << 30) | (elsize << 24) | count);
}

static uint32_t ra_occ(QTestState *qts, int ring)
{
    return qtest_readl(qts, RA_RT(ring) + 0x18);
}

static void proxy_ctl(QTestState *qts, int p, uint32_t elsize,
                      uint32_t mode, int ring)
{
    qtest_writel(qts, RA_PROXY(p), (elsize << 24) | (mode << 16) | ring);
}

/*
 * 10.1.1.3: CPU-size writes collect in the proxy thread's buffer and the
 * write of the completion byte sends the whole element to the queue as
 * one push; the first read pulls the whole element from the queue, the
 * later reads come from the buffer
 */
static void test_ra_proxy_burst(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    ring_setup(qts, 901, RING_MEM, 2, 4);               /* 16-byte */
    proxy_ctl(qts, 7, 2, 1, 901);                       /* tail push */
    qtest_writeq(qts, PX_DATA(7, 0x1f0), 0x1111111111111111ULL);
    g_assert_cmpuint(ra_occ(qts, 901), ==, 0);
    g_assert_cmphex(qtest_readq(qts, RING_MEM), ==, 0);
    qtest_writeq(qts, PX_DATA(7, 0x1f8), 0x2222222222222222ULL);
    g_assert_cmpuint(ra_occ(qts, 901), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_MEM), ==, 0x1111111111111111ULL);
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 8), ==,
                    0x2222222222222222ULL);
    /* four 32-bit writes: one push, at the fourth */
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, PX_DATA(7, 0x1f0 + 4 * i), 0xa0 + i);
        g_assert_cmpuint(ra_occ(qts, 901), ==, i < 3 ? 1 : 2);
    }
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 0x10), ==,
                    0x000000a1000000a0ULL);
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 0x18), ==,
                    0x000000a3000000a2ULL);
    /* head pop: the first read takes the element off the queue */
    proxy_ctl(qts, 7, 2, 0, 901);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(7, 0x1f0)), ==,
                    0x1111111111111111ULL);
    g_assert_cmpuint(ra_occ(qts, 901), ==, 1);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(7, 0x1f8)), ==,
                    0x2222222222222222ULL);
    g_assert_cmpuint(ra_occ(qts, 901), ==, 1);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, PX_DATA(7, 0x1f0 + 4 * i)), ==,
                        0xa0 + i);
        g_assert_cmpuint(ra_occ(qts, 901), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, PX_STATUS(7)), ==, 0);
    qtest_quit(qts);
}

/*
 * 10.1.1.3: one burst per thread at a time, the threads independent of
 * each other, each reaching any queue by its PROXY_CTL
 */
static void test_ra_proxy_threads(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    ring_setup(qts, 901, RING_MEM, 2, 4);
    ring_setup(qts, 902, RING_MEM + 0x1000, 2, 4);
    proxy_ctl(qts, 7, 2, 1, 901);
    proxy_ctl(qts, 8, 2, 1, 902);
    /* thread 7 half way through a message, thread 8 a whole one */
    qtest_writeq(qts, PX_DATA(7, 0x1f0), 0x7070707070707070ULL);
    qtest_writeq(qts, PX_DATA(8, 0x1f0), 0x8080808080808080ULL);
    qtest_writeq(qts, PX_DATA(8, 0x1f8), 0x8181818181818181ULL);
    g_assert_cmpuint(ra_occ(qts, 902), ==, 1);
    g_assert_cmpuint(ra_occ(qts, 901), ==, 0);
    qtest_writeq(qts, PX_DATA(7, 0x1f8), 0x7171717171717171ULL);
    g_assert_cmpuint(ra_occ(qts, 901), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING_MEM), ==, 0x7070707070707070ULL);
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 8), ==,
                    0x7171717171717171ULL);
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 0x1000), ==,
                    0x8080808080808080ULL);
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 0x1008), ==,
                    0x8181818181818181ULL);
    /* thread 7 pointed at queue 902: its next message goes there */
    proxy_ctl(qts, 7, 2, 1, 902);
    qtest_writeq(qts, PX_DATA(7, 0x1f0), 1);
    qtest_writeq(qts, PX_DATA(7, 0x1f8), 2);
    g_assert_cmpuint(ra_occ(qts, 902), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RING_MEM + 0x1018), ==, 2);
    /* a second burst inside the first (a read in a write): an error */
    qtest_writeq(qts, PX_DATA(8, 0x1f0), 3);
    qtest_readq(qts, PX_DATA(8, 0x1f8));
    g_assert_cmphex(qtest_readl(qts, PX_STATUS(8)), ==, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, PX_STATUS(7)), ==, 0);
    g_assert_cmpuint(ra_occ(qts, 902), ==, 2);
    qtest_quit(qts);
}

/*
 * 10.1.1.2 and RING_SIZE ELSIZE: an element size per ring, 4 bytes (0)
 * to 256 bytes (6); 7 is reserved (the write is not taken)
 */
static void test_ra_elsize(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t big = RING_MEM + 0x2000;

    ring_setup(qts, 903, RING_MEM, 0, 4);               /* 4 bytes */
    proxy_ctl(qts, 10, 0, 1, 903);
    qtest_writel(qts, PX_DATA(10, 0x1fc), 0xabcd1234);
    qtest_writel(qts, PX_DATA(10, 0x1fc), 0x5678ef01);
    g_assert_cmpuint(ra_occ(qts, 903), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RING_MEM), ==, 0xabcd1234);
    g_assert_cmphex(qtest_readl(qts, RING_MEM + 4), ==, 0x5678ef01);

    ring_setup(qts, 904, big, 6, 2);                    /* 256 bytes */
    proxy_ctl(qts, 11, 6, 1, 904);
    for (int m = 0; m < 2; m++) {
        for (int i = 0; i < 32; i++) {
            g_assert_cmpuint(ra_occ(qts, 904), ==, m);
            qtest_writeq(qts, PX_DATA(11, 0x100 + 8 * i), 0x100 * m + i + 1);
        }
        g_assert_cmpuint(ra_occ(qts, 904), ==, m + 1);
    }
    for (int i = 0; i < 64; i++) {
        g_assert_cmphex(qtest_readq(qts, big + 8 * i), ==,
                        0x100 * (i / 32) + i % 32 + 1);
    }
    proxy_ctl(qts, 11, 6, 0, 904);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(11, 0x100)), ==, 1);
    g_assert_cmpuint(ra_occ(qts, 904), ==, 1);
    g_assert_cmphex(qtest_readq(qts, PX_DATA(11, 0x1f8)), ==, 32);
    /* ELSIZE 7: reserved, RING_SIZE keeps its value */
    qtest_writel(qts, RA_CFG(904) + 0x48, (1U << 30) | (7 << 24) | 2);
    g_assert_cmphex(qtest_readl(qts, RA_CFG(904) + 0x48), ==,
                    (1U << 30) | (6 << 24) | 2);
    g_assert_cmpuint(ra_occ(qts, 904), ==, 1);
    qtest_quit(qts);
}

/*
 * TRM 10.1.1.5 (details 10.2.7.2.2.7-8): the main NAVSS INTA turns a
 * local event into a global one (L2G LEVI_MAP_j at 0x31100000 + 20h j)
 * and splits a multicast event in two (GEVI_MCMAP_j at 0x31110000 +
 * 20h j: GEVIDX0 15:0, GEVIDX1 47:32), each global event set in its VINT
 * bit by IMAP (0x30940000 + 8 e: REGNUM 16:8, BITNUM 5:0). The local
 * event: NAVSS0 mailbox 0's user 0 interrupt, LEVI 52 (appendix sheet 1),
 * raised by a message in queue 0; the multicast event: MEVT 2 (the main
 * INTA's MEVT range starts at global event 32768, TISCI J784S4 "Global
 * Events").
 */
#define INTA_IMAP(e)        (0x30940000ULL + 8 * (e))
#define INTA_L2G(l)         (0x31100000ULL + 0x20 * (l))
#define INTA_MCMAP(j)       (0x31110000ULL + 0x20 * (j))
#define INTA_STATUS(v)      (0x33d00000ULL + 0x1000 * (v) + 0x10)
#define MBOX0               0x31f80000ULL

static void test_inta_mcast(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writeq(qts, INTA_IMAP(62), (11 << 8) | 1);
    qtest_writeq(qts, INTA_IMAP(63), (12 << 8) | 2);
    qtest_writeq(qts, INTA_MCMAP(2), (63ULL << 32) | 62);
    qtest_writeq(qts, INTA_L2G(52), (1u << 31) | (32768 + 2));
    qtest_writel(qts, MBOX0 + 0x108, 1);        /* IRQ_ENABLE_SET_0 NEWMSG0 */
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(11)), ==, 0);
    qtest_writel(qts, MBOX0 + 0x40, 0x1234);    /* MESSAGE_0 */
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(11)), ==, 1ULL << 1);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(12)), ==, 1ULL << 2);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dru-nb-behav/circular-src", test_circular_src);
    qtest_add_func("/j784s4-dru-nb-behav/circular-dst-level1",
                   test_circular_dst_level1);
    qtest_add_func("/j784s4-dru-nb-behav/circular-reserved",
                   test_circular_reserved);
    qtest_add_func("/j784s4-dru-nb-behav/addr48", test_addr48);
    qtest_add_func("/j784s4-dru-nb-behav/ra-proxy-burst",
                   test_ra_proxy_burst);
    qtest_add_func("/j784s4-dru-nb-behav/ra-proxy-threads",
                   test_ra_proxy_threads);
    qtest_add_func("/j784s4-dru-nb-behav/ra-elsize", test_ra_elsize);
    qtest_add_func("/j784s4-dru-nb-behav/inta-mcast", test_inta_mcast);
    return g_test_run();
}
