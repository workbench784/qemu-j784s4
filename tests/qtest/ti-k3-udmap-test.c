/*
 * QTests for the J784S4 main NAVSS UDMAP (ti-k3-udmap) and the DMSC's
 * UDMAP and PSI-L messages, on the j784s4-evm machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TRM SPRUJ52E register sheet 209 (NAVSS0_UDMAP_0) for
 * the GCFG resets; TI's rm-cfg.yaml (ti-u-boot 11.02.18) for host 12's
 * channels (tchan 0, 2, 4-9, 27-51; rchan 0, 2, 4-9, 27-51; gp flows
 * 82-97) and rings (0, 2, 4-9, 27-51, 341, 343, 345-350, 368-392,
 * 878-1005). The messages are those Linux v7.3 / TI 6.12's k3-udma sends
 * for a memcpy channel (udma_tisci_m2m_channel_config(), valid 0x4e1f and
 * 0x5e1f). TISCI goes over the secure proxy as Linux sends it.
 *
 * /ti-k3-udmap/memcpy runs the whole path over TISCI (ring, channel and
 * interrupt configuration, the push through the ring accelerator's FIFO,
 * EN, completion on ring 878 and its interrupt); it needs the ring
 * accelerator and INTA models and is skipped when the machine has no
 * ti-k3-ringacc.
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
#define RM_GET_RANGE        0x1500
#define TX_CH_CFG           0x1205
#define RX_CH_CFG           0x1215
#define FLOW_CFG            0x1230
#define PSIL_PAIR           0x1280
#define PSIL_UNPAIR         0x1281
#define RING_MON_CFG        0x1120
#define FLOW_SZ_CFG         0x1231
#define GCFG_CFG            0x1240
#define PSIL_READ           0x1282
#define PSIL_WRITE          0x1283
#define PROXY_CFG           0x1300
#define TX_MULTI_CH_CFG     0x1207
#define FLOW_DELEGATE       0x1234
#define PSIL_MULTI_WRITE    0x1284
#define FW_CAPS             0x0022
#define HOST_A72_0          10
#define A72_0_RX            1
#define A72_0_TX            2
#define PROXY_DEV           0x138

#define UDMAP_DEV           319
#define NAVSS_DEV           280
#define RINGACC_DEV         315
#define INTA_DEV            321
#define INTR_DEV            283

#define GCFG                0x31150000ULL
#define RCHANRT(c)          (0x34000000ULL + (c) * 0x1000)
#define TCHANRT(c)          (0x35000000ULL + (c) * 0x1000)
#define RT_CTL              0x000
#define RT_PEER_RT_EN       0x220
#define RT_PCNT             0x400
#define RT_BCNT             0x408
#define RT_SBCNT            0x410
#define CTL_EN              (1U << 31)
#define CTL_TDOWN           (1U << 30)

#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_OCC            0x18
#define FIFO_HEAD           0x000
#define FIFO_TAIL           0x200
#define INTA_VINT(v)        (0x33d00000ULL + (v) * 0x1000)

#define GIC_PATH            "/machine/soc/gic"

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

static Msg xfer(QTestState *qts, const Msg *req)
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
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

static bool tisci(QTestState *qts, const Msg *m)
{
    Msg r = xfer(qts, m);

    return ldl_le_p(&r.b[4]) & ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

/* RM_UDMAP_TX_CH_CFG as udma_tisci_m2m_channel_config() sends it. */
static bool tx_ch_cfg(QTestState *qts, uint32_t valid, uint16_t nav,
                      uint16_t index, uint8_t type, uint16_t cq)
{
    Msg m = msg(TX_CH_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], nav);
    stw_le_p(&m.b[14], index);
    m.b[20] = type;                     /* tx_chan_type */
    stw_le_p(&m.b[22], 4);              /* tx_fetch_size */
    stw_le_p(&m.b[25], cq);             /* txcq_qnum */
    m.b[33] = 3;                        /* tx_burst_size: 256 bytes */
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
    stw_le_p(&m.b[16], 4);              /* rx_fetch_size */
    stw_le_p(&m.b[18], cq);             /* rxcq_qnum */
    stw_le_p(&m.b[24], flow_start);
    stw_le_p(&m.b[26], flow_cnt);
    m.b[30] = type;                     /* rx_chan_type */
    m.b[33] = 3;                        /* rx_burst_size */
    return tisci(qts, &m);
}

static bool psil(QTestState *qts, uint16_t type, uint32_t nav, uint32_t src,
                 uint32_t dst)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], nav);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return tisci(qts, &m);
}

static bool flow_cfg(QTestState *qts, uint32_t valid, uint16_t flow,
                     uint16_t dest_qnum)
{
    Msg m = msg(FLOW_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], flow);
    stw_le_p(&m.b[22], dest_qnum);
    return tisci(qts, &m);
}

/* FLOW_CFG with the destination and the four free queues. */
static bool flow_cfg_rings(QTestState *qts, uint32_t valid, uint16_t flow,
                           uint16_t dest_qnum, uint16_t fdq_qnum)
{
    Msg m = msg(FLOW_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], flow);
    stw_le_p(&m.b[22], dest_qnum);
    for (int i = 0; i < 4; i++) {
        stw_le_p(&m.b[32 + 2 * i], fdq_qnum);
    }
    return tisci(qts, &m);
}

static void check_range(QTestState *qts, uint8_t subtype, uint16_t start,
                        uint16_t num, uint16_t start_sec, uint16_t num_sec)
{
    Msg m = msg(RM_GET_RANGE), r;

    stw_le_p(&m.b[8], UDMAP_DEV);
    m.b[10] = subtype;
    m.b[11] = 0xff;
    r = xfer(qts, &m);
    g_assert_true(ldl_le_p(&r.b[4]) & ACK);
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, start);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, num);
    g_assert_cmpuint(lduw_le_p(&r.b[12]), ==, start_sec);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, num_sec);
}

#define TX_VALID            0x4e1f
#define RX_VALID            0x5e1f
#define BCOPY               12
#define CQ                  878

static void test_gcfg(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, GCFG + 0x00), ==, 0x4e5a5a02);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x04), ==, 0x40);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x10), ==, 0x400);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x20), ==, 0xb800f);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x24), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x28), ==, 0x014a0055);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x2c), ==, 0x010100e0);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x80), ==, 0xffff);
    /* CAPs are read-only, PSIL_TO is not; reset restores it. */
    qtest_writel(qts, GCFG + 0x28, 0);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x28), ==, 0x014a0055);
    qtest_writel(qts, GCFG + 0x10, 0x123);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x10), ==, 0x123);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x10), ==, 0x400);
    qtest_quit(qts);
}

/*
 * The PDK-only RM messages (PDK sciclient_rm.c l.245-500): size threshold
 * flows, GCFG, ring monitors, ring proxies, PSI-L thread registers.
 * Ranges for A72_2 (host 12) from the RM board config
 * (TI U-Boot 11.02.18 rm-cfg.yaml): GCFG 0x4fc3
 * HOST_ID_ALL; RA_MONITORS 0x4ecb 0-2; PROXY_PROXIES 0x4e00 0-3.
 */
static bool flow_sz(QTestState *qts, uint32_t valid, uint16_t nav,
                    uint16_t flow, uint16_t q1, uint8_t en)
{
    Msg m = msg(FLOW_SZ_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], nav);
    stw_le_p(&m.b[14], flow);
    stw_le_p(&m.b[16], 2);              /* thresh0: 64 bytes */
    stw_le_p(&m.b[22], q1);             /* rx_fdq0_sz1_qnum */
    stw_le_p(&m.b[24], q1);
    stw_le_p(&m.b[26], q1);
    m.b[28] = en;
    return tisci(qts, &m);
}

static bool rm_idx(QTestState *qts, uint16_t type, uint32_t valid,
                   uint16_t nav, uint16_t index, uint16_t queue)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], nav);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[18], queue);          /* RING_MON_CFG queue */
    return tisci(qts, &m);
}

static Msg psil_rw(QTestState *qts, uint16_t type, uint16_t thread,
                   uint16_t taddr, uint32_t data)
{
    Msg m = msg(type);

    stw_le_p(&m.b[12], NAVSS_DEV);
    stw_le_p(&m.b[14], thread);
    stw_le_p(&m.b[16], taddr);
    stl_le_p(&m.b[18], data);
    return xfer(qts, &m);
}

static void test_pdk_rm(void)
{
    QTestState *qts = start();
    Msg m, r;

    /* FLOW_SIZE_THRESH_CFG: flow 82 the host's, ring 878 too. */
    g_assert_true(flow_sz(qts, 0x7f, UDMAP_DEV, 82, CQ, 1));
    g_assert_false(flow_sz(qts, 0x7f, UDMAP_DEV, 81, CQ, 1));
    g_assert_false(flow_sz(qts, 0x08, UDMAP_DEV, 82, 100, 1));
    g_assert_true(flow_sz(qts, 0x07, UDMAP_DEV, 82, 100, 1));
    g_assert_false(flow_sz(qts, 0x40, UDMAP_DEV, 82, CQ, 8));
    g_assert_false(flow_sz(qts, 0x7f, NAVSS_DEV, 82, CQ, 1));

    /* GCFG_CFG writes PERF_CTRL, EMU_CTRL, PSIL_TO by valid bit. */
    m = msg(GCFG_CFG);
    stl_le_p(&m.b[8], 0x5);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stl_le_p(&m.b[14], 0x21);           /* perf_ctrl */
    stl_le_p(&m.b[18], 0x3);            /* emu_ctrl, not valid */
    stl_le_p(&m.b[22], 0x7ff);          /* psil_to */
    g_assert_true(tisci(qts, &m));
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x04), ==, 0x21);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x10), ==, 0x7ff);
    stw_le_p(&m.b[12], RINGACC_DEV);
    g_assert_false(tisci(qts, &m));

    /* RING_MON_CFG: monitors 0-2, a ring of the host's. */
    g_assert_true(rm_idx(qts, RING_MON_CFG, 0x7, RINGACC_DEV, 2, CQ));
    g_assert_false(rm_idx(qts, RING_MON_CFG, 0x7, RINGACC_DEV, 3, CQ));
    g_assert_false(rm_idx(qts, RING_MON_CFG, 0x7, RINGACC_DEV, 0, 100));
    g_assert_true(rm_idx(qts, RING_MON_CFG, 0x3, RINGACC_DEV, 0, 100));
    g_assert_false(rm_idx(qts, RING_MON_CFG, 0x7, UDMAP_DEV, 0, CQ));

    /* PROXY_CFG: proxies 0-3 of NAVSS0_PROXY_0 (stub ACK). */
    g_assert_true(rm_idx(qts, PROXY_CFG, 0, PROXY_DEV, 3, 0));
    g_assert_false(rm_idx(qts, PROXY_CFG, 0, PROXY_DEV, 4, 0));
    g_assert_false(rm_idx(qts, PROXY_CFG, 0, UDMAP_DEV, 0, 0));

    /* PSIL_WRITE stores, PSIL_READ answers it; tchan 1 not the host's. */
    r = psil_rw(qts, PSIL_READ, 0x1000, 0x400, 0);
    g_assert_true(ldl_le_p(&r.b[4]) & ACK);
    g_assert_cmphex(ldl_le_p(&r.b[8]), ==, 0);
    r = psil_rw(qts, PSIL_WRITE, 0x1000, 0x400, 0x80000000);
    g_assert_true(ldl_le_p(&r.b[4]) & ACK);
    r = psil_rw(qts, PSIL_READ, 0x1000, 0x400, 0);
    g_assert_cmphex((uint32_t)ldl_le_p(&r.b[8]), ==, 0x80000000);
    r = psil_rw(qts, PSIL_WRITE, 0x9000, 0x400, 1);
    g_assert_true(ldl_le_p(&r.b[4]) & ACK);
    r = psil_rw(qts, PSIL_WRITE, 0x1001, 0x400, 1);
    g_assert_false(ldl_le_p(&r.b[4]) & ACK);
    qtest_system_reset(qts);
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    r = psil_rw(qts, PSIL_READ, 0x1000, 0x400, 0);
    g_assert_cmphex(ldl_le_p(&r.b[8]), ==, 0);
    qtest_quit(qts);
}

/* xfer() on a secure host's threads: secure header word 0 first. */
static Msg xfer_secure(QTestState *qts, Msg m, uint8_t host, int tx, int rx)
{
    uint8_t b[MSG_BYTES] = { 0 };
    Msg r = { { 0 } };

    m.b[2] = host;
    memcpy(&b[4], m.b, MSG_BYTES - 4);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(tx) + 4 + 4 * i, ldl_le_p(&b[4 * i]));
    }
    for (int i = 0; i < 100 && !(qtest_readl(qts, SP_RT(rx)) & 0xff); i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(rx)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&b[4 * i], qtest_readl(qts, SP_TARGET(rx) + 4 + 4 * i));
    }
    memcpy(r.b, &b[4], MSG_BYTES - 4);
    g_assert_cmphex(lduw_le_p(&r.b[0]), ==, lduw_le_p(&m.b[0]));
    return r;
}

static bool multi_tx(QTestState *qts, uint16_t start_ch, uint16_t cq,
                     uint8_t num, uint8_t ch_off, uint8_t cq_off)
{
    Msg m = msg(TX_MULTI_CH_CFG);

    stl_le_p(&m.b[8], TX_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], start_ch);
    m.b[20] = BCOPY;                    /* tx_chan_type */
    stw_le_p(&m.b[22], 4);              /* tx_fetch_size */
    stw_le_p(&m.b[25], cq);             /* start_txcq_qnum */
    m.b[33] = 3;                        /* tx_burst_size */
    m.b[36] = num;                      /* num_ch */
    m.b[37] = ch_off;
    m.b[38] = cq_off;
    return tisci(qts, &m);
}

static bool psil_multi(QTestState *qts, uint16_t thread, uint16_t num,
                       uint16_t stride, uint32_t data, uint32_t mask)
{
    Msg m = msg(PSIL_MULTI_WRITE);

    stw_le_p(&m.b[12], NAVSS_DEV);
    stw_le_p(&m.b[14], thread);
    stw_le_p(&m.b[16], num);
    stw_le_p(&m.b[18], stride);
    stw_le_p(&m.b[20], 0x400);          /* taddr */
    stl_le_p(&m.b[22], data);
    stl_le_p(&m.b[26], mask);
    return tisci(qts, &m);
}

static bool flow_dlg(QTestState *qts, uint32_t valid, uint16_t flow,
                     uint8_t host, uint8_t clear)
{
    Msg m = msg(FLOW_DELEGATE);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], flow);
    m.b[16] = host;
    m.b[17] = clear;
    return tisci(qts, &m);
}

/* FLOW_CFG 82 (valid 0: no ring checked) from A72_0, TF-A's host. */
static bool a72_0_flow_cfg(QTestState *qts)
{
    Msg m = msg(FLOW_CFG), r;

    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], 82);
    r = xfer_secure(qts, m, HOST_A72_0, A72_0_TX, A72_0_RX);
    return ldl_le_p(&r.b[4]) & ACK;
}

/*
 * The J7 multi-channel messages and FLOW_DELEGATE (TISCI 12.02.03
 * rm_udmap.txt l.290-494, 1003-1065; rm_psil.txt l.267-325).
 */
static void test_multi_delegate(void)
{
    QTestState *qts = start();
    Msg r;

    /*
     * QUERY_FW_CAPS: GENERIC, DM split (8), UDMAP multi channel (16); the
     * low-power bits (j784s4-lpm-test) are not this test's.
     */
    r = msg(FW_CAPS);
    r = xfer(qts, &r);
    g_assert_cmphex(ldq_le_p(&r.b[8]) & 0x10101, ==, 0x10101);

    /* TX_MULTI_CH_CFG: tchans 0 and 2 with rings 878, 879; 4-9. */
    g_assert_true(multi_tx(qts, 0, CQ, 2, 2, 1));
    g_assert_true(multi_tx(qts, 4, CQ, 6, 1, 0));
    g_assert_false(multi_tx(qts, 0, CQ, 2, 1, 0));      /* tchan 1 */
    g_assert_false(multi_tx(qts, 4, CQ, 7, 1, 0));      /* tchan 10 */
    g_assert_false(multi_tx(qts, 0, 876, 2, 2, 1));     /* ring 877 */
    g_assert_false(multi_tx(qts, 0, CQ, 0, 1, 0));      /* num_ch 0 */

    /* PSIL_MULTI_CH_WRITE: masked writes to 0x1000, 0x1002, read back. */
    g_assert_true(psil_multi(qts, 0x1000, 2, 2, 0x80000005, 0xffffffff));
    g_assert_true(psil_multi(qts, 0x1000, 2, 2, 0x00000002, 0x00000003));
    r = psil_rw(qts, PSIL_READ, 0x1000, 0x400, 0);
    g_assert_cmphex((uint32_t)ldl_le_p(&r.b[8]), ==, 0x80000006);
    r = psil_rw(qts, PSIL_READ, 0x1002, 0x400, 0);
    g_assert_cmphex((uint32_t)ldl_le_p(&r.b[8]), ==, 0x80000006);
    g_assert_false(psil_multi(qts, 0x1000, 0, 1, 1, 1));    /* none */
    g_assert_false(psil_multi(qts, 0x1000, 2, 0, 1, 1));    /* stride 0 */
    g_assert_false(psil_multi(qts, 0x1000, 2, 1, 1, 1));    /* 0x1001 */
    r = psil_rw(qts, PSIL_READ, 0x1000, 0x400, 0);
    g_assert_cmphex((uint32_t)ldl_le_p(&r.b[8]), ==, 0x80000006);

    /* FLOW_DELEGATE: A72_2's common flow 82 to A72_0, then cleared. */
    g_assert_false(a72_0_flow_cfg(qts));
    g_assert_false(flow_dlg(qts, 1, 81, HOST_A72_0, 0));    /* not owned */
    g_assert_false(flow_dlg(qts, 1, 4, HOST_A72_0, 0));     /* not common */
    g_assert_false(flow_dlg(qts, 1, 82, 200, 0));           /* no host */
    g_assert_false(flow_dlg(qts, 2, 82, 0, 2));             /* clear 2 */
    g_assert_true(flow_dlg(qts, 1, 82, HOST_A72_0, 0));
    g_assert_true(a72_0_flow_cfg(qts));
    g_assert_true(flow_cfg(qts, 0x20, 82, CQ));     /* the owner still */
    g_assert_true(flow_dlg(qts, 2, 82, 0, 1));
    g_assert_false(a72_0_flow_cfg(qts));
    g_assert_true(flow_dlg(qts, 0, 82, 0, 0));      /* nothing valid */
    /* Reset clears a delegation. */
    g_assert_true(flow_dlg(qts, 1, 82, HOST_A72_0, 0));
    qtest_system_reset(qts);
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_false(a72_0_flow_cfg(qts));
    qtest_quit(qts);
}

static void test_rt(void)
{
    QTestState *qts = start();

    /* udma_is_chan_running(): CTL 0 on the memcpy pairs 0 and 2. */
    for (int c = 0; c <= 2; c += 2) {
        g_assert_cmphex(qtest_readl(qts, TCHANRT(c) + RT_CTL), ==, 0);
        g_assert_cmphex(qtest_readl(qts, RCHANRT(c) + RT_CTL), ==, 0);
    }
    /* The last tchan (84) and rchan (81) are there. */
    g_assert_cmphex(qtest_readl(qts, TCHANRT(84) + RT_BCNT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(81) + RT_PCNT), ==, 0);
    /*
     * PEER_RT_EN is the peer thread's realtime register 0x408 over PSI-L
     * (TRM 10.2.3.2.1): with the channel's THREAD_j naming no thread
     * (reset 0) nobody answers: the read gives 0 and GCFG PSIL_TO.TOUT
     * (bit 31) is set until software writes it back to 0.
     */
    qtest_writel(qts, RCHANRT(4) + RT_PEER_RT_EN, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(4) + RT_PEER_RT_EN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x10), ==, 0x80000400);
    qtest_writel(qts, GCFG + 0x10, 0x400);
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x10), ==, 0x400);
    /* Counters decrement (and wrap) on writes. */
    qtest_writel(qts, TCHANRT(4) + RT_SBCNT, 1);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(4) + RT_SBCNT), ==, 0xffffffff);
    /* EN on an unconfigured channel just reads back. */
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0);
    qtest_quit(qts);
}

static void test_ch_cfg(void)
{
    QTestState *qts = start();

    /* UDMA's ranges are answered now (the generator's NAK list). */
    check_range(qts, 0xd, 4, 6, 27, 25);
    check_range(qts, 0xf, 2, 1, 0, 0);
    check_range(qts, 0x10, 0, 1, 0, 0);
    check_range(qts, 0xa, 4, 6, 27, 25);
    check_range(qts, 0x0, 82, 16, 0, 0);

    /* The memcpy pair 0, as Linux configures it (flowid_cnt 0). */
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 2, BCOPY, 879));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 51, BCOPY, 1005));
    /* Not the host's: tchan 1, 3, 10, 52; rchan 1. */
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 1, BCOPY, CQ));
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 3, BCOPY, CQ));
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 10, BCOPY, CQ));
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 52, BCOPY, CQ));
    g_assert_false(rx_ch_cfg(qts, RX_VALID, 1, BCOPY, CQ, 0, 0));
    /* Completion rings not the host's: 1, 877, 1006. */
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, 1));
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, 877));
    g_assert_false(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, 1006, 0, 0));
    /* Without the CQ valid bit, the ring isn't looked at. */
    g_assert_true(tx_ch_cfg(qts, TX_VALID & ~0x10, UDMAP_DEV, 0, BCOPY, 1));
    /* Unknown nav_id, channel type 7, a TX-only type for RX. */
    g_assert_false(tx_ch_cfg(qts, TX_VALID, 329, 0, BCOPY, CQ));
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, 7, CQ));
    g_assert_false(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, 3, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, 3, CQ, 0, 0));
    /* RX flows: the host's gp flows 82-97, not 98. */
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 82, 16));
    g_assert_false(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 90, 9));
    qtest_quit(qts);
}

/*
 * RX flowid ranges in TI's HOST_ID_ALL flows: rm-cfg.yaml gives
 * NAVSS0_UDMAP_0's RX_FLOW_COMMON (subtype 0) to host 12 (82-97), host 13
 * (98-113) and HOST_ID_ALL (114-223); TISCI BOARDCFG_RM: a HOST_ID_ALL
 * range is "for use by all host IDs". TI's ETHFW on MAIN_0_R5_0 (host
 * 35, which has no flow row of its own) takes its flows from that range
 * (PDK Udma_flowAlloc, enet_udma.c EnetUdma_openRxCh: flowIdFwRangeStart
 * and Cnt) and names them in RX_CH_CFG for its rchan 61; the model NAKed
 * that ("flowid range not the host's"). Host 35 talks on main proxy
 * thread 87 and gets its answers on 86 (sec_proxy.html, non-secure).
 */
#define R5_0_TX             87
#define R5_0_RX             86
#define HOST_MAIN_0_R5_0    35

static bool rx_ch_cfg_r5(QTestState *qts, uint16_t index, uint16_t flow_start,
                         uint16_t flow_cnt)
{
    Msg m = msg(RX_CH_CFG), r;

    m.b[2] = HOST_MAIN_0_R5_0;
    stl_le_p(&m.b[8], RX_VALID & ~0x10);    /* no completion ring */
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[16], 4);
    stw_le_p(&m.b[24], flow_start);
    stw_le_p(&m.b[26], flow_cnt);
    m.b[30] = 2;                            /* packet */
    m.b[33] = 3;
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(R5_0_TX) + 4 + 4 * i,
                     ldl_le_p(&m.b[4 * i]));
    }
    for (int i = 0; i < 100 && !(qtest_readl(qts, SP_RT(R5_0_RX)) & 0xff);
         i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(R5_0_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, SP_TARGET(R5_0_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[0]), ==, RX_CH_CFG);
    g_assert_cmpuint(r.b[3], ==, m.b[3]);
    return ldl_le_p(&r.b[4]) & ACK;
}

static void test_host_id_all_flows(void)
{
    QTestState *qts = start();

    /* Host 12: its own flows and HOST_ID_ALL's, not host 13's. */
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 114, 4));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 200, 24));
    g_assert_false(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 110, 8));
    g_assert_false(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 220, 8));
    /* Host 35 (ETHFW): rchan 61 with HOST_ID_ALL flows. */
    g_assert_true(rx_ch_cfg_r5(qts, 61, 114, 16));
    g_assert_true(rx_ch_cfg_r5(qts, 61, 0, 0));
    /* Not its flows (host 12's, 13's), not its rchan (host 12's 4). */
    g_assert_false(rx_ch_cfg_r5(qts, 61, 82, 4));
    g_assert_false(rx_ch_cfg_r5(qts, 61, 100, 4));
    g_assert_false(rx_ch_cfg_r5(qts, 4, 114, 4));
    qtest_quit(qts);
}

static void test_flow_psil(void)
{
    QTestState *qts = start();

    /* Flows: gp 82, the default flow of rchan 4; not 81 or 98. */
    g_assert_true(flow_cfg(qts, 0x7ffff, 82, CQ));
    g_assert_true(flow_cfg(qts, 0x20, 4, 345));
    g_assert_false(flow_cfg(qts, 0x20, 81, CQ));
    g_assert_false(flow_cfg(qts, 0x20, 98, CQ));
    /* A destination ring not the host's. */
    g_assert_false(flow_cfg(qts, 0x20, 82, 100));
    g_assert_true(flow_cfg(qts, 0x0, 82, 100));

    /* navss_psil_pair() for the memcpy pair 0: 0x1000 -> 0x9000. */
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9002));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1002, 0x9000));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1002, 0x9002));
    /* Not the host's tchan 1; the UDMAP's nav_id is not the NAVSS's. */
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1001, 0x9001));
    g_assert_false(psil(qts, PSIL_PAIR, UDMAP_DEV, 0x1004, 0x9004));
    /*
     * A thread no model registers: NAK. 0xca80/0x4a80 are unassigned in
     * TI's 11.02.18 k3-psil-j784s4.c (main SA2UL's 0xca40/0x4a40 are the
     * SA2UL model's since it exists).
     */
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0xca80, 0x9004));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1004, 0x4a80));
    /* Unpair what was paired, once. */
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_false(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    /* Reset forgets the pairs. */
    qtest_system_reset(qts);
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_false(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1002, 0x9002));
    qtest_quit(qts);
}

/* The end-to-end memcpy, through the ring accelerator and the INTA. */

static bool ring_cfg(QTestState *qts, uint32_t valid, uint16_t ring,
                     uint64_t base, uint32_t count)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], count);
    m.b[28] = 1;                        /* mode: MESSAGE */
    m.b[29] = 1;                        /* size: 8-byte elements */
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
    m.b[26] = 0;                        /* vint_status_bit */
    m.b[27] = 0xff;
    return tisci(qts, &m);
}

/*
 * The secure proxy's threshold and error events (TRM 10.2.6.2.10-11) into
 * the main INTA: global events 57 and 58 mapped to VINTs 57 and 58 bit 0
 * by RM_IRQ_SET of two empty rings (the only way the model maps an INTA
 * event), then thread 11's SCFG EVT_MAP THR_EVT 57 and thread 13's
 * ERR_EVT 58.
 */
#define SP_SCFG_EVT(t)      (0x32800000ULL + 0x1004 + (t) * 0x1000)
#define SP_THR(t)           (SP_RT(t) + 4)
#define INTA_STATUS(v)      (INTA_VINT(v) + 0x10)

static void test_sec_proxy_events(void)
{
    QTestState *qts = start();
    Msg m = msg(0x0002);

    /*
     * This case plays TIFS as well as the host: EVT_MAP, THR_CNT and
     * clearing ERROR are TIFS's (firewalls 4688 / 4704, "tifs,rwcd" and
     * "everyone,r", TISCI J784S4 Firewall Descriptions), so qtest is no
     * host on them here (ti-j784s4-fwl's qtest-host-fwls emptied).
     */
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'qtest-host-fwls', 'value': '' } }"));
    g_assert_true(irq_set(qts, 0x3c, RINGACC_DEV, CQ, 0, 0, INTA_DEV, 57,
                          57));
    g_assert_true(irq_set(qts, 0x3c, RINGACC_DEV, 879, 0, 0, INTA_DEV, 58,
                          58));
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_EVT(TISCI_RX)), ==,
                    0xffffffff);
    qtest_writel(qts, SP_SCFG_EVT(TISCI_RX), 0xffff0000 | 57);
    qtest_writel(qts, SP_SCFG_EVT(TISCI_TX), (58u << 16) | 0xffff);

    /* THR_CNT 0: no event however many messages wait. */
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&m.b[4 * i]));
    }
    for (int i = 0; i < 100 && !(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff);
         i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, ==, 1);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 0);
    /* THR_CNT 2: not reached; 1: reached, the event rises. */
    qtest_writel(qts, SP_THR(TISCI_RX), 2);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 0);
    qtest_writel(qts, SP_THR(TISCI_RX), 1);
    g_assert_cmphex(qtest_readl(qts, SP_THR(TISCI_RX)), ==, 1);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 1);
    /* Reading the message empties the thread, the level falls. */
    qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 0);
    /* EVT_MAP THR_EVT 0xFFFF: no event, the next answer raises none. */
    qtest_writel(qts, SP_SCFG_EVT(TISCI_RX), 0xffffffff);
    m = msg(0x0002);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&m.b[4 * i]));
    }
    for (int i = 0; i < 100 && !(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff);
         i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 0);
    qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);

    /* Error event: a read of outbound thread 13, then RT STATUS 0. */
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(58)), ==, 0);
    qtest_readl(qts, SP_TARGET(TISCI_TX) + 4);
    g_assert_cmphex(qtest_readl(qts, SP_RT(TISCI_TX)) >> 31, ==, 1);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(58)), ==, 1);
    qtest_writel(qts, SP_RT(TISCI_TX), 0);
    g_assert_cmphex(qtest_readl(qts, SP_RT(TISCI_TX)) >> 31, ==, 0);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(58)), ==, 0);
    /* Moving ERR_EVT off 58 while in error lowers 58. */
    qtest_readl(qts, SP_TARGET(TISCI_TX) + 4);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(58)), ==, 1);
    qtest_writel(qts, SP_SCFG_EVT(TISCI_TX), 0xffffffff);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(58)), ==, 0);
    qtest_writel(qts, SP_RT(TISCI_TX), 0);
    qtest_quit(qts);
}

#define RAM                 0x80000000ULL
#define RING0_MEM           (RAM + 0x100000)
#define CQ_MEM              (RAM + 0x101000)
#define DESC                (RAM + 0x102000)
#define SRC                 (RAM + 0x200000)
#define DST                 (RAM + 0x300000)
#define SPI_RING_IRQ        (81 - 32)   /* NAVSS output 17, INTID 81 */

static void wait_occ(QTestState *qts, uint32_t ring, uint32_t occ)
{
    for (int i = 0; i < 500; i++) {
        if ((qtest_readl(qts, RING_RT(ring) + RING_OCC) & 0x1fffff) == occ) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_cmpuint(qtest_readl(qts, RING_RT(ring) + RING_OCC) & 0x1fffff,
                     ==, occ);
}

static void desc_write(QTestState *qts, uint64_t d, uint32_t ntr)
{
    uint8_t z[64 * 3 + 8] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, (3U << 30) | (ntr - 1));
    qtest_writel(qts, d + 4, (2U << 24) | 0x3fff);
    qtest_writel(qts, d + 8, CQ);
    /* Responses: 0xff until written. */
    for (uint32_t i = 0; i < ntr; i++) {
        qtest_writel(qts, d + 64 * (ntr + 1) + 4 * i, 0xff);
    }
}

static void tr_write(QTestState *qts, uint64_t d, uint32_t i, uint64_t src,
                     uint64_t dst, uint16_t cnt0, uint16_t cnt1, bool eop)
{
    uint64_t t = d + 64 * (1 + i);

    /* Type 15, EVENT_SIZE completion, CSF SUPR_EVT | EOL_ICNT0 (| EOP). */
    qtest_writel(qts, t, 15 | ((0x14U | (eop ? 0x80 : 0)) << 24));
    qtest_writew(qts, t + 4, cnt0);
    qtest_writew(qts, t + 6, cnt1);
    qtest_writeq(qts, t + 8, src);
    qtest_writel(qts, t + 16, cnt0);
    qtest_writew(qts, t + 20, 1);
    qtest_writew(qts, t + 22, 1);
    qtest_writel(qts, t + 36, cnt0);
    qtest_writeq(qts, t + 40, dst);
    qtest_writew(qts, t + 56, cnt0);
    qtest_writew(qts, t + 58, cnt1);
    qtest_writew(qts, t + 60, 1);
    qtest_writew(qts, t + 62, 1);
}

/*
 * The register groups of the DMA model (register workbook sheets
 * 208-210): the GCFG
 * registers past the CAPs, the RT status and debug registers, and the
 * firmware's TCHAN, RCHAN and RFLOW configuration regions as views of
 * the TISCI-set state, main (0x30b00000, 0x30c00000, 0x30d00000) and MCU
 * (0x284a0000, 0x284c0000, 0x28400000).
 */
#define TCHAN_CFG(c)        (0x30b00000ULL + (c) * 0x100)
#define RCHAN_CFG(c)        (0x30c00000ULL + (c) * 0x100)
#define RFLOW_CFG(f)        (0x30d00000ULL + (f) * 0x40)
#define MCU_GCFG            0x285c0000ULL
#define MCU_TCHAN_CFG(c)    (0x284a0000ULL + (c) * 0x100)
#define MCU_RCHAN_CFG(c)    (0x284c0000ULL + (c) * 0x100)
#define MCU_RFLOW_CFG(f)    (0x28400000ULL + (f) * 0x40)

/*
 * TI's Linux on a remote RX flow (ti-cpsw-proxy-client on ETHFW's flow
 * 114, a HOST_ID_ALL flow): FLOW_CFG with every queue 0xffff
 * (TISCI_MSG_VALUE_RM_UDMAP_QNUM_SUPPRESS) and the valid bits set, the
 * real rings at enable, 0xffff again at disable (TI 11.02.18
 * k3-udma-glue.c l.816-822, 1346-1347, 1386-1387). 0xffff needs no
 * ownership; any other queue still must be the host's.
 */
#define FLOW_LINUX_VALID    0x3fc2f
#define FLOW_RINGS_VALID    0x3c020

static void test_flow_qnum_suppress(void)
{
    QTestState *qts = start();

    g_assert_true(flow_cfg_rings(qts, FLOW_LINUX_VALID, 114, 0xffff, 0xffff));
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114)) & 0xffff, ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114) + 0x0c), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114) + 0x10), ==, 0xffffffff);
    /* Enable: the host's own rings. */
    g_assert_true(flow_cfg_rings(qts, FLOW_RINGS_VALID, 114, CQ, CQ));
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114)) & 0xffff, ==, CQ);
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114) + 0x0c), ==,
                    CQ << 16 | CQ);
    /* Disable. */
    g_assert_true(flow_cfg_rings(qts, FLOW_RINGS_VALID, 114, 0xffff, 0xffff));
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114)) & 0xffff, ==, 0xffff);
    /* A ring not the host's (100) still NAKs, beside a suppressed one. */
    g_assert_false(flow_cfg_rings(qts, FLOW_RINGS_VALID, 114, 0xffff, 100));
    g_assert_false(flow_cfg_rings(qts, FLOW_RINGS_VALID, 114, 100, 0xffff));
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(114)) & 0xffff, ==, 0xffff);
    qtest_quit(qts);
}

/*
 * Ring monitors set up by the firmware (TISCI rm_ra.html RM_RING_MON_CFG:
 * the monitor registers are read-only to the host) and their event mapped
 * by RM_IRQ_SET of src_index 1024 + monitor (PDK udma_event.c,
 * TISCI_RINGACC0_MON_IRQ_SRC_IDX_START): TRM 10.2.4.2.5.1 threshold mode
 * raises the event while either threshold is broken (HW-VERIFY(dma) at
 * ti_k3_mon_level());
 * push/pop mode counts pushes in DATA0 and pops in DATA1.
 */
#define MON(m)              (0x32000000ULL + (m) * 0x1000)

static bool mon_cfg(QTestState *qts, uint32_t valid, uint16_t index,
                    uint8_t mode, uint16_t queue, uint32_t d0, uint32_t d1)
{
    Msg m = msg(RING_MON_CFG);

    stl_le_p(&m.b[8], valid);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], index);
    m.b[16] = 0;                        /* source: element count */
    m.b[17] = mode;
    stw_le_p(&m.b[18], queue);
    stl_le_p(&m.b[20], d0);
    stl_le_p(&m.b[24], d1);
    return tisci(qts, &m);
}

static void test_ring_monitor(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    /* thresholds: low 1, high 2, on monitor 1 */
    g_assert_true(mon_cfg(qts, 0x1f, 1, 2, CQ, 1, 2));
    g_assert_cmphex(qtest_readl(qts, MON(1)) & 0xffff, ==, 2);
    g_assert_cmphex(qtest_readl(qts, MON(1) + 4), ==, CQ);
    g_assert_cmphex(qtest_readl(qts, MON(1) + 8), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MON(1) + 0xc), ==, 2);
    g_assert_true(irq_set(qts, 0x3c, RINGACC_DEV, 1024 + 1, 0, 0, INTA_DEV,
                          57, 57));
    g_assert_cmphex(qtest_readl(qts, MON(1)) >> 16, ==, 57);
    /* the empty ring is below the low threshold: the event is up */
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 1);
    for (int i = 0; i < 3; i++) {
        qtest_writeq(qts, RING_FIFO(CQ) + FIFO_TAIL + 0x1f8, 0x100 + i);
        g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, i == 2);
    }
    /*
     * back within the thresholds (2, 1) the event goes down, below the low
     * one (0) up again (PDK's low-threshold case waits for that interrupt)
     */
    qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 0);
    qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 0);
    qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8);
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(57)), ==, 1);

    /* push/pop statistics on monitor 0; thresholds ignored in mode 1 */
    g_assert_true(mon_cfg(qts, 0x1f, 0, 1, CQ, 7, 7));
    g_assert_cmphex(qtest_readl(qts, MON(0) + 8), ==, 0);
    qtest_writeq(qts, RING_FIFO(CQ) + FIFO_TAIL + 0x1f8, 1);
    qtest_writeq(qts, RING_FIFO(CQ) + FIFO_TAIL + 0x1f8, 2);
    qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8);
    g_assert_cmphex(qtest_readl(qts, MON(0) + 8), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MON(0) + 0xc), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MON(0) + 8), ==, 0);
    /* a monitor not the host's (3) is refused */
    g_assert_false(mon_cfg(qts, 0x1f, 3, 1, CQ, 0, 0));
    qtest_quit(qts);
}

/*
 * What TI's PDK UDMA unit test (udma_unit_testapp, mcu1_0) sends that the
 * model refused before (cases 9595, 3707, 13690, 13853, 13844, 13990,
 * 14264, 14345, 14369):
 * - RM_UDMAP_TX_CH_CFG with txcq_qnum 0xffff, TISCI_MSG_VALUE_RM_NULL_
 *   RING_TYPE (PDK udma_ch.c Udma_chConfigTx(): a TX channel with no
 *   teardown CQ): taken, TCHAN_TCQ reads 0xffff; a ring not the host's
 *   is still refused.
 * - RM_IRQ_SET/RELEASE (event-map form) of the UDMAP's error events and
 *   flow ID firewall event, src_index TISCI_UDMAP0_TX_EOES (512 + tchan),
 *   RX_EOES (1152 + rchan), RX_FLOW_EOES (1280) (PDK sciclient soc/V6
 *   sciclient_fmwMsgParams.h): TEOES_j, REOES_j and RFLOWFWOES take the
 *   global event; a tchan not the host's is refused.
 * - RM_PSIL_PAIR/UNPAIR of a main UDMAP tchan with the MCU CPSW's
 *   destination thread 0xf000 (TRM 5.5.26.2.2: either NAVSS's endpoints
 *   pair with the other's): TCHAN_THREAD names the peer, then 0.
 */
#define RM_IRQ_RELEASE      0x1001

static bool irq_release(QTestState *qts, uint16_t src_id, uint16_t src_index,
                        uint16_t vint, uint16_t gevt)
{
    Msg m = msg(RM_IRQ_RELEASE);

    stl_le_p(&m.b[8], 0x3c);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], src_index);
    stw_le_p(&m.b[20], INTA_DEV);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = 0;
    m.b[27] = 0xff;
    return tisci(qts, &m);
}

static void test_pdk_unit_rm(void)
{
    QTestState *qts = start();

    /* null completion queue (valid 0x4e3f: with the CQ bit 5) */
    g_assert_true(tx_ch_cfg(qts, 0x4e3f, UDMAP_DEV, 0, 2, 0xffff));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x14), ==, 0xffff);
    g_assert_false(tx_ch_cfg(qts, 0x4e3f, UDMAP_DEV, 0, 2, 1));

    /* error events and the flow firewall event */
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x80), ==, 0xffff);
    g_assert_true(irq_set(qts, 0x3c, UDMAP_DEV, 1280, 0, 0, INTA_DEV, 57,
                          57));
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x80), ==, 57);
    g_assert_true(irq_set(qts, 0x3c, UDMAP_DEV, 512 + 0, 0, 0, INTA_DEV, 58,
                          58));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x60), ==, 58);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x20), ==, 0xffff);
    g_assert_true(irq_set(qts, 0x3c, UDMAP_DEV, 1152 + 2, 0, 0, INTA_DEV, 59,
                          59));
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(2) + 0x60), ==, 59);
    /* tchan 1 is not host 12's */
    g_assert_false(irq_set(qts, 0x3c, UDMAP_DEV, 512 + 1, 0, 0, INTA_DEV, 60,
                           60));
    g_assert_true(irq_release(qts, UDMAP_DEV, 1280, 57, 57));
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x80), ==, 0xffff);
    g_assert_false(irq_release(qts, UDMAP_DEV, 1280, 57, 57));
    g_assert_true(irq_release(qts, UDMAP_DEV, 512 + 0, 58, 58));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x60), ==, 0xffff);

    /* a main tchan with the MCU CPSW's destination thread */
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0xf000));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x68), ==, 0xf000);
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1002, 0xf000));
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1000, 0xf000));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x68), ==, 0);
    g_assert_false(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1000, 0xf000));
    qtest_quit(qts);
}

static void test_gcfg_regs(void)
{
    QTestState *qts = start();
    static const uint64_t gcfg[] = { GCFG, MCU_GCFG };

    for (int i = 0; i < 2; i++) {
        uint64_t g = gcfg[i];

        /* PERF0-3, PM0-1, DBGADDR, DBGDATA, RFLOWFWSTAT resets */
        g_assert_cmphex(qtest_readl(qts, g + 0x40), ==, 0x80008);
        g_assert_cmphex(qtest_readl(qts, g + 0x44), ==, 0x80008);
        g_assert_cmphex(qtest_readl(qts, g + 0x48), ==, 0x100000);
        g_assert_cmphex(qtest_readl(qts, g + 0x4c), ==, 0x10);
        g_assert_cmphex(qtest_readl(qts, g + 0x60), ==, 0);
        g_assert_cmphex(qtest_readl(qts, g + 0x64), ==, 0);
        g_assert_cmphex(qtest_readl(qts, g + 0x78), ==, 0);
        g_assert_cmphex(qtest_readl(qts, g + 0x7c), ==, 0);
        g_assert_cmphex(qtest_readl(qts, g + 0x88), ==, 0);
        /* R/W fields only */
        qtest_writel(qts, g + 0x40, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x40), ==, 0xff00ff);
        qtest_writel(qts, g + 0x48, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x48), ==, 0xff0000);
        qtest_writel(qts, g + 0x4c, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x4c), ==, 0xff);
        qtest_writel(qts, g + 0x64, 0xdeadbeef);
        g_assert_cmphex(qtest_readl(qts, g + 0x64), ==, 0xdeadbeef);
        qtest_writel(qts, g + 0x78, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x78), ==, 0x8000ffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x7c), ==, 0);
        qtest_writel(qts, g + 0x7c, 0x1234);
        g_assert_cmphex(qtest_readl(qts, g + 0x7c), ==, 0);
        qtest_writel(qts, g + 0x04, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x04), ==, 0xffff);
        qtest_writel(qts, g + 0x08, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x08), ==, 3);
        qtest_writel(qts, g + 0x10, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x10), ==, 0x8000ffff);
        qtest_writel(qts, g + 0x88, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, g + 0x88), ==, 0xbfff01ff);
    }
    qtest_quit(qts);
}

/* a main NAVSS register through its VIRT_ALIAS_n window */
#define UDMAP_VA(n, a)      (0x4b00000000ULL + 0x10000000ULL * (n) + \
                             ((a) - 0x30000000ULL))
#define MCU_RCHANRT(c)      (0x2a800000ULL + (c) * 0x1000)
#define MCU_TCHANRT(c)      (0x2aa00000ULL + (c) * 0x1000)

/*
 * The registers whose effect QEMU has not (bus attributes, throttling,
 * clock gating, FIFO depth, Rx scheduling bins, debug and state data):
 * TI's reset and R/W fields on the main UDMAP (base and a VIRT_ALIAS
 * view) and the MCU one, and a system reset restores them.
 */
static void test_attr_regs(void)
{
    QTestState *qts = start();
    static const struct {
        uint64_t tch, rch, gcfg;
        uint32_t fdepth;
    } u[] = {
        { TCHAN_CFG(84), RCHAN_CFG(81), GCFG, 0x1000 },
        { MCU_TCHAN_CFG(47), MCU_RCHAN_CFG(47), MCU_GCFG, 0x400 },
    };

    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 2; i++) {
            /* TPRI_CTRL / RPRI_CTRL, RST_SCHED, TCREDIT, TFIFO_DEPTH */
            g_assert_cmphex(qtest_readl(qts, u[i].tch + 0x64), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].rch + 0x64), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].rch + 0x80), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].tch + 0x04), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].tch + 0x70), ==,
                            u[i].fdepth);
            /* GCFG UTC_CTRL, PERF0-3, PM0-1, DBGADDR, DBGDATA */
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x1c), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x40), ==, 0x80008);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x44), ==, 0x80008);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x48), ==,
                            0x100000);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x4c), ==, 0x10);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x60), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x64), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x78), ==, 0);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x7c), ==, 0);
            if (pass) {
                continue;
            }
            /* only the R/W fields take a write */
            qtest_writel(qts, u[i].tch + 0x64, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].tch + 0x64), ==,
                            0x7007000f);
            qtest_writel(qts, u[i].rch + 0x64, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].rch + 0x64), ==,
                            0x7007000f);
            qtest_writel(qts, u[i].rch + 0x80, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].rch + 0x80), ==, 3);
            qtest_writel(qts, u[i].tch + 0x04, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].tch + 0x04), ==, 7);
            /* FDEPTH 12:0 main, 10:0 MCU (sheets 209 / 208) */
            qtest_writel(qts, u[i].tch + 0x70, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].tch + 0x70), ==,
                            u[i].fdepth * 2 - 1);
            qtest_writel(qts, u[i].gcfg + 0x1c, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x1c), ==, 0xffff);
            qtest_writel(qts, u[i].gcfg + 0x44, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x44), ==, 0xff00ff);
            qtest_writel(qts, u[i].gcfg + 0x60, 0xa5a5a5a5);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x60), ==,
                            0xa5a5a5a5);
            qtest_writel(qts, u[i].gcfg + 0x78, 0x80000302);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x78), ==,
                            0x80000302);
            g_assert_cmphex(qtest_readl(qts, u[i].gcfg + 0x7c), ==, 0);
        }
        if (pass) {
            break;
        }

        /* VIRT_ALIAS_5 and VIRT_ALIAS_15 reach the same registers */
        qtest_writel(qts, UDMAP_VA(5, TCHAN_CFG(3)) + 0x64, 0x30020005);
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(3) + 0x64), ==,
                        0x30020005);
        qtest_writel(qts, UDMAP_VA(15, RCHAN_CFG(3)) + 0x80, 2);
        g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(3) + 0x80), ==, 2);
        qtest_writel(qts, UDMAP_VA(15, TCHAN_CFG(3)) + 0x70, 0x800);
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(3) + 0x70), ==, 0x800);
        g_assert_cmphex(qtest_readl(qts, UDMAP_VA(5, GCFG) + 0x60), ==,
                        0xa5a5a5a5);
        qtest_writel(qts, UDMAP_VA(5, GCFG) + 0x4c, 0x22);
        g_assert_cmphex(qtest_readl(qts, GCFG + 0x4c), ==, 0x22);
        g_assert_cmphex(qtest_readl(qts, UDMAP_VA(15, GCFG) + 0x7c), ==, 0);

        /*
         * The ring accelerators' RING_ORDERID_j (REPLACE 4, ORDERID 3:0,
         * sheets 201 / 200): a bus attribute, stored; main ring 1023
         * (and through VIRT_ALIAS_2), MCU ring 285.
         */
        g_assert_cmphex(qtest_readl(qts, 0x31080000ULL + 1023 * 0x100 + 0x50),
                        ==, 0);
        g_assert_cmphex(qtest_readl(qts, 0x28440000ULL + 285 * 0x100 + 0x50),
                        ==, 0);
        qtest_writel(qts, UDMAP_VA(2, 0x31080000ULL + 1023 * 0x100) + 0x50,
                     0xffffffff);
        g_assert_cmphex(qtest_readl(qts, 0x31080000ULL + 1023 * 0x100 + 0x50),
                        ==, 0x1f);
        qtest_writel(qts, 0x28440000ULL + 285 * 0x100 + 0x50, 0x13);
        g_assert_cmphex(qtest_readl(qts, 0x28440000ULL + 285 * 0x100 + 0x50),
                        ==, 0x13);

        /* STDATA_j_k of the MCU channels: read 0, a write changes nothing */
        for (uint32_t off = 0x80; off < 0x200; off += 0x17c) {
            qtest_writel(qts, MCU_TCHANRT(47) + off, 0xffffffff);
            qtest_writel(qts, MCU_RCHANRT(47) + off, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, MCU_TCHANRT(47) + off), ==, 0);
            g_assert_cmphex(qtest_readl(qts, MCU_RCHANRT(47) + off), ==, 0);
            qtest_writel(qts, UDMAP_VA(9, TCHANRT(84)) + off, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, TCHANRT(84) + off), ==, 0);
        }
        qtest_system_reset(qts);
    }
    g_assert_cmphex(qtest_readl(qts, 0x31080000ULL + 1023 * 0x100 + 0x50),
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x28440000ULL + 285 * 0x100 + 0x50),
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(3) + 0x70), ==, 0x1000);
    qtest_quit(qts);
}

static void test_rt_regs(void)
{
    QTestState *qts = start();

    /* SWTRIG is write-only; STATUS0/1 and STDATA read 0, writes ignored. */
    qtest_writel(qts, TCHANRT(0) + 0x08, 1);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + 0x08), ==, 0);
    for (uint32_t off = 0x40; off < 0x200; off += 4) {
        if (off == 0x48) {
            off = 0x80;
        }
        qtest_writel(qts, TCHANRT(0) + off, 0xffffffff);
        qtest_writel(qts, RCHANRT(0) + off, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + off), ==, 0);
        g_assert_cmphex(qtest_readl(qts, RCHANRT(0) + off), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0);
    /* CTL bit 0 (ERROR) is access R: a 1 written does not set it */
    qtest_writel(qts, TCHANRT(0) + RT_CTL, 0x80000001);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0x80000000);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, 0x80000001);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(0) + RT_CTL), ==, 0x80000000);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, 0);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, 0);
    qtest_quit(qts);
}

/*
 * TCHANRT/RCHANRT STATUS0_j (0x40) and STATUS1_j (0x44), workbook sheets
 * 208/209: a read-only view with no field given (all reserved, reset 0h).
 * Every channel of both UDMAPs at the base windows (main: 0x35000000,
 * 0x34000000, 85 tchans and 82 rchans by CAP2; MCU: 0x2aa00000,
 * 0x2a800000, 48 and 48), and the first and last channel of each main
 * alias bank (ALIAS64K: one channel per 64 KB at 0x4a50000000 and
 * 0x4a40000000; VIRT_ALIAS_0-15 at 0x4b00000000 + 0x10000000 n + (base
 * - 0x30000000)): 0 at reset, 0 after a write of all ones.
 */
static void rt_status_check(QTestState *qts, uint64_t chan0)
{
    for (uint32_t off = 0x40; off <= 0x44; off += 4) {
        qtest_writel(qts, chan0 + off, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, chan0 + off), ==, 0);
    }
}

static void test_rt_status(void)
{
    static const struct {
        uint64_t gcfg, tchanrt, rchanrt;
        uint32_t ntx, nrx;
    } u[] = {
        { GCFG, 0x35000000ULL, 0x34000000ULL, 85, 82 },
        { MCU_GCFG, 0x2aa00000ULL, 0x2a800000ULL, 48, 48 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(u); i++) {
        uint32_t cap2 = qtest_readl(qts, u[i].gcfg + 0x28);

        /* the channel counts as CAP2 gives them: TCHAN 8:0, RCHAN 26:18 */
        g_assert_cmpuint(cap2 & 0x1ff, ==, u[i].ntx);
        g_assert_cmpuint((cap2 >> 18) & 0x1ff, ==, u[i].nrx);
        for (uint32_t c = 0; c < u[i].ntx; c++) {
            rt_status_check(qts, u[i].tchanrt + c * 0x1000);
        }
        for (uint32_t c = 0; c < u[i].nrx; c++) {
            rt_status_check(qts, u[i].rchanrt + c * 0x1000);
        }
    }
    /* main ALIAS64K banks */
    rt_status_check(qts, 0x4a50000000ULL);
    rt_status_check(qts, 0x4a50000000ULL + 84 * 0x10000);
    rt_status_check(qts, 0x4a40000000ULL);
    rt_status_check(qts, 0x4a40000000ULL + 81 * 0x10000);
    /* main VIRT_ALIAS_0-15 banks */
    for (uint64_t n = 0; n < 16; n++) {
        uint64_t v = 0x4b00000000ULL + 0x10000000ULL * n;

        rt_status_check(qts, v + 0x05000000);
        rt_status_check(qts, v + 0x05000000 + 84 * 0x1000);
        rt_status_check(qts, v + 0x04000000);
        rt_status_check(qts, v + 0x04000000 + 81 * 0x1000);
    }
    /* the writes above changed nothing else: CTL still 0 */
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(81) + RT_CTL), ==, 0);
    qtest_quit(qts);
}

static void test_cfg_regions(void)
{
    QTestState *qts = start();

    /* Resets: main and MCU (TFIFO_DEPTH 1000h / 400h) */
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x00), ==, 0x400);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(84) + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x14), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x20), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x60), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x64), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x68), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x70), ==, 0x1000);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x80), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(81) + 0x00), ==, 0x400);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(0) + 0x20), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(0) + 0x60), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(0) + 0xf0), ==, 0x40000000);
    for (int r = 0; r < 8; r++) {
        g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(223) + r * 4), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, MCU_TCHAN_CFG(47) + 0x00), ==, 0x400);
    g_assert_cmphex(qtest_readl(qts, MCU_TCHAN_CFG(0) + 0x70), ==, 0x400);
    g_assert_cmphex(qtest_readl(qts, MCU_RCHAN_CFG(47) + 0xf0), ==,
                    0x40000000);
    g_assert_cmphex(qtest_readl(qts, MCU_RFLOW_CFG(95)), ==, 0);

    /* TISCI's configuration shows in the registers */
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 4, 2, CQ, 82, 16));
    /* TCFG: type 12, burst 3, fetch 4 */
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x00), ==,
                    (BCOPY << 16) | (3 << 10) | 4);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x14), ==, CQ);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(4) + 0x00), ==,
                    (2 << 16) | (3 << 10) | 4);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(4) + 0x14), ==, CQ);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(4) + 0xf0), ==,
                    (16 << 16) | 82);
    g_assert_true(flow_cfg(qts, 1U << 5, 82, CQ));
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(82)), ==, CQ);
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x68), ==, 0x9000);
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x68), ==, 0);

    /* Writes store the R/W fields */
    qtest_writel(qts, TCHAN_CFG(1) + 0x00, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(1) + 0x00), ==, 0xe30f0f7f);
    qtest_writel(qts, RCHAN_CFG(1) + 0x00, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(1) + 0x00), ==, 0x830fcc7f);
    qtest_writel(qts, TCHAN_CFG(1) + 0x04, 0xff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(1) + 0x04), ==, 7);
    qtest_writel(qts, TCHAN_CFG(1) + 0x64, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(1) + 0x64), ==, 0x7007000f);
    qtest_writel(qts, TCHAN_CFG(1) + 0x70, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(1) + 0x70), ==, 0x1fff);
    qtest_writel(qts, TCHAN_CFG(1) + 0x80, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(1) + 0x80), ==, 3);
    qtest_writel(qts, TCHAN_CFG(1) + 0x68, 0x12345);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(1) + 0x68), ==, 0x2345);
    qtest_writel(qts, RCHAN_CFG(1) + 0xf0, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(1) + 0xf0), ==, 0x7fff3fff);
    qtest_writel(qts, RFLOW_CFG(5) + 0x00, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(5) + 0x00), ==, 0x7fffffff);
    qtest_writel(qts, RFLOW_CFG(5) + 0x08, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(5) + 0x08), ==, 0x77770007);
    for (int r = 1; r < 8; r++) {
        if (r != 2) {
            qtest_writel(qts, RFLOW_CFG(6) + r * 4, 0x11112222 * r);
            g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(6) + r * 4), ==,
                            0x11112222 * r);
        }
    }
    /*
     * TCFG_j/RCFG_j and TCQ_j/RCQ_j written while the channel is enabled:
     * ignored (the workbook's "may only be written when the channel is
     * disabled" is their text); the other registers take the write
     */
    {
        uint32_t tcfg = qtest_readl(qts, TCHAN_CFG(0));
        uint32_t tcq = qtest_readl(qts, TCHAN_CFG(0) + 0x14);
        uint32_t rcq = qtest_readl(qts, RCHAN_CFG(4) + 0x14);

        qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
        qtest_writel(qts, TCHAN_CFG(0), tcfg ^ 0x7f);
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0)), ==, tcfg);
        qtest_writel(qts, TCHAN_CFG(0) + 0x14, 0x56);
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x14), ==, tcq);
        qtest_writel(qts, TCHAN_CFG(0) + 0x60, 0x57);
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x60), ==, 0x57);
        qtest_writel(qts, TCHANRT(0) + RT_CTL, 0);
        qtest_writel(qts, RCHANRT(4) + RT_CTL, CTL_EN);
        qtest_writel(qts, RCHAN_CFG(4) + 0x14, 0x58);
        g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(4) + 0x14), ==, rcq);
        qtest_writel(qts, RCHANRT(4) + RT_CTL, 0);
        qtest_writel(qts, RCHAN_CFG(4) + 0x14, 0x58);
        g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(4) + 0x14), ==, 0x58);
    }
    qtest_writel(qts, TCHAN_CFG(0) + 0x14, 0x55);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(0) + 0x14), ==, 0x55);
    qtest_quit(qts);
}

static void test_memcpy(void)
{
    QTestState *qts = start();
    const uint32_t len = 100000, cnt0 = 32768, cnt1 = len / cnt0;
    g_autofree uint8_t *src = g_malloc(len);
    g_autofree uint8_t *dst = g_malloc(len);

    qtest_irq_intercept_in(qts, GIC_PATH);

    /* udma_alloc_tx_resources(): both rings, MESSAGE mode, 16 x 8 bytes. */
    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(0) + RT_CTL), ==, 0);
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    /* request_irq(): router input 56 to output 17, ring 878 to VINT 56. */
    g_assert_true(irq_set(qts, 0x3, INTR_DEV, 56, INTR_DEV, 17, 0, 0, 0));
    g_assert_true(irq_set(qts, 0x3c, RINGACC_DEV, CQ, 0, 0, INTA_DEV, 56,
                          56));
    qtest_writeq(qts, INTA_VINT(56) + 0x0, 1);
    /* udma_reset_rings(): count only. */
    g_assert_true(ring_cfg(qts, 0x4, 0, 0, 16));
    g_assert_true(ring_cfg(qts, 0x4, CQ, 0, 16));
    g_assert_false(qtest_get_irq(qts, SPI_RING_IRQ));

    /* One TR: 4 KiB. udma_start(): push, rchan EN, tchan EN. */
    for (uint32_t i = 0; i < len; i++) {
        src[i] = (i * 13 + (i >> 10)) & 0xff;
    }
    qtest_memwrite(qts, SRC, src, len);
    desc_write(qts, DESC, 1);
    tr_write(qts, DESC, 0, SRC, DST, 4096, 1, true);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
    wait_occ(qts, CQ, 1);
    g_assert_true(qtest_get_irq(qts, SPI_RING_IRQ));
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    DESC);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_RING_IRQ));
    qtest_memread(qts, DST, dst, 4096);
    g_assert_cmpint(memcmp(src, dst, 4096), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 4096);
    /* udma_decrement_byte_counters(). */
    qtest_writel(qts, TCHANRT(0) + RT_BCNT, 4096);
    qtest_writel(qts, TCHANRT(0) + RT_SBCNT, 4096);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 0);

    /* Over 64 KiB: two TRs, pushed to the channel that stays enabled. */
    desc_write(qts, DESC, 2);
    tr_write(qts, DESC, 0, SRC, DST, cnt0, cnt1, false);
    tr_write(qts, DESC, 1, SRC + cnt0 * cnt1, DST + cnt0 * cnt1,
             len - cnt0 * cnt1, 1, true);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    DESC);
    qtest_memread(qts, DST, dst, len);
    g_assert_cmpint(memcmp(src, dst, len), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 192) & 0xff, ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 196) & 0xff, ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, len);

    /*
     * udma_stop(): EN | TDOWN, the teardown-complete message on 878; a
     * graceful teardown, bit 31 (forced) clear (TRM §10.1.3.4).
     */
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN | CTL_TDOWN);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8) &
                    0xffffffff, ==, 0x00000001);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==, CTL_TDOWN);
    qtest_quit(qts);
}

/*
 * Emulation suspend (TRM SPRUJ52E 10.2.3.2.2.10, Table 10-115): GCFG
 * EMU_CTRL (offset 8, SOFT bit 1, FREE bit 0, reset 0; sheets 208/209,
 * the main GCFG also through its sixteen VIRT_ALIAS_n views at
 * 0x4B01150000 + 0x10000000 n) and the "emususp" input.
 * Input high with SOFT 1, FREE 0: a block copy pushed to an enabled
 * channel waits; input low, FREE 1 or SOFT 0: it runs.
 */
#define UDMAP_PATH          "/machine/soc/main-udmap"
#define EMU_CTRL            0x08
#define GCFG_VIRT(n)        (0x4b01150000ULL + 0x10000000ULL * (n))

static void emu_copy_push(QTestState *qts, uint32_t seed)
{
    uint8_t src[256];

    for (uint32_t i = 0; i < sizeof(src); i++) {
        src[i] = (i * 7 + seed) & 0xff;
    }
    qtest_memwrite(qts, SRC, src, sizeof(src));
    qtest_memset(qts, DST, 0, sizeof(src));
    desc_write(qts, DESC, 1);
    tr_write(qts, DESC, 0, SRC, DST, sizeof(src), 1, true);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
}

static void emu_copy_done(QTestState *qts, uint32_t seed)
{
    uint8_t dst[256];

    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    DESC);
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0);
    qtest_memread(qts, DST, dst, sizeof(dst));
    for (uint32_t i = 0; i < sizeof(dst); i++) {
        g_assert_cmphex(dst[i], ==, (i * 7 + seed) & 0xff);
    }
}

/* Suspended: the descriptor stays unrun, nothing completes. */
static void emu_copy_waits(QTestState *qts)
{
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(qts, 1000000);
        g_usleep(1000);
    }
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC) & 0x1fffff,
                     ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0xff);
    g_assert_cmphex(qtest_readl(qts, DST), ==, 0);
}

static void test_emu_suspend(void)
{
    QTestState *qts = start();

    /* Reset 0, SOFT/FREE R/W, the rest reads 0; one register in all views */
    g_assert_cmphex(qtest_readl(qts, GCFG + EMU_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_GCFG + EMU_CTRL), ==, 0);
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(qts, GCFG_VIRT(n) + EMU_CTRL), ==, 0);
    }
    qtest_writel(qts, GCFG_VIRT(5) + EMU_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, GCFG + EMU_CTRL), ==, 3);
    g_assert_cmphex(qtest_readl(qts, GCFG_VIRT(15) + EMU_CTRL), ==, 3);
    qtest_writel(qts, GCFG + EMU_CTRL, 0xfffffffe);
    g_assert_cmphex(qtest_readl(qts, GCFG_VIRT(0) + EMU_CTRL), ==, 2);
    qtest_writel(qts, MCU_GCFG + EMU_CTRL, 0xfffffffd);
    g_assert_cmphex(qtest_readl(qts, MCU_GCFG + EMU_CTRL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GCFG + EMU_CTRL), ==, 2);

    /* A block copy channel as in test_memcpy(), tchan and rchan 0. */
    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    g_assert_true(ring_cfg(qts, 0x4, 0, 0, 16));
    g_assert_true(ring_cfg(qts, 0x4, CQ, 0, 16));
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);

    /* Input low, SOFT 1: normal operation. */
    emu_copy_push(qts, 1);
    emu_copy_done(qts, 1);

    /* Input high, SOFT 1, FREE 0: suspended; FREE 1 resumes. */
    qtest_set_irq_in(qts, UDMAP_PATH, "emususp", 0, 1);
    emu_copy_push(qts, 2);
    emu_copy_waits(qts);
    qtest_writel(qts, GCFG + EMU_CTRL, 3);
    emu_copy_done(qts, 2);

    /* SOFT 1, FREE 0 again with the input high; the input low resumes. */
    qtest_writel(qts, GCFG + EMU_CTRL, 2);
    emu_copy_push(qts, 3);
    emu_copy_waits(qts);
    qtest_set_irq_in(qts, UDMAP_PATH, "emususp", 0, 0);
    emu_copy_done(qts, 3);

    /* Input high, SOFT 0 (FREE 0): normal operation. */
    qtest_writel(qts, GCFG + EMU_CTRL, 0);
    qtest_set_irq_in(qts, UDMAP_PATH, "emususp", 0, 1);
    emu_copy_push(qts, 4);
    emu_copy_done(qts, 4);

    /* Suspended through a VIRT_ALIAS view, resumed by SOFT 0. */
    qtest_writel(qts, GCFG_VIRT(9) + EMU_CTRL, 2);
    emu_copy_push(qts, 5);
    emu_copy_waits(qts);
    qtest_writel(qts, GCFG_VIRT(9) + EMU_CTRL, 0);
    emu_copy_done(qts, 5);

    /* Reset: EMU_CTRL back to 0. */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GCFG + EMU_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_GCFG + EMU_CTRL), ==, 0);
    qtest_quit(qts);
}

/*
 * Inbound trigger events (TRM 10.2.3.2.2.9.2, 10.2.3.2.5.1.1, Table
 * 10-114; TISCI J784S4 global events: NAVSS0_UDMAP_0 TRIGGER from 49152,
 * event 2n + g = Tx channel n global trigger g). tchan 0's TR waits for
 * global trigger 0 (TRIGGER0 = 1, type 3: the whole TR, Table 10-52);
 * block copy channel 2's TR completion event (its RCHAN ROES_2, as PDK
 * udma_soc.c blkCopyTrIrqOffset = RX_OES; its TOES_2 sends none) is that
 * trigger's number, so tchan 0's TR runs when tchan 2's is done. A TR
 * waiting for global trigger 1 does not run by trigger 0.
 */
#define TRIG_BASE           49152
#define RING1_MEM           (RAM + 0x103000)
#define DESC1               (RAM + 0x104000)
#define DESC2               (RAM + 0x105000)
#define CQ1_MEM             (RAM + 0x106000)

static void test_trigger_event(void)
{
    QTestState *qts = start();
    uint8_t src[256], dst[256];

    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, 2, RING1_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ + 1, CQ1_MEM, 16));
    for (int ch = 0; ch < 3; ch += 2) {
        g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, ch, BCOPY,
                                CQ + ch / 2));
        g_assert_true(rx_ch_cfg(qts, RX_VALID, ch, BCOPY, CQ + ch / 2, 0,
                                0));
        g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + ch,
                           0x9000 + ch));
    }
    for (int i = 0; i < 256; i++) {
        src[i] = i ^ 0x5a;
    }
    qtest_memwrite(qts, SRC, src, 256);
    memset(dst, 0, 256);
    qtest_memwrite(qts, DST, dst, 256);

    /* tchan 0: two descriptors, waiting for global trigger 0 and 1 */
    desc_write(qts, DESC, 1);
    tr_write(qts, DESC, 0, SRC, DST, 64, 1, true);
    qtest_writel(qts, DESC + 64, qtest_readl(qts, DESC + 64) |
                 (1U << 8) | (3U << 10));
    desc_write(qts, DESC2, 1);
    tr_write(qts, DESC2, 0, SRC + 64, DST + 64, 64, 1, true);
    qtest_writel(qts, DESC2 + 64, qtest_readl(qts, DESC2 + 64) |
                 (2U << 8) | (3U << 10));
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC2);
    for (int ch = 0; ch < 3; ch += 2) {
        qtest_writel(qts, RCHANRT(ch) + RT_CTL, CTL_EN);
        qtest_writel(qts, TCHANRT(ch) + RT_CTL, CTL_EN);
    }
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 0);

    /* tchan 2: a TR whose completion event is tchan 0's global trigger 0 */
    qtest_writel(qts, RCHAN_CFG(2) + 0x20, TRIG_BASE + 0);
    g_assert_cmphex(qtest_readl(qts, RCHAN_CFG(2) + 0x20), ==, TRIG_BASE);
    desc_write(qts, DESC1, 1);
    qtest_writel(qts, DESC1 + 8, CQ + 1);
    tr_write(qts, DESC1, 0, SRC + 128, DST + 128, 64, 1, true);
    /* CSF without SUPR_EVT: the completion event is sent */
    qtest_writel(qts, DESC1 + 64, 15 | (0x90U << 24));
    qtest_writeq(qts, RING_FIFO(2) + FIFO_TAIL + 0x1f8, DESC1);
    wait_occ(qts, CQ + 1, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(2) + RT_BCNT), ==, 64);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 64);
    qtest_memread(qts, DST, dst, 256);
    g_assert_cmpint(memcmp(dst, src, 64), ==, 0);
    g_assert_cmpint(memcmp(dst + 128, src + 128, 64), ==, 0);
    for (int i = 64; i < 128; i++) {
        g_assert_cmpuint(dst[i], ==, 0);    /* trigger 1 has not come */
    }

    /* global trigger 1 of tchan 0: event TRIG_BASE + 1 */
    qtest_writel(qts, RCHAN_CFG(2) + 0x20, TRIG_BASE + 1);
    desc_write(qts, DESC1, 1);
    qtest_writel(qts, DESC1 + 8, CQ + 1);
    tr_write(qts, DESC1, 0, SRC + 192, DST + 192, 64, 1, true);
    qtest_writel(qts, DESC1 + 64, 15 | (0x90U << 24));
    qtest_writeq(qts, RING_FIFO(2) + FIFO_TAIL + 0x1f8, DESC1);
    wait_occ(qts, CQ + 1, 2);
    wait_occ(qts, CQ, 2);
    qtest_memread(qts, DST, dst, 256);
    g_assert_cmpint(memcmp(dst, src, 256), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 128);
    qtest_quit(qts);
}

/*
 * The Tx scheduler: workbook sheet 209 TCHAN_TST_SCHED_j (0x80, PRIORITY
 * 1:0 R/W, reset 0h): four bins, 0 high to 3 low, strict priority between
 * them, round robin within one. Two block copy channels return every
 * descriptor to one ring, so the ring's order is the order they ran.
 * tchan 2 (A) has three descriptors, tchan 0 (B) two; B's first TR waits
 * for its global trigger 0, which A's first TR completion sends (rchan 2
 * ROES = 49152 + 2 * 0, as in /ti-k3-udmap/trigger-event). B is enabled
 * first and waits; then A: after A's first descriptor both request.
 */
#define SCH_A               2
#define SCH_B               0
#define SCH_DESC(i)         (RAM + 0x110000 + (i) * 0x400) /* A 0-2, B 3-4 */

static void sched_run(uint32_t prio_a, uint32_t prio_b, const int order[5])
{
    QTestState *qts = start();
    uint8_t src[5 * 64], dst[5 * 64];

    g_assert_true(ring_cfg(qts, 0x9f, SCH_B, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, SCH_A, RING1_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    for (int ch = 0; ch <= SCH_A; ch += SCH_A) {
        g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, ch, BCOPY, CQ));
        g_assert_true(rx_ch_cfg(qts, RX_VALID, ch, BCOPY, CQ, 0, 0));
        g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + ch,
                           0x9000 + ch));
        /* PRIORITY: reset 0, bits 31:2 reserved */
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(ch) + 0x80), ==, 0);
        qtest_writel(qts, TCHAN_CFG(ch) + 0x80, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(ch) + 0x80), ==, 3);
    }
    qtest_writel(qts, TCHAN_CFG(SCH_A) + 0x80, prio_a);
    qtest_writel(qts, TCHAN_CFG(SCH_B) + 0x80, prio_b);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(SCH_A) + 0x80), ==, prio_a);
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(SCH_B) + 0x80), ==, prio_b);
    qtest_writel(qts, RCHAN_CFG(SCH_A) + 0x20, TRIG_BASE + 2 * SCH_B);

    for (int i = 0; i < sizeof(src); i++) {
        src[i] = i * 11 + 5;
    }
    qtest_memwrite(qts, SRC, src, sizeof(src));
    memset(dst, 0, sizeof(dst));
    qtest_memwrite(qts, DST, dst, sizeof(dst));
    for (int i = 0; i < 5; i++) {
        desc_write(qts, SCH_DESC(i), 1);
        tr_write(qts, SCH_DESC(i), 0, SRC + 64 * i, DST + 64 * i, 64, 1,
                 true);
    }
    /* A's first TR sends its completion event (CSF without SUPR_EVT) */
    qtest_writel(qts, SCH_DESC(0) + 64, 15 | (0x90U << 24));
    /* B's first TR waits for global trigger 0 (TRIGGER0 1, type 3) */
    qtest_writel(qts, SCH_DESC(3) + 64, qtest_readl(qts, SCH_DESC(3) + 64) |
                 (1U << 8) | (3U << 10));
    for (int i = 0; i < 3; i++) {
        qtest_writeq(qts, RING_FIFO(SCH_A) + FIFO_TAIL + 0x1f8, SCH_DESC(i));
    }
    for (int i = 3; i < 5; i++) {
        qtest_writeq(qts, RING_FIFO(SCH_B) + FIFO_TAIL + 0x1f8, SCH_DESC(i));
    }

    qtest_writel(qts, RCHANRT(SCH_B) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(SCH_B) + RT_CTL, CTL_EN);
    qtest_clock_step(qts, 1000000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    qtest_writel(qts, RCHANRT(SCH_A) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(SCH_A) + RT_CTL, CTL_EN);
    wait_occ(qts, CQ, 5);
    for (int k = 0; k < 5; k++) {
        g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8),
                        ==, SCH_DESC(order[k]));
    }
    qtest_memread(qts, DST, dst, sizeof(dst));
    g_assert_cmpint(memcmp(src, dst, sizeof(src)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(SCH_A) + RT_PCNT), ==, 3);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(SCH_B) + RT_PCNT), ==, 2);
    qtest_quit(qts);
}

static void test_tx_sched(void)
{
    /* B in the high bin, A low: B's two go before A's second */
    static const int b_high[5] = { 0, 3, 4, 1, 2 };
    /* A high, B low: A's three first */
    static const int a_high[5] = { 0, 1, 2, 3, 4 };
    /* one bin: round robin, a descriptor a turn */
    static const int same[5] = { 0, 3, 1, 4, 2 };

    sched_run(3, 0, b_high);
    sched_run(0, 3, a_high);
    sched_run(2, 2, same);
}

/*
 * A rejected descriptor (not TR mode) whose return ring is the tchan's own
 * TX ring, or whose channel has its CQ set to that ring: the engine pops,
 * rejects and pushes it back for as long as the channel is enabled. Before
 * a fix that loop charged no budget and held the main loop,
 * so the next register read never returned. Now every run of the bottom
 * half is bounded and QEMU answers; clearing EN ends it.
 */
static void run_reject_loop(uint16_t cq, uint32_t ret_ring)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, cq));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, cq, 0, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    qtest_writel(qts, DESC, 0);         /* type 0: not a TR descriptor */
    qtest_writel(qts, DESC + 4, 0);
    qtest_writel(qts, DESC + 8, ret_ring);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);

    /* QEMU answers, again and again, while the loop goes on. */
    for (int i = 0; i < 20; i++) {
        g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL), ==,
                        CTL_EN | 1);
        g_assert_cmpuint(qtest_readl(qts, RING_RT(0) + RING_OCC) & 0x1fffff,
                         ==, 1);
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, GCFG), ==, 0x4e5a5a02);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_PCNT), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC) & 0x1fffff,
                     ==, 0);
    /* EN cleared: the loop stops, the descriptor is on the TX ring. */
    qtest_writel(qts, TCHANRT(0) + RT_CTL, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL) & CTL_EN, ==, 0);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(0) + FIFO_HEAD + 0x1f8), ==,
                    DESC);
    qtest_quit(qts);
}

static void test_reject_own_ring(void)
{
    run_reject_loop(CQ, 0);
}

static void test_reject_cq_own_ring(void)
{
    run_reject_loop(0, 0xffff);
}

/*
 * Packet mode over TISCI, as TI's 11.02.18 k3-udma-glue.c configures the
 * CPSW's channels (k3_udma_glue_cfg_tx_chn(), _cfg_rx_chn(),
 * _cfg_rx_flow()), with the PSI-L echo endpoint (a test device,
 * hw/dma/ti-k3-udmap-psil-echo.c) on threads no model registers.
 */
#define PKT_TX_VALID        0x0e1f      /* + filt_einfo/pswords, supr_tdpkt */
#define PKT_RX_VALID        0x061e      /* + flowid_start/cnt */
#define PKT_FLOW_VALID      0x3fc2f
#define PKT                 2
#define PKT_TCHAN           4
#define PKT_RCHAN           4
#define PKT_FLOW            82
#define PKT_CQ              880
#define PKT_RX              881
#define PKT_FDQ             882
/*
 * The echo endpoint on threads TI's 11.02.18 k3-psil-j784s4.c leaves
 * unassigned and no model registers (TX 0xca80-0xca87, RX 0x4a80: in
 * SA2_CPSW_PSILSS0's 0x4a00-0x4aff block but in its gap, TRM SPRUJ52E
 * Table 10-147). CPSW9G's 0xca00/0x4a00 are the CPSW model's,
 * main SA2UL's 0xca40-0xca41/0x4a40-0x4a43 the SA2UL
 * model's.
 */
#define EP_TX               0xca80
#define EP_RX               0x4a80
#define ECHO_ARGS           "-device ti-k3-psil-echo,udmap=/machine/soc/" \
                            "main-udmap,tx-thread=0xca80,tx-count=8," \
                            "rx-thread=0x4a80,rx-flow=82"
#define RING_DB             0x10

static QTestState *start_args(const char *args)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm %s", args);

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static bool pkt_tx_ch_cfg(QTestState *qts, uint16_t index, uint16_t cq)
{
    Msg m = msg(TX_CH_CFG);

    stl_le_p(&m.b[8], PKT_TX_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], index);
    m.b[20] = PKT;                      /* tx_chan_type */
    stw_le_p(&m.b[22], 32);             /* tx_fetch_size: hdesc_size / 4 */
    stw_le_p(&m.b[25], cq);
    return tisci(qts, &m);
}

static bool pkt_flow_cfg(QTestState *qts, uint16_t flow, uint16_t dest,
                         uint16_t fdq, uint8_t src_hi_sel)
{
    Msg m = msg(FLOW_CFG);

    stl_le_p(&m.b[8], PKT_FLOW_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], flow);
    m.b[16] = 1;                        /* rx_einfo_present */
    m.b[17] = 1;                        /* rx_psinfo_present */
    m.b[18] = 1;                        /* rx_error_handling: wait */
    stw_le_p(&m.b[22], dest);
    m.b[28] = src_hi_sel;               /* src_tag_hi_sel */
    m.b[29] = 4;                        /* src_tag_lo_sel: remote src tag */
    for (int i = 0; i < 4; i++) {
        stw_le_p(&m.b[32 + 2 * i], fdq);
    }
    return tisci(qts, &m);
}

static bool ring_cfg_mode(QTestState *qts, uint16_t ring, uint64_t base,
                          uint32_t count, uint8_t mode)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], count);
    m.b[28] = mode;
    m.b[29] = 1;
    return tisci(qts, &m);
}

static void test_pkt_cfg(void)
{
    QTestState *qts = start();

    /* Type 2 with Linux's valid bits; RX with rxcq 0xffff and a flow. */
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    /*
     * txcq 0xffff is TISCI_MSG_VALUE_RM_NULL_RING_TYPE, no CQ (PDK
     * udma_ch.c Udma_chConfigTx()): taken; a ring not the host's is not.
     */
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, 0xffff));
    g_assert_false(pkt_tx_ch_cfg(qts, PKT_TCHAN, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_false(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 1,
                             PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 0));
    g_assert_false(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, 100, 0));
    /* Without the echo device its threads have no endpoint: they NAK. */
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1004, EP_TX));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9004));
    qtest_quit(qts);
}

static void test_pkt_psil_pair(void)
{
    QTestState *qts = start_args(ECHO_ARGS);

    /* Registered endpoint threads ACK, in both directions, once each. */
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1004, EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1004, EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9004));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1005, EP_TX + 1));
    /* Taken threads, another peer: NAK. */
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1006, EP_TX));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1004, EP_TX + 2));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9005));
    /* Not registered (past the range, another endpoint): NAK. */
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1006, EP_TX + 8));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x4641, 0x9006));
    /* the MCU CPSW's thread pairs across the NAVSS (TRM 5.5.26.2.2) */
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1006, 0xf000));
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1006, 0xf000));
    /* Wrong direction, two endpoint threads, a tchan not the host's. */
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_TX + 3, 0x9006));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, EP_TX + 3));
    g_assert_false(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1001, EP_TX + 3));
    /* Unpair what was paired, once. */
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1005, EP_TX + 1));
    g_assert_false(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1005, EP_TX + 1));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1006, EP_TX + 1));
    qtest_quit(qts);
}

#define PKT_TXR_MEM         (RAM + 0x100000)
#define PKT_CQ_MEM          (RAM + 0x101000)
#define PKT_RX_MEM          (RAM + 0x102000)
#define PKT_FDQ_MEM         (RAM + 0x103000)
#define PKT_TXD             (RAM + 0x104000)
#define PKT_RXD(n)          (RAM + 0x105000 + (n) * 0x100)
#define PKT_TXBUF           (RAM + 0x200000)
#define PKT_RXBUF(n)        (RAM + 0x300000 + (n) * 0x1000)

/* A host descriptor (ti-cppi5.h's cppi5_hdesc_init(), _attach_buf()). */
static void hdesc_write(QTestState *qts, uint64_t d, uint32_t len,
                        uint32_t retq, uint64_t buf, uint32_t blen)
{
    uint8_t z[0x100] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, (1U << 30) | (1U << 29) | (4U << 22) | len);
    qtest_writel(qts, d + 4, 0x3fff);
    qtest_writel(qts, d + 8, (7U << 27) | retq);
    qtest_writel(qts, d + 12, 1);       /* dst tag: port 1 */
    qtest_writeq(qts, d + 24, buf);
    qtest_writel(qts, d + 32, blen);
    qtest_writel(qts, d + 36, blen);
    qtest_writeq(qts, d + 40, buf);
    for (int i = 0; i < 8; i++) {
        qtest_writel(qts, d + 48 + 4 * i, 0xc0de0000 + i);
    }
}

static void test_starve_timer(void)
{
    QTestState *qts = start_args(ECHO_ARGS);
    uint8_t tx[300], rx[300];

    /* Rings: TX and RX in RING mode, CQ and FDQ in MESSAGE mode. */
    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 4));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN, EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9000 + PKT_RCHAN));
    /* Enable as Linux does: peer first, then the channel. */
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);

    /*
     * TRM 10.2.3.2.4.2: the retry rate comes from one timer all channels
     * share, its period TIMEOUT_CNT (reset 40h: 256 ns at 250 MHz); the
     * wait is at least TIMEOUT_CNT. Starved at 100 ns, the rchan looks at
     * its FDQ again at the shared timer's tick at 512 ns, not at 356 ns.
     */
    g_assert_cmpint(qtest_clock_step(qts, 100), ==, 100);
    for (int i = 0; i < sizeof(tx); i++) {
        tx[i] = i ^ 0x5a;
    }
    qtest_memwrite(qts, PKT_TXBUF, tx, sizeof(tx));
    hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM, PKT_TXD);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);

    hdesc_write(qts, PKT_RXD(0), 0, 0, PKT_RXBUF(0), 2024);
    qtest_writel(qts, PKT_RXD(0) + 12, 0);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, PKT_RXD(0));
    /* 356 ns: TIMEOUT_CNT after the starvation, no tick yet */
    g_assert_cmpint(qtest_clock_step(qts, 256), ==, 356);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);
    g_assert_cmpint(qtest_clock_step(qts, 155), ==, 511);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);
    /* 512 ns: the shared timer's tick, the packet lands */
    g_assert_cmpint(qtest_clock_step(qts, 1), ==, 512);
    wait_occ(qts, PKT_RX, 1);
    wait_occ(qts, PKT_CQ, 1);
    qtest_memread(qts, PKT_RXBUF(0), rx, sizeof(rx));
    g_assert_cmpint(memcmp(tx, rx, sizeof(tx)), ==, 0);
    qtest_quit(qts);
}

static void test_pkt_echo(void)
{
    QTestState *qts = start_args(ECHO_ARGS);
    uint8_t tx[300], rx[300];

    /* Rings: TX and RX in RING mode, CQ and FDQ in MESSAGE mode. */
    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 4));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN, EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9000 + PKT_RCHAN));
    /* Enable as Linux does: peer first, then the channel. */
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);

    /* TIMEOUT_CNT: the reset value, 40h (workbook sheet 209 PERF_CTRL) */
    g_assert_cmphex(qtest_readl(qts, GCFG + 0x4), ==, 0x40);

    /* A packet with no free descriptor: held by the tchan. */
    for (int i = 0; i < sizeof(tx); i++) {
        tx[i] = i * 7 + 3;
    }
    qtest_memwrite(qts, PKT_TXBUF, tx, sizeof(tx));
    hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM, PKT_TXD);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);

    /*
     * The FDQ push lets the echo through (space -> kick), but not before
     * GCFG PERF_CTRL TIMEOUT_CNT has passed since the starvation (the
     * flow has error handling 1): 40h clocks of 250 MHz, 256 ns. qtest's
     * virtual clock stands still until stepped.
     */
    hdesc_write(qts, PKT_RXD(0), 0, 0, PKT_RXBUF(0), 2024);
    qtest_writel(qts, PKT_RXD(0) + 12, 0);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, PKT_RXD(0));
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);
    qtest_clock_step(qts, 255);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);
    qtest_clock_step(qts, 1);
    wait_occ(qts, PKT_RX, 1);
    wait_occ(qts, PKT_CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_CQ) + FIFO_HEAD + 0x1f8),
                    ==, PKT_TXD);
    g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM), ==, PKT_RXD(0));
    g_assert_cmphex(qtest_readl(qts, PKT_RXD(0)), ==,
                    (1U << 30) | (1U << 29) | (4U << 22) | sizeof(tx));
    g_assert_cmphex(qtest_readl(qts, PKT_RXD(0) + 4) & 0x3fff, ==, PKT_FLOW);
    /*
     * Source tag = the echo's port (TX thread 0 + 1) in both bytes: lo_sel
     * and hi_sel 4 each take src_tag[7:0] (sheet 210 RFLOW_RFC). psdata
     * echoed.
     */
    g_assert_cmphex(qtest_readl(qts, PKT_RXD(0) + 12) >> 16, ==, 0x0101);
    g_assert_cmphex(qtest_readl(qts, PKT_RXD(0) + 48 + 16 + 8), ==,
                    0xc0de0006);
    g_assert_cmpuint(qtest_readl(qts, PKT_RXD(0) + 32), ==, sizeof(tx));
    qtest_memread(qts, PKT_RXBUF(0), rx, sizeof(rx));
    g_assert_cmpint(memcmp(tx, rx, sizeof(tx)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_PCNT), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PCNT), ==, 1);

    /* TIMEOUT_CNT 0: no wait, the FDQ push alone lets the next one in. */
    qtest_writel(qts, GCFG + 0x4, 0);
    hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM + 8, PKT_TXD);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 1);
    hdesc_write(qts, PKT_RXD(1), 0, 0, PKT_RXBUF(1), 2024);
    qtest_writel(qts, PKT_RXD(1) + 12, 0);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, PKT_RXD(1));
    wait_occ(qts, PKT_RX, 2);
    wait_occ(qts, PKT_CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_CQ) + FIFO_HEAD + 0x1f8),
                    ==, PKT_TXD);
    g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM + 8), ==, PKT_RXD(1));
    qtest_writel(qts, GCFG + 0x4, 0x40);

    /* k3_udma_glue_tdown_rx_chn(): CTL.EN clears with PEER_RT_EN. */
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN,
                 CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN),
                    ==, 0);
    /* k3_udma_glue_tdown_tx_chn(): the marker on the CQ, peer stopped. */
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN | CTL_TDOWN);
    wait_occ(qts, PKT_CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_CQ) + FIFO_HEAD + 0x1f8),
                    ==, (PKT_TCHAN << 4) | 1);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN),
                    ==, 0);
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       EP_TX));
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, EP_RX,
                       0x9000 + PKT_RCHAN));
    qtest_quit(qts);
}

/*
 * TCHAN_TCFG_j TX_TDTYPE (bit 9): 1 = the Tx teardown completes (TCQ
 * record, EN clear) only when the remote PSI-L peer sends back its
 * completion message; 0 = at once when the UDMAP's own traffic is done.
 * The echo answers the teardown packet 1 ms (virtual) later.
 */
static void tdtype_case(bool tdtype)
{
    QTestState *qts = start_args(ECHO_ARGS ",tdown-ack-ns=1000000");
    Msg m = msg(TX_CH_CFG);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    stl_le_p(&m.b[8], PKT_TX_VALID | (1u << 15));       /* + tx_tdtype */
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], PKT_TCHAN);
    m.b[20] = PKT;                      /* tx_chan_type */
    stw_le_p(&m.b[22], 32);             /* tx_fetch_size */
    stw_le_p(&m.b[25], PKT_CQ);
    m.b[34] = tdtype;                   /* tx_tdtype */
    g_assert_true(tisci(qts, &m));
    g_assert_cmphex(qtest_readl(qts, TCHAN_CFG(PKT_TCHAN)) >> 9 & 1, ==,
                    tdtype);
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN, EP_TX));
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);

    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN | CTL_TDOWN);
    if (tdtype) {
        g_usleep(20000);                /* the engine's bottom half ran */
        g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC) &
                         0x1fffff, ==, 0);
        g_assert_cmphex(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_CTL), ==,
                        CTL_EN | CTL_TDOWN);
        qtest_clock_step(qts, 500000);  /* half way: still waiting */
        g_usleep(20000);
        g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC) &
                         0x1fffff, ==, 0);
        qtest_clock_step(qts, 600000);  /* the peer's message */
    }
    wait_occ(qts, PKT_CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_CQ) + FIFO_HEAD + 0x1f8),
                    ==, (PKT_TCHAN << 4) | 1);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_CTL), ==,
                    CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN),
                    ==, 0);
    if (!tdtype) {
        /* the peer's late message changes nothing */
        qtest_clock_step(qts, 2000000);
        g_usleep(20000);
        g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC) &
                         0x1fffff, ==, 0);
        g_assert_cmphex(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_CTL), ==,
                        CTL_TDOWN);
    }
    qtest_quit(qts);
}

static void test_pkt_tdtype_wait(void)
{
    tdtype_case(true);
}

static void test_pkt_tdtype_now(void)
{
    tdtype_case(false);
}

/*
 * PSI-L drop on a packet-mode rchan (TRM 10.2.3.2.4.1): the echo returns
 * what tchan 4 sends (to its thread 1, drop-tx-thread) with the drop
 * signal, what tchan 5 sends (thread 0) without. The dropped packet
 * reaches no queue of the host and leaves the free descriptor in its
 * free queue; the next packet is received in that same descriptor.
 */
static void test_pkt_drop(void)
{
    QTestState *qts = start_args(ECHO_ARGS ",drop-tx-thread=0xca81");
    uint8_t tx[200], rx[200], z[200] = { 0 };

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN + 1, PKT_TXR_MEM + 0x800,
                                16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN + 1, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 4));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       EP_TX + 1));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1001 + PKT_TCHAN,
                       EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    for (int t = 0; t < 2; t++) {
        qtest_writel(qts, TCHANRT(PKT_TCHAN + t) + RT_PEER_RT_EN, CTL_EN);
        qtest_writel(qts, TCHANRT(PKT_TCHAN + t) + RT_CTL, CTL_EN);
    }

    /* one free descriptor, its buffer cleared */
    qtest_memwrite(qts, PKT_RXBUF(0), z, sizeof(z));
    hdesc_write(qts, PKT_RXD(0), 0, 0, PKT_RXBUF(0), 2024);
    qtest_writel(qts, PKT_RXD(0) + 12, 0);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, PKT_RXD(0));
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_FDQ) + RING_OCC), ==, 1);

    /* The dropped packet: sent (its Tx completion), nothing received. */
    for (int i = 0; i < sizeof(tx); i++) {
        tx[i] = i * 5 + 1;
    }
    qtest_memwrite(qts, PKT_TXBUF, tx, sizeof(tx));
    hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM, PKT_TXD);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    wait_occ(qts, PKT_CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_CQ) + FIFO_HEAD + 0x1f8),
                    ==, PKT_TXD);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(PKT_TCHAN) + RT_PCNT), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_FDQ) + RING_OCC), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PCNT), ==, 0);
    qtest_memread(qts, PKT_RXBUF(0), rx, sizeof(rx));
    g_assert_cmpint(memcmp(rx, z, sizeof(rx)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL), ==, CTL_EN);

    /* Only that packet went: the next one lands in the same descriptor. */
    hdesc_write(qts, PKT_TXD + 0x100, sizeof(tx), PKT_CQ, PKT_TXBUF,
                sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM + 0x800, PKT_TXD + 0x100);
    qtest_writel(qts, RING_RT(PKT_TCHAN + 1) + RING_DB, 1);
    wait_occ(qts, PKT_RX, 1);
    g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM), ==, PKT_RXD(0));
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_FDQ) + RING_OCC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PKT_RXD(0)) & 0x3fffff, ==, sizeof(tx));
    g_assert_cmphex(qtest_readl(qts, PKT_RXD(0) + 12) >> 16, ==, 0x0101);
    qtest_memread(qts, PKT_RXBUF(0), rx, sizeof(rx));
    g_assert_cmpint(memcmp(tx, rx, sizeof(tx)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PCNT), ==, 1);
    qtest_quit(qts);
}

/*
 * PSI-L drop on a third-party (TR-mode, type 10) rchan (TRM
 * 10.2.3.2.5.4.2, 10.1.2.4.1.1.2): what tchan 4 sends (to the echo's
 * drop-tx-thread) comes back with the drop signal. Its data is thrown
 * away; at its EOP the TR it would fill completes without data, response
 * type 2 (aborted error, byte 0 = 02h), and its descriptor goes to the
 * return queue. The next packet (tchan 5, no drop) fills the next
 * descriptor normally (response 0).
 */
#define TRD(n)              (RAM + 0x108000 + (n) * 0x100)

static void trd_write(QTestState *qts, uint64_t d, uint64_t buf,
                      uint16_t len, uint16_t ring)
{
    uint8_t z[0x100] = { 0 };

    qtest_memwrite(qts, d, z, sizeof(z));
    qtest_writel(qts, d, 3U << 30);             /* TR descriptor, 1 TR */
    qtest_writel(qts, d + 4, (2U << 24) | 0x3fff);  /* 64-byte TRs */
    qtest_writel(qts, d + 8, ring);
    qtest_writel(qts, d + 64, 1);               /* type 1 */
    qtest_writew(qts, d + 64 + 4, len);         /* ICNT0 */
    qtest_writew(qts, d + 64 + 6, 1);           /* ICNT1 */
    qtest_writeq(qts, d + 64 + 8, buf);
    qtest_writel(qts, d + 64 + 16, len);        /* DIM1 */
    qtest_writel(qts, d + 128, 0xffffffff);     /* its response */
}

static void test_tr_drop(void)
{
    QTestState *qts = start_args(ECHO_ARGS ",drop-tx-thread=0xca81");
    uint8_t tx[200], rx[200], z[200] = { 0 };

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN + 1, PKT_TXR_MEM + 0x800,
                                16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN + 1, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, 0x5e1f, PKT_RCHAN, 10, PKT_RX, 0, 0));
    g_assert_true(pkt_flow_cfg(qts, PKT_RCHAN, PKT_RX, PKT_FDQ, 4));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       EP_TX + 1));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1001 + PKT_TCHAN,
                       EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    for (int t = 0; t < 2; t++) {
        qtest_writel(qts, TCHANRT(PKT_TCHAN + t) + RT_PEER_RT_EN, CTL_EN);
        qtest_writel(qts, TCHANRT(PKT_TCHAN + t) + RT_CTL, CTL_EN);
    }

    /* two TR descriptors of one 200-byte TR each, buffers cleared */
    for (int n = 0; n < 2; n++) {
        qtest_memwrite(qts, PKT_RXBUF(n), z, sizeof(z));
        trd_write(qts, TRD(n), PKT_RXBUF(n), sizeof(tx), PKT_RX);
        qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, TRD(n));
    }
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_FDQ) + RING_OCC), ==, 2);

    /* The dropped packet: its TR flushed with 02h, no data written. */
    for (int i = 0; i < sizeof(tx); i++) {
        tx[i] = i * 7 + 3;
    }
    qtest_memwrite(qts, PKT_TXBUF, tx, sizeof(tx));
    hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM, PKT_TXD);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    wait_occ(qts, PKT_CQ, 1);
    wait_occ(qts, PKT_RX, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_RX) + FIFO_HEAD + 0x1f8),
                    ==, TRD(0));
    g_assert_cmphex(qtest_readl(qts, TRD(0) + 128) & 0xff, ==, 0x02);
    qtest_memread(qts, PKT_RXBUF(0), rx, sizeof(rx));
    g_assert_cmpint(memcmp(rx, z, sizeof(rx)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_FDQ) + RING_OCC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL), ==, CTL_EN);

    /* The next packet is received normally in the next descriptor. */
    hdesc_write(qts, PKT_TXD + 0x100, sizeof(tx), PKT_CQ, PKT_TXBUF,
                sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM + 0x800, PKT_TXD + 0x100);
    qtest_writel(qts, RING_RT(PKT_TCHAN + 1) + RING_DB, 1);
    wait_occ(qts, PKT_RX, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_RX) + FIFO_HEAD + 0x1f8),
                    ==, TRD(1));
    g_assert_cmphex(qtest_readl(qts, TRD(1) + 128) & 0xff, ==, 0);
    qtest_memread(qts, PKT_RXBUF(1), rx, sizeof(rx));
    g_assert_cmpint(memcmp(tx, rx, sizeof(tx)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_FDQ) + RING_OCC), ==, 0);
    qtest_quit(qts);
}

/*
 * PS words in the SOP buffer and the Rx overwrite of word 1, through the
 * PSI-L echo (TRM Table 10-3 word 0 bit 28, Tables 10-4, 10-9, 10-11;
 * RFLOW_RFA RX_PS_LOCATION bit 25, sheet 210): a Tx descriptor with bit
 * 28 sends the 4 PS words at the start of its buffer and the data after
 * them (the buffer length counting the data only), and its word 1 PS
 * flags (Ah) and packet ID (155h).  The flow writes those into the
 * received word 1, and the PS words into the descriptor (RX_PS_LOCATION
 * 0, bit 28 clear), then into the start of the SOP buffer, the data after
 * them, the buffer pointer at them and word 0 bit 28 set (RX_PS_LOCATION
 * 1).
 */
static void test_pkt_psloc(void)
{
    QTestState *qts = start_args(ECHO_ARGS);
    uint8_t tx[300], rx[300];

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 4));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN, EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, GCFG + 0x4, 0);               /* TIMEOUT_CNT 0 */

    for (int i = 0; i < sizeof(tx); i++) {
        tx[i] = i * 5 + 1;
    }
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, PKT_TXBUF + 4 * i, 0x50500000 + i);
    }
    qtest_memwrite(qts, PKT_TXBUF + 16, tx, sizeof(tx));
    g_assert_cmphex(qtest_readl(qts, RFLOW_CFG(PKT_FLOW)) & (1U << 25), ==, 0);

    for (int k = 0; k < 2; k++) {
        uint64_t rd = PKT_RXD(k), rb = PKT_RXBUF(k), ps = k ? 16 : 0;

        hdesc_write(qts, rd, 0, 0, rb, 2024);
        qtest_writel(qts, rd + 4, 0);
        qtest_writel(qts, rd + 12, 0);
        if (k) {
            qtest_writel(qts, RFLOW_CFG(PKT_FLOW),
                         qtest_readl(qts, RFLOW_CFG(PKT_FLOW)) | (1U << 25));
        }
        qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, rd);
        hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
        qtest_writel(qts, PKT_TXD, (1U << 30) | (1U << 29) | (1U << 28) |
                     (4U << 22) | sizeof(tx));
        qtest_writel(qts, PKT_TXD + 4, 0x0a557fff);
        qtest_writeq(qts, PKT_TXR_MEM + 8 * k, PKT_TXD);
        qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
        wait_occ(qts, PKT_RX, k + 1);
        wait_occ(qts, PKT_CQ, 1);
        g_assert_cmphex(qtest_readq(qts, RING_FIFO(PKT_CQ) + FIFO_HEAD +
                                    0x1f8), ==, PKT_TXD);
        g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM + 8 * k), ==, rd);

        g_assert_cmphex(qtest_readl(qts, rd), ==, (1U << 30) | (1U << 29) |
                        (k ? 1U << 28 : 0) | (4U << 22) | sizeof(tx));
        g_assert_cmphex(qtest_readl(qts, rd + 4), ==, 0x0a554000 | PKT_FLOW);
        g_assert_cmphex(qtest_readq(qts, rd + 24), ==, rb);
        g_assert_cmpuint(qtest_readl(qts, rd + 32), ==, sizeof(tx));
        /* the PS words: in the descriptor after the EPIB, or the buffer */
        g_assert_cmphex(qtest_readl(qts, rd + 48 + 16), ==,
                        k ? 0xc0de0004 : 0x50500000);
        g_assert_cmphex(qtest_readl(qts, rd + 48 + 28), ==,
                        k ? 0xc0de0007 : 0x50500003);
        g_assert_cmphex(qtest_readl(qts, rb), ==, k ? 0x50500000 : tx[0] |
                        tx[1] << 8 | tx[2] << 16 | (uint32_t)tx[3] << 24);
        g_assert_cmphex(qtest_readl(qts, rb + 12), ==, k ? 0x50500003 :
                        tx[12] | tx[13] << 8 | tx[14] << 16 |
                        (uint32_t)tx[15] << 24);
        qtest_memread(qts, rb + ps, rx, sizeof(rx));
        g_assert_cmpint(memcmp(tx, rx, sizeof(tx)), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * main_cpsw1's RX thread (hw/arm/ti-j784s4.c): k3_udma_glue_tdown_rx_chn()
 * writes PEER_RT_EN.TEARDOWN and busy-polls RT_CTL.EN for about 6 ms. The
 * CPSW answers inside that write, not from a bottom half that can run
 * late under host load (hw/net/ti-k3-cpsw.c, "RX tdown timeout").
 */
#define CPSW1_RX            0x4640
#define CPSW1_PATH          "/machine/soc/main_cpsw1"

static void test_cpsw_rx_tdown(void)
{
    QTestState *qts = start();
    QDict *r;

    /* As TI's k3_udma_glue_cfg_rx_chn(): rxcq 0xffff, one flow. */
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 0));
    /* ACKed only for a registered source thread: the CPSW answers. */
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, CPSW1_RX,
                       0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL), ==,
                    CTL_EN);

    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN,
                 CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_CTL), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN),
                    ==, 0);
    /*
     * The main loop may run the bottom half between two qtest commands,
     * so the reads above pass with a late answer too. The CPSW counts the
     * teardowns its bottom half answered; EN read 0 above, so a deferred
     * answer has run by now and would show here.
     */
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '" CPSW1_PATH "', "
                  "'property': 'x-rx-tdown-deferred'}}");
    g_assert_true(qdict_haskey(r, "return"));
    g_assert_cmpint(qdict_get_int(r, "return"), ==, 0);
    qobject_unref(r);
    g_assert_true(psil(qts, PSIL_UNPAIR, NAVSS_DEV, CPSW1_RX,
                       0x9000 + PKT_RCHAN));
    qtest_quit(qts);
}

#ifdef CONFIG_SLIRP
/*
 * TX frame size: a packet from the host whose length with the FCS is above
 * P0's RX_MAXLEN (reset 0x5EE = 1518) is dropped by the CPSW before it goes
 * out, and counted in P0's RXOVERSIZEDFRAMES; the descriptor still
 * completes. With Linux's 2024 a 1518-byte (VLAN, 1500 MTU) frame goes out.
 */
#define CPSW1_TX            0xc640
#define CPSW1               0x0c200000ULL
#define CPSW_NU_CONTROL     0x20004
#define CPSW_STAT_PORT_EN   0x20014
#define CPSW_P0_RX_MAXLEN   0x21024
#define CPSW_P1_MAC_CONTROL 0x22330
#define CPSW_STATS0         0x3a000
#define CPSW_STATS1         0x3a200
#define ST_RXOVERSIZED      0x18
#define ST_TXGOOD           0x34

static void cpsw_tx_one(QTestState *qts, int n, uint32_t len)
{
    g_autofree uint8_t *f = g_malloc(len);
    uint64_t d = PKT_TXD + n * 0x100;

    for (uint32_t i = 0; i < len; i++) {
        f[i] = i * 13 + n;
    }
    qtest_memwrite(qts, PKT_TXBUF, f, len);
    hdesc_write(qts, d, len, PKT_CQ, PKT_TXBUF, len);
    qtest_writel(qts, d + 48 + 16 + 8, 0);  /* psdata word 2: no csum */
    qtest_writeq(qts, PKT_TXR_MEM + 8 * n, d);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    wait_occ(qts, PKT_CQ, n + 1);
}

static void sock_expect_frame(int fd, uint32_t len, int n)
{
    g_autofree uint8_t *f = g_malloc(len);
    uint8_t hdr[4];

    g_assert_cmpint(recv(fd, hdr, 4, MSG_WAITALL), ==, 4);
    g_assert_cmpuint(ldl_be_p(hdr), ==, len);
    g_assert_cmpint(recv(fd, f, len, MSG_WAITALL), ==, len);
    for (uint32_t i = 0; i < len; i++) {
        g_assert_cmpuint(f[i], ==, (uint8_t)(i * 13 + n));
    }
}

static void test_cpsw_tx_maxlen(void)
{
    struct timeval tv = { .tv_sec = 10 };
    g_autofree char *args = NULL;
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv,
                               sizeof(tv)), ==, 0);
    args = g_strdup_printf("-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start_args(args);
    close(sv[1]);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       CPSW1_TX));
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, CPSW1 + CPSW_NU_CONTROL, (1U << 2) |
        (1U << 14));   /* P0_ENABLE, P0_RX_PAD */
    qtest_writel(qts, CPSW1 + CPSW_STAT_PORT_EN, 3);
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1);  /* GMII_EN */

    cpsw_tx_one(qts, 0, 1515);          /* 1519 with the FCS: dropped */
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS0 + ST_RXOVERSIZED),
                     ==, 1);
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS1 + ST_TXGOOD),
                     ==, 0);
    cpsw_tx_one(qts, 1, 1514);          /* 1518: out */
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS1 + ST_TXGOOD),
                     ==, 1);
    sock_expect_frame(sv[0], 1514, 1);
    qtest_writel(qts, CPSW1 + CPSW_P0_RX_MAXLEN, 2024);   /* as Linux */
    cpsw_tx_one(qts, 2, 1518);          /* 1522: a VLAN-tagged 1500 MTU */
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS1 + ST_TXGOOD),
                     ==, 2);
    sock_expect_frame(sv[0], 1518, 2);
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS0 + ST_RXOVERSIZED),
                     ==, 1);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * Line rates (hw/net/ti-k3-cpsw.c "Line rates", -global
 * ti-k3-cpsw.line-rate=on): eight 1514-byte frames on CPSW1's TX ring at
 * once. One goes on the wire, four wait in port 1's TX FIFO, the other
 * three stay in the TX ring (the UDMAP is told to wait): five
 * descriptors complete at once. Each further frame leaves one wire time
 * later (1514 + 4 FCS + 20 preamble/IPG bytes at 1000 Mb/s: 12304 ns),
 * not a nanosecond earlier, and its leaving lets one more descriptor in;
 * all eight arrive in order, every descriptor completes, none is lost.
 */
#define LR_FRAME            1514
#define LR_WIRE_NS          12304

static bool sock_ready(int fd, int ms)
{
    GPollFD pfd = { .fd = fd, .events = G_IO_IN };

    return g_poll(&pfd, 1, ms) == 1;
}

static void test_cpsw_tx_line_rate(void)
{
    struct timeval tv = { .tv_sec = 10 };
    g_autofree char *args = NULL;
    g_autofree uint8_t *f = g_malloc(LR_FRAME);
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv,
                               sizeof(tv)), ==, 0);
    args = g_strdup_printf("-global ti-k3-cpsw.line-rate=on "
                           "-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start_args(args);
    close(sv[1]);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       CPSW1_TX));
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, CPSW1 + CPSW_NU_CONTROL, (1U << 2) |
        (1U << 14));   /* P0_ENABLE, P0_RX_PAD */
    qtest_writel(qts, CPSW1 + CPSW_STAT_PORT_EN, 3);
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1);  /* GMII_EN */

    for (int n = 0; n < 8; n++) {
        uint64_t d = PKT_TXD + n * 0x100, buf = PKT_TXBUF + n * 0x800;

        for (uint32_t i = 0; i < LR_FRAME; i++) {
            f[i] = i * 13 + n;
        }
        qtest_memwrite(qts, buf, f, LR_FRAME);
        hdesc_write(qts, d, LR_FRAME, PKT_CQ, buf, LR_FRAME);
        qtest_writel(qts, d + 48 + 16 + 8, 0);  /* psdata word 2 */
        qtest_writeq(qts, PKT_TXR_MEM + 8 * n, d);
    }
    for (int n = 0; n < 8; n++) {
        qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    }
    wait_occ(qts, PKT_CQ, 5);
    g_usleep(50000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC) & 0x1fffff,
                     ==, 5);
    sock_expect_frame(sv[0], LR_FRAME, 0);
    for (int n = 1; n < 8; n++) {
        qtest_clock_step(qts, LR_WIRE_NS - 1);
        g_assert_false(sock_ready(sv[0], 30));
        qtest_clock_step(qts, 1);
        sock_expect_frame(sv[0], LR_FRAME, n);
        wait_occ(qts, PKT_CQ, MIN(5 + n, 8));
    }
    qtest_clock_step(qts, 10 * LR_WIRE_NS);
    g_assert_false(sock_ready(sv[0], 30));
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS1 + ST_TXGOOD),
                     ==, 8);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * Packets per priority (TRM SPRUJ52E 12.2.1.2.6.8.7): a nonzero PRIn
 * nibble of CPSW_P0_RX_PKTS_PRI_REG caps the host frames of TX FIFO
 * priority n in a port's TX FIFO. With every nibble 2 and RX_GAP_EN set,
 * the eight frames of the line-rate case: one on the wire, two in port
 * 1's TX FIFO, five held in the TX ring, so three descriptors complete
 * at once; each frame leaving lets one more in, all eight arrive.
 */
#define CPSW_P0_RX_PKTS_PRI 0x2103c
#define CPSW_P0_RX_GAP      0x2104c

static void test_cpsw_tx_pkts_pri(void)
{
    struct timeval tv = { .tv_sec = 10 };
    g_autofree char *args = NULL;
    g_autofree uint8_t *f = g_malloc(LR_FRAME);
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv,
                               sizeof(tv)), ==, 0);
    args = g_strdup_printf("-global ti-k3-cpsw.line-rate=on "
                           "-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start_args(args);
    close(sv[1]);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       CPSW1_TX));
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, CPSW1 + CPSW_NU_CONTROL, (1U << 2) |
        (1U << 14));   /* P0_ENABLE, P0_RX_PAD */
    qtest_writel(qts, CPSW1 + CPSW_STAT_PORT_EN, 3);
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1);  /* GMII_EN */
    g_assert_cmphex(qtest_readl(qts, CPSW1 + CPSW_P0_RX_PKTS_PRI), ==, 0);
    qtest_writel(qts, CPSW1 + CPSW_P0_RX_PKTS_PRI, 0x22222222);
    g_assert_cmphex(qtest_readl(qts, CPSW1 + CPSW_P0_RX_PKTS_PRI), ==,
                    0x22222222);
    qtest_writel(qts, CPSW1 + CPSW_P0_RX_GAP,
                 qtest_readl(qts, CPSW1 + CPSW_P0_RX_GAP) | 0xff);

    for (int n = 0; n < 8; n++) {
        uint64_t d = PKT_TXD + n * 0x100, buf = PKT_TXBUF + n * 0x800;

        for (uint32_t i = 0; i < LR_FRAME; i++) {
            f[i] = i * 13 + n;
        }
        qtest_memwrite(qts, buf, f, LR_FRAME);
        hdesc_write(qts, d, LR_FRAME, PKT_CQ, buf, LR_FRAME);
        qtest_writel(qts, d + 48 + 16 + 8, 0);  /* psdata word 2 */
        qtest_writeq(qts, PKT_TXR_MEM + 8 * n, d);
    }
    for (int n = 0; n < 8; n++) {
        qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    }
    wait_occ(qts, PKT_CQ, 3);
    g_usleep(50000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC) & 0x1fffff,
                     ==, 3);
    sock_expect_frame(sv[0], LR_FRAME, 0);
    for (int n = 1; n < 8; n++) {
        qtest_clock_step(qts, LR_WIRE_NS - 1);
        g_assert_false(sock_ready(sv[0], 30));
        qtest_clock_step(qts, 1);
        sock_expect_frame(sv[0], LR_FRAME, n);
        wait_occ(qts, PKT_CQ, MIN(3 + n, 8));
    }
    qtest_clock_step(qts, 10 * LR_WIRE_NS);
    g_assert_false(sock_ready(sv[0], 30));
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC) & 0x1fffff,
                     ==, 8);
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS1 + ST_TXGOOD),
                     ==, 8);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * MAC Command IDLE (TRM SPRUJ52E 12.2.1.2.6.17): "any complete or partial
 * frame in the TX cell FIFO will be transmitted". The eight frames of the
 * line-rate case: frame 0 on the wire, 1-4 in port 1's TX FIFO, 5-7 in
 * the TX ring. CMD_IDLE set then: 1-4 still leave, one per wire time;
 * 5-7 reach the idle port after it and are not sent (their descriptors
 * complete); five frames on the wire in all.
 */
#define MAC_CTL_CMD_IDLE    (1U << 11)

static void test_cpsw_tx_idle_fifo(void)
{
    struct timeval tv = { .tv_sec = 10 };
    g_autofree char *args = NULL;
    g_autofree uint8_t *f = g_malloc(LR_FRAME);
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv,
                               sizeof(tv)), ==, 0);
    args = g_strdup_printf("-global ti-k3-cpsw.line-rate=on "
                           "-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start_args(args);
    close(sv[1]);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       CPSW1_TX));
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, CPSW1 + CPSW_NU_CONTROL, (1U << 2) |
        (1U << 14));   /* P0_ENABLE, P0_RX_PAD */
    qtest_writel(qts, CPSW1 + CPSW_STAT_PORT_EN, 3);
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1);  /* GMII_EN */

    for (int n = 0; n < 8; n++) {
        uint64_t d = PKT_TXD + n * 0x100, buf = PKT_TXBUF + n * 0x800;

        for (uint32_t i = 0; i < LR_FRAME; i++) {
            f[i] = i * 13 + n;
        }
        qtest_memwrite(qts, buf, f, LR_FRAME);
        hdesc_write(qts, d, LR_FRAME, PKT_CQ, buf, LR_FRAME);
        qtest_writel(qts, d + 48 + 16 + 8, 0);  /* psdata word 2 */
        qtest_writeq(qts, PKT_TXR_MEM + 8 * n, d);
    }
    for (int n = 0; n < 8; n++) {
        qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    }
    wait_occ(qts, PKT_CQ, 5);
    sock_expect_frame(sv[0], LR_FRAME, 0);
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1 | MAC_CTL_CMD_IDLE);
    for (int n = 1; n < 5; n++) {
        qtest_clock_step(qts, LR_WIRE_NS - 1);
        g_assert_false(sock_ready(sv[0], 30));
        qtest_clock_step(qts, 1);
        sock_expect_frame(sv[0], LR_FRAME, n);
    }
    wait_occ(qts, PKT_CQ, 8);
    qtest_clock_step(qts, 10 * LR_WIRE_NS);
    g_assert_false(sock_ready(sv[0], 30));
    g_assert_cmpuint(qtest_readl(qts, CPSW1 + CPSW_STATS1 + ST_TXGOOD),
                     ==, 5);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * Checksum words (TRM §12.2.1.2.8, Figures 12-89 and 12-94). TX psdata
 * word 2: byte count 13:0, bit 15 CHECKSUM_INV sends a zero result as
 * 0xFFFF. RX psdata word 2 for IPv4 UDP: IPV4_VALID (20) and CHECKSUM_ADD
 * 0xFFFF when good, CHECKSUM_ERROR (16) when not, FRAGMENT (17) for a
 * fragment, as TI Linux's am65_cpsw_nuss_rx_csum() reads it.
 */
#define CPSW_P0_FLOW_ID     0x21008
#define CPSW_ALE_CONTROL    0x3e008

static void cpsw_tx_csum_frame(QTestState *qts, int n, uint32_t req,
                               uint8_t *f)
{
    uint64_t d = PKT_TXD + n * 0x100;

    memset(f, 0x11, 64);
    stw_be_p(f + 34, 0xffff);           /* the range: sums to 0xffff */
    stw_be_p(f + 40, 0x1234);           /* the result's place */
    qtest_memwrite(qts, PKT_TXBUF, f, 64);
    hdesc_write(qts, d, 64, PKT_CQ, PKT_TXBUF, 64);
    qtest_writel(qts, d + 48 + 16 + 8, req);
    qtest_writeq(qts, PKT_TXR_MEM + 8 * n, d);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    wait_occ(qts, PKT_CQ, n + 1);
}

static void sock_recv_frame(int fd, uint8_t *f, uint32_t len)
{
    uint8_t hdr[4];

    g_assert_cmpint(recv(fd, hdr, 4, MSG_WAITALL), ==, 4);
    g_assert_cmpuint(ldl_be_p(hdr), ==, len);
    g_assert_cmpint(recv(fd, f, len, MSG_WAITALL), ==, len);
}

/* An IPv4 UDP frame, 8 bytes of payload, its UDP checksum right. */
static size_t udp4_frame(uint8_t *f, uint16_t frag)
{
    static const uint8_t ip[20] = {
        0x45, 0, 0, 36, 0, 1, 0, 0, 64, 17, 0, 0,
        10, 0, 2, 2, 10, 0, 2, 15,
    };
    uint32_t sum = 0;

    memset(f, 0, 64);
    memset(f, 0xff, 6);
    f[6] = 0x52; f[7] = 0x54; f[11] = 2;
    stw_be_p(f + 12, 0x0800);
    memcpy(f + 14, ip, 20);
    stw_be_p(f + 20, frag);
    stw_be_p(f + 34, 1234);
    stw_be_p(f + 36, 5678);
    stw_be_p(f + 38, 16);
    memcpy(f + 42, "checksum", 8);
    for (int i = 26; i < 34; i += 2) {  /* the pseudo header */
        sum += lduw_be_p(f + i);
    }
    sum += 17 + 16;
    for (int i = 34; i < 50; i += 2) {
        sum += lduw_be_p(f + i);
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    stw_be_p(f + 40, ~sum & 0xffff);
    return 64;
}

static uint32_t cpsw_rx_csum(QTestState *qts, int sock, int n,
                             const uint8_t *f, size_t len)
{
    uint8_t hdr[4];

    hdesc_write(qts, PKT_RXD(n), 0, 0, PKT_RXBUF(n), 2024);
    qtest_writel(qts, PKT_RXD(n) + 12, 0);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, PKT_RXD(n));
    stl_be_p(hdr, len);
    g_assert_cmpint(send(sock, hdr, 4, 0), ==, 4);
    g_assert_cmpint(send(sock, f, len, 0), ==, len);
    wait_occ(qts, PKT_RX, n + 1);
    g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM + 8 * n), ==, PKT_RXD(n));
    return qtest_readl(qts, PKT_RXD(n) + 48 + 16 + 8);
}

static void test_cpsw_vlan_host(void)
{
    struct timeval tv = { .tv_sec = 10 };
    g_autofree char *args = NULL;
    uint8_t f[64], out[64];
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv,
                               sizeof(tv)), ==, 0);
    args = g_strdup_printf("-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start_args(args);
    close(sv[1]);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       CPSW1_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, CPSW1_RX,
                       0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    /* P0_ENABLE, VLAN_AWARE: egress is CPSW_CONTROL's (12.2.1.2.6.1.13) */
    qtest_writel(qts, CPSW1 + CPSW_NU_CONTROL, (1U << 2) | (1U << 14) |
        (1U << 1));
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1);  /* GMII_EN */
    qtest_writel(qts, CPSW1 + CPSW_P0_FLOW_ID, PKT_FLOW);
    /*
     * Host egress VLAN processing (hw/net/ti-k3-cpsw.c, "Host egress VLAN
     * processing"): VLAN_AWARE (CPSW_CONTROL's and the ALE's), an unknown
     * VLAN (5, P1's PORT_VLAN) flooded to the host. An untagged frame
     * reaches the host untagged (no tag inserted on port 0); a tagged one
     * keeps its tag while UVLAN_UNTAG bit 0 is clear and loses it when it
     * is set.
     */
    qtest_writel(qts, CPSW1 + CPSW_ALE_CONTROL, (1U << 31) | (1U << 2));
    qtest_writel(qts, CPSW1 + 0x3e040, 3);          /* PORTCTL0: forward */
    qtest_writel(qts, CPSW1 + 0x3e044, 3);          /* PORTCTL1: forward */
    qtest_writel(qts, CPSW1 + 0x3e090, 3);          /* UVLAN_MEMBER */
    qtest_writel(qts, CPSW1 + 0x3e094, 3);          /* UVLAN_URCAST */
    qtest_writel(qts, CPSW1 + 0x3e098, 3);          /* UVLAN_RMCAST */
    qtest_writel(qts, CPSW1 + 0x22014, 5);          /* P1 PORT_VLAN */
    memset(f, 0, 64);
    memset(f, 0xff, 6);
    f[6] = 0x52; f[7] = 0x54; f[11] = 2;
    stw_be_p(f + 12, 0x0800);
    cpsw_rx_csum(qts, sv[0], 0, f, 64);
    qtest_memread(qts, PKT_RXBUF(0), out, 16);
    g_assert_cmphex(lduw_be_p(out + 12), ==, 0x0800);
    stw_be_p(f + 12, 0x8100);                       /* tagged, VID 5 */
    stw_be_p(f + 14, 5);
    stw_be_p(f + 16, 0x0800);
    cpsw_rx_csum(qts, sv[0], 1, f, 64);
    qtest_memread(qts, PKT_RXBUF(1), out, 18);
    g_assert_cmphex(lduw_be_p(out + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(out + 14), ==, 5);
    qtest_writel(qts, CPSW1 + 0x3e09c, 1);          /* UVLAN_UNTAG: P0 */
    cpsw_rx_csum(qts, sv[0], 2, f, 64);
    qtest_memread(qts, PKT_RXBUF(2), out, 16);
    g_assert_cmphex(lduw_be_p(out + 12), ==, 0x0800);

    qtest_quit(qts);
    close(sv[0]);
}

static void test_cpsw_csum(void)
{
    struct timeval tv = { .tv_sec = 10 };
    g_autofree char *args = NULL;
    uint8_t f[64], out[64];
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    g_assert_cmpint(setsockopt(sv[0], SOL_SOCKET, SO_RCVTIMEO, &tv,
                               sizeof(tv)), ==, 0);
    args = g_strdup_printf("-nic user,id=mcunet "
                           "-nic socket,id=mainnet,fd=%d", sv[1]);
    qts = start_args(args);
    close(sv[1]);

    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN,
                       CPSW1_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, CPSW1_RX,
                       0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, CPSW1 + CPSW_NU_CONTROL, (1U << 2) |
        (1U << 14));   /* P0_ENABLE, P0_RX_PAD */
    qtest_writel(qts, CPSW1 + CPSW_P1_MAC_CONTROL, 0xa1);  /* GMII_EN */
    qtest_writel(qts, CPSW1 + CPSW_P0_FLOW_ID, PKT_FLOW);
    qtest_writel(qts, CPSW1 + CPSW_ALE_CONTROL, (1U << 31) | (1U << 4));
    /* P0_CONTROL RX_CHECKSUM_EN (TRM 12.2.2.3.8.4), as TI's Linux sets */
    qtest_writel(qts, CPSW1 + 0x21004, 1);

    /* TX: bytes 35-36 (0xffff) at byte 41; INV sends the 0 as 0xffff */
    cpsw_tx_csum_frame(qts, 0, (41U << 24) | (35U << 16) | (1U << 15) | 2,
                       f);
    sock_recv_frame(sv[0], out, 64);
    g_assert_cmphex(lduw_be_p(out + 40), ==, 0xffff);
    cpsw_tx_csum_frame(qts, 1, (41U << 24) | (35U << 16) | 2, f);
    sock_recv_frame(sv[0], out, 64);
    g_assert_cmphex(lduw_be_p(out + 40), ==, 0);
    /* byte count 0 (bit 14 is reserved): nothing inserted */
    cpsw_tx_csum_frame(qts, 2, (41U << 24) | (35U << 16) | (1U << 14), f);
    sock_recv_frame(sv[0], out, 64);
    g_assert_cmphex(lduw_be_p(out + 40), ==, 0x1234);

    /* RX: good, bad, a fragment, a UDP checksum of 0, not IP */
    udp4_frame(f, 0);
    g_assert_cmphex(cpsw_rx_csum(qts, sv[0], 0, f, 64), ==,
                    (1U << 20) | 0xffff);
    f[45] ^= 1;
    g_assert_cmphex(cpsw_rx_csum(qts, sv[0], 1, f, 64) & 0xffff0000, ==,
                    (1U << 20) | (1U << 16));
    udp4_frame(f, 0x2000);              /* MF */
    g_assert_cmphex(cpsw_rx_csum(qts, sv[0], 2, f, 64), ==,
                    (1U << 20) | (1U << 17));
    udp4_frame(f, 0);
    stw_be_p(f + 40, 0);
    g_assert_cmphex(cpsw_rx_csum(qts, sv[0], 3, f, 64), ==,
                    (1U << 20) | 0xffff);
    stw_be_p(f + 12, 0x0806);
    g_assert_cmphex(cpsw_rx_csum(qts, sv[0], 4, f, 64), ==, 0);
    qtest_quit(qts);
    close(sv[0]);
}
#endif

/*
 * Clock stop (TRM 10.2.3.2.2.6 Tx, 10.2.3.2.2.7 Rx): the UDMAP's named
 * GPIOs "clkstop-req" (in) and "clkstop-ack" (out), line 0 Tx
 * (tcs_clkstop_req/ack), line 1 Rx (rcs_clkstop_req/ack). Tx stops at the
 * next TR or packet boundary and acknowledges once every tchan stands at
 * one; Rx takes no new packet (the sender is held) and acknowledges.
 * Both resume where they stopped once the request falls.
 */
#define UDMAP_PATH          "/machine/soc/main-udmap"
#define RT_SWTRIG           0x008

static void clkstop_wait(QTestState *qts, int line, bool level)
{
    for (int i = 0; i < 500 && qtest_get_irq(qts, line) != level; i++) {
        g_usleep(1000);
        qtest_readl(qts, GCFG);
    }
    g_assert_cmpint(qtest_get_irq(qts, line), ==, level);
}

static void wait_bcnt(QTestState *qts, uint32_t ch, uint32_t bcnt)
{
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, TCHANRT(ch) + RT_BCNT) == bcnt) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(ch) + RT_BCNT), ==, bcnt);
}

static void test_clkstop_tx(void)
{
    QTestState *qts = start();
    uint8_t src[256], dst[256];

    qtest_irq_intercept_out_named(qts, UDMAP_PATH, "clkstop-ack");
    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    for (int i = 0; i < 256; i++) {
        src[i] = i ^ 0xa5;
    }
    qtest_memwrite(qts, SRC, src, 256);
    memset(dst, 0, 256);
    qtest_memwrite(qts, DST, dst, 256);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
    g_assert_false(qtest_get_irq(qts, 0));

    /* Idle: the acknowledge follows the request; Rx's stays low. */
    qtest_set_irq_in(qts, UDMAP_PATH, "clkstop-req", 0, 1);
    clkstop_wait(qts, 0, true);
    g_assert_false(qtest_get_irq(qts, 1));

    /* Requested: a descriptor pushed now is not started. */
    desc_write(qts, DESC, 1);
    tr_write(qts, DESC, 0, SRC, DST, 64, 1, true);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));

    /* Withdrawn: the acknowledge falls and the descriptor runs. */
    qtest_set_irq_in(qts, UDMAP_PATH, "clkstop-req", 0, 0);
    clkstop_wait(qts, 0, false);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    DESC);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 64);
    qtest_writel(qts, TCHANRT(0) + RT_BCNT, 64);

    /*
     * The TR boundary: TR 0 is 2 x 64 bytes, each ICNT1 step on global
     * trigger 0 (TRIGGER0 = 1, type 0; SWTRIG gives it); TR 1 64 bytes.
     */
    desc_write(qts, DESC, 2);
    tr_write(qts, DESC, 0, SRC, DST, 64, 2, false);
    qtest_writel(qts, DESC + 64, qtest_readl(qts, DESC + 64) | (1U << 8));
    tr_write(qts, DESC, 1, SRC + 128, DST + 128, 64, 1, true);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 0);
    qtest_writel(qts, TCHANRT(0) + RT_SWTRIG, 1);
    wait_bcnt(qts, 0, 64);

    /* Inside TR 0: requested, but no acknowledge. */
    qtest_set_irq_in(qts, UDMAP_PATH, "clkstop-req", 0, 1);
    g_usleep(20 * 1000);
    qtest_readl(qts, GCFG);
    g_assert_false(qtest_get_irq(qts, 0));

    /* TR 0 ends; TR 1 does not start; now the acknowledge. */
    qtest_writel(qts, TCHANRT(0) + RT_SWTRIG, 1);
    clkstop_wait(qts, 0, true);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 128);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 128);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 64 * 3), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 64 * 3 + 4) & 0xff, ==, 0xff);

    /* Withdrawn: TR 1 runs, the descriptor completes. */
    qtest_set_irq_in(qts, UDMAP_PATH, "clkstop-req", 0, 0);
    clkstop_wait(qts, 0, false);
    wait_occ(qts, CQ, 1);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 192);
    qtest_memread(qts, DST, dst, 256);
    g_assert_cmpint(memcmp(dst, src, 192), ==, 0);
    g_assert_cmpuint(dst[192], ==, 0);
    qtest_quit(qts);
}

/*
 * Clearing TX_ENABLE (TCHANRT_CTL_j bit 31, register workbook sheet 209:
 * "halts operation on the channel after the current block transfer is
 * completed ... may choose to reset all state for the channel"). A block
 * copy TR of 2 x 64 bytes moves one ICNT1 block per global trigger 0
 * (TRIGGER0 = 1, type 0; SWTRIG gives it). Disabled after the first
 * block: EN reads 0, the first block stays written, nothing more moves
 * on a later trigger and the descriptor does not complete (its state is
 * dropped). Enabled again, the channel takes a new descriptor from its
 * ring and runs it from the start.
 */
static void test_tx_disable_mid_tr(void)
{
    QTestState *qts = start();
    uint8_t src[256], dst[256];

    g_assert_true(ring_cfg(qts, 0x9f, 0, RING0_MEM, 16));
    g_assert_true(ring_cfg(qts, 0x9f, CQ, CQ_MEM, 16));
    g_assert_true(tx_ch_cfg(qts, TX_VALID, UDMAP_DEV, 0, BCOPY, CQ));
    g_assert_true(rx_ch_cfg(qts, RX_VALID, 0, BCOPY, CQ, 0, 0));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000, 0x9000));
    for (int i = 0; i < 256; i++) {
        src[i] = i ^ 0x3c;
    }
    qtest_memwrite(qts, SRC, src, 256);
    memset(dst, 0, 256);
    qtest_memwrite(qts, DST, dst, 256);
    qtest_writel(qts, RCHANRT(0) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);

    desc_write(qts, DESC, 1);
    tr_write(qts, DESC, 0, SRC, DST, 64, 2, true);
    qtest_writel(qts, DESC + 64, qtest_readl(qts, DESC + 64) | (1U << 8));
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 0);
    qtest_writel(qts, TCHANRT(0) + RT_SWTRIG, 1);
    wait_bcnt(qts, 0, 64);

    /* Disabled between the blocks: it halts there. */
    qtest_writel(qts, TCHANRT(0) + RT_CTL, 0);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(0) + RT_CTL) & CTL_EN, ==, 0);
    qtest_writel(qts, TCHANRT(0) + RT_SWTRIG, 1);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, TCHANRT(0) + RT_BCNT), ==, 64);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0xff);
    qtest_memread(qts, DST, dst, 256);
    g_assert_cmpint(memcmp(dst, src, 64), ==, 0);
    for (int i = 64; i < 256; i++) {
        g_assert_cmpuint(dst[i], ==, 0);
    }

    /* Enabled again: a new descriptor runs whole; the old one is gone. */
    qtest_writel(qts, TCHANRT(0) + RT_CTL, CTL_EN);
    desc_write(qts, DESC2, 1);
    tr_write(qts, DESC2, 0, SRC + 128, DST + 128, 64, 1, true);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC2);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    DESC2);
    g_assert_cmphex(qtest_readl(qts, DESC2 + 128) & 0xff, ==, 0);
    g_assert_cmphex(qtest_readl(qts, DESC + 128) & 0xff, ==, 0xff);
    qtest_memread(qts, DST, dst, 256);
    g_assert_cmpint(memcmp(dst, src, 64), ==, 0);
    g_assert_cmpint(memcmp(dst + 128, src + 128, 64), ==, 0);
    for (int i = 64; i < 128; i++) {
        g_assert_cmpuint(dst[i], ==, 0);
    }
    qtest_quit(qts);
}

static void test_clkstop_rx(void)
{
    QTestState *qts = start_args(ECHO_ARGS);
    uint8_t tx[200], rx[200];

    qtest_irq_intercept_out_named(qts, UDMAP_PATH, "clkstop-ack");
    g_assert_true(ring_cfg_mode(qts, PKT_TCHAN, PKT_TXR_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_CQ, PKT_CQ_MEM, 16, 1));
    g_assert_true(ring_cfg_mode(qts, PKT_RX, PKT_RX_MEM, 16, 0));
    g_assert_true(ring_cfg_mode(qts, PKT_FDQ, PKT_FDQ_MEM, 16, 1));
    g_assert_true(pkt_tx_ch_cfg(qts, PKT_TCHAN, PKT_CQ));
    g_assert_true(rx_ch_cfg(qts, PKT_RX_VALID, PKT_RCHAN, PKT, 0xffff,
                            PKT_FLOW, 1));
    g_assert_true(pkt_flow_cfg(qts, PKT_FLOW, PKT_RX, PKT_FDQ, 4));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, 0x1000 + PKT_TCHAN, EP_TX));
    g_assert_true(psil(qts, PSIL_PAIR, NAVSS_DEV, EP_RX, 0x9000 + PKT_RCHAN));
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(PKT_RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(PKT_TCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, GCFG + 0x4, 0);       /* TIMEOUT_CNT: no wait */
    hdesc_write(qts, PKT_RXD(0), 0, 0, PKT_RXBUF(0), 2024);
    qtest_writel(qts, PKT_RXD(0) + 12, 0);
    qtest_writeq(qts, RING_FIFO(PKT_FDQ) + FIFO_TAIL + 0x1f8, PKT_RXD(0));

    /* Idle: the Rx acknowledge follows its request; Tx's stays low. */
    qtest_set_irq_in(qts, UDMAP_PATH, "clkstop-req", 1, 1);
    clkstop_wait(qts, 1, true);
    g_assert_false(qtest_get_irq(qts, 0));

    /* A packet arriving now is not taken: the sender holds it. */
    for (int i = 0; i < sizeof(tx); i++) {
        tx[i] = i * 5 + 1;
    }
    qtest_memwrite(qts, PKT_TXBUF, tx, sizeof(tx));
    hdesc_write(qts, PKT_TXD, sizeof(tx), PKT_CQ, PKT_TXBUF, sizeof(tx));
    qtest_writeq(qts, PKT_TXR_MEM, PKT_TXD);
    qtest_writel(qts, RING_RT(PKT_TCHAN) + RING_DB, 1);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_RX) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(PKT_CQ) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PCNT), ==, 0);
    g_assert_true(qtest_get_irq(qts, 1));

    /* Withdrawn: the acknowledge falls and the held packet comes in. */
    qtest_set_irq_in(qts, UDMAP_PATH, "clkstop-req", 1, 0);
    clkstop_wait(qts, 1, false);
    wait_occ(qts, PKT_RX, 1);
    wait_occ(qts, PKT_CQ, 1);
    g_assert_cmphex(qtest_readq(qts, PKT_RX_MEM), ==, PKT_RXD(0));
    g_assert_cmpuint(qtest_readl(qts, PKT_RXD(0) + 32), ==, sizeof(tx));
    qtest_memread(qts, PKT_RXBUF(0), rx, sizeof(rx));
    g_assert_cmpint(memcmp(tx, rx, sizeof(rx)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT(PKT_RCHAN) + RT_PCNT), ==, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-udmap/gcfg", test_gcfg);
    qtest_add_func("/ti-k3-udmap/rt", test_rt);
    qtest_add_func("/ti-k3-udmap/ring-monitor", test_ring_monitor);
    qtest_add_func("/ti-k3-udmap/ch-cfg", test_ch_cfg);
    qtest_add_func("/ti-k3-udmap/host-id-all-flows", test_host_id_all_flows);
    qtest_add_func("/ti-k3-udmap/flow-qnum-suppress",
                   test_flow_qnum_suppress);
    qtest_add_func("/ti-k3-udmap/gcfg-regs", test_gcfg_regs);
    qtest_add_func("/ti-k3-udmap/rt-regs", test_rt_regs);
    qtest_add_func("/ti-k3-udmap/rt-status", test_rt_status);
    qtest_add_func("/ti-k3-udmap/cfg-regions", test_cfg_regions);
    qtest_add_func("/ti-k3-udmap/attr-regs", test_attr_regs);
    qtest_add_func("/ti-k3-udmap/flow-psil", test_flow_psil);
    qtest_add_func("/ti-k3-udmap/pdk-rm", test_pdk_rm);
    qtest_add_func("/ti-k3-udmap/pdk-unit-rm", test_pdk_unit_rm);
    qtest_add_func("/ti-k3-udmap/multi-ch-delegate", test_multi_delegate);
    qtest_add_func("/ti-k3-udmap/sec-proxy-events", test_sec_proxy_events);
    qtest_add_func("/ti-k3-udmap/memcpy", test_memcpy);
    qtest_add_func("/ti-k3-udmap/emu-suspend", test_emu_suspend);
    qtest_add_func("/ti-k3-udmap/trigger-event", test_trigger_event);
    qtest_add_func("/ti-k3-udmap/tx-sched", test_tx_sched);
    qtest_add_func("/ti-k3-udmap/pkt-cfg", test_pkt_cfg);
    qtest_add_func("/ti-k3-udmap/pkt-psil-pair", test_pkt_psil_pair);
    qtest_add_func("/ti-k3-udmap/pkt-echo", test_pkt_echo);
    qtest_add_func("/ti-k3-udmap/pkt-tdtype-wait", test_pkt_tdtype_wait);
    qtest_add_func("/ti-k3-udmap/pkt-tdtype-now", test_pkt_tdtype_now);
    qtest_add_func("/ti-k3-udmap/starve-timer", test_starve_timer);
    qtest_add_func("/ti-k3-udmap/pkt-drop", test_pkt_drop);
    qtest_add_func("/ti-k3-udmap/tr-drop", test_tr_drop);
    qtest_add_func("/ti-k3-udmap/pkt-psloc", test_pkt_psloc);
    qtest_add_func("/ti-k3-udmap/cpsw-rx-tdown", test_cpsw_rx_tdown);
#ifdef CONFIG_SLIRP
    qtest_add_func("/ti-k3-udmap/cpsw-tx-maxlen", test_cpsw_tx_maxlen);
    qtest_add_func("/ti-k3-udmap/cpsw-tx-line-rate", test_cpsw_tx_line_rate);
    qtest_add_func("/ti-k3-udmap/cpsw-tx-pkts-pri", test_cpsw_tx_pkts_pri);
    qtest_add_func("/ti-k3-udmap/cpsw-tx-idle-fifo", test_cpsw_tx_idle_fifo);
    qtest_add_func("/ti-k3-udmap/cpsw-csum", test_cpsw_csum);
    qtest_add_func("/ti-k3-udmap/cpsw-vlan-host", test_cpsw_vlan_host);
#endif
    qtest_add_func("/ti-k3-udmap/reject-own-ring", test_reject_own_ring);
    qtest_add_func("/ti-k3-udmap/reject-cq-own-ring",
                   test_reject_cq_own_ring);
    qtest_add_func("/ti-k3-udmap/clkstop-tx", test_clkstop_tx);
    qtest_add_func("/ti-k3-udmap/clkstop-rx", test_clkstop_rx);
    qtest_add_func("/ti-k3-udmap/tx-disable-mid-tr",
                   test_tx_disable_mid_tr);
    return g_test_run();
}
