/*
 * Fidelity qtests for the j784s4-evm models: QEMU bug classes
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The classes are those of a review of QEMU
 * bugs (its tests
 * #1, #2, #6 and #13 and two suspected bugs), meant for an ASan and
 * UBSan build: a test passes when QEMU neither aborts nor reports, and
 * still answers a register read afterwards within a bound on the CPU
 * time QEMU spends on it (the wall clock where /proc can't be read), so
 * that a loaded host can't fail it.
 *
 * - reent/: DMA aimed at device MMIO. CPSW RX (a frame from a socket
 *   netdev through main CPSW1, the UDMAP's packet RX and the ring
 *   accelerator) with the RX buffer, the free descriptor or the RX ring
 *   inside UDMAP, ring accelerator, UART or GIC registers (that path
 *   holds the CPSW's re-entrancy guard, not the UDMAP's, so those
 *   accesses are memory only and no register may change); a UDMAP block
 *   copy with its source or destination in device MMIO; SDHCI ADMA2 data
 *   aimed at MMIO.
 * - loop/: ADMA2 chains that loop without moving data (a LINK to itself,
 *   NOPs and a LINK back) with adma-unpaced on (S5): the chain must end
 *   with an ADMA error and QEMU keep answering.
 * - long/: an 8 MiB ADMA2 read (adma-unpaced) ends in the call its
 *   command write starts, so the next status read is answered at once.
 * - access/: 1, 2, 4 and 8-byte reads and writes, aligned and not, on
 *   each device's first registers.
 * - reset/: 100 system resets with a block copy's completion interrupt
 *   high: after each, every GIC input low and the UDMAP state at reset.
 *
 * The UDMAP and TISCI helpers follow tests/qtest/ti-k3-udmap-test.c (TI's
 * k3-udma and k3-udma-glue sequences); the SD bring-up follows
 * tests/qtest/am64-adma-pacing-test.c.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60
#define AOP                 (1U << 1)
#define ACK                 (1U << 1)

#define RM_IRQ_SET          0x1000
#define RM_RING_CFG         0x1110
#define TX_CH_CFG           0x1205
#define RX_CH_CFG           0x1215
#define FLOW_CFG            0x1230
#define PSIL_PAIR           0x1280

#define UDMAP_DEV           319
#define NAVSS_DEV           280
#define RINGACC_DEV         315
#define INTA_DEV            321
#define INTR_DEV            283

#define GCFG                0x31150000ULL
#define GCFG_REVISION       0x4e5a5a02
#define RCHANRT(c)          (0x34000000ULL + (c) * 0x1000)
#define TCHANRT(c)          (0x35000000ULL + (c) * 0x1000)
#define RT_CTL              0x000
#define RT_PEER_RT_EN       0x220
#define RT_PCNT             0x400
#define CTL_EN              (1U << 31)
#define CTL_ERROR           (1U << 0)
#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_OCC            0x18
#define FIFO_HEAD           0x000
#define FIFO_TAIL           0x200
#define INTA_VINT(v)        (0x33d00000ULL + (v) * 0x1000)
#define GIC_PATH            "/machine/soc/gic"
#define GICD                0x01800000ULL
#define UART0               0x02800000ULL
#define SDHCI1              0x04fb0000ULL
#define CPSW1               0x0c200000ULL
#define HOLE                0x7f00000000ULL     /* nothing mapped (inferred) */

#define RAM                 0x80000000ULL
#define RING0_MEM           (RAM + 0x100000)
#define CQ_MEM              (RAM + 0x101000)
#define DESC                (RAM + 0x102000)
#define SRC                 (RAM + 0x200000)
#define DST                 (RAM + 0x300000)
#define TX_VALID            0x4e1f
#define RX_VALID            0x5e1f
#define BCOPY               12
#define CQ                  878
#define SPI_RING_IRQ        (81 - 32)
#define NUM_SPI             (992 - 32)

/*
 * A register read of a live QEMU must answer within this.  The bound is on
 * the CPU time QEMU spends (its utime + stime from /proc), not the wall
 * clock: a QEMU looping in a model burns CPU, a QEMU on a loaded host only
 * waits for it (2026-11-29: loads of 20-100 from parallel builds and
 * suites).  Where /proc can't be read, the wall clock is used.
 */
#define ANSWER_US           (2 * G_USEC_PER_SEC)

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool tisci(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    return ldl_le_p(&resp.b[4]) & ACK;
}

static void drain_boot_msgs(QTestState *qts)
{
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
}

static QTestState *start(const char *args)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm %s", args);

    drain_boot_msgs(qts);
    return qts;
}

/* QEMU's CPU time (user + system, all threads) in us, or -1. */
static gint64 qemu_cpu_us(QTestState *qts)
{
    g_autofree char *path = g_strdup_printf("/proc/%d/stat",
                                            (int)qtest_pid(qts));
    g_autofree char *buf = NULL;
    unsigned long long ut, st;
    const char *p;

    if (!g_file_get_contents(path, &buf, NULL, NULL)) {
        return -1;
    }
    /* after "pid (comm) ": state ppid ... utime (14th) stime (15th) */
    p = strrchr(buf, ')');
    if (!p || sscanf(p + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u"
                     " %llu %llu", &ut, &st) != 2) {
        return -1;
    }
    return (gint64)((ut + st) * G_USEC_PER_SEC / sysconf(_SC_CLK_TCK));
}

/*
 * A time span of QEMU's: the CPU time it spent when /proc gives it (what
 * the bounds of this file are about: work done in QEMU), else wall clock.
 */
typedef struct Span {
    gint64 wall, cpu;
} Span;

static Span span_start(QTestState *qts)
{
    return (Span) { g_get_monotonic_time(), qemu_cpu_us(qts) };
}

/* the span's QEMU time in us (CPU if known, else wall); *wall the wall */
static gint64 span_us(QTestState *qts, Span s, gint64 *wall)
{
    gint64 cpu = s.cpu < 0 ? -1 : qemu_cpu_us(qts);
    gint64 w = g_get_monotonic_time() - s.wall;

    if (wall) {
        *wall = w;
    }
    return cpu < 0 ? w : cpu - s.cpu;
}

/*
 * QEMU answers: a UDMAP GCFG read costs QEMU less than ANSWER_US;
 * returns the wall time.
 */
static gint64 answers(QTestState *qts)
{
    Span s = span_start(qts);
    gint64 wall;

    g_assert_cmphex(qtest_readl(qts, GCFG), ==, GCFG_REVISION);
    g_assert_cmpint(span_us(qts, s, &wall), <, ANSWER_US);
    return wall;
}

static bool ring_cfg(QTestState *qts, uint32_t valid, uint16_t ring,
                     uint64_t base, uint32_t count, uint8_t mode)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], count);
    m.b[28] = mode;
    m.b[29] = 1;                        /* 8-byte elements */
    return tisci(qts, &m);
}

static bool tx_ch_cfg(QTestState *qts, uint32_t valid, uint16_t index,
                      uint8_t type, uint16_t fetch, uint16_t cq)
{
    Msg m = msg(TX_CH_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], index);
    m.b[20] = type;
    stw_le_p(&m.b[22], fetch);
    stw_le_p(&m.b[25], cq);
    m.b[33] = 3;
    return tisci(qts, &m);
}

static bool rx_ch_cfg(QTestState *qts, uint32_t valid, uint16_t index,
                      uint8_t type, uint16_t cq, uint16_t flow_start,
                      uint16_t flow_cnt)
{
    Msg m = msg(RX_CH_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[16], 4);
    stw_le_p(&m.b[18], cq);
    stw_le_p(&m.b[24], flow_start);
    stw_le_p(&m.b[26], flow_cnt);
    m.b[30] = type;
    m.b[33] = 3;
    return tisci(qts, &m);
}

static bool psil_pair(QTestState *qts, uint32_t src, uint32_t dst)
{
    Msg m = msg(PSIL_PAIR);

    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return tisci(qts, &m);
}

static bool irq_set(QTestState *qts, uint32_t valid, uint16_t src_id,
                    uint16_t src_index, uint16_t dst_id, uint16_t dst_irq,
                    uint16_t ia_id, uint16_t vint, uint16_t gevt)
{
    Msg m = msg(RM_IRQ_SET);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], src_index);
    stw_le_p(&m.b[16], dst_id);
    stw_le_p(&m.b[18], dst_irq);
    stw_le_p(&m.b[20], ia_id);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[27] = 0xff;
    return tisci(qts, &m);
}

static uint32_t occ(QTestState *qts, uint32_t ring)
{
    return qtest_readl(qts, RING_RT(ring) + RING_OCC) & 0x1fffff;
}

static bool wait_occ(QTestState *qts, uint32_t ring, uint32_t n, int ms)
{
    for (int i = 0; i < ms; i++) {
        if (occ(qts, ring) == n) {
            return true;
        }
        g_usleep(1000);
    }
    return occ(qts, ring) == n;
}

/* ---- block copy (ti-k3-udmap-test.c's /memcpy set-up) ---- */

static void bcopy_setup(QTestState *qts)
{
    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16, 1));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16, 1));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, 0, BCOPY, 4, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_true(psil_pair(qts, 0x1000, 0x9000));
    g_assert_true(irq_set(qts, 0x3, INTR_DEV, 56, INTR_DEV, 17, 0, 0, 0));
    g_assert_true(irq_set(qts, 0x3c, RINGACC_DEV, CQ, 0, 0, INTA_DEV, 56,
                          56));
    qtest_writeq(qts, INTA_VINT(56), 1);
}

/* One TR descriptor, type 15, one TR of len bytes from src to dst. */
static void bcopy_desc(QTestState *qts, uint64_t src, uint64_t dst,
                       uint16_t len)
{
    uint8_t z[64 * 3] = { 0 };
    uint64_t t = DESC + 64;

    qtest_memwrite(qts, DESC, z, sizeof(z));
    qtest_writel(qts, DESC, 3U << 30);
    qtest_writel(qts, DESC + 4, (2U << 24) | 0x3fff);
    qtest_writel(qts, DESC + 8, CQ);
    qtest_writel(qts, DESC + 128, 0xff);
    qtest_writel(qts, t, 15 | (0x94U << 24));
    qtest_writew(qts, t + 4, len);
    qtest_writew(qts, t + 6, 1);
    qtest_writeq(qts, t + 8, src);
    qtest_writel(qts, t + 16, len);
    qtest_writew(qts, t + 20, 1);
    qtest_writew(qts, t + 22, 1);
    qtest_writel(qts, t + 36, len);
    qtest_writeq(qts, t + 40, dst);
    qtest_writew(qts, t + 56, len);
    qtest_writew(qts, t + 58, 1);
    qtest_writew(qts, t + 60, 1);
    qtest_writew(qts, t + 62, 1);
}

typedef struct Target {
    const char *name;
    uint64_t addr;
} Target;

static const Target targets[] = {
    { "udmap-rchanrt", RCHANRT(0) },
    { "udmap-tchanrt", TCHANRT(0) },
    { "udmap-gcfg", GCFG },
    { "ringacc-fifo-tail", RING_FIFO(0) + FIFO_TAIL },
    { "ringacc-rt-cq", RING_RT(CQ) },
    { "uart0", UART0 },
    { "gicd", GICD },
    { "sdhci1", SDHCI1 },
    { "cpsw1", CPSW1 },
    { "secproxy", SP_TARGET(TISCI_TX) },
    { "hole", HOLE },
};

typedef struct BcopyCase {
    const Target *t;
    bool to_mmio;           /* destination in MMIO, else the source */
} BcopyCase;

static BcopyCase bcopy_cases[2 * ARRAY_SIZE(targets)];

static void test_bcopy_mmio(const void *opaque)
{
    const BcopyCase *c = opaque;
    QTestState *qts = start("");
    uint8_t ff[256];
    bool done;

    memset(ff, 0xff, sizeof(ff));
    qtest_memwrite(qts, SRC, ff, sizeof(ff));
    bcopy_setup(qts);
    bcopy_desc(qts, c->to_mmio ? SRC : c->t->addr,
               c->to_mmio ? c->t->addr : DST, 64);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
    done = wait_occ(qts, CQ, 1, 500);
    g_test_message("bcopy %s %s: completion %s, TR response 0x%02x, "
                   "tchan CTL 0x%08x, answer %" PRId64 " us",
                   c->to_mmio ? "to" : "from", c->t->name,
                   done ? "on CQ" : "none",
                   qtest_readl(qts, DESC + 128) & 0xff,
                   qtest_readl(qts, TCHANRT(0) + RT_CTL), answers(qts));
    qtest_writel(qts, TCHANRT(0) + RT_CTL, 0);
    answers(qts);

    /* The engine still copies RAM to RAM afterwards. */
    if (occ(qts, CQ)) {
        qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8);
    }
    if (occ(qts, CQ) == 0 && occ(qts, 0) == 0 &&
        !(qtest_readl(qts, RCHANRT(0) + RT_CTL) & ~CTL_EN)) {
        uint8_t got[64];

        qtest_memset(qts, DST, 0, 64);
        bcopy_desc(qts, SRC, DST, 64);
        qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
        qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
        qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
        g_assert_true(wait_occ(qts, CQ, 1, 500));
        qtest_memread(qts, DST, got, sizeof(got));
        g_assert_cmpint(memcmp(got, ff, sizeof(got)), ==, 0);
    } else {
        g_test_message("bcopy %s %s: channel state upset, no RAM copy "
                       "after it (CQ occ %u, ring 0 occ %u)",
                       c->to_mmio ? "to" : "from", c->t->name,
                       occ(qts, CQ), occ(qts, 0));
    }
    qtest_quit(qts);
}

/* A descriptor address that is itself device MMIO (the ring's RT). */
static void test_bcopy_desc_mmio(void)
{
    QTestState *qts = start("");

    bcopy_setup(qts);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, RING_RT(0));
    wait_occ(qts, CQ, 1, 200);
    g_test_message("descriptor at ring 0 RT: CQ occ %u, tchan CTL 0x%08x",
                   occ(qts, CQ), qtest_readl(qts, TCHANRT(0) + RT_CTL));
    answers(qts);
    qtest_quit(qts);
}

/* ---- CPSW RX into MMIO (S1) ---- */

#define PKT_TX_VALID        0x0e1f
#define PKT_RX_VALID        0x061e
#define PKT_FLOW_VALID      0x3fc2f
#define PKT                 2
#define PKT_RCHAN           4
#define PKT_FLOW            82
#define PKT_RX              881
#define PKT_FDQ             882
#define PKT_RX_MEM          (RAM + 0x102000)
#define PKT_FDQ_MEM         (RAM + 0x103000)
#define PKT_RXD             (RAM + 0x105000)
#define PKT_RXBUF           (RAM + 0x300000)
#define CPSW1_RX            0x4640
#define NU_CONTROL          0x20004
#define NU_STAT_PORT_EN     0x20014
#define P0_FLOW_ID_OFFSET   0x21008
#define P0_RX_MAXLEN        0x21024
#define P1_MAC_CONTROL      0x22330
#define ALE_CONTROL         0x3e008
#define STATS1_RXGOOD       0x3a200

static bool pkt_flow_cfg(QTestState *qts, uint16_t flow, uint16_t dest,
                         uint16_t fdq)
{
    Msg m = msg(FLOW_CFG);

    stl_le_p(&m.b[8], PKT_FLOW_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], flow);
    m.b[16] = 1;
    m.b[17] = 1;
    m.b[18] = 0;                        /* drop when starved */
    stw_le_p(&m.b[22], dest);
    m.b[29] = 4;
    for (int i = 0; i < 4; i++) {
        stw_le_p(&m.b[32 + 2 * i], fdq);
    }
    return tisci(qts, &m);
}

static void hdesc_free(QTestState *qts, uint64_t d, uint64_t buf,
                       uint32_t blen)
{
    uint8_t z[0x100] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, (1U << 30) | (1U << 29) | (4U << 22));
    qtest_writeq(qts, d + 24, buf);
    qtest_writel(qts, d + 32, blen);
    qtest_writel(qts, d + 36, blen);
    qtest_writeq(qts, d + 40, buf);
}

static void sock_send(int fd, size_t len, uint8_t fill)
{
    uint8_t b[4 + 1514];

    g_assert_cmpuint(len, <=, 1514);
    stl_be_p(b, len);
    memset(b + 4, fill, len);
    b[4 + 6] = 0x02;                    /* source MAC: local, unicast */
    g_assert_cmpint(send(fd, b, 4 + len, 0), ==, 4 + len);
}

typedef enum { AT_BUF, AT_DESC, AT_RING } RxWhere;

typedef struct RxCase {
    const char *name;
    RxWhere where;
    uint64_t addr;          /* 0: all in RAM (the baseline) */
} RxCase;

static const RxCase rx_cases[] = {
    { "baseline", AT_BUF, 0 },
    { "buf-udmap-rchanrt", AT_BUF, RCHANRT(PKT_RCHAN) },
    { "buf-udmap-rchanrt-peer", AT_BUF, RCHANRT(PKT_RCHAN) + 0x200 },
    { "buf-udmap-tchanrt", AT_BUF, TCHANRT(0) },
    { "buf-ringacc-fdq-fifo", AT_BUF, RING_FIFO(PKT_FDQ) + FIFO_TAIL },
    { "buf-ringacc-rx-rt", AT_BUF, RING_RT(PKT_RX) },
    { "buf-uart0", AT_BUF, UART0 },
    { "buf-gicd", AT_BUF, GICD },
    { "buf-cpsw1", AT_BUF, CPSW1 + 0x20000 },
    { "desc-ringacc-fdq-rt", AT_DESC, RING_RT(PKT_FDQ) },
    { "desc-udmap-rchanrt", AT_DESC, RCHANRT(PKT_RCHAN) },
    { "ring-udmap-rchanrt", AT_RING, RCHANRT(PKT_RCHAN) },
    { "ring-ringacc-fdq-rt", AT_RING, RING_RT(PKT_FDQ) },
};

static void test_cpsw_rx_mmio(const void *opaque)
{
    const RxCase *c = opaque;
    g_autofree char *args = NULL;
    QTestState *qts;
    uint32_t rx;
    int sv[2];
    bool got;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    args = g_strdup_printf("-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start(args);
    close(sv[1]);

    g_assert_true(ring_cfg(qts, 0x9f, PKT_RX, c->where == AT_RING ?
                           c->addr : PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg(qts, 0x9f, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ));
    g_assert_true(psil_pair(qts, CPSW1_RX, 0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);

    /* A free descriptor, its buffer or itself where the case says. */
    hdesc_free(qts, PKT_RXD, c->where == AT_BUF && c->addr ? c->addr :
               PKT_RXBUF, 2048);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8,
                 c->where == AT_DESC ? c->addr : PKT_RXD);

    /* CPSW1: host port on, flow base 82, ALE bypass, port 1 MAC on. */
    qtest_writel(qts, CPSW1 + P0_FLOW_ID_OFFSET, PKT_FLOW);
    qtest_writel(qts, CPSW1 + P0_RX_MAXLEN, 2024);
    qtest_writel(qts, CPSW1 + NU_CONTROL, (1U << 2) | (1U << 14));
    qtest_writel(qts, CPSW1 + NU_STAT_PORT_EN, 3);
    qtest_writel(qts, CPSW1 + ALE_CONTROL, (1U << 31) | (1U << 4));
    qtest_writel(qts, CPSW1 + P1_MAC_CONTROL, 0xa1);

    sock_send(sv[0], 60, 0xff);
    got = false;
    for (int i = 0; i < 1000 && !got; i++) {
        got = qtest_readl(qts, CPSW1 + STATS1_RXGOOD) > 0;
        g_usleep(1000);
    }
    rx = qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PCNT);
    g_test_message("cpsw rx %s: port 1 RXGOOD %u, rchan PCNT %u, CTL 0x%08x"
                   ", RX ring occ %u, FDQ occ %u, answer %" PRId64 " us",
                   c->name, qtest_readl(qts, CPSW1 + STATS1_RXGOOD), rx,
                   qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL),
                   occ(qts, PKT_RX), occ(qts, PKT_FDQ), answers(qts));
    if (!c->addr) {
        /* the set-up works: the frame, padded, with the FCS */
        g_assert_true(got);
        g_assert_cmpuint(rx, ==, 1);
        g_assert_true(wait_occ(qts, PKT_RX, 1, 500));
        g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM), ==, PKT_RXD);
        g_assert_cmphex(qtest_readl(qts, PKT_RXD) & 0x3fffff, ==, 64);
        g_assert_cmphex(qtest_readl(qts, PKT_RXBUF), ==, 0xffffffff);
    }
    /*
     * Descriptors, rings and RX buffers are reached memory only, so
     * a frame aimed at device registers is a bus error (ERROR in the
     * rchan's CTL at most) and rewrites no register: the rchan stays
     * enabled, its peer too, tchan 0 stays off.
     */
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL) &
                    ~CTL_ERROR, ==, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN),
                    ==, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0);
    /* A second frame: the CPSW and the UDMAP are still alive. */
    sock_send(sv[0], 60, 0xff);
    g_usleep(20 * 1000);
    answers(qts);
    qtest_quit(qts);
    close(sv[0]);
}

/* ---- SDHCI ADMA2 (main_sdhci1 with an SD card, adma-unpaced) ---- */

#define SDHC_ARGUMENT       0x08
#define SDHC_TRNMOD         0x0c
#define SDHC_CMDREG         0x0e
#define SDHC_RSPREG0        0x10
#define SDHC_HOSTCTL        0x28
#define SDHC_BLKSIZE        0x04
#define SDHC_CLKCON         0x2c
#define SDHC_SWRST          0x2f
#define SDHC_NORINTSTS      0x30
#define SDHC_ERRINTSTS      0x32
#define SDHC_NORINTSTSEN    0x34
#define SDHC_ERRINTSTSEN    0x36
#define SDHC_ADMAERR        0x54
#define SDHC_ADMASYSADDR    0x58
#define ADMA_VALID          0x01
#define ADMA_END            0x02
#define ADMA_TRAN           0x20
#define ADMA_LINK           0x30
#define ADMA_TABLE          (RAM + 0x400000)
#define ADMA_BUF            (RAM + 0x500000)
#define TRNS_READ_MULTI     (0x0001 | 0x0002 | 0x0010 | 0x0020)

static void sd_cmd(QTestState *qts, uint8_t cmd, uint32_t arg, uint16_t fl)
{
    qtest_writel(qts, SDHCI1 + SDHC_ARGUMENT, arg);
    qtest_writew(qts, SDHCI1 + SDHC_CMDREG, ((uint16_t)cmd << 8) | fl);
    g_assert_cmphex(qtest_readw(qts, SDHCI1 + SDHC_NORINTSTS) & 1, ==, 1);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTS, 0xffff);
}

static QTestState *sd_start_size(char **img, off_t size)
{
    GError *err = NULL;
    QTestState *qts;
    uint8_t ff[4096];
    int fd = g_file_open_tmp("j784s4-fid-sd-XXXXXX.raw", img, &err);

    g_assert_no_error(err);
    memset(ff, 0xff, sizeof(ff));
    g_assert_cmpint(write(fd, ff, sizeof(ff)), ==, sizeof(ff));
    g_assert_cmpint(ftruncate(fd, size), ==, 0);
    close(fd);
    {
        g_autofree char *a = g_strdup_printf(
            "-drive if=sd,index=1,format=raw,file=%s", *img);
        qts = start(a);
    }
    /* MMCSD1 PHY_CTRL_1 IOMUX_ENABLE 0: pads to the controller, as TI's
     * drivers do before the first command */
    qtest_writel(qts, 0x04fb8100ULL, 0);
    qtest_writeb(qts, SDHCI1 + SDHC_SWRST, 1);
    qtest_writew(qts, SDHCI1 + SDHC_CLKCON, 0x5);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTSEN, 0xffff);
    qtest_writew(qts, SDHCI1 + SDHC_ERRINTSTSEN, 0xffff);
    sd_cmd(qts, 0, 0, 0);
    sd_cmd(qts, 8, 0x1aa, 2);
    sd_cmd(qts, 55, 0, 2);
    sd_cmd(qts, 41, 0x40ff8000, 2);
    sd_cmd(qts, 2, 0, 1);
    sd_cmd(qts, 3, 0, 2);
    sd_cmd(qts, 7, qtest_readl(qts, SDHCI1 + SDHC_RSPREG0) & 0xffff0000, 3);
    sd_cmd(qts, 16, 512, 2);
    qtest_writeb(qts, SDHCI1 + SDHC_HOSTCTL, 0x10);    /* ADMA2 32-bit */
    return qts;
}

static QTestState *sd_start(char **img)
{
    return sd_start_size(img, 1024 * 1024);
}

static void sd_end(QTestState *qts, char *img)
{
    qtest_quit(qts);
    unlink(img);
    g_free(img);
}

/* CMD18 of nblk blocks over the table at ADMA_TABLE; wall time in us. */
/* a CMD18 of nblk sectors: QEMU's time from the command write to the status */
static gint64 adma_read(QTestState *qts, uint16_t nblk)
{
    Span t0;

    qtest_writel(qts, SDHCI1 + SDHC_ADMASYSADDR, (uint32_t)ADMA_TABLE);
    qtest_writel(qts, SDHCI1 + SDHC_ADMASYSADDR + 4, ADMA_TABLE >> 32);
    qtest_writel(qts, SDHCI1 + SDHC_BLKSIZE, 512 | ((uint32_t)nblk << 16));
    qtest_writew(qts, SDHCI1 + SDHC_TRNMOD, TRNS_READ_MULTI);
    qtest_writel(qts, SDHCI1 + SDHC_ARGUMENT, 0);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTS, 0xffff);
    t0 = span_start(qts);
    qtest_writew(qts, SDHCI1 + SDHC_CMDREG, (18 << 8) | (1 << 5) | 2);
    qtest_readw(qts, SDHCI1 + SDHC_NORINTSTS);
    return span_us(qts, t0, NULL);
}

static void adma_desc(QTestState *qts, int i, uint8_t attr, uint16_t len,
                      uint32_t addr)
{
    qtest_writel(qts, ADMA_TABLE + 8 * i, ((uint32_t)len << 16) | attr);
    qtest_writel(qts, ADMA_TABLE + 8 * i + 4, addr);
}

static void test_adma_mmio(const void *opaque)
{
    const Target *t = opaque;
    char *img;
    QTestState *qts = sd_start(&img);
    gint64 dt;

    adma_desc(qts, 0, ADMA_VALID | ADMA_TRAN | ADMA_END, 512, t->addr);
    dt = adma_read(qts, 1);
    for (int i = 0; i < 10; i++) {
        qtest_clock_step(qts, 1000 * 1000);
    }
    g_test_message("adma to %s: %" PRId64 " us, NORINTSTS 0x%04x, ERRINTSTS"
                   " 0x%04x, ADMAERR 0x%02x, answer %" PRId64 " us", t->name,
                   dt, qtest_readw(qts, SDHCI1 + SDHC_NORINTSTS),
                   qtest_readw(qts, SDHCI1 + SDHC_ERRINTSTS),
                   qtest_readb(qts, SDHCI1 + SDHC_ADMAERR), answers(qts));
    sd_end(qts, img);
}

/*
 * ADMA2 chains that move no data, with adma-unpaced on. Measured on
 * 4cf381ebe1: a LINK
 * to itself held QEMU at 100 % CPU for over 4 minutes in the first
 * clock_step (2^20 descriptors per 100 ns tick), killed. The model now
 * ends such a chain with an ADMA error in ST_FDS (ERRINTSTS ADMAERR,
 * NORINTSTS ERR) and handles a bounded number of descriptors per call.
 */
typedef struct AdmaLoop {
    const char *name;
    int ndesc;      /* descriptors 0..ndesc-2 NOP, ndesc-1 LINK to 0 */
} AdmaLoop;

static const AdmaLoop adma_loops[] = {
    { "adma-self-link", 1 },
    { "adma-nop-link", 2 },
    { "adma-nop-chain", 64 },
};

static void test_adma_loop(const void *opaque)
{
    const AdmaLoop *l = opaque;
    char *img;
    QTestState *qts;
    gint64 dt, worst = 0;
    uint16_t nis, eis;
    uint8_t aes;

    qts = sd_start(&img);
    for (int i = 0; i < l->ndesc - 1; i++) {
        adma_desc(qts, i, ADMA_VALID, 0, 0);          /* NOP */
    }
    adma_desc(qts, l->ndesc - 1, ADMA_VALID | ADMA_LINK, 0,
              (uint32_t)ADMA_TABLE);
    dt = adma_read(qts, 1);
    for (int i = 0; i < 20; i++) {
        Span t0 = span_start(qts);
        gint64 d;

        qtest_clock_step(qts, 100 * 1000);
        qtest_readl(qts, UART0 + 0x14);
        d = span_us(qts, t0, NULL);
        worst = MAX(worst, d);
    }
    nis = qtest_readw(qts, SDHCI1 + SDHC_NORINTSTS);
    eis = qtest_readw(qts, SDHCI1 + SDHC_ERRINTSTS);
    aes = qtest_readb(qts, SDHCI1 + SDHC_ADMAERR);
    g_test_message("%s (adma-unpaced): kick %" PRId64 " us, worst "
                   "clock_step+read %" PRId64 " us, NORINTSTS 0x%04x, "
                   "ERRINTSTS 0x%04x, ADMAERR 0x%02x", l->name, dt, worst,
                   nis, eis, aes);
    g_assert_cmpint(dt, <, ANSWER_US);
    g_assert_cmpint(worst, <, ANSWER_US);
    g_assert_cmphex(nis & 0x8000, ==, 0x8000);        /* ERR */
    g_assert_cmphex(eis & 0x0200, ==, 0x0200);        /* ADMAERR */
    g_assert_cmphex(aes & 0x3, ==, 0x1);              /* ST_FDS */
    g_assert_cmphex(nis & 0x0002, ==, 0);             /* no TRSCMP */
    answers(qts);
    sd_end(qts, img);
}

/* ---- access sizes ---- */

static const Target regions[] = {
    { "uart0", UART0 },
    { "main-gpio0", 0x00600000ULL },
    { "mcan0", 0x02701000ULL },
    { "mcan0-ss", 0x02700000ULL },
    { "i2c0", 0x02000000ULL },
    { "mcspi0", 0x02100000ULL },
    { "ospi0", 0x47040000ULL },
    { "udmap-gcfg", GCFG },
    { "udmap-rchanrt", RCHANRT(1) },
    { "udmap-tchanrt", TCHANRT(1) },
    { "ringacc-rt", RING_RT(1) },
    { "ringacc-fifo", RING_FIFO(1) },
    { "cpsw1", CPSW1 },
    { "secproxy-target", SP_TARGET(20) },
    { "secproxy-rt", SP_RT(20) },
    { "mailbox0", 0x31f80000ULL },
    { "inta-vint", INTA_VINT(1) },
    { "gicd", GICD + 0x400 },
    { "r5-vim", 0x0ff80000ULL },
};

static void test_access_sizes(const void *opaque)
{
    const Target *t = opaque;
    QTestState *qts = start("");
    static const uint64_t offs[] = { 0, 1, 2, 3, 4, 6, 0x10, 0x3c };

    for (int i = 0; i < ARRAY_SIZE(offs); i++) {
        uint64_t a = t->addr + offs[i];

        qtest_readb(qts, a);
        qtest_readw(qts, a);
        qtest_readl(qts, a);
        qtest_readq(qts, a);
        qtest_writeb(qts, a, 0);
        qtest_writew(qts, a, 0);
        qtest_writel(qts, a, 0);
        qtest_writeq(qts, a, 0);
    }
    g_test_message("%s: 1/2/4/8-byte reads and writes at 8 offsets, answer "
                   "%" PRId64 " us", t->name, answers(qts));
    qtest_quit(qts);
}

/*
 * A 64-bit store to a ring FIFO (valid 8, impl 4): one element pushed,
 * its two halves in order; a 32-bit store to the last word pushes too.
 */
static void test_access_ring64(void)
{
    QTestState *qts = start("");

    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16, 1));
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, 0x123456789aULL);
    g_assert_cmpuint(occ(qts, 0), ==, 1);
    g_assert_cmphex(qtest_readq(qts, RING0_MEM), ==, 0x123456789aULL);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(0) + FIFO_HEAD + 0x1f8), ==,
                    0x123456789aULL);
    g_assert_cmpuint(occ(qts, 0), ==, 0);
    answers(qts);
    qtest_quit(qts);
}

/* ---- reset loop ---- */

static void test_reset_loop(void)
{
    QTestState *qts = start("");
    const int n = g_test_slow() ? 100 : 20;

    qtest_irq_intercept_in(qts, GIC_PATH);
    for (int k = 0; k < n; k++) {
        QDict *r;

        /* A completed copy left on the CQ: its interrupt is high. */
        bcopy_setup(qts);
        bcopy_desc(qts, SRC, DST, 64);
        qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
        qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
        qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
        g_assert_true(wait_occ(qts, CQ, 1, 500));
        g_assert_true(qtest_get_irq(qts, SPI_RING_IRQ));
        /* and a second one in the TX ring, the channel left enabled */
        qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);

        r = qtest_qmp(qts, "{'execute': 'system_reset'}");
        g_assert_true(qdict_haskey(r, "return"));
        qobject_unref(r);
        qtest_qmp_eventwait(qts, "RESET");
        drain_boot_msgs(qts);

        for (int i = 0; i < NUM_SPI; i++) {
            if (qtest_get_irq(qts, i)) {
                g_test_message("reset %d: GIC SPI %d (INTID %d) still high",
                               k, i, i + 32);
            }
            g_assert_false(qtest_get_irq(qts, i));
        }
        g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0);
        g_assert_cmphex(qtest_readl(qts, RCHANRT(0) + RT_CTL), ==, 0);
        g_assert_cmpuint(occ(qts, CQ), ==, 0);
        g_assert_cmpuint(occ(qts, 0), ==, 0);
        answers(qts);
    }
    g_test_message("%d resets, every GIC input low after each", n);
    qtest_quit(qts);
}

/*
 * long/: an 8 MiB block-counted read (16384 sectors, 128 descriptors of
 * 64 KiB) with adma-unpaced ends in the call its command write starts,
 * so the first status read after that write is answered at once, with
 * Transfer Complete.  With a 4 MiB budget the rest ran from the transfer
 * timer in the main loop before the read was answered (here about 1.3 s;
 * under TCG the vCPU waits for the BQL the same way), and TI's U-Boot,
 * which allows Command Complete 1 s from the write, timed out on its
 * 13 MiB CMD18 of /boot/Image and left the card in sendingdata.
 */
static void test_adma_long_read(void)
{
    const unsigned ndesc = 128;
    char *img;
    QTestState *qts = sd_start_size(&img, 16 * 1024 * 1024);
    Span t0;
    gint64 dt, wall;
    uint16_t nis;

    for (unsigned i = 0; i < ndesc; i++) {
        adma_desc(qts, i, ADMA_VALID | ADMA_TRAN |
                  (i == ndesc - 1 ? ADMA_END : 0), 0,       /* 64 KiB */
                  (uint32_t)(ADMA_BUF + i * 65536ULL));
    }
    qtest_writel(qts, SDHCI1 + SDHC_ADMASYSADDR, (uint32_t)ADMA_TABLE);
    qtest_writel(qts, SDHCI1 + SDHC_ADMASYSADDR + 4, ADMA_TABLE >> 32);
    qtest_writel(qts, SDHCI1 + SDHC_BLKSIZE, 512 | ((ndesc * 128) << 16));
    qtest_writew(qts, SDHCI1 + SDHC_TRNMOD, TRNS_READ_MULTI);
    qtest_writel(qts, SDHCI1 + SDHC_ARGUMENT, 0);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTS, 0xffff);
    qtest_writew(qts, SDHCI1 + SDHC_CMDREG, (18 << 8) | (1 << 5) | 2);
    t0 = span_start(qts);
    nis = qtest_readw(qts, SDHCI1 + SDHC_NORINTSTS);
    dt = span_us(qts, t0, &wall);
    g_test_message("8 MiB read: status read %" PRId64 " us after the "
                   "command write (QEMU's time; wall %" PRId64 " us), "
                   "NORINTSTS 0x%04x", dt, wall, nis);
    /*
     * QEMU's CPU time, not the wall clock: the fault this catches is QEMU
     * moving the rest of the data from its main loop between the write
     * and the read.  That is 0 us (10 ms ticks) when the read ends in the
     * write's call; with the fid tip's 4 MiB budget the other 4 MiB took
     * 560 ms of QEMU's time (1.4 s of wall time on 2026-11-28), so the
     * bound is 100 ms, well under U-Boot's 1 s and that 560 ms.
     */
    g_assert_cmpint(dt, <, G_USEC_PER_SEC / 10);
    g_assert_cmphex(nis & 0x8003, ==, 0x0003);  /* CMD, XFER, no ERR */
    g_assert_cmphex(qtest_readw(qts, SDHCI1 + 0x06), ==, 0);   /* BLKCNT */
    g_assert_cmphex(qtest_readl(qts, ADMA_BUF), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, ADMA_BUF + 4096), ==, 0);
    sd_end(qts, img);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    for (int i = 0; i < ARRAY_SIZE(targets); i++) {
        g_autofree char *to = NULL, *from = NULL, *adma = NULL;

        bcopy_cases[2 * i] = (BcopyCase) { &targets[i], true };
        bcopy_cases[2 * i + 1] = (BcopyCase) { &targets[i], false };
        to = g_strdup_printf("/j784s4-fidelity/reent/bcopy-to/%s",
                             targets[i].name);
        from = g_strdup_printf("/j784s4-fidelity/reent/bcopy-from/%s",
                               targets[i].name);
        adma = g_strdup_printf("/j784s4-fidelity/reent/adma-to/%s",
                               targets[i].name);
        qtest_add_data_func(to, &bcopy_cases[2 * i], test_bcopy_mmio);
        qtest_add_data_func(from, &bcopy_cases[2 * i + 1], test_bcopy_mmio);
        qtest_add_data_func(adma, &targets[i], test_adma_mmio);
    }
    qtest_add_func("/j784s4-fidelity/reent/bcopy-desc-mmio",
                   test_bcopy_desc_mmio);
#ifdef CONFIG_SLIRP
    for (int i = 0; i < ARRAY_SIZE(rx_cases); i++) {
        g_autofree char *p = g_strdup_printf(
            "/j784s4-fidelity/reent/cpsw-rx/%s", rx_cases[i].name);

        qtest_add_data_func(p, &rx_cases[i], test_cpsw_rx_mmio);
    }
#endif
    for (size_t i = 0; i < G_N_ELEMENTS(adma_loops); i++) {
        g_autofree char *p = g_strdup_printf("/j784s4-fidelity/loop/%s",
                                             adma_loops[i].name);
        qtest_add_data_func(p, &adma_loops[i], test_adma_loop);
    }
    for (int i = 0; i < ARRAY_SIZE(regions); i++) {
        g_autofree char *p = g_strdup_printf("/j784s4-fidelity/access/%s",
                                             regions[i].name);

        qtest_add_data_func(p, &regions[i], test_access_sizes);
    }
    qtest_add_func("/j784s4-fidelity/access/ring-fifo-64bit",
                   test_access_ring64);
    qtest_add_func("/j784s4-fidelity/reset/loop", test_reset_loop);
    qtest_add_func("/j784s4-fidelity/long/adma-read", test_adma_long_read);
    return g_test_run();
}
