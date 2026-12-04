/*
 * QTest: the J784S4's COMPUTE_CLUSTER0 DRU0 (hw/dma/ti-k3-dru.c, the
 * model of the C71SS DRU4-7 too: j784s4-c7x-test) as TI's PDK UDMA driver
 * drives it: configuration, direct TR submission through the nonatomic
 * sets, TR execution, events into the main INTA, triggers, teardown,
 * pause and errors (TRM SPRUJ52E 10.4.3, workbook sheet 063), and the TR
 * rules of 10.1.2.3 / 10.1.2.4 (TR words per type, zero counts, TRIGGER1,
 * configuration specific flags, FMTFLAGS, error codes).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The INTA event map is made as ti-k3-udmap-test makes it: an RM_IRQ_SET
 * of an empty ring with global event G, then DRU CHOES0 = G (TI's PDK maps
 * G with the dummy source NAVSS0_TIMERMGR_0 instead, udma_event.c, and
 * writes G into CHOES0 the same way, CSL_druChSetEvent).
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define DRU                 0x6D000000ULL
#define DRU_QCFG(j)         (DRU + 0x8000 + (j) * 8)
#define DRU_QSTATUS(j)      (DRU + 0x8040 + (j) * 8)
#define DRU_SET             (DRU + 0x4000)
#define CHNRT_CFG(c)        (DRU + 0x40000 + (c) * 0x100)
#define CHNRT_OES(c)        (DRU + 0x40020 + (c) * 0x100)
#define CHNRT_SCHED(c)      (DRU + 0x40060 + (c) * 0x100)
#define CHRT_CTL(c)         (DRU + 0x60000 + (c) * 0x100)
#define CHRT_SWTRIG(c)      (DRU + 0x60008 + (c) * 0x100)
#define CHRT_DET(c)         (DRU + 0x60010 + (c) * 0x100)
#define CHRT_CNT(c)         (DRU + 0x60018 + (c) * 0x100)
#define ATOMIC(c)           (DRU + 0x80000 + (c) * 0x100)
#define CORE(c, k)          (DRU + 0xA0000 + (c) * 0x100 + (k) * 0x40)
#define CAUSE(y)            (DRU + 0xE0000 + (y) * 8)

#define CTL_EN              0x80000000u
#define CTL_TDOWN           0x40000000u
#define CTL_PAUSE           0x20000000u
#define CTL_FTDOWN          0x10000000u

#define SRC                 0x80100000ULL
#define DST                 0x80200000ULL
#define HOLE                0x800ULL    /* j784s4-unmodelled-test's hole */
#define MSMC                0x70000000ULL   /* MSMC SRAM */

/* TISCI over the secure proxy, as ti-k3-udmap-test */
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60
#define RM_IRQ_SET          0x1000
#define RINGACC_DEV         315
#define INTA_DEV            321
#define INTA_STATUS(v)      (0x33d00000ULL + (v) * 0x1000 + 0x10)
#define INTA_CLEAR(v)       (0x33d00000ULL + (v) * 0x1000 + 0x18)
#define RING                878
#define VINT                60
#define GEVT                60

typedef struct TR {
    uint32_t flags;
    uint16_t icnt[4];
    int32_t dim[4];
    uint64_t addr;
    uint16_t dicnt[4];
    int32_t ddim[4];
    uint64_t daddr;
} TR;

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

/* Map global event GEVT to bit 0 of main INTA VINT VINT */
static void map_event(QTestState *qts)
{
    static uint8_t seq;
    uint8_t m[MSG_BYTES] = { 0 }, r[MSG_BYTES];

    stw_le_p(&m[0], RM_IRQ_SET);
    m[2] = HOST_A72_2;
    m[3] = ++seq;
    stl_le_p(&m[4], 2);                 /* AOP */
    stl_le_p(&m[8], 0x3c);
    stw_le_p(&m[12], RINGACC_DEV);
    stw_le_p(&m[14], RING);
    stw_le_p(&m[20], INTA_DEV);
    stw_le_p(&m[22], VINT);
    stw_le_p(&m[24], GEVT);
    m[27] = 0xff;
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&m[4 * i]));
    }
    for (int i = 0; i < 100 && !(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff);
         i++) {
        g_usleep(10 * 1000);
    }
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r[4 * i], qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(ldl_le_p(&r[4]) & 2, ==, 2);       /* ACK */
}

/* A 4D block move (type 8) of @n bytes, one row, completion event */
static TR tr_copy(uint64_t src, uint64_t dst, uint16_t n, uint8_t cmd_id)
{
    TR t = {
        .flags = 8 | (cmd_id << 16),
        .icnt = { n, 1, 1, 1 }, .dim = { 0, n, n, n }, .addr = src,
        .dicnt = { n, 1, 1, 1 }, .ddim = { 0, n, n, n }, .daddr = dst,
    };

    return t;
}

static void tr_bytes(const TR *t, uint8_t *b)
{
    memset(b, 0, 64);
    stl_le_p(b + 0, t->flags);
    stw_le_p(b + 4, t->icnt[0]);
    stw_le_p(b + 6, t->icnt[1]);
    stq_le_p(b + 8, t->addr);
    stl_le_p(b + 16, t->dim[1]);
    stw_le_p(b + 20, t->icnt[2]);
    stw_le_p(b + 22, t->icnt[3]);
    stl_le_p(b + 24, t->dim[2]);
    stl_le_p(b + 28, t->dim[3]);
    stl_le_p(b + 36, t->ddim[1]);
    stq_le_p(b + 40, t->daddr);
    stl_le_p(b + 48, t->ddim[2]);
    stl_le_p(b + 52, t->ddim[3]);
    stw_le_p(b + 56, t->dicnt[0]);
    stw_le_p(b + 58, t->dicnt[1]);
    stw_le_p(b + 60, t->dicnt[2]);
    stw_le_p(b + 62, t->dicnt[3]);
}

/* As PDK CSL_druChSubmitTr(): 32-bit words 1-15, then word 0 submits */
static void submit(QTestState *qts, int ch, int set, const TR *t)
{
    uint8_t b[64];

    tr_bytes(t, b);
    for (int i = 1; i < 16; i++) {
        qtest_writel(qts, CORE(ch, set) + 4 * i, ldl_le_p(b + 4 * i));
    }
    qtest_writel(qts, CORE(ch, set), ldl_le_p(b));
}

/* PDK Udma_chConfigUtc (direct TR, queue 3) and Udma_chEnable */
static void chan_open(QTestState *qts, int ch, uint64_t cfg)
{
    qtest_writel(qts, CHRT_CTL(ch), 0);
    qtest_writeq(qts, CHNRT_CFG(ch), cfg);
    qtest_writeq(qts, CHNRT_OES(ch), GEVT);
    qtest_writeq(qts, CHNRT_SCHED(ch), 3);
    qtest_writel(qts, CHRT_CTL(ch), CTL_EN);
}

static uint32_t tr_cnt(QTestState *qts, int ch)
{
    return (qtest_readq(qts, CHRT_DET(ch)) >> 16) & 0xff;
}

static void fill(QTestState *qts, uint64_t a, uint8_t seed, size_t n)
{
    g_autofree uint8_t *b = g_malloc(n);

    for (size_t i = 0; i < n; i++) {
        b[i] = seed + i * 7;
    }
    qtest_memwrite(qts, a, b, n);
}

static bool same(QTestState *qts, uint64_t a, uint64_t b, size_t n)
{
    g_autofree uint8_t *x = g_malloc(n);
    g_autofree uint8_t *y = g_malloc(n);

    qtest_memread(qts, a, x, n);
    qtest_memread(qts, b, y, n);
    return !memcmp(x, y, n);
}

/* Registers: identity, queues, channel configuration (sheet 063) */
static void test_regs(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readq(qts, DRU), ==, 0x662C0902);
    g_assert_cmphex(qtest_readq(qts, DRU + 8), ==, 0x188D9000D0F20ULL);
    g_assert_cmphex(qtest_readl(qts, DRU + 0xc), ==, 0x188D9);
    qtest_writeq(qts, DRU + 0x40, 0x8000000000000001ULL);
    g_assert_cmphex(qtest_readq(qts, DRU + 0x40), ==, 0x8000000000000001ULL);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA000), ==, 0x60F00000);
    for (int j = 0; j < 7; j++) {
        qtest_writeq(qts, DRU_QCFG(j), ~0ULL);
        g_assert_cmphex(qtest_readq(qts, DRU_QCFG(j)), ==, 0xFFFF07F7);
        g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(j)), ==, 0);
    }
    /* CFG: PAUSE_ON_ERR, ATYPE, CHAN_TYPE_OWNER; CHAN_TYPE reads 0 */
    qtest_writeq(qts, CHNRT_CFG(5), ~0ULL);
    g_assert_cmphex(qtest_readq(qts, CHNRT_CFG(5)), ==, 0x82080000);
    qtest_writeq(qts, CHNRT_OES(5), ~0ULL);
    g_assert_cmphex(qtest_readq(qts, CHNRT_OES(5)), ==, 0xffff);
    qtest_writeq(qts, CHNRT_SCHED(5), ~0ULL);
    g_assert_cmphex(qtest_readq(qts, CHNRT_SCHED(5)), ==, 7);
    /* enabled: the configuration takes no write (10.4.3.1.2.1) */
    qtest_writeq(qts, CHNRT_CFG(5), 0);
    qtest_writel(qts, CHRT_CTL(5), CTL_EN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(5)), ==, CTL_EN);
    qtest_writeq(qts, CHNRT_OES(5), 7);
    qtest_writeq(qts, CHNRT_SCHED(5), 1);
    qtest_writeq(qts, CHNRT_CFG(5), 1ULL << 31);
    g_assert_cmphex(qtest_readq(qts, CHNRT_OES(5)), ==, 0xffff);
    g_assert_cmphex(qtest_readq(qts, CHNRT_SCHED(5)), ==, 7);
    g_assert_cmphex(qtest_readq(qts, CHNRT_CFG(5)), ==, 0);
    /* no channel 32 */
    qtest_writeq(qts, CHNRT_OES(32), 9);
    g_assert_cmphex(qtest_readq(qts, CHNRT_OES(32)), ==, 0);
    /* system reset clears it all */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(5)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHNRT_SCHED(5)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_QCFG(0)), ==, 0);
    qtest_quit(qts);
}

/* udma_dru_direct_tr_test: one TR15-sized type 8 memcpy, event polled */
static void test_direct_memcpy(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 1000, 0x25);

    map_event(qts);
    fill(qts, SRC, 3, 1000);
    chan_open(qts, 0, 0);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 0);
    submit(qts, 0, 2, &t);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 1);
    g_assert_true(same(qts, SRC, DST, 1000));
    /* CMD_ID of the last TR, no error; STATUS_CNT its DICNTs */
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(0)), ==, 0x2500);
    g_assert_cmphex(qtest_readq(qts, CHRT_CNT(0)), ==,
                    0x0001000100010000ULL | 1000);
    qtest_writeq(qts, INTA_CLEAR(VINT), 1);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 0);
    /*
     * Configuration specific flags (SUPR_EVT, bit 26): the DRU has none
     * (CAPABILITIES RSVD_CONF_SPEC; Table 10-65 gives them to types 0-4
     * and 15): unsupported feature, INFO 3; no data; the TR's event
     */
    t = tr_copy(SRC, DST + 0x1000, 64, 1);
    t.flags |= 1u << 26;
    submit(qts, 0, 2, &t);
    g_assert_cmphex(qtest_readq(qts, DST + 0x1000), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(0)), ==, 0x0134);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 1);
    qtest_writeq(qts, INTA_CLEAR(VINT), 1);
    /* EVT_NUM 0xFFFF: none either */
    qtest_writel(qts, CHRT_CTL(0), CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(0)), ==, 0);
    qtest_writeq(qts, CHNRT_OES(0), 0xffff);
    qtest_writel(qts, CHRT_CTL(0), CTL_EN);
    t = tr_copy(SRC, DST + 0x2000, 64, 2);
    submit(qts, 0, 0, &t);
    g_assert_true(same(qts, SRC, DST + 0x2000, 64));
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 0);
    qtest_quit(qts);
}

/* 4D patterns on both sides; a 2D type 10 ignores ICNT2/3 */
static void test_patterns(void)
{
    QTestState *qts = start();
    TR t = {
        .flags = 9,                     /* repacking: DICNT0-3 */
        /* 4 bytes x 3 rows (stride 16) x 2 planes (stride 64) */
        .icnt = { 4, 3, 2, 1 }, .dim = { 0, 16, 64, 0 }, .addr = SRC,
        /* packed: 24 bytes */
        .dicnt = { 24, 1, 1, 1 }, .ddim = { 0, 24, 24, 24 }, .daddr = DST,
    };
    uint8_t got[24], want[24], src[128];

    fill(qts, SRC, 9, 128);
    qtest_memread(qts, SRC, src, 128);
    chan_open(qts, 1, 0);
    submit(qts, 1, 1, &t);
    for (int p = 0; p < 2; p++) {
        for (int r = 0; r < 3; r++) {
            memcpy(want + p * 12 + r * 4, src + p * 64 + r * 16, 4);
        }
    }
    qtest_memread(qts, DST, got, 24);
    g_assert_cmpmem(got, 24, want, 24);

    /* type 10: 2 rows of 8, stride 32 -> 2 rows of 8, stride 8 */
    t = (TR) {
        .flags = 10,
        .icnt = { 8, 2, 5, 5 }, .dim = { 0, 32, 999, 999 }, .addr = SRC,
        .dicnt = { 8, 2, 7, 7 }, .ddim = { 0, 8, 999, 999 },
        .daddr = DST + 0x100,
    };
    submit(qts, 1, 1, &t);
    memcpy(want, src, 8);
    memcpy(want + 8, src + 32, 8);
    qtest_memread(qts, DST + 0x100, got, 16);
    g_assert_cmpmem(got, 16, want, 16);
    /* type 8 has no DICNT (Table 10-59): words 14-15 are not read */
    t = (TR) {
        .flags = 8,
        .icnt = { 4, 2, 1, 1 }, .dim = { 0, 16, 0, 0 }, .addr = SRC,
        .dicnt = { 7, 7, 7, 7 }, .ddim = { 0, 32, 0, 0 },
        .daddr = DST + 0x300,
    };
    submit(qts, 1, 1, &t);
    qtest_memread(qts, DST + 0x300, got, 4);
    g_assert_cmpmem(got, 4, src, 4);
    qtest_memread(qts, DST + 0x320, got, 4);
    g_assert_cmpmem(got, 4, src + 16, 4);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(1)) & 0xff, ==, 0);
    /* type 11: DICNT0/1 only (Table 10-62), DICNT2/3 not read */
    t = (TR) {
        .flags = 11,
        .icnt = { 8, 1, 9, 9 }, .addr = SRC,
        .dicnt = { 4, 2, 5, 5 }, .ddim = { 0, 16, 0, 0 },
        .daddr = DST + 0x400,
    };
    submit(qts, 1, 1, &t);
    qtest_memread(qts, DST + 0x410, got, 4);
    g_assert_cmpmem(got, 4, src + 4, 4);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(1)) & 0xff, ==, 0);
    /* a zero ICNT1 counts as 1 (TRM 10.1.2.3.5.16) */
    t = tr_copy(SRC, DST + 0x500, 16, 0);
    t.icnt[1] = 0;
    submit(qts, 1, 1, &t);
    g_assert_true(same(qts, SRC, DST + 0x500, 16));
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(1)) & 0xff, ==, 0);
    /* type 5 (cache warm) completes with no data */
    t = tr_copy(SRC, DST + 0x200, 16, 0);
    t.flags = 5;
    submit(qts, 1, 1, &t);
    g_assert_cmpuint(tr_cnt(qts, 1), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST + 0x200), ==, 0);
    qtest_quit(qts);
}

/*
 * TRIGGER0 = 1 (GLOBAL_TRIGGER0 of CHRT_SWTRIG), type 0 (one ICNT1
 * row per trigger) and EVENT_SIZE 1: one row and one event per trigger.
 */
static void test_trigger_events(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0);

    t.icnt[1] = 3;
    t.dicnt[1] = 3;
    t.dim[1] = t.ddim[1] = 16;
    t.flags |= (1u << 6) | (1u << 8);   /* EVENT_SIZE 1, TRIGGER0 global 0 */
    map_event(qts);
    fill(qts, SRC, 1, 48);
    chan_open(qts, 2, 0);
    submit(qts, 2, 0, &t);
    g_assert_cmpuint(tr_cnt(qts, 2), ==, 1);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    for (int row = 0; row < 3; row++) {
        /* a trigger of the other kind does nothing */
        qtest_writeq(qts, CHRT_SWTRIG(2), 2);
        g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 0);
        qtest_writeq(qts, CHRT_SWTRIG(2), 1);
        g_assert_cmphex(qtest_readq(qts, CHRT_SWTRIG(2)), ==, 0);
        g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 1);
        g_assert_true(same(qts, SRC, DST, 16 * (row + 1)));
        g_assert_cmphex(qtest_readq(qts, DST + 16 * (row + 1)), ==, 0);
        qtest_writeq(qts, INTA_CLEAR(VINT), 1);
    }
    g_assert_cmpuint(tr_cnt(qts, 2), ==, 0);
    qtest_quit(qts);
}

/* The TR FIFO: four TRs, the atomic and DEBUG views; full; atomic set */
static void test_fifo(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0x10);

    t.flags |= 3u << 8;                 /* TRIGGER0 local trigger 0 */
    chan_open(qts, 3, 0);
    for (int i = 0; i < 4; i++) {
        t.flags = (t.flags & ~0xff0000u) | ((0x10u + i) << 16);
        t.daddr = DST + 0x100 * i;
        submit(qts, 3, 2, &t);
    }
    g_assert_cmpuint(tr_cnt(qts, 3), ==, 4);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(3)) >> 61, ==, 4);  /* ACTIVE */
    /* CURR_TR and NEXT_TR 0-2 show the FIFO, word 0 = FLAGS | ICNT0/1 */
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, ATOMIC(3) + 0x40 * i) >> 16, ==,
                        0x10u + i);
        g_assert_cmphex(qtest_readq(qts, ATOMIC(3) + 0x40 * i + 0x28), ==,
                        DST + 0x100 * i);
    }
    /* full: a fifth is refused */
    submit(qts, 3, 2, &t);
    g_assert_cmpuint(tr_cnt(qts, 3), ==, 4);
    /* a write to the atomic set (no 64-byte burst) is refused */
    qtest_writeq(qts, ATOMIC(3), 0x0000001000000008ULL);
    g_assert_cmphex(qtest_readl(qts, ATOMIC(3)) >> 16, ==, 0x10);
    /* each local trigger runs one TR */
    for (int i = 0; i < 4; i++) {
        qtest_writeq(qts, CHRT_SWTRIG(3), 4);
        g_assert_cmpuint(tr_cnt(qts, 3), ==, 3 - i);
    }
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(3)) >> 61, ==, 0);
    qtest_quit(qts);
}

/* Refusals: not enabled, owned by the UDMA, unsupported TR type */
static void test_refused(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0);

    fill(qts, SRC, 5, 16);
    submit(qts, 4, 2, &t);                      /* not enabled */
    g_assert_cmpuint(tr_cnt(qts, 4), ==, 0);
    chan_open(qts, 4, 1ULL << 19);              /* CHAN_TYPE_OWNER: PSI-L */
    submit(qts, 4, 2, &t);
    g_assert_cmpuint(tr_cnt(qts, 4), ==, 0);
    qtest_writel(qts, CHRT_CTL(4), CTL_TDOWN);
    chan_open(qts, 4, 0);
    t.flags = 15;                               /* not in CAPABILITIES */
    submit(qts, 4, 2, &t);
    g_assert_cmpuint(tr_cnt(qts, 4), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    /* no fourth nonatomic set */
    t = tr_copy(SRC, DST, 16, 0);
    submit(qts, 4, 3, &t);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    submit(qts, 4, 0, &t);
    g_assert_true(same(qts, SRC, DST, 16));
    qtest_quit(qts);
}

/* Teardown: waits for the FIFO, refuses new TRs; forced: drops it */
static void test_teardown(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 32, 0);

    fill(qts, SRC, 7, 32);
    t.flags |= 1u << 8;
    chan_open(qts, 6, 0);
    submit(qts, 6, 2, &t);
    qtest_writel(qts, CHRT_CTL(6), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(6)), ==, CTL_EN | CTL_TDOWN);
    submit(qts, 6, 2, &t);                      /* refused */
    g_assert_cmpuint(tr_cnt(qts, 6), ==, 1);
    qtest_writeq(qts, CHRT_SWTRIG(6), 1);
    g_assert_true(same(qts, SRC, DST, 32));
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(6)), ==, 0);
    g_assert_cmpuint(tr_cnt(qts, 6), ==, 0);
    /* idle teardown: at once (PDK polls ENABLE for 0) */
    qtest_writel(qts, CHRT_CTL(6), CTL_EN);
    qtest_writel(qts, CHRT_CTL(6), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(6)), ==, 0);
    /* forced: the waiting TR goes, nothing written */
    qtest_writel(qts, CHRT_CTL(6), CTL_EN);
    t.daddr = DST + 0x100;
    submit(qts, 6, 2, &t);
    qtest_writel(qts, CHRT_CTL(6), CTL_EN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(6)), ==, 0);
    g_assert_cmpuint(tr_cnt(qts, 6), ==, 0);
    qtest_writeq(qts, CHRT_SWTRIG(6), 1);
    g_assert_cmphex(qtest_readq(qts, DST + 0x100), ==, 0);
    qtest_quit(qts);
}

/* PAUSE holds the next TR; clearing it lets the TR run */
static void test_pause(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0);

    fill(qts, SRC, 11, 16);
    chan_open(qts, 7, 0);
    qtest_writel(qts, CHRT_CTL(7), CTL_EN | CTL_PAUSE);
    submit(qts, 7, 2, &t);
    g_assert_cmpuint(tr_cnt(qts, 7), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_writel(qts, CHRT_CTL(7), CTL_EN);
    g_assert_cmpuint(tr_cnt(qts, 7), ==, 0);
    g_assert_true(same(qts, SRC, DST, 16));
    qtest_quit(qts);
}

/* A STATIC TR stays: each whole-TR trigger runs it again (TRM 10.4.3.1.5) */
static void test_static(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0);

    t.flags |= (1u << 4) | (1u << 8) | (3u << 10);  /* STATIC, trig whole */
    chan_open(qts, 8, 0);
    fill(qts, SRC, 1, 16);
    submit(qts, 8, 2, &t);
    qtest_writeq(qts, CHRT_SWTRIG(8), 1);
    g_assert_true(same(qts, SRC, DST, 16));
    g_assert_cmpuint(tr_cnt(qts, 8), ==, 1);
    fill(qts, SRC, 100, 16);
    g_assert_false(same(qts, SRC, DST, 16));
    qtest_writeq(qts, CHRT_SWTRIG(8), 1);
    g_assert_true(same(qts, SRC, DST, 16));
    /* the teardown ends it once it has run again */
    qtest_writel(qts, CHRT_CTL(8), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(8)), ==, CTL_EN | CTL_TDOWN);
    qtest_writeq(qts, CHRT_SWTRIG(8), 1);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(8)), ==, 0);
    qtest_quit(qts);
}

/* Errors: bus error, zero count, unequal totals; PAUSE_ON_ERR */
static void test_errors(void)
{
    QTestState *qts = start();
    TR t = tr_copy(HOLE, DST, 16, 0x33);

    map_event(qts);
    chan_open(qts, 17, 0);
    submit(qts, 17, 2, &t);
    /*
     * the TR ends, with its event; transfer error, INFO 9 (8: a read,
     * 10.1.2.4.1.1.1), T_ERR17
     */
    g_assert_cmpuint(tr_cnt(qts, 17), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(17)) & 0xffff, ==, 0x3391);
    g_assert_cmphex(qtest_readq(qts, CAUSE(1)), ==, 1ULL << 5);
    g_assert_cmphex(qtest_readq(qts, CAUSE(0)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 1);
    /* the teardown clears the error */
    qtest_writel(qts, CHRT_CTL(17), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(17)) & 0xff, ==, 0);
    g_assert_cmphex(qtest_readq(qts, CAUSE(1)), ==, 0);

    /* a write error: INFO 1 */
    chan_open(qts, 17, 0);
    t = tr_copy(SRC, HOLE, 16, 0x34);
    submit(qts, 17, 2, &t);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(17)) & 0xffff, ==, 0x3411);
    qtest_writel(qts, CHRT_CTL(17), CTL_EN | CTL_TDOWN);

    /*
     * after the error the TR writes nothing more (10.4.3.4 flush): part 1
     * of 3 (row 1 of plane 0) reads the hole, part 2 (plane 1) stays
     */
    chan_open(qts, 17, 0);
    fill(qts, MSMC, 4, 0x200);
    t = (TR) {
        .flags = 8 | (0x35 << 16),
        .icnt = { 16, 2, 2, 1 }, .addr = MSMC,
        .dim = { 0, (int32_t)(HOLE - MSMC), 0x100, 0 },
        .ddim = { 0, 16, 32, 0 }, .daddr = DST + 0x600,
    };
    submit(qts, 17, 2, &t);
    g_assert_true(same(qts, MSMC, DST + 0x600, 16));
    g_assert_cmphex(qtest_readq(qts, DST + 0x620), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(17)) & 0xffff, ==, 0x3591);
    qtest_writel(qts, CHRT_CTL(17), CTL_EN | CTL_TDOWN);

    /* ICNT0 0: no data, error 3/0; totals that differ: 3/0 too */
    chan_open(qts, 17, 0);
    fill(qts, SRC, 2, 16);
    t = tr_copy(SRC, DST, 16, 0);
    t.icnt[0] = 0;
    submit(qts, 17, 2, &t);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(17)) & 0xff, ==, 0x03);
    qtest_writel(qts, CHRT_CTL(17), CTL_EN | CTL_TDOWN);
    chan_open(qts, 17, 0);
    t = tr_copy(SRC, DST, 16, 0);
    t.flags = 9;                        /* repacking: DICNT counts */
    t.dicnt[0] = 8;
    submit(qts, 17, 2, &t);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(17)) & 0xff, ==, 0x03);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_writel(qts, CHRT_CTL(17), CTL_EN | CTL_TDOWN);

    /* PAUSE_ON_ERR: after the error the next TR waits for the teardown */
    chan_open(qts, 17, 1ULL << 31);
    t = tr_copy(HOLE, DST, 16, 0);
    t.flags |= 1u << 8;                 /* waits for a trigger */
    submit(qts, 17, 2, &t);
    t = tr_copy(SRC, DST, 16, 0);
    submit(qts, 17, 2, &t);
    qtest_writeq(qts, CHRT_SWTRIG(17), 1);
    g_assert_cmpuint(tr_cnt(qts, 17), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(17)), ==, CTL_EN | CTL_PAUSE);
    qtest_writel(qts, CHRT_CTL(17), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(17)), ==, 0);
    g_assert_cmpuint(tr_cnt(qts, 17), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_quit(qts);
}

/*
 * The write that holds word 0 (bits 31:0 of SUBMIT_WORD0_1) submits: a
 * 32-bit write at +0 as TI's PDK does it (CSL_druChSubmitTr: words 1-15,
 * then word 0), or a 64-bit write; a 32-bit write at +4 (ICNT0/1) only
 * stores
 */
static void test_submit_word0(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 32, 0x41);
    uint8_t b[64];

    fill(qts, SRC, 13, 32);
    chan_open(qts, 9, 0);
    tr_bytes(&t, b);
    for (int i = 15; i >= 1; i--) {
        qtest_writel(qts, CORE(9, 0) + 4 * i, ldl_le_p(b + 4 * i));
    }
    g_assert_cmpuint(tr_cnt(qts, 9), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_writel(qts, CORE(9, 0), ldl_le_p(b));
    g_assert_true(same(qts, SRC, DST, 32));
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(9)) & 0xffff, ==, 0x4100);
    /* a 64-bit write of WORD0_1 */
    t = tr_copy(SRC, DST + 0x100, 32, 0x42);
    tr_bytes(&t, b);
    for (int i = 1; i < 8; i++) {
        qtest_writeq(qts, CORE(9, 1) + 8 * i, ldq_le_p(b + 8 * i));
    }
    qtest_writeq(qts, CORE(9, 1), ldq_le_p(b));
    g_assert_true(same(qts, SRC, DST + 0x100, 32));
    qtest_quit(qts);
}

/*
 * TRIGGER1 is reserved for a direct TR (Table 10-52): a TR with only
 * TRIGGER1 runs at once. STATIC is for types 8 and 9 only: a STATIC type
 * 10 TR runs once and goes. FMTFLAGS (Table 10-68, Table 10-89 INFO):
 * beyond DRU_CAPABILITIES (AMODE 2, ELTYPE Ch, DFMT 2, SECTR 2) and
 * within it but not modelled (ELTYPE 8, a repacking element type):
 * unsupported feature, no data. The modelled ELTYPE 1-7 and DFMT 1:
 * j784s4-dru-fmt-test.
 * Circular addressing (AMODE 1): j784s4-dru-nb-behav-test.
 */
static void test_tr_rules(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0x50);
    static const struct {
        uint32_t fmt;
        uint8_t det;
    } fmts[] = {
        { 0x002, 0x44 },                /* AMODE 2: reserved */
        { 0x080, 0x54 },                /* ELTYPE 8: not modelled */
        { 0x0c0, 0x54 },                /* ELTYPE Ch: reserved */
        { 0x200, 0x64 },                /* DFMT 2 (transpose) */
        { 0x2000, 0x74 },               /* SECTR 2 */
    };
    uint8_t b[64];

    fill(qts, SRC, 17, 16);
    chan_open(qts, 10, 0);
    t.flags |= (1u << 12) | (3u << 14);         /* TRIGGER1 global 0 */
    submit(qts, 10, 0, &t);
    g_assert_true(same(qts, SRC, DST, 16));
    g_assert_cmpuint(tr_cnt(qts, 10), ==, 0);
    t = tr_copy(SRC, DST + 0x100, 16, 0x51);
    t.flags = 10 | (1u << 4) | (0x51 << 16);    /* STATIC type 10 */
    submit(qts, 10, 0, &t);
    g_assert_true(same(qts, SRC, DST + 0x100, 16));
    g_assert_cmpuint(tr_cnt(qts, 10), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(fmts); i++) {
        qtest_writel(qts, CHRT_CTL(10), CTL_EN | CTL_TDOWN);
        chan_open(qts, 10, 0);
        t = tr_copy(SRC, DST + 0x200 + 0x100 * i, 16, 0x52 + i);
        tr_bytes(&t, b);
        stl_le_p(b + 32, fmts[i].fmt);
        for (int w = 1; w < 16; w++) {
            qtest_writel(qts, CORE(10, 2) + 4 * w, ldl_le_p(b + 4 * w));
        }
        qtest_writel(qts, CORE(10, 2), ldl_le_p(b));
        g_assert_cmphex(qtest_readq(qts, CHRT_DET(10)) & 0xffff, ==,
                        (0x52 + i) << 8 | fmts[i].det);
        g_assert_cmphex(qtest_readq(qts, DST + 0x200 + 0x100 * i), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 10.1.2.3.4.8 (H61): a TR type with no configuration specific
 * flags carries zeros there; the DRU has none (DRU_CAPABILITIES
 * RSVD_CONF_SPEC), so a nonzero CSF (here SUPR_EVT, bit 26) ends as an
 * unsupported feature, INFO 3 (34h), no data.  Table 10-89 /
 * 10.1.2.4.1.1.4 (H99): with several unsupported fields the engine picks
 * which to report; the DRU reports the first in INFO order (CSF 3,
 * AMODE 4, ELTYPE 5, DFMT 6, SECTR 7).
 */
static void test_unsupported_order(void)
{
    QTestState *qts = start();
    static const struct {
        uint32_t csf, fmt;
        uint8_t det;
    } cases[] = {
        { 1u << 26, 0, 0x34 },                  /* CSF only */
        { 1u << 31, 0x2202, 0x34 },             /* CSF + AMODE/DFMT/SECTR */
        { 0, 0x2202, 0x44 },                    /* AMODE 2, DFMT 2, SECTR 2 */
        { 0, 0x22c0, 0x54 },                    /* ELTYPE Ch, DFMT, SECTR */
        { 0, 0x2200, 0x64 },                    /* DFMT 2, SECTR 2 */
    };
    uint8_t b[64];

    fill(qts, SRC, 23, 16);
    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        TR t = tr_copy(SRC, DST + 0x100 * i, 16, 0x60 + i);

        chan_open(qts, 11, 0);
        t.flags |= cases[i].csf;
        tr_bytes(&t, b);
        stl_le_p(b + 32, cases[i].fmt);
        for (int w = 1; w < 16; w++) {
            qtest_writel(qts, CORE(11, 0) + 4 * w, ldl_le_p(b + 4 * w));
        }
        qtest_writel(qts, CORE(11, 0), ldl_le_p(b));
        g_assert_cmphex(qtest_readq(qts, CHRT_DET(11)) & 0xffff, ==,
                        (0x60 + i) << 8 | cases[i].det);
        g_assert_cmphex(qtest_readq(qts, DST + 0x100 * i), ==, 0);
        qtest_writel(qts, CHRT_CTL(11), CTL_EN | CTL_TDOWN);
    }
    qtest_quit(qts);
}

/* The SET registers send no global event (the local lines only) */
static void test_set_regs(void)
{
    QTestState *qts = start();

    map_event(qts);
    chan_open(qts, 0, 0);
    qtest_writeq(qts, DRU_SET + 0x40, 1);
    qtest_writeq(qts, DRU_SET + 0x80, 1);
    qtest_writeq(qts, DRU_SET + 0xc0, 1);
    qtest_writeq(qts, DRU_SET, 1);
    g_assert_cmphex(qtest_readq(qts, DRU_SET + 0x40), ==, 0);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 0);
    qtest_quit(qts);
}

/*
 * DRU0's CMMU and uTLB registers (sheet 063, the uTLB arrays 8 x 40h as
 * sheet 40): TI's resets, the R/W fields stored, W fields and R fields
 * read 0, TLB_INV sets TLB_INVC COMP, a system reset restores the resets.
 */
static const struct {
    uint32_t off;
    uint64_t rw;
} mmu_rw[] = {
    { 0xA100, 0x81ff00ffffffffffULL }, { 0xA140, ~0ULL },
    { 0xA280, 0x1 }, { 0xA400, 0x80000000000000ffULL },
    { 0xA440, 0x1ffff }, { 0xA480, 0x1ffff },
    { 0xA4C0, 0xff00ffffffffffULL }, { 0xA500, 0xff00ffffffffffULL },
    { 0xA540, ~0ULL }, { 0xA800, 0x80000000000000ffULL },
    { 0xA840, 0x1ffff }, { 0xA880, 0x1ffff },
    { 0xA8C0, 0xff00ffffffffffULL }, { 0xA900, 0xff00ffffffffffULL },
    { 0xA940, ~0ULL }, { 0xAC00, 0x80000000000000ffULL },
    { 0xAC40, 0x1ffff }, { 0xAC80, 0x1ffff },
    { 0xACC0, 0xff00ffffffffffULL }, { 0xAD00, 0xff00ffffffffffULL },
    { 0xAD40, ~0ULL }, { 0xB800, 0x3f }, { 0xB840, 0x7fffe },
    { 0xB880, 0xff00ffffffffffULL },
    /* uTLB RD/WR MATCH and ATTR, entry 0 and 7 */
    { 0xC000, 0xfffff71fffffffffULL }, { 0xC1C0, 0xfffff71fffffffffULL },
    { 0xD000, 0xffffffff0fffffffULL }, { 0xD1C0, 0xffffffff0fffffffULL },
    { 0xE000, 0xfffff71fffffffffULL }, { 0xE1C0, 0xfffff71fffffffffULL },
    { 0xF000, 0xffffffff0fffffffULL }, { 0xF1C0, 0xffffffff0fffffffULL },
};

static void test_mmu_regs(void)
{
    /* W only (TLB_DBG, TDAR x4) and R only (TLB_DBG_DATA0/1) */
    static const uint32_t zero[] = {
        0xA2C0, 0xA300, 0xA340, 0xA580, 0xA980, 0xAD80, 0xB8C0,
    };
    QTestState *qts = start();

    g_assert_cmphex(qtest_readq(qts, DRU + 0xA000), ==, 0x60F00000);
    qtest_writeq(qts, DRU + 0xA000, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA000), ==, 0x60F00000);
    for (int i = 0; i < ARRAY_SIZE(mmu_rw); i++) {
        g_assert_cmphex(qtest_readq(qts, DRU + mmu_rw[i].off), ==, 0);
        qtest_writeq(qts, DRU + mmu_rw[i].off, ~0ULL);
        g_assert_cmphex(qtest_readq(qts, DRU + mmu_rw[i].off), ==,
                        mmu_rw[i].rw);
    }
    for (int i = 0; i < ARRAY_SIZE(zero); i++) {
        qtest_writeq(qts, DRU + zero[i], ~0ULL);
        g_assert_cmphex(qtest_readq(qts, DRU + zero[i]), ==, 0);
    }
    /* uTLB entries are separate registers; 32-bit halves */
    qtest_writeq(qts, DRU + 0xC040, 0);
    qtest_writel(qts, DRU + 0xC044, 0x80000000);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xC040), ==, 0x8000000000000000ULL);
    g_assert_cmphex(qtest_readl(qts, DRU + 0xC044), ==, 0x80000000);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xC080), ==, 0);
    /* reserved offsets: read 0, take no write */
    qtest_writeq(qts, DRU + 0xA008, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA008), ==, 0);
    qtest_writeq(qts, DRU + 0xC200, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xC200), ==, 0);
    /* TLB_INV: COMP in TLB_INVC set by the write, cleared by software */
    qtest_writeq(qts, DRU + 0xA280, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA280), ==, 0);
    qtest_writeq(qts, DRU + 0xA200, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA200), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA280), ==, 1);
    qtest_writeq(qts, DRU + 0xA280, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA280), ==, 0);
    /* system reset: TI's resets */
    qtest_writeq(qts, DRU + 0xA400, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA400), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xC040), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU + 0xA000), ==, 0x60F00000);
    qtest_quit(qts);
}

/*
 * DRU0's initiator firewall 284 (TRM appendix initiator firewalls:
 * COMPUTE_CLUSTER_J7AHP_MAIN_0_DRU0, interface DRU_0_MSMC, every address;
 * its _FW at 0x45047000, logged in the DRU0_FW GLB at 0x45BC7000) checks
 * every data access of DRU0's transfers. Region 0 over every address,
 * one slot for Priv-ID 91: a copy by DRU0 (the fwl's other-privid, 90
 * here) is blocked at its first read, code 3, nothing lands, the channel
 * reports a read bus error (TYPE 1, INFO READ | CBA error: 0x91) with the
 * TR's event. The slot for Priv-ID 90: the copy lands.
 */
#define FW284(r, w)         (0x45047000ULL + (r) * 0x20 + (w) * 4)
#define GLB_DRU0_FW         0x45bc7000ULL

static void test_initiator_fw(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 256, 0x31);

    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': 90 } }"));
    map_event(qts);
    fill(qts, SRC, 5, 256);
    qtest_writel(qts, FW284(0, 0), 0);
    qtest_writel(qts, FW284(0, 4), 0);                  /* START_L/H */
    qtest_writel(qts, FW284(0, 5), 0);
    qtest_writel(qts, FW284(0, 6), 0xffffffff);         /* END_L/H */
    qtest_writel(qts, FW284(0, 7), 0xffff);
    qtest_writel(qts, FW284(0, 1), 0x5bffff);           /* Priv-ID 91 */
    qtest_writel(qts, FW284(0, 2), 0);
    qtest_writel(qts, FW284(0, 3), 0);
    qtest_writel(qts, FW284(0, 0), 0xa);
    chan_open(qts, 1, 0);
    submit(qts, 1, 0, &t);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(1)) & 0xffff, ==, 0x3191);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(VINT)), ==, 1);
    qtest_writeq(qts, INTA_CLEAR(VINT), 1);
    /* the logger: firewall 284, code 3 (Priv-ID), the source address */
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0_FW + 0x24), ==,
                    1u << 24 | 284u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0_FW + 0x28) >> 16, ==, 3);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0_FW + 0x2c), ==,
                    (uint32_t)SRC);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0_FW + 0x34) & 0xff, ==, 90);
    /* the slot for Priv-ID 90: the same copy lands */
    qtest_writel(qts, FW284(0, 1), 0x5affff);
    qtest_writel(qts, CHRT_CTL(1), CTL_EN | CTL_TDOWN);
    chan_open(qts, 1, 0);
    t.flags = (t.flags & 0xff00ffff) | 0x32u << 16;
    submit(qts, 1, 0, &t);
    g_assert_true(same(qts, SRC, DST, 256));
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(1)) & 0xffff, ==, 0x3200);
    qtest_quit(qts);
}

/*
 * QUEUE_STATUS_j: TOTAL counts the channels of queue j holding a TR,
 * TOP names the lowest (the one served first); 0 with no TR, other
 * queues untouched
 */
static void test_queue_status(void)
{
    QTestState *qts = start();
    TR t = tr_copy(SRC, DST, 16, 0);
    TR u = tr_copy(SRC, DST + 0x100, 16, 0);

    t.flags |= 1u << 8;                 /* TRIGGER0 global 0 */
    u.flags |= 1u << 8;
    fill(qts, SRC, 7, 16);
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==, 0);
    chan_open(qts, 5, 0);
    chan_open(qts, 2, 0);
    submit(qts, 5, 0, &u);
    /* one channel: TOTAL 1, TOP 5 */
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==,
                    1ULL << 27 | 5ULL << 18 | 1ULL << 9 | 5);
    submit(qts, 2, 0, &t);
    submit(qts, 2, 1, &t);
    /* two channels (channel 2 with two TRs counts once): TOP 2 */
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==,
                    2ULL << 27 | 2ULL << 18 | 2ULL << 9 | 2);
    for (int j = 0; j < 7; j++) {
        if (j != 3) {
            g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(j)), ==, 0);
        }
    }
    /* channel 2's two TRs run: channel 5 is left */
    qtest_writeq(qts, CHRT_SWTRIG(2), 1);
    g_assert_cmpuint(tr_cnt(qts, 2), ==, 1);
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==,
                    2ULL << 27 | 2ULL << 18 | 2ULL << 9 | 2);
    qtest_writeq(qts, CHRT_SWTRIG(2), 1);
    g_assert_cmpuint(tr_cnt(qts, 2), ==, 0);
    g_assert_true(same(qts, SRC, DST, 16));
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==,
                    1ULL << 27 | 5ULL << 18 | 1ULL << 9 | 5);
    qtest_writeq(qts, CHRT_SWTRIG(5), 1);
    g_assert_cmpuint(tr_cnt(qts, 5), ==, 0);
    g_assert_true(same(qts, SRC, DST + 0x100, 16));
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==, 0);
    /* written: read-only, nothing changes */
    qtest_writeq(qts, DRU_QSTATUS(3), ~0ULL);
    g_assert_cmphex(qtest_readq(qts, DRU_QSTATUS(3)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dru/regs", test_regs);
    qtest_add_func("/j784s4-dru/direct-memcpy", test_direct_memcpy);
    qtest_add_func("/j784s4-dru/patterns", test_patterns);
    qtest_add_func("/j784s4-dru/trigger-events", test_trigger_events);
    qtest_add_func("/j784s4-dru/fifo", test_fifo);
    qtest_add_func("/j784s4-dru/refused", test_refused);
    qtest_add_func("/j784s4-dru/teardown", test_teardown);
    qtest_add_func("/j784s4-dru/pause", test_pause);
    qtest_add_func("/j784s4-dru/static", test_static);
    qtest_add_func("/j784s4-dru/errors", test_errors);
    qtest_add_func("/j784s4-dru/set-regs", test_set_regs);
    qtest_add_func("/j784s4-dru/submit-word0", test_submit_word0);
    qtest_add_func("/j784s4-dru/tr-rules", test_tr_rules);
    qtest_add_func("/j784s4-dru/initiator-fw", test_initiator_fw);
    qtest_add_func("/j784s4-dru/mmu-regs", test_mmu_regs);
    qtest_add_func("/j784s4-dru/queue-status", test_queue_status);
    qtest_add_func("/j784s4-dru/unsupported-order", test_unsupported_order);
    return g_test_run();
}
