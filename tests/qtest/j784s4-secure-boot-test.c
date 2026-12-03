/*
 * QTest: j784s4-evm secure boot, the DMSC side
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TISCI_MSG_PROC_AUTH_BOOT_IMAGE (0xc120) as TI's U-Boot sends it
 * (ti-u-boot 11.02.18 drivers/firmware/ti_sci.c l.2084-2122): a certificate
 * and its payload in DDR, the request from host 12 on the main secure
 * proxy (thread 13, reply on 11). Vectors made at build time with fresh
 * keys into the build tree's tests/data/ti-k3-cert (mk-certs.py there; key
 * A: RSA-4096, key B: RSA-2048, FIT-style certificates with swrv 3, .34
 * over the payload, .35 authInPlace 2 unless named load0/load1), and one
 * request through the MCU secure proxy (host 4, TI's R5 SPL: the MCU R5's
 * view). Each NAK case checks the guest-error line names the check that
 * failed (-d guest_errors -D <tmp file>). SEC_MGR SYS_STATUS per
 * device-type.
 *
 * The ROM stand-in (tiboot3=, hs-fs/hs-se): tiboot3.bin, key A as the
 * "custMpk" with TI's five components (0x3 the TIFS inner certificate).
 * HS-SE checks the active key's hash: smpkh, bmpkh at keyrev=2 (both the
 * ROM stand-in and PROC_AUTH_BOOT). Accepted: the R5 SPL (component 1) is placed at 0x41c00000 for the MCU
 * R5. Refused (flipped SBL byte, flipped tbs byte, swrev-sbl above swrv,
 * wrong smpkh on hs-se, a wrong bmpkh at key revision 2, no inner
 * certificate on strict): QEMU started with
 * rom-fail=exit exits 1 with "j784s4-evm: tiboot3: <check>" on stderr;
 * hs-se without smpkh is a startup error. rom-fail=hang: nothing placed.
 */

#include "qemu/osdep.h"
#include <sys/wait.h>
#include "libqtest.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define TISCI_HOST_A72_2    12
#define SEC_MGR_SYS_STATUS  0x44234100ULL
#define CERT_BASE           0x82000000ULL
#define MSG_AUTH_BOOT       0xc120
#define MSG_REPLAY_CERT     0xc402
#define LOAD0_DEST          0x88000000ULL   /* load0-ram.bin's destAddr */
#define DMSC_MMIO           0x44083000ULL   /* load0-mmio.bin's destAddr */
/* MCU NAVSS secure proxy: host 4 (TI's R5 SPL) sends on 8, reads on 6. */
#define MCU_TARGET(t)       (0x2a480000ULL + (t) * 0x1000)
#define MCU_RT(t)           (0x2a380000ULL + (t) * 0x1000)
#define R5SPL_TX            8
#define R5SPL_RX            6
#define HOST_R5SPL          4

/*
 * SHA-512 of the DER RSAPublicKey of key A: the keys are made fresh with the
 * vectors, so machine options name it by this marker, replaced with the
 * vectors' key-a.pkh.hex by opts_expand()
 */
#define SMPKH_A "@KEY_A_HASH@"

/* a wrong smpkh: 128 zero digits */
#define SMPKH_B0 "0000000000000000000000000000000000000000000000000000000000" \
                 "0000000000000000000000000000000000000000000000000000000000" \
                 "000000000000"

typedef struct AuthReply {
    uint32_t flags;
    uint64_t addr;
    uint32_t size;
} AuthReply;

/* the generated vectors: <build>/tests/data/ti-k3-cert */
static char *vector_path(const char *name)
{
    return g_test_build_filename(G_TEST_BUILT, "..", "data", "ti-k3-cert",
                                 name, NULL);
}

static char *key_a_hash;

/* @opts with SMPKH_A replaced by key A's hash */
static char *opts_expand(const char *opts)
{
    g_auto(GStrv) parts = g_strsplit(opts, SMPKH_A, -1);

    return g_strjoinv(key_a_hash, parts);
}

static uint8_t *load_vector(const char *name, size_t *len, size_t *clen)
{
    g_autofree char *path = vector_path(name);
    gchar *buf;
    gsize n;
    const uint8_t *b;

    g_assert_true(g_file_get_contents(path, &buf, &n, NULL));
    b = (const uint8_t *)buf;
    g_assert_cmphex(b[0], ==, 0x30);
    g_assert_cmphex(b[1], ==, 0x82);
    *clen = 4 + (b[2] << 8 | b[3]);
    *len = n;
    return (uint8_t *)buf;
}

/* The request from host 4 on the MCU secure proxy (secure-framed). */
static AuthReply auth_send_mcu(QTestState *qts, uint64_t cert)
{
    uint32_t w0 = (6u << 24) | (HOST_R5SPL << 16) | MSG_AUTH_BOOT;
    uint32_t msg[15] = { 0, w0, 0x2, (uint32_t)cert, cert >> 32 };
    AuthReply r;

    for (int i = 0; i < ARRAY_SIZE(msg); i++) {
        qtest_writel(qts, MCU_TARGET(R5SPL_TX) + 4 + 4 * i, msg[i]);
    }
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, MCU_RT(R5SPL_RX)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x08), ==, w0);
    r.flags = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x0c);
    r.addr = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x10) |
             (uint64_t)qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x14) << 32;
    r.size = qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x18);
    qtest_readl(qts, MCU_TARGET(R5SPL_RX) + 0x3c);
    return r;
}

static AuthReply auth_send(QTestState *qts, uint16_t type, uint64_t cert)
{
    uint32_t w0 = (5u << 24) | (TISCI_HOST_A72_2 << 16) | type;
    AuthReply r;

    if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x04, w0);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x08, 0x00000002);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x0c, (uint32_t)cert);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x10, cert >> 32);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x3c, 0x00000000);
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x04), ==, w0);
    r.flags = qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x08);
    r.addr = qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x0c) |
             (uint64_t)qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x10) << 32;
    r.size = qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x14);
    qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    return r;
}

/*
 * The vectors' Boot extension (.33) names processor 0x20 (A72 core 0):
 * PROC_AUTH_BOOT sets its boot vector and flags as SET_CONFIG does, for
 * "the host with current control" (TISCI PROC_BOOT). TF-A's host 10
 * (secure, main proxy threads 2 -> 1, secure-framed) requests the core and
 * hands it over to the sender, host 12.
 */
static void tfa_send(QTestState *qts, uint16_t type, uint32_t payload)
{
    uint32_t w0 = (7u << 24) | (10u << 16) | type;
    uint32_t msg[15] = { 0, w0, 0x2, payload };

    for (int i = 0; i < ARRAY_SIZE(msg); i++) {
        qtest_writel(qts, SP_TARGET(2) + 4 + 4 * i, msg[i]);
    }
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(1)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(1)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(1) + 0x08), ==, w0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(1) + 0x0c) & 0x2, ==, 0x2);
    qtest_readl(qts, SP_TARGET(1) + 0x3c);
}

static void give_a72_0_to_sender(QTestState *qts)
{
    tfa_send(qts, 0xc000, 0x20);                            /* PROC_REQUEST */
    tfa_send(qts, 0xc005, 0x20 | TISCI_HOST_A72_2 << 8);    /* HANDOVER */
}

typedef enum Where {
    MOVED,      /* authInPlace 2: the payload at the certificate's start */
    UNMOVED,    /* replay, authInPlace 1: memory as written */
    COPIED,     /* authInPlace 0: the payload at LOAD0_DEST too */
} Where;

/*
 * Place @vector at CERT_BASE on a machine with @opts, send @type (through
 * the MCU secure proxy if @mcu), check the payload is where @where says on
 * an ACK; *@log gets the guest-error log.
 */
static AuthReply auth_vector_log(const char *opts, const char *vector,
                                 uint16_t type, Where where, bool mcu,
                                 char **log)
{
    g_autofree char *logpath = NULL;
    int fd = g_file_open_tmp("j784s4-sb-XXXXXX.log", &logpath, NULL);
    QTestState *qts;
    size_t len, clen;
    g_autofree uint8_t *v = load_vector(vector, &len, &clen);
    g_autofree uint8_t *got = g_malloc(len);
    g_autofree char *mopts = opts_expand(opts);
    AuthReply r;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm%s -d guest_errors -D %s",
                      mopts, logpath);
    qtest_memwrite(qts, CERT_BASE, v, len);
    if (!mcu) {
        give_a72_0_to_sender(qts);
    }
    r = mcu ? auth_send_mcu(qts, CERT_BASE) : auth_send(qts, type, CERT_BASE);
    if (r.flags & 0x2) {
        g_assert_cmpuint(r.size, ==, len - clen);
        qtest_memread(qts, CERT_BASE, got, len);
        switch (where) {
        case MOVED:
            g_assert_cmphex(r.addr, ==, CERT_BASE);
            g_assert_cmpmem(got, len - clen, v + clen, len - clen);
            break;
        case UNMOVED:
            if (type == MSG_AUTH_BOOT) {
                g_assert_cmphex(r.addr, ==, CERT_BASE + clen);
            }
            g_assert_cmpmem(got, len, v, len);
            break;
        case COPIED:
            g_assert_cmphex(r.addr, ==, LOAD0_DEST);
            g_assert_cmpmem(got, len, v, len);
            qtest_memread(qts, LOAD0_DEST, got, len - clen);
            g_assert_cmpmem(got, len - clen, v + clen, len - clen);
            break;
        }
    }
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(logpath, log, NULL, NULL));
    unlink(logpath);
    return r;
}

static AuthReply auth_vector(const char *opts, const char *vector,
                             uint16_t type, bool check_moved)
{
    g_autofree char *log = NULL;

    return auth_vector_log(opts, vector, type, check_moved ? MOVED : UNMOVED,
                           false, &log);
}

static void test_good_hs_fs(void)
{
    g_assert_cmphex(auth_vector(",device-type=hs-fs", "pkcs1-sha512.bin",
                                MSG_AUTH_BOOT, true).flags & 0x2, ==, 0x2);
}

static void test_good_hs_se(void)
{
    g_assert_cmphex(auth_vector(",device-type=hs-se,smpkh=" SMPKH_A,
                                "pkcs1-sha512.bin", MSG_AUTH_BOOT,
                                true).flags & 0x2, ==, 0x2);
}

/*
 * HS-SE at key revision 2 (keyrev=2, a bmpkh fused): the backup key's hash
 * is the one checked, so key A passes as BMPK with a wrong smpkh
 */
#define KEYREV2_A ",device-type=hs-se,smpkh=" SMPKH_B0 ",bmpkh=" SMPKH_A \
                  ",keyrev=2"
#define KEYREV2_B0 ",device-type=hs-se,smpkh=" SMPKH_A ",bmpkh=" SMPKH_B0 \
                   ",keyrev=2"

static void test_good_hs_se_keyrev2(void)
{
    g_assert_cmphex(auth_vector(KEYREV2_A, "pkcs1-sha512.bin", MSG_AUTH_BOOT,
                                true).flags & 0x2, ==, 0x2);
}

static void test_pss_hs_fs(void)
{
    /*
     * HS-FS: a certificate signed with any key passes (key B here); its
     * RSA-2048 PSS SHA-256 only with auth-strict=off
     */
    g_assert_cmphex(auth_vector(",device-type=hs-fs,auth-strict=off",
                                "pss-sha256-b.bin",
                                MSG_AUTH_BOOT, true).flags & 0x2, ==, 0x2);
}

static void test_replay(void)
{
    g_assert_cmphex(auth_vector(",device-type=hs-fs", "pkcs1-sha512.bin",
                                MSG_REPLAY_CERT, false).flags & 0x2, ==, 0x2);
}

static void test_load0(void)
{
    g_autofree char *log = NULL;

    g_assert_cmphex(auth_vector_log(",device-type=hs-fs", "load0-ram.bin",
                                    MSG_AUTH_BOOT, COPIED, false,
                                    &log).flags & 0x2, ==, 0x2);
}

static void test_load1(void)
{
    g_autofree char *log = NULL;

    g_assert_cmphex(auth_vector_log(",device-type=hs-fs", "load1.bin",
                                    MSG_AUTH_BOOT, UNMOVED, false,
                                    &log).flags & 0x2, ==, 0x2);
}

static void test_mcu(void)
{
    g_autofree char *log = NULL;

    g_assert_cmphex(auth_vector_log(",device-type=hs-fs,mcu-r5f=on",
                                    "pkcs1-sha512.bin", MSG_AUTH_BOOT, MOVED,
                                    true, &log).flags & 0x2, ==, 0x2);
}

/* A certificate address in MMIO (the DMSC's own registers): NAK, unread. */
static void test_cert_mmio(void)
{
    g_autofree char *logpath = NULL;
    g_autofree char *log = NULL;
    int fd = g_file_open_tmp("j784s4-sb-XXXXXX.log", &logpath, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm,device-type=hs-fs "
                      "-d guest_errors -D %s", logpath);
    g_assert_cmphex(auth_send(qts, MSG_AUTH_BOOT, DMSC_MMIO).flags, ==, 0);
    qtest_quit(qts);
    g_assert_true(g_file_get_contents(logpath, &log, NULL, NULL));
    unlink(logpath);
    g_assert_nonnull(strstr(log, "certificate: address is not RAM"));
}

/* c[0] opts, c[1] vector, c[2] name, c[3] the check named in the log */
static void test_nak(gconstpointer data)
{
    const char *const *c = data;
    g_autofree char *log = NULL;

    g_assert_cmphex(auth_vector_log(c[0], c[1], MSG_AUTH_BOOT, MOVED, false,
                                    &log).flags, ==, 0);
    if (c[3]) {
        g_autofree char *want = g_strdup_printf("PROC_AUTH_BOOT_IMAGE from "
                                                "host %u, certificate at "
                                                "0x%llx: %s", TISCI_HOST_A72_2,
                                                CERT_BASE, c[3]);

        if (!strstr(log, want)) {
            g_test_message("log: %s", log);
        }
        g_assert_nonnull(strstr(log, want));
    } else {
        g_assert_null(strstr(log, "PROC_AUTH_BOOT_IMAGE from host"));
    }
}

static void test_sys_status(void)
{
    static const struct {
        const char *opts;
        uint32_t val;
    } t[] = {
        { "", 0x3 },
        { ",device-type=gp", 0x3 },
        { ",device-type=hs-fs", 0xa0a },
        { ",device-type=hs-se,smpkh=" SMPKH_A, 0x00a },
    };

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        g_autofree char *opts = opts_expand(t[i].opts);
        QTestState *qts = qtest_initf("-machine j784s4-evm%s", opts);

        g_assert_cmphex(qtest_readl(qts, SEC_MGR_SYS_STATUS), ==, t[i].val);
        qtest_quit(qts);
    }
}

static const char *const nak_cases[][4] = {
    { ",device-type=hs-fs", "tampered-payload.bin", "tampered-payload",
      "integrity: hash" },
    { ",device-type=hs-fs", "tampered-tbs.bin", "tampered-tbs",
      "signature: " },
    { ",device-type=hs-fs", "wrong-key.bin", "signed-by-other-key",
      "signature: " },
    { ",device-type=hs-se,auth-strict=off,smpkh=" SMPKH_A, "pss-sha256-b.bin",
      "hs-se-key-not-smpkh", "key hash: SHA-512 of the certificate's key" },
    { KEYREV2_B0, "pkcs1-sha512.bin", "hs-se-keyrev2-key-not-bmpkh",
      "key hash: SHA-512 of the certificate's key is not bmpkh" },
    { ",device-type=hs-fs", "pss-sha256-b.bin", "strict-rsa2048",
      "algorithm: key is 2048 bits, not RSA-4096" },
    { ",device-type=hs-fs", "pss-sha512.bin", "strict-pss",
      "algorithm: signature is RSASSA-PSS" },
    { ",device-type=hs-fs", "pkcs1-sha256.bin", "strict-sha256",
      "algorithm: signature hash is SHA-256" },
    { ",device-type=hs-fs,auth-strict=off", "pss-salt-mismatch.bin",
      "pss-salt-mismatch", "signature: " },
    { ",device-type=hs-fs,swrev-sysfw=4", "pkcs1-sha512.bin", "low-swrv",
      "swrv: swrv 3 below swrev-sysfw 4" },
    { ",device-type=hs-fs", "load0-mmio.bin", "load0-dest-mmio",
      "load: destination is not RAM" },
    { "", "pkcs1-sha512.bin", "gp-no-handler", NULL },
    { ",device-type=gp", "pkcs1-sha512.bin", "gp-explicit", NULL },
};

#define R5_SBL_ADDR         0x41c00000ULL

/* tiboot3.bin (or @name) with byte @flip (-1: none) XORed 0x01, in a tmp file */
static char *rom_image(const char *name, long flip, uint8_t **sbl,
                       size_t *sbl_len)
{
    size_t len, clen;
    g_autofree uint8_t *v = load_vector(name, &len, &clen);
    char *path = NULL;
    int fd = g_file_open_tmp("j784s4-sb-XXXXXX.bin", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    if (sbl) {
        *sbl_len = 4096;        /* mk-certs.py TIBOOT3_COMPS[0] */
        *sbl = g_memdup2(v + clen, *sbl_len);
    }
    if (flip == -2) {           /* a tbs byte: 'Q' of the subject's CN */
        const char *cn = "QEMU Test Signer";
        uint8_t *q = memmem(v, clen, cn, strlen(cn));

        g_assert_nonnull(q);
        q = memmem(q + 1, clen - (q + 1 - v), cn, strlen(cn));
        g_assert_nonnull(q);
        *q ^= 0x20;
    } else if (flip >= 0) {
        v[clen + flip] ^= 0x01;
    }
    g_assert_true(g_file_set_contents(path, (char *)v, len, NULL));
    return path;
}

static void rom_good(const char *opts, const char *name)
{
    uint8_t *sbl;
    size_t n;
    g_autofree char *path = rom_image(name, -1, &sbl, &n);
    g_autofree uint8_t *got = g_malloc(n);
    g_autofree char *mopts = opts_expand(opts);
    QTestState *qts = qtest_initf("-machine j784s4-evm%s,tiboot3=%s", mopts,
                                  path);

    qtest_memread(qts, R5_SBL_ADDR, got, n);
    g_assert_cmpmem(got, n, sbl, n);
    qtest_quit(qts);
    unlink(path);
    g_free(sbl);
}

static void test_rom_good_hs_fs(void)
{
    rom_good(",device-type=hs-fs", "tiboot3.bin");
}

static void test_rom_good_hs_se(void)
{
    rom_good(",device-type=hs-se,smpkh=" SMPKH_A, "tiboot3.bin");
}

static void test_rom_good_hs_se_keyrev2(void)
{
    rom_good(KEYREV2_A, "tiboot3.bin");
}

static void test_rom_noinner_relaxed(void)
{
    rom_good(",device-type=hs-fs,auth-strict=off", "tiboot3-noinner.bin");
}

/* rom-fail=hang: refused, QEMU keeps running, nothing at the R5's entry */
static void test_rom_hang(void)
{
    g_autofree char *path = rom_image("tiboot3.bin", 10, NULL, NULL);
    uint8_t got[64], zero[64] = { 0 };
    QTestState *qts = qtest_initf("-machine j784s4-evm,device-type=hs-fs,"
                                  "tiboot3=%s", path);

    qtest_memread(qts, R5_SBL_ADDR, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), zero, sizeof(zero));
    qtest_quit(qts);
    unlink(path);
}

/*
 * c[0] machine opts, c[1] vector, c[2] name, c[3] byte to flip (as a
 * number: -1 none, -2 a tbs byte, else a payload offset), c[4] the text
 * QEMU's stderr must hold. QEMU runs with rom-fail=exit and must exit 1
 * at startup (killed after 20 s otherwise: a failure).
 */
static void test_rom_refused(gconstpointer data)
{
    const char *const *c = data;
    const char *qemu = g_getenv("QTEST_QEMU_BINARY");
    g_autofree char *path = rom_image(c[1], strtol(c[3], NULL, 0), NULL,
                                      NULL);
    g_autofree char *opts = opts_expand(c[0]);
    g_autofree char *mopts = g_strdup_printf("j784s4-evm%s,rom-fail=exit,"
                                             "tiboot3=%s", opts, path);
    const char *argv[] = { qemu, "-machine", mopts, "-display", "none",
                           "-nodefaults", "-S", NULL };
    GPid pid;
    int err_fd, status = -1;
    char text[4096];
    ssize_t n, got = 0;

    g_assert_nonnull(qemu);
    g_assert_true(g_spawn_async_with_pipes(NULL, (char **)argv, NULL,
                                           G_SPAWN_DO_NOT_REAP_CHILD |
                                           G_SPAWN_STDOUT_TO_DEV_NULL,
                                           NULL, NULL, &pid, NULL, NULL,
                                           &err_fd, NULL));
    for (int i = 0; i < 2000; i++) {
        if (waitpid(pid, &status, WNOHANG) == pid) {
            break;
        }
        status = -1;
        g_usleep(10 * 1000);
    }
    if (status == -1) {
        kill(pid, SIGKILL);         /* our own child: it did not refuse */
        waitpid(pid, &status, 0);
        status = -1;
    }
    g_spawn_close_pid(pid);
    while (got < sizeof(text) - 1 &&
           (n = read(err_fd, text + got, sizeof(text) - 1 - got)) > 0) {
        got += n;
    }
    close(err_fd);
    text[got] = 0;
    unlink(path);
    g_test_message("stderr: %s", text);
    g_assert_cmpint(status, !=, -1);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 1);
    g_assert_nonnull(strstr(text, c[4]));
}

static const char *const rom_refused_cases[][5] = {
    { ",device-type=hs-fs", "tiboot3.bin", "flipped-sbl-byte", "10",
      "j784s4-evm: tiboot3: component hash: hash: component 1" },
    { ",device-type=hs-fs", "tiboot3.bin", "flipped-tbs-byte", "-2",
      "j784s4-evm: tiboot3: signature: " },
    { ",device-type=hs-fs,swrev-sbl=2", "tiboot3.bin", "swrev-sbl-above-swrv",
      "-1", "j784s4-evm: tiboot3: swrv: swrv 1 below swrev-sbl 2" },
    { ",device-type=hs-se,smpkh=" SMPKH_B0, "tiboot3.bin", "hs-se-wrong-smpkh",
      "-1", "j784s4-evm: tiboot3: key hash: " },
    { KEYREV2_B0, "tiboot3.bin", "hs-se-keyrev2-wrong-bmpkh", "-1",
      "j784s4-evm: tiboot3: key hash: SHA-512 of the certificate's key is "
      "not bmpkh" },
    { ",device-type=hs-se", "tiboot3.bin", "hs-se-no-smpkh", "-1",
      "device-type=hs-se needs smpkh=" },
    { ",device-type=hs-fs", "tiboot3-noinner.bin", "strict-no-inner-cert",
      "-1", "j784s4-evm: tiboot3: components: no TIFS inner certificate" },
    { ",device-type=hs-fs", "rom.bin", "strict-sha384-component", "-1",
      "j784s4-evm: tiboot3: algorithm: component 3 hash is not SHA-512" },
};

/*
 * TRM SPRUJ52E 4.4.5 Table 4-67 (Read Addr 1 0x400000, Read Index),
 * 4.7.2 Table 4-82, 4.1.2: tiboot3=medium with OSPI boot pins on HS-FS
 * and HS-SE: an image the HS ROM refuses at read address 0 (one SBL
 * byte flipped: its hash) is passed over, the one at read address 1
 * that passes signing and hashes boots: its R5 SPL at 0x41c00000, the
 * boot index 1 at 0x41cfdbfc, table 0's Read Index 1.
 */
#define ROM_BOOT_INDEX      0x41cfdbfcULL
#define ROM_TABLE0_READ_IDX (0x41cfdc00ULL + 292)
#define OSPI_READ_ADDR1     0x400000
#define OSPI_MT35X_SIZE     (128 * 1024 * 1024)

static void put_image(int fd, const char *img, off_t at)
{
    g_autofree gchar *data = NULL;
    gsize len;

    g_assert_true(g_file_get_contents(img, &data, &len, NULL));
    g_assert_cmpint(pwrite(fd, data, len, at), ==, len);
}

static void rom_read1(const char *opts)
{
    uint8_t *sbl;
    size_t n;
    g_autofree char *good = rom_image("tiboot3.bin", -1, &sbl, &n);
    g_autofree char *bad = rom_image("tiboot3.bin", 0, NULL, NULL);
    g_autofree uint8_t *got = g_malloc(n);
    g_autofree char *mopts = opts_expand(opts);
    g_autofree char *flash = NULL;
    int fd = g_file_open_tmp("j784s4-sb-ospi-XXXXXX", &flash, NULL);
    QTestState *qts;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, OSPI_MT35X_SIZE), ==, 0);
    put_image(fd, bad, 0);
    put_image(fd, good, OSPI_READ_ADDR1);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm%s,tiboot3=medium,"
                      "mcu-bootmode=0x08,main-bootmode=0x00,"
                      "ospi0-flash=mt35xu01g "
                      "-drive if=mtd,index=0,format=raw,file=%s",
                      mopts, flash);
    qtest_memread(qts, R5_SBL_ADDR, got, n);
    g_assert_cmpmem(got, n, sbl, n);
    g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, ROM_TABLE0_READ_IDX), ==, 1);
    qtest_quit(qts);
    unlink(flash);
    unlink(good);
    unlink(bad);
    g_free(sbl);
}

static void test_rom_read1_hs_fs(void)
{
    rom_read1(",device-type=hs-fs");
}

static void test_rom_read1_hs_se(void)
{
    rom_read1(",device-type=hs-se,smpkh=" SMPKH_A);
}

static void test_no_vectors(void)
{
    g_test_skip("test vectors not built (no host openssl)");
}

int main(int argc, char **argv)
{
    g_autofree char *pkh = NULL;

    g_test_init(&argc, &argv, NULL);
    pkh = vector_path("key-a.pkh.hex");
    if (!g_file_get_contents(pkh, &key_a_hash, NULL, NULL)) {
        qtest_add_func("/j784s4-sb/vectors", test_no_vectors);
        return g_test_run();
    }
    g_strstrip(key_a_hash);
    g_assert_cmpuint(strlen(key_a_hash), ==, 128);
    qtest_add_func("/j784s4-sb/sys-status", test_sys_status);
    qtest_add_func("/j784s4-sb/auth/good-hs-fs", test_good_hs_fs);
    qtest_add_func("/j784s4-sb/auth/good-hs-se", test_good_hs_se);
    qtest_add_func("/j784s4-sb/auth/good-hs-se-keyrev2",
                   test_good_hs_se_keyrev2);
    qtest_add_func("/j784s4-sb/auth/other-key-hs-fs", test_pss_hs_fs);
    qtest_add_func("/j784s4-sb/auth/replay-cert", test_replay);
    qtest_add_func("/j784s4-sb/rom/good-hs-fs", test_rom_good_hs_fs);
    qtest_add_func("/j784s4-sb/rom/good-hs-se", test_rom_good_hs_se);
    qtest_add_func("/j784s4-sb/rom/good-hs-se-keyrev2",
                   test_rom_good_hs_se_keyrev2);
    qtest_add_func("/j784s4-sb/rom/no-inner-cert-auth-strict-off",
                   test_rom_noinner_relaxed);
    qtest_add_func("/j784s4-sb/rom/refused-hang", test_rom_hang);
    qtest_add_func("/j784s4-sb/rom/medium-read1-hs-fs", test_rom_read1_hs_fs);
    qtest_add_func("/j784s4-sb/rom/medium-read1-hs-se", test_rom_read1_hs_se);
    for (int i = 0; i < ARRAY_SIZE(rom_refused_cases); i++) {
        g_autofree char *name = g_strdup_printf("/j784s4-sb/rom/refused/%s",
                                                rom_refused_cases[i][2]);

        qtest_add_data_func(name, rom_refused_cases[i], test_rom_refused);
    }
    qtest_add_func("/j784s4-sb/auth/load0-ram", test_load0);
    qtest_add_func("/j784s4-sb/auth/load1-in-place", test_load1);
    qtest_add_func("/j784s4-sb/auth/mcu-proxy", test_mcu);
    qtest_add_func("/j784s4-sb/auth/nak/cert-in-mmio", test_cert_mmio);
    for (int i = 0; i < ARRAY_SIZE(nak_cases); i++) {
        g_autofree char *name = g_strdup_printf("/j784s4-sb/auth/nak/%s",
                                                nak_cases[i][2]);

        qtest_add_data_func(name, nak_cases[i], test_nak);
    }
    return g_test_run();
}
