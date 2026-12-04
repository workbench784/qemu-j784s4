/*
 * Independent tests for Ethernet, part 3: the CPSW_9G CPPI host
 * port 0 driven through the main NAVSS UDMA (UDMAP) and ring accelerator:
 * host transmit (CPPI ingress) directed and ALE-switched, host receive
 * (CPPI egress) through a free-descriptor ring and a receive ring with the
 * flow from the thread map plus FLOW_ID_OFFSET, the info words, checksum
 * offload both ways, CRC handling, CPTS host and Ethernet transmit events,
 * MAC-only ports.  Frames enter and leave through socket netdevs on the
 * Ethernet ports (-nic order: MCU_CPSW0, CPSW1, then CPSW9G ports 1-8).
 *
 * From TI's documents only: TRM SPRUJ52E 10.1.2.2.1 (host packet
 * descriptor), 10.1.3 (UDMA operation), 10.2.3 (UDMA), 10.2.4 (RINGACC),
 * 10.2.8/10.2.9 (PSI-L, PSILSS thread map), 12.2.2.3.6.1.13 (thread map),
 * 12.2.2.3.6.3/6.4 (CPPI ingress, CRC), 12.2.2.3.7.13.5.2/7.15 (CPTS
 * transmit events), 12.2.2.3.8 (CPPI streaming interface), Table 2-1;
 * register workbook J784S4_Registers_Public_20250808 sheets 71
 * (cpsw_9xuss_j7am0), 196 (NAVSS0_PSILCFG_0), 202 (NAVSS0_RINGACC_0),
 * 210/211 (NAVSS0_UDMAP_0).  TI's drivers are the third reading where a
 * case fails.  The model's sources were never read.
 *
 * Register strides the workbook leaves as "+ formula" are inferred from
 * the region sizes in Table 2-1 and the counts in Tables 10-108/10-117:
 * TCHAN/RCHAN config 0x100 per channel, RFLOW 0x40 per flow, TCHANRT/
 * RCHANRT 0x1000 per channel, RINGACC config 0x100 and realtime 0x1000
 * per ring (10.2.4.2.2.2: 4 KB per ring).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cpsw-indep-common.h"
#include "qemu/bswap.h"
#include <sys/socket.h>

#define NSLOT 10                /* -nic slots */
#define SLOT_9G(p) (1 + (p))    /* 9G port p (1-8) */

/* Table 2-1: main NAVSS (NAVSS0_UDMASS_*) regions. */
#define UDMAP_GCFG      0x31150000ULL
#define UDMAP_TCHAN     0x30B00000ULL
#define UDMAP_RCHAN     0x30C00000ULL
#define UDMAP_RFLOW     0x30D00000ULL
#define UDMAP_TCHANRT   0x35000000ULL
#define UDMAP_RCHANRT   0x34000000ULL
#define RA_CFG          0x31080000ULL
#define RA_RT           0x3C000000ULL
#define PSILCFG         0x31F78000ULL

#define TCHAN(c)        (UDMAP_TCHAN + 0x100 * (c))
#define RCHAN(c)        (UDMAP_RCHAN + 0x100 * (c))
#define RFLOW(f)        (UDMAP_RFLOW + 0x40 * (f))
#define TCHANRT(c)      (UDMAP_TCHANRT + 0x1000 * (c))
#define RCHANRT(c)      (UDMAP_RCHANRT + 0x1000 * (c))
#define RING_CFG(r)     (RA_CFG + 0x100 * (r))
#define RING_RT(r)      (RA_RT + 0x1000 * (r))

/* Sheet 210: UDMAP channel registers. */
#define U_CFG           0x00    /* TCFG / RCFG */
#define   CFG_CHAN_TYPE_PKT     (2u << 16)  /* packet, pass by reference */
#define   CFG_BURST_64          (1u << 10)
#define U_CQ            0x14    /* TCQ / RCQ */
#define U_THREAD        0x68
#define U_RFLOW_RNG     0xF0
#define RT_CTL          0x000
#define   RT_EN                 (1u << 31)
#define   RT_TDOWN              (1u << 30)
#define RT_PEER8        0x220   /* peer realtime register 0x408 */
#define RT_PCNT         0x400
#define RT_BCNT         0x408
#define UDMAP_CAP2      0x28
#define UDMAP_CAP3      0x2C

/* Sheet 211: RFLOW registers. */
#define RFA             0x00
#define   RFA_EINFO             (1u << 30)
#define   RFA_PSINFO            (1u << 29)
#define RFB             0x04
#define RFC             0x08
#define   RFC_SRC_LO_SEL(v)     ((uint32_t)(v) << 24)
#define   RFC_DST_LO_SEL(v)     ((uint32_t)(v) << 16)
#define RFD             0x0C
#define RFE             0x10

/* Sheet 202: ring registers. */
#define RING_BA_LO      0x40
#define RING_BA_HI      0x44
#define RING_SIZE       0x48
#define   RSIZE_ELSIZE8         (1u << 24)
#define RT_DB           0x10
#define RT_OCC          0x18

/* Sheet 196: PSI-L configuration proxy. */
#define PX_CMDA         0x100
#define   PX_BUSY               (1u << 31)
#define   PX_READ               (1u << 30)
#define   PX_TOUT               (1u << 29)
#define PX_CMDB         0x104
#define PX_WDATA        0x108
#define PX_RDATA        0x140
#define PSIL_PEER       0x000   /* word addresses, 10.3.1.3.1 */
#define PSIL_ENABLE     0x002
#define PSIL_RT_ENABLE  0x408

/*
 * TRM 10.2.9.2.4 Table 10-141: CPSW9G is thread 0x4A00 (SA2_CPSW_PSILSS0).
 * Tables 10-143/10-147 name CPSW9G_STRM at 0x4640 and CPSW2G_STRM at
 * 0x4A40 instead; TI's thread map (third reading, Linux
 * drivers/dma/ti/k3-psil-j784s4.c:110,227) has CPSW2G 0x4640, CPSW9G
 * 0x4A00, so Table 10-141 is taken.  Destination threads are the source
 * number plus 0x8000 (10.2.8.2.2.2).  The UDMA channels' own threads are
 * not in TI's text; Linux k3-udma.c:1078,1896 uses psil_base 0x1000 + the
 * channel number for main NAVSS (third reading, needed for PSIL_PAIR).
 */
/* HW-VERIFY(cpsw): PSI-L threads: CPSW9G source 4A00h (destinations CA00h-CA07h), CPSW1 4640h (C640h-C647h), MCU_CPSW0 7000h (F000h-F007h), as TI Linux k3-psil-j784s4.c has them; TI: TRM Table 10-141 gives CPSW9G 4A00h and CPSW2G 4640h but Tables 10-143 and 10-147 swap them (CPSW9G_STRM 17984 = 4640h, CPSW2G_STRM 19008 = 4A40h), and no TI text gives MCU_CPSW0's threads; check: implied by TI's Linux networking on the EVM; directly: from a TISCI client send TISCI_MSG_RM_PSIL_PAIR (0x1280, nav_id 280 = NAVSS0) with src_thread 0x4A00 and a main UDMA rchan thread as dst, enable the channel and send a frame into a CPSW9G port: packets arriving on that channel confirm 4A00h; the same pairing with 0x4640 must deliver CPSW1's traffic instead */
#define CPSW9G_THREAD   0x4A00
/* HW-VERIFY(dma): main NAVSS UDMA channel n has PSI-L thread 1000h + n as a TX channel (source) and 9000h + n as an RX channel (destination); TI: silent in the TRM (10.2.8 lists the peripherals' threads only); from TI Linux k3-udma.c (psil_base 0x1000); check: implied by TI's Linux networking on the EVM; directly: TISCI_MSG_RM_PSIL_PAIR (0x1280, nav_id 280) with src_thread 0x1004 and dst_thread 0xCA00 must be accepted, and a packet queued on main tchan 4 must then leave a CPSW9G port */
#define UDMA_THREAD(c)  (0x1000 + (c))
#define DST(t)          ((t) | 0x8000)

/* Test resources: channels, flows and rings. */
/*
 * Resources of host 12 (A72_2, the Linux host) in TI's RM board
 * configuration (ti-u-boot 11.02.18 rm-cfg.yaml): Tx/Rx channels 4-9,
 * GP flows 82-97, GP rings 878-1005.
 */
#define TXCH            4
#define RXCH            4
#define FLOW0           82      /* FLOW_ID_OFFSET, start of the flow range */
#define NFLOW           16
#define R_TXC           900     /* Tx completion ring */
#define R_FDQ           901     /* free descriptor/buffer ring */
#define R_RX            902     /* receive ring */
#define RING_N          16

/* DDR (Table 2-1 DDR0 at 0x80000000): descriptors, buffers, rings. */
#define MEM             0x90000000ULL
#define RMEM(r)         (MEM + 0x1000 * ((r) == R_TXC ? 1 : (r) == R_FDQ ? 2 : \
                         (r) == R_RX ? 3 : 0))
#define TXDESC(i)       (MEM + 0x10000 + 0x100 * (i))
#define RXDESC(i)       (MEM + 0x20000 + 0x100 * (i))
#define TXBUF(i)        (MEM + 0x100000 + 0x800 * (i))
#define RXBUF(i)        (MEM + 0x200000 + 0x800 * (i))
#define RXBUFLEN        2048

/* Host packet descriptor (10.1.2.2.1). */
#define PD_TYPE_HOST    (1u << 30)
#define PD_PSCNT(n)     ((uint32_t)(n) << 22)

/* Port 0 registers (sheet 71, offsets from P0_OFF). */
#define P0_CONTROL      0x004
#define   P0_RX_CHECKSUM_EN     (1u << 0)
#define P0_FLOW_ID_OFFSET 0x008
#define P0_RX_MAXLEN    0x024
#define P0_SRC_ID_A     0x300

typedef struct H {
    QTestState *qts;
    int fd[NSLOT];
    uint64_t base;
    unsigned txi, rxi;          /* next Tx descriptor, next Rx ring slot */
    GString *fails;             /* CHECK failures of the running case */
} H;

/*
 * CHECK records a disagreement and lets the case go on measuring; DONE
 * ends the case, as g_test_incomplete with every recorded disagreement.
 */
#define CHECK(h, cond, ...) do {                                        \
        if (!(cond)) {                                                   \
            g_autofree char *_c = g_strdup_printf(__VA_ARGS__);          \
            g_test_message("%s", _c);                                    \
            g_string_append_printf((h)->fails, "%s%s",                   \
                                   (h)->fails->len ? "; " : "", _c);     \
        }                                                                \
    } while (0)

#define DONE(h) do {                                                    \
        g_autofree char *_d = g_strdup((h)->fails->str);                 \
        h_end(h);                                                        \
        if (*_d) {                                                       \
            g_test_incomplete(_d);                                       \
        }                                                                \
    } while (0)

#define EXPECT(h, cond, ...) do {                                       \
        if (!(cond)) {                                                   \
            g_autofree char *_e = g_strdup_printf(__VA_ARGS__);          \
            h_end(h);                                                    \
            g_test_message("%s", _e);                                    \
            g_test_incomplete(_e);                                       \
            return;                                                      \
        }                                                                \
    } while (0)

static void h_start(H *h, unsigned mask)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        ",cpsw9g-port1-phy=dp83867,cpsw9g-port1-phy-addr=0"
        ",cpsw9g-port2-phy=dp83867,cpsw9g-port2-phy-addr=1"
        ",cpsw9g-port3-phy=dp83867,cpsw9g-port3-phy-addr=2"
        ",cpsw9g-port4-phy=dp83867,cpsw9g-port4-phy-addr=3"
        " -m 4G -nodefaults");
    int sv[2];

    memset(h, 0, sizeof(*h));
    h->fails = g_string_new("");
    for (int i = 0; i < NSLOT; i++) {
        h->fd[i] = -1;
        if (mask & (1u << i)) {
            g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
            h->fd[i] = sv[0];
            g_string_append_printf(cmd, " -nic socket,id=nic%d,fd=%d", i,
                                   sv[1]);
        } else {
            g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d", i,
                                   60 + i);
        }
    }
    if (getenv("CPSW_HOST_DEBUG")) {        /* -d log for a failing case */
        g_string_append_printf(cmd, " -d unimp,guest_errors -D %s",
                               getenv("CPSW_HOST_DEBUG"));
    }
    h->base = CPSW9G_BASE;
    h->qts = qtest_init(cmd->str);
}

static void h_end(H *h)
{
    g_string_free(h->fails, true);
    qtest_quit(h->qts);
    for (int i = 0; i < NSLOT; i++) {
        if (h->fd[i] >= 0) {
            close(h->fd[i]);
        }
    }
}

static void w64(H *h, uint64_t a, uint64_t v)
{
    qtest_writeq(h->qts, a, v);
}

static uint64_t r64(H *h, uint64_t a)
{
    return qtest_readq(h->qts, a);
}

static void run(H *h, int n)
{
    for (int i = 0; i < n; i++) {
        tick(h->qts, 100000);
    }
}

/*
 * PSI-L configuration write through the CFG_PROXY (sheet 196 CMDA/CMDB/
 * WDATA; 10.2.8.2.2.4.1.1).  Returns false on a timeout or a busy proxy.
 */
static bool psil_write(H *h, uint32_t thread, uint32_t word, uint32_t v)
{
    QTestState *qts = h->qts;

    wr(qts, PSILCFG + PX_CMDB, (0xfu << 28) | word);
    wr(qts, PSILCFG + PX_WDATA, v);
    wr(qts, PSILCFG + PX_CMDA, PX_BUSY | thread);
    for (int i = 0; i < 100; i++) {
        uint32_t a = rd(qts, PSILCFG + PX_CMDA);
        if (!(a & PX_BUSY)) {
            return !(a & PX_TOUT);
        }
        tick(qts, 1000);
    }
    return false;
}

static bool psil_read(H *h, uint32_t thread, uint32_t word, uint32_t *v)
{
    QTestState *qts = h->qts;

    wr(qts, PSILCFG + PX_CMDB, (0xfu << 28) | word);
    wr(qts, PSILCFG + PX_CMDA, PX_BUSY | PX_READ | thread);
    for (int i = 0; i < 100; i++) {
        uint32_t a = rd(qts, PSILCFG + PX_CMDA);
        if (!(a & PX_BUSY)) {
            *v = rd(qts, PSILCFG + PX_RDATA);
            return !(a & PX_TOUT);
        }
        tick(qts, 1000);
    }
    return false;
}

/* Ring in ring mode, 8-byte elements (sheet 202 RING_SIZE; 10.1.3.2.1). */
static void ring_setup(H *h, int r)
{
    qtest_memset(h->qts, RMEM(r), 0, 8 * RING_N);
    wr(h->qts, RING_CFG(r) + RING_BA_LO, (uint32_t)RMEM(r));
    wr(h->qts, RING_CFG(r) + RING_BA_HI, (uint32_t)(RMEM(r) >> 32));
    wr(h->qts, RING_CFG(r) + RING_SIZE, RSIZE_ELSIZE8 | RING_N);
}

static uint32_t ring_occ(H *h, int r)
{
    return rd(h->qts, RING_RT(r) + RT_OCC) & 0x1fffff;
}

/* Software pop in ring mode (10.1.3.2.3): read the entry, doorbell -1. */
static uint64_t ring_pop(H *h, int r, unsigned *idx)
{
    uint64_t v = r64(h, RMEM(r) + 8 * (*idx % RING_N));
    *idx += 1;
    wr(h->qts, RING_RT(r) + RT_DB, 0xff);
    return v;
}

/*
 * CPSW_9G for host traffic (12.2.2.4.1 steps 5-10): port 0 enabled,
 * MACs up, statistics on, ALE cleared and enabled, ports forwarding.
 */
static void cpsw_setup(H *h, uint32_t nuctl, int nports)
{
    QTestState *qts = h->qts;
    uint64_t ale = h->base + ALE_OFF;

    wr(qts, h->base + NU_OFF + NU_CONTROL, NU_CTL_P0_ENABLE |
        NU_CTL_P0_RX_PAD | nuctl);
    wr(qts, h->base + NU_OFF + NU_STAT_PORT_EN, 0x1ff);
    for (int p = 1; p <= nports; p++) {
        wr(qts, h->base + PN_OFF(p) + PN_MAC_CONTROL,
           MACCTL_GMII_EN | MACCTL_FULLDUPLEX | MACCTL_GIG);
    }
    wr(qts, ale + ALE_CONTROL, ALE_CLEAR_TABLE);
    for (int i = 0; i < 100 && (rd(qts, ale + ALE_CONTROL) &
                                ALE_CLEAR_TABLE); i++) {
        tick(qts, 10000);
    }
    wr(qts, ale + ALE_CONTROL, ALE_ENABLE);
    for (int p = 0; p <= nports; p++) {
        wr(qts, ale + ALE_PORTCTL(p), PORTSTATE_FORWARD);
    }
    tick(qts, 10000000);
}

/*
 * TISCI (TISCI user guide 12.02.03, "TISCI header", "RM PSI-L" pages):
 * host 12 (A72_2) on NAVSS0_SEC_PROXY_0 threads 13 (low-priority write)
 * and 11 (response), as in tisci-indep-test.c; 64-byte messages, words
 * from offset 4, completion on the last word (TRM 10.2.6.2.2.3).
 */
#define SP_DATA         0x32c00000ULL   /* NAVSS0_SEC_PROXY_0 THREAD_DATA */
#define SP_RT           0x32400000ULL   /* THREAD_STATUS */
#define SP_TX           13
#define SP_RX           11
#define TISCI_HOST      12
#define MSG_RM_PSIL_PAIR 0x1280
#define DEV_NAVSS0      280             /* 5_soc_doc j784s4 devices */

static bool tisci(H *h, uint16_t type, const uint32_t *pl, int nw)
{
    static uint8_t seq = 0x20;
    uint32_t m[15] = { 0 };

    m[0] = type | (TISCI_HOST << 16) | ((uint32_t)++seq << 24);
    m[1] = 1u << 1;                     /* flags: AOP */
    for (int i = 0; i < nw; i++) {
        m[2 + i] = pl[i];
    }
    for (int i = 0; i < 15; i++) {
        wr(h->qts, SP_DATA + 0x1000 * SP_TX + 4 + 4 * i, m[i]);
    }
    for (int i = 0; i < 50; i++) {
        if (rd(h->qts, SP_RT + 0x1000 * SP_RX) & 0xff) {
            uint32_t r0 = rd(h->qts, SP_DATA + 0x1000 * SP_RX + 4);
            uint32_t r1 = rd(h->qts, SP_DATA + 0x1000 * SP_RX + 8);
            for (int k = 2; k < 15; k++) {
                rd(h->qts, SP_DATA + 0x1000 * SP_RX + 4 + 4 * k);
            }
            return (r0 >> 24) == seq && (r1 & (1u << 1));
        }
        tick(h->qts, 100000);
    }
    return false;
}

static bool psil_pair(H *h, uint32_t src, uint32_t dst)
{
    uint32_t pl[3] = { DEV_NAVSS0, src, dst };
    return tisci(h, MSG_RM_PSIL_PAIR, pl, 3);
}

/*
 * UDMA set-up, TRM 10.1.3.3 / 10.1.3.11 and the register workbook:
 *  Tx: ring TXCH is the channel's Tx queue (Table 10-112); TCFG packet
 *      mode; TCQ the completion ring; TCHANRT_PEER8 (peer 0x408) and
 *      TCHANRT_CTL EN.
 *  Rx: free-descriptor ring R_FDQ and receive ring R_RX; RFLOW entries
 *      FLOW0..FLOW0+NFLOW-1 and the default flow RXCH (host descriptors,
 *      PS words in the descriptor, source tag low = back-end src_tag,
 *      destination tag low = flow id); RCFG packet mode; RFLOW_RNG;
 *      RCHANRT_PEER8 and RCHANRT_CTL EN.
 *  PSI-L pairing: regs = the documented registers (TCHAN_THREAD /
 *      RCHAN_THREAD, sheet 210; the CFG_PROXY writing the CPSW9G source
 *      thread's PEER_THREAD_ID and both threads' ENABLE, 10.2.8.2.2.4);
 *      else TISCI_MSG_RM_PSIL_PAIR for UDMA Tx thread -> CPSW9G
 *      destination thread and CPSW9G source thread -> UDMA Rx thread.
 * Returns a note on any pairing step that failed, or NULL.
 */
static const char *udma_setup_route(H *h, int nfdq, bool regs)
{
    QTestState *qts = h->qts;
    const char *note = NULL;

    ring_setup(h, TXCH);
    ring_setup(h, R_TXC);
    ring_setup(h, R_FDQ);
    ring_setup(h, R_RX);

    /* Tx channel */
    wr(qts, TCHAN(TXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(qts, TCHAN(TXCH) + U_CQ, R_TXC);

    /* Rx flows */
    for (int f = FLOW0 - 1; f < FLOW0 + NFLOW; f++) {
        int fl = f < FLOW0 ? RXCH : f;
        wr(qts, RFLOW(fl) + RFA, RFA_PSINFO | R_RX);
        wr(qts, RFLOW(fl) + RFB, 0);
        wr(qts, RFLOW(fl) + RFC, RFC_SRC_LO_SEL(4) | RFC_DST_LO_SEL(2));
        wr(qts, RFLOW(fl) + RFD, (R_FDQ << 16) | R_FDQ);
        wr(qts, RFLOW(fl) + RFE, (R_FDQ << 16) | R_FDQ);
    }
    /* free host descriptors with attached buffers (10.1.2.7.1.7) */
    for (int i = 0; i < nfdq; i++) {
        uint64_t d = RXDESC(i);
        qtest_memset(qts, d, 0, 0x100);
        qtest_memset(qts, RXBUF(i), 0xee, RXBUFLEN);
        qtest_writel(qts, d + 0, PD_TYPE_HOST);
        qtest_writel(qts, d + 8, R_FDQ);
        qtest_writel(qts, d + 36, RXBUFLEN);
        qtest_writel(qts, d + 40, (uint32_t)RXBUF(i));
        qtest_writel(qts, d + 44, (uint32_t)(RXBUF(i) >> 32));
        w64(h, RMEM(R_FDQ) + 8 * i, d);
    }
    wr(qts, RING_RT(R_FDQ) + RT_DB, nfdq);

    wr(qts, RCHAN(RXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(qts, RCHAN(RXCH) + U_CQ, R_RX);
    wr(qts, RCHAN(RXCH) + U_RFLOW_RNG, (NFLOW << 16) | FLOW0);

    if (regs) {
        wr(qts, TCHAN(TXCH) + U_THREAD, DST(CPSW9G_THREAD));
        wr(qts, RCHAN(RXCH) + U_THREAD, CPSW9G_THREAD);
        if (!psil_write(h, CPSW9G_THREAD, PSIL_PEER,
                        (2u << 24) | DST(UDMA_THREAD(RXCH))) ||
            !psil_write(h, CPSW9G_THREAD, PSIL_ENABLE, 1u << 31) ||
            !psil_write(h, DST(CPSW9G_THREAD), PSIL_ENABLE, 1u << 31)) {
            note = "PSI-L CFG_PROXY write timed out";
        }
    } else {
        if (!psil_pair(h, UDMA_THREAD(TXCH), DST(CPSW9G_THREAD))) {
            note = "TISCI PSIL_PAIR UDMA Tx -> CPSW9G NAKed";
        } else if (!psil_pair(h, CPSW9G_THREAD, DST(UDMA_THREAD(RXCH)))) {
            note = "TISCI PSIL_PAIR CPSW9G -> UDMA Rx NAKed";
        }
    }
    wr(qts, TCHANRT(TXCH) + RT_PEER8, 1u << 31);
    wr(qts, TCHANRT(TXCH) + RT_CTL, RT_EN);
    wr(qts, RCHANRT(RXCH) + RT_PEER8, 1u << 31);
    wr(qts, RCHANRT(RXCH) + RT_CTL, RT_EN);

    wr(qts, h->base + P0_OFF + P0_FLOW_ID_OFFSET, FLOW0);
    return note;
}

static const char *udma_setup(H *h, int nfdq)
{
    return udma_setup_route(h, nfdq, false);
}

/*
 * Queue one host packet (10.1.3.6 steps 2-4): a host packet descriptor
 * with one buffer, return queue R_TXC, destination tag low = TO_PORT
 * (12.2.2.3.8.2 Figure 12-122), optional 4 PS words (control words 0-2,
 * 12.2.2.3.8.2 Note), then the Tx ring entry and the doorbell.
 */
static uint64_t host_send(H *h, const uint8_t *f, size_t len, int to_port,
                          const uint32_t *ps, uint32_t info0_flags)
{
    QTestState *qts = h->qts;
    unsigned i = h->txi++;
    uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);
    unsigned slot = i % RING_N;

    qtest_memwrite(qts, b, f, len);
    qtest_memset(qts, d, 0, 0x100);
    qtest_writel(qts, d + 0, PD_TYPE_HOST | (ps ? PD_PSCNT(4) : 0) | len);
    qtest_writel(qts, d + 4, info0_flags);
    qtest_writel(qts, d + 8, R_TXC);
    qtest_writel(qts, d + 12, to_port & 0xff);
    qtest_writel(qts, d + 24, (uint32_t)b);
    qtest_writel(qts, d + 28, (uint32_t)(b >> 32));
    qtest_writel(qts, d + 32, len);
    qtest_writel(qts, d + 36, len);
    qtest_writel(qts, d + 40, (uint32_t)b);
    qtest_writel(qts, d + 44, (uint32_t)(b >> 32));
    if (ps) {
        for (int k = 0; k < 4; k++) {
            qtest_writel(qts, d + 48 + 4 * k, ps[k]);
        }
    }
    w64(h, RMEM(TXCH) + 8 * slot, d);
    wr(qts, RING_RT(TXCH) + RT_DB, 1);
    run(h, 20);
    return d;
}

static void sock_send(H *h, int slot, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd[slot], &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd[slot], f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

static int sock_recv(H *h, int slot, uint8_t *buf, size_t max)
{
    uint32_t be;
    ssize_t n;

    for (int i = 0; i < 50; i++) {
        n = recv(h->fd[slot], &be, 4, MSG_DONTWAIT);
        if (n == 4) {
            uint32_t len = be32_to_cpu(be);
            g_assert_cmpuint(len, <=, max);
            n = recv(h->fd[slot], buf, len, MSG_WAITALL);
            g_assert_cmpint(n, ==, len);
            return len;
        }
        tick(h->qts, 100000);
    }
    return -1;
}

static void sw_drain_all(H *h)
{
    uint8_t b[2048];
    for (int s = 0; s < NSLOT; s++) {
        if (h->fd[s] >= 0) {
            while (sock_recv(h, s, b, sizeof(b)) >= 0) {
                ;
            }
        }
    }
}

/* A received host packet, read back from the receive ring. */
typedef struct Rx {
    uint64_t d;
    uint32_t w[12];
    uint32_t ps[8];
    int nps;
    uint8_t data[RXBUFLEN];
    uint32_t len;
} Rx;

static bool host_recv(H *h, Rx *rx)
{
    for (int i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        tick(h->qts, 100000);
    }
    if (!ring_occ(h, R_RX)) {
        return false;
    }
    rx->d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    for (int k = 0; k < 12; k++) {
        rx->w[k] = qtest_readl(h->qts, rx->d + 4 * k);
    }
    rx->nps = (rx->w[0] >> 22) & 0x3f;
    if (rx->nps > 8) {
        rx->nps = 8;
    }
    for (int k = 0; k < rx->nps; k++) {
        /* 10.1.2.2.1: PS words follow the (optional) 16-byte EPIB */
        rx->ps[k] = qtest_readl(h->qts, rx->d + 48 +
                                ((rx->w[0] >> 29) & 1 ? 16 : 0) + 4 * k);
    }
    rx->len = rx->w[0] & 0x3fffff;
    if (rx->len <= RXBUFLEN) {
        uint64_t b = rx->w[6] | ((uint64_t)(rx->w[7] & 0xffff) << 32);
        qtest_memread(h->qts, b, rx->data, rx->len);
    }
    return true;
}

static void mac(uint8_t *m, uint8_t a, uint8_t b)
{
    m[0] = a; m[1] = 0x11; m[2] = 0x22; m[3] = 0x33; m[4] = 0x44; m[5] = b;
}

static size_t frame(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                    uint16_t type, size_t len)
{
    memset(f, 0, len);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    stw_be_p(f + 12, type);
    for (size_t i = 14; i < len; i++) {
        f[i] = i;
    }
    return len;
}

static uint32_t csum_add(uint32_t s, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i + 1 < n; i += 2) {
        s += lduw_be_p(p + i);
    }
    if (n & 1) {
        s += p[n - 1] << 8;
    }
    return s;
}

static uint16_t csum_fold(uint32_t s)
{
    while (s >> 16) {
        s = (s & 0xffff) + (s >> 16);
    }
    return s;
}

/*
 * IPv4/UDP frame: Ethernet 14, IPv4 20 (correct header checksum), UDP 8,
 * payload.  pseudo_only leaves the folded pseudo-header sum in the UDP
 * checksum field (what a host puts there for offload); else the full
 * UDP checksum.
 */
static size_t udp_frame(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                        size_t plen, bool pseudo_only)
{
    size_t ulen = 8 + plen, len = 14 + 20 + ulen;
    uint8_t *ip = f + 14, *u = f + 34;
    uint32_t s;

    frame(f, da, sa, 0x0800, len);
    ip[0] = 0x45; ip[1] = 0;
    stw_be_p(ip + 2, 20 + ulen);
    stw_be_p(ip + 4, 0x1234); stw_be_p(ip + 6, 0);
    ip[8] = 64; ip[9] = 17;
    stw_be_p(ip + 10, 0);
    stl_be_p(ip + 12, 0xc0a80001); stl_be_p(ip + 16, 0xc0a80002);
    stw_be_p(ip + 10, ~csum_fold(csum_add(0, ip, 20)) & 0xffff);
    stw_be_p(u, 1000); stw_be_p(u + 2, 2000);
    stw_be_p(u + 4, ulen); stw_be_p(u + 6, 0);
    s = csum_add(0, ip + 12, 8) + 17 + ulen;
    if (pseudo_only) {
        stw_be_p(u + 6, csum_fold(s));
    } else {
        uint16_t c = ~csum_fold(csum_add(s, u, ulen)) & 0xffff;
        stw_be_p(u + 6, c ? c : 0xffff);
    }
    return len;
}

static bool udp_ok(const uint8_t *f)
{
    const uint8_t *ip = f + 14, *u = f + 34;
    size_t ulen = lduw_be_p(u + 4);
    uint32_t s = csum_add(0, ip + 12, 8) + 17 + ulen;

    return csum_fold(csum_add(s, u, ulen)) == 0xffff;
}

/* IEEE 802.3 CRC-32 of a frame, as it is appended (little-endian). */
static uint32_t eth_crc(const uint8_t *p, size_t n)
{
    uint32_t c = 0xffffffff;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xedb88320 & -(c & 1));
        }
    }
    return ~c;
}

static void ale_write(H *h, int idx, const uint32_t w[3])
{
    uint64_t ale = h->base + ALE_OFF;
    wr(h->qts, ale + ALE_TBLW0, w[0]);
    wr(h->qts, ale + ALE_TBLW1, w[1]);
    wr(h->qts, ale + ALE_TBLW2, w[2]);
    wr(h->qts, ale + ALE_TBLCTL, TBLCTL_WRITE | idx);
}

/* 9G unicast address entry, Table 12-151, no VLAN. */
static void ale_ucast(H *h, int idx, const uint8_t *m, int port)
{
    uint32_t w[3];
    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | (1u << 28);
    w[2] = port << 2;
    ale_write(h, idx, w);
}

static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* Bring up CPSW + UDMA for one case; a PSI-L failure is a disagreement. */
#define HOST_UP(h, mask, nuctl, nfdq) do {                               \
        const char *_n;                                                  \
        h_start(h, mask);                                                \
        cpsw_setup(h, nuctl, 4);                                         \
        _n = udma_setup(h, nfdq);                                        \
        EXPECT(h, !_n, "model: %s", _n);                                 \
    } while (0)

/*
 * 10.2.3.1.2 / sheet 210: UDMAP CAP2/CAP3 report the channel and flow
 * counts of Table 10-108 (NAVSS0_UDMAP0: 85 Tx, 82 Rx, 256 external,
 * 224 flows), and the ring/channel registers this file programs are
 * there and read back (the strides it infers).
 */
/* HW-VERIFY(dma): the main NAVSS UDMAP and ring accelerator register strides that the workbook gives as + formula: TCHAN and RCHAN configuration 100h per channel (0x30B00000, 0x30C00000), RFLOW 40h per flow (0x30D00000), TCHANRT and RCHANRT 1000h per channel (0x35000000, 0x34000000), ring configuration 100h per ring (0x31080000) and ring realtime 1000h per ring (0x3C000000) (the independent test's inference); TI: sheets 202 and 210/211 give the first instance + formula without the step, TRM 10.2.4.2.2.2 gives 4 KB per ring for the ring realtime region only; the rest is inferred from the region sizes of TRM Table 2-1 and the counts of Tables 10-108/10-117; check: Linux on the EVM with a CPSW interface up: devmem2 0x35000000 + 1000h * n for the Tx channel numbers n that /sys/kernel/debug/dmaengine/summary lists for the interface: TCHANRT_CTL EN (bit 31) set there and clear on the unused neighbours means the 1000h step is right; the same with RCHANRT_CTL at 0x34000000 + 1000h * n; the configuration regions (TCHAN_THREAD at 0x30B00068 + 100h * n, RFLOW_RFA at 0x30D00000 + 40h * flow) may be closed to Linux by the firewalls: read them over JTAG then */
static void test_udma_regs(void)
{
    H h;
    uint32_t cap2, cap3;

    h_start(&h, 0);
    cap2 = rd(h.qts, UDMAP_GCFG + UDMAP_CAP2);
    cap3 = rd(h.qts, UDMAP_GCFG + UDMAP_CAP3);
    g_test_message("CAP2 %08x CAP3 %08x (workbook resets 014A0055, "
                   "010100E0)", cap2, cap3);
    EXPECT(&h, cap2 == 0x014A0055 && cap3 == 0x010100E0,
           "model: sheet 210 UDMAP_CAP2/CAP3 reset 014A0055/010100E0, "
           "reads %08x/%08x", cap2, cap3);
    wr(h.qts, TCHAN(3) + U_THREAD, 0xc640);
    wr(h.qts, RCHAN(3) + U_THREAD, 0x4640);
    wr(h.qts, RFLOW(130) + RFA, 0x20000384);
    wr(h.qts, RING_CFG(903) + RING_BA_LO, 0x90004000);
    EXPECT(&h, rd(h.qts, TCHAN(3) + U_THREAD) == 0xc640 &&
           rd(h.qts, TCHAN(2) + U_THREAD) == 0 &&
           rd(h.qts, RCHAN(3) + U_THREAD) == 0x4640 &&
           rd(h.qts, RFLOW(130) + RFA) == 0x20000384 &&
           rd(h.qts, RFLOW(129) + RFA) == 0 &&
           rd(h.qts, RING_CFG(903) + RING_BA_LO) == 0x90004000,
           "model: TCHAN_THREAD/RCHAN_THREAD/RFLOW_RFA/RING_BA_LO at the "
           "inferred strides do not read back");
    EXPECT(&h, rd(h.qts, TCHAN(0) + U_CFG) == 0x400 &&
           rd(h.qts, RCHAN(0) + U_CFG) == 0x400 &&
           rd(h.qts, RCHAN(0) + U_RFLOW_RNG) == 0x40000000,
           "model: TCFG/RCFG reset 400h, RFLOW_RNG reset 40000000h; reads "
           "%08x %08x %08x", rd(h.qts, TCHAN(0) + U_CFG),
           rd(h.qts, RCHAN(0) + U_CFG), rd(h.qts, RCHAN(0) + U_RFLOW_RNG));
    h_end(&h);
}

/*
 * 10.2.4.2.2.1.1 / 10.2.4.2.2.6: ring mode doorbell adds the signed
 * ENTRY_CNT to the occupancy; a RING_SIZE write resets the ring.
 */
static void test_ring_doorbell(void)
{
    H h;

    h_start(&h, 0);
    ring_setup(&h, 903);
    wr(h.qts, RING_RT(903) + RT_DB, 3);
    EXPECT(&h, ring_occ(&h, 903) == 3, "model: doorbell +3, OCC %u",
           ring_occ(&h, 903));
    wr(h.qts, RING_RT(903) + RT_DB, 0xff);
    EXPECT(&h, ring_occ(&h, 903) == 2, "model: doorbell -1, OCC %u",
           ring_occ(&h, 903));
    wr(h.qts, RING_CFG(903) + RING_SIZE, RSIZE_ELSIZE8 | RING_N);
    EXPECT(&h, ring_occ(&h, 903) == 0, "model: RING_SIZE write keeps OCC "
           "%u", ring_occ(&h, 903));
    h_end(&h);
}

/*
 * 10.2.8.2.2.4 / sheet 196: the CFG_PROXY writes and reads the CPSW9G
 * thread's configuration registers (peer thread ID, enable).
 */
static void test_psil_proxy(void)
{
    H h;
    uint32_t v = 0;
    bool ok;

    h_start(&h, 0);
    ok = psil_write(&h, CPSW9G_THREAD, PSIL_PEER, (2u << 24) | 0x9002);
    EXPECT(&h, ok, "model: CFG_PROXY write to thread %04x: busy or timeout "
           "(CMDA %08x)", CPSW9G_THREAD, rd(h.qts, PSILCFG + PX_CMDA));
    ok = psil_read(&h, CPSW9G_THREAD, PSIL_PEER, &v);
    EXPECT(&h, ok && (v & 0x1f00ffff) == ((2u << 24) | 0x9002),
           "model: CFG_PROXY read of thread %04x PEER_THREAD_ID %08x "
           "(ok %d), want 02009002", CPSW9G_THREAD, v, ok);
    h_end(&h);
}

/*
 * Sheet 210 TCHAN_THREAD / RCHAN_THREAD ("used to pair the Tx DMA channel
 * to a specific destination thread") and 10.2.8.2.2.4 (the CFG_PROXY
 * programs the source thread's peer and the enables): pairing by these
 * registers alone carries a directed host packet to port 1.
 */
static void test_psil_register_pairing(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6], da[6];
    const char *n;
    int got;

    h_start(&h, 0x3 << SLOT_9G(1));
    cpsw_setup(&h, 0, 2);
    n = udma_setup_route(&h, 4, true);
    EXPECT(&h, !n, "model: %s", n);
    mac(sa, 0x02, 0x70);
    mac(da, 0x02, 0x71);
    frame(f, da, sa, 0x0801, 60);
    host_send(&h, f, 60, 1, NULL, 0);
    got = sock_recv(&h, SLOT_9G(1), b, sizeof(b));
    EXPECT(&h, got == 60, "model: sheet 210 TCHAN_THREAD + CFG_PROXY "
           "pairing: host packet not on port 1 (TCHANRT PCNT %u); pairing "
           "works only through TISCI RM_PSIL_PAIR",
           rd(h.qts, TCHANRT(TXCH) + RT_PCNT));
    h_end(&h);
}

/*
 * 12.2.2.3.8.2 / 10.1.3.6: a host packet with TO_PORT=1 in the
 * destination tag goes out of port 1 only (directed, no lookup), the
 * descriptor comes back on its return queue, port 0 statistics count a
 * good receive frame, port 1 a transmit frame, TCHANRT PCNT/BCNT count it.
 */
static void test_host_tx_directed(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6], da[6];
    uint64_t d, got = 0;
    int n;
    unsigned ci = 0;

    HOST_UP(&h, 0xf << SLOT_9G(1), 0, 4);
    /* TISCI RM PSI-L page: PSIL_PAIR programs the channel's THRD_ID */
    EXPECT(&h, rd(h.qts, TCHAN(TXCH) + U_THREAD) == DST(CPSW9G_THREAD),
           "model: after PSIL_PAIR TCHAN_THREAD %08x, want %04x",
           rd(h.qts, TCHAN(TXCH) + U_THREAD), DST(CPSW9G_THREAD));
    mac(sa, 0x02, 0x70);
    mac(da, 0x02, 0x71);
    frame(f, da, sa, 0x0801, 60);
    d = host_send(&h, f, 60, 1, NULL, 0);
    n = sock_recv(&h, SLOT_9G(1), b, sizeof(b));
    EXPECT(&h, n == 60 && !memcmp(b, f, 60),
           "model: directed host packet to port 1: got %d bytes (Tx ring "
           "OCC %u HWOCC %u, TCHANRT CTL %08x PCNT %u, P0 RXGOOD %u)", n,
           ring_occ(&h, TXCH), rd(h.qts, RING_RT(TXCH) + 0x20),
           rd(h.qts, TCHANRT(TXCH) + RT_CTL), rd(h.qts, TCHANRT(TXCH) + RT_PCNT),
           rd(h.qts, h.base + STAT_OFF(0) + ST_RXGOOD));
    EXPECT(&h, sock_recv(&h, SLOT_9G(2), b, sizeof(b)) < 0 &&
           sock_recv(&h, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: directed packet also left another port");
    for (int i = 0; i < 20 && !ring_occ(&h, R_TXC); i++) {
        run(&h, 1);
    }
    if (ring_occ(&h, R_TXC)) {
        got = ring_pop(&h, R_TXC, &ci);
    }
    EXPECT(&h, got == d, "model: 10.1.3.6 step 10: descriptor %" PRIx64
           " not returned to queue %d (OCC %u, entry %" PRIx64 ")", d, R_TXC,
           ring_occ(&h, R_TXC), got);
    EXPECT(&h, rd(h.qts, h.base + STAT_OFF(0) + ST_RXGOOD) == 1 &&
           rd(h.qts, h.base + STAT_OFF(1) + ST_TXGOOD) == 1,
           "model: statistics P0 RXGOOD %u P1 TXGOOD %u, want 1 1",
           rd(h.qts, h.base + STAT_OFF(0) + ST_RXGOOD),
           rd(h.qts, h.base + STAT_OFF(1) + ST_TXGOOD));
    EXPECT(&h, rd(h.qts, TCHANRT(TXCH) + RT_PCNT) == 1 &&
           rd(h.qts, TCHANRT(TXCH) + RT_BCNT) == 60,
           "model: TCHANRT PCNT %u BCNT %u, want 1 60",
           rd(h.qts, TCHANRT(TXCH) + RT_PCNT),
           rd(h.qts, TCHANRT(TXCH) + RT_BCNT));
    h_end(&h);
}

/*
 * 12.2.2.3.8.2: a host packet without TO_PORT is switched by the
 * ALE: to the port of its known unicast DA only; a broadcast floods all
 * forwarding Ethernet ports.  Short frames are padded with P0_RX_PAD
 * (12.2.2.3.8.2) and dropped without it.
 */
static void test_host_tx_switched(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6], da[6];
    int n;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_RX_PAD, 4);
    mac(sa, 0x02, 0x70);
    mac(da, 0x02, 0x72);
    ale_ucast(&h, 10, da, 2);
    frame(f, da, sa, 0x0801, 60);
    host_send(&h, f, 60, 0, NULL, 0);
    n = sock_recv(&h, SLOT_9G(2), b, sizeof(b));
    EXPECT(&h, n == 60 && !memcmp(b, f, 60),
           "model: ALE-switched host packet to the port 2 address: got %d "
           "bytes on port 2", n);
    EXPECT(&h, sock_recv(&h, SLOT_9G(1), b, sizeof(b)) < 0 &&
           sock_recv(&h, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: known-unicast host packet also left port 1 or 3");
    frame(f, bcast, sa, 0x0801, 60);
    host_send(&h, f, 60, 0, NULL, 0);
    for (int p = 1; p <= 4; p++) {
        n = sock_recv(&h, SLOT_9G(p), b, sizeof(b));
        EXPECT(&h, n == 60, "model: host broadcast not flooded to port %d "
               "(%d)", p, n);
    }
    frame(f, bcast, sa, 0x0801, 42);
    host_send(&h, f, 42, 1, NULL, 0);
    n = sock_recv(&h, SLOT_9G(1), b, sizeof(b));
    EXPECT(&h, n == 60 && !memcmp(b, f, 42) && !b[42] && !b[59],
           "model: 12.2.2.3.8.2 P0_RX_PAD: 42-byte host packet out as %d "
           "bytes, want 60 (zero padded)", n);
    h_end(&h);
}

/*
 * 12.2.2.3.8.1 / 10.1.2.2.1: a frame into port 2 for the host's
 * address lands in a free-descriptor buffer and on the receive ring:
 * host descriptor type, packet length and data, the source tag low byte
 * = P0_SRC_ID_A PORT2 (INFO word 3, Figure 12-116, RFC src_tag_lo_sel 4),
 * PKT_TYPE 7 (INFO word 0, Figure 12-113) in PD word 2, port 0 TXGOOD,
 * RCHANRT PCNT, the free descriptor taken from R_FDQ.
 */
static void test_host_rx(void)
{
    H h;
    uint8_t f[128], sa[6], hm[6];
    Rx rx;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 4);
    wr(h.qts, h.base + P0_OFF + P0_SRC_ID_A, 0x44335522);
    mac(hm, 0x02, 0x60);
    mac(sa, 0x02, 0x61);
    ale_ucast(&h, 10, hm, 0);
    frame(f, hm, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(2), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: 12.2.2.3.8.1 frame for the host "
           "address from port 2 not on receive ring %d (FDQ OCC %u, "
           "RCHANRT CTL %08x)", R_RX, ring_occ(&h, R_FDQ),
           rd(h.qts, RCHANRT(RXCH) + RT_CTL));
    g_test_message("rx PD %08x %08x %08x %08x len %u", rx.w[0], rx.w[1],
                   rx.w[2], rx.w[3], rx.len);
    CHECK(&h, rx.len == 60 && !memcmp(rx.data, f, 60),
          "model: received packet length %u / data differ", rx.len);
    CHECK(&h, (rx.w[0] >> 30) == 1, "model: PD word 0 type %u, want 1",
          rx.w[0] >> 30);
    CHECK(&h, ((rx.w[3] >> 16) & 0xff) == 0x55,
          "model: Figure 12-116 SRC_ID = P0_SRC_ID_A PORT2 (55h) in the "
          "source tag low (RFC sel 4), PD word 3 %08x", rx.w[3]);
    CHECK(&h, (rx.w[2] >> 27) == 7, "model: Figure 12-113 PKT_TYPE 7 in "
          "PD word 2, reads %08x", rx.w[2]);
    CHECK(&h, rd(h.qts, h.base + STAT_OFF(0) + ST_TXGOOD) == 1,
          "model: P0 TXGOOD %u, want 1",
          rd(h.qts, h.base + STAT_OFF(0) + ST_TXGOOD));
    CHECK(&h, rd(h.qts, RCHANRT(RXCH) + RT_PCNT) == 1,
          "model: RCHANRT PCNT %u, want 1",
          rd(h.qts, RCHANRT(RXCH) + RT_PCNT));
    CHECK(&h, ring_occ(&h, R_FDQ) == 3, "model: free ring OCC %u after one "
          "packet, want 3", ring_occ(&h, R_FDQ));
    DONE(&h);
}

/*
 * 12.2.2.3.8.1 (INFO word 0 FLOW_ID and the worked example "port 4
 * priority 5 -> flow 29") and sheet 71 MAC_ONLY_DEF_DIS ("the default
 * thread will be {port,priority}"): without thread mapping the flow is
 * {from_port-1, switch priority} + FLOW_ID_OFFSET, so a priority-0 frame
 * from port 2 is flow 8 + offset.  (12.2.2.3.6.1.13.3.1 has it otherwise:
 * there the default flow ID is the received priority after remapping.)
 */
/* HW-VERIFY(cpsw): with the ALE default thread disabled (ALE_THREADMAPDEF DEFTHREAD_EN 0) and no classifier match, a frame to the host goes to flow CPSW_P0_FLOW_ID_OFFSET + 0 in the model whatever its port and priority, not offset + {receive port - 1, priority} (the independent test host/rx-default-flow expects offset + 8 for a port-2 priority-0 frame); TI: contradicts itself: TRM 12.2.2.3.8.1 and Figure 12-113 give the default flow as {from_port-1, switch priority} (example: port 4 priority 5 = flow 29) and sheet 71 MAC_ONLY_DEF_DIS says the default thread will be {port,priority}, while 12.2.2.3.6.1.13.3.1 says the switch default flow ID is the remapped received packet priority (0 to 7); check: Linux on the EVM with CPSW9G ports up: clear bit 15 of ALE_THREADMAPDEF (devmem2 0x0C03E134 w), send a priority-0 frame into port 2 and see which RX flow receives it (the per-flow rx counters of ethtool -S, or which UDMA RX flow ring fills): flow base + 0 supports the model, base + 8 the test; note that TI's driver then no longer gets frames on its default flow until the bit is set again */
static void test_host_rx_default_flow(void)
{
    H h;
    uint8_t f[128], sa[6], hm[6];
    Rx rx;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 4);
    mac(hm, 0x02, 0x60);
    mac(sa, 0x02, 0x61);
    ale_ucast(&h, 10, hm, 0);
    frame(f, hm, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(2), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: frame from port 2 not received");
    EXPECT(&h, (rx.w[1] & 0x3fff) == FLOW0 + 8 && (rx.w[3] & 0xff) ==
           FLOW0 + 8,
           "model: 12.2.2.3.8.1 default flow {port-1, prio} = 8 + "
           "FLOW_ID_OFFSET %d = %d; PD word 1 flow %u, dest tag %u", FLOW0,
           FLOW0 + 8, rx.w[1] & 0x3fff, rx.w[3] & 0xff);
    h_end(&h);
}

/*
 * 12.2.2.3.6.1.13.2/13.3.1, sheet 71 THREADMAPDEF: with the ALE
 * default thread enabled the flow is DEFTHREADVAL + FLOW_ID_OFFSET;
 * disabled, the switch default comes back.  The port 1 priority-0 flow
 * is 0 by either TRM reading.
 */
static void test_host_rx_threadmap(void)
{
    H h;
    uint8_t f[128], sa[6], hm[6];
    Rx rx;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 8);
    mac(hm, 0x02, 0x60);
    mac(sa, 0x02, 0x61);
    ale_ucast(&h, 10, hm, 0);
    frame(f, hm, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: frame for the host from port 1 "
           "not received");
    EXPECT(&h, (rx.w[1] & 0x3fff) == FLOW0, "model: port 1 priority 0 "
           "flow %u, want FLOW_ID_OFFSET %d", rx.w[1] & 0x3fff, FLOW0);
    wr(h.qts, h.base + ALE_OFF + ALE_THREADMAPDEF, (1u << 15) | 5);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: frame with default thread "
           "enabled not received");
    EXPECT(&h, (rx.w[1] & 0x3fff) == FLOW0 + 5 &&
           (rx.w[3] & 0xff) == FLOW0 + 5,
           "model: 12.2.2.3.6.1.13.3.1 ALE default thread 5 + offset %d: PD "
           "word 1 flow %u, dest tag %u", FLOW0, rx.w[1] & 0x3fff,
           rx.w[3] & 0xff);
    wr(h.qts, h.base + P0_OFF + P0_FLOW_ID_OFFSET, FLOW0 + 2);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx) && (rx.w[1] & 0x3fff) == FLOW0 + 7,
           "model: FLOW_ID_OFFSET %d + default thread 5: flow %u", FLOW0 + 2,
           rx.w[1] & 0x3fff);
    h_end(&h);
}

/*
 * 12.2.2.3.8.3.1.1 / Figure 12-119: a good IPv4 UDP frame to the
 * host has status word 2 (PS word 2 with rx_psinfo_present) IPV4_VALID,
 * UDP, no error, CHECKSUM_ADD FFFFh; a corrupted one CHECKSUM_ERROR.
 */
static void test_rx_csum(void)
{
    H h;
    uint8_t f[128], sa[6], hm[6];
    Rx rx;
    size_t len;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 8);
    mac(hm, 0x02, 0x60);
    mac(sa, 0x02, 0x61);
    ale_ucast(&h, 10, hm, 0);
    len = udp_frame(f, hm, sa, 26, false);
    g_assert_true(udp_ok(f));
    sock_send(&h, SLOT_9G(1), f, len);
    EXPECT(&h, host_recv(&h, &rx), "model: UDP frame not received");
    g_test_message("ps %d: %08x %08x %08x %08x", rx.nps, rx.ps[0], rx.ps[1],
                   rx.ps[2], rx.ps[3]);
    EXPECT(&h, rx.nps >= 3, "model: 12.2.2.3.8.1 Note: status words not "
           "in the PS region (count %d)", rx.nps);
    EXPECT(&h, (rx.ps[2] & 0x1fffff) == ((1u << 20) | 0xffff),
           "model: Figure 12-119 good IPv4 UDP: status word 2 %08x, want "
           "IPV4_VALID, UDP, no error, CHECKSUM_ADD FFFFh", rx.ps[2]);
    f[len - 1] ^= 0x5a;
    sock_send(&h, SLOT_9G(1), f, len);
    EXPECT(&h, host_recv(&h, &rx), "model: bad-checksum UDP frame not "
           "received");
    EXPECT(&h, (rx.ps[2] & (7u << 18 | 1u << 16 | 1u << 20)) ==
           ((1u << 20) | (1u << 16)),
           "model: Figure 12-119 bad IPv4 UDP checksum: status word 2 "
           "%08x, want IPV4_VALID and CHECKSUM_ERROR", rx.ps[2]);
    h_end(&h);
}

/*
 * 12.2.2.3.8.4 / Figure 12-124: with RX_CHECKSUM_EN the host packet
 * gets the checksum of CHECKSUM_BYTECOUNT bytes from CHECKSUM_START_BYTE
 * inserted at CHECKSUM_RESULT (bytes numbered from 1): the UDP checksum
 * field seeded with the pseudo-header sum comes out a valid UDP checksum
 * (control word 2 as TI's am65-cpsw-nuss.c:2059 builds it).  "The
 * RX_CHECKSUM_EN bit ... must be set for receive checksum operation to be
 * enabled": without it the packet leaves unchanged.
 */
static void test_tx_csum(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6], da[6];
    uint32_t ps[4] = { 0 };
    size_t len;
    int n;

    HOST_UP(&h, 0xf << SLOT_9G(1), 0, 4);
    mac(sa, 0x02, 0x70);
    mac(da, 0x02, 0x71);
    len = udp_frame(f, da, sa, 26, true);
    ps[2] = (41u << 24) | (35u << 16) | (len - 34);
    wr(h.qts, h.base + P0_OFF + P0_CONTROL, P0_RX_CHECKSUM_EN);
    host_send(&h, f, len, 1, ps, 0);
    n = sock_recv(&h, SLOT_9G(1), b, sizeof(b));
    EXPECT(&h, n == (int)len, "model: checksum-offload host packet: %d "
           "bytes", n);
    CHECK(&h, udp_ok(b) && !memcmp(b, f, 40) &&
          !memcmp(b + 42, f + 42, len - 42),
          "model: 12.2.2.3.8.4 inserted UDP checksum %04x is not valid",
          lduw_be_p(b + 40));
    wr(h.qts, h.base + P0_OFF + P0_CONTROL, 0);
    host_send(&h, f, len, 1, ps, 0);
    n = sock_recv(&h, SLOT_9G(1), b, sizeof(b));
    CHECK(&h, n == (int)len && !memcmp(b, f, len),
          "model: 12.2.2.3.8.4 RX_CHECKSUM_EN clear: checksum still "
          "inserted (%d bytes, field %04x, was %04x)", n,
          n > 41 ? lduw_be_p(b + 40) : 0, lduw_be_p(f + 40));
    DONE(&h);
}

/*
 * 12.2.2.3.6.4 / 6.4.5 / Figure 12-113: with P0_TX_CRC_REMOVE clear
 * host-bound packets carry the 4-byte Ethernet CRC (length includes it,
 * PASS_CRC set); with it set they do not.
 */
static void test_host_rx_crc(void)
{
    H h;
    uint8_t f[128], sa[6], hm[6];
    Rx rx;
    uint32_t crc;

    HOST_UP(&h, 0xf << SLOT_9G(1), 0, 8);
    mac(hm, 0x02, 0x60);
    mac(sa, 0x02, 0x61);
    ale_ucast(&h, 10, hm, 0);
    frame(f, hm, sa, 0x0801, 60);
    crc = eth_crc(f, 60);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: frame not received");
    EXPECT(&h, rx.len == 64 && !memcmp(rx.data, f, 60) &&
           ldl_le_p(rx.data + 60) == crc,
           "model: 12.2.2.3.6.4 P0_TX_CRC_REMOVE=0: packet to host %u bytes "
           "(want 64 with CRC %08x, has %08x)", rx.len, crc,
           rx.len >= 64 ? ldl_le_p(rx.data + 60) : 0);
    wr(h.qts, h.base + NU_OFF + NU_CONTROL,
       NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD | NU_CTL_P0_TX_CRC_REMOVE);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx) && rx.len == 60,
           "model: P0_TX_CRC_REMOVE=1: packet to host %u bytes, want 60",
           rx.len);
    h_end(&h);
}

/*
 * sheet 71 PORTCTL MACONLY / MACONLY_CAF: a MAC-only port sends all
 * it receives only to the host (a broadcast is not flooded to the other
 * ports); "the lookup engine will not send traffic to the ports with the
 * maconly bit set" (a broadcast from port 2 does not reach port 1); the
 * host can still direct to it; with MACONLY_CAF an unknown unicast from
 * it reaches the host too ("transfer all received good frames").
 */
static void test_maconly(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6], da[6];
    Rx rx;
    int n;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 8);
    wr(h.qts, h.base + ALE_OFF + ALE_PORTCTL(1),
       PORTSTATE_FORWARD | PORTCTL_MACONLY);
    mac(sa, 0x02, 0x61);
    frame(f, bcast, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(1), f, 60);
    n = sock_recv(&h, SLOT_9G(2), b, sizeof(b));
    CHECK(&h, n < 0, "model: MACONLY port 1 broadcast flooded to port 2");
    CHECK(&h, host_recv(&h, &rx) && rx.len == 60,
          "model: MACONLY port 1 broadcast not received by the host");
    mac(sa, 0x02, 0x62);
    frame(f, bcast, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(2), f, 60);
    CHECK(&h, sock_recv(&h, SLOT_9G(1), b, sizeof(b)) < 0,
          "model: lookup sent a port 2 broadcast to MACONLY port 1");
    CHECK(&h, sock_recv(&h, SLOT_9G(3), b, sizeof(b)) == 60,
          "model: port 2 broadcast not flooded to port 3");
    while (host_recv(&h, &rx)) {
        ;
    }
    sw_drain_all(&h);
    frame(f, bcast, sa, 0x0801, 60);
    host_send(&h, f, 60, 1, NULL, 0);
    CHECK(&h, sock_recv(&h, SLOT_9G(1), b, sizeof(b)) == 60,
          "model: host cannot direct a packet to MACONLY port 1");
    wr(h.qts, h.base + ALE_OFF + ALE_PORTCTL(1),
       PORTSTATE_FORWARD | PORTCTL_MACONLY | (1u << 13));
    mac(sa, 0x02, 0x63);
    mac(da, 0x02, 0x7e);
    frame(f, da, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(1), f, 60);
    CHECK(&h, host_recv(&h, &rx) && rx.len == 60 && !memcmp(rx.data, da, 6),
          "model: MACONLY_CAF: unknown unicast from port 1 not at the "
          "host");
    CHECK(&h, sock_recv(&h, SLOT_9G(2), b, sizeof(b)) < 0,
          "model: MACONLY_CAF unicast flooded to port 2");
    DONE(&h);
}

/* A classifier entry (sheet 71 POLICECFG0-7 through POLICETBLCTL). */
static void classifier(H *h, int idx, uint32_t cfg0, uint32_t egressop)
{
    uint64_t ale = h->base + ALE_OFF;

    for (int i = 1; i < 8; i++) {
        wr(h->qts, ale + ALE_POLICECFG(i), 0);
    }
    wr(h->qts, ale + ALE_POLICECFG(0), cfg0);
    wr(h->qts, ale + ALE_EGRESSOP, egressop);
    wr(h->qts, ale + ALE_POLICETBLCTL, (1u << 31) | idx);
}

/*
 * 12.2.2.3.6.1.13.3.1 / sheet 71 THREADMAPCTL/THREADMAPVAL: a
 * classifier match with THREAD_EN gives its THREADVAL + FLOW_ID_OFFSET
 * as the flow, over the ALE default thread.  First a priority-match
 * classifier as TI's cpsw_ale.c:1717-1729 sets one up (POLICECFG0
 * PRI_MEN/PRI_VAL), then a port-match one (PORT_MEN/PORT_NUM).
 */
static void test_host_rx_classifier_flow(void)
{
    H h;
    uint8_t f[128], sa[6], hm[6];
    Rx rx;
    uint64_t ale;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 8);
    ale = h.base + ALE_OFF;
    mac(hm, 0x02, 0x60);
    mac(sa, 0x02, 0x61);
    ale_ucast(&h, 10, hm, 0);
    wr(h.qts, ale + ALE_THREADMAPDEF, (1u << 15) | 5);
    classifier(&h, 0, 1u << 19, 0);             /* PRI_MEN, PRI_VAL 0 */
    wr(h.qts, ale + ALE_THREADMAPCTL, 0);
    wr(h.qts, ale + ALE_THREADMAPVAL, (1u << 15) | 3);
    frame(f, hm, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: frame not received");
    CHECK(&h, (rx.w[1] & 0x3fff) == FLOW0 + 3,
          "model: 12.2.2.3.6.1.13.3.1 priority-0 classifier 0 thread 3 + "
          "offset %d: flow %u", FLOW0, rx.w[1] & 0x3fff);
    classifier(&h, 0, 0, 0);
    classifier(&h, 3, (1u << 31) | (1u << 25), 0);  /* PORT_MEN, port 1 */
    wr(h.qts, ale + ALE_THREADMAPCTL, 3);
    wr(h.qts, ale + ALE_THREADMAPVAL, (1u << 15) | 9);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: frame not received");
    CHECK(&h, (rx.w[1] & 0x3fff) == FLOW0 + 9,
          "model: 12.2.2.3.6.1.13.3.1 port-1 classifier 3 thread 9 + "
          "offset %d: flow %u", FLOW0, rx.w[1] & 0x3fff);
    sock_send(&h, SLOT_9G(2), f, 60);
    CHECK(&h, host_recv(&h, &rx) && (rx.w[1] & 0x3fff) == FLOW0 + 5,
          "model: no classifier hit (port 2): default thread 5 + offset, "
          "flow %u", rx.w[1] & 0x3fff);
    DONE(&h);
}

/*
 * 12.2.2.3.8.5 / 12.2.2.3.6.1.7.1 / sheet 71 CPSW_ALE_EGRESSOP: a
 * classifier (the priority match TI's cpsw_ale.c uses, which this model
 * honours for thread mapping) with egress opcode FFh (swap SA and DA) and
 * destination ports = host sends a matching packet to the host with SA
 * and DA swapped.  How EGRESSOP binds to a classifier is not in TI's
 * text; here it is written with the entry's POLICECFG registers.
 */
/* HW-VERIFY(cpsw): CPSW_ALE_EGRESSOP is bound to a classifier by writing it together with the entry's POLICECFG registers before the POLICETBLCTL write (the independent test's guess; the model has no egress operations); TI: TRM 12.2.2.3.8.5 and 12.2.2.3.6.1.7.1 describe the egress opcode and DEST_PORTS but not how the register is tied to a classifier entry; check: on the EVM's CPSW9G with Linux up on it: write ALE_EGRESSOP 0x0C03E0FC = FF000001h (swap SA/DA, destination the host), then a priority classifier through POLICECFG0-7 (0x0C03E100-0x0C03E11C) and POLICETBLCTL (0x0C03E120), send a matching frame and look at the frame Linux receives (tcpdump -e): SA and DA swapped means the binding is by the table write */
static void test_egress_op_swap(void)
{
    H h;
    uint8_t f[128], sa[6], da[6];
    Rx rx;

    HOST_UP(&h, 0xf << SLOT_9G(1), NU_CTL_P0_TX_CRC_REMOVE, 8);
    mac(sa, 0x02, 0x61);
    mac(da, 0x02, 0x7d);
    classifier(&h, 2, 1u << 19, (0xffu << 24) | 1);  /* PRI_MEN, pri 0 */
    frame(f, da, sa, 0x0801, 60);
    sock_send(&h, SLOT_9G(1), f, 60);
    EXPECT(&h, host_recv(&h, &rx), "model: 12.2.2.3.8.5 classifier with "
           "egress op to the host: nothing at the host");
    EXPECT(&h, rx.len == 60 && !memcmp(rx.data, sa, 6) &&
           !memcmp(rx.data + 6, da, 6) && !memcmp(rx.data + 12, f + 12, 48),
           "model: EGRESS_OP FFh: host packet DA %02x..%02x SA ..%02x, want "
           "SA/DA swapped", rx.data[0], rx.data[5], rx.data[11]);
    h_end(&h);
}

/* PTP (Annex F) Sync frame, sequenceId seq (as in cpsw-indep-switch). */
static size_t ptp_frame(uint8_t *f, const uint8_t *sa, uint16_t seq)
{
    static const uint8_t d[6] = { 0x01, 0x1b, 0x19, 0, 0, 0 };
    frame(f, d, sa, 0x88f7, 90);
    f[14] = 0x00;                       /* messageType Sync */
    f[15] = 0x02;
    stw_be_p(f + 14 + 30, seq);
    return 90;
}

static bool cpts_get(H *h, int type, uint32_t ev[4])
{
    uint64_t c = h->base + CPTS_OFF;

    for (int i = 0; i < 40; i++) {
        if (rd(h->qts, c + CPTS_INTSTAT_RAW) & 1) {
            ev[0] = rd(h->qts, c + CPTS_EVENT_0);
            ev[1] = rd(h->qts, c + CPTS_EVENT_1);
            ev[2] = rd(h->qts, c + CPTS_EVENT_2);
            ev[3] = rd(h->qts, c + CPTS_EVENT_3);
            wr(h->qts, c + CPTS_EVENT_POP, 1);
            if (EV1_TYPE(ev[1]) == type) {
                return true;
            }
            continue;
        }
        tick(h->qts, 100000);
    }
    return false;
}

/*
 * 12.2.2.3.7.15 / Figure 12-123: a host packet with TIMESTAMP_EN,
 * DOMAIN, MSG_TYPE and SEQUENCE_ID in control word 1 sent on a port with
 * TS_TX_HOST_TS_EN gives a host transmit event (type 7) with those values
 * and the port.
 */
static void test_cpts_host_event(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6], da[6];
    uint32_t ps[4] = { 0 }, ev[4] = { 0 };
    uint64_t c;

    HOST_UP(&h, 0xf << SLOT_9G(1), 0, 4);
    c = h.base + CPTS_OFF;
    wr(h.qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(h.qts, h.base + PN_OFF(1) + PN_TS_CTL, 1u << 11);
    mac(sa, 0x02, 0x70);
    mac(da, 0x02, 0x71);
    frame(f, da, sa, 0x0801, 60);
    ps[1] = (1u << 31) | (0x2a << 20) | (3u << 16) | 0x4321;
    host_send(&h, f, 60, 1, ps, 0);
    EXPECT(&h, sock_recv(&h, SLOT_9G(1), b, sizeof(b)) == 60,
           "model: TIMESTAMP_EN host packet not sent on port 1");
    EXPECT(&h, cpts_get(&h, EV_HOST, ev), "model: 12.2.2.3.7.15 no host "
           "transmit event (type 7); last EVENT_1 %08x", ev[1]);
    EXPECT(&h, EV1_PORT(ev[1]) == 1 && EV1_MSGTYPE(ev[1]) == 3 &&
           EV1_SEQID(ev[1]) == 0x4321 && (ev[2] & 0xff) == 0x2a,
           "model: host event port %u msg %u seq %x domain %x, want 1 3 "
           "4321 2a", EV1_PORT(ev[1]), EV1_MSGTYPE(ev[1]), EV1_SEQID(ev[1]),
           ev[2] & 0xff);
    h_end(&h);
}

/*
 * 12.2.2.3.7.13.5.2 Annex F: a time-sync frame from the host leaving
 * port 1 with TS_TX_ANNEX_F_EN and the message type enabled gives an
 * Ethernet transmit event (type 5) with the port and sequence ID.
 */
static void test_cpts_tx_event(void)
{
    H h;
    uint8_t f[128], b[2048], sa[6];
    uint32_t ev[4] = { 0 };
    uint64_t c;

    HOST_UP(&h, 0xf << SLOT_9G(1), 0, 4);
    c = h.base + CPTS_OFF;
    wr(h.qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(h.qts, h.base + PN_OFF(1) + PN_TS_SEQ_LTYPE, (0x1e << 16) | 0x88f7);
    wr(h.qts, h.base + PN_OFF(1) + PN_TS_CTL, (1u << 16) | (1u << 4));
    mac(sa, 0x02, 0x70);
    ptp_frame(f, sa, 0x2345);
    host_send(&h, f, 90, 1, NULL, 0);
    EXPECT(&h, sock_recv(&h, SLOT_9G(1), b, sizeof(b)) == 90,
           "model: PTP host packet not sent on port 1");
    EXPECT(&h, cpts_get(&h, EV_TX, ev), "model: 12.2.2.3.7.13.5.2 no "
           "Ethernet transmit event (type 5); last EVENT_1 %08x", ev[1]);
    EXPECT(&h, EV1_PORT(ev[1]) == 1 && EV1_MSGTYPE(ev[1]) == 0 &&
           EV1_SEQID(ev[1]) == 0x2345,
           "model: transmit event port %u msg %u seq %x, want 1 0 2345",
           EV1_PORT(ev[1]), EV1_MSGTYPE(ev[1]), EV1_SEQID(ev[1]));
    h_end(&h);
}

/*
 * TRM 10.2.9.2.3 / sheet 72: CPSW_PSILSS0 (the 5-endpoint
 * PDMA_CPSW_PSILSS0 of Table 10-143: PDMA_STRM, SPI_G0, SPI_G1, the CPSW
 * stream, SPARE) "shows the current link status of all the PSIL
 * endpoints" and tracks "any links that went down, from being active and
 * running to a down state" (DOWN, W1TC).  Nothing has gone down here, so
 * DOWN reads 0 before and after a PSIL_PAIR of the CPSW2G (CPSW1) thread
 * 0x4640 (k3-psil-j784s4.c:111).  LINK is only logged: the one value TI
 * states for it is the reset 0h of sheet 72 (LINK STATUS R, reset 0h),
 * which two reset-value cases hold (cpsw-indep psilss/regs, dma-indep
 * regs/NAVSS0_PSILSS/reset); TI gives no bit order, polarity or running
 * value and no TI driver reads LINK or DOWN.
 */
/* HW-VERIFY(cpsw): CPSW_PSILSS0 LINK (0x03404020) is not checked here (only its reset 0h, by the reset-value cases) and DOWN (0x03404040) reads 0 while no link went down; TI: TRM 10.2.9.2.3 says the PSILSS MMRs show the current link status of all PSIL endpoints and the links that went down, sheet 72 gives LINK reset 0h (R) and DOWN reset 0h (R/W1TC), PDK cslr_psilss.h has LINK[8]/DOWN[8] words, no bit order, polarity or running value anywhere, no TI driver reads them; check: on the EVM md.l 0x03404020 1 and md.l 0x03404040 1 right after PORz, again after the CPSW LPSC is on and a port is up, and after an LPSC reset of the CPSW: shows when LINK bits set and whether DOWN latches */
static void test_psilss_link(void)
{
    H h;
    uint32_t link0, down0, link1, down1;

    h_start(&h, 0);
    link0 = rd(h.qts, CPSW_PSILSS0_BASE + 0x20);
    down0 = rd(h.qts, CPSW_PSILSS0_BASE + 0x40);
    psil_pair(&h, UDMA_THREAD(5), DST(0x4640));
    link1 = rd(h.qts, CPSW_PSILSS0_BASE + 0x20);
    down1 = rd(h.qts, CPSW_PSILSS0_BASE + 0x40);
    g_test_message("CPSW_PSILSS0 LINK %08x DOWN %08x; after pairing LINK "
                   "%08x DOWN %08x", link0, down0, link1, down1);
    EXPECT(&h, down0 == 0 && down1 == 0,
           "model: 10.2.9.2.3 CPSW_PSILSS0 DOWN %08x / %08x with no link "
           "gone down (want 0)", down0, down1);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/cpsw-indep/host/udma-regs", test_udma_regs);
    qtest_add_func("/cpsw-indep/host/ring-doorbell", test_ring_doorbell);
    qtest_add_func("/cpsw-indep/host/psil-proxy", test_psil_proxy);
    qtest_add_func("/cpsw-indep/host/psil-register-pairing",
                   test_psil_register_pairing);
    qtest_add_func("/cpsw-indep/host/tx-directed", test_host_tx_directed);
    qtest_add_func("/cpsw-indep/host/tx-switched", test_host_tx_switched);
    qtest_add_func("/cpsw-indep/host/rx", test_host_rx);
    qtest_add_func("/cpsw-indep/host/rx-default-flow",
                   test_host_rx_default_flow);
    qtest_add_func("/cpsw-indep/host/rx-threadmap", test_host_rx_threadmap);
    qtest_add_func("/cpsw-indep/host/rx-csum", test_rx_csum);
    qtest_add_func("/cpsw-indep/host/tx-csum", test_tx_csum);
    qtest_add_func("/cpsw-indep/host/rx-crc", test_host_rx_crc);
    qtest_add_func("/cpsw-indep/host/rx-classifier-flow",
                   test_host_rx_classifier_flow);
    qtest_add_func("/cpsw-indep/host/egress-op-swap", test_egress_op_swap);
    qtest_add_func("/cpsw-indep/host/maconly", test_maconly);
    qtest_add_func("/cpsw-indep/host/cpts-host-event", test_cpts_host_event);
    qtest_add_func("/cpsw-indep/host/cpts-tx-event", test_cpts_tx_event);
    qtest_add_func("/cpsw-indep/host/psilss-link", test_psilss_link);
    return g_test_run();
}
