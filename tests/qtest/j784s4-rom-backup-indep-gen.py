#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (c) 2026 Vectorfield
#
# Writes j784s4-rom-backup-indep-certs.h: the X.509 certificates of the boot
# images j784s4-rom-backup-indep-test.c places on its boot media, built from
# TI's documents only (SPRUJ52E 4.5: the image is a certificate followed by
# the blob; 4.5.4.1 boot info 1.3.6.1.4.1.294.1.1, 4.5.4.2 image integrity
# 1.3.6.1.4.1.294.1.2; 4.5.5.2 ext_boot_info 1.3.6.1.4.1.294.1.9 with one
# component, the SBL, then two (SBL, SYS-FW: 4.5.5.5 GP ordering), "same as legacy flow" (4.5.5); 4.5.6.1.1 degenerate RSA keys, signature = digest).
# The blob is pat(tag, i), computed the same way in the test.
#
# Run: python3 j784s4-rom-backup-indep-gen.py > j784s4-rom-backup-indep-certs.h
# (needs the python cryptography package for the real RSA key)
import hashlib
from cryptography.hazmat.primitives.asymmetric import rsa, padding
from cryptography.hazmat.primitives import hashes

LOAD_ADDR = 0x41C00000
BLOB_LEN = 1024
FW_ADDR = 0x00040000


def pat(tag, i):
    if i < 4:
        return (0xB0071D00 | tag) >> (8 * i) & 0xFF
    return (tag * 37 + i * 13 + (i >> 8)) & 0xFF


def blob(tag):
    return bytes(pat(tag, i) for i in range(BLOB_LEN))


def tlv(t, body):
    n = len(body)
    if n < 0x80:
        ln = bytes([n])
    elif n < 0x100:
        ln = bytes([0x81, n])
    else:
        ln = bytes([0x82, n >> 8, n & 0xFF])
    return bytes([t]) + ln + body


def seq(*xs):
    return tlv(0x30, b"".join(xs))


def integer(v):
    b = v.to_bytes(max(1, (v.bit_length() + 8) // 8), "big")
    return tlv(0x02, b)


def oid(s):
    p = [int(x) for x in s.split(".")]
    out = bytes([40 * p[0] + p[1]])
    for v in p[2:]:
        enc = [v & 0x7F]
        v >>= 7
        while v:
            enc.insert(0, 0x80 | (v & 0x7F))
            v >>= 7
        out += bytes(enc)
    return tlv(0x06, out)


def octets(b):
    return tlv(0x04, b)


NULL = b"\x05\x00"
SHA512 = "2.16.840.1.101.3.4.2.3"
SHA512_RSA = "1.2.840.113549.1.1.13"


def name(cn):
    return seq(tlv(0x31, seq(oid("2.5.4.3"), tlv(0x0C, cn.encode()))))


def tbs(n, e, tag, legacy=False, inner=None):
    b = blob(tag)
    digest = hashlib.sha512(b).digest()
    # 4.5.5.2: extImgSize, numComp, then per component compType (1 = SBL,
    # 4.5.5.3), bootCore (16 = MCU), compOpts, destAddr, compSize, shaType,
    # shaValue
    comp1 = seq(integer(1), integer(16), integer(0),
                octets(LOAD_ADDR.to_bytes(4, "big")), integer(len(b)),
                oid(SHA512), octets(digest))
    # 4.5.5.5: on GP Comp#2 is the SYS-FW binary (a stand-in blob here)
    fw = blob(tag + 100)
    comp2 = seq(integer(2), integer(0), integer(0),
                octets(FW_ADDR.to_bytes(4, "big")), integer(len(fw)),
                oid(SHA512), octets(hashlib.sha512(fw).digest()))
    ext_boot = seq(integer(len(b) + len(fw)), integer(2), comp1, comp2)
    if inner is not None:
        # HS-FS / HS-SE non-prime: the SYS-FW inner certificate (compType 3,
        # 4.5.5.3) is mandatory (4.5.5 intro); TI places it at Comp#2, #3
        # or #5 (4.5.5.5, 4.5.5.1, 4.5.5.7): here Comp#3, after SYS-FW
        comp3 = seq(integer(3), integer(0), integer(0),
                    octets((0).to_bytes(4, "big")), integer(len(inner)),
                    oid(SHA512), octets(hashlib.sha512(inner).digest()))
        ext_boot = seq(integer(len(b) + len(fw) + len(inner)), integer(3),
                       comp1, comp2, comp3)
    boot_info = seq(integer(1), integer(16), integer(0),
                    octets(LOAD_ADDR.to_bytes(4, "big")), integer(len(b)))
    integrity = seq(oid(SHA512), octets(hashlib.sha512(b).digest()))
    bc = seq(oid("2.5.29.19"), octets(seq(tlv(0x01, b"\xff"))))
    if legacy:
        exts = seq(bc, seq(oid("1.3.6.1.4.1.294.1.1"), octets(boot_info)),
                   seq(oid("1.3.6.1.4.1.294.1.2"), octets(integrity)))
    else:
        exts = seq(bc, seq(oid("1.3.6.1.4.1.294.1.9"), octets(ext_boot)))
    if inner is not None:
        # sw_rev (4.5.6.2's swrv, 1.3.6.1.4.1.294.1.3): rollback 1, the HS
        # images' software revision
        swrv = seq(oid("1.3.6.1.4.1.294.1.3"), octets(seq(integer(1))))
        exts = seq(bc, seq(oid("1.3.6.1.4.1.294.1.9"), octets(ext_boot)),
                   swrv)
    spki = seq(seq(oid("1.2.840.113549.1.1.1"), NULL),
               tlv(0x03, b"\x00" + seq(integer(n), integer(e))))
    return seq(tlv(0xA0, integer(2)), integer(tag + 1),
               seq(oid(SHA512_RSA), NULL), name("rom-backup-indep"),
               seq(tlv(0x17, b"260101000000Z"), tlv(0x17, b"360101000000Z")),
               name("rom-backup-indep"), spki, tlv(0xA3, exts))


def cert(t, sig):
    return seq(t, seq(oid(SHA512_RSA), NULL), tlv(0x03, b"\x00" + sig))


def degenerate_sig(t, n):
    # 4.5.6.1.1: private exponent 1, so the signature is the padded digest
    # info itself (PKCS #1 v1.5, EMSA encoding)
    k = (n.bit_length() + 7) // 8
    di = seq(seq(oid(SHA512), NULL), octets(hashlib.sha512(t).digest()))
    return b"\x00\x01" + b"\xff" * (k - len(di) - 3) + b"\x00" + di


def emit(cname, der, comment):
    print("/* %s */" % comment)
    print("static const uint8_t %s[] = {" % cname)
    for i in range(0, len(der), 12):
        print("    " + " ".join("0x%02x," % x for x in der[i:i + 12]))
    print("};")
    print()


def main():
    deg = rsa.generate_private_key(public_exponent=65537, key_size=1024)
    dn = deg.public_key().public_numbers().n
    real = rsa.generate_private_key(public_exponent=65537, key_size=4096)
    small = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    sn = small.public_key().public_numbers().n
    rn = real.public_key().public_numbers().n
    print("/* SPDX-License-Identifier: GPL-2.0-or-later */")
    print("/* Copyright (c) 2026 Vectorfield */")
    print("/* Generated by j784s4-rom-backup-indep-gen.py; do not edit. */")
    print()
    print("#define ROM_BACKUP_LOAD_ADDR 0x%08xu" % LOAD_ADDR)
    print("#define ROM_BACKUP_BLOB_LEN %d" % BLOB_LEN)
    print("/* ext_boot_info images: Comp#2, a SYS-FW blob pat(tag + 100, i) of")
    print(" * the same length, follows the SBL blob; legacy images have none */")
    print()
    for tag in (1, 2, 3):
        t = tbs(dn, 1, tag)
        emit("cert_deg_%d" % tag, cert(t, degenerate_sig(t, dn)),
             "degenerate key (e = d = 1), correct signature, blob tag %d" % tag)
    t = tbs(dn, 1, 1, legacy=True)
    emit("cert_legacy_1", cert(t, degenerate_sig(t, dn)),
         "legacy boot_info + image_integrity, degenerate key, blob tag 1")
    t = tbs(dn, 1, 1)
    bad = bytearray(degenerate_sig(t, dn))
    bad[-1] ^= 0x5A
    emit("cert_deg_badsig_1", cert(t, bytes(bad)),
         "degenerate key, signature with a wrong digest, blob tag 1")
    # the SYS-FW inner certificate: a plain certificate signed by the key
    spki = seq(seq(oid("1.2.840.113549.1.1.1"), NULL),
               tlv(0x03, b"\x00" + seq(integer(rn), integer(65537))))
    it = seq(tlv(0xA0, integer(2)), integer(99),
             seq(oid(SHA512_RSA), NULL), name("sysfw-inner"),
             seq(tlv(0x17, b"260101000000Z"), tlv(0x17, b"360101000000Z")),
             name("sysfw-inner"), spki)
    inner = cert(it, real.sign(it, padding.PKCS1v15(), hashes.SHA512()))
    emit("cert_inner", inner,
         "SYS-FW inner certificate (Comp#3 of the HS images), RSA-4096")
    t = tbs(rn, 65537, 1)
    s = bytearray(real.sign(t, padding.PKCS1v15(), hashes.SHA512()))
    s[-1] ^= 0x5A
    emit("cert_rsa_badsig_gp_1", cert(t, bytes(s)),
         "GP form (no inner certificate), RSA-4096 key, signature corrupted, "
         "blob tag 1")
    for tag in (1, 2):
        t = tbs(rn, 65537, tag, inner=inner)
        emit("cert_rsa_%d" % tag,
             cert(t, real.sign(t, padding.PKCS1v15(), hashes.SHA512())),
             "RSA-4096 key, e 65537, signed with it, blob tag %d" % tag)
    t = tbs(rn, 65537, 1, inner=inner)
    s = bytearray(real.sign(t, padding.PKCS1v15(), hashes.SHA512()))
    s[-1] ^= 0x5A
    emit("cert_rsa_badsig_1", cert(t, bytes(s)),
         "RSA-4096 key, signature corrupted, blob tag 1")
    t = tbs(sn, 65537, 1, inner=inner)
    emit("cert_rsa2k_1",
         cert(t, small.sign(t, padding.PKCS1v15(), hashes.SHA512())),
         "RSA-2048 key, e 65537, signed with it, blob tag 1")


main()
