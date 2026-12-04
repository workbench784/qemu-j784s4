/*
 * qtest for the J784S4 BCDMA CSI registers (hw/misc/ti-j784s4-bcdma-csi.c):
 * every register of workbook sheet 164_NAVSS0_BCDMA_0 in the table
 * j784s4-bcdma-regs.h (generated from the
 * register workbook) on the physical window, the 16
 * VIRT_ALIAS_n copies and the ALIAS64K windows; the behaviours the docs
 * table claims that need no frame source (the frame-source ones are in
 * tests/qtest/j784s4-csi2-test.c).
 *
 * Copies (TRM SPRUJ52E 2.1): VIRT_ALIAS_n at 0x4B00000000 + 0x10000000 n
 * + (base - 0x30000000), the 7 base regions; ALIAS64K at 0x4A00000000 +
 * 16 (base - 0x30000000), the 6 regions but GCFG, index j at 16 times
 * the base stride, its registers at their base offsets (a reading, its
 * HW-VERIFY in the model; the sheet's j = 0 instances agree, e.g.
 * RINGRT_RDB_j at 0x4A5E001010); CRED only at its base.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "j784s4-bcdma-regs.h"

enum { C_BASE, C_V0, C_A64K = C_V0 + 16, C_NUM };

#define PSIL_TO     0x311a0010ULL
#define RCH_THREAD  0x68
#define TCH_THREAD  0x68
#define RT_CTL      0x000
#define RT_PEER(n)  (0x200 + 4 * (n))
#define RT_STATUS0  0x040
#define RT_STATUS1  0x044
#define RT_PEER8    0x220
#define RT_PCNT     0x400
#define RT_BCNT     0x408
#define RT_SBCNT    0x410
#define RING_BA_LO  0x40
#define RING_BA_HI  0x44
#define RING_SIZE   0x48
#define RR_FDB      0x10
#define RR_FOCC     0x18
#define RR_RDB      0x1010
#define RR_ROCC     0x1018
#define CTL_EN      BIT(31)
#define CTL_TDOWN   BIT(30)
#define CTL_PAUSE   BIT(29)
#define CTL_FTDOWN  BIT(28)
#define RT_SWTRIG   0x008
#define TCH_TCFG    0x000
#define TCH_ST_SCHED 0x080
#define DDR         0x80000000ULL

static bool has_copy(int region, int copy)
{
    if (region == BQ_CRED) {
        return copy == C_BASE;
    }
    return region != BQ_GCFG || copy != C_A64K;
}

/* The address of offset @off of index @j of @region in copy @copy */
static uint64_t bq_addr(int copy, int region, uint32_t j, uint32_t off)
{
    uint64_t base = bcdma_qregion[region].base;
    uint64_t o = (uint64_t)bcdma_qregion[region].stride * j + off;

    if (copy == C_BASE) {
        return base + o;
    }
    if (copy == C_A64K) {
        return 0x4a00000000ULL + 16 * (base - 0x30000000) +
               16ULL * bcdma_qregion[region].stride * j + off;
    }
    return 0x4b00000000ULL + 0x10000000ULL * (copy - C_V0) +
           (base - 0x30000000) + o;
}

/* STDATA_j_k: 32 words k from the table's offset */
static int words(const BcdmaQReg *r)
{
    return strstr(r->name, "STDATA") ? 32 : 1;
}

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/* Every register, index and word at its reset, in every copy. */
static void test_resets(void)
{
    QTestState *q = start();

    for (int c = 0; c < C_NUM; c++) {
        for (size_t i = 0; i < ARRAY_SIZE(bcdma_qregs); i++) {
            const BcdmaQReg *r = &bcdma_qregs[i];

            if (!has_copy(r->region, c)) {
                continue;
            }
            for (uint32_t j = 0; j < bcdma_qregion[r->region].count; j++) {
                for (int k = 0; k < words(r); k++) {
                    uint64_t a = bq_addr(c, r->region, j, r->off + 4 * k);
                    uint32_t v = qtest_readl(q, a);

                    if (v != r->reset) {
                        g_test_message("%s[%u] copy %d @0x%" PRIx64
                                       ": 0x%08x, reset 0x%08x", r->name, j,
                                       c, a, v, r->reset);
                    }
                    g_assert_cmphex(v, ==, r->reset);
                }
            }
        }
        /*
         * the RCHANRT/TCHANRT_PEERn reads of unpaired channels timed out:
         * TOUT clear for the next copy's PSIL_TO
         */
        g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);
        qtest_writel(q, PSIL_TO, 0x400);
    }
    qtest_quit(q);
}

/* Registers whose writes act (tested below) rather than store */
static bool acts(const BcdmaQReg *r)
{
    static const char *const act[] = {
        "RT_CTL", "RT_PEER8", "RT_PCNT", "RT_BCNT", "RT_SBCNT", "RT_SWTRIG",
        "RINGRT_FDB", "RINGRT_RDB",
    };

    for (size_t i = 0; i < ARRAY_SIZE(act); i++) {
        if (g_str_has_suffix(r->name, act[i])) {
            return true;
        }
    }
    /*
     * the paired thread's registers, through RCHAN_THREAD (/peer) and
     * TCHAN_THREAD (/tx-peer)
     */
    return g_str_has_prefix(r->name, "RCHANRT_PEER") ||
           g_str_has_prefix(r->name, "TCHANRT_PEER");
}

/* Read back in the base window, VIRT_ALIAS_7 and ALIAS64K */
static void check_all(QTestState *q, int region, uint32_t j, uint32_t off,
                      uint32_t want, const char *name)
{
    static const int copies[] = { C_BASE, C_V0 + 7, C_A64K };

    for (size_t i = 0; i < ARRAY_SIZE(copies); i++) {
        int c = copies[i];

        if (has_copy(region, c)) {
            uint64_t a = bq_addr(c, region, j, off);
            uint32_t v = qtest_readl(q, a);

            if (v != want) {
                g_test_message("%s[%u] copy %d @0x%" PRIx64 ": 0x%08x, "
                               "expected 0x%08x", name, j, c, a, v, want);
            }
            g_assert_cmphex(v, ==, want);
        }
    }
}

/*
 * Write masks: ones then zeros, written through VIRT_ALIAS_7 (CRED: its
 * base), read back in the base window, VIRT_ALIAS_7 and ALIAS64K (the
 * reset test reads every copy): the R/W bits take the value, the
 * read-only bits keep their reset, write-only and reserved bits read 0.
 */
static void test_masks(void)
{
    QTestState *q = start();

    for (size_t i = 0; i < ARRAY_SIZE(bcdma_qregs); i++) {
        const BcdmaQReg *r = &bcdma_qregs[i];
        int wc = r->region == BQ_CRED ? C_BASE : C_V0 + 7;

        if (acts(r)) {
            continue;
        }
        for (uint32_t j = 0; j < bcdma_qregion[r->region].count; j++) {
            for (int k = 0; k < words(r); k++) {
                uint32_t off = r->off + 4 * k;

                qtest_writel(q, bq_addr(wc, r->region, j, off), 0xffffffff);
                check_all(q, r->region, j, off,
                          (r->reset & ~r->rw) | r->rw, r->name);
                qtest_writel(q, bq_addr(wc, r->region, j, off), 0);
                check_all(q, r->region, j, off, r->reset & ~r->rw, r->name);
            }
        }
    }
    qtest_quit(q);
}

/*
 * ALIAS64K: the rest of an index's window holds nothing (reads 0, a
 * write changes no register); ring j's forward and reverse registers at
 * 0x20000 j + their base offsets.  STATUS0 TRING_PEND / RRING_PEND (bit
 * 31): the channel's forward ring holds entries (ring j for tchan j,
 * 16 + j for rchan j).
 */
static void test_alias64k(void)
{
    QTestState *q = start();
    uint64_t trt0 = bq_addr(C_BASE, BQ_TCHANRT, 0, 0);
    uint64_t rrt0 = bq_addr(C_BASE, BQ_RCHANRT, 0, 0);

    g_assert_cmphex(qtest_readl(q, 0x4a58401070), ==, 0x200);  /* tchan 1 */
    g_assert_cmphex(qtest_readl(q, 0x4a58400100), ==, 0);
    qtest_writel(q, 0x4a58400100, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, 0x4a58400100), ==, 0);
    g_assert_cmphex(qtest_readl(q, 0x35840100), ==, 0x000a0400);
    g_assert_cmphex(qtest_readl(q, 0x4a58810000), ==, 0x000a0400); /* 16 */
    qtest_writel(q, 0x35900248, 8);                            /* ring 2 */
    g_assert_cmphex(qtest_readl(q, 0x4a59002048), ==, 0x21000008);
    g_assert_cmphex(qtest_readl(q, 0x4a5c001000), ==, 0);
    g_assert_cmphex(qtest_readl(q, 0x4a5e002018), ==, 0);

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 0, RING_SIZE), 8);
    qtest_writel(q, 0x4a5e000000 + RR_FDB, 2);                 /* ring 0 */
    g_assert_cmphex(qtest_readl(q, 0x35e00000 + RR_FOCC), ==, 2);
    g_assert_cmphex(qtest_readl(q, trt0 + RT_STATUS0), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, 0x4a5c000000 + RT_STATUS0), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, bq_addr(C_V0 + 3, BQ_TCHANRT, 0,
                                           RT_STATUS0)), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, rrt0 + RT_STATUS0), ==, 0);
    qtest_writel(q, 0x4a5e000000 + RR_FDB, 0xfe);              /* -2 */
    g_assert_cmphex(qtest_readl(q, trt0 + RT_STATUS0), ==, 0);

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 16, RING_SIZE), 8);
    qtest_writel(q, bq_addr(C_BASE, BQ_RINGRT, 16, RR_FDB), 1);
    g_assert_cmphex(qtest_readl(q, rrt0 + RT_STATUS0), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, trt0 + RT_STATUS0), ==, 0);

    /* ring 0's reverse registers: a teardown marker read and acked */
    qtest_writel(q, trt0 + RT_CTL, CTL_EN);
    qtest_writel(q, trt0 + RT_CTL, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, 0x4a5e000000 + RR_ROCC), ==, BIT(31));
    qtest_writel(q, 0x4a5e000000 + RR_RDB, BIT(31));
    g_assert_cmphex(qtest_readl(q, 0x35e00000 + RR_ROCC), ==, 0);
    qtest_quit(q);
}

/*
 * RING_BA_LO, RING_BA_HI and RING_SIZE: each write resets the ring's
 * occupancies; the doorbells add a signed ENTRY_CNT, limited to 0..SIZE.
 */
static void test_ring(void)
{
    static const uint32_t reg[] = { RING_BA_LO, RING_BA_HI, RING_SIZE };
    QTestState *q = start();
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 5, 0);

    for (size_t i = 0; i < ARRAY_SIZE(reg); i++) {
        qtest_writel(q, bq_addr(C_BASE, BQ_RING, 5, RING_SIZE), 8);
        qtest_writel(q, rr + RR_FDB, 3);
        qtest_writel(q, rr + RR_RDB, 2);
        g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 3);
        g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 2);
        qtest_writel(q, bq_addr(C_V0 + 9, BQ_RING, 5, reg[i]),
                     reg[i] == RING_SIZE ? 8 : 0);
        g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 0);
        g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    }
    qtest_writel(q, rr + RR_FDB, 0xff);                         /* -1 */
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 0);
    qtest_writel(q, rr + RR_FDB, 9);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 8);
    qtest_writel(q, rr + RR_RDB, 0x7f);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 8);
    qtest_writel(q, rr + RR_RDB, 0xfd);                         /* -3 */
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 5);
    qtest_quit(q);
}

/* PCNT, BCNT, SBCNT (R/WTD): a write subtracts the value. */
static void test_counters(void)
{
    static const uint32_t reg[] = { RT_PCNT, RT_BCNT, RT_SBCNT };
    QTestState *q = start();

    for (int rx = 0; rx < 2; rx++) {
        int region = rx ? BQ_RCHANRT : BQ_TCHANRT;
        uint32_t j = rx ? 31 : 15;

        for (size_t i = 0; i < ARRAY_SIZE(reg); i++) {
            qtest_writel(q, bq_addr(C_BASE, region, j, reg[i]), 5);
            g_assert_cmphex(qtest_readl(q, bq_addr(C_A64K, region, j,
                                                   reg[i])), ==, 0xfffffffb);
            qtest_writel(q, bq_addr(C_V0 + 15, region, j, reg[i]),
                         0xfffffff0);
            g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, region, j,
                                                   reg[i])), ==, 0xb);
        }
    }
    qtest_quit(q);
}

/*
 * TRM 10.1.3.27 (split Tx) and 10.1.3.32 (split Rx) teardown, graceful
 * and forced: "the channel state and counters are reset".  On tchans 12
 * (graceful) and 13 (forced) and rchans 20 and 21 (rings 36, 37), with
 * no descriptor held, so the teardown completes at once: PCNT, BCNT and
 * SBCNT, set to 0xfffffffb by a write of 5 (R/WTD), read 0 once the
 * reverse ring shows TDOWN_COMPLETE; a channel not torn down keeps them.
 */
static void test_tdown_counters(void)
{
    static const uint32_t reg[] = { RT_PCNT, RT_BCNT, RT_SBCNT };
    QTestState *q = start();

    for (int rx = 0; rx < 2; rx++) {
        int region = rx ? BQ_RCHANRT : BQ_TCHANRT;

        for (int forced = 0; forced < 2; forced++) {
            uint32_t j = (rx ? 20 : 12) + forced;
            uint32_t ring = rx ? 16 + j : j;
            uint64_t rt = bq_addr(C_BASE, region, j, 0);
            uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, ring, 0);
            uint64_t other = bq_addr(C_BASE, region, j + 2, 0);

            for (size_t i = 0; i < ARRAY_SIZE(reg); i++) {
                qtest_writel(q, rt + reg[i], 5);
                qtest_writel(q, other + reg[i], 5);
                g_assert_cmphex(qtest_readl(q, rt + reg[i]), ==,
                                0xfffffffb);
            }
            qtest_writel(q, rt + RT_CTL, CTL_EN);
            qtest_writel(q, rt + RT_CTL, CTL_EN | CTL_TDOWN |
                         (forced ? CTL_FTDOWN : 0));
            g_assert_cmphex(qtest_readl(q, rt + RT_CTL) & CTL_EN, ==, 0);
            g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, BIT(31));
            for (size_t i = 0; i < ARRAY_SIZE(reg); i++) {
                g_assert_cmphex(qtest_readl(q, rt + reg[i]), ==, 0);
                g_assert_cmphex(qtest_readl(q, other + reg[i]), ==,
                                0xfffffffb);
            }
            qtest_writel(q, rr + RR_RDB, BIT(31));
        }
    }
    qtest_quit(q);
}

/*
 * CTL: EN, TDOWN, PAUSE R/W; a teardown with EN completes at once: EN
 * clears, TX_TEARDOWN stays, FORCED_TEARDOWN reads 0, the reverse ring
 * gets ROCC.TDOWN_COMPLETE.  PEER8 ENABLE with TEARDOWN: the peer's
 * teardown, answered at once (both bits clear, the channel torn down);
 * tchan 3 named CSI_TX_IF0 thread 0xc903 first (PEERn need a peer).
 */
static void test_ctl(void)
{
    QTestState *q = start();
    uint64_t t2 = bq_addr(C_BASE, BQ_TCHANRT, 2, 0);
    uint64_t t3 = bq_addr(C_BASE, BQ_TCHANRT, 3, 0);
    uint64_t r2 = bq_addr(C_BASE, BQ_RINGRT, 2, 0);
    uint64_t r3 = bq_addr(C_BASE, BQ_RINGRT, 3, 0);

    qtest_writel(q, t2 + RT_CTL, CTL_EN);
    g_assert_cmphex(qtest_readl(q, t2 + RT_CTL), ==, CTL_EN);
    qtest_writel(q, t2 + RT_CTL, CTL_EN | CTL_PAUSE);
    g_assert_cmphex(qtest_readl(q, t2 + RT_CTL), ==, CTL_EN | CTL_PAUSE);
    qtest_writel(q, t2 + RT_CTL, CTL_EN);
    g_assert_cmphex(qtest_readl(q, r2 + RR_ROCC), ==, 0);
    qtest_writel(q, t2 + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(q, t2 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, r2 + RR_ROCC), ==, BIT(31));
    qtest_writel(q, r2 + RR_RDB, BIT(31));
    g_assert_cmphex(qtest_readl(q, r2 + RR_ROCC), ==, 0);

    qtest_writel(q, t3 + RT_CTL, CTL_EN);
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 3, TCH_THREAD), 0xc903);
    qtest_writel(q, t3 + RT_PEER8, BIT(31));
    g_assert_cmphex(qtest_readl(q, t3 + RT_PEER8), ==, BIT(31));
    qtest_writel(q, t3 + RT_PEER8, BIT(31) | BIT(30));
    g_assert_cmphex(qtest_readl(q, t3 + RT_PEER8), ==, 0);
    g_assert_cmphex(qtest_readl(q, t3 + RT_CTL) & CTL_EN, ==, 0);
    g_assert_cmphex(qtest_readl(q, r3 + RR_ROCC), ==, BIT(31));
    qtest_quit(q);
}

/*
 * RCHAN_THREAD_j and RCHANRT_PEER0-15: the PEERn of an rchan are the
 * realtime registers 0x400 + n of the CSI_RX_IF thread its THREAD_ID
 * names (0x4940-0x499f), kept by the thread: another rchan naming it
 * sees them, one naming another thread does not.  Naming no such
 * thread: reads 0, the write dropped, GCFG PSIL_TO.TOUT set (R/W, cleared
 * by software).  PEER8 ENABLE with TEARDOWN: the thread's teardown,
 * answered at once, tearing down the rchan the thread sends to.
 */
static void test_peer(void)
{
    QTestState *q = start();
    uint64_t r4 = bq_addr(C_BASE, BQ_RCHANRT, 4, 0);
    uint64_t r9 = bq_addr(C_BASE, BQ_RCHANRT, 9, 0);
    uint64_t rr25 = bq_addr(C_BASE, BQ_RINGRT, 16 + 9, 0);

    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);
    g_assert_cmphex(qtest_readl(q, r4 + RT_PEER(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);
    qtest_writel(q, PSIL_TO, 0x400);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);
    qtest_writel(q, r4 + RT_PEER(3), 0x1234);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);
    qtest_writel(q, PSIL_TO, 0x400);

    /* rchan 4 names CSI_RX_IF0 context 5 */
    qtest_writel(q, bq_addr(C_V0 + 2, BQ_RCHAN, 4, RCH_THREAD), 0x4945);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_RCHAN, 4, RCH_THREAD)),
                    ==, 0x4945);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_A64K, BQ_RCHAN, 4, RCH_THREAD)),
                    ==, 0x4945);
    g_assert_cmphex(qtest_readl(q, r4 + RT_PEER(3)), ==, 0);   /* dropped */
    for (int n = 0; n < 16; n++) {
        if (n != 8) {
            qtest_writel(q, r4 + RT_PEER(n), 0xa5000000 | n);
        }
    }
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(q, bq_addr(C_A64K, BQ_RCHANRT, 4,
                                               RT_PEER(n))), ==,
                        n == 8 ? 0 : 0xa5000000 | n);
    }
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);

    /* the thread's registers: rchan 9 naming it sees them */
    qtest_writel(q, bq_addr(C_BASE, BQ_RCHAN, 9, RCH_THREAD), 0x4945);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_V0 + 5, BQ_RCHANRT, 9,
                                           RT_PEER(15))), ==, 0xa500000f);
    /* rchan 4 now names another thread: its registers at reset */
    qtest_writel(q, bq_addr(C_BASE, BQ_RCHAN, 4, RCH_THREAD), 0x4946);
    g_assert_cmphex(qtest_readl(q, r4 + RT_PEER(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, r9 + RT_PEER(0)), ==, 0xa5000000);

    /*
     * PEER8 of thread 0x4945 through rchan 9: ENABLE stored; ENABLE with
     * TEARDOWN answered at once, rchan 9 torn down
     */
    qtest_writel(q, r9 + RT_CTL, CTL_EN);
    qtest_writel(q, r9 + RT_PEER8, BIT(31));
    g_assert_cmphex(qtest_readl(q, r9 + RT_PEER8), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, r4 + RT_PEER8), ==, 0);
    qtest_writel(q, r9 + RT_PEER8, BIT(31) | BIT(30));
    g_assert_cmphex(qtest_readl(q, r9 + RT_PEER8), ==, 0);
    g_assert_cmphex(qtest_readl(q, r9 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr25 + RR_ROCC), ==, BIT(31));

    /* THREAD_ID is 15:0; the thread's registers back to reset with it */
    qtest_writel(q, bq_addr(C_BASE, BQ_RCHAN, 9, RCH_THREAD), 0xffff4945);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_RCHAN, 9, RCH_THREAD)),
                    ==, 0x4945);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_RCHAN, 9, RCH_THREAD)),
                    ==, 0);
    qtest_writel(q, bq_addr(C_BASE, BQ_RCHAN, 9, RCH_THREAD), 0x4945);
    g_assert_cmphex(qtest_readl(q, r9 + RT_PEER(0)), ==, 0);
    qtest_quit(q);
}

/*
 * TCHAN_THREAD_j and TCHANRT_PEER0-15: the PEERn of a tchan are the
 * realtime registers 0x400 + n of the CSI_TX_IF destination thread its
 * THREAD_ID names (0xc900-0xc93f, TRM 10.2.9.2.4), kept by the thread:
 * another tchan naming it sees them, one naming another thread does
 * not.  Naming no such thread (0, or an rchan's CSI_RX_IF thread):
 * reads 0, the write dropped, GCFG PSIL_TO.TOUT set.  PEER8 ENABLE with
 * TEARDOWN: answered at once, the tchan torn down; unpaired: dropped,
 * the tchan stays enabled.
 */
static void tx_settle(QTestState *q);

/*
 * TCHAN_TCFG TX_TDTYPE (bit 9, sheet 165): 0, a graceful teardown of an
 * idle tchan completes at once, its CSI_TX_IF thread left enabled; 1,
 * the completion waits for the thread's answer: answered at once while
 * the thread's PEER8 ENABLE is set (ENABLE then reads 0); with the
 * thread not enabled the tchan stays at TDOWN | EN, no TDOWN_COMPLETE,
 * until the thread is enabled.  A forced teardown does not wait.
 */
static void test_tx_tdtype(void)
{
    QTestState *q = start();
    uint64_t tc = bq_addr(C_BASE, BQ_TCHAN, 7, 0);
    uint64_t t7 = bq_addr(C_BASE, BQ_TCHANRT, 7, 0);
    uint64_t rr7 = bq_addr(C_BASE, BQ_RINGRT, 7, 0);

    qtest_writel(q, tc + TCH_THREAD, 0xc907);
    /* TX_TDTYPE 0: at once, the thread stays enabled */
    qtest_writel(q, t7 + RT_PEER8, BIT(31));
    qtest_writel(q, t7 + RT_CTL, CTL_EN);
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, t7 + RT_PEER8), ==, BIT(31));
    qtest_writel(q, rr7 + RR_RDB, BIT(31));

    /* TX_TDTYPE 1, thread enabled: answered, its ENABLE cleared */
    qtest_writel(q, tc + TCH_TCFG, 0x000a0400 | BIT(9));
    g_assert_cmphex(qtest_readl(q, tc + TCH_TCFG), ==, 0x000a0600);
    qtest_writel(q, t7 + RT_CTL, CTL_EN);
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, t7 + RT_PEER8), ==, 0);
    qtest_writel(q, rr7 + RR_RDB, BIT(31));

    /* TX_TDTYPE 1, thread not enabled: pending until it is */
    qtest_writel(q, t7 + RT_CTL, CTL_EN);
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, 0);
    qtest_writel(q, t7 + RT_PEER8, BIT(31));
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, t7 + RT_PEER8), ==, 0);
    qtest_writel(q, rr7 + RR_RDB, BIT(31));

    /* a forced teardown does not wait for the thread */
    qtest_writel(q, t7 + RT_CTL, CTL_EN);
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, BIT(31));
    qtest_quit(q);
}

static void test_tx_peer(void)
{
    QTestState *q = start();
    uint64_t t5 = bq_addr(C_BASE, BQ_TCHANRT, 5, 0);
    uint64_t t12 = bq_addr(C_BASE, BQ_TCHANRT, 12, 0);
    uint64_t rr12 = bq_addr(C_BASE, BQ_RINGRT, 12, 0);

    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);
    g_assert_cmphex(qtest_readl(q, t5 + RT_PEER(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);
    qtest_writel(q, PSIL_TO, 0x400);
    qtest_writel(q, t5 + RT_PEER(3), 0x1234);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);
    qtest_writel(q, PSIL_TO, 0x400);
    /* a CSI_RX_IF thread is no tchan's peer */
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 5, TCH_THREAD), 0x4945);
    g_assert_cmphex(qtest_readl(q, t5 + RT_PEER(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);
    qtest_writel(q, PSIL_TO, 0x400);

    /* tchan 5 names CSI_TX_IF1 thread 0xc925 */
    qtest_writel(q, bq_addr(C_V0 + 3, BQ_TCHAN, 5, TCH_THREAD), 0xc925);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_TCHAN, 5, TCH_THREAD)),
                    ==, 0xc925);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_A64K, BQ_TCHAN, 5, TCH_THREAD)),
                    ==, 0xc925);
    g_assert_cmphex(qtest_readl(q, t5 + RT_PEER(3)), ==, 0);   /* dropped */
    for (int n = 0; n < 16; n++) {
        if (n != 8) {
            qtest_writel(q, t5 + RT_PEER(n), 0x5a000000 | n);
        }
    }
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(q, bq_addr(C_A64K, BQ_TCHANRT, 5,
                                               RT_PEER(n))), ==,
                        n == 8 ? 0 : 0x5a000000 | n);
    }
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);

    /* the thread's registers: tchan 12 naming it sees them */
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 12, TCH_THREAD), 0xc925);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_V0 + 9, BQ_TCHANRT, 12,
                                           RT_PEER(15))), ==, 0x5a00000f);
    /* tchan 5 now names another thread: its registers at reset */
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 5, TCH_THREAD), 0xc900);
    g_assert_cmphex(qtest_readl(q, t5 + RT_PEER(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, t12 + RT_PEER(0)), ==, 0x5a000000);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);

    /* PEER8 through tchan 12: ENABLE stored; with TEARDOWN answered */
    qtest_writel(q, t12 + RT_CTL, CTL_EN);
    qtest_writel(q, t12 + RT_PEER8, BIT(31));
    g_assert_cmphex(qtest_readl(q, t12 + RT_PEER8), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, t5 + RT_PEER8), ==, 0);
    qtest_writel(q, t12 + RT_PEER8, BIT(31) | BIT(30));
    g_assert_cmphex(qtest_readl(q, t12 + RT_PEER8), ==, 0);
    /*
     * TX_ENABLE clears; TX_TEARDOWN is software's request bit (sheet 165
     * TCHANRT_CTL: "Setting this bit will request the channel to be torn
     * down"), not set by the peer's teardown (an rchan's RX_TEARDOWN is)
     */
    g_assert_cmphex(qtest_readl(q, t12 + RT_CTL), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr12 + RR_ROCC), ==, BIT(31));

    /* unpaired: the teardown request goes nowhere, the tchan runs on */
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 12, TCH_THREAD), 0);
    qtest_writel(q, rr12 + RR_RDB, BIT(31));
    qtest_writel(q, t12 + RT_CTL, CTL_EN);
    qtest_writel(q, t12 + RT_PEER8, BIT(31) | BIT(30));
    g_assert_cmphex(qtest_readl(q, t12 + RT_CTL), ==, CTL_EN);
    g_assert_cmphex(qtest_readl(q, rr12 + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, BIT(31) | 0x400);

    /* THREAD_ID is 15:0; the thread's registers back to reset with it */
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 12, TCH_THREAD), 0xffffc925);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_TCHAN, 12, TCH_THREAD)),
                    ==, 0xc925);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_TCHAN, 12, TCH_THREAD)),
                    ==, 0);
    g_assert_cmphex(qtest_readl(q, PSIL_TO), ==, 0x400);
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 12, TCH_THREAD), 0xc925);
    g_assert_cmphex(qtest_readl(q, t12 + RT_PEER(0)), ==, 0);
    qtest_quit(q);
}

/* A one-TR descriptor (TR type 1 layout, 32-byte records) at @d */
static void tx_desc(QTestState *q, uint64_t d, uint32_t flags, uint16_t icnt0,
                    uint16_t icnt1, uint64_t addr)
{
    qtest_writel(q, d, 3U << 30);               /* TR descriptor, 1 TR */
    qtest_writel(q, d + 4, 1U << 24);           /* 32-byte records */
    qtest_writel(q, d + 0x20, flags);
    qtest_writew(q, d + 0x24, icnt0);
    qtest_writew(q, d + 0x26, icnt1);
    qtest_writeq(q, d + 0x28, addr);
    qtest_writel(q, d + 0x30, icnt0);           /* DIM1 */
    qtest_writel(q, d + 0x40, 0xffffffff);      /* its response word */
}

/* @addr reads @want within 0.5 s (the TR engine runs in a bottom half) */
static void tx_wait(QTestState *q, uint64_t addr, uint32_t want)
{
    for (int i = 0; i < 500 && qtest_readl(q, addr) != want; i++) {
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(q, addr), ==, want);
}

/* Let a scheduled bottom half run before a "nothing happened" check */
static void tx_settle(QTestState *q)
{
    g_usleep(20000);
    qtest_readl(q, PSIL_TO);
}

/*
 * The tchans' TR engine (hw/misc/ti-j784s4-bcdma-csi.c bc_tx_run()) on
 * tchan 4, ring 4 in DDR, paired with CSI_TX_IF0 thread 0xc904:
 *  - a descriptor waits while the peer's PEER8 ENABLE is clear, then
 *    runs: a type 1 TR of 64 x 2 bytes: BCNT/SBCNT 128, PCNT 1, the
 *    descriptor in the reverse ring (FOCC 0, ROCC 1), response 0;
 *  - ICNT0 0: response 03h (SUBMISSION_ERR), TX_ERROR set, cleared by a
 *    CTL write with bit 0 clear; type 15: 04h (UNSUPPORTED TR_TYPE);
 *    a source in a hole (0x800): 91h, the bytes still counted;
 *  - TRIGGER0 = global trigger 0, type whole TR: the TR waits for a
 *    TCHANRT_SWTRIG write (bit 0);
 *  - TCFG TX_PAUSE_ON_ERR: an error TR pauses the channel after its
 *    descriptor, the next one waits until CTL is written without PAUSE;
 *  - a graceful teardown with a descriptor held (waiting for its
 *    trigger) completes after it; a forced one returns it unfinished.
 */
/*
 * TCHAN_TCFG TX_NOTDPKT (bit 8, sheet 165) suppresses the teardown
 * packet to the CSI_TX_IF thread.  With TX_TDTYPE 1 the thread then
 * never answers: a graceful teardown stays at TDOWN | EN, no
 * TDOWN_COMPLETE, the thread left enabled, until a forced teardown.
 * With TX_TDTYPE 0 the teardown completes at once as before.
 */
static void test_tx_notdpkt(void)
{
    QTestState *q = start();
    uint64_t tc = bq_addr(C_BASE, BQ_TCHAN, 7, 0);
    uint64_t t7 = bq_addr(C_BASE, BQ_TCHANRT, 7, 0);
    uint64_t rr7 = bq_addr(C_BASE, BQ_RINGRT, 7, 0);

    qtest_writel(q, tc + TCH_THREAD, 0xc907);
    qtest_writel(q, t7 + RT_PEER8, BIT(31));

    /* TX_TDTYPE 0, TX_NOTDPKT 1: at once */
    qtest_writel(q, tc + TCH_TCFG, 0x000a0400 | BIT(8));
    g_assert_cmphex(qtest_readl(q, tc + TCH_TCFG), ==, 0x000a0500);
    qtest_writel(q, t7 + RT_CTL, CTL_EN);
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, BIT(31));
    qtest_writel(q, rr7 + RR_RDB, BIT(31));

    /* TX_TDTYPE 1, TX_NOTDPKT 1, thread enabled: no answer */
    qtest_writel(q, tc + TCH_TCFG, 0x000a0400 | BIT(9) | BIT(8));
    g_assert_cmphex(qtest_readl(q, tc + TCH_TCFG), ==, 0x000a0700);
    qtest_writel(q, t7 + RT_CTL, CTL_EN);
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, t7 + RT_PEER8), ==, BIT(31));

    /* a forced teardown ends it */
    qtest_writel(q, t7 + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(q, t7 + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(q, rr7 + RR_ROCC), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, t7 + RT_PEER8), ==, BIT(31));
    qtest_quit(q);
}

static void test_tx_run(void)
{
    QTestState *q = start();
    uint64_t tc = bq_addr(C_BASE, BQ_TCHAN, 4, 0);
    uint64_t rt = bq_addr(C_BASE, BQ_TCHANRT, 4, 0);
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 4, 0);
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;
    uint8_t pat[128];
    uint32_t push = 0;

    for (size_t i = 0; i < sizeof(pat); i++) {
        pat[i] = i;
    }
    qtest_memwrite(q, src, pat, sizeof(pat));
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 4, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 4, RING_SIZE), 8);
    qtest_writel(q, tc + TCH_THREAD, 0xc904);

#define TX_PUSH(desc) do { \
        qtest_writeq(q, ring + 8 * (push++ % 8), (desc)); \
        qtest_writel(q, rr + RR_FDB, 1); \
    } while (0)

    /* held while the peer is disabled */
    tx_desc(q, d, 1, 64, 2, src);
    TX_PUSH(d);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, BIT(31));
    qtest_writel(q, rt + RT_PEER8, BIT(31));
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 128);
    g_assert_cmphex(qtest_readl(q, rt + RT_SBCNT), ==, 128);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, 0);
    qtest_writel(q, rr + RR_RDB, 0xff);                         /* pop */

    /* TR errors: response code, TX_ERROR */
    tx_desc(q, d, 1, 0, 2, src);
    TX_PUSH(d);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0x03);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN | 1);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN);
    qtest_writel(q, rr + RR_RDB, 0xff);
    tx_desc(q, d, 0xf, 64, 1, src);
    TX_PUSH(d);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0x04);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN | 1);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    qtest_writel(q, rr + RR_RDB, 0xff);
    tx_desc(q, d, 1, 64, 1, 0x800);
    TX_PUSH(d);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0x91);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 128 + 64);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 4);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    qtest_writel(q, rr + RR_RDB, 0xff);

    /* TRIGGER0 global 0, whole TR: waits for SWTRIG */
    tx_desc(q, d, 1 | (1 << 8) | (3 << 10), 64, 2, src);
    TX_PUSH(d);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 128 + 64);
    qtest_writel(q, rt + RT_SWTRIG, 1);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 2 * 128 + 64);
    qtest_writel(q, rr + RR_RDB, 0xff);

    /* TX_PAUSE_ON_ERR: the next descriptor waits for the host */
    qtest_writel(q, tc + TCH_TCFG, BIT(31));
    tx_desc(q, d, 1, 0, 1, src);
    tx_desc(q, d + 0x100, 1, 64, 1, src);
    TX_PUSH(d);
    TX_PUSH(d + 0x100);
    tx_wait(q, rr + RR_ROCC, 1);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN | CTL_PAUSE | 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 1);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    tx_wait(q, rr + RR_ROCC, 2);
    g_assert_cmphex(qtest_readl(q, d + 0x140), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN);
    qtest_writel(q, rr + RR_RDB, 0xfe);
    qtest_writel(q, tc + TCH_TCFG, 0);

    /* graceful teardown: the held descriptor finishes first */
    tx_desc(q, d, 1 | (1 << 8) | (3 << 10), 64, 1, src);
    TX_PUSH(d);
    tx_settle(q);
    qtest_writel(q, rt + RT_CTL, CTL_EN | CTL_TDOWN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL) & CTL_EN, ==, CTL_EN);
    qtest_writel(q, rt + RT_SWTRIG, 1);
    tx_wait(q, rr + RR_ROCC, BIT(31) | 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL) & CTL_EN, ==, 0);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    qtest_writel(q, rr + RR_RDB, BIT(31) | 0xff);

    /* forced teardown: returned unfinished at once */
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    tx_desc(q, d, 1 | (1 << 8) | (3 << 10), 64, 1, src);
    TX_PUSH(d);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    qtest_writel(q, rt + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, BIT(31) | 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0xffffffff);
    /* the teardown resets the counters (10.1.3.27): /tdown-counters */
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 0);
#undef TX_PUSH
    qtest_quit(q);
}

/*
 * TCFG TX_PAUSE_ON_ERR (sheet 165: "Channel will pause and wait for SW
 * to investigate and un-pause the channel"; TRM Table 10-97: pause
 * selectable, just that TR) inside a descriptor: tchan 6's two-TR
 * descriptor, TR 0 ICNT0 0: response 03h, TX_ERROR and PAUSE set, the
 * channel stops after TR 0 (TR 1 unrun, no bytes, the descriptor held:
 * STATUS0 BUSY, ROCC 0); CTL written without PAUSE: TR 1 runs (64
 * bytes, response 0) and the descriptor completes.
 */
static void test_tx_pause_tr(void)
{
    QTestState *q = start();
    uint64_t tc = bq_addr(C_BASE, BQ_TCHAN, 6, 0);
    uint64_t rt = bq_addr(C_BASE, BQ_TCHANRT, 6, 0);
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 6, 0);
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 6, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 6, RING_SIZE), 8);
    qtest_writel(q, tc + TCH_THREAD, 0xc906);
    qtest_writel(q, tc + TCH_TCFG, BIT(31));            /* PAUSE_ON_ERR */

    tx_desc(q, d, 1, 0, 1, src);                        /* TR 0: ICNT0 0 */
    qtest_writel(q, d, (3U << 30) | 1);                 /* two TRs */
    qtest_writel(q, d + 0x40, 1);                       /* TR 1: type 1 */
    qtest_writew(q, d + 0x44, 64);
    qtest_writew(q, d + 0x46, 1);
    qtest_writeq(q, d + 0x48, src);
    qtest_writel(q, d + 0x50, 64);
    qtest_writel(q, d + 0x60, 0xffffffff);              /* responses */
    qtest_writel(q, d + 0x64, 0xffffffff);
    qtest_writel(q, rt + RT_PEER8, BIT(31));
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + RR_FDB, 1);
    tx_wait(q, rt + RT_CTL, CTL_EN | CTL_PAUSE | 1);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, d + 0x60), ==, 0x03);
    g_assert_cmphex(qtest_readl(q, d + 0x64), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, BIT(31) | BIT(25));

    qtest_writel(q, rt + RT_CTL, CTL_EN);               /* un-pause */
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x64), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 64);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL), ==, CTL_EN);
    qtest_quit(q);
}

/*
 * TCHANRT_STATUS0 BUSY (bit 25) and STATUS1 CHANNEL_BUSY (bit 6), and the
 * TR descriptor's reload (TRM 10.1.2.4.1 Table 10-42: reload count 28:20,
 * reload index 19:14; 1FFh reloads until a teardown) on tchan 5, ring 5,
 * CSI_TX_IF0 thread 0xc905:
 *  - a descriptor queued on a disabled channel: neither bit; enabled with
 *    the peer off (not taken): CHANNEL_BUSY only; taken and waiting for
 *    its trigger: both (and TRING_PEND: FOCC drops at completion);
 *    completed: neither;
 *  - reload count 2 from index 0: the one TR runs three times, one
 *    completion (PCNT + 1, BCNT + 3 x 64), response 0;
 *  - reload 1FFh, whole-TR trigger: one pass per SWTRIG and no
 *    completion; a graceful teardown ends it after the pass in progress
 *    (ROCC 80000001h), both busy bits clear.
 */
static void test_tx_reload(void)
{
    QTestState *q = start();
    uint64_t tc = bq_addr(C_BASE, BQ_TCHAN, 5, 0);
    uint64_t rt = bq_addr(C_BASE, BQ_TCHANRT, 5, 0);
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 5, 0);
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;
    uint32_t trig = 1 | (1 << 8) | (3 << 10);

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 5, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 5, RING_SIZE), 8);
    qtest_writel(q, tc + TCH_THREAD, 0xc905);

    /* the busy bits */
    tx_desc(q, d, trig, 64, 1, src);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + RR_FDB, 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS1), ==, 0);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS1), ==, BIT(6));
    qtest_writel(q, rt + RT_PEER8, BIT(31));
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, BIT(31) | BIT(25));
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS1), ==, BIT(6));
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    qtest_writel(q, rt + RT_SWTRIG, 1);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 64);
    qtest_writel(q, rr + RR_RDB, 0xff);

    /* reload count 2: three runs, one completion */
    tx_desc(q, d, 1, 64, 1, src);
    qtest_writel(q, d, (3U << 30) | (2 << 20));
    qtest_writeq(q, ring + 8, d);
    qtest_writel(q, rr + RR_FDB, 1);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 64 + 3 * 64);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 2);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    qtest_writel(q, rr + RR_RDB, 0xff);

    /* reload 1FFh: a pass per trigger until a graceful teardown */
    tx_desc(q, d, trig, 64, 1, src);
    qtest_writel(q, d, (3U << 30) | (0x1ffU << 20));
    qtest_writeq(q, ring + 16, d);
    qtest_writel(q, rr + RR_FDB, 1);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 256);
    for (uint32_t i = 1; i <= 3; i++) {
        qtest_writel(q, rt + RT_SWTRIG, 1);
        tx_wait(q, rt + RT_BCNT, 256 + 64 * i);
        tx_settle(q);
        g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
        g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==,
                        BIT(31) | BIT(25));
    }
    qtest_writel(q, rt + RT_CTL, CTL_EN | CTL_TDOWN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS1), ==, BIT(6));
    qtest_writel(q, rt + RT_SWTRIG, 1);
    tx_wait(q, rr + RR_ROCC, BIT(31) | 1);
    /* the teardown resets the counters (10.1.3.27): /tdown-counters */
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL) & CTL_EN, ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS1), ==, 0);
    qtest_quit(q);
}

/*
 * TCHANRT_SWTRIG and TCHANRT_STATUS1 act the same in every copy: tchan 6,
 * ring 6, CSI_TX_IF0 thread 0xc906; for each of VIRT_ALIAS_0-15 and
 * ALIAS64K a descriptor whose TR waits for global trigger 0: STATUS0
 * BUSY and STATUS1 CHANNEL_BUSY read through that copy while it waits,
 * a written 0 to that copy's SWTRIG triggers nothing, a written 1 runs
 * the TR (the descriptor in the reverse ring), then both busy bits clear
 * and SWTRIG (write-only) reads 0.  The base window: /tx-run, /tx-reload.
 */
static void test_tx_copies(void)
{
    QTestState *q = start();
    uint64_t rt = bq_addr(C_BASE, BQ_TCHANRT, 6, 0);
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 6, 0);
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;
    uint32_t trig = 1 | (1 << 8) | (3 << 10);

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 6, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 6, RING_SIZE), 8);
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 6, TCH_THREAD), 0xc906);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    qtest_writel(q, rt + RT_PEER8, BIT(31));

    for (int c = C_V0; c < C_NUM; c++) {
        uint64_t crt = bq_addr(c, BQ_TCHANRT, 6, 0);
        uint32_t n = c - C_V0;

        tx_desc(q, d, trig, 64, 1, src);
        qtest_writeq(q, ring + 8 * (n % 8), d);
        qtest_writel(q, rr + RR_FDB, 1);
        tx_settle(q);
        g_assert_cmphex(qtest_readl(q, crt + RT_STATUS0), ==,
                        BIT(31) | BIT(25));
        g_assert_cmphex(qtest_readl(q, crt + RT_STATUS1), ==, BIT(6));
        qtest_writel(q, crt + RT_SWTRIG, 0);
        tx_settle(q);
        g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
        g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 64 * n);
        qtest_writel(q, crt + RT_SWTRIG, 1);
        tx_wait(q, rr + RR_ROCC, 1);
        g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
        g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 64 * (n + 1));
        g_assert_cmphex(qtest_readl(q, crt + RT_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(q, crt + RT_STATUS1), ==, 0);
        g_assert_cmphex(qtest_readl(q, crt + RT_SWTRIG), ==, 0);
        qtest_writel(q, rr + RR_RDB, 0xff);                     /* pop */
    }
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, C_NUM - C_V0);
    qtest_quit(q);
}

/* @addr reads other than @old within 0.5 s */
static uint32_t tx_wait_change(QTestState *q, uint64_t addr, uint32_t old)
{
    uint32_t v = qtest_readl(q, addr);

    for (int i = 0; i < 500 && v == old; i++) {
        g_usleep(1000);
        v = qtest_readl(q, addr);
    }
    g_assert_cmphex(v, !=, old);
    return v;
}

/*
 * TRM 10.1.3.26: TX_PAUSE (TCHANRT_CTL bit 29) written by the host takes
 * the channel out of arbitration, clearing it puts it back; 10.1.3.27
 * graceful step: no further descriptor is fetched once TX_TEARDOWN is
 * set.  Tchan 10, ring 10, CSI_TX_IF0 thread 0xc90a:
 *  - EN with PAUSE, peer enabled, a descriptor queued: not taken (FOCC 1,
 *    ROCC 0, PCNT and BCNT 0); CTL written without PAUSE: it runs;
 *  - two descriptors, the first waiting for global trigger 0: a graceful
 *    teardown, then SWTRIG: the first completes with the marker (ROCC
 *    80000001h), EN clears, the second stays in the forward ring
 *    (FOCC 1), its response word unwritten.
 */
static void test_tx_pause_tdown(void)
{
    QTestState *q = start();
    uint64_t tc = bq_addr(C_BASE, BQ_TCHAN, 10, 0);
    uint64_t rt = bq_addr(C_BASE, BQ_TCHANRT, 10, 0);
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 10, 0);
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;
    uint32_t push = 0;

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 10, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 10, RING_SIZE), 8);
    qtest_writel(q, tc + TCH_THREAD, 0xc90a);

#define TX_PUSH(desc) do { \
        qtest_writeq(q, ring + 8 * (push++ % 8), (desc)); \
        qtest_writel(q, rr + RR_FDB, 1); \
    } while (0)

    /* host TX_PAUSE: out of arbitration until cleared */
    qtest_writel(q, rt + RT_CTL, CTL_EN | CTL_PAUSE);
    qtest_writel(q, rt + RT_PEER8, BIT(31));
    tx_desc(q, d, 1, 64, 1, src);
    TX_PUSH(d);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0xffffffff);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + RT_PCNT), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + RT_BCNT), ==, 64);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    qtest_writel(q, rr + RR_RDB, 0xff);                         /* pop */

    /* graceful teardown: the held one finishes, the next is not fetched */
    tx_desc(q, d, 1 | (1 << 8) | (3 << 10), 64, 1, src);
    tx_desc(q, d + 0x100, 1, 64, 1, src);
    TX_PUSH(d);
    TX_PUSH(d + 0x100);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    qtest_writel(q, rt + RT_CTL, CTL_EN | CTL_TDOWN);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + RR_ROCC), ==, 0);
    qtest_writel(q, rt + RT_SWTRIG, 1);
    tx_wait(q, rr + RR_ROCC, BIT(31) | 1);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_CTL) & CTL_EN, ==, 0);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + RR_FOCC), ==, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x140), ==, 0xffffffff);
#undef TX_PUSH
    qtest_quit(q);
}

/*
 * tchan @t: ring t, CSI_TX_IF0 thread 0xc900 + t, a TR of 64 KB that
 * reloads until a teardown (reload count 1FFh), peer enabled
 */
static void tx_endless(QTestState *q, int t)
{
    uint64_t ring = DDR + 0x1000 + 0x100 * t, d = DDR + 0x3000 + 0x100 * t;

    qtest_writel(q, bq_addr(C_BASE, BQ_RING, t, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, t, RING_SIZE), 8);
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, t, TCH_THREAD), 0xc900 + t);
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHANRT, t, RT_PEER8), BIT(31));
    tx_desc(q, d, 1, 0x4000, 4, DDR + 0x100000);
    qtest_writel(q, d, (3U << 30) | (0x1ffU << 20));
    qtest_writeq(q, ring, d);
    qtest_writel(q, bq_addr(C_BASE, BQ_RINGRT, t, RR_FDB), 1);
}

/*
 * TCHAN_TST_SCHED_j PRIORITY (sheet 165: strict priority between the
 * four bins, round robin inside one), tchans 7, 8, 9 each with an endless
 * TR (reload 1FFh: the TR engine never runs out of its work):
 *  - tchan 7 PRIORITY 3 (written through VIRT_ALIAS_3), tchan 8 0: 8
 *    moves data, 7 (enabled after 8, lower-numbered) moves none and
 *    holds no descriptor (STATUS0 TRING_PEND only);
 *  - 8 torn down (forced): 7 runs;
 *  - tchan 9 PRIORITY 3 too (through ALIAS64K): 7 and 9 both move data.
 */
static void test_tx_sched(void)
{
    QTestState *q = start();
    uint64_t rt7 = bq_addr(C_BASE, BQ_TCHANRT, 7, 0);
    uint64_t rt8 = bq_addr(C_BASE, BQ_TCHANRT, 8, 0);
    uint64_t rt9 = bq_addr(C_BASE, BQ_TCHANRT, 9, 0);
    uint32_t b7;

    tx_endless(q, 7);
    tx_endless(q, 8);
    qtest_writel(q, bq_addr(C_V0 + 3, BQ_TCHAN, 7, TCH_ST_SCHED), 3);
    check_all(q, BQ_TCHAN, 7, TCH_ST_SCHED, 3, "TCHAN_TST_SCHED");
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_TCHAN, 8,
                                           TCH_ST_SCHED)), ==, 0);
    qtest_writel(q, rt8 + RT_CTL, CTL_EN);
    qtest_writel(q, rt7 + RT_CTL, CTL_EN);
    tx_wait_change(q, rt8 + RT_BCNT, 0);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt7 + RT_BCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt7 + RT_PCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt7 + RT_STATUS0), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, rt8 + RT_STATUS0), ==,
                    BIT(31) | BIT(25));

    /* the high bin's channel gone: the low one runs */
    qtest_writel(q, rt8 + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(q, bq_addr(C_BASE, BQ_RINGRT, 8, RR_ROCC)),
                    ==, BIT(31) | 1);
    b7 = tx_wait_change(q, rt7 + RT_BCNT, 0);
    g_assert_cmphex(qtest_readl(q, rt7 + RT_STATUS0), ==,
                    BIT(31) | BIT(25));

    /* one bin: round robin, both move data */
    tx_endless(q, 9);
    qtest_writel(q, bq_addr(C_A64K, BQ_TCHAN, 9, TCH_ST_SCHED), 3);
    check_all(q, BQ_TCHAN, 9, TCH_ST_SCHED, 3, "TCHAN_TST_SCHED");
    qtest_writel(q, rt9 + RT_CTL, CTL_EN);
    tx_wait_change(q, rt9 + RT_BCNT, 0);
    b7 = tx_wait_change(q, rt7 + RT_BCNT, b7);
    tx_wait_change(q, rt7 + RT_BCNT, b7);

    qtest_writel(q, rt7 + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    qtest_writel(q, rt9 + RT_CTL, CTL_EN | CTL_TDOWN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(q, rt7 + RT_STATUS0), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt9 + RT_STATUS0), ==, 0);
    qtest_quit(q);
}

/*
 * TCHANRT_STDATA_j_k (TRM 10.2.11.1.3.1 Table 10-150) on
 * tchan 7, ring 7, CSI_TX_IF0 thread 0xc907: 0 at reset; a type 1 TR
 * (ICNT0 64, ICNT1 2, DIM1 64) waiting on global trigger 0 shows tr_dim1
 * (0x84), tr_icnt0/1 (0x90), tr_icnt2/3 1 (0x94, absent counts), tr_addr
 * (0xa0, 0xa4 3:0), through the ALIAS64K and VIRT_ALIAS_3 windows too;
 * kept after the TR completes; a second TR replaces them; a write leaves
 * them (read-only).
 */
static void test_tx_stdata(void)
{
    QTestState *q = start();
    uint64_t rt = bq_addr(C_BASE, BQ_TCHANRT, 7, 0);
    uint64_t rr = bq_addr(C_BASE, BQ_RINGRT, 7, 0);
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000;
    uint64_t src = DDR + 0x123450, src2 = DDR + 0x40000;
    uint32_t trig = 1 | (1 << 8) | (3 << 10);

    for (int k = 0; k < 32; k++) {
        g_assert_cmphex(qtest_readl(q, rt + 0x80 + 4 * k), ==, 0);
    }
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 7, RING_BA_LO), (uint32_t)ring);
    qtest_writel(q, bq_addr(C_BASE, BQ_RING, 7, RING_SIZE), 8);
    qtest_writel(q, bq_addr(C_BASE, BQ_TCHAN, 7, TCH_THREAD), 0xc907);
    qtest_writel(q, rt + RT_CTL, CTL_EN);
    qtest_writel(q, rt + RT_PEER8, BIT(31));

    tx_desc(q, d, trig, 64, 2, src);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + RR_FDB, 1);
    tx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + RT_STATUS0), ==, BIT(31) | BIT(25));
    for (int i = 0; i < 3; i++) {
        static const int copy[] = { C_BASE, C_V0 + 3, C_A64K };
        uint64_t crt = bq_addr(copy[i], BQ_TCHANRT, 7, 0);

        g_assert_cmphex(qtest_readl(q, crt + 0x84), ==, 64);
        g_assert_cmphex(qtest_readl(q, crt + 0x88), ==, 0);
        g_assert_cmphex(qtest_readl(q, crt + 0x8c), ==, 0);
        g_assert_cmphex(qtest_readl(q, crt + 0x90), ==, (2 << 16) | 64);
        g_assert_cmphex(qtest_readl(q, crt + 0x94), ==, 0x00010001);
        g_assert_cmphex(qtest_readl(q, crt + 0xa0), ==, (uint32_t)src);
        g_assert_cmphex(qtest_readl(q, crt + 0xa4), ==, (src >> 32) & 0xf);
    }
    qtest_writel(q, rt + 0x84, 0x5a5a5a5a);     /* read-only (R/NA) */
    g_assert_cmphex(qtest_readl(q, rt + 0x84), ==, 64);

    qtest_writel(q, rt + RT_SWTRIG, 1);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x90), ==, (2 << 16) | 64);
    g_assert_cmphex(qtest_readl(q, rt + 0xa0), ==, (uint32_t)src);
    qtest_writel(q, rr + RR_RDB, 0xff);                         /* pop */

    tx_desc(q, d, 1, 16, 3, src2);
    qtest_writeq(q, ring + 8, d);
    qtest_writel(q, rr + RR_FDB, 1);
    tx_wait(q, rr + RR_ROCC, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x84), ==, 16);
    g_assert_cmphex(qtest_readl(q, rt + 0x90), ==, (3 << 16) | 16);
    g_assert_cmphex(qtest_readl(q, rt + 0xa0), ==, (uint32_t)src2);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-bcdma-regs/resets", test_resets);
    qtest_add_func("/j784s4-bcdma-regs/masks", test_masks);
    qtest_add_func("/j784s4-bcdma-regs/alias64k", test_alias64k);
    qtest_add_func("/j784s4-bcdma-regs/ring", test_ring);
    qtest_add_func("/j784s4-bcdma-regs/counters", test_counters);
    qtest_add_func("/j784s4-bcdma-regs/tdown-counters", test_tdown_counters);
    qtest_add_func("/j784s4-bcdma-regs/ctl", test_ctl);
    qtest_add_func("/j784s4-bcdma-regs/peer", test_peer);
    qtest_add_func("/j784s4-bcdma-regs/tx-peer", test_tx_peer);
    qtest_add_func("/j784s4-bcdma-regs/tx-tdtype", test_tx_tdtype);
    qtest_add_func("/j784s4-bcdma-regs/tx-notdpkt", test_tx_notdpkt);
    qtest_add_func("/j784s4-bcdma-regs/tx-run", test_tx_run);
    qtest_add_func("/j784s4-bcdma-regs/tx-reload", test_tx_reload);
    qtest_add_func("/j784s4-bcdma-regs/tx-pause-tr", test_tx_pause_tr);
    qtest_add_func("/j784s4-bcdma-regs/tx-copies", test_tx_copies);
    qtest_add_func("/j784s4-bcdma-regs/tx-pause-tdown", test_tx_pause_tdown);
    qtest_add_func("/j784s4-bcdma-regs/tx-sched", test_tx_sched);
    qtest_add_func("/j784s4-bcdma-regs/tx-stdata", test_tx_stdata);
    return g_test_run();
}
