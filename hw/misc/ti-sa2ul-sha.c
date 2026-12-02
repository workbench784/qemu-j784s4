/*
 * TI SA2UL model: SHA-1 and SHA-256 resumed from a given state
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Only for the HMAC continuation of hw/misc/ti-sa2ul.c: TI's Linux
 * sa2ul.c (sa_prepare_iopads()) stores in the security context the SHA
 * state after the first block of HMAC's inner and outer hash (key ^ ipad,
 * key ^ opad), not the key, so QEMU's crypto API (qcrypto_hmac_*(),
 * which takes the key, and qcrypto_hash_*(), which always starts from
 * the standard initial value) cannot finish the MAC. This file resumes a
 * hash from such a state: the compression functions of FIPS 180-4
 * (sections 6.1.2 and 6.2.2, constants 4.2.1 and 4.2.2), written from the
 * standard, no code copied. Plain (unkeyed) hashes in the model go
 * through qcrypto_hash_bytes().
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "hw/misc/ti-sa2ul.h"

/* FIPS 180-4 4.2.2: cube roots of the first 64 primes */
static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5,
    0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
    0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
    0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5,
    0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

/* FIPS 180-4 6.1.2: one 64-byte block into the five state words */
static void sha1_block(uint32_t *h, const uint8_t *blk)
{
    uint32_t w[80];
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];

    for (int t = 0; t < 16; t++) {
        w[t] = (uint32_t)ldl_be_p(blk + 4 * t);
    }
    for (int t = 16; t < 80; t++) {
        w[t] = rol32(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
    }
    for (int t = 0; t < 80; t++) {
        uint32_t f, k, tmp;

        if (t < 20) {
            f = (b & c) ^ (~b & d);
            k = 0x5a827999;
        } else if (t < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1;
        } else if (t < 60) {
            f = (b & c) ^ (b & d) ^ (c & d);
            k = 0x8f1bbcdc;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6;
        }
        tmp = rol32(a, 5) + f + e + k + w[t];
        e = d;
        d = c;
        c = rol32(b, 30);
        b = a;
        a = tmp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

/* FIPS 180-4 6.2.2: one 64-byte block into the eight state words */
static void sha256_block(uint32_t *h, const uint8_t *blk)
{
    uint32_t w[64];
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

    for (int t = 0; t < 16; t++) {
        w[t] = (uint32_t)ldl_be_p(blk + 4 * t);
    }
    for (int t = 16; t < 64; t++) {
        uint32_t s0 = ror32(w[t - 15], 7) ^ ror32(w[t - 15], 18) ^
                      (w[t - 15] >> 3);
        uint32_t s1 = ror32(w[t - 2], 17) ^ ror32(w[t - 2], 19) ^
                      (w[t - 2] >> 10);

        w[t] = s1 + w[t - 7] + s0 + w[t - 16];
    }
    for (int t = 0; t < 64; t++) {
        uint32_t S1 = ror32(e, 6) ^ ror32(e, 11) ^ ror32(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + sha256_k[t] + w[t];
        uint32_t S0 = ror32(a, 2) ^ ror32(a, 13) ^ ror32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

void ti_sa2ul_sha_resume(bool sha256, const uint32_t *state, uint64_t done,
                         const uint8_t *data, size_t len, uint8_t *digest)
{
    unsigned nwords = sha256 ? TI_SA2UL_SHA256_WORDS : TI_SA2UL_SHA1_WORDS;
    uint32_t h[TI_SA2UL_SHA256_WORDS];
    uint8_t blk[64];
    uint64_t bits = (done + len) * 8;
    size_t rest;

    memcpy(h, state, nwords * sizeof(uint32_t));
    while (len >= 64) {
        if (sha256) {
            sha256_block(h, data);
        } else {
            sha1_block(h, data);
        }
        data += 64;
        len -= 64;
    }
    /* 5.1.1: a 1 bit, zeros to 56 mod 64 bytes, the length in bits */
    rest = len;
    memset(blk, 0, sizeof(blk));
    memcpy(blk, data, rest);
    blk[rest] = 0x80;
    if (rest >= 56) {
        if (sha256) {
            sha256_block(h, blk);
        } else {
            sha1_block(h, blk);
        }
        memset(blk, 0, sizeof(blk));
    }
    stq_be_p(blk + 56, bits);
    if (sha256) {
        sha256_block(h, blk);
    } else {
        sha1_block(h, blk);
    }
    for (unsigned i = 0; i < nwords; i++) {
        stl_be_p(digest + 4 * i, h[i]);
    }
}
