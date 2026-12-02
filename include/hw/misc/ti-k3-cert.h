/*
 * TI K3 boot certificate (X.509 with TI extensions) parser and checker
 *
 * Parses the DER X.509 certificates that TI's K3 ROM (tiboot3) and TIFS
 * (PROC_AUTH_BOOT, for tispl.bin / u-boot.img images) consume: the
 * tbsCertificate span, the signature algorithm and value, the RSA subject
 * public key and the TI extensions under OID 1.3.6.1.4.1.294.1.  Checks the
 * RSA signature (our own public-key-only RSA, ti-k3-rsa.c), hashes a key
 * for comparison against an OTP key hash, and checks a component or payload
 * hash.
 *
 * Every span points into the caller's buffer: the buffer must outlive the
 * TiK3Cert.  No QOM; usable from the ROM stand-in, the DMSC and unit tests.
 *
 * Sources: TI J784S4 TRM SPRUJ52E (Sep 2025) sections 4.5.5-4.5.6; U-Boot
 * 2025.01 (ti-u-boot 11.02.18) tools/binman/btool/openssl.py and
 * tools/binman/etype/ti_secure.py.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_CERT_H
#define HW_MISC_TI_K3_CERT_H

#include "qapi/error.h"

#define TI_K3_CERT_MAX_COMP      5   /* TRM 4.5.5: numComp <= 5 */
#define TI_K3_CERT_MAX_FWL       32  /* our cap on .37 entries */
#define TI_K3_CERT_MAX_FWL_PERM  4   /* our cap on nPermissionRegs */
#define TI_K3_RSA_MAX_BITS       4096

typedef struct TiK3Span {
    const uint8_t *p;
    size_t len;
} TiK3Span;

typedef enum TiK3Sha {
    TI_K3_SHA_NONE = 0,
    TI_K3_SHA_256,
    TI_K3_SHA_384,
    TI_K3_SHA_512,
} TiK3Sha;

typedef enum TiK3SigScheme {
    TI_K3_SIG_PKCS1V15 = 0,     /* shaNNNWithRSAEncryption */
    TI_K3_SIG_PSS,              /* id-RSASSA-PSS */
} TiK3SigScheme;

/* RSA public key: big-endian magnitudes, leading zero bytes stripped */
typedef struct TiK3RsaKey {
    TiK3Span n;
    TiK3Span e;
} TiK3RsaKey;

/* Bits in TiK3Cert.present: one per TI extension found */
enum {
    TI_K3_EXT_BOOT_INFO      = 1u << 0,  /* .1  */
    TI_K3_EXT_IMAGE_INTEG    = 1u << 1,  /* .2  */
    TI_K3_EXT_SWRV           = 1u << 2,  /* .3  */
    TI_K3_EXT_ENCRYPTION     = 1u << 3,  /* .4  */
    TI_K3_EXT_DEBUG          = 1u << 4,  /* .8  */
    TI_K3_EXT_EXT_BOOT_INFO  = 1u << 5,  /* .9  */
    TI_K3_EXT_EXT_ENC_INFO   = 1u << 6,  /* .10 */
    TI_K3_EXT_BOOT           = 1u << 7,  /* .33 */
    TI_K3_EXT_INTEGRITY      = 1u << 8,  /* .34 */
    TI_K3_EXT_LOAD           = 1u << 9,  /* .35 */
    TI_K3_EXT_FIREWALL       = 1u << 10, /* .37 */
    TI_K3_EXT_OTHER_TI       = 1u << 31, /* another 1.3.6.1.4.1.294.1.x */
};

typedef struct TiK3CertComp {          /* ext_boot_info component */
    uint32_t comp_type;     /* 1 SBL, 2 SYSFW, 3 SYSFW inner cert, 0x11, 0x12 */
    uint32_t boot_core;
    uint32_t comp_opts;
    uint64_t dest_addr;
    uint64_t comp_size;
    TiK3Sha sha;
    TiK3Span sha_value;
} TiK3CertComp;

typedef struct TiK3CertEncComp {       /* ext_enc_info component */
    uint32_t comp_num;
    TiK3Span iv;
    TiK3Span rand_string;
    uint32_t iteration_cnt;
    TiK3Span salt;
} TiK3CertEncComp;

typedef struct TiK3CertFwl {           /* firewall (.37) entry */
    uint32_t fwl_id;
    uint32_t region;
    uint32_t control;
    uint32_t n_perm;
    uint32_t perm[TI_K3_CERT_MAX_FWL_PERM];
    uint64_t start;
    uint64_t end;
} TiK3CertFwl;

typedef struct TiK3Cert {
    TiK3Span der;           /* the whole Certificate SEQUENCE */
    TiK3Span tbs;           /* tbsCertificate, tag and length included */

    TiK3SigScheme sig_scheme;
    TiK3Sha sig_hash;
    TiK3Sha pss_mgf_hash;   /* PSS: MGF1 hash */
    uint32_t pss_salt_len;  /* PSS: saltLength from the parameters */
    TiK3Span sig;           /* signature value (BIT STRING contents) */

    TiK3Span spki;          /* SubjectPublicKeyInfo, tag and length included */
    TiK3Span rsa_pub;       /* RSAPublicKey DER (subjectPublicKey contents) */
    TiK3RsaKey key;

    uint32_t present;       /* TI_K3_EXT_* */

    uint32_t swrv;                                  /* .3 */
    struct {                                        /* .1 */
        uint32_t cert_type, boot_core, boot_core_opts;
        uint64_t dest_addr, image_size;
    } boot_info;
    struct {                                        /* .2 */
        TiK3Sha sha;
        TiK3Span sha_value;
    } image_integrity;
    struct {                                        /* .4 */
        TiK3Span iv, rand_string, salt;
        uint32_t iteration_cnt;
    } encryption;
    struct {                                        /* .8 */
        TiK3Span uid;
        uint32_t type, core_dbg_en, core_dbg_sec_en;
    } debug;
    struct {                                        /* .9 */
        uint64_t ext_img_size;
        uint32_t num_comp;
        TiK3CertComp comp[TI_K3_CERT_MAX_COMP];
    } ext_boot_info;
    struct {                                        /* .10 */
        uint32_t num_comp;
        TiK3CertEncComp comp[TI_K3_CERT_MAX_COMP];
    } ext_enc_info;
    struct {                                        /* .33 */
        uint32_t proc_id, flags_set, flags_clr;
        uint64_t reset_vec;
        uint32_t flags_valid;
    } boot;
    struct {                                        /* .34 */
        TiK3Sha sha;
        TiK3Span sha_value;
        uint64_t image_size;
    } integrity;
    struct {                                        /* .35 */
        uint64_t dest_addr;
        uint32_t auth_in_place;
    } load;
    struct {                                        /* .37 */
        uint32_t num_config;
        TiK3CertFwl entry[TI_K3_CERT_MAX_FWL];
    } firewall;
} TiK3Cert;

/*
 * Parse the certificate at the start of @buf (@len bytes; trailing payload
 * allowed: cert->der.len tells where the cert ends).  0 on success, -1 with
 * @errp set to the reason on malformed or unsupported input.  Never reads
 * outside [buf, buf + len).
 */
int ti_k3_cert_parse(const uint8_t *buf, size_t len, TiK3Cert *cert,
                     Error **errp);

/*
 * Verify the certificate's signature over its tbsCertificate, with @key or,
 * if @key is NULL, the certificate's own subject public key.  PKCS#1 v1.5
 * or RSASSA-PSS (any salt length) as the signature algorithm says.
 */
int ti_k3_cert_verify_sig(const TiK3Cert *cert, const TiK3RsaKey *key,
                          Error **errp);

/*
 * SHA-512 of the certificate's public key, as an OTP key hash (SMPKH,
 * BMPKH) would hold it.  TISCI's Key Writer page (12.02.03, read
 * 2026-11-29): "The SMPK Hash and the BMPK Hash are computed using SHA-512
 * Algorithm to hash the corresponding public keys in DER format"; which
 * DER structure it does not say, nor does the TRM or any TI download we
 * hold (grep smpk|bmpk|public key hash).  @spki false hashes the DER
 * RSAPublicKey, true the whole SubjectPublicKeyInfo.
 * @out gets 64 bytes.
 */
/*
 * TI's documented authentication profile on HS devices: an RSA-4096 key,
 * a PKCS#1 v1.5 signature over SHA-512, and SHA-512 image and component
 * hashes (TISCI "Authentication"; TRM SPRUJ52E 4.5.5). 0 if @cert keeps to
 * it, else -1 with the first deviation in @errp. The parser accepts more
 * (512..4096-bit keys, PSS, SHA-256/384): auth-strict=off.
 */
int ti_k3_cert_check_strict(const TiK3Cert *cert, Error **errp);

int ti_k3_cert_key_hash(const TiK3Cert *cert, bool spki, uint8_t out[64],
                        Error **errp);

/*
 * Check @data (@len bytes) against a hash from an extension: @comp is an
 * ext_boot_info component index (0-based), or -1 for the cert-level hash
 * (.34 integrity, else .2 image_integrity).  For .34 also @len must equal
 * imageSize; for a component @len must equal compSize.
 */
int ti_k3_cert_check_hash(const TiK3Cert *cert, int comp,
                          const uint8_t *data, size_t len, Error **errp);

/* ti-k3-rsa.c: public-key RSA, modulus up to TI_K3_RSA_MAX_BITS */
size_t ti_k3_sha_len(TiK3Sha sha);
int ti_k3_sha(TiK3Sha sha, const uint8_t *data, size_t len, uint8_t *out,
              Error **errp);
/* @out gets n.len bytes: sig^e mod n, big-endian, zero-padded */
int ti_k3_rsa_public(const TiK3RsaKey *key, const uint8_t *sig,
                     size_t sig_len, uint8_t *out, Error **errp);
int ti_k3_rsa_verify_pkcs1(const TiK3RsaKey *key, TiK3Sha sha,
                           const uint8_t *msg, size_t msg_len,
                           const uint8_t *sig, size_t sig_len, Error **errp);
/* @salt_len < 0: any salt length (recovered from the encoding) */
int ti_k3_rsa_verify_pss(const TiK3RsaKey *key, TiK3Sha sha, TiK3Sha mgf_sha,
                         int salt_len, const uint8_t *msg, size_t msg_len,
                         const uint8_t *sig, size_t sig_len, Error **errp);

#endif
