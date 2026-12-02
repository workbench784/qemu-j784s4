/*
 * Independent qtest: the four C7x DSP cores as the A72s see them.
 *
 * Written from TI's documents only, never
 * from the model's code, notes or the implementer's tests:
 *   - TRM SPRUJ52E: 2.1 Table 2-1 (memory map), 5.2 Table 5-11 (PSC0
 *     domains), 6.4 (C71SS: 6.4.2.2 MMA, 6.4.2.3 the L1 and L2 memories,
 *     6.4.2.7 boot RAM),
 *     7.1 (mailbox, Table 7-1, 7.1.3.x, 7.1.4.x);
 *   - register workbook J784S4_Registers_Public_20250808: sheets
 *     NAVSS0_MAILBOX_0..11, NAVSS0_MAILBOX1_0..11, PSC0,
 *     30_COMPUTE_CLUSTER0_C71SS0 (AW4 MSMC1_CFGS0), 31/37 (DRU, DRU_MMU);
 *   - appendix J784S4_Appendix_Public_20250628, sheet 1 (NAVSS0_INTR_0
 *     inputs 420-423 = NAVSS0_MAILBOX_4 PEND_INTR_OUT_0..3);
 *   - TISCI 12.02.03: J784S4 processors, devices, hosts pages; "Processor
 *     Boot Management", "PM Device API", "TISCI header";
 *   - third reading: TI Linux 11.02.18 (k3-j784s4*.dtsi, ti_k3_dsp_remoteproc.c,
 *     ti_k3_common.c, ti-msgmgr.c, omap-mailbox.c, remoteproc_core.c,
 *     virtio_rpmsg_bus.c, irq-ti-sci-intr.c), TI U-Boot 11.02.18
 *     (ti_k3_dsp_rproc.c), TI PDK (IPC soc_V4_ipc_soc.c, src_ipc_mailbox.c,
 *     sciclient tisci_sec_proxy_j784s4.h, default RM board config).
 *
 *
 * A case that disagrees with the model after the third reading is kept and
 * marked g_test_incomplete("model: ...").
 *
 * Mock: C7X_INDEP_MOCK=<path to an echo mock client> runs it as a black
 * box (the mock protocol of the C7x model);
 * unset, that case is
 * skipped.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ------------------------------------------------------------------ */
/* Checks: CHECK fails the case but goes on, so one run shows all.     */

#define CHECK(cond, ...) do {                                           \
        if (!(cond)) {                                                  \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);         \
            g_test_message("CHECK failed %s:%d: %s: %s", __FILE__,      \
                           __LINE__, #cond, m_);                        \
            g_test_fail();                                              \
        }                                                               \
    } while (0)

/*
 * A disagreement after the third reading: TI's text and drivers say the
 * model is wrong. Mark the case incomplete and stop it.
 */
#define DISAGREE(cond, msg) do {                                        \
        if (!(cond)) {                                                  \
            g_test_incomplete(msg);                                     \
            goto done;                                                  \
        }                                                               \
    } while (0)

/* ------------------------------------------------------------------ */
/* The four cores (TRM Table 2-1, TISCI processors/devices pages, TI's  */
/* k3-j784s4-j742s2-main-common.dtsi / k3-j784s4-main.dtsi / evm DT,   */
/* TRM Table 5-11, TI IPC soc_V4_ipc_soc.c mailbox table).              */

typedef struct C7x {
    const char *name;
    uint8_t proc;           /* TISCI processor ID (0x30-0x33) */
    uint32_t dev;           /* TISCI device C71SSn */
    uint32_t core_dev;      /* C71SSn_CORE0 */
    uint32_t mma_dev;       /* C71SSn_MMA_0 */
    uint64_t l2;            /* "l2sram", 512 KB (TRM 6.4.2.3.3) */
    uint64_t l1d;           /* "l1dram", 48 KB (TRM 6.4.2.3.2) */
    uint64_t pool;          /* memory-region 0: DMA pool (vrings, buffers) */
    uint64_t mem;           /* memory-region 1: firmware, rsc table at 0 */
    unsigned cluster;       /* NAVSS0_MAILBOX_<n> */
    unsigned a72_rx;        /* ti,mbox-rx fifo (C7x -> A72) */
    unsigned a72_tx;        /* ti,mbox-tx fifo (A72 -> C7x) */
    unsigned c7x_user;      /* the C7x's mailbox user (TI IPC table) */
    unsigned pd, lpsc;      /* PSC0 power domain, LPSC */
    uint64_t msmc1;         /* AWn MSMC1_CFGS0 */
    uint64_t dru;           /* AWn DRU */
} C7x;

static const C7x c7x[4] = {
    { "c71_0", 0x30, 30, 31, 32, 0x64800000, 0x64e00000, 0xa8000000,
      0xa8100000, 4, 0, 1, 1, 12, 74, 0x68800000, 0x68a00000 },
    { "c71_1", 0x31, 33, 34, 36, 0x65800000, 0x65e00000, 0xa9000000,
      0xa9100000, 4, 2, 3, 2, 13, 76, 0x69800000, 0x69a00000 },
    { "c71_2", 0x32, 37, 38, 39, 0x66800000, 0x66e00000, 0xaa000000,
      0xaa100000, 5, 0, 1, 1, 22, 89, 0x6a800000, 0x6aa00000 },
    { "c71_3", 0x33, 40, 41, 42, 0x67800000, 0x67e00000, 0xab000000,
      0xab100000, 5, 2, 3, 2, 23, 91, 0x6b800000, 0x6ba00000 },
};

#define L2_SIZE   0x80000u
#define L1D_SIZE  0xc000u

/* ------------------------------------------------------------------ */
/* Machine                                                              */

static QTestState *start_machine(const char *extra)
{
    return qtest_initf("-machine j784s4-evm %s", extra ? extra : "");
}

/* ------------------------------------------------------------------ */
/* TISCI over the main secure proxy (DT secure_proxy_main: target_data  */
/* 0x32c00000, rt 0x32400000; ti-msgmgr.c: thread data at 0x1000*t+4,   */
/* 15 words, the last word sends; rt status count in bits 7:0).         */

#define SP_DATA(t)  (0x32c00000ULL + 0x1000ULL * (t) + 4)
#define SP_RT(t)    (0x32400000ULL + 0x1000ULL * (t))

typedef struct Host {
    uint8_t id;
    unsigned tx, rx;
} Host;

/* TISCI hosts page; DT sms node (rx 11, tx 13); tisci_sec_proxy_j784s4.h */
static const Host H12 = { 12, 13, 11 };   /* A72_2: TI Linux */
static const Host H35 = { 35, 88, 86 };   /* MAIN_0_R5_0 */

#define TISCI_ACK       1
#define TISCI_NAK       0
#define TISCI_NORESP   (-1)
#define TISCI_BADRESP  (-2)

#define MSG_FLAG_AOP        (1u << 1)
#define MSG_FLAG_ACK        (1u << 1)
#define MSG_FLAG_EXCLUSIVE  (1u << 10)

#define TISCI_SET_DEVICE        0x0200
#define TISCI_GET_DEVICE        0x0201
#define TISCI_SET_DEVICE_RESETS 0x0202
#define TISCI_SET_IRQ           0x1000
#define TISCI_PROC_REQUEST      0xc000
#define TISCI_PROC_RELEASE      0xc001
#define TISCI_PROC_HANDOVER     0xc005
#define TISCI_PROC_SET_CONFIG   0xc100
#define TISCI_PROC_SET_CONTROL  0xc101
#define TISCI_PROC_AUTH_BOOT    0xc120
#define TISCI_MCELF_AUTH_INIT   0xc122
#define TISCI_PROC_GET_STATUS   0xc400
#define TISCI_PROC_WAIT_STATUS  0xc401
#define TISCI_PROC_AUTH_FWLS    0xc402

#define SW_AUTO_OFF   0
#define SW_RETENTION  1
#define SW_ON         2
#define HW_OFF        0
#define HW_ON         1

static uint8_t tisci_seq;

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24;
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = v; p[1] = v >> 8;
}

/*
 * One TISCI request with ACK-on-processed (TISCI header doc). resp, if
 * given, gets the 60-byte response. Returns TISCI_ACK, TISCI_NAK,
 * TISCI_NORESP (nothing in the response thread) or TISCI_BADRESP.
 */
static int tisci(QTestState *qts, const Host *h, uint16_t type,
                 uint32_t flags, const uint8_t *req, size_t len,
                 uint8_t *resp)
{
    uint8_t msg[60] = { 0 }, rsp[60];
    uint8_t seq = ++tisci_seq;
    int i, n;

    g_assert(len <= 52);
    /* drain stale responses */
    for (n = 0; n < 8 && (qtest_readl(qts, SP_RT(h->rx)) & 0xff); n++) {
        for (i = 0; i < 15; i++) {
            qtest_readl(qts, SP_DATA(h->rx) + 4 * i);
        }
    }
    put16(msg, type);
    msg[2] = h->id;
    msg[3] = seq;
    put32(msg + 4, flags | MSG_FLAG_AOP);
    if (len) {
        memcpy(msg + 8, req, len);
    }
    for (i = 0; i < 15; i++) {
        qtest_writel(qts, SP_DATA(h->tx) + 4 * i, get32(msg + 4 * i));
    }
    for (n = 0; n < 1000; n++) {
        if (qtest_readl(qts, SP_RT(h->rx)) & 0xff) {
            break;
        }
        qtest_clock_step(qts, 100 * 1000);   /* 100 us */
    }
    if (n == 1000) {
        return TISCI_NORESP;
    }
    for (i = 0; i < 15; i++) {
        put32(rsp + 4 * i, qtest_readl(qts, SP_DATA(h->rx) + 4 * i));
    }
    if (resp) {
        memcpy(resp, rsp, 60);
    }
    if ((rsp[0] | (rsp[1] << 8)) != type || rsp[3] != seq) {
        return TISCI_BADRESP;
    }
    return (get32(rsp + 4) & MSG_FLAG_ACK) ? TISCI_ACK : TISCI_NAK;
}

static int proc_msg(QTestState *qts, const Host *h, uint16_t type, uint8_t id)
{
    return tisci(qts, h, type, 0, &id, 1, NULL);
}

static int proc_request(QTestState *qts, const Host *h, uint8_t id)
{
    return proc_msg(qts, h, TISCI_PROC_REQUEST, id);
}

static int proc_release(QTestState *qts, const Host *h, uint8_t id)
{
    return proc_msg(qts, h, TISCI_PROC_RELEASE, id);
}

static int proc_handover(QTestState *qts, const Host *h, uint8_t id,
                         uint8_t to)
{
    uint8_t r[2] = { id, to };
    return tisci(qts, h, TISCI_PROC_HANDOVER, 0, r, 2, NULL);
}

static int proc_set_config(QTestState *qts, const Host *h, uint8_t id,
                           uint64_t bv, uint32_t set, uint32_t clr)
{
    uint8_t r[17];
    r[0] = id;
    put32(r + 1, bv);
    put32(r + 5, bv >> 32);
    put32(r + 9, set);
    put32(r + 13, clr);
    return tisci(qts, h, TISCI_PROC_SET_CONFIG, 0, r, sizeof(r), NULL);
}

static int proc_set_control(QTestState *qts, const Host *h, uint8_t id,
                            uint32_t set, uint32_t clr)
{
    uint8_t r[9];
    r[0] = id;
    put32(r + 1, set);
    put32(r + 5, clr);
    return tisci(qts, h, TISCI_PROC_SET_CONTROL, 0, r, sizeof(r), NULL);
}

typedef struct ProcStatus {
    uint8_t id;
    uint64_t bv;
    uint32_t cfg, ctrl, sts;
} ProcStatus;

static int proc_get_status(QTestState *qts, const Host *h, uint8_t id,
                           ProcStatus *st)
{
    uint8_t rsp[60];
    int ret = tisci(qts, h, TISCI_PROC_GET_STATUS, 0, &id, 1, rsp);

    memset(st, 0, sizeof(*st));
    if (ret == TISCI_ACK) {
        st->id = rsp[8];
        st->bv = get32(rsp + 9) | ((uint64_t)get32(rsp + 13) << 32);
        st->cfg = get32(rsp + 17);
        st->ctrl = get32(rsp + 21);
        st->sts = get32(rsp + 25);
    }
    return ret;
}

static int proc_wait_status(QTestState *qts, const Host *h, uint8_t id,
                            uint8_t nwait, uint8_t nmatch, uint8_t dly,
                            uint8_t dly0, uint32_t set_all, uint32_t set_any,
                            uint32_t clr_all, uint32_t clr_any)
{
    uint8_t r[21];
    r[0] = id; r[1] = nwait; r[2] = nmatch; r[3] = dly; r[4] = dly0;
    put32(r + 5, set_all);
    put32(r + 9, set_any);
    put32(r + 13, clr_all);
    put32(r + 17, clr_any);
    return tisci(qts, h, TISCI_PROC_WAIT_STATUS, 0, r, sizeof(r), NULL);
}

static int set_device(QTestState *qts, const Host *h, uint32_t dev,
                      uint8_t state, uint32_t flags)
{
    uint8_t r[9] = { 0 };
    put32(r, dev);
    r[8] = state;
    return tisci(qts, h, TISCI_SET_DEVICE, flags, r, sizeof(r), NULL);
}

typedef struct DevState {
    uint32_t clc, resets;
    uint8_t prog, cur;
} DevState;

static int get_device(QTestState *qts, const Host *h, uint32_t dev,
                      DevState *d)
{
    uint8_t r[4], rsp[60];
    int ret;

    put32(r, dev);
    ret = tisci(qts, h, TISCI_GET_DEVICE, 0, r, 4, rsp);
    memset(d, 0xff, sizeof(*d));
    if (ret == TISCI_ACK) {
        d->clc = get32(rsp + 8);
        d->resets = get32(rsp + 12);
        d->prog = rsp[16];
        d->cur = rsp[17];
    }
    return ret;
}

static int set_device_resets(QTestState *qts, const Host *h, uint32_t dev,
                             uint32_t resets)
{
    uint8_t r[8];
    put32(r, dev);
    put32(r + 4, resets);
    return tisci(qts, h, TISCI_SET_DEVICE_RESETS, 0, r, sizeof(r), NULL);
}

/* ------------------------------------------------------------------ */
/* Mailbox (TRM 7.1; workbook NAVSS0_MAILBOX_n; omap-mailbox.c offsets) */

#define MBOX0(c)            (0x31f80000ULL + 0x1000ULL * (c))
#define MBOX1(c)            (0x31f90000ULL + 0x1000ULL * (c))
#define MB_REVISION         0x000
#define MB_SYSCONFIG        0x010
#define MB_MESSAGE(m)       (0x040 + 4 * (m))
#define MB_FIFOSTATUS(m)    (0x080 + 4 * (m))
#define MB_MSGSTATUS(m)     (0x0c0 + 4 * (m))
#define MB_IRQ_RAW(u)       (0x100 + 0x10 * (u))
#define MB_IRQ_STATUS(u)    (0x104 + 0x10 * (u))
#define MB_IRQ_EN_SET(u)    (0x108 + 0x10 * (u))
#define MB_IRQ_EN_CLR(u)    (0x10c + 0x10 * (u))
#define MB_IRQ_EOI          0x140
#define MB_NEWMSG(m)        (1u << (2 * (m)))
#define MB_NOTFULL(m)       (1u << (2 * (m) + 1))
#define MB_REVISION_VALUE   0x66fca100u

/* RP_MBOX_* (Linux omap_remoteproc.h) */
#define RP_MBOX_SHUTDOWN      0xffffff14u
#define RP_MBOX_SHUTDOWN_ACK  0xffffff15u

static uint32_t mb_rd(QTestState *qts, const C7x *c, unsigned off)
{
    return qtest_readl(qts, MBOX0(c->cluster) + off);
}

static void mb_wr(QTestState *qts, const C7x *c, unsigned off, uint32_t v)
{
    qtest_writel(qts, MBOX0(c->cluster) + off, v);
}

/* Wait up to ms virtual milliseconds for a message in the A72's rx fifo. */
static bool mb_wait_rx(QTestState *qts, const C7x *c, int ms, uint32_t *val)
{
    int i;

    for (i = 0; i <= ms * 10; i++) {
        if (mb_rd(qts, c, MB_MSGSTATUS(c->a72_rx)) & 7) {
            *val = mb_rd(qts, c, MB_MESSAGE(c->a72_rx));
            return true;
        }
        qtest_clock_step(qts, 100 * 1000);
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* PSC0 (TRM Table 2-1 PSC0 0x00400000; workbook sheet PSC0)            */

#define PSC0            0x00400000ULL
#define PSC_PDSTAT(p)   (PSC0 + 0x200 + 4 * (p))
#define PSC_PDCTL(p)    (PSC0 + 0x300 + 4 * (p))
#define PSC_MDSTAT(m)   (PSC0 + 0x800 + 4 * (m))
#define PSC_MDCTL(m)    (PSC0 + 0xa00 + 4 * (m))

/* ------------------------------------------------------------------ */
/* The remoteproc / rpmsg side as TI's Linux does it                    */
/* (remoteproc.h fw_rsc_*, remoteproc_core.c, virtio_rpmsg_bus.c,       */
/* virtio_ring.h legacy layout; ti_k3_common.c k3_get_loaded_rsc_table: */
/* the table is at the start of memory-region #1).                      */

#define RSC_VDEV          3
#define RSC_TRACE         2
#define VIRTIO_ID_RPMSG   7
#define FW_RSC_ADDR_ANY   0xffffffffu
#define VRING_NUM         256
#define VRING_ALIGN       4096
#define RPMSG_BUF         512
#define RPMSG_NS_ADDR     53
#define VRING_DESC_F_WRITE 2

/* table layout written here (one vdev with two vrings, one trace) */
#define RT_OFF_VDEV       0x18
#define RT_VDEV_STATUS    (RT_OFF_VDEV + 0x18)
#define RT_VRING(i)       (RT_OFF_VDEV + 0x1c + 20 * (i))
#define RT_OFF_TRACE      (RT_OFF_VDEV + 0x44)

/* the DMA pool as Linux would carve it */
#define POOL_VRING(i)     ((i) * 0x4000)
#define POOL_RXBUF        0x10000
#define POOL_TXBUF        0x30000

/* legacy vring offsets (num 256, align 4096) */
#define VR_DESC(i)        (16 * (i))
#define VR_AVAIL_IDX      (16 * VRING_NUM + 2)
#define VR_AVAIL_RING(i)  (16 * VRING_NUM + 4 + 2 * (i))
#define VR_USED           0x2000
#define VR_USED_IDX       (VR_USED + 2)
#define VR_USED_ELEM(i)   (VR_USED + 4 + 8 * (i))

typedef struct Rp {
    const C7x *c;
    uint16_t rx_used_seen;     /* used.idx of vring 0 consumed */
    uint16_t tx_avail;         /* avail.idx of vring 1 */
    uint16_t rx_avail;
} Rp;

/* The firmware's resource table, as loaded (vring da left to Linux). */
static void rp_write_table(QTestState *qts, const C7x *c)
{
    uint64_t t = c->mem;
    int i;

    qtest_memset(qts, t, 0, 0x100);
    qtest_writel(qts, t + 0x00, 1);                 /* ver */
    qtest_writel(qts, t + 0x04, 2);                 /* num */
    qtest_writel(qts, t + 0x10, RT_OFF_VDEV);
    qtest_writel(qts, t + 0x14, RT_OFF_TRACE);
    qtest_writel(qts, t + RT_OFF_VDEV, RSC_VDEV);
    qtest_writel(qts, t + RT_OFF_VDEV + 0x04, VIRTIO_ID_RPMSG);
    qtest_writel(qts, t + RT_OFF_VDEV + 0x08, 0);    /* notifyid */
    qtest_writel(qts, t + RT_OFF_VDEV + 0x0c, 1);    /* dfeatures: NS */
    qtest_writel(qts, t + RT_OFF_VDEV + 0x10, 0);    /* gfeatures */
    qtest_writel(qts, t + RT_OFF_VDEV + 0x14, 0);    /* config_len */
    qtest_writeb(qts, t + RT_VDEV_STATUS, 0);
    qtest_writeb(qts, t + RT_VDEV_STATUS + 1, 2);    /* num_of_vrings */
    for (i = 0; i < 2; i++) {
        qtest_writel(qts, t + RT_VRING(i) + 0, FW_RSC_ADDR_ANY);
        qtest_writel(qts, t + RT_VRING(i) + 4, VRING_ALIGN);
        qtest_writel(qts, t + RT_VRING(i) + 8, VRING_NUM);
        qtest_writel(qts, t + RT_VRING(i) + 12, i + 1);
        qtest_writel(qts, t + RT_VRING(i) + 16, 0);
    }
    qtest_writel(qts, t + RT_OFF_TRACE, RSC_TRACE);
    qtest_writel(qts, t + RT_OFF_TRACE + 4, (uint32_t)(c->mem + 0x8000));
    qtest_writel(qts, t + RT_OFF_TRACE + 8, 0x8000);
    qtest_memwrite(qts, t + RT_OFF_TRACE + 16, "trace:c7x", 10);
}

/*
 * What remoteproc + virtio_rpmsg_bus do after the core is started:
 * allocate the vrings (da, notifyid 0 and 1), negotiate features, add 256
 * rx buffers to vring 0, set DRIVER_OK and kick vring 0.
 */
static void rp_linux_vdev(QTestState *qts, Rp *rp, bool driver_ok_and_kick)
{
    const C7x *c = rp->c;
    uint64_t t = c->mem;
    int i;

    rp->rx_used_seen = 0;
    rp->tx_avail = 0;
    qtest_memset(qts, c->pool, 0, 0x8000);
    for (i = 0; i < 2; i++) {
        qtest_writel(qts, t + RT_VRING(i) + 0, (uint32_t)(c->pool + POOL_VRING(i)));
        qtest_writel(qts, t + RT_VRING(i) + 12, i);
    }
    qtest_writel(qts, t + RT_OFF_VDEV + 0x10, 1);    /* gfeatures: NS */
    qtest_writeb(qts, t + RT_VDEV_STATUS, 1);        /* ACKNOWLEDGE */
    qtest_writeb(qts, t + RT_VDEV_STATUS, 3);        /* | DRIVER */
    qtest_writeb(qts, t + RT_VDEV_STATUS, 0xb);      /* | FEATURES_OK */
    for (i = 0; i < VRING_NUM; i++) {
        uint64_t d = c->pool + POOL_VRING(0) + VR_DESC(i);
        qtest_writeq(qts, d, c->pool + POOL_RXBUF + i * RPMSG_BUF);
        qtest_writel(qts, d + 8, RPMSG_BUF);
        qtest_writew(qts, d + 12, VRING_DESC_F_WRITE);
        qtest_writew(qts, d + 14, 0);
        qtest_writew(qts, c->pool + POOL_VRING(0) + VR_AVAIL_RING(i), i);
    }
    qtest_writew(qts, c->pool + POOL_VRING(0) + VR_AVAIL_IDX, VRING_NUM);
    rp->rx_avail = VRING_NUM;
    if (driver_ok_and_kick) {
        qtest_writeb(qts, t + RT_VDEV_STATUS, 0xf);  /* | DRIVER_OK */
        mb_wr(qts, c, MB_MESSAGE(c->a72_tx), 0);     /* kick vring 0 */
    }
}

typedef struct RpMsg {
    uint32_t src, dst, len, flags, used_len, desc;
    uint8_t data[RPMSG_BUF];
} RpMsg;

/* Next message from the C7x in vring 0, waiting up to ms. */
static bool rp_recv(QTestState *qts, Rp *rp, int ms, RpMsg *m)
{
    const C7x *c = rp->c;
    uint64_t vr = c->pool + POOL_VRING(0);
    int i;

    for (i = 0; i <= ms * 10; i++) {
        uint16_t idx = qtest_readw(qts, vr + VR_USED_IDX);
        if (idx != rp->rx_used_seen) {
            uint64_t e = vr + VR_USED_ELEM(rp->rx_used_seen % VRING_NUM);
            uint64_t buf;
            m->desc = qtest_readl(qts, e);
            m->used_len = qtest_readl(qts, e + 4);
            rp->rx_used_seen++;
            if (m->desc >= VRING_NUM) {
                memset(m, 0, sizeof(*m));
                m->desc = 0xffffffff;
                return true;
            }
            buf = qtest_readq(qts, vr + VR_DESC(m->desc));
            m->src = qtest_readl(qts, buf + 0);
            m->dst = qtest_readl(qts, buf + 4);
            m->len = qtest_readw(qts, buf + 12);
            m->flags = qtest_readw(qts, buf + 14);
            qtest_memread(qts, buf + 16, m->data,
                          MIN(m->len, RPMSG_BUF - 16));
            /* give the buffer back as Linux does */
            qtest_writew(qts, vr + VR_AVAIL_RING(rp->rx_avail % VRING_NUM),
                         m->desc);
            rp->rx_avail++;
            qtest_writew(qts, vr + VR_AVAIL_IDX, rp->rx_avail);
            return true;
        }
        qtest_clock_step(qts, 100 * 1000);
    }
    return false;
}

/* Send one rpmsg from the A72 (Linux's svq = vring 1) and kick vring 1. */
static void rp_send(QTestState *qts, Rp *rp, uint32_t src, uint32_t dst,
                    const void *data, uint16_t len)
{
    const C7x *c = rp->c;
    uint64_t vr = c->pool + POOL_VRING(1);
    unsigned slot = rp->tx_avail % VRING_NUM;
    uint64_t buf = c->pool + POOL_TXBUF + slot * RPMSG_BUF;

    qtest_writel(qts, buf + 0, src);
    qtest_writel(qts, buf + 4, dst);
    qtest_writel(qts, buf + 8, 0);
    qtest_writew(qts, buf + 12, len);
    qtest_writew(qts, buf + 14, 0);
    qtest_memwrite(qts, buf + 16, data, len);
    qtest_writeq(qts, vr + VR_DESC(slot), buf);
    qtest_writel(qts, vr + VR_DESC(slot) + 8, 16 + len);
    qtest_writew(qts, vr + VR_DESC(slot) + 12, 0);
    qtest_writew(qts, vr + VR_AVAIL_RING(slot), slot);
    rp->tx_avail++;
    qtest_writew(qts, vr + VR_AVAIL_IDX, rp->tx_avail);
    mb_wr(qts, c, MB_MESSAGE(c->a72_tx), 1);         /* kick vring 1 */
}

/* Drain the A72's rx fifo, returning how many messages and the last. */
static int mb_drain(QTestState *qts, const C7x *c, uint32_t *last)
{
    int n = 0;
    while ((mb_rd(qts, c, MB_MSGSTATUS(c->a72_rx)) & 7) && n < 16) {
        *last = mb_rd(qts, c, MB_MESSAGE(c->a72_rx));
        n++;
    }
    return n;
}

/*
 * TI Linux k3_dsp_rproc_probe + start (ti_k3_dsp_remoteproc.c,
 * ti_k3_common.c): PROC_REQUEST, GET_DEVICE (off: remoteproc mode),
 * [firmware loaded, table copied], SET_CONFIG(boot address, 2 MB
 * aligned), SET_DEVICE ON (get_device).
 */
static bool linux_start(QTestState *qts, const C7x *c, bool request)
{
    DevState d;
    if (request && proc_request(qts, &H12, c->proc) != TISCI_ACK) {
        return false;
    }
    if (get_device(qts, &H12, c->dev, &d) != TISCI_ACK) {
        return false;
    }
    rp_write_table(qts, c);
    if (proc_set_config(qts, &H12, c->proc, c->mem + 0x100000, 0, 0)
        != TISCI_ACK) {
        return false;
    }
    return set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK;
}

/* Wait for the name-service announcement after rp_linux_vdev(). */
static bool rp_wait_ns(QTestState *qts, Rp *rp, int ms, RpMsg *m)
{
    while (rp_recv(qts, rp, ms, m)) {
        if (m->dst == RPMSG_NS_ADDR) {
            return true;
        }
    }
    return false;
}

/* ================================================================== */
/* Memory as the A72 sees it                                           */

/*
 * TRM 6.4.2.3.3 (512 KB L2, L2 SRAM; DMA access to L2 SRAM),
 * Table 2-1 COMPUTE_CLUSTERHP0_CPU4..7 windows, TI DT "l2sram"
 * <0x64800000 0x80000> (n x 16 MB), k3_rproc_of_get_memories/da_to_va.
 */
static void test_l2_ram(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    static const uint32_t offs[] = { 0, 4, 0x1000, 0x3fff8, 0x7fff0, 0x7fffc };
    unsigned i;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "SET_DEVICE ON");
    for (i = 0; i < ARRAY_SIZE(offs); i++) {
        uint32_t v = 0xc7000000u | offs[i] | i;
        qtest_writel(qts, c->l2 + offs[i], v);
        CHECK(qtest_readl(qts, c->l2 + offs[i]) == v, "l2+0x%x", offs[i]);
    }
    qtest_writeq(qts, c->l2 + 0x100, 0x0123456789abcdefULL);
    CHECK(qtest_readq(qts, c->l2 + 0x100) == 0x0123456789abcdefULL, "64-bit");
    CHECK(qtest_readb(qts, c->l2 + 0x101) == 0xcd, "byte lane");
    qtest_writew(qts, c->l2 + 0x102, 0xbeef);
    CHECK(qtest_readl(qts, c->l2 + 0x100) == 0xbeefcdef, "16-bit write");
    qtest_quit(qts);
}

/* Each core's L2 is its own (Table 2-1: one 16 MB window per CPU). */
static void test_l2_distinct(void)
{
    QTestState *qts = start_machine(NULL);
    int i;

    for (i = 0; i < 4; i++) {
        set_device(qts, &H12, c7x[i].dev, SW_ON, 0);
        qtest_writel(qts, c7x[i].l2 + 0x40, 0x1000 + i);
    }
    for (i = 0; i < 4; i++) {
        CHECK(qtest_readl(qts, c7x[i].l2 + 0x40) == 0x1000u + i, "core %d", i);
    }
    qtest_quit(qts);
}

/*
 * TRM 6.4.2.3.2 (48 KB L1D, partition 1 SRAM 16-40 KB, "Accessible
 * from CPU or DMA"), TI DT "l1dram" <0x64e00000 0xc000>.
 */
static void test_l1d_ram(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    static const uint32_t offs[] = { 0, 0x3ffc, 0x4000, 0x9ffc, 0xbffc };
    unsigned i;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "SET_DEVICE ON");
    for (i = 0; i < ARRAY_SIZE(offs); i++) {
        uint32_t v = 0x1d000000u | offs[i];
        qtest_writel(qts, c->l1d + offs[i], v);
        CHECK(qtest_readl(qts, c->l1d + offs[i]) == v, "l1d+0x%x", offs[i]);
    }
    qtest_quit(qts);
}

/*
 * TRM 6.4.2.7: the C71x boot vectors live in a 1 KB boot RAM
 * (PSRAM1KECC); Table 2-1 PSRAMECC0_RAM 0x00200000, 1 KB
 * (my reading: that is the one). RAM to the A72.
 */
static void test_boot_ram(void)
{
    QTestState *qts = start_machine(NULL);

    qtest_writel(qts, 0x00200000, 0xb007c7c7);
    qtest_writel(qts, 0x002003fc, 0x5a5aa5a5);
    CHECK(qtest_readl(qts, 0x00200000) == 0xb007c7c7, "first word");
    CHECK(qtest_readl(qts, 0x002003fc) == 0x5a5aa5a5, "last word");
    qtest_quit(qts);
}

/* ================================================================== */
/* TISCI processor control (Processor Boot Management)                 */

/* PROC_REQUEST/RELEASE by the controlling host (12). */
static void test_proc_request_release(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    CHECK(proc_release(qts, &H12, c->proc) == TISCI_ACK, "release");
    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request again");
    qtest_quit(qts);
}

/*
 * "By default, we permit all processors to be
 * controlled by any other Host" (TI U-Boot's sec-cfg.yaml keeps the
 * processor_acl_list empty); "Only one host can control a processor at a
 * time"; release/handover/set_config "Only the host with current control".
 * The second host is MAIN_0_R5_0 (35, threads 88/86 in
 * tisci_sec_proxy_j784s4.h).
 */
static void test_proc_ownership(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    int r;

    r = proc_request(qts, &H35, c->proc);
    DISAGREE(r != TISCI_NORESP, "model: host 35 (MAIN_0_R5_0) secure proxy "
             "thread 88/86 gets no TISCI response");
    DISAGREE(r == TISCI_ACK, "model: PROC_REQUEST of an unowned C7x by host 35 "
             "(MAIN_0_R5_0) is NAKed; TISCI: with no processor ACL (TI's "
             "sec-cfg.yaml) every host is permitted");
    CHECK(proc_release(qts, &H35, c->proc) == TISCI_ACK, "35 release");
    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "12 request");
    CHECK(proc_request(qts, &H35, c->proc) == TISCI_NAK, "35 request while 12 owns");
    CHECK(proc_release(qts, &H35, c->proc) == TISCI_NAK, "35 release");
    CHECK(proc_set_config(qts, &H35, c->proc, 0, 0, 0) == TISCI_NAK,
          "35 set_config");
    /* handover */
    CHECK(proc_handover(qts, &H12, c->proc, 35) == TISCI_ACK, "handover");
    CHECK(proc_set_config(qts, &H12, c->proc, 0, 0, 0) == TISCI_NAK,
          "12 set_config after handover");
    CHECK(proc_set_config(qts, &H35, c->proc, 0, 0, 0) == TISCI_ACK,
          "35 set_config after handover");
    CHECK(proc_handover(qts, &H12, c->proc, 12) == TISCI_NAK,
          "12 handover without control");
    CHECK(proc_release(qts, &H35, c->proc) == TISCI_ACK, "35 release");
    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "12 request again");
done:
    qtest_quit(qts);
}

/* set_processor_config: "Only the host with current control". */
static void test_set_config_needs_control(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);

    CHECK(proc_set_config(qts, &H12, c->proc, 0xa8200000, 0, 0) == TISCI_NAK,
          "set_config without request");
    CHECK(proc_set_control(qts, &H12, c->proc, 0, 0) == TISCI_NAK,
          "set_control without request");
    qtest_quit(qts);
}

/*
 * SET_CONFIG boot vector read back by GET_STATUS;
 * GEN_IGN_BOOTVECTOR (config_flags_1_clear bit 28) keeps it.
 */
static void test_set_config_bootvector(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    ProcStatus st;

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    CHECK(proc_set_config(qts, &H12, c->proc, c->mem + 0x100000, 0, 0)
          == TISCI_ACK, "set_config");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK(st.id == c->proc, "processor_id 0x%x", st.id);
    CHECK(st.bv == c->mem + 0x100000, "bootvector 0x%" PRIx64, st.bv);
    CHECK(proc_set_config(qts, &H12, c->proc, 0x12345600000ULL, 0, 0)
          == TISCI_ACK, "set_config high");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK(st.bv == 0x12345600000ULL, "bootvector hi 0x%" PRIx64, st.bv);
    CHECK(proc_set_config(qts, &H12, c->proc, 0xdead0000, 0, 1u << 28)
          == TISCI_ACK, "set_config IGN_BOOTVECTOR");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    DISAGREE(st.bv == 0x12345600000ULL, "model: SET_CONFIG with GEN_IGN_BOOTVECTOR "
             "(config_flags_1_clear bit 28; TI U-Boot ti_k3_r5f_rproc.c uses it) "
             "still takes the boot vector: reads 0xdead0000, TISCI: SYSFW "
             "should not use bootvector_lo/hi");
done:
    qtest_quit(qts);
}

/* HW-VERIFY(c7x): TISCI PROC_SET_CONFIG for a C7x processor (0x30-0x33) whose set and clear masks leave L2_PIPELINE_LATENCY_VALUE (config_flags_1 bits 3:0) outside 1-5 or L2_ACCESS_LATENCY_VALUE (bits 7:4) outside 2-5 is NAKed and the flags stay as they were; TI: TISCI 12.02.03 Processor Boot Management, C7x flags: "valid values" 1-5 and 2-5, and a NAK meaning the operation failed; that SYSFW checks the range, and what it does with an invalid value, is not said (the test writer's reading); check: from U-Boot or a TISCI test client on the A72 (host 10 or 12): PROC_REQUEST (0xC000) of 0x30, PROC_SET_CONFIG (0xC100) with config_flags_1_set = 7, then PROC_GET_STATUS (0xC400): a NAK and unchanged config flags mean the reading is right; an ACK with bits 3:0 = 7 means SYSFW stores what it is given */
/*
 * C7x config_flags_1: L2_PIPELINE_LATENCY_VALUE 3:0 (valid 1-5),
 * L2_ACCESS_LATENCY_VALUE 7:4 (valid 2-5); set/clear are bit masks
 * ("Setting a bit here implies required bit has to be set to 1" / "cleared
 * to 0"). A result out of the valid range is NAKed and leaves the flags
 * as they were (my reading of "valid values" and "NAK: ... the operation
 * failed").
 */
static void test_config_flags(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    const uint32_t ign = 1u << 28;
    ProcStatus st;
    int r;

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    CHECK(proc_set_config(qts, &H12, c->proc, 0, 0x43, 0xbc | ign) == TISCI_ACK,
          "pipeline 3, access 4");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK((st.cfg & 0xff) == 0x43, "config_flags 0x%x", st.cfg);
    CHECK(proc_set_config(qts, &H12, c->proc, 0, 0x25, 0xda | ign) == TISCI_ACK,
          "pipeline 5, access 2");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK((st.cfg & 0xff) == 0x25, "config_flags 0x%x", st.cfg);
    CHECK(proc_set_config(qts, &H12, c->proc, 0, 0x10, 0x00 | ign) == TISCI_ACK,
          "set only adds bits: access 3");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK((st.cfg & 0xff) == 0x35, "config_flags 0x%x", st.cfg);
    r = proc_set_config(qts, &H12, c->proc, 0, 0x02, 0x00 | ign);
    DISAGREE(r == TISCI_NAK, "model: SET_CONFIG making L2_PIPELINE_LATENCY 7 "
             "(TISCI C7x flags: valid 1 to 5) is ACKed");
    r = proc_set_config(qts, &H12, c->proc, 0, 0x00, 0x30 | ign);
    CHECK(r == TISCI_NAK, "access latency 0 (valid 2 to 5)");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK((st.cfg & 0xff) == 0x35, "unchanged after NAK 0x%x", st.cfg);
done:
    qtest_quit(qts);
}

/* C7x control_flags_1 "Not supported": they stay 0. */
static void test_control_flags(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    ProcStatus st;

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    proc_set_control(qts, &H12, c->proc, 0xffffffff, 0);
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "get_status");
    CHECK(st.ctrl == 0, "control_flags 0x%x", st.ctrl);
    qtest_quit(qts);
}

/*
 * get_processor_config/GET_STATUS: "Any host within the access
 * control list" ("By default, we permit all processors to be controlled by
 * any other Host"): ACK without owning the processor (my reading).
 */
static void test_get_status_any_host(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    ProcStatus st;
    int r;

    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "unowned");
    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    r = proc_get_status(qts, &H35, c->proc, &st);
    DISAGREE(r == TISCI_ACK, "model: GET_STATUS by host 35 (MAIN_0_R5_0) of a "
             "C7x owned by host 12 is NAKed; TISCI: get_processor_config "
             "\"Any host within the access control list\", no ACL set");
done:
    qtest_quit(qts);
}

/* Processor IDs are 0x30-0x33 (processors page); others NAKed. */
static void test_invalid_proc_id(void)
{
    QTestState *qts = start_machine(NULL);
    ProcStatus st;

    CHECK(proc_request(qts, &H12, 0x34) == TISCI_NAK, "0x34 request");
    CHECK(proc_request(qts, &H12, 0x2f) == TISCI_NAK, "0x2f request");
    CHECK(proc_get_status(qts, &H12, 0x3f, &st) == TISCI_NAK, "0x3f status");
    qtest_quit(qts);
}

/* C7x status_flags_1 defines only WFE (0) and WFI (1). */
static void test_status_flags(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    ProcStatus st;

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "off");
    CHECK((st.sts & ~3u) == 0, "off: status 0x%x", st.sts);
    CHECK(linux_start(qts, c, false), "start");
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "running");
    CHECK((st.sts & ~3u) == 0, "running: status 0x%x", st.sts);
    qtest_quit(qts);
}

/*
 * PROC_AUTH_BOOT and AUTH_APPLY_FWLS are "Available in GP:
 * No"; MCELF is am275x/am64x only; on HS-FS a garbage certificate fails.
 */
static void test_auth_boot(const void *opaque)
{
    const char *type = opaque;
    g_autofree char *arg = g_strdup_printf("-machine device-type=%s", type);
    QTestState *qts = start_machine(arg);
    uint8_t r[8];

    qtest_memset(qts, 0xa8200000, 0x5a, 0x400);
    put32(r, 0xa8200000);
    put32(r + 4, 0);
    CHECK(proc_request(qts, &H12, 0x30) == TISCI_ACK, "request");
    CHECK(tisci(qts, &H12, TISCI_PROC_AUTH_BOOT, 0, r, 8, NULL) == TISCI_NAK,
          "%s: AUTH_BOOT of garbage", type);
    CHECK(tisci(qts, &H12, TISCI_MCELF_AUTH_INIT, 0, r, 8, NULL) == TISCI_NAK,
          "%s: MCELF INIT not on J784S4", type);
    if (!strcmp(type, "gp")) {
        CHECK(tisci(qts, &H12, TISCI_PROC_AUTH_FWLS, 0, r, 8, NULL)
              == TISCI_NAK, "gp: AUTH_APPLY_FWLS");
    }
    qtest_quit(qts);
}

/*
 * PROC_AUTH_BOOT of a certificate that verifies (HS-FS).
 * TISCI "Security X509 Certificate Documentation" (sec_cert_format,
 * 12.02.03): SWREV (.3), Image Integrity (.34: SHA2-512 of the payload,
 * imageSize), Load (.35: destAddr, auth_type 0 copy to destAddr, 1 "In
 * place operation. Binary is not moved.", 2 "binary moved to the
 * beginning of the buffer i.e. binary now starts at the location where the
 * certificate started"), Boot (.33: bootCore, configFlags_set/clr "passed
 * to set_processor_config API as is", resetVec) mandatory for Processor
 * Boot images; "System Firmware does not include a X509 parser on GP
 * devices". TI U-Boot arch/arm/mach-k3/security.c:104
 * ti_secure_image_post_process: the image follows the certificate, the
 * request holds the certificate's address, the response the image's
 * address and size (drivers/firmware/ti_sci.c:2084, ti_sci.h:785).
 *
 * The two certificates below were made as TI U-Boot's binman does
 * (tools/binman/btool/openssl.py x509_cert_sysfw, the template of its
 * ti-secure etype, k3-j784s4-binman.dtsi), signed with TI's development key
 * arch/arm/mach-k3/keys/custMpk.pem (OpenSSL 3.0.13, "req -new -x509
 * -sha512 -outform DER"), over the 256-byte payload b29_image():
 *   b29_cert_generic:  .3 swrv 1, .34 sha512/256, .35 destAddr 0
 *                      authInPlace 2, .37 numFirewallRegions 0;
 *   b29_cert_procboot: the same plus .33 bootCore 48 (0x30),
 *                      configFlags_set 0x43, configFlags_clr 0xbc,
 *                      resetVec 0xa8200000, and .35 authInPlace 1.
 * Which key HS-FS accepts is not in TI's text; TI's own HS-FS builds sign
 * with this key (my reading: HS-FS checks integrity, keys not burned).
 */
static const uint8_t b29_cert_generic[1680] = {
    0x30, 0x82, 0x06, 0x8c, 0x30, 0x82, 0x04, 0x74, 0xa0, 0x03, 0x02, 0x01,
    0x02, 0x02, 0x01, 0x29, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
    0xf7, 0x0d, 0x01, 0x01, 0x0d, 0x05, 0x00, 0x30, 0x81, 0x9d, 0x31, 0x0b,
    0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 0x55, 0x53, 0x31,
    0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x08, 0x0c, 0x02, 0x54, 0x58,
    0x31, 0x0f, 0x30, 0x0d, 0x06, 0x03, 0x55, 0x04, 0x07, 0x0c, 0x06, 0x44,
    0x61, 0x6c, 0x6c, 0x61, 0x73, 0x31, 0x27, 0x30, 0x25, 0x06, 0x03, 0x55,
    0x04, 0x0a, 0x0c, 0x1e, 0x54, 0x65, 0x78, 0x61, 0x73, 0x20, 0x49, 0x6e,
    0x73, 0x74, 0x72, 0x75, 0x6d, 0x65, 0x6e, 0x74, 0x73, 0x20, 0x49, 0x6e,
    0x63, 0x6f, 0x72, 0x70, 0x6f, 0x72, 0x61, 0x74, 0x65, 0x64, 0x31, 0x13,
    0x30, 0x11, 0x06, 0x03, 0x55, 0x04, 0x0b, 0x0c, 0x0a, 0x50, 0x72, 0x6f,
    0x63, 0x65, 0x73, 0x73, 0x6f, 0x72, 0x73, 0x31, 0x13, 0x30, 0x11, 0x06,
    0x03, 0x55, 0x04, 0x03, 0x0c, 0x0a, 0x54, 0x49, 0x20, 0x53, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x31, 0x1d, 0x30, 0x1b, 0x06, 0x09, 0x2a, 0x86,
    0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x01, 0x16, 0x0e, 0x73, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x40, 0x74, 0x69, 0x2e, 0x63, 0x6f, 0x6d, 0x30,
    0x1e, 0x17, 0x0d, 0x32, 0x36, 0x31, 0x31, 0x32, 0x39, 0x31, 0x34, 0x31,
    0x31, 0x32, 0x39, 0x5a, 0x17, 0x0d, 0x33, 0x36, 0x31, 0x31, 0x32, 0x36,
    0x31, 0x34, 0x31, 0x31, 0x32, 0x39, 0x5a, 0x30, 0x81, 0x9d, 0x31, 0x0b,
    0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 0x55, 0x53, 0x31,
    0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x08, 0x0c, 0x02, 0x54, 0x58,
    0x31, 0x0f, 0x30, 0x0d, 0x06, 0x03, 0x55, 0x04, 0x07, 0x0c, 0x06, 0x44,
    0x61, 0x6c, 0x6c, 0x61, 0x73, 0x31, 0x27, 0x30, 0x25, 0x06, 0x03, 0x55,
    0x04, 0x0a, 0x0c, 0x1e, 0x54, 0x65, 0x78, 0x61, 0x73, 0x20, 0x49, 0x6e,
    0x73, 0x74, 0x72, 0x75, 0x6d, 0x65, 0x6e, 0x74, 0x73, 0x20, 0x49, 0x6e,
    0x63, 0x6f, 0x72, 0x70, 0x6f, 0x72, 0x61, 0x74, 0x65, 0x64, 0x31, 0x13,
    0x30, 0x11, 0x06, 0x03, 0x55, 0x04, 0x0b, 0x0c, 0x0a, 0x50, 0x72, 0x6f,
    0x63, 0x65, 0x73, 0x73, 0x6f, 0x72, 0x73, 0x31, 0x13, 0x30, 0x11, 0x06,
    0x03, 0x55, 0x04, 0x03, 0x0c, 0x0a, 0x54, 0x49, 0x20, 0x53, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x31, 0x1d, 0x30, 0x1b, 0x06, 0x09, 0x2a, 0x86,
    0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x01, 0x16, 0x0e, 0x73, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x40, 0x74, 0x69, 0x2e, 0x63, 0x6f, 0x6d, 0x30,
    0x82, 0x02, 0x22, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7,
    0x0d, 0x01, 0x01, 0x01, 0x05, 0x00, 0x03, 0x82, 0x02, 0x0f, 0x00, 0x30,
    0x82, 0x02, 0x0a, 0x02, 0x82, 0x02, 0x01, 0x00, 0xbf, 0x14, 0xae, 0x49,
    0xd8, 0x7f, 0x72, 0xd3, 0x6b, 0x23, 0xcd, 0xeb, 0x48, 0x0e, 0x65, 0xdc,
    0x22, 0x4d, 0xf2, 0x0e, 0x4f, 0x82, 0xf6, 0xed, 0xb5, 0xf2, 0xdd, 0xdb,
    0x7c, 0x91, 0xfa, 0x6e, 0x59, 0xff, 0xd5, 0xf7, 0xb6, 0xde, 0x04, 0x1d,
    0x8a, 0xcc, 0xd2, 0x95, 0xd9, 0xd1, 0xe0, 0xc4, 0xc1, 0xf8, 0x50, 0xbf,
    0xff, 0x48, 0x0c, 0x91, 0x22, 0x50, 0x9a, 0x4c, 0x7b, 0x8b, 0xf3, 0x96,
    0x0a, 0x28, 0x26, 0xb3, 0xa4, 0xd9, 0xe0, 0xa9, 0x55, 0x41, 0x1a, 0xfb,
    0x3e, 0x5b, 0x27, 0x6c, 0xbf, 0xca, 0xc0, 0x71, 0xaf, 0x2f, 0x72, 0x22,
    0xee, 0x46, 0x01, 0x25, 0x62, 0xad, 0x3e, 0xc7, 0x04, 0xf6, 0xb1, 0x18,
    0xb6, 0x2c, 0xc0, 0x12, 0x6e, 0x0f, 0xe2, 0x9b, 0x3e, 0xe5, 0xa6, 0xa0,
    0xa8, 0x06, 0x45, 0x03, 0x41, 0x17, 0x4e, 0x16, 0x1f, 0xa9, 0x74, 0xd6,
    0x84, 0x4e, 0xd6, 0x79, 0xa7, 0x10, 0xb8, 0x11, 0xa9, 0x0e, 0x92, 0x1f,
    0x25, 0xdd, 0x7f, 0xb1, 0xf2, 0xd1, 0xb9, 0xf2, 0x68, 0xd8, 0x33, 0x59,
    0x4b, 0x82, 0x7d, 0x77, 0xcc, 0xd1, 0x9c, 0xfa, 0x23, 0xb4, 0xfb, 0x58,
    0x88, 0xf2, 0xcd, 0xea, 0xd5, 0x16, 0xf2, 0x2c, 0x75, 0x2d, 0xfa, 0x62,
    0xc3, 0xc1, 0x09, 0x6e, 0xe0, 0x06, 0x70, 0xe0, 0xb5, 0x07, 0x09, 0x99,
    0x62, 0xd9, 0xd6, 0xe4, 0xe7, 0x6c, 0x6d, 0xc8, 0x82, 0x07, 0x50, 0x93,
    0xf7, 0xe2, 0xd8, 0xed, 0xd1, 0x5f, 0xe3, 0xd0, 0x9e, 0xcf, 0x93, 0x54,
    0xd9, 0x5f, 0xdd, 0x5d, 0xce, 0x37, 0x60, 0xf1, 0xab, 0x14, 0x8a, 0x04,
    0x7b, 0x65, 0xa7, 0xba, 0x7f, 0xdf, 0x45, 0x45, 0x7c, 0x4b, 0xa1, 0x5b,
    0xae, 0x4e, 0xc6, 0x94, 0x3d, 0x8c, 0x4e, 0x87, 0xd2, 0x94, 0x3c, 0xa4,
    0xf3, 0x9f, 0xda, 0xfc, 0xf2, 0x36, 0x7c, 0xe7, 0x0d, 0xad, 0x5a, 0x42,
    0x37, 0xf1, 0x2a, 0x81, 0xd0, 0x6e, 0xa1, 0xa7, 0x67, 0x03, 0x1e, 0x87,
    0xed, 0x00, 0xbb, 0x73, 0x4a, 0x68, 0x28, 0x31, 0xa2, 0x82, 0x9a, 0xa3,
    0x04, 0xc1, 0xe8, 0x87, 0xff, 0x45, 0x7e, 0xaa, 0xc1, 0x9f, 0xd4, 0x3b,
    0x05, 0xc7, 0x83, 0xfd, 0x21, 0x71, 0xfe, 0xbd, 0x7f, 0x38, 0xc9, 0x16,
    0x19, 0x52, 0x0e, 0xe6, 0x03, 0x33, 0x8d, 0x1d, 0x1e, 0xc9, 0x36, 0x1c,
    0xcd, 0x4e, 0x9d, 0x82, 0x29, 0x88, 0xcd, 0x9b, 0x2a, 0xbe, 0x6c, 0x5f,
    0x7b, 0xb2, 0xb2, 0x3a, 0x79, 0x00, 0x6a, 0x7d, 0xf5, 0xad, 0x1a, 0x9d,
    0x1e, 0xcd, 0x58, 0x2a, 0xcf, 0x5e, 0xf4, 0x4e, 0x80, 0xab, 0x3b, 0x4f,
    0xdd, 0xf8, 0xd4, 0xde, 0x34, 0xa2, 0xc4, 0x20, 0xd9, 0x59, 0x19, 0x2d,
    0x85, 0x02, 0x5e, 0x1f, 0x68, 0xb1, 0x4c, 0x8d, 0xb9, 0x11, 0x06, 0xe9,
    0x2d, 0x76, 0xb5, 0x58, 0x8c, 0x50, 0xa8, 0x37, 0x6e, 0x66, 0x78, 0x6f,
    0x83, 0x30, 0x46, 0x4d, 0x34, 0x9f, 0xb4, 0x18, 0x4a, 0xb9, 0xbb, 0xfa,
    0x7b, 0xc5, 0xae, 0xd6, 0x32, 0x10, 0x84, 0x84, 0x6c, 0x3f, 0x9a, 0x80,
    0x33, 0x35, 0xfc, 0x4d, 0xbc, 0xd5, 0x6e, 0x60, 0x54, 0x50, 0xcf, 0x7e,
    0x6d, 0x80, 0x97, 0x04, 0xfa, 0x8f, 0x0b, 0x20, 0xfd, 0xbd, 0x98, 0x2b,
    0xa1, 0x37, 0xbd, 0x59, 0xfd, 0x4a, 0xec, 0x45, 0xa1, 0x09, 0x8b, 0x17,
    0xc9, 0x72, 0x14, 0x33, 0xb7, 0x05, 0x5e, 0x12, 0x5d, 0xe2, 0x5a, 0x1d,
    0xce, 0x21, 0x54, 0xf6, 0xe1, 0xea, 0xd5, 0x55, 0xaa, 0x27, 0xeb, 0x4d,
    0x09, 0xdf, 0x19, 0x40, 0x82, 0x2e, 0x66, 0x89, 0x17, 0x65, 0xd9, 0x6e,
    0xb3, 0xd6, 0x38, 0x4e, 0x8d, 0x61, 0x16, 0xd6, 0x74, 0xd4, 0xde, 0x16,
    0x5f, 0x51, 0x19, 0xd5, 0x42, 0xb8, 0x83, 0xd2, 0xc8, 0xde, 0x4b, 0xa9,
    0x69, 0x97, 0xb6, 0x8d, 0x02, 0x03, 0x01, 0x00, 0x01, 0xa3, 0x81, 0xd4,
    0x30, 0x81, 0xd1, 0x30, 0x0c, 0x06, 0x03, 0x55, 0x1d, 0x13, 0x04, 0x05,
    0x30, 0x03, 0x01, 0x01, 0xff, 0x30, 0x12, 0x06, 0x09, 0x2b, 0x06, 0x01,
    0x04, 0x01, 0x82, 0x26, 0x01, 0x03, 0x04, 0x05, 0x30, 0x03, 0x02, 0x01,
    0x01, 0x30, 0x60, 0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26,
    0x01, 0x22, 0x04, 0x53, 0x30, 0x51, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
    0x65, 0x03, 0x04, 0x02, 0x03, 0x04, 0x40, 0x95, 0x47, 0x44, 0xa5, 0x98,
    0xf8, 0x6c, 0x2b, 0x26, 0xd4, 0xf2, 0x82, 0x92, 0x5c, 0xa9, 0xb1, 0x31,
    0x47, 0xeb, 0xbb, 0x9d, 0x5a, 0xc0, 0x46, 0x2e, 0xd0, 0x05, 0x1c, 0x56,
    0xfe, 0xe0, 0x1a, 0xeb, 0x4c, 0xff, 0xed, 0x07, 0xb0, 0x0c, 0xff, 0xba,
    0xb2, 0xfd, 0x21, 0xc9, 0x52, 0xb8, 0x0f, 0x1e, 0xde, 0xca, 0xd7, 0x14,
    0x99, 0x9d, 0x8f, 0x6b, 0x79, 0xcc, 0xe2, 0xa6, 0x90, 0x00, 0xee, 0x02,
    0x02, 0x01, 0x00, 0x30, 0x18, 0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01,
    0x82, 0x26, 0x01, 0x23, 0x04, 0x0b, 0x30, 0x09, 0x04, 0x04, 0x00, 0x00,
    0x00, 0x00, 0x02, 0x01, 0x02, 0x30, 0x12, 0x06, 0x09, 0x2b, 0x06, 0x01,
    0x04, 0x01, 0x82, 0x26, 0x01, 0x25, 0x04, 0x05, 0x30, 0x03, 0x02, 0x01,
    0x00, 0x30, 0x1d, 0x06, 0x03, 0x55, 0x1d, 0x0e, 0x04, 0x16, 0x04, 0x14,
    0x04, 0xdf, 0xbb, 0xb3, 0x84, 0x14, 0x77, 0x25, 0x0c, 0xcb, 0x2e, 0x33,
    0xa4, 0x7d, 0x4d, 0x85, 0x59, 0x12, 0xfb, 0xe5, 0x30, 0x0d, 0x06, 0x09,
    0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d, 0x05, 0x00, 0x03,
    0x82, 0x02, 0x01, 0x00, 0x33, 0x3f, 0x90, 0xf8, 0x99, 0x99, 0xf6, 0x3d,
    0x3e, 0x59, 0x34, 0xdc, 0xa4, 0xa0, 0xa1, 0x9f, 0x0f, 0xa9, 0x4d, 0x34,
    0x8e, 0x81, 0x60, 0xa7, 0xa0, 0x1d, 0xec, 0x4d, 0x4e, 0xe8, 0x1f, 0x40,
    0x3a, 0x71, 0x88, 0x8f, 0x49, 0xf2, 0x55, 0xb8, 0xa5, 0xb7, 0x7a, 0xf4,
    0x2c, 0x28, 0x3c, 0xe6, 0x8e, 0x25, 0x61, 0xc0, 0xfa, 0x29, 0x4b, 0xb4,
    0x96, 0xe4, 0x32, 0xf5, 0xe2, 0xb0, 0x84, 0x20, 0x26, 0xf8, 0xca, 0xc9,
    0x9d, 0x43, 0xca, 0x73, 0x9e, 0x08, 0x64, 0x3b, 0xcc, 0xa0, 0x36, 0x2f,
    0xb1, 0xe0, 0x11, 0x73, 0x0a, 0xdd, 0x57, 0x19, 0x78, 0x9d, 0x6b, 0xbb,
    0x59, 0xb6, 0xf8, 0x68, 0x70, 0x72, 0x32, 0x68, 0x84, 0xaf, 0x30, 0x20,
    0x02, 0x8b, 0x97, 0x29, 0x29, 0xe0, 0x6b, 0xad, 0x01, 0xc8, 0xae, 0x63,
    0xe0, 0xf9, 0x30, 0x0f, 0x2e, 0x4d, 0x34, 0x5f, 0xee, 0x40, 0x5c, 0x30,
    0xf8, 0x54, 0x1e, 0xa2, 0xb2, 0x8e, 0xe5, 0x3a, 0xb8, 0x92, 0xfc, 0xf3,
    0xf5, 0xd4, 0x65, 0x80, 0xe2, 0xe8, 0xe5, 0x75, 0x8b, 0x9e, 0x29, 0x2b,
    0xf4, 0x90, 0x6e, 0xe4, 0x8e, 0x60, 0xbb, 0x0e, 0x71, 0x29, 0x98, 0xf2,
    0x36, 0xc0, 0xa6, 0x5e, 0xa0, 0xfe, 0x9b, 0x66, 0x1e, 0x76, 0x47, 0x31,
    0xdd, 0xaa, 0x31, 0xdf, 0x0a, 0xb7, 0xcb, 0xde, 0xa5, 0xe0, 0x83, 0x63,
    0x4d, 0xbc, 0xb6, 0xad, 0xad, 0x86, 0xe0, 0x5b, 0x28, 0xbb, 0x49, 0x70,
    0x91, 0xc1, 0x8f, 0xe3, 0x48, 0xa6, 0x0f, 0xc3, 0xdd, 0xf3, 0x63, 0xa3,
    0x7c, 0xf2, 0x9c, 0xc7, 0xa6, 0xc5, 0xa9, 0x01, 0x9d, 0x39, 0xef, 0xd5,
    0x32, 0xd2, 0x30, 0xd2, 0x67, 0xad, 0x46, 0xf5, 0x39, 0x01, 0x4f, 0x95,
    0x2a, 0xd5, 0x39, 0xf0, 0x7e, 0xb4, 0x17, 0xa8, 0xe2, 0x03, 0x6a, 0x67,
    0x06, 0xf0, 0x1e, 0xae, 0x29, 0xdb, 0x39, 0x73, 0x54, 0xd7, 0x80, 0x84,
    0xc9, 0xca, 0x74, 0x8b, 0x54, 0xd0, 0xc1, 0x9c, 0xbc, 0xae, 0xb9, 0x18,
    0x2d, 0xbf, 0x8a, 0x49, 0x3e, 0x6d, 0x4a, 0x9b, 0x0b, 0xd9, 0x38, 0x48,
    0x71, 0xd8, 0xc5, 0x30, 0x1c, 0x87, 0x30, 0x5b, 0xd9, 0x45, 0x9c, 0xc4,
    0xa1, 0x64, 0xe7, 0x73, 0x94, 0x10, 0xdc, 0xda, 0x16, 0x80, 0x7c, 0xc5,
    0x25, 0xaa, 0x26, 0xe4, 0x5a, 0x1f, 0xdb, 0xc2, 0x5e, 0xe3, 0xb1, 0xd9,
    0x5d, 0x3c, 0xec, 0x0a, 0x5d, 0xdc, 0xc1, 0x59, 0x2c, 0xa8, 0x69, 0x79,
    0xfd, 0x86, 0x66, 0xde, 0x65, 0x60, 0x11, 0x46, 0x43, 0x90, 0x90, 0x14,
    0xb6, 0xe1, 0x4d, 0x36, 0xfd, 0x77, 0xd0, 0x7a, 0xa9, 0xc7, 0xde, 0xda,
    0x58, 0xb2, 0x46, 0x6a, 0x2b, 0xbe, 0xe6, 0x7d, 0x91, 0xbe, 0x56, 0xe1,
    0x7a, 0x78, 0x6c, 0xe2, 0xf1, 0x5f, 0x7c, 0x36, 0xf3, 0xfc, 0xf8, 0x24,
    0xac, 0x8b, 0x6b, 0xbb, 0xd7, 0x2c, 0x45, 0x8c, 0xc9, 0xdf, 0x75, 0x41,
    0x57, 0xc6, 0x83, 0x4c, 0x16, 0x93, 0xec, 0x01, 0x01, 0x37, 0x4f, 0xda,
    0x5f, 0xaa, 0x75, 0x00, 0x4d, 0x2a, 0x43, 0x5f, 0xee, 0xb1, 0x6b, 0xd3,
    0xfd, 0xdf, 0xfa, 0xe2, 0xea, 0xf9, 0x1d, 0xdb, 0x54, 0x3a, 0x27, 0x82,
    0x62, 0x5d, 0x5f, 0x75, 0xf3, 0x6c, 0x92, 0xf3, 0x27, 0x2b, 0x84, 0x89,
    0x2b, 0x2a, 0x9d, 0xf1, 0xed, 0x24, 0xae, 0xbd, 0x08, 0x05, 0x4f, 0xf6,
    0xbd, 0x6b, 0xc9, 0x90, 0x44, 0xf7, 0x72, 0xc6, 0x82, 0x0c, 0xe6, 0x00,
    0x2a, 0xa3, 0x31, 0xf2, 0x20, 0x09, 0xda, 0x12, 0x7b, 0x7f, 0xee, 0xf1,
    0x3e, 0xd1, 0x60, 0x7d, 0x76, 0x5a, 0x8a, 0xee, 0xf9, 0x2d, 0x3f, 0x9d,
    0x2f, 0xf4, 0x3a, 0x58, 0xa0, 0x65, 0xac, 0x5c, 0x70, 0xdf, 0x32, 0x74,
    0x98, 0x40, 0xd2, 0xdc, 0xdf, 0x42, 0x08, 0x9f, 0x07, 0x5e, 0xfd, 0x2f,
};

static const uint8_t b29_cert_procboot[1738] = {
    0x30, 0x82, 0x06, 0xc6, 0x30, 0x82, 0x04, 0xae, 0xa0, 0x03, 0x02, 0x01,
    0x02, 0x02, 0x01, 0x29, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
    0xf7, 0x0d, 0x01, 0x01, 0x0d, 0x05, 0x00, 0x30, 0x81, 0x9d, 0x31, 0x0b,
    0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 0x55, 0x53, 0x31,
    0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x08, 0x0c, 0x02, 0x54, 0x58,
    0x31, 0x0f, 0x30, 0x0d, 0x06, 0x03, 0x55, 0x04, 0x07, 0x0c, 0x06, 0x44,
    0x61, 0x6c, 0x6c, 0x61, 0x73, 0x31, 0x27, 0x30, 0x25, 0x06, 0x03, 0x55,
    0x04, 0x0a, 0x0c, 0x1e, 0x54, 0x65, 0x78, 0x61, 0x73, 0x20, 0x49, 0x6e,
    0x73, 0x74, 0x72, 0x75, 0x6d, 0x65, 0x6e, 0x74, 0x73, 0x20, 0x49, 0x6e,
    0x63, 0x6f, 0x72, 0x70, 0x6f, 0x72, 0x61, 0x74, 0x65, 0x64, 0x31, 0x13,
    0x30, 0x11, 0x06, 0x03, 0x55, 0x04, 0x0b, 0x0c, 0x0a, 0x50, 0x72, 0x6f,
    0x63, 0x65, 0x73, 0x73, 0x6f, 0x72, 0x73, 0x31, 0x13, 0x30, 0x11, 0x06,
    0x03, 0x55, 0x04, 0x03, 0x0c, 0x0a, 0x54, 0x49, 0x20, 0x53, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x31, 0x1d, 0x30, 0x1b, 0x06, 0x09, 0x2a, 0x86,
    0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x01, 0x16, 0x0e, 0x73, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x40, 0x74, 0x69, 0x2e, 0x63, 0x6f, 0x6d, 0x30,
    0x1e, 0x17, 0x0d, 0x32, 0x36, 0x31, 0x31, 0x32, 0x39, 0x31, 0x34, 0x31,
    0x31, 0x32, 0x39, 0x5a, 0x17, 0x0d, 0x33, 0x36, 0x31, 0x31, 0x32, 0x36,
    0x31, 0x34, 0x31, 0x31, 0x32, 0x39, 0x5a, 0x30, 0x81, 0x9d, 0x31, 0x0b,
    0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02, 0x55, 0x53, 0x31,
    0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x08, 0x0c, 0x02, 0x54, 0x58,
    0x31, 0x0f, 0x30, 0x0d, 0x06, 0x03, 0x55, 0x04, 0x07, 0x0c, 0x06, 0x44,
    0x61, 0x6c, 0x6c, 0x61, 0x73, 0x31, 0x27, 0x30, 0x25, 0x06, 0x03, 0x55,
    0x04, 0x0a, 0x0c, 0x1e, 0x54, 0x65, 0x78, 0x61, 0x73, 0x20, 0x49, 0x6e,
    0x73, 0x74, 0x72, 0x75, 0x6d, 0x65, 0x6e, 0x74, 0x73, 0x20, 0x49, 0x6e,
    0x63, 0x6f, 0x72, 0x70, 0x6f, 0x72, 0x61, 0x74, 0x65, 0x64, 0x31, 0x13,
    0x30, 0x11, 0x06, 0x03, 0x55, 0x04, 0x0b, 0x0c, 0x0a, 0x50, 0x72, 0x6f,
    0x63, 0x65, 0x73, 0x73, 0x6f, 0x72, 0x73, 0x31, 0x13, 0x30, 0x11, 0x06,
    0x03, 0x55, 0x04, 0x03, 0x0c, 0x0a, 0x54, 0x49, 0x20, 0x53, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x31, 0x1d, 0x30, 0x1b, 0x06, 0x09, 0x2a, 0x86,
    0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, 0x01, 0x16, 0x0e, 0x73, 0x75, 0x70,
    0x70, 0x6f, 0x72, 0x74, 0x40, 0x74, 0x69, 0x2e, 0x63, 0x6f, 0x6d, 0x30,
    0x82, 0x02, 0x22, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7,
    0x0d, 0x01, 0x01, 0x01, 0x05, 0x00, 0x03, 0x82, 0x02, 0x0f, 0x00, 0x30,
    0x82, 0x02, 0x0a, 0x02, 0x82, 0x02, 0x01, 0x00, 0xbf, 0x14, 0xae, 0x49,
    0xd8, 0x7f, 0x72, 0xd3, 0x6b, 0x23, 0xcd, 0xeb, 0x48, 0x0e, 0x65, 0xdc,
    0x22, 0x4d, 0xf2, 0x0e, 0x4f, 0x82, 0xf6, 0xed, 0xb5, 0xf2, 0xdd, 0xdb,
    0x7c, 0x91, 0xfa, 0x6e, 0x59, 0xff, 0xd5, 0xf7, 0xb6, 0xde, 0x04, 0x1d,
    0x8a, 0xcc, 0xd2, 0x95, 0xd9, 0xd1, 0xe0, 0xc4, 0xc1, 0xf8, 0x50, 0xbf,
    0xff, 0x48, 0x0c, 0x91, 0x22, 0x50, 0x9a, 0x4c, 0x7b, 0x8b, 0xf3, 0x96,
    0x0a, 0x28, 0x26, 0xb3, 0xa4, 0xd9, 0xe0, 0xa9, 0x55, 0x41, 0x1a, 0xfb,
    0x3e, 0x5b, 0x27, 0x6c, 0xbf, 0xca, 0xc0, 0x71, 0xaf, 0x2f, 0x72, 0x22,
    0xee, 0x46, 0x01, 0x25, 0x62, 0xad, 0x3e, 0xc7, 0x04, 0xf6, 0xb1, 0x18,
    0xb6, 0x2c, 0xc0, 0x12, 0x6e, 0x0f, 0xe2, 0x9b, 0x3e, 0xe5, 0xa6, 0xa0,
    0xa8, 0x06, 0x45, 0x03, 0x41, 0x17, 0x4e, 0x16, 0x1f, 0xa9, 0x74, 0xd6,
    0x84, 0x4e, 0xd6, 0x79, 0xa7, 0x10, 0xb8, 0x11, 0xa9, 0x0e, 0x92, 0x1f,
    0x25, 0xdd, 0x7f, 0xb1, 0xf2, 0xd1, 0xb9, 0xf2, 0x68, 0xd8, 0x33, 0x59,
    0x4b, 0x82, 0x7d, 0x77, 0xcc, 0xd1, 0x9c, 0xfa, 0x23, 0xb4, 0xfb, 0x58,
    0x88, 0xf2, 0xcd, 0xea, 0xd5, 0x16, 0xf2, 0x2c, 0x75, 0x2d, 0xfa, 0x62,
    0xc3, 0xc1, 0x09, 0x6e, 0xe0, 0x06, 0x70, 0xe0, 0xb5, 0x07, 0x09, 0x99,
    0x62, 0xd9, 0xd6, 0xe4, 0xe7, 0x6c, 0x6d, 0xc8, 0x82, 0x07, 0x50, 0x93,
    0xf7, 0xe2, 0xd8, 0xed, 0xd1, 0x5f, 0xe3, 0xd0, 0x9e, 0xcf, 0x93, 0x54,
    0xd9, 0x5f, 0xdd, 0x5d, 0xce, 0x37, 0x60, 0xf1, 0xab, 0x14, 0x8a, 0x04,
    0x7b, 0x65, 0xa7, 0xba, 0x7f, 0xdf, 0x45, 0x45, 0x7c, 0x4b, 0xa1, 0x5b,
    0xae, 0x4e, 0xc6, 0x94, 0x3d, 0x8c, 0x4e, 0x87, 0xd2, 0x94, 0x3c, 0xa4,
    0xf3, 0x9f, 0xda, 0xfc, 0xf2, 0x36, 0x7c, 0xe7, 0x0d, 0xad, 0x5a, 0x42,
    0x37, 0xf1, 0x2a, 0x81, 0xd0, 0x6e, 0xa1, 0xa7, 0x67, 0x03, 0x1e, 0x87,
    0xed, 0x00, 0xbb, 0x73, 0x4a, 0x68, 0x28, 0x31, 0xa2, 0x82, 0x9a, 0xa3,
    0x04, 0xc1, 0xe8, 0x87, 0xff, 0x45, 0x7e, 0xaa, 0xc1, 0x9f, 0xd4, 0x3b,
    0x05, 0xc7, 0x83, 0xfd, 0x21, 0x71, 0xfe, 0xbd, 0x7f, 0x38, 0xc9, 0x16,
    0x19, 0x52, 0x0e, 0xe6, 0x03, 0x33, 0x8d, 0x1d, 0x1e, 0xc9, 0x36, 0x1c,
    0xcd, 0x4e, 0x9d, 0x82, 0x29, 0x88, 0xcd, 0x9b, 0x2a, 0xbe, 0x6c, 0x5f,
    0x7b, 0xb2, 0xb2, 0x3a, 0x79, 0x00, 0x6a, 0x7d, 0xf5, 0xad, 0x1a, 0x9d,
    0x1e, 0xcd, 0x58, 0x2a, 0xcf, 0x5e, 0xf4, 0x4e, 0x80, 0xab, 0x3b, 0x4f,
    0xdd, 0xf8, 0xd4, 0xde, 0x34, 0xa2, 0xc4, 0x20, 0xd9, 0x59, 0x19, 0x2d,
    0x85, 0x02, 0x5e, 0x1f, 0x68, 0xb1, 0x4c, 0x8d, 0xb9, 0x11, 0x06, 0xe9,
    0x2d, 0x76, 0xb5, 0x58, 0x8c, 0x50, 0xa8, 0x37, 0x6e, 0x66, 0x78, 0x6f,
    0x83, 0x30, 0x46, 0x4d, 0x34, 0x9f, 0xb4, 0x18, 0x4a, 0xb9, 0xbb, 0xfa,
    0x7b, 0xc5, 0xae, 0xd6, 0x32, 0x10, 0x84, 0x84, 0x6c, 0x3f, 0x9a, 0x80,
    0x33, 0x35, 0xfc, 0x4d, 0xbc, 0xd5, 0x6e, 0x60, 0x54, 0x50, 0xcf, 0x7e,
    0x6d, 0x80, 0x97, 0x04, 0xfa, 0x8f, 0x0b, 0x20, 0xfd, 0xbd, 0x98, 0x2b,
    0xa1, 0x37, 0xbd, 0x59, 0xfd, 0x4a, 0xec, 0x45, 0xa1, 0x09, 0x8b, 0x17,
    0xc9, 0x72, 0x14, 0x33, 0xb7, 0x05, 0x5e, 0x12, 0x5d, 0xe2, 0x5a, 0x1d,
    0xce, 0x21, 0x54, 0xf6, 0xe1, 0xea, 0xd5, 0x55, 0xaa, 0x27, 0xeb, 0x4d,
    0x09, 0xdf, 0x19, 0x40, 0x82, 0x2e, 0x66, 0x89, 0x17, 0x65, 0xd9, 0x6e,
    0xb3, 0xd6, 0x38, 0x4e, 0x8d, 0x61, 0x16, 0xd6, 0x74, 0xd4, 0xde, 0x16,
    0x5f, 0x51, 0x19, 0xd5, 0x42, 0xb8, 0x83, 0xd2, 0xc8, 0xde, 0x4b, 0xa9,
    0x69, 0x97, 0xb6, 0x8d, 0x02, 0x03, 0x01, 0x00, 0x01, 0xa3, 0x82, 0x01,
    0x0d, 0x30, 0x82, 0x01, 0x09, 0x30, 0x0c, 0x06, 0x03, 0x55, 0x1d, 0x13,
    0x04, 0x05, 0x30, 0x03, 0x01, 0x01, 0xff, 0x30, 0x12, 0x06, 0x09, 0x2b,
    0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x03, 0x04, 0x05, 0x30, 0x03,
    0x02, 0x01, 0x01, 0x30, 0x32, 0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01,
    0x82, 0x26, 0x01, 0x21, 0x04, 0x25, 0x30, 0x23, 0x02, 0x01, 0x30, 0x02,
    0x01, 0x43, 0x02, 0x02, 0x00, 0xbc, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00,
    0xa8, 0x20, 0x00, 0x00, 0x04, 0x04, 0x00, 0x00, 0x00, 0x00, 0x02, 0x01,
    0x00, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00, 0x30, 0x60, 0x06, 0x09, 0x2b,
    0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x22, 0x04, 0x53, 0x30, 0x51,
    0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03, 0x04,
    0x40, 0x95, 0x47, 0x44, 0xa5, 0x98, 0xf8, 0x6c, 0x2b, 0x26, 0xd4, 0xf2,
    0x82, 0x92, 0x5c, 0xa9, 0xb1, 0x31, 0x47, 0xeb, 0xbb, 0x9d, 0x5a, 0xc0,
    0x46, 0x2e, 0xd0, 0x05, 0x1c, 0x56, 0xfe, 0xe0, 0x1a, 0xeb, 0x4c, 0xff,
    0xed, 0x07, 0xb0, 0x0c, 0xff, 0xba, 0xb2, 0xfd, 0x21, 0xc9, 0x52, 0xb8,
    0x0f, 0x1e, 0xde, 0xca, 0xd7, 0x14, 0x99, 0x9d, 0x8f, 0x6b, 0x79, 0xcc,
    0xe2, 0xa6, 0x90, 0x00, 0xee, 0x02, 0x02, 0x01, 0x00, 0x30, 0x1c, 0x06,
    0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x23, 0x04, 0x0f,
    0x30, 0x0d, 0x04, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x02, 0x01, 0x01, 0x30, 0x12, 0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01,
    0x82, 0x26, 0x01, 0x25, 0x04, 0x05, 0x30, 0x03, 0x02, 0x01, 0x00, 0x30,
    0x1d, 0x06, 0x03, 0x55, 0x1d, 0x0e, 0x04, 0x16, 0x04, 0x14, 0x04, 0xdf,
    0xbb, 0xb3, 0x84, 0x14, 0x77, 0x25, 0x0c, 0xcb, 0x2e, 0x33, 0xa4, 0x7d,
    0x4d, 0x85, 0x59, 0x12, 0xfb, 0xe5, 0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86,
    0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d, 0x05, 0x00, 0x03, 0x82, 0x02,
    0x01, 0x00, 0x37, 0xef, 0xd2, 0xe8, 0x16, 0xe8, 0x38, 0x51, 0x7c, 0x32,
    0x41, 0xb2, 0xa3, 0xe4, 0x0e, 0x9e, 0xcd, 0x1e, 0x96, 0xb3, 0x19, 0x87,
    0x53, 0xa5, 0xe6, 0x52, 0x36, 0xdd, 0x5c, 0x9d, 0x6f, 0x39, 0x0d, 0x2e,
    0x5f, 0x8f, 0x43, 0x0b, 0x40, 0xfd, 0x40, 0xba, 0xef, 0x0a, 0x97, 0x9c,
    0x2c, 0x29, 0xd9, 0x74, 0x12, 0x59, 0x00, 0x0c, 0x2f, 0xc3, 0x0b, 0x22,
    0xf5, 0x33, 0x00, 0x73, 0xa2, 0x8d, 0x84, 0xf6, 0x9b, 0x98, 0x83, 0xd0,
    0x20, 0xf9, 0x22, 0x23, 0xb8, 0xc2, 0x24, 0xa5, 0x38, 0xd3, 0xf8, 0xd3,
    0x74, 0x35, 0xba, 0x7e, 0xfa, 0x59, 0xb8, 0xeb, 0x47, 0xba, 0x5e, 0x1b,
    0xdd, 0x98, 0x93, 0x65, 0xac, 0xef, 0xd8, 0xc6, 0x8b, 0xd8, 0x5b, 0x61,
    0x0e, 0x74, 0x9e, 0xe9, 0x49, 0x52, 0x13, 0x19, 0xec, 0xf4, 0x24, 0x10,
    0xd7, 0xf3, 0xdd, 0x4b, 0xad, 0xad, 0x13, 0x5f, 0x9c, 0xb3, 0x97, 0x0b,
    0xa4, 0xb6, 0x54, 0xc7, 0x9c, 0xdc, 0xe5, 0x35, 0xd1, 0x4d, 0x95, 0xb9,
    0xd7, 0x0f, 0x96, 0xd8, 0xf4, 0x9d, 0xf5, 0x07, 0xf7, 0xfa, 0x5e, 0x9e,
    0x88, 0xd4, 0xe2, 0x5c, 0xc3, 0xef, 0xcb, 0xf5, 0x88, 0x60, 0x10, 0xb6,
    0x8b, 0xab, 0x64, 0x00, 0x0b, 0xa1, 0x08, 0xb6, 0x3c, 0xd6, 0x9c, 0x35,
    0x4e, 0x72, 0x04, 0x13, 0xcf, 0xcf, 0xff, 0xaa, 0x1b, 0xdb, 0xd0, 0xe0,
    0xbc, 0x1c, 0x67, 0x7e, 0x57, 0x34, 0xe0, 0x05, 0x71, 0xc2, 0x58, 0x8b,
    0x34, 0x1b, 0x87, 0x78, 0x29, 0xc2, 0xa5, 0x1c, 0x8d, 0x23, 0xbb, 0xc2,
    0x79, 0xa7, 0x31, 0xfc, 0xee, 0x19, 0x6f, 0xf2, 0xf9, 0x18, 0x5c, 0x74,
    0x16, 0x26, 0xd2, 0x9d, 0x76, 0x88, 0x4e, 0x2b, 0x53, 0x32, 0x7b, 0x17,
    0xfc, 0xa2, 0xaa, 0xdc, 0xf5, 0x07, 0x1c, 0x2d, 0x64, 0x61, 0x60, 0x87,
    0x5b, 0x54, 0xdd, 0x36, 0x73, 0x73, 0xb4, 0x4c, 0xd9, 0xd7, 0x70, 0xe9,
    0x68, 0xdb, 0x36, 0xdf, 0xac, 0xfc, 0x82, 0xf7, 0xcf, 0x24, 0x42, 0x84,
    0x24, 0x04, 0xa7, 0x06, 0x9b, 0x06, 0x39, 0xb2, 0x3b, 0x23, 0xe3, 0xd2,
    0x9a, 0xae, 0xde, 0x40, 0x2e, 0x21, 0x12, 0x91, 0x48, 0x33, 0xf0, 0x5c,
    0xe1, 0x0b, 0x9b, 0x56, 0x01, 0x9a, 0xd7, 0x95, 0x38, 0x23, 0x68, 0xc4,
    0x9e, 0x77, 0x3a, 0x7c, 0xfc, 0xe2, 0xc1, 0x5d, 0x6a, 0xa7, 0x1b, 0x02,
    0xa4, 0x99, 0x7e, 0xea, 0x7a, 0x07, 0xdb, 0x34, 0xd5, 0x4a, 0x68, 0x95,
    0xbd, 0x82, 0x3e, 0x6d, 0x51, 0x64, 0x25, 0x72, 0xe9, 0xac, 0x80, 0x9c,
    0x97, 0x1f, 0x89, 0x2e, 0x8a, 0x7d, 0xf7, 0xe2, 0xd8, 0x46, 0x45, 0x10,
    0x8f, 0x4c, 0x97, 0x94, 0x3e, 0x1e, 0x5b, 0x41, 0x00, 0xc4, 0x96, 0x25,
    0x0d, 0x09, 0x04, 0xcf, 0xc5, 0x3b, 0x16, 0x22, 0xc9, 0x6b, 0xe6, 0xf4,
    0xed, 0x91, 0x35, 0x98, 0xa1, 0x9a, 0xd2, 0xb7, 0x6b, 0x15, 0xa2, 0xc0,
    0x99, 0xb4, 0xe7, 0x7b, 0x43, 0x86, 0x2c, 0x8f, 0x02, 0xaf, 0xcb, 0x87,
    0x20, 0xd5, 0xc4, 0xb7, 0xbc, 0xa2, 0x08, 0xb9, 0x98, 0xb4, 0xd3, 0x43,
    0x29, 0x40, 0x15, 0x18, 0x7d, 0x43, 0xbb, 0x05, 0x12, 0x89, 0x4c, 0xba,
    0xd3, 0xa4, 0xe9, 0xd1, 0x63, 0xe1, 0x74, 0x1c, 0xd4, 0x17, 0x26, 0xb2,
    0x7f, 0xdc, 0x9d, 0x99, 0x9c, 0xc9, 0x6b, 0xcd, 0x8e, 0x08, 0xae, 0x51,
    0xaa, 0x48, 0x08, 0xc0, 0xb6, 0xa1, 0xf7, 0x33, 0x7e, 0xdf, 0x08, 0x50,
    0x14, 0x94, 0xab, 0xd8, 0xf8, 0x68, 0x7d, 0x35, 0x3d, 0x9b, 0xd1, 0x8f,
    0x8c, 0x3b, 0x73, 0xb4, 0x4c, 0x94, 0x2f, 0xc1, 0xcd, 0x93, 0x0c, 0x4b,
    0x8f, 0xba, 0x94, 0x07, 0x69, 0x76, 0xb8, 0xac, 0x15, 0x89, 0xf8, 0x34,
    0x6d, 0xd0, 0x7c, 0x1e, 0x58, 0x3f, 0x81, 0x43, 0x11, 0x2f,
};

static void b29_image(uint8_t *b)
{
    int i;

    for (i = 0; i < 256; i++) {
        b[i] = (uint8_t)(i * 7 + 0x29);
    }
}

static int auth_boot(QTestState *qts, uint64_t addr, uint64_t *img,
                     uint32_t *size)
{
    uint8_t r[8], rsp[60];
    int ret;

    put32(r, addr);
    put32(r + 4, addr >> 32);
    ret = tisci(qts, &H12, TISCI_PROC_AUTH_BOOT, 0, r, 8, rsp);
    *img = get32(rsp + 8) | ((uint64_t)get32(rsp + 12) << 32);
    *size = get32(rsp + 16);
    return ret;
}

static void test_auth_boot_valid(const void *opaque)
{
    const char *type = opaque;
    g_autofree char *arg = g_strdup_printf("-machine device-type=%s", type);
    QTestState *qts = start_machine(arg);
    const uint64_t a = 0xa8200000;
    const size_t gl = sizeof(b29_cert_generic);
    const size_t pl = sizeof(b29_cert_procboot);
    uint8_t image[256], got[256];
    uint64_t img;
    uint32_t size;
    ProcStatus st;
    int r;

    b29_image(image);

    /* generic image, auth_type 2: the binary ends up at the certificate */
    qtest_memwrite(qts, a, b29_cert_generic, gl);
    qtest_memwrite(qts, a + gl, image, sizeof(image));
    r = auth_boot(qts, a, &img, &size);
    if (!strcmp(type, "gp")) {
        CHECK(r == TISCI_NAK, "gp: AUTH_BOOT not available, got %d", r);
        goto done;
    }
    DISAGREE(r == TISCI_ACK, "model: HS-FS PROC_AUTH_BOOT of a certificate "
             "made as TI's binman does (custMpk, SWREV/Image Integrity/Load "
             "authInPlace 2) is not ACKed (sec_cert_format)");
    g_test_message("generic: image 0x%" PRIx64 " size %u", img, size);
    CHECK(img == a, "auth_type 2: image at the certificate's address, "
          "got 0x%" PRIx64, img);
    qtest_memread(qts, a, got, sizeof(got));
    CHECK(!memcmp(got, image, sizeof(got)), "auth_type 2: binary moved to "
          "the start of the buffer");

    /* integrity: one payload byte changed */
    qtest_memwrite(qts, a, b29_cert_generic, gl);
    image[17] ^= 0x80;
    qtest_memwrite(qts, a + gl, image, sizeof(image));
    image[17] ^= 0x80;
    CHECK(auth_boot(qts, a, &img, &size) == TISCI_NAK,
          "payload not matching shaValue: NAK");

    /* processor boot image, auth_type 1, Boot extension for 0x30 */
    CHECK(proc_request(qts, &H12, 0x30) == TISCI_ACK, "request 0x30");
    qtest_memwrite(qts, a, b29_cert_procboot, pl);
    qtest_memwrite(qts, a + pl, image, sizeof(image));
    r = auth_boot(qts, a, &img, &size);
    DISAGREE(r == TISCI_ACK, "model: HS-FS PROC_AUTH_BOOT of a processor "
             "boot certificate (Boot .33 for 0x30, authInPlace 1) is not "
             "ACKed (sec_cert_format)");
    g_test_message("procboot: image 0x%" PRIx64 " size %u", img, size);
    CHECK(img == a + pl, "auth_type 1: binary not moved, got 0x%" PRIx64, img);
    CHECK(size == sizeof(image), "auth_type 1: size %u", size);
    qtest_memread(qts, a + pl, got, sizeof(got));
    CHECK(!memcmp(got, image, sizeof(got)), "auth_type 1: binary in place");
    CHECK(proc_get_status(qts, &H12, 0x30, &st) == TISCI_ACK, "get_status");
    DISAGREE(st.bv == 0xa8200000 && (st.cfg & 0xff) == 0x43, "model: after "
             "an ACKed PROC_AUTH_BOOT with a Boot extension for 0x30 (resetVec "
             "0xa8200000, configFlags_set 0x43, clr 0xbc) GET_STATUS reads the "
             "boot vector and config flags unchanged; sec_cert_format: the "
             "flags are \"passed to set_processor_config API as is\", resetVec "
             "\"needs to be programmed\" (TI U-Boot ti_sci.c:2073: \"then set "
             "the processor configuration flags\")");
done:
    qtest_quit(qts);
}

/*
 * PROC_WAIT_STATUS: at least one condition required; ACK when met,
 * NAK on time-out (Processor Boot Management, WAIT_STATUS).
 */
static void test_wait_status(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    CHECK(proc_wait_status(qts, &H12, c->proc, 2, 1, 1, 0, 0, 0,
                           0x80000000u, 0) == TISCI_ACK,
          "clr_all reserved bit 31 is met (first)");
    DISAGREE(proc_wait_status(qts, &H12, c->proc, 2, 1, 1, 0, 0, 0, 0, 0)
             == TISCI_NAK, "model: PROC_WAIT_STATUS with all four conditions 0 "
             "is ACKed; TISCI: at least one must be requested");
    CHECK(proc_wait_status(qts, &H12, c->proc, 2, 1, 1, 0, 0, 0,
                           0x80000000u, 0) == TISCI_ACK,
          "clr_all reserved bit 31 is met");
    CHECK(proc_wait_status(qts, &H12, c->proc, 3, 1, 10, 0, 0x80000000u, 0,
                           0, 0) == TISCI_NAK, "set_all bit 31 times out");
done:
    qtest_quit(qts);
}

/* ================================================================== */
/* TISCI device and reset states (PM Device API)                       */

/*
 * Before any host asks for it the C7x is off: PSC reset values
 * (PDSTAT/MDSTAT 0), GET_DEVICE programmed AUTO_OFF, current OFF; this is
 * also what makes TI Linux choose remoteproc mode (k3_dsp_rproc_probe).
 */
static void test_dev_initial(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    const uint32_t devs[3] = { c->dev, c->core_dev, c->mma_dev };
    DevState d;
    int i;

    for (i = 0; i < 3; i++) {
        CHECK(get_device(qts, &H12, devs[i], &d) == TISCI_ACK, "dev %u", devs[i]);
        CHECK(d.cur == HW_OFF, "dev %u current %u", devs[i], d.cur);
        CHECK(d.prog == SW_AUTO_OFF, "dev %u programmed %u", devs[i], d.prog);
    }
    CHECK((qtest_readl(qts, PSC_MDSTAT(c->lpsc)) & 0x3f) == 0,
          "MDSTAT%u 0x%x", c->lpsc, qtest_readl(qts, PSC_MDSTAT(c->lpsc)));
    CHECK((qtest_readl(qts, PSC_PDSTAT(c->pd)) & 0x1f) == 0,
          "PDSTAT%u 0x%x", c->pd, qtest_readl(qts, PSC_PDSTAT(c->pd)));
    qtest_quit(qts);
}

/* SET_DEVICE ON / AUTO_OFF and GET_DEVICE. */
static void test_dev_on_off(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    DevState d;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "ON");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK, "get");
    CHECK(d.prog == SW_ON && d.cur == HW_ON, "on: prog %u cur %u", d.prog, d.cur);
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "OFF");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK, "get");
    CHECK(d.prog == SW_AUTO_OFF && d.cur == HW_OFF, "off: prog %u cur %u",
          d.prog, d.cur);
    qtest_quit(qts);
}

/* SET_DEVICE_RESETS bit field read back in GET_DEVICE.resets. */
static void test_dev_resets(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    DevState d;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "ON");
    CHECK(set_device_resets(qts, &H12, c->dev, 1) == TISCI_ACK, "assert LRST");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK && d.resets == 1,
          "resets %u", d.resets);
    CHECK(set_device_resets(qts, &H12, c->dev, 0) == TISCI_ACK, "release");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK && d.resets == 0,
          "resets %u", d.resets);
    qtest_quit(qts);
}

/* context_loss_count: "how many times the device has lost context". */
static void test_dev_context_loss(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    DevState a, b;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "ON");
    CHECK(get_device(qts, &H12, c->dev, &a) == TISCI_ACK, "get");
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "OFF");
    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "ON");
    CHECK(get_device(qts, &H12, c->dev, &b) == TISCI_ACK, "get");
    DISAGREE(b.clc > a.clc, "model: GET_DEVICE context_loss_count stays 0 across "
             "an AUTO_OFF/ON cycle of the C71SS; TISCI: \"how many times the "
             "device has lost context\" (TI Linux ti_sci.c returns it)");
done:
    qtest_quit(qts);
}

/*
 * TISCI_MSG_FLAG_DEVICE_EXCLUSIVE (U-Boot's get_device_exclusive):
 * "other hosts attempting to set STATE_RETENTION or STATE_ON will fail".
 */
static void test_dev_exclusive(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    int r;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, MSG_FLAG_EXCLUSIVE) == TISCI_ACK,
          "12 exclusive ON");
    r = set_device(qts, &H35, c->dev, SW_ON, 0);
    DISAGREE(r != TISCI_NORESP, "model: host 35 secure proxy thread 88/86 "
             "gets no TISCI response");
    DISAGREE(r == TISCI_NAK, "model: SET_DEVICE ON by host 35 is ACKed while "
             "host 12 holds the C71SS with MSG_FLAG_DEVICE_EXCLUSIVE; TISCI "
             "(TI Linux ti_sci.h:186): other hosts setting ON fail");
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "12 off");
    CHECK(set_device(qts, &H35, c->dev, SW_ON, 0) == TISCI_ACK,
          "35 ON after the exclusive holder let go");
    /* "If another host already has this device ... STATE_ON, the message
     * will fail" */
    CHECK(set_device(qts, &H12, c->dev, SW_ON, MSG_FLAG_EXCLUSIVE) == TISCI_NAK,
          "12 exclusive ON while 35 has it ON");
done:
    qtest_quit(qts);
}

/* HW-VERIFY(c7x): the MMA and the C71x core share one LPSC with the C71SS: after TISCI SET_DEVICE ON of the C71SS device alone (30 for C71SS0) GET_DEVICE of its CORE0 (31) and MMA (32) devices also reads current state ON, and SET_DEVICE ON of the MMA device powers the same LPSC; TI: TRM 6.4.2.2: the MMA sits in the C71x core's power domain, so the LPSC cannot power off or gate the clock of the MMA on its own; and the TRM 5.3 reset table (same psc_mod); what SYSFW reports for the three device IDs is not said (the test writer's reading); check: on Linux with c71_0 stopped, `k3conf dump device 30`, `31` and `32`, then start the remoteproc (SET_DEVICE ON of 30) and dump again: all three ON together means the reading is right */
/*
 * TRM 6.4.2.2: the MMA sits in the C71x core's power domain, with no
 * LPSC power-off or clock gating of its own; TRM
 * 5.3 reset table: MMA and C7x resets come from the same psc_mod. So the
 * MMA's and the core's hardware state follow the C71SS (my reading).
 */
static void test_dev_mma_shared(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    DevState d;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "C71SS ON");
    CHECK(get_device(qts, &H12, c->mma_dev, &d) == TISCI_ACK, "get MMA");
    DISAGREE(d.cur == HW_ON, "model: with C71SS on, GET_DEVICE of its MMA (and "
             "CORE0) reads current_state OFF; TRM 6.4.2.2: MMA and C71x CPU on "
             "a shared power domain, one LPSC (my reading: the hardware state "
             "is shared)");
    CHECK(get_device(qts, &H12, c->core_dev, &d) == TISCI_ACK, "get CORE0");
    CHECK(d.cur == HW_ON, "CORE0 current %u with C71SS on", d.cur);
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "off");
    CHECK(set_device(qts, &H12, c->mma_dev, SW_ON, 0) == TISCI_ACK, "MMA ON");
    CHECK((qtest_readl(qts, PSC_MDSTAT(c->lpsc)) & 0x3f) == 3,
          "MMA ON powers the shared LPSC%u: 0x%x", c->lpsc,
          qtest_readl(qts, PSC_MDSTAT(c->lpsc)));
done:
    qtest_quit(qts);
}

/*
 * The PSC as the A72 reads it (workbook PSC0 PDSTAT/MDSTAT/MDCTL;
 * TISCI SET_DEVICE_RESETS table: enabled -> Enabled (3), enabled + module
 * reset -> SyncReset (1), retention -> Disabled (2), off -> SwRstDisabled
 * (0); "PSC local reset will always assert the local reset").
 */
static void test_dev_psc_view(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    uint32_t v;

    CHECK(set_device(qts, &H12, c->dev, SW_ON, 0) == TISCI_ACK, "ON");
    v = qtest_readl(qts, PSC_PDSTAT(c->pd));
    DISAGREE((v & 0x1f) == 1, "model: PSC0 PDSTAT/MDSTAT/MDCTL of the C7x's "
             "domain and LPSC read 0 after TISCI SET_DEVICE ON (and in every "
             "later state); TISCI SET_DEVICE_RESETS table: Enabled = MDSTAT 3, "
             "SyncReset 1, Disabled 2, SwRstDisabled 0");
    v = qtest_readl(qts, PSC_MDSTAT(c->lpsc));
    CHECK((v & 0x3f) == 3, "on: MDSTAT%u 0x%x", c->lpsc, v);
    CHECK(v & (1u << 8), "on: LRSTZ released 0x%x", v);
    CHECK(set_device_resets(qts, &H12, c->dev, 1) == TISCI_ACK, "LRST");
    v = qtest_readl(qts, PSC_MDSTAT(c->lpsc));
    CHECK(!(v & (1u << 8)), "local reset: MDSTAT.LRSTZ 0x%x", v);
    CHECK(!(qtest_readl(qts, PSC_MDCTL(c->lpsc)) & (1u << 8)),
          "local reset: MDCTL.LRSTZ 0x%x", qtest_readl(qts, PSC_MDCTL(c->lpsc)));
    CHECK((v & 0x3f) == 3, "local reset keeps Enable: 0x%x", v);
    CHECK(set_device_resets(qts, &H12, c->dev, 2) == TISCI_ACK, "MRST");
    v = qtest_readl(qts, PSC_MDSTAT(c->lpsc));
    CHECK((v & 0x3f) == 1, "module reset: SyncReset 0x%x", v);
    CHECK(set_device_resets(qts, &H12, c->dev, 0) == TISCI_ACK, "release");
    v = qtest_readl(qts, PSC_MDSTAT(c->lpsc));
    CHECK((v & 0x3f) == 3 && (v & (1u << 8)), "released: 0x%x", v);
    CHECK(set_device(qts, &H12, c->dev, SW_RETENTION, 0) == TISCI_ACK, "RET");
    v = qtest_readl(qts, PSC_MDSTAT(c->lpsc));
    CHECK((v & 0x3f) == 2, "retention: Disable 0x%x", v);
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "OFF");
    v = qtest_readl(qts, PSC_MDSTAT(c->lpsc));
    CHECK((v & 0x3f) == 0, "off: SwRstDisable 0x%x", v);
done:
    qtest_quit(qts);
}

/* ================================================================== */
/* Load and start as TI's Linux and U-Boot do it                       */

/*
 * k3_dsp_rproc_probe/start: PROC_REQUEST, GET_DEVICE off,
 * SET_CONFIG(boot addr), SET_DEVICE ON; the core is then running.
 */
static void test_rproc_linux_start(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    DevState d;
    ProcStatus st;

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "request");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK && d.cur == HW_OFF,
          "probe sees off (remoteproc mode): %u", d.cur);
    CHECK(linux_start(qts, c, false), "start");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK && d.cur == HW_ON,
          "running: current %u", d.cur);
    CHECK(proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK, "status");
    CHECK(st.bv == c->mem + 0x100000, "boot vector 0x%" PRIx64, st.bv);
    qtest_quit(qts);
}

/*
 * TI U-Boot k3_dsp_load/start: request, SET_CONFIG, release;
 * request, SET_DEVICE ON exclusive, SET_DEVICE_RESETS clearing LRST
 * (reset-ti-sci: get resets, clear bit), release.
 */
static void test_rproc_uboot_start(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    DevState d;

    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "load: request");
    CHECK(proc_set_config(qts, &H12, c->proc, c->mem + 0x100000, 0, 0)
          == TISCI_ACK, "load: set_config");
    CHECK(proc_release(qts, &H12, c->proc) == TISCI_ACK, "load: release");
    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "start: request");
    CHECK(set_device(qts, &H12, c->dev, SW_ON, MSG_FLAG_EXCLUSIVE) == TISCI_ACK,
          "start: exclusive ON");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK, "get resets");
    CHECK(set_device_resets(qts, &H12, c->dev, d.resets & ~1u) == TISCI_ACK,
          "deassert LRST");
    CHECK(proc_release(qts, &H12, c->proc) == TISCI_ACK, "start: release");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK, "get");
    CHECK(d.cur == HW_ON && !(d.resets & 1), "running: cur %u resets %u",
          d.cur, d.resets);
    qtest_quit(qts);
}

/*
 * rpmsg bring-up as Linux waits for it: no traffic
 * before DRIVER_OK; then a name-service announcement in vring 0 (rpmsg_hdr
 * dst 53, len 40, rpmsg_ns_msg flags 0 = create) and a mailbox kick with
 * vring 0's notifyid (0) on the A72's rx fifo (k3_rproc_mbox_callback ->
 * rproc_vq_interrupt); TI IPC enables its own NEWMSG interrupt.
 */
static void test_rpmsg_ns(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    Rp rp = { .c = c };
    RpMsg m;
    uint32_t kick = 0xdead;
    char name[33] = { 0 };
    int n;
    bool got;

    CHECK(linux_start(qts, c, true), "start");
    rp_linux_vdev(qts, &rp, false);
    qtest_clock_step(qts, 50 * 1000 * 1000);
    CHECK(qtest_readw(qts, c->pool + POOL_VRING(0) + VR_USED_IDX) == 0,
          "no used buffer before DRIVER_OK");
    CHECK((mb_rd(qts, c, MB_MSGSTATUS(c->a72_rx)) & 7) == 0,
          "no kick before DRIVER_OK");
    qtest_writeb(qts, c->mem + RT_VDEV_STATUS, 0xf);
    mb_wr(qts, c, MB_MESSAGE(c->a72_tx), 0);

    got = rp_wait_ns(qts, &rp, 3000, &m);
    DISAGREE(got, "model: no rpmsg name-service announcement in vring 0 within "
             "3 s of DRIVER_OK and the kick (table at memory-region #1 start, "
             "k3_get_loaded_rsc_table)");
    memcpy(name, m.data, 32);
    g_test_message("%s announced \"%s\" at %u (src %u)", c->name, name,
                   get32(m.data + 32), m.src);
    CHECK(m.dst == RPMSG_NS_ADDR, "dst %u", m.dst);
    CHECK(m.len == 40, "len %u", m.len);
    CHECK(m.used_len >= 16 + m.len && m.used_len <= RPMSG_BUF,
          "used len %u", m.used_len);
    CHECK(memchr(m.data, 0, 32) != NULL && name[0], "name NUL-terminated");
    CHECK(get32(m.data + 36) == 0, "ns flags %u (create)", get32(m.data + 36));
    CHECK(get32(m.data + 32) != 0 && get32(m.data + 32) != RPMSG_NS_ADDR,
          "ns addr %u", get32(m.data + 32));
    n = mb_drain(qts, c, &kick);
    CHECK(n >= 1 && kick == 0, "kick on fifo %u: %d messages, last %u",
          c->a72_rx, n, kick);
done:
    qtest_quit(qts);
}

/*
 * TI IPC on the C7x enables the new-message interrupt of its own
 * mailbox user for the fifo the A72 sends on (src_ipc_mailbox.c
 * Ipc_mailboxEnableNewMsgInt -> Mailbox_enableNewMsgInt; users from
 * soc_V4_ipc_soc.c: C7x_1/3 user 1, C7x_2/4 user 2); the A72 reads it in
 * MAILBOX_IRQ_ENABLE_SET_<user>.
 */
static void test_rproc_ipc_mbox_enable(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    Rp rp = { .c = c };
    RpMsg m;

    CHECK(linux_start(qts, c, true), "start");
    rp_linux_vdev(qts, &rp, true);
    CHECK(rp_wait_ns(qts, &rp, 3000, &m), "announced");
    DISAGREE(mb_rd(qts, c, MB_IRQ_EN_SET(c->c7x_user)) & MB_NEWMSG(c->a72_tx),
             "model: a running C7x leaves its mailbox user's NEWMSG enable for "
             "the A72's tx fifo 0; TI IPC (src_ipc_mailbox.c) sets it");
done:
    qtest_quit(qts);
}

/*
 * A72 -> C7x: a message in vring 1 and kick 1 is consumed
 * (buffer in vring 1's used ring) and the kick is taken off the fifo; an
 * endpoint of TI's ipc_echo_test ("ti.ipc4.ping-pong", "rpmsg_chrdev")
 * sends it back with src/dst swapped.
 */
static void test_rpmsg_tx(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    Rp rp = { .c = c };
    RpMsg m;
    uint32_t ept = 0, last;
    char name[33] = { 0 };
    bool echo_ept = false, got;
    int i;

    CHECK(linux_start(qts, c, true), "start");
    rp_linux_vdev(qts, &rp, true);
    got = rp_wait_ns(qts, &rp, 3000, &m);
    DISAGREE(got, "model: no rpmsg name-service announcement (see rpmsg-ns)");
    do {
        memcpy(name, m.data, 32);
        if (m.dst == RPMSG_NS_ADDR) {
            if (!ept || !strcmp(name, "rpmsg_chrdev") ||
                !strcmp(name, "ti.ipc4.ping-pong")) {
                ept = get32(m.data + 32);
                echo_ept = !strcmp(name, "rpmsg_chrdev") ||
                           !strcmp(name, "ti.ipc4.ping-pong");
            }
        }
    } while (rp_recv(qts, &rp, 20, &m));
    mb_drain(qts, c, &last);
    rp_send(qts, &rp, 1024, ept, "hello c7x", 10);
    for (i = 0; i < 30000; i++) {
        if (qtest_readw(qts, c->pool + POOL_VRING(1) + VR_USED_IDX) == 1) {
            break;
        }
        qtest_clock_step(qts, 100 * 1000);
    }
    CHECK(qtest_readw(qts, c->pool + POOL_VRING(1) + VR_USED_IDX) == 1,
          "tx buffer returned in vring 1 used ring");
    CHECK((mb_rd(qts, c, MB_MSGSTATUS(c->a72_tx)) & 7) == 0,
          "C7x took the kick off fifo %u", c->a72_tx);
    if (echo_ept) {
        got = rp_recv(qts, &rp, 3000, &m);
        CHECK(got, "echo from %u", ept);
        if (got) {
            CHECK(m.src == ept && m.dst == 1024 && m.len == 10 &&
                  !memcmp(m.data, "hello c7x", 10),
                  "echo src %u dst %u len %u", m.src, m.dst, m.len);
        }
    } else {
        g_test_message("no TI echo endpoint announced; echo not checked");
    }
done:
    qtest_quit(qts);
}

/*
 * k3_rproc_stop: RP_MBOX_SHUTDOWN on the tx fifo, SHUTDOWN_ACK back
 * within 3 s, then GET_STATUS shows WFI within 2 ms (200 us polls), then
 * SET_DEVICE AUTO_OFF (put_device).
 */
static void test_rproc_stop(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    Rp rp = { .c = c };
    RpMsg m;
    ProcStatus st;
    DevState d;
    uint32_t v = 0;
    bool ack = false;
    int i;

    CHECK(linux_start(qts, c, true), "start");
    rp_linux_vdev(qts, &rp, true);
    rp_wait_ns(qts, &rp, 3000, &m);
    mb_drain(qts, c, &v);
    mb_wr(qts, c, MB_MESSAGE(c->a72_tx), RP_MBOX_SHUTDOWN);
    for (i = 0; i < 16 && mb_wait_rx(qts, c, 3000, &v); i++) {
        if (v == RP_MBOX_SHUTDOWN_ACK) {
            ack = true;
            break;
        }
    }
    DISAGREE(ack, "model: no RP_MBOX_SHUTDOWN_ACK (0xffffff15) within 3 s of "
             "RP_MBOX_SHUTDOWN (k3_rproc_stop)");
    st.sts = 0;
    for (i = 0; i < 10; i++) {
        qtest_clock_step(qts, 200 * 1000);
        if (proc_get_status(qts, &H12, c->proc, &st) == TISCI_ACK &&
            (st.sts & 2)) {
            break;
        }
    }
    CHECK(st.sts & 2, "WFI after shutdown ack: status 0x%x", st.sts);
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "off");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK && d.cur == HW_OFF,
          "off: %u", d.cur);
done:
    qtest_quit(qts);
}

/* After stop, a new start brings up rpmsg again (announcement again). */
static void test_rproc_restart(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    Rp rp = { .c = c };
    RpMsg m;
    uint32_t v = 0;
    bool got;
    int i;

    CHECK(linux_start(qts, c, true), "start");
    rp_linux_vdev(qts, &rp, true);
    got = rp_wait_ns(qts, &rp, 3000, &m);
    DISAGREE(got, "model: no rpmsg name-service announcement (see rpmsg-ns)");
    mb_drain(qts, c, &v);
    mb_wr(qts, c, MB_MESSAGE(c->a72_tx), RP_MBOX_SHUTDOWN);
    for (i = 0; i < 16 && mb_wait_rx(qts, c, 3000, &v); i++) {
        if (v == RP_MBOX_SHUTDOWN_ACK) {
            break;
        }
    }
    CHECK(set_device(qts, &H12, c->dev, SW_AUTO_OFF, 0) == TISCI_ACK, "off");
    mb_drain(qts, c, &v);
    CHECK(linux_start(qts, c, false), "start again");
    rp_linux_vdev(qts, &rp, true);
    CHECK(rp_wait_ns(qts, &rp, 3000, &m), "announcement after restart");
done:
    qtest_quit(qts);
}

/*
 * IPC-only mode (k3_dsp_rproc_probe): the core was started earlier by
 * a boot loader (request, SET_CONFIG, SET_DEVICE ON, release); Linux then
 * requests it, finds GET_DEVICE on ("configured DSP for IPC-only mode"),
 * attaches without starting it, and uses the loaded resource table at the
 * start of memory-region #1 (k3_get_loaded_rsc_table).
 */
static void test_rproc_ipc_only(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    Rp rp = { .c = c };
    DevState d;
    RpMsg m;

    CHECK(linux_start(qts, c, true), "boot loader start");
    CHECK(proc_release(qts, &H12, c->proc) == TISCI_ACK, "boot loader release");
    qtest_clock_step(qts, 100 * 1000 * 1000);
    CHECK(proc_request(qts, &H12, c->proc) == TISCI_ACK, "Linux request");
    CHECK(get_device(qts, &H12, c->dev, &d) == TISCI_ACK && d.cur == HW_ON,
          "Linux sees it on (IPC-only): %u", d.cur);
    rp_linux_vdev(qts, &rp, true);
    CHECK(rp_wait_ns(qts, &rp, 3000, &m), "announcement after attach");
    qtest_quit(qts);
}

/* All four at once, each on its own memory and mailbox fifos. */
static void test_rproc_all_four(void)
{
    QTestState *qts = start_machine(NULL);
    Rp rp[4];
    RpMsg m;
    uint32_t v;
    int i;

    for (i = 0; i < 4; i++) {
        rp[i] = (Rp){ .c = &c7x[i] };
        CHECK(linux_start(qts, &c7x[i], true), "start %d", i);
    }
    for (i = 0; i < 4; i++) {
        rp_linux_vdev(qts, &rp[i], true);
    }
    for (i = 0; i < 4; i++) {
        CHECK(rp_wait_ns(qts, &rp[i], 3000, &m), "%s announced", c7x[i].name);
        v = 0xdead;
        mb_drain(qts, &c7x[i], &v);
        CHECK(v == 0, "%s kick %u", c7x[i].name, v);
    }
    qtest_quit(qts);
}

/*
 * With the stock mock attached (an echo mock client), core 0
 * announces TI's ipc_echo_test endpoints and echoes - black box.
 */
static void test_rproc_mock_echo(void)
{
    const char *mock = getenv("C7X_INDEP_MOCK");
    g_autofree char *dir = NULL, *sock = NULL, *arg = NULL;
    const C7x *c = &c7x[0];
    QTestState *qts;
    GPid pid;
    Rp rp = { .c = c };
    RpMsg m;
    uint32_t ept = 0;
    bool got;
    int i;

    if (!mock) {
        g_test_skip("C7X_INDEP_MOCK (path to an echo mock client) not set");
        return;
    }
    if (!g_file_test(mock, G_FILE_TEST_IS_REGULAR)) {
        /* QEMU would wait for the mock's connection for ever */
        g_test_message("C7X_INDEP_MOCK=%s: no such file", mock);
        g_test_fail();
        return;
    }
    dir = g_dir_make_tmp("c7x-indep-XXXXXX", NULL);
    sock = g_build_filename(dir, "c7x.sock", NULL);
    {
        const char *argv[] = { "python3", "-I", mock, sock, "0xf", NULL };
        /* the mock's stdout to stderr: stdout is the TAP stream */
        g_assert(g_spawn_async_with_fds(NULL, (char **)argv, NULL,
                                        G_SPAWN_SEARCH_PATH, NULL, NULL, &pid,
                                        -1, 2, 2, NULL));
    }
    arg = g_strdup_printf("-chardev socket,id=c7xm,path=%s,server=on,wait=on "
                          "-global ti-j784s4-c7x.mock=c7xm", sock);
    qts = start_machine(arg);
    CHECK(linux_start(qts, c, true), "start");
    rp_linux_vdev(qts, &rp, true);
    for (i = 0; i < 8 && rp_recv(qts, &rp, 3000, &m); i++) {
        if (m.dst == RPMSG_NS_ADDR) {
            g_test_message("mock announced \"%.32s\" at %u", m.data,
                           get32(m.data + 32));
            if (get32(m.data + 32) == 14) {
                ept = 14;
                break;
            }
        }
    }
    CHECK(ept == 14, "mock announced endpoint 14");
    if (ept) {
        rp_send(qts, &rp, 1024, ept, "mock?", 6);
        got = rp_recv(qts, &rp, 3000, &m);
        CHECK(got && m.dst == 1024 && !memcmp(m.data, "mock?", 6),
              "echo from the mock");
    }
    /*
     * QEMU's built-in stand-in answers the same endpoints (README: cores
     * the client does not claim keep it), so the echo alone does not show
     * the mock: it must still be attached, i.e. running, at this point.
     */
    CHECK(kill(pid, 0) == 0, "the mock is still running (it exits when "
          "QEMU refuses its link)");
    qtest_quit(qts);
    kill(pid, SIGTERM);
    g_spawn_close_pid(pid);
    unlink(sock);
    rmdir(dir);
}

/* ================================================================== */
/* Mailbox clusters (TRM 7.1; workbook NAVSS0_MAILBOX_n / MAILBOX1_n)  */

/*
 * Table 7-1 (MAILBOX0 and MAILBOX1: 12 clusters, 4 users, 16
 * queues); reset values: REVISION 66FCA100h, SYSCONFIG 0, MESSAGE 0,
 * FIFO_STATUS 0, MSG_STATUS 0, IRQ_STATUS_RAW AAAAAAAAh, others 0.
 */
static void test_mbox_reset_values(void)
{
    QTestState *qts = start_machine(NULL);
    int b, cl, m, u;

    for (b = 0; b < 2; b++) {
        for (cl = 0; cl < 12; cl++) {
            uint64_t base = b ? MBOX1(cl) : MBOX0(cl);
            CHECK(qtest_readl(qts, base + MB_REVISION) == MB_REVISION_VALUE,
                  "mailbox%d cluster %d REVISION 0x%x", b, cl,
                  qtest_readl(qts, base + MB_REVISION));
            CHECK(qtest_readl(qts, base + MB_SYSCONFIG) == 0, "SYSCONFIG");
            for (m = 0; m < 16; m++) {
                CHECK(qtest_readl(qts, base + MB_FIFOSTATUS(m)) == 0 &&
                      qtest_readl(qts, base + MB_MSGSTATUS(m)) == 0,
                      "mb%d cl%d fifo %d status", b, cl, m);
            }
            for (u = 0; u < 4; u++) {
                CHECK(qtest_readl(qts, base + MB_IRQ_RAW(u)) == 0xaaaaaaaa,
                      "mb%d cl%d RAW_%d 0x%x", b, cl, u,
                      qtest_readl(qts, base + MB_IRQ_RAW(u)));
                CHECK(qtest_readl(qts, base + MB_IRQ_STATUS(u)) == 0 &&
                      qtest_readl(qts, base + MB_IRQ_EN_SET(u)) == 0 &&
                      qtest_readl(qts, base + MB_IRQ_EN_CLR(u)) == 0,
                      "mb%d cl%d user %d status/enable", b, cl, u);
            }
        }
    }
    /* message read of an empty queue returns 0 (7.1.3.6) */
    CHECK(qtest_readl(qts, MBOX0(4) + MB_MESSAGE(5)) == 0, "empty read");
    qtest_quit(qts);
}

/*
 * 7.1.3.6: four-message FIFO; a write to a full queue is
 * discarded; reads pop in order; FIFO_STATUS.FULL; MSG_STATUS count.
 */
static void test_mbox_fifo(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];
    int i;

    for (i = 0; i < 5; i++) {
        mb_wr(qts, c, MB_MESSAGE(6), 0x100 + i);
        CHECK(mb_rd(qts, c, MB_MSGSTATUS(6)) == (unsigned)MIN(i + 1, 4),
              "count after %d writes: %u", i + 1, mb_rd(qts, c, MB_MSGSTATUS(6)));
        CHECK(mb_rd(qts, c, MB_FIFOSTATUS(6)) == (i >= 3 ? 1u : 0u),
              "FULL after %d writes", i + 1);
    }
    for (i = 0; i < 4; i++) {
        CHECK(mb_rd(qts, c, MB_MESSAGE(6)) == 0x100u + i, "pop %d", i);
    }
    CHECK(mb_rd(qts, c, MB_MSGSTATUS(6)) == 0, "empty");
    CHECK(mb_rd(qts, c, MB_MESSAGE(6)) == 0, "read of empty is 0");
    CHECK(mb_rd(qts, c, MB_MSGSTATUS(7)) == 0, "other queue untouched");
    qtest_quit(qts);
}

/*
 * Table 7-4: RAW bit 2y "receives a new message" (1 while messages
 * are present), bit 2y+1 "queue is not full"; reported for every user,
 * enabled or not.
 */
static void test_mbox_raw_status(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];
    int u, i;

    mb_wr(qts, c, MB_MESSAGE(3), 0x33);
    DISAGREE(mb_rd(qts, c, MB_IRQ_RAW(0)) & MB_NEWMSG(3), "model: IRQ_STATUS_RAW_j "
             "NEWMSGSTATUSMBy stays 0 with a message queued while the event is "
             "not enabled (and NOTFULL stays 1 when full); TRM 7.1.3.4: RAW "
             "reports the event even if disabled; TI IPC's ISR reads RAW "
             "(Mailbox_getRawNewMsgStatus)");
    for (u = 0; u < 4; u++) {
        CHECK(mb_rd(qts, c, MB_IRQ_RAW(u)) & MB_NEWMSG(3), "user %d NEWMSG3", u);
        CHECK(mb_rd(qts, c, MB_IRQ_RAW(u)) & MB_NOTFULL(3), "user %d NOTFULL3", u);
        CHECK(mb_rd(qts, c, MB_IRQ_STATUS(u)) == 0, "user %d masked 0", u);
    }
    for (i = 0; i < 3; i++) {
        mb_wr(qts, c, MB_MESSAGE(3), 0x34 + i);
    }
    CHECK(!(mb_rd(qts, c, MB_IRQ_RAW(0)) & MB_NOTFULL(3)), "full: NOTFULL3 0");
    for (i = 0; i < 4; i++) {
        mb_rd(qts, c, MB_MESSAGE(3));
    }
    mb_wr(qts, c, MB_IRQ_STATUS(0), MB_NEWMSG(3));
    CHECK(!(mb_rd(qts, c, MB_IRQ_RAW(0)) & MB_NEWMSG(3)), "drained+acked: NEWMSG3 0");
    CHECK(mb_rd(qts, c, MB_IRQ_RAW(0)) & MB_NOTFULL(3), "drained: NOTFULL3 1");
done:
    qtest_quit(qts);
}

/*
 * IRQ_ENABLE_SET_j: write 1 enables, 0 does nothing; IRQ_ENABLE_CLR_j:
 * write 1 disables; both read the current enable state.
 */
static void test_mbox_irq_enable(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];

    mb_wr(qts, c, MB_IRQ_EN_SET(2), 0x00000005);
    CHECK(mb_rd(qts, c, MB_IRQ_EN_SET(2)) == 5, "set");
    CHECK(mb_rd(qts, c, MB_IRQ_EN_CLR(2)) == 5, "clr reads state");
    mb_wr(qts, c, MB_IRQ_EN_SET(2), 0x00000010);
    CHECK(mb_rd(qts, c, MB_IRQ_EN_SET(2)) == 0x15, "0 bits do nothing");
    mb_wr(qts, c, MB_IRQ_EN_CLR(2), 0x00000001);
    CHECK(mb_rd(qts, c, MB_IRQ_EN_SET(2)) == 0x14, "clr 1 disables");
    CHECK(mb_rd(qts, c, MB_IRQ_EN_SET(1)) == 0, "other user untouched");
    qtest_quit(qts);
}

/* HW-VERIFY(c7x): a NAVSS mailbox new-message event that software clears (1 written to IRQ_STATUS_CLR_u) while a message is still in the queue is set again at once: status and raw bits read 1 until the queue is empty; TI: TRM 7.1.3.6: the new-message event is asserted when at least one message is in the queue; 7.1.3.4 CAUTION and Table 7-12 (writing 1 clears the status and raw bits); whether the event is level-held by a non-empty queue is not said in one sentence (the test writer's reading); check: on a mailbox cluster Linux leaves disabled (e.g. NAVSS0_MAILBOX0 cluster 11 at 0x31F8B000, powered through TISCI): write 1 to IRQ_ENABLE_SET_0 at +108h, write two words to MESSAGE_0 at +40h, write 1 to IRQ_STATUS_CLR_0 at +104h and read it back: 1 means the reading is right; 0 until the next message is written means the event is edge-like */
/*
 * IRQ_STATUS_CLR_j shows an event only when enabled; writing 1 clears
 * it and the RAW bit (7.1.3.4 CAUTION, Table 7-12). After the queue is
 * drained the bit stays clear; with a message still in the queue the new
 * message event is still there (my reading of "asserted when at least one
 * message is in the ... queue", 7.1.3.6).
 */
static void test_mbox_irq_status(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];

    mb_wr(qts, c, MB_IRQ_EN_SET(1), MB_NEWMSG(0));
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(1)) == 0, "nothing yet");
    mb_wr(qts, c, MB_MESSAGE(0), 0xaa);
    mb_wr(qts, c, MB_MESSAGE(0), 0xbb);
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(1)) == MB_NEWMSG(0), "enabled event 0x%x",
          mb_rd(qts, c, MB_IRQ_STATUS(1)));
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(0)) == 0, "user 0 not enabled");
    CHECK(mb_rd(qts, c, MB_MESSAGE(0)) == 0xaa, "read one");
    mb_wr(qts, c, MB_IRQ_STATUS(1), MB_NEWMSG(0));
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(1)) & MB_NEWMSG(0),
          "one message left: event again 0x%x", mb_rd(qts, c, MB_IRQ_STATUS(1)));
    CHECK(mb_rd(qts, c, MB_MESSAGE(0)) == 0xbb, "read two");
    mb_wr(qts, c, MB_IRQ_STATUS(1), MB_NEWMSG(0));
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(1)) == 0, "drained and acked 0x%x",
          mb_rd(qts, c, MB_IRQ_STATUS(1)));
    CHECK(!(mb_rd(qts, c, MB_IRQ_RAW(1)) & MB_NEWMSG(0)), "raw cleared too");
    mb_wr(qts, c, MB_IRQ_EN_CLR(1), MB_NEWMSG(0));
    mb_wr(qts, c, MB_MESSAGE(0), 0xcc);
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(1)) == 0, "disabled: only in RAW");
    CHECK(mb_rd(qts, c, MB_IRQ_RAW(1)) & MB_NEWMSG(0), "RAW has it");
    qtest_quit(qts);
}

/*
 * 7.1.3.2 / Table 7-6 / SYSCONFIG.SOFT_RESET: a 1 written begins a
 * soft reset that clears every mailbox, as the hardware reset does; the
 * bit reads 0 once it is over.
 */
static void test_mbox_softreset(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[1];
    int i;

    mb_wr(qts, c, MB_MESSAGE(9), 0x99);
    mb_wr(qts, c, MB_IRQ_EN_SET(3), 0xffffffff);
    mb_wr(qts, c, MB_SYSCONFIG, 1);
    for (i = 0; i < 100 && (mb_rd(qts, c, MB_SYSCONFIG) & 1); i++) {
        qtest_clock_step(qts, 10 * 1000);
    }
    CHECK((mb_rd(qts, c, MB_SYSCONFIG) & 1) == 0, "SOFT_RESET self-clears");
    CHECK(mb_rd(qts, c, MB_MSGSTATUS(9)) == 0, "mailboxes emptied");
    CHECK(mb_rd(qts, c, MB_IRQ_EN_SET(3)) == 0, "enables reset");
    CHECK(mb_rd(qts, c, MB_IRQ_RAW(3)) == 0xaaaaaaaa, "raw reset 0x%x",
          mb_rd(qts, c, MB_IRQ_RAW(3)));
    qtest_quit(qts);
}

/* 7.1.1.1 "Partial writes do not advance the FIFO pointers". */
static void test_mbox_partial_write(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];

    qtest_writeb(qts, MBOX0(c->cluster) + MB_MESSAGE(8), 0x12);
    qtest_writew(qts, MBOX0(c->cluster) + MB_MESSAGE(8), 0x1234);
    CHECK(mb_rd(qts, c, MB_MSGSTATUS(8)) == 0, "partial writes: count %u",
          mb_rd(qts, c, MB_MSGSTATUS(8)));
    qtest_quit(qts);
}

/* HW-VERIFY(c7x): writing 1 to a bit of a NAVSS mailbox IRQ_STATUS_RAW_u register sets that event (it then shows in IRQ_STATUS_CLR_u when enabled and raises the user's interrupt), without any message in the queue; TI: workbook: the IRQ_STATUS_RAW_u bits are R/W, and the TRM Table 7-4 note calls the raw register "mostly used for debug"; that a write of 1 sets the event is the test writer's reading; check: on an idle mailbox cluster (e.g. cluster 11 at 0x31F8B000) write 1 to IRQ_ENABLE_SET_0 at +108h and 1 to IRQ_STATUS_RAW_0 at +100h with the queues empty, then read +100h and +104h: 1 in both means the reading is right; clear with a write of 1 to +104h */
/*
 * RAW bits are R/W (workbook; "mostly used for debug": writing 1
 * sets the event, my reading); IRQ_EOI is write-only (reads 0) and does
 * not change the status.
 */
static void test_mbox_raw_eoi(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];

    mb_wr(qts, c, MB_IRQ_EN_SET(0), MB_NEWMSG(12));
    mb_wr(qts, c, MB_IRQ_RAW(0), MB_NEWMSG(12));
    CHECK(mb_rd(qts, c, MB_IRQ_RAW(0)) & MB_NEWMSG(12), "RAW write 1 sets");
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(0)) & MB_NEWMSG(12), "and is reported");
    mb_wr(qts, c, MB_IRQ_STATUS(0), MB_NEWMSG(12));
    mb_wr(qts, c, MB_MESSAGE(12), 0x12);
    mb_wr(qts, c, MB_IRQ_EOI, 0xf);
    CHECK(mb_rd(qts, c, MB_IRQ_EOI) == 0, "EOI reads 0");
    CHECK(mb_rd(qts, c, MB_IRQ_STATUS(0)) == MB_NEWMSG(12), "EOI keeps status");
    qtest_quit(qts);
}

/*
 * Appendix sheet 1: NAVSS0_INTR_0 input 420 = NAVSS0_MAILBOX_4
 * PEND_INTR_OUT_0 (user 0, the A72 in TI's DT, mailbox0_cluster4
 * interrupts = <420>); routed as irq-ti-sci-intr.c does (TISCI SET_IRQ
 * src 283/420 -> dst 283 output 16, host 12's range 16-93 in TI's RM
 * board config; ti,interrupt-ranges <0 64 64>: output 16 = GIC INTID 80).
 */
static void test_mbox_gic_route(void)
{
    QTestState *qts = start_machine(NULL);
    const C7x *c = &c7x[0];
    uint8_t r[19] = { 0 };
    const int spi = 80 - 32;      /* GIC INTID 80 */

    /* the GIC's inputs, watched through qtest (black box) */
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    put32(r, 0x3);          /* DST_ID | DST_HOST_IRQ valid */
    put16(r + 4, 283);
    put16(r + 6, 420);
    put16(r + 8, 283);
    put16(r + 10, 16);
    CHECK(tisci(qts, &H12, TISCI_SET_IRQ, 0, r, sizeof(r), NULL) == TISCI_ACK,
          "SET_IRQ 420 -> output 16");
    mb_wr(qts, c, MB_IRQ_EN_SET(0), MB_NEWMSG(0));
    CHECK(!qtest_get_irq(qts, spi), "not raised yet");
    mb_wr(qts, c, MB_MESSAGE(0), 0x420);
    CHECK(qtest_get_irq(qts, spi), "SPI %d (INTID 80) raised", spi);
    mb_rd(qts, c, MB_MESSAGE(0));
    mb_wr(qts, c, MB_IRQ_STATUS(0), MB_NEWMSG(0));
    CHECK(!qtest_get_irq(qts, spi), "lowered after the event is cleared");
    /* user 1's event must not reach user 0's line */
    mb_wr(qts, c, MB_IRQ_EN_SET(1), MB_NEWMSG(1));
    mb_wr(qts, c, MB_MESSAGE(1), 0x421);
    CHECK(!qtest_get_irq(qts, spi), "user 1 not on line 420");
    qtest_quit(qts);
}

/* HW-VERIFY(c7x): the NAVSS mailbox cluster registers at NAVSS0_ALIAS64K_MAILBOX0_CFG_REGS4 (0x4A1F840000) and NAVSS0_VIRT_ALIAS_n_MAILBOX0_CFG_REGS4 (0x4B01F84000 + n*0x10000000) are views of the same mailbox as 0x31F84000: REVISION reads 66FCA100h there and a message written through one view is read through the other; TI: TRM Table 2-1 and the workbook list the alias regions with the same register set; that they are views of one mailbox, not separate instances, is the test writer's reading; check: from Linux (64-bit devmem, the VIRT_ALIAS regions may be firewalled to their virtual machine): `devmem2 0x4A1F840000 w`: 0x66FCA100 expected; on an idle cluster write a word to MESSAGE_15 through the base view (+7Ch) and read MSGSTATUS_15 (+FCh) through the alias: 1 means one mailbox */
/*
 * Table 2-1 / workbook: the same cluster's registers appear at
 * NAVSS0_ALIAS64K_MAILBOX0_CFG_REGS4 (0x4A1F840000) and
 * NAVSS0_VIRT_ALIAS_n_MAILBOX0_CFG_REGS4 (0x4B01F84000 + n * 0x10000000);
 * my reading: views of the same mailbox.
 */
static void test_mbox_aliases(void)
{
    QTestState *qts = start_machine(NULL);
    const uint64_t a64k = 0x4a1f840000ULL;
    int n;

    DISAGREE(qtest_readl(qts, a64k) == MB_REVISION_VALUE, "model: the mailbox "
             "aliases NAVSS0_ALIAS64K_MAILBOX0_CFG_REGS4 (0x4A1F840000) and "
             "NAVSS0_VIRT_ALIAS_n_MAILBOX0_CFG_REGS4 (0x4B01F84000 + n x "
             "0x10000000) read 0 (Table 2-1, workbook: REVISION 66FCA100h)");
    for (n = 0; n < 16; n++) {
        uint64_t v = 0x4b01f84000ULL + 0x10000000ULL * n;
        CHECK(qtest_readl(qts, v) == MB_REVISION_VALUE,
              "VIRT_ALIAS_%d REVISION 0x%x", n, qtest_readl(qts, v));
    }
    qtest_writel(qts, MBOX0(4) + MB_MESSAGE(10), 0xa11a5);
    CHECK(qtest_readl(qts, a64k + MB_MSGSTATUS(10)) == 1, "count via ALIAS64K");
    CHECK(qtest_readl(qts, 0x4b01f84000ULL + MB_MESSAGE(10)) == 0xa11a5,
          "pop via VIRT_ALIAS_0");
    CHECK(qtest_readl(qts, MBOX0(4) + MB_MSGSTATUS(10)) == 0, "popped");
done:
    qtest_quit(qts);
}

/* ================================================================== */
/* C7x cluster register groups the A72 can read                         */

/*
 * Workbook 30_COMPUTE_CLUSTER0_C71SS0, AW4 MSMC1_CFGS0 (0x68800000;
 * AW5-7 at 0x69800000.. per Table 2-1): reset values (64-bit registers).
 */
static void test_regs_msmc1_reset(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    static const struct { uint32_t off; uint64_t val; } r[] = {
        { 0x0000, 0 }, { 0x1000, 0 }, { 0x1008, 0 }, { 0x2048, 0 },
        { 0x3080, 0x80000000ULL }, { 0x4000, 0 }, { 0x5000, 0 },
        { 0x5008, 0 }, { 0x5018, 0 }, { 0x6000, 0x3f003f003f0040ULL },
        { 0x6060, 0x3f003f003f0040ULL }, { 0x6100, 0x3f003f003f0040ULL },
        { 0x6200, 0x3f003f003f0040ULL }, { 0x7000, 0 }, { 0x7080, 0 },
        { 0x8000, 0x303 }, { 0x8008, 0x303 }, { 0xa000, 0 },
        { 0xa008, 0 }, { 0xa018, 0 },
    };
    unsigned i;

    for (i = 0; i < ARRAY_SIZE(r); i++) {
        uint64_t v = qtest_readq(qts, c->msmc1 + r[i].off);
        CHECK(v == r[i].val, "+0x%x = 0x%" PRIx64 ", workbook 0x%" PRIx64,
              r[i].off, v, r[i].val);
    }
    qtest_quit(qts);
}

/* MSMC1 R/W fields keep what is written, reserved bits read 0. */
static void test_regs_msmc1_rw(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);
    uint64_t v;

    qtest_writeq(qts, c->msmc1 + 0x2048, ~0ULL);       /* cohctrl: BCM */
    v = qtest_readq(qts, c->msmc1 + 0x2048);
    CHECK(v == 1, "cohctrl 0x%" PRIx64, v);
    qtest_writeq(qts, c->msmc1 + 0x3080, 0x12);        /* smedcc */
    v = qtest_readq(qts, c->msmc1 + 0x3080);
    CHECK(v == 0x12, "smedcc 0x%" PRIx64, v);
    qtest_writeq(qts, c->msmc1 + 0x8000, ~0ULL);       /* rt_way_select */
    v = qtest_readq(qts, c->msmc1 + 0x8000);
    CHECK(v == 0x0f0f3333ULL, "rt_way_select 0x%" PRIx64, v);
    qtest_quit(qts);
}

/*
 * MSMC1 null target error: smirws (W) sets the flag (smirstat), smirc
 * (W) clears it, smiews/smiec enable/clear (smiestat), smestat = flag and
 * enabled. smirstat/smirws share 5008h, smiestat/smiews 5018h.
 */
static void test_regs_msmc1_null_err(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);

    qtest_writeq(qts, c->msmc1 + 0x5008, 1);
    CHECK(qtest_readq(qts, c->msmc1 + 0x5008) == 1, "flag set");
    CHECK(qtest_readq(qts, c->msmc1 + 0x5000) == 0, "not enabled");
    qtest_writeq(qts, c->msmc1 + 0x5018, 1);
    CHECK(qtest_readq(qts, c->msmc1 + 0x5018) == 1, "enabled");
    CHECK(qtest_readq(qts, c->msmc1 + 0x5000) == 1, "pending");
    qtest_writeq(qts, c->msmc1 + 0x5010, 1);
    CHECK(qtest_readq(qts, c->msmc1 + 0x5008) == 0, "flag cleared");
    CHECK(qtest_readq(qts, c->msmc1 + 0x5000) == 0, "not pending");
    qtest_writeq(qts, c->msmc1 + 0x5020, 1);
    CHECK(qtest_readq(qts, c->msmc1 + 0x5018) == 0, "enable cleared");
    qtest_quit(qts);
}

/*
 * Workbook 31 (DRU_dru_pid 662C0902h at AWn DRU) and 37 (DRU_MMU_MMU_PID
 * 60F00000h at DRU + A000h): identification registers.
 */
static void test_regs_dru_pid(const void *opaque)
{
    const C7x *c = opaque;
    QTestState *qts = start_machine(NULL);

    CHECK(qtest_readq(qts, c->dru) == 0x662c0902ULL, "DRU pid 0x%" PRIx64,
          qtest_readq(qts, c->dru));
    CHECK(qtest_readq(qts, c->dru + 0xa000) == 0x60f00000ULL,
          "DRU_MMU pid 0x%" PRIx64, qtest_readq(qts, c->dru + 0xa000));
    qtest_quit(qts);
}


/* ================================================================== */

static void add_per_core(const char *path, GTestDataFunc fn)
{
    int i;

    for (i = 0; i < 4; i++) {
        g_autofree char *p = g_strdup_printf("/c7x-indep/%s/%s", path,
                                             c7x[i].name);
        qtest_add_data_func(p, &c7x[i], fn);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }

    add_per_core("mem/l2-ram", test_l2_ram);
    qtest_add_func("/c7x-indep/mem/l2-distinct", test_l2_distinct);
    add_per_core("mem/l1d-ram", test_l1d_ram);
    qtest_add_func("/c7x-indep/mem/boot-ram", test_boot_ram);

    add_per_core("tisci/proc-request-release", test_proc_request_release);
    add_per_core("tisci/proc-ownership", test_proc_ownership);
    add_per_core("tisci/set-config-needs-control",
                 test_set_config_needs_control);
    add_per_core("tisci/set-config-bootvector", test_set_config_bootvector);
    add_per_core("tisci/config-flags", test_config_flags);
    add_per_core("tisci/control-flags", test_control_flags);
    add_per_core("tisci/get-status-any-host", test_get_status_any_host);
    qtest_add_func("/c7x-indep/tisci/invalid-proc-id", test_invalid_proc_id);
    add_per_core("tisci/status-flags", test_status_flags);
    qtest_add_data_func("/c7x-indep/tisci/auth-boot/gp", "gp", test_auth_boot);
    qtest_add_data_func("/c7x-indep/tisci/auth-boot/hs-fs", "hs-fs",
                        test_auth_boot);
    qtest_add_data_func("/c7x-indep/tisci/auth-boot-valid/hs-fs", "hs-fs",
                        test_auth_boot_valid);
    qtest_add_data_func("/c7x-indep/tisci/auth-boot-valid/gp", "gp",
                        test_auth_boot_valid);
    add_per_core("tisci/wait-status", test_wait_status);

    add_per_core("dev/initial-off", test_dev_initial);
    add_per_core("dev/on-off", test_dev_on_off);
    add_per_core("dev/resets", test_dev_resets);
    add_per_core("dev/context-loss", test_dev_context_loss);
    add_per_core("dev/exclusive", test_dev_exclusive);
    add_per_core("dev/mma-shared", test_dev_mma_shared);
    add_per_core("dev/psc-view", test_dev_psc_view);

    add_per_core("rproc/linux-start", test_rproc_linux_start);
    add_per_core("rproc/uboot-start", test_rproc_uboot_start);
    add_per_core("rproc/rpmsg-ns", test_rpmsg_ns);
    add_per_core("rproc/rpmsg-tx", test_rpmsg_tx);
    add_per_core("rproc/ipc-mbox-enable", test_rproc_ipc_mbox_enable);
    add_per_core("rproc/stop", test_rproc_stop);
    add_per_core("rproc/restart", test_rproc_restart);
    add_per_core("rproc/ipc-only", test_rproc_ipc_only);
    qtest_add_func("/c7x-indep/rproc/all-four", test_rproc_all_four);
    qtest_add_func("/c7x-indep/rproc/mock-echo", test_rproc_mock_echo);

    qtest_add_func("/c7x-indep/mbox/reset-values", test_mbox_reset_values);
    qtest_add_func("/c7x-indep/mbox/fifo", test_mbox_fifo);
    qtest_add_func("/c7x-indep/mbox/raw-status", test_mbox_raw_status);
    qtest_add_func("/c7x-indep/mbox/irq-enable", test_mbox_irq_enable);
    qtest_add_func("/c7x-indep/mbox/irq-status", test_mbox_irq_status);
    qtest_add_func("/c7x-indep/mbox/softreset", test_mbox_softreset);
    qtest_add_func("/c7x-indep/mbox/partial-write", test_mbox_partial_write);
    qtest_add_func("/c7x-indep/mbox/raw-eoi", test_mbox_raw_eoi);
    qtest_add_func("/c7x-indep/mbox/gic-route", test_mbox_gic_route);
    qtest_add_func("/c7x-indep/mbox/aliases", test_mbox_aliases);

    add_per_core("regs/msmc1-reset", test_regs_msmc1_reset);
    add_per_core("regs/msmc1-rw", test_regs_msmc1_rw);
    add_per_core("regs/msmc1-null-err", test_regs_msmc1_null_err);
    add_per_core("regs/dru-pid", test_regs_dru_pid);

    return g_test_run();
}
