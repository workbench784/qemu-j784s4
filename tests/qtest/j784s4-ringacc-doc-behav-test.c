/*
 * J784S4 ring accelerator behaviours of TRM SPRUJ52E 10.2.4 that the
 * earlier lists folded into broader rows: the rows RA1, RA2, RA7 and RA8
 * of TRM 10.2.4, for both ring
 * accelerators (NAVSS0_RINGACC0 and MCU_NAVSS0_RINGACC0).
 *
 * Written from TI's documents: the TRM sections each case names, Table
 * 2-1 (addresses), Table 10-117 (ring counts) and the register workbook
 * J784S4_Registers_Public_20250808 (sheets 200/201: RING_BA_LO/HI,
 * RING_SIZE QMODE/ELSIZE/ELCNT, RINGRT_DB/OCC/INDX/HWOCC/HWINDX).
 * The cases assert only what TI states; where TI leaves a value open (a
 * read of a reserved space) they do not look at it.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- the two ring accelerators (Table 2-1, Table 10-117) ---- */
typedef struct Nav {
    const char *name;
    uint64_t ra_cfg, ra_rt, ra_fifo;
    uint32_t ring;              /* a free ring; the cases use ring .. ring + 2 */
} Nav;

static const Nav nav_main = {
    .name = "main",
    .ra_cfg = 0x31080000, .ra_rt = 0x3c000000, .ra_fifo = 0x38000000,
    .ring = 600,
};

static const Nav nav_mcu = {
    .name = "mcu",
    .ra_cfg = 0x28440000, .ra_rt = 0x2b800000, .ra_fifo = 0x2b000000,
    .ring = 200,
};

/* RING_SIZE QMODE (31:30) and ELSIZE (26:24: 4 << n bytes) */
enum { QM_RING = 0, QM_MSG = 1, QM_CRED = 2 };
enum { ES4 = 0, ES8 = 1 };

/* Table 10-121: the 512-byte spaces of a ring's 4 KB window */
#define SP_HEAD         0x000
#define SP_TAIL         0x200
#define SP_PEEK         0x400
#define SPACE           0x200

/* scratch DDR (Table 2-1 DDR0), 8 KB per ring */
#define MEM(i)          (0x90000000ULL + (uint64_t)(i) * 0x2000)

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

/* workbook sheets 200/201: CFG 0x100 a ring, RT and FIFO 0x1000 a ring */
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

/* 4-byte elements: the last word of a space (right justified, 10.2.4.2.2.2) */
static void push_tail(const Nav *n, uint32_t r, uint32_t v)
{
    wr(r_fifo(n, r) + SP_TAIL + SPACE - 4, v);
}

static uint32_t pop_head(const Nav *n, uint32_t r)
{
    return rd(r_fifo(n, r) + SP_HEAD + SPACE - 4);
}

/*
 * TRM 10.2.4.1.1: the rings are independent memory-mapped
 * structures, each with its own state: what one ring does (pushes, pops,
 * doorbells, a reset by a RING_SIZE write) leaves the others as they were.
 */
static void test_independent(const void *data)
{
    const Nav *n = data;
    uint32_t a = n->ring, b = n->ring + 1, c = n->ring + 2;

    start();
    ring_setup(n, a, MEM(0), QM_MSG, ES4, 8);
    ring_setup(n, b, MEM(1), QM_RING, ES4, 8);
    ring_setup(n, c, MEM(2), QM_MSG, ES4, 8);

    push_tail(n, a, 0xa1);
    push_tail(n, a, 0xa2);
    g_assert_cmpuint(ring_occ(n, a), ==, 2);
    g_assert_cmpuint(ring_occ(n, b), ==, 0);
    g_assert_cmpuint(ring_occ(n, c), ==, 0);
    g_assert_cmpuint(ring_hwindx(n, b), ==, 0);
    g_assert_cmpuint(ring_hwindx(n, c), ==, 0);

    /* a doorbell of ring b moves only ring b */
    ring_db(n, b, 3);
    g_assert_cmpuint(ring_occ(n, b), ==, 3);
    g_assert_cmpuint(ring_indx(n, b), ==, 3);
    g_assert_cmpuint(ring_occ(n, a), ==, 2);
    g_assert_cmpuint(ring_indx(n, a), ==, 0);
    g_assert_cmpuint(ring_occ(n, c), ==, 0);

    /* a pop of the empty ring c takes nothing from ring a */
    pop_head(n, c);
    g_assert_cmpuint(ring_occ(n, c), ==, 0);
    g_assert_cmpuint(ring_occ(n, a), ==, 2);

    /* ring c's pushes go to ring c's memory, not ring a's */
    push_tail(n, c, 0xc1);
    g_assert_cmphex(qtest_readl(qts, MEM(2)), ==, 0xc1);
    g_assert_cmphex(qtest_readl(qts, MEM(0)), ==, 0xa1);

    /* a reset of ring b (a RING_SIZE write) leaves rings a and c */
    wr(r_cfg(n, b) + 0x48, rd(r_cfg(n, b) + 0x48));
    g_assert_cmpuint(ring_occ(n, b), ==, 0);
    g_assert_cmpuint(ring_occ(n, a), ==, 2);
    g_assert_cmpuint(ring_occ(n, c), ==, 1);

    g_assert_cmphex(pop_head(n, a), ==, 0xa1);
    g_assert_cmphex(pop_head(n, a), ==, 0xa2);
    g_assert_cmphex(pop_head(n, c), ==, 0xc1);
    stop();
}

/*
 * TRM 10.2.4.1.1 with 10.2.4.2.2.7 and 10.2.4.2.2.8 (step 3 of
 * each): an access to a ring's window is done in that ring's memory at
 * the ring base plus the current index. Messaging mode: a tail push
 * writes the element at base + HWINDX (the write index) x element size,
 * a head pop reads it from base + INDX (the read index) x element size;
 * the index wraps at the ring's element count. 8-byte elements, one
 * 64-bit access each, as TI's Linux k3-ringacc pushes and pops a
 * message-mode ring.
 */
static void test_msg_addresses(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->ring;
    uint64_t tail = r_fifo(n, r) + SP_TAIL + SPACE - 8;
    uint64_t head = r_fifo(n, r) + SP_HEAD + SPACE - 8;

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES8, 4);

    /* the pushes land at base + write index x 8 */
    wr64(tail, 0x1111111100000000ULL);
    wr64(tail, 0x2222222200000001ULL);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 2);
    g_assert_cmphex(qtest_readq(qts, MEM(0)), ==, 0x1111111100000000ULL);
    g_assert_cmphex(qtest_readq(qts, MEM(0) + 8), ==, 0x2222222200000001ULL);

    /*
     * The pop reads base + read index x 8 at the time of the pop: what is
     * in ring memory there is what the pop returns.
     */
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    qtest_writeq(qts, MEM(0), 0x5555555555555555ULL);
    g_assert_cmphex(rd64(head), ==, 0x5555555555555555ULL);
    g_assert_cmpuint(ring_indx(n, r), ==, 1);
    qtest_writeq(qts, MEM(0) + 8, 0x6666666666666666ULL);
    g_assert_cmphex(rd64(head), ==, 0x6666666666666666ULL);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);

    /* the write index goes on from 2 and wraps to 0 at the count (4) */
    wr64(tail, 0x3333333300000002ULL);
    wr64(tail, 0x4444444400000003ULL);
    wr64(tail, 0x7777777700000004ULL);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MEM(0) + 16), ==, 0x3333333300000002ULL);
    g_assert_cmphex(qtest_readq(qts, MEM(0) + 24), ==, 0x4444444400000003ULL);
    g_assert_cmphex(qtest_readq(qts, MEM(0)), ==, 0x7777777700000004ULL);
    g_assert_cmphex(rd64(head), ==, 0x3333333300000002ULL);
    g_assert_cmphex(rd64(head), ==, 0x4444444400000003ULL);
    g_assert_cmphex(rd64(head), ==, 0x7777777700000004ULL);
    g_assert_cmpuint(ring_indx(n, r), ==, 1);
    stop();
}

/*
 * TRM 10.2.4.2.2.1.3 with Table 10-121: credentials mode is
 * messaging mode with per-element credentials storage added, so it has
 * messaging mode's operations: tail and head pushes, head and tail pops,
 * the head peek. Each access covers the credentials word (the word just
 * before the message, 10.2.4.2.2.2) and the 4-byte message; only the
 * message words are compared (what the credentials word holds is R11's).
 */
static void test_cred_msg_ops(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->ring;
    uint64_t f = r_fifo(n, r) + SPACE - 8;

    start();
    ring_setup(n, r, MEM(0), QM_CRED, ES4, 8);

    wr64(f + SP_TAIL, (0xaaaaULL << 32) | 0xc0de0001);    /* tail push */
    wr64(f + SP_TAIL, (0xbbbbULL << 32) | 0xc0de0002);    /* tail push */
    wr64(f + SP_HEAD, (0xccccULL << 32) | 0xc0de0003);    /* head push */
    g_assert_cmpuint(ring_occ(n, r), ==, 3);

    /* the head peek: the head push's element, nothing popped */
    g_assert_cmphex(rd64(f + SP_PEEK) >> 32, ==, 0xcccc);
    g_assert_cmpuint(ring_occ(n, r), ==, 3);

    /* the tail pop: the last tail push */
    g_assert_cmphex(rd64(f + SP_TAIL) >> 32, ==, 0xbbbb);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);

    /* head pops: the head push, then the first tail push */
    g_assert_cmphex(rd64(f + SP_HEAD) >> 32, ==, 0xcccc);
    g_assert_cmphex(rd64(f + SP_HEAD) >> 32, ==, 0xaaaa);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 0);
    stop();
}

/*
 * TRM 10.2.4.2.2.2 Table 10-121: the upper half of each ring's 4 KB
 * window (0x800-0xFFF) is reserved: no read or write there is a ring
 * operation, in messaging mode or in ring mode. The value a read there
 * returns is not TI's statement and is not checked.
 */
static void test_reserved_upper(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->ring, q = n->ring + 1;
    static const uint32_t offs[] = { 0x800, 0x9fc, 0xa00, 0xbfc, 0xdfc, 0xffc };

    start();
    ring_setup(n, r, MEM(0), QM_MSG, ES4, 8);
    ring_setup(n, q, MEM(1), QM_RING, ES4, 8);
    push_tail(n, r, 0x11);
    push_tail(n, r, 0x22);

    for (size_t i = 0; i < ARRAY_SIZE(offs); i++) {
        rd(r_fifo(n, r) + offs[i]);
        wr(r_fifo(n, r) + offs[i], 0x99);
        rd(r_fifo(n, q) + offs[i]);
        wr(r_fifo(n, q) + offs[i], 0x99);
    }
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 2);
    g_assert_cmpuint(ring_occ(n, q), ==, 0);
    g_assert_cmpuint(ring_hwocc(n, q), ==, 0);
    g_assert_cmpuint(ring_hwindx(n, q), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MEM(1)), ==, 0);

    g_assert_cmphex(pop_head(n, r), ==, 0x11);
    g_assert_cmphex(pop_head(n, r), ==, 0x22);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

static void add(const char *name, const Nav *n, GTestDataFunc fn)
{
    g_autofree char *path = g_strdup_printf("/j784s4-ringacc-doc-behav/%s/%s",
                                            n->name, name);

    qtest_add_data_func(path, n, fn);
}

int main(int argc, char **argv)
{
    static const Nav *const navs[] = { &nav_main, &nav_mcu };

    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }

    for (size_t i = 0; i < ARRAY_SIZE(navs); i++) {
        add("independent", navs[i], test_independent);
        add("msg-addresses", navs[i], test_msg_addresses);
        add("cred-msg-ops", navs[i], test_cred_msg_ops);
        add("reserved-upper", navs[i], test_reserved_upper);
    }
    return g_test_run();
}
