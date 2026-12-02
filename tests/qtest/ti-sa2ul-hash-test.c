/*
 * QTests for the J784S4 main SA2UL's engines (ti-sa2ul with its data
 * path), on the j784s4-evm machine: the hashes and the teardown that
 * ti-sa2ul-test leaves out (sha1, sha512, authenc(hmac(sha1),cbc(aes)),
 * the PSI-L teardown of both threads)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The set-up is ti-sa2ul-test.c's: requests go the way Linux's
 * drivers/crypto/sa2ul.c sends them, a packet tchan paired with SA2UL's
 * TX thread 0xca40, an rchan paired with its RX thread 0x4a40 (0x4a41
 * from 256 bytes on), the security context in the driver's logical order
 * written byte-reversed per 16-byte group. The egress length is the
 * driver's: the digest size rounded up to 8 (sa2ul.c:1086), so SHA-1's
 * 20 bytes come as 6 psdata words, the last one 0.
 *
 * Expected values: FIPS 180-2 Appendix A.1 and C.1 (SHA-1 and SHA-512 of
 * "abc"); RFC 2202 test case 1 (HMAC-SHA-1, key 20 bytes 0x0b, "Hi
 * There"); NIST SP 800-38A F.2.1/F.2.2 block 1 (AES-128-CBC); FIPS-197
 * Appendix A.1 (w40-w43, the decryption context's key). Computed with
 * Python 3's hashlib/hmac and kept here: SHA-1 and SHA-512 of the bytes
 * 0-255; the HMAC-SHA-1 inner/outer states for RFC 2202 case 1's key (one
 * FIPS 180-4 compression of key ^ 0x36.. and key ^ 0x5c.. from the
 * standard initial value, checked to give RFC 2202's tag); HMAC-SHA-1 of
 * "Hi There" || F.2.1's first ciphertext block.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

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
#define CTL_TDOWN           (1U << 30)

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
static void sc_write(QTestState *qts, const uint8_t *logical)
{
    uint8_t mem[256];

    for (int i = 0; i < 256; i++) {
        mem[i] = logical[(i & ~15) + 15 - (i & 15)];
    }
    qtest_memwrite(qts, SC, mem, sizeof(mem));
}

/* sa_init_sc()'s SCCTL: owner CP_ACE, F/E control, sc_id, priv_id/priv */
static void sc_init(uint8_t *sc, uint8_t fe, uint16_t sc_id)
{
    memset(sc, 0, 256);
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
} Req;

/* The TX descriptor (sa_prepare_tx_desc()) and an RX descriptor. */
static void req_post(QTestState *qts, const Req *r, bool rx_desc)
{
    uint8_t z[0x100] = { 0 };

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
    qtest_writel(qts, TXD + 0x38, (uint32_t)SC);
    qtest_writel(qts, TXD + 0x3c, (uint32_t)(SC >> 32) |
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


/* One basic hash request (sa_sha_run()): cmdl 0x1408LLLL, 0 */
static void hash_req(QTestState *qts, uint16_t sc_id, unsigned digest,
                     const uint8_t *data, uint32_t len,
                     const uint8_t *expect)
{
    unsigned egress = ROUND_UP(digest, 8);
    uint8_t out[256];
    Req r = { 0 };

    g_assert(len <= sizeof(out));
    r.swinfo0 = SW0_AM1 | sc_id;
    r.egress = egress;
    r.psdata[0] = 0x14080000 | len;
    r.psdata[1] = 0;
    r.npsw = 3;
    r.data = data;
    r.len = len;
    req_post(qts, &r, true);
    req_done(qts, len, egress / 4);
    check_psdata_be(qts, expect, digest);
    /* the egress length past the digest reads 0 */
    for (unsigned i = digest / 4; i < egress / 4; i++) {
        g_assert_cmphex(qtest_readl(qts, RXD + 0x40 + 4 * i), ==, 0);
    }
    qtest_memread(qts, RXBUF, out, len);
    g_assert_cmpint(memcmp(out, data, len), ==, 0);   /* passed through */
}

/*
 * A basic hash of "abc" on 0x4a40 and of the bytes 0-255 on 0x4a41:
 * @ctrl is the auth control byte (upload | basic | algorithm code).
 */
static void hash_case(uint8_t ctrl, unsigned digest,
                      const uint8_t *abc_digest, const uint8_t *d256_digest)
{
    QTestState *qts = start_sa2ul(true);
    uint8_t sc[256], data[256];

    sc_init(sc, 0x65, 3);               /* auth (+ empty enc) */
    sc[129] = ctrl;
    sc_write(qts, sc);
    hash_req(qts, 3, digest, (const uint8_t *)"abc", 3, abc_digest);

    for (int i = 0; i < 256; i++) {
        data[i] = i;
    }
    g_assert_true(psil(qts, PSIL_UNPAIR, SA_RX1, 0x9000 + RCHAN));
    g_assert_true(psil(qts, PSIL_PAIR, SA_RX2, 0x9000 + RCHAN));
    hash_req(qts, 3, digest, data, 256, d256_digest);
    qtest_quit(qts);
}

/* sha1: auth control 0x52 (upload | basic | SHA-1), FIPS 180-2 A.1 */
static void test_sha1(void)
{
    static const uint8_t abc_digest[20] = {
        0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a,
        0xba, 0x3e, 0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c,
        0x9c, 0xd0, 0xd8, 0x9d,
    };
    /* hashlib.sha1(bytes(range(256))) */
    static const uint8_t d256_digest[20] = {
        0x49, 0x16, 0xd6, 0xbd, 0xb7, 0xf7, 0x8e, 0x68,
        0x03, 0x69, 0x8c, 0xab, 0x32, 0xd1, 0x58, 0x6e,
        0xa4, 0x57, 0xdf, 0xc8,
    };

    hash_case(0x52, 20, abc_digest, d256_digest);
}

/* sha512: auth control 0x56 (upload | basic | SHA-512), FIPS 180-2 C.1 */
static void test_sha512(void)
{
    static const uint8_t abc_digest[64] = {
        0xdd, 0xaf, 0x35, 0xa1, 0x93, 0x61, 0x7a, 0xba,
        0xcc, 0x41, 0x73, 0x49, 0xae, 0x20, 0x41, 0x31,
        0x12, 0xe6, 0xfa, 0x4e, 0x89, 0xa9, 0x7e, 0xa2,
        0x0a, 0x9e, 0xee, 0xe6, 0x4b, 0x55, 0xd3, 0x9a,
        0x21, 0x92, 0x99, 0x2a, 0x27, 0x4f, 0xc1, 0xa8,
        0x36, 0xba, 0x3c, 0x23, 0xa3, 0xfe, 0xeb, 0xbd,
        0x45, 0x4d, 0x44, 0x23, 0x64, 0x3c, 0xe8, 0x0e,
        0x2a, 0x9a, 0xc9, 0x4f, 0xa5, 0x4c, 0xa4, 0x9f,
    };
    /* hashlib.sha512(bytes(range(256))) */
    static const uint8_t d256_digest[64] = {
        0x1e, 0x7b, 0x80, 0xbc, 0x8e, 0xdc, 0x55, 0x2c,
        0x8f, 0xee, 0xb2, 0x78, 0x0e, 0x11, 0x14, 0x77,
        0xe5, 0xbc, 0x70, 0x46, 0x5f, 0xac, 0x1a, 0x77,
        0xb2, 0x9b, 0x35, 0x98, 0x0c, 0x3f, 0x0c, 0xe4,
        0xa0, 0x36, 0xa6, 0xc9, 0x46, 0x20, 0x36, 0x82,
        0x4b, 0xd5, 0x68, 0x01, 0xe6, 0x2a, 0xf7, 0xe9,
        0xfe, 0xba, 0x5c, 0x22, 0xed, 0x8a, 0x5a, 0xf8,
        0x77, 0xbf, 0x7d, 0xe1, 0x17, 0xdc, 0xac, 0x6d,
    };

    hash_case(0x56, 64, abc_digest, d256_digest);
}

/* NIST SP 800-38A F.2.1, block 1 */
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
static const uint8_t aes_pt[16] = {
    0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
    0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a,
};
static const uint8_t aes_ct[16] = {
    0x76, 0x49, 0xab, 0xac, 0x81, 0x19, 0xb2, 0x46,
    0xce, 0xe9, 0x8e, 0x9b, 0x12, 0xe9, 0x19, 0x7d,
};

/* mci_cbc_enc_array[0], mci_cbc_dec_array[0] without the IV (sa2ul.c) */
static const uint8_t mci_cbc_enc128_no_iv[10] = {
    0x21, 0x00, 0x00, 0x18, 0x88, 0x0a, 0xaa, 0x4b, 0x7e, 0x00,
};
static const uint8_t mci_cbc_dec128_no_iv[10] = {
    0x31, 0x00, 0x00, 0x80, 0x8a, 0xca, 0x98, 0xf4, 0x40, 0xc0,
};

/* RFC 2202 case 1 key's HMAC-SHA-1 states, big-endian words */
static const uint32_t hmac_ipad[5] = {
    0x064c662a, 0xcc6ed1b0, 0x6cfa9ab0, 0x042f137f, 0xcea570eb,
};
static const uint32_t hmac_opad[5] = {
    0xd62acccc, 0x7e6a98b3, 0xdf015b02, 0xd885c3e0, 0x9bd184cb,
};

static void authenc_sc(QTestState *qts, bool enc, uint16_t sc_id)
{
    uint8_t sc[256];

    sc_init(sc, 0x65, sc_id);
    memcpy(&sc[65], enc ? mci_cbc_enc128_no_iv : mci_cbc_dec128_no_iv, 10);
    memcpy(&sc[96], enc ? aes_key : aes_key_tail, 16);
    sc[129] = 0x42;                     /* upload | HMAC-SHA-1 */
    for (int i = 0; i < 5; i++) {
        stl_be_p(&sc[160 + 4 * i], hmac_ipad[i]);
        stl_be_p(&sc[192 + 4 * i], hmac_opad[i]);
    }
    sc_write(qts, sc);
}

/* The 20-byte tag in psdata words 0-4, word 5 (egress 24) reads 0. */
static void authenc_done(QTestState *qts, uint32_t len, const uint8_t *tag)
{
    req_done(qts, len, 6);
    check_psdata_be(qts, tag, 20);
    g_assert_cmphex(qtest_readl(qts, RXD + 0x40 + 20), ==, 0);
}

/*
 * authenc(hmac(sha1),cbc(aes)), assoclen 8 ("Hi There"): encrypt (EM1
 * then AM1) of F.2.1's first block, decrypt (AM1 then EM1) back; and with
 * no ciphertext the tag is RFC 2202 case 1's.
 */
static void test_authenc_sha1(void)
{
    static const uint8_t tag_ct[20] = {   /* HMAC over "Hi There" || ct */
        0x4d, 0xa0, 0xe8, 0x31, 0xaf, 0xe8, 0x63, 0x50,
        0x2a, 0x19, 0x5f, 0x05, 0xd7, 0xb1, 0xaf, 0x2a,
        0x9b, 0xcc, 0xcc, 0xf2,
    };
    static const uint8_t tag_rfc2202[20] = {
        0xb6, 0x17, 0x31, 0x86, 0x55, 0x05, 0x72, 0x64,
        0xe2, 0x8b, 0xc0, 0xb6, 0xfb, 0x37, 0x8c, 0x8e,
        0xf1, 0x46, 0xbe, 0x00,
    };
    QTestState *qts = start_sa2ul(true);
    uint8_t in[24], out[24];
    Req r = { 0 };

    /* encrypt: cmdl 0x0418EEEE, (a << 24) | 0x00620000, IV, 0x1408AAAA */
    authenc_sc(qts, true, 4);
    memcpy(in, "Hi There", 8);
    memcpy(&in[8], aes_pt, 16);
    r.swinfo0 = SW0_EM1 | 4;
    r.egress = 24;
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
    authenc_done(qts, 24, tag_ct);
    qtest_memread(qts, RXBUF, out, 24);
    g_assert_cmpint(memcmp(out, "Hi There", 8), ==, 0);
    g_assert_cmpint(memcmp(&out[8], aes_ct, 16), ==, 0);

    /* decrypt: cmdl 0x0208AAAA, 0, 0x1418EEEE, (a << 24) | 0x00620000, IV */
    authenc_sc(qts, false, 5);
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
    authenc_done(qts, 24, tag_ct);
    qtest_memread(qts, RXBUF, out, 24);
    g_assert_cmpint(memcmp(out, "Hi There", 8), ==, 0);
    g_assert_cmpint(memcmp(&out[8], aes_pt, 16), ==, 0);

    /* encrypt with cryptlen 0: the tag is HMAC-SHA-1 of "Hi There" */
    authenc_sc(qts, true, 4);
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
    authenc_done(qts, 8, tag_rfc2202);
    qtest_quit(qts);
}

/*
 * Teardown as Linux's udma_stop() asks for it. RX (DEV_TO_MEM): the
 * rchan's PEER_RT_EN = ENABLE | TEARDOWN goes to SA2UL's RX thread, which
 * answers at once with a teardown packet: the rchan's EN and the peer's
 * enable clear, RX_TEARDOWN is set (the harness's rchan has no completion
 * queue, so no message). TX (MEM_TO_DEV): TCHANRT_CTL = EN | TEARDOWN sends
 * the teardown packet to SA2UL's TX thread, which takes it (also with its
 * CPPI ports off, where a request would wait): the tchan's EN clears,
 * TX_TEARDOWN stays, the teardown-complete message (channel 13:4, marker
 * 1) comes on the completion ring, and SA2UL answers nothing.
 */
static void teardown_case(bool enable)
{
    QTestState *qts = start_sa2ul(enable);

    g_assert_cmphex(qtest_readl(qts, RCHANRT(RCHAN) + RT_CTL) &
                    (CTL_EN | CTL_TDOWN), ==, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(RCHAN) + RT_PEER_RT_EN) &
                    (CTL_EN | CTL_TDOWN), ==, CTL_EN);
    qtest_writel(qts, RCHANRT(RCHAN) + RT_PEER_RT_EN, CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(RCHAN) + RT_CTL) &
                    (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, RCHANRT(RCHAN) + RT_PEER_RT_EN) &
                    (CTL_EN | CTL_TDOWN), ==, 0);

    g_assert_cmphex(qtest_readl(qts, TCHANRT(TCHAN) + RT_CTL) &
                    (CTL_EN | CTL_TDOWN), ==, CTL_EN);
    qtest_writel(qts, TCHANRT(TCHAN) + RT_CTL, CTL_EN | CTL_TDOWN);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(TCHAN) + RT_CTL) &
                    (CTL_EN | CTL_TDOWN), ==, CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, TCHANRT(TCHAN) + RT_PEER_RT_EN) &
                    (CTL_EN | CTL_TDOWN), ==, 0);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    (TCHAN << 4) | 1);
    /* a teardown packet is no request: nothing on the RX ring */
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXR) + RING_OCC) & 0x1fffff,
                     ==, 0);
    qtest_quit(qts);
}

static void test_teardown(void)
{
    teardown_case(true);
}

static void test_teardown_ports_off(void)
{
    teardown_case(false);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/ti-sa2ul-hash/sha1", test_sha1);
    qtest_add_func("/ti-sa2ul-hash/sha512", test_sha512);
    qtest_add_func("/ti-sa2ul-hash/authenc-sha1", test_authenc_sha1);
    qtest_add_func("/ti-sa2ul-hash/teardown", test_teardown);
    qtest_add_func("/ti-sa2ul-hash/teardown-ports-off",
                   test_teardown_ports_off);
    return g_test_run();
}
