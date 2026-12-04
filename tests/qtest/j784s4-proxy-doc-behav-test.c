/*
 * J784S4 NAVSS proxy and secure proxy behaviours of TRM SPRUJ52E 10.2.5
 * (Proxy) and 10.2.6 (Secure Proxy) that no earlier list had: the rows of
 * TRM 10.2.5 and TRM 10.2.6
 * (docs repo).
 *
 * Written from TI's documents: the TRM sections each case names, Table
 * 2-1 (addresses), the register workbook J784S4_Registers_Public_20250808
 * (sheets 193 NAVSS0_PROXY_0, 201 NAVSS0_RINGACC_0, 203 NAVSS0_SEC_PROXY_0:
 * offsets and fields) and TISCI's J784S4 secure proxy and firewall pages
 * (thread allocation; firewall 4704 keeps SCFG and RT TIFS's, so the
 * cases write them as TIFS, as tests/qtest/j784s4-navss-doc-behav-test.c
 * does).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

/* ---- NAVSS0 ring accelerator and proxy (Table 2-1; sheets 193, 201) ---- */
#define RA_CFG          0x31080000ULL       /* + 0x100 * ring */
#define RA_RT           0x3c000000ULL       /* + 0x1000 * ring */
#define PX_TGT          0x33000000ULL       /* + 0x1000 * proxy */
#define RING            600                 /* a ring in no allocation */

enum { QM_MSG = 1 };
enum { ES4 = 0 };
enum { MODE_HEAD = 0, MODE_TAIL = 1, MODE_PEEK_HEAD = 2 };

/* scratch DDR for the ring */
#define MEM             0x90000000ULL

/* ---- NAVSS0 secure proxy (sheets 203/204; Table 2-1) ---- */
#define SP_RT           0x32400000ULL
#define SP_SCFG         0x32800000ULL
#define SP_TARGET       0x32c00000ULL
#define SP_THR(t)       (0x1000ULL * (t))
#define SP_STATUS(t)    (SP_RT + SP_THR(t))
#define SP_CTL(t)       (SP_SCFG + 0x1000 + SP_THR(t))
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

/* ---- ring and proxy helpers (sheet 201; 10.2.5.2.2, 10.2.5.2.5) ---- */
static void ring_setup(uint32_t r, uint64_t ba, int mode, int es,
                       uint32_t count)
{
    wr(RA_CFG + 0x100ULL * r + 0x40, (uint32_t)ba);
    wr(RA_CFG + 0x100ULL * r + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + 0x100ULL * r + 0x48,
       ((uint32_t)mode << 30) | ((uint32_t)es << 24) | count);
}

static uint32_t ring_occ(uint32_t r)
{
    return rd(RA_RT + 0x1000ULL * r + 0x18);
}

static uint64_t px(int p) { return PX_TGT + 0x1000ULL * p; }

static void px_ctl(int p, uint32_t q, int mode, int es)
{
    wr(px(p), ((uint32_t)es << 24) | ((uint32_t)mode << 16) | q);
}

/* the message's word @word of @bytes, right justified in the window */
static uint64_t px_data(int p, int bytes, int word)
{
    return px(p) + 0x200 + 512 - bytes + 4 * word;
}

static uint32_t px_error(int p) { return rd(px(p) + 4) >> 31; }

/* ---- secure proxy: SCFG and RT are TIFS's (firewall 4704) ---- */
static void tifs_wr(uint64_t a, uint32_t v)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    wr(a, v);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", false);
}

/*
 * TIFS's set-up of a queue between two threads (10.2.6.2.8 resource,
 * 10.2.6.2.2.1 credits): free outbound thread @out with @credits on queue
 * 0x55, inbound thread 11 reading queue 0x55, @out's destination 11.
 */
static void sp_route(int out, uint32_t credits)
{
    uint32_t ctl_rx = rd(SP_CTL(SP_RX));

    tifs_wr(SP_CTL(out), (credits << 16) | SP_QUEUE);
    tifs_wr(SP_CTL(SP_RX), (ctl_rx & ~0xffffu) | SP_QUEUE);
    tifs_wr(SP_DST(out), SP_RX);
}

/* Words 1..15 of a 64-byte message; the last holds the completion byte */
static void sp_send(int t, uint32_t first)
{
    for (int i = 1; i < 16; i++) {
        wr(SP_DATA(t, i), first + i - 1);
    }
}

/* Read the inbound thread's message; word 15 completes it */
static void sp_check_msg(int src, uint32_t first)
{
    g_assert_cmphex(rd(SP_DATA(SP_RX, 0)) & 0x3ff, ==, src);
    for (int i = 1; i < 16; i++) {
        g_assert_cmphex(rd(SP_DATA(SP_RX, i)), ==, first + i - 1);
    }
}

/* ====================================================================
 * 10.2.5 Proxy
 * ==================================================================== */

/*
 * TRM 10.2.5.2.1.1 Table 10-129: the ring accelerator's space 0x400-0x5FF
 * (proxy MODE 2) peeks from the head on reads and ignores writes: a
 * complete message written in peek mode pushes nothing (occupancy and
 * ring memory as before) and is no proxy error; a peek-mode read returns
 * the head element and leaves it on the ring; the head-mode read pops it.
 */
static void test_proxy_peek_write_ignored(void)
{
    start();
    ring_setup(RING, MEM, QM_MSG, ES4, 8);
    px_ctl(30, RING, MODE_TAIL, ES4);
    wr(px_data(30, 4, 0), 0x11);
    g_assert_cmpuint(ring_occ(RING), ==, 1);

    px_ctl(30, RING, MODE_PEEK_HEAD, ES4);
    wr(px_data(30, 4, 0), 0x22);            /* the message's last byte */
    g_assert_cmpuint(px_error(30), ==, 0);
    g_assert_cmpuint(ring_occ(RING), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MEM), ==, 0x11);
    g_assert_cmphex(qtest_readl(qts, MEM + 4), ==, 0);

    g_assert_cmphex(rd(px_data(30, 4, 0)), ==, 0x11);
    g_assert_cmpuint(ring_occ(RING), ==, 1);
    px_ctl(30, RING, MODE_HEAD, ES4);
    g_assert_cmphex(rd(px_data(30, 4, 0)), ==, 0x11);
    g_assert_cmpuint(ring_occ(RING), ==, 0);
    g_assert_cmpuint(px_error(30), ==, 0);
    stop();
}

/*
 * TRM 10.2.5.2.7 (TRM 10.2): the
 * proxy passes the secure, priv and privid of the host's final byte write
 * (a push) or first read (a pop) on to its target access, which the
 * queue's firewall checks as that host's. Firewall 4128 (the ring FIFO
 * pages, channel = ring; logger NAVSS0_UDMASS_DMSC_GLB) is opened on
 * RING's page for Priv-ID 1 non-secure supervisor only (bits 8 W, 9 R);
 * qtest's accesses are made as the master other-privid / -secure / -user
 * (check-other), so one qtest plays the same host at two privilege
 * levels. The supervisor's push and pop reach the ring; the user's are
 * refused at the target (the ring as it was, logged with SRC_ID 4128,
 * the target address in the FIFO window, Priv-ID 1, PRIV 0), and so are
 * Priv-ID 2's (code 3). A message's earlier writes and later reads do
 * not decide: the final write's and the first read's level do. No
 * PROXY_STATUS error in any case (not in TI's list, 10.2.5.2.9).
 */
#define FW_REG(id, ch, w) (0x45000000ULL + (id) * 0x400ULL + (ch) * 0x20 + \
                           (w) * 4)
#define UDMASS_GLB      0x45b0b000ULL
#define RING_FIFO       0x38000000ULL       /* + 0x1000 * ring, 4128 */

static void as_host(int privid, bool user)
{
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", false);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", user);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
}

static void as_qtest(void)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", false);
}

/* the held violation (HEADER0 SRC_ID, HEADER1 CODE, DATA0, DATA2, DATA3) */
static void expect_target_log(int code, uint32_t addr, uint32_t data2,
                              uint32_t bytes)
{
    g_assert_cmphex(rd(UDMASS_GLB + 0x24), ==, 1u << 24 | 4128u << 8);
    g_assert_cmphex(rd(UDMASS_GLB + 0x28), ==, (uint32_t)code << 16);
    g_assert_cmphex(rd(UDMASS_GLB + 0x2c), ==, addr);
    g_assert_cmphex(rd(UDMASS_GLB + 0x34), ==, data2);
    g_assert_cmphex(rd(UDMASS_GLB + 0x38), ==, bytes);   /* clears it */
}

static void test_proxy_perm_inherit(void)
{
    const int p = 31, es8 = 1;
    const uint32_t tail = (uint32_t)(RING_FIFO + 0x1000ULL * RING) + 0x3f8;
    const uint32_t head = (uint32_t)(RING_FIFO + 0x1000ULL * RING) + 0x1f8;

    start();
    ring_setup(RING, MEM, QM_MSG, es8, 8);
    /* 4128 channel RING: CONTROL ENABLE 0xA, CACHE_MODE; Priv-ID 1 NS sup */
    wr(FW_REG(4128, RING, 1), 0x010300);
    wr(FW_REG(4128, RING, 2), 0);
    wr(FW_REG(4128, RING, 3), 0);
    wr(FW_REG(4128, RING, 0), 0x20a);
    px_ctl(p, RING, MODE_TAIL, es8);

    /* supervisor: the push reaches the ring */
    as_host(1, false);
    wr(px_data(p, 8, 0), 0x1111);
    wr(px_data(p, 8, 1), 0x1112);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MEM), ==, 0x1111);

    /* user: refused at the target, PRIV 0, WRITE, 8 bytes */
    as_host(1, true);
    wr(px_data(p, 8, 0), 0x2221);
    wr(px_data(p, 8, 1), 0x2222);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MEM + 8), ==, 0);
    g_assert_cmpuint(px_error(p), ==, 0);
    expect_target_log(7, tail, 1u << 13 | 1, 8);

    /* another Priv-ID at supervisor level: no slot, code 3 */
    as_host(2, false);
    wr(px_data(p, 8, 0), 0x3331);
    wr(px_data(p, 8, 1), 0x3332);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 1);
    expect_target_log(3, tail, 1u << 13 | 1u << 9 | 2, 8);

    /* the final write decides: user first word, supervisor last word */
    as_host(1, true);
    wr(px_data(p, 8, 0), 0x4441);
    as_host(1, false);
    wr(px_data(p, 8, 1), 0x4442);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MEM + 8), ==, 0x4441);
    g_assert_cmphex(qtest_readl(qts, MEM + 12), ==, 0x4442);
    /* and the other way round: refused */
    as_host(1, false);
    wr(px_data(p, 8, 0), 0x5551);
    as_host(1, true);
    wr(px_data(p, 8, 1), 0x5552);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 2);
    expect_target_log(7, tail, 1u << 13 | 1, 8);

    /* pop: the user's first read is refused (data 0), the ring kept */
    px_ctl(p, RING, MODE_HEAD, es8);
    as_host(1, true);
    g_assert_cmphex(rd(px_data(p, 8, 0)), ==, 0);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 2);
    g_assert_cmpuint(px_error(p), ==, 0);
    expect_target_log(6, head, 1u << 12 | 1, 8);

    /* the first read decides: supervisor pops, the user reads the rest */
    as_host(1, false);
    g_assert_cmphex(rd(px_data(p, 8, 0)), ==, 0x1111);
    as_host(1, true);
    g_assert_cmphex(rd(px_data(p, 8, 1)), ==, 0x1112);
    as_qtest();
    g_assert_cmpuint(ring_occ(RING), ==, 1);
    /* no violation from those: nothing pending (EXCEPTION_PEND_SET) */
    g_assert_cmphex(rd(UDMASS_GLB + 0x40), ==, 0);
    g_assert_cmpuint(px_error(p), ==, 0);
    stop();
}

/*
 * TRM 10.2.4.2.2.4-8: the ring memory access of a push keeps the pusher's
 * command attributes (Priv-ID, secure, privilege); only address and Route
 * ID are replaced. The ring's ISC region (workbook RINGACC0_ISC
 * RING_CONTROL_j: ENABLE 3:0 0xA, PRIV_ID 15:8, PASS 21, PRIV 25:24,
 * NOPRIV 27:26) replaces them when enabled. The ring lives in NAVSS0
 * MSRAM (0x30000000), behind firewall 4161 region 0, which lets only
 * Priv-ID 1 non-secure supervisor write; firewall 4128 lets Priv-ID 1
 * supervisor and user reach the ring's FIFO window.
 */
#define MSRAM_RING      0x30008000ULL
#define RA_ISC          0x45870000ULL       /* + 0x20 * ring */

static void push8(int p, uint32_t v)
{
    wr(px_data(p, 8, 0), v);
    wr(px_data(p, 8, 1), v + 1);
}

static void test_ring_mem_creds(void)
{
    const int p = 32, es8 = 1;
    const uint64_t tail = RING_FIFO + 0x1000ULL * RING + 0x3f8;
    const uint64_t isc = RA_ISC + 0x20ULL * RING;
    int k;

    start();
    for (k = 0; k < 16; k++) {
        wr(MSRAM_RING + 4 * k, 0);
    }
    ring_setup(RING, MSRAM_RING, QM_MSG, es8, 8);
    /* 4128 channel RING: Priv-ID 1, NS supervisor and user read/write */
    wr(FW_REG(4128, RING, 1), 0x013300);
    wr(FW_REG(4128, RING, 2), 0);
    wr(FW_REG(4128, RING, 3), 0);
    wr(FW_REG(4128, RING, 0), 0x20a);
    /* 4161 region 0 (MSRAM0, START/END at reset): Priv-ID 1 NS sup R/W */
    wr(FW_REG(4161, 0, 1), 0x010300);
    wr(FW_REG(4161, 0, 2), 0);
    wr(FW_REG(4161, 0, 3), 0);
    wr(FW_REG(4161, 0, 0), 0x20a);
    px_ctl(p, RING, MODE_TAIL, es8);

    /* 1: host 1 supervisor: the ring memory write is its own, it lands */
    as_host(1, false);
    push8(p, 0x1110);
    /* 2: host 1 user: the same push, refused at the MSRAM firewall */
    as_host(1, true);
    push8(p, 0x2220);
    /* 3: ISC PRIV bit 0 set (PRIV_ID 1): the user's push is privileged */
    as_qtest();
    wr(isc, 1u << 24 | 1u << 8 | 0xa);
    as_host(1, true);
    push8(p, 0x3330);
    /* 4: ISC PRIV_ID 5 replaces the supervisor's Priv-ID 1: refused */
    as_qtest();
    wr(isc, 1u << 24 | 5u << 8 | 0xa);
    as_host(1, false);
    push8(p, 0x4440);
    /* 5: PASS keeps Priv-ID 1: lands */
    as_qtest();
    wr(isc, 1u << 21 | 5u << 8 | 0xa);
    as_host(1, false);
    push8(p, 0x5550);
    /* 6: NOPRIV bit 0 clears the supervisor's privilege: refused */
    as_qtest();
    wr(isc, 1u << 26 | 1u << 21 | 0xa);
    as_host(1, false);
    push8(p, 0x6660);
    /* 7: ISC disabled, host 1 supervisor straight to the FIFO window */
    as_qtest();
    wr(isc, 0);
    as_host(1, false);
    qtest_writeq(qts, tail, 0x777100007770ULL);
    as_qtest();

    g_assert_cmpuint(ring_occ(RING), ==, 7);
    g_assert_cmphex(rd(MSRAM_RING + 0), ==, 0x1110);
    g_assert_cmphex(rd(MSRAM_RING + 4), ==, 0x1111);
    g_assert_cmphex(rd(MSRAM_RING + 8), ==, 0);
    g_assert_cmphex(rd(MSRAM_RING + 16), ==, 0x3330);
    g_assert_cmphex(rd(MSRAM_RING + 24), ==, 0);
    g_assert_cmphex(rd(MSRAM_RING + 32), ==, 0x5550);
    g_assert_cmphex(rd(MSRAM_RING + 40), ==, 0);
    g_assert_cmphex(rd(MSRAM_RING + 48), ==, 0x7770);
    g_assert_cmphex(rd(MSRAM_RING + 52), ==, 0x7771);
    stop();
}

/* ====================================================================
 * 10.2.6 Secure proxy
 * ==================================================================== */

/*
 * TRM 10.2.6.2.6.5: a thread in the error state (here a read of an
 * outbound thread, 10.2.6.2.9) ignores every access until its status bit
 * is cleared; "once cleared the proxy thread is put back into idle
 * state": the next message is taken and sent as any other.
 */
static void test_sp_error_clear_idle(void)
{
    start();
    sp_route(SP_OUT, 3);
    rd(SP_DATA(SP_OUT, 1));                 /* wrong direction: error */
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 1);
    sp_send(SP_OUT, 0x100);                 /* ignored */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 3);

    tifs_wr(SP_STATUS(SP_OUT), 0);          /* TIFS clears ERROR */
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 0);
    sp_send(SP_OUT, 0x200);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 2);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    sp_check_msg(SP_OUT, 0x200);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

/*
 * TRM 10.2.6.2.11: "There is a separate status bit per proxy thread for
 * these errors": thread 300's error leaves 301 (same queue) and the
 * inbound thread clear, and 301's messages still go through.
 */
static void test_sp_error_per_thread(void)
{
    start();
    sp_route(SP_OUT, 3);
    sp_route(SP_OUT + 1, 2);
    rd(SP_DATA(SP_OUT, 1));                 /* 300: wrong direction */
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 1);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT + 1))), ==, 0);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_RX))), ==, 0);

    sp_send(SP_OUT + 1, 0x300);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT + 1))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT + 1))), ==, 1);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    sp_check_msg(SP_OUT + 1, 0x300);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT + 1))), ==, 2);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_RX))), ==, 0);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 1);
    stop();
}

/*
 * TRM 10.2.6.2.6.1 and 10.2.6.2.2.1: a message completed with no credit
 * is not sent, the thread stays in write mode with the message, "so that
 * the message can be quickly completed when a credit becomes available":
 * once the earlier message is read (its credit back), writing the
 * completion byte again sends the kept message whole.
 * HW-VERIFY(tisci): a secure proxy message completed with no credit is sent whole by a second write of its completion byte once a credit is back; TI: 10.2.6.2.6.1 and 10.2.6.2.2.1 say the message stays in the proxy so that it can be "quickly completed" / sent when a credit is available, not by which access; check: from TIFS's side (main proxy SCFG writable) give free outbound thread 300 MAX_CNT 1 and inbound thread 301 (DIR 1) the same QUEUE of a ring set up in NAVSS0_RINGACC0, THREAD_DST(300) = 301, write two 60-byte messages to 0x32D2C004-0x32D2C03C, read the first at 0x32D2D004-0x32D2D03C, write 0x32D2C03C again: RT STATUS 0x3252D000 CUR_CNT 1 and the second message at 0x32D2D004 mean the model is right
 */
static void test_sp_no_credit_resend(void)
{
    start();
    sp_route(SP_OUT, 1);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 1);
    sp_send(SP_OUT, 0x100);                 /* the only credit */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);

    sp_send(SP_OUT, 0x200);                 /* no credit: kept */
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);

    sp_check_msg(SP_OUT, 0x100);            /* read: the credit is back */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 1);

    wr(SP_DATA(SP_OUT, 15), 0x200 + 14);    /* the completion byte again */
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 0);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    sp_check_msg(SP_OUT, 0x200);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_OUT))), ==, 1);
    g_assert_cmpuint(SP_ERR(rd(SP_STATUS(SP_OUT))), ==, 0);
    stop();
}

/*
 * TRM 10.2.6.2.6.2: the first read takes one message into the thread's
 * buffer; "further legal reads are allowed and return the accessed data
 * in the buffer": any word, in any order, again and by any size, give
 * that message while a second waits (no new message is taken before the
 * completion byte, 10.2.6.2.2.3).
 */
static void test_sp_read_from_buffer(void)
{
    start();
    sp_route(SP_OUT, 3);
    sp_send(SP_OUT, 0x400);
    sp_send(SP_OUT, 0x500);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 2);

    g_assert_cmphex(rd(SP_DATA(SP_RX, 3)), ==, 0x402);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 3)), ==, 0x402);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 14)), ==, 0x40d);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x400);
    g_assert_cmphex(qtest_readb(qts, SP_DATA(SP_RX, 2) + 1), ==, 0x04);
    g_assert_cmphex(qtest_readw(qts, SP_DATA(SP_RX, 5)), ==, 0x404);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 0)) & 0x3ff, ==, SP_OUT);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 2);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 15)), ==, 0x40e);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);

    g_assert_cmphex(rd(SP_DATA(SP_RX, 3)), ==, 0x502);
    sp_check_msg(SP_OUT, 0x500);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

/*
 * TRM 10.2.6.2.6.1: "further legal writes are stored in the buffer for
 * the enabled bytes and offset within the buffer": a byte or halfword
 * write changes only its own bytes of a word written before.
 */
static void test_sp_byte_enables(void)
{
    start();
    sp_route(SP_OUT, 3);
    wr(SP_DATA(SP_OUT, 1), 0x600);
    wr(SP_DATA(SP_OUT, 2), 0x11223344);
    qtest_writeb(qts, SP_DATA(SP_OUT, 2) + 1, 0xaa);
    wr(SP_DATA(SP_OUT, 3), 0x55667788);
    qtest_writew(qts, SP_DATA(SP_OUT, 3) + 2, 0xbeef);
    qtest_writeb(qts, SP_DATA(SP_OUT, 4) + 3, 0x9c);
    for (int i = 5; i < 16; i++) {
        wr(SP_DATA(SP_OUT, i), 0x600 + i);
    }
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 1);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 1)), ==, 0x600);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 2)), ==, 0x1122aa44);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 3)), ==, 0xbeef7788);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 4)) >> 24, ==, 0x9c);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 5)), ==, 0x605);
    g_assert_cmphex(rd(SP_DATA(SP_RX, 15)), ==, 0x60f);
    g_assert_cmpuint(SP_CUR(rd(SP_STATUS(SP_RX))), ==, 0);
    stop();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-proxy-doc-behav/proxy/peek-write-ignored",
                   test_proxy_peek_write_ignored);
    qtest_add_func("/j784s4-proxy-doc-behav/proxy/perm-inherit",
                   test_proxy_perm_inherit);
    qtest_add_func("/j784s4-proxy-doc-behav/ring/mem-creds",
                   test_ring_mem_creds);
    qtest_add_func("/j784s4-proxy-doc-behav/secproxy/error-clear-idle",
                   test_sp_error_clear_idle);
    qtest_add_func("/j784s4-proxy-doc-behav/secproxy/error-per-thread",
                   test_sp_error_per_thread);
    qtest_add_func("/j784s4-proxy-doc-behav/secproxy/no-credit-resend",
                   test_sp_no_credit_resend);
    qtest_add_func("/j784s4-proxy-doc-behav/secproxy/read-from-buffer",
                   test_sp_read_from_buffer);
    qtest_add_func("/j784s4-proxy-doc-behav/secproxy/byte-enables",
                   test_sp_byte_enables);
    return g_test_run();
}
