/*
 * J784S4 NAVSS behaviours of TRM SPRUJ52E 10.2.4 (ring accelerator),
 * 10.2.5 (proxy) and 10.2.6 (secure proxy) that the earlier lists state
 * only in general: the rows T8-T13 of
 * TRM 10.2.
 *
 * Written from TI's documents: the TRM sections each case names, Table
 * 2-1 (addresses), the register workbook J784S4_Registers_Public_20250808
 * (sheets 193, 201, 203, 213: offsets and fields) and TISCI's J784S4
 * secure proxy and firewall pages (thread allocation, firewall 4704).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- NAVSS0 ring accelerator and proxy (Table 2-1) ---- */
#define RA_CFG          0x31080000ULL
#define RA_RT           0x3c000000ULL
#define RA_FIFO         0x38000000ULL
#define RA_GCFG         0x31160000ULL
#define PX_TGT          0x33000000ULL
#define RING            610         /* free rings for the cases */

#define GCFG_ERROR_EVT  0x40
#define GCFG_ERROR_LOG  0x44
#define ERROR_LOG_PUSH  (1u << 31)

enum { QM_RING = 0, QM_MSG = 1, QM_CRED = 2 };
enum { ES4 = 0, ES8 = 1, ES16 = 2 };

/* scratch DDR; a 48-bit address nothing decodes (dma-indep's bus error) */
#define MEM(i)          (0x90000000ULL + (uint64_t)(i) * 0x2000)
#define NOWHERE         0xfff000000000ULL

/* ---- MAIN UDMASS INTA (sheet 213; Table 2-1) ---- */
#define INTA_IMAP       0x30940000ULL       /* + 8 * event */
#define INTA_VINT       0x33d00000ULL       /* + 0x1000 * vint */
#define VINT_ENSET      0x00
#define VINT_STSET      0x10

/* ---- NAVSS0 secure proxy (sheets 203/204; Table 2-1) ---- */
#define SP_RT           0x32400000ULL
#define SP_SCFG         0x32800000ULL
#define SP_TARGET       0x32c00000ULL
#define SP_THR(t)       (0x1000ULL * (t))
#define SP_STATUS(t)    (SP_RT + SP_THR(t))
#define SP_THRESH(t)    (SP_RT + SP_THR(t) + 4)
#define SP_CTL(t)       (SP_SCFG + 0x1000 + SP_THR(t))
#define SP_EVT_MAP(t)   (SP_SCFG + 0x1004 + SP_THR(t))
#define SP_DST(t)       (SP_SCFG + 0x1008 + SP_THR(t))
#define SP_DATA(t, w)   (SP_TARGET + SP_THR(t) + 4 * (w))
#define SP_CUR(v)       ((v) & 0xff)
#define SP_ERR(v)       ((v) >> 31)
#define SP_OUT          300     /* in no TISCI allocation */
#define SP_RX           11      /* A72_2's response thread (inbound) */
#define SP_QUEUE        0x55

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

/* ---- rings (workbook sheet 201: CFG 0x100 apart, RT and FIFO 0x1000) ---- */
static uint64_t r_cfg(uint32_t r) { return RA_CFG + 0x100ULL * r; }
static uint64_t r_rt(uint32_t r) { return RA_RT + 0x1000ULL * r; }
static uint64_t r_fifo(uint32_t r) { return RA_FIFO + 0x1000ULL * r; }

static void ring_setup(uint32_t r, uint64_t ba, int mode, int es,
                       uint32_t count)
{
    wr(r_cfg(r) + 0x40, (uint32_t)ba);
    wr(r_cfg(r) + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(r_cfg(r) + 0x48, ((uint32_t)mode << 30) | ((uint32_t)es << 24) |
       count);
}

static uint32_t ring_occ(uint32_t r) { return rd(r_rt(r) + 0x18); }

/* ---- proxy (10.2.5.2.2: 4 KB a proxy; 10.2.5.2.5 address) ---- */
static uint64_t px(int p) { return PX_TGT + 0x1000ULL * p; }

static void px_ctl(int p, uint32_t q, int mode, int es)
{
    wr(px(p), ((uint32_t)es << 24) | ((uint32_t)mode << 16) | q);
}

/* word @word of a message of @bytes, right justified in the data space */
static uint64_t px_data(int p, int bytes, int word)
{
    return px(p) + 0x200 + 512 - bytes + 4 * word;
}

static uint32_t px_error(int p) { return rd(px(p) + 4) >> 31; }

/* ---- INTA ---- */
static void inta_map(uint32_t e, uint32_t v, uint32_t b)
{
    wr64(INTA_IMAP + 8ULL * e, ((uint64_t)v << 8) | b);
    wr64(INTA_VINT + 0x1000ULL * v + VINT_ENSET, 1ULL << b);
}

static bool inta_bit(uint32_t v, uint32_t b)
{
    return (rd64(INTA_VINT + 0x1000ULL * v + VINT_STSET) >> b) & 1;
}

/* ---- secure proxy: SCFG and RT are TIFS's (firewall 4704) ---- */
static void tifs_wr(uint64_t a, uint32_t v)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    wr(a, v);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", false);
}

/*
 * TIFS's set-up of a queue between two threads (10.2.6.2.8 resource,
 * 10.2.6.2.2.1 credits): free outbound thread 300 with 3 credits on queue
 * 0x55, inbound thread 11 reading queue 0x55, 300's destination 11.
 */
static void sp_route(void)
{
    uint32_t ctl_rx = rd(SP_CTL(SP_RX));

    tifs_wr(SP_CTL(SP_OUT), (3u << 16) | SP_QUEUE);
    tifs_wr(SP_CTL(SP_RX), (ctl_rx & ~0xffffu) | SP_QUEUE);
    tifs_wr(SP_DST(SP_OUT), SP_RX);
}

/* Words 1..15 of a 64-byte message; the last holds the completion byte */
static void sp_send(int t, uint32_t first)
{
    for (int i = 1; i < 16; i++) {
        wr(SP_DATA(t, i), first + i - 1);
    }
}

/* ====================================================================
 * 10.2.4 Ring accelerator
 * ==================================================================== */

/*
 * TRM 10.2.4.2.4: only legal pushes and pops capture a bus error, not
 * an operation that is illegal: a push or pop of more data than the
 * element (10.2.4.2.2.9: ignored, no ring memory access) on a ring whose
 * memory no target decodes sends no error event and logs nothing; the
 * legal push and pop on the same ring do.
 */
static void test_ring_illegal_no_bus_error(void)
{
    uint32_t r = RING, e = 4020, v = 205, b = 4;

    start();
    inta_map(e, v, b);
    wr(RA_GCFG + GCFG_ERROR_EVT, e);
    ring_setup(r, NOWHERE, QM_MSG, ES4, 8);
    wr64(r_fifo(r) + 0x3f8, 0x1111222233334444ULL);  /* 8 bytes > 4 */
    g_assert_cmpuint(ring_occ(r), ==, 0);
    g_assert_false(inta_bit(v, b));
    wr(r_fifo(r) + 0x3fc, 1);                         /* legal push */
    g_assert_true(inta_bit(v, b));
    g_assert_cmphex(rd(RA_GCFG + GCFG_ERROR_LOG), ==, ERROR_LOG_PUSH | r);
    g_assert_false(inta_bit(v, b));
    g_assert_cmpuint(ring_occ(r), ==, 1);
    g_assert_cmphex(rd64(r_fifo(r) + 0x1f8), ==, 0);  /* 8 bytes > 4 */
    g_assert_cmpuint(ring_occ(r), ==, 1);
    g_assert_false(inta_bit(v, b));
    rd(r_fifo(r) + 0x1fc);                            /* legal pop */
    g_assert_true(inta_bit(v, b));
    g_assert_cmphex(rd(RA_GCFG + GCFG_ERROR_LOG), ==, r);
    stop();
}

/*
 * TRM 10.2.4.2.2.9 (with 10.2.4.2.2.1.3): a push that leaves a
 * special field unwritten still counts (index and occupancy move) and
 * the field is taken as 0: a credentials-mode push of the message word
 * alone gives the consumer credentials 0, whatever the ring memory held.
 */
static void test_ring_cred_unwritten_zero(void)
{
    uint32_t r = RING;
    uint64_t v;

    start();
    qtest_memset(qts, MEM(0), 0xa5, 64);
    ring_setup(r, MEM(0), QM_CRED, ES4, 8);
    wr(r_fifo(r) + 0x3fc, 0xc0de0001);      /* the message word only */
    g_assert_cmpuint(ring_occ(r), ==, 1);
    v = rd64(r_fifo(r) + 0x1f8);            /* credentials + message */
    g_assert_cmphex(v, ==, 0xc0de0001ULL << 32);
    g_assert_cmpuint(ring_occ(r), ==, 0);
    stop();
}

/* ====================================================================
 * 10.2.5 Proxy
 * ==================================================================== */

/*
 * TRM 10.2.5.2.6 (and 10.2.5.2.9): after an error the proxy is back
 * in idle: once software has cleared PROXY_STATUS ERROR, a new message
 * (another PROXY_CTL, or the same) is taken and sent whole, and the lost
 * half message reaches no ring.
 * The time in between (ERROR set): HW-VERIFY in hw/dma/ti-k3-ringacc.c.
 */
static void test_proxy_idle_after_error(void)
{
    uint32_t r = RING, q = RING + 1;

    start();
    ring_setup(r, MEM(0), QM_MSG, ES16, 8);
    ring_setup(q, MEM(1), QM_MSG, ES16, 8);
    px_ctl(30, r, 1, ES16);
    wr(px_data(30, 16, 0), 0x11);           /* write state */
    wr(px_data(30, 16, 1), 0x12);
    px_ctl(30, q, 1, ES16);                 /* another target: error */
    wr(px_data(30, 16, 2), 0x13);
    g_assert_cmpuint(px_error(30), ==, 1);
    wr(px(30) + 4, 0);                      /* software clears ERROR */
    g_assert_cmpuint(px_error(30), ==, 0);
    for (int i = 0; i < 4; i++) {
        wr(px_data(30, 16, i), 0x40 + i);
    }
    g_assert_cmpuint(px_error(30), ==, 0);
    g_assert_cmpuint(ring_occ(q), ==, 1);
    g_assert_cmpuint(ring_occ(r), ==, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, MEM(1) + 4 * i), ==, 0x40 + i);
    }
    px_ctl(30, r, 1, ES16);                 /* and back to the first */
    for (int i = 0; i < 4; i++) {
        wr(px_data(30, 16, i), 0x50 + i);
    }
    g_assert_cmpuint(ring_occ(r), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MEM(0)), ==, 0x50);
    stop();
}

/*
 * TRM 10.2.5.2.6.2: the first read in idle, wherever in the message
 * it falls, puts the proxy in read state and reads the whole element
 * from the target in one burst (one pop); the other words, in any order,
 * come from the buffer; the read of the last byte ends the message and
 * the next read pops the next element.
 */
static void test_proxy_read_any_offset(void)
{
    uint32_t r = RING;

    start();
    ring_setup(r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(31, r, 1, ES16);
    for (int m = 0; m < 2; m++) {
        for (int i = 0; i < 4; i++) {
            wr(px_data(31, 16, i), 0x100 * (m + 1) + i);
        }
    }
    g_assert_cmpuint(ring_occ(r), ==, 2);
    px_ctl(31, r, 0, ES16);                 /* head: pops */
    g_assert_cmphex(rd(px_data(31, 16, 2)), ==, 0x102);
    g_assert_cmpuint(ring_occ(r), ==, 1);
    g_assert_cmphex(rd(px_data(31, 16, 0)), ==, 0x100);
    g_assert_cmphex(rd(px_data(31, 16, 1)), ==, 0x101);
    g_assert_cmphex(rd(px_data(31, 16, 2)), ==, 0x102);
    g_assert_cmpuint(ring_occ(r), ==, 1);
    g_assert_cmphex(rd(px_data(31, 16, 3)), ==, 0x103);  /* last byte */
    g_assert_cmpuint(ring_occ(r), ==, 1);
    g_assert_cmphex(rd(px_data(31, 16, 1)), ==, 0x201);  /* next one */
    g_assert_cmpuint(ring_occ(r), ==, 0);
    g_assert_cmpuint(px_error(31), ==, 0);
    stop();
}

/* ====================================================================
 * 10.2.6 Secure proxy
 * ==================================================================== */

/*
 * TRM 10.2.6.2.10: an inbound thread's threshold event is produced
 * once at least THR_CNT messages are there to read: with THR_CNT 2 one
 * pending message gives none, the second raises it, reading one drops it.
 * THR_EVT (SCFG EVT_MAP 15:0) seen in the UDMASS INTA.
 */
static void test_sp_thr_inbound(void)
{
    uint32_t e = 4021, v = 206, b = 5;

    start();
    sp_route();
    inta_map(e, v, b);
    tifs_wr(SP_EVT_MAP(SP_RX), 0xffff0000 | e);
    tifs_wr(SP_THRESH(SP_RX), 2);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    g_assert_false(inta_bit(v, b));
    sp_send(SP_OUT, 0x100);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_false(inta_bit(v, b));
    sp_send(SP_OUT, 0x200);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 2);
    g_assert_true(inta_bit(v, b));
    rd(SP_DATA(SP_RX, 15));                 /* one message read */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_false(inta_bit(v, b));
    stop();
}

/*
 * TRM 10.2.6.2.6.2 and 10.2.6.2.2.1: a read with nothing pending
 * gets the empty all-0 message and its completion takes nothing: the
 * count stays 0 (it does not wrap), no error, and the next message sent
 * is read normally.
 */
static void test_sp_empty_read_no_underflow(void)
{
    start();
    sp_route();
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    for (int i = 0; i < 16; i++) {
        g_assert_cmphex(rd(SP_DATA(SP_RX, i)), ==, 0);
    }
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_RX))), ==, 0);
    sp_send(SP_OUT, 0x500);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x500);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 15)), ==, 0x50e);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-navss-t3-behav/ring/illegal-no-bus-error",
                   test_ring_illegal_no_bus_error);
    qtest_add_func("/j784s4-navss-t3-behav/ring/cred-unwritten-zero",
                   test_ring_cred_unwritten_zero);
    qtest_add_func("/j784s4-navss-t3-behav/proxy/idle-after-error",
                   test_proxy_idle_after_error);
    qtest_add_func("/j784s4-navss-t3-behav/proxy/read-any-offset",
                   test_proxy_read_any_offset);
    qtest_add_func("/j784s4-navss-t3-behav/secproxy/thr-inbound",
                   test_sp_thr_inbound);
    qtest_add_func("/j784s4-navss-t3-behav/secproxy/empty-read",
                   test_sp_empty_read_no_underflow);
    return g_test_run();
}
