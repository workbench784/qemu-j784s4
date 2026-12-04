/*
 * qtest for the J784S4 CSI_RX_IF and DPHY_RX models (hw/misc/ti-j784s4-csi2.c).
 * Values: TI's workbook sheets 74 (CSI_RX_IF0) and 98 (DPHY_RX0)
 * (line numbers in hw/misc/ti-j784s4-csi2-regs.c.inc).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"

#define GIC_PATH  "/machine/soc/gic"
#define CSI(n)    (0x04500000ULL + (n) * 0x10000)
#define DPHY(n)   (0x04580000ULL + (n) * 0x10000)

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

/*
 * Start DPHY_RXn under CSI_RX_IFn at @csi the way TI's Linux does
 * (cdns-dphy-rx.c:79-90, 158-162): CMN_DIG_TBIT2 O_CMN_SSM_EN and
 * O_CMN_RX_MODE_EN, wrapper LANE_RSTB_CMN.  The CSI_RX_IF receives over
 * the PPI only from a ready PHY (TRM 12.7.2.1.3.1).
 */
static void phy_on(QTestState *q, uint64_t csi)
{
    uint64_t p = DPHY((csi - CSI(0)) / 0x10000);

    qtest_writel(q, p + 0x20, BIT(0) | BIT(10) | (0x14 << 1));
    qtest_writel(q, p + 0x1000, BIT(23));
    g_assert_cmphex(qtest_readl(q, p + 0x1000) & BIT(30), ==, BIT(30));
}

/* Reset values of every group, all three instances. */
static void test_reset(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        uint64_t b = CSI(n), p = DPHY(n);

        g_assert_cmphex(qtest_readl(q, b + 0x0), ==, 0x64700101);  /* ID */
        g_assert_cmphex(qtest_readl(q, b + 0x10), ==, 0xf00);       /* CNTL */
        g_assert_cmphex(qtest_readl(q, b + 0x20), ==, 0x0c000000);  /* ctx 0 */
        g_assert_cmphex(qtest_readl(q, b + 0x20 + 31 * 0x20), ==,
                        0x0c000000);                                /* ctx 31 */
        g_assert_cmphex(qtest_readl(q, b + 0x4000), ==, 0x8421064c);
        g_assert_cmphex(qtest_readl(q, b + 0x4008), ==, 0x43210100);
        g_assert_cmphex(qtest_readl(q, b + 0x4908), ==, 0x7f);
        g_assert_cmphex(qtest_readl(q, b + 0x4940), ==, 0x3fff);
        g_assert_cmphex(qtest_readl(q, b + 0x4ffc), ==, 0x50220200);
        g_assert_cmphex(qtest_readl(q, b + 0x8000), ==, 0x6690a200);
        g_assert_cmphex(qtest_readl(q, p + 0x20), ==, 0x28);
        g_assert_cmphex(qtest_readl(q, p + 0x40), ==, 0x800000);
        g_assert_cmphex(qtest_readl(q, p + 0xb08), ==, 0x22222222);
        g_assert_cmphex(qtest_readl(q, p + 0xb0c), ==, 0x222);
        g_assert_cmphex(qtest_readl(q, p + 0x1000), ==, 0);
    }
    qtest_quit(q);
}

/* Writable masks, read-only fields. */
static void test_access(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);

    qtest_writel(q, b + 0x4000, 0);                     /* RO */
    g_assert_cmphex(qtest_readl(q, b + 0x4000), ==, 0x8421064c);
    qtest_writel(q, b + 0x20, 0xffffffff);              /* DMACNTX0 */
    g_assert_cmphex(qtest_readl(q, b + 0x20), ==, 0xbf3403ff);
    qtest_writel(q, b + 0x28, 0xffffffff);              /* PSI_CFG1 */
    g_assert_cmphex(qtest_readl(q, b + 0x28), ==, 0xf1f);
    qtest_writel(q, b + 0x10, 0xffffffff);              /* CNTL */
    g_assert_cmphex(qtest_readl(q, b + 0x10), ==, 0xf01);
    qtest_writel(q, CSI(1) + 0x24, 0x12345678);         /* other instance */
    g_assert_cmphex(qtest_readl(q, b + 0x24), ==, 0);
    qtest_quit(q);
}

/* Stream start/stop and shim idle (cdns-csi2rx.c:441, 483-490). */
static void test_stream(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);

    qtest_writel(q, b + 0x4300, 1);                     /* STREAM2 START */
    g_assert_cmphex(qtest_readl(q, b + 0x4304) & BIT(31), ==, BIT(31));
    g_assert_cmphex(qtest_readl(q, b + 0x4300), ==, 0); /* W reads 0 */
    g_assert_cmphex(qtest_readl(q, b + 0x10) & 0xf00, ==, 0xb00);
    qtest_writel(q, b + 0x4300, 2);                     /* STOP */
    g_assert_cmphex(qtest_readl(q, b + 0x4304), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x10) & 0xf00, ==, 0xf00);
    qtest_writel(q, b + 0x4100, 1);
    qtest_writel(q, b + 0x4004, 3);                     /* soft reset */
    g_assert_cmphex(qtest_readl(q, b + 0x4104), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4004), ==, 0);
    /* D-PHY lanes: clock + 2 data lanes enabled and out of reset. */
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(13) | 3);
    g_assert_cmphex(qtest_readl(q, b + 0x4048), ==, 0x3307);
    qtest_writel(q, b + 0x4040, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4048), ==, 0);
    qtest_quit(q);
}

/* INTD set/clear views, the CSI_IRQ line (SPI 152 + 4n). */
static void test_intd(void)
{
    QTestState *q = start();
    uint64_t b = CSI(1);

    qtest_writel(q, b + 0x8500, 0x1);                   /* status set */
    g_assert_cmphex(qtest_readl(q, b + 0x8700), ==, 1);
    g_assert_false(qtest_get_irq(q, 156));
    qtest_writel(q, b + 0x8100, 0x3f);                  /* enable set */
    g_assert_cmphex(qtest_readl(q, b + 0x8100), ==, 0x1f);
    g_assert_cmphex(qtest_readl(q, b + 0x8a80), ==, 1);
    g_assert_true(qtest_get_irq(q, 156));
    g_assert_false(qtest_get_irq(q, 157));
    qtest_writel(q, b + 0x8700, 0x1);                   /* status clear */
    g_assert_false(qtest_get_irq(q, 156));
    qtest_writel(q, b + 0x8300, 0x1f);                  /* enable clear */
    g_assert_cmphex(qtest_readl(q, b + 0x8100), ==, 0);
    qtest_writel(q, b + 0x4028, 0xffffffff);            /* W1C, idle */
    g_assert_cmphex(qtest_readl(q, b + 0x4028), ==, 0);
    qtest_quit(q);
}

/* DPHY power on and lane ready (cdns-dphy-rx.c:79-90, 128-152). */
static void test_dphy(void)
{
    QTestState *q = start();
    uint64_t p = DPHY(2);

    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    qtest_writel(q, p + 0x20, BIT(0) | BIT(10) | (0x14 << 1));
    g_assert_cmphex(qtest_readl(q, p + 0x20), ==, 0x429);
    /* the common still in reset (LANE_RSTB_CMN 0): not ready */
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(q, p + 0x1000), ==, 0);
    qtest_writel(q, p + 0x1000, BIT(23));       /* cdns-dphy-rx.c:158-162 */
    /* the lanes are still disabled and in reset in CSI_RX_IF2 */
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    /* cdns-csi2rx.c:400-406: all lanes enabled and out of reset */
    qtest_writel(q, CSI(2) + 0x4040, 0x1f01f);
    for (int i = 0; i < 5; i++) {
        static const uint32_t o[] = { 0xc10, 0xc14, 0xc20, 0xc30, 0xc3c };
        g_assert_cmphex(qtest_readl(q, p + o[i]) & 1, ==, 1);
    }
    g_assert_cmphex(qtest_readl(q, p + 0x1000), ==, BIT(30) | BIT(23));
    /* PSO_CMN (bit 24) powers the common off: not ready */
    qtest_writel(q, p + 0x1000, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, p + 0x1000), ==, 0x05ff0fff);
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    qtest_writel(q, p + 0x1000, BIT(23));
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 1);
    qtest_writel(q, p + 0xb08, 0xaaaaaaaa);
    g_assert_cmphex(qtest_readl(q, p + 0xb08), ==, 0xaaaaaaaa);
    qtest_writel(q, p + 0x20, 0);
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    qtest_quit(q);
}

/*
 * BCDMA CSI register stub (sheet 165): GCFG resets and read-only CAPs,
 * write masks, the channel/ring cfg resets, an RX teardown through
 * PEER8 (EN clears, RX_TEARDOWN set, ROCC.TDOWN_COMPLETE on ring 16 + j)
 * acknowledged by RDB.TDOWN_ACK, the R/WTD counters, the doorbells.
 */
#define BC_GCFG     0x311a0000ULL
#define BC_TCHAN    0x35840000ULL
#define BC_RCHAN    0x35880000ULL
#define BC_RING     0x35900000ULL
#define BC_RCHANRT  0x35d00000ULL
#define BC_RINGRT   0x35e00000ULL

static void test_bcdma(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT + 3 * 0x1000;      /* rchan 3: ring 19 */
    uint64_t rr = BC_RINGRT + 19 * 0x2000;

    g_assert_cmphex(qtest_readl(q, BC_GCFG + 0x00), ==, 0x662e8901);
    g_assert_cmphex(qtest_readl(q, BC_GCFG + 0x20), ==, 0x000a800f);
    g_assert_cmphex(qtest_readl(q, BC_GCFG + 0x28), ==, 0x00802000);
    g_assert_cmphex(qtest_readl(q, BC_GCFG + 0x10), ==, 0x400);
    qtest_writel(q, BC_GCFG + 0x28, 0);
    g_assert_cmphex(qtest_readl(q, BC_GCFG + 0x28), ==, 0x00802000);
    qtest_writel(q, BC_GCFG + 0x04, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, BC_GCFG + 0x04), ==, 0xffff);

    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 31 * 0x100), ==, 0xa0400);
    qtest_writel(q, BC_RCHAN + 0x100, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 0x100), ==, 0x830a4c00);
    g_assert_cmphex(qtest_readl(q, BC_RING + 47 * 0x100 + 0x48), ==,
                    0x21000000);
    qtest_writel(q, BC_RING + 19 * 0x100 + 0x48, 0x10);

    qtest_writel(q, rt + 0x000, 0x80000000);
    g_assert_cmphex(qtest_readl(q, rt + 0x000), ==, 0x80000000);
    qtest_writel(q, BC_RCHAN + 3 * 0x100 + 0x68, 0x4943);   /* THREAD */
    qtest_writel(q, rt + 0x220, 0xc0000000);
    g_assert_cmphex(qtest_readl(q, rt + 0x220), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x000), ==, 0x40000000);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0x80000000);
    qtest_writel(q, rr + 0x1010, 0x80000000);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);

    qtest_writel(q, rt + 0x408, 5);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0xfffffffb);
    g_assert_cmphex(qtest_readl(q, rt + 0x040), ==, 0);

    qtest_writel(q, rr + 0x10, 3);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 3);
    qtest_writel(q, rr + 0x10, 0xff);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 2);
    qtest_writel(q, BC_RING + 19 * 0x100 + 0x40, 0x1000);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    qtest_quit(q);
}

/*
 * The BCDMA CSI's TISCI side (hw/misc/ti-dmsc-navss.c), through the A72
 * TISCI secure proxy threads as tests/qtest/ti-k3-navss-test.c sends
 * them: RM ranges of 281, RX_CH_CFG into RCFG, RM_RING_CFG into the
 * ring registers, PSI-L pairing of a CSI_RX_IF2 thread, the unmapped
 * event map.
 */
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

static bool range(QTestState *q, uint8_t subtype, uint16_t *start,
                  uint16_t *num)
{
    Msg m = msg(0x1500), r;
    bool ack;

    stw_le_p(&m.b[8], 281);
    m.b[10] = subtype;
    m.b[11] = 0xff;
    ack = xfer(q, &m, &r);
    *start = lduw_le_p(&r.b[8]);
    *num = lduw_le_p(&r.b[10]);
    return ack;
}

static bool rx_ch_cfg(QTestState *q, uint16_t ch, uint32_t valid,
                      uint8_t chan_type)
{
    Msg m = msg(0x1215), r;

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], 281);
    stw_le_p(&m.b[14], ch);
    m.b[28] = 1;            /* rx_pause_on_err */
    m.b[29] = 1;            /* rx_atype */
    m.b[30] = chan_type;
    m.b[32] = 1;            /* rx_ignore_long */
    m.b[33] = 2;            /* rx_burst_size */
    return xfer(q, &m, &r);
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

static bool event_map(QTestState *q, bool set, uint16_t index,
                      uint16_t vint, uint16_t gevt)
{
    Msg m = msg(set ? 0x1000 : 0x1001), r;

    stl_le_p(&m.b[8], 0x3c);
    stw_le_p(&m.b[12], 321);    /* src_id: the INTA, unmapped events */
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[20], 321);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = 0;
    m.b[27] = 0xff;
    return xfer(q, &m, &r);
}

static void test_tisci(void)
{
    QTestState *q = start();
    uint16_t st, n;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    /* rm-cfg.yaml rows of host 12: rchans 0-31, tchans 0-15, rings */
    g_assert_true(range(q, 0x21, &st, &n));
    g_assert_cmpuint(st, ==, 0);
    g_assert_cmpuint(n, ==, 32);
    g_assert_true(range(q, 0x22, &st, &n));
    g_assert_cmpuint(n, ==, 16);
    g_assert_true(range(q, 0x0e, &st, &n));
    g_assert_cmpuint(st, ==, 16);
    g_assert_cmpuint(n, ==, 32);

    /* RX_CH_CFG: pause_on_err, atype, ignore_long, burst_size to RCFG */
    g_assert_true(rx_ch_cfg(q, 3, 0x5003, 0));
    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 3 * 0x100), ==, 0x810a4800);
    g_assert_false(rx_ch_cfg(q, 3, 0x4, 2));    /* not TR (10) */
    g_assert_true(rx_ch_cfg(q, 3, 0x4, 10));
    g_assert_false(rx_ch_cfg(q, 32, 0x1, 0));   /* not the host's */
    qtest_writel(q, BC_RCHANRT + 3 * 0x1000, 1U << 31);
    g_assert_false(rx_ch_cfg(q, 3, 0x1, 0));    /* channel enabled */
    qtest_writel(q, BC_RCHANRT + 3 * 0x1000, 0);

    /* RM_RING_CFG of rchan 3's ring 19 */
    g_assert_true(ring_cfg(q, 19, 0x880001000ULL, 128, 0, 1));
    g_assert_cmphex(qtest_readl(q, BC_RING + 19 * 0x100 + 0x40), ==,
                    0x80001000);
    g_assert_cmphex(qtest_readl(q, BC_RING + 19 * 0x100 + 0x44), ==, 0x8);
    g_assert_cmphex(qtest_readl(q, BC_RING + 19 * 0x100 + 0x48), ==,
                    0x21000080);
    g_assert_false(ring_cfg(q, 19, 0x80000000ULL, 8, 1, 1));  /* msg mode */
    g_assert_false(ring_cfg(q, 19, 0x80000000ULL, 8, 0, 2));  /* 16 B */
    g_assert_false(ring_cfg(q, 48, 0x80000000ULL, 8, 0, 1));
    g_assert_cmphex(qtest_readl(q, BC_RING + 19 * 0x100 + 0x48), ==,
                    0x21000080);

    /* PSI-L: CSI_RX_IF2 context 3 (0x4983) with rchan 3 (0xa003) */
    g_assert_true(psil(q, true, 0x4983, 0xa003));
    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 3 * 0x100 + 0x68), ==, 0x4983);
    g_assert_false(psil(q, true, 0x4984, 0xa003));
    g_assert_false(psil(q, true, 0x4900, 0xa004));
    g_assert_false(psil(q, false, 0x4984, 0xa003));
    g_assert_true(psil(q, false, 0x4983, 0xa003));
    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 3 * 0x100 + 0x68), ==, 0);
    g_assert_false(psil(q, false, 0x4983, 0xa003));

    /*
     * Tx: tchan 2 (0x2002) with CSI_TX_IF0 thread 0xc905 writes
     * TCHAN_THREAD_2 (TRM 10.2.9.2.4: CSI_TX_IF0-1 0xc900-0xc93f)
     */
    g_assert_true(psil(q, true, 0x2002, 0xc905));
    g_assert_cmphex(qtest_readl(q, BC_TCHAN + 2 * 0x100 + 0x68), ==, 0xc905);
    g_assert_false(psil(q, true, 0x2002, 0xc906));  /* paired already */
    g_assert_false(psil(q, true, 0x2003, 0xa003));  /* not a CSI_TX_IF */
    g_assert_false(psil(q, true, 0x2003, 0xc940));
    g_assert_cmphex(qtest_readl(q, BC_TCHAN + 3 * 0x100 + 0x68), ==, 0);
    g_assert_false(psil(q, false, 0x2002, 0xc906));
    g_assert_true(psil(q, false, 0x2002, 0xc905));
    g_assert_cmphex(qtest_readl(q, BC_TCHAN + 2 * 0x100 + 0x68), ==, 0);

    /* Unmapped events: rchan 3's ring event 0x1003, data event 0xe03 */
    g_assert_true(event_map(q, true, 0x1003, 56, 100));
    g_assert_false(event_map(q, true, 0x1003, 56, 101));
    g_assert_true(event_map(q, true, 0xe03, 56, 101));
    g_assert_false(event_map(q, true, 0x1020, 56, 102)); /* rchan 32 */
    g_assert_false(event_map(q, true, 0x1004, 56, 9));   /* not 56-1079 */
    g_assert_false(event_map(q, false, 0x1003, 56, 101));
    g_assert_true(event_map(q, false, 0x1003, 56, 100));
    g_assert_true(event_map(q, true, 0x1003, 56, 100));
    qtest_quit(q);
}

/*
 * The frame source: CSI_RX_IF2 context 0 (thread 0x4980) paired with
 * rchan 0, its ring 16 given one TR descriptor (one type-1 TR, 4 rows of
 * 64 bytes 128 apart), the ring event mapped: one frame per 1/30 s of
 * virtual time fills the rows with the pattern, completes the descriptor
 * to the reverse ring and raises the INTA bit.
 */
#define DDR         0x80000000ULL
#define INTA_VINT(v) (0x33d00000ULL + 0x1000ULL * (v))

static const struct {
    uint32_t cntl, cntx, data_cfg;
} no_route[] = {
    { 0, BIT(31) | 0x1e, 0 },                   /* pixel interface reset */
    { 1, BIT(31), 0 },                          /* context DT 0 */
    { 1, BIT(31) | (1 << 6) | 0x1e, 0 },        /* context VC 1 */
    { 1, 0x1e, 0 },                             /* context off */
    { 1, BIT(31) | 0x1e, BIT(17) },             /* stream VC 1 only */
    { 1, BIT(31) | 0x1e, BIT(7) | 0x2a },       /* stream DT0 RAW8 only */
};

static void test_frame(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, d1 = DDR + 0x3000;
    uint64_t buf = DDR + 0x10000;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 8, 0, 1));
    g_assert_true(event_map(q, true, 0x1000, 56, 120));
    for (int i = 0; i < 2; i++) {
        uint64_t d = i ? d1 : d0;

        qtest_writel(q, d, 3U << 30);               /* TR desc, 1 TR */
        qtest_writel(q, d + 4, 1U << 24);           /* 32-byte records */
        qtest_writel(q, d + 0x20, 1);               /* type 1 */
        qtest_writew(q, d + 0x24, 64);              /* icnt0 */
        qtest_writew(q, d + 0x26, 4);               /* icnt1 */
        qtest_writeq(q, d + 0x28, buf + i * 0x1000);
        qtest_writel(q, d + 0x30, 128);             /* dim1 */
        qtest_writel(q, d + 0x40, 0xffffffff);      /* TR response */
        qtest_writeq(q, ring + 8 * i, d);
    }
    qtest_writel(q, rr + 0x10, 1);                  /* FDB: one desc */
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER_RT_EN */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */
    /* the link: clock lane and data lane 0 enabled, out of reset */
    phy_on(q, CSI(2));
    qtest_writel(q, CSI(2) + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, CSI(2) + 0x4100, 1);            /* STREAM0 START */
    /*
     * Routing (sheet 075 CNTL PIXEL_RESET, DMACNTX_j, STREAMn_DATA_CFG):
     * the source's lines are VC 0, DT 1Eh (YUV422 8-bit).  No frame
     * reaches the DMA while the pixel interface is in reset, the context
     * is off or wants another VC or DT, or the stream selects another VC
     * or DT; the packets still arrive (INFO_IRQS SP_RCVD).
     */
    for (size_t k = 0; k < ARRAY_SIZE(no_route); k++) {
        qtest_writel(q, CSI(2) + 0x10, no_route[k].cntl);
        qtest_writel(q, CSI(2) + 0x20, no_route[k].cntx);
        qtest_writel(q, CSI(2) + 0x4108, no_route[k].data_cfg);
        qtest_writel(q, CSI(2) + 0x4020, 0x7fff);
        qtest_clock_step(q, 40 * 1000 * 1000);
        g_assert_cmphex(qtest_readl(q, CSI(2) + 0x4020) & 1, ==, 1);
        g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */
        g_assert_cmpuint(qtest_readb(q, buf + 1), ==, 0);
    }
    /* taken: VC 0 or 1, DT0 RAW8 or DT1 YUV422; context VC 0 DT 1Eh */
    qtest_writel(q, CSI(2) + 0x4108, BIT(17) | BIT(16) | BIT(15) |
                 (0x1e << 8) | BIT(7) | 0x2a);
    /* DMACNTX0 EN, YUV422_MODE_CFG 11 (bytes as received, TI Linux UYVY) */
    qtest_writel(q, CSI(2) + 0x20, BIT(31) | (3U << 26) | 0x1e);
    qtest_writel(q, CSI(2) + 0x10, 1);              /* PIXEL_RESET off */
    g_assert_cmpuint(qtest_readb(q, buf + 1), ==, 0);
    g_assert_cmphex(qtest_readq(q, INTA_VINT(56) + 0x10) & 1, ==, 0);

    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readb(q, buf), ==, 0x80);
    g_assert_cmphex(qtest_readb(q, buf + 3), ==, 1);
    g_assert_cmphex(qtest_readb(q, buf + 0x81), ==, 32);    /* row 1 */
    g_assert_cmphex(qtest_readb(q, buf + 0x40), ==, 0);     /* gap */
    g_assert_cmphex(qtest_readl(q, d0 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);    /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 256);   /* BCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x410), ==, 256);   /* SBCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);     /* PCNT */
    g_assert_cmphex(qtest_readq(q, INTA_VINT(56) + 0x10) & 1, ==, 1);

    /* no descriptor: no frame; a second one gets frame 1 */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    qtest_writel(q, rr + 0x10, 1);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readb(q, buf + 0x1001), ==, 4);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 2);

    /*
     * RCHAN_THREAD is the pairing (RM_PSIL_PAIR wrote it): named by no
     * rchan, the thread's frames go nowhere; named again, they come, the
     * thread's PEER_RT_EN kept (its register, not the rchan's)
     */
    g_assert_cmphex(qtest_readl(q, BC_RCHAN + 0x68), ==, 0x4980);
    qtest_writeq(q, ring + 16, d0);
    qtest_writel(q, BC_RCHAN + 0x68, 0);
    qtest_writel(q, rr + 0x10, 1);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 2);
    g_assert_cmphex(qtest_readl(q, rt + 0x220), ==, 0);     /* no thread */
    qtest_writel(q, BC_RCHAN + 0x68, 0x4980);
    g_assert_cmphex(qtest_readl(q, rt + 0x220), ==, 1U << 31);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 3);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 3);     /* PCNT */
    /*
     * TRM 10.1.2.8: a BCDMA ring's completions come back in the slots of
     * the forward queue, in order, and the DMA leaves each element as
     * software wrote it: the three slots still hold d0, d1, d0.
     */
    g_assert_cmphex(qtest_readq(q, ring), ==, d0);
    g_assert_cmphex(qtest_readq(q, ring + 8), ==, d1);
    g_assert_cmphex(qtest_readq(q, ring + 16), ==, d0);

    /* pop all three: the event goes down; STOP ends the frames */
    qtest_writel(q, rr + 0x1010, 0xfd);             /* RDB -3 */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    qtest_writel(q, INTA_VINT(56) + 0x18, 1);       /* STATUS_CLEAR */
    g_assert_cmphex(qtest_readq(q, INTA_VINT(56) + 0x10) & 1, ==, 0);
    qtest_writel(q, CSI(2) + 0x4100, 2);
    qtest_writel(q, rr + 0x10, 1);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    qtest_quit(q);
}

/*
 * The BCDMA CSI's Rx error flags (sheet 165 RCHANRT_CTL; TRM 10.1.3.29.1
 * Table 10-97, 10.1.3.34.1.4): a frame meeting an empty ring sets
 * RX_STARVATION (bit 1), a positive FDB clears it; a type-1 TR with icnt0
 * 0 is trapped: its response 3 (submission error), RX_ERROR (bit 0) set,
 * the channel paused under RCFG RX_PAUSE_ON_ERR, the descriptor completed
 * (PCNT 1, no bytes); disabling and re-enabling clears RX_ERROR.
 */
static void test_frame_errors(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000;
    uint64_t buf = DDR + 0x10000;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 8, 0, 1));
    qtest_writel(q, d0, 3U << 30);                  /* TR desc, 1 TR */
    qtest_writel(q, d0 + 4, 1U << 24);              /* 32-byte records */
    qtest_writel(q, d0 + 0x20, 1);                  /* type 1 */
    qtest_writew(q, d0 + 0x24, 0);                  /* icnt0 0 */
    qtest_writew(q, d0 + 0x26, 4);                  /* icnt1 */
    qtest_writeq(q, d0 + 0x28, buf);
    qtest_writel(q, d0 + 0x30, 128);                /* dim1 */
    qtest_writel(q, d0 + 0x40, 0xffffffff);         /* TR response */
    qtest_writeq(q, ring, d0);
    /* RCFG: RX_PAUSE_ON_ERR, RX_BURST_SIZE kept at its reset */
    qtest_writel(q, BC_RCHAN, BIT(31) | 0x400);
    g_assert_cmphex(qtest_readl(q, BC_RCHAN), ==, 0x800a0400);
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER_RT_EN */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */
    /* routing as in test_frame: VC 0 DT 1Eh, pixel interface out of reset */
    qtest_writel(q, CSI(2) + 0x4108, BIT(17) | BIT(16) | BIT(15) |
                 (0x1e << 8) | BIT(7) | 0x2a);
    /* DMACNTX0 EN, YUV422_MODE_CFG 11 (bytes as received, TI Linux UYVY) */
    qtest_writel(q, CSI(2) + 0x20, BIT(31) | (3U << 26) | 0x1e);
    qtest_writel(q, CSI(2) + 0x10, 1);              /* PIXEL_RESET off */
    phy_on(q, CSI(2));
    qtest_writel(q, CSI(2) + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, CSI(2) + 0x4100, 1);            /* STREAM0 START */

    /* no descriptor given: starvation */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(1));
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    qtest_writel(q, rr + 0x10, 1);                  /* FDB +1 */
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31));

    /* the null-icnt0 TR: error, pause, response 3, no data */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(29) | BIT(0));
    g_assert_cmphex(qtest_readl(q, d0 + 0x40), ==, 3);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);     /* PCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);     /* BCNT */
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);    /* ROCC */
    g_assert_cmphex(qtest_readb(q, buf + 1), ==, 0);

    /* paused: the next frame is not taken, no starvation either */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(29) | BIT(0));

    /* disable keeps RX_ERROR; re-enable clears it */
    qtest_writel(q, rt, 0);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(0));
    qtest_writel(q, rt, 1U << 31);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31));
    qtest_quit(q);
}

/* One CSI_RX_IF test-pattern frame (30 per second of virtual time) */
#define FRAME_NS    33333333LL          /* frame k at k * FRAME_NS */

/*
 * A TR descriptor at @d (ti-cppi5.h: type 3, 32-byte records) of @ntr
 * type-1 TRs, TR i moving icnt0[i] bytes once to @buf[i]; its TR
 * responses (after the last record) preset to all ones.
 */
static void tr_desc(QTestState *q, uint64_t d, uint32_t ntr,
                    const uint16_t *icnt0, const uint64_t *buf)
{
    qtest_writel(q, d, 3U << 30 | (ntr - 1));
    qtest_writel(q, d + 4, 1U << 24);
    for (uint32_t i = 0; i < ntr; i++) {
        uint64_t r = d + 0x20 * (i + 1);

        qtest_writel(q, r, 1);                      /* type 1 */
        qtest_writew(q, r + 4, icnt0[i]);
        qtest_writew(q, r + 6, 1);                  /* icnt1 */
        qtest_writeq(q, r + 8, buf[i]);
        qtest_writel(q, r + 0x10, 0);               /* dim1 */
        qtest_writel(q, d + 0x20 * (ntr + 1) + 4 * i, 0xffffffff);
    }
}

/* CSI_RX_IF2 context 0 (thread 0x4980) paired with rchan 0, ring 16 */
static void rx_setup(QTestState *q, uint64_t ring)
{
    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 8, 0, 1));
    qtest_writel(q, BC_RCHANRT + 0x220, 1U << 31);  /* PEER_RT_EN */
}

/* The link up and STREAM0 started: a frame every FRAME_NS */
static void rx_start(QTestState *q)
{
    /* routing as in test_frame: VC 0 DT 1Eh, pixel interface out of reset */
    /* DMACNTX0 EN, YUV422_MODE_CFG 11 (bytes as received, TI Linux UYVY) */
    qtest_writel(q, CSI(2) + 0x20, BIT(31) | (3U << 26) | 0x1e);
    qtest_writel(q, CSI(2) + 0x10, 1);              /* PIXEL_RESET off */
    phy_on(q, CSI(2));
    qtest_writel(q, CSI(2) + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, CSI(2) + 0x4100, 1);            /* STREAM0 START */
}

/*
 * The BCDMA CSI Rx channel's EN and PAUSE (sheet 165 RCHANRT_CTL; TRM
 * 10.1.3.31): data reach the paired rchan only while EN is set and PAUSE
 * clear; a disabled or paused channel takes no descriptor and flags no
 * starvation.  EN cleared without a teardown stops the channel, which
 * keeps its state (TI: "may choose to reset all state"; the model keeps
 * the counters and its ring position) and goes on with the next
 * descriptor when re-enabled.
 */
static void test_rx_gate(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, d1 = DDR + 0x3000;
    uint64_t buf = DDR + 0x10000, b1 = buf + 0x1000;
    uint16_t n = 64;

    rx_setup(q, ring);
    tr_desc(q, d0, 1, &n, &buf);
    tr_desc(q, d1, 1, &n, &b1);
    qtest_writeq(q, ring, d0);
    qtest_writeq(q, ring + 8, d1);
    qtest_writel(q, rr + 0x10, 1);                  /* FDB +1 */
    rx_start(q);

    /* EN 0: nothing taken */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rt), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);     /* PCNT */
    g_assert_cmphex(qtest_readb(q, buf), ==, 0);

    /* EN with PAUSE: nothing taken, no flag */
    qtest_writel(q, rt, BIT(31) | BIT(29));
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(29));
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    g_assert_cmphex(qtest_readb(q, buf), ==, 0);

    /* un-paused: the frame goes to d0 */
    qtest_writel(q, rt, BIT(31));
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);    /* BCNT */
    g_assert_cmphex(qtest_readl(q, d0 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readb(q, buf), ==, 0x80);
    g_assert_cmphex(qtest_readb(q, buf + 3), ==, 1);

    /* EN cleared, no teardown: stopped, state kept */
    qtest_writel(q, rt, 0);
    g_assert_cmphex(qtest_readl(q, rt), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    qtest_writel(q, rr + 0x10, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    g_assert_cmphex(qtest_readb(q, b1), ==, 0);

    /* re-enabled: the next descriptor, d1, gets the next frame */
    qtest_writel(q, rt, BIT(31));
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 2);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 2);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 128);
    g_assert_cmphex(qtest_readl(q, d1 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readb(q, b1 + 1), ==, 4);         /* frame 1 */
    qtest_quit(q);
}

/*
 * RCFG RX_PAUSE_ON_ERR 0 (its reset; sheet 165: the channel abandons the
 * work in hand and carries on): a null-icnt0 TR (TRM 10.1.3.29.1; Table
 * 10-97: error flag set, only that TR flushed, no event) gets response
 * 3 and moves nothing, the descriptor's next TR is done, RX_ERROR is set
 * and PAUSE not; the next frame is taken (RX_ERROR stays until the
 * channel is re-enabled).
 */
static void test_rx_err_nopause(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, d1 = DDR + 0x3000;
    uint64_t buf = DDR + 0x10000, b1 = buf + 0x1000;
    const uint16_t n0[2] = { 0, 64 }, n1 = 64;
    const uint64_t a0[2] = { buf, buf + 0x800 };

    rx_setup(q, ring);
    g_assert_cmphex(qtest_readl(q, BC_RCHAN), ==, 0x000a0400);  /* RCFG */
    tr_desc(q, d0, 2, n0, a0);
    tr_desc(q, d1, 1, &n1, &b1);
    qtest_writeq(q, ring, d0);
    qtest_writeq(q, ring + 8, d1);
    qtest_writel(q, rr + 0x10, 2);                  /* FDB +2 */
    qtest_writel(q, rt, BIT(31));
    rx_start(q);

    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(0));
    g_assert_cmphex(qtest_readl(q, d0 + 0x60), ==, 3);      /* TR 0 */
    g_assert_cmphex(qtest_readl(q, d0 + 0x64), ==, 0);      /* TR 1 */
    g_assert_cmphex(qtest_readb(q, buf), ==, 0);
    g_assert_cmphex(qtest_readb(q, buf + 0x800), ==, 0x80);
    g_assert_cmphex(qtest_readb(q, buf + 0x803), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);     /* PCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);    /* BCNT */
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);    /* ROCC */

    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(0));
    g_assert_cmphex(qtest_readl(q, d1 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readb(q, b1 + 1), ==, 4);         /* frame 1 */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 2);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 2);
    qtest_quit(q);
}

/*
 * The PMA test registers the TRM names without offsets, at the layout of
 * sheets 099/100 (hw/misc/ti-j784s4-csi2.c): stored, reset 0, the sheet's
 * own registers unchanged.
 */
static void test_dphy_tbit(void)
{
    QTestState *q = start();
    uint64_t p = DPHY(1);

    g_assert_cmphex(qtest_readl(q, p + 0xf8), ==, 0);   /* CMN0 TBIT56 */
    qtest_writel(q, p + 0x88, 0x00f00000);              /* CMN0 TBIT28 */
    g_assert_cmphex(qtest_readl(q, p + 0x88), ==, 0x00f00000);
    qtest_writel(q, p + 0x224, 0x01000003);             /* DL0 TBIT2 */
    g_assert_cmphex(qtest_readl(q, p + 0x224), ==, 0x01000003);
    qtest_writel(q, p + 0x12c, 0x3300);                 /* CLK0 TBIT4 */
    g_assert_cmphex(qtest_readl(q, p + 0x12c), ==, 0x3300);
    qtest_writel(q, p + 0x5dc, 7);                      /* DL3 TBIT48 */
    g_assert_cmphex(qtest_readl(q, p + 0x5dc), ==, 7);
    g_assert_cmphex(qtest_readl(q, DPHY(0) + 0x224), ==, 0);
    g_assert_cmphex(qtest_readl(q, p + 0x20), ==, 0x28); /* TBIT2 reset */
    qtest_quit(q);
}

/*
 * Read-only identity registers (sheet 075: CSIRX_ID, DEVICE_CONFIG,
 * ID_PROD_VER, INTD REVISION): writes leave TI's values.
 */
static void test_ro_ids(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        static const uint32_t off[] = { 0x0, 0x4000, 0x4ffc, 0x8000 };
        static const uint32_t val[] = {
            0x64700101, 0x8421064c, 0x50220200, 0x6690a200,
        };

        for (int i = 0; i < ARRAY_SIZE(off); i++) {
            qtest_writel(q, CSI(n) + off[i], ~val[i]);
            g_assert_cmphex(qtest_readl(q, CSI(n) + off[i]), ==, val[i]);
        }
    }
    qtest_quit(q);
}

/*
 * Every stream's STATUS RUNNING and the shim CNTL STREAMn_IDLE that
 * follows it; the soft reset stops all of them (sheet 075 STREAMn_CTRL,
 * CNTL, SOFT_RESET; TRM 12.7.1.3.8.4-5).
 */
static void test_streams_all(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);

    for (int n = 0; n < 4; n++) {
        qtest_writel(q, b + 0x4100 + n * 0x100, 1);         /* START */
        g_assert_cmphex(qtest_readl(q, b + 0x4104 + n * 0x100), ==,
                        BIT(31));
        g_assert_cmphex(qtest_readl(q, b + 0x10) & 0xf00, ==,
                        0xf00 & ~((BIT(n + 1) - 1) << 8));
    }
    qtest_writel(q, b + 0x4304, 0);                         /* RO */
    g_assert_cmphex(qtest_readl(q, b + 0x4304), ==, BIT(31));
    qtest_writel(q, b + 0x4004, 1);                         /* FRONT */
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(q, b + 0x4104 + n * 0x100), ==, 0);
    }
    g_assert_cmphex(qtest_readl(q, b + 0x10) & 0xf00, ==, 0xf00);
    qtest_writel(q, b + 0x4200, 1);
    qtest_writel(q, b + 0x4004, 2);                         /* PROTOCOL */
    g_assert_cmphex(qtest_readl(q, b + 0x4204), ==, 0);
    qtest_quit(q);
}

/*
 * The interrupt masks of the CSI2RX (sheet 075 INFO_IRQS_MASK_CFG,
 * ERROR_IRQS_MASK_CFG, MONITOR_IRQS_MASK_CFG; TRM Table 12-465): a source
 * bit drives its line only where the mask bit is set.  CSI_RX_IF1: CSI_IRQ
 * GIC 156, CSI_ERR_IRQ 157, CSI_LEVEL 158.
 */
static void test_irq_masks(void)
{
    QTestState *q = start();
    uint64_t b = CSI(1);

    /* INFO: STREAM1 STOP (bit 9) */
    qtest_writel(q, b + 0x4200, 1);
    qtest_writel(q, b + 0x4200, 2);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & BIT(9), ==, BIT(9));
    g_assert_false(qtest_get_irq(q, 156));
    qtest_writel(q, b + 0x4024, BIT(9));
    g_assert_true(qtest_get_irq(q, 156));
    qtest_writel(q, b + 0x4024, 0);
    g_assert_false(qtest_get_irq(q, 156));
    qtest_writel(q, b + 0x4020, 0xffffffff);                /* W1C */
    /* ERROR: INVALID_ACCESS (bit 8) from an offset with no register */
    qtest_readl(q, b + 0x4ff0);
    g_assert_cmphex(qtest_readl(q, b + 0x4028) & BIT(8), ==, BIT(8));
    g_assert_false(qtest_get_irq(q, 157));
    qtest_writel(q, b + 0x402c, BIT(8));
    g_assert_true(qtest_get_irq(q, 157));
    g_assert_true(qtest_get_irq(q, 156));
    qtest_writel(q, b + 0x402c, 0);
    g_assert_false(qtest_get_irq(q, 157));
    qtest_writel(q, b + 0x4028, 0xffffffff);
    /* MONITOR: stream 0's timer monitor at a frame */
    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(9));          /* MON, TIMER */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), !=, 0);
    g_assert_false(qtest_get_irq(q, 158));
    qtest_writel(q, b + 0x401c, 0xffffffff);
    g_assert_true(qtest_get_irq(q, 158));
    qtest_writel(q, b + 0x401c, 0);
    g_assert_false(qtest_get_irq(q, 158));
    qtest_quit(q);
}

/*
 * Stream monitor timer (TRM 12.7.1.3.8.11, Figure 12-532; sheet 075
 * STREAMn_TIMER COUNT "Number of clock cycles"): STREAMn_TIMER_IRQ (bit 8n)
 * comes
 * COUNT cycles after the frame (500 MHz in the model, a HW-VERIFY: 1 ms
 * is 500000), at the frame with COUNT 0, and not at all when TIMER_EN is
 * cleared while the count runs.  The source's first frame is 1/30 s
 * after START, then every 1/30 s.  Streams 1-3 keep their STREAMn_TIMER
 * register but their timer never runs (TRM 5.5.5.1, "Timer / Timer
 * Interrupt (Streams 1-3)" unsupported by the integration).
 */
static void test_monitor_timer(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);

    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    /* every stream n: STREAMn_TIMER 0x411c + 0x100n, its bit 8n */
    for (int n = 0; n < 4; n++) {
        uint64_t s = b + n * 0x100;

        qtest_writel(q, s + 0x411c, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, s + 0x411c), ==, 0x01ffffff);
        qtest_writel(q, s + 0x411c, 500000 * (n + 1));  /* (n + 1) ms */
        qtest_writel(q, s + 0x4110, BIT(15) | BIT(9));  /* MON, TIMER */
        qtest_writel(q, s + 0x4100, 1);                 /* START */
    }
    qtest_clock_step(q, 33333334);                      /* frame 1 */
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & 0x01010101, ==, 0);
    for (int n = 0; n < 4; n++) {                       /* stream 0 only */
        qtest_clock_step(q, 999000);                    /* 1 us short */
        g_assert_cmphex(qtest_readl(q, b + 0x4018) & 0x01010101, ==,
                        n ? BIT(0) : 0);
        qtest_clock_step(q, 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x4018) & 0x01010101, ==, BIT(0));
    }
    for (int n = 1; n < 4; n++) {                       /* streams 1-3 off */
        qtest_writel(q, b + n * 0x100 + 0x4110, 0);
    }
    qtest_writel(q, b + 0x4018, 0x01010101);            /* W1C */
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & 0x01010101, ==, 0);

    /* COUNT 0: at the frame itself (frame 2 at 66.67 ms) */
    qtest_writel(q, b + 0x411c, 0);
    qtest_clock_step(q, 29333333);                      /* frame 2 */
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, BIT(0));
    qtest_writel(q, b + 0x4018, BIT(0));

    /* TIMER_EN cleared while counting (frame 3 at 100 ms): no interrupt */
    qtest_writel(q, b + 0x411c, 500000);
    qtest_clock_step(q, 33333334);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);
    qtest_writel(q, b + 0x4110, BIT(15));
    qtest_clock_step(q, 2000000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);
    qtest_quit(q);
}

/*
 * ASF (sheet 075 ASF_INT_*; TRM Table 12-465): TEST sets the raw status,
 * STATUS is raw & ~MASK, SELECT picks CSI_FATAL (ESM0 200 + 2n) or
 * CSI_NONFATAL (201 + 2n), a write to either status clears both.
 */
static void test_asf(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);
#define RX_ESM(ev) (qtest_readl(q, 0x00700400ULL + ((ev) / 32) * 0x20) & \
                    BIT((ev) % 32))

    qtest_writel(q, b + 0x490c, BIT(3));
    g_assert_cmphex(qtest_readl(q, b + 0x4904), ==, BIT(3));
    g_assert_cmphex(qtest_readl(q, b + 0x4900), ==, 0);     /* masked */
    g_assert_false(RX_ESM(204));
    qtest_writel(q, b + 0x4908, 0x7f & ~BIT(3));
    g_assert_cmphex(qtest_readl(q, b + 0x4900), ==, BIT(3));
    g_assert_true(RX_ESM(204));
    g_assert_false(RX_ESM(205));
    qtest_writel(q, b + 0x4904, BIT(3));                    /* clear */
    g_assert_cmphex(qtest_readl(q, b + 0x4900), ==, 0);
    qtest_writel(q, b + 0x4910, 0);                         /* non-fatal */
    qtest_writel(q, b + 0x490c, BIT(3));
    g_assert_true(RX_ESM(205));
    qtest_writel(q, b + 0x4900, BIT(3));
    g_assert_cmphex(qtest_readl(q, b + 0x4904), ==, 0);
#undef RX_ESM
    qtest_quit(q);
}

/*
 * Frame capture control modes and the monitor masks (TRM 12.7.1.3.8.10,
 * 12.7.1.3.8.12; sheet 075 STREAMn_FCC_CFG/FCC_CTRL, MONITOR_IRQS(_MASK_CFG)):
 * Stop = 1 / Start = 1 starts and stops the output at frame 1 and ends the
 * stream; START/STOP 0 run free; FCC_START/FCC_STOP (bits 3, 4) set
 * MONITOR_IRQS whatever the mask and reach CSI_LEVEL (CSI_RX_IF0: GIC 154)
 * only where unmasked.  On stream 1 the frame count runs but the
 * line/byte and line-count-error interrupts (bits 9, 15) never set: TRM
 * 5.5.5.1 lists them (and FCC start/stop) as unsupported for streams 1-3.
 */
static void test_fcc_modes(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0), s1 = b + 0x100;

    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    /* stream 0: Stop = 1 / Start = 1, VC 0; the monitor on for the count */
    qtest_writel(q, b + 0x4120, (1 << 16) | 1);
    qtest_writel(q, b + 0x4124, 1);                     /* FCC_EN */
    qtest_writel(q, b + 0x4110, BIT(15));               /* FRAME_MON_EN */
    qtest_writel(q, b + 0x4100, 1);                     /* START */
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, BIT(31));
    qtest_clock_step(q, 33333334);                      /* frame 1 */
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0x18);
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 1);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, 0);
    g_assert_false(qtest_get_irq(q, 154));              /* masked (reset 0) */
    qtest_writel(q, b + 0x401c, 0x18);
    g_assert_true(qtest_get_irq(q, 154));
    qtest_writel(q, b + 0x4018, 0x18);                  /* W1C */
    g_assert_false(qtest_get_irq(q, 154));
    qtest_clock_step(q, 2 * 33333334);                  /* stream 0 ended */
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 1);

    /*
     * stream 1: FCC_EN with START/STOP 0 (free running), the line/byte
     * counter at line 1 byte 4 and FRAME_LENGTH 481 (> 480 lines)
     */
    qtest_writel(q, s1 + 0x4120, 0);
    qtest_writel(q, s1 + 0x4124, 1);
    qtest_writel(q, s1 + 0x4118, (1 << 16) | 4);
    qtest_writel(q, s1 + 0x4110, (481u << 16) | BIT(15) | BIT(4));
    qtest_writel(q, b + 0x401c, 0);
    qtest_writel(q, s1 + 0x4100, 1);
    for (int f = 2; f <= 4; f++) {
        qtest_clock_step(q, 33333334);
        g_assert_cmphex(qtest_readl(q, s1 + 0x4124) >> 16, ==, f);
        g_assert_cmphex(qtest_readl(q, s1 + 0x4104) & BIT(31), ==, BIT(31));
        g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
        g_assert_false(qtest_get_irq(q, 154));
    }
    qtest_writel(q, b + 0x401c, 0x82 << 8);             /* unmasked */
    g_assert_false(qtest_get_irq(q, 154));
    qtest_quit(q);
}

/*
 * CSI_RX_IF2 context 0 (thread 0x4980) paired with rchan 0, ring 16 of 16
 * entries all pointing at one TR descriptor (one type-1 TR, 4 rows of 64
 * bytes), @fdb of them given to the DMA, the link up.  RCHANRT PCNT
 * (0x400) then counts the frames the CSI_RX_IF outputs.
 */
#define RT_PCNT     (BC_RCHANRT + 0x400)
#define CSI_LINK    (BIT(16) | BIT(4) | BIT(12) | BIT(0))

static void dma_ring(QTestState *q, uint32_t fdb)
{
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 16, 0, 1));
    qtest_writel(q, d0, 3U << 30);                  /* TR desc, 1 TR */
    qtest_writel(q, d0 + 4, 1U << 24);              /* 32-byte records */
    qtest_writel(q, d0 + 0x20, 1);                  /* type 1 */
    qtest_writew(q, d0 + 0x24, 64);                 /* icnt0 */
    qtest_writew(q, d0 + 0x26, 4);                  /* icnt1 */
    qtest_writeq(q, d0 + 0x28, DDR + 0x10000);
    qtest_writel(q, d0 + 0x30, 128);                /* dim1 */
    for (int i = 0; i < 16; i++) {
        qtest_writeq(q, ring + 8 * i, d0);
    }
    if (fdb) {
        qtest_writel(q, rr + 0x10, fdb);            /* FDB */
    }
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER_RT_EN */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */
    /* routing as in test_frame: VC 0 DT 1Eh, pixel interface out of reset */
    /* DMACNTX0 EN, YUV422_MODE_CFG 11 (bytes as received, TI Linux UYVY) */
    qtest_writel(q, CSI(2) + 0x20, BIT(31) | (3U << 26) | 0x1e);
    qtest_writel(q, CSI(2) + 0x10, 1);              /* PIXEL_RESET off */
    phy_on(q, CSI(2));
    qtest_writel(q, CSI(2) + 0x4040, CSI_LINK);
}

/*
 * TRM 12.7.1.3.8.10: Stop = F / Start = 1 shows 14 live frames, Stop =
 * Start shows one frame (the stop frame is output only when it is the
 * start frame; HW-VERIFY in the model).  FCC_START and FCC_STOP at frames
 * 1 and 15, the stream ends at 15 (FRAME_COUNTER stays 15); the DMA got
 * frames 1-14 and nothing overflowed.  Then Stop = Start = 22, re-armed by
 * FCC_EN 0 -> 1: frame 22 alone.
 */
static void test_fcc_stop_frame(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);

    dma_ring(q, 16);
    qtest_writel(q, b + 0x4120, (0xf << 16) | 1);
    qtest_writel(q, b + 0x4124, 1);                     /* FCC_EN, VC 0 */
    qtest_writel(q, b + 0x4110, BIT(15));               /* FRAME_MON_EN */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, 14 * FRAME_NS + 1000);          /* frames 1-14 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 14);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(3));
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, BIT(31));
    qtest_clock_step(q, 6 * FRAME_NS);                  /* 15: stop */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 14);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(3) | BIT(4));
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 15);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x8500), ==, 0);    /* no overflow */
    qtest_writel(q, b + 0x4018, 0x18);

    qtest_writel(q, b + 0x4120, (22 << 16) | 22);
    qtest_writel(q, b + 0x4124, 0);
    qtest_writel(q, b + 0x4124, 1);                     /* re-arm */
    qtest_writel(q, b + 0x4100, 1);                     /* frames 16-... */
    qtest_clock_step(q, 6 * FRAME_NS + 1000);           /* 16-21 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 14);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    qtest_clock_step(q, 3 * FRAME_NS);                  /* 22 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 15);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(3) | BIT(4));
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 22);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, 0);
    qtest_quit(q);
}

/*
 * STREAMn_DATA_CFG (sheet 075; TRM 12.7.1.3.8.9, 12.7.1.3.8.13 "the
 * matching pixel data"): a stream whose VC_SELECT leaves out VC 0 sees
 * none of the source's frames (no monitor, no FCC, no output); one taking
 * VC 0 with only DT 0x2a enabled sees the frame (MONITOR_FRAME) and
 * outputs nothing; DT1 = 0x1e enabled as well: it outputs.
 */
static void test_data_cfg(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);

    dma_ring(q, 16);
    qtest_writel(q, b + 0x4110, BIT(15));               /* FRAME_MON_EN */
    qtest_writel(q, b + 0x4124, 1);                     /* FCC free run */
    qtest_writel(q, b + 0x4108, BIT(17));               /* VC 1 only */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS + 1000);               /* frame 1 */
    g_assert_cmphex(qtest_readl(q, b + 0x4114), ==, 0); /* MONITOR_FRAME */
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 0);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x8500), ==, 0);

    qtest_writel(q, b + 0x4100, 2);                     /* STOP */
    qtest_writel(q, b + 0x4108, BIT(16) | BIT(7) | 0x2a);   /* VC 0, RAW8 */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS);                      /* frame 2 */
    g_assert_cmphex(qtest_readl(q, b + 0x4114), ==, (1280 << 16) | 2);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 0);

    qtest_writel(q, b + 0x4100, 2);
    qtest_writel(q, b + 0x4108, BIT(16) | BIT(15) | (0x1e << 8) | BIT(7) |
                 0x2a);                                 /* + DT1 YUV422 */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS);                      /* frame 3 */
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 3);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 1);
    qtest_quit(q);
}

/*
 * PSI-L FIFO overflow (TRM 12.7.1.3.6.2, Table 12-463 CSI_LEVEL_0; sheet
 * 075 INTD STATUS_LEVEL/PULSE_FIFO_OVERFLOW): a frame the DMA does not
 * take (no free descriptor) sets INTD status bit 0 of both views, the
 * CSI_IRQ line (CSI_RX_IF2: GIC 160) follows the level enable; the next
 * frame with a descriptor arrives whole and overflows nothing.
 */
static void test_psil_overflow(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);

    dma_ring(q, 0);
    qtest_writel(q, b + 0x8100, BIT(0));                /* level enable */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS + 1000);               /* frame 1 */
    g_assert_cmphex(qtest_readl(q, BC_RCHANRT) & BIT(1), ==, BIT(1));
    g_assert_cmphex(qtest_readl(q, b + 0x8500), ==, BIT(0));
    g_assert_cmphex(qtest_readl(q, b + 0x8504), ==, BIT(0));
    g_assert_cmphex(qtest_readl(q, b + 0x8a80), ==, BIT(0));
    g_assert_true(qtest_get_irq(q, 160));
    qtest_writel(q, b + 0x8700, BIT(0));                /* status clear */
    qtest_writel(q, b + 0x8704, BIT(0));
    g_assert_false(qtest_get_irq(q, 160));

    qtest_writel(q, BC_RINGRT + 16 * 0x2000 + 0x10, 1); /* FDB +1 */
    qtest_clock_step(q, FRAME_NS);                      /* frame 2 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 1);
    g_assert_cmpuint(qtest_readl(q, BC_RCHANRT + 0x408), ==, 256);
    g_assert_cmphex(qtest_readl(q, b + 0x8500), ==, 0);
    g_assert_false(qtest_get_irq(q, 160));
    qtest_quit(q);
}

/*
 * Soft resets (TRM 12.7.1.3.2, 12.7.1.3.8.5; sheet 075 STREAMn_CTRL
 * SOFT_RST, SOFT_RESET): the stream soft reset clears the FIFO's peak
 * fill level (MODE kept), puts the frame capture counter back to waiting
 * for FRAME_COUNT_START and drops a monitor timer count in progress; the
 * PROTOCOL soft reset clears the protocol state (INTEGRATION_DEBUG), the
 * FRONT one leaves it.
 */
static void test_soft_resets(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);

    phy_on(q, b);
    qtest_writel(q, b + 0x4040, CSI_LINK);
    qtest_writel(q, b + 0x4128, 0x1000);                /* FIFO MODE 1 */
    qtest_writel(q, b + 0x4120, 2);                     /* START = 2 */
    qtest_writel(q, b + 0x4124, 1);                     /* FCC_EN */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS + 1000);               /* frame 1 */
    g_assert_cmphex(qtest_readl(q, b + 0x4128), ==, 0x1000 | 320);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4060), ==, 0x10010001);
    qtest_clock_step(q, FRAME_NS);                      /* frame 2 */
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(3));
    qtest_writel(q, b + 0x4018, BIT(3));

    qtest_writel(q, b + 0x4100, BIT(4));                /* SOFT_RST */
    g_assert_cmphex(qtest_readl(q, b + 0x4104), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4128), ==, 0x1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4120), ==, 2);    /* cfg kept */
    qtest_writel(q, b + 0x4120, 4);                     /* START = 4 */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS);                      /* frame 3 */
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    qtest_clock_step(q, FRAME_NS);                      /* frame 4 */
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(3));
    qtest_writel(q, b + 0x4018, BIT(3));

    /* a timer count (1 ms) dropped by SOFT_RST 0.5 ms into it */
    qtest_writel(q, b + 0x411c, 500000);
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(9));      /* MON, TIMER */
    qtest_clock_step(q, FRAME_NS);                      /* frame 5 */
    qtest_clock_step(q, 500000);
    qtest_writel(q, b + 0x4100, BIT(4));
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);

    /* FRONT keeps the protocol state, PROTOCOL clears it */
    g_assert_cmphex(qtest_readl(q, b + 0x4060), ==, 0x10010005);
    qtest_writel(q, b + 0x4004, 1);
    g_assert_cmphex(qtest_readl(q, b + 0x4060), ==, 0x10010005);
    qtest_writel(q, b + 0x4004, 2);
    g_assert_cmphex(qtest_readl(q, b + 0x4060), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4004), ==, 0);
    qtest_quit(q);
}

static void inject(QTestState *q, int n, uint32_t err)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/csi-rx-if%d", n);

    qobject_unref(qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': %s, 'property': 'inject-error', "
                            "'value': %u } }", path, err));
}

/*
 * Packet errors and the error bypass (TRM 12.7.1.3.8.6-8; sheet 075
 * ERROR_IRQS, ERROR_BYPASS_CFG, ERROR_DEBUG): the model's sensor sends one
 * bad first line packet (property inject-error).  No bypass: a payload
 * CRC, header ECC or reserved-DT (Data ID) error drops the frame and stops
 * the stream; CRC/Data ID bypass: the frame goes out, the stream runs on;
 * ECC bypass: that frame is dropped, the next one goes out; a corrected
 * ECC error stops nothing.  ERROR_DEBUG holds WC 1280, VC 0 and the DT;
 * the error line (CSI_RX_IF2: CSI_ERR_IRQ GIC 161) follows the mask.
 */
static void test_error_bypass(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);
    uint32_t pcnt = 0;
    static const struct {
        uint32_t err, bypass;
        bool runs, out;
        uint32_t dt;
    } c[] = {
        { BIT(4), 0, false, false, 0x1e },          /* CRC */
        { BIT(4), BIT(0), true, true, 0x1e },
        { BIT(5), 0x5, false, false, 0x1e },        /* ECC, no ECC bypass */
        { BIT(5), BIT(1), true, false, 0x1e },
        { BIT(7), 0x3, false, false, 0x38 },        /* Data ID */
        { BIT(7), BIT(2), true, true, 0x38 },
        { BIT(6), 0, true, true, 0x38 },            /* corrected ECC */
    };

    dma_ring(q, 16);
    qtest_writel(q, b + 0x402c, 0xf0);                  /* error mask */
    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        qtest_writel(q, b + 0x4010, c[i].bypass);
        g_assert_cmphex(qtest_readl(q, b + 0x4010), ==, c[i].bypass);
        inject(q, 2, c[i].err);
        qtest_writel(q, b + 0x4100, 1);
        qtest_clock_step(q, FRAME_NS + 1000);
        pcnt += c[i].out;
        g_assert_cmphex(qtest_readl(q, b + 0x4028), ==, c[i].err);
        g_assert_true(qtest_get_irq(q, 161));
        g_assert_cmphex(qtest_readl(q, b + 0x4074), ==,
                        (1280u << 16) | c[i].dt);
        g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==,
                        c[i].runs ? BIT(31) : 0);
        g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, pcnt);
        qtest_writel(q, b + 0x4028, 0xffffffff);        /* W1C */
        g_assert_false(qtest_get_irq(q, 161));
        if (c[i].runs) {
            /* the next, good frame goes out */
            qtest_clock_step(q, FRAME_NS);
            g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, ++pcnt);
            g_assert_cmphex(qtest_readl(q, b + 0x4028), ==, 0);
            qtest_writel(q, b + 0x4100, 2);             /* STOP */
        }
    }

    /*
     * 12.7.1.3.8.8: after an ECC error the stream soft reset and START
     * restart the stream at the next frame start
     */
    qtest_writel(q, b + 0x4010, 0);
    inject(q, 2, BIT(5));
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS + 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, 0);
    qtest_writel(q, b + 0x4100, BIT(4));
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, BIT(31));
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, pcnt + 1);
    qtest_quit(q);
}

/*
 * The stream monitor's enables and VC fields (TRM 12.7.1.3.8.10-12: set
 * FRAME_MON_EN and FRAME_MON_VC, and the timer's and line/byte counter's
 * own enable and VC; "all the Virtual Channel fields ... set to the
 * correct VC"): the FCC frame counter reads back only with the monitor
 * on; a wrong FRAME_MON_VC, TIMER_VC or LB_VC gives no event; TIMER_EOF
 * counts from the frame end (FS + 30476190 ns in the model, 480 of 525
 * lines), COUNT 0 then fires at the frame end.
 */
static void test_monitor_vc(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);
    const int64_t eof = FRAME_NS * 480 / 525;
    int64_t t0, now;

    phy_on(q, b);
    qtest_writel(q, b + 0x4040, CSI_LINK);
    qtest_writel(q, b + 0x4124, 1);                     /* FCC_EN */
    qtest_writel(q, b + 0x4118, 0);                     /* LB: line 0 */
    qtest_writel(q, b + 0x411c, 0);                     /* TIMER 0 */
    t0 = qtest_clock_step(q, 1);
    qtest_writel(q, b + 0x4100, 1);
    now = qtest_clock_step(q, FRAME_NS + 1000);         /* frame 1 */
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4114), ==, 0);

    /* FRAME_MON_VC 1: nothing; then TIMER_VC and LB_VC 1: nothing */
    qtest_writel(q, b + 0x4110, BIT(15) | (1 << 11) | BIT(9) | BIT(4));
    now = qtest_clock_step(q, t0 + 2 * FRAME_NS + 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(9) | (1 << 5) | BIT(4) | 1);
    now = qtest_clock_step(q, t0 + 3 * FRAME_NS + 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4124) >> 16, ==, 3);
    g_assert_cmphex(qtest_readl(q, b + 0x4114), ==, (1280 << 16) | 3);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    /* all VCs 0: timer (COUNT 0, from SOF) and line/byte at the frame */
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(9) | BIT(4));
    now = qtest_clock_step(q, t0 + 4 * FRAME_NS + 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(0) | BIT(1));
    qtest_writel(q, b + 0x4018, 0xff);

    /* TIMER_EOF, COUNT 1 ms: due at frame 5 + eof + 1 ms */
    qtest_writel(q, b + 0x411c, 500000);
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(10) | BIT(9));
    now = qtest_clock_step(q, t0 + 5 * FRAME_NS + 1000000 + 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);    /* not from SOF */
    now = qtest_clock_step(q, t0 + 5 * FRAME_NS + eof + 1000000 - 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    now = qtest_clock_step(q, 2000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(0));
    qtest_writel(q, b + 0x4018, BIT(0));
    /* TIMER_EOF, COUNT 0: at frame 6's end, not at its start */
    qtest_writel(q, b + 0x411c, 0);
    now = qtest_clock_step(q, t0 + 6 * FRAME_NS + 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, 0);
    now = qtest_clock_step(q, t0 + 6 * FRAME_NS + eof + 1000 - now);
    g_assert_cmphex(qtest_readl(q, b + 0x4018), ==, BIT(0));
    qtest_quit(q);
}

/* The INTD's pulse side and both vectors (CSI_RX_IF0: CSI_IRQ GIC 152). */
static void test_intd_pulse(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);

    qtest_writel(q, b + 0x8104, BIT(4) | BIT(2));           /* EN set */
    g_assert_cmphex(qtest_readl(q, b + 0x8304), ==, BIT(4) | BIT(2));
    qtest_writel(q, b + 0x8504, BIT(4) | BIT(1));           /* ST set */
    g_assert_cmphex(qtest_readl(q, b + 0x8704), ==, BIT(4) | BIT(1));
    g_assert_cmphex(qtest_readl(q, b + 0x8a84), ==, BIT(4));
    g_assert_cmphex(qtest_readl(q, b + 0x8a80), ==, 0);
    g_assert_true(qtest_get_irq(q, 152));
    qtest_writel(q, b + 0x8304, BIT(4));                    /* EN clear */
    g_assert_cmphex(qtest_readl(q, b + 0x8104), ==, BIT(2));
    g_assert_cmphex(qtest_readl(q, b + 0x8a84), ==, 0);
    g_assert_false(qtest_get_irq(q, 152));
    qtest_writel(q, b + 0x8704, BIT(4) | BIT(1));           /* ST clear */
    g_assert_cmphex(qtest_readl(q, b + 0x8504), ==, 0);
    /* level side: vector = status & enable */
    qtest_writel(q, b + 0x8100, BIT(0));
    qtest_writel(q, b + 0x8500, BIT(0) | BIT(3));
    g_assert_cmphex(qtest_readl(q, b + 0x8a80), ==, BIT(0));
    g_assert_true(qtest_get_irq(q, 152));
    qtest_writel(q, b + 0x8300, BIT(0));
    g_assert_cmphex(qtest_readl(q, b + 0x8a80), ==, 0);
    g_assert_false(qtest_get_irq(q, 152));
    qtest_quit(q);
}

/*
 * The BCDMA CSI tchans' TR events (hw/misc/ti-j784s4-bcdma-csi.c
 * bc_tx_tr_event(); TRM 10.1.3.24 Tables 10-94/10-95, TR flags Table
 * 10-52 EVENT_SIZE and Table 10-64, Table 10-65 SUPR_EVT): tchan 1
 * paired with CSI_TX_IF0 thread 0xc901, its data event (unmapped index
 * 0x801) mapped by RM_IRQ_SET to INTA VINT 56 bit 0.  One type 1 TR of
 * 4 rows of 64 bytes, TRIGGER0 global trigger 0 per ICNT1 decrement, so
 * each TCHANRT_SWTRIG moves one row:
 *  - EVENT_SIZE 1: an event at each row (each ICNT1 decrement);
 *  - EVENT_SIZE 0: one event, when the TR is complete;
 *  - SUPR_EVT: none; a TR answered 03h (ICNT0 0): none.
 */
static void bctx_wait(QTestState *q, uint64_t addr, uint32_t want)
{
    for (int i = 0; i < 500 && qtest_readl(q, addr) != want; i++) {
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(q, addr), ==, want);
}

static void bctx_settle(QTestState *q)
{
    g_usleep(20000);
    qtest_readl(q, BC_GCFG);
}

static void test_bcdma_tx_events(void)
{
    QTestState *q = start();
    uint64_t rt = 0x35c00000ULL + 0x1000, rr = BC_RINGRT + 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;
    uint64_t st = INTA_VINT(56) + 0x10, clr = INTA_VINT(56) + 0x18;
    uint32_t trig = 1 | (1 << 8) | (0 << 10);   /* type 1, ICNT1 trigger */
    uint32_t push = 0, bcnt = 0;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x2001, 0xc901));
    g_assert_true(event_map(q, true, 0x801, 56, 130));
    qtest_writel(q, BC_RING + 0x100 + 0x40, (uint32_t)ring);
    qtest_writel(q, BC_RING + 0x100 + 0x48, 8);
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER8 ENABLE */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */

    for (int pass = 0; pass < 2; pass++) {
        uint32_t evsz = pass ? 0 : 1;

        qtest_writel(q, d, 3U << 30);               /* TR desc, 1 TR */
        qtest_writel(q, d + 4, 1U << 24);           /* 32-byte records */
        qtest_writel(q, d + 0x20, trig | (evsz << 6));
        qtest_writew(q, d + 0x24, 64);              /* icnt0 */
        qtest_writew(q, d + 0x26, 4);               /* icnt1 */
        qtest_writeq(q, d + 0x28, src);
        qtest_writel(q, d + 0x30, 64);              /* dim1 */
        qtest_writel(q, d + 0x40, 0xffffffff);
        qtest_writeq(q, ring + 8 * (push++ % 8), d);
        qtest_writel(q, rr + 0x10, 1);              /* FDB */
        bctx_settle(q);
        g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, bcnt);
        g_assert_cmphex(qtest_readl(q, st) & 1, ==, 0);
        for (int row = 0; row < 4; row++) {
            qtest_writel(q, rt + 0x8, 1);           /* SWTRIG: one row */
            bcnt += 64;
            bctx_wait(q, rt + 0x408, bcnt);
            if (row == 3) {
                bctx_wait(q, rr + 0x1018, 1);       /* ROCC */
            }
            g_assert_cmphex(qtest_readl(q, st) & 1, ==,
                            (evsz || row == 3) ? 1 : 0);
            qtest_writel(q, clr, 1);
        }
        g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
        qtest_writel(q, rr + 0x1010, 0xff);         /* RDB: pop */
    }

    /* SUPR_EVT (CSF bit 2, flags bit 26): no event at all */
    qtest_writel(q, d + 0x20, 1 | (1 << 6) | (1U << 26));
    qtest_writel(q, d + 0x40, 0xffffffff);
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);
    bctx_wait(q, rr + 0x1018, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, bcnt + 256);
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 0);
    qtest_writel(q, rr + 0x1010, 0xff);

    /* ICNT0 0: response 03h, no data, no event */
    qtest_writel(q, d + 0x20, 1);
    qtest_writew(q, d + 0x24, 0);
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);
    bctx_wait(q, rr + 0x1018, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0x03);
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 0);

    /* without SUPR_EVT the same TR's completion event comes */
    qtest_writel(q, rt, 1U << 31);                  /* TX_ERROR clear */
    qtest_writel(q, rr + 0x1010, 0xff);
    qtest_writew(q, d + 0x24, 64);
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);
    bctx_wait(q, rr + 0x1018, 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 1);
    qtest_quit(q);
}

/*
 * A tchan's completions and teardowns (TRM 10.1.3.27 graceful and forced
 * Tx teardown, 10.1.3.28 Tx completion; hw/misc/ti-j784s4-bcdma-csi.c
 * bc_ring_events(), bc_tx_teardown(), bc_tdown_complete()): tchan 1
 * paired with CSI_TX_IF0 thread 0xc901, its ring event (unmapped index
 * 0xa01) mapped by RM_IRQ_SET to INTA VINT 57 bit 0.
 *  - queued work starts the transmit: a type 1 TR of 4 rows of 64 bytes,
 *    no trigger, runs once its pointer is rung in; the completion goes to
 *    the reverse ring, PCNT 1, BCNT and SBCNT 256;
 *  - the reverse ring's up event sets the INTA status bit; popping the
 *    completion (ROCC 0) sends the down event, which clears it;
 *  - a graceful teardown resets the channel's counters to 0 and puts the
 *    teardown marker on the reverse ring;
 *  - a forced teardown with a descriptor part done (one row of four, its
 *    TR waiting for a trigger) returns that descriptor and resets the
 *    counters too.
 */
static void test_bcdma_tx_tdown(void)
{
    QTestState *q = start();
    uint64_t rt = 0x35c00000ULL + 0x1000, rr = BC_RINGRT + 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, src = DDR + 0x10000;
    uint64_t st = INTA_VINT(57) + 0x10;
    uint32_t push = 0;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x2001, 0xc901));
    g_assert_true(event_map(q, true, 0xa01, 57, 131));
    qtest_writel(q, BC_RING + 0x100 + 0x40, (uint32_t)ring);
    qtest_writel(q, BC_RING + 0x100 + 0x48, 8);
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER8 ENABLE */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */

    qtest_writel(q, d, 3U << 30);                   /* TR desc, 1 TR */
    qtest_writel(q, d + 4, 1U << 24);               /* 32-byte records */
    qtest_writel(q, d + 0x20, 1);                   /* type 1, no trigger */
    qtest_writew(q, d + 0x24, 64);                  /* icnt0 */
    qtest_writew(q, d + 0x26, 4);                   /* icnt1 */
    qtest_writeq(q, d + 0x28, src);
    qtest_writel(q, d + 0x30, 64);                  /* dim1 */
    qtest_writel(q, d + 0x40, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 0);
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);                  /* FDB */
    bctx_wait(q, rr + 0x1018, 1);                   /* ROCC */
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);     /* PCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 256);   /* BCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x410), ==, 256);   /* SBCNT */
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 1);         /* up event */
    qtest_writel(q, rr + 0x1010, 0xff);             /* RDB: pop */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 0);         /* down event */

    /* graceful teardown, nothing held: counters reset, marker */
    qtest_writel(q, rt, (1U << 31) | (1U << 30));
    bctx_wait(q, rr + 0x1018, 1U << 31);
    g_assert_cmphex(qtest_readl(q, rt) & (1U << 31), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x410), ==, 0);
    qtest_writel(q, rr + 0x1010, 1U << 31);         /* TDOWN_ACK */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);

    /* forced teardown of a descriptor part done */
    qtest_writel(q, rt, 1U << 31);
    qtest_writel(q, d + 0x20, 1 | (1 << 8));        /* trigger 0, ICNT1 */
    qtest_writel(q, d + 0x40, 0xffffffff);
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);
    bctx_settle(q);
    qtest_writel(q, rt + 0x8, 1);                   /* SWTRIG: one row */
    bctx_wait(q, rt + 0x408, 64);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x410), ==, 64);
    qtest_writel(q, rt, (1U << 31) | (1U << 28));   /* EN | FTDOWN */
    bctx_wait(q, rr + 0x1018, (1U << 31) | 1);
    g_assert_cmphex(qtest_readl(q, rt) & (1U << 31), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x410), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, st) & 1, ==, 1);
    qtest_quit(q);
}

/*
 * A tchan's TX_PAUSE and a graceful teardown's end of fetching (TRM
 * 10.1.3.26 Tx pause, 10.1.3.27 graceful teardown; hw/misc/
 * ti-j784s4-bcdma-csi.c bc_tx_chan_run(), bc_tx_teardown()): tchan 1
 * paired with CSI_TX_IF0 thread 0xc901.
 *  - TCHANRT_CTL PAUSE (bit 29) takes the channel out of arbitration: a
 *    descriptor rung in stays on the forward ring (FOCC 1), nothing is
 *    sent; clearing PAUSE puts the channel back and the descriptor runs;
 *  - paused part-way through a TR waiting for triggers, a trigger moves
 *    no data until PAUSE clears;
 *  - a graceful teardown (TDOWN with EN) while a descriptor is held lets
 *    it finish, then completes, and fetches no further descriptor: the
 *    one queued behind it stays on the forward ring, its TR unrun.
 */
static void test_bcdma_tx_pause(void)
{
    QTestState *q = start();
    uint64_t rt = 0x35c00000ULL + 0x1000, rr = BC_RINGRT + 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, d2 = DDR + 0x3000;
    uint64_t src = DDR + 0x10000;
    uint32_t push = 0;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x2001, 0xc901));
    qtest_writel(q, BC_RING + 0x100 + 0x40, (uint32_t)ring);
    qtest_writel(q, BC_RING + 0x100 + 0x48, 8);
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER8 ENABLE */
    qtest_writel(q, rt, (1U << 31) | (1U << 29));   /* CTL EN | PAUSE */
    g_assert_cmphex(qtest_readl(q, rt), ==, (1U << 31) | (1U << 29));

    for (int i = 0; i < 2; i++) {
        uint64_t x = i ? d2 : d;

        qtest_writel(q, x, 3U << 30);               /* TR desc, 1 TR */
        qtest_writel(q, x + 4, 1U << 24);           /* 32-byte records */
        qtest_writel(q, x + 0x20, 1);               /* type 1, no trigger */
        qtest_writew(q, x + 0x24, 64);              /* icnt0 */
        qtest_writew(q, x + 0x26, 4);               /* icnt1 */
        qtest_writeq(q, x + 0x28, src);
        qtest_writel(q, x + 0x30, 64);              /* dim1 */
        qtest_writel(q, x + 0x40, 0xffffffff);
    }

    /* paused: the descriptor waits on the forward ring */
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);                  /* FDB */
    bctx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);     /* BCNT */
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0xffffffff);
    qtest_writel(q, rt, 1U << 31);                  /* PAUSE cleared */
    bctx_wait(q, rr + 0x1018, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 256);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    qtest_writel(q, rr + 0x1010, 0xff);             /* RDB: pop */

    /* paused part-way: a trigger moves nothing until PAUSE clears */
    qtest_writel(q, d + 0x20, 1 | (1 << 8));        /* trigger 0, ICNT1 */
    qtest_writel(q, d + 0x40, 0xffffffff);
    qtest_writeq(q, ring + 8 * (push++ % 8), d);
    qtest_writel(q, rr + 0x10, 1);
    bctx_settle(q);
    qtest_writel(q, rt + 0x8, 1);                   /* SWTRIG: one row */
    bctx_wait(q, rt + 0x408, 256 + 64);
    qtest_writel(q, rt, (1U << 31) | (1U << 29));   /* PAUSE */
    qtest_writel(q, rt + 0x8, 1);
    bctx_settle(q);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 256 + 64);
    qtest_writel(q, rt, 1U << 31);                  /* PAUSE cleared */
    bctx_wait(q, rt + 0x408, 256 + 128);

    /* graceful teardown with it held: it finishes, the next is not fetched */
    qtest_writeq(q, ring + 8 * (push++ % 8), d2);
    qtest_writel(q, rr + 0x10, 1);
    bctx_settle(q);
    /* the held descriptor counts until it is returned: d and d2 */
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 2);
    qtest_writel(q, rt, (1U << 31) | (1U << 30));   /* EN | TDOWN */
    bctx_settle(q);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt) & (1U << 31), ==, 1U << 31);
    qtest_writel(q, rt + 0x8, 1);
    bctx_wait(q, rt + 0x408, 256 + 192);
    qtest_writel(q, rt + 0x8, 1);
    bctx_wait(q, rr + 0x1018, (1U << 31) | 1);
    g_assert_cmphex(qtest_readl(q, d + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt) & (1U << 31), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);     /* PCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* d2 stays */
    g_assert_cmphex(qtest_readl(q, d2 + 0x40), ==, 0xffffffff);
    qtest_quit(q);
}

/*
 * The link (sheet 075 STATIC_CFG, DPHY_LANE_CONTROL; cdns-csi2rx.c:374-406):
 * packets arrive only while the clock lane and the physical lanes of the
 * LANE_NB logical lanes (DLn_MAP 1-4) are enabled and out of reset.
 */
static void test_link_lanes(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);
    /* CL and physical lane 0 */
    uint32_t pl0 = BIT(16) | BIT(4) | BIT(12) | BIT(0);
    /* CL and physical lanes 2, 3 */
    uint32_t pl23 = BIT(16) | BIT(4) | BIT(14) | BIT(15) | BIT(2) | BIT(3);

    qtest_writel(q, b + 0x4100, 1);                     /* STREAM0 START */
    /* reset STATIC_CFG: 1 lane, logical 0 on physical lane 0 (map 1) */
    phy_on(q, b);
    qtest_writel(q, b + 0x4040, pl0);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 3);
    /* 2 lanes, logical 0/1 on physical 2/3 (map 3, 4) */
    qtest_writel(q, b + 0x4008, 0x12430200);
    g_assert_cmphex(qtest_readl(q, b + 0x4008), ==, 0x12430200);
    qtest_writel(q, b + 0x4020, 0x7fff);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 0);
    qtest_writel(q, b + 0x4040, pl23 & ~BIT(15));       /* lane 3 in reset */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 0);
    qtest_writel(q, b + 0x4040, pl23);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 3);
    /* LANE_NB 0, and a map of 0: no link */
    qtest_writel(q, b + 0x4040, 0x1f01f);
    qtest_writel(q, b + 0x4008, 0x43210000);
    qtest_writel(q, b + 0x4020, 0x7fff);
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 0);
    qtest_writel(q, b + 0x4008, 0x43200100);            /* DL0_MAP 0 */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 0);
    qtest_writel(q, b + 0x4008, 0x43210400);            /* 4 lanes */
    qtest_clock_step(q, 40 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4020) & 3, ==, 3);
    qtest_quit(q);
}

/* Step 1 ms at a time until the next frame's packets (INFO_IRQS SP_RCVD). */
static void step_to_frame(QTestState *q, uint64_t b)
{
    int ms;

    qtest_writel(q, b + 0x4020, 0x7fff);
    for (ms = 0; ms < 50 && !(qtest_readl(q, b + 0x4020) & 1); ms++) {
        qtest_clock_step(q, 1000 * 1000);
    }
    g_assert_cmpint(ms, <, 50);
}

/*
 * The stream monitor timer (sheet 075 STREAMn_TIMER, MONITOR_CTRL
 * TIMER_EN; TRM 12.7.1.3.8.11): STREAM0_TIMER_IRQ (MONITOR_IRQS bit 0)
 * COUNT cycles of the 500 MHz core clock after the frame; a COUNT longer
 * than the frame period never fires; clearing TIMER_EN drops a pending
 * count.  Stream 0: streams 1-3 have no timer (TRM 5.5.5.1).
 */
static void test_mon_timer(void)
{
    QTestState *q = start();
    uint64_t b = CSI(1);

    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, b + 0x411c, 5000000);               /* 10 ms */
    g_assert_cmphex(qtest_readl(q, b + 0x411c), ==, 5000000);
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(9));      /* MON, TIMER, VC 0 */
    qtest_writel(q, b + 0x4100, 1);                     /* STREAM0 START */
    step_to_frame(q, b);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);
    qtest_clock_step(q, 10 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, BIT(0));
    qtest_writel(q, b + 0x4018, BIT(0));                /* W1C */
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);
    /* 0x1ffffff cycles (67 ms): restarted by every frame, never fires */
    qtest_writel(q, b + 0x411c, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + 0x411c), ==, 0x1ffffff);
    qtest_clock_step(q, 200 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);
    /* TIMER_EN cleared after the frame: the 10 ms count is dropped */
    qtest_writel(q, b + 0x411c, 5000000);
    step_to_frame(q, b);
    qtest_writel(q, b + 0x4110, BIT(15));
    qtest_clock_step(q, 15 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, 0);
    /* COUNT 0: at the frame */
    qtest_writel(q, b + 0x411c, 0);
    qtest_writel(q, b + 0x4110, BIT(15) | BIT(9));
    step_to_frame(q, b);
    g_assert_cmphex(qtest_readl(q, b + 0x4018) & BIT(0), ==, BIT(0));
    qtest_quit(q);
}

/*
 * Stream errors (TRM 12.7.1.3.8.6-7; sheet 075 ERROR_IRQS, ERROR_DEBUG,
 * ERROR_BYPASS_CFG), from the frame source's error-inject property: the
 * error's ERROR_IRQS bit, the packet's WC/VC/DT in ERROR_DEBUG, and the
 * stream stopped unless the error kind's bypass bit keeps it (an ECC
 * error with bypass drops the frame but keeps the stream).
 */
static void error_case(uint32_t inj, uint32_t bypass, uint32_t irqbit,
                       uint32_t debug, bool stops)
{
    g_autofree char *args = g_strdup_printf(
        "-machine j784s4-evm -global ti-j784s4-csi2rx.error-inject=%u", inj);
    QTestState *q = qtest_init(args);
    uint64_t b = CSI(0);

    qtest_irq_intercept_in(q, GIC_PATH);
    g_assert_cmphex(qtest_readl(q, b + 0x4010), ==, 0);
    qtest_writel(q, b + 0x4010, bypass);
    g_assert_cmphex(qtest_readl(q, b + 0x4010), ==, bypass);
    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, b + 0x4100, 1);                     /* STREAM0 START */
    step_to_frame(q, b);
    g_assert_cmphex(qtest_readl(q, b + 0x4028), ==, irqbit);
    g_assert_cmphex(qtest_readl(q, b + 0x4074), ==, debug);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==,
                    stops ? 0 : BIT(31));
    g_assert_false(qtest_get_irq(q, 153));              /* CSI_ERR_IRQ */
    qtest_writel(q, b + 0x402c, irqbit);
    g_assert_true(qtest_get_irq(q, 153));
    qtest_writel(q, b + 0x4028, irqbit);                /* W1C */
    g_assert_false(qtest_get_irq(q, 153));
    qtest_writel(q, b + 0x4074, 0xffffffff);            /* ERROR_DEBUG: R */
    g_assert_cmphex(qtest_readl(q, b + 0x4074), ==, debug);
    qtest_quit(q);
}

static void test_errors(void)
{
    /* WC 1280 (500h) of the YUV422 line, VC 0, DT 1Eh or reserved 38h */
    error_case(1, 0, BIT(4), 0x0500001e, true);         /* CRC */
    error_case(1, 1, BIT(4), 0x0500001e, false);        /* CRC bypassed */
    error_case(1, 6, BIT(4), 0x0500001e, true);         /* other bypass */
    error_case(2, 0, BIT(5), 0x0500001e, true);         /* header ECC */
    error_case(2, 2, BIT(5), 0x0500001e, false);
    error_case(4, 0, BIT(7), 0x05000038, true);         /* Data ID */
    error_case(4, 4, BIT(7), 0x05000038, false);
    /*
     * The faults that only raise their flag (HW-VERIFY in the model):
     * ERROR_DEBUG kept at 0, the stream runs on
     */
    error_case(16, 0, BIT(6), 0, false);                /* corrected ECC */
    error_case(32, 0, BIT(9), 0, false);                /* SP invalid */
    error_case(64, 0, BIT(10), 0, false);               /* LP no payload */
    error_case(128, 0, BIT(11), 0, false);              /* truncated LP */
    error_case(256, 0, BIT(12), 0, false);              /* truncated hdr */
    error_case(512, 0, BIT(16) | BIT(0), 0, false);     /* FIFO overflows */
}

/*
 * Stream errors and the DMA (TRM 12.7.1.3.8.6-7): CSI_RX_IF2 context 0
 * captured as in test_frame, the frame source faulty (error-inject).
 * Without bypass a CRC, header ECC or reserved-DT error drops the frame
 * and stops the stream; with its ERROR_BYPASS_CFG bit a CRC or DT error
 * passes the frame on, an ECC error drops it and the stream runs on.  The
 * flag-only faults (bits 4-9) pass the frame on.
 */
static void error_dma_case(uint32_t inj, uint32_t bypass, bool delivered,
                           bool runs)
{
    g_autofree char *args = g_strdup_printf(
        "-machine j784s4-evm -global ti-j784s4-csi2rx.error-inject=%u", inj);
    QTestState *q = qtest_init(args);
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, buf = DDR + 0x10000;

    while (qtest_readl(q, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(q, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(psil(q, true, 0x4980, 0xa000));
    g_assert_true(ring_cfg(q, 16, ring, 8, 0, 1));
    qtest_writel(q, d, 3U << 30);                   /* TR desc, 1 TR */
    qtest_writel(q, d + 4, 1U << 24);               /* 32-byte records */
    qtest_writel(q, d + 0x20, 1);                   /* type 1 */
    qtest_writew(q, d + 0x24, 64);                  /* icnt0 */
    qtest_writew(q, d + 0x26, 4);                   /* icnt1 */
    qtest_writeq(q, d + 0x28, buf);
    qtest_writel(q, d + 0x30, 128);                 /* dim1 */
    qtest_writel(q, d + 0x40, 0xffffffff);          /* TR response */
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);                  /* FDB: one desc */
    qtest_writel(q, rt + 0x220, 1U << 31);          /* PEER_RT_EN */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */
    qtest_writel(q, CSI(2) + 0x4010, bypass);
    /* DMACNTX0 VC 0 DT 1Eh, YUV422_MODE_CFG 11 (bytes as received) */
    qtest_writel(q, CSI(2) + 0x20, BIT(31) | (3U << 26) | 0x1e);
    qtest_writel(q, CSI(2) + 0x10, 1);              /* PIXEL_RESET off */
    phy_on(q, CSI(2));
    qtest_writel(q, CSI(2) + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, CSI(2) + 0x4100, 1);            /* STREAM0 START */
    step_to_frame(q, CSI(2));
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, delivered);     /* PCNT */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, delivered);    /* ROCC */
    g_assert_cmphex(qtest_readb(q, buf), ==, delivered ? 0x80 : 0);
    g_assert_cmphex(qtest_readl(q, CSI(2) + 0x4104) & BIT(31), ==,
                    runs ? BIT(31) : 0);
    qtest_quit(q);
}

static void test_errors_dma(void)
{
    error_dma_case(0, 0, true, true);                   /* no error */
    error_dma_case(1, 0, false, false);                 /* CRC */
    error_dma_case(1, 1, true, true);                   /* CRC bypassed */
    error_dma_case(2, 0, false, false);                 /* header ECC */
    error_dma_case(2, 2, false, true);                  /* ECC bypassed */
    error_dma_case(4, 0, false, false);                 /* reserved DT */
    error_dma_case(4, 4, true, true);                   /* DT bypassed */
    error_dma_case(0x3f0, 0, true, true);               /* flag-only */
}

/*
 * INFO_IRQS events with no stream behind them (sheet 075 INFO_IRQS), from
 * the frame source (error-inject bit 10: ULPS entry and exit, a deskew,
 * non-zero ECC spares, a generic short packet): SLEEP, WAKEUP,
 * ECC_SPARES_NONZERO, DESKEW_ENTRY, SP_GENERIC_RCVD beside SP_RCVD and
 * LP_RCVD; INFO_IRQS_MASK_CFG gates CSI_IRQ (GIC SPI 152); W1C; no error,
 * the stream runs on.
 */
static void test_info_events(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global ti-j784s4-csi2rx.error-inject=1024");
    uint64_t b = CSI(0);

    qtest_irq_intercept_in(q, GIC_PATH);
    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, b + 0x4100, 1);
    step_to_frame(q, b);
    g_assert_cmphex(qtest_readl(q, b + 0x4020), ==, 0x7f);
    g_assert_cmphex(qtest_readl(q, b + 0x4028), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, BIT(31));
    g_assert_false(qtest_get_irq(q, 152));
    qtest_writel(q, b + 0x4024, 0x7c);
    g_assert_true(qtest_get_irq(q, 152));
    qtest_writel(q, b + 0x4020, 0x7c);                  /* W1C */
    g_assert_cmphex(qtest_readl(q, b + 0x4020), ==, 0x3);
    g_assert_false(qtest_get_irq(q, 152));
    qtest_quit(q);
}

/*
 * CSI_RX_IF1's three lines (0 CSI_IRQ, 1 CSI_ERR_IRQ, 2 CSI_LEVEL) up or
 * down: the INTD level source 0, ERROR_IRQS INVALID_ACCESS_IRQ from a read
 * of a hole in the core's window, the stream 0 monitor timer (COUNT 0:
 * at the frame) in MONITOR_IRQS; each with its mask set.
 */
static void csi1_line(QTestState *q, int line, bool on)
{
    uint64_t b = CSI(1);

    switch (line) {
    case 0:
        qtest_writel(q, b + 0x8100, 1);                 /* level enable */
        qtest_writel(q, b + (on ? 0x8500 : 0x8700), 1); /* status set/clr */
        break;
    case 1:
        qtest_writel(q, b + 0x402c, BIT(8));
        if (on) {
            qtest_readl(q, b + 0x4500);
        } else {
            qtest_writel(q, b + 0x4028, BIT(8));        /* W1C */
        }
        break;
    default:
        qtest_writel(q, b + 0x401c, BIT(0));
        if (on) {
            phy_on(q, b);
            qtest_writel(q, b + 0x4040,
                         BIT(16) | BIT(4) | BIT(12) | BIT(0));
            qtest_writel(q, b + 0x411c, 0);             /* TIMER COUNT 0 */
            qtest_writel(q, b + 0x4110, BIT(15) | BIT(9));
            qtest_writel(q, b + 0x4100, 1);             /* START */
            step_to_frame(q, b);
            qtest_writel(q, b + 0x4100, 2);             /* STOP */
        } else {
            qtest_writel(q, b + 0x4018, BIT(0));        /* W1C */
        }
        break;
    }
}

/*
 * The CSI lines' other destinations (appendix sheet 1,
 * 002-interrupts-outputs.csv lines 946-977; n = 1): MAIN2MCU_LVL_INTRTR0
 * IN 257 (CSI_IRQ), 258 (CSI_ERR_IRQ), 259 (CSI_LEVEL), routed to output
 * 5 here; the MAIN R5FSS cores' VIM INTR_IN 82, 81, 83 (R5FSS0 core 0
 * watched).
 */
static void test_line_routes(void)
{
    static const int rtr[3] = { 257, 258, 259 };
    static const int vim[3] = { 82, 81, 83 };

    /*
     * One machine per destination (each line is down again before the
     * next one is raised): the suite's run time stays within its timeout.
     */
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    for (int l = 0; l < 3; l++) {
        qtest_writel(q, 0x00a10000ULL + 0x4 + 4 * 5, BIT(16) | rtr[l]);
        g_assert_false(qtest_get_irq(q, 5));
        csi1_line(q, l, true);
        g_assert_true(qtest_get_irq(q, 5));
        csi1_line(q, l, false);
        g_assert_false(qtest_get_irq(q, 5));
    }
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,r5f=all");
    qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
    for (int l = 0; l < 3; l++) {
        g_assert_false(qtest_get_irq(q, vim[l]));
        csi1_line(q, l, true);
        g_assert_true(qtest_get_irq(q, vim[l]));
        csi1_line(q, l, false);
        g_assert_false(qtest_get_irq(q, vim[l]));
    }
    qtest_quit(q);
}

/*
 * DPHY_ERR_STATUS_IRQ (W1TC) DLn_ERRSOTHS on the physical lane of
 * logical lane 0, DPHY_ERR_IRQ_MASK_CFG gating CSI_ERR_IRQ; the packets
 * still arrive and the stream runs.
 */
static void test_dphy_err(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global ti-j784s4-csi2rx.error-inject=8");
    uint64_t b = CSI(0);

    qtest_irq_intercept_in(q, GIC_PATH);
    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, b + 0x4100, 1);
    step_to_frame(q, b);
    g_assert_cmphex(qtest_readl(q, b + 0x404c), ==, BIT(8));
    g_assert_cmphex(qtest_readl(q, b + 0x4028), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, BIT(31));
    g_assert_false(qtest_get_irq(q, 153));
    qtest_writel(q, b + 0x4050, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, b + 0x4050), ==, 0x00111100);
    g_assert_true(qtest_get_irq(q, 153));
    qtest_writel(q, b + 0x404c, 0xffffffff);            /* W1TC */
    g_assert_cmphex(qtest_readl(q, b + 0x404c), ==, 0);
    g_assert_false(qtest_get_irq(q, 153));
    /* logical lane 0 on physical lane 2 (DL0_MAP 3, DL2_MAP 1) */
    qtest_writel(q, b + 0x4008, 0x41230100);
    phy_on(q, b);
    qtest_writel(q, b + 0x4040, BIT(16) | BIT(4) | BIT(14) | BIT(2));
    step_to_frame(q, b);
    g_assert_cmphex(qtest_readl(q, b + 0x404c), ==, BIT(16));
    g_assert_true(qtest_get_irq(q, 153));
    qtest_writel(q, b + 0x4050, 0);
    g_assert_false(qtest_get_irq(q, 153));
    qtest_quit(q);
}

/*
 * INTD INTR_VECTOR_REG: the input number of the lowest pending enabled
 * source over the level and pulse sets (HW-VERIFY in the model), 0 with
 * none; EOI_REG only stores.
 */
static void test_intr_vector(void)
{
    QTestState *q = start();
    uint64_t b = CSI(0);

    g_assert_cmphex(qtest_readl(q, b + 0x8014), ==, 0);
    qtest_writel(q, b + 0x8100, BIT(2));
    qtest_writel(q, b + 0x8500, BIT(2) | BIT(4));
    g_assert_cmphex(qtest_readl(q, b + 0x8014), ==, 2);
    qtest_writel(q, b + 0x8104, BIT(1));
    qtest_writel(q, b + 0x8504, BIT(1));
    g_assert_cmphex(qtest_readl(q, b + 0x8014), ==, 1);
    qtest_writel(q, b + 0x8704, BIT(1));
    g_assert_cmphex(qtest_readl(q, b + 0x8014), ==, 2);
    qtest_writel(q, b + 0x8014, 0xffffffff);            /* R */
    g_assert_cmphex(qtest_readl(q, b + 0x8014), ==, 2);
    qtest_writel(q, b + 0x8010, 0x1ff);                 /* EOI */
    g_assert_cmphex(qtest_readl(q, b + 0x8010), ==, 0xff);
    g_assert_true(qtest_get_irq(q, 152));
    qtest_writel(q, b + 0x8700, BIT(2) | BIT(4));
    g_assert_cmphex(qtest_readl(q, b + 0x8014), ==, 0);
    g_assert_false(qtest_get_irq(q, 152));
    qtest_quit(q);
}

/*
 * Registers with no function behind them in the model (PSI-L tags, the
 * stream output format, test and ASF fault registers with no source,
 * the DPHY_RX PMA test bits): TI's reset value and access (sheets 075,
 * 099) on all three instances.  {offset, reset, value read after writing
 * all ones from reset}; writing 0 then reads 0.
 */
static const struct {
    uint32_t off, reset, ones;
} rx_stored[] = {
    { 0x0024, 0x00000000, 0xffffffff },  /* PSI_CFG0_0 */
    { 0x0404, 0x00000000, 0xffffffff },  /* PSI_CFG0_31 */
    { 0x0028, 0x00000000, 0x00000f1f },  /* PSI_CFG1_0 */
    { 0x0408, 0x00000000, 0x00000f1f },  /* PSI_CFG1_31 */
    { 0x410c, 0x00000000, 0xffff7333 },  /* STREAM0_CFG */
    { 0x420c, 0x00000000, 0xffff7333 },  /* STREAM1_CFG */
    { 0x430c, 0x00000000, 0xffff7333 },  /* STREAM2_CFG */
    { 0x440c, 0x00000000, 0xffff7333 },  /* STREAM3_CFG */
    { 0x4080, 0x00000000, 0x0000ffff },  /* TEST_GENERIC */
    { 0x4920, 0x00000000, 0x00000000 },  /* ASF_SRAM_CORR_FAULT_STATUS */
    { 0x4924, 0x00000000, 0x00000000 },  /* ASF_SRAM_UNCORR_FAULT_STATUS */
    { 0x4928, 0x00000000, 0x00000000 },  /* ASF_SRAM_FAULT_STATS, W1C */
    { 0x4930, 0x00000000, 0x8000ffff },  /* ASF_TRANS_TO_CTRL */
    { 0x4934, 0x00000001, 0x00000001 },  /* ASF_TRANS_TO_FAULT_MASK */
    { 0x4938, 0x00000000, 0x00000000 },  /* ASF_TRANS_TO_FAULT_STATUS */
    { 0x4940, 0x00003fff, 0x00003fff },  /* ASF_PROTOCOL_FAULT_MASK */
    { 0x4944, 0x00000000, 0x00000000 },  /* ASF_PROTOCOL_FAULT_STATUS */
};

static const struct {
    uint32_t off, reset, ones;
} dphy_stored[] = {
    { 0x040, 0x00800000, 0x0fffffff },   /* CMN0_CMN_DIG_TBIT10 */
    { 0x04c, 0x00000000, 0xfffffc00 },   /* CMN0_CMN_DIG_TBIT13 */
    { 0x050, 0x00000000, 0x00001fff },   /* CMN0_CMN_DIG_TBIT14 */
    { 0xb00, 0x00000000, 0x000003ff },   /* PCS_TX_DIG_TBIT0 */
    { 0xb04, 0x00000000, 0x000001ff },   /* PCS_TX_DIG_TBIT1 */
    { 0xb08, 0x22222222, 0xffffffff },   /* PCS_TX_DIG_TBIT2 */
    { 0xb0c, 0x00000222, 0x00000fff },   /* PCS_TX_DIG_TBIT3 */
};

static void test_stored(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        for (size_t i = 0; i < ARRAY_SIZE(rx_stored); i++) {
            uint64_t a = CSI(n) + rx_stored[i].off;

            g_assert_cmphex(qtest_readl(q, a), ==, rx_stored[i].reset);
            qtest_writel(q, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, a), ==, rx_stored[i].ones);
            qtest_writel(q, a, 0);
            g_assert_cmphex(qtest_readl(q, a), ==, 0);
        }
        for (size_t i = 0; i < ARRAY_SIZE(dphy_stored); i++) {
            uint64_t a = DPHY(n) + dphy_stored[i].off;

            g_assert_cmphex(qtest_readl(q, a), ==, dphy_stored[i].reset);
            qtest_writel(q, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, a), ==, dphy_stored[i].ones);
            qtest_writel(q, a, 0);
            g_assert_cmphex(qtest_readl(q, a), ==, 0);
        }
        /* nothing raised: no ASF fault source behind them */
        g_assert_cmphex(qtest_readl(q, CSI(n) + 0x4904), ==, 0);
        g_assert_cmphex(qtest_readl(q, CSI(n) + 0x4028), ==, 0);
    }
    qtest_quit(q);
}

/*
 * Re-formatting by data type (TRM 12.7.1.3.1; 12.7.1.3.5 Figure 12-517;
 * sheet 075 DMACNTX_j YUV422_MODE_CFG, DATTYP_CFG): the source sends
 * YUV422-8 as U0 Y0 V0 Y1 (U 0x80, V 0x90, the luma ramp: Y0 = 4 * frame
 * at the start of the line, 32 + 4 * frame at byte 64); a context with
 * DATTYP_CFG 1Eh stores each 32-bit group in the YUV422_MODE_CFG order
 * (11 as received, 10 V0 Y0 U0 Y1, 01 Y0 U0 Y1 V0, 00 Y0 V0 Y1 U0); one
 * with another data type (2Ah, RAW8) stores the bytes as received whatever
 * the mode.  The model's source being 1Eh only, a 2Ah context takes no
 * frame (DMACNTX VC/DT extraction, csi2rx_cntx_takes()): the DMA gets
 * nothing and the buffer keeps the last 1Eh frame.
 */
#define FRAME_BUF   (DDR + 0x10000)

static void test_yuv422_order(void)
{
    static const struct {
        uint32_t cntx;
        uint8_t order[4];       /* memory byte k = received byte order[k] */
    } c[] = {
        { BIT(31) | (3U << 26) | 0x1e, { 0, 1, 2, 3 } },
        { BIT(31) | (2U << 26) | 0x1e, { 2, 1, 0, 3 } },
        { BIT(31) | (1U << 26) | 0x1e, { 1, 0, 3, 2 } },
        { BIT(31) | (0U << 26) | 0x1e, { 1, 2, 3, 0 } },
    };
    QTestState *q = start();
    uint64_t b = CSI(2);

    dma_ring(q, 16);
    qtest_writel(q, b + 0x4100, 1);                     /* START */
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        uint8_t f = i;          /* the DMA's frame i */
        uint8_t rx[2][4] = {
            { 0x80, 4 * f, 0x90, 4 * f + 1 },           /* bytes 0-3 */
            { 0x80, 32 + 4 * f, 0x90, 33 + 4 * f },     /* bytes 64-67 */
        };

        qtest_writel(q, b + 0x20, c[i].cntx);           /* DMACNTX0 */
        qtest_clock_step(q, i ? FRAME_NS : FRAME_NS + 1000);
        g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, i + 1);
        for (int k = 0; k < 4; k++) {
            g_assert_cmphex(qtest_readb(q, FRAME_BUF + k), ==,
                            rx[0][c[i].order[k]]);
            /* row 1 of the TR (dim1 128) holds bytes 64-127 */
            g_assert_cmphex(qtest_readb(q, FRAME_BUF + 0x80 + k), ==,
                            rx[1][c[i].order[k]]);
        }
    }
    qtest_writel(q, b + 0x20, BIT(31) | 0x2a);          /* RAW8 context */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, ARRAY_SIZE(c));
    qtest_quit(q);
}

/*
 * The split Rx TR engine of the BCDMA CSI rchans (TRM 10.1.3.34.1): the
 * frame source sends each frame as one packet of 480 lines of 1280 bytes
 * (an EOL after each line, EOP at the frame's end; TRM 12.7.1.3.6.1),
 * the descriptor's TRs take it in order.  Record @i of the TR descriptor
 * at @d (32-byte records), its response preset to all ones.
 */
#define LINE_B      1280
#define FRAME_B     (480 * LINE_B)
#define TRF_EOL(n)  ((uint32_t)(n) << 28)   /* CSF EOL_ADV, Table 10-65 */
#define TRF_EOP     (1U << 31)              /* CSF EOP */

static void rx_desc_hdr(QTestState *q, uint64_t d, uint32_t ntr)
{
    qtest_writel(q, d, 3U << 30 | (ntr - 1));
    qtest_writel(q, d + 4, 1U << 24);
    for (uint32_t i = 0; i < ntr; i++) {
        qtest_writel(q, d + 0x20 * (ntr + 1) + 4 * i, 0xffffffff);
    }
}

static void rx_rec(QTestState *q, uint64_t d, uint32_t i, uint32_t flags,
                   const uint16_t *icnt, uint64_t addr, const int32_t *dim)
{
    uint64_t r = d + 0x20 * (i + 1);

    qtest_writel(q, r, flags);
    qtest_writew(q, r + 4, icnt[0]);
    qtest_writew(q, r + 6, icnt[1]);
    qtest_writeq(q, r + 8, addr);
    qtest_writel(q, r + 0x10, dim[0]);              /* DIM1 */
    qtest_writew(q, r + 0x14, icnt[2]);
    qtest_writew(q, r + 0x16, icnt[3]);
    qtest_writel(q, r + 0x18, dim[1]);              /* DIM2 */
    qtest_writel(q, r + 0x1c, dim[2]);              /* DIM3 */
}

static uint32_t rx_resp(QTestState *q, uint64_t d, uint32_t ntr, uint32_t i)
{
    return qtest_readl(q, d + 0x20 * (ntr + 1) + 4 * i);
}

/* The test pattern's luma at byte @off (odd) of frame @f */
static uint8_t luma(uint64_t off, uint32_t f)
{
    return (uint8_t)((off >> 1) + f * 4);
}

/*
 * EOL (TRM 10.1.3.34.1.1; Table 10-65 EOL_ADV 1: the line is ICNT0
 * bytes, an EOL skips the rest of it and moves to the next ICNT1): TR 0,
 * ICNT0 2048 x 2, takes line 0 into row 0 and line 1 into row 1, the
 * last 768 bytes of each row unwritten (short line, response 25h).
 * TR 1, ICNT0 1024 x 2: line 2 fills row 0 before its EOL (long line,
 * 35h), the line's last 256 bytes go on into row 1, its EOL ends row 1
 * there.  Without EOP marks, the descriptor's end ends the packet.
 */
static void test_rx_eol(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000;
    uint64_t b0 = DDR + 0x10000, b1 = DDR + 0x20000;
    const uint16_t c0[4] = { 2048, 2, 1, 1 }, c1[4] = { 1024, 2, 1, 1 };
    const int32_t dim[3] = { 0x1000, 0, 0 };

    qtest_memset(q, b0, 0, 0x2000);
    qtest_memset(q, b1, 0, 0x2000);
    rx_setup(q, ring);
    rx_desc_hdr(q, d, 2);
    rx_rec(q, d, 0, 1 | TRF_EOL(1), c0, b0, dim);
    rx_rec(q, d, 1, 1 | TRF_EOL(1), c1, b1, dim);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);                  /* FDB +1 */
    qtest_writel(q, rt, 1U << 31);                  /* CTL EN */
    rx_start(q);
    qtest_clock_step(q, FRAME_NS);

    g_assert_cmphex(rx_resp(q, d, 2, 0), ==, 0x25);     /* short line */
    g_assert_cmphex(rx_resp(q, d, 2, 1), ==, 0x35);     /* long line */
    /* TR 0: line 0 in row 0, line 1 in row 1, the rows' ends untouched */
    g_assert_cmphex(qtest_readb(q, b0 + 1), ==, luma(1, 0));
    g_assert_cmphex(qtest_readb(q, b0 + LINE_B - 1), ==,
                    luma(LINE_B - 1, 0));
    g_assert_cmphex(qtest_readb(q, b0 + LINE_B), ==, 0);
    g_assert_cmphex(qtest_readb(q, b0 + 2047), ==, 0);
    g_assert_cmphex(qtest_readb(q, b0 + 0x1000 + 3), ==, luma(LINE_B + 3, 0));
    g_assert_cmphex(qtest_readb(q, b0 + 0x1000 + LINE_B), ==, 0);
    /* TR 1: line 2 over row 0 (1024) and row 1 (256), the rest untouched */
    g_assert_cmphex(qtest_readb(q, b1 + 3), ==, luma(2 * LINE_B + 3, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 1023), ==, luma(2 * LINE_B + 1023, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 0x1000 + 255), ==,
                    luma(2 * LINE_B + 1279, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 0x1000 + 256), ==, 0);
    g_assert_cmphex(qtest_readb(q, b1 + 0x1000 + 1023), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 3 * LINE_B);   /* BCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);            /* PCNT */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);           /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt), ==, 1U << 31);     /* no error */
    qtest_quit(q);
}

/*
 * Restart (TRM 12.7.1.3.8.4, 12.7.1.3.8.9: after the stream is started
 * again the pixel interface starts at the next frame start): STOP and
 * START half-way between frames 1 and 2 output nothing before frame 2,
 * which goes out whole (256 more bytes, MONITOR_FRAME frame 2); a START
 * after a frame period with the stream stopped outputs the first frame a
 * frame period later, whole.
 */
static void test_restart_next_frame(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2);

    dma_ring(q, 16);
    qtest_writel(q, b + 0x4110, BIT(15));               /* FRAME_MON_EN */
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS + 1000);               /* frame 1 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 1);
    qtest_clock_step(q, FRAME_NS / 2);
    qtest_writel(q, b + 0x4100, 2);                     /* STOP */
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, 0);
    qtest_writel(q, b + 0x4100, 1);                     /* START */
    qtest_clock_step(q, FRAME_NS / 2 - 2000);           /* 2F - 1 us */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 1);
    g_assert_cmpuint(qtest_readl(q, BC_RCHANRT + 0x408), ==, 256);
    qtest_clock_step(q, 2000);                          /* frame 2 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 2);
    g_assert_cmpuint(qtest_readl(q, BC_RCHANRT + 0x408), ==, 512);
    g_assert_cmphex(qtest_readl(q, b + 0x4114) & 0xffff, ==, 2);

    qtest_writel(q, b + 0x4100, 2);                     /* STOP */
    qtest_clock_step(q, FRAME_NS);                      /* past 3F */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 2);
    qtest_writel(q, b + 0x4100, 1);                     /* START */
    qtest_clock_step(q, FRAME_NS - 1000);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 2);
    qtest_clock_step(q, 2000);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 3);
    g_assert_cmpuint(qtest_readl(q, BC_RCHANRT + 0x408), ==, 768);
    qtest_quit(q);
}

/*
 * FRONT soft reset and DPHY_RX restart (TRM 12.7.1.3.8.5: the FRONT block
 * is soft reset keeping the configuration, "the DPHY_RX resets can be
 * applied and the DPHY_RX enabled to begin the transfer again"; TI Linux
 * cdns-csi2rx.c writes SOFT_RESET then 0): the stream stops, DATA_CFG
 * stays; with the DPHY_RX common in reset (DPHY_RX 0x1000 LANE_RSTB_CMN
 * 0: not ready) and the lanes of DPHY_LANE_CONTROL disabled and in reset,
 * a START gets no frame; the DPHY_RX out of reset (common ready) and the
 * lanes enabled, frames flow again through the kept DATA_CFG.
 */
static void test_front_restart(void)
{
    QTestState *q = start();
    uint64_t b = CSI(2), p = DPHY(2);
    uint32_t dcfg = BIT(16) | BIT(7) | 0x1e;            /* VC 0, DT0 1Eh */

    dma_ring(q, 16);                                    /* PHY + lanes */
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 1);
    qtest_writel(q, b + 0x4108, dcfg);
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, FRAME_NS + 1000);               /* frame 1 */
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 1);

    qtest_writel(q, b + 0x4004, 1);                     /* FRONT */
    qtest_writel(q, b + 0x4004, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, 0);
    g_assert_cmphex(qtest_readl(q, b + 0x4108), ==, dcfg);
    /* the DPHY_RX resets applied */
    qtest_writel(q, p + 0x1000, 0);
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    qtest_writel(q, b + 0x4040, 0);
    qtest_writel(q, b + 0x4100, 1);
    qtest_clock_step(q, 2 * FRAME_NS);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 1);
    g_assert_cmphex(qtest_readl(q, b + 0x4104) & BIT(31), ==, BIT(31));
    /*
     * the DPHY_RX enabled again, common then lanes (TRM 12.7.2.3.1.2,
     * Figure 12-537: a lane comes ready on its release once the common
     * is): the transfer begins again
     */
    qtest_writel(q, p + 0x1000, BIT(23));
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 0);
    qtest_writel(q, b + 0x4040, CSI_LINK);
    g_assert_cmphex(qtest_readl(q, p + 0xc10) & 1, ==, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmpuint(qtest_readl(q, RT_PCNT), ==, 2);
    g_assert_cmphex(qtest_readl(q, b + 0x4108), ==, dcfg);
    qtest_quit(q);
}

/*
 * Short packet (TRM 10.1.3.34.1.2): TR 0 takes 479 lines, TR 1 (2560
 * bytes) gets the last line and the EOP: what came is placed, nothing
 * beyond it, response 05h.  TR 2, marked EOP, runs with no data (05h)
 * and closes the packet's TRs; TR 3 waits for the next packet, so the
 * descriptor stays held (ROCC 0) until frame 2 gives TR 3 its first 64
 * bytes and the descriptor completes.
 */
static void test_rx_short_packet(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000;
    uint64_t b0 = DDR + 0x100000, b1 = DDR + 0x10000;
    uint64_t b2 = DDR + 0x20000, b3 = DDR + 0x30000;
    const uint16_t c0[4] = { LINE_B, 479, 1, 1 }, c1[4] = { 2 * LINE_B, 1,
                                                             1, 1 };
    const uint16_t c64[4] = { 64, 1, 1, 1 };
    const int32_t dim[3] = { LINE_B, 0, 0 }, nodim[3] = { 0, 0, 0 };

    qtest_memset(q, b1, 0, 0x1000);
    qtest_memset(q, b2, 0, 0x100);
    qtest_memset(q, b3, 0, 0x100);
    rx_setup(q, ring);
    rx_desc_hdr(q, d, 4);
    rx_rec(q, d, 0, 1, c0, b0, dim);
    rx_rec(q, d, 1, 1, c1, b1, nodim);
    rx_rec(q, d, 2, 1 | TRF_EOP, c64, b2, nodim);
    rx_rec(q, d, 3, 1, c64, b3, nodim);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, rt, 1U << 31);
    rx_start(q);
    qtest_clock_step(q, FRAME_NS);

    g_assert_cmphex(rx_resp(q, d, 4, 0), ==, 0);
    g_assert_cmphex(rx_resp(q, d, 4, 1), ==, 0x05);
    g_assert_cmphex(rx_resp(q, d, 4, 2), ==, 0x05);
    g_assert_cmphex(rx_resp(q, d, 4, 3), ==, 0xffffffff);
    g_assert_cmphex(qtest_readb(q, b0 + 478 * LINE_B + 3), ==,
                    luma(478 * LINE_B + 3, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 3), ==, luma(479 * LINE_B + 3, 0));
    g_assert_cmphex(qtest_readb(q, b1 + LINE_B - 1), ==, luma(FRAME_B - 1, 0));
    g_assert_cmphex(qtest_readb(q, b1 + LINE_B), ==, 0);
    g_assert_cmphex(qtest_readb(q, b2), ==, 0);
    g_assert_cmphex(qtest_readb(q, b3), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, FRAME_B);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);    /* held */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);     /* FOCC */

    /* frame 2: TR 3 takes its first 64 bytes, the descriptor completes */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d, 4, 3), ==, 0);
    g_assert_cmphex(qtest_readb(q, b3 + 1), ==, luma(1, 1));
    g_assert_cmphex(qtest_readb(q, b3 + 63), ==, luma(63, 1));
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, FRAME_B + 64);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    qtest_quit(q);
}

/*
 * SEC/DED ECC of the CSI_RX_IF RAMs (TRM 12.7.1.3.7; appendix sheet 9:
 * CSI_RX_IF2_ECC_AGGR endpoint 1, an ECC wrapper with error capture; TRM
 * 12.10.6.3.2 ECC_CTRL FORCE_SEC/FORCE_DED, ERROR_ONCE): an injected
 * single-bit error is corrected and reported as SEC (SEC_STATUS_REG0 bit
 * 1, ESM0 event 210), a double-bit one as DED (DED_STATUS_REG0 bit 1,
 * ESM0 211); ERROR_ONCE clears the force bit.  The model has no RAM
 * contents behind the wrapper: the error is seen at once.
 */
#define RX2_AGGR    0x02a32000ULL
#define ESM0_RAW(ev) (qtest_readl(q, 0x00700400ULL + ((ev) / 32) * 0x20) & \
                      BIT((ev) % 32))

static uint32_t aggr_svbus_read(QTestState *q, uint32_t ep, uint32_t off)
{
    qtest_writel(q, RX2_AGGR + 0x08, ep | (off << 16) | BIT(15));
    g_assert_cmphex(qtest_readl(q, RX2_AGGR + 0x08) & BIT(24), ==, BIT(24));
    return qtest_readl(q, RX2_AGGR + off);
}

static void test_ecc_inject(void)
{
    QTestState *q = start();

    g_assert_false(ESM0_RAW(210));
    g_assert_false(ESM0_RAW(211));
    qtest_writel(q, RX2_AGGR + 0x80, BIT(1));           /* SEC_EN_SET */
    qtest_writel(q, RX2_AGGR + 0x180, BIT(1));          /* DED_EN_SET */
    qtest_writel(q, RX2_AGGR + 0x08, 1);                /* endpoint 1 */
    qtest_writel(q, RX2_AGGR + 0x18, 5);                /* row 5 */
    qtest_writel(q, RX2_AGGR + 0x1c, 3);                /* bit 3 */
    /* ECC_ENABLE, ECC_CHECK, FORCE_SEC, ERROR_ONCE */
    qtest_writel(q, RX2_AGGR + 0x14, 0x4b);
    g_assert_cmphex(qtest_readl(q, RX2_AGGR + 0x40), ==, BIT(1));
    g_assert_cmphex(qtest_readl(q, RX2_AGGR + 0x140), ==, 0);
    g_assert_true(ESM0_RAW(210));
    g_assert_false(ESM0_RAW(211));
    g_assert_cmphex(aggr_svbus_read(q, 1, 0x14), ==, 0x43);
    qtest_writel(q, RX2_AGGR + 0x3c, 1);                /* SEC_EOI */

    qtest_writel(q, RX2_AGGR + 0x08, 1);
    /* ECC_ENABLE, ECC_CHECK, FORCE_DED, ERROR_ONCE */
    qtest_writel(q, RX2_AGGR + 0x14, 0x53);
    g_assert_cmphex(qtest_readl(q, RX2_AGGR + 0x140), ==, BIT(1));
    g_assert_true(ESM0_RAW(211));
    g_assert_cmphex(aggr_svbus_read(q, 1, 0x14), ==, 0x43);
    qtest_quit(q);
}
#undef ESM0_RAW

/*
 * Long packet (TRM 10.1.3.34.1.3, Table 10-97: data partly placed, the
 * excess flushed): TR 0, 64 bytes marked EOP, completes before the
 * frame's EOP: response 15h, the rest of the frame thrown away, TR 1
 * starts with the next frame.  RCFG RX_IGNORE_LONG (bit 14, sheet 165:
 * the following TR is fetched although the current one ended with EOP):
 * TR 1 then takes the same frame on, response 0.
 */
static void test_rx_long_packet(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, d1 = DDR + 0x3000;
    uint64_t b = DDR + 0x10000;
    const uint16_t c64[4] = { 64, 1, 1, 1 };
    const int32_t nodim[3] = { 0, 0, 0 };

    qtest_memset(q, b, 0, 0x4000);
    rx_setup(q, ring);
    rx_desc_hdr(q, d0, 2);
    rx_rec(q, d0, 0, 1 | TRF_EOP, c64, b, nodim);
    rx_rec(q, d0, 1, 1, c64, b + 0x1000, nodim);
    rx_desc_hdr(q, d1, 2);
    rx_rec(q, d1, 0, 1 | TRF_EOP, c64, b + 0x2000, nodim);
    rx_rec(q, d1, 1, 1, c64, b + 0x3000, nodim);
    qtest_writeq(q, ring, d0);
    qtest_writeq(q, ring + 8, d1);
    qtest_writel(q, rr + 0x10, 2);
    qtest_writel(q, rt, 1U << 31);
    rx_start(q);

    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d0, 2, 0), ==, 0x15);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readb(q, b + 63), ==, luma(63, 0));
    g_assert_cmphex(qtest_readb(q, b + 64), ==, 0);
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);   /* held */

    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0);
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 1), ==, luma(1, 1));
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);

    /* RX_IGNORE_LONG: one frame runs both TRs of d1 */
    qtest_writel(q, BC_RCHAN, BIT(14) | 0x400);
    g_assert_cmphex(qtest_readl(q, BC_RCHAN) & BIT(14), ==, BIT(14));
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d1, 2, 0), ==, 0);
    g_assert_cmphex(rx_resp(q, d1, 2, 1), ==, 0);
    g_assert_cmphex(qtest_readb(q, b + 0x2000 + 1), ==, luma(1, 2));
    g_assert_cmphex(qtest_readb(q, b + 0x3000 + 1), ==, luma(65, 2));
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 2);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 2);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64 + 64 + 128);

    /* a teardown with a descriptor held returns it, TR 1 unrun */
    qtest_writel(q, BC_RCHAN, 0x400);
    qtest_writeq(q, ring + 16, d0);
    rx_desc_hdr(q, d0, 2);
    qtest_writel(q, rr + 0x10, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d0, 2, 0), ==, 0x15);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 2);
    qtest_writel(q, rt, (1U << 31) | (1U << 30));          /* TDOWN */
    g_assert_cmphex(qtest_readl(q, rt), ==, 1U << 30);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, (1U << 31) | 3);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0xffffffff);
    /* the teardown resets PCNT (10.1.3.32) */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    qtest_quit(q);
}

/*
 * A forced teardown of a BCDMA CSI rchan holding a descriptor part-way
 * (TRM 10.1.3.32 forced teardown: the channel state and counters are
 * reset; hw/misc/ti-j784s4-bcdma-csi.c bc_rx_teardown(),
 * bc_tdown_complete()): TR 0 of two, marked EOP, takes one frame's
 * first 64 bytes; RCHANRT_CTL EN | FTDOWN then returns the descriptor
 * with TR 1 unrun, puts the teardown marker on the reverse ring, clears
 * EN, leaves RX_TEARDOWN set (FTDOWN reads 0) and resets PCNT, BCNT and
 * SBCNT.
 */
static void test_rx_ftdown(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, b = DDR + 0x10000;
    const uint16_t c64[4] = { 64, 1, 1, 1 };
    const int32_t nodim[3] = { 0, 0, 0 };

    qtest_memset(q, b, 0, 0x2000);
    rx_setup(q, ring);
    rx_desc_hdr(q, d0, 2);
    rx_rec(q, d0, 0, 1 | TRF_EOP, c64, b, nodim);
    rx_rec(q, d0, 1, 1, c64, b + 0x1000, nodim);
    qtest_writeq(q, ring, d0);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, rt, 1U << 31);
    rx_start(q);

    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d0, 2, 0), ==, 0x15);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);   /* held */

    qtest_writel(q, rt, (1U << 31) | (1U << 28));          /* FTDOWN */
    g_assert_cmphex(qtest_readl(q, rt), ==, 1U << 30);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, (1U << 31) | 1);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x410), ==, 0);
    qtest_quit(q);
}

/*
 * TR types on a split Rx channel (Table 10-65: types 0-3; Table 10-97:
 * an unsupported type is an error, flag set, no data, just that TR):
 * TR 0, type 8, is answered 04h with RX_ERROR set (RCFG
 * RX_PAUSE_ON_ERR 0: no pause) and the next TRs get the data: type 0
 * (16 bytes), type 2 (16 x 2 x 2, DIM1 20h, DIM2 100h), type 3 (8 x 1 x
 * 1 x 2, DIM3 40h).
 */
static void test_rx_tr_types(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000;
    uint64_t b0 = DDR + 0x10000, b1 = DDR + 0x20000, b2 = DDR + 0x30000;
    const uint16_t c16[4] = { 16, 1, 1, 1 }, c2[4] = { 16, 2, 2, 1 };
    const uint16_t c3[4] = { 8, 1, 1, 2 };
    const int32_t nodim[3] = { 0, 0, 0 }, d2[3] = { 0x20, 0x100, 0 };
    const int32_t d3[3] = { 0, 0, 0x40 };

    qtest_memset(q, b0, 0, 0x200);
    qtest_memset(q, b1, 0, 0x200);
    qtest_memset(q, b2, 0, 0x200);
    rx_setup(q, ring);
    rx_desc_hdr(q, d, 4);
    rx_rec(q, d, 0, 8, c16, DDR + 0x40000, nodim);
    rx_rec(q, d, 1, 0, c16, b0, nodim);
    rx_rec(q, d, 2, 2, c2, b1, d2);
    rx_rec(q, d, 3, 3, c3, b2, d3);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, rt, 1U << 31);
    rx_start(q);
    qtest_clock_step(q, FRAME_NS);

    g_assert_cmphex(rx_resp(q, d, 4, 0), ==, 0x04);
    g_assert_cmphex(rx_resp(q, d, 4, 1), ==, 0);
    g_assert_cmphex(rx_resp(q, d, 4, 2), ==, 0);
    g_assert_cmphex(rx_resp(q, d, 4, 3), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt), ==, (1U << 31) | 1);   /* ERROR */
    g_assert_cmphex(qtest_readb(q, b0 + 1), ==, luma(1, 0));
    g_assert_cmphex(qtest_readb(q, b0 + 15), ==, luma(15, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 1), ==, luma(17, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 0x21), ==, luma(33, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 0x101), ==, luma(49, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 0x121), ==, luma(65, 0));
    g_assert_cmphex(qtest_readb(q, b1 + 0x10), ==, 0);
    g_assert_cmphex(qtest_readb(q, b2 + 1), ==, luma(81, 0));
    g_assert_cmphex(qtest_readb(q, b2 + 0x41), ==, luma(89, 0));
    g_assert_cmphex(qtest_readb(q, b2 + 8), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 96);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    qtest_quit(q);
}

/* A TR descriptor header as rx_desc_hdr() with reload count and index */
static void rx_desc_reload(QTestState *q, uint64_t d, uint32_t ntr,
                           uint32_t reload, uint32_t reload_idx)
{
    rx_desc_hdr(q, d, ntr);
    qtest_writel(q, d, 3U << 30 | reload << 20 | reload_idx << 14 |
                 (ntr - 1));
}

/*
 * Reload (TRM Table 10-42: TR descriptor word 0 reload count 28:20,
 * reload index 19:14; 1FFh: forever): after the last TR the descriptor
 * stays and the next packet (frame) starts at the reload index, the
 * count going down; with none left the descriptor completes.  d0: two
 * TRs of 16 bytes, reload 2 at TR 1: frame 0 runs TR 0 and TR 1, frames
 * 1 and 2 TR 1 again, then d0 completes (PCNT 1, 64 bytes).  d1: one
 * TR, reload 1FFh: frame after frame into the same buffer, never
 * complete, until the teardown returns it (and resets PCNT, 10.1.3.32).
 */
static void test_rx_reload(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, d1 = DDR + 0x3000;
    uint64_t buf = DDR + 0x10000;
    const uint16_t c[4] = { 16, 1, 1, 1 };
    const int32_t dz[3] = { 0 };

    rx_setup(q, ring);
    rx_desc_reload(q, d0, 2, 2, 1);                 /* reload 2 at TR 1 */
    rx_rec(q, d0, 0, 1, c, buf, dz);
    rx_rec(q, d0, 1, 1, c, buf + 0x100, dz);
    rx_desc_reload(q, d1, 1, 0x1ff, 0);             /* forever */
    rx_rec(q, d1, 0, 1, c, buf + 0x200, dz);
    qtest_writeq(q, ring, d0);
    qtest_writeq(q, ring + 8, d1);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, rt, BIT(31));
    rx_start(q);

    qtest_clock_step(q, FRAME_NS);                  /* TR 0, TR 1 */
    g_assert_cmphex(qtest_readb(q, buf + 0x103), ==, luma(19, 0));
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);
    qtest_clock_step(q, FRAME_NS);                  /* TR 1 again */
    g_assert_cmphex(qtest_readb(q, buf + 0x103), ==, luma(3, 1));
    g_assert_cmphex(qtest_readb(q, buf + 3), ==, luma(3, 0));
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    qtest_clock_step(q, FRAME_NS);                  /* the last pass */
    g_assert_cmphex(qtest_readb(q, buf + 0x103), ==, luma(3, 2));
    g_assert_cmphex(rx_resp(q, d0, 2, 0), ==, 0);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);

    /* 1FFh: frame after frame into d1, until the teardown */
    qtest_writel(q, rr + 0x10, 1);
    for (int i = 0; i < 3; i++) {
        qtest_clock_step(q, FRAME_NS);
        g_assert_cmphex(qtest_readb(q, buf + 0x201), ==, luma(1, 3 + i));
    }
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    qtest_writel(q, rt, BIT(31) | BIT(30));         /* EN | TEARDOWN */
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(30));
    /* the teardown resets PCNT (TRM 10.1.3.32 step 4: counters reset) */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, BIT(31) | 2);
    qtest_quit(q);
}

/*
 * The rchan's TR events (TRM 10.1.3.24, Table 10-95: unmapped index
 * 0xe00 + r; Table 10-64 EVENT_SIZE; Table 10-65 SUPR_EVT): d0's TR 0
 * has SUPR_EVT and its TR 1 ICNT0 0 (03h, no data): no event reaches the
 * VINT; d1's TR, EVENT_SIZE 1, sends its events: the VINT bit is set.
 */
static void test_rx_tr_event(void)
{
    QTestState *q = start();
    uint64_t rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000, d1 = DDR + 0x3000;
    uint64_t buf = DDR + 0x10000;
    const uint16_t c[4] = { 16, 4, 1, 1 }, z[4] = { 0, 1, 1, 1 };
    const int32_t dm[3] = { 0x10, 0, 0 };

    rx_setup(q, ring);
    g_assert_true(event_map(q, true, 0xe00, 56, 121));
    rx_desc_hdr(q, d0, 2);
    rx_rec(q, d0, 0, BIT(26) | 1, c, buf, dm);      /* SUPR_EVT */
    rx_rec(q, d0, 1, 1, z, buf + 0x100, dm);
    rx_desc_hdr(q, d1, 1);
    rx_rec(q, d1, 0, 1 << 6 | 1, c, buf + 0x200, dm);   /* EVENT_SIZE 1 */
    qtest_writeq(q, ring, d0);
    qtest_writeq(q, ring + 8, d1);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, BC_RCHANRT, BIT(31));
    rx_start(q);

    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d0, 2, 0), ==, 0);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 3);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    g_assert_cmphex(qtest_readq(q, INTA_VINT(56) + 0x10) & 1, ==, 0);

    qtest_writel(q, rr + 0x10, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d1, 1, 0), ==, 0);
    g_assert_cmphex(qtest_readq(q, INTA_VINT(56) + 0x10) & 1, ==, 1);
    qtest_quit(q);
}

/*
 * RCFG RX_PAUSE_ON_ERR 1 (sheet 165: "Channel will pause and wait for SW
 * to investigate and un-pause the channel"; Table 10-97: an error, pause
 * selectable, just that TR): d0's TR 0 has ICNT0 0 (03h, RX_ERROR,
 * PAUSE); the channel stops there: TR 1 unrun, d0 held (ROCC 0), the
 * rest of frame 0 dropped; a paused frame is not taken (the source's
 * frame count stays).  PAUSE cleared: TR 1 takes the next frame (frame
 * 1)'s first bytes and d0 completes.
 */
static void test_rx_err_pause_tr(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d0 = DDR + 0x2000;
    uint64_t b = DDR + 0x10000;
    const uint16_t z[4] = { 0, 1, 1, 1 }, c[4] = { 64, 1, 1, 1 };
    const int32_t nodim[3] = { 0, 0, 0 };

    qtest_memset(q, b, 0, 0x2000);
    rx_setup(q, ring);
    rx_desc_hdr(q, d0, 2);
    rx_rec(q, d0, 0, 1, z, b, nodim);
    rx_rec(q, d0, 1, 1, c, b + 0x1000, nodim);
    qtest_writeq(q, ring, d0);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, BC_RCHAN, BIT(31) | 0x400);     /* RX_PAUSE_ON_ERR */
    qtest_writel(q, rt, BIT(31));
    rx_start(q);

    qtest_clock_step(q, FRAME_NS);                  /* frame 0 */
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(29) | BIT(0));
    g_assert_cmphex(rx_resp(q, d0, 2, 0), ==, 3);
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 1);      /* FOCC */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 0);     /* PCNT */
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);     /* BCNT */

    qtest_clock_step(q, FRAME_NS);                  /* frame 1: paused */
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);

    qtest_writel(q, rt, BIT(31) | BIT(0));          /* un-pause */
    g_assert_cmphex(qtest_readl(q, rt), ==, BIT(31) | BIT(0));
    qtest_clock_step(q, FRAME_NS);      /* the next frame taken: 1 */
    g_assert_cmphex(rx_resp(q, d0, 2, 1), ==, 0);
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 1), ==, luma(1, 1));
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 63), ==, luma(63, 1));
    g_assert_cmphex(qtest_readb(q, b + 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x400), ==, 1);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    qtest_quit(q);
}

/*
 * RCHANRT_SWTRIG (sheet 165 TRIGGER: global trigger 0; TRM Table 10-52
 * TRIGGER0, 10.1.2.3.2.1 "while (!TR_TRIG0)"): an Rx TR whose TRIGGER0
 * selects global trigger 0 (type 3: the whole TR) takes no data until
 * software writes SWTRIG; each write lets one such TR run.  A packet
 * reaching a waiting TR is not taken (the shim's PSI-L back-pressure).
 */
static void test_rx_swtrig(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, b = DDR + 0x10000;
    const uint16_t c64[4] = { 64, 1, 1, 1 };
    const int32_t nodim[3] = { 0, 0, 0 };
    const uint32_t trig = 1 | TRF_EOP | 0xd00;  /* TRIGGER0 global 0, type 3 */

    qtest_memset(q, b, 0, 0x2000);
    rx_setup(q, ring);
    rx_desc_hdr(q, d, 2);
    rx_rec(q, d, 0, trig, c64, b, nodim);
    rx_rec(q, d, 1, trig, c64, b + 0x1000, nodim);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, rt, 1U << 31);
    rx_start(q);

    /* no trigger: TR 0 waits, the frame is not taken */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d, 2, 0), ==, 0xffffffff);
    g_assert_cmphex(qtest_readb(q, b + 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 0);     /* BCNT */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */

    /* one SWTRIG: TR 0 takes the next frame (its EOP: long packet) */
    qtest_writel(q, rt + 0x8, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d, 2, 0), ==, 0x15);
    g_assert_cmphex(qtest_readb(q, b + 1), ==, luma(1, 0));
    g_assert_cmphex(qtest_readb(q, b + 63), ==, luma(63, 0));
    g_assert_cmphex(rx_resp(q, d, 2, 1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);

    /* the trigger was used up: TR 1 waits for the next */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d, 2, 1), ==, 0xffffffff);
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);

    qtest_writel(q, rt + 0x8, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(rx_resp(q, d, 2, 1), ==, 0x15);
    g_assert_cmphex(qtest_readb(q, b + 0x1000 + 1), ==, luma(1, 1));
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 128);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    qtest_quit(q);
}

/*
 * RCHANRT_SWTRIG with TRIGGER0_TYPE 0 (TRM Table 10-52: the trigger
 * gates each ICNT1 decrement, one ICNT0 block per event): one type 1 TR,
 * ICNT0 64 x ICNT1 2.  One SWTRIG lets row 0 take the frame's first 64
 * bytes; the TR then stops for its next event, held, the rest of that
 * frame dropped, and a frame reaching it while it waits is not taken.
 * The next SWTRIG lets row 1 take the next frame's first 64 bytes and
 * the TR completes (its EOP: long packet).
 */
static void test_rx_swtrig_level(void)
{
    QTestState *q = start();
    uint64_t rt = BC_RCHANRT, rr = BC_RINGRT + 16 * 0x2000;
    uint64_t ring = DDR + 0x1000, d = DDR + 0x2000, b = DDR + 0x10000;
    const uint16_t c64x2[4] = { 64, 2, 1, 1 };
    const int32_t dim[3] = { 0x100, 0, 0 };
    const uint32_t trig = 1 | TRF_EOP | 0x100;  /* TRIGGER0 global 0, type 0 */

    qtest_memset(q, b, 0, 0x1000);
    rx_setup(q, ring);
    rx_desc_hdr(q, d, 1);
    rx_rec(q, d, 0, trig, c64x2, b, dim);
    qtest_writeq(q, ring, d);
    qtest_writel(q, rr + 0x10, 1);
    qtest_writel(q, rt, 1U << 31);
    rx_start(q);

    /* one SWTRIG: row 0 only, the TR held for its next event */
    qtest_writel(q, rt + 0x8, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readb(q, b + 1), ==, luma(1, 0));
    g_assert_cmphex(qtest_readb(q, b + 63), ==, luma(63, 0));
    g_assert_cmphex(qtest_readb(q, b + 0x100 + 1), ==, 0);
    g_assert_cmphex(rx_resp(q, d, 1, 0), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);    /* BCNT */
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 0);    /* ROCC */

    /* no event: the next frame is not taken */
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readb(q, b + 0x100 + 1), ==, 0);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 64);
    g_assert_cmphex(rx_resp(q, d, 1, 0), ==, 0xffffffff);

    /* the next SWTRIG: row 1 takes the next frame's start, TR done */
    qtest_writel(q, rt + 0x8, 1);
    qtest_clock_step(q, FRAME_NS);
    g_assert_cmphex(qtest_readb(q, b + 0x100 + 1), ==, luma(1, 1));
    g_assert_cmphex(qtest_readb(q, b + 0x100 + 63), ==, luma(63, 1));
    g_assert_cmphex(qtest_readb(q, b + 64 + 1), ==, 0);
    g_assert_cmphex(rx_resp(q, d, 1, 0), ==, 0x15);
    g_assert_cmphex(qtest_readl(q, rt + 0x408), ==, 128);
    g_assert_cmphex(qtest_readl(q, rr + 0x1018), ==, 1);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-csi2/reset", test_reset);
    qtest_add_func("/j784s4-csi2/access", test_access);
    qtest_add_func("/j784s4-csi2/stream", test_stream);
    qtest_add_func("/j784s4-csi2/intd", test_intd);
    qtest_add_func("/j784s4-csi2/dphy", test_dphy);
    qtest_add_func("/j784s4-csi2/dphy-tbit", test_dphy_tbit);
    qtest_add_func("/j784s4-csi2/bcdma", test_bcdma);
    qtest_add_func("/j784s4-csi2/tisci", test_tisci);
    qtest_add_func("/j784s4-csi2/frame", test_frame);
    qtest_add_func("/j784s4-csi2/frame-errors", test_frame_errors);
    qtest_add_func("/j784s4-csi2/rx-gate", test_rx_gate);
    qtest_add_func("/j784s4-csi2/rx-err-nopause", test_rx_err_nopause);
    qtest_add_func("/j784s4-csi2/rx-eol", test_rx_eol);
    qtest_add_func("/j784s4-csi2/rx-short-packet", test_rx_short_packet);
    qtest_add_func("/j784s4-csi2/rx-long-packet", test_rx_long_packet);
    qtest_add_func("/j784s4-csi2/rx-ftdown", test_rx_ftdown);
    qtest_add_func("/j784s4-csi2/rx-tr-types", test_rx_tr_types);
    qtest_add_func("/j784s4-csi2/rx-reload", test_rx_reload);
    qtest_add_func("/j784s4-csi2/rx-tr-event", test_rx_tr_event);
    qtest_add_func("/j784s4-csi2/rx-err-pause-tr", test_rx_err_pause_tr);
    qtest_add_func("/j784s4-csi2/ro-ids", test_ro_ids);
    qtest_add_func("/j784s4-csi2/streams-all", test_streams_all);
    qtest_add_func("/j784s4-csi2/irq-masks", test_irq_masks);
    qtest_add_func("/j784s4-csi2/asf", test_asf);
    qtest_add_func("/j784s4-csi2/bcdma-tx-events", test_bcdma_tx_events);
    qtest_add_func("/j784s4-csi2/bcdma-tx-tdown", test_bcdma_tx_tdown);
    qtest_add_func("/j784s4-csi2/bcdma-tx-pause", test_bcdma_tx_pause);
    qtest_add_func("/j784s4-csi2/monitor-timer", test_monitor_timer);
    qtest_add_func("/j784s4-csi2/intd-pulse", test_intd_pulse);
    qtest_add_func("/j784s4-csi2/fcc-modes", test_fcc_modes);
    qtest_add_func("/j784s4-csi2/fcc-stop-frame", test_fcc_stop_frame);
    qtest_add_func("/j784s4-csi2/data-cfg", test_data_cfg);
    qtest_add_func("/j784s4-csi2/psil-overflow", test_psil_overflow);
    qtest_add_func("/j784s4-csi2/soft-resets", test_soft_resets);
    qtest_add_func("/j784s4-csi2/error-bypass", test_error_bypass);
    qtest_add_func("/j784s4-csi2/monitor-vc", test_monitor_vc);
    qtest_add_func("/j784s4-csi2/link-lanes", test_link_lanes);
    qtest_add_func("/j784s4-csi2/mon-timer", test_mon_timer);
    qtest_add_func("/j784s4-csi2/errors", test_errors);
    qtest_add_func("/j784s4-csi2/errors-dma", test_errors_dma);
    qtest_add_func("/j784s4-csi2/info-events", test_info_events);
    qtest_add_func("/j784s4-csi2/line-routes", test_line_routes);
    qtest_add_func("/j784s4-csi2/dphy-err", test_dphy_err);
    qtest_add_func("/j784s4-csi2/intr-vector", test_intr_vector);
    qtest_add_func("/j784s4-csi2/stored", test_stored);
    qtest_add_func("/j784s4-csi2/yuv422-order", test_yuv422_order);
    qtest_add_func("/j784s4-csi2/restart-next-frame",
                   test_restart_next_frame);
    qtest_add_func("/j784s4-csi2/front-restart", test_front_restart);
    qtest_add_func("/j784s4-csi2/ecc-inject", test_ecc_inject);
    qtest_add_func("/j784s4-csi2/rx-swtrig", test_rx_swtrig);
    qtest_add_func("/j784s4-csi2/rx-swtrig-level", test_rx_swtrig_level);
    return g_test_run();
}
