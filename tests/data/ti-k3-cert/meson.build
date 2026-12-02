# SPDX-License-Identifier: GPL-2.0-or-later
#
# Test vectors of the TI K3 boot certificate tests (test-ti-k3-cert,
# j784s4-secure-boot-test, j784s4-efuse-test, j784s4-vmstate-test), made
# into this directory of the build tree with fresh test keys by the host
# openssl.  Without openssl nothing is made and those cases skip.

ti_k3_cert_openssl = find_program('openssl', required: false)
ti_k3_cert_vectors = []
if ti_k3_cert_openssl.found()
  ti_k3_cert_vectors += custom_target('ti-k3-cert-vectors',
    output: ['key-a.pub.pem', 'key-b.pub.pem', 'key-a.pkh.hex',
             'pkcs1-sha256.bin', 'pkcs1-sha384.bin', 'pkcs1-sha512.bin',
             'pss-sha512.bin', 'pss-sha384-salt0.bin', 'pss-sha256-b.bin',
             'tampered-payload.bin', 'tampered-tbs.bin', 'wrong-key.bin',
             'load0-ram.bin', 'load0-mmio.bin', 'load1.bin',
             'pss-salt-mismatch.bin', 'rom.bin', 'tiboot3.bin',
             'tiboot3-noinner.bin', 'legacy.bin',
             'bad-truncated.der', 'bad-long-length.der', 'bad-numcomp6.der',
             'bad-negative-swrv.der', 'bad-short-sha.der',
             'bad-sha1-oid.der'],
    input: files('mk-certs.py'),
    command: [python, '@INPUT@', '@OUTDIR@'],
    env: {'OPENSSL': ti_k3_cert_openssl.full_path()},
    build_by_default: true)
  ti_k3_cert_vectors += custom_target('ti-k3-secbcfg-vectors',
    output: ['secbcfg-smpkh.hex', 'secbcfg-bmpkh.hex', 'secbcfg-raw.bin',
             'secbcfg-hsse.bin', 'secbcfg-hsse-plain.bin',
             'secbcfg-hsse-bmpk.bin', 'keyrev-dual.bin'],
    input: files('mk-secbcfg.py'),
    command: [python, '@INPUT@', '@OUTDIR@'],
    env: {'OPENSSL': ti_k3_cert_openssl.full_path()},
    build_by_default: true)
endif
