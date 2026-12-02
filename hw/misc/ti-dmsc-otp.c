/*
 * TI DMSC model: the OTP services (extended OTP, software and key
 * revisions), the security board configuration that gates them, the
 * derived KEK and the SoC UID
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TISCI 12.02.03 security/extended_otp.html (read 2026-11-29, a
 * summarising fetch): READ_OTP_MMR 0x9022 (u8 mmr_idx -> u32 mmr_val),
 * WRITE_OTP_ROW 0x9023 (u8 row_idx, u32 row_val, u32 row_mask -> u32
 * row_val "read back from the row after the write"), LOCK_OTP_ROW 0x9024
 * (u8 row_idx, hw_write_lock, hw_read_lock, row_soft_lock: 0x5A true,
 * 0xA5 false, "all other values are invalid"; row_soft_lock "ignored for
 * now"), SOFT_LOCK_OTP_WRITE_GLOBAL 0x9025 (header only; until reset),
 * GET_OTP_ROW_LOCK_STATUS 0x9026 (u8 row_idx -> u8 global_soft_lock,
 * hw_write_lock, hw_read_lock, row_soft_lock). Availability: J784S4 "No"
 * on GP, "Yes" on HS-FS: on GP nothing is registered and they keep the
 * "no handler" NAK. The topic guide 6_topic_user_guides/extended_otp: on
 * J784S4 1024 bits in 42 rows of 25 bits, "initial bit offset 2", copied
 * at power-on into 32 MMRs of 32 bits ("only refreshed on a POR of the
 * device and not on a warm reset"); the first two bits of row 0 are
 * reserved, the last row has only its remaining bits.
 * The fuses are otp_row[] (what WRITE_OTP_ROW programs and answers with),
 * the MMRs otp_mmr[] (what READ_OTP_MMR returns), loaded from the rows at
 * a power-on reset only (ti_dmsc_next_reset_warm() keeps them).
 * HW-VERIFY(efuse): the 32 extended OTP MMRs that READ_OTP_MMR (0x9022) returns are the 42 rows' 25-bit contents as one bit stream starting at row 0 bit 2: MMR n bit b is bit (32n + b + 2) mod 25 of row (32n + b + 2) / 25; TI: TISCI 12.02.03 topic guide extended_otp gives 1024 bits in 42 rows of 25 bits with an initial bit offset of 2, copied at power-on into 32 MMRs of 32 bits; the bit order of the copy is not stated; check: HS-FS or HS-SE board only (the messages are NAKed on GP), from a TISCI client on a secure host: on a board whose extended OTP rows already hold a known pattern read all 32 MMRs with READ_OTP_MMR and compare with the model started with the same rows in ext-otp; do not program rows for this check alone, WRITE_OTP_ROW burns fuses for good
 * HW-VERIFY(efuse): a row programmed with WRITE_OTP_ROW (0x9023) shows in READ_OTP_MMR (0x9022) only after the next power-on reset (the write's own answer carries the row read back); a warm reset does not reload the MMRs; TI: topic guide extended_otp, Hardware Configuration: the MMRs "are only refreshed on a POR of the device and not on a warm reset"; a read straight after a write is not spelled out; check: HS-FS or HS-SE board whose spare rows may be burnt: WRITE_OTP_ROW one new bit, READ_OTP_MMR of its MMR at once, after a warm reset and after a power cycle: the model is right if the bit shows only after the power cycle
 * HW-VERIFY(efuse): WRITE_OTP_ROW is NAKed for a row with hw_write_lock set and under the global soft write lock, READ_OTP_MMR is NAKed when any bit of the MMR lies in a row with hw_read_lock set, and a write only sets bits (the answer is the row's old bits ORed with row_val masked by row_mask); TI: TISCI 12.02.03 security/extended_otp describes the lock flags and says of a read-locked row that the 32-bit MMR value will not be returned; NAK or ACK for the locked cases is not stated; check: HS-FS or HS-SE board only, and only where spare rows may be burnt (LOCK_OTP_ROW 0x9024 with hw locks cannot be undone): lock a row, then WRITE_OTP_ROW and READ_OTP_MMR on it: NAK for both means the model is right
 *
 * Access (BOARDCFG_SEC "Extended OTP array configuration", magic 0x4081;
 * topic guide "Extended OTP Read API" / "Write API"): no OTP, revision or
 * (on HS) DKEK service before the security board configuration is in
 * ("Until it is received, no security functionality is available"); all
 * of them are "Secure Queue Only" (ti_dmsc_secure_only()); an MMR is read
 * by its otp_entry's host_id only (128: every host, 0: none) and only if
 * host_perms[1:0] is 10b, non-secure ("If a row is marked secure, the
 * 32-bit MMR value will not be returned"); WRITE_OTP_ROW, LOCK_OTP_ROW,
 * SOFT_LOCK_OTP_WRITE_GLOBAL, WRITE_SWREV and WRITE_KEYREV come from
 * write_host only (0, TI's default: nobody; 128 "cannot be used").
 * HW-VERIFY(efuse): READ_OTP_MMR of an MMR whose otp_entry is marked secure (host_perms[1:0] not 10b) is NAKed, as is one from a host the entry does not name; GET_OTP_ROW_LOCK_STATUS (0x9026) is answered to every secure host once the security board configuration is in; TI: topic guide extended_otp "the 32-bit MMR value will not be returned in the TISCI response message", NAK or an ACK without the value is not stated; no host rule is given for the lock status query; check: HS board with a security board configuration that marks one MMR secure: READ_OTP_MMR of it from a secure host (NAK means the model is right) and GET_OTP_ROW_LOCK_STATUS from a host that is not write_host (ACK means the model is right)
 *
 * The security board configuration (3_boardcfg BOARDCFG_SEC; TI U-Boot
 * 11.02.18 board/ti/j784s4/sec-cfg.yaml, 349 bytes): ABI revision,
 * processor access list 0xF1EA (ti-dmsc-proc.c), host hierarchy 0x8D27,
 * otp_config 0x4081 (32 otp_entry of host_id, host_perms; write_host),
 * dkek_config 0x5170 (four allowed hosts, allow_dkek_export_tisci), then
 * sa2ul_cfg 0x23BE, sec_dbg_config 0x42AF, sec_handover_cfg 0x608F. A
 * wrong magic of a substructure the blob holds, an otp_config size other
 * than 69 or a blob that ends before dkek_config does NAKs ("the boardcfg
 * structure for OTP must be present. The header must be populated with
 * the size and magic number correctly", also on GP). Only the first one
 * counts ("Subsequent security board configuration messages do not have
 * any effect"): later ones are ACKed and dropped. GP and HS-FS take it
 * raw (hs_boardcfg_signing "Payload format": GP raw; Key Writer guide:
 * HS-FS "need not be signed"). HS-SE takes a certificate followed by the
 * encrypted structure (hs_boardcfg_signing, "Signing Security Board
 * configuration"): the certificate's signature with its own key, its key
 * hash against the active key's fuses (smpkh, or bmpkh at key revision
 * 2), the software revision extension .3 against swrev-brdcfg, the .34
 * SHA-512 over the encrypted blob, then AES-256-CBC decryption with the
 * active MEK ("smek", "bmek": test values, the model has no secret) and
 * the .4 initialVector, the last 32 bytes compared with .4 randomString.
 * Where the firmware gets it without a message: TI's ROM hands TIFS its
 * board configuration from tiboot3 (the machine: ti_dmsc_set_rom_sec_bcfg(),
 * already authenticated with tiboot3); where QEMU stands in for the whole
 * boot chain ("sec-bcfg-standin", the tispl= and -kernel paths, and
 * machines other than the J784S4) TI's sec-cfg.yaml values apply from
 * reset until a message replaces them.
 * HW-VERIFY(efuse): on HS-SE a security board configuration that is signed but not encrypted (no .4 extension) is NAKed, and one whose certificate has no software revision extension counts as revision 0; TI: BOARDCFG_SEC "must be signed and encrypted on HS devices", hs_boardcfg_signing step 2 "Populate the SWREV extension"; what the firmware does without either is not stated; check: HS-SE board: send TISCI_MSG_BOARD_CONFIG_SECURITY (0x000D) with a signed, unencrypted blob from a test SBL: NAK means the model is right
 *
 * Revisions (TISCI 12.02.03 security/otp_revision,
 * downloads/tisci-msgs-2026-11-29/security_otp_revision.txt: "Available in
 * GP" No, "Available in HS-FS" No, so HS-SE only: on GP and HS-FS they
 * keep the "no handler" NAK, and OP-TEE's secure_boot_information() prints
 * nothing; OP-TEE 4.7.0 core/arch/arm/plat-k3/drivers/ti_sci_protocol.h
 * l.30-34, 403-500): READ_SWREV 0x9033 (u8 identifier: 0 SBL, 1 SYSFW, 2
 * SEC_BRDCFG; "current support only for OTP_REV_ID_SEC_BRDCFG": 0 and 1
 * NAK), WRITE_SWREV 0x9032 (identifier, u32 swrev; a lower
 * value NAKs: the revisions are fuse counts), READ_KEYCNT_KEYREV 0x9034
 * (-> u32 keycnt, keyrev), WRITE_KEYREV 0x9035 (u32 value, u64 address of
 * a dual-signed certificate: topic guide otp_revision "Dual Signed
 * Certificate for writing KEYREV": the secondary certificate, signed with
 * the BMPK, whose .34 hash covers the primary certificate, signed with
 * the SMPK, that follows it; both key hashes against smpkh and bmpkh;
 * "Key rev API to set valid state to 2 (if key cnt is also 2)"). The
 * factory value of the software revisions is 1 (Key Writer guide: "SWREV
 * values are programmed to an initial value of '1' for all fields at TI
 * factory"). keycnt/keyrev default (-1) from the device type: HS-SE with
 * an smpkh 1 and 1 (2 and 1 with a bmpkh), HS-FS and GP 0 and 0.
 *
 * DKEK (security/dkek_management, topic guide dkek_management,
 * BOARDCFG_SEC "Derived KEK Management"): SET_DKEK 0x9003, RELEASE_DKEK
 * 0x9004, GET_DKEK 0x9029. "On GP devices, DKEK APIs return unconditional
 * success but do not actually involve any step to derive or program the
 * DKEK values" (GET answers zeros). On HS: only instance 0, only
 * dkek_allowed_hosts (128: all), GET only with allow_dkek_export_tisci
 * 0x5A; the key is NIST SP 800-108 5.1 counter mode with CMAC-AES-256
 * keyed by the fused KEK ("kek", else a stand-in made from the SoC UID).
 * SET_DKEK keeps the derived key and the owner; the SA2UL model has no
 * DKEK registers (USE_DKEK contexts do not see it, LOG_UNIMP).
 * HW-VERIFY(efuse): the DKEK is K(1) || K(2), K(i) = CMAC-AES-256(KEK, [i]32 || label || 00h || context || host ID (one byte) || [256]32), integers big endian; TI: topic guide dkek_management names CMAC in counter mode per SP 800-108 5.1 and says the firmware "adds additional context containing the ID of the host"; the field order and widths are not given; check: not checkable from outside on a production part (the KEK cannot be read); a board can confirm the properties the model keeps: the same host, label and context give the same key across resets, any other host, label or context another
 * HW-VERIFY(efuse): SET_DKEK from a host other than the one holding the SA2UL DKEK registers is NAKed until RELEASE_DKEK, and RELEASE_DKEK from another host than the holder is NAKed (with no holder it is ACKed); TI: topic guide dkek_management "Only one host can use this approach at a time ... until DKEK is released"; the answers are not stated; check: HS board: SET_DKEK (0x9003) from two secure hosts in turn, then RELEASE_DKEK (0x9004) from the second: two NAKs mean the model is right
 *
 * SoC UID (security/runtime_debug GET_SOC_UID 0x9021; Secure Debug guide:
 * a 256-bit value "calculated on the device by the BOOT ROM", shown as 64
 * hex digits, all zero being a debug certificate's wildcard): "soc-uid",
 * 64 hex digits in the guide's order (the first digit pair is the
 * response's first byte); the J784S4 SoC derives a default from its DIE_ID
 * fuses (hw/arm/ti-j784s4.c).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "crypto/aes.h"
#include "crypto/hash.h"
#include "system/address-spaces.h"
#include "hw/misc/ti-dmsc.h"
#include "hw/misc/ti-dmsc-navss.h"
#include "hw/misc/ti-dmsc-soc.h"
#include "hw/misc/ti-k3-cert.h"
#include "trace.h"

#define OTP_ROWS        42
#define OTP_ROW_BITS    25
#define OTP_MMRS        32
#define OTP_OFFSET      2
#define OTP_TRUE        0x5a
#define OTP_FALSE       0xa5
#define OTP_PERM_NONSEC 0x2
#define HOST_ALL        128

/* sec_bcfg_state */
#define SEC_BCFG_NONE       0   /* nothing in: no security service */
#define SEC_BCFG_STANDIN    1   /* TI's defaults, until a message comes */
#define SEC_BCFG_IN         2   /* the one that counts is in */

/* Offsets in the security board configuration (BOARDCFG_SEC) */
#define SEC_OFF_PROC_ACL    2
#define SEC_OFF_HOST_HIER   166
#define SEC_OFF_OTP         234
#define SEC_OFF_DKEK        303
#define SEC_OFF_SA2UL       315
#define SEC_OFF_DBG         323
#define SEC_OFF_HANDOVER    339
#define SEC_BCFG_LEN        349
#define SEC_BCFG_MAX        (64 * 1024)

struct OtpReqIdx {
    TISciMsgHdr hdr;
    uint8_t idx;
} QEMU_PACKED;

struct OtpRespVal {
    TISciMsgHdr hdr;
    uint32_t val;
} QEMU_PACKED;

struct OtpReqWriteRow {
    TISciMsgHdr hdr;
    uint8_t row_idx;
    uint32_t row_val;
    uint32_t row_mask;
} QEMU_PACKED;

struct OtpReqLockRow {
    TISciMsgHdr hdr;
    uint8_t row_idx;
    uint8_t hw_write_lock;
    uint8_t hw_read_lock;
    uint8_t row_soft_lock;
} QEMU_PACKED;

struct OtpRespLockStatus {
    TISciMsgHdr hdr;
    uint8_t global_soft_lock;
    uint8_t hw_write_lock;
    uint8_t hw_read_lock;
    uint8_t row_soft_lock;
} QEMU_PACKED;

struct OtpReqSetSwrev {
    TISciMsgHdr hdr;
    uint8_t identifier;
    uint32_t swrev;
} QEMU_PACKED;

struct OtpReqSetKeyrev {
    TISciMsgHdr hdr;
    uint32_t value;
    uint32_t cert_addr_lo;
    uint32_t cert_addr_hi;
} QEMU_PACKED;

/* The row's fuse bits that exist: 25, less the two reserved ones of row 0
 * and what lies past the 1024th OTP bit in the last row */
static uint32_t otp_row_mask(unsigned row)
{
    uint32_t m = 0;

    for (unsigned b = 0; b < OTP_ROW_BITS; b++) {
        int k = row * OTP_ROW_BITS + b - OTP_OFFSET;

        if (k >= 0 && k < OTP_MMRS * 32) {
            m |= 1u << b;
        }
    }
    return m;
}

/* Stream bit @k (MMR k / 32, bit k % 32) -> its row */
static unsigned otp_row_of(unsigned k)
{
    return (k + OTP_OFFSET) / OTP_ROW_BITS;
}

/* The power-on copy of the rows into the 32 MMRs */
static void otp_mmr_load(TIDmscState *s)
{
    memset(s->otp_mmr, 0, sizeof(s->otp_mmr));
    for (unsigned k = 0; k < OTP_MMRS * 32; k++) {
        unsigned f = k + OTP_OFFSET;

        if (s->otp_row[f / OTP_ROW_BITS] >> (f % OTP_ROW_BITS) & 1) {
            s->otp_mmr[k / 32] |= 1u << (k % 32);
        }
    }
}

static bool otp_req(TIDmscClient *client, TISciMsgHdr *hdr,
                    const uint32_t *words, size_t nwords, void *req,
                    size_t len)
{
    if (nwords * sizeof(uint32_t) < len) {
        ti_dmsc_answer(client, hdr, "short request");
        return false;
    }
    memcpy(req, words, len);
    return true;
}

static const char *otp_msg_name(uint16_t type)
{
    switch (type) {
    case TISCI_MSG_BOARD_CONFIG_SECURITY:
        return "BOARD_CONFIG_SECURITY";
    case TISCI_MSG_READ_OTP_MMR:
        return "READ_OTP_MMR";
    case TISCI_MSG_WRITE_OTP_ROW:
        return "WRITE_OTP_ROW";
    case TISCI_MSG_LOCK_OTP_ROW:
        return "LOCK_OTP_ROW";
    case TISCI_MSG_SOFT_LOCK_OTP_WRITE_GLOBAL:
        return "SOFT_LOCK_OTP_WRITE_GLOBAL";
    case TISCI_MSG_GET_OTP_ROW_LOCK_STATUS:
        return "GET_OTP_ROW_LOCK_STATUS";
    case TISCI_MSG_READ_SWREV:
        return "READ_SWREV";
    case TISCI_MSG_WRITE_SWREV:
        return "WRITE_SWREV";
    case TISCI_MSG_READ_KEYCNT_KEYREV:
        return "READ_KEYCNT_KEYREV";
    case TISCI_MSG_WRITE_KEYREV:
        return "WRITE_KEYREV";
    case TISCI_MSG_SEC_HANDOVER:
        return "SEC_HANDOVER";
    case TISCI_MSG_SA2UL_SET_DKEK:
        return "SET_DKEK";
    case TISCI_MSG_SA2UL_RELEASE_DKEK:
        return "RELEASE_DKEK";
    case TISCI_MSG_SA2UL_GET_DKEK:
        return "GET_DKEK";
    default:
        return "OTP message";
    }
}

static void otp_nak(TIDmscClient *client, TISciMsgHdr *hdr, unsigned idx,
                    const char *why)
{
    trace_dmsc_otp(otp_msg_name(hdr->type), hdr->host, idx, 0, why);
    qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: %s from host %u (index %u): "
                  "%s: NAK\n", otp_msg_name(hdr->type), hdr->host, idx, why);
    ti_dmsc_answer(client, hdr, why);
}

/* No security service before the security board configuration */
static bool otp_up(TIDmscClient *client, TISciMsgHdr *hdr)
{
    if (client->dmsc->sec_bcfg_state == SEC_BCFG_NONE) {
        otp_nak(client, hdr, 0, "no security board configuration yet");
        return false;
    }
    return true;
}

/* Only the security board configuration's write_host */
static bool otp_write_host(TIDmscClient *client, TISciMsgHdr *hdr,
                           unsigned idx)
{
    TIDmscState *s = client->dmsc;

    if (!otp_up(client, hdr)) {
        return false;
    }
    if (!s->otp_write_host || s->otp_write_host == HOST_ALL ||
        hdr->host != s->otp_write_host) {
        otp_nak(client, hdr, idx, "not the board configuration's write_host");
        return false;
    }
    return true;
}

static void otp_read_mmr(TIDmscClient *client, TISciMsgHdr *hdr,
                         uint16_t thread_id, const uint32_t *words,
                         size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqIdx req;
    struct OtpRespVal resp = { .hdr = *hdr };

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_up(client, hdr)) {
        return;
    }
    if (req.idx >= OTP_MMRS) {
        otp_nak(client, hdr, req.idx, "no such MMR");
        return;
    }
    if (!s->otp_host[req.idx] || (s->otp_host[req.idx] != HOST_ALL &&
                                  s->otp_host[req.idx] != hdr->host)) {
        otp_nak(client, hdr, req.idx, "MMR not assigned to this host");
        return;
    }
    if ((s->otp_perms[req.idx] & 3) != OTP_PERM_NONSEC) {
        otp_nak(client, hdr, req.idx, "MMR marked secure");
        return;
    }
    for (unsigned r = otp_row_of(req.idx * 32);
         r <= otp_row_of(req.idx * 32 + 31) && r < OTP_ROWS; r++) {
        if (s->otp_rlock[r] == OTP_TRUE) {
            otp_nak(client, hdr, req.idx, "row read-locked");
            return;
        }
    }
    resp.val = cpu_to_le32(s->otp_mmr[req.idx]);
    trace_dmsc_otp("READ_OTP_MMR", hdr->host, req.idx, s->otp_mmr[req.idx],
                   "ACK");
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

static void otp_write_row(TIDmscClient *client, TISciMsgHdr *hdr,
                          uint16_t thread_id, const uint32_t *words,
                          size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqWriteRow req;
    struct OtpRespVal resp = { .hdr = *hdr };
    uint32_t v;

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_write_host(client, hdr, req.row_idx)) {
        return;
    }
    if (req.row_idx >= OTP_ROWS) {
        otp_nak(client, hdr, req.row_idx, "no such row");
        return;
    }
    if (s->otp_soft_lock) {
        otp_nak(client, hdr, req.row_idx, "global soft write lock");
        return;
    }
    if (s->otp_wlock[req.row_idx] == OTP_TRUE) {
        otp_nak(client, hdr, req.row_idx, "row write-locked");
        return;
    }
    /* fuses: bits are set, never cleared */
    s->otp_row[req.row_idx] |= le32_to_cpu(req.row_val) &
                               le32_to_cpu(req.row_mask) &
                               otp_row_mask(req.row_idx);
    v = s->otp_row[req.row_idx];
    resp.val = cpu_to_le32(v);
    trace_dmsc_otp("WRITE_OTP_ROW", hdr->host, req.row_idx, v, "ACK");
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

static bool otp_bool_ok(uint8_t v)
{
    return v == OTP_TRUE || v == OTP_FALSE;
}

static void otp_lock_row(TIDmscClient *client, TISciMsgHdr *hdr,
                         uint16_t thread_id, const uint32_t *words,
                         size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqLockRow req;

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_write_host(client, hdr, req.row_idx)) {
        return;
    }
    if (req.row_idx >= OTP_ROWS) {
        otp_nak(client, hdr, req.row_idx, "no such row");
        return;
    }
    if (!otp_bool_ok(req.hw_write_lock) || !otp_bool_ok(req.hw_read_lock)) {
        otp_nak(client, hdr, req.row_idx, "lock value not 0x5A or 0xA5");
        return;
    }
    /* Locks are fuses too: true sets, false leaves as it was */
    if (req.hw_write_lock == OTP_TRUE) {
        s->otp_wlock[req.row_idx] = OTP_TRUE;
    }
    if (req.hw_read_lock == OTP_TRUE) {
        s->otp_rlock[req.row_idx] = OTP_TRUE;
    }
    trace_dmsc_otp("LOCK_OTP_ROW", hdr->host, req.row_idx,
                   req.hw_write_lock << 8 | req.hw_read_lock, "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

static void otp_soft_lock(TIDmscClient *client, TISciMsgHdr *hdr,
                          uint16_t thread_id, const uint32_t *words,
                          size_t nwords)
{
    if (!otp_write_host(client, hdr, 0)) {
        return;
    }
    client->dmsc->otp_soft_lock = true;
    trace_dmsc_otp("SOFT_LOCK_OTP_WRITE_GLOBAL", hdr->host, 0, 1, "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

static void otp_lock_status(TIDmscClient *client, TISciMsgHdr *hdr,
                            uint16_t thread_id, const uint32_t *words,
                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqIdx req;
    struct OtpRespLockStatus resp = { .hdr = *hdr };

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_up(client, hdr)) {
        return;
    }
    if (req.idx >= OTP_ROWS) {
        otp_nak(client, hdr, req.idx, "no such row");
        return;
    }
    resp.global_soft_lock = s->otp_soft_lock ? OTP_TRUE : OTP_FALSE;
    resp.hw_write_lock = s->otp_wlock[req.idx];
    resp.hw_read_lock = s->otp_rlock[req.idx];
    resp.row_soft_lock = OTP_FALSE;
    trace_dmsc_otp("GET_OTP_ROW_LOCK_STATUS", hdr->host, req.idx,
                   resp.hw_write_lock << 8 | resp.hw_read_lock, "ACK");
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

static void otp_read_swrev(TIDmscClient *client, TISciMsgHdr *hdr,
                           uint16_t thread_id, const uint32_t *words,
                           size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqIdx req;
    struct OtpRespVal resp = { .hdr = *hdr };

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_up(client, hdr)) {
        return;
    }
    if (req.idx != 2) {
        otp_nak(client, hdr, req.idx,
                "only OTP_REV_ID_SEC_BRDCFG (2) is supported");
        return;
    }
    resp.val = cpu_to_le32(s->swrev_brdcfg);
    trace_dmsc_otp("READ_SWREV", hdr->host, req.idx, s->swrev_brdcfg, "ACK");
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

static void otp_write_swrev(TIDmscClient *client, TISciMsgHdr *hdr,
                            uint16_t thread_id, const uint32_t *words,
                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqSetSwrev req;
    uint32_t *rev, v;

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_write_host(client, hdr, req.identifier)) {
        return;
    }
    switch (req.identifier) {
    case 0:
        rev = &s->swrev_sbl;
        break;
    case 1:
        rev = &s->swrev_sysfw;
        break;
    case 2:
        rev = &s->swrev_brdcfg;
        break;
    default:
        otp_nak(client, hdr, req.identifier, "no such revision identifier");
        return;
    }
    v = le32_to_cpu(req.swrev);
    if (v < *rev) {
        otp_nak(client, hdr, req.identifier, "below the fused revision");
        return;
    }
    *rev = v;
    trace_dmsc_otp("WRITE_SWREV", hdr->host, req.identifier, v, "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

static void otp_read_keyrev(TIDmscClient *client, TISciMsgHdr *hdr,
                            uint16_t thread_id, const uint32_t *words,
                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgRespReadKeycntKeyrev resp = { .hdr = *hdr };

    if (!otp_up(client, hdr)) {
        return;
    }
    resp.keycnt = cpu_to_le32(s->keycnt);
    resp.keyrev = cpu_to_le32(s->keyrev);
    trace_dmsc_otp("READ_KEYCNT_KEYREV", hdr->host, s->keycnt, s->keyrev,
                   "ACK");
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

/* ---- Certificates in guest memory ---- */

static AddressSpace *sec_as(TIDmscClient *client)
{
    TIDmscState *s = client->dmsc;

    return (client->sp == s->sec_proxy_mcu && s->auth_mem_mcu &&
            s->device_type != TI_DMSC_DEV_TYPE_GP)
           ? &s->auth_as_mcu : &address_space_memory;
}

/*
 * The DER certificate at @addr, parsed and checked as the firmware checks
 * one signed by a customer key: profile, its own signature, its key's
 * SHA-512 against @pkh. Returns the bytes (to free), NULL and @why if not.
 */
static uint8_t *sec_cert(TIDmscClient *client, uint64_t addr, size_t max,
                         const uint8_t pkh[64], TiK3Cert *cert, size_t *clen,
                         char **why)
{
    TIDmscState *s = client->dmsc;
    MemTxAttrs attrs = { .secure = 1 };
    g_autofree uint8_t *buf = NULL;
    Error *err = NULL;
    uint8_t head[4], h[64];
    size_t n = 0;

    if (address_space_read(sec_as(client), addr, attrs, head,
                           sizeof(head)) != MEMTX_OK) {
        *why = g_strdup("certificate: address not readable");
        return NULL;
    }
    if (head[0] == 0x30 && head[1] == 0x82) {
        n = 4 + (head[2] << 8 | head[3]);
    } else if (head[0] == 0x30 && head[1] == 0x81) {
        n = 3 + head[2];
    }
    if (n < 16 || n > max) {
        *why = g_strdup("certificate: no X.509 certificate (DER SEQUENCE) "
                        "there");
        return NULL;
    }
    buf = g_malloc(n);
    if (address_space_read(sec_as(client), addr, attrs, buf, n) != MEMTX_OK) {
        *why = g_strdup("certificate: address not readable");
        return NULL;
    }
    if (ti_k3_cert_parse(buf, n, cert, &err) < 0 ||
        (s->auth_strict && ti_k3_cert_check_strict(cert, &err) < 0) ||
        ti_k3_cert_verify_sig(cert, NULL, &err) < 0 ||
        ti_k3_cert_key_hash(cert, s->smpkh_spki, h, &err) < 0) {
        *why = g_strdup_printf("certificate: %s", error_get_pretty(err));
        error_free(err);
        return NULL;
    }
    if (memcmp(h, pkh, sizeof(h))) {
        *why = g_strdup("key hash: SHA-512 of the certificate's key is not "
                        "the fused key hash");
        return NULL;
    }
    *clen = n;
    return g_steal_pointer(&buf);
}

/*
 * WRITE_KEYREV: 1 -> 2 only, with two key sets, and with the dual-signed
 * certificate: secondary (BMPK, .34 over the primary), then primary (SMPK).
 */
static void otp_write_keyrev(TIDmscClient *client, TISciMsgHdr *hdr,
                             uint16_t thread_id, const uint32_t *words,
                             size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct OtpReqSetKeyrev req;
    g_autofree uint8_t *sec = NULL;
    g_autofree uint8_t *pri = NULL;
    g_autofree char *why = NULL;
    TiK3Cert c2, c1;
    Error *err = NULL;
    size_t n2, n1;
    uint64_t addr;
    uint32_t v;

    if (!otp_req(client, hdr, words, nwords, &req, sizeof(req)) ||
        !otp_write_host(client, hdr, 0)) {
        return;
    }
    v = le32_to_cpu(req.value);
    if ((int64_t)v > s->keycnt || (int64_t)v <= s->keyrev || v > 2) {
        otp_nak(client, hdr, v, "key revision: only 1 -> 2, with key count "
                "2");
        return;
    }
    if (!s->bmpkh_set || !s->smpkh_set) {
        otp_nak(client, hdr, v, "no smpkh or bmpkh fused");
        return;
    }
    addr = le32_to_cpu(req.cert_addr_lo) |
           (uint64_t)le32_to_cpu(req.cert_addr_hi) << 32;
    sec = sec_cert(client, addr, SEC_BCFG_MAX, s->bmpkh, &c2, &n2, &why);
    if (!sec) {
        otp_nak(client, hdr, v, why);
        return;
    }
    pri = sec_cert(client, addr + n2, SEC_BCFG_MAX, s->smpkh, &c1, &n1, &why);
    if (!pri) {
        otp_nak(client, hdr, v, why);
        return;
    }
    if (!(c2.present & TI_K3_EXT_INTEGRITY) ||
        ti_k3_cert_check_hash(&c2, -1, pri, n1, &err) < 0) {
        error_free(err);
        otp_nak(client, hdr, v, "the secondary certificate's .34 hash does "
                "not cover the primary certificate");
        return;
    }
    s->keyrev = v;
    trace_dmsc_otp("WRITE_KEYREV", hdr->host, 0, v, "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

/* ---- The security board configuration ---- */

static void sec_bcfg_defaults(TIDmscState *s)
{
    memset(s->proc_acl, 0, sizeof(s->proc_acl));
    memset(s->otp_host, 0, sizeof(s->otp_host));
    memset(s->otp_perms, 0, sizeof(s->otp_perms));
    s->otp_write_host = 0;
    memset(s->dkek_hosts, 0, sizeof(s->dkek_hosts));
    s->dkek_export = 0;
    s->sec_handover_sender = 0;
}

/* TI U-Boot 11.02.18 board/ti/j784s4/sec-cfg.yaml */
static void sec_bcfg_standin(TIDmscState *s)
{
    sec_bcfg_defaults(s);
    s->dkek_hosts[0] = HOST_ALL;
    s->dkek_export = OTP_TRUE;
    s->sec_bcfg_state = SEC_BCFG_STANDIN;
}

/* Check the structure; take it if @apply. NULL, or what is wrong. */
static const char *sec_bcfg_take(TIDmscState *s, const uint8_t *b, size_t len,
                                 bool apply)
{
    static const struct {
        uint16_t off, magic;
        const char *why;
    } sub[] = {
        { SEC_OFF_PROC_ACL, 0xf1ea, "processor access list magic not 0xF1EA" },
        { SEC_OFF_HOST_HIER, 0x8d27, "host hierarchy magic not 0x8D27" },
        { SEC_OFF_OTP, 0x4081, "otp_config magic not 0x4081" },
        { SEC_OFF_DKEK, 0x5170, "dkek_config magic not 0x5170" },
        { SEC_OFF_SA2UL, 0x23be, "sa2ul_cfg magic not 0x23BE" },
        { SEC_OFF_DBG, 0x42af, "sec_dbg_config magic not 0x42AF" },
        { SEC_OFF_HANDOVER, 0x608f, "sec_handover_cfg magic not 0x608F" },
    };

    if (len < SEC_OFF_SA2UL) {
        return "shorter than the structure up to dkek_config (315 bytes)";
    }
    for (size_t i = 0; i < ARRAY_SIZE(sub); i++) {
        if (sub[i].off + 4u <= len && lduw_le_p(b + sub[i].off) != sub[i].magic) {
            return sub[i].why;
        }
    }
    if (lduw_le_p(b + SEC_OFF_OTP + 2) != 69) {
        return "otp_config size not 69";
    }
    if (!apply) {
        return NULL;
    }
    memcpy(s->proc_acl, b + SEC_OFF_PROC_ACL + 4, sizeof(s->proc_acl));
    for (int i = 0; i < OTP_MMRS; i++) {
        s->otp_host[i] = b[SEC_OFF_OTP + 4 + 2 * i];
        s->otp_perms[i] = b[SEC_OFF_OTP + 5 + 2 * i];
    }
    s->otp_write_host = b[SEC_OFF_OTP + 68];
    memcpy(s->dkek_hosts, b + SEC_OFF_DKEK + 4, sizeof(s->dkek_hosts));
    s->dkek_export = b[SEC_OFF_DKEK + 8];
    /* sec_handover_cfg: subhdr, handover_msg_sender, handover_to_host_id */
    s->sec_handover_sender = len >= SEC_OFF_HANDOVER + 6 ?
                             b[SEC_OFF_HANDOVER + 4] : 0;
    s->sec_bcfg_state = SEC_BCFG_IN;
    return NULL;
}

static void aes256_cbc_decrypt(const uint8_t key[32], const uint8_t iv[16],
                               uint8_t *data, size_t len)
{
    AES_KEY k;
    uint8_t prev[16], cur[16];

    AES_set_decrypt_key(key, 256, &k);
    memcpy(prev, iv, 16);
    for (size_t o = 0; o + 16 <= len; o += 16) {
        memcpy(cur, data + o, 16);
        AES_decrypt(data + o, data + o, &k);
        for (int i = 0; i < 16; i++) {
            data[o + i] ^= prev[i];
        }
        memcpy(prev, cur, 16);
    }
}

/*
 * HS-SE: certificate + encrypted structure at @addr. Returns the decrypted
 * structure (to free) and its length, NULL and @why if a check fails.
 */
static uint8_t *sec_bcfg_hsse(TIDmscClient *client, uint64_t addr,
                              size_t *len, char **why)
{
    TIDmscState *s = client->dmsc;
    bool backup = s->keyrev == 2;
    MemTxAttrs attrs = { .secure = 1 };
    g_autofree uint8_t *cbuf = NULL;
    g_autofree uint8_t *img = NULL;
    TiK3Cert cert;
    Error *err = NULL;
    size_t clen, size;
    uint32_t swrv;

    if (backup && !s->bmpkh_set) {
        *why = g_strdup("key revision 2 and no bmpkh fused");
        return NULL;
    }
    cbuf = sec_cert(client, addr, SEC_BCFG_MAX, backup ? s->bmpkh : s->smpkh,
                    &cert, &clen, why);
    if (!cbuf) {
        return NULL;
    }
    swrv = (cert.present & TI_K3_EXT_SWRV) ? cert.swrv : 0;
    if (swrv < s->swrev_brdcfg) {
        *why = g_strdup_printf("swrv %u below the fused swrev-brdcfg %u",
                               swrv, s->swrev_brdcfg);
        return NULL;
    }
    if (!(cert.present & TI_K3_EXT_INTEGRITY)) {
        *why = g_strdup("integrity: no .34 extension");
        return NULL;
    }
    size = cert.integrity.image_size;
    if (size < 48 || size > SEC_BCFG_MAX || size % 16) {
        *why = g_strdup("integrity: imageSize is not that of an encrypted "
                        "board configuration (a multiple of 16)");
        return NULL;
    }
    img = g_malloc(size);
    if (address_space_read(sec_as(client), addr + clen, attrs, img,
                           size) != MEMTX_OK) {
        *why = g_strdup("integrity: blob not readable");
        return NULL;
    }
    if (ti_k3_cert_check_hash(&cert, -1, img, size, &err) < 0) {
        *why = g_strdup_printf("integrity: %s", error_get_pretty(err));
        error_free(err);
        return NULL;
    }
    if (!(cert.present & TI_K3_EXT_ENCRYPTION)) {
        *why = g_strdup("encryption: no .4 extension (HS: signed and "
                        "encrypted)");
        return NULL;
    }
    if (cert.encryption.iv.len != 16 || cert.encryption.rand_string.len != 32) {
        *why = g_strdup("encryption: initialVector not 16 or randomString "
                        "not 32 bytes");
        return NULL;
    }
    if (backup ? !s->bmek_set : !s->smek_set) {
        *why = g_strdup("encryption: the active MEK is not set (machine "
                        "property smek= or bmek=)");
        return NULL;
    }
    aes256_cbc_decrypt(backup ? s->bmek : s->smek, cert.encryption.iv.p, img,
                       size);
    if (memcmp(img + size - 32, cert.encryption.rand_string.p, 32)) {
        *why = g_strdup("encryption: the decrypted blob does not end with "
                        "randomString");
        return NULL;
    }
    *len = size - 32;
    return g_steal_pointer(&img);
}

/* TISCI_MSG_BOARD_CONFIG_SECURITY: u64 address, u16 size, u8 devgrp */
static void sec_bcfg_msg(TIDmscClient *client, TISciMsgHdr *hdr,
                         uint16_t thread_id, const uint32_t *words,
                         size_t nwords)
{
    TIDmscState *s = client->dmsc;
    MemTxAttrs attrs = { .secure = 1 };
    g_autofree uint8_t *b = NULL;
    g_autofree char *why_dyn = NULL;
    const char *why = NULL;
    uint64_t addr;
    size_t len;

    if (nwords < 5) {
        otp_nak(client, hdr, 0, "short request");
        return;
    }
    addr = ((uint64_t)words[3] << 32) | words[2];
    len = words[4] & 0xffff;
    if (s->device_type == TI_DMSC_DEV_TYPE_HS_SE) {
        b = sec_bcfg_hsse(client, addr, &len, &why_dyn);
        why = why_dyn;
    } else {
        b = g_malloc0(len + 1);
        if (address_space_read(sec_as(client), addr, attrs, b,
                               len) != MEMTX_OK) {
            why = "structure not readable";
        }
    }
    if (!why) {
        why = sec_bcfg_take(s, b, len, s->sec_bcfg_state != SEC_BCFG_IN);
    }
    if (why) {
        otp_nak(client, hdr, 0, why);
        return;
    }
    trace_dmsc_otp("BOARD_CONFIG_SECURITY", hdr->host, 0, s->otp_write_host,
                   "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

/*
 * TISCI_MSG_SEC_HANDOVER (0x9030; TISCI 12.02.03 security handover page,
 * "Available in GP: Yes",
 * secure queue only, "can only be sent by the host specified in security
 * board configuration"): accepted from sec_handover_cfg's
 * handover_msg_sender alone, from every other host a NAK; with TI's
 * sec-cfg.yaml (sender 0) from nobody. The secure queue is checked before
 * the handler (ti_dmsc_secure_only()). What the firmware hands to
 * handover_to_host_id is not modelled: the request is acknowledged and
 * the services go on as before (-d unimp).
 */
static void sec_handover_msg(TIDmscClient *client, TISciMsgHdr *hdr,
                             uint16_t thread_id, const uint32_t *words,
                             size_t nwords)
{
    TIDmscState *s = client->dmsc;

    if (!otp_up(client, hdr)) {
        return;
    }
    if (!client->host || !s->sec_handover_sender ||
        hdr->host != s->sec_handover_sender) {
        otp_nak(client, hdr, 0, "not the security board configuration's "
                "handover_msg_sender");
        return;
    }
    qemu_log_mask(LOG_UNIMP, "ti-dmsc: SEC_HANDOVER from host %u "
                  "acknowledged, the handover itself is not modelled\n",
                  hdr->host);
    trace_dmsc_otp("SEC_HANDOVER", hdr->host, 0, s->sec_handover_sender,
                   "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

void ti_dmsc_set_rom_sec_bcfg(TIDmscState *s, const uint8_t *blob, size_t len)
{
    g_free(s->rom_sec_bcfg);
    s->rom_sec_bcfg = g_memdup2(blob, len);
    s->rom_sec_bcfg_len = len;
}

void ti_dmsc_next_reset_warm(TIDmscState *s)
{
    s->otp_warm_next = true;
}

/* a power-on after all: the extended OTP MMRs are loaded again */
void ti_dmsc_next_reset_cold(TIDmscState *s)
{
    s->otp_warm_next = false;
}

/* ---- Derived KEK ---- */

static void cmac_dbl(uint8_t b[16])
{
    uint8_t carry = b[0] >> 7;

    for (int i = 0; i < 15; i++) {
        b[i] = b[i] << 1 | b[i + 1] >> 7;
    }
    b[15] = b[15] << 1 ^ (carry ? 0x87 : 0);
}

/* AES-CMAC (NIST SP 800-38B) with a 256-bit key */
static void cmac_aes256(const uint8_t key[32], const uint8_t *msg, size_t len,
                        uint8_t mac[16])
{
    AES_KEY k;
    uint8_t k1[16] = { 0 }, x[16] = { 0 }, last[16] = { 0 };
    size_t n = len ? (len + 15) / 16 : 1;
    bool full = len && len % 16 == 0;

    AES_set_encrypt_key(key, 256, &k);
    AES_encrypt(k1, k1, &k);
    cmac_dbl(k1);                       /* K1 */
    if (!full) {
        cmac_dbl(k1);                   /* K2 */
    }
    for (size_t b = 0; b + 1 < n; b++) {
        for (int i = 0; i < 16; i++) {
            x[i] ^= msg[16 * b + i];
        }
        AES_encrypt(x, x, &k);
    }
    if (len) {
        memcpy(last, msg + 16 * (n - 1), len - 16 * (n - 1));
    }
    if (!full) {
        last[len - 16 * (n - 1)] = 0x80;
    }
    for (int i = 0; i < 16; i++) {
        x[i] ^= last[i] ^ k1[i];
    }
    AES_encrypt(x, mac, &k);
}

/* SP 800-108 5.1, counter mode, PRF CMAC-AES-256 keyed by the KEK */
static void dkek_derive(TIDmscState *s, uint8_t host, const uint8_t *label,
                        size_t llen, const uint8_t *ctx, size_t clen,
                        uint8_t out[32])
{
    uint8_t in[4 + KDF_LABEL_AND_CONTEXT_LEN_MAX + 2 + 4];
    size_t n = 4;

    memcpy(in + n, label, llen);
    n += llen;
    in[n++] = 0;
    memcpy(in + n, ctx, clen);
    n += clen;
    in[n++] = host;
    stl_be_p(in + n, 256);
    n += 4;
    for (uint32_t i = 1; i <= 2; i++) {
        stl_be_p(in, i);
        cmac_aes256(s->kek, in, n, out + 16 * (i - 1));
    }
}

static bool dkek_host_ok(TIDmscState *s, uint8_t host)
{
    for (size_t i = 0; i < ARRAY_SIZE(s->dkek_hosts); i++) {
        if (s->dkek_hosts[i] == HOST_ALL ||
            (s->dkek_hosts[i] && s->dkek_hosts[i] == host)) {
            return true;
        }
    }
    return false;
}

static void dkek_msg(TIDmscClient *client, TISciMsgHdr *hdr,
                     uint16_t thread_id, const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    struct TisciMsgReqSa2ulGetDkek req = { 0 };
    struct TisciMsgRespSa2ulGetDkek resp = { .hdr = *hdr };
    bool release = hdr->type == TISCI_MSG_SA2UL_RELEASE_DKEK;
    bool get = hdr->type == TISCI_MSG_SA2UL_GET_DKEK;

    memcpy(&req, words, MIN(sizeof(req), nwords * sizeof(uint32_t)));
    if (s->device_type == TI_DMSC_DEV_TYPE_GP) {
        /* "unconditional success", nothing derived or programmed */
        trace_dmsc_otp(otp_msg_name(hdr->type), hdr->host, 0, 0,
                       "ACK (GP: nothing derived)");
        if (get) {
            ti_dmsc_answer_msg(client, &resp, sizeof(resp));
        } else {
            ti_dmsc_answer(client, hdr, NULL);
        }
        return;
    }
    if (!otp_up(client, hdr)) {
        return;
    }
    if (!dkek_host_ok(s, hdr->host)) {
        otp_nak(client, hdr, 0, "host not in dkek_allowed_hosts");
        return;
    }
    if (req.sa2ul_instance != 0) {
        otp_nak(client, hdr, req.sa2ul_instance, "only instance 0");
        return;
    }
    if (release) {
        if (s->dkek_owner && s->dkek_owner != hdr->host + 1) {
            otp_nak(client, hdr, 0, "the DKEK is held by another host");
            return;
        }
        s->dkek_owner = 0;
        trace_dmsc_otp("RELEASE_DKEK", hdr->host, 0, 0, "ACK");
        ti_dmsc_answer(client, hdr, NULL);
        return;
    }
    if (req.kdf_label_len + req.kdf_context_len >
        KDF_LABEL_AND_CONTEXT_LEN_MAX) {
        otp_nak(client, hdr, 0, "label and context longer than 41 bytes");
        return;
    }
    if (get) {
        if (s->dkek_export != OTP_TRUE) {
            otp_nak(client, hdr, 0, "allow_dkek_export_tisci is not 0x5A");
            return;
        }
        dkek_derive(s, hdr->host, req.kdf_label_and_context,
                    req.kdf_label_len,
                    req.kdf_label_and_context + req.kdf_label_len,
                    req.kdf_context_len, resp.dkek);
        trace_dmsc_otp("GET_DKEK", hdr->host, 0, 0, "ACK");
        ti_dmsc_answer_msg(client, &resp, sizeof(resp));
        return;
    }
    if (s->dkek_owner && s->dkek_owner != hdr->host + 1) {
        otp_nak(client, hdr, 0, "the DKEK is held by another host");
        return;
    }
    s->dkek_owner = hdr->host + 1;
    qemu_log_mask(LOG_UNIMP, "ti-dmsc: SET_DKEK: the SA2UL model has no "
                  "DKEK registers, a USE_DKEK security context does not "
                  "see the key\n");
    trace_dmsc_otp("SET_DKEK", hdr->host, 0, 0, "ACK");
    ti_dmsc_answer(client, hdr, NULL);
}

/* GET_SOC_UID: "Available in GP: Yes, HS-FS: Yes", not secure queue only */
/* HW-VERIFY(tisci): GET_SOC_UID (0x9021) is ACKed on a GP device, from any host, with 8 words of UID; TI: security/runtime_debug: the table says "Available in GP: Yes, HS-FS: Yes" while the page's note says "This document is applicable to HS devices only" (unresolved); check: send 0x9021 from host 12 on a GP J784S4 EVM (U-Boot or a Linux test module): ACK with a non-zero 8-word UID means the table is right; a NAK means the note is */
static void soc_uid_msg(TIDmscClient *client, TISciMsgHdr *hdr,
                        uint16_t thread_id, const uint32_t *words,
                        size_t nwords)
{
    struct {
        TISciMsgHdr hdr;
        uint8_t soc_uid[32];
    } QEMU_PACKED resp = { .hdr = *hdr };

    memcpy(resp.soc_uid, client->dmsc->soc_uid, sizeof(resp.soc_uid));
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

void ti_dmsc_set_soc_uid(TIDmscState *s, const uint8_t uid[32])
{
    memcpy(s->soc_uid, uid, sizeof(s->soc_uid));
    s->soc_uid_set = true;
}

/* @n bytes from 2 * @n hex digits; false and @errp if @hex is not that */
static bool otp_hex(const char *name, const char *hex, uint8_t *out, size_t n,
                    bool *set, Error **errp)
{
    if (!hex) {
        return true;
    }
    if (strlen(hex) != 2 * n) {
        error_setg(errp, "ti-dmsc: %s needs %zu hex digits", name, 2 * n);
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!g_ascii_isxdigit(hex[2 * i]) || !g_ascii_isxdigit(hex[2 * i + 1])) {
            error_setg(errp, "ti-dmsc: %s: not a hex digit", name);
            return false;
        }
        out[i] = g_ascii_xdigit_value(hex[2 * i]) << 4 |
                 g_ascii_xdigit_value(hex[2 * i + 1]);
    }
    *set = true;
    return true;
}

/* HW-VERIFY(boot): on HS-SE at key revision 2 the ROM (tiboot3) and TIFS (PROC_AUTH_BOOT) check a boot certificate's key against BMPKH, no longer SMPKH, as the security board configuration does here; TI: TISCI 12.02.03 otp_revision topic guide names the dual-signed certificate and "Key rev API to set valid state to 2 (if key cnt is also 2)"; which key the ROM and TIFS then accept for boot images is not stated in what the repo holds (inferred: the point of the revision switch); check: on an HS-SE board with BMPK fused and key revision 2 (READ_KEYCNT_KEYREV gives 2, 2): a tiboot3.bin signed with the BMPK boots (SPL banner) and one signed with the SMPK does not; on the same board tispl.bin signed with the BMPK prints "Authentication passed" */
const uint8_t *ti_dmsc_active_pkh(TIDmscState *s, const char **fuse)
{
    bool backup = s->keyrev == 2;

    *fuse = backup ? "bmpkh" : "smpkh";
    if (backup ? !s->bmpkh_set : !s->smpkh_set) {
        return NULL;
    }
    return backup ? s->bmpkh : s->smpkh;
}

bool ti_dmsc_otp_register(TIDmscState *s, Error **errp)
{
    uint32_t mmr[OTP_MMRS] = { 0 };

    if (s->ext_otp_hex) {
        size_t n = strlen(s->ext_otp_hex);

        if (n > OTP_MMRS * 8) {
            error_setg(errp, "ti-dmsc: ext-otp: more than 256 hex digits");
            return false;
        }
        for (size_t i = 0; i < n; i++) {
            unsigned d;

            if (!g_ascii_isxdigit(s->ext_otp_hex[i])) {
                error_setg(errp, "ti-dmsc: ext-otp: not a hex digit");
                return false;
            }
            d = g_ascii_xdigit_value(s->ext_otp_hex[i]);
            mmr[i / 8] |= d << (4 * (7 - i % 8));
        }
    }
    /* the fuse rows that give these MMRs */
    for (unsigned k = 0; k < OTP_MMRS * 32; k++) {
        if (mmr[k / 32] >> (k % 32) & 1) {
            unsigned f = k + OTP_OFFSET;

            s->otp_row[f / OTP_ROW_BITS] |= 1u << (f % OTP_ROW_BITS);
        }
    }
    for (unsigned r = 0; r < OTP_ROWS; r++) {
        s->otp_wlock[r] = OTP_FALSE;
        s->otp_rlock[r] = OTP_FALSE;
    }
    if (!otp_hex("bmpkh", s->bmpkh_hex, s->bmpkh, 64, &s->bmpkh_set, errp) ||
        !otp_hex("smek", s->smek_hex, s->smek, 32, &s->smek_set, errp) ||
        !otp_hex("bmek", s->bmek_hex, s->bmek, 32, &s->bmek_set, errp) ||
        !otp_hex("kek", s->kek_hex, s->kek, 32, &s->kek_set, errp) ||
        !otp_hex("soc-uid", s->soc_uid_hex, s->soc_uid, 32, &s->soc_uid_set,
                 errp)) {
        return false;
    }
    if (s->keycnt < 0) {
        s->keycnt = s->device_type != TI_DMSC_DEV_TYPE_HS_SE ? 0 :
                    s->bmpkh_set ? 2 : 1;
    }
    if (s->keyrev < 0) {
        s->keyrev = s->device_type == TI_DMSC_DEV_TYPE_HS_SE ? 1 : 0;
    }
    if (s->keyrev > s->keycnt) {
        error_setg(errp, "ti-dmsc: keyrev %d above keycnt %d", s->keyrev,
                   s->keycnt);
        return false;
    }
    s->msg_handler[TISCI_MSG_BOARD_CONFIG_SECURITY] = sec_bcfg_msg;
    s->msg_handler[TISCI_MSG_SA2UL_SET_DKEK] = dkek_msg;
    s->msg_handler[TISCI_MSG_SA2UL_RELEASE_DKEK] = dkek_msg;
    s->msg_handler[TISCI_MSG_SA2UL_GET_DKEK] = dkek_msg;
    if (s->soc_data->num_fwls) {        /* the J7 family's firmware */
        s->msg_handler[TISCI_MSG_GET_SOC_UID] = soc_uid_msg;
        s->msg_handler[TISCI_MSG_SEC_HANDOVER] = sec_handover_msg;
    }
    if (s->device_type == TI_DMSC_DEV_TYPE_GP) {
        return true;
    }
    s->msg_handler[TISCI_MSG_READ_OTP_MMR] = otp_read_mmr;
    s->msg_handler[TISCI_MSG_WRITE_OTP_ROW] = otp_write_row;
    s->msg_handler[TISCI_MSG_LOCK_OTP_ROW] = otp_lock_row;
    s->msg_handler[TISCI_MSG_SOFT_LOCK_OTP_WRITE_GLOBAL] = otp_soft_lock;
    s->msg_handler[TISCI_MSG_GET_OTP_ROW_LOCK_STATUS] = otp_lock_status;
    if (s->device_type != TI_DMSC_DEV_TYPE_HS_SE) {
        return true;
    }
    s->msg_handler[TISCI_MSG_READ_SWREV] = otp_read_swrev;
    s->msg_handler[TISCI_MSG_READ_KEYCNT_KEYREV] = otp_read_keyrev;
    s->msg_handler[TISCI_MSG_WRITE_SWREV] = otp_write_swrev;
    s->msg_handler[TISCI_MSG_WRITE_KEYREV] = otp_write_keyrev;
    return true;
}

/*
 * Reset: the soft lock and the DKEK holder go, the board configuration is
 * gone until the ROM's or the stand-in's is back; the MMRs are loaded from
 * the fuse rows unless the reset is a warm one.
 */
void ti_dmsc_otp_reset(TIDmscState *s)
{
    s->otp_soft_lock = false;
    s->dkek_owner = 0;
    if (!s->otp_warm_next) {
        otp_mmr_load(s);
    }
    s->otp_warm_next = false;
    if (!s->kek_set) {
        /* a stand-in KEK, another for another SoC UID (no secret) */
        static const char tag[] = "ti-dmsc stand-in KEK";
        struct iovec iov[2] = {
            { .iov_base = (void *)tag, .iov_len = sizeof(tag) },
            { .iov_base = s->soc_uid, .iov_len = sizeof(s->soc_uid) },
        };
        uint8_t *res = NULL;
        size_t len = 0;

        qcrypto_hash_bytesv(QCRYPTO_HASH_ALGO_SHA256, iov, 2, &res, &len,
                            &error_abort);
        memcpy(s->kek, res, sizeof(s->kek));
        g_free(res);
    }
    sec_bcfg_defaults(s);
    s->sec_bcfg_state = SEC_BCFG_NONE;
    if (s->rom_sec_bcfg) {
        const char *why = sec_bcfg_take(s, s->rom_sec_bcfg,
                                        s->rom_sec_bcfg_len, true);

        if (why) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: the security board "
                          "configuration of the boot image: %s: no security "
                          "service\n", why);
        }
    } else if (s->sec_bcfg_standin) {
        sec_bcfg_standin(s);
    }
}
