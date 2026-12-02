/*
 * QTest for the J784S4 eFuses: the DMSC's OTP services (extended OTP
 * READ_OTP_MMR / WRITE_OTP_ROW / LOCK_OTP_ROW / SOFT_LOCK_OTP_WRITE_GLOBAL
 * / GET_OTP_ROW_LOCK_STATUS, READ/WRITE_SWREV, READ_KEYCNT_KEYREV /
 * WRITE_KEYREV), the security board configuration that gates them (raw on
 * GP and HS-FS, signed and encrypted on HS-SE), the derived KEK, the SoC
 * UID, and the CTRL_MMR registers loaded from eFuses, a warm reset's
 * effect included.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Message layouts: TISCI 12.02.03 security/extended_otp and
 * otp_revision, OP-TEE 4.7.0 plat-k3 ti_sci_protocol.h; behaviour as
 * hw/misc/ti-dmsc-otp.c's header and hw/arm/ti-j784s4.c's eFuse comment;
 * the registers as docs/j784s4/blocks/dmsc-security/registers.md (sheet 76, TRM SPRUJ52E Table 1-2).
 * The implementer's tests.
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
#define TISCI_SEC_RX        1
#define TISCI_SEC_TX        3
#define HOST_A72_0          10
#define FLAG_ACK            0x2

#define MSG_READ_OTP_MMR    0x9022
#define MSG_WRITE_OTP_ROW   0x9023
#define MSG_LOCK_OTP_ROW    0x9024
#define MSG_SOFT_LOCK       0x9025
#define MSG_LOCK_STATUS     0x9026
#define MSG_WRITE_SWREV     0x9032
#define MSG_READ_SWREV      0x9033
#define MSG_READ_KEYREV     0x9034
#define MSG_WRITE_KEYREV    0x9035

#define MSG_BCFG_SEC         0x000d
#define MSG_SET_DKEK         0x9003
#define MSG_RELEASE_DKEK     0x9004
#define MSG_GET_SOC_UID      0x9021
#define MSG_GET_DKEK         0x9029

#define BLOB_ADDR           0x41c00000ULL   /* MCU OCMC SRAM */
#define SMEK_HEX "000102030405060708090a0b0c0d0e0f" \
                 "101112131415161718191a1b1c1d1e1f"
#define BMEK_HEX "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf" \
                 "b0b1b2b3b4b5b6b7b8b9babbbcbdbebf"

typedef struct Reply {
    bool ack;
    uint8_t b[32];
} Reply;

/* false: the secure host A72_0 (10, threads 3/1, behind the 4-byte secure
 * header); true: the non-secure host A72_2 (12, threads 13/11) */
static bool nonsecure;

/* Send @type with payload @p (@n bytes) and return the reply payload */
static Reply tisci(QTestState *qts, uint16_t type, const void *p, size_t n)
{
    bool sec = !nonsecure;
    unsigned tx = sec ? TISCI_SEC_TX : TISCI_TX;
    unsigned rx = sec ? TISCI_SEC_RX : TISCI_RX;
    unsigned o = sec ? 4 : 0;
    uint32_t w0 = (0x42u << 24) | ((sec ? HOST_A72_0 : HOST_A72_2) << 16) |
                  type;
    uint8_t buf[48] = { 0 };
    Reply r = { 0 };

    g_assert(n <= sizeof(buf) - o);
    if (n) {
        memcpy(buf, p, n);
    }
    if (qtest_readl(qts, SP_RT(rx)) & 0xff) {
        qtest_readl(qts, SP_TARGET(rx) + 0x3c);
    }
    if (sec) {
        qtest_writel(qts, SP_TARGET(tx) + 0x04, 0);
    }
    qtest_writel(qts, SP_TARGET(tx) + 0x04 + o, w0);
    qtest_writel(qts, SP_TARGET(tx) + 0x08 + o, 0x00000002);
    for (int i = 0; i < 12 - (int)o / 4; i++) {
        uint32_t w;

        memcpy(&w, buf + 4 * i, 4);
        qtest_writel(qts, SP_TARGET(tx) + 0x0c + o + 4 * i, le32_to_cpu(w));
    }
    qtest_writel(qts, SP_TARGET(tx) + 0x3c, 0);
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(rx)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(rx)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(rx) + 0x04 + o), ==, w0);
    r.ack = qtest_readl(qts, SP_TARGET(rx) + 0x08 + o) & FLAG_ACK;
    for (int i = 0; i < 8; i++) {
        uint32_t w = cpu_to_le32(qtest_readl(qts, SP_TARGET(rx) + 0xc + o +
                                             4 * i));
        memcpy(r.b + 4 * i, &w, 4);
    }
    qtest_readl(qts, SP_TARGET(rx) + 0x3c);
    return r;
}

static uint32_t u32_at(const Reply *r, int off)
{
    uint32_t v;

    memcpy(&v, r->b + off, 4);
    return le32_to_cpu(v);
}

static Reply read_mmr(QTestState *qts, uint8_t idx)
{
    return tisci(qts, MSG_READ_OTP_MMR, &idx, 1);
}

static Reply write_row(QTestState *qts, uint8_t row, uint32_t val,
                       uint32_t mask)
{
    uint8_t p[9] = { row };
    uint32_t v = cpu_to_le32(val), m = cpu_to_le32(mask);

    memcpy(p + 1, &v, 4);
    memcpy(p + 5, &m, 4);
    return tisci(qts, MSG_WRITE_OTP_ROW, p, sizeof(p));
}

static Reply lock_row(QTestState *qts, uint8_t row, uint8_t w, uint8_t r)
{
    uint8_t p[4] = { row, w, r, 0xa5 };

    return tisci(qts, MSG_LOCK_OTP_ROW, p, sizeof(p));
}

/*
 * The generated vectors: <build>/tests/data/ti-k3-cert, made at build time
 * with fresh keys by tests/data/ti-k3-cert/mk-secbcfg.py
 */
static char *vector_path(const char *name)
{
    return g_test_build_filename(G_TEST_BUILT, "..", "data", "ti-k3-cert",
                                 name, NULL);
}

static uint8_t *vector(const char *name, gsize *len)
{
    g_autofree char *path = vector_path(name);
    gchar *data = NULL;

    g_assert_true(g_file_get_contents(path, &data, len, NULL));
    return (uint8_t *)data;
}

static char *vector_hex(const char *name)
{
    gsize len;
    char *s = (char *)vector(name, &len);

    return g_strstrip(s);
}

/* BOARD_CONFIG_SECURITY with @blob (@len bytes) put into MCU SRAM */
static bool send_bcfg(QTestState *qts, const uint8_t *blob, gsize len)
{
    uint8_t p[11] = { 0 };

    qtest_memwrite(qts, BLOB_ADDR, blob, len);
    stl_le_p(p, BLOB_ADDR);
    stw_le_p(p + 8, len);
    return tisci(qts, MSG_BCFG_SEC, p, sizeof(p)).ack;
}

/* TI's layout with every MMR open to all hosts and write_host 10 */
static bool send_raw_bcfg(QTestState *qts)
{
    gsize len;
    g_autofree uint8_t *raw = vector("secbcfg-raw.bin", &len);

    return send_bcfg(qts, raw, len);
}

static Reply get_dkek(QTestState *qts, const char *label, const char *ctx)
{
    uint8_t p[44] = { 0, strlen(label), strlen(ctx) };

    memcpy(p + 3, label, strlen(label));
    memcpy(p + 3 + strlen(label), ctx, strlen(ctx));
    return tisci(qts, MSG_GET_DKEK, p, sizeof(p));
}

/*
 * GP: the extended OTP and the revision messages NAK (TISCI availability
 * "No" on GP for both tables), with the security board configuration in
 * too; the DKEK messages "return unconditional success" (GET: zeros), on
 * the secure queue only; the SoC UID is the SHA-256 of the DIE_ID
 * stand-in, for a non-secure host too, or what soc-uid= gives.
 */
static void test_gp(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint8_t sw[5] = { 2, 3, 0, 0, 0 };
    uint32_t kr[3] = { cpu_to_le32(1), 0, 0 };
    uint8_t id = 2, zero[32] = { 0 }, uid[32], inst = 0;
    uint8_t dk[44] = { 0, 1, 1, 'L', 'C' };
    g_autoptr(GChecksum) sum = g_checksum_new(G_CHECKSUM_SHA256);
    gsize n = sizeof(uid);
    Reply r;

    g_assert_true(send_raw_bcfg(qts));
    g_assert_false(read_mmr(qts, 0).ack);
    g_assert_false(write_row(qts, 1, 1, 1).ack);
    g_assert_false(lock_row(qts, 1, 0x5a, 0xa5).ack);
    g_assert_false(tisci(qts, MSG_SOFT_LOCK, NULL, 0).ack);
    g_assert_false(tisci(qts, MSG_LOCK_STATUS, &id, 1).ack);
    g_assert_false(tisci(qts, MSG_READ_SWREV, &id, 1).ack);
    g_assert_false(tisci(qts, MSG_READ_KEYREV, NULL, 0).ack);
    g_assert_false(tisci(qts, MSG_WRITE_SWREV, sw, sizeof(sw)).ack);
    g_assert_false(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);

    g_assert_true(tisci(qts, MSG_SET_DKEK, dk, sizeof(dk)).ack);
    r = get_dkek(qts, "L", "C");
    g_assert_true(r.ack);
    g_assert_cmpmem(r.b, 32, zero, 32);
    g_assert_true(tisci(qts, MSG_RELEASE_DKEK, &inst, 1).ack);
    nonsecure = true;
    g_assert_false(get_dkek(qts, "L", "C").ack);
    g_assert_false(tisci(qts, MSG_SET_DKEK, dk, sizeof(dk)).ack);
    r = tisci(qts, MSG_GET_SOC_UID, NULL, 0);
    nonsecure = false;
    g_assert_true(r.ack);
    g_checksum_update(sum, (const guchar *)"QEMU-J784S4-EVM0", 16);
    g_checksum_get_digest(sum, uid, &n);
    g_assert_cmpmem(r.b, 32, uid, 32);
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,soc-uid="
                     "c89491b8edad0fb3a5f201ec4caff17b"
                     "cde0ed5ac845b17da14e0749da22d4cb");
    r = tisci(qts, MSG_GET_SOC_UID, NULL, 0);
    g_assert_true(r.ack);
    g_assert_cmphex(r.b[0], ==, 0xc8);
    g_assert_cmphex(r.b[31], ==, 0xcb);
    qtest_quit(qts);
}

/*
 * HS-FS: nothing before the security board configuration; the fused MMRs,
 * programming (in the MMRs after the next power-on reset), the row layout
 * and the locks; write_host and the secure queue
 */
static void test_ext_otp(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-fs,"
                                 "ext-otp=0000000400000000deadbeef");
    uint8_t row = 3, id = 2;
    Reply r;

    g_assert_false(read_mmr(qts, 0).ack);
    g_assert_false(tisci(qts, MSG_LOCK_STATUS, &row, 1).ack);
    g_assert_true(send_raw_bcfg(qts));
    /* the revision messages are HS-SE only ("No" on HS-FS) */
    g_assert_false(tisci(qts, MSG_READ_SWREV, &id, 1).ack);
    g_assert_false(tisci(qts, MSG_READ_KEYREV, NULL, 0).ack);
    /* secure queue only */
    nonsecure = true;
    g_assert_false(read_mmr(qts, 0).ack);
    g_assert_false(write_row(qts, 1, 1, 1).ack);
    nonsecure = false;

    r = read_mmr(qts, 0);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x00000004);
    r = read_mmr(qts, 2);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0xdeadbeef);
    g_assert_false(read_mmr(qts, 32).ack);

    /* MMR 0 bit 2 is row 0 bit 4 (bits 0-1 of row 0 reserved) */
    r = write_row(qts, 0, 0x3, 0x3);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x10);
    /* row 1 bit 0 is stream bit 23; only the masked bits are written */
    r = write_row(qts, 1, 0x3, 0x1);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x1);
    /* the MMRs are the power-on copy */
    r = read_mmr(qts, 0);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x00000004);
    /* fuses only set: writing 0 leaves the bit */
    r = write_row(qts, 1, 0x0, 0x1ffffff);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x1);
    /* the last row, 41, has one bit (stream bit 1023: MMR 31 bit 31) */
    r = write_row(qts, 41, 0x1ffffff, 0xffffffff);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x1);
    g_assert_false(write_row(qts, 42, 1, 1).ack);

    /* locks: invalid values NAK, a write lock refuses writes */
    g_assert_false(lock_row(qts, 3, 0x01, 0xa5).ack);
    g_assert_false(lock_row(qts, 42, 0x5a, 0xa5).ack);
    r = tisci(qts, MSG_LOCK_STATUS, &row, 1);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0xa5a5a5a5);
    g_assert_true(lock_row(qts, 3, 0x5a, 0xa5).ack);
    g_assert_false(write_row(qts, 3, 1, 1).ack);
    r = tisci(qts, MSG_LOCK_STATUS, &row, 1);
    g_assert_cmphex(r.b[1], ==, 0x5a);
    g_assert_cmphex(r.b[2], ==, 0xa5);
    /* a read lock on row 3 (stream bits 73-97) hides MMRs 2 and 3 */
    g_assert_true(lock_row(qts, 3, 0xa5, 0x5a).ack);
    g_assert_false(read_mmr(qts, 2).ack);
    g_assert_false(read_mmr(qts, 3).ack);
    g_assert_true(read_mmr(qts, 1).ack);

    /* the global soft lock holds until reset; the permanent locks stay */
    g_assert_true(write_row(qts, 5, 1, 1).ack);
    g_assert_true(tisci(qts, MSG_SOFT_LOCK, NULL, 0).ack);
    g_assert_false(write_row(qts, 5, 2, 2).ack);
    r = tisci(qts, MSG_LOCK_STATUS, &row, 1);
    g_assert_cmphex(r.b[0], ==, 0x5a);
    qtest_system_reset(qts);
    /* the board configuration is gone with the reset */
    g_assert_false(write_row(qts, 5, 2, 2).ack);
    g_assert_true(send_raw_bcfg(qts));
    g_assert_true(write_row(qts, 5, 2, 2).ack);
    g_assert_false(write_row(qts, 3, 1, 1).ack);
    /* the power-on reset loaded the programmed rows into the MMRs */
    r = read_mmr(qts, 0);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x00800004);
    r = read_mmr(qts, 31);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x80000000);
    qtest_quit(qts);
}

/* HS-FS: the derived KEK and dkek_config */
static void test_dkek(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-fs");
    uint8_t dk[44] = { 0, 1, 1, 'L', 'C' }, zero[32] = { 0 }, inst = 0;
    Reply a, b;

    g_assert_false(get_dkek(qts, "L", "C").ack);
    g_assert_true(send_raw_bcfg(qts));
    a = get_dkek(qts, "L", "C");
    g_assert_true(a.ack);
    g_assert_true(memcmp(a.b, zero, 32) != 0);
    b = get_dkek(qts, "L", "C");
    g_assert_cmpmem(a.b, 32, b.b, 32);
    b = get_dkek(qts, "L", "D");
    g_assert_true(memcmp(a.b, b.b, 32) != 0);
    b = get_dkek(qts, "LC", "");
    g_assert_true(b.ack && memcmp(a.b, b.b, 32) != 0);
    /* instance 0 only; SET and RELEASE by the same host */
    dk[0] = 1;
    g_assert_false(tisci(qts, MSG_SET_DKEK, dk, sizeof(dk)).ack);
    dk[0] = 0;
    g_assert_true(tisci(qts, MSG_SET_DKEK, dk, sizeof(dk)).ack);
    g_assert_true(tisci(qts, MSG_RELEASE_DKEK, &inst, 1).ack);
    /* label and context together at most 41 bytes */
    dk[1] = 40;
    dk[2] = 2;
    g_assert_false(tisci(qts, MSG_GET_DKEK, dk, sizeof(dk)).ack);
    qtest_quit(qts);

    /* another KEK, another key */
    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-fs,kek=" SMEK_HEX);
    g_assert_true(send_raw_bcfg(qts));
    b = get_dkek(qts, "L", "C");
    g_assert_true(b.ack && memcmp(a.b, b.b, 32) != 0);
    qtest_quit(qts);
}

/*
 * HS-SE: the security board configuration must be signed by the fused key
 * and encrypted with the fused MEK; then the key count and revision and
 * the software revisions
 */
static void test_revisions(void)
{
    g_autofree char *smpkh = vector_hex("secbcfg-smpkh.hex");
    g_autofree char *bmpkh = vector_hex("secbcfg-bmpkh.hex");
    gsize len, plen, rlen, blen, dlen;
    g_autofree uint8_t *good = vector("secbcfg-hsse.bin", &len);
    g_autofree uint8_t *plain = vector("secbcfg-hsse-plain.bin", &plen);
    g_autofree uint8_t *raw = vector("secbcfg-raw.bin", &rlen);
    g_autofree uint8_t *bm = vector("secbcfg-hsse-bmpk.bin", &blen);
    g_autofree uint8_t *dual = vector("keyrev-dual.bin", &dlen);
    QTestState *qts;
    uint8_t sw[5] = { 2, 3, 0, 0, 0 };
    uint8_t kr[12] = { 2 };
    uint8_t id;
    Reply r;

    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-se,smpkh=%s,"
                      "smek=" SMEK_HEX, smpkh);
    /* nothing before the board configuration */
    g_assert_false(tisci(qts, MSG_READ_KEYREV, NULL, 0).ack);
    /* raw, signed but not encrypted, tampered: refused */
    g_assert_false(send_bcfg(qts, raw, rlen));
    g_assert_false(send_bcfg(qts, plain, plen));
    good[len - 40] ^= 1;
    g_assert_false(send_bcfg(qts, good, len));
    good[len - 40] ^= 1;
    good[40] ^= 1;
    g_assert_false(send_bcfg(qts, good, len));
    good[40] ^= 1;
    g_assert_false(tisci(qts, MSG_READ_KEYREV, NULL, 0).ack);
    g_assert_true(send_bcfg(qts, good, len));

    r = tisci(qts, MSG_READ_KEYREV, NULL, 0);
    g_assert_true(r.ack);
    g_assert_cmpuint(u32_at(&r, 0), ==, 1);
    g_assert_cmpuint(u32_at(&r, 4), ==, 1);
    /* one key set: no key revision 2 */
    stl_le_p(kr + 4, BLOB_ADDR);
    qtest_memwrite(qts, BLOB_ADDR, dual, dlen);
    g_assert_false(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);
    /* the extended OTP works on HS-SE too */
    g_assert_true(read_mmr(qts, 0).ack);
    r = write_row(qts, 2, 1, 1);
    g_assert_true(r.ack);

    id = 0;
    g_assert_false(tisci(qts, MSG_READ_SWREV, &id, 1).ack);
    id = 2;
    r = tisci(qts, MSG_READ_SWREV, &id, 1);
    g_assert_true(r.ack);
    g_assert_cmpuint(u32_at(&r, 0), ==, 1);     /* the factory value */
    g_assert_true(tisci(qts, MSG_WRITE_SWREV, sw, sizeof(sw)).ack);
    r = tisci(qts, MSG_READ_SWREV, &id, 1);
    g_assert_cmpuint(u32_at(&r, 0), ==, 3);
    sw[1] = 2;
    g_assert_false(tisci(qts, MSG_WRITE_SWREV, sw, sizeof(sw)).ack);
    sw[0] = 3;
    g_assert_false(tisci(qts, MSG_WRITE_SWREV, sw, sizeof(sw)).ack);
    /* the raised revision refuses the certificate's swrev 1 after a reset */
    qtest_system_reset(qts);
    g_assert_false(send_bcfg(qts, good, len));
    qtest_quit(qts);

    /* a wrong MEK: the random string does not come out */
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-se,smpkh=%s,"
                      "smek=" BMEK_HEX, smpkh);
    g_assert_false(send_bcfg(qts, good, len));
    qtest_quit(qts);
    /* another key in the fuses */
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-se,smpkh=%s,"
                      "smek=" SMEK_HEX, bmpkh);
    g_assert_false(send_bcfg(qts, good, len));
    qtest_quit(qts);

    /* two key sets: key revision 1 -> 2 with the dual signed certificate,
     * then the backup key and its MEK are the active ones */
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,device-type=hs-se,smpkh=%s,"
                      "bmpkh=%s,smek=" SMEK_HEX ",bmek=" BMEK_HEX, smpkh,
                      bmpkh);
    g_assert_false(send_bcfg(qts, bm, blen));
    g_assert_true(send_bcfg(qts, good, len));
    r = tisci(qts, MSG_READ_KEYREV, NULL, 0);
    g_assert_cmpuint(u32_at(&r, 0), ==, 2);
    g_assert_cmpuint(u32_at(&r, 4), ==, 1);
    /* the primary certificate alone, a broken pair, then the pair */
    qtest_memwrite(qts, BLOB_ADDR, good, len);
    g_assert_false(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);
    dual[dlen - 600] ^= 1;
    qtest_memwrite(qts, BLOB_ADDR, dual, dlen);
    g_assert_false(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);
    dual[dlen - 600] ^= 1;
    qtest_memwrite(qts, BLOB_ADDR, dual, dlen);
    kr[0] = 3;
    g_assert_false(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);
    kr[0] = 2;
    g_assert_true(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);
    r = tisci(qts, MSG_READ_KEYREV, NULL, 0);
    g_assert_cmpuint(u32_at(&r, 4), ==, 2);
    g_assert_false(tisci(qts, MSG_WRITE_KEYREV, kr, sizeof(kr)).ack);
    qtest_system_reset(qts);
    g_assert_false(send_bcfg(qts, good, len));
    g_assert_true(send_bcfg(qts, bm, blen));
    qtest_quit(qts);
}

/*
 * A warm reset (MCU_WARM_RST_CTRL SW_WARMRST) against a power-on reset:
 * DEVSTAT keeps what software wrote, MAC_ID0 returns to the fuses and
 * takes one write again, the extended OTP MMRs keep their power-on copy.
 */
static void warm_reset(QTestState *qts)
{
    qtest_writel(qts, 0x4301817c, 0x60000);
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, 0x43018178) & 1) {     /* RESET_SRC_STAT */
            return;
        }
        g_usleep(10 * 1000);
    }
    g_assert_not_reached();
}

static void test_warm_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,device-type=hs-fs,"
                                 "ctrlmmr-lock=off,"
                                 "efuse=MCU.MAC_ID0=0x11223344");
    uint32_t wk = qtest_readl(qts, 0x43000030);
    uint32_t mn = qtest_readl(qts, 0x00100030);
    Reply r;

    qtest_writel(qts, 0x43000030, wk ^ 0x00010101);
    qtest_writel(qts, 0x00100030, mn ^ 0x11);
    qtest_writel(qts, 0x40f00200, 0x01020304);
    g_assert_true(send_raw_bcfg(qts));
    g_assert_true(write_row(qts, 1, 1, 1).ack);
    warm_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x43000030), ==, wk ^ 0x00010101);
    g_assert_cmphex(qtest_readl(qts, 0x00100030), ==, mn ^ 0x11);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x11223344);
    qtest_writel(qts, 0x40f00200, 0x0a0b0c0d);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x0a0b0c0d);
    /* the firmware restarted: the board configuration again */
    g_assert_false(read_mmr(qts, 0).ack);
    g_assert_true(send_raw_bcfg(qts));
    r = read_mmr(qts, 0);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x43000030), ==, wk);
    g_assert_cmphex(qtest_readl(qts, 0x00100030), ==, mn);
    g_assert_true(send_raw_bcfg(qts));
    r = read_mmr(qts, 0);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x00800000);
    qtest_quit(qts);
}

/* A DER element: tag, definite length, content. */
static void der(GByteArray *out, uint8_t tag, const uint8_t *data, size_t len)
{
    uint8_t hdr[4] = { tag, 0x82, len >> 8, len };

    g_byte_array_append(out, hdr, sizeof(hdr));
    g_byte_array_append(out, data, len);
}

static void der_int(GByteArray *out, uint32_t v)
{
    uint8_t b[5] = { 0, v >> 24, v >> 16, v >> 8, v };

    der(out, 0x02, b, 5);
}

/*
 * The ROM hands the firmware tiboot3's security board configuration: a
 * synthetic GP tiboot3 (ext_boot_info with an R5 SPL and the TIFS data
 * component 0x12, the combined board configuration with one type 0xD
 * element) whose processor access list gives R5FSS1 core 0 (processor 8)
 * to host 4 only. Host 10's PROC_REQUEST (0xC000) is then refused with no
 * message sent, a board configuration message has no effect any more, and
 * a machine without tiboot3= has no such list.
 */
static void test_rom_bcfg(void)
{
    static const uint8_t oid[] = {
        0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x09
    };
    static const uint8_t sbl[16] = { 0xfe, 0xff, 0xff, 0xea };
    g_autoptr(GByteArray) c1 = g_byte_array_new();
    g_autoptr(GByteArray) c2 = g_byte_array_new();
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) infoseq = g_byte_array_new();
    g_autoptr(GByteArray) ext = g_byte_array_new();
    g_autoptr(GByteArray) img = g_byte_array_new();
    gsize rlen;
    g_autofree uint8_t *raw = vector("secbcfg-raw.bin", &rlen);
    g_autofree char *path = NULL;
    uint8_t tifs[2 + 8 + 349] = { 1, 1 }, proc = 8;
    QTestState *qts;
    int fd;

    g_assert_cmpuint(rlen, ==, 349);
    stw_le_p(tifs + 2, MSG_BCFG_SEC);
    stw_le_p(tifs + 4, 10);             /* offset */
    stw_le_p(tifs + 6, 349);
    memcpy(tifs + 10, raw, 349);
    tifs[10 + 6] = proc;                /* processor_id */
    tifs[10 + 7] = 4;                   /* proc_access_master */
    der_int(c1, 1);                     /* compType: SBL */
    der_int(c1, 16);                    /* bootCore: MCU R5 */
    der_int(c1, 0);
    der_int(c1, 0x41c00000);
    der_int(c1, sizeof(sbl));
    der_int(c2, 0x12);                  /* compType: TIFS data */
    der_int(c2, 0);
    der_int(c2, 0);
    der_int(c2, 0x66800);
    der_int(c2, sizeof(tifs));
    der_int(info, sizeof(sbl) + sizeof(tifs));
    der_int(info, 2);
    der(info, 0x30, c1->data, c1->len);
    der(info, 0x30, c2->data, c2->len);
    der(infoseq, 0x30, info->data, info->len);
    der(ext, 0x06, oid, sizeof(oid));
    ext->data[1] = sizeof(oid);         /* an OID's short length form */
    g_byte_array_remove_range(ext, 2, 2);
    der(ext, 0x04, infoseq->data, infoseq->len);
    der(img, 0x30, ext->data, ext->len);
    g_byte_array_append(img, sbl, sizeof(sbl));
    g_byte_array_append(img, tifs, sizeof(tifs));
    fd = g_file_open_tmp("j784s4-efuse-tiboot3-XXXXXX.bin", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, img->data, img->len), ==, img->len);
    close(fd);

    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s", path);
    g_assert_false(tisci(qts, 0xc000, &proc, 1).ack);
    /* the ROM's is the one that counts: a message changes nothing */
    g_assert_true(send_raw_bcfg(qts));
    g_assert_false(tisci(qts, 0xc000, &proc, 1).ack);
    qtest_system_reset(qts);
    g_assert_false(tisci(qts, 0xc000, &proc, 1).ack);
    qtest_quit(qts);
    unlink(path);

    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    g_assert_true(tisci(qts, 0xc000, &proc, 1).ack);
    qtest_quit(qts);
}

/*
 * The eFuse-loaded CTRL_MMR registers' defaults (the EVM part, the
 * model's choice in ti-j784s4-efuse.c.inc): WKUP JTAG_USER_ID 0x43000018
 * DEVICE_ID 0x2BC0 (TDA4VH88) and PKG 5 (TRM Table 1-2), also at its
 * Proxy1 address 0x43002018; DEVICE_FEATURE0-7 0x43000060-7c every
 * feature present; MAIN_FEATURE_STAT0 0x00100040 nothing disabled, STAT1
 * 0x00100044 every _EN; MCU MSMC_CFG 0x40f04030 MEM_SIZE 6 (8 MB); DIE_ID
 * the stand-in "QEMU-J784S4-EVM0"; MAC_ID0/1 0x40f00200/4 the default NIC's 52:54:00:12:34:56,
 * MAC_ID_COUNT 1; WKUP_CLKGATE_CTRL 0x43018280 the sheet's 33h.
 */
/* HW-VERIFY(efuse): WKUP JTAG_USER_ID reads 0x2BC00005 on the EVM: DEVICE_ID (31:16) 2BC0h, the production TDA4VH88, and PKG (2:0) 5; the other reading is 0x2B210005, DEVICE_ID 2B21h of the preproduction superset part XJ784S4 (machine option efuse=JTAG_USER_ID=0x2b210005); TI: TRM SPRUJ52E 1.3 Table 1-2 gives PKG 5 for the J784S4 in the ALY package; data sheet SPRSP79D Table 4-1 gives DEVICE_ID 2BC0h for TDA4VH88 and, in note 10, 2B21h for XJ784S4, "the base part number for the superset device" (section 11: X is a prototype, "preproduction superset device"); no document held says which part an EVM carries, and no TI software held decodes DEVICE_ID (U-Boot soc_ti_k3.c and Linux k3-socinfo.c read JTAGID and, U-Boot and k3conf, PKG; TI's EVM boot log prints "SoC:   J784S4 SR1.0 GP" for either); the default is the production part, a choice; check: U-Boot md.l 0x43000018 1 or Linux devmem2 0x43000018 w on the EVM: 2bc00005 means the default is right, 2b210005 that the board carries the superset part (then make that the default) */
/* HW-VERIFY(efuse): DEVICE_FEATURE0-7 read every feature-enabled bit as 1, MAIN_FEATURE_STAT1 every _EN bit 1 (0x000db000), MAIN_FEATURE_STAT0 every _DIS bit 0, and MCU MSMC_CFG MEM_SIZE 0110b (8 MB, register 0x00000600); TI: workbook sheet 76 gives these fields reset X (efuse); the fused values of a real TDA4VH part are not listed; check: U-Boot: md.l 0x43000060 8 (DEVICE_FEATURE0-7), md.l 0x00100040 2 (MAIN_FEATURE_STAT0/1), md.l 0x40f04030 1 (MSMC_CFG): compare with the model's defaults (qtest /j784s4-efuse/defaults; DEVICE_FEATURE0 0x000000ff, 0x00000000 0x000db000, 0x00000600) and put the board's values into the machine's efuse= file */
static void test_defaults(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    static const uint32_t feat[8] = {
        0x000000ff, 0x000f103f, 0x000017fb, 0xf0381731,
        0x0c0f137d, 0x0003ffff, 0x000003b9, 0x003fc000,
    };

    g_assert_cmphex(qtest_readl(qts, 0x43000014), ==, 0x0bb8002f);
    g_assert_cmphex(qtest_readl(qts, 0x43000018), ==, 0x2bc00005);
    g_assert_cmphex(qtest_readl(qts, 0x43002018), ==, 0x2bc00005);
    for (int i = 0; i < 8; i++) {
        g_assert_cmphex(qtest_readl(qts, 0x43000060 + 4 * i), ==, feat[i]);
    }
    g_assert_cmphex(qtest_readl(qts, 0x00100040), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x00100044), ==, 0x000db000);
    g_assert_cmphex(qtest_readl(qts, 0x40f04030), ==, 0x600);
    g_assert_cmphex(qtest_readl(qts, 0x43000020), ==, 0x554d4551);
    g_assert_cmphex(qtest_readl(qts, 0x43000024), ==, 0x38374a2d);
    g_assert_cmphex(qtest_readl(qts, 0x43000028), ==, 0x2d345334);
    g_assert_cmphex(qtest_readl(qts, 0x4300002c), ==, 0x304d5645);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x00123456);
    g_assert_cmphex(qtest_readl(qts, 0x40f00204), ==, 0x5254);
    g_assert_cmphex(qtest_readl(qts, 0x40f00208), ==, 1);
    g_assert_cmphex(qtest_readl(qts, 0x43018280), ==, 0x33);
    /* read-only fuse copies ignore writes */
    qtest_writel(qts, 0x43000018, 0);
    qtest_writel(qts, 0x43000060, 0);
    g_assert_cmphex(qtest_readl(qts, 0x43000018), ==, 0x2bc00005);
    g_assert_cmphex(qtest_readl(qts, 0x43000060), ==, 0xff);
    qtest_quit(qts);
}

/*
 * efuse= values (pairs and @file): WKUP DIE_ID0 0x43000020, JTAG_USER_ID
 * (J742S2's PKG 7), DEVICE_FEATURE0, POST_OPT 0x4300003c, MCU MAC_ID0/1,
 * MSMC_CFG (R/W bit 4 stays writable, the fused MEM_SIZE 11:8 read-only),
 * a later pair winning; MAC_ID0/1 take one write after each reset (sheet
 * 76 "may be written only once after each module reset").
 */
static void test_ctrlmmr(void)
{
    QTestState *qts;

    /* ",," is QEMU's escaped comma (";" would need shell quoting) */
    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,efuse=WKUP.DIE_ID0=0x12345678,,"
                     "DEVICE_FEATURE0=0x5,,MCU.MAC_ID0=0x11223344,,"
                     "MAC_ID1=0xaabb,,MSMC_CFG=0x700,,POST_OPT=0x0,,"
                     "JTAG_USER_ID=0x2bc00005,,ctrl_mmr_cfg0_jtag_user_id="
                     "0x2bd00007");
    g_assert_cmphex(qtest_readl(qts, 0x43000020), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, 0x43000018), ==, 0x2bd00007);
    g_assert_cmphex(qtest_readl(qts, 0x43000060), ==, 0x5);
    g_assert_cmphex(qtest_readl(qts, 0x4300003c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, 0x40f00204), ==, 0xaabb);
    g_assert_cmphex(qtest_readl(qts, 0x40f04030), ==, 0x700);
    qtest_writel(qts, 0x40f04030, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x40f04030), ==, 0x710);

    qtest_writel(qts, 0x40f00200, 0x01020304);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x01020304);
    qtest_writel(qts, 0x40f00200, 0x05060708);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x01020304);
    qtest_writel(qts, 0x40f02204, 0xffffffff);     /* Proxy1 MAC_ID1 */
    g_assert_cmphex(qtest_readl(qts, 0x40f00204), ==, 0xffff);
    qtest_writel(qts, 0x40f00204, 0x1234);
    g_assert_cmphex(qtest_readl(qts, 0x40f00204), ==, 0xffff);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, 0x40f04030), ==, 0x700);
    qtest_writel(qts, 0x40f00200, 0x0a0b0c0d);
    g_assert_cmphex(qtest_readl(qts, 0x40f00200), ==, 0x0a0b0c0d);
    qtest_quit(qts);
}

/*
 * A bad fuse chain (TRM SPRUJ52E 5.3.7.2 step 3 and 5.3.7.4
 * step 3: the release of MCU_PORz / PORz begins a read of the fuse chains
 * into register files; sheet 76 FUSE_CRC_STAT / WKUP_FUSE_CRC_STAT:
 * AUTOLD_ERR 31, set when any chain failed to load or program,
 * GRP1_CRC_ERR_7..0 15:8 and CRC_ERR_7..1 7:1 (MAIN), CRC_ERR_2..1 2:1
 * (WKUP), all R). The fuses are the machine's efuse= values: a part whose
 * chain 1 of group 1 and chain 3 failed their CRC, and WKUP chain 2. Both
 * read the flags at Proxy0 and Proxy1, ignore writes, and load them again
 * at a power-on reset; a good part (the default) reads 0; flags in the
 * reserved bits are refused.
 */
static void test_crc_err(void)
{
    QTestState *qts;

    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                     "efuse=FUSE_CRC_STAT=0x80000208,,"
                     "WKUP_FUSE_CRC_STAT=0x80000004");
    g_assert_cmphex(qtest_readl(qts, 0x0010c320), ==, 0x80000208);
    g_assert_cmphex(qtest_readl(qts, 0x0010e320), ==, 0x80000208);
    g_assert_cmphex(qtest_readl(qts, 0x4300c320), ==, 0x80000004);
    g_assert_cmphex(qtest_readl(qts, 0x4300e320), ==, 0x80000004);
    qtest_writel(qts, 0x0010c320, 0);
    qtest_writel(qts, 0x0010e320, 0xffffffff);
    qtest_writel(qts, 0x4300c320, 0);
    g_assert_cmphex(qtest_readl(qts, 0x0010c320), ==, 0x80000208);
    g_assert_cmphex(qtest_readl(qts, 0x4300c320), ==, 0x80000004);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, 0x0010c320), ==, 0x80000208);
    g_assert_cmphex(qtest_readl(qts, 0x4300c320), ==, 0x80000004);
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm");
    g_assert_cmphex(qtest_readl(qts, 0x0010c320), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x4300c320), ==, 0);
    qtest_quit(qts);
}

/* QEMU with @machine exits with an error naming @what */
static void expect_fail(const char *machine, const char *what)
{
    const char *bin = g_getenv("QTEST_QEMU_BINARY");
    g_autofree char *out = NULL, *err = NULL;
    const char *argv[] = { bin, "-machine", machine, "-accel", "qtest",
                           "-display", "none", "-S", "-nodefaults", NULL };
    int status = 0;

    g_assert_nonnull(bin);
    g_assert_true(g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_DEFAULT, NULL, NULL, &out, &err,
                               &status, NULL));
    g_assert_true(WIFEXITED(status) && WEXITSTATUS(status) != 0);
    g_assert_nonnull(strstr(err, what));
}

/* bad efuse= values stop the machine */
static void test_errors(void)
{
    expect_fail("j784s4-evm,efuse=MSMC_CFG=0x10",
                "sets bits outside its fuse fields");
    expect_fail("j784s4-evm,efuse=VTM_CFG2_CLK_CTRL=0x20",
                "sets bits outside its fuse fields");
    expect_fail("j784s4-evm,efuse=VTM_CFG1_VD_OPPVID_3=0x20",
                "is not an eFuse-loaded CTRL_MMR register");
    expect_fail("j784s4-evm,efuse=FUSE_CRC_STAT=0x1",
                "sets bits outside its fuse fields");
    expect_fail("j784s4-evm,efuse=WKUP_FUSE_CRC_STAT=0x80000008",
                "sets bits outside its fuse fields");
    expect_fail("j784s4-evm,efuse=PID=0x1",
                "is not an eFuse-loaded CTRL_MMR register");
    expect_fail("j784s4-evm,efuse=DIE_ID0", "is not NAME=value");
    expect_fail("j784s4-evm,efuse=SYS.DIE_ID0=1", "no CTRL_MMR instance");
    expect_fail("j784s4-evm,ext-otp=xyz", "hex digits");
    expect_fail("j784s4-evm,kek=1234", "64 hex digits");
    expect_fail("j784s4-evm,bmpkh=1234", "128 hex digits");
}

/*
 * One fuse file for a whole part: registers and the machine's fuse
 * properties (device type, key hash, key count/revision, extended OTP,
 * lockstep), read back through CTRL_MMR, TISCI and QOM.
 */
static void test_file(void)
{
    g_autofree char *smpkh = vector_hex("secbcfg-smpkh.hex");
    g_autofree char *bmpkh = vector_hex("secbcfg-bmpkh.hex");
    g_autofree char *path = NULL;
    g_autofree char *text = g_strdup_printf(
        "# fuses\nDIE_ID1 = 0xcafe\nJTAG_USER_ID=0x2bd00007\n"
        "device-type=hs-se\nsmpkh=%s\nbmpkh=%s\nsmek=" SMEK_HEX "\n"
        "keycnt=2\nkeyrev=1\nsoc-uid=" SMEK_HEX "\n"
        "ext-otp=00000000000000aa\nswrev-brdcfg=1\nr5-lockstep=mcu\n",
        smpkh, bmpkh);
    gsize len;
    g_autofree uint8_t *good = vector("secbcfg-hsse.bin", &len);
    QTestState *qts;
    QDict *rsp;
    uint8_t idx = 1, id = 2;
    Reply r;
    int fd;

    fd = g_file_open_tmp("j784s4-efuse-XXXXXX.txt", &path, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, text, strlen(text)), ==, strlen(text));
    close(fd);
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,efuse=@%s", path);
    g_assert_cmphex(qtest_readl(qts, 0x43000024), ==, 0xcafe);
    g_assert_cmphex(qtest_readl(qts, 0x43000018), ==, 0x2bd00007);
    r = tisci(qts, MSG_GET_SOC_UID, NULL, 0);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0x03020100);
    g_assert_true(send_bcfg(qts, good, len));
    r = tisci(qts, MSG_READ_KEYREV, NULL, 0);
    g_assert_true(r.ack);
    g_assert_cmpuint(u32_at(&r, 0), ==, 2);
    g_assert_cmpuint(u32_at(&r, 4), ==, 1);
    r = tisci(qts, MSG_READ_OTP_MMR, &idx, 1);
    g_assert_true(r.ack);
    g_assert_cmphex(u32_at(&r, 0), ==, 0xaa);
    r = tisci(qts, MSG_READ_SWREV, &id, 1);
    g_assert_true(r.ack);
    g_assert_cmpuint(u32_at(&r, 0), ==, 1);
    rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                    "{ 'path': '/machine', 'property': 'r5-lockstep' } }");
    g_assert_cmpstr(qdict_get_str(rsp, "return"), ==, "mcu");
    qobject_unref(rsp);
    qtest_quit(qts);
    unlink(path);
}

static void test_no_vectors(void)
{
    g_test_skip("test vectors not built (no host openssl)");
}

int main(int argc, char **argv)
{
    g_autofree char *probe = NULL;
    bool vec;

    g_test_init(&argc, &argv, NULL);
    probe = vector_path("keyrev-dual.bin");
    vec = g_file_test(probe, G_FILE_TEST_EXISTS);
    qtest_add_func("/j784s4-efuse/otp/gp", vec ? test_gp : test_no_vectors);
    qtest_add_func("/j784s4-efuse/otp/ext-otp",
                   vec ? test_ext_otp : test_no_vectors);
    qtest_add_func("/j784s4-efuse/otp/revisions",
                   vec ? test_revisions : test_no_vectors);
    qtest_add_func("/j784s4-efuse/otp/dkek",
                   vec ? test_dkek : test_no_vectors);
    qtest_add_func("/j784s4-efuse/warm-reset",
                   vec ? test_warm_reset : test_no_vectors);
    qtest_add_func("/j784s4-efuse/rom-bcfg",
                   vec ? test_rom_bcfg : test_no_vectors);
    qtest_add_func("/j784s4-efuse/defaults", test_defaults);
    qtest_add_func("/j784s4-efuse/ctrlmmr", test_ctrlmmr);
    qtest_add_func("/j784s4-efuse/crc-err", test_crc_err);
    qtest_add_func("/j784s4-efuse/errors", test_errors);
    qtest_add_func("/j784s4-efuse/file", vec ? test_file : test_no_vectors);
    return g_test_run();
}
