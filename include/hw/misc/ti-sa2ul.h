/*
 * TI SA2UL / SA3UL security accelerator: the engine enable registers and,
 * with a UDMAP, the crypto engines as TI's Linux drives them
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The model is in hw/misc/ti-sa2ul.c (what it models and from what);
 * its TRNG is the separate ti-sa2ul-trng device.
 */

#ifndef HW_MISC_TI_SA2UL_H
#define HW_MISC_TI_SA2UL_H

#include "hw/core/sysbus.h"
#include "hw/dma/ti-k3-psil.h"
#include "qom/object.h"

#define TYPE_TI_SA2UL "ti-sa2ul"
OBJECT_DECLARE_SIMPLE_TYPE(TISa2ulState, TI_SA2UL)

/* MMRS 4 KiB + MMRA 512 B (TRM SPRUJ52E Tables 2-1/2-2; dtb reg 0x1200) */
#define TI_SA2UL_MMR_SIZE           0x1200

#define TI_SA2UL_ENGINE_STATUS      0x0008
#define TI_SA2UL_ENGINE_ENABLE      0x1000

/* ENGINE_ENABLE_CONTROL bits (TI's Linux sa2ul.h SA_EEC_*) */
#define TI_SA2UL_EEC_ENCSS_EN       (1u << 0)
#define TI_SA2UL_EEC_AUTHSS_EN      (1u << 1)
#define TI_SA2UL_EEC_TRNG_EN        (1u << 3)
#define TI_SA2UL_EEC_PKA_EN         (1u << 4)
#define TI_SA2UL_EEC_CTXCACH_EN     (1u << 7)
#define TI_SA2UL_EEC_CPPI_IN_EN     (1u << 9)
#define TI_SA2UL_EEC_CPPI_OUT_EN    (1u << 11)
#define TI_SA2UL_EEC_MASK           (TI_SA2UL_EEC_ENCSS_EN | \
                                     TI_SA2UL_EEC_AUTHSS_EN | \
                                     TI_SA2UL_EEC_TRNG_EN | \
                                     TI_SA2UL_EEC_PKA_EN | \
                                     TI_SA2UL_EEC_CTXCACH_EN | \
                                     TI_SA2UL_EEC_CPPI_IN_EN | \
                                     TI_SA2UL_EEC_CPPI_OUT_EN)
#define TI_SA2UL_EEC_PORTS          (TI_SA2UL_EEC_CPPI_IN_EN | \
                                     TI_SA2UL_EEC_CPPI_OUT_EN)

struct TISa2ulState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    /* properties; no "udmap": registers only (the MCU SA3UL) */
    TIK3UdmapState *udmap;
    uint32_t tx_thread;     /* first PSI-L destination thread */
    uint32_t tx_count;
    uint32_t rx_thread;     /* first PSI-L source thread */
    uint32_t rx_count;
    uint16_t route_id;      /* Route ID of the context fetches */

    /* guest-visible state */
    uint32_t enable;        /* ENGINE_ENABLE_CONTROL */

    /* not migrated: logging only */
    bool sc_err_logged;
};

/*
 * ti-sa2ul-sha.c: SHA-1 (@sha256 false) or SHA-256 resumed from @state
 * (5 or 8 words) after @done bytes already compressed, over @data/@len,
 * padded for a total of @done + @len bytes; the digest (20 or 32 bytes)
 * into @digest. For HMAC's inner and outer hash from the stored states.
 */
#define TI_SA2UL_SHA1_WORDS     5
#define TI_SA2UL_SHA256_WORDS   8
void ti_sa2ul_sha_resume(bool sha256, const uint32_t *state, uint64_t done,
                         const uint8_t *data, size_t len, uint8_t *digest);

#endif /* HW_MISC_TI_SA2UL_H */
