/*
 * TI K3 boot certificate (X.509 with TI extensions) parser and checker
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The K3 ROM takes tiboot3.bin as an X.509 certificate (RFC 5280, DER)
 * followed by the blob; TIFS's PROC_AUTH_BOOT takes the same kind of
 * certificate in front of every tispl.bin / u-boot.img image.  What they
 * check lives in TI extensions under 1.3.6.1.4.1.294.1:
 *   .1 boot_info {certType, bootCore, bootCoreOpts, destAddr, imageSize}
 *   .2 image_integrity {shaType, shaValue}
 *   .3 swrv INTEGER
 *   .4 encryption {initalVector, randomString, iterationCnt, salt}
 *   .8 debug {debugUID, debugType, coreDbgEn, coreDbgSecEn}
 *   .9 ext_boot_info {extImgSize, numComp, comp {compType, bootCore,
 *      compOpts, destAddr, compSize, shaType, shaValue} x numComp}
 *   .10 ext_enc_info {numComp, comp {compNum, iv, randString, iterationCnt,
 *      salt} x numComp}
 *   .33 boot {bootCore, bootCoreOpts_set, bootCoreOpts_clr, resetVec,
 *      flagsValid, rsvd...}
 *   .34 integrity {shaType, shaValue, imageSize}
 *   .35 load {destAddr, authInPlace}
 *   .37 firewall {numFirewallRegions, then per region: firewallID, region,
 *      control, nPermissionRegs, permissions x n, startAddress, endAddress}
 * (TRM SPRUJ52E 4.5.5, 4.5.6; U-Boot tools/binman/btool/openssl.py,
 * etype/ti_secure.py).  Integers are DER INTEGER, addresses and hashes DER
 * OCTET STRING (big-endian), hash types an OID.
 *
 * The DER walker is our own, small and strict: single-byte tags, definite
 * lengths of up to four length bytes, every length checked against what is
 * left of the enclosing element.  A malformed certificate fails with a
 * reason in @errp; nothing reads past the buffer and nothing aborts.
 */

#include "qemu/osdep.h"
#include "qemu/host-utils.h"
#include "hw/misc/ti-k3-cert.h"

typedef struct Der {
    const uint8_t *p;
    const uint8_t *end;
} Der;

#define TAG_BOOLEAN   0x01
#define TAG_INTEGER   0x02
#define TAG_BITSTR    0x03
#define TAG_OCTETSTR  0x04
#define TAG_NULL      0x05
#define TAG_OID       0x06
#define TAG_SEQ       0x30
#define TAG_CTX(n)    (0xa0 | (n))

static const uint8_t oid_ti_prefix[] = {     /* 1.3.6.1.4.1.294.1 */
    0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01,
};
static const uint8_t oid_pkcs1_prefix[] = {   /* 1.2.840.113549.1.1 */
    0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01,
};
static const uint8_t oid_sha2_prefix[] = {    /* 2.16.840.1.101.3.4.2 */
    0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02,
};

static void der_init(Der *d, const uint8_t *p, size_t len)
{
    d->p = p;
    d->end = p + len;
}

static void der_init_span(Der *d, TiK3Span s)
{
    der_init(d, s.p, s.len);
}

static bool der_more(const Der *d)
{
    return d->p < d->end;
}

/* Peek the next tag, or -1 at the end */
static int der_peek(const Der *d)
{
    return der_more(d) ? d->p[0] : -1;
}

/*
 * Read one element: @val gets its contents, @whole (may be NULL) tag,
 * length and contents.
 */
static int der_get(Der *d, uint8_t *tag, TiK3Span *val, TiK3Span *whole,
                   const char *what, Error **errp)
{
    const uint8_t *start = d->p;
    size_t left = d->end - d->p, hdr = 2, len;

    if (left < 2) {
        error_setg(errp, "%s: truncated (no tag and length)", what);
        return -1;
    }
    if ((d->p[0] & 0x1f) == 0x1f) {
        error_setg(errp, "%s: multi-byte tag not supported", what);
        return -1;
    }
    len = d->p[1];
    if (len & 0x80) {
        size_t nb = len & 0x7f, i;
        if (nb == 0) {
            error_setg(errp, "%s: indefinite length", what);
            return -1;
        }
        if (nb > 4) {
            error_setg(errp, "%s: length of %zu bytes", what, nb);
            return -1;
        }
        if (left < 2 + nb) {
            error_setg(errp, "%s: truncated length", what);
            return -1;
        }
        len = 0;
        for (i = 0; i < nb; i++) {
            len = (len << 8) | d->p[2 + i];
        }
        hdr += nb;
    }
    if (len > left - hdr) {
        error_setg(errp, "%s: length %zu runs past the end (%zu left)",
                   what, len, left - hdr);
        return -1;
    }
    *tag = d->p[0];
    val->p = d->p + hdr;
    val->len = len;
    d->p += hdr + len;
    if (whole) {
        whole->p = start;
        whole->len = hdr + len;
    }
    return 0;
}

static int der_expect(Der *d, uint8_t want, TiK3Span *val, TiK3Span *whole,
                      const char *what, Error **errp)
{
    uint8_t tag;

    if (!der_more(d)) {
        error_setg(errp, "%s: missing", what);
        return -1;
    }
    if (der_get(d, &tag, val, whole, what, errp) < 0) {
        return -1;
    }
    if (tag != want) {
        error_setg(errp, "%s: tag 0x%02x, expected 0x%02x", what, tag, want);
        return -1;
    }
    return 0;
}

/* Non-negative INTEGER contents -> magnitude without leading zeros */
static int int_magnitude(TiK3Span v, TiK3Span *mag, const char *what,
                         Error **errp)
{
    if (!v.len) {
        error_setg(errp, "%s: empty INTEGER", what);
        return -1;
    }
    if (v.p[0] & 0x80) {
        error_setg(errp, "%s: negative INTEGER", what);
        return -1;
    }
    while (v.len && v.p[0] == 0) {
        v.p++;
        v.len--;
    }
    *mag = v;
    return 0;
}

static int der_u64(Der *d, uint64_t *out, const char *what, Error **errp)
{
    TiK3Span v, mag;
    size_t i;

    if (der_expect(d, TAG_INTEGER, &v, NULL, what, errp) < 0 ||
        int_magnitude(v, &mag, what, errp) < 0) {
        return -1;
    }
    if (mag.len > 8) {
        error_setg(errp, "%s: INTEGER above 64 bits", what);
        return -1;
    }
    *out = 0;
    for (i = 0; i < mag.len; i++) {
        *out = (*out << 8) | mag.p[i];
    }
    return 0;
}

static int der_u32(Der *d, uint32_t *out, const char *what, Error **errp)
{
    uint64_t v;

    if (der_u64(d, &v, what, errp) < 0) {
        return -1;
    }
    if (v > UINT32_MAX) {
        error_setg(errp, "%s: INTEGER above 32 bits", what);
        return -1;
    }
    *out = v;
    return 0;
}

/* OCTET STRING of 1..8 bytes as a big-endian number (destAddr etc.) */
static int der_oct_u64(Der *d, uint64_t *out, const char *what, Error **errp)
{
    TiK3Span v;
    size_t i;

    if (der_expect(d, TAG_OCTETSTR, &v, NULL, what, errp) < 0) {
        return -1;
    }
    if (v.len < 1 || v.len > 8) {
        error_setg(errp, "%s: OCTET STRING of %zu bytes, want 1..8", what,
                   v.len);
        return -1;
    }
    *out = 0;
    for (i = 0; i < v.len; i++) {
        *out = (*out << 8) | v.p[i];
    }
    return 0;
}

static int der_oct(Der *d, TiK3Span *v, size_t want, const char *what,
                   Error **errp)
{
    if (der_expect(d, TAG_OCTETSTR, v, NULL, what, errp) < 0) {
        return -1;
    }
    if (want && v->len != want) {
        error_setg(errp, "%s: %zu bytes, expected %zu", what, v->len, want);
        return -1;
    }
    return 0;
}

static bool oid_is(TiK3Span oid, const uint8_t *prefix, size_t plen,
                   uint8_t last)
{
    return oid.len == plen + 1 && !memcmp(oid.p, prefix, plen) &&
           oid.p[plen] == last;
}

static int oid_sha(TiK3Span oid, TiK3Sha *sha, const char *what, Error **errp)
{
    if (oid_is(oid, oid_sha2_prefix, sizeof(oid_sha2_prefix), 1)) {
        *sha = TI_K3_SHA_256;
    } else if (oid_is(oid, oid_sha2_prefix, sizeof(oid_sha2_prefix), 2)) {
        *sha = TI_K3_SHA_384;
    } else if (oid_is(oid, oid_sha2_prefix, sizeof(oid_sha2_prefix), 3)) {
        *sha = TI_K3_SHA_512;
    } else {
        error_setg(errp, "%s: unsupported hash OID", what);
        return -1;
    }
    return 0;
}

/* shaType OID then shaValue OCTET STRING of the hash's length */
static int der_sha(Der *d, TiK3Sha *sha, TiK3Span *val, const char *what,
                   Error **errp)
{
    TiK3Span oid;

    if (der_expect(d, TAG_OID, &oid, NULL, what, errp) < 0 ||
        oid_sha(oid, sha, what, errp) < 0) {
        return -1;
    }
    return der_oct(d, val, ti_k3_sha_len(*sha), what, errp);
}

/* AlgorithmIdentifier of a hash: SEQ { OID, [NULL] } */
static int der_hash_algid(TiK3Span seq, TiK3Sha *sha, const char *what,
                          Error **errp)
{
    Der d;
    TiK3Span oid;

    der_init_span(&d, seq);
    if (der_expect(&d, TAG_OID, &oid, NULL, what, errp) < 0) {
        return -1;
    }
    return oid_sha(oid, sha, what, errp);
}

/* RSASSA-PSS-params (RFC 8017 A.2.3) */
static int parse_pss_params(Der *d, TiK3Cert *c, Error **errp)
{
    TiK3Span params, v, inner, oid;
    Der p, q;
    uint8_t tag;
    uint32_t trailer = 1;

    if (der_expect(d, TAG_SEQ, &params, NULL, "PSS parameters", errp) < 0) {
        return -1;
    }
    /* RFC defaults are SHA-1, MGF1-SHA-1, 20: SHA-1 is not supported */
    c->sig_hash = TI_K3_SHA_NONE;
    c->pss_mgf_hash = TI_K3_SHA_NONE;
    c->pss_salt_len = 20;
    der_init_span(&p, params);
    while (der_more(&p)) {
        if (der_get(&p, &tag, &v, NULL, "PSS parameter", errp) < 0) {
            return -1;
        }
        der_init_span(&q, v);
        switch (tag) {
        case TAG_CTX(0):
            if (der_expect(&q, TAG_SEQ, &inner, NULL, "PSS hash", errp) < 0 ||
                der_hash_algid(inner, &c->sig_hash, "PSS hash", errp) < 0) {
                return -1;
            }
            break;
        case TAG_CTX(1):
            if (der_expect(&q, TAG_SEQ, &inner, NULL, "PSS MGF", errp) < 0) {
                return -1;
            }
            der_init_span(&q, inner);
            if (der_expect(&q, TAG_OID, &oid, NULL, "PSS MGF", errp) < 0) {
                return -1;
            }
            if (!oid_is(oid, oid_pkcs1_prefix, sizeof(oid_pkcs1_prefix), 8)) {
                error_setg(errp, "PSS MGF: not MGF1");
                return -1;
            }
            if (der_expect(&q, TAG_SEQ, &inner, NULL, "PSS MGF1 hash",
                           errp) < 0 ||
                der_hash_algid(inner, &c->pss_mgf_hash, "PSS MGF1 hash",
                               errp) < 0) {
                return -1;
            }
            break;
        case TAG_CTX(2):
            if (der_u32(&q, &c->pss_salt_len, "PSS salt length", errp) < 0) {
                return -1;
            }
            break;
        case TAG_CTX(3):
            if (der_u32(&q, &trailer, "PSS trailer", errp) < 0) {
                return -1;
            }
            if (trailer != 1) {
                error_setg(errp, "PSS trailer field %u, only 1 defined",
                           trailer);
                return -1;
            }
            break;
        default:
            error_setg(errp, "PSS parameters: unknown tag 0x%02x", tag);
            return -1;
        }
    }
    if (c->sig_hash == TI_K3_SHA_NONE || c->pss_mgf_hash == TI_K3_SHA_NONE) {
        error_setg(errp, "PSS: SHA-1 (the default) is not supported");
        return -1;
    }
    return 0;
}

/* signature AlgorithmIdentifier */
static int parse_sig_alg(TiK3Span seq, TiK3Cert *c, Error **errp)
{
    Der d;
    TiK3Span oid;
    const char *what = "signature algorithm";

    der_init_span(&d, seq);
    if (der_expect(&d, TAG_OID, &oid, NULL, what, errp) < 0) {
        return -1;
    }
    if (oid.len != sizeof(oid_pkcs1_prefix) + 1 ||
        memcmp(oid.p, oid_pkcs1_prefix, sizeof(oid_pkcs1_prefix))) {
        error_setg(errp, "%s: not an RSA signature OID", what);
        return -1;
    }
    switch (oid.p[sizeof(oid_pkcs1_prefix)]) {
    case 0x0b:
        c->sig_hash = TI_K3_SHA_256;
        break;
    case 0x0c:
        c->sig_hash = TI_K3_SHA_384;
        break;
    case 0x0d:
        c->sig_hash = TI_K3_SHA_512;
        break;
    case 0x0a:
        c->sig_scheme = TI_K3_SIG_PSS;
        return parse_pss_params(&d, c, errp);
    default:
        error_setg(errp, "%s: unsupported (only sha256/384/512 with RSA "
                   "and RSASSA-PSS)", what);
        return -1;
    }
    c->sig_scheme = TI_K3_SIG_PKCS1V15;
    c->pss_mgf_hash = c->sig_hash;
    /* parameters NULL or absent */
    if (der_more(&d)) {
        TiK3Span n;
        if (der_expect(&d, TAG_NULL, &n, NULL, what, errp) < 0) {
            return -1;
        }
        if (n.len) {
            error_setg(errp, "%s: non-empty NULL parameters", what);
            return -1;
        }
    }
    return 0;
}

/* BIT STRING with zero unused bits -> its bytes */
static int bitstring_bytes(TiK3Span v, TiK3Span *out, const char *what,
                           Error **errp)
{
    if (v.len < 1 || v.p[0] != 0) {
        error_setg(errp, "%s: BIT STRING with unused bits or empty", what);
        return -1;
    }
    out->p = v.p + 1;
    out->len = v.len - 1;
    return 0;
}

static int parse_spki(TiK3Span seq, TiK3Cert *c, Error **errp)
{
    Der d, k;
    TiK3Span alg, oid, bits, rsa, v;
    const char *what = "subject public key";

    der_init_span(&d, seq);
    if (der_expect(&d, TAG_SEQ, &alg, NULL, what, errp) < 0) {
        return -1;
    }
    der_init_span(&k, alg);
    if (der_expect(&k, TAG_OID, &oid, NULL, what, errp) < 0) {
        return -1;
    }
    if (!oid_is(oid, oid_pkcs1_prefix, sizeof(oid_pkcs1_prefix), 1) &&
        !oid_is(oid, oid_pkcs1_prefix, sizeof(oid_pkcs1_prefix), 0x0a)) {
        error_setg(errp, "%s: not an RSA key", what);
        return -1;
    }
    if (der_expect(&d, TAG_BITSTR, &bits, NULL, what, errp) < 0 ||
        bitstring_bytes(bits, &c->rsa_pub, what, errp) < 0) {
        return -1;
    }
    der_init_span(&k, c->rsa_pub);
    if (der_expect(&k, TAG_SEQ, &rsa, NULL, "RSAPublicKey", errp) < 0) {
        return -1;
    }
    if (der_more(&k)) {
        error_setg(errp, "RSAPublicKey: trailing bytes");
        return -1;
    }
    der_init_span(&k, rsa);
    if (der_expect(&k, TAG_INTEGER, &v, NULL, "RSA modulus", errp) < 0 ||
        int_magnitude(v, &c->key.n, "RSA modulus", errp) < 0 ||
        der_expect(&k, TAG_INTEGER, &v, NULL, "RSA exponent", errp) < 0 ||
        int_magnitude(v, &c->key.e, "RSA exponent", errp) < 0) {
        return -1;
    }
    if (!c->key.n.len || !c->key.e.len) {
        error_setg(errp, "RSAPublicKey: zero modulus or exponent");
        return -1;
    }
    if (c->key.n.len > TI_K3_RSA_MAX_BITS / 8) {
        error_setg(errp, "RSAPublicKey: modulus above %d bits",
                   TI_K3_RSA_MAX_BITS);
        return -1;
    }
    return 0;
}

/* ---- TI extensions ---- */

static int ext_boot_info(Der *d, TiK3Cert *c, Error **errp)
{
    return der_u32(d, &c->boot_info.cert_type, "boot_info certType", errp) ||
           der_u32(d, &c->boot_info.boot_core, "boot_info bootCore", errp) ||
           der_u32(d, &c->boot_info.boot_core_opts, "boot_info bootCoreOpts",
                   errp) ||
           der_oct_u64(d, &c->boot_info.dest_addr, "boot_info destAddr",
                       errp) ||
           der_u64(d, &c->boot_info.image_size, "boot_info imageSize", errp)
           ? -1 : 0;
}

static int ext_image_integ(Der *d, TiK3Cert *c, Error **errp)
{
    return der_sha(d, &c->image_integrity.sha, &c->image_integrity.sha_value,
                   "image_integrity", errp);
}

static int ext_swrv(Der *d, TiK3Cert *c, Error **errp)
{
    return der_u32(d, &c->swrv, "swrv", errp);
}

static int ext_encryption(Der *d, TiK3Cert *c, Error **errp)
{
    return der_oct(d, &c->encryption.iv, 16, "encryption initalVector",
                   errp) ||
           der_oct(d, &c->encryption.rand_string, 32,
                   "encryption randomString", errp) ||
           der_u32(d, &c->encryption.iteration_cnt, "encryption iterationCnt",
                   errp) ||
           der_oct(d, &c->encryption.salt, 0, "encryption salt", errp)
           ? -1 : 0;
}

static int ext_debug(Der *d, TiK3Cert *c, Error **errp)
{
    return der_oct(d, &c->debug.uid, 0, "debug debugUID", errp) ||
           der_u32(d, &c->debug.type, "debug debugType", errp) ||
           der_u32(d, &c->debug.core_dbg_en, "debug coreDbgEn", errp) ||
           der_u32(d, &c->debug.core_dbg_sec_en, "debug coreDbgSecEn", errp)
           ? -1 : 0;
}

static int ext_ext_boot_info(Der *d, TiK3Cert *c, Error **errp)
{
    uint32_t i;

    if (der_u64(d, &c->ext_boot_info.ext_img_size, "ext_boot_info extImgSize",
                errp) < 0 ||
        der_u32(d, &c->ext_boot_info.num_comp, "ext_boot_info numComp",
                errp) < 0) {
        return -1;
    }
    if (c->ext_boot_info.num_comp > TI_K3_CERT_MAX_COMP) {
        error_setg(errp, "ext_boot_info: numComp %u above %d",
                   c->ext_boot_info.num_comp, TI_K3_CERT_MAX_COMP);
        return -1;
    }
    for (i = 0; i < c->ext_boot_info.num_comp; i++) {
        TiK3CertComp *k = &c->ext_boot_info.comp[i];
        TiK3Span seq;
        Der s;

        if (der_expect(d, TAG_SEQ, &seq, NULL, "ext_boot_info component",
                       errp) < 0) {
            return -1;
        }
        der_init_span(&s, seq);
        if (der_u32(&s, &k->comp_type, "component compType", errp) < 0 ||
            der_u32(&s, &k->boot_core, "component bootCore", errp) < 0 ||
            der_u32(&s, &k->comp_opts, "component compOpts", errp) < 0 ||
            der_oct_u64(&s, &k->dest_addr, "component destAddr", errp) < 0 ||
            der_u64(&s, &k->comp_size, "component compSize", errp) < 0 ||
            der_sha(&s, &k->sha, &k->sha_value, "component sha", errp) < 0) {
            error_prepend(errp, "ext_boot_info component %u: ", i + 1);
            return -1;
        }
    }
    return 0;
}

static int ext_ext_enc_info(Der *d, TiK3Cert *c, Error **errp)
{
    uint32_t i;

    if (der_u32(d, &c->ext_enc_info.num_comp, "ext_enc_info numComp",
                errp) < 0) {
        return -1;
    }
    if (c->ext_enc_info.num_comp > TI_K3_CERT_MAX_COMP) {
        error_setg(errp, "ext_enc_info: numComp %u above %d",
                   c->ext_enc_info.num_comp, TI_K3_CERT_MAX_COMP);
        return -1;
    }
    for (i = 0; i < c->ext_enc_info.num_comp; i++) {
        TiK3CertEncComp *k = &c->ext_enc_info.comp[i];
        TiK3Span seq;
        Der s;

        if (der_expect(d, TAG_SEQ, &seq, NULL, "ext_enc_info component",
                       errp) < 0) {
            return -1;
        }
        der_init_span(&s, seq);
        if (der_u32(&s, &k->comp_num, "compNum", errp) < 0 ||
            der_oct(&s, &k->iv, 16, "iv", errp) < 0 ||
            der_oct(&s, &k->rand_string, 32, "randString", errp) < 0 ||
            der_u32(&s, &k->iteration_cnt, "iterationCnt", errp) < 0 ||
            der_oct(&s, &k->salt, 0, "salt", errp) < 0) {
            error_prepend(errp, "ext_enc_info component %u: ", i + 1);
            return -1;
        }
    }
    return 0;
}

static int ext_boot(Der *d, TiK3Cert *c, Error **errp)
{
    if (der_u32(d, &c->boot.proc_id, "boot bootCore", errp) < 0 ||
        der_u32(d, &c->boot.flags_set, "boot bootCoreOpts_set", errp) < 0 ||
        der_u32(d, &c->boot.flags_clr, "boot bootCoreOpts_clr", errp) < 0 ||
        der_oct_u64(d, &c->boot.reset_vec, "boot resetVec", errp) < 0) {
        return -1;
    }
    if (der_peek(d) == TAG_OCTETSTR) {
        uint64_t v;
        if (der_oct_u64(d, &v, "boot flagsValid", errp) < 0) {
            return -1;
        }
        c->boot.flags_valid = v;
    }
    return 0;   /* rsvd1..3 not interpreted */
}

static int ext_integrity(Der *d, TiK3Cert *c, Error **errp)
{
    return der_sha(d, &c->integrity.sha, &c->integrity.sha_value,
                   "integrity", errp) ||
           der_u64(d, &c->integrity.image_size, "integrity imageSize", errp)
           ? -1 : 0;
}

static int ext_load(Der *d, TiK3Cert *c, Error **errp)
{
    return der_oct_u64(d, &c->load.dest_addr, "load destAddr", errp) ||
           der_u32(d, &c->load.auth_in_place, "load authInPlace", errp)
           ? -1 : 0;
}

static int ext_firewall(Der *d, TiK3Cert *c, Error **errp)
{
    uint32_t i, j;

    if (der_u32(d, &c->firewall.num_config, "firewall numFirewallRegions",
                errp) < 0) {
        return -1;
    }
    if (c->firewall.num_config > TI_K3_CERT_MAX_FWL) {
        error_setg(errp, "firewall: %u regions, above our cap of %d",
                   c->firewall.num_config, TI_K3_CERT_MAX_FWL);
        return -1;
    }
    for (i = 0; i < c->firewall.num_config; i++) {
        TiK3CertFwl *f = &c->firewall.entry[i];

        if (der_u32(d, &f->fwl_id, "firewallID", errp) < 0 ||
            der_u32(d, &f->region, "region", errp) < 0 ||
            der_u32(d, &f->control, "control", errp) < 0 ||
            der_u32(d, &f->n_perm, "nPermissionRegs", errp) < 0) {
            goto fail;
        }
        if (f->n_perm > TI_K3_CERT_MAX_FWL_PERM) {
            error_setg(errp, "nPermissionRegs %u above %d", f->n_perm,
                       TI_K3_CERT_MAX_FWL_PERM);
            goto fail;
        }
        for (j = 0; j < f->n_perm; j++) {
            if (der_u32(d, &f->perm[j], "permissions", errp) < 0) {
                goto fail;
            }
        }
        if (der_oct_u64(d, &f->start, "startAddress", errp) < 0 ||
            der_oct_u64(d, &f->end, "endAddress", errp) < 0) {
            goto fail;
        }
    }
    return 0;
fail:
    error_prepend(errp, "firewall entry %u: ", i + 1);
    return -1;
}

typedef struct TiExt {
    uint8_t arc;
    uint32_t bit;
    const char *name;
    int (*parse)(Der *d, TiK3Cert *c, Error **errp);
} TiExt;

static const TiExt ti_exts[] = {
    { 1, TI_K3_EXT_BOOT_INFO, "boot_info", ext_boot_info },
    { 2, TI_K3_EXT_IMAGE_INTEG, "image_integrity", ext_image_integ },
    { 3, TI_K3_EXT_SWRV, "swrv", ext_swrv },
    { 4, TI_K3_EXT_ENCRYPTION, "encryption", ext_encryption },
    { 8, TI_K3_EXT_DEBUG, "debug", ext_debug },
    { 9, TI_K3_EXT_EXT_BOOT_INFO, "ext_boot_info", ext_ext_boot_info },
    { 10, TI_K3_EXT_EXT_ENC_INFO, "ext_enc_info", ext_ext_enc_info },
    { 33, TI_K3_EXT_BOOT, "boot", ext_boot },
    { 34, TI_K3_EXT_INTEGRITY, "integrity", ext_integrity },
    { 35, TI_K3_EXT_LOAD, "load", ext_load },
    { 37, TI_K3_EXT_FIREWALL, "firewall", ext_firewall },
};

static int parse_extension(TiK3Span ext, TiK3Cert *c, Error **errp)
{
    Der d, v;
    TiK3Span oid, b, octets, seq;
    const TiExt *te = NULL;
    size_t i;

    der_init_span(&d, ext);
    if (der_expect(&d, TAG_OID, &oid, NULL, "extension id", errp) < 0) {
        return -1;
    }
    if (der_peek(&d) == TAG_BOOLEAN &&
        der_expect(&d, TAG_BOOLEAN, &b, NULL, "extension critical",
                   errp) < 0) {
        return -1;
    }
    if (der_expect(&d, TAG_OCTETSTR, &octets, NULL, "extension value",
                   errp) < 0) {
        return -1;
    }
    if (oid.len < sizeof(oid_ti_prefix) ||
        memcmp(oid.p, oid_ti_prefix, sizeof(oid_ti_prefix))) {
        return 0;               /* not TI's: basic constraints etc. */
    }
    if (oid.len == sizeof(oid_ti_prefix) + 1) {
        for (i = 0; i < ARRAY_SIZE(ti_exts); i++) {
            if (ti_exts[i].arc == oid.p[sizeof(oid_ti_prefix)]) {
                te = &ti_exts[i];
            }
        }
    }
    if (!te) {
        c->present |= TI_K3_EXT_OTHER_TI;
        return 0;
    }
    if (c->present & te->bit) {
        error_setg(errp, "TI extension %s (.%u) appears twice", te->name,
                   te->arc);
        return -1;
    }
    der_init_span(&v, octets);
    if (der_expect(&v, TAG_SEQ, &seq, NULL, te->name, errp) < 0) {
        goto fail;
    }
    if (der_more(&v)) {
        error_setg(errp, "trailing bytes after the SEQUENCE");
        goto fail;
    }
    der_init_span(&v, seq);
    if (te->parse(&v, c, errp) < 0) {
        goto fail;
    }
    c->present |= te->bit;
    return 0;
fail:
    error_prepend(errp, "TI extension %s (1.3.6.1.4.1.294.1.%u): ", te->name,
                  te->arc);
    return -1;
}

static int parse_tbs(TiK3Span tbs, TiK3Span outer_alg, TiK3Cert *c,
                     Error **errp)
{
    Der d, e;
    TiK3Span v, alg_whole, exts;
    uint8_t tag;

    der_init_span(&d, tbs);
    if (der_peek(&d) == TAG_CTX(0) &&
        der_expect(&d, TAG_CTX(0), &v, NULL, "version", errp) < 0) {
        return -1;
    }
    if (der_expect(&d, TAG_INTEGER, &v, NULL, "serialNumber", errp) < 0 ||
        der_expect(&d, TAG_SEQ, &v, &alg_whole, "tbs signature",
                   errp) < 0) {
        return -1;
    }
    if (alg_whole.len != outer_alg.len ||
        memcmp(alg_whole.p, outer_alg.p, outer_alg.len)) {
        error_setg(errp, "tbsCertificate signature algorithm differs from "
                   "the certificate's");
        return -1;
    }
    /* HW-VERIFY(boot): the ROM and TIFS do not check the X.509 validity dates (notBefore, notAfter) of a boot certificate; TI: silent (TRM 4.5.5 and 4.5.6 list the checked extensions and the signature, the validity field is not mentioned; inferred from TI's binman certificates, which carry fixed dates); check: on an HS-FS EVM: re-sign tiboot3.bin (or one FIT image of tispl.bin) with a certificate whose notAfter lies in the past (openssl x509 -days with a start date, or openssl ca -enddate) and boot: the SPL banner, resp. "Authentication passed", means the dates are not checked and the model is right */
    if (der_expect(&d, TAG_SEQ, &v, NULL, "issuer", errp) < 0 ||
        der_expect(&d, TAG_SEQ, &v, NULL, "validity", errp) < 0 ||
        der_expect(&d, TAG_SEQ, &v, NULL, "subject", errp) < 0 ||
        der_expect(&d, TAG_SEQ, &v, &c->spki, "subjectPublicKeyInfo",
                   errp) < 0 ||
        parse_spki(v, c, errp) < 0) {
        return -1;
    }
    while (der_more(&d)) {
        if (der_get(&d, &tag, &v, NULL, "tbsCertificate field", errp) < 0) {
            return -1;
        }
        if (tag == 0x81 || tag == 0x82 || tag == TAG_CTX(1) ||
            tag == TAG_CTX(2)) {
            continue;           /* issuer/subject unique IDs */
        }
        if (tag != TAG_CTX(3)) {
            error_setg(errp, "tbsCertificate: unexpected tag 0x%02x", tag);
            return -1;
        }
        der_init_span(&e, v);
        if (der_expect(&e, TAG_SEQ, &exts, NULL, "extensions", errp) < 0) {
            return -1;
        }
        der_init_span(&e, exts);
        while (der_more(&e)) {
            if (der_expect(&e, TAG_SEQ, &v, NULL, "extension", errp) < 0 ||
                parse_extension(v, c, errp) < 0) {
                return -1;
            }
        }
    }
    return 0;
}

int ti_k3_cert_parse(const uint8_t *buf, size_t len, TiK3Cert *cert,
                     Error **errp)
{
    Der d;
    TiK3Span body, v, alg, alg_whole;

    memset(cert, 0, sizeof(*cert));
    if (!buf) {
        error_setg(errp, "certificate: no buffer");
        return -1;
    }
    der_init(&d, buf, len);
    if (der_expect(&d, TAG_SEQ, &body, &cert->der, "certificate",
                   errp) < 0) {
        goto fail;
    }
    der_init_span(&d, body);
    if (der_expect(&d, TAG_SEQ, &v, &cert->tbs, "tbsCertificate",
                   errp) < 0 ||
        der_expect(&d, TAG_SEQ, &alg, &alg_whole, "signatureAlgorithm",
                   errp) < 0 ||
        parse_sig_alg(alg, cert, errp) < 0 ||
        der_expect(&d, TAG_BITSTR, &v, NULL, "signatureValue", errp) < 0 ||
        bitstring_bytes(v, &cert->sig, "signatureValue", errp) < 0) {
        goto fail;
    }
    if (der_more(&d)) {
        error_setg(errp, "certificate: trailing bytes inside the SEQUENCE");
        goto fail;
    }
    der_init_span(&d, cert->tbs);
    if (der_expect(&d, TAG_SEQ, &v, NULL, "tbsCertificate", errp) < 0 ||
        parse_tbs(v, alg_whole, cert, errp) < 0) {
        goto fail;
    }
    return 0;
fail:
    memset(cert, 0, sizeof(*cert));
    return -1;
}

int ti_k3_cert_verify_sig(const TiK3Cert *cert, const TiK3RsaKey *key,
                          Error **errp)
{
    g_autofree uint8_t *sig = NULL;
    size_t k;

    if (!key) {
        key = &cert->key;
    }
    k = key->n.len;
    if (!cert->sig.len || cert->sig.len > k) {
        error_setg(errp, "signature: %zu bytes for a %zu-byte modulus",
                   cert->sig.len, k);
        return -1;
    }
    /* left-pad a signature whose leading zero bytes were dropped */
    sig = g_malloc0(k);
    memcpy(sig + k - cert->sig.len, cert->sig.p, cert->sig.len);
    if (cert->sig_scheme == TI_K3_SIG_PSS) {
        /* RFC 8017 9.1.2: verify with the sLen the parameters declare */
        if (cert->pss_salt_len > k) {
            error_setg(errp, "signature: PSS saltLength %" PRIu32 " for a "
                       "%zu-byte modulus", cert->pss_salt_len, k);
            return -1;
        }
        return ti_k3_rsa_verify_pss(key, cert->sig_hash, cert->pss_mgf_hash,
                                    (int)cert->pss_salt_len, cert->tbs.p,
                                    cert->tbs.len, sig, k, errp);
    }
    return ti_k3_rsa_verify_pkcs1(key, cert->sig_hash, cert->tbs.p,
                                  cert->tbs.len, sig, k, errp);
}

/* HW-VERIFY(boot): on HS-FS and HS-SE the ROM and TIFS accept only SHA-512 as the certificate's signature hash and for every image and component hash (with an RSA-4096 key and PKCS#1 v1.5); SHA-256, SHA-384, PSS and smaller keys are refused (auth-strict=on); TI: TISCI 11.02.15 "Authentication" documents RSA-4K with PKCS#1 v1.5 and SHA2-512 integrity, and TRM 4.5.6.1.1 says "Since the hash used is SHA-512"; that other hashes or key sizes are refused is not stated (inferred: every TI image in SDK 11.02.02.05 keeps to the profile); check: on an HS-FS EVM (accepts any key): re-sign TI's tispl.bin FIT images with the same key but a sha256WithRSAEncryption signature and SHA-256 image hash (binman's openssl step with -sha256) and boot: "Authentication failed!" in the R5 SPL means the model is right, "Authentication passed" means TIFS takes other hashes (then auth-strict=off is the truer default) */
int ti_k3_cert_check_strict(const TiK3Cert *cert, Error **errp)
{
    if (cert->key.n.len != TI_K3_RSA_MAX_BITS / 8 ||
        !(cert->key.n.p[0] & 0x80)) {
        error_setg(errp, "key is %zu bits, not RSA-4096",
                   cert->key.n.len ? cert->key.n.len * 8 -
                   clz32(cert->key.n.p[0]) + 24 : 0);
        return -1;
    }
    if (cert->sig_scheme != TI_K3_SIG_PKCS1V15) {
        error_setg(errp, "signature is RSASSA-PSS, not PKCS#1 v1.5");
        return -1;
    }
    if (cert->sig_hash != TI_K3_SHA_512) {
        error_setg(errp, "signature hash is SHA-%zu, not SHA-512",
                   ti_k3_sha_len(cert->sig_hash) * 8);
        return -1;
    }
    if ((cert->present & TI_K3_EXT_INTEGRITY) &&
        cert->integrity.sha != TI_K3_SHA_512) {
        error_setg(errp, ".34 image hash is not SHA-512");
        return -1;
    }
    if ((cert->present & TI_K3_EXT_IMAGE_INTEG) &&
        cert->image_integrity.sha != TI_K3_SHA_512) {
        error_setg(errp, ".2 image hash is not SHA-512");
        return -1;
    }
    for (uint32_t i = 0; (cert->present & TI_K3_EXT_EXT_BOOT_INFO) &&
                         i < cert->ext_boot_info.num_comp; i++) {
        if (cert->ext_boot_info.comp[i].sha != TI_K3_SHA_512) {
            error_setg(errp, "component %" PRIu32 " hash is not SHA-512",
                       i + 1);
            return -1;
        }
    }
    return 0;
}

int ti_k3_cert_key_hash(const TiK3Cert *cert, bool spki, uint8_t out[64],
                        Error **errp)
{
    TiK3Span s = spki ? cert->spki : cert->rsa_pub;

    if (!s.p) {
        error_setg(errp, "key hash: no public key");
        return -1;
    }
    return ti_k3_sha(TI_K3_SHA_512, s.p, s.len, out, errp);
}

int ti_k3_cert_check_hash(const TiK3Cert *cert, int comp,
                          const uint8_t *data, size_t len, Error **errp)
{
    TiK3Sha sha;
    TiK3Span want;
    uint8_t got[64];
    const char *what;

    if (comp >= 0) {
        const TiK3CertComp *k;
        if (!(cert->present & TI_K3_EXT_EXT_BOOT_INFO) ||
            (uint32_t)comp >= cert->ext_boot_info.num_comp) {
            error_setg(errp, "hash: no ext_boot_info component %d", comp + 1);
            return -1;
        }
        k = &cert->ext_boot_info.comp[comp];
        if (len != k->comp_size) {
            error_setg(errp, "hash: component %d is %zu bytes, compSize %"
                       PRIu64, comp + 1, len, k->comp_size);
            return -1;
        }
        sha = k->sha;
        want = k->sha_value;
        what = "component";
    } else if (cert->present & TI_K3_EXT_INTEGRITY) {
        if (len != cert->integrity.image_size) {
            error_setg(errp, "hash: payload is %zu bytes, imageSize %" PRIu64,
                       len, cert->integrity.image_size);
            return -1;
        }
        sha = cert->integrity.sha;
        want = cert->integrity.sha_value;
        what = "integrity";
    } else if (cert->present & TI_K3_EXT_IMAGE_INTEG) {
        if ((cert->present & TI_K3_EXT_BOOT_INFO) &&
            len != cert->boot_info.image_size) {
            error_setg(errp, "hash: payload is %zu bytes, imageSize %" PRIu64,
                       len, cert->boot_info.image_size);
            return -1;
        }
        sha = cert->image_integrity.sha;
        want = cert->image_integrity.sha_value;
        what = "image_integrity";
    } else {
        error_setg(errp, "hash: certificate has no integrity extension");
        return -1;
    }
    if (ti_k3_sha(sha, data, len, got, errp) < 0) {
        return -1;
    }
    if (want.len != ti_k3_sha_len(sha) || memcmp(got, want.p, want.len)) {
        if (comp >= 0) {
            error_setg(errp, "hash: component %d mismatch", comp + 1);
        } else {
            error_setg(errp, "hash: %s mismatch", what);
        }
        return -1;
    }
    return 0;
}
