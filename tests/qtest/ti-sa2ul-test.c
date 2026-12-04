/*
 * QTests for the J784S4 main SA2UL's engines (ti-sa2ul with its data
 * path), on the j784s4-evm machine; its registers and TRNG are
 * j784s4-sa2ul-test's
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Requests go the way Linux's drivers/crypto/sa2ul.c sends them: a
 * packet tchan paired with SA2UL's TX thread 0xca40, an rchan paired with
 * its RX thread 0x4a40 (0x4a41 from 256 bytes on), TISCI messages as in
 * ti-k3-udmap-test.c's packet tests (host 12's tchan/rchan 4, rings 4,
 * 880-882, the rchan's default flow 4 as k3-udma uses for its RX
 * channels). The TX host descriptor carries the EPIB (word 0 zero,
 * swinfo0-2) and psdata (0xffff0000, then the command label, each word
 * the big-endian packing of 4 label bytes, sa2ul.c:578-579, 1011-1024);
 * the security context is built in the driver's logical order and
 * written byte-reversed per 16-byte group (sa_swiz_128()).
 *
 * Expected values: NIST SP 800-38A F.2.1/F.2.2 (AES-128-CBC); FIPS-197
 * Appendix A.1 (w40-w43 of that key's schedule, the decryption
 * context's key); FIPS 180-2 Appendix B.1 (SHA-256 of "abc"); RFC 4231
 * test case 1 (HMAC-SHA-256). Computed with Python 3's hashlib/hmac and
 * kept here: SHA-256 of the bytes 0-255; the HMAC-SHA-256 inner/outer
 * states for RFC 4231 case 1's key (one FIPS 180-4 compression of key ^
 * 0x36.. and key ^ 0x5c.. from the standard initial value, as Linux's
 * hmac_sha256_preparekey() stores them); HMAC-SHA-256 of "Hi There" ||
 * F.2.1's first ciphertext block.
 *
 * isc-hole, isc-region, isc-fw: the context fetch as a bus master
 * (SA2_UL0 CTXCACH_EXT_DMA, Route ID 300, through its CBASS_HC2_0 ISC at
 * 0x4589BC00, default Priv-ID 152): a context in a hole is captured by
 * CBASS_HC2_ERR (not MAIN_CBASS0_ERR) with the ISC's Priv-ID from the
 * default region or a numbered one (SEC, NOPRIV); MCU MSRAM's firewall
 * 1050 passes the fetch with the Priv-ID it allows and blocks it (code 3,
 * packet error 1) with the reset one.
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

#define RM_RING_CFG         0x1110
#define TX_CH_CFG           0x1205
#define RX_CH_CFG           0x1215
#define FLOW_CFG            0x1230
#define PSIL_PAIR           0x1280
#define PSIL_UNPAIR         0x1281

#define UDMAP_DEV           319
#define NAVSS_DEV           280
#define RINGACC_DEV         315

#define RCHANRT(c)          (0x34000000ULL + (c) * 0x1000)
#define TCHANRT(c)          (0x35000000ULL + (c) * 0x1000)
#define RT_CTL              0x000
#define RT_PEER_RT_EN       0x220
#define CTL_EN              (1U << 31)

#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_OCC            0x18
#define FIFO_HEAD           0x000
#define FIFO_TAIL           0x200

#define PKT_TX_VALID        0x0e1f
#define PKT_RX_VALID        0x061e
#define PKT_FLOW_VALID      0x3fc2f
#define PKT                 2
#define TCHAN               4
#define RCHAN               4
#define FLOW                RCHAN       /* the rchan's default flow */
#define CQ                  880
#define RXR                 881
#define FDQ                 882

#define RAM                 0x80000000ULL
#define TXR_MEM             (RAM + 0x100000)
#define CQ_MEM              (RAM + 0x101000)
#define RX_MEM              (RAM + 0x102000)
#define FDQ_MEM             (RAM + 0x103000)
#define TXD                 (RAM + 0x104000)
#define RXD                 (RAM + 0x105000)
#define SC                  (RAM + 0x106000)
#define SC_LEN              352     /* TI Linux 11.02 SA_CTX_MAX_SZ */
#define TXBUF               (RAM + 0x200000)
#define RXBUF               (RAM + 0x300000)

/* SA2UL (sa2ul.h:19-32) and its threads (k3-psil-j784s4.c) */
#define SA2UL               0x04e00000ULL
#define SA_ENGINE_STATUS    (SA2UL + 0x0008)
#define SA_ENABLE_CONTROL   (SA2UL + 0x1000)
#define SA_ENABLE_LINUX     0x00000a8bU     /* sa2ul.c:2333-2335 */
#define SA_TX               0xca40
#define SA_RX1              0x4a40
#define SA_RX2              0x4a41

/* swinfo0 as sa_set_swinfo() builds it: first engine EM1 or AM1 */
#define SW0_EM1             0x45010000U
#define SW0_AM1             0x49010000U

/* TX info0 (k3-udma.c, dmaengine_desc_set_metadata_len()) */
#define INFO0_HOST          (1U << 30)
#define INFO0_EPIB          (1U << 29)
#define INFO0_PSW(n)        ((uint32_t)(n) << 22)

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
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return ldl_le_p(&resp.b[4]) & ACK;
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    return qts;
}

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

static bool ring_cfg(QTestState *qts, uint16_t ring, uint64_t base)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], 16);
    m.b[28] = 1;                        /* mode: MESSAGE */
    m.b[29] = 1;                        /* size: 8-byte elements */
    return tisci(qts, &m);
}

static bool pkt_tx_ch_cfg(QTestState *qts, uint16_t index, uint16_t cq)
{
    Msg m = msg(TX_CH_CFG);

    stl_le_p(&m.b[8], PKT_TX_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], index);
    m.b[20] = PKT;                      /* tx_chan_type */
    stw_le_p(&m.b[22], 32);             /* tx_fetch_size: 128-byte desc */
    stw_le_p(&m.b[25], cq);
    return tisci(qts, &m);
}

static bool rx_ch_cfg(QTestState *qts, uint16_t index)
{
    Msg m = msg(RX_CH_CFG);

    stl_le_p(&m.b[8], PKT_RX_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[16], 32);             /* rx_fetch_size */
    stw_le_p(&m.b[18], 0xffff);         /* rxcq_qnum: none */
    stw_le_p(&m.b[24], 0);              /* flowid_start, cnt: none */
    stw_le_p(&m.b[26], 0);
    m.b[30] = PKT;                      /* rx_chan_type */
    return tisci(qts, &m);
}

/* k3-udma.c's RX flow for its channels: EPIB and psdata, wait on starve */
static bool pkt_flow_cfg(QTestState *qts, uint16_t flow, uint16_t dest,
                         uint16_t fdq)
{
    Msg m = msg(FLOW_CFG);

    stl_le_p(&m.b[8], PKT_FLOW_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], flow);
    m.b[16] = 1;                        /* rx_einfo_present */
    m.b[17] = 1;                        /* rx_psinfo_present */
    m.b[18] = 1;                        /* rx_error_handling: wait */
    stw_le_p(&m.b[22], dest);
    for (int i = 0; i < 4; i++) {
        stw_le_p(&m.b[32 + 2 * i], fdq);
    }
    return tisci(qts, &m);
}

static bool psil(QTestState *qts, uint16_t type, uint32_t src, uint32_t dst)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return tisci(qts, &m);
}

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

/* Channels, rings, flow and PSI-L pairs as Linux's sa2ul probe ends up */
static QTestState *start_sa2ul(bool enable)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, TCHAN, TXR_MEM));
    g_assert_true(ring_cfg(qts, CQ, CQ_MEM));
    g_assert_true(ring_cfg(qts, RXR, RX_MEM));
    g_assert_true(ring_cfg(qts, FDQ, FDQ_MEM));
    g_assert_true(pkt_tx_ch_cfg(qts, TCHAN, CQ));
    g_assert_true(rx_ch_cfg(qts, RCHAN));
    g_assert_true(pkt_flow_cfg(qts, FLOW, RXR, FDQ));
    /* SA2UL's threads are registered: the pairs are ACKed. */
    g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCHAN, SA_TX));
    g_assert_true(psil(qts, PSIL_PAIR, SA_RX1, 0x9000 + RCHAN));
    qtest_writel(qts, RCHANRT(RCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, RCHANRT(RCHAN) + RT_CTL, CTL_EN);
    qtest_writel(qts, TCHANRT(TCHAN) + RT_PEER_RT_EN, CTL_EN);
    qtest_writel(qts, TCHANRT(TCHAN) + RT_CTL, CTL_EN);
    if (enable) {
        /* sa2ul.c:2336-2339: STATUS lacks the bits, so it writes them */
        g_assert_cmphex(qtest_readl(qts, SA_ENGINE_STATUS), ==, 0);
        qtest_writel(qts, SA_ENABLE_CONTROL, SA_ENABLE_LINUX);
    }
    return qts;
}

/* sa_swiz_128(): each 16-byte group of the logical context reversed */
static void sc_write_at(QTestState *qts, uint64_t at, const uint8_t *logical)
{
    uint8_t mem[SC_LEN];

    for (int i = 0; i < SC_LEN; i++) {
        mem[i] = logical[(i & ~15) + 15 - (i & 15)];
    }
    qtest_memwrite(qts, at, mem, sizeof(mem));
}

static void sc_write(QTestState *qts, const uint8_t *logical)
{
    sc_write_at(qts, SC, logical);
}

/* sa_init_sc()'s SCCTL: owner CP_ACE, F/E control, sc_id, priv_id/priv */
static void sc_init(uint8_t *sc, uint8_t fe, uint16_t sc_id)
{
    memset(sc, 0, SC_LEN);
    sc[0] = 0x80;
    sc[1] = fe;
    stw_le_p(&sc[2], sc_id);
    sc[5] = 1;
    sc[6] = 1;
}

typedef struct Req {
    uint32_t swinfo0;
    uint8_t egress;
    uint32_t psdata[16];        /* psdata word 1 on: the command label */
    unsigned npsw;              /* declared psdata words, incl. word 0 */
    const uint8_t *data;
    uint32_t len;
    uint64_t sc;                /* the context's address; 0: SC */
} Req;

/* The TX descriptor (sa_prepare_tx_desc()) and an RX descriptor. */
static void req_post(QTestState *qts, const Req *r, bool rx_desc)
{
    uint8_t z[0x100] = { 0 };
    uint64_t sc = r->sc ? r->sc : SC;

    qtest_memwrite(qts, TXBUF, r->data, r->len);
    qtest_memwrite(qts, TXD, z, sizeof(z));
    qtest_writel(qts, TXD, INFO0_HOST | INFO0_EPIB | INFO0_PSW(r->npsw) |
                 r->len);
    qtest_writel(qts, TXD + 4, 0x3fff | (TCHAN << 14));
    qtest_writel(qts, TXD + 8, CQ);
    qtest_writeq(qts, TXD + 0x18, TXBUF);
    qtest_writel(qts, TXD + 0x20, r->len);
    qtest_writel(qts, TXD + 0x24, r->len);
    qtest_writeq(qts, TXD + 0x28, TXBUF);
    /* EPIB: timestamp 0, swinfo0-2 */
    qtest_writel(qts, TXD + 0x34, r->swinfo0);
    qtest_writel(qts, TXD + 0x38, (uint32_t)sc);
    qtest_writel(qts, TXD + 0x3c, (uint32_t)(sc >> 32) |
                 ((uint32_t)r->egress << 24));
    qtest_writel(qts, TXD + 0x40, 0xffff0000);
    for (unsigned i = 1; i < r->npsw; i++) {
        qtest_writel(qts, TXD + 0x40 + 4 * i, r->psdata[i - 1]);
    }
    if (rx_desc) {
        qtest_memwrite(qts, RXD, z, sizeof(z));
        qtest_writel(qts, RXD, INFO0_HOST);
        qtest_writeq(qts, RXD + 0x18, RXBUF);
        qtest_writel(qts, RXD + 0x20, 0x1000);
        qtest_writel(qts, RXD + 0x24, 0x1000);
        qtest_writeq(qts, RXD + 0x28, RXBUF);
        qtest_writeq(qts, RING_FIFO(FDQ) + FIFO_TAIL + 0x1f8, RXD);
    }
    qtest_writeq(qts, RING_FIFO(TCHAN) + FIFO_TAIL + 0x1f8, TXD);
}

/* The TX descriptor back on the CQ, the RX one on the RX ring. */
static void req_done(QTestState *qts, uint32_t len, unsigned rx_psw)
{
    wait_occ(qts, RXR, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    TXD);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXR) + FIFO_HEAD + 0x1f8),
                    ==, RXD);
    /* host descriptor, EPIB present (results at +0x40), psdata words */
    g_assert_cmphex(qtest_readl(qts, RXD), ==,
                    INFO0_HOST | INFO0_EPIB | INFO0_PSW(rx_psw) | len);
    /* no packet error */
    g_assert_cmphex(qtest_readl(qts, RXD + 4) >> 28, ==, 0);
}

static void check_psdata_be(QTestState *qts, const uint8_t *bytes,
                            unsigned n)
{
    for (unsigned i = 0; i < n / 4; i++) {
        g_assert_cmphex(qtest_readl(qts, RXD + 0x40 + 4 * i), ==,
                        (uint32_t)ldl_be_p(&bytes[4 * i]));
    }
}

/* NIST SP 800-38A F.2.1 */
static const uint8_t aes_key[16] = {
    0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
    0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c,
};
/* FIPS-197 A.1: w40-w43 of aes_key's schedule (sa_aes_inv_key()) */
static const uint8_t aes_key_tail[16] = {
    0xd0, 0x14, 0xf9, 0xa8, 0xc9, 0xee, 0x25, 0x89,
    0xe1, 0x3f, 0x0c, 0xc8, 0xb6, 0x63, 0x0c, 0xa6,
};
static const uint8_t aes_iv[16] = {
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
};
static const uint8_t aes_pt[64] = {
    0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
    0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
    0xae, 0x2d, 0x8a, 0x57, 0x1e, 0x03, 0xac, 0x9c,
    0x9e, 0xb7, 0x6f, 0xac, 0x45, 0xaf, 0x8e, 0x51,
    0x30, 0xc8, 0x1c, 0x46, 0xa3, 0x5c, 0xe4, 0x11,
    0xe5, 0xfb, 0xc1, 0x19, 0x1a, 0x0a, 0x52, 0xef,
    0xf6, 0x9f, 0x24, 0x45, 0xdf, 0x4f, 0x9b, 0x17,
    0xad, 0x2b, 0x41, 0x7b, 0xe6, 0x6c, 0x37, 0x10,
};
static const uint8_t aes_ct[64] = {
    0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
    0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d,
    0x50, 0x86, 0xcb, 0x9b, 0x50, 0x72, 0x19, 0xee,
    0x95, 0xdb, 0x11, 0x3a, 0x91, 0x76, 0x78, 0xb2,
    0x73, 0xbe, 0xd6, 0xb8, 0xe3, 0xc1, 0x74, 0x3b,
    0x71, 0x16, 0xe6, 0x9e, 0x22, 0x22, 0x95, 0x16,
    0x3f, 0xf1, 0xca, 0xa1, 0x68, 0x1f, 0xac, 0x09,
    0x12, 0x0e, 0xca, 0x30, 0x75, 0x86, 0xe1, 0xa7,
};

/* mci_cbc_enc_array[0], mci_cbc_dec_array[0], the no-IV pair (sa2ul.c) */
static const uint8_t mci_cbc_enc128[10] = {
    0x61, 0x00, 0x00, 0x18, 0x88, 0x0a, 0xaa, 0x4b, 0x7e, 0x00,
};
static const uint8_t mci_cbc_dec128[10] = {
    0x71, 0x00, 0x00, 0x80, 0x8a, 0xca, 0x98, 0xf4, 0x40, 0xc0,
};
static const uint8_t mci_cbc_enc128_no_iv[10] = {
    0x21, 0x00, 0x00, 0x18, 0x88, 0x0a, 0xaa, 0x4b, 0x7e, 0x00,
};
static const uint8_t mci_cbc_dec128_no_iv[10] = {
    0x31, 0x00, 0x00, 0x80, 0x8a, 0xca, 0x98, 0xf4, 0x40, 0xc0,
};

/* A cbc(aes) request: cmdl 0x1418LLLL, 0x00620000, the IV (sa2ul.c) */
static void aes_cbc_req(Req *r, const uint8_t *data, uint32_t len)
{
    memset(r, 0, sizeof(*r));
    r->swinfo0 = SW0_EM1 | 1;
    r->egress = 16;
    r->psdata[0] = 0x14180000 | len;
    r->psdata[1] = 0x00620000;
    for (int i = 0; i < 4; i++) {
        r->psdata[2 + i] = ldl_be_p(&aes_iv[4 * i]);
    }
    r->npsw = 7;
    r->data = data;
    r->len = len;
}

/* cbc(aes) encrypt, NIST SP 800-38A F.2.1, held until the ports are on */
static void test_aes_cbc_enc(void)
{
    QTestState *qts = start_sa2ul(false);
    uint8_t sc[SC_LEN], out[64];
    Req r;

    sc_init(sc, 0x8d, 1);               /* enc only */
    memcpy(&sc[65], mci_cbc_enc128, sizeof(mci_cbc_enc128));
    memcpy(&sc[96], aes_key, sizeof(aes_key));
    sc_write(qts, sc);
    aes_cbc_req(&r, aes_pt, sizeof(aes_pt));
    req_post(qts, &r, true);
    /* ENGINE_ENABLE_CONTROL still 0: the packet waits in the tchan */
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXR) + RING_OCC), ==, 0);
    qtest_writel(qts, SA_ENABLE_CONTROL, SA_ENABLE_LINUX);
    req_done(qts, sizeof(aes_pt), 4);
    qtest_memread(qts, RXBUF, out, sizeof(out));
    g_assert_cmpint(memcmp(out, aes_ct, sizeof(out)), ==, 0);
    /* the next IV, the last ciphertext block, in psdata words 0-3 */
    check_psdata_be(qts, &aes_ct[48], 16);
    /* the TX EPIB echoed */
    g_assert_cmphex(qtest_readl(qts, RXD + 0x34), ==, SW0_EM1 | 1);
    qtest_quit(qts);
}

/* cbc(aes) decrypt, F.2.2, from the inverse key; back-pressure */
static void test_aes_cbc_dec(void)
{
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[SC_LEN], out[64];
    Req r;

    sc_init(sc, 0x8d, 2);
    memcpy(&sc[65], mci_cbc_dec128, sizeof(mci_cbc_dec128));
    memcpy(&sc[96], aes_key_tail, sizeof(aes_key_tail));
    sc_write(qts, sc);
    aes_cbc_req(&r, aes_ct, sizeof(aes_ct));
    r.swinfo0 = SW0_EM1 | 2;
    /* No free RX descriptor: nothing comes back (rx_error_handling 1) */
    req_post(qts, &r, false);
    g_usleep(20 * 1000);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(CQ) + RING_OCC), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXR) + RING_OCC), ==, 0);
    /* The FDQ push lets it through (space -> kick) */
    qtest_writel(qts, RXD, INFO0_HOST);
    qtest_writeq(qts, RXD + 0x18, RXBUF);
    qtest_writel(qts, RXD + 0x20, 0x1000);
    qtest_writel(qts, RXD + 0x24, 0x1000);
    qtest_writeq(qts, RXD + 0x28, RXBUF);
    qtest_writeq(qts, RING_FIFO(FDQ) + FIFO_TAIL + 0x1f8, RXD);
    /*
     * The starved rchan looks at its free queue again only after GCFG
     * PERF_CTRL TIMEOUT_CNT (reset 40h, 256 ns of virtual time in the
     * UDMAP model): step past it.
     */
    qtest_clock_step(qts, 1000);
    req_done(qts, sizeof(aes_ct), 4);
    qtest_memread(qts, RXBUF, out, sizeof(out));
    g_assert_cmpint(memcmp(out, aes_pt, sizeof(out)), ==, 0);
    check_psdata_be(qts, &aes_ct[48], 16);
    qtest_quit(qts);
}

/* sha256 of "abc" (FIPS 180-2 B.1), and of 256 bytes on rx2 (0x4a41) */
static void test_sha256(void)
{
    static const uint8_t abc_digest[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    /* hashlib.sha256(bytes(range(256))) */
    static const uint8_t d256_digest[32] = {
        0x40, 0xaf, 0xf2, 0xe9, 0xd2, 0xd8, 0x92, 0x2e,
        0x47, 0xaf, 0xd4, 0x64, 0x8e, 0x69, 0x67, 0x49,
        0x71, 0x58, 0x78, 0x5f, 0xbd, 0x1d, 0xa8, 0x70,
        0xe7, 0x11, 0x02, 0x66, 0xbf, 0x94, 0x48, 0x80,
    };
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[SC_LEN], data[256], out[256];
    Req r = { 0 };

    sc_init(sc, 0x65, 3);               /* auth (+ empty enc) */
    sc[129] = 0x54;                     /* upload | basic | SHA-256 */
    sc_write(qts, sc);
    r.swinfo0 = SW0_AM1 | 3;
    r.egress = 32;
    r.psdata[0] = 0x14080000 | 3;
    r.psdata[1] = 0;
    r.npsw = 3;
    r.data = (const uint8_t *)"abc";
    r.len = 3;
    req_post(qts, &r, true);
    req_done(qts, 3, 8);
    check_psdata_be(qts, abc_digest, 32);
    qtest_memread(qts, RXBUF, out, 3);
    g_assert_cmpint(memcmp(out, "abc", 3), ==, 0);   /* passed through */

    /*
     * TI's Linux 11.02 (sa_sha_setup(), sa_init_sc()): F/E 0x4d, a
     * 128-byte encryption part, so the auth part at 192 (byte 129 zero)
     */
    sc_init(sc, 0x4d, 9);
    sc[193] = 0x54;
    sc_write(qts, sc);
    r.swinfo0 = SW0_AM1 | 9;
    req_post(qts, &r, true);
    req_done(qts, 3, 8);
    check_psdata_be(qts, abc_digest, 32);

    /* 256 bytes and more: the engine answers on 0x4a41 */
    for (int i = 0; i < 256; i++) {
        data[i] = i;
    }
    g_assert_true(psil(qts, PSIL_UNPAIR, SA_RX1, 0x9000 + RCHAN));
    g_assert_true(psil(qts, PSIL_PAIR, SA_RX2, 0x9000 + RCHAN));
    r.psdata[0] = 0x14080000 | 256;
    r.data = data;
    r.len = 256;
    req_post(qts, &r, true);
    req_done(qts, 256, 8);
    check_psdata_be(qts, d256_digest, 32);
    qtest_memread(qts, RXBUF, out, 256);
    g_assert_cmpint(memcmp(out, data, 256), ==, 0);
    qtest_quit(qts);
}

/* RFC 4231 case 1 key's HMAC-SHA-256 states, big-endian words */
static const uint32_t hmac_ipad[8] = {
    0x2bb21804, 0x23b95bf9, 0xb4e8258c, 0xfab5e654,
    0x11f2921e, 0x4feb78ee, 0x9890e5fe, 0x64b78036,
};
static const uint32_t hmac_opad[8] = {
    0x27e7739f, 0xd9562583, 0x56d666e2, 0x5f810de8,
    0xec5e4f8a, 0x553d4fb8, 0x3cff20ba, 0x10234b40,
};

/*
 * @fe: the SCCTL fetch/evict byte, 0x65 (mainline Linux: the auth part at
 * 128 after a 64-byte encryption part) or 0x6d (TI's Linux 11.02: at 192
 * after a 128-byte one).
 */
static void authenc_sc(QTestState *qts, bool enc, uint16_t sc_id, uint8_t fe)
{
    uint8_t sc[SC_LEN];
    unsigned a = fe == 0x6d ? 192 : 128;

    sc_init(sc, fe, sc_id);
    memcpy(&sc[65], enc ? mci_cbc_enc128_no_iv : mci_cbc_dec128_no_iv, 10);
    memcpy(&sc[96], enc ? aes_key : aes_key_tail, 16);
    sc[a + 1] = 0x44;                   /* upload | HMAC-SHA-256 */
    for (int i = 0; i < 8; i++) {
        stl_be_p(&sc[a + 32 + 4 * i], hmac_ipad[i]);
        stl_be_p(&sc[a + 64 + 4 * i], hmac_opad[i]);
    }
    sc_write(qts, sc);
}

/*
 * authenc(hmac(sha256),cbc(aes)), assoclen 8 ("Hi There"): encrypt
 * (EM1 then AM1) of F.2.1's first block, decrypt (AM1 then EM1) back; and
 * with no ciphertext the tag is RFC 4231 case 1's.
 */
static void test_authenc(const void *opaque)
{
    uint8_t fe = GPOINTER_TO_UINT(opaque);
    static const uint8_t tag_ct[32] = {   /* HMAC over "Hi There" || ct */
        0x92, 0x5b, 0x42, 0x50, 0x07, 0xc9, 0xfc, 0x43,
        0xe8, 0x6b, 0xfd, 0xf1, 0x90, 0xcb, 0xc4, 0xf9,
        0xa7, 0x62, 0x43, 0xc6, 0xb5, 0x9f, 0x7f, 0x68,
        0xb7, 0xb2, 0x81, 0x76, 0x18, 0x27, 0xa3, 0x6d,
    };
    static const uint8_t tag_rfc4231[32] = {
        0xb0, 0x34, 0x4c, 0x61, 0xd8, 0xdb, 0x38, 0x53,
        0x5c, 0xa8, 0xaf, 0xce, 0xaf, 0x0b, 0xf1, 0x2b,
        0x88, 0x1d, 0xc2, 0x00, 0xc9, 0x83, 0x3d, 0xa7,
        0x26, 0xe9, 0x37, 0x6c, 0x2e, 0x32, 0xcf, 0xf7,
    };
    QTestState *qts = start_sa2ul(true);
    uint8_t in[24], out[24];
    Req r = { 0 };

    /* encrypt: cmdl 0x0418EEEE, (a << 24) | 0x00620000, IV, 0x1408AAAA */
    authenc_sc(qts, true, 4, fe);
    memcpy(in, "Hi There", 8);
    memcpy(&in[8], aes_pt, 16);
    r.swinfo0 = SW0_EM1 | 4;
    r.egress = 32;
    r.psdata[0] = 0x04180000 | 16;
    r.psdata[1] = (8U << 24) | 0x00620000;
    for (int i = 0; i < 4; i++) {
        r.psdata[2 + i] = ldl_be_p(&aes_iv[4 * i]);
    }
    r.psdata[6] = 0x14080000 | 24;
    r.psdata[7] = 0;
    r.npsw = 9;
    r.data = in;
    r.len = 24;
    req_post(qts, &r, true);
    req_done(qts, 24, 8);
    qtest_memread(qts, RXBUF, out, 24);
    g_assert_cmpint(memcmp(out, "Hi There", 8), ==, 0);
    g_assert_cmpint(memcmp(&out[8], aes_ct, 16), ==, 0);
    check_psdata_be(qts, tag_ct, 32);

    /* decrypt: cmdl 0x0208AAAA, 0, 0x1418EEEE, (a << 24) | 0x00620000, IV */
    authenc_sc(qts, false, 5, fe);
    memcpy(&in[8], aes_ct, 16);
    r.swinfo0 = SW0_AM1 | 5;
    r.psdata[0] = 0x02080000 | 24;
    r.psdata[1] = 0;
    r.psdata[2] = 0x14180000 | 16;
    r.psdata[3] = (8U << 24) | 0x00620000;
    for (int i = 0; i < 4; i++) {
        r.psdata[4 + i] = ldl_be_p(&aes_iv[4 * i]);
    }
    req_post(qts, &r, true);
    req_done(qts, 24, 8);
    qtest_memread(qts, RXBUF, out, 24);
    g_assert_cmpint(memcmp(out, "Hi There", 8), ==, 0);
    g_assert_cmpint(memcmp(&out[8], aes_pt, 16), ==, 0);
    check_psdata_be(qts, tag_ct, 32);

    /* encrypt with cryptlen 0: the tag is HMAC-SHA-256 of "Hi There" */
    authenc_sc(qts, true, 4, fe);
    r.swinfo0 = SW0_EM1 | 4;
    r.psdata[0] = 0x04180000 | 0;
    r.psdata[1] = (8U << 24) | 0x00620000;
    for (int i = 0; i < 4; i++) {
        r.psdata[2 + i] = ldl_be_p(&aes_iv[4 * i]);
    }
    r.psdata[6] = 0x14080000 | 8;
    r.psdata[7] = 0;
    r.len = 8;
    req_post(qts, &r, true);
    req_done(qts, 8, 8);
    check_psdata_be(qts, tag_rfc4231, 32);
    qtest_quit(qts);
}

/*
 * ecb(aes) with 192- and 256-bit keys, NIST SP 800-38A F.1.3 and F.1.5
 * block 1, encrypt with the key, decrypt from the key schedule's tail
 * (words 48-53, the two past AES-192's end as sa_aes_inv_key() carries
 * them, and words 52-59; computed with a FIPS-197 key expansion in
 * Python and checked to run back to the key). psdata as Linux declares
 * it: 7 words, the label's 8 bytes, then the request-type word and stack
 * junk (sa2ul.c:1089), which the model must not read as a label.
 */
static void test_aes_ecb(void)
{
    static const struct {
        uint8_t keylen;
        uint8_t mci3;           /* MCI byte 3: 0x84 AES-192, 0x88 AES-256 */
        uint8_t key[32];
        uint8_t tail[32];
        uint8_t ct[16];
    } v[] = {
        { 24, 0x84,
          { 0x8e, 0x73, 0xb0, 0xf7, 0xda, 0x0e, 0x64, 0x52,
            0xc8, 0x10, 0xf3, 0x2b, 0x80, 0x90, 0x79, 0xe5,
            0x62, 0xf8, 0xea, 0xd2, 0x52, 0x2c, 0x6b, 0x7b },
          { 0xe9, 0x8b, 0xa0, 0x6f, 0x44, 0x8c, 0x77, 0x3c,
            0x8e, 0xcc, 0x72, 0x04, 0x01, 0x00, 0x22, 0x02,
            0x29, 0x2d, 0x34, 0x68, 0x95, 0x11, 0xd3, 0xdd },
          { 0xbd, 0x33, 0x4f, 0x1d, 0x6e, 0x45, 0xf2, 0x5f,
            0xf7, 0x12, 0xa2, 0x14, 0x57, 0x1f, 0xa5, 0xcc } },
        { 32, 0x88,
          { 0x60, 0x3d, 0xeb, 0x10, 0x15, 0xca, 0x71, 0xbe,
            0x2b, 0x73, 0xae, 0xf0, 0x85, 0x7d, 0x77, 0x81,
            0x1f, 0x35, 0x2c, 0x07, 0x3b, 0x61, 0x08, 0xd7,
            0x2d, 0x98, 0x10, 0xa3, 0x09, 0x14, 0xdf, 0xf4 },
          { 0xca, 0xfa, 0xaa, 0xe3, 0xe4, 0xd5, 0x9b, 0x34,
            0x9a, 0xdf, 0x6a, 0xce, 0xbd, 0x10, 0x19, 0x0d,
            0xfe, 0x48, 0x90, 0xd1, 0xe6, 0x18, 0x8d, 0x0b,
            0x04, 0x6d, 0xf3, 0x44, 0x70, 0x6c, 0x63, 0x1e },
          { 0xf3, 0xee, 0xd1, 0xbd, 0xb5, 0xd2, 0xa0, 0x3c,
            0x06, 0x4b, 0x5a, 0x7e, 0x3d, 0xb1, 0x81, 0xf8 } },
    };
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[SC_LEN], out[16];
    Req r = { 0 };

    r.egress = 0;
    r.psdata[0] = 0x14080000 | 16;
    r.psdata[1] = 0;
    r.psdata[2] = 0x00000001;           /* the request-type word */
    r.psdata[3] = 0xa5a5a5a5;           /* stack junk */
    r.psdata[4] = 0x5a5a5a5a;
    r.psdata[5] = 0xdeadbeef;
    r.npsw = 7;
    r.len = 16;
    for (int i = 0; i < ARRAY_SIZE(v); i++) {
        for (int enc = 1; enc >= 0; enc--) {
            sc_init(sc, 0x8d, 7 + i);
            sc[65] = enc ? 0x21 : 0x31;
            sc[68] = v[i].mci3;
            sc[69] = 0x8a;
            sc[70] = 0x04;
            sc[71] = 0xb7;
            sc[72] = 0x90;
            memcpy(&sc[96], enc ? v[i].key : v[i].tail, v[i].keylen);
            sc_write(qts, sc);
            r.swinfo0 = SW0_EM1 | (7 + i);
            r.data = enc ? aes_pt : v[i].ct;
            req_post(qts, &r, true);
            req_done(qts, 16, 0);
            qtest_memread(qts, RXBUF, out, 16);
            g_assert_cmpint(memcmp(out, enc ? v[i].ct : aes_pt, 16), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * cbc(des3_ede) and ecb(des3_ede), both directions, as sa_3des_*_setkey()
 * sets them up: the MCI arrays of sa2ul.c:436-458, the 24-byte key
 * K1|K2|K3 at enc + 32, CBC's label 0x1410LLLL, ctrl1 0x61 and the 8-byte
 * IV, egress 8 (iv_out_size). Key and plaintext: NIST SP 800-67 Rev. 2's
 * example keys and the 24 bytes "The quick brown fox jump"; ciphertexts
 * computed with OpenSSL 3.0.13 (enc -des-ede3-cbc / -des-ede3 -nopad).
 */
static void test_des3(void)
{
    static const uint8_t key[24] = {
        0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
        0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x01,
        0x45, 0x67, 0x89, 0xab, 0xcd, 0xef, 0x01, 0x23,
    };
    static const uint8_t iv[8] = {
        0xf6, 0x9f, 0x24, 0x45, 0xdf, 0x4f, 0x9b, 0x17,
    };
    /* "The quick brown fox jump" */
    static const uint8_t pt[24] = {
        0x54, 0x68, 0x65, 0x20, 0x71, 0x75, 0x69, 0x63,
        0x6b, 0x20, 0x62, 0x72, 0x6f, 0x77, 0x6e, 0x20,
        0x66, 0x6f, 0x78, 0x20, 0x6a, 0x75, 0x6d, 0x70,
    };
    static const uint8_t ct_cbc[24] = {
        0x63, 0x69, 0x3c, 0x3d, 0x37, 0x8a, 0x86, 0x2f,
        0x80, 0x51, 0xae, 0x7c, 0x29, 0x34, 0xa2, 0x96,
        0xaa, 0x6c, 0x31, 0x02, 0xb6, 0xe5, 0xb7, 0x9e,
    };
    static const uint8_t ct_ecb[24] = {
        0x1c, 0xcf, 0x23, 0x86, 0x9d, 0x09, 0x33, 0x3e,
        0xcc, 0xe2, 0x1c, 0x81, 0x12, 0x25, 0x6f, 0xe6,
        0x68, 0xd5, 0xc0, 0x5d, 0xd9, 0xb6, 0xb9, 0x00,
    };
    static const uint8_t mci[4][10] = {
        { 0x60, 0x00, 0x00, 0x18, 0x88, 0x52, 0xaa, 0x4b, 0x7e, 0x00 },
        { 0x70, 0x00, 0x00, 0x85, 0x0a, 0xca, 0x98, 0xf4, 0x40, 0xc0 },
        { 0x20, 0x00, 0x00, 0x85, 0x0a, 0x04, 0xb7, 0x90, 0x00, 0x00 },
        { 0x30, 0x00, 0x00, 0x85, 0x0a, 0x04, 0xb7, 0x90, 0x00, 0x00 },
    };
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[SC_LEN], out[24];

    for (int i = 0; i < 4; i++) {
        bool cbc = i < 2, enc = !(i & 1);
        const uint8_t *ct = cbc ? ct_cbc : ct_ecb;
        Req r = { 0 };

        sc_init(sc, 0x8d, 20 + i);
        memcpy(&sc[65], mci[i], sizeof(mci[i]));
        memcpy(&sc[96], key, sizeof(key));
        sc_write(qts, sc);
        r.swinfo0 = SW0_EM1 | (20 + i);
        r.data = enc ? pt : ct;
        r.len = sizeof(pt);
        if (cbc) {
            r.egress = 8;
            r.psdata[0] = 0x14100000 | sizeof(pt);
            r.psdata[1] = 0x00610000;
            r.psdata[2] = ldl_be_p(&iv[0]);
            r.psdata[3] = ldl_be_p(&iv[4]);
            r.npsw = 5;
        } else {
            r.psdata[0] = 0x14080000 | sizeof(pt);
            r.npsw = 3;
        }
        req_post(qts, &r, true);
        req_done(qts, sizeof(pt), cbc ? 4 : 0);
        qtest_memread(qts, RXBUF, out, sizeof(out));
        g_assert_cmpint(memcmp(out, enc ? ct : pt, sizeof(out)), ==, 0);
        if (cbc) {
            /* the next IV, the last ciphertext block, in words 2-3 */
            g_assert_cmphex(qtest_readl(qts, RXD + 0x40), ==, 0);
            g_assert_cmphex(qtest_readl(qts, RXD + 0x44), ==, 0);
            g_assert_cmphex(qtest_readl(qts, RXD + 0x48), ==,
                            (uint32_t)ldl_be_p(&ct[16]));
            g_assert_cmphex(qtest_readl(qts, RXD + 0x4c), ==,
                            (uint32_t)ldl_be_p(&ct[20]));
        }
    }
    qtest_quit(qts);
}

/*
 * SA2_UL's whole PSI-L block (TRM 10.2.9.2.4, Table 10-141 base 0x4A40,
 * Table 10-147 16 source / 8 destination threads): RM_PSIL_PAIR of the
 * last thread of each side is ACKed, of the first thread past it NAKed
 * (no endpoint registers 0xca48 or 0x4a50); each pair undone before the
 * next, as the channels pair once.
 */
static void test_psil_threads(void)
{
    QTestState *qts = start();

    g_assert_true(ring_cfg(qts, TCHAN, TXR_MEM));
    g_assert_true(ring_cfg(qts, CQ, CQ_MEM));
    g_assert_true(pkt_tx_ch_cfg(qts, TCHAN, CQ));
    g_assert_true(rx_ch_cfg(qts, RCHAN));
    for (uint32_t t = 0xca40; t <= 0xca47; t++) {
        g_assert_true(psil(qts, PSIL_PAIR, 0x1000 + TCHAN, t));
        g_assert_true(psil(qts, PSIL_UNPAIR, 0x1000 + TCHAN, t));
    }
    g_assert_false(psil(qts, PSIL_PAIR, 0x1000 + TCHAN, 0xca48));
    for (uint32_t t = 0x4a40; t <= 0x4a4f; t++) {
        g_assert_true(psil(qts, PSIL_PAIR, t, 0x9000 + RCHAN));
        g_assert_true(psil(qts, PSIL_UNPAIR, t, 0x9000 + RCHAN));
    }
    g_assert_false(psil(qts, PSIL_PAIR, 0x4a50, 0x9000 + RCHAN));
    qtest_quit(qts);
}

/* A context with an MCI none of Linux's: data back unchanged, error 1 */
static void test_bad_mci(void)
{
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[SC_LEN], out[64];
    Req r;

    sc_init(sc, 0x8d, 6);
    sc[65] = 0x5a;
    memcpy(&sc[96], aes_key, sizeof(aes_key));
    sc_write(qts, sc);
    aes_cbc_req(&r, aes_pt, sizeof(aes_pt));
    r.swinfo0 = SW0_EM1 | 6;
    req_post(qts, &r, true);
    wait_occ(qts, RXR, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXR) + FIFO_HEAD + 0x1f8),
                    ==, RXD);
    g_assert_cmphex(qtest_readl(qts, RXD + 4) >> 28, ==, 1);
    g_assert_cmphex(qtest_readl(qts, RXD) & 0x3fffff, ==, sizeof(aes_pt));
    qtest_memread(qts, RXBUF, out, sizeof(out));
    g_assert_cmpint(memcmp(out, aes_pt, sizeof(out)), ==, 0);
    qtest_quit(qts);
}

/*
 * An engine disabled in ENGINE_ENABLE_CONTROL: the packet comes back
 * unworked with packet error 1 (the model's reading, HW-VERIFY in
 * ti-sa2ul.c). data = the enable bit cleared from Linux's 0xa8b.
 */
static void test_engine_disabled(const void *data)
{
    uint32_t off = GPOINTER_TO_UINT(data);
    QTestState *qts = start_sa2ul(false);
    uint8_t sc[SC_LEN], out[64];
    Req r = { 0 };
    uint32_t len;

    qtest_writel(qts, SA_ENABLE_CONTROL, SA_ENABLE_LINUX & ~off);
    g_assert_cmphex(qtest_readl(qts, SA_ENGINE_STATUS), ==,
                    SA_ENABLE_LINUX & ~off);
    if (off == 0x2) {                   /* AUTHSS: sha256 of "abc" */
        sc_init(sc, 0x65, 3);
        sc[129] = 0x54;
        sc_write(qts, sc);
        r.swinfo0 = SW0_AM1 | 3;
        r.egress = 32;
        r.psdata[0] = 0x14080000 | 3;
        r.psdata[1] = 0;
        r.npsw = 3;
        r.data = (const uint8_t *)"abc";
        r.len = len = 3;
    } else {                            /* ENCSS, CTXCACH: cbc(aes) */
        sc_init(sc, 0x8d, 1);
        memcpy(&sc[65], mci_cbc_enc128, sizeof(mci_cbc_enc128));
        memcpy(&sc[96], aes_key, sizeof(aes_key));
        sc_write(qts, sc);
        aes_cbc_req(&r, aes_pt, sizeof(aes_pt));
        len = sizeof(aes_pt);
    }
    req_post(qts, &r, true);
    wait_occ(qts, RXR, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readl(qts, RXD + 4) >> 28, ==, 1);
    g_assert_cmphex(qtest_readl(qts, RXD) & 0x3fffff, ==, len);
    qtest_memread(qts, RXBUF, out, len);
    g_assert_cmpint(memcmp(out, off == 0x2 ? (const uint8_t *)"abc" : aes_pt,
                           len), ==, 0);
    qtest_quit(qts);
}

/*
 * The context fetch as a bus master: SA2_UL0 CTXCACH_EXT_DMA, Route ID
 * 300 (appendix 008), through its ISC in CBASS_HC2_0 at 0x4589BC00
 * (appendix 003: 4 regions, default Priv-ID 152 = 0x98). TRM SPRUJ52E
 * 3.2.3.1 (the ISC sets Priv-ID, secure and priv of each transaction),
 * 3.2.5 (null error: a transaction addressing no slave is logged),
 * 3.2.4.2.1 (firewall check per transaction, code 3: no Priv-ID slot).
 */
#define HC2_ERR             0x02a83000ULL
#define MAIN_ERR            0x00b00000ULL
#define ERR_HEADER1         0x28
#define ERR_DATA0           0x2c
#define ERR_DATA2           0x34
#define ERR_RAW             0x50
#define ERR_ENABLE_SET      0x58
#define D2_READ             (1u << 12)
#define D2_PRIV             (1u << 9)
#define D2_SECURE           (1u << 8)
#define ISC_SA2UL           0x4589bc00ULL
#define ISC_SA2UL_DEF       (ISC_SA2UL + 4 * 0x20)
#define ISC_CTL             0x00
#define ISC_START_L         0x10
#define ISC_END_L           0x18
#define HOLE                0x800ULL
#define GLB_MCU             0x45b06000ULL
#define FWREG(id, r, w)     (0x45000000ULL + (id) * 0x400ULL + (r) * 0x20 + \
                             (w) * 4)
#define MSRAM_SC            0x41c10000ULL
#define SA2UL_ROUTE         300u

/* sha256 of "abc" with the context at @sc (test_sha256's request) */
static void sha256_abc_req(Req *r, uint64_t sc)
{
    memset(r, 0, sizeof(*r));
    r->swinfo0 = SW0_AM1 | 3;
    r->egress = 32;
    r->psdata[0] = 0x14080000 | 3;
    r->psdata[1] = 0;
    r->npsw = 3;
    r->data = (const uint8_t *)"abc";
    r->len = 3;
    r->sc = sc;
}

static void sha256_sc(uint8_t *sc)
{
    sc_init(sc, 0x65, 3);
    sc[129] = 0x54;
}

/* A request whose context is in a hole: the error comes back to it */
static void hole_req(QTestState *qts)
{
    Req r;

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-hc2-0-err",
                                  "sysbus-irq");
    qtest_writel(qts, HC2_ERR + ERR_ENABLE_SET, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    sha256_abc_req(&r, HOLE);
    req_post(qts, &r, true);
    wait_occ(qts, RXR, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readl(qts, HC2_ERR + ERR_RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, HC2_ERR + ERR_DATA0), ==, HOLE);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + ERR_RAW), ==, 0);
}

/* HW-VERIFY(bus): SA2_UL0's security-context fetch leaves on CTXCACH_EXT_DMA (Route ID 300) through its ISC in CBASS_HC2_0 (0x4589BC00, default Priv-ID 152), whose null-error logger (0x02A83000) captures a decode error of it; TI: the appendix Route ID sheet (008) gives SA2_UL0 CTXCACH_EXT_DMA 300 and the ISC sheet (003) its ISC 0x4589BC00 in CBASS_HC2_0 (Priv-ID 152), TRM SPRUJ52E 3.2.5 does not say which CBASS on the path decodes and nothing says the context fetch is that port's only traffic; check: on the EVM under Linux, send one sha256 request through sa2ul with swinfo1 (the context address) patched to 0x800 in sa_prepare_tx_desc(), then read 0x02A83050 (1 if the model is right), 0x00B00050 (0) and 0x02A83034 (0x012C1000 | PRIV bit 9 | 0x98 expected) */
static void test_isc_hole(void)
{
    QTestState *qts = start_sa2ul(true);

    /* the default region: Priv-ID 0x98, non-secure, privileged */
    g_assert_cmphex(qtest_readl(qts, ISC_SA2UL_DEF), ==, 0x984a);
    hole_req(qts);
    g_assert_cmphex(qtest_readl(qts, HC2_ERR + ERR_DATA2), ==,
                    SA2UL_ROUTE << 16 | D2_READ | D2_PRIV | 0x98);
    qtest_quit(qts);
}

static void test_isc_region(void)
{
    QTestState *qts = start_sa2ul(true);

    /*
     * region 0 over page 0 (the hole's): Priv-ID 0x61, SEC Ah, NOPRIV
     * bit 0, ENABLE Ah; the default region keeps 0x98
     */
    qtest_writel(qts, ISC_SA2UL + ISC_START_L, 0);
    qtest_writel(qts, ISC_SA2UL + ISC_END_L, 0);
    qtest_writel(qts, ISC_SA2UL + ISC_CTL, 0x040a610a);
    g_assert_cmphex(qtest_readl(qts, ISC_SA2UL + ISC_END_L), ==, 0xfff);
    hole_req(qts);
    g_assert_cmphex(qtest_readl(qts, HC2_ERR + ERR_DATA2), ==,
                    SA2UL_ROUTE << 16 | D2_READ | D2_SECURE | 0x61);
    qtest_quit(qts);
}

/* MCU MSRAM's firewall (1050) passing or blocking the fetch by Priv-ID */
static void test_isc_fw(void)
{
    static const uint8_t abc_digest[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[SC_LEN];
    uint64_t blocked;
    Req r;

    sha256_sc(sc);
    sc_write_at(qts, MSRAM_SC, sc);
    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);

    /* the default region gives Priv-ID 0x55: the context is read */
    qtest_writel(qts, ISC_SA2UL_DEF, 0x5500);
    g_assert_cmphex(qtest_readl(qts, ISC_SA2UL_DEF), ==, 0x554a);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    sha256_abc_req(&r, MSRAM_SC);
    req_post(qts, &r, true);
    req_done(qts, 3, 8);
    check_psdata_be(qts, abc_digest, 32);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);

    /* back to the reset Priv-ID 152: blocked, code 3, packet error 1 */
    qtest_writel(qts, ISC_SA2UL_DEF, 0x9800);
    req_post(qts, &r, true);
    wait_occ(qts, RXR, 1);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXR) + FIFO_HEAD + 0x1f8),
                    ==, RXD);
    g_assert_cmphex(qtest_readl(qts, RXD + 4) >> 28, ==, 1);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + ERR_HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + ERR_DATA0), ==,
                    (uint32_t)MSRAM_SC);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + ERR_DATA2), ==,
                    SA2UL_ROUTE << 16 | D2_READ | D2_PRIV | 0x98);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-sa2ul/aes-cbc-enc", test_aes_cbc_enc);
    qtest_add_func("/ti-sa2ul/aes-cbc-dec", test_aes_cbc_dec);
    qtest_add_func("/ti-sa2ul/aes-ecb", test_aes_ecb);
    qtest_add_func("/ti-sa2ul/sha256", test_sha256);
    qtest_add_data_func("/ti-sa2ul/authenc", GUINT_TO_POINTER(0x65),
                        test_authenc);
    qtest_add_data_func("/ti-sa2ul/authenc-ti-layout",
                        GUINT_TO_POINTER(0x6d), test_authenc);
    qtest_add_func("/ti-sa2ul/des3", test_des3);
    qtest_add_func("/ti-sa2ul/psil-threads", test_psil_threads);
    qtest_add_func("/ti-sa2ul/bad-mci", test_bad_mci);
    qtest_add_data_func("/ti-sa2ul/engine-disabled/encss",
                        GUINT_TO_POINTER(0x1), test_engine_disabled);
    qtest_add_data_func("/ti-sa2ul/engine-disabled/authss",
                        GUINT_TO_POINTER(0x2), test_engine_disabled);
    qtest_add_data_func("/ti-sa2ul/engine-disabled/ctxcach",
                        GUINT_TO_POINTER(0x80), test_engine_disabled);
    qtest_add_func("/ti-sa2ul/isc-hole", test_isc_hole);
    qtest_add_func("/ti-sa2ul/isc-region", test_isc_region);
    qtest_add_func("/ti-sa2ul/isc-fw", test_isc_fw);
    return g_test_run();
}
