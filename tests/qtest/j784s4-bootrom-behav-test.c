/*
 * QTest for the J784S4 boot ROM's behaviour (TRM SPRUJ52E 4.1-4.7) as
 * software after the ROM sees it, through the j784s4-evm's ROM stand-in
 * (tiboot3=): the boot pins in DEVSTAT and the modes the ROM boots from,
 * the boot image format (an RFC 5280 certificate with TI's boot
 * extensions, then the blob), where the image may land (MCU_MSRAM0), the
 * hand-off to MCU R5FSS0 core 0 and the boot memory map. Expectations are
 * TI's; the
 * images are written by the test in TI's formats (TRM 4.5, TI binman's
 * openssl templates), with the components' real SHA-512s.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include <sys/socket.h>
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define WKUP_DEVSTAT        0x43000030      /* sheet 76, CTRL_MMR0 (WKUP) */
#define MAIN_DEVSTAT        0x00100030
#define WKUP_PSC0_MDSTAT(n) (0x42000800 + 4 * (n))

#define MSRAM               0x41c00000      /* MCU_MSRAM0, 1 MB */
#define MSRAM_SIZE          0x100000
#define ROM_LOAD_END        0x41cc0000      /* TRM Table 4-84 */
#define ROM_EXTBOOT_DATA    0x41cfdb00
#define ROM_BOOT_INDEX      0x41cfdbfc
#define R5_RESULT           (MSRAM + 0x100)
/* MCU_SEC_MMR CLSTR0_CFG of MCU R5FSS0: bit 0 LOCKSTEP, 3 LOCKSTEP_EN */
#define MCU_CLSTR0_CFG      0x45a50040
#define CLSTR_LOCKSTEP      0x9             /* permitted, in lockstep */
#define CLSTR_SPLIT_EN      0x8             /* permitted, split */
#define R5_MCU0_CPU         8               /* CPU index after the A72s */

/* TI's OID arc 1.3.6.1.4.1.294.1.<leaf> (TRM 4.5.3, 4.5.4) */
#define TI_OID(leaf)        { 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, \
                              0x01, (leaf) }
static const uint8_t oid_boot_info[] = TI_OID(0x01);
static const uint8_t oid_image_integ[] = TI_OID(0x02);
static const uint8_t oid_swrv[] = TI_OID(0x03);
static const uint8_t oid_debug[] = TI_OID(0x08);
static const uint8_t oid_ext_boot_info[] = TI_OID(0x09);
/* 1.3.6.1.4.1.295.1.9: the same leaf under another enterprise number */
static const uint8_t oid_not_ti[] = { 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82,
                                      0x27, 0x01, 0x09 };

/* ARM (A32) instructions for the R5 programs */
#define A_MOVW(rd, v)       (0xe3000000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_MOVT(rd, v)       (0xe3400000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_LDR(rt, rn, off)  (0xe5900000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_STR(rt, rn, off)  (0xe5800000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_ADD1(rd)          (0xe2800001 | ((rd) << 16) | ((rd) << 12))
#define A_B_SELF            0xeafffffe

typedef struct Comp {
    uint32_t type, core, opts, dest;
    const uint8_t *data;
    uint32_t len;
} Comp;

/* A DER element, minimal length form. */
static void der(GByteArray *out, uint8_t tag, const uint8_t *data,
                size_t len)
{
    uint8_t hdr[4] = { tag };
    size_t n = 1;

    g_assert_cmpuint(len, <, 0x10000);
    if (len < 0x80) {
        hdr[n++] = len;
    } else if (len < 0x100) {
        hdr[n++] = 0x81;
        hdr[n++] = len;
    } else {
        hdr[n++] = 0x82;
        hdr[n++] = len >> 8;
        hdr[n++] = len;
    }
    g_byte_array_append(out, hdr, n);
    if (len) {
        g_byte_array_append(out, data, len);
    }
}

/* A DER INTEGER, minimal and positive. */
static void der_int(GByteArray *out, uint32_t v)
{
    uint8_t b[5] = { 0, v >> 24, v >> 16, v >> 8, v };
    int i = 0;

    while (i < 4 && b[i] == 0 && !(b[i + 1] & 0x80)) {
        i++;
    }
    der(out, 0x02, b + i, 5 - i);
}

/* An address as TI's templates give it: FORMAT:HEX,OCT (4 bytes). */
static void der_addr(GByteArray *out, uint32_t v)
{
    uint8_t b[4];

    stl_be_p(b, v);
    der(out, 0x04, b, 4);
}

static void der_seq(GByteArray *out, GByteArray *content)
{
    der(out, 0x30, content->data, content->len);
}

/* An Extension (RFC 5280 4.1): extnID, extnValue (no critical flag). */
static void ext(GByteArray *exts, const uint8_t *oid, size_t oid_len,
                const uint8_t *value, size_t len)
{
    g_autoptr(GByteArray) e = g_byte_array_new();

    der(e, 0x06, oid, oid_len);
    der(e, 0x04, value, len);
    der_seq(exts, e);
}

/* ext_boot_info (TRM 4.5.5.2): extImgSize, numComp, the components. */
static void ext_boot_info(GByteArray *exts, const uint8_t *oid,
                          size_t oid_len, const Comp *c, int n)
{
    static const uint8_t sha512[] = {       /* 2.16.840.1.101.3.4.2.3 */
        0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03
    };
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) v = g_byte_array_new();
    uint32_t total = 0;

    for (int i = 0; i < n; i++) {
        total += c[i].len;
    }
    der_int(info, total);
    der_int(info, n);
    for (int i = 0; i < n; i++) {
        g_autoptr(GByteArray) comp = g_byte_array_new();
        GChecksum *ck = g_checksum_new(G_CHECKSUM_SHA512);
        uint8_t h[64];
        gsize hl = sizeof(h);

        g_checksum_update(ck, c[i].data, c[i].len);
        g_checksum_get_digest(ck, h, &hl);
        g_checksum_free(ck);
        der_int(comp, c[i].type);
        der_int(comp, c[i].core);
        der_int(comp, c[i].opts);
        der_addr(comp, c[i].dest);
        der_int(comp, c[i].len);
        der(comp, 0x06, sha512, sizeof(sha512));
        der(comp, 0x04, h, hl);
        der_seq(info, comp);
    }
    der_seq(v, info);
    ext(exts, oid, oid_len, v->data, v->len);
}

/* Boot Info (TRM 4.5.4.1): cert_type, boot_core, core_opts, load_addr, size */
static void boot_info(GByteArray *exts, uint32_t cert_type, uint32_t core,
                      uint32_t opts, uint32_t addr, uint32_t size)
{
    g_autoptr(GByteArray) s = g_byte_array_new();
    g_autoptr(GByteArray) v = g_byte_array_new();

    der_int(s, cert_type);
    der_int(s, core);
    der_int(s, opts);
    der_addr(s, addr);
    der_int(s, size);
    der_seq(v, s);
    ext(exts, oid_boot_info, sizeof(oid_boot_info), v->data, v->len);
}

/* swrv 1 (294.1.3) and debug (294.1.8), as TI's binman certificate has */
static void other_ti_exts(GByteArray *exts, bool first)
{
    static const uint8_t swrv[] = { 0x30, 0x03, 0x02, 0x01, 0x01 };
    static const uint8_t debug[] = {
        0x30, 0x0f, 0x04, 0x04, 0, 0, 0, 0,
        0x02, 0x01, 0x00, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00,
    };

    if (first) {
        ext(exts, oid_swrv, sizeof(oid_swrv), swrv, sizeof(swrv));
    } else {
        ext(exts, oid_debug, sizeof(oid_debug), debug, sizeof(debug));
    }
}

/* The certificate's key and signature (TRM 4.5.2) */
enum {
    KEY_PLAIN,          /* 512-bit, exponent 65537, a signature of zeros */
    KEY_DEGENERATE,     /* 1024-bit, exponent 1, the right signature */
    KEY_DEGENERATE_BAD, /* as KEY_DEGENERATE, one signature byte off */
    KEY_DEGENERATE_SHORT, /* 512-bit, exponent 1, a signature of zeros */
};

/*
 * An X.509 v3 certificate (RFC 5280 4.1, TRM 4.5.2) holding @exts in
 * tbsCertificate's extensions [3]: sha512WithRSAEncryption, a CN, fixed
 * dates and, for KEY_PLAIN, an RSA key that is not degenerate (on a GP
 * device its value is a don't care, 4.5.2) and a signature of zeros. A
 * degenerate key (exponent 1, as TI's ti-degenerate-key.pem) makes the
 * signature the PKCS#1 v1.5 encoding of tbsCertificate's SHA-512 itself
 * (RFC 8017 9.2), which the test can write without a private key.
 */
static GByteArray *certificate_key(GByteArray *exts, int kind)
{
    static const uint8_t version[] = { 0x02, 0x01, 0x02 };      /* v3 */
    static const uint8_t sha512_rsa[] = {   /* 1.2.840.113549.1.1.13 */
        0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0d
    };
    static const uint8_t rsa[] = {          /* 1.2.840.113549.1.1.1 */
        0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01
    };
    static const uint8_t cn[] = { 0x55, 0x04, 0x03 };
    static const char who[] = "QEMU boot ROM test";
    static const char t0[] = "261201000000Z", t1[] = "361201000000Z";
    g_autoptr(GByteArray) algid = g_byte_array_new();
    g_autoptr(GByteArray) a = g_byte_array_new();
    g_autoptr(GByteArray) atv = g_byte_array_new();
    g_autoptr(GByteArray) set = g_byte_array_new();
    g_autoptr(GByteArray) rdn = g_byte_array_new();
    g_autoptr(GByteArray) name = g_byte_array_new();
    g_autoptr(GByteArray) val = g_byte_array_new();
    g_autoptr(GByteArray) validity = g_byte_array_new();
    g_autoptr(GByteArray) rsaid = g_byte_array_new();
    g_autoptr(GByteArray) key = g_byte_array_new();
    g_autoptr(GByteArray) keyseq = g_byte_array_new();
    g_autoptr(GByteArray) bits = g_byte_array_new();
    g_autoptr(GByteArray) spki = g_byte_array_new();
    g_autoptr(GByteArray) extseq = g_byte_array_new();
    g_autoptr(GByteArray) tbs = g_byte_array_new();
    g_autoptr(GByteArray) tbsseq = g_byte_array_new();
    g_autoptr(GByteArray) outer = g_byte_array_new();
    GByteArray *cert = g_byte_array_new();
    /* DigestInfo prefix for SHA-512 (RFC 8017 9.2 note 1) */
    static const uint8_t di512[19] = {
        0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
        0x65, 0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40,
    };
    bool degen = kind != KEY_PLAIN;
    size_t nlen = degen && kind != KEY_DEGENERATE_SHORT ? 129 : 65;
                                        /* a leading 0: positive */
    uint8_t n[129], sig[129] = { 0 };   /* sig[0]: BIT STRING unused bits */

    der(a, 0x06, sha512_rsa, sizeof(sha512_rsa));
    der(a, 0x05, NULL, 0);
    der_seq(algid, a);

    der(atv, 0x06, cn, sizeof(cn));
    der(atv, 0x0c, (const uint8_t *)who, strlen(who));
    der_seq(set, atv);
    der(rdn, 0x31, set->data, set->len);
    der_seq(name, rdn);

    der(val, 0x17, (const uint8_t *)t0, strlen(t0));
    der(val, 0x17, (const uint8_t *)t1, strlen(t1));
    der_seq(validity, val);

    g_byte_array_set_size(a, 0);
    der(a, 0x06, rsa, sizeof(rsa));
    der(a, 0x05, NULL, 0);
    der_seq(rsaid, a);
    n[0] = 0;
    memset(n + 1, 0xc5, nlen - 1);
    der(key, 0x02, n, nlen);
    der_int(key, degen ? 1 : 65537);
    g_byte_array_append(bits, (const uint8_t *)"", 1);  /* unused bits */
    der_seq(keyseq, key);
    g_byte_array_append(bits, keyseq->data, keyseq->len);
    g_byte_array_append(spki, rsaid->data, rsaid->len);
    der(spki, 0x03, bits->data, bits->len);

    der(tbs, 0xa0, version, sizeof(version));
    der_int(tbs, 0x2026);
    g_byte_array_append(tbs, algid->data, algid->len);
    g_byte_array_append(tbs, name->data, name->len);
    g_byte_array_append(tbs, validity->data, validity->len);
    g_byte_array_append(tbs, name->data, name->len);
    der_seq(tbs, spki);
    der_seq(extseq, exts);
    der(tbs, 0xa3, extseq->data, extseq->len);

    der_seq(tbsseq, tbs);
    if (degen && kind != KEY_DEGENERATE_SHORT) {
        /* EM = 00 01 FF..FF 00 DigestInfo H, 128 bytes, below n */
        GChecksum *ck = g_checksum_new(G_CHECKSUM_SHA512);
        uint8_t *em = sig + 1;
        gsize hl = 64;

        g_checksum_update(ck, tbsseq->data, tbsseq->len);
        g_checksum_get_digest(ck, em + 128 - 64, &hl);
        g_checksum_free(ck);
        em[0] = 0x00;
        em[1] = 0x01;
        memset(em + 2, 0xff, 128 - 3 - sizeof(di512) - 64);
        em[128 - 1 - sizeof(di512) - 64] = 0x00;
        memcpy(em + 128 - sizeof(di512) - 64, di512, sizeof(di512));
        if (kind == KEY_DEGENERATE_BAD) {
            em[127] ^= 0x01;
        }
    }
    g_byte_array_append(outer, tbsseq->data, tbsseq->len);
    g_byte_array_append(outer, algid->data, algid->len);
    der(outer, 0x03, sig, nlen);
    der_seq(cert, outer);
    return cert;
}

/* the key certificate() signs with: test_gp_integrity sets it */
static int cert_kind = KEY_PLAIN;

static GByteArray *certificate(GByteArray *exts)
{
    return certificate_key(exts, cert_kind);
}

static char *write_image(GByteArray *img)
{
    g_autoptr(GError) err = NULL;
    char *path;
    int fd = g_file_open_tmp("j784s4-bootrom-XXXXXX.bin", &path, &err);

    g_assert_no_error(err);
    g_assert_cmpint(write(fd, img->data, img->len), ==, img->len);
    close(fd);
    return path;
}

/*
 * TI's tiboot3 layout (TRM 4.5.1, 4.5.5): the certificate with swrv,
 * ext_boot_info and debug, then the components back to back. @decoy
 * puts an ext_boot_info-shaped extension under 1.3.6.1.4.1.295.1.9 in
 * front, pointing at other bytes.
 */
static char *tiboot3(const Comp *c, int n, bool decoy)
{
    static const uint8_t junk[16] = { 0xde, 0xad, 0xbe, 0xef };
    const Comp d = { 1, 16, 0, MSRAM, junk, sizeof(junk) };
    g_autoptr(GByteArray) exts = g_byte_array_new();
    g_autoptr(GByteArray) img = NULL;

    other_ti_exts(exts, true);
    if (decoy) {
        ext_boot_info(exts, oid_not_ti, sizeof(oid_not_ti), &d, 1);
    }
    ext_boot_info(exts, oid_ext_boot_info, sizeof(oid_ext_boot_info), c, n);
    other_ti_exts(exts, false);
    img = certificate(exts);
    for (int i = 0; i < n; i++) {
        g_byte_array_append(img, c[i].data, c[i].len);
    }
    return write_image(img);
}

/* One SBL component (compType 1, bootCore 16) at @dest. */
static char *tiboot3_sbl(uint32_t dest, uint32_t opts, const uint8_t *sbl,
                         uint32_t len)
{
    const Comp c = { 1, 16, opts, dest, sbl, len };

    return tiboot3(&c, 1, false);
}

/* A Boot Info (294.1.1) image: certificate, then @len bytes of @blob. */
static char *legacy(uint32_t cert_type, uint32_t core, uint32_t opts,
                    uint32_t addr, const uint8_t *blob, uint32_t len,
                    uint32_t size_field)
{
    g_autoptr(GByteArray) exts = g_byte_array_new();
    g_autoptr(GByteArray) img = NULL;

    boot_info(exts, cert_type, core, opts, addr, size_field);
    other_ti_exts(exts, true);
    img = certificate(exts);
    g_byte_array_append(img, blob, len);
    return write_image(img);
}

static void prog_bytes(const uint32_t *prog, size_t n, uint8_t *out)
{
    for (size_t i = 0; i < n; i++) {
        stl_le_p(out + 4 * i, prog[i]);
    }
}

static QTestState *boot(const char *path, const char *opts)
{
    return qtest_initf("-machine j784s4-evm,tiboot3=%s%s", path, opts);
}

/*
 * QEMU with tiboot3=@path must stop at machine init with exit 1 and @msg
 * on stderr (the -device of a type that doesn't exist ends a run whose
 * image was taken, so the test never hangs; its message lacks @msg).
 */
static void check_refused(const char *path, const char *msg)
{
    g_autofree char *machine = g_strdup_printf("j784s4-evm,tiboot3=%s", path);
    const char *argv[] = {
        qtest_qemu_binary(NULL), "-machine", machine, "-accel", "qtest",
        "-display", "none", "-nodefaults", "-device", "no-such-device",
        NULL,
    };
    g_autofree char *err_out = NULL;
    g_autoptr(GError) err = NULL;
    gint status;

    g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL,
                               G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL,
                               &err_out, &status, &err));
    g_test_message("stderr: %s", err_out);
    g_assert_nonnull(strstr(err_out, msg));
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 1);
}

static bool wait_word(QTestState *qts, uint64_t addr, uint32_t v)
{
    gint64 end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;

    while (qtest_readl(qts, addr) != v && g_get_monotonic_time() < end) {
        g_usleep(10 * 1000);
    }
    return qtest_readl(qts, addr) == v;
}

static const uint8_t sbl8[8] = { 0xfe, 0xff, 0xff, 0xea,    /* b . */
                                 0x11, 0x22, 0x33, 0x44 };

/*
 * (TRM 4.1.1, 4.2.3; workbook sheet 76 WKUP_DEVSTAT
 * MCU_BOOTMODE 9:0 and MAIN_BOOTMODE 23:16, MAIN_DEVSTAT 7:0): the
 * pins of a TDA4VP88 board booting from OSPI (OSPI boot, LBIST and
 * PBIST in parallel, MCU_BOOTMODE 10 0000 1000b, BOOTMODE 00h) are
 * latched into DEVSTAT, and the ROM boots from them: OSPI is primary B 0,
 * A 001 (Table 4-8), so the image runs and, in a normal boot, the
 * WKUP/MAIN bridges LPSC 4/5 are on. The MCU-only variant 10 0100 1000b
 * (MCU 6 = 1, Table 4-6 OSPI) boots too with the MAIN side left alone
 * (R28).
 */
static void test_ospi_bist_pins(void)
{
    static const struct {
        uint32_t mcu;
        bool main_on;
    } c[] = { { 0x208, true }, { 0x248, false } };
    g_autofree char *path = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *pins = g_strdup_printf(",mcu-bootmode=0x%x,"
                                                "main-bootmode=0x00",
                                                c[i].mcu);
        QTestState *qts = boot(path, pins);

        g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==, c[i].mcu);
        g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT), ==, 0);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
        for (int m = 4; m <= 5; m++) {
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC0_MDSTAT(m)) & 0x3f, ==,
                            c[i].main_on ? 3 : 0);
        }
        qtest_quit(qts);
    }
    unlink(path);
}

/*
 * TRM 4.1.1, 4.2.3, 4.3.3, Tables 4-6 and 4-8: the
 * ROM decodes the pins it latched. MCU Only = 0: primary B (BOOTMODE 0)
 * and A (MCU 5:3); every mode boots but No-boot (B 1, A 111: "ROM code is
 * bypassed"). MCU Only = 1: the eleven MCU-only modes of Table 4-6, from
 * the MCU_BOOTMODE pins with B, all boot.
 */
static void test_boot_modes(void)
{
    static const uint8_t mcu_only[] = { 0, 1, 2, 3, 4, 5, 6, 7, 0xb, 0xc,
                                        0xe };
    g_autofree char *path = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (unsigned ba = 0; ba < 16; ba++) {
        g_autofree char *pins = g_strdup_printf(",mcu-bootmode=0x%x,"
                                                "main-bootmode=0x%x",
                                                (ba & 7) << 3, ba >> 3);
        QTestState *qts = boot(path, pins);

        g_test_message("MCU only 0, B %u A %u", ba >> 3, ba & 7);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        ba == 0xf ? 0 : 0xeafffffe);
        qtest_quit(qts);
    }
    for (int i = 0; i < ARRAY_SIZE(mcu_only); i++) {
        unsigned ba = mcu_only[i];
        g_autofree char *pins = g_strdup_printf(",mcu-bootmode=0x%x,"
                                                "main-bootmode=0x%x",
                                                0x40 | (ba & 7) << 3, ba >> 3);
        QTestState *qts = boot(path, pins);

        g_test_message("MCU only 1, B %u A %u", ba >> 3, ba & 7);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
        qtest_quit(qts);
    }
    unlink(path);
}

/*
 * TRM 4.3, 4.3.2, 4.3.2.4 Tables 4-7,
 * 4-8, 4-11: with MCU Only = 0 the ROM reads the main BOOTMODE pins too;
 * the primary mode comes from B (BOOTMODE 0) with A, and the option pins
 * (BOOTMODE 6:4 primary config, 7 backup config) and the backup mode
 * (BOOTMODE 3:1) never change it: every pattern of BOOTMODE 7:1 is
 * latched into MAIN_DEVSTAT 7:0 and WKUP_DEVSTAT 23:16 as set, with B 0,
 * A 001 (OSPI) the image boots, with B 1, A 111 (No-boot) it does not.
 */
static void test_config_pins(void)
{
    static const uint8_t hi[] = { 0x00, 0x01, 0x07, 0x08, 0x2a, 0x38,
                                  0x40, 0x55, 0x7f };
    g_autofree char *path = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(hi); i++) {
        for (unsigned b = 0; b < 2; b++) {
            uint32_t bm = hi[i] << 1 | b;
            uint32_t mcu = b ? 7 << 3 : 1 << 3;
            g_autofree char *pins = g_strdup_printf(",mcu-bootmode=0x%x,"
                                                    "main-bootmode=0x%x",
                                                    mcu, bm);
            QTestState *qts = boot(path, pins);

            g_test_message("BOOTMODE 0x%02x, MCU_BOOTMODE 0x%03x", bm, mcu);
            g_assert_cmphex(qtest_readl(qts, MAIN_DEVSTAT) & 0xff, ==, bm);
            g_assert_cmphex(qtest_readl(qts, WKUP_DEVSTAT), ==,
                            bm << 16 | mcu);
            g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                            b ? 0 : 0xeafffffe);
            qtest_quit(qts);
        }
    }
    unlink(path);
}

/*
 * TRM 4.1.1, 4.2.2, 4.5.5: the ROM validates each
 * ext_boot_info component's hash on GP when the certificate is signed
 * with the degenerate RSA key and rejects the whole image on a mismatch.
 * Degenerate key, intact SBL: it boots (the SBL in MCU_MSRAM0, the ROM's
 * "EXTBOOT" data written). Degenerate key, one SBL byte flipped after
 * signing (the signature still matches, the hash does not): refused,
 * nothing placed, no boot data (rom-fail=hang: QEMU runs on with the R5
 * in reset). A normal key on GP is a don't care (4.5.2): the same flipped
 * image boots, flipped byte and all.
 */
static void test_gp_integrity(void)
{
    static const struct {
        int kind;
        bool flip, boots;
    } c[] = {
        { KEY_DEGENERATE, false, true },
        { KEY_DEGENERATE, true, false },
        { KEY_PLAIN, true, true },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *path = NULL;
        g_autofree gchar *img = NULL;
        g_autoptr(GError) err = NULL;
        gsize len;
        QTestState *qts;

        cert_kind = c[i].kind;
        path = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
        cert_kind = KEY_PLAIN;
        if (c[i].flip) {
            /* the SBL is the file's last 8 bytes: flip its 0x44 */
            g_assert_true(g_file_get_contents(path, &img, &len, &err));
            img[len - 1] ^= 0xff;
            g_assert_true(g_file_set_contents(path, img, len, &err));
        }
        g_test_message("key %d, SBL byte flipped %d", c[i].kind, c[i].flip);
        qts = boot(path, "");
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        g_assert_cmphex(qtest_readl(qts, MSRAM + 4), ==,
                        !c[i].boots ? 0 : c[i].flip ? 0xbb332211 : 0x44332211);
        g_assert_cmphex(qtest_readl(qts, ROM_EXTBOOT_DATA), ==,
                        c[i].boots ? 0x42545845 : 0);     /* "EXTB" */
        qtest_quit(qts);
        if (!c[i].boots) {
            check_refused(path, "tiboot3: component hash");
        }
        unlink(path);
    }
}

/*
 * TRM 4.5.2: the public ROM does not use the key, except a
 * degenerate RSA key (exponent 1, TI's ti-degenerate-key.pem for GP
 * images), with which a GP device checks the certificate: TI's layout
 * (swrv, ext_boot_info, debug) signed that way boots, the SBL lands at
 * its destAddr; one signature byte off and nothing boots. A key that is
 * not degenerate with a signature of zeros boots (every other case here).
 * TRM 4.5.6.1.1: a degenerate key whose modulus is not larger than the
 * SHA-512 DigestInfo (512 bits here) is refused. TRM 4.5.6.2: not every
 * extension is required: ext_boot_info alone (no swrv, no debug), signed
 * with the degenerate key, boots.
 */
static void test_degenerate_key(void)
{
    const Comp c = { 1, 16, 2, MSRAM, sbl8, sizeof(sbl8) };
    const int kinds[] = { KEY_DEGENERATE, KEY_DEGENERATE_BAD,
                          KEY_DEGENERATE_SHORT, KEY_DEGENERATE };

    for (int i = 0; i < ARRAY_SIZE(kinds); i++) {
        g_autoptr(GByteArray) exts = g_byte_array_new();
        g_autoptr(GByteArray) img = NULL;
        g_autofree char *path = NULL;
        bool only_ebi = i == ARRAY_SIZE(kinds) - 1;

        if (!only_ebi) {
            other_ti_exts(exts, true);
        }
        ext_boot_info(exts, oid_ext_boot_info, sizeof(oid_ext_boot_info),
                      &c, 1);
        if (!only_ebi) {
            other_ti_exts(exts, false);
        }
        img = certificate_key(exts, kinds[i]);
        g_byte_array_append(img, sbl8, sizeof(sbl8));
        path = write_image(img);
        if (kinds[i] == KEY_DEGENERATE) {
            QTestState *qts = boot(path, "");

            g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
            g_assert_cmphex(qtest_readl(qts, MSRAM + 4), ==, 0x44332211);
            g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 1);
            qtest_quit(qts);
        } else if (kinds[i] == KEY_DEGENERATE_SHORT) {
            check_refused(path, "not larger than the SHA-512 DigestInfo");
        } else {
            check_refused(path, "degenerate RSA key");
        }
        unlink(path);
    }
}

/*
 * TRM 4.5.4.2, 4.5.2, 4.5.5: Image Integrity
 * 1.3.6.1.4.1.294.1.2 carries a SHA type and the SHA of the boot image: a
 * Boot Info (.1) image signed with the degenerate key whose .2 holds the
 * blob's SHA-512, or its SHA-256, boots and the blob lands at load_addr;
 * one blob byte changed after hashing and nothing boots. With a key that
 * is not degenerate a GP ROM does not check (4.5.2, 4.5.5): the changed
 * image boots, changed byte and all.
 */
static void test_image_integrity(void)
{
    static const struct {
        GChecksumType type;
        uint8_t leaf;           /* 2.16.840.1.101.3.4.2.<leaf> */
        gsize len;
        bool corrupt;
        int kind;
    } cases[] = {
        { G_CHECKSUM_SHA512, 3, 64, false, KEY_DEGENERATE },
        { G_CHECKSUM_SHA256, 1, 32, false, KEY_DEGENERATE },
        { G_CHECKSUM_SHA512, 3, 64, true, KEY_DEGENERATE },
        { G_CHECKSUM_SHA512, 3, 64, true, KEY_PLAIN },
    };
    uint8_t blob[16], want[16], got[16];

    for (int i = 0; i < sizeof(blob); i++) {
        blob[i] = 0x60 + i;
    }
    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        uint8_t oid[] = { 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
                          cases[i].leaf };
        g_autoptr(GByteArray) exts = g_byte_array_new();
        g_autoptr(GByteArray) s = g_byte_array_new();
        g_autoptr(GByteArray) v = g_byte_array_new();
        g_autoptr(GByteArray) img = NULL;
        g_autofree char *path = NULL;
        GChecksum *ck = g_checksum_new(cases[i].type);
        uint8_t h[64];
        gsize hl = sizeof(h);

        g_checksum_update(ck, blob, sizeof(blob));
        g_checksum_get_digest(ck, h, &hl);
        g_checksum_free(ck);
        g_assert_cmpuint(hl, ==, cases[i].len);
        der(s, 0x06, oid, sizeof(oid));
        der(s, 0x04, h, hl);
        der_seq(v, s);

        boot_info(exts, 1, 0x10, 0, MSRAM + 0x2000, sizeof(blob));
        ext(exts, oid_image_integ, sizeof(oid_image_integ), v->data, v->len);
        other_ti_exts(exts, true);
        img = certificate_key(exts, cases[i].kind);
        g_byte_array_append(img, blob, sizeof(blob));
        memcpy(want, blob, sizeof(want));
        if (cases[i].corrupt) {
            img->data[img->len - 1] ^= 0x80;
            want[sizeof(want) - 1] ^= 0x80;
        }
        path = write_image(img);
        if (!cases[i].corrupt || cases[i].kind == KEY_PLAIN) {
            QTestState *qts = boot(path, "");

            qtest_memread(qts, MSRAM + 0x2000, got, sizeof(got));
            g_assert_cmpmem(got, sizeof(got), want, sizeof(want));
            qtest_quit(qts);
        } else {
            check_refused(path, "Image Integrity (1.3.6.1.4.1.294.1.2)");
        }
        unlink(path);
    }
}

/*
 * (TRM 4.1.3, 4.2.2, 4.5.1,
 * 4.5.2, 4.5.3, 4.5.5.2, 4.5.5.3, 4.5.7): an RFC 5280 certificate with
 * TI's extensions in tbsCertificate's extensions, a decoy under another
 * enterprise number, then TI's four components back to back. The
 * certificate's size is its outer SEQUENCE (the signature included), each
 * component's size its compSize: the SBL (compType 1) lands at its
 * destAddr in MCU_MSRAM0, exactly compSize bytes, and reads as the R5
 * (little-endian) sees the bytes; the SBL load section (compType 0x11)
 * lands at its own destAddr; TIFS and its data (2, 0x12) go to the SMS,
 * not to MCU RAM. The ROM's boot data counts four components.
 */
static void test_image(void)
{
    uint8_t sbl[64], tifs[48], tifs_data[16] = { 0 }, dm[32], got[64];
    const Comp c[] = {
        { 0x01, 16, 2, MSRAM, sbl, sizeof(sbl) },
        { 0x02, 0, 0, 0x00040000, tifs, sizeof(tifs) },
        { 0x12, 0, 0, 0x00066800, tifs_data, sizeof(tifs_data) },
        { 0x11, 16, 0, 0x41c80000, dm, sizeof(dm) },
    };
    g_autofree char *path = NULL;
    QTestState *qts;
    char magic[8] = { 0 };

    for (int i = 0; i < sizeof(sbl); i++) {
        sbl[i] = 0x10 + i;
    }
    memset(tifs, 0x77, sizeof(tifs));
    for (int i = 0; i < sizeof(dm); i++) {
        dm[i] = 0xd0 ^ i;
    }
    path = tiboot3(c, ARRAY_SIZE(c), true);
    qts = boot(path, "");
    unlink(path);

    qtest_memread(qts, MSRAM, got, sizeof(sbl));
    g_assert_cmpmem(got, sizeof(sbl), sbl, sizeof(sbl));
    g_assert_cmphex(qtest_readl(qts, MSRAM), ==, (uint32_t)ldl_le_p(sbl));
    g_assert_cmphex(qtest_readl(qts, MSRAM + sizeof(sbl)), ==, 0);
    qtest_memread(qts, 0x41c80000, got, sizeof(dm));
    g_assert_cmpmem(got, sizeof(dm), dm, sizeof(dm));
    g_assert_cmphex(qtest_readl(qts, 0x41c80000 + sizeof(dm)), ==, 0);
    qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
    g_assert_cmpstr(magic, ==, "EXTBOOT");
    g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 4);
    g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 4.7.3 Table 4-84, 4.5.5.6: 0x41C00000-
 * 0x41CBFFFF is the only memory for the boot image; the ROM's upper
 * MSRAM, BTCM, ATCM and MSMC are not. An SBL that ends at 0x41CC0000
 * boots; one that starts or runs past it, or sits in a TCM or MSMC, and
 * an SBL load section in the ROM's part are refused.
 */
static void test_boot_image_range(void)
{
    static const uint32_t bad[] = {
        ROM_LOAD_END, ROM_LOAD_END - 4, 0x41010000, 0x41000000, 0x70000000,
        MSRAM - 8,
    };
    uint8_t blob[8];
    char *path;
    QTestState *qts;

    memcpy(blob, sbl8, sizeof(blob));
    path = tiboot3_sbl(ROM_LOAD_END - 8, 0, blob, sizeof(blob));
    qts = boot(path, "");
    g_assert_cmphex(qtest_readl(qts, ROM_LOAD_END - 8), ==, 0xeafffffe);
    g_assert_cmphex(qtest_readl(qts, ROM_LOAD_END - 4), ==, 0x44332211);
    qtest_quit(qts);
    unlink(path);
    g_free(path);

    for (int i = 0; i < ARRAY_SIZE(bad); i++) {
        g_test_message("SBL at 0x%08x", bad[i]);
        path = tiboot3_sbl(bad[i], 0, blob, sizeof(blob));
        check_refused(path, "is not inside MCU_MSRAM0 0x41c00000-0x41cbffff");
        unlink(path);
        g_free(path);
    }
    {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, blob, sizeof(blob) },
            { 0x11, 16, 0, 0x41cf0000, blob, sizeof(blob) },
        };

        path = tiboot3(c, ARRAY_SIZE(c), false);
        check_refused(path, "an SBL load section at 0x41cf0000");
        unlink(path);
        g_free(path);
    }
}

/*
 * TRM 4.5.4.1 Tables 4-74, 4-75: an image with only the
 * Boot Info extension: the blob behind the certificate, image_size bytes,
 * at load_addr, a primary boot image (cert_type 1) for the MCU (boot_core
 * 0x10). A firmware image (2) or one for the DMSC (0x00 firmware, 0x08
 * certificate) or the reserved core 0x20 is not run by the MCU; an image
 * with neither Boot Info nor ext_boot_info has no length, nothing boots.
 */
static void test_boot_info(void)
{
    static const struct {
        uint32_t type, core, size_field;
        const char *msg;
    } bad[] = {
        { 2, 0x10, 16, "cert_type 2 is not a primary boot image" },
        { 1, 0x00, 16, "boot_core 0x0 is not the MCU" },
        { 1, 0x08, 16, "boot_core 0x8 is not the MCU" },
        { 1, 0x20, 16, "boot_core 0x20 is not the MCU" },
        { 1, 0x10, 17, "the image runs past the file" },
    };
    uint8_t blob[16], got[16];
    g_autofree char *path = NULL;
    QTestState *qts;

    for (int i = 0; i < sizeof(blob); i++) {
        blob[i] = 0xa0 + i;
    }
    path = legacy(1, 0x10, 0, MSRAM + 0x1000, blob, sizeof(blob),
                  sizeof(blob));
    qts = boot(path, "");
    unlink(path);
    qtest_memread(qts, MSRAM + 0x1000, got, sizeof(got));
    g_assert_cmpmem(got, sizeof(got), blob, sizeof(blob));
    g_assert_cmphex(qtest_readl(qts, MSRAM + 0x1000 + sizeof(blob)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 0);
    qtest_quit(qts);

    for (int i = 0; i < ARRAY_SIZE(bad); i++) {
        g_autofree char *p = legacy(bad[i].type, bad[i].core, 0, MSRAM, blob,
                                    sizeof(blob), bad[i].size_field);

        check_refused(p, bad[i].msg);
        unlink(p);
    }
    {
        g_autoptr(GByteArray) exts = g_byte_array_new();
        g_autoptr(GByteArray) img = NULL;
        g_autofree char *p = NULL;

        other_ti_exts(exts, true);
        img = certificate(exts);
        g_byte_array_append(img, blob, sizeof(blob));
        p = write_image(img);
        check_refused(p, "neither ext_boot_info");
        unlink(p);
    }
}

/*
 * TRM 4.5.5, 4.5.5.3: ext_boot_info takes up to 5
 * components: an image with 5 boots and the ROM's boot data counts 5, one
 * with 6 is refused; component 1 must be the SBL (an image with SYS-FW
 * first is refused even though an SBL follows); a compType other than
 * 0x1, 0x2, 0x3, 0x11, 0x12 is rejected.
 */
static void test_comp_rules(void)
{
    static const uint32_t bad_types[] = { 0x0, 0x4, 0x10, 0x13, 0x21 };
    uint8_t sbl[16], tifs[16] = { 0x77 }, d[16];
    char *path;
    QTestState *qts;

    memcpy(sbl, sbl8, sizeof(sbl8));
    memset(sbl + 8, 0x5b, 8);
    for (int i = 0; i < sizeof(d); i++) {
        d[i] = 0xc0 + i;
    }
    {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
            { 0x02, 0, 0, 0x00040000, tifs, sizeof(tifs) },
            { 0x12, 0, 0, 0x00066800, tifs, sizeof(tifs) },
            { 0x11, 16, 0, 0x41c80000, d, sizeof(d) },
            { 0x11, 16, 0, 0x41c90000, d, sizeof(d) },
        };
        uint8_t got[16];

        path = tiboot3(c, ARRAY_SIZE(c), false);
        qts = boot(path, "");
        unlink(path);
        g_free(path);
        qtest_memread(qts, 0x41c90000, got, sizeof(got));
        g_assert_cmpmem(got, sizeof(got), d, sizeof(d));
        g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 5);
        qtest_quit(qts);
    }
    {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
            { 0x02, 0, 0, 0x00040000, tifs, sizeof(tifs) },
            { 0x12, 0, 0, 0x00066800, tifs, sizeof(tifs) },
            { 0x11, 16, 0, 0x41c80000, d, sizeof(d) },
            { 0x11, 16, 0, 0x41c90000, d, sizeof(d) },
            { 0x11, 16, 0, 0x41ca0000, d, sizeof(d) },
        };

        path = tiboot3(c, ARRAY_SIZE(c), false);
        check_refused(path, "numComp 6: the ROM takes up to 5 components");
        unlink(path);
        g_free(path);
    }
    {
        const Comp c[] = {
            { 0x02, 0, 0, 0x00040000, tifs, sizeof(tifs) },
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
        };

        path = tiboot3(c, ARRAY_SIZE(c), false);
        check_refused(path, "component 1 has compType 0x2, not the SBL");
        unlink(path);
        g_free(path);
    }
    for (int i = 0; i < ARRAY_SIZE(bad_types); i++) {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
            { bad_types[i], 0, 0, 0x41c80000, d, sizeof(d) },
        };
        g_autofree char *msg =
            g_strdup_printf("component 2 has compType 0x%x, not one the ROM"
                            " supports", bad_types[i]);

        path = tiboot3(c, ARRAY_SIZE(c), false);
        check_refused(path, msg);
        unlink(path);
        g_free(path);
    }
}

/*
 * TRM 4.5.5, 4.5.5.5, 4.5.5.7: fixed component order, SBL
 * first and SYS-FW (compType 0x2), when present, second: an image with the
 * TIFS board configuration (0x12) before SYS-FW is refused; one without
 * SYS-FW (component 2 optional) boots with its load sections.
 * TRM 4.5.1: an image without the X.509 certificate is refused by the
 * stand-in (TI calls the certificate optional; without it the image has
 * no size, see the docs row).
 */
static void test_comp_order(void)
{
    uint8_t sbl[16], tifs[16] = { 0x77 }, d[16], got[16];
    g_autoptr(GByteArray) raw = g_byte_array_new();
    char *path;
    QTestState *qts;

    memcpy(sbl, sbl8, sizeof(sbl8));
    memset(sbl + 8, 0x6c, 8);
    for (int i = 0; i < sizeof(d); i++) {
        d[i] = 0xa0 + i;
    }
    {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
            { 0x12, 0, 0, 0x00066800, tifs, sizeof(tifs) },
            { 0x02, 0, 0, 0x00040000, tifs, sizeof(tifs) },
        };

        path = tiboot3(c, ARRAY_SIZE(c), false);
        check_refused(path, "component 3 has compType 0x2 (SYS-FW), which"
                      " the ROM takes only as component 2");
        unlink(path);
        g_free(path);
    }
    {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
            { 0x11, 16, 0, 0x41c80000, d, sizeof(d) },
            { 0x12, 0, 0, 0x00066800, tifs, sizeof(tifs) },
        };

        path = tiboot3(c, ARRAY_SIZE(c), false);
        qts = boot(path, "");
        unlink(path);
        g_free(path);
        qtest_memread(qts, MSRAM, got, sizeof(got));
        g_assert_cmpmem(got, sizeof(got), sbl, sizeof(sbl));
        qtest_memread(qts, 0x41c80000, got, sizeof(got));
        g_assert_cmpmem(got, sizeof(got), d, sizeof(d));
        g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 3);
        qtest_quit(qts);
    }
    g_byte_array_append(raw, sbl, sizeof(sbl));
    path = write_image(raw);
    check_refused(path, "no X.509 certificate at its start");
    unlink(path);
    g_free(path);
}

/*
 * TRM 4.5.5, 4.5.5.6: an SBL memory load section
 * (0x11) is loaded only when it does not overlap the SBL: one inside the
 * SBL's bytes is not loaded and the SBL reads intact, one that starts
 * right behind the SBL's last byte is loaded.
 */
static void test_load_overlap(void)
{
    uint8_t sbl[64], d1[16], d2[16], got[64];
    g_autofree char *path = NULL;
    QTestState *qts;

    for (int i = 0; i < sizeof(sbl); i++) {
        sbl[i] = 0x40 + i;
    }
    memset(d1, 0xee, sizeof(d1));
    memset(d2, 0x33, sizeof(d2));
    {
        const Comp c[] = {
            { 0x01, 16, 0, MSRAM, sbl, sizeof(sbl) },
            /* 0x38-0x47: its first 8 bytes over the SBL's last 8 */
            { 0x11, 16, 0, MSRAM + 0x38, d1, sizeof(d1) },
            /* 0x40-0x4f: right behind the SBL */
            { 0x11, 16, 0, MSRAM + sizeof(sbl), d2, sizeof(d2) },
        };

        path = tiboot3(c, ARRAY_SIZE(c), false);
        qts = boot(path, "");
        unlink(path);
    }
    qtest_memread(qts, MSRAM, got, sizeof(sbl));
    g_assert_cmpmem(got, sizeof(sbl), sbl, sizeof(sbl));
    qtest_memread(qts, MSRAM + sizeof(sbl), got, sizeof(d2));
    g_assert_cmpmem(got, sizeof(d2), d2, sizeof(d2));
    g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 3);
    qtest_quit(qts);
}

/*
 * TRM 4.5.5: with ext_boot_info present the ROM takes the
 * combined-image flow and skips Boot Info: an image carrying both (Boot
 * Info pointing at MSRAM + 0x1000) places the ext_boot_info SBL at its
 * destAddr, writes the extended boot data and leaves MSRAM + 0x1000 empty.
 */
static void test_both_formats(void)
{
    const Comp c = { 0x01, 16, 0, MSRAM, sbl8, sizeof(sbl8) };
    g_autoptr(GByteArray) exts = g_byte_array_new();
    g_autoptr(GByteArray) img = NULL;
    g_autofree char *path = NULL;
    QTestState *qts;
    char magic[8] = { 0 };

    boot_info(exts, 1, 0x10, 0, MSRAM + 0x1000, sizeof(sbl8));
    other_ti_exts(exts, true);
    ext_boot_info(exts, oid_ext_boot_info, sizeof(oid_ext_boot_info), &c, 1);
    other_ti_exts(exts, false);
    img = certificate(exts);
    g_byte_array_append(img, sbl8, sizeof(sbl8));
    path = write_image(img);
    qts = boot(path, "");
    unlink(path);
    g_assert_cmphex(qtest_readl(qts, MSRAM), ==, (uint32_t)ldl_le_p(sbl8));
    g_assert_cmphex(qtest_readl(qts, MSRAM + 4), ==,
                    (uint32_t)ldl_le_p(sbl8 + 4));
    g_assert_cmphex(qtest_readl(qts, MSRAM + 0x1000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MSRAM + 0x1004), ==, 0);
    qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
    g_assert_cmpstr(magic, ==, "EXTBOOT");
    g_assert_cmpuint(qtest_readl(qts, ROM_EXTBOOT_DATA + 8), ==, 1);
    qtest_quit(qts);
}

/*
 * TRM 4.5.5: with ext_boot_info in the certificate the
 * ROM takes the combined-image flow and skips Boot Info and Image
 * Integrity (1.3.6.1.4.1.294.1.2). A GP image signed with the degenerate
 * RSA key (so the ROM checks what it uses) whose .2 holds a SHA-512 of
 * zeros, wrong for every byte of the file: with .9 it boots from .9 (the
 * SBL at its destAddr, the ROM's "EXTBOOT" data, Boot Info's load_addr
 * left empty); the same .1 and .2 without .9 are checked and refused.
 */
static void test_both_formats_integ(void)
{
    static const uint8_t sha512[] = {       /* 2.16.840.1.101.3.4.2.3 */
        0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x03
    };
    static const uint8_t zeros[64];
    const Comp c = { 0x01, 16, 0, MSRAM, sbl8, sizeof(sbl8) };

    for (int with_ext = 1; with_ext >= 0; with_ext--) {
        g_autoptr(GByteArray) exts = g_byte_array_new();
        g_autoptr(GByteArray) s = g_byte_array_new();
        g_autoptr(GByteArray) v = g_byte_array_new();
        g_autoptr(GByteArray) img = NULL;
        g_autofree char *path = NULL;

        der(s, 0x06, sha512, sizeof(sha512));
        der(s, 0x04, zeros, sizeof(zeros));
        der_seq(v, s);
        boot_info(exts, 1, 0x10, 0, MSRAM + 0x1000, sizeof(sbl8));
        ext(exts, oid_image_integ, sizeof(oid_image_integ), v->data, v->len);
        other_ti_exts(exts, true);
        if (with_ext) {
            ext_boot_info(exts, oid_ext_boot_info, sizeof(oid_ext_boot_info),
                          &c, 1);
        }
        other_ti_exts(exts, false);
        img = certificate_key(exts, KEY_DEGENERATE);
        g_byte_array_append(img, sbl8, sizeof(sbl8));
        path = write_image(img);
        g_test_message("ext_boot_info %d, wrong Image Integrity SHA", with_ext);
        if (with_ext) {
            QTestState *qts = boot(path, "");
            char magic[8] = { 0 };

            g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                            (uint32_t)ldl_le_p(sbl8));
            g_assert_cmphex(qtest_readl(qts, MSRAM + 4), ==,
                            (uint32_t)ldl_le_p(sbl8 + 4));
            g_assert_cmphex(qtest_readl(qts, MSRAM + 0x1000), ==, 0);
            qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
            g_assert_cmpstr(magic, ==, "EXTBOOT");
            qtest_quit(qts);
        } else {
            check_refused(path, "Image Integrity (1.3.6.1.4.1.294.1.2)");
        }
        unlink(path);
    }
}

/*
 * TRM 4.1.3, 4.2.2, 4.2.3,
 * 4.6.3.2: the ROM copies the image to on-chip RAM (not XIP) and
 * releases MCU R5FSS0 core 0 (CPU-ID 0) at it, in Arm state (compOpts 2:
 * TI's own value, split, Arm): the SBL runs and writes its marker.
 */
static void test_r5_start(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),   /* r0 = R5_RESULT */
        A_MOVW(1, 0x05a1), A_STR(1, 0, 0),      /* [r0] = 0x5a1 */
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;

    prog_bytes(prog, ARRAY_SIZE(prog), sbl);
    path = tiboot3_sbl(MSRAM, 2, sbl, sizeof(sbl));
    qts = boot(path, " -accel tcg");
    unlink(path);
    g_assert_true(wait_word(qts, R5_RESULT, 0x5a1));
    qtest_quit(qts);
}

/*
 * TRM 4.5.4.1 Tables 4-76, 4-77: core_opts bit 0 starts the
 * MCU in Thumb state. Thumb code (ldr r1, [pc, #4]; movs r0, #0x5a;
 * str r0, [r1]; b .; .word R5_RESULT) writes its marker only when the
 * core starts in Thumb state; as Arm code it writes nothing. Boot Info
 * image, then the same through ext_boot_info's compOpts.
 */
static void test_r5_thumb(void)
{
    static const uint8_t thumb[12] = {
        0x01, 0x49, 0x5a, 0x20, 0x08, 0x60, 0xfe, 0xe7,
        0x00, 0x01, 0xc0, 0x41,
    };

    for (int i = 0; i < 2; i++) {
        g_autofree char *path = i ?
            tiboot3_sbl(MSRAM, 1, thumb, sizeof(thumb)) :
            legacy(1, 0x10, 1, MSRAM, thumb, sizeof(thumb), sizeof(thumb));
        QTestState *qts = boot(path, " -accel tcg");

        unlink(path);
        g_assert_true(wait_word(qts, R5_RESULT, 0x5a));
        qtest_quit(qts);
    }
}

/*
 * TRM 4.2.3: the MCU ROM runs at power-on only; after a reset
 * the MCU starts at the SBL already loaded. The SBL counts its starts at
 * R5_RESULT; the test sets the count to 0x10, resets the system, and the
 * SBL runs again (0x11, or 1 if the RAM was cleared on the way).
 */
static void test_warm_reset(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),   /* r0 = R5_RESULT */
        A_LDR(1, 0, 0), A_ADD1(1), A_STR(1, 0, 0),
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    QTestState *qts;
    gint64 end;
    uint32_t v;

    prog_bytes(prog, ARRAY_SIZE(prog), sbl);
    path = tiboot3_sbl(MSRAM, 0, sbl, sizeof(sbl));
    qts = boot(path, " -accel tcg");
    unlink(path);
    g_assert_true(wait_word(qts, R5_RESULT, 1));
    qtest_writel(qts, R5_RESULT, 0x10);
    qtest_system_reset(qts);
    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while ((v = qtest_readl(qts, R5_RESULT)) == 0x10 &&
           g_get_monotonic_time() < end) {
        g_usleep(10 * 1000);
    }
    g_test_message("count after the reset: 0x%x", v);
    g_assert_true(v == 0x11 || v == 1);
    g_assert_cmphex(qtest_readl(qts, MSRAM), ==, prog[0]);
    qtest_quit(qts);
}

/*
 * TRM 4.7.1, 4.7.2 Table 4-82, 4.7.3: MCU_MSRAM0 is
 * 1 MB of RAM at 0x41C00000, its first 768 KB free for the SBL.
 */
static void test_msram(void)
{
    static const uint32_t at[] = {
        0, 0xbfffc, 0xc0000, MSRAM_SIZE - 4,
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(at); i++) {
        uint32_t v = 0x5a5a0000 | i;

        qtest_writel(qts, MSRAM + at[i], v);
        g_assert_cmphex(qtest_readl(qts, MSRAM + at[i]), ==, v);
    }
    qtest_quit(qts);
}

/*
 * TRM 4.5.4.1 Tables 4-76, 4-77: Boot Info core_opts bit 1
 * Split: 0 starts the MCU R5FSS0 pair in lockstep, 1 split. On a part
 * fused lockstep-capable (r5-lockstep=mcu) CLSTR0_CFG reads LOCKSTEP_EN
 * with LOCKSTEP as the image asks; on a split-only part (the default)
 * the image cannot ask lockstep. Either way the image boots.
 */
static void test_core_opts_split(void)
{
    static const struct {
        uint32_t opts;
        const char *fuse;
        uint32_t cfg;
    } c[] = {
        { 0, ",r5-lockstep=mcu", CLSTR_LOCKSTEP },
        { 2, ",r5-lockstep=mcu", CLSTR_SPLIT_EN },
        { 0, "", 0 },
        { 2, "", 0 },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *path = legacy(1, 0x10, c[i].opts, MSRAM, sbl8,
                                       sizeof(sbl8), sizeof(sbl8));
        QTestState *qts = boot(path, c[i].fuse);

        g_test_message("core_opts %u%s", c[i].opts, c[i].fuse);
        unlink(path);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
        g_assert_cmphex(qtest_readl(qts, MCU_CLSTR0_CFG), ==, c[i].cfg);
        qtest_quit(qts);
    }
}

/*
 * TRM 4.3.3 Table 4-12: in No-boot/Dev-boot (MCU Only 0,
 * primary B 1, A 111) BOOTMODE[6] = 1 forces the MCU R5 pair split, 0
 * leaves it to the eFuse (lockstep on a lockstep-capable part). The same
 * pin in another mode (UART, B 0, A 111: [6] is its own config bit) does
 * not touch the cluster; BOOTMODE[4] (Dev boot 0, No boot 1) neither.
 */
static void test_dev_boot_split(void)
{
    static const struct {
        uint32_t main;
        uint32_t cfg;
    } c[] = {
        { 0x01, CLSTR_LOCKSTEP }, { 0x41, CLSTR_SPLIT_EN },
        { 0x11, CLSTR_LOCKSTEP }, { 0x51, CLSTR_SPLIT_EN },
        { 0x40, CLSTR_LOCKSTEP },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = qtest_initf("-machine j784s4-evm,r5-lockstep=mcu,"
                                      "mcu-bootmode=0x38,main-bootmode=0x%x",
                                      c[i].main);

        g_test_message("BOOTMODE 0x%02x", c[i].main);
        g_assert_cmphex(qtest_readl(qts, MCU_CLSTR0_CFG), ==, c[i].cfg);
        qtest_quit(qts);
    }
}

/*
 * TRM 4.3.3 Table 4-12: No boot (MCU Only 0, primary B 1, A 111,
 * BOOTMODE[4] = 1) bypasses both ROMs with minimal setup and no PLL
 * locked: MCU PLL0 and MAIN PLL0 read their workbook reset (CTRL
 * 80010011h, STAT.LOCK 0, MAIN PLL0 HSDIV6 0). Dev boot (BOOTMODE[4] = 0)
 * and a boot mode with the same bit (UART, B 0) have them running.
 */
#define MCU_PLL0_CTRL       0x40d00020
#define MCU_PLL0_STAT       0x40d00024
#define MAIN_PLL0_CTRL      0x00680020
#define MAIN_PLL0_STAT      0x00680024
#define MAIN_PLL0_HSDIV6    0x00680098
#define PLL_CTRL_RESET      0x80010011

static void test_no_boot_pll(void)
{
    static const struct {
        uint32_t main;
        bool no_boot;
    } c[] = {
        { 0x11, true }, { 0x51, true }, { 0x01, false }, { 0x10, false },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = qtest_initf("-machine j784s4-evm,"
                                      "mcu-bootmode=0x38,main-bootmode=0x%x",
                                      c[i].main);

        g_test_message("BOOTMODE 0x%02x", c[i].main);
        qtest_clock_step(qts, 1000000);     /* past any lock window */
        if (c[i].no_boot) {
            g_assert_cmphex(qtest_readl(qts, MCU_PLL0_CTRL), ==,
                            PLL_CTRL_RESET);
            g_assert_cmphex(qtest_readl(qts, MAIN_PLL0_CTRL), ==,
                            PLL_CTRL_RESET);
            g_assert_cmphex(qtest_readl(qts, MCU_PLL0_STAT) & 1, ==, 0);
            g_assert_cmphex(qtest_readl(qts, MAIN_PLL0_STAT) & 1, ==, 0);
            g_assert_cmphex(qtest_readl(qts, MAIN_PLL0_HSDIV6), ==, 0);
        } else {
            g_assert_cmphex(qtest_readl(qts, MCU_PLL0_CTRL) & 0x8000, ==,
                            0x8000);
            g_assert_cmphex(qtest_readl(qts, MAIN_PLL0_CTRL) & 0x8000, ==,
                            0x8000);
            g_assert_cmphex(qtest_readl(qts, MCU_PLL0_STAT) & 1, ==, 1);
            g_assert_cmphex(qtest_readl(qts, MAIN_PLL0_STAT) & 1, ==, 1);
            g_assert_cmphex(qtest_readl(qts, MAIN_PLL0_HSDIV6), ==, 0x8004);
        }
        qtest_quit(qts);
    }
}

/*
 * TRM 4.2.3 Figure 4-3: the SMS ROM configures PLLCTRL and locks the MCU
 * PLL; TRM 4.3.3: No boot locks none. WKUP_PLLCTRL0's and PLLCTRL0's
 * PLLSTAT.LOCK follow MCU PLL0 and MAIN PLL0: clear in No boot, set in
 * Dev boot and a ROM boot mode; in No boot, enabling MCU PLL0 as a
 * debugger would sets WKUP_PLLCTRL0's lock once the PLL has locked.
 */
#define WKUP_PLLCTRL0_PLLCTL    0x42010100
#define WKUP_PLLCTRL0_PLLSTAT   0x4201013c
#define PLLCTRL0_PLLSTAT        0x0041013c
#define PLLSTAT_LOCK            0x2
#define MCU_PLL0_KICK0          0x40d00010
#define MCU_PLL0_KICK1          0x40d00014

static void test_no_boot_pllctrl(void)
{
    static const struct {
        uint32_t main;
        bool no_boot;
    } c[] = {
        { 0x11, true }, { 0x01, false }, { 0x10, false },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = qtest_initf("-machine j784s4-evm,"
                                      "mcu-bootmode=0x38,main-bootmode=0x%x",
                                      c[i].main);
        uint32_t lock = c[i].no_boot ? 0 : PLLSTAT_LOCK;

        g_test_message("BOOTMODE 0x%02x", c[i].main);
        qtest_clock_step(qts, 1000000);
        g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0_PLLCTL), ==, 0x20);
        g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0_PLLSTAT) &
                        PLLSTAT_LOCK, ==, lock);
        g_assert_cmphex(qtest_readl(qts, PLLCTRL0_PLLSTAT) & PLLSTAT_LOCK,
                        ==, lock);
        if (c[i].no_boot) {
            /* the user's own PLL set-up: unlock, enable, wait for lock */
            qtest_writel(qts, MCU_PLL0_KICK0, 0x68ef3490);
            qtest_writel(qts, MCU_PLL0_KICK1, 0xd172bc5a);
            qtest_writel(qts, MCU_PLL0_CTRL,
                         qtest_readl(qts, MCU_PLL0_CTRL) | 0x8000);
            qtest_clock_step(qts, 1000000);     /* past the lock window */
            g_assert_cmphex(qtest_readl(qts, MCU_PLL0_STAT) & 1, ==, 1);
            g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0_PLLSTAT) &
                            PLLSTAT_LOCK, ==, PLLSTAT_LOCK);
            g_assert_cmphex(qtest_readl(qts, PLLCTRL0_PLLSTAT) &
                            PLLSTAT_LOCK, ==, 0);
        }
        qtest_quit(qts);
    }
}

/*
 * TRM 4.3.3 Table 4-12: in No-boot/Dev-boot BOOTMODE[5]
 * gives the MCU R5 Arm (0) or Thumb (1) reset vectors (SCTLR.TE, the
 * R5's TEINIT: the reset exception is taken in that state). MCU R5FSS0
 * core 0 as a debugger finds it (mcu-r5f=on, halted with -S right after
 * the power-on reset): CPSR.T (bit 5, the monitor's PSR line) follows
 * the pin; in a boot mode (UART, B 0) the same pin leaves it Arm.
 */
static void test_dev_boot_thumb(void)
{
    static const struct {
        uint32_t main;
        bool thumb;
    } c[] = { { 0x21, true }, { 0x01, false }, { 0x20, false } };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *qts = qtest_initf("-machine j784s4-evm,mcu-r5f=on,"
                                      "mcu-bootmode=0x38,main-bootmode=0x%x "
                                      "-S", c[i].main);
        /*
         * "info registers <vcpu>": each qtest_hmp() runs in a new HMP
         * monitor, so a "cpu N" before it would be forgotten (CPU 0, an
         * A72, has no "PSR=" line).
         */
        g_autofree char *regs = qtest_hmp(qts, "info registers %d",
                                          R5_MCU0_CPU);
        const char *psr = strstr(regs, "PSR=");
        unsigned int v = 0;

        g_test_message("BOOTMODE 0x%02x: %s", c[i].main, psr ? psr : regs);
        g_assert_nonnull(psr);
        g_assert_cmpint(sscanf(psr, "PSR=%x", &v), ==, 1);
        g_assert_cmphex(v & 0x20, ==, c[i].thumb ? 0x20 : 0);
        qtest_quit(qts);
    }
}

#define MEDIUM_FLASH_SIZE   (64 * 1024 * 1024)  /* the EVM's two NORs */
#define MEDIUM_MT35X_SIZE   (128 * 1024 * 1024) /* a board's mt35xu01g */
#define MEDIUM_EMMC_BOOT    (4 * 1024 * 1024)   /* boot0, boot1, then user */
#define MEDIUM_EMMC_SIZE    (2 * MEDIUM_EMMC_BOOT + 1024 * 1024)

/* A sparse medium of @size with the image file @img at @at (none: NULL). */
static char *medium_file(const char *img, off_t at, off_t size)
{
    g_autofree gchar *data = NULL;
    gsize len = 0;
    char *path = NULL;
    int fd = g_file_open_tmp("j784s4-bootrom-medium-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, size), ==, 0);
    if (img) {
        g_assert_true(g_file_get_contents(img, &data, &len, NULL));
        g_assert_cmpint(pwrite(fd, data, len, at), ==, len);
    }
    close(fd);
    return path;
}

/*
 * TRM 4.3.5-4.3.8 Tables
 * 4-15, 4-17, 4-22, 4-27; 4.6.8: tiboot3=medium, the ROM takes its image
 * from offset 0 of the medium the pins select. OSPI: MCU_OSPI0, chip
 * select by BOOTMODE4 (no flash on CS 1: nothing boots), read in
 * 1S-1S-8S (/j784s4-bootrom/ospi-protocol), so OSPI0 carries the
 * mt35xu01g of a TDA4VP88 board, which takes 0x8B; QSPI with
 * BOOTMODE6 0 is port 1 (MCU_OSPI1), SPI with BOOTMODE6 0 port 0
 * (MCU_OSPI0); xSPI MCU_OSPI0; eMMC the enabled boot partition (boot0),
 * not the user area; UART with no host on it boots nothing (the
 * XMODEM cases are /j784s4-bootrom/uart-*).
 */
static void test_medium(void)
{
    static const struct {
        const char *name;
        uint32_t mcu, main;
        int where;          /* image on: 0 ospi0, 1 ospi1, 2 emmc boot0,
                               3 emmc user area */
        bool boots;
    } c[] = {
        { "ospi cs0", 0x08, 0x00, 0, true },
        { "ospi cs1", 0x08, 0x10, 0, false },
        { "ospi, image on ospi1", 0x08, 0x00, 1, false },
        { "qspi port 1", 0x10, 0x00, 1, true },
        { "qspi port 1, image on ospi0", 0x10, 0x00, 0, false },
        { "qspi port 1 cs1", 0x10, 0x10, 1, false },
        { "spi port 0", 0x30, 0x01, 0, true },
        { "spi port 0, image on ospi1", 0x30, 0x01, 1, false },
        { "xspi", 0x18, 0x00, 0, true },
        { "emmc boot0", 0x08, 0x01, 2, true },
        { "emmc, image in the user area", 0x08, 0x01, 3, false },
        { "uart", 0x38, 0x00, 0, false },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *f0 = medium_file(c[i].where == 0 ? img : NULL, 0,
                                          MEDIUM_MT35X_SIZE);
        g_autofree char *f1 = medium_file(c[i].where == 1 ? img : NULL, 0,
                                          MEDIUM_FLASH_SIZE);
        g_autofree char *fe = medium_file(c[i].where >= 2 ? img : NULL,
                                          c[i].where == 3 ?
                                          2 * MEDIUM_EMMC_BOOT : 0,
                                          MEDIUM_EMMC_SIZE);
        QTestState *qts;
        char magic[8] = { 0 };

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x,"
                          "ospi0-flash=mt35xu01g "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=mtd,index=1,format=raw,file=%s "
                          "-drive if=sd,index=0,format=raw,file=%s",
                          c[i].mcu, c[i].main, f0, f1, fe);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        qtest_quit(qts);
        unlink(f0);
        unlink(f1);
        unlink(fe);
    }
    unlink(img);
}

/*
 * TRM 4.4.9 Table 4-71 (eMMC: bootAck 1, bootAlt 1, the card's boot
 * operation) and 4.1.2 Table 4-1 (boot partition, falling back to the
 * file system): the ROM reads the partition EXT_CSD PARTITION_CONFIG
 * enables (-global emmc.boot-config: BOOT_ACK [6], BOOT_PARTITION_ENABLE
 * [5:3]), boot partition 1 or 2 or the user area from 0; with no
 * acknowledge or no partition enabled the boot operation fails, and with
 * no file system on the user area nothing boots.
 */
static void test_emmc_boot_op(void)
{
    static const struct {
        const char *name;
        unsigned cfg;
        off_t at;           /* the image's offset on the drive */
        bool boots;
    } c[] = {
        { "ack, boot partition 1", 0x48, 0, true },
        { "ack, boot partition 2", 0x50, MEDIUM_EMMC_BOOT, true },
        { "ack, boot partition 2, image in 1", 0x50, 0, false },
        { "ack, user area", 0x78, 2 * MEDIUM_EMMC_BOOT, true },
        { "ack, user area, image in boot partition 1", 0x78, 0, false },
        { "no ack, boot partition 1", 0x08, 0, false },
        { "ack, no partition enabled", 0x40, 0, false },
        { "nothing enabled", 0x00, 0, false },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *fe = medium_file(img, c[i].at, MEDIUM_EMMC_SIZE);
        QTestState *qts;
        char magic[8] = { 0 };

        g_test_message("%s: PARTITION_CONFIG 0x%02x", c[i].name, c[i].cfg);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x08,main-bootmode=0x01 "
                          "-global emmc.boot-config=%u "
                          "-drive if=sd,index=0,format=raw,file=%s",
                          c[i].cfg, fe);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        qtest_quit(qts);
        unlink(fe);
    }
    unlink(img);
}

/* Write @len bytes of @data at @at into the file @path. */
static void put_at(const char *path, const void *data, size_t len, off_t at)
{
    int fd = open(path, O_WRONLY);

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(pwrite(fd, data, len, at), ==, len);
    close(fd);
}

/* The file @img at @at of the file @path. */
static void put_file_at(const char *path, const char *img, off_t at)
{
    g_autofree gchar *data = NULL;
    gsize len;

    g_assert_true(g_file_get_contents(img, &data, &len, NULL));
    put_at(path, data, len, at);
}

#define ROM_PARAM_TABLE0    0x41cfdc00
#define ROM_PARAM_TABLE1    0x41cfde00
#define READ_INDEX          292     /* Table 4-67 Read Index */
#define RAW_INDEX           416     /* Table 4-71 RawIndex */
#define MEDIUM_SD_SIZE      (16 * 1024 * 1024)
/* an OTP key hash no test key matches (128 hex digits) */
#define SMPKH_ZERO  "00000000000000000000000000000000" "00000000000000000000000000000000" \
                    "00000000000000000000000000000000" "00000000000000000000000000000000"

/*
 * TRM 4.1.2 ("A backup mode is tried if primary boot mode fails"), 4.2.3
 * Figure 4-2, 4.4.5 Table 4-67, 4.4.6 Table 4-68, 4.4.9 Table 4-71 (Read
 * Addr 1 / Raw Offset 1, the "Backup read address": 0x400000, SPI
 * 0x4000; Read Index / RawIndex "Index to the active read address"),
 * 4.3.2.2 Table 4-9 and 4.3.2.4 Table 4-11 (the backup mode, BOOTMODE
 * 3:1, its port pin BOOTMODE 7), 4.7.2 Table 4-82 (the parameter table
 * index at 0x41CFDBFC): with tiboot3=medium, an image missing,
 * unparsable or refused at read address 0 makes the ROM read its
 * medium's read address 1, then the backup mode; the image it boots
 * runs (the SBL at MCU_MSRAM0, "EXTBOOT"), with the boot index 0 only
 * for the primary mode's read address 0 and the read address in the
 * active table's index field. Refusals never stop QEMU there; nothing
 * that boots leaves the R5 in reset.
 */
static void test_backup_boot(void)
{
    enum { NONE, GOOD, JUNK, BAD_HASH, PLAIN };
    static const struct {
        const char *name;
        const char *dev;    /* device-type */
        uint32_t mcu, main;
        int medium;         /* 0 ospi0, 1 ospi1, 2 emmc, 3 sd */
        int at0, at1;       /* what is at read address 0 and 1 */
        uint32_t addr1;
        int backup1;        /* on ospi1 at 0 (backup SPI port 1) */
        bool boots;
        uint32_t index;
        uint64_t field;     /* the read index field checked, 0: none */
        uint32_t read;
    } c[] = {
        { "ospi, 0 erased, image at 0x400000", "gp", 0x08, 0x00, 0,
          NONE, GOOD, 0x400000, NONE, true, 1,
          ROM_PARAM_TABLE0 + READ_INDEX, 1 },
        { "ospi, image at 0 and 0x400000", "gp", 0x08, 0x00, 0,
          GOOD, GOOD, 0x400000, NONE, true, 0,
          ROM_PARAM_TABLE0 + READ_INDEX, 0 },
        { "ospi, unparsable at 0", "gp", 0x08, 0x00, 0,
          JUNK, GOOD, 0x400000, NONE, true, 1,
          ROM_PARAM_TABLE0 + READ_INDEX, 1 },
        { "ospi, refused at 0 (degenerate key, SBL hash)", "gp", 0x08, 0x00,
          0, BAD_HASH, GOOD, 0x400000, NONE, true, 1,
          ROM_PARAM_TABLE0 + READ_INDEX, 1 },
        { "ospi, refused at both, backup none", "gp", 0x08, 0x00, 0,
          BAD_HASH, BAD_HASH, 0x400000, NONE, false, 0, 0, 0 },
        { "qspi port 1, image at 0x400000", "gp", 0x10, 0x00, 1,
          NONE, GOOD, 0x400000, NONE, true, 1,
          ROM_PARAM_TABLE0 + READ_INDEX, 1 },
        { "spi port 0, image at 0x4000", "gp", 0x30, 0x01, 0,
          NONE, GOOD, 0x4000, NONE, true, 1,
          ROM_PARAM_TABLE0 + READ_INDEX, 1 },
        { "spi port 0, image at 0x400000 only", "gp", 0x30, 0x01, 0,
          NONE, GOOD, 0x400000, NONE, false, 0, 0, 0 },
        { "xspi, image at 0x400000", "gp", 0x18, 0x00, 0,
          NONE, GOOD, 0x400000, NONE, true, 1, 0, 0 },
        { "mmc-sd raw port 1, image at 0", "gp", 0x00, 0x51, 3,
          GOOD, NONE, 0x400000, NONE, true, 0,
          ROM_PARAM_TABLE0 + RAW_INDEX, 0 },
        { "mmc-sd raw port 1, image at 0x400000", "gp", 0x00, 0x51, 3,
          JUNK, GOOD, 0x400000, NONE, true, 1,
          ROM_PARAM_TABLE0 + RAW_INDEX, 1 },
        { "mmc-sd raw port 0, eMMC user area at 0", "gp", 0x00, 0x11, 2,
          GOOD, NONE, 0x400000, NONE, true, 0,
          ROM_PARAM_TABLE0 + RAW_INDEX, 0 },
        { "mmc-sd file system mode: not read", "gp", 0x00, 0x41, 3,
          GOOD, NONE, 0x400000, NONE, false, 0, 0, 0 },
        { "ospi empty, backup spi port 1", "gp", 0x08, 0x8c, 0,
          NONE, NONE, 0x400000, GOOD, true, 1,
          ROM_PARAM_TABLE1 + READ_INDEX, 0 },
        { "ospi refused, backup spi port 1", "gp", 0x08, 0x8c, 0,
          BAD_HASH, JUNK, 0x400000, GOOD, true, 1,
          ROM_PARAM_TABLE1 + READ_INDEX, 0 },
        { "ospi empty, backup none (BOOTMODE 3:1 000)", "gp", 0x08, 0x80, 0,
          NONE, NONE, 0x400000, GOOD, false, 0, 0, 0 },
        { "emmc boot0 empty, backup spi port 1", "gp", 0x08, 0x8d, 2,
          NONE, NONE, 0x400000, GOOD, true, 1,
          ROM_PARAM_TABLE1 + READ_INDEX, 0 },
        { "hs-fs, refused at 0 and 0x400000", "hs-fs", 0x08, 0x00, 0,
          PLAIN, PLAIN, 0x400000, NONE, false, 0, 0, 0 },
        { "hs-se, refused at 0 and 0x400000 and backup",
          "hs-se,smpkh=" SMPKH_ZERO, 0x08,
          0x8c, 0, PLAIN, PLAIN, 0x400000, PLAIN, false, 0, 0, 0 },
    };
    static const uint8_t junk[16] = { 0x30, 0x82, 0xff, 0xff, 0x01 };
    g_autofree char *good = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    g_autofree char *bad = NULL;
    g_autofree gchar *img = NULL;
    gsize len;

    /* a degenerate-key image with its SBL's last byte flipped */
    cert_kind = KEY_DEGENERATE;
    bad = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    cert_kind = KEY_PLAIN;
    g_assert_true(g_file_get_contents(bad, &img, &len, NULL));
    img[len - 1] ^= 0xff;
    g_assert_true(g_file_set_contents(bad, img, len, NULL));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const char *files[] = { NULL, good, NULL, bad, good };
        char *f[4] = {
            medium_file(NULL, 0, MEDIUM_MT35X_SIZE),
            medium_file(NULL, 0, MEDIUM_FLASH_SIZE),
            medium_file(NULL, 0, MEDIUM_EMMC_SIZE),
            medium_file(NULL, 0, MEDIUM_SD_SIZE),
        };
        /* MMC/SD port 0: the eMMC user area, behind its boot partitions */
        off_t base = c[i].medium == 2 && c[i].main & 0x10 ?
                     2 * MEDIUM_EMMC_BOOT : 0;
        int what[2] = { c[i].at0, c[i].at1 };
        QTestState *qts;
        char magic[8] = { 0 };

        for (int k = 0; k < 2; k++) {
            off_t at = base + (k ? c[i].addr1 : 0);

            if (what[k] == JUNK) {
                put_at(f[c[i].medium], junk, sizeof(junk), at);
            } else if (what[k] != NONE) {
                put_file_at(f[c[i].medium], files[what[k]], at);
            }
        }
        if (c[i].backup1 != NONE) {
            put_file_at(f[1], files[c[i].backup1], 0);
        }
        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x %s",
                       c[i].name, c[i].mcu, c[i].main, c[i].dev);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x,"
                          "device-type=%s,ospi0-flash=mt35xu01g "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=mtd,index=1,format=raw,file=%s "
                          "-drive if=sd,index=0,format=raw,file=%s "
                          "-drive if=sd,index=1,format=raw,file=%s",
                          c[i].mcu, c[i].main, c[i].dev, f[0], f[1], f[2],
                          f[3]);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        g_assert_cmphex(qtest_readl(qts, MSRAM + 4), ==,
                        c[i].boots ? 0x44332211 : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, c[i].index);
        if (c[i].field) {
            g_assert_cmpuint(qtest_readl(qts, c[i].field), ==, c[i].read);
        }
        qtest_quit(qts);
        for (int k = 0; k < 4; k++) {
            unlink(f[k]);
            g_free(f[k]);
        }
    }
    unlink(good);
    unlink(bad);
}

/*
 * TRM SPRUJ52E 4.3.2.2 Table 4-9 (backup boot mode, BOOTMODE 3:1: 000
 * none, 001 USB, 010 reserved, 011 UART, 100 Ethernet, 101 MMC/SD, 110
 * SPI, 111 I2C), 4.3.2.1 Table 4-6 (MCU Only = 1: the backup mode comes
 * with the primary mode, BOOTMODE 3:1 not used), 4.4.1 Table 4-59 (the
 * peripheral ids) and 4.7.2 Table 4-82 (table 1, the backup mode's): an
 * OSPI image boots from the primary mode and the ROM's table 1 names the
 * backup mode the pins chose; none and reserved leave no table. BOOTMODE
 * 7 is the backup mode's one option (UART: the port, Table 4-50).
 */
static void test_backup_decode(void)
{
    static const struct {
        uint32_t mcu, main;
        uint16_t primary, backup;   /* Table 4-59 ids, 0: no table */
        int port;                   /* UART table Port, -1: not checked */
    } c[] = {
        { 0x08, 0x00, 85, 0, -1 },          /* 000 none */
        { 0x08, 0x02, 85, 70, -1 },         /* 001 USB (DFU) */
        { 0x08, 0x04, 85, 0, -1 },          /* 010 reserved */
        { 0x08, 0x06, 85, 60, 0 },          /* 011 UART, BOOTMODE 7 0 */
        { 0x08, 0x86, 85, 60, 1 },          /* 011 UART, BOOTMODE 7 1 */
        { 0x08, 0x08, 85, 20, -1 },         /* 100 Ethernet */
        { 0x08, 0x0a, 85, 100, -1 },        /* 101 MMC/SD */
        { 0x08, 0x0c, 85, 50, -1 },         /* 110 SPI */
        { 0x08, 0x0e, 85, 40, -1 },         /* 111 I2C */
        { 0x48, 0x0c, 85, 60, -1 },         /* MCU Only: OSPI, UART */
        { 0x70, 0x0f, 50, 60, -1 },         /* MCU Only: SPI (B 1), UART */
    };
    g_autofree char *good = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        char *f = medium_file(NULL, 0, MEDIUM_MT35X_SIZE);
        QTestState *qts;

        put_file_at(f, good, 0);
        g_test_message("MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].mcu,
                       c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x,"
                          "ospi0-flash=mt35xu01g "
                          "-drive if=mtd,index=0,format=raw,file=%s",
                          c[i].mcu, c[i].main, f);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
        g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 0);
        g_assert_cmpuint(qtest_readw(qts, ROM_PARAM_TABLE0 + 4), ==,
                         c[i].primary);
        g_assert_cmpuint(qtest_readw(qts, ROM_PARAM_TABLE1 + 4), ==,
                         c[i].backup);
        if (c[i].port >= 0) {
            g_assert_cmpuint(qtest_readl(qts, ROM_PARAM_TABLE1 + 264), ==,
                             c[i].port);
        }
        qtest_quit(qts);
        unlink(f);
        g_free(f);
    }
    unlink(good);
}

/* The first min(@len, @max) bytes of the file @img in a new file. */
static char *head_file(const char *img, gsize max)
{
    g_autofree gchar *data = NULL;
    gsize len = 0;
    char *path = NULL;
    int fd = g_file_open_tmp("j784s4-bootrom-eeprom-XXXXXX", &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert_true(g_file_get_contents(img, &data, &len, NULL));
    len = MIN(len, max);
    g_assert_cmpint(write(fd, data, len), ==, len);
    close(fd);
    return path;
}

/*
 * TRM 4.3.10 Table 4-35, 4.4.4
 * Table 4-66, 4.6.1: I2C boot (MCU_BOOTMODE A 110, B 0) reads the
 * EEPROM on MCU_I2C0 at 0x50, or 0x51 with BOOTMODE4 = 1 (MCU Only = 1:
 * always 0x50), from offset 0; an EEPROM at the other address is not
 * read. An image longer than 64 KB goes on at EEPROM offset 0 at the same
 * bus address: the SBL byte at image offset 0x10000 is the certificate's
 * first byte (0x30), not the image's.
 */
static void test_i2c_boot(void)
{
    static const struct {
        const char *name;
        uint32_t mcu, main, ee_addr;
        bool boots;
    } c[] = {
        { "0x50", 0x30, 0x00, 0x50, true },
        { "BOOTMODE4 1, EEPROM at 0x50", 0x30, 0x10, 0x50, false },
        { "BOOTMODE4 1, EEPROM at 0x51", 0x30, 0x10, 0x51, true },
        { "BOOTMODE4 0, EEPROM at 0x51", 0x30, 0x00, 0x51, false },
        { "MCU only, BOOTMODE4 1, EEPROM at 0x50", 0x70, 0x10, 0x50, true },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    g_autofree uint8_t *big = g_malloc(0x10100);
    g_autofree char *bimg = NULL;
    g_autofree char *bee = NULL;
    g_autofree gchar *bdata = NULL;
    gsize blen = 0, cert;
    QTestState *qts;

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        char magic[8] = { 0 };

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x,"
                          "i2c-boot-eeprom=%s,i2c-boot-eeprom-addr=%u",
                          c[i].mcu, c[i].main, img, c[i].ee_addr);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        qtest_quit(qts);
    }

    /* 64 KB wrap: an SBL of 0x10100 bytes, 0xa5 after its first word */
    memset(big, 0xa5, 0x10100);
    memcpy(big, sbl8, 4);
    bimg = tiboot3_sbl(MSRAM, 0, big, 0x10100);
    g_assert_true(g_file_get_contents(bimg, &bdata, &blen, NULL));
    cert = blen - 0x10100;
    g_assert_cmpuint(cert, <, 0x800);
    g_assert_cmphex((uint8_t)bdata[0], ==, 0x30);
    bee = head_file(bimg, 0x10000);
    qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                      "mcu-bootmode=0x30,main-bootmode=0x0,"
                      "i2c-boot-eeprom=%s", bee);
    g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
    /* last byte below 0x10000 is the image's, the next EEPROM offset 0 */
    g_assert_cmphex(qtest_readb(qts, MSRAM + 0x10000 - cert - 1), ==, 0xa5);
    g_assert_cmphex(qtest_readb(qts, MSRAM + 0x10000 - cert), ==, 0x30);
    g_assert_cmphex(qtest_readb(qts, MSRAM + 0x10000 - cert + 1), ==,
                    (uint8_t)bdata[1]);
    qtest_quit(qts);
    unlink(bee);
    unlink(bimg);
    unlink(img);
}

/*
 * TRM 4.3.6, 4.3.7 Tables 4-17, 4-22: the
 * SPI port and chip select pins. SPI (B 1, A 110) with BOOTMODE6 1 reads
 * port 1 (MCU_OSPI1), not port 0; with BOOTMODE4 1 it reads chip select
 * 1 of port 0, where the EVM has no flash: nothing boots.
 */
static void test_medium_ports(void)
{
    static const struct {
        const char *name;
        uint32_t mcu, main;
        int where;          /* image on: 0 ospi0, 1 ospi1 */
        bool boots;
    } c[] = {
        { "spi port 1", 0x30, 0x41, 1, true },
        { "spi port 1, image on ospi0", 0x30, 0x41, 0, false },
        { "spi port 0 cs1", 0x30, 0x11, 0, false },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *f0 = medium_file(c[i].where == 0 ? img : NULL, 0,
                                          MEDIUM_FLASH_SIZE);
        g_autofree char *f1 = medium_file(c[i].where == 1 ? img : NULL, 0,
                                          MEDIUM_FLASH_SIZE);
        QTestState *qts;
        char magic[8] = { 0 };

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=mtd,index=1,format=raw,file=%s",
                          c[i].mcu, c[i].main, f0, f1);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        qtest_quit(qts);
        unlink(f0);
        unlink(f1);
    }
    unlink(img);
}

/* Entry @c of a FAT12 or FAT16 table @fat */
static void fat_put(uint8_t *fat, int bits, uint32_t c, uint32_t v)
{
    if (bits == 16) {
        stw_le_p(fat + 2 * c, v);
    } else {
        uint8_t *p = fat + c + c / 2;
        uint16_t w = lduw_le_p(p);

        w = c & 1 ? (w & 0x000f) | (v << 4) : (w & 0xf000) | (v & 0xfff);
        stw_le_p(p, w);
    }
}

/*
 * A FAT12 or FAT16 volume of @tot 512-byte sectors (one per cluster)
 * at @at of the file @path: two FATs, a 512-entry root directory with a
 * volume label, a deleted entry of the same name, then @name (8.3, 11
 * characters) holding the file @img in clusters 40, 37, 34, ... (a
 * chain that runs backwards, not one run).
 */
static void fat_volume(const char *path, off_t at, uint32_t tot, int bits,
                       const char *name, const char *img)
{
    g_autofree gchar *data = NULL;
    gsize len;
    uint32_t fatsz = bits == 12 ? DIV_ROUND_UP((tot + 2) * 3 / 2 + 1, 512)
                                : DIV_ROUND_UP((tot + 2) * 2, 512);
    uint32_t n, root = 1 + 2 * fatsz, first_data = root + 32;
    uint8_t bs[512] = { 0xeb, 0x3c, 0x90 };
    g_autofree uint8_t *fat = g_malloc0(fatsz * 512);
    uint8_t dir[3 * 32];

    g_assert_true(g_file_get_contents(img, &data, &len, NULL));
    n = DIV_ROUND_UP(len, 512);
    g_assert_cmpuint(n, <=, 13);
    memcpy(bs + 3, "MSWIN4.1", 8);
    stw_le_p(bs + 11, 512);
    bs[13] = 1;                         /* sectors per cluster */
    stw_le_p(bs + 14, 1);               /* reserved */
    bs[16] = 2;                         /* FATs */
    stw_le_p(bs + 17, 512);             /* root entries */
    stw_le_p(bs + 19, tot);
    bs[21] = 0xf8;
    stw_le_p(bs + 22, fatsz);
    bs[38] = 0x29;
    memcpy(bs + 54, bits == 12 ? "FAT12   " : "FAT16   ", 8);
    bs[510] = 0x55;
    bs[511] = 0xaa;
    put_at(path, bs, sizeof(bs), at);

    fat_put(fat, bits, 0, bits == 12 ? 0xff8 : 0xfff8);
    fat_put(fat, bits, 1, bits == 12 ? 0xfff : 0xffff);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t c = 40 - 3 * k;

        fat_put(fat, bits, c, k + 1 < n ? c - 3 : (bits == 12 ? 0xfff
                                                               : 0xffff));
        put_at(path, data + 512 * k, MIN(512, len - 512 * k),
               at + 512 * (off_t)(first_data + c - 2));
    }
    put_at(path, fat, fatsz * 512, at + 512);
    put_at(path, fat, fatsz * 512, at + 512 * (off_t)(1 + fatsz));

    memset(dir, 0, sizeof(dir));
    memcpy(dir, "BOOT       ", 11);
    dir[11] = 0x08;                     /* volume label */
    memcpy(dir + 32, name, 11);
    dir[32] = 0xe5;                     /* deleted */
    stw_le_p(dir + 32 + 26, 2);
    stl_le_p(dir + 32 + 28, len);
    memcpy(dir + 64, name, 11);
    dir[64 + 11] = 0x20;
    stw_le_p(dir + 64 + 26, 40);
    stl_le_p(dir + 64 + 28, len);
    put_at(path, dir, sizeof(dir), at + 512 * (off_t)root);
}

/* An MBR at 0 of @path, partition 1 of @type from sector @lba (@tot) */
static void mbr(const char *path, uint8_t type, uint32_t lba, uint32_t tot,
                bool active)
{
    uint8_t b[512] = { 0 };

    b[446] = active ? 0x80 : 0;
    b[446 + 4] = type;
    stl_le_p(b + 446 + 8, lba);
    stl_le_p(b + 446 + 12, tot);
    b[510] = 0x55;
    b[511] = 0xaa;
    put_at(path, b, sizeof(b), 0);
}

/*
 * TRM 4.1.2 Table 4-1 (MMCSD: user data area or file system; eMMC: the
 * boot partition, falling back to the file system), 4.4.9 Table 4-71
 * (Mode 0x1144D091 file system, "\tiboot3.bin"), 4.3.11 Table 4-37
 * (BOOTMODE4 0: file system): with SD boot's pins (MCU_BOOTMODE 000h,
 * BOOTMODE 41h, MMCSD1) the ROM loads tiboot3.bin from the card's FAT
 * volume, following its cluster chain, with or without a partition
 * table; another name, or a raw image at 0, boots nothing. eMMC boot
 * (008h, 01h) with an empty boot0 takes the user area's FAT volume.
 */
static void test_mmcsd_fs(void)
{
    static const struct {
        const char *name;
        uint32_t main;
        int vol;            /* 0 none, 1 FAT16 in an MBR partition,
                               2 FAT12 on the whole card, 3 raw image at 0,
                               4 FAT16 in the second of two partitions */
        const char *file;
        bool emmc;          /* the volume on the eMMC's user area */
        bool boots;
    } c[] = {
        { "sd fat16 partition", 0x41, 1, "TIBOOT3 BIN", false, true },
        { "sd fat12 no mbr", 0x41, 2, "TIBOOT3 BIN", false, true },
        { "sd fat16, other file", 0x41, 1, "TIBOOT4 BIN", false, false },
        { "sd raw image, fs mode", 0x41, 3, NULL, false, false },
        { "sd empty", 0x41, 0, NULL, false, false },
        { "sd fat16 in partition 2", 0x41, 4, "TIBOOT3 BIN", false, true },
        { "emmc empty boot0, fat12 user area", 0x01, 2, "TIBOOT3 BIN",
          true, true },
        { "emmc empty boot0, no fs", 0x01, 0, NULL, true, false },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *fe = medium_file(NULL, 0, MEDIUM_EMMC_SIZE);
        g_autofree char *fs = medium_file(NULL, 0, MEDIUM_SD_SIZE);
        const char *f = c[i].emmc ? fe : fs;
        off_t base = c[i].emmc ? 2 * MEDIUM_EMMC_BOOT : 0;
        QTestState *qts;
        char magic[8] = { 0 };

        switch (c[i].vol) {
        case 1:
            mbr(f, 0x0e, 2048, 16384, true);
            fat_volume(f, base + 2048 * 512, 16384, 16, c[i].file, img);
            break;
        case 2:
            fat_volume(f, base, 2048, 12, c[i].file, img);
            break;
        case 3:
            put_file_at(f, img, base);
            break;
        case 4: {
            uint8_t p2[16] = { 0, 0, 0, 0, 0x06 };

            mbr(f, 0x83, 2048, 2048, false);
            stl_le_p(p2 + 8, 8192);
            stl_le_p(p2 + 12, 16384);
            put_at(f, p2, sizeof(p2), 446 + 16);
            fat_volume(f, base + 8192 * 512, 16384, 16, c[i].file, img);
            break;
        }
        }
        g_test_message("%s", c[i].name);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x "
                          "-drive if=sd,index=0,format=raw,file=%s "
                          "-drive if=sd,index=1,format=raw,file=%s",
                          c[i].emmc ? 0x08 : 0x00, c[i].main, fe, fs);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        qtest_quit(qts);
        unlink(fe);
        unlink(fs);
    }
    unlink(img);
}

/*
 * TRM 4.6.8, 4.2.3: with the
 * whole image read from the medium the ROM branches to the SBL. The
 * OSPI pins of a TDA4VP88 board (MCU_BOOTMODE 0x208, BOOTMODE 0x00:
 * OSPI, MCU_OSPI0 chip select 0, an mt35xu01g) and eMMC boot (B 1,
 * A 001: the boot partition): the SBL read from the medium runs on MCU
 * R5FSS0 core 0 and writes its marker.
 */
static void test_medium_run(void)
{
    static const uint32_t prog[] = {
        A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),   /* r0 = R5_RESULT */
        A_MOVW(1, 0x05a1), A_STR(1, 0, 0),      /* [r0] = 0x5a1 */
        A_B_SELF,
    };
    static const struct {
        const char *name;
        uint32_t mcu, main;
        bool emmc;
    } c[] = {
        { "ospi, a board's pins", 0x208, 0x00, false },
        { "emmc boot0", 0x08, 0x01, true },
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *img = NULL;

    prog_bytes(prog, ARRAY_SIZE(prog), sbl);
    img = tiboot3_sbl(MSRAM, 2, sbl, sizeof(sbl));
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *f0 = medium_file(c[i].emmc ? NULL : img, 0,
                                          MEDIUM_MT35X_SIZE);
        g_autofree char *fe = medium_file(c[i].emmc ? img : NULL, 0,
                                          MEDIUM_EMMC_SIZE);
        QTestState *qts;

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x,"
                          "ospi0-flash=mt35xu01g "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=sd,index=0,format=raw,file=%s "
                          "-accel tcg",
                          c[i].mcu, c[i].main, f0, fe);
        g_assert_true(wait_word(qts, R5_RESULT, 0x5a1));
        qtest_quit(qts);
        unlink(f0);
        unlink(fe);
    }
    unlink(img);
}

/*
 * TRM 4.3.5, Table 4-15: OSPI
 * boot reads the flash through MCU_OSPI0 in 1S-1S-8S only: read command
 * 0x8B, 3 address bytes from 0, 8 dummy cycles, 33 MHz (OSPI_RCLK
 * 133.33 MHz / 4: CONFIG MSTR_BAUD_DIV 1). The controller stays as the
 * ROM left it (DEV_INSTR_RD_CONFIG 0x0803008B: opcode 0x8B, command and
 * address on one line, data on eight, 8 dummy cycles; DEV_SIZE_CONFIG
 * NUM_ADDR_BYTES 2; PERIPH_CS_LINES the BOOTMODE4 chip select; direct
 * access on), and is set so again after a system reset. A flash that
 * does not take 0x8B in 1S-1S-8S (the model's S28HS512T, an Infineon
 * Semper at 1S-1S-1S) gives the ROM no image: nothing boots.
 */
#define OSPI0_CFG           0x47040000
#define OSPI_CONFIG         0x00
#define OSPI_RD_INSTR       0x04
#define OSPI_DEV_SIZE       0x14

static void ospi_rom_state(QTestState *qts, unsigned cs_lines)
{
    uint32_t cfg = qtest_readl(qts, OSPI0_CFG + OSPI_CONFIG);

    g_assert_cmphex(cfg & 1, ==, 1);                    /* ENB_SPI */
    g_assert_cmphex(extract32(cfg, 7, 1), ==, 1);       /* direct access */
    g_assert_cmphex(extract32(cfg, 9, 1), ==, 0);       /* PERIPH_SEL_DEC */
    g_assert_cmphex(extract32(cfg, 10, 4), ==, cs_lines);
    g_assert_cmphex(extract32(cfg, 19, 4), ==, 1);      /* 33 MHz */
    g_assert_cmphex(qtest_readl(qts, OSPI0_CFG + OSPI_RD_INSTR), ==,
                    0x0803008B);
    g_assert_cmphex(qtest_readl(qts, OSPI0_CFG + OSPI_DEV_SIZE) & 0xf, ==,
                    2);
}

static void test_ospi_protocol(void)
{
    static const struct {
        const char *name;
        const char *flash;
        uint32_t main;
        unsigned cs_lines;
        bool boots;
    } c[] = {
        { "mt35xu01g, chip select 0", "mt35xu01g", 0x00, 0xe, true },
        { "mt35xu01g, chip select 1", "mt35xu01g", 0x10, 0xd, false },
        { "s28hs512t at 1S-1S-1S", "s28hs512t", 0x00, 0xe, false },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *f0 = medium_file(img, 0,
                                          !strcmp(c[i].flash, "mt35xu01g") ?
                                          MEDIUM_MT35X_SIZE :
                                          MEDIUM_FLASH_SIZE);
        QTestState *qts;
        char magic[8] = { 0 };

        g_test_message("%s: BOOTMODE 0x%02x", c[i].name, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x08,main-bootmode=0x%x,"
                          "ospi0-flash=%s "
                          "-drive if=mtd,index=0,format=raw,file=%s",
                          c[i].main, c[i].flash, f0);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        ospi_rom_state(qts, c[i].cs_lines);
        if (i == 0) {
            /* software changes it; the ROM sets it again at reset */
            qtest_writel(qts, OSPI0_CFG + OSPI_RD_INSTR, 0x3);
            qtest_system_reset(qts);
            ospi_rom_state(qts, c[i].cs_lines);
        }
        qtest_quit(qts);
        unlink(f0);
    }
    unlink(img);
}

/*
 * UART boot (TRM 4.6.9, 4.4.10 Table 4-72, 4.3.16 Tables 4-48 to 4-50):
 * tiboot3=medium with the UART pins (MCU_BOOTMODE[5:3] 111, BOOTMODE 00h;
 * BOOTMODE4 1 = WKUP_UART0). The test is the host's XMODEM-CRC sender on
 * a chardev pipe on the boot UART (serial 1 MCU_UART0, serial 2
 * WKUP_UART0). Under the qtest accelerator each chunk the test writes is
 * in the UART's RX FIFO (RXFIFO_LVL) before virtual time moves, so the
 * ROM's 20 ms inter-character timeout sees no host delay.
 */
#define MCU_UART0           0x40a00000
#define WKUP_UART0          0x42300000
#define U_LCR               0x0c
#define U_MDR1              0x20
#define U_RXFIFO_LVL        0x64
#define XM_SOH              0x01
#define XM_STX              0x02
#define XM_EOT              0x04
#define XM_ACK              0x06
#define XM_NAK              0x15
#define XM_WAIT_S           60      /* bound of a wait on the pipes */

typedef struct XmHost {
    QTestState *qts;
    char *dir, *path;
    int in, out;                /* QEMU's RX, QEMU's TX */
    uint64_t uart;
    bool step;                  /* qtest accelerator: drive virtual time */
} XmHost;

static void xm_open(XmHost *h, uint32_t main, int serial,
                    const char *accel)
{
    g_autofree char *in = NULL, *out = NULL;
    const char *nulls = serial == 2 ? "-serial null -serial null"
                                    : "-serial null";

    h->dir = g_dir_make_tmp("j784s4-bootrom-uart-XXXXXX", NULL);
    g_assert(h->dir);
    h->path = g_strdup_printf("%s/u", h->dir);
    in = g_strdup_printf("%s.in", h->path);
    out = g_strdup_printf("%s.out", h->path);
    g_assert_cmpint(mkfifo(in, 0600), ==, 0);
    g_assert_cmpint(mkfifo(out, 0600), ==, 0);
    h->qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                         "mcu-bootmode=0x38,main-bootmode=0x%x "
                         "-chardev pipe,id=u,path=%s %s -serial chardev:u%s",
                         main, h->path, nulls, accel);
    h->in = open(in, O_WRONLY | O_NONBLOCK);
    h->out = open(out, O_RDONLY | O_NONBLOCK);
    g_assert_cmpint(h->in, >=, 0);
    g_assert_cmpint(h->out, >=, 0);
    h->uart = serial == 2 ? WKUP_UART0 : MCU_UART0;
    h->step = !*accel;
}

static void xm_close(XmHost *h)
{
    g_autofree char *in = g_strdup_printf("%s.in", h->path);
    g_autofree char *out = g_strdup_printf("%s.out", h->path);

    close(h->in);
    close(h->out);
    qtest_quit(h->qts);
    unlink(in);
    unlink(out);
    rmdir(h->dir);
    g_free(h->dir);
    g_free(h->path);
}

/*
 * The next byte the ROM sends, stepping 1 ms at a time for at most
 * @max_ms of virtual time (wall time under TCG); -1 if none came.
 */
static int xm_reply(XmHost *h, int max_ms)
{
    gint64 end = g_get_monotonic_time() + XM_WAIT_S * G_USEC_PER_SEC;
    uint8_t c;

    for (int ms = 0; h->step ? ms <= max_ms :
                     g_get_monotonic_time() < end; ms++) {
        if (read(h->out, &c, 1) == 1) {
            return c;
        }
        if (h->step) {
            qtest_clock_step(h->qts, 1000000);
        } else {
            g_usleep(1000);
        }
    }
    return read(h->out, &c, 1) == 1 ? c : -1;
}

/* @n bytes to the ROM; under qtest each chunk in the FIFO before a step */
static void xm_put(XmHost *h, const uint8_t *p, size_t n)
{
    while (n) {
        size_t k = h->step ? MIN(n, 64) : n;
        gint64 end = g_get_monotonic_time() + XM_WAIT_S * G_USEC_PER_SEC;

        g_assert_cmpint(write(h->in, p, k), ==, k);
        if (h->step) {
            while (qtest_readl(h->qts, h->uart + U_RXFIFO_LVL) < k &&
                   g_get_monotonic_time() < end) {
                g_usleep(100);
            }
            g_assert_cmpuint(qtest_readl(h->qts, h->uart + U_RXFIFO_LVL),
                             ==, k);
            if (n > k) {
                qtest_clock_step(h->qts, 1000000);  /* the ROM takes it */
            }
        }
        p += k;
        n -= k;
    }
}

/* @n bytes to a ROM that no longer reads them (after an abort) */
static void xm_put_raw(XmHost *h, const uint8_t *p, size_t n)
{
    g_assert_cmpint(write(h->in, p, n), ==, n);
}

static uint16_t xm_crc(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;

    while (n--) {
        crc ^= *p++ << 8;
        for (int i = 0; i < 8; i++) {
            crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
        }
    }
    return crc;
}

/* A frame: SOH (128) or STX (1024), @blk, data padded with 0x1A */
static size_t xm_frame(uint8_t *f, bool stx, uint8_t blk, const uint8_t *d,
                       size_t len)
{
    size_t n = stx ? 1024 : 128;

    f[0] = stx ? XM_STX : XM_SOH;
    f[1] = blk;
    f[2] = ~blk;
    memset(f + 3, 0x1a, n);
    memcpy(f + 3, d, MIN(len, n));
    stw_be_p(f + 3 + n, xm_crc(f + 3, n));
    return n + 5;
}

/* Send @img from @off as frames from block @blk; each must get an ACK */
static void xm_send(XmHost *h, const uint8_t *img, size_t len, size_t off,
                    uint8_t blk, bool stx)
{
    uint8_t f[1029];

    while (off < len) {
        size_t n = xm_frame(f, stx, blk++, img + off, len - off);
        int r, tries = 0;

        /* under TCG a host stall may break a frame off: send it again */
        do {
            xm_put(h, f, n);
            r = xm_reply(h, 10);
        } while (r == XM_NAK && !h->step && ++tries < 5);
        g_assert_cmpint(r, ==, XM_ACK);
        off += n - 5;
    }
}

static GByteArray *xm_image(const uint32_t *prog, size_t n, size_t pad)
{
    g_autofree uint8_t *sbl = g_malloc0(4 * n + pad);
    g_autofree char *path = NULL;
    g_autofree gchar *buf = NULL;
    gsize size;
    GByteArray *img = g_byte_array_new();

    prog_bytes(prog, n, sbl);
    path = tiboot3_sbl(MSRAM, 2, sbl, 4 * n + pad);
    g_assert_true(g_file_get_contents(path, &buf, &size, NULL));
    unlink(path);
    g_byte_array_append(img, (uint8_t *)buf, size);
    return img;
}

static const uint32_t xm_prog[] = {
    A_MOVW(0, 0x0100), A_MOVT(0, 0x41c0),   /* r0 = R5_RESULT */
    A_MOVW(1, 0x05a2), A_STR(1, 0, 0),      /* [r0] = 0x5a2 */
    A_B_SELF,
};

/*
 * the ROM sets the boot UART up from
 * its table (115200 8N1: LCR 03h, UART 16x MDR1 0, the divisor from the
 * UART's 96 MHz clock), pings 'C', takes a 128-byte frame, NAKs one with
 * a bad CRC and one with a bad inverse block number, ACKs a repeated
 * frame without taking it twice, takes 1024-byte frames on through the
 * block number's wrap from 0xFF to 0 (a 270 KB image), ACKs EOT and hands
 * over: the SBL at its destAddr, "EXTBOOT" and boot index 0 written.
 */
static void test_uart_boot(void)
{
    g_autoptr(GByteArray) img = xm_image(xm_prog, ARRAY_SIZE(xm_prog),
                                         270 * 1024);
    uint8_t f[1029], eot = XM_EOT;
    char magic[8] = { 0 };
    size_t n;
    XmHost h;

    xm_open(&h, 0x00, 1, "");
    g_assert_cmpint(xm_reply(&h, 10), ==, 'C');
    g_assert_cmphex(qtest_readl(h.qts, MCU_UART0 + U_LCR), ==, 0x03);
    g_assert_cmphex(qtest_readl(h.qts, MCU_UART0 + U_MDR1), ==, 0);
    /* no boot before the image: MSRAM untouched */
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);

    /* block 1, 128 bytes: a bad CRC, a bad inverse, then good */
    n = xm_frame(f, false, 1, img->data, img->len);
    f[n - 1] ^= 1;
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_NAK);
    n = xm_frame(f, false, 1, img->data, img->len);
    f[2] ^= 0x10;
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_NAK);
    n = xm_frame(f, false, 1, img->data, img->len);
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_ACK);
    /* the host missed the ACK: block 1 again, ACKed, not taken twice */
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_ACK);
    /* block 3 out of order: NAK */
    n = xm_frame(f, false, 3, img->data + 128, img->len - 128);
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_NAK);
    /* the rest in 1024-byte frames from block 2: 2..0xFF, 0, 1, ... */
    g_assert_cmpuint(img->len, >, 128 + 255 * 1024);
    xm_send(&h, img->data, img->len, 128, 2, true);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);
    xm_put(&h, &eot, 1);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_ACK);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, xm_prog[0]);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM + 16), ==, A_B_SELF);
    qtest_memread(h.qts, ROM_EXTBOOT_DATA, magic, 7);
    g_assert_cmpstr(magic, ==, "EXTBOOT");
    g_assert_cmphex(qtest_readl(h.qts, ROM_BOOT_INDEX), ==, 0);
    xm_close(&h);
}

/*
 * with no host the ROM pings 'C' once per ack
 * timeout (3 s, Table 4-72) and stops at the max error count (10); a
 * frame then gets no answer and nothing boots. BOOTMODE4 = 1: the same on
 * WKUP_UART0, the UART set up there.
 */
static void test_uart_ping(void)
{
    for (int w = 0; w < 2; w++) {
        g_autoptr(GByteArray) img = xm_image(xm_prog, ARRAY_SIZE(xm_prog),
                                             0);
        uint8_t f[1029];
        size_t n;
        XmHost h;

        xm_open(&h, w ? 0x10 : 0x00, w ? 2 : 1, "");
        g_assert_cmpint(xm_reply(&h, 10), ==, 'C');
        g_assert_cmphex(qtest_readl(h.qts, h.uart + U_LCR), ==, 0x03);
        g_assert_cmphex(qtest_readl(h.qts, (w ? MCU_UART0 : WKUP_UART0) +
                                    U_MDR1), ==, 7);
        /* nothing more before the 3 s ack timeout */
        g_assert_cmpint(xm_reply(&h, 2900), ==, -1);
        for (int i = 2; i <= 10; i++) {
            g_assert_cmpint(xm_reply(&h, 200), ==, 'C');
            g_assert_cmpint(xm_reply(&h, 2900), ==, -1);
        }
        /* the 10th unanswered ping aborts: no more pings, no answers */
        g_assert_cmpint(xm_reply(&h, 6000), ==, -1);
        n = xm_frame(f, false, 1, img->data, img->len);
        xm_put_raw(&h, f, n);
        g_assert_cmpint(xm_reply(&h, 100), ==, -1);
        g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);
        xm_close(&h);
    }
}

/*
 * EOT before any frame is NAKed; a frame broken off for
 * longer than the 20 ms inter-character timeout is NAKed and dropped;
 * ten errors in a row abort, while a good frame restarts the count; a
 * system reset starts the receiver again ('C').
 */
static void test_uart_errors(void)
{
    g_autoptr(GByteArray) img = xm_image(xm_prog, ARRAY_SIZE(xm_prog), 0);
    uint8_t f[1029], eot = XM_EOT;
    size_t n;
    XmHost h;

    xm_open(&h, 0x00, 1, "");
    g_assert_cmpint(xm_reply(&h, 10), ==, 'C');
    xm_put(&h, &eot, 1);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_NAK);
    /* half a frame, then silence: NAK once 20 ms have passed, not before */
    n = xm_frame(f, false, 1, img->data, img->len);
    xm_put(&h, f, 60);
    g_assert_cmpint(xm_reply(&h, 15), ==, -1);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_NAK);
    /* the whole frame now: taken (the broken one was dropped) */
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 10), ==, XM_ACK);
    /* errors restart at a good frame: nine bad ones still answered */
    n = xm_frame(f, false, 2, img->data + 128, img->len - 128);
    f[5] ^= 0xff;
    for (int i = 1; i <= 9; i++) {
        xm_put(&h, f, n);
        g_assert_cmpint(xm_reply(&h, 10), ==, XM_NAK);
    }
    /* the tenth in a row aborts: no answer, and nothing more is taken */
    xm_put(&h, f, n);
    g_assert_cmpint(xm_reply(&h, 4000), ==, -1);
    xm_put_raw(&h, &eot, 1);
    g_assert_cmpint(xm_reply(&h, 100), ==, -1);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);
    /* a system reset: the ROM again from the start */
    qtest_system_reset(h.qts);
    g_assert_cmpint(xm_reply(&h, 10), ==, 'C');
    xm_close(&h);
}

/*
 * host boot: under TCG, in real time, the whole image
 * over XMODEM (1024-byte frames) and the MCU R5 runs it: its marker.
 */
static void test_uart_r5(void)
{
    g_autoptr(GByteArray) img = xm_image(xm_prog, ARRAY_SIZE(xm_prog), 0);
    uint8_t eot = XM_EOT;
    XmHost h;

    xm_open(&h, 0x00, 1, " -accel tcg");
    g_assert_cmpint(xm_reply(&h, 0), ==, 'C');
    xm_send(&h, img->data, img->len, 0, 1, true);
    xm_put(&h, &eot, 1);
    g_assert_cmpint(xm_reply(&h, 0), ==, XM_ACK);
    g_assert_true(wait_word(h.qts, R5_RESULT, 0x5a2));
    xm_close(&h);
}

/*
 * TRM 4.3.6-4.3.8 (Tables 4-17, 4-22, 4-27): QSPI, SPI and xSPI boot
 * read the flash through their MCU_OSPI port's controller, each in its
 * protocol, and
 * leave the controller so (set again after a system reset):
 *   QSPI 1S-1S-4S, 0x6B, 3 address bytes, 8 dummy cycles, 33 MHz
 *     (DEV_INSTR_RD_CONFIG 0x0802006B, MSTR_BAUD_DIV 1);
 *   SPI 1S-1S-1S, 0x03, no dummy, 4.156 MHz (0x00000003, MSTR_BAUD_DIV
 *     15: 133.33 MHz / 32), BOOTMODE5 SPI mode 0 or 3 (CONFIG
 *     SEL_CLK_POL and SEL_CLK_PHASE);
 *   xSPI (SFDP off) BOOTMODE5 0x0B or 0xEE, BOOTMODE4 1S-1S-1S (8 dummy,
 *     MSTR_BAUD_DIV 1) or 8D-8D-8D (4 address bytes, 16 or 20 dummy
 *     cycles, DTR with dual-byte opcode, MSTR_BAUD_DIV 2): the EVM's
 *     S28HS512T, in 1S-1S-1S out of power-on, boots by 0x0B in 1S and
 *     gives no image by 0xEE or in 8D (the flash must come up in 8D);
 *   xSPI with SFDP is not read through the controller (left at reset).
 * The other port is left at its reset values. A backup SPI boot after an
 * empty OSPI primary leaves MCU_OSPI0 in OSPI's set-up and MCU_OSPI1 in
 * SPI's, both set again after a system reset.
 */
#define OSPI_CFG(p)         ((p) ? 0x47050000 : 0x47040000)

typedef struct RomSpi {
    int port;               /* -1: neither controller set */
    unsigned cs_lines;
    unsigned baud;
    bool pol_pha, dtr;
    uint32_t rd_instr;
    unsigned addr;
} RomSpi;

static void spi_rom_state(QTestState *qts, const RomSpi *e,
                          const uint32_t *reset)
{
    for (int p = 0; p < 2; p++) {
        uint32_t cfg = qtest_readl(qts, OSPI_CFG(p) + OSPI_CONFIG);
        uint32_t rd = qtest_readl(qts, OSPI_CFG(p) + OSPI_RD_INSTR);
        uint32_t sz = qtest_readl(qts, OSPI_CFG(p) + OSPI_DEV_SIZE);

        g_test_message("MCU_OSPI%d CONFIG 0x%08x RD 0x%08x SIZE 0x%08x",
                       p, cfg, rd, sz);
        if (p != e->port) {
            if (!reset) {
                continue;       /* the other port: not checked */
            }
            g_assert_cmphex(cfg, ==, reset[3 * p]);
            g_assert_cmphex(rd, ==, reset[3 * p + 1]);
            g_assert_cmphex(sz, ==, reset[3 * p + 2]);
            continue;
        }
        g_assert_cmphex(cfg & 1, ==, 1);                    /* ENB_SPI */
        g_assert_cmphex(extract32(cfg, 7, 1), ==, 1);       /* direct */
        g_assert_cmphex(extract32(cfg, 9, 1), ==, 0);       /* SEL_DEC */
        g_assert_cmphex(extract32(cfg, 10, 4), ==, e->cs_lines);
        g_assert_cmphex(extract32(cfg, 19, 4), ==, e->baud);
        g_assert_cmphex(extract32(cfg, 1, 2), ==, e->pol_pha ? 3 : 0);
        g_assert_cmphex(extract32(cfg, 24, 1), ==, e->dtr);
        g_assert_cmphex(extract32(cfg, 30, 1), ==, e->dtr);
        g_assert_cmphex(rd, ==, e->rd_instr);
        g_assert_cmphex(sz & 0xf, ==, e->addr);
    }
}

static void test_spi_protocols(void)
{
    static const struct {
        const char *name;
        uint32_t mcu, main;
        int where;          /* image on: 0 ospi0, 1 ospi1 */
        bool boots;
        RomSpi e;
    } c[] = {
        { "qspi port 1", 0x10, 0x00, 1, true,
          { 1, 0xe, 1, false, false, 0x0802006B, 2 } },
        { "qspi port 1 cs1", 0x10, 0x10, 1, false,
          { 1, 0xd, 1, false, false, 0x0802006B, 2 } },
        { "spi port 0 mode 0", 0x30, 0x01, 0, true,
          { 0, 0xe, 15, false, false, 0x00000003, 2 } },
        { "spi port 1 mode 3", 0x30, 0x61, 1, true,
          { 1, 0xe, 15, true, false, 0x00000003, 2 } },
        { "spi port 0 mode 3 cs1", 0x30, 0x31, 0, false,
          { 0, 0xd, 15, true, false, 0x00000003, 2 } },
        { "xspi 1S 0x0B", 0x18, 0x00, 0, true,
          { 0, 0xe, 1, false, false, 0x0800000B, 2 } },
        { "xspi 1S 0xEE", 0x18, 0x20, 0, false,
          { 0, 0xe, 1, false, false, 0x080000EE, 2 } },
        { "xspi 8D 0x0B", 0x18, 0x10, 0, false,
          { 0, 0xe, 2, false, true, 0x1003370B, 3 } },
        { "xspi 8D 0xEE", 0x18, 0x30, 0, false,
          { 0, 0xe, 2, false, true, 0x140337EE, 3 } },
        { "xspi sfdp (drive read)", 0x18, 0x40, 0, true,
          { -1 } },
    };
    g_autofree char *img = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    uint32_t reset[6];
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int p = 0; p < 2; p++) {
        reset[3 * p] = qtest_readl(qts, OSPI_CFG(p) + OSPI_CONFIG);
        reset[3 * p + 1] = qtest_readl(qts, OSPI_CFG(p) + OSPI_RD_INSTR);
        reset[3 * p + 2] = qtest_readl(qts, OSPI_CFG(p) + OSPI_DEV_SIZE);
    }
    qtest_quit(qts);

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *f0 = medium_file(c[i].where == 0 ? img : NULL, 0,
                                          MEDIUM_FLASH_SIZE);
        g_autofree char *f1 = medium_file(c[i].where == 1 ? img : NULL, 0,
                                          MEDIUM_FLASH_SIZE);
        char magic[8] = { 0 };

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=mtd,index=1,format=raw,file=%s",
                          c[i].mcu, c[i].main, f0, f1);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].boots ? 0xeafffffe : 0);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].boots ? "EXTBOOT" : "");
        spi_rom_state(qts, &c[i].e, reset);
        if (i == 3) {
            /* software changes it; the ROM sets it again at reset */
            qtest_writel(qts, OSPI_CFG(1) + OSPI_RD_INSTR, 0x0B);
            qtest_writel(qts, OSPI_CFG(1) + OSPI_CONFIG,
                         qtest_readl(qts, OSPI_CFG(1) + OSPI_CONFIG) &
                         ~0x6u);
            qtest_system_reset(qts);
            spi_rom_state(qts, &c[i].e, reset);
        }
        qtest_quit(qts);
        unlink(f0);
        unlink(f1);
    }

    /* backup SPI port 1 (BOOTMODE 3:1 110, BOOTMODE7 1) after OSPI */
    {
        static const RomSpi ospi = { 0, 0xe, 1, false, false,
                                     0x0803008B, 2 };
        static const RomSpi spi1 = { 1, 0xe, 15, false, false,
                                     0x00000003, 2 };
        g_autofree char *f0 = medium_file(NULL, 0, MEDIUM_MT35X_SIZE);
        g_autofree char *f1 = medium_file(img, 0, MEDIUM_FLASH_SIZE);

        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x208,main-bootmode=0x8c,"
                          "ospi0-flash=mt35xu01g "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=mtd,index=1,format=raw,file=%s",
                          f0, f1);
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0xeafffffe);
        g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==, 1);
        for (int k = 0; k < 2; k++) {
            spi_rom_state(qts, &ospi, NULL);
            spi_rom_state(qts, &spi1, NULL);
            qtest_system_reset(qts);
        }
        qtest_quit(qts);
        unlink(f0);
        unlink(f1);
    }
    unlink(img);
}

/*
 * TRM 4.3.4-4.3.17 (the "Pin Usage" Tables 4-14 to
 * 4-52): for its primary boot mode the ROM sets the pads of the
 * interface: each table pin's PADCONFIG gets the table's pinmux, pull
 * enable Disable (PULLUDEN 1), pull Up (PULLTYPESEL 1; Fast-xSPI n/a:
 * left), driver index 0 (DRV_STR 0), Rx (RXACTIVE) and TX_DIS 0; the
 * other bits and every other pad keep their reset values. The config pin
 * picks the port (QSPI BOOTMODE6 1 port 0, SPI 1 port 1, UART BOOTMODE4
 * 1 WKUP_UART0, MMC/SD BOOTMODE6 1 port 1, BOOTMODE5 1-bit: DAT0 only);
 * MCU Only = 1 reads the config pins 0 (QSPI on port 1). eMMC/MMC port
 * 0 (no pin mux) and No-boot (the ROM bypassed) set none. Ethernet
 * (Tables 4-44, 4-45): RGMII at mux 0, RMII at mux 1, pull Down;
 * MCU_MDIO0 (pull Up) with RMII and with RGMII's PHY scan (BOOTMODE4 0)
 * only. After a system reset the ROM sets them again.
 */
#define PADCONFIG(w, n)     (((w) ? 0x4301c000 : 0x0011c000) + 4 * (n))
#define PAD_FIELDS          0x003f000f      /* TX_DIS DRV_STR RX PULL MUX */
#define PAD_PULLTYPESEL     (1u << 17)

typedef struct RomPad {
    bool wkup;
    uint8_t pad, mux;
    bool rx;
    bool down;          /* pull Down (Ethernet's tables), else Up */
} RomPad;

/*
 * the pads any mode sets: WKUP 0-24, 26-39, 44, 45, 60, 61, 66, 67;
 * MAIN 59-66
 */
static const RomPad all_pads[] = {
    { 1, 0 }, { 1, 1 }, { 1, 2 }, { 1, 3 }, { 1, 4 }, { 1, 5 }, { 1, 6 },
    { 1, 7 }, { 1, 8 }, { 1, 9 }, { 1, 10 }, { 1, 11 }, { 1, 12 },
    { 1, 13 }, { 1, 14 }, { 1, 15 }, { 1, 16 }, { 1, 17 }, { 1, 18 },
    { 1, 19 }, { 1, 20 }, { 1, 21 }, { 1, 22 }, { 1, 23 }, { 1, 24 },
    { 1, 26 }, { 1, 27 }, { 1, 28 }, { 1, 29 }, { 1, 30 }, { 1, 31 },
    { 1, 32 }, { 1, 33 }, { 1, 34 }, { 1, 35 }, { 1, 36 }, { 1, 37 },
    { 1, 38 }, { 1, 39 },
    { 1, 44 }, { 1, 45 }, { 1, 60 }, { 1, 61 }, { 1, 66 }, { 1, 67 },
    { 0, 59 }, { 0, 60 }, { 0, 61 }, { 0, 62 }, { 0, 63 }, { 0, 64 },
    { 0, 65 }, { 0, 66 },
};

static const RomPad pads_ospi0[] = {        /* Tables 4-16, 4-28, 4-52 */
    { 1, 0, 0, 0 }, { 1, 1, 0, 0 }, { 1, 2, 0, 1 }, { 1, 3, 0, 1 },
    { 1, 4, 0, 1 }, { 1, 5, 0, 1 }, { 1, 6, 0, 1 }, { 1, 7, 0, 1 },
    { 1, 8, 0, 1 }, { 1, 9, 0, 1 }, { 1, 10, 0, 1 }, { 1, 11, 0, 0 },
    { 1, 12, 0, 0 },
};
static const RomPad pads_hyper[] = {        /* Table 4-14 */
    { 1, 0, 1, 0 }, { 1, 1, 1, 0 }, { 1, 2, 1, 1 }, { 1, 3, 1, 1 },
    { 1, 4, 1, 1 }, { 1, 5, 1, 1 }, { 1, 6, 1, 1 }, { 1, 7, 1, 1 },
    { 1, 8, 1, 1 }, { 1, 9, 1, 1 }, { 1, 10, 1, 1 }, { 1, 11, 1, 0 },
    { 1, 12, 1, 0 }, { 1, 14, 2, 1 }, { 1, 15, 2, 1 },
};
static const RomPad pads_qspi0[] = {        /* Table 4-18 */
    { 1, 0, 0, 0 }, { 1, 3, 0, 1 }, { 1, 4, 0, 1 }, { 1, 5, 0, 1 },
    { 1, 6, 0, 1 }, { 1, 11, 0, 0 }, { 1, 12, 0, 0 },
};
static const RomPad pads_qspi1[] = {        /* Table 4-19 */
    { 1, 16, 0, 0 }, { 1, 19, 0, 1 }, { 1, 20, 0, 1 }, { 1, 21, 0, 1 },
    { 1, 22, 0, 1 }, { 1, 23, 0, 0 }, { 1, 24, 0, 0 },
};
static const RomPad pads_spi0[] = {         /* Table 4-23 */
    { 1, 0, 0, 0 }, { 1, 3, 0, 1 }, { 1, 4, 0, 1 }, { 1, 11, 0, 0 },
    { 1, 12, 0, 0 },
};
static const RomPad pads_spi1[] = {         /* Table 4-24 */
    { 1, 16, 0, 0 }, { 1, 19, 0, 1 }, { 1, 20, 0, 1 }, { 1, 23, 0, 0 },
    { 1, 24, 0, 0 },
};
static const RomPad pads_i2c[] = {          /* Table 4-36 */
    { 1, 66, 0, 1 }, { 1, 67, 0, 1 },
};
static const RomPad pads_uart0[] = {        /* Table 4-49 */
    { 1, 60, 0, 0 }, { 1, 61, 0, 1 },
};
static const RomPad pads_uart1[] = {        /* Table 4-50 */
    { 1, 45, 0, 0 }, { 1, 44, 0, 1 },
};
static const RomPad pads_mmc1[] = {         /* Table 4-38 */
    { 0, 60, 0, 1 }, { 0, 61, 0, 1 }, { 0, 62, 0, 1 }, { 0, 63, 0, 1 },
    { 0, 64, 0, 1 }, { 0, 65, 0, 1 }, { 0, 66, 0, 1 },
};
static const RomPad pads_mmc1_1bit[] = {
    { 0, 63, 0, 1 }, { 0, 64, 0, 1 }, { 0, 65, 0, 1 }, { 0, 66, 0, 1 },
};
/*
 * Table 4-44: MCU_RGMII1 TX_CTL W26, RX_CTL W27, TD3-TD0 W28-W31, TXC
 * W32, RXC W33, RD3-RD0 W34-W37 (data sheet Table 5-1), pull Down
 */
static const RomPad pads_rgmii_mdio[] = {
    { 1, 26, 0, 0, 1 }, { 1, 27, 0, 1, 1 }, { 1, 28, 0, 0, 1 },
    { 1, 29, 0, 0, 1 }, { 1, 30, 0, 0, 1 }, { 1, 31, 0, 0, 1 },
    { 1, 32, 0, 0, 1 }, { 1, 33, 0, 1, 1 }, { 1, 34, 0, 1, 1 },
    { 1, 35, 0, 1, 1 }, { 1, 36, 0, 1, 1 }, { 1, 37, 0, 1, 1 },
    /* MCU_MDIO0 MDIO W38 (Rx), MDC W39, pull Up: the last two */
    { 1, 38, 0, 1 }, { 1, 39, 0, 0 },
};
/* RGMII with the status register (BOOTMODE4 1): no MDIO pins */
#define PADS_RGMII_N        (ARRAY_SIZE(pads_rgmii_mdio) - 2)
/* Table 4-45: RMII1 on the RGMII1 pads at mux 1, pull Down; MDIO */
static const RomPad pads_rmii[] = {
    { 1, 26, 1, 1, 1 }, { 1, 27, 1, 1, 1 }, { 1, 30, 1, 0, 1 },
    { 1, 31, 1, 0, 1 }, { 1, 32, 1, 0, 1 }, { 1, 33, 1, 1, 1 },
    { 1, 36, 1, 1, 1 }, { 1, 37, 1, 1, 1 },
    { 1, 38, 0, 1 }, { 1, 39, 0, 0 },
};
/* OSPI boot's pads, then backup SPI port 1's (Tables 4-16, 4-24) */
static const RomPad pads_ospi0_spi1[] = {
    { 1, 0, 0, 0 }, { 1, 1, 0, 0 }, { 1, 2, 0, 1 }, { 1, 3, 0, 1 },
    { 1, 4, 0, 1 }, { 1, 5, 0, 1 }, { 1, 6, 0, 1 }, { 1, 7, 0, 1 },
    { 1, 8, 0, 1 }, { 1, 9, 0, 1 }, { 1, 10, 0, 1 }, { 1, 11, 0, 0 },
    { 1, 12, 0, 0 },
    { 1, 16, 0, 0 }, { 1, 19, 0, 1 }, { 1, 20, 0, 1 }, { 1, 23, 0, 0 },
    { 1, 24, 0, 0 },
};

static const RomPad *rom_pad_find(const RomPad *set, size_t n,
                                  const RomPad *p)
{
    for (size_t i = 0; i < n; i++) {
        if (set[i].wkup == p->wkup && set[i].pad == p->pad) {
            return &set[i];
        }
    }
    return NULL;
}

static void check_rom_pads(QTestState *qts, const uint32_t *reset,
                           const RomPad *set, size_t n, bool pull)
{
    for (size_t i = 0; i < ARRAY_SIZE(all_pads); i++) {
        const RomPad *e = rom_pad_find(set, n, &all_pads[i]);
        uint32_t v = qtest_readl(qts, PADCONFIG(all_pads[i].wkup,
                                                all_pads[i].pad));
        uint32_t keep = ~PAD_FIELDS | (pull ? 0 : PAD_PULLTYPESEL);

        g_test_message("%s PADCONFIG%u 0x%08x (reset 0x%08x)",
                       all_pads[i].wkup ? "WKUP" : "MAIN", all_pads[i].pad,
                       v, reset[i]);
        if (!e) {
            g_assert_cmphex(v, ==, reset[i]);
            continue;
        }
        g_assert_cmphex(v & keep, ==, reset[i] & keep);
        g_assert_cmphex(v & PAD_FIELDS & ~keep, ==,
                        (e->mux | BIT(16) | (e->rx ? BIT(18) : 0) |
                         (pull && !e->down ? PAD_PULLTYPESEL : 0)) & ~keep);
    }
}

static void test_rom_pads(void)
{
#define PADS(a) a, ARRAY_SIZE(a)
    static const struct {
        const char *name;
        uint32_t mcu, main;
        const RomPad *pads;
        size_t n;
        bool pull;
    } c[] = {
        { "ospi", 0x08, 0x00, PADS(pads_ospi0), true },
        { "ospi cs1", 0x08, 0x10, PADS(pads_ospi0), true },
        { "xspi", 0x18, 0x00, PADS(pads_ospi0), true },
        { "serial nand", 0x28, 0x00, PADS(pads_ospi0), true },
        { "fast-xspi", 0x18, 0x01, PADS(pads_ospi0), false },
        { "hyperflash", 0x00, 0x00, PADS(pads_hyper), true },
        { "qspi port 0", 0x10, 0x40, PADS(pads_qspi0), true },
        { "qspi port 1", 0x10, 0x00, PADS(pads_qspi1), true },
        { "qspi, MCU only (port 1)", 0x50, 0x40, PADS(pads_qspi1), true },
        { "spi port 0", 0x30, 0x01, PADS(pads_spi0), true },
        { "spi port 1", 0x30, 0x41, PADS(pads_spi1), true },
        { "i2c", 0x30, 0x00, PADS(pads_i2c), true },
        { "uart mcu_uart0", 0x38, 0x00, PADS(pads_uart0), true },
        { "uart wkup_uart0", 0x38, 0x10, PADS(pads_uart1), true },
        { "mmc/sd port 1", 0x00, 0x41, PADS(pads_mmc1), true },
        { "mmc/sd port 1, 1-bit", 0x00, 0x61, PADS(pads_mmc1_1bit), true },
        { "mmc/sd port 0", 0x00, 0x01, NULL, 0, true },
        { "emmc port 0", 0x08, 0x01, NULL, 0, true },
        { "no-boot", 0x38, 0x01, NULL, 0, true },
        { "ethernet rgmii, PHY scan", 0x20, 0x00, PADS(pads_rgmii_mdio),
          true },
        { "ethernet rgmii, status register", 0x20, 0x10, pads_rgmii_mdio,
          PADS_RGMII_N, true },
        { "ethernet rmii", 0x20, 0x01, PADS(pads_rmii), true },
        { "ethernet rmii, MCU only", 0x60, 0x01, PADS(pads_rmii), true },
    };
#undef PADS
    g_autofree char *path = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    uint32_t reset[ARRAY_SIZE(all_pads)];
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (size_t i = 0; i < ARRAY_SIZE(all_pads); i++) {
        reset[i] = qtest_readl(qts, PADCONFIG(all_pads[i].wkup,
                                              all_pads[i].pad));
    }
    qtest_quit(qts);

    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *pins = g_strdup_printf(",mcu-bootmode=0x%x,"
                                                "main-bootmode=0x%x",
                                                c[i].mcu, c[i].main);

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = boot(path, pins);
        check_rom_pads(qts, reset, c[i].pads, c[i].n, c[i].pull);
        if (i == 0) {
            /* the ROM runs again after a system reset */
            qtest_system_reset(qts);
            check_rom_pads(qts, reset, c[i].pads, c[i].n, c[i].pull);
        }
        qtest_quit(qts);
    }
    unlink(path);
}

/*
 * Backup mode (TRM 4.1.2 Table 4-1 notes 2-3, 4.2.3 Figure 4-3,
 * 4.3.2.2 Table 4-9, 4.3.2.4 Table 4-11, 4.3.1 Table 4-6): when the
 * primary boot fails (no image on its medium, or an image the ROM
 * refuses) the ROM boots the backup mode BOOTMODE 3:1 names, and its boot
 * data say boot index 1. An OSPI primary with an empty
 * MCU_OSPI0: backup SPI (110) reads port 1 with BOOTMODE7 1 (Table 4-22
 * "6 (7)"), port 0 with 0; backup I2C (111) the EEPROM at 0x50 whatever
 * BOOTMODE4 (no config pin, Table 4-11); backup UART (011) waits for
 * its image over XMODEM, and backup none (000) tries nothing: the R5
 * stays in reset. A good primary boots with index 0 even when the backup
 * holds an image. MCU Only = 1, UART primary: Table 4-6's fixed backup
 * I2C, once the XMODEM receiver has aborted. The backup boot sets the
 * backup interface's pads after the
 * primary's (SPI port 1, Table 4-24).
 */
#define SBL_BACKUP_WORD     0x55667788
static void test_backup_mode(void)
{
    static const struct {
        const char *name;
        uint32_t mcu, main;
        bool p_img, p_bad;  /* primary (MCU_OSPI0): an image, refused */
        int b_where;        /* backup image: 0 none, 1 ospi1, 2 EEPROM */
        uint32_t ee_addr;
        int index;          /* boot index, -1 nothing boots */
    } c[] = {
        { "ospi empty, backup spi port 1", 0x208, 0x8c, 0, 0, 1, 0x50, 1 },
        { "ospi empty, backup spi port 0", 0x208, 0x0c, 0, 0, 1, 0x50, -1 },
        { "ospi empty, backup none", 0x208, 0x00, 0, 0, 1, 0x50, -1 },
        { "ospi good, backup spi port 1", 0x208, 0x8c, 1, 0, 1, 0x50, 0 },
        { "ospi refused, backup spi port 1", 0x208, 0x8c, 1, 1, 1, 0x50, 1 },
        { "ospi refused, backup none", 0x208, 0x00, 1, 1, 1, 0x50, -1 },
        { "ospi empty, backup i2c", 0x208, 0x0e, 0, 0, 2, 0x50, 1 },
        { "ospi cs1, backup i2c at 0x50", 0x208, 0x1e, 0, 0, 2, 0x50, 1 },
        { "ospi cs1, backup i2c, EEPROM at 0x51", 0x208, 0x1e, 0, 0, 2,
          0x51, -1 },
        { "ospi empty, backup uart", 0x208, 0x06, 0, 0, 1, 0x50, -1 },
        { "MCU only uart, backup i2c", 0x278, 0x00, 0, 0, 2, 0x50, 1 },
    };
    static const uint8_t sbl_b[8] = { 0xfe, 0xff, 0xff, 0xea,
                                      0x88, 0x77, 0x66, 0x55 };
    g_autofree char *good = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    g_autofree char *bimg = tiboot3_sbl(MSRAM, 0, sbl_b, sizeof(sbl_b));
    g_autofree char *bad = NULL;
    g_autofree gchar *data = NULL;
    gsize len = 0;
    uint32_t reset[ARRAY_SIZE(all_pads)];
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (size_t i = 0; i < ARRAY_SIZE(all_pads); i++) {
        reset[i] = qtest_readl(qts, PADCONFIG(all_pads[i].wkup,
                                              all_pads[i].pad));
    }
    qtest_quit(qts);

    /* a degenerate-key image with its SBL's last byte off: refused */
    cert_kind = KEY_DEGENERATE;
    bad = tiboot3_sbl(MSRAM, 0, sbl8, sizeof(sbl8));
    cert_kind = KEY_PLAIN;
    g_assert_true(g_file_get_contents(bad, &data, &len, NULL));
    data[len - 1] ^= 0xff;
    g_assert_true(g_file_set_contents(bad, data, len, NULL));

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_autofree char *f0 = medium_file(!c[i].p_img ? NULL :
                                          c[i].p_bad ? bad : good, 0,
                                          MEDIUM_MT35X_SIZE);
        g_autofree char *f1 = medium_file(c[i].b_where == 1 ? bimg : NULL,
                                          0, MEDIUM_FLASH_SIZE);
        g_autofree char *ee = c[i].b_where == 2 ? g_strdup_printf(
                                  ",i2c-boot-eeprom=%s,i2c-boot-eeprom-addr=%u",
                                  bimg, c[i].ee_addr) : g_strdup("");
        uint32_t word = c[i].index < 0 ? 0 :
                        c[i].index == 0 ? 0x44332211 : SBL_BACKUP_WORD;
        char magic[8] = { 0 };

        g_test_message("%s: MCU_BOOTMODE 0x%03x BOOTMODE 0x%02x", c[i].name,
                       c[i].mcu, c[i].main);
        qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                          "mcu-bootmode=0x%x,main-bootmode=0x%x,"
                          "ospi0-flash=mt35xu01g%s "
                          "-drive if=mtd,index=0,format=raw,file=%s "
                          "-drive if=mtd,index=1,format=raw,file=%s",
                          c[i].mcu, c[i].main, ee, f0, f1);
        if (c[i].mcu & 0x40) {
            /*
             * UART primary: the receiver pings for 10 ack timeouts of
             * 3 s (Table 4-72), then the ROM aborts it for the backup
             */
            g_assert_cmphex(qtest_readl(qts, MSRAM), ==, 0);
            qtest_clock_step(qts, 31000000000LL);
        }
        g_assert_cmphex(qtest_readl(qts, MSRAM), ==,
                        c[i].index >= 0 ? 0xeafffffe : 0);
        g_assert_cmphex(qtest_readl(qts, MSRAM + 4), ==, word);
        qtest_memread(qts, ROM_EXTBOOT_DATA, magic, 7);
        g_assert_cmpstr(magic, ==, c[i].index >= 0 ? "EXTBOOT" : "");
        g_assert_cmpuint(qtest_readl(qts, ROM_BOOT_INDEX), ==,
                         c[i].index > 0 ? c[i].index : 0);
        if (i == 0) {
            check_rom_pads(qts, reset, pads_ospi0_spi1,
                           ARRAY_SIZE(pads_ospi0_spi1), true);
            /* the ROM runs again after a system reset */
            qtest_system_reset(qts);
            check_rom_pads(qts, reset, pads_ospi0_spi1,
                           ARRAY_SIZE(pads_ospi0_spi1), true);
        }
        qtest_quit(qts);
        unlink(f0);
        unlink(f1);
    }
    unlink(bad);
    unlink(bimg);
    unlink(good);
}

/*
 * Ethernet boot (TRM SPRUJ52E 4.6.6, Table 4-69): the ROM stand-in's
 * BOOTP/TFTP client on MCU_CPSW0 port 1, here a socket netdev with the
 * test as the BOOTP and TFTP server. MCU_BOOTMODE[5:3] = 100: RGMII.
 */
#define EN_MAC              "02:12:34:56:78:9a"
#define EN_YIADDR           0xc0a8010a      /* 192.168.1.10 */
#define EN_SIADDR           0xc0a80101      /* 192.168.1.1 */
#define EN_SPORT            3000            /* the server's TFTP port */

static const uint8_t en_mac[6] = { 0x02, 0x12, 0x34, 0x56, 0x78, 0x9a };
static const uint8_t en_smac[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };

typedef struct EnHost {
    QTestState *qts;
    int fd;
} EnHost;

static void en_open(EnHost *h)
{
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    h->fd = sv[0];
    h->qts = qtest_initf("-machine j784s4-evm,tiboot3=medium,"
                         "mcu-bootmode=0x20,main-bootmode=0x00 -nodefaults "
                         "-nic socket,fd=%d,mac=" EN_MAC, sv[1]);
    close(sv[1]);
}

static void en_close(EnHost *h)
{
    qtest_quit(h->qts);
    close(h->fd);
}

/* The next frame the ROM sends within @ms of virtual time; -1 if none */
static int en_recv(EnHost *h, uint8_t *buf, size_t max, int ms)
{
    uint32_t be;

    for (int i = 0; i < ms; i++) {
        if (recv(h->fd, &be, 4, MSG_DONTWAIT) == 4) {
            uint32_t len = be32_to_cpu(be);

            g_assert(len <= max);
            g_assert_cmpint(recv(h->fd, buf, len, MSG_WAITALL), ==, len);
            return len;
        }
        qtest_clock_step(h->qts, 1000000);
    }
    return -1;
}

/* A frame to the ROM: Ethernet II (@type) IPv4 UDP unless @type isn't */
static void en_send(EnHost *h, uint16_t type, uint16_t frag, uint32_t src,
                    uint32_t dst, uint16_t sport, uint16_t dport,
                    const uint8_t *d, size_t len)
{
    uint8_t f[1600] = { 0 };
    uint8_t *ip = f + 14, *u = ip + 20;
    uint32_t n = 14 + 20 + 8 + len, be = cpu_to_be32(n);

    memcpy(f, en_mac, 6);
    memcpy(f + 6, en_smac, 6);
    stw_be_p(f + 12, type);
    ip[0] = 0x45;
    stw_be_p(ip + 2, 20 + 8 + len);
    stw_be_p(ip + 6, frag);
    ip[8] = 64;
    ip[9] = 17;
    stl_be_p(ip + 12, src);
    stl_be_p(ip + 16, dst);
    stw_be_p(u, sport);
    stw_be_p(u + 2, dport);
    stw_be_p(u + 4, 8 + len);
    memcpy(u + 8, d, len);
    g_assert_cmpint(send(h->fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd, f, n, 0), ==, (ssize_t)n);
}

static void en_bootp_reply(uint8_t *b)
{
    memset(b, 0, 300);
    b[0] = 2;
    b[1] = 1;
    b[2] = 6;
    stl_be_p(b + 4, 1);
    stl_be_p(b + 16, EN_YIADDR);
    stl_be_p(b + 20, EN_SIADDR);
    memcpy(b + 28, en_mac, 6);
    strcpy((char *)b + 108, "tiboot3.bin");
    stl_be_p(b + 236, 0x63825363);
    b[240] = 255;
}

/* The ROM's BOOTP request (4.6.6.2.1.2.1-4.6.6.2.1.2.4) */
static void en_check_bootp(const uint8_t *f, int n)
{
    static const uint8_t opt[] = {
        60, 16, 'T', 'I', ' ', 'K', '3', ' ', 'B', 'o', 'o', 't', 'p', ' ',
        'B', 'o', 'o', 't', 61, 7, 1, 0x02, 0x12, 0x34, 0x56, 0x78, 0x9a, 255
    };
    const uint8_t *ip = f + 14, *u = ip + 20, *b = u + 8;

    g_assert_cmpint(n, >=, 14 + 20 + 8 + 300);
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex(f[i], ==, 0xff);
    }
    g_assert_cmpmem(f + 6, 6, en_mac, 6);
    g_assert_cmphex(lduw_be_p(f + 12), ==, 0x0800);
    g_assert_cmphex(ip[0], ==, 0x45);
    g_assert_cmpuint(lduw_be_p(ip + 4), ==, 1);         /* ID */
    g_assert_cmphex(ip[8], ==, 0x10);                   /* TTL */
    g_assert_cmpuint(ip[9], ==, 17);
    g_assert_cmphex((uint32_t)ldl_be_p(ip + 12), ==, 0);
    g_assert_cmphex((uint32_t)ldl_be_p(ip + 16), ==, 0xffffffff);
    g_assert_cmpuint(lduw_be_p(u), ==, 68);
    g_assert_cmpuint(lduw_be_p(u + 2), ==, 67);
    g_assert_cmpuint(b[0], ==, 1);
    g_assert_cmpuint(b[1], ==, 1);
    g_assert_cmpuint(b[2], ==, 6);
    g_assert_cmphex((uint32_t)ldl_be_p(b + 4), ==, 1);            /* xid */
    g_assert_cmpmem(b + 28, 6, en_mac, 6);              /* chaddr */
    g_assert_cmphex((uint32_t)ldl_be_p(b + 236), ==, 0x63825363);
    g_assert_cmpmem(b + 240, sizeof(opt), opt, sizeof(opt));
}

/*
 * The ROM broadcasts its BOOTP request; a reply in a VLAN-tagged frame,
 * an 802.3 frame or an IP fragment is dropped (4.6.6.2.1.1); the good
 * reply gets a TFTP read request for its boot file to its server, each
 * DATA block an ACK (a repeated one ACKed, not taken twice), and after
 * the short last block the image boots: the SBL at its destAddr,
 * "EXTBOOT" and boot index 0 (4.6.6.3).
 */
static void test_eth_boot(void)
{
    g_autoptr(GByteArray) img = xm_image(xm_prog, ARRAY_SIZE(xm_prog), 3000);
    uint8_t f[1600], b[300], d[516];
    char magic[8] = { 0 };
    uint16_t rport, blk;
    size_t off;
    int n;
    EnHost h;

    g_assert_cmpuint(img->len % 512, !=, 0);
    en_open(&h);
    n = en_recv(&h, f, sizeof(f), 50);
    g_assert_cmpint(n, >, 0);
    en_check_bootp(f, n);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);

    en_bootp_reply(b);
    en_send(&h, 0x8100, 0, EN_SIADDR, 0xffffffff, 67, 68, b, 300);
    en_send(&h, 0x0130, 0, EN_SIADDR, 0xffffffff, 67, 68, b, 300);
    en_send(&h, 0x0800, 0x2000, EN_SIADDR, 0xffffffff, 67, 68, b, 300);
    /* dropped: nothing until the next BOOTP request, 4 s on */
    n = en_recv(&h, f, sizeof(f), 5000);
    g_assert_cmpint(n, >, 0);
    en_check_bootp(f, n);

    en_send(&h, 0x0800, 0, EN_SIADDR, 0xffffffff, 67, 68, b, 300);
    n = en_recv(&h, f, sizeof(f), 50);
    g_assert_cmpint(n, >=, 14 + 20 + 8 + 2 + 12 + 6);
    g_assert_cmpmem(f, 6, en_smac, 6);
    g_assert_cmphex((uint32_t)ldl_be_p(f + 26), ==, EN_YIADDR);
    g_assert_cmphex((uint32_t)ldl_be_p(f + 30), ==, EN_SIADDR);
    g_assert_cmpuint(lduw_be_p(f + 36), ==, 69);
    rport = lduw_be_p(f + 34);
    g_assert_cmpuint(lduw_be_p(f + 42), ==, 1);         /* RRQ */
    g_assert_cmpmem(f + 44, 18, "tiboot3.bin\0octet\0", 18);

    for (off = 0, blk = 1; ; blk++) {
        size_t len = MIN(512, img->len - off);

        stw_be_p(d, 3);
        stw_be_p(d + 2, blk);
        memcpy(d + 4, img->data + off, len);
        en_send(&h, 0x0800, 0, EN_SIADDR, EN_YIADDR, EN_SPORT, rport, d,
                len + 4);
        n = en_recv(&h, f, sizeof(f), 50);
        g_assert_cmpint(n, >, 0);
        g_assert_cmpuint(lduw_be_p(f + 36), ==, EN_SPORT);
        g_assert_cmpuint(lduw_be_p(f + 42), ==, 4);     /* ACK */
        g_assert_cmpuint(lduw_be_p(f + 44), ==, blk);
        if (blk == 1) {
            /* our ACK lost: block 1 again, ACKed, not taken twice */
            en_send(&h, 0x0800, 0, EN_SIADDR, EN_YIADDR, EN_SPORT, rport,
                    d, len + 4);
            n = en_recv(&h, f, sizeof(f), 50);
            g_assert_cmpint(n, >, 0);
            g_assert_cmpuint(lduw_be_p(f + 44), ==, 1);
        }
        off += len;
        if (len < 512) {
            break;
        }
        g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);
    }
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, xm_prog[0]);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM + 16), ==, A_B_SELF);
    qtest_memread(h.qts, ROM_EXTBOOT_DATA, magic, 7);
    g_assert_cmpstr(magic, ==, "EXTBOOT");
    g_assert_cmphex(qtest_readl(h.qts, ROM_BOOT_INDEX), ==, 0);
    en_close(&h);
}

/*
 * No BOOTP server: a request every BOOTP timeout (4 s), the first and
 * 10 retries (Table 4-69), each with IPv4 ID 1; then the Ethernet boot
 * fails, nothing more is sent and nothing boots.
 */
static void test_eth_bootp_retry(void)
{
    uint8_t f[1600];
    int64_t last = 0;
    int count = 0, n;
    EnHost h;

    en_open(&h);
    while ((n = en_recv(&h, f, sizeof(f), 4100)) > 0) {
        int64_t now = qtest_clock_step(h.qts, 0 + 1);

        en_check_bootp(f, n);
        if (count) {
            g_assert_cmpint(now - last, >=, 3990000000LL);
            g_assert_cmpint(now - last, <=, 4010000000LL);
        }
        last = now;
        g_assert_cmpint(++count, <=, 11);
    }
    g_assert_cmpint(count, ==, 11);
    g_assert_cmphex(qtest_readl(h.qts, MSRAM), ==, 0);
    en_close(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-bootrom/ospi-bist-pins", test_ospi_bist_pins);
    qtest_add_func("/j784s4-bootrom/boot-modes", test_boot_modes);
    qtest_add_func("/j784s4-bootrom/config-pins", test_config_pins);
    qtest_add_func("/j784s4-bootrom/medium", test_medium);
    qtest_add_func("/j784s4-bootrom/medium-ports", test_medium_ports);
    qtest_add_func("/j784s4-bootrom/emmc-boot-op", test_emmc_boot_op);
    qtest_add_func("/j784s4-bootrom/mmcsd-fs", test_mmcsd_fs);
    qtest_add_func("/j784s4-bootrom/i2c-boot", test_i2c_boot);
    qtest_add_func("/j784s4-bootrom/ospi-protocol", test_ospi_protocol);
    qtest_add_func("/j784s4-bootrom/uart-boot", test_uart_boot);
    qtest_add_func("/j784s4-bootrom/eth-boot", test_eth_boot);
    qtest_add_func("/j784s4-bootrom/eth-bootp-retry",
                   test_eth_bootp_retry);
    qtest_add_func("/j784s4-bootrom/uart-ping", test_uart_ping);
    qtest_add_func("/j784s4-bootrom/uart-errors", test_uart_errors);
    qtest_add_func("/j784s4-bootrom/spi-protocols", test_spi_protocols);
    qtest_add_func("/j784s4-bootrom/rom-pads", test_rom_pads);
    qtest_add_func("/j784s4-bootrom/backup-mode", test_backup_mode);
    qtest_add_func("/j784s4-bootrom/image", test_image);
    qtest_add_func("/j784s4-bootrom/gp-integrity", test_gp_integrity);
    qtest_add_func("/j784s4-bootrom/degenerate-key", test_degenerate_key);
    qtest_add_func("/j784s4-bootrom/image-integrity", test_image_integrity);
    qtest_add_func("/j784s4-bootrom/boot-image-range", test_boot_image_range);
    qtest_add_func("/j784s4-bootrom/boot-info", test_boot_info);
    qtest_add_func("/j784s4-bootrom/msram", test_msram);
    qtest_add_func("/j784s4-bootrom/core-opts-split", test_core_opts_split);
    qtest_add_func("/j784s4-bootrom/dev-boot-split", test_dev_boot_split);
    qtest_add_func("/j784s4-bootrom/dev-boot-thumb", test_dev_boot_thumb);
    qtest_add_func("/j784s4-bootrom/no-boot-pll", test_no_boot_pll);
    qtest_add_func("/j784s4-bootrom/no-boot-pllctrl",
                   test_no_boot_pllctrl);
    qtest_add_func("/j784s4-bootrom/comp-rules", test_comp_rules);
    qtest_add_func("/j784s4-bootrom/comp-order", test_comp_order);
    qtest_add_func("/j784s4-bootrom/load-overlap", test_load_overlap);
    qtest_add_func("/j784s4-bootrom/both-formats", test_both_formats);
    qtest_add_func("/j784s4-bootrom/both-formats-integ",
                   test_both_formats_integ);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-bootrom/r5-start", test_r5_start);
        qtest_add_func("/j784s4-bootrom/r5-thumb", test_r5_thumb);
        qtest_add_func("/j784s4-bootrom/warm-reset", test_warm_reset);
        qtest_add_func("/j784s4-bootrom/medium-run", test_medium_run);
        qtest_add_func("/j784s4-bootrom/backup-boot", test_backup_boot);
        qtest_add_func("/j784s4-bootrom/backup-decode", test_backup_decode);
        qtest_add_func("/j784s4-bootrom/uart-r5", test_uart_r5);
    }
    return g_test_run();
}
