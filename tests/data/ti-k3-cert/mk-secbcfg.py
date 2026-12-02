#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make the HS-SE security board configuration vectors of j784s4-efuse-test.

Run as:  python3 -I mk-secbcfg.py <outdir>

The build runs it (tests/data/ti-k3-cert/meson.build) into the build tree;
the tests read the vectors from there.  $OPENSSL names the openssl binary
(default: openssl on $PATH).

Uses the host openssl with two fresh RSA-4096 test keys (never TI's, never
a customer's): key S stands for the SMPK, key M for the BMPK.  Their private
halves live in a temporary directory and are deleted with it; only the
SHA-512 of each DER RSAPublicKey (what the machine's smpkh= / bmpkh= take) is
written out.  The encryption keys are fixed test values, no secrets:
SMEK = bytes 00..1f, BMEK = bytes a0..bf (machine smek= / bmek=).

Format (TI TISCI 12.02.03, "Signing Board Configuration on HS devices" and
sec_cert_format): the structure of BOARDCFG_SEC, zero padded to 16 bytes,
a 32-byte random string appended, AES-256-CBC with the MEK and a random IV;
in front of it an X.509 certificate signed by the MPK with the extensions
.3 (swrev), .34 (SHA-512 and length of the encrypted blob) and .4
(initalVector, randomString, iterationCnt 0, salt 0).

  secbcfg-smpkh.hex     128 hex digits, SHA-512 of key S's RSAPublicKey
  secbcfg-bmpkh.hex     the same of key M
  secbcfg-hsse.bin      key S, swrev 1, SMEK: every OTP MMR readable by all
                        hosts (non-secure), write_host 10, DKEK for all
                        hosts with export
  secbcfg-hsse-plain.bin  key S, swrev 1, signed but not encrypted (no .4)
  secbcfg-hsse-bmpk.bin   key M, swrev 1, BMEK: the same structure
  secbcfg-raw.bin       the plain 349-byte structure
  keyrev-dual.bin       WRITE_KEYREV's dual signed certificate: secondary
                        (key M, .34 over the primary) + primary (key S)
"""

import hashlib
import os
import struct
import subprocess
import sys
import tempfile

SMEK = bytes(range(0x00, 0x20))
BMEK = bytes(range(0xa0, 0xc0))

HEAD = '''[ req ]
distinguished_name = dn
x509_extensions = v3_ca
prompt = no
dirstring_type = nobmp

[ dn ]
C = SE
CN = QEMU Test Signer

[ v3_ca ]
basicConstraints = CA:true
'''


OPENSSL = os.environ.get('OPENSSL', 'openssl')


def run(*args):
    subprocess.run([OPENSSL, *args], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)


def sec_bcfg():
    """TI's sec-cfg.yaml layout (U-Boot board/ti/j784s4), OTP opened."""
    b = struct.pack('<BB', 0, 1)
    b += struct.pack('<HH', 0xf1ea, 164) + bytes(160)
    b += struct.pack('<HH', 0x8d27, 68) + bytes(64)
    b += struct.pack('<HH', 0x4081, 69) + bytes([128, 2] * 32) + bytes([10])
    b += struct.pack('<HH', 0x5170, 12) + bytes([128, 0, 0, 0, 0x5a, 0, 0, 0])
    b += struct.pack('<HH', 0x23be, 0) + bytes(4)
    b += struct.pack('<HH', 0x42af, 16) + bytes(12)
    b += struct.pack('<HH', 0x608f, 10) + bytes(6)
    assert len(b) == 349
    return b


def encrypt(tmp, mek, data):
    iv, rs = os.urandom(16), os.urandom(32)
    plain = data + bytes(-len(data) % 16) + rs
    pf, cf = os.path.join(tmp, 'plain'), os.path.join(tmp, 'cipher')
    with open(pf, 'wb') as f:
        f.write(plain)
    run('enc', '-aes-256-cbc', '-nopad', '-K', mek.hex(), '-iv', iv.hex(),
        '-in', pf, '-out', cf)
    with open(cf, 'rb') as f:
        return f.read(), iv, rs


def cfg(payload, swrev=None, enc=None):
    s = HEAD + '1.3.6.1.4.1.294.1.34 = ASN1:SEQUENCE:integrity\n'
    if swrev is not None:
        s += '1.3.6.1.4.1.294.1.3 = ASN1:SEQUENCE:swrv\n'
    if enc:
        s += '1.3.6.1.4.1.294.1.4 = ASN1:SEQUENCE:encryption\n'
    s += f'''
[ integrity ]
shaType = OID:2.16.840.1.101.3.4.2.3
shaValue = FORMAT:HEX,OCT:{hashlib.sha512(payload).hexdigest()}
imageSize = INTEGER:{len(payload)}
'''
    if swrev is not None:
        s += f'\n[ swrv ]\nswrv = INTEGER:{swrev}\n'
    if enc:
        s += f'''
[ encryption ]
initalVector = FORMAT:HEX,OCT:{enc[0].hex()}
randomString = FORMAT:HEX,OCT:{enc[1].hex()}
iterationCnt = INTEGER:0
salt = FORMAT:HEX,OCT:{'00' * 32}
'''
    return s


def make_cert(tmp, key, text):
    cfgf, out = os.path.join(tmp, 'cfg'), os.path.join(tmp, 'cert.der')
    with open(cfgf, 'w') as f:
        f.write(text)
    run('req', '-new', '-x509', '-key', key, '-nodes', '-days', '3650',
        '-outform', 'DER', '-out', out, '-config', cfgf, '-sha512')
    with open(out, 'rb') as f:
        return f.read()


def pkh(tmp, key):
    out = os.path.join(tmp, 'pub.der')
    run('rsa', '-in', key, '-RSAPublicKey_out', '-outform', 'DER', '-out', out)
    with open(out, 'rb') as f:
        return hashlib.sha512(f.read()).hexdigest()


def write(outdir, name, data):
    with open(os.path.join(outdir, name), 'wb') as f:
        f.write(data)


def main():
    if len(sys.argv) != 2:
        sys.exit('usage: mk-secbcfg.py <outdir>')
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='mk-secbcfg-') as tmp:
        key_s, key_m = os.path.join(tmp, 's.pem'), os.path.join(tmp, 'm.pem')
        for key in (key_s, key_m):
            run('genpkey', '-algorithm', 'RSA', '-pkeyopt',
                'rsa_keygen_bits:4096', '-out', key)
        write(outdir, 'secbcfg-smpkh.hex', pkh(tmp, key_s).encode())
        write(outdir, 'secbcfg-bmpkh.hex', pkh(tmp, key_m).encode())
        raw = sec_bcfg()
        write(outdir, 'secbcfg-raw.bin', raw)
        blob, iv, rs = encrypt(tmp, SMEK, raw)
        write(outdir, 'secbcfg-hsse.bin',
              make_cert(tmp, key_s, cfg(blob, 1, (iv, rs))) + blob)
        plain = raw + bytes(-len(raw) % 16) + os.urandom(32)
        write(outdir, 'secbcfg-hsse-plain.bin',
              make_cert(tmp, key_s, cfg(plain, 1)) + plain)
        blob, iv, rs = encrypt(tmp, BMEK, raw)
        write(outdir, 'secbcfg-hsse-bmpk.bin',
              make_cert(tmp, key_m, cfg(blob, 1, (iv, rs))) + blob)
        primary = make_cert(tmp, key_s, HEAD)
        write(outdir, 'keyrev-dual.bin',
              make_cert(tmp, key_m, cfg(primary)) + primary)


if __name__ == '__main__':
    main()
