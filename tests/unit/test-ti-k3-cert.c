/*
 * Unit tests for the TI K3 boot certificate parser and RSA verify
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Vectors: made at build time into the build tree's tests/data/ti-k3-cert
 * by tests/data/ti-k3-cert/mk-certs.py with fresh test-only keys (see the
 * README there; skipped without the host openssl) and, when
 * present, TI's real SDK boot images: $J784S4_SDK_BOOT_DIR, else
 * the folder ti-sdk-11.02.02.05-boot in a downloads folder beside the
 * source tree (the
 * directory holding files/ and fit-images/); skipped if absent.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/misc/ti-k3-cert.h"

typedef struct Blob {
    uint8_t *p;
    size_t len;
} Blob;

static bool load_path(const char *path, Blob *b)
{
    gchar *data = NULL;
    gsize len = 0;

    if (!g_file_get_contents(path, &data, &len, NULL)) {
        return false;
    }
    b->p = (uint8_t *)data;
    b->len = len;
    return true;
}

/* the generated vectors: <build>/tests/data/ti-k3-cert */
static char *vector_path(const char *name)
{
    return g_test_build_filename(G_TEST_BUILT, "..", "data", "ti-k3-cert",
                                 name, NULL);
}

static Blob load(const char *name)
{
    g_autofree char *path = vector_path(name);
    Blob b;

    if (!load_path(path, &b)) {
        g_error("missing test vector %s", path);
    }
    return b;
}

static void parse_ok(const Blob *b, TiK3Cert *c)
{
    Error *err = NULL;

    if (ti_k3_cert_parse(b->p, b->len, c, &err) < 0) {
        g_error("parse: %s", error_get_pretty(err));
    }
}

static void sig_ok(const TiK3Cert *c, const TiK3RsaKey *key)
{
    Error *err = NULL;

    if (ti_k3_cert_verify_sig(c, key, &err) < 0) {
        g_error("verify: %s", error_get_pretty(err));
    }
}

static void sig_bad(const TiK3Cert *c, const TiK3RsaKey *key)
{
    Error *err = NULL;

    g_assert_cmpint(ti_k3_cert_verify_sig(c, key, &err), ==, -1);
    g_assert_nonnull(err);
    g_test_message("expected failure: %s", error_get_pretty(err));
    error_free(err);
}

static void payload_hash(const TiK3Cert *c, const Blob *b, bool good)
{
    Error *err = NULL;
    const uint8_t *pl = b->p + c->der.len;
    int r = ti_k3_cert_check_hash(c, -1, pl, b->len - c->der.len, &err);

    if (good && r < 0) {
        g_error("hash: %s", error_get_pretty(err));
    }
    if (!good) {
        g_assert_cmpint(r, ==, -1);
        error_free(err);
    }
}

/* e = 1 with an all-ones modulus: the signature is the PKCS#1 encoding */
static void test_rsa_e1(void)
{
    static const uint8_t e1[] = { 1 };
    static const uint8_t di512[] = {
        0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
        0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40,
    };
    uint8_t n[128], sig[128];
    const char *msg = "boot me";
    TiK3RsaKey key = { { n, sizeof(n) }, { e1, 1 } };
    Error *err = NULL;
    size_t ps = 128 - 3 - sizeof(di512) - 64;

    memset(n, 0xff, sizeof(n));
    sig[0] = 0;
    sig[1] = 1;
    memset(sig + 2, 0xff, ps);
    sig[2 + ps] = 0;
    memcpy(sig + 3 + ps, di512, sizeof(di512));
    g_assert_cmpint(ti_k3_sha(TI_K3_SHA_512, (const uint8_t *)msg,
                              strlen(msg), sig + 64, &error_abort), ==, 0);
    g_assert_cmpint(ti_k3_rsa_verify_pkcs1(&key, TI_K3_SHA_512,
                                           (const uint8_t *)msg, strlen(msg),
                                           sig, sizeof(sig), &error_abort),
                    ==, 0);
    sig[127] ^= 1;
    g_assert_cmpint(ti_k3_rsa_verify_pkcs1(&key, TI_K3_SHA_512,
                                           (const uint8_t *)msg, strlen(msg),
                                           sig, sizeof(sig), &err), ==, -1);
    error_free(err);
    err = NULL;
    /* even modulus rejected */
    n[127] = 0xfe;
    g_assert_cmpint(ti_k3_rsa_verify_pkcs1(&key, TI_K3_SHA_512,
                                           (const uint8_t *)msg, strlen(msg),
                                           sig, sizeof(sig), &err), ==, -1);
    error_free(err);
}

static void check_fit_fields(const TiK3Cert *c)
{
    g_assert_cmphex(c->present, ==, TI_K3_EXT_SWRV | TI_K3_EXT_BOOT |
                    TI_K3_EXT_INTEGRITY | TI_K3_EXT_LOAD |
                    TI_K3_EXT_FIREWALL);
    g_assert_cmpuint(c->swrv, ==, 3);
    g_assert_cmpuint(c->boot.proc_id, ==, 32);
    g_assert_cmphex(c->boot.reset_vec, ==, 0x80080000);
    g_assert_cmpuint(c->integrity.image_size, ==, 4096);
    g_assert_cmphex(c->load.dest_addr, ==, 0x80080000);
    g_assert_cmpuint(c->load.auth_in_place, ==, 2);
    g_assert_cmpuint(c->firewall.num_config, ==, 2);
    g_assert_cmpuint(c->firewall.entry[0].fwl_id, ==, 257);
    g_assert_cmpuint(c->firewall.entry[0].region, ==, 1);
    g_assert_cmphex(c->firewall.entry[0].control, ==, 0x31a);
    g_assert_cmpuint(c->firewall.entry[0].n_perm, ==, 2);
    g_assert_cmphex(c->firewall.entry[0].perm[0], ==, 0xc3ffff);
    g_assert_cmphex(c->firewall.entry[0].start, ==, 0x70000000);
    g_assert_cmphex(c->firewall.entry[0].end, ==, 0x7001ffff);
    g_assert_cmpuint(c->firewall.entry[1].fwl_id, ==, 4);
    g_assert_cmphex(c->firewall.entry[1].perm[0], ==, 0xffffff);
    g_assert_cmphex(c->firewall.entry[1].end, ==, 0x8fffffff);
}

typedef struct GoodCase {
    const char *file;
    TiK3SigScheme scheme;
    TiK3Sha sha;
    size_t nlen;
    int salt;
} GoodCase;

static const GoodCase good_cases[] = {
    { "pkcs1-sha256.bin", TI_K3_SIG_PKCS1V15, TI_K3_SHA_256, 512, -1 },
    { "pkcs1-sha384.bin", TI_K3_SIG_PKCS1V15, TI_K3_SHA_384, 512, -1 },
    { "pkcs1-sha512.bin", TI_K3_SIG_PKCS1V15, TI_K3_SHA_512, 512, -1 },
    { "pss-sha512.bin", TI_K3_SIG_PSS, TI_K3_SHA_512, 512, 64 },
    { "pss-sha384-salt0.bin", TI_K3_SIG_PSS, TI_K3_SHA_384, 512, 0 },
    { "pss-sha256-b.bin", TI_K3_SIG_PSS, TI_K3_SHA_256, 256, 32 },
};

static void test_good(const void *opaque)
{
    const GoodCase *g = opaque;
    Blob b = load(g->file);
    TiK3Cert c;

    parse_ok(&b, &c);
    g_assert_cmpint(c.sig_scheme, ==, g->scheme);
    g_assert_cmpint(c.sig_hash, ==, g->sha);
    g_assert_cmpint(c.integrity.sha, ==, g->sha);
    g_assert_cmpuint(c.key.n.len, ==, g->nlen);
    g_assert_cmpuint(c.key.e.len, ==, 3);
    if (g->salt >= 0) {
        g_assert_cmpuint(c.pss_salt_len, ==, g->salt);
        g_assert_cmpint(c.pss_mgf_hash, ==, g->sha);
    }
    check_fit_fields(&c);
    sig_ok(&c, NULL);
    payload_hash(&c, &b, true);
    /* strict (RSA-4096, PKCS#1 v1.5, SHA-512): pkcs1-sha512.bin only */
    g_assert_cmpint(ti_k3_cert_check_strict(&c, NULL), ==,
                    g->scheme == TI_K3_SIG_PKCS1V15 &&
                    g->sha == TI_K3_SHA_512 && g->nlen == 512 ? 0 : -1);
    g_free(b.p);
}

/* PSS: the declared saltLength (32) is enforced; the signature used 64 */
static void test_pss_salt_mismatch(void)
{
    Blob b = load("pss-salt-mismatch.bin");
    TiK3Cert c;

    parse_ok(&b, &c);
    g_assert_cmpint(c.sig_scheme, ==, TI_K3_SIG_PSS);
    g_assert_cmpuint(c.pss_salt_len, ==, 32);
    sig_bad(&c, NULL);
    c.pss_salt_len = 64;
    sig_ok(&c, NULL);
    c.pss_salt_len = 0x80000040u;       /* no "any" through an int cast */
    sig_bad(&c, NULL);
    g_free(b.p);
}

static void test_tampered(void)
{
    Blob pl = load("tampered-payload.bin"), tbs = load("tampered-tbs.bin");
    Blob wk = load("wrong-key.bin"), kb = load("pss-sha256-b.bin");
    Blob ka = load("pkcs1-sha512.bin");
    TiK3Cert c, cb, ca;
    uint8_t h1[64], h2[64];

    parse_ok(&pl, &c);
    sig_ok(&c, NULL);                   /* the cert itself is fine */
    payload_hash(&c, &pl, false);
    /* payload size must match imageSize too */
    payload_hash(&c, &(Blob){ pl.p, pl.len - 1 }, false);

    parse_ok(&tbs, &c);
    sig_bad(&c, NULL);

    parse_ok(&kb, &cb);
    parse_ok(&ka, &ca);
    parse_ok(&wk, &c);
    sig_bad(&c, NULL);                  /* own key A, signed by B */
    sig_ok(&c, &cb.key);
    sig_bad(&ca, &cb.key);              /* A's cert with B's key */

    /* key hashes: same key A gives the same hash, the variants differ */
    ti_k3_cert_key_hash(&c, false, h1, &error_abort);
    ti_k3_cert_key_hash(&ca, false, h2, &error_abort);
    g_assert_cmpmem(h1, 64, h2, 64);
    ti_k3_cert_key_hash(&ca, true, h2, &error_abort);
    g_assert_true(memcmp(h1, h2, 64) != 0);
    g_free(pl.p);
    g_free(tbs.p);
    g_free(wk.p);
    g_free(kb.p);
    g_free(ka.p);
}

static void test_rom(void)
{
    Blob b = load("rom.bin");
    static const uint32_t type[] = { 1, 2, 18 }, size[] = { 1000, 2000, 300 };
    static const uint64_t dest[] = { 0x41c00000, 0x40000, 0x66800 };
    TiK3Cert c;
    size_t off;
    int i;

    parse_ok(&b, &c);
    sig_ok(&c, NULL);
    g_assert_cmphex(c.present, ==, TI_K3_EXT_SWRV | TI_K3_EXT_DEBUG |
                    TI_K3_EXT_EXT_BOOT_INFO | TI_K3_EXT_EXT_ENC_INFO);
    g_assert_cmpuint(c.swrv, ==, 1);
    g_assert_cmpuint(c.debug.type, ==, 4);
    g_assert_cmpuint(c.debug.uid.len, ==, 32);
    g_assert_cmpuint(c.ext_boot_info.ext_img_size, ==, 3300);
    g_assert_cmpuint(c.ext_boot_info.num_comp, ==, 3);
    g_assert_cmpuint(c.ext_enc_info.num_comp, ==, 1);
    g_assert_cmpuint(c.ext_enc_info.comp[0].comp_num, ==, 1);
    g_assert_cmphex(c.ext_enc_info.comp[0].iv.p[0], ==, 0x47);
    g_assert_cmpuint(c.ext_enc_info.comp[0].salt.len, ==, 16);
    off = c.der.len;
    for (i = 0; i < 3; i++) {
        const TiK3CertComp *k = &c.ext_boot_info.comp[i];
        Error *err = NULL;

        g_assert_cmpuint(k->comp_type, ==, type[i]);
        g_assert_cmphex(k->dest_addr, ==, dest[i]);
        g_assert_cmpuint(k->comp_size, ==, size[i]);
        g_assert_cmpint(k->sha, ==, i == 2 ? TI_K3_SHA_384 : TI_K3_SHA_512);
        g_assert_cmpint(ti_k3_cert_check_hash(&c, i, b.p + off, size[i],
                                              &error_abort), ==, 0);
        b.p[off] ^= 1;
        g_assert_cmpint(ti_k3_cert_check_hash(&c, i, b.p + off, size[i],
                                              &err), ==, -1);
        error_free(err);
        b.p[off] ^= 1;
        off += size[i];
    }
    g_assert_cmpuint(c.ext_boot_info.comp[0].boot_core, ==, 16);
    g_free(b.p);
}

static void test_legacy(void)
{
    Blob b = load("legacy.bin");
    TiK3Cert c;

    parse_ok(&b, &c);
    sig_ok(&c, NULL);
    g_assert_cmphex(c.present, ==, TI_K3_EXT_BOOT_INFO |
                    TI_K3_EXT_IMAGE_INTEG | TI_K3_EXT_SWRV |
                    TI_K3_EXT_ENCRYPTION);
    g_assert_cmpuint(c.boot_info.cert_type, ==, 1);
    g_assert_cmpuint(c.boot_info.boot_core, ==, 16);
    g_assert_cmphex(c.boot_info.dest_addr, ==, 0x41c00000);
    g_assert_cmpuint(c.boot_info.image_size, ==, 777);
    g_assert_cmpint(c.image_integrity.sha, ==, TI_K3_SHA_256);
    g_assert_cmphex(c.encryption.iv.p[15], ==, 0x11);
    g_assert_cmphex(c.encryption.rand_string.p[31], ==, 0x22);
    payload_hash(&c, &b, true);
    g_free(b.p);
}

static void test_malformed(void)
{
    static const char *const bad[] = {
        "bad-truncated.der", "bad-long-length.der", "bad-numcomp6.der",
        "bad-negative-swrv.der", "bad-short-sha.der", "bad-sha1-oid.der",
    };
    size_t i;

    for (i = 0; i < ARRAY_SIZE(bad); i++) {
        Blob b = load(bad[i]);
        TiK3Cert c;
        Error *err = NULL;

        g_assert_cmpint(ti_k3_cert_parse(b.p, b.len, &c, &err), ==, -1);
        g_assert_nonnull(err);
        g_test_message("%s: %s", bad[i], error_get_pretty(err));
        error_free(err);
        g_free(b.p);
    }
}

/*
 * Every truncation of a good certificate fails to parse; every single-byte
 * corruption either parses or fails cleanly.  Each try works on an
 * exactly sized copy, so a read past the end shows under ASan/valgrind.
 */
static void test_fuzz(void)
{
    static const char *const files[] = { "rom.bin", "pkcs1-sha512.bin",
                                         "pss-sha512.bin", "legacy.bin" };
    size_t f, i;

    for (f = 0; f < ARRAY_SIZE(files); f++) {
        Blob b = load(files[f]);
        TiK3Cert c;
        size_t len;

        parse_ok(&b, &c);
        len = c.der.len;
        for (i = 0; i < len; i++) {
            g_autofree uint8_t *cut = g_memdup2(b.p, i);
            Error *err = NULL;

            g_assert_cmpint(ti_k3_cert_parse(cut, i, &c, &err), ==, -1);
            error_free(err);
        }
        for (i = 0; i < len; i++) {
            g_autofree uint8_t *mod = g_memdup2(b.p, len);
            static const uint8_t x[] = { 0x01, 0x80, 0xff };
            size_t j;

            for (j = 0; j < ARRAY_SIZE(x); j++) {
                Error *err = NULL;

                mod[i] = b.p[i] ^ x[j];
                if (ti_k3_cert_parse(mod, len, &c, &err) < 0) {
                    error_free(err);
                } else if (j == 0 && i % 3 == 0 && i >= 16 && i < c.tbs.len) {
                    /* a changed tbs byte must break the signature */
                    if (ti_k3_cert_verify_sig(&c, NULL, &err) == 0) {
                        g_error("%s: byte %zu ^ 0x%x still verifies",
                                files[f], i, x[j]);
                    }
                    error_free(err);
                }
            }
        }
        g_free(b.p);
    }
}

static void test_no_vectors(void)
{
    g_test_skip("test vectors not built (no host openssl)");
}

/* ---- TI's own SDK images ---- */

static char *sdk_path(const char *rel)
{
    const char *dir = g_getenv("J784S4_SDK_BOOT_DIR");

    if (dir) {
        return g_build_filename(dir, rel, NULL);
    }
    return g_test_build_filename(G_TEST_DIST, "..", "..", "..", "downloads",
                                 "ti-sdk-11.02.02.05-boot", rel, NULL);
}

static void check_tiboot3(const char *rel, size_t nlen, size_t ncomp,
                          bool degenerate)
{
    g_autofree char *path = sdk_path(rel);
    Blob b;
    TiK3Cert c;
    size_t off, i;
    uint8_t kh[64];

    if (!load_path(path, &b)) {
        g_test_skip("TI SDK boot image not present");
        return;
    }
    parse_ok(&b, &c);
    g_assert_cmpint(c.sig_scheme, ==, TI_K3_SIG_PKCS1V15);
    g_assert_cmpint(c.sig_hash, ==, TI_K3_SHA_512);
    g_assert_cmpuint(c.key.n.len, ==, nlen);
    if (degenerate) {
        g_assert_cmpuint(c.key.e.len, ==, 1);
        g_assert_cmpuint(c.key.e.p[0], ==, 1);
    }
    g_assert_true(c.present & TI_K3_EXT_EXT_BOOT_INFO);
    g_assert_true(c.present & TI_K3_EXT_SWRV);
    g_assert_cmpuint(c.ext_boot_info.num_comp, ==, ncomp);
    sig_ok(&c, NULL);
    /* TI's HS images keep to the strict profile; the GP one does not */
    g_assert_cmpint(ti_k3_cert_check_strict(&c, NULL), ==,
                    degenerate ? -1 : 0);
    off = c.der.len;
    for (i = 0; i < c.ext_boot_info.num_comp; i++) {
        const TiK3CertComp *k = &c.ext_boot_info.comp[i];

        g_test_message("%s comp %zu: type 0x%x core %u dest 0x%" PRIx64
                       " size %" PRIu64, rel, i + 1, k->comp_type,
                       k->boot_core, k->dest_addr, k->comp_size);
        g_assert_cmpuint(k->comp_size, <=, b.len - off);
        g_assert_cmpint(ti_k3_cert_check_hash(&c, i, b.p + off, k->comp_size,
                                              &error_abort), ==, 0);
        off += k->comp_size;
    }
    ti_k3_cert_key_hash(&c, false, kh, &error_abort);
    g_test_message("%s: SHA-512(RSAPublicKey) starts %02x%02x%02x%02x", rel,
                   kh[0], kh[1], kh[2], kh[3]);
    g_free(b.p);
}

static void test_ti_hsfs(void)
{
    check_tiboot3("files/tiboot3-j784s4-hs-fs-evm.bin", 512, 5, false);
}

static void test_ti_hs(void)
{
    check_tiboot3("files/tiboot3-j784s4-hs-evm.bin", 512, 5, false);
}

static void test_ti_gp(void)
{
    check_tiboot3("files/tiboot3-j784s4-gp-evm.bin", 128, 4, true);
}

static void test_ti_fit(void)
{
    static const char *const fit[] = {
        "tispl-atf.bin", "tispl-tee.bin", "tispl-dm.bin", "tispl-spl.bin",
        "tispl-fdt-0.bin", "uboot-uboot.bin", "uboot-fdt-0.bin",
    };
    size_t i;

    for (i = 0; i < ARRAY_SIZE(fit); i++) {
        g_autofree char *rel = g_build_filename("fit-images", fit[i], NULL);
        g_autofree char *path = sdk_path(rel);
        Blob b;
        TiK3Cert c;

        if (!load_path(path, &b)) {
            g_test_skip("TI SDK FIT images not present");
            return;
        }
        parse_ok(&b, &c);
        g_assert_cmpint(ti_k3_cert_check_strict(&c, &error_abort), ==, 0);
        /* binman's header is about 0x6a0 bytes; the payload follows */
        g_assert_cmpuint(c.der.len, >=, 0x690);
        g_assert_cmpuint(c.der.len, <=, 0x6b0);
        g_assert_cmpuint(c.key.n.len, ==, 512);
        g_assert_true(c.present & TI_K3_EXT_INTEGRITY);
        g_assert_true(c.present & TI_K3_EXT_LOAD);
        sig_ok(&c, NULL);
        g_assert_cmpuint(c.integrity.image_size, <=, b.len - c.der.len);
        g_assert_cmpint(ti_k3_cert_check_hash(&c, -1, b.p + c.der.len,
                                              c.integrity.image_size,
                                              &error_abort), ==, 0);
        g_test_message("%s: swrv %u load 0x%" PRIx64 " auth_in_place %u "
                       "fwl %u size %" PRIu64, fit[i], c.swrv,
                       c.load.dest_addr, c.load.auth_in_place,
                       c.firewall.num_config, c.integrity.image_size);
        g_free(b.p);
    }
}

static void add_vector_tests(void)
{
    g_autofree char *probe = vector_path("pkcs1-sha512.bin");
    size_t i;

    if (!g_file_test(probe, G_FILE_TEST_EXISTS)) {
        g_test_add_func("/ti-k3-cert/vectors", test_no_vectors);
        return;
    }
    for (i = 0; i < ARRAY_SIZE(good_cases); i++) {
        g_autofree char *name = g_strdup_printf("/ti-k3-cert/good/%s",
                                                good_cases[i].file);
        g_test_add_data_func(name, &good_cases[i], test_good);
    }
    g_test_add_func("/ti-k3-cert/tampered", test_tampered);
    g_test_add_func("/ti-k3-cert/pss-salt-mismatch", test_pss_salt_mismatch);
    g_test_add_func("/ti-k3-cert/rom", test_rom);
    g_test_add_func("/ti-k3-cert/legacy", test_legacy);
    g_test_add_func("/ti-k3-cert/malformed", test_malformed);
    g_test_add_func("/ti-k3-cert/fuzz", test_fuzz);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-k3-cert/rsa-e1", test_rsa_e1);
    add_vector_tests();
    g_test_add_func("/ti-k3-cert/ti/hs-fs-tiboot3", test_ti_hsfs);
    g_test_add_func("/ti-k3-cert/ti/hs-tiboot3", test_ti_hs);
    g_test_add_func("/ti-k3-cert/ti/gp-tiboot3", test_ti_gp);
    g_test_add_func("/ti-k3-cert/ti/fit-images", test_ti_fit);
    return g_test_run();
}
