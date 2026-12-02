#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make test vectors for QEMU's TI K3 boot certificate parser (ti-k3-cert).

Run as:  python3 -I mk-certs.py <outdir>

The build runs it (tests/data/ti-k3-cert/meson.build) into the build tree;
the tests read the vectors from there.  $OPENSSL names the openssl binary
(default: openssl on $PATH).

Uses the host openssl to generate fresh test keys (never TI's) and to sign
X.509 certificates carrying TI's extensions (1.3.6.1.4.1.294.1.x, encoded as
U-Boot's tools/binman/btool/openssl.py does), each followed by its payload:

  key-a.pub.pem        RSA-4096, e=65537, test key's public half
  key-b.pub.pem        RSA-2048, e=65537, test key's public half
  key-a.pkh.hex        128 hex digits, SHA-512 of key A's DER RSAPublicKey
                       (what the machine's smpkh= / bmpkh= take)
  pkcs1-sha{256,384,512}.bin   key A, PKCS#1 v1.5, .3 .33 .34 .35 .37
  pss-sha512.bin       key A, RSASSA-PSS, salt 64
  pss-sha384-salt0.bin key A, RSASSA-PSS, salt 0
  pss-sha256-b.bin     key B, RSASSA-PSS, salt 32
  rom.bin              key A, tiboot3 style: .3 .8 .9 (3 components) .10
  tiboot3.bin          key A as the "custMpk", tiboot3 as TI's HS images:
                       .3 (swrv 1) .8 .9 with 5 SHA-512 components (0x1
                       SBL for the MCU R5 at 0x41c00000, 0x2 TIFS, 0x12
                       TIFS data, 0x3 TIFS inner certificate, 0x11 DM data)
  tiboot3-noinner.bin  the same without the 0x3 inner certificate
  load0-ram.bin        pkcs1-sha512.bin with .35 authInPlace 0, destAddr
                       0x88000000 (DDR)
  load0-mmio.bin       authInPlace 0, destAddr 0x44083000 (DMSC registers)
  load1.bin            authInPlace 1 (in place)
  pss-salt-mismatch.bin key A, PSS SHA-512: declares saltLength 32, signed
                       with salt 64
  legacy.bin           key A, old style: .1 .2 (SHA-256) .3 .4
  tampered-payload.bin pkcs1-sha512.bin with one payload byte flipped
  tampered-tbs.bin     pkcs1-sha512.bin with one subject byte changed
  wrong-key.bin        subject key A, signed by key B
  bad-*.der            malformed: truncated, long length, numComp 6,
                       negative swrv, short shaValue, unknown hash OID

The values the unit test expects are fixed below (FIT_*, ROM_*); keys and
payloads are random, so every run gives new files and the tests read
everything that depends on them (lengths, key hashes) from these files.
"""

import hashlib
import os
import subprocess
import sys
import tempfile

FIT_PAYLOAD = 4096
ROM_COMPS = [(1, 16, 0, 0x41c00000, 1000, 512),
             (2, 0, 0, 0x00040000, 2000, 512),
             (18, 0, 0, 0x00066800, 300, 384)]
# TI's HS tiboot3 layout (unit test on SDK 11.02.02.05): type, core, opts,
# dest, size, SHA bits; the 0x3 component's size is that of its certificate.
TIBOOT3_COMPS = [(1, 16, 0, 0x41c00000, 4096, 512),
                 (2, 0, 0, 0x00040000, 3000, 512),
                 (18, 0, 0, 0x00066800, 400, 512),
                 (3, 0, 0, 0x00000000, 0, 512),
                 (17, 16, 0, 0x41c80000, 500, 512)]
LEGACY_SIZE = 777
SHA_OID = {256: '2.16.840.1.101.3.4.2.1', 384: '2.16.840.1.101.3.4.2.2',
           512: '2.16.840.1.101.3.4.2.3'}


OPENSSL = os.environ.get('OPENSSL', 'openssl')


def run(*args):
    subprocess.run([OPENSSL, *args], check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)


def sha(bits, data):
    return hashlib.new('sha%d' % bits, data).hexdigest()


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


def fit_cfg(bits, payload, dest='80080000', aip=2):
    return HEAD + f'''1.3.6.1.4.1.294.1.3 = ASN1:SEQUENCE:swrv
1.3.6.1.4.1.294.1.33 = ASN1:SEQUENCE:boot
1.3.6.1.4.1.294.1.34 = ASN1:SEQUENCE:integrity
1.3.6.1.4.1.294.1.35 = ASN1:SEQUENCE:load
1.3.6.1.4.1.294.1.37 = ASN1:SEQUENCE:firewall

[ swrv ]
swrv = INTEGER:3

[ boot ]
bootCore = INTEGER:32
bootCoreOpts_set = INTEGER:0
bootCoreOpts_clr = INTEGER:0
resetVec = FORMAT:HEX,OCT:80080000
flagsValid = FORMAT:HEX,OCT:00000000
rsvd1 = INTEGER:0x00
rsdv2 = INTEGER:0x00
rsdv3 = INTEGER:0x00

[ integrity ]
shaType = OID:{SHA_OID[bits]}
shaValue = FORMAT:HEX,OCT:{sha(bits, payload)}
imageSize = INTEGER:{len(payload)}

[ load ]
destAddr = FORMAT:HEX,OCT:{dest}
authInPlace = INTEGER:{aip}

[ firewall ]
numFirewallRegions = INTEGER:2
firewallID2571 = INTEGER:257
region2571 = INTEGER:1
control2571 = INTEGER:0x31a
nPermissionRegs2571 = INTEGER:2
permissions25710 = INTEGER:0xc3ffff
permissions25711 = INTEGER:0x0
startAddress2571 = FORMAT:HEX,OCT:70000000
endAddress2571 = FORMAT:HEX,OCT:7001ffff
firewallID40 = INTEGER:4
region40 = INTEGER:0
control40 = INTEGER:0x1a
nPermissionRegs40 = INTEGER:1
permissions400 = INTEGER:0xffffff
startAddress40 = FORMAT:HEX,OCT:0080000000
endAddress40 = FORMAT:HEX,OCT:008fffffff
'''


def rom_cfg(comps, ncomp=None, table=ROM_COMPS, enc=True):
    total = sum(len(c) for c in comps)
    n = len(table) if ncomp is None else ncomp
    s = HEAD + '''1.3.6.1.4.1.294.1.3 = ASN1:SEQUENCE:swrv
1.3.6.1.4.1.294.1.9 = ASN1:SEQUENCE:ext_boot_info
1.3.6.1.4.1.294.1.8 = ASN1:SEQUENCE:debug
''' + ('''1.3.6.1.4.1.294.1.10 = ASN1:SEQUENCE:ext_enc_info
''' if enc else '''''') + '''

[ swrv ]
swrv = INTEGER:1

[ debug ]
debugUID = FORMAT:HEX,OCT:''' + '00' * 32 + '''
debugType = INTEGER:4
coreDbgEn = INTEGER:0
coreDbgSecEn = INTEGER:0

[ ext_enc_info ]
numComp = INTEGER:1
enc1 = SEQUENCE:enc1

[ enc1 ]
compNum = INTEGER:1
iv = FORMAT:HEX,OCT:474bfd801866beecc7ab6d4c61490e1a
randString = FORMAT:HEX,OCT:772fc5810fa36f516e595ad8adf19260f47a8461f193892746692fbb932727a1
iterationCnt = INTEGER:0
salt = FORMAT:HEX,OCT:42ea40851298339c8baa84f29d6b68d0

[ ext_boot_info ]
'''
    s += f'extImgSize = INTEGER:{total}\nnumComp = INTEGER:{n}\n'
    secs = ''
    for i in range(n):
        t, core, opts, dest, size, bits = table[i % len(table)]
        data = comps[i % len(comps)]
        s += f'comp{i + 1} = SEQUENCE:comp{i + 1}\n'
        secs += f'''
[ comp{i + 1} ]
compType = INTEGER:{t}
bootCore = INTEGER:{core}
compOpts = INTEGER:{opts}
destAddr = FORMAT:HEX,OCT:{dest:08x}
compSize = INTEGER:{len(data)}
shaType = OID:{SHA_OID[bits]}
shaValue = FORMAT:HEX,OCT:{sha(bits, data)}
'''
    return s + secs


def legacy_cfg(payload):
    return HEAD + f'''1.3.6.1.4.1.294.1.1 = ASN1:SEQUENCE:boot_seq
1.3.6.1.4.1.294.1.2 = ASN1:SEQUENCE:image_integrity
1.3.6.1.4.1.294.1.3 = ASN1:SEQUENCE:swrv
1.3.6.1.4.1.294.1.4 = ASN1:SEQUENCE:encryption

[ boot_seq ]
certType = INTEGER:1
bootCore = INTEGER:16
bootCoreOpts = INTEGER:0
destAddr = FORMAT:HEX,OCT:41c00000
imageSize = INTEGER:{len(payload)}

[ image_integrity ]
shaType = OID:{SHA_OID[256]}
shaValue = FORMAT:HEX,OCT:{sha(256, payload)}

[ swrv ]
swrv = INTEGER:0

[ encryption ]
initalVector = FORMAT:HEX,OCT:{'11' * 16}
randomString = FORMAT:HEX,OCT:{'22' * 32}
iterationCnt = INTEGER:0
salt = FORMAT:HEX,OCT:{'00' * 32}
'''


def write(path, data):
    with open(path, 'wb') as f:
        f.write(data)


def make_cert(tmp, key, cfg, bits, pss_salt=None):
    cfgf = os.path.join(tmp, 'cfg')
    out = os.path.join(tmp, 'cert.der')
    with open(cfgf, 'w') as f:
        f.write(cfg)
    args = ['req', '-new', '-x509', '-key', key, '-nodes', '-days', '3650',
            '-outform', 'DER', '-out', out, '-config', cfgf, '-sha%d' % bits]
    if pss_salt is not None:
        args += ['-sigopt', 'rsa_padding_mode:pss',
                 '-sigopt', 'rsa_pss_saltlen:%d' % pss_salt,
                 '-sigopt', 'rsa_mgf1_md:sha%d' % bits]
    run(*args)
    with open(out, 'rb') as f:
        return f.read()


def make_cross(tmp, subj_key, ca_key, cfg, bits):
    """Certificate for subj_key's public key, signed by ca_key."""
    cfgf = os.path.join(tmp, 'cfg')
    csr = os.path.join(tmp, 'req.pem')
    ca = os.path.join(tmp, 'ca.pem')
    out = os.path.join(tmp, 'cross.der')
    with open(cfgf, 'w') as f:
        f.write(cfg)
    run('req', '-new', '-key', subj_key, '-out', csr, '-config', cfgf)
    run('req', '-new', '-x509', '-key', ca_key, '-out', ca, '-days', '3650',
        '-config', cfgf, '-sha%d' % bits)
    run('x509', '-req', '-in', csr, '-CA', ca, '-CAkey', ca_key,
        '-CAcreateserial', '-days', '3650', '-sha%d' % bits,
        '-extfile', cfgf, '-extensions', 'v3_ca', '-outform', 'DER',
        '-out', out)
    with open(out, 'rb') as f:
        return f.read()


def salt_mismatch(tmp, key, cfg):
    """PSS SHA-512 certificate whose parameters say saltLength 32 (in the
    tbs and the outer algorithm) while its signature uses salt 64."""
    der = bytearray(make_cert(tmp, key, cfg, 512, 64))
    old, new = bytes.fromhex('a203020140'), bytes.fromhex('a203020120')
    assert der.count(old) == 2
    der = bytearray(bytes(der).replace(old, new))
    tlen = 4 + (der[6] << 8 | der[7])
    assert der[4:6] == b'\x30\x82'
    tbsf = os.path.join(tmp, 'tbs.bin')
    sigf = os.path.join(tmp, 'tbs.sig')
    write(tbsf, bytes(der[4:4 + tlen]))
    run('dgst', '-sha512', '-sign', key, '-sigopt', 'rsa_padding_mode:pss',
        '-sigopt', 'rsa_pss_saltlen:64', '-sigopt', 'rsa_mgf1_md:sha512',
        '-out', sigf, tbsf)
    with open(sigf, 'rb') as f:
        sig = f.read()
    assert len(sig) == 512 and der[-517:-512] == bytes.fromhex('0382020100')
    der[-512:] = sig
    return bytes(der)


def main():
    if len(sys.argv) != 2:
        sys.exit('usage: mk-certs.py <outdir>')
    outdir = sys.argv[1]
    os.makedirs(outdir, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='sb-mkcerts-') as tmp:
        # The private keys live only in tmp and go with it: only their
        # public halves are written out (no key is ever committed).
        key_a = os.path.join(tmp, 'key-a.pem')
        key_b = os.path.join(tmp, 'key-b.pem')
        for key, bits in ((key_a, 4096), (key_b, 2048)):
            run('genpkey', '-algorithm', 'RSA', '-pkeyopt',
                'rsa_keygen_bits:%d' % bits, '-out', key)
            run('pkey', '-in', key, '-pubout', '-out',
                os.path.join(outdir, os.path.basename(key)[:-4] + '.pub.pem'))
        pub = os.path.join(tmp, 'key-a.pub.der')
        run('rsa', '-in', key_a, '-RSAPublicKey_out', '-outform', 'DER',
            '-out', pub)
        with open(pub, 'rb') as f:
            write(os.path.join(outdir, 'key-a.pkh.hex'),
                  hashlib.sha512(f.read()).hexdigest().encode())
        payload = os.urandom(FIT_PAYLOAD)
        for bits in (256, 384, 512):
            cert = make_cert(tmp, key_a, fit_cfg(bits, payload), bits)
            write(os.path.join(outdir, 'pkcs1-sha%d.bin' % bits),
                  cert + payload)
            if bits == 512:
                good = cert
        cert = make_cert(tmp, key_a, fit_cfg(512, payload), 512, 64)
        write(os.path.join(outdir, 'pss-sha512.bin'), cert + payload)
        cert = make_cert(tmp, key_a, fit_cfg(384, payload), 384, 0)
        write(os.path.join(outdir, 'pss-sha384-salt0.bin'), cert + payload)
        cert = make_cert(tmp, key_b, fit_cfg(256, payload), 256, 32)
        write(os.path.join(outdir, 'pss-sha256-b.bin'), cert + payload)

        bad = bytearray(payload)
        bad[100] ^= 0x01
        write(os.path.join(outdir, 'tampered-payload.bin'), good + bytes(bad))
        i = good.find(b'QEMU Test Signer', good.find(b'QEMU Test Signer') + 1)
        assert i > 0
        tbs = bytearray(good)
        tbs[i] ^= 0x20                      # 'Q' -> 'q' in the subject
        write(os.path.join(outdir, 'tampered-tbs.bin'), bytes(tbs) + payload)
        cert = make_cross(tmp, key_a, key_b, fit_cfg(512, payload), 512)
        write(os.path.join(outdir, 'wrong-key.bin'), cert + payload)
        for name, dest, aip in (('load0-ram', '88000000', 0),
                                ('load0-mmio', '44083000', 0),
                                ('load1', '80080000', 1)):
            cert = make_cert(tmp, key_a, fit_cfg(512, payload, dest, aip), 512)
            write(os.path.join(outdir, name + '.bin'), cert + payload)
        write(os.path.join(outdir, 'pss-salt-mismatch.bin'),
              salt_mismatch(tmp, key_a, fit_cfg(512, payload)) + payload)

        comps = [os.urandom(c[4]) for c in ROM_COMPS]
        cert = make_cert(tmp, key_a, rom_cfg(comps), 512)
        write(os.path.join(outdir, 'rom.bin'), cert + b''.join(comps))
        inner = make_cert(tmp, key_a, HEAD, 512)
        comps = [inner if c[0] == 3 else os.urandom(c[4])
                 for c in TIBOOT3_COMPS]
        cert = make_cert(tmp, key_a, rom_cfg(comps, table=TIBOOT3_COMPS,
                                             enc=False), 512)
        write(os.path.join(outdir, 'tiboot3.bin'), cert + b''.join(comps))
        t4 = [c for c in TIBOOT3_COMPS if c[0] != 3]
        c4 = [c for c in comps if c is not inner]
        cert = make_cert(tmp, key_a, rom_cfg(c4, table=t4, enc=False), 512)
        write(os.path.join(outdir, 'tiboot3-noinner.bin'), cert + b''.join(c4))
        comps = [os.urandom(c[4]) for c in ROM_COMPS]
        lp = os.urandom(LEGACY_SIZE)
        cert = make_cert(tmp, key_a, legacy_cfg(lp), 512)
        write(os.path.join(outdir, 'legacy.bin'), cert + lp)

        # malformed set
        write(os.path.join(outdir, 'bad-truncated.der'), good[:len(good) // 2])
        longer = bytearray(good)
        assert longer[1] == 0x82
        longer[2:4] = (int.from_bytes(longer[2:4], 'big') + 1).to_bytes(2,
                                                                     'big')
        write(os.path.join(outdir, 'bad-long-length.der'), bytes(longer))
        cert = make_cert(tmp, key_a, rom_cfg(comps, 6), 512)
        write(os.path.join(outdir, 'bad-numcomp6.der'), cert)
        cfg = fit_cfg(512, payload).replace('swrv = INTEGER:3',
                                            'swrv = INTEGER:-3')
        write(os.path.join(outdir, 'bad-negative-swrv.der'),
              make_cert(tmp, key_a, cfg, 512))
        h = sha(512, payload)
        cfg = fit_cfg(512, payload).replace(h, h[:-2])
        write(os.path.join(outdir, 'bad-short-sha.der'),
              make_cert(tmp, key_a, cfg, 512))
        cfg = fit_cfg(512, payload).replace(SHA_OID[512],
                                            '1.3.14.3.2.26')  # SHA-1
        write(os.path.join(outdir, 'bad-sha1-oid.der'),
              make_cert(tmp, key_a, cfg, 512))


if __name__ == '__main__':
    main()
