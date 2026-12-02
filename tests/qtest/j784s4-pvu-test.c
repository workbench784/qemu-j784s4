/*
 * QTest: the J784S4's NAVSS0 PVU0 and PVU1 (hw/misc/ti-k3-pvu.c) in the
 * j784s4-evm machine: TI's resets and write masks of every register row,
 * the shared views, a translation and a DMA access through the PVU, the
 * fault log and EXP_INTR, TLB chaining, page sizes up to 16 GB,
 * permission and prefetch faults, the VIRT_ALIAS and ALIAS64K windows,
 * the CFG and SRC gaskets' flush mode and their error lines to ESM0,
 * the gaskets' self-test timeout (TRM 5.5.32.1 Table 5-197).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"

/* the generated table's block names (include/hw/misc/ti-k3-pvu.h) */
enum {
    TI_K3_PVU_BLK_MMRS,
    TI_K3_PVU_BLK_TLB,
    TI_K3_PVU_BLK_SRC_TOG,
    TI_K3_PVU_BLK_CFG_TOG,
};

typedef struct PvuReg {
    uint8_t blk;
    uint16_t off;
    uint32_t reset, rw, w1ts, w1tc, cnt, ro;
    const char *name;
} PvuReg;

static const PvuReg pvu_regs[] = {
#include "../../hw/misc/ti-k3-pvu-regs.c.inc"
};

static const struct {
    uint64_t mmrs, tlb, tlb64k, tog[2];
    uint32_t src_id;
} pvu[2] = {
    { 0x30f80000ULL, 0x36000000ULL, 0x4a60000000ULL,
      { 0x30f90000ULL, 0x30f91000ULL }, 16 },
    { 0x30f81000ULL, 0x36040000ULL, 0x4a60400000ULL, { 0, 0 }, 17 },
};

#define VIRT_ALIAS(n, a) (0x4b00000000ULL + 0x10000000ULL * (n) + \
                          ((a) - 0x30000000ULL))

/* MMRS */
#define PID             0x000
#define ENABLE          0x010
#define MAP1            0x014
#define MAP2            0x018
#define LOG_DIS         0x030
#define LOG_CTRL        0x120
#define DEST_ID         0x104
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
/* gaskets */
#define T_ENABLE        0x0c
#define T_FLUSH         0x10
#define T_TIMEOUT       0x14
#define T_ERR_RAW       0x20
#define T_ERR           0x24
#define T_MSK_SET       0x28
#define T_MSK_CLR       0x2c
#define T_TM_INFO       0x30
#define T_ERR_VAL       0x38
#define T_ERR_TAG       0x3c
#define T_ERR_BYT       0x40
#define T_ERR_ADDR_U    0x44
#define T_ERR_ADDR_L    0x48

#define CHAIN_EN        0x80000000u

#define PVU0_PATH       "/machine/soc/pvu0"
#define PVU1_PATH       "/machine/soc/pvu1"

/* the reset of every row of TLB j (entry k), as the sheet gives it */
static uint64_t row_addr(int p, const PvuReg *r, int j, int k)
{
    switch (r->blk) {
    case TI_K3_PVU_BLK_MMRS:
        return pvu[p].mmrs + r->off;
    case TI_K3_PVU_BLK_TLB:
        return pvu[p].tlb + 0x1000 * j +
               (r->off < 0x20 ? r->off : r->off + 0x20 * k);
    case TI_K3_PVU_BLK_SRC_TOG:
        return pvu[p].tog[0] + r->off;
    default:
        return pvu[p].tog[1] + r->off;
    }
}

static bool row_present(int p, const PvuReg *r)
{
    return r->blk <= TI_K3_PVU_BLK_TLB || pvu[p].tog[0];
}

/* a plain R/W row: a write sets exactly the R/W bits */
static bool row_plain_rw(const PvuReg *r)
{
    return r->rw && !r->w1ts && !r->w1tc && !r->cnt;
}

static void test_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const int tj[3][2] = { { 0, 0 }, { 17, 3 }, { 63, 7 } };

    for (int p = 0; p < 2; p++) {
        for (int i = 0; i < ARRAY_SIZE(pvu_regs); i++) {
            const PvuReg *r = &pvu_regs[i];

            if (!row_present(p, r)) {
                continue;
            }
            for (int t = 0; t < (r->blk == TI_K3_PVU_BLK_TLB ? 3 : 1); t++) {
                uint64_t a = row_addr(p, r, tj[t][0], tj[t][1]);

                if (qtest_readl(qts, a) != r->reset) {
                    g_test_message("PVU%d %s at 0x%" PRIx64, p, r->name, a);
                }
                g_assert_cmphex(qtest_readl(qts, a), ==, r->reset);
            }
        }
    }
    /* write masks of the plain R/W rows: all ones, then zero */
    for (int p = 0; p < 2; p++) {
        for (int i = 0; i < ARRAY_SIZE(pvu_regs); i++) {
            const PvuReg *r = &pvu_regs[i];

            if (!row_present(p, r) || !row_plain_rw(r)) {
                continue;
            }
            for (int t = 0; t < (r->blk == TI_K3_PVU_BLK_TLB ? 3 : 1); t++) {
                uint64_t a = row_addr(p, r, tj[t][0], tj[t][1]);

                qtest_writel(qts, a, 0xffffffff);
                g_assert_cmphex(qtest_readl(qts, a), ==,
                                (r->reset & ~r->rw) | r->rw);
                qtest_writel(qts, a, 0);
                g_assert_cmphex(qtest_readl(qts, a), ==, r->reset & ~r->rw);
            }
        }
    }
    /* read-only rows keep TI's value */
    qtest_writel(qts, pvu[0].mmrs + PID, 0);
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + PID), ==, 0x66888100);
    qtest_writel(qts, pvu[1].mmrs + HEADER0, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, pvu[1].mmrs + HEADER0), ==, 0);
    /* a system reset brings TI's values back */
    qtest_writel(qts, pvu[0].mmrs + DEST_ID, 0x5a);
    qtest_writel(qts, pvu[1].tlb + 0x3f028, 0xffffffff);
    qtest_writel(qts, pvu[0].tog[1] + T_TIMEOUT, 0x1234);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + DEST_ID), ==, 0);
    g_assert_cmphex(qtest_readl(qts, pvu[1].tlb + 0x3f028), ==, 0);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tog[1] + T_TIMEOUT), ==,
                    0x3fffffff);
    qtest_quit(qts);
}

static void test_views(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = pvu[0].mmrs, g = pvu[0].tog[0];

    /* EXCEPTION_ENABLE_SET / _CLEAR: one enable bit, two views */
    qtest_writel(qts, m + EN_SET, 1);
    g_assert_cmphex(qtest_readl(qts, m + EN_SET), ==, 1);
    g_assert_cmphex(qtest_readl(qts, m + EN_CLEAR), ==, 1);
    qtest_writel(qts, m + EN_CLEAR, 1);
    g_assert_cmphex(qtest_readl(qts, m + EN_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, m + EN_CLEAR), ==, 0);
    /* PEND_SET / _CLEAR likewise */
    qtest_writel(qts, m + PEND_SET, 1);
    g_assert_cmphex(qtest_readl(qts, m + PEND_CLEAR), ==, 1);
    qtest_writel(qts, m + PEND_CLEAR, 1);
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 0);
    /* the gasket's ERR_RAW / ERR and ERR_MSK_SET / _CLR */
    qtest_writel(qts, g + T_ERR_RAW, 3);
    g_assert_cmphex(qtest_readl(qts, g + T_ERR), ==, 3);
    qtest_writel(qts, g + T_MSK_CLR, 2);
    g_assert_cmphex(qtest_readl(qts, g + T_MSK_SET), ==, 5);
    g_assert_cmphex(qtest_readl(qts, g + T_MSK_CLR), ==, 5);
    g_assert_cmphex(qtest_readl(qts, g + T_ERR), ==, 1);
    qtest_writel(qts, g + T_ERR, 1);
    g_assert_cmphex(qtest_readl(qts, g + T_ERR_RAW), ==, 2);
    /* byte and half-word writes change their lanes only */
    qtest_writeb(qts, m + DEST_ID, 0x5a);
    qtest_writeb(qts, m + DEST_ID + 1, 0xff);
    g_assert_cmphex(qtest_readl(qts, m + DEST_ID), ==, 0x5a);
    qtest_writew(qts, g + T_TIMEOUT + 2, 0);
    g_assert_cmphex(qtest_readl(qts, g + T_TIMEOUT), ==, 0xffff);
    g_assert_cmphex(qtest_readb(qts, pvu[0].mmrs + PID + 3), ==, 0x66);
    g_assert_cmphex(qtest_readq(qts, pvu[1].mmrs), ==, 0x0008004066888100ULL);
    qtest_quit(qts);
}

static char *probe(QTestState *qts, const char *path, const char *txn)
{
    QDict *rsp;
    char *res;

    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': %s, 'property': 'translate', "
                             "'value': %s } }", path, txn);
    rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                    "{ 'path': %s, 'property': 'probe-result' } }", path);
    res = g_strdup(qdict_get_str(rsp, "return"));
    qobject_unref(rsp);
    return res;
}

/* PVU p on; TLB 0 entry 0: 4 KB at va -> pa, all permissions */
static void map_page(QTestState *qts, int p, uint32_t va, uint32_t pa)
{
    uint64_t e = pvu[p].tlb + 0x20;

    qtest_writel(qts, pvu[p].mmrs + ENABLE, 1);
    qtest_writel(qts, pvu[p].tlb, CHAIN_EN);
    qtest_writel(qts, e + 0x00, va);
    qtest_writel(qts, e + 0x04, 0);
    qtest_writel(qts, e + 0x10, pa);
    qtest_writel(qts, e + 0x14, 0);
    /* MODE 2 (valid), PSIZE 0 (4 KB), PPERM 3Fh */
    qtest_writel(qts, e + 0x08, 0x80000000u | 0x3fu << 10);
}

static void test_translate(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    g_autofree char *r1 = NULL, *r2 = NULL, *r3 = NULL, *r4 = NULL;
    g_autofree char *r5 = NULL;

    /* the PVU off: atype 1 leaves as 0, untranslated */
    r1 = probe(qts, PVU0_PATH, "addr=0x10000010,virtid=0");
    g_assert_cmpstr(r1, ==, "passed addr=0x10000010 atype=0 secure=0 tlb=-1 "
                    "entry=-1 code=0 logged=0");
    map_page(qts, 0, 0x10000000, 0x90000000);
    r2 = probe(qts, PVU0_PATH, "addr=0x10000010,virtid=0");
    g_assert_cmpstr(r2, ==, "translated addr=0x90000010 atype=0 secure=0 "
                    "tlb=0 entry=0 code=0 logged=0");
    /* a DMA read and write through the PVU land in DDR at the page */
    qtest_writel(qts, 0x90000010, 0xcafef00d);
    r3 = probe(qts, PVU0_PATH, "addr=0x10000010,virtid=0,dma=1,len=4");
    g_assert_cmpstr(r3, ==, "translated addr=0x90000010 atype=0 secure=0 "
                    "tlb=0 entry=0 code=0 logged=0 memtx=0 data=0xcafef00d");
    r4 = probe(qts, PVU0_PATH, "addr=0x10000020,virtid=0,dma=1,len=8,"
               "write=1,data=0x1122334455667788");
    g_assert_cmpstr(r4, ==, "translated addr=0x90000020 atype=0 secure=0 "
                    "tlb=0 entry=0 code=0 logged=0 memtx=0 "
                    "data=0x1122334455667788");
    g_assert_cmphex(qtest_readq(qts, 0x90000020), ==, 0x1122334455667788ULL);
    /* a physical (atype 0) access passes unchanged */
    r5 = probe(qts, PVU0_PATH, "addr=0x10000010,virtid=0,atype=0");
    g_assert_cmpstr(r5, ==, "passed addr=0x10000010 atype=0 secure=0 tlb=-1 "
                    "entry=-1 code=0 logged=0");
    /* PVU1 has its own TLBs: still a miss there */
    qtest_writel(qts, pvu[1].mmrs + ENABLE, 1);
    qtest_writel(qts, pvu[1].tlb, CHAIN_EN);
    g_free(r1);
    r1 = probe(qts, PVU1_PATH, "addr=0x10000010,virtid=0");
    g_assert_cmpstr(r1, ==, "faulted addr=0x10000010 atype=0 secure=0 tlb=0 "
                    "entry=-1 code=0 logged=1");
    /* its log names Source ID 17 */
    g_assert_cmphex(qtest_readl(qts, pvu[1].mmrs + HEADER0), ==, 0x06001100);
    qtest_quit(qts);
}

static void test_fault_irq(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = pvu[0].mmrs;
    g_autofree char *r1 = NULL, *r2 = NULL, *r3 = NULL;

    qtest_irq_intercept_out_named(qts, PVU0_PATH, "sysbus-irq");
    map_page(qts, 0, 0x10000000, 0x90000000);
    qtest_writel(qts, m + DEST_ID, 0x5a);
    qtest_writel(qts, m + EN_SET, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    /* a miss: logged, EXP_INTR high; the DMA access is a bus error */
    r1 = probe(qts, PVU0_PATH, "addr=0x123420000000,virtid=0,len=64,write=1,"
               "priv=1,privid=0x21,route=0xabc");
    g_assert_cmpstr(r1, ==, "faulted addr=0x123420000000 atype=0 secure=0 "
                    "tlb=0 entry=-1 code=0 logged=1");
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, m + HEADER0), ==, 0x0600105a);
    g_assert_cmphex(qtest_readl(qts, m + HEADER1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, m + DATA0), ==, 0x20000000);
    g_assert_cmphex(qtest_readl(qts, m + DATA1), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, m + DATA2), ==, 0x0abc2221);
    g_assert_cmphex(qtest_readl(qts, m + DATA3), ==, 0x40);
    /* a second fault while one is held: lost, CHAIN_0.FAULT set */
    r2 = probe(qts, PVU0_PATH, "addr=0x30000000,virtid=0,dma=1,len=4");
    g_assert_cmpstr(r2, ==, "faulted addr=0x30000000 atype=0 secure=0 tlb=0 "
                    "entry=-1 code=0 logged=0 memtx=1 data=0x0");
    g_assert_cmphex(qtest_readl(qts, pvu[0].tlb), ==, 0xa0000000);
    g_assert_cmphex(qtest_readl(qts, m + DATA0), ==, 0x20000000);
    /* PEND_CLEAR: the line drops and the log is cleared */
    qtest_writel(qts, m + PEND_CLEAR, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, m + HEADER0), ==, 0);
    /* a virtID above VIRTID_MAP2.MAX_CNT (0): code 1 */
    r3 = probe(qts, PVU0_PATH, "addr=0x10000000,virtid=1");
    g_assert_cmpstr(r3, ==, "faulted addr=0x10000000 atype=0 secure=0 tlb=-1 "
                    "entry=-1 code=1 logged=1");
    g_assert_cmphex(qtest_readl(qts, m + HEADER1), ==, 0x10000);
    g_assert_true(qtest_get_irq(qts, 0));
    /* MAX_CNT 1: virtID 1 has TLB 1 (disabled): passes untranslated */
    qtest_writel(qts, m + PEND_CLEAR, 1);
    qtest_writel(qts, m + MAP2, 1);
    g_free(r3);
    r3 = probe(qts, PVU0_PATH, "addr=0x10000000,virtid=1");
    g_assert_cmpstr(r3, ==, "passed addr=0x10000000 atype=0 secure=0 tlb=1 "
                    "entry=-1 code=0 logged=0");
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * TLB selection (VIRTID_MAP1 / MAP2) and the logging disables: DMA_CNT 1,
 * classes as at reset: virtID 0 of class 2 uses TLB 2; MAX_CNT 2:
 * virtID 2 (a general one) uses TLB 1 x 4 + (2 - 1) = 5
 */
static void test_select(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = pvu[0].mmrs;
    g_autofree char *r1 = NULL, *r2 = NULL, *r3 = NULL, *r4 = NULL;

    qtest_writel(qts, m + ENABLE, 1);
    qtest_writel(qts, m + MAP1, 0x00e40001);
    qtest_writel(qts, m + MAP2, 2);
    qtest_writel(qts, pvu[0].tlb + 0x2000, CHAIN_EN);
    qtest_writel(qts, pvu[0].tlb + 0x5000, CHAIN_EN);
    r1 = probe(qts, PVU0_PATH, "addr=0x10000000,virtid=0,class=2");
    g_assert_cmpstr(r1, ==, "faulted addr=0x10000000 atype=0 secure=0 tlb=2 "
                    "entry=-1 code=0 logged=1");
    qtest_writel(qts, m + PEND_CLEAR, 1);
    r2 = probe(qts, PVU0_PATH, "addr=0x10000000,virtid=2");
    g_assert_cmpstr(r2, ==, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
                    "entry=-1 code=0 logged=1");
    qtest_writel(qts, m + PEND_CLEAR, 1);
    /* EXCEPTION_LOGGING_DISABLE MISS_DIS: a miss is not logged */
    qtest_writel(qts, m + LOG_DIS, 0x40);
    r3 = probe(qts, PVU0_PATH, "addr=0x10000000,virtid=2");
    g_assert_cmpstr(r3, ==, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
                    "entry=-1 code=0 logged=0");
    /* EXCEPTION_LOGGING_CONTROL DISABLE_F: nothing is logged */
    qtest_writel(qts, m + LOG_DIS, 0);
    qtest_writel(qts, m + LOG_CTRL, 1);
    r4 = probe(qts, PVU0_PATH, "addr=0x10000000,virtid=2");
    g_assert_cmpstr(r4, ==, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
                    "entry=-1 code=0 logged=0");
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 0);
    qtest_quit(qts);
}

static void test_aliases(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* TLB 1's CHAIN: base, ALIAS64K (TLB j at j x 10000h), VIRT_ALIAS_7 */
    qtest_writel(qts, pvu[0].tlb + 0x1000, 0x80000005);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tlb64k + 0x10000), ==,
                    0x80000005);
    g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(7, pvu[0].tlb + 0x1000)), ==,
                    0x80000005);
    /* PVU1's TLB 2 entry 0 ENTRY0 through its ALIAS64K window */
    qtest_writel(qts, pvu[1].tlb64k + 0x20020, 0x12345000);
    g_assert_cmphex(qtest_readl(qts, pvu[1].tlb + 0x2020), ==, 0x12345000);
    /* the rest of each 64 KB slot: reads 0, ignores writes */
    qtest_writel(qts, pvu[0].tlb64k + 0x11000, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tlb64k + 0x11000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tlb + 0x2000), ==, 0);
    /* the MMRS and the gaskets through the VIRT_ALIAS copies */
    g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(15, pvu[1].mmrs)), ==,
                    0x66888100);
    qtest_writel(qts, VIRT_ALIAS(3, pvu[0].mmrs + DEST_ID), 0xa5);
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + DEST_ID), ==, 0xa5);
    g_assert_cmphex(qtest_readl(qts, pvu[1].mmrs + DEST_ID), ==, 0);
    qtest_writel(qts, VIRT_ALIAS(0, pvu[0].tog[0] + T_TIMEOUT), 0x77);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tog[0] + T_TIMEOUT), ==, 0x77);
    g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(9, pvu[0].tog[1])), ==,
                    0x66066100);
    qtest_quit(qts);
}

static void test_flush(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    g_autofree char *r1 = NULL, *r2 = NULL;

    /* CFG gasket in flush mode: PVU0's MMRS and TLB windows cut off */
    qtest_writel(qts, pvu[0].tog[1] + T_FLUSH, 0xf);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tog[1] + T_FLUSH), ==, 0xf);
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + PID), ==, 0);
    qtest_writel(qts, pvu[0].mmrs + DEST_ID, 0xff);
    qtest_writel(qts, pvu[0].tlb, CHAIN_EN);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tlb64k), ==, 0);
    /* PVU1 is not behind PVU0's gasket */
    g_assert_cmphex(qtest_readl(qts, pvu[1].mmrs + PID), ==, 0x66888100);
    qtest_writel(qts, pvu[0].tog[1] + T_FLUSH, 0);
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + PID), ==, 0x66888100);
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + DEST_ID), ==, 0);
    g_assert_cmphex(qtest_readl(qts, pvu[0].tlb), ==, 0);
    /* SRC gasket in flush mode: PVU0's translations fail, unlogged */
    map_page(qts, 0, 0x10000000, 0x90000000);
    qtest_writel(qts, pvu[0].tog[0] + T_FLUSH, 0xf);
    r1 = probe(qts, PVU0_PATH, "addr=0x10000010,virtid=0");
    g_assert_cmpstr(r1, ==, "faulted addr=0x10000010 atype=0 secure=0 "
                    "tlb=-1 entry=-1 code=255 logged=0");
    g_assert_cmphex(qtest_readl(qts, pvu[0].mmrs + PEND_SET), ==, 0);
    qtest_writel(qts, pvu[0].tog[0] + T_FLUSH, 0xe);
    r2 = probe(qts, PVU0_PATH, "addr=0x10000010,virtid=0");
    g_assert_cmpstr(r2, ==, "translated addr=0x90000010 atype=0 secure=0 "
                    "tlb=0 entry=0 code=0 logged=0");
    qtest_quit(qts);
}

/* ENTRY2: MODE 2 (valid), PSIZE, PPERM (bits 15:10), PPREFETCH (bit 6) */
#define E2(psize, pperm)    (0x80000000u | (psize) << 16 | (pperm) << 10)
#define E2_PPREFETCH        (1u << 6)

/* TLB j entry k of PVU p: 48-bit va -> pa, ENTRY2 written last */
static void set_entry(QTestState *qts, int p, int j, int k, uint64_t va,
                      uint64_t pa, uint32_t e2)
{
    uint64_t e = pvu[p].tlb + 0x1000 * j + 0x20 + 0x20 * k;

    qtest_writel(qts, e + 0x00, (uint32_t)va);
    qtest_writel(qts, e + 0x04, va >> 32);
    qtest_writel(qts, e + 0x10, (uint32_t)pa);
    qtest_writel(qts, e + 0x14, pa >> 32);
    qtest_writel(qts, e + 0x08, e2);
}

/*
 * TRM 1.2.8 / 8.3.2.12: TLB chaining and the page sizes. TLB 0 holds a
 * 4 KB page and chains to TLB 3, which holds a 2 MB page (PSIZE 3) and a
 * 16 GB page (PSIZE 7) above 4 GB (48-bit addresses). A miss in the last
 * TLB of the chain (CHAIN 0) is a miss of the chain; a disabled TLB met
 * on the way ends it untranslated (8.3.2.11).
 */
static void test_chain_pages(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = pvu[0].mmrs;
    g_autofree char *r1 = NULL, *r2 = NULL, *r3 = NULL, *r4 = NULL;
    g_autofree char *r5 = NULL, *r6 = NULL;

    map_page(qts, 0, 0x10000000, 0x90000000);
    qtest_writel(qts, pvu[0].tlb, CHAIN_EN | 3);
    qtest_writel(qts, pvu[0].tlb + 0x3000, CHAIN_EN);
    set_entry(qts, 0, 3, 1, 0x40000000ULL, 0x80200000ULL, E2(3, 0x3f));
    set_entry(qts, 0, 3, 2, 0x123400000000ULL, 0x800000000ULL, E2(7, 0x3f));
    /* the first TLB's entry still wins for its page */
    r1 = probe(qts, PVU0_PATH, "addr=0x10000abc,virtid=0");
    g_assert_cmpstr(r1, ==, "translated addr=0x90000abc atype=0 secure=0 "
                    "tlb=0 entry=0 code=0 logged=0");
    /* the 2 MB page in the chained TLB: the low 21 bits kept */
    r2 = probe(qts, PVU0_PATH, "addr=0x401fff00,virtid=0");
    g_assert_cmpstr(r2, ==, "translated addr=0x803fff00 atype=0 secure=0 "
                    "tlb=3 entry=1 code=0 logged=0");
    /* just above the 2 MB page: no entry of either TLB matches */
    r3 = probe(qts, PVU0_PATH, "addr=0x40200000,virtid=0");
    g_assert_cmpstr(r3, ==, "faulted addr=0x40200000 atype=0 secure=0 "
                    "tlb=3 entry=-1 code=0 logged=1");
    g_assert_cmphex(qtest_readl(qts, m + HEADER1), ==, 0);
    qtest_writel(qts, m + PEND_CLEAR, 1);
    /* the 16 GB page: the low 34 bits kept, 48-bit va and pa */
    r4 = probe(qts, PVU0_PATH, "addr=0x123712345678,virtid=0");
    g_assert_cmpstr(r4, ==, "translated addr=0xb12345678 atype=0 secure=0 "
                    "tlb=3 entry=2 code=0 logged=0");
    r5 = probe(qts, PVU0_PATH, "addr=0x123800000000,virtid=0");
    g_assert_cmpstr(r5, ==, "faulted addr=0x123800000000 atype=0 secure=0 "
                    "tlb=3 entry=-1 code=0 logged=1");
    qtest_writel(qts, m + PEND_CLEAR, 1);
    /* TLB 3 chains on to TLB 5, which is disabled: passes untranslated */
    qtest_writel(qts, pvu[0].tlb + 0x3000, CHAIN_EN | 5);
    r6 = probe(qts, PVU0_PATH, "addr=0x50000000,virtid=0");
    g_assert_cmpstr(r6, ==, "passed addr=0x50000000 atype=0 secure=0 tlb=5 "
                    "entry=-1 code=0 logged=0");
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 1.2.8 / 8.3.2.13: a permission error faults, is logged with its
 * code (HEADER1 CODE 3 read, 4 write, 5 execute, 6 prefetch) and raises
 * EXP_INTR. The entry allows user read only (PPERM UR, bit 15).
 */
static void test_perm_fault(void)
{
    static const struct {
        const char *txn;
        unsigned code;
    } refused[] = {
        { "addr=0x10000040,virtid=0,write=1", 4 },
        { "addr=0x10000040,virtid=0,exec=1", 5 },
        { "addr=0x10000040,virtid=0,priv=1", 3 },
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = pvu[0].mmrs;
    g_autofree char *ok = NULL, *pf = NULL, *pf_ok = NULL;

    qtest_irq_intercept_out_named(qts, PVU0_PATH, "sysbus-irq");
    map_page(qts, 0, 0x10000000, 0x90000000);
    set_entry(qts, 0, 0, 0, 0x10000000ULL, 0x90000000ULL, E2(0, 0x20));
    qtest_writel(qts, m + EN_SET, 1);
    ok = probe(qts, PVU0_PATH, "addr=0x10000040,virtid=0");
    g_assert_cmpstr(ok, ==, "translated addr=0x90000040 atype=0 secure=0 "
                    "tlb=0 entry=0 code=0 logged=0");
    g_assert_false(qtest_get_irq(qts, 0));
    for (size_t i = 0; i < ARRAY_SIZE(refused); i++) {
        g_autofree char *want = g_strdup_printf(
            "faulted addr=0x10000040 atype=0 secure=0 tlb=0 entry=0 "
            "code=%u logged=1", refused[i].code);
        g_autofree char *got = probe(qts, PVU0_PATH, refused[i].txn);

        g_assert_cmpstr(got, ==, want);
        g_assert_true(qtest_get_irq(qts, 0));
        g_assert_cmphex(qtest_readl(qts, m + HEADER1), ==,
                        refused[i].code << 16);
        g_assert_cmphex(qtest_readl(qts, m + DATA0), ==, 0x10000040);
        qtest_writel(qts, m + PEND_CLEAR, 1);
        g_assert_false(qtest_get_irq(qts, 0));
    }
    /* a prefetchable access needs PPREFETCH: code 6, then allowed */
    set_entry(qts, 0, 0, 0, 0x10000000ULL, 0x90000000ULL, E2(0, 0x3f));
    pf = probe(qts, PVU0_PATH, "addr=0x10000040,virtid=0,pfable=1");
    g_assert_cmpstr(pf, ==, "faulted addr=0x10000040 atype=0 secure=0 "
                    "tlb=0 entry=0 code=6 logged=1");
    g_assert_cmphex(qtest_readl(qts, m + HEADER1), ==, 6u << 16);
    qtest_writel(qts, m + PEND_CLEAR, 1);
    set_entry(qts, 0, 0, 0, 0x10000000ULL, 0x90000000ULL,
              E2(0, 0x3f) | E2_PPREFETCH);
    pf_ok = probe(qts, PVU0_PATH, "addr=0x10000040,virtid=0,pfable=1");
    g_assert_cmpstr(pf_ok, ==, "translated addr=0x90000040 atype=0 "
                    "secure=0 tlb=0 entry=0 code=0 logged=0");
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * PVU0's gasket error levels to ESM0 (appendix sheets 1/2): SRC ->
 * level event 409, CFG -> 408, i.e. ESM_RAW of group 12 (0x00700580)
 * bits 25 and 24; a masked raw bit raises nothing.
 */
#define ESM0_RAW12      0x00700580ULL

static void test_gasket_esm(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (3u << 24), ==, 0);
    qtest_writel(qts, pvu[0].tog[0] + T_ERR_RAW, 1);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (3u << 24), ==, 1u << 25);
    qtest_writel(qts, pvu[0].tog[1] + T_MSK_CLR, 7);
    qtest_writel(qts, pvu[0].tog[1] + T_ERR_RAW, 4);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (1u << 24), ==, 0);
    qtest_writel(qts, pvu[0].tog[1] + T_MSK_SET, 4);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (1u << 24), ==, 1u << 24);
    qtest_quit(qts);
}

/*
 * The gaskets' self-test (TRM SPRUJ52E 5.5.32.1 Table 5-197: target
 * 30F80000h, IO_PVU0_CFG_MMRS; 3.2.7.3.2.1 / 3.2.7.3.3.1 logging and
 * service): an enabled gasket with
 * TIMEOUT below the target's answer time times out every MMRS access
 * (bus error, read 0, write dropped): ERR_RAW.TIMEOUT, ERR_TM_INFO.CNT,
 * ERR_VAL/BYT/ADDR of the first one, the gasket's ESM0 event (CFG 408,
 * SRC 409: ESM_RAW group 12 bits 24 / 25). Disabled, or with TIMEOUT at
 * reset, accesses go through.
 */
static void test_tog_selftest(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = pvu[0].mmrs, src = pvu[0].tog[0], cfg = pvu[0].tog[1];
    uint32_t pid = qtest_readl(qts, m + PID);

    g_assert_cmphex(pid, !=, 0);
    /* TIMEOUT 1 but ENABLE 0; then ENABLE with TIMEOUT at reset */
    qtest_writel(qts, cfg + T_TIMEOUT, 1);
    g_assert_cmphex(qtest_readl(qts, m + PID), ==, pid);
    qtest_writel(qts, cfg + T_TIMEOUT, 0x3fffffff);
    qtest_writel(qts, cfg + T_ENABLE, 0xf);
    g_assert_cmphex(qtest_readl(qts, m + PID), ==, pid);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (3u << 24), ==, 0);

    /* armed: a 4-byte read of PID times out in the CFG gasket only */
    qtest_writel(qts, cfg + T_TIMEOUT, 1);
    g_assert_cmphex(qtest_readl(qts, m + PID), ==, 0);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR), ==, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_TM_INFO), ==, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_VAL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_TAG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_BYT), ==, 4);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_ADDR_U), ==, 0);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_ADDR_L), ==, m + PID);
    g_assert_cmphex(qtest_readl(qts, src + T_ERR_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (3u << 24), ==,
                    1u << 24);

    /* a second one, a write, while pending: counted, not logged */
    qtest_writew(qts, m + ENABLE, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_TM_INFO), ==, 2);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_VAL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_ADDR_L), ==, m + PID);
    /* the service sequence: count serviced, then ERR */
    qtest_writel(qts, cfg + T_TM_INFO, 2);
    g_assert_cmphex(qtest_readl(qts, cfg + T_TM_INFO), ==, 0);
    qtest_writel(qts, cfg + T_ERR, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_RAW), ==, 0);
    /* the next one logs again: a 2-byte write, DIR 1 */
    qtest_writew(qts, m + ENABLE, 1);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_VAL), ==, 5);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_BYT), ==, 2);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_ADDR_L), ==, m + ENABLE);
    qtest_writel(qts, cfg + T_TM_INFO, 1);
    qtest_writel(qts, cfg + T_ERR, 1);

    /* disarmed (TIMEOUT back at reset): the write was dropped */
    qtest_writel(qts, cfg + T_TIMEOUT, 0x3fffffff);
    g_assert_cmphex(qtest_readl(qts, m + PID), ==, pid);
    g_assert_cmphex(qtest_readl(qts, m + ENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_RAW), ==, 0);

    /* the SRC gasket armed alone: its ERR_RAW and event 409 */
    qtest_writel(qts, src + T_ENABLE, 0xf);
    qtest_writel(qts, src + T_TIMEOUT, 1);
    g_assert_cmphex(qtest_readl(qts, m + PID), ==, 0);
    g_assert_cmphex(qtest_readl(qts, src + T_ERR_RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, src + T_ERR_ADDR_L), ==, m + PID);
    g_assert_cmphex(qtest_readl(qts, cfg + T_ERR_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW12) & (1u << 25), ==,
                    1u << 25);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pvu/resets", test_resets);
    qtest_add_func("/j784s4-pvu/views", test_views);
    qtest_add_func("/j784s4-pvu/translate", test_translate);
    qtest_add_func("/j784s4-pvu/fault-irq", test_fault_irq);
    qtest_add_func("/j784s4-pvu/select", test_select);
    qtest_add_func("/j784s4-pvu/aliases", test_aliases);
    qtest_add_func("/j784s4-pvu/flush", test_flush);
    qtest_add_func("/j784s4-pvu/gasket-esm", test_gasket_esm);
    qtest_add_func("/j784s4-pvu/chain-pages", test_chain_pages);
    qtest_add_func("/j784s4-pvu/perm-fault", test_perm_fault);
    qtest_add_func("/j784s4-pvu/tog-selftest", test_tog_selftest);
    return g_test_run();
}
