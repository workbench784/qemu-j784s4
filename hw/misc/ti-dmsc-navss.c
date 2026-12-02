/*
 * TI DMSC model: the NAVSS resource-management messages
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Also the PDK-only ones (FLOW_SIZE_THRESH_CFG, GCFG_CFG, RING_MON_CFG,
 * PROXY_CFG, PSIL_READ/WRITE) and the J7 ones behind QUERY_FW_CAPS bit
 * 16 (TX_MULTI_CH_CFG, PSIL_MULTI_CH_WRITE) and FLOW_DELEGATE, each with
 * its TISCI page cited at its handler.
 *
 * RM_UDMAP_TX_CH_CFG, RM_UDMAP_RX_CH_CFG, RM_UDMAP_FLOW_CFG, RM_PSIL_PAIR
 * and RM_PSIL_UNPAIR, as TI's device manager answers them for Linux's
 * k3-udma (Linux v7.3 drivers/dma/ti/k3-udma.c and drivers/firmware/
 * ti_sci.c, TI's 11.02.18 alike; read as a reference only). The firmware
 * writes the UDMAP's channel, flow and PSI-L configuration registers on
 * these; here the DMSC calls the UDMAP model (hw/dma/ti-k3-udmap.c).
 *
 * Checks, each a NAK when it fails (a choice: TISCI BOARDCFG_RM,
 * "Resource Assignment Validation", says the RM drivers check the board
 * configuration's ranges; which checks a request gets, and in what order,
 * not found in the TISCI pages held, downloads/tisci-rm-doc: BOARDCFG_RM,
 * core, hosts, interrupt_cfg, resasg_types, rm_irq; no UDMAP page held):
 *  - nav_id is a linked UDMAP's TISCI device (channels, flows) or its
 *    NAVSS's (PSI-L);
 *  - the channel index is in one of the requesting host's rows of the
 *    UDMAP's channel subtypes (TX 0xd-0x10, RX 0xa-0xc; TISCI
 *    resasg_types.html), a flow in its RX_FLOW_COMMON rows (subtype 0) or
 *    the default flow of a host's rchan; rings named (CQ, flow
 *    destination and free queues) in the host's rows of the ring
 *    accelerator (subtypes 1-8); RX flowid_start/cnt in the host's flows
 *    (a count of 0, as Linux sends for block copy, checks nothing);
 *    everywhere a HOST_ID_ALL row counts as the host's own (host_owns());
 *  - the UDMAP takes the values (channel type known, see the model).
 * PSI-L: the source thread is a host's tchan or a registered endpoint's
 * source thread, the destination a host's rchan or a registered
 * endpoint's destination thread (ti_k3_udmap_psil_register(): the
 * peripheral models that exist, such as CPSW), not two endpoint threads;
 * the UDMAP records the pair and tells the endpoint. A thread of an
 * endpoint that is not modelled (McASP, ...) is NAKed and logged
 * as unimplemented, as a pairing would promise a data path that does not
 * exist (a choice; the real firmware pairs them). TI's firmware's own
 * checks on endpoint threads (which host may pair them) are not known;
 * only the UDMA channel side is checked against the host's rows.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-dmsc-navss.h"
#include "hw/misc/ti-j784s4-bcdma-csi.h"
#include "trace.h"

/* TISCI resasg subtypes of a UDMAP and of a ring accelerator. */
static const uint8_t tx_chan_subtypes[] = { 0xd, 0xe, 0xf, 0x10 };
static const uint8_t rx_chan_subtypes[] = { 0xa, 0xb, 0xc };
#define RX_FLOW_COMMON          0
#define UDMAP_GLOBAL_CONFIG     0x03
/* TISCI BOARDCFG_RM: a row of HOST_ID_ALL (128) is every host's. */
#define HOST_ID_ALL             128
#define RA_MONITORS             0x0b
#define PROXY_PROXIES           0x00
#define RING_SUBTYPE_FIRST      1
#define RING_SUBTYPE_LAST       8
/*
 * TISCI_MSG_VALUE_RM_NULL_RING_TYPE (PDK sciclient soc/V6
 * sciclient_fmwMsgParams.h l.273-276, "Null Ring type"): a channel
 * configured with no completion queue. PDK's Udma_chConfigTx() sends it
 * as txcq_qnum for a TX channel with no teardown CQ (udma_ch.c l.375-379,
 * with tx_supr_tdpkt set), TI Linux's k3_udma_glue_cfg_rx_chn() as
 * rxcq_qnum (k3-udma-glue.c l.702).
 * HW-VERIFY(tisci): RM_UDMAP_TX_CH_CFG and RX_CH_CFG take txcq_qnum/rxcq_qnum 0xFFFF (no completion queue) without an ownership check and ACK; TI: TISCI rm_udmap says only "the specified completion queue must be assigned to the host", silent on 0xFFFF; PDK names it TISCI_MSG_VALUE_RM_NULL_RING_TYPE and sends it; check: from host 3 (MCU_0_R5_0) send 0x1205 for an MCU UDMAP tchan of its range with valid_params 0x7fff and txcq_qnum 0xFFFF: ACK, and TCHAN_TCQ reads 0xFFFF
 */
#define NAVSS_NULL_RING         0xffff

/*
 * @host may use @index of @dev's @subtype: a row of its own, or a row of
 * HOST_ID_ALL. TISCI BOARDCFG_RM, "Static Resource Assignment
 * Configurations", open access assignments: "The HOST_ID_ALL host ID can
 * be used to assign a range of resources for use by all host IDs. In this
 * case, the firewall is configured to allow all hosts to access a
 * resource"; "Management of resources within a range assigned to
 * HOST_ID_ALL is performed by the user application." TI's PDK UDMA
 * (Udma_rmInit) takes its RX flows from the HOST_ID_ALL range when the
 * host has none of its own (TI's rm-cfg.yaml: RX_FLOW_COMMON of
 * NAVSS0_UDMAP_0 only for hosts 12, 13 and HOST_ID_ALL 114-223), and
 * names them in RX_CH_CFG's flowid range (ETHFW on MAIN_0_R5_0).
 */
/* HW-VERIFY(tisci): a resource in a HOST_ID_ALL row of the RM board configuration passes the ownership checks of every host's RM_UDMAP_*, RING_CFG, RING_MON_CFG, PROXY_CFG and BCDMA messages (channels, rings, flows, flowid ranges), as a row of its own would; TI: BOARDCFG_RM open access assignments: "for use by all host IDs ... the firewall is configured to allow all hosts to access a resource"; rm_udmap RX_CH_CFG flowid_start: "The additional flows must be assigned to the host, or a subordinate of the host" (HOST_ID_ALL not named there); check: on an EVM with TI's rm-cfg, from Linux (host 12) or ETHFW (host 35) send RM_UDMAP_RX_CH_CFG (0x1215) for one of the host's rchans with flowid_start 114, flowid_cnt 4, valid bits 9 and 10: an ACK means the model is right */
static bool host_owns(TIDmscState *s, uint16_t dev, uint8_t subtype,
                      uint8_t host, uint32_t index)
{
    return ti_dmsc_rm_table_owns(s->rm, dev, subtype, host, index) ||
           ti_dmsc_rm_table_owns(s->rm, dev, subtype, HOST_ID_ALL, index);
}

static bool owns_any(TIDmscState *s, uint16_t dev, const uint8_t *subtypes,
                     size_t n, uint8_t host, uint32_t index)
{
    for (size_t i = 0; i < n; i++) {
        if (host_owns(s, dev, subtypes[i], host, index)) {
            return true;
        }
    }
    return false;
}

static bool owns_tchan(TIDmscState *s, TIK3UdmapState *u, uint8_t host,
                       uint32_t ch)
{
    return owns_any(s, u->tisci_dev_id, tx_chan_subtypes,
                    ARRAY_SIZE(tx_chan_subtypes), host, ch);
}

static bool owns_rchan(TIDmscState *s, TIK3UdmapState *u, uint8_t host,
                       uint32_t ch)
{
    return owns_any(s, u->tisci_dev_id, rx_chan_subtypes,
                    ARRAY_SIZE(rx_chan_subtypes), host, ch);
}

static bool owns_ring(TIDmscState *s, TIK3UdmapState *u, uint8_t host,
                      uint32_t ring)
{
    for (uint8_t st = RING_SUBTYPE_FIRST; st <= RING_SUBTYPE_LAST; st++) {
        if (host_owns(s, u->ringacc_dev_id, st, host, ring)) {
            return true;
        }
    }
    return false;
}

static int flow_dlg_find(TIDmscState *s, uint16_t dev, uint16_t flow)
{
    uint32_t key = (uint32_t)dev << 16 | flow;

    for (uint32_t i = 0; i < s->flow_dlg_count; i++) {
        if (s->flow_dlg_key[i] == key) {
            return i;
        }
    }
    return -1;
}

/*
 * A flow the host may configure: its RX_FLOW_COMMON rows, the default
 * flow of one of its rchans, or a common flow its owner delegated to it
 * (RM_UDMAP_FLOW_DELEGATE, rm_udmap.txt l.1005-1009).
 */
static bool owns_flow(TIDmscState *s, TIK3UdmapState *u, uint8_t host,
                      uint32_t flow)
{
    int d;

    if (host_owns(s, u->tisci_dev_id, RX_FLOW_COMMON, host, flow) ||
        (flow < u->eng.num_rchans && owns_rchan(s, u, host, flow))) {
        return true;
    }
    d = flow <= UINT16_MAX ? flow_dlg_find(s, u->tisci_dev_id, flow) : -1;
    return d >= 0 && s->flow_dlg_host[d] == host;
}

static TIK3UdmapState *udmap_by_dev(TIDmscState *s, uint32_t dev)
{
    for (int i = 0; i < TI_DMSC_MAX_UDMAPS; i++) {
        if (s->udmap[i] && s->udmap[i]->tisci_dev_id == dev) {
            return s->udmap[i];
        }
    }
    return NULL;
}

static TIK3UdmapState *udmap_by_navss(TIDmscState *s, uint32_t dev)
{
    for (int i = 0; i < TI_DMSC_MAX_UDMAPS; i++) {
        if (s->udmap[i] && s->udmap[i]->navss_dev_id == dev) {
            return s->udmap[i];
        }
    }
    return NULL;
}

/* The request in a zeroed buffer, however short the message was. */
#define REQ(type, name)                                                 \
    type name = { 0 };                                                  \
    memcpy(&name, words, MIN(sizeof(name), nwords * sizeof(uint32_t)))

static TIK3UdmapChCfg tx_ch_cfg_of(const struct TisciMsgRmUdmapTxChCfgReq *r)
{
    TIK3UdmapChCfg cfg = {
        .valid = r->valid_params,
        .pause_on_err = r->tx_pause_on_err,
        .atype = r->tx_atype,
        .chan_type = r->tx_chan_type,
        .fetch_size = r->tx_fetch_size,
        .cq_qnum = r->txcq_qnum,
        .priority = r->tx_priority,
        .qos = r->tx_qos,
        .orderid = r->tx_orderid,
        .sched_priority = r->tx_sched_priority,
        .burst_size = r->tx_burst_size,
        .filt_einfo = r->tx_filt_einfo,
        .filt_pswords = r->tx_filt_pswords,
        .supr_tdpkt = r->tx_supr_tdpkt,
        .credit_count = r->tx_credit_count,
        .fdepth = r->fdepth,
        .tdtype = r->tx_tdtype,
        .ext_ch_type = r->extended_ch_type,
    };
    return cfg;
}

/*
 * The BCDMA CSI (TISCI 281, hw/misc/ti-j784s4-bcdma-csi.c), linked as
 * "bcdma0".  Its RM rows (rm-cfg.yaml, ti-dmsc-j784s4-rm.c; subtype
 * names TISCI resasg_types.html): 0x21 BCDMA_SPLIT_TR_RX_CHAN (rchans,
 * the dtb's ti,sci-rm-range-rchan), 0x22 BCDMA_SPLIT_TR_TX_CHAN, 0x0e
 * BCDMA_RING_SPLIT_TR_RX_CHAN (rings 16-47), 0x0f ..._TX_CHAN (0-15).
 * Linux's requests (TI 11.02.18 k3-udma.c:947-965, 1218-1330;
 * k3-ringacc.c): RX_CH_CFG / TX_CH_CFG with nav_id 281, RM_RING_CFG with
 * nav_id 281 and the channel's ring, PSIL_PAIR on the NAVSS (280) of
 * a CSI_RX_IF context thread with 0xa000 + rchan, RM_IRQ_SET of the
 * unmapped events (ti_dmsc_navss_event_bcdma()).  What the firmware
 * checks beyond the host's rows is not in TISCI's documents; the model
 * checks the rows and the BCDMA's register rules (the model's choice).
 */
#define BCDMA_RCHAN_SUBTYPE     0x21
#define BCDMA_TCHAN_SUBTYPE     0x22
#define BCDMA_RX_RING_SUBTYPE   0x0e
#define BCDMA_TX_RING_SUBTYPE   0x0f
/* CSI_RX_IF0-2 context threads (TI k3-psil-j784s4.c:130-225). */
#define CSI_RX_THREAD_FIRST     0x4940
#define CSI_RX_THREAD_COUNT     0x60

static TIJ784S4BcdmaCsiState *bcdma_by_dev(TIDmscState *s, uint32_t dev)
{
    return s->bcdma && s->bcdma->tisci_dev_id == dev ? s->bcdma : NULL;
}

static bool bcdma_owns_chan(TIDmscState *s, TIJ784S4BcdmaCsiState *b,
                            uint8_t host, bool rx, uint32_t ch)
{
    return host_owns(s, b->tisci_dev_id,
                     rx ? BCDMA_RCHAN_SUBTYPE : BCDMA_TCHAN_SUBTYPE, host, ch);
}

static void bcdma_ch_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                         TIJ784S4BcdmaCsiState *b, bool rx, uint16_t ch,
                         uint32_t valid, uint8_t pause_on_err,
                         uint8_t atype, uint8_t chan_type,
                         uint8_t burst_size, uint8_t ignore_long,
                         uint8_t tdtype, uint8_t supr_tdpkt)
{
    if (!bcdma_owns_chan(client->dmsc, b, hdr->host, rx, ch)) {
        ti_dmsc_answer(client, hdr, rx ? "BCDMA rchan not the host's" :
                       "BCDMA tchan not the host's");
    } else if (!ti_bcdma_csi_ch_cfg(b, rx, ch, valid, pause_on_err, atype,
                                    chan_type, burst_size, ignore_long,
                                    tdtype, supr_tdpkt)) {
        ti_dmsc_answer(client, hdr, "BCDMA channel enabled or not TR type");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
}

bool ti_dmsc_navss_bcdma_ring_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                                  uint32_t valid, uint16_t nav_id,
                                  uint16_t index, uint32_t addr_lo,
                                  uint32_t addr_hi, uint32_t count,
                                  uint8_t mode, uint8_t size, uint8_t asel)
{
    TIDmscState *s = client->dmsc;
    TIJ784S4BcdmaCsiState *b = bcdma_by_dev(s, nav_id);

    if (!b) {
        return false;
    }
    if (!host_owns(s, nav_id, BCDMA_RX_RING_SUBTYPE, hdr->host, index) &&
        !host_owns(s, nav_id, BCDMA_TX_RING_SUBTYPE, hdr->host, index)) {
        ti_dmsc_answer(client, hdr, "index is not one of the host's "
                       "BCDMA rings");
    } else if (!ti_bcdma_csi_ring_cfg(b, index, valid, addr_lo, addr_hi,
                                      count, mode, size, asel)) {
        ti_dmsc_answer(client, hdr, "BCDMA ring: not ring mode or not "
                       "8-byte elements");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
    return true;
}

TIJ784S4BcdmaCsiState *ti_dmsc_navss_event_bcdma(TIDmscState *s,
                                                 uint32_t src_id,
                                                 uint32_t ia_id,
                                                 uint8_t host,
                                                 uint32_t index, int *slot)
{
    TIJ784S4BcdmaCsiState *b = s->bcdma;
    bool rx;
    uint32_t ch;

    *slot = -1;
    if (!b || !s->rm || src_id != ia_id || b->inta_dev_id != ia_id) {
        return NULL;
    }
    *slot = ti_bcdma_csi_event_slot(index, &rx, &ch);
    if (*slot >= 0 && !bcdma_owns_chan(s, b, host, rx, ch)) {
        *slot = -1;
    }
    return b;
}

/*
 * PSI-L pair/unpair of a CSI_RX_IF context thread with a BCDMA rchan, or
 * of a BCDMA tchan with a CSI_TX_IF destination thread (TRM 10.2.9.2.4
 * Tables 10-141, 10-146: 0xc900-0xc93f).
 */
static bool bcdma_psil(TIDmscClient *client, TISciMsgHdr *hdr, bool pair,
                       uint32_t nav_id, uint32_t src, uint32_t dst)
{
    TIDmscState *s = client->dmsc;
    TIJ784S4BcdmaCsiState *b = s->bcdma;
    uint32_t rbase = TI_BCDMA_CSI_PSIL_BASE | TI_BCDMA_CSI_PSIL_DST;
    bool src_bc = src >= TI_BCDMA_CSI_PSIL_BASE &&
                  src - TI_BCDMA_CSI_PSIL_BASE < TI_BCDMA_CSI_NUM_TCHAN;
    bool dst_bc = dst >= rbase && dst - rbase < TI_BCDMA_CSI_NUM_RCHAN;

    if (!b || b->navss_dev_id != nav_id || !(src_bc || dst_bc)) {
        return false;
    }
    if (src_bc) {
        uint32_t ch = src - TI_BCDMA_CSI_PSIL_BASE;

        if (dst - TI_BCDMA_CSI_TX_PEER_FIRST >= TI_BCDMA_CSI_NUM_TX_PEERS) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-dmsc: PSI-L %s 0x%04x -> "
                          "0x%04x: a BCDMA CSI tchan pairs only with a "
                          "CSI_TX_IF thread (0xc900-0xc93f), NAK\n",
                          pair ? "pair" : "unpair", src, dst);
            ti_dmsc_answer(client, hdr, "thread of another endpoint");
        } else if (!bcdma_owns_chan(s, b, hdr->host, false, ch)) {
            ti_dmsc_answer(client, hdr, "channel thread not the host's");
        } else if (!ti_bcdma_csi_psil_tx(b, pair, ch, dst)) {
            ti_dmsc_answer(client, hdr, pair ? "a thread is paired elsewhere" :
                           "threads not paired");
        } else {
            ti_dmsc_answer(client, hdr, NULL);
        }
        return true;
    }
    if (src - CSI_RX_THREAD_FIRST >= CSI_RX_THREAD_COUNT) {
        qemu_log_mask(LOG_UNIMP, "ti-dmsc: PSI-L %s 0x%04x -> 0x%04x: "
                      "BCDMA CSI pairs only a CSI_RX_IF context thread "
                      "(0x4940-0x499f) with an rchan, NAK\n",
                      pair ? "pair" : "unpair", src, dst);
        ti_dmsc_answer(client, hdr, "thread of an unmodelled endpoint");
    } else if (!bcdma_owns_chan(s, b, hdr->host, true, dst - rbase)) {
        ti_dmsc_answer(client, hdr, "channel thread not the host's");
    } else if (!ti_bcdma_csi_psil(b, pair, dst - rbase, src)) {
        ti_dmsc_answer(client, hdr, pair ? "a thread is paired elsewhere" :
                       "threads not paired");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
    return true;
}

static void navss_tx_ch_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                            uint16_t thread_id, const uint32_t *words,
                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapTxChCfgReq, req);
    TIK3UdmapChCfg cfg = tx_ch_cfg_of(&req);
    TIK3UdmapState *u;

    trace_dmsc_navss_ch_cfg("TX", hdr->host, req.nav_id, req.index,
                            req.valid_params, req.tx_chan_type,
                            req.txcq_qnum);
    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
    } else if (bcdma_by_dev(s, req.nav_id)) {
        bcdma_ch_cfg(client, hdr, s->bcdma, false, req.index,
                     req.valid_params, req.tx_pause_on_err, req.tx_atype,
                     req.tx_chan_type, req.tx_burst_size, 0, req.tx_tdtype,
                     req.tx_supr_tdpkt);
    } else if (!(u = udmap_by_dev(s, req.nav_id))) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled UDMAP");
    } else if (!owns_tchan(s, u, hdr->host, req.index)) {
        ti_dmsc_answer(client, hdr, "tchan not the host's");
    } else if ((cfg.valid & TI_K3_UDMAP_CH_CQ_QNUM) &&
               cfg.cq_qnum != NAVSS_NULL_RING &&
               !owns_ring(s, u, hdr->host, cfg.cq_qnum)) {
        ti_dmsc_answer(client, hdr, "completion ring not the host's");
    } else if (!ti_k3_udmap_tx_ch_cfg(u, req.index, &cfg)) {
        ti_dmsc_answer(client, hdr, "tchan or its type refused");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
}

static void navss_rx_ch_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                            uint16_t thread_id, const uint32_t *words,
                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapRxChCfgReq, req);
    TIK3UdmapChCfg cfg = {
        .valid = req.valid_params,
        .pause_on_err = req.rx_pause_on_err,
        .atype = req.rx_atype,
        .chan_type = req.rx_chan_type,
        .fetch_size = req.rx_fetch_size,
        .cq_qnum = req.rxcq_qnum,
        .priority = req.rx_priority,
        .qos = req.rx_qos,
        .orderid = req.rx_orderid,
        .sched_priority = req.rx_sched_priority,
        .burst_size = req.rx_burst_size,
        .flowid_start = req.flowid_start,
        .flowid_cnt = req.flowid_cnt,
        .ignore_short = req.rx_ignore_short,
        .ignore_long = req.rx_ignore_long,
    };
    bool flows_ok = true;
    TIK3UdmapState *u;

    trace_dmsc_navss_ch_cfg("RX", hdr->host, req.nav_id, req.index,
                            req.valid_params, req.rx_chan_type,
                            req.rxcq_qnum);
    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    if (bcdma_by_dev(s, req.nav_id)) {
        bcdma_ch_cfg(client, hdr, s->bcdma, true, req.index,
                     req.valid_params, req.rx_pause_on_err, req.rx_atype,
                     req.rx_chan_type, req.rx_burst_size,
                     req.rx_ignore_long, 0, 0);
        return;
    }
    u = udmap_by_dev(s, req.nav_id);
    if (u && (cfg.valid & TI_K3_UDMAP_RX_FLOWID_CNT)) {
        for (uint32_t f = 0; f < cfg.flowid_cnt && flows_ok; f++) {
            flows_ok = owns_flow(s, u, hdr->host, cfg.flowid_start + f);
        }
    }
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled UDMAP");
    } else if (!owns_rchan(s, u, hdr->host, req.index)) {
        ti_dmsc_answer(client, hdr, "rchan not the host's");
    } else if ((cfg.valid & TI_K3_UDMAP_CH_CQ_QNUM) &&
               cfg.cq_qnum != NAVSS_NULL_RING &&
               !owns_ring(s, u, hdr->host, cfg.cq_qnum)) {
        /*
         * 0xffff is "no completion queue": what k3_udma_glue_cfg_rx_chn()
         * sends for packet RX (TI 11.02.18 k3-udma-glue.c l.702, "can't
         * support rxcq_qnum ... with current sysfw"), so taken.
         */
        ti_dmsc_answer(client, hdr, "completion ring not the host's");
    } else if (!flows_ok) {
        ti_dmsc_answer(client, hdr, "flowid range not the host's");
    } else if (!ti_k3_udmap_rx_ch_cfg(u, req.index, &cfg)) {
        ti_dmsc_answer(client, hdr, "rchan or its type refused");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
}

static void navss_flow_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                           uint16_t thread_id, const uint32_t *words,
                           size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapFlowCfgReq, req);
    TIK3UdmapFlow f = {
        .einfo_present = req.rx_einfo_present,
        .psinfo_present = req.rx_psinfo_present,
        .error_handling = req.rx_error_handling,
        .desc_type = req.rx_desc_type,
        .sop_offset = req.rx_sop_offset,
        .dest_qnum = req.rx_dest_qnum,
        .src_tag_hi = req.rx_src_tag_hi,
        .src_tag_lo = req.rx_src_tag_lo,
        .dest_tag_hi = req.rx_dest_tag_hi,
        .dest_tag_lo = req.rx_dest_tag_lo,
        .src_tag_hi_sel = req.rx_src_tag_hi_sel,
        .src_tag_lo_sel = req.rx_src_tag_lo_sel,
        .dest_tag_hi_sel = req.rx_dest_tag_hi_sel,
        .dest_tag_lo_sel = req.rx_dest_tag_lo_sel,
        .fdq_qnum = { req.rx_fdq0_sz0_qnum, req.rx_fdq1_qnum,
                      req.rx_fdq2_qnum, req.rx_fdq3_qnum },
        .ps_location = req.rx_ps_location,
    };
    /* valid_params bit 5 dest_qnum, bits 14-17 the free queues. */
    bool rings_ok = true;
    TIK3UdmapState *u;

    trace_dmsc_navss_flow_cfg(hdr->host, req.nav_id, req.flow_index,
                              req.valid_params);
    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    /*
     * A queue number of 0xffff (TISCI_MSG_VALUE_RM_UDMAP_QNUM_SUPPRESS,
     * PDK tisci_rm_udmap.h l.229-232: "Value used to suppress usage of
     * ring-based UDMAP channel parameters") is no ring and needs no
     * ownership: TI's Linux sends it with the valid bits set for a remote
     * RX flow at configuration and at disable, and its real rings only at
     * enable (11.02.18 k3-udma-glue.c l.816-822, 1346-1347, 1386-1387;
     * ti-cpsw-proxy-client on ETHFW's flow 114). It is stored as given
     * (the flow then has no queue). HW-VERIFY(tisci): RM_UDMAP_FLOW_CFG
     * with rx_dest_qnum or rx_fdqN_qnum 0xffff and its valid bit set is
     * ACKed and programs 0xffff into RFLOW_RFA/RFC/RFD (no queue); TI:
     * PDK tisci_rm_udmap.h l.229-232 names the suppress value only, TISCI
     * rm_udmap FLOW_CFG says the queue "must be valid ... and must be
     * owned by the host"; check: from Linux (host 12) send 0x1230 for an
     * owned flow with valid_params 0x3c020, rx_dest_qnum and the four
     * fdq qnums 0xffff: an ACK, then RFLOW_RFA bits 15:0 read 0xffff.
     */
    u = udmap_by_dev(s, req.nav_id);
    if (u) {
        if ((req.valid_params & (1U << 5)) && f.dest_qnum != 0xffff) {
            rings_ok = owns_ring(s, u, hdr->host, f.dest_qnum);
        }
        for (int i = 0; i < 4 && rings_ok; i++) {
            if ((req.valid_params & (1U << (14 + i))) &&
                f.fdq_qnum[i] != 0xffff) {
                rings_ok = owns_ring(s, u, hdr->host, f.fdq_qnum[i]);
            }
        }
    }
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled UDMAP");
    } else if (!owns_flow(s, u, hdr->host, req.flow_index)) {
        ti_dmsc_answer(client, hdr, "flow not the host's");
    } else if (!rings_ok) {
        ti_dmsc_answer(client, hdr, "a flow ring not the host's");
    } else if (!ti_k3_udmap_flow_cfg(u, req.flow_index, req.valid_params,
                                     &f)) {
        ti_dmsc_answer(client, hdr, "flow refused");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
}

static void navss_psil(TIDmscClient *client, TISciMsgHdr *hdr,
                       uint16_t thread_id, const uint32_t *words,
                       size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgPsilPairReq, req);
    bool pair = hdr->type == TISCI_MSG_RM_PSIL_PAIR;
    TIK3UdmapState *u, *us, *ud;
    uint32_t rbase;
    bool src_own, dst_own, src_ep, dst_ep;

    trace_dmsc_navss_psil(pair ? "PAIR" : "UNPAIR", hdr->host, req.nav_id,
                          req.src_thread, req.dst_thread);
    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    if (bcdma_psil(client, hdr, pair, req.nav_id, req.src_thread,
                   req.dst_thread)) {
        return;
    }
    u = udmap_by_navss(s, req.nav_id);
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled NAVSS");
        return;
    }
    /*
     * Either NAVSS's threads (TRM 5.5.26.2.2: "Endpoints in MCU_NAVSS0 can
     * be paired with NAVSS0 and vice versa"; TISCI rm_psil "within any
     * Navigator Subsystem on the device"; PDK's unit test 13853 pairs an
     * MCU UDMAP tchan with the main CPSW9G, 0x6028 -> 0xca00).
     */
    us = ti_k3_udmap_psil_holder(u, req.src_thread);
    ud = ti_k3_udmap_psil_holder(u, req.dst_thread);
    src_own = us && req.src_thread >= us->psil_base &&
              req.src_thread - us->psil_base < us->eng.num_tchans;
    rbase = ud ? ud->psil_base | TI_K3_PSIL_DST_THREAD : 0;
    dst_own = ud && req.dst_thread >= rbase &&
              req.dst_thread - rbase < ud->eng.num_rchans;
    src_ep = us && !(req.src_thread & TI_K3_PSIL_DST_THREAD) &&
             ti_k3_udmap_psil_is_endpoint(us, req.src_thread);
    dst_ep = ud && (req.dst_thread & TI_K3_PSIL_DST_THREAD) &&
             ti_k3_udmap_psil_is_endpoint(ud, req.dst_thread);
    if (!(src_own || src_ep) || !(dst_own || dst_ep)) {
        qemu_log_mask(LOG_UNIMP, "ti-dmsc: PSI-L %s 0x%04x -> 0x%04x: "
                      "a thread that is neither the UDMA's own nor a "
                      "modelled endpoint's, NAK\n", pair ? "pair" : "unpair",
                      req.src_thread, req.dst_thread);
        ti_dmsc_answer(client, hdr, "thread of an unmodelled endpoint");
    } else if (src_ep && dst_ep) {
        ti_dmsc_answer(client, hdr, "two endpoint threads, no UDMA channel");
    } else if ((src_own &&
                !owns_tchan(s, us, hdr->host,
                            req.src_thread - us->psil_base)) ||
               (dst_own &&
                !owns_rchan(s, ud, hdr->host, req.dst_thread - rbase))) {
        ti_dmsc_answer(client, hdr, "channel thread not the host's");
    } else if (!(pair ? ti_k3_udmap_psil_pair(u, req.src_thread,
                                              req.dst_thread) :
                 ti_k3_udmap_psil_unpair(u, req.src_thread,
                                         req.dst_thread))) {
        ti_dmsc_answer(client, hdr, pair ? "a thread is paired elsewhere" :
                       "threads not paired");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
}

/*
 * RM_UDMAP_FLOW_SIZE_THRESH_CFG (TISCI 12.02.03 rm/rm_udmap.html, held in
 * downloads/tisci-rm-doc-2026-11-29/rm_udmap.txt l.886-990): the flow must
 * be the host's, the size 1-3 free queues (valid bits 3-5) the host's
 * rings, rx_size_thresh_en no greater than
 * TISCI_MSG_VALUE_RM_UDMAP_RX_FLOW_SIZE_THRESH_MAX (7, PDK tisci_rm_udmap.h
 * l.670). The page names nav_id "SoC device ID of Navigator Subsystem";
 * the model takes the UDMAP's device as for RM_UDMAP_FLOW_CFG (a choice:
 * PDK's Sciclient passes what its caller gives).
 */
static void navss_flow_size_thresh_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                                       uint16_t thread_id,
                                       const uint32_t *words, size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapFlowSizeThreshCfgReq, req);
    TIK3UdmapFlow f = { .size_thresh_en = req.rx_size_thresh_en };
    TIK3UdmapState *u;
    bool rings_ok = true;

    for (int i = 0; i < 3; i++) {
        f.size_thresh[i] = req.rx_size_thresh[i];
        f.fdq0_sz_qnum[i] = req.rx_fdq0_sz_qnum[i];
    }
    trace_dmsc_navss_flow_cfg(hdr->host, req.nav_id, req.flow_index,
                              req.valid_params);
    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    u = udmap_by_dev(s, req.nav_id);
    for (int i = 0; u && i < 3 && rings_ok; i++) {
        if (req.valid_params & (1U << (3 + i))) {
            rings_ok = owns_ring(s, u, hdr->host, f.fdq0_sz_qnum[i]);
        }
    }
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled UDMAP");
    } else if (!owns_flow(s, u, hdr->host, req.flow_index)) {
        ti_dmsc_answer(client, hdr, "flow not the host's");
    } else if (!rings_ok) {
        ti_dmsc_answer(client, hdr, "a size queue not the host's");
    } else if ((req.valid_params & (1U << 6)) && req.rx_size_thresh_en > 7) {
        ti_dmsc_answer(client, hdr, "rx_size_thresh_en over 7");
    } else if (!ti_k3_udmap_flow_size_thresh_cfg(u, req.flow_index,
                                                 req.valid_params, &f)) {
        ti_dmsc_answer(client, hdr, "flow refused");
    } else {
        ti_dmsc_answer(client, hdr, NULL);
    }
}

/*
 * RM_UDMAP_GCFG_CFG (rm_udmap.txt l.1066-1115): "The GCFG region being
 * programmed must be assigned to the host" (resasg subtype
 * UDMAP_GLOBAL_CONFIG 0x03, index 0; TISCI resasg_types.html); "Individual
 * fields ... are not checked for correctness". Valid bits 0-3, PDK
 * tisci_rm_udmap.h l.696-711.
 */
static void navss_gcfg_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                           uint16_t thread_id, const uint32_t *words,
                           size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapGcfgCfgReq, req);
    TIK3UdmapState *u;

    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    u = udmap_by_dev(s, req.nav_id);
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled UDMAP");
    } else if (!host_owns(s, u->tisci_dev_id, UDMAP_GLOBAL_CONFIG,
                          hdr->host, 0)) {
        ti_dmsc_answer(client, hdr, "GCFG region not the host's");
    } else {
        ti_k3_udmap_gcfg_cfg(u, req.valid_params, req.perf_ctrl,
                             req.emu_ctrl, req.psil_to);
        ti_dmsc_answer(client, hdr, NULL);
    }
}

/*
 * RM_RING_MON_CFG (TISCI rm/rm_ra.html, rm_ra.txt l.198-262): the monitor
 * index must be the host's (resasg RA_MONITORS 0x0B of the ring
 * accelerator), the queue (valid bit 2) the host's ring. A valid request
 * programs the monitor's registers (read-only to the host: "The
 * channelized firewalls covering the ring monitor registers are configured
 * to allow the host read-only access"): source and mode into MON_CONTROL,
 * queue into MON_QUEUE, data0/1 into MON_DATA0/1 in threshold mode
 * (ti_k3_ringacc_mon_cfg()).
 */
static void navss_ring_mon_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                               uint16_t thread_id, const uint32_t *words,
                               size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmRingMonCfgReq, req);
    TIK3UdmapState *u = NULL;

    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    for (int i = 0; i < TI_DMSC_MAX_UDMAPS; i++) {
        if (s->udmap[i] && s->udmap[i]->ringacc_dev_id == req.nav_id) {
            u = s->udmap[i];
        }
    }
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled ring "
                       "accelerator");
    } else if (!host_owns(s, req.nav_id, RA_MONITORS, hdr->host,
                          req.index)) {
        ti_dmsc_answer(client, hdr, "ring monitor not the host's");
    } else if ((req.valid_params & (1U << 2)) &&
               !owns_ring(s, u, hdr->host, req.queue)) {
        ti_dmsc_answer(client, hdr, "monitored ring not the host's");
    } else {
        ti_dmsc_answer(client, hdr,
                       ti_k3_ringacc_mon_cfg(u->ringacc, req.index,
                                             req.valid_params, req.source,
                                             req.mode, req.queue,
                                             req.data0_val, req.data1_val) ?
                       NULL : "ring monitor index out of range");
    }
}

/*
 * RM_PROXY_CFG (TISCI rm/rm_proxy.html): the proxy index must be the
 * host's (resasg PROXY_PROXIES 0x00 of NAVSS0_PROXY_0 0x138 or
 * MCU_NAVSS0_PROXY0 0x147, TISCI resasg_types.html for the J784S4). The
 * ring proxies are not modelled: a valid request is ACKed with no
 * effect and logged as unimplemented, a stub.
 */
#define J784S4_DEV_NAVSS0_PROXY_0       0x138
#define J784S4_DEV_MCU_NAVSS0_PROXY0    0x147

static void navss_proxy_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                            uint16_t thread_id, const uint32_t *words,
                            size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmProxyCfgReq, req);

    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
    } else if (req.nav_id != J784S4_DEV_NAVSS0_PROXY_0 &&
               req.nav_id != J784S4_DEV_MCU_NAVSS0_PROXY0) {
        ti_dmsc_answer(client, hdr, "nav_id is not a ring proxy");
    } else if (!host_owns(s, req.nav_id, PROXY_PROXIES, hdr->host,
                          req.index)) {
        ti_dmsc_answer(client, hdr, "proxy not the host's");
    } else {
        /*
         * TISCI rm_proxy: "The proxy target data control region
         * channelized firewalls are configured to give the assigned host
         * read and write access" (its error-event windows, "only ... DMSC
         * write access", stay as booted).
         */
        ti_dmsc_fwl_rm_grant_at_cfg(s, (req.nav_id & 0x3ff) << 6 |
                                    PROXY_PROXIES, req.index);
        qemu_log_mask(LOG_UNIMP, "ti-dmsc: RM_PROXY_CFG proxy %u of 0x%x: "
                      "ring proxies not modelled, ACK with the firewall "
                      "grant only\n", req.index, req.nav_id);
        ti_dmsc_answer(client, hdr, NULL);
    }
}

/*
 * RM_PSIL_READ / RM_PSIL_WRITE (TISCI rm/rm_psil.html, rm_psil.txt
 * l.181-266): a PSI-L thread configuration register (taddr) of a thread
 * of the NAVSS nav_id. A stub: the model has no PSI-L thread configuration
 * register space (the UDMAP keeps pairs only), so a write is stored
 * (TI_DMSC_PSIL_REGS of them) and ACKed, a read answers the stored value
 * or 0 for a register never written, both logged as unimplemented. The
 * thread must be the host's tchan/rchan or a thread a modelled endpoint
 * registered (as for RM_PSIL_PAIR); the firmware's check on taddr: not
 * in the page.
 */
/*
 * A PSI-L thread RM_PSIL_READ/WRITE may reach: the thread of one of the
 * host's tchans or rchans, or a registered endpoint's thread.
 */
static bool psil_thread_owned(TIDmscState *s, TIK3UdmapState *u,
                              uint8_t host, uint32_t thread)
{
    uint32_t base = u->psil_base | (thread & TI_K3_PSIL_DST_THREAD);

    if (thread >= base && !(thread & TI_K3_PSIL_DST_THREAD) &&
        thread - base < u->eng.num_tchans) {
        return owns_tchan(s, u, host, thread - base);
    }
    if (thread >= base && (thread & TI_K3_PSIL_DST_THREAD) &&
        thread - base < u->eng.num_rchans) {
        return owns_rchan(s, u, host, thread - base);
    }
    return ti_k3_udmap_psil_is_endpoint(u, thread);
}

static uint32_t psil_reg_find(TIDmscState *s, uint64_t key)
{
    uint32_t i;

    for (i = 0; i < s->psil_reg_count && s->psil_reg_key[i] != key; i++) {
    }
    return i;
}

static void navss_psil_rw(TIDmscClient *client, TISciMsgHdr *hdr,
                          uint16_t thread_id, const uint32_t *words,
                          size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmPsilRwReq, req);
    bool write = hdr->type == TISCI_MSG_RM_PSIL_WRITE;
    uint64_t key = (uint64_t)req.nav_id << 32 | (uint32_t)req.thread << 16 |
                   req.taddr;
    struct {
        TISciMsgHdr hdr;
        uint32_t data;
    } QEMU_PACKED resp = { .hdr = *hdr };
    TIK3UdmapState *u;
    uint32_t i;

    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    u = udmap_by_navss(s, req.nav_id);
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled NAVSS");
        return;
    }
    if (!psil_thread_owned(s, u, hdr->host, req.thread)) {
        ti_dmsc_answer(client, hdr, "thread not the host's");
        return;
    }
    qemu_log_mask(LOG_UNIMP, "ti-dmsc: RM_PSIL_%s thread 0x%04x taddr "
                  "0x%03x: PSI-L thread registers not modelled, stored "
                  "only\n", write ? "WRITE" : "READ", req.thread, req.taddr);
    i = psil_reg_find(s, key);
    if (!write) {
        resp.data = i < s->psil_reg_count ? s->psil_reg_val[i] : 0;
        ti_dmsc_answer_msg(client, &resp, sizeof(resp));
        return;
    }
    if (i == s->psil_reg_count) {
        if (i == TI_DMSC_PSIL_REGS) {
            ti_dmsc_answer(client, hdr, "PSI-L register store full");
            return;
        }
        s->psil_reg_key[i] = key;
        s->psil_reg_count++;
    }
    s->psil_reg_val[i] = req.data;
    ti_dmsc_answer(client, hdr, NULL);
}

/*
 * RM_PSIL_MULTI_CH_WRITE 0x1284 (TISCI 12.02.03 rm_psil.txt l.267-325, PDK
 * tisci_rm_psil.h l.280-308): the same register of num_threads threads,
 * thread + i * stride, read-modify-written as (old & ~mask) | (data &
 * mask); "num_threads ... must be >= 1, else NACK", stride ">= 1 when
 * num_threads > 1". A stub as RM_PSIL_WRITE is: the PSI-L thread
 * registers are not modelled, the values are kept for RM_PSIL_READ.
 * Model choices: every thread is checked as RM_PSIL_WRITE checks one
 * before any is written, and the store must have room for all of them,
 * so a NAK writes nothing (TI's order of checks and writes is not given).
 */
static void navss_psil_multi_write(TIDmscClient *client, TISciMsgHdr *hdr,
                                   uint16_t thread_id, const uint32_t *words,
                                   size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmPsilMultiChWriteReq, req);
    TIK3UdmapState *u;
    uint32_t n, fresh = 0;

    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    u = udmap_by_navss(s, req.nav_id);
    if (!u) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled NAVSS");
        return;
    }
    if (req.num_threads == 0) {
        ti_dmsc_answer(client, hdr, "num_threads 0");
        return;
    }
    if (req.num_threads > 1 && req.stride == 0) {
        ti_dmsc_answer(client, hdr, "stride 0 with num_threads over 1");
        return;
    }
    for (n = 0; n < req.num_threads; n++) {
        uint32_t th = req.thread + n * req.stride;
        uint64_t key = (uint64_t)req.nav_id << 32 | th << 16 | req.taddr;

        if (th > UINT16_MAX || !psil_thread_owned(s, u, hdr->host, th)) {
            ti_dmsc_answer(client, hdr, "a thread not the host's");
            return;
        }
        if (req.mask && psil_reg_find(s, key) == s->psil_reg_count) {
            fresh++;
        }
    }
    if (s->psil_reg_count + fresh > TI_DMSC_PSIL_REGS) {
        ti_dmsc_answer(client, hdr, "PSI-L register store full");
        return;
    }
    qemu_log_mask(LOG_UNIMP, "ti-dmsc: RM_PSIL_MULTI_CH_WRITE thread 0x%04x "
                  "x%u stride %u taddr 0x%03x: PSI-L thread registers not "
                  "modelled, stored only\n", req.thread, req.num_threads,
                  req.stride, req.taddr);
    for (n = 0; req.mask && n < req.num_threads; n++) {
        uint32_t th = req.thread + n * req.stride;
        uint64_t key = (uint64_t)req.nav_id << 32 | th << 16 | req.taddr;
        uint32_t i = psil_reg_find(s, key);
        uint32_t old = 0;

        if (i == s->psil_reg_count) {
            s->psil_reg_key[i] = key;
            s->psil_reg_count++;
        } else {
            old = s->psil_reg_val[i];
        }
        s->psil_reg_val[i] = (old & ~req.mask) | (req.data & req.mask);
    }
    ti_dmsc_answer(client, hdr, NULL);
}

/*
 * RM_UDMAP_TX_MULTI_CH_CFG 0x1207 (rm_udmap.txt l.290-494, PDK
 * tisci_rm_udmap.h l.1040-1301): TX_CH_CFG's fields applied to num_ch
 * channels start_index + i * ch_offset, completion queue start_txcq_qnum +
 * i * txcq_offset; each channel and queue must be the host's, as for
 * TX_CH_CFG. Model choices: num_ch 0 is a NAK (the page does not say);
 * all channels and queues are checked before any is written; the UDMAP
 * refusing a channel (its type) NAKs, the channels before it configured.
 */
static void navss_tx_multi_ch_cfg(TIDmscClient *client, TISciMsgHdr *hdr,
                                  uint16_t thread_id, const uint32_t *words,
                                  size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapTxMultiChCfgReq, req);
    TIK3UdmapChCfg cfg = tx_ch_cfg_of(&req.ch);
    TIK3UdmapState *u;

    trace_dmsc_navss_ch_cfg("TX multi", hdr->host, req.ch.nav_id,
                            req.ch.index, req.ch.valid_params,
                            req.ch.tx_chan_type, req.ch.txcq_qnum);
    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    if (!(u = udmap_by_dev(s, req.ch.nav_id))) {
        ti_dmsc_answer(client, hdr, "nav_id is not a modelled UDMAP");
        return;
    }
    /* HW-VERIFY(tisci): RM_UDMAP_TX_MULTI_CH_CFG (0x1207) with num_ch 0 is NAKed, and all channels and queues are checked before any is written; TI: silent: TISCI rm_udmap (TX_MULTI_CH_CFG) and PDK tisci_rm_udmap.h l.1040-1301 do not say what num_ch 0 does or the order of checks; check: from a host with tx channels (host 12) send 0x1207 with nav_id 319, num_ch 0: ACK or NAK; no TI software sends this message, so it needs a test program */
    if (req.num_ch == 0) {
        ti_dmsc_answer(client, hdr, "num_ch 0");
        return;
    }
    for (uint32_t n = 0; n < req.num_ch; n++) {
        uint32_t ch = req.ch.index + n * req.ch_offset;
        uint32_t cq = req.ch.txcq_qnum == NAVSS_NULL_RING ?
                      NAVSS_NULL_RING :
                      req.ch.txcq_qnum + n * req.txcq_offset;

        if (!owns_tchan(s, u, hdr->host, ch)) {
            ti_dmsc_answer(client, hdr, "a tchan not the host's");
            return;
        }
        if ((cfg.valid & TI_K3_UDMAP_CH_CQ_QNUM) && cq != NAVSS_NULL_RING &&
            !owns_ring(s, u, hdr->host, cq)) {
            ti_dmsc_answer(client, hdr, "a completion ring not the host's");
            return;
        }
    }
    for (uint32_t n = 0; n < req.num_ch; n++) {
        cfg.cq_qnum = req.ch.txcq_qnum == NAVSS_NULL_RING ?
                      NAVSS_NULL_RING :
                      req.ch.txcq_qnum + n * req.txcq_offset;
        if (!ti_k3_udmap_tx_ch_cfg(u, req.ch.index + n * req.ch_offset,
                                   &cfg)) {
            ti_dmsc_answer(client, hdr, "a tchan or its type refused");
            return;
        }
    }
    ti_dmsc_answer(client, hdr, NULL);
}

/*
 * RM_UDMAP_FLOW_DELEGATE 0x1234 (rm_udmap.txt l.1003-1065, PDK
 * tisci_rm_udmap.h l.670-690, 2020-2054): the owner of a common flow
 * "according to the RM board configuration" (its RX_FLOW_COMMON rows,
 * not a delegate) lets another host configure it too (owns_flow()), or
 * clears that. valid_params bit 0 delegated_host ("must be a valid host
 * within the SoC": one of the SoC's TISCI hosts), bit 1 clear (value 1).
 * Model choices: clear with bit 1 wins over bit 0; a clear value other
 * than 1 NAKs; a request with neither bit ACKs and changes nothing; one
 * delegate per flow, a second replaces the first.
 */
/* HW-VERIFY(tisci): RM_UDMAP_FLOW_DELEGATE (0x1234): with both valid bits the clear (bit 1, value 1) wins over delegated_host; a clear value other than 1 is NAKed; neither bit ACKs without effect; a second delegation of a flow replaces the first; TI: silent on these corners: TISCI rm_udmap FLOW_DELEGATE and PDK tisci_rm_udmap.h l.2020-2054 describe the two fields only; check: from the owner of a common rx flow (per rm-cfg) send 0x1234 with valid_params 3, delegated_host 13, clear 1, then RM_UDMAP_FLOW_CFG of that flow from host 13: NAK means the clear won */
static void navss_flow_delegate(TIDmscClient *client, TISciMsgHdr *hdr,
                                uint16_t thread_id, const uint32_t *words,
                                size_t nwords)
{
    TIDmscState *s = client->dmsc;
    REQ(struct TisciMsgRmUdmapFlowDelegateReq, req);
    TIK3UdmapState *u;
    int d;

    if (!s->soc_data->rm) {
        ti_dmsc_answer(client, hdr, "resource management not modelled");
        return;
    }
    if (!(u = udmap_by_dev(s, req.dev_id))) {
        ti_dmsc_answer(client, hdr, "dev_id is not a modelled UDMAP");
        return;
    }
    if (!ti_dmsc_rm_table_owns(s->rm, u->tisci_dev_id, RX_FLOW_COMMON,
                               hdr->host, req.flow_index)) {
        ti_dmsc_answer(client, hdr, "common flow not the host's");
        return;
    }
    d = flow_dlg_find(s, req.dev_id, req.flow_index);
    if (req.valid_params & (1U << 1)) {
        if (req.clear != 1) {
            ti_dmsc_answer(client, hdr, "clear not 1");
            return;
        }
        if (d >= 0) {
            s->flow_dlg_count--;
            s->flow_dlg_key[d] = s->flow_dlg_key[s->flow_dlg_count];
            s->flow_dlg_host[d] = s->flow_dlg_host[s->flow_dlg_count];
        }
    } else if (req.valid_params & (1U << 0)) {
        if (s->soc_data->hosts ? !ti_dmsc_soc_host(s->soc_data,
                                                   req.delegated_host)
                               : req.delegated_host == HOST_ID_ALL) {
            ti_dmsc_answer(client, hdr, "delegated_host not a host");
            return;
        }
        if (d < 0) {
            if (s->flow_dlg_count == TI_DMSC_FLOW_DELEGATES) {
                ti_dmsc_answer(client, hdr, "flow delegation store full");
                return;
            }
            d = s->flow_dlg_count++;
            s->flow_dlg_key[d] = (uint32_t)req.dev_id << 16 | req.flow_index;
        }
        s->flow_dlg_host[d] = req.delegated_host;
    }
    ti_dmsc_answer(client, hdr, NULL);
}

TIK3UdmapState *ti_dmsc_navss_event_udmap(TIDmscState *s, uint32_t dev,
                                          uint8_t host, uint32_t index,
                                          bool *owned)
{
    TIK3UdmapState *u = udmap_by_dev(s, dev);
    bool tx;
    uint32_t ch;

    *owned = false;
    if (u && s->soc_data->rm && ti_k3_udmap_event_chan(u, index, &tx, &ch)) {
        *owned = tx ? owns_tchan(s, u, host, ch) : owns_rchan(s, u, host, ch);
    } else if (u && s->soc_data->rm && ti_k3_udmap_event_is_global(u, index)) {
        /*
         * RFLOWFWOES sits in the GCFG region, so its owner programs it.
         * HW-VERIFY(tisci): RM_IRQ_SET/RELEASE of the UDMAP's RX flow firewall event (src_index TISCI_UDMAP0_RX_FLOW_EOES_IRQ_SRC_IDX_START 1280, RFLOWFWOES) is taken from a host owning the UDMAP's GLOBAL_CONFIG (subtype 0x03; J784S4 rm-cfg: HOST_ID_ALL), NAKed from others; TI: TISCI rm_irq silent on who may program a UDMAP global event, PDK udma_event.c l.1126-1135 sends it from any UDMA driver host; check: from host 3 (MCU_0_R5_0) send RM_IRQ_SET valid 0x3c src_id 329 src_index 1280 with a VINT and global event of host 3: ACK, and MCU_NAVSS0_UDMAP_0 RFLOWFWOES (0x285C0080) reads the global event
         */
        *owned = host_owns(s, dev, UDMAP_GLOBAL_CONFIG, host, 0);
    }
    return u;
}

bool ti_dmsc_navss_udmap_trigger(TIDmscState *s, TIK3UdmapState *u,
                                 uint8_t host, uint32_t gevt)
{
    uint32_t base, n, ntx = u->cap[2] & 0x1ff, ch;
    bool tx;

    switch (u->tisci_dev_id) {
    case 319:
        base = 49152;
        n = 1024;
        break;
    case 329:
        base = 56320;
        n = 256;
        break;
    default:
        return false;
    }
    if (gevt < base || gevt >= base + n || !s->soc_data->rm) {
        return false;
    }
    ch = (gevt - base) >> 1;
    tx = ch < ntx;
    if (!tx) {
        ch -= ntx;
    }
    return tx ? owns_tchan(s, u, host, ch) : owns_rchan(s, u, host, ch);
}

void ti_dmsc_navss_init(Object *obj)
{
    TIDmscState *s = TI_DMSC(obj);

    for (int i = 0; i < TI_DMSC_MAX_UDMAPS; i++) {
        g_autofree char *name = g_strdup_printf("udmap%d", i);

        object_property_add_link(
            obj, name, TYPE_TI_K3_UDMAP, (Object **)&s->udmap[i],
            qdev_prop_allow_set_link_before_realize, OBJ_PROP_LINK_STRONG);
    }
    object_property_add_link(obj, "bcdma0", TYPE_TI_J784S4_BCDMA_CSI,
                             (Object **)&s->bcdma,
                             qdev_prop_allow_set_link_before_realize,
                             OBJ_PROP_LINK_STRONG);
}

void ti_dmsc_navss_register(TIDmscState *s)
{
    s->msg_handler[TISCI_MSG_RM_UDMAP_TX_CH_CFG] = navss_tx_ch_cfg;
    s->msg_handler[TISCI_MSG_RM_UDMAP_RX_CH_CFG] = navss_rx_ch_cfg;
    s->msg_handler[TISCI_MSG_RM_UDMAP_FLOW_CFG] = navss_flow_cfg;
    s->msg_handler[TISCI_MSG_RM_PSIL_PAIR] = navss_psil;
    s->msg_handler[TISCI_MSG_RM_PSIL_UNPAIR] = navss_psil;
    s->msg_handler[TISCI_MSG_RM_UDMAP_FLOW_SIZE_THRESH_CFG] =
        navss_flow_size_thresh_cfg;
    s->msg_handler[TISCI_MSG_RM_UDMAP_GCFG_CFG] = navss_gcfg_cfg;
    s->msg_handler[TISCI_MSG_RM_RING_MON_CFG] = navss_ring_mon_cfg;
    s->msg_handler[TISCI_MSG_RM_PROXY_CFG] = navss_proxy_cfg;
    s->msg_handler[TISCI_MSG_RM_PSIL_READ] = navss_psil_rw;
    s->msg_handler[TISCI_MSG_RM_PSIL_WRITE] = navss_psil_rw;
    s->msg_handler[TISCI_MSG_RM_PSIL_MULTI_CH_WRITE] = navss_psil_multi_write;
    s->msg_handler[TISCI_MSG_RM_UDMAP_TX_MULTI_CH_CFG] = navss_tx_multi_ch_cfg;
    s->msg_handler[TISCI_MSG_RM_UDMAP_FLOW_DELEGATE] = navss_flow_delegate;
}
