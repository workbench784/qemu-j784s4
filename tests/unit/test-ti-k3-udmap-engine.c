/*
 * Unit tests for the TI K3 UDMAP block-copy engine, against a ring double
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * hw/dma/ti-k3-udmap-engine.c alone: guest memory is an array here, and
 * the ring accelerator is a double of include/hw/dma/ti-k3-ringacc.h's
 * hardware-side calls (FIFO rings of 8-byte elements), in this file only.
 * Descriptors are built as Linux's k3-udma builds a memcpy (v7.3
 * udma_prep_dma_memcpy, include/linux/dma/ti-cppi5.h): a TR descriptor
 * with 64-byte records, type-15 TRs, the return ring in pkt_info2; and,
 * for packet mode, as TI's 11.02.18 am65-cpsw-nuss.c builds host
 * descriptors, against a PSI-L endpoint double (the CPSW's side of
 * include/hw/dma/ti-k3-psil.h).
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "hw/dma/ti-k3-udmap.h"

/* The ring double */
#define DOUBLE_RINGS    1024
#define DOUBLE_DEPTH    16

struct TIK3RingaccState {
    bool cfg[DOUBLE_RINGS];
    uint64_t elem[DOUBLE_RINGS][DOUBLE_DEPTH];
    uint32_t head[DOUBLE_RINGS], occ[DOUBLE_RINGS];
    uint64_t pops;
    TIK3RingNotify *notify;
    void *opaque;
};

bool ti_k3_ringacc_ring_cfg(TIK3RingaccState *s, uint32_t ring,
                            const TIK3RingCfg *cfg)
{
    if (ring >= DOUBLE_RINGS) {
        return false;
    }
    s->cfg[ring] = true;
    s->head[ring] = s->occ[ring] = 0;
    return true;
}

bool ti_k3_ringacc_set_event(TIK3RingaccState *s, uint32_t ring,
                             uint32_t gevt)
{
    return ring < DOUBLE_RINGS;
}

uint32_t ti_k3_ringacc_occ(TIK3RingaccState *s, uint32_t ring)
{
    return ring < DOUBLE_RINGS ? s->occ[ring] : 0;
}

bool ti_k3_ringacc_hw_pop(TIK3RingaccState *s, uint32_t ring, uint64_t *elem)
{
    if (ring >= DOUBLE_RINGS || !s->cfg[ring] || !s->occ[ring]) {
        return false;
    }
    *elem = s->elem[ring][s->head[ring]];
    s->head[ring] = (s->head[ring] + 1) % DOUBLE_DEPTH;
    s->occ[ring]--;
    s->pops++;
    return true;
}

bool ti_k3_ringacc_hw_push(TIK3RingaccState *s, uint32_t ring, uint64_t elem)
{
    if (ring >= DOUBLE_RINGS || !s->cfg[ring] ||
        s->occ[ring] == DOUBLE_DEPTH) {
        return false;
    }
    s->elem[ring][(s->head[ring] + s->occ[ring]) % DOUBLE_DEPTH] = elem;
    s->occ[ring]++;
    return true;
}

/* The double's elements are 8 bytes: a longer one is cut, zero-filled */
bool ti_k3_ringacc_hw_pop_buf(TIK3RingaccState *s, uint32_t ring,
                              uint8_t *buf, uint32_t len)
{
    uint64_t v = 0;
    bool ok = ti_k3_ringacc_hw_pop(s, ring, &v);
    uint8_t b[8];

    stq_le_p(b, v);
    memset(buf, 0, len);
    memcpy(buf, b, MIN(len, 8));
    return ok;
}

bool ti_k3_ringacc_hw_push_buf(TIK3RingaccState *s, uint32_t ring,
                               const uint8_t *buf, uint32_t len)
{
    uint8_t b[8] = { 0 };

    memcpy(b, buf, MIN(len, 8));
    return ti_k3_ringacc_hw_push(s, ring, ldq_le_p(b));
}

uint32_t ti_k3_ringacc_elem_size(TIK3RingaccState *s, uint32_t ring)
{
    return ring < DOUBLE_RINGS && s->cfg[ring] ? 8 : 0;
}

void ti_k3_ringacc_set_notify(TIK3RingaccState *s, TIK3RingNotify *fn,
                              void *opaque)
{
    s->notify = fn;
    s->opaque = opaque;
}

/* The guest's push: the FIFO write, then the accelerator's notify. */
static void guest_push(TIK3RingaccState *r, uint32_t ring, uint64_t elem)
{
    g_assert_true(ti_k3_ringacc_hw_push(r, ring, elem));
    if (r->notify) {
        r->notify(r->opaque, ring);
    }
}

/* Guest memory */
#define RAM_BASE        0x80000000ULL
#define RAM_SIZE        (1024 * 1024)

/* The PSI-L endpoint double: what the UDMAP gave it, and its answers. */
typedef struct Endpoint {
    bool refuse;                /* receive() returns false */
    int packets;                /* receive() calls, teardowns included */
    int teardowns;              /* teardown packets received */
    uint32_t thread;            /* of the last receive() */
    TIK3PsilPacket last;        /* the last packet, data copied below */
    uint8_t data[8192];
    int td_requests;            /* teardown() calls */
    uint32_t td_thread;
    int spaces;                 /* space() calls */
    uint32_t space_thread;
} Endpoint;

typedef struct Fixture {
    uint8_t *ram;
    TIK3RingaccState ra;
    TIK3UdmapEngine e;
    int kicks;
    Endpoint ep;
} Fixture;

static bool mem_rw(void *opaque, uint64_t addr, void *buf, uint64_t len,
                   bool is_write, bool tr_data)
{
    Fixture *f = opaque;

    if (addr < RAM_BASE || addr - RAM_BASE > RAM_SIZE ||
        len > RAM_SIZE - (addr - RAM_BASE)) {
        return false;
    }
    if (is_write) {
        memcpy(f->ram + addr - RAM_BASE, buf, len);
    } else {
        memcpy(buf, f->ram + addr - RAM_BASE, len);
    }
    return true;
}

static void kick(void *opaque)
{
    Fixture *f = opaque;

    f->kicks++;
}

static bool ep_receive(void *opaque, uint32_t thread,
                       const TIK3PsilPacket *pkt)
{
    Fixture *f = opaque;
    Endpoint *ep = &f->ep;

    ep->packets++;
    ep->thread = thread;
    if (ep->refuse) {
        return false;
    }
    ep->last = *pkt;
    g_assert_cmpuint(pkt->len, <=, sizeof(ep->data));
    if (pkt->len) {
        memcpy(ep->data, pkt->data, pkt->len);
    }
    ep->last.data = ep->data;
    ep->teardowns += pkt->teardown;
    return true;
}

static void ep_teardown(void *opaque, uint32_t thread)
{
    Fixture *f = opaque;

    f->ep.td_requests++;
    f->ep.td_thread = thread;
}

static void ep_space(void *opaque, uint32_t thread)
{
    Fixture *f = opaque;

    f->ep.spaces++;
    f->ep.space_thread = thread;
}

static void ring_notify(void *opaque, uint32_t ring)
{
    Fixture *f = opaque;

    ti_k3_udmap_engine_ring_notify(&f->e, ring);
}

#define TCHAN           0
#define CQ_RING         878
#define DESC            (RAM_BASE + 0x1000)
#define SRC             (RAM_BASE + 0x10000)
#define DST             (RAM_BASE + 0x80000)
#define TCHANS          85

static Fixture *setup(uint8_t chan_type)
{
    Fixture *f = g_new0(Fixture, 1);
    TIK3RingCfg rc = { 0 };

    f->ram = g_malloc0(RAM_SIZE);
    f->e.num_tchans = TCHANS;
    f->e.num_rchans = 82;
    f->e.num_rflows = 224;
    f->e.tchan = g_new0(TIK3UdmapChan, f->e.num_tchans);
    f->e.rchan = g_new0(TIK3UdmapChan, f->e.num_rchans);
    f->e.rflow = g_new0(TIK3UdmapFlow, f->e.num_rflows);
    f->e.ringacc = &f->ra;
    f->e.mem_rw = mem_rw;
    f->e.kick = kick;
    f->e.psil_receive = ep_receive;
    f->e.psil_teardown = ep_teardown;
    f->e.psil_space = ep_space;
    f->e.psil_base = 0x1000;
    f->e.opaque = f;
    ti_k3_ringacc_set_notify(&f->ra, ring_notify, f);
    /* What RM_UDMAP_TX_CH_CFG gives Linux's memcpy channel. */
    f->e.tchan[TCHAN].chan_type = chan_type;
    f->e.tchan[TCHAN].fetch_size = 4;
    f->e.tchan[TCHAN].cq = CQ_RING;
    f->e.tchan[TCHAN].burst_size = 3;
    ti_k3_ringacc_ring_cfg(&f->ra, TCHAN, &rc);
    ti_k3_ringacc_ring_cfg(&f->ra, CQ_RING, &rc);
    for (int i = 0; i < 0x40000; i++) {
        f->ram[SRC - RAM_BASE + i] = (i * 7 + (i >> 9)) & 0xff;
    }
    return f;
}

static void teardown_fixture(Fixture *f)
{
    g_free(f->e.tchan);
    g_free(f->e.rchan);
    g_free(f->e.rflow);
    g_free(f->ram);
    g_free(f);
}

static void wr32(Fixture *f, uint64_t a, uint32_t v)
{
    stl_le_p(f->ram + a - RAM_BASE, v);
}

static uint32_t rd32(Fixture *f, uint64_t a)
{
    return ldl_le_p(f->ram + a - RAM_BASE);
}

static void desc_init(Fixture *f, uint64_t d, uint32_t ntr, uint32_t ret)
{
    memset(f->ram + d - RAM_BASE, 0xa5, 64 * (ntr + 1) + 4 * ntr);
    wr32(f, d, (3U << 30) | (ntr - 1));
    wr32(f, d + 4, (2U << 24) | 0x3fff);
    wr32(f, d + 8, ret);
    wr32(f, d + 12, 0);
}

typedef struct Dims {
    uint16_t cnt[4];
    int32_t dim[4];
} Dims;

static void tr_set(Fixture *f, uint64_t d, uint32_t i, uint32_t type,
                   uint64_t src, const Dims *s, uint64_t dst, const Dims *t)
{
    uint8_t *b = f->ram + d - RAM_BASE + 64 * (1 + i);

    memset(b, 0, 64);
    /* type, EVENT_SIZE completion, cmd_id = i + 1, CSF SUPR_EVT|EOL. */
    stl_le_p(b, type | ((i + 1) << 16) | (0x14U << 24));
    stw_le_p(b + 4, s->cnt[0]);
    stw_le_p(b + 6, s->cnt[1]);
    stq_le_p(b + 8, src);
    stl_le_p(b + 16, s->dim[1]);
    stw_le_p(b + 20, s->cnt[2]);
    stw_le_p(b + 22, s->cnt[3]);
    stl_le_p(b + 24, s->dim[2]);
    stl_le_p(b + 28, s->dim[3]);
    stl_le_p(b + 36, t->dim[1]);
    stq_le_p(b + 40, dst);
    stl_le_p(b + 48, t->dim[2]);
    stl_le_p(b + 52, t->dim[3]);
    stw_le_p(b + 56, t->cnt[0]);
    stw_le_p(b + 58, t->cnt[1]);
    stw_le_p(b + 60, t->cnt[2]);
    stw_le_p(b + 62, t->cnt[3]);
}

/* A linear TR15 of icnt0 x icnt1 bytes, as Linux's memcpy writes it. */
static void tr_linear(Fixture *f, uint64_t d, uint32_t i, uint64_t src,
                      uint64_t dst, uint16_t cnt0, uint16_t cnt1)
{
    Dims l = { { cnt0, cnt1, 1, 1 }, { 0, cnt0, 0, 0 } };

    tr_set(f, d, i, 15, src, &l, dst, &l);
}

static uint8_t resp_status(Fixture *f, uint64_t d, uint32_t ntr, uint32_t i)
{
    return rd32(f, d + 64 * (ntr + 1) + 4 * i) & 0xff;
}

static uint32_t rt(Fixture *f, uint32_t off)
{
    uint32_t v;

    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, true, TCHAN, off, &v));
    return v;
}

static void ctl(Fixture *f, uint32_t v)
{
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, true, TCHAN,
                                              TI_K3_UDMAP_RT_CTL, v));
}

/* Run as the bottom half would, kicked; the number of runs. */
static int run(Fixture *f, uint64_t budget)
{
    int runs = 0;

    while (f->kicks) {
        f->kicks = 0;
        do {
            runs++;
            g_assert_cmpint(runs, <, 100000);
        } while (ti_k3_udmap_engine_run(&f->e, budget));
    }
    return runs;
}

static uint64_t pop(Fixture *f, uint32_t ring)
{
    uint64_t v = 0;

    g_assert_true(ti_k3_ringacc_hw_pop(&f->ra, ring, &v));
    return v;
}

static void test_registers(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    uint32_t v;

    /* Reset: everything 0, CTL 0 as udma_is_chan_running() wants. */
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, 0);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_BCNT), ==, 0);
    /* PEER registers store; counters decrement by the value written. */
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, 3,
                                              TI_K3_UDMAP_RT_PEER(8), 0x5));
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, false, 3,
                                             TI_K3_UDMAP_RT_PEER(8), &v));
    g_assert_cmphex(v, ==, 5);
    f->e.tchan[TCHAN].bcnt = 100;
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, true, TCHAN,
                                              TI_K3_UDMAP_RT_BCNT, 30));
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_BCNT), ==, 70);
    /* No such channel or register. */
    g_assert_false(ti_k3_udmap_engine_rt_read(&f->e, true, TCHANS, 0, &v));
    g_assert_false(ti_k3_udmap_engine_rt_read(&f->e, true, 0, 0x300, &v));
    g_assert_false(ti_k3_udmap_engine_rt_write(&f->e, false, 82, 0, 1));
    teardown_fixture(f);
}

static void test_memcpy(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);

    desc_init(f, DESC, 1, CQ_RING);
    tr_linear(f, DESC, 0, SRC, DST, 4096, 1);
    /* udma_start: push, then rchan EN, tchan EN. */
    guest_push(&f->ra, TCHAN, DESC);
    g_assert_cmpint(f->kicks, ==, 0);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    g_assert_cmpint(f->kicks, ==, 1);
    run(f, TI_K3_UDMAP_RUN_BUDGET);

    g_assert_cmpint(memcmp(f->ram + DST - RAM_BASE, f->ram + SRC - RAM_BASE,
                           4096), ==, 0);
    g_assert_cmpuint(f->ram[DST - RAM_BASE + 4096], ==, 0);
    g_assert_cmphex(resp_status(f, DESC, 1, 0), ==, 0);
    g_assert_cmphex((rd32(f, DESC + 128) >> 16) & 0xff, ==, 1);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 0);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, CQ_RING), ==, 1);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_BCNT), ==, 4096);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_SBCNT), ==, 4096);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_PCNT), ==, 1);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);

    /* The channel stays enabled: a push alone starts the next copy. */
    memset(f->ram + DST - RAM_BASE, 0, 0x10000);
    desc_init(f, DESC + 0x400, 1, CQ_RING);
    tr_linear(f, DESC + 0x400, 0, SRC + 100, DST + 3, 1000, 3);
    guest_push(&f->ra, TCHAN, DESC + 0x400);
    g_assert_cmpint(f->kicks, ==, 1);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(memcmp(f->ram + DST + 3 - RAM_BASE,
                           f->ram + SRC + 100 - RAM_BASE, 3000), ==, 0);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC + 0x400);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_BCNT), ==, 7096);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_PCNT), ==, 2);
    /* Return ring 0xffff: the channel's completion ring. */
    desc_init(f, DESC, 1, 0xffff);
    tr_linear(f, DESC, 0, SRC, DST, 16, 1);
    guest_push(&f->ra, TCHAN, DESC);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC);
    teardown_fixture(f);
}

/* More than 64 KiB: two TRs, as udma_get_tr_counters() splits it. */
static void test_memcpy_two_trs(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    const uint32_t len = 100000, cnt0 = 32768, cnt1 = len / cnt0;
    int runs;

    desc_init(f, DESC, 2, CQ_RING);
    tr_linear(f, DESC, 0, SRC, DST, cnt0, cnt1);
    tr_linear(f, DESC, 1, SRC + cnt0 * cnt1, DST + cnt0 * cnt1,
              len - cnt0 * cnt1, 1);
    guest_push(&f->ra, TCHAN, DESC);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    /* A small budget: the copy resumes over many runs. */
    runs = run(f, 4096);
    g_assert_cmpint(runs, >, 20);
    g_assert_cmpint(memcmp(f->ram + DST - RAM_BASE, f->ram + SRC - RAM_BASE,
                           len), ==, 0);
    g_assert_cmpuint(f->ram[DST - RAM_BASE + len], ==, 0);
    g_assert_cmphex(resp_status(f, DESC, 2, 0), ==, 0);
    g_assert_cmphex(resp_status(f, DESC, 2, 1), ==, 0);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_BCNT), ==, len);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_PCNT), ==, 1);
    teardown_fixture(f);
}

/* All four dimensions on both sides, repacked, with a negative stride. */
static void test_four_dims(void)
{
    /* a TR descriptor: pass by reference (PBVR takes the TR itself from the ring, TRM 10.1.3.9) */
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    Dims s = { { 5, 3, 2, 4 }, { 0, 16, 100, -300 } };
    Dims d = { { 12, 1, 10, 1 }, { 0, 0, 20, 0 } };
    uint64_t src = SRC + 2000;
    uint8_t expect[120];
    int k = 0;

    for (int i3 = 0; i3 < 4; i3++) {
        for (int i2 = 0; i2 < 2; i2++) {
            for (int i1 = 0; i1 < 3; i1++) {
                for (int i0 = 0; i0 < 5; i0++) {
                    expect[k++] = f->ram[src - RAM_BASE + i0 + 16 * i1 +
                                         100 * i2 - 300 * i3];
                }
            }
        }
    }
    desc_init(f, DESC, 1, CQ_RING);
    tr_set(f, DESC, 0, 15, src, &s, DST, &d);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    guest_push(&f->ra, TCHAN, DESC);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    for (int j = 0; j < 10; j++) {
        g_assert_cmpint(memcmp(f->ram + DST - RAM_BASE + 20 * j,
                               expect + 12 * j, 12), ==, 0);
        g_assert_cmpuint(f->ram[DST - RAM_BASE + 20 * j + 12], ==, 0);
    }
    g_assert_cmphex(resp_status(f, DESC, 1, 0), ==, 0);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_BCNT), ==, 120);
    teardown_fixture(f);
}

static void test_teardown(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);

    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    /* udma_stop() for MEM_TO_MEM. */
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, CQ_RING), ==, 1);
    /* Graceful: bit 31 (forced) clear (TRM §10.1.3.4). */
    g_assert_cmphex(pop(f, CQ_RING), ==, (TCHAN << 4) | 1);

    /* A descriptor in flight completes first; supr_tdpkt: no message. */
    f->e.tchan[TCHAN].supr_tdpkt = 1;
    desc_init(f, DESC, 1, CQ_RING);
    tr_linear(f, DESC, 0, SRC, DST, 8192, 1);
    guest_push(&f->ra, TCHAN, DESC);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    g_assert_true(ti_k3_udmap_engine_run(&f->e, 4096));
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, 4096);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, CQ_RING), ==, 1);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC);
    g_assert_cmpint(memcmp(f->ram + DST - RAM_BASE, f->ram + SRC - RAM_BASE,
                           8192), ==, 0);
    teardown_fixture(f);
}

static void test_bad_trs(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    Dims zero = { { 0, 1, 1, 1 }, { 0 } };
    Dims eight = { { 8, 1, 1, 1 }, { 0 } };
    Dims four = { { 4, 1, 1, 1 }, { 0 } };

    /*
     * Type 1, ICNT0 0, totals that differ, a read bus error, a good one,
     * then a write bus error.
     */
    desc_init(f, DESC, 6, CQ_RING);
    tr_linear(f, DESC, 0, SRC, DST, 64, 1);
    stl_le_p(f->ram + DESC - RAM_BASE + 64, 1);
    tr_set(f, DESC, 1, 15, SRC, &zero, DST, &zero);
    tr_set(f, DESC, 2, 15, SRC, &eight, DST, &four);
    tr_linear(f, DESC, 3, 0x1000, DST, 64, 1);
    tr_linear(f, DESC, 4, SRC, DST + 0x100, 64, 1);
    tr_linear(f, DESC, 5, SRC, 0x1000, 64, 1);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    guest_push(&f->ra, TCHAN, DESC);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(resp_status(f, DESC, 6, 0), ==, 0x04);
    g_assert_cmphex(resp_status(f, DESC, 6, 1), ==, 0x03);
    g_assert_cmphex(resp_status(f, DESC, 6, 2), ==, 0x34);
    g_assert_cmphex(resp_status(f, DESC, 6, 3), ==, 0x91);
    g_assert_cmphex(resp_status(f, DESC, 6, 4), ==, 0x00);
    g_assert_cmphex(resp_status(f, DESC, 6, 5), ==, 0x11);
    g_assert_cmpuint(f->ram[DST - RAM_BASE], ==, 0);
    g_assert_cmpint(memcmp(f->ram + DST + 0x100 - RAM_BASE,
                           f->ram + SRC - RAM_BASE, 64), ==, 0);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC);
    /* TRM Table 10-91: each of these errors sets the channel's error flag */
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    ctl(f, TI_K3_UDMAP_CTL_EN);

    /* A host (packet) descriptor goes back unexecuted, ERROR set. */
    wr32(f, DESC, (1U << 30) | 0);
    guest_push(&f->ra, TCHAN, DESC);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(pop(f, CQ_RING), ==, DESC);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    /* An unreadable descriptor too, to the completion ring. */
    guest_push(&f->ra, TCHAN, 0x2000);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(pop(f, CQ_RING), ==, 0x2000);
    teardown_fixture(f);
}

/*
 * A descriptor that comes back to the channel's own TX ring:
 * each run pops a bounded number and asks to be rescheduled, rejected
 * descriptors included, and the CQ set to the TX ring the same.
 */
static void test_own_ring_bounded(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    const uint64_t per_run = TI_K3_UDMAP_RUN_BUDGET /
                             TI_K3_UDMAP_DESC_MIN_COST;

    /* Not TR mode (type 0), return queue the TX ring itself. */
    wr32(f, DESC, 0);
    wr32(f, DESC + 4, 0);
    wr32(f, DESC + 8, TCHAN);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    guest_push(&f->ra, TCHAN, DESC);
    for (int i = 1; i <= 3; i++) {
        g_assert_true(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
        g_assert_cmpuint(f->ra.pops, ==, i * per_run);
        g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 1);
    }
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    /* EN cleared: the loop ends, the descriptor stays on the ring. */
    ctl(f, 0);
    g_assert_false(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
    g_assert_cmphex(pop(f, TCHAN), ==, DESC);

    /* An unreadable descriptor with the CQ set to the TX ring. */
    f->e.tchan[TCHAN].cq = TCHAN;
    f->ra.pops = 0;
    ctl(f, TI_K3_UDMAP_CTL_EN);
    guest_push(&f->ra, TCHAN, 0x2000);
    g_assert_true(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
    g_assert_cmpuint(f->ra.pops, ==, per_run);

    /* A valid one-TR descriptor of 64 bytes: it runs, but bounded too. */
    ctl(f, 0);
    g_assert_cmphex(pop(f, TCHAN), ==, 0x2000);
    desc_init(f, DESC, 1, TCHAN);
    tr_linear(f, DESC, 0, SRC, DST, 64, 1);
    f->ra.pops = 0;
    ctl(f, TI_K3_UDMAP_CTL_EN);
    guest_push(&f->ra, TCHAN, DESC);
    g_assert_true(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
    g_assert_cmpuint(f->ra.pops, >, 0);
    g_assert_cmpuint(f->ra.pops, <=, TI_K3_UDMAP_RUN_BUDGET / (3 * 64) + 1);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_PCNT), >, 0);
    teardown_fixture(f);
}

/*
 * TCHAN_TST_SCHED_j PRIORITY (workbook sheet 209): bins 0 (high) to 3
 * (low), strict priority between bins, round robin within one; the model
 * gives each channel one descriptor a turn. tchans 0 and 1, two
 * one-TR block copy descriptors each, one completion ring.
 */
#define SCHED_DESC(ch, i)   (DESC + 0x400 * ((ch) * 2 + (i)))

static void test_sched_bins(void)
{
    static const struct {
        uint8_t prio[2];
        uint8_t order[4];       /* ch << 4 | i, as they reach the CQ */
    } cases[] = {
        { { 3, 0 }, { 0x10, 0x11, 0x00, 0x01 } },  /* 1 high, 0 low */
        { { 0, 3 }, { 0x00, 0x01, 0x10, 0x11 } },
        { { 2, 1 }, { 0x10, 0x11, 0x00, 0x01 } },  /* med-high first */
        { { 1, 1 }, { 0x00, 0x10, 0x01, 0x11 } },  /* one bin: in turn */
        { { 3, 3 }, { 0x00, 0x10, 0x01, 0x11 } },
    };
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    TIK3RingCfg rc = { 0 };

    f->e.tchan[1] = f->e.tchan[TCHAN];
    ti_k3_ringacc_ring_cfg(&f->ra, 1, &rc);
    for (uint32_t ch = 0; ch < 2; ch++) {
        g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, true, ch,
                                                  TI_K3_UDMAP_RT_CTL,
                                                  TI_K3_UDMAP_CTL_EN));
    }
    for (int k = 0; k < ARRAY_SIZE(cases); k++) {
        memset(f->e.rr, 0, sizeof(f->e.rr));
        for (uint32_t ch = 0; ch < 2; ch++) {
            f->e.tchan[ch].sched_priority = cases[k].prio[ch];
            for (uint32_t i = 0; i < 2; i++) {
                desc_init(f, SCHED_DESC(ch, i), 1, CQ_RING);
                tr_linear(f, SCHED_DESC(ch, i), 0, SRC, DST + 0x1000 * ch,
                          256, 1);
            }
        }
        /* All four queued before the bottom half runs. */
        for (uint32_t i = 0; i < 2; i++) {
            for (uint32_t ch = 0; ch < 2; ch++) {
                guest_push(&f->ra, ch, SCHED_DESC(ch, i));
            }
        }
        g_assert_cmpint(f->kicks, >, 0);
        run(f, TI_K3_UDMAP_RUN_BUDGET);
        g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, CQ_RING), ==, 4);
        for (int j = 0; j < 4; j++) {
            uint8_t o = cases[k].order[j];

            g_assert_cmphex(pop(f, CQ_RING), ==, SCHED_DESC(o >> 4, o & 1));
        }
    }
    teardown_fixture(f);
}

/* Not a block-copy channel: the engine leaves its ring alone. */
static void test_not_bcopy(void)
{
    /*
     * A channel of no defined type (0): stored, inert. (Type 10, a split
     * TR channel, runs its TRs to PSI-L since the area-5 fixes.)
     */
    Fixture *f = setup(0);

    desc_init(f, DESC, 1, CQ_RING);
    tr_linear(f, DESC, 0, SRC, DST, 64, 1);
    guest_push(&f->ra, TCHAN, DESC);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    g_assert_cmpint(f->kicks, ==, 0);
    g_assert_false(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 1);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, CQ_RING), ==, 0);
    /* A disabled block-copy channel neither. */
    f->e.tchan[TCHAN].chan_type = TI_K3_UDMAP_CHAN_BCOPY_PBRR;
    ctl(f, 0);
    g_assert_false(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 1);
    teardown_fixture(f);
}

/*
 * Packet mode. Host descriptors are built as TI's Linux 11.02.18 CPSW
 * driver builds them (am65-cpsw-nuss.c, ti-cppi5.h): TX with EPIB and 4
 * psdata words, flow 0x3fff, packet type 7, the TX completion ring as
 * return queue; RX free descriptors with the buffer as original buffer.
 */
#define EP_TX           0xc640          /* main CPSW2G's TX thread 0 */
#define EP_RX           0x4640          /* its RX source thread */
#define PKT_CQ          900
#define RCHAN           4
#define RX_FLOW         82
#define RX_RING         901
#define RX_RING2        902
#define FDQ             903
#define HD(n)           (RAM_BASE + 0x2000 + (n) * 0x100)
#define BUF(n)          (RAM_BASE + 0x10000 + (n) * 0x1000)

static void hd_init(Fixture *f, uint64_t d, uint32_t len, bool epib,
                    uint32_t psw, uint32_t retq, uint64_t buf, uint32_t blen,
                    uint64_t next)
{
    memset(f->ram + d - RAM_BASE, 0, 0x100);
    wr32(f, d, (1U << 30) | (epib ? 1U << 29 : 0) | (psw << 22) | len);
    wr32(f, d + 4, 0x3fff);
    wr32(f, d + 8, (7U << 27) | retq);
    wr32(f, d + 12, (0x0102U << 16) | 1);       /* src tag, dst tag port 1 */
    stq_le_p(f->ram + d - RAM_BASE + 16, next);
    stq_le_p(f->ram + d - RAM_BASE + 24, buf);
    wr32(f, d + 32, blen);
    wr32(f, d + 36, blen);
    stq_le_p(f->ram + d - RAM_BASE + 40, buf);
    for (uint32_t i = 0; i < (epib ? 4 : 0) + psw; i++) {
        wr32(f, d + 48 + 4 * i, 0xe0000000 + i);
    }
}

/* A packet tchan paired with the endpoint's TX thread, as after open. */
static Fixture *setup_pkt_tx(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_PKT_PBRR);
    TIK3RingCfg rc = { 0 };
    TIK3UdmapChan *c = &f->e.tchan[TCHAN];

    c->cq = PKT_CQ;
    c->fetch_size = 16;
    c->paired = true;
    c->peer_thread = EP_TX;
    ti_k3_ringacc_ring_cfg(&f->ra, PKT_CQ, &rc);
    for (int i = 0; i < 0x4000; i++) {
        f->ram[BUF(0) - RAM_BASE + i] = (i * 13 + 5) & 0xff;
    }
    return f;
}

static void test_pkt_tx_single(void)
{
    Fixture *f = setup_pkt_tx();

    hd_init(f, HD(0), 100, true, 4, PKT_CQ, BUF(0), 100, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 1);
    g_assert_cmphex(f->ep.thread, ==, EP_TX);
    g_assert_cmpuint(f->ep.last.len, ==, 100);
    g_assert_cmpint(memcmp(f->ep.data, f->ram + BUF(0) - RAM_BASE, 100), ==,
                    0);
    g_assert_true(f->ep.last.epib_present);
    g_assert_cmphex(f->ep.last.epib[0], ==, 0xe0000000);
    g_assert_cmphex(f->ep.last.epib[3], ==, 0xe0000003);
    g_assert_cmpuint(f->ep.last.psdata_words, ==, 4);
    g_assert_cmphex(f->ep.last.psdata[0], ==, 0xe0000004);
    g_assert_cmphex(f->ep.last.psdata[3], ==, 0xe0000007);
    g_assert_cmphex(f->ep.last.src_tag, ==, 0x0102);
    g_assert_cmphex(f->ep.last.dst_tag, ==, 1);
    g_assert_cmphex(f->ep.last.flow_id, ==, 0x3fff);
    g_assert_cmpuint(f->ep.last.pkt_type, ==, 7);
    g_assert_false(f->ep.last.teardown);
    /* Returned to pkt_info2's queue, counted. */
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 1);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_PCNT), ==, 1);
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_BCNT), ==, 100);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);
    /* A later push alone, on the enabled channel, sends again. */
    hd_init(f, HD(1), 60, true, 4, PKT_CQ, BUF(1), 60, 0);
    guest_push(&f->ra, TCHAN, HD(1));
    g_assert_cmpint(f->kicks, ==, 1);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 2);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(1));
    teardown_fixture(f);
}

static void test_pkt_tx_chained(void)
{
    Fixture *f = setup_pkt_tx();
    uint8_t want[2500];

    /* 1000 + 1000 + 1000 bytes of buffers, a packet of 2500: truncated. */
    hd_init(f, HD(0), 2500, true, 4, 0xffff, BUF(0), 1000, HD(1));
    hd_init(f, HD(1), 0, false, 0, 0, BUF(1), 1000, HD(2));
    hd_init(f, HD(2), 0, false, 0, 0, BUF(2), 1000, 0);
    memcpy(want, f->ram + BUF(0) - RAM_BASE, 1000);
    memcpy(want + 1000, f->ram + BUF(1) - RAM_BASE, 1000);
    memcpy(want + 2000, f->ram + BUF(2) - RAM_BASE, 500);
    /* tx_filt_einfo and tx_filt_pswords: neither goes out. */
    f->e.tchan[TCHAN].filt_einfo = 1;
    f->e.tchan[TCHAN].filt_pswords = 1;
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 1);
    g_assert_cmpuint(f->ep.last.len, ==, 2500);
    g_assert_cmpint(memcmp(f->ep.data, want, 2500), ==, 0);
    g_assert_false(f->ep.last.epib_present);
    g_assert_cmpuint(f->ep.last.psdata_words, ==, 0);
    /* Return queue 0xffff: the CQ; only the packet descriptor. */
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 1);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));

    /* EPIB unfiltered, psdata filtered. */
    f->e.tchan[TCHAN].filt_einfo = 0;
    hd_init(f, HD(3), 10, true, 4, PKT_CQ, BUF(3), 10, 0);
    guest_push(&f->ra, TCHAN, HD(3));
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 2);
    g_assert_true(f->ep.last.epib_present);
    g_assert_cmpuint(f->ep.last.psdata_words, ==, 0);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(3));

    /* Buffers shorter than the packet: a host error, returned unsent. */
    hd_init(f, HD(4), 3500, false, 0, PKT_CQ, BUF(0), 1000, HD(1));
    guest_push(&f->ra, TCHAN, HD(4));
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 2);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(4));
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    teardown_fixture(f);
}

static void test_pkt_tx_refused(void)
{
    Fixture *f = setup_pkt_tx();

    hd_init(f, HD(0), 64, true, 4, PKT_CQ, BUF(0), 64, 0);
    hd_init(f, HD(1), 64, true, 4, PKT_CQ, BUF(1), 64, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    guest_push(&f->ra, TCHAN, HD(1));
    f->ep.refuse = true;
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    /* Offered once, held, not returned; the second waits in the ring. */
    g_assert_cmpint(f->ep.packets, ==, 1);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 0);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 1);
    /* A push or a run does not offer it again: only the kick. */
    f->kicks = 1;
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 1);
    /* A kick for another thread does nothing. */
    ti_k3_udmap_engine_psil_kick(&f->e, EP_TX + 1);
    g_assert_cmpint(f->kicks, ==, 0);
    f->ep.refuse = false;
    ti_k3_udmap_engine_psil_kick(&f->e, EP_TX);
    g_assert_cmpint(f->kicks, ==, 1);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 3);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 2);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(1));
    teardown_fixture(f);
}

static void test_pkt_tx_teardown(void)
{
    Fixture *f = setup_pkt_tx();
    uint32_t v;

    /* Linux: PEER_RT_EN.ENABLE, then CTL.EN; at close EN | TDOWN. */
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, true, TCHAN,
                                              TI_K3_UDMAP_RT_PEER_RT_EN,
                                              TI_K3_UDMAP_PEER_RT_EN_ENABLE));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.teardowns, ==, 1);
    g_assert_true(f->ep.last.teardown);
    g_assert_cmpuint(f->ep.last.len, ==, 0);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_PEER_RT_EN), ==, 0);
    g_assert_cmphex(pop(f, PKT_CQ), ==, (TCHAN << 4) | 1);

    /*
     * Graceful teardown fetches nothing more (TRM §10.1.3.4 step 1): a
     * descriptor still in the TX ring stays there for the host's reset
     * (Linux k3_udma_glue_reset_tx_chn()). TX_NOTDPKT (supr_tdpkt), as
     * PDK reads it: the teardown packet goes, no TDCM to the TCQ.
     */
    f->e.tchan[TCHAN].supr_tdpkt = 1;
    hd_init(f, HD(0), 64, true, 4, PKT_CQ, BUF(0), 64, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 2);
    g_assert_cmpint(f->ep.teardowns, ==, 2);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 0);
    g_assert_cmphex(pop(f, TCHAN), ==, HD(0));

    /* The peer refuses the teardown packet: held until its kick. */
    f->e.tchan[TCHAN].supr_tdpkt = 0;
    f->ep.refuse = true;
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 3);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 0);
    f->ep.refuse = false;
    ti_k3_udmap_engine_psil_kick(&f->e, EP_TX);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 4);
    g_assert_cmpint(f->ep.teardowns, ==, 3);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmphex(pop(f, PKT_CQ), ==, (TCHAN << 4) | 1);

    /* TCQ 0xFFFF (PDK's "TD CQ not used"): no TDCM, no error. */
    f->e.tchan[TCHAN].supr_tdpkt = 0;
    f->e.tchan[TCHAN].cq = 0xffff;
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 0);
    f->e.tchan[TCHAN].cq = PKT_CQ;

    /* A packet already fetched (held, refused) completes first. */
    f->e.tchan[TCHAN].supr_tdpkt = 0;
    guest_push(&f->ra, TCHAN, HD(0));
    f->ep.refuse = true;
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    f->ep.refuse = false;
    ti_k3_udmap_engine_psil_kick(&f->e, EP_TX);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.teardowns, ==, 5);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    g_assert_cmphex(pop(f, PKT_CQ), ==, (TCHAN << 4) | 1);

    /* Forced, the peer refusing: no wait; the marker has bit 31. */
    f->e.tchan[TCHAN].supr_tdpkt = 0;
    f->ep.refuse = true;
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_FTDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, true, TCHAN,
                                             TI_K3_UDMAP_RT_CTL, &v));
    g_assert_cmphex(v, ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_cmphex(pop(f, PKT_CQ), ==, 0x80000000ULL | (TCHAN << 4) | 1);
    teardown_fixture(f);
}

/* An enabled packet rchan with flow 82 and its default flow 4. */
static Fixture *setup_pkt_rx(uint8_t error_handling)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_PKT_PBRR);
    TIK3RingCfg rc = { 0 };
    TIK3UdmapChan *r = &f->e.rchan[RCHAN];
    /* FLOW_CFG as k3_udma_glue_cfg_rx_flow() sends it for the CPSW. */
    TIK3UdmapFlow fl = {
        .einfo_present = 1, .psinfo_present = 1,
        .error_handling = error_handling, .desc_type = 0,
        .dest_qnum = RX_RING, .src_tag_lo_sel = 4,
        .fdq_qnum = { FDQ, FDQ, FDQ, FDQ },
    };

    r->chan_type = TI_K3_UDMAP_CHAN_PKT_PBRR;
    r->cq = 0xffff;
    r->flowid_start = RX_FLOW;
    r->flowid_cnt = 1;
    r->paired = true;
    r->peer_thread = EP_RX;
    f->e.rflow[RX_FLOW] = fl;
    fl.dest_qnum = RX_RING2;
    f->e.rflow[RCHAN] = fl;
    ti_k3_ringacc_ring_cfg(&f->ra, RX_RING, &rc);
    ti_k3_ringacc_ring_cfg(&f->ra, RX_RING2, &rc);
    ti_k3_ringacc_ring_cfg(&f->ra, FDQ, &rc);
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_CTL,
                                              TI_K3_UDMAP_CTL_EN));
    return f;
}

/* A free descriptor as am65_cpsw_nuss_rx_push() makes it. */
static void fdq_add(Fixture *f, uint32_t n, uint32_t blen)
{
    hd_init(f, HD(n), 0, true, 4, 0, BUF(n), blen, 0);
    wr32(f, HD(n) + 12, 0);
    guest_push(&f->ra, FDQ, HD(n));
}

static uint8_t pkt_data[3000];

static TIK3PsilPacket rx_pkt(uint32_t len, uint16_t flow)
{
    TIK3PsilPacket p = {
        .data = pkt_data, .len = len, .epib_present = true,
        .epib = { 0x11, 0x22, 0x33, 0x44 }, .psdata_words = 4,
        .psdata = { 0x55, 0x66, 0x77, 0x88 }, .src_tag = 1,
        .dst_tag = 0x0203, .flow_id = flow, .pkt_type = 7,
    };

    for (uint32_t i = 0; i < sizeof(pkt_data); i++) {
        pkt_data[i] = (i * 31 + 7) & 0xff;
    }
    return p;
}

static void test_pkt_rx_flow(void)
{
    Fixture *f = setup_pkt_rx(1);
    TIK3PsilPacket p = rx_pkt(1500, RX_FLOW);
    uint32_t v;

    fdq_add(f, 0, 1000);
    fdq_add(f, 1, 1000);
    fdq_add(f, 2, 2000);
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_OK);
    /* Two buffers, chained; the packet descriptor on the flow's ring. */
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, RX_RING), ==, 1);
    g_assert_cmphex(pop(f, RX_RING), ==, HD(0));
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, FDQ), ==, 1);
    g_assert_cmphex(rd32(f, HD(0)), ==,
                    (1U << 30) | (1U << 29) | (4U << 22) | 1500);
    g_assert_cmphex(rd32(f, HD(0) + 4) & 0x3fff, ==, RX_FLOW);
    g_assert_cmphex(rd32(f, HD(0) + 8) >> 27, ==, 7);
    /* src_tag_lo_sel 4: the remote source tag; the rest kept (0). */
    g_assert_cmphex(rd32(f, HD(0) + 12), ==, 1U << 16);
    g_assert_cmphex(ldq_le_p(f->ram + HD(0) - RAM_BASE + 16), ==, HD(1));
    g_assert_cmphex(ldq_le_p(f->ram + HD(0) - RAM_BASE + 24), ==, BUF(0));
    g_assert_cmpuint(rd32(f, HD(0) + 32), ==, 1000);
    g_assert_cmpuint(rd32(f, HD(1) + 32), ==, 500);
    g_assert_cmphex(ldq_le_p(f->ram + HD(1) - RAM_BASE + 16), ==, 0);
    g_assert_cmpint(memcmp(f->ram + BUF(0) - RAM_BASE, pkt_data, 1000), ==,
                    0);
    g_assert_cmpint(memcmp(f->ram + BUF(1) - RAM_BASE, pkt_data + 1000, 500),
                    ==, 0);
    g_assert_cmphex(rd32(f, HD(0) + 48), ==, 0x11);
    g_assert_cmphex(rd32(f, HD(0) + 60), ==, 0x44);
    g_assert_cmphex(rd32(f, HD(0) + 64), ==, 0x55);
    g_assert_cmphex(rd32(f, HD(0) + 76), ==, 0x88);
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, false, RCHAN,
                                             TI_K3_UDMAP_RT_PCNT, &v));
    g_assert_cmpuint(v, ==, 1);

    /* Flow 0x3fff (or one outside the range): the default flow, rchan 4. */
    p = rx_pkt(100, 0x3fff);
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_OK);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, RX_RING), ==, 0);
    g_assert_cmphex(pop(f, RX_RING2), ==, HD(2));
    g_assert_cmphex(rd32(f, HD(2) + 4) & 0x3fff, ==, RCHAN);
    g_assert_cmpuint(rd32(f, HD(2)) & 0x3fffff, ==, 100);
    /* Another source thread is not paired; a disabled rchan neither. */
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX + 1, &p), ==,
                    TI_K3_PSIL_NOT_PAIRED);
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_CTL, 0));
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_NOT_PAIRED);
    teardown_fixture(f);
}

static void test_pkt_rx_starved(void)
{
    Fixture *f = setup_pkt_rx(1);
    TIK3PsilPacket p = rx_pkt(1500, RX_FLOW);

    /* Enabling the paired rchan tells the endpoint once. */
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.spaces, ==, 1);
    f->ep.spaces = 0;
    /* No free descriptor: nothing written, wait. */
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_NO_DESC);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, RX_RING), ==, 0);
    /* One where two are needed: it goes back, nothing written. */
    fdq_add(f, 0, 1000);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.spaces, ==, 1);
    g_assert_cmphex(f->ep.space_thread, ==, EP_RX);
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_NO_DESC);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, FDQ), ==, 1);
    g_assert_cmpuint(rd32(f, HD(0)) & 0x3fffff, ==, 0);
    /* The second push: space, and the packet goes in. */
    fdq_add(f, 1, 1000);
    g_assert_cmpint(f->kicks, ==, 1);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.spaces, ==, 2);
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_OK);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, RX_RING), ==, 1);
    /* Pushes with no one starved tell no one. */
    fdq_add(f, 2, 1000);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.spaces, ==, 2);
    teardown_fixture(f);

    /* Error handling 0: dropped and counted. */
    f = setup_pkt_rx(0);
    p = rx_pkt(64, RX_FLOW);
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                    TI_K3_PSIL_DROPPED);
    g_assert_cmpuint(f->e.rchan[RCHAN].drops, ==, 1);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    f->ep.spaces = 0;
    fdq_add(f, 0, 1000);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.spaces, ==, 0);
    teardown_fixture(f);
}

static void test_pkt_rx_teardown(void)
{
    Fixture *f = setup_pkt_rx(1);
    TIK3PsilPacket td = { .teardown = true };
    uint32_t v;

    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_PEER_RT_EN,
                                              TI_K3_UDMAP_PEER_RT_EN_ENABLE));
    /* k3_udma_glue_tdown_rx_chn(): PEER_RT_EN = ENABLE | TEARDOWN. */
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_PEER_RT_EN,
                                              TI_K3_UDMAP_PEER_RT_EN_ENABLE |
                                              TI_K3_UDMAP_PEER_RT_EN_TEARDOWN));
    g_assert_cmpint(f->ep.td_requests, ==, 1);
    g_assert_cmphex(f->ep.td_thread, ==, EP_RX);
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, false, RCHAN,
                                             TI_K3_UDMAP_RT_CTL, &v));
    g_assert_cmphex(v, ==, TI_K3_UDMAP_CTL_EN);
    /* The endpoint's teardown packet ends it. */
    g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &td), ==,
                    TI_K3_PSIL_OK);
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, false, RCHAN,
                                             TI_K3_UDMAP_RT_CTL, &v));
    g_assert_cmphex(v, ==, TI_K3_UDMAP_CTL_TDOWN);
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, false, RCHAN,
                                             TI_K3_UDMAP_RT_PEER_RT_EN, &v));
    g_assert_cmphex(v, ==, 0);
    /* rxcq 0xffff: no marker anywhere. */
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, RX_RING), ==, 0);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, RX_RING2), ==, 0);
    teardown_fixture(f);
}

/* A packet tchan paired with an own rchan: TX into an RX flow. */
static void test_pkt_loopback(void)
{
    Fixture *f = setup_pkt_rx(1);
    TIK3UdmapChan *c = &f->e.tchan[TCHAN];
    TIK3RingCfg rc = { 0 };

    c->cq = PKT_CQ;
    ti_k3_ringacc_ring_cfg(&f->ra, PKT_CQ, &rc);
    c->paired = true;
    c->peer_thread = 0x9000 + RCHAN;
    f->e.rchan[RCHAN].peer_thread = 0x1000 + TCHAN;
    hd_init(f, HD(0), 200, true, 4, PKT_CQ, BUF(0), 200, 0);
    wr32(f, HD(0) + 4, RX_FLOW);
    for (int i = 0; i < 200; i++) {
        f->ram[BUF(0) - RAM_BASE + i] = i ^ 0x5a;
    }
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    /* No free descriptor yet: the tchan holds the packet. */
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 0);
    g_assert_true(c->blocked);
    fdq_add(f, 4, 1000);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    g_assert_cmphex(pop(f, RX_RING), ==, HD(4));
    g_assert_cmpuint(rd32(f, HD(4)) & 0x3fffff, ==, 200);
    g_assert_cmpint(memcmp(f->ram + BUF(4) - RAM_BASE,
                           f->ram + BUF(0) - RAM_BASE, 200), ==, 0);
    g_assert_cmphex(rd32(f, HD(4) + 12), ==, 0x0002U << 16);
    g_assert_cmphex(rd32(f, HD(4) + 48), ==, 0xe0000000);
    g_assert_cmpint(f->ep.packets, ==, 0);
    /* TX teardown goes through to the rchan as well. */
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(pop(f, PKT_CQ), ==, (TCHAN << 4) | 1);
    g_assert_cmphex(f->e.rchan[RCHAN].ctl, ==, TI_K3_UDMAP_CTL_TDOWN);
    teardown_fixture(f);
}

/*
 * Bad packets and the budget (the own-ring rule above, in packet mode):
 * a descriptor returning to its own TX ring, a chain that loops, a TR
 * descriptor and a monolithic one on a packet channel: each costs
 * budget, comes back with ERROR, and no run goes on for ever.
 */
static void test_pkt_bounded(void)
{
    Fixture *f = setup_pkt_tx();
    uint64_t before;

    hd_init(f, HD(0), 64, true, 4, TCHAN, BUF(0), 64, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    for (int i = 0; i < 3; i++) {
        before = f->ra.pops;
        g_assert_true(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
        /* 64 bytes + 64 per pop + 64 for its one buffer. */
        g_assert_cmpuint(f->ra.pops - before, <=,
                         TI_K3_UDMAP_RUN_BUDGET / 128 + 1);
        g_assert_cmpuint(f->ra.pops - before, >, 1000);
    }
    ctl(f, 0);
    g_assert_false(ti_k3_udmap_engine_run(&f->e, TI_K3_UDMAP_RUN_BUDGET));
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 1);
    pop(f, TCHAN);
    f->ep.packets = 0;

    /* next_desc pointing at itself, a packet longer than the data. */
    hd_init(f, HD(1), 100000, false, 0, PKT_CQ, BUF(1), 16, HD(1));
    guest_push(&f->ra, TCHAN, HD(1));
    /* A TR descriptor; a monolithic one (type 2). */
    desc_init(f, HD(2), 1, PKT_CQ);
    guest_push(&f->ra, TCHAN, HD(2));
    hd_init(f, HD(3), 64, false, 0, PKT_CQ, BUF(3), 64, 0);
    wr32(f, HD(3), (2U << 30) | 64);
    guest_push(&f->ra, TCHAN, HD(3));
    /* More than 32 psdata words. */
    hd_init(f, HD(4), 64, false, 0, PKT_CQ, BUF(4), 64, 0);
    wr32(f, HD(4), (1U << 30) | (33U << 22) | 64);
    guest_push(&f->ra, TCHAN, HD(4));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    /* the monolithic descriptor is a packet (TRM 10.1.3.7): one is sent */
    g_assert_cmpint(f->ep.packets, ==, 1);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 4);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(1));
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(2));
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(3));
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(4));
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);

    /* An unpaired packet channel: dropped, the descriptor returned. */
    f->e.tchan[TCHAN].paired = false;
    hd_init(f, HD(5), 64, false, 0, PKT_CQ, BUF(5), 64, 0);
    guest_push(&f->ra, TCHAN, HD(5));
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(5));
    teardown_fixture(f);

    /* RX: a free descriptor of 0 bytes for a packet: bounded, dropped. */
    f = setup_pkt_rx(1);
    for (int i = 0; i < 16; i++) {
        fdq_add(f, i, 0);
    }
    {
        TIK3PsilPacket p = rx_pkt(64, RX_FLOW);

        /* The FDQ double holds 16: the 17th pop starves (wait). */
        g_assert_cmpint(ti_k3_udmap_engine_psil_send(&f->e, EP_RX, &p), ==,
                        TI_K3_PSIL_NO_DESC);
        g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, FDQ), ==, 16);
    }
    teardown_fixture(f);
}

/*
 * CTL.ERROR is access R (workbook sheet 209 TCHANRT_CTL_j/RCHANRT_CTL_j
 * bit 0): a write never sets it; TX_ERROR clears on a written 0, RX_ERROR
 * when the channel is disabled and enabled again.
 */
static void test_ctl_error(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    TIK3UdmapChan *r = &f->e.rchan[RCHAN];
    uint32_t v;

    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);
    f->e.tchan[TCHAN].ctl |= TI_K3_UDMAP_CTL_ERROR;
    ctl(f, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==,
                    TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);

    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_CTL,
                                              TI_K3_UDMAP_CTL_EN |
                                              TI_K3_UDMAP_CTL_ERROR));
    g_assert_cmphex(r->ctl, ==, TI_K3_UDMAP_CTL_EN);
    r->ctl |= TI_K3_UDMAP_CTL_ERROR;
    /* a 0 written to bit 0 on the running channel: still set */
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_CTL,
                                              TI_K3_UDMAP_CTL_EN));
    g_assert_cmphex(r->ctl, ==, TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_ERROR);
    /* disabled: still set; enabled again: clear */
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_CTL, 0));
    g_assert_true(ti_k3_udmap_engine_rt_read(&f->e, false, RCHAN,
                                             TI_K3_UDMAP_RT_CTL, &v));
    g_assert_cmphex(v, ==, TI_K3_UDMAP_CTL_ERROR);
    g_assert_true(ti_k3_udmap_engine_rt_write(&f->e, false, RCHAN,
                                              TI_K3_UDMAP_RT_CTL,
                                              TI_K3_UDMAP_CTL_EN));
    g_assert_cmphex(r->ctl, ==, TI_K3_UDMAP_CTL_EN);
    teardown_fixture(f);
}

/* TX type 3 is reserved (TCFG_j; 3 is an Rx type): the tchan does nothing */
static void test_tx_type3(void)
{
    Fixture *f = setup_pkt_tx();

    f->e.tchan[TCHAN].chan_type = TI_K3_UDMAP_CHAN_PKT_PBRR_SB;
    hd_init(f, HD(0), 100, false, 0, PKT_CQ, BUF(0), 100, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 0);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 0);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, TCHAN), ==, 1);
    teardown_fixture(f);
}

/*
 * Host packet length (Table 10-3 word 0 21:0): 0 sends nothing and only
 * reclaims; 3FFFFFh sends every buffer's length, no truncation.
 */
static void test_pkt_tx_len(void)
{
    Fixture *f = setup_pkt_tx();
    uint8_t want[2500];

    hd_init(f, HD(0), 0, false, 0, PKT_CQ, BUF(0), 100, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 0);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    g_assert_cmpuint(rt(f, TI_K3_UDMAP_RT_PCNT), ==, 0);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);

    hd_init(f, HD(0), 0x3fffff, false, 0, PKT_CQ, BUF(0), 1000, HD(1));
    hd_init(f, HD(1), 0, false, 0, 0, BUF(1), 1000, HD(2));
    hd_init(f, HD(2), 0, false, 0, 0, BUF(2), 500, 0);
    memcpy(want, f->ram + BUF(0) - RAM_BASE, 1000);
    memcpy(want + 1000, f->ram + BUF(1) - RAM_BASE, 1000);
    memcpy(want + 2000, f->ram + BUF(2) - RAM_BASE, 500);
    guest_push(&f->ra, TCHAN, HD(0));
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 1);
    g_assert_cmpuint(f->ep.last.len, ==, 2500);
    g_assert_cmpint(memcmp(f->ep.data, want, 2500), ==, 0);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);
    teardown_fixture(f);
}

/*
 * Return policy 1 (Table 10-5 word 2 bit 18; TRM 10.1.3.6 steps 10-12):
 * each buffer descriptor to its own queue as emptied, the rest of the
 * chain past the packet length too, the packet descriptor last.
 */
static void test_pkt_tx_retpolicy1(void)
{
    Fixture *f = setup_pkt_tx();

    hd_init(f, HD(0), 1500, false, 0, PKT_CQ, BUF(0), 1000, HD(1));
    wr32(f, HD(0) + 8, rd32(f, HD(0) + 8) | (1U << 18));
    hd_init(f, HD(1), 0, false, 0, PKT_CQ, BUF(1), 1000, HD(2));
    hd_init(f, HD(2), 0, false, 0, 0xffff, BUF(2), 1000, 0);
    guest_push(&f->ra, TCHAN, HD(0));
    ctl(f, TI_K3_UDMAP_CTL_EN);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmpint(f->ep.packets, ==, 1);
    g_assert_cmpuint(f->ep.last.len, ==, 1500);
    g_assert_cmpuint(ti_k3_ringacc_occ(&f->ra, PKT_CQ), ==, 3);
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(1));
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(2));
    g_assert_cmphex(pop(f, PKT_CQ), ==, HD(0));
    teardown_fixture(f);
}

/*
 * Zero outer counts are left out of the product (TRM 10.1.2.3.5.16):
 * ICNT1 0 against DICNT1 1 is no error, the 64 bytes move.
 */
static void test_zero_outer_count(void)
{
    Fixture *f = setup(TI_K3_UDMAP_CHAN_BCOPY_PBRR);
    Dims s0 = { { 64, 0, 0, 1 }, { 0 } };
    Dims d1 = { { 64, 1, 1, 0 }, { 0 } };

    desc_init(f, DESC, 1, CQ_RING);
    tr_set(f, DESC, 0, 15, SRC, &s0, DST, &d1);
    ctl(f, TI_K3_UDMAP_CTL_EN);
    guest_push(&f->ra, TCHAN, DESC);
    run(f, TI_K3_UDMAP_RUN_BUDGET);
    g_assert_cmphex(resp_status(f, DESC, 1, 0), ==, 0x00);
    g_assert_cmpint(memcmp(f->ram + DST - RAM_BASE, f->ram + SRC - RAM_BASE,
                           64), ==, 0);
    g_assert_cmphex(rt(f, TI_K3_UDMAP_RT_CTL), ==, TI_K3_UDMAP_CTL_EN);
    teardown_fixture(f);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-k3-udmap-engine/registers", test_registers);
    g_test_add_func("/ti-k3-udmap-engine/memcpy", test_memcpy);
    g_test_add_func("/ti-k3-udmap-engine/memcpy-two-trs",
                    test_memcpy_two_trs);
    g_test_add_func("/ti-k3-udmap-engine/four-dims", test_four_dims);
    g_test_add_func("/ti-k3-udmap-engine/teardown", test_teardown);
    g_test_add_func("/ti-k3-udmap-engine/sched-bins", test_sched_bins);
    g_test_add_func("/ti-k3-udmap-engine/bad-trs", test_bad_trs);
    g_test_add_func("/ti-k3-udmap-engine/not-bcopy", test_not_bcopy);
    g_test_add_func("/ti-k3-udmap-engine/own-ring-bounded",
                    test_own_ring_bounded);
    g_test_add_func("/ti-k3-udmap-engine/pkt-tx-single", test_pkt_tx_single);
    g_test_add_func("/ti-k3-udmap-engine/pkt-tx-chained",
                    test_pkt_tx_chained);
    g_test_add_func("/ti-k3-udmap-engine/pkt-tx-refused",
                    test_pkt_tx_refused);
    g_test_add_func("/ti-k3-udmap-engine/pkt-tx-teardown",
                    test_pkt_tx_teardown);
    g_test_add_func("/ti-k3-udmap-engine/pkt-rx-flow", test_pkt_rx_flow);
    g_test_add_func("/ti-k3-udmap-engine/pkt-rx-starved",
                    test_pkt_rx_starved);
    g_test_add_func("/ti-k3-udmap-engine/pkt-rx-teardown",
                    test_pkt_rx_teardown);
    g_test_add_func("/ti-k3-udmap-engine/pkt-loopback", test_pkt_loopback);
    g_test_add_func("/ti-k3-udmap-engine/pkt-bounded", test_pkt_bounded);
    g_test_add_func("/ti-k3-udmap-engine/ctl-error", test_ctl_error);
    g_test_add_func("/ti-k3-udmap-engine/tx-type3", test_tx_type3);
    g_test_add_func("/ti-k3-udmap-engine/pkt-tx-len", test_pkt_tx_len);
    g_test_add_func("/ti-k3-udmap-engine/pkt-tx-retpolicy1",
                    test_pkt_tx_retpolicy1);
    g_test_add_func("/ti-k3-udmap-engine/zero-outer-count",
                    test_zero_outer_count);
    return g_test_run();
}
