/*
 * TI DMSC model: secure boot authentication (PROC_AUTH_BOOT_IMAGE)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * On an HS device TIFS authenticates every image TI's R5 and A72 SPLs
 * load: U-Boot's ti_secure_image_post_process() (ti-u-boot 11.02.18
 * arch/arm/mach-k3/security.c l.72-133) sends TISCI_MSG_PROC_AUTH_BOOT_IMAGE
 * 0xc120 with the address of an X.509 certificate followed by the image
 * (drivers/firmware/ti_sci.c l.2084-2122), hangs on a NAK ("Authentication
 * failed!") and on an ACK takes the returned size, keeping its own image
 * pointer: the payload must then start where the certificate did.
 *
 * Checks, in this order (TISCI 11.02.15 "Authentication", sec_cert_format):
 * the certificate parses (hw/misc/ti-k3-cert.c), asks for no decryption
 * (.4: not supported), it keeps to TI's documented profile (RSA-4096,
 * PKCS#1 v1.5, SHA-512; property "auth-strict", default on), its signature
 * verifies with its own key, on HS-SE
 * the SHA-512 of that key equals the active key's hash ("smpkh", "bmpkh"
 * at key revision 2: ti_dmsc_active_pkh()) (HS-FS: any key passes, U-Boot
 * doc/board/ti/k3.rst l.118-124), swrv (.3, absent: 0) >= "swrev-sysfw",
 * and the .34 hash over imageSize bytes after the certificate. Then .35
 * load: authInPlace (low byte) 2 moves the payload to the certificate's
 * start, 1 leaves it in place, 0 copies it to destAddr; the answer gives
 * the image's address and size. .33 boot: the processor's boot vector and
 * config flags are set as by SET_CONFIG from the requesting host
 * (ti_dmsc_proc_cert_boot()); .37 firewall is traced only (no firewall
 * enforcement yet).
 * PROC_REPLAY_CERT 0xc402 (LPM resume): the same checks, nothing moved.
 * The certificate and image are read from the requester's view, secure,
 * and only from RAM (or ROM) there; an authInPlace 0 copy goes only to RAM
 * in that view: anything else (MMIO, unmapped, ROM for the copy) NAKs.
 * Real TIFS checks the destination against firewalls and ownership; we
 * only keep the DMSC from reading or writing device registers.
 * On GP nothing is registered: PROC_AUTH_BOOT keeps its "no handler" NAK.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/cutils.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "hw/misc/ti-dmsc-navss.h"
#include "hw/misc/ti-k3-cert.h"
#include "hw/misc/ti-dmsc-proc.h"
#include "trace.h"

#define AUTH_CERT_MAX   (64 * KiB)
#define AUTH_IMAGE_MAX  (128 * MiB)

typedef struct QEMU_PACKED TisciAuthReq {
    TISciMsgHdr hdr;
    uint32_t cert_addr_low;
    uint32_t cert_addr_high;
} TisciAuthReq;

typedef struct QEMU_PACKED TisciAuthResp {
    TISciMsgHdr hdr;
    uint32_t image_addr_low;
    uint32_t image_addr_high;
    uint32_t image_size;
} TisciAuthResp;

static const char *auth_msg_name(uint16_t type)
{
    return type == TISCI_MSG_PROC_REPLAY_CERT ? "PROC_REPLAY_CERT"
                                              : "PROC_AUTH_BOOT_IMAGE";
}

/* NAK, with a guest-error line naming the check. */
static void auth_fail(TIDmscClient *client, TISciMsgHdr *hdr, uint64_t addr,
                      const char *check, const char *why)
{
    trace_dmsc_auth_check(check, why);
    qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: %s from host %u, certificate "
                  "at 0x%" PRIx64 ": %s: %s\n", auth_msg_name(hdr->type),
                  hdr->host, addr, check, why);
    ti_dmsc_answer(client, hdr, check);
}

static void auth_fail_err(TIDmscClient *client, TISciMsgHdr *hdr,
                          uint64_t addr, const char *check, Error *err)
{
    auth_fail(client, hdr, addr, check, error_get_pretty(err));
    error_free(err);
}

/*
 * True when [addr, addr + len) is RAM in @as (for a write: writable RAM,
 * not ROM), checked piece by piece through every region it spans.
 */
static bool auth_range_is_ram(AddressSpace *as, uint64_t addr, uint64_t len,
                              bool is_write, MemTxAttrs attrs)
{
    if (addr + len < addr) {
        return false;
    }
    RCU_READ_LOCK_GUARD();
    while (len) {
        hwaddr xlat, l = len;
        MemoryRegion *mr = address_space_translate(as, addr, &xlat, &l,
                                                   is_write, attrs);

        if (!memory_region_is_ram(mr) || (is_write && mr->readonly) || !l) {
            return false;
        }
        addr += l;
        len -= l;
    }
    return true;
}

/* Length of the DER SEQUENCE at @p (tag and length included), 0: none. */
static size_t auth_der_len(const uint8_t *p)
{
    size_t n = 0;

    if (p[0] != 0x30) {
        return 0;
    }
    if (p[1] < 0x80) {
        return 2 + p[1];
    }
    if (p[1] < 0x81 || p[1] > 0x83) {
        return 0;
    }
    for (int i = 0; i < (p[1] & 0x7f); i++) {
        n = (n << 8) | p[2 + i];
    }
    return 2 + (p[1] & 0x7f) + n;
}

static void ti_dmsc_auth_boot(TIDmscClient *client, TISciMsgHdr *hdr,
                              uint16_t thread_id, const uint32_t *words,
                              size_t nwords)
{
    TIDmscState *s = client->dmsc;
    bool replay = hdr->type == TISCI_MSG_PROC_REPLAY_CERT;
    AddressSpace *as = (client->sp == s->sec_proxy_mcu && s->auth_mem_mcu)
                       ? &s->auth_as_mcu : &address_space_memory;
    MemTxAttrs attrs = { .secure = 1 };
    g_autofree uint8_t *cbuf = NULL;
    g_autofree uint8_t *img = NULL;
    TisciAuthResp resp = { .hdr = *hdr };
    TiK3Cert cert;
    Error *err = NULL;
    uint8_t head[8], h[64];
    uint64_t addr, out, size;
    size_t clen;
    uint32_t swrv, mode;

    if (nwords * sizeof(uint32_t) < sizeof(TisciAuthReq)) {
        auth_fail(client, hdr, 0, "request", "too short");
        return;
    }
    addr = (uint32_t)ldl_le_p(&words[2]) |
           ((uint64_t)(uint32_t)ldl_le_p(&words[3]) << 32);
    trace_dmsc_auth_request(auth_msg_name(hdr->type), hdr->host, addr,
                            s->device_type);

    if (!auth_range_is_ram(as, addr, sizeof(head), false, attrs)) {
        auth_fail(client, hdr, addr, "certificate", "address is not RAM");
        return;
    }
    if (address_space_read(as, addr, attrs, head, sizeof(head)) != MEMTX_OK) {
        auth_fail(client, hdr, addr, "certificate", "address not readable");
        return;
    }
    clen = auth_der_len(head);
    if (clen < 16 || clen > AUTH_CERT_MAX) {
        auth_fail(client, hdr, addr, "certificate",
                  "no X.509 certificate (DER SEQUENCE up to 64 KiB) there");
        return;
    }
    if (!auth_range_is_ram(as, addr, clen, false, attrs)) {
        auth_fail(client, hdr, addr, "certificate", "address is not RAM");
        return;
    }
    cbuf = g_malloc(clen);
    if (address_space_read(as, addr, attrs, cbuf, clen) != MEMTX_OK) {
        auth_fail(client, hdr, addr, "certificate", "address not readable");
        return;
    }
    if (ti_k3_cert_parse(cbuf, clen, &cert, &err) < 0) {
        auth_fail_err(client, hdr, addr, "certificate", err);
        return;
    }
    if (cert.present & (TI_K3_EXT_ENCRYPTION | TI_K3_EXT_EXT_ENC_INFO)) {
        auth_fail(client, hdr, addr, "encryption",
                  "the certificate asks for decryption (.4), not supported");
        return;
    }
    if (s->auth_strict && ti_k3_cert_check_strict(&cert, &err) < 0) {
        auth_fail_err(client, hdr, addr, "algorithm", err);
        return;
    }
    if (ti_k3_cert_verify_sig(&cert, NULL, &err) < 0) {
        auth_fail_err(client, hdr, addr, "signature", err);
        return;
    }
    trace_dmsc_auth_check("signature", "verified with the certificate's key");
    if (s->device_type == TI_DMSC_DEV_TYPE_HS_SE) {
        const uint8_t *pkh;
        const char *fuse;

        /* HW-VERIFY(boot): the OTP key hash SMPKH (and BMPKH) is the SHA-512 of the DER RSAPublicKey (modulus and exponent only), not of the whole SubjectPublicKeyInfo (machine property smpkh-format=rsapublickey, the default); TI: TISCI 12.02.03 Key Writer page: "The SMPK Hash and the BMPK Hash are computed using SHA-512 Algorithm to hash the corresponding public keys in DER format"; which DER structure is not said, nor in the TRM; check: with the public key that was fused on an HS-SE board (a public value, no secret): compute `openssl rsa -pubin -in smpk_pub.pem -RSAPublicKey_out -outform DER | sha512sum` and `openssl rsa -pubin -in smpk_pub.pem -outform DER | sha512sum`, and compare with the SMPKH the OTP keywriter logged when fusing (or that TI's keywriter certificate tool computed): the first matching means the default is right, the second means smpkh-format=spki */
        if (ti_k3_cert_key_hash(&cert, s->smpkh_spki, h, &err) < 0) {
            auth_fail_err(client, hdr, addr, "key hash", err);
            return;
        }
        pkh = ti_dmsc_active_pkh(s, &fuse);
        if (!pkh || memcmp(h, pkh, sizeof(h))) {
            g_autofree char *why = g_strdup_printf(
                pkh ? "SHA-512 of the certificate's key is not %s" :
                      "key revision 2 and no %s fused", fuse);

            auth_fail(client, hdr, addr, "key hash", why);
            return;
        }
        trace_dmsc_auth_check("key hash", pkh == s->smpkh ? "matches smpkh" :
                                                            "matches bmpkh");
    }
    /* HW-VERIFY(boot): TIFS treats a certificate with no software revision extension (OID 1.3.6.1.4.1.294.1.3) as swrv 0 in PROC_AUTH_BOOT, so it is refused when the fused SWREV is 1 or more; TI: TRM SPRUJ52E 4.5.5 names the sw_rev extension and its field; what the firmware does when the extension is absent is not stated (inferred); check: on an HS-FS or HS-SE board: sign a small test image with a certificate that has no .3 extension and pass it to TISCI_MSG_PROC_AUTH_BOOT_IMAGE (0xC120), e.g. as a FIT image loaded by TI's U-Boot SPL: "Authentication failed!" (NAK) with a fused SWREV >= 1 means the model is right; "Authentication passed" means absence is accepted */
    swrv = (cert.present & TI_K3_EXT_SWRV) ? cert.swrv : 0;
    if (swrv < s->swrev_sysfw) {
        g_autofree char *why = g_strdup_printf("swrv %u below swrev-sysfw %u",
                                               swrv, s->swrev_sysfw);
        auth_fail(client, hdr, addr, "swrv", why);
        return;
    }
    trace_dmsc_auth_check("swrv", "not below swrev-sysfw");
    if (!(cert.present & TI_K3_EXT_INTEGRITY)) {
        auth_fail(client, hdr, addr, "integrity", "no .34 extension");
        return;
    }
    size = cert.integrity.image_size;
    if (size > AUTH_IMAGE_MAX) {
        auth_fail(client, hdr, addr, "integrity", "imageSize over 128 MiB");
        return;
    }
    if (!auth_range_is_ram(as, addr + clen, size, false, attrs)) {
        auth_fail(client, hdr, addr, "integrity", "image is not in RAM");
        return;
    }
    img = g_malloc(size ? size : 1);
    if (address_space_read(as, addr + clen, attrs, img, size) != MEMTX_OK) {
        auth_fail(client, hdr, addr, "integrity", "image not readable");
        return;
    }
    if (ti_k3_cert_check_hash(&cert, -1, img, size, &err) < 0) {
        auth_fail_err(client, hdr, addr, "integrity", err);
        return;
    }
    trace_dmsc_auth_check("integrity", "SHA matches");

    if (cert.present & TI_K3_EXT_BOOT) {
        trace_dmsc_auth_boot(cert.boot.proc_id, cert.boot.flags_set,
                             cert.boot.flags_clr, cert.boot.reset_vec);
    }
    for (uint32_t i = 0; (cert.present & TI_K3_EXT_FIREWALL) &&
                         i < cert.firewall.num_config &&
                         i < TI_K3_CERT_MAX_FWL; i++) {
        trace_dmsc_auth_firewall(i, cert.firewall.entry[i].fwl_id,
                                 cert.firewall.entry[i].region,
                                 cert.firewall.entry[i].start,
                                 cert.firewall.entry[i].end);
    }

    /*
     * The .35 Load extension's auth_type low byte (TISCI sec_cert_format
     * 12.02.03, read 2026-11-29): 0 "Binary is copied to load address", 1
     * "In place operation. Binary is not moved", 2 moved to "the location
     * where the certificate started", other "invalid operation". The page
     * marks Load mandatory for Processor Boot images and does not say what
     * the firmware does without it: in place here, a choice.
     */
    /* HW-VERIFY(boot): PROC_AUTH_BOOT on a certificate with no load extension (OID 1.3.6.1.4.1.294.1.35) authenticates the image in place: the answer's address is right behind the certificate and nothing is moved; TI: TISCI 12.02.03 sec_cert_format marks the Load extension mandatory for Processor Boot images and gives auth_type 0, 1, 2; what the firmware does without the extension is not stated (a choice); check: on an HS-FS board: build a test certificate without the .35 extension over a small payload, send TISCI_MSG_PROC_AUTH_BOOT_IMAGE (0xC120) with its address (U-Boot's ti_secure_image_post_process() path with a hand-built image, or a small Sciclient test) and look at ACK or NAK and at image_addr in the response: ACK with image_addr = certificate address + certificate length means the model is right */
    mode = (cert.present & TI_K3_EXT_LOAD) ? cert.load.auth_in_place & 0xff
                                           : 1;
    switch (mode) {
    case 0:
        /* HW-VERIFY(boot): PROC_AUTH_BOOT with authInPlace 0 (copy to destAddr) answers image_addr = destAddr and image_size = the full imageSize; TI: TISCI 12.02.03 sec_cert_format says only "Binary is copied to load address" for auth_type 0; the response's size is not stated, and TI U-Boot arch/arm/mach-k3/security.c l.112-117 notes the size "may be 0 when the authentication process has moved the image" (inferred); check: on an HS-FS board: sign a payload with a .35 extension of destAddr in DDR and authInPlace 0, send TISCI_MSG_PROC_AUTH_BOOT_IMAGE (0xC120) and print the response's image_addr_low/high and image_size (U-Boot's ti_sci debug output, or a Sciclient test): destAddr and the payload's size mean the model is right, size 0 means TIFS reports a moved image so */
        out = cert.load.dest_addr;
        break;
    case 1:
        out = addr + clen;
        break;
    case 2:
        out = addr;
        break;
    default:
        auth_fail(client, hdr, addr, "load", "authInPlace not 0, 1 or 2");
        return;
    }
    if (!replay && out != addr + clen &&
        !auth_range_is_ram(as, out, size, true, attrs)) {
        auth_fail(client, hdr, addr, "load", "destination is not RAM");
        return;
    }
    if (!replay && out != addr + clen &&
        address_space_write(as, out, attrs, img, size) != MEMTX_OK) {
        auth_fail(client, hdr, addr, "load", "destination not writable");
        return;
    }
    /* .33: the processor's boot vector and config flags, as SET_CONFIG */
    if (!replay && (cert.present & TI_K3_EXT_BOOT) &&
        !ti_dmsc_proc_cert_boot(s, hdr->host, cert.boot.proc_id,
                                cert.boot.reset_vec, cert.boot.flags_set,
                                cert.boot.flags_clr)) {
        auth_fail(client, hdr, addr, "boot",
                  "the processor's configuration was refused");
        return;
    }
    trace_dmsc_auth_load(auth_msg_name(hdr->type), mode, out, size);
    resp.image_addr_low = out;
    resp.image_addr_high = out >> 32;
    resp.image_size = size;
    ti_dmsc_answer_msg(client, &resp, sizeof(resp));
}

bool ti_dmsc_auth_register(TIDmscState *s, Error **errp)
{
    if (s->device_type > TI_DMSC_DEV_TYPE_HS_SE) {
        error_setg(errp, "ti-dmsc: device-type %u not 0 (GP), 1 (HS-FS) "
                   "or 2 (HS-SE)", s->device_type);
        return false;
    }
    if (s->smpkh_hex) {
        if (strlen(s->smpkh_hex) != 128) {
            error_setg(errp, "ti-dmsc: smpkh needs 128 hex digits (SHA-512)");
            return false;
        }
        for (int i = 0; i < 64; i++) {
            char b[3] = { s->smpkh_hex[2 * i], s->smpkh_hex[2 * i + 1], 0 };

            if (!g_ascii_isxdigit(b[0]) || !g_ascii_isxdigit(b[1])) {
                error_setg(errp, "ti-dmsc: smpkh: not a hex digit");
                return false;
            }
            s->smpkh[i] = strtoul(b, NULL, 16);
        }
        s->smpkh_set = true;
    }
    if (s->device_type == TI_DMSC_DEV_TYPE_GP) {
        return true;
    }
    if (s->device_type == TI_DMSC_DEV_TYPE_HS_SE && !s->smpkh_set) {
        error_setg(errp, "ti-dmsc: device-type HS-SE needs smpkh");
        return false;
    }
    if (s->auth_mem_mcu) {
        address_space_init(&s->auth_as_mcu, s->auth_mem_mcu,
                           "ti-dmsc-auth-mcu");
    }
    s->msg_handler[TISCI_MSG_PROC_AUTH_BOOT_IMAGE] = ti_dmsc_auth_boot;
    s->msg_handler[TISCI_MSG_PROC_REPLAY_CERT] = ti_dmsc_auth_boot;
    return true;
}
