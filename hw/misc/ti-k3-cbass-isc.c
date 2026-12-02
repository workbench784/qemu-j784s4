/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 CBASS initiator-side security controls (J784S4 <CBASS>_ISC)
 *
 * Sources: TRM SPRUJ52E 3.2.3 and 3.2.3.1 with Figure 3-3 (split:
 * 3-system-interconnect/3.2-system-interconnect-functional-d/
 * 3.2.3-initiator-side-security-controls/, pages 105-107): an ISC at
 * the initiator attaches a Priv-ID to each transaction (replaced by
 * PRIV_ID unless PASS), forces the secure bit set (SEC = 0xA) or clear
 * (NONSEC) or passes it, sets (PRIV) or clears (NOPRIV) the priv
 * attribute bits or passes them; per region by address (4 KB, 48 bits) or
 * by channel number (CH_MODE), enabled with ENABLE = 0xA, locked by LOCK;
 * the default region (DEF) applies when no region matches; configured by
 * the DMSC only. The registers: the _ISC regions of the register workbook
 * 20250808 sheets 6_MCU_CBASS0, 12_CBASS_AC_NONSAFE0, 14_CBASS_DATADEBUG0,
 * 17_CBASS_HC2_0, 21_CBASS_IPPHY_SAFE0, 22_CBASS_RC0,
 * 226_pulsar0_mem_cbass0, 228_pulsar1_mem_cbass0 and
 * 229_pulsar1_periph_switch_cbass, and region VPAC_DMSC_VPAC_SCRMISC of
 * sheet 248_VPAC0 (VPAC0 and VPAC1: the ISCs of the VISS0, LDC0, MSC and
 * NF masters of each VPAC's SL2 interconnect, TRM 6.7.2.12 Figure 6-49),
 * generated into ti-k3-cbass-isc.c.inc by scripts/ti-k3-cbass-isc-gen.py
 * (74 endpoints, 400 regions, 2074 registers; the script checks that
 * every endpoint has the same layout, resets and access types). The
 * initiators and their default Priv-IDs: appendix 20250628 sheet 003 "ISC
 * and Priv-ID" (sheet 248's resets for the VPAC SL2 masters, which sheet
 * 003 does not list).
 *
 * Registers, per endpoint at its base: region i at +0x20 i, CONTROL +0
 * (NOPRIV 27:26, PRIV 25:24, PASS 21, NONSEC 20, SEC 19:16, PRIV_ID 15:8,
 * DEF 6 R 0, CH_MODE 5, LOCK 4 R/W1TS, ENABLE 3:0; reset PRIV_ID = the
 * default Priv-ID), START_ADDRESS_L +0x10 (R/W, reset 0), START_ADDRESS_H
 * +0x14 (15:0), END_ADDRESS_L +0x18 (31:12 R/W, 11:0 read FFFh),
 * END_ADDRESS_H +0x1C (15:0); then DEF_CONTROL at +0x20 x regions (as
 * CONTROL, DEF 1, CH_MODE 0 and ENABLE Ah read-only). Other offsets
 * inside an endpoint read 0, writes ignored (-d guest_errors); the gaps
 * between endpoints are the catch-all's. A region that would attach one
 * of the special Priv-IDs C0h-C7h, which TRM 3.2.3.1.1 Table 3-1 says no
 * ISC may be given, is stored and logged under -d guest_errors
 * (isc_check_privid()). Access: the firewall 639 region 6 view
 * (0x45800000-0x458FFFFF, TIFS only) stands in front, as on silicon; the
 * model does not check it again.
 *
 * Function: ti_k3_cbass_isc_apply() rewrites the Priv-ID, secure and
 * privilege of an access by a master the model gives a Route ID and
 * whose ISC this is (isc_routes[]: MMCSD0, MMCSD1, USB0 (the xHC's ring,
 * context and event DMA; its transfer data keeps QEMU's unspecified
 * attributes), SA2_UL0 (its security-context fetch, CTXCACH_EXT_DMA),
 * the MCU R5F and MAIN
 * R5F cores' CPU ports and their PBDG ports (R5FSS0's through
 * CBASS_IPPHY_SAFE0, R5FSS1/2's through PULSAR1); and by Route ID the masters of CBASS_AC_NONSAFE0,
 * appendix 20250628 sheets 003 and 008: VPAC0/1 LDC0_M_MST, DSS0 DMA and
 * FBDC, the GPU's read and write ports, CODEC0/1's four ports each). The
 * machine's catch-all (null-error loggers) and firewalls take the
 * master's attributes through it (ti_j784s4_unmod_who()); the MemTxAttrs
 * the target itself receives are not rewritten (no target in the model
 * reads a Priv-ID, and secure is read only by the GIC, which no DMA
 * master here writes). A decode error of a CBASS_AC_NONSAFE0 master, the
 * ones without an ISC too (VPAC0/1 DATA_MST_0/1, DMPAC0 DATA_MST), is
 * captured by CBASS_AC_NONSAFE0_ERR (ti_k3_cbass_isc_entry_err()). Of
 * the AC masters only the VPAC0/1 LDC0_M_MST reads issue with their Route
 * ID (ti-j784s4-vpac-ldc.c ldc_fetch(), "ldc-requester-id"); the DSS, GPU,
 * codecs and the VPAC's UTC DMA have none, so those rows wait for one. The
 * endpoints without an issuing master (those other AC ones, PCIe, USB,
 * UFS, SA2_UL, the debugger, the GIC's own memory port, the VPACs' SL2
 * masters: the VPAC's SL2 and its accelerators are not modelled) are
 * stored and read back, logged once per endpoint under -d unimp on the
 * first changing write.
 *
 * Copyright (c) 2026 Vectorfield
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-cbass-isc.h"

#include "ti-k3-cbass-isc.c.inc"

#define CTL_NOPRIV_SHIFT    26
#define CTL_PRIV_SHIFT      24
#define CTL_PASS            (1u << 21)
#define CTL_NONSEC          (1u << 20)
#define CTL_SEC_SHIFT       16
#define CTL_PRIVID_SHIFT    8
#define CTL_DEF             (1u << 6)
#define CTL_CH_MODE         (1u << 5)
#define CTL_LOCK            (1u << 4)
#define CTL_ENABLE_MASK     0xfu
#define CTL_RW              0x0f3fff2fu     /* the R/W fields */
#define DEF_RW              0x0f3fff00u
#define DEF_FIXED           (CTL_DEF | 0xa) /* DEF 1, ENABLE Ah */
#define W_CONTROL           0
#define W_START_L           4
#define W_START_H           5
#define W_END_L             6
#define W_END_H             7

static const char *const cbass_names[TI_K3_CBASS_ISC_NUM] = {
    [TI_K3_CBASS_ISC_MCU_CBASS0] = "MCU_CBASS0_ERR",
    [TI_K3_CBASS_ISC_AC_NONSAFE0] = "CBASS_AC_NONSAFE0_ERR",
    [TI_K3_CBASS_ISC_DATADEBUG0] = "CBASS_DATADEBUG0_ERR",
    [TI_K3_CBASS_ISC_HC2_0] = "CBASS_HC2_0_ERR",
    [TI_K3_CBASS_ISC_IPPHY_SAFE0] = "CBASS_IPPHY_SAFE0_ERR",
    [TI_K3_CBASS_ISC_RC0] = "CBASS_RC0_ERR",
    [TI_K3_CBASS_ISC_PULSAR0_MEM] = "PULSAR0_MEM_CBASS0_ERR",
    [TI_K3_CBASS_ISC_PULSAR1_MEM] = "PULSAR1_MEM_CBASS0_ERR",
    [TI_K3_CBASS_ISC_PULSAR1_PERIPH] = "PULSAR1_PERIPH_SWITCH_CBASS0_ERR",
    [TI_K3_CBASS_ISC_VPAC_SCRM] = "VPAC_SCRM (no _ERR logger modelled)",
};

/* The link property of each CBASS's null-error logger */
static const char *const err_props[TI_K3_CBASS_ISC_NUM] = {
    [TI_K3_CBASS_ISC_MCU_CBASS0] = "err-mcu-cbass0",
    [TI_K3_CBASS_ISC_AC_NONSAFE0] = "err-ac-nonsafe0",
    [TI_K3_CBASS_ISC_DATADEBUG0] = "err-datadebug0",
    [TI_K3_CBASS_ISC_HC2_0] = "err-hc2-0",
    [TI_K3_CBASS_ISC_IPPHY_SAFE0] = "err-ipphy-safe0",
    [TI_K3_CBASS_ISC_RC0] = "err-rc0",
    [TI_K3_CBASS_ISC_PULSAR0_MEM] = "err-pulsar0-mem",
    [TI_K3_CBASS_ISC_PULSAR1_MEM] = "err-pulsar1-mem",
    [TI_K3_CBASS_ISC_PULSAR1_PERIPH] = "err-pulsar1-periph",
    [TI_K3_CBASS_ISC_VPAC_SCRM] = "err-vpac-scrm",
};

/*
 * The masters the model gives a Route ID (hw/arm/ti-j784s4-routeid.c.inc)
 * and the ISC each issues through: the appendix's ISC and Priv-ID sheet
 * (003) names the initiator and interface of each ISC base, the Route ID
 * sheet (008) the Route ID of each interface. @entry: the master's
 * decode (null) errors are captured by its ISC's CBASS, or by @cbass for a
 * master with no ISC (@base 0) (see ti_k3_cbass_isc_entry_err()).
 * @unissued: no device model issues with this Route ID yet.
 */
#define ISC_AC TI_K3_CBASS_ISC_AC_NONSAFE0
static const struct {
    uint16_t routeid;
    uint64_t base;
    bool entry;
    int cbass;
    bool unissued;
} isc_routes[] = {
    { 256, 0x4589b400, true },  /* MMCSD0 EMMCSS_WR, CBASS_HC2_0 */
    { 257, 0x4589b800, true },  /* MMCSD0 EMMCSS_RD */
    { 258, 0x45882c00, true },  /* MMCSD1 EMMCSDSS_WR, CBASS_RC0 */
    { 259, 0x45882800, true },  /* MMCSD1 EMMCSDSS_RD */
    { 304, 0x4589a000, true },  /* USB0 MSTR0 (xHC DMA), CBASS_HC2_0 */
    { 305, 0x4589a400, true },  /* USB0 MSTW0 */
    { 300, 0x4589bc00, true },  /* SA2_UL0 CTXCACH_EXT_DMA (sc fetch) */
    { 4077, 0x45810000, false }, /* MCU_R5FSS0 CPU0_RMST, MCU_CBASS0 */
    { 4076, 0x45810400, false }, /* CPU0_WMST */
    { 4078, 0x45810800, false }, /* CPU0_PMST */
    { 4073, 0x45811000, false }, /* CPU1_RMST */
    { 4072, 0x45811400, false }, /* CPU1_WMST */
    { 4079, 0x45811800, false }, /* CPU1_PMST */
    /* MAIN R5F VBUSM peripheral ports (ti_k3_cbass_isc_r5f_port()) */
    { 522, 0x45878000, false },  /* R5FSS0 PBDG_RMST0, CBASS_IPPHY_SAFE0 */
    { 523, 0x45878400, false },  /* R5FSS0 PBDG_WMST0 */
    { 530, 0x45878800, false },  /* R5FSS0 PBDG_RMST1 */
    { 531, 0x45878c00, false },  /* R5FSS0 PBDG_WMST1 */
    { 538, 0x458ca000, false },  /* R5FSS1 PBDG_RMST0, pulsar1_periph_sw */
    { 539, 0x458ca400, false },  /* R5FSS1 PBDG_WMST0 */
    { 546, 0x458ca800, false },  /* R5FSS1 PBDG_RMST1 */
    { 547, 0x458cac00, false },  /* R5FSS1 PBDG_WMST1 */
    { 554, 0x458cb000, false },  /* R5FSS2 PBDG_RMST0, pulsar1_periph_sw */
    { 555, 0x458cb400, false },  /* R5FSS2 PBDG_WMST0 */
    { 556, 0x458cb800, false },  /* R5FSS2 PBDG_RMST1 */
    { 557, 0x458cbc00, false },  /* R5FSS2 PBDG_WMST1 */
    { 2688, 0x458c8000, false }, /* R5FSS0 CPU0_RMST, pulsar0_mem_cbass0 */
    { 2689, 0x458c8400, false }, /* R5FSS0 CPU0_WMST */
    { 2690, 0x458c8800, false }, /* R5FSS0 CPU1_RMST */
    { 2691, 0x458c8c00, false }, /* R5FSS0 CPU1_WMST */
    { 2692, 0x458d8000, false }, /* R5FSS1 CPU0_RMST, pulsar1_mem_cbass0 */
    { 2693, 0x458d8400, false },
    { 2694, 0x458d8800, false },
    { 2695, 0x458d8c00, false },
    { 2696, 0x458d9000, false }, /* R5FSS2 CPU0_RMST, pulsar1_mem_cbass0 */
    { 2697, 0x458d9400, false },
    { 2698, 0x458d9800, false },
    { 2699, 0x458d9c00, false },
    /*
     * CBASS_AC_NONSAFE0 (ISC_AC; 008 "Which CBASS it is connected to"; the
     * ISC base of each interface from 003)
     */
    { 2560, 0x458c1c00, true, ISC_AC, false }, /* VPAC0 LDC0_M_MST */
    { 2564, 0, true, ISC_AC, true },          /* VPAC0 DATA_MST_0 */
    { 2566, 0, true, ISC_AC, true },          /* VPAC0 DATA_MST_1 */
    { 2568, 0, true, ISC_AC, true },          /* DMPAC0 DATA_MST */
    { 2570, 0x458c2800, true, ISC_AC, false }, /* VPAC1 LDC0_M_MST */
    { 2572, 0, true, ISC_AC, true },          /* VPAC1 DATA_MST_0 */
    { 2574, 0, true, ISC_AC, true },          /* VPAC1 DATA_MST_1 */
    { 2576, 0x458c0c00, true, ISC_AC, true }, /* CODEC0 SEC_M_VBUSM_R */
    { 2577, 0x458c1000, true, ISC_AC, true }, /* CODEC0 SEC_M_VBUSM_W */
    { 2578, 0x458c3400, true, ISC_AC, true }, /* CODEC0 PRI_M_VBUSM_R */
    { 2579, 0x458c3800, true, ISC_AC, true }, /* CODEC0 PRI_M_VBUSM_W */
    { 2580, 0x458c3c00, true, ISC_AC, true }, /* CODEC1 SEC_M_VBUSM_R */
    { 2581, 0x458c4000, true, ISC_AC, true }, /* CODEC1 SEC_M_VBUSM_W */
    { 2582, 0x458c4400, true, ISC_AC, true }, /* CODEC1 PRI_M_VBUSM_R */
    { 2583, 0x458c4800, true, ISC_AC, true }, /* CODEC1 PRI_M_VBUSM_W */
    { 2592, 0x458c2000, true, ISC_AC, true }, /* DSS0 DSS_INST0_VBUSM_DMA */
    { 2593, 0x458c2400, true, ISC_AC, true }, /* DSS0 DSS_INST0_VBUSM_FBDC */
    { 2601, 0x458c5000, true, ISC_AC, true }, /* gpu_bxs464_wrap0 R_SYNC */
    { 2602, 0x458c5800, true, ISC_AC, true }, /* gpu_bxs464_wrap0 W_SYNC */
};
#undef ISC_AC

/*
 * The MAIN R5F cores' Route IDs: main memory port CPUc_RMST/WMST
 * (R5FSSk: 2688 + 4k + 2c, write one more) and VBUSM peripheral port
 * PBDG_RMSTc/WMSTc (appendix 008-route-id.csv), in the same order.
 */
static const uint16_t r5f_pbdg_routes[12] = {
    522, 523, 530, 531,     /* R5FSS0 */
    538, 539, 546, 547,     /* R5FSS1 */
    554, 555, 556, 557,     /* R5FSS2 */
};

/* HW-VERIFY(bus): MAIN R5FSS1 and R5FSS2 use the VBUSM peripheral port window TI gives for R5FSS0 (0x02000000-0x03FFFFFF, enabled at reset, normal and virtual port alike), and every access of a core into it (read or write, any size, privileged or not) leaves on that core's PBDG_RMSTc/WMSTc with its Route ID and through its PBDG ISC (R5FSS0: CBASS_IPPHY_SAFE0; R5FSS1/2: pulsar1_periph_switch_cbass0), every other non-TCM access on CPUc_RMST/WMST; the window is fixed (a core cannot move or disable it from CP15 in the model); TI: TRM SPRUJ52E 6.3.2.3.1 (the 32-bit VBUSM PRMST/PWMST pair "for peripheral access", enabled at reset), 6.3.2.9 ("every transaction that does not directly address a TCM or a peripheral interface comes over the main memory interface") and Table 6-17 "R5FSS0 Special Features" (VBUSM normal/virtual peripheral port base 0x0200_0000, 32 MB); silent on R5FSS1/2 and on PRMST/PWMST being the appendix's PBDG ports; check: on the EVM from MAIN R5FSS1 core 0 (Linux remoteproc firmware), with TIFS-privileged JTAG set 0x458CA480 (PBDG_WMST0 DEF_CONTROL) to 0x00005A00 and a firewall region over I2C0 (0x02000000) allowing only Priv-ID 0x5A: the model is right if the core's write to 0x02000024 passes and a write with 0x458D8480 (CPU0_WMST DEF_CONTROL) changed instead does not */
uint16_t ti_k3_cbass_isc_r5f_port(uint16_t routeid, uint64_t addr)
{
    if (routeid >= 2688 && routeid < 2688 + ARRAY_SIZE(r5f_pbdg_routes) &&
        addr >= 0x02000000 && addr <= 0x03ffffff) {
        return r5f_pbdg_routes[routeid - 2688];
    }
    return routeid;
}

static int isc_route_slot(uint16_t routeid)
{
    for (int i = 0; i < ARRAY_SIZE(isc_routes); i++) {
        if (isc_routes[i].routeid == routeid) {
            return i;
        }
    }
    return -1;
}

static int isc_endpoint_at(uint64_t base)
{
    for (int i = 0; i < ti_k3_cbass_isc_num_endpoints; i++) {
        if (ti_k3_cbass_isc_endpoints[i].base == base) {
            return i;
        }
    }
    return -1;
}

int ti_k3_cbass_isc_of_route(uint16_t routeid)
{
    int r = isc_route_slot(routeid);

    return r < 0 ? -1 : isc_endpoint_at(isc_routes[r].base);
}

static bool isc_has_master(int ep)
{
    for (int i = 0; i < ARRAY_SIZE(isc_routes); i++) {
        if (isc_routes[i].base == ti_k3_cbass_isc_endpoints[ep].base &&
            !isc_routes[i].unissued) {
            return true;
        }
    }
    return false;
}

static uint32_t *isc_region(TIK3CbassIsc *s, int ep, uint32_t r)
{
    return &s->regs[s->first[ep] + 8 * r];
}

/*
 * The region of endpoint @ep that applies to @addr: the lowest-numbered
 * enabled address-mode region holding it, else the default region.
 */
/* HW-VERIFY(bus): when several enabled ISC regions of one initiator hold the address, the lowest-numbered one applies; a region in channel mode (CH_MODE 1) never matches a transaction of the modelled masters (eMMC SDMA, R5F cores: no channel number); in address mode START_ADDRESS_L bits 11:0 are ignored (the region starts on its 4 KB page); TI: TRM SPRUJ52E 3.2.3.1 and Figure 3-3 give the fields (4 KB resolution, "lower 12-bits valid in case of channel number") and the default region "used when all other regions do not match", silent on overlapping regions and on which channel an R5F or eMMC access carries; check: on the EVM from TIFS-privileged code (or a TISCI-trusted host with the ISC writable), program MMCSD0 EMMCSS_WR (0x4589B400) regions 0 and 1 over the same 4 KB of MSRAM with PRIV_ID 0x51 and 0x52, ENABLE 0xA, then let U-Boot's mmc read DMA there through a firewall region that allows only Priv-ID 0x51: the model is right if the write passes */
static uint32_t isc_match(TIK3CbassIsc *s, int ep, uint64_t addr)
{
    const TIK3CbassIscEndpoint *e = &ti_k3_cbass_isc_endpoints[ep];

    for (uint32_t r = 0; r < e->regions; r++) {
        const uint32_t *w = isc_region(s, ep, r);
        uint64_t lo, hi;

        if ((w[W_CONTROL] & CTL_ENABLE_MASK) != 0xa ||
            (w[W_CONTROL] & CTL_CH_MODE)) {
            continue;
        }
        lo = ((uint64_t)w[W_START_H] << 32 | w[W_START_L]) & ~0xfffULL;
        hi = (uint64_t)w[W_END_H] << 32 | w[W_END_L];
        if (addr >= lo && addr <= hi) {
            return r;
        }
    }
    return e->regions;
}

/* HW-VERIFY(bus): the ISC's 2-bit PRIV/NOPRIV act on the transaction's priv attribute with a privileged access entering as 01b and a user one as 00b, PRIV ORed in first and NOPRIV cleared after, and the firewalls and null-error loggers then see a privileged access when either bit is set; with SEC 0xA and NONSEC both set, SEC wins; TI: TRM SPRUJ52E Figure 3-3 and the workbook's CONTROL fields ("If each bit is set then the outgoing priv bit is set/cleared", "Do not set both priv and nopriv for the same bit", "Do not set both sec and nonsec") give 2 bits but not their meaning, while firewall PERMISSION and logger DATA2 have one PRIV bit; check: on the EVM set MMCSD0 EMMCSS_WR DEF_CONTROL NOPRIV to 1 (0x04xx804A), make U-Boot's mmc read DMA into a hole and read CBASS_HC2_0_ERR DATA2 (0x02A83034): the model is right if bit 9 (PRIV) is 0; repeat with NOPRIV 2: bit 9 stays 1 */
bool ti_k3_cbass_isc_apply(TIK3CbassIsc *s, uint16_t routeid, uint64_t addr,
                           TIK3CbassIscAttrs *a)
{
    int ep = s ? ti_k3_cbass_isc_of_route(routeid) : -1;
    uint32_t c, p;

    if (ep < 0) {
        return false;
    }
    c = isc_region(s, ep, isc_match(s, ep, addr))[W_CONTROL];
    if (!(c & CTL_PASS)) {
        a->privid = (c >> CTL_PRIVID_SHIFT) & 0xff;
    }
    if (((c >> CTL_SEC_SHIFT) & 0xf) == 0xa) {
        a->secure = true;
    } else if (c & CTL_NONSEC) {
        a->secure = false;
    }
    p = a->priv ? 1 : 0;
    p |= (c >> CTL_PRIV_SHIFT) & 3;
    p &= ~((c >> CTL_NOPRIV_SHIFT) & 3);
    a->priv = p != 0;
    return true;
}

/* HW-VERIFY(bus): a decode (null) error of the eMMC controllers' DMA is captured by the CBASS their ISC sits in (MMCSD0: CBASS_HC2_0_ERR 0x02A83000; MMCSD1: CBASS_RC0_ERR 0x02A8C000), not by MAIN_CBASS0_ERR, because the initiator's own CBASS decodes its address first; TI: TRM SPRUJ52E 3.2.5 ("a transaction does not address any slaves based on the address map") and 3.2.3 (the ISC is hosted where the initiator enters the interconnect) do not say which of the CBASSes on the path decodes; the appendix's ISC sheet puts these ISCs in CBASS_HC2_0 and CBASS_RC0; check: on the EVM, from U-Boot, MMCSD0 SDMA of one block to the hole 0x800 (mmc read 0x800 0 1), then read ERR_INTR_RAW_STAT of 0x02A83050 and 0x00B00050: the model is right if 0x02A83050 reads 1 and 0x00B00050 reads 0, and 0x02A83034 (DATA2) bits 27:16 read 0x100 */
/* HW-VERIFY(bus): a decode (null) error of a CBASS_AC_NONSAFE0 master (Route IDs 2560-2583, 2592-2593, 2601-2602: VPAC0/1, DMPAC0, CODEC0/1, DSS0, GPU) is captured by CBASS_AC_NONSAFE0_ERR (0x02A85000, SPI 761), not by MAIN_CBASS0_ERR, and one of a master without an ISC (VPAC DATA_MST_0/1, DMPAC0 DATA_MST) carries Priv-ID 0; TI: the appendix Route ID sheet (008) names CBASS_AC_NONSAFE0 as the CBASS each of these is connected to, TRM SPRUJ52E 3.2.5 does not say which CBASS on the path decodes, and the ISC sheet (003) gives no default Priv-ID for the DATA_MST ports; check: on the EVM run one VPAC0 UTC DRU TR (TI PDK udma_dru_test on the VPAC instance) reading the hole 0x800, then read 0x02A85050 (1 if the model is right), 0x00B00050 (0) and 0x02A85034 (bits 27:16 0xA04 or 0xA06, bits 7:0 the Priv-ID silicon gives) */
TIK3CbassErr *ti_k3_cbass_isc_entry_err(TIK3CbassIsc *s, uint16_t routeid,
                                        const char **name)
{
    int r = isc_route_slot(routeid);
    int ep, c;

    if (!s || r < 0 || !isc_routes[r].entry) {
        return NULL;
    }
    if (isc_routes[r].base) {
        ep = isc_endpoint_at(isc_routes[r].base);
        if (ep < 0) {
            return NULL;
        }
        c = ti_k3_cbass_isc_endpoints[ep].cbass;
    } else {
        c = isc_routes[r].cbass;
    }
    *name = cbass_names[c];
    return s->err[c];
}

static uint64_t isc_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3CbassIscPort *p = opaque;
    TIK3CbassIsc *s = p->s;
    const TIK3CbassIscEndpoint *e = &ti_k3_cbass_isc_endpoints[p->ep];
    uint32_t r = off / 0x20, w = (off / 4) & 7;

    if ((r < e->regions && w != W_CONTROL && w < W_START_L) ||
        (r == e->regions && w != W_CONTROL)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                      HWADDR_PRIx "\n", e->name, off);
        return 0;
    }
    return isc_region(s, p->ep, r)[w];
}

/*
 * TRM SPRUJ52E 3.2.3.1.1 Table 3-1: the special Priv-IDs (DMA reserved
 * C0h; system reserved C1h, C2h, C4h, C6h, C7h; wild card C3h; block C5h)
 * "must not be assigned to any ISC". The workbook gives PRIV_ID as R/W, so
 * the value is stored; a CONTROL @v that would attach one (PASS 0, and
 * the default region or ENABLE Ah) is a guest error.
 */
static void isc_check_privid(const TIK3CbassIscEndpoint *e, uint32_t r,
                             bool def, uint32_t v)
{
    uint32_t id = (v >> CTL_PRIVID_SHIFT) & 0xff;

    if (id < 0xc0 || id > 0xc7 || (v & CTL_PASS) ||
        (!def && (v & CTL_ENABLE_MASK) != 0xa)) {
        return;
    }
    if (def) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: region DEF attaches Priv-ID "
                      "0x%x, a special Priv-ID no ISC may be given "
                      "(TRM Table 3-1)\n", e->name, id);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: region %u attaches Priv-ID "
                      "0x%x, a special Priv-ID no ISC may be given "
                      "(TRM Table 3-1)\n", e->name, r, id);
    }
}

/* HW-VERIFY(bus): an ISC region's LOCK, once set, freezes that region's CONTROL, START_ADDRESS_L/H and END_ADDRESS_L/H until a reset (a write that sets LOCK still applies its other fields), and the default region's LOCK freezes DEF_CONTROL; TI: the workbook gives LOCK as R/W1TS, "Lock region. Once set the region values cannot be modified", silent on which registers count as the region's values and on the write that sets it; check: on the EVM from TIFS, write 0x0000B31A to 0x4589B400 (MMCSD0 EMMCSS_WR region 0, LOCK and ENABLE), then 0x0000B200 to it and 0x1000 to 0x4589B410: the model is right if they read back 0x0000B31A and 0 */
static void isc_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIK3CbassIscPort *p = opaque;
    TIK3CbassIsc *s = p->s;
    const TIK3CbassIscEndpoint *e = &ti_k3_cbass_isc_endpoints[p->ep];
    uint32_t r = off / 0x20, w = (off / 4) & 7;
    uint32_t *reg, old, v;
    bool def = r == e->regions;

    if ((!def && w != W_CONTROL && w < W_START_L) ||
        (def && w != W_CONTROL)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of reserved offset 0x%"
                      HWADDR_PRIx " (0x%" PRIx64 ")\n", e->name, off, val);
        return;
    }
    reg = isc_region(s, p->ep, r);
    if (reg[W_CONTROL] & CTL_LOCK) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: region %s locked, write of 0x%"
                      PRIx64 " at 0x%" HWADDR_PRIx " ignored\n", e->name,
                      def ? "DEF" : "n", val, off);
        return;
    }
    old = reg[w];
    switch (w) {
    case W_CONTROL:
        v = def ? (val & DEF_RW) | DEF_FIXED : val & CTL_RW;
        v |= val & CTL_LOCK;
        isc_check_privid(e, r, def, v);
        break;
    case W_START_L:
        v = val;
        break;
    case W_END_L:
        v = (val & ~0xfffu) | 0xfff;
        break;
    default:    /* START_H, END_H */
        v = val & 0xffff;
        break;
    }
    reg[w] = v;
    if (v != old && !s->logged[p->ep] && !isc_has_master(p->ep)) {
        s->logged[p->ep] = true;
        qemu_log_mask(LOG_UNIMP, "%s: ISC settings stored; no modelled "
                      "master issues through this ISC\n", e->name);
    }
}

static const MemoryRegionOps isc_ops = {
    .read = isc_read,
    .write = isc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void isc_reset_hold(Object *obj, ResetType type)
{
    TIK3CbassIsc *s = TI_K3_CBASS_ISC(obj);

    memset(s->regs, 0, s->nregs * sizeof(uint32_t));
    for (int i = 0; i < ti_k3_cbass_isc_num_endpoints; i++) {
        const TIK3CbassIscEndpoint *e = &ti_k3_cbass_isc_endpoints[i];

        for (uint32_t r = 0; r < e->regions; r++) {
            uint32_t *w = isc_region(s, i, r);

            w[W_CONTROL] = (uint32_t)e->privid << CTL_PRIVID_SHIFT;
            w[W_END_L] = 0xfff;
        }
        isc_region(s, i, e->regions)[W_CONTROL] =
            (uint32_t)e->privid << CTL_PRIVID_SHIFT | DEF_FIXED;
    }
}

static void isc_realize(DeviceState *dev, Error **errp)
{
    TIK3CbassIsc *s = TI_K3_CBASS_ISC(dev);
    int n = ti_k3_cbass_isc_num_endpoints;

    s->first = g_new0(uint32_t, n);
    s->iomem = g_new0(MemoryRegion, n);
    s->ports = g_new0(TIK3CbassIscPort, n);
    s->logged = g_new0(bool, n);
    s->nregs = 0;
    for (int i = 0; i < n; i++) {
        s->first[i] = s->nregs;
        s->nregs += 8 * (ti_k3_cbass_isc_endpoints[i].regions + 1);
    }
    s->regs = g_new0(uint32_t, s->nregs);
    for (int i = 0; i < n; i++) {
        const TIK3CbassIscEndpoint *e = &ti_k3_cbass_isc_endpoints[i];

        s->ports[i].s = s;
        s->ports[i].ep = i;
        memory_region_init_io(&s->iomem[i], OBJECT(dev), &isc_ops,
                              &s->ports[i], e->name, 0x20 * e->regions + 4);
    }
}

static const VMStateDescription vmstate_isc = {
    .name = TYPE_TI_K3_CBASS_ISC,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(nregs, TIK3CbassIsc),
        VMSTATE_VARRAY_UINT32(regs, TIK3CbassIsc, nregs, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_END_OF_LIST()
    },
};

static void isc_init(Object *obj)
{
    TIK3CbassIsc *s = TI_K3_CBASS_ISC(obj);

    for (int i = 0; i < TI_K3_CBASS_ISC_NUM; i++) {
        object_property_add_link(obj, err_props[i], TYPE_TI_K3_CBASS_ERR,
                                 (Object **)&s->err[i],
                                 qdev_prop_allow_set_link_before_realize,
                                 OBJ_PROP_LINK_STRONG);
    }
}

static void isc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = isc_realize;
    dc->vmsd = &vmstate_isc;
    rc->phases.hold = isc_reset_hold;
}

static const TypeInfo isc_info = {
    .name = TYPE_TI_K3_CBASS_ISC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3CbassIsc),
    .instance_init = isc_init,
    .class_init = isc_class_init,
};

static void isc_register_types(void)
{
    type_register_static(&isc_info);
}

type_init(isc_register_types)
