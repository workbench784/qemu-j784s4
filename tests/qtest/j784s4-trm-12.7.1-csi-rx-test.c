/*
 * Behaviour cases of TRM 12.7.1 (CSI_RX_IF) that the area's tests leave
 * open (TRM 12.7.1).
 *
 * Rows 12.7.1-2, -7, -8, -21, -23, -35, -36, -40 and -57 (each case says
 * which).  Row 12.7.1-7
 * (TRM 12.7.1.3.1): the 32 shim register sets DMACNTX_j map a
 * virtual channel and data type to their own PSI-L thread 0x4940 + 0x20 n
 * + j (TI Linux k3-psil-j784s4.c).  /j784s4-csi2/frame shows context 0
 * only; here context 5 of CSI_RX_IF2 (thread 0x4985) is the only one whose
 * frames reach the rchan, and only when its VC and DT are the lines'.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "qobject/qdict.h"

#define CSI(n)          (0x04500000ULL + (n) * 0x10000)
#define SH_CNTL         0x10
#define SH_DMACNTX(j)   (0x20 + 0x20 * (j))
#define CORE_INFO_IRQS  0x4020
#define CORE_LANE_CTRL  0x4040
#define CORE_S0_CTRL    0x4100
#define CORE_DEV_CFG    0x4000
#define CORE_ERROR_IRQS 0x4028
#define CORE_DPHY_ERR   0x404c
#define CORE_INT_DEBUG  0x4060
#define CORE_S_CTRL(n)  (0x4100 + 0x100 * (n))
#define CORE_S_STATUS(n) (0x4104 + 0x100 * (n))
#define CORE_S_DATA(n)  (0x4108 + 0x100 * (n))
#define CORE_S_CFG(n)   (0x410c + 0x100 * (n))
#define CORE_S_MON(n)   (0x4110 + 0x100 * (n))
#define CORE_S_MONFR(n) (0x4114 + 0x100 * (n))
#define CORE_S_FCC(n)   (0x4124 + 0x100 * (n))
#define FRAME_NS        (1000 * 1000 * 1000 / 30)   /* the model's 30 fps */
#define DPHY(n)         (0x04580000ULL + (n) * 0x10000)
#define DPHY_CMN_TBIT2  0x20
#define DPHY_WRAP_LANE  0x1000

#define BC_RCHAN        0x35880000ULL
#define BC_RCHANRT      0x35d00000ULL
#define BC_RINGRT       0x35e00000ULL
#define DDR             0x80000000ULL

#define SP_TARGET(t)    (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)        (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX        11
#define TISCI_TX        13
#define MSG_BYTES       60

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = 12;                    /* A72_2, Linux's host */
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], 1U << 1);     /* ACK requested */
    return m;
}

static bool xfer(QTestState *q, const Msg *req, Msg *resp)
{
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(q, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(q, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp->b[4 * i],
                 qtest_readl(q, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp->b[0]), ==, lduw_le_p(&req->b[0]));
    return ldl_le_p(&resp->b[4]) & (1U << 1);
}

static bool ring_cfg(QTestState *q, uint16_t ring, uint64_t base,
                     uint32_t count, uint8_t mode, uint8_t size)
{
    Msg m = msg(0x1110), r;

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], 281);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], (uint32_t)base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], count);
    m.b[28] = mode;
    m.b[29] = size;
    return xfer(q, &m, &r);
}

static bool psil(QTestState *q, bool pair, uint32_t src, uint32_t dst)
{
    Msg m = msg(pair ? 0x1280 : 0x1281), r;

    stl_le_p(&m.b[8], 280);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return xfer(q, &m, &r);
}

/*
 * DPHY_RX@n started as TI Linux cdns-dphy-rx.c does (TRM 12.7.2.3.1.2:
 * CMN_DIG_TBIT2 O_CMN_SSM_EN, O_CMN_RX_MODE_EN, band; then the common out
 * of reset, LANE_RSTB_CMN): CSI_RX_IF@n receives over the PPI only from a
 * ready PHY (TRM 12.7.2.1.3.1).  Then the link: the clock lane and data
 * lane 0 enabled and out of reset in DPHY_LANE_CONTROL.
 */
static void phy_link_up(QTestState *q, int n)
{
    uint64_t phy = 0x04580000ULL + n * 0x10000;

    qtest_writel(q, phy + 0x20, BIT(0) | BIT(10) | (0x14 << 1));
    qtest_writel(q, phy + 0x1000, BIT(23));
    g_assert_cmphex(qtest_readl(q, phy + 0x1000) & BIT(30), ==, BIT(30));
    qtest_writel(q, CSI(n) + CORE_LANE_CTRL,
                 BIT(16) | BIT(4) | BIT(12) | BIT(0));
}

/* DMACNTX_j values that must not send on thread 0x4985 */
static const struct {
    int j;
    uint32_t cntx;
} no_route[] = {
    { 0, BIT(31) | 0x1e },                  /* context 0: thread 0x4980 */
    { 5, 0x1e },                            /* context 5 off */
    { 5, BIT(31) | 0x2a },                  /* context 5 DT RAW8 */
    { 5, BIT(31) | (3 << 6) | 0x1e },       /* context 5 VC 3 */
};

static void test_context_thread(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, buf = DDR + 0x10000;
    uint64_t b = CSI(2);

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    /* rchan 0: paired as /j784s4-csi2/frame does, then named thread 0x4985 */
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 8, 0, 1));
    qtest_writel(q, BC_RCHAN + 0x68, 0x4985);           /* RCHAN_THREAD */
    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 0x68), ==, 0x4985);

    qtest_writel(q, d, 3U << 30);                       /* TR desc, 1 TR */
    qtest_writel(q, d + 4, 1U << 24);                   /* 32-byte records */
    qtest_writel(q, d + 0x20, 1);                       /* type 1 */
    qtest_writew(q, d + 0x24, 64);                      /* icnt0 */
    qtest_writew(q, d + 0x26, 4);                       /* icnt1 */
    qtest_writeq(q, d + 0x28, buf);
    qtest_writel(q, d + 0x30, 128);                     /* dim1 */
    qtest_writel(q, d + 0x40, 0xffffffff);              /* TR response */
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);                      /* FDB: one desc */
    qtest_writel(q, rt + 0x220, 1U << 31);              /* 0x4985 PEER_RT_EN */
    g_assert_cmphex(qtest_readl(q, rt + 0x220), ==, 1U << 31);
    qtest_writel(q, rt, 1U << 31);                      /* CTL EN */

    /*
     * DPHY_RX2 started as TI Linux cdns-dphy-rx.c does (TRM 12.7.2.3.1.2:
     * CMN_DIG_TBIT2 O_CMN_SSM_EN, O_CMN_RX_MODE_EN, band; then the common
     * out of reset, LANE_RSTB_CMN): CSI_RX_IF2 receives over the PPI only
     * from a ready PHY (TRM 12.7.2.1.3.1)
     */
    qtest_writel(q, DPHY(2) + DPHY_CMN_TBIT2, BIT(0) | BIT(10) | (0x14 << 1));
    qtest_writel(q, DPHY(2) + DPHY_WRAP_LANE, BIT(23));
    g_assert_cmphex(qtest_readl(q, DPHY(2) + DPHY_WRAP_LANE) & BIT(30), ==,
                    BIT(30));                           /* CMN_READY */
    /* link: clock lane and data lane 0; stream 0 runs; pixel i/f on */
    qtest_writel(q, b + CORE_LANE_CTRL, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, b + CORE_S0_CTRL, 1);
    qtest_writel(q, b + SH_CNTL, 1);

    /*
     * The lines are VC 0, DT 1Eh.  Context 0 takes them but its thread
     * 0x4980 has no rchan now; context 5 off, or wanting another DT or
     * VC, sends nothing on 0x4985.  The packets still arrive.
     */
    for (size_t k = 0; k < ARRAY_SIZE(no_route); k++) {
        for (int j = 0; j < 32; j++) {
            qtest_writel(q, b + SH_DMACNTX(j), 0);
        }
        qtest_writel(q, b + SH_DMACNTX(no_route[k].j), no_route[k].cntx);
        qtest_writel(q, b + CORE_INFO_IRQS, 0x7fff);
        qtest_clock_step(q, 40 * 1000 * 1000);
        g_assert_cmphex(qtest_readl(q, b + CORE_INFO_IRQS) & 1, ==, 1);
        g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */
        g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* FOCC */
        g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);     /* PCNT */
    }

    /* context 5 VC 0 DT 1Eh (context 0 too): the frame comes on 0x4985 */
    qtest_writel(q, b + SH_DMACNTX(0), BIT(31) | 0x1e);
    qtest_writel(q, b + SH_DMACNTX(5), BIT(31) | 0x1e);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);          /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);        /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);         /* PCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 256);       /* BCNT */
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);           /* TR ok */
    qtest_quit(q);
}

/*
 * Row 12.7.1-21 (TRM 12.7.1.3.8.2): at power up software reads the
 * configuration to learn how many streams there are and how their pixel
 * interfaces are built.  Sheet 74 puts that in DEVICE_CONFIG (reset
 * 8421064Ch, read-only): NUM_STREAMS 4, per stream MONITOR_PRESENT 1,
 * NUM_PIXELS 0 and FIFO_MODE 0; STREAMn_CFG of the four streams resets to
 * 0 (INTERFACE_MODE pixel, one pixel a clock).
 * HW-VERIFY(csi): the stream count and per-stream pixel interface build
 * are read from DEVICE_CONFIG, STREAMn_CFG holding only R/W settings that
 * reset to 0; TI: TRM 12.7.1.3.8.2 says to read STREAMn_CFG for them,
 * sheet 74 STREAMn_CFG has no read-only field and DEVICE_CONFIG has
 * NUM_STREAMS and STREAMn_NUM_PIXELS/FIFO_MODE; check: on an EVM after
 * power up read 0x04504000 (8421064Ch) and 0x0450410C/20C/30C/40C (0).
 */
static void test_power_up_config(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int i = 0; i < 3; i++) {
        uint64_t b = CSI(i);
        uint32_t dc = qtest_readl(q, b + CORE_DEV_CFG);

        g_assert_cmphex(dc, ==, 0x8421064c);
        g_assert_cmpuint((dc >> 4) & 7, ==, 4);            /* NUM_STREAMS */
        for (int n = 0; n < 4; n++) {
            uint32_t f = dc >> (12 + 5 * n);

            g_assert_cmphex(f & 0x1f, ==, 0x10);    /* MON 1, NP 0, FIFO 0 */
            g_assert_cmphex(qtest_readl(q, b + CORE_S_CFG(n)), ==, 0);
        }
        qtest_writel(q, b + CORE_DEV_CFG, 0);               /* read-only */
        g_assert_cmphex(qtest_readl(q, b + CORE_DEV_CFG), ==, 0x8421064c);
        /* INTERFACE_MODE and NUM_PIXELS are the software's to set */
        qtest_writel(q, b + CORE_S_CFG(1), 0x21);
        g_assert_cmphex(qtest_readl(q, b + CORE_S_CFG(1)), ==, 0x21);
    }
    qtest_quit(q);
}

/*
 * Row 12.7.1-36 (TRM 12.7.1.3.8.10): FRAME_COUNTER (STREAMn_FCC_CTRL
 * [31:16], with the stream's frame monitor on) is the frame number of the
 * protocol's Frame Start packet, not a count of the frames the stream
 * took.  Stream 0 takes frames 1-3; while it is stopped stream 1 runs and
 * frames 4 and 5 go by; restarted, stream 0's next frame reads 6 (an
 * internal count would read 4), the same number MONITOR_FRAME [15:0] and
 * the protocol's last packet (INTEGRATION_DEBUG [15:0]) show.  On this
 * happy path the stream raises no error: ERROR_IRQS and the D-PHY error
 * status stay 0 while INFO_IRQS flags the short and long packets.
 */
static void test_frame_counter_fs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t b = CSI(0);

    phy_link_up(q, 0);                                  /* DPHY_RX0, link */
    qtest_writel(q, b + CORE_S_MON(0), BIT(15));        /* FRAME_MON_EN VC 0 */
    qtest_writel(q, b + CORE_INFO_IRQS, 0x7fff);
    qtest_writel(q, b + CORE_S_CTRL(0), 1);             /* START */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_STATUS(0)) >> 31, ==, 1);
    qtest_clock_step(q, 40 * 1000 * 1000 + 2 * FRAME_NS);   /* frames 1-3 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_FCC(0)) >> 16, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + CORE_S_MONFR(0)) & 0xffff, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + CORE_INT_DEBUG) & 0xffff, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + CORE_INFO_IRQS) & 3, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + CORE_ERROR_IRQS), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + CORE_DPHY_ERR), ==, 0);

    qtest_writel(q, b + CORE_S_CTRL(1), 1);             /* stream 1 START */
    qtest_writel(q, b + CORE_S_CTRL(0), 2);             /* stream 0 STOP */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_STATUS(0)) >> 31, ==, 0);
    qtest_clock_step(q, 2 * FRAME_NS);                  /* frames 4, 5 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_FCC(0)) >> 16, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + CORE_INT_DEBUG) & 0xffff, ==, 5);

    qtest_writel(q, b + CORE_S_CTRL(0), 1);             /* stream 0 again */
    qtest_clock_step(q, FRAME_NS);                      /* frame 6 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_FCC(0)) >> 16, ==, 6);
    g_assert_cmphex(qtest_readl(q, b + CORE_S_MONFR(0)) & 0xffff, ==, 6);
    g_assert_cmphex(qtest_readl(q, b + CORE_INT_DEBUG) & 0xffff, ==, 6);
    g_assert_cmphex(qtest_readl(q, b + CORE_ERROR_IRQS), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + CORE_DPHY_ERR), ==, 0);
    qtest_quit(q);
}

/* qom-set of CSI_RX_IF@n's property "source"; true if it was taken */
static bool set_source(QTestState *q, int n, const char *src)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/csi-rx-if%d", n);
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': 'source', "
                         "'value': %s } }", path, src);
    bool ok = !qdict_haskey(r, "error");

    qobject_unref(r);
    return ok;
}

/*
 * rchan 0 paired to CSI_RX_IF2 context 5's thread 0x4985 with one TR
 * descriptor of 256 bytes on its free ring, as /context-thread sets it up.
 */
static void rx_ready(QTestState *q)
{
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, buf = DDR + 0x10000;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 8, 0, 1));
    qtest_writel(q, BC_RCHAN + 0x68, 0x4985);           /* RCHAN_THREAD */
    qtest_writel(q, d, 3U << 30);                       /* TR desc, 1 TR */
    qtest_writel(q, d + 4, 1U << 24);                   /* 32-byte records */
    qtest_writel(q, d + 0x20, 1);                       /* type 1 */
    qtest_writew(q, d + 0x24, 64);                      /* icnt0 */
    qtest_writew(q, d + 0x26, 4);                       /* icnt1 */
    qtest_writeq(q, d + 0x28, buf);
    qtest_writel(q, d + 0x30, 128);                     /* dim1 */
    qtest_writel(q, d + 0x40, 0xffffffff);              /* TR response */
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);                      /* FDB: one desc */
    qtest_writel(q, rt + 0x220, 1U << 31);              /* 0x4985 PEER_RT_EN */
    qtest_writel(q, rt, 1U << 31);                      /* CTL EN */
}

/*
 * The model's sensor (property source, docs/j784s4/blocks/camera/model.md)
 * sends a frame
 * on each of its VCs every 1/30 s, with lines of each of its channels'
 * data types.  SRC: six channels on VCs 0-3 in YUV422 8/10-bit, RAW8,
 * RAW10, RAW12 and RGB888, two of them sharing VC 0 and two VC 3.
 */
#define SRC     "0:1e,1:2a,2:2b,3:2c,3:24,0:1f"
#define VCSEL(vc)       BIT(16 + (vc))
#define DT0(dt)         (BIT(7) | (dt))
#define DT1(dt)         (BIT(15) | ((dt) << 8))

typedef struct VcDtCase {
    const char *name;
    const char *src;
    uint32_t data_cfg[2];       /* STREAM0/1_DATA_CFG; stream 1 runs if set */
    uint32_t vc, dt;            /* context 5's VIRTCH_CFG and DATTYP_CFG */
    bool rx;                    /* a frame reaches thread 0x4985 */
} VcDtCase;

/*
 * Rows 12.7.1-23 (TRM 12.7.1.3.8.3: with the minimal sequence "all
 * virtual channels and all data types" come out), 12.7.1-57 (12.7.1.3.8.13
 * steps 4-5: the stream passes the data its DATA_CFG selects: VC_SELECT
 * bits, ENABLE_DT0/DATATYPE_SELECT0, ENABLE_DT1/DATATYPE_SELECT1) and
 * 12.7.1-2 (12.7.1.1.1: up to 16 virtual channels).  Context 5 of
 * CSI_RX_IF2 extracts one VC and DT (12.7.1.3.1); its thread gets a frame
 * only when a running stream passes that channel.
 */
static const VcDtCase vc_dt_cases[] = {
    /* reset DATA_CFG 0: every channel comes out (row 23) */
    { "all-vc0-yuv422-8",  SRC, { 0 }, 0, 0x1e, true },
    { "all-vc1-raw8",      SRC, { 0 }, 1, 0x2a, true },
    { "all-vc2-raw10",     SRC, { 0 }, 2, 0x2b, true },
    { "all-vc3-raw12",     SRC, { 0 }, 3, 0x2c, true },
    { "all-vc3-rgb888",    SRC, { 0 }, 3, 0x24, true },
    { "all-vc0-yuv422-10", SRC, { 0 }, 0, 0x1f, true },
    { "all-not-sent",      SRC, { 0 }, 1, 0x1e, false },   /* no VC1 YUV */
    /* VC_SELECT (row 57) */
    { "vcsel-in",          SRC, { VCSEL(2) }, 2, 0x2b, true },
    { "vcsel-out",         SRC, { VCSEL(2) }, 1, 0x2a, false },
    { "vcsel-two",         SRC, { VCSEL(1) | VCSEL(3) }, 3, 0x24, true },
    { "vcsel-two-out",     SRC, { VCSEL(1) | VCSEL(3) }, 0, 0x1e, false },
    /* ENABLE_DT0 / ENABLE_DT1 (row 57) */
    { "dt0-in",            SRC, { DT0(0x2b) }, 2, 0x2b, true },
    { "dt0-out",           SRC, { DT0(0x2b) }, 1, 0x2a, false },
    { "dt1-in",            SRC, { DT1(0x24) }, 3, 0x24, true },
    { "dt1-out-same-vc",   SRC, { DT1(0x24) }, 3, 0x2c, false },
    { "dt0-dt1-dt0",       SRC, { DT0(0x2a) | DT1(0x2c) }, 1, 0x2a, true },
    { "dt0-dt1-dt1",       SRC, { DT0(0x2a) | DT1(0x2c) }, 3, 0x2c, true },
    { "dt0-dt1-out",       SRC, { DT0(0x2a) | DT1(0x2c) }, 0, 0x1e, false },
    { "dt-select-not-enabled", SRC, { 0x2b }, 1, 0x2a, true },
    /* VC and DT together */
    { "vc-dt-in",          SRC, { VCSEL(3) | DT0(0x2c) }, 3, 0x2c, true },
    { "vc-dt-other-dt",    SRC, { VCSEL(3) | DT0(0x2c) }, 3, 0x24, false },
    { "vc-dt-other-vc",    SRC, { VCSEL(3) | DT0(0x2c) }, 2, 0x2b, false },
    /* a channel stream 0 drops, stream 1 passes: any stream feeds the shim */
    { "second-stream",     SRC, { VCSEL(2), VCSEL(1) | DT0(0x2a) }, 1, 0x2a,
      true },
    /* VC 15, the last of 16 (row 2) */
    { "vc15",              "15:2a", { VCSEL(15) }, 15, 0x2a, true },
    { "vc15-vcsel-out",    "15:2a", { VCSEL(14) }, 15, 0x2a, false },
};

static void test_vc_dt(const void *data)
{
    const VcDtCase *c = data;
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t b = CSI(2), rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;

    rx_ready(q);
    g_assert_true(set_source(q, 2, c->src));
    qtest_writel(q, b + SH_DMACNTX(5), BIT(31) | (c->vc << 6) | c->dt);
    qtest_writel(q, b + CORE_S_DATA(0), c->data_cfg[0]);
    qtest_writel(q, b + CORE_S_DATA(1), c->data_cfg[1]);
    phy_link_up(q, 2);
    qtest_writel(q, b + CORE_S_CTRL(0), 1);
    if (c->data_cfg[1]) {
        qtest_writel(q, b + CORE_S_CTRL(1), 1);
    }
    qtest_writel(q, b + SH_CNTL, 1);
    qtest_writel(q, b + CORE_INFO_IRQS, 0x7fff);
    qtest_clock_step(q, 40 * 1000 * 1000);                  /* one frame */
    g_assert_cmphex(qtest_readl(q, b + CORE_INFO_IRQS) & 3, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + CORE_ERROR_IRQS), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, c->rx);    /* ROCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, !c->rx);     /* FOCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, c->rx);     /* PCNT */
    qtest_quit(q);
}

/*
 * The stream monitor per VC (rows 12.7.1-35 and -40, TRM 12.7.1.3.8.10:
 * the monitor counts the frames of FRAME_MON_VC; a VC field naming a VC
 * the link does not carry, or the stream does not process, gives no
 * event).  Source VC 0 YUV422 8-bit (1280-byte lines) and VC 2 RAW10
 * (800-byte lines): MONITOR_FRAME takes the frame number and line size
 * (PACKET_SIZE) of the monitored VC's frames only.
 */
static void test_monitor_vc(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t b = CSI(2);

    g_assert_true(set_source(q, 2, "0:1e,2:2b"));
    phy_link_up(q, 2);
    qtest_writel(q, b + CORE_S_MON(0), BIT(15) | (2 << 11));    /* VC 2 */
    qtest_writel(q, b + CORE_S_CTRL(0), 1);
    qtest_clock_step(q, 40 * 1000 * 1000);                      /* frame 1 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_MONFR(0)), ==, (800 << 16) | 1);
    g_assert_cmphex(qtest_readl(q, b + CORE_S_FCC(0)) >> 16, ==, 1);

    qtest_writel(q, b + CORE_S_MON(0), BIT(15) | (5 << 11));    /* no VC 5 */
    qtest_clock_step(q, FRAME_NS);                              /* frame 2 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_MONFR(0)), ==, (800 << 16) | 1);
    g_assert_cmphex(qtest_readl(q, b + CORE_S_FCC(0)) >> 16, ==, 1);

    qtest_writel(q, b + CORE_S_MON(0), BIT(15));                /* VC 0 */
    qtest_clock_step(q, FRAME_NS);                              /* frame 3 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_MONFR(0)), ==,
                    (1280 << 16) | 3);

    /* VC 2 monitored, but the stream processes VC 0 only */
    qtest_writel(q, b + CORE_S_DATA(0), VCSEL(0));
    qtest_writel(q, b + CORE_S_MON(0), BIT(15) | (2 << 11));
    qtest_clock_step(q, FRAME_NS);                              /* frame 4 */
    g_assert_cmphex(qtest_readl(q, b + CORE_S_MONFR(0)), ==,
                    (1280 << 16) | 3);
    /* the protocol's last packet: VC 2's FE, the last VC the source sends */
    g_assert_cmphex(qtest_readl(q, b + CORE_INT_DEBUG) & 0x0fffffff, ==,
                    (2 << 22) | (1 << 16) | 4);
    qtest_quit(q);
}

/*
 * The model's property source takes VC 0-15 and the long-packet data
 * types it can size (not a reserved or short-packet DT), no channel twice,
 * at most 8 channels; a refused value leaves the old one.
 */
static void test_source_property(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    static const char *const bad[] = {
        "", "16:2a", "0:25", "0:01", "0:3f", "0:2a,0:2a", "x:2a", "0:2ax",
        "0:2a,1:2a,2:2a,3:2a,4:2a,5:2a,6:2a,7:2a,8:2a",
    };
    QDict *r;

    for (size_t i = 0; i < ARRAY_SIZE(bad); i++) {
        g_assert_false(set_source(q, 1, bad[i]));
    }
    r = qtest_qmp(q, "{ 'execute': 'qom-get', 'arguments': "
                  "{ 'path': '/machine/soc/csi-rx-if1', "
                  "'property': 'source' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "0:1e");
    qobject_unref(r);
    g_assert_true(set_source(q, 1, "0:2a,1:2a,2:2a,3:2a,4:2a,5:2a,6:2a,7:2a"));
    g_assert_true(set_source(q, 1, SRC));
    qtest_quit(q);
}

/*
 * Row 12.7.1-8 (TRM 12.7.1.3.1: the shim re-formats the data so that it
 * lands in memory in the organisation other IPs expect; 12.7.1.3.5
 * Figures 12-517 to 12-523).  The source sends one channel on VC 2 in
 * the data type under test; context 5 takes it into a type 1 TR of two
 * 4096-byte rows that moves on at each EOL (EOL_ADV 1), so row 0 holds
 * line 0 as stored and row 1 line 1.  The source's bytes on the link
 * (frame 0): 80h at offset 4k, 90h at 4k + 2, (offset >> 1) & FFh at the
 * odd ones.  Unpacked samples sit LSB-aligned, zero-extended, in 8-bit
 * (RAW6-8), 16-bit (RAW10-16, YUV422-10, RGB444-565) or 32-bit (RAW20,
 * RGB666/888) containers (Figures 12-518, 12-521, 12-522), from the MIPI
 * CSI-2 packing (RAW10 bytes 80 00 90 01 80: the MSBs 80 00 90 01, LSBs
 * 80h: samples 200h 000h 240h 006h); RAW12 with PCK12_CFG packed
 * (Figure 12-523); YUV422 in the YUV422_MODE_CFG order (Figure 12-518).
 */
typedef struct UnpackCase {
    const char *name;
    uint32_t dt;
    uint32_t cntx;              /* DMACNTX_5 bits besides EN, VC, DT */
    uint32_t line;              /* bytes of a line in memory */
    uint32_t w[2];              /* the first two 32-bit words of line 0 */
    uint32_t l1;                /* the first word of line 1 */
} UnpackCase;

#define SIZE16          (1U << 20)
#define SIZE32          (2U << 20)
#define PCK12           BIT(18)
#define YUV(m)          ((uint32_t)(m) << 26)

static const UnpackCase unpack_cases[] = {
    { "raw6",   0x28, 0,      640,  { 0x24000200, 0x00280001 }, 0x240f0200 },
    { "raw8",   0x2a, 0,      640,  { 0x01900080, 0x03900280 }, 0x41904080 },
    { "raw10",  0x2b, SIZE16, 1280, { 0x00000200, 0x00060240 }, 0x02400200 },
    { "raw12",  0x2c, SIZE16, 1280, { 0x00090800, 0x08000012 }, 0x0e090800 },
    { "raw12-packed", 0x2c, SIZE16 | PCK12, 960,
      { 0x12009800, 0x89008000 }, 0x12e09800 },
    { "raw14",  0x2d, SIZE16, 1280, { 0x000a2000, 0x00642400 }, 0x0c0a2000 },
    { "raw16",  0x2e, SIZE16, 1280, { 0x01900080, 0x03900280 }, 0x81908080 },
    { "raw20",  0x2f, SIZE32, 2560, { 0x00080000, 0x00090018 }, 0x00080200 },
    { "rgb444", 0x20, SIZE16, 1280, { 0x00380010, 0x00780050 }, 0x08380810 },
    { "rgb555", 0x21, SIZE16, 1280, { 0x00d00040, 0x01d00140 }, 0x40d04040 },
    { "rgb565", 0x22, SIZE16, 1280, { 0x01900080, 0x03900280 }, 0x81908080 },
    { "rgb666", 0x23, SIZE32, 2560, { 0x00000080, 0x00000064 }, 0x0000d080 },
    { "rgb888", 0x24, SIZE32, 2560, { 0x00900080, 0x00028001 }, 0x0090c080 },
    { "yuv422-10-mode11", 0x1f, SIZE16 | YUV(3), 2560,
      { 0x00000200, 0x00060240 }, 0x00800200 },
    { "yuv422-10-mode10", 0x1f, SIZE16 | YUV(2), 2560,
      { 0x00000240, 0x00060200 }, 0x00800240 },
    { "yuv422-10-mode00", 0x1f, SIZE16 | YUV(0), 2560,
      { 0x02400000, 0x02000006 }, 0x02400080 },
    { "yuv422-8-mode11", 0x1e, YUV(3), 1280,
      { 0x01900080, 0x03900280 }, 0x81908080 },
};

static void test_unpack(const void *data)
{
    const UnpackCase *c = data;
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    uint64_t b = CSI(2), rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t d = DDR + 0x2000, buf = DDR + 0x10000;
    g_autofree char *src = g_strdup_printf("2:%x", c->dt);

    rx_ready(q);
    /* one type 1 TR: 2 rows of 4096 bytes, EOL_ADV 1 (next row at EOL) */
    qtest_writel(q, d + 0x20, 1 | (1U << 28));
    qtest_writew(q, d + 0x24, 4096);                    /* icnt0 */
    qtest_writew(q, d + 0x26, 2);                       /* icnt1 */
    qtest_writel(q, d + 0x30, 4096);                    /* dim1 */
    g_assert_true(set_source(q, 2, src));
    qtest_writel(q, b + SH_DMACNTX(5),
                 BIT(31) | c->cntx | (2 << 6) | c->dt);
    phy_link_up(q, 2);
    qtest_writel(q, b + CORE_S_CTRL(0), 1);
    qtest_writel(q, b + SH_CNTL, 1);
    qtest_clock_step(q, 40 * 1000 * 1000);                  /* one frame */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);        /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);         /* PCNT */
    /* two lines stored, each one short of the 4096-byte row */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 2 * c->line); /* BCNT */
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0x25);   /* SHORT_LINE */
    g_assert_cmphex(qtest_readl(q, buf), ==, c->w[0]);
    g_assert_cmphex(qtest_readl(q, buf + 4), ==, c->w[1]);
    g_assert_cmphex(qtest_readl(q, buf + c->line), ==, 0);
    g_assert_cmphex(qtest_readl(q, buf + 4096 + c->line), ==, 0);
    g_assert_cmphex(qtest_readl(q, buf + 4096), ==, c->l1);
    if (c->dt == 0x2b) {
        /* RAW10 line 0's last group: bytes 8D 80 8E 90, LSBs 8Fh */
        g_assert_cmphex(qtest_readl(q, buf + 1272), ==, 0x02030237);
        g_assert_cmphex(qtest_readl(q, buf + 1276), ==, 0x02420238);
    }
    if (c->cntx & PCK12) {
        /* samples 637-639 (DD8h, DEFh, 90Dh) end line 0 at byte 959 */
        g_assert_cmphex(qtest_readl(q, buf + 956), ==, 0x90ddefdd);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-12.7.1-csi-rx/context-thread",
                   test_context_thread);
    qtest_add_func("/j784s4-trm-12.7.1-csi-rx/power-up-config",
                   test_power_up_config);
    qtest_add_func("/j784s4-trm-12.7.1-csi-rx/frame-counter-fs",
                   test_frame_counter_fs);
    for (size_t i = 0; i < ARRAY_SIZE(vc_dt_cases); i++) {
        g_autofree char *path =
            g_strdup_printf("/j784s4-trm-12.7.1-csi-rx/vc-dt/%s",
                            vc_dt_cases[i].name);

        qtest_add_data_func(path, &vc_dt_cases[i], test_vc_dt);
    }
    qtest_add_func("/j784s4-trm-12.7.1-csi-rx/monitor-vc", test_monitor_vc);
    qtest_add_func("/j784s4-trm-12.7.1-csi-rx/source-property",
                   test_source_property);
    for (size_t i = 0; i < ARRAY_SIZE(unpack_cases); i++) {
        g_autofree char *path =
            g_strdup_printf("/j784s4-trm-12.7.1-csi-rx/unpack/%s",
                            unpack_cases[i].name);

        qtest_add_data_func(path, &unpack_cases[i], test_unpack);
    }
    return g_test_run();
}
