/*
 * QTest: the main UDMA's external UTC channels (echans) feeding DRU0 over
 * PSI-L (TRM SPRUJ52E 10.1.1.7, 10.1.1.8, 10.1.3.21, 10.4.1 "TRs from
 * UDMA", 10.4.3.1.3.2).
 *
 * Echan k is main UDMA Tx channel 85 + k (CAP2: 85 tchans, 256 echans):
 * its TCHAN / TCHANRT registers and Tx ring after the tchans'. GCFG
 * UTC_CTRL gives the first UTC thread: echan k sends each TR record of a
 * descriptor whole to PSI-L thread (UTC_CTRL | 8000h) + k. DRU0's 32
 * channels are threads C800h-C81Fh (TRM Table 5-71); a channel whose
 * CHNRT_CFG CHAN_TYPE_OWNER (bit 19) is 1 takes them. The DRU answers
 * each TR with one Transfer Response, which the echan writes into the
 * descriptor as it does for its own TRs; TCHAN_TCREDIT COUNT goes down by
 * one per TR sent and up by one per response.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

/* DRU0 (TRM 10.4.3) */
#define DRU                 0x6D000000ULL
#define CHNRT_CFG(c)        (DRU + 0x40000 + (c) * 0x100)
#define CHNRT_OES(c)        (DRU + 0x40020 + (c) * 0x100)
#define CHNRT_SCHED(c)      (DRU + 0x40060 + (c) * 0x100)
#define CHRT_CTL(c)         (DRU + 0x60000 + (c) * 0x100)
#define CHRT_SWTRIG(c)      (DRU + 0x60008 + (c) * 0x100)
#define CHRT_DET(c)         (DRU + 0x60010 + (c) * 0x100)
#define DRU_CTL_EN          0x80000000u
#define CFG_OWNER           (1ULL << 19)

/*
 * The VPAC / DMPAC UTC DRUs (TRM Table 5-71 VPAC/DMPAC threads
 * 4820h-48FFh; TI's PDK csl_psilcfg_thread_map.h: VPAC_TC0_CC 4820h 32,
 * VPAC_TC1_CC 4840h 64, VPAC1_TC0_CC 4880h 32, VPAC1_TC1_CC 48A0h 64,
 * DMPAC_TC0_CC 48E0h 32): with UTC_CTRL 4800h, echan k = thread 4800h + k
 */
typedef struct Utc {
    const char *name;
    uint64_t base;
    uint32_t first_echan;
    uint32_t chans;
} Utc;

static const Utc utcs[] = {
    { "VPAC0 UTC0", 0x03a00000ULL, 0x20, 32 },
    { "VPAC0 UTC1", 0x03b00000ULL, 0x40, 64 },
    { "VPAC1 UTC0", 0x03e00000ULL, 0x80, 32 },
    { "VPAC1 UTC1", 0x03f00000ULL, 0xa0, 64 },
    { "DMPAC0_DRU_0", 0x0f600000ULL, 0xe0, 32 },
};

/* Main UDMA (sheets 208/209) */
#define GCFG_UTC_CTRL       0x3115001CULL
#define TCHAN_CFG(c)        (0x30b00000ULL + (c) * 0x100)
#define TCHANRT(c)          (0x35000000ULL + (c) * 0x1000)
#define T_CFG               0x00
#define T_CREDIT            0x04
#define T_CQ                0x14
#define T_OES               0x20
#define RT_PCNT             0x400
#define UDMA_CTL_EN         (1U << 31)
#define TCHANS              85
#define ECHAN(k)            (TCHANS + (k))
#define CHAN_3RDP_PBRR      10

/* Main ring accelerator: ring mode, 8-byte elements */
#define RA_CFG(r)           (0x31080000ULL + 0x100ULL * (r))
#define RA_RT(r)            (0x3c000000ULL + 0x1000ULL * (r))
#define RA_DB               0x10
#define RA_OCC              0x18

#define RAM                 0x80000000ULL
#define TXR_MEM(k)          (RAM + 0x400000 + (k) * 0x100)
#define CQ_MEM              (RAM + 0x110000)
#define DESC                (RAM + 0x120000)
#define SRC                 (RAM + 0x200000)
#define DST                 (RAM + 0x300000)
#define CQ                  880

/*
 * A TR record of the 4D layout (Table 10-59): ICNT1-3 (0 written as 1)
 * and the strides on both sides; the destination counts are the
 * source's
 */
typedef struct TR {
    uint32_t flags;
    uint16_t icnt0;
    uint64_t addr;
    uint64_t daddr;
    uint16_t icnt[3];
    int32_t dim[3];
    int32_t ddim[3];
} TR;

static void ring_setup(QTestState *qts, int ring, uint64_t base,
                       uint32_t count)
{
    qtest_writel(qts, RA_CFG(ring) + 0x40, (uint32_t)base);
    qtest_writel(qts, RA_CFG(ring) + 0x44, base >> 32);
    qtest_writel(qts, RA_CFG(ring) + 0x48, (1U << 24) | count);
}

static uint32_t occ(QTestState *qts, int ring)
{
    return qtest_readl(qts, RA_RT(ring) + RA_OCC) & 0x1fffff;
}

/* Waits up to 0.5 s for ring @ring to hold @n elements */
static void wait_occ(QTestState *qts, int ring, uint32_t n)
{
    for (int i = 0; i < 500 && occ(qts, ring) != n; i++) {
        g_usleep(1000);
    }
    g_assert_cmpuint(occ(qts, ring), ==, n);
}

/* Lets the bottom halves run a while (for "nothing happens" checks) */
static void settle(QTestState *qts)
{
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(qts, 1000);
        g_usleep(1000);
    }
}

static void fill(QTestState *qts, uint64_t a, uint8_t seed, size_t n)
{
    g_autofree uint8_t *b = g_malloc(n);

    for (size_t i = 0; i < n; i++) {
        b[i] = seed + i * 13;
    }
    qtest_memwrite(qts, a, b, n);
}

static bool same(QTestState *qts, uint64_t a, uint64_t b, size_t n)
{
    g_autofree uint8_t *x = g_malloc(n);
    g_autofree uint8_t *y = g_malloc(n);

    qtest_memread(qts, a, x, n);
    qtest_memread(qts, b, y, n);
    return memcmp(x, y, n) == 0;
}

/* A DRU0 channel the UDMA owns (CHAN_TYPE_OWNER 1), queue 0, no event */
static void dru_chan(QTestState *qts, int ch, bool enable)
{
    qtest_writel(qts, CHRT_CTL(ch), 0);
    qtest_writeq(qts, CHNRT_CFG(ch), CFG_OWNER);
    qtest_writeq(qts, CHNRT_OES(ch), 0xffff);
    qtest_writeq(qts, CHNRT_SCHED(ch), 0);
    if (enable) {
        qtest_writel(qts, CHRT_CTL(ch), DRU_CTL_EN);
    }
}

/*
 * Echan @k: type 10 (third party, by reference), CQ, @credit, enabled;
 * the CQ ring set up only when @cq (a ring set up again starts empty)
 */
static void echan_cfg(QTestState *qts, int k, uint32_t credit, bool cq)
{
    ring_setup(qts, ECHAN(k), TXR_MEM(k), 16);
    if (cq) {
        ring_setup(qts, CQ, CQ_MEM, 16);
    }
    qtest_writel(qts, TCHAN_CFG(ECHAN(k)) + T_CFG, CHAN_3RDP_PBRR << 16);
    qtest_writel(qts, TCHAN_CFG(ECHAN(k)) + T_CQ, CQ);
    qtest_writel(qts, TCHAN_CFG(ECHAN(k)) + T_OES, 0xffff);
    qtest_writel(qts, TCHAN_CFG(ECHAN(k)) + T_CREDIT, credit);
    qtest_writel(qts, TCHANRT(ECHAN(k)), UDMA_CTL_EN);
}

static void echan_open(QTestState *qts, int k, uint32_t credit)
{
    echan_cfg(qts, k, credit, true);
}

/* Channel @ch of the UTC DRU at @base, owned by the UDMA, enabled */
static void utc_chan(QTestState *qts, uint64_t base, int ch)
{
    qtest_writel(qts, base + 0x60000 + ch * 0x100, 0);
    qtest_writeq(qts, base + 0x40000 + ch * 0x100, CFG_OWNER);
    qtest_writeq(qts, base + 0x40020 + ch * 0x100, 0xffff);
    qtest_writeq(qts, base + 0x40060 + ch * 0x100, 0);
    qtest_writel(qts, base + 0x60000 + ch * 0x100, DRU_CTL_EN);
}

/*
 * A TR descriptor of @n 64-byte TR records (Table 10-42), its responses
 * 0xff until written, pushed to echan @k's Tx ring as its element @slot
 */
static void desc_push_at(QTestState *qts, int k, uint64_t d, const TR *t,
                         int n, int slot)
{
    uint8_t z[64 * 5] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, (3U << 30) | (n - 1));
    qtest_writel(qts, d + 4, 2U << 24);
    qtest_writel(qts, d + 8, CQ);
    for (int i = 0; i < n; i++) {
        uint64_t r = d + 64 * (1 + i);

        uint16_t c1 = t[i].icnt[0] ? t[i].icnt[0] : 1;
        uint16_t c2 = t[i].icnt[1] ? t[i].icnt[1] : 1;
        uint16_t c3 = t[i].icnt[2] ? t[i].icnt[2] : 1;

        /*
         * Type 8 (Table 10-59): ICNT0 bytes, ICNT1-3 loops (one row
         * unless given), the same counts on both sides
         */
        qtest_writel(qts, r, t[i].flags);
        qtest_writew(qts, r + 4, t[i].icnt0);
        qtest_writew(qts, r + 6, c1);
        qtest_writeq(qts, r + 8, t[i].addr);
        qtest_writel(qts, r + 16, t[i].dim[0]);
        qtest_writew(qts, r + 20, c2);
        qtest_writew(qts, r + 22, c3);
        qtest_writel(qts, r + 24, t[i].dim[1]);
        qtest_writel(qts, r + 28, t[i].dim[2]);
        qtest_writel(qts, r + 36, t[i].ddim[0]);
        qtest_writeq(qts, r + 40, t[i].daddr);
        qtest_writel(qts, r + 48, t[i].ddim[1]);
        qtest_writel(qts, r + 52, t[i].ddim[2]);
        qtest_writew(qts, r + 56, t[i].icnt0);
        qtest_writew(qts, r + 58, c1);
        qtest_writew(qts, r + 60, c2);
        qtest_writew(qts, r + 62, c3);
        qtest_writel(qts, d + 64 * (n + 1) + 4 * i, 0xff);
    }
    qtest_writeq(qts, TXR_MEM(k) + 8 * slot, d);
    qtest_writel(qts, RA_RT(ECHAN(k)) + RA_DB, 1);
}

static void desc_push(QTestState *qts, int k, uint64_t d, const TR *t, int n)
{
    desc_push_at(qts, k, d, t, n, 0);
}

static uint32_t resp(QTestState *qts, uint64_t d, int n, int i)
{
    return qtest_readl(qts, d + 64 * (n + 1) + 4 * i);
}

static uint32_t credit(QTestState *qts, int k)
{
    return qtest_readl(qts, TCHAN_CFG(ECHAN(k)) + T_CREDIT) & 7;
}

/*
 * 10.1.1.7 / 10.1.3.21 / 10.4.1: a descriptor of two type 8 TRs on echan
 * 0 (UTC_CTRL C800h) goes to DRU0 channel 0 over PSI-L, the data moves,
 * each TR's Transfer Response (0: complete) is written in the descriptor
 * and the descriptor comes back on the CQ; TCREDIT is back to its value
 */
static void test_tr_to_dru(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t[2] = {
        { .flags = 8, .icnt0 = 256, .addr = SRC, .daddr = DST },
        { .flags = 8, .icnt0 = 128, .addr = SRC + 0x400,
          .daddr = DST + 0x400 },
    };

    fill(qts, SRC, 3, 0x800);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    g_assert_cmphex(qtest_readl(qts, GCFG_UTC_CTRL), ==, 0xc800);
    dru_chan(qts, 0, true);
    echan_open(qts, 0, 2);
    g_assert_cmpuint(credit(qts, 0), ==, 2);
    desc_push(qts, 0, DESC, t, 2);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, CQ_MEM), ==, DESC);
    g_assert_true(same(qts, SRC, DST, 256));
    g_assert_true(same(qts, SRC + 0x400, DST + 0x400, 128));
    g_assert_cmphex(qtest_readq(qts, DST + 256), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST + 0x480), ==, 0);
    g_assert_cmphex(resp(qts, DESC, 2, 0) & 0xff, ==, 0);
    g_assert_cmphex(resp(qts, DESC, 2, 1) & 0xff, ==, 0);
    g_assert_cmpuint(credit(qts, 0), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(ECHAN(0)) + RT_PCNT), ==, 1);
    /* the DRU channel is empty again: TR_CNT 0, no error */
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(0)) & 0xff00ff, ==, 0);
    qtest_quit(qts);
}

/*
 * UTC_CTRL written as the source thread number (4800h) maps the same
 * destination threads (bit 15 forced): echan 3 reaches DRU0 channel 3,
 * and DRU0 channel 0 is not touched
 */
static void test_utc_ctrl_map(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t = { .flags = 8, .icnt0 = 64, .addr = SRC, .daddr = DST };

    fill(qts, SRC, 9, 64);
    qtest_writel(qts, GCFG_UTC_CTRL, 0x4800);
    dru_chan(qts, 0, true);
    dru_chan(qts, 3, true);
    echan_open(qts, 3, 1);
    desc_push(qts, 3, DESC, &t, 1);
    wait_occ(qts, CQ, 1);
    g_assert_true(same(qts, SRC, DST, 64));
    g_assert_cmphex(resp(qts, DESC, 1, 0) & 0xff, ==, 0);
    qtest_quit(qts);
}

/*
 * TCHAN_TCREDIT COUNT 0: the echan sends no TR (no data, nothing on the
 * CQ); a credit written later lets it go
 */
static void test_no_credit(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t = { .flags = 8, .icnt0 = 64, .addr = SRC, .daddr = DST };

    fill(qts, SRC, 5, 64);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    dru_chan(qts, 0, true);
    echan_open(qts, 0, 0);
    desc_push(qts, 0, DESC, &t, 1);
    settle(qts);
    g_assert_cmpuint(occ(qts, CQ), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmphex(resp(qts, DESC, 1, 0), ==, 0xff);
    qtest_writel(qts, TCHAN_CFG(ECHAN(0)) + T_CREDIT, 1);
    wait_occ(qts, CQ, 1);
    g_assert_true(same(qts, SRC, DST, 64));
    g_assert_cmphex(resp(qts, DESC, 1, 0) & 0xff, ==, 0);
    g_assert_cmpuint(credit(qts, 0), ==, 1);
    qtest_quit(qts);
}

/*
 * A TR out at the UTC holds a credit: a type 8 TR gated by DRU TRIGGER0
 * (GLOBAL_TRIGGER0, type 3: the whole TR) sits in DRU0 channel 0 (TR_CNT
 * 1) and TCREDIT reads one less; the software trigger runs it, its
 * response comes back and TCREDIT is whole again
 */
static void test_credit_held(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t = { .flags = 8 | (1u << 8) | (3u << 10), .icnt0 = 64,
             .addr = SRC, .daddr = DST };

    fill(qts, SRC, 7, 64);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    dru_chan(qts, 0, true);
    echan_open(qts, 0, 4);
    desc_push(qts, 0, DESC, &t, 1);
    for (int i = 0; i < 500 &&
         ((qtest_readq(qts, CHRT_DET(0)) >> 16) & 0xff) != 1; i++) {
        g_usleep(1000);
    }
    g_assert_cmpuint((qtest_readq(qts, CHRT_DET(0)) >> 16) & 0xff, ==, 1);
    g_assert_cmpuint(credit(qts, 0), ==, 3);
    g_assert_cmpuint(occ(qts, CQ), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    qtest_writeq(qts, CHRT_SWTRIG(0), 1);
    wait_occ(qts, CQ, 1);
    g_assert_true(same(qts, SRC, DST, 64));
    g_assert_cmphex(resp(qts, DESC, 1, 0) & 0xff, ==, 0);
    g_assert_cmpuint(credit(qts, 0), ==, 4);
    qtest_quit(qts);
}

/*
 * 10.1.3.22: the UTC's own error code comes back as the TR's response: a
 * type 15 TR (DRU_CAPABILITIES lists 5 and 8-11) ends as UNSUPPORTED_ERR
 * TR_TYPE (04h) with no data moved; the next TR of the descriptor still
 * runs
 */
static void test_error_response(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t[2] = {
        { .flags = 15, .icnt0 = 64, .addr = SRC, .daddr = DST },
        { .flags = 8, .icnt0 = 64, .addr = SRC + 0x100,
          .daddr = DST + 0x100 },
    };

    fill(qts, SRC, 11, 0x200);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    dru_chan(qts, 0, true);
    echan_open(qts, 0, 1);
    desc_push(qts, 0, DESC, t, 2);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(resp(qts, DESC, 2, 0) & 0xff, ==, 0x04);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmphex(resp(qts, DESC, 2, 1) & 0xff, ==, 0);
    g_assert_true(same(qts, SRC + 0x100, DST + 0x100, 64));
    qtest_quit(qts);
}

/*
 * A TR for a DRU channel that is not enabled is held at the echan (no
 * credit spent, nothing on the CQ); enabling the DRU channel lets it run
 */
static void test_held_until_enabled(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t = { .flags = 8, .icnt0 = 64, .addr = SRC, .daddr = DST };

    fill(qts, SRC, 13, 64);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    dru_chan(qts, 0, false);
    echan_open(qts, 0, 2);
    desc_push(qts, 0, DESC, &t, 1);
    settle(qts);
    g_assert_cmpuint(occ(qts, CQ), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmpuint(credit(qts, 0), ==, 2);
    qtest_writel(qts, CHRT_CTL(0), DRU_CTL_EN);
    wait_occ(qts, CQ, 1);
    g_assert_true(same(qts, SRC, DST, 64));
    g_assert_cmphex(resp(qts, DESC, 1, 0) & 0xff, ==, 0);
    qtest_quit(qts);
}

/*
 * TRM Table 5-71 / PDK thread map: with UTC_CTRL 4800h the echans past
 * DRU0's 32 reach the VPAC and DMPAC UTCs. One TR on the first and on the
 * last echan of each UTC lands in that UTC's channel 0 / last channel:
 * the data moves, each response is 0 (complete), the descriptors come
 * back on the CQ, the UTC channel is empty again, TCREDIT is whole
 */
static void test_vhwa_utc(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    int n = 0;

    qtest_writel(qts, GCFG_UTC_CTRL, 0x4800);
    ring_setup(qts, CQ, CQ_MEM, 16);
    for (int u = 0; u < ARRAY_SIZE(utcs); u++) {
        for (int last = 0; last < 2; last++, n++) {
            int ch = last ? utcs[u].chans - 1 : 0;
            int k = utcs[u].first_echan + ch;
            uint64_t src = SRC + n * 0x100, dst = DST + n * 0x100;
            TR t = { .flags = 8, .icnt0 = 0x80, .addr = src, .daddr = dst };

            fill(qts, src, 17 + n, 0x80);
            utc_chan(qts, utcs[u].base, ch);
            echan_cfg(qts, k, 1, false);
            desc_push(qts, k, DESC + n * 0x400, &t, 1);
            wait_occ(qts, CQ, n + 1);
            g_test_message("%s channel %d, echan %d", utcs[u].name, ch, k);
            g_assert_true(same(qts, src, dst, 0x80));
            g_assert_cmphex(qtest_readq(qts, dst + 0x80), ==, 0);
            g_assert_cmphex(resp(qts, DESC + n * 0x400, 1, 0) & 0xff, ==, 0);
            g_assert_cmpuint(credit(qts, k), ==, 1);
            g_assert_cmphex(qtest_readq(qts, utcs[u].base + 0x60010 +
                                        ch * 0x100) & 0xff00ff, ==, 0);
        }
    }
    for (int i = 0; i < n; i++) {
        g_assert_cmphex(qtest_readq(qts, CQ_MEM + 8 * i), ==,
                        DESC + i * 0x400);
    }
    /* DRU0 took none of them */
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(0)) & 0xff00ff, ==, 0);
    qtest_quit(qts);
}

/*
 * The UTC DRUs keep their own channel rules (TRM 10.4.3.1.3.2): a PSI-L
 * TR for a VPAC0 UTC1 channel the UDMA does not own (CHAN_TYPE_OWNER 0)
 * gets an immediate Transfer Response, submission error (type 3) INFO 2
 * "not owned by the submitter" (Table 10-88): 23h, no data moved, the
 * descriptor back on the CQ, the credit whole; once owned and enabled
 * the next descriptor's TR runs
 */
static void test_vhwa_utc_owner(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const Utc *u = &utcs[1];
    int k = u->first_echan + 5;
    TR t = { .flags = 8, .icnt0 = 64, .addr = SRC, .daddr = DST };

    fill(qts, SRC, 29, 64);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    /* channel 5: CHAN_TYPE_OWNER 0 (reset), enabled */
    qtest_writel(qts, u->base + 0x60000 + 5 * 0x100, DRU_CTL_EN);
    echan_open(qts, k, 2);
    desc_push(qts, k, DESC, &t, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(resp(qts, DESC, 1, 0) & 0xff, ==, 0x23);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmpuint(credit(qts, k), ==, 2);
    /* the DRU channel took nothing: TR_CNT 0 */
    g_assert_cmphex(qtest_readq(qts, u->base + 0x60010 + 5 * 0x100) &
                    0xff0000, ==, 0);
    /* torn down (no TR in it: CHRT_CTL clears), owned, enabled again */
    qtest_writel(qts, u->base + 0x60000 + 5 * 0x100, DRU_CTL_EN | (1u << 30));
    g_assert_cmphex(qtest_readl(qts, u->base + 0x60000 + 5 * 0x100), ==, 0);
    utc_chan(qts, u->base, 5);
    desc_push_at(qts, k, DESC + 0x400, &t, 1, 1);
    wait_occ(qts, CQ, 2);
    g_assert_true(same(qts, SRC, DST, 64));
    g_assert_cmphex(resp(qts, DESC + 0x400, 1, 0) & 0xff, ==, 0);
    g_assert_cmpuint(credit(qts, k), ==, 2);
    qtest_quit(qts);
}

/*
 * A DRU0 channel the CPU owns (CHAN_TYPE_OWNER 0, reset), enabled: a
 * PSI-L TR for it is refused at once with submission error INFO 2 (23h,
 * TRM 10.4.3.1.3.2, Table 10-88); the next TR of the descriptor is
 * refused alike, the descriptor comes back on the CQ
 */
static void test_not_owned(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t[2] = {
        { .flags = 8, .icnt0 = 64, .addr = SRC, .daddr = DST },
        { .flags = 8, .icnt0 = 64, .addr = SRC + 0x100,
          .daddr = DST + 0x100 },
    };

    fill(qts, SRC, 31, 0x200);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    qtest_writel(qts, CHRT_CTL(0), DRU_CTL_EN);
    echan_open(qts, 0, 3);
    desc_push(qts, 0, DESC, t, 2);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(resp(qts, DESC, 2, 0) & 0xff, ==, 0x23);
    g_assert_cmphex(resp(qts, DESC, 2, 1) & 0xff, ==, 0x23);
    g_assert_cmphex(qtest_readq(qts, DST), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DST + 0x100), ==, 0);
    g_assert_cmpuint(credit(qts, 0), ==, 3);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(0)) & 0xff00ff, ==, 0);
    qtest_quit(qts);
}

/*
 * 10.1.1.8 "up to 4-dimensional nested loops" over PSI-L: one type 8 TR
 * of ICNT0 16, ICNT1 3, ICNT2 2, ICNT3 2 gathers 12 rows of 16 bytes
 * from a strided source (DIM1 20h, DIM2 100h, DIM3 400h) into a packed
 * destination (DDIM1 10h, DDIM2 30h, DDIM3 60h); every row lands, the
 * byte after the last is untouched, the response is 0
 */
static void test_tr_4d(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t = {
        .flags = 8, .icnt0 = 16, .addr = SRC, .daddr = DST,
        .icnt = { 3, 2, 2 }, .dim = { 0x20, 0x100, 0x400 },
        .ddim = { 0x10, 0x30, 0x60 },
    };
    uint8_t a[16], b[16];

    fill(qts, SRC, 37, 0x800);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    dru_chan(qts, 0, true);
    echan_open(qts, 0, 1);
    desc_push(qts, 0, DESC, &t, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(resp(qts, DESC, 1, 0) & 0xff, ==, 0);
    for (int i3 = 0; i3 < 2; i3++) {
        for (int i2 = 0; i2 < 2; i2++) {
            for (int i1 = 0; i1 < 3; i1++) {
                uint64_t s = SRC + i3 * 0x400 + i2 * 0x100 + i1 * 0x20;
                uint64_t d = DST + i3 * 0x60 + i2 * 0x30 + i1 * 0x10;

                qtest_memread(qts, s, a, 16);
                qtest_memread(qts, d, b, 16);
                g_assert_cmpmem(a, 16, b, 16);
            }
        }
    }
    g_assert_cmphex(qtest_readq(qts, DST + 0xc0), ==, 0);
    g_assert_cmpuint(credit(qts, 0), ==, 1);
    qtest_quit(qts);
}

/*
 * 10.1.1.8 "each UTC instance ... may support all types or any specified
 * subset": DRU0 (DRU_CAPABILITIES types 5, 8-11) runs a descriptor of
 * types 9, 10, 11 and 5 (cache warm: no data moved) sent over PSI-L,
 * each response 0; DMPAC0_DRU_0 (Table 10-236: no cache warm, types
 * 8-11) answers the type 5 TR with unsupported feature 04h and runs the
 * type 8 TR behind it
 */
static void test_tr_types(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    TR t[4] = {
        { .flags = 9, .icnt0 = 64, .addr = SRC, .daddr = DST },
        { .flags = 10, .icnt0 = 32, .addr = SRC + 0x100,
          .daddr = DST + 0x100, .icnt = { 2 }, .dim = { 0x40 },
          .ddim = { 0x20 } },
        { .flags = 11, .icnt0 = 32, .addr = SRC + 0x200,
          .daddr = DST + 0x200, .icnt = { 2 }, .dim = { 0x40 },
          .ddim = { 0x20 } },
        { .flags = 5, .icnt0 = 64, .addr = SRC + 0x300,
          .daddr = DST + 0x300 },
    };
    TR m[2] = {
        { .flags = 5, .icnt0 = 64, .addr = SRC + 0x400,
          .daddr = DST + 0x400 },
        { .flags = 8, .icnt0 = 64, .addr = SRC + 0x500,
          .daddr = DST + 0x500 },
    };
    const Utc *u = &utcs[4];
    int k = u->first_echan;

    fill(qts, SRC, 41, 0x600);
    qtest_writel(qts, GCFG_UTC_CTRL, 0xc800);
    dru_chan(qts, 0, true);
    echan_open(qts, 0, 1);
    desc_push(qts, 0, DESC, t, 4);
    wait_occ(qts, CQ, 1);
    for (int i = 0; i < 4; i++) {
        g_test_message("DRU0 TR %d, type %u", i, t[i].flags);
        g_assert_cmphex(resp(qts, DESC, 4, i) & 0xff, ==, 0);
    }
    g_assert_true(same(qts, SRC, DST, 64));
    for (int r = 0; r < 2; r++) {
        g_assert_true(same(qts, SRC + 0x100 + r * 0x40,
                           DST + 0x100 + r * 0x20, 32));
        g_assert_true(same(qts, SRC + 0x200 + r * 0x40,
                           DST + 0x200 + r * 0x20, 32));
    }
    g_assert_cmphex(qtest_readq(qts, DST + 0x300), ==, 0);

    qtest_writel(qts, GCFG_UTC_CTRL, 0x4800);
    utc_chan(qts, u->base, 0);
    echan_cfg(qts, k, 1, false);
    desc_push(qts, k, DESC + 0x800, m, 2);
    wait_occ(qts, CQ, 2);
    g_assert_cmphex(resp(qts, DESC + 0x800, 2, 0) & 0xff, ==, 0x04);
    g_assert_cmphex(qtest_readq(qts, DST + 0x400), ==, 0);
    g_assert_cmphex(resp(qts, DESC + 0x800, 2, 1) & 0xff, ==, 0);
    g_assert_true(same(qts, SRC + 0x500, DST + 0x500, 64));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-udma-echan/tr-to-dru", test_tr_to_dru);
    qtest_add_func("/j784s4-udma-echan/utc-ctrl-map", test_utc_ctrl_map);
    qtest_add_func("/j784s4-udma-echan/no-credit", test_no_credit);
    qtest_add_func("/j784s4-udma-echan/credit-held", test_credit_held);
    qtest_add_func("/j784s4-udma-echan/error-response",
                   test_error_response);
    qtest_add_func("/j784s4-udma-echan/held-until-enabled",
                   test_held_until_enabled);
    qtest_add_func("/j784s4-udma-echan/vhwa-utc", test_vhwa_utc);
    qtest_add_func("/j784s4-udma-echan/vhwa-utc-owner", test_vhwa_utc_owner);
    qtest_add_func("/j784s4-udma-echan/not-owned", test_not_owned);
    qtest_add_func("/j784s4-udma-echan/tr-4d", test_tr_4d);
    qtest_add_func("/j784s4-udma-echan/tr-types", test_tr_types);
    return g_test_run();
}
