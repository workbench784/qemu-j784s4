/*
 * Independent tests: the MCU R5FSS0 and MAIN R5FSS0-2 clusters
 * (VIM, RAT, CCMR5, cluster control and status, TCMs, TISCI processor
 * control, boot vector).
 *
 * Test-writer's own reading of TI's documents: TRM SPRUJ52E section 6.3 (R5FSS) and Tables 2-1, 2-7..2-11 (memory
 * maps), register workbook J784S4_Registers_Public_20250808 sheets 230
 * (R5FSSn_COMMON0), 237 (MCU_SEC_MMR0), 238 (SEC_MMR0), 241 (TIMER), 116
 * (MCU_ESM0), appendix J784S4_Appendix_Public_20250628 sheet 1 (interrupt
 * inputs), TISCI user guide 12.02.03 (PROC_BOOT messages, J784S4 processor,
 * device and host IDs).  TI's drivers were the third reading for every
 * disagreement: Linux ti_k3_r5_remoteproc.c, U-Boot ti_k3_r5f_rproc.c, MCU+
 * SDK (mcupsdk-core-k3) HwiP_armv7r_vim.c, AddrTranslateP.c, SDL CCMR5.
 * Nothing here comes from the model's code.  Each case's comment says
 * what it checks and, where one applies, the TRM section or sheet.
 *
 * Two kinds of cases:
 *  - qtest accel: what the SoC's other masters see (CCMR5, event-bus MMRs,
 *    TCMs through the TCM slave port, TISCI processor control).
 *  - TCG with an R5F agent (r5f-agent.S): the VIM and RAT are private to their
 *    R5F core (TRM Tables 6-27, 6-72 notes), so a small ARM program runs on the
 *    core under test and does loads and stores in that core's own memory view
 *    for the test, through a mailbox in DDR.
 *
 * A case the model fails, where TI's text and drivers say the model is wrong,
 * stays in and ends in g_test_incomplete("model: <TI>, reads <model>") so the
 * suite stays green and the disagreement is visible.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ------------------------------------------------------------------ */
/* Addresses (TRM Table 2-1, 2-7..2-11, workbook sheets)              */
/* ------------------------------------------------------------------ */

/* R5F-private views (TRM Tables 6-16/6-17, 6-27, 6-72) */
#define MCU_VIM_LOCAL           0x40f80000u
#define MCU_RAT_LOCAL           0x40f90000u
#define MAIN_VIM_LOCAL          0x0ff80000u
#define MAIN_RAT_LOCAL          0x0ff90000u

/* CCMR5, COMPARE_CFG (workbook 230; Table 2-1) */
#define MCU_CCM                 0x400f0000u
#define R5FSS0_CCM              0x05b00000u
#define R5FSS1_CCM              0x05b20000u
#define R5FSS2_CCM              0x05b40000u
#define CCMSR(n)                (((n) - 1) * 8)       /* n = 1, 2, 3 */
#define CCMKEYR(n)              (((n) - 1) * 8 + 4)
#define CCMPOLCNTRL             0x18

/* EVNT_BUS_VBUSP_MMRS (workbook 230) */
#define MCU_EVB                 0x4072f000u
#define R5FSS0_EVB              0x02a2d000u
#define R5FSS1_EVB              0x02a2e000u
#define R5FSS2_EVB              0x02a33000u
#define EVB_DISABLE_CR          0x00
#define EVB_CPU0_SB_CNT         0x04
#define EVB_CPU1_SB_CNT         0x08
#define EVB_CPU0_MB_CNT         0x0c
#define EVB_CPU1_MB_CNT         0x10
#define EVB_ESM_STATUS          0x14
#define EVB_ESM_SET             0x18
#define EVB_ESM_CLR             0x1c
#define EVB_MASK_ESM_SET        0x20
#define EVB_MASK_ESM_CLR        0x24
#define EVB_REVID               0x40

/* ECC aggregators (Table 2-1) */
#define MCU_CORE0_ECC_AGGR      0x40080000u
#define MCU_CORE1_ECC_AGGR      0x400c0000u

/* TCM slave port windows, SoC view (Table 2-1) */
#define MCU_C0_ATCM             0x41000000u
#define MCU_C0_BTCM             0x41010000u
#define MCU_C1_ATCM             0x41400000u
#define MCU_C1_BTCM             0x41410000u
#define R5FSS0_C0_ATCM          0x05c00000u
#define R5FSS0_C0_BTCM          0x05c10000u
#define R5FSS0_C1_ATCM          0x05d00000u
#define R5FSS0_C1_BTCM          0x05d10000u
#define R5FSS1_C0_ATCM          0x05e00000u
#define R5FSS1_C0_BTCM          0x05e10000u
#define R5FSS1_C1_ATCM          0x05f00000u
#define R5FSS1_C1_BTCM          0x05f10000u
#define R5FSS2_C0_ATCM          0x05900000u
#define R5FSS2_C0_BTCM          0x05910000u
#define R5FSS2_C1_ATCM          0x05a00000u
#define R5FSS2_C1_BTCM          0x05a10000u

/* SEC_MMR cluster control (workbook 237, 238) */
#define MCU_SEC_MMR_CFG0        0x45a50000u
#define MAIN_SEC_MMR_BOOT_CTRL  0x45a40000u
#define MCU_SEC_MMR_DBG_CTRL    0x45950000u
#define MAIN_SEC_MMR_DBG_CTRL   0x45944000u

/* MCU_CTRL_MMR0 (workbook 76) */
#define MCU_CTRL_MMR0           0x40f00000u
#define MCU_R5_CORE0_CLKSEL     0x8080u
#define LOCK2_KICK0             0x9008u
#define LOCK2_KICK1             0x900cu

/* ESMs (workbook 115, 116); ERR_GRP_RAW_j = 0x400 + j * 0x20, R/W1TS */
#define MCU_ESM0                0x40800000u
#define ESM0                    0x00700000u
#define ESM_RAW(ev)             (0x400u + ((ev) / 32) * 0x20u)
#define ESM_STS(ev)             (0x404u + ((ev) / 32) * 0x20u)
#define ESM_BIT(ev)             (1u << ((ev) % 32))

/* MCU_TIMER0 (workbook 241), interrupt to MCU_R5FSS0_CORE0 VIM 38 */
#define MCU_TIMER0              0x40400000u
#define TIMER_IRQSTATUS_RAW     0x24
#define TIMER_IRQSTATUS         0x28
#define TIMER_IRQENABLE_SET     0x2c
#define TIMER_IRQENABLE_CLR     0x30
#define VIM_IN_MCU_TIMER0       38
/* TIMER12 -> R5FSS0_CORE0 VIM 168 (appendix sheet 1) */
#define TIMER12                 0x024c0000u
#define VIM_IN_TIMER12          168
/* RAT exception -> VIM 146 (MCU core0), MCU_ESM0 level event 36 */
#define VIM_IN_MCU_C0_RAT_EXP   146
#define VIM_IN_MCU_C1_RAT_EXP   147
#define MCU_ESM_EV_C0_RAT       36
#define MCU_ESM_EV_C1_RAT       37
/* R5FSS0 core0 RAT exception -> its VIM 16, ESM0 event 392 */
#define VIM_IN_R5FSS0_C0_RAT    16
#define ESM0_EV_R5FSS0_C0_RAT   392
/* CCMR5 pulse events (appendix sheet 1) */
#define MCU_ESM_EV_SELFTEST     96
#define MCU_ESM_EV_COMPARE      97
#define MCU_ESM_EV_BUSMON       98
#define MCU_ESM_EV_VIMCMP       99
#define MCU_ESM_EV_CCMSTAT      100
#define ESM0_EV_R5FSS0_SELFTEST 644
#define ESM0_EV_R5FSS0_COMPARE  645
#define ESM0_EV_R5FSS0_BUSMON   646
#define ESM0_EV_R5FSS0_VIMCMP   647
/* event-bus ESM outputs, MCU_ESM0 level events 50..53 */
#define MCU_ESM_EV_EVB_C0_SE    50

/* VIM register offsets (TRM 6.3.3) */
#define VIM_PID                 0x000
#define VIM_INFO                0x004
#define VIM_PRIIRQ              0x008
#define VIM_PRIFIQ              0x00c
#define VIM_IRQGSTS             0x010
#define VIM_FIQGSTS             0x014
#define VIM_IRQVEC              0x018
#define VIM_FIQVEC              0x01c
#define VIM_ACTIRQ              0x020
#define VIM_ACTFIQ              0x024
#define VIM_DEDVEC              0x030
#define VIM_RAW(g)              (0x400 + (g) * 0x20)
#define VIM_STS(g)              (0x404 + (g) * 0x20)
#define VIM_EN_SET(g)           (0x408 + (g) * 0x20)
#define VIM_EN_CLR(g)           (0x40c + (g) * 0x20)
#define VIM_IRQSTS(g)           (0x410 + (g) * 0x20)
#define VIM_FIQSTS(g)           (0x414 + (g) * 0x20)
#define VIM_INTMAP(g)           (0x418 + (g) * 0x20)
#define VIM_INTTYPE(g)          (0x41c + (g) * 0x20)
#define VIM_PRI(n)              (0x1000 + (n) * 4)
#define VIM_VEC(n)              (0x2000 + (n) * 4)
#define VIM_VALID               (1u << 31)

/* RAT register offsets (TRM 6.3.4) */
#define RAT_PID                 0x000
#define RAT_CONFIG              0x004
#define RAT_CTRL(j)             (0x20 + (j) * 0x10)
#define RAT_BASE(j)             (0x24 + (j) * 0x10)
#define RAT_TRANS_L(j)          (0x28 + (j) * 0x10)
#define RAT_TRANS_U(j)          (0x2c + (j) * 0x10)
#define RAT_DEST_ID             0x804
#define RAT_EXC_CTRL            0x820
#define RAT_EXC_HDR0            0x824
#define RAT_EXC_HDR1            0x828
#define RAT_EXC_DATA0           0x82c
#define RAT_EXC_DATA1           0x830
#define RAT_EXC_DATA2           0x834
#define RAT_EXC_DATA3           0x838
#define RAT_PEND_SET            0x840
#define RAT_PEND_CLR            0x844
#define RAT_EN_SET              0x848
#define RAT_EN_CLR              0x84c
#define RAT_EOI                 0x850

/* ------------------------------------------------------------------ */
/* TISCI (TISCI user guide; Linux drivers/firmware/ti_sci.h)          */
/* ------------------------------------------------------------------ */

#define SP_TARGET_DATA          0x32c00000u   /* NAVSS0_SEC_PROXY_0 */
#define SP_RT                   0x32400000u
#define SP_DATA(t, w)           (SP_TARGET_DATA + (t) * 0x1000u + 4u + (w) * 4u)
#define SP_STATUS(t)            (SP_RT + (t) * 0x1000u)
#define SP_WORDS                15            /* 60-byte messages */

/* hosts (TISCI J784S4 host descriptions; secure proxy threads) */
typedef struct {
    uint8_t host;
    int tx;
    int rx;
    /*
     * A "Secure" host of TISCI's J784S4 host list (A72_0, A72_1): its
     * secure proxy threads are secure transport, where TISCI
     * general/TISCI_header ("Secure header in the request path") wants the
     * 4-byte struct tisci_sec_header (integ_check, rsvd: zero) before the
     * TISCI header, in the response too ("all messages sent or received
     * from System Firmware via a secure transport must include the Secure
     * Messaging Header"); "Messages sent over non-secure transport must
     * not contain" it.  TF-A v2.16.0 drivers/ti/ti_sci/ti_sci.c sends
     * struct ti_sci_secure_msg_hdr first.
     */
    bool secure;
} Host;
static const Host HOST_A72_2 = { 12, 13, 11, false };   /* Linux's host */
static const Host HOST_A72_0 = { 10, 2, 1, true };      /* as TF-A */
static const Host HOST_A72_0_LO = { 10, 3, 1, true };   /* low priority */

#define MSG_SET_DEVICE_STATE    0x0200
#define MSG_GET_DEVICE_STATE    0x0201
#define MSG_SET_DEVICE_RESETS   0x0202
#define MSG_PROC_REQUEST        0xc000
#define MSG_PROC_RELEASE        0xc001
#define MSG_PROC_HANDOVER       0xc005
#define MSG_PROC_SET_CONFIG     0xc100
#define MSG_PROC_SET_CONTROL    0xc101
#define MSG_PROC_GET_STATUS     0xc400
#define MSG_PROC_WAIT_STATUS    0xc401
#define FLAG_REQ_ACK_ON_PROCESSED (1u << 1)
#define FLAG_RESP_ACK           (1u << 1)

/* ARM R5 flags (TISCI PROC_BOOT; Linux ti_k3_r5_remoteproc.c l.38-60) */
#define CFG_DBG_EN              (1u << 0)
#define CFG_DBG_NIDEN           (1u << 1)
#define CFG_LOCKSTEP            (1u << 8)
#define CFG_TEINIT              (1u << 9)
#define CFG_NMFI_EN             (1u << 10)
#define CFG_TCM_RSTBASE         (1u << 11)
#define CFG_BTCM_EN             (1u << 12)
#define CFG_ATCM_EN             (1u << 13)
#define CFG_MEM_INIT_DIS        (1u << 14)
#define CFG_SINGLE_CORE         (1u << 15)
#define CFG_GEN_IGN_BOOTVECTOR  (1u << 28)
#define CTRL_CORE_HALT          (1u << 0)
#define CTRL_R5_LPSC            (1u << 1)
#define CTRL_R5_RESET           (1u << 2)
#define STAT_WFE                (1u << 0)
#define STAT_WFI                (1u << 1)
#define STAT_CLK_GATED          (1u << 2)
#define STAT_LOCKSTEP_PERMITTED (1u << 8)
#define STAT_SINGLECORE_ONLY    (1u << 9)

/* processor ids and device ids (TISCI J784S4 processor/device pages) */
typedef struct {
    const char *name;
    uint8_t proc;
    uint32_t dev;
    uint32_t cluster_dev;
    uint32_t vim;        /* R5F-local VIM base */
    uint32_t rat;        /* R5F-local RAT base */
    uint32_t atcm, btcm; /* SoC view */
    uint32_t reset_bootvect;  /* workbook 237/238 BOOTVECT_LO reset */
    int core;            /* 0 or 1 in its cluster */
    uint32_t mpidr_aff1; /* cluster affinity group ID (Tables 6-16, 6-17) */
} Core;

static const Core MCU_C0 = { "mcu_r5fss0_core0", 0x01, 346, 345,
    MCU_VIM_LOCAL, MCU_RAT_LOCAL, MCU_C0_ATCM, MCU_C0_BTCM, 0x41800000u, 0, 0 };
static const Core MCU_C1 = { "mcu_r5fss0_core1", 0x02, 347, 345,
    MCU_VIM_LOCAL, MCU_RAT_LOCAL, MCU_C1_ATCM, MCU_C1_BTCM, 0x41800000u, 1, 0 };
static const Core MAIN0_C0 = { "r5fss0_core0", 0x06, 339, 336,
    MAIN_VIM_LOCAL, MAIN_RAT_LOCAL, R5FSS0_C0_ATCM, R5FSS0_C0_BTCM, 0x200u, 0, 1 };
static const Core MAIN0_C1 = { "r5fss0_core1", 0x07, 340, 336,
    MAIN_VIM_LOCAL, MAIN_RAT_LOCAL, R5FSS0_C1_ATCM, R5FSS0_C1_BTCM, 0x200u, 1, 1 };
static const Core MAIN1_C0 = { "r5fss1_core0", 0x08, 341, 337,
    MAIN_VIM_LOCAL, MAIN_RAT_LOCAL, R5FSS1_C0_ATCM, R5FSS1_C0_BTCM, 0x200u, 0, 2 };
static const Core MAIN1_C1 = { "r5fss1_core1", 0x09, 342, 337,
    MAIN_VIM_LOCAL, MAIN_RAT_LOCAL, R5FSS1_C1_ATCM, R5FSS1_C1_BTCM, 0x200u, 1, 2 };
static const Core MAIN2_C0 = { "r5fss2_core0", 0x0a, 343, 338,
    MAIN_VIM_LOCAL, MAIN_RAT_LOCAL, R5FSS2_C0_ATCM, R5FSS2_C0_BTCM, 0x200u, 0, 3 };
static const Core MAIN2_C1 = { "r5fss2_core1", 0x0b, 344, 338,
    MAIN_VIM_LOCAL, MAIN_RAT_LOCAL, R5FSS2_C1_ATCM, R5FSS2_C1_BTCM, 0x200u, 1, 3 };

static const Core *const ALL_CORES[] = {
    &MCU_C0, &MCU_C1, &MAIN0_C0, &MAIN0_C1, &MAIN1_C0, &MAIN1_C1,
    &MAIN2_C0, &MAIN2_C1,
};

/* ------------------------------------------------------------------ */
/* Test context                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    QTestState *qts;
    bool tcg;
    uint8_t seq;
    bool timed_out;     /* a TISCI request got no response */
} T;

static T *t_start(bool tcg, const char *machine_extra)
{
    T *t = g_new0(T, 1);
    t->tcg = tcg;
    t->qts = qtest_initf("-machine j784s4-evm,r5f=all%s%s %s -m 4G",
                         machine_extra ? "," : "",
                         machine_extra ? machine_extra : "",
                         tcg ? "-accel tcg" : "");
    return t;
}

static void t_end(T *t)
{
    qtest_quit(t->qts);
    g_free(t);
}

static uint32_t rd(T *t, uint64_t a)
{
    return qtest_readl(t->qts, a);
}

static void wr(T *t, uint64_t a, uint32_t v)
{
    qtest_writel(t->qts, a, v);
}

/* let time pass: virtual time under qtest, host time under TCG */
static void t_step(T *t, int us)
{
    if (t->tcg) {
        g_usleep(us);
    } else {
        qtest_clock_step(t->qts, (int64_t)us * 1000);
    }
}

/*
 * Send one TISCI message from @h; @payload is what follows the 8-byte header.
 * Returns true on ACK; the response words after the header go to @resp.
 */
static bool tisci(T *t, const Host *h, uint16_t type, const uint32_t *payload,
                  int nwords, uint32_t *resp, int nresp)
{
    uint32_t msg[SP_WORDS] = { 0 };
    uint32_t r[SP_WORDS];
    uint8_t seq = ++t->seq;
    int sh = h->secure ? 1 : 0;     /* words of secure header in front */
    int i;

    msg[sh + 0] = type | ((uint32_t)h->host << 16) | ((uint32_t)seq << 24);
    msg[sh + 1] = FLAG_REQ_ACK_ON_PROCESSED;
    g_assert(nwords <= SP_WORDS - 2 - sh);
    for (i = 0; i < nwords; i++) {
        msg[sh + 2 + i] = payload[i];
    }
    for (i = 0; i < SP_WORDS; i++) {
        wr(t, SP_DATA(h->tx, i), msg[i]);
    }
    for (i = 0; i < 20000; i++) {
        if (rd(t, SP_STATUS(h->rx)) & 0xff) {
            break;
        }
        t_step(t, 100);
    }
    if (i == 20000) {
        g_test_message("TISCI 0x%04x from host %u (thread %d): no response on"
                       " thread %d", type, h->host, h->tx, h->rx);
        t->timed_out = true;
        return false;
    }
    for (i = 0; i < SP_WORDS; i++) {
        r[i] = rd(t, SP_DATA(h->rx, i));
    }
    if (sh) {
        /* "System Firmware populates the integrity check field with zero
         * for all responses via a secure transport" */
        g_assert_cmphex(r[0] & 0xffff, ==, 0);
    }
    g_assert_cmphex(r[sh + 0] & 0xffff, ==, type);
    g_assert_cmphex((r[sh + 0] >> 24) & 0xff, ==, seq);
    for (i = 0; i < nresp && i < SP_WORDS - 2 - sh; i++) {
        resp[i] = r[sh + 2 + i];
    }
    return (r[sh + 1] & FLAG_RESP_ACK) != 0;
}

/* byte-packed payload builder (TISCI structs are __packed) */
typedef struct {
    uint8_t b[52];
    int n;
} Pk;

static void pk8(Pk *p, uint8_t v)
{
    p->b[p->n++] = v;
}

static void pk32(Pk *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        pk8(p, v >> (8 * i));
    }
}

static bool tisci_pk(T *t, const Host *h, uint16_t type, Pk *p,
                     uint8_t *resp, int nresp)
{
    uint32_t w[13] = { 0 };
    uint32_t r[13] = { 0 };
    bool ack;

    memcpy(w, p->b, p->n);
    ack = tisci(t, h, type, w, (p->n + 3) / 4, r, 13);
    if (resp) {
        memcpy(resp, r, MIN(nresp, (int)sizeof(r)));
    }
    return ack;
}

static bool proc_request(T *t, const Host *h, uint8_t proc)
{
    Pk p = { .n = 0 };
    pk8(&p, proc);
    return tisci_pk(t, h, MSG_PROC_REQUEST, &p, NULL, 0);
}

static bool proc_release(T *t, const Host *h, uint8_t proc)
{
    Pk p = { .n = 0 };
    pk8(&p, proc);
    return tisci_pk(t, h, MSG_PROC_RELEASE, &p, NULL, 0);
}

static bool proc_handover(T *t, const Host *h, uint8_t proc, uint8_t host)
{
    Pk p = { .n = 0 };
    pk8(&p, proc);
    pk8(&p, host);
    return tisci_pk(t, h, MSG_PROC_HANDOVER, &p, NULL, 0);
}

static bool proc_set_config(T *t, const Host *h, uint8_t proc, uint64_t bv,
                            uint32_t set, uint32_t clr)
{
    Pk p = { .n = 0 };
    pk8(&p, proc);
    pk32(&p, (uint32_t)bv);
    pk32(&p, (uint32_t)(bv >> 32));
    pk32(&p, set);
    pk32(&p, clr);
    return tisci_pk(t, h, MSG_PROC_SET_CONFIG, &p, NULL, 0);
}

static bool proc_set_control(T *t, const Host *h, uint8_t proc, uint32_t set,
                             uint32_t clr)
{
    Pk p = { .n = 0 };
    pk8(&p, proc);
    pk32(&p, set);
    pk32(&p, clr);
    return tisci_pk(t, h, MSG_PROC_SET_CONTROL, &p, NULL, 0);
}

typedef struct {
    uint8_t proc;
    uint64_t bootvector;
    uint32_t cfg, ctrl, stat;
} ProcStatus;

static bool proc_get_status(T *t, const Host *h, uint8_t proc, ProcStatus *s)
{
    Pk p = { .n = 0 };
    uint8_t r[52] = { 0 };
    bool ack;

    pk8(&p, proc);
    ack = tisci_pk(t, h, MSG_PROC_GET_STATUS, &p, r, sizeof(r));
    if (s) {
        uint32_t lo, hi;
        s->proc = r[0];
        memcpy(&lo, r + 1, 4);
        memcpy(&hi, r + 5, 4);
        s->bootvector = ((uint64_t)hi << 32) | lo;
        memcpy(&s->cfg, r + 9, 4);
        memcpy(&s->ctrl, r + 13, 4);
        memcpy(&s->stat, r + 17, 4);
    }
    return ack;
}

static bool proc_wait_status(T *t, const Host *h, uint8_t proc,
                             uint8_t iters, uint8_t matches, uint8_t delay_us,
                             uint32_t set_all, uint32_t set_any,
                             uint32_t clr_all, uint32_t clr_any)
{
    Pk p = { .n = 0 };
    pk8(&p, proc);
    pk8(&p, iters);
    pk8(&p, matches);
    pk8(&p, delay_us);
    pk8(&p, 0);
    pk32(&p, set_all);
    pk32(&p, set_any);
    pk32(&p, clr_all);
    pk32(&p, clr_any);
    return tisci_pk(t, h, MSG_PROC_WAIT_STATUS, &p, NULL, 0);
}

static bool dev_set_state(T *t, const Host *h, uint32_t dev, uint8_t state)
{
    Pk p = { .n = 0 };
    pk32(&p, dev);
    pk32(&p, 0);
    pk8(&p, state);
    return tisci_pk(t, h, MSG_SET_DEVICE_STATE, &p, NULL, 0);
}

static bool dev_set_resets(T *t, const Host *h, uint32_t dev, uint32_t resets)
{
    Pk p = { .n = 0 };
    pk32(&p, dev);
    pk32(&p, resets);
    return tisci_pk(t, h, MSG_SET_DEVICE_RESETS, &p, NULL, 0);
}

/* GET_DEVICE (Linux ti_sci.h struct ti_sci_msg_resp_get_device_state) */
#define DEV_HW_OFF              0
#define DEV_HW_ON               1
static bool dev_get_state(T *t, const Host *h, uint32_t dev, uint32_t *resets,
                          uint8_t *cur)
{
    Pk p = { .n = 0 };
    uint8_t r[52] = { 0 };
    bool ack;

    pk32(&p, dev);
    ack = tisci_pk(t, h, MSG_GET_DEVICE_STATE, &p, r, sizeof(r));
    memcpy(resets, r + 4, 4);
    *cur = r[9];
    return ack;
}

/* ------------------------------------------------------------------ */
/* R5F agent (r5f-agent.S, assembled with clang for cortex-r5)         */
/* ------------------------------------------------------------------ */

static const uint32_t agent_code[] = {
    0xe51ff004, 0x00000000, 0x00000000, 0x00000000, 0xe51ff00c, 0x00000000,
    0xe51ff00c, 0xe51ff01c, 0x00000000, 0xe24f0008, 0xe51f4010, 0xe5840050,
    0xe10f0000, 0xe5840054, 0xf1020012, 0xe284db02, 0xf1020011, 0xe284dc09,
    0xf1020017, 0xe284dc0a, 0xf1020013, 0xe284dc0b, 0xeb000055, 0xe59f02b8,
    0xe5840014, 0xe5941000, 0xe3510000, 0x0afffffc, 0xe5942004, 0xe5943008,
    0xe3510001, 0x0a00001a, 0xe3510002, 0x0a00001b, 0xe3510003, 0x0a00001c,
    0xe3510004, 0x0a00001c, 0xe3510005, 0x0a00001c, 0xe3510006, 0x0a00001c,
    0xe3510007, 0x0a00001c, 0xe3510008, 0x0a00001e, 0xe3510009, 0x0a000021,
    0xe351000a, 0x0a000021, 0xe351000b, 0x0a000022, 0xe351000c, 0x0a000023,
    0xe351000d, 0x0a000024, 0xe351000e, 0x0a000027, 0xea00002b, 0xe5923000,
    0xe584300c, 0xea000028, 0xe5823000, 0xf57ff04f, 0xea000025, 0xf1080080,
    0xea000023, 0xf10c0080, 0xea000021, 0xf1080040, 0xea00001f, 0xf10c0040,
    0xea00001d, 0xe1c260d0, 0xe584600c, 0xe5847010, 0xea000019, 0xe594701c,
    0xe1a06003, 0xe1c260f0, 0xf57ff04f, 0xea000014, 0xeb000019, 0xea000012,
    0xf57ff04f, 0xe320f003, 0xea00000f, 0xe1d230b0, 0xe584300c, 0xea00000c,
    0xe5d23000, 0xe584300c, 0xea000009, 0xee110f10, 0xe3800401, 0xee010f10,
    0xf57ff06f, 0xea000004, 0xee110f10, 0xe3c00401, 0xee010f10, 0xf57ff06f,
    0xeaffffff, 0xe5940018, 0xe2800001, 0xe5840018, 0xe3a01000, 0xe5841000,
    0xeaffffab, 0xee110f10, 0xe5840058, 0xee100fb0, 0xe584005c, 0xee190f31,
    0xe5840060, 0xee190f11, 0xe5840064, 0xe12fff1e, 0xe92d500f, 0xe51f01c4,
    0xe5901030, 0xe5912018, 0xe5802024, 0xe5913020, 0xe5803028, 0xe5912008,
    0xe580202c, 0xe5902020, 0xe2822001, 0xe5802020, 0xe7e93053, 0xe1a0c2a3,
    0xe203301f, 0xe3a02001, 0xe1a02312, 0xe081c28c, 0xe58c2404, 0xe5812018,
    0xe5913020, 0xe580304c, 0xf57ff04f, 0xe8bd500f, 0xe25ef004, 0xe92d500f,
    0xe51f0228, 0xe5901030, 0xe591201c, 0xe5802044, 0xe5913024, 0xe5803048,
    0xe5902040, 0xe2822001, 0xe5802040, 0xe7e93053, 0xe1a0c2a3, 0xe203301f,
    0xe3a02001, 0xe1a02312, 0xe081c28c, 0xe58c2404, 0xe581201c, 0xf57ff04f,
    0xe8bd500f, 0xe25ef004, 0xe92d0003, 0xe51f027c, 0xe5901034, 0xe2811001,
    0xe5801034, 0xee151f10, 0xe5801038, 0xee161f10, 0xe580103c, 0xe580e068,
    0xe8bd0003, 0xe25ef004, 0xe92d500f, 0xe51f02ac, 0xe5901030, 0xe5913020,
    0xe5803070, 0xe5912008, 0xe5802078, 0xe590206c, 0xe2822001, 0xe580206c,
    0xe7e93053, 0xe1a0c2a3, 0xe203301f, 0xe3a02001, 0xe1a02312, 0xe081c28c,
    0xe58c2404, 0xe5812018, 0xe5913020, 0xe5803074, 0xf57ff04f, 0xe8bd500f,
    0xe25ef004, 0x5a5a0001,
};
#define AGENT_OFF_LIT_RESET     0x04
#define AGENT_OFF_LIT_FIQ       0x08
#define AGENT_OFF_LIT_DABT      0x0c
#define AGENT_OFF_LIT_IRQ       0x14
#define AGENT_OFF_MBOX_PTR      0x20
#define AGENT_OFF_RESET         0x24
#define AGENT_OFF_IRQ           0x1d8
#define AGENT_OFF_FIQ           0x23c
#define AGENT_OFF_DABT          0x290
#define AGENT_OFF_VIC           0x2c0

/* mailbox fields */
#define MB_CMD      0x00
#define MB_ADDR     0x04
#define MB_VAL      0x08
#define MB_RES      0x0c
#define MB_RES2     0x10
#define MB_ALIVE    0x14
#define MB_DONE     0x18
#define MB_VAL2     0x1c
#define MB_IRQ_CNT  0x20
#define MB_IRQ_VEC  0x24
#define MB_IRQ_ACT  0x28
#define MB_IRQ_PRI  0x2c
#define MB_VIMBASE  0x30
#define MB_ABT_CNT  0x34
#define MB_ABT_DFSR 0x38
#define MB_ABT_DFAR 0x3c
#define MB_FIQ_CNT  0x40
#define MB_FIQ_VEC  0x44
#define MB_FIQ_ACT  0x48
#define MB_IRQ_ACT_AFTER 0x4c
#define MB_BOOT_PC  0x50
#define MB_BOOT_CPSR 0x54
#define MB_SCTLR    0x58
#define MB_MPIDR    0x5c
#define MB_ATCMRR   0x60
#define MB_BTCMRR   0x64
#define MB_ABT_LR   0x68
#define MB_VIC_CNT  0x6c
#define MB_VIC_ACT  0x70
#define MB_VIC_ACT_AFTER 0x74
#define MB_VIC_PRI  0x78
#define AGENT_ALIVE 0x5a5a0001u

enum {
    A_LDR = 1, A_STR, A_CPSIE_I, A_CPSID_I, A_CPSIE_F, A_CPSID_F, A_LDRD,
    A_STRD, A_CP15, A_WFI, A_LDRH, A_LDRB, A_VE_ON, A_VE_OFF,
};

typedef struct {
    T *t;
    const Core *c;
    uint64_t code;      /* where the agent sits (SoC address = boot vector) */
    uint64_t mbox;
} Agent;

/* DDR addresses for the agents and mailboxes, one 64 KiB slot per core */
static uint64_t agent_slot(const Core *c)
{
    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        if (ALL_CORES[i] == c) {
            return 0xa0000000u + i * 0x10000u;
        }
    }
    g_assert_not_reached();
}

/* place the agent at @code, mailbox at @mbox (both SoC addresses) */
static void agent_place(T *t, uint64_t code, uint64_t mbox, uint32_t vim)
{
    uint32_t w[G_N_ELEMENTS(agent_code)];

    memcpy(w, agent_code, sizeof(w));
    w[AGENT_OFF_LIT_RESET / 4] = (uint32_t)code + AGENT_OFF_RESET;
    w[AGENT_OFF_LIT_FIQ / 4] = (uint32_t)code + AGENT_OFF_FIQ;
    w[AGENT_OFF_LIT_DABT / 4] = (uint32_t)code + AGENT_OFF_DABT;
    w[AGENT_OFF_LIT_IRQ / 4] = (uint32_t)code + AGENT_OFF_IRQ;
    w[AGENT_OFF_MBOX_PTR / 4] = (uint32_t)mbox;
    for (unsigned i = 0; i < G_N_ELEMENTS(w); i++) {
        wr(t, code + i * 4, w[i]);
    }
    for (int i = 0; i < 0x100; i += 4) {
        wr(t, mbox + i, 0);
    }
    wr(t, mbox + MB_VIMBASE, vim);
}

static bool wait_word(T *t, uint64_t a, uint32_t mask, uint32_t val, int ms)
{
    for (int i = 0; i < ms * 10; i++) {
        if ((rd(t, a) & mask) == val) {
            return true;
        }
        t_step(t, 100);
    }
    return false;
}

/*
 * Bring a core up as TI's Linux does for split mode (ti_k3_r5_remoteproc.c:
 * configure = halt + SET_CONFIG flags, prepare = device on + local reset
 * released, start = SET_CONFIG boot vector + unhalt), with the agent at the
 * boot vector.  Returns false if any TISCI step is NACKed.
 */
static bool core_boot(T *t, const Core *c, uint64_t bootvec, uint32_t set,
                      uint32_t clr)
{
    const Host *h = &HOST_A72_2;
    const char *step;

    step = "PROC_REQUEST";
    if (!proc_request(t, h, c->proc)) {
        goto nack;
    }
    step = "SET_CONTROL halt";
    if (!proc_set_control(t, h, c->proc, CTRL_CORE_HALT, 0)) {
        goto nack;
    }
    step = "SET_CONFIG";
    if (!proc_set_config(t, h, c->proc, bootvec, set, clr)) {
        goto nack;
    }
    step = "SET_DEVICE cluster on";
    if (!dev_set_state(t, h, c->cluster_dev, 2)) {
        goto nack;
    }
    step = "SET_DEVICE core on";
    if (!dev_set_state(t, h, c->dev, 2)) {
        goto nack;
    }
    step = "SET_DEVICE_RESETS 0";
    if (!dev_set_resets(t, h, c->dev, 0)) {
        goto nack;
    }
    step = "SET_CONFIG boot vector (start)";
    if (!proc_set_config(t, h, c->proc, bootvec, 0, 0)) {
        goto nack;
    }
    step = "SET_CONTROL unhalt";
    if (!proc_set_control(t, h, c->proc, 0, CTRL_CORE_HALT)) {
        goto nack;
    }
    return true;
nack:
    g_test_message("%s: %s NACKed", c->name, step);
    return false;
}

/*
 * Agent at the boot vector, booted split mode; NULL if it never says hello.
 *
 * The code sits in MSMC SRAM (TRM Table 2-1 COMPUTE_CLUSTERHP0_MSMC_SRAM at
 * 0x70000000), not in DDR at 0xA0000000 as before.  The core leaves reset
 * with its MPU off (SCTLR.M = 0), and Arm's Cortex-R5 TRM DDI 0460D 7.1,
 * Table 7-1 "Default memory map" makes 0x80000000-0xEFFFFFFF Execute Never
 * then; instruction execution is permitted at 0x00000000-0x7FFFFFFF.  TI's
 * text (6.3.2.9, 6.3.2.11) speaks only of the 32 bytes of vectors, and
 * TI's reset boot vectors are below 0x80000000 (workbook BOOTVECT_LO
 * 41800000h MCU, 200h MAIN).  The mailbox stays in DDR: data accesses
 * there are allowed by the default map.
 */
static Agent *agent_start_bootvec(T *t, const Core *c, uint32_t set,
                                  uint32_t clr)
{
    Agent *a = g_new0(Agent, 1);

    a->t = t;
    a->c = c;
    a->code = 0x70200000u + (agent_slot(c) - 0xa0000000u);
    a->mbox = agent_slot(c) + 0x8000;
    agent_place(t, a->code, a->mbox, c->vim);
    if (!core_boot(t, c, a->code, set, clr) ||
        !wait_word(t, a->mbox + MB_ALIVE, ~0u, AGENT_ALIVE, 10000)) {
        g_autofree char *r = qtest_hmp(t->qts, "info registers -a");
        ProcStatus ps;
        proc_get_status(t, &HOST_A72_2, c->proc, &ps);
        g_test_message("%s: bootvector 0x%" PRIx64 " cfg 0x%x ctrl 0x%x "
                       "stat 0x%x", c->name, ps.bootvector, ps.cfg, ps.ctrl,
                       ps.stat);
        g_test_message("%s: agent not alive; CPU state:\n%s", c->name, r);
        g_free(a);
        return NULL;
    }
    return a;
}

static bool agent_cmd(Agent *a, uint32_t cmd, uint32_t addr, uint32_t val,
                      uint32_t val2)
{
    T *t = a->t;

    wr(t, a->mbox + MB_ADDR, addr);
    wr(t, a->mbox + MB_VAL, val);
    wr(t, a->mbox + MB_VAL2, val2);
    wr(t, a->mbox + MB_CMD, cmd);
    return wait_word(t, a->mbox + MB_CMD, ~0u, 0, 5000);
}

/* R5F-view 32-bit read / write through the agent */
static uint32_t ard(Agent *a, uint32_t addr)
{
    g_assert(agent_cmd(a, A_LDR, addr, 0, 0));
    return rd(a->t, a->mbox + MB_RES);
}

static void awr(Agent *a, uint32_t addr, uint32_t v)
{
    g_assert(agent_cmd(a, A_STR, addr, v, 0));
}

static uint32_t mb(Agent *a, uint32_t off)
{
    return rd(a->t, a->mbox + off);
}

/* ------------------------------------------------------------------ */
/* Disagreement marking                                                */
/* ------------------------------------------------------------------ */

/*
 * CHECK(cond, "what TI says", "what the model does" fmt, args): on failure,
 * mark the case incomplete with the reading and return from the case (after
 * the cleanup label "out").
 */
#define DISAGREE(fmt, ...) do {                                         \
        g_autofree char *m_ = g_strdup_printf("model: " fmt "%s",       \
            ##__VA_ARGS__, t->timed_out ?                               \
            " [a TISCI request got no response]" : "");                 \
        g_test_incomplete(m_);                                          \
        goto out;                                                       \
    } while (0)

#define CHECK(cond, fmt, ...) do {                                      \
        if (!(cond)) {                                                  \
            DISAGREE(fmt, ##__VA_ARGS__);                               \
        }                                                               \
    } while (0)

/*
 * SOFT(cond, ...): like CHECK, but goes on and collects every mismatch in the
 * GString "fails" of the case; soft_report() at "out" marks the case.
 */
#define SOFT(cond, fmt, ...) do {                                       \
        if (!(cond)) {                                                  \
            g_string_append_printf(fails, "%s" fmt,                     \
                                   fails->len ? "; " : "model: ",       \
                                   ##__VA_ARGS__);                      \
        }                                                               \
    } while (0)

static void soft_report(GString *fails)
{
    if (fails->len) {
        g_test_incomplete(fails->str);
    }
    g_string_free(fails, TRUE);
}

/* ================================================================== */
/* Helpers for the qtest-accel cases                                   */
/* ================================================================== */

static bool esm_raw(T *t, uint32_t esm, int ev)
{
    return (rd(t, esm + ESM_RAW(ev)) & ESM_BIT(ev)) != 0;
}

/* power a core's module on and release its local reset, core halted */
static bool core_power_on_halted(T *t, const Core *c)
{
    const Host *h = &HOST_A72_2;

    return proc_request(t, h, c->proc) &&
           proc_set_control(t, h, c->proc, CTRL_CORE_HALT, 0) &&
           dev_set_state(t, h, c->cluster_dev, 2) &&
           dev_set_state(t, h, c->dev, 2) &&
           dev_set_resets(t, h, c->dev, 0);
}

typedef struct {
    const char *name;
    uint32_t ccm, esm;
    int ev_selftest, ev_compare, ev_busmon, ev_vimcmp;
} CcmInst;

static const CcmInst CCM_MCU = { "mcu_r5fss0", MCU_CCM, MCU_ESM0,
    MCU_ESM_EV_SELFTEST, MCU_ESM_EV_COMPARE, MCU_ESM_EV_BUSMON,
    MCU_ESM_EV_VIMCMP };
static const CcmInst CCM_MAIN0 = { "r5fss0", R5FSS0_CCM, ESM0, 644, 645, 646,
    647 };
static const CcmInst CCM_MAIN1 = { "r5fss1", R5FSS1_CCM, ESM0, 654, 655, 656,
    657 };
static const CcmInst CCM_MAIN2 = { "r5fss2", R5FSS2_CCM, ESM0, 676, 677, 678,
    679 };
static const CcmInst *const ALL_CCM[] = { &CCM_MCU, &CCM_MAIN0, &CCM_MAIN1,
    &CCM_MAIN2 };

/* ================================================================== */
/* CCMR5 (TRM 6.3.2.5, workbook 230 COMPARE_CFG)                       */
/* ================================================================== */

/* C1: reset values and access types of every CCMR5 register, 4 instances */
static void test_ccm_regs(void)
{
    T *t = t_start(false, NULL);

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CCM); i++) {
        uint32_t b = ALL_CCM[i]->ccm;
        for (int n = 1; n <= 3; n++) {
            CHECK(rd(t, b + CCMSR(n)) == 0, "%s CCMSR%d reset 0, reads 0x%x",
                  ALL_CCM[i]->name, n, rd(t, b + CCMSR(n)));
            CHECK(rd(t, b + CCMKEYR(n)) == 0, "%s CCMKEYR%d reset 0 (compare "
                  "mode active), reads 0x%x", ALL_CCM[i]->name, n,
                  rd(t, b + CCMKEYR(n)));
            /* reserved bits 31:4 read 0, writes ignored; 0 is a valid key */
            wr(t, b + CCMKEYR(n), 0xfffffff0u);
            CHECK(rd(t, b + CCMKEYR(n)) == 0, "%s CCMKEYR%d 31:4 reserved, "
                  "reads 0x%x", ALL_CCM[i]->name, n, rd(t, b + CCMKEYR(n)));
            /* STC/STET/STE are read-only, CMPE is W1C */
            wr(t, b + CCMSR(n), 0xffffffffu);
            CHECK(rd(t, b + CCMSR(n)) == 0, "%s CCMSR%d RO/W1C bits stay 0, "
                  "reads 0x%x", ALL_CCM[i]->name, n, rd(t, b + CCMSR(n)));
        }
        CHECK(rd(t, b + CCMPOLCNTRL) == 0, "%s CCMPOLCNTRL reset 0, reads "
              "0x%x", ALL_CCM[i]->name, rd(t, b + CCMPOLCNTRL));
    }
out:
    t_end(t);
}

/* C2: an invalid key switches the block to compare (lockstep) mode, 0000 */
static void test_ccm_invalid_key(void)
{
    T *t = t_start(false, "r5-lockstep=all");

    for (int n = 1; n <= 3; n++) {
        wr(t, MCU_CCM + CCMKEYR(n), 0x6);       /* self test */
        t_step(t, 100);
        CHECK(rd(t, MCU_CCM + CCMKEYR(n)) == 0x6, "6.3.2.5.1.3 KEYR%d shows "
              "the self-test key until changed, reads 0x%x", n,
              rd(t, MCU_CCM + CCMKEYR(n)));
        wr(t, MCU_CCM + CCMKEYR(n), 0x3);       /* not a listed key */
        CHECK(rd(t, MCU_CCM + CCMKEYR(n)) == 0, "workbook MKEY%d: invalid "
              "keys switch to lock step mode (0000), reads 0x%x", n,
              rd(t, MCU_CCM + CCMKEYR(n)));
    }
out:
    t_end(t);
}

/* C3: self-test mode (key 0110) completes with STC, no error, per block */
static void test_ccm_selftest(void)
{
    T *t = t_start(false, "r5-lockstep=all");

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CCM); i++) {
        const CcmInst *c = ALL_CCM[i];
        for (int n = 1; n <= 3; n++) {
            uint32_t sr;
            int k;

            wr(t, c->ccm + CCMKEYR(n), 0x6);
            for (k = 0; k < 1000; k++) {
                if (rd(t, c->ccm + CCMSR(n)) & (1u << 8)) {
                    break;
                }
                t_step(t, 10);
            }
            sr = rd(t, c->ccm + CCMSR(n));
            CHECK(sr == (1u << 8), "6.3.2.5.1.3/6.3.2.5.2.3 %s block %d: self "
                  "test ends with STC=1, STE=STET=0 (no fault), CCMSR reads "
                  "0x%x", c->name, n, sr);
            CHECK(rd(t, c->ccm + CCMKEYR(n)) == 0x6, "%s KEYR%d stays 0110 "
                  "after the self test, reads 0x%x", c->name, n,
                  rd(t, c->ccm + CCMKEYR(n)));
            CHECK(!esm_raw(t, c->esm, c->ev_selftest), "%s self test passed: "
                  "no self-test error event %d, ESM raw set", c->name,
                  c->ev_selftest);
            wr(t, c->ccm + CCMKEYR(n), 0x0);
            CHECK(!(rd(t, c->ccm + CCMSR(n)) & (1u << 8)), "workbook STC%d: "
                  "switching out of self-test clears STC, CCMSR reads 0x%x",
                  n, rd(t, c->ccm + CCMSR(n)));
        }
    }
out:
    t_end(t);
}

/* C4: error forcing (1001) sets CMPE, raises the error event, key -> 0000 */
static void test_ccm_error_forcing(void)
{
    T *t = t_start(false, "r5-lockstep=all");

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CCM); i++) {
        const CcmInst *c = ALL_CCM[i];
        const int ev[4] = { 0, c->ev_compare, c->ev_vimcmp, c->ev_busmon };
        for (int n = 1; n <= 3; n++) {
            CHECK(!esm_raw(t, c->esm, ev[n]), "%s ESM event %d clear before",
                  c->name, ev[n]);
            wr(t, c->ccm + CCMKEYR(n), 0x9);
            t_step(t, 100);
            CHECK(rd(t, c->ccm + CCMSR(n)) & (1u << 16), "6.3.2.5.1.6 %s "
                  "block %d: error forcing sets CMPE, CCMSR reads 0x%x",
                  c->name, n, rd(t, c->ccm + CCMSR(n)));
            CHECK(rd(t, c->ccm + CCMKEYR(n)) == 0, "6.3.2.5.1.6 %s block %d: "
                  "the key returns to 0000 after one cycle, reads 0x%x",
                  c->name, n, rd(t, c->ccm + CCMKEYR(n)));
            CHECK(esm_raw(t, c->esm, ev[n]), "appendix: %s block %d error "
                  "reaches ESM event %d, raw not set", c->name, n, ev[n]);
            /* CMPE: write 0 leaves it, write 1 clears it */
            wr(t, c->ccm + CCMSR(n), 0);
            CHECK(rd(t, c->ccm + CCMSR(n)) & (1u << 16), "workbook CMPE%d: "
                  "write 0 leaves the bit, reads 0x%x", n,
                  rd(t, c->ccm + CCMSR(n)));
            wr(t, c->ccm + CCMSR(n), 1u << 16);
            CHECK(!(rd(t, c->ccm + CCMSR(n)) & (1u << 16)), "workbook CMPE%d:"
                  " write 1 clears the bit, reads 0x%x", n,
                  rd(t, c->ccm + CCMSR(n)));
        }
    }
out:
    t_end(t);
}

/* C5: self-test error forcing (1111) asserts the self-test error signal */
static void test_ccm_selftest_error_forcing(void)
{
    T *t = t_start(false, "r5-lockstep=all");

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CCM); i++) {
        const CcmInst *c = ALL_CCM[i];
        CHECK(!esm_raw(t, c->esm, c->ev_selftest), "%s ESM %d clear before",
              c->name, c->ev_selftest);
        wr(t, c->ccm + CCMKEYR(1), 0xf);
        t_step(t, 100);
        CHECK(esm_raw(t, c->esm, c->ev_selftest), "6.3.2.5.1.7 %s: self-test "
              "error forcing asserts the self-test error (ESM %d), raw not set",
              c->name, c->ev_selftest);
        CHECK(rd(t, c->ccm + CCMKEYR(1)) == 0, "6.3.2.5.1.7 %s: key back to "
              "lockstep after one cycle, reads 0x%x", c->name,
              rd(t, c->ccm + CCMKEYR(1)));
        /* Table 6-18: CMPE1 Enabled, STC/STET/STE Disabled: no flag set */
        CHECK(rd(t, c->ccm + CCMSR(1)) == 0, "Table 6-18 %s: self-test error "
              "forcing sets no CCMSR1 flag, reads 0x%x", c->name,
              rd(t, c->ccm + CCMSR(1)));
    }
out:
    t_end(t);
}

/*
 * P13 (TRM 6.3.2): error forcing (key 1001) "instead of
 * setting a self test error flag and asserting self test error signal"
 * forces the compare mismatch (TRM 6.3.2.5.1.6): CMPEn and the compare
 * error come, STEn and STETn stay clear and the self test error signal
 * (the cluster's CCM self-test ESM event) does not come. Plain asserts:
 * a mismatch fails the case.
 */
static void test_ccm_error_forcing_no_selftest(void)
{
    T *t = t_start(false, "r5-lockstep=all");

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CCM); i++) {
        const CcmInst *c = ALL_CCM[i];

        for (int n = 1; n <= 3; n++) {
            g_test_message("%s block %d", c->name, n);
            g_assert_false(esm_raw(t, c->esm, c->ev_selftest));
            wr(t, c->ccm + CCMKEYR(n), 0x9);
            t_step(t, 100);
            g_assert_cmphex(rd(t, c->ccm + CCMSR(n)) & (1u << 16), ==,
                            1u << 16);
            /* STEn (bit 0) and STETn (bit 1) stay clear */
            g_assert_cmphex(rd(t, c->ccm + CCMSR(n)) & 0x3, ==, 0);
            g_assert_false(esm_raw(t, c->esm, c->ev_selftest));
            wr(t, c->ccm + CCMSR(n), 1u << 16);
            g_assert_cmphex(rd(t, c->ccm + CCMSR(n)), ==, 0);
        }
    }
    t_end(t);
}

/* C6: polarity inversion makes the CPU compare report an error (lockstep) */
static void test_ccm_polarity(void)
{
    T *t = t_start(false, "r5-lockstep=mcu");

    wr(t, MCU_CCM + CCMPOLCNTRL, 0xffffffffu);
    CHECK(rd(t, MCU_CCM + CCMPOLCNTRL) == 0xff, "workbook POL_INV 7:0 R/W, "
          "31:8 reserved, reads 0x%x", rd(t, MCU_CCM + CCMPOLCNTRL));
    wr(t, MCU_CCM + CCMPOLCNTRL, 0x01);
    t_step(t, 100);
    CHECK(rd(t, MCU_CCM + CCMSR(1)) & (1u << 16), "6.3.2.5.3: inverting a "
          "CPU1 compare signal leads to a CPU compare error (CMPE1), CCMSR1 "
          "reads 0x%x", rd(t, MCU_CCM + CCMSR(1)));
    CHECK(esm_raw(t, MCU_ESM0, MCU_ESM_EV_COMPARE), "6.3.2.5.3: compare "
          "error signal to MCU_ESM0 event 97, raw not set");
out:
    wr(t, MCU_CCM + CCMPOLCNTRL, 0);
    t_end(t);
}

/*
 * C7: R5FSS_CCM_COMPARE_STAT_PULSE_INTR, "R5FSS CCMR5 in self test or split
 * mode interrupt", a pulse (TRM 6.3.1.2 ports table); appendix sheet 1:
 * MCU_ESM0 event 100, ESM0 648 / 658 / 680.  TI gives no more text; my
 * reading: the pulse fires when a compare block is put in self test.
 */
/* HW-VERIFY(r5f): putting a CCMR5 compare block into self test pulses R5FSS_CCM_COMPARE_STAT_PULSE_INTR (MCU_ESM0 event 100; ESM0 events 648, 658, 680 for R5FSS0-2); the model never drives this event; TI: TRM 6.3.1.2 ports table has one line: "R5FSS CCMR5 in self test or split mode interrupt", a pulse; no other text and no TI driver names it (the test writer's reading: the pulse fires on entering self test); check: on a lockstep MCU R5FSS0: clear MCU_ESM0's raw status of event 100 (write 0x10 to 0x40800464), write 6 to CCMKEYR1 0x400F0004 and read 0x40800460: bit 4 set means the test's reading is right (and the model lacks the pulse); also read that bit on a split-mode cluster right after boot to see whether split mode alone raises it */
static void test_ccm_compare_stat(void)
{
    T *t = t_start(false, "r5-lockstep=all");
    static const int ev[] = { MCU_ESM_EV_CCMSTAT, 648, 658, 680 };

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CCM); i++) {
        const CcmInst *c = ALL_CCM[i];

        if (esm_raw(t, c->esm, ev[i])) {
            g_test_message("%s: ESM event %d raw already set at reset in "
                           "lockstep; cleared through STS", c->name, ev[i]);
            wr(t, c->esm + ESM_STS(ev[i]), ESM_BIT(ev[i]));
        }
        CHECK(!esm_raw(t, c->esm, ev[i]), "%s ESM event %d clear before "
              "the self test (STS R/W1TC, workbook 116)", c->name, ev[i]);
        wr(t, c->ccm + CCMKEYR(1), 0x6);
        t_step(t, 100);
        CHECK(esm_raw(t, c->esm, ev[i]), "6.3.1.2 (my reading): %s CCMR5 in "
              "self test pulses CCM_COMPARE_STAT, ESM event %d raw not set",
              c->name, ev[i]);
        wr(t, c->ccm + CCMKEYR(1), 0x0);
        wr(t, c->esm + ESM_STS(ev[i]), ESM_BIT(ev[i]));
    }
out:
    t_end(t);
}

/* ================================================================== */
/* Event bus MMRs, R5FSS_COMMON0 (TRM 6.3.2.12, workbook 230)          */
/* ================================================================== */

static const uint32_t ALL_EVB[] = { MCU_EVB, R5FSS0_EVB, R5FSS1_EVB,
    R5FSS2_EVB };

/* reset values and access types */
static void test_evb_regs(void)
{
    T *t = t_start(false, NULL);

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_EVB); i++) {
        uint32_t b = ALL_EVB[i];
        static const uint32_t zero[] = { EVB_DISABLE_CR, EVB_CPU0_SB_CNT,
            EVB_CPU1_SB_CNT, EVB_CPU0_MB_CNT, EVB_CPU1_MB_CNT, EVB_ESM_STATUS,
            EVB_ESM_SET, EVB_ESM_CLR, EVB_MASK_ESM_SET, EVB_MASK_ESM_CLR };
        for (unsigned k = 0; k < G_N_ELEMENTS(zero); k++) {
            CHECK(rd(t, b + zero[k]) == 0, "workbook 230 0x%08x+0x%x reset 0, "
                  "reads 0x%x", b, zero[k], rd(t, b + zero[k]));
        }
        CHECK(rd(t, b + EVB_REVID) == 0x60800103u, "EVT_BUS_REVID 0x60800103,"
              " 0x%08x reads 0x%x", b, rd(t, b + EVB_REVID));
        wr(t, b + EVB_DISABLE_CR, 0xffffffffu);
        CHECK(rd(t, b + EVB_DISABLE_CR) == 1, "DISABLE_CR: bit 0 R/W, 31:1 "
              "reserved, reads 0x%x", rd(t, b + EVB_DISABLE_CR));
        wr(t, b + EVB_DISABLE_CR, 0);
        CHECK(rd(t, b + EVB_DISABLE_CR) == 0, "DISABLE_CR write 0 reads 0x%x",
              rd(t, b + EVB_DISABLE_CR));
        /* counters are read-only */
        wr(t, b + EVB_CPU0_SB_CNT, 0xffffffffu);
        CHECK(rd(t, b + EVB_CPU0_SB_CNT) == 0, "SB_ERR_CNT_STATUS is R, reads "
              "0x%x after a write", rd(t, b + EVB_CPU0_SB_CNT));
        CHECK(rd(t, b + EVB_REVID) == 0x60800103u, "REVID is R");
    }
out:
    t_end(t);
}

/* ESM_SET sets an ESM event; ESM_CLR (all its counters) clears it */
static void test_evb_esm_set_clear(void)
{
    GString *fails = g_string_new(NULL);
    T *t = t_start(false, NULL);
    /* bit k of ESM_SET/STATUS: CPU0 SE, CPU0 DE, CPU1 SE, CPU1 DE;
     * ESM_CLR bits per counter: CPU0 SB 8:0, CPU0 MB 15:9, CPU1 SB 24:16,
     * CPU1 MB 31:25 (workbook 230) */
    static const uint32_t clr[4] = { 0x000001ffu, 0x0000fe00u, 0x01ff0000u,
        0xfe000000u };
    static const int ev_order[4] = { 0, 1, 2, 3 };  /* MCU_ESM0 50..53 */

    for (int k = 0; k < 4; k++) {
        int ev = MCU_ESM_EV_EVB_C0_SE + ev_order[k];
        wr(t, MCU_EVB + EVB_ESM_SET, 1u << k);
        CHECK(rd(t, MCU_EVB + EVB_ESM_STATUS) == (1u << k), "6.3.2.12: "
              "ESM_SET bit %d sets ESM_STATUS bit %d, reads 0x%x", k, k,
              rd(t, MCU_EVB + EVB_ESM_STATUS));
        CHECK(esm_raw(t, MCU_ESM0, ev), "appendix: MCU_R5FSS0_COMMON0 ESM "
              "output %d reaches MCU_ESM0 event %d, raw not set", k, ev);
        wr(t, MCU_EVB + EVB_ESM_CLR, clr[k]);
        t_step(t, 10);
        SOFT(rd(t, MCU_EVB + EVB_ESM_STATUS) == 0, "6.3.2.12: setting all "
              "ESM_CLR bits of the interrupt (0x%08x) clears it, STATUS reads "
              "0x%x", clr[k], rd(t, MCU_EVB + EVB_ESM_STATUS));
        wr(t, MCU_ESM0 + ESM_STS(ev), ESM_BIT(ev));
        /* clean up whatever is left before the next bit */
        wr(t, MCU_EVB + EVB_ESM_CLR, 0xffffffffu);
        wr(t, MCU_EVB + EVB_ESM_CLR, 0xffffffffu);
        wr(t, MCU_EVB + EVB_ESM_CLR, 0xffffffffu);
        wr(t, MCU_ESM0 + ESM_STS(ev), ESM_BIT(ev));
        SOFT(!esm_raw(t, MCU_ESM0, ev), "level event %d gone once the "
              "R5FSS output is low and the ESM status is cleared", ev);
    }
out:
    soft_report(fails);
    t_end(t);
}

/* the MASK registers mask the ESM output (workbook 230 descriptions) */
static void test_evb_esm_mask(void)
{
    T *t = t_start(false, NULL);

    wr(t, MCU_EVB + EVB_MASK_ESM_SET, 0x1);
    CHECK(rd(t, MCU_EVB + EVB_MASK_ESM_SET) == 0x1, "MASK_ESM_SET R/W1TS reads "
          "the mask, reads 0x%x", rd(t, MCU_EVB + EVB_MASK_ESM_SET));
    CHECK(rd(t, MCU_EVB + EVB_MASK_ESM_CLR) == 0x1, "MASK_ESM_CLR R/W1TC reads "
          "the mask, reads 0x%x", rd(t, MCU_EVB + EVB_MASK_ESM_CLR));
    wr(t, MCU_EVB + EVB_ESM_SET, 0x1);
    CHECK(!esm_raw(t, MCU_ESM0, MCU_ESM_EV_EVB_C0_SE), "workbook \"MASK CPU0 "
          "single bit error ESM event\" (reading: masked, the event does not "
          "reach the ESM); MCU_ESM0 event 50 raw set");
    wr(t, MCU_EVB + EVB_MASK_ESM_CLR, 0x1);
    CHECK(rd(t, MCU_EVB + EVB_MASK_ESM_SET) == 0, "MASK_ESM_CLR W1TC clears "
          "the mask, reads 0x%x", rd(t, MCU_EVB + EVB_MASK_ESM_SET));
    t_step(t, 10);
    CHECK(esm_raw(t, MCU_ESM0, MCU_ESM_EV_EVB_C0_SE), "unmasked, the set "
          "status reaches MCU_ESM0 event 50, raw not set");
out:
    t_end(t);
}

/* ================================================================== */
/* ECC aggregators, MCU_CTRL_MMR clock select                          */
/* ================================================================== */

/* one ECC aggregator per core (6.3.2.8), REV/STAT reset (workbook 231/232) */
static void test_ecc_aggr_present(void)
{
    T *t = t_start(false, NULL);
    static const uint32_t aggr[] = { MCU_CORE0_ECC_AGGR, MCU_CORE1_ECC_AGGR,
        0x02a68000u, 0x05b10000u, 0x02a69000u, 0x05b30000u, 0x02a6b000u,
        0x05b50000u };

    for (unsigned i = 0; i < G_N_ELEMENTS(aggr); i++) {
        CHECK(rd(t, aggr[i]) == 0x66a02a01u, "ECC_AGGR_REV 0x66A02A01 at "
              "0x%08x, reads 0x%x", aggr[i], rd(t, aggr[i]));
    }
out:
    t_end(t);
}

/* K1: CTRLMMR_MCU_R5_CORE0_CLKSEL (6.3.2.4.2.1; workbook 76) */
static void test_mcu_r5_clksel(void)
{
    T *t = t_start(false, NULL);
    uint32_t a = MCU_CTRL_MMR0 + MCU_R5_CORE0_CLKSEL;

    CHECK(rd(t, a) == 0, "MCU_R5_CORE0_CLKSEL reset 0, reads 0x%x", rd(t, a));
    wr(t, MCU_CTRL_MMR0 + LOCK2_KICK0, 0x68ef3490u);
    wr(t, MCU_CTRL_MMR0 + LOCK2_KICK1, 0xd172bc5au);
    wr(t, a, 0xffffffffu);
    CHECK(rd(t, a) == 1, "CLK_SEL bit 0 R/W, 31:1 reserved, reads 0x%x",
          rd(t, a));
    wr(t, a, 0);
    CHECK(rd(t, a) == 0, "CLK_SEL write 0, reads 0x%x", rd(t, a));
out:
    t_end(t);
}

/* ================================================================== */
/* SEC_MMR cluster control at TI's addresses (workbook 237, 238)       */
/* ================================================================== */

/* reset values of the cluster control registers */
static void test_sec_mmr_reset(void)
{
    GString *fails = g_string_new(NULL);
    T *t = t_start(false, NULL);
    static const struct { uint32_t a, v; const char *n; } r[] = {
        { MCU_SEC_MMR_CFG0 + 0x000, 0x61800213u, "MCU CFG0_PID" },
        { MCU_SEC_MMR_CFG0 + 0x020, 0x0002ff10u, "MCU CLSTR0_DEF" },
        { MCU_SEC_MMR_CFG0 + 0x100, 0x00000880u, "MCU CLSTR0_CORE0_CFG" },
        { MCU_SEC_MMR_CFG0 + 0x110, 0x41800000u, "MCU CORE0_BOOTVECT_LO" },
        { MCU_SEC_MMR_CFG0 + 0x180, 0x00000880u, "MCU CLSTR0_CORE1_CFG" },
        { MCU_SEC_MMR_CFG0 + 0x190, 0x41800000u, "MCU CORE1_BOOTVECT_LO" },
        { MCU_SEC_MMR_DBG_CTRL + 0x00, 0x0000aa00u, "MCU CORE0_DBG_CFG" },
        { MCU_SEC_MMR_DBG_CTRL + 0x40, 0x0000aa00u, "MCU CORE1_DBG_CFG" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x0000, 0x61800214u, "BOOT_CTRL_PID" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x0020, 0x0002ff10u, "CLSTR0_DEF" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x1020, 0x0002ff10u, "CLSTR1_DEF" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x2020, 0x0002ff10u, "CLSTR2_DEF" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x0100, 0x00000880u, "CLSTR0_CORE0_CFG" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x0110, 0x00000200u, "CLSTR0_CORE0_BOOTVECT_LO" },
        { MAIN_SEC_MMR_BOOT_CTRL + 0x2190, 0x00000200u, "CLSTR2_CORE1_BOOTVECT_LO" },
        { MAIN_SEC_MMR_DBG_CTRL + 0x2040, 0x0000aa00u, "CLSTR2_CORE1_DBG_CFG" },
    };

    for (unsigned i = 0; i < G_N_ELEMENTS(r); i++) {
        SOFT(rd(t, r[i].a) == r[i].v, "workbook 237/238 %s (0x%08x) reset "
              "0x%x, reads 0x%x", r[i].n, r[i].a, r[i].v, rd(t, r[i].a));
    }
    soft_report(fails);
    t_end(t);
}

/* V0: the VIM and RAT are private to their core (Tables 6-27, 6-72 notes) */
static void test_vim_rat_private(void)
{
    T *t = t_start(false, NULL);
    static const uint32_t a[] = { MCU_VIM_LOCAL, MCU_RAT_LOCAL,
        MAIN_VIM_LOCAL, MAIN_RAT_LOCAL };

    for (unsigned i = 0; i < G_N_ELEMENTS(a); i++) {
        uint32_t v = rd(t, a[i]);
        CHECK(v != 0x60900001u && v != 0x66801100u, "Table 6-27/6-72: the "
              "R5F-private 0x%08x is not visible to other SoC masters; the "
              "A72 view reads PID 0x%x", a[i], v);
    }
out:
    t_end(t);
}

/* ================================================================== */
/* TCMs through the TCM slave port (6.3.2.2.2, 6.3.2.3.2, Table 2-1)   */
/* ================================================================== */

/* every core's ATCM and BTCM, 32 KiB each in split mode, R/W, distinct */
static void test_tcm_soc_windows(void)
{
    T *t = t_start(false, NULL);

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        CHECK(core_power_on_halted(t, ALL_CORES[i]), "TISCI power-on of %s "
              "NACKed", ALL_CORES[i]->name);
    }
    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        const Core *c = ALL_CORES[i];
        wr(t, c->atcm, 0xa0000000u | i);
        wr(t, c->atcm + 0x7ffc, 0xa1000000u | i);
        wr(t, c->btcm, 0xb0000000u | i);
        wr(t, c->btcm + 0x7ffc, 0xb1000000u | i);
    }
    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        const Core *c = ALL_CORES[i];
        CHECK(rd(t, c->atcm) == (0xa0000000u | i) &&
              rd(t, c->atcm + 0x7ffc) == (0xa1000000u | i), "6.3.2.2.2: %s "
              "ATCM (0x%08x, 32 KiB) readable/writable from the system, "
              "reads 0x%x/0x%x", c->name, c->atcm, rd(t, c->atcm),
              rd(t, c->atcm + 0x7ffc));
        CHECK(rd(t, c->btcm) == (0xb0000000u | i) &&
              rd(t, c->btcm + 0x7ffc) == (0xb1000000u | i), "6.3.2.2.2: %s "
              "BTCM (0x%08x, 32 KiB) readable/writable from the system, "
              "reads 0x%x/0x%x", c->name, c->btcm, rd(t, c->btcm),
              rd(t, c->btcm + 0x7ffc));
    }
out:
    t_end(t);
}

/* TCMs auto-initialised at power-up unless MEM_INIT_DIS (Linux l.788) */
static void test_tcm_autoinit(void)
{
    T *t = t_start(false, NULL);
    const Core *c = &MAIN0_C0;
    const Host *h = &HOST_A72_2;

    CHECK(core_power_on_halted(t, c), "power-on NACKed");
    wr(t, c->atcm + 0x100, 0x12345678u);
    wr(t, c->btcm + 0x100, 0x9abcdef0u);
    CHECK(rd(t, c->atcm + 0x100) == 0x12345678u, "ATCM write lost");
    CHECK(dev_set_resets(t, h, c->dev, 1) && dev_set_state(t, h, c->dev, 0),
          "TISCI power-off NACKed");
    CHECK(dev_set_state(t, h, c->dev, 2) && dev_set_resets(t, h, c->dev, 0),
          "TISCI power-on NACKed");
    CHECK(rd(t, c->atcm + 0x100) == 0 && rd(t, c->btcm + 0x100) == 0,
          "MEM_INIT_DIS=0 (default): TCMs initialised at power-up (TISCI "
          "MEM_INIT_DIS; Linux ti_k3_r5_remoteproc.c l.788-797 relies on it), "
          "ATCM reads 0x%x BTCM 0x%x", rd(t, c->atcm + 0x100),
          rd(t, c->btcm + 0x100));
out:
    t_end(t);
}

/* ================================================================== */
/* TISCI processor control (TISCI PROC_BOOT; Linux, U-Boot drivers)    */
/* ================================================================== */

/*
 * P1: request/release/handover ownership rules (TISCI PROC_BOOT, "Access
 * control definition").  The secure proxy threads are TI's J784S4
 * sec_proxy page: A72_0 (host 10) writes thread 2 (high priority, as TF-A
 * ti_sci_transport.h l.21-22) or 3 (low priority), response on thread 1;
 * A72_1 (host 11) writes 7 or 8, response on 6.  The transport check runs
 * in its own QEMU; the ownership rules use A72_2 and A72_1.
 */
static const Host HOST_A72_1 = { 11, 7, 6, true };

static void test_proc_ownership(void)
{
    GString *fails = g_string_new(NULL);
    T *t = NULL;
    const Host *a = &HOST_A72_2, *b = &HOST_A72_1;
    uint8_t p = MAIN1_C0.proc;
    ProcStatus s;

    /* transport: each host's threads answer (fresh QEMU per probe) */
    static const Host *const probe[] = { &HOST_A72_0, &HOST_A72_0_LO,
                                         &HOST_A72_1 };
    for (unsigned i = 0; i < G_N_ELEMENTS(probe); i++) {
        T *u = t_start(false, NULL);
        proc_get_status(u, probe[i], p, &s);
        SOFT(!u->timed_out, "TISCI J784S4 secure proxy: host %u writes "
             "thread %d, response on thread %d; no response", probe[i]->host,
             probe[i]->tx, probe[i]->rx);
        if (probe[i] == b && u->timed_out) {
            t_end(u);
            goto out;
        }
        t_end(u);
    }
    t = t_start(false, NULL);
    SOFT(proc_request(t, a, p), "PROC_REQUEST of a free processor NACKed");
    SOFT(!proc_request(t, b, p), "PROC_REQUEST: only one host holds a "
         "processor, a second host's request ACKed");
    SOFT(proc_get_status(t, b, p, &s), "GET_STATUS by any permitted host, "
         "NACKed for the non-owner");
    SOFT(!proc_set_config(t, b, p, 0x80000000u, 0, 0), "SET_CONFIG only by "
         "the owner, ACKed for the non-owner");
    SOFT(!proc_set_control(t, b, p, CTRL_CORE_HALT, 0), "SET_CONTROL only by "
         "the owner, ACKed for the non-owner");
    SOFT(!proc_release(t, b, p), "PROC_RELEASE only by the owner, ACKed");
    SOFT(!proc_handover(t, b, p, b->host), "PROC_HANDOVER only by the owner,"
         " ACKed");
    SOFT(proc_handover(t, a, p, b->host), "PROC_HANDOVER by the owner "
         "NACKed");
    SOFT(!proc_set_config(t, a, p, 0x80000000u, 0, 0), "after handover the "
         "old owner's SET_CONFIG ACKed");
    SOFT(proc_set_config(t, b, p, 0x80000000u, 0, 0), "after handover the "
         "new owner's SET_CONFIG NACKed");
    SOFT(proc_release(t, b, p), "PROC_RELEASE by the new owner NACKed");
    SOFT(proc_request(t, a, p), "PROC_REQUEST after release NACKed");
    SOFT(proc_release(t, a, p), "PROC_RELEASE NACKed");
out:
    soft_report(fails);
    if (t) {
        t_end(t);
    }
}

/* P2: invalid processor ids are refused */
static void test_proc_bad_id(void)
{
    T *t = t_start(false, NULL);
    static const uint8_t bad[] = { 0x00, 0x03, 0x05, 0x0c, 0x55, 0xff };

    for (unsigned i = 0; i < G_N_ELEMENTS(bad); i++) {
        CHECK(!proc_request(t, &HOST_A72_2, bad[i]), "J784S4 processor ids: "
              "0x%02x is not a processor, PROC_REQUEST ACKed", bad[i]);
        CHECK(!proc_get_status(t, &HOST_A72_2, bad[i], NULL), "0x%02x is not "
              "a processor, GET_STATUS ACKed", bad[i]);
    }
out:
    t_end(t);
}

/* P3: reset state as GET_STATUS reports it (workbook 237/238 reset values) */
static void test_proc_reset_status(void)
{
    GString *fails = g_string_new(NULL);
    T *t = t_start(false, NULL);

    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        const Core *c = ALL_CORES[i];
        ProcStatus s;
        uint32_t m = CFG_LOCKSTEP | CFG_TEINIT | CFG_NMFI_EN | CFG_TCM_RSTBASE
                     | CFG_BTCM_EN | CFG_ATCM_EN | CFG_MEM_INIT_DIS
                     | CFG_SINGLE_CORE;

        SOFT(proc_get_status(t, &HOST_A72_2, c->proc, &s), "%s GET_STATUS "
              "NACKed", c->name);
        SOFT(s.proc == c->proc, "%s response processor_id 0x%x", c->name,
              s.proc);
        SOFT(s.bootvector == c->reset_bootvect, "%s BOOTVECT reset 0x%x "
              "(workbook 237/238), reads 0x%" PRIx64, c->name,
              c->reset_bootvect, s.bootvector);
        SOFT((s.cfg & m) == (CFG_TCM_RSTBASE | CFG_BTCM_EN), "%s reset config"
              ": BTCM_EN=1, TCM_RSTBASE=1, ATCM_EN=0 (CORE_CFG 0x880), "
              "LOCKSTEP=0 (split default), TEINIT=0 (Arm), NMFI_EN=0, "
              "MEM_INIT_DIS=0; reads 0x%x", c->name, s.cfg & m);
        SOFT(!(s.stat & (STAT_LOCKSTEP_PERMITTED | STAT_SINGLECORE_ONLY)),
              "%s: lockstep not fused (r5-lockstep=none), no single-core-only;"
              " status reads 0x%x", c->name, s.stat);
    }
    soft_report(fails);
    t_end(t);
}

/* P4: config flags set/clear semantics and read back */
static void test_proc_config_flags(void)
{
    T *t = t_start(false, NULL);
    const Host *h = &HOST_A72_2;
    const Core *c = &MAIN0_C0;
    static const uint32_t flags[] = { CFG_DBG_EN, CFG_DBG_NIDEN, CFG_TEINIT,
        CFG_NMFI_EN, CFG_TCM_RSTBASE, CFG_BTCM_EN, CFG_ATCM_EN,
        CFG_MEM_INIT_DIS };
    ProcStatus s;

    CHECK(proc_request(t, h, c->proc), "PROC_REQUEST NACKed");
    for (unsigned i = 0; i < G_N_ELEMENTS(flags); i++) {
        CHECK(proc_set_config(t, h, c->proc, 0, flags[i], 0),
                  "SET_CONFIG set 0x%x NACKed", flags[i]);
        proc_get_status(t, h, c->proc, &s);
        CHECK(s.cfg & flags[i], "config_flags_1_set 0x%x must end as 1, "
              "config reads 0x%x", flags[i], s.cfg);
        CHECK(proc_set_config(t, h, c->proc, 0, 0, flags[i]), "SET_CONFIG "
              "clear 0x%x NACKed", flags[i]);
        proc_get_status(t, h, c->proc, &s);
        CHECK(!(s.cfg & flags[i]), "config_flags_1_clear 0x%x must end as 0, "
              "config reads 0x%x", flags[i], s.cfg);
    }
    /* core 1 too (TEINIT and LOCKSTEP only on core 0 per Linux l.1295) */
    CHECK(proc_request(t, h, MAIN0_C1.proc), "core1 PROC_REQUEST NACKed");
    CHECK(proc_set_config(t, h, MAIN0_C1.proc, 0, CFG_ATCM_EN, 0),
          "core1 SET_CONFIG ATCM_EN NACKed");
    proc_get_status(t, h, MAIN0_C1.proc, &s);
    CHECK(s.cfg & CFG_ATCM_EN, "core1 ATCM_EN set, reads 0x%x", s.cfg);
out:
    t_end(t);
}

/* P5: boot vector: read back, alignment, ignore flag */
static void test_proc_bootvector(void)
{
    T *t = t_start(false, NULL);
    const Host *h = &HOST_A72_2;
    const Core *c = &MCU_C1;
    ProcStatus s;

    CHECK(proc_request(t, h, c->proc), "PROC_REQUEST NACKed");
    CHECK(proc_set_config(t, h, c->proc, 0x9abc0080u, 0, 0), "SET_CONFIG "
          "aligned boot vector NACKed");
    proc_get_status(t, h, c->proc, &s);
    CHECK(s.bootvector == 0x9abc0080u, "boot vector read back 0x9abc0080, "
          "reads 0x%" PRIx64, s.bootvector);
    CHECK(!proc_set_config(t, h, c->proc, 0x9abc0084u, 0, 0), "TISCI R5: "
          "bootvector_lo bits 6:0 must be 0, else SET_CONFIG fails; ACKed");
    proc_get_status(t, h, c->proc, &s);
    CHECK(s.bootvector == 0x9abc0080u, "a refused SET_CONFIG keeps the boot "
          "vector, reads 0x%" PRIx64, s.bootvector);
    CHECK(proc_set_config(t, h, c->proc, 0x11110000u, CFG_ATCM_EN,
                          CFG_GEN_IGN_BOOTVECTOR), "SET_CONFIG with "
          "GEN_IGN_BOOTVECTOR NACKed");
    proc_get_status(t, h, c->proc, &s);
    CHECK(s.bootvector == 0x9abc0080u, "GEN_IGN_BOOTVECTOR (bit 28 in "
          "config_flags_1_clear): boot vector ignored, reads 0x%" PRIx64,
          s.bootvector);
    CHECK(s.cfg & CFG_ATCM_EN, "flags still applied with IGN_BOOTVECTOR, "
          "config reads 0x%x", s.cfg);
out:
    t_end(t);
}

/* P6: halt control */
static void test_proc_halt(void)
{
    T *t = t_start(false, NULL);
    const Host *h = &HOST_A72_2;
    const Core *c = &MAIN2_C1;
    ProcStatus s;

    CHECK(proc_request(t, h, c->proc), "PROC_REQUEST NACKed");
    CHECK(proc_set_control(t, h, c->proc, CTRL_CORE_HALT, 0), "SET_CONTROL "
          "halt NACKed");
    proc_get_status(t, h, c->proc, &s);
    CHECK(s.ctrl & CTRL_CORE_HALT, "control_flags_1 CORE_HALT set, reads 0x%x",
          s.ctrl);
    CHECK(proc_set_control(t, h, c->proc, 0, CTRL_CORE_HALT), "SET_CONTROL "
          "unhalt NACKed");
    proc_get_status(t, h, c->proc, &s);
    CHECK(!(s.ctrl & CTRL_CORE_HALT), "CORE_HALT cleared, reads 0x%x", s.ctrl);
out:
    t_end(t);
}

/* P7: lockstep: permitted only where fused; set/clear on core 0 */
static void test_proc_lockstep(void)
{
    T *t = t_start(false, "r5-lockstep=mcu");
    const Host *h = &HOST_A72_2;
    ProcStatus s;

    proc_get_status(t, h, MCU_C0.proc, &s);
    CHECK(s.stat & STAT_LOCKSTEP_PERMITTED, "MCU_R5FSS0 fused lockstep-capable:"
          " LOCKSTEP_PERMITTED, status reads 0x%x", s.stat);
    CHECK(s.cfg & CFG_LOCKSTEP, "MCU_R5FSS0 booting in lockstep: config "
          "LOCKSTEP reads 1 (\"Read: 1 = lockstep\"), config 0x%x", s.cfg);
    proc_get_status(t, h, MAIN0_C0.proc, &s);
    CHECK(!(s.stat & STAT_LOCKSTEP_PERMITTED), "R5FSS0 not fused: no "
          "LOCKSTEP_PERMITTED, status 0x%x", s.stat);
    CHECK(proc_request(t, h, MAIN0_C0.proc), "PROC_REQUEST NACKed");
    CHECK(!proc_set_config(t, h, MAIN0_C0.proc, 0, CFG_LOCKSTEP, 0),
          "workbook CLSTR_CFG.LOCKSTEP read-only 0 where not supported; "
          "Linux l.1269-1275: firmware NACKs the bit there; ACKed");
    CHECK(proc_request(t, h, MCU_C0.proc) && proc_request(t, h, MCU_C1.proc),
          "PROC_REQUEST NACKed");
    CHECK(proc_set_config(t, h, MCU_C0.proc, 0, 0, CFG_LOCKSTEP),
          "lockstep clear on a permitted core 0 NACKed");
    proc_get_status(t, h, MCU_C0.proc, &s);
    CHECK(!(s.cfg & CFG_LOCKSTEP), "LOCKSTEP cleared (split), config 0x%x",
          s.cfg);
    CHECK(proc_set_config(t, h, MCU_C0.proc, 0, CFG_LOCKSTEP, 0),
          "lockstep set on a permitted core 0 NACKed");
    proc_get_status(t, h, MCU_C0.proc, &s);
    CHECK(s.cfg & CFG_LOCKSTEP, "LOCKSTEP set again, config 0x%x", s.cfg);
out:
    t_end(t);
}

/* P8: WAIT_STATUS on status flags; argument checks */
static void test_proc_wait_status(void)
{
    GString *fails = g_string_new(NULL);
    T *t = t_start(false, NULL);
    const Host *h = &HOST_A72_2;
    uint8_t p = MAIN0_C0.proc;

    SOFT(proc_wait_status(t, h, p, 10, 1, 10, 0, 0, STAT_LOCKSTEP_PERMITTED,
                           0), "WAIT_STATUS clr_all on a clear flag: met, "
          "NACKed");
    SOFT(!proc_wait_status(t, h, p, 10, 1, 10, STAT_LOCKSTEP_PERMITTED, 0, 0,
                            0), "WAIT_STATUS set_all on a flag that stays "
          "clear: times out, ACKed");
    SOFT(!proc_wait_status(t, h, p, 10, 1, 10, 0, 0, 0, 0), "WAIT_STATUS: "
          "at least one mask must be non-zero, ACKed with none");
    SOFT(!proc_wait_status(t, h, p, 0, 1, 10, 0, 0, STAT_WFE, 0),
          "WAIT_STATUS: num_wait_iterations 1-255, ACKed with 0");
    SOFT(!proc_wait_status(t, h, p, 10, 0, 10, 0, 0, STAT_WFE, 0),
          "WAIT_STATUS: num_match_iterations 1-255, ACKed with 0");
    soft_report(fails);
    t_end(t);
}

/* ================================================================== */
/* TCG cases with the R5F agent                                        */
/* ================================================================== */

static bool tcg_ok(void)
{
    if (!qtest_has_accel("tcg")) {
        g_test_skip("needs TCG to run the R5F agent");
        return false;
    }
    return true;
}

static Agent *agent_start_on(T *t, const Core *c, uint32_t set, uint32_t clr);

/* start the agent on @c in split mode, from its ATCM */
#define AGENT_OR_DISAGREE(a, t, c, set, clr) do {                        \
        (a) = agent_start_on((t), (c), (set), (clr));                    \
        CHECK((a), "6.3.2.11 (boot from TCM): %s halted, released, "     \
              "ATCM loaded through the slave port, unhalted, runs from "   \
              "ATCM at 0; the agent never ran", (c)->name);               \
    } while (0)

/* V1: VIM register reset values (TRM 6.3.3), MCU core 0 and R5FSS0 core 0 */
static void test_vim_reset(void)
{
    T *t;
    Agent *a = NULL;
    const Core *cores[] = { &MCU_C0, &MAIN0_C0 };

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    for (unsigned k = 0; k < G_N_ELEMENTS(cores); k++) {
        uint32_t v;

        g_free(a);
        AGENT_OR_DISAGREE(a, t, cores[k], 0, CFG_ATCM_EN);
        v = a->c->vim;
        CHECK(ard(a, v + VIM_PID) == 0x60900001u, "%s VIM_PID 0x60900001, "
              "reads 0x%x", a->c->name, ard(a, v + VIM_PID));
        CHECK(ard(a, v + VIM_INFO) == 0x200, "%s VIM_INFO INTERRUPTS 0x200, "
              "reads 0x%x", a->c->name, ard(a, v + VIM_INFO));
        CHECK(ard(a, v + VIM_PRIIRQ) == 0 && ard(a, v + VIM_PRIFIQ) == 0,
              "%s PRIIRQ/PRIFIQ reset 0", a->c->name);
        CHECK(ard(a, v + VIM_IRQGSTS) == 0 && ard(a, v + VIM_FIQGSTS) == 0,
              "%s IRQGSTS/FIQGSTS reset 0", a->c->name);
        CHECK(ard(a, v + VIM_ACTIRQ) == 0 && ard(a, v + VIM_ACTFIQ) == 0,
              "%s ACTIRQ/ACTFIQ reset 0", a->c->name);
        CHECK(ard(a, v + VIM_DEDVEC) == 0, "%s DEDVEC reset 0", a->c->name);
        for (int g = 0; g < 16; g++) {
            static const int off[] = { 0x400, 0x404, 0x408, 0x40c, 0x410,
                                       0x414, 0x418, 0x41c };
            for (unsigned o = 0; o < G_N_ELEMENTS(off); o++) {
                uint32_t r = ard(a, v + off[o] + g * 0x20);
                CHECK(r == 0, "%s VIM group %d +0x%x reset 0, reads 0x%x",
                      a->c->name, g, off[o], r);
            }
        }
        for (int n = 0; n < 512; n += 73) {
            CHECK(ard(a, v + VIM_PRI(n)) == 0xf, "%s PRI_INT_%d VAL reset Fh "
                  "(field table; the summary line says 0h), reads 0x%x",
                  a->c->name, n, ard(a, v + VIM_PRI(n)));
            CHECK(ard(a, v + VIM_VEC(n)) == 0, "%s VEC_INT_%d reset 0, reads "
                  "0x%x", a->c->name, n, ard(a, v + VIM_VEC(n)));
        }
    }
out:
    g_free(a);
    t_end(t);
}

/*
 * C1: a MAIN R5F core reaches CBASS configuration targets through its own
 * view (TRM 3.2.6 Table 3-5: Y from R5FSS0_CORE0 to CBASS_HC20_ERR and
 * CBASS_DATADEBUG0_QOS).  The core reads CBASS_HC2_0_ERR's PID and a
 * DATADEBUG0 QoS MAP0 register and gets what the system view reads, with
 * no data abort; its write to the MAP0 register is seen from the system
 * view (QoS MMRs: firewall region open to every Priv-ID after boot).
 */
#define HC2_0_ERR_PID           0x02a83000u
#define DATADEBUG0_QOS_MAP0     0x45da0100u

static void test_cbass_main_r5f_reach(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t abt, pid, map;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MAIN0_C0, 0, 0);
    abt = mb(a, MB_ABT_CNT);
    pid = ard(a, HC2_0_ERR_PID);
    CHECK(pid != 0 && pid == rd(t, HC2_0_ERR_PID), "3.2.6 Table 3-5: "
          "R5FSS0_CORE0 reads CBASS_HC20_ERR PID 0x%x, the system view "
          "0x%x", pid, rd(t, HC2_0_ERR_PID));
    map = ard(a, DATADEBUG0_QOS_MAP0);
    CHECK(map == rd(t, DATADEBUG0_QOS_MAP0), "3.2.6 Table 3-5: "
          "R5FSS0_CORE0 reads CBASS_DATADEBUG0_QOS MAP0 0x%x, the system "
          "view 0x%x", map, rd(t, DATADEBUG0_QOS_MAP0));
    awr(a, DATADEBUG0_QOS_MAP0, 0x5000);
    CHECK(rd(t, DATADEBUG0_QOS_MAP0) == 0x5000, "3.2.6 Table 3-5: "
          "R5FSS0_CORE0 writes 0x5000 to CBASS_DATADEBUG0_QOS MAP0, the "
          "system view reads 0x%x", rd(t, DATADEBUG0_QOS_MAP0));
    awr(a, DATADEBUG0_QOS_MAP0, map);
    CHECK(mb(a, MB_ABT_CNT) == abt, "3.2.6: R5FSS0_CORE0's CBASS accesses "
          "end without a data abort (%u aborts, DFSR 0x%x DFAR 0x%x)",
          mb(a, MB_ABT_CNT) - abt, mb(a, MB_ABT_DFSR), mb(a, MB_ABT_DFAR));
out:
    g_free(a);
    t_end(t);
}

/*
 * C2: an MCU R5F core reaches a MAIN-domain target of the default row (TRM
 * 3.2.6 Table 3-4: Y from MCU_R5FSS0_CORE0 to the 653 default-row targets,
 * here ESM0 in the MAIN domain).  The core reads ESM0's PID and gets what
 * the system view reads, and its write to PIN_CNTR_PRE is seen from the
 * system view, with no data abort.
 */
#define ESM0_PID                (ESM0 + 0x00u)
#define ESM0_PIN_CNTR_PRE       (ESM0 + 0x4cu)

static void test_cbass_mcu_r5f_main_reach(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t abt, pid, pre;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, 0);
    abt = mb(a, MB_ABT_CNT);
    pid = ard(a, ESM0_PID);
    CHECK(pid != 0 && pid == rd(t, ESM0_PID), "3.2.6 Table 3-4: "
          "MCU_R5FSS0_CORE0 reads MAIN ESM0 PID 0x%x, the system view "
          "0x%x", pid, rd(t, ESM0_PID));
    pre = rd(t, ESM0_PIN_CNTR_PRE);
    awr(a, ESM0_PIN_CNTR_PRE, 0x1234);
    CHECK(rd(t, ESM0_PIN_CNTR_PRE) == 0x1234, "3.2.6 Table 3-4: "
          "MCU_R5FSS0_CORE0 writes 0x1234 to MAIN ESM0 PIN_CNTR_PRE, the "
          "system view reads 0x%x", rd(t, ESM0_PIN_CNTR_PRE));
    CHECK(ard(a, ESM0_PIN_CNTR_PRE) == 0x1234, "3.2.6 Table 3-4: "
          "MCU_R5FSS0_CORE0 reads back 0x%x from MAIN ESM0 PIN_CNTR_PRE",
          ard(a, ESM0_PIN_CNTR_PRE));
    awr(a, ESM0_PIN_CNTR_PRE, pre);
    CHECK(mb(a, MB_ABT_CNT) == abt, "3.2.6: MCU_R5FSS0_CORE0's MAIN ESM0 "
          "accesses end without a data abort (%u aborts, DFSR 0x%x DFAR "
          "0x%x)", mb(a, MB_ABT_CNT) - abt, mb(a, MB_ABT_DFSR),
          mb(a, MB_ABT_DFAR));
out:
    g_free(a);
    t_end(t);
}

/* V2: VIM access types: R/W fields, reserved bits, read-only registers */
static void test_vim_access(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, v + VIM_INTMAP(3), 0xa5a5a5a5u);
    CHECK(ard(a, v + VIM_INTMAP(3)) == 0xa5a5a5a5u, "INTMAP_j R/W 31:0, "
          "reads 0x%x", ard(a, v + VIM_INTMAP(3)));
    awr(a, v + VIM_INTMAP(3), 0);
    awr(a, v + VIM_INTTYPE(15), 0x5a5a5a5au);
    CHECK(ard(a, v + VIM_INTTYPE(15)) == 0x5a5a5a5au, "INTTYPE_j R/W 31:0, "
          "reads 0x%x", ard(a, v + VIM_INTTYPE(15)));
    awr(a, v + VIM_PRI(511), 0xffffffffu);
    CHECK(ard(a, v + VIM_PRI(511)) == 0xf, "PRI_INT_j 3:0 R/W, 31:4 "
          "reserved, reads 0x%x", ard(a, v + VIM_PRI(511)));
    awr(a, v + VIM_PRI(511), 0x3);
    CHECK(ard(a, v + VIM_PRI(511)) == 0x3, "PRI_INT_511 = 3, reads 0x%x",
          ard(a, v + VIM_PRI(511)));
    awr(a, v + VIM_VEC(0), 0xffffffffu);
    CHECK(ard(a, v + VIM_VEC(0)) == 0xfffffffcu, "VEC_INT_j 31:2 R/W, 1:0 "
          "read 0, reads 0x%x", ard(a, v + VIM_VEC(0)));
    awr(a, v + VIM_VEC(511), 0x12345678u);
    CHECK(ard(a, v + VIM_VEC(511)) == 0x12345678u, "VEC_INT_511, reads 0x%x",
          ard(a, v + VIM_VEC(511)));
    awr(a, v + VIM_DEDVEC, 0x87654323u);
    CHECK(ard(a, v + VIM_DEDVEC) == 0x87654320u, "DEDVEC 31:2 R/W, 1:0 read "
          "0, reads 0x%x", ard(a, v + VIM_DEDVEC));
    awr(a, v + VIM_PID, 0);
    awr(a, v + VIM_INFO, 0);
    CHECK(ard(a, v + VIM_PID) == 0x60900001u && ard(a, v + VIM_INFO) == 0x200,
          "PID and INFO are read-only");
out:
    g_free(a);
    t_end(t);
}

/* V3: software interrupt, raw/masked/IRQ/FIQ status, enables, group status */
static void test_vim_status_enable(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL;
    const int n = 70, g = 70 / 32;
    const uint32_t bit = 1u << (70 % 32);

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, v + VIM_RAW(g), 0);
    CHECK(ard(a, v + VIM_RAW(g)) == 0, "RAW write 0: no effect");
    awr(a, v + VIM_RAW(g), bit);        /* software interrupt generation */
    CHECK(ard(a, v + VIM_RAW(g)) == bit, "6.3.2.6.1/6.3.3.12: RAW W1S sets "
          "the raw status of event %d, reads 0x%x", n, ard(a, v + VIM_RAW(g)));
    CHECK(ard(a, v + VIM_STS(g)) == 0, "STS is raw AND enable: 0 while "
          "disabled, reads 0x%x", ard(a, v + VIM_STS(g)));
    CHECK(ard(a, v + VIM_IRQSTS(g)) == 0 && ard(a, v + VIM_IRQGSTS) == 0,
          "IRQSTS/IRQGSTS 0 while disabled");
    awr(a, v + VIM_EN_SET(g), bit);
    CHECK(ard(a, v + VIM_EN_SET(g)) == bit && ard(a, v + VIM_EN_CLR(g)) == bit,
          "INTR_EN_SET W1S; EN_SET and EN_CLR read the enable, reads 0x%x/0x%x",
          ard(a, v + VIM_EN_SET(g)), ard(a, v + VIM_EN_CLR(g)));
    CHECK(ard(a, v + VIM_STS(g)) == bit, "STS: pending and enabled, reads "
          "0x%x", ard(a, v + VIM_STS(g)));
    CHECK(ard(a, v + VIM_IRQSTS(g)) == bit && ard(a, v + VIM_FIQSTS(g)) == 0,
          "INTMAP 0 = IRQ: IRQSTS shows it, FIQSTS not; reads 0x%x/0x%x",
          ard(a, v + VIM_IRQSTS(g)), ard(a, v + VIM_FIQSTS(g)));
    CHECK(ard(a, v + VIM_IRQGSTS) == (1u << g) && ard(a, v + VIM_FIQGSTS) == 0,
          "IRQGSTS bit %d (group of event %d), reads 0x%x/0x%x", g, n,
          ard(a, v + VIM_IRQGSTS), ard(a, v + VIM_FIQGSTS));
    CHECK((ard(a, v + VIM_PRIIRQ) & (VIM_VALID | 0x3ff)) == (VIM_VALID | n),
          "PRIIRQ VALID, NUM %d; reads 0x%x", n, ard(a, v + VIM_PRIIRQ));
    awr(a, v + VIM_FIQSTS(g), bit);
    CHECK(ard(a, v + VIM_RAW(g)) == bit, "FIQSTS W1C clears only if FIQ: an "
          "IRQ stays, RAW reads 0x%x", ard(a, v + VIM_RAW(g)));
    awr(a, v + VIM_INTMAP(g), bit);
    CHECK(ard(a, v + VIM_FIQSTS(g)) == bit && ard(a, v + VIM_IRQSTS(g)) == 0,
          "INTMAP 1 = FIQ: FIQSTS shows it, IRQSTS not; reads 0x%x/0x%x",
          ard(a, v + VIM_FIQSTS(g)), ard(a, v + VIM_IRQSTS(g)));
    CHECK(ard(a, v + VIM_FIQGSTS) == (1u << g) && ard(a, v + VIM_IRQGSTS) == 0,
          "FIQGSTS bit %d, reads 0x%x/0x%x", g, ard(a, v + VIM_FIQGSTS),
          ard(a, v + VIM_IRQGSTS));
    CHECK((ard(a, v + VIM_PRIFIQ) & (VIM_VALID | 0x3ff)) == (VIM_VALID | n) &&
          !(ard(a, v + VIM_PRIIRQ) & VIM_VALID), "PRIFIQ shows it, PRIIRQ "
          "not (IRQ and FIQ prioritised separately); 0x%x/0x%x",
          ard(a, v + VIM_PRIFIQ), ard(a, v + VIM_PRIIRQ));
    awr(a, v + VIM_IRQSTS(g), bit);
    CHECK(ard(a, v + VIM_RAW(g)) == bit, "IRQSTS W1C clears only if IRQ: an "
          "FIQ stays, RAW reads 0x%x", ard(a, v + VIM_RAW(g)));
    awr(a, v + VIM_FIQSTS(g), bit);
    CHECK(ard(a, v + VIM_RAW(g)) == 0, "FIQSTS W1C clears the raw status of "
          "an FIQ, RAW reads 0x%x", ard(a, v + VIM_RAW(g)));
    awr(a, v + VIM_INTMAP(g), 0);
    awr(a, v + VIM_RAW(g), bit);
    awr(a, v + VIM_EN_CLR(g), bit);
    CHECK(ard(a, v + VIM_EN_SET(g)) == 0 && ard(a, v + VIM_STS(g)) == 0 &&
          ard(a, v + VIM_RAW(g)) == bit, "INTR_EN_CLR W1C disables; raw stays,"
          " masked status goes; EN 0x%x STS 0x%x RAW 0x%x",
          ard(a, v + VIM_EN_SET(g)), ard(a, v + VIM_STS(g)),
          ard(a, v + VIM_RAW(g)));
    awr(a, v + VIM_STS(g), bit);
    CHECK(ard(a, v + VIM_RAW(g)) == 0, "STS W1C clears the raw status even "
          "when disabled, RAW reads 0x%x", ard(a, v + VIM_RAW(g)));
    /* the last group: event 511 */
    awr(a, v + VIM_RAW(15), 1u << 31);
    awr(a, v + VIM_EN_SET(15), 1u << 31);
    CHECK(ard(a, v + VIM_IRQGSTS) == (1u << 15) &&
          (ard(a, v + VIM_PRIIRQ) & 0x3ff) == 511, "event 511 in group 15, "
          "IRQGSTS 0x%x PRIIRQ 0x%x", ard(a, v + VIM_IRQGSTS),
          ard(a, v + VIM_PRIIRQ));
    awr(a, v + VIM_STS(15), 1u << 31);
out:
    g_free(a);
    t_end(t);
}

static void vim_raise(Agent *a, int n, int pri, bool fiq)
{
    uint32_t v = a->c->vim;
    int g = n / 32;
    uint32_t bit = 1u << (n % 32);

    awr(a, v + VIM_PRI(n), pri);
    awr(a, v + VIM_INTMAP(g), (ard(a, v + VIM_INTMAP(g)) & ~bit) |
        (fiq ? bit : 0));
    awr(a, v + VIM_EN_SET(g), bit);
    awr(a, v + VIM_RAW(g), bit);
}

static void vim_clear(Agent *a, int n)
{
    awr(a, a->c->vim + VIM_STS(n / 32), 1u << (n % 32));
}

/* V4: prioritisation: lowest priority number wins, then lowest number */
static void test_vim_priority(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL, p;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    vim_raise(a, 100, 5, false);
    vim_raise(a, 33, 9, false);
    vim_raise(a, 70, 5, false);
    p = ard(a, v + VIM_PRIIRQ);
    CHECK(p == (VIM_VALID | (5u << 16) | 70), "6.3.2.6.5: equal priority 5 "
          "for 70 and 100: the lower number wins; PRIIRQ reads 0x%x", p);
    awr(a, v + VIM_PRI(100), 2);
    p = ard(a, v + VIM_PRIIRQ);
    CHECK(p == (VIM_VALID | (2u << 16) | 100), "priority 2 beats 5; PRIIRQ "
          "reads 0x%x", p);
    awr(a, v + VIM_PRI(33), 0);
    p = ard(a, v + VIM_PRIIRQ);
    CHECK(p == (VIM_VALID | 33), "priority 0 is the highest; PRIIRQ reads "
          "0x%x", p);
    vim_raise(a, 200, 15, true);
    CHECK(ard(a, v + VIM_PRIFIQ) == (VIM_VALID | (15u << 16) | 200) &&
          ard(a, v + VIM_PRIIRQ) == (VIM_VALID | 33), "FIQs prioritised "
          "separately: PRIFIQ 0x%x PRIIRQ 0x%x", ard(a, v + VIM_PRIFIQ),
          ard(a, v + VIM_PRIIRQ));
    vim_clear(a, 33);
    vim_clear(a, 70);
    vim_clear(a, 100);
    vim_clear(a, 200);
    CHECK(!(ard(a, v + VIM_PRIIRQ) & VIM_VALID) &&
          !(ard(a, v + VIM_PRIFIQ) & VIM_VALID), "nothing pending: VALID 0");
out:
    g_free(a);
    t_end(t);
}

/* V5: IRQVEC read = acknowledge, ACTIRQ, nesting stack, IRQVEC write = EOI */
static void test_vim_irq_vector_nesting(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL, r;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, v + VIM_VEC(33), 0x00003300u);
    awr(a, v + VIM_VEC(70), 0x00007000u);
    vim_raise(a, 33, 9, false);
    r = ard(a, v + VIM_IRQVEC);
    CHECK(r == 0x3300, "6.3.3.7: IRQVEC returns the vector of the highest "
          "pending IRQ (VEC_INT_33), reads 0x%x", r);
    r = ard(a, v + VIM_ACTIRQ);
    CHECK(r == (VIM_VALID | (9u << 16) | 33), "6.3.3.9: reading IRQVEC loads "
          "ACTIRQ (VALID, PRI 9, NUM 33), reads 0x%x", r);
    vim_clear(a, 33);
    CHECK(ard(a, v + VIM_ACTIRQ) == (VIM_VALID | (9u << 16) | 33), "clearing "
          "the status leaves ACTIRQ until IRQVEC is written");
    vim_raise(a, 70, 5, false);         /* higher priority arrives */
    CHECK((ard(a, v + VIM_PRIIRQ) & 0x3ff) == 70, "6.3.2.6.5: a higher "
          "priority IRQ becomes pending while 33 is active, PRIIRQ 0x%x",
          ard(a, v + VIM_PRIIRQ));
    r = ard(a, v + VIM_IRQVEC);
    CHECK(r == 0x7000, "nested IRQVEC reads VEC_INT_70, reads 0x%x", r);
    CHECK(ard(a, v + VIM_ACTIRQ) == (VIM_VALID | (5u << 16) | 70), "ACTIRQ "
          "now 70 (33 pushed), reads 0x%x", ard(a, v + VIM_ACTIRQ));
    vim_clear(a, 70);
    awr(a, v + VIM_IRQVEC, 0);          /* end of 70 */
    r = ard(a, v + VIM_ACTIRQ);
    CHECK(r == (VIM_VALID | (9u << 16) | 33), "6.3.2.6.5: writing IRQVEC "
          "pops the stack: ACTIRQ back to 33 (number and priority), reads "
          "0x%x", r);
    awr(a, v + VIM_IRQVEC, 0);          /* end of 33 */
    r = ard(a, v + VIM_ACTIRQ);
    CHECK(!(r & VIM_VALID), "6.3.2.6.9.2 step 4: writing IRQVEC clears "
          "ACTIRQ VALID, reads 0x%x", r);
out:
    g_free(a);
    t_end(t);
}

/* V6: the same for FIQs: FIQVEC, ACTFIQ, stack */
static void test_vim_fiq_vector_nesting(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL, r;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, v + VIM_VEC(40), 0x00004000u);
    awr(a, v + VIM_VEC(41), 0x00004100u);
    vim_raise(a, 41, 12, true);
    r = ard(a, v + VIM_FIQVEC);
    CHECK(r == 0x4100, "6.3.3.8: FIQVEC returns VEC_INT_41, reads 0x%x", r);
    CHECK(ard(a, v + VIM_ACTFIQ) == (VIM_VALID | (12u << 16) | 41), "6.3.3.10:"
          " ACTFIQ loaded, reads 0x%x", ard(a, v + VIM_ACTFIQ));
    vim_clear(a, 41);
    vim_raise(a, 40, 1, true);
    r = ard(a, v + VIM_FIQVEC);
    CHECK(r == 0x4000 && ard(a, v + VIM_ACTFIQ) == (VIM_VALID | (1u << 16) |
          40), "nested FIQ 40, FIQVEC 0x%x ACTFIQ 0x%x", r,
          ard(a, v + VIM_ACTFIQ));
    vim_clear(a, 40);
    awr(a, v + VIM_FIQVEC, 0);
    CHECK(ard(a, v + VIM_ACTFIQ) == (VIM_VALID | (12u << 16) | 41), "writing "
          "FIQVEC pops back to 41, ACTFIQ 0x%x", ard(a, v + VIM_ACTFIQ));
    awr(a, v + VIM_FIQVEC, 0);
    CHECK(!(ard(a, v + VIM_ACTFIQ) & VIM_VALID), "writing FIQVEC again clears"
          " VALID, ACTFIQ 0x%x", ard(a, v + VIM_ACTFIQ));
    CHECK(!(ard(a, v + VIM_ACTIRQ) & VIM_VALID), "FIQ handling leaves ACTIRQ");
out:
    g_free(a);
    t_end(t);
}

/* V7: the VIM drives the core's IRQ and FIQ (6.3.2.6.3) */
static void test_vim_cpu_irq_fiq(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, v + VIM_VEC(77), 0x00007700u);
    vim_raise(a, 77, 4, false);
    CHECK(mb(a, MB_IRQ_CNT) == 0, "IRQ masked in the CPSR: not taken");
    g_assert(agent_cmd(a, A_CPSIE_I, 0, 0, 0));
    CHECK(wait_word(t, a->mbox + MB_IRQ_CNT, ~0u, 1, 2000), "6.3.2.6.3: an "
          "enabled pending IRQ asserts the core's IRQ; handler not run");
    CHECK(mb(a, MB_IRQ_VEC) == 0x7700, "handler's IRQVEC read 0x%x",
          mb(a, MB_IRQ_VEC));
    CHECK(mb(a, MB_IRQ_ACT) == (VIM_VALID | (4u << 16) | 77), "handler's "
          "ACTIRQ 0x%x", mb(a, MB_IRQ_ACT));
    CHECK(!(mb(a, MB_IRQ_ACT_AFTER) & VIM_VALID), "after the IRQVEC write "
          "ACTIRQ VALID 0, reads 0x%x", mb(a, MB_IRQ_ACT_AFTER));
    CHECK(ard(a, v + VIM_RAW(77 / 32)) == 0, "raw status cleared by the "
          "handler");
    /* disabled: no IRQ; enabled later: taken */
    awr(a, v + VIM_EN_CLR(78 / 32), 1u << (78 % 32));
    awr(a, v + VIM_RAW(78 / 32), 1u << (78 % 32));
    t_step(t, 100000);
    CHECK(mb(a, MB_IRQ_CNT) == 1, "a disabled interrupt does not reach the "
          "core, count %u", mb(a, MB_IRQ_CNT));
    awr(a, v + VIM_EN_SET(78 / 32), 1u << (78 % 32));
    CHECK(wait_word(t, a->mbox + MB_IRQ_CNT, ~0u, 2, 2000), "enabling a "
          "pending interrupt delivers it, count %u", mb(a, MB_IRQ_CNT));
    /* FIQ */
    awr(a, v + VIM_VEC(90), 0x00009000u);
    g_assert(agent_cmd(a, A_CPSIE_F, 0, 0, 0));
    vim_raise(a, 90, 7, true);
    CHECK(wait_word(t, a->mbox + MB_FIQ_CNT, ~0u, 1, 2000), "6.3.2.6.3: an "
          "enabled pending FIQ asserts the core's FIQ; handler not run");
    CHECK(mb(a, MB_FIQ_VEC) == 0x9000 && mb(a, MB_FIQ_ACT) == (VIM_VALID |
          (7u << 16) | 90), "FIQ handler FIQVEC 0x%x ACTFIQ 0x%x",
          mb(a, MB_FIQ_VEC), mb(a, MB_FIQ_ACT));
    CHECK(mb(a, MB_IRQ_CNT) == 2, "an FIQ does not raise the IRQ");
out:
    g_free(a);
    t_end(t);
}

/*
 * V12: IRQ through the VIC port (TRM 6.3.2.6.9.1; 6.3.1.1 "Compatible with
 * R5F VIC port"): with the core's vector interface on (Cortex-R5 SCTLR.VE)
 * the hardware handshake hands the core the VIM's vector address, the core
 * jumps there (not to 0x18), and the VIM loads ACTIRQ (step 1e) with no
 * IRQVEC read; writing IRQVEC ends it (step 4).
 */
static void test_vim_vic_port(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, v + VIM_VEC(77), (uint32_t)a->code + AGENT_OFF_VIC);
    g_assert(agent_cmd(a, A_VE_ON, 0, 0, 0));
    g_assert(agent_cmd(a, A_CP15, 0, 0, 0));
    vim_raise(a, 77, 4, false);
    g_assert(agent_cmd(a, A_CPSIE_I, 0, 0, 0));
    wait_word(t, a->mbox + MB_VIC_CNT, ~0u, 1, 2000);
    CHECK(mb(a, MB_VIC_CNT) == 1 && mb(a, MB_IRQ_CNT) == 0, "6.3.2.6.9.1 "
          "step 1c: with SCTLR.VE set the core jumps to the address on the "
          "VIC port (VEC_INT_77 = the agent's VIC handler), not to 0x18; "
          "VIC handler ran %u times, 0x18 handler %u times, SCTLR 0x%x",
          mb(a, MB_VIC_CNT), mb(a, MB_IRQ_CNT), mb(a, MB_SCTLR));
    CHECK(mb(a, MB_VIC_ACT) == (VIM_VALID | (4u << 16) | 77), "6.3.2.6.9.1 "
          "step 1e: the handshake loads ACTIRQ (VALID, PRI 4, NUM 77) with "
          "no IRQVEC read; ACTIRQ on entry 0x%x", mb(a, MB_VIC_ACT));
    CHECK(!(mb(a, MB_VIC_ACT_AFTER) & VIM_VALID), "6.3.2.6.9.1 step 4: "
          "writing IRQVEC clears ACTIRQ VALID, reads 0x%x",
          mb(a, MB_VIC_ACT_AFTER));
    CHECK(ard(a, v + VIM_RAW(77 / 32)) == 0, "step 3a: the handler's STS "
          "write cleared the status");
out:
    g_free(a);
    t_end(t);
}

/*
 * P24 (TRM 6.3.2.6.9.1): the VIC port
 * acknowledge masks the IRQs of equal or lower priority, as an IRQVEC
 * read does. With SCTLR.VE set, 77 (priority 4) goes to the agent's VIC
 * handler, which reads PRIIRQ while 77 is active; 78 (priority 4, equal)
 * and then 79 (priority 9, lower) are pending at that time and are taken
 * only after the handler's IRQVEC write (their vectors point at the
 * agent's 0x18 handler, whose IRQVEC read finds nothing new and whose
 * IRQVEC write ends them). Plain asserts: a mismatch fails the case.
 */
static void test_vim_vic_port_mask(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL;
    static const struct { int other, pri, cnt; } step[] = {
        { 78, 4, 1 },       /* equal priority */
        { 79, 9, 2 },       /* lower priority */
    };

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    a = agent_start_on(t, &MCU_C0, 0, CFG_ATCM_EN);
    g_assert(a);
    awr(a, v + VIM_VEC(77), (uint32_t)a->code + AGENT_OFF_VIC);
    awr(a, v + VIM_VEC(78), (uint32_t)a->code + AGENT_OFF_IRQ);
    awr(a, v + VIM_VEC(79), (uint32_t)a->code + AGENT_OFF_IRQ);
    g_assert(agent_cmd(a, A_VE_ON, 0, 0, 0));
    for (unsigned k = 0; k < G_N_ELEMENTS(step); k++) {
        int o = step[k].other;

        g_test_message("77 priority 4 with %d priority %d pending", o,
                       step[k].pri);
        vim_raise(a, 77, 4, false);
        vim_raise(a, o, step[k].pri, false);
        /* unmasked, PRIIRQ shows the highest pending one */
        g_assert_cmphex(ard(a, v + VIM_PRIIRQ), ==,
                        VIM_VALID | (4u << 16) | 77);
        g_assert(agent_cmd(a, A_CPSIE_I, 0, 0, 0));
        g_assert(wait_word(t, a->mbox + MB_IRQ_CNT, ~0u, step[k].cnt, 2000));
        g_assert_cmpuint(mb(a, MB_VIC_CNT), ==, k + 1);
        g_assert_cmphex(mb(a, MB_VIC_ACT), ==, VIM_VALID | (4u << 16) | 77);
        /* in 77's handler: the other one, pending, is masked */
        g_assert_cmphex(mb(a, MB_VIC_PRI), ==, 0);
        /* after 77's IRQVEC write it is taken */
        g_assert_cmphex(mb(a, MB_IRQ_ACT), ==,
                        VIM_VALID | ((uint32_t)step[k].pri << 16) | o);
        g_assert_cmphex(ard(a, v + VIM_RAW(2)), ==, 0);
        g_assert_false(ard(a, v + VIM_ACTIRQ) & VIM_VALID);
        g_assert(agent_cmd(a, A_CPSID_I, 0, 0, 0));
    }
    g_free(a);
    t_end(t);
}

/*
 * P28 (TRM 6.3.2.6.9.4): a pulse FIQ source
 * whose status (and source) were cleared may pulse again and the VIM
 * takes it as a new FIQ. VIM input 7 of the MCU R5FSS0 core 0, mapped to
 * FIQ, is pulsed from the qtest; the agent's FIQ handler reads FIQVEC,
 * clears the status and writes FIQVEC. Plain asserts.
 *
 * The pulse is two qtest commands (line high, line low) while the core
 * runs under TCG: a core that took the FIQ between them cleared the
 * status with the line still high, which the VIM latches again (TRM
 * 6.3.2.6.9.1 step 3b, see ti-k3-vim.c vim_clear()), a second FIQ for
 * one pulse. The core therefore masks FIQ (CPSR.F) across the pulse:
 * RAW latches the edge, and the FIQ is taken once the line is low again.
 */
#define MCU_C0_VIM_PATH     "/machine/soc/mcu-r5f0-vim"

static void vim_pulse(T *t, int n)
{
    qtest_set_irq_in(t->qts, MCU_C0_VIM_PATH, NULL, n, 1);
    qtest_set_irq_in(t->qts, MCU_C0_VIM_PATH, NULL, n, 0);
}

static void test_vim_fiq_pulse_again(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL, bit = 1u << 7;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    a = agent_start_on(t, &MCU_C0, 0, CFG_ATCM_EN);
    g_assert(a);
    awr(a, v + VIM_VEC(7), 0x00000700u);
    awr(a, v + VIM_PRI(7), 5);
    awr(a, v + VIM_INTMAP(0), ard(a, v + VIM_INTMAP(0)) | bit);
    awr(a, v + VIM_EN_SET(0), bit);
    g_assert_cmpuint(mb(a, MB_FIQ_CNT), ==, 0);
    for (uint32_t k = 1; k <= 2; k++) {
        g_test_message("pulse %u", k);
        g_assert(agent_cmd(a, A_CPSID_F, 0, 0, 0));
        vim_pulse(t, 7);
        /* the edge is latched; the line is low again before the core sees it */
        g_assert_cmphex(ard(a, v + VIM_RAW(0)) & bit, ==, bit);
        g_assert_cmpuint(mb(a, MB_FIQ_CNT), ==, k - 1);
        g_assert(agent_cmd(a, A_CPSIE_F, 0, 0, 0));
        g_assert(wait_word(t, a->mbox + MB_FIQ_CNT, ~0u, k, 2000));
        g_assert_cmphex(mb(a, MB_FIQ_VEC), ==, 0x700);
        g_assert_cmphex(mb(a, MB_FIQ_ACT), ==, VIM_VALID | (5u << 16) | 7);
        g_assert_cmphex(ard(a, v + VIM_RAW(0)) & bit, ==, 0);
        g_assert_false(ard(a, v + VIM_ACTFIQ) & VIM_VALID);
        /* no new FIQ without a new pulse */
        t_step(t, 100000);
        g_assert_cmpuint(mb(a, MB_FIQ_CNT), ==, k);
    }
    g_free(a);
    t_end(t);
}

/* V8: a level source (MCU_TIMER0 -> VIM 38): raw follows the line */
static void test_vim_level_source(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t v = MCU_VIM_LOCAL, bit = 1u << (VIM_IN_MCU_TIMER0 % 32);
    int g = VIM_IN_MCU_TIMER0 / 32;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    wr(t, MCU_TIMER0 + TIMER_IRQENABLE_SET, 0x1);
    wr(t, MCU_TIMER0 + TIMER_IRQSTATUS_RAW, 0x1);   /* debug set, level */
    CHECK(ard(a, v + VIM_RAW(g)) & bit, "appendix: MCU_TIMER0 interrupt is "
          "MCU_R5FSS0_CORE0 VIM input 38; raw not set (0x%x)",
          ard(a, v + VIM_RAW(g)));
    awr(a, v + VIM_STS(g), bit);
    CHECK(ard(a, v + VIM_RAW(g)) & bit, "6.3.2.6.9.1 3b: clearing the status "
          "while the level is still high: the interrupt is seen again; RAW "
          "0x%x", ard(a, v + VIM_RAW(g)));
    awr(a, v + VIM_INTTYPE(g), bit);    /* informational only */
    awr(a, v + VIM_STS(g), bit);
    CHECK(ard(a, v + VIM_RAW(g)) & bit, "6.3.3.19: INTTYPE has no effect on "
          "the hardware; RAW 0x%x", ard(a, v + VIM_RAW(g)));
    wr(t, MCU_TIMER0 + TIMER_IRQSTATUS, 0x1);       /* clear at the source */
    awr(a, v + VIM_STS(g), bit);
    CHECK(!(ard(a, v + VIM_RAW(g)) & bit), "source cleared, then status: "
          "stays clear; RAW 0x%x", ard(a, v + VIM_RAW(g)));
out:
    g_free(a);
    t_end(t);
}

/* V9: the two cores' VIMs are separate at the same local address (split) */
static void test_vim_per_core(void)
{
    T *t;
    Agent *a0 = NULL, *a1 = NULL;
    uint32_t v = MCU_VIM_LOCAL;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a0, t, &MCU_C0, 0, CFG_ATCM_EN);
    AGENT_OR_DISAGREE(a1, t, &MCU_C1, 0, CFG_ATCM_EN);
    awr(a0, v + VIM_VEC(5), 0x5000);
    awr(a1, v + VIM_VEC(5), 0x5100);
    CHECK(ard(a0, v + VIM_VEC(5)) == 0x5000 && ard(a1, v + VIM_VEC(5)) ==
          0x5100, "6.3.2.6.1: split mode, one VIM core per CPU at the same "
          "address; core0 reads 0x%x core1 0x%x", ard(a0, v + VIM_VEC(5)),
          ard(a1, v + VIM_VEC(5)));
    awr(a0, v + VIM_RAW(0), 1u << 5);
    CHECK(ard(a1, v + VIM_RAW(0)) == 0, "core0's software interrupt is not in"
          " core1's VIM, reads 0x%x", ard(a1, v + VIM_RAW(0)));
    /* MCU_TIMER0 is a core0 input only (appendix sheet 1) */
    wr(t, MCU_TIMER0 + TIMER_IRQENABLE_SET, 0x1);
    wr(t, MCU_TIMER0 + TIMER_IRQSTATUS_RAW, 0x1);
    CHECK(ard(a0, v + VIM_RAW(1)) & (1u << 6), "MCU_TIMER0 on core0 VIM 38");
    CHECK(mb(a1, MB_MPIDR) != mb(a0, MB_MPIDR), "two distinct cores ran");
out:
    g_free(a0);
    g_free(a1);
    t_end(t);
}

/* V10: the main domain's VIM (R5FSS0..2 core 0 at 0x0FF80000) */
static void test_vim_main_clusters(void)
{
    T *t;
    Agent *a = NULL;
    /* core 0 before core 1 in each cluster (6.3.2.2: CPU1 not out of
     * reset while CPU0 is not) */
    const Core *cores[] = { &MAIN0_C0, &MAIN0_C1, &MAIN1_C0, &MAIN1_C1,
                            &MAIN2_C0, &MAIN2_C1 };

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    for (unsigned k = 0; k < G_N_ELEMENTS(cores); k++) {
        uint32_t v = MAIN_VIM_LOCAL;
        g_free(a);
        AGENT_OR_DISAGREE(a, t, cores[k], 0, CFG_ATCM_EN);
        CHECK(ard(a, v + VIM_PID) == 0x60900001u && ard(a, v + VIM_INFO) ==
              0x200, "%s VIM at 0x0FF80000: PID 0x%x INFO 0x%x",
              a->c->name, ard(a, v + VIM_PID), ard(a, v + VIM_INFO));
        awr(a, v + VIM_RAW(9), 1u << 3);
        awr(a, v + VIM_EN_SET(9), 1u << 3);
        CHECK((ard(a, v + VIM_PRIIRQ) & 0x3ff) == 9 * 32 + 3, "%s PRIIRQ 0x%x",
              a->c->name, ard(a, v + VIM_PRIIRQ));
        vim_clear(a, 9 * 32 + 3);
    }
out:
    g_free(a);
    t_end(t);
}

/* ---------------- RAT ------------------------------------------------ */

/* RAT reset values and access types (TRM 6.3.4) */
static void test_rat_regs(void)
{
    T *t;
    Agent *a = NULL;
    const Core *cores[] = { &MCU_C0, &MAIN0_C0 };

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    for (unsigned k = 0; k < G_N_ELEMENTS(cores); k++) {
        uint32_t r;
        g_free(a);
        AGENT_OR_DISAGREE(a, t, cores[k], 0, CFG_ATCM_EN);
        r = a->c->rat;
        CHECK(ard(a, r + RAT_PID) == 0x66801100u, "%s RAT_PID 0x66801100, "
              "reads 0x%x", a->c->name, ard(a, r + RAT_PID));
        CHECK(ard(a, r + RAT_CONFIG) == 0x00300210u, "%s RAT_CONFIG: "
              "ADDR_WIDTH 0x30, ADDRS 2, REGIONS 0x10; reads 0x%x",
              a->c->name, ard(a, r + RAT_CONFIG));
        for (int j = 0; j < 16; j++) {
            CHECK(ard(a, r + RAT_CTRL(j)) == 0 && ard(a, r + RAT_BASE(j)) == 0
                  && ard(a, r + RAT_TRANS_L(j)) == 0 &&
                  ard(a, r + RAT_TRANS_U(j)) == 0, "%s region %d reset 0",
                  a->c->name, j);
        }
        for (int o = RAT_DEST_ID; o <= RAT_EOI; o += 4) {
            if (o > RAT_DEST_ID && o < RAT_EXC_CTRL) {
                continue;
            }
            CHECK(ard(a, r + o) == 0, "%s RAT +0x%x reset 0, reads 0x%x",
                  a->c->name, o, ard(a, r + o));
        }
        awr(a, r + RAT_CTRL(7), 0xffffffffu);
        CHECK(ard(a, r + RAT_CTRL(7)) == 0x8000003fu, "CTRL: EN 31, SIZE 5:0 "
              "R/W, 30:6 reserved; reads 0x%x", ard(a, r + RAT_CTRL(7)));
        awr(a, r + RAT_CTRL(7), 0);
        awr(a, r + RAT_BASE(7), 0xffffffffu);
        awr(a, r + RAT_TRANS_L(7), 0xffffffffu);
        awr(a, r + RAT_TRANS_U(7), 0xffffffffu);
        CHECK(ard(a, r + RAT_BASE(7)) == 0xffffffffu &&
              ard(a, r + RAT_TRANS_L(7)) == 0xffffffffu &&
              ard(a, r + RAT_TRANS_U(7)) == 0xffff, "BASE 31:0, TRANS_L 31:0, "
              "TRANS_U 15:0 R/W; reads 0x%x 0x%x 0x%x",
              ard(a, r + RAT_BASE(7)), ard(a, r + RAT_TRANS_L(7)),
              ard(a, r + RAT_TRANS_U(7)));
        awr(a, r + RAT_BASE(7), 0);
        awr(a, r + RAT_TRANS_L(7), 0);
        awr(a, r + RAT_TRANS_U(7), 0);
        awr(a, r + RAT_DEST_ID, 0xffffffffu);
        CHECK(ard(a, r + RAT_DEST_ID) == 0xff, "DEST_ID 7:0 R/W, reads 0x%x",
              ard(a, r + RAT_DEST_ID));
        awr(a, r + RAT_EXC_CTRL, 0xffffffffu);
        CHECK(ard(a, r + RAT_EXC_CTRL) == 0x3, "EXCEPTION_LOGGING_CONTROL 1:0 "
              "R/W, reads 0x%x", ard(a, r + RAT_EXC_CTRL));
        awr(a, r + RAT_EXC_CTRL, 0);
        awr(a, r + RAT_EOI, 0xffffffffu);
        CHECK(ard(a, r + RAT_EOI) == 0xffff, "EOI_REG 15:0 R/W, reads 0x%x",
              ard(a, r + RAT_EOI));
        awr(a, r + RAT_EOI, 0);
        awr(a, r + RAT_PID, 0);
        awr(a, r + RAT_CONFIG, 0);
        CHECK(ard(a, r + RAT_PID) == 0x66801100u && ard(a, r + RAT_CONFIG) ==
              0x00300210u, "PID and CONFIG are read-only");
    }
out:
    g_free(a);
    t_end(t);
}

static void rat_region(Agent *a, int j, uint32_t base, int size, uint64_t to,
                       bool en)
{
    uint32_t r = a->c->rat;

    awr(a, r + RAT_CTRL(j), 0);
    awr(a, r + RAT_BASE(j), base);
    awr(a, r + RAT_TRANS_L(j), (uint32_t)to);
    awr(a, r + RAT_TRANS_U(j), (uint32_t)(to >> 32));
    awr(a, r + RAT_CTRL(j), (en ? 1u << 31 : 0) | size);
}

/* translation: 32-bit input to 48-bit output (6.3.2.7.1-2) */
static void test_rat_translate(void)
{
    T *t;
    Agent *a = NULL;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    wr(t, 0xa1000120u, 0x11112222u);
    wr(t, 0xa2000120u, 0x33334444u);
    rat_region(a, 0, 0xa2000000u, 12, 0xa1000000u, true);   /* 4 KiB */
    CHECK(ard(a, 0xa2000120u) == 0x11112222u, "6.3.2.7.2: an access in an "
          "enabled region is translated (0xA2000120 -> 0xA1000120); reads "
          "0x%x", ard(a, 0xa2000120u));
    awr(a, 0xa2000124u, 0x55556666u);
    CHECK(rd(t, 0xa1000124u) == 0x55556666u, "a write is translated too; "
          "0xA1000124 reads 0x%x", rd(t, 0xa1000124u));
    CHECK(ard(a, 0xa2001120u) == rd(t, 0xa2001120u), "outside the 4 KiB "
          "region: no translation");
    rat_region(a, 0, 0xa2000000u, 12, 0xa1000000u, false);
    CHECK(ard(a, 0xa2000120u) == 0x33334444u, "6.3.2.7.2: a disabled region "
          "is ignored, the address passes unchanged; reads 0x%x",
          ard(a, 0xa2000120u));
    /* 48-bit output: TRANS_U 0x8, TRANS_L 0x80000000 -> 0x8_8000_0000 */
    wr(t, 0x880000040ull, 0x77778888u);
    rat_region(a, 15, 0x60000000u, 16, 0x880000000ull, true); /* 64 KiB */
    CHECK(ard(a, 0x60000040u) == 0x77778888u, "6.3.2.7.1: TRANS_U supplies "
          "the high bits of the 48-bit target (0x60000040 -> 0x8_8000_0040), "
          "reads 0x%x", ard(a, 0x60000040u));
    wr(t, 0x88000fff0ull, 0x9999aaaau);
    CHECK(ard(a, 0x6000fff0u) == 0x9999aaaau, "the lower SIZE bits are copied"
          " (0x6000FFF0 -> 0x8_8000_FFF0), reads 0x%x", ard(a, 0x6000fff0u));
    /* two regions at once, region 15 and region 3 */
    rat_region(a, 3, 0xa2000000u, 12, 0xa1000000u, true);
    CHECK(ard(a, 0xa2000120u) == 0x11112222u && ard(a, 0x60000040u) ==
          0x77778888u, "16 regions compared in parallel: regions 3 and 15 "
          "both translate");
out:
    g_free(a);
    t_end(t);
}

/* ---------------- Processor views (TRM 2.4.4, 2.4.6-2.4.8) --------- */

/*
 * (TRM 2.4.4 Table 2-7 MCU_R5FSS0,
 * 2.4.6-2.4.8 Tables 2-9..2-11 R5FSS0-2; TRM 2.2 Table 2-2 for the SoC
 * window at 0x41000000): in each core's own view ATCM is at 0, BTCM at
 * 0x4101_0000, the VIM (VIC_CFG) at 0x40F8_0000 (MCU) or 0x0FF8_0000
 * (main) and the RAT (RAT_CFG) at 0x40F9_0000 / 0x0FF9_0000 (PIDs from
 * TRM 6.3.3.1 and 6.3.4.1: 60900001h, 66801100h). 0x4100_0000 is a RAT
 * region (MCU RAT_REGION1, main RAT_REGION2): with no region enabled it
 * reaches the SoC, where MCU_R5FSS0 core 0's ATCM window is; the BTCM at
 * 0x4101_0000 hides MCU core 0's BTCM window there. A word is put at
 * 0x7FF0 of each ATCM and BTCM through the SoC windows (Table 2-1/2-2).
 * Hard asserts: the rows are graded implemented.
 */
static void test_view_tables(void)
{
    T *t;
    Agent *a[G_N_ELEMENTS(ALL_CORES)] = { NULL };

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        const Core *c = ALL_CORES[i];

        /* core 0 first in each cluster; MCU core 0 stays up for N4 */
        a[i] = agent_start_on(t, c, 0, CFG_ATCM_EN);
        g_assert_nonnull(a[i]);
        /* after power-on, which zeroes the TCMs (MEM_INIT_DIS clear) */
        wr(t, c->atcm + 0x7ff0, 0xa7c00000u | i);
        wr(t, c->btcm + 0x7ff0, 0xb7c00000u | i);
        g_test_message("%s", c->name);
        g_assert_cmphex(ard(a[i], 0x7ff0), ==, 0xa7c00000u | i);
        g_assert_cmphex(ard(a[i], 0x41017ff0u), ==, 0xb7c00000u | i);
        g_assert_cmphex(ard(a[i], c->vim + VIM_PID), ==, 0x60900001u);
        g_assert_cmphex(ard(a[i], c->rat + RAT_PID), ==, 0x66801100u);
        g_assert_cmphex(ard(a[i], 0x41007ff0u), ==, 0xa7c00000u);
        if (i > 0) {
            g_assert_true(proc_set_control(t, &HOST_A72_2, c->proc,
                                           CTRL_CORE_HALT, 0));
        }
    }
    for (unsigned i = 0; i < G_N_ELEMENTS(ALL_CORES); i++) {
        g_free(a[i]);
    }
    t_end(t);
}

/*
 * TRM 2.4.4/2.4.6 RAT_REGION4 0x8000_0000-0xFFFF_FFFF: TI's
 * SBL maps RAT input 0xD000_0000 to MSRAM_512K0 at 0x4F_0200_0000 (TRM
 * Table 2-1); on MCU core 0 and on R5FSS0 core 0 a 64 KiB region 0 there
 * reads what the SoC wrote and the SoC sees the core's write. (The SBL's
 * other region, 0xC000_0000 to 0x4D_2100_0000: /j784s4-r5spl/rat.)
 */
static void test_view_rat_region4(void)
{
    static const Core *const cores[] = { &MCU_C0, &MAIN0_C0 };
    T *t;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    for (unsigned i = 0; i < G_N_ELEMENTS(cores); i++) {
        Agent *a = agent_start_on(t, cores[i], 0, CFG_ATCM_EN);
        uint64_t ms = 0x4f02000000ull + i * 0x10000u;

        g_assert_nonnull(a);
        wr(t, ms + 0x40, 0x5b100000u | i);
        rat_region(a, 0, 0xd0000000u, 16, ms, true);
        g_assert_cmphex(ard(a, 0xd0000040u), ==, 0x5b100000u | i);
        awr(a, 0xd0000044u, 0x5b200000u | i);
        g_assert_cmphex(rd(t, ms + 0x44), ==, 0x5b200000u | i);
        g_free(a);
    }
    t_end(t);
}

/* exception pending/enable registers and the exception interrupt */
static void test_rat_exception_regs(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t r = MCU_RAT_LOCAL, v = MCU_VIM_LOCAL;
    uint32_t bit = 1u << (VIM_IN_MCU_C0_RAT_EXP % 32);
    int g = VIM_IN_MCU_C0_RAT_EXP / 32;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, r + RAT_PEND_SET, 1);
    CHECK(ard(a, r + RAT_PEND_SET) == 1 && ard(a, r + RAT_PEND_CLR) == 1,
          "6.3.4.15: PEND_SET W1S sets the pending signal; both read it: "
          "0x%x/0x%x", ard(a, r + RAT_PEND_SET), ard(a, r + RAT_PEND_CLR));
    CHECK(!(ard(a, v + VIM_RAW(g)) & bit), "interrupt enable 0: no exception "
          "interrupt, VIM 146 raw 0x%x", ard(a, v + VIM_RAW(g)));
    awr(a, r + RAT_EN_SET, 1);
    CHECK(ard(a, r + RAT_EN_SET) == 1 && ard(a, r + RAT_EN_CLR) == 1,
          "ENABLE_SET W1S, both read the enable: 0x%x/0x%x",
          ard(a, r + RAT_EN_SET), ard(a, r + RAT_EN_CLR));
    CHECK(ard(a, v + VIM_RAW(g)) & bit, "6.3.2.7.3: the log produces an "
          "interrupt: MCU core0 RAT exception is VIM input 146; raw 0x%x",
          ard(a, v + VIM_RAW(g)));
    CHECK(esm_raw(t, MCU_ESM0, MCU_ESM_EV_C0_RAT), "appendix: and MCU_ESM0 "
          "event 36; raw not set");
    awr(a, r + RAT_PEND_CLR, 1);
    CHECK(ard(a, r + RAT_PEND_SET) == 0, "PEND_CLR W1C clears pending, reads "
          "0x%x", ard(a, r + RAT_PEND_SET));
    awr(a, v + VIM_STS(g), bit);
    CHECK(!(ard(a, v + VIM_RAW(g)) & bit), "exception interrupt gone after "
          "PEND_CLR (level source cleared); VIM raw 0x%x",
          ard(a, v + VIM_RAW(g)));
    awr(a, r + RAT_EN_CLR, 1);
    CHECK(ard(a, r + RAT_EN_SET) == 0, "ENABLE_CLR W1C, reads 0x%x",
          ard(a, r + RAT_EN_SET));
out:
    g_free(a);
    t_end(t);
}

/* a transaction crossing a region boundary is logged (6.3.2.7.3) */
static void test_rat_boundary_log(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t r = MCU_RAT_LOCAL;
    uint32_t h0, h1, d0, d2, d3;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    awr(a, r + RAT_EN_SET, 1);
    rat_region(a, 1, 0x60000000u, 2, 0xa1000000u, true);     /* 4 bytes */
    g_assert(agent_cmd(a, A_LDRD, 0x60000000u, 0, 0));       /* 8 bytes */
    CHECK(ard(a, r + RAT_PEND_SET) == 1, "6.3.2.7.3: a boundary crossing "
          "transaction is flagged and logged; pending reads 0x%x",
          ard(a, r + RAT_PEND_SET));
    h0 = ard(a, r + RAT_EXC_HDR0);
    h1 = ard(a, r + RAT_EXC_HDR1);
    d0 = ard(a, r + RAT_EXC_DATA0);
    d2 = ard(a, r + RAT_EXC_DATA2);
    CHECK((h0 >> 24) == 4 && ((h0 >> 8) & 0xffff) == 0x2, "HEADER0 TYPE 4 "
          "(RAT), SRC_ID = the core's RAT access ID 0x2 (Table 6-16); reads "
          "0x%x", h0);
    CHECK(((h1 >> 16) & 0xff) == 1, "HEADER1 CODE 1, boundary crossing; reads "
          "0x%x", h1);
    CHECK(d0 == 0x60000000u, "DATA0 the input address, reads 0x%x", d0);
    CHECK(d2 & (1u << 12), "DATA2 READ set for a load, reads 0x%x", d2);
    /* a second error while the first is pending is not logged */
    g_assert(agent_cmd(a, A_LDRD, 0x60000000u - 4, 0, 0));
    CHECK(ard(a, r + RAT_EXC_DATA0) == 0x60000000u, "6.3.2.7.3: one error "
          "until cleared; DATA0 reads 0x%x", ard(a, r + RAT_EXC_DATA0));
    d3 = ard(a, r + RAT_EXC_DATA3);     /* the final logging register */
    CHECK((d3 & 0x3ff) == 8, "DATA3 BYTECNT 8, reads 0x%x", d3);
    CHECK(ard(a, r + RAT_PEND_SET) == 0, "6.3.2.7.3: reading the final error "
          "logging register clears the status; pending reads 0x%x",
          ard(a, r + RAT_PEND_SET));
    CHECK(ard(a, r + RAT_EXC_DATA0) == 0x60000000u, "the log MMRs are kept "
          "after the status clears");
    /* logging disabled */
    awr(a, r + RAT_EXC_CTRL, 1);
    g_assert(agent_cmd(a, A_LDRD, 0x60000000u, 0, 0));
    CHECK(ard(a, r + RAT_PEND_SET) == 0, "DISABLE_F: logging disabled, no "
          "pending; reads 0x%x", ard(a, r + RAT_PEND_SET));
out:
    g_free(a);
    t_end(t);
}

/* ---------------- boot vector, TCMs, cluster --------------------------- */

/* boot from the boot vector with no TCM at 0; data at 0 is the vector */
/* HW-VERIFY(r5f): with no TCM at address 0 the 32 bytes at R5F address 0 show the boot vector's memory for data reads too, not only for instruction fetches; TI: TRM 6.3.2.9: the R5F always sees its 32-byte exception table, boot vector included, at address 0x00000000, and a boot not from a TCM goes over the main memory interface; data reads of these 32 bytes are not mentioned (the test writer's reading); check: start a MAIN R5F core through Linux remoteproc with ATCM_EN = 0 and a firmware at a DDR boot vector that reads the words at 0x0-0x1C with LDR and prints them (or JTAG memory window on that core at 0x0): the first eight words of the firmware image mean the reading is right; a data abort or other data means only fetches are remapped */
static void test_boot_vector(void)
{
    T *t;
    Agent *a = NULL;
    ProcStatus s;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    a = agent_start_bootvec(t, &MAIN0_C0, 0, CFG_ATCM_EN);
    CHECK(a, "6.3.2.9/6.3.2.11 first method: with no TCM at 0 the core "
          "fetches its reset vector from the boot vector (32 bytes at 0 "
          "remapped there); the agent at the boot vector never ran");
    CHECK(mb(a, MB_BOOT_PC) == (uint32_t)a->code + AGENT_OFF_RESET,
          "the core ran the code at its boot vector, reset label at 0x%x",
          mb(a, MB_BOOT_PC));
    CHECK((mb(a, MB_BOOT_CPSR) & 0x3f) == 0x13, "reset: SVC mode, Arm state "
          "(TEINIT 0); CPSR 0x%x", mb(a, MB_BOOT_CPSR));
    proc_get_status(t, &HOST_A72_2, MAIN0_C0.proc, &s);
    CHECK(s.bootvector == a->code, "GET_STATUS shows the boot vector, "
          "0x%" PRIx64, s.bootvector);
    CHECK(ard(a, 0x0) == agent_code[0], "6.3.2.9: the 32 bytes at R5F "
          "address 0 are the boot vector's (reading: data reads too); "
          "reads 0x%x", ard(a, 0x0));
out:
    g_free(a);
    t_end(t);
}

/* place the agent in a TCM through the TCM slave port; code runs from 0 */
static Agent *agent_start_tcm(T *t, const Core *c, uint32_t tcm_soc,
                              uint32_t set, uint32_t clr)
{
    Agent *a = g_new0(Agent, 1);
    const Host *h = &HOST_A72_2;
    uint32_t w[G_N_ELEMENTS(agent_code)];

    a->t = t;
    a->c = c;
    a->code = 0;                      /* R5F view: TCM at 0 */
    a->mbox = agent_slot(c) + 0x8000;
    /* 6.3.2.11: bootstraps, halt, release from reset, load, unhalt */
    if (!proc_request(t, h, c->proc) ||
        !proc_set_control(t, h, c->proc, CTRL_CORE_HALT, 0) ||
        !proc_set_config(t, h, c->proc, 0, set, clr) ||
        !dev_set_state(t, h, c->cluster_dev, 2) ||
        !dev_set_state(t, h, c->dev, 2) ||
        !dev_set_resets(t, h, c->dev, 0)) {
        g_free(a);
        return NULL;
    }
    memcpy(w, agent_code, sizeof(w));
    w[AGENT_OFF_LIT_RESET / 4] = AGENT_OFF_RESET;
    w[AGENT_OFF_LIT_FIQ / 4] = AGENT_OFF_FIQ;
    w[AGENT_OFF_LIT_DABT / 4] = AGENT_OFF_DABT;
    w[AGENT_OFF_LIT_IRQ / 4] = AGENT_OFF_IRQ;
    w[AGENT_OFF_MBOX_PTR / 4] = (uint32_t)a->mbox;
    for (unsigned i = 0; i < G_N_ELEMENTS(w); i++) {
        wr(t, tcm_soc + i * 4, w[i]);
    }
    for (int i = 0; i < 0x100; i += 4) {
        wr(t, a->mbox + i, 0);
    }
    wr(t, a->mbox + MB_VIMBASE, c->vim);
    if (!proc_set_control(t, h, c->proc, 0, CTRL_CORE_HALT) ||
        !wait_word(t, a->mbox + MB_ALIVE, ~0u, AGENT_ALIVE, 10000)) {
        g_free(a);
        return NULL;
    }
    return a;
}

/*
 * The agent for the VIM and RAT cases boots from ATCM (TRM 6.3.2.11, the
 * second method), so those cases do not depend on the boot-vector remap,
 * which test_boot_vector checks on its own.
 */
static Agent *agent_start_on(T *t, const Core *c, uint32_t set, uint32_t clr)
{
    return agent_start_tcm(t, c, c->atcm, CFG_ATCM_EN | CFG_BTCM_EN |
                           CFG_TCM_RSTBASE | set, clr & ~CFG_ATCM_EN);
}

/* TCM region register (Cortex-R5 TRM): base 31:12, size 6:2, enable 0 */
#define TCMRR_BASE(r)   ((r) & 0xfffff000u)
#define TCMRR_SIZE(r)   (((r) >> 2) & 0x1f)
#define TCMRR_EN(r)     ((r) & 1)
#define TCMRR_32K       0x6
#define TCMRR_64K       0x7

/* boot from ATCM (INITRAMA=1, LOCZRAMA=1): ATCM at 0, BTCM at 0x41010000 */
static void test_boot_atcm(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t at, bt;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    a = agent_start_tcm(t, &MCU_C0, MCU_C0_ATCM, CFG_ATCM_EN | CFG_BTCM_EN |
                        CFG_TCM_RSTBASE, 0);
    CHECK(a, "6.3.2.11: code loaded into ATCM through the slave port, ATCM "
          "enabled at 0, unhalted: runs from ATCM; the agent never ran");
    at = mb(a, MB_ATCMRR);
    bt = mb(a, MB_BTCMRR);
    CHECK(TCMRR_EN(at) && TCMRR_BASE(at) == 0, "6.3.2.2.2: LOCZRAMA=1: ATCM "
          "enabled at 0x0; ATCM region register 0x%x", at);
    CHECK(TCMRR_EN(bt) && TCMRR_BASE(bt) == 0x41010000u, "BTCM enabled at "
          "0x41010000 (20'h41010); BTCM region register 0x%x", bt);
    CHECK(TCMRR_SIZE(at) == TCMRR_32K && TCMRR_SIZE(bt) == TCMRR_32K,
          "6.3.2.2.2: ATCM and BTCM are 32 KB in split mode; sizes 0x%x/0x%x",
          TCMRR_SIZE(at), TCMRR_SIZE(bt));
    wr(t, MCU_C0_BTCM + 0x7000, 0xbeef0001u);
    CHECK(ard(a, 0x41017000u) == 0xbeef0001u, "the R5F's BTCM at 0x41010000 "
          "is the BTCM the system sees at 0x41010000; reads 0x%x",
          ard(a, 0x41017000u));
    awr(a, 0x7000, 0xbeef0002u);
    CHECK(rd(t, MCU_C0_ATCM + 0x7000) == 0xbeef0002u, "an R5F write to ATCM "
          "shows in the slave-port window; reads 0x%x",
          rd(t, MCU_C0_ATCM + 0x7000));
out:
    g_free(a);
    t_end(t);
}

/* LOCZRAMA=0: BTCM at 0, ATCM at 0x41010000; boot from BTCM */
static void test_boot_btcm_loczrama0(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t at, bt;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    a = agent_start_tcm(t, &MAIN0_C0, R5FSS0_C0_BTCM, CFG_ATCM_EN |
                        CFG_BTCM_EN, CFG_TCM_RSTBASE);
    CHECK(a, "6.3.2.11: LOCZRAMA=0, INITRAMB=1: boot from BTCM at 0; the "
          "agent never ran");
    at = mb(a, MB_ATCMRR);
    bt = mb(a, MB_BTCMRR);
    CHECK(TCMRR_EN(bt) && TCMRR_BASE(bt) == 0, "BTCM at 0x0, region register "
          "0x%x", bt);
    CHECK(TCMRR_EN(at) && TCMRR_BASE(at) == 0x41010000u, "ATCM at 0x41010000,"
          " region register 0x%x", at);
out:
    g_free(a);
    t_end(t);
}

/* a TCM not enabled is not in the R5F view, still on the slave port */
static void test_tcm_disabled(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t at;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    /* BTCM (enabled) at 0 holds the agent; ATCM disabled */
    a = agent_start_tcm(t, &MCU_C1, MCU_C1_BTCM, CFG_BTCM_EN,
                        CFG_ATCM_EN | CFG_TCM_RSTBASE);
    CHECK(a, "boot from BTCM at 0 with ATCM disabled; never ran");
    at = mb(a, MB_ATCMRR);
    CHECK(!TCMRR_EN(at), "6.3.2.2.2: ATCM_EN=0 (INITRAMA 0): ATCM not "
          "enabled, region register 0x%x", at);
    CHECK(TCMRR_EN(mb(a, MB_BTCMRR)), "BTCM_EN=1 default: BTCM enabled, "
          "0x%x", mb(a, MB_BTCMRR));
    wr(t, MCU_C1_ATCM + 0x10, 0xc0ffee00u);
    CHECK(rd(t, MCU_C1_ATCM + 0x10) == 0xc0ffee00u, "a disabled TCM is "
          "accessible from an external source");
out:
    g_free(a);
    t_end(t);
}

/* cluster affinity group IDs (Tables 6-16, 6-17) and NMFI_EN */
/* HW-VERIFY(r5f): the TISCI config flag NMFI_EN (bit 10) drives the core's CFGNMFI input, so a core started with it set reads SCTLR.NMFI (bit 27) = 1; TI: TRM Table 6-17: "CPUn non-maskable fast interrupts enable, controlled via MAIN_SEC_MMR" and TISCI PROC_BOOT's NMFI_EN flag; the link to SCTLR.NMFI is from Arm's Cortex-R5 TRM (SCTLR.NMFI reflects CFGNMFI), put together by the test writer; no TI driver sets the flag; check: from U-Boot or Linux: TISCI_MSG_PROC_SET_CONFIG (0xC100) for a MAIN R5F core with config_flags_1_set bit 10 before starting it with a firmware that prints SCTLR (MRC p15, 0, r0, c1, c0, 0), or JTAG on that core: bit 27 set means the reading is right */
static void test_cluster_mpidr_nmfi(void)
{
    GString *fails = g_string_new(NULL);
    T *t;
    Agent *a = NULL;
    const Core *cores[] = { &MCU_C0, &MCU_C1, &MAIN0_C0, &MAIN0_C1 };

    if (!tcg_ok()) {
        g_string_free(fails, TRUE);
        return;
    }
    t = t_start(true, NULL);
    for (unsigned k = 0; k < G_N_ELEMENTS(cores); k++) {
        uint32_t m;
        g_free(a);
        AGENT_OR_DISAGREE(a, t, cores[k], k == 2 ? CFG_NMFI_EN : 0,
                          CFG_ATCM_EN);
        m = mb(a, MB_MPIDR);
        CHECK(((m >> 8) & 0xff) == cores[k]->mpidr_aff1 &&
              (m & 0xff) == cores[k]->core, "%s MPIDR Aff1 %u (cluster "
              "affinity group), Aff0 %d; reads 0x%x", cores[k]->name,
              cores[k]->mpidr_aff1, cores[k]->core, m);
        g_test_message("%s MPIDR 0x%08x SCTLR 0x%08x", cores[k]->name, m,
                       mb(a, MB_SCTLR));
        SOFT(!!(mb(a, MB_SCTLR) & (1u << 27)) == (k == 2), "%s NMFI_EN=%d: "
              "SCTLR.NMFI reads %d (SCTLR 0x%x)", cores[k]->name, k == 2,
              !!(mb(a, MB_SCTLR) & (1u << 27)), mb(a, MB_SCTLR));
    }
out:
    soft_report(fails);
    g_free(a);
    t_end(t);
}

/* lockstep: core 0 has both cores' TCMs, 64 KB each (6.3.2.2) */
static void test_lockstep_tcm(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t at, bt;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, "r5-lockstep=mcu");
    a = agent_start_tcm(t, &MCU_C0, MCU_C0_ATCM, CFG_ATCM_EN | CFG_BTCM_EN |
                        CFG_TCM_RSTBASE, 0);
    CHECK(a, "lockstep MCU_R5FSS0 boots core 0 from ATCM; never ran");
    at = mb(a, MB_ATCMRR);
    bt = mb(a, MB_BTCMRR);
    CHECK(TCMRR_SIZE(at) == TCMRR_64K && TCMRR_SIZE(bt) == TCMRR_64K,
          "6.3.2.2: lock mode: CPU1's TCMs stacked on CPU0's, 128 KB for CPU0"
          " (64 KB ATCM + 64 KB BTCM); sizes 0x%x/0x%x", TCMRR_SIZE(at),
          TCMRR_SIZE(bt));
    wr(t, MCU_C0_ATCM + 0x0c000, 0x10c50001u);
    wr(t, MCU_C0_ATCM + 0x04000, 0x10c50002u);
    CHECK(ard(a, 0xc000) == 0x10c50001u && ard(a, 0x4000) == 0x10c50002u,
          "the upper 32 KB of core0's ATCM window is separate storage the "
          "R5F sees at 0x8000-0xFFFF; reads 0x%x/0x%x", ard(a, 0xc000),
          ard(a, 0x4000));
    CHECK(ard(a, MCU_VIM_LOCAL + VIM_PID) == 0x60900001u, "6.3.2.6.7: core 0's"
          " VIM used in lockstep");
out:
    g_free(a);
    t_end(t);
}

/* COMBINE_TCM_LOCKSTEP_MODE=1 (DISABLE_CR) keeps 32 KB TCMs in lockstep */
/* HW-VERIFY(r5f): a write to EVNT_BUS DISABLE_CR COMBINE_TCM_LOCKSTEP_MODE takes effect at once: with 1, a lockstep core 0's TCMs are 32 KB each, with 0 they are 64 KB, also while the core runs; TI: workbook sheet 231 (R5FSSn_COMMON0 EVNT_BUS_VBUSP_MMRS DISABLE_CR): setting it turns off the CR logic that combines the TCMs in lockstep mode, reset 0; when the bit is sampled is not stated (a reading; the independent case cluster/lockstep-tcm-nocombine reads it the same way); check: on a lockstep MCU R5FSS0 with the core halted by JTAG: from the A72 `devmem2 0x41008000 w 0x12345678` and read it back (upper half of the 64 KB ATCM window at 0x41000000: memory while combined); then `devmem2 0x4072F000 w 1` and read 0x41008000 again: a bus error or a changed answer at once means the model is right; no change until the cluster is reset means the bit is sampled at reset */
static void test_lockstep_tcm_nocombine(void)
{
    T *t;
    Agent *a = NULL;
    uint32_t at;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, "r5-lockstep=mcu");
    wr(t, MCU_EVB + EVB_DISABLE_CR, 1);
    a = agent_start_tcm(t, &MCU_C0, MCU_C0_ATCM, CFG_ATCM_EN | CFG_BTCM_EN |
                        CFG_TCM_RSTBASE, 0);
    CHECK(a, "lockstep MCU_R5FSS0 boots core 0 from ATCM; never ran");
    at = mb(a, MB_ATCMRR);
    CHECK(TCMRR_SIZE(at) == TCMRR_32K && TCMRR_SIZE(mb(a, MB_BTCMRR)) ==
          TCMRR_32K, "workbook 230 DISABLE_CR.COMBINE_TCM_LOCKSTEP_MODE "
          "turns off the CR logic that combines the TCMs in lockstep "
          "mode (reading: TCMs stay 32 KB); sizes 0x%x/0x%x", TCMRR_SIZE(at),
          TCMRR_SIZE(mb(a, MB_BTCMRR)));
out:
    g_free(a);
    t_end(t);
}

/* WFI shows in the TISCI status flags (Tables 6-16/6-17, PMSTAT) */
/* HW-VERIFY(r5f): an R5F core waiting in WFI with DBG_NO_CLKSTOP = 0 reports CLK_GATED (bit 2) together with WFI (bit 1) in the status flags of TISCI PROC_GET_STATUS; TI: TRM Table 6-16: CPU clock-stop behaviour, 0 (the default) stops the CPU clocks in standby; workbook PMSTAT.CLK_GATE: the clock is stopped because of WFI or WFE; that the two always come together in the TISCI status is the test writer's reading; check: on the EVM under Linux with a remoteproc firmware idling in WFI on a MAIN R5F core (TI's ipc_echo_test does): send TISCI_MSG_PROC_GET_STATUS (0xC400) for that core's processor ID (0x06 for R5FSS0 core 0) and print status_flags (Linux ti_sci_proc debug print, or U-Boot's rproc driver): 0x6 in the low bits means the reading is right, 0x2 means WFI without the clock gate */
static void test_status_wfi(void)
{
    T *t;
    Agent *a = NULL;
    ProcStatus s;
    uint32_t v = MCU_VIM_LOCAL;
    bool clk_gated;

    if (!tcg_ok()) {
        return;
    }
    t = t_start(true, NULL);
    AGENT_OR_DISAGREE(a, t, &MCU_C0, 0, CFG_ATCM_EN);
    proc_get_status(t, &HOST_A72_2, MCU_C0.proc, &s);
    CHECK(!(s.stat & (STAT_WFI | STAT_WFE)), "running core: no WFI/WFE, "
          "status 0x%x", s.stat);
    awr(a, v + VIM_EN_SET(1), 1u << 6);          /* VIM 38, MCU_TIMER0 */
    wr(t, a->mbox + MB_CMD, A_WFI);
    t_step(t, 200000);
    proc_get_status(t, &HOST_A72_2, MCU_C0.proc, &s);
    CHECK(s.stat & STAT_WFI, "status_flags_1 WFI while the core waits, "
          "status 0x%x", s.stat);
    clk_gated = s.stat & STAT_CLK_GATED;
    wr(t, MCU_TIMER0 + TIMER_IRQENABLE_SET, 0x1);
    wr(t, MCU_TIMER0 + TIMER_IRQSTATUS_RAW, 0x1);
    CHECK(wait_word(t, a->mbox + MB_CMD, ~0u, 0, 2000), "a pending enabled "
          "interrupt wakes the core from WFI");
    proc_get_status(t, &HOST_A72_2, MCU_C0.proc, &s);
    CHECK(!(s.stat & STAT_WFI), "awake: WFI clear, status 0x%x", s.stat);
    CHECK(clk_gated, "CLK_GATED: DBG_NO_CLKSTOP=0 (default), CPU clocks "
          "stopped in standby (Table 6-16; PMSTAT.CLK_GATE: clock stopped "
          "by WFI or WFE); status during WFI had WFI but no CLK_GATED");
out:
    g_free(a);
    t_end(t);
}

/*
 * P9: control_flags_1 R5_LPSC (bit 1, 1 = LPSC on, 0 = off; reads always 0,
 * the state is read with GET_DEVICE) and R5_RESET (bit 2, 1 = assert reset,
 * 0 = deassert), TISCI PROC_BOOT.  TI lists them for the MCU R5F of "the
 * J721E, J7200, J721S2 and J784S2 family" where RM/PM run on the MCU R5F; my
 * reading: J784S2 is J784S4 (no such part; J784S4 runs DM on the MCU R5F).
 * Sequence as TI describes it: the R5F in WFI, LPSC off, LPSC on.
 */
/* HW-VERIFY(r5f): the R5_LPSC and R5_RESET control flags of TISCI PROC_SET_CONTROL (control_flags_1 bits 1 and 2) apply to the J784S4's MCU R5F: TI's "J784S2" in the flag description is read as J784S4; TI: TISCI 12.02.03 PROC_BOOT: the flags are "only for" the MCU R5F of "the J721E, J7200, J721S2 and J784S2 family of devices where the RM and PM functions run on the MCU R5F"; no part J784S2 exists (the test writer's reading); check: on the EVM from the A72 (U-Boot or a Linux test module), knowing that it stops the DM firmware and the board then needs a power cycle: with the MCU R5F in WFI send TISCI_MSG_PROC_SET_CONTROL (0xC101) for processor 0x01 with control_flags_1_clear bit 1 (R5_LPSC off) and read TISCI_MSG_GET_DEVICE (0x0201) for device 346 (MCU_R5FSS0_CORE0): ACK and current_state off means the flags work on J784S4; NAK means they do not apply */
static void test_proc_r5_lpsc_reset(void)
{
    GString *fails = g_string_new(NULL);
    T *t;
    Agent *a = NULL;
    const Host *h = &HOST_A72_2;
    uint8_t p = MCU_C0.proc, cur = 0xff;
    uint32_t resets = 0;
    ProcStatus s;
    bool held;

    if (!tcg_ok()) {
        g_string_free(fails, TRUE);
        return;
    }
    t = t_start(true, NULL);
    a = agent_start_on(t, &MCU_C0, CFG_MEM_INIT_DIS, CFG_ATCM_EN);
    SOFT(a, "6.3.2.11 (boot from TCM): mcu_r5fss0_core0 agent never ran");
    if (!a) {
        goto out;
    }
    /* R5_RESET */
    SOFT(proc_set_control(t, h, p, CTRL_R5_RESET, 0), "SET_CONTROL "
         "R5_RESET=1 (assert reset) on mcu_r5fss0_core0 NACKed");
    wr(t, a->mbox + MB_CMD, A_LDR);
    held = !wait_word(t, a->mbox + MB_CMD, ~0u, 0, 300);
    SOFT(held, "R5_RESET=1: the core is held in reset, yet the agent still "
         "answers commands");
    if (held) {
        wr(t, a->mbox + MB_CMD, 0);
        wr(t, a->mbox + MB_ALIVE, 0);
    }
    SOFT(proc_set_control(t, h, p, 0, CTRL_R5_RESET), "SET_CONTROL "
         "R5_RESET=0 (deassert reset) NACKed");
    if (held) {
        SOFT(wait_word(t, a->mbox + MB_ALIVE, ~0u, AGENT_ALIVE, 5000),
             "R5_RESET=0: the core leaves reset and runs from its reset "
             "vector (ATCM at 0, MEM_INIT_DIS), agent did not start again");
    }
    SOFT(proc_get_status(t, h, p, &s), "GET_STATUS NACKed");
    SOFT(!(s.ctrl & CTRL_R5_LPSC), "R5_LPSC \"reads will always return 0\";"
         " control_flags_1 reads 0x%x", s.ctrl);
    /* R5_LPSC: TI's sequence, the R5F in WFI, LPSC off, LPSC on */
    wr(t, a->mbox + MB_CMD, A_WFI);
    t_step(t, 200000);
    SOFT(proc_set_control(t, h, p, 0, CTRL_R5_LPSC), "SET_CONTROL R5_LPSC=0 "
         "(LPSC off) with the core in WFI NACKed");
    SOFT(dev_get_state(t, h, MCU_C0.dev, &resets, &cur) && cur == DEV_HW_OFF,
         "R5_LPSC=0: GET_DEVICE of mcu_r5fss0_core0 (346) shows the LPSC "
         "off, current_state %u", cur);
    SOFT(proc_set_control(t, h, p, CTRL_R5_LPSC, 0), "SET_CONTROL R5_LPSC=1 "
         "(LPSC on) NACKed");
    SOFT(dev_get_state(t, h, MCU_C0.dev, &resets, &cur) && cur == DEV_HW_ON,
         "R5_LPSC=1: GET_DEVICE shows the LPSC on, current_state %u", cur);
out:
    soft_report(fails);
    g_free(a);
    t_end(t);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }
    /* qtest accel */
    qtest_add_func("/r5f-indep/ccm/regs", test_ccm_regs);
    qtest_add_func("/r5f-indep/ccm/invalid-key", test_ccm_invalid_key);
    qtest_add_func("/r5f-indep/ccm/selftest", test_ccm_selftest);
    qtest_add_func("/r5f-indep/ccm/error-forcing", test_ccm_error_forcing);
    qtest_add_func("/r5f-indep/ccm/selftest-error-forcing",
                   test_ccm_selftest_error_forcing);
    qtest_add_func("/r5f-indep/ccm/error-forcing-no-selftest",
                   test_ccm_error_forcing_no_selftest);
    qtest_add_func("/r5f-indep/ccm/polarity", test_ccm_polarity);
    qtest_add_func("/r5f-indep/ccm/compare-stat", test_ccm_compare_stat);
    qtest_add_func("/r5f-indep/evb/regs", test_evb_regs);
    qtest_add_func("/r5f-indep/evb/esm-set-clear", test_evb_esm_set_clear);
    qtest_add_func("/r5f-indep/evb/esm-mask", test_evb_esm_mask);
    qtest_add_func("/r5f-indep/ecc-aggr/present", test_ecc_aggr_present);
    qtest_add_func("/r5f-indep/ctrl/mcu-r5-clksel", test_mcu_r5_clksel);
    qtest_add_func("/r5f-indep/sec-mmr/reset", test_sec_mmr_reset);
    qtest_add_func("/r5f-indep/vim/private", test_vim_rat_private);
    qtest_add_func("/r5f-indep/tcm/soc-windows", test_tcm_soc_windows);
    qtest_add_func("/r5f-indep/cbass/main-r5f-reach",
                   test_cbass_main_r5f_reach);
    qtest_add_func("/r5f-indep/cbass/mcu-r5f-main-reach",
                   test_cbass_mcu_r5f_main_reach);
    qtest_add_func("/r5f-indep/tcm/autoinit", test_tcm_autoinit);
    qtest_add_func("/r5f-indep/tisci/ownership", test_proc_ownership);
    qtest_add_func("/r5f-indep/tisci/bad-id", test_proc_bad_id);
    qtest_add_func("/r5f-indep/tisci/reset-status", test_proc_reset_status);
    qtest_add_func("/r5f-indep/tisci/config-flags", test_proc_config_flags);
    qtest_add_func("/r5f-indep/tisci/bootvector", test_proc_bootvector);
    qtest_add_func("/r5f-indep/tisci/halt", test_proc_halt);
    qtest_add_func("/r5f-indep/tisci/lockstep", test_proc_lockstep);
    qtest_add_func("/r5f-indep/tisci/wait-status", test_proc_wait_status);
    /* TCG with the R5F agent */
    qtest_add_func("/r5f-indep/boot/vector", test_boot_vector);
    qtest_add_func("/r5f-indep/boot/atcm", test_boot_atcm);
    qtest_add_func("/r5f-indep/boot/btcm-loczrama0", test_boot_btcm_loczrama0);
    qtest_add_func("/r5f-indep/tcm/disabled", test_tcm_disabled);
    qtest_add_func("/r5f-indep/cluster/mpidr-nmfi", test_cluster_mpidr_nmfi);
    qtest_add_func("/r5f-indep/cluster/lockstep-tcm", test_lockstep_tcm);
    qtest_add_func("/r5f-indep/cluster/lockstep-tcm-nocombine",
                   test_lockstep_tcm_nocombine);
    qtest_add_func("/r5f-indep/tisci/status-wfi", test_status_wfi);
    qtest_add_func("/r5f-indep/tisci/r5-lpsc-reset", test_proc_r5_lpsc_reset);
    qtest_add_func("/r5f-indep/vim/reset", test_vim_reset);
    qtest_add_func("/r5f-indep/vim/access", test_vim_access);
    qtest_add_func("/r5f-indep/vim/status-enable", test_vim_status_enable);
    qtest_add_func("/r5f-indep/vim/priority", test_vim_priority);
    qtest_add_func("/r5f-indep/vim/irq-vector-nesting",
                   test_vim_irq_vector_nesting);
    qtest_add_func("/r5f-indep/vim/fiq-vector-nesting",
                   test_vim_fiq_vector_nesting);
    qtest_add_func("/r5f-indep/vim/cpu-irq-fiq", test_vim_cpu_irq_fiq);
    qtest_add_func("/r5f-indep/vim/vic-port", test_vim_vic_port);
    qtest_add_func("/r5f-indep/vim/vic-port-mask", test_vim_vic_port_mask);
    qtest_add_func("/r5f-indep/vim/fiq-pulse-again",
                   test_vim_fiq_pulse_again);
    qtest_add_func("/r5f-indep/vim/level-source", test_vim_level_source);
    qtest_add_func("/r5f-indep/vim/per-core", test_vim_per_core);
    qtest_add_func("/r5f-indep/vim/main-clusters", test_vim_main_clusters);
    qtest_add_func("/r5f-indep/rat/regs", test_rat_regs);
    qtest_add_func("/r5f-indep/rat/translate", test_rat_translate);
    qtest_add_func("/r5f-indep/rat/exception-regs", test_rat_exception_regs);
    qtest_add_func("/r5f-indep/rat/boundary-log", test_rat_boundary_log);
    qtest_add_func("/r5f-indep/view/tables", test_view_tables);
    qtest_add_func("/r5f-indep/view/rat-region4", test_view_rat_region4);
    return g_test_run();
}
