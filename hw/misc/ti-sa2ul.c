/*
 * TI SA2UL / SA3UL security accelerator: the engine enable registers and,
 * on the main SA2UL, the crypto engines as TI's Linux drives them
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The J784S4 has two (docs/j784s4/blocks/dmsc-security/model.md): the main
 * SA2UL (SA2_UL0, MMRS 4 KiB at 0x04e00000 and MMRA 512 B at 0x04e01000,
 * TRM SPRUJ52E Table 2-1, PSC0 LPSC 32 LPSC_SAUL, Table 5-11;
 * crypto@4e00000 "ti,j721e-sa2ul" in TI's dtb) and the MCU SA3UL
 * (MCU_SA3_SS0 REGS at 0x40900000, MMRA at 0x40901000, Table 2-2, in
 * WKUP_PSC0's always-on LPSC 0, Table 5-13). Each also has an EIP-76 TRNG
 * (+0x10000, 128 B, hw/misc/ti-sa2ul-trng.c) and an EIP-29T2 PKA
 * (+0x20000, 64 KiB). TI's public documents give the regions, the
 * firewalls (appendix 005: 2578 and 1196), the Route ID of the
 * context-cache DMA port (300 for SA2_UL0 CTXCACH_EXT_DMA, appendix
 * 008-route-id.csv), the ECC aggregators' RAMs, the PSI-L threads (Table
 * 10-141: SA2_UL 0x4a40 in SA2_CPSW_PSILSS0) and the reset/clock/power
 * rows, but no register of the SA2UL itself: the register workbook has no
 * SA2UL or SA3UL sheet and the TRM no chapter. The boot chain's use is TRM
 * 4.2.2 (the SMS ROM sets the SA2UL up for SHA-512 image checks) and
 * 1.2.40 (TIFS's secure boot); in this model the ROM stand-in and the
 * DMSC do that work in C (hw/misc/ti-k3-cert.c, ti-dmsc-auth.c). Every
 * reading below that TI does not state is TI's software's (TI's Linux
 * drivers/crypto/sa2ul.c and sa2ul.h, OP-TEE's plat-k3 sa2ul.c) and carries a HW-VERIFY(sa2ul) line.
 *
 * Modelled, on both instances:
 *  - ENGINE_ENABLE_CONTROL (MMRA +0x0, 0x1000 from the base): the engine
 *    enables, read/write, bits as TI's Linux sa2ul.h names them (ENCSS 0,
 *    AUTHSS 1, TRNG 3, PKA 4, CTXCACH 7, CPPI_PORT_IN 9, CPPI_PORT_OUT
 *    11), other bits read 0. OP-TEE's plat-k3 sa2ul.c (secure world,
 *    part of the A72 boot chain) reads it on the MCU SA3UL and sets
 *    TRNG_EN before it starts the TRNG ("Enabling SA2UL TRNG engine");
 *    TI's Linux sa2ul.c reads STATUS and writes 0xa8b to the main one.
 *  - ENGINE_STATUS (MMRS +0x8): read-only, the enables written.
 *  - Every other offset of the two windows reads 0 and drops writes
 *    (logged unimplemented). Reset: 0.
 * The instance with a "udmap" link (the main SA2UL, on the main UDMAP)
 * also has the data path, as Linux's sa2ul.c uses it:
 *  - PSI-L (hw/dma/ti-k3-psil.h): destination threads tx-thread .. +
 *    tx-count - 1 (0xca40-0xca47) and source threads rx-thread .. +
 *    rx-count - 1 (0x4a40-0x4a4f), SA2_UL's whole block as TRM SPRUJ52E
 *    10.2.9.2.4 gives it (Table 10-141 base 0x4A40, Table 10-147 16
 *    source / 8 destination threads), so RM_PSIL_PAIR of any of them is
 *    ACKed; TI's Linux k3-psil-j784s4.c uses 0xca40-0xca41 and
 *    0x4a40-0x4a43, and a packet on any destination thread is a request
 *    the same way. A TX
 *    packet carries swinfo in EPIB words 1-3 (sc_id, flags, first engine,
 *    the security context's address, the egress length) and, in psdata
 *    words 1.., the command label: per engine a label (next engine, label
 *    length, data length and offset, the IV as option bytes). The model
 *    reads the security context (sc, 352 bytes: TI's SA_CTX_MAX_SZ; the
 *    authentication part after the encryption part, whose size the
 *    SCCTL fetch/evict byte gives) from memory for every packet (Linux
 *    sets EVICT on every packet and rewrites the sc in place on setkey;
 *    no context cache is modelled), runs the engines in the label chain's
 *    order over the data, and sends the result packet, of
 *    the TX packet's length, from source thread rx-thread when the data
 *    is shorter than 256 bytes, else rx-thread + 1 (as the driver posts
 *    its RX buffer, sa2ul.c:1060-1071), with the TX EPIB echoed and the
 *    result (next IV, digest) in psdata.
 *  - Back-pressure: while the RX side has no free descriptor
 *    (TI_K3_PSIL_NO_DESC) the TX packet is refused, so the UDMAP keeps it
 *    and offers it again after the space callback's kick; it is then
 *    worked again from its descriptor (the sc is re-read). No packet is
 *    held in the model, so there is no pending state to migrate. Packets
 *    also wait while CPPI_PORT_IN_EN or CPPI_PORT_OUT_EN is clear.
 *  - An RX teardown request is answered at once with a teardown packet;
 *    a TX teardown packet is taken.
 * Without the link (the MCU SA3UL: its PSI-L is the SMS's own DMA, which
 * no host programs) the registers only.
 *
 * Engines, as the driver configures them (its nine algorithms for
 * "ti,j721e-sa2ul"): EM1 does AES-128/192/256 in ECB and CBC, both
 * directions, recognised by matching the context's mode control
 * instructions against the driver's tables; AES decryption contexts hold
 * the key schedule's tail, run back to the key. AES is QEMU's own
 * (crypto/aes.h), as qcrypto_cipher_*() needs nettle, gcrypt or gnutls,
 * which the project's build lacks; 3DES (ECB, CBC) is the model's own DES
 * (FIPS 46-3, EDE with K1|K2|K3) for the same reason. AM1 does SHA-1,
 * SHA-256 and SHA-512 (qcrypto_hash_bytes()) and HMAC-SHA1/-SHA256 from
 * the stored inner/outer states (ti-sa2ul-sha.c), alone or chained with
 * EM1 for authenc(hmac(sha1|sha256),cbc(aes)) in the order the label
 * gives (encrypt then MAC, or MAC then decrypt). Results: CBC's next IV
 * and the digest or tag in the RX psdata.
 *
 * Not modelled: the PKA (EIP-29T2), the TRNG here (ti-sa2ul-trng), the
 * DKEK registers (TISCI SA2UL_SET/GET_DKEK live in the DMSC model), the
 * context cache and its TEAR/NOPD flags, the engines Linux does not use
 * (EM2, AM2, the PHP/IPsec processing, MD5, SHA-224/384, HMAC-SHA512,
 * GCM, CCM, ...), timing, interrupts (none in TI's dtb or appendix), ECC
 * (the aggregators are ti-k3-safety devices of the SoC), firewalls and
 * the privilege checks of SCCTL bytes 5/6.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "crypto/aes.h"
#include "crypto/hash.h"
#include "hw/core/qdev-properties.h"
#include "hw/dma/ti-k3-udmap.h"
#include "hw/misc/ti-k3-routeid.h"
#include "hw/misc/ti-sa2ul.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "trace.h"

/* Registers and ENABLE_CONTROL bits (Linux sa2ul.h:19-32): ti-sa2ul.h */
#define SA_EEC_PORTS                TI_SA2UL_EEC_PORTS

/* swinfo, TX EPIB words 1-3 (Linux sa2ul.c:56-61, 634-649) */
#define SW0_SC_ID(w)                ((w) & 0xffff)
#define SW0_FLAGS(w)                (((w) >> 16) & 0xf)
#define SW0_CMDL_INFO(w)            (((w) >> 20) & 0x1f)
#define SW0_CMDL_PRESENT            0x10
#define SW0_CMDL_OFFSET             0x0f
#define SW0_ENG_ID(w)               (((w) >> 25) & 0x1f)
#define SW2_EGRESS_LEN(w)           ((w) >> 24)

/* Engine ids, a label's next-engine select code (sa2ul.h:71-75) */
#define ENG_EM1                     2
#define ENG_AM1                     4
#define ENG_OUTPORT2                20

/* A command label's logical bytes (sa2ul.h:80-90) */
#define LABEL_NESC                  0
#define LABEL_LEN                   1
#define LABEL_DATA_LEN              2   /* big-endian 16 bits */
#define LABEL_DATA_OFF              4
#define LABEL_CTRL1                 5
#define LABEL_HDR                   8
#define LABEL_MAX_HOPS              4

/* The security context, logical offsets (sa2ul.c:662-727) */
#define SC_SIZE                     352     /* 64 + 128 + 160 */
#define SC_FE                       1       /* SCCTL fetch/evict byte */
#define SC_FE_ENC_SIZE(fe)          (((fe) >> 2) & 3)   /* 0/64/96/128 */
#define SC_ENC                      64      /* encryption sub-context */
#define SC_MCI_LEN                  27      /* at SC_ENC + 1 */
#define SC_ENC_KEY                  96      /* SC_ENC + 32 */
/* The authentication sub-context follows the encryption one: its offsets */
#define SC_AUTH_CTRL                1
#define SC_AUTH_IPAD                32      /* HMAC inner state */
#define SC_AUTH_OPAD                64      /* HMAC outer state */
#define SC_AUTH_LEN                 96      /* the part the model reads */
#define SC_MODE_CRYPTO              0       /* enc mode selector */
#define SC_MODE_HASH                0       /* auth mode selector */

/* Auth control byte (sa2ul.c:54, 62; sa2ul.h:158-163) */
#define AUTH_UPLOAD                 0x40    /* hash to the TLR */
#define AUTH_BASIC                  0x10    /* unkeyed hash */
#define AUTH_ALG_MASK               0x0f
#define AUTH_SHA1                   2
#define AUTH_SHA256                 4
#define AUTH_SHA512                 6

/* The RX psdata area the result goes to (psd_size 64, k3-psil-j784s4.c) */
#define TLR_MAX                     64
/* Data length from which the second RX thread is used */
#define RX_SPLIT_LEN                256
/* The RX info1 packet error the model sets on a request it cannot run */
#define SA2UL_PKT_ERR               1

typedef struct Sa2ulReq {
    uint32_t swinfo[3];
    uint8_t sc[SC_SIZE];
    uint8_t *data;
    uint32_t len;
    uint8_t tlr[TLR_MAX];
    uint32_t tlr_used;
} Sa2ulReq;

static void sa2ul_kick_tx(TISa2ulState *s)
{
    for (uint32_t i = 0; i < s->tx_count; i++) {
        ti_k3_udmap_psil_kick(s->udmap, s->tx_thread + i);
    }
}

static const char *ti_sa2ul_name(TISa2ulState *s)
{
    return object_get_canonical_path_component(OBJECT(s)) ?: TYPE_TI_SA2UL;
}

static uint64_t ti_sa2ul_read(void *opaque, hwaddr addr, unsigned size)
{
    TISa2ulState *s = opaque;
    uint32_t v = 0;

    switch (addr) {
    case TI_SA2UL_ENGINE_STATUS:
        /* HW-VERIFY(sa2ul): ENGINE_STATUS (SA2UL base + 0x0008: 0x04e00008 main, 0x40900008 MCU SA3UL) reads the ENGINE_ENABLE_CONTROL bits written (an enabled engine reports itself at once), and 0 after reset; TI: silent (no SA2UL register sheet in TRM SPRUJ52E or the register workbook; TI's Linux sa2ul.c 11.02.18 l.3558-3564 reads it and writes ENGINE_ENABLE_CONTROL only when a wanted bit is missing); check: on a J784S4 EVM under TI's SDK Linux, devmem2 0x4e00008 after boot (sa2ul probed): 0x00000a8b or a superset means the model is right */
        v = s->enable;
        break;
    case TI_SA2UL_ENGINE_ENABLE:
        /* HW-VERIFY(sa2ul): ENGINE_ENABLE_CONTROL (SA2UL base + 0x1000) is read/write in bits 0, 1, 3, 4, 7, 9 and 11 (ENCSS, AUTHSS, TRNG, PKA, CTXCACH, CPPI_PORT_IN, CPPI_PORT_OUT) with the other bits reading 0, and resets to 0 on both instances, also on the MCU SA3UL after the ROM and TIFS have used it for secure boot; TI: silent (TRM 4.2.2 says only that the SMS ROM configures the SA2UL for SHA-512; the bit names are TI's Linux sa2ul.h SA_EEC_*; OP-TEE's plat-k3 sa2ul.c prints "Enabling SA2UL TRNG engine" only when it finds TRNG_EN clear); check: on an EVM (GP, then HS-FS) read 0x40901000 with JTAG on an A72 in the secure world right after the R5 SPL hands over (before OP-TEE), and look for "Enabling SA2UL TRNG engine" in OP-TEE's boot log; then write 0xffffffff to 0x04e01000 (SA2UL0 powered) and read it back: 0x00000a9b means the model is right */
        v = s->enable;
        break;
    default:
        /* HW-VERIFY(sa2ul): every SA2UL register in base + 0x0000-0x11ff other than STATUS (0x0008) and ENGINE_ENABLE_CONTROL (0x1000) can read 0 and ignore writes for TI's software, and their reset values do not matter; TI: silent (no register sheet; Linux sa2ul.h:19-20 names only those two, OP-TEE's plat-k3 sa2ul.c only ENGINE_ENABLE_CONTROL); check: devmem2 dump of 0x4e00000-0x4e011fc after boot on the EVM, compared with the model's zeros */
        qemu_log_mask(LOG_UNIMP, "%s: read of 0x%04" HWADDR_PRIx
                      " not modelled\n", ti_sa2ul_name(s), addr);
        break;
    }
    trace_ti_sa2ul_read(ti_sa2ul_name(s), addr, v);
    return v;
}

static void ti_sa2ul_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    TISa2ulState *s = opaque;

    trace_ti_sa2ul_write(ti_sa2ul_name(s), addr, val);
    switch (addr) {
    case TI_SA2UL_ENGINE_ENABLE:
        if (val & ~TI_SA2UL_EEC_MASK) {
            qemu_log_mask(LOG_UNIMP, "%s: ENGINE_ENABLE_CONTROL bits "
                          "0x%08" PRIx64 " not modelled, ignored\n",
                          ti_sa2ul_name(s),
                          val & ~(uint64_t)TI_SA2UL_EEC_MASK);
        }
        s->enable = val & TI_SA2UL_EEC_MASK;
        /* HW-VERIFY(sa2ul): the CPPI input and output ports take and give packets only while ENGINE_ENABLE_CONTROL CPPI_PORT_IN_EN (bit 9) and CPPI_PORT_OUT_EN (bit 11) are set, a packet waiting (not dropped) until then, while the engines' own enables are checked per packet in sa2ul_run(); TI: silent (Linux sa2ul.c:2333-2339 sets 0xa8b once at probe); check: on the EVM write 0x4e01000 = 0x08b after boot, run a cbc(aes) request from a kernel module and see whether it completes once 0xa8b is written */
        if ((s->enable & SA_EEC_PORTS) == SA_EEC_PORTS && s->udmap) {
            sa2ul_kick_tx(s);
        }
        break;
    case TI_SA2UL_ENGINE_STATUS:
        qemu_log_mask(LOG_GUEST_ERROR, "%s: ENGINE_STATUS is read-only\n",
                      ti_sa2ul_name(s));
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "%s: write of 0x%04" HWADDR_PRIx
                      " = 0x%" PRIx64 " not modelled\n", ti_sa2ul_name(s),
                      addr, val);
        break;
    }
}

static const MemoryRegionOps ti_sa2ul_ops = {
    .read = ti_sa2ul_read,
    .write = ti_sa2ul_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/*
 * The security context: SC_SIZE bytes at swinfo's address, each 16-byte
 * group byte-reversed in memory (sa_swiz_128(), sa2ul.c:361-377, 719), turned
 * back into the driver's logical order.
 */
static bool sa2ul_fetch_sc(TISa2ulState *s, uint64_t addr, uint8_t *sc)
{
    uint8_t raw[SC_SIZE];
    MemTxAttrs attrs = { .memory = true };

    if (s->route_id) {
        /*
         * As the UDMAP and ring accelerator: route-id 0 means none. With
         * a Route ID the read is an ordinary bus transaction, not
         * memory-only: physmem refuses a memory-only access to anything
         * but RAM before dispatch, so the SoC's bus model (the CBASS
         * null-error catch-all, a firewall's I/O overlay over RAM) would
         * never see the read it has to log or check (as hcd-xhci's
         * xhci_dma_attrs()).
         */
        attrs = ti_k3_routeid_attrs(MEMTXATTRS_UNSPECIFIED, s->route_id);
    }

    /* HW-VERIFY(sa2ul): the engine fetches the security context through its context cache's DMA master (Route ID 300, SA2_UL0 CTXCACH_EXT_DMA) as a 352-byte read (64-byte SCCTL/PHP part, 128-byte encryption part, 160-byte authentication part: TI's Linux SA_CTX_MAX_SZ) at swinfo1/2's 48-bit address, each 16-byte group byte-reversed ("128-bit little endian") relative to the driver's logical layout; TI: the Route ID is appendix 008-route-id.csv (SA2_UL0 CTXCACH_EXT_DMA 300), the rest silent (Linux sa2ul.c:361-377, 719, 646-648); check: on the EVM drop sa_swiz_128() in sa2ul.c and the crypto self-tests fail; a firewall exception log on a context outside DDR names Route ID 300 */
    if (dma_memory_read(&address_space_memory, addr, raw, SC_SIZE, attrs) !=
        MEMTX_OK) {
        if (!s->sc_err_logged) {
            s->sc_err_logged = true;
            qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: security context at "
                          "0x%" PRIx64 " not readable (logged once)\n", addr);
        }
        return false;
    }
    for (int i = 0; i < SC_SIZE; i++) {
        sc[i] = raw[(i & ~15) + 15 - (i & 15)];
    }
    return true;
}

/*
 * EM1's mode: the 27-byte mode control instructions (MCI) at enc + 1 have
 * no published meaning, so the model knows exactly the 22 byte strings
 * of the driver's tables (sa2ul.c:240-359, the AES ones per key size);
 * bytes 10-26 are zero in all of them.
 */
enum { SA2UL_AES, SA2UL_3DES };

typedef struct Sa2ulMci {
    uint8_t b[10];
    uint8_t cipher;
    bool cbc;
    bool enc;
    uint8_t keylen;
    bool iv_out;        /* the next IV goes to the RX psdata */
    const char *name;
} Sa2ulMci;

#define MCI_AES_CBC_ENC(k5, iv, kl, n) \
    { { iv ? 0x61 : 0x21, 0x00, 0x00, 0x18, 0x88, k5, 0xaa, 0x4b, 0x7e, \
        0x00 }, SA2UL_AES, true, true, kl, iv, n }
#define MCI_AES_CBC_DEC(k3, iv, kl, n) \
    { { iv ? 0x71 : 0x31, 0x00, 0x00, k3, 0x8a, 0xca, 0x98, 0xf4, 0x40, \
        0xc0 }, SA2UL_AES, true, false, kl, iv, n }
#define MCI_AES_ECB(enc, k3, kl, n) \
    { { enc ? 0x21 : 0x31, 0x00, 0x00, k3, 0x8a, 0x04, 0xb7, 0x90, 0x00, \
        0x00 }, SA2UL_AES, false, enc, kl, false, n }

static const Sa2ulMci sa2ul_mci[] = {
    /* mci_cbc_enc_array (sa2ul.c:240): cbc(aes) encrypt */
    MCI_AES_CBC_ENC(0x0a, true, 16, "cbc(aes-128) encrypt"),
    MCI_AES_CBC_ENC(0x4a, true, 24, "cbc(aes-192) encrypt"),
    MCI_AES_CBC_ENC(0x8a, true, 32, "cbc(aes-256) encrypt"),
    /* mci_cbc_dec_array (sa2ul.c:256): cbc(aes) decrypt */
    MCI_AES_CBC_DEC(0x80, true, 16, "cbc(aes-128) decrypt"),
    MCI_AES_CBC_DEC(0x84, true, 24, "cbc(aes-192) decrypt"),
    MCI_AES_CBC_DEC(0x88, true, 32, "cbc(aes-256) decrypt"),
    /* mci_cbc_enc_no_iv_array (sa2ul.c:272): authenc encrypt */
    MCI_AES_CBC_ENC(0x0a, false, 16, "cbc(aes-128) encrypt, no IV out"),
    MCI_AES_CBC_ENC(0x4a, false, 24, "cbc(aes-192) encrypt, no IV out"),
    MCI_AES_CBC_ENC(0x8a, false, 32, "cbc(aes-256) encrypt, no IV out"),
    /* mci_cbc_dec_no_iv_array (sa2ul.c:288): authenc decrypt */
    MCI_AES_CBC_DEC(0x80, false, 16, "cbc(aes-128) decrypt, no IV out"),
    MCI_AES_CBC_DEC(0x84, false, 24, "cbc(aes-192) decrypt, no IV out"),
    MCI_AES_CBC_DEC(0x88, false, 32, "cbc(aes-256) decrypt, no IV out"),
    /* mci_ecb_enc_array (sa2ul.c:304), mci_ecb_dec_array (sa2ul.c:320) */
    MCI_AES_ECB(true, 0x80, 16, "ecb(aes-128) encrypt"),
    MCI_AES_ECB(true, 0x84, 24, "ecb(aes-192) encrypt"),
    MCI_AES_ECB(true, 0x88, 32, "ecb(aes-256) encrypt"),
    MCI_AES_ECB(false, 0x80, 16, "ecb(aes-128) decrypt"),
    MCI_AES_ECB(false, 0x84, 24, "ecb(aes-192) decrypt"),
    MCI_AES_ECB(false, 0x88, 32, "ecb(aes-256) decrypt"),
    /* mci_cbc_3des_enc/dec_array, mci_ecb_3des_enc/dec_array (337-355) */
    { { 0x60, 0x00, 0x00, 0x18, 0x88, 0x52, 0xaa, 0x4b, 0x7e, 0x00 },
      SA2UL_3DES, true, true, 24, true, "cbc(des3_ede) encrypt" },
    { { 0x70, 0x00, 0x00, 0x85, 0x0a, 0xca, 0x98, 0xf4, 0x40, 0xc0 },
      SA2UL_3DES, true, false, 24, true, "cbc(des3_ede) decrypt" },
    { { 0x20, 0x00, 0x00, 0x85, 0x0a, 0x04, 0xb7, 0x90, 0x00, 0x00 },
      SA2UL_3DES, false, true, 24, false, "ecb(des3_ede) encrypt" },
    { { 0x30, 0x00, 0x00, 0x85, 0x0a, 0x04, 0xb7, 0x90, 0x00, 0x00 },
      SA2UL_3DES, false, false, 24, false, "ecb(des3_ede) decrypt" },
};

static const Sa2ulMci *sa2ul_find_mci(const uint8_t *mci)
{
    for (int i = sizeof(sa2ul_mci[0].b); i < SC_MCI_LEN; i++) {
        if (mci[i]) {
            return NULL;
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(sa2ul_mci); i++) {
        if (!memcmp(sa2ul_mci[i].b, mci, sizeof(sa2ul_mci[i].b))) {
            return &sa2ul_mci[i];
        }
    }
    return NULL;
}

/*
 * An AES decryption context holds the last Nk words of the encryption
 * key schedule (sa_aes_inv_key(), sa2ul.c:411-446: words 40-43 for
 * AES-128, 48-53 for AES-192, the schedule's recurrence carried two words
 * past its end, 52-59 for AES-256), not the key: run the FIPS-197 5.2
 * recurrence w[i] = w[i - Nk] ^ f(w[i - 1]) backwards to words 0 .. Nk-1.
 */
static void sa2ul_aes_key_from_tail(const uint8_t *tail, unsigned keylen,
                                    uint8_t *key)
{
    static const uint8_t rcon[11] = {
        0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36,
    };
    unsigned nk = keylen / 4;
    unsigned total = nk == 4 ? 44 : nk == 6 ? 54 : 60;
    uint8_t w[60 * 4];      /* word i at w[4 * i] */

    memcpy(&w[4 * (total - nk)], tail, keylen);
    for (unsigned i = total - 1; i >= nk; i--) {
        uint8_t t[4];

        memcpy(t, &w[4 * (i - 1)], 4);
        if (i % nk == 0) {
            uint8_t t0 = t[0];

            t[0] = AES_sbox[t[1]] ^ rcon[i / nk];
            t[1] = AES_sbox[t[2]];
            t[2] = AES_sbox[t[3]];
            t[3] = AES_sbox[t0];
        } else if (nk > 6 && i % nk == 4) {
            for (int j = 0; j < 4; j++) {
                t[j] = AES_sbox[t[j]];
            }
        }
        for (int j = 0; j < 4; j++) {
            w[4 * (i - nk) + j] = w[4 * i + j] ^ t[j];
        }
    }
    memcpy(key, w, keylen);
}

/*
 * AES over @len bytes (a multiple of 16) in place, with QEMU's own AES
 * (crypto/aes.h, always built: QEMU's qcrypto_cipher_*() is a stub in a
 * build without nettle, gcrypt or gnutls). CBC chains from and leaves in
 * @iv the last ciphertext block.
 */
static void sa2ul_aes(const Sa2ulMci *m, const uint8_t *sckey, uint8_t *iv,
                      uint8_t *p, uint32_t len)
{
    AES_KEY ks;
    uint8_t key[32];

    if (m->enc) {
        AES_set_encrypt_key(sckey, m->keylen * 8, &ks);
        for (uint32_t i = 0; i < len; i += AES_BLOCK_SIZE) {
            if (m->cbc) {
                for (int j = 0; j < AES_BLOCK_SIZE; j++) {
                    p[i + j] ^= iv[j];
                }
            }
            AES_encrypt(p + i, p + i, &ks);
            if (m->cbc) {
                memcpy(iv, p + i, AES_BLOCK_SIZE);
            }
        }
        return;
    }
    /* HW-VERIFY(sa2ul): an AES decryption context (CBC, ECB and authenc decrypt) holds the last Nk words of the encryption key schedule at enc + 32 (words 40-43 for AES-128, 48-53 for AES-192 with words 52/53 the recurrence carried past the end, 52-59 for AES-256) instead of the key, and the engine starts its inverse cipher from them; TI: silent (Linux sa2ul.c:411-446, 466-468 says so only by building it); check: cbc(aes) and ecb(aes) decrypt self-tests for 128/192/256-bit keys on the EVM; the model's reading is right if they pass */
    sa2ul_aes_key_from_tail(sckey, m->keylen, key);
    AES_set_decrypt_key(key, m->keylen * 8, &ks);
    for (uint32_t i = 0; i < len; i += AES_BLOCK_SIZE) {
        uint8_t c[AES_BLOCK_SIZE];

        memcpy(c, p + i, AES_BLOCK_SIZE);
        AES_decrypt(p + i, p + i, &ks);
        if (m->cbc) {
            for (int j = 0; j < AES_BLOCK_SIZE; j++) {
                p[i + j] ^= iv[j];
            }
            memcpy(iv, c, AES_BLOCK_SIZE);
        }
    }
}

/*
 * 3DES (K1|K2|K3, 24 bytes, the raw key in both directions; EDE: encrypt
 * E_K3(D_K2(E_K1(x))), decrypt the reverse) with the model's own DES
 * (FIPS 46-3), as QEMU's qcrypto_cipher_*() has 3DES only in a build with
 * nettle, gcrypt or gnutls, which the project's build lacks. Tables as
 * FIPS 46-3 gives them: bit n counted from 1 at the most significant
 * bit of the input.
 */
static const uint8_t des_ip[64] = {
    58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4,
    62, 54, 46, 38, 30, 22, 14, 6, 64, 56, 48, 40, 32, 24, 16, 8,
    57, 49, 41, 33, 25, 17, 9, 1, 59, 51, 43, 35, 27, 19, 11, 3,
    61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7,
};
static const uint8_t des_fp[64] = {
    40, 8, 48, 16, 56, 24, 64, 32, 39, 7, 47, 15, 55, 23, 63, 31,
    38, 6, 46, 14, 54, 22, 62, 30, 37, 5, 45, 13, 53, 21, 61, 29,
    36, 4, 44, 12, 52, 20, 60, 28, 35, 3, 43, 11, 51, 19, 59, 27,
    34, 2, 42, 10, 50, 18, 58, 26, 33, 1, 41, 9, 49, 17, 57, 25,
};
static const uint8_t des_e[48] = {
    32, 1, 2, 3, 4, 5, 4, 5, 6, 7, 8, 9,
    8, 9, 10, 11, 12, 13, 12, 13, 14, 15, 16, 17,
    16, 17, 18, 19, 20, 21, 20, 21, 22, 23, 24, 25,
    24, 25, 26, 27, 28, 29, 28, 29, 30, 31, 32, 1,
};
static const uint8_t des_p[32] = {
    16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10,
    2, 8, 24, 14, 32, 27, 3, 9, 19, 13, 30, 6, 22, 11, 4, 25,
};
static const uint8_t des_pc1[56] = {
    57, 49, 41, 33, 25, 17, 9, 1, 58, 50, 42, 34, 26, 18,
    10, 2, 59, 51, 43, 35, 27, 19, 11, 3, 60, 52, 44, 36,
    63, 55, 47, 39, 31, 23, 15, 7, 62, 54, 46, 38, 30, 22,
    14, 6, 61, 53, 45, 37, 29, 21, 13, 5, 28, 20, 12, 4,
};
static const uint8_t des_pc2[48] = {
    14, 17, 11, 24, 1, 5, 3, 28, 15, 6, 21, 10,
    23, 19, 12, 4, 26, 8, 16, 7, 27, 20, 13, 2,
    41, 52, 31, 37, 47, 55, 30, 40, 51, 45, 33, 48,
    44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32,
};
static const uint8_t des_shifts[16] = {
    1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1,
};
static const uint8_t des_s[8][64] = {
    { 14, 4, 13, 1, 2, 15, 11, 8, 3, 10, 6, 12, 5, 9, 0, 7,
      0, 15, 7, 4, 14, 2, 13, 1, 10, 6, 12, 11, 9, 5, 3, 8,
      4, 1, 14, 8, 13, 6, 2, 11, 15, 12, 9, 7, 3, 10, 5, 0,
      15, 12, 8, 2, 4, 9, 1, 7, 5, 11, 3, 14, 10, 0, 6, 13 },
    { 15, 1, 8, 14, 6, 11, 3, 4, 9, 7, 2, 13, 12, 0, 5, 10,
      3, 13, 4, 7, 15, 2, 8, 14, 12, 0, 1, 10, 6, 9, 11, 5,
      0, 14, 7, 11, 10, 4, 13, 1, 5, 8, 12, 6, 9, 3, 2, 15,
      13, 8, 10, 1, 3, 15, 4, 2, 11, 6, 7, 12, 0, 5, 14, 9 },
    { 10, 0, 9, 14, 6, 3, 15, 5, 1, 13, 12, 7, 11, 4, 2, 8,
      13, 7, 0, 9, 3, 4, 6, 10, 2, 8, 5, 14, 12, 11, 15, 1,
      13, 6, 4, 9, 8, 15, 3, 0, 11, 1, 2, 12, 5, 10, 14, 7,
      1, 10, 13, 0, 6, 9, 8, 7, 4, 15, 14, 3, 11, 5, 2, 12 },
    { 7, 13, 14, 3, 0, 6, 9, 10, 1, 2, 8, 5, 11, 12, 4, 15,
      13, 8, 11, 5, 6, 15, 0, 3, 4, 7, 2, 12, 1, 10, 14, 9,
      10, 6, 9, 0, 12, 11, 7, 13, 15, 1, 3, 14, 5, 2, 8, 4,
      3, 15, 0, 6, 10, 1, 13, 8, 9, 4, 5, 11, 12, 7, 2, 14 },
    { 2, 12, 4, 1, 7, 10, 11, 6, 8, 5, 3, 15, 13, 0, 14, 9,
      14, 11, 2, 12, 4, 7, 13, 1, 5, 0, 15, 10, 3, 9, 8, 6,
      4, 2, 1, 11, 10, 13, 7, 8, 15, 9, 12, 5, 6, 3, 0, 14,
      11, 8, 12, 7, 1, 14, 2, 13, 6, 15, 0, 9, 10, 4, 5, 3 },
    { 12, 1, 10, 15, 9, 2, 6, 8, 0, 13, 3, 4, 14, 7, 5, 11,
      10, 15, 4, 2, 7, 12, 9, 5, 6, 1, 13, 14, 0, 11, 3, 8,
      9, 14, 15, 5, 2, 8, 12, 3, 7, 0, 4, 10, 1, 13, 11, 6,
      4, 3, 2, 12, 9, 5, 15, 10, 11, 14, 1, 7, 6, 0, 8, 13 },
    { 4, 11, 2, 14, 15, 0, 8, 13, 3, 12, 9, 7, 5, 10, 6, 1,
      13, 0, 11, 7, 4, 9, 1, 10, 14, 3, 5, 12, 2, 15, 8, 6,
      1, 4, 11, 13, 12, 3, 7, 14, 10, 15, 6, 8, 0, 5, 9, 2,
      6, 11, 13, 8, 1, 4, 10, 7, 9, 5, 0, 15, 14, 2, 3, 12 },
    { 13, 2, 8, 4, 6, 15, 11, 1, 10, 9, 3, 14, 5, 0, 12, 7,
      1, 15, 13, 8, 10, 3, 7, 4, 12, 5, 6, 11, 0, 14, 9, 2,
      7, 11, 4, 1, 9, 12, 14, 2, 0, 6, 10, 13, 15, 3, 5, 8,
      2, 1, 14, 7, 4, 10, 8, 13, 15, 12, 9, 0, 3, 5, 6, 11 },
};

/* The @n bits tab[0..n-1] of the @width-bit @in, tab[0]'s the top one */
static uint64_t des_permute(uint64_t in, const uint8_t *tab, int n,
                            int width)
{
    uint64_t out = 0;

    for (int i = 0; i < n; i++) {
        out = (out << 1) | ((in >> (width - tab[i])) & 1);
    }
    return out;
}

static void des_key_schedule(const uint8_t *key, uint64_t sk[16])
{
    uint64_t cd = des_permute(ldq_be_p(key), des_pc1, 56, 64);
    uint32_t c = cd >> 28, d = cd & 0xfffffff;

    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < des_shifts[i]; j++) {
            c = ((c << 1) | (c >> 27)) & 0xfffffff;
            d = ((d << 1) | (d >> 27)) & 0xfffffff;
        }
        sk[i] = des_permute(((uint64_t)c << 28) | d, des_pc2, 48, 56);
    }
}

static uint32_t des_f(uint32_t r, uint64_t k)
{
    uint64_t x = des_permute(r, des_e, 48, 32) ^ k;
    uint32_t out = 0;

    for (int i = 0; i < 8; i++) {
        unsigned b = (x >> (42 - 6 * i)) & 0x3f;

        out = (out << 4) |
              des_s[i][(((b >> 4) & 2) | (b & 1)) * 16 + ((b >> 1) & 0xf)];
    }
    return des_permute(out, des_p, 32, 32);
}

static uint64_t des_block(uint64_t in, const uint64_t sk[16], bool dec)
{
    uint64_t x = des_permute(in, des_ip, 64, 64);
    uint32_t l = x >> 32, r = x;

    for (int i = 0; i < 16; i++) {
        uint32_t t = r;

        r = l ^ des_f(r, sk[dec ? 15 - i : i]);
        l = t;
    }
    return des_permute(((uint64_t)r << 32) | l, des_fp, 64, 64);
}

static uint64_t des3_block(uint64_t x, uint64_t sk[3][16], bool enc)
{
    if (enc) {
        return des_block(des_block(des_block(x, sk[0], false), sk[1], true),
                         sk[2], false);
    }
    return des_block(des_block(des_block(x, sk[2], true), sk[1], false),
                     sk[0], true);
}

static void sa2ul_3des(const Sa2ulMci *m, const uint8_t *key, uint8_t *iv,
                       uint8_t *p, uint32_t len)
{
    uint64_t sk[3][16];
    uint64_t chain = ldq_be_p(iv);

    for (int i = 0; i < 3; i++) {
        des_key_schedule(key + 8 * i, sk[i]);
    }
    for (uint32_t off = 0; off < len; off += 8) {
        uint64_t in = ldq_be_p(p + off), out;

        if (m->enc) {
            out = des3_block(m->cbc ? in ^ chain : in, sk, true);
            chain = out;
        } else {
            out = des3_block(in, sk, false);
            if (m->cbc) {
                out ^= chain;
            }
            chain = in;
        }
        stq_be_p(p + off, out);
    }
    if (m->cbc) {
        stq_be_p(iv, chain);    /* the next IV: the last ciphertext block */
    }
}

/* The encryption engine EM1 over data [@off, @off + @dlen). */
static bool sa2ul_em1(TISa2ulState *s, Sa2ulReq *req, const uint8_t *lab,
                      uint32_t off, uint32_t dlen)
{
    const uint8_t *esc = &req->sc[SC_ENC];
    uint8_t *p = req->data + off;
    const Sa2ulMci *m;
    uint8_t iv[AES_BLOCK_SIZE] = { 0 };
    unsigned bs, ivlen;

    if (esc[0] != SC_MODE_CRYPTO) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul: encryption mode selector 0x%02x "
                      "not modelled (only 0, crypto processing)\n", esc[0]);
        return false;
    }
    /* HW-VERIFY(sa2ul): the 27 MCI bytes at enc + 1 select cipher, mode, direction, key size and the IV upload, and the 22 byte strings of Linux's tables are all a model needs (any other MCI fails the request); TI: silent (Linux sa2ul.c:240-359, 455-463; no TI text defines the MCI); check: none short of TI's documentation; the EVM's crypto self-tests cover all 22 strings */
    m = sa2ul_find_mci(&esc[1]);
    if (!m) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul: mode control instructions "
                      "%02x %02x %02x %02x %02x %02x %02x %02x %02x %02x ... "
                      "are none of Linux's, not modelled\n", esc[1], esc[2],
                      esc[3], esc[4], esc[5], esc[6], esc[7], esc[8], esc[9],
                      esc[10]);
        return false;
    }
    bs = m->cipher == SA2UL_AES ? AES_BLOCK_SIZE : 8;
    if (dlen % bs) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: %s of %u bytes, not a "
                      "multiple of %u\n", m->name, dlen, bs);
        return false;
    }
    if (m->cbc) {
        /* HW-VERIFY(sa2ul): a label's option ctrl1 0x60 | (IV length / 8) means "load the label's option bytes, the IV, into the encryption context at offset 96 (AUX2)", the IV bytes in natural order; TI: silent (Linux sa2ul.c:556-557, 599-606, sa2ul.h:64-68); check: cbc(aes) self-tests with their IVs pass on the EVM, and vary ctrl1 to see whether results change */
        ivlen = (lab[LABEL_CTRL1] & 7) * 8;
        if ((lab[LABEL_CTRL1] & 0xf8) != 0x60 || ivlen != bs ||
            lab[LABEL_LEN] < LABEL_HDR + ivlen) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: %s: label option ctrl1 "
                          "0x%02x, length %u: no %u-byte IV\n", m->name,
                          lab[LABEL_CTRL1], lab[LABEL_LEN], bs);
            return false;
        }
        memcpy(iv, lab + LABEL_HDR, bs);
    }
    trace_ti_sa2ul_engine("EM1", m->name, off, dlen);
    if (m->cipher == SA2UL_AES) {
        sa2ul_aes(m, &esc[SC_ENC_KEY - SC_ENC], iv, p, dlen);
    } else {
        sa2ul_3des(m, &esc[SC_ENC_KEY - SC_ENC], iv, p, dlen);
    }
    if (m->iv_out) {
        /* HW-VERIFY(sa2ul): with the IV upload the engine returns the next IV, the last ciphertext block in both directions, in the RX psdata: AES in words 0-3, 3DES in words 2-3 although the egress length is 8; TI: silent (Linux sa2ul.c:907-908, 939-940, 997-1003); check: dump RX psdata words 0-3 for cbc(aes) and cbc(des3_ede) on the EVM; testmgr's iv_out vectors pass if this is right */
        memcpy(&req->tlr[AES_BLOCK_SIZE - bs], iv, bs);
        req->tlr_used = MAX(req->tlr_used, (uint32_t)AES_BLOCK_SIZE);
    }
    return true;
}

/* The authentication engine AM1 over data [@off, @off + @dlen). */
static bool sa2ul_am1(TISa2ulState *s, Sa2ulReq *req, uint32_t off,
                      uint32_t dlen)
{
    static const uint16_t enc_size[4] = { 0, 64, 96, 128 };
    /* HW-VERIFY(sa2ul): the authentication sub-context starts right after the encryption one, whose size is the SCCTL fetch/evict byte's (context byte 1) "fetch encryption bytes" field [3:2] (0, 64, 96, 128 bytes): auth at 64 + that size, so 128 for mainline Linux's 0x65 and 192 for TI's Linux 11.02 0x4D (sha*, hmac) and 0x6D (authenc); TI: silent (TI Linux sa2ul.h:99-128 gives the encoding, sa2ul.c:1060-1076 puts auth at 64 + the 128-byte encryption part even for sha256 alone); check: sha256 and authenc(hmac(sha256),cbc(aes)) self-tests with TI's 11.02 kernel on the EVM pass, and with the auth part moved to 128 under 0x4D they fail */
    uint32_t aoff = SC_ENC + enc_size[SC_FE_ENC_SIZE(req->sc[SC_FE])];
    const uint8_t *asc = &req->sc[aoff];
    const uint8_t *p = req->data + off;
    uint8_t ctrl = asc[SC_AUTH_CTRL];
    uint8_t digest[64];
    QCryptoHashAlgo alg;
    const char *name;
    size_t dsize;

    QEMU_BUILD_BUG_ON(SC_ENC + 128 + SC_AUTH_LEN > SC_SIZE);

    if (asc[0] != SC_MODE_HASH) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul: authentication mode selector "
                      "0x%02x not modelled (only 0, hash processing)\n",
                      asc[0]);
        return false;
    }
    /* HW-VERIFY(sa2ul): the auth control byte at auth + 1 is bit 6 "upload the hash to the TLR (RX psdata)", bit 4 basic (unkeyed) hash, bits 3:0 the algorithm (2 SHA-1, 4 SHA-256, 6 SHA-512; 1 MD5, 3 SHA-224, 5 SHA-384 not modelled); TI: silent (Linux sa2ul.c:54, 62, 486-496, sa2ul.h:158-163); check: sha1/sha256/sha512 and authenc self-tests on the EVM */
    if (ctrl & ~(AUTH_UPLOAD | AUTH_BASIC | AUTH_ALG_MASK)) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul: auth control 0x%02x: bits "
                      "0x%02x not modelled\n", ctrl,
                      ctrl & ~(AUTH_UPLOAD | AUTH_BASIC | AUTH_ALG_MASK));
        return false;
    }
    switch (ctrl & AUTH_ALG_MASK) {
    case AUTH_SHA1:
        alg = QCRYPTO_HASH_ALGO_SHA1;
        dsize = 20;
        name = ctrl & AUTH_BASIC ? "sha1" : "hmac(sha1)";
        break;
    case AUTH_SHA256:
        alg = QCRYPTO_HASH_ALGO_SHA256;
        dsize = 32;
        name = ctrl & AUTH_BASIC ? "sha256" : "hmac(sha256)";
        break;
    case AUTH_SHA512:
        alg = QCRYPTO_HASH_ALGO_SHA512;
        dsize = 64;
        name = "sha512";
        if (!(ctrl & AUTH_BASIC)) {
            qemu_log_mask(LOG_UNIMP, "ti-sa2ul: hmac(sha512) not modelled "
                          "(Linux's driver has none)\n");
            return false;
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul: auth algorithm %u not "
                      "modelled\n", ctrl & AUTH_ALG_MASK);
        return false;
    }
    trace_ti_sa2ul_engine("AM1", name, off, dlen);

    if (ctrl & AUTH_BASIC) {
        g_autofree uint8_t *res = NULL;
        size_t rlen = 0;
        Error *err = NULL;

        if (qcrypto_hash_bytes(alg, p, dlen, &res, &rlen, &err) < 0 ||
            rlen != dsize) {
            qemu_log_mask(LOG_UNIMP, "ti-sa2ul: %s: %s\n", name,
                          err ? error_get_pretty(err) : "bad digest size");
            error_free(err);
            return false;
        }
        memcpy(digest, res, dsize);
    } else {
        bool sha256 = alg == QCRYPTO_HASH_ALGO_SHA256;
        unsigned nw = dsize / 4;
        uint32_t ist[TI_SA2UL_SHA256_WORDS], ost[TI_SA2UL_SHA256_WORDS];
        uint8_t inner[32];

        /* HW-VERIFY(sa2ul): a keyed (HMAC) auth context holds at auth + 32 and auth + 64 the SHA states after HMAC's first inner (key ^ ipad) and outer (key ^ opad) block, as big-endian state words, and the engine resumes both hashes from them with 64 bytes counted; TI: silent (Linux sa2ul.c:379-409, 481-492); check: authenc(hmac(sha1|sha256),cbc(aes)) self-tests with short and long HMAC keys on the EVM */
        for (unsigned i = 0; i < nw; i++) {
            ist[i] = ldl_be_p(&asc[SC_AUTH_IPAD + 4 * i]);
            ost[i] = ldl_be_p(&asc[SC_AUTH_OPAD + 4 * i]);
        }
        ti_sa2ul_sha_resume(sha256, ist, 64, p, dlen, inner);
        ti_sa2ul_sha_resume(sha256, ost, 64, inner, dsize, digest);
    }
    if (ctrl & AUTH_UPLOAD) {
        /* HW-VERIFY(sa2ul): the digest goes to the RX psdata from word 0, the rest of the egress length zero (SHA-1's 24 bytes: word 5 is 0), and on authenc decrypt the engine only computes the tag, the driver compares it; TI: silent (Linux sa2ul.c:686, 1316-1319, 1617-1628); check: dump RX psdata for sha1 on the EVM (word 5); corrupt an authenc tag and see no RX error while the driver reports -EBADMSG */
        memcpy(req->tlr, digest, dsize);
        req->tlr_used = MAX(req->tlr_used, (uint32_t)dsize);
    }
    return true;
}

/*
 * Run one request: the command label chain from swinfo0's first engine.
 * False (logged) if it cannot be run; req->data is then partly worked.
 */
static bool sa2ul_run(TISa2ulState *s, const TIK3PsilPacket *pkt,
                      Sa2ulReq *req)
{
    uint8_t cmdl[TI_K3_PSIL_PSDATA_MAX_WORDS * 4];
    uint32_t cmdl_len, pos = 0, sw0, info;
    unsigned eng, hops = 0;
    uint64_t sc_addr;

    if (!pkt->epib_present) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: TX packet without EPIB "
                      "(no swinfo), not worked\n");
        return false;
    }
    /* HW-VERIFY(sa2ul): swinfo is EPIB words 1-3: word 1 [15:0] sc_id, [19:16] flags, [24:20] command label info (bit 4 present, bits 3:0 offset), [29:25] first engine, [30] destination info present; word 2 the context address [31:0]; word 3 [15:0] address [47:32], [31:24] egress length; EPIB word 0 (timestamp, 0 from Linux) is ignored; TI: silent (Linux sa2ul.c:56-61, 634-649, 859-860, 1017-1018); check: crypto self-tests on the EVM, and vary each field in sa_set_swinfo() to see which ones the engine reads */
    req->swinfo[0] = sw0 = pkt->epib[1];
    req->swinfo[1] = pkt->epib[2];
    req->swinfo[2] = pkt->epib[3];
    sc_addr = req->swinfo[1] | ((uint64_t)(req->swinfo[2] & 0xffff) << 32);
    /* HW-VERIFY(sa2ul): a packet taken in while an engine it needs is disabled in ENGINE_ENABLE_CONTROL (CTXCACH_EN bit 7 for the security context fetch every packet makes, ENCSS_EN bit 0 for an EM1 hop, AUTHSS_EN bit 1 for an AM1 hop) is not worked and comes back, data unchanged, with packet error 1 like any request the engine cannot run, the CPPI ports being enabled; PKA_EN and TRNG_EN gate no packet engine; TI: silent (no SA2UL register sheet; Linux sa2ul.c:2333-2339 enables 0xa8b once at probe and never clears a bit); check: on the EVM write 0x4e01000 = 0xa8a (ENCSS off), run a cbc(aes) request from a kernel module and dump the RX descriptor's info1 [31:28] and data; repeat with 0xa89 (AUTHSS off) for sha256 and 0xa0b (CTXCACH off) */
    if (!(s->enable & TI_SA2UL_EEC_CTXCACH_EN)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: packet while CTXCACH_EN "
                      "is clear, not worked\n");
        return false;
    }
    if (!sa2ul_fetch_sc(s, sc_addr, req->sc)) {
        return false;
    }

    info = SW0_CMDL_INFO(sw0);
    if (!(info & SW0_CMDL_PRESENT) || (info & SW0_CMDL_OFFSET)) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul: swinfo0 0x%08x: a packet "
                      "without a command label, or one at an offset, is not "
                      "modelled\n", sw0);
        return false;
    }
    /* HW-VERIFY(sa2ul): TX psdata word 0 (0xffff0000 from Linux) is not part of the command label, which starts at psdata byte 4 with swinfo0's label offset 0, and each 32-bit psdata word holds 4 label bytes big-endian (first byte in bits 31:24); TI: silent (Linux sa2ul.c:1020, 578-579, 721); check: change the word in sa_prepare_tx_desc() or drop the swab32 in sa_format_cmdl_gen() and the crypto self-tests on the EVM fail */
    if (pkt->psdata_words < 2) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: TX packet with %u psdata "
                      "words, no command label\n", pkt->psdata_words);
        return false;
    }
    cmdl_len = (pkt->psdata_words - 1) * 4;
    for (uint32_t i = 1; i < pkt->psdata_words; i++) {
        stl_be_p(&cmdl[4 * (i - 1)], pkt->psdata[i]);
    }

    /* HW-VERIFY(sa2ul): the engine follows the command label chain: each label's next-engine code (EM1 2, AM1 4, OUTPORT2 20 = egress, the end) picks the next engine, its length byte the next label, and each engine works data bytes [offset, offset + length) counted from the packet's start in the previous engine's output, the other bytes passing through unchanged; TI: silent (Linux sa2ul.h:71-90, sa2ul.c:511-630, 1810-1839); check: authenc(hmac(sha256),cbc(aes)) self-tests with assoclen 8-24 on the EVM, comparing the associated data in dst */
    eng = SW0_ENG_ID(sw0);
    while (eng != ENG_OUTPORT2) {
        const uint8_t *lab = &cmdl[pos];
        uint32_t lablen, dlen, off;

        if (hops++ == LABEL_MAX_HOPS || pos + LABEL_HDR > cmdl_len) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: command label ends "
                          "before the egress (byte %u of %u, engine %u)\n",
                          pos, cmdl_len, eng);
            return false;
        }
        lablen = lab[LABEL_LEN];
        dlen = lduw_be_p(&lab[LABEL_DATA_LEN]);
        off = lab[LABEL_DATA_OFF];
        if (lablen < LABEL_HDR || pos + lablen > cmdl_len) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: command label of %u "
                          "bytes at byte %u does not fit %u bytes\n",
                          lablen, pos, cmdl_len);
            return false;
        }
        if (off + dlen > req->len) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: engine %u data %u+%u "
                          "beyond the packet's %u bytes\n", eng, off, dlen,
                          req->len);
            return false;
        }
        if ((eng == ENG_EM1 && !(s->enable & TI_SA2UL_EEC_ENCSS_EN)) ||
            (eng == ENG_AM1 && !(s->enable & TI_SA2UL_EEC_AUTHSS_EN))) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: engine %u disabled in "
                          "ENGINE_ENABLE_CONTROL (0x%x), packet not worked\n",
                          eng, s->enable);
            return false;
        }
        switch (eng) {
        case ENG_EM1:
            if (!sa2ul_em1(s, req, lab, off, dlen)) {
                return false;
            }
            break;
        case ENG_AM1:
            if (!sa2ul_am1(s, req, off, dlen)) {
                return false;
            }
            break;
        default:
            qemu_log_mask(LOG_UNIMP, "ti-sa2ul: engine %u not modelled\n",
                          eng);
            return false;
        }
        pos += lablen;
        eng = lab[LABEL_NESC];
    }
    return true;
}

static bool sa2ul_psil_receive(void *opaque, uint32_t thread,
                               const TIK3PsilPacket *pkt)
{
    TISa2ulState *s = opaque;
    g_autofree uint8_t *work = NULL;
    Sa2ulReq *req;
    TIK3PsilPacket rx = { 0 };
    TIK3PsilStatus st;
    uint32_t rx_thread, egress;
    bool ok;

    if (pkt->teardown) {
        trace_ti_sa2ul_psil("tx teardown", thread, 0);
        return true;
    }
    if (pkt->tr_mode) {
        /* Linux pairs packet tchans only; split-TR data is no request */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: TR-mode data on thread "
                      "0x%04x dropped (a request is a host packet)\n",
                      thread);
        return true;
    }
    if ((s->enable & SA_EEC_PORTS) != SA_EEC_PORTS) {
        trace_ti_sa2ul_psil("tx waits for the CPPI ports", thread, s->enable);
        return false;   /* kicked when ENGINE_ENABLE_CONTROL enables them */
    }

    req = g_new0(Sa2ulReq, 1);
    work = g_malloc(MAX(pkt->len, 1));
    memcpy(work, pkt->data, pkt->len);
    req->data = work;
    req->len = pkt->len;
    ok = sa2ul_run(s, pkt, req);

    /* HW-VERIFY(sa2ul): the result packet goes out on source thread 0x4a40 when the data is shorter than 256 bytes and 0x4a41 from 256 bytes on (240-255 never reach the engine from Linux), with the input's data length, the TX EPIB echoed (so RX psdata lands at descriptor offset 0x40) and the result in psdata from word 0 (each word the big-endian packing of 4 result bytes, as many words as the egress length or the area written), and a request the engine cannot run still comes back, data unchanged, with packet error 1 in RX info1 [31:28]; TI: silent (Linux sa2ul.c:1060-1071, 1151-1156, 998-1003, 1315-1319, 1616-1618, sa2ul.h:168-173); check: on the EVM run tcrypt with sizes 200-300 and the software fallback disabled and watch which rchan completes; hex-dump the RX descriptor 0x00-0x7f in sa_*_dma_in_callback() for sha1/sha256/sha512 and cbc(aes); write a zero MCI into a context and dump the RX descriptor */
    rx_thread = s->rx_thread + (pkt->len >= RX_SPLIT_LEN && s->rx_count > 1);
    rx.data = ok ? work : pkt->data;
    rx.len = pkt->len;
    rx.epib_present = true;
    memcpy(rx.epib, pkt->epib, sizeof(rx.epib));
    rx.flow_id = TI_K3_PSIL_FLOW_NONE;
    if (ok) {
        egress = SW2_EGRESS_LEN(req->swinfo[2]);
        rx.psdata_words = DIV_ROUND_UP(MIN(MAX(egress, req->tlr_used),
                                           TLR_MAX), 4);
        for (uint32_t i = 0; i < rx.psdata_words; i++) {
            rx.psdata[i] = ldl_be_p(&req->tlr[4 * i]);
        }
    } else {
        rx.err = SA2UL_PKT_ERR;
    }
    st = ti_k3_udmap_psil_send(s->udmap, rx_thread, &rx);
    trace_ti_sa2ul_packet(thread, SW0_SC_ID(req->swinfo[0]), pkt->len,
                          rx_thread, ok, st);
    g_free(req);
    if (st == TI_K3_PSIL_NO_DESC) {
        return false;   /* the UDMAP keeps it; worked again after space */
    }
    if (st != TI_K3_PSIL_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sa2ul: result on thread 0x%04x "
                      "dropped (%s)\n", rx_thread,
                      st == TI_K3_PSIL_NOT_PAIRED ? "thread not paired or "
                      "its rchan not enabled" : "refused by the UDMAP");
    }
    return true;
}

static void sa2ul_psil_teardown(void *opaque, uint32_t thread)
{
    TISa2ulState *s = opaque;
    TIK3PsilPacket td = { .teardown = true,
                          .flow_id = TI_K3_PSIL_FLOW_NONE };

    /* nothing is in flight: a request is worked whole inside receive */
    trace_ti_sa2ul_psil("rx teardown", thread, 0);
    ti_k3_udmap_psil_send(s->udmap, thread, &td);
}

static void sa2ul_psil_space(void *opaque, uint32_t thread)
{
    TISa2ulState *s = opaque;

    trace_ti_sa2ul_psil("space", thread, 0);
    sa2ul_kick_tx(s);
}

static void sa2ul_psil_pair(void *opaque, uint32_t thread, bool paired,
                            uint32_t peer)
{
    trace_ti_sa2ul_psil(paired ? "paired" : "unpaired", thread, peer);
}

/* HW-VERIFY(sa2ul): SA2_UL's PSI-L threads are source 0x4A40-0x4A4F and destination 0xCA40-0xCA47 (all pairable, each destination thread taking requests alike); TI: TRM SPRUJ52E Table 10-141 gives SA2_UL's base 0x4A40 and CPSW9G 0x4A00, but Table 10-147 lists SA2_UL_STRM with 16 / 8 threads at 18944-18959 (0x4A00-0x4A0F, CPSW9G's base) and CPSW2G_STRM 8 / 8 at 19008-19015 (0x4A40-0x4A47), and its destination map "32K + 18944 through 18959" is 16 threads against a count of 8: the model takes Table 10-141's base with Table 10-147's SA2_UL counts, as TI's Linux k3-psil-j784s4.c places SA2UL at 0x4a40 and CPSW9G at 0x4a00; check: on the EVM (U-Boot or Linux with TISCI access) send RM_PSIL_PAIR of an unused tchan with 0xCA47 and of 0x4A4F with an unused rchan (ACK expected), and of 0xCA48 and 0x4A50 (NAK expected); repeat with 0x4A08 to see whether TIFS treats it as CPSW9G's */
static const TIK3PsilEndpointOps sa2ul_psil_ops = {
    .receive = sa2ul_psil_receive,
    .teardown = sa2ul_psil_teardown,
    .space = sa2ul_psil_space,
    .pair = sa2ul_psil_pair,
};

static void ti_sa2ul_realize(DeviceState *dev, Error **errp)
{
    TISa2ulState *s = TI_SA2UL(dev);

    if (!s->udmap) {
        return;     /* registers only (the MCU SA3UL) */
    }
    if (!s->tx_count || !s->rx_count ||
        !(s->tx_thread & TI_K3_PSIL_DST_THREAD) ||
        (s->rx_thread & TI_K3_PSIL_DST_THREAD)) {
        error_setg(errp, "ti-sa2ul: tx-thread must be a destination thread "
                   "(bit 15 set), rx-thread a source thread, both counts "
                   "non-zero");
        return;
    }
    if (!ti_k3_udmap_psil_register(s->udmap, s->tx_thread, s->tx_count,
                                   &sa2ul_psil_ops, s) ||
        !ti_k3_udmap_psil_register(s->udmap, s->rx_thread, s->rx_count,
                                   &sa2ul_psil_ops, s)) {
        error_setg(errp, "ti-sa2ul: threads 0x%04x+%u or 0x%04x+%u refused "
                   "by the UDMAP", s->tx_thread, s->tx_count, s->rx_thread,
                   s->rx_count);
        return;
    }
}

static void ti_sa2ul_reset(DeviceState *dev)
{
    TISa2ulState *s = TI_SA2UL(dev);

    /* ENGINE_ENABLE_CONTROL from reset: HW-VERIFY in ti_sa2ul_read() */
    s->enable = 0;
    s->sc_err_logged = false;
}

static void ti_sa2ul_init(Object *obj)
{
    TISa2ulState *s = TI_SA2UL(obj);

    memory_region_init_io(&s->iomem, obj, &ti_sa2ul_ops, s, TYPE_TI_SA2UL,
                          TI_SA2UL_MMR_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const Property ti_sa2ul_props[] = {
    DEFINE_PROP_LINK("udmap", TISa2ulState, udmap, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
    DEFINE_PROP_UINT32("tx-thread", TISa2ulState, tx_thread, 0xca40),
    DEFINE_PROP_UINT32("tx-count", TISa2ulState, tx_count, 8),
    DEFINE_PROP_UINT32("rx-thread", TISa2ulState, rx_thread, 0x4a40),
    DEFINE_PROP_UINT32("rx-count", TISa2ulState, rx_count, 16),
    DEFINE_PROP_UINT16("route-id", TISa2ulState, route_id, 300),
};

/*
 * Only ENGINE_ENABLE_CONTROL is guest-visible state. A packet the RX side
 * cannot take stays in the UDMAP's channel (refused by receive), so none
 * is held here.
 */
static const VMStateDescription vmstate_ti_sa2ul = {
    .name = TYPE_TI_SA2UL,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(enable, TISa2ulState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_sa2ul_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = ti_sa2ul_realize;
    dc->desc = "TI SA2UL security accelerator";
    device_class_set_legacy_reset(dc, ti_sa2ul_reset);
    device_class_set_props(dc, ti_sa2ul_props);
    dc->vmsd = &vmstate_ti_sa2ul;
}

static const TypeInfo ti_sa2ul_info = {
    .name = TYPE_TI_SA2UL,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TISa2ulState),
    .instance_init = ti_sa2ul_init,
    .class_init = ti_sa2ul_class_init,
};

static void ti_sa2ul_register_types(void)
{
    type_register_static(&ti_sa2ul_info);
}

type_init(ti_sa2ul_register_types)
