/*
 * Unit tests for the TI K3 NAVSS PVU core (hw/misc/ti-k3-pvu-core.c):
 * registers, TLB selection, lookup, chaining, permissions, translation,
 * the fault log and its interrupt, and PVU0's gaskets. The core alone,
 * no QOM; the device and its windows are tests/qtest/j784s4-pvu-test.c.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/misc/ti-k3-pvu.h"

/* MMRS */
#define PID             0x000
#define CONFIG          0x004
#define ENABLE          0x010
#define MAP1            0x014
#define MAP2            0x018
#define LOG_DIS         0x030
#define DEST_ID         0x104
#define LOG_CTRL        0x120
#define HEADER0         0x124
#define HEADER1         0x128
#define DATA0           0x12c
#define DATA1           0x130
#define DATA2           0x134
#define DATA3           0x138
#define PEND_SET        0x140
#define PEND_CLEAR      0x144
#define EN_SET          0x148
#define EN_CLEAR        0x14c
#define EOI             0x150

#define CHAIN_EN        0x80000000u
#define CHAIN_LOG_DIS   0x40000000u
#define CHAIN_FAULT     0x20000000u

#define E2_SEC_DEM      (1u << 29)
#define E2_PSECURE      (1u << 21)
#define E2_PPREFETCH    (1u << 6)
/* PPERM, bits 15:10 of ENTRY2 (TI's Jailhouse order) */
#define UR 0x20
#define UW 0x10
#define UX 0x08
#define SR 0x04
#define SW 0x02
#define SX 0x01

/* gaskets */
#define T_PID           0x00
#define T_CFG           0x04
#define T_FLUSH         0x10
#define T_TIMEOUT       0x14
#define T_ERR_RAW       0x20
#define T_ERR           0x24
#define T_MSK_SET       0x28
#define T_MSK_CLR       0x2c
#define T_TM_INFO       0x30

static TIK3PvuCore core;
static int irq_level;
static int tog_level[TI_K3_PVU_NUM_TOGS];

static void set_irq(void *opaque, bool level)
{
    irq_level = level;
}

static void set_tog_irq(void *opaque, int tog, bool level)
{
    tog_level[tog] = level;
}

static void setup(bool has_tog)
{
    memset(&core, 0, sizeof(core));
    core.src_id = 16;
    core.has_tog = has_tog;
    core.set_irq = set_irq;
    core.set_tog_irq = set_tog_irq;
    irq_level = tog_level[0] = tog_level[1] = -1;
    ti_k3_pvu_core_reset(&core);
}

static void mw(uint32_t off, uint32_t v)
{
    ti_k3_pvu_mmrs_write(&core, off, v, 0xffffffffu);
}

static uint32_t mr(uint32_t off)
{
    return ti_k3_pvu_mmrs_read(&core, off);
}

static void tw(uint32_t off, uint32_t v)
{
    ti_k3_pvu_tlb_write(&core, off, v, 0xffffffffu);
}

static uint32_t tr(uint32_t off)
{
    return ti_k3_pvu_tlb_read(&core, off);
}

static void gw(int tog, uint32_t off, uint32_t v)
{
    ti_k3_pvu_tog_write(&core, tog, off, v, 0xffffffffu);
}

static uint32_t gr(int tog, uint32_t off)
{
    return ti_k3_pvu_tog_read(&core, tog, off);
}

/* entry k of TLB j: va -> pa, page size code psize, PPERM, other bits */
static void map(int j, int k, uint64_t va, uint64_t pa, unsigned psize,
                uint32_t pperm, uint32_t extra)
{
    uint32_t e = j * 0x1000 + 0x20 + 0x20 * k;

    tw(e + 0x00, (uint32_t)va);
    tw(e + 0x04, va >> 32);
    tw(e + 0x10, (uint32_t)pa);
    tw(e + 0x14, pa >> 32);
    tw(e + 0x08, 2u << 30 | psize << 16 | pperm << 10 | extra);
}

static TIK3PvuTxn txn(uint64_t addr, uint16_t virtid)
{
    TIK3PvuTxn t = {
        .addr = addr, .len = 64, .virtid = virtid, .atype = 1,
    };

    return t;
}

static TIK3PvuResult go(const TIK3PvuTxn *t)
{
    TIK3PvuResult r;

    ti_k3_pvu_translate(&core, t, &r);
    return r;
}

/* PVU on, TLB 0 enabled, nothing else */
static void setup_on(void)
{
    setup(true);
    mw(ENABLE, 1);
    tw(0, CHAIN_EN);
}

static void test_resets(void)
{
    setup(true);
    g_assert_cmpint(irq_level, ==, 0);
    g_assert_cmpint(tog_level[0], ==, 0);
    g_assert_cmpint(tog_level[1], ==, 0);
    g_assert_cmphex(mr(PID), ==, 0x66888100);
    g_assert_cmphex(mr(CONFIG), ==, 0x00080040);
    g_assert_cmphex(mr(MAP1), ==, 0x00e40000);
    g_assert_cmphex(mr(ENABLE), ==, 0);
    for (uint32_t o = LOG_DIS; o <= EOI; o += 4) {
        if (o != CONFIG && o != MAP1) {
            g_assert_cmphex(mr(o), ==, 0);
        }
    }
    g_assert_cmphex(mr(0x008), ==, 0);         /* reserved */
    g_assert_cmphex(mr(0xffc), ==, 0);
    g_assert_cmphex(tr(0), ==, 0);
    g_assert_cmphex(tr(63 * 0x1000 + 0x20 + 0xe0 + 0x8), ==, 0);
    for (int g = TI_K3_PVU_TOG_SRC; g <= TI_K3_PVU_TOG_CFG; g++) {
        g_assert_cmphex(gr(g, T_PID), ==, 0x66066100);
        g_assert_cmphex(gr(g, T_TIMEOUT), ==, 0x3fffffff);
        g_assert_cmphex(gr(g, T_MSK_SET), ==, 7);
        g_assert_cmphex(gr(g, T_MSK_CLR), ==, 7);
        g_assert_cmphex(gr(g, T_ERR), ==, 0);
        g_assert_cmphex(gr(g, T_FLUSH), ==, 0);
    }
    g_assert_cmphex(gr(TI_K3_PVU_TOG_SRC, T_CFG), ==, 0x00400040);
    g_assert_cmphex(gr(TI_K3_PVU_TOG_CFG, T_CFG), ==, 0x00040002);
}

static void test_masks(void)
{
    static const struct {
        uint32_t off, mask;
    } rw[] = {
        { ENABLE, 1 }, { MAP1, 0x00ff0fff }, { MAP2, 0xfff },
        { LOG_DIS, 0x7d }, { DEST_ID, 0xff }, { LOG_CTRL, 3 },
        { EOI, 0xffff },
    };

    setup(true);
    for (int i = 0; i < ARRAY_SIZE(rw); i++) {
        mw(rw[i].off, 0xffffffff);
        g_assert_cmphex(mr(rw[i].off), ==, rw[i].mask);
        mw(rw[i].off, 0);
        g_assert_cmphex(mr(rw[i].off), ==, 0);
    }
    /* read-only: PID, CONFIG, the log */
    mw(PID, 0);
    mw(CONFIG, 0);
    mw(HEADER0, 0xffffffff);
    g_assert_cmphex(mr(PID), ==, 0x66888100);
    g_assert_cmphex(mr(CONFIG), ==, 0x00080040);
    g_assert_cmphex(mr(HEADER0), ==, 0);
    /* a byte-lane write changes its lane only (MAP1 bits 11:8 of 15:8) */
    ti_k3_pvu_core_reset(&core);
    ti_k3_pvu_mmrs_write(&core, MAP1, 0xffffab00, 0x0000ff00);
    g_assert_cmphex(mr(MAP1), ==, 0x00e40b00);
    /* TLB registers: CHAIN and the entries' words */
    tw(0x3000, 0xffffffff);
    g_assert_cmphex(tr(0x3000), ==, 0xe0000fff);
    for (uint32_t e = 0x3020; e < 0x3120; e += 0x20) {
        static const uint32_t m[8] = {
            0xffffffff, 0xffff, 0xe02fff7f, 0, 0xffffffff, 0xffff, 0, 0,
        };

        for (int w = 0; w < 8; w++) {
            tw(e + 4 * w, 0xffffffff);
            g_assert_cmphex(tr(e + 4 * w), ==, m[w]);
        }
    }
    g_assert_cmphex(tr(0x3120), ==, 0);
    g_assert_cmphex(tr(0x2000), ==, 0);         /* TLB 2 untouched */
    g_assert_cmpstr(ti_k3_pvu_reg_name(TI_K3_PVU_BLK_TLB, 0x3f108), ==,
                    "VIRT_TLB_ENTRY2_j_k");
    g_assert_null(ti_k3_pvu_reg_name(TI_K3_PVU_BLK_TLB, 0x3f10c));
    g_assert_cmpstr(ti_k3_pvu_reg_name(TI_K3_PVU_BLK_MMRS, 0x140), ==,
                    "EXCEPTION_PEND_SET");
    /* reset brings TI's values back */
    ti_k3_pvu_core_reset(&core);
    g_assert_cmphex(mr(MAP1), ==, 0x00e40000);
    g_assert_cmphex(tr(0x3000), ==, 0);
    g_assert_cmphex(tr(0x3028), ==, 0);
}

static void test_translate(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    map(0, 0, 0x10000000, 0x880000000ULL, 0, 0x3f, 0);
    /* 2 MB page (PSIZE 3) in entry 1, 16 GB (PSIZE 7) in entry 2 */
    map(0, 1, 0x20000000, 0x900000000ULL, 3, 0x3f, 0);
    map(0, 2, 0x7c00000000ULL, 0x0, 7, 0x3f, 0);
    t = txn(0x10000123, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    g_assert_cmphex(r.addr, ==, 0x880000123ULL);
    g_assert_cmpint(r.atype, ==, 0);
    g_assert_cmpint(r.tlb, ==, 0);
    g_assert_cmpint(r.entry, ==, 0);
    t = txn(0x201fffff, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    g_assert_cmphex(r.addr, ==, 0x9001fffffULL);
    g_assert_cmpint(r.entry, ==, 1);
    t = txn(0x7fedcba987ULL, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    g_assert_cmphex(r.addr, ==, 0x3edcba987ULL);
    g_assert_cmpint(r.entry, ==, 2);
    /* one page beyond the 4 KB entry: a miss */
    t = txn(0x10001000, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_MISS);
    /* an invalid entry (MODE 0) does not match */
    tw(0x28, 0);
    mw(PEND_CLEAR, 1);
    t = txn(0x10000123, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    /* two matching entries: the lower one */
    map(0, 4, 0x10000000, 0xa0000000, 0, 0x3f, 0);
    map(0, 3, 0x10000000, 0xb0000000, 0, 0x3f, 0);
    r = go(&t);
    g_assert_cmphex(r.addr, ==, 0xb0000123);
    g_assert_cmpint(r.entry, ==, 3);
}

static void test_pass(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    map(0, 0, 0x10000000, 0x880000000ULL, 0, 0x3f, 0);
    /* atype 0 and 2: unchanged (8.3.2.17) */
    t = txn(0x10000010, 0);
    t.atype = 0;
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_PASSED);
    g_assert_cmphex(r.addr, ==, 0x10000010);
    t.atype = 2;
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_PASSED);
    g_assert_cmpint(r.atype, ==, 2);
    /* the PVU off: untranslated, atype 1 -> 0 (8.3.2.11) */
    mw(ENABLE, 0);
    t = txn(0x10000010, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_PASSED);
    g_assert_cmphex(r.addr, ==, 0x10000010);
    g_assert_cmpint(r.atype, ==, 0);
    /* the TLB off: the same */
    mw(ENABLE, 1);
    tw(0, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_PASSED);
    g_assert_cmpint(r.atype, ==, 0);
    g_assert_cmpint(r.tlb, ==, 0);
    g_assert_cmphex(mr(PEND_SET), ==, 0);
}

static void test_select(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup(true);
    mw(ENABLE, 1);
    /* DMA_CNT 2, classes 0..3 -> 0..3 (reset), MAX_CNT 5 */
    mw(MAP1, 0x00e40002);
    mw(MAP2, 5);
    for (int j = 0; j < 64; j++) {
        tw(j * 0x1000, CHAIN_EN);
        map(j, 0, 0x30000000, 0x40000000 + j * 0x1000, 0, 0x3f, 0);
    }
    /* virtID 1, class 2 -> TLB 6 */
    t = txn(0x30000010, 1);
    t.chan_class = 2;
    r = go(&t);
    g_assert_cmpint(r.tlb, ==, 6);
    g_assert_cmphex(r.addr, ==, 0x40006010);
    /* virtID 3 (non-DMA) -> DMA_CNT x 4 + 1 = 9, class ignored */
    t = txn(0x30000010, 3);
    t.chan_class = 3;
    r = go(&t);
    g_assert_cmpint(r.tlb, ==, 9);
    /* DMA_CL2 = 0: class 2 -> TLB 4 */
    mw(MAP1, 0x00c40002);
    t = txn(0x30000010, 1);
    t.chan_class = 2;
    r = go(&t);
    g_assert_cmpint(r.tlb, ==, 4);
    /* virtID above MAX_CNT: code 1, no lookup */
    t = txn(0x30000010, 6);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_VIRTID);
    g_assert_cmpint(r.tlb, ==, -1);
    g_assert_cmphex(mr(HEADER1), ==, 1u << 16);
    mw(PEND_CLEAR, 1);
    /* a TLB number of 64: a miss */
    mw(MAP1, 0x00e40010);
    mw(MAP2, 16);
    t = txn(0x30000010, 15);
    t.chan_class = 3;
    r = go(&t);
    g_assert_cmpint(r.tlb, ==, 63);
    t = txn(0x30000010, 16);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_MISS);
}

/*
 * TRM 1.2.8 (PVU features): every page size TI lists (4 KB, 16 KB, 64 KB,
 * 2 MB, 32 MB, 512 MB, 1 GB, 16 GB = PSIZE 0-7, 8.3.2.8), 48-bit virtual
 * and physical addresses, and the pre-configured number of entries per
 * TLB (CONFIG TLB_ENTRIES 8: entries 0-7, the space after them reserved).
 * Entry k of TLB 0 maps a page of size code k at a virtual base with bit
 * 47 set to a physical base with bit 46 set.
 */
static void test_page_sizes(void)
{
    static const uint64_t size[8] = {
        0x1000, 0x4000, 0x10000, 0x200000, 0x2000000, 0x20000000,
        0x40000000, 0x400000000ULL,
    };
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    g_assert_cmpuint((mr(CONFIG) >> 16) & 0xff, ==, 8);
    for (int k = 0; k < 8; k++) {
        map(0, k, 0x800000000000ULL | (uint64_t)k << 40,
            0x400000000000ULL | (uint64_t)k << 36, k, 0x3f, 0);
    }
    /* past entry 7: reserved, not a ninth entry */
    tw(0x20 + 0x20 * 8 + 0x08, 2u << 30);
    g_assert_cmphex(tr(0x20 + 0x20 * 8 + 0x08), ==, 0);

    for (int k = 0; k < 8; k++) {
        uint64_t va = 0x800000000000ULL | (uint64_t)k << 40;
        uint64_t pa = 0x400000000000ULL | (uint64_t)k << 36;

        /* the first and the last 64 bytes of the page */
        t = txn(va, 0);
        r = go(&t);
        g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
        g_assert_cmpint(r.entry, ==, k);
        g_assert_cmphex(r.addr, ==, pa);
        t = txn(va + size[k] - 64, 0);
        r = go(&t);
        g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
        g_assert_cmpint(r.entry, ==, k);
        g_assert_cmphex(r.addr, ==, pa + size[k] - 64);
        /* the byte after the page: no entry matches, a miss */
        t = txn(va + size[k], 0);
        r = go(&t);
        g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
        g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_MISS);
        mw(PEND_CLEAR, 1);
    }
}

static void test_chain(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    tw(0x0000, CHAIN_EN | 5);
    tw(0x5000, CHAIN_EN);
    map(5, 7, 0x10000000, 0x50000000, 0, 0x3f, 0);
    t = txn(0x10000044, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    g_assert_cmpint(r.tlb, ==, 5);
    g_assert_cmpint(r.entry, ==, 7);
    g_assert_cmphex(r.addr, ==, 0x50000044);
    /* a disabled TLB on the way ends the chain untranslated */
    tw(0x5000, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_PASSED);
    g_assert_cmpint(r.atype, ==, 0);
    g_assert_cmpint(r.tlb, ==, 5);
    /* the end of the chain: a miss, logged against the first TLB */
    tw(0x5000, CHAIN_EN);
    t = txn(0x60000000, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_MISS);
    g_assert_true(r.logged);
    /* a chain that loops: a miss (HW-VERIFY) */
    mw(PEND_CLEAR, 1);
    mw(MAP2, 8);
    tw(0x8000, CHAIN_EN | 8);
    t = txn(0x60000000, 8);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_MISS);
}

static void test_perm(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    map(0, 0, 0x10000000, 0x80000000, 0, UR, 0);
    mw(LOG_CTRL, 1);                            /* no logging here */
    t = txn(0x10000000, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    t.write = true;
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_WRITE);
    g_assert_false(r.logged);
    t.write = false;
    t.priv = true;
    r = go(&t);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_READ);
    t.priv = false;
    t.exec = true;
    r = go(&t);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_EXEC);
    t.exec = false;
    t.pfable = true;
    r = go(&t);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_PREFETCH);
    map(0, 0, 0x10000000, 0x80000000, 0, UR, E2_PPREFETCH);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    /* each bit gives its access only */
    t.pfable = false;
    map(0, 0, 0x10000000, 0x80000000, 0, UW | UX | SR | SW | SX, 0);
    r = go(&t);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_READ);
    map(0, 0, 0x10000000, 0x80000000, 0, SW, 0);
    t.priv = t.write = true;
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    map(0, 0, 0x10000000, 0x80000000, 0, SX, 0);
    t.write = false;
    t.exec = true;
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
}

static void test_secure(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    map(0, 0, 0x10000000, 0x80000000, 0, 0x3f, 0);
    map(0, 1, 0x10000000, 0x90000000, 0, 0x3f, E2_PSECURE);
    t = txn(0x10000000, 0);
    r = go(&t);
    g_assert_cmphex(r.addr, ==, 0x80000000);
    g_assert_false(r.secure);
    t.secure = true;
    r = go(&t);
    g_assert_cmphex(r.addr, ==, 0x90000000);
    g_assert_true(r.secure);
    map(0, 1, 0x10000000, 0x90000000, 0, 0x3f, E2_PSECURE | E2_SEC_DEM);
    r = go(&t);
    g_assert_cmphex(r.addr, ==, 0x90000000);
    g_assert_false(r.secure);
    /* a secure transaction misses a non-secure-only page */
    tw(0x48, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
}

static void test_log(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    mw(DEST_ID, 0x5a);
    mw(EN_SET, 1);
    g_assert_cmphex(mr(EN_CLEAR), ==, 1);
    g_assert_cmpint(irq_level, ==, 0);
    t = txn(0x123456789abcULL, 0);
    t.write = t.priv = true;
    t.priv_id = 0x21;
    t.route_id = 0xabc;
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_true(r.logged);
    g_assert_cmphex(mr(HEADER0), ==, 0x0600105a);
    g_assert_cmphex(mr(HEADER1), ==, 0);
    g_assert_cmphex(mr(DATA0), ==, 0x56789abc);
    g_assert_cmphex(mr(DATA1), ==, 0x1234);
    g_assert_cmphex(mr(DATA2), ==, 0x0abc2221);
    g_assert_cmphex(mr(DATA3), ==, 64);
    g_assert_cmphex(mr(PEND_SET), ==, 1);
    g_assert_cmphex(mr(PEND_CLEAR), ==, 1);
    g_assert_cmpint(irq_level, ==, 1);
    /* a second fault while one is held: lost, CHAIN.FAULT set */
    t = txn(0x1000, 0);
    r = go(&t);
    g_assert_false(r.logged);
    g_assert_cmphex(mr(DATA0), ==, 0x56789abc);
    g_assert_cmphex(tr(0), ==, CHAIN_EN | CHAIN_FAULT);
    /* DISABLE_INTR: the line drops, the log stays */
    mw(LOG_CTRL, 2);
    g_assert_cmpint(irq_level, ==, 0);
    mw(LOG_CTRL, 0);
    g_assert_cmpint(irq_level, ==, 1);
    /* EN_CLEAR drops the line, EN_SET raises it again */
    mw(EN_CLEAR, 1);
    g_assert_cmpint(irq_level, ==, 0);
    g_assert_cmphex(mr(EN_SET), ==, 0);
    mw(EN_SET, 1);
    g_assert_cmpint(irq_level, ==, 1);
    /* PEND_CLEAR: the line drops and the log is cleared (HW-VERIFY) */
    mw(PEND_CLEAR, 1);
    g_assert_cmpint(irq_level, ==, 0);
    g_assert_cmphex(mr(PEND_SET), ==, 0);
    g_assert_cmphex(mr(HEADER0), ==, 0);
    g_assert_cmphex(mr(DATA0), ==, 0);
    /* CHAIN.FAULT is sticky until software writes it */
    g_assert_cmphex(tr(0), ==, CHAIN_EN | CHAIN_FAULT);
    tw(0, CHAIN_EN);
    g_assert_cmphex(tr(0), ==, CHAIN_EN);
    /* the next fault is logged: a read (DATA2 read bit 12) */
    r = go(&t);
    g_assert_true(r.logged);
    g_assert_cmphex(mr(DATA0), ==, 0x1000);
    g_assert_cmphex(mr(DATA2), ==, 1u << 12);
    g_assert_cmpint(irq_level, ==, 1);
    mw(PEND_CLEAR, 1);
    /* software can set the pending bit */
    mw(PEND_SET, 1);
    g_assert_cmpint(irq_level, ==, 1);
    g_assert_cmphex(mr(HEADER0), ==, 0);
    mw(PEND_CLEAR, 1);
    g_assert_cmpint(irq_level, ==, 0);
}

static void test_log_disable(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;

    setup_on();
    map(0, 0, 0x10000000, 0x80000000, 0, SR, 0);
    mw(EN_SET, 1);
    /* MISS_DIS: a miss is not logged, a read fault is */
    mw(LOG_DIS, 1u << 6);
    t = txn(0x20000000, 0);
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_false(r.logged);
    g_assert_cmphex(mr(PEND_SET), ==, 0);
    g_assert_cmpint(irq_level, ==, 0);
    t = txn(0x10000000, 0);
    r = go(&t);
    g_assert_true(r.logged);
    g_assert_cmphex(mr(HEADER1), ==, 3u << 16);
    mw(PEND_CLEAR, 1);
    /* READ_DIS */
    mw(LOG_DIS, 1u << 2);
    r = go(&t);
    g_assert_false(r.logged);
    /* VIRTID_DIS */
    mw(LOG_DIS, 1u << 0);
    t = txn(0x10000000, 1);
    r = go(&t);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_VIRTID);
    g_assert_false(r.logged);
    /* the first TLB's LOG_DIS */
    mw(LOG_DIS, 0);
    tw(0, CHAIN_EN | CHAIN_LOG_DIS);
    t = txn(0x20000000, 0);
    r = go(&t);
    g_assert_false(r.logged);
    /* DISABLE_F: no log, no interrupt */
    tw(0, CHAIN_EN);
    mw(LOG_CTRL, 1);
    r = go(&t);
    g_assert_false(r.logged);
    g_assert_cmphex(mr(PEND_SET), ==, 0);
    mw(LOG_CTRL, 0);
    r = go(&t);
    g_assert_true(r.logged);
    g_assert_cmpint(irq_level, ==, 1);
}

static void test_gasket(void)
{
    TIK3PvuTxn t;
    TIK3PvuResult r;
    int g = TI_K3_PVU_TOG_SRC;

    setup_on();
    map(0, 0, 0x10000000, 0x80000000, 0, 0x3f, 0);
    /* ERR_RAW: a 1 sets; ERR = raw AND mask; a 1 to ERR clears */
    gw(g, T_ERR_RAW, 5);
    g_assert_cmphex(gr(g, T_ERR_RAW), ==, 5);
    g_assert_cmphex(gr(g, T_ERR), ==, 5);
    g_assert_cmpint(tog_level[g], ==, 1);
    g_assert_cmpint(tog_level[TI_K3_PVU_TOG_CFG], ==, 0);
    gw(g, T_MSK_CLR, 1);
    g_assert_cmphex(gr(g, T_MSK_SET), ==, 6);
    g_assert_cmphex(gr(g, T_MSK_CLR), ==, 6);
    g_assert_cmphex(gr(g, T_ERR), ==, 4);
    gw(g, T_MSK_SET, 1);
    g_assert_cmphex(gr(g, T_ERR), ==, 5);
    gw(g, T_ERR, 4);
    g_assert_cmphex(gr(g, T_ERR_RAW), ==, 1);
    g_assert_cmpint(tog_level[g], ==, 1);
    /* the error level is ERR != 0: masked raw bits do not raise it */
    gw(g, T_ERR, 1);
    g_assert_cmpint(tog_level[g], ==, 0);
    gw(TI_K3_PVU_TOG_CFG, T_MSK_CLR, 7);
    gw(TI_K3_PVU_TOG_CFG, T_ERR_RAW, 2);
    g_assert_cmpint(tog_level[TI_K3_PVU_TOG_CFG], ==, 0);
    gw(TI_K3_PVU_TOG_CFG, T_MSK_SET, 2);
    g_assert_cmpint(tog_level[TI_K3_PVU_TOG_CFG], ==, 1);
    gw(TI_K3_PVU_TOG_CFG, T_MSK_CLR, 2);
    g_assert_cmpint(tog_level[TI_K3_PVU_TOG_CFG], ==, 0);
    /* ERR_TM_INFO only counts down */
    gw(g, T_TM_INFO, 3);
    g_assert_cmphex(gr(g, T_TM_INFO), ==, 0);
    /* TIMEOUT R/W, by byte lane */
    gw(g, T_TIMEOUT, 0xffffffff);
    g_assert_cmphex(gr(g, T_TIMEOUT), ==, 0x3fffffff);
    ti_k3_pvu_tog_write(&core, g, T_TIMEOUT, 0, 0xff);
    g_assert_cmphex(gr(g, T_TIMEOUT), ==, 0x3fffff00);
    /* SRC flush mode fails translations; FL other than Fh is normal */
    t = txn(0x10000000, 0);
    gw(g, T_FLUSH, 0xf);
    g_assert_true(ti_k3_pvu_tog_flushing(&core, g));
    g_assert_false(ti_k3_pvu_tog_flushing(&core, TI_K3_PVU_TOG_CFG));
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_FAULTED);
    g_assert_cmpint(r.code, ==, TI_K3_PVU_CODE_FLUSH);
    g_assert_false(r.logged);
    g_assert_cmphex(mr(PEND_SET), ==, 0);
    gw(g, T_FLUSH, 0x7);
    g_assert_false(ti_k3_pvu_tog_flushing(&core, g));
    r = go(&t);
    g_assert_cmpint(r.outcome, ==, TI_K3_PVU_TRANSLATED);
    gw(TI_K3_PVU_TOG_CFG, T_FLUSH, 0xf);
    g_assert_true(ti_k3_pvu_tog_flushing(&core, TI_K3_PVU_TOG_CFG));
    /* a PVU without gaskets never flushes, raises no error line */
    setup(false);
    gw(g, T_FLUSH, 0xf);
    g_assert_false(ti_k3_pvu_tog_flushing(&core, g));
    gw(g, T_ERR_RAW, 1);
    g_assert_cmpint(tog_level[g], ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-k3-pvu/resets", test_resets);
    g_test_add_func("/ti-k3-pvu/masks", test_masks);
    g_test_add_func("/ti-k3-pvu/translate", test_translate);
    g_test_add_func("/ti-k3-pvu/pass", test_pass);
    g_test_add_func("/ti-k3-pvu/select", test_select);
    g_test_add_func("/ti-k3-pvu/page-sizes", test_page_sizes);
    g_test_add_func("/ti-k3-pvu/chain", test_chain);
    g_test_add_func("/ti-k3-pvu/perm", test_perm);
    g_test_add_func("/ti-k3-pvu/secure", test_secure);
    g_test_add_func("/ti-k3-pvu/log", test_log);
    g_test_add_func("/ti-k3-pvu/log-disable", test_log_disable);
    g_test_add_func("/ti-k3-pvu/gasket", test_gasket);
    return g_test_run();
}
