/*
 * TI K3 boot certificates: public-key RSA signature verification
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This QEMU build has neither nettle nor gcrypt, so qcrypto_akcipher has no
 * RSA.  A boot ROM model only needs the public operation: s^e mod n with a
 * public key, then a PKCS#1 v1.5 (RFC 8017 8.2.2, 9.2) or RSASSA-PSS (RFC
 * 8017 8.1.2, 9.1.2, MGF1 B.2.1) check.  No private-key operation exists
 * here.  Everything handled is public data, so the code is not constant
 * time.  The bignum is fixed width: 32-bit limbs, modulus up to
 * TI_K3_RSA_MAX_BITS, Montgomery multiplication (the modulus must be odd,
 * as every RSA modulus is).  Any public exponent up to the modulus size
 * works, including e = 1 (TI's degenerate key: s^1 = s, the signature is the
 * encoded message itself).  Hashes come from qcrypto_hash_bytes().
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "crypto/hash.h"
#include "hw/misc/ti-k3-cert.h"

#define LIMBS (TI_K3_RSA_MAX_BITS / 32)

typedef struct Mont {
    uint32_t n[LIMBS];
    uint32_t n0inv;     /* -n^-1 mod 2^32 */
    uint32_t r2[LIMBS]; /* R^2 mod n, R = 2^(32 k) */
    int k;              /* limbs in use */
} Mont;

size_t ti_k3_sha_len(TiK3Sha sha)
{
    switch (sha) {
    case TI_K3_SHA_256:
        return 32;
    case TI_K3_SHA_384:
        return 48;
    case TI_K3_SHA_512:
        return 64;
    default:
        return 0;
    }
}

static const char *sha_name(TiK3Sha sha)
{
    switch (sha) {
    case TI_K3_SHA_256:
        return "SHA-256";
    case TI_K3_SHA_384:
        return "SHA-384";
    case TI_K3_SHA_512:
        return "SHA-512";
    default:
        return "no hash";
    }
}

static int sha_algo(TiK3Sha sha, QCryptoHashAlgo *alg, Error **errp)
{
    switch (sha) {
    case TI_K3_SHA_256:
        *alg = QCRYPTO_HASH_ALGO_SHA256;
        return 0;
    case TI_K3_SHA_384:
        *alg = QCRYPTO_HASH_ALGO_SHA384;
        return 0;
    case TI_K3_SHA_512:
        *alg = QCRYPTO_HASH_ALGO_SHA512;
        return 0;
    default:
        error_setg(errp, "unsupported hash algorithm");
        return -1;
    }
}

static int sha_iov(TiK3Sha sha, const struct iovec *iov, size_t niov,
                   uint8_t *out, Error **errp)
{
    QCryptoHashAlgo alg;
    uint8_t *res = NULL;
    size_t reslen = 0;

    if (sha_algo(sha, &alg, errp) < 0) {
        return -1;
    }
    if (qcrypto_hash_bytesv(alg, iov, niov, &res, &reslen, errp) < 0) {
        return -1;
    }
    if (reslen != ti_k3_sha_len(sha)) {
        g_free(res);
        error_setg(errp, "%s: unexpected digest length %zu", sha_name(sha),
                   reslen);
        return -1;
    }
    memcpy(out, res, reslen);
    g_free(res);
    return 0;
}

int ti_k3_sha(TiK3Sha sha, const uint8_t *data, size_t len, uint8_t *out,
              Error **errp)
{
    struct iovec iov = { .iov_base = (void *)data, .iov_len = len };

    return sha_iov(sha, &iov, 1, out, errp);
}

/* big-endian bytes -> little-endian limbs, k limbs; false if it won't fit */
static bool from_bytes(uint32_t *x, int k, const uint8_t *p, size_t len)
{
    size_t i;

    memset(x, 0, k * sizeof(*x));
    for (i = 0; i < len; i++) {
        size_t bit = (len - 1 - i) * 8;
        if (bit / 32 >= (size_t)k) {
            if (p[i]) {
                return false;
            }
            continue;
        }
        x[bit / 32] |= (uint32_t)p[i] << (bit % 32);
    }
    return true;
}

static void to_bytes(const uint32_t *x, int k, uint8_t *p, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++) {
        size_t bit = (len - 1 - i) * 8;
        p[i] = bit / 32 < (size_t)k ? x[bit / 32] >> (bit % 32) : 0;
    }
}

static int cmp(const uint32_t *a, const uint32_t *b, int k)
{
    int i;

    for (i = k - 1; i >= 0; i--) {
        if (a[i] != b[i]) {
            return a[i] < b[i] ? -1 : 1;
        }
    }
    return 0;
}

/* a -= b, returns the borrow */
static uint32_t sub(uint32_t *a, const uint32_t *b, int k)
{
    uint64_t borrow = 0;
    int i;

    for (i = 0; i < k; i++) {
        uint64_t d = (uint64_t)a[i] - b[i] - borrow;
        a[i] = d;
        borrow = (d >> 32) & 1;
    }
    return borrow;
}

/* r = a * b * R^-1 mod n (CIOS); a, b < n; r may alias a or b */
static void mont_mul(const Mont *m, uint32_t *r, const uint32_t *a,
                     const uint32_t *b)
{
    uint32_t t[LIMBS + 2] = { 0 };
    int k = m->k, i, j;

    for (i = 0; i < k; i++) {
        uint64_t c = 0, s;
        uint32_t q;

        for (j = 0; j < k; j++) {
            s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c;
            t[j] = s;
            c = s >> 32;
        }
        s = (uint64_t)t[k] + c;
        t[k] = s;
        t[k + 1] = s >> 32;

        q = t[0] * m->n0inv;
        s = (uint64_t)t[0] + (uint64_t)q * m->n[0];
        c = s >> 32;
        for (j = 1; j < k; j++) {
            s = (uint64_t)t[j] + (uint64_t)q * m->n[j] + c;
            t[j - 1] = s;
            c = s >> 32;
        }
        s = (uint64_t)t[k] + c;
        t[k - 1] = s;
        t[k] = t[k + 1] + (s >> 32);
    }
    if (t[k] || cmp(t, m->n, k) >= 0) {
        sub(t, m->n, k);
    }
    memcpy(r, t, k * sizeof(*r));
}

static int mont_init(Mont *m, const TiK3RsaKey *key, Error **errp)
{
    uint32_t inv;
    int i, bits;

    if (!key->n.len || key->n.p[0] == 0) {
        error_setg(errp, "RSA: empty or unnormalised modulus");
        return -1;
    }
    if (key->n.len > TI_K3_RSA_MAX_BITS / 8) {
        error_setg(errp, "RSA: modulus of %zu bits is above %d",
                   key->n.len * 8, TI_K3_RSA_MAX_BITS);
        return -1;
    }
    if (!(key->n.p[key->n.len - 1] & 1)) {
        error_setg(errp, "RSA: even modulus");
        return -1;
    }
    if (key->n.len < 64) {
        error_setg(errp, "RSA: modulus of %zu bits is too small",
                   key->n.len * 8);
        return -1;
    }
    m->k = DIV_ROUND_UP(key->n.len, 4);
    from_bytes(m->n, m->k, key->n.p, key->n.len);

    /* Newton: inv = n0^-1 mod 2^32 (n0 odd) */
    inv = 1;
    for (i = 0; i < 5; i++) {
        inv *= 2 - m->n[0] * inv;
    }
    m->n0inv = -inv;

    /* R^2 mod n: start at 1 and double 2 * 32 k times, reducing */
    memset(m->r2, 0, sizeof(m->r2));
    m->r2[0] = 1;
    for (bits = 0; bits < 64 * m->k; bits++) {
        uint32_t top = m->r2[m->k - 1] >> 31;
        for (i = m->k - 1; i > 0; i--) {
            m->r2[i] = (m->r2[i] << 1) | (m->r2[i - 1] >> 31);
        }
        m->r2[0] <<= 1;
        if (top || cmp(m->r2, m->n, m->k) >= 0) {
            sub(m->r2, m->n, m->k);
        }
    }
    return 0;
}

int ti_k3_rsa_public(const TiK3RsaKey *key, const uint8_t *sig,
                     size_t sig_len, uint8_t *out, Error **errp)
{
    g_autofree Mont *m = g_new0(Mont, 1);
    uint32_t s[LIMBS], acc[LIMBS], one[LIMBS] = { 0 };
    size_t i;
    int b;

    if (mont_init(m, key, errp) < 0) {
        return -1;
    }
    if (!key->e.len || key->e.p[0] == 0 || key->e.len > key->n.len) {
        error_setg(errp, "RSA: bad public exponent");
        return -1;
    }
    if (sig_len != key->n.len) {
        error_setg(errp, "RSA: signature is %zu bytes, modulus %zu",
                   sig_len, key->n.len);
        return -1;
    }
    if (!from_bytes(s, m->k, sig, sig_len) || cmp(s, m->n, m->k) >= 0) {
        error_setg(errp, "RSA: signature representative out of range");
        return -1;
    }

    /* s into Montgomery form; acc = R mod n (Montgomery 1) */
    mont_mul(m, s, s, m->r2);
    one[0] = 1;
    mont_mul(m, acc, one, m->r2);
    for (i = 0; i < key->e.len; i++) {
        for (b = 7; b >= 0; b--) {
            mont_mul(m, acc, acc, acc);
            if (key->e.p[i] & (1u << b)) {
                mont_mul(m, acc, acc, s);
            }
        }
    }
    mont_mul(m, acc, acc, one);
    to_bytes(acc, m->k, out, key->n.len);
    return 0;
}

static const uint8_t digest_info_256[] = {
    0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
    0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20,
};
static const uint8_t digest_info_384[] = {
    0x30, 0x41, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
    0x03, 0x04, 0x02, 0x02, 0x05, 0x00, 0x04, 0x30,
};
static const uint8_t digest_info_512[] = {
    0x30, 0x51, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65,
    0x03, 0x04, 0x02, 0x03, 0x05, 0x00, 0x04, 0x40,
};

int ti_k3_rsa_verify_pkcs1(const TiK3RsaKey *key, TiK3Sha sha,
                           const uint8_t *msg, size_t msg_len,
                           const uint8_t *sig, size_t sig_len, Error **errp)
{
    const uint8_t *di;
    size_t di_len, hlen = ti_k3_sha_len(sha), k = key->n.len, t, ps;
    g_autofree uint8_t *em = NULL;
    g_autofree uint8_t *want = NULL;

    switch (sha) {
    case TI_K3_SHA_256:
        di = digest_info_256;
        di_len = sizeof(digest_info_256);
        break;
    case TI_K3_SHA_384:
        di = digest_info_384;
        di_len = sizeof(digest_info_384);
        break;
    case TI_K3_SHA_512:
        di = digest_info_512;
        di_len = sizeof(digest_info_512);
        break;
    default:
        error_setg(errp, "PKCS#1 v1.5: unsupported hash");
        return -1;
    }
    t = di_len + hlen;
    if (k < t + 11) {
        error_setg(errp, "PKCS#1 v1.5: modulus too short for %s",
                   sha_name(sha));
        return -1;
    }
    em = g_malloc(k);
    if (ti_k3_rsa_public(key, sig, sig_len, em, errp) < 0) {
        return -1;
    }
    want = g_malloc(k);
    ps = k - t - 3;
    want[0] = 0x00;
    want[1] = 0x01;
    memset(want + 2, 0xff, ps);
    want[2 + ps] = 0x00;
    memcpy(want + 3 + ps, di, di_len);
    if (ti_k3_sha(sha, msg, msg_len, want + 3 + ps + di_len, errp) < 0) {
        return -1;
    }
    if (memcmp(em, want, k - hlen) != 0) {
        error_setg(errp, "PKCS#1 v1.5: bad encoding (wrong key, hash "
                   "algorithm or corrupt signature)");
        return -1;
    }
    if (memcmp(em + k - hlen, want + k - hlen, hlen) != 0) {
        error_setg(errp, "PKCS#1 v1.5: %s digest mismatch", sha_name(sha));
        return -1;
    }
    return 0;
}

/* MGF1 (RFC 8017 B.2.1): mask[0..len) ^= MGF1(seed) */
static int mgf1_xor(TiK3Sha sha, const uint8_t *seed, size_t seed_len,
                    uint8_t *mask, size_t len, Error **errp)
{
    size_t hlen = ti_k3_sha_len(sha), done = 0, i;
    uint8_t ctr[4], h[64];
    uint32_t c = 0;
    struct iovec iov[2] = {
        { .iov_base = (void *)seed, .iov_len = seed_len },
        { .iov_base = ctr, .iov_len = 4 },
    };

    while (done < len) {
        stl_be_p(ctr, c++);
        if (sha_iov(sha, iov, 2, h, errp) < 0) {
            return -1;
        }
        for (i = 0; i < hlen && done < len; i++) {
            mask[done++] ^= h[i];
        }
    }
    return 0;
}

int ti_k3_rsa_verify_pss(const TiK3RsaKey *key, TiK3Sha sha, TiK3Sha mgf_sha,
                         int salt_len, const uint8_t *msg, size_t msg_len,
                         const uint8_t *sig, size_t sig_len, Error **errp)
{
    size_t hlen = ti_k3_sha_len(sha), k = key->n.len, mod_bits, em_bits;
    size_t em_len, db_len, i, slen;
    g_autofree uint8_t *buf = NULL;
    const uint8_t *em, *h;
    uint8_t *db, mhash[64], hh[64], zeros[8] = { 0 };
    uint8_t top_mask;
    struct iovec iov[3];

    if (!hlen || !ti_k3_sha_len(mgf_sha)) {
        error_setg(errp, "PSS: unsupported hash");
        return -1;
    }
    buf = g_malloc(k);
    if (ti_k3_rsa_public(key, sig, sig_len, buf, errp) < 0) {
        return -1;
    }
    /* modBits from the normalised modulus (n.p[0] != 0) */
    mod_bits = k * 8;
    for (i = 0x80; i && !(key->n.p[0] & i); i >>= 1) {
        mod_bits--;
    }
    em_bits = mod_bits - 1;
    em_len = DIV_ROUND_UP(em_bits, 8);
    if (em_len < k) {           /* the extra leading byte must be zero */
        if (buf[0] != 0) {
            error_setg(errp, "PSS: inconsistent (leading byte)");
            return -1;
        }
    }
    em = buf + (k - em_len);
    if (em_len < hlen + 2) {
        error_setg(errp, "PSS: modulus too short");
        return -1;
    }
    if (em[em_len - 1] != 0xbc) {
        error_setg(errp, "PSS: inconsistent (no 0xbc trailer: wrong key "
                   "or corrupt signature)");
        return -1;
    }
    db_len = em_len - hlen - 1;
    h = em + db_len;
    top_mask = 0xff >> (8 * em_len - em_bits);
    if (em[0] & ~top_mask) {
        error_setg(errp, "PSS: inconsistent (top bits)");
        return -1;
    }
    db = (uint8_t *)em;         /* unmask in place; buf is ours */
    if (mgf1_xor(mgf_sha, h, hlen, db, db_len, errp) < 0) {
        return -1;
    }
    db[0] &= top_mask;
    for (i = 0; i < db_len && db[i] == 0; i++) {
        /* PS */
    }
    if (i == db_len || db[i] != 0x01) {
        error_setg(errp, "PSS: inconsistent (no 0x01 separator)");
        return -1;
    }
    slen = db_len - i - 1;
    if (salt_len >= 0 && slen != (size_t)salt_len) {
        error_setg(errp, "PSS: salt is %zu bytes, expected %d", slen,
                   salt_len);
        return -1;
    }
    if (ti_k3_sha(sha, msg, msg_len, mhash, errp) < 0) {
        return -1;
    }
    iov[0].iov_base = zeros;
    iov[0].iov_len = 8;
    iov[1].iov_base = mhash;
    iov[1].iov_len = hlen;
    iov[2].iov_base = db + i + 1;
    iov[2].iov_len = slen;
    if (sha_iov(sha, iov, 3, hh, errp) < 0) {
        return -1;
    }
    if (memcmp(hh, h, hlen) != 0) {
        error_setg(errp, "PSS: %s digest mismatch", sha_name(sha));
        return -1;
    }
    return 0;
}
