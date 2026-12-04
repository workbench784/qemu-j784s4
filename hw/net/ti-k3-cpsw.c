/*
 * TI K3 CPSW NUSS Ethernet switch (CPSW2G, CPSW9G): MDIO, CPSW_NU with
 * its ports, statistics, ALE and CPTS, packets over PSI-L
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project. Sources:
 * - TRM SPRUJ52E (J784S4, revised September 2025) §12.2.1 MCU_CPSW0
 *   (CPSW2G): §12.2.1.2.5 the interrupt outputs, §12.2.1.2.6.1 the ALE,
 *   §12.2.1.2.6.18 the statistics (write to decrement while a
 *   STAT_PORT_EN bit is set, direct writes otherwise).
 * - Register offsets and resets: TI's register spreadsheet
 *   J784S4_Registers_Public_20250808.xlsx, sheet 69 (CPSW1, the same
 *   layout as MCU_CPSW0), read with a zip/XML reader. Measured there:
 *   CPSW_NUSS IDVER 0x6BA02102, MDIO VERSION 0x00070907, CONTROL
 *   0x810000FF, POLL_EN 0xFFFFFFFF, CPSW_NU ID_VER 0x6BA82102, the port
 *   resets (MAX_BLKS 0x1004, TX/RX_PRI_MAP 0x76543210, RX_MAXLEN 0x5EE,
 *   PRI_CTL 0x9000, MAC_STATUS 0xF0000000, ...), CPTS IDVER 0x4E8A010B
 *   and CONTROL 4, ALE MOD_VER 0x00293904 and STATUS 0x140.
 * - What TI's kernel 6.12.57 does with it: TI's ti-linux-kernel 11.02.18
 *   drivers/net/ethernet/ti/am65-cpsw-nuss.c/.h, cpsw_ale.c,
 *   davinci_mdio.c, am65-cpts.c, include/linux/dma/ti-cppi5.h, and
 *   mainline v7.3 cpsw_sl.c (the MAC_CONTROL bits, MAC_STATUS idle mask,
 *   MAC_SOFT_RESET), all read as references, nothing copied. The packet
 *   contract (TX: dst tag = port, psdata word 2 = checksum request with
 *   bytes numbered from 1; RX: src tag = port, psdata word 2 = checksum
 *   info) is from am65-cpsw-nuss.c l.2036-2061 and l.1445-1475; the bits
 *   of both words from TRM §12.2.1.2.8 (Figures 12-89 and 12-94).
 * - The model page, docs/j784s4/blocks/cpsw/model.md.
 *
 * Modelled
 * --------
 * - One 2 MiB register window: SS (IDVER, control registers), MDIO at
 *   0xf00, CPSW_NU at 0x20000 (control, P0 at 0x21000, port n's ETH_MAC
 *   with its MAC (SL) registers at 0x22000 + 0x1000 (n - 1) + 0x330),
 *   statistics at 0x3a000 (0x200 per port), CPTS at 0x3d000, ALE at
 *   0x3e000 (hw/net/ti-k3-cpsw-ale.c). Registers of the spreadsheet that
 *   need no behaviour are kept and read back.
 * - MDIO: USER_ACCESS_0/1 run their transaction at once (GO clears, ACK
 *   set when a PHY answers at that address), clause 22, or clause 45 for
 *   a PHY address whose MDIO_CLAUS45 bit is set (TRM SPRUJ52E 12.2.1.2.9.1:
 *   an address frame with USER_ADDR0/1 of the channel, then the read or
 *   write, REGADR the MMD; no post-increment): only the generic PHYs
 *   answer clause 45 (the DP83867 and VSC8514 are clause 22 PHYs: no
 *   ACK, reads 0xffff), and a clause-45-only PHY (c45-multig-t1) does not
 *   answer clause 22. Only while CONTROL
 *   ENABLE is set (one started while it is clear runs when it is set);
 *   CONTROL.IDLE reads set while the state machine is disabled; ALIVE
 *   and LINK follow the PHYs at the addresses POLL_EN enables, and a
 *   host read sets or clears its address's ALIVE bit by the ACK (TRM
 *   12.2.2.3.9.2); LINK_INT_MASK_SET/CLEAR mask LINKINTMASKED bit 0 in
 *   both interrupt modes; the PHYs are one per port, its type per port by the
 *   phy-types property (DP83867 hw/net/ti-dp83867.c, VSC8514, or a
 *   generic PHY), at phy-addr + port - 1 or its phy-addrs entry.
 * - MAC: MAC_SOFT_RESET self-clears (resetting MAC_CONTROL), MAC_STATUS
 *   reads idle (0xF0000000): frames are handled at once; with EXT_EN its
 *   EXT_GIG and EXT_FULLDUPLEX show the PHY's in-band speed and duplex
 *   while it has link. MAC_CONTROL's XGIG, XGMII_EN, EXT_EN and
 *   EXT_EN_XGIG are kept (line rates by the PHY's speed, "line-rate").
 * - SGMII: port n's block at SS + 0x100 n (sheets 69/71): IDVER
 *   0x4EC21102, CONTROL, MR_ADV_ABILITY, MR_NP_TX and the diagnostics
 *   kept, SOFT_RESET and MR_AN_RESTART done at once, STATUS reads LINK |
 *   LOCK and MR_AN_COMPLETE while MR_AN_ENABLE is set (a model choice:
 *   no SERDES; not found in TRM SPRUJ52E 12.2 or sheet 70, which give
 *   STATUS's fields only, reset 0h); MR_LP_ADV_ABILITY reads the PHY's
 *   SGMII tx_config word (link, acknowledge, duplex, speed, bit 0) after
 *   auto-negotiation with link, 0 otherwise; MR_LP_NP_RX reads 0. With
 *   CONTROL LOOPBACK (TRM 12.2.1.1.1 "CPSGMII Loopback Modes"; since
 *   2026-12-01) the block's receiver takes its own transmitter: LINK
 *   whatever the PHY, MR_AN_COMPLETE with MR_AN_ENABLE, and the partner
 *   words its own (MR_LP_ADV_ABILITY = MR_ADV_ABILITY, MR_LP_NP_RX =
 *   MR_NP_TX with MR_NP_LOADED).
 *   With the SoC's SerDes lock (ti_k3_cpsw_set_serdes_lock(), the J784S4's
 *   CPSW9G): LOCK is the lock of the SERDES lane that drives the port's
 *   Q/SGMII lane, LINK and MR_AN_COMPLETE need it besides the PHY's link,
 *   so STATUS reads 0 until TI's SERDES sequence has run.
 *   With the SoC's interface select (ti_k3_cpsw_set_rgmii_sel(), the
 *   J784S4's CPSW2Gs): the 2G's RGMII_STATUS reads the in-band status only
 *   while the CTRL_MMR MODE_SEL selects RGMII (since 2026-12-02).
 * - Port modes (array port-modes, TI_K3_CPSW_MODE_*; none given: as
 *   above, no checks): in sgmii, qsgmii and usxgmii STATUS's LINK, LOCK
 *   and MR_AN_COMPLETE follow the PHY's link, in rgmii and rmii it reads
 *   0 (no SerDes lane; sheet 70's reset 0h); MAC_CONTROL written with
 *   GMII_EN is
 *   checked against the mode (LOG_GUEST_ERROR once per port); a fixed
 *   link above 1 Gb/s needs usxgmii or 2500base-x. Line rates (off by
 *   default) follow the PHY's speed either way ("Line rates" below). 2500base-x (an SGMII lane at 2.5 Gb/s,
 *   as an OS may report it) behaves as sgmii; TI's Linux 11.02.18 has no
 *   2500base-x (am65-cpsw-nuss.c l.3251), so a Linux DT says sgmii.
 * - Switching (CPSW9G between its ports, any CPSW in principle): a frame
 *   from a port goes to the host and to every other port the ALE's
 *   lookup gives (learning, ageing on the AGING_TIMER period, port
 *   states, VLAN members, egress VLAN tag insertion and removal, the
 *   policer table stored; hw/net/ti-k3-cpsw-ale.c). While the host's RX
 *   ring is starved the frame waits whole, so forwarding to the other
 *   ports waits too: they get it once the host takes it.
 * - Statistics count real frames on ports whose STAT_PORT_EN bit is set:
 *   good frames, broadcast, multicast, octets, size buckets, net octets,
 *   ALE drops, the per-priority transmit counts (TX_PRI, _BCNT, and the
 *   _DROP pair for frames above TX_PRIn_MAXLEN). Writes follow the TRM
 *   (decrement or direct). STAT_PEND is high while any statistic is
 *   0x80000000 or more, STAT_PORT_EN or not.
 * - Priorities (TRM 12.2.2.3.6.2-3): the received packet priority (a
 *   tag's PCP; an IPv4/IPv6 DSCP through RX_DSCP_MAP with DSCP_IPV4_EN /
 *   _IPV6_EN; else PORT_PRI) through the ingress port's RX_PRI_MAP is the
 *   header priority: the PCP of a tag inserted, replaced or kept on egress
 *   in VLAN-aware mode, and the egress port's TX_PRI_MAP input; for host
 *   frames that input is the TX thread (or, with P0 RX_REMAP_*, the
 *   packet priority).
 * - SOFT_IDLE: while set, frames wait (in the NIC queues and the UDMAP)
 *   and go when it is cleared.
 * - CPTS: the ti-k3-cpts child (hw/timer/ti-k3-cpts.c) at 0x3d000, its
 *   EVNT_PEND as this device's third sysbus irq, its properties as cpts-*,
 *   its clock input as "cpts-rclk", its GPIO lines (hw-ts-push, genf,
 *   estf, ts-comp, ts-sync) passed through. Its ESTFn generators drive
 *   MAC port n + 1's EST cycle (cpsw_estf_cycle). Time sync frames
 *   (IEEE 1588 Annex D, E, F, as each port's PN_TS_* registers select:
 *   cpsw_ts_decode) push Ethernet receive events when they arrive and,
 *   from the host, transmit events when they go out; host packets with
 *   the descriptor's TIMESTAMP_EN (psdata word 1) push host transmit
 *   events on ports with TS_TX_HOST_TS_EN; EST_TS_EN express frames push
 *   EST host events; with CPTS TSTAMP_EN the host RX psdata words 0/1
 *   carry the arrival time stamp (TRM 12.2.1.2.7.13.5, .15, 12.2.1.2.6.8.6,
 *   12.2.1.2.8.1).
 * - Data path, through PSI-L (hw/dma/ti-k3-psil.h) on the UDMAP of the
 *   "udmap" link: TX threads psil-tx-base .. +7 and the RX source thread
 *   psil-rx-thread are registered at realize.
 *   TX: a packet from a TX thread gets, with P0_CONTROL RX_CHECKSUM_EN
 *   (TRM 12.2.2.3.8.4), the TX checksum psdata word 2 asks for inserted
 *   (ones' complement sum over byte count 13:0 from start over what the
 *   stack put there, written at the offset; a zero
 *   result sent as 0xFFFF with CHECKSUM_INV, bit 15), is
 *   directed to the port in its dst tag (1 .. num-ports) or, with dst
 *   tag 0, routed by the ALE; it goes out (padded to 60 bytes) with
 *   qemu_send_packet() if P0 is enabled, the port's MAC has GMII_EN and
 *   not CMD_IDLE, and its PHY has link.
 *   Frame size: a frame entering a port (from the host on P0, from the
 *   wire on port n) whose length with the FCS (after padding to 60) is
 *   above that port's RX_MAXLEN (bits 13:0, reset 0x5EE = 1518, sheet
 *   69; TI's Linux writes 2024 to P0 and each port) is dropped and
 *   counted in that port's RXOVERSIZEDFRAMES (stats + 0x18), before the
 *   ALE. A TX drop is logged as a guest error once per CPSW.
 *   RX: a frame from a port's NIC (same MAC and link conditions) goes
 *   through the ALE; if the host port is among its destinations, it is
 *   sent (padded to 60 bytes, plus an FCS if P0_TX_CRC_REMOVE is clear)
 *   on the RX thread with src tag = the port's P0_SRC_ID_A/B byte, packet
 *   type 7, flow id = P0 FLOW_ID_OFFSET + the classifier's thread, the
 *   ALE default thread, or {port - 1, switch priority} (cpsw_host_flow()),
 *   psdata 4 words, word 2 the checksum check
 *   of IPv4/IPv6 TCP/UDP (cpsw_rx_csum_info(); words 0, 1 timestamp and
 *   3 reserved are 0), and an EPIB of 0.
 *   While the UDMAP answers TI_K3_PSIL_NO_DESC, can_receive is false and
 *   the frame waits in QEMU's queue with the flow it was given (TRM
 *   12.2.1.2.6.1.10.1.1: a thread map write does not alter a processed
 *   packet's thread); ops->space flushes the queues (from
 *   a bottom half, not inside the UDMAP's call). An RX teardown request
 *   is answered with a teardown packet at once, inside the guest's
 *   PEER_RT_EN write (TRM §10.1.3.12: the source ends the packet in
 *   flight, then sends the teardown; a frame here is delivered whole,
 *   so none is in flight). Linux busy-polls RT_CTL.EN for about 1000
 *   reads with udelay(1) right after that write (k3-udma-glue.c
 *   k3_udma_glue_tdown_rx_chn()): an answer from a bottom half came
 *   too late whenever the main loop was not scheduled for some ms
 *   (measured under host load: "RX tdown timeout"). Only a request
 *   arriving while we are inside our own send is answered from the
 *   bottom half; the read-only QOM property x-rx-tdown-deferred counts
 *   those (a debug aid for the qtest, which cannot see the order).
 *   Forwarding loops: port-to-port forwarding has a budget of 64 frames
 *   per run of the bottom half (CPSW_FWD_BUDGET). Past it, a frame from
 *   a NIC is held in QEMU's queue (receive returns 0, can_receive false
 *   for every port, so each port's order is kept) until the bottom half,
 *   which runs after the main loop's next pass, starts a new budget and
 *   flushes the queues. Without it two ports on one QEMU hub (flooding,
 *   no STP) kept a broadcast going round inside one
 *   qemu_net_queue_flush() for ever and QEMU's main loop never ran again
 *   (monitor, qtest and SIGTERM dead). The loop still floods, as on
 *   hardware; x-fwd-held (read-only QOM) counts the holds.
 * - IET and EST (TRM 12.2.1.2.6.7-8, registers per cpsw_pn_regs): the
 *   fetch RAM at 0x32000 (0x200 per port, 22 bits); while EST_ENABLE and
 *   EST_PORT_EN are set a frame to the port waits until the fetch allow
 *   in force has its switch priority's bit (Pn TX_PRI_MAP of the header
 *   priority: the TX thread for host frames, the header priority of
 *   forwarded ones, cpsw_hdr_pri()), at most 256 per port.
 *   Time is QEMU_CLOCK_VIRTUAL; the cycle is the CPTS ESTFn generator's
 *   (ti_k3_cpsw_est_cycle(), called at each ESTFn cycle start), or
 *   while none runs, the fetch list's own length from EST on. Two
 *   buffers: EST_BUFSEL is taken at a cycle start (FIFO_STATUS
 *   EST_BUFACT). IET: MAC_PREMPT stored, TX_E_MAC_ALLOW its complement;
 *   with "line-rate" on, express frames preempt a preemptable frame on
 *   the wire (cpsw_iet_preempt(), IET_TX_FRAG counted); the verify
 *   handshake answers as cpsw_iet_status() says (property iet-partner).
 *   Since 2026-12-01 (TRM SPRUJ52E 12.2.2.3.6.5, 12.2.2.3.6.8.5): held
 *   frames leave in strict priority order (7 first, arrival order within
 *   a queue), EST_FILL_EN fill frames in a zero-allow fetch
 *   (cpsw_est_walk()), and TX_HOST_BLKS_REM against the blocks held
 *   frames take of TX_MAX_BLKS (cpsw_host_blks_ok()).
 *   Not modelled: the 16-clock prefetch, EST_PREMPT_COMP,
 *   EST_CNT_ERR/ADD_ERR (read 0).
 * - Transmit flow control (since 2026-12-01, TRM 12.2.2.3.6.13.3):
 *   received 802.3x and PFC pause frames load the port's transmit pause
 *   timers (MAC_TX_PAUSETIMER, MAC_TXN_PAUSETIMER_j; destination
 *   01-80-C2-00-00-01 or SA_H/SA_L) and hold its frames until they run
 *   out (cpsw_rx_mac_ctl(), cpsw_pause_hold()); RXPAUSEFRAMES counted.
 * - Receive flow control (since 2026-12-01, TRM 12.2.1.2.6.13.1.2;
 *   cpsw_rx_fc_*()): a frame waiting for a full host port on a port with
 *   RX_FLOW_EN and FULLDUPLEX sends an 802.3x pause (FFFFh), again when
 *   MAC_RX_PAUSETIMER's FF00h count runs out, and a zero pause when the
 *   frame has gone; with PRI_CTL RX_FLOW_PRI set, PFC frames per
 *   priority instead (TRM 12.2.2.3.6.13.2, MAC_RXN_PAUSETIMER_j).
 * - Rate limiting (since 2026-12-01, TRM 12.2.1.2.6.6; cpsw_rate_*()): a
 *   priority with PRI_CIR not 0 (port n: switch priority, host: CPPI
 *   thread) sends at CPPI_ICLK MHz x (CIR + EIR) / 32768 Mbit/s, frames
 *   above it waiting (port queue, UDMAP).
 * - Energy Efficient Ethernet (since 2026-12-01, TRM 12.2.1.2.6.14;
 *   cpsw_eee_*()): with CONTROL_REG EEE_EN the ports' idle counts on
 *   CPPI_ICLK / EEE_PRESCALE, transmit LPI after IDLE2LPI, a frame in LPI
 *   held for LPI2WAKE, EEE_STATUS; the host port's LPI (both directions
 *   idle) and wake shown, its frames not held.
 * - Link: the NIC's link (QMP set_link) drives the PHY's; a NIC without a
 *   network backend is link down (a choice: there is no cable).
 * - Without a "udmap" link the TX threads cannot be paired and received
 *   frames are dropped, logged once.
 *
 * Not modelled
 * ------------
 * Read as 0 and logged as unimplemented once per offset (never silently):
 * everything else in the window that TI's sheets do not
 * list. Stubs (registers kept with TI's resets and masks, the unmodelled
 * function logged under -d unimp): the 9G's PCSR at 0x2100 (USXGMII PCS
 * test patterns, loopback, FEC), the 2G's CPSGMII TX/RX/AUX_CFG (SerDes
 * lane configuration), the ALE's outer VLAN, EtherType and IP classifier
 * matches (hw/net/ti-k3-cpsw-ale.c). The CPSW RAMs' ECC aggregators are
 * separate ti-k3-ecc-aggr devices with their ESM events (hw/arm/ti-j784s4.c;
 * an injection reports at once, the RAMs are not modelled). Implemented since
 * 2026-11-29: MDIO manual mode (the PHYs answer bit-banged frames),
 * STAT_PEND, ALE STAT_DIAG; since 2026-12-01 the CIR/EIR rate limits and
 * EEE and receive flow control on a full host port (above); since
 * 2026-12-02 the PFC trigger rules on the transmit FIFOs' blocks
 * (destination, sum of outflows, sum of blocks per port and total, TRM
 * 12.2.2.3.6.14.1-.4; cpsw_pfc_update()) and TX_BLK_CNT. Also not
 * modelled: the receive FIFO trigger of receive flow control and the top
 * of receive FIFO rule (no receive FIFO words), MAC loopback, the
 * checksum count of IP fragments (left
 * 0), priority FIFO overruns, the
 * other FIFO/threshold registers (TX_BLKS_PRI, HOST_BLKS_PRI, RX_MAX_BLKS:
 * kept only).
 *
 * From TI's documents (audit 2026-11-29, part 2d): the ALE drops
 * everything while disabled (sheet 69 ENABLE_ALE "0 - Drop all packets");
 * the FCS towards the host when P0_TX_CRC_REMOVE is clear (TRM
 * §12.2.1.2.6.4); two MDIO user channels (sheet 69 HIGHEST_USER_CHANNEL
 * reset 1, TRM §12.2.1.2.9 USER_ACCESS_REG_k, k = 0 or 1); ALIVE for
 * every PHY POLL_EN enables once enabled (TRM §12.2.1.2.9.2: the state
 * machine polls the 32 addresses; the model's result of that poll, our
 * reading); a zero
 * TX checksum kept 0 unless CHECKSUM_INV (Figure 12-94).
 * Inferred, not measured: padding to 60 bytes towards the host (the TRM
 * gives the padding on egress to the wire and on host ingress only).
 * Host ingress (TRM 12.2.1.2.8.2): a packet under 60 bytes without
 * PASS_CRC is padded to 60 only with CPSW_CONTROL P0_RX_PAD, and dropped
 * (port 0 RX bottom of FIFO drop from 17 bytes) without it.
 */

#include "qemu/osdep.h"
#include "qemu/bitmap.h"
#include "qemu/cutils.h"
#include "qemu/log.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/net/ti-k3-cpsw.h"
#include "hw/misc/ti-k3-safety.h"
#include "hw/dma/ti-k3-psil.h"
#include "hw/dma/ti-k3-udmap.h"
#include "migration/vmstate.h"
#include "net/checksum.h"
#include "net/eth.h"
#include "qemu/crc32c.h"
#include "hw/core/qdev-clock.h"
#include "trace.h"
#include <zlib.h>

/* Blocks in the window */
#define CPSW_SS_BASE            0x00000
#define CPSW_MDIO_BASE          0x00f00
#define CPSW_MDIO_SIZE          0x100
#define CPSW_NU_BASE            0x20000
#define CPSW_P0_BASE            0x21000
#define CPSW_PN_BASE            0x22000
#define CPSW_STATS_BASE         0x3a000
#define CPSW_CPTS_BASE          0x3d000
#define CPSW_CPTS_SIZE          0x400
#define CPSW_ALE_BASE           0x3e000
#define CPSW_ALE_SIZE           0x200

/* SS */
#define SS_IDVER                0x000

/*
 * Port n's SGMII block at SS + 0x100 n (sheets 69/71; Linux's sgmii_base,
 * am65-cpsw-nuss.c l.3077).
 */
#define CPSW_SGMII_BASE         0x00100
#define CPSW_SGMII_STRIDE       0x100
#define SGMII_IDVER             0x000
#define SGMII_IDVER_VAL         0x4ec21102u
#define SGMII_SOFT_RESET        0x004
#define SGMII_CONTROL           0x010
#define SGMII_STATUS            0x014
#define SGMII_MR_LP_ADV_ABILITY 0x020
#define SGMII_MR_ADV_ABILITY    0x018
#define SGMII_MR_NP_TX          0x01c
#define SGMII_MR_LP_NP_RX       0x024
#define SGMII_CTL_MR_AN_ENABLE  (1u << 0)
#define SGMII_CTL_MR_AN_RESTART (1u << 1)
#define SGMII_CTL_MR_NP_LOADED  (1u << 3)
#define SGMII_CTL_LOOPBACK      (1u << 4)
#define SGMII_ST_LINK           (1u << 0)
#define SGMII_ST_MR_AN_COMPLETE (1u << 2)
#define SGMII_ST_LOCK           (1u << 4)

/* CPSW_NU */
#define NU_ID_VER               0x000
#define NU_CONTROL              0x004
#define NU_STAT_PORT_EN         0x014
#define NU_SOFT_IDLE            0x01c
#define NU_VLAN_LTYPE           0x050
#define NU_CTL_S_CN_SWITCH      (1u << 0)
#define NU_CTL_VLAN_AWARE       (1u << 1)
#define NU_CTL_P0_ENABLE        (1u << 2)
#define NU_CTL_P0_TX_CRC_REMOVE (1u << 13)

/* P0 */
#define P0_FLOW_ID_OFFSET       0x008

/* Pn */
#define PN_PORT_VLAN            0x014
#define PN_RX_MAXLEN            0x024   /* P0 and Pn alike */
#define RX_MAXLEN_MASK          0x3fff
#define PN_MAC_CONTROL          0x330
#define PN_MAC_STATUS           0x334
#define PN_MAC_SOFT_RESET       0x338
#define MAC_CTL_LOOPBACK        (1u << 1)
#define MAC_CTL_GMII_EN         (1u << 5)
/*
 * Kept only (sheet 71): XGIG (8), XGMII_EN (13), EXT_EN (18) and
 * EXT_EN_XGIG (25), which Linux's mac_config sets for USXGMII/SGMII
 * (am65-cpsw-nuss.c l.2487-2500); the model has no line rates.
 */
#define MAC_CTL_CMD_IDLE        (1u << 11)
#define MAC_STATUS_IDLE         0xf0000000u

/* MDIO */
#define MDIO_VERSION            0x00
#define MDIO_CONTROL            0x04
#define MDIO_ALIVE              0x08
#define MDIO_LINK               0x0c
#define MDIO_LINK_INT_RAW       0x10
#define MDIO_LINK_INT_MASKED    0x14
#define MDIO_LINK_INT_MASK_SET  0x18
#define MDIO_LINK_INT_MASK_CLR  0x1c
#define MDIO_USER_INT_RAW       0x20
#define MDIO_USER_INT_MASKED    0x24
#define MDIO_USER_INT_MASK_SET  0x28
#define MDIO_USER_INT_MASK_CLR  0x2c
#define MDIO_MANUAL_IF          0x30
#define MDIO_POLL               0x34
#define MDIO_POLL_MASK          0xc00000ffu  /* MANUALMODE, STATECHANGEMODE, IPG */
#define MDIO_POLL_STATECHANGE   (1u << 30)
#define MDIO_PHYSEL_LINKINT_EN  (1u << 6)
#define MDIO_PHYSEL_MASK        0xdfu        /* LINKSEL, LINKINT_ENABLE, PHYADR_MON */
#define MDIO_POLL_EN            0x38
#define MDIO_CLAUS45            0x3c
#define MDIO_USER_ADDR0         0x40
#define MDIO_USER_ADDR1         0x44
#define MDIO_USER_ACCESS0       0x80
#define MDIO_VERSION_RESET      0x00070907
#define MDIO_CTL_IDLE           (1u << 31)
#define MDIO_CTL_ENABLE         (1u << 30)
#define MDIO_CTL_HIGHEST_USER   (1u << 24)  /* 28:24 = 1, read-only */
#define MDIO_CTL_FAULT          (1u << 19)
#define MDIO_CTL_INT_TEST       (1u << 17)  /* INT_TEST_ENABLE */
#define MDIO_CTL_RESET          0x810000ff
#define MDIO_CTL_WMASK          0x401effff  /* ENABLE, 20:16, CLKDIV */
#define MDIO_UA_GO              (1u << 31)
#define MDIO_UA_WRITE           (1u << 30)
#define MDIO_UA_ACK             (1u << 29)
#define MDIO_UA_MASK            0xe3ffffffu

/* INTD (sheet 69 l.324-350, sheet 70): the interrupt distributor at 0x1000 */
#define CPSW_INTD_BASE          0x01000
#define CPSW_INTD_SIZE          0x1000
#define INTD_REVISION           0x000
#define INTD_REVISION_VAL       0x6690a200u
#define INTD_EOI                0x010
#define INTD_INTR_VECTOR        0x014
#define INTD_ENABLE             0x100
#define INTD_ENABLE_CLR         0x300
#define INTD_STATUS             0x500
#define INTD_INTR_VECTOR_PULSE  0xa80
#define INTD_EVNT               (1u << 0)
#define INTD_MDIO               (1u << 1)
#define INTD_STAT               (1u << 2)


/* Statistics (word index) */
#define ST_RXGOODFRAMES         (0x00 / 4)
#define ST_RXBROADCAST          (0x04 / 4)
#define ST_RXMULTICAST          (0x08 / 4)
#define ST_RXOVERSIZED          (0x18 / 4)
#define ST_RXUNDERSIZED         (0x20 / 4)
#define ST_RXCRCERRORS          (0x10 / 4)
#define ST_RXFRAGMENTS          (0x24 / 4)
#define ST_ALE_DROP             (0x28 / 4)
#define ST_PORTMASK_DROP        (0x88 / 4)
#define ST_ALE_POL_MATCH        (0xc0 / 4)  /* sheet 69 STAT_n_ALE_POL_MATCH */
#define ST_ALE_POL_RED          (0xc4 / 4)
#define ST_ALE_POL_YELLOW       (0xc8 / 4)
#define ST_RXOCTETS             (0x30 / 4)
#define ST_TXGOODFRAMES         (0x34 / 4)
#define ST_TXBROADCAST          (0x38 / 4)
#define ST_TXMULTICAST          (0x3c / 4)
#define ST_TXOCTETS             (0x64 / 4)
#define ST_FRAMES64             (0x68 / 4)
#define ST_NETOCTETS            (0x80 / 4)
#define ST_RX_TOP_DROP          (0x8c / 4)
/* per switch priority k (sheets 69/70 ENET_PN_TX_PRI*, 12.2.2.3.6.19.8.13) */
#define ST_TX_PRI(k)            (0x180 / 4 + (k))
#define ST_TX_PRI_BCNT(k)       (0x1a0 / 4 + (k))
#define ST_TX_PRI_DROP(k)       (0x1c0 / 4 + (k))
#define ST_TX_PRI_DROP_BCNT(k)  (0x1e0 / 4 + (k))

#define ETH_MIN_FRAME           60
#define ETH_FCS_LEN             4
#define CPSW_RX_PSDATA_WORDS    4
/* TX psdata word 2 (TRM Figure 12-94) and RX psdata word 2 (Figure 12-89) */
#define TX_CSUM_INV             (1u << 15)
#define TX_CSUM_BYTECOUNT       0x3fffu
#define RX_CSUM_IPV4_VALID      (1u << 20)
#define RX_CSUM_IPV6_VALID      (1u << 19)
#define RX_CSUM_TCP             (1u << 18)
#define RX_CSUM_FRAGMENT        (1u << 17)
#define RX_CSUM_ERROR           (1u << 16)

/*
 * Registers kept with their reset (sheet 69); count > 1: an array. wmask:
 * the bits whose access in sheet 69 is R/W (sheet 70 the same, except
 * where cpsw_wmask() says): the read-only and reserved bits keep their
 * value. 0: a read-only register.
 */
typedef struct CpswReg {
    uint16_t off;
    uint8_t count;
    uint32_t reset;
    uint32_t wmask;
} CpswReg;

static const CpswReg cpsw_ss_regs[] = {
    { 0x004, 1, 0, 0xffffffff },        /* SYNCE_COUNT */
    { 0x008, 1, 0, 0x3f },              /* SYNCE_MUX */
    { 0x00c, 1, 0, 0x3 },               /* CONTROL */
    { 0x010, 1, 1, 0x1 },               /* SGMII_MODE */
    { 0x01c, 1, 0, 0x0 },               /* SUBSSYSTEM_STATUS */
};

/*
 * CPSW9G only (sheet 70 l.193, l.249, l.265); the rest of its SS block is
 * in cpsw_ss_read()
 */
static const CpswReg cpsw_ss9_regs[] = {
    { 0x014, 1, 0, 0xff },              /* SERDES_RESET_ISO */
    { 0x060, 1, 0, 0x3 },               /* QSGMII_CONTROL */
    { 0x080, 2, 3, 0x17 },              /* SUBSYSTEM_USXGMII1/2_CONTROL */
};

static const CpswReg cpsw_sgmii_regs[] = {
    { 0x004, 1, 0, 0x3 },               /* SOFT_RESET */
    { 0x010, 1, 0, 0x7f },              /* CONTROL */
    { 0x018, 1, 0, 0xffff },            /* MR_ADV_ABILITY */
    { 0x01c, 1, 0, 0xffff },            /* MR_NP_TX */
    { 0x020, 1, 0, 0x0 },               /* MR_LP_ADV_ABILITY */
    { 0x024, 1, 0, 0x0 },               /* MR_LP_NP_RX */
    { 0x040, 1, 0, 0x1 },               /* DIAG_CLEAR */
    { 0x044, 1, 0, 0x73 },              /* DIAG_CONTROL */
    { 0x048, 1, 0, 0x0 },               /* DIAG_STATUS */
};

/*
 * CPSW2G only (sheet 69 l.239-244): CPSGMII TX_CFG, RX_CFG, AUX_CFG, the
 * SerDes lane's configuration words (32 bits R/W, reset 0; the 9G's sheet
 * 70 has none). Stored: there is no SerDes behind them; a change is
 * logged under -d unimp.
 */
static const CpswReg cpsw_sgmii2_regs[] = {
    { 0x030, 3, 0, 0xffffffff },        /* TX_CFG, RX_CFG, AUX_CFG */
};

static const CpswReg cpsw_nu_regs[] = {
    { 0x004, 1, 0, 0x8007efff },        /* CONTROL */
    { 0x010, 1, 0, 0x3 },               /* EM_CONTROL */
    { 0x014, 1, 0, 0x1ff },             /* STAT_PORT_EN */
    { 0x018, 1, 0, 0x1ff1f },           /* PTYPE */
    { 0x01c, 1, 0, 0x1 },               /* SOFT_IDLE */
    { 0x020, 1, 0x3001, 0xf00f },       /* THRU_RATE */
    { 0x024, 1, 0xb, 0x1f },            /* GAP_THRESH */
    { 0x028, 1, 0x8, 0x7ff },           /* TX_START_WDS */
    { 0x02c, 1, 0, 0xfff },             /* EEE_PRESCALE */
    { 0x030, 1, 0xffffffff, 0xffffffff },/* TX_G_OFLOW_THRESH_SET */
    { 0x034, 1, 0, 0xffffffff },        /* TX_G_OFLOW_THRESH_CLR */
    { 0x038, 2, 0xffffffff, 0xffffffff },/* TX_G_BUF_THRESH_SET_L/H */
    { 0x040, 2, 0, 0xffffffff },        /* TX_G_BUF_THRESH_CLR_L/H */
    { 0x050, 1, 0x88a88100, 0xffffffff },/* VLAN_LTYPE */
    { 0x054, 1, 0, 0xff },              /* EST_TS_DOMAIN */
    { 0x100, 8, 0x7e8, 0x3fff },        /* TX_PRI0-7_MAXLEN */
};

static const CpswReg cpsw_p0_regs[] = {
    { 0x004, 1, 0, 0x7c007 },           /* CONTROL */
    { 0x008, 1, 0, 0x3fff },            /* FLOW_ID_OFFSET */
    { 0x010, 1, 1, 0x0 },               /* BLK_CNT */
    { 0x014, 1, 0, 0xffff },            /* PORT_VLAN */
    { 0x018, 1, 0x76543210, 0x77777777 },/* TX_PRI_MAP */
    { 0x01c, 1, 0, 0xff0100 },          /* PRI_CTL */
    { 0x020, 1, 0x76543210, 0x77777777 },/* RX_PRI_MAP */
    { 0x024, 1, 0x5ee, 0x3fff },        /* RX_MAXLEN */
    { 0x028, 1, 0x01245678, 0xffffffff },/* TX_BLKS_PRI */
    { 0x030, 1, 0, 0xffffff },          /* IDLE2LPI */
    { 0x034, 1, 0, 0xffffff },          /* LPI2WAKE */
    { 0x038, 1, 0x60, 0x0 },            /* EEE_STATUS */
    { 0x03c, 1, 0, 0xffffffff },        /* RX_PKTS_PRI */
    { 0x04c, 1, 0x01000000, 0x3ff00ff },/* RX_GAP */
    { 0x050, 1, 0, 0x0 },               /* FIFO_STATUS */
    { 0x120, 8, 0, 0x77777777 },        /* RX_DSCP_MAP */
    { 0x140, 8, 0, 0xfffffff },         /* PRI_CIR */
    { 0x160, 8, 0, 0xfffffff },         /* PRI_EIR */
    { 0x180, 2, 0x1f1f1f1f, 0x1f1f1f1f },/* TX_D_THRESH_SET_L/H */
    { 0x188, 2, 0, 0x1f1f1f1f },        /* TX_D_THRESH_CLR_L/H */
    { 0x190, 2, 0x1f1f1f1f, 0x1f1f1f1f },/* TX_G_BUF_THRESH_SET_L/H */
    { 0x198, 2, 0, 0x1f1f1f1f },        /* TX_G_BUF_THRESH_CLR_L/H */
    { 0x300, 1, 0x04030201, 0xffffffff },/* SRC_ID_A */
    { 0x304, 1, 0x08070605, 0xffffffff },/* SRC_ID_B */
    { 0x320, 1, 0, 0xffffffff },        /* HOST_BLKS_PRI */
};

static const CpswReg cpsw_pn_regs[] = {
    { 0x004, 1, 0, 0x3d006 },           /* CONTROL */
    { 0x008, 1, 0x1004, 0xffff },       /* MAX_BLKS */
    { 0x010, 1, 1, 0x0 },               /* BLK_CNT */
    { 0x014, 1, 0, 0xffff },            /* PORT_VLAN */
    { 0x018, 1, 0x76543210, 0x77777777 },/* TX_PRI_MAP */
    { 0x01c, 1, 0x9000, 0xfffff000 },   /* PRI_CTL */
    { 0x020, 1, 0x76543210, 0x77777777 },/* RX_PRI_MAP */
    { 0x024, 1, 0x5ee, 0x3fff },        /* RX_MAXLEN */
    { 0x028, 1, 0x01245678, 0xffffffff },/* TX_BLKS_PRI */
    { 0x02c, 1, 0x40, 0x1ff },          /* RX_FLOW_THRESH */
    { 0x030, 1, 0, 0xffffff },          /* IDLE2LPI */
    { 0x034, 1, 0, 0xffffff },          /* LPI2WAKE */
    { 0x038, 1, 0x62, 0x0 },            /* EEE_STATUS */
    { 0x040, 1, 0x8, 0xff070f },        /* IET_CONTROL (sheet 70 l.936) */
    { 0x044, 1, 0, 0x0 },               /* IET_STATUS (l.946) */
    { 0x048, 1, 0x1312d0, 0xffffff },   /* IET_VERIFY (l.952) */
    { 0x050, 1, 0xff00, 0x0 },          /* FIFO_STATUS */
    { 0x060, 1, 0, 0x3ffffff },         /* EST_CONTROL (l.962) */
    { 0x120, 8, 0, 0x77777777 },        /* RX_DSCP_MAP */
    { 0x140, 8, 0, 0xfffffff },         /* PRI_CIR */
    { 0x160, 8, 0, 0xfffffff },         /* PRI_EIR */
    { 0x180, 2, 0x1f1f1f1f, 0x1f1f1f1f },/* TX_D_THRESH_SET_L/H */
    { 0x188, 2, 0, 0x1f1f1f1f },        /* TX_D_THRESH_CLR_L/H */
    { 0x190, 2, 0x1f1f1f1f, 0x1f1f1f1f },/* TX_G_BUF_THRESH_SET_L/H */
    { 0x198, 2, 0, 0x1f1f1f1f },        /* TX_G_BUF_THRESH_CLR_L/H */
    { 0x300, 2, 0, 0x1f1f1f1f },        /* TX_D_OFLOW_ADDVAL_L/H */
    { 0x308, 1, 0, 0xffff },            /* SA_L */
    { 0x30c, 1, 0, 0xffffffff },        /* SA_H */
    { 0x310, 1, 0, 0xffff0fff },        /* TS_CTL */
    { 0x314, 1, 0x001e0000, 0x3fffff }, /* TS_SEQ_LTYPE */
    { 0x318, 1, 0, 0xffffffff },        /* TS_VLAN_LTYPE */
    { 0x31c, 1, 0, 0x1ffffff },         /* TS_CTL_LTYPE2 */
    { 0x320, 1, 0x00040000, 0x3fffff }, /* TS_CTL2 */
    { 0x330, 1, 0, 0x1ff9cff },         /* MAC_CONTROL */
    { 0x334, 1, MAC_STATUS_IDLE, 0x0 }, /* MAC_STATUS */
    { 0x338, 1, 0, 0x1 },               /* MAC_SOFT_RESET */
    { 0x33c, 1, 0, 0x7fff0000 },        /* MAC_BOFFTEST */
    { 0x340, 1, 0, 0xffff },            /* MAC_RX_PAUSETIMER */
    { 0x350, 8, 0, 0xffff },            /* MAC_RXN_PAUSETIMER */
    { 0x370, 1, 0, 0xffff },            /* MAC_TX_PAUSETIMER */
    { 0x380, 8, 0, 0xffff },            /* MAC_TXN_PAUSETIMER */
    { 0x3a0, 1, 0, 0x3 },               /* MAC_EMCONTROL */
    { 0x3a4, 1, 0xc, 0xffff },          /* MAC_TX_GAP */
    { 0x3a8, 1, 0x204, 0x0 },           /* MAC_PORT_CONFIG */
    { 0x3ac, 1, 0, 0x7 },               /* INTERVLAN_OPX_POINTER (9G: 0xf) */
    { 0x3b0, 3, 0, 0xffffffff },        /* INTERVLAN_OPX_A-C */
    { 0x3bc, 1, 0, 0xffff },            /* INTERVLAN_OPX_D */
};

static const CpswReg *cpsw_find_reg(const CpswReg *t, size_t n, hwaddr off)
{
    for (size_t i = 0; i < n; i++) {
        if (off >= t[i].off && off < t[i].off + 4u * t[i].count) {
            return &t[i];
        }
    }
    return NULL;
}

static void cpsw_reset_regs(uint32_t *words, const CpswReg *t, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        for (unsigned j = 0; j < t[i].count; j++) {
            words[t[i].off / 4 + j] = t[i].reset;
        }
    }
}

static const char *cpsw_name(TIK3CpswState *s)
{
    return s->name;
}

static bool cpsw_is_9g(TIK3CpswState *s);

static void cpsw_log_unimp(TIK3CpswState *s, hwaddr addr, bool write,
                           uint64_t val)
{
    if (!test_and_set_bit(addr / 4, s->unimp_logged)) {
        if (write) {
            qemu_log_mask(LOG_UNIMP, "%s: write 0x%" PRIx64 " to 0x%05"
                          HWADDR_PRIx " not implemented (ignored)\n",
                          cpsw_name(s), val, addr);
        } else {
            qemu_log_mask(LOG_UNIMP, "%s: read of 0x%05" HWADDR_PRIx
                          " not implemented (reads 0)\n", cpsw_name(s), addr);
        }
    }
}

/* Generic kept registers: true if @off is one of @t's. */
static bool cpsw_table_read(uint32_t *words, const CpswReg *t, size_t n,
                            hwaddr off, uint64_t *val)
{
    if (!cpsw_find_reg(t, n, off)) {
        return false;
    }
    *val = words[off / 4];
    return true;
}

static bool cpsw_table_write(uint32_t *words, const CpswReg *t, size_t n,
                             hwaddr off, uint32_t val)
{
    const CpswReg *r = cpsw_find_reg(t, n, off);

    if (!r) {
        return false;
    }
    words[off / 4] = (words[off / 4] & ~r->wmask) | (val & r->wmask);
    return true;
}

/* ---- PHYs and link ---- */

/*
 * A port's PHY: the DP83867 or, with phy-types, a VSC8514 (one PHY of the
 * quad package) or a generic-phy variant. All have the same MAC-facing
 * calls; "none" is a generic-phy that is not on the MDIO bus.
 */
static uint16_t cpsw_phy_read(TIK3CpswPort *p, unsigned reg)
{
    switch (p->phy_type) {
    case TI_K3_CPSW_PHY_VSC8514:
        return vsc8514_read(&p->vsc, reg);
    case TI_K3_CPSW_PHY_DP83867:
        return ti_dp83867_read(&p->phy, reg);
    default:
        return generic_phy_read(&p->gphy, reg);
    }
}

static void cpsw_phy_write(TIK3CpswPort *p, unsigned reg, uint16_t val)
{
    switch (p->phy_type) {
    case TI_K3_CPSW_PHY_VSC8514:
        vsc8514_write(&p->vsc, reg, val);
        break;
    case TI_K3_CPSW_PHY_DP83867:
        ti_dp83867_write(&p->phy, reg, val);
        break;
    default:
        generic_phy_write(&p->gphy, reg, val);
        break;
    }
}

static void cpsw_phy_reset(TIK3CpswPort *p)
{
    switch (p->phy_type) {
    case TI_K3_CPSW_PHY_VSC8514:
        vsc8514_reset(&p->vsc);
        break;
    case TI_K3_CPSW_PHY_DP83867:
        ti_dp83867_reset(&p->phy);
        break;
    default:
        generic_phy_reset(&p->gphy);
        break;
    }
}

static void cpsw_phy_set_link(TIK3CpswPort *p, bool up)
{
    switch (p->phy_type) {
    case TI_K3_CPSW_PHY_VSC8514:
        vsc8514_set_link(&p->vsc, up);
        break;
    case TI_K3_CPSW_PHY_DP83867:
        ti_dp83867_set_link(&p->phy, up);
        break;
    default:
        generic_phy_set_link(&p->gphy, up);
        break;
    }
}

static bool cpsw_phy_link_is_up(TIK3CpswPort *p)
{
    switch (p->phy_type) {
    case TI_K3_CPSW_PHY_VSC8514:
        return vsc8514_link_is_up(&p->vsc);
    case TI_K3_CPSW_PHY_DP83867:
        return ti_dp83867_link_is_up(&p->phy);
    default:
        return generic_phy_link_is_up(&p->gphy);
    }
}

/*
 * The PHY's link as it signals it in band (RGMII in-band status, TRM
 * SPRUJ52E 12.2.2.3.6.10.9.3 Table 12-163, or the SGMII tx_config word):
 * false while the link is down; else its speed in Mb/s and duplex, the
 * line rate with "line-rate" on: the DP83867 and VSC8514 run at 1000 Mb/s full
 * duplex, a generic PHY at its phy-speeds / phy-half-duplex entry (0:
 * 1000).
 */
static bool cpsw_phy_inband(TIK3CpswPort *p, unsigned *speed, bool *full)
{
    TIK3CpswState *s = p->cpsw;
    unsigned i = p->num - 1;

    *speed = 1000;
    *full = true;
    if (!cpsw_phy_link_is_up(p)) {
        return false;
    }
    if (p->phy_type >= TI_K3_CPSW_PHY_GENERIC) {
        if (s->num_phy_speeds && s->phy_speeds[i]) {
            *speed = s->phy_speeds[i];
        }
        *full = !(s->num_phy_half && s->phy_half[i]);
    }
    return true;
}

/* Clause 45: false if the PHY does not answer (no ACK). */
static bool cpsw_phy_c45(TIK3CpswPort *p, bool write, unsigned devad,
                         unsigned reg, uint32_t *data)
{
    if (p->phy_type < TI_K3_CPSW_PHY_GENERIC) {
        return false;
    }
    if (write) {
        generic_phy_c45_write(&p->gphy, devad, reg, *data);
    } else {
        *data = generic_phy_c45_read(&p->gphy, devad, reg);
    }
    return true;
}

static bool cpsw_phy_has_c22(TIK3CpswPort *p)
{
    return p->phy_type < TI_K3_CPSW_PHY_GENERIC ||
           generic_phy_has_c22(&p->gphy);
}

static TIK3CpswPort *cpsw_phy_at(TIK3CpswState *s, unsigned addr)
{
    for (unsigned i = 0; i < s->num_ports; i++) {
        if (s->port[i].phy_mdio == addr) {
            return &s->port[i];
        }
    }
    return NULL;
}

static uint32_t cpsw_phy_mask(TIK3CpswState *s)
{
    uint32_t m = 0;

    for (unsigned i = 0; i < s->num_ports; i++) {
        if (s->port[i].phy_mdio >= 0) {
            m |= 1u << s->port[i].phy_mdio;
        }
    }
    return m;
}

/*
 * The addresses the state machine polls (TRM SPRUJ52E 12.2.2.3.9.2:
 * "Individual PHY's can be enabled or disabled for polling" by POLL_EN;
 * LINK and ALIVE "are updated on the poll of each PHY").
 */
static uint32_t cpsw_mdio_link(TIK3CpswState *s)
{
    uint32_t m = 0;

    if (!(s->mdio_control & MDIO_CTL_ENABLE)) {
        return 0;
    }
    for (unsigned i = 0; i < s->num_ports; i++) {
        if (s->port[i].phy_mdio >= 0 &&
            cpsw_phy_link_is_up(&s->port[i])) {
            m |= 1u << s->port[i].phy_mdio;
        }
    }
    return m & s->mdio_poll_en;
}

/*
 * MDIO interrupts (TRM SPRUJ52E 12.2.1.2.5.5; sheet 69 l.280-303): MDIO_PEND
 * is USERINTMASKED | LINKINTMASKED. USERINTRAW bit ch is set when channel
 * ch's GO clears; USERINTMASKED is it and USERINTMASKSET. In normal mode
 * LINKINTRAW bit k is set when the link of the PHY at PHYADR_MON of
 * USER_PHY_SEL k changes and its LINKINT_ENABLE is set (12.2.1.2.5.5),
 * LINKINTMASKED is it while LINKINT_ENABLE stays set; in state change mode
 * (POLL STATECHANGEMODE) bit 0 is set when ALIVE or LINK change. In both
 * modes LINKINTMASKSET (sheets 69/70: one bit, LINK_INT_MASK_SET/CLEAR
 * bit 0) masks LINKINTMASKED bit 0; bit 1 has no mask bit in TI's
 * sheets and follows LINKINT_ENABLE of USER_PHY_SEL_1 only (my reading).
 * The raw and masked registers clear by writing 1 (a model reading: the
 * sheet gives R/W).
 */
/* HW-VERIFY(cpsw): in normal mode the 1-bit LINK_INT_MASK_SET/CLEAR enable gates LINKINTMASKED bit 0 (and MDIO_PEND) only; TI: sheets 70/71 give the mask one bit, 12.2.2.3.5.5 names only LINKINT_ENABLE; check: CPSW0 MDIO 0x0C000F00: USER_PHY_SEL_0/1 (+0x84/+0x8C) with LINKINT_ENABLE on a PHY, LINK_INT_MASK_CLEAR (+0x1C) = 1, unplug the cable, read LINK_INT_RAW (+0x10) and LINK_INT_MASKED (+0x14) bits 0 and 1 */
static uint32_t cpsw_mdio_link_masked(TIK3CpswState *s)
{
    uint32_t m = 0;

    if (s->mdio_poll & MDIO_POLL_STATECHANGE) {
        return s->mdio_link_int_raw & s->mdio_link_int_mask & 1;
    }
    for (unsigned k = 0; k < TI_K3_CPSW_MDIO_USERS; k++) {
        if (s->mdio_user_phy_sel[k] & MDIO_PHYSEL_LINKINT_EN) {
            m |= s->mdio_link_int_raw & (1u << k);
        }
    }
    if (!(s->mdio_link_int_mask & 1)) {
        m &= ~1u;
    }
    return m;
}

static bool cpsw_mdio_pending(TIK3CpswState *s)
{
    return (s->mdio_user_int_raw & s->mdio_user_int_mask) ||
           cpsw_mdio_link_masked(s);
}

static void cpsw_mdio_update_irq(TIK3CpswState *s)
{
    qemu_set_irq(s->irq_mdio, cpsw_mdio_pending(s));
}

/* The state machine's poll, done whenever the link or ALIVE may change. */
static void cpsw_mdio_poll(TIK3CpswState *s)
{
    uint32_t link = cpsw_mdio_link(s);
    uint32_t alive = s->mdio_alive;

    if (s->mdio_poll & MDIO_POLL_STATECHANGE) {
        if (link != s->mdio_link_seen || alive != s->mdio_alive_seen) {
            s->mdio_link_int_raw |= 1;
        }
    } else {
        for (unsigned k = 0; k < TI_K3_CPSW_MDIO_USERS; k++) {
            unsigned a = s->mdio_user_phy_sel[k] & 0x1f;

            if ((s->mdio_user_phy_sel[k] & MDIO_PHYSEL_LINKINT_EN) &&
                (((link ^ s->mdio_link_seen) >> a) & 1)) {
                s->mdio_link_int_raw |= 1u << k;
            }
        }
    }
    s->mdio_link_seen = link;
    s->mdio_alive_seen = alive;
    cpsw_mdio_update_irq(s);
}

static void cpsw_update_link(TIK3CpswPort *p)
{
    NetClientState *nc = qemu_get_queue(p->nic);
    /*
     * a port without a PHY on the MDIO bus has no link either, unless it
     * is a fixed link (none), whose link is the NIC's
     */
    bool up = (p->phy_mdio >= 0 || p->phy_type == TI_K3_CPSW_PHY_NONE) &&
              nc->peer && !nc->link_down;

    trace_ti_k3_cpsw_link(cpsw_name(p->cpsw), p->num, up);
    cpsw_phy_set_link(p, up);
    cpsw_mdio_poll(p->cpsw);
}

static void cpsw_set_link(NetClientState *nc)
{
    cpsw_update_link(qemu_get_nic_opaque(nc));
}

/* ---- MDIO ---- */

/* HW-VERIFY(cpsw): CPSW_MDIO_USER_ACCESS_REG_k completes inside the register write: GO reads 0 and ACK and DATA are valid on the very next read, with no MDC frame time; TI: TRM SPRUJ52E 12.2.2.4.3.2 and 12.2.2.4.3.3 tell software to poll GO until it clears and give no duration (a clause 22 frame is 64 MDC periods at the CLKDIV rate); check: no functional difference is expected; to see the real time on the EVM, with MDIO enabled (md.l 0x46000F04 1 shows bit 30) write 0x80400000 to 0x46000F80 (read register 2 of PHY 0 on MCU_CPSW0) from a JTAG/CCS script and count reads of 0x46000F80 until bit 31 clears: several on hardware, none in the model */
static void cpsw_mdio_user_access(TIK3CpswState *s, unsigned ch, uint32_t val)
{
    unsigned reg = extract32(val, 21, 5);
    unsigned addr = extract32(val, 16, 5);
    bool write = val & MDIO_UA_WRITE;
    TIK3CpswPort *phy;
    uint32_t data = val & 0xffff;
    bool ack = false;

    if (!(val & MDIO_UA_GO)) {
        /* no transaction: the fields are kept */
        s->mdio_user_access[ch] = val & MDIO_UA_MASK & ~MDIO_UA_ACK;
        return;
    }
    if (!(s->mdio_control & MDIO_CTL_ENABLE)) {
        /* the state machine is off: GO stays set, as on the hardware */
        s->mdio_user_access[ch] = val & ~MDIO_UA_ACK;
        qemu_log_mask(LOG_GUEST_ERROR, "%s: MDIO user access with the MDIO "
                      "state machine disabled\n", cpsw_name(s));
        return;
    }
    /* HW-VERIFY(cpsw): with CPSW_MDIO_POLL_REG MANUALMODE set a CPSW_MDIO_USER_ACCESS_REG_k GO still runs its frame and completes (GO clears, ACK set), and frames bit-banged through MANUAL_IF do not update CPSW_MDIO_ALIVE_REG or CPSW_MDIO_LINK_REG; TI: silent (TRM 12.2.2.3.5.5 describes normal, state change and manual mode separately, and TI Linux davinci_mdio.c uses one mode at a time); check: U-Boot on the EVM, MCU_CPSW0 with MDIO enabled: save md.l 0x46000F34 1, mw.l 0x46000F34 0x80000000, mw.l 0x46000F80 0x80400000, md.l 0x46000F80 1: bit 31 clear with bit 29 set and DATA 2000h means the model is right, bit 31 stuck at 1 means manual mode stops the state machine; restore POLL */
    phy = cpsw_phy_at(s, addr);
    if (phy && (s->mdio_claus45 & (1u << addr))) {
        /* reg is the MMD; the address frame sends USER_ADDRn */
        ack = cpsw_phy_c45(phy, write, reg, s->mdio_user_addr[ch] & 0xffff,
                           &data);
    } else if (phy && cpsw_phy_has_c22(phy)) {
        ack = true;
        if (write) {
            cpsw_phy_write(phy, reg, data);
        } else {
            data = cpsw_phy_read(phy, reg);
        }
    }
    if (!ack && !write) {
        /*
         * Not found in TRM SPRUJ52E 12.2.1 ("After the GO bit has
         * cleared, the ACK bit is set on a successful read") or sheet 69
         * (DATA "User data"): what DATA holds with no ACK. 0xffff, the
         * idle bus, is a model choice; TI Linux returns -EIO without ACK
         * (davinci_mdio.c).
         */
        /* HW-VERIFY(cpsw): CPSW_MDIO_USER_ACCESS_REG_k DATA reads FFFFh after a read of an address where no PHY answers (GO clear, ACK 0); TI: silent (TRM 12.2.2.4.3.3 says only that ACK is set on a successful read, sheets 70/71 call DATA the user data); check: U-Boot on the EVM after a network command has enabled MDIO: mw.l 0x46000F80 0x805F0000 (read register 2 of PHY address 31, empty on the MCU_CPSW0 bus) then md.l 0x46000F80 1: 005FFFFFh means the model is right, another DATA value (0, or the previous access's data) means it is not */
        data = 0xffff;
    }
    /*
     * "any PHY register read transactions initiated by the host also cause
     * the MDIO CPSW_MDIO_ALIVE_REG register to be updated" (TRM SPRUJ52E
     * 12.2.2.3.9.2): a read sets or clears the address's bit by its ACK.
     */
    if (!write) {
        s->mdio_alive = deposit32(s->mdio_alive, addr, 1, ack);
    }
    trace_ti_k3_cpsw_mdio(cpsw_name(s), write, addr, reg, data, ack);
    s->mdio_user_access[ch] = (val & ~(MDIO_UA_GO | MDIO_UA_ACK | 0xffff)) |
                              (ack ? MDIO_UA_ACK : 0) | data;
    /* GO 1 -> 0: USERINTRAW (TRM 12.2.1.2.9.2 step 4) */
    s->mdio_user_int_raw |= 1u << ch;
    /* a PHY register write may change its link; ALIVE may have changed */
    cpsw_mdio_poll(s);
}

/*
 * Manual mode (TRM SPRUJ52E 12.2.1.2.5.5, sheet 69 l.304-312): with POLL
 * MANUALMODE set, MANUAL_IF drives the pins, MDIO_MDCLK_O (2) the clock,
 * MDIO_OE (1) the data output enable and MDIO_PIN (0) the data. TI's
 * text calls it "for slow speed general purpose IO operations and not for
 * MDIO PHY operations", but TI Linux 11.02.18 bit-bangs MDIO frames with
 * it (davinci_mdio.c l.160-224 on AM62/AM64/AM65/J7200/J721E/J721S2), so
 * the model's PHYs answer IEEE 802.3 clause 22 (22.2.4.5) and clause 45
 * (45.3) frames on the pins: they sample the line on each rising MDC edge
 * (32 ones of preamble, ST, OP, PHYAD, REGAD/DEVAD, TA, 16 data bits)
 * and, in a read, drive TA's second bit 0 and the data, each bit put on
 * the line after a rising edge (802.3 22.3.4: the PHY's output changes
 * after the rising edge, the master samples at the next). A line no one
 * drives reads 1 (the bus pull-up). Model readings, not in TI's text:
 * MDIO_PIN reads the line while MDIO_OE is clear and the stored output
 * while it is set; the state machine's own user accesses are not stopped
 * by manual mode; a bit-banged frame does not change ALIVE or LINK
 * (those are the state machine's polls).
 */
enum {
    MDIO_BB_PRE,        /* counting preamble ones */
    MDIO_BB_HDR,        /* ST OP PHYAD REGAD */
    MDIO_BB_READ,       /* TA and the data, driven by the PHY */
    MDIO_BB_WRITE,      /* TA and the data, driven by the master */
};

#define MDIO_MAN_PIN            (1u << 0)
#define MDIO_MAN_OE             (1u << 1)
#define MDIO_MAN_MDCLK          (1u << 2)
#define MDIO_POLL_MANUALMODE    (1u << 31)

static bool cpsw_mdio_bb_line(TIK3CpswState *s)
{
    if (s->mdio_manual_if & MDIO_MAN_OE) {
        return s->mdio_manual_if & MDIO_MAN_PIN;
    }
    return (s->mdio_bb_out & 2) ? (s->mdio_bb_out & 1) : 1;
}

/* the frame's header is in: start the read or the write */
static void cpsw_mdio_bb_header(TIK3CpswState *s)
{
    unsigned st = extract32(s->mdio_bb_hdr, 12, 2);
    unsigned op = extract32(s->mdio_bb_hdr, 10, 2);
    unsigned addr = extract32(s->mdio_bb_hdr, 5, 5);
    unsigned reg = extract32(s->mdio_bb_hdr, 0, 5);
    TIK3CpswPort *phy = cpsw_phy_at(s, addr);
    uint32_t data = 0xffff;
    bool ack = false;

    s->mdio_bb_count = 0;
    if (st == 1 && (op == 1 || op == 2)) {
        /* clause 22: 01 write, 10 read */
        if (op == 1) {
            s->mdio_bb_state = MDIO_BB_WRITE;
            return;
        }
        if (phy && cpsw_phy_has_c22(phy)) {
            ack = true;
            data = cpsw_phy_read(phy, reg);
        }
    } else if (st == 0) {
        /* clause 45: 00 address, 01 write, 11 read, 10 read increment */
        if (op <= 1) {
            s->mdio_bb_state = MDIO_BB_WRITE;
            return;
        }
        if (phy) {
            uint32_t d;

            ack = cpsw_phy_c45(phy, false, reg,
                               s->mdio_bb_c45_addr[addr][reg], &d);
            data = ack ? d : 0xffff;
            if (ack && op == 2) {
                s->mdio_bb_c45_addr[addr][reg]++;
            }
        }
    } else {
        /* not a frame: look for the next preamble */
        s->mdio_bb_state = MDIO_BB_PRE;
        return;
    }
    trace_ti_k3_cpsw_mdio(cpsw_name(s), false, addr, reg, data, ack);
    s->mdio_bb_state = MDIO_BB_READ;
    s->mdio_bb_ack = ack;
    s->mdio_bb_data = data;
}

/* the write's 16 data bits are in */
static void cpsw_mdio_bb_commit(TIK3CpswState *s)
{
    unsigned st = extract32(s->mdio_bb_hdr, 12, 2);
    unsigned op = extract32(s->mdio_bb_hdr, 10, 2);
    unsigned addr = extract32(s->mdio_bb_hdr, 5, 5);
    unsigned reg = extract32(s->mdio_bb_hdr, 0, 5);
    TIK3CpswPort *phy = cpsw_phy_at(s, addr);
    uint32_t data = s->mdio_bb_data & 0xffff;
    bool ack = false;

    if (st == 1) {
        if (phy && cpsw_phy_has_c22(phy)) {
            ack = true;
            cpsw_phy_write(phy, reg, data);
        }
    } else if (op == 0) {
        /* the address frame sets the MMD's address register */
        s->mdio_bb_c45_addr[addr][reg] = data;
        ack = phy != NULL;
    } else if (phy) {
        ack = cpsw_phy_c45(phy, true, reg, s->mdio_bb_c45_addr[addr][reg],
                           &data);
    }
    trace_ti_k3_cpsw_mdio(cpsw_name(s), true, addr, reg, data, ack);
}

/* a rising MDC edge with @line on the data line */
static void cpsw_mdio_bb_clock(TIK3CpswState *s, bool line)
{
    switch (s->mdio_bb_state) {
    case MDIO_BB_PRE:
        if (line) {
            s->mdio_bb_count = MIN(s->mdio_bb_count + 1, 32);
        } else if (s->mdio_bb_count >= 32) {
            /* ST's first bit */
            s->mdio_bb_state = MDIO_BB_HDR;
            s->mdio_bb_hdr = 0;
            s->mdio_bb_count = 1;
        } else {
            s->mdio_bb_count = 0;
        }
        break;
    case MDIO_BB_HDR:
        s->mdio_bb_hdr = (s->mdio_bb_hdr << 1) | line;
        if (++s->mdio_bb_count == 14) {
            cpsw_mdio_bb_header(s);
        }
        break;
    case MDIO_BB_READ:
        /* after edge 1 the PHY drives TA's 0, after 2-17 D15-D0 */
        s->mdio_bb_count++;
        if (s->mdio_bb_ack && s->mdio_bb_count <= 17) {
            s->mdio_bb_out = 2 | (s->mdio_bb_count == 1 ? 0 :
                                  extract32(s->mdio_bb_data,
                                            17 - s->mdio_bb_count, 1));
        } else {
            s->mdio_bb_out = 0;
        }
        if (s->mdio_bb_count >= 18) {
            s->mdio_bb_state = MDIO_BB_PRE;
            s->mdio_bb_count = 0;
        }
        break;
    case MDIO_BB_WRITE:
        /* TA (10, not checked), then D15-D0 */
        if (++s->mdio_bb_count > 2) {
            s->mdio_bb_data = (s->mdio_bb_data << 1) | line;
        }
        if (s->mdio_bb_count == 18) {
            cpsw_mdio_bb_commit(s);
            s->mdio_bb_state = MDIO_BB_PRE;
            s->mdio_bb_count = 0;
        }
        break;
    }
}

static void cpsw_mdio_bb_reset(TIK3CpswState *s)
{
    s->mdio_bb_state = MDIO_BB_PRE;
    s->mdio_bb_count = 0;
    s->mdio_bb_hdr = 0;
    s->mdio_bb_data = 0;
    s->mdio_bb_ack = 0;
    s->mdio_bb_out = 0;
}

static void cpsw_mdio_manual_write(TIK3CpswState *s, uint32_t val)
{
    uint32_t old = s->mdio_manual_if;

    s->mdio_manual_if = val & 7;
    if ((s->mdio_poll & MDIO_POLL_MANUALMODE) &&
        !(old & MDIO_MAN_MDCLK) && (val & MDIO_MAN_MDCLK)) {
        cpsw_mdio_bb_clock(s, cpsw_mdio_bb_line(s));
    }
}

/* HW-VERIFY(cpsw): in MDIO manual mode CPSW_MDIO_MANUAL_IF_REG MDIO_PIN (bit 0) reads the level of the MDIO line while MDIO_OE (bit 1) is 0, which is 1 on an idle bus (pull-up), and reads back the written output bit while MDIO_OE is 1; TI: TRM 12.2.2.3.5.5 names MDIO_MDCLK_O and MDIO_OE as software controlled and calls manual mode slow general purpose IO, without saying what MDIO_PIN reads; check: U-Boot on the EVM with no MDIO traffic: save md.l 0x46000F34 1, mw.l 0x46000F34 0x80000000 (POLL MANUALMODE), mw.l 0x46000F30 0, md.l 0x46000F30 1 expects bit 0 = 1; then mw.l 0x46000F30 2 (OE with PIN 0) and read again: bit 0 = 0; restore POLL (side effect: PHY polling stops meanwhile) */
static uint32_t cpsw_mdio_manual_read(TIK3CpswState *s)
{
    uint32_t v = s->mdio_manual_if;

    if ((s->mdio_poll & MDIO_POLL_MANUALMODE) && !(v & MDIO_MAN_OE)) {
        v = (v & ~MDIO_MAN_PIN) | cpsw_mdio_bb_line(s);
    }
    return v;
}

static uint64_t cpsw_mdio_read(TIK3CpswState *s, hwaddr off, bool *ok)
{
    *ok = true;
    if (off >= MDIO_USER_ACCESS0 &&
        off < MDIO_USER_ACCESS0 + 8 * TI_K3_CPSW_MDIO_USERS) {
        unsigned ch = (off - MDIO_USER_ACCESS0) / 8;

        return (off & 4) ? s->mdio_user_phy_sel[ch] : s->mdio_user_access[ch];
    }
    switch (off) {
    case MDIO_VERSION:
        return MDIO_VERSION_RESET;
    case MDIO_CONTROL:
        return (s->mdio_control & MDIO_CTL_WMASK) | MDIO_CTL_HIGHEST_USER |
               ((s->mdio_control & MDIO_CTL_ENABLE) ? 0 : MDIO_CTL_IDLE);
    case MDIO_ALIVE:
        if (s->mdio_control & MDIO_CTL_ENABLE) {
            /* the poll finds every PHY it polls (POLL_EN) at once */
            s->mdio_alive |= cpsw_phy_mask(s) & s->mdio_poll_en;
        }
        return s->mdio_alive;
    case MDIO_LINK:
        cpsw_mdio_poll(s);
        return cpsw_mdio_link(s);
    case MDIO_LINK_INT_RAW:
        return s->mdio_link_int_raw;
    case MDIO_LINK_INT_MASKED:
        return cpsw_mdio_link_masked(s);
    case MDIO_LINK_INT_MASK_SET:
    case MDIO_LINK_INT_MASK_CLR:
        return s->mdio_link_int_mask;
    case MDIO_USER_INT_RAW:
        return s->mdio_user_int_raw;
    case MDIO_USER_INT_MASKED:
        return s->mdio_user_int_raw & s->mdio_user_int_mask;
    case MDIO_USER_INT_MASK_SET:
    case MDIO_USER_INT_MASK_CLR:
        return s->mdio_user_int_mask;
    case MDIO_MANUAL_IF:
        return cpsw_mdio_manual_read(s);
    case MDIO_POLL:
        return s->mdio_poll;
    case MDIO_POLL_EN:
        return s->mdio_poll_en;
    case MDIO_CLAUS45:
        return s->mdio_claus45;
    case MDIO_USER_ADDR0:
    case MDIO_USER_ADDR1:
        return s->mdio_user_addr[(off - MDIO_USER_ADDR0) / 4];
    }
    *ok = false;
    return 0;
}

static bool cpsw_mdio_write(TIK3CpswState *s, hwaddr off, uint32_t val)
{
    if (off >= MDIO_USER_ACCESS0 &&
        off < MDIO_USER_ACCESS0 + 8 * TI_K3_CPSW_MDIO_USERS) {
        unsigned ch = (off - MDIO_USER_ACCESS0) / 8;

        if (off & 4) {
            s->mdio_user_phy_sel[ch] = val & MDIO_PHYSEL_MASK;
            cpsw_mdio_update_irq(s);
        } else {
            cpsw_mdio_user_access(s, ch, val);
        }
        return true;
    }
    switch (off) {
    case MDIO_VERSION:
    case MDIO_LINK:
        return true;
    case MDIO_CONTROL:
        s->mdio_control = val & MDIO_CTL_WMASK & ~MDIO_CTL_FAULT;
        /* a transaction left waiting for the state machine runs now */
        for (unsigned ch = 0; ch < TI_K3_CPSW_MDIO_USERS; ch++) {
            if ((s->mdio_control & MDIO_CTL_ENABLE) &&
                (s->mdio_user_access[ch] & MDIO_UA_GO)) {
                cpsw_mdio_user_access(s, ch, s->mdio_user_access[ch]);
            }
        }
        return true;
    case MDIO_ALIVE:
        /* write 1 to clear; the next poll sets them again */
        s->mdio_alive &= ~val;
        cpsw_mdio_poll(s);
        return true;
    /* HW-VERIFY(cpsw): CPSW_MDIO_LINK_INT_RAW_REG and CPSW_MDIO_LINK_INT_MASKED_REG bits clear when written 1 and keep their value when written 0; TI: sheets 70/71 give the fields as R/W with no clear rule, TRM 12.2.2.3.5.5 says only that the MDIO_LINKINT event is captured in the register; check: U-Boot on the EVM, MCU_CPSW0 with MDIO enabled: mw.l 0x46000F84 0x40 (USER_PHY_SEL_0: LINKINT_ENABLE, PHYADR_MON 0), unplug and replug the MCU RGMII cable, md.l 0x46000F10 1 shows bit 0; mw.l 0x46000F10 0 must leave it set and mw.l 0x46000F10 1 must clear it */
    case MDIO_LINK_INT_RAW:
    case MDIO_LINK_INT_MASKED:
        if (off == MDIO_LINK_INT_RAW && (s->mdio_control & MDIO_CTL_INT_TEST)) {
            /* HW-VERIFY(cpsw): with MDIO_CONTROL INT_TEST_ENABLE (bit 17) set, a 1 written to LINK_INT_RAW / USER_INT_RAW bit n sets that raw bit (and so the masked bit and MDIO_PEND when unmasked) instead of clearing it, and a 0 leaves it; with the enable clear, writes clear as before; TI: sheets 70/71 name bit 17 only "Interrupt test enable" and the RAW fields R/W, no rule; the model follows the classic TI MDIO text (INTTESTENB lets the host set USERINTRAW and LINKINTRAW for test purposes); check: U-Boot on the EVM, MCU_CPSW0: mw.l 0x46000F04 0x40020000 (ENABLE, INT_TEST_ENABLE), mw.l 0x46000F20 1, md.l 0x46000F20 1 must show 1; mw.l 0x46000F04 0x40000000, mw.l 0x46000F20 1 must clear it */
            s->mdio_link_int_raw |= val & 3;
            cpsw_mdio_update_irq(s);
            return true;
        }
        s->mdio_link_int_raw &= ~(val & 3);
        cpsw_mdio_update_irq(s);
        return true;
    case MDIO_LINK_INT_MASK_SET:
        s->mdio_link_int_mask |= val & 1;
        cpsw_mdio_update_irq(s);
        return true;
    case MDIO_LINK_INT_MASK_CLR:
        s->mdio_link_int_mask &= ~(val & 1);
        cpsw_mdio_update_irq(s);
        return true;
    case MDIO_USER_INT_RAW:
    case MDIO_USER_INT_MASKED:
        if (off == MDIO_USER_INT_RAW && (s->mdio_control & MDIO_CTL_INT_TEST)) {
            /* INT_TEST_ENABLE: a written 1 sets the raw bit (HW-VERIFY above) */
            s->mdio_user_int_raw |= val & 3;
            cpsw_mdio_update_irq(s);
            return true;
        }
        s->mdio_user_int_raw &= ~(val & 3);
        cpsw_mdio_update_irq(s);
        return true;
    case MDIO_USER_INT_MASK_SET:
        s->mdio_user_int_mask |= val & 3;
        cpsw_mdio_update_irq(s);
        return true;
    case MDIO_USER_INT_MASK_CLR:
        s->mdio_user_int_mask &= ~(val & 3);
        cpsw_mdio_update_irq(s);
        return true;
    case MDIO_MANUAL_IF:
        cpsw_mdio_manual_write(s, val);
        return true;
    case MDIO_POLL:
        if ((s->mdio_poll ^ val) & MDIO_POLL_MANUALMODE) {
            /* entering or leaving manual mode: no frame under way */
            cpsw_mdio_bb_reset(s);
        }
        s->mdio_poll = val & MDIO_POLL_MASK;
        cpsw_mdio_poll(s);
        return true;
    case MDIO_POLL_EN:
        s->mdio_poll_en = val;
        cpsw_mdio_poll(s);
        return true;
    case MDIO_CLAUS45:
        s->mdio_claus45 = val;
        return true;
    case MDIO_USER_ADDR0:
    case MDIO_USER_ADDR1:
        s->mdio_user_addr[(off - MDIO_USER_ADDR0) / 4] = val & 0xffff;
        return true;
    }
    return false;
}

/* ---- CPTS (hw/timer/ti-k3-cpts.c) ---- */

static uint64_t cpts_read(TIK3CpswState *s, hwaddr off, bool *ok)
{
    uint64_t val = 0;

    *ok = ti_k3_cpts_reg_read(&s->cpts, off, &val);
    return val;
}

static bool cpts_write(TIK3CpswState *s, hwaddr off, uint32_t val)
{
    return ti_k3_cpts_reg_write(&s->cpts, off, val);
}

/* The CPTS ESTFn generator: MAC port n + 1's EST cycle. */
static void cpsw_estf_cycle(void *opaque, unsigned estf, int64_t start_ns,
                            uint64_t period_ns)
{
    ti_k3_cpsw_est_cycle(opaque, estf + 1, start_ns, period_ns);
}

static void cpts_irq_handler(void *opaque, int n, int level)
{
    TIK3CpswState *s = opaque;

    s->cpts_level = level;
    qemu_set_irq(s->irq_cpts, level);
}

/*
 * Emulation suspend (TRM SPRUJ52E 12.2.2.3.6.17, Table 12-168): with the
 * EMUSUSP input high, a submodule whose emulation control has SOFT (bit 1)
 * set and FREE (bit 0) clear is suspended; EMUSUSP low, SOFT clear or FREE
 * set: normal operation. The submodules: the switch core
 * (CPSW_EM_CONTROL_REG) and each Ethernet port (PN_MAC_EMCONTROL); all of
 * them suspended is the CPSW's suspend state, some a partial one. A
 * suspended port is as one with CMD_IDLE (12.2.2.3.6.18, "similar in
 * operation"): frames it receives are ignored and not counted, frames to
 * it are not sent (cpsw_port_up()); a suspended core passes no frame from
 * FIFO to FIFO, as with SOFT_IDLE (cpsw_soft_idle()): they wait. Frames are
 * handled whole here, so a suspend always falls on a frame boundary and a
 * frame in progress completes.
 */
/* HW-VERIFY(cpsw): with EMUSUSP high, CPSW_EM_CONTROL_REG SOFT=1 FREE=0 holds frames as SOFT_IDLE does (they pass when EMUSUSP falls), and PN_MAC_EMCONTROL SOFT=1 FREE=0 makes port n act as with CMD_IDLE (receive ignored and uncounted, transmit not sent); TI: 12.2.2.3.6.17 gives Table 12-168 and "stop processing receive and transmit frames at the next frame boundary", silent on what the core's suspend does to frames and on whether frames for a suspended port wait in its FIFO (the model drops them as with CMD_IDLE); check: in CCS on the EVM halt the core that drives EMUSUSP (debug suspend) with CPSW0 0x0C0223A0 = 2h while a peer sends into port 1: RXGOODFRAMES of STAT_1 (0x0C03A200) stays put; then 0x0C020010 = 2h with port 1 free: port 2 TXGOODFRAMES (0x0C03A434) stays put until the core runs */
static bool cpsw_emu_susp(TIK3CpswState *s, uint32_t emctl)
{
    return s->emususp && (emctl & 3) == 2;
}

static void cpsw_emususp_in(void *opaque, int n, int level)
{
    TIK3CpswState *s = opaque;

    s->emususp = level;
    if (!level) {
        s->soft_idle_release = true;    /* held frames go (cpsw_bh()) */
        qemu_bh_schedule(s->bh);
    }
}

/*
 * CPSW_SOFT_IDLE SOFT_IDLE (TRM SPRUJ52E 12.2.2.3.4: "causes packets to
 * not be transferred from one FIFO to another FIFO internal to the
 * switch"): while set, no frame passes from a receive FIFO (an Ethernet
 * port's, or the host's from the TX threads) to a transmit FIFO. TI's
 * text says the packets are not transferred, not that they are dropped:
 * they stay where they are, here in QEMU's NIC queue (can_receive false)
 * and in the UDMAP (receive refused), and go when it is cleared (my
 * reading; no TI driver uses SOFT_IDLE).
 */
/* HW-VERIFY(cpsw): while SOFT_IDLE is set received frames wait and are switched when it is cleared (not dropped); TI: 12.2.2.3.4 "causes packets to not be transferred from one FIFO to another FIFO", silent on what becomes of them; check: CPSW0 SOFT_IDLE 0x0C02001C = 1, send one frame into port 1, clear it, see whether port 2 transmits the frame (STAT_2 TXGOODFRAMES 0x0C03A434) */
static bool cpsw_soft_idle(TIK3CpswState *s)
{
    return (s->nu[NU_SOFT_IDLE / 4] & 1) || cpsw_emu_susp(s, s->nu[0x010 / 4]);
}

/* ---- statistics ---- */

static bool cpsw_stat_enabled(TIK3CpswState *s, unsigned port)
{
    return s->nu[NU_STAT_PORT_EN / 4] & (1u << port);
}

/*
 * STAT_PEND (TRM SPRUJ52E 12.2.2.3.5.2, 12.2.2.3.6.19, 12.2.1.2.5.2):
 * asserted while any statistics value is 0x80000000 or more, whatever
 * STAT_PORT_EN says (STAT_PORT_EN enables counting and selects
 * write-to-decrement, sheets 69/70; a direct write of 0x80000001 with
 * every bit clear raises it too). "If enabled": the only enable TI's text
 * names is CPTS INT_ENABLE TS_PEND_EN, the CPTS event interrupt's own
 * enable (12.2.2.3.7, copied into this section by my reading), so no
 * enable is applied; the INTD's ENABLE_REG_OUT_PULSE STAT_PENDA gates
 * only the INTD pulse output. Also while the 8-bit Tx memory protect error
 * count (0x17c) of a port with STAT_PORT_EN is not zero ("and the
 * statistics for that port are enabled", 12.2.2.3.6.12.2;
 * 12.2.2.3.6.19.8.15 note 3). The INTD STATUS STAT_PENDA bit is the same
 * level.
 */
#define ST_TX_MEM_PROTECT       (0x17c / 4)

/* HW-VERIFY(cpsw): STAT_PEND needs no enable: any statistic >= 80000000h raises it, with every STAT_PORT_EN bit clear too (the 8-bit Tx memory protect count only with its port's STAT_PORT_EN); TI: 12.2.2.3.5.2 "if enabled" and names CPTS TS_PEND_EN, read as a sentence copied from the CPTS text; check: CPSW0 STAT_PORT_EN 0x0C020014 = 0, write 0x80000001 to STAT_1 RXGOODFRAMES 0x0C03A200, see whether GIC SPI 14 (INTID 46) is pending, with CPTS INT_ENABLE 0x0C03D028 = 0 and = 1 */
static bool cpsw_stat_pending(TIK3CpswState *s)
{
    for (unsigned p = 0; p <= s->num_ports; p++) {
        for (unsigned w = 0; w < ARRAY_SIZE(s->stat_high[p]); w++) {
            uint32_t hi = s->stat_high[p][w];

            if (w == ST_TX_MEM_PROTECT / 32 && !cpsw_stat_enabled(s, p)) {
                hi &= ~(1u << (ST_TX_MEM_PROTECT % 32));
            }
            if (hi) {
                return true;
            }
        }
    }
    return false;
}

static void cpsw_stat_update_irq(TIK3CpswState *s)
{
    qemu_set_irq(s->irq_stat, cpsw_stat_pending(s));
}

/* counter @idx of @port changed */
static void cpsw_stat_changed(TIK3CpswState *s, unsigned port, unsigned idx)
{
    uint32_t v = s->stats[port][idx];
    bool high = idx == ST_TX_MEM_PROTECT ? (v & 0xff) != 0 : v >= 0x80000000u;
    uint32_t *w = &s->stat_high[port][idx / 32];
    bool was = *w & (1u << (idx % 32));

    if (high != was) {
        *w ^= 1u << (idx % 32);
        cpsw_stat_update_irq(s);
    }
}

static void cpsw_stat_recompute(TIK3CpswState *s)
{
    memset(s->stat_high, 0, sizeof(s->stat_high));
    for (unsigned p = 0; p <= TI_K3_CPSW_MAX_PORTS; p++) {
        for (unsigned i = 0; i < TI_K3_CPSW_STAT_WORDS; i++) {
            cpsw_stat_changed(s, p, i);
        }
    }
    cpsw_stat_update_irq(s);
}

static void cpsw_stat_add(TIK3CpswState *s, unsigned port, unsigned idx,
                          uint32_t n)
{
    if (cpsw_stat_enabled(s, port)) {
        s->stats[port][idx] += n;
        cpsw_stat_changed(s, port, idx);
    }
}

/*
 * ALE_STAT_DIAG STAT_DIAG (sheet 70 l.4339-4360, sheet 69 l.1560): the
 * ALE statistic each value selects (1 DA equal SA drop .. 15 authorization
 * drop), by offset in the port's statistics block.
 */
static const uint8_t cpsw_stat_diag_idx[16] = {
    0, 0x98 / 4, 0x94 / 4, 0xcc / 4, 0xd0 / 4, 0xd4 / 4, 0xd8 / 4,
    0xdc / 4, 0xc0 / 4, 0xc4 / 4, 0xc8 / 4, 0x2c / 4, 0x90 / 4, 0x9c / 4,
    0xa0 / 4, 0xa4 / 4,
};

/*
 * DSCP to priority (TRM SPRUJ52E 12.2.2.3.6.1.16; sheets 69/70 P0/PN
 * CONTROL DSCP_IPV4_EN (1) / DSCP_IPV6_EN (2), RX_DSCP_MAP 0x120-0x13c,
 * a 3-bit priority per DSCP in 4-bit fields): a frame received with no
 * VLAN priority may take this mapped priority in place of the port's
 * default VLAN priority. The model uses it for the ALE's classifier
 * priority match only (my reading of TI's note that it applies before
 * classification) and as the received packet priority of an untagged IP
 * frame (TRM 12.2.2.3.6.2 rules 2 and 3, cpsw_pkt_pri()). -1: tagged, not
 * IP, or not enabled.
 */
static int cpsw_dscp_pri(TIK3CpswState *s, unsigned port, const uint8_t *f,
                         size_t len)
{
    const uint32_t *r = port ? s->pn[port - 1] : s->p0;
    unsigned type, dscp;

    if (len < 16) {
        return -1;
    }
    type = lduw_be_p(f + 12);
    /* "byte 14 ... is equal to 0x4X" / "most significant nibble ... 0x6" */
    if (type == 0x0800 && (f[14] >> 4) == 4 && (r[0x004 / 4] & 2)) {
        dscp = f[15] >> 2;
    } else if (type == 0x86dd && (f[14] >> 4) == 6 && (r[0x004 / 4] & 4)) {
        dscp = (((f[14] & 0xf) << 4) | (f[15] >> 4)) >> 2;
    } else {
        return -1;
    }
    return (r[0x120 / 4 + dscp / 8] >> (4 * (dscp % 8))) & 7;
}

/*
 * An ALE lookup at the virtual time (the policers' counters run on the
 * ALE clock), and the policer statistics of the ingress port (sheet 69
 * STAT_n_ALE_POL_MATCH, _RED, _YELLOW: matched, and matched while red or
 * yellow).
 */
static void cpsw_ale_lookup(TIK3CpswState *s, unsigned port,
                            const uint8_t *buf, size_t len,
                            uint32_t port_vlan, bool err_frame,
                            TIK3CpswAleRoute *r)
{
    s->ale.now_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->ale.err_frame = err_frame;
    s->ale.clock_hz = s->ale_clock_hz;
    s->ale.dscp_pri = cpsw_dscp_pri(s, port, buf, len);
    ti_k3_cpsw_ale_lookup(&s->ale, port, buf, len, port_vlan, r);
    /*
     * Egress VLAN processing (tag added, removed, replaced) only in VLAN
     * aware mode, which is CPSW_CONTROL VLAN_AWARE: with it clear
     * "transmit (egress) packets are not modified on egress" (TRM SPRUJ52E
     * 12.2.2.3.6.1.18-19, 12.2.2.3.6.4.1; CPSW2G 12.2.1.2.6.1.13-14,
     * 12.2.1.2.6.4.1), whatever ALE_CONTROL VLAN_AWARE (the lookup's
     * mode) is. TI's Linux clears CPSW_CONTROL VLAN_AWARE for DSA ports
     * and keeps the ALE's (am65-cpsw-nuss.c ndo_open).
     */
    /* HW-VERIFY(cpsw): with CPSW_CONTROL VLAN_AWARE (bit 1) set and ALE_CONTROL VLAN_AWARE (bit 2) clear the model edits no tag on egress (the ALE gives no VLAN entry, so no untag mask or port VLAN for egress); TI: 12.2.2.3.6.1.18 and 12.2.2.3.6.4.1 make CPSW_CONTROL VLAN_AWARE alone the egress mode and say tags are added, removed or replaced by packet type and the VLAN's untag mask, silent on that mask when the ALE lookup is VLAN unaware; check: CPSW9G on the EVM with CPSW_CONTROL (0x0C020004) bit 1 set and ALE_CONTROL (0x0C03E008) = 80000000h, port 1 PORT_VLAN (0x0C022014) = 5: send an untagged broadcast into port 1 and capture on port 2: no 8100h tag at byte 12 means the model is right */
    if (!(s->nu[NU_CONTROL / 4] & NU_CTL_VLAN_AWARE)) {
        r->vlan_aware = false;
    }
    if (r->pol_match) {
        cpsw_stat_add(s, port, ST_ALE_POL_MATCH, 1);
        if ((s->ale.pol_ctl & (1u << 31)) && r->color == TI_K3_ALE_RED) {
            cpsw_stat_add(s, port, ST_ALE_POL_RED, 1);
        } else if ((s->ale.pol_ctl & (1u << 31)) &&
                   r->color == TI_K3_ALE_YELLOW) {
            cpsw_stat_add(s, port, ST_ALE_POL_YELLOW, 1);
        }
    }
    /*
     * The ALE's own statistics (TRM SPRUJ52E 12.2.1.2.6.18.1.16,
     * .19.1-.19.10): PORTMASK_DROP with ALE_DROP for a frame forwarded to
     * no port (counted by the callers), DA_EQ_SA, BLOCK and SECURE drops
     * (only when the frame was dropped), and the unknown source address
     * counts with their byte counts (frame + FCS), by destination kind,
     * as TI's text gives them ("a ... destination address with an unknown
     * source address").
     */
    if (!r->mask) {
        if (r->events & TI_K3_ALE_EV_DA_EQ_SA) {
            cpsw_stat_add(s, port, 0x98 / 4, 1);
        } else if (r->events & TI_K3_ALE_EV_BLOCK) {
            cpsw_stat_add(s, port, 0x9c / 4, 1);
        } else if (r->events & TI_K3_ALE_EV_SECURE) {
            cpsw_stat_add(s, port, 0xa0 / 4, 1);
        }
    }
    /*
     * The drops with their own counter (TRM SPRUJ52E Table 12-146; sheet
     * 71 STAT_n_ALE_*): rate limit 0x90 (also for a frame only some
     * transmit ports refused), VLAN ingress check 0x94, authorization
     * 0xa4, multicast source 0xcc, dual VLAN 0xd0, 802.3 length 0xd4, IP
     * next header 0xd8, IPv4 fragment 0xdc.
     */
    {
        static const struct { uint32_t ev; uint8_t idx; } drops[] = {
            { TI_K3_ALE_EV_RATE_LIMIT, 0x90 / 4 },
            { TI_K3_ALE_EV_VID_INGRESS, 0x94 / 4 },
            { TI_K3_ALE_EV_AUTH, 0xa4 / 4 },
            { TI_K3_ALE_EV_MULT_SA, 0xcc / 4 },
            { TI_K3_ALE_EV_DUAL_VLAN, 0xd0 / 4 },
            { TI_K3_ALE_EV_LEN_ERR, 0xd4 / 4 },
            { TI_K3_ALE_EV_NXT_HDR, 0xd8 / 4 },
            { TI_K3_ALE_EV_FRAG, 0xdc / 4 },
        };

        for (unsigned i = 0; i < ARRAY_SIZE(drops); i++) {
            if (r->events & drops[i].ev) {
                cpsw_stat_add(s, port, drops[i].idx, 1);
            }
        }
    }
    if (r->events & (TI_K3_ALE_EV_UNKN_UNI | TI_K3_ALE_EV_UNKN_MLT |
                     TI_K3_ALE_EV_UNKN_BRD)) {
        unsigned i = (r->events & TI_K3_ALE_EV_UNKN_UNI) ? 0xa8 / 4 :
                     (r->events & TI_K3_ALE_EV_UNKN_MLT) ? 0xb0 / 4 : 0xb8 / 4;

        cpsw_stat_add(s, port, i, 1);
        cpsw_stat_add(s, port, i + 1, MAX(len, ETH_MIN_FRAME) + ETH_FCS_LEN);
    }
    /*
     * ALE_STAT_DIAG: a non-zero value makes the chosen statistic count
     * up on the next received frame, on the port PORT_DIAG selects;
     * PBCAST_DIAG with PORT_DIAG 0: every port. Read here
     * as every frame received while it is set (TI gives no self-clear:
     * the field is R/W); the frame itself is not dropped.
     */
    if (s->ale.stat_diag & 0xf) {
        unsigned dp = extract32(s->ale.stat_diag, 8, 4);

        if (dp == port || ((s->ale.stat_diag & 0x8000) && dp == 0)) {
            cpsw_stat_add(s, port, cpsw_stat_diag_idx[s->ale.stat_diag & 0xf],
                          1);
        }
    }
}

static unsigned cpsw_size_bucket(size_t len)
{
    if (len <= 64) {
        return 0;
    } else if (len <= 127) {
        return 1;
    } else if (len <= 255) {
        return 2;
    } else if (len <= 511) {
        return 3;
    } else if (len <= 1023) {
        return 4;
    }
    return 5;
}

/* A frame received by @port (from the wire, or port 0 from the host). */
static void cpsw_count_rx(TIK3CpswState *s, unsigned port,
                          const uint8_t *frame, size_t wire_len)
{
    cpsw_stat_add(s, port, ST_RXGOODFRAMES, 1);
    if (frame[0] & 1) {
        bool bcast = !memcmp(frame, "\xff\xff\xff\xff\xff\xff", 6);

        cpsw_stat_add(s, port, bcast ? ST_RXBROADCAST : ST_RXMULTICAST, 1);
    }
    cpsw_stat_add(s, port, ST_RXOCTETS, wire_len);
    cpsw_stat_add(s, port, ST_FRAMES64 + cpsw_size_bucket(wire_len), 1);
    cpsw_stat_add(s, port, ST_NETOCTETS, wire_len);
}

static void cpsw_count_tx(TIK3CpswState *s, unsigned port,
                          const uint8_t *frame, size_t wire_len)
{
    cpsw_stat_add(s, port, ST_TXGOODFRAMES, 1);
    if (frame[0] & 1) {
        bool bcast = !memcmp(frame, "\xff\xff\xff\xff\xff\xff", 6);

        cpsw_stat_add(s, port, bcast ? ST_TXBROADCAST : ST_TXMULTICAST, 1);
    }
    cpsw_stat_add(s, port, ST_TXOCTETS, wire_len);
    cpsw_stat_add(s, port, ST_FRAMES64 + cpsw_size_bucket(wire_len), 1);
    cpsw_stat_add(s, port, ST_NETOCTETS, wire_len);
}

static void cpsw_stat_write(TIK3CpswState *s, unsigned port, unsigned idx,
                            uint32_t val)
{
    uint32_t *c = &s->stats[port][idx];

    if (s->nu[NU_STAT_PORT_EN / 4]) {
        *c = val > *c ? 0 : *c - val;   /* write to decrement */
    } else {
        *c = val;
    }
    cpsw_stat_changed(s, port, idx);
}

/* ---- the data path ---- */

static uint32_t *cpsw_pn(TIK3CpswState *s, unsigned port)
{
    return s->pn[port - 1];
}

/* Port n's interface mode (port-modes), UNSET without the array. */
static uint32_t cpsw_port_mode(TIK3CpswState *s, unsigned port)
{
    return s->num_port_modes ? s->port_modes[port - 1] :
           TI_K3_CPSW_MODE_UNSET;
}

static const char *const cpsw_mode_name[TI_K3_CPSW_MODE_NUM] = {
    "unset", "rgmii", "rmii", "sgmii", "qsgmii", "usxgmii", "2500base-x",
};

/*
 * MAC_CONTROL as the guest sets it for link up (GMII_EN), checked against
 * the port's mode: Linux's mac_config (am65-cpsw-nuss.c, TI 11.02.18,
 * l.2486-2505) sets EXT_EN for SGMII only and XGIG | XGMII_EN for USXGMII
 * only; RGMII may have EXT_EN at 10 Mb/s (l.2558). A mismatch is logged
 * once per port; frames still flow.
 */
#define MAC_CTL_XGIG            (1u << 8)
#define MAC_CTL_XGMII_EN        (1u << 13)
#define MAC_CTL_EXT_EN          (1u << 18)

static void cpsw_check_mode(TIK3CpswState *s, unsigned port, uint32_t ctl)
{
    uint32_t mode = cpsw_port_mode(s, port);
    bool xg = ctl & (MAC_CTL_XGIG | MAC_CTL_XGMII_EN);
    bool ext = ctl & MAC_CTL_EXT_EN;
    bool ok;

    if (mode == TI_K3_CPSW_MODE_UNSET || !(ctl & MAC_CTL_GMII_EN) ||
        (s->mode_logged & BIT(port - 1))) {
        return;
    }
    switch (mode) {
    case TI_K3_CPSW_MODE_SGMII:
    case TI_K3_CPSW_MODE_2500BASEX:
        ok = ext && !xg;
        break;
    case TI_K3_CPSW_MODE_QSGMII:
        ok = !ext && !xg;
        break;
    case TI_K3_CPSW_MODE_USXGMII:
        ok = !ext && (ctl & MAC_CTL_XGIG) && (ctl & MAC_CTL_XGMII_EN);
        break;
    default:                            /* RGMII, RMII */
        ok = !xg;
        break;
    }
    if (!ok) {
        s->mode_logged |= BIT(port - 1);
        qemu_log_mask(LOG_GUEST_ERROR, "%s: port %u MAC_CONTROL 0x%08x "
                      "(EXT_EN %d, XGIG/XGMII_EN %d) does not fit the "
                      "board's port mode %s (logged once)\n", cpsw_name(s),
                      port, ctl, ext, xg, cpsw_mode_name[mode]);
    }
}

/*
 * Header ECC and protect CRC of the CPSW RAMs (TRM SPRUJ52E 12.2.2.3.6.12),
 * on an injection through the CPSW's ECC aggregator (a RAM wrapper's
 * ECC_CTRL FORCE_SEC / FORCE_DED, ECC_ERR_CTRL1 ECC_ROW the row,
 * ECC_ERR_CTRL2 ECC_BIT1 the bit). The packet header RAMs are the 256-bit
 * wrappers of TI's appendix sheet 9 (CPSW9G RAM IDs 1-18, CPSW2G 0-3); the
 * others (ALE, EST RAMs) report at once, as the aggregator does for a RAM
 * it sees no accesses of. In the header RAMs nothing is forced unless
 * CPSW_P0_CONTROL_REG RX_ECC_ERR_EN or TX_ECC_ERR_EN is set (12.2.2.3.6.12.1
 * and .2: "must be set ... to test"). With CPSW_CONTROL_REG ECC_CRC_MODE
 * clear the header error is reported at once (no header RAM here: the row
 * is taken as read) with ECC_ROW in ECC_ERR_STAT2 and the bit in
 * ECC_ERR_STAT1 ECC_BIT1, 0 for a bit of the ECC code (255-208), and the
 * aggregator's SEC/DED event to the ESM (the CPSW's ECC_PULSE_INTR); a
 * single-bit error is corrected, a double-bit one changes no modelled
 * header field. With ECC_CRC_MODE set no header bit is flipped, nothing is
 * reported; while the force stays on, each frame leaving the switch has a
 * protect CRC error (cpsw_ecc_protect()): to the host it is dropped
 * (TXST_DROP), to an Ethernet port it goes out with a bad CRC (so it is not
 * put on the netdev, which carries no FCS: a link partner discards it);
 * the egress port's 8-bit TX_MEMORY_PROTECT_ERROR counts it (STAT_PEND
 * while non-zero and the port's statistics are on), no ECC_PULSE_INTR.
 * ERROR_ONCE: one frame.
 */
/* HW-VERIFY(cpsw): a header-RAM injection (FORCE_SEC/FORCE_DED via the CPSW ECC aggregator, ECC_CRC_MODE 0, P0 RX_ECC_ERR_EN or TX_ECC_ERR_EN set) is reported at once with ECC_ERR_STAT2 = ECC_ROW and ECC_ERR_STAT1 ECC_BIT1 = ECC_BIT1 (0 for 208-255), none without an ECC_ERR_EN bit; with ECC_CRC_MODE 1 the next frame to any egress port (any header RAM) has a protect CRC error, counted in that port's TX_MEMORY_PROTECT_ERROR (8 bits, stopping at FFh); TI: 12.2.2.3.6.12.1/.2 give the fields and effects, not which RAM ID serves which port and direction, nor when the forced row is read; check: on the EVM, CPSW0 aggregator 0x02A21000: ECC_VECTOR 0x08 = 1, ECC_ERR_CTRL1 0x18 = 0, ECC_ERR_CTRL2 0x1C = 5, P0_CONTROL 0x0C021004 |= 8000h, ECC_CTRL 0x14 = 4Fh (FORCE_SEC|ONCE|CHECK|ENABLE): SEC_STATUS_REG0 0x40 bit 1 at once (or only after traffic) and ECC_ERR_STAT1 bits 31-16 = 5; then CPSW_CONTROL 0x0C020004 bit 31 = 1, ECC_CTRL = 4Fh again, ping out of port 1: STAT_1 0x0C03A37C or STAT_0 0x0C03A17C counts 1 */
#define NU_CTL_ECC_CRC_MODE     (1u << 31)
#define P0_CTL_ECC_ERR_EN       (3u << 14)  /* RX_ECC_ERR_EN, TX_ECC_ERR_EN */
#define CPSW_ECC_RAMS           20          /* appendix sheet 9 */
#define ECC_W_CTRL              0x14
#define ECC_W_ERR_CTRL2         0x1c
#define ECC_W_FORCE             0x18        /* FORCE_SEC | FORCE_DED */

static bool cpsw_ecc_hdr_ram(TIK3CpswState *s, unsigned ram)
{
    return cpsw_is_9g(s) ? ram >= 1 && ram <= 18 : ram <= 3;
}

static bool cpsw_ecc_err_en(TIK3CpswState *s)
{
    return s->p0[0x004 / 4] & P0_CTL_ECC_ERR_EN;
}

static void cpsw_ecc_inject(void *opaque, unsigned ram, uint32_t ctrl,
                            uint32_t row)
{
    TIK3CpswState *s = opaque;
    uint32_t bit;

    if (!(ctrl & ECC_W_FORCE)) {
        return;
    }
    if (!cpsw_ecc_hdr_ram(s, ram)) {
        ti_k3_ecc_aggr_wrap_error(s->ecc_aggr, ram, row, -1, true);
        return;
    }
    if (!cpsw_ecc_err_en(s) || (s->nu[NU_CONTROL / 4] & NU_CTL_ECC_CRC_MODE)) {
        return;     /* no header bit flipped (protect CRC: below) */
    }
    bit = ti_k3_ecc_aggr_wrap_reg(s->ecc_aggr, ram, ECC_W_ERR_CTRL2) & 0xffff;
    ti_k3_ecc_aggr_wrap_error(s->ecc_aggr, ram, row, bit >= 208 ? 0 : bit,
                              true);
}

/* A frame leaving on @port (0: to the host) with a protect CRC error? */
static bool cpsw_ecc_protect(TIK3CpswState *s, unsigned port)
{
    if (!s->ecc_aggr || !(s->nu[NU_CONTROL / 4] & NU_CTL_ECC_CRC_MODE) ||
        !cpsw_ecc_err_en(s)) {
        return false;
    }
    for (unsigned ram = 0; ram < CPSW_ECC_RAMS; ram++) {
        if (cpsw_ecc_hdr_ram(s, ram) &&
            (ti_k3_ecc_aggr_wrap_reg(s->ecc_aggr, ram, ECC_W_CTRL) &
             ECC_W_FORCE)) {
            ti_k3_ecc_aggr_wrap_error(s->ecc_aggr, ram, 0, -1, false);
            if (cpsw_stat_enabled(s, port)) {
                /* 8 bits, stops at FFh (TRM 12.2.2.3.6.19.8.15 note 2) */
                if (s->stats[port][ST_TX_MEM_PROTECT] < 0xff) {
                    s->stats[port][ST_TX_MEM_PROTECT]++;
                }
                cpsw_stat_changed(s, port, ST_TX_MEM_PROTECT);
            }
            return true;
        }
    }
    return false;
}

/* The port's MAC passes frames: GMII_EN, not CMD_IDLE, PHY link up. */
static bool cpsw_port_up(TIK3CpswState *s, unsigned port)
{
    uint32_t ctl = cpsw_pn(s, port)[PN_MAC_CONTROL / 4];

    return (ctl & MAC_CTL_GMII_EN) && !(ctl & MAC_CTL_CMD_IDLE) &&
           !cpsw_emu_susp(s, cpsw_pn(s, port)[0x3a0 / 4]) &&
           cpsw_phy_link_is_up(&s->port[port - 1]);
}

static bool cpsw_host_up(TIK3CpswState *s)
{
    return s->nu[NU_CONTROL / 4] & NU_CTL_P0_ENABLE;
}

/* HW-VERIFY(cpsw): on MCU_CPSW0 a frame longer than 2024 bytes with its FCS is a long frame whatever a larger RX_MAXLEN (port 0 or port 1) holds: dropped and counted in RXOVERSIZEDFRAMES as for RX_MAXLEN (or, with RX_CEF_EN, cut at 2024), and RX_MAXLEN still reads back the value written; TI: 12.2.1.1.1 gives MCU_CPSW0 a "Maximum frame size of 2024 bytes" and 12.2.1.1.2 lists 9600-byte frames as not supported, while CPSW_PN_RX_MAXLEN_REG keeps its 14-bit field (sheet 69) and no text says what a larger setting does; check: on the EVM, MCU_CPSW0 port 1 (0x46022024) RX_MAXLEN = 3000, from a link partner send frames of 2024 and 2025 bytes (with FCS) and read port 1 RXGOODFRAMES (0x4603A200) and RXOVERSIZEDFRAMES (0x4603A218): 1 and 1 */
static uint32_t cpsw_rx_maxlen(TIK3CpswState *s, unsigned port)
{
    uint32_t v = (port ? cpsw_pn(s, port) : s->p0)[PN_RX_MAXLEN / 4] &
                 RX_MAXLEN_MASK;

    return s->max_frame ? MIN(v, s->max_frame) : v;
}

/*
 * Insert the TX checksum psdata word 2 asks for (bytes from 1). TRM
 * §12.2.1.2.8.2 Figure 12-94 (RX Control Data Word 2): 31:24 result byte,
 * 23:16 start byte, 15 CHECKSUM_INV ("a zero checksum value will be
 * inverted and sent as FFFFh"), 14 reserved, 13:0 byte count ("will have
 * a checksum inserted when this value is non-zero").
 */
static void cpsw_tx_csum(TIK3CpswState *s, uint8_t *buf, size_t len,
                         uint32_t req)
{
    unsigned at = req >> 24, start = (req >> 16) & 0xff;
    unsigned n = req & TX_CSUM_BYTECOUNT;
    uint16_t sum;

    if (!n) {
        return;
    }
    if (!at || !start || start - 1 + n > len || at + 1 > len) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: TX checksum request 0x%08x "
                      "outside the %zu-byte packet, not inserted\n",
                      cpsw_name(s), req, len);
        return;
    }
    sum = net_checksum_finish(net_checksum_add(n, buf + start - 1));
    if (!sum && (req & TX_CSUM_INV)) {
        sum = 0xffff;
    }
    stw_be_p(buf + at - 1, sum);
}

static uint16_t cpsw_fold(uint32_t sum)
{
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return sum;
}

/*
 * RX psdata word 2 for a frame towards the host: TRM §12.2.1.2.8.1
 * Figure 12-89 (TX Status Data Word 2) and §12.2.1.2.8.3.1 (CPPI Transmit
 * Checksum Offload): IPv4/IPv6 UDP and TCP are checked; one or two VLAN
 * tags may come first. 20 IPV4_VALID, 19 IPV6_VALID, 18 TCP_UDP_N (1 =
 * TCP), 17 FRAGMENT, 16 CHECKSUM_ERROR, 15:0 CHECKSUM_ADD (0xFFFF with no
 * error). A UDP checksum of 0 is no error. Fragments are reported with
 * FRAGMENT and no error; their CHECKSUM_ADD (a "count", not specified
 * further) is left 0. A frame shorter than its IP lengths, other IPv6
 * extension headers and other protocols give 0 ("nothing detected").
 * The tags skipped are those CPSW_VLAN_LTYPE names: its inner LTYPE
 * (15:0) always, its outer LTYPE (31:16) only while CPSW_CONTROL
 * S_CN_SWITCH (bit 0) is set (TRM 12.2.1.2.8.3, 12.2.2.3.8.3: "the
 * S_CN_SWITCH bit ... must be set for the Outer VLAN L type to be
 * supported"); behind an unsupported tag nothing is detected.
 * TI Linux 11.02.18 am65-cpsw-nuss.c am65_cpsw_nuss_rx_csum() skips its
 * own check for a valid, unfragmented packet without CHECKSUM_ERROR.
 * HW-VERIFY(cpsw): IPv6 is checked only with UDP/TCP or a fragment header
 * as the IPv6 next header; TI: 12.2.2.3.8.3.1.3/.4 give byte 21 = 11h/06h
 * or 2Ch and name no other extension header; check: a UDP packet behind a
 * hop-by-hop header to the host shows word 2 = 0 in am65_cpsw_nuss_rx_csum().
 */
static uint32_t cpsw_rx_csum_info(TIK3CpswState *s, const uint8_t *f,
                                  size_t len)
{
    uint32_t lt = s->nu[NU_VLAN_LTYPE / 4];
    size_t l3 = 12, l4, l4len;
    uint32_t sum, info;
    unsigned proto;
    bool frag;

    /* HW-VERIFY(cpsw): the walk takes an outer tag (only with S_CN_SWITCH) and then an inner one, in that order, and no other; TI: 12.2.1.2.8.3 and 12.2.2.3.8.3.1 say only that offsets shift with one or two VLAN tags and that S_CN_SWITCH must be set for the outer LTYPE to be supported; check: Linux on the EVM with a debug print of psdata[2] in am65_cpsw_nuss_rx_csum(): send a UDP packet behind an 88A8h tag then an 8100h tag, with bit 0 of 0x46020004 (MCU_CPSW0 CPSW_CONTROL) clear and set; word 2 without IPV4_VALID when clear and with it when set means the model is right */
    if ((s->nu[NU_CONTROL / 4] & NU_CTL_S_CN_SWITCH) && len >= l3 + 4 &&
        lduw_be_p(f + l3) == (lt >> 16)) {
        l3 += 4;
    }
    if (len >= l3 + 4 && lduw_be_p(f + l3) == (lt & 0xffff)) {
        l3 += 4;
    }
    if (len < l3 + 2) {
        return 0;
    }
    if (lduw_be_p(f + l3) == 0x0800) {
        unsigned ihl, tot;

        l3 += 2;
        if (len < l3 + 20 || (f[l3] >> 4) != 4) {
            return 0;
        }
        ihl = (f[l3] & 0xf) * 4;
        tot = lduw_be_p(f + l3 + 2);
        proto = f[l3 + 9];
        if (ihl < 20 || tot < ihl || len < l3 + tot ||
            (proto != IP_PROTO_TCP && proto != IP_PROTO_UDP)) {
            return 0;
        }
        frag = lduw_be_p(f + l3 + 6) & 0x3fff;
        l4 = l3 + ihl;
        l4len = tot - ihl;
        info = RX_CSUM_IPV4_VALID;
        sum = net_checksum_add(8, (uint8_t *)f + l3 + 12);
    } else if (lduw_be_p(f + l3) == 0x86dd) {
        l3 += 2;
        if (len < l3 + 40 || (f[l3] >> 4) != 6) {
            return 0;
        }
        l4 = l3 + 40;
        l4len = lduw_be_p(f + l3 + 4);
        proto = f[l3 + 6];
        frag = proto == 44;
        if (frag) {
            if (len < l4 + 8 || l4len < 8) {
                return 0;
            }
            proto = f[l4];
            l4 += 8;
            l4len -= 8;
        }
        if (len < l4 + l4len ||
            (proto != IP_PROTO_TCP && proto != IP_PROTO_UDP)) {
            return 0;
        }
        info = RX_CSUM_IPV6_VALID;
        sum = net_checksum_add(32, (uint8_t *)f + l3 + 8);
    } else {
        return 0;
    }
    if (proto == IP_PROTO_TCP) {
        info |= RX_CSUM_TCP;
    }
    if (frag) {
        return info | RX_CSUM_FRAGMENT;
    }
    if (proto == IP_PROTO_UDP &&
        (l4len < 8 || !lduw_be_p(f + l4 + 6))) {
        return l4len < 8 ? 0 : info | 0xffff;
    }
    if (proto == IP_PROTO_TCP && l4len < 20) {
        return 0;
    }
    sum += proto + (l4len & 0xffff) + (l4len >> 16);
    sum += net_checksum_add(l4len, (uint8_t *)f + l4);
    sum = cpsw_fold(sum);
    return info | (sum == 0xffff ? 0xffff : RX_CSUM_ERROR | sum);
}

/*
 * IET and EST (TRM SPRUJ52E 12.2.1.2.6.7 and 12.2.1.2.6.8; the registers
 * of sheet 70 l.487 (CPSW_NU_CONTROL IET_ENABLE 17, EST_ENABLE 18),
 * l.845 (PN_CONTROL IET_PORT_EN 16, EST_PORT_EN 17), l.936-972 (PN
 * IET_CONTROL, IET_STATUS, IET_VERIFY, EST_CONTROL), the FIFO_STATUS
 * fields and l.3998-4000 (EST_FETCH_LOC_j at 0x32000, 22 bits); sheet 69
 * l.830-856 and l.1128 for the CPSW2G alike).
 */
#define NU_CTL_IET_EN           (1u << 17)
#define NU_CTL_EST_EN           (1u << 18)
#define PN_CONTROL              0x004
#define PN_CTL_IET_PORT_EN      (1u << 16)
#define PN_CTL_EST_PORT_EN      (1u << 17)
#define PN_TX_PRI_MAP           0x018
#define PN_RX_PRI_MAP           0x020
#define PN_IET_CONTROL          0x040
#define PN_IET_STATUS           0x044
#define PN_IET_VERIFY           0x048
#define PN_FIFO_STATUS          0x050
#define PN_EST_CONTROL          0x060
#define IET_CTL_LINKFAIL        (1u << 3)
#define IET_CTL_DISABLEVERIFY   (1u << 2)
#define IET_ST_VERIFIED         (1u << 0)
#define IET_ST_VERIFY_FAIL      (1u << 1)
#define EST_CTL_ONEBUF          (1u << 0)
#define EST_CTL_BUFSEL          (1u << 1)
#define FIFO_ST_EST_BUFACT      (1u << 18)
#define MAC_CTL_GIG             (1u << 7)
#define CPSW_EST_FETCH_BASE     0x32000 /* CPSW_NU + 0x12000 */
#define CPSW_EST_FETCH_MASK     0x3fffffu
#define CPSW_EST_HELD_MAX       256     /* frames held per port (choice) */

/* What the egress port's time stamping needs to know of a frame. */
typedef struct CpswTxMeta {
    unsigned src;               /* ingress port: 0 the host */
    uint32_t host_ts;           /* host: RX Control Data Word 1 (psdata 1) */
    unsigned pri;               /* switch priority (cpsw_port_send) */
    bool bad_crc;               /* host: an error CRC passed (PASS_CRC) */
    uint8_t in_crc[4];          /* the CRC the frame came in with */
    unsigned host_pri;          /* host: its thread priority (RX_PKTS_PRI) */
} CpswTxMeta;

typedef struct CpswHeldFrame {
    uint8_t pri;                /* switch priority (TX FIFO queue) */
    CpswTxMeta meta;
    size_t len;
    uint8_t data[];
} CpswHeldFrame;

/*
 * One wireside clock in ps (TRM 12.2.1.2.6.8.4: "bytes in Gigabit mode
 * ... nibbles in 10/100Mbps mode"): 8 ns with GIG, 0.8 ns with XGIG (a
 * byte at 10 Gb/s, TI Linux am65_est_cmd_ns_to_cnt() alike), else 40 ns
 * (100 Mb/s; 10 Mb/s is not told apart, a model reading).
 */
static uint64_t cpsw_wire_ps(TIK3CpswState *s, unsigned port)
{
    uint32_t ctl = cpsw_pn(s, port)[PN_MAC_CONTROL / 4];

    if (ctl & MAC_CTL_XGIG) {
        /* HW-VERIFY(cpsw): an EST fetch count on a port with MAC_CONTROL XGIG set is in units of 0.8 ns (one byte time at 10 Gb/s), as TI Linux am65_est_cmd_ns_to_cnt() computes it; TI: TRM 12.2.1.2.6.8.4 gives wireside clocks as bytes in gigabit mode and nibbles in 10/100 Mb/s mode and does not name the XGMII rates; check: no direct check on the EVM (no USXGMII link partner on the board); closest: on a USXGMII port with a 10G partner run tc taprio with one long gate per priority and compare the egress window lengths, measured at the partner, with count x 0.8 ns */
        return 800;
    }
    return (ctl & MAC_CTL_GIG) ? 8000 : 40000;
}

static bool cpsw_est_on(TIK3CpswState *s, unsigned port)
{
    return (s->nu[NU_CONTROL / 4] & NU_CTL_EST_EN) &&
           (cpsw_pn(s, port)[PN_CONTROL / 4] & PN_CTL_EST_PORT_EN);
}

/* The buffer's base location and size in the port's 128 locations. */
static unsigned cpsw_est_buf(TIK3CpswState *s, unsigned port,
                             unsigned *words)
{
    if (cpsw_pn(s, port)[PN_EST_CONTROL / 4] & EST_CTL_ONEBUF) {
        *words = TI_K3_CPSW_EST_FETCH_WORDS;
        return 0;
    }
    *words = TI_K3_CPSW_EST_FETCH_WORDS / 2;
    return (s->est_bufact & (1u << (port - 1))) ? *words : 0;
}

/* The fetch list's length in ns up to its first zero count. */
static uint64_t cpsw_est_list_ns(TIK3CpswState *s, unsigned port)
{
    unsigned words, base = cpsw_est_buf(s, port, &words);
    uint64_t ps = 0;

    for (unsigned j = 0; j < words; j++) {
        uint32_t cnt = (s->est_fetch[port - 1][base + j] >> 8) & 0x3fff;

        if (!cnt) {
            break;
        }
        ps += cnt * cpsw_wire_ps(s, port);
    }
    return ps / 1000;
}

/* A cycle start: two-buffer mode takes EST_BUFSEL (TRM 12.2.1.2.6.8.2). */
static void cpsw_est_cycle_start(TIK3CpswState *s, unsigned port)
{
    uint32_t bit = 1u << (port - 1);
    uint32_t ctl = cpsw_pn(s, port)[PN_EST_CONTROL / 4];

    if (!(ctl & EST_CTL_ONEBUF)) {
        s->est_bufact = (ctl & EST_CTL_BUFSEL) ? s->est_bufact | bit
                                               : s->est_bufact & ~bit;
    }
}

/*
 * Bring the port's cycle up to @now. False while no cycle has started
 * (EST off, or before the ESTF hook's first start).
 */
static bool cpsw_est_advance(TIK3CpswState *s, unsigned port, int64_t now,
                             uint64_t *len)
{
    unsigned i = port - 1;
    uint32_t bit = 1u << i;

    if (!(s->est_active & bit)) {
        return false;
    }
    if (s->est_cycle_ns[i]) {
        int64_t k;

        *len = s->est_cycle_ns[i];
        if (now < s->est_cycle_start[i]) {
            return false;
        }
        k = (now - s->est_cycle_start[i]) / *len;
        if (!(s->est_started & bit) ||
            s->est_cycle_start[i] + k * (int64_t)*len != s->est_cs[i]) {
            s->est_started |= bit;
            s->est_cs[i] = s->est_cycle_start[i] + k * (int64_t)*len;
            cpsw_est_cycle_start(s, port);
        }
        return true;
    }
    if (!(s->est_started & bit)) {
        s->est_started |= bit;
        cpsw_est_cycle_start(s, port);
    }
    *len = cpsw_est_list_ns(s, port);
    if (*len && now >= s->est_cs[i] + (int64_t)*len) {
        s->est_cs[i] += *len;
        cpsw_est_cycle_start(s, port);
        *len = cpsw_est_list_ns(s, port);
        if (*len && now >= s->est_cs[i] + (int64_t)*len) {
            s->est_cs[i] += (now - s->est_cs[i]) / *len * *len;
        }
    }
    return true;
}

/*
 * The fetch allow in force at @now (TRM 12.2.1.2.6.8.4: a command holds
 * its allow for its count of wireside clocks, a zero count to the cycle's
 * end; the 16-clock prefetch is not modelled), and when it next changes
 * (INT64_MAX: never). *@loc gets the location in use. Before a cycle has
 * started every priority may send (a model reading: no schedule runs).
 */
/*
 * EST packet fill (TRM SPRUJ52E 12.2.2.3.6.8.5): with EST_CONTROL
 * EST_FILL_EN, during a fetch with a non-zero count and a zero allow the
 * priorities of the previous non-zero allow of the cycle may still start
 * a frame that ends, with EST_FILL_MARGIN wireside clocks to spare,
 * before the fetch does. cpsw_est_walk() gives that mask in *@fill
 * (0: no fill now) and the ps left in the fetch in *@left_ps.
 */
#define EST_CTL_FILL_EN         (1u << 8)
#define EST_CTL_FILL_MARGIN(v)  (((v) >> 16) & 0x3ff)

static uint32_t cpsw_est_walk(TIK3CpswState *s, unsigned port, int64_t now,
                              int64_t *next, unsigned *loc, uint32_t *fill,
                              uint64_t *left_ps);

static uint32_t cpsw_est_gate(TIK3CpswState *s, unsigned port, int64_t now,
                              int64_t *next, unsigned *loc)
{
    uint32_t fill;
    uint64_t left;

    return cpsw_est_walk(s, port, now, next, loc, &fill, &left);
}

/*
 * One frame of @len bytes (no FCS) on the wire in ps: preamble, frame
 * and FCS at the port's byte time (a wireside clock in gigabit and XGIG
 * modes, two nibble clocks at 10/100).
 */
static uint64_t cpsw_frame_ps(TIK3CpswState *s, unsigned port, size_t len)
{
    uint64_t clk = cpsw_wire_ps(s, port);

    return (len + ETH_FCS_LEN + 8) * (clk == 40000 ? 2 * clk : clk);
}

/* May a fill frame of @len bytes start with @left_ps left in the fetch? */
static bool cpsw_est_fill_fits(TIK3CpswState *s, unsigned port, size_t len,
                               uint64_t left_ps)
{
    uint32_t est = cpsw_pn(s, port)[PN_EST_CONTROL / 4];

    /* HW-VERIFY(cpsw): an EST fill frame (EST_FILL_EN, a zero-allow fetch with a non-zero count) is one of the priorities of the previous non-zero allow of the same cycle, and starts only if preamble + frame + FCS at the port's byte time plus EST_FILL_MARGIN wireside clocks fit in what is left of the zero-allow fetch; frames of one priority stay in order (a frame that does not fit holds those behind it); TI: 12.2.2.3.6.8.5 says fill happens "in the fetch count time associated with a fetched zero allow" for "a smaller packet on a non-timed priority" and that the margin keeps it from conflicting with the next fetch's timed express frame, not which priorities fill nor how the fit is measured (its clock counts are TBD); check: CPSW0 port 1 (0x0C022000) at 1G with EST on, fetch list 0x0C032000 = {1000 clocks allow 01h, 1000 clocks allow 00h, 1000 clocks allow 80h}, EST_CONTROL (0x0C022060) = 100h: send priority 0 frames of 64 and 1518 bytes timed into the zero-allow window and see which leave before the 80h window (a capture with hardware time stamps on the link partner) */
    return cpsw_frame_ps(s, port, len) +
           EST_CTL_FILL_MARGIN(est) * cpsw_wire_ps(s, port) <= left_ps;
}

static uint32_t cpsw_est_walk(TIK3CpswState *s, unsigned port, int64_t now,
                              int64_t *next, unsigned *loc, uint32_t *fill,
                              uint64_t *left_ps)
{
    unsigned i = port - 1, words, base;
    uint32_t prev = 0;
    uint64_t len, pos, acc = 0, unit = cpsw_wire_ps(s, port);
    int64_t end;
    /* HW-VERIFY(cpsw): with EST_ENABLE and EST_PORT_EN set but before a first cycle start (no CPTS ESTF edge yet) a port transmits every priority, and without an ESTF the cycle restarts by itself at the end of the fetch list, timed from the moment EST was enabled; TI: not established in this pass (TRM 12.2.1.2.6.8 describes the fetch list running from the ESTF cycle start; the model note calls the no-ESTF case a model reading); check: no direct check from a shell; closest: on the EVM with JTAG or devmem2 on MCU_CPSW0 with link, set CPSW_CONTROL EST_ENABLE (0x46020004 bit 18) and port 1 EST_PORT_EN (0x46022004 bit 17) with the CPTS ESTF never programmed, write a fetch list that allows only priority 7 (fetch RAM at 0x46032000) and ping: replies leaving the port mean every priority may send before a cycle start, as in the model */
    uint32_t allow = 0xff;

    *loc = 0;
    *fill = 0;
    *left_ps = 0;
    if (!cpsw_est_advance(s, port, now, &len)) {
        *next = (s->est_active & (1u << i)) && s->est_cycle_ns[i] ?
                s->est_cycle_start[i] : INT64_MAX;
        return 0xff;
    }
    base = cpsw_est_buf(s, port, &words);
    end = len ? s->est_cs[i] + (int64_t)len : INT64_MAX;
    pos = (uint64_t)(now - s->est_cs[i]) * 1000;
    for (unsigned j = 0; j < words; j++) {
        uint32_t cmd = s->est_fetch[i][base + j];
        uint64_t cnt = (cmd >> 8) & 0x3fff;

        allow = cmd & 0xff;
        *loc = base + j;
        if (!cnt) {
            break;
        }
        acc += cnt * unit;
        if (pos < acc) {
            *next = MIN(end, s->est_cs[i] + (int64_t)((acc + 999) / 1000));
            if (!allow && (cpsw_pn(s, port)[PN_EST_CONTROL / 4] &
                           EST_CTL_FILL_EN)) {
                *fill = prev;
                *left_ps = acc - pos;
            }
            return allow;
        }
        if (allow) {
            prev = allow;
        }
    }
    /* a zero count, or past the last location: held to the cycle's end */
    *next = end;
    return allow;
}

static void cpsw_port_xmit(TIK3CpswState *s, unsigned port,
                           const uint8_t *buf, size_t len,
                           const CpswTxMeta *m);

/*
 * ---- Transmit flow control: incoming pause frames (TRM SPRUJ52E
 * 12.2.2.3.6.13.3, 802.3x; PFC: 12.2.2.3.6.13.2 names the frame, opcode
 * 0101h with the priority enable vector and eight times) ----
 *
 * A pause frame (LTYPE 8808h, opcode 0001h) whose destination is
 * 01-80-C2-00-00-01 or the port's SA_H/SA_L address loads the port's
 * transmit pause timer with its time in quanta of 512 bit times, while
 * FULLDUPLEX and TX_FLOW_EN are set; a zero time, or a destination that
 * is neither, ends a pause at once. While the timer runs no frame leaves
 * the port: frames wait (in the EST hold queue, FIFO_STATUS
 * TX_PRI_ACTIVE) and go when it runs out. TX_FLOW_EN cleared ends the
 * pause. A PFC frame (opcode 0101h) does the same per priority j with
 * its vector bit j set, for the switch priorities PRI_CTL TX_FLOW_PRI
 * enables. MAC_TX_PAUSETIMER and MAC_TXN_PAUSETIMER_j read the quanta
 * left. Pause frames are good frames (counted, and RXPAUSEFRAMES with
 * TX_FLOW_EN, TRM 12.2.2.3.6.19.1.4) and are filtered unless
 * MAC_CONTROL RX_CMF_EN is set. Pause frames are sent by receive flow
 * control on a full host port (cpsw_rx_fc_*(), below), from SA.
 */
#define MAC_CTL_FULLDUPLEX      (1u << 0)
#define MAC_CTL_TX_FLOW_EN      (1u << 4)
#define MAC_CTL_RX_CEF_EN       (1u << 22)
#define MAC_CTL_RX_CSF_EN       (1u << 23)
#define MAC_CTL_RX_CMF_EN       (1u << 24)
#define PN_PRI_CTL_REG          0x01c
#define PN_SA_L                 0x308
#define PN_SA_H                 0x30c
#define PN_MAC_TX_PAUSETIMER    0x370
#define PN_MAC_TXN_PAUSETIMER   0x380   /* 8 words, priority j */
#define CPSW_PAUSE_ALL          8
#define ST_RXPAUSEFRAMES        (0x0c / 4)

/* One pause quantum (512 bit times) on @port, in ps. */
static uint64_t cpsw_quantum_ps(TIK3CpswState *s, unsigned port)
{
    uint32_t ctl = cpsw_pn(s, port)[PN_MAC_CONTROL / 4];

    return 512 * ((ctl & MAC_CTL_XGIG) ? 100 : (ctl & MAC_CTL_GIG) ? 1000
                                                                   : 10000);
}

/* Load pause timer @i of @port with @quanta (0: it runs out now). */
static void cpsw_pause_load(TIK3CpswState *s, unsigned port, unsigned i,
                            uint32_t quanta)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    s->pause_until[port - 1][i] =
        quanta ? now + (int64_t)(quanta * cpsw_quantum_ps(s, port) / 1000) : 0;
}

/* The quanta pause timer @i of @port has left, rounded up. */
static uint32_t cpsw_pause_left(TIK3CpswState *s, unsigned port, unsigned i)
{
    int64_t left = s->pause_until[port - 1][i] -
                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t q = cpsw_quantum_ps(s, port);

    if (left <= 0 ||
        !(cpsw_pn(s, port)[PN_MAC_CONTROL / 4] & MAC_CTL_TX_FLOW_EN)) {
        return 0;
    }
    return MIN((left * 1000 + q - 1) / q, 0xffff);
}

/*
 * The switch priorities a pause holds on @port at @now (bit j), *next
 * lowered to the first time one of them runs out.
 */
static uint32_t cpsw_pause_hold(TIK3CpswState *s, unsigned port, int64_t now,
                                int64_t *next)
{
    uint32_t hold = 0;

    if (!(cpsw_pn(s, port)[PN_MAC_CONTROL / 4] & MAC_CTL_TX_FLOW_EN)) {
        return 0;
    }
    for (unsigned i = 0; i <= CPSW_PAUSE_ALL; i++) {
        int64_t u = s->pause_until[port - 1][i];

        if (u > now) {
            hold |= i == CPSW_PAUSE_ALL ? 0xff : 1u << i;
            *next = MIN(*next, u);
        }
    }
    return hold;
}

/*
 * ---- Energy Efficient Ethernet (TRM SPRUJ52E 12.2.1.2.6.14, 802.3az;
 * sheet 69 CONTROL_REG EEE_EN, CPSW_NU EEE_PRESCALE, P0/PN IDLE2LPI,
 * LPI2WAKE, EEE_STATUS) ----
 *
 * With CONTROL_REG EEE_EN set, the EEE counts run on CPPI_ICLK divided
 * by EEE_PRESCALE (the "pre-scaler is used to clock all EEE-related
 * counters"; ale-clock-hz is CPPI_ICLK; 0: the prescaler is off and no
 * count ends; an IDLE2LPI of 0 never enters LPI). An Ethernet port's transmit enters the LPI state once it
 * has been idle for IDLE2LPI counts ("If another packet is received for
 * transmit during the count then the count is restarted"); a frame for
 * a port in LPI starts the LPI2WAKE count, during which the frame waits
 * (TX_FIFO_HOLD "asserted in the LPI state and during the LPI2WAKE count
 * time"; it then goes, the port "available for transmit"). The host port
 * (port 0) is in LPI when its transmit and receive have both been idle
 * for P0 IDLE2LPI counts; host traffic in LPI starts P0's LPI2WAKE count
 * (TX_WAKE), the host's frames are not held. EEE_STATUS: WAIT_IDLE2LPI
 * while the idle count runs, TX_LPI (and on port 0 RX_LPI) in LPI,
 * TX_WAKE during the LPI2WAKE count, TX_FIFO_HOLD for both, TX_FIFO_EMPTY
 * an Ethernet port's transmit queue empty (no frame held), RX_FIFO_EMPTY
 * 1 (frames are taken at once). An Ethernet port's RX_LPI is its PHY's
 * receive LPI indication, the GPIO in "phy-rx-lpi" (line p - 1 for port
 * p; not wired on the J784S4 model, high from the start as TI's reset
 * value of RX_LPI). Not modelled: TX_LPI_CLKSTOP_EN (clock gating), the
 * LPI signalling towards the PHY.
 *
 * The clock stop interface (GPIO in "eee-clkstop-req", the LPSC's
 * EEE_CLKSTOP_REQ; not wired on the J784S4 model, the PSC does not drive
 * it): with REQ high, EEE_EN set and EEE_PHY_ONLY clear, once every port
 * (the host port and each Ethernet port) is in LPI, EEE_CLKSTOP_ACK
 * (SUBSSYSTEM_STATUS bit 0) is set ("When all transmit and receive ports
 * are in the LPI state ... the EEE_CLKSTOP_ACK signal is asserted") and
 * stays set while REQ is high. REQ falling clears ACK ("deasserted on the
 * clock after the de-assertion of EEE_CLKSTOP_REQ") and, ACK having been
 * set, starts every port's LPI2WAKE count ("Upon the deassertion of
 * EEE_CLKSTOP_REQ, the Ethernet ports will" count LPI2WAKE). An Ethernet
 * port counts as in LPI for ACK only while its PHY indicates receive LPI
 * ("all transmit and receive ports"). With ACK set, a PHY removing its
 * receive LPI indication asserts EEE_CLKSTOP_WAKEUP (GPIO out
 * "eee-clkstop-wakeup", for the LPSC; not wired on the J784S4 model),
 * which drops with ACK ("synchronously deasserted with EEE_CLKSTOP_ACK").
 */
/* HW-VERIFY(cpsw): EEE_CLKSTOP_WAKEUP rises when, with EEE_CLKSTOP_ACK set, an Ethernet port's PHY removes its receive LPI indication, and falls with ACK (REQ falling or EEE_EN cleared); ACK is not set while a PHY indicates no receive LPI; TI: TRM SPRUJ52E 12.2.1.2.6.14 gives the wakeup, not whether WAKEUP is visible in a register, nor whether a PHY already out of receive LPI when ACK would be set holds ACK off; check: on the EVM with MCU_CPSW0 in the clock stop (ACK, see above), send a frame to its PHY from the link partner and watch the LPSC leave the clock stop (PSC MDSTAT of the MCU CPSW LPSC) */
/* HW-VERIFY(cpsw): SUBSSYSTEM_STATUS EEE_CLKSTOP_ACK reads 1 once EEE_CLKSTOP_REQ is high and the host port and every Ethernet port are in LPI (EEE_STATUS TX_LPI), with CONTROL_REG EEE_EN set and EEE_PHY_ONLY clear, and stays 1 while REQ is high even when traffic wakes a port; REQ falling clears it and starts each port's LPI2WAKE count; TI: TRM SPRUJ52E 12.2.1.2.6.14 gives the handshake, not whether EEE_PHY_ONLY ("does not gate the clock") keeps ACK low, whether an Ethernet port's receive LPI must also be indicated, nor what host traffic does while ACK is set; check: on the EVM with MCU_CPSW0 idle in LPI (see the EEE check above), put the module's LPSC into its clock-stop request (PSC MDCTL of the MCU CPSW LPSC) and read 0x4600001C bit 0, then with 0x4600000C = 3 (EEE_PHY_ONLY) */
/* HW-VERIFY(cpsw): the EEE counts (IDLE2LPI, LPI2WAKE) tick every EEE_PRESCALE CPPI_ICLK cycles and none ends while EEE_PRESCALE is 0; an Ethernet port enters transmit LPI after IDLE2LPI counts with no frame sent (from its last frame or from EEE_EN being set), a frame then waits LPI2WAKE counts before it leaves; EEE_STATUS reads WAIT_IDLE2LPI (bit 0) while counting, TX_LPI (2) and TX_FIFO_HOLD (4) in LPI, TX_WAKE (3) and TX_FIFO_HOLD during the wake count; TI: TRM SPRUJ52E 12.2.1.2.6.14 gives the sequence and the field names, not whether the prescaler divides by the value or by the value + 1, what an IDLE2LPI of 0 does (the model: no LPI), nor where the first idle count starts; check: on the EVM with MCU_CPSW0 linked (Linux up, then idle): devmem2 0x4602002C w 0x64 (EEE_PRESCALE 100, 1 count = 300 ns at 333 MHz), 0x46022030 w 0x100000 (IDLE2LPI ~0.31 s), 0x46022034 w 0x1000 (LPI2WAKE), 0x4600000C w 1 (EEE_EN); read 0x46022038 at once (bit 0 set), after 1 s (bits 2 and 4 set), then ping out of eth0 and time the first reply against later ones */
#define SS_CONTROL              0x00c
#define SS_CTL_EEE_EN           (1u << 0)
#define SS_CTL_EEE_PHY_ONLY     (1u << 1)
#define SS_STATUS               0x01c
#define SS_ST_EEE_CLKSTOP_ACK   (1u << 0)
#define NU_EEE_PRESCALE         0x02c
#define PN_IDLE2LPI             0x030
#define PN_LPI2WAKE             0x034
#define PN_EEE_STATUS           0x038
#define EEE_ST_WAIT_IDLE2LPI    (1u << 0)
#define EEE_ST_RX_LPI           (1u << 1)
#define EEE_ST_TX_LPI           (1u << 2)
#define EEE_ST_TX_WAKE          (1u << 3)
#define EEE_ST_TX_FIFO_HOLD     (1u << 4)
#define EEE_ST_RX_FIFO_EMPTY    (1u << 5)
#define EEE_ST_TX_FIFO_EMPTY    (1u << 6)

static bool cpsw_eee_on(TIK3CpswState *s)
{
    return s->ss[SS_CONTROL / 4] & SS_CTL_EEE_EN;
}

/* One EEE count in ns; 0 while the prescaler is off. */
static uint64_t cpsw_eee_count_ns(TIK3CpswState *s)
{
    uint32_t pre = s->nu[NU_EEE_PRESCALE / 4] & 0xfff;

    if (!pre || !s->ale_clock_hz) {
        return 0;
    }
    return MAX(muldiv64(pre, NANOSECONDS_PER_SECOND, s->ale_clock_hz), 1);
}

static const uint32_t *cpsw_eee_regs(TIK3CpswState *s, unsigned port)
{
    return port ? cpsw_pn(s, port) : s->p0;
}

/* Port @port (0 the host) in the LPI state at @now? */
static bool cpsw_eee_lpi(TIK3CpswState *s, unsigned port, int64_t now)
{
    uint64_t c = cpsw_eee_count_ns(s);
    uint64_t idle = cpsw_eee_regs(s, port)[PN_IDLE2LPI / 4] & 0xffffff;

    if (!cpsw_eee_on(s) || !c || !idle || now < s->eee_wake_ns[port]) {
        return false;
    }
    return now - s->eee_idle_ns[port] >= (int64_t)(idle * c);
}

/*
 * Traffic on port @port at @now: in LPI the LPI2WAKE count starts; the
 * idle count starts again (an Ethernet port's when its frame goes).
 */
/* Every port in LPI: the condition for EEE_CLKSTOP_ACK (see above). */
static bool cpsw_eee_all_lpi(TIK3CpswState *s, int64_t now)
{
    if (!cpsw_eee_on(s) || (s->ss[SS_CONTROL / 4] & SS_CTL_EEE_PHY_ONLY)) {
        return false;
    }
    for (unsigned p = 0; p <= s->num_ports; p++) {
        if (!cpsw_eee_lpi(s, p, now) ||
            (p && !(s->eee_phy_rx_lpi & (1u << (p - 1))))) {
            return false;
        }
    }
    return true;
}

/* EEE_CLKSTOP_ACK, latched while EEE_CLKSTOP_REQ is high. */
static bool cpsw_eee_clkstop_ack(TIK3CpswState *s, int64_t now)
{
    if (s->eee_clkstop_req && !s->eee_clkstop_ack &&
        cpsw_eee_all_lpi(s, now)) {
        s->eee_clkstop_ack = true;
    }
    return s->eee_clkstop_ack;
}

/* ACK cleared: EEE_CLKSTOP_WAKEUP drops with it. */
static void cpsw_eee_ack_off(TIK3CpswState *s)
{
    s->eee_clkstop_ack = false;
    if (s->eee_clkstop_wakeup) {
        s->eee_clkstop_wakeup = false;
        qemu_irq_lower(s->eee_clkstop_wakeup_irq);
    }
}

static void cpsw_eee_activity(TIK3CpswState *s, unsigned port, int64_t now)
{
    cpsw_eee_clkstop_ack(s, now);       /* all in LPI before this traffic */
    if (cpsw_eee_lpi(s, port, now)) {
        s->eee_wake_ns[port] = now +
            (int64_t)((cpsw_eee_regs(s, port)[PN_LPI2WAKE / 4] & 0xffffff) *
                      cpsw_eee_count_ns(s));
    }
    s->eee_idle_ns[port] = MAX(now, s->eee_wake_ns[port]);
}

/* A frame for Ethernet port @port at @now must wait until *until. */
static bool cpsw_eee_hold(TIK3CpswState *s, unsigned port, int64_t now,
                          int64_t *until)
{
    if (!cpsw_eee_on(s)) {
        return false;
    }
    if (cpsw_eee_lpi(s, port, now)) {
        cpsw_eee_activity(s, port, now);
    }
    if (now < s->eee_wake_ns[port]) {
        *until = MIN(*until, s->eee_wake_ns[port]);
        return true;
    }
    return false;
}

static uint32_t cpsw_eee_status(TIK3CpswState *s, unsigned port)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t v = EEE_ST_RX_FIFO_EMPTY | EEE_ST_TX_FIFO_EMPTY;
    bool lpi = cpsw_eee_lpi(s, port, now);
    bool wake = cpsw_eee_on(s) && now < s->eee_wake_ns[port];

    if (port && !g_queue_is_empty(&s->est_held[port - 1])) {
        v &= ~EEE_ST_TX_FIFO_EMPTY;
    }
    if (port) {
        /* the PHY's receive LPI indication (GPIO in "phy-rx-lpi") */
        if (s->eee_phy_rx_lpi & (1u << (port - 1))) {
            v |= EEE_ST_RX_LPI;
        }
    } else if (lpi) {
        v |= EEE_ST_RX_LPI;
    }
    if (lpi) {
        v |= EEE_ST_TX_LPI | EEE_ST_TX_FIFO_HOLD;
    } else if (wake) {
        v |= EEE_ST_TX_WAKE | EEE_ST_TX_FIFO_HOLD;
    } else if (cpsw_eee_on(s)) {
        v |= EEE_ST_WAIT_IDLE2LPI;
    }
    return v;
}

/*
 * ---- Rate limiting (TRM SPRUJ52E 12.2.1.2.6.6.1 CPPI port receive,
 * 12.2.1.2.6.6.2 Ethernet port transmit; sheet 69 P0/PN PRI_CIR_REG_j,
 * PRI_EIR_REG_j) ----
 *
 * A priority (port n: the switch priority a frame leaves with; the host
 * port: the CPPI thread a host frame comes on) whose CIR is not 0 is rate
 * limited to "Frequency in MHz * (CIR + EIR) / 32768" Mbit/s, the
 * frequency CPPI_ICLK (ale-clock-hz), the rate counting the inter-packet
 * gap and preamble (20 bytes) with the frame and its FCS: after a frame
 * the priority's next one waits until the frame's time at that rate has
 * passed. Port n's frames wait in its queue, the host's in the UDMAP
 * (offered again by rate_timer). The model has no other traffic that
 * would take the excess rate: EIR adds to CIR whenever CIR is set
 * ("bulk traffic on other non-rate limited threads does impact the excess
 * information rates" is not modelled). The blocks-remaining check
 * (PRI_CTL TX_HOST_BLKS_REM) is cpsw_host_blks_ok().
 */
/* HW-VERIFY(cpsw): a rate-limited priority (PRI_CIR_REG_j not 0) sends at CPPI_ICLK MHz x (CIR + EIR) / 32768 Mbit/s counting 20 bytes of inter-packet gap and preamble per frame with the FCS, the excess rate always available when no other traffic competes, frames above the rate waiting (not dropped); TI: TRM 12.2.1.2.6.6.1-2 give the formula, that the rate includes the 12-byte gap and 8-byte preamble and that bulk traffic impacts the excess rates, not whether the FCS counts or what happens to frames above the rate; check: on the EVM with MCU_CPSW0 (CPPI_ICLK 333 MHz) linked to a PC: devmem2 0x46022140 w 984 (port 1 priority 0 CIR: 333 x 984 / 32768 = 10 Mbit/s), then iperf3 -u -b 50M from the EVM: the PC should receive about 10 Mbit/s (less the gap and preamble share) and the EVM's sender see no drop counted in ENET_PN_TX_PRI_DROP (0x4603A3C0) */
#define PN_PRI_CIR              0x140   /* 8 words, priority j */
#define PN_PRI_EIR              0x160

/* A frame of @bytes at @port's priority @pri, in ns; 0: not limited */
static int64_t cpsw_rate_ns(TIK3CpswState *s, unsigned port, unsigned pri,
                            size_t bytes)
{
    const uint32_t *r = cpsw_eee_regs(s, port);
    uint64_t cir = r[PN_PRI_CIR / 4 + (pri & 7)] & 0xfffffff;
    uint64_t eir = r[PN_PRI_EIR / 4 + (pri & 7)] & 0xfffffff;
    uint64_t bits = ((uint64_t)bytes + 20) * 8;

    if (!cir || !s->ale_clock_hz) {
        return 0;
    }
    return MAX(bits * 32768 * NANOSECONDS_PER_SECOND /
               (s->ale_clock_hz * (cir + eir)), 1);
}

/* May a frame of @port's priority @pri go at @now? Else *next lowered. */
static bool cpsw_rate_ok(TIK3CpswState *s, unsigned port, unsigned pri,
                         int64_t now, int64_t *next)
{
    if (!cpsw_rate_ns(s, port, pri, 0) || now >= s->rate_next[port][pri & 7]) {
        return true;
    }
    *next = MIN(*next, s->rate_next[port][pri & 7]);
    return false;
}

/* A frame of @bytes (with its FCS) has gone at @now on @port's @pri. */
static void cpsw_rate_spend(TIK3CpswState *s, unsigned port, unsigned pri,
                            size_t bytes, int64_t now)
{
    int64_t t = cpsw_rate_ns(s, port, pri, bytes);

    if (t) {
        s->rate_next[port][pri & 7] =
            MAX(now, s->rate_next[port][pri & 7]) + t;
    }
}

/* The host's rate-limited threads may send again: the UDMAP offers them */
static void cpsw_rate_timer(void *opaque)
{
    TIK3CpswState *s = opaque;

    for (unsigned t = 0; s->udmap && t < TI_K3_CPSW_TX_THREADS; t++) {
        ti_k3_udmap_psil_kick(s->udmap, s->psil_tx_base + t);
    }
}

/*
 * ---- Transmit FIFO blocks (TRM SPRUJ52E 12.2.2.3.6.5, 12.2.2.3.6.6.1;
 * sheets 69/70 PN_MAX_BLKS, PN_PRI_CTL) ----
 *
 * A port's transmit FIFO has TX_MAX_BLKS blocks of 1k shared by its eight
 * priority queues. Frames take no wire time here, so a frame is in the
 * FIFO only while it is held (EST gate, pause, EEE wake, rate limit):
 * its blocks are its length with the FCS rounded up to 1k. A host frame
 * on a CPPI thread that is not rate limited (P0 PRI_CIR of the thread 0)
 * waits in the UDMAP while any Ethernet port has fewer than its PRI_CTL
 * TX_HOST_BLKS_REM blocks free (12.2.2.3.6.6.1: bulk host traffic must
 * not block rate-limited host traffic); rate-limited threads do not
 * wait. Frames forwarded from other ports never wait for blocks (the
 * hold queue keeps up to CPSW_EST_HELD_MAX of them) and the receive
 * FIFO (RX_MAX_BLKS) is not modelled: a frame waits in QEMU's queue.
 */
/* HW-VERIFY(cpsw): a frame of n bytes with its FCS takes ceil(n / 1024) blocks of the transmit FIFO, the free count being PN_MAX_BLKS TX_MAX_BLKS less the blocks of the frames waiting in the port's queues (nothing counted for a frame being sent), and a non-rate-limited host thread waits while any Ethernet port's free count is below its PN_PRI_CTL TX_HOST_BLKS_REM; TI: 12.2.2.3.6.5 gives 1k (or 4k) blocks, TX_MAX_BLKS and that the queues share them, 12.2.2.3.6.6.1 the TX_HOST_BLKS_REM rule, neither how a frame is cut into blocks nor what sets 4k blocks; check: CPSW0 with port 1 at 1G, its MAX_BLKS (0x0C022008) TX 16, its priority 0 rate limited to 1 Mbit/s (PRI_CIR_0 0x0C022140 = 82 at 200 MHz CPPI_ICLK): queue 20 host frames of 1500 bytes directed to port 1 on a non-limited thread and read P0 RXGOODFRAMES (0x0C03A000) at once: about 9 taken (16 - 9 + 1 in flight) means the model is right */
#define PN_MAX_BLKS             0x008

static unsigned cpsw_tx_blks_free(TIK3CpswState *s, unsigned port)
{
    unsigned max = (cpsw_pn(s, port)[PN_MAX_BLKS / 4] >> 8) & 0xff, used = 0;

    for (GList *l = s->est_held[port - 1].head; l; l = l->next) {
        used += DIV_ROUND_UP(((CpswHeldFrame *)l->data)->len + ETH_FCS_LEN,
                             1024);
    }
    return used >= max ? 0 : max - used;
}

/* May a host frame on CPPI thread @t enter the switch now? */
static bool cpsw_host_blks_ok(TIK3CpswState *s, unsigned t)
{
    if (cpsw_rate_ns(s, 0, t, 0)) {
        return true;                    /* a rate-limited thread */
    }
    for (unsigned p = 1; p <= s->num_ports; p++) {
        if (cpsw_tx_blks_free(s, p) <
            ((cpsw_pn(s, p)[PN_PRI_CTL_REG / 4] >> 12) & 0xf)) {
            return false;
        }
    }
    return true;
}

/*
 * Packets per priority (TRM SPRUJ52E 12.2.1.2.6.8.7; sheets 69/70
 * CPSW_P0_RX_PKTS_PRI_REG, CPSW_P0_RX_GAP_REG): a non-zero 4-bit
 * RX_PKTS_PRI field PRIn caps the host frames of priority n (the CPPI
 * thread's priority, cpsw_host_thread_pri()) one transmit FIFO holds;
 * a host frame that would pass the cap of a port's FIFO waits in the
 * UDMAP until one leaves (est_run's and the pace timer's kicks). With
 * RX_GAP_EN bit n set the cap is exact; with it clear TI allows "one or
 * two more", the model one. RX_GAP_CNT is kept only (no wire time).
 */
/* HW-VERIFY(cpsw): RX_PKTS_PRI PRIn counts the host frames of CPPI thread priority n waiting in each port's transmit FIFO (a frame being sent not counted), a host frame waiting in the UDMAP while any port's FIFO holds PRIn such frames with P0_RX_GAP RX_GAP_EN bit n set, or PRIn + 1 with it clear; TI: 12.2.1.2.6.8.7 says the value selects the packets allowed in a transmit FIFO priority and that without the receive gap "one or two more" may enter, not which priority (thread or switch queue) is meant, how many more exactly, nor whether the frames wait or drop; check: CPSW0 port 1 priority 0 at 0.5 Mbit/s (PRI_CIR_0 0x0C022140 = 82), P0 RX_PKTS_PRI (0x0C02103C) = 3, RX_GAP (0x0C02104C) = 0x01000001: queue 12 host frames of 60 bytes to port 1 on thread 0, read P0 RXGOODFRAMES (0x0C03A000): 4 taken (one sending, three waiting) means the model is right; with RX_GAP 0x01000000 count how many more go in */
#define P0_RX_PKTS_PRI          0x03c
#define P0_RX_GAP               0x04c

static bool cpsw_host_pkts_ok(TIK3CpswState *s, unsigned pri)
{
    unsigned cap = (s->p0[P0_RX_PKTS_PRI / 4] >> (4 * (pri & 7))) & 0xf;

    if (!cap) {
        return true;
    }
    if (!(s->p0[P0_RX_GAP / 4] & (1u << (pri & 7)))) {
        cap++;                          /* no receive gap: one more */
    }
    for (unsigned p = 1; p <= s->num_ports; p++) {
        GQueue *qs[2] = { &s->est_held[p - 1], &s->pace_fifo[p - 1] };
        unsigned n = 0;

        for (unsigned k = 0; k < 2; k++) {
            for (GList *l = qs[k]->head; l; l = l->next) {
                const CpswHeldFrame *f = l->data;

                n += f->meta.src == 0 && f->meta.host_pri == (pri & 7);
            }
        }
        if (n >= cap) {
            return false;
        }
    }
    return true;
}

static void cpsw_est_run(TIK3CpswState *s);
static void cpsw_pfc_update(TIK3CpswState *s);
static void cpsw_pfc_dst_rule(TIK3CpswState *s, unsigned src, uint32_t mask);

/*
 * After a CONTROL_REG write: EEE_EN set starts every port's idle count,
 * cleared ends LPI and wakes at once (frames waiting go).
 */
static void cpsw_eee_sync(TIK3CpswState *s, bool was)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (cpsw_eee_on(s) == was) {
        return;
    }
    for (unsigned p = 0; p <= TI_K3_CPSW_MAX_PORTS; p++) {
        s->eee_idle_ns[p] = now;
        s->eee_wake_ns[p] = 0;
    }
    cpsw_eee_ack_off(s);
    cpsw_est_run(s);
}

/* The LPSC's EEE_CLKSTOP_REQ (GPIO in "eee-clkstop-req"). */
static void cpsw_eee_clkstop_req_in(void *opaque, int n, int level)
{
    TIK3CpswState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (level && !s->eee_clkstop_req) {
        s->eee_clkstop_req = true;
        cpsw_eee_clkstop_ack(s, now);
    } else if (!level && s->eee_clkstop_req) {
        bool ack = cpsw_eee_clkstop_ack(s, now);

        s->eee_clkstop_req = false;
        cpsw_eee_ack_off(s);
        if (ack) {
            for (unsigned p = 0; p <= s->num_ports; p++) {
                cpsw_eee_activity(s, p, now);
            }
            cpsw_est_run(s);
        }
    }
}

/*
 * Port n + 1's PHY receive LPI indication (GPIO in "phy-rx-lpi"): removed
 * while EEE_CLKSTOP_ACK is set, EEE_CLKSTOP_WAKEUP is asserted.
 */
static void cpsw_eee_phy_rx_lpi_in(void *opaque, int n, int level)
{
    TIK3CpswState *s = opaque;
    uint32_t bit = 1u << n;
    bool ack;

    if (level) {
        s->eee_phy_rx_lpi |= bit;
        return;
    }
    if (!(s->eee_phy_rx_lpi & bit)) {
        return;
    }
    ack = cpsw_eee_clkstop_ack(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    s->eee_phy_rx_lpi &= ~bit;
    if (ack && !s->eee_clkstop_wakeup) {
        s->eee_clkstop_wakeup = true;
        qemu_irq_raise(s->eee_clkstop_wakeup_irq);
    }
}

/*
 * Send what the gates now allow, arm the timer for the next change. The
 * eight queues of a port are served in strict priority order, 7 first
 * (TRM SPRUJ52E 12.2.2.3.6.5: "priority 0 through 7 with 7 the highest
 * priority"; the 9G's PRI_CTL has no transmit priority type), each in
 * arrival order: a queue's first frame that may not go (gate, pause,
 * rate, fill fit) holds the rest of that queue, not the other queues.
 */
static void cpsw_est_run(TIK3CpswState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), next = INT64_MAX;
    bool sent = false;

    for (unsigned p = 1; p <= s->num_ports; p++) {
        GQueue *q = &s->est_held[p - 1];
        int64_t n;
        unsigned loc;
        uint32_t allow, fill = 0, hold;
        uint64_t left = 0;

        if (g_queue_is_empty(q)) {
            continue;
        }
        allow = cpsw_est_on(s, p) ?
                cpsw_est_walk(s, p, now, &n, &loc, &fill, &left) : 0xff;
        if (!cpsw_est_on(s, p)) {
            n = INT64_MAX;
        }
        hold = cpsw_pause_hold(s, p, now, &n);
        if (cpsw_eee_hold(s, p, now, &n)) {
            hold = 0xff;
        }
        allow &= ~hold;
        fill &= ~hold & ~allow;
        for (int pri = 7; pri >= 0; pri--) {
            if (!((allow | fill) & (1u << pri))) {
                continue;
            }
            for (GList *l = q->head; l;) {
                GList *nl = l->next;
                CpswHeldFrame *f = l->data;

                if (f->pri != pri) {
                    l = nl;
                    continue;
                }
                if (((fill & (1u << pri)) &&
                     !cpsw_est_fill_fits(s, p, f->len, left)) ||
                    !cpsw_rate_ok(s, p, pri, now, &n)) {
                    break;
                }
                if (fill & (1u << pri)) {
                    left -= cpsw_frame_ps(s, p, f->len);
                }
                g_queue_delete_link(q, l);
                cpsw_port_xmit(s, p, f->data, f->len, &f->meta);
                g_free(f);
                sent = true;
                l = nl;
            }
        }
        if (!g_queue_is_empty(q)) {
            next = MIN(next, n);
        }
    }
    if (sent && s->udmap) {
        /* FIFO blocks freed: host threads waiting for them may go */
        timer_mod_anticipate(s->rate_timer, now);
    }
    if (next != INT64_MAX) {
        timer_mod(s->est_timer, MAX(next, now + 1));
    } else {
        timer_del(s->est_timer);
    }
    cpsw_pfc_update(s);     /* the transmit FIFOs' blocks changed */
}

static void cpsw_est_timer(void *opaque)
{
    cpsw_est_run(opaque);
}

/* After a CONTROL write: note where EST turns on, flush where it is off. */
static void cpsw_est_sync(TIK3CpswState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (unsigned p = 1; p <= s->num_ports; p++) {
        uint32_t bit = 1u << (p - 1);

        if (cpsw_est_on(s, p) && !(s->est_active & bit)) {
            s->est_active |= bit;
            s->est_started &= ~bit;
            s->est_cs[p - 1] = now;
        } else if (!cpsw_est_on(s, p)) {
            s->est_active &= ~bit;
            s->est_started &= ~bit;
        }
    }
    cpsw_est_run(s);
}

void ti_k3_cpsw_est_cycle(TIK3CpswState *s, unsigned port, int64_t start_ns,
                          uint64_t period_ns)
{
    if (port < 1 || port > s->num_ports) {
        return;
    }
    s->est_cycle_start[port - 1] = start_ns;
    s->est_cycle_ns[port - 1] = period_ns;
    s->est_started &= ~(1u << (port - 1));
    s->est_cs[port - 1] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    cpsw_est_run(s);
}

/*
 * PN_FIFO_STATUS (sheet 70): TX_PRI_ACTIVE the queues holding a frame,
 * TX_E_MAC_ALLOW the express priorities (0xff, or ~MAC_PREMPT while
 * IET_ENABLE and IET_PORT_EN are set: a model reading of "Express Queue
 * Priority Allow"), EST_BUFACT the buffer in use (in one-buffer mode the
 * upper address bit of the location in use, TRM 12.2.1.2.6.8.2). The
 * EST count and address errors stay 0.
 */
static uint32_t cpsw_fifo_status(TIK3CpswState *s, unsigned port)
{
    uint32_t *r = cpsw_pn(s, port);
    uint32_t v = 0, express = 0xff;
    unsigned loc = 0;
    int64_t next;

    for (GList *l = s->est_held[port - 1].head; l; l = l->next) {
        v |= 1u << ((CpswHeldFrame *)l->data)->pri;
    }
    if ((s->nu[NU_CONTROL / 4] & NU_CTL_IET_EN) &&
        (r[PN_CONTROL / 4] & PN_CTL_IET_PORT_EN)) {
        /* HW-VERIFY(cpsw): CPSW_PN_FIFO_STATUS_REG TX_E_MAC_ALLOW (bits 15:8) reads FFh with IET off and the complement of CPSW_PN_IET_CONTROL_REG MAC_PREMPT (bits 23:16) at once while CPSW_CONTROL IET_ENABLE and the port's IET_PORT_EN are set; TI: sheets 70/71 name the field Express Queue Priority Allow with no rule for its value, and TRM 12.2.1.2.6.7 says the hardware switch of a queue from express to preempt happens only under conditions the model does not track; check: Linux on the EVM with a link on MCU_CPSW0: ethtool --set-mm eth0 pmac-enabled on tx-enabled on verify-enabled off and make two queues preemptible (tc mqprio ... fp), then devmem2 0x46022050 w: bits 15:8 equal to the complement of bits 23:16 of devmem2 0x46022040 w means the model is right; with IET off bits 15:8 read FFh */
        express &= ~(r[PN_IET_CONTROL / 4] >> 16);
    }
    v |= (express & 0xff) << 8;
    if (cpsw_est_on(s, port)) {
        cpsw_est_gate(s, port, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                      &next, &loc);
    }
    if (r[PN_EST_CONTROL / 4] & EST_CTL_ONEBUF) {
        v |= loc >= TI_K3_CPSW_EST_FETCH_WORDS / 2 ? FIFO_ST_EST_BUFACT : 0;
    } else if (s->est_bufact & (1u << (port - 1))) {
        v |= FIFO_ST_EST_BUFACT;
    }
    return v;
}

/*
 * PN_IET_STATUS: the verify handshake (TRM 12.2.1.2.6.7.1 step 4:
 * "Verification and response will occur immediately after clearing"
 * MAC_LINKFAIL). Nothing runs while MAC_LINKFAIL or MAC_DISABLEVERIFY is
 * set, IET_ENABLE or IET_PORT_EN clear, or the port down. Then, with
 * "iet-partner" on (default; the link partner is taken as an IET MAC that
 * responds), MAC_VERIFIED at once; with it off, MAC_VERIFY_FAIL once
 * MAC_VERIFY_CNT wireside clocks have passed (model choices: no verify
 * mPackets go on the wire, no retries are counted).
 */
static uint32_t cpsw_iet_status(TIK3CpswState *s, unsigned port)
{
    uint32_t *r = cpsw_pn(s, port);
    uint32_t ctl = r[PN_IET_CONTROL / 4];
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t wait;

    if ((ctl & (IET_CTL_LINKFAIL | IET_CTL_DISABLEVERIFY)) ||
        !(s->nu[NU_CONTROL / 4] & NU_CTL_IET_EN) ||
        !(r[PN_CONTROL / 4] & PN_CTL_IET_PORT_EN) || !cpsw_port_up(s, port)) {
        return 0;
    }
    /* HW-VERIFY(cpsw): CPSW_PN_IET_STATUS_REG reads MAC_VERIFIED (bit 0) at once after MAC_LINKFAIL is cleared with IET enabled and link up (property iet-partner on, the default: the link partner is taken to answer the verify mPacket), and MAC_VERIFY_FAIL (bit 1) after MAC_VERIFY_CNT wireside clocks with it off, with no retries; TI: TRM 12.2.1.2.6.7.1 step 4 says verification and response occur immediately after clearing MAC_LINKFAIL, without a time or the retry behaviour; check: Linux on the EVM, MCU_CPSW0 cabled to a NIC without frame preemption: ethtool --set-mm eth0 pmac-enabled on tx-enabled on verify-enabled on, then ethtool --show-mm eth0 and devmem2 0x46022044 w: hardware should show verify failed (bit 1) after the verify time ran out; against an IET-capable partner bit 0, and how long it takes to appear */
    if (s->iet_partner) {
        return IET_ST_VERIFIED;
    }
    wait = (r[PN_IET_VERIFY / 4] & 0xffffff) * cpsw_wire_ps(s, port) / 1000;
    return now - s->iet_verify_ns[port - 1] >= (int64_t)wait ?
           IET_ST_VERIFY_FAIL : 0;
}

/*
 * The received packet priority of a frame entering port @port (0 the
 * host, TRM SPRUJ52E 12.2.2.3.6.2 and 12.2.2.3.6.3, rules 1-4): with a
 * first LTYPE of VLAN_LTYPE_SEL (CPSW_NU VLAN_LTYPE's inner type, or
 * 0x8100) the tag's PCP (VLAN and priority tags alike); else an IPv4 or
 * IPv6 frame's DSCP through the port's RX_DSCP_MAP while its CONTROL
 * DSCP_IPV4_EN / DSCP_IPV6_EN is set (cpsw_dscp_pri()); else the port's
 * PORT_PRI (PORT_VLAN 15:13). @how, if given, says which rule gave it:
 * 1 a tag, 2 IPv4 DSCP, 3 IPv6 DSCP, 4 the port.
 */
static unsigned cpsw_pkt_pri(TIK3CpswState *s, unsigned port,
                             const uint8_t *buf, size_t len, unsigned *how)
{
    const uint32_t *r = port ? cpsw_pn(s, port) : s->p0;
    uint16_t lt = len >= 16 ? lduw_be_p(buf + 12) : 0;
    unsigned rule = 4, pri;
    int d;

    if (lt && (lt == (s->nu[0x050 / 4] & 0xffff) || lt == ETH_P_VLAN)) {
        rule = 1;
        pri = buf[14] >> 5;
    } else if ((d = cpsw_dscp_pri(s, port, buf, len)) >= 0) {
        rule = lt == 0x0800 ? 2 : 3;
        pri = d;
    } else {
        pri = (r[PN_PORT_VLAN / 4] >> 13) & 7;
    }
    if (how) {
        *how = rule;
    }
    return pri;
}

/*
 * The header packet priority (TRM 12.2.2.3.6.2): the received packet
 * priority through the ingress port's RX_PRI_MAP. It is the priority of
 * a VLAN tag inserted or replaced on egress in VLAN-aware mode
 * (12.2.2.3.6.2.1 processes (2) and (4)) and, for a frame from an
 * Ethernet port, the value the egress port maps to its switch priority.
 */
static unsigned cpsw_hdr_pri(TIK3CpswState *s, unsigned port,
                             const uint8_t *buf, size_t len)
{
    const uint32_t *r = port ? cpsw_pn(s, port) : s->p0;
    unsigned pri = cpsw_pkt_pri(s, port, buf, len, NULL);

    return (r[PN_RX_PRI_MAP / 4] >> (4 * pri)) & 7;
}

/*
 * A host frame's value for the destination's switch priority (TRM
 * 12.2.2.3.6.3, the "received packet thread"): the CPPI thread it came
 * on (@thread, 0-7); for a tagged frame with P0_CONTROL RX_REMAP_VLAN
 * (16), an IPv4 frame with DSCP_IPV4_EN and RX_REMAP_DSCP_V4 (17), or an
 * IPv6 frame with DSCP_IPV6_EN and RX_REMAP_DSCP_V6 (18) the packet
 * priority instead.
 */
#define P0_CTL_RX_REMAP_VLAN    (1u << 16)
#define P0_CTL_RX_REMAP_DSCP_V4 (1u << 17)
#define P0_CTL_RX_REMAP_DSCP_V6 (1u << 18)

static unsigned cpsw_host_thread_pri(TIK3CpswState *s, const uint8_t *buf,
                                     size_t len, unsigned thread)
{
    static const uint32_t remap[5] = {
        [1] = P0_CTL_RX_REMAP_VLAN, [2] = P0_CTL_RX_REMAP_DSCP_V4,
        [3] = P0_CTL_RX_REMAP_DSCP_V6,
    };
    unsigned how;
    unsigned pri = cpsw_pkt_pri(s, 0, buf, len, &how);

    return (s->p0[PN_CONTROL / 4] & remap[how]) ? pri : thread & 7;
}

/*
 * ---- CPTS Ethernet events (TRM SPRUJ52E 12.2.1.2.7.13.5, .15, and
 * 12.2.1.2.6.8.6; registers sheet 69 PN_TS_CTL 0x22310, TS_SEQ_LTYPE,
 * TS_VLAN_LTYPE, TS_CTL_LTYPE2, TS_CTL2, sheet 70 alike) ----
 *
 * A frame is a time sync frame of port n, received or sent from the host
 * port, when the TRM's criteria for Annex D (IPv4/UDP), Annex E
 * (IPv6/UDP) or Annex F (IEEE 802.3 LTYPE) hold. The VLAN rules are read
 * as one uniform walk (the TRM's lists a-h): an outer tag matching
 * TS_VLAN_LTYPE1 (with VLAN_LTYPE1_EN) or TS_VLAN_LTYPE2 (with
 * VLAN_LTYPE2_EN); after an LTYPE1 tag, an inner one matching
 * TS_VLAN_LTYPE2 (with VLAN_LTYPE2_EN); then the frame's LTYPE: 0x0800
 * (D), 0x86dd (E), TS_LTYPE1 or, with TS_LTYPE2_EN, TS_LTYPE2 (F).
 * TS_319/TS_320 are the UDP destination ports 0x013F/0x0140 (the TRM's
 * text; the sheet's field description says "Destination IP Address").
 * The event: EVENT_1 MESSAGE_TYPE = the PTP messageType (first byte, low
 * nibble), SEQUENCE_ID the 16 bits at TS_SEQ_ID_OFFSET of the PTP
 * message, EVENT_2 DOMAIN the byte at TS_DOMAIN_OFFSET, PORT_NUMBER the
 * MAC port, PREMPT_QUEUE 0 (frames are never preempted here); the time
 * stamp when the frame arrives (RX) or goes out on the wire (TX). The
 * model has no receive errors, so every received frame qualifies.
 */
#define PN_TS_CTL               0x310
#define PN_TS_SEQ_LTYPE         0x314
#define PN_TS_VLAN_LTYPE        0x318
#define PN_TS_CTL_LTYPE2        0x31c
#define PN_TS_CTL2              0x320
#define TS_RX_ANNEX_F           (1u << 0)
#define TS_RX_VLAN_LT1          (1u << 1)
#define TS_RX_VLAN_LT2          (1u << 2)
#define TS_RX_ANNEX_D           (1u << 3)
#define TS_TX_SHIFT             4       /* TX_ANNEX_F .. TX_ANNEX_D */
#define TS_LTYPE2_EN            (1u << 8)
#define TS_RX_ANNEX_E           (1u << 9)
#define TS_TX_ANNEX_E           (1u << 10)
#define TS_TX_HOST_TS_EN        (1u << 11)
#define TS2_107                 (1u << 16)
#define TS2_129                 (1u << 17)      /* .. TS_132 bit 20 */
#define TS2_319                 (1u << 21)
#define TS2_320                 (1u << 22)
#define TS2_TTL_NONZERO         (1u << 23)
#define TS2_UNI_EN              (1u << 24)
#define HOST_TS_EN              (1u << 31)      /* RX Control Data Word 1 */
#define EST_CTL_TS_EN           (1u << 2)
#define EST_CTL_TS_FIRST        (1u << 3)
#define EST_CTL_TS_ONEPRI       (1u << 4)
#define NU_EST_TS_DOMAIN        0x054

/* The UDP destination port: enabled as event (319) or general (320). */
static bool cpsw_ts_udp_port(uint32_t lt2, const uint8_t *dport)
{
    uint16_t d = lduw_be_p(dport);

    return (d == 319 && (lt2 & TS2_319)) || (d == 320 && (lt2 & TS2_320));
}

/* The PTP group address number 107, 129-132 (224.0.x.n, ff0M::n). */
static bool cpsw_ts_group(uint32_t lt2, unsigned n)
{
    if (n == 107) {
        return lt2 & TS2_107;
    }
    return n >= 129 && n <= 132 && (lt2 & (TS2_129 << (n - 129)));
}

static bool cpsw_ts_decode(TIK3CpswState *s, unsigned port, bool tx,
                           const uint8_t *f, size_t len, uint32_t *ev1,
                           uint32_t *dom)
{
    uint32_t *r = cpsw_pn(s, port);
    uint32_t ctl = r[PN_TS_CTL / 4], lt2 = r[PN_TS_CTL_LTYPE2 / 4];
    uint32_t ctl2 = r[PN_TS_CTL2 / 4], seq = r[PN_TS_SEQ_LTYPE / 4];
    uint32_t vl = r[PN_TS_VLAN_LTYPE / 4];
    unsigned sh = tx ? TS_TX_SHIFT : 0;
    bool en_f = ctl & (TS_RX_ANNEX_F << sh);
    bool en_d = ctl & (TS_RX_ANNEX_D << sh);
    bool en_e = ctl & (tx ? TS_TX_ANNEX_E : TS_RX_ANNEX_E);
    bool v1 = ctl & (TS_RX_VLAN_LT1 << sh), v2 = ctl & (TS_RX_VLAN_LT2 << sh);
    unsigned seq_off = (seq >> 16) & 0x3f, dom_off = (ctl2 >> 16) & 0x3f;
    size_t off = 12, ptp;
    uint16_t lt;
    unsigned mt;

    if (!en_f && !en_d && !en_e) {
        return false;
    }
    if (len < off + 2) {
        return false;
    }
    lt = lduw_be_p(f + off);
    if (v1 && lt == (vl & 0xffff)) {
        off += 4;
        if (len < off + 2) {
            return false;
        }
        lt = lduw_be_p(f + off);
        if (v2 && lt == (vl >> 16)) {
            off += 4;
            if (len < off + 2) {
                return false;
            }
            lt = lduw_be_p(f + off);
        }
    } else if (v2 && lt == (vl >> 16)) {
        off += 4;
        if (len < off + 2) {
            return false;
        }
        lt = lduw_be_p(f + off);
    }
    off += 2;                           /* the LTYPE's next byte */
    if (en_f && (lt == (seq & 0xffff) ||
                 ((ctl & TS_LTYPE2_EN) && lt == (lt2 & 0xffff)))) {
        ptp = off;
    } else if (en_d && lt == ETH_P_IP) {
        const uint8_t *ip = f + off;

        if (len < off + 28 || ip[0] != 0x45 || (ip[6] & 0x1f) || ip[7] ||
            (!(lt2 & TS2_TTL_NONZERO) && ip[8] != 1) || ip[9] != 0x11) {
            return false;
        }
        /* 224.0.1.129-132, 224.0.0.107 */
        if (!(lt2 & TS2_UNI_EN) &&
            !(ip[16] == 224 && ip[17] == 0 &&
              ip[18] == (ip[19] == 107 ? 0 : 1) &&
              cpsw_ts_group(lt2, ip[19]))) {
            return false;
        }
        if (!cpsw_ts_udp_port(lt2, ip + 22)) {
            return false;
        }
        ptp = off + 28;
    } else if (en_e && lt == ETH_P_IPV6) {
        const uint8_t *ip = f + off, *d = ip + 24;
        unsigned n;

        if (len < off + 48 || (ip[0] >> 4) != 6 || ip[6] != 0x11 ||
            (!(lt2 & TS2_TTL_NONZERO) && ip[7] != 1)) {
            return false;
        }
        if (!(lt2 & TS2_UNI_EN)) {
            n = lduw_be_p(d + 14);
            if (d[0] != 0xff || (d[1] >> 4) ||
                !((ctl2 & 0xffff) & (1u << (d[1] & 0xf))) ||
                !buffer_is_zero(d + 2, 12) ||
                !cpsw_ts_group(lt2, n == 0x6b ? 107 : n - 0x100)) {
                return false;
            }
        }
        if (!cpsw_ts_udp_port(lt2, ip + 42)) {
            return false;
        }
        ptp = off + 48;
    } else {
        return false;
    }
    if (len < ptp + MAX(seq_off + 2, dom_off + 1)) {
        return false;
    }
    mt = f[ptp] & 0xf;
    if (!((ctl >> 16) & (1u << mt))) {
        return false;
    }
    *ev1 = (mt << 16) | lduw_be_p(f + ptp + seq_off);
    *dom = f[ptp + dom_off];
    return true;
}

/* A frame from port @p received: its Ethernet receive event. */
static void cpsw_ts_rx(TIK3CpswState *s, TIK3CpswPort *p, const uint8_t *f,
                       size_t len, uint64_t ts)
{
    uint32_t ev1, dom;

    if (p->rx_ts_done) {
        p->rx_ts_done = false;  /* the held frame again: pushed already */
        return;
    }
    if (ti_k3_cpts_enabled(&s->cpts) &&
        cpsw_ts_decode(s, p->num, false, f, len, &ev1, &dom)) {
        ti_k3_cpts_push_event(&s->cpts, TI_K3_CPTS_EV_RX, p->num, ev1, dom,
                              ts);
    }
}

/*
 * A frame goes out on MAC port @port: the Ethernet transmit event (host
 * frames only, "sent by host port 0"), the host transmit event (the
 * descriptor's TIMESTAMP_EN with the port's TS_TX_HOST_TS_EN), and the
 * EST time stamp event on express traffic (EST_TS_EN; not when a host
 * event is made: "will not override host sent timestamps"). The EST
 * event's "time interval" is read as the ESTF cycle (12.2.1.2.6.8: "EST
 * operates on a repeating time interval generated by the CPTS EST
 * function generator"); express = every priority without IET, else the
 * priorities not in MAC_PREMPT.
 */
/* HW-VERIFY(cpts): EST_TS_FIRST's "time interval" is the port's ESTFn cycle: one EST time stamp event (type 7, host transmit) for the first express frame sent in each cycle; no EST event for a frame that already made a host transmit event; TI: 12.2.2.3.6.8.6 EST time stamps ("first express packet in each time interval", "will not override host sent timestamps"), the interval not defined; check: CPSW0 port 1 (0x0C022000): EST on with a 1 ms ESTF1 cycle, EST_CONTROL 0x060 EST_TS_EN | EST_TS_FIRST, send 3 express frames inside one cycle and read the CPTS FIFO (0x0C03D034-40): expect one type 7 event */
/* HW-VERIFY(cpts): an Ethernet transmit event (type 5) is made only for time sync frames sent by the host port, not for ones the switch forwards from another Ethernet port, and none for a frame dropped by TX_PRIn_MAXLEN; TI: 12.2.2.3.7.13.5.2 transmit criteria ("The packet was sent by host port 0" among them as read by the CPTS implementer; the ALE normally keeps 01:1B:19 and 01:80:C2:00:00:0E frames from being forwarded); check: CPSW0 ports 1 and 2 forwarding (ALE bypass off, a multicast entry for 01:1B:19:00:00:00 with ports 1|2), TS_CTL 0x22310 TX_ANNEX_F_EN + MSG_TYPE_EN on port 2, send a Sync into port 1 and see whether a type 5 event for port 2 appears */
static void cpsw_ts_tx(TIK3CpswState *s, unsigned port, const uint8_t *f,
                       size_t len, const CpswTxMeta *m)
{
    uint32_t *r = cpsw_pn(s, port);
    uint32_t ev1, dom, est = r[PN_EST_CONTROL / 4], express = 0xff;
    uint64_t ts;
    unsigned i = port - 1;
    bool host_ev;

    if (!ti_k3_cpts_enabled(&s->cpts)) {
        return;
    }
    ts = ti_k3_cpts_now(&s->cpts);
    if (m->src == 0 && cpsw_ts_decode(s, port, true, f, len, &ev1, &dom)) {
        ti_k3_cpts_push_event(&s->cpts, TI_K3_CPTS_EV_TX, port, ev1, dom, ts);
    }
    host_ev = m->src == 0 && (m->host_ts & HOST_TS_EN) &&
              (r[PN_TS_CTL / 4] & TS_TX_HOST_TS_EN);
    if (host_ev) {
        ti_k3_cpts_push_event(&s->cpts, TI_K3_CPTS_EV_HOST, port,
                              m->host_ts & 0xfffff, (m->host_ts >> 20) & 0xff,
                              ts);
        return;
    }
    if (!cpsw_est_on(s, port) || !(est & EST_CTL_TS_EN)) {
        return;
    }
    if ((s->nu[NU_CONTROL / 4] & NU_CTL_IET_EN) &&
        (r[PN_CONTROL / 4] & PN_CTL_IET_PORT_EN)) {
        express &= ~(r[PN_IET_CONTROL / 4] >> 16);
    }
    if (!(express & (1u << m->pri)) ||
        ((est & EST_CTL_TS_ONEPRI) && m->pri != ((est >> 5) & 7))) {
        return;
    }
    if (est & EST_CTL_TS_FIRST) {
        if ((s->est_started & (1u << i)) &&
            s->est_ts_cycle[i] == s->est_cs[i]) {
            return;
        }
        s->est_ts_cycle[i] = s->est_cs[i];
    }
    s->est_ts_seq[i]++;
    ti_k3_cpts_push_event(&s->cpts, TI_K3_CPTS_EV_HOST, port,
                          (m->pri << 16) | ((m->src & 0xf) << 12) |
                          s->est_ts_seq[i],
                          s->nu[NU_EST_TS_DOMAIN / 4] & 0xff, ts);
}

/*
 * A frame for MAC port @port with header priority @hdr: its switch
 * priority from the port's TX_PRI_MAP (TRM 12.2.1.2.6.2), and while EST
 * runs on the port, held until the fetch allow has its bit (TRM
 * 12.2.1.2.6.8.4), and while a transmit pause holds its priority
 * (cpsw_pause_hold()), during an EEE wake (cpsw_eee_hold()) and above
 * its priority's rate (cpsw_rate_ok()). Held frames go in arrival order
 * once allowed.
 */
/* Does @port's queue @pri hold a frame? */
static bool cpsw_held_pri(TIK3CpswState *s, unsigned port, unsigned pri)
{
    for (GList *l = s->est_held[port - 1].head; l; l = l->next) {
        if (((CpswHeldFrame *)l->data)->pri == pri) {
            return true;
        }
    }
    return false;
}

/* May a frame of @len bytes on @pri start now under the EST gate? */
static bool cpsw_est_send_ok(TIK3CpswState *s, unsigned port, unsigned pri,
                             size_t len, int64_t *next, unsigned *loc)
{
    uint32_t fill;
    uint64_t left;
    uint32_t allow = cpsw_est_walk(s, port,
                                   qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                                   next, loc, &fill, &left);

    return (allow & (1u << pri)) ||
           ((fill & (1u << pri)) && cpsw_est_fill_fits(s, port, len, left));
}

static void cpsw_port_send(TIK3CpswState *s, unsigned port,
                           const uint8_t *buf, size_t len, unsigned hdr,
                           const CpswTxMeta *meta)
{
    unsigned pri = (cpsw_pn(s, port)[PN_TX_PRI_MAP / 4] >> (4 * hdr)) & 7;
    GQueue *q = &s->est_held[port - 1];
    CpswTxMeta m = *meta;
    CpswHeldFrame *f;
    int64_t next;
    unsigned loc;

    m.pri = pri;
    next = INT64_MAX;
    if (!cpsw_held_pri(s, port, pri) &&
        (!cpsw_est_on(s, port) ||
         cpsw_est_send_ok(s, port, pri, len, &next, &loc)) &&
        !(cpsw_pause_hold(s, port, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                          &next) & (1u << pri)) &&
        !cpsw_eee_hold(s, port, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                       &next) &&
        cpsw_rate_ok(s, port, pri, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                     &next)) {
        cpsw_port_xmit(s, port, buf, len, &m);
        return;
    }
    if (g_queue_get_length(q) >= CPSW_EST_HELD_MAX) {
        /* a SOF overrun at this egress: the ingress port's top of FIFO drop */
        cpsw_stat_add(s, m.src, ST_RX_TOP_DROP, 1);
        trace_ti_k3_cpsw_drop(cpsw_name(s), port, "tx: EST queue full");
        return;
    }
    f = g_malloc(sizeof(*f) + len);
    f->pri = pri;
    f->meta = m;
    f->len = len;
    memcpy(f->data, buf, len);
    g_queue_push_tail(q, f);
    s->est_held_count++;
    cpsw_est_run(s);
}

static void cpsw_est_flush_all(TIK3CpswState *s)
{
    for (unsigned i = 0; i < TI_K3_CPSW_MAX_PORTS; i++) {
        g_queue_clear_full(&s->est_held[i], g_free);
    }
}

/*
 * A frame leaves MAC port @port from transmit FIFO priority @pri: counted
 * in the port's TX_PRI[pri] and TX_PRI_BCNT[pri] (TRM SPRUJ52E
 * 12.2.2.3.6.19.8.13: "frames transmitted on the port from transmit FIFO
 * priority 0-7", the bytes of those frames, here with the FCS as the
 * other octet counts), or, longer than TX_PRI[pri]_MAXLEN (CPSW_NU 0x100
 * + 4 pri, reset 0x7e8), dropped and counted in TX_PRI_DROP[pri] and its
 * byte count (12.2.2.3.6.19.8.14). FIFO overruns do not happen here.
 */
/*
 * TRM SPRUJ52E 12.2.1.2.6.17 (MAC Command IDLE): "any complete or partial
 * frame in the TX cell FIFO will be transmitted". A frame already in the
 * port's TX FIFO (@fifo: the line-rate FIFO, cpsw_pace_timer()) still
 * leaves while CMD_IDLE is set; one reaching the port after it does not.
 */
static bool cpsw_port_drains(TIK3CpswState *s, unsigned port)
{
    uint32_t ctl = cpsw_pn(s, port)[PN_MAC_CONTROL / 4];

    return (ctl & MAC_CTL_GMII_EN) &&
           !cpsw_emu_susp(s, cpsw_pn(s, port)[0x3a0 / 4]) &&
           cpsw_phy_link_is_up(&s->port[port - 1]);
}

static void cpsw_port_wire(TIK3CpswState *s, unsigned port,
                           const uint8_t *buf, size_t len,
                           const CpswTxMeta *m, bool fifo)
{
    size_t wire = len + ETH_FCS_LEN;

    if (!cpsw_port_up(s, port) && !(fifo && cpsw_port_drains(s, port))) {
        trace_ti_k3_cpsw_drop(cpsw_name(s), port, "tx: port down");
        return;
    }
    unsigned pri = m->pri;

    if (wire > (s->nu[0x100 / 4 + pri] & 0x3fff)) {
        cpsw_stat_add(s, port, ST_TX_PRI_DROP(pri), 1);
        cpsw_stat_add(s, port, ST_TX_PRI_DROP_BCNT(pri), wire);
        trace_ti_k3_cpsw_drop(cpsw_name(s), port, "tx: above TX_PRI_MAXLEN");
        return;
    }
    cpsw_stat_add(s, port, ST_TX_PRI(pri), 1);
    cpsw_stat_add(s, port, ST_TX_PRI_BCNT(pri), wire);
    cpsw_ts_tx(s, port, buf, len, m);
    if (cpsw_pn(s, port)[PN_MAC_CONTROL / 4] & MAC_CTL_LOOPBACK) {
        qemu_log_mask(LOG_UNIMP, "%s: MAC loopback not implemented, frame "
                      "sent out\n", cpsw_name(s));
    }
    cpsw_count_tx(s, port, buf, len + ETH_FCS_LEN);
    trace_ti_k3_cpsw_tx(cpsw_name(s), port, len);
    cpsw_eee_activity(s, port, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    cpsw_rate_spend(s, port, pri, wire, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    if (cpsw_ecc_protect(s, port)) {
        /* out with an inverted CRC byte: lost to the link partner */
        trace_ti_k3_cpsw_drop(cpsw_name(s), port, "tx: protect CRC error");
        return;
    }
    if (m->bad_crc) {
        /* the host's error CRC, out with CRC bytes inverted (as above) */
        trace_ti_k3_cpsw_drop(cpsw_name(s), port, "tx: host error CRC");
        return;
    }
    qemu_send_packet(qemu_get_queue(s->port[port - 1].nic), buf, len);
}

/*
 * Line rates (property "line-rate", off by default; a board's
 * configuration may turn it on). Each MAC port's TX and RX wire is busy, after
 * a frame, for the frame's time at the port's negotiated speed
 * (cpsw_phy_inband(): the PHY's, 1000 Mb/s without one): its bytes with
 * the FCS, 8 of preamble and SFD and the 12 of the minimum inter-packet
 * gap (IEEE 802.3 clause 4.4.2), 8000 / Mb/s ns a byte, in
 * QEMU_CLOCK_VIRTUAL. Full duplex: TX and RX are paced apart.
 * - TX: a frame for a port whose wire is busy waits in the port's TX
 *   FIFO of CPSW_PACE_FIFO frames and leaves when the wire is free;
 *   while the FIFO of a host frame's port (its dst tag, or any port for
 *   one the ALE routes) is full, the PSI-L receive answers false and the
 *   UDMAP keeps the packet and its descriptor (back pressure into the
 *   TX ring, no loss), kicked again when a frame leaves. A frame forwarded
 *   from another MAC port into a full FIFO is dropped ("x-pace-drops").
 * - RX: a frame from the net backend while the port's RX wire is busy
 *   stays in QEMU's queue (receive returns 0, can_receive false) until
 *   the wire is free; the backend holds the rest (no loss).
 * So no port carries more than its line rate in virtual time; less when
 * the guest or the host is slower (TCG).
 * HW-VERIFY(cpsw): a port's TX FIFO holds 4 full-size frames before the host's TX DMA waits; TI: TRM SPRUJ52E 12.2.1 gives PN_MAX_BLKS (TX and RX FIFO blocks) but no frame count for the stall point; check: on the board, with a TX ring of 64 frames at 1000 Mb/s, read the TX descriptors completed against frames on the wire (STATS TXGOODFRAMES) while the ring drains
 * HW-VERIFY(cpsw): a frame switched from a faster port into a full TX FIFO of a slower one is dropped, not flow-controlled; TI: silent here (the model's receive flow control triggers on a full host port only); check: 2500 Mb/s into port A to 1000 Mb/s port B, compare B's TXGOODFRAMES with A's RXGOODFRAMES and the drop counters
 */
#define CPSW_PACE_FIFO      4
#define CPSW_PACE_CATCHUP   4   /* frame times a late timer is made up */
#define CPSW_WIRE_EXTRA     (8 + 12)    /* preamble + SFD, inter-packet gap */

static void cpsw_pace_arm(TIK3CpswState *s);

/* Wire time of a frame of @len bytes with its FCS on MAC port @port. */
static int64_t cpsw_wire_ns(TIK3CpswState *s, unsigned port, size_t len)
{
    unsigned speed;
    bool full;

    cpsw_phy_inband(&s->port[port - 1], &speed, &full);
    return muldiv64(MAX(len, ETH_MIN_FRAME + ETH_FCS_LEN) + CPSW_WIRE_EXTRA,
                    8000, speed ? speed : 1000);
}

/*
 * IET preemption (TRM SPRUJ52E 12.2.2.3.6.7: "IET allows premptable
 * traffic on selected transmit priorities to be prempted by express
 * traffic"; 12.2.2.3.6.7.1 step 4: MAC_PENABLE "enables premptable
 * packets to be prempted by express traffic", no effect until
 * IET_ENABLE). Line rates only: without "line-rate" frames take no wire
 * time, so there is nothing to interrupt. A frame of a priority set in
 * MAC_PREMPT is preemptable while CPSW_CONTROL IET_ENABLE, the port's
 * IET_PORT_EN and MAC_PENABLE are set and preemption is verified
 * (MAC_VERIFIED) or forced (MAC_DISABLEVERIFY). Such a frame goes on the
 * netdev when its last fragment ends (the link partner reassembles it);
 * an express frame arriving while it is on the wire goes out at once,
 * and the preempted frame ends later by the express frame's wire time
 * and the 24 bytes a fragment adds (mCRC, the resuming mPacket's
 * preamble, SMD-C and frag count, inter-packet gap). Each preemption
 * counts one in the port's IET_TX_FRAG.
 */
#define ST_IET_TX_FRAG      (0x154 / 4)
#define CPSW_IET_FRAG_EXTRA (4 + 8 + 12)

static bool cpsw_iet_pre(TIK3CpswState *s, unsigned port, unsigned pri)
{
    uint32_t *r = cpsw_pn(s, port);
    uint32_t ctl = r[PN_IET_CONTROL / 4];

    if (!(s->nu[NU_CONTROL / 4] & NU_CTL_IET_EN) ||
        !(r[PN_CONTROL / 4] & PN_CTL_IET_PORT_EN) || !(ctl & 1) ||
        !(ctl & (1u << (16 + (pri & 7))))) {
        return false;
    }
    return (ctl & IET_CTL_DISABLEVERIFY) ||
           (cpsw_iet_status(s, port) & IET_ST_VERIFIED);
}

/*
 * An express frame of @len bytes (no FCS) on @port: preempt the
 * preemptable frame on the wire if one is and may be cut now.
 */
static bool cpsw_iet_preempt(TIK3CpswState *s, unsigned port, size_t len,
                             int64_t now)
{
    unsigned i = port - 1, speed, afs;
    CpswHeldFrame *pf = s->pace_pf[i];
    int64_t end = s->pace_tx_free[i];
    uint64_t total, left, extra;
    bool full;

    if (!pf || end <= now || now < s->pace_pf_xp[i]) {
        return false;
    }
    for (GList *l = s->pace_fifo[i].head; l; l = l->next) {
        if (!cpsw_iet_pre(s, port, ((CpswHeldFrame *)l->data)->pri)) {
            return false;           /* an express frame waits ahead */
        }
    }
    /* HW-VERIFY(cpsw): a preemptable frame is cut only once at least 64 x (1 + MAC_ADDFRAGSIZE) bytes of it have gone (preamble not counted) and at least 64 bytes with its FCS are left, and an express frame that comes while another express frame interrupts it waits for the preempted frame's end; TI: TRM 12.2.2.3.6.7 names IET P802.3br/D2.0 and sheet 70 the field (IET MAC Fragment Size) without these rules (802.3br: minimum fragment 64 x (1 + addFragSize) bytes with mCRC); check: CPSW0 port 1 at 1G, IET forced with priority 1 preemptable, send a 1500-byte priority 1 frame then 60-byte priority 0 frames at chosen offsets and read STAT_1 IET_TX_FRAG (0x0C03A354) after each */
    cpsw_phy_inband(&s->port[i], &speed, &full);
    speed = speed ? speed : 1000;
    total = MAX(pf->len + ETH_FCS_LEN, ETH_MIN_FRAME + ETH_FCS_LEN) +
            CPSW_WIRE_EXTRA;
    left = muldiv64(end - now, speed, 8000);
    if (left >= total) {
        return false;
    }
    afs = (cpsw_pn(s, port)[PN_IET_CONTROL / 4] >> 8) & 7;
    if (total - left < 8 + 64 * (1 + afs) || left < 12 + 64) {
        return false;
    }
    extra = muldiv64(CPSW_IET_FRAG_EXTRA, 8000, speed);
    s->pace_pf_xp[i] = now + extra + cpsw_wire_ns(s, port, len + ETH_FCS_LEN);
    s->pace_tx_free[i] = end + (s->pace_pf_xp[i] - now);
    cpsw_stat_add(s, port, ST_IET_TX_FRAG, 1);
    cpsw_pace_arm(s);
    return true;
}

/* A preemptable frame takes the wire; it reaches the netdev at its end. */
static void cpsw_iet_start(TIK3CpswState *s, unsigned port,
                           CpswHeldFrame *f)
{
    s->pace_pf[port - 1] = f;
    s->pace_pf_xp[port - 1] = 0;
}

static void cpsw_iet_done(TIK3CpswState *s, unsigned port)
{
    CpswHeldFrame *f = s->pace_pf[port - 1];

    s->pace_pf[port - 1] = NULL;
    cpsw_port_wire(s, port, f->data, f->len, &f->meta, true);
    g_free(f);
}

static void cpsw_port_xmit(TIK3CpswState *s, unsigned port,
                           const uint8_t *buf, size_t len,
                           const CpswTxMeta *m)
{
    bool pre;
    GQueue *q = &s->pace_fifo[port - 1];
    CpswHeldFrame *f;
    int64_t now;

    if (!s->line_rate) {
        cpsw_port_wire(s, port, buf, len, m, false);
        return;
    }
    if (!cpsw_port_up(s, port)) {
        /* idle or down: not taken into the TX FIFO (12.2.1.2.6.17) */
        cpsw_port_wire(s, port, buf, len, m, false);
        return;
    }
    now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    pre = cpsw_iet_pre(s, port, m->pri);
    if (!pre && cpsw_iet_preempt(s, port, len, now)) {
        cpsw_port_wire(s, port, buf, len, m, false);
        return;
    }
    if (g_queue_is_empty(q) && s->pace_tx_free[port - 1] <= now &&
        !s->pace_pf[port - 1]) {
        s->pace_tx_free[port - 1] = now + cpsw_wire_ns(s, port,
                                                       len + ETH_FCS_LEN);
        if (pre) {
            f = g_malloc(sizeof(*f) + len);
            f->pri = m->pri;
            f->meta = *m;
            f->len = len;
            memcpy(f->data, buf, len);
            cpsw_iet_start(s, port, f);
            cpsw_pace_arm(s);
            return;
        }
        cpsw_port_wire(s, port, buf, len, m, false);
        return;
    }
    if (g_queue_get_length(q) >= CPSW_PACE_FIFO) {
        s->pace_drops++;
        /*
         * TRM SPRUJ52E 12.2.1.2.6.18.1.17: a frame with a SOF overrun on a
         * destination port's egress counts in the ingress port's RX top
         * of FIFO drop (0x8c), once per destination port that drops it.
         */
        cpsw_stat_add(s, m->src, ST_RX_TOP_DROP, 1);
        trace_ti_k3_cpsw_drop(cpsw_name(s), port, "tx: FIFO full (line rate)");
        return;
    }
    f = g_malloc(sizeof(*f) + len);
    f->pri = m->pri;
    f->meta = *m;
    f->len = len;
    memcpy(f->data, buf, len);
    if (!pre) {
        /* express frames go before the preemptable ones (own queue) */
        GList *l = q->head;

        while (l && !cpsw_iet_pre(s, port, ((CpswHeldFrame *)l->data)->pri)) {
            l = l->next;
        }
        if (l) {
            g_queue_insert_before(q, l, f);
        } else {
            g_queue_push_tail(q, f);
        }
    } else {
        g_queue_push_tail(q, f);
    }
    s->pace_tx_queued++;
    cpsw_pace_arm(s);
}

#define P0_RX_PKTS_PRI          0x03c

/*
 * Port @port's TX FIFO is full for a host frame of header priority
 * @hdr: all CPSW_PACE_FIFO frames, or as many host frames of its TX FIFO
 * priority (cpsw_port_send()) as the nonzero PRIn nibble of
 * CPSW_P0_RX_PKTS_PRI_REG allows (TRM SPRUJ52E 12.2.1.2.6.8.7, packets
 * per priority).
 */
static bool cpsw_pace_port_full(TIK3CpswState *s, unsigned port,
                                unsigned hdr)
{
    GQueue *q = &s->pace_fifo[port - 1];
    unsigned pri = (cpsw_pn(s, port)[PN_TX_PRI_MAP / 4] >> (4 * hdr)) & 7;
    unsigned cap = (s->p0[P0_RX_PKTS_PRI / 4] >> (4 * pri)) & 0xf;
    unsigned n = 0;

    if (g_queue_get_length(q) >= CPSW_PACE_FIFO) {
        return true;
    }
    if (!cap) {
        return false;
    }
    /*
     * HW-VERIFY(cpsw-pkts-pri): the cap holds exactly whatever
     * P0_RX_GAP RX_GAP_EN; TI: without the receive gap one or two
     * packets more than the cap might enter; check: on a board, PRIn 1
     * with RX_GAP_EN clear, a burst of host frames to a slow port, and
     * count the frames that complete at once.
     */
    for (GList *l = q->head; l; l = l->next) {
        CpswHeldFrame *f = l->data;

        if (f->meta.src == 0 && f->pri == pri) {
            n++;
        }
    }
    return n >= cap;
}

/* A host frame for @dst_tag (0: the ALE routes it) must wait. */
static bool cpsw_pace_full(TIK3CpswState *s, unsigned dst_tag, unsigned hdr)
{
    if (dst_tag >= 1 && dst_tag <= s->num_ports) {
        return cpsw_pace_port_full(s, dst_tag, hdr);
    }
    for (unsigned i = 1; i <= s->num_ports; i++) {
        if (cpsw_pace_port_full(s, i, hdr)) {
            return true;
        }
    }
    return false;
}

static void cpsw_pace_arm(TIK3CpswState *s)
{
    int64_t next = INT64_MAX;

    for (unsigned i = 0; i < s->num_ports; i++) {
        if (!g_queue_is_empty(&s->pace_fifo[i]) || s->pace_pf[i]) {
            next = MIN(next, s->pace_tx_free[i]);
        }
        if (s->pace_rx_wait & (1u << i)) {
            next = MIN(next, s->pace_rx_free[i]);
        }
    }
    if (next == INT64_MAX) {
        timer_del(s->pace_timer);
    } else {
        timer_mod(s->pace_timer, next);
    }
}

static void cpsw_pace_timer(void *opaque)
{
    TIK3CpswState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t rx = 0;
    bool kick = false;

    for (unsigned i = 0; i < s->num_ports; i++) {
        GQueue *q = &s->pace_fifo[i];

        if (s->pace_pf[i] && s->pace_tx_free[i] <= now) {
            cpsw_iet_done(s, i + 1);
            kick = true;
        }
        while (!g_queue_is_empty(q) && s->pace_tx_free[i] <= now) {
            CpswHeldFrame *f = g_queue_pop_head(q);
            int64_t w = cpsw_wire_ns(s, i + 1, f->len + ETH_FCS_LEN);

            /*
             * A waiting frame starts when the wire became free, not when
             * the timer ran (it may run late under load): late by up to
             * CPSW_PACE_CATCHUP frame times is made up, so the rate
             * stays the line rate over any longer stretch.
             */
            s->pace_tx_free[i] = MAX(s->pace_tx_free[i],
                                     now - CPSW_PACE_CATCHUP * w) + w;
            kick = true;
            if (cpsw_iet_pre(s, i + 1, f->pri)) {
                cpsw_iet_start(s, i + 1, f);
                if (s->pace_tx_free[i] > now) {
                    break;
                }
                cpsw_iet_done(s, i + 1);
                continue;
            }
            cpsw_port_wire(s, i + 1, f->data, f->len, &f->meta, true);
            g_free(f);
        }
        if ((s->pace_rx_wait & (1u << i)) && s->pace_rx_free[i] <= now) {
            s->pace_rx_wait &= ~(1u << i);
            rx |= 1u << i;
        }
    }
    for (unsigned t = 0; kick && s->udmap && t < TI_K3_CPSW_TX_THREADS; t++) {
        ti_k3_udmap_psil_kick(s->udmap, s->psil_tx_base + t);
    }
    for (unsigned i = 0; i < s->num_ports; i++) {
        if (rx & (1u << i)) {
            s->pace_rx_late |= 1u << i;
            qemu_flush_queued_packets(qemu_get_queue(s->port[i].nic));
            s->pace_rx_late &= ~(1u << i);
        }
    }
    cpsw_pace_arm(s);
}

static void cpsw_pace_reset(TIK3CpswState *s)
{
    if (s->pace_timer) {
        timer_del(s->pace_timer);
    }
    for (unsigned i = 0; i < TI_K3_CPSW_MAX_PORTS; i++) {
        g_queue_clear_full(&s->pace_fifo[i], g_free);
        g_free(s->pace_pf[i]);
        s->pace_pf[i] = NULL;
    }
    memset(s->pace_pf_xp, 0, sizeof(s->pace_pf_xp));
    memset(s->pace_tx_free, 0, sizeof(s->pace_tx_free));
    memset(s->pace_rx_free, 0, sizeof(s->pace_rx_free));
    s->pace_rx_wait = 0;
    s->pace_rx_late = 0;
}

/*
 * Send a frame to the external ports in r->mask, each with the egress
 * VLAN edit the ALE decided (ti_k3_cpsw_ale_egress()), padded to 60.
 * @hdr is what each egress port maps through its TX_PRI_MAP to the
 * switch priority (cpsw_port_send()); @tag_pri the header packet
 * priority. In VLAN-aware mode a tag the frame leaves with (inserted,
 * replaced or kept) carries @tag_pri in its PCP (TRM SPRUJ52E
 * 12.2.2.3.6.2.1 process (2); 12.2.2.3.6.4.1.1-.3: "the header packet
 * priority" in the inserted tag, the priority "replaced with the header
 * packet priority" in tagged and priority-tagged frames).
 */
/*
 * An InterVLAN egress operation on the frame leaving @port (TRM SPRUJ52E
 * 12.2.2.3.6.1.7.1, 12.2.2.3.8.5; sheets 70/71 PN_INTERVLAN_OPX_A-D):
 * opcode @op of the matching classifier's EGRESSOP selects the port's
 * location; its D word says what is done: REPLACE_DA_SA (13) puts the
 * location's DA and SA in, REPLACE_VID (12) its VID (11:0) into the tag,
 * or adds a tag with it, DEST_FORCE_UNTAGGED_EGRESS (14) removes the tag,
 * DECREMENT_TTL (15) decrements the IPv4 time to live (the header
 * checksum adjusted) or the IPv6 hop limit. @out has 4 bytes of room.
 * HW-VERIFY(cpsw): egress opcode n (1 .. number of locations) uses InterVLAN location n - 1 of the egress port; TI: sheet 71 EGRESS_OP "1-n: Defines which egress Operation will be performed", silent on the numbering; check: CPSW0 port 2 (0x0C0233AC): POINTER 0, A-D = route X; POINTER 1, A-D = route Y; classifier with EGRESSOP 0x01000004, send a matching frame into port 1 and see which route's DA leaves port 2
 */
static size_t cpsw_intervlan(TIK3CpswState *s, unsigned port, unsigned op,
                             uint8_t *out, size_t n)
{
    unsigned locs = cpsw_is_9g(s) && port > 2 ? 16 : TI_K3_CPSW_IVLAN_LOCS;
    const uint32_t *l;
    bool tagged;
    size_t l3;

    if (!op || op == 0xff || op > locs || n < 14) {
        return n;
    }
    l = &s->intervlan[port - 1][4 * (op - 1)];
    if (l[3] & (1u << 13)) {
        stl_le_p(out, l[0]);
        stl_le_p(out + 4, l[1]);
        stl_le_p(out + 8, l[2]);
    }
    tagged = n >= 18 && lduw_be_p(out + 12) == ETH_P_VLAN;
    if (l[3] & (1u << 14)) {
        if (tagged) {
            memmove(out + 12, out + 16, n - 16);
            n -= 4;
            tagged = false;
        }
    } else if (l[3] & (1u << 12)) {
        if (!tagged) {
            memmove(out + 16, out + 12, n - 12);
            stw_be_p(out + 12, ETH_P_VLAN);
            stw_be_p(out + 14, 0);
            n += 4;
            tagged = true;
        }
        stw_be_p(out + 14, (lduw_be_p(out + 14) & 0xf000) | (l[3] & 0xfff));
    }
    l3 = tagged ? 18 : 14;
    if ((l[3] & (1u << 15)) && n >= l3 + 20) {
        uint16_t t = lduw_be_p(out + l3 - 2);

        if (t == 0x0800 && out[l3 + 8]) {
            uint32_t c = lduw_be_p(out + l3 + 10) + 0x100;

            out[l3 + 8]--;
            stw_be_p(out + l3 + 10, c + (c >> 16));
        } else if (t == 0x86dd && out[l3 + 7]) {
            out[l3 + 7]--;
        }
    }
    return n;
}

static void cpsw_send_ports(TIK3CpswState *s, const TIK3CpswAleRoute *r,
                            const uint8_t *buf, size_t len, unsigned hdr,
                            unsigned tag_pri, const CpswTxMeta *m)
{
    g_autofree uint8_t *out = NULL;
    TIK3CpswAleRoute rt;

    if (!(r->mask & ~1u)) {
        return;
    }
    rt = *r;
    rt.tci = (rt.tci & 0x1fff) | (tag_pri & 7) << 13;
    out = g_malloc(MAX(len + 8, ETH_MIN_FRAME));
    cpsw_pfc_dst_rule(s, m->src, r->mask);
    for (unsigned p = 1; p <= s->num_ports; p++) {
        size_t n;

        if (!(r->mask & (1u << p))) {
            continue;
        }
        n = ti_k3_cpsw_ale_egress(&rt, p, buf, len, out);
        n = cpsw_intervlan(s, p, rt.egress_op >> 24, out, n);
        if (rt.vlan_aware && !(rt.untag & (1u << p)) && n >= 18 &&
            out[12] == 0x81 && out[13] == 0x00) {
            out[14] = (out[14] & 0x1f) | (tag_pri & 7) << 5;
        }
        if (n < ETH_MIN_FRAME) {
            /*
             * the input's own zero pad (a short frame from the netdev is
             * padded to 60 on the wire), then its CRC bytes as pad
             * (TRM SPRUJ52E 12.2.2.3.6.4.1.2-.3), then zeros
             */
            size_t z = MIN(ETH_MIN_FRAME - n, MAX(len, ETH_MIN_FRAME) - len);
            size_t c = MIN(ETH_MIN_FRAME - n - z, ETH_FCS_LEN);

            memset(out + n, 0, z);
            memcpy(out + n + z, m->in_crc, c);
            memset(out + n + z + c, 0, ETH_MIN_FRAME - n - z - c);
            n = ETH_MIN_FRAME;
        }
        cpsw_port_send(s, p, out, n, hdr, m);
    }
    cpsw_pfc_update(s);
}

/*
 * Host ingress with a CRC (TRM SPRUJ52E 12.2.1.2.8.2, 12.2.1.2.6.4.4,
 * 12.2.1.2.6.10.1): RX INFO word 0 PASS_CRC (bit 23) and CRC_TYPE (bit
 * 22) are the host descriptor's word 1 protocol-specific flags (bits
 * 27:24, TRM Figure 12-92's "Protocol Specific Flags: bits[27-24]").
 */
#define P0_PSF_PASS_CRC         (1u << 3)
#define P0_PSF_CRC_TYPE         (1u << 2)
#define NU_CTL_P0_RX_PAD        (1u << 14)
/* the shortest frame an Ethernet port receives, its FCS included */
#define CPSW_RX_MIN_WIRE        33
#define NU_CTL_P0_RX_PASS_CRC_ERR (1u << 15)
#define ST_RX_BOTTOM_DROP       (0x84 / 4)

/* HW-VERIFY(cpsw): INFO0 PASS_CRC and CRC_TYPE (bits 23, 22) are host packet descriptor word 1 bits 27 and 26 (the top of the protocol-specific flags 27:24); a host packet with PASS_CRC of under 64 bytes (CRC included) is dropped and, from 17 bytes, counted in port 0's RX bottom of FIFO drop; a passed CRC is checked as an Ethernet CRC whatever CRC_TYPE, and one in error (no port 0 statistic counts it) is dropped unless CPSW_CONTROL_REG P0_RX_PASS_CRC_ERR (bit 15) is set, when it is switched and goes out with CRC bytes inverted (here: counted as sent on the egress port, not put on its netdev); TI: 12.2.1.2.8.2 gives the padding/drop and P0_RX_PASS_CRC_ERR rules and maps INFO0 22-23 to "Protocol Specific Flags: bits[27-24]" without the bit order, 12.2.1.2.6.4.4 says the host port is "Ethernet CRC only" and CPPI ingress packets are "not checked for CRC correctness on CPPI ingress" but on Ethernet egress, 12.2.1.2.6.18.1.15 counts 17-63-byte port 0 drops in RX bottom of FIFO drop; check: on the EVM, CPSW1 (0x0C200000) with P0 statistics on, send a 64-byte host packet with descriptor word 1 bit 27 set and a good FCS as its last 4 bytes: a 64-byte frame on the wire (60 data bytes and that FCS); the same with a bad FCS: nothing on the wire, then with CPSW_CONTROL (0x0C220004) bit 15 set the frame on the wire with a bad FCS; a 40-byte one with bit 27: nothing sent, 0x0C23A084 counts 1 */
static bool cpsw_host_crc(TIK3CpswState *s, const TIK3PsilPacket *pkt,
                          size_t *len, CpswTxMeta *m)
{
    size_t n = *len;

    if (!(pkt->ps_flags & P0_PSF_PASS_CRC)) {
        /* HW-VERIFY(cpsw): a host packet without PASS_CRC that is shorter than 60 bytes and arrives while CPSW_CONTROL_REG P0_RX_PAD (bit 14, reset 0) is clear is dropped, and counted in port 0's RX bottom of FIFO drop from 17 bytes (its length without a CRC); with P0_RX_PAD set it is padded with zeros to 60 bytes (64 with the CRC the port adds); TI: 12.2.1.2.8.2 / 12.2.2.3.8.2 "Packets shorter than 60-Bytes are padded to 64-Bytes (after adding pad and CRC) if P0_RX_PAD bit ... is set and if PASS_CRC is clear, otherwise they are dropped", 12.2.1.2.6.18.1.15 counts port 0 drops of "17 to 63 bytes" without saying whether a CRC-less packet's length is taken with the 4 CRC bytes; check: on the EVM, CPSW1 (0x0C200000) with P0 statistics on and CPSW_CONTROL (0x0C220004) bit 14 clear, send a 42-byte ARP request from the host directed to port 1: nothing on the wire and 0x0C23A084 counts 1; then a 14-byte and a 13-byte packet (with the CRC, 18 and 17: both counted if the CRC is included); with bit 14 set the ARP goes out as a 64-byte frame */
        if (n < ETH_MIN_FRAME &&
            !(s->nu[NU_CONTROL / 4] & NU_CTL_P0_RX_PAD)) {
            if (n >= 17) {
                cpsw_stat_add(s, 0, ST_RX_BOTTOM_DROP, 1);
            }
            trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "tx: short without P0_RX_PAD");
            return false;
        }
        return true;
    }
    if (n < ETH_MIN_FRAME + ETH_FCS_LEN) {
        if (n >= 17) {
            cpsw_stat_add(s, 0, ST_RX_BOTTOM_DROP, 1);
        }
        trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "tx: short with PASS_CRC");
        return false;
    }
    n -= ETH_FCS_LEN;
    *len = n;
    memcpy(m->in_crc, pkt->data + n, ETH_FCS_LEN);
    if (ldl_le_p(pkt->data + n) == (uint32_t)crc32(0, pkt->data, n)) {
        return true;
    }
    if (!(s->nu[NU_CONTROL / 4] & NU_CTL_P0_RX_PASS_CRC_ERR)) {
        trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "tx: passed CRC in error");
        return false;
    }
    m->bad_crc = true;
    return true;
}

#define MAC_CTL_CRC_TYPE        (1u << 12)

/* HW-VERIFY(cpsw): the CRC a frame carries to the host (CPSW_CONTROL_REG P0_TX_CRC_REMOVE clear) is the type CRC_TYPE (bit 12) of the CPSW_PN_MAC_CONTROL_REG of the port the frame came in on selects: 0 the Ethernet CRC, 1 the Castagnoli CRC (CRC-32C, initial value FFFFFFFFh, inverted, least significant byte first as the Ethernet FCS); TI: 12.2.1.2.6.4 "determined by the CRC_TYPE bit in the CPSW_PN_MAC_CONTROL_REG register" without saying which port's, and names neither the Castagnoli CRC's preset, inversion nor byte order; check: on the EVM, CPSW1 (0x0C200000) with P0_TX_CRC_REMOVE (bit 13 of 0x0C220004) clear and port 1 MAC_CONTROL (0x0C222330) bit 12 set, receive a frame from a link partner and compare the last 4 bytes the host gets with CRC-32C of the rest */
static uint32_t cpsw_host_fcs(TIK3CpswState *s, unsigned port,
                              const uint8_t *b, size_t len)
{
    if (cpsw_pn(s, port)[PN_MAC_CONTROL / 4] & MAC_CTL_CRC_TYPE) {
        return crc32c(0xffffffff, b, len);     /* inverts its result itself */
    }
    return crc32(0, b, len);
}

/*
 * The CRC a frame from Ethernet port @port came in with: the port's
 * CRC_TYPE over the frame as on the wire (zero-padded to 60).
 * HW-VERIFY(cpsw): a VLAN-aware egress that removes the tag of a 64-67-byte input (CRC included) pads it to 64 with the input's CRC bytes for every input: frames from an Ethernet port (whose CRC passes through the switch) and host packets, with PASS_CRC (the passed bytes, good or passed in error) and without (the CRC generated on CPPI ingress), so no 60-63-byte frame leaves; TI: 12.2.2.3.6.4.1.2/.3 pad "if the PASS_CRC input bit is asserted" with "the input CRC bytes ... as the pad data" and say no pad is done otherwise (60-63-byte frames out), but 12.2.2.3.6.4.4 generates the CRC on CPPI ingress for a host packet without PASSED_CRC and 12.2.2.3.6.4.2/.3 check every Ethernet ingress CRC and every egress packet CRC, which leaves no input without its CRC; check: CPSW0 port 1 (0x0C022000) VLAN-aware with VLAN 100 untagged on port 2 (ALE VLAN entry FORCE_UNTAGGED_EGRESS bit 2), send a 64-byte frame tagged VID 100 into port 1 and capture port 2: 64 bytes whose bytes 56-59 are the input's FCS (no pad, 60 bytes, would be TI's no-PASS_CRC case); the same from the host without descriptor word 1 bit 27
 */
static void cpsw_in_crc(TIK3CpswState *s, unsigned port, const uint8_t *data,
                        size_t size, CpswTxMeta *m)
{
    uint8_t pad[ETH_MIN_FRAME] = { 0 };

    if (size < ETH_MIN_FRAME) {
        memcpy(pad, data, size);
        data = pad;
        size = ETH_MIN_FRAME;
    }
    stl_le_p(m->in_crc, cpsw_host_fcs(s, port, data, size));
}

/* PSI-L: a packet from a TX channel (UDMAP to us). */
static bool cpsw_psil_receive(void *opaque, uint32_t thread,
                              const TIK3PsilPacket *pkt)
{
    TIK3CpswState *s = opaque;
    size_t len = pkt->len;
    g_autofree uint8_t *buf = NULL;
    TIK3CpswAleRoute r = { 0 };
    CpswTxMeta m = { .src = 0 };

    if (pkt->teardown) {
        /* the TX channel's stream ends: nothing is held for it */
        trace_ti_k3_cpsw_psil(cpsw_name(s), "tx teardown", thread);
        return true;
    }
    if (len < 14) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: TX packet of %zu bytes on thread "
                      "0x%04x dropped\n", cpsw_name(s), len, thread);
        return true;
    }
    if (!cpsw_host_up(s)) {
        trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "tx: P0 disabled");
        return true;
    }
    if (cpsw_soft_idle(s)) {
        /* held by the UDMAP until SOFT_IDLE is cleared (cpsw_bh()) */
        return false;
    }
    if (s->line_rate &&
        cpsw_pace_full(s, pkt->dst_tag,
                       cpsw_hdr_pri(s, 0, pkt->data, len))) {
        /* held by the UDMAP until a frame leaves (cpsw_pace_timer()) */
        s->pace_tx_stalls++;
        return false;
    }
    {
        /* the thread's rate (cpsw_rate_ok()): held in the UDMAP */
        int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), next = INT64_MAX;

        if (!cpsw_rate_ok(s, 0, thread - s->psil_tx_base, now, &next)) {
            timer_mod_anticipate(s->rate_timer, next);
            return false;
        }
        /* bulk threads wait for TX_HOST_BLKS_REM free blocks */
        if (!cpsw_host_blks_ok(s, thread - s->psil_tx_base)) {
            return false;               /* kicked when frames leave */
        }
        /* RX_PKTS_PRI: the thread priority's cap per transmit FIFO */
        m.host_pri = cpsw_host_thread_pri(s, pkt->data, len,
                                          thread - s->psil_tx_base);
        if (!cpsw_host_pkts_ok(s, m.host_pri)) {
            return false;               /* kicked when frames leave */
        }
    }
    if (!cpsw_host_crc(s, pkt, &len, &m)) {
        return true;
    }
    buf = g_malloc0(MAX(len, ETH_MIN_FRAME));
    memcpy(buf, pkt->data, len);
    /*
     * Receive checksum offload works only with RX_CHECKSUM_EN set in
     * CPSW_P0_CONTROL_REG (TRM SPRUJ52E 12.2.2.3.8.4; P0_CONTROL bit 0,
     * sheets 69/70)
     */
    if (pkt->psdata_words > 2 && (s->p0[PN_CONTROL / 4] & 1)) {
        cpsw_tx_csum(s, buf, len, pkt->psdata[2]);
    }
    if (pkt->psdata_words > 1) {
        m.host_ts = pkt->psdata[1];
    }
    len = MAX(len, ETH_MIN_FRAME);
    if (!(pkt->ps_flags & P0_PSF_PASS_CRC)) {
        /* generated on CPPI ingress (TRM SPRUJ52E 12.2.2.3.6.4.4) */
        stl_le_p(m.in_crc, crc32(0, buf, len));
    }
    if (len + ETH_FCS_LEN > cpsw_rx_maxlen(s, 0)) {
        if (!s->tx_oversize_logged) {
            s->tx_oversize_logged = true;
            qemu_log_mask(LOG_GUEST_ERROR, "%s: TX frame of %zu bytes above "
                          "P0 RX_MAXLEN %u, dropped (logged once)\n",
                          cpsw_name(s), len + ETH_FCS_LEN,
                          cpsw_rx_maxlen(s, 0));
        }
        cpsw_stat_add(s, 0, ST_RXOVERSIZED, 1);
        trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "tx: above P0 RX_MAXLEN");
        return true;
    }
    cpsw_count_rx(s, 0, buf, len + ETH_FCS_LEN);
    cpsw_eee_activity(s, 0, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    cpsw_rate_spend(s, 0, thread - s->psil_tx_base, len + ETH_FCS_LEN,
                    qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));

    if (pkt->dst_tag >= 1 && pkt->dst_tag <= s->num_ports) {
        /*
         * Directed: the port is the dst tag's, but in VLAN-aware mode the
         * lookup still decides untagged egress (TRM SPRUJ52E
         * 12.2.1.2.8.2, PDF p.1309, and Figure 12-92's TO_PORT).
         */
        if (s->ale.control & TI_K3_ALE_CTL_VLAN_AWARE) {
            cpsw_ale_lookup(s, 0, buf, len,
                                  s->p0[PN_PORT_VLAN / 4], false, &r);
        }
        r.mask = 1u << pkt->dst_tag;
    } else {
        if (pkt->dst_tag) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: TX dst tag %u is no port, "
                          "routed by the ALE\n", cpsw_name(s), pkt->dst_tag);
        }
        cpsw_ale_lookup(s, 0, buf, len, s->p0[PN_PORT_VLAN / 4], false,
                        &r);
        if (!r.mask) {
            cpsw_stat_add(s, 0, ST_ALE_DROP, 1);
            cpsw_stat_add(s, 0, ST_PORTMASK_DROP, 1);
            trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "tx: ALE");
        }
    }
    /*
     * host ingress (TRM 12.2.2.3.6.3): the switch priority from the CPPI
     * thread (or the remapped packet priority), the tag priority from
     * the header packet priority (P0 RX_PRI_MAP)
     */
    cpsw_send_ports(s, &r, buf, len,
                    cpsw_host_thread_pri(s, buf, len,
                                         thread - s->psil_tx_base),
                    cpsw_hdr_pri(s, 0, buf, len), &m);
    return true;
}

/* The RX thread's answer to a teardown request: the teardown packet. */
static void cpsw_rx_teardown_send(TIK3CpswState *s)
{
    TIK3PsilPacket td = { .teardown = true,
                          .flow_id = TI_K3_PSIL_FLOW_NONE };

    s->rx_teardown = false;
    trace_ti_k3_cpsw_psil(cpsw_name(s), "rx teardown sent",
                          s->psil_rx_thread);
    if (s->udmap) {
        s->rx_sending = true;
        ti_k3_udmap_psil_send(s->udmap, s->psil_rx_thread, &td);
        s->rx_sending = false;
    }
}

static void cpsw_psil_teardown(void *opaque, uint32_t thread)
{
    TIK3CpswState *s = opaque;

    trace_ti_k3_cpsw_psil(cpsw_name(s), "rx teardown request", thread);
    if (s->rx_sending) {
        /* re-entered from our own send: answer once it has returned */
        s->rx_teardown = true;
        qemu_bh_schedule(s->bh);
        return;
    }
    cpsw_rx_teardown_send(s);
}

static void cpsw_psil_space(void *opaque, uint32_t thread)
{
    TIK3CpswState *s = opaque;

    s->rx_space = true;
    qemu_bh_schedule(s->bh);
}

static const TIK3PsilEndpointOps cpsw_psil_ops = {
    .receive = cpsw_psil_receive,
    .teardown = cpsw_psil_teardown,
    .space = cpsw_psil_space,
};

static void cpsw_bh(void *opaque)
{
    TIK3CpswState *s = opaque;
    bool flush = false;

    if (s->soft_idle_release) {
        s->soft_idle_release = false;
        flush = true;
        for (unsigned t = 0; s->udmap && t < TI_K3_CPSW_TX_THREADS; t++) {
            ti_k3_udmap_psil_kick(s->udmap, s->psil_tx_base + t);
        }
    }

    if (s->rx_teardown) {
        s->rx_tdown_deferred++;
        cpsw_rx_teardown_send(s);
    }
    if (s->rx_space) {
        s->rx_space = false;
        s->rx_blocked = false;
        flush = true;
    }
    /* the main loop has run: a new forwarding budget */
    s->fwd_count = 0;
    if (s->fwd_held) {
        s->fwd_held = false;
        flush = true;
    }
    if (flush) {
        for (unsigned i = 0; i < s->num_ports; i++) {
            qemu_flush_queued_packets(qemu_get_queue(s->port[i].nic));
        }
    }
}

/* The ALE's automatic ageing: one pass per AGING_TIMER period. */
static void cpsw_age_arm(TIK3CpswState *s)
{
    uint64_t ns = ti_k3_cpsw_ale_aging_period_ns(&s->ale, s->ale_clock_hz);

    if (ns) {
        timer_mod(s->age_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + ns);
    } else {
        timer_del(s->age_timer);
    }
}

static void cpsw_age_timer(void *opaque)
{
    TIK3CpswState *s = opaque;

    if (s->ale.control & TI_K3_ALE_CTL_ENABLE) {
        ti_k3_cpsw_ale_age(&s->ale);
    }
    cpsw_age_arm(s);
}

static bool cpsw_can_receive(NetClientState *nc)
{
    TIK3CpswPort *p = qemu_get_nic_opaque(nc);

    if (p->cpsw->rom_rx) {
        return true;                /* the boot ROM stand-in takes all */
    }
    return !p->cpsw->rx_blocked && !p->cpsw->fwd_held &&
           !cpsw_soft_idle(p->cpsw) &&
           !(p->cpsw->pace_rx_wait & (1u << (p->num - 1)));
}

/*
 * Port-to-port frames one BH period may forward. Each frame forwarded to
 * a port on a QEMU hub is delivered back into the hub's other ports at
 * once; with two ports of ours on one hub (a loop, no STP) the frame
 * comes back to us inside the same qemu_net_queue_flush(), which then
 * never ends and the main loop never runs again. Past the budget a frame
 * is held in QEMU's queue (receive returns 0, can_receive false, so each
 * port's order is kept) until the BH, which runs after the main loop's
 * next pass, starts a new budget and flushes the queues. 64 is a choice:
 * far above a burst of ordinary switched traffic between two BHs.
 */
#define CPSW_FWD_BUDGET     64

/* Count r's external destinations against the budget. */
static void cpsw_fwd_account(TIK3CpswState *s, const TIK3CpswAleRoute *r)
{
    uint32_t n = ctpop32(r->mask & ~1u);

    if (!n) {
        return;
    }
    if (!s->fwd_count) {
        qemu_bh_schedule(s->bh);
    }
    s->fwd_count += n;
}

/*
 * The SRC_ID of a packet to the host (TRM SPRUJ52E Figure 12-116, INFO word
 * 3 23:16, the PSI-L source tag): the PORTn byte of P0_SRC_ID_A (ports
 * 1-4) or P0_SRC_ID_B (5-8) for receive port n (sheets 69/70, reset
 * 0x04030201 / 0x08070605: n, which TI's Linux reads as the port).
 */
static uint16_t cpsw_src_id(TIK3CpswState *s, unsigned port)
{
    return (s->p0[(0x300 + 4 * ((port - 1) / 4)) / 4] >>
            (8 * ((port - 1) % 4))) & 0xff;
}

/*
 * The flow (thread) of a packet to the host, before P0 FLOW_ID_OFFSET is
 * added (TRM SPRUJ52E 12.2.2.3.6.1.13.2, 12.2.2.3.8.1, Figure 12-113
 * FLOW_ID; sheets 69/70 ALE THREADMAPDEF, POLICECONTROL):
 * - a classifier match with a thread enable: its thread (r->thread);
 * - else with THREADMAPDEF DEFTHREAD_EN: DEFTHREADVAL, with POLICECONTROL
 *   PRIORITY_THREAD_EN (21) the switch priority OR'd into it, unless
 *   MAC_ONLY_DEF_DIS (20) is set and the port is MAC-only (PORTCTL
 *   MACONLY): "the default thread will be {port,priority}";
 * - else the switch default {from_port - 1, switch priority}: "the port
 *   number minus 1, concatenated with the 3-bit Port 0 transmit FIFO
 *   hardware switch priority" (port 4, priority 5: flow 29), as
 *   THREADMAPDEF ("its own thread ID based on port and priority") and
 *   12.2.2.3.6.1.13.2 ("the {port,priority} value") say too. TI's
 *   12.2.2.3.6.1.13.3.1 says once "the remapped received packet priority
 *   (0 to 7)"; the worked example and the three other passages are
 *   followed (my reading). TI's Linux always enables the default thread
 *   (am65-cpsw-nuss.c), so it sees DEFTHREADVAL.
 * The switch priority is the header priority @hdr through P0 TX_PRI_MAP.
 */
#define ALE_POL_PRIORITY_THREAD_EN  (1u << 21)
#define ALE_POL_MAC_ONLY_DEF_DIS    (1u << 20)

/* HW-VERIFY(cpsw): with no classifier thread and THREADMAPDEF DEFTHREAD_EN clear the flow to the host is (receive port - 1) * 8 + priority (+ FLOW_ID_OFFSET); TI: 12.2.2.3.6.1.13.2, sheet 71 THREADMAPDEF and Figure 12-113's example (port 4 priority 5 -> 29) say {port, priority}, 12.2.2.3.6.1.13.3.1 says "the remapped received packet priority (0 to 7)"; check: THREADMAPDEF 0x0C03E134 = 0, P0 FLOW_ID_OFFSET 0x0C021008 = base, send a priority-0 frame into port 2 and read the flow id of the descriptor the UDMA rx channel returns (base + 8 or base + 0) */
static uint32_t cpsw_host_flow(TIK3CpswState *s, unsigned port,
                               const TIK3CpswAleRoute *r, unsigned hdr)
{
    unsigned pri = (s->p0[PN_TX_PRI_MAP / 4] >> (4 * hdr)) & 7;
    bool maconly = port < TI_K3_ALE_MAX_PORTS &&
                   (s->ale.portctl[port] & TI_K3_ALE_PORT_MACONLY);

    if (r->thread >= 0) {
        return r->thread;
    }
    if ((s->ale.thread_def & TI_K3_ALE_THREAD_DEF_EN) &&
        !((s->ale.pol_ctl & ALE_POL_MAC_ONLY_DEF_DIS) && maconly)) {
        uint32_t t = s->ale.thread_def & TI_K3_ALE_THREAD_DEF_VAL;

        return s->ale.pol_ctl & ALE_POL_PRIORITY_THREAD_EN ? t | pri : t;
    }
    return ((port - 1) << 3) | pri;
}

/*
 * ---- IEEE 802.3x receive flow control (TRM SPRUJ52E 12.2.1.2.6.13.1,
 * .13.1.2; sheet 69 PN MAC_CONTROL RX_FLOW_EN, MAC_RX_PAUSETIMER, STAT
 * TXPAUSEFRAMES 12.2.1.2.6.18.8.4) ----
 *
 * "An Ethernet destination port triggers another Ethernet receive flow
 * control when the destination port is full": a frame from port n that
 * waits because the host port has no free descriptor (the model's only
 * full destination; the frame waits only when its flow's RFLOW_RFA
 * RX_ERROR_HANDLING is 1, with 0 the UDMAP drops it, sheet 210) triggers
 * port n's flow control while its MAC_CONTROL RX_FLOW_EN and FULLDUPLEX
 * are set. The port then sends a pause frame
 * (01-80-C2-00-00-01, its SA_H/SA_L address, 8808h, opcode 1, time FFFFh,
 * 64 bytes), counts "the receive pause frame time (decrements FF00h down
 * to 0)" in MAC_RX_PAUSETIMER, quanta of 512 bit times, sends another at
 * 0, and when the frame has gone (the trigger removed) or RX_FLOW_EN is
 * cleared sends one with time 0. The pause frames count in TXPAUSEFRAMES
 * and, as 64-byte multicast frames, in the transmit statistics.
 * PFC (802.1Qbb, TRM 12.2.2.3.6.13.2; since 2026-12-01): while the port's
 * PRI_CTL RX_FLOW_PRI (23:16) is not 0 the trigger is per priority: a
 * waiting frame of a priority RX_FLOW_PRI enables sends a PFC frame
 * (opcode 0101h, its vector bit, FFFFh for it), MAC_RXN_PAUSETIMER_j
 * counts FF00h down and a new frame goes for the priorities whose count
 * ran out; the trigger removed, RX_FLOW_EN cleared or the priority's
 * RX_FLOW_PRI bit cleared: one frame with their vector bits and time 0.
 * Not modelled: the FIFO trigger (RX_FLOW_THRESH and the PFC trigger
 * rules of 12.2.2.3.6.14: the model has no FIFO words), the collision
 * based flow control of half duplex.
 */
/* HW-VERIFY(cpsw): a frame from an Ethernet port with MAC_CONTROL RX_FLOW_EN and FULLDUPLEX that cannot go to the host port for want of a free descriptor makes the port send an 802.3x pause frame (time FFFFh, from SA_H/SA_L) at once, MAC_RX_PAUSETIMER then counts down from FF00h in 512-bit-time quanta and a new pause goes at 0, and a zero-time pause goes once the frame has been taken; TI: TRM 12.2.1.2.6.13.1 says a full destination port triggers the receiving port's flow control and gives the frames and the FF00h count (12.2.1.2.6.13.1.2), not whether the CPPI port counts as a destination that can be full nor what MAC_RX_PAUSETIMER reads; check: on the EVM, MCU_CPSW0 linked to a PC capturing with tcpdump: Linux's ethtool -A eth0 rx on, stop taking packets (ip link set eth0 down after starting a ping flood from the PC, or a driver with NAPI disabled), and look for 01:80:c2:00:00:01 frames from the EVM with pause time 0xffff and later 0, while devmem2 0x46022340 w falls */
#define MAC_CTL_RX_FLOW_EN      (1u << 3)
#define PN_MAC_RX_PAUSETIMER    0x340
#define ST_TXPAUSEFRAMES        (0x40 / 4)
#define PN_MAC_RXN_PAUSETIMER   0x350   /* 8 words, priority j */
#define CPSW_RX_PAUSE_COUNT     0xff00

/* HW-VERIFY(cpsw): with CPSW_PN_PRI_CTL_REG RX_FLOW_PRI (23:16) not 0 a port's receive flow control sends PFC frames (opcode 0101h) instead of 802.3x ones, triggered per receive priority (the model takes the frame's header priority, Pn RX_PRI_MAP of its packet priority) for the priorities RX_FLOW_PRI enables, each with its own FF00h count in MAC_RXN_PAUSETIMER_REG_j; a waiting frame of a priority RX_FLOW_PRI does not enable triggers nothing; PFC frames do not count in TXPAUSEFRAMES (TI: "IEEE 802.3X pause frames") but count as 64-byte multicast transmit frames; TI: TRM 12.2.2.3.6.13.2 gives the PFC frame, the FF00h count, the cancel and RX_FLOW_PRI as the enable, not which priority of a received frame is meant nor how 802.3x and PFC are chosen; check: on the EVM, CPSW9G port 1 linked to a PC with tcpdump: devmem2 0x0C02201C w 0x00019000 (RX_FLOW_PRI bit 0), MAC_CONTROL |= RX_FLOW_EN, stop the host taking packets (ip link set down with a ping flood running from the PC) and look for 01:80:c2:00:00:01 frames with opcode 0x0101, vector 0x0001 and time 0xffff for priority 0, then 0 when the host takes them again */

/*
 * The priorities the PFC trigger rules hold on @port that its PFC sends
 * for: RX_FLOW_EN with FULLDUPLEX and their PRI_CTL RX_FLOW_PRI bits
 */
static uint8_t cpsw_pfc_want(TIK3CpswState *s, unsigned port)
{
    const uint32_t *r = cpsw_pn(s, port);

    if ((r[PN_MAC_CONTROL / 4] & (MAC_CTL_RX_FLOW_EN | MAC_CTL_FULLDUPLEX)) !=
        (MAC_CTL_RX_FLOW_EN | MAC_CTL_FULLDUPLEX)) {
        return 0;
    }
    return s->pfc_rule[port - 1] & (uint8_t)(r[PN_PRI_CTL_REG / 4] >> 16);
}

/* Port @port's MAC control frame header (TRM 12.2.2.3.6.13.1.2/.13.2) */
static void cpsw_rx_fc_hdr(TIK3CpswState *s, unsigned port, uint8_t *f,
                           uint16_t opcode)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };
    const uint32_t *r = cpsw_pn(s, port);
    uint32_t sah = r[PN_SA_H / 4], sal = r[PN_SA_L / 4];

    memset(f, 0, ETH_MIN_FRAME);
    memcpy(f, da, 6);
    f[6] = sah;
    f[7] = sah >> 8;
    f[8] = sah >> 16;
    f[9] = sah >> 24;
    f[10] = sal;
    f[11] = sal >> 8;
    stw_be_p(f + 12, 0x8808);
    stw_be_p(f + 14, opcode);
}

/* A pause frame of @quanta from port @port (TRM 12.2.1.2.6.13.1.2) */
static void cpsw_rx_fc_send(TIK3CpswState *s, unsigned port, uint16_t quanta)
{
    uint8_t f[ETH_MIN_FRAME];

    if (!cpsw_port_up(s, port)) {
        return;
    }
    cpsw_rx_fc_hdr(s, port, f, 0x0001);
    stw_be_p(f + 16, quanta);
    cpsw_stat_add(s, port, ST_TXPAUSEFRAMES, 1);
    cpsw_count_tx(s, port, f, ETH_MIN_FRAME + ETH_FCS_LEN);
    qemu_send_packet(qemu_get_queue(s->port[port - 1].nic), f, sizeof(f));
}

/*
 * A PFC frame from port @port (TRM 12.2.2.3.6.13.2): vector @vec, time
 * FFFFh for the priorities in @on, 0 for the others of @vec
 */
static void cpsw_rx_pfc_send(TIK3CpswState *s, unsigned port, uint8_t vec,
                             uint8_t on)
{
    uint8_t f[ETH_MIN_FRAME];

    if (!vec || !cpsw_port_up(s, port)) {
        return;
    }
    cpsw_rx_fc_hdr(s, port, f, 0x0101);
    stw_be_p(f + 16, vec);
    for (unsigned j = 0; j < 8; j++) {
        stw_be_p(f + 18 + 2 * j, (on & (1u << j)) ? 0xffff : 0);
    }
    cpsw_count_tx(s, port, f, ETH_MIN_FRAME + ETH_FCS_LEN);
    qemu_send_packet(qemu_get_queue(s->port[port - 1].nic), f, sizeof(f));
}

/* The time FF00h quanta take on @port, in ns */
static int64_t cpsw_rx_fc_count_ns(TIK3CpswState *s, unsigned port)
{
    return CPSW_RX_PAUSE_COUNT * cpsw_quantum_ps(s, port) / 1000;
}

/* Arm rx_fc_timer for the first pause count to run out. */
static void cpsw_rx_fc_arm(TIK3CpswState *s)
{
    int64_t next = INT64_MAX;

    for (unsigned n = 1; n <= s->num_ports; n++) {
        if (s->rx_fc_on & (1u << (n - 1))) {
            next = MIN(next, s->rx_fc_start[n - 1] +
                       cpsw_rx_fc_count_ns(s, n));
        }
        for (unsigned j = 0; j < 8; j++) {
            if (s->rx_pfc_on[n - 1] & (1u << j)) {
                next = MIN(next, s->rx_pfc_start[n - 1][j] +
                           cpsw_rx_fc_count_ns(s, n));
            }
        }
    }
    if (next != INT64_MAX) {
        timer_mod(s->rx_fc_timer, next);
    } else {
        timer_del(s->rx_fc_timer);
    }
}

/* A frame of priority @pri from @port waits for a full destination. */
static void cpsw_rx_fc_trigger(TIK3CpswState *s, unsigned port, unsigned pri)
{
    uint32_t ctl = cpsw_pn(s, port)[PN_MAC_CONTROL / 4];
    uint8_t pfc = cpsw_pn(s, port)[PN_PRI_CTL_REG / 4] >> 16;

    if ((ctl & (MAC_CTL_RX_FLOW_EN | MAC_CTL_FULLDUPLEX)) !=
        (MAC_CTL_RX_FLOW_EN | MAC_CTL_FULLDUPLEX)) {
        return;
    }
    if (pfc) {
        if (!(pfc & (1u << pri))) {
            return;
        }
        s->rx_pfc_host[port - 1] |= 1u << pri;
        if (s->rx_pfc_on[port - 1] & (1u << pri)) {
            return;
        }
        s->rx_pfc_on[port - 1] |= 1u << pri;
        s->rx_pfc_start[port - 1][pri] =
            qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        cpsw_rx_pfc_send(s, port, 1u << pri, 1u << pri);
        cpsw_rx_fc_arm(s);
        return;
    }
    if (s->rx_fc_on & (1u << (port - 1))) {
        return;
    }
    s->rx_fc_on |= 1u << (port - 1);
    s->rx_fc_start[port - 1] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    cpsw_rx_fc_send(s, port, 0xffff);
    cpsw_rx_fc_arm(s);
}

/*
 * The PFC requests of @port for the priorities in @pri withdrawn: one
 * frame with their vector bits and time 0 (TRM 12.2.2.3.6.13.2)
 */
static void cpsw_rx_pfc_release(TIK3CpswState *s, unsigned port, uint8_t pri)
{
    uint8_t off;

    s->rx_pfc_host[port - 1] &= ~pri;
    /* a priority a PFC trigger rule still holds stays on (12.2.2.3.6.14) */
    off = s->rx_pfc_on[port - 1] & pri & ~cpsw_pfc_want(s, port);

    if (!off) {
        return;
    }
    s->rx_pfc_on[port - 1] &= ~off;
    cpsw_rx_pfc_send(s, port, off, 0);
    cpsw_rx_fc_arm(s);
}

/* The trigger removed (or RX_FLOW_EN cleared): a zero pause, if one is out */
static void cpsw_rx_fc_release(TIK3CpswState *s, unsigned port)
{
    cpsw_rx_pfc_release(s, port, 0xff);
    if (!(s->rx_fc_on & (1u << (port - 1)))) {
        return;
    }
    s->rx_fc_on &= ~(1u << (port - 1));
    cpsw_rx_fc_send(s, port, 0);
    cpsw_rx_fc_arm(s);
}

static void cpsw_rx_fc_timer(void *opaque)
{
    TIK3CpswState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (unsigned n = 1; n <= s->num_ports; n++) {
        uint8_t again = 0;

        if ((s->rx_fc_on & (1u << (n - 1))) &&
            now >= s->rx_fc_start[n - 1] + cpsw_rx_fc_count_ns(s, n)) {
            s->rx_fc_start[n - 1] = now;
            cpsw_rx_fc_send(s, n, 0xffff);
        }
        for (unsigned j = 0; j < 8; j++) {
            if ((s->rx_pfc_on[n - 1] & (1u << j)) &&
                now >= s->rx_pfc_start[n - 1][j] +
                       cpsw_rx_fc_count_ns(s, n)) {
                s->rx_pfc_start[n - 1][j] = now;
                again |= 1u << j;
            }
        }
        cpsw_rx_pfc_send(s, n, again, again);
    }
    cpsw_rx_fc_arm(s);
}

/* The receive pause count started at @start: FF00h less the quanta gone */
static uint32_t cpsw_rx_fc_left_from(TIK3CpswState *s, unsigned port,
                                     int64_t start)
{
    int64_t gone = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - start;
    uint64_t q = (uint64_t)gone * 1000 / cpsw_quantum_ps(s, port);

    return q >= CPSW_RX_PAUSE_COUNT ? 0 : CPSW_RX_PAUSE_COUNT - q;
}

/* MAC_RX_PAUSETIMER while a request is out */
static uint32_t cpsw_rx_fc_left(TIK3CpswState *s, unsigned port)
{
    return cpsw_rx_fc_left_from(s, port, s->rx_fc_start[port - 1]);
}

/*
 * ---- PFC trigger rules (TRM SPRUJ52E 12.2.2.3.6.14.1-.4; sheet 70
 * CPSW_PN_BLK_CNT_REG, PN_TX_D_THRESH_SET/CLR_L/H, PN_TX_D_OFLOW_ADDVAL_L/H,
 * PN_TX_G_BUF_THRESH_SET/CLR_L/H, CPSW_NU TX_G_OFLOW_THRESH_SET/CLR,
 * TX_G_BUF_THRESH_SET/CLR_L/H) ----
 *
 * Four rules set and clear a receive port's PFC trigger per priority X;
 * a triggered priority its PFC enables (cpsw_pfc_want()) sends a PFC
 * frame with time FFFFh, again when MAC_RXN_PAUSETIMER_X's FF00h runs
 * out, and one with time 0 once no rule (nor a full host port) holds it:
 * - destination (14.1): at a frame's reception on port n, for each
 *   destination Ethernet port m and each X, (ADDVAL_m[X] if m's outflow X
 *   is set) + m's TX_BLK_CNT >= TX_D_THRESH_SET_m[X] sets X on n; it
 *   clears once (the same sum) <= TX_D_THRESH_CLR_m[X] on every m that set
 *   it;
 * - sum of outflows (14.2): the number of other Ethernet ports with
 *   outflow X (a PFC pause running on X) >= NU TX_G_OFLOW_THRESH_SET[X]
 *   sets X, <= _CLR[X] clears it, at any time;
 * - sum of blocks per port (14.3): any other Ethernet port m with
 *   TX_BLK_CNT >= its TX_G_BUF_THRESH_SET[X] sets X; all of them
 *   <= their _CLR[X] clears it;
 * - sum of blocks total (14.4): the blocks of every port >= NU
 *   TX_G_BUF_THRESH_SET[X] sets X on every port, <= _CLR[X] clears it.
 * Between set and clear a trigger stays as it was.
 * A port's TX_BLK_CNT is the 1k blocks its held frames take
 * (cpsw_tx_blks_used(); the model's frames are in the transmit FIFO
 * only while held). Not modelled: the top of receive FIFO rule (14.5,
 * no receive FIFO: TORF stays 0), port 0's own thresholds (P0
 * TX_D_THRESH, P0 TX_G_BUF_THRESH: the host's transmit FIFO is the
 * UDMAP's queue), the receive thread flow control of port 0, the stop of
 * Ethernet-to-host traffic on priorities the outflows rule triggers.
 */
/* HW-VERIFY(cpsw): the PFC trigger rules use the switch priority X alike on the receive and the transmit side (no remapping between them), the destination rule is evaluated with the destination's TX_BLK_CNT before the received frame is added, a port's outflow X is a running PFC pause on X (MAC_TXN_PAUSETIMER_X not 0; an 802.3x pause is no outflow), and a triggered priority sends PFC frames only on a port with RX_FLOW_EN, FULLDUPLEX and its PRI_CTL RX_FLOW_PRI bit; TI: TRM 12.2.2.3.6.14 gives the equations and says receive and transmit priority remapping are taken into account without saying how, and "at packet reception" without saying whether the frame counts; check: on the EVM, CPSW9G ports 1 and 2 linked to a PC (tcpdump on port 1), port 2 paused by a PFC frame from the PC for priority 0, port 2 TX_D_THRESH_SET_L (0x0C023180) PRI0 = 2, port 1 MAC_CONTROL |= RX_FLOW_EN, PRI_CTL (0x0C02201C) RX_FLOW_PRI 1: send one 1500-byte frame from port 1's partner to port 2 (no PFC frame yet), then a second one: a PFC frame with vector 1 and time FFFFh on port 1 means the model is right */
#define PN_BLK_CNT              0x010
#define PN_TX_D_THRESH_SET      0x180   /* L, H: 5-bit fields per priority */
#define PN_TX_D_THRESH_CLR      0x188
#define PN_TX_G_BUF_THRESH_SET  0x190
#define PN_TX_G_BUF_THRESH_CLR  0x198
#define PN_TX_D_OFLOW_ADDVAL    0x300
#define NU_TX_G_OFLOW_THRESH_SET 0x030  /* 4-bit fields per priority */
#define NU_TX_G_OFLOW_THRESH_CLR 0x034
#define NU_TX_G_BUF_THRESH_SET  0x038   /* L, H: 8-bit fields per priority */
#define NU_TX_G_BUF_THRESH_CLR  0x040

/* The 1k blocks the frames held on @port take of its transmit FIFO */
static unsigned cpsw_tx_blks_used(TIK3CpswState *s, unsigned port)
{
    unsigned used = 0;

    for (GList *l = s->est_held[port - 1].head; l; l = l->next) {
        used += DIV_ROUND_UP(((CpswHeldFrame *)l->data)->len + ETH_FCS_LEN,
                             1024);
    }
    return used;
}

/* Priority @x's field of an L/H register pair at @off of @r: @bits wide */
static unsigned cpsw_pri_field(const uint32_t *r, hwaddr off, unsigned x,
                               unsigned bits)
{
    return (r[off / 4 + x / 4] >> (8 * (x & 3))) & ((1u << bits) - 1);
}

/* @port's outflows: the priorities a received PFC pause holds now */
static uint8_t cpsw_outflow(TIK3CpswState *s, unsigned port, int64_t now)
{
    uint8_t o = 0;

    for (unsigned x = 0; x < 8; x++) {
        if (s->pause_until[port - 1][x] > now) {
            o |= 1u << x;
        }
    }
    return o;
}

/* The destination rule's sum for priority @x of destination @m */
static unsigned cpsw_pfc_dst_sum(TIK3CpswState *s, unsigned m, unsigned x,
                                 uint8_t oflow)
{
    unsigned add = (oflow & (1u << x)) ?
        cpsw_pri_field(cpsw_pn(s, m), PN_TX_D_OFLOW_ADDVAL, x, 5) : 0;

    return add + cpsw_tx_blks_used(s, m);
}

/*
 * A frame received on Ethernet port @src goes to the ports in @mask: the
 * destination rule (12.2.2.3.6.14.1) at its reception.
 */
static void cpsw_pfc_dst_rule(TIK3CpswState *s, unsigned src, uint32_t mask)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!src || src > s->num_ports) {
        return;
    }
    for (unsigned m = 1; m <= s->num_ports; m++) {
        uint8_t oflow;

        if (m == src || !(mask & (1u << m))) {
            continue;
        }
        oflow = cpsw_outflow(s, m, now);
        for (unsigned x = 0; x < 8; x++) {
            if (cpsw_pfc_dst_sum(s, m, x, oflow) >=
                cpsw_pri_field(cpsw_pn(s, m), PN_TX_D_THRESH_SET, x, 5)) {
                s->pfc_dst_from[src - 1][x] |= 1u << m;
            }
        }
    }
}

/*
 * Re-evaluate the rules that hold at any time, clear destination
 * triggers whose clear condition holds, and send the PFC frames that
 * follow on every port.
 */
static void cpsw_pfc_update(TIK3CpswState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), next = INT64_MAX;
    unsigned blks[TI_K3_CPSW_MAX_PORTS + 1], total = 0;
    uint8_t oflow[TI_K3_CPSW_MAX_PORTS + 1];

    for (unsigned m = 1; m <= s->num_ports; m++) {
        blks[m] = cpsw_tx_blks_used(s, m);
        total += blks[m];
        oflow[m] = cpsw_outflow(s, m, now);
        for (unsigned x = 0; x < 8; x++) {
            if (s->pause_until[m - 1][x] > now) {
                next = MIN(next, s->pause_until[m - 1][x]);
            }
        }
    }
    /* sum of blocks total (14.4) */
    for (unsigned x = 0; x < 8; x++) {
        if (total >= cpsw_pri_field(s->nu, NU_TX_G_BUF_THRESH_SET, x, 8)) {
            s->pfc_total |= 1u << x;
        } else if (total <=
                   cpsw_pri_field(s->nu, NU_TX_G_BUF_THRESH_CLR, x, 8)) {
            s->pfc_total &= ~(1u << x);
        }
    }
    for (unsigned n = 1; n <= s->num_ports; n++) {
        uint8_t want, on, off;

        for (unsigned x = 0; x < 8; x++) {
            uint8_t bit = 1u << x;
            unsigned cnt = 0;
            bool gset = false, gclr = true;

            /* destination (14.1): cleared on all ports that set it */
            for (unsigned m = 1; m <= s->num_ports; m++) {
                if ((s->pfc_dst_from[n - 1][x] & (1u << m)) &&
                    cpsw_pfc_dst_sum(s, m, x, oflow[m]) <=
                    cpsw_pri_field(cpsw_pn(s, m), PN_TX_D_THRESH_CLR, x, 5)) {
                    s->pfc_dst_from[n - 1][x] &= ~(1u << m);
                }
                if (m == n) {
                    continue;
                }
                cnt += !!(oflow[m] & bit);
                if (blks[m] >= cpsw_pri_field(cpsw_pn(s, m),
                                              PN_TX_G_BUF_THRESH_SET, x, 5)) {
                    gset = true;
                }
                if (blks[m] > cpsw_pri_field(cpsw_pn(s, m),
                                             PN_TX_G_BUF_THRESH_CLR, x, 5)) {
                    gclr = false;
                }
            }
            /* sum of outflows (14.2) */
            if (cnt >= ((s->nu[NU_TX_G_OFLOW_THRESH_SET / 4] >> (4 * x)) &
                        0xf)) {
                s->pfc_oflow[n - 1] |= bit;
            } else if (cnt <= ((s->nu[NU_TX_G_OFLOW_THRESH_CLR / 4] >>
                                (4 * x)) & 0xf)) {
                s->pfc_oflow[n - 1] &= ~bit;
            }
            /* sum of blocks per port (14.3) */
            if (gset) {
                s->pfc_gport[n - 1] |= bit;
            } else if (gclr) {
                s->pfc_gport[n - 1] &= ~bit;
            }
            if (s->pfc_dst_from[n - 1][x]) {
                s->pfc_rule[n - 1] |= bit;
            } else {
                s->pfc_rule[n - 1] &= ~bit;
            }
        }
        s->pfc_rule[n - 1] |= s->pfc_oflow[n - 1] | s->pfc_gport[n - 1] |
                              s->pfc_total;
        want = cpsw_pfc_want(s, n);
        on = want & ~s->rx_pfc_on[n - 1];
        off = s->rx_pfc_on[n - 1] & ~want & ~s->rx_pfc_host[n - 1];
        if (on) {
            s->rx_pfc_on[n - 1] |= on;
            for (unsigned x = 0; x < 8; x++) {
                if (on & (1u << x)) {
                    s->rx_pfc_start[n - 1][x] = now;
                }
            }
            cpsw_rx_pfc_send(s, n, on, on);
        }
        if (off) {
            s->rx_pfc_on[n - 1] &= ~off;
            cpsw_rx_pfc_send(s, n, off, 0);
        }
    }
    cpsw_rx_fc_arm(s);
    if (next != INT64_MAX) {
        timer_mod(s->pfc_timer, next);
    } else {
        timer_del(s->pfc_timer);
    }
}

static void cpsw_pfc_timer(void *opaque)
{
    cpsw_pfc_update(opaque);
}

/*
 * A MAC control frame (LTYPE 8808h) from the wire on @port: a pause frame
 * acted upon as cpsw_pause_load() says (see "Transmit flow control"
 * above). True when the frame is done with here (filtered: RX_CMF_EN
 * clear), false when it goes on to the ALE like any frame.
 */
static bool cpsw_rx_mac_ctl(TIK3CpswState *s, unsigned port,
                            const uint8_t *f, size_t len, size_t wire)
{
    static const uint8_t pause_da[6] = { 0x01, 0x80, 0xc2, 0, 0, 0x01 };
    uint32_t *r = cpsw_pn(s, port);
    uint32_t ctl = r[PN_MAC_CONTROL / 4], sah = r[PN_SA_H / 4];
    uint32_t sal = r[PN_SA_L / 4];
    uint8_t sa[6] = { sah, sah >> 8, sah >> 16, sah >> 24, sal, sal >> 8 };
    bool da_ok;
    uint16_t op;

    if (len < 18 || lduw_be_p(f + 12) != 0x8808) {
        return false;
    }
    op = lduw_be_p(f + 14);
    da_ok = !memcmp(f, pause_da, 6) || !memcmp(f, sa, 6);
    if (op == 0x0001 && (ctl & MAC_CTL_TX_FLOW_EN)) {
        cpsw_stat_add(s, port, ST_RXPAUSEFRAMES, 1);
    }
    if ((ctl & (MAC_CTL_FULLDUPLEX | MAC_CTL_TX_FLOW_EN)) ==
        (MAC_CTL_FULLDUPLEX | MAC_CTL_TX_FLOW_EN)) {
        if (op == 0x0001) {
            cpsw_pause_load(s, port, CPSW_PAUSE_ALL,
                            da_ok ? lduw_be_p(f + 16) : 0);
            cpsw_est_run(s);
        } else if (op == 0x0101 && len >= 34) {
            /* HW-VERIFY(cpsw): a received PFC frame (opcode 0101h) pauses switch priority j (its vector bit j set, time j at bytes 18 + 2 j) only when CPSW_PN_PRI_CTL_REG TX_FLOW_PRI (31:24) has bit j set, the same quanta and DA rules as 802.3x, and MAC_TXN_PAUSETIMER_REG_j reads the time left; TI: 12.2.2.3.6.13.2 describes PFC frames the port sends (RX_FLOW_PRI enables those) and 12.2.2.3.6.13.3 only 802.3x reception, TX_FLOW_PRI has no text beyond its name; check: on MCU_CPSW0 set MAC_CONTROL FULLDUPLEX|TX_FLOW_EN|GMII_EN and PRI_CTL 0x01000000, send from a link partner a PFC frame to 01-80-C2-00-00-01 with vector 0x0001 and time 0xFFFF for priority 0, then read 0x46022380 (TXN_PAUSETIMER_0) and see whether priority 0 traffic stops while priority 1 goes */
            uint32_t vec = lduw_be_p(f + 16) & (r[PN_PRI_CTL_REG / 4] >> 24);

            for (unsigned j = 0; j < 8; j++) {
                if (vec & (1u << j)) {
                    cpsw_pause_load(s, port, j,
                                    da_ok ? lduw_be_p(f + 18 + 2 * j) : 0);
                }
            }
            cpsw_est_run(s);
        }
    }
    if (ctl & MAC_CTL_RX_CMF_EN) {
        return false;
    }
    cpsw_count_rx(s, port, f, wire);
    trace_ti_k3_cpsw_drop(cpsw_name(s), port, "rx: MAC control frame");
    return true;
}

static ssize_t cpsw_receive_frame(NetClientState *nc, const uint8_t *data,
                                  size_t size)
{
    TIK3CpswPort *p = qemu_get_nic_opaque(nc);
    TIK3CpswState *s = p->cpsw;
    uint8_t buf[ETH_MIN_FRAME + ETH_FCS_LEN];
    g_autofree uint8_t *big = NULL;
    g_autofree uint8_t *vbuf = NULL;
    const uint8_t *frame = data;
    size_t len = size;
    size_t hsize = size;
    TIK3CpswAleRoute r;
    TIK3PsilPacket pkt;
    TIK3PsilStatus st;
    size_t wire = MAX(size, ETH_MIN_FRAME) + ETH_FCS_LEN;
    /* an undersized frame: only with "rx-short-frames" (cpsw_receive) */
    bool shrt = size < ETH_MIN_FRAME;
    unsigned hdr;
    CpswTxMeta m = { .src = p->num };
    uint64_t now_ts = ti_k3_cpts_now(&s->cpts);
    uint32_t maxlen = cpsw_rx_maxlen(s, p->num);
    bool fcs;
    bool trunc = false;
    bool err = false;
    /* an FCS error, only with "rx-with-fcs" (cpsw_receive) */
    bool crc = s->rx_bad_fcs;
    uint32_t crc_got = s->rx_fcs;

    s->rx_bad_fcs = false;
    if (!cpsw_port_up(s, p->num)) {
        trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: port down");
        return size;
    }
    if (wire > maxlen) {
        /*
         * A long frame (TRM 12.2.1.2.6.10.10): dropped, unless
         * MAC_CONTROL RX_CEF_EN passes it, as an error frame, to the
         * host only (12.2.1.2.6.1.1) with RX_MAXLEN bytes: the frame's
         * first bytes, its FCS's first bytes when RX_MAXLEN reaches into
         * it. Counted once below, where it is taken.
         */
        if (!(cpsw_pn(s, p->num)[PN_MAC_CONTROL / 4] & MAC_CTL_RX_CEF_EN)) {
            cpsw_stat_add(s, p->num, ST_RXOVERSIZED, 1);
            trace_ti_k3_cpsw_drop(cpsw_name(s), p->num,
                                  "rx: above RX_MAXLEN");
            return size;
        }
        trunc = true;
        err = true;
    }
    if (crc && !trunc) {
        /*
         * A frame whose FCS is wrong (TRM SPRUJ52E 12.2.2.3.6.1.17,
         * 12.2.2.3.6.1.1): an errored frame, dropped by the ALE with no
         * learning, no table update and no touch, unless MAC_CONTROL
         * RX_CEF_EN passes it, a CRC error frame or, under 64 bytes, a
         * fragment, to the host only with a normal end of packet and its
         * own FCS. Counted in RX CRC errors or RX fragments (sheet 72
         * statistics 0x10, 0x24) whether passed or not.
         */
        /* HW-VERIFY(cpsw): a CRC errored frame counts in RX CRC errors (a fragment, under 64 bytes, in RX fragments) whether RX_CEF_EN passes it or not, in no good-frame statistic, and a passed one reaches the host with the FCS it came with when P0_TX_CRC_REMOVE is clear; TI: 12.2.2.3.6.1.17 and 12.2.2.3.6.1.1 say errored frames are dropped or, with RX_CEF_EN, sent to the host, and name no statistic or FCS; check: on the EVM, CPSW9G port 1 from a link partner able to send a bad FCS (a packet generator), RX_CEF_EN (bit 22 of MAC_CONTROL 0x0C022330) clear then set: port 1 RX CRC errors (0x0C03A010) 1 then 2, the second frame in Linux with its bad FCS (P0_TX_CRC_REMOVE clear) */
        if (shrt) {
            wire = size + ETH_FCS_LEN;
        }
        if (!(cpsw_pn(s, p->num)[PN_MAC_CONTROL / 4] & MAC_CTL_RX_CEF_EN)) {
            cpsw_stat_add(s, p->num, shrt ? ST_RXFRAGMENTS : ST_RXCRCERRORS,
                          1);
            trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: FCS error");
            return size;
        }
        err = true;
    } else if (shrt) {
        /*
         * An undersized frame, 33-63 bytes with its FCS (TRM SPRUJ52E
         * 12.2.1.2.6.10.10, 12.2.2.3.6.10.10): dropped unless MAC_CONTROL
         * RX_CSF_EN forwards it "only to the host" (12.2.1.2.6.1.1: a
         * short frame then has a normal end of packet, no learning).
         * Counted in RX undersized frames (12.2.1.2.6.18.1.9), not as a
         * good frame.
         */
        /* HW-VERIFY(cpsw): an undersized frame counts in RX undersized frames whether RX_CSF_EN passes it or not, and in no other RX statistic (good frames, octets, size buckets); TI: 12.2.1.2.6.18.1.9 counts every matched error-free frame under 64 bytes, 12.2.1.2.6.18.1.1 counts good frames from 64 bytes, neither names RX_CSF_EN; check: on the EVM, MCU_CPSW0 with statistics on, send a 40-byte frame (FCS included) from a link partner with RX_CSF_EN (bit 23 of 0x46022330) clear, then set: read port 1's RX good frames (0x4603A200) and RX undersized (0x4603A220): 0 and 1, then 0 and 2, means the model is right */
        wire = size + ETH_FCS_LEN;
        if (!(cpsw_pn(s, p->num)[PN_MAC_CONTROL / 4] & MAC_CTL_RX_CSF_EN)) {
            cpsw_stat_add(s, p->num, ST_RXUNDERSIZED, 1);
            trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: undersized");
            return size;
        }
        err = true;
    }
    if (s->rx_blocked || cpsw_soft_idle(s)) {
        if (s->rx_blocked) {
            /* the host port is full for this frame too */
            cpsw_rx_fc_trigger(s, p->num,
                               cpsw_hdr_pri(s, p->num, data, size));
        }
        return 0;
    }
    if (s->fwd_held || s->fwd_count >= CPSW_FWD_BUDGET) {
        /* the budget is spent: wait in QEMU's queue for the BH */
        if (!s->fwd_held) {
            s->fwd_held = true;
            s->fwd_held_count++;
            trace_ti_k3_cpsw_fwd_held(cpsw_name(s), p->num, s->fwd_count);
        }
        qemu_bh_schedule(s->bh);
        return 0;
    }
    if (!trunc) {
        if (cpsw_rx_mac_ctl(s, p->num, data, size, wire)) {
            return size;
        }
        /* a MAC control frame MAC_CONTROL RX_CMF_EN passed on */
        err = shrt || crc ||
              (size >= 18 && lduw_be_p(data + 12) == 0x8808);
    }
    /*
     * An error frame (a long frame RX_CEF_EN passed) or a passed MAC
     * control frame (TRM SPRUJ52E 12.2.1.2.6.1.1, 12.2.2.3.6.1.1): "No
     * ALE learning occurs on packets with errors or mac control frames",
     * no "drop due to rate limiting" (the lookup's err_frame), and it is
     * "forwarded only to the host port".
     */
    cpsw_ale_lookup(s, p->num, data, size,
                          cpsw_pn(s, p->num)[PN_PORT_VLAN / 4], err, &r);
    if (!cpsw_host_up(s)) {
        r.mask &= ~1u;
    }
    hdr = cpsw_hdr_pri(s, p->num, data, size);
    if (err) {
        r.mask &= 1u;
    }
    if (trunc || crc) {
        /*
         * an error frame goes to the host only, with no VLAN untagging
         * (12.2.1.2.6.1.1) and no egress operation
         */
        r.untag = 0;
        r.vlan_aware = false;
        r.egress_op = 0;
        if (!r.mask) {
            cpsw_stat_add(s, p->num, trunc ? ST_RXOVERSIZED :
                          shrt ? ST_RXFRAGMENTS : ST_RXCRCERRORS, 1);
            trace_ti_k3_cpsw_drop(cpsw_name(s), p->num,
                                  "rx: error frame, host port off");
            return size;
        }
    }
    if (!(r.mask & 1)) {
        if (shrt) {
            cpsw_stat_add(s, p->num, ST_RXUNDERSIZED, 1);
        } else {
            cpsw_count_rx(s, p->num, data, wire);
        }
        if (!r.mask) {
            cpsw_stat_add(s, p->num, ST_ALE_DROP, 1);
            cpsw_stat_add(s, p->num, ST_PORTMASK_DROP, 1);
            trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: ALE");
        }
        cpsw_ts_rx(s, p, data, size, now_ts);
        cpsw_fwd_account(s, &r);
        cpsw_in_crc(s, p->num, data, size, &m);
        cpsw_send_ports(s, &r, data, size, hdr, hdr, &m);
        return size;
    }
    cpsw_ts_rx(s, p, data, size, now_ts);
    if (!s->udmap) {
        /* logged once at realize */
        trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: no UDMAP");
        return size;
    }
    if (cpsw_ecc_protect(s, 0)) {
        /* TXST_DROP: dropped to the host (12.2.2.3.6.12.2) */
        trace_ti_k3_cpsw_drop(cpsw_name(s), 0, "rx: protect CRC error");
        return size;
    }

    /*
     * Host egress VLAN processing. TI's texts: the VLAN entry's
     * FORCE_UNTAGGED_EGRESS strips the VLAN tag on egress from the
     * ports it names, port 0 excepted (TRM SPRUJ52E 12.2.2.3.6.1.9.8/.9,
     * and the CPSW2G's text), yet TI's statement that errored frames sent
     * to the host are not untagged (12.2.1.2.6.1.1) implies the others
     * are. No TI text inserts a tag on host egress. Model: a tagged frame
     * loses its tag when the VLAN's untag mask (or UVLAN_UNTAG) has bit 0;
     * an untagged frame reaches the host untagged. Evidence for the last:
     * TI Linux 11.02.18 in switch mode with a VLAN-unaware bridge (TI's
     * am65_nuss_cpsw_switchdev.rst marks the CPU port's VLAN 1 step
     * mandatory only with vlan_filtering=1) gets untagged frames; with
     * the PORT_VLAN inserted (this model from 811919b24c to e5c9b77742)
     * its bridge ping failed (the peer's ARP replies reached the host as
     * 64 bytes, tagged).
     */
    /* HW-VERIFY(cpsw): on host (port 0) egress in VLAN-aware mode an untagged frame reaches the host untagged (no PORT_VLAN tag is inserted) and a tagged frame loses its tag only when the VLAN entry's FORCE_UNTAGGED_EGRESS mask (or ALE UVLAN_UNTAG) has bit 0; TI: texts differ: TRM 12.2.1.2.6.4.1 says transmit VLAN processing is the same for the host port and the Ethernet ports, the VLAN entry's FORCE_UNTAGGED_EGRESS text says removed on egress (except on port 0), and 12.2.1.2.6.1.1 says packets with errors forwarded to the host have no VLAN untagging; the model follows what TI Linux's VLAN-unaware bridge needs (measured: with a tag inserted its ping failed); check: Linux on the EVM, CPSW9G in switch mode with a vlan_filtering=1 bridge: send an untagged frame into a port whose pvid is 100 and hexdump the first 16 bytes of the received buffer in am65_cpsw_nuss_rx_packets(): no 8100h at byte 12 means the model is right; repeat with a frame tagged VID 100 once with and once without the CPU port in VLAN 100's untagged set (bridge vlan add vid 100 dev br0 self [untagged]) */
    if (r.vlan_aware && size >= 18 && data[12] == 0x81 && data[13] == 0x00 &&
        (r.untag & 1)) {
        vbuf = g_malloc(size);
        hsize = ti_k3_cpsw_ale_egress(&r, 0, data, size, vbuf);
        frame = vbuf;
        len = hsize;
    } else if (r.vlan_aware && size >= 18 && data[12] == 0x81 &&
               data[13] == 0x00 && (data[14] >> 5) != hdr) {
        /*
         * a kept tag leaves with the header packet priority (TRM
         * 12.2.2.3.6.2.1 process (4), 12.2.2.3.6.4.1.3 "Replace Priority")
         */
        vbuf = g_memdup2(data, size);
        vbuf[14] = (vbuf[14] & 0x1f) | hdr << 5;
        frame = vbuf;
    }
    if ((r.egress_op >> 24) == 0xff) {
        /*
         * egress operation FFh of a matching classifier, on the host port
         * too (TRM 12.2.2.3.8.5: "Each CPSW egress port (Ethernet and
         * Host)"): source and destination address swapped
         */
        if (!vbuf) {
            vbuf = g_memdup2(data, size);
            frame = vbuf;
        }
        memcpy(vbuf, data + 6, 6);
        memcpy(vbuf + 6, data, 6);
    }

    /* the wire's frame: padded, and the FCS unless P0 removes it */
    fcs = !(s->nu[NU_CONTROL / 4] & NU_CTL_P0_TX_CRC_REMOVE);
    if (trunc) {
        /* HW-VERIFY(cpsw): a long frame passed by RX_CEF_EN reaches the host as exactly RX_MAXLEN bytes (the frame, zero-padded to 60, then its FCS, cut at RX_MAXLEN) whatever CPSW_CONTROL_REG P0_TX_CRC_REMOVE is, and goes to no other port; TI: TRM 12.2.1.2.6.10.10 gives RX_MAXLEN bytes "transferred to memory" with its 1518 example and names no P0_TX_CRC_REMOVE effect, 12.2.1.2.6.1.1 sends error frames to the host only; check: MCU_CPSW0 on the EVM with RX_CEF_EN (bit 22 of 0x46022330) set and RX_MAXLEN 1518, send a 1519-byte frame (with FCS) from a link partner and print the descriptor's packet length and the last 3 bytes in am65_cpsw_nuss_rx_packets(): 1518 and the frame's first three FCS bytes, with P0_TX_CRC_REMOVE (bit 13 of 0x46020004) both 0 and 1 */
        size_t padded = MAX(size, ETH_MIN_FRAME);

        big = g_malloc(padded + ETH_FCS_LEN);
        memcpy(big, data, size);
        memset(big + size, 0, padded - size);
        stl_le_p(big + padded, crc32(0, big, padded));
        frame = big;
        len = hsize = maxlen;
        fcs = false;
    }
    /* HW-VERIFY(cpsw): a frame that is shorter than 60 bytes when it leaves on the host port (a minimum-size VLAN-tagged frame whose tag is removed on host egress is 56 bytes) is padded with zeros to 60 bytes before the host gets it, with the FCS after the padding while CPSW_CONTROL_REG P0_TX_CRC_REMOVE (bit 13) is 0; TI: silent for this direction (the TRM gives the padding to 60 bytes on egress to the wire and on host ingress only, as the model's header comment notes); check: Linux on the EVM, CPSW9G in switch mode with a vlan_filtering=1 bridge and the CPU port an untagged member of VLAN 100 (bridge vlan add vid 100 dev br0 self untagged): from a link partner send a minimum-size frame tagged VID 100 (64 bytes on the wire with its FCS) and print the packet length of the descriptor in am65_cpsw_nuss_rx_packets(): 60 (64 if the FCS is passed up) means the model is right, 56 (60) that the host gets the stripped frame unpadded */
    if (!trunc && ((hsize < ETH_MIN_FRAME && !shrt) || fcs)) {
        /* an undersized frame reaches the host as it came, unpadded */
        size_t padded = shrt ? hsize : MAX(hsize, ETH_MIN_FRAME);
        uint8_t *b = padded + ETH_FCS_LEN <= sizeof(buf) ?
                     buf : (big = g_malloc(padded + ETH_FCS_LEN));

        memcpy(b, frame, hsize);
        memset(b + hsize, 0, padded - hsize);
        len = padded;
        if (fcs) {
            stl_le_p(b + len, crc ? crc_got :
                     cpsw_host_fcs(s, p->num, b, len));
            len += ETH_FCS_LEN;
        }
        frame = b;
    }

    memset(&pkt, 0, sizeof(pkt));
    pkt.data = frame;
    pkt.len = len;
    pkt.epib_present = true;
    pkt.psdata_words = CPSW_RX_PSDATA_WORDS;
    /* HW-VERIFY(cpsw): the receive checksum status (CPPI psdata word 2: IPV4_VALID, IPV6_VALID, TCP_UDP_N, FRAGMENT, CHECKSUM_ERROR, CHECKSUM_ADD) is filled for every IPv4/IPv6 TCP/UDP frame to the host whatever CPSW_P0_CONTROL_REG RX_CHECKSUM_EN is, and for IP fragments FRAGMENT is set with CHECKSUM_ADD 0; TI: TRM 12.2.1.2.8.3.1 and Figure 12-89 give the word's bits, name no enable for this direction (12.2.2.3.8.4 names RX_CHECKSUM_EN for the checksum insertion) and call the fragment value a count without defining it; check: Linux on the EVM with a debug print of psdata[2] in am65_cpsw_nuss_rx_csum() (am65-cpsw-nuss.c): clear bit 0 of 0x46021004 (MCU_CPSW0 P0_CONTROL) with devmem2, receive a UDP packet and a fragmented one (ping -s 3000 from the peer): word 2 still 0010FFFFh for good IPv4 UDP means the model is right, and the fragment's low 16 bits show what hardware puts there */
    pkt.psdata[2] = cpsw_rx_csum_info(s, data, size);
    if (ti_k3_cpts_host_rx_ts(&s->cpts)) {
        /* TX Status Data Words 0/1 (TRM Figures 12-87, 12-88) */
        pkt.psdata[0] = (uint32_t)now_ts;
        pkt.psdata[1] = now_ts >> 32;
    }
    pkt.src_tag = cpsw_src_id(s, p->num);
    pkt.dst_tag = 0;
    /* INFO word 0 PKT_TYPE "Always set to 0b00111" (TRM Figure 12-113) */
    pkt.pkt_type = 7;
    /*
     * The thread mapping "can be written or changed at any time but any
     * packets that are already processed will not have their thread
     * altered" (TRM SPRUJ52E 12.2.1.2.6.1.10.1.1): a frame held for a
     * free descriptor keeps the flow it was given when QEMU delivers it
     * again (cpsw_receive() forgets it once the frame is taken).
     */
    pkt.flow_id = p->rx_held_flow >= 0 ? (uint32_t)p->rx_held_flow :
                  s->p0[P0_FLOW_ID_OFFSET / 4] +
                  cpsw_host_flow(s, p->num, &r, hdr);
    /* its switch priority to the host, P0 FIFO_STATUS while it waits */
    s->rx_pri = (s->p0[PN_TX_PRI_MAP / 4] >> (4 * hdr)) & 7;
    s->rx_sending = true;
    st = ti_k3_udmap_psil_send(s->udmap, s->psil_rx_thread, &pkt);
    s->rx_sending = false;
    trace_ti_k3_cpsw_rx(cpsw_name(s), p->num, len, st);
    if (st == TI_K3_PSIL_NO_DESC) {
        /* held whole: the other ports get it when the host takes it */
        s->rx_blocked = true;
        p->rx_ts_done = true;   /* its RX event is in the FIFO already */
        p->rx_held_flow = pkt.flow_id;
        cpsw_rx_fc_trigger(s, p->num, hdr);
        return 0;
    }
    cpsw_rx_fc_release(s, p->num);
    if (trunc) {
        cpsw_stat_add(s, p->num, ST_RXOVERSIZED, 1);
    } else if (crc) {
        cpsw_stat_add(s, p->num, shrt ? ST_RXFRAGMENTS : ST_RXCRCERRORS, 1);
    } else if (shrt) {
        cpsw_stat_add(s, p->num, ST_RXUNDERSIZED, 1);
    } else {
        cpsw_count_rx(s, p->num, data, wire);
    }
    if (st == TI_K3_PSIL_OK) {
        cpsw_count_tx(s, 0, data, wire);
        cpsw_eee_activity(s, 0, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    } else {
        trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: UDMAP refused");
    }
    cpsw_fwd_account(s, &r);
    cpsw_in_crc(s, p->num, data, size, &m);
    cpsw_send_ports(s, &r, data, size, hdr, hdr, &m);
    return size;
}

/* A frame from the net backend, paced to the port's RX line rate. */
static ssize_t cpsw_receive(NetClientState *nc, const uint8_t *data,
                            size_t size)
{
    TIK3CpswPort *p = qemu_get_nic_opaque(nc);
    TIK3CpswState *s = p->cpsw;
    unsigned i = p->num - 1;
    int64_t now;
    ssize_t r;
    uint8_t pad[ETH_MIN_FRAME];
    bool bad = false;
    uint32_t got = 0;

    if (s->rx_with_fcs) {
        /*
         * "rx-with-fcs": a netdev frame ends in its 4-byte FCS, as on the
         * wire; a wrong one makes it a CRC errored frame
         * (cpsw_receive_frame()). A frame that is all FCS is dropped.
         */
        if (size <= ETH_FCS_LEN) {
            return size;
        }
        size -= ETH_FCS_LEN;
        got = ldl_le_p(data + size);
        /*
         * TRM SPRUJ52E 12.2.2.3.6.4.2: the receiving port checks the
         * Ethernet CRC or the Castagnoli CRC, as its MAC_CONTROL CRC_TYPE
         * selects (cpsw_host_fcs()).
         */
        /* HW-VERIFY(cpsw): with CRC_TYPE set a frame is good when its FCS is the CRC-32C of the rest (initial value FFFFFFFFh, inverted, least significant byte first, as the Ethernet FCS), and a frame with a good Ethernet FCS is then a CRC errored frame; TI: 12.2.2.3.6.4.2 "check either Ethernet CRC or Castagnoli CRC as determined by the CRC_TYPE bit" names neither the Castagnoli preset, inversion nor byte order; check: on the EVM, CPSW9G port 1 MAC_CONTROL (0x0C022330) bit 12 set, from a link partner able to send a CRC-32C FCS: port 1 RX good frames (0x0C03A000) counts it, a frame with an Ethernet FCS counts in RX CRC errors (0x0C03A010) */
        bad = got != cpsw_host_fcs(s, p->num, data, size);
    }
    if (s->rom_rx) {
        /*
         * The boot ROM stand-in gets the frame without its FCS; a CRC
         * errored one is dropped by the MAC before it.
         */
        if (!bad) {
            s->rom_rx(s->rom_rx_opaque, p->num, data, size);
        }
        return size;
    }
    if (size + ETH_FCS_LEN < CPSW_RX_MIN_WIRE) {
        /*
         * TRM SPRUJ52E 12.2.1.2.6.10.10, 12.2.2.3.6.10.10: "Ethernet port
         * received frames shorter than 33 bytes are dropped in all
         * cases", whatever RX_CSF_EN and RX_CEF_EN. A netdev frame comes
         * without its FCS, so its wire length is its size plus 4.
         */
        /* HW-VERIFY(cpsw): a frame of under 33 bytes (FCS included) received on an Ethernet port is counted in no statistic (not RX good, undersized or fragments); TI: 12.2.1.2.6.10.10 says only that such frames are dropped in all cases, 12.2.1.2.6.18 gives undersized and fragment counts for short frames without a lower bound; check: on the EVM, MCU_CPSW0 with statistics on, send a 32-byte frame (with its FCS) from a link partner and read port 1's RX undersized (0x4603A218) and fragments (0x4603A220): 0 means the model is right */
        trace_ti_k3_cpsw_drop(cpsw_name(s), p->num, "rx: under 33 bytes");
        return size;
    }
    if (size < ETH_MIN_FRAME && !s->rx_short_frames && !s->rx_with_fcs) {
        /*
         * The port asks QEMU's net layer not to pad (do_not_pad, so a
         * runt can be told apart above); a shorter frame from a netdev
         * stands for a padded one on the wire, as before, unless the
         * "rx-short-frames" property makes it an undersized frame of
         * size + 4 bytes on the wire (cpsw_receive_frame()).
         */
        memcpy(pad, data, size);
        memset(pad + size, 0, ETH_MIN_FRAME - size);
        data = pad;
        size = ETH_MIN_FRAME;
    }

    s->rx_bad_fcs = bad;
    s->rx_fcs = got;
    if (!s->line_rate) {
        r = cpsw_receive_frame(nc, data, size);
        if (r) {
            p->rx_held_flow = -1;       /* taken: no frame held any more */
        }
        return r;
    }
    now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    if (s->pace_rx_free[i] > now) {
        s->pace_rx_wait |= 1u << i;
        s->pace_rx_waits++;
        cpsw_pace_arm(s);
        return 0;
    }
    r = cpsw_receive_frame(nc, data, size);
    if (r) {
        int64_t w = cpsw_wire_ns(s, p->num, size + ETH_FCS_LEN);

        /* a frame that waited starts when the wire became free */
        s->pace_rx_free[i] = (s->pace_rx_late & (1u << i) ?
                              MAX(s->pace_rx_free[i],
                                  now - CPSW_PACE_CATCHUP * w) : now) + w;
        s->pace_rx_late &= ~(1u << i);
        p->rx_held_flow = -1;           /* taken: no frame held any more */
    }
    return r;
}

/*
 * The boot ROM stand-in's use of the ports (a machine's Ethernet boot):
 * @cb takes every received frame while set, and frames go out of a
 * port's wire as they are, past the switch, its DMA and its registers.
 */
void ti_k3_cpsw_set_rom_rx(DeviceState *dev, TIK3CpswRomRx cb, void *opaque)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    s->rom_rx = cb;
    s->rom_rx_opaque = opaque;
    for (unsigned i = 0; i < s->num_ports; i++) {
        if (s->port[i].nic) {
            qemu_flush_queued_packets(qemu_get_queue(s->port[i].nic));
        }
    }
}

void ti_k3_cpsw_rom_send(DeviceState *dev, unsigned port,
                         const uint8_t *buf, size_t size)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    if (port >= 1 && port <= s->num_ports && s->port[port - 1].nic) {
        qemu_send_packet(qemu_get_queue(s->port[port - 1].nic), buf, size);
    }
}

static NetClientInfo cpsw_net_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .can_receive = cpsw_can_receive,
    .receive = cpsw_receive,
    .link_status_changed = cpsw_set_link,
};

/* ---- registers ---- */

/* Which port's block @off (in CPSW_NU) is: 0 = none, n = Pn. */
static unsigned cpsw_pn_index(TIK3CpswState *s, hwaddr addr)
{
    if (addr >= CPSW_PN_BASE &&
        addr < CPSW_PN_BASE + 0x1000 * (hwaddr)s->num_ports) {
        return (addr - CPSW_PN_BASE) / 0x1000 + 1;
    }
    return 0;
}

/* Port n's SGMII block for @addr, 0 for none. */
static unsigned cpsw_sgmii_index(TIK3CpswState *s, hwaddr addr)
{
    unsigned n = addr / CPSW_SGMII_STRIDE;

    if (addr < CPSW_SGMII_BASE || n > s->num_ports ||
        (addr & (CPSW_SGMII_STRIDE - 1)) >= 4 * TI_K3_CPSW_SGMII_WORDS) {
        return 0;
    }
    return n;
}

/*
 * The SERDES side is always up (a model choice: no SERDES; not found
 * in TRM SPRUJ52E 12.2 or sheet 70, which give fields and reset 0h): STATUS
 * reads LINK | LOCK, and MR_AN_COMPLETE while CONTROL.MR_AN_ENABLE is set.
 * Linux reads none of it (no STATUS use in am65-cpsw-nuss.c).
 */
#define MODE_BIT(m)             (1u << TI_K3_CPSW_MODE_##m)

/*
 * HW-VERIFY(cpsw): after SGMII auto-negotiation with link MR_LP_ADV_ABILITY reads the PHY's tx_config word (0xD801 at 1000 Mb/s full duplex: bit 0, speed 11:10, duplex 12, acknowledge 14, link 15); TI: sheets 70/71 name the field only (the Cisco SGMII specification gives the word); check: CPSW0 port 1 in SGMII mode with link, CPSGMII CONTROL 0x0C000110 = 1, read MR_LP_ADV_ABILITY 0x0C000120
 * MR_LP_ADV_ABILITY (sheets 69/70 CPSGMII_MR_LP_ADV_ABILITY: "Link partner
 * advertised ability", reset 0): after auto-negotiation (MR_AN_ENABLE) on
 * a port in an SGMII mode (or with no mode given) whose PHY has link, the
 * PHY's SGMII tx_config word: bit 0 set, speed 11:10 (0 10, 1 100, 2 1000
 * Mb/s), duplex 12, acknowledge 14, link 15. TI's text names the field
 * only; the bits are the Cisco SGMII specification's (my reading, as
 * Linux's LPA_SGMII_* in include/uapi/linux/mii.h). 0 otherwise.
 */
static uint32_t cpsw_sgmii_lp_ability(TIK3CpswState *s, unsigned n)
{
    uint32_t mode = cpsw_port_mode(s, n);
    unsigned speed;
    bool full;

    if (n > s->num_ports ||
        !(s->sgmii[n - 1][SGMII_CONTROL / 4] & SGMII_CTL_MR_AN_ENABLE) ||
        !((1u << mode) & (MODE_BIT(UNSET) | MODE_BIT(SGMII) |
                          MODE_BIT(QSGMII) | MODE_BIT(2500BASEX))) ||
        !cpsw_phy_inband(&s->port[n - 1], &speed, &full)) {
        return 0;
    }
    return 0x0001 | (speed >= 1000 ? 2u << 10 : speed >= 100 ? 1u << 10 : 0) |
           (full ? 1u << 12 : 0) | (1u << 14) | (1u << 15);
}

/*
 * CPSGMII loopback (TRM SPRUJ52E 12.2.1.1.1 "CPSGMII Loopback Modes
 * (transmit to receive)"; sheets 69/70 CONTROL LOOPBACK, bit 4): the
 * block's receiver takes its own transmitter, so it has link whatever the
 * PHY, auto-negotiation (MR_AN_ENABLE) completes against itself and the
 * link partner's words are its own: MR_LP_ADV_ABILITY reads MR_ADV_ABILITY,
 * MR_LP_NP_RX reads MR_NP_TX once MR_NP_LOADED says a next page is loaded.
 * LOCK stays the lane's (the SerDes PLL is outside the loop).
 */
/* HW-VERIFY(cpsw): with CPSGMII CONTROL LOOPBACK set STATUS reads LINK (bit 0) whatever the PHY and the port mode, MR_AN_COMPLETE (bit 2) with MR_AN_ENABLE, LOCK (bit 4) as without loopback, and the link partner registers read the block's own words: MR_LP_ADV_ABILITY = MR_ADV_ABILITY after auto-negotiation, MR_LP_NP_RX = MR_NP_TX with MR_NP_LOADED; TI: TRM 12.2.1.1.1 lists "CPSGMII Loopback Modes (transmit to receive)", sheets 69/70 name LOOPBACK, MR_NP_LOADED and the registers without their behaviour; check: on the EVM's CPSW9G port 5 (QSGMII board, SerDes up): write MR_ADV_ABILITY 0x0C000518 = 0x1234, MR_NP_TX 0x0C00051C = 0x5678, CONTROL 0x0C000510 = 0x19 (LOOPBACK, MR_NP_LOADED, MR_AN_ENABLE), then read 0x0C000514 (bits 0 and 2 set expected), 0x0C000520 (0x1234) and 0x0C000524 (0x5678) */
static bool cpsw_sgmii_loopback(TIK3CpswState *s, unsigned n)
{
    return s->sgmii[n - 1][SGMII_CONTROL / 4] & SGMII_CTL_LOOPBACK;
}

static uint64_t cpsw_sgmii_read(TIK3CpswState *s, unsigned n, hwaddr off,
                                bool *ok)
{
    uint32_t *r;
    uint64_t val = 0;

    /* the callers pass cpsw_sgmii_index() != 0; GCC can't see that */
    if (n < 1 || n > ARRAY_SIZE(s->sgmii)) {
        *ok = false;
        return 0;
    }
    r = s->sgmii[n - 1];
    if (off == SGMII_IDVER) {
        *ok = true;
        return SGMII_IDVER_VAL;
    }
    if (off == SGMII_STATUS) {
        uint32_t mode = cpsw_port_mode(s, n);
        /* HW-VERIFY(cpsw): CPSGMII STATUS reads LINK (bit 0) and LOCK (bit 4), plus MR_AN_COMPLETE (bit 2) while CONTROL MR_AN_ENABLE is set, as soon as the port's PHY has link in sgmii, qsgmii or usxgmii mode (0 in rgmii and rmii), and MR_LP_ADV_ABILITY reads 0; TI: sheets 70/71 give the CPSGMII fields and reset 0h only, no SERDES or auto-negotiation timing, and name MR_LP_ADV_ABILITY without its contents; check: Linux on the EVM with the quad-port QSGMII board on CPSW9G and a link on port 5: devmem2 0x0C000514 w expects bits 0, 2 and 4 set (15h), and devmem2 0x0C000520 w shows what the partner really sends (the independent test 9g/sgmii/an expects bit 0 and the link bit 15 set, from the SGMII specification; the model reads 0) */
        uint32_t st = SGMII_ST_LINK | SGMII_ST_LOCK |
                      (r[SGMII_CONTROL / 4] & SGMII_CTL_MR_AN_ENABLE ?
                       SGMII_ST_MR_AN_COMPLETE : 0);

        *ok = true;
        if (cpsw_sgmii_loopback(s, n)) {
            /* its own transmitter: link; LOCK the lane's, as below */
            bool lock = s->serdes_lock ?
                        (mode == TI_K3_CPSW_MODE_UNSET ||
                         mode >= TI_K3_CPSW_MODE_SGMII) &&
                        s->serdes_lock(s->serdes_lock_opaque, n) :
                        mode == TI_K3_CPSW_MODE_UNSET ||
                        mode >= TI_K3_CPSW_MODE_SGMII;

            return (st & ~SGMII_ST_LOCK) | (lock ? SGMII_ST_LOCK : 0);
        }
        if (s->serdes_lock) {
            /* RGMII/RMII: no lane; else LOCK is the SerDes lane's PLL */
            if (mode != TI_K3_CPSW_MODE_UNSET &&
                mode < TI_K3_CPSW_MODE_SGMII) {
                return 0;
            }
            if (!s->serdes_lock(s->serdes_lock_opaque, n)) {
                return 0;
            }
            /* HW-VERIFY(cpsw): with the SerDes lane locked CPSGMII STATUS LINK and MR_AN_COMPLETE follow the PHY's link at once, and without lock LINK reads 0 whatever the PHY says; TI: sheet 70 gives the fields only; TI's Enet LLD says "Link indicator is not valid until the lock status bit is asserted" (cpsw_macport.c CpswMacPort_checkSgmiiAutoNegStatus()); check: on the EVM with ETHFW's QSGMII card: unplug port 1's cable and read 0x0C000114: bit 4 set, bit 0 clear; plug it in: bits 0, 2 and 4 set */
            return cpsw_phy_link_is_up(&s->port[n - 1]) ? st : SGMII_ST_LOCK;
        }
        if (mode == TI_K3_CPSW_MODE_UNSET) {
            return st;
        }
        /* SerDes modes: the PHY's link; RGMII/RMII: no lane, no lock */
        return mode >= TI_K3_CPSW_MODE_SGMII &&
               cpsw_phy_link_is_up(&s->port[n - 1]) ? st : 0;
    }
    if (off == SGMII_MR_LP_ADV_ABILITY) {
        *ok = true;
        if (cpsw_sgmii_loopback(s, n)) {
            return r[SGMII_CONTROL / 4] & SGMII_CTL_MR_AN_ENABLE ?
                   r[SGMII_MR_ADV_ABILITY / 4] & 0xffff : 0;
        }
        return cpsw_sgmii_lp_ability(s, n);
    }
    if (off == SGMII_MR_LP_NP_RX) {
        /* a next page from the partner: only its own, in loopback */
        *ok = true;
        return cpsw_sgmii_loopback(s, n) &&
               (r[SGMII_CONTROL / 4] & SGMII_CTL_MR_AN_ENABLE) &&
               (r[SGMII_CONTROL / 4] & SGMII_CTL_MR_NP_LOADED) ?
               r[SGMII_MR_NP_TX / 4] & 0xffff : 0;
    }
    if (!cpsw_is_9g(s) && off >= 0x30 && off < 0x3c) {
        *ok = true;
        return r[off / 4];
    }
    *ok = cpsw_table_read(r, cpsw_sgmii_regs, ARRAY_SIZE(cpsw_sgmii_regs),
                          off, &val);
    return val;
}

static bool cpsw_sgmii_write(TIK3CpswState *s, unsigned n, hwaddr off,
                             uint32_t val)
{
    uint32_t *r;

    if (n < 1 || n > ARRAY_SIZE(s->sgmii)) {
        return false;
    }
    r = s->sgmii[n - 1];
    if (off == SGMII_IDVER || off == SGMII_STATUS) {
        return true;
    }
    if (off == SGMII_SOFT_RESET) {
        /* both resets done at once: the block back to reset, bits clear */
        if (val & 3) {
            memset(r, 0, sizeof(s->sgmii[0]));
        }
        return true;
    }
    if (off == SGMII_CONTROL) {
        /* the restart is done at once */
        val &= ~SGMII_CTL_MR_AN_RESTART;
    }
    if (!cpsw_is_9g(s) &&
        cpsw_table_write(r, cpsw_sgmii2_regs, ARRAY_SIZE(cpsw_sgmii2_regs),
                         off, val)) {
        qemu_log_mask(LOG_UNIMP, "%s: SGMII%u 0x%02" HWADDR_PRIx " = 0x%x: "
                      "the SerDes lane configuration is not modelled\n",
                      cpsw_name(s), n, off, val);
        return true;
    }
    return cpsw_table_write(r, cpsw_sgmii_regs, ARRAY_SIZE(cpsw_sgmii_regs),
                            off, val);
}

/* CPSW9G (sheet 70) or CPSW2G (sheet 69): the 9G has more than one port */
static bool cpsw_is_9g(TIK3CpswState *s)
{
    return s->num_ports > 1;
}

/* the PHY's link on port n (1-based) in one of @modes (a bit per mode) */
static bool cpsw_port_link_in(TIK3CpswState *s, unsigned n, uint32_t modes)
{
    return n <= s->num_ports && (modes & (1u << cpsw_port_mode(s, n))) &&
           cpsw_phy_link_is_up(&s->port[n - 1]);
}

/*
 * SS registers whose value follows the ports (sheet 70 l.199-264, sheet
 * 69 l.196). RGMIIn_STATUS: LINK (0), SPEED (2:1, 2 = 1000 Mb/s), FULLDUPLEX
 * (3) for an RGMII port (or one with no mode given) whose PHY has link;
 * the model has no line rates, so 1000 Mb/s full duplex is a model
 * choice. QSGMII_STATUS Qk_RX_SYNC: a port of QSGMII k (ports 4k+1..4k+4,
 * my reading of "QSGMII0/1") is in qsgmii mode (no SerDes: the lane is
 * always in sync). STATUS_XGMII_LINK / STATUS_SGMII_LINK bit k: "Port k+1
 * XGMII/SGMII Link Indicator", a usxgmii / sgmii (2500base-x) port with
 * link. SUBSYSTEM_CONFIG: the constant of sheet 70 l.199 (9 ports, 2
 * GENF, RMII, RGMII, SGMII, QSGMII, XGMII 2).
 */
static bool cpsw_ss_read(TIK3CpswState *s, hwaddr off, uint64_t *val)
{
    uint32_t v = 0;
    const uint32_t rgmii = MODE_BIT(RGMII) | MODE_BIT(UNSET);

    if (off == SS_STATUS) {
        /* SUBSSYSTEM_STATUS: EEE_CLKSTOP_ACK, read-only */
        *val = cpsw_eee_clkstop_ack(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL))
               ? SS_ST_EEE_CLKSTOP_ACK : 0;
        return true;
    }

    if (!cpsw_is_9g(s)) {
        if (off != 0x048) {
            return false;
        }
        /*
         * RGMII_STATUS (sheet 69 l.196): port 1, while the SoC's port
         * mode select (CTRLMMR_MCU_ENET_CTRL / CPSW2_ENET1_CTRL MODE_SEL,
         * TRM SPRUJ52E 12.2.1.2.2.1) picks RGMII: with RMII or a reserved
         * value selected the RGMII receiver takes no in-band status.
         */
        /* HW-VERIFY(cpsw): CPSW2G RGMII_STATUS (SS + 48h) reads 0 while the port's CTRL_MMR MODE_SEL (MCU_ENET_CTRL 0x40F04040 for MCU_CPSW0, CPSW2_ENET1_CTRL 0x00104034 for CPSW1, bits 1:0) is not RGMII (2), and the PHY's in-band status (LINK, SPEED, FULLDUPLEX) once it is; TI: TRM 12.2.1.2.2.1 says only that MODE_SEL selects the RMII or RGMII interface, sheet 69 names RGMII_STATUS as the RGMII in-band status; check: Linux on the EVM with the MCU port up at 1000/full: devmem2 0x46000048 w reads 0xd; devmem2 0x40F04040 w 1 (RMII), read 0x46000048 again (0 expected), write 2 back */
        *val = (!s->rgmii_sel || s->rgmii_sel(s->rgmii_sel_opaque, 1)) &&
               cpsw_port_link_in(s, 1, rgmii) ? 0xd : 0;
        return true;
    }
    if (off == 0x020) {
        v = 0x002f0209;
    } else if (off >= 0x030 && off <= 0x04c) {
        v = cpsw_port_link_in(s, (off - 0x030) / 4 + 1, rgmii) ? 0xd : 0;
    } else if (off == 0x064) {
        for (unsigned n = 1; n <= s->num_ports; n++) {
            if (cpsw_port_mode(s, n) == TI_K3_CPSW_MODE_QSGMII) {
                /* HW-VERIFY(cpsw): CPSW9G QSGMII_STATUS_REG (SS + 64h) Q0_RX_SYNC (bit 0) belongs to ports 1-4 and Q1_RX_SYNC (bit 1) to ports 5-8, and a bit reads 1 whenever one of its ports is configured for QSGMII (no SERDES lock is awaited); TI: sheet 71 names the bits QSGMII0/1 RX sync without saying which ports each QSGMII interface carries; check: Linux on the EVM with the quad-port board (ports 5-8 on SERDES2 QSGMII) and links up: devmem2 0x0C000064 w expects 2 (bit 1 only); 1 would mean the numbering is the other way round */
                v |= 1u << ((n - 1) / 4);
            }
        }
    } else if (off == 0x074 || off == 0x078) {
        uint32_t m = off == 0x074 ? MODE_BIT(USXGMII) :
                     MODE_BIT(SGMII) | MODE_BIT(2500BASEX);

        for (unsigned k = 0; k < 2; k++) {
            v |= cpsw_port_link_in(s, k + 1, m) ? 1u << k : 0;
        }
    } else {
        return false;
    }
    *val = v;
    return true;
}

/*
 * CPSW9G PCSR, the USXGMII PCS (sheet 70 l.422-475, 0x2100-0x212c; one
 * instance in TI's sheet, its "_j" formula not given). A stub: the
 * registers keep TI's resets and write masks; RX_STATUS RX_BLOCK_LOCK
 * (30) reads set while port 1 or 2 is in USXGMII mode with link (my
 * reading: the lane locks when the link is up; no SerDes is modelled),
 * RX_HI_BER and the error counts read 0, the R/WC TX_FAULT, FEC_CNT and
 * ERROR_FIFO never set (no line errors). Test patterns (PRBS9/31, test
 * data, scrambler bypass, loopbacks) and FEC are not modelled: logged
 * under -d unimp when enabled.
 */
#define CPSW_PCSR_BASE          0x02100
#define CPSW_PCSR_SIZE          0x30

static const uint32_t cpsw_pcsr_wmask[TI_K3_CPSW_PCSR_WORDS] = {
    0x1ff, 0, 0x1ff, 0, 0xffffffff, 0x3ffffff, 0xffffffff, 0x3ffffff,
    0x3, 0x3, 0, 0,
};

static uint32_t cpsw_pcsr_read(TIK3CpswState *s, hwaddr off)
{
    if (off == 0x0c) {
        return cpsw_port_link_in(s, 1, MODE_BIT(USXGMII)) ||
               cpsw_port_link_in(s, 2, MODE_BIT(USXGMII)) ? 1u << 30 : 0;
    }
    return s->pcsr[off / 4];
}

static void cpsw_pcsr_write(TIK3CpswState *s, hwaddr off, uint32_t val)
{
    static const uint32_t unimp[TI_K3_CPSW_PCSR_WORDS] = {
        [0] = 0xff, [2] = 0x1e0, [8] = 0x1,
    };

    val &= cpsw_pcsr_wmask[off / 4];
    if (val & unimp[off / 4] & ~s->pcsr[off / 4]) {
        qemu_log_mask(LOG_UNIMP, "%s: PCSR 0x%" HWADDR_PRIx " = 0x%x: test "
                      "patterns, loopback and FEC are not modelled\n",
                      cpsw_name(s), CPSW_PCSR_BASE + off, val);
    }
    s->pcsr[off / 4] = val;
}

/* INTD (sheet 69 l.324-350): STATUS has the three sources' levels */
static uint32_t cpsw_intd_status(TIK3CpswState *s)
{
    return (s->cpts_level ? INTD_EVNT : 0) | (cpsw_mdio_pending(s) ? INTD_MDIO : 0) |
           (cpsw_stat_pending(s) ? INTD_STAT : 0);
}

static bool cpsw_intd_read(TIK3CpswState *s, hwaddr off, uint64_t *val)
{
    switch (off) {
    case INTD_REVISION:
        *val = INTD_REVISION_VAL;
        return true;
    case INTD_EOI:
        *val = s->intd_eoi;
        return true;
    case INTD_INTR_VECTOR:
    case INTD_INTR_VECTOR_PULSE:
        /* HW-VERIFY(cpsw): CPSW INTD INTR_VECTOR_REG (and INTR_VECTOR_REG_OUT_PULSE) reads the bit number of the lowest enabled pending source (0 EVNT, 1 MDIO, 2 STAT) and 0 when none is pending; TI: sheets 70/71 list the INTD registers and fields only, the TRM has no text on the vector value; check: U-Boot on the EVM, MCU_CPSW0 with MDIO enabled: mw.l 0x46001100 2 (INTD enable MDIO), mw.l 0x46000F28 1 (USER_INT_MASK_SET), mw.l 0x46000F80 0x80400000, then md.l 0x46001014 1: 1 means the model is right, another value means the encoding differs; clear with mw.l 0x46000F20 1 and mw.l 0x46001300 2 */
        /* model reading: the lowest enabled pending source's number */
        {
            uint32_t p = cpsw_intd_status(s) & s->intd_enable;

            *val = p ? ctz32(p) : 0;
        }
        return true;
    case INTD_ENABLE:
    case INTD_ENABLE_CLR:
        *val = s->intd_enable;
        return true;
    case INTD_STATUS:
        *val = cpsw_intd_status(s);
        return true;
    }
    return false;
}

static bool cpsw_intd_write(TIK3CpswState *s, hwaddr off, uint32_t val)
{
    switch (off) {
    case INTD_REVISION:
    case INTD_INTR_VECTOR:
    case INTD_INTR_VECTOR_PULSE:
    case INTD_STATUS:
        return true;
    case INTD_EOI:
        s->intd_eoi = val & 0xff;
        return true;
    case INTD_ENABLE:
        s->intd_enable |= val & 7;
        return true;
    case INTD_ENABLE_CLR:
        s->intd_enable &= ~(val & 7);
        return true;
    }
    return false;
}

/*
 * MAC_STATUS EXT_FULLDUPLEX (3) and EXT_GIG (4) (sheets 69/70 PN_MAC_STATUS:
 * "External Fullduplex", "External GIG mode"): the duplex and gigabit
 * inputs the MAC takes in EXT_EN mode ("CTL_EN", TRM SPRUJ52E
 * 12.2.2.3.6.10.9.3: link, duplex and speed from the PHY's in-band
 * status). Model: with EXT_EN set they show the PHY's in-band duplex and
 * speed (1000 Mb/s or more) while it has link; else 0.
 */
static uint32_t cpsw_mac_status_ext(TIK3CpswState *s, unsigned pn)
{
    unsigned speed;
    bool full;

    if (!(cpsw_pn(s, pn)[PN_MAC_CONTROL / 4] & MAC_CTL_EXT_EN) ||
        !cpsw_phy_inband(&s->port[pn - 1], &speed, &full)) {
        return 0;
    }
    return (full ? 1u << 3 : 0) | (speed >= 1000 ? 1u << 4 : 0);
}

static uint64_t cpsw_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3CpswState *s = opaque;
    uint64_t val = 0;
    bool ok = false;
    unsigned pn = cpsw_pn_index(s, addr);

    if (addr < CPSW_SS_BASE + 0x100) {
        if (addr == SS_IDVER) {
            val = s->nuss_idver;
            ok = true;
        } else {
            ok = cpsw_ss_read(s, addr, &val) ||
                 cpsw_table_read(s->ss, cpsw_ss_regs,
                                 ARRAY_SIZE(cpsw_ss_regs), addr, &val) ||
                 (cpsw_is_9g(s) &&
                  cpsw_table_read(s->ss, cpsw_ss9_regs,
                                  ARRAY_SIZE(cpsw_ss9_regs), addr, &val));
        }
    } else if (cpsw_sgmii_index(s, addr)) {
        val = cpsw_sgmii_read(s, cpsw_sgmii_index(s, addr),
                              addr & (CPSW_SGMII_STRIDE - 1), &ok);
    } else if (addr >= CPSW_MDIO_BASE &&
               addr < CPSW_MDIO_BASE + CPSW_MDIO_SIZE) {
        val = cpsw_mdio_read(s, addr - CPSW_MDIO_BASE, &ok);
    } else if (addr >= CPSW_INTD_BASE &&
               addr < CPSW_INTD_BASE + CPSW_INTD_SIZE) {
        ok = cpsw_intd_read(s, addr - CPSW_INTD_BASE, &val);
    } else if (cpsw_is_9g(s) && addr >= CPSW_PCSR_BASE &&
               addr < CPSW_PCSR_BASE + CPSW_PCSR_SIZE) {
        val = cpsw_pcsr_read(s, addr - CPSW_PCSR_BASE);
        ok = true;
    } else if (addr >= CPSW_NU_BASE && addr < CPSW_NU_BASE + 0x1000) {
        if (addr == CPSW_NU_BASE + NU_ID_VER) {
            val = s->nu_idver;
            ok = true;
        } else {
            ok = cpsw_table_read(s->nu, cpsw_nu_regs,
                                 ARRAY_SIZE(cpsw_nu_regs),
                                 addr - CPSW_NU_BASE, &val);
        }
    } else if (addr >= CPSW_P0_BASE && addr < CPSW_P0_BASE + 0x1000) {
        ok = cpsw_table_read(s->p0, cpsw_p0_regs, ARRAY_SIZE(cpsw_p0_regs),
                             addr - CPSW_P0_BASE, &val);
        if (addr - CPSW_P0_BASE == PN_EEE_STATUS) {
            val = cpsw_eee_status(s, 0);
        } else if (addr - CPSW_P0_BASE == PN_FIFO_STATUS) {
            /*
             * TX_PRI_ACTIVE: the switch priority of the frame waiting
             * in the host port's transmit FIFO for a free descriptor
             * (the model's only frame held there; others go at once)
             */
            /* HW-VERIFY(cpsw): CPSW_P0_FIFO_STATUS_REG TX_PRI_ACTIVE (7:0) has the bit of the switch priority (P0 TX_PRI_MAP of the header priority) of a frame from an Ethernet port that waits for the host port (no free descriptor on its flow) and reads 0 once the host takes it; TI: sheets 69/70 name the field "Port 0 FIFO Status" (the Ethernet ports' one "Transmit FIFO Priority Active"), no text says what sets it; check: on the EVM with MCU_CPSW0 linked, stop Linux taking packets (ip link set eth0 down after starting a ping flood from the peer, RX_ERROR_HANDLING 1 on the flows) and read devmem2 0x46021050 w: bit 0 set (priority 0 traffic with the reset maps), 0 once the interface is up and the queue drained */
            val = s->rx_blocked ? 1u << s->rx_pri : 0;
        }
    } else if (pn) {
        ok = cpsw_table_read(cpsw_pn(s, pn), cpsw_pn_regs,
                             ARRAY_SIZE(cpsw_pn_regs),
                             (addr - CPSW_PN_BASE) & 0xfff, &val);
        if (((addr - CPSW_PN_BASE) & 0xfff) == PN_IET_STATUS) {
            val = cpsw_iet_status(s, pn);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) == PN_EEE_STATUS) {
            val = cpsw_eee_status(s, pn);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) == PN_FIFO_STATUS) {
            val = cpsw_fifo_status(s, pn);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) == PN_MAC_STATUS) {
            val |= cpsw_mac_status_ext(s, pn);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) == PN_BLK_CNT) {
            /* TX_BLK_CNT (12:8): the blocks held frames take (14.1) */
            val = (val & ~0x1f00u) |
                  MIN(cpsw_tx_blks_used(s, pn), 0x1fu) << 8;
        } else if (((addr - CPSW_PN_BASE) & 0xfff) == PN_MAC_RX_PAUSETIMER &&
                   (s->rx_fc_on & (1u << (pn - 1)))) {
            val = cpsw_rx_fc_left(s, pn);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) >= PN_MAC_RXN_PAUSETIMER &&
                   ((addr - CPSW_PN_BASE) & 0xfff) <
                   PN_MAC_RXN_PAUSETIMER + 0x20 &&
                   (s->rx_pfc_on[pn - 1] &
                    (1u << ((((addr - CPSW_PN_BASE) & 0xfff) -
                             PN_MAC_RXN_PAUSETIMER) / 4)))) {
            val = cpsw_rx_fc_left_from(s, pn, s->rx_pfc_start[pn - 1][
                (((addr - CPSW_PN_BASE) & 0xfff) - PN_MAC_RXN_PAUSETIMER) / 4]);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) == PN_MAC_TX_PAUSETIMER) {
            val = cpsw_pause_left(s, pn, CPSW_PAUSE_ALL);
        } else if (((addr - CPSW_PN_BASE) & 0xfff) >= PN_MAC_TXN_PAUSETIMER &&
                   ((addr - CPSW_PN_BASE) & 0xfff) <
                   PN_MAC_TXN_PAUSETIMER + 0x20) {
            val = cpsw_pause_left(s, pn, (((addr - CPSW_PN_BASE) & 0xfff) -
                                          PN_MAC_TXN_PAUSETIMER) / 4);
        }
    } else if (addr >= CPSW_EST_FETCH_BASE &&
               addr < CPSW_EST_FETCH_BASE + 0x200 * (hwaddr)s->num_ports) {
        hwaddr o = addr - CPSW_EST_FETCH_BASE;

        val = s->est_fetch[o / 0x200][(o & 0x1ff) / 4];
        ok = true;
    } else if (addr >= CPSW_STATS_BASE &&
               addr < CPSW_STATS_BASE + 0x200 * (hwaddr)(s->num_ports + 1)) {
        hwaddr o = addr - CPSW_STATS_BASE;

        val = s->stats[o / 0x200][(o & 0x1ff) / 4];
        ok = true;
    } else if (addr >= CPSW_CPTS_BASE &&
               addr < CPSW_CPTS_BASE + CPSW_CPTS_SIZE) {
        val = cpts_read(s, addr - CPSW_CPTS_BASE, &ok);
    } else if (addr >= CPSW_ALE_BASE && addr < CPSW_ALE_BASE + CPSW_ALE_SIZE) {
        uint32_t v;

        ok = ti_k3_cpsw_ale_read(&s->ale, addr - CPSW_ALE_BASE, &v);
        val = v;
    }
    if (!ok) {
        cpsw_log_unimp(s, addr, false, 0);
        val = 0;
    }
    trace_ti_k3_cpsw_read(cpsw_name(s), addr, val);
    return val;
}

static void cpsw_pn_write(TIK3CpswState *s, unsigned pn, hwaddr off,
                          uint32_t val, bool *ok)
{
    uint32_t *r = cpsw_pn(s, pn);

    if (off == PN_MAC_SOFT_RESET) {
        if (val & 1) {
            /* the MAC (SL) registers back to reset; done at once */
            r[PN_MAC_CONTROL / 4] = 0;
            r[0x33c / 4] = 0;
            r[0x3a0 / 4] = 0;
            r[0x3a4 / 4] = 0xc;
            memset(s->pause_until[pn - 1], 0, sizeof(s->pause_until[0]));
            s->rx_fc_on &= ~(1u << (pn - 1));       /* the MAC's state */
            s->rx_pfc_on[pn - 1] = 0;
            s->rx_pfc_host[pn - 1] = 0;
            cpsw_rx_fc_arm(s);
            cpsw_est_run(s);
        }
        *ok = true;
        return;
    }
    if (off == PN_MAC_TX_PAUSETIMER ||
        (off >= PN_MAC_TXN_PAUSETIMER && off < PN_MAC_TXN_PAUSETIMER + 0x20)) {
        /* HW-VERIFY(cpsw): a write to CPSW_PN_MAC_TX_PAUSETIMER_REG (or TXN_PAUSETIMER_REG_j) loads that transmit pause timer with the value in quanta, as a received pause frame would, and a read gives the quanta left (0 while TX_FLOW_EN is clear); TI: sheets 69/70 give the field as R/W "TX Pause Timer Value" and the TRM no rule for a write; check: on MCU_CPSW0 with MAC_CONTROL FULLDUPLEX|TX_FLOW_EN|GMII_EN|GIG write 0xFFFF to 0x46022370 and read it back twice: a falling value and no frames out for about 33 ms means the model is right */
        cpsw_pause_load(s, pn, off == PN_MAC_TX_PAUSETIMER ? CPSW_PAUSE_ALL :
                        (off - PN_MAC_TXN_PAUSETIMER) / 4, val & 0xffff);
        cpsw_est_run(s);
        *ok = true;
        return;
    }
    if (off == PN_MAC_CONTROL && !(val & MAC_CTL_TX_FLOW_EN)) {
        /* "If TX_FLOW_EN is cleared, the pause-timer will immediately expire" */
        memset(s->pause_until[pn - 1], 0, sizeof(s->pause_until[0]));
    }
    if (off == PN_MAC_CONTROL && !(val & MAC_CTL_RX_FLOW_EN)) {
        /* RX_FLOW_EN 0: pause time to 0h, as a pause frame of count 0 */
        cpsw_rx_fc_release(s, pn);
    }
    if (off == PN_PRI_CTL_REG) {
        /* "when PFC flow control is disabled": cancelled (12.2.2.3.6.13.2) */
        cpsw_rx_pfc_release(s, pn, (uint8_t)~(val >> 16));
    }
    if (off == PN_IET_CONTROL && (r[off / 4] & IET_CTL_LINKFAIL) &&
        !(val & IET_CTL_LINKFAIL)) {
        /* the verify starts now (TRM 12.2.1.2.6.7.1 step 4) */
        s->iet_verify_ns[pn - 1] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    *ok = cpsw_table_write(r, cpsw_pn_regs, ARRAY_SIZE(cpsw_pn_regs), off,
                           val);
    cpsw_pfc_update(s);     /* thresholds, RX_FLOW_EN, RX_FLOW_PRI */
    if (off == PN_CONTROL) {
        cpsw_est_sync(s);
    } else if (off == PN_EST_CONTROL || off == PN_MAC_CONTROL ||
               off == PN_TX_PRI_MAP) {
        cpsw_est_run(s);
    } else if ((off == PN_MAX_BLKS || off == PN_PRI_CTL_REG) && s->udmap) {
        /* host threads waiting for TX_HOST_BLKS_REM may go now */
        timer_mod_anticipate(s->rate_timer,
                             qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    }
    if (off == PN_MAC_CONTROL && cpsw_is_9g(s) && pn <= 2) {
        /*
         * XGIG (8), XGMII_EN (13), EXT_EN_XGIG (25): ETH_MAC_0/1 only
         * (sheet 70 l.497: their mask 0x03ffbdff, ports 3-8 0x01ff9cff)
         */
        r[off / 4] = (r[off / 4] & ~0x02002100u) | (val & 0x02002100u);
    }
    if (off == 0x3ac && cpsw_is_9g(s)) {
        /*
         * INTERVLAN_OPX_POINTER (sheet 70 l.508): 5 bits on ETH_MAC_0/1,
         * 4 on ETH_MAC_2-7
         */
        r[off / 4] = val & (pn <= 2 ? 0x1f : 0xf);
    }
    /*
     * The InterVLAN locations: A-D read and write the location POINTER
     * selects (sheets 70/71 POINTER: "points to the InterVLAN location
     * that will be read/written by accesses to Enet_Pn_InterVLANx_A/B")
     */
    if (off == 0x3ac) {
        memcpy(&r[0x3b0 / 4],
               &s->intervlan[pn - 1][4 * (r[off / 4] % TI_K3_CPSW_IVLAN_LOCS)],
               4 * sizeof(uint32_t));
    } else if (off >= 0x3b0 && off <= 0x3bc) {
        s->intervlan[pn - 1][4 * (r[0x3ac / 4] % TI_K3_CPSW_IVLAN_LOCS) +
                             (off - 0x3b0) / 4] = r[off / 4];
    }
}

static void cpsw_write(void *opaque, hwaddr addr, uint64_t val64,
                       unsigned size)
{
    TIK3CpswState *s = opaque;
    uint32_t val = val64;
    bool ok = false;
    unsigned pn = cpsw_pn_index(s, addr);

    trace_ti_k3_cpsw_write(cpsw_name(s), addr, val);
    if (addr < CPSW_SS_BASE + 0x100) {
        uint64_t dummy;
        bool eee_was = cpsw_eee_on(s);

        ok = addr == SS_IDVER || cpsw_ss_read(s, addr, &dummy) ||
             cpsw_table_write(s->ss, cpsw_ss_regs, ARRAY_SIZE(cpsw_ss_regs),
                              addr, val) ||
             (cpsw_is_9g(s) &&
              cpsw_table_write(s->ss, cpsw_ss9_regs,
                               ARRAY_SIZE(cpsw_ss9_regs), addr, val));
        if (addr == 0x010 && cpsw_is_9g(s)) {
            /* SGMII_NON_FIBER_MODE, 8 bits on the 9G (sheet 70 l.190) */
            s->ss[0x010 / 4] = val & 0xff;
        }
        if (addr == SS_CONTROL) {
            cpsw_eee_sync(s, eee_was);
        }
    } else if (cpsw_sgmii_index(s, addr)) {
        ok = cpsw_sgmii_write(s, cpsw_sgmii_index(s, addr),
                              addr & (CPSW_SGMII_STRIDE - 1), val);
    } else if (addr >= CPSW_MDIO_BASE &&
               addr < CPSW_MDIO_BASE + CPSW_MDIO_SIZE) {
        ok = cpsw_mdio_write(s, addr - CPSW_MDIO_BASE, val);
    } else if (addr >= CPSW_INTD_BASE &&
               addr < CPSW_INTD_BASE + CPSW_INTD_SIZE) {
        ok = cpsw_intd_write(s, addr - CPSW_INTD_BASE, val);
    } else if (cpsw_is_9g(s) && addr >= CPSW_PCSR_BASE &&
               addr < CPSW_PCSR_BASE + CPSW_PCSR_SIZE) {
        cpsw_pcsr_write(s, addr - CPSW_PCSR_BASE, val);
        ok = true;
    } else if (addr >= CPSW_NU_BASE && addr < CPSW_NU_BASE + 0x1000) {
        ok = addr == CPSW_NU_BASE + NU_ID_VER ||
             cpsw_table_write(s->nu, cpsw_nu_regs, ARRAY_SIZE(cpsw_nu_regs),
                              addr - CPSW_NU_BASE, val);
        if (addr == CPSW_NU_BASE + NU_CONTROL && cpsw_is_9g(s)) {
            /* bit 12 writable on the 9G too (sheet 70: 0x8007ffff) */
            s->nu[NU_CONTROL / 4] = val & 0x8007ffff;
        }
        if (addr == CPSW_NU_BASE + NU_CONTROL) {
            cpsw_est_sync(s);
        }
        if (addr == CPSW_NU_BASE + NU_STAT_PORT_EN) {
            cpsw_stat_update_irq(s);
        }
        if (addr >= CPSW_NU_BASE + NU_TX_G_OFLOW_THRESH_SET &&
            addr < CPSW_NU_BASE + NU_TX_G_BUF_THRESH_CLR + 8) {
            cpsw_pfc_update(s);         /* 12.2.2.3.6.14.2, .14.4 */
        }
        if ((addr == CPSW_NU_BASE + NU_SOFT_IDLE ||
             addr == CPSW_NU_BASE + 0x010) && !cpsw_soft_idle(s)) {
            s->soft_idle_release = true;
            qemu_bh_schedule(s->bh);
        }
    } else if (addr >= CPSW_P0_BASE && addr < CPSW_P0_BASE + 0x1000) {
        ok = cpsw_table_write(s->p0, cpsw_p0_regs, ARRAY_SIZE(cpsw_p0_regs),
                              addr - CPSW_P0_BASE, val);
        if ((addr - CPSW_P0_BASE == P0_RX_PKTS_PRI ||
             addr - CPSW_P0_BASE == P0_RX_GAP) && s->udmap) {
            /* host threads waiting for RX_PKTS_PRI may go now */
            timer_mod_anticipate(s->rate_timer,
                                 qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
    } else if (addr >= CPSW_EST_FETCH_BASE &&
               addr < CPSW_EST_FETCH_BASE + 0x200 * (hwaddr)s->num_ports) {
        hwaddr o = addr - CPSW_EST_FETCH_BASE;

        s->est_fetch[o / 0x200][(o & 0x1ff) / 4] = val & CPSW_EST_FETCH_MASK;
        ok = true;
        cpsw_est_run(s);
    } else if (pn) {
        cpsw_pn_write(s, pn, (addr - CPSW_PN_BASE) & 0xfff, val, &ok);
        if (ok && ((addr - CPSW_PN_BASE) & 0xfff) == PN_MAC_CONTROL) {
            cpsw_check_mode(s, pn, cpsw_pn(s, pn)[PN_MAC_CONTROL / 4]);
            /* frames may flow now */
            qemu_flush_queued_packets(qemu_get_queue(s->port[pn - 1].nic));
        }
    } else if (addr >= CPSW_STATS_BASE &&
               addr < CPSW_STATS_BASE + 0x200 * (hwaddr)(s->num_ports + 1)) {
        hwaddr o = addr - CPSW_STATS_BASE;

        cpsw_stat_write(s, o / 0x200, (o & 0x1ff) / 4, val);
        ok = true;
    } else if (addr >= CPSW_CPTS_BASE &&
               addr < CPSW_CPTS_BASE + CPSW_CPTS_SIZE) {
        ok = cpts_write(s, addr - CPSW_CPTS_BASE, val);
    } else if (addr >= CPSW_ALE_BASE && addr < CPSW_ALE_BASE + CPSW_ALE_SIZE) {
        s->ale.now_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        ok = ti_k3_cpsw_ale_write(&s->ale, addr - CPSW_ALE_BASE, val);
        if (addr - CPSW_ALE_BASE == TI_K3_ALE_AGING_CTRL) {
            cpsw_age_arm(s);
        }
    }
    if (!ok) {
        cpsw_log_unimp(s, addr, true, val);
    }
}

/*
 * 64-bit accesses are split into two 32-bit ones, as the A72's 64-bit
 * reads reach the 32-bit registers on the SoC: TI's Linux 11.02.18
 * am65_cpts_suspend() copies GENF/ESTF with memcpy_fromio (8-byte reads),
 * called from am65_cpsw_nuss_suspend on every suspend (s2idle too).
 */
static const MemoryRegionOps cpsw_ops = {
    .read = cpsw_read,
    .write = cpsw_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

/* ---- QOM ---- */

static void ti_k3_cpsw_reset_hold(Object *obj, ResetType type)
{
    TIK3CpswState *s = TI_K3_CPSW(obj);

    cpsw_eee_ack_off(s);            /* REQ is the LPSC's level */

    if (s->age_timer) {
        timer_del(s->age_timer);
    }
    memset(s->ss, 0, sizeof(s->ss));
    memset(s->sgmii, 0, sizeof(s->sgmii));
    s->mode_logged = 0;
    memset(s->nu, 0, sizeof(s->nu));
    memset(s->p0, 0, sizeof(s->p0));
    memset(s->pn, 0, sizeof(s->pn));
    if (s->est_timer) {
        timer_del(s->est_timer);
    }
    if (s->rate_timer) {
        timer_del(s->rate_timer);
    }
    memset(s->rate_next, 0, sizeof(s->rate_next));
    if (s->rx_fc_timer) {
        timer_del(s->rx_fc_timer);
    }
    s->rx_fc_on = 0;
    memset(s->rx_fc_start, 0, sizeof(s->rx_fc_start));
    memset(s->rx_pfc_on, 0, sizeof(s->rx_pfc_on));
    memset(s->rx_pfc_start, 0, sizeof(s->rx_pfc_start));
    memset(s->rx_pfc_host, 0, sizeof(s->rx_pfc_host));
    memset(s->pfc_rule, 0, sizeof(s->pfc_rule));
    memset(s->pfc_oflow, 0, sizeof(s->pfc_oflow));
    memset(s->pfc_gport, 0, sizeof(s->pfc_gport));
    memset(s->pfc_dst_from, 0, sizeof(s->pfc_dst_from));
    s->pfc_total = 0;
    if (s->pfc_timer) {
        timer_del(s->pfc_timer);
    }
    cpsw_est_flush_all(s);
    cpsw_pace_reset(s);
    memset(s->est_fetch, 0, sizeof(s->est_fetch));
    memset(s->intervlan, 0, sizeof(s->intervlan));
    memset(s->est_cycle_start, 0, sizeof(s->est_cycle_start));
    memset(s->est_ts_seq, 0, sizeof(s->est_ts_seq));
    memset(s->est_ts_cycle, 0, sizeof(s->est_ts_cycle));
    for (unsigned i = 0; i < TI_K3_CPSW_MAX_PORTS; i++) {
        s->port[i].rx_ts_done = false;
        s->port[i].rx_held_flow = -1;
    }
    memset(s->est_cycle_ns, 0, sizeof(s->est_cycle_ns));
    memset(s->est_cs, 0, sizeof(s->est_cs));
    memset(s->iet_verify_ns, 0, sizeof(s->iet_verify_ns));
    memset(s->pause_until, 0, sizeof(s->pause_until));
    memset(s->eee_idle_ns, 0, sizeof(s->eee_idle_ns));
    memset(s->eee_wake_ns, 0, sizeof(s->eee_wake_ns));
    s->est_active = 0;
    s->est_started = 0;
    s->est_bufact = 0;
    memset(s->stats, 0, sizeof(s->stats));
    cpsw_reset_regs(s->ss, cpsw_ss_regs, ARRAY_SIZE(cpsw_ss_regs));
    cpsw_reset_regs(s->nu, cpsw_nu_regs, ARRAY_SIZE(cpsw_nu_regs));
    cpsw_reset_regs(s->p0, cpsw_p0_regs, ARRAY_SIZE(cpsw_p0_regs));
    if (cpsw_is_9g(s)) {
        cpsw_reset_regs(s->ss, cpsw_ss9_regs, ARRAY_SIZE(cpsw_ss9_regs));
        s->ss[0x010 / 4] = 0xff;        /* sheet 70 l.190 */
    }
    for (unsigned i = 0; i < s->num_ports; i++) {
        cpsw_reset_regs(s->pn[i], cpsw_pn_regs, ARRAY_SIZE(cpsw_pn_regs));
        if (cpsw_is_9g(s)) {
            /*
             * MAC_PORT_CONFIG (sheet 70, the 9G's "071-70" csv rows 223A8h
             * + 1000h k): 310h on ETH_MAC_0/1 (IET, XGMII, 16 InterVLAN
             * routes), 208h on ETH_MAC_2-7 (IET, 8 routes)
             */
            s->pn[i][0x3a8 / 4] = i < 2 ? 0x310 : 0x208;
        }
        cpsw_phy_reset(&s->port[i]);
    }
    ti_k3_cpsw_ale_reset(&s->ale);

    s->mdio_control = MDIO_CTL_RESET & MDIO_CTL_WMASK;
    s->mdio_alive = 0;
    s->mdio_poll = 0;
    s->mdio_poll_en = 0xffffffff;
    s->mdio_claus45 = 0;
    memset(s->mdio_user_addr, 0, sizeof(s->mdio_user_addr));
    memset(s->mdio_user_access, 0, sizeof(s->mdio_user_access));
    memset(s->mdio_user_phy_sel, 0, sizeof(s->mdio_user_phy_sel));
    s->mdio_user_int_raw = 0;
    s->mdio_user_int_mask = 0;
    s->mdio_link_int_raw = 0;
    s->mdio_link_int_mask = 0;
    s->mdio_link_seen = 0;
    s->mdio_alive_seen = 0;
    s->mdio_manual_if = 0;
    cpsw_mdio_bb_reset(s);
    memset(s->mdio_bb_c45_addr, 0, sizeof(s->mdio_bb_c45_addr));
    s->intd_enable = 0;
    s->intd_eoi = 0;
    memset(s->stat_high, 0, sizeof(s->stat_high));
    memset(s->pcsr, 0, sizeof(s->pcsr));
    s->pcsr[0] = 0x100;     /* PCSR_TX_CTL TX_DATAPATH_EN (sheet 70 l.422) */

    s->rx_blocked = false;
    s->rx_pri = 0;
    s->rx_space = false;
    s->rx_teardown = false;
    s->rx_sending = false;
}

static void ti_k3_cpsw_reset_exit(Object *obj, ResetType type)
{
    TIK3CpswState *s = TI_K3_CPSW(obj);

    qemu_set_irq(s->irq_stat, 0);
    cpsw_mdio_update_irq(s);
}

static void ti_k3_cpsw_init(Object *obj)
{
    TIK3CpswState *s = TI_K3_CPSW(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->mmio, obj, &cpsw_ops, s, "ti-k3-cpsw",
                          TI_K3_CPSW_MMIO_SIZE);
    sysbus_init_mmio(sbd, &s->mmio);
    /* debug, for qtests: teardowns answered late (see cpsw_bh) */
    object_property_add_uint32_ptr(obj, "x-rx-tdown-deferred",
                                   &s->rx_tdown_deferred,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "x-fwd-held", &s->fwd_held_count,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "x-est-held", &s->est_held_count,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "x-pace-tx-queued",
                                   &s->pace_tx_queued, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "x-pace-tx-stalls",
                                   &s->pace_tx_stalls, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "x-pace-rx-waits",
                                   &s->pace_rx_waits, OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "x-pace-drops", &s->pace_drops,
                                   OBJ_PROP_FLAG_READ);
    sysbus_init_irq(sbd, &s->irq_stat);
    sysbus_init_irq(sbd, &s->irq_mdio);
    sysbus_init_irq(sbd, &s->irq_cpts);
    qdev_init_gpio_in_named(DEVICE(obj), cpsw_emususp_in, "emususp", 1);
    qdev_init_gpio_in_named(DEVICE(obj), cpsw_eee_clkstop_req_in,
                            "eee-clkstop-req", 1);
    qdev_init_gpio_in_named(DEVICE(obj), cpsw_eee_phy_rx_lpi_in,
                            "phy-rx-lpi", TI_K3_CPSW_MAX_PORTS);
    qdev_init_gpio_out_named(DEVICE(obj), &s->eee_clkstop_wakeup_irq,
                             "eee-clkstop-wakeup", 1);
    s->eee_phy_rx_lpi = (1u << TI_K3_CPSW_MAX_PORTS) - 1;
    for (unsigned i = 0; i < TI_K3_CPSW_MAX_PORTS; i++) {
        object_initialize_child(obj, "phy[*]", &s->port[i].phy,
                                TYPE_TI_DP83867);
    }
    /* the CPTS: its properties as cpts-*, its inputs and outputs passed */
    object_initialize_child(obj, "cpts", &s->cpts, TYPE_TI_K3_CPTS);
    /* CPSW2G's (sheet 69): IDVER 4E8A010B, no TS_CONFIG */
    qdev_prop_set_uint32(DEVICE(&s->cpts), "idver", 0x4e8a010b);
    object_property_add_alias(obj, "cpts-idver", OBJECT(&s->cpts), "idver");
    object_property_add_alias(obj, "cpts-ts-config", OBJECT(&s->cpts),
                              "ts-config");
    object_property_add_alias(obj, "cpts-num-genf", OBJECT(&s->cpts),
                              "num-genf");
    object_property_add_alias(obj, "cpts-num-estf", OBJECT(&s->cpts),
                              "num-estf");
    object_property_add_alias(obj, "cpts-fifo-depth", OBJECT(&s->cpts),
                              "fifo-depth");
    object_property_add_alias(obj, "cpts-genf-clr", OBJECT(&s->cpts),
                              "genf-clr");
    object_property_add_alias(obj, "cpts-rclk-hz", OBJECT(&s->cpts),
                              "rclk-hz");
    qdev_alias_clock(DEVICE(&s->cpts), "rclk", DEVICE(obj), "cpts-rclk");
}

#define CPSW_PHY_ARRAYS(X) \
    X(phy_ids, "phy-ids") X(phy_pma_ids, "phy-pma-ids") \
    X(phy_pcs_ids, "phy-pcs-ids") X(phy_an_ids, "phy-an-ids") \
    X(phy_speeds, "phy-speeds") X(phy_half, "phy-half-duplex") \
    X(phy_masters, "phy-masters") X(port_modes, "port-modes")

static bool cpsw_check_phy_arrays(TIK3CpswState *s, Error **errp)
{
#define CPSW_CHECK_ARRAY(f, name) \
    if (s->num_##f && s->num_##f != s->num_ports) { \
        error_setg(errp, name " needs one entry per port (%u)", \
                   s->num_ports); \
        return false; \
    }
    CPSW_PHY_ARRAYS(CPSW_CHECK_ARRAY)
#undef CPSW_CHECK_ARRAY
    return true;
}

/* port i's PHY setting from array f, 0 (the default) when not given */
#define CPSW_PHY_SETTING(s, f, i) ((s)->num_##f ? (s)->f[i] : 0)

static bool cpsw_realize_generic_phy(TIK3CpswState *s, unsigned i,
                                     Error **errp)
{
    DeviceState *d;

    object_initialize_child(OBJECT(s), "generic-phy[*]", &s->port[i].gphy,
                            TYPE_GENERIC_PHY);
    d = DEVICE(&s->port[i].gphy);
    qdev_prop_set_uint32(d, "variant",
                         s->port[i].phy_type - TI_K3_CPSW_PHY_GENERIC);
    qdev_prop_set_uint32(d, "phy-id", CPSW_PHY_SETTING(s, phy_ids, i));
    qdev_prop_set_uint32(d, "pma-id", CPSW_PHY_SETTING(s, phy_pma_ids, i));
    qdev_prop_set_uint32(d, "pcs-id", CPSW_PHY_SETTING(s, phy_pcs_ids, i));
    qdev_prop_set_uint32(d, "an-id", CPSW_PHY_SETTING(s, phy_an_ids, i));
    qdev_prop_set_uint32(d, "speed", CPSW_PHY_SETTING(s, phy_speeds, i));
    qdev_prop_set_bit(d, "half-duplex", CPSW_PHY_SETTING(s, phy_half, i));
    qdev_prop_set_bit(d, "master", CPSW_PHY_SETTING(s, phy_masters, i));
    if (!qdev_realize(d, NULL, errp)) {
        error_prepend(errp, "port %u: ", i + 1);
        return false;
    }
    return true;
}

static void ti_k3_cpsw_realize(DeviceState *dev, Error **errp)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    if (s->num_ports < 1 || s->num_ports > TI_K3_CPSW_MAX_PORTS) {
        error_setg(errp, "num-ports must be 1 to %d", TI_K3_CPSW_MAX_PORTS);
        return;
    }
    if (s->ale_entries < 1 || s->ale_entries > TI_K3_ALE_MAX_ENTRIES) {
        error_setg(errp, "ale-entries must be 1 to %d",
                   TI_K3_ALE_MAX_ENTRIES);
        return;
    }
    if (!(s->psil_tx_base & TI_K3_PSIL_DST_THREAD) ||
        (s->psil_rx_thread & TI_K3_PSIL_DST_THREAD)) {
        error_setg(errp, "psil-tx-base must be a destination thread "
                   "(bit 15) and psil-rx-thread a source thread");
        return;
    }
    if (s->num_phy_addrs && s->num_phy_addrs != s->num_ports) {
        error_setg(errp, "phy-addrs needs one entry per port (%u)",
                   s->num_ports);
        return;
    }
    if (s->num_phy_types && s->num_phy_types != s->num_ports) {
        error_setg(errp, "phy-types needs one entry per port (%u)",
                   s->num_ports);
        return;
    }
    if (!cpsw_check_phy_arrays(s, errp)) {
        return;
    }
    for (unsigned i = 0; i < s->num_ports; i++) {
        uint32_t a = s->num_phy_addrs ? s->phy_addrs[i] : s->phy_addr + i;
        uint32_t t = s->num_phy_types ? s->phy_types[i] :
                     TI_K3_CPSW_PHY_DP83867;

        s->port[i].phy_mdio = a < 32 ? a : -1;
        if (t >= TI_K3_CPSW_PHY_NTYPES) {
            error_setg(errp, "phy-types[%u]: %u is not a PHY type (0 "
                       "DP83867, 1 VSC8514, 2 base-t, 3 base-t1, "
                       "4 c45-multigig, 5 none, 6 rtl9010, 7 c45-multig-t1, "
                       "8 mvq324x)",
                       i, t);
            return;
        }
        if (t == TI_K3_CPSW_PHY_NONE) {
            s->port[i].phy_mdio = -1;
        }
        for (unsigned j = 0; j < i && s->port[i].phy_mdio >= 0; j++) {
            if (s->port[j].phy_mdio == s->port[i].phy_mdio) {
                error_setg(errp, "ports %u and %u: both PHYs at MDIO "
                           "address %d", j + 1, i + 1, s->port[i].phy_mdio);
                return;
            }
        }
        s->port[i].phy_type = t;
        if (CPSW_PHY_SETTING(s, port_modes, i) >= TI_K3_CPSW_MODE_NUM) {
            error_setg(errp, "port-modes[%u]: %u is not a mode (0 unset, "
                       "1 rgmii, 2 rmii, 3 sgmii, 4 qsgmii, 5 usxgmii, "
                       "6 2500base-x)", i,
                       s->port_modes[i]);
            return;
        }
        /* only USXGMII carries more than 1 Gb/s (Linux's phylink limits) */
        if (t == TI_K3_CPSW_PHY_NONE && s->num_port_modes &&
            s->port_modes[i] != TI_K3_CPSW_MODE_USXGMII &&
            s->port_modes[i] != TI_K3_CPSW_MODE_2500BASEX &&
            CPSW_PHY_SETTING(s, phy_speeds, i) > 1000) {
            error_setg(errp, "port %u: a fixed link at %u Mb/s needs port "
                       "mode usxgmii, not %s", i + 1, s->phy_speeds[i],
                       cpsw_mode_name[s->port_modes[i]]);
            return;
        }
        if (t == TI_K3_CPSW_PHY_VSC8514) {
            /* the package's PHYs sit at base + 0-3 (vsc8584_get_base_addr) */
            object_initialize_child(OBJECT(dev), "vsc8514[*]",
                                    &s->port[i].vsc, TYPE_VSC8514);
            qdev_prop_set_uint8(DEVICE(&s->port[i].vsc), "port",
                                s->port[i].phy_mdio & 3);
            if (!qdev_realize(DEVICE(&s->port[i].vsc), NULL, errp)) {
                return;
            }
        } else if (t >= TI_K3_CPSW_PHY_GENERIC &&
                   !cpsw_realize_generic_phy(s, i, errp)) {
            return;
        }
    }
    /* every PHY is realized; ports beyond num-ports leave theirs unused */
    for (unsigned i = 0; i < TI_K3_CPSW_MAX_PORTS; i++) {
        if (!qdev_realize(DEVICE(&s->port[i].phy), NULL, errp)) {
            return;
        }
    }
    s->name = object_get_canonical_path(OBJECT(dev));
    ti_k3_cpsw_ale_init(&s->ale, s->ale_entries, s->num_ports + 1,
                        s->num_ports == 1, s->ale_mod_ver,
                        s->ale_status_reset);
    s->unimp_logged = bitmap_new(TI_K3_CPSW_MMIO_SIZE / 4);
    s->bh = qemu_bh_new_guarded(cpsw_bh, s, &dev->mem_reentrancy_guard);
    s->age_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpsw_age_timer, s);
    s->est_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpsw_est_timer, s);
    s->rate_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpsw_rate_timer, s);
    s->rx_fc_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpsw_rx_fc_timer, s);
    s->pfc_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpsw_pfc_timer, s);
    s->pace_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpsw_pace_timer, s);

    for (unsigned i = 0; i < s->num_ports; i++) {
        TIK3CpswPort *p = &s->port[i];

        p->cpsw = s;
        p->num = i + 1;
        p->rx_held_flow = -1;
        qemu_macaddr_default_if_unset(&p->conf.macaddr);
        p->nic = qemu_new_nic(&cpsw_net_info, &p->conf,
                              object_get_typename(OBJECT(dev)), dev->id,
                              &dev->mem_reentrancy_guard, p);
        /* short frames unpadded: runts under 33 bytes are dropped */
        qemu_get_queue(p->nic)->do_not_pad = true;
        qemu_format_nic_info_str(qemu_get_queue(p->nic), p->conf.macaddr.a);
        cpsw_update_link(p);
    }

    if (!sysbus_realize(SYS_BUS_DEVICE(&s->cpts), errp)) {
        return;
    }
    ti_k3_cpts_set_estf_hook(&s->cpts, cpsw_estf_cycle, s);
    sysbus_connect_irq(SYS_BUS_DEVICE(&s->cpts), 0,
                       qemu_allocate_irq(cpts_irq_handler, s, 0));
    qdev_pass_gpios(DEVICE(&s->cpts), dev, "hw-ts-push");
    qdev_pass_gpios(DEVICE(&s->cpts), dev, "genf");
    qdev_pass_gpios(DEVICE(&s->cpts), dev, "estf");
    qdev_pass_gpios(DEVICE(&s->cpts), dev, "ts-comp");
    qdev_pass_gpios(DEVICE(&s->cpts), dev, "ts-sync");

    if (!s->udmap) {
        qemu_log_mask(LOG_UNIMP, "%s: no UDMAP linked: no packet path, "
                      "TX threads 0x%04x.. and RX thread 0x%04x unpaired\n",
                      cpsw_name(s), s->psil_tx_base, s->psil_rx_thread);
        return;
    }
    if (!ti_k3_udmap_psil_register(s->udmap, s->psil_tx_base,
                                   TI_K3_CPSW_TX_THREADS, &cpsw_psil_ops, s) ||
        !ti_k3_udmap_psil_register(s->udmap, s->psil_rx_thread, 1,
                                   &cpsw_psil_ops, s)) {
        error_setg(errp, "cannot register PSI-L threads 0x%04x+8 and 0x%04x "
                   "with the UDMAP", s->psil_tx_base, s->psil_rx_thread);
        return;
    }
}

static void ti_k3_cpsw_unrealize(DeviceState *dev)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    for (unsigned i = 0; i < s->num_ports; i++) {
        if (s->port[i].nic) {
            qemu_del_nic(s->port[i].nic);
        }
    }
    qemu_bh_delete(s->bh);
    timer_free(s->age_timer);
    timer_free(s->est_timer);
    timer_free(s->rate_timer);
    timer_free(s->rx_fc_timer);
    timer_free(s->pfc_timer);
    cpsw_est_flush_all(s);
    cpsw_pace_reset(s);
    timer_free(s->pace_timer);
    g_free(s->unimp_logged);
    g_free(s->name);
}

static int ti_k3_cpsw_post_load(void *opaque, int version_id)
{
    TIK3CpswState *s = opaque;

    for (unsigned i = 0; i < s->num_ports; i++) {
        cpsw_update_link(&s->port[i]);
    }
    /*
     * a space callback, a deferred teardown or a held frame not yet run
     * by the BH (the forwarding state is not migrated: only a loadvm in
     * the same process can find it set)
     */
    if (s->rx_space || s->rx_teardown || s->fwd_held || s->fwd_count) {
        qemu_bh_schedule(s->bh);
    }
    if (!cpsw_soft_idle(s)) {
        /* frames held by a SOFT_IDLE cleared before the save may wait */
        s->soft_idle_release = true;
        qemu_bh_schedule(s->bh);
    }
    if (s->mdio_bb_state > MDIO_BB_WRITE || s->mdio_bb_count > 32) {
        return -EINVAL;
    }
    cpsw_stat_recompute(s);
    cpsw_mdio_update_irq(s);
    return 0;
}

static const VMStateDescription vmstate_ti_k3_cpsw_ale = {
    .name = "ti-k3-cpsw-ale",
    /* 3: the table has 1024 entries (CPSW9G, TRM SPRUJ52E 12.2.2.1.1) */
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, TIK3CpswAle),
        VMSTATE_UINT32(ctrl2, TIK3CpswAle),
        VMSTATE_UINT32(prescale, TIK3CpswAle),
        VMSTATE_UINT32(aging_ctrl, TIK3CpswAle),
        VMSTATE_UINT32(nxt_hdr, TIK3CpswAle),
        VMSTATE_UINT32(tblctl, TIK3CpswAle),
        VMSTATE_UINT32_ARRAY(tblw, TIK3CpswAle, TI_K3_ALE_ENTRY_WORDS),
        VMSTATE_UINT32_ARRAY(portctl, TIK3CpswAle, TI_K3_ALE_MAX_PORTS),
        VMSTATE_UINT32(uvlan_member, TIK3CpswAle),
        VMSTATE_UINT32(uvlan_urcast, TIK3CpswAle),
        VMSTATE_UINT32(uvlan_rmcast, TIK3CpswAle),
        VMSTATE_UINT32(uvlan_untag, TIK3CpswAle),
        VMSTATE_UINT32(oam_lb_ctrl, TIK3CpswAle),
        VMSTATE_UINT32_ARRAY(msk_mux, TIK3CpswAle, TI_K3_ALE_MSK_MUX_NUM),
        VMSTATE_UINT32(egressop, TIK3CpswAle),
        VMSTATE_UINT32(thread_def, TIK3CpswAle),
        VMSTATE_UINT32(thread_ctl, TIK3CpswAle),
        VMSTATE_UINT32(thread_val, TIK3CpswAle),
        VMSTATE_UINT32_ARRAY(pol_regs, TIK3CpswAle, TI_K3_ALE_POL_WORDS),
        VMSTATE_UINT32(pol_tblctl, TIK3CpswAle),
        VMSTATE_UINT32(pol_ctl, TIK3CpswAle),
        VMSTATE_UINT32(pol_test_ctl, TIK3CpswAle),
        VMSTATE_UINT32(pol_hit, TIK3CpswAle),
        VMSTATE_UINT32_2DARRAY(policer, TIK3CpswAle, TI_K3_ALE_MAX_POLICERS,
                               TI_K3_ALE_POL_WORDS),
        VMSTATE_UINT32_2DARRAY(table, TIK3CpswAle, TI_K3_ALE_MAX_ENTRIES,
                               TI_K3_ALE_ENTRY_WORDS),
        VMSTATE_END_OF_LIST()
    }
};

/*
 * EST and IET state. Frames held for an EST gate are not migrated (they
 * are dropped on the destination; a model limit).
 */
static const VMStateDescription vmstate_ti_k3_cpsw_pol = {
    .name = "ti-k3-cpsw/policer",
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(ale.pol_thread, TIK3CpswState,
                             TI_K3_ALE_MAX_POLICERS),
        VMSTATE_UINT32_ARRAY(ale.pol_hits, TIK3CpswState,
                             TI_K3_ALE_MAX_POLICERS),
        VMSTATE_INT64_ARRAY(ale.pol_pir, TIK3CpswState,
                            TI_K3_ALE_MAX_POLICERS),
        VMSTATE_INT64_ARRAY(ale.pol_cir, TIK3CpswState,
                            TI_K3_ALE_MAX_POLICERS),
        VMSTATE_INT64_ARRAY(ale.pol_time, TIK3CpswState,
                            TI_K3_ALE_MAX_POLICERS),
        VMSTATE_UINT32(ale.pol_yellow, TIK3CpswState),
        /* version 2: EGRESSOP per classifier, the rate limit counters */
        VMSTATE_UINT32_ARRAY_V(ale.pol_egress, TIK3CpswState,
                               TI_K3_ALE_MAX_POLICERS, 2),
        VMSTATE_UINT64_V(ale.rl_pulse, TIK3CpswState, 2),
        VMSTATE_UINT8_ARRAY_V(ale.rl_bc, TIK3CpswState,
                              TI_K3_ALE_MAX_PORTS, 2),
        VMSTATE_UINT8_ARRAY_V(ale.rl_mc, TIK3CpswState,
                              TI_K3_ALE_MAX_PORTS, 2),
        VMSTATE_UINT32_2DARRAY_V(intervlan, TIK3CpswState,
                                 TI_K3_CPSW_MAX_PORTS,
                                 TI_K3_CPSW_IVLAN_LOCS * 4, 2),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_ti_k3_cpsw_est = {
    .name = "ti-k3-cpsw/est",
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(est_fetch, TIK3CpswState,
                               TI_K3_CPSW_MAX_PORTS,
                               TI_K3_CPSW_EST_FETCH_WORDS),
        VMSTATE_INT64_ARRAY(est_cycle_start, TIK3CpswState,
                            TI_K3_CPSW_MAX_PORTS),
        VMSTATE_UINT64_ARRAY(est_cycle_ns, TIK3CpswState,
                             TI_K3_CPSW_MAX_PORTS),
        VMSTATE_INT64_ARRAY(est_cs, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_UINT32(est_active, TIK3CpswState),
        VMSTATE_UINT32(est_started, TIK3CpswState),
        VMSTATE_UINT32(est_bufact, TIK3CpswState),
        VMSTATE_UINT8_ARRAY(est_ts_seq, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_INT64_ARRAY(est_ts_cycle, TIK3CpswState,
                            TI_K3_CPSW_MAX_PORTS),
        VMSTATE_INT64_ARRAY(iet_verify_ns, TIK3CpswState,
                            TI_K3_CPSW_MAX_PORTS),
        VMSTATE_TIMER_PTR(est_timer, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/* The transmit pause timers (added 2026-12-01) */
static const VMStateDescription vmstate_ti_k3_cpsw_pause = {
    .name = "ti-k3-cpsw/pause",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_2DARRAY(pause_until, TIK3CpswState, TI_K3_CPSW_MAX_PORTS, 9,
                        0, vmstate_info_int64, int64_t),
        VMSTATE_END_OF_LIST()
    }
};

/* Energy Efficient Ethernet's counts (added 2026-12-01), while EEE_EN */
static bool cpsw_eee_needed(void *opaque)
{
    return cpsw_eee_on(opaque);
}

static const VMStateDescription vmstate_ti_k3_cpsw_eee = {
    .name = "ti-k3-cpsw/eee",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_eee_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_INT64_ARRAY(eee_idle_ns, TIK3CpswState,
                            TI_K3_CPSW_MAX_PORTS + 1),
        VMSTATE_INT64_ARRAY(eee_wake_ns, TIK3CpswState,
                            TI_K3_CPSW_MAX_PORTS + 1),
        VMSTATE_END_OF_LIST()
    }
};

/* The rate limiters' next times (added 2026-12-01), once one has run */
static bool cpsw_rate_needed(void *opaque)
{
    TIK3CpswState *s = opaque;

    for (unsigned p = 0; p <= TI_K3_CPSW_MAX_PORTS; p++) {
        for (unsigned j = 0; j < 8; j++) {
            if (s->rate_next[p][j]) {
                return true;
            }
        }
    }
    return false;
}

static const VMStateDescription vmstate_ti_k3_cpsw_rate = {
    .name = "ti-k3-cpsw/rate",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_rate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_2DARRAY(rate_next, TIK3CpswState, TI_K3_CPSW_MAX_PORTS + 1,
                        8, 0, vmstate_info_int64, int64_t),
        VMSTATE_TIMER_PTR(rate_timer, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/* The host port's waiting frame (added 2026-12-01): its priority */
static bool cpsw_rx_pri_needed(void *opaque)
{
    return ((TIK3CpswState *)opaque)->rx_blocked;
}

static const VMStateDescription vmstate_ti_k3_cpsw_rx_pri = {
    .name = "ti-k3-cpsw/rx-pri",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_rx_pri_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(rx_pri, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/* Receive flow control (added 2026-12-01), while a pause request is out */
static bool cpsw_rx_fc_needed(void *opaque)
{
    return ((TIK3CpswState *)opaque)->rx_fc_on;
}

static const VMStateDescription vmstate_ti_k3_cpsw_rx_fc = {
    .name = "ti-k3-cpsw/rx-fc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_rx_fc_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(rx_fc_on, TIK3CpswState),
        VMSTATE_INT64_ARRAY(rx_fc_start, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_TIMER_PTR(rx_fc_timer, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/* Receive PFC (added 2026-12-01), while a PFC request is out */
static bool cpsw_rx_pfc_needed(void *opaque)
{
    TIK3CpswState *s = opaque;

    return !buffer_is_zero(s->rx_pfc_on, sizeof(s->rx_pfc_on));
}

static const VMStateDescription vmstate_ti_k3_cpsw_rx_pfc = {
    .name = "ti-k3-cpsw/rx-pfc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_rx_pfc_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(rx_pfc_on, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_2DARRAY(rx_pfc_start, TIK3CpswState, TI_K3_CPSW_MAX_PORTS, 8,
                        0, vmstate_info_int64, int64_t),
        VMSTATE_END_OF_LIST()
    }
};

/* PFC trigger rules (added 2026-12-02), while one holds a priority */
static bool cpsw_pfc_rules_needed(void *opaque)
{
    TIK3CpswState *s = opaque;

    return s->pfc_total ||
           !buffer_is_zero(s->rx_pfc_host, sizeof(s->rx_pfc_host)) ||
           !buffer_is_zero(s->pfc_rule, sizeof(s->pfc_rule)) ||
           !buffer_is_zero(s->pfc_oflow, sizeof(s->pfc_oflow)) ||
           !buffer_is_zero(s->pfc_gport, sizeof(s->pfc_gport)) ||
           !buffer_is_zero(s->pfc_dst_from, sizeof(s->pfc_dst_from));
}

static const VMStateDescription vmstate_ti_k3_cpsw_pfc_rules = {
    .name = "ti-k3-cpsw/pfc-rules",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_pfc_rules_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(rx_pfc_host, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_UINT8_ARRAY(pfc_rule, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_UINT8_ARRAY(pfc_oflow, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_UINT8_ARRAY(pfc_gport, TIK3CpswState, TI_K3_CPSW_MAX_PORTS),
        VMSTATE_UINT8(pfc_total, TIK3CpswState),
        VMSTATE_2DARRAY(pfc_dst_from, TIK3CpswState, TI_K3_CPSW_MAX_PORTS, 8,
                        0, vmstate_info_uint16, uint16_t),
        VMSTATE_TIMER_PTR(pfc_timer, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/* the EMUSUSP input's level, while high (added 2026-12-01) */
static bool cpsw_emususp_needed(void *opaque)
{
    return ((TIK3CpswState *)opaque)->emususp;
}

/* EEE_CLKSTOP_REQ's level and ACK, while REQ is high (added 2026-12-04) */
static bool cpsw_eee_clkstop_needed(void *opaque)
{
    return ((TIK3CpswState *)opaque)->eee_clkstop_req;
}

static const VMStateDescription vmstate_ti_k3_cpsw_eee_clkstop = {
    .name = "ti-k3-cpsw/eee-clkstop",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_eee_clkstop_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(eee_clkstop_req, TIK3CpswState),
        VMSTATE_BOOL(eee_clkstop_ack, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/* A PHY out of receive LPI, or EEE_CLKSTOP_WAKEUP (added 2026-12-04) */
static bool cpsw_eee_phy_rx_needed(void *opaque)
{
    TIK3CpswState *s = opaque;

    return s->eee_phy_rx_lpi != (1u << TI_K3_CPSW_MAX_PORTS) - 1 ||
           s->eee_clkstop_wakeup;
}

static const VMStateDescription vmstate_ti_k3_cpsw_eee_phy_rx = {
    .name = "ti-k3-cpsw/eee-phy-rx",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_eee_phy_rx_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(eee_phy_rx_lpi, TIK3CpswState),
        VMSTATE_BOOL(eee_clkstop_wakeup, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_ti_k3_cpsw_emususp = {
    .name = "ti-k3-cpsw/emususp",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = cpsw_emususp_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(emususp, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    }
};

/*
 * The MDIO interrupt and manual mode state, INTD, the ALE's FAST_LUT and
 * STAT_DIAG and the 9G's PCSR (added 2026-11-29; STAT_PEND's stat_high is
 * derived in post_load)
 */
static const VMStateDescription vmstate_ti_k3_cpsw_mdio = {
    .name = "ti-k3-cpsw/mdio",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mdio_user_int_raw, TIK3CpswState),
        VMSTATE_UINT32(mdio_user_int_mask, TIK3CpswState),
        VMSTATE_UINT32(mdio_link_int_raw, TIK3CpswState),
        VMSTATE_UINT32(mdio_link_int_mask, TIK3CpswState),
        VMSTATE_UINT32(mdio_link_seen, TIK3CpswState),
        VMSTATE_UINT32(mdio_alive_seen, TIK3CpswState),
        VMSTATE_UINT32(mdio_manual_if, TIK3CpswState),
        VMSTATE_UINT32(mdio_bb_state, TIK3CpswState),
        VMSTATE_UINT32(mdio_bb_count, TIK3CpswState),
        VMSTATE_UINT32(mdio_bb_hdr, TIK3CpswState),
        VMSTATE_UINT32(mdio_bb_data, TIK3CpswState),
        VMSTATE_UINT32(mdio_bb_ack, TIK3CpswState),
        VMSTATE_UINT32(mdio_bb_out, TIK3CpswState),
        VMSTATE_UINT16_2DARRAY(mdio_bb_c45_addr, TIK3CpswState, 32, 32),
        VMSTATE_UINT32(intd_enable, TIK3CpswState),
        VMSTATE_UINT32(intd_eoi, TIK3CpswState),
        VMSTATE_UINT32(ale.fast_lut, TIK3CpswState),
        VMSTATE_UINT32(ale.stat_diag, TIK3CpswState),
        VMSTATE_UINT32_ARRAY(pcsr, TIK3CpswState, TI_K3_CPSW_PCSR_WORDS),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_ti_k3_cpsw = {
    .name = "ti-k3-cpsw",
    /* 5: the CPTS is the ti-k3-cpts child (its own vmstate), not fields here */
    .version_id = 5,
    .minimum_version_id = 5,
    .post_load = ti_k3_cpsw_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT(ale, TIK3CpswState, 2, vmstate_ti_k3_cpsw_ale,
                       TIK3CpswAle),
        VMSTATE_UINT32_ARRAY(ss, TIK3CpswState, TI_K3_CPSW_SS_WORDS),
        VMSTATE_UINT32_2DARRAY(sgmii, TIK3CpswState, TI_K3_CPSW_MAX_PORTS,
                               TI_K3_CPSW_SGMII_WORDS),
        VMSTATE_UINT32_ARRAY(nu, TIK3CpswState, TI_K3_CPSW_NU_WORDS),
        VMSTATE_UINT32_ARRAY(p0, TIK3CpswState, TI_K3_CPSW_PORT_WORDS),
        VMSTATE_UINT32_2DARRAY(pn, TIK3CpswState, TI_K3_CPSW_MAX_PORTS,
                               TI_K3_CPSW_PORT_WORDS),
        VMSTATE_UINT32_2DARRAY(stats, TIK3CpswState, TI_K3_CPSW_MAX_PORTS + 1,
                               TI_K3_CPSW_STAT_WORDS),
        VMSTATE_UINT32(mdio_control, TIK3CpswState),
        VMSTATE_UINT32(mdio_alive, TIK3CpswState),
        VMSTATE_UINT32(mdio_poll, TIK3CpswState),
        VMSTATE_UINT32(mdio_poll_en, TIK3CpswState),
        VMSTATE_UINT32(mdio_claus45, TIK3CpswState),
        VMSTATE_UINT32_ARRAY(mdio_user_addr, TIK3CpswState, 2),
        VMSTATE_UINT32_ARRAY(mdio_user_access, TIK3CpswState,
                             TI_K3_CPSW_MDIO_USERS),
        VMSTATE_UINT32_ARRAY(mdio_user_phy_sel, TIK3CpswState,
                             TI_K3_CPSW_MDIO_USERS),
        VMSTATE_BOOL(rx_blocked, TIK3CpswState),
        VMSTATE_BOOL(rx_space, TIK3CpswState),
        VMSTATE_BOOL(rx_teardown, TIK3CpswState),
        VMSTATE_TIMER_PTR(age_timer, TIK3CpswState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_cpsw_rx_pri,
        &vmstate_ti_k3_cpsw_est,
        &vmstate_ti_k3_cpsw_pol,
        &vmstate_ti_k3_cpsw_mdio,
        &vmstate_ti_k3_cpsw_pause,
        &vmstate_ti_k3_cpsw_eee,
        &vmstate_ti_k3_cpsw_rate,
        &vmstate_ti_k3_cpsw_rx_fc,
        &vmstate_ti_k3_cpsw_rx_pfc,
        &vmstate_ti_k3_cpsw_pfc_rules,
        &vmstate_ti_k3_cpsw_emususp,
        &vmstate_ti_k3_cpsw_eee_clkstop,
        &vmstate_ti_k3_cpsw_eee_phy_rx,
        NULL
    },
};

void ti_k3_cpsw_set_serdes_lock(DeviceState *dev,
                                bool (*fn)(void *opaque, unsigned port),
                                void *opaque)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    assert(!dev->realized);
    s->serdes_lock = fn;
    s->serdes_lock_opaque = opaque;
}

void ti_k3_cpsw_set_rgmii_sel(DeviceState *dev,
                              bool (*fn)(void *opaque, unsigned port),
                              void *opaque)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    assert(!dev->realized);
    s->rgmii_sel = fn;
    s->rgmii_sel_opaque = opaque;
}

void ti_k3_cpsw_set_ecc_aggr(DeviceState *dev, TIK3SafetyState *agg)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);

    s->ecc_aggr = agg;
    ti_k3_ecc_aggr_set_inject(agg, cpsw_ecc_inject, s);
}

void ti_k3_cpsw_set_port_nic(DeviceState *dev, unsigned port, NICInfo *nd)
{
    TIK3CpswState *s = TI_K3_CPSW(dev);
    TIK3CpswPort *p;

    assert(!dev->realized && port >= 1 && port <= TI_K3_CPSW_MAX_PORTS);
    if (port == 1) {
        qdev_set_nic_properties(dev, nd);
        return;
    }
    /* ports 2-8 have no qdev NIC properties: what they would set */
    p = &s->port[port - 1];
    p->conf.macaddr = nd->macaddr;
    if (nd->netdev) {
        p->conf.peers.ncs[0] = nd->netdev;
        p->conf.peers.queues = 1;
    }
    nd->instantiated = true;
}

static const Property ti_k3_cpsw_properties[] = {
    DEFINE_PROP_UINT32("num-ports", TIK3CpswState, num_ports, 1),
    /*
     * The largest frame (with FCS) the instance takes whatever RX_MAXLEN
     * says: the machine sets 2024 on MCU_CPSW0 (TRM 12.2.1.1.1 "Maximum
     * frame size of 2024 bytes", 12.2.1.1.2: 9600 not supported); 0 for
     * none (cpsw_rx_maxlen()).
     */
    DEFINE_PROP_UINT32("max-frame", TIK3CpswState, max_frame, 0),
    DEFINE_PROP_UINT32("psil-tx-base", TIK3CpswState, psil_tx_base, 0xc640),
    /*
     * Linux's bus_freq, the CPPI clock: the machine sets the MCU CPSW's
     * 333 MHz (TRM Table 5-35, MCU_SYSCLK0 / 3); the default 200 MHz stays
     * for main CPSW1 and CPSW9G (MAIN_PLL_1 HSDIV1, no rate in the TRM).
     */
    /* HW-VERIFY(cpsw): the ALE's clock (CPPI_ICLK: the unit of ALE_AGING_TIMER, ALE_PRESCALE and the policer increments) is 200 MHz on main CPSW1 and CPSW9G and 333.33 MHz on MCU_CPSW0; TI: TRM Table 5-35 gives MCU_CPSW0 CPPI_ICLK as MCU_SYSCLK0 / 3 (333 MHz) and CPSW9G's as MAIN_PLL_1 HSDIVOUT1 with no rate; 200 MHz is the bus_freq TI Linux was seen to use on the model; check: Linux on the EVM: the rate of the CPSW fck in /sys/kernel/debug/clk/clk_summary (or k3conf dump clock for the CPSW0 device), or time it: with ALE_AGING_CTRL (0x0C03E014) = 2000 (a pass every 2000 x 1 000 000 clocks = 10 s at 200 MHz) a learned entry of a station that went silent must disappear after 10 to 20 s */
    DEFINE_PROP_UINT64("ale-clock-hz", TIK3CpswState, ale_clock_hz,
                       200000000),
    DEFINE_PROP_UINT32("psil-rx-thread", TIK3CpswState, psil_rx_thread,
                       0x4640),
    DEFINE_PROP_UINT32("ale-entries", TIK3CpswState, ale_entries, 64),
    DEFINE_PROP_UINT32("nuss-idver", TIK3CpswState, nuss_idver, 0x6ba02102),
    DEFINE_PROP_UINT32("nu-idver", TIK3CpswState, nu_idver, 0x6ba82102),
    DEFINE_PROP_UINT32("ale-mod-ver", TIK3CpswState, ale_mod_ver, 0x00293904),
    DEFINE_PROP_UINT32("ale-status", TIK3CpswState, ale_status_reset,
                       0x00000140),
    DEFINE_PROP_UINT32("phy-addr", TIK3CpswState, phy_addr, 0),
    DEFINE_PROP_ARRAY("phy-addrs", TIK3CpswState, num_phy_addrs, phy_addrs,
                      qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("phy-types", TIK3CpswState, num_phy_types, phy_types,
                      qdev_prop_uint32, uint32_t),
#define CPSW_PROP_ARRAY(f, name) \
    DEFINE_PROP_ARRAY(name, TIK3CpswState, num_##f, f, qdev_prop_uint32, \
                      uint32_t),
    CPSW_PHY_ARRAYS(CPSW_PROP_ARRAY)
#undef CPSW_PROP_ARRAY
    DEFINE_PROP_LINK("udmap", TIK3CpswState, udmap, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
    DEFINE_NIC_PROPERTIES(TIK3CpswState, port[0].conf),
    DEFINE_PROP_BOOL("iet-partner", TIK3CpswState, iet_partner, true),
    DEFINE_PROP_BOOL("line-rate", TIK3CpswState, line_rate, false),
    /*
     * A netdev frame under 60 bytes is an undersized frame on the wire
     * (its FCS after it, no padding) rather than one the link partner
     * padded; off, the default, keeps peers that send unpadded frames
     * (slirp, tap) working.
     */
    DEFINE_PROP_BOOL("rx-short-frames", TIK3CpswState, rx_short_frames,
                     false),
    /*
     * On: every frame from a netdev ends in its FCS, which the port
     * checks, so a test can send CRC errored frames and fragments (TRM
     * 12.2.2.3.6.1.17); its frames are not padded ("rx-short-frames").
     * Off, the default: netdev frames come without an FCS.
     */
    DEFINE_PROP_BOOL("rx-with-fcs", TIK3CpswState, rx_with_fcs, false),
};

static void ti_k3_cpsw_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = ti_k3_cpsw_realize;
    dc->unrealize = ti_k3_cpsw_unrealize;
    dc->vmsd = &vmstate_ti_k3_cpsw;
    dc->desc = "TI K3 CPSW NUSS Ethernet switch";
    rc->phases.hold = ti_k3_cpsw_reset_hold;
    rc->phases.exit = ti_k3_cpsw_reset_exit;
    device_class_set_props(dc, ti_k3_cpsw_properties);
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
    /* Fixed SoC wiring (PSI-L threads, UDMAP link). */
    dc->user_creatable = false;
}

static const TypeInfo ti_k3_cpsw_types[] = {
    {
        .name = TYPE_TI_K3_CPSW,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3CpswState),
        .instance_init = ti_k3_cpsw_init,
        .class_init = ti_k3_cpsw_class_init,
    },
};

DEFINE_TYPES(ti_k3_cpsw_types)
