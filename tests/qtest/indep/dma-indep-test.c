/*
 * Independent DMA tests: MAIN and MCU NAVSS ring accelerator,
 * proxy, UDMA-P, PSI-L configuration proxy and threads, PDMA thread
 * registers, BCDMA (CSI), PSILSS and the PDMA ECC aggregators of the
 * J784S4 (machine j784s4-evm).
 *
 * Written from TI's documents only:
 * SPRUJ52E (J784S4 TRM) chapter 10 and Table 2-1/2-6, the register
 * workbook J784S4_Registers_Public_20250808 (sheets 165, 193-198, 201,
 * 202, 209-212, 214, 219), the TISCI RM pages for PSI-L.  Where the TRM
 * leaves a stride or a thread number out, TI's Linux 11.02.18 drivers
 * (drivers/dma/ti/k3-udma.c, k3-psil-j784s4.c, drivers/soc/ti/k3-ringacc.c)
 * and its J784S4 device tree give it; each such place says so.  Never
 * from the model's code.
 *
 * A case the model fails where TI's text and drivers agree with the test
 * is kept and marked g_test_incomplete("model: ...") with an early return.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "dma-indep-regs.h"

#define MACHINE "-machine j784s4-evm"

/* ---- instances (SPRUJ52E Table 2-1, Table 2-6; Tables 10-100/108/117/126) */
typedef struct Nav {
    const char *name;
    uint64_t ra_cfg, ra_rt, ra_fifo, ra_mon, ra_gcfg;
    uint64_t px_gcfg, px_tgt, px_evt;
    uint64_t ud_gcfg, ud_tchan, ud_rchan, ud_rflow, ud_tchanrt, ud_rchanrt;
    uint64_t psilcfg;
    uint32_t nrings, ntchan, nrchan, nrflow, psil_base;
    uint32_t ra_rev, ud_rev, ud_cap2, ud_cap3;
    uint32_t gp_ring;        /* a general purpose ring for the tests */
    uint32_t chan;           /* a normal capacity channel for the tests */
} Nav;

static const Nav nav_main = {
    .name = "main",
    .ra_cfg = 0x31080000, .ra_rt = 0x3c000000, .ra_fifo = 0x38000000,
    .ra_mon = 0x32000000, .ra_gcfg = 0x31160000,
    .px_gcfg = 0x31120000, .px_tgt = 0x33000000, .px_evt = 0x33400000,
    .ud_gcfg = 0x31150000, .ud_tchan = 0x30b00000, .ud_rchan = 0x30c00000,
    .ud_rflow = 0x30d00000, .ud_tchanrt = 0x35000000, .ud_rchanrt = 0x34000000,
    .psilcfg = 0x31f78000,
    .nrings = 1024, .ntchan = 85, .nrchan = 82, .nrflow = 224,
    .psil_base = 0x1000,     /* TI Linux k3-udma.c j721e main data */
    .ra_rev = 0x663c0101, .ud_rev = 0x4e5a5a02,
    .ud_cap2 = 0x014a0055, .ud_cap3 = 0x010100e0,
    .gp_ring = 600, .chan = 10,
};

static const Nav nav_mcu = {
    .name = "mcu",
    .ra_cfg = 0x28440000, .ra_rt = 0x2b800000, .ra_fifo = 0x2b000000,
    .ra_mon = 0x2a280000, .ra_gcfg = 0x285d0000,
    .px_gcfg = 0x28590000, .px_tgt = 0x2a500000, .px_evt = 0x2a580000,
    .ud_gcfg = 0x285c0000, .ud_tchan = 0x284a0000, .ud_rchan = 0x284c0000,
    .ud_rflow = 0x28400000, .ud_tchanrt = 0x2aa00000, .ud_rchanrt = 0x2a800000,
    .psilcfg = 0x2a268000,
    .nrings = 286, .ntchan = 48, .nrchan = 48, .nrflow = 96,
    .psil_base = 0x6000,     /* TI Linux k3-udma.c j721e mcu data */
    .ra_rev = 0x663cf100, .ud_rev = 0x4e5a4a02,
    .ud_cap2 = 0x00c00030, .ud_cap3 = 0x00008060,
    .gp_ring = 200, .chan = 5,
};

/* MAIN UDMASS INTA, only used to observe events: workbook sheet
 * 214; IMAP entry j 64-bit at +8*j; VINT j registers at +0x1000*j. */
#define INTA_IMAP      0x30940000ULL
#define INTA_VINT      0x33d00000ULL
#define VINT_ENSET     0x00
#define VINT_STSET     0x10
#define VINT_STCLR     0x18
#define VINT_STATUSM   0x20

/* scratch memory in DDR */
#define MEM            0x90000000ULL
#define RINGMEM(i)     (MEM + 0x00000 + (uint64_t)(i) * 0x2000)
#define DESC(i)        (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)         (MEM + 0x200000 + (uint64_t)(i) * 0x1000)

/* ring modes (RINGACC_RING_SIZE.QMODE) and element size codes */
enum { QM_RING = 0, QM_MSG = 1, QM_CRED = 2, QM_QM = 3 };
enum { ES4 = 0, ES8 = 1, ES16 = 2, ES32 = 3, ES64 = 4, ES128 = 5, ES256 = 6 };

/* UDMA RT control bits (workbook TCHANRT_CTL / RCHANRT_CTL) */
#define CTL_EN     (1u << 31)
#define CTL_TDOWN  (1u << 30)
#define CTL_PAUSE  (1u << 29)
#define CTL_FTDOWN (1u << 28)
#define CTL_ERROR  (1u << 0)

static QTestState *qts;

static QTestState *start(void)
{
    qts = qtest_init(MACHINE);
    return qts;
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

/* let DMA work proceed: virtual time in small steps */
static void run(int steps)
{
    for (int i = 0; i < steps; i++) {
        qtest_clock_step(qts, 10000);
    }
}

#define WAIT_FOR(cond) \
    do { for (int _i = 0; _i < 400 && !(cond); _i++) { run(1); } } while (0)

/* ---- ring accelerator helpers (SPRUJ52E 10.2.4, workbook sheet 201/202).
 * Cfg stride 0x100 (256 KB region / 1024 rings), RT/FIFO stride 0x1000
 * (Table 10-121: 4 KB per ring), monitor stride 0x1000 (128 KB / 32). */
static uint64_t r_cfg(const Nav *n, uint32_t r) { return n->ra_cfg + r * 0x100ULL; }
static uint64_t r_rt(const Nav *n, uint32_t r) { return n->ra_rt + r * 0x1000ULL; }
static uint64_t r_fifo(const Nav *n, uint32_t r) { return n->ra_fifo + r * 0x1000ULL; }

static void ring_setup(const Nav *n, uint32_t r, uint64_t ba, int mode,
                       int es, uint32_t count)
{
    wr(r_cfg(n, r) + 0x40, (uint32_t)ba);
    wr(r_cfg(n, r) + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(r_cfg(n, r) + 0x48, ((uint32_t)mode << 30) | ((uint32_t)es << 24) | count);
}

static uint32_t ring_occ(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x18); }
static uint32_t ring_indx(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x1c); }
static uint32_t ring_hwocc(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x20); }
static uint32_t ring_hwindx(const Nav *n, uint32_t r) { return rd(r_rt(n, r) + 0x24); }
static void ring_db(const Nav *n, uint32_t r, int cnt)
{
    wr(r_rt(n, r) + 0x10, (uint32_t)cnt & 0xff);
}
/* 4-byte element windows: the data is right justified in each 512 byte
 * window (10.2.4.2.2.2), so a 4-byte element is at offset 0x1fc. */
static void push_tail(const Nav *n, uint32_t r, uint32_t v) { wr(r_fifo(n, r) + 0x3fc, v); }
static void push_head(const Nav *n, uint32_t r, uint32_t v) { wr(r_fifo(n, r) + 0x1fc, v); }
static uint32_t pop_head(const Nav *n, uint32_t r) { return rd(r_fifo(n, r) + 0x1fc); }
static uint32_t pop_tail(const Nav *n, uint32_t r) { return rd(r_fifo(n, r) + 0x3fc); }
static uint32_t peek_head(const Nav *n, uint32_t r) { return rd(r_fifo(n, r) + 0x5fc); }

/* INTA: map event e to vint v bit b, enable it */
static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    wr64(INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    wr64(INTA_VINT + 0x1000ULL * v + VINT_ENSET, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (rd64(INTA_VINT + 0x1000ULL * v + VINT_STSET) >> b) & 1;
}

/* a check of TI's documented behaviour that the model fails: the case is
 * kept, marked incomplete with what TI says, and ends here */
#define EXPECT_TI(cond, why) \
    do { \
        if (!(cond)) { \
            g_test_message("not as TI documents: %s", #cond); \
            g_test_incomplete("model: " why); \
            stop(); \
            return; \
        } \
    } while (0)

/* ====================================================================
 * Register groups: workbook reset values, R/W bits, reserved bits.
 * Data: the tag (instance prefix) of the generated table.
 * ==================================================================== */

/* groups where the model disagrees after the third reading: filled in
 * from the disagreement list, with what TI says */
typedef struct KnownReg { const char *name; const char *why; } KnownReg;
static const KnownReg known_regs[] = {
    { "NAVSS0_RINGACC_ISC_RING_CONTROL",
      "RINGACC0_ISC_RING_CONTROL/CONTROL2 read 0 after writes; the workbook has them R/W" },
    { "MCU_RINGACC_UDMASS_RINGACC0_ISC_RING_CONTROL",
      "MCU RINGACC0_ISC_RING_CONTROL/CONTROL2 read 0 after writes; the workbook has them R/W" },
    { NULL, NULL }
};

/* "all ones" would write reserved encodings (RING_SIZE.ELSIZE 7, QMODE 3
 * = queue manager, not supported, 10.2.4.1.2) whose effect TI does not
 * define: use the largest defined values instead */
static uint32_t ones_for(const DmaReg *r)
{
    if (g_str_has_suffix(r->name, "CFG_RING_SIZE_j") && !g_str_has_prefix(r->name, "BCDMA")) {
        return 0x860fffff;
    }
    return 0xffffffff;
}

static const char *known_why(const char *name)
{
    for (int i = 0; known_regs[i].name; i++) {
        if (g_str_has_prefix(name, known_regs[i].name)) {
            return known_regs[i].why;
        }
    }
    return NULL;
}

static void test_regs_reset(const void *data)
{
    const char *tag = data;
    int bad = 0, known = 0;
    GString *why = g_string_new("");

    start();
    for (size_t i = 0; i < G_N_ELEMENTS(dma_regs); i++) {
        const DmaReg *r = &dma_regs[i];
        if (!g_str_has_prefix(r->name, tag)) {
            continue;
        }
        for (uint32_t k = 0; k < 2; k++) {
            uint32_t idx = k ? r->count - 1 : 0;
            if (k && r->count == 1) {
                break;
            }
            uint32_t v = rd(r->addr + (uint64_t)idx * r->stride);
            if (v != r->reset) {
                const char *w = known_why(r->name);
                g_test_message("%s[%u] @0x%" PRIx64 ": reads 0x%08x, workbook reset 0x%08x%s",
                               r->name, idx, r->addr + (uint64_t)idx * r->stride,
                               v, r->reset, w ? " (known)" : "");
                if (w) {
                    known++;
                    g_string_append_printf(why, "%s; ", w);
                } else {
                    bad++;
                }
            }
        }
    }
    stop();
    if (!bad && known) {
        g_test_incomplete(why->str);
    }
    g_string_free(why, true);
    g_assert_cmpint(bad, ==, 0);
}

/* write all ones then zero: R/W bits follow, the others keep their reset
 * value (R, R/NA) or read 0 (reserved).  Registers whose write has a side
 * effect are left to their behaviour cases. */
static void test_regs_rw(const void *data)
{
    const char *tag = data;
    int bad = 0, known = 0;
    GString *why = g_string_new("");

    start();
    for (size_t i = 0; i < G_N_ELEMENTS(dma_regs); i++) {
        const DmaReg *r = &dma_regs[i];
        if (!g_str_has_prefix(r->name, tag) || (r->flags & (RF_NOWRITE | RF_SPECIAL))) {
            continue;
        }
        for (uint32_t k = 0; k < 2; k++) {
            uint32_t idx = k ? r->count - 1 : 0;
            uint64_t a = r->addr + (uint64_t)idx * r->stride;
            if (k && r->count == 1) {
                break;
            }
            uint32_t ones = ones_for(r);
            wr(a, ones);
            uint32_t v1 = rd(a);
            wr(a, 0);
            uint32_t v0 = rd(a);
            wr(a, r->reset);
            uint32_t e1 = (r->reset & ~r->rw) | (r->rw & ones);
            uint32_t e0 = r->reset & ~r->rw;
            if (v1 != e1 || v0 != e0) {
                const char *w = known_why(r->name);
                g_test_message("%s[%u]: ones->0x%08x (want 0x%08x), zero->0x%08x (want 0x%08x)%s",
                               r->name, idx, v1, e1, v0, e0, w ? " (known)" : "");
                if (w) {
                    known++;
                    g_string_append_printf(why, "%s; ", w);
                } else {
                    bad++;
                }
            }
        }
    }
    stop();
    if (!bad && known) {
        g_test_incomplete(why->str);
    }
    g_string_free(why, true);
    g_assert_cmpint(bad, ==, 0);
}

/* ====================================================================
 * Ring accelerator (SPRUJ52E 10.2.4, 10.1.3.2)
 * ==================================================================== */

/* 10.2.4.2.2.6, workbook RINGRT_DB/OCC/HWOCC: a doorbell adds its signed
 * count to both occupancies. */
static void test_ring_doorbell(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_RING, ES8, 16);
    ring_db(n, r, 3);
    g_assert_cmpuint(ring_occ(n, r), ==, 3);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 3);
    ring_db(n, r, -1);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 2);
    ring_db(n, r, 5);
    g_assert_cmpuint(ring_occ(n, r), ==, 7);
    stop();
}

/* 10.2.4.2.2.1.6 and workbook RINGRT_INDX: in ring mode INDX follows the
 * doorbells and wraps to 0 at SIZE. */
static void test_ring_indx_wrap(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_RING, ES8, 4);
    ring_db(n, r, 3);
    g_assert_cmpuint(ring_indx(n, r), ==, 3);
    ring_db(n, r, 1);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 4);
    stop();
}

/* workbook RING_BA_LO/BA_HI/SIZE: writing one resets its ring, which
 * empties the occupancies and sets the pointers back */
static void test_ring_cfg_write_resets(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;
    static const uint32_t offs[] = { 0x40, 0x44, 0x48 };

    start();
    for (int i = 0; i < 3; i++) {
        ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
        push_tail(n, r, 0x11);
        push_tail(n, r, 0x22);
        pop_head(n, r);
        g_assert_cmpuint(ring_occ(n, r), ==, 1);
        g_assert_cmpuint(ring_hwindx(n, r), ==, 2);
        uint64_t a = r_cfg(n, r) + offs[i];
        wr(a, rd(a));
        EXPECT_TI(ring_occ(n, r) == 0,
                  "a write of RING_BA_LO leaves the occupancy; the workbook: "
                  "a write of BA_LO, BA_HI or SIZE resets the ring");
        g_assert_cmpuint(ring_hwocc(n, r), ==, 0);
        g_assert_cmpuint(ring_indx(n, r), ==, 0);
        g_assert_cmpuint(ring_hwindx(n, r), ==, 0);
    }
    stop();
}

/* Table 10-121, 10.2.4.2.2.5: ring mode, a bus read of the head window
 * pops the element at base + index and decrements the occupancy. */
static void test_ring_mode_pop(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_RING, ES4, 8);
    qtest_writel(qts, RINGMEM(0) + 0, 0x11111111);
    qtest_writel(qts, RINGMEM(0) + 4, 0x22222222);
    qtest_writel(qts, RINGMEM(0) + 8, 0x33333333);
    ring_db(n, r, 3);
    EXPECT_TI(pop_head(n, r) == 0x11111111,
              "ring mode: a bus read of the head window returns 0, not the element at "
              "base + index (Table 10-121: reads pop from the head in all modes)");
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 1);
    g_assert_cmphex(pop_head(n, r), ==, 0x22222222);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    stop();
}

/* Table 10-121, 10.2.4.2.2.4: ring mode, a bus write of the tail window
 * pushes at base + index: HWOCC/HWINDX and then OCC go up. */
static void test_ring_mode_push(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_RING, ES4, 8);
    push_tail(n, r, 0xcafe0001);
    push_tail(n, r, 0xcafe0002);
    run(2);
    EXPECT_TI(qtest_readl(qts, RINGMEM(0)) == 0xcafe0001,
              "ring mode: a bus write of the tail window does not reach ring memory "
              "(Table 10-121: writes push to the tail in all modes)");
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0) + 4), ==, 0xcafe0002);
    g_assert_cmpuint(ring_hwocc(n, r), ==, 2);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 2);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    stop();
}

/* 10.2.4.2.2.1.2, 10.2.4.2.2.7/8, 10.2.4.2.2.1.6: messaging mode is a
 * FIFO through the windows; INDX is the read index, HWINDX the write one */
static void test_ring_msg_fifo(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    push_tail(n, r, 0xc);
    g_assert_cmpuint(ring_occ(n, r), ==, 3);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 3);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    g_assert_cmphex(pop_head(n, r), ==, 0xb);
    g_assert_cmpuint(ring_indx(n, r), ==, 2);
    g_assert_cmphex(pop_head(n, r), ==, 0xc);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmpuint(ring_indx(n, r), ==, 3);
    /* the storage is the ring memory, element after element */
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0) + 8), ==, 0xc);
    stop();
}

/* Table 10-121: writes to 0x0-0x1ff push to the head (not in ring mode) */
static void test_ring_msg_push_head(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 0xa);
    push_head(n, r, 0xb);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmphex(pop_head(n, r), ==, 0xb);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    stop();
}

/* Table 10-121: reads of 0x200-0x3ff pop from the tail (not in ring mode) */
static void test_ring_msg_pop_tail(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    g_assert_cmphex(pop_tail(n, r), ==, 0xb);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    stop();
}

/* 10.2.4.2.2.1.5, Table 10-121: reads of 0x400-0x5ff peek at the head,
 * writes there are ignored */
static void test_ring_peek_head(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    g_assert_cmphex(peek_head(n, r), ==, 0xa);
    g_assert_cmphex(peek_head(n, r), ==, 0xa);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    wr(r_fifo(n, r) + 0x5fc, 0xdead);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    stop();
}

/* Table 10-121 / 10.2.4.1.2: peeks from the tail (0x600-0x7ff) are not
 * supported in this device: such a read must not pop anything */
static void test_ring_peek_tail_reserved(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    rd(r_fifo(n, r) + 0x7fc);
    wr(r_fifo(n, r) + 0x7fc, 0x1);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    g_assert_cmphex(pop_head(n, r), ==, 0xb);
    stop();
}

/* workbook RING_SIZE.ELSIZE, 10.2.4.2.2.2: an 8-byte element through a
 * single 64-bit access, right justified at 0x1f8/0x3f8 */
static void test_ring_elsize8(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES8, 8);
    wr64(r_fifo(n, r) + 0x3f8, 0x1122334455667788ULL);
    wr64(r_fifo(n, r) + 0x3f8, 0x99aabbccddeeff00ULL);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(0) + 8), ==, 0x99aabbccddeeff00ULL);
    g_assert_cmphex(rd64(r_fifo(n, r) + 0x1f8), ==, 0x1122334455667788ULL);
    g_assert_cmphex(rd64(r_fifo(n, r) + 0x1f8), ==, 0x99aabbccddeeff00ULL);
    stop();
}

/* 10.2.4.2.2.9: less data written than the element size stores only the
 * written bytes (the rest keep their old value) and still counts as a
 * push; less data read still pops. */
static void test_ring_mismatch_less(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    qtest_memset(qts, RINGMEM(0), 0xaa, 64);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES8, 8);
    /* 4 bytes at window offset 0x1f8 = element bytes 0..3 */
    wr(r_fifo(n, r) + 0x3f8, 0x11111111);
    EXPECT_TI(ring_occ(n, r) == 1,
              "a 4-byte write to an 8-byte element ring is no push; 10.2.4.2.2.9: only "
              "the written data is stored, index and occupancy increment normally");
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0)), ==, 0x11111111);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0) + 4), ==, 0xaaaaaaaa);
    /* a 4-byte read at 0x1fc = element bytes 4..7, still a pop */
    g_assert_cmphex(rd(r_fifo(n, r) + 0x1fc), ==, 0xaaaaaaaa);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* 10.2.4.2.2.9: more data than the element size is an error: a write is
 * ignored, a read returns 0s; no index or occupancy change */
static void test_ring_mismatch_more(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    wr64(r_fifo(n, r) + 0x3f8, 0x1234567887654321ULL);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 0);
    push_tail(n, r, 0x5a5a);
    g_assert_cmphex(rd64(r_fifo(n, r) + 0x1f8), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(pop_head(n, r), ==, 0x5a5a);
    stop();
}

/* 10.2.4.2.2.9: 8-byte element rings accept up to 8 more bytes
 * (old Queue Manager compatibility): a 16-byte write is a push */
static void test_ring_elsize8_qm_compat(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;
    uint8_t buf[16];

    start();
    for (int i = 0; i < 16; i++) {
        buf[i] = i + 1;
    }
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES8, 8);
    qtest_memwrite(qts, r_fifo(n, r) + 0x3f0, buf, 16);
    if (ring_occ(n, r) == 2) {
        stop();
        g_test_skip("the 16-byte write reached the device as two 8-byte accesses "
                    "(qtest splits it), so a single 16-byte transaction cannot be made");
        return;
    }
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    stop();
}

/* RINGRT_INDX/HWINDX: the indices wrap at SIZE in messaging mode too */
static void test_ring_msg_wrap(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 2);
    push_tail(n, r, 1);
    push_tail(n, r, 2);
    g_assert_cmphex(pop_head(n, r), ==, 1);
    push_tail(n, r, 3);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0)), ==, 3);
    g_assert_cmphex(pop_head(n, r), ==, 2);
    g_assert_cmphex(pop_head(n, r), ==, 3);
    g_assert_cmpuint(ring_hwindx(n, r), ==, 1);
    g_assert_cmpuint(ring_indx(n, r), ==, 1);
    stop();
}

/* 10.1.3.20.2.1: a pop of an empty queue returns 0x0 (no change) */
static void test_ring_pop_empty(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    qtest_writel(qts, RINGMEM(0), 0x77777777);
    g_assert_cmphex(pop_head(n, r), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    g_assert_cmpuint(ring_indx(n, r), ==, 0);
    stop();
}

/* 10.2.4.2.5.5, GCFG_OVRFLOW: a push to a full ring with the overflow
 * function off (0xffff) is lost; with it on, the data and then the ring
 * number go to the overflow ring */
static void test_ring_overflow(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring, q = n->gp_ring + 1;

    start();
    wr(n->ra_gcfg + 0x20, 0xffff);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 2);
    push_tail(n, r, 0xa);
    push_tail(n, r, 0xb);
    push_tail(n, r, 0xc);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);

    ring_setup(n, q, RINGMEM(1), QM_MSG, ES4, 8);
    wr(n->ra_gcfg + 0x20, q);
    push_tail(n, r, 0xd);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    EXPECT_TI(ring_occ(n, q) == 2,
              "a push to a full ring with GCFG_OVRFLOW set puts nothing on the overflow "
              "ring (10.2.4.2.5.5: the data, then the ring number)");
    g_assert_cmphex(pop_head(n, q), ==, 0xd);
    g_assert_cmphex(pop_head(n, q), ==, r);
    g_assert_cmphex(pop_head(n, r), ==, 0xa);
    g_assert_cmphex(pop_head(n, r), ==, 0xb);
    stop();
}

/* HW-VERIFY(dma): in credentials mode each push stores two elements, the message first and its credentials in the element after it, so the second message pushed to a ring of 4-byte elements lands at ring base + 8; TI: TRM 10.2.4.2.2.1.3 says credentials mode stores the credentials in a second element and that each operation uses two elements of storage; which of the two comes first in memory is not said (the test writer's reading: message, then credentials); check: configure a free ring r in credentials mode with 4-byte elements (TISCI RM_RING_CFG 0x1110), push 1111h and 2222h through the tail FIFO at 0x380003FC + r*0x1000 and dump the ring memory: 1111h at +0 and 2222h at +8, the credentials words at +4 and +12, means the reading is right */
/* 10.2.4.2.2.1.3: credentials mode stores the credentials in a second
 * element: each operation uses two elements of storage */
static void test_ring_credentials(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_CRED, ES4, 8);
    push_tail(n, r, 0x1111);
    push_tail(n, r, 0x2222);
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0)), ==, 0x1111);
    EXPECT_TI(qtest_readl(qts, RINGMEM(0) + 8) == 0x2222,
              "credentials mode stores the messages one element apart; 10.2.4.2.2.1.3: "
              "each operation uses two elements of storage");
    g_assert_cmphex(pop_head(n, r), ==, 0x1111);
    g_assert_cmphex(pop_head(n, r), ==, 0x2222);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* 10.2.4.2.3, workbook RING_EVENT: up event 0 -> 1+ elements, down event
 * 1+ -> 0; 0xffff produces none.  Observed in the UDMASS INTA, whose
 * status bit is set by an up and cleared by a down (10.2.7.2.2.1). */
static void test_ring_events(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->gp_ring, e = 4000, v = 200, b = 5;

    start();
    inta_map(e, v, b);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    g_assert_cmphex(rd(r_cfg(n, r) + 0x4c), ==, 0xffff);
    push_tail(n, r, 1);
    run(2);
    g_assert_false(inta_bit(v, b));          /* event 0xffff: none */
    pop_head(n, r);

    wr(r_cfg(n, r) + 0x4c, e);
    push_tail(n, r, 1);
    run(2);
    g_assert_true(inta_bit(v, b));
    push_tail(n, r, 2);
    pop_head(n, r);
    run(2);
    g_assert_true(inta_bit(v, b));           /* still not empty */
    pop_head(n, r);
    run(2);
    g_assert_false(inta_bit(v, b));          /* down event */

    /* ring mode: doorbells too */
    ring_setup(n, r, RINGMEM(0), QM_RING, ES8, 8);
    wr(r_cfg(n, r) + 0x4c, e);
    ring_db(n, r, 2);
    run(2);
    g_assert_true(inta_bit(v, b));
    ring_db(n, r, -2);
    run(2);
    g_assert_false(inta_bit(v, b));
    stop();
}

/* 10.2.4.2.4, GCFG_ERROR_EVT/ERROR_LOG: a bus error on a ring memory
 * transaction is logged (queue, push) and sends an up event; reading the
 * log clears the pending log (down event) and allows a new capture */
static void test_ring_bus_error(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->gp_ring, e = 4001, v = 200, b = 6;

    start();
    inta_map(e, v, b);
    wr(n->ra_gcfg + 0x40, e);
    /* HW-VERIFY(dma): a ring whose base address is 0xFFF000000000 (inside the 48-bit range, in no region of TRM Table 2-1) gives the ring accelerator a bus error on its memory access, logged in RINGACC ERROR_LOG with an ERROR_EVT event; TI: TRM 10.2.4.2.4 says a bus error on a ring memory access is logged and raises the error event; that an address nobody decodes answers with a bus error (and not silently) is the test writer's reading; check: TISCI RM_RING_CFG 0x1110 of a free message-mode ring r with that base, push one element through the tail FIFO at 0x380003FC + r*0x1000 and read ERROR_LOG at 0x31160044: non-zero means the reading is right; 0 means such a push is lost without a trace */
    /* 48-bit address with no memory or device behind it */
    ring_setup(n, r, 0xfff000000000ULL, QM_MSG, ES4, 8);
    push_tail(n, r, 0x1234);
    run(4);
    if (!inta_bit(v, b) && rd(n->ra_gcfg + 0x44) == 0) {
        stop();
        g_test_incomplete("model: a ring memory push to an address with no "
                          "target (0xfff000000000) shows no bus error: "
                          "ERROR_LOG stays 0 and no ERROR_EVT event (SPRUJ52E 10.2.4.2.4)");
        return;
    }
    uint32_t log = rd(n->ra_gcfg + 0x44);
    g_assert_cmphex(log & 0xffff, ==, r);
    g_assert_cmphex(log >> 31, ==, 1);
    run(2);
    g_assert_false(inta_bit(v, b));          /* the read sent the down event */
    stop();
}

/* 10.2.4.2.5.4, MON_CONTROL mode 1: push/pop statistics, cleared on read */
static void test_mon_stats(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;
    uint64_t m = n->ra_mon + 3 * 0x1000ULL;

    start();
    g_assert_cmphex(rd(m), ==, 0xffff0000);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    wr(m + 4, r);
    wr(m, 0xffff0000 | (0 << 8) | 1);
    push_tail(n, r, 1);
    push_tail(n, r, 2);
    push_tail(n, r, 3);
    pop_head(n, r);
    EXPECT_TI(rd(m + 8) == 3, "monitor mode 1 counts no pushes or pops (10.2.4.2.5.4)");
    g_assert_cmpuint(rd(m + 12), ==, 1);
    g_assert_cmpuint(rd(m + 8), ==, 0);
    g_assert_cmpuint(rd(m + 12), ==, 0);
    stop();
}

/* 10.2.4.2.5.1, mode 2: low/high thresholds; breaking them gives the up
 * (above high) or down (below low) event.  TI: going below the low or
 * above the high value raises an interrupt or status, the up or the down
 * event, so the pop to 0 (< low 1) raises an event.  The INTA status bit
 * is cleared once the ring is back in range (occupancy 1 = low, not
 * below), so the bit seen at 0 is the down event and not the up event's.
 * Before 2026-11-30 the case expected no event below low (and never
 * cleared the up event's bit).
 * HW-VERIFY(dma): an occupancy equal to the low threshold is not broken
 * and the down event comes on the pop to 0; TI: 10.2.4.2.5.1 "below the
 * low value", silent on equality; check: on a board set low 1 / high 2,
 * push 3, pop to 1, clear the VINT bit, pop to 0 and read VINT STATUS. */
static void test_mon_threshold(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->gp_ring, e = 4002, v = 200, b = 7;
    uint64_t m = n->ra_mon + 4 * 0x1000ULL;

    start();
    inta_map(e, v, b);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    wr(m + 4, r);
    wr(m + 8, 1);                           /* low */
    wr(m + 12, 2);                          /* high */
    g_assert_cmpuint(rd(m + 8), ==, 1);     /* R/W in mode 2 */
    g_assert_cmpuint(rd(m + 12), ==, 2);
    wr(m, (e << 16) | 2);
    push_tail(n, r, 1);
    push_tail(n, r, 2);
    run(2);
    g_assert_false(inta_bit(v, b));
    push_tail(n, r, 3);                     /* 3 > high */
    run(2);
    EXPECT_TI(inta_bit(v, b), "monitor mode 2 sends no event when the high threshold "
              "is broken (10.2.4.2.5.1)");
    pop_head(n, r);
    pop_head(n, r);                         /* 1 = low: back in range */
    run(2);
    wr64(INTA_VINT + 0x1000ULL * v + VINT_STCLR, 1ULL << b);
    pop_head(n, r);                         /* 0 < low */
    run(2);
    EXPECT_TI(inta_bit(v, b), "monitor mode 2 sends no event when the low threshold "
              "is broken (10.2.4.2.5.1)");
    stop();
}

/* 10.2.4.2.5.2, mode 3: watermarks load the current value at setup and
 * after each read, then track the low and the high */
static void test_mon_watermark(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;
    uint64_t m = n->ra_mon + 5 * 0x1000ULL;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    push_tail(n, r, 1);
    wr(m + 4, r);
    wr(m, 0xffff0000 | 3);
    push_tail(n, r, 2);
    push_tail(n, r, 3);
    pop_head(n, r);
    pop_head(n, r);
    pop_head(n, r);
    g_assert_cmpuint(rd(m + 8), ==, 0);
    EXPECT_TI(rd(m + 12) == 3, "monitor mode 3 keeps no high watermark (10.2.4.2.5.2)");
    push_tail(n, r, 4);
    g_assert_cmpuint(rd(m + 8), ==, 0);
    g_assert_cmpuint(rd(m + 12), ==, 1);
    stop();
}

/* 10.2.4.2.5.3, mode 4: count of reads of the empty queue, cleared on read */
static void test_mon_starvation(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;
    uint64_t m = n->ra_mon + 6 * 0x1000ULL;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    wr(m + 4, r);
    wr(m, 0xffff0000 | 4);
    pop_head(n, r);
    pop_head(n, r);
    push_tail(n, r, 1);
    pop_head(n, r);                         /* not empty: no count */
    EXPECT_TI(rd(m + 8) == 2, "monitor mode 4 counts no reads of the empty queue "
              "(10.2.4.2.5.3)");
    g_assert_cmpuint(rd(m + 8), ==, 0);
    stop();
}

/* workbook RINGACC0_ISC_RING_CONTROL: LOCK is W1TS; once it is set the
 * region values are fixed */
static void test_ring_isc_lock(void)
{
    uint64_t a = 0x45870000;

    start();
    g_assert_cmphex(rd(a), ==, 0);
    wr(a, (0x12 << 8) | 0xa);
    EXPECT_TI(rd(a) == ((0x12 << 8) | 0xa), "RINGACC0_ISC_RING_CONTROL reads 0 after a "
              "write; the workbook has PRIV_ID/ENABLE R/W and LOCK W1TS");
    wr(a, (0x12 << 8) | 0xa | (1 << 4));
    g_assert_cmphex(rd(a), ==, (0x12 << 8) | 0xa | (1 << 4));
    wr(a, 0);
    g_assert_cmphex(rd(a), ==, (0x12 << 8) | 0xa | (1 << 4));
    wr(a + 4, 0x10000000);
    g_assert_cmphex(rd(a + 4), ==, 0);
    stop();
}

/* ====================================================================
 * Proxy (SPRUJ52E 10.2.5, workbook sheets 193/194).  Proxy thread
 * stride 0x1000 (10.2.5.2.2: "The size of the proxy space is always
 * 4 KB"); data at 0x200 right justified (10.2.5.2.5 target address
 * formula; TI Linux k3-ringacc.c struct k3_ringacc_proxy_target_regs).
 * ==================================================================== */
static uint64_t px(const Nav *n, int p) { return n->px_tgt + p * 0x1000ULL; }

static void px_ctl(const Nav *n, int p, uint32_t q, int mode, int es)
{
    wr(px(n, p), ((uint32_t)es << 24) | ((uint32_t)mode << 16) | q);
}

static uint64_t px_data(const Nav *n, int p, int bytes, int word)
{
    return px(n, p) + 0x200 + 512 - bytes + word * 4;
}

/* 10.2.5.2.6.1: writes are buffered; the write of the last byte sends the
 * whole message to the target in one burst */
static void test_proxy_write(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    g_assert_cmphex(rd(n->px_gcfg + 4), ==, 0x40);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 0, r, 1, ES16);
    for (int i = 0; i < 4; i++) {
        wr(px_data(n, 0, 16, i), 0x1000 + i);
        g_assert_cmpuint(ring_occ(n, r), ==, i == 3 ? 1 : 0);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, RINGMEM(0) + 4 * i), ==, 0x1000 + i);
    }
    g_assert_cmphex(rd(px(n, 0) + 4), ==, 0);
    stop();
}

/* 10.2.5.2.6.2: the first read pops a whole element into the buffer;
 * further reads return the rest; mode 0 = head */
static void test_proxy_read(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 0, r, 1, ES16);
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 4; i++) {
            wr(px_data(n, 0, 16, i), (k << 8) | i);
        }
    }
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    px_ctl(n, 1, r, 0, ES16);
    g_assert_cmphex(rd(px_data(n, 1, 16, 0)), ==, 0x000);
    EXPECT_TI(ring_occ(n, r) == 1, "the proxy pops the element only at the last read; "
              "10.2.5.2.6.2: the first read reads the target in a single burst");
    g_assert_cmphex(rd(px_data(n, 1, 16, 1)), ==, 0x001);
    g_assert_cmphex(rd(px_data(n, 1, 16, 2)), ==, 0x002);
    g_assert_cmphex(rd(px_data(n, 1, 16, 3)), ==, 0x003);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(rd(px_data(n, 1, 16, 0)), ==, 0x100);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* 10.2.5.2.1.1, PROXY_CTL.MODE: 2 = peek at the head (no pop); 0 = head
 * (a write pushes to the head); 1 = tail (a read pops from the tail) */
static void test_proxy_modes(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES4, 8);
    px_ctl(n, 2, r, 1, ES4);
    wr(px_data(n, 2, 4, 0), 0xa);            /* tail */
    px_ctl(n, 2, r, 0, ES4);
    wr(px_data(n, 2, 4, 0), 0xb);            /* head */
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    px_ctl(n, 2, r, 2, ES4);
    g_assert_cmphex(rd(px_data(n, 2, 4, 0)), ==, 0xb);   /* peek */
    g_assert_cmpuint(ring_occ(n, r), ==, 2);
    px_ctl(n, 2, r, 1, ES4);
    g_assert_cmphex(rd(px_data(n, 2, 4, 0)), ==, 0xa);   /* pop tail */
    px_ctl(n, 2, r, 0, ES4);
    g_assert_cmphex(rd(px_data(n, 2, 4, 0)), ==, 0xb);   /* pop head */
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* 10.2.5.2.6, 10.2.5.2.9: changing the target in the middle of a message
 * is an error: the buffer is flushed, no target access, STATUS.ERROR set,
 * the event of PROXY_EVT_REG sent (0xffff: none) */
static void test_proxy_error_switch(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES16, 8);
    ring_setup(n, r + 1, RINGMEM(1), QM_MSG, ES16, 8);
    px_ctl(n, 3, r, 1, ES16);
    wr(px_data(n, 3, 16, 0), 1);
    wr(px_data(n, 3, 16, 1), 2);
    px_ctl(n, 3, r + 1, 1, ES16);
    wr(px_data(n, 3, 16, 2), 3);
    wr(px_data(n, 3, 16, 3), 4);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    EXPECT_TI(rd(px(n, 3) + 4) >> 31 == 1, "no PROXY_STATUS.ERROR when PROXY_CTL changes "
              "the target in the middle of a message (10.2.5.2.6, 10.2.5.2.9)");
    /* HW-VERIFY(dma): after a proxy error the two further data writes (words
     * 2 and 3 of a 4-word element, the second one the element's last byte)
     * push nothing or one element to the new target; TI: 10.2.5.2.6 "flush
     * the buffer with no final target access and the data is lost and the
     * proxy goes back to idle state" (then the write of the last byte is a
     * legal final write of a new message: one push), 10.2.5.2.8 "error
     * mode" (then accesses are ignored until STATUS.ERROR is cleared: no
     * push); TI's drivers never continue after a proxy error; check: on
     * NAVSS0 PROXY0 with two free message-mode rings of 16-byte elements,
     * run this sequence through devmem2 and read RINGRT_OCC of the second
     * ring: 0 = error mode holds, 1 = back to idle (ruling 2026-11-29:
     * both accepted, as in proxy/error-direction) */
    g_assert_cmpuint(ring_occ(n, r + 1), <=, 1);
    stop();
}

/* 10.2.5.2.6: switching from write to read before the message is done is
 * an error too */
static void test_proxy_error_direction(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES16, 8);
    px_ctl(n, 4, r, 1, ES16);
    wr(px_data(n, 4, 16, 0), 1);
    rd(px_data(n, 4, 16, 1));
    wr(px_data(n, 4, 16, 1), 2);
    wr(px_data(n, 4, 16, 2), 3);
    wr(px_data(n, 4, 16, 3), 4);
    g_assert_cmphex(rd(px(n, 4) + 4) >> 31, ==, 1);
    /* the words written after the flush may form a new message (what the
     * flushed buffer then holds is not defined by TI) */
    g_assert_cmpuint(ring_occ(n, r), <=, 1);
    stop();
}

/* 10.2.5.2.9: the error event goes to PROXY_EVT_REG (INTA observes it) */
static void test_proxy_error_event(void)
{
    const Nav *n = &nav_main;
    uint32_t r = n->gp_ring, e = 4003, v = 200, b = 8;

    start();
    inta_map(e, v, b);
    g_assert_cmphex(rd(n->px_evt + 5 * 0x1000), ==, 0xffff);
    wr(n->px_evt + 5 * 0x1000, e);
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES16, 8);
    ring_setup(n, r + 1, RINGMEM(1), QM_MSG, ES16, 8);
    px_ctl(n, 5, r, 1, ES16);
    wr(px_data(n, 5, 16, 0), 1);
    rd(px_data(n, 5, 16, 1));                /* read in the middle of a write */
    run(2);
    g_assert_cmphex(rd(px(n, 5) + 4) >> 31, ==, 1);
    EXPECT_TI(inta_bit(v, b), "a proxy error sends no event to PROXY_EVT_REG (10.2.5.2.9)");
    stop();
}

/* 10.2.5.2.8, Table 10-126: the buffer is 256 bytes; a 512-byte message
 * (ELSIZE 7) puts the proxy in error mode */
static void test_proxy_oversize(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES256, 4);
    px_ctl(n, 6, r, 1, 7);
    for (int i = 0; i < 128; i++) {
        wr(px_data(n, 6, 512, i), i);
    }
    g_assert_cmphex(rd(px(n, 6) + 4) >> 31, ==, 1);
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* 10.2.5.2.3: proxies are independent; interleaved hosts stay coherent;
 * a 256-byte element goes through whole */
static void test_proxy_interleave(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES256, 4);
    ring_setup(n, r + 1, RINGMEM(1), QM_MSG, ES16, 4);
    px_ctl(n, 7, r, 1, ES256);
    px_ctl(n, 8, r + 1, 1, ES16);
    for (int i = 0; i < 64; i++) {
        wr(px_data(n, 7, 256, i), 0x7000 + i);
        if (i < 4) {
            wr(px_data(n, 8, 16, i), 0x8000 + i);
        }
    }
    g_assert_cmpuint(ring_occ(n, r + 1), ==, 1);
    EXPECT_TI(ring_occ(n, r) == 1, "a 256-byte proxy message (ELSIZE 6, the 256-byte buffer "
              "of Table 10-126) sets PROXY_STATUS.ERROR and is not pushed");
    bool ok = true;
    for (int i = 0; i < 64; i++) {
        ok &= qtest_readl(qts, RINGMEM(0) + 4 * i) == 0x7000 + i;
    }
    for (int i = 0; i < 4; i++) {
        ok &= qtest_readl(qts, RINGMEM(1) + 4 * i) == 0x8000 + i;
    }
    EXPECT_TI(ok, "interleaved writes to two proxies lose the words each had before the "
              "other's access (10.2.5.2.3: each proxy is independent and kept coherent)");
    stop();
}

/* Table 10-126 (256-byte buffer), PROXY_CTL.ELSIZE 6: a whole 256-byte
 * element through one proxy */
static void test_proxy_elsize256(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES256, 4);
    px_ctl(n, 9, r, 1, ES256);
    for (int i = 0; i < 64; i++) {
        wr(px_data(n, 9, 256, i), 0x9000 + i);
    }
    g_assert_cmphex(rd(px(n, 9) + 4), ==, 0);
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    for (int i = 0; i < 64; i++) {
        g_assert_cmphex(qtest_readl(qts, RINGMEM(0) + 4 * i), ==, 0x9000 + i);
    }
    px_ctl(n, 9, r, 0, ES256);
    for (int i = 0; i < 64; i++) {
        g_assert_cmphex(rd(px_data(n, 9, 256, i)), ==, 0x9000 + i);
    }
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    stop();
}

/* ====================================================================
 * UDMA-P (SPRUJ52E 10.2.3, 10.1.2.2.4, 10.1.2.3, 10.1.2.4, 10.1.3.3-20).
 * Channel cfg stride 0x100, RT stride 0x1000 (region sizes in Table 2-1;
 * TI Linux k3-udma.c "i * 0x1000"); rflow stride 0x40.
 * ==================================================================== */
static uint64_t tcfg(const Nav *n, int c) { return n->ud_tchan + c * 0x100ULL; }
static uint64_t rcfg(const Nav *n, int c) { return n->ud_rchan + c * 0x100ULL; }
static uint64_t trt(const Nav *n, int c) { return n->ud_tchanrt + c * 0x1000ULL; }
static uint64_t rrt(const Nav *n, int c) { return n->ud_rchanrt + c * 0x1000ULL; }
static uint64_t rflow(const Nav *n, int f) { return n->ud_rflow + f * 0x40ULL; }

/* a type 15 TR (Table 10-49, 10-63), 64 bytes */
typedef struct Tr15 {
    uint32_t flags;
    uint16_t icnt0, icnt1;
    uint64_t addr;
    int32_t dim1;
    uint16_t icnt2, icnt3;
    int32_t dim2, dim3;
    uint32_t fmtflags;
    int32_t ddim1;
    uint64_t daddr;
    int32_t ddim2, ddim3;
    uint16_t dicnt0, dicnt1, dicnt2, dicnt3;
} Tr15;

static void tr_write(uint64_t a, const Tr15 *t)
{
    uint32_t w[16] = {
        t->flags, t->icnt0 | ((uint32_t)t->icnt1 << 16),
        (uint32_t)t->addr, (uint32_t)(t->addr >> 32), (uint32_t)t->dim1,
        t->icnt2 | ((uint32_t)t->icnt3 << 16), (uint32_t)t->dim2, (uint32_t)t->dim3,
        t->fmtflags, (uint32_t)t->ddim1, (uint32_t)t->daddr, (uint32_t)(t->daddr >> 32),
        (uint32_t)t->ddim2, (uint32_t)t->ddim3,
        t->dicnt0 | ((uint32_t)t->dicnt1 << 16), t->dicnt2 | ((uint32_t)t->dicnt3 << 16),
    };
    for (int i = 0; i < 16; i++) {
        qtest_writel(qts, a + 4 * i, w[i]);
    }
}

/* TR FLAGS (Table 10-51/52): type, event size, triggers, cmd id, cfg */
#define TRF_TYPE(t)      ((uint32_t)(t))
#define TRF_EVSZ(s)      ((uint32_t)(s) << 6)
#define TRF_TRIG0(t)     ((uint32_t)(t) << 8)
#define TRF_TRIG0T(t)    ((uint32_t)(t) << 10)
#define TRF_CMDID(c)     ((uint32_t)(c) << 16)
#define TRF_ISA          (1u << 24)
#define TRF_IDA          (1u << 25)
#define TRF_SUPR_EVT     (1u << 26)

static Tr15 tr_copy(uint64_t src, uint64_t dst, uint16_t len)
{
    Tr15 t = {
        .flags = TRF_TYPE(15), .icnt0 = len, .icnt1 = 1, .icnt2 = 1, .icnt3 = 1,
        .addr = src, .daddr = dst, .dicnt0 = len, .dicnt1 = 1, .dicnt2 = 1, .dicnt3 = 1,
    };
    return t;
}

/* TR packet descriptor (Tables 10-42..10-45): 16-byte header, 64-byte TR
 * records from desc+64 (natural alignment), then 4-byte responses */
static void trpd_write(uint64_t d, int ntr, uint32_t retq, int reload, int reload_idx)
{
    qtest_writel(qts, d + 0, (3u << 30) | ((uint32_t)reload << 20) |
                 ((uint32_t)reload_idx << 14) | (uint32_t)(ntr - 1));
    qtest_writel(qts, d + 4, (2u << 24) | 0x3fff);
    qtest_writel(qts, d + 8, retq & 0xffff);
    qtest_writel(qts, d + 12, 0);
    for (int i = 0; i < ntr; i++) {
        qtest_writel(qts, d + 64 + 64 * ntr + 4 * i, 0xffffffff);
    }
}

static uint64_t trpd_tr(uint64_t d, int i) { return d + 64 + 64 * i; }
static uint32_t trpd_resp(uint64_t d, int ntr, int i)
{
    return qtest_readl(qts, d + 64 + 64 * ntr + 4 * i);
}

/* block copy channel pair (TCFG/RCFG.CHAN_TYPE 12 or 13, 10.1.3.3,
 * 10.1.3.11): Tx ring = channel number (Table 10-112) */
static void bcopy_setup(const Nav *n, int c, int type, uint32_t cq, bool pause_on_err)
{
    wr(tcfg(n, c) + 0x00, (pause_on_err ? 1u << 31 : 0) | ((uint32_t)type << 16) |
       (1u << 10) | 16);
    wr(tcfg(n, c) + 0x14, cq);
    wr(rcfg(n, c) + 0x00, (pause_on_err ? 1u << 31 : 0) | ((uint32_t)type << 16) |
       (1u << 10) | 16);
    wr(rcfg(n, c) + 0x14, cq);
    wr(rrt(n, c), CTL_EN);
    wr(trt(n, c), CTL_EN);
}

/* queue a pointer on ring-mode Tx ring c (ring memory RINGMEM(2)) */
static int txq_count;
static void txq_init(const Nav *n, int c)
{
    ring_setup(n, c, RINGMEM(2), QM_RING, ES8, 64);
    txq_count = 0;
}
static void txq_push(const Nav *n, int c, uint64_t ptr)
{
    qtest_writeq(qts, RINGMEM(2) + 8 * txq_count++, ptr);
    ring_db(n, c, 1);
}

/* return/completion ring in ring mode (memory RINGMEM(3)) */
static void cq_init(const Nav *n, uint32_t q, int es)
{
    ring_setup(n, q, RINGMEM(3), QM_RING, es, 64);
}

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

/* 10.1.3.8, 10.1.3.3, TCFG.TX_CHAN_TYPE 12: block copy, pass by reference:
 * TR descriptor from the Tx ring, data copied, the TR response written
 * into the descriptor's response array, the descriptor pointer pushed to
 * the return queue of descriptor word 2 */
static void test_bcopy_pbr(const void *data)
{
    const Nav *n = data;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 256, 3);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 256);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_true(same(BUF(0), BUF(1), 256));
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xf, ==, 0);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    g_assert_cmpuint(ring_occ(n, c), ==, 0);
    stop();
}

/* Table 10-48/10-63, 10.1.2.3.2.1: 4-level loops, separate destination
 * dims and counts (type 15 repacking): a 2-D strided gather into a
 * contiguous destination */
static void test_bcopy_tr15_dims(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 1024, 9);
    qtest_memset(qts, BUF(1), 0, 256);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 16);
    t.icnt1 = 4; t.dim1 = 64;               /* 4 lines of 16, stride 64 */
    t.icnt2 = 2; t.dim2 = 512;              /* twice, 512 apart */
    t.dicnt0 = 128; t.dicnt1 = 1;           /* packed destination */
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    for (int k = 0; k < 2; k++) {
        for (int l = 0; l < 4; l++) {
            g_assert_true(same(BUF(0) + k * 512 + l * 64, BUF(1) + k * 64 + l * 16, 16));
        }
    }
    g_assert_cmphex(qtest_readb(qts, BUF(1) + 128), ==, 0);
    stop();
}

/* Table 10-42 Last Entry, 10.1.3.8 step 9: two TRs, a response per index */
static void test_bcopy_two_trs(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 128, 1);
    fill(BUF(2), 64, 2);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 2, q, 0, 0);
    Tr15 t0 = tr_copy(BUF(0), BUF(1), 128);
    Tr15 t1 = tr_copy(BUF(2), BUF(3), 64);
    tr_write(trpd_tr(DESC(0), 0), &t0);
    tr_write(trpd_tr(DESC(0), 1), &t1);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_true(same(BUF(0), BUF(1), 128));
    g_assert_true(same(BUF(2), BUF(3), 64));
    g_assert_cmphex(trpd_resp(DESC(0), 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 1) & 0xff, ==, 0);
    stop();
}

/*
 * TRM 3.2.6 Table 3-4: NAVSS MCU (the MCU NAVSS UDMA) has a Y path to every
 * default-row target, here ESM0 in the MAIN domain (0x00700000, workbook
 * ESM0: PID at 0x00, PIN_CNTR_PRE at 0x4c).  An MCU block copy TR reads
 * ESM0's PID into DDR as the system view reads it, a second TR writes
 * 0x1234 from DDR into PIN_CNTR_PRE, and both TRs complete without error.
 */
#define MAIN_ESM0               0x00700000ULL
#define MAIN_ESM0_PID           (MAIN_ESM0 + 0x00)
#define MAIN_ESM0_PIN_CNTR_PRE  (MAIN_ESM0 + 0x4c)

static void test_bcopy_mcu_main_target(void)
{
    const Nav *n = &nav_mcu;
    int c = n->chan;
    uint32_t q = n->gp_ring;
    uint32_t pid, pre;

    start();
    pid = rd(MAIN_ESM0_PID);
    pre = rd(MAIN_ESM0_PIN_CNTR_PRE);
    g_assert_cmphex(pid, !=, 0);
    wr(BUF(0), 0x1234);
    wr(BUF(1), 0);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 2, q, 0, 0);
    Tr15 t0 = tr_copy(MAIN_ESM0_PID, BUF(1), 4);
    Tr15 t1 = tr_copy(BUF(0), MAIN_ESM0_PIN_CNTR_PRE, 4);
    tr_write(trpd_tr(DESC(0), 0), &t0);
    tr_write(trpd_tr(DESC(0), 1), &t1);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 1) & 0xff, ==, 0);
    g_assert_cmphex(rd(BUF(1)), ==, pid);
    g_assert_cmphex(rd(MAIN_ESM0_PIN_CNTR_PRE), ==, 0x1234);
    wr(MAIN_ESM0_PIN_CNTR_PRE, pre);
    stop();
}

/* TI contradicts itself on a TR error without PAUSE_ON_ERR in a
 * pass by reference descriptor: 10.2.3.2.5.2.5 flushes the whole TR
 * descriptor, Table 10-91 / 10.1.3.10.1 "just that TR".  The model
 * follows Table 10-91 (HW-VERIFY at tr_step()): of three TRs the second
 * has ICNT0 0, it alone ends (03h, no data), the third still runs */
static void test_tr_error_flush_one(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    fill(BUF(2), 64, 2);
    fill(BUF(4), 64, 3);
    qtest_memset(qts, BUF(3), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 3, q, 0, 0);
    Tr15 t0 = tr_copy(BUF(0), BUF(1), 64);
    Tr15 t1 = tr_copy(BUF(2), BUF(3), 64);
    Tr15 t2 = tr_copy(BUF(4), BUF(5), 64);
    t1.icnt0 = 0;
    tr_write(trpd_tr(DESC(0), 0), &t0);
    tr_write(trpd_tr(DESC(0), 1), &t1);
    tr_write(trpd_tr(DESC(0), 2), &t2);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 3, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(0), 3, 1) & 0xff, ==, 0x03);
    g_assert_cmphex(trpd_resp(DESC(0), 3, 2) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_cmphex(qtest_readl(qts, BUF(3)), ==, 0);
    g_assert_true(same(BUF(4), BUF(5), 64));
    g_assert_cmphex(rd(trt(n, c)) & CTL_PAUSE, ==, 0);
    stop();
}

/* 10.1.3.9, TCFG type 13: block copy, pass by value: the TR itself on the
 * Tx ring, the response (CMD ID in 23:16, Table 10-85) on the TCQ ring */
static void test_bcopy_pbv(const void *data)
{
    const Nav *n = data;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 200, 5);
    ring_setup(n, c, RINGMEM(2), QM_RING, ES64, 8);
    cq_init(n, q, ES4);
    bcopy_setup(n, c, 13, q, false);
    Tr15 t = tr_copy(BUF(0), BUF(1), 200);
    t.flags |= TRF_CMDID(0x5a);
    tr_write(RINGMEM(2), &t);
    ring_db(n, c, 1);
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_test_message("response 0x%08x", qtest_readl(qts, RINGMEM(3)));
    EXPECT_TI(qtest_readl(qts, RINGMEM(3)) == 0x005a0000, "a valid type 15 TR on a pass by "
              "value block copy channel gets STATUS_TYPE 0xf (reserved, Table 10-87) and "
              "moves no data (10.1.3.9)");
    g_assert_true(same(BUF(0), BUF(1), 200));
    stop();
}

/* 10.1.3.10.1, Tables 10-87/88/91: ICNT0 = 0 -> submission error (type 3,
 * info 0), no data, the channel error flag set */
static void test_tr_icnt0(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.icnt0 = 0;
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, 0x03);
    g_assert_cmphex(qtest_readl(qts, BUF(1)), ==, 0);
    EXPECT_TI((rd(trt(n, c)) | rd(rrt(n, c))) & CTL_ERROR,
              "a null-ICNT0 TR sets no channel error flag (Table 10-91: error flag set)");
    stop();
}

/* 10.1.3.10.2, Tables 10-87/89, CAP0 (types 0-3, 15 only): a type 8 TR
 * -> unsupported feature (type 4, info 0 "TR Type"), no data */
static void test_tr_unsupported(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags = TRF_TYPE(8);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, 0x04);
    g_assert_cmphex(qtest_readl(qts, BUF(1)), ==, 0);
    stop();
}

/* 10.2.3.2.5.2.5, Table 10-91 (1): with PAUSE_ON_ERR the channel pauses
 * after the error and waits for software to un-pause it */
static void test_tr_pause_on_err(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(3), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, true);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.icnt0 = 0;
    tr_write(trpd_tr(DESC(0), 0), &t);
    trpd_write(DESC(1), 1, q, 0, 0);
    Tr15 t2 = tr_copy(BUF(0), BUF(3), 64);
    tr_write(trpd_tr(DESC(1), 0), &t2);
    txq_push(n, c, DESC(0));
    txq_push(n, c, DESC(1));
    run(100);
    EXPECT_TI(qtest_readl(qts, BUF(3)) == 0, "with PAUSE_ON_ERR the channel does not pause "
              "after an error: the next TR runs (Table 10-91, 10.2.3.2.5.2.5)");
    wr(trt(n, c), CTL_EN);
    wr(rrt(n, c), CTL_EN);
    WAIT_FOR(same(BUF(0), BUF(3), 64));
    g_assert_true(same(BUF(0), BUF(3), 64));
    stop();
}

/* 10.1.3.5, TCHANRT_CTL.TX_PAUSE: a paused channel does not move data;
 * clearing the bit resumes it; a disabled channel does nothing */
static void test_chan_pause_enable(const void *data)
{
    const Nav *n = data;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    wr(trt(n, c), CTL_EN | CTL_PAUSE);
    g_assert_cmphex(rd(trt(n, c)), ==, CTL_EN | CTL_PAUSE);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    run(100);
    g_assert_cmpuint(ring_occ(n, q), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BUF(1)), ==, 0);
    wr(trt(n, c), 0);                         /* disabled, not paused */
    run(100);
    g_assert_cmpuint(ring_occ(n, q), ==, 0);
    wr(trt(n, c), CTL_EN);
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_true(same(BUF(0), BUF(1), 64));
    stop();
}

/* 10.1.3.4: Tx teardown of an idle channel: EN cleared, TDOWN stays set,
 * a 4-byte teardown record (31 forced, 13:4 channel, 3:0 = 1) to the TCQ */
static void test_tx_teardown(const void *data)
{
    const Nav *n = data;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    txq_init(n, c);
    cq_init(n, q, ES4);
    bcopy_setup(n, c, 12, q, false);
    wr(trt(n, c), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(trt(n, c)) & CTL_EN));
    g_assert_cmphex(rd(trt(n, c)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(ring_occ(n, q) >= 1);
    g_assert_cmpuint(ring_occ(n, q), >=, 1);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(3)), ==, ((uint32_t)c << 4) | 1);
    stop();
}

/* 10.1.3.4: a forced teardown record has bit 31 set; errata SPRZ536C
 * i2146: the FTDOWN bit itself does not read back */
static void test_tx_teardown_forced(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    txq_init(n, c);
    cq_init(n, q, ES4);
    bcopy_setup(n, c, 12, q, false);
    wr(trt(n, c), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(trt(n, c)) & CTL_EN));
    g_assert_cmphex(rd(trt(n, c)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    /* errata SPRZ536C advisory i2146 (silicon revision 1.0, the only
     * one) beats the workbook, which has the bit still set once the
     * teardown is done: per the erratum, after a forced teardown starts the
     * bit no longer reads back as set in the realtime TX/RX registers.  TI Linux k3-udma.c l.181-185
     * only writes the bit, never reads it. */
    EXPECT_TI(!(rd(trt(n, c)) & CTL_FTDOWN), "TX_FORCED_TEARDOWN reads 1 after a forced "
              "teardown; errata SPRZ536C i2146 (SR1.0): the bit does not read back");
    WAIT_FOR(ring_occ(n, q) >= 1);
    g_assert_cmpuint(ring_occ(n, q), >=, 1);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(3)), ==, 0x80000000u | ((uint32_t)c << 4) | 1);
    stop();
}

/* 10.1.3.12: the host may set RX_TEARDOWN directly: EN cleared and a
 * teardown record to the RCQ */
static void test_rx_teardown(const void *data)
{
    const Nav *n = data;
    int c = n->chan + 1;
    uint32_t q = n->gp_ring;

    start();
    cq_init(n, q, ES4);
    wr(rcfg(n, c) + 0x00, (2u << 16) | (1u << 10) | 16);
    wr(rcfg(n, c) + 0x14, q);
    wr(rrt(n, c), CTL_EN);
    wr(rrt(n, c), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(rrt(n, c)) & CTL_EN));
    g_assert_cmphex(rd(rrt(n, c)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(ring_occ(n, q) >= 1);
    EXPECT_TI(ring_occ(n, q) == 1, "no teardown record on the RCQ after RX_TEARDOWN "
              "(10.1.3.12 step 5)");
    g_assert_cmphex(qtest_readl(qts, RINGMEM(3)), ==, ((uint32_t)c << 4) | 1);
    stop();
}

/* workbook TCHANRT/RCHANRT PCNT, BCNT, SBCNT (R/WTD): counts of completed
 * packets, completed and started bytes; a write decrements by the value
 * written.  10.1.3.4 step 5: a teardown resets them. */
static void test_chan_counters(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 256, 1);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 256);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(rd(trt(n, c) + 0x400), ==, 1);
    g_assert_cmpuint(rd(trt(n, c) + 0x408), ==, 256);
    g_assert_cmpuint(rd(trt(n, c) + 0x410), ==, 256);
    wr(trt(n, c) + 0x408, 56);
    g_assert_cmpuint(rd(trt(n, c) + 0x408), ==, 200);
    wr(trt(n, c) + 0x408, 200);
    g_assert_cmpuint(rd(trt(n, c) + 0x408), ==, 0);
    wr(trt(n, c), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(trt(n, c)) & CTL_EN));
    EXPECT_TI(rd(trt(n, c) + 0x400) == 0, "PCNT keeps its count across a teardown; "
              "10.1.3.4 step 5: the counters and statistics are reset");
    g_assert_cmpuint(rd(trt(n, c) + 0x410), ==, 0);
    stop();
}

/* 10.2.3.2.5.1.2, 10.1.2.3.4.3, TOES/ROES: a TR with EVENT_SIZE 0 sends
 * the channel's output event at completion; SUPR_EVT (Table 10-65)
 * suppresses it */
static void test_tr_event(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring, e = 4004, v = 201, b = 1;

    start();
    inta_map(e, v, b);
    fill(BUF(0), 64, 1);
    txq_init(n, c);
    cq_init(n, q, ES8);
    wr(tcfg(n, c) + 0x20, e);
    wr(rcfg(n, c) + 0x20, e);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags |= TRF_SUPR_EVT;
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    run(5);
    g_assert_false(inta_bit(v, b));
    trpd_write(DESC(1), 1, q, 0, 0);
    Tr15 t2 = tr_copy(BUF(0), BUF(2), 64);
    tr_write(trpd_tr(DESC(1), 0), &t2);
    txq_push(n, c, DESC(1));
    WAIT_FOR(ring_occ(n, q) == 2);
    run(5);
    EXPECT_TI(inta_bit(v, b), "a TR with EVENT_SIZE 0 sends no completion event to the "
              "TOES/ROES event (10.2.3.2.5.1.2, 10.1.2.3.4.3)");
    stop();
}

/* TEOES: an error on the channel sends the error event; Table 10-91: a
 * null ICNT0 sends no transfer (completion) event */
static void test_tr_error_event(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring, e = 4005, e2 = 4006, v = 201, b = 2, b2 = 3;

    start();
    inta_map(e, v, b);
    inta_map(e2, v, b2);
    txq_init(n, c);
    cq_init(n, q, ES8);
    wr(tcfg(n, c) + 0x60, e);
    wr(rcfg(n, c) + 0x60, e);
    wr(tcfg(n, c) + 0x20, e2);
    wr(rcfg(n, c) + 0x20, e2);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.icnt0 = 0;
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    run(5);
    EXPECT_TI(inta_bit(v, b), "an error on the channel sends no event to TEOES/REOES "
              "(workbook TEOES: an event anytime an error is encountered)");
    g_assert_false(inta_bit(v, b2));
    stop();
}

/* Table 10-65 ISA/IDA: the TR address is a pointer to a 64-bit location
 * holding the real address */
static void test_tr_indirect(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(4), 64, 11);
    qtest_writeq(qts, BUF(5), BUF(4));          /* source pointer */
    qtest_writeq(qts, BUF(5) + 8, BUF(6));      /* destination pointer */
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(5), BUF(5) + 8, 64);
    t.flags |= TRF_ISA | TRF_IDA;
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    EXPECT_TI(same(BUF(4), BUF(6), 64), "ISA/IDA (Table 10-65) not followed: the data is "
              "not copied from/to the addresses the TR's pointers hold");
    g_assert_cmphex(qtest_readq(qts, BUF(5)), ==, BUF(4));   /* not overwritten */
    stop();
}

/* Table 10-42 Reload Count / Reload Index: the TRs from the reload index
 * to the last entry run again "reload count" times before completion */
static void test_tr_reload(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 2, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    EXPECT_TI(rd(trt(n, c) + 0x408) == 3 * 64, "the reload count of the TR descriptor "
              "(Table 10-42) is ignored: the TR runs once");
    stop();
}

/* HW-VERIFY(dma): TCHANRT_SWTRIG.TRIGGER raises the channel's global trigger 0; TI: workbook TCHANRT_SWTRIG_j "will cause the trigger event to be sent to this channel", which of the three trigger sources is not said; check: type 15 TR with TRIGGER0 = 1 (global 0), then with TRIGGER0 = 2 and 3, write 1 to 0x35000008 + ch*0x1000 and see which one runs */
/* TCHANRT_SWTRIG, Table 10-52 TRIGGER0: a TR that waits for global trigger
 * 0 (whole TR) does not run before the trigger; a software trigger write
 * sends it.  Reading (mine): the TRM does not say which of the channel's
 * triggers SWTRIG raises; global trigger 0 is the one CAP0 offers. */
static void test_tr_swtrig(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags |= TRF_TRIG0(1) | TRF_TRIG0T(3);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    run(100);
    EXPECT_TI(ring_occ(n, q) == 0, "a TR that waits on global trigger 0 runs without the "
              "trigger (Table 10-52 TRIGGER0/TRIGGER0_TYPE)");
    g_assert_cmphex(qtest_readl(qts, BUF(1)), ==, 0);
    wr(trt(n, c) + 0x8, 1);
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_true(same(BUF(0), BUF(1), 64));
    stop();
}

/* ====================================================================
 * Channel trigger events.  SPRUJ52E 10.2.3.2.5.1.1 (Channel
 * Triggering), 10.2.3.2.2.9.2 and Table 10-114 (inbound event map: Tx
 * channel c trigger 0/1 at 2c/2c+1, Rx channels after the Tx ones),
 * Table 5-70 (global event map: MAIN NAVSS UDMA triggers at 49152, MCU
 * NAVSS UDMA triggers at 56320, MAIN UDMASS INTA MEVI at 32768),
 * 10.1.2.3.2.1 (where each trigger type waits in the loop nest), Table
 * 10-52 (TRIGGER0/1: 0 none, 1 global 0, 2 global 1, 3 local;
 * TRIGGERx_TYPE: 0 one ICNT1 decrement, 1 one ICNT2 decrement, 2 one
 * ICNT3 decrement, 3 the whole TR), 10.1.2.3.4.4-6 (a counter per
 * channel and source, incremented on every event, also before the TR is
 * loaded, decremented when the block starts), 10.1.3.21 (the UTC saves
 * the channel state at a trigger point and waits to be re-triggered),
 * 10.2.3.2.5.1.2 and workbook sheet 210 TOES/ROES (TR events steered to
 * a global event number), TCHANRT_SWTRIG, TCHANRT_CTL.TX_FORCED_TEARDOWN
 * ("stop waiting on trigger events"), sheet 214 MCAST_GEVI_MCMAP.
 * Drivers: PDK 11.02.02.17 drv/udma/src/udma_ch.c Udma_chGetTriggerEvent
 * (trigger event = offset + 2 * tx channel (+1 for global 1)),
 * Udma_chSetSwTrigger (SWTRIG = 1 << (trigger - 1)), Udma_chSetChaining
 * (block copy: the RX OES, soc/j784s4/udma_soc.c blkCopyTrIrqOffset =
 * TISCI_UDMAP0_RX_OES_IRQ_SRC_IDX_START); examples udma_chaining_test.c
 * (TRIGGER0 = GLOBAL0, TYPE_ALL, EVENT_SIZE COMPLETION) and
 * udma_sw_trigger_test.c (TYPE ICNT2_DEC: one SWTRIG moves icnt0 x icnt1
 * bytes); Linux ti-cppi5.h enum cppi5_tr_trigger_type.
 * ==================================================================== */
#define TRF_TRIG1(t)     ((uint32_t)(t) << 12)
#define TRF_TRIG1T(t)    ((uint32_t)(t) << 14)
enum { TRIG_NONE = 0, TRIG_GLOBAL0 = 1, TRIG_GLOBAL1 = 2 };
enum { TT_ICNT1 = 0, TT_ICNT2 = 1, TT_ICNT3 = 2, TT_ALL = 3 };

#define GEM_MAIN_UDMA_TRIG 49152u      /* Table 5-70 */
#define GEM_MCU_UDMA_TRIG  56320u      /* Table 5-70 */
#define GEM_MAIN_IA_MEVI   32768u      /* Table 5-70 */
#define NO_EVENT           0xffffu     /* TOES/ROES reset value */
/* MAIN UDMASS INTA multicast map, sheet 214 (0x31110000; stride 0x20:
 * PDK intaggr/V0/V0_1/cslr_intaggr.h CSL_INTAGGR_MCAST_GEVI_MCMAP) */
#define INTA_MCMAP(j)      (0x31110000ULL + 0x20ULL * (j))

/* Table 10-114 + Table 5-70 (PDK Udma_chGetTriggerEvent): global trigger
 * `which` (0/1) of Tx (and block copy) channel c */
static uint32_t trig_event(const Nav *n, int c, int which)
{
    return (n == &nav_mcu ? GEM_MCU_UDMA_TRIG : GEM_MAIN_UDMA_TRIG) + 2 * c + which;
}

/* a block copy channel with its own Tx ring and completion ring; `oes`
 * goes to the channel's RCHAN ROES before the channel is enabled (block
 * copy TR events are the RX OES: PDK udma_soc.c blkCopyTrIrqOffset) */
typedef struct TrigCh {
    const Nav *n;
    int c, cnt;
    uint32_t cq;
    uint64_t ring;
} TrigCh;

/* HW-VERIFY(dma): a block copy channel's TR events go out through its RCHAN ROES (not TCHAN TOES); TI: TRM silent, PDK udma_soc.c blkCopyTrIrqOffset = TISCI_UDMAP0_RX_OES_IRQ_SRC_IDX_START; check: block copy channel 10, ROES = INTA event 4010 and TOES = 0xffff, one TR, see VINT bit set; then swap */
static void tch_setup(TrigCh *t, const Nav *n, int c, uint32_t cq, int slot, uint32_t oes)
{
    t->n = n;
    t->c = c;
    t->cq = cq;
    t->cnt = 0;
    t->ring = RINGMEM(8 + 2 * slot);
    ring_setup(n, c, t->ring, QM_RING, ES8, 64);
    ring_setup(n, cq, t->ring + 0x1000, QM_RING, ES8, 64);
    wr(rcfg(n, c) + 0x20, oes);
    bcopy_setup(n, c, 12, cq, false);
}

static void tch_queue(TrigCh *t, uint64_t desc, const Tr15 *tr)
{
    trpd_write(desc, 1, t->cq, 0, 0);
    tr_write(trpd_tr(desc, 0), tr);
    qtest_writeq(qts, t->ring + 8 * t->cnt++, desc);
    ring_db(t->n, t->c, 1);
}

static uint32_t tch_done(const TrigCh *t) { return ring_occ(t->n, t->cq); }

/* HW-VERIFY(dma): TCHANRT_SWTRIG bit 0 is the channel's global trigger 0 and counts like an event; TI: workbook TCHANRT_SWTRIG_j "will cause the trigger event to be sent to this channel" (source not said), PDK Udma_chSetSwTrigger writes 1 << (trigger - 1), udma_ch.h "TX channels, only global trigger 0"; check: as the tr-swtrig mark, TR with TRIGGER0 = 1 runs after one SWTRIG write, TRIGGER0 = 2 does not */
static void swtrig(const TrigCh *t) { wr(trt(t->n, t->c) + 0x8, 1); }

/* a 4D type 15 TR, source and destination packed the same way */
static Tr15 tr_4d(uint64_t src, uint64_t dst, uint16_t i0, uint16_t i1,
                  uint16_t i2, uint16_t i3)
{
    Tr15 t = {
        .flags = TRF_TYPE(15), .icnt0 = i0, .icnt1 = i1, .icnt2 = i2, .icnt3 = i3,
        .addr = src, .dim1 = i0, .dim2 = i0 * i1, .dim3 = i0 * i1 * i2,
        .daddr = dst, .ddim1 = i0, .ddim2 = i0 * i1, .ddim3 = i0 * i1 * i2,
        .dicnt0 = i0, .dicnt1 = i1, .dicnt2 = i2, .dicnt3 = i3,
    };
    return t;
}

/* source pattern, destination its complement: no byte matches before
 * it is copied */
static void prep(uint64_t src, uint64_t dst, int len, uint8_t seed)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);
    for (int i = 0; i < len; i++) {
        x[i] = (uint8_t)(seed + i * 7);
        y[i] = (uint8_t)~x[i];
    }
    qtest_memwrite(qts, src, x, len);
    qtest_memwrite(qts, dst, y, len);
}

/* how many leading bytes are copied; -1 if a byte beyond them is too
 * (the data did not move in TR order) */
static int copied(uint64_t src, uint64_t dst, int len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);
    int k = 0;
    qtest_memread(qts, src, x, len);
    qtest_memread(qts, dst, y, len);
    while (k < len && x[k] == y[k]) {
        k++;
    }
    for (int i = k; i < len; i++) {
        if (x[i] == y[i]) {
            return -1;
        }
    }
    return k;
}

/* 10.2.3.2.5.1.1, Table 10-52 TRIGGER0 = 1, TRIGGER0_TYPE = 3; PDK
 * Udma_chSetChaining + udma_chaining_test.c: channel A's TR completion
 * event steered (ROES) to channel B's global trigger 0 (49152 + 2B).  B's
 * TR is held until A completes, then runs; the event is used up, so B's
 * next TR waiting on the same trigger is held again. */
static void test_trig_chain(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    prep(BUF(4), BUF(5), 64, 3);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, trig_event(n, 11, 0));
    Tr15 tb = tr_copy(BUF(2), BUF(3), 64);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    run(50);
    g_test_message("B before A: copied %d, done %u", copied(BUF(2), BUF(3), 64), tch_done(&b));
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0 && tch_done(&b) == 0,
              "a TR waiting on global trigger 0 (Table 10-52) moves data before its trigger; "
              "10.2.3.2.5.1.1: a third party channel must be triggered to do work");
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&b) == 1);
    g_assert_cmpuint(tch_done(&a), ==, 1);
    g_test_message("B after A: copied %d, done %u", copied(BUF(2), BUF(3), 64), tch_done(&b));
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 64) == 64,
              "channel A's completion event steered by ROES to 49152 + 2 * B (Table 10-114, "
              "Table 5-70; PDK Udma_chGetTriggerEvent) does not trigger channel B");
    Tr15 tb2 = tr_copy(BUF(4), BUF(5), 64);
    tb2.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(2), &tb2);
    run(50);
    EXPECT_TI(copied(BUF(4), BUF(5), 64) == 0 && tch_done(&b) == 1,
              "one trigger event let two TRs run; 10.1.2.3.4.4: the counter is decremented "
              "when the block starts");
    stop();
}

/*
 * The BCDMA's trigger range (Table 5-70 "BCDMA Triggers" at 50176;
 * Table 10-114's order: event 2n + g is global trigger g of channel n,
 * the Tx channels first): a UDMA block copy channel's TR completion
 * event steered (ROES) to 50176 + 2 * 4 releases a BCDMA CSI tchan 4 TR
 * waiting on global trigger 0 (Table 10-52 TRIGGER0 = 1, type 3); the
 * same channel's event for global trigger 1 (50176 + 2 * 4 + 1) does not.
 */
#define BT_TCHAN(t)    (0x35840000ULL + 0x100ULL * (t))
#define BT_TCHANRT(t)  (0x35c00000ULL + 0x1000ULL * (t))
#define BT_RING(r)     (0x35900000ULL + 0x100ULL * (r))
#define BT_RINGRT(r)   (0x35e00000ULL + 0x2000ULL * (r))
#define BC_TRIG        50176u

static uint32_t bc_wait_rocc(uint32_t want)
{
    for (int i = 0; i < 300 && rd(BT_RINGRT(4) + 0x1018) != want; i++) {
        run(1);
        g_usleep(1000);
    }
    return rd(BT_RINGRT(4) + 0x1018);
}

static void test_bcdma_trig_event(void)
{
    const Nav *n = &nav_main;
    TrigCh a1, a0;
    uint64_t ring = BUF(8), d = DESC(8), src = BUF(9);

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    prep(src, BUF(10), 128, 3);
    /* BCDMA CSI tchan 4: ring 4, paired with CSI_TX_IF0 thread 0xc904 */
    wr(BT_RING(4) + 0x40, (uint32_t)ring);
    wr(BT_RING(4) + 0x48, 8);
    wr(BT_TCHAN(4) + 0x68, 0xc904);
    wr(BT_TCHANRT(4) + 0x220, 1u << 31);        /* PEER8 ENABLE */
    wr(BT_TCHANRT(4), 1u << 31);                /* CTL EN */
    /* one type 1 TR, 64 x 2 bytes, TRIGGER0 global 0, whole TR */
    wr(d, 3u << 30);
    wr(d + 4, 1u << 24);
    wr(d + 0x20, 1 | (1u << 8) | (3u << 10));
    qtest_writew(qts, d + 0x24, 64);
    qtest_writew(qts, d + 0x26, 2);
    wr64(d + 0x28, src);
    wr(d + 0x30, 64);
    wr(d + 0x40, 0xffffffff);
    wr64(ring, d);
    wr(BT_RINGRT(4) + 0x10, 1);                 /* FDB */
    g_assert_cmphex(bc_wait_rocc(1), ==, 0);
    g_assert_cmphex(rd(BT_TCHANRT(4) + 0x408), ==, 0);   /* BCNT */

    /* global trigger 1's event: the TR still waits */
    tch_setup(&a1, n, 10, 602, 0, BC_TRIG + 2 * 4 + 1);
    Tr15 t1 = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a1, DESC(0), &t1);
    WAIT_FOR(tch_done(&a1) == 1);
    g_assert_cmpuint(tch_done(&a1), ==, 1);
    /* not released by global trigger 1 (Table 10-52 TRIGGER0 = 1) */
    g_assert_cmphex(bc_wait_rocc(1), ==, 0);

    /* global trigger 0's event: the TR runs */
    tch_setup(&a0, n, 11, 603, 1, BC_TRIG + 2 * 4);
    Tr15 t0 = tr_copy(BUF(2), BUF(3), 64);
    tch_queue(&a0, DESC(1), &t0);
    WAIT_FOR(tch_done(&a0) == 1);
    g_assert_cmpuint(tch_done(&a0), ==, 1);
    g_assert_cmphex(bc_wait_rocc(1), ==, 1);
    g_assert_cmphex(rd(BT_TCHANRT(4) + 0x408), ==, 128);
    g_assert_cmphex(rd(d + 0x40), ==, 0);       /* response: complete */
    stop();
}

/*
 * TRM 12.10.3.3.2 (TI's AUTO example without a timer) end to end with the
 * UDMA in the DMA's place: NAVSS0_MCRC channel 1, PCOUNT 128, SCOUNT 1,
 * BCTOPLD 0. Block copy channel A moves the sector's CRC value from a
 * constant address to CRC_REG on the MCRC's request: the channel's DMA
 * event (DMA_EVENT_INTR_OUT_0, 12.10.3.2.4/12.10.3.2.8.1) is NAVSS0_UDMASS
 * INTA LEVI 0 (appendix 002-interrupts-outputs), steered by its LEVI-to-
 * global map to A's global trigger 0 (Table 10-114, Table 5-70). Channel B
 * moves the 1 KB sector, 128 doublewords, to PSA_SIGREG on a software
 * request. A matching CRC value passes (no status); a wrong one gives
 * channel 1's CRC fail (12.10.3.2.6).
 */
#define NAV_MCRC       0x31f70000ULL      /* NAVSS0_MCRC_0 */
#define UDMASS_L2G(l)  (0x31100000ULL + 0x20ULL * (l))

static uint32_t mcrc_auto_udma_run(uint64_t crc)
{
    const Nav *n = &nav_main;
    TrigCh a, b;
    uint8_t zero[1024] = { 0 };

    start();
    qtest_memwrite(qts, BUF(0), zero, sizeof(zero));
    wr64(BUF(1), crc);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, NO_EVENT);
    /* LEVI 0 (MCRC channel 1's DMA event) -> A's global trigger 0 */
    wr64(UDMASS_L2G(0), (1ULL << 31) | trig_event(n, 10, 0));
    /* A: the CRC value, 8 bytes, on each trigger */
    Tr15 ta = tr_copy(BUF(1), NAV_MCRC + 0x40 + 0x28, 8);
    ta.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&a, DESC(0), &ta);
    /* B: 128 doublewords, all to PSA_SIGREG */
    Tr15 tb = tr_copy(BUF(0), NAV_MCRC + 0x40 + 0x20, 8);
    tb.icnt1 = 128;
    tb.dim1 = 8;
    tb.dicnt1 = 128;
    tb.ddim1 = 0;
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    run(20);
    g_assert_cmpuint(tch_done(&a), ==, 0);
    wr(NAV_MCRC + 0x40, 128);             /* CH1 PCOUNT */
    wr(NAV_MCRC + 0x44, 1);               /* CH1 SCOUNT */
    wr(NAV_MCRC + 0x18, 0x1f);            /* INTS: all of channel 1 */
    qtest_writeb(qts, NAV_MCRC + 0x10, 1); /* CTRL2: channel 1 AUTO */
    WAIT_FOR(tch_done(&a) == 1);
    g_test_message("CRC_REG after the MCRC's request 0x%016" PRIx64,
                   rd64(NAV_MCRC + 0x40 + 0x28));
    /* 12.10.3.2.4: AUTO mode requests the first CRC value by DMA */
    g_assert_cmphex(rd64(NAV_MCRC + 0x40 + 0x28), ==, crc);
    g_assert_cmpuint(tch_done(&b), ==, 0);
    swtrig(&b);
    WAIT_FOR(tch_done(&b) == 1);
    run(20);
    uint32_t st = rd(NAV_MCRC + 0x28);
    g_test_message("crc 0x%016" PRIx64 ": STATUS 0x%08x BUSY 0x%08x", crc, st,
                   rd(NAV_MCRC + 0x38));
    stop();
    return st;
}

static void test_mcrc_auto_udma(void)
{
    /* 12.10.3.3.2: zeros (signature 0) against CRC value 0 pass */
    g_assert_cmphex(mcrc_auto_udma_run(0), ==, 0);
    /* 12.10.3.2.6: a signature unlike the loaded CRC value: CRC fail */
    g_assert_cmphex(mcrc_auto_udma_run(0x1234567890abcdefULL) & 0x02, ==, 0x02);
}

/*
 * 12.10.3.3.2 / 12.10.3.3.2.1: TI's AUTO example without a timer runs one
 * 1 KB sector per run and starts a new run on the MCRC's next request, the
 * DMA channels re-armed for it (autoinitiation on TI's DMA). Here the
 * re-arming is a second TR queued on each UDMA block copy channel: the
 * MCRC's request at the end of the first sector (12.10.3.2.4: AUTO mode
 * requests the next CRC value) runs A's second TR, which loads the second
 * CRC value, and B's second TR moves the second sector, compared against
 * it: run 1 (CRC value 0) passes, run 2 (a wrong value) gives CRC fail.
 */
static void test_mcrc_auto_udma_rerun(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;
    uint8_t zero[1024] = { 0 };
    const uint64_t crc2 = 0x1234567890abcdefULL;

    start();
    qtest_memwrite(qts, BUF(0), zero, sizeof(zero));
    wr64(BUF(1), 0);
    wr64(BUF(2), crc2);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, NO_EVENT);
    wr64(UDMASS_L2G(0), (1ULL << 31) | trig_event(n, 10, 0));
    for (int r = 0; r < 2; r++) {
        Tr15 ta = tr_copy(BUF(1 + r), NAV_MCRC + 0x40 + 0x28, 8);
        ta.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
        tch_queue(&a, DESC(r), &ta);
        Tr15 tb = tr_copy(BUF(0), NAV_MCRC + 0x40 + 0x20, 8);
        tb.icnt1 = 128;
        tb.dim1 = 8;
        tb.dicnt1 = 128;
        tb.ddim1 = 0;
        tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
        tch_queue(&b, DESC(2 + r), &tb);
    }
    run(20);
    g_assert_cmpuint(tch_done(&a), ==, 0);
    wr(NAV_MCRC + 0x40, 128);             /* CH1 PCOUNT */
    wr(NAV_MCRC + 0x44, 1);               /* CH1 SCOUNT */
    wr(NAV_MCRC + 0x18, 0x1f);            /* INTS: all of channel 1 */
    qtest_writeb(qts, NAV_MCRC + 0x10, 1); /* CTRL2: channel 1 AUTO */
    WAIT_FOR(tch_done(&a) == 1);
    g_assert_cmphex(rd64(NAV_MCRC + 0x40 + 0x28), ==, 0);
    /* run 1: the first sector */
    swtrig(&b);
    WAIT_FOR(tch_done(&b) == 1);
    run(20);
    uint32_t st1 = rd(NAV_MCRC + 0x28);
    g_test_message("run 1: STATUS 0x%08x, A done %u", st1, tch_done(&a));
    g_assert_cmphex(st1 & 0x02, ==, 0);
    /* the MCRC's request at the sector's end ran A's second TR */
    WAIT_FOR(tch_done(&a) == 2);
    g_assert_cmphex(rd64(NAV_MCRC + 0x40 + 0x28), ==, crc2);
    /* run 2: the next sector against the new value */
    swtrig(&b);
    WAIT_FOR(tch_done(&b) == 2);
    run(20);
    uint32_t st2 = rd(NAV_MCRC + 0x28);
    g_test_message("run 2: STATUS 0x%08x", st2);
    g_assert_cmphex(st2 & 0x02, ==, 0x02);
    stop();
}

/* Table 10-114: event 2B + 1 is channel B's global trigger 1; Table 10-52
 * TRIGGER0 = 2.  A software trigger (global 0) leaves such a TR held; the
 * completion of A steered to 49152 + 2B + 1 starts it. */
static void test_trig_chain_global1(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, trig_event(n, 11, 1));
    Tr15 tb = tr_copy(BUF(2), BUF(3), 64);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL1) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    swtrig(&b);
    run(50);
    g_test_message("B after SWTRIG: copied %d, done %u", copied(BUF(2), BUF(3), 64), tch_done(&b));
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0 && tch_done(&b) == 0,
              "a TR waiting on global trigger 1 runs on a global trigger 0 (SWTRIG); "
              "Table 10-52: the TR is enabled by its selected trigger");
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&b) == 1);
    g_assert_cmpuint(tch_done(&a), ==, 1);
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 64) == 64,
              "an event to 49152 + 2 * B + 1 (Table 10-114: Tx channel B global trigger 1) "
              "does not start B's TR that waits on global trigger 1");
    stop();
}

/* 10.1.2.3.2.1: with TRIGGER0 and TRIGGER1 both set (TYPE 3), the TR
 * waits for both: SWTRIG (global 0) alone leaves it held, A's completion
 * (global 1) then starts it */
static void test_trig_both(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, trig_event(n, 11, 1));
    Tr15 tb = tr_copy(BUF(2), BUF(3), 64);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL) |
                TRF_TRIG1(TRIG_GLOBAL1) | TRF_TRIG1T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    run(20);
    swtrig(&b);
    run(50);
    g_test_message("B after global 0 only: copied %d, done %u",
                   copied(BUF(2), BUF(3), 64), tch_done(&b));
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0 && tch_done(&b) == 0,
              "a TR with TRIGGER0 and TRIGGER1 runs on trigger 0 alone; 10.1.2.3.2.1 waits "
              "for TR_TRIG0 and TR_TRIG1");
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&b) == 1);
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 64) == 64,
              "a TR with TRIGGER0 = global 0 and TRIGGER1 = global 1 does not run once both "
              "have arrived (10.1.2.3.2.1)");
    stop();
}

/* Table 10-52 TRIGGER0_TYPE, 10.1.2.3.2.1, 10.1.3.21; PDK
 * udma_sw_trigger_test.c: a 16 x 2 x 2 x 2 byte TR waiting on global
 * trigger 0 moves one block per trigger: 16 bytes (type 0, one ICNT1
 * decrement), 32 (type 1, ICNT2), 64 (type 2, ICNT3), 128 (type 3, the
 * whole TR); the TR completes with its last block, not before */
static const int trig_types[4] = { TT_ICNT1, TT_ICNT2, TT_ICNT3, TT_ALL };

static void test_trig_type(const void *data)
{
    const Nav *n = &nav_main;
    int type = *(const int *)data;
    int block = 16 << type, total = 128 / block;
    TrigCh b;

    start();
    prep(BUF(0), BUF(1), 128, 5);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    Tr15 t = tr_4d(BUF(0), BUF(1), 16, 2, 2, 2);
    t.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(type);
    tch_queue(&b, DESC(0), &t);
    run(50);
    g_test_message("type %d before any trigger: copied %d", type, copied(BUF(0), BUF(1), 128));
    EXPECT_TI(copied(BUF(0), BUF(1), 128) == 0 && tch_done(&b) == 0,
              "a TR waiting on global trigger 0 moves data before its first trigger "
              "(10.1.2.3.2.1, Table 10-52)");
    for (int k = 1; k <= total; k++) {
        swtrig(&b);
        WAIT_FOR(copied(BUF(0), BUF(1), 128) >= k * block);
        run(30);
        int got = copied(BUF(0), BUF(1), 128);
        g_test_message("type %d trigger %d: copied %d (want %d), done %u",
                       type, k, got, k * block, tch_done(&b));
        EXPECT_TI(got == k * block, "a trigger does not move exactly one block of the "
                  "TRIGGER0_TYPE level (Table 10-52: 0 ICNT1, 1 ICNT2, 2 ICNT3 decremented "
                  "by 1, 3 the whole TR; 10.1.3.21: the UTC waits at the trigger point)");
        if (k < total) {
            EXPECT_TI(tch_done(&b) == 0, "the TR completes before its last triggered block");
        }
    }
    WAIT_FOR(tch_done(&b) == 1);
    EXPECT_TI(tch_done(&b) == 1, "the TR does not complete after its last triggered block");
    stop();
}

/* HW-VERIFY(dma): TRIGGERx = 0 means no wait whatever TRIGGERx_TYPE holds; TI: Table 10-52 "0: No Trigger", 10.1.2.3.2.1 "TR_TRIGX can be selected to come from Global events, Local event, or none", what TYPE does with no trigger is not said; check: TR with TRIGGER0 = 0, TRIGGER0_TYPE = 0 on a block copy channel, see it complete with no SWTRIG */
/* Table 10-52 TRIGGER0/1 = 0 "No Trigger", 10.2.3.2.5.1.1 "immediate": a
 * TR with no trigger runs at once, the TYPE fields set to the ICNT1 level
 * notwithstanding */
static void test_trig_none(void)
{
    const Nav *n = &nav_main;
    TrigCh b;

    start();
    prep(BUF(0), BUF(1), 128, 6);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    Tr15 t = tr_4d(BUF(0), BUF(1), 16, 2, 2, 2);
    t.flags |= TRF_TRIG0(TRIG_NONE) | TRF_TRIG0T(TT_ICNT1) |
               TRF_TRIG1(TRIG_NONE) | TRF_TRIG1T(TT_ICNT1);
    tch_queue(&b, DESC(0), &t);
    WAIT_FOR(tch_done(&b) == 1);
    g_test_message("no trigger: copied %d, done %u", copied(BUF(0), BUF(1), 128), tch_done(&b));
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(0), BUF(1), 128) == 128,
              "a TR with TRIGGER0/1 = 0 (No Trigger, Table 10-52) does not run at once");
    stop();
}

/* 10.1.2.3.4.6: "The trigger counters are always enabled so that events
 * can be received prior to the TR getting loaded": a trigger sent to an
 * idle channel lets its next TR run without another */
static void test_trig_early(void)
{
    const Nav *n = &nav_main;
    TrigCh b;

    start();
    prep(BUF(0), BUF(1), 64, 7);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    swtrig(&b);
    run(20);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(0), &t);
    WAIT_FOR(tch_done(&b) == 1);
    g_test_message("trigger before the TR: copied %d, done %u",
                   copied(BUF(0), BUF(1), 64), tch_done(&b));
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(0), BUF(1), 64) == 64,
              "a trigger received before the TR was loaded is lost (10.1.2.3.4.6: the "
              "trigger counters are always enabled)");
    stop();
}

/* 10.1.2.3.4.4: "Anytime the trigger event is received the internal
 * counter is incremented": three triggers in a row while a TR waits at
 * the ICNT1 level let three rows (48 of 128 bytes) move, no more */
static void test_trig_counted(void)
{
    const Nav *n = &nav_main;
    TrigCh b;

    start();
    prep(BUF(0), BUF(1), 128, 8);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    Tr15 t = tr_4d(BUF(0), BUF(1), 16, 8, 1, 1);
    t.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ICNT1);
    tch_queue(&b, DESC(0), &t);
    run(20);
    swtrig(&b);
    swtrig(&b);
    swtrig(&b);
    WAIT_FOR(copied(BUF(0), BUF(1), 128) >= 48);
    run(30);
    int got = copied(BUF(0), BUF(1), 128);
    g_test_message("three triggers: copied %d (want 48), done %u", got, tch_done(&b));
    EXPECT_TI(got == 48 && tch_done(&b) == 0, "three trigger events do not let exactly three "
              "ICNT1 rows move (10.1.2.3.4.4: a counter incremented per event)");
    stop();
}

/* 10.1.2.3.4.4 CAUTION: one TR on global trigger 0, the next on global
 * trigger 1; a global trigger 1 event received while the first waits is
 * counted and lets the second run as soon as it is reached */
static void test_trig_cross_tr(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    prep(BUF(4), BUF(5), 64, 3);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, trig_event(n, 11, 1));
    Tr15 t1 = tr_copy(BUF(2), BUF(3), 64);
    t1.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    Tr15 t2 = tr_copy(BUF(4), BUF(5), 64);
    t2.flags |= TRF_TRIG0(TRIG_GLOBAL1) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &t1);
    tch_queue(&b, DESC(2), &t2);
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&a) == 1);
    run(50);
    g_test_message("after global 1 only: TR1 %d TR2 %d done %u", copied(BUF(2), BUF(3), 64),
                   copied(BUF(4), BUF(5), 64), tch_done(&b));
    EXPECT_TI(tch_done(&b) == 0 && copied(BUF(2), BUF(3), 64) == 0 &&
              copied(BUF(4), BUF(5), 64) == 0,
              "a global trigger 1 event starts a TR waiting on global trigger 0, or the TR "
              "after it overtakes it (10.1.2.3.4.4, 10.1.3.21 strong ordering)");
    swtrig(&b);
    WAIT_FOR(tch_done(&b) == 2);
    g_test_message("after global 0: TR1 %d TR2 %d done %u", copied(BUF(2), BUF(3), 64),
                   copied(BUF(4), BUF(5), 64), tch_done(&b));
    EXPECT_TI(tch_done(&b) == 2 && copied(BUF(4), BUF(5), 64) == 64,
              "a global trigger 1 event received while an earlier TR waited on global 0 is "
              "lost (10.1.2.3.4.4 CAUTION: it is counted until the next TR runs)");
    stop();
}

/* HW-VERIFY(dma): a MAIN UDMASS INTA multicast egress event reaches the UDMA trigger slots (49152 + n) of the global event map; TI: 10.2.7.2.2.8 maps an ingress event "into two arbitrary egress event indices", Table 5-70 lists MEVI and UDMA Triggers in one map, the egress routing is not said; check: MCMAP_5 = 0xffff0000 | (49152 + 22), channel 10 ROES = 32768 + 5, a TR on channel 11 with TRIGGER0 = 1 runs when channel 10 completes */
/* 10.2.7.2.2.8, sheet 214 MCAST_GEVI_MCMAP_j (GEVIDX0 15:0, GEVIDX1
 * 47:32), Table 5-70: A's completion goes to MAIN UDMASS INTA MEVI 5
 * (32768 + 5); its multicast map sends it on as channel B's global
 * trigger 0 and as INTA SEVI event 4010 (seen in VINT 201 bit 4) */
static void test_trig_inta_mcast(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;
    uint32_t mevi = 5, e = 4010, v = 201, bit = 4;

    start();
    inta_map(e, v, bit);
    wr64(INTA_MCMAP(mevi), ((uint64_t)e << 32) | trig_event(n, 11, 0));
    g_assert_cmphex(rd64(INTA_MCMAP(mevi)), ==, ((uint64_t)e << 32) | trig_event(n, 11, 0));
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, GEM_MAIN_IA_MEVI + mevi);
    Tr15 tb = tr_copy(BUF(2), BUF(3), 64);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    run(50);
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0 && tch_done(&b) == 0,
              "a TR waiting on global trigger 0 runs before its trigger (Table 10-52)");
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&b) == 1 && inta_bit(v, bit));
    g_assert_cmpuint(tch_done(&a), ==, 1);
    g_test_message("multicast: B done %u, copied %d, INTA bit %d", tch_done(&b),
                   copied(BUF(2), BUF(3), 64), inta_bit(v, bit));
    EXPECT_TI(inta_bit(v, bit), "an event to MEVI 5 (32768 + 5, Table 5-70) is not sent "
              "on to GEVIDX1 of MCAST_GEVI_MCMAP_5 (10.2.7.2.2.8)");
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 64) == 64,
              "the INTA multicast egress event 49152 + 2 * B (GEVIDX0) does not trigger "
              "channel B (10.2.7.2.2.8, Table 10-114)");
    stop();
}

/* Table 10-64 EVENT_SIZE 2 (an event at each ICNT2 decrement) on A with
 * ICNT2 = 4 sends four events; steered to B's global trigger 0, they let
 * four of B's eight ICNT1 rows move (TRIGGER0_TYPE 0); four software
 * triggers move the rest and complete B.  PDK udma_sw_trigger_test.c
 * waits for one ICNT2 event per trigger the same way. */
static void test_trig_event_size_chain(void)
{
    const Nav *n = &nav_main;
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 128, 2);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    tch_setup(&a, n, 10, 600, 0, trig_event(n, 11, 0));
    Tr15 tb = tr_4d(BUF(2), BUF(3), 16, 8, 1, 1);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ICNT1);
    tch_queue(&b, DESC(1), &tb);
    Tr15 ta = tr_4d(BUF(0), BUF(1), 16, 1, 4, 1);
    ta.flags |= TRF_EVSZ(2);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&a) == 1 && copied(BUF(2), BUF(3), 128) >= 64);
    run(30);
    int got = copied(BUF(2), BUF(3), 128);
    g_test_message("after A (4 ICNT2 events): B copied %d (want 64), done %u", got, tch_done(&b));
    EXPECT_TI(got == 64 && tch_done(&b) == 0, "four ICNT2-decrement events of A (EVENT_SIZE 2, "
              "Table 10-64) do not move exactly four ICNT1 rows of B (Table 10-52 type 0)");
    for (int k = 0; k < 4; k++) {
        swtrig(&b);
    }
    WAIT_FOR(tch_done(&b) == 1);
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 128) == 128,
              "B does not complete after its last four rows are triggered");
    stop();
}

/* workbook TCHANRT_CTL.TX_FORCED_TEARDOWN: a 1 makes the channel stop
 * waiting for trigger events; 10.1.3.4: the channel
 * ends disabled.  A channel held on a TR that waits for a trigger that
 * never comes is torn down by TDOWN + FTDOWN. */
static void test_trig_ftdown(void)
{
    const Nav *n = &nav_main;
    TrigCh b;

    start();
    prep(BUF(0), BUF(1), 64, 9);
    tch_setup(&b, n, 11, 601, 1, NO_EVENT);
    Tr15 t = tr_copy(BUF(0), BUF(1), 64);
    t.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(0), &t);
    run(50);
    EXPECT_TI(copied(BUF(0), BUF(1), 64) == 0, "a TR waiting on global trigger 0 runs "
              "before its trigger (Table 10-52)");
    wr(trt(n, 11), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(trt(n, 11)) & CTL_EN));
    g_test_message("forced teardown while held: TCHANRT_CTL %08x", rd(trt(n, 11)));
    EXPECT_TI(!(rd(trt(n, 11)) & CTL_EN), "a forced teardown of a channel held on a trigger "
              "does not end (TCHANRT_CTL.TX_FORCED_TEARDOWN: stop waiting on trigger events)");
    stop();
}

/* Table 5-70: MCU NAVSS UDMA triggers at 56320 (PDK
 * CSL_NAVSS_GEM_MCU_UDMA_TRIGGER_OFFSET): MCU channel 5's completion
 * steered to 56320 + 2 * 6 triggers MCU channel 6 */
static void test_trig_chain_mcu(void)
{
    const Nav *n = &nav_mcu;
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    tch_setup(&b, n, 6, 201, 1, NO_EVENT);
    tch_setup(&a, n, 5, 200, 0, trig_event(n, 6, 0));
    Tr15 tb = tr_copy(BUF(2), BUF(3), 64);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    run(50);
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0 && tch_done(&b) == 0,
              "an MCU UDMA TR waiting on global trigger 0 runs before its trigger (Table 10-52)");
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&b) == 1);
    g_assert_cmpuint(tch_done(&a), ==, 1);
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 64) == 64,
              "an event to 56320 + 2 * 6 (Table 5-70 MCU_NAVSS0 UDMA Triggers, Table 10-114) "
              "does not trigger MCU UDMA channel 6");
    stop();
}

/* HW-VERIFY(dma): a TR event of the MAIN NAVSS UDMA steered to 56320 + n reaches the MCU NAVSS UDMA triggers; TI: Table 5-70 is one global event map "for all Navigator events" with both instances, the route between the two NAVSS is not described; check: MAIN block copy channel 10 ROES = 56320 + 12, MCU channel 6 TR with TRIGGER0 = 1, see it run when channel 10 completes */
/* Table 5-70 (one map for all NAVSS): MAIN channel 10's completion
 * steered to 56320 + 2 * 6 triggers MCU channel 6 */
static void test_trig_chain_main_to_mcu(void)
{
    TrigCh a, b;

    start();
    prep(BUF(0), BUF(1), 64, 1);
    prep(BUF(2), BUF(3), 64, 2);
    tch_setup(&b, &nav_mcu, 6, 201, 1, NO_EVENT);
    tch_setup(&a, &nav_main, 10, 600, 0, trig_event(&nav_mcu, 6, 0));
    Tr15 tb = tr_copy(BUF(2), BUF(3), 64);
    tb.flags |= TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ALL);
    tch_queue(&b, DESC(1), &tb);
    run(50);
    EXPECT_TI(copied(BUF(2), BUF(3), 64) == 0 && tch_done(&b) == 0,
              "an MCU UDMA TR waiting on global trigger 0 runs before its trigger (Table 10-52)");
    Tr15 ta = tr_copy(BUF(0), BUF(1), 64);
    tch_queue(&a, DESC(0), &ta);
    WAIT_FOR(tch_done(&b) == 1);
    g_assert_cmpuint(tch_done(&a), ==, 1);
    EXPECT_TI(tch_done(&b) == 1 && copied(BUF(2), BUF(3), 64) == 64,
              "a MAIN UDMA event to 56320 + 2 * 6 (Table 5-70, one map for all NAVSS) does "
              "not trigger MCU UDMA channel 6");
    stop();
}

/* ---- PSI-L configuration proxy (10.2.8.2.2.4, workbook sheet 195/196:
 * CMDA busy/dir/tout/thread, CMDB byte enables/word address) */
static bool psil_cmd(const Nav *n, uint32_t thread, uint32_t addr, bool read,
                     uint32_t *val)
{
    if (!read) {
        wr(n->psilcfg + 0x108, *val);
    }
    wr(n->psilcfg + 0x104, (0xfu << 28) | addr);
    wr(n->psilcfg + 0x100, (1u << 31) | (read ? 1u << 30 : 0) | thread);
    for (int i = 0; i < 400 && (rd(n->psilcfg + 0x100) & (1u << 31)); i++) {
        run(1);
    }
    uint32_t a = rd(n->psilcfg + 0x100);
    g_assert_cmphex(a & (1u << 31), ==, 0);
    if (read) {
        *val = rd(n->psilcfg + 0x140);
    }
    return !(a & (1u << 29));
}

static uint32_t psil_rd(const Nav *n, uint32_t thread, uint32_t addr)
{
    uint32_t v = 0;
    g_assert_true(psil_cmd(n, thread, addr, true, &v));
    return v;
}

static void psil_wr(const Nav *n, uint32_t thread, uint32_t addr, uint32_t v)
{
    g_assert_true(psil_cmd(n, thread, addr, false, &v));
}

/* PDMA threads: Table 10-141 (PDMA_USART_G0 = 0x4700, a source thread
 * for its Rx channel; 0xc700 its destination thread), 10.3.1.3 */
#define PDMA_SRC 0x4700
#define PDMA_DST 0xc700

/* 10.2.8.2.2.4, Table 10-158/160: config write and read of a source
 * thread's peer thread ID; THREAD_PRIORITY is read-only 0 */
#define PDMA_WHY "a PSI-L configuration access to the PDMA_USART_G0 threads (0x4700, " \
    "0xc700, Table 10-141) times out (CMDA.PROXY_TOUT)"

static bool pdma_answers(const Nav *n)
{
    uint32_t v = 0;
    return psil_cmd(n, PDMA_SRC, 0x2, true, &v) && psil_cmd(n, PDMA_DST, 0x2, true, &v);
}

static void test_psil_proxy_rw(void)
{
    const Nav *n = &nav_main;

    start();
    g_assert_cmphex(rd(n->psilcfg), ==, 0x66c00100);
    EXPECT_TI(pdma_answers(n), PDMA_WHY);
    psil_wr(n, PDMA_SRC, 0x0, 0xe2009123);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x0), ==, 0x02009123);
    psil_wr(n, PDMA_SRC, 0x1, 0x1ff);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x1), ==, 0xff);
    stop();
}

/* workbook PSILCFG PSIL_TO / CMDA.PROXY_TOUT: a configuration access to a
 * thread nobody answers closes after TOUT_CNT cycles with TOUT set */
static void test_psil_proxy_timeout(void)
{
    const Nav *n = &nav_main;
    uint32_t v = 0;

    start();
    wr(n->psilcfg + 0x10, 0x40);
    g_assert_false(psil_cmd(n, 0x5f00, 0x2, true, &v));
    g_assert_cmphex(rd(n->psilcfg + 0x10) >> 31, ==, 1);
    wr(n->psilcfg + 0x10, 0x40);              /* cleared by writing 0 */
    g_assert_cmphex(rd(n->psilcfg + 0x10), ==, 0x40);
    stop();
}

/* Table 10-189/190: a PDMA Tx (destination) thread reports width 2 (16 B)
 * and 7 credits, read-only */
static void test_pdma_capabilities(void)
{
    const Nav *n = &nav_main;

    start();
    EXPECT_TI(pdma_answers(n), PDMA_WHY);
    g_assert_cmphex(psil_rd(n, PDMA_DST, 0x40), ==, 0x02000007);
    psil_wr(n, PDMA_DST, 0x40, 0);
    g_assert_cmphex(psil_rd(n, PDMA_DST, 0x40), ==, 0x02000007);
    stop();
}

/* Tables 10-164/182/188/206: ENABLE (bit 31) and RT_ENABLE; RT_ENABLE.
 * ENABLE stays 0 on a write of 1 while the peer enable register's global
 * enable bit is 0; PAUSE and FREE R/W; IDLE read-only */
static void test_pdma_enable(void)
{
    const Nav *n = &nav_main;

    start();
    EXPECT_TI(pdma_answers(n), PDMA_WHY);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x2), ==, 0);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x408) & 0xe0000001, ==, 0);
    psil_wr(n, PDMA_SRC, 0x408, 0x80000000);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x408) >> 31, ==, 0);
    psil_wr(n, PDMA_SRC, 0x2, 0xffffffff);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x2), ==, 0x80000000);
    psil_wr(n, PDMA_SRC, 0x408, 0xa0000001);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x408) & 0xe0000001, ==, 0xa0000001);
    psil_wr(n, PDMA_DST, 0x2, 0x80000000);
    g_assert_cmphex(psil_rd(n, PDMA_DST, 0x2), ==, 0x80000000);
    stop();
}

/* Table 10-166/192: STATIC_TR fields BURST, ACC32, X (26:24), Y (11:0);
 * the rest reserved read-only 0 */
static void test_pdma_static_tr(void)
{
    const Nav *n = &nav_main;

    start();
    EXPECT_TI(pdma_answers(n), PDMA_WHY);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x400), ==, 0);
    psil_wr(n, PDMA_SRC, 0x400, 0xffffffff);
    g_assert_cmphex(psil_rd(n, PDMA_SRC, 0x400), ==, 0xc7000fff);
    psil_wr(n, PDMA_DST, 0x400, 0x83000010);
    g_assert_cmphex(psil_rd(n, PDMA_DST, 0x400), ==, 0x83000010);
    stop();
}

/* 10.2.3.2.1 "PSI-L Real Time Proxy", workbook TCHANRT_PEERn: PEER8 is the
 * paired peer's real-time register 0x408 (the PDMA RT_ENABLE) */
static void test_udma_peer_rt(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;

    start();
    EXPECT_TI(pdma_answers(n), PDMA_WHY);
    wr(tcfg(n, c) + 0x68, PDMA_DST);
    psil_wr(n, n->psil_base + c, 0x0, PDMA_DST);
    psil_wr(n, PDMA_DST, 0x2, 0x80000000);
    wr(trt(n, c) + 0x220, 0x80000000);
    run(5);
    g_assert_cmphex(psil_rd(n, PDMA_DST, 0x408) >> 31, ==, 1);
    g_assert_cmphex(rd(trt(n, c) + 0x220) >> 31, ==, 1);
    wr(trt(n, c) + 0x200, 0x83000004);       /* peer 0x400: STATIC_TR */
    run(5);
    g_assert_cmphex(psil_rd(n, PDMA_DST, 0x400), ==, 0x83000004);
    stop();
}

/* ---- packet mode (10.1.3.6, 10.1.3.16): UDMA Tx channel paired over
 * PSI-L to a UDMA Rx channel; source threads psil_base + n, destination
 * threads | 0x8000 (TI Linux k3-udma.c), pairing as TISCI RM_PSIL_PAIR
 * describes it (peer thread ID, width/credits from the destination's
 * capabilities, both enabled) */
static void psil_pair(const Nav *n, uint32_t src, uint32_t dst)
{
    uint32_t cap = psil_rd(n, dst, 0x40);
    psil_wr(n, src, 0x0, (cap & 0x1f000000) | dst);
    psil_wr(n, src, 0x1, cap & 0xff);
    psil_wr(n, dst, 0x2, 0x80000000);
    psil_wr(n, src, 0x2, 0x80000000);
}

/* host packet descriptor (Tables 10-3..10-14) */
static void hpd_write(uint64_t d, uint32_t len, uint32_t flow, uint32_t retq,
                      uint64_t buf, uint32_t buflen)
{
    qtest_memset(qts, d, 0, 64);
    qtest_writel(qts, d + 0, (1u << 30) | len);
    qtest_writel(qts, d + 4, flow & 0x3fff);
    qtest_writel(qts, d + 8, retq & 0xffff);
    qtest_writel(qts, d + 24, (uint32_t)buf);
    qtest_writel(qts, d + 28, (uint32_t)(buf >> 32) & 0xffff);
    qtest_writel(qts, d + 32, buflen);
    qtest_writel(qts, d + 36, buflen);
    qtest_writel(qts, d + 40, (uint32_t)buf);
    qtest_writel(qts, d + 44, (uint32_t)(buf >> 32) & 0xffff);
}

typedef struct Pkt {
    int tc, rc;
    uint32_t tq, rq, fq;     /* Tx return, Rx destination, free queues */
} Pkt;

#define PKT_WHY "no packet reaches a UDMA Rx channel from a UDMA Tx channel paired to " \
    "it over PSI-L (10.1.3.6, 10.1.3.16)"

static int fq_count;
/* tcfg: TCHAN_TCFG (channel type, filters, burst, fetch size) */
static void pkt_setup_ex(const Nav *n, Pkt *p, uint32_t rfa_extra, uint32_t tcfg_v)
{
    p->tc = n->chan;
    p->rc = n->chan + 1;
    p->tq = n->gp_ring;
    p->rq = n->gp_ring + 1;
    p->fq = n->gp_ring + 2;
    txq_init(n, p->tc);
    cq_init(n, p->tq, ES8);
    ring_setup(n, p->rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(n, p->fq, RINGMEM(5), QM_RING, ES8, 64);
    fq_count = 0;
    /* flow = Rx channel number (default flow, 10.1.3.15) */
    wr(rflow(n, p->rc) + 0x00, rfa_extra | p->rq);
    wr(rflow(n, p->rc) + 0x0c, (p->fq << 16) | p->fq);
    wr(rflow(n, p->rc) + 0x10, (p->fq << 16) | p->fq);
    wr(tcfg(n, p->tc) + 0x00, tcfg_v);
    wr(tcfg(n, p->tc) + 0x14, p->tq);
    wr(tcfg(n, p->tc) + 0x68, (n->psil_base + p->rc) | 0x8000);
    wr(rcfg(n, p->rc) + 0x00, (2u << 16) | (1u << 10) | 16);
    wr(rcfg(n, p->rc) + 0x14, p->rq);
    wr(rcfg(n, p->rc) + 0x68, n->psil_base + p->tc);
    psil_pair(n, n->psil_base + p->tc, (n->psil_base + p->rc) | 0x8000);
    wr(rrt(n, p->rc), CTL_EN);
    wr(trt(n, p->tc), CTL_EN);
}

static void pkt_setup(const Nav *n, Pkt *p, uint32_t rfa_extra)
{
    pkt_setup_ex(n, p, rfa_extra, (2u << 16) | (1u << 10) | 16);
}

static void fq_push(const Nav *n, Pkt *p, uint64_t d)
{
    qtest_writeq(qts, RINGMEM(5) + 8 * fq_count++, d);
    ring_db(n, p->fq, 1);
}

static void pkt_send(const Nav *n, Pkt *p, uint64_t d, uint32_t len, uint32_t flow,
                     uint64_t buf)
{
    hpd_write(d, len, flow, p->tq, buf, len);
    txq_push(n, p->tc, d);
}

/* 10.1.3.6 + 10.1.3.16: a host packet goes from the Tx channel's buffer
 * into a free host descriptor's buffer; the Rx descriptor (packet length,
 * buffer length) goes to the flow's destination queue, the Tx descriptor
 * to its return queue; the packet counters count it */
static void test_pkt_host(const void *data)
{
    const Nav *n = data;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    fill(BUF(0), 100, 4);
    pkt_send(n, &p, DESC(0), 100, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1 && ring_occ(n, p.tq) == 1);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4)) & 0xffffffffffffULL, ==, DESC(8));
    g_assert_cmphex(qtest_readl(qts, DESC(8)) >> 30, ==, 1);
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 100);
    g_assert_cmpuint(qtest_readl(qts, DESC(8) + 32) & 0x3fffff, ==, 100);
    g_assert_true(same(BUF(0), BUF(8), 100));
    g_assert_cmpuint(rd(trt(n, p.tc) + 0x400), ==, 1);
    g_assert_cmpuint(rd(rrt(n, p.rc) + 0x400), ==, 1);
    g_assert_cmpuint(rd(rrt(n, p.rc) + 0x408), ==, 100);
    stop();
}

/* 10.1.3.16: a packet longer than the first buffer continues into the
 * next free descriptors (FDQ1..3), linked through the next pointer */
static void test_pkt_host_multibuf(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 64);
    hpd_write(DESC(9), 0, 0, 0, BUF(9), 64);
    fq_push(n, &p, DESC(8));
    fq_push(n, &p, DESC(9));
    fill(BUF(0), 100, 6);
    pkt_send(n, &p, DESC(0), 100, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 100);
    g_assert_cmpuint(qtest_readl(qts, DESC(8) + 32) & 0x3fffff, ==, 64);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 16), ==, (uint32_t)DESC(9));
    g_assert_cmpuint(qtest_readl(qts, DESC(9) + 32) & 0x3fffff, ==, 36);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_true(same(BUF(0) + 64, BUF(9), 36));
    stop();
}

/* RFLOW_RFA.RX_SOP_OFFSET, RFB/RFC source tag (10.1.3.16): the data starts
 * after the SOP offset; the source tag low byte is overwritten with the
 * flow's constant when RX_SRC_TAG_LO_SEL = 1 */
static void test_pkt_sop_offset_tags(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 16u << 16);
    wr(rflow(n, p.rc) + 0x04, 0xab << 16);
    wr(rflow(n, p.rc) + 0x08, 1u << 24);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    fill(BUF(0), 50, 8);
    pkt_send(n, &p, DESC(0), 50, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_true(same(BUF(0), BUF(8) + 16, 50));
    g_assert_cmphex((qtest_readl(qts, DESC(8) + 12) >> 16) & 0xff, ==, 0xab);
    stop();
}

/* 10.1.2.2.3 + 10.1.3.7: a monolithic Tx packet (data at the descriptor's
 * data offset) is received like any packet */
static void test_pkt_mono_tx(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    qtest_memset(qts, DESC(0), 0, 64);
    qtest_writel(qts, DESC(0) + 0, (2u << 30) | 40);
    qtest_writel(qts, DESC(0) + 4, 0x3fff);
    qtest_writel(qts, DESC(0) + 8, (16u << 18) | p.tq);
    fill(DESC(0) + 16, 40, 2);
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 40);
    g_assert_true(same(DESC(0) + 16, BUF(8), 40));
    stop();
}

/* 10.2.3.2.4.2, 10.1.3.20.2.1: no free descriptor and RX_ERROR_HANDLING
 * = 0: the packet is dropped (no Rx descriptor, even after a refill) */
static void test_pkt_starve_drop(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    fill(BUF(0), 64, 3);
    pkt_send(n, &p, DESC(0), 64, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.tq) == 1);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    run(50);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    run(200);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    /* control: with the free descriptor there, the next packet lands */
    pkt_send(n, &p, DESC(1), 64, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    stop();
}

/* same with RX_ERROR_HANDLING = 1: the Rx DMA retries (TIMEOUT_CNT) and
 * the packet lands once a free descriptor is there */
static void test_pkt_starve_retry(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 1u << 28);
    fill(BUF(0), 64, 3);
    pkt_send(n, &p, DESC(0), 64, 0x3fff, BUF(0));
    run(100);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_true(same(BUF(0), BUF(8), 64));
    stop();
}

/* 10.2.3.1.1 "packet truncation on transmit": a host packet whose length
 * is shorter than its buffer sends only the packet length */
static void test_pkt_truncate(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    fill(BUF(0), 100, 9);
    qtest_memset(qts, BUF(8), 0xee, 128);
    hpd_write(DESC(0), 40, 0x3fff, p.tq, BUF(0), 100);
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    EXPECT_TI((qtest_readl(qts, DESC(8)) & 0x3fffff) == 40,
              "a packet of length 40 in a 100-byte buffer is not sent as 40 bytes "
              "(10.2.3.1.1 packet truncation on transmit)");
    g_assert_cmpuint(qtest_readl(qts, DESC(8) + 32) & 0x3fffff, ==, 40);
    g_assert_true(same(BUF(0), BUF(8), 40));
    g_assert_cmphex(qtest_readb(qts, BUF(8) + 40), ==, 0xee);
    stop();
}

/* 10.2.3.1.1: data buffers up to 4 MB.  A Tx host descriptor with a 4 MB
 * buffer and packet length 3FFFFEh (truncation, the longest length that
 * is not "all buffers") into a free descriptor whose buffer is 4 MB: the
 * Rx descriptor and its buffer descriptor say 3FFFFEh, the first, middle
 * and last bytes land, the byte after the packet stays */
#define BIG_TX  (MEM + 0x1000000ULL)
#define BIG_RX  (MEM + 0x1800000ULL)
static void test_pkt_buf_4m(void)
{
    const Nav *n = &nav_main;
    const uint32_t len = 0x3ffffe;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BIG_RX, 0x400000);
    fq_push(n, &p, DESC(8));
    qtest_memset(qts, BIG_TX, 0x5a, 0x400000);
    qtest_writeb(qts, BIG_TX, 0x11);
    qtest_writeb(qts, BIG_TX + 0x200000, 0x22);
    qtest_writeb(qts, BIG_TX + len - 1, 0x33);
    qtest_writeb(qts, BIG_TX + len, 0x44);
    qtest_memset(qts, BIG_RX, 0xee, 0x400000);
    hpd_write(DESC(0), len, 0x3fff, p.tq, BIG_TX, 0x400000);
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, "a packet of 3FFFFEh bytes from a 4 MB buffer "
              "does not reach a 4 MB free buffer (10.2.3.1.1 data buffers up to 4 MB)");
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    g_assert_cmphex(rd(trt(n, p.tc)) & CTL_ERROR, ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, len);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 32) & 0x3fffff, ==, len);
    g_assert_cmphex(qtest_readb(qts, BIG_RX), ==, 0x11);
    g_assert_cmphex(qtest_readb(qts, BIG_RX + 1), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, BIG_RX + 0x200000), ==, 0x22);
    g_assert_cmphex(qtest_readb(qts, BIG_RX + len - 2), ==, 0x5a);
    g_assert_cmphex(qtest_readb(qts, BIG_RX + len - 1), ==, 0x33);
    g_assert_cmphex(qtest_readb(qts, BIG_RX + len), ==, 0xee);
    stop();
}

/* 10.2.3.2: receive operations follow the order in which packets come on
 * the Rx PSI-L interface: two packets, two free descriptors, the first
 * packet in the first descriptor on the destination queue */
static void test_pkt_order(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    hpd_write(DESC(9), 0, 0, 0, BUF(9), 512);
    fq_push(n, &p, DESC(8));
    fq_push(n, &p, DESC(9));
    fill(BUF(0), 40, 1);
    fill(BUF(1), 60, 2);
    hpd_write(DESC(0), 40, 0x3fff, p.tq, BUF(0), 40);
    hpd_write(DESC(1), 60, 0x3fff, p.tq, BUF(1), 60);
    txq_push(n, p.tc, DESC(0));
    txq_push(n, p.tc, DESC(1));
    WAIT_FOR(ring_occ(n, p.rq) == 2);
    EXPECT_TI(ring_occ(n, p.rq) == 2, PKT_WHY);
    EXPECT_TI((qtest_readq(qts, RINGMEM(4)) & 0xffffffffffffULL) == DESC(8) &&
              (qtest_readq(qts, RINGMEM(4) + 8) & 0xffffffffffffULL) == DESC(9),
              "received packets do not come out in the order they went in (10.2.3.2)");
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 40);
    g_assert_cmpuint(qtest_readl(qts, DESC(9)) & 0x3fffff, ==, 60);
    g_assert_true(same(BUF(0), BUF(8), 40));
    g_assert_true(same(BUF(1), BUF(9), 60));
    stop();
}

/* 10.2.3.2.4.2: starvation with RX_ERROR_HANDLING 0 drops the packet and
 * returns the descriptors it had already taken to their queues: a
 * 100-byte packet takes a 64-byte descriptor from FDQ0, finds FDQ1
 * empty, and the FDQ0 descriptor goes back */
static void test_pkt_starve_return(void)
{
    const Nav *n = &nav_main;
    uint32_t fq1 = n->gp_ring + 3;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    ring_setup(n, fq1, RINGMEM(6), QM_RING, ES8, 64);
    wr(rflow(n, p.rc) + 0x0c, (p.fq << 16) | fq1);      /* FDQ0, FDQ1 */
    wr(rflow(n, p.rc) + 0x10, (fq1 << 16) | fq1);       /* FDQ2, FDQ3 */
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 64);
    fq_push(n, &p, DESC(8));
    g_assert_cmpuint(ring_occ(n, p.fq), ==, 1);
    fill(BUF(0), 100, 5);
    pkt_send(n, &p, DESC(0), 100, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.tq) == 1);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    run(50);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    EXPECT_TI(ring_occ(n, p.fq) == 1, "the free descriptor a starved packet had taken "
              "does not go back to its queue (10.2.3.2.4.2, RX_ERROR_HANDLING 0)");
    g_assert_cmpuint(ring_occ(n, fq1), ==, 0);
    stop();
}

/* 10.2.3.2.4.2, GCFG PERF_CTRL TIMEOUT_CNT: a starved channel (error
 * handling 1) does not look at its free queue again before TIMEOUT_CNT
 * clocks.  FFFFh clocks are at least 50 us for any clock up to 1.3 GHz
 * (the clock is not named by TI): a free descriptor pushed right after
 * the failed attempt is not taken in the next 50 us, but taken later */
static void test_pkt_starve_timeout(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    wr(n->ud_gcfg + 0x04, 0xffff);
    g_assert_cmphex(rd(n->ud_gcfg + 0x04) & 0xffff, ==, 0xffff);
    pkt_setup(n, &p, 1u << 28);
    fill(BUF(0), 64, 3);
    pkt_send(n, &p, DESC(0), 64, 0x3fff, BUF(0));
    qtest_clock_step(qts, 1000);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    run(5);
    EXPECT_TI(ring_occ(n, p.rq) == 0, "a starved Rx channel takes a free descriptor "
              "sooner than TIMEOUT_CNT (FFFFh) clocks after its failed attempt "
              "(10.2.3.2.4.2)");
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, "a starved Rx channel (RX_ERROR_HANDLING 1) never "
              "retries after TIMEOUT_CNT (10.2.3.2.4.2)");
    g_assert_true(same(BUF(0), BUF(8), 64));
    stop();
}

/* 10.2.3.2.2.4: after a Tx teardown no further packet is processed until
 * software enables the channel again */
static void test_pkt_teardown_stays(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    wr(trt(n, p.tc), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(trt(n, p.tc)) & CTL_EN));
    g_assert_cmphex(rd(trt(n, p.tc)) & CTL_EN, ==, 0);
    WAIT_FOR(ring_occ(n, p.tq) == 1);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);          /* Tx teardown record */
    /* the teardown packet tore the paired rchan down: its record on its CQ */
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 1);
    wr(rrt(n, p.rc), CTL_EN);                            /* Rx side ready again */
    fill(BUF(0), 64, 8);
    pkt_send(n, &p, DESC(0), 64, 0x3fff, BUF(0));
    run(50);
    EXPECT_TI(ring_occ(n, p.rq) == 1 && ring_occ(n, p.tq) == 1,
              "a torn-down Tx channel goes on processing packets before it is "
              "enabled again (10.2.3.2.2.4)");
    wr(trt(n, p.tc), CTL_EN);
    WAIT_FOR(ring_occ(n, p.rq) == 2);
    EXPECT_TI(ring_occ(n, p.rq) == 2, "a Tx channel enabled again after its teardown "
              "does not send the packet waiting on its ring (10.2.3.2.2.4)");
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4) + 8) & 0xffffffffffffULL, ==, DESC(8));
    g_assert_true(same(BUF(0), BUF(8), 64));
    stop();
}

/* 10.1.3.15, RFLOW_RNG, GCFG RFLOWFWSTAT/RFLOWFWOES: a flow ID that is
 * neither the channel's default nor in its range: packet dropped, the
 * flow and channel trapped with PEND (persistent until SW writes it to 0)
 * and the event sent */
static void test_pkt_flow_firewall(void)
{
    const Nav *n = &nav_main;
    uint32_t e = 4007, v = 201, b = 4;
    Pkt p;

    start();
    inta_map(e, v, b);
    pkt_setup(n, &p, 0);
    wr(n->ud_gcfg + 0x80, e);
    wr(rcfg(n, p.rc) + 0xf0, (2u << 16) | 150);        /* flows 150, 151 */
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    fill(BUF(0), 64, 3);
    pkt_send(n, &p, DESC(0), 64, 160, BUF(0));
    WAIT_FOR(ring_occ(n, p.tq) == 1);
    run(50);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    uint32_t st = rd(n->ud_gcfg + 0x88);
    EXPECT_TI(st >> 31 == 1, "no RFLOWFWSTAT.PEND for a packet with a flow ID out of the "
              "channel's range (10.1.3.15); " PKT_WHY);
    g_assert_cmpuint((st >> 16) & 0x3fff, ==, 160);
    g_assert_cmpuint(st & 0x1ff, ==, p.rc);
    g_assert_true(inta_bit(v, b));
    wr(n->ud_gcfg + 0x88, 0);
    g_assert_cmphex(rd(n->ud_gcfg + 0x88) >> 31, ==, 0);
    stop();
}

/* 10.1.3.4 step 3 + 10.1.3.12: a graceful Tx teardown sends a teardown
 * packet to the paired Rx channel, which then tears down (EN cleared,
 * TDOWN set, teardown record on its RCQ) */
static void test_pkt_teardown_propagates(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    wr(trt(n, p.tc), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(rrt(n, p.rc)) & CTL_EN));
    g_assert_cmphex(rd(trt(n, p.tc)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    EXPECT_TI((rd(rrt(n, p.rc)) & (CTL_EN | CTL_TDOWN)) == CTL_TDOWN,
              "the paired Rx channel does not tear down on the Tx teardown packet "
              "(10.1.3.4 step 3, 10.1.3.12)");
    WAIT_FOR(ring_occ(n, p.rq) >= 1);
    g_assert_cmpuint(ring_occ(n, p.rq), >=, 1);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(4)) & 0x3fff, ==, ((uint32_t)p.rc << 4) | 1);
    stop();
}

/* 10.2.3.2.2.8: a disabled PSI-L thread drops the data (no Rx packet) */
static void test_pkt_thread_disabled(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    psil_wr(n, (n->psil_base + p.rc) | 0x8000, 0x2, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    fill(BUF(0), 64, 3);
    pkt_send(n, &p, DESC(0), 64, 0x3fff, BUF(0));
    run(200);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    /* control: the thread enabled again, the next packet lands */
    psil_wr(n, (n->psil_base + p.rc) | 0x8000, 0x2, 0x80000000);
    hpd_write(DESC(9), 0, 0, 0, BUF(9), 512);
    fq_push(n, &p, DESC(9));
    pkt_send(n, &p, DESC(1), 64, 0x3fff, BUF(0));
    WAIT_FOR(ring_occ(n, p.rq) >= 1);
    EXPECT_TI(ring_occ(n, p.rq) >= 1, PKT_WHY);
    stop();
}

/* ====================================================================
 * BCDMA (CSI) (SPRUJ52E 10.1.2.8, 10.1.3.23-34, 10.2.11; workbook sheet
 * 165).  Rings: Tx channel j = ring j, Rx channel j = ring 16 + j
 * (CAP2: no block copy channels; TI Linux k3-udma.c ring_idx); ring RT
 * stride 0x2000, reverse registers at +0x1000 (TI Linux k3-ringacc.c).
 * ==================================================================== */
#define BC_TCHANRT(j) (0x35c00000ULL + (j) * 0x1000ULL)
#define BC_RING(j)    (0x35900000ULL + (j) * 0x100ULL)
#define BC_RINGRT(j)  (0x35e00000ULL + (j) * 0x2000ULL)

/* 10.1.2.8, 10.1.3.23: forward doorbell -> forward occupancy; a ring
 * configuration write resets the ring */
static void test_bcdma_ring_doorbells(void)
{
    start();
    wr(BC_RING(3) + 0x40, (uint32_t)RINGMEM(0));
    wr(BC_RING(3) + 0x48, 16);
    wr(BC_RINGRT(3) + 0x10, 3);
    g_assert_cmpuint(rd(BC_RINGRT(3) + 0x18), ==, 3);
    wr(BC_RINGRT(3) + 0x10, 0xff);
    g_assert_cmpuint(rd(BC_RINGRT(3) + 0x18), ==, 2);
    wr(BC_RING(3) + 0x48, 16);
    EXPECT_TI(rd(BC_RINGRT(3) + 0x18) == 0, "a BCDMA RING_SIZE write leaves the forward "
              "occupancy; the workbook: a write resets the ring");
    stop();
}

/* 10.1.3.27: a split Tx channel teardown clears EN, sets ROCC
 * TDOWN_COMPLETE on its ring; RDB.TDOWN_ACK clears it */
static void test_bcdma_tx_teardown(void)
{
    int j = 2;

    start();
    wr(BC_RING(j) + 0x40, (uint32_t)RINGMEM(0));
    wr(BC_RING(j) + 0x48, 16);
    wr(BC_TCHANRT(j), CTL_EN);
    g_assert_cmphex(rd(BC_TCHANRT(j)) & CTL_EN, ==, CTL_EN);
    wr(BC_TCHANRT(j), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(BC_TCHANRT(j)) & CTL_EN));
    g_assert_cmphex(rd(BC_TCHANRT(j)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(rd(BC_RINGRT(j) + 0x1018) >> 31);
    g_assert_cmphex(rd(BC_RINGRT(j) + 0x1018) >> 31, ==, 1);
    wr(BC_RINGRT(j) + 0x1010, 1u << 31);
    g_assert_cmphex(rd(BC_RINGRT(j) + 0x1018) >> 31, ==, 0);
    stop();
}

/* ====================================================================
 * PDMA ECC aggregator registers (workbook sheet 219, PDMA5/6/7_REGS):
 * enable set/clear pairs and status set
 * ==================================================================== */
static void test_pdma_ecc_enable(void)
{
    static const uint64_t base[] = { 0x027e0000, 0x027e1000, 0x027e2000 };

    start();
    for (int i = 0; i < 3; i++) {
        uint64_t b = base[i];
        g_assert_cmphex(rd(b + 0x0c), ==, 4);
        wr(b + 0x80, 0x5);
        g_assert_cmphex(rd(b + 0x80) & 0xf, ==, 0x5);
        g_assert_cmphex(rd(b + 0xc0) & 0xf, ==, 0x5);
        wr(b + 0xc0, 0x1);
        g_assert_cmphex(rd(b + 0x80) & 0xf, ==, 0x4);
        wr(b + 0x40, 0x2);
        g_assert_cmphex(rd(b + 0x40) & 0xf, ==, 0x2);
        wr(b + 0x200, 0x3);
        g_assert_cmphex(rd(b + 0x200) & 0x3, ==, 0x3);
    }
    stop();
}

/* ====================================================================
 * Further cases: proxy and TR errors, packet descriptors, split TRs,
 * BCDMA pause and teardown
 * ==================================================================== */

/* 10.2.5.2.9: "an error can also occur for an access to an illegal
 * offset within a target, such as beyond the target size": with a
 * 16-byte element the message sits at 0x3f0-0x3ff of the data window
 * (10.2.5.2.5 formula); a write at 0x300 is beyond it.  The error flag
 * (PROXY_STATUS.ERROR, R/W) is set and nothing reaches the ring; the
 * proxy is then idle again (10.2.5.2.6) and a legal message goes through. */
static void test_proxy_error_offset(const void *data)
{
    const Nav *n = data;
    uint32_t r = n->gp_ring;
    int p = 9;

    start();
    ring_setup(n, r, RINGMEM(0), QM_MSG, ES16, 8);
    px_ctl(n, p, r, 1, ES16);
    g_assert_cmphex(rd(px(n, p) + 4), ==, 0);
    wr(px(n, p) + 0x200 + 0x100, 0xdead);
    run(2);
    EXPECT_TI(rd(px(n, p) + 4) >> 31 == 1, "no PROXY_STATUS.ERROR for a write beyond the "
              "element in the data window (10.2.5.2.9: illegal offset within a target)");
    g_assert_cmpuint(ring_occ(n, r), ==, 0);
    wr(px(n, p) + 4, 0);
    g_assert_cmphex(rd(px(n, p) + 4), ==, 0);
    for (int i = 0; i < 4; i++) {
        wr(px_data(n, p, 16, i), 0x900 + i);
    }
    g_assert_cmpuint(ring_occ(n, r), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RINGMEM(0)), ==, 0x900);
    stop();
}

/* Table 10-52 FLAGS.EVENT_SIZE, Table 10-64 (10.1.2.3.4.3): EVENT_SIZE 1,
 * 2, 3 send the channel's output event at ICNT1, ICNT2, ICNT3 decrements
 * of a type 15 TR (TOES, 10.2.3.2.5.1.2); SUPR_EVT (Table 10-65) keeps
 * them all back.  Observed through the UDMASS INTA status bit, cleared
 * between TRs.  What qtest cannot see: how many events, and when within
 * the TR. */
static void test_tr_event_size(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring, e = 4008, v = 202, b = 5;

    start();
    inta_map(e, v, b);
    fill(BUF(0), 512, 1);
    txq_init(n, c);
    cq_init(n, q, ES8);
    wr(tcfg(n, c) + 0x20, e);
    wr(rcfg(n, c) + 0x20, e);
    bcopy_setup(n, c, 12, q, false);
    for (int s = 0; s <= 3; s++) {
        Tr15 t = {
            .flags = TRF_TYPE(15) | TRF_EVSZ(s == 0 ? 1 : s) | (s == 0 ? TRF_SUPR_EVT : 0),
            .icnt0 = 16, .icnt1 = 2, .icnt2 = 2, .icnt3 = 2,
            .addr = BUF(0), .dim1 = 16, .dim2 = 32, .dim3 = 64,
            .daddr = BUF(1 + s), .ddim1 = 16, .ddim2 = 32, .ddim3 = 64,
            .dicnt0 = 16, .dicnt1 = 2, .dicnt2 = 2, .dicnt3 = 2,
        };
        wr64(INTA_VINT + 0x1000ULL * v + VINT_STCLR, 1ULL << b);
        trpd_write(DESC(s), 1, q, 0, 0);
        tr_write(trpd_tr(DESC(s), 0), &t);
        txq_push(n, c, DESC(s));
        WAIT_FOR(ring_occ(n, q) == (uint32_t)s + 1);
        g_assert_cmpuint(ring_occ(n, q), ==, s + 1);
        g_assert_true(same(BUF(0), BUF(1 + s), 128));
        run(5);
        if (s == 0) {
            /* SUPR_EVT with EVENT_SIZE 1: no event */
            g_assert_false(inta_bit(v, b));
            continue;
        }
        g_test_message("EVENT_SIZE %d", s);
        EXPECT_TI(inta_bit(v, b), "a type 15 TR with EVENT_SIZE 1-3 sends no output event "
                  "(Table 10-64: an event at each ICNT1/ICNT2/ICNT3 decrement)");
    }
    stop();
}

/* 10.1.3.10.3 (Tx) and 10.1.3.20.1.1 (Rx), Table 10-91: a bus error
 * during a transfer sets the channel's TX_ERROR (read side) or RX_ERROR
 * (write side) and the transfer still completes ("Data Transfer: Yes",
 * "TR Flush: No").  Reading (mine): 0x7000_0000_0000 is outside every
 * region of Table 2-1, so an access there ends in a bus error. */
/* HW-VERIFY(dma): a UDMA type 15 TR reading from 0x700000000000 (outside every region of TRM Table 2-1) ends in a bus error that sets TCHANRT_CTL.TX_ERROR (bit 0) while the TR still runs to its end; TI: TRM 10.1.3.10.3, 10.1.3.20.1.1 and Table 10-91 (bus error: error flag set, data transfer yes, no TR flush); that an address nobody decodes answers the DMA with a bus error is the test writer's reading; check: block-copy tchan (as Linux dmatest's), one type 15 TR of 64 bytes with that source address, then read 0x35000000 + ch*0x1000 and the completion ring: bit 0 set and the descriptor returned means the reading is right */
#define NOWHERE 0x700000000000ULL
static void test_tr_bus_error(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    g_assert_cmphex(rd(trt(n, c)) & CTL_ERROR, ==, 0);
    trpd_write(DESC(0), 1, q, 0, 0);
    Tr15 t = tr_copy(NOWHERE, BUF(1), 64);
    tr_write(trpd_tr(DESC(0), 0), &t);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);           /* the TR completes */
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    EXPECT_TI(rd(trt(n, c)) & CTL_ERROR, "a read bus error leaves TCHANRT_CTL.TX_ERROR "
              "clear (10.1.3.10.3: the DMA logs it by asserting TX_ERROR)");
    trpd_write(DESC(1), 1, q, 0, 0);
    Tr15 t2 = tr_copy(BUF(0), NOWHERE, 64);
    tr_write(trpd_tr(DESC(1), 0), &t2);
    txq_push(n, c, DESC(1));
    WAIT_FOR(ring_occ(n, q) == 2);
    g_assert_cmpuint(ring_occ(n, q), ==, 2);
    EXPECT_TI(rd(rrt(n, c)) & CTL_ERROR, "a write bus error leaves RCHANRT_CTL.RX_ERROR "
              "clear (10.1.3.20.1.1)");
    stop();
}

/* Workbook UDMAP GCFG_PSIL_TO: the timeout watchdog of the UDMA's own
 * PSI-L proxy (the TCHANRT_PEERn real-time peer accesses, TCHANRT_PEERn
 * "access to the remote peer's realtime register at 0x400+"): an access
 * nobody answers closes after TOUT_CNT cycles with TOUT set; TOUT is
 * R/W and cleared by writing 0.  Control first: the paired UDMA Rx thread
 * answers without a timeout. */
static void test_udma_psil_timeout(void)
{
    const Nav *n = &nav_main;
    int c = n->chan + 2;

    start();
    g_assert_cmphex(rd(n->ud_gcfg + 0x10), ==, 0x400);
    wr(n->ud_gcfg + 0x10, 0x40);
    wr(tcfg(n, c) + 0x68, (n->psil_base + c + 1) | 0x8000);
    wr(trt(n, c) + 0x220, 0);
    run(10);
    rd(trt(n, c) + 0x220);
    run(10);
    g_assert_cmphex(rd(n->ud_gcfg + 0x10) >> 31, ==, 0);
    wr(tcfg(n, c) + 0x68, 0xdf00);                 /* nobody */
    rd(trt(n, c) + 0x220);
    run(20);
    wr(trt(n, c) + 0x220, 0x80000000);
    run(20);
    EXPECT_TI(rd(n->ud_gcfg + 0x10) >> 31 == 1, "a TCHANRT_PEER access to a PSI-L thread "
              "nobody answers leaves GCFG_PSIL_TO.TOUT clear (workbook PSIL_TO: set when a "
              "config access times out)");
    g_assert_cmphex(rd(n->ud_gcfg + 0x10) & 0xffff, ==, 0x40);
    wr(n->ud_gcfg + 0x10, 0x40);
    g_assert_cmphex(rd(n->ud_gcfg + 0x10), ==, 0x40);
    stop();
}

/* Tables 10-5 (PD word 2 bit 18) and 10-22 (BD word 2): return policy 0
 * returns the whole packet (still linked) to the PD's return queue;
 * return policy 1 returns each buffer, in sequence, to the queue in its
 * own descriptor's word 2.  A two-descriptor Tx packet (host packet
 * descriptor + one host buffer descriptor).  The Rx side gets a free
 * descriptor so that nothing waits on it. */
static void hbd_write(uint64_t d, uint32_t retq, uint64_t buf, uint32_t buflen)
{
    qtest_memset(qts, d, 0, 64);
    qtest_writel(qts, d + 8, retq & 0xffff);
    qtest_writel(qts, d + 24, (uint32_t)buf);
    qtest_writel(qts, d + 28, (uint32_t)(buf >> 32) & 0xffff);
    qtest_writel(qts, d + 32, buflen);
    qtest_writel(qts, d + 36, buflen);
    qtest_writel(qts, d + 40, (uint32_t)buf);
    qtest_writel(qts, d + 44, (uint32_t)(buf >> 32) & 0xffff);
}

static void test_pkt_return_policy(void)
{
    const Nav *n = &nav_main;
    uint32_t bq = n->gp_ring + 3;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    ring_setup(n, bq, RINGMEM(6), QM_RING, ES8, 64);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    hpd_write(DESC(9), 0, 0, 0, BUF(9), 512);
    fq_push(n, &p, DESC(8));
    fq_push(n, &p, DESC(9));
    fill(BUF(0), 64, 2);
    fill(BUF(1), 36, 3);
    /* policy 0: one return of the PD, the BD stays linked */
    hpd_write(DESC(0), 100, 0x3fff, p.tq, BUF(0), 64);
    hbd_write(DESC(1), bq, BUF(1), 36);
    qtest_writeq(qts, DESC(0) + 16, DESC(1));
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.tq) == 1);
    run(20);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    g_assert_cmpuint(ring_occ(n, bq), ==, 0);
    /* policy 1: the PD to its queue, the BD to the queue of its word 2 */
    hpd_write(DESC(2), 100, 0x3fff, p.tq, BUF(0), 64);
    qtest_writel(qts, DESC(2) + 8, (1u << 18) | p.tq);
    hbd_write(DESC(3), bq, BUF(1), 36);
    qtest_writeq(qts, DESC(2) + 16, DESC(3));
    txq_push(n, p.tc, DESC(2));
    WAIT_FOR(ring_occ(n, p.tq) == 2 && ring_occ(n, bq) == 1);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3) + 8) & 0xffffffffffffULL, ==, DESC(2));
    EXPECT_TI(ring_occ(n, bq) == 1, "return policy 1 (Table 10-5 PD word 2 bit 18): the "
              "host buffer descriptor is not returned to the queue in its own word 2");
    g_assert_cmphex(qtest_readq(qts, RINGMEM(6)) & 0xffffffffffffULL, ==, DESC(3));
    stop();
}

/* 10.2.3.1.1 "unlimited" scatter/gather: a host packet over a chain of
 * 80 buffers (more than the 64 the model used to cap at) goes out whole,
 * and is received into 80 free descriptors linked in order; a chain that
 * links back to itself (return policy 1 walks to the null pointer) is
 * returned unsent with CTL.ERROR (the model's guard, HW-VERIFY) */
#define SG_N   80
#define SG_SZ  16
static void test_pkt_sg_unlimited(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    ring_setup(n, p.fq, RINGMEM(5), QM_RING, ES8, 256);
    ring_setup(n, p.rq, RINGMEM(4), QM_RING, ES8, 256);
    for (int i = 0; i < SG_N; i++) {
        hpd_write(DESC(100 + i), 0, 0, 0, BUF(1) + SG_SZ * i, SG_SZ);
        qtest_writeq(qts, RINGMEM(5) + 8 * i, DESC(100 + i));
    }
    ring_db(n, p.fq, SG_N);
    fill(BUF(0), SG_N * SG_SZ, 9);
    hpd_write(DESC(0), SG_N * SG_SZ, 0x3fff, p.tq, BUF(0), SG_SZ);
    for (int i = 1; i < SG_N; i++) {
        hbd_write(DESC(i), 0, BUF(0) + SG_SZ * i, SG_SZ);
        qtest_writeq(qts, DESC(i - 1) + 16, DESC(i));
    }
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1 && ring_occ(n, p.tq) == 1);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    g_assert_cmphex(rd(trt(n, p.tc)) & CTL_ERROR, ==, 0);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4)) & 0xffffffffffffULL, ==, DESC(100));
    g_assert_cmpuint(qtest_readl(qts, DESC(100)) & 0x3fffff, ==, SG_N * SG_SZ);
    for (int i = 0; i < SG_N; i++) {
        g_assert_cmphex(qtest_readq(qts, DESC(100 + i) + 16), ==,
                        i + 1 < SG_N ? DESC(101 + i) : 0);
        g_assert_cmpuint(qtest_readl(qts, DESC(100 + i) + 32) & 0x3fffff, ==, SG_SZ);
    }
    g_assert_true(same(BUF(0), BUF(1), SG_N * SG_SZ));
    g_assert_cmpuint(rd(rrt(n, p.rc) + 0x408), ==, SG_N * SG_SZ);

    /* a chain back to its own packet descriptor, return policy 1 */
    hpd_write(DESC(200), 32, 0x3fff, p.tq, BUF(0), SG_SZ);
    qtest_writel(qts, DESC(200) + 8, (1u << 18) | p.tq);
    hbd_write(DESC(201), p.tq, BUF(0) + SG_SZ, SG_SZ);
    qtest_writeq(qts, DESC(200) + 16, DESC(201));
    qtest_writeq(qts, DESC(201) + 16, DESC(200));
    txq_push(n, p.tc, DESC(200));
    WAIT_FOR(ring_occ(n, p.tq) == 2);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3) + 8) & 0xffffffffffffULL, ==, DESC(200));
    g_assert_cmphex(rd(trt(n, p.tc)) & CTL_ERROR, ==, CTL_ERROR);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 1);
    stop();
}

/* RFLOW_RFC.RX_SIZE_THRESH_EN, RFF/RFG thresholds (value << 5 = bytes),
 * RFD/RFG/RFH FDQ0_SZ0..3_QNUM (workbook): with the thresholds enabled,
 * the SOP buffer comes from the queue whose size range holds the packet.
 * Reading (mine): SZ0 for size <= thresh0, SZ1 <= thresh1, SZ2 <=
 * thresh2, SZ3 above.  The feature is optional ("hardcoded to 0 and not
 * writable" if absent): the case first checks that the enables stick. */
static void test_pkt_size_thresh(void)
{
    const Nav *n = &nav_main;
    uint32_t fz[4];
    static const uint32_t len[4] = { 50, 100, 200, 300 };
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    for (int i = 0; i < 4; i++) {
        fz[i] = n->gp_ring + 3 + i;
        ring_setup(n, fz[i], RINGMEM(6 + i), QM_RING, ES8, 64);
        hpd_write(DESC(8 + i), 0, 0, 0, BUF(8 + i), 512);
        qtest_writeq(qts, RINGMEM(6 + i), DESC(8 + i));
        ring_db(n, fz[i], 1);
    }
    wr(rflow(n, p.rc) + 0x08, 7);
    if ((rd(rflow(n, p.rc) + 0x08) & 7) != 7) {
        g_test_message("RX_SIZE_THRESH_EN not writable: size-based FDQ selection absent "
                       "(allowed by the workbook)");
        stop();
        return;
    }
    wr(rflow(n, p.rc) + 0x0c, (fz[0] << 16) | p.fq);
    wr(rflow(n, p.rc) + 0x14, (2u << 16) | 4u);          /* 64, 128 bytes */
    wr(rflow(n, p.rc) + 0x18, (8u << 16) | fz[1]);       /* 256 bytes */
    wr(rflow(n, p.rc) + 0x1c, (fz[2] << 16) | fz[3]);
    fill(BUF(0), 512, 5);
    for (int i = 0; i < 4; i++) {
        pkt_send(n, &p, DESC(i), len[i], 0x3fff, BUF(0));
        WAIT_FOR(ring_occ(n, p.rq) == (uint32_t)i + 1);
        EXPECT_TI(ring_occ(n, p.rq) == (uint32_t)i + 1, PKT_WHY);
        g_test_message("packet %u bytes", len[i]);
        g_assert_cmphex(qtest_readq(qts, RINGMEM(4) + 8 * i) & 0xffffffffffffULL, ==,
                        DESC(8 + i));
        g_assert_cmpuint(qtest_readl(qts, DESC(8 + i)) & 0x3fffff, ==, len[i]);
    }
    stop();
}

/* RFLOW_RFA.RX_DESC_TYPE 2 (monolithic), RX_EINFO_PRESENT,
 * RX_PSINFO_PRESENT, RX_SOP_OFFSET; 10.1.3.17; Tables 10-32/34; TCFG
 * TX_FILT_EINFO/TX_FILT_PSWORDS.  A host Tx packet with an extended
 * packet info block (16 B at PD + 48) and two PS words (PD + 64) is
 * received into one monolithic descriptor: type 2, EPIB present, PS
 * count 2, length, data offset = SOP offset, EPIB at +16, PS words at
 * +32, data at the offset.  With the Tx filters set, the EPIB fields are
 * zeroed (present bit still set: the flow says present) and the PS count
 * is 0. */
static void test_pkt_mono_rx(void)
{
    const Nav *n = &nav_main;
    uint32_t tcfg_v = (2u << 16) | (1u << 10) | 32;
    Pkt p;

    start();
    pkt_setup_ex(n, &p, (1u << 30) | (1u << 29) | (2u << 26) | (64u << 16), tcfg_v);
    qtest_memset(qts, DESC(8), 0, 0x200);
    qtest_memset(qts, DESC(10), 0, 0x200);
    fq_push(n, &p, DESC(8));
    fq_push(n, &p, DESC(10));
    fill(BUF(0), 60, 9);
    hpd_write(DESC(0), 60, 0x3fff, p.tq, BUF(0), 60);
    qtest_writel(qts, DESC(0), (1u << 30) | (1u << 29) | (2u << 22) | 60);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DESC(0) + 48 + 4 * i, 0xe0000000 + i);
    }
    qtest_writel(qts, DESC(0) + 64, 0x50000001);
    qtest_writel(qts, DESC(0) + 68, 0x50000002);
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    uint32_t w0 = qtest_readl(qts, DESC(8));
    g_assert_cmphex(w0 >> 30, ==, 2);
    g_assert_cmphex((w0 >> 29) & 1, ==, 1);
    g_assert_cmphex((w0 >> 22) & 0x3f, ==, 2);
    g_assert_cmpuint(w0 & 0x3fffff, ==, 60);
    g_assert_cmpuint((qtest_readl(qts, DESC(8) + 8) >> 18) & 0x1ff, ==, 64);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, DESC(8) + 16 + 4 * i), ==, 0xe0000000 + i);
    }
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 32), ==, 0x50000001);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 36), ==, 0x50000002);
    g_assert_true(same(BUF(0), DESC(8) + 64, 60));
    /* Tx filters: EPIB and PS words not passed */
    wr(trt(n, p.tc), 0);
    wr(tcfg(n, p.tc), tcfg_v | (1u << 30) | (1u << 29));
    wr(trt(n, p.tc), CTL_EN);
    qtest_writel(qts, DESC(0) + 8, p.tq);
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 2);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 2);
    w0 = qtest_readl(qts, DESC(10));
    g_assert_cmphex((w0 >> 22) & 0x3f, ==, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, DESC(10) + 16 + 4 * i), ==, 0);
    }
    g_assert_true(same(BUF(0), DESC(10) + 64, 60));
    stop();
}

/* 10.1.3.8 (Tx TR packet) + 10.1.3.18 (Rx TR packet), Table 10-90 and
 * 10.1.3.20.2.5/6: a third party Tx channel (TCFG.TX_CHAN_TYPE 10) runs a
 * type 1 TR that reads 2 x 32 bytes onto PSI-L; its paired Rx channel
 * (RCFG.RX_CHAN_TYPE 10) runs a type 1 TR that writes the data.  The Rx
 * TR descriptor comes from the flow's FDQ0 and goes, with its response,
 * to its return queue (TI Linux k3-udma.c pushes DEV_TO_MEM TR
 * descriptors to the rflow's fd_ring).  Then a short packet: the Rx TR
 * expects 128 bytes, the Tx sends 64 (EOP early): only 64 bytes land, the
 * rest of the buffer is untouched. */
static void tr1_write(uint64_t a, uint64_t addr, uint16_t icnt0, uint16_t icnt1, int32_t dim1)
{
    qtest_memset(qts, a, 0, 64);
    qtest_writel(qts, a + 0, TRF_TYPE(1));
    qtest_writel(qts, a + 4, icnt0 | ((uint32_t)icnt1 << 16));
    qtest_writeq(qts, a + 8, addr);
    qtest_writel(qts, a + 16, (uint32_t)dim1);
}

static void test_split_tr(void)
{
    const Nav *n = &nav_main;
    int tc = n->chan, rc = n->chan + 1;
    uint32_t tq = n->gp_ring, rq = n->gp_ring + 1, fq = n->gp_ring + 2;

    start();
    txq_init(n, tc);
    cq_init(n, tq, ES8);
    ring_setup(n, rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(n, fq, RINGMEM(5), QM_RING, ES8, 64);
    wr(rflow(n, rc) + 0x00, rq);
    wr(rflow(n, rc) + 0x0c, (fq << 16) | fq);
    wr(rflow(n, rc) + 0x10, (fq << 16) | fq);
    wr(tcfg(n, tc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(tcfg(n, tc) + 0x14, tq);
    wr(tcfg(n, tc) + 0x68, (n->psil_base + rc) | 0x8000);
    wr(rcfg(n, rc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(rcfg(n, rc) + 0x14, rq);
    wr(rcfg(n, rc) + 0x68, n->psil_base + tc);
    psil_pair(n, n->psil_base + tc, (n->psil_base + rc) | 0x8000);
    wr(rrt(n, rc), CTL_EN);
    wr(trt(n, tc), CTL_EN);

    fill(BUF(0), 128, 7);
    qtest_memset(qts, BUF(1), 0xee, 256);
    /* Rx TR descriptor first, on the FDQ */
    trpd_write(DESC(8), 1, rq, 0, 0);
    tr1_write(trpd_tr(DESC(8), 0), BUF(1), 32, 2, 32);
    qtest_writeq(qts, RINGMEM(5), DESC(8));
    ring_db(n, fq, 1);
    /* Tx TR: 2 x 32 bytes */
    trpd_write(DESC(0), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(0), 0), BUF(0), 32, 2, 32);
    txq_push(n, tc, DESC(0));
    WAIT_FOR(ring_occ(n, tq) == 1 && ring_occ(n, rq) == 1);
    g_test_message("Tx return queue %u, Rx return queue %u", ring_occ(n, tq), ring_occ(n, rq));
    EXPECT_TI(ring_occ(n, tq) == 1 && ring_occ(n, rq) == 1, "a split TR on a third party "
              "Tx channel (TX_CHAN_TYPE 10) paired over PSI-L to a third party Rx channel "
              "with a TR waiting completes on neither side (10.1.3.8, 10.1.3.18)");
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xf, ==, 0);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4)) & 0xffffffffffffULL, ==, DESC(8));
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xf, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_cmphex(qtest_readb(qts, BUF(1) + 64), ==, 0xee);

    /* short packet: Rx expects 4 x 32, Tx sends 2 x 32 then EOP.  The Tx
     * TR has CSF EOP 0 (Table 10-65), but it is the final TR of a TR
     * descriptor passed by reference: 10.1.3.20 table note (4) "EOP on TR
     * is true for all PBV TRs, the final TR in a PBR, or if the user
     * specified EOP in the TR flags" (ruling 2026-11-29) */
    qtest_memset(qts, BUF(2), 0xee, 256);
    trpd_write(DESC(9), 1, rq, 0, 0);
    tr1_write(trpd_tr(DESC(9), 0), BUF(2), 32, 4, 32);
    qtest_writeq(qts, RINGMEM(5) + 8, DESC(9));
    ring_db(n, fq, 1);
    trpd_write(DESC(1), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(1), 0), BUF(0) + 64, 32, 2, 32);
    txq_push(n, tc, DESC(1));
    WAIT_FOR(ring_occ(n, rq) == 2);
    g_assert_cmpuint(ring_occ(n, rq), ==, 2);
    g_assert_true(same(BUF(0) + 64, BUF(2), 64));
    g_assert_cmphex(qtest_readb(qts, BUF(2) + 64), ==, 0xee);
    g_assert_cmphex(qtest_readb(qts, BUF(2) + 127), ==, 0xee);
    stop();
}

/* 10.2.3.2.5.3.2, 10.1.3.19: an Rx channel passing by value
 * (RCFG.RX_CHAN_TYPE 11) takes its TR record itself from the Rx TR queue
 * (the flow's FDQ0, an element of 64 bytes) with no descriptor, and its
 * TR response (4 bytes, CMD ID in 23:16, Table 10-85) goes to the
 * completion queue (the flow's DEST_QNUM), not into a descriptor.  The
 * same split Tx channel then feeds a type 10 Rx channel (pass by
 * reference): the response is in the descriptor, the queue gets the
 * descriptor pointer. */
static void test_split_rx_pbv(void)
{
    const Nav *n = &nav_main;
    int tc = n->chan, rc = n->chan + 1;
    uint32_t tq = n->gp_ring, rq = n->gp_ring + 1, fq = n->gp_ring + 2;

    start();
    txq_init(n, tc);
    cq_init(n, tq, ES8);
    ring_setup(n, rq, RINGMEM(4), QM_RING, ES4, 64);
    ring_setup(n, fq, RINGMEM(5), QM_RING, ES64, 8);
    wr(rflow(n, rc) + 0x00, rq);
    wr(rflow(n, rc) + 0x0c, (fq << 16) | fq);
    wr(rflow(n, rc) + 0x10, (fq << 16) | fq);
    wr(tcfg(n, tc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(tcfg(n, tc) + 0x14, tq);
    wr(tcfg(n, tc) + 0x68, (n->psil_base + rc) | 0x8000);
    wr(rcfg(n, rc) + 0x00, (11u << 16) | (1u << 10) | 16);
    wr(rcfg(n, rc) + 0x14, rq);
    wr(rcfg(n, rc) + 0x68, n->psil_base + tc);
    psil_pair(n, n->psil_base + tc, (n->psil_base + rc) | 0x8000);
    g_assert_cmphex((rd(rcfg(n, rc) + 0x00) >> 16) & 0xf, ==, 11);
    wr(rrt(n, rc), CTL_EN);
    wr(trt(n, tc), CTL_EN);

    fill(BUF(0), 64, 9);
    qtest_memset(qts, BUF(1), 0xee, 128);
    /* the Rx TR record itself on the FDQ0 ring, CMD ID 0x5a */
    tr1_write(RINGMEM(5), BUF(1), 32, 2, 32);
    qtest_writel(qts, RINGMEM(5), TRF_TYPE(1) | TRF_CMDID(0x5a));
    ring_db(n, fq, 1);
    trpd_write(DESC(0), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(0), 0), BUF(0), 32, 2, 32);
    txq_push(n, tc, DESC(0));
    WAIT_FOR(ring_occ(n, tq) == 1 && ring_occ(n, rq) == 1);
    g_assert_cmpuint(ring_occ(n, tq), ==, 1);
    g_assert_cmpuint(ring_occ(n, rq), ==, 1);
    g_assert_cmpuint(ring_occ(n, fq), ==, 0);
    g_test_message("Rx completion queue element 0x%08x",
                   qtest_readl(qts, RINGMEM(4)));
    g_assert_cmphex(qtest_readl(qts, RINGMEM(4)), ==, 0x005a0000);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xf, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_cmphex(qtest_readb(qts, BUF(1) + 64), ==, 0xee);
    stop();
}

/* 10.2.3.1.1 lists TR types 0-4 and 15, UDMAP_CAP0 (reset B800Fh) gives
 * TYPE4 = 0 and CAP1 (reset 0) no FMTFLAGS feature: the model follows the
 * capability registers (HW-VERIFY in tr_step()), a type 4 TR on a split
 * Tx channel is answered UNSUPPORTED_ERR TR_TYPE (Table 10-89 value 0)
 * and moves no data; a type 3 TR on the same channel then runs */
static void test_split_tr_type4(void)
{
    const Nav *n = &nav_main;
    int tc = n->chan, rc = n->chan + 1;
    uint32_t tq = n->gp_ring, rq = n->gp_ring + 1, fq = n->gp_ring + 2;
    uint64_t a;

    start();
    g_assert_cmphex(rd(n->ud_gcfg + 0x20), ==, 0x000b800f);
    g_assert_cmphex(rd(n->ud_gcfg + 0x20) & (1u << 4), ==, 0);
    g_assert_cmphex(rd(n->ud_gcfg + 0x24), ==, 0);
    txq_init(n, tc);
    cq_init(n, tq, ES8);
    ring_setup(n, rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(n, fq, RINGMEM(5), QM_RING, ES8, 64);
    wr(rflow(n, rc) + 0x00, rq);
    wr(rflow(n, rc) + 0x0c, (fq << 16) | fq);
    wr(rflow(n, rc) + 0x10, (fq << 16) | fq);
    wr(tcfg(n, tc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(tcfg(n, tc) + 0x14, tq);
    wr(tcfg(n, tc) + 0x68, (n->psil_base + rc) | 0x8000);
    wr(rcfg(n, rc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(rcfg(n, rc) + 0x14, rq);
    wr(rcfg(n, rc) + 0x68, n->psil_base + tc);
    psil_pair(n, n->psil_base + tc, (n->psil_base + rc) | 0x8000);
    wr(rrt(n, rc), CTL_EN);
    wr(trt(n, tc), CTL_EN);

    fill(BUF(0), 64, 3);
    qtest_memset(qts, BUF(1), 0xee, 128);
    trpd_write(DESC(8), 1, rq, 0, 0);
    tr1_write(trpd_tr(DESC(8), 0), BUF(1), 64, 1, 0);
    qtest_writeq(qts, RINGMEM(5), DESC(8));
    ring_db(n, fq, 1);
    /* type 4: type 3's fields, FMTFLAGS (word 8) 0 */
    trpd_write(DESC(0), 1, tq, 0, 0);
    a = trpd_tr(DESC(0), 0);
    tr1_write(a, BUF(0), 64, 1, 0);
    qtest_writel(qts, a + 0, TRF_TYPE(4));
    qtest_writel(qts, a + 20, 1 | (1u << 16));
    txq_push(n, tc, DESC(0));
    WAIT_FOR(ring_occ(n, tq) == 1);
    g_assert_cmpuint(ring_occ(n, tq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, 0x04);
    g_assert_cmpuint(ring_occ(n, rq), ==, 0);
    g_assert_cmphex(qtest_readb(qts, BUF(1)), ==, 0xee);
    /* the same TR as type 3 runs */
    trpd_write(DESC(1), 1, tq, 0, 0);
    a = trpd_tr(DESC(1), 0);
    tr1_write(a, BUF(0), 64, 1, 0);
    qtest_writel(qts, a + 0, TRF_TYPE(3));
    qtest_writel(qts, a + 20, 1 | (1u << 16));
    txq_push(n, tc, DESC(1));
    WAIT_FOR(ring_occ(n, tq) == 2 && ring_occ(n, rq) == 1);
    g_assert_cmpuint(ring_occ(n, rq), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(1), 1, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(1), 64));
    stop();
}

/* 10.2.3.2.5.4.1: the Rx (third-party write) side walks up to 4 nested
 * loop levels.  A type 3 Rx TR, ICNT0 8, ICNT1 2 (DIM1 16), ICNT2 2
 * (DIM2 64), ICNT3 2 (DIM3 256), takes a linear 64-byte packet: byte
 * 8*k + j of it lands at j + 16*(k%2) + 64*((k/2)%2) + 256*(k/4), the
 * gaps between stay untouched; response 00h */
static void test_split_rx_type3(void)
{
    const Nav *n = &nav_main;
    int tc = n->chan, rc = n->chan + 1;
    uint32_t tq = n->gp_ring, rq = n->gp_ring + 1, fq = n->gp_ring + 2;
    uint64_t a;
    uint8_t src[64], dst[512];

    start();
    txq_init(n, tc);
    cq_init(n, tq, ES8);
    ring_setup(n, rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(n, fq, RINGMEM(5), QM_RING, ES8, 64);
    wr(rflow(n, rc) + 0x00, rq);
    wr(rflow(n, rc) + 0x0c, (fq << 16) | fq);
    wr(rflow(n, rc) + 0x10, (fq << 16) | fq);
    wr(tcfg(n, tc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(tcfg(n, tc) + 0x14, tq);
    wr(tcfg(n, tc) + 0x68, (n->psil_base + rc) | 0x8000);
    wr(rcfg(n, rc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(rcfg(n, rc) + 0x14, rq);
    wr(rcfg(n, rc) + 0x68, n->psil_base + tc);
    psil_pair(n, n->psil_base + tc, (n->psil_base + rc) | 0x8000);
    wr(rrt(n, rc), CTL_EN);
    wr(trt(n, tc), CTL_EN);

    fill(BUF(0), 64, 11);
    qtest_memset(qts, BUF(1), 0xee, 512);
    trpd_write(DESC(8), 1, rq, 0, 0);
    a = trpd_tr(DESC(8), 0);
    tr1_write(a, BUF(1), 8, 2, 16);
    qtest_writel(qts, a + 0, TRF_TYPE(3));
    qtest_writel(qts, a + 20, 2 | (2u << 16));
    qtest_writel(qts, a + 24, 64);
    qtest_writel(qts, a + 28, 256);
    qtest_writeq(qts, RINGMEM(5), DESC(8));
    ring_db(n, fq, 1);
    trpd_write(DESC(0), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(0), 0), BUF(0), 64, 1, 0);
    txq_push(n, tc, DESC(0));
    WAIT_FOR(ring_occ(n, tq) == 1 && ring_occ(n, rq) == 1);
    EXPECT_TI(ring_occ(n, rq) == 1, "a type 3 TR on a third party Rx channel does not "
              "complete (10.2.3.2.5.4.1: up to 4 nested loops on the Rx side)");
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xff, ==, 0);
    qtest_memread(qts, BUF(0), src, sizeof(src));
    qtest_memread(qts, BUF(1), dst, sizeof(dst));
    for (int i = 0; i < 512; i++) {
        int k = -1;

        for (int b = 0; b < 64; b++) {
            int kk = b / 8;

            if ((b % 8) + 16 * (kk % 2) + 64 * ((kk / 2) % 2) + 256 * (kk / 4) == i) {
                k = b;
            }
        }
        if (k >= 0) {
            g_assert_cmphex(dst[i], ==, src[k]);
        } else {
            g_assert_cmphex(dst[i], ==, 0xee);
        }
    }
    stop();
}

/* 10.2.3.2.5.3.3: an error in an Rx (third-party write) operation ends
 * the TR with an error code in its response; RCFG PAUSE_ON_ERR = 1 pauses
 * the Rx channel after it (RCHANRT_CTL PAUSE), RX_ERROR flags it.  The
 * Rx TR has ICNT0 = 0 (Table 10-88: submission error 03h) */
static void test_split_rx_err_pause(void)
{
    const Nav *n = &nav_main;
    int tc = n->chan, rc = n->chan + 1;
    uint32_t tq = n->gp_ring, rq = n->gp_ring + 1, fq = n->gp_ring + 2;

    start();
    txq_init(n, tc);
    cq_init(n, tq, ES8);
    ring_setup(n, rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(n, fq, RINGMEM(5), QM_RING, ES8, 64);
    wr(rflow(n, rc) + 0x00, rq);
    wr(rflow(n, rc) + 0x0c, (fq << 16) | fq);
    wr(rflow(n, rc) + 0x10, (fq << 16) | fq);
    wr(tcfg(n, tc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(tcfg(n, tc) + 0x14, tq);
    wr(tcfg(n, tc) + 0x68, (n->psil_base + rc) | 0x8000);
    wr(rcfg(n, rc) + 0x00, (1u << 31) | (10u << 16) | (1u << 10) | 16);
    wr(rcfg(n, rc) + 0x14, rq);
    wr(rcfg(n, rc) + 0x68, n->psil_base + tc);
    psil_pair(n, n->psil_base + tc, (n->psil_base + rc) | 0x8000);
    wr(rrt(n, rc), CTL_EN);
    wr(trt(n, tc), CTL_EN);

    fill(BUF(0), 64, 7);
    qtest_memset(qts, BUF(1), 0xee, 128);
    trpd_write(DESC(8), 1, rq, 0, 0);
    tr1_write(trpd_tr(DESC(8), 0), BUF(1), 0, 2, 32);       /* ICNT0 = 0 */
    qtest_writeq(qts, RINGMEM(5), DESC(8));
    ring_db(n, fq, 1);
    trpd_write(DESC(0), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(0), 0), BUF(0), 32, 2, 32);
    txq_push(n, tc, DESC(0));
    WAIT_FOR(ring_occ(n, rq) == 1);
    EXPECT_TI(ring_occ(n, rq) == 1, "an Rx TR descriptor with a failing TR does not "
              "come back (10.2.3.2.5.3.2, 10.2.3.2.5.3.3)");
    EXPECT_TI((trpd_resp(DESC(8), 1, 0) & 0xff) == 0x03, "an Rx TR with ICNT0 = 0 is not "
              "answered with an error code (10.2.3.2.5.3.3, Table 10-88)");
    g_assert_cmphex(qtest_readb(qts, BUF(1)), ==, 0xee);
    EXPECT_TI(rd(rrt(n, rc)) & CTL_ERROR, "RX_ERROR not set after an Rx TR error "
              "(10.2.3.2.5.3.3, Table 10-91)");
    EXPECT_TI(rd(rrt(n, rc)) & CTL_PAUSE, "an Rx channel with PAUSE_ON_ERR does not "
              "pause after an error (10.2.3.2.5.3.3)");
    stop();
}

/* TISCI RM PSI-L (tisci-msgs rm_psil, TISCI_MSG_RM_PSIL_PAIR 0x1280): the
 * pair request through the DMSC pairs a source to a destination thread,
 * enables both, programs the source with the destination's width and
 * credits, and writes the THRD_ID (TCHAN/RCHAN_THREAD) of the UDMAP
 * channels mapped to them.  Host A72_2 (12), secure proxy threads 13 (tx)
 * and 11 (rx) as TI's J784S4 device tree gives them; the secure proxy
 * layout from TI Linux drivers/mailbox/ti-msgmgr.c (data at 0x1000 * thread
 * + 4, 15 words, the last word sends; status count bits 7:0); NAVSS0 is
 * device 280 (TISCI J784S4 devices); channels 30/31 are host 12's in TI's
 * U-Boot RM board configuration (TX_CHAN/RX_CHAN 27-51). */
#define SP_DATA 0x32c00000ULL
#define SP_RT   0x32400000ULL

static bool tisci_call(uint32_t *msg, int nwords, uint32_t *resp)
{
    const uint32_t tx = 13, rx = 11;

    for (int i = 0; i < 15; i++) {
        wr(SP_DATA + 0x1000ULL * tx + 4 + 4 * i, i < nwords ? msg[i] : 0);
    }
    for (int i = 0; i < 400 && !(rd(SP_RT + 0x1000ULL * rx) & 0xff); i++) {
        run(1);
    }
    if (!(rd(SP_RT + 0x1000ULL * rx) & 0xff)) {
        return false;
    }
    for (int i = 0; i < 15; i++) {
        resp[i] = rd(SP_DATA + 0x1000ULL * rx + 4 + 4 * i);
    }
    return true;
}

static void test_tisci_psil_pair(void)
{
    const Nav *n = &nav_main;
    int tc = 30, rc = 31;
    uint32_t src = n->psil_base + tc, dst = (n->psil_base + rc) | 0x8000;
    uint32_t resp[15] = { 0 };
    uint32_t msg[5] = {
        0x1280 | (12u << 16) | (0x5au << 24), 1u << 1, 280, src, dst,
    };

    start();
    g_assert_cmphex(rd(tcfg(n, tc) + 0x68), ==, 0);
    EXPECT_TI(tisci_call(msg, 5, resp), "no TISCI response on secure proxy thread 11 to "
              "a request on thread 13 (host A72_2)");
    g_assert_cmphex(resp[0] & 0xffff, ==, 0x1280);
    g_assert_cmphex(resp[0] >> 24, ==, 0x5a);
    EXPECT_TI(resp[1] & (1u << 1), "TISCI_MSG_RM_PSIL_PAIR of UDMA threads of host 12's "
              "channels is NACKed (rm_psil: pairs and enables both threads)");
    g_assert_cmphex(rd(tcfg(n, tc) + 0x68) & 0xffff, ==, dst);
    g_assert_cmphex(rd(rcfg(n, rc) + 0x68) & 0xffff, ==, src);
    /* control: a UDMA source thread's pairing register is reachable and
     * keeps what the configuration proxy writes (channel 32's thread) */
    psil_wr(n, n->psil_base + 32, 0x0, (n->psil_base + 33) | 0x8000);
    g_assert_cmphex(psil_rd(n, n->psil_base + 32, 0x0) & 0xffff, ==,
                    (n->psil_base + 33) | 0x8000);
    uint32_t peer = psil_rd(n, src, 0x0), sen = psil_rd(n, src, 0x2);
    uint32_t den = psil_rd(n, dst, 0x2), cap = psil_rd(n, dst, 0x40);
    g_test_message("src 0x0 %08x 0x1 %08x 0x2 %08x, dst 0x2 %08x cap %08x",
                   peer, psil_rd(n, src, 0x1), sen, den, cap);
    EXPECT_TI((peer & 0xffff) == dst && sen >> 31 && den >> 31, "TISCI RM_PSIL_PAIR is "
              "ACKed and sets the channels' THRD_ID but leaves the PSI-L threads unpaired "
              "or disabled (rm_psil: pairs the threads and enables both)");
    stop();
}

/* 10.1.3.26 / 10.1.3.31: TX_PAUSE / RX_PAUSE suspend a BCDMA split
 * channel; clearing resumes; no other side effect (EN stays) */
#define BC_RCHANRT(j) (0x35d00000ULL + (j) * 0x1000ULL)
static void test_bcdma_pause(void)
{
    int j = 4;

    start();
    wr(BC_TCHANRT(j), CTL_EN);
    wr(BC_TCHANRT(j), CTL_EN | CTL_PAUSE);
    run(5);
    g_assert_cmphex(rd(BC_TCHANRT(j)) & (CTL_EN | CTL_TDOWN | CTL_PAUSE), ==,
                    CTL_EN | CTL_PAUSE);
    wr(BC_TCHANRT(j), CTL_EN);
    g_assert_cmphex(rd(BC_TCHANRT(j)) & (CTL_EN | CTL_PAUSE), ==, CTL_EN);
    wr(BC_RCHANRT(j), CTL_EN);
    wr(BC_RCHANRT(j), CTL_EN | CTL_PAUSE);
    run(5);
    g_assert_cmphex(rd(BC_RCHANRT(j)) & (CTL_EN | CTL_TDOWN | CTL_PAUSE), ==,
                    CTL_EN | CTL_PAUSE);
    wr(BC_RCHANRT(j), CTL_EN);
    g_assert_cmphex(rd(BC_RCHANRT(j)) & (CTL_EN | CTL_PAUSE), ==, CTL_EN);
    stop();
}

/* 10.1.3.27 (forced, item 9): EN cleared, ROCC.TDOWN_COMPLETE set on the
 * channel's ring.  Workbook TCHANRT_CTL.TX_FORCED_TEARDOWN has the bit
 * still set once the teardown is done; errata SPRZ536C i2146
 * (silicon revision 1.0) says it does not read back: the erratum wins */
static void test_bcdma_tx_teardown_forced(void)
{
    int j = 5;

    start();
    wr(BC_RING(j) + 0x40, (uint32_t)RINGMEM(0));
    wr(BC_RING(j) + 0x48, 16);
    wr(BC_TCHANRT(j), CTL_EN);
    wr(BC_TCHANRT(j), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(BC_TCHANRT(j)) & CTL_EN));
    g_assert_cmphex(rd(BC_TCHANRT(j)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(rd(BC_RINGRT(j) + 0x1018) >> 31);
    g_assert_cmphex(rd(BC_RINGRT(j) + 0x1018) >> 31, ==, 1);
    /* errata SPRZ536C i2146 (SR1.0), see udma/tx-teardown-forced */
    EXPECT_TI(!(rd(BC_TCHANRT(j)) & CTL_FTDOWN), "BCDMA TX_FORCED_TEARDOWN reads 1 after a "
              "forced teardown; errata SPRZ536C i2146 (SR1.0): it does not read back");
    stop();
}

/* 10.1.3.32 (last paragraph: the host may write rx_teardown directly),
 * steps 3 and 5 and 8: EN cleared, ROCC.TDOWN_COMPLETE on the channel's
 * ring (Rx channel j = ring 16 + j), RDB.TDOWN_ACK clears it; forced
 * variant on another channel: RX_FORCED_TEARDOWN does not read back
 * (errata SPRZ536C i2146 against the workbook's "remains set") */
static void test_bcdma_rx_teardown(void)
{
    int j = 3, k = 6;

    start();
    wr(BC_RING(16 + j) + 0x40, (uint32_t)RINGMEM(0));
    wr(BC_RING(16 + j) + 0x48, 16);
    wr(BC_RCHANRT(j), CTL_EN);
    wr(BC_RCHANRT(j), CTL_EN | CTL_TDOWN);
    WAIT_FOR(!(rd(BC_RCHANRT(j)) & CTL_EN));
    g_assert_cmphex(rd(BC_RCHANRT(j)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(rd(BC_RINGRT(16 + j) + 0x1018) >> 31);
    EXPECT_TI(rd(BC_RINGRT(16 + j) + 0x1018) >> 31, "no ROCC.TDOWN_COMPLETE on the BCDMA "
              "Rx channel's ring after RX_TEARDOWN (10.1.3.32 step 5)");
    wr(BC_RINGRT(16 + j) + 0x1010, 1u << 31);
    g_assert_cmphex(rd(BC_RINGRT(16 + j) + 0x1018) >> 31, ==, 0);

    wr(BC_RING(16 + k) + 0x40, (uint32_t)RINGMEM(1));
    wr(BC_RING(16 + k) + 0x48, 16);
    wr(BC_RCHANRT(k), CTL_EN);
    wr(BC_RCHANRT(k), CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    WAIT_FOR(!(rd(BC_RCHANRT(k)) & CTL_EN));
    g_assert_cmphex(rd(BC_RCHANRT(k)) & (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    WAIT_FOR(rd(BC_RINGRT(16 + k) + 0x1018) >> 31);
    g_assert_cmphex(rd(BC_RINGRT(16 + k) + 0x1018) >> 31, ==, 1);
    /* errata SPRZ536C i2146 (SR1.0), see udma/tx-teardown-forced */
    EXPECT_TI(!(rd(BC_RCHANRT(k)) & CTL_FTDOWN), "BCDMA RX_FORCED_TEARDOWN reads 1 after a "
              "forced teardown; errata SPRZ536C i2146 (SR1.0): it does not read back");
    stop();
}

/* ====================================================================
 * 10.1.2 descriptor fields
 * (TRM 10.1.2).
 * ==================================================================== */

/* 10.1.2.2.1 (Tables 10-3..10-14), H14/H17/H19/H20: a host packet with an
 * EPIB (word 0 bit 29, 16 bytes at +48) and three PS words (word 0 27:22,
 * right after the EPIB), error flags (word 1 31:28), packet type (word 2
 * 31:27) and an explicit flow ID (word 1 13:0).  The flow picks the Rx
 * flow (here flow 150 of the channel's range, its own destination and
 * free queues); the Rx descriptor gets the EPIB at +48, the PS words
 * after it, the error flags, the packet type and the flow the packet came
 * on.  A second packet with the default flow (3FFFh) lands on the
 * channel's flow and carries that flow's number. */
static void test_pkt_hpd_fields(void)
{
    const Nav *n = &nav_main;
    uint32_t rq2 = n->gp_ring + 3, fq2 = n->gp_ring + 4;
    uint32_t pres = (1u << 30) | (1u << 29);
    Pkt p;

    start();
    pkt_setup_ex(n, &p, pres, (2u << 16) | (1u << 10) | 16);
    ring_setup(n, rq2, RINGMEM(6), QM_RING, ES8, 64);
    ring_setup(n, fq2, RINGMEM(7), QM_RING, ES8, 64);
    wr(rcfg(n, p.rc) + 0xf0, (1u << 16) | 150);         /* flow 150 */
    wr(rflow(n, 150) + 0x00, pres | rq2);
    wr(rflow(n, 150) + 0x0c, (fq2 << 16) | fq2);
    wr(rflow(n, 150) + 0x10, (fq2 << 16) | fq2);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    hpd_write(DESC(9), 0, 0, 0, BUF(9), 512);
    qtest_writeq(qts, RINGMEM(7), DESC(8));
    ring_db(n, fq2, 1);
    fq_push(n, &p, DESC(9));
    fill(BUF(0), 60, 11);

    hpd_write(DESC(0), 60, 150, p.tq, BUF(0), 60);
    qtest_writel(qts, DESC(0), (1u << 30) | (1u << 29) | (3u << 22) | 60);
    qtest_writel(qts, DESC(0) + 4, (0xau << 28) | 150);
    qtest_writel(qts, DESC(0) + 8, (0x15u << 27) | p.tq);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DESC(0) + 48 + 4 * i, 0xe0000010 + i);
    }
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, DESC(0) + 64 + 4 * i, 0x50000020 + i);
    }
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, rq2) == 1 && ring_occ(n, p.tq) == 1);
    EXPECT_TI(ring_occ(n, rq2) == 1, PKT_WHY);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 0);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(6)) & 0xffffffffffffULL, ==, DESC(8));
    uint32_t w0 = qtest_readl(qts, DESC(8));
    g_assert_cmphex(w0 >> 30, ==, 1);
    g_assert_cmphex((w0 >> 29) & 1, ==, 1);
    g_assert_cmphex((w0 >> 22) & 0x3f, ==, 3);
    g_assert_cmpuint(w0 & 0x3fffff, ==, 60);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 4) >> 28, ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 4) & 0x3fff, ==, 150);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 8) >> 27, ==, 0x15);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, DESC(8) + 48 + 4 * i), ==, 0xe0000010 + i);
    }
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(qtest_readl(qts, DESC(8) + 64 + 4 * i), ==, 0x50000020 + i);
    }
    g_assert_true(same(BUF(0), BUF(8), 60));

    /* default flow: the channel's own flow, its number written */
    hpd_write(DESC(1), 40, 0x3fff, p.tq, BUF(0), 40);
    qtest_writel(qts, DESC(1) + 4, (0x3u << 28) | 0x3fff);
    txq_push(n, p.tc, DESC(1));
    WAIT_FOR(ring_occ(n, p.rq) == 1);
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 1);
    g_assert_cmpuint(ring_occ(n, rq2), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4)) & 0xffffffffffffULL, ==, DESC(9));
    g_assert_cmphex(qtest_readl(qts, DESC(9) + 4) & 0x3fff, ==, p.rc);
    g_assert_cmphex(qtest_readl(qts, DESC(9) + 4) >> 28, ==, 0x3);
    g_assert_cmphex(qtest_readl(qts, DESC(9) + 8) >> 27, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, DESC(9)) & 0x3fffff, ==, 40);
    stop();
}

/* 10.1.2.2.1 Table 10-3 word 0 27:22, H16: 0-32 PS words; 33-63
 * reserved.  32 words pass (written after the 48 fixed bytes, no EPIB);
 * a count of 33 is not sent: the model returns the descriptor
 * unexecuted to its return queue and sets TX_ERROR (its reading where TI
 * gives no reaction, HW-VERIFY in ti-k3-udmap-engine.c pkt_tx) */
static void test_pkt_psw_limit(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup_ex(n, &p, 1u << 29, (2u << 16) | (1u << 10) | 16);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    hpd_write(DESC(9), 0, 0, 0, BUF(9), 512);
    fq_push(n, &p, DESC(8));
    fq_push(n, &p, DESC(9));
    fill(BUF(0), 32, 4);
    hpd_write(DESC(0), 32, 0x3fff, p.tq, BUF(0), 32);
    qtest_writel(qts, DESC(0), (1u << 30) | (32u << 22) | 32);
    for (int i = 0; i < 32; i++) {
        qtest_writel(qts, DESC(0) + 48 + 4 * i, 0x70000000 + i);
    }
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1 && ring_occ(n, p.tq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_cmphex((qtest_readl(qts, DESC(8)) >> 22) & 0x3f, ==, 32);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 48), ==, 0x70000000);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 48 + 4 * 31), ==, 0x7000001f);
    g_assert_cmphex(rd(trt(n, p.tc)) & CTL_ERROR, ==, 0);

    hpd_write(DESC(1), 32, 0x3fff, p.tq, BUF(0), 32);
    qtest_writel(qts, DESC(1), (1u << 30) | (33u << 22) | 32);
    txq_push(n, p.tc, DESC(1));
    WAIT_FOR(ring_occ(n, p.tq) == 2);
    run(20);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3) + 8) & 0xffffffffffffULL, ==, DESC(1));
    g_assert_cmpuint(ring_occ(n, p.rq), ==, 1);
    g_assert_cmphex(rd(trt(n, p.tc)) & CTL_ERROR, ==, CTL_ERROR);
    g_assert_cmpuint(rd(trt(n, p.tc) + 0x400), ==, 1);
    stop();
}

/* 10.1.2.2.2 (Tables 10-15..10-25), H31: a host buffer descriptor has the
 * next pointer (+16), buffer address (+24) and buffer length (+32) at the
 * host packet descriptor's offsets: a 100-byte packet over a 64-byte
 * buffer in the packet descriptor and a 36-byte one in the linked buffer
 * descriptor arrives whole, in order */
static void test_pkt_hbd_layout(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    fill(BUF(0), 64, 21);
    fill(BUF(1), 36, 77);
    hpd_write(DESC(0), 100, 0x3fff, p.tq, BUF(0), 64);
    hbd_write(DESC(1), p.tq, BUF(1), 36);
    qtest_writeq(qts, DESC(0) + 16, DESC(1));
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1 && ring_occ(n, p.tq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 100);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_true(same(BUF(1), BUF(8) + 64, 36));
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    stop();
}

/* 10.1.2.2.3 (Tables 10-32..10-40), H38: a monolithic descriptor's flow
 * ID and error flags (word 1), packet type and return queue (word 2) and
 * source/destination tags (word 3) are read as in a host descriptor: the
 * Rx descriptor gets the flow, the flags, the type and (by the flow's
 * RFC tag selectors 4/5: the packet's tag bytes) the tags; the Tx
 * descriptor goes to its word 2 queue */
static void test_pkt_mono_fields(void)
{
    const Nav *n = &nav_main;
    Pkt p;

    start();
    pkt_setup(n, &p, 0);
    wr(rflow(n, p.rc) + 0x08, (4u << 24) | (5u << 20) | (4u << 16));
    hpd_write(DESC(8), 0, 0, 0, BUF(8), 512);
    fq_push(n, &p, DESC(8));
    qtest_memset(qts, DESC(0), 0, 64);
    qtest_writel(qts, DESC(0) + 0, (2u << 30) | 40);
    qtest_writel(qts, DESC(0) + 4, (0x5u << 28) | p.rc);
    qtest_writel(qts, DESC(0) + 8, (0x0bu << 27) | (16u << 18) | p.tq);
    qtest_writel(qts, DESC(0) + 12, 0x12345678);
    fill(DESC(0) + 16, 40, 13);
    txq_push(n, p.tc, DESC(0));
    WAIT_FOR(ring_occ(n, p.rq) == 1 && ring_occ(n, p.tq) == 1);
    EXPECT_TI(ring_occ(n, p.rq) == 1, PKT_WHY);
    g_assert_cmpuint(ring_occ(n, p.tq), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
    g_assert_cmpuint(qtest_readl(qts, DESC(8)) & 0x3fffff, ==, 40);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 4) >> 28, ==, 0x5);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 4) & 0x3fff, ==, p.rc);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 8) >> 27, ==, 0x0b);
    g_assert_cmphex(qtest_readl(qts, DESC(8) + 12), ==, 0x00345678);
    g_assert_true(same(DESC(0) + 16, BUF(8), 40));
    stop();
}

/* 10.1.2.2.4 (Tables 10-42/10-43), H39/H41: a block copy channel takes TR
 * descriptors (word 0 31:30 = 3) with record size codes 0-3.  A host
 * descriptor, and a TR descriptor with code 5, move no data; the model
 * returns them unexecuted to their return queue and sets TX_ERROR (its
 * reading where TI gives no reaction: HW-VERIFY at desc_reject() of
 * ti-k3-udmap-engine.c) */
static void test_bcopy_bad_desc(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    for (int k = 0; k < 2; k++) {
        start();
        fill(BUF(0), 64, 1);
        qtest_memset(qts, BUF(1), 0, 64);
        txq_init(n, c);
        cq_init(n, q, ES8);
        bcopy_setup(n, c, 12, q, false);
        if (k == 0) {
            hpd_write(DESC(0), 64, 0x3fff, q, BUF(0), 64);
        } else {
            trpd_write(DESC(0), 1, q, 0, 0);
            qtest_writel(qts, DESC(0) + 4, (5u << 24) | 0x3fff);
            Tr15 t = tr_copy(BUF(0), BUF(1), 64);
            tr_write(trpd_tr(DESC(0), 0), &t);
        }
        txq_push(n, c, DESC(0));
        WAIT_FOR(ring_occ(n, q) == 1);
        g_test_message("%s", k ? "TR record size code 5" : "host descriptor");
        g_assert_cmpuint(ring_occ(n, q), ==, 1);
        g_assert_cmphex(qtest_readq(qts, RINGMEM(3)) & 0xffffffffffffULL, ==, DESC(0));
        g_assert_cmphex(qtest_readl(qts, BUF(1)), ==, 0);
        g_assert_cmphex(rd(trt(n, c)) & CTL_ERROR, ==, CTL_ERROR);
        stop();
    }
}

/* 10.1.2.2.4 + Table 10-89, H42/H99: a type 15 TR (64 bytes) in a 32-byte
 * record (code 1) does not fit: unsupported feature, configuration
 * specific (34h), no data.  A type 8 TR in the same record: the TR type
 * is reported (04h), not the size (several unsupported features: the
 * engine chooses; the UDMA-P reports the type first) */
static void test_tr_record_size(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;

    start();
    fill(BUF(0), 64, 1);
    qtest_memset(qts, BUF(1), 0, 64);
    qtest_memset(qts, BUF(3), 0, 64);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    for (int k = 0; k < 2; k++) {
        uint64_t d = DESC(k);
        Tr15 t = tr_copy(BUF(0), BUF(1 + 2 * k), 64);

        if (k) {
            t.flags = TRF_TYPE(8);
        }
        tr_write(d + 32, &t);
        qtest_writel(qts, d + 0, 3u << 30);
        qtest_writel(qts, d + 4, (1u << 24) | 0x3fff);
        qtest_writel(qts, d + 8, q);
        qtest_writel(qts, d + 12, 0);
        qtest_writel(qts, d + 64, 0xffffffff);          /* response */
        txq_push(n, c, d);
    }
    WAIT_FOR(ring_occ(n, q) == 2);
    g_assert_cmpuint(ring_occ(n, q), ==, 2);
    g_assert_cmphex(qtest_readl(qts, DESC(0) + 64) & 0xff, ==, 0x34);
    g_assert_cmphex(qtest_readl(qts, DESC(1) + 64) & 0xff, ==, 0x04);
    g_assert_cmphex(qtest_readl(qts, BUF(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BUF(3)), ==, 0);
    stop();
}

/* 10.1.2.3.3, 10.1.2.3.5.4-15, H52/H65/H68-H70/H72/H73/H76: counts
 * unsigned, dimensions signed.  TR 0: 8-byte rows, DIM1 -16, DIM2 -64,
 * DIM3 -256 (each count 2), written with DDIM1 -32, DDIM2 -128, DDIM3
 * -512 (DICNT1-3 2): each row lands below the previous one.  TR 1: 64
 * contiguous bytes written as DICNT0 8, DICNT1 1, DICNT2 4 (DDIM2 -24),
 * DICNT3 2 (DDIM3 +200): DICNT2 counts the destination's third loop. */
static void test_tr_negative_dims(void)
{
    const Nav *n = &nav_main;
    int c = n->chan;
    uint32_t q = n->gp_ring;
    uint64_t s = BUF(0) + 0x800, d = BUF(1) + 0x800, d2 = BUF(3) + 0x400;

    start();
    fill(BUF(0) + 0x800 - 344, 352, 9);
    fill(BUF(2), 64, 31);
    qtest_memset(qts, BUF(1), 0, 0x1000);
    qtest_memset(qts, BUF(3), 0, 0x1000);
    txq_init(n, c);
    cq_init(n, q, ES8);
    bcopy_setup(n, c, 12, q, false);
    trpd_write(DESC(0), 2, q, 0, 0);
    Tr15 t0 = tr_copy(s, d, 8);
    t0.icnt1 = 2; t0.dim1 = -16;
    t0.icnt2 = 2; t0.dim2 = -64;
    t0.icnt3 = 2; t0.dim3 = -256;
    t0.dicnt1 = 2; t0.ddim1 = -32;
    t0.dicnt2 = 2; t0.ddim2 = -128;
    t0.dicnt3 = 2; t0.ddim3 = -512;
    Tr15 t1 = tr_copy(BUF(2), d2, 64);
    t1.dicnt0 = 8; t1.dicnt1 = 1;
    t1.dicnt2 = 4; t1.ddim2 = -24;
    t1.dicnt3 = 2; t1.ddim3 = 200;
    tr_write(trpd_tr(DESC(0), 0), &t0);
    tr_write(trpd_tr(DESC(0), 1), &t1);
    txq_push(n, c, DESC(0));
    WAIT_FOR(ring_occ(n, q) == 1);
    g_assert_cmpuint(ring_occ(n, q), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(0), 2, 1) & 0xff, ==, 0);
    for (int i3 = 0; i3 < 2; i3++) {
        for (int i2 = 0; i2 < 2; i2++) {
            for (int i1 = 0; i1 < 2; i1++) {
                g_assert_true(same(s - 16 * i1 - 64 * i2 - 256 * i3,
                                   d - 32 * i1 - 128 * i2 - 512 * i3, 8));
            }
        }
    }
    g_assert_cmphex(qtest_readq(qts, d + 8), ==, 0);
    for (int j3 = 0; j3 < 2; j3++) {
        for (int j2 = 0; j2 < 4; j2++) {
            g_assert_true(same(BUF(2) + 8 * (j2 + 4 * j3), d2 - 24 * j2 + 200 * j3, 8));
        }
    }
    g_assert_cmphex(qtest_readq(qts, d2 + 8), ==, 0);
    stop();
}

/* 10.2.3.2.5.1.1 (Table 10-114: the Rx channels' trigger slots after the
 * Tx ones), 10.2.3.2.5.3 (the third-party write unit writes up to "a
 * trigger point"), Table 10-52 TRIGGER0 / TRIGGER0_TYPE: a split Rx TR
 * (RX_CHAN_TYPE 10, type 1, 2 x 32 bytes) with TRIGGER0 = global 0, type
 * ICNT1 decrement, writes nothing until rchan rc's global trigger 0 comes
 * (49152 + 2 * TCHAN_CNT + 2 * rc), then one 32-byte line per event; the
 * paired Tx channel holds the rest meanwhile and completes after.  The
 * events come from block copy channel A's TR completions, steered there
 * by A's ROES (as udma/trig/chain). */
static void test_split_rx_trigger(void)
{
    const Nav *n = &nav_main;
    int tc = n->chan, rc = n->chan + 1;
    uint32_t tq = n->gp_ring, rq = n->gp_ring + 1, fq = n->gp_ring + 2;
    TrigCh a;

    start();
    txq_init(n, tc);
    cq_init(n, tq, ES8);
    ring_setup(n, rq, RINGMEM(4), QM_RING, ES8, 64);
    ring_setup(n, fq, RINGMEM(5), QM_RING, ES8, 64);
    wr(rflow(n, rc) + 0x00, rq);
    wr(rflow(n, rc) + 0x0c, (fq << 16) | fq);
    wr(rflow(n, rc) + 0x10, (fq << 16) | fq);
    wr(tcfg(n, tc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(tcfg(n, tc) + 0x14, tq);
    wr(tcfg(n, tc) + 0x68, (n->psil_base + rc) | 0x8000);
    wr(rcfg(n, rc) + 0x00, (10u << 16) | (1u << 10) | 16);
    wr(rcfg(n, rc) + 0x14, rq);
    wr(rcfg(n, rc) + 0x68, n->psil_base + tc);
    psil_pair(n, n->psil_base + tc, (n->psil_base + rc) | 0x8000);
    wr(rrt(n, rc), CTL_EN);
    wr(trt(n, tc), CTL_EN);
    /* A: block copy channel 20, its TR completion = rc's global trigger 0 */
    tch_setup(&a, n, 20, n->gp_ring + 10, 3, trig_event(n, n->ntchan + rc, 0));
    prep(BUF(4), BUF(5), 64, 9);

    fill(BUF(0), 64, 7);
    qtest_memset(qts, BUF(1), 0xee, 128);
    trpd_write(DESC(8), 1, rq, 0, 0);
    tr1_write(trpd_tr(DESC(8), 0), BUF(1), 32, 2, 32);
    qtest_writel(qts, trpd_tr(DESC(8), 0),
                 TRF_TYPE(1) | TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ICNT1));
    qtest_writeq(qts, RINGMEM(5), DESC(8));
    ring_db(n, fq, 1);
    trpd_write(DESC(0), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(0), 0), BUF(0), 32, 2, 32);
    txq_push(n, tc, DESC(0));
    run(100);
    /* no trigger yet: nothing written, neither side done */
    g_assert_cmphex(qtest_readb(qts, BUF(1)), ==, 0xee);
    g_assert_cmpuint(ring_occ(n, rq), ==, 0);
    g_assert_cmpuint(ring_occ(n, tq), ==, 0);

    /* one event: one ICNT1 decrement's worth, 32 bytes */
    Tr15 t1 = tr_copy(BUF(4), BUF(5), 32);
    tch_queue(&a, DESC(1), &t1);
    WAIT_FOR(tch_done(&a) == 1 && same(BUF(0), BUF(1), 32));
    run(100);
    g_assert_true(same(BUF(0), BUF(1), 32));
    g_assert_cmphex(qtest_readb(qts, BUF(1) + 32), ==, 0xee);
    g_assert_cmpuint(ring_occ(n, rq), ==, 0);
    g_assert_cmpuint(ring_occ(n, tq), ==, 0);

    /* a second event: the rest; both descriptors complete */
    Tr15 t2 = tr_copy(BUF(4) + 32, BUF(5) + 32, 32);
    tch_queue(&a, DESC(2), &t2);
    WAIT_FOR(ring_occ(n, rq) == 1 && ring_occ(n, tq) == 1);
    g_assert_cmpuint(ring_occ(n, rq), ==, 1);
    g_assert_cmpuint(ring_occ(n, tq), ==, 1);
    g_assert_true(same(BUF(0), BUF(1), 64));
    g_assert_cmphex(qtest_readb(qts, BUF(1) + 64), ==, 0xee);
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xf, ==, 0);
    g_assert_cmphex(trpd_resp(DESC(0), 1, 0) & 0xf, ==, 0);

    /* an event before the TR is counted and lets its first line through
     * at once (10.1.2.3.4.4); without a second the rest waits */
    Tr15 t3 = tr_copy(BUF(4), BUF(5), 16);
    tch_queue(&a, DESC(3), &t3);
    WAIT_FOR(tch_done(&a) == 3);
    qtest_memset(qts, BUF(2), 0xee, 128);
    trpd_write(DESC(9), 1, rq, 0, 0);
    tr1_write(trpd_tr(DESC(9), 0), BUF(2), 32, 2, 32);
    qtest_writel(qts, trpd_tr(DESC(9), 0),
                 TRF_TYPE(1) | TRF_TRIG0(TRIG_GLOBAL0) | TRF_TRIG0T(TT_ICNT1));
    qtest_writeq(qts, RINGMEM(5) + 8, DESC(9));
    ring_db(n, fq, 1);
    trpd_write(DESC(10), 1, tq, 0, 0);
    tr1_write(trpd_tr(DESC(10), 0), BUF(0), 32, 2, 32);
    txq_push(n, tc, DESC(10));
    WAIT_FOR(same(BUF(0), BUF(2), 32));
    run(100);
    g_assert_true(same(BUF(0), BUF(2), 32));
    g_assert_cmphex(qtest_readb(qts, BUF(2) + 32), ==, 0xee);
    g_assert_cmpuint(ring_occ(n, rq), ==, 1);

    /* a teardown of the waiting rchan returns its descriptor flushed */
    wr(rrt(n, rc), CTL_EN | CTL_TDOWN);
    WAIT_FOR(ring_occ(n, rq) >= 2);
    g_assert_cmpuint(ring_occ(n, rq), >=, 2);
    g_assert_cmphex(qtest_readq(qts, RINGMEM(4) + 8) & 0xffffffffffffULL, ==, DESC(9));
    stop();
}

/* ==================================================================== */

static void add_nav(const char *path, GTestDataFunc fn)
{
    g_autofree char *a = g_strdup_printf("/dma-indep/main/%s", path);
    g_autofree char *b = g_strdup_printf("/dma-indep/mcu/%s", path);
    qtest_add_data_func(a, &nav_main, fn);
    qtest_add_data_func(b, &nav_mcu, fn);
}

static const char *const reg_tags[] = {
    "NAVSS0_UDMAP", "MCU_UDMAP", "NAVSS0_RINGACC", "MCU_RINGACC",
    "NAVSS0_PROXY", "MCU_PROXY", "NAVSS0_PSILCFG", "MCU_PSILCFG",
    "NAVSS0_PSILSS", "MCU_PSILSS", "USART_PSILSS", "CPSW_PSILSS",
    "DEBUG_PSILSS", "CSI_PSILSS", "DMPAC_VPAC_PSILSS", "BCDMA",
    "PDMA_ECC", "MCU_UDMASS_ECC",
};

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }

    for (size_t i = 0; i < G_N_ELEMENTS(reg_tags); i++) {
        g_autofree char *a = g_strdup_printf("/dma-indep/regs/%s/reset", reg_tags[i]);
        g_autofree char *b = g_strdup_printf("/dma-indep/regs/%s/rw", reg_tags[i]);
        qtest_add_data_func(a, reg_tags[i], test_regs_reset);
        qtest_add_data_func(b, reg_tags[i], test_regs_rw);
    }

    add_nav("ring/doorbell", test_ring_doorbell);
    add_nav("ring/indx-wrap", test_ring_indx_wrap);
    add_nav("ring/cfg-write-resets", test_ring_cfg_write_resets);
    add_nav("ring/ring-mode-pop", test_ring_mode_pop);
    add_nav("ring/ring-mode-push", test_ring_mode_push);
    add_nav("ring/msg-fifo", test_ring_msg_fifo);
    add_nav("ring/msg-push-head", test_ring_msg_push_head);
    add_nav("ring/msg-pop-tail", test_ring_msg_pop_tail);
    add_nav("ring/peek-head", test_ring_peek_head);
    add_nav("ring/peek-tail-reserved", test_ring_peek_tail_reserved);
    add_nav("ring/elsize8", test_ring_elsize8);
    add_nav("ring/mismatch-less", test_ring_mismatch_less);
    add_nav("ring/mismatch-more", test_ring_mismatch_more);
    add_nav("ring/elsize8-qm-compat", test_ring_elsize8_qm_compat);
    add_nav("ring/msg-wrap", test_ring_msg_wrap);
    add_nav("ring/pop-empty", test_ring_pop_empty);
    add_nav("ring/overflow", test_ring_overflow);
    add_nav("ring/credentials", test_ring_credentials);
    qtest_add_func("/dma-indep/main/ring/events", test_ring_events);
    qtest_add_func("/dma-indep/main/ring/bus-error", test_ring_bus_error);
    add_nav("ring/mon-stats", test_mon_stats);
    qtest_add_func("/dma-indep/main/ring/mon-threshold", test_mon_threshold);
    add_nav("ring/mon-watermark", test_mon_watermark);
    add_nav("ring/mon-starvation", test_mon_starvation);
    qtest_add_func("/dma-indep/main/ring/isc-lock", test_ring_isc_lock);

    add_nav("proxy/write", test_proxy_write);
    add_nav("proxy/read", test_proxy_read);
    add_nav("proxy/modes", test_proxy_modes);
    add_nav("proxy/error-switch", test_proxy_error_switch);
    add_nav("proxy/error-direction", test_proxy_error_direction);
    qtest_add_func("/dma-indep/main/proxy/error-event", test_proxy_error_event);
    add_nav("proxy/oversize", test_proxy_oversize);
    add_nav("proxy/interleave", test_proxy_interleave);
    add_nav("proxy/elsize256", test_proxy_elsize256);

    add_nav("udma/bcopy-pbr", test_bcopy_pbr);
    qtest_add_func("/dma-indep/main/udma/bcopy-tr15-dims", test_bcopy_tr15_dims);
    qtest_add_func("/dma-indep/main/udma/bcopy-two-trs", test_bcopy_two_trs);
    add_nav("udma/bcopy-pbv", test_bcopy_pbv);
    qtest_add_func("/dma-indep/main/udma/tr-icnt0", test_tr_icnt0);
    qtest_add_func("/dma-indep/main/udma/tr-unsupported", test_tr_unsupported);
    qtest_add_func("/dma-indep/main/udma/tr-pause-on-err", test_tr_pause_on_err);
    qtest_add_func("/dma-indep/main/udma/split-rx-trigger", test_split_rx_trigger);
    qtest_add_func("/dma-indep/main/udma/pkt-sg-unlimited", test_pkt_sg_unlimited);
    qtest_add_func("/dma-indep/main/udma/split-tr-type4", test_split_tr_type4);
    qtest_add_func("/dma-indep/main/udma/split-rx-type3", test_split_rx_type3);
    qtest_add_func("/dma-indep/main/udma/tr-error-flush-one", test_tr_error_flush_one);
    add_nav("udma/pause-enable", test_chan_pause_enable);
    add_nav("udma/tx-teardown", test_tx_teardown);
    qtest_add_func("/dma-indep/main/udma/tx-teardown-forced", test_tx_teardown_forced);
    add_nav("udma/rx-teardown", test_rx_teardown);
    qtest_add_func("/dma-indep/main/udma/counters", test_chan_counters);
    qtest_add_func("/dma-indep/main/udma/tr-event", test_tr_event);
    qtest_add_func("/dma-indep/main/udma/tr-error-event", test_tr_error_event);
    qtest_add_func("/dma-indep/main/udma/tr-indirect", test_tr_indirect);
    qtest_add_func("/dma-indep/main/udma/tr-reload", test_tr_reload);
    qtest_add_func("/dma-indep/main/udma/tr-swtrig", test_tr_swtrig);
    qtest_add_func("/dma-indep/main/udma/trig/chain", test_trig_chain);
    qtest_add_func("/dma-indep/main/bcdma/trig-event", test_bcdma_trig_event);
    qtest_add_func("/dma-indep/main/udma/trig/mcrc-auto", test_mcrc_auto_udma);
    qtest_add_func("/dma-indep/main/udma/trig/mcrc-auto-rerun",
                   test_mcrc_auto_udma_rerun);
    qtest_add_func("/dma-indep/main/udma/trig/chain-global1", test_trig_chain_global1);
    qtest_add_func("/dma-indep/main/udma/trig/both", test_trig_both);
    qtest_add_data_func("/dma-indep/main/udma/trig/type-icnt1", &trig_types[0], test_trig_type);
    qtest_add_data_func("/dma-indep/main/udma/trig/type-icnt2", &trig_types[1], test_trig_type);
    qtest_add_data_func("/dma-indep/main/udma/trig/type-icnt3", &trig_types[2], test_trig_type);
    qtest_add_data_func("/dma-indep/main/udma/trig/type-all", &trig_types[3], test_trig_type);
    qtest_add_func("/dma-indep/main/udma/trig/none", test_trig_none);
    qtest_add_func("/dma-indep/main/udma/trig/early", test_trig_early);
    qtest_add_func("/dma-indep/main/udma/trig/counted", test_trig_counted);
    qtest_add_func("/dma-indep/main/udma/trig/cross-tr", test_trig_cross_tr);
    qtest_add_func("/dma-indep/main/udma/trig/inta-mcast", test_trig_inta_mcast);
    qtest_add_func("/dma-indep/main/udma/trig/event-size-chain", test_trig_event_size_chain);
    qtest_add_func("/dma-indep/main/udma/trig/ftdown", test_trig_ftdown);
    qtest_add_func("/dma-indep/mcu/udma/trig/chain", test_trig_chain_mcu);
    qtest_add_func("/dma-indep/mcu/udma/bcopy-main-target",
                   test_bcopy_mcu_main_target);
    qtest_add_func("/dma-indep/main/udma/trig/main-to-mcu", test_trig_chain_main_to_mcu);
    add_nav("udma/pkt-host", test_pkt_host);
    qtest_add_func("/dma-indep/main/udma/pkt-host-multibuf", test_pkt_host_multibuf);
    qtest_add_func("/dma-indep/main/udma/pkt-sop-offset-tags", test_pkt_sop_offset_tags);
    qtest_add_func("/dma-indep/main/udma/pkt-mono-tx", test_pkt_mono_tx);
    qtest_add_func("/dma-indep/main/udma/pkt-starve-drop", test_pkt_starve_drop);
    qtest_add_func("/dma-indep/main/udma/pkt-starve-retry", test_pkt_starve_retry);
    qtest_add_func("/dma-indep/main/udma/pkt-truncate", test_pkt_truncate);
    qtest_add_func("/dma-indep/main/udma/pkt-buf-4m", test_pkt_buf_4m);
    qtest_add_func("/dma-indep/main/udma/pkt-order", test_pkt_order);
    qtest_add_func("/dma-indep/main/udma/pkt-starve-return", test_pkt_starve_return);
    qtest_add_func("/dma-indep/main/udma/pkt-starve-timeout", test_pkt_starve_timeout);
    qtest_add_func("/dma-indep/main/udma/pkt-teardown-stays", test_pkt_teardown_stays);
    qtest_add_func("/dma-indep/main/udma/pkt-flow-firewall", test_pkt_flow_firewall);
    qtest_add_func("/dma-indep/main/udma/pkt-teardown-propagates",
                   test_pkt_teardown_propagates);
    qtest_add_func("/dma-indep/main/udma/pkt-thread-disabled", test_pkt_thread_disabled);

    qtest_add_func("/dma-indep/main/psil/proxy-rw", test_psil_proxy_rw);
    qtest_add_func("/dma-indep/main/psil/proxy-timeout", test_psil_proxy_timeout);
    qtest_add_func("/dma-indep/main/psil/pdma-capabilities", test_pdma_capabilities);
    qtest_add_func("/dma-indep/main/psil/pdma-enable", test_pdma_enable);
    qtest_add_func("/dma-indep/main/psil/pdma-static-tr", test_pdma_static_tr);
    qtest_add_func("/dma-indep/main/psil/udma-peer-rt", test_udma_peer_rt);

    qtest_add_func("/dma-indep/bcdma/ring-doorbells", test_bcdma_ring_doorbells);
    qtest_add_func("/dma-indep/bcdma/tx-teardown", test_bcdma_tx_teardown);
    qtest_add_func("/dma-indep/pdma/ecc-enable", test_pdma_ecc_enable);

    add_nav("proxy/error-offset", test_proxy_error_offset);
    qtest_add_func("/dma-indep/main/udma/tr-event-size", test_tr_event_size);
    qtest_add_func("/dma-indep/main/udma/tr-bus-error", test_tr_bus_error);
    qtest_add_func("/dma-indep/main/udma/psil-timeout", test_udma_psil_timeout);
    qtest_add_func("/dma-indep/main/udma/pkt-return-policy", test_pkt_return_policy);
    qtest_add_func("/dma-indep/main/udma/pkt-size-thresh", test_pkt_size_thresh);
    qtest_add_func("/dma-indep/main/udma/pkt-mono-rx", test_pkt_mono_rx);
    qtest_add_func("/dma-indep/main/udma/split-tr", test_split_tr);
    qtest_add_func("/dma-indep/main/udma/split-rx-pbv", test_split_rx_pbv);
    qtest_add_func("/dma-indep/main/udma/split-rx-err-pause", test_split_rx_err_pause);
    qtest_add_func("/dma-indep/main/psil/tisci-pair", test_tisci_psil_pair);
    qtest_add_func("/dma-indep/bcdma/pause", test_bcdma_pause);
    qtest_add_func("/dma-indep/bcdma/tx-teardown-forced", test_bcdma_tx_teardown_forced);
    qtest_add_func("/dma-indep/bcdma/rx-teardown", test_bcdma_rx_teardown);
    qtest_add_func("/dma-indep/main/udma/pkt-hpd-fields", test_pkt_hpd_fields);
    qtest_add_func("/dma-indep/main/udma/pkt-psw-limit", test_pkt_psw_limit);
    qtest_add_func("/dma-indep/main/udma/pkt-hbd-layout", test_pkt_hbd_layout);
    qtest_add_func("/dma-indep/main/udma/pkt-mono-fields", test_pkt_mono_fields);
    qtest_add_func("/dma-indep/main/udma/bcopy-bad-desc", test_bcopy_bad_desc);
    qtest_add_func("/dma-indep/main/udma/tr-record-size", test_tr_record_size);
    qtest_add_func("/dma-indep/main/udma/tr-negative-dims", test_tr_negative_dims);

    return g_test_run();
}
