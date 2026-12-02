/*
 * QTest: the TR formats the J784S4's COMPUTE_CLUSTER0 DRU0 offers in
 * DRU_CAPABILITIES (hw/dma/ti-k3-dru.c): FMTFLAGS ELTYPE element sizes
 * (TRM SPRUJ52E 10.1.2.3.5.1, 10.1.2.3.6.3, Table 10-70) and DFMT
 * constant copy (10.1.2.3.6.4, Table 10-71), SECTR 1 secondary TRs
 * with multiple buffer interleave (10.1.2.3.6.5, Tables 10-72 to
 * 10-78); the formats left out and
 * the ones beyond the capability end as unsupported features (Table
 * 10-89). Rows H62, H83, H84, H86-H91 of TRM 10.1.2 and R28 of
 * TRM 10.4.3.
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
#define CHRT_SWTRIG(c)      (DRU + 0x60008 + (c) * 0x100)
#define CHRT_DET(c)         (DRU + 0x60010 + (c) * 0x100)
#define CHRT_CNT(c)         (DRU + 0x60018 + (c) * 0x100)
#define CORE(c, k)          (DRU + 0xA0000 + (c) * 0x100 + (k) * 0x40)

#define CTL_EN              0x80000000u
#define CTL_TDOWN           0x40000000u

#define SRC                 0x80100000ULL
#define DST                 0x80200000ULL
#define CH                  4
#define PAD                 0xEE        /* the destination before a TR */
#define AREA                0x400

/* FMTFLAGS (Table 10-68) */
#define ELTYPE(x)           ((uint32_t)(x) << 4)
#define DFMT(x)             ((uint32_t)(x) << 8)

/* Table 10-70: the bits of an element, ELTYPE 0-7 */
static const unsigned el_bits[] = { 8, 12, 16, 24, 32, 64, 128, 256 };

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

/* As PDK CSL_druChSubmitTr(): 32-bit words 1-15, then word 0 submits */
static void submit(QTestState *qts, const TR *t)
{
    uint8_t b[64] = { 0 };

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
        qtest_writel(qts, CORE(CH, 2) + 4 * i, ldl_le_p(b + 4 * i));
    }
    qtest_writel(qts, CORE(CH, 2), ldl_le_p(b));
}

/*
 * A fresh channel (a teardown clears the error detail of the TR before),
 * a destination of PAD bytes, then the TR. Returns STATUS_DET's CMD_ID
 * and TYPE/INFO.
 */
static uint32_t run(QTestState *qts, const TR *t)
{
    qtest_writel(qts, CHRT_CTL(CH), CTL_EN | CTL_TDOWN);
    qtest_writel(qts, CHRT_CTL(CH), 0);
    qtest_writeq(qts, CHNRT_CFG(CH), 0);
    qtest_writeq(qts, CHNRT_OES(CH), 0xffff);
    qtest_writeq(qts, CHNRT_SCHED(CH), 3);
    qtest_writel(qts, CHRT_CTL(CH), CTL_EN);
    qtest_memset(qts, DST, PAD, AREA);
    submit(qts, t);
    return qtest_readq(qts, CHRT_DET(CH)) & 0xffff;
}

static void fill_src(QTestState *qts, uint8_t *src)
{
    for (int i = 0; i < AREA; i++) {
        src[i] = 0x11 + i * 13;
    }
    qtest_memwrite(qts, SRC, src, AREA);
}

/* The destination is still all PAD from @from on */
static void assert_pad(const uint8_t *dst, unsigned from)
{
    for (unsigned i = from; i < AREA; i++) {
        g_assert_cmphex(dst[i], ==, PAD);
    }
}

/*
 * H62 (10.1.2.3.5.1) and H83 (10.1.2.3.6.3, Table 10-70 encodings 0-7):
 * a row is ICNT0 elements, ICNT0 x the element size rounded up to a
 * byte; DIM1 / DDIM1 stay address offsets. 5 elements x 2 rows per
 * element type: 5, 8 (7.5 rounded up), 10, 15, 20, 40, 80 and 160 bytes
 * a row. STATUS_CNT counts elements.
 */
static void test_eltype_sizes(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint8_t src[AREA], dst[AREA];

    fill_src(qts, src);
    g_assert_cmphex((qtest_readq(qts, DRU + 8) >> 35) & 0xf, ==, 0xb);
    for (unsigned el = 0; el < ARRAY_SIZE(el_bits); el++) {
        unsigned row = DIV_ROUND_UP(5 * el_bits[el], 8);
        TR t = {
            .flags = 8 | (0x40 + el) << 16, .fmt = ELTYPE(el),
            .icnt = { 5, 2, 1, 1 }, .dim = { 0, 0x200, 0, 0 }, .addr = SRC,
            .ddim = { 0, 0x100, 0, 0 }, .daddr = DST,
        };

        g_assert_cmphex(run(qts, &t), ==, (0x40 + el) << 8);
        qtest_memread(qts, DST, dst, AREA);
        g_assert_cmpmem(dst, row, src, row);
        g_assert_cmpmem(dst + 0x100, row, src + 0x200, row);
        for (unsigned i = row; i < 0x100; i++) {
            g_assert_cmphex(dst[i], ==, PAD);
        }
        assert_pad(dst, 0x100 + row);
        /* the last part given to the write side: a row of 5 elements */
        g_assert_cmphex(qtest_readq(qts, CHRT_CNT(CH)), ==,
                        0x0001000100010005ULL);
    }
    qtest_quit(qts);
}

/*
 * H62 / H83 with a repacking type 9 TR and a trigger: DICNT0 is "the
 * number of elements to use in the destination" (10.1.2.3.5.13).
 * 4-byte elements, 2 x 3 rows packed into one row of 6; 1.5-byte
 * elements with even counts (4 x 2 rows of 6 bytes into one row of 8
 * elements, 12 bytes); a TRIGGER0 of type ICNT0 frees a row of elements
 * (3 x 2 bytes), not 3 bytes.
 */
static void test_eltype_repack(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint8_t src[AREA], dst[AREA], want[24];
    TR t = {
        .flags = 9 | 0x50 << 16, .fmt = ELTYPE(4),
        .icnt = { 2, 3, 1, 1 }, .dim = { 0, 32, 0, 0 }, .addr = SRC,
        .dicnt = { 6, 1, 1, 1 }, .daddr = DST,
    };

    fill_src(qts, src);
    g_assert_cmphex(run(qts, &t), ==, 0x5000);
    qtest_memread(qts, DST, dst, AREA);
    for (int r = 0; r < 3; r++) {
        memcpy(want + 8 * r, src + 32 * r, 8);
    }
    g_assert_cmpmem(dst, 24, want, 24);
    assert_pad(dst, 24);

    t = (TR) {
        .flags = 9 | 0x51 << 16, .fmt = ELTYPE(1),
        .icnt = { 4, 2, 1, 1 }, .dim = { 0, 16, 0, 0 }, .addr = SRC,
        .dicnt = { 8, 1, 1, 1 }, .daddr = DST,
    };
    g_assert_cmphex(run(qts, &t), ==, 0x5100);
    qtest_memread(qts, DST, dst, AREA);
    memcpy(want, src, 6);
    memcpy(want + 6, src + 16, 6);
    g_assert_cmpmem(dst, 12, want, 12);
    assert_pad(dst, 12);

    /* TRIGGER0: global trigger 0, type ICNT0 (Table 10-52) */
    t = (TR) {
        .flags = 8 | 1 << 8 | 0x52 << 16, .fmt = ELTYPE(2),
        .icnt = { 3, 2, 1, 1 }, .dim = { 0, 64, 0, 0 }, .addr = SRC,
        .ddim = { 0, 64, 0, 0 }, .daddr = DST,
    };
    run(qts, &t);
    qtest_memread(qts, DST, dst, AREA);
    assert_pad(dst, 0);
    qtest_writeq(qts, CHRT_SWTRIG(CH), 1);
    qtest_memread(qts, DST, dst, AREA);
    g_assert_cmpmem(dst, 6, src, 6);
    assert_pad(dst, 6);
    qtest_writeq(qts, CHRT_SWTRIG(CH), 1);
    qtest_memread(qts, DST, dst, AREA);
    g_assert_cmpmem(dst + 64, 6, src + 64, 6);
    assert_pad(dst, 70);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(CH)) & 0xffffff, ==, 0x5200);
    qtest_quit(qts);
}

/*
 * H84 (10.1.2.3.6.4, Table 10-71 encoding 1): the constant copy reads
 * nothing; the ADDR field is the constant, written to each destination
 * element (its low bytes, least significant first: the HW-VERIFY at
 * fmt_dfmt_ok()). ADDR here is no readable address: a read would end the
 * TR as a transfer error. 3 elements x 2 rows of 1, 2, 3, 4 and 8 bytes.
 */
static void test_const_copy(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const uint8_t k[8] = { 0x88, 0x77, 0x66, 0x55,
                                  0x44, 0x33, 0x22, 0x11 };
    static const uint8_t els[] = { 0, 2, 3, 4, 5 };
    uint8_t dst[AREA];

    g_assert_cmphex((qtest_readq(qts, DRU + 8) >> 39) & 0xf, ==, 1);
    for (unsigned i = 0; i < ARRAY_SIZE(els); i++) {
        unsigned size = el_bits[els[i]] / 8;
        TR t = {
            .flags = 8 | (0x60 + i) << 16, .fmt = DFMT(1) | ELTYPE(els[i]),
            .icnt = { 3, 2, 1, 1 }, .addr = 0x1122334455667788ULL,
            .ddim = { 0, 0x80, 0, 0 }, .daddr = DST,
        };

        g_assert_cmphex(run(qts, &t), ==, (0x60 + i) << 8);
        qtest_memread(qts, DST, dst, AREA);
        for (unsigned row = 0; row < 2; row++) {
            for (unsigned e = 0; e < 3; e++) {
                g_assert_cmpmem(dst + 0x80 * row + size * e, size, k, size);
            }
        }
        for (unsigned j = 3 * size; j < 0x80; j++) {
            g_assert_cmphex(dst[j], ==, PAD);
        }
        assert_pad(dst, 0x80 + 3 * size);
    }
    qtest_quit(qts);
}

/*
 * What the model leaves out of the capability (logged -d unimp) and
 * what is beyond it: unsupported feature (Table 10-89: ELTYPE INFO 5,
 * DFMT INFO 6), no data. ELTYPE 8-Bh (two element sizes); 1.5-byte
 * elements whose rows differ (3 x 2 into 6 x 1); the constant for 1.5-,
 * 16- and 32-byte elements; DFMT 2-4 (transpose, reverse, reverse
 * transpose: DRU_CAPABILITIES DFMT is 1; R28).
 */
static void test_left_out(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const struct {
        uint32_t fmt;
        uint8_t det;
    } fmts[] = {
        { ELTYPE(8), 0x54 }, { ELTYPE(9), 0x54 }, { ELTYPE(10), 0x54 },
        { ELTYPE(11), 0x54 },
        { DFMT(1) | ELTYPE(1), 0x64 }, { DFMT(1) | ELTYPE(6), 0x64 },
        { DFMT(1) | ELTYPE(7), 0x64 },
        { DFMT(2) | ELTYPE(4), 0x64 }, { DFMT(3), 0x64 },
        { DFMT(4) | ELTYPE(4), 0x64 },
    };
    uint8_t src[AREA], dst[AREA];
    TR t;

    fill_src(qts, src);
    for (unsigned i = 0; i < ARRAY_SIZE(fmts); i++) {
        t = (TR) {
            .flags = 8 | (0x70 + i) << 16, .fmt = fmts[i].fmt,
            .icnt = { 4, 4, 1, 1 }, .dim = { 0, 32, 0, 0 }, .addr = SRC,
            .ddim = { 0, 32, 0, 0 }, .daddr = DST,
        };
        g_assert_cmphex(run(qts, &t), ==, (0x70 + i) << 8 | fmts[i].det);
        qtest_memread(qts, DST, dst, AREA);
        assert_pad(dst, 0);
    }
    t = (TR) {
        .flags = 9 | 0x7f << 16, .fmt = ELTYPE(1),
        .icnt = { 3, 2, 1, 1 }, .dim = { 0, 16, 0, 0 }, .addr = SRC,
        .dicnt = { 6, 1, 1, 1 }, .daddr = DST,
    };
    g_assert_cmphex(run(qts, &t), ==, 0x7f54);
    qtest_memread(qts, DST, dst, AREA);
    assert_pad(dst, 0);
    /* the channel goes on: a plain copy behind it */
    t = (TR) {
        .flags = 8 | 0x7e << 16,
        .icnt = { 16, 1, 1, 1 }, .addr = SRC, .daddr = DST,
    };
    g_assert_cmphex(run(qts, &t), ==, 0x7e00);
    qtest_memread(qts, DST, dst, AREA);
    g_assert_cmpmem(dst, 16, src, 16);
    assert_pad(dst, 16);
    qtest_quit(qts);
}

/* FMTFLAGS SECTR (Table 10-68 13:12); a secondary TR (Tables 10-73 to 10-78) */
#define SECTR(x)            ((uint32_t)(x) << 12)
#define SEC                 0x80180000ULL
#define HOLE                0x800ULL    /* j784s4-unmodelled-test's hole */

/* A 64-byte secondary TR at SEC: ADDR, SECONDARY TR FLAGS, OFFSET0-7 */
static void put_sec(QTestState *qts, uint64_t addr, uint32_t flags,
                    const int32_t *off, unsigned n)
{
    uint8_t b[64] = { 0 };

    stq_le_p(b, addr);
    stl_le_p(b + 8, flags);
    for (unsigned i = 0; i < n; i++) {
        stl_le_p(b + 16 + 4 * i, off[i]);
    }
    qtest_memwrite(qts, SEC, b, sizeof(b));
}

/*
 * H86-H91 (10.1.2.3.6.5, 10.1.2.3.6.5.1-2, Tables 10-72 to 10-78): with
 * SECTR 1 the TR's ADDR is a 64-byte secondary TR, read before the
 * data; its ADDR is the source's, and for a multiple buffer interleave
 * (SEC_TR_TYPE 0) with NUMOFFSET 0 (4 offsets) or 1 (8) row i of the
 * ICNT1 loop comes from buffer i mod N at that ADDR + OFFSET(i mod N),
 * line i div N (x DIM1), the offsets signed; the destination is one
 * buffer. A TR without SECTR behind it reads its ADDR as data again.
 */
static void test_sectr_interleave(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const int32_t off4[4] = { 0, 0x100, 0x200, 0x300 };
    static const int32_t off8[8] = { -0x200, -0x1c0, -0x180, -0x140,
                                     0, 0x40, 0x80, 0xc0 };
    uint8_t src[AREA], dst[AREA];
    TR t;

    g_assert_cmphex((qtest_readq(qts, DRU + 8) >> 43) & 0xf, ==, 1);
    fill_src(qts, src);

    /* 4 buffers of 2 lines (DIM1 0x40), 16 bytes a line: 8 rows */
    put_sec(qts, SRC, 0, off4, 4);
    t = (TR) {
        .flags = 8 | 0x40 << 16, .fmt = SECTR(1),
        .icnt = { 16, 8, 1, 1 }, .dim = { 0, 0x40, 0, 0 }, .addr = SEC,
        .ddim = { 0, 16, 0, 0 }, .daddr = DST,
    };
    g_assert_cmphex(run(qts, &t), ==, 0x4000);
    qtest_memread(qts, DST, dst, AREA);
    for (unsigned i = 0; i < 8; i++) {
        g_assert_cmpmem(dst + 16 * i, 16,
                        src + off4[i % 4] + (i / 4) * 0x40, 16);
    }
    assert_pad(dst, 8 * 16);

    /*
     * 8 buffers (NUMOFFSET 1) around ADDR SRC + 0x200, negative offsets
     * too; 2 lines (DIM1 0x10) of 8 bytes; 2 planes (ICNT2, DIM2 0x20)
     */
    put_sec(qts, SRC + 0x200, 1 << 4, off8, 8);
    t = (TR) {
        .flags = 8 | 0x41 << 16, .fmt = SECTR(1),
        .icnt = { 8, 16, 2, 1 }, .dim = { 0, 0x10, 0x20, 0 }, .addr = SEC,
        .ddim = { 0, 8, 0x80, 0 }, .daddr = DST,
    };
    g_assert_cmphex(run(qts, &t), ==, 0x4100);
    qtest_memread(qts, DST, dst, AREA);
    for (unsigned p = 0; p < 2; p++) {
        for (unsigned i = 0; i < 16; i++) {
            g_assert_cmpmem(dst + 0x80 * p + 8 * i, 8,
                            src + 0x200 + 0x20 * p + off8[i % 8] +
                            (i / 8) * 0x10, 8);
        }
    }
    assert_pad(dst, 0x100);

    /* no SECTR: ADDR is the data again */
    t = (TR) {
        .flags = 8 | 0x42 << 16,
        .icnt = { 16, 1, 1, 1 }, .addr = SRC, .daddr = DST,
    };
    g_assert_cmphex(run(qts, &t), ==, 0x4200);
    qtest_memread(qts, DST, dst, AREA);
    g_assert_cmpmem(dst, 16, src, 16);
    assert_pad(dst, 16);
    qtest_quit(qts);
}

/*
 * A secondary TR the model cannot use (see the HW-VERIFYs at
 * sec_fetch() and tr_check()): SEC_TR_TYPE 1 (reserved, Table 10-75),
 * NUMOFFSET 2 (16 offsets need 128 bytes, beyond SECTR 1) and 3: an
 * unsupported feature, INFO 7 (74h); SECTR 1 with the constant copy or
 * a circular source: 74h; a secondary TR in a hole: a read transfer
 * error (91h). No data in each case.
 */
static void test_sectr_left_out(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const int32_t off[8] = { 0, 0x40, 0x80, 0xc0 };
    static const struct {
        uint32_t sflags, fmt;
        uint64_t addr;
        uint8_t det;
    } cases[] = {
        { 1, SECTR(1), SEC, 0x74 },
        { 2 << 4, SECTR(1), SEC, 0x74 },
        { 3 << 4, SECTR(1), SEC, 0x74 },
        { 0, SECTR(1) | DFMT(1), SEC, 0x74 },
        { 0, SECTR(1) | 1, SEC, 0x74 },         /* AMODE 1, DIR 0 */
        { 0, SECTR(1), HOLE, 0x91 },
    };
    uint8_t src[AREA], dst[AREA];

    fill_src(qts, src);
    put_sec(qts, SRC, 0, off, 4);
    for (unsigned i = 0; i < ARRAY_SIZE(cases); i++) {
        TR t = {
            .flags = 8 | (0x50 + i) << 16, .fmt = cases[i].fmt,
            .icnt = { 16, 4, 1, 1 }, .dim = { 0, 0x10, 0, 0 },
            .addr = cases[i].addr, .ddim = { 0, 16, 0, 0 }, .daddr = DST,
        };

        qtest_writel(qts, SEC + 8, cases[i].sflags);
        g_assert_cmphex(run(qts, &t), ==, (0x50 + i) << 8 | cases[i].det);
        qtest_memread(qts, DST, dst, AREA);
        assert_pad(dst, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dru-fmt/eltype-sizes", test_eltype_sizes);
    qtest_add_func("/j784s4-dru-fmt/eltype-repack", test_eltype_repack);
    qtest_add_func("/j784s4-dru-fmt/const-copy", test_const_copy);
    qtest_add_func("/j784s4-dru-fmt/left-out", test_left_out);
    qtest_add_func("/j784s4-dru-fmt/sectr-interleave", test_sectr_interleave);
    qtest_add_func("/j784s4-dru-fmt/sectr-left-out", test_sectr_left_out);
    return g_test_run();
}
