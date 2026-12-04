/*
 * TI K3 CPSW address lookup engine (ALE): the register file, the table
 * and the forwarding decision, free of QOM so a unit test can run it
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project. Register offsets and resets: TI's register
 * spreadsheet J784S4_Registers_Public_20250808.xlsx, sheet 69 (CPSW1 and
 * MCU_CPSW0, ALE at CPSW_NU + 0x1e000), for the TRM SPRUJ52E; the ALE's
 * function: TRM §12.2.1.2.6.1 (MCU_CPSW0 ALE). The table entry layout,
 * the control bits, the NU switch's separate unknown-VLAN registers and
 * its VLAN entry layout (the multicast masks as indices into MSK_MUX0-7):
 * TI's ti-linux-kernel 11.02.18 drivers/net/ethernet/ti/cpsw_ale.c (read
 * as a reference, nothing copied), which is what TI's 6.12.57 kernel
 * writes.
 *
 * Measured (sheet 69): MOD_VER 0x00293904, STATUS 0x00000140, MSK_MUX0 3,
 * everything else 0 (they are the caller's reset properties, so CPSW9G
 * can differ).
 *
 * Modelled
 * --------
 * - TBLCTL/TBLW0-2 table read and write; CONTROL.CLEAR_TABLE clears the
 *   table and self-clears, AGE_OUT_NOW self-clears (sheet 69 ALE_CONTROL:
 *   CLEAR_TABLE "is cleared" when the clear completes, AGE_OUT_NOW "is
 *   cleared when the age out process has completed").
 * - Forwarding of one frame: ALE disabled drops (sheet 69 ALE_CONTROL
 *   ENABLE_ALE "0 - Drop all packets"; TRM §12.2.1 "All packets are
 *   dropped when the ENABLE bit is cleared"); BYPASS sends everything
 *   an Ethernet port receives to the host, the host's own frames are
 *   looked up as in normal mode; an ingress port not in forward state
 *   drops; VLAN from the 802.1Q tag or the ingress PORT_VLAN; with
 *   VLAN_AWARE the VLAN entry's member list and multicast masks (NU
 *   layout: MSK_MUX[index]; CPSW9G layout: masks in the entry),
 *   unknown VLANs through UVLAN_MEMBER/URCAST/RMCAST; unicast by the
 *   address entry's port (blocked drops), unknown unicast flooded to the
 *   VLAN members with the host only if P0_UNI_FLOOD; multicast by the
 *   address entry's port mask and the registered mask, else the
 *   unregistered mask; MACONLY ports reach the host only; a MACONLY
 *   port with MACONLY_CAF sends every frame it receives to the host with
 *   no lookup (register sheets 70/71, ALE_PORTCTL0 bit 13: "transfer all
 *   received good frames to the host"; Linux's promiscuous mode in
 *   multi-MAC mode, so a bridge gets frames of a VLAN no entry knows);
 *   egress ports not in forward state are removed.
 * - THREADMAPDEF, read by the CPSW for the RX flow (flow offset + thread).
 *
 * - Switching (TRM §12.2.1.2.6.1.11-12, the ingress, lookup, egress and
 *   learning pseudo code; what TI's switchdev writes: am65-cpsw-nuss.c
 *   l.3466-3558, am65-cpsw-switchdev.c): learning of the source address
 *   (group bit cleared) into the first free entry, VLAN_ADDR with the
 *   VID when VLAN_AWARE (ADDR with VLAN_NOLEARN), ageable and touched
 *   (TRM table 12-115), unless the port is below LEARN or NOLEARN, or the
 *   VLAN is unknown with UVLAN_MEMBER 0; a found entry is touched and,
 *   on another port, moved unless SECURE, BLOCK or NO_SA_UPDATE; a full
 *   table learns nothing (logged once). Dropped frames learn too (TRM:
 *   learning runs beside forwarding). Ageing: AGE_OUT_NOW runs one pass
 *   (untouched ageable entries freed, touched ones made untouched); the
 *   CPSW runs the same pass every AGING_TIMER period (its timer).
 *   Port states: DISABLE drops and learns nothing; BLOCK and LEARN pass
 *   only frames whose entry's forward state test allows it (multicast
 *   MCAST_FWD_STATE 1 = blocking/learning/forwarding, 2 = learning or
 *   forwarding, 0/3 = forwarding; unicast BLOCK+SECURE = supervisory);
 *   egress ports must forward, a supervisory frame's only not be
 *   disabled. Super multicast entries use their port mask without VLAN
 *   masks; BLOCK alone drops on source or destination match; a SECURE
 *   (also BLOCK+SECURE) source address arriving on another port drops;
 *   SA = DA drops. Known unicast in a VLAN is masked by the member list.
 *   Egress VLAN (ti_k3_cpsw_ale_egress(), external ports only): with
 *   VLAN_AWARE the VLAN entry's force-untagged mask (bit 24, both
 *   layouts; UVLAN_UNTAG for unknown VLANs) strips the tag, other ports
 *   send it tagged (the ingress PORT_VLAN's PRI and VID added to an
 *   untagged frame); without VLAN_AWARE frames leave as they came.
 * - Policers: POLICE* at 0x100-0x12c when STATUS 15:8 is not 0 (8 per
 *   unit: CPSW2G 8, CPSW9G 96): the entry registers 0x100-0x11c, stored
 *   and read back through POLICETBLCTL (bit 31 write, else read; index
 *   2:0 on CPSW2G, 6:0 on CPSW9G: sheets 69 and 70 POL_TBL_IDX), POLICECTL
 *   kept. POLICETESTCTL keeps POL_TEST_IDX (same width); its bits 31-28
 *   (POL_CLRALL_HIT/REDHIT/YELLOWHIT, POL_CLRSEL_ALL) clear the hit bits
 *   and self-clear. POLICEHSTAT is read-only (sheets 69/70): the hit bits
 *   of the POL_TEST_IDX entry. Classification (ale_police()): port,
 *   priority (an untagged IP frame's DSCP priority when the port's
 *   DSCP_IPVx_EN is set, set by the caller in dscp_pri), DA/SA entry,
 *   OUI entry (ONU) and inner VLAN entry matches; hit, RED and
 *   YELLOW hit bits; THREADMAPCTL/VAL per classifier (the highest
 *   matching entry with THREAD_EN gives the RX thread). Policing with
 *   POLICING_EN: the PIR/CIR counters of POLICECFG6/7 on the ALE clock,
 *   the colour, RED_DROP_EN, YELLOW_DROP_EN with YELLOWTHRESH, POLMCHMODE
 *   for frames that match nothing. Outer VLAN, EtherType and IP
 *   address matches are not modelled (such an entry never matches,
 *   LOG_UNIMP; see ale_pol_match() for why), nor PRIORITY_THREAD_EN and
 *   MAC_ONLY_DEF_DIS (stored). FAST_LUT (9G) is stored: no modelled
 *   match reads past the first 32 bytes, so it changes nothing. STAT_DIAG
 *   is counted by the CPSW (ti-k3-cpsw.c cpsw_ale_lookup()).
 *
 * Since the independent tests (2026-11-29; TRM SPRUJ52E 12.2.2.3.6.1,
 * sheets 70/71; the functions below carry TI's lines): the ingress
 * process in TI's order with authorization mode, DROP_UN_TAGGED, the VLAN
 * ingress check, UPD_STATIC, UVLAN_NO_LEARN and NO_LEARN_MASK, priority-
 * tagged frames (ENABLE_VID0_MODE), multicast ranges (IGNMBITS), the
 * security drops, the rate limits, trunks, mirroring, OAM loopback, OUI
 * deny or accept, EtherType / IP / outer VLAN classifier matches, the
 * egress operation of a classifier, the registers' write masks.
 *
 * Not modelled
 * ------------
 * UPD_BW_CTRL (table update rate), FAST_LUT's lookup time, MULTIHOST
 * (stored), IPv6 extension headers for the next-header limit (the first
 * next header is compared), the tag towards the host
 * (frames reach the host as they came in, a model choice that keeps
 * mac-only mode as before). TI's texts differ: TRM SPRUJ52E 12.2.1
 * Figure 12-72 process (4), "Transmit VLAN processing is the same for
 * both the host port and the external Ethernet ports" (12.2.1.2.6.4.1),
 * and 12.2.1.2.6.1.1: "Packets with errors that are forwarded to the host
 * have no VLAN untagging", against the VLAN entry's FORCE_UNTAGGED_EGRESS
 * "removed on egress (except on port 0)" (12.2.1.2.6.1.9.7); searched in
 * TRM 12.2 (grep "port 0", untag) and register sheets 69/70. TI's Linux
 * 11.02.18 am65-cpsw-nuss.c l.1059-1061 puts the host port in VLAN 0's
 * untag mask and reads no VLAN from RX descriptors (no CTAG_RX), so its
 * untagged and VLAN-0 traffic is the same under either reading (ours).
 * Priority-tagged (VID 0) frames are not handled as untagged.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "hw/net/ti-k3-cpsw-ale.h"

/* Entry fields: start bit and width (as Linux's cpsw_ale.c). */
#define ALE_TYPE_START      60
#define ALE_TYPE_BITS       2
#define ALE_VLAN_ID_START   48
#define ALE_VLAN_ID_BITS    12
#define ALE_BLOCKED_BIT     65
#define ALE_PORT_FIELD      66
#define ALE_SECURE_BIT      64
#define ALE_SUPER_BIT       65      /* multicast entries */
#define ALE_UCAST_TYPE_START 62     /* unicast; multicast: MCAST_FWD_STATE */
#define ALE_VLAN_UNTAG_START 24     /* force-untagged mask, both layouts */
#define ALE_TRUNK_BIT       74      /* unicast entries, CPSW9G layout */
#define ALE_IGNMBITS_BIT    64      /* multicast entries, CPSW9G layout */

uint32_t ti_k3_cpsw_ale_get_field(const uint32_t *entry, unsigned start,
                                  unsigned bits)
{
    uint32_t v = 0;

    for (unsigned i = 0; i < bits; i++) {
        unsigned b = start + i;

        if (entry[b / 32] & (1u << (b % 32))) {
            v |= 1u << i;
        }
    }
    return v;
}

void ti_k3_cpsw_ale_set_field(uint32_t *entry, unsigned start, unsigned bits,
                              uint32_t value)
{
    for (unsigned i = 0; i < bits; i++) {
        unsigned b = start + i;

        if (value & (1u << i)) {
            entry[b / 32] |= 1u << (b % 32);
        } else {
            entry[b / 32] &= ~(1u << (b % 32));
        }
    }
}

static unsigned ale_port_num_bits(const TIK3CpswAle *ale)
{
    unsigned bits = 0;

    while ((1u << bits) < ale->num_ports) {
        bits++;
    }
    return bits;
}

static uint32_t ale_all_ports(const TIK3CpswAle *ale)
{
    return (1u << ale->num_ports) - 1;
}

static uint32_t ale_type(const uint32_t *e)
{
    return ti_k3_cpsw_ale_get_field(e, ALE_TYPE_START, ALE_TYPE_BITS);
}

static uint32_t ale_vid(const uint32_t *e)
{
    return ti_k3_cpsw_ale_get_field(e, ALE_VLAN_ID_START, ALE_VLAN_ID_BITS);
}

static uint64_t ale_entry_addr(const uint32_t *e)
{
    return ((uint64_t)(e[1] & 0xffff) << 32) | e[0];
}

static uint64_t mac_to_u64(const uint8_t *mac)
{
    uint64_t v = 0;

    for (int i = 0; i < 6; i++) {
        v = (v << 8) | mac[i];
    }
    return v;
}

void ti_k3_cpsw_ale_init(TIK3CpswAle *ale, uint32_t num_entries,
                         uint32_t num_ports, bool nu_vlan,
                         uint32_t mod_ver, uint32_t status)
{
    assert(num_entries && num_entries <= TI_K3_ALE_MAX_ENTRIES);
    assert(num_ports >= 2 && num_ports <= TI_K3_ALE_MAX_PORTS);
    memset(ale, 0, sizeof(*ale));
    ale->num_entries = num_entries;
    ale->num_ports = num_ports;
    ale->nu_vlan = nu_vlan;
    ale->mod_ver = mod_ver;
    ale->status = status;
    ale->num_policers = MIN(((status >> 8) & 0xff) * 8,
                            TI_K3_ALE_MAX_POLICERS);
    ti_k3_cpsw_ale_reset(ale);
}

void ti_k3_cpsw_ale_reset(TIK3CpswAle *ale)
{
    ale->control = 0;
    ale->ctrl2 = 0;
    ale->prescale = 0;
    ale->aging_ctrl = 0;
    ale->nxt_hdr = 0;
    ale->tblctl = 0;
    memset(ale->tblw, 0, sizeof(ale->tblw));
    memset(ale->portctl, 0, sizeof(ale->portctl));
    ale->uvlan_member = 0;
    ale->uvlan_urcast = 0;
    ale->uvlan_rmcast = 0;
    ale->uvlan_untag = 0;
    ale->oam_lb_ctrl = 0;
    memset(ale->msk_mux, 0, sizeof(ale->msk_mux));
    ale->msk_mux[0] = 3;        /* sheet 69 */
    ale->egressop = 0;
    ale->thread_def = 0;
    ale->thread_ctl = 0;
    ale->thread_val = 0;
    memset(ale->pol_regs, 0, sizeof(ale->pol_regs));
    ale->pol_tblctl = 0;
    ale->pol_ctl = 0;
    ale->pol_test_ctl = 0;
    ale->pol_hit = 0;
    memset(ale->pol_thread, 0, sizeof(ale->pol_thread));
    memset(ale->pol_hits, 0, sizeof(ale->pol_hits));
    memset(ale->pol_pir, 0, sizeof(ale->pol_pir));
    memset(ale->pol_cir, 0, sizeof(ale->pol_cir));
    memset(ale->pol_time, 0, sizeof(ale->pol_time));
    ale->pol_yellow = 0;
    ale->fast_lut = 0;
    ale->stat_diag = 0;
    memset(ale->pol_egress, 0, sizeof(ale->pol_egress));
    ale->rl_pulse = UINT64_MAX;
    memset(ale->rl_bc, 0, sizeof(ale->rl_bc));
    memset(ale->rl_mc, 0, sizeof(ale->rl_mc));
    ale->dscp_pri = -1;
    memset(ale->policer, 0, sizeof(ale->policer));
    memset(ale->table, 0, sizeof(ale->table));
}

static bool ale_pol_present(const TIK3CpswAle *ale, uint32_t offset)
{
    return ale->num_policers && offset >= TI_K3_ALE_POL_ENTRY0 &&
           offset <= TI_K3_ALE_POL_HIT_STATUS;
}

/*
 * The width of POL_TBL_IDX and POL_TEST_IDX: 2:0 for 8 policers (sheet 69,
 * CPSW2G), 6:0 for 96 (sheet 70, CPSW9G). Linux masks the index to 4:0
 * (cpsw_ale.c ALE_POLICER_TBL_INDEX_MASK).
 */
static uint32_t ale_pol_idx_mask(const TIK3CpswAle *ale)
{
    return pow2ceil(ale->num_policers) - 1;
}

/*
 * POLICETBLCTL: bit 31 writes the entry registers into the indexed entry,
 * else the entry is read into them.
 */
static void ale_pol_tblctl_write(TIK3CpswAle *ale, uint32_t val)
{
    uint32_t idx = val & ale_pol_idx_mask(ale);

    if (idx >= ale->num_policers) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpsw-ale: POLICETBLCTL index "
                      "%u beyond the %u policers, ignored\n", idx,
                      ale->num_policers);
        return;
    }
    ale->pol_tblctl = idx;
    if (val & (1u << 31)) {
        memcpy(ale->policer[idx], ale->pol_regs, sizeof(ale->pol_regs));
        ale->pol_egress[idx] = ale->egressop;
        /* a model reading: a written entry's counters restart at 0 */
        ale->pol_pir[idx] = 0;
        ale->pol_cir[idx] = 0;
        ale->pol_time[idx] = ale->now_ns;
    } else {
        memcpy(ale->pol_regs, ale->policer[idx], sizeof(ale->pol_regs));
        ale->egressop = ale->pol_egress[idx];
    }
}

bool ti_k3_cpsw_ale_read(TIK3CpswAle *ale, uint32_t offset, uint32_t *val)
{
    if (offset >= TI_K3_ALE_PORTCTL0 &&
        offset < TI_K3_ALE_PORTCTL0 + 4 * ale->num_ports) {
        *val = ale->portctl[(offset - TI_K3_ALE_PORTCTL0) / 4];
        return true;
    }
    if (offset >= TI_K3_ALE_MSK_MUX0 &&
        offset < TI_K3_ALE_MSK_MUX0 + 4 * TI_K3_ALE_MSK_MUX_NUM) {
        *val = ale->msk_mux[(offset - TI_K3_ALE_MSK_MUX0) / 4];
        return true;
    }
    if (ale_pol_present(ale, offset)) {
        switch (offset) {
        case TI_K3_ALE_POL_TBLCTL:
            *val = ale->pol_tblctl;
            break;
        case TI_K3_ALE_POL_CTL:
            *val = ale->pol_ctl;
            break;
        case TI_K3_ALE_POL_TEST_CTL:
            *val = ale->pol_test_ctl;
            break;
        case TI_K3_ALE_POL_HIT_STATUS:
            *val = ale->pol_hits[ale->pol_test_ctl & ale_pol_idx_mask(ale)];
            break;
        default:
            *val = ale->pol_regs[(offset - TI_K3_ALE_POL_ENTRY0) / 4];
        }
        return true;
    }
    switch (offset) {
    case TI_K3_ALE_MOD_VER:
        *val = ale->mod_ver;
        break;
    case TI_K3_ALE_STATUS:
        *val = ale->status;
        break;
    case TI_K3_ALE_CONTROL:
        *val = ale->control;
        break;
    case TI_K3_ALE_CTRL2:
        *val = ale->ctrl2;
        break;
    case TI_K3_ALE_PRESCALE:
        *val = ale->prescale;
        break;
    case TI_K3_ALE_AGING_CTRL:
        *val = ale->aging_ctrl;
        break;
    case TI_K3_ALE_NXT_HDR:
        *val = ale->nxt_hdr;
        break;
    case TI_K3_ALE_TBLCTL:
        *val = ale->tblctl;
        break;
    case TI_K3_ALE_TBLW2:
        *val = ale->tblw[2];
        break;
    case TI_K3_ALE_TBLW1:
        *val = ale->tblw[1];
        break;
    case TI_K3_ALE_TBLW0:
        *val = ale->tblw[0];
        break;
    case TI_K3_ALE_UVLAN_MEMBER:
        *val = ale->uvlan_member;
        break;
    case TI_K3_ALE_UVLAN_URCAST:
        *val = ale->uvlan_urcast;
        break;
    case TI_K3_ALE_UVLAN_RMCAST:
        *val = ale->uvlan_rmcast;
        break;
    case TI_K3_ALE_UVLAN_UNTAG:
        *val = ale->uvlan_untag;
        break;
    case TI_K3_ALE_FAST_LUT:
        if (ale->num_ports <= 2) {
            return false;       /* sheet 69 (CPSW2G) has no FAST_LUT */
        }
        *val = ale->fast_lut;
        break;
    case TI_K3_ALE_STAT_DIAG:
        *val = ale->stat_diag;
        break;
    case TI_K3_ALE_OAM_LB_CTRL:
        *val = ale->oam_lb_ctrl;
        break;
    case TI_K3_ALE_EGRESSOP:
        *val = ale->egressop;
        break;
    case TI_K3_ALE_THREADMAPDEF:
        *val = ale->thread_def;
        break;
    case TI_K3_ALE_THREADMAPCTL:
        *val = ale->thread_ctl;
        break;
    case TI_K3_ALE_THREADMAPVAL:
        /* the CLASSINDEX entry's THREAD_EN and THREADVAL (sheet 69) */
        *val = ale->thread_ctl < ale->num_policers ?
               ale->pol_thread[ale->thread_ctl] : ale->thread_val;
        break;
    default:
        *val = 0;
        return false;
    }
    return true;
}

/*
 * TABLEIDX is as wide as the instance's table (sheet 69 ALE_TBLCTL 5:0 on
 * CPSW2G, 64 entries; sheet 70 9:0 on CPSW9G, 1024), so the bits above it
 * are dropped, not the access: TI's CSL (csl_cpsw.c
 * CSL_CPSW_getAleStatusNumAleEntries, used by the Enet LLD's CpswAle_open
 * and CpswAle_getFreeEntry) sizes the table by writing TABLEIDX 3FFh and
 * reading it back plus 1, and expects 64 on CPSW2G.
 */
/* HW-VERIFY(cpsw): an ALE_TBLCTL write with TABLEIDX bits above the table's width uses the low bits (64-entry ALE: index & 3Fh) and reads back so; TI: sheets 69/70 give TABLEIDX 5:0 (CPSW2G) and 9:0 (CPSW9G) with 30:6 and 30:10 reserved, the CSL's comment in CSL_CPSW_getAleStatusNumAleEntries relies on the readback, no text says it outright; check: on the EVM's MCU_CPSW0 write 0x000003FF to ALE_TBLCTL 0x4603E020 and read it: 0x3F expected (0x3FF on CPSW9G at 0x0C03E020) */
static void ale_tblctl_write(TIK3CpswAle *ale, uint32_t val)
{
    uint32_t idx = val & (ale->num_entries > 64 ? 0x3ff : 0x3f);

    if (idx >= ale->num_entries) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpsw-ale: TBLCTL index %u "
                      "beyond the %u entries, ignored\n", idx,
                      ale->num_entries);
        return;
    }
    ale->tblctl = idx;
    if (val & TI_K3_ALE_TBLCTL_WRITE) {
        memcpy(ale->table[idx], ale->tblw, sizeof(ale->tblw));
    } else {
        memcpy(ale->tblw, ale->table[idx], sizeof(ale->tblw));
    }
}

/*
 * The writable bits of a register (sheets 70 and 71: the fields with
 * access R/W; the reserved ones, access NONE, read 0). The port and index
 * fields are as wide as the instance needs: CPSW2G 1 and 6 bits, CPSW9G
 * 4 and 10 (port masks 2 and 9 bits).
 */
static uint32_t ale_wmask(const TIK3CpswAle *ale, uint32_t offset)
{
    bool g9 = ale->num_ports > 2;
    uint32_t pm = ale_all_ports(ale);
    uint32_t im = ale->num_entries > 64 ? 0x3ff : 0x3f;

    if (offset >= TI_K3_ALE_PORTCTL0 &&
        offset < TI_K3_ALE_PORTCTL0 + 4 * ale->num_ports) {
        return 0xffffffbf;
    }
    if (offset > TI_K3_ALE_MSK_MUX0 &&
        offset < TI_K3_ALE_MSK_MUX0 + 4 * TI_K3_ALE_MSK_MUX_NUM) {
        return pm;
    }
    switch (offset) {
    case TI_K3_ALE_CONTROL:
        return g9 ? 0xefefbdff : 0xe1e1bdff;
    case TI_K3_ALE_CTRL2:
        return (g9 ? 0xebf78000 : 0xebf70000) | im;   /* MULTIHOST: 9G */
    case TI_K3_ALE_PRESCALE:
        return 0x000fffff;
    case TI_K3_ALE_AGING_CTRL:
        return 0xc0ffffff;
    case TI_K3_ALE_TBLW2:
        return g9 ? 0x7ff : 0x7f;
    case TI_K3_ALE_UVLAN_MEMBER:
    case TI_K3_ALE_UVLAN_URCAST:
    case TI_K3_ALE_UVLAN_RMCAST:
    case TI_K3_ALE_UVLAN_UNTAG:
    case TI_K3_ALE_OAM_LB_CTRL:
        return pm;
    case TI_K3_ALE_EGRESSOP:
        return 0xfff00000 | pm;
    case TI_K3_ALE_POL_ENTRY0:
        return (g9 ? 0xde0f8000 : 0xc20f8000) | im;
    case TI_K3_ALE_POL_ENTRY0 + 4:
    case TI_K3_ALE_POL_ENTRY0 + 8:
    case TI_K3_ALE_POL_ENTRY0 + 12:
        return 0x80008000 | (im << 16) | im;
    case TI_K3_ALE_POL_ENTRY0 + 16:
        return 0x80000000 | (im << 16);
    case TI_K3_ALE_POL_ENTRY0 + 20:
        return 0;                   /* 0x114: no register in TI's sheets */
    case TI_K3_ALE_POL_CTL:
        return 0xb7f00000;
    case TI_K3_ALE_THREADMAPDEF:
        return 0x803f;
    default:
        return 0xffffffff;
    }
}

bool ti_k3_cpsw_ale_write(TIK3CpswAle *ale, uint32_t offset, uint32_t val)
{
    val &= ale_wmask(ale, offset);
    if (offset >= TI_K3_ALE_PORTCTL0 &&
        offset < TI_K3_ALE_PORTCTL0 + 4 * ale->num_ports) {
        ale->portctl[(offset - TI_K3_ALE_PORTCTL0) / 4] = val;
        return true;
    }
    if (offset == TI_K3_ALE_MSK_MUX0) {
        return true;                /* read-only (sheet 70) */
    }
    if (offset > TI_K3_ALE_MSK_MUX0 &&
        offset < TI_K3_ALE_MSK_MUX0 + 4 * TI_K3_ALE_MSK_MUX_NUM) {
        ale->msk_mux[(offset - TI_K3_ALE_MSK_MUX0) / 4] = val;
        return true;
    }
    if (ale_pol_present(ale, offset)) {
        switch (offset) {
        case TI_K3_ALE_POL_TBLCTL:
            ale_pol_tblctl_write(ale, val);
            break;
        case TI_K3_ALE_POL_CTL:
            ale->pol_ctl = val;
            break;
        case TI_K3_ALE_POL_TEST_CTL:
            /*
             * Bits 31-28 self-clear (sheets 69/70 POLICETESTCTL): CLRALL_
             * HIT/REDHIT/YELLOWHIT clear that hit bit of every entry,
             * CLRSEL_ALL the three of the POL_TEST_IDX entry.
             */
            ale->pol_test_ctl = val & ale_pol_idx_mask(ale);
            for (unsigned i = 0; i < ale->num_policers; i++) {
                ale->pol_hits[i] &= ~(val & 0xe0000000u);
            }
            if ((val & (1u << 28)) &&
                ale->pol_test_ctl < ale->num_policers) {
                ale->pol_hits[ale->pol_test_ctl] = 0;
            }
            break;
        case TI_K3_ALE_POL_HIT_STATUS:
            /* read-only (sheets 69/70): cleared through POLICETESTCTL */
            break;
        default:
            ale->pol_regs[(offset - TI_K3_ALE_POL_ENTRY0) / 4] = val;
        }
        return true;
    }
    switch (offset) {
    case TI_K3_ALE_MOD_VER:
    case TI_K3_ALE_STATUS:
        /* read-only */
        break;
    case TI_K3_ALE_CONTROL:
        if (val & TI_K3_ALE_CTL_CLEAR) {
            memset(ale->table, 0, sizeof(ale->table));
        }
        if (val & TI_K3_ALE_CTL_AGE_OUT_NOW) {
            ti_k3_cpsw_ale_age(ale);
        }
        /* CLEAR_TABLE and AGE_OUT_NOW are commands: done at once */
        ale->control = val & ~(TI_K3_ALE_CTL_CLEAR | TI_K3_ALE_CTL_AGE_OUT_NOW);
        break;
    case TI_K3_ALE_CTRL2:
        ale->ctrl2 = val;
        break;
    case TI_K3_ALE_PRESCALE:
        ale->prescale = val;
        break;
    case TI_K3_ALE_AGING_CTRL:
        ale->aging_ctrl = val;
        break;
    case TI_K3_ALE_NXT_HDR:
        ale->nxt_hdr = val;
        break;
    case TI_K3_ALE_TBLCTL:
        ale_tblctl_write(ale, val);
        break;
    case TI_K3_ALE_TBLW2:
        ale->tblw[2] = val;
        break;
    case TI_K3_ALE_TBLW1:
        ale->tblw[1] = val;
        break;
    case TI_K3_ALE_TBLW0:
        ale->tblw[0] = val;
        break;
    case TI_K3_ALE_UVLAN_MEMBER:
        ale->uvlan_member = val;
        break;
    case TI_K3_ALE_UVLAN_URCAST:
        ale->uvlan_urcast = val;
        break;
    case TI_K3_ALE_UVLAN_RMCAST:
        ale->uvlan_rmcast = val;
        break;
    case TI_K3_ALE_UVLAN_UNTAG:
        ale->uvlan_untag = val;
        break;
    case TI_K3_ALE_FAST_LUT:
        if (ale->num_ports <= 2) {
            return false;
        }
        ale->fast_lut = val & 0x1ff;
        break;
    case TI_K3_ALE_STAT_DIAG:
        /*
         * sheet 70: PBCAST_DIAG 15, PORT_DIAG 11:8, STAT_DIAG 3:0; sheet
         * 69 (CPSW2G): PORT_DIAG is bit 8 only
         */
        ale->stat_diag = val & (ale->num_ports > 2 ? 0x8f0f : 0x810f);
        break;
    case TI_K3_ALE_OAM_LB_CTRL:
        ale->oam_lb_ctrl = val;
        break;
    case TI_K3_ALE_EGRESSOP:
        ale->egressop = val;
        break;
    case TI_K3_ALE_THREADMAPDEF:
        ale->thread_def = val;
        break;
    case TI_K3_ALE_THREADMAPCTL:
        ale->thread_ctl = val & ale_pol_idx_mask(ale); /* CLASSINDEX */
        break;
    case TI_K3_ALE_THREADMAPVAL:
        ale->thread_val = val & 0x803f; /* THREAD_EN 15, THREADVAL 5:0 */
        if (ale->thread_ctl < ale->num_policers) {
            ale->pol_thread[ale->thread_ctl] = ale->thread_val;
        }
        break;
    default:
        return false;
    }
    return true;
}

uint32_t ti_k3_cpsw_ale_default_thread(const TIK3CpswAle *ale)
{
    if (ale->thread_def & TI_K3_ALE_THREAD_DEF_EN) {
        return ale->thread_def & TI_K3_ALE_THREAD_DEF_VAL;
    }
    return 0;
}

/* The VLAN entry for @vid, or NULL. */
static const uint32_t *ale_find_vlan(const TIK3CpswAle *ale, uint32_t vid)
{
    for (uint32_t i = 0; i < ale->num_entries; i++) {
        const uint32_t *e = ale->table[i];

        if (ale_type(e) == TI_K3_ALE_TYPE_VLAN &&
            ale_vid(e) == vid) {
            return e;
        }
    }
    return NULL;
}

/*
 * The address entry for @mac: an ADDR entry (any VLAN), or with
 * VLAN_AWARE a VLAN_ADDR entry of @vid.
 */
static uint32_t *ale_find_addr(TIK3CpswAle *ale, uint64_t mac,
                               uint32_t vid, bool vlan_aware)
{
    for (uint32_t i = 0; i < ale->num_entries; i++) {
        uint32_t *e = ale->table[i];
        uint32_t type = ale_type(e);

        if (type != TI_K3_ALE_TYPE_ADDR && type != TI_K3_ALE_TYPE_VLAN_ADDR) {
            continue;
        }
        /* an OUI entry (unicast type 2, Table 12-152) is no address */
        if (type == TI_K3_ALE_TYPE_ADDR && !(e[1] & (1u << 8)) &&
            ti_k3_cpsw_ale_get_field(e, ALE_UCAST_TYPE_START, 2) ==
            TI_K3_ALE_UCAST_OUI) {
            continue;
        }
        if (ale_entry_addr(e) != mac) {
            continue;
        }
        if (type == TI_K3_ALE_TYPE_VLAN_ADDR && vlan_aware &&
            ale_vid(e) != vid) {
            continue;
        }
        return e;
    }
    return NULL;
}

static uint32_t ale_vlan_member(const TIK3CpswAle *ale, const uint32_t *v)
{
    return ti_k3_cpsw_ale_get_field(v, 0, ale->num_ports);
}

static uint32_t ale_vlan_unreg_mask(const TIK3CpswAle *ale, const uint32_t *v)
{
    if (ale->nu_vlan) {
        return ale->msk_mux[ti_k3_cpsw_ale_get_field(v, 20, 3)];
    }
    return ti_k3_cpsw_ale_get_field(v, 12, ale->num_ports);
}

static uint32_t ale_vlan_reg_mask(const TIK3CpswAle *ale, const uint32_t *v)
{
    if (ale->nu_vlan) {
        return ale->msk_mux[ti_k3_cpsw_ale_get_field(v, 44, 3)];
    }
    return ti_k3_cpsw_ale_get_field(v, 36, ale->num_ports);
}

static unsigned ale_port_state(const TIK3CpswAle *ale, unsigned port)
{
    return ale->portctl[port] & TI_K3_ALE_PORT_STATE_MASK;
}

static bool ale_is_ucast_entry(const uint32_t *e)
{
    /* address bit 40 is the group bit: byte 0 bit 0, entry bit 40 */
    return !(e[1] & (1u << 8));
}

/*
 * The forward state test (TRM §12.2.1.2.6.1.11): the ingress states a
 * multicast entry's MCAST_FWD_STATE allows (Linux names: 0 FWD, 1
 * BLOCK_LEARN_FWD, 2 FWD_LEARN, 3 FWD_2).
 */
static bool ale_mcast_state_ok(unsigned fwd_state, unsigned port_state)
{
    switch (fwd_state) {
    case 1:
        return port_state != TI_K3_ALE_PORT_STATE_DISABLE;
    case 2:
        return port_state >= TI_K3_ALE_PORT_STATE_LEARN;
    default:
        return port_state == TI_K3_ALE_PORT_STATE_FWD;
    }
}

unsigned ti_k3_cpsw_ale_age(TIK3CpswAle *ale)
{
    unsigned freed = 0;

    for (uint32_t i = 0; i < ale->num_entries; i++) {
        uint32_t *e = ale->table[i];
        uint32_t type = ale_type(e), ut;

        if ((type != TI_K3_ALE_TYPE_ADDR &&
             type != TI_K3_ALE_TYPE_VLAN_ADDR) || !ale_is_ucast_entry(e)) {
            continue;
        }
        ut = ti_k3_cpsw_ale_get_field(e, ALE_UCAST_TYPE_START, 2);
        if (ut == TI_K3_ALE_UCAST_UNTOUCHED) {
            memset(e, 0, TI_K3_ALE_ENTRY_WORDS * sizeof(uint32_t));
            freed++;
        } else if (ut == TI_K3_ALE_UCAST_TOUCHED) {
            ti_k3_cpsw_ale_set_field(e, ALE_UCAST_TYPE_START, 2,
                                     TI_K3_ALE_UCAST_UNTOUCHED);
        }
    }
    return freed;
}

/*
 * ALE_AGING_CTRL (sheets 70/71): ALE_AGING_TIMER 23:0 is the time between
 * aging passes in units of 1,000,000 clocks; PRESCALE_1_DISABLE (30) and
 * PRESCALE_2_DISABLE (31) each make that interval 1000 times shorter
 * (both: 1,000,000 times, meant for testing).
 */
uint64_t ti_k3_cpsw_ale_aging_period_ns(const TIK3CpswAle *ale,
                                        uint64_t clock_hz)
{
    uint64_t t = ale->aging_ctrl & 0xffffff;
    uint64_t clocks;

    if (!t || !clock_hz) {
        return 0;
    }
    clocks = t * 1000000ULL;
    if (ale->aging_ctrl & (1u << 30)) {
        clocks /= 1000;
    }
    if (ale->aging_ctrl & (1u << 31)) {
        clocks /= 1000;
    }
    return MAX(muldiv64(clocks, 1000000000u, clock_hz), 1);
}

/* ---- trunks (TRM SPRUJ52E 12.2.2.3.6.1.15; PORTCTL TRUNKEN, TRUNKNUM) ---- */

/* Is @port in a trunk group (CPSW9G layout only)? Its number in *num. */
static bool ale_port_trunk(const TIK3CpswAle *ale, unsigned port,
                           unsigned *num)
{
    if (ale->nu_vlan || !(ale->portctl[port] & TI_K3_ALE_PORT_TRUNKEN)) {
        return false;
    }
    *num = (ale->portctl[port] >> 8) & 3;
    return true;
}

static uint32_t ale_trunk_ports(const TIK3CpswAle *ale, unsigned num)
{
    uint32_t m = 0;
    unsigned n;

    for (unsigned p = 0; p < ale->num_ports; p++) {
        if (ale_port_trunk(ale, p, &n) && n == num) {
            m |= 1u << p;
        }
    }
    return m;
}

/* The ports an address entry stands for: its port, or its trunk's ports. */
static uint32_t ale_entry_ports(const TIK3CpswAle *ale, const uint32_t *e)
{
    unsigned n = ti_k3_cpsw_ale_get_field(e, ALE_PORT_FIELD,
                                          ale_port_num_bits(ale));

    if (!ale->nu_vlan && ti_k3_cpsw_ale_get_field(e, ALE_TRUNK_BIT, 1)) {
        return ale_trunk_ports(ale, n & 3);
    }
    return 1u << n;
}

/* The 3-bit CRC G(X) = 1 + X + X^3 the trunk hash uses (sheet 71 CTRL2). */
static unsigned ale_crc3(unsigned crc, const uint8_t *d, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        for (int b = 7; b >= 0; b--) {
            unsigned in = ((d[i] >> b) & 1) ^ ((crc >> 2) & 1);

            crc = ((crc << 1) & 7) ^ (in ? 3 : 0);
        }
    }
    return crc;
}

/* What the lookup needs of a frame. */
typedef struct AleFrame {
    const uint8_t *f;
    size_t len;
    bool tagged;            /* a C-tag (8100h) first */
    bool stag;              /* an S-tag (88A8h) first */
    bool second_c, second_s;/* the kind of a second tag */
    unsigned pcp;
    uint32_t tag_vid;       /* VID of the first tag */
    uint16_t etype;         /* the type/length after the tags */
    size_t l3;              /* offset after the type/length */
    bool ip4, ip6, frag;
    unsigned proto, ttl;
} AleFrame;

#define ALE_ET_CTAG     0x8100
#define ALE_ET_STAG     0x88a8

static void ale_parse(AleFrame *a, const uint8_t *f, size_t len)
{
    size_t o = 12;
    uint16_t t = (f[12] << 8) | f[13];

    memset(a, 0, sizeof(*a));
    a->f = f;
    a->len = len;
    if ((t == ALE_ET_CTAG || t == ALE_ET_STAG) && len >= 18) {
        a->tagged = t == ALE_ET_CTAG;
        a->stag = t == ALE_ET_STAG;
        a->pcp = f[14] >> 5;
        a->tag_vid = ((f[14] << 8) | f[15]) & 0xfff;
        o = 16;
        t = (f[16] << 8) | f[17];
        if ((t == ALE_ET_CTAG || t == ALE_ET_STAG) && len >= 22) {
            a->second_c = t == ALE_ET_CTAG;
            a->second_s = t == ALE_ET_STAG;
            o = 20;
            t = (f[20] << 8) | f[21];
        }
    }
    a->etype = t;
    a->l3 = o + 2;
    if (t == 0x0800 && len >= a->l3 + 20 && (f[a->l3] >> 4) == 4) {
        a->ip4 = true;
        a->frag = ((f[a->l3 + 6] << 8) | f[a->l3 + 7]) & 0x3fff;
        a->ttl = f[a->l3 + 8];
        a->proto = f[a->l3 + 9];
    } else if (t == 0x86dd && len >= a->l3 + 40 && (f[a->l3] >> 4) == 6) {
        size_t o6 = a->l3 + 40;

        a->ip6 = true;
        a->proto = f[a->l3 + 6];
        a->ttl = f[a->l3 + 7];
        /*
         * HW-VERIFY(cpsw): LMTNXTHDR compares the IPv6 upper-layer protocol: hop-by-hop (0), routing (43), fragment (44), destination options (60) and authentication (51) extension headers in the frame are walked to the next header after them (a chain cut off by the frame's end is compared at the last header read); TI: 12.2.2.3.6.1.5 and 12.2.2.3.6.1.9.8 limit a VLAN to four "IPv6 next headers" (e.g. TCP) without saying whether extension headers are skipped; check: CPSW0 ALE (0x0C03E000) with ALE_CTRL2 DEFLMTNXTHDR (bit 20) and ALE_NXT_HDR (0x0C03E01C) = 6, VLAN-unaware: send an IPv6 TCP frame with a hop-by-hop header (next header 0, then 6) into port 1: forwarded means walked, dropped (STAT_1 ALE NXT_HDR drop 0x0C03A0D8 counts 1) that the first next header is compared
         */
        for (int k = 0; k < 8; k++) {
            unsigned nh = a->proto;
            size_t hl;

            if (nh != 0 && nh != 43 && nh != 44 && nh != 60 && nh != 51) {
                break;
            }
            if (len < o6 + 8) {
                break;
            }
            hl = nh == 44 ? 8 : nh == 51 ? (f[o6 + 1] + 2) * 4u :
                 (f[o6 + 1] + 1) * 8u;
            a->proto = f[o6];
            o6 += hl;
        }
    }
}

/* Is @e an OUI unicast entry (TRM Table 12-152)? */
static bool ale_is_oui(const uint32_t *e)
{
    return ale_type(e) == TI_K3_ALE_TYPE_ADDR && ale_is_ucast_entry(e) &&
           ti_k3_cpsw_ale_get_field(e, ALE_UCAST_TYPE_START, 2) ==
           TI_K3_ALE_UCAST_OUI;
}

/* The index of an OUI entry holding @sa's upper 24 bits, or -1. */
static int ale_find_oui(const TIK3CpswAle *ale, uint64_t sa)
{
    for (uint32_t i = 0; i < ale->num_entries; i++) {
        if (ale_is_oui(ale->table[i]) &&
            (ale_entry_addr(ale->table[i]) >> 24) == (sa >> 24)) {
            return i;
        }
    }
    return -1;
}

/*
 * The multicast (or broadcast) entry for @dst. With IGNMBITS (bit 64; TRM
 * 12.2.2.3.6.1.10.1) the stored address's low bits "0", "01", "011" ...
 * (up to "0111111111") say that 1 .. 10 low bits are ignored. Overlapping
 * entries: "the higher ALE index will be used".
 */
static uint32_t *ale_find_mcast(TIK3CpswAle *ale, uint64_t dst, uint32_t vid,
                                bool vlan_aware)
{
    uint32_t *found = NULL;

    for (uint32_t i = 0; i < ale->num_entries; i++) {
        uint32_t *e = ale->table[i];
        uint32_t type = ale_type(e);
        uint64_t a, ign = 0;

        if ((type != TI_K3_ALE_TYPE_ADDR &&
             type != TI_K3_ALE_TYPE_VLAN_ADDR) || ale_is_ucast_entry(e)) {
            continue;
        }
        if (type == TI_K3_ALE_TYPE_VLAN_ADDR && vlan_aware &&
            ale_vid(e) != vid) {
            continue;
        }
        a = ale_entry_addr(e);
        if (!ale->nu_vlan && ti_k3_cpsw_ale_get_field(e, ALE_IGNMBITS_BIT, 1)) {
            unsigned n = MIN(cto64(a), 9) + 1;

            ign = (1ULL << n) - 1;
        }
        if ((a | ign) == (dst | ign)) {
            found = e;
        }
    }
    return found;
}

/*
 * Learning, updating and touching (TRM 12.2.2.3.6.1.17.4): @sa_entry is
 * the source address's entry found before (or NULL). The caller has
 * checked what stops all three (port state, authorization mode, OAM
 * loopback, DROP_UN_TAGGED, the VLAN ingress check, an unknown VLAN with
 * no members); @no_learn stops only the adding of a new address
 * (UVLAN_NO_LEARN, the VLAN entry's NO_LEARN_MASK).
 */
static void ale_learn(TIK3CpswAle *ale, unsigned src_port, uint64_t sa,
                      uint32_t vid, bool vlan_aware, bool no_learn,
                      uint32_t *sa_entry)
{
    uint32_t pctl = ale->portctl[src_port];
    unsigned pbits = ale_port_num_bits(ale);
    unsigned tnum = 0;
    bool trunk = ale_port_trunk(ale, src_port, &tnum);
    unsigned ident = trunk ? tnum : src_port;
    uint32_t *e;

    if (sa_entry) {
        uint32_t ut = ti_k3_cpsw_ale_get_field(sa_entry,
                                               ALE_UCAST_TYPE_START, 2);
        bool same = ale_entry_ports(ale, sa_entry) & (1u << src_port);

        /* touching: an ageable entry not yet touched */
        if (ut == TI_K3_ALE_UCAST_UNTOUCHED) {
            ti_k3_cpsw_ale_set_field(sa_entry, ALE_UCAST_TYPE_START, 2,
                                     TI_K3_ALE_UCAST_TOUCHED);
        }
        /*
         * updating: not a SECURE or BLOCK entry, not with NO_SA_UPDATE,
         * and a static entry (not ageable) only with UPD_STATIC (sheets
         * 70/71 ALE_CONTROL bit 15)
         */
        if (!same && !(pctl & TI_K3_ALE_PORT_NO_SA_UPDATE) &&
            !ti_k3_cpsw_ale_get_field(sa_entry, ALE_SECURE_BIT, 1) &&
            !ti_k3_cpsw_ale_get_field(sa_entry, ALE_BLOCKED_BIT, 1) &&
            (ut != TI_K3_ALE_UCAST_PERSISTENT ||
             (ale->control & TI_K3_ALE_CTL_UPD_STATIC))) {
            ti_k3_cpsw_ale_set_field(sa_entry, ALE_PORT_FIELD, pbits, ident);
            if (!ale->nu_vlan) {
                ti_k3_cpsw_ale_set_field(sa_entry, ALE_TRUNK_BIT, 1, trunk);
            }
        }
        return;
    }
    if ((pctl & TI_K3_ALE_PORT_NOLEARN) || no_learn) {
        return;
    }
    for (uint32_t i = 0; i < ale->num_entries; i++) {
        e = ale->table[i];
        if (ale_type(e) != TI_K3_ALE_TYPE_FREE) {
            continue;
        }
        memset(e, 0, TI_K3_ALE_ENTRY_WORDS * sizeof(uint32_t));
        e[0] = (uint32_t)sa;
        e[1] = (uint32_t)(sa >> 32) & 0xffff;
        if (vlan_aware && !(ale->control & TI_K3_ALE_CTL_VLAN_NOLEARN)) {
            ti_k3_cpsw_ale_set_field(e, ALE_TYPE_START, ALE_TYPE_BITS,
                                     TI_K3_ALE_TYPE_VLAN_ADDR);
            ti_k3_cpsw_ale_set_field(e, ALE_VLAN_ID_START, ALE_VLAN_ID_BITS,
                                     vid);
        } else {
            ti_k3_cpsw_ale_set_field(e, ALE_TYPE_START, ALE_TYPE_BITS,
                                     TI_K3_ALE_TYPE_ADDR);
        }
        ti_k3_cpsw_ale_set_field(e, ALE_UCAST_TYPE_START, 2,
                                 TI_K3_ALE_UCAST_TOUCHED);
        ti_k3_cpsw_ale_set_field(e, ALE_PORT_FIELD, pbits, ident);
        if (!ale->nu_vlan) {
            ti_k3_cpsw_ale_set_field(e, ALE_TRUNK_BIT, 1, trunk);
        }
        return;
    }
    /* HW-VERIFY(cpsw): when no ALE table entry is free a new source address is not learned and no existing entry (not even an untouched ageable one) is replaced; TI: not established in this pass (the learning pseudo code of TRM 12.2.1.2.6.1.12.4.1 as read here has no table-full rule); check: on the EVM's MCU_CPSW0 (64 entries) with the interface up and ALE ageing off: send frames with 70 different source addresses from the link partner, then read all 64 entries (ALE_TBLCTL 0x4603E020 = index, then ALE_TBLW0-2 at 0x4603E03C, 0x4603E038, 0x4603E034): the first learned addresses still present and the last ones absent means the model is right */
    if (!ale->learn_full_logged) {
        ale->learn_full_logged = true;
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpsw-ale: table full (%u "
                      "entries), source address %012" PRIx64 " not learned "
                      "(logged once)\n", ale->num_entries, sa);
    }
}

/* The table index of @e (an entry pointer of ale->table), -1 for NULL. */
static int ale_index(const TIK3CpswAle *ale, const uint32_t *e)
{
    return e ? (int)((e - &ale->table[0][0]) / TI_K3_ALE_ENTRY_WORDS) : -1;
}

/* What the classifiers match a frame on. */
typedef struct AleKey {
    const AleFrame *a;
    unsigned port;
    unsigned pri;
    int sa_idx, da_idx;
    uint32_t vid;           /* the inner (C-)VLAN ID the frame is in */
    uint64_t sa;
} AleKey;

/* Do the top @bits bits of the @n-byte addresses @x and @y agree? */
static bool ale_prefix_eq(const uint8_t *x, const uint8_t *y, unsigned n,
                          unsigned ign)
{
    unsigned bits = 8 * n > ign ? 8 * n - ign : 0;

    if (memcmp(x, y, bits / 8)) {
        return false;
    }
    return !(bits % 8) ||
           !((x[bits / 8] ^ y[bits / 8]) & (0xff00 >> (bits % 8)) & 0xff);
}

/*
 * An IP address match (sheets 70/71 POLICECFG3 IPSRC, POLICECFG4 IPDST;
 * TRM Tables 12-158 to 12-160). The entry at the index is read as the
 * frame's kind asks (my reading: TI's tables give the IPv4, IPv6, VLAN
 * and EtherType entries one ENTRY_TYPE and no other field that tells
 * them apart, so the classifier field that points at an entry says what
 * it is): for an IPv4 frame an IPv4 entry (IPV4ADR 31:0, IGNMBITS 69:65
 * the number of low address bits ignored, "full CIDR masking"); for an
 * IPv6 frame the low entry at the index with bit 6 clear and the high
 * entry at that index + 40h (the high entry has bit 62 set; IPV6ADR
 * 59:0 and 67:60 in the low entry's 59:0 and 70:63, 127:68 in the high
 * entry's 59:0, IGNMBITS 70:64 of the high entry).
 * HW-VERIFY(cpsw): an IPSRC/IPDST classifier reads the entry at its index as IPv4 for an IPv4 frame and as the IPv6 low/high pair (index, index + 40h) for an IPv6 frame, IGNMBITS = number of low address bits ignored; TI: Tables 12-158..12-160 give layouts only, silent on how the kinds are told apart; check: CPSW0 ALE 0x0C03E000: write an IPv4 entry (TBLW0 = address, TBLW1 = 2 << 28) at index 21, POLICECFG3 = 0x8015 into classifier 2 (POLICETBLCTL 0x80000002), send a matching IPv4 frame, POLICETESTCTL = 2, expect POLICEHSTAT bit 31; repeat with IGNMBITS and an address differing in the ignored bits
 */
static bool ale_pol_ip(const TIK3CpswAle *ale, const AleFrame *a,
                       uint32_t idx, bool dst)
{
    if (a->ip4 && idx < ale->num_entries) {
        const uint32_t *e = ale->table[idx];
        uint8_t ea[4] = { e[0] >> 24, e[0] >> 16, e[0] >> 8, e[0] };

        return ale_type(e) == TI_K3_ALE_TYPE_VLAN && !(e[1] & (1u << 30)) &&
               ale_prefix_eq(ea, a->f + a->l3 + (dst ? 16 : 12), 4,
                             ti_k3_cpsw_ale_get_field(e, 65, 5));
    }
    if (a->ip6 && (idx | 0x40) < ale->num_entries) {
        const uint32_t *lo = ale->table[idx & ~0x40u];
        const uint32_t *hi = ale->table[idx | 0x40];
        uint64_t l60 = ((uint64_t)(lo[1] & 0x0fffffff) << 32) | lo[0];
        uint64_t h60 = ((uint64_t)(hi[1] & 0x0fffffff) << 32) | hi[0];
        uint64_t mid = ti_k3_cpsw_ale_get_field(lo, 63, 8);
        uint64_t w1 = (h60 << 4) | (mid >> 4), w0 = (mid << 60) | l60;
        uint8_t ea[16];

        if (ale_type(lo) != TI_K3_ALE_TYPE_VLAN ||
            ale_type(hi) != TI_K3_ALE_TYPE_VLAN || !(hi[1] & (1u << 30))) {
            return false;
        }
        for (int i = 0; i < 8; i++) {
            ea[i] = w1 >> (56 - 8 * i);
            ea[8 + i] = w0 >> (56 - 8 * i);
        }
        return ale_prefix_eq(ea, a->f + a->l3 + (dst ? 24 : 8), 16,
                             ti_k3_cpsw_ale_get_field(hi, 64, 7));
    }
    return false;
}

/*
 * Does classifier @i match (sheets 70/71 POLICECFG0-4; TRM
 * 12.2.2.3.6.1.13: every match but Port and Priority points at an ALE
 * table entry by index)? Every enabled match must hold; an entry with none
 * enabled is unused. PORT_NUM starts at bit 25 (28:25 on the CPSW9G, bit
 * 25 on the CPSW2G; TI Linux cpsw_ale.c POL_PORT_NUM), with TRUNKID (30)
 * it is a trunk group; the index fields are 9:0 / 25:16 on the CPSW9G and
 * 5:0 / 21:16 on the CPSW2G. ONU: the OUI entry (Table 12-152) at
 * ONU_INDEX holds the source address's upper 24 bits (my reading: TI
 * names no address; the source, as for OUI deny). VLANs: the VLAN entry
 * HW-VERIFY(cpsw): the ONU classifier match compares the OUI entry with the frame's source address; TI: sheet 71 POLICECFG0 ONU_MEN "frame ONU address match", silent on which address; check: OUI entry at index 22, POLICECFG0 = 0x8016 into a classifier, send frames with that OUI as SA only, then as DA only, read POLICEHSTAT bit 31 after each
 * at the index has the frame's inner VLAN ID (IVLAN) or the VID of its
 * S-tag (OVLAN). EtherType: the entry at the index holds the frame's
 * type in its bits 15:0 (Table 12-157).
 */
static bool ale_pol_match(TIK3CpswAle *ale, unsigned i, const AleKey *k)
{
    const uint32_t *c = ale->policer[i];
    const AleFrame *a = k->a;
    unsigned pb = ale_port_num_bits(ale);
    uint32_t im = ale->num_entries > 64 ? 0x3ff : 0x3f;
    uint32_t n = ale->num_entries;
    uint32_t idx;

    if (!(c[0] & ((1u << 31) | (1u << 19) | (1u << 15))) &&
        !(c[1] & ((1u << 31) | (1u << 15))) &&
        !(c[2] & ((1u << 31) | (1u << 15))) &&
        !(c[3] & ((1u << 31) | (1u << 15))) && !(c[4] & (1u << 31))) {
        return false;               /* no match enabled: an unused entry */
    }
    if (c[0] & (1u << 31)) {
        unsigned num = (c[0] >> 25) & ((1u << pb) - 1), t;

        if (c[0] & (1u << 30)) {
            if (!ale_port_trunk(ale, k->port, &t) || t != (num & 3)) {
                return false;
            }
        } else if (num != k->port) {
            return false;
        }
    }
    if ((c[0] & (1u << 19)) && ((c[0] >> 16) & 7) != k->pri) {
        return false;
    }
    if (c[0] & (1u << 15)) {
        idx = c[0] & im;
        if (idx >= n || !ale_is_oui(ale->table[idx]) ||
            (ale_entry_addr(ale->table[idx]) >> 24) != (k->sa >> 24)) {
            return false;
        }
    }
    if ((c[1] & (1u << 31)) && (int)((c[1] >> 16) & im) != k->da_idx) {
        return false;
    }
    if ((c[1] & (1u << 15)) && (int)(c[1] & im) != k->sa_idx) {
        return false;
    }
    if (c[2] & (1u << 31)) {
        idx = (c[2] >> 16) & im;
        if (!a->stag || idx >= n ||
            ale_type(ale->table[idx]) != TI_K3_ALE_TYPE_VLAN ||
            ale_vid(ale->table[idx]) != a->tag_vid) {
            return false;
        }
    }
    if (c[2] & (1u << 15)) {
        idx = c[2] & im;
        if (idx >= n || ale_type(ale->table[idx]) != TI_K3_ALE_TYPE_VLAN ||
            ale_vid(ale->table[idx]) != k->vid) {
            return false;
        }
    }
    if (c[3] & (1u << 31)) {
        idx = (c[3] >> 16) & im;
        if (idx >= n || ale_type(ale->table[idx]) == TI_K3_ALE_TYPE_FREE ||
            (ale->table[idx][0] & 0xffff) != a->etype) {
            return false;
        }
    }
    if ((c[3] & (1u << 15)) && !ale_pol_ip(ale, a, c[3] & im, false)) {
        return false;
    }
    if ((c[4] & (1u << 31)) &&
        !ale_pol_ip(ale, a, (c[4] >> 16) & im, true)) {
        return false;
    }
    return true;
}

/*
 * Meter frame of @bytes on policer @i (sheets 70/71 POLICECFG6/7): the
 * 37-bit PIR and CIR counters gain PIR/CIR_IDLE_INC_VAL every ALE clock
 * and lose the frame size << 18 at its end, PIR unless RED, CIR only if
 * GREEN. PIR negative: RED; else CIR positive: GREEN, else YELLOW. An
 * increment of 0 disables that counter (never RED, never YELLOW). Model
 * readings: the counters saturate at +-2^36, the time is the frame's
 * arrival (no wire time).
 */
static uint8_t ale_pol_meter(TIK3CpswAle *ale, unsigned i, size_t bytes)
{
    /* HW-VERIFY(cpsw): an ALE policer's PIR and CIR counters start at 0 when the entry is written through POLICETBLCTL, gain PIR/CIR_IDLE_INC_VAL per ALE clock, lose (frame bytes << 18) per frame and saturate at +-2^36, so the burst a policer lets through is whatever the counter gained since the last frame; TI: TRM 12.2.2.3.6.1.13.1 and sheet 71 POLICECFG6/7 give the rates (idle increment per clock) but no bucket depth, start value or saturation (the independent case 9g/ale/policing assumes 10 back-to-back frames exceed a PIR_IDLE_INC_VAL of 1); check: on the EVM's CPSW9G with a traffic generator on port 1: program a port-1 policer with PIR_IDLE_INC_VAL 1 (POLICECFG0-7 at 0x0C03E100-0x0C03E11C, then POLICETBLCTL 0x0C03E120 = 80000000h | index), POLICECONTROL 0x0C03E124 = POLICING_EN | RED_DROP_EN (bits 31, 29), stay silent for 10 s, send 200 back-to-back 64-byte frames and count how many pass (port 1 ALE_POL_MATCH_RED at 0x0C03A2C4 counts the rest): the model passes about 119 (2 x 10^9 clocks of increment / (64 << 18)), a fixed smaller number shows the real bucket depth */
    const int64_t lim = 1LL << 36;
    uint32_t pir_inc = ale->policer[i][6], cir_inc = ale->policer[i][7];
    uint64_t clk = 0;
    uint8_t color;

    if (ale->now_ns > ale->pol_time[i]) {
        clk = muldiv64(ale->now_ns - ale->pol_time[i], ale->clock_hz,
                       1000000000u);
    }
    ale->pol_time[i] = MAX(ale->pol_time[i], ale->now_ns);
    clk = MIN(clk, (uint64_t)lim);  /* enough to fill either counter */
    ale->pol_pir[i] = MIN(ale->pol_pir[i] + (int64_t)(clk * pir_inc), lim);
    ale->pol_cir[i] = MIN(ale->pol_cir[i] + (int64_t)(clk * cir_inc), lim);
    if (pir_inc && ale->pol_pir[i] < 0) {
        color = TI_K3_ALE_RED;
    } else if (cir_inc && ale->pol_cir[i] <= 0) {
        color = TI_K3_ALE_YELLOW;
    } else {
        color = TI_K3_ALE_GREEN;
    }
    if (pir_inc && color != TI_K3_ALE_RED) {
        ale->pol_pir[i] = MAX(ale->pol_pir[i] - ((int64_t)bytes << 18), -lim);
    }
    if (cir_inc && color == TI_K3_ALE_GREEN) {
        ale->pol_cir[i] = MAX(ale->pol_cir[i] - ((int64_t)bytes << 18), -lim);
    }
    return color;
}

/*
 * Classification and policing of one frame (TRM 12.2.2.3.6.1.13; sheets
 * 70/71 POLICECONTROL, POLICEHSTAT, THREADMAP*, EGRESSOP): every matching
 * entry gets its hit bit; the highest matching entry with THREAD_EN gives
 * the thread, the highest with an egress opcode the egress operation.
 * With POLICING_EN every matching entry meters the frame and "the packet
 * color is merged from all matching (hit) policers. If any policer is RED
 * then the packet is marked RED. Else if any policer is YELLOW ..."
 * (12.2.2.3.6.1.13.1); an entry gets its RED/YELLOW hit bit when it
 * coloured the frame so. No match: POLMCHMODE's colour (3: policer 0's,
 * taken as policer 0 metering the frame). True: drop (RED_DROP_EN, or
 * YELLOW_DROP_EN for 1 of every YELLOWTHRESH + 1 yellow frames).
 */
static bool ale_police(TIK3CpswAle *ale, const AleKey *k, size_t bytes,
                       TIK3CpswAleRoute *r)
{
    bool policing = ale->pol_ctl & (1u << 31);
    bool hit = false;

    r->thread = -1;
    r->color = TI_K3_ALE_GREEN;
    for (unsigned i = 0; i < ale->num_policers; i++) {
        uint8_t c;

        if (!ale_pol_match(ale, i, k)) {
            continue;
        }
        hit = true;
        ale->pol_hits[i] |= 1u << 31;
        if (ale->pol_thread[i] & (1u << 15)) {
            r->thread = ale->pol_thread[i] & 0x3f;
        }
        if (ale->pol_egress[i] >> 24) {
            r->egress_op = ale->pol_egress[i];
        }
        if (!policing) {
            continue;
        }
        c = ale_pol_meter(ale, i, bytes);
        if (c == TI_K3_ALE_RED) {
            ale->pol_hits[i] |= 1u << 30;
        } else if (c == TI_K3_ALE_YELLOW) {
            ale->pol_hits[i] |= 1u << 29;
        }
        r->color = MAX(r->color, c);
    }
    r->pol_match = hit;
    if (!policing) {
        return false;
    }
    if (!hit) {
        switch ((ale->pol_ctl >> 22) & 3) {
        case 0:
            r->color = TI_K3_ALE_GREEN;
            break;
        case 1:
            r->color = TI_K3_ALE_YELLOW;
            break;
        case 2:
            r->color = TI_K3_ALE_RED;
            break;
        default:
            /* HW-VERIFY(cpsw): POLICECONTROL POLMCHMODE 3 meters a frame that matches no policer on entry 0's PIR/CIR counters; TI: sheet 71 POLICECONTROL POLMCHMODE names the no-hit modes only (GREEN, YELLOW, RED, entry 0's state), not whether entry 0's counters are charged for such frames; check: on the EVM's CPSW9G with a traffic generator: POLMCHMODE 3 with entry 0 rate limited (PIR_IDLE_INC_VAL 1) and matching nothing that is sent, RED_DROP_EN set, then send unmatched traffic above the rate: frames dropped and port ALE_POL_MATCH_RED (0x0C03A2C4 for port 1) counting mean entry 0 meters no-hit traffic */
            r->color = ale->num_policers ? ale_pol_meter(ale, 0, bytes)
                                         : TI_K3_ALE_GREEN;
        }
    }
    if (r->color == TI_K3_ALE_RED) {
        return ale->pol_ctl & (1u << 29);
    }
    if (r->color == TI_K3_ALE_YELLOW && (ale->pol_ctl & (1u << 28))) {
        return ale->pol_yellow++ % (((ale->pol_ctl >> 24) & 7) + 1) == 0;
    }
    return false;
}

/*
 * Broadcast and multicast rate limits (sheets 70/71 ALE_PRESCALE, PORTCTL
 * BCAST_LIMIT 31:24 / MCAST_LIMIT 23:16, ALE_CONTROL ENABLE_RATE_LIMIT and
 * BCAST_MCAST_CTL): every prescale pulse reloads the port's rate limit
 * counter from the field; each frame received or sent (by the transmit /
 * receive mode) counts it down, and at zero later frames are limited
 * until the next pulse; a non-zero field turns the limit on. A pulse comes
 * every ALE_PRESCALE clocks (the input clock divided by it; 0: the
 * prescaler is off, read as no limiting). True: the frame is over @port's
 * limit.
 * HW-VERIFY(cpsw): with ALE_PRESCALE 0 nothing is rate limited, and the first frames after the limit is enabled are counted against a freshly loaded counter; TI: sheet 71 ALE_PRESCALE (0 turns the prescaler off), silent on the counters' value before the first pulse; check: 0x0C03E010 = 0, PORTCTL1 (0x0C03E044) BCAST_LIMIT 2, ALE_CONTROL bit 0, send 5 broadcasts into port 1, count them on port 2 and read STAT_1 ALE_RATE_LIMIT_DROP (0x0C03A290)
 */
static bool ale_rate_limited(TIK3CpswAle *ale, unsigned port, bool bcast)
{
    uint32_t pre = ale->prescale & 0xfffff;
    unsigned limit = bcast ? ale->portctl[port] >> 24
                           : (ale->portctl[port] >> 16) & 0xff;
    uint8_t *cnt = bcast ? &ale->rl_bc[port] : &ale->rl_mc[port];
    uint64_t pulse;

    if (!pre || !limit) {
        return false;
    }
    pulse = muldiv64(MAX(ale->now_ns, 0), ale->clock_hz, 1000000000u) / pre;
    if (pulse != ale->rl_pulse) {
        ale->rl_pulse = pulse;
        for (unsigned p = 0; p < ale->num_ports; p++) {
            ale->rl_bc[p] = ale->portctl[p] >> 24;
            ale->rl_mc[p] = (ale->portctl[p] >> 16) & 0xff;
        }
    }
    if (!*cnt) {
        return true;
    }
    (*cnt)--;
    return false;
}

void ti_k3_cpsw_ale_lookup(TIK3CpswAle *ale, unsigned src_port,
                           const uint8_t *frame, size_t len,
                           uint32_t port_vlan, TIK3CpswAleRoute *r)
{
    TIK3CpswAleReason why = TI_K3_ALE_FWD;
    bool vlan_aware = ale->control & TI_K3_ALE_CTL_VLAN_AWARE;
    uint32_t all = ale_all_ports(ale);
    uint32_t pctl;
    uint32_t vid = port_vlan & 0xfff;
    unsigned in_state = ale_port_state(ale, src_port);
    uint32_t member, reg_mask, unreg_mask, mask = 0;
    const uint32_t *vlan;
    uint32_t *addr, *sa_e;
    uint64_t dst, sa;
    bool super = false, mcast, bcast, pri_tagged = false, untagged;
    bool nofrag, lmtnxt, ingress_fail, learn_ok, oam;
    unsigned tnum;
    AleFrame a;
    AleKey key;

    assert(src_port < ale->num_ports);
    pctl = ale->portctl[src_port];
    memset(r, 0, sizeof(*r));
    r->thread = -1;
    r->tci = port_vlan & 0xefff;        /* PRI 15:13 and VID; CFI 0 */
    if (len < 14) {
        why = TI_K3_ALE_DROP_NO_PORT;
        goto out;
    }
    if (!(ale->control & TI_K3_ALE_CTL_ENABLE)) {
        why = TI_K3_ALE_DROP_DISABLED;
        goto out;
    }
    ale_parse(&a, frame, len);
    untagged = !a.tagged;
    if (a.tagged) {
        /*
         * ENABLE_VID0_MODE (sheets 70/71): 0 gives a priority tagged
         * frame VID = PORT_VLAN[11:0], 1 keeps VID = 0.
         */
        if (!a.tag_vid && !(ale->control & TI_K3_ALE_CTL_VID0_MODE)) {
            pri_tagged = true;
        } else {
            vid = a.tag_vid;
        }
    }
    r->pri_tagged = pri_tagged;
    vlan = vlan_aware ? ale_find_vlan(ale, vid) : NULL;
    dst = mac_to_u64(frame);
    mcast = frame[0] & 1;
    bcast = dst == 0xffffffffffffULL;
    /* the group bit of the source is cleared before the ALE's processing */
    sa = mac_to_u64(frame + 6) & ~(1ULL << 40);
    sa_e = ale_find_addr(ale, sa, vid, vlan_aware);
    if (sa_e && !ale_is_ucast_entry(sa_e)) {
        sa_e = NULL;
    }
    addr = mcast ? ale_find_mcast(ale, dst, vid, vlan_aware)
                 : ale_find_addr(ale, dst, vid, vlan_aware);
    if (addr) {
        super = mcast ? ti_k3_cpsw_ale_get_field(addr, ALE_SUPER_BIT, 1)
                      : ti_k3_cpsw_ale_get_field(addr, ALE_BLOCKED_BIT, 1) &&
                        ti_k3_cpsw_ale_get_field(addr, ALE_SECURE_BIT, 1);
    }
    if (!sa_e) {
        r->events |= bcast ? TI_K3_ALE_EV_UNKN_BRD :
                     mcast ? TI_K3_ALE_EV_UNKN_MLT : TI_K3_ALE_EV_UNKN_UNI;
    }

    /* the VLAN's lists (TRM 12.2.2.3.6.1.17.1) */
    if (vlan) {
        member = ale_vlan_member(ale, vlan);
        reg_mask = ale_vlan_reg_mask(ale, vlan);
        unreg_mask = ale_vlan_unreg_mask(ale, vlan);
        r->untag = ti_k3_cpsw_ale_get_field(vlan, ALE_VLAN_UNTAG_START,
                                            ale->num_ports);
        nofrag = !ale->nu_vlan && ti_k3_cpsw_ale_get_field(vlan, 47, 1);
        lmtnxt = !ale->nu_vlan && ti_k3_cpsw_ale_get_field(vlan, 23, 1);
    } else {
        if (vlan_aware) {
            member = ale->uvlan_member & all;
            reg_mask = ale->uvlan_rmcast & all;
            unreg_mask = ale->uvlan_urcast & all;
            r->untag = ale->uvlan_untag & all;
        } else {
            member = reg_mask = unreg_mask = all;
        }
        /* DEFNOFRAG, DEFLMTNXTHDR: used when no VLAN entry matches */
        nofrag = ale->ctrl2 & (1u << 21);
        lmtnxt = ale->ctrl2 & (1u << 20);
    }
    /*
     * The VLAN ingress check (PORTCTL VID_INGRESS_CHECK, or the VLAN
     * entry's VLAN_FORCE_INGRESS_CHECK, bit 65 in both layouts: TRM
     * 12.2.1.2.6.1.9.7 Table 12-122 for CPSW2G): the receive port is not
     * a member; a supervisory packet is exempt.
     */
    ingress_fail = !super && !(member & (1u << src_port)) &&
                   ((pctl & TI_K3_ALE_PORT_VID_INGRESS) ||
                    (vlan && ti_k3_cpsw_ale_get_field(vlan, 65, 1)));
    /*
     * OAM loopback (TRM 12.2.2.3.6.1.7.2): a frame is sent back when its
     * port is in OAM loopback and forwarding, the frame is not supervisory
     * and DA != SA; looped-back traffic learns no address. An errored or
     * MAC control frame the port passes is handled as if the port were
     * not in OAM loopback: copied to the host only.
     */
    oam = (ale->oam_lb_ctrl & (1u << src_port)) && !super && sa != dst &&
          in_state == TI_K3_ALE_PORT_STATE_FWD && !ale->err_frame;

    /* HW-VERIFY(cpsw): a frame the ALE drops (destination BLOCK entry, SECURE source violation, DA = SA, empty port mask) still has its source address learned, updated or touched; TI: TRM 12.2.2.3.6.1.17.4 says the learning, updating and touching processes apply to each receive packet that is not aborted and run concurrently with forwarding, and for DA = SA says the address is learned and the packet dropped, without saying whether an ALE drop counts as aborted (the last check of the independent case 9g/switch/block-secure reads it the other way); check: on the EVM's CPSW9G with two link partners and no bridge on it: write a unicast entry for address X with BLOCK through ALE_TBLW2/1/0 (0x0C03E034, 0x0C03E038, 0x0C03E03C) and ALE_TBLCTL (0x0C03E020, bit 31 = write), send a frame with DA X and a new SA Y into port 1, then read the table back (TBLCTL = index, read TBLW0-2) for all 1024 indices: an entry for Y on port 1 means dropped frames learn */
    /*
     * Learning, updating and touching are concurrent with forwarding
     * (12.2.2.3.6.1.17.4): dropped frames learn too, unless one of the
     * conditions of the learning process holds.
     */
    learn_ok = in_state >= TI_K3_ALE_PORT_STATE_LEARN && !oam &&
               !ale->err_frame &&
               !(ale->control & TI_K3_ALE_CTL_AUTH_MODE) &&
               !((pctl & TI_K3_ALE_PORT_DROP_UNTAGGED) && untagged) &&
               !(vlan_aware && !vlan && !member) &&
               !(ingress_fail && vlan);
    /* HW-VERIFY(cpsw): CPSW2G's VLAN entry NO_LEARN_MASK is bits 67:66 (bit 66 port 0, bit 67 port 1), as the CPSW9G layout's mask starts at bit 66; TI: TRM 12.2.1.2.6.1.9.7 Table 12-122 draws NO_LEARN_MASK at bit 67 and bit 66 Reserved, a one-bit field for a two-port mask; check: on MCU_CPSW0 write VLAN 100's entry (ALE_TBLW2 0x4603E034 = 0x8, TBLW1 0x4603E038 = 0x20640000, TBLW0 0x4603E03C = 0x3, TBLCTL 0x4603E020 = 0x80000000) with ALE_CONTROL (0x4603E008) VLAN_AWARE | ENABLE, send a frame tagged VID 100 with a new source address into port 1 and scan the table (TBLCTL = index, read TBLW0-2): no entry for it means bit 67 is port 1's; repeat with TBLW2 = 0x4: no entry means bit 66 is */
    if (learn_ok) {
        bool no_learn = (vlan_aware && !vlan &&
                         (ale->control & TI_K3_ALE_CTL_UVLAN_NO_LEARN)) ||
                        (vlan &&
                         (ti_k3_cpsw_ale_get_field(vlan, 66, ale->num_ports) &
                          (1u << src_port)));

        ale_learn(ale, src_port, sa, vid, vlan_aware, no_learn, sa_e);
    }

    key.a = &a;
    key.port = src_port;
    key.pri = a.tagged || a.stag ? a.pcp :
              ale->dscp_pri >= 0 ? (unsigned)ale->dscp_pri :
              (port_vlan >> 13) & 7;
    key.sa_idx = ale_index(ale, sa_e);
    key.da_idx = ale_index(ale, addr);
    key.vid = vid;
    key.sa = sa;
    if (ale->num_policers && ale_police(ale, &key, len + 4, r)) {
        why = TI_K3_ALE_DROP_POLICE;
        goto out;
    }

    /*
     * Bypass (TRM 12.2.1.2.6.1.2, 12.2.2.3.6.1.2): what any Ethernet port
     * receives goes to the host port (port 0) alone, while the host's
     * transmit frames take the normal path (the ingress process's first
     * test: bypass on and the frame not received on the host port).
     */
    if ((ale->control & TI_K3_ALE_CTL_BYPASS) && src_port) {
        mask = 1;
        r->vlan_aware = false;
        r->egress_op = 0;
        goto out;
    }
    if (in_state == TI_K3_ALE_PORT_STATE_DISABLE) {
        why = TI_K3_ALE_DROP_PORT_STATE;
        goto out;
    }
    r->vlan_aware = vlan_aware;
    r->tci = (pri_tagged ? a.pcp << 13 : r->tci & 0xe000) | vid;
    if ((pctl & TI_K3_ALE_PORT_MACONLY) &&
        (pctl & TI_K3_ALE_PORT_MACONLY_CAF)) {
        /* copy all frames: to the host, as they came, no lookup */
        mask = 1;
        r->egress_op = 0;
        goto egress;
    }

    /*
     * The automotive security drops (TRM 12.2.2.3.6.1.5, Table 12-146;
     * sheets 70/71 ALE_CTRL2, PORTCTL, the VLAN entry). Their place among
     * the ingress checks is not in TI's pseudo code: taken first here.
     * HW-VERIFY(cpsw): the multicast-SA, dual/double VLAN, 802.3 length, NOFRAG and LMTNXTHDR drops are taken before BLOCK, rate limit and the VLAN ingress check, also for supervisory packets, and DEFNOFRAG/DEFLMTNXTHDR apply in VLAN-unaware mode too (no VLAN entry used); the C-tag is 8100h and the S-tag 88A8h whatever CPSW_VLAN_LTYPE holds; TI: 12.2.2.3.6.1.5 and Table 12-146 name the drops, the pseudo code of 12.2.2.3.6.1.17.1 omits them; check: send a frame that fails two checks at once (e.g. multicast SA from a port failing VID_INGRESS_CHECK) and see which of STAT_n ALE_MULT_SA_DROP (0x0C03A0CC + 0x200 n) and ALE_VID_INGRESS_DROP (+0x94) counts
     */
    if ((frame[6] & 1) && !(ale->ctrl2 & (1u << 22))) {
        why = TI_K3_ALE_DROP_SECURITY;      /* NODROP_SRCMCST clear */
        r->events |= TI_K3_ALE_EV_MULT_SA;
        goto out;
    }
    if (((pctl & TI_K3_ALE_PORT_DROP_DOUBLE_VLAN) &&
         ((a.tagged && a.second_c) || (a.stag && a.second_s))) ||
        ((pctl & TI_K3_ALE_PORT_DROP_DUAL_VLAN) && a.stag && a.second_c)) {
        why = TI_K3_ALE_DROP_SECURITY;
        r->events |= TI_K3_ALE_EV_DUAL_VLAN;
        goto out;
    }
    if ((ale->ctrl2 & (1u << 23)) && a.etype <= 1500 &&
        a.etype > len - MIN(len, a.l3)) {
        why = TI_K3_ALE_DROP_SECURITY;      /* DROP_BADLEN */
        r->events |= TI_K3_ALE_EV_LEN_ERR;
        goto out;
    }
    if (nofrag && a.ip4 && a.frag) {
        why = TI_K3_ALE_DROP_SECURITY;
        r->events |= TI_K3_ALE_EV_FRAG;
        goto out;
    }
    if (lmtnxt && (a.ip4 || a.ip6)) {
        bool ok = false;

        for (int i = 0; i < 4; i++) {
            ok |= ((ale->nxt_hdr >> (8 * i)) & 0xff) == a.proto;
        }
        if (!ok) {
            why = TI_K3_ALE_DROP_SECURITY;
            r->events |= TI_K3_ALE_EV_NXT_HDR;
            goto out;
        }
    }

    /* BLOCK (without SECURE) on the source or the destination entry */
    if ((sa_e && ti_k3_cpsw_ale_get_field(sa_e, ALE_BLOCKED_BIT, 1) &&
         !ti_k3_cpsw_ale_get_field(sa_e, ALE_SECURE_BIT, 1)) ||
        (addr && !mcast && !super &&
         ti_k3_cpsw_ale_get_field(addr, ALE_BLOCKED_BIT, 1))) {
        why = TI_K3_ALE_DROP_BLOCKED;
        r->events |= TI_K3_ALE_EV_BLOCK;
        goto out;
    }
    /*
     * the receive rate limit; a supervisory packet is exempt, and so is a
     * packet with errors (12.2.2.3.6.1.1: "no ... drop due to rate
     * limiting")
     */
    if (mcast && !super && !ale->err_frame &&
        (ale->control & TI_K3_ALE_CTL_RATE_LIMIT) &&
        !(ale->control & TI_K3_ALE_CTL_BCAST_MCAST) &&
        ale_rate_limited(ale, src_port, bcast)) {
        why = TI_K3_ALE_DROP_RATE_LIMIT;
        r->events |= TI_K3_ALE_EV_RATE_LIMIT;
        goto out;
    }
    /* the forward state tests */
    if (addr && mcast) {
        if (!ale_mcast_state_ok(ti_k3_cpsw_ale_get_field(addr,
                                    ALE_UCAST_TYPE_START, 2), in_state)) {
            why = TI_K3_ALE_DROP_PORT_STATE;
            goto out;
        }
    } else if (!super && in_state != TI_K3_ALE_PORT_STATE_FWD) {
        why = TI_K3_ALE_DROP_PORT_STATE;
        goto out;
    }
    /* SECURE (without BLOCK): the source address from another port */
    if (sa_e && ti_k3_cpsw_ale_get_field(sa_e, ALE_SECURE_BIT, 1) &&
        !ti_k3_cpsw_ale_get_field(sa_e, ALE_BLOCKED_BIT, 1) &&
        !(ale_entry_ports(ale, sa_e) & (1u << src_port))) {
        why = TI_K3_ALE_DROP_SA;
        r->events |= TI_K3_ALE_EV_SECURE;
        goto out;
    }
    if (!super && (pctl & TI_K3_ALE_PORT_DROP_UNTAGGED) &&
        (untagged || pri_tagged)) {
        why = TI_K3_ALE_DROP_VLAN;
        goto out;
    }
    if (ingress_fail) {
        why = TI_K3_ALE_DROP_VLAN;
        r->events |= TI_K3_ALE_EV_VID_INGRESS;
        goto out;
    }
    /*
     * MAC authorization mode: a frame whose source address has no entry
     * is dropped, unless its destination is a multicast entry with the
     * super bit; PORTCTL DIS_PAUTHMOD lets unknown addresses in.
     */
    if ((ale->control & TI_K3_ALE_CTL_AUTH_MODE) && !sa_e && !super &&
        !(pctl & TI_K3_ALE_PORT_DIS_PAUTHMOD)) {
        why = TI_K3_ALE_DROP_SA;
        r->events |= TI_K3_ALE_EV_AUTH;
        goto out;
    }
    if (sa == dst) {
        why = TI_K3_ALE_DROP_SA;
        r->events |= TI_K3_ALE_EV_DA_EQ_SA;
        goto out;
    }
    if (oam) {
        /* echoed to its port, SA and DA swapped by egress op FFh */
        r->mask = 1u << src_port;
        r->egress_op = 0xffu << 24;
        r->reason = TI_K3_ALE_FWD;
        return;
    }

    /* the lookup (12.2.2.3.6.1.17.2) */
    if (mcast) {
        if (addr) {
            mask = ti_k3_cpsw_ale_get_field(addr, ALE_PORT_FIELD,
                                            ale->num_ports);
            if (!super) {
                mask &= reg_mask & member;
            }
        } else {
            mask = unreg_mask & member;
        }
    } else if (addr) {
        mask = ale_entry_ports(ale, addr);
        if (!super) {
            mask &= member;
        }
    } else {
        /* unknown unicast: flooded, to the host only if allowed */
        mask = member & ~1u;
        if (ale->control & TI_K3_ALE_CTL_P0_UNI_FLOOD) {
            mask |= 1;
        }
    }
    /*
     * A classifier's egress operation (sheets 70/71 EGRESSOP; TRM
     * 12.2.2.3.6.1.7.1): the frame "will be forwarded to the destination
     * ports" DEST_PORTS, which apply the opcode; with TTL_CHECK a frame
     * whose time to live is 0 or 1 goes on "as if the route is not setup".
     * HW-VERIFY(cpsw): EGRESSOP (0xFC) is one word of each classifier entry, written and read together with POLICECFG0-7 by POLICETBLCTL, and a hit replaces the port mask by DEST_PORTS whatever the lookup gave; TI: sheet 71 EGRESSOP "matches a clasifier that has a programmed egress opcode", silent on how the register binds to a classifier; check: write EGRESSOP 0x01000004 then POLICETBLCTL 0x80000000, write EGRESSOP 0, POLICETBLCTL 1 then 0 (reads), expect EGRESSOP to read 0 then 0x01000004
     */
    if (r->egress_op) {
        if ((r->egress_op & (1u << 20)) && (a.ip4 || a.ip6) && a.ttl <= 1) {
            r->egress_op = 0;
        } else {
            mask = r->egress_op & all;
        }
    }

egress:
    mask &= ~(1u << src_port) & all;
    if (pctl & TI_K3_ALE_PORT_MACONLY) {
        mask &= 1;
    }
    /* a trunk's traffic never leaves by the same trunk, and takes one link */
    if (ale_port_trunk(ale, src_port, &tnum)) {
        mask &= ~ale_trunk_ports(ale, tnum);
    }
    for (unsigned t = 0; t < 4 && !ale->nu_vlan; t++) {
        uint32_t m = ale_trunk_ports(ale, t);
        unsigned n = ctpop32(m), idx, sel = 0;
        const uint32_t hash_en = 0xeb000000u;

        if (!n || !(mask & m)) {
            continue;
        }
        idx = (ale->ctrl2 >> 16) & 7;
        if (ale->ctrl2 & hash_en) {
            /*
             * the hash over the enabled fields, starting from TRK_BASE;
             * result h goes to the base port for 0, then downwards from
             * the highest (sheet 71 TRK_BASE: "02102102" for 3 links)
             * HW-VERIFY(cpsw): the trunk hash is a 3-bit CRC (G(X) = 1 + X + X^3, MSB first, initial value TRK_BASE) over the enabled fields in the order DA, SA, priority, VLAN ID, source IP, destination IP, and link = (n - hash mod n) mod n; TI: sheet 71 CTRL2 gives the polynomial and the distribution patterns, silent on bit order and field order; check: 3-port trunk, CTRL2 (0x0C03E00C) TRK_EN_DST, send frames with 8 different DAs and record the egress port of each
             */
            unsigned h = idx;
            uint8_t b;

            if (ale->ctrl2 & (1u << 31)) {
                h = ale_crc3(h, frame, 6);
            }
            if (ale->ctrl2 & (1u << 30)) {
                h = ale_crc3(h, frame + 6, 6);
            }
            if (ale->ctrl2 & (1u << 29)) {
                b = key.pri;
                h = ale_crc3(h, &b, 1);
            }
            if (ale->ctrl2 & (1u << 27)) {
                uint8_t v[2] = { vid >> 8, vid };

                h = ale_crc3(h, v, 2);
            }
            if ((ale->ctrl2 & (1u << 25)) && (a.ip4 || a.ip6)) {
                h = ale_crc3(h, frame + a.l3 + (a.ip4 ? 12 : 8),
                             a.ip4 ? 4 : 16);
            }
            if ((ale->ctrl2 & (1u << 24)) && (a.ip4 || a.ip6)) {
                h = ale_crc3(h, frame + a.l3 + (a.ip4 ? 16 : 24),
                             a.ip4 ? 4 : 16);
            }
            idx = (n - h % n) % n;
        } else {
            idx %= n;
        }
        for (unsigned p = 0; p < ale->num_ports; p++) {
            if ((m & (1u << p)) && idx-- == 0) {
                sel = p;
                break;
            }
        }
        mask = (mask & ~m) | (1u << sel);
    }
    for (unsigned p = 0; p < ale->num_ports; p++) {
        unsigned st = ale_port_state(ale, p);
        uint32_t pc = ale->portctl[p];

        if (!(mask & (1u << p))) {
            continue;
        }
        /* egress needs FORWARD; a supervisory frame only not DISABLE */
        if (super ? st == TI_K3_ALE_PORT_STATE_DISABLE
                  : st != TI_K3_ALE_PORT_STATE_FWD) {
            mask &= ~(1u << p);
        }
        /*
         * MACONLY (sheets 70/71): with NO_LEARN too, lookup sends nothing
         * to the port; without NO_LEARN the host may send it non-directed
         * frames: only the host's (my reading of TI's note that the port
         * acts as a MAC port towards the host).
         * HW-VERIFY(cpsw): a MACONLY port without NO_LEARN gets looked-up traffic from the host port only, never from another Ethernet port; TI: sheet 71 PORTCTL MACONLY (the host may send non-directed frames on to a MacOnly port), silent on other ports' traffic; check: PORTCTL1 (0x0C03E044) = 0x803, ports 2 and 3 forwarding, send a broadcast into port 2 and see whether port 1 transmits it (STAT_1 TXGOODFRAMES 0x0C03A234)
         */
        if (p && (pc & TI_K3_ALE_PORT_MACONLY) &&
            (src_port != 0 || (pc & TI_K3_ALE_PORT_NOLEARN))) {
            mask &= ~(1u << p);
        }
        /* a port in OAM loopback "will not egress traffic from other ports" */
        if (ale->oam_lb_ctrl & (1u << p)) {
            mask &= ~(1u << p);
        }
        /* the transmit rate limit (BCAST_MCAST_CTL) */
        if ((mask & (1u << p)) && mcast && !super && !ale->err_frame &&
            (ale->control & TI_K3_ALE_CTL_RATE_LIMIT) &&
            (ale->control & TI_K3_ALE_CTL_BCAST_MCAST) &&
            ale_rate_limited(ale, p, bcast)) {
            mask &= ~(1u << p);
            r->events |= TI_K3_ALE_EV_RATE_LIMIT;
        }
    }
    /*
     * OUI deny or accept (12.2.2.3.6.1.3, the egress process): the host
     * port is cleared for a source with no OUI entry (ENABLE_OUI_DENY) or
     * with one (clear), unless the packet is supervisory.
     */
    if ((mask & 1) && !super && src_port) {
        bool oui = ale_find_oui(ale, sa) >= 0;

        if (ale->control & TI_K3_ALE_CTL_OUI_DENY ? !oui : oui) {
            mask &= ~1u;
        }
    }
    /*
     * Mirroring (12.2.2.3.6.1.14), "after ingress and egress filters are
     * applied": the source port's (MIRROR_SEN and PORTCTL MIRROR_SP), a
     * destination port's (MIRROR_DEN, MIRROR_DP) or a table entry's
     * traffic (MIRROR_MEN, CTRL2 MIRROR_MIDX: "destination, source, VLAN
     * or OUI matches the entry") also goes to MIRROR_TOP, unless it came
     * from or already goes to that port.
     * HW-VERIFY(cpsw): a frame the ingress process drops is not mirrored, a source-mirrored frame with no other destination left still goes to MIRROR_TOP, and the mirror port must be in the forwarding state only as far as the frame's own ports are; TI: 12.2.2.3.6.1.14 (mirroring to the mirror port happens once the ingress and egress filters have run), silent on dropped frames; check: MIRROR_SEN with PORTCTLn MIRROR_SP, send a frame with DA = SA (dropped) into port n and see whether MIRROR_TOP transmits it
     */
    if (ale->control & 0x1c00) {
        unsigned pb = ale_port_num_bits(ale);
        unsigned top = (ale->control >> 16) & ((1u << pb) - 1);
        unsigned dp = (ale->control >> 24) & ((1u << pb) - 1);
        int midx = ale->ctrl2 & (ale->num_entries > 64 ? 0x3ff : 0x3f);
        bool m = false;

        m |= (ale->control & (1u << 10)) && (pctl & TI_K3_ALE_PORT_MIRROR_SP);
        m |= (ale->control & (1u << 11)) && (mask & (1u << dp));
        m |= (ale->control & (1u << 12)) && mask &&
             (midx == ale_index(ale, addr) || midx == ale_index(ale, sa_e) ||
              midx == ale_index(ale, vlan) || midx == ale_find_oui(ale, sa));
        if (m && top != src_port && top < ale->num_ports) {
            mask |= 1u << top;
        }
    }
    if (!mask) {
        why = TI_K3_ALE_DROP_NO_PORT;
    }

out:
    r->mask = why == TI_K3_ALE_FWD ? mask : 0;
    r->reason = why;
}

uint32_t ti_k3_cpsw_ale_route(TIK3CpswAle *ale, unsigned src_port,
                              const uint8_t *frame, size_t len,
                              uint32_t port_vlan, TIK3CpswAleReason *reason)
{
    TIK3CpswAleRoute r;

    ti_k3_cpsw_ale_lookup(ale, src_port, frame, len, port_vlan, &r);
    if (reason) {
        *reason = r.reason;
    }
    return r.mask;
}

size_t ti_k3_cpsw_ale_egress(const TIK3CpswAleRoute *r, unsigned port,
                             const uint8_t *in, size_t len, uint8_t *out)
{
    bool tagged = len >= 18 && in[12] == 0x81 && in[13] == 0x00;
    size_t n = len;

    if (!r->vlan_aware || len < 14) {
        memcpy(out, in, len);
    } else if (r->untag & (1u << port)) {
        if (!tagged) {
            memcpy(out, in, len);
        } else {
            memcpy(out, in, 12);
            memcpy(out + 12, in + 16, len - 16);
            n = len - 4;
        }
    } else if (tagged) {
        memcpy(out, in, len);
        if (r->pri_tagged) {
            /*
             * a priority-tagged frame leaves with the port VLAN's ID and
             * the header priority (TRM 12.2.2.3.6.4.1.2)
             */
            out[14] = r->tci >> 8;
            out[15] = r->tci & 0xff;
        }
    } else {
        memcpy(out, in, 12);
        out[12] = 0x81;
        out[13] = 0x00;
        out[14] = r->tci >> 8;
        out[15] = r->tci & 0xff;
        memcpy(out + 16, in + 12, len - 12);
        n = len + 4;
    }
    if ((r->egress_op >> 24) == 0xff && n >= 12) {
        /* egress op FFh: "Swap SA and DA of packet" (sheets 70/71) */
        uint8_t t[6];

        memcpy(t, out, 6);
        memcpy(out, out + 6, 6);
        memcpy(out + 6, t, 6);
    }
    return n;
}
