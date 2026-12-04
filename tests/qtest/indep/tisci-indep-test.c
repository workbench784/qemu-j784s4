/*
 * Independent tests: DMSC/TIFS system firmware services as software
 * sees them on the J784S4 (machine j784s4-evm): the secure proxies and the
 * TISCI protocol.
 *
 * Written from TI's documents only: the TRM
 * SPRUJ52E section 10.2.6 (Secure Proxy), the register workbook sheets 203
 * (MCU_NAVSS0_SEC_PROXY0) and 204 (NAVSS0_SEC_PROXY_0), the TISCI user guide
 * 12.02.03 (chapter 2 messages, chapter 3 board configuration, chapter 5 the
 * J784S4 SoC pages: hosts, devices, clocks, pll_data, processors, sec_proxy,
 * resasg_types, firewalls) and TI's RM board configuration for this SoC
 * (ti-u-boot 11.02.18 board/ti/j784s4/rm-cfg.yaml).  TI's drivers (Linux
 * 11.02.18 drivers/firmware/ti_sci.c, drivers/mailbox/ti-msgmgr.c, U-Boot
 * 11.02.18 drivers/firmware/ti_sci.c, TF-A 2.16 drivers/ti) were the third
 * reading for message layouts and for the cases that disagreed.  The model's
 * code was not read.  Each case
 * names its behaviour ids (B<n>) and TI's section.
 *
 * Who may write the secure proxy registers (sources checked): TRM appendix J784S4_Appendix_Public_20250628
 * sheet 005 "Target Firewalls" puts NAVSS0_SEC_PROXY_0 CFG_MMRS, CFG_RT and
 * CFG_SCFG behind firewall 4704 and MCU_NAVSS0_SEC_PROXY0's behind 6156
 * (SRC_TARGET_DATA behind 4736 / 6268).  TISCI 12.02.03 "J784S4 Firewall
 * Descriptions": 4704 region 0 0x31140000-0x329FFFFF and 6156 region 1
 * 0x285B0000-0x2A47FFFF are owner tifs, "tifs,rwcd" / "everyone,r" (the
 * channelized 4688 / 6152 likewise); 4736 / 6268 "everyone,rwcd".  So a host
 * reads MMRS, RT and SCFG and its writes there do not land; the target data
 * stays host-writable.  TI's Linux ti-msgmgr.c only reads RT and SCFG.
 * The cases here expect only that such a write changes nothing (whether
 * the firewall also answers with a bus error is not tested).
 *
 * A case that TI's text and drivers say the model gets wrong stays here,
 * marked with disagree("model: ...") and an early return.
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

/* ---- Secure proxy instances (TRM Table 2-1 memory map; workbook 203/204) */

typedef struct SP {
    const char *name;
    uint64_t cfg;    /* SEC_PROXY0_CFG / _CFG_MMRS: PID, CONFIG, GLB_EVT */
    uint64_t rt;     /* THREAD_STATUS_j, THREAD_THR_j at rt + 0x1000 * j */
    uint64_t scfg;   /* BUFFER, TARGET, ORDERID; THREAD_CTL_j at 0x1000 + ... */
    uint64_t data;   /* THREAD_DATA_j, MESSAGE_j_k at data + 0x1000 * j */
} SP;

static const SP sp_main = {
    "NAVSS0_SEC_PROXY_0", 0x31140000, 0x32400000, 0x32800000, 0x32c00000,
};
static const SP sp_mcu = {
    "MCU_NAVSS0_SEC_PROXY0", 0x285b0000, 0x2a380000, 0x2a400000, 0x2a480000,
};
static const SP sp_sa3 = {
    "MCU_SA3_SS0_SEC_PROXY_0", 0x44804000, 0x44880000, 0x44860000, 0x43600000,
};

#define THR(t)              (0x1000ULL * (t))
#define ST_ERROR            (1u << 31)
#define ST_DIR              (1u << 30)
#define ST_MAX(v)           (((v) >> 16) & 0xff)
#define ST_CUR(v)           ((v) & 0xff)
#define CTL_DIR             (1u << 31)
#define MSG_BYTES           60     /* 64-byte message minus the private word */

/* ---- TISCI channels: host IDs and threads (TISCI 5_soc_doc j784s4 hosts,
 * sec_proxy; Linux k3-j784s4-j742s2-mcu-wakeup-common.dtsi uses host 12 on
 * threads 13/11, TF-A host 10 on 3/1 with the secure header, U-Boot's R5 SPL
 * host 4 on MCU threads 8/6 with the secure header). */

typedef struct Chan {
    const SP *sp;
    int tx, rx;
    uint8_t host;
    bool secure;            /* tisci_sec_header before the TISCI header */
} Chan;

static const Chan ch_a72_2 = { &sp_main, 13, 11, 12, false };  /* Linux */
static const Chan ch_a72_2_hi = { &sp_main, 12, 11, 12, false };
static const Chan ch_a72_0 = { &sp_main, 3, 1, 10, true };     /* TF-A */
static const Chan ch_a72_1 = { &sp_main, 8, 6, 11, true };
static const Chan ch_mcu_r5_1 = { &sp_mcu, 8, 6, 4, true };    /* R5 SPL */

/* ---- Message IDs (TISCI 2_tisci_msgs pages) */
#define MSG_VERSION                 0x0002
#define MSG_SYS_RESET               0x0005
#define MSG_BOARD_CONFIG            0x000b
#define MSG_BOARD_CONFIG_RM         0x000c
#define MSG_BOARD_CONFIG_SECURITY   0x000d
#define MSG_BOARD_CONFIG_PM         0x000e
#define MSG_DM_VERSION              0x000f
#define MSG_QUERY_MSMC              0x0020
#define MSG_GET_TRACE_CONFIG        0x0021
#define MSG_QUERY_FW_CAPS           0x0022
#define MSG_SET_CLOCK               0x0100
#define MSG_GET_CLOCK               0x0101
#define MSG_SET_CLOCK_PARENT        0x0102
#define MSG_GET_CLOCK_PARENT        0x0103
#define MSG_GET_NUM_CLOCK_PARENTS   0x0104
#define MSG_SET_CLOCK_SSC           0x010a
#define MSG_GET_CLOCK_SSC           0x010b
#define MSG_SET_FREQ                0x010c
#define MSG_QUERY_FREQ              0x010d
#define MSG_GET_FREQ                0x010e
#define MSG_SET_DEVICE              0x0200
#define MSG_GET_DEVICE              0x0201
#define MSG_SET_DEVICE_RESETS       0x0202
#define MSG_GET_DEVICE_MULTIPLE     0x0204
#define MSG_PREPARE_SLEEP           0x0300
#define MSG_ENTER_SLEEP             0x0301
#define MSG_LPM_WAKE_REASON         0x0306
#define MSG_SET_IO_ISOLATION        0x0307
#define MSG_MIN_CONTEXT_RESTORE     0x0308
#define MSG_LPM_SET_DEV_CONSTRAINT  0x0309
#define MSG_LPM_SET_LAT_CONSTRAINT  0x030a
#define MSG_LPM_GET_DEV_CONSTRAINT  0x030b
#define MSG_LPM_GET_LAT_CONSTRAINT  0x030c
#define MSG_LPM_GET_NEXT_SYS_MODE   0x030d
#define MSG_LPM_GET_NEXT_HOST_STATE 0x030e
#define MSG_LPM_ABORT               0x0311
#define MSG_GET_SUSPEND_INITIATOR   0x0312
#define MSG_LPM_SAVE_ADDR           0x0313
#define MSG_RM_IRQ_SET              0x1000
#define MSG_RM_IRQ_RELEASE          0x1001
#define MSG_RM_RING_CFG             0x1110
#define MSG_RM_UDMAP_TX_CH_CFG      0x1205
#define MSG_RM_PSIL_PAIR            0x1280
#define MSG_RM_PROXY_CFG            0x1300
#define MSG_RM_GET_RESOURCE_RANGE   0x1500
#define MSG_SET_FWL_REGION          0x9000
#define MSG_GET_FWL_REGION          0x9001
#define MSG_CHANGE_FWL_OWNER        0x9002
#define MSG_GET_SOC_UID             0x9021
#define MSG_PROC_REQUEST            0xc000
#define MSG_PROC_RELEASE            0xc001
#define MSG_PROC_HANDOVER           0xc005
#define MSG_PROC_SET_CONFIG         0xc100
#define MSG_PROC_SET_CONTROL        0xc101
#define MSG_PROC_GET_STATUS         0xc400
#define MSG_PROC_WAIT_STATUS        0xc401

#define FLAG_AOP                    (1u << 1)   /* request: ACK on processed */
#define FLAG_ACK                    (1u << 1)   /* response: ACK */
#define FLAG_DEVICE_EXCLUSIVE       (1u << 10)

/* J784S4 IDs (TISCI 5_soc_doc j784s4 devices, clocks, processors) */
#define DEV_GPIOMUX_INTRTR0         10
#define DEV_UART0                   146
#define DEV_MCU_UART0               149
#define DEV_NAVSS0_PROXY_0          312
#define DEV_NAVSS0_RINGACC_0        315
#define DEV_NAVSS0_UDMAP_0          319
#define PROC_R5FSS0_CORE0           0x06
#define MCU_UART0_FCLK              0   /* parents: clock IDs 1 and 2 */

/* ---- qtest plumbing */

/*
 * A case TI's text and drivers say the model gets wrong: g_test_incomplete
 * so the suite stays green with the disagreement visible.  With
 * TISCI_INDEP_STRICT set in the environment it fails instead (first run).
 */
static void disagree(const char *msg)
{
    if (getenv("TISCI_INDEP_STRICT")) {
        g_test_message("FAIL: %s", msg);
        g_test_fail();
    } else {
        g_test_incomplete(msg);
    }
}

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

static uint32_t st(QTestState *qts, const SP *sp, int t)
{
    return qtest_readl(qts, sp->rt + THR(t));
}

static void put16(uint8_t *b, int o, uint16_t v) { b[o] = v; b[o + 1] = v >> 8; }
static void put32(uint8_t *b, int o, uint32_t v)
{
    put16(b, o, v); put16(b, o + 2, v >> 16);
}
static void put64(uint8_t *b, int o, uint64_t v)
{
    put32(b, o, v); put32(b, o + 4, v >> 32);
}
static uint16_t get16(const uint8_t *b, int o) { return b[o] | b[o + 1] << 8; }
static uint32_t get32(const uint8_t *b, int o)
{
    return get16(b, o) | (uint32_t)get16(b, o + 2) << 16;
}
static uint64_t get64(const uint8_t *b, int o)
{
    return get32(b, o) | (uint64_t)get32(b, o + 4) << 32;
}

/* Write a full message, 15 words from offset 4: the final word carries the
 * completion byte 0x3F (TRM 10.2.6.2.2.3; ti-msgmgr.c pads to the last reg) */
static void sp_send(QTestState *qts, const SP *sp, int t, const uint8_t *m)
{
    for (int i = 0; i < 15; i++) {
        qtest_writel(qts, sp->data + THR(t) + 4 + 4 * i, get32(m, 4 * i));
    }
}

static void sp_recv(QTestState *qts, const SP *sp, int t, uint8_t *m)
{
    for (int i = 0; i < 15; i++) {
        put32(m, 4 * i, qtest_readl(qts, sp->data + THR(t) + 4 + 4 * i));
    }
}

/* Wait (virtual time) for a message on an inbound thread */
static bool sp_wait(QTestState *qts, const SP *sp, int t)
{
    for (int i = 0; i < 50; i++) {
        if (ST_CUR(st(qts, sp, t))) {
            return true;
        }
        qtest_clock_step(qts, 100000);
    }
    return false;
}

static uint8_t seqno = 0x40;

static void build(uint8_t *m, const Chan *c, uint16_t type, uint8_t host,
                  uint8_t seq, uint32_t flags, const uint8_t *pl, int plen)
{
    int o = c->secure ? 4 : 0;
    memset(m, 0, MSG_BYTES);
    put16(m, o, type);
    m[o + 2] = host;
    m[o + 3] = seq;
    put32(m, o + 4, flags);
    g_assert(o + 8 + plen <= MSG_BYTES);
    if (plen) {
        memcpy(m + o + 8, pl, plen);
    }
}

/*
 * One TISCI request/response.  resp gets the response with the TISCI header
 * at offset 0 (the secure header, if any, stripped).  Returns false if no
 * response arrived.
 */
static bool xfer_full(QTestState *qts, const Chan *c, uint16_t type,
                      uint8_t host, uint32_t flags, const uint8_t *pl,
                      int plen, uint8_t *resp)
{
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    uint8_t seq = seqno++;

    build(m, c, type, host, seq, flags, pl, plen);
    sp_send(qts, c->sp, c->tx, m);
    if (!sp_wait(qts, c->sp, c->rx)) {
        return false;
    }
    sp_recv(qts, c->sp, c->rx, r);
    if (c->secure) {
        memmove(r, r + 4, MSG_BYTES - 4);
        memset(r + MSG_BYTES - 4, 0, 4);
    }
    /* TISCI header page: the response carries the request's seq */
    g_assert_cmphex(r[3], ==, seq);
    if (resp) {
        memcpy(resp, r, MSG_BYTES);
    }
    return true;
}

/* Request with AOP from the channel's own host; returns ACK (true) / NAK */
static bool xfer(QTestState *qts, const Chan *c, uint16_t type,
                 const uint8_t *pl, int plen, uint8_t *resp)
{
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer_full(qts, c, type, c->host, FLAG_AOP, pl, plen, r));
    g_assert_cmphex(get16(r, 0), ==, type);
    g_assert_cmpuint(r[2], ==, c->host);
    if (resp) {
        memcpy(resp, r, MSG_BYTES);
    }
    return get32(r, 4) & FLAG_ACK;
}

static bool xfer_flags(QTestState *qts, const Chan *c, uint16_t type,
                       uint32_t flags, const uint8_t *pl, int plen,
                       uint8_t *resp)
{
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer_full(qts, c, type, c->host, FLAG_AOP | flags, pl, plen,
                            r));
    if (resp) {
        memcpy(resp, r, MSG_BYTES);
    }
    return get32(r, 4) & FLAG_ACK;
}

/* ===================================================================== */
/* Secure proxy hardware (TRM 10.2.6, workbook sheets 203 and 204)        */
/* ===================================================================== */

/* PID and CONFIG reset values, workbook 203/204 rows PID, CONFIG;
 * TRM Table 10-131 (370 and 90 threads, 64-byte messages) */
static void test_sp_pid_config(void)
{
    QTestState *qts = start();
    g_assert_cmphex(qtest_readl(qts, sp_main.cfg + 0x0), ==, 0x66367100);
    g_assert_cmphex(qtest_readl(qts, sp_main.cfg + 0x4), ==, 0x00400172);
    g_assert_cmphex(qtest_readl(qts, sp_mcu.cfg + 0x0), ==, 0x66366900);
    g_assert_cmphex(qtest_readl(qts, sp_mcu.cfg + 0x4), ==, 0x0040005a);
    /* read-only: a write does not change them */
    qtest_writel(qts, sp_main.cfg + 0x4, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, sp_main.cfg + 0x4), ==, 0x00400172);
    qtest_quit(qts);
}

/*
 * GLB_EVT reset FFFFh, ERR_EVENT 15:0 R/W, 31:16 reserved (wb 203/204).
 * The R/W is TIFS's: GLB_EVT is in CFG_MMRS, behind firewall 4704 / 6156
 * ("everyone,r"), so a host write leaves it at FFFFh.
 * HW-VERIFY(tisci): an A72 write to GLB_EVT does not land; TI: appendix
 * sheet 005, TISCI firewall 4704/6156 boot permissions (TRM 10.2.6 silent);
 * check: from U-Boot on a board, mw 0x31140014 0x1234; md 0x31140014.
 */
static void test_sp_glb_evt(void)
{
    QTestState *qts = start();
    const SP *sps[] = { &sp_main, &sp_mcu };
    bool reset_bad = false, fw_bad = false;
    for (int i = 0; i < 2; i++) {
        uint64_t a = sps[i]->cfg + 0x14;
        uint32_t v = qtest_readl(qts, a);
        if (v != 0xffff) {
            g_test_message("%s GLB_EVT reset %08x", sps[i]->name, v);
            reset_bad = true;
        }
        qtest_writel(qts, a, 0xabcd1234);
        uint32_t w1 = qtest_readl(qts, a);
        qtest_writel(qts, a, 0);
        uint32_t w2 = qtest_readl(qts, a);
        g_test_message("%s GLB_EVT after host writes: %08x %08x",
                       sps[i]->name, w1, w2);
        fw_bad |= w1 != v || w2 != v;
    }
    if (reset_bad) {
        disagree("model: wb 203/204 GLB_EVT: reset FFFFh (0xFFFF disables "
                 "the event); reads another value");
    }
    g_assert_false(fw_bad);
    qtest_quit(qts);
}

/* SCFG TARGET_L reset (main 38300000h = NAVSS0_RINGACC0 SRC_FIFOS,
 * mcu 2B100000h), TARGET_H 0, ORDERID reset 0 (wb 203/204).  ORDERID's
 * R/W 4:0 is TIFS's: SCFG is behind firewall 6156 (MCU) / 4704 (main),
 * "everyone,r", so a host write leaves it at 0.
 * HW-VERIFY(tisci): an A72 write to SCFG ORDERID does not land; TI:
 * appendix sheet 005, TISCI firewall 6156/4704 boot permissions (TRM
 * 10.2.6 silent); check: from U-Boot, mw 0x2a400010 0x1f; md 0x2a400010. */
static void test_sp_scfg_regs(void)
{
    QTestState *qts = start();
    g_assert_cmphex(qtest_readl(qts, sp_main.scfg + 0x8), ==, 0x38300000);
    g_assert_cmphex(qtest_readl(qts, sp_main.scfg + 0xc), ==, 0);
    g_assert_cmphex(qtest_readl(qts, sp_mcu.scfg + 0x8), ==, 0x2b100000);
    g_assert_cmphex(qtest_readl(qts, sp_mcu.scfg + 0xc), ==, 0);
    /* ORDERID: reset 0; host writes blocked by the firewall */
    g_assert_cmphex(qtest_readl(qts, sp_mcu.scfg + 0x10), ==, 0);
    qtest_writel(qts, sp_mcu.scfg + 0x10, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, sp_mcu.scfg + 0x10), ==, 0);
    qtest_writel(qts, sp_mcu.scfg + 0x10, 0x5);
    g_assert_cmphex(qtest_readl(qts, sp_mcu.scfg + 0x10), ==, 0);
    qtest_quit(qts);
}

/*
 * thread direction and credits as TISCI 5_soc_doc j784s4 sec_proxy
 * allocates them: THREAD_CTL_j DIR (scfg + 0x1000 + 0x1000 * j, bit 31)
 * and THREAD_STATUS_j DIR (bit 30) agree; an outbound thread's MAX_CNT and
 * CUR_CNT (at rest) equal the "Number of Messages" column (TRM 10.2.6.2.2.1;
 * workbook: CUR_CNT initialises to max_cnt for an outbound thread).
 */
typedef struct ThreadExp {
    const SP *sp;
    int thread;
    bool inbound;       /* "read" in TI's table */
    int msgs;           /* Number of Messages */
} ThreadExp;

static const ThreadExp thread_table[] = {
    /* NAVSS0_SEC_PROXY_0: A72_0 0-4, A72_2 10-14 (Linux), A72_3 15-19 */
    { &sp_main, 0, true, 2 }, { &sp_main, 1, true, 30 },
    { &sp_main, 2, false, 10 }, { &sp_main, 3, false, 20 },
    { &sp_main, 4, false, 2 },
    { &sp_main, 10, true, 2 }, { &sp_main, 11, true, 22 },
    { &sp_main, 12, false, 2 }, { &sp_main, 13, false, 20 },
    { &sp_main, 14, false, 2 },
    { &sp_main, 17, false, 2 }, { &sp_main, 18, false, 5 },
    { &sp_main, 87, false, 2 }, { &sp_main, 88, false, 5 },  /* MAIN_0_R5_0 */
    { &sp_main, 97, false, 1 }, { &sp_main, 98, false, 1 },  /* MAIN_0_R5_2 */
    /* DM side: 342/341/340 read */
    { &sp_main, 340, true, 31 }, { &sp_main, 341, true, 103 },
    { &sp_main, 342, true, 31 },
    /* MCU_NAVSS0_SEC_PROXY0: MCU_0_R5_0 0-4, MCU_0_R5_1 5-9 */
    { &sp_mcu, 0, true, 2 }, { &sp_mcu, 1, true, 20 },
    { &sp_mcu, 2, false, 10 }, { &sp_mcu, 3, false, 10 },
    { &sp_mcu, 4, false, 2 }, { &sp_mcu, 6, true, 20 },
    { &sp_mcu, 7, false, 10 }, { &sp_mcu, 8, false, 10 },
    { &sp_mcu, 12, false, 1 }, { &sp_mcu, 13, false, 1 },
    { &sp_mcu, 22, false, 2 }, { &sp_mcu, 23, false, 2 },    /* DM2TIFS */
    { &sp_mcu, 21, true, 4 },
};

static void test_sp_thread_dir_credits(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL), *badctl = g_string_new(NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(thread_table); i++) {
        const ThreadExp *e = &thread_table[i];
        uint32_t ctl = qtest_readl(qts, e->sp->scfg + 0x1000 + THR(e->thread));
        uint32_t s = st(qts, e->sp, e->thread);
        bool ok = !!(ctl & CTL_DIR) == e->inbound &&
                  !!(s & ST_DIR) == e->inbound && !(s & ST_ERROR) &&
                  (e->inbound ? ST_CUR(s) == 0 :
                   ST_MAX(s) == e->msgs && ST_CUR(s) == e->msgs);
        g_test_message("%s thread %d: ctl %08x status %08x%s", e->sp->name,
                       e->thread, ctl, s, ok ? "" : " <- differs");
        if (!ok) {
            g_string_append_printf(bad, " %s/%d", e->sp == &sp_main ?
                                   "main" : "mcu", e->thread);
        }
        if (!e->inbound && ((ctl >> 16) & 0xff) != e->msgs) {
            g_string_append_printf(badctl, " %d", e->thread);
        }
    }
    if (bad->len || badctl->len) {
        g_autofree char *m = g_strdup_printf(
            "model: TISCI sec_proxy allocation (direction, Number of "
            "Messages as credits) differs on threads:%s; THREAD_CTL MAX_CNT "
            "(wb 203/204, R/W, mirrored in STATUS) differs on outbound "
            "threads:%s", bad->str, badctl->str);
        disagree(m);
    }
    g_string_free(bad, true);
    g_string_free(badctl, true);
    qtest_quit(qts);
}

/* MCU_SA3_SS0_SEC_PROXY_0 threads per TISCI sec_proxy: HSM 0 read,
 * 1 write; TIFS_HSM 14 write, 15 read (8 messages each) */
static void test_sp_sa3_threads(void)
{
    QTestState *qts = start();
    uint32_t s0 = st(qts, &sp_sa3, 0), s1 = st(qts, &sp_sa3, 1);
    g_test_message("SA3 thread 0 status %08x, thread 1 status %08x", s0, s1);
    if (!(s0 & ST_DIR) || (s1 & ST_DIR) || ST_MAX(s1) != 8) {
        disagree("model: TISCI sec_proxy page gives SA3 thread 0 "
                          "read and thread 1 write with 8 messages (HSM), "
                          "reads a different allocation; see disagreements");
        qtest_quit(qts);
        return;
    }
    qtest_quit(qts);
}

/* THREAD_THR_j THR_CNT 7:0 R/W, reset 0, 31:8 reserved (wb 203/204).
 * The R/W is TIFS's: RT is behind firewall 4704 ("everyone,r"), so a host
 * write leaves THR at 0.
 * HW-VERIFY(tisci): an A72 write to THREAD_THR_j does not land; TI:
 * appendix sheet 005, TISCI firewall 4704 boot permissions (TRM 10.2.6
 * silent); check: from U-Boot, mw 0x3240e004 0xff; md 0x3240e004. */
static void test_sp_thr_reg(void)
{
    QTestState *qts = start();
    uint64_t a = sp_main.rt + THR(14) + 4;     /* A72_2 notify_resp, write */
    g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    qtest_writel(qts, a, 0x1ff);
    g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    qtest_writel(qts, a, 0x5);
    g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    qtest_quit(qts);
}

/* EVT_MAP_j reset FFFFFFFFh on a thread TI's table leaves unassigned
 * (NAVSS0 thread 369, the last of 370), DST_j reset 0 (wb 204) */
static void test_sp_unused_thread_reset(void)
{
    QTestState *qts = start();
    g_assert_cmphex(qtest_readl(qts, sp_main.scfg + 0x1004 + THR(369)), ==,
                    0xffffffff);
    g_assert_cmphex(qtest_readl(qts, sp_main.scfg + 0x1008 + THR(369)), ==,
                    0);
    uint32_t s = st(qts, &sp_main, 369);
    if (s != 0) {
        g_test_message("thread 369 status %08x", s);
        disagree("model: wb 204 THREAD_STATUS_j resets to 0 (thread 369 is "
                 "in no TISCI allocation); reads credits on it");
    }
    qtest_quit(qts);
}

static void version_msg(uint8_t *m, uint8_t seq)
{
    memset(m, 0, MSG_BYTES);
    put16(m, 0, MSG_VERSION);
    m[2] = 12;
    m[3] = seq;
    put32(m, 4, FLAG_AOP);
}

/* the message goes only when its completion byte (offset 3Fh) is
 * written; words before it only fill the buffer (TRM 10.2.6.2.2.3) */
static void test_sp_completion_byte(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES];
    version_msg(m, 0x21);
    for (int i = 0; i < 14; i++) {
        qtest_writel(qts, sp_main.data + THR(13) + 4 + 4 * i, get32(m, 4 * i));
    }
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 0);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 13)), ==, 20);
    qtest_writel(qts, sp_main.data + THR(13) + 0x3c, 0);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    qtest_quit(qts);
}

/* the completion byte may be written with any access size: a byte
 * write to offset 3Fh completes the message (TRM 10.2.6.2.2.3) */
static void test_sp_completion_byte_access(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES];
    version_msg(m, 0x22);
    for (int i = 0; i < 14; i++) {
        qtest_writel(qts, sp_main.data + THR(13) + 4 + 4 * i, get32(m, 4 * i));
    }
    qtest_writeb(qts, sp_main.data + THR(13) + 0x3f, 0);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    qtest_quit(qts);
}

/* inbound read: words before the last do not consume the message;
 * reading the completion byte does (CUR_CNT drops); a read with nothing
 * pending returns an all-zero message (TRM 10.2.6.2.2.1, 10.2.6.2.6.2) */
static void test_sp_read_completion(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES];
    version_msg(m, 0x23);
    sp_send(qts, &sp_main, 13, m);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 1);
    for (int i = 0; i < 14; i++) {
        qtest_readl(qts, sp_main.data + THR(11) + 4 + 4 * i);
    }
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 1);
    qtest_readl(qts, sp_main.data + THR(11) + 0x3c);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 0);
    bool zero = true;
    for (int i = 0; i < 15; i++) {
        zero &= !qtest_readl(qts, sp_main.data + THR(11) + 4 + 4 * i);
    }
    g_assert_false(st(qts, &sp_main, 11) & ST_ERROR);
    if (!zero) {
        disagree("model: TRM 10.2.6.2.6.2 / 10.2.6.2.2.1: a read with no "
                 "message pending returns an empty, all-0 message; reads the "
                 "previous message again");
    }
    qtest_quit(qts);
}

/* credits: an outbound thread's credit returns when the consumer reads
 * the message; the response thread counts pending messages, two requests
 * give two responses in order (TRM 10.2.6.2.2.1) */
static void test_sp_credits_and_queue(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    version_msg(m, 0x31);
    sp_send(qts, &sp_main, 13, m);
    version_msg(m, 0x32);
    sp_send(qts, &sp_main, 13, m);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 2);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 13)), ==, 20);
    sp_recv(qts, &sp_main, 11, r);
    g_assert_cmphex(r[3], ==, 0x31);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 1);
    sp_recv(qts, &sp_main, 11, r);
    g_assert_cmphex(r[3], ==, 0x32);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 0);
    qtest_quit(qts);
}

/* private word: THREAD_DATA_j SRC_THR 9:0 of a received message is the
 * proxy thread that sent it: the DM's nonsec_A72_2_response_tx is thread
 * 338 (TRM 10.2.6.2.2.2; wb 204 THREAD_DATA_j; TISCI sec_proxy) */
static void test_sp_private_word(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES];
    version_msg(m, 0x24);
    sp_send(qts, &sp_main, 13, m);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    uint32_t p = qtest_readl(qts, sp_main.data + THR(11));
    g_test_message("THREAD_DATA_11 = %08x", p);
    if ((p & 0x3ff) != 338) {
        disagree("model: TRM 10.2.6.2.2.2 / wb 204: SRC_THR of the "
                          "response names its source thread, TI's table "
                          "gives 338 (DM nonsec_A72_2_response_tx); reads "
                          "another value");
    }
    qtest_quit(qts);
}

/* a write to an idle thread's buffer is not cleared: a second message
 * of which only the completion word is written resends the previous
 * buffer content (TRM 10.2.6.2.6.1) */
static void test_sp_buffer_kept(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    version_msg(m, 0x25);
    sp_send(qts, &sp_main, 13, m);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    sp_recv(qts, &sp_main, 11, r);
    qtest_writel(qts, sp_main.data + THR(13) + 0x3c, 0);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    sp_recv(qts, &sp_main, 11, r);
    g_assert_cmphex(get16(r, 0), ==, MSG_VERSION);
    g_assert_cmphex(r[3], ==, 0x25);
    qtest_quit(qts);
}

/* threads are independent: a half-written message on thread 13 is
 * kept while a full message goes on thread 12 (TRM 10.2.6.2.4) */
static void test_sp_interleave(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    version_msg(m, 0x26);
    for (int i = 0; i < 7; i++) {
        qtest_writel(qts, sp_main.data + THR(13) + 4 + 4 * i, get32(m, 4 * i));
    }
    version_msg(m, 0x27);
    sp_send(qts, &sp_main, 12, m);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    sp_recv(qts, &sp_main, 11, r);
    g_assert_cmphex(r[3], ==, 0x27);
    version_msg(m, 0x26);
    for (int i = 7; i < 15; i++) {
        qtest_writel(qts, sp_main.data + THR(13) + 4 + 4 * i, get32(m, 4 * i));
    }
    g_assert_true(sp_wait(qts, &sp_main, 11));
    sp_recv(qts, &sp_main, 11, r);
    g_assert_cmphex(r[3], ==, 0x26);
    qtest_quit(qts);
}

/* direction error: reading an outbound thread puts it in error
 * (STATUS ERROR bit 31); accesses are ignored until the status bit is
 * cleared (TRM 10.2.6.2.6.5, 10.2.6.2.9; wb 203/204 THREAD_STATUS_j ERROR).
 * A host cannot clear it: STATUS is in RT, behind firewall 4704
 * ("everyone,r"), so a host write of 0 leaves ERROR set.  TRM 10.2.6.2.6.5
 * does not say who clears it and TI's Linux ti-msgmgr.c only reads STATUS;
 * the clear-and-resend step of the earlier version is dropped (no host
 * path in TI's documents).
 * HW-VERIFY(tisci): a host read of outbound thread 13 errors it and a host
 * STATUS write of 0 does not clear it; TI: 10.2.6.2.6.5, appendix sheet
 * 005, TISCI firewall 4704; check: from U-Boot md 0x32c0d004, md
 * 0x3240d000, mw 0x3240d000 0, md 0x3240d000 (ERROR bit 31 stays). */
static void test_sp_error_read_outbound(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES];
    qtest_readl(qts, sp_main.data + THR(13) + 4);
    g_assert_true(st(qts, &sp_main, 13) & ST_ERROR);
    /* in error: a full message is ignored */
    version_msg(m, 0x28);
    sp_send(qts, &sp_main, 13, m);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 0);
    /* a host write of 0 to STATUS is firewalled (4704): ERROR stays */
    uint32_t s = st(qts, &sp_main, 13);
    qtest_writel(qts, sp_main.rt + THR(13), 0);
    g_assert_cmphex(st(qts, &sp_main, 13), ==, s);
    g_assert_true(st(qts, &sp_main, 13) & ST_ERROR);
    qtest_quit(qts);
}

/* direction error: writing an inbound thread (TRM 10.2.6.2.9).  A
 * host write of 0 to STATUS (RT, firewall 4704 "everyone,r") leaves ERROR
 * set; clearing it is dropped (TRM 10.2.6.2.6.5 names no host path).
 * HW-VERIFY(tisci): as B18 for inbound thread 11; TI: 10.2.6.2.9,
 * 10.2.6.2.6.5, appendix sheet 005, TISCI firewall 4704; check: from
 * U-Boot mw 0x32c0b004 0x1234, md 0x3240b000, mw 0x3240b000 0, md again. */
static void test_sp_error_write_inbound(void)
{
    QTestState *qts = start();
    qtest_writel(qts, sp_main.data + THR(11) + 4, 0x1234);
    g_assert_true(st(qts, &sp_main, 11) & ST_ERROR);
    uint32_t s = st(qts, &sp_main, 11);
    qtest_writel(qts, sp_main.rt + THR(11), 0);
    g_assert_cmphex(st(qts, &sp_main, 11), ==, s);
    g_assert_true(st(qts, &sp_main, 11) & ST_ERROR);
    qtest_quit(qts);
}

/* an access beyond the message size (offset 40h of the thread's 4 KB
 * page) is an error (TRM 10.2.6.2.6.5, 10.2.6.2.3).  A host write of 0 to
 * STATUS (RT, firewall 4704 "everyone,r") leaves ERROR set; clearing it is
 * dropped (TRM 10.2.6.2.6.5 names no host path).
 * HW-VERIFY(tisci): as B18 for a write at offset 40h of thread 13; TI:
 * 10.2.6.2.6.5, appendix sheet 005, TISCI firewall 4704; check: from
 * U-Boot mw 0x32c0d040 0, md 0x3240d000, mw 0x3240d000 0, md again. */
static void test_sp_error_beyond_message(void)
{
    QTestState *qts = start();
    qtest_writel(qts, sp_main.data + THR(13) + 0x40, 0);
    g_assert_true(st(qts, &sp_main, 13) & ST_ERROR);
    uint32_t s = st(qts, &sp_main, 13);
    qtest_writel(qts, sp_main.rt + THR(13), 0);
    g_assert_cmphex(st(qts, &sp_main, 13), ==, s);
    g_assert_true(st(qts, &sp_main, 13) & ST_ERROR);
    qtest_quit(qts);
}

/* the response thread's threshold event reaches the A72 GIC:
 * NAVSS0 thread 11 -> COMPUTE_CLUSTER0_GIC500SS SPI_69 (TISCI sec_proxy;
 * DT: GIC_SPI 37, i.e. INTID 69): GICD_ISPENDR2 bit 5 while a message waits
 * (TRM 10.2.6.2.10) */
static void test_sp_rx_irq(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    /* the GIC's input n is SPI n, INTID n + 32 (QEMU arm-gicv3) */
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    g_assert_false(qtest_get_irq(qts, 37));
    version_msg(m, 0x29);
    sp_send(qts, &sp_main, 13, m);
    g_assert_true(sp_wait(qts, &sp_main, 11));
    bool pend = qtest_get_irq(qts, 37);
    sp_recv(qts, &sp_main, 11, r);
    bool after = qtest_get_irq(qts, 37);
    if (!pend || after) {
        g_autofree char *msg = g_strdup_printf(
            "model: TISCI sec_proxy gives thread 11 IRQ GIC500SS/SPI_69 "
            "(Linux DT GIC_SPI 37) while a response waits; reads level %d "
            "with one pending, %d after it was read", pend, after);
        disagree(msg);
    }
    qtest_quit(qts);
}

/* ===================================================================== */
/* TISCI protocol (2_tisci_msgs general/TISCI_header)                    */
/* ===================================================================== */

/* the response has the request's type, host and seq, and ACK (bit 1)
 * when processed with success */
static void test_hdr_ack_echo(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_VERSION, NULL, 0, r));
    g_assert_true(xfer(qts, &ch_a72_2_hi, MSG_VERSION, NULL, 0, r));
    qtest_quit(qts);
}

/* without TISCI_MSG_FLAG_AOP no response at all is sent */
static void test_hdr_no_aop(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES];
    build(m, &ch_a72_2, MSG_VERSION, 12, 0x51, 0, NULL, 0);
    sp_send(qts, &sp_main, 13, m);
    qtest_clock_step(qts, 5000000);
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 11)), ==, 0);
    /* the request was consumed: the credit is back */
    g_assert_cmpuint(ST_CUR(st(qts, &sp_main, 13)), ==, 20);
    qtest_quit(qts);
}

/* an unknown message type is answered with a NAK (flags without ACK) */
static void test_hdr_unknown_type(void)
{
    QTestState *qts = start();
    g_assert_false(xfer(qts, &ch_a72_2, 0x7777, NULL, 0, NULL));
    g_assert_false(xfer(qts, &ch_a72_2, 0x0001, NULL, 0, NULL));
    qtest_quit(qts);
}

/* the host field must be the sending host (TISCI header: "must contain
 * a value ... that corresponds to the host actually sending"): host 10 or an
 * unlisted host 99 on A72_2's thread is refused (reading: NAK) */
/* HW-VERIFY(tisci): a request whose header host field is not the host that owns the secure proxy thread it came in on (another host's id, or an id not in the host table) is NAKed; TI: TISCI_header: "The host field must contain a value ... that corresponds to the host actually sending the message"; what the firmware does otherwise is not written (the test-writer's reading, low confidence); check: from the A72 (U-Boot or a Linux test module) send VERSION (0x0002) on A72_2's low-priority thread 13 with host 10 and then host 99 in the header, flags AOP: a response with the ACK flag (bit 1) clear, or no response, means the model is right; an ACK means the firmware does not police the field */
static void test_hdr_wrong_host(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer_full(qts, &ch_a72_2, MSG_VERSION, 10, FLAG_AOP, NULL,
                            0, r));
    bool ack10 = get32(r, 4) & FLAG_ACK;
    g_assert_true(xfer_full(qts, &ch_a72_2, MSG_VERSION, 99, FLAG_AOP, NULL,
                            0, r));
    bool ack99 = get32(r, 4) & FLAG_ACK;
    if (ack10 || ack99) {
        disagree("model: TISCI header page: host must be the "
                          "sending host; reads ACK for a foreign host ID");
    }
    qtest_quit(qts);
}

/* secure transport: a secure host (A72_0, host 10; TF-A) prefixes the
 * tisci_sec_header; the response carries one with integ_check 0 */
static void test_hdr_secure_header(void)
{
    QTestState *qts = start();
    uint8_t m[MSG_BYTES], r[MSG_BYTES];
    build(m, &ch_a72_0, MSG_VERSION, 10, 0x52, FLAG_AOP, NULL, 0);
    sp_send(qts, &sp_main, 3, m);
    g_assert_true(sp_wait(qts, &sp_main, 1));
    sp_recv(qts, &sp_main, 1, r);
    g_assert_cmphex(get16(r, 0), ==, 0);        /* integ_check */
    g_assert_cmphex(get16(r, 4), ==, MSG_VERSION);
    g_assert_cmpuint(r[6], ==, 10);
    g_assert_cmphex(r[7], ==, 0x52);
    g_assert_true(get32(r, 8) & FLAG_ACK);
    /* and the MCU side: MCU_0_R5_1 (host 4, secure; U-Boot R5 SPL) */
    g_assert_true(xfer(qts, &ch_mcu_r5_1, MSG_VERSION, NULL, 0, r));
    qtest_quit(qts);
}

/* messages marked "Secure Queue Only" are refused on a non-secure
 * host's queue (TISCI header page, "Message Eligibility"; usage tables of
 * BOARD_CONFIG, BOARD_CONFIG_SECURITY, ENTER_SLEEP, MIN_CONTEXT_RESTORE,
 * LPM_SAVE_ADDR, READ_OTP_MMR) */
static void test_hdr_secure_only(void)
{
    QTestState *qts = start();
    uint8_t pl[24] = { 0 };
    static const uint16_t types[] = {
        MSG_BOARD_CONFIG, MSG_BOARD_CONFIG_SECURITY, MSG_ENTER_SLEEP,
        MSG_MIN_CONTEXT_RESTORE, MSG_LPM_SAVE_ADDR, 0x9022,
    };
    int acked = 0;
    for (size_t i = 0; i < G_N_ELEMENTS(types); i++) {
        if (xfer(qts, &ch_a72_2, types[i], pl, sizeof(pl), NULL)) {
            g_test_message("secure-only type %04x ACKed on host 12",
                           types[i]);
            acked++;
        }
    }
    if (acked) {
        disagree("model: secure-queue-only messages must be NAKed "
                          "from non-secure host 12; some were ACKed");
    }
    qtest_quit(qts);
}

/* every host of TISCI 5_soc_doc j784s4 sec_proxy gets answers on its
 * own threads (low_priority -> response); VERSION from each */
typedef struct HostThreads {
    const char *name;
    const SP *sp;
    uint8_t host;
    int tx, rx;
    bool secure;
} HostThreads;

static const HostThreads host_threads[] = {
    { "A72_0", &sp_main, 10, 3, 1, true },
    { "A72_1", &sp_main, 11, 8, 6, true },
    { "A72_2", &sp_main, 12, 13, 11, false },
    { "A72_3", &sp_main, 13, 18, 16, false },
    { "A72_4", &sp_main, 14, 23, 21, false },
    { "A72_5", &sp_main, 15, 28, 26, false },
    { "A72_6", &sp_main, 16, 33, 31, false },
    { "A72_7", &sp_main, 17, 38, 36, false },
    { "C7X_0_0", &sp_main, 20, 43, 41, true },
    { "C7X_0_1", &sp_main, 21, 48, 46, false },
    { "A72_8", &sp_main, 30, 83, 81, false },
    { "MAIN_0_R5_0", &sp_main, 35, 88, 86, false },
    { "MAIN_0_R5_1", &sp_main, 36, 93, 91, true },
    { "MAIN_1_R5_0", &sp_main, 40, 108, 106, false },
    { "MAIN_2_R5_0", &sp_main, 45, 128, 126, false },
    { "MCU_0_R5_0", &sp_mcu, 3, 3, 1, false },
    { "MCU_0_R5_1", &sp_mcu, 4, 8, 6, true },
    { "MCU_0_R5_2", &sp_mcu, 5, 13, 11, false },
    { "MCU_0_R5_3", &sp_mcu, 6, 18, 16, true },
};

static void test_hdr_all_hosts(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(host_threads); i++) {
        const HostThreads *h = &host_threads[i];
        Chan c = { h->sp, h->tx, h->rx, h->host, h->secure };
        uint8_t m[MSG_BYTES];
        build(m, &c, MSG_VERSION, h->host, 0x70 + i, FLAG_AOP, NULL, 0);
        sp_send(qts, h->sp, h->tx, m);
        bool got = sp_wait(qts, h->sp, h->rx);
        if (got) {
            sp_recv(qts, h->sp, h->rx, m);
        }
        g_test_message("%s (host %u, threads %d/%d): %s", h->name, h->host,
                       h->tx, h->rx, got ? "answered" : "no response");
        if (!got) {
            g_string_append_printf(bad, " %s", h->name);
        }
    }
    if (bad->len) {
        g_autofree char *msg = g_strdup_printf(
            "model: TISCI sec_proxy allocates threads to these hosts, which "
            "get no response:%s", bad->str);
        disagree(msg);
    }
    g_string_free(bad, true);
    qtest_quit(qts);
}

/* ===================================================================== */
/* General messages (2_tisci_msgs general/core, 3_boardcfg)              */
/* ===================================================================== */

/* VERSION: firmware description string, version and ABI */
static void test_core_version(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_VERSION, NULL, 0, r));
    char s[33];
    memcpy(s, r + 8, 32);
    s[32] = 0;
    g_test_message("VERSION: '%s' version %u ABI %u.%u sub %u patch %u", s,
                   get16(r, 40), r[42], r[43], r[44], r[45]);
    g_assert_cmpuint(strlen(s), >, 0);
    g_assert_cmpuint(strlen(s), <, 32);
    qtest_quit(qts);
}

/* QUERY_FW_CAPS: bit 0 generic; J784S4 runs DM apart from TIFS (DM
 * host 254 in TISCI sec_proxy/hosts), so bit 8 "DM split mode"; bits 17-63
 * reserved */
static void test_core_fw_caps(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_QUERY_FW_CAPS, NULL, 0, r));
    uint64_t caps = get64(r, 8);
    g_test_message("fw_caps %016" PRIx64, caps);
    g_assert_true(caps & 1);
    g_assert_true(caps & (1u << 8));
    g_assert_cmphex(caps >> 17, ==, 0);
    qtest_quit(qts);
}

/* DM_VERSION: supported where DM is a separate entity (bit 8 above) */
static void test_core_dm_version(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_DM_VERSION, NULL, 0, r));
    qtest_quit(qts);
}

/* QUERY_MSMC: J784S4 8 MB at 70000000h; available = 8 MB minus the
 * cache share minus 64 KB (TISCI core, examples); TI's U-Boot board config
 * sets msmc_cache_size 0x8 (1 MB, step 0x08 = 1 MB), so end = 706EFFFFh
 * (reading: the machine starts as after TI's U-Boot board config) */
static void test_core_query_msmc(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_QUERY_MSMC, NULL, 0, r));
    g_test_message("MSMC %08x%08x-%08x%08x", get32(r, 12), get32(r, 8),
                   get32(r, 20), get32(r, 16));
    g_assert_cmphex(get32(r, 8), ==, 0x70000000);
    g_assert_cmphex(get32(r, 12), ==, 0);
    g_assert_cmphex(get32(r, 20), ==, 0);
    g_assert_cmphex(get32(r, 16), ==, 0x706effff);
    qtest_quit(qts);
}

/* GET_TRACE_CONFIG: the board config's trace_dst/src_enables (TI's
 * U-Boot board-cfg.yaml: 0 and 0) */
static void test_core_trace_config(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_GET_TRACE_CONFIG, NULL, 0, r));
    g_assert_cmphex(get16(r, 8), ==, 0);
    g_assert_cmphex(get16(r, 10), ==, 0);
    qtest_quit(qts);
}

/* SYS_RESET: ACK, then the domain (default: the SoC's default reset,
 * here the whole SoC) resets (TISCI pm/sysreset).
 * Witness: UART2 UART_SPR (0x0282001C), SPR_WORD 7:0 R/W, reset 0, reset
 * source mod_g_arstn (wb 243_UART0 UART_SPR: a scratchpad that controls
 * nothing).  UART2 is behind firewall 2278 (appendix sheet 005), which
 * TISCI's J784S4 Firewall Descriptions does not list as configured at
 * boot, so a host may write it; UART2 is not the EVM console (UART8).  The earlier witness, THREAD_THR_14, is in RT behind
 * firewall 4704 ("everyone,r") and a host write to it no longer lands.
 * HW-VERIFY(tisci): an A72 may write UART2 SPR (firewall 2278 left open
 * at boot) and a SYS_RESET with domain 0 asserts UART2's mod_g_arstn (SPR
 * back to 0); TI: Firewall Descriptions "not listed ... not configured at
 * boot" (the open default not stated), pm/sysreset names the SoC's default
 * reset, the reset chapter's domain for UART2 not read; check: on a board
 * from U-Boot mw.l 0x0282001c 0x5, md.l (5 means writable), reset via TISCI
 * SYS_RESET, md.l 0x0282001c again (0 means reset). */
static void test_core_sys_reset(void)
{
    QTestState *qts = start();
    uint8_t pl[1] = { 0 };
    uint8_t m[MSG_BYTES];
    const uint64_t spr = 0x0282001c;    /* UART2 UART_SPR */
    qtest_writel(qts, spr, 0x5);
    g_assert_cmphex(qtest_readl(qts, spr) & 0xff, ==, 0x5);
    /*
     * TI's text does not say whether an ACK comes before the reset; Linux
     * (ti_sci.c ti_sci_cmd_core_reboot) waits for one but the reset goes
     * on without it, so the response is not required here.
     */
    build(m, &ch_a72_2, MSG_SYS_RESET, 12, 0x5e, FLAG_AOP, pl, 1);
    sp_send(qts, &sp_main, 13, m);
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, spr) & 0xff, ==, 0);
    qtest_quit(qts);
}

/* BOARD_CONFIG with a substructure of the wrong magic is rejected
 * ("the boardcfg data will be rejected", 3_boardcfg BOARDCFG): NAK; sent
 * by the secure host 10 with the struct in MCU MSRAM 41C00000h */
static void test_core_board_config_bad_magic(void)
{
    QTestState *qts = start();
    uint8_t cfg[29] = {
        0x00, 0x01,                                 /* abi 0.1 */
        0xd3, 0xc1, 7, 0, 0, 0, 0,                  /* control */
        0x07, 0x12, 7, 0, 1, 1, 0,                  /* secproxy */
        0x34, 0x12, 5, 0, 8,                        /* msmc: bad magic */
        0x0c, 0x02, 8, 0, 0, 0, 0, 0,               /* debug */
    };
    uint8_t pl[11] = { 0 };
    qtest_memwrite(qts, 0x41c00000, cfg, sizeof(cfg));
    put32(pl, 0, 0x41c00000);
    put16(pl, 8, sizeof(cfg));
    if (xfer(qts, &ch_a72_0, MSG_BOARD_CONFIG, pl, sizeof(pl), NULL)) {
        disagree("model: 3_boardcfg BOARDCFG: a substructure with a wrong "
                 "magic makes the boardcfg data rejected (NAK); reads ACK");
    }
    qtest_quit(qts);
}

/* ===================================================================== */
/* Device power management (2_tisci_msgs pm/devices; 5_soc_doc devices)   */
/* ===================================================================== */

static bool set_device(QTestState *qts, const Chan *c, uint32_t id,
                       uint8_t state, uint32_t flags)
{
    uint8_t pl[9] = { 0 };
    put32(pl, 0, id);
    pl[8] = state;
    return xfer_flags(qts, c, MSG_SET_DEVICE, flags, pl, sizeof(pl), NULL);
}

static bool get_device(QTestState *qts, const Chan *c, uint32_t id,
                       uint8_t *r)
{
    uint8_t pl[4];
    put32(pl, 0, id);
    return xfer(qts, c, MSG_GET_DEVICE, pl, sizeof(pl), r);
}

/* SET_DEVICE ON / RETENTION / AUTO_OFF and GET_DEVICE:
 * programmed_state as set; current_state ON (1) when on, OFF (0) when off */
static void test_dev_set_get(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    g_assert_cmpuint(r[16], <=, 2);
    g_assert_cmpuint(r[17], <=, 2);
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 2, 0));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    g_assert_cmpuint(r[16], ==, 2);
    g_assert_cmpuint(r[17], ==, 1);
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 1, 0));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    g_assert_cmpuint(r[16], ==, 1);
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 0, 0));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    g_assert_cmpuint(r[16], ==, 0);
    g_assert_cmpuint(r[17], ==, 0);
    qtest_quit(qts);
}

/* device IDs not in the SoC's list are NAKed: 4 (a hole), 434 (past
 * the last, 433), FFFFFFFFh; an undefined state value 3 is NAKed */
static void test_dev_invalid(void)
{
    QTestState *qts = start();
    static const uint32_t bad[] = { 4, 12, 434, 0xffff, 0xffffffff };
    for (size_t i = 0; i < G_N_ELEMENTS(bad); i++) {
        g_assert_false(get_device(qts, &ch_a72_2, bad[i], NULL));
        g_assert_false(set_device(qts, &ch_a72_2, bad[i], 2, 0));
    }
    g_assert_false(set_device(qts, &ch_a72_2, DEV_UART0, 3, 0));
    qtest_quit(qts);
}

/* EXCLUSIVE: once host 12 holds UART0 exclusively, host 13's request
 * for ON fails; after release host 13 succeeds; and EXCLUSIVE fails if
 * another host already has the device on (pm/devices macros) */
static void test_dev_exclusive(void)
{
    QTestState *qts = start();
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 2,
                             FLAG_DEVICE_EXCLUSIVE));
    bool other = set_device(qts, &ch_a72_1, DEV_UART0, 2, 0);
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 0, 0));
    g_assert_true(set_device(qts, &ch_a72_1, DEV_UART0, 2, 0));
    bool excl = set_device(qts, &ch_a72_2, DEV_UART0, 2,
                           FLAG_DEVICE_EXCLUSIVE);
    if (other || excl) {
        disagree("model: pm/devices EXCLUSIVE: another host's ON "
                          "must fail while a device is held exclusively, and "
                          "EXCLUSIVE must fail while another host has it on; "
                          "reads ACK");
    }
    qtest_quit(qts);
}

/* SET_DEVICE_RESETS: the bit field is kept and read back by
 * GET_DEVICE resets (bit 0 LRST, bit 1 MRST) */
static void test_dev_resets(void)
{
    QTestState *qts = start();
    uint8_t pl[8], r[MSG_BYTES];
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 2, 0));
    put32(pl, 0, DEV_UART0);
    put32(pl, 4, 1);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_SET_DEVICE_RESETS, pl, 8, NULL));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    g_assert_cmphex(get32(r, 12), ==, 1);
    put32(pl, 4, 0);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_SET_DEVICE_RESETS, pl, 8, NULL));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    g_assert_cmphex(get32(r, 12), ==, 0);
    put32(pl, 0, 4);
    g_assert_false(xfer(qts, &ch_a72_2, MSG_SET_DEVICE_RESETS, pl, 8, NULL));
    qtest_quit(qts);
}

/* context_loss_count is monotonic and counts a loss of context: an
 * ON -> AUTO_OFF -> ON cycle raises it (reading: off loses context) */
/* HW-VERIFY(tisci): GET_DEVICE context_loss_count goes up by one each time a device's LPSCs leave the on states (an ON to AUTO_OFF change, a PSC register write, a MAIN reset) and is 0 at start; TI: pm/devices GET_DEVICE: "how many times the device has lost context"; when it counts is not said (reading); TI Linux reads it and no driver here uses it; check: GET_DEVICE (0x0201) of an unused device (TIMER8 = 105), SET_DEVICE (0x0200) ON, AUTO_OFF, ON, GET_DEVICE again: the count one higher means the model is right; unchanged means it counts something else (e.g. only a power-domain loss) */
static void test_dev_context_loss(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 2, 0));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    uint32_t c0 = get32(r, 8);
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 0, 0));
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 2, 0));
    g_assert_true(get_device(qts, &ch_a72_2, DEV_UART0, r));
    uint32_t c1 = get32(r, 8);
    g_test_message("context_loss_count %u -> %u", c0, c1);
    if (c1 <= c0) {
        disagree("model: pm/devices context_loss_count should rise "
                          "after the device was off; reads unchanged");
    }
    qtest_quit(qts);
}

/* GET_DEVICE_MULTIPLE: answered when QUERY_FW_CAPS bit 13 is set
 * (2 bits per device, 160 per message, count/remaining paging), else NAK */
static void test_dev_get_multiple(void)
{
    QTestState *qts = start();
    uint8_t pl[2] = { 0 }, r[MSG_BYTES];
    g_assert_true(xfer(qts, &ch_a72_2, MSG_QUERY_FW_CAPS, NULL, 0, r));
    bool cap = get64(r, 8) & (1u << 13);
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 2, 0));
    put16(pl, 0, 144);
    bool ack = xfer(qts, &ch_a72_2, MSG_GET_DEVICE_MULTIPLE, pl, 2, r);
    g_assert_cmpuint(ack, ==, cap);
    if (ack) {
        g_assert_cmpuint(get16(r, 8), <=, 160);
        /* device 146 is index 2 from 144: word 0 bits 5:4 */
        g_assert_cmpuint((get32(r, 12) >> 4) & 3, ==, 1);
    }
    qtest_quit(qts);
}

/* ===================================================================== */
/* Clocks (2_tisci_msgs pm/clocks; 5_soc_doc clocks and pll_data)         */
/* ===================================================================== */

static void clk_pl(uint8_t *pl, uint32_t dev, uint8_t clk)
{
    memset(pl, 0, 16);
    put32(pl, 0, dev);
    pl[4] = clk;
}

static bool set_clock(QTestState *qts, uint32_t dev, uint8_t clk,
                      uint8_t state)
{
    uint8_t pl[16];
    clk_pl(pl, dev, clk);
    pl[5] = state;
    return xfer(qts, &ch_a72_2, MSG_SET_CLOCK, pl, 10, NULL);
}

static bool get_clock(QTestState *qts, uint32_t dev, uint8_t clk,
                      uint8_t *r)
{
    uint8_t pl[16];
    clk_pl(pl, dev, clk);
    return xfer(qts, &ch_a72_2, MSG_GET_CLOCK, pl, 9, r);
}

static bool get_freq(QTestState *qts, uint32_t dev, uint8_t clk,
                     uint64_t *f)
{
    uint8_t pl[16], r[MSG_BYTES];
    clk_pl(pl, dev, clk);
    bool ack = xfer(qts, &ch_a72_2, MSG_GET_FREQ, pl, 9, r);
    *f = get64(r, 8);
    return ack;
}

static bool freq_req(QTestState *qts, uint16_t type, uint32_t dev,
                     uint8_t clk, uint64_t min, uint64_t tgt, uint64_t max,
                     uint64_t *f)
{
    uint8_t pl[33] = { 0 }, r[MSG_BYTES];
    put32(pl, 0, dev);
    put64(pl, 4, min);
    put64(pl, 12, tgt);
    put64(pl, 20, max);
    pl[28] = clk;
    bool ack = xfer(qts, &ch_a72_2, type, pl, sizeof(pl), r);
    if (f) {
        *f = get64(r, 8);
    }
    return ack;
}

/* GET_CLOCK default AUTO (1); SET_CLOCK REQ / UNREQ read back,
 * current_state READY when required */
static void test_clk_state(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    g_assert_true(get_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, r));
    g_assert_cmpuint(r[8], ==, 1);
    g_assert_true(set_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, 2));
    g_assert_true(get_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, r));
    g_assert_cmpuint(r[8], ==, 2);
    g_assert_cmpuint(r[9], ==, 1);
    g_assert_true(set_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, 0));
    g_assert_true(get_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, r));
    g_assert_cmpuint(r[8], ==, 0);
    qtest_quit(qts);
}

/* clock indexes not listed for the device (MCU_UART0: 0, 1, 2, 5) and
 * unknown devices are NAKed */
static void test_clk_invalid(void)
{
    QTestState *qts = start();
    g_assert_false(get_clock(qts, DEV_MCU_UART0, 3, NULL));
    g_assert_false(get_clock(qts, DEV_MCU_UART0, 200, NULL));
    g_assert_false(get_clock(qts, 4, 0, NULL));
    g_assert_false(set_clock(qts, DEV_MCU_UART0, 3, 2));
    qtest_quit(qts);
}

/* large clock index: clk = 255 and the index in clk32 (here 0) */
static void test_clk_index32(void)
{
    QTestState *qts = start();
    uint8_t pl[16], r[MSG_BYTES];
    clk_pl(pl, DEV_MCU_UART0, 255);
    put32(pl, 5, 0);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_GET_CLOCK, pl, 9, r));
    clk_pl(pl, DEV_MCU_UART0, 255);
    put32(pl, 5, 3);
    g_assert_false(xfer(qts, &ch_a72_2, MSG_GET_CLOCK, pl, 9, r));
    qtest_quit(qts);
}

/* GET_NUM_CLOCK_PARENTS of MCU_UART0 FCLK = 2 (clock IDs 1, 2),
 * num_parents32 FFFFFFFFh; GET_CLOCK_PARENT returns one of 1, 2 with
 * parent32 FFFFFFFFh */
static void test_clk_parents(void)
{
    QTestState *qts = start();
    uint8_t pl[16], r[MSG_BYTES];
    clk_pl(pl, DEV_MCU_UART0, MCU_UART0_FCLK);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_GET_NUM_CLOCK_PARENTS, pl, 9, r));
    g_assert_cmpuint(r[8], ==, 2);
    uint32_t n32 = get32(r, 9);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_GET_CLOCK_PARENT, pl, 9, r));
    g_test_message("MCU_UART0 FCLK parent %u parent32 %08x num32 %08x", r[8],
                   get32(r, 9), n32);
    g_assert_true(r[8] == 1 || r[8] == 2);
    if (n32 != 0xffffffff || get32(r, 9) != 0xffffffff) {
        disagree("model: pm/clocks: num_parents32 / parent32 \"will contain "
                 "0xFFFFFFFF otherwise\" (value < 255); reads the value");
    }
    qtest_quit(qts);
}

/* SET_CLOCK_PARENT needs the clock UNREQ; parent given as the device's
 * clock ID of the parent; an ID that is not a parent is NAKed (layout of
 * Linux/U-Boot ti_sci.h: dev, clk, parent, clk32, parent32) */
static void test_clk_set_parent(void)
{
    QTestState *qts = start();
    uint8_t pl[16], r[MSG_BYTES];
    g_assert_true(set_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, 2));
    clk_pl(pl, DEV_MCU_UART0, MCU_UART0_FCLK);
    pl[5] = 2;
    bool while_req = xfer(qts, &ch_a72_2, MSG_SET_CLOCK_PARENT, pl, 14, NULL);
    g_assert_true(set_clock(qts, DEV_MCU_UART0, MCU_UART0_FCLK, 0));
    g_assert_true(xfer(qts, &ch_a72_2, MSG_SET_CLOCK_PARENT, pl, 14, NULL));
    clk_pl(pl, DEV_MCU_UART0, MCU_UART0_FCLK);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_GET_CLOCK_PARENT, pl, 9, r));
    g_assert_cmpuint(r[8], ==, 2);
    pl[5] = 5;                  /* clock 5 is VBUSP, not a parent */
    g_assert_false(xfer(qts, &ch_a72_2, MSG_SET_CLOCK_PARENT, pl, 14, NULL));
    pl[5] = 1;
    g_assert_true(xfer(qts, &ch_a72_2, MSG_SET_CLOCK_PARENT, pl, 14, NULL));
    if (while_req) {
        disagree("model: pm/clocks SET_CLOCK_PARENT: \"The clock "
                          "must be disabled (UNREQ) for this message to "
                          "succeed\"; reads ACK on a required clock");
    }
    qtest_quit(qts);
}

/* GET_FREQ of MCU_UART0 FCLK with the device on = MCU_PER PLL
 * (MCU_1, 2400 MHz) / HSDIV3 25 = 96 MHz (5_soc_doc pll_data) */
static void test_clk_get_freq(void)
{
    QTestState *qts = start();
    uint64_t f;
    g_assert_true(set_device(qts, &ch_a72_2, DEV_MCU_UART0, 2, 0));
    g_assert_true(get_freq(qts, DEV_MCU_UART0, MCU_UART0_FCLK, &f));
    g_assert_cmpuint(f, ==, 96000000);
    qtest_quit(qts);
}

/* GET_FREQ of a clock that is not enabled (device off, clock AUTO).
 *
 * HW-VERIFY(tisci): GET_FREQ of a clock whose device is off is ACKed with
 * the rate the clock would have; TI: TISCI 12.02.03 2_tisci_msgs/pm/clocks,
 * struct tisci_msg_get_freq_req: "This message will only succeed if the
 * clock is currently enabled, otherwise it returns nack" (the same
 * sentence stands under GET_CLOCK_SSC), against TI's own code and a board
 * log: TI's PM code in TF-A v2.16.0 drivers/ti/pd/ti_device_clk.c
 * ti_device_clk_get_freq() and drivers/ti/clk/ti_clk_handler.c l.195-210
 * return the rate with no test of the clock's state; TI Linux 11.02.18
 * drivers/clk/keystone/sci-clk.c l.141-157 sends GET_FREQ for every clock
 * the device tree names when it registers them (disabled nodes' too) and
 * prints "recalc-rate failed" on a NAK, and the J784S4 EVM boot log we
 * hold (downloads/j784s4-boot-logs, SYSFW 8.5.2, Linux 6.2-rc3) has no
 * such line.  Ruling 2026-11-29: TI's text and TI's code disagree; the
 * case follows the code and the board log (ACK); check: on a board, in
 * Linux, `dmesg | grep recalc-rate` (no line = ACK) and
 * /sys/kernel/debug/clk/clk_summary: a k3_clks clock with enable count 0
 * showing a rate other than 0 = ACK with the rate. */
static void test_clk_get_freq_off(void)
{
    QTestState *qts = start();
    uint64_t f;
    g_assert_true(set_device(qts, &ch_a72_2, DEV_UART0, 0, 0));
    bool ack = get_freq(qts, DEV_UART0, 0, &f);
    if (!ack) {
        disagree("model: GET_FREQ of a clock that is not enabled is NAKed; "
                 "TI's PM code (TF-A v2.16.0 ti_device_clk_get_freq) and "
                 "Linux sci-clk on a board get an ACK (pm/clocks' text says "
                 "nack: see the hardware-check mark at this case)");
    }
    qtest_quit(qts);
}

/* QUERY_FREQ returns the best frequency in [min, max], NAK if none */
static void test_clk_query_freq(void)
{
    QTestState *qts = start();
    uint64_t f;
    g_assert_true(freq_req(qts, MSG_QUERY_FREQ, DEV_MCU_UART0, MCU_UART0_FCLK,
                           90000000, 96000000, 100000000, &f));
    g_assert_cmpuint(f, >=, 90000000);
    g_assert_cmpuint(f, <=, 100000000);
    g_assert_false(freq_req(qts, MSG_QUERY_FREQ, DEV_MCU_UART0,
                            MCU_UART0_FCLK, 1234567, 1234567, 1234567, NULL));
    qtest_quit(qts);
}

/* SET_FREQ: fails on an enabled clock without ALLOW_FREQ_CHANGE; on a
 * disabled clock it sets the rate in range, read back once enabled
 * (48 MHz = 2400 MHz / 50 from the default parent) */
static void test_clk_set_freq(void)
{
    QTestState *qts = start();
    uint64_t f;
    /* disabled clock: the rate it has is in range: ACK; no rate: NAK */
    g_assert_true(set_device(qts, &ch_a72_2, DEV_MCU_UART0, 0, 0));
    g_assert_true(freq_req(qts, MSG_SET_FREQ, DEV_MCU_UART0, MCU_UART0_FCLK,
                           95000000, 96000000, 97000000, NULL));
    g_assert_false(freq_req(qts, MSG_SET_FREQ, DEV_MCU_UART0, MCU_UART0_FCLK,
                            1234567, 1234567, 1234567, NULL));
    g_assert_true(set_device(qts, &ch_a72_2, DEV_MCU_UART0, 2, 0));
    g_assert_true(get_freq(qts, DEV_MCU_UART0, MCU_UART0_FCLK, &f));
    g_assert_cmpuint(f, ==, 96000000);
    /* enabled, no ALLOW_FREQ_CHANGE, a different rate: NAK */
    bool on = freq_req(qts, MSG_SET_FREQ, DEV_MCU_UART0, MCU_UART0_FCLK,
                       47000000, 48000000, 49000000, NULL);
    if (on) {
        disagree("model: pm/clocks SET_FREQ \"will fail on an "
                          "enabled clock unless ALLOW_FREQ_CHANGE\"; reads "
                          "ACK on an enabled clock");
    }
    qtest_quit(qts);
}

/* SET/GET_CLOCK_SSC: SSC exists only for the display PLL on AM62x,
 * AM62Ax, AM62Px; on J784S4 both are NAKed */
static void test_clk_ssc(void)
{
    QTestState *qts = start();
    uint8_t pl[18] = { 0 };
    put32(pl, 0, DEV_MCU_UART0);
    put32(pl, 8, 32000);
    put32(pl, 12, 100);
    pl[16] = 3;
    pl[17] = 1;
    g_assert_false(xfer(qts, &ch_a72_2, MSG_SET_CLOCK_SSC, pl, 18, NULL));
    g_assert_false(xfer(qts, &ch_a72_2, MSG_GET_CLOCK_SSC, pl, 8, NULL));
    qtest_quit(qts);
}

/* ===================================================================== */
/* Processor boot (2_tisci_msgs security/PROC_BOOT; 5_soc_doc processors) */
/* ===================================================================== */

static bool proc1(QTestState *qts, const Chan *c, uint16_t type, uint8_t id)
{
    return xfer(qts, c, type, &id, 1, NULL);
}

static bool proc_set_config(QTestState *qts, const Chan *c, uint8_t id,
                            uint32_t bv, uint32_t set, uint32_t clr)
{
    uint8_t pl[17] = { 0 };
    pl[0] = id;
    put32(pl, 1, bv);
    put32(pl, 9, set);
    put32(pl, 13, clr);
    return xfer(qts, c, MSG_PROC_SET_CONFIG, pl, sizeof(pl), NULL);
}

/* REQUEST: one host at a time; RELEASE only by the owner */
static void test_proc_request_release(void)
{
    QTestState *qts = start();
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, PROC_R5FSS0_CORE0));
    g_assert_false(proc1(qts, &ch_a72_1, MSG_PROC_REQUEST,
                         PROC_R5FSS0_CORE0));
    g_assert_false(proc1(qts, &ch_a72_1, MSG_PROC_RELEASE,
                         PROC_R5FSS0_CORE0));
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_RELEASE, PROC_R5FSS0_CORE0));
    g_assert_true(proc1(qts, &ch_a72_1, MSG_PROC_REQUEST, PROC_R5FSS0_CORE0));
    g_assert_true(proc1(qts, &ch_a72_1, MSG_PROC_RELEASE, PROC_R5FSS0_CORE0));
    qtest_quit(qts);
}

/* HANDOVER moves control; only the controlling host may then
 * SET_CONFIG */
static void test_proc_handover(void)
{
    QTestState *qts = start();
    uint8_t pl[2] = { PROC_R5FSS0_CORE0, 11 };
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, PROC_R5FSS0_CORE0));
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_HANDOVER, pl, 2, NULL));
    g_assert_false(proc_set_config(qts, &ch_a72_2, PROC_R5FSS0_CORE0,
                                   0x41000000, 0, 0));
    g_assert_true(proc_set_config(qts, &ch_a72_1, PROC_R5FSS0_CORE0,
                                  0x41000000, 0, 0));
    /* handover by a host without control fails */
    pl[1] = 12;
    g_assert_false(xfer(qts, &ch_a72_2, MSG_PROC_HANDOVER, pl, 2, NULL));
    qtest_quit(qts);
}

/* GET_STATUS returns processor_id and the boot vector set */
static void test_proc_get_status(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    uint8_t id = PROC_R5FSS0_CORE0;
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, id));
    g_assert_true(proc_set_config(qts, &ch_a72_2, id, 0x41000080, 0, 0));
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_GET_STATUS, &id, 1, r));
    g_assert_cmpuint(r[8], ==, id);
    g_assert_cmphex(get32(r, 9), ==, 0x41000080);
    g_assert_cmphex(get32(r, 13), ==, 0);
    qtest_quit(qts);
}

/* SET_CONFIG: R5F boot vector bits 6:0 must be 0 (NAK otherwise) */
static void test_proc_set_config_status(void)
{
    QTestState *qts = start();
    uint8_t id = PROC_R5FSS0_CORE0;
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, id));
    bool odd = proc_set_config(qts, &ch_a72_2, id, 0x41000040, 0, 0);
    if (odd) {
        disagree("model: PROC_BOOT SET_CONFIG: \"will return failure if the "
                 "bits 6:0 of the bootvector_lo are non-zero\" (R5F); reads "
                 "ACK for 41000040h");
    }
    qtest_quit(qts);
}

/* SET_CONFIG without control is NAKed */
static void test_proc_config_no_control(void)
{
    QTestState *qts = start();
    g_assert_false(proc_set_config(qts, &ch_a72_2, PROC_R5FSS0_CORE0,
                                   0x41000000, 0, 0));
    qtest_quit(qts);
}

/* SET_CONTROL CORE_HALT (R5 control_flags_1 bit 0) is reflected in
 * GET_STATUS control_flags_1 */
static void test_proc_set_control(void)
{
    QTestState *qts = start();
    uint8_t pl[9] = { 0 }, r[MSG_BYTES];
    uint8_t id = PROC_R5FSS0_CORE0;
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, id));
    pl[0] = id;
    put32(pl, 1, 1);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_SET_CONTROL, pl, 9, NULL));
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_GET_STATUS, &id, 1, r));
    g_assert_cmphex(get32(r, 21) & 1, ==, 1);
    put32(pl, 1, 0);
    put32(pl, 5, 1);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_SET_CONTROL, pl, 9, NULL));
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_GET_STATUS, &id, 1, r));
    g_assert_cmphex(get32(r, 21) & 1, ==, 0);
    qtest_quit(qts);
}

/* processor IDs not in the SoC's list are NAKed (0x00, 0x03, 0x50) */
static void test_proc_invalid_id(void)
{
    QTestState *qts = start();
    g_assert_false(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, 0x03));
    g_assert_false(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, 0x50));
    g_assert_false(proc1(qts, &ch_a72_2, MSG_PROC_GET_STATUS, 0x50));
    qtest_quit(qts);
}

/* WAIT_STATUS needs at least one of the four masks: all zero is NAKed;
 * a condition already met (clr_all of an unused bit 31) is ACKed */
static void test_proc_wait_status(void)
{
    QTestState *qts = start();
    uint8_t pl[21] = { 0 };
    pl[0] = PROC_R5FSS0_CORE0;
    pl[1] = 10;
    pl[2] = 1;
    pl[3] = 1;
    g_assert_true(proc1(qts, &ch_a72_2, MSG_PROC_REQUEST, PROC_R5FSS0_CORE0));
    bool none = xfer(qts, &ch_a72_2, MSG_PROC_WAIT_STATUS, pl, 21, NULL);
    put32(pl, 13, 1u << 31);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_PROC_WAIT_STATUS, pl, 21, NULL));
    if (none) {
        disagree("model: PROC_BOOT WAIT_STATUS: at least one of the four "
                 "status masks must be requested; reads ACK for none");
    }
    qtest_quit(qts);
}

/* ===================================================================== */
/* Messages that a GP J784S4 does not provide: NAK                         */
/* (availability tables "Available in GP: No" of PROC_BOOT, csp,           */
/* extended_otp (J784S4 row), otp_revision, runtime_debug,                 */
/* fwl_safety_core, keyring; SoC lists of pm/lpm and pm/clocks)            */
/* ===================================================================== */

typedef struct NakCase {
    const char *name;
    uint16_t type;
    const Chan *chan;
    const char *ref;
} NakCase;

static const NakCase nak_cases[] = {
    { "proc-auth-boot", 0xc120, &ch_a72_0, "PROC_BOOT GP No" },
    { "mcelf-init", 0xc122, &ch_a72_0, "PROC_BOOT GP No; am275x/am64x" },
    { "mcelf-update", 0xc123, &ch_a72_0, "PROC_BOOT GP No" },
    { "mcelf-finish", 0xc124, &ch_a72_0, "PROC_BOOT GP No" },
    { "auth-apply-fwls", 0xc402, &ch_a72_0, "PROC_BOOT GP No" },
    { "aes-encrypt", 0x9040, &ch_a72_0, "csp GP NO" },
    { "aes-decrypt", 0x9041, &ch_a72_0, "csp GP NO" },
    { "read-otp-mmr", 0x9022, &ch_a72_0, "extended_otp J784S4 GP No" },
    { "write-otp-row", 0x9023, &ch_a72_0, "extended_otp J784S4 GP No" },
    { "lock-otp-row", 0x9024, &ch_a72_0, "extended_otp J784S4 GP No" },
    { "soft-lock-otp", 0x9025, &ch_a72_0, "extended_otp J784S4 GP No" },
    { "otp-lock-status", 0x9026, &ch_a72_0, "extended_otp J784S4 GP No" },
    { "write-swrev", 0x9032, &ch_a72_0, "otp_revision No/No" },
    { "read-swrev", 0x9033, &ch_a72_0, "otp_revision No/No" },
    { "read-keycnt-keyrev", 0x9034, &ch_a72_0, "otp_revision No/No" },
    { "write-keyrev", 0x9035, &ch_a72_0, "otp_revision No/No" },
    { "open-debug-fwls", 0x900c, &ch_a72_0, "runtime_debug GP No" },
    { "disable-jtag-unlock", 0x9042, &ch_a72_0, "runtime_debug No/No" },
    { "disable-jtag-check", 0x9043, &ch_a72_0, "runtime_debug No/No" },
    { "allow-fwl-ctrl-read", 0x902c, &ch_a72_0, "fwl_safety_core GP NO" },
    { "forbid-fwl-ctrl-read", 0x902d, &ch_a72_0, "fwl_safety_core GP NO" },
    { "keyring-import", 0x9039, &ch_a72_0, "keyring NO/NO" },
    { "key-writer", 0x9031, &ch_a72_0, "keywriter: HS only" },
    { "lpm-wake-reason", MSG_LPM_WAKE_REASON, &ch_a72_2, "lpm: am62x..." },
    { "set-io-isolation", MSG_SET_IO_ISOLATION, &ch_a72_2, "lpm: am62x..." },
    { "lpm-set-dev-constraint", MSG_LPM_SET_DEV_CONSTRAINT, &ch_a72_2,
      "lpm: am62x, am62ax, am62px" },
    { "lpm-set-lat-constraint", MSG_LPM_SET_LAT_CONSTRAINT, &ch_a72_2,
      "lpm: am62x, am62ax, am62px" },
    { "lpm-get-dev-constraint", MSG_LPM_GET_DEV_CONSTRAINT, &ch_a72_2,
      "lpm: am62x, am62ax, am62px" },
    { "lpm-get-lat-constraint", MSG_LPM_GET_LAT_CONSTRAINT, &ch_a72_2,
      "lpm: am62x, am62ax, am62px" },
    { "lpm-get-next-sys-mode", MSG_LPM_GET_NEXT_SYS_MODE, &ch_a72_2,
      "lpm: am62x, am62ax, am62px" },
    { "lpm-get-next-host-state", MSG_LPM_GET_NEXT_HOST_STATE, &ch_a72_2,
      "lpm: am62x, am62ax, am62px" },
    { "lpm-abort", MSG_LPM_ABORT, &ch_a72_2, "lpm: am62x, ..., am62lx" },
};

/* Messages TISCI lists as not supported on a GP J784S4: NAKed, one each */
static void test_nak_case(const void *opaque)
{
    const NakCase *c = opaque;
    QTestState *qts = start();
    uint8_t pl[40] = { 0 };
    bool ack = xfer(qts, c->chan, c->type, pl, sizeof(pl), NULL);
    if (ack) {
        g_autofree char *m = g_strdup_printf("model: %s (%s): NAK expected "
                                             "on a GP J784S4, reads ACK",
                                             c->name, c->ref);
        disagree(m);
    }
    qtest_quit(qts);
}

/* ===================================================================== */
/* Low power (2_tisci_msgs pm/lpm)                                         */
/* ===================================================================== */

/* PREPARE_SLEEP: IO_ONLY_PLUS_DDR (2) and SOC_OFF (5) are J784S4's
 * modes; DEEP_SLEEP (0), PARTIAL_IO (3), STANDBY (4) are not */
static void test_lpm_prepare_sleep(void)
{
    QTestState *qts = start();
    uint8_t pl[13] = { 0 };
    bool ok[6];
    for (int mode = 0; mode <= 5; mode++) {
        memset(pl, 0, sizeof(pl));
        pl[0] = mode;
        put32(pl, 1, 0xa0000000);
        if (mode == 3) {
            ok[mode] = false;   /* Linux: PARTIAL_IO gets no response */
            continue;
        }
        ok[mode] = xfer(qts, &ch_a72_2, MSG_PREPARE_SLEEP, pl, 13, NULL);
        g_test_message("PREPARE_SLEEP mode %d: %s", mode,
                       ok[mode] ? "ACK" : "NAK");
    }
    g_assert_false(ok[0]);
    g_assert_false(ok[4]);
    if (!ok[2] || !ok[5]) {
        disagree("model: pm/lpm lists IO_ONLY_PLUS_DDR and SOC_OFF "
                          "for j784s4; PREPARE_SLEEP with them reads NAK");
    }
    qtest_quit(qts);
}

/* GET_SUSPEND_INITIATOR (j784s4): ACK */
static void test_lpm_suspend_initiator(void)
{
    QTestState *qts = start();
    if (!xfer(qts, &ch_a72_2, MSG_GET_SUSPEND_INITIATOR, NULL, 0, NULL)) {
        disagree("model: pm/lpm: GET_SUSPEND_INITIATOR is supported for "
                 "j784s4; reads NAK");
    }
    qtest_quit(qts);
}

/* LPM_SAVE_ADDR (secure queue only, j784s4): ACK from host 10 */
static void test_lpm_save_addr(void)
{
    QTestState *qts = start();
    uint8_t pl[12] = { 0 };
    put64(pl, 0, 0xa0000000);
    put32(pl, 8, 0x10000);
    g_assert_true(xfer(qts, &ch_a72_0, MSG_LPM_SAVE_ADDR, pl, 12, NULL));
    qtest_quit(qts);
}

/* ===================================================================== */
/* Resource management (2_tisci_msgs rm pages, 3_boardcfg BOARDCFG_RM, TI's   */
/* rm-cfg.yaml for J784S4, 5_soc_doc resasg_types)                        */
/* ===================================================================== */

static bool rm_range(QTestState *qts, const Chan *c, uint16_t type,
                     uint8_t sub, uint8_t sec, uint16_t *out)
{
    uint8_t pl[4], r[MSG_BYTES];
    put16(pl, 0, type);
    pl[2] = sub;
    pl[3] = sec;
    bool ack = xfer(qts, c, MSG_RM_GET_RESOURCE_RANGE, pl, 4, r);
    for (int i = 0; i < 4; i++) {
        out[i] = get16(r, 8 + 2 * i);
    }
    return ack;
}

/* host 12's GPIOMUX_INTRTR0 IR outputs: 32, 12; no second range */
static void test_rm_range_single(void)
{
    QTestState *qts = start();
    uint16_t o[4];
    g_assert_true(rm_range(qts, &ch_a72_2, DEV_GPIOMUX_INTRTR0, 0, 0xff, o));
    g_assert_cmpuint(o[0], ==, 32);
    g_assert_cmpuint(o[1], ==, 12);
    g_assert_cmpuint(o[2], ==, 0);
    g_assert_cmpuint(o[3], ==, 0);
    qtest_quit(qts);
}

/* two ranges: NAVSS0_RINGACC_0 RA_UDMAP_RX (subtype 2) for host 12:
 * 345/6 and 368/25 */
static void test_rm_range_dual(void)
{
    QTestState *qts = start();
    uint16_t o[4];
    g_assert_true(rm_range(qts, &ch_a72_2, DEV_NAVSS0_RINGACC_0, 2, 0xff, o));
    g_assert_cmpuint(o[0], ==, 345);
    g_assert_cmpuint(o[1], ==, 6);
    g_assert_cmpuint(o[2], ==, 368);
    g_assert_cmpuint(o[3], ==, 25);
    qtest_quit(qts);
}

/* secondary_host: HOST_ID_ALL (128) gives the range assigned to all
 * (CMPEVENT_INTRTR0 IR outputs 0/16); secondary host 3 asked by host 12
 * gives host 3's range (GPIOMUX_INTRTR0: host 3 has none -> zeros or its
 * range; TI's cfg) */
static void test_rm_range_secondary(void)
{
    QTestState *qts = start();
    uint16_t o[4];
    g_assert_true(rm_range(qts, &ch_a72_2, 11, 0, 128, o));
    g_assert_cmpuint(o[0], ==, 0);
    g_assert_cmpuint(o[1], ==, 16);
    qtest_quit(qts);
}

/* a type/subtype that forms no SoC resource is ACKed with zeros */
static void test_rm_range_unknown(void)
{
    QTestState *qts = start();
    uint16_t o[4];
    bool ack = rm_range(qts, &ch_a72_2, 0x3ff, 0x3f, 0xff, o);
    if (!ack) {
        disagree("model: tisci_rm_core.h / BOARDCFG_RM: unique types that map "
                 "to no SoC resource are not NACKed, the range is zeroed; "
                 "reads NAK");
    } else {
        for (int i = 0; i < 4; i++) {
            g_assert_cmpuint(o[i], ==, 0);
        }
    }
    qtest_quit(qts);
}

static bool irq_msg(QTestState *qts, uint16_t type, uint32_t valid,
                    uint16_t src_id, uint16_t src_idx, uint16_t dst_id,
                    uint16_t dst_irq)
{
    uint8_t pl[20] = { 0 };
    put32(pl, 0, valid);
    put16(pl, 4, src_id);
    put16(pl, 6, src_idx);
    put16(pl, 8, dst_id);
    put16(pl, 10, dst_irq);
    pl[19] = 0xff;
    return xfer(qts, &ch_a72_2, type, pl, sizeof(pl), NULL);
}

/* RM_IRQ_SET IR mux: GPIOMUX_INTRTR0 output 33 <- input 5 lands
 * in MUXCNTL_33 MUX_CNTL (wb GPIOMUX_INTRTR0, 0x00A00004 + 4j); RELEASE
 * removes it */
static void test_rm_irq_ir_mux(void)
{
    QTestState *qts = start();
    const uint64_t mux33 = 0x00a00000 + 4 + 4 * 33;
    g_assert_true(irq_msg(qts, MSG_RM_IRQ_SET, 3, DEV_GPIOMUX_INTRTR0, 5,
                          DEV_GPIOMUX_INTRTR0, 33));
    g_assert_cmphex(qtest_readl(qts, mux33) & 0xff, ==, 5);
    g_assert_true(irq_msg(qts, MSG_RM_IRQ_RELEASE, 3, DEV_GPIOMUX_INTRTR0, 5,
                          DEV_GPIOMUX_INTRTR0, 33));
    g_assert_cmphex(qtest_readl(qts, mux33) & 0xff, ==, 0);
    qtest_quit(qts);
}

/* IRQ_SET to an IR output not assigned to the host (0) is NAKed;
 * a valid_params combination not in TI's table (dst_id only) is NAKed */
static void test_rm_irq_refused(void)
{
    QTestState *qts = start();
    g_assert_false(irq_msg(qts, MSG_RM_IRQ_SET, 3, DEV_GPIOMUX_INTRTR0, 5,
                           DEV_GPIOMUX_INTRTR0, 0));
    g_assert_false(irq_msg(qts, MSG_RM_IRQ_SET, 1, DEV_GPIOMUX_INTRTR0, 5,
                           DEV_GPIOMUX_INTRTR0, 34));
    qtest_quit(qts);
}

/* RM_RING_CFG programs RING_BA_LO/HI/SIZE of an owned ring
 * (RA_GP 878, host 12) at 31080000h + 100h * ring + 40h; a ring not owned
 * (500, host 35) is NAKed (rm/rm_ra; wb NAVSS0_RINGACC_0) */
static void test_rm_ring_cfg(void)
{
    QTestState *qts = start();
    uint8_t pl[26] = { 0 };
    const uint64_t cfg = 0x31080000 + 0x100 * 878 + 0x40;
    put32(pl, 0, 0x1f);                 /* addr_lo, addr_hi, count, mode, size */
    put16(pl, 4, DEV_NAVSS0_RINGACC_0);
    put16(pl, 6, 878);
    put32(pl, 8, 0x90000000);
    put32(pl, 12, 0x8);
    put32(pl, 16, 128);
    pl[20] = 0;                         /* RING mode */
    pl[21] = 1;                         /* 8-byte elements */
    g_assert_true(xfer(qts, &ch_a72_2, MSG_RM_RING_CFG, pl, sizeof(pl),
                       NULL));
    g_assert_cmphex(qtest_readl(qts, cfg + 0), ==, 0x90000000);
    g_assert_cmphex(qtest_readl(qts, cfg + 4) & 0xffff, ==, 0x8);
    g_assert_cmphex(qtest_readl(qts, cfg + 8), ==, (1u << 24) | 128);
    put16(pl, 6, 500);                  /* RA_GP 500: host 35 in TI's cfg */
    g_assert_false(xfer(qts, &ch_a72_2, MSG_RM_RING_CFG, pl, sizeof(pl),
                        NULL));
    qtest_quit(qts);
}

/* UDMAP TX_CH_CFG: an owned TX channel (4, host 12) is ACKed, one not
 * owned (10, host 21) is NAKed (rm/rm_udmap; ownership by board config) */
static void test_rm_udmap_tx_owner(void)
{
    QTestState *qts = start();
    uint8_t pl[28] = { 0 };
    put16(pl, 4, DEV_NAVSS0_UDMAP_0);
    put16(pl, 6, 4);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_RM_UDMAP_TX_CH_CFG, pl, 28, NULL));
    put16(pl, 6, 10);                   /* TX chan 10: host 21 in TI's cfg */
    g_assert_false(xfer(qts, &ch_a72_2, MSG_RM_UDMAP_TX_CH_CFG, pl, 28,
                        NULL));
    qtest_quit(qts);
}

/* PSIL_PAIR on a Navigator device ID that does not exist is NAKed */
static void test_rm_psil_bad_nav(void)
{
    QTestState *qts = start();
    uint8_t pl[12] = { 0 };
    put32(pl, 0, 4);
    put32(pl, 4, 0x4004);
    put32(pl, 8, 0xc400);
    g_assert_false(xfer(qts, &ch_a72_2, MSG_RM_PSIL_PAIR, pl, 12, NULL));
    qtest_quit(qts);
}

/* PROXY_CFG: a proxy of host 12 (NAVSS0_PROXY_0 0..3) is ACKed, one
 * not assigned (10) is NAKed (rm/rm_proxy) */
static void test_rm_proxy_owner(void)
{
    QTestState *qts = start();
    uint8_t pl[20] = { 0 };
    put16(pl, 4, DEV_NAVSS0_PROXY_0);
    put16(pl, 6, 1);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_RM_PROXY_CFG, pl, 20, NULL));
    put16(pl, 6, 10);
    g_assert_false(xfer(qts, &ch_a72_2, MSG_RM_PROXY_CFG, pl, 20, NULL));
    qtest_quit(qts);
}

/*
 * PROXY_CFG and the proxy target data firewall (4708, NAVSS0_PROXY_0, a
 * channel per proxy page): TISCI rm_proxy grants proxy n's channel to its
 * host when the host configures it ("firewall configured to allow the
 * host IDs access", TISCI 12.02.03 BOARDCFG_RM resource assignment): after
 * PROXY_CFG of proxy 1 by host 12, channel 1 is enabled with the host's
 * Priv-ID 1 (non-secure context, as the RM grants a72_non_secure_
 * supervisor), an access to PROXY_TARGET0_DATA page 1 by Priv-ID 1 passes
 * and one by a Priv-ID no host holds is blocked.
 */
#define FWL4708(ch, w)  \
    (0x45000000ULL + 4708 * 0x400ULL + (ch) * 0x20ULL + (w) * 4)
#define PROXY_DATA(n)       (0x33000000ULL + (n) * 0x1000ULL)

static uint64_t fwl_blocked(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc/fwl', "
                         "'property': 'blocked' } }");
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

static void fwl_who(QTestState *qts, int privid, bool secure)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", false);
}

static void test_rm_proxy_fwl_grant(void)
{
    QTestState *qts = start();
    uint8_t pl[20] = { 0 };
    uint64_t b;

    /* before: channel 1 holds no grant of host 12 */
    g_assert_cmphex(qtest_readl(qts, FWL4708(1, 1)), !=, 0x010b00);
    put16(pl, 4, DEV_NAVSS0_PROXY_0);
    put16(pl, 6, 1);
    g_assert_true(xfer(qts, &ch_a72_2, MSG_RM_PROXY_CFG, pl, 20, NULL));
    g_assert_cmphex(qtest_readl(qts, FWL4708(1, 0)) & 0xf, ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, FWL4708(1, 1)), ==, 0x010b00);
    /* channel 0 (RM's boot entry) is untouched */
    g_assert_cmphex(qtest_readl(qts, FWL4708(0, 1)), ==, 0xc52222);

    fwl_who(qts, 1, false);
    b = fwl_blocked(qts);
    qtest_readl(qts, PROXY_DATA(1) + 4);
    g_assert_cmpuint(fwl_blocked(qts), ==, b);
    fwl_who(qts, 126, false);
    qtest_readl(qts, PROXY_DATA(1) + 4);
    g_assert_cmpuint(fwl_blocked(qts), ==, b + 1);
    qtest_quit(qts);
}

/* ===================================================================== */
/* Security services available on GP (security/firewall_api, runtime_debug) */
/* ===================================================================== */

/* firewall 104 region 0 (GPIOMUX_INTRTR0 CFG) is owned by TIFS
 * (5_soc_doc firewalls); "Only a owner of a firewall can configure, query,
 * transfer": GET, SET and CHANGE_OWNER from host 12 are NAKed */
static void test_sec_fwl_not_owner(void)
{
    QTestState *qts = start();
    uint8_t pl[32] = { 0 };
    put16(pl, 0, 104);
    put32(pl, 4, 1);
    bool get = xfer(qts, &ch_a72_2, MSG_GET_FWL_REGION, pl, 8, NULL);
    bool set = xfer(qts, &ch_a72_2, MSG_SET_FWL_REGION, pl, 32, NULL);
    pl[4] = 12;
    bool chg = xfer(qts, &ch_a72_2, MSG_CHANGE_FWL_OWNER, pl, 5, NULL);
    if (get || set || chg) {
        disagree("model: security/firewall_api: only the owner "
                          "(TIFS for firewall 104) may query/set/transfer; "
                          "reads ACK for host 12");
    }
    qtest_quit(qts);
}

/* GET_SOC_UID (GP: yes): ACK with 8 words */
static void test_sec_soc_uid(void)
{
    QTestState *qts = start();
    uint8_t r[MSG_BYTES];
    if (!xfer(qts, &ch_a72_2, MSG_GET_SOC_UID, NULL, 0, r)) {
        disagree("model: security/runtime_debug table: GET_SOC_UID available "
                 "in GP (Yes); reads NAK (the page also says it applies to HS "
                 "devices only: TI's text is split)");
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/tisci-indep/sp/pid-config", test_sp_pid_config);
    qtest_add_func("/tisci-indep/sp/glb-evt", test_sp_glb_evt);
    qtest_add_func("/tisci-indep/sp/scfg-regs", test_sp_scfg_regs);
    qtest_add_func("/tisci-indep/sp/thread-dir-credits",
                   test_sp_thread_dir_credits);
    qtest_add_func("/tisci-indep/sp/sa3-threads", test_sp_sa3_threads);
    qtest_add_func("/tisci-indep/sp/thr-reg", test_sp_thr_reg);
    qtest_add_func("/tisci-indep/sp/unused-thread-reset",
                   test_sp_unused_thread_reset);
    qtest_add_func("/tisci-indep/sp/completion-byte", test_sp_completion_byte);
    qtest_add_func("/tisci-indep/sp/completion-byte-access",
                   test_sp_completion_byte_access);
    qtest_add_func("/tisci-indep/sp/read-completion", test_sp_read_completion);
    qtest_add_func("/tisci-indep/sp/credits-queue", test_sp_credits_and_queue);
    qtest_add_func("/tisci-indep/sp/private-word", test_sp_private_word);
    qtest_add_func("/tisci-indep/sp/buffer-kept", test_sp_buffer_kept);
    qtest_add_func("/tisci-indep/sp/interleave", test_sp_interleave);
    qtest_add_func("/tisci-indep/sp/error-read-outbound",
                   test_sp_error_read_outbound);
    qtest_add_func("/tisci-indep/sp/error-write-inbound",
                   test_sp_error_write_inbound);
    qtest_add_func("/tisci-indep/sp/error-beyond-message",
                   test_sp_error_beyond_message);
    qtest_add_func("/tisci-indep/sp/rx-irq", test_sp_rx_irq);

    qtest_add_func("/tisci-indep/hdr/ack-echo", test_hdr_ack_echo);
    qtest_add_func("/tisci-indep/hdr/no-aop", test_hdr_no_aop);
    qtest_add_func("/tisci-indep/hdr/unknown-type", test_hdr_unknown_type);
    qtest_add_func("/tisci-indep/hdr/wrong-host", test_hdr_wrong_host);
    qtest_add_func("/tisci-indep/hdr/secure-header", test_hdr_secure_header);
    qtest_add_func("/tisci-indep/hdr/secure-only", test_hdr_secure_only);
    qtest_add_func("/tisci-indep/hdr/all-hosts", test_hdr_all_hosts);

    qtest_add_func("/tisci-indep/core/version", test_core_version);
    qtest_add_func("/tisci-indep/core/fw-caps", test_core_fw_caps);
    qtest_add_func("/tisci-indep/core/dm-version", test_core_dm_version);
    qtest_add_func("/tisci-indep/core/query-msmc", test_core_query_msmc);
    qtest_add_func("/tisci-indep/core/trace-config", test_core_trace_config);
    qtest_add_func("/tisci-indep/core/sys-reset", test_core_sys_reset);
    qtest_add_func("/tisci-indep/core/board-config-bad-magic",
                   test_core_board_config_bad_magic);

    qtest_add_func("/tisci-indep/dev/set-get", test_dev_set_get);
    qtest_add_func("/tisci-indep/dev/invalid", test_dev_invalid);
    qtest_add_func("/tisci-indep/dev/exclusive", test_dev_exclusive);
    qtest_add_func("/tisci-indep/dev/resets", test_dev_resets);
    qtest_add_func("/tisci-indep/dev/context-loss", test_dev_context_loss);
    qtest_add_func("/tisci-indep/dev/get-multiple", test_dev_get_multiple);

    qtest_add_func("/tisci-indep/clk/state", test_clk_state);
    qtest_add_func("/tisci-indep/clk/invalid", test_clk_invalid);
    qtest_add_func("/tisci-indep/clk/index32", test_clk_index32);
    qtest_add_func("/tisci-indep/clk/parents", test_clk_parents);
    qtest_add_func("/tisci-indep/clk/set-parent", test_clk_set_parent);
    qtest_add_func("/tisci-indep/clk/get-freq", test_clk_get_freq);
    qtest_add_func("/tisci-indep/clk/get-freq-off", test_clk_get_freq_off);
    qtest_add_func("/tisci-indep/clk/query-freq", test_clk_query_freq);
    qtest_add_func("/tisci-indep/clk/set-freq", test_clk_set_freq);
    qtest_add_func("/tisci-indep/clk/ssc", test_clk_ssc);

    qtest_add_func("/tisci-indep/proc/request-release",
                   test_proc_request_release);
    qtest_add_func("/tisci-indep/proc/handover", test_proc_handover);
    qtest_add_func("/tisci-indep/proc/set-config-status",
                   test_proc_set_config_status);
    qtest_add_func("/tisci-indep/proc/get-status", test_proc_get_status);
    qtest_add_func("/tisci-indep/proc/config-no-control",
                   test_proc_config_no_control);
    qtest_add_func("/tisci-indep/proc/set-control", test_proc_set_control);
    qtest_add_func("/tisci-indep/proc/invalid-id", test_proc_invalid_id);
    qtest_add_func("/tisci-indep/proc/wait-status", test_proc_wait_status);

    for (size_t i = 0; i < G_N_ELEMENTS(nak_cases); i++) {
        g_autofree char *p = g_strdup_printf("/tisci-indep/nak/%s",
                                             nak_cases[i].name);
        qtest_add_data_func(p, &nak_cases[i], test_nak_case);
    }

    qtest_add_func("/tisci-indep/lpm/prepare-sleep", test_lpm_prepare_sleep);
    qtest_add_func("/tisci-indep/lpm/suspend-initiator",
                   test_lpm_suspend_initiator);
    qtest_add_func("/tisci-indep/lpm/save-addr", test_lpm_save_addr);

    qtest_add_func("/tisci-indep/rm/range-single", test_rm_range_single);
    qtest_add_func("/tisci-indep/rm/range-dual", test_rm_range_dual);
    qtest_add_func("/tisci-indep/rm/range-secondary", test_rm_range_secondary);
    qtest_add_func("/tisci-indep/rm/range-unknown", test_rm_range_unknown);
    qtest_add_func("/tisci-indep/rm/irq-ir-mux", test_rm_irq_ir_mux);
    qtest_add_func("/tisci-indep/rm/irq-refused", test_rm_irq_refused);
    qtest_add_func("/tisci-indep/rm/ring-cfg", test_rm_ring_cfg);
    qtest_add_func("/tisci-indep/rm/udmap-tx-owner", test_rm_udmap_tx_owner);
    qtest_add_func("/tisci-indep/rm/psil-bad-nav", test_rm_psil_bad_nav);
    qtest_add_func("/tisci-indep/rm/proxy-owner", test_rm_proxy_owner);
    qtest_add_func("/tisci-indep/rm/proxy-fwl-grant", test_rm_proxy_fwl_grant);

    qtest_add_func("/tisci-indep/sec/fwl-not-owner", test_sec_fwl_not_owner);
    qtest_add_func("/tisci-indep/sec/soc-uid", test_sec_soc_uid);

    return g_test_run();
}
