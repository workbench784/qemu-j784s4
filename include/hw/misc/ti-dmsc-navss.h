/*
 * TI DMSC model: the NAVSS resource-management messages (UDMAP channels
 * and flows, PSI-L pairing), hw/misc/ti-dmsc-navss.c
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Message ids and layouts: Linux v7.3 drivers/firmware/ti_sci.h (TI's
 * ti-linux-kernel 11.02.18 sends the same), all packed, after the 8-byte
 * TISCI header; success is a header-only ACK.
 */

#ifndef HW_MISC_TI_DMSC_NAVSS_H
#define HW_MISC_TI_DMSC_NAVSS_H

#include "hw/misc/ti-dmsc.h"

#define TISCI_MSG_RM_UDMAP_TX_CH_CFG    0x1205U
#define TISCI_MSG_RM_UDMAP_RX_CH_CFG    0x1215U
#define TISCI_MSG_RM_UDMAP_FLOW_CFG     0x1230U
#define TISCI_MSG_RM_PSIL_PAIR          0x1280U
#define TISCI_MSG_RM_PSIL_UNPAIR        0x1281U
/* PDK tisci_protocol.h l.456-532. */
#define TISCI_MSG_RM_RING_MON_CFG       0x1120U
#define TISCI_MSG_RM_UDMAP_FLOW_SIZE_THRESH_CFG 0x1231U
#define TISCI_MSG_RM_UDMAP_GCFG_CFG     0x1240U
#define TISCI_MSG_RM_PSIL_READ          0x1282U
#define TISCI_MSG_RM_PSIL_WRITE         0x1283U
#define TISCI_MSG_RM_PROXY_CFG          0x1300U
/*
 * PDK tisci_protocol.h l.470, 500, 527; TISCI 12.02.03 rm_udmap.txt
 * l.290-494 and l.1003-1065, rm_psil.txt l.267-325.
 */
#define TISCI_MSG_RM_UDMAP_TX_MULTI_CH_CFG 0x1207U
#define TISCI_MSG_RM_UDMAP_FLOW_DELEGATE 0x1234U
#define TISCI_MSG_RM_PSIL_MULTI_CH_WRITE 0x1284U
/* QUERY_FW_CAPS bit 16, "UDMAP multi channel config capability" (core.html). */
#define MSG_FLAG_CAPS_RM_UDMAP_MULTI_CH_CFG (1ULL << 16)

struct TisciMsgRmUdmapTxChCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t index;
    uint8_t tx_pause_on_err;
    uint8_t tx_filt_einfo;
    uint8_t tx_filt_pswords;
    uint8_t tx_atype;
    uint8_t tx_chan_type;
    uint8_t tx_supr_tdpkt;
    uint16_t tx_fetch_size;
    uint8_t tx_credit_count;
    uint16_t txcq_qnum;
    uint8_t tx_priority;
    uint8_t tx_qos;
    uint8_t tx_orderid;
    uint16_t fdepth;
    uint8_t tx_sched_priority;
    uint8_t tx_burst_size;
    uint8_t tx_tdtype;
    uint8_t extended_ch_type;
} QEMU_PACKED;

/*
 * PDK tisci_rm_udmap.h l.1276-1301, tisci_msg_rm_udmap_tx_multi_ch_cfg_req:
 * the TX_CH_CFG request (start_index, start_txcq_qnum in place of index,
 * txcq_qnum) followed by three bytes.
 */
struct TisciMsgRmUdmapTxMultiChCfgReq {
    struct TisciMsgRmUdmapTxChCfgReq ch;
    uint8_t num_ch;
    uint8_t ch_offset;
    uint8_t txcq_offset;
} QEMU_PACKED;

struct TisciMsgRmUdmapRxChCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t index;
    uint16_t rx_fetch_size;
    uint16_t rxcq_qnum;
    uint8_t rx_priority;
    uint8_t rx_qos;
    uint8_t rx_orderid;
    uint8_t rx_sched_priority;
    uint16_t flowid_start;
    uint16_t flowid_cnt;
    uint8_t rx_pause_on_err;
    uint8_t rx_atype;
    uint8_t rx_chan_type;
    uint8_t rx_ignore_short;
    uint8_t rx_ignore_long;
    uint8_t rx_burst_size;
} QEMU_PACKED;

struct TisciMsgRmUdmapFlowCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t flow_index;
    uint8_t rx_einfo_present;
    uint8_t rx_psinfo_present;
    uint8_t rx_error_handling;
    uint8_t rx_desc_type;
    uint16_t rx_sop_offset;
    uint16_t rx_dest_qnum;
    uint8_t rx_src_tag_hi;
    uint8_t rx_src_tag_lo;
    uint8_t rx_dest_tag_hi;
    uint8_t rx_dest_tag_lo;
    uint8_t rx_src_tag_hi_sel;
    uint8_t rx_src_tag_lo_sel;
    uint8_t rx_dest_tag_hi_sel;
    uint8_t rx_dest_tag_lo_sel;
    uint16_t rx_fdq0_sz0_qnum;
    uint16_t rx_fdq1_qnum;
    uint16_t rx_fdq2_qnum;
    uint16_t rx_fdq3_qnum;
    uint8_t rx_ps_location;
} QEMU_PACKED;

/* PDK tisci_rm_udmap.h, tisci_msg_rm_udmap_flow_size_thresh_cfg_req. */
struct TisciMsgRmUdmapFlowSizeThreshCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t flow_index;
    uint16_t rx_size_thresh[3];
    uint16_t rx_fdq0_sz_qnum[3];
    uint8_t rx_size_thresh_en;
} QEMU_PACKED;

/* PDK tisci_rm_udmap.h, tisci_msg_rm_udmap_gcfg_cfg_req. */
struct TisciMsgRmUdmapGcfgCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint32_t perf_ctrl;
    uint32_t emu_ctrl;
    uint32_t psil_to;
    uint32_t rflowfwstat;
} QEMU_PACKED;

/* PDK tisci_rm_ra.h, tisci_msg_rm_ring_mon_cfg_req. */
struct TisciMsgRmRingMonCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t index;
    uint8_t source;
    uint8_t mode;
    uint16_t queue;
    uint32_t data0_val;
    uint32_t data1_val;
} QEMU_PACKED;

/* PDK tisci_rm_proxy.h, tisci_msg_rm_proxy_cfg_req. */
struct TisciMsgRmProxyCfgReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t index;
} QEMU_PACKED;

/* PDK tisci_rm_psil.h, tisci_msg_rm_psil_read_req and _write_req. */
struct TisciMsgRmPsilRwReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t thread;
    uint16_t taddr;
    uint32_t data;              /* write only */
} QEMU_PACKED;

/* PDK tisci_rm_psil.h l.298-308, tisci_msg_rm_psil_multi_ch_write_req. */
struct TisciMsgRmPsilMultiChWriteReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t nav_id;
    uint16_t thread;
    uint16_t num_threads;
    uint16_t stride;
    uint16_t taddr;
    uint32_t data;
    uint32_t mask;
    uint16_t rsvd;
} QEMU_PACKED;

/* PDK tisci_rm_udmap.h l.2047-2054, tisci_msg_rm_udmap_flow_delegate_req. */
struct TisciMsgRmUdmapFlowDelegateReq {
    TISciMsgHdr hdr;
    uint32_t valid_params;
    uint16_t dev_id;
    uint16_t flow_index;
    uint8_t delegated_host;
    uint8_t clear;
} QEMU_PACKED;

struct TisciMsgPsilPairReq {
    TISciMsgHdr hdr;
    uint32_t nav_id;
    uint32_t src_thread;
    uint32_t dst_thread;
} QEMU_PACKED;

/* In ti-dmsc.c: a header-only ACK, or a NAK for @nak_why if not NULL. */
void ti_dmsc_answer(TIDmscClient *client, const TISciMsgHdr *hdr,
                    const char *nak_why);

/* In ti-dmsc.c: send @msg (a TISCI header and payload) as an ACK. */
void ti_dmsc_answer_msg(TIDmscClient *client, void *msg, size_t nbytes);

/*
 * In ti-dmsc-auth.c, called from ti-dmsc.c's realize: PROC_AUTH_BOOT_IMAGE
 * and PROC_REPLAY_CERT on HS devices; false and @errp on a bad property.
 */
bool ti_dmsc_auth_register(TIDmscState *s, Error **errp);

/*
 * In ti-dmsc-otp.c, called from ti-dmsc.c's realize and reset: the OTP
 * messages (READ_OTP_MMR ... WRITE_KEYREV); false and @errp on a bad
 * property. Reset clears the global soft lock only (OTP is permanent).
 */
bool ti_dmsc_otp_register(TIDmscState *s, Error **errp);
void ti_dmsc_otp_reset(TIDmscState *s);

/* In ti-dmsc-navss.c, called from ti-dmsc.c's instance_init and realize. */
/*
 * A UDMAP as an RM_IRQ_SET event source (src_id @dev, its TISCI id): the
 * linked UDMAP or NULL; *@owned whether event index @index is a channel
 * in host @host's TX or RX channel rows (ti_k3_udmap_event_chan()).
 */
/*
 * The BCDMA CSI as an RM_IRQ_SET source: the linked BCDMA whose INTA is
 * @ia_id, when @src_id is that INTA (TI Linux's unmapped events,
 * irq-ti-sci-inta.c:120-140) and @index one of its event indices; *slot
 * the event's slot, -1 unless @host owns the event's channel.
 */
struct TIJ784S4BcdmaCsiState *ti_dmsc_navss_event_bcdma(TIDmscState *s,
                                                        uint32_t src_id,
                                                        uint32_t ia_id,
                                                        uint8_t host,
                                                        uint32_t index,
                                                        int *slot);

/*
 * RM_RING_CFG of a ring of the linked BCDMA: false if @nav_id is not
 * the BCDMA (nothing answered); else answered (ACK or NAK).
 */
bool ti_dmsc_navss_bcdma_ring_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                                  uint32_t valid, uint16_t nav_id,
                                  uint16_t index, uint32_t addr_lo,
                                  uint32_t addr_hi, uint32_t count,
                                  uint8_t mode, uint8_t size, uint8_t asel);

TIK3UdmapState *ti_dmsc_navss_event_udmap(TIDmscState *s, uint32_t dev,
                                          uint8_t host, uint32_t index,
                                          bool *owned);

/*
 * Whether global event @gevt is a channel trigger of UDMAP @u (TISCI
 * J784S4 "Global Events": NAVSS0_UDMAP_0 TRIGGER 49152-50175,
 * MCU_NAVSS0_UDMAP_0 TRIGGER 56320-56575; TRM Table 10-114: Tx channels'
 * two triggers first, then the Rx channels') of a channel @host owns: the
 * global_event an OES-form RM_IRQ_SET may program for chaining.
 */
bool ti_dmsc_navss_udmap_trigger(TIDmscState *s, TIK3UdmapState *u,
                                 uint8_t host, uint32_t gevt);

void ti_dmsc_navss_init(Object *obj);
void ti_dmsc_navss_register(TIDmscState *s);

#endif /* HW_MISC_TI_DMSC_NAVSS_H */
