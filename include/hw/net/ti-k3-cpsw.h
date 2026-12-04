/*
 * TI K3 CPSW NUSS Ethernet switch (CPSW2G, CPSW9G): MDIO, CPSW_NU with
 * its ports, statistics, ALE and CPTS, packets over PSI-L
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/ti-k3-cpsw.c for the sources and the limits.
 */

#ifndef HW_NET_TI_K3_CPSW_H
#define HW_NET_TI_K3_CPSW_H

#include "hw/core/sysbus.h"
#include "net/net.h"
#include "hw/net/ti-k3-cpsw-ale.h"
#include "hw/net/ti-dp83867.h"
#include "hw/net/vsc8514.h"
#include "hw/net/generic-phy.h"
#include "hw/timer/ti-k3-cpts.h"
#include "qom/object.h"

typedef struct TIK3UdmapState TIK3UdmapState;

#define TYPE_TI_K3_CPSW "ti-k3-cpsw"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3CpswState, TI_K3_CPSW)

/* External (MAC) ports at most: CPSW9G. */
#define TI_K3_CPSW_MAX_PORTS        8
/* TX (host to switch) PSI-L destination threads: one per TX channel. */
#define TI_K3_CPSW_TX_THREADS       8
#define TI_K3_CPSW_MMIO_SIZE        0x200000

/* Register blocks kept as words. */
#define TI_K3_CPSW_SS_WORDS         (0x100 / 4)
/* Port n's SGMII block at SS + 0x100 n: IDVER .. DIAG_STATUS (0x48). */
#define TI_K3_CPSW_SGMII_WORDS      (0x4c / 4)
#define TI_K3_CPSW_NU_WORDS         (0x1000 / 4)
#define TI_K3_CPSW_PORT_WORDS       (0x1000 / 4)
#define TI_K3_CPSW_STAT_WORDS       (0x200 / 4)
#define TI_K3_CPSW_PCSR_WORDS       (0x30 / 4)
#define TI_K3_CPSW_MDIO_USERS       2
#define TI_K3_CPSW_IVLAN_LOCS       32  /* POINTER 4:0 (ETH_MAC_0/1) */
#define TI_K3_CPSW_EST_FETCH_WORDS  128 /* per port, TRM 12.2.1.2.6.8.2 */

/* phy-types: which PHY model a port has (phy-addrs places it on MDIO) */
#define TI_K3_CPSW_PHY_DP83867      0
#define TI_K3_CPSW_PHY_VSC8514      1   /* package port = address & 3 */
/* generic-phy variants: TI_K3_CPSW_PHY_GENERIC + GenericPhyVariant */
#define TI_K3_CPSW_PHY_GENERIC      2
#define TI_K3_CPSW_PHY_BASE_T       (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_BASE_T)
#define TI_K3_CPSW_PHY_BASE_T1      (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_BASE_T1)
#define TI_K3_CPSW_PHY_C45_MULTIGIG \
    (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_C45_MULTIGIG)
#define TI_K3_CPSW_PHY_NONE        (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_NONE)
#define TI_K3_CPSW_PHY_RTL9010     (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_RTL9010)
#define TI_K3_CPSW_PHY_C45_MULTIG_T1 \
    (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_C45_MULTIG_T1)
#define TI_K3_CPSW_PHY_MVQ324X    (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_MVQ324X)
#define TI_K3_CPSW_PHY_NTYPES      (TI_K3_CPSW_PHY_GENERIC + GENERIC_PHY_NVARIANTS)

/*
 * port-modes: a port's MAC interface, as the board wires it (Linux's
 * phy-mode). UNSET (no array): no checks, SGMII STATUS reads LINK | LOCK.
 */
#define TI_K3_CPSW_MODE_UNSET       0
#define TI_K3_CPSW_MODE_RGMII       1
#define TI_K3_CPSW_MODE_RMII        2
#define TI_K3_CPSW_MODE_SGMII       3
#define TI_K3_CPSW_MODE_QSGMII      4
#define TI_K3_CPSW_MODE_USXGMII     5
#define TI_K3_CPSW_MODE_2500BASEX   6   /* SGMII lane at 2.5 Gb/s */
#define TI_K3_CPSW_MODE_NUM         7

/*
 * A boot ROM stand-in on the ports' wire (ti_k3_cpsw_set_rom_rx()): while
 * set, every frame a port receives goes to it (port number from 1), none
 * to the switch.
 */
typedef void (*TIK3CpswRomRx)(void *opaque, unsigned port,
                              const uint8_t *buf, size_t size);

typedef struct TIK3CpswPort {
    TIK3CpswState *cpsw;
    unsigned num;               /* port number, 1 .. num-ports */
    NICConf conf;
    NICState *nic;
    TIDP83867State phy;         /* realized for every port */
    VSC8514State vsc;           /* realized only for a VSC8514 port */
    GenericPhyState gphy;       /* realized only for a generic-phy port */
    uint32_t phy_type;          /* TI_K3_CPSW_PHY_* */
    int phy_mdio;               /* the PHY's MDIO address, -1 for none */
    bool rx_ts_done;            /* RX event pushed, frame held for UDMAP */
    int rx_held_flow;           /* that held frame's flow, -1 for none */
} TIK3CpswPort;

struct TIK3CpswState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    qemu_irq irq_stat;          /* STAT_PEND */
    qemu_irq irq_mdio;          /* MDIO_PEND */
    qemu_irq irq_cpts;          /* EVNT_PEND (CPTS) */
    bool cpts_level;            /* EVNT_PEND level, for INTD STATUS */
    QEMUBH *bh;
    QEMUTimer *age_timer;       /* the ALE's automatic ageing */
    uint64_t ale_clock_hz;      /* AGING_TIMER's clock (Linux bus_freq) */

    /* properties */
    uint32_t num_ports;
    uint32_t max_frame;         /* largest frame with FCS; 0: RX_MAXLEN only */
    uint32_t psil_tx_base;
    uint32_t psil_rx_thread;
    uint32_t ale_entries;
    uint32_t nuss_idver;
    uint32_t nu_idver;
    uint32_t ale_mod_ver;
    uint32_t ale_status_reset;
    uint32_t phy_addr;          /* port 1's PHY; port n's is phy-addr + n - 1 */
    uint32_t num_phy_addrs;     /* phy-addrs: one per port, >= 32 none */
    uint32_t *phy_addrs;        /* (overrides phy-addr when given) */
    uint32_t num_phy_types;     /* phy-types: one per port, or none: all */
    uint32_t *phy_types;        /* TI_K3_CPSW_PHY_DP83867 */
    /* generic-phy settings, one per port or none (0: the default) */
    uint32_t num_phy_ids, *phy_ids;             /* phy-ids */
    uint32_t num_phy_pma_ids, *phy_pma_ids;     /* phy-pma-ids */
    uint32_t num_phy_pcs_ids, *phy_pcs_ids;     /* phy-pcs-ids */
    uint32_t num_phy_an_ids, *phy_an_ids;       /* phy-an-ids */
    /*
     * The SoC's SerDes lock for port n (1-based; ti_k3_cpsw_set_serdes_lock()
     * before realize): CPSGMII STATUS LOCK, and LINK only with it. NULL:
     * no SerDes modelled, LOCK follows the PHY's link.
     */
    bool (*serdes_lock)(void *opaque, unsigned port);
    void *serdes_lock_opaque;
    /*
     * The SoC's interface select for port n (1-based;
     * ti_k3_cpsw_set_rgmii_sel() before realize): true while the CTRL_MMR
     * port mode field selects RGMII. NULL: the port-modes property alone.
     */
    bool (*rgmii_sel)(void *opaque, unsigned port);
    void *rgmii_sel_opaque;
    uint32_t num_phy_speeds, *phy_speeds;       /* phy-speeds, Mb/s */
    uint32_t num_phy_half, *phy_half;           /* phy-half-duplex 0/1 */
    uint32_t num_phy_masters, *phy_masters;     /* phy-masters 0/1 */
    uint32_t num_port_modes, *port_modes;       /* TI_K3_CPSW_MODE_* */
    TIK3UdmapState *udmap;

    TIK3CpswPort port[TI_K3_CPSW_MAX_PORTS];
    TIK3CpswAle ale;

    uint32_t ss[TI_K3_CPSW_SS_WORDS];
    uint32_t sgmii[TI_K3_CPSW_MAX_PORTS][TI_K3_CPSW_SGMII_WORDS];
    uint32_t nu[TI_K3_CPSW_NU_WORDS];
    uint32_t p0[TI_K3_CPSW_PORT_WORDS];
    uint32_t pn[TI_K3_CPSW_MAX_PORTS][TI_K3_CPSW_PORT_WORDS];
    uint32_t stats[TI_K3_CPSW_MAX_PORTS + 1][TI_K3_CPSW_STAT_WORDS];
    /*
     * Counters at 0x80000000 or more (or a non-zero 8-bit Tx memory
     * protect error count), a bit per counter: STAT_PEND (TRM SPRUJ52E
     * 12.2.1.2.5.2). Derived from stats, not migrated.
     */
    uint32_t stat_high[TI_K3_CPSW_MAX_PORTS + 1][TI_K3_CPSW_STAT_WORDS / 32];
    /* CPSW9G PCSR (sheet 70 l.422-475, 0x2100-0x212c), kept registers */
    uint32_t pcsr[TI_K3_CPSW_PCSR_WORDS];

    /* MDIO */
    uint32_t mdio_control;
    uint32_t mdio_alive;
    uint32_t mdio_poll;
    uint32_t mdio_poll_en;
    uint32_t mdio_claus45;
    uint32_t mdio_user_addr[2];
    uint32_t mdio_user_access[TI_K3_CPSW_MDIO_USERS];
    uint32_t mdio_user_phy_sel[TI_K3_CPSW_MDIO_USERS];
    uint32_t mdio_user_int_raw;     /* USERINTRAW, a bit per channel */
    uint32_t mdio_user_int_mask;    /* USERINTMASKSET/CLR */
    uint32_t mdio_link_int_raw;     /* LINKINTRAW */
    uint32_t mdio_link_int_mask;    /* LINKINTMASKSET/CLR (bit 0) */
    uint32_t mdio_link_seen;        /* LINK at the last poll */
    uint32_t mdio_alive_seen;       /* ALIVE at the last poll */
    uint32_t mdio_manual_if;        /* MANUAL_IF */
    /*
     * Manual mode (POLL MANUALMODE): the PHYs' side of the bit-banged
     * MDIO frames (cpsw_mdio_bb_clock()). state: MDIO_BB_*; count: bits
     * of the current phase; hdr: the 14 bits ST OP PHYAD REGAD; data: the
     * read data or the write data shifted in; out: bit 1 a PHY drives the
     * line, bit 0 its level; c45_addr: the clause 45 address register
     * of each PHY address's MMDs.
     */
    uint32_t mdio_bb_state;
    uint32_t mdio_bb_count;
    uint32_t mdio_bb_hdr;
    uint32_t mdio_bb_data;
    uint32_t mdio_bb_ack;
    uint32_t mdio_bb_out;
    uint16_t mdio_bb_c45_addr[32][32];
    /* INTD: ENABLE_REG_OUT_PULSE_0 (bit 0 EVNT, 1 MDIO, 2 STAT), EOI */
    uint32_t intd_enable;
    uint32_t intd_eoi;

    /* CPTS (hw/timer/ti-k3-cpts.c), its registers at CPSW_CPTS_BASE */
    TIK3CptsState cpts;

    /* data path */
    bool rx_blocked;            /* the UDMAP said NO_DESC */
    uint8_t rx_pri;             /* the switch priority of that frame */
    bool rx_space;              /* ops->space came: flush in the BH */
    bool rx_teardown;           /* ops->teardown came mid-send: BH answers */
    bool rx_sending;            /* inside our psil_send (not migrated) */
    /*
     * SOFT_IDLE was cleared: the BH lets the frames it held back go (the
     * NICs' queues are flushed, the TX threads kicked). Not migrated:
     * post_load does the same.
     */
    bool soft_idle_release;
    /*
     * The emulation suspend input EMUSUSP (GPIO in "emususp", TRM SPRUJ52E
     * 12.2.2.3.6.17; not wired on the J784S4: no debug suspend modelled).
     */
    bool emususp;
    /*
     * The LPSC's EEE_CLKSTOP_REQ (GPIO in "eee-clkstop-req", TRM SPRUJ52E
     * 12.2.1.2.6.14) and SUBSSYSTEM_STATUS EEE_CLKSTOP_ACK.
     */
    bool eee_clkstop_req;
    bool eee_clkstop_ack;
    /*
     * The Ethernet PHYs' receive LPI indication (GPIO in "phy-rx-lpi",
     * bit p - 1 for port p; 1 at start, TI's EEE_STATUS RX_LPI reset) and
     * EEE_CLKSTOP_WAKEUP (GPIO out "eee-clkstop-wakeup").
     */
    uint32_t eee_phy_rx_lpi;
    bool eee_clkstop_wakeup;
    qemu_irq eee_clkstop_wakeup_irq;
    /* the CPSW RAMs' ECC aggregator (ti_k3_cpsw_set_ecc_aggr()), or NULL */
    struct TIK3SafetyState *ecc_aggr;
    bool tx_oversize_logged;    /* TX oversize logged (not migrated) */
    uint32_t mode_logged;       /* bit n-1: port n's mode mismatch logged */
    /*
     * RX teardowns answered from the BH since realize: read-only QOM
     * "x-rx-tdown-deferred", for tests (0 unless a request came mid-send);
     * not migrated, not reset.
     */
    uint32_t rx_tdown_deferred;
    /*
     * Port-to-port forwarding budget (cpsw_receive()): frames forwarded
     * out of the external ports since the BH last ran, and whether a
     * frame was held back in QEMU's queue for the BH because the budget
     * was spent. Bounds what one qemu_net_queue_flush() can do, so a
     * forwarding loop does not keep the main loop from running. Not
     * migrated (the BH is scheduled whenever either is set), not reset.
     */
    uint32_t fwd_count;
    bool fwd_held;
    /* times the budget held frames back: read-only QOM "x-fwd-held" */
    uint32_t fwd_held_count;

    /*
     * EST and IET (TRM SPRUJ52E 12.2.1.2.6.7, 12.2.1.2.6.8), index port - 1.
     * Times are QEMU_CLOCK_VIRTUAL ns. est_cycle_ns is the CPTS ESTF
     * generator's interval given through ti_k3_cpsw_est_cycle(), 0 while
     * none is given (then the cycle is the fetch list's own length,
     * starting when EST becomes active on the port).
     */
    uint32_t est_fetch[TI_K3_CPSW_MAX_PORTS][TI_K3_CPSW_EST_FETCH_WORDS];
    int64_t est_cycle_start[TI_K3_CPSW_MAX_PORTS];
    uint64_t est_cycle_ns[TI_K3_CPSW_MAX_PORTS];
    int64_t est_cs[TI_K3_CPSW_MAX_PORTS];      /* current cycle's start */
    uint32_t est_active;        /* bit per port: EST on at the last look */
    uint32_t est_started;       /* bit per port: a cycle has started */
    uint32_t est_bufact;        /* bit per port: EST_BUFACT */
    uint8_t est_ts_seq[TI_K3_CPSW_MAX_PORTS];  /* EST host event sequence */
    int64_t est_ts_cycle[TI_K3_CPSW_MAX_PORTS]; /* cycle last stamped */
    int64_t iet_verify_ns[TI_K3_CPSW_MAX_PORTS];   /* MAC_LINKFAIL cleared */
    /*
     * Transmit pause (TRM 12.2.2.3.6.13.3): per port the virtual time each
     * pause timer runs out, [0..7] the PFC priorities, [8] 802.3x (all)
     */
    int64_t pause_until[TI_K3_CPSW_MAX_PORTS][9];
    /*
     * Energy Efficient Ethernet (TRM 12.2.1.2.6.14), port 0 the host: the
     * virtual time a port's idle count started (its last frame, or
     * CONTROL_REG EEE_EN set) and the end of its LPI2WAKE count.
     */
    int64_t eee_idle_ns[TI_K3_CPSW_MAX_PORTS + 1];
    int64_t eee_wake_ns[TI_K3_CPSW_MAX_PORTS + 1];
    /*
     * Rate limiting (TRM 12.2.1.2.6.6): [0][t] the host port's CPPI
     * thread t, [n][p] port n's switch priority p: the virtual time its
     * next frame may go; rate_timer offers held host frames again.
     */
    int64_t rate_next[TI_K3_CPSW_MAX_PORTS + 1][8];
    QEMUTimer *rate_timer;
    /*
     * IEEE 802.3x receive flow control (TRM 12.2.1.2.6.13.1.2): per port
     * whether its pause request is out (rx_fc_on bit n - 1) and the time
     * its last pause frame left (MAC_RX_PAUSETIMER counts FF00h down from
     * there); rx_fc_timer sends the next one when that count runs out.
     */
    uint32_t rx_fc_on;
    int64_t rx_fc_start[TI_K3_CPSW_MAX_PORTS];
    QEMUTimer *rx_fc_timer;
    /*
     * Receive PFC (TRM 12.2.2.3.6.13.2): per port the priorities whose
     * PFC request is out and when each one's last frame left
     * (MAC_RXN_PAUSETIMER_j counts FF00h down from there); rx_fc_timer
     * serves these too.
     */
    uint8_t rx_pfc_on[TI_K3_CPSW_MAX_PORTS];
    int64_t rx_pfc_start[TI_K3_CPSW_MAX_PORTS][8];
    /*
     * PFC trigger rules (TRM 12.2.2.3.6.14, since 2026-12-02): per receive
     * port the priorities a full host port triggered (rx_pfc_host), those
     * the rules hold (pfc_rule: destination | outflows | per port |
     * total), and per priority the destination ports that set the
     * destination rule (pfc_dst_from, bit p); pfc_total the priorities the
     * sum of blocks total rule holds for every port; pfc_timer wakes at
     * the next transmit pause to run out (outflows change then).
     */
    uint8_t rx_pfc_host[TI_K3_CPSW_MAX_PORTS];
    uint8_t pfc_rule[TI_K3_CPSW_MAX_PORTS];
    uint8_t pfc_oflow[TI_K3_CPSW_MAX_PORTS];
    uint8_t pfc_gport[TI_K3_CPSW_MAX_PORTS];
    uint8_t pfc_total;
    uint16_t pfc_dst_from[TI_K3_CPSW_MAX_PORTS][8];
    QEMUTimer *pfc_timer;
    bool iet_partner;           /* "iet-partner": the peer answers verify */
    QEMUTimer *est_timer;       /* next gate change with frames held */
    GQueue est_held[TI_K3_CPSW_MAX_PORTS];  /* frames waiting for the gate */
    uint32_t est_held_count;    /* read-only QOM "x-est-held" */

    /*
     * Line rates ("line-rate", ti-k3-cpsw.c "Line rates"): per MAC port
     * the virtual time its TX and RX wire is free from, the TX FIFO of
     * frames waiting for the wire, a bit per port whose NIC queue waits.
     */
    bool line_rate;
    TIK3CpswRomRx rom_rx;  /* ti_k3_cpsw_set_rom_rx(), NULL: none */
    void *rom_rx_opaque;
    bool rx_short_frames;  /* "rx-short-frames": netdev frames under 60 are undersized */
    bool rx_with_fcs;      /* "rx-with-fcs": netdev frames end in their FCS */
    bool rx_bad_fcs;       /* the frame being received failed its FCS check */
    uint32_t rx_fcs;       /* and the FCS it came with */
    QEMUTimer *pace_timer;
    int64_t pace_tx_free[TI_K3_CPSW_MAX_PORTS];
    int64_t pace_rx_free[TI_K3_CPSW_MAX_PORTS];
    GQueue pace_fifo[TI_K3_CPSW_MAX_PORTS];
    uint32_t pace_rx_wait;
    uint32_t pace_rx_late;      /* bit per port: its waiting frame flushed */
    void *pace_pf[TI_K3_CPSW_MAX_PORTS];        /* IET: preemptable on wire */
    int64_t pace_pf_xp[TI_K3_CPSW_MAX_PORTS];   /* IET: express cut ends */
    uint32_t pace_tx_queued;    /* read-only QOM "x-pace-tx-queued" */
    uint32_t pace_tx_stalls;    /* "x-pace-tx-stalls": UDMAP told to wait */
    uint32_t pace_rx_waits;     /* "x-pace-rx-waits": NIC told to wait */
    uint32_t pace_drops;        /* "x-pace-drops": TX FIFO full, dropped */

    /*
     * InterVLAN egress operations (sheets 70/71 PN_INTERVLAN_OPX_POINTER,
     * _A .. _D): per port a table of locations, each DA, SA and the D
     * word, read and written through the POINTER; index port - 1.
     */
    uint32_t intervlan[TI_K3_CPSW_MAX_PORTS][TI_K3_CPSW_IVLAN_LOCS * 4];

    unsigned long *unimp_logged;    /* one bit per 32-bit offset */
    char *name;                     /* canonical path, for the logs */
};

/*
 * EST cycle start hook for the CPTS model's ESTF generator of MAC port
 * @port (1 .. num-ports; TRM SPRUJ52E 12.2.1.2.6.8.3): cycles start at
 * @start_ns + k * @period_ns (QEMU_CLOCK_VIRTUAL ns); @period_ns 0 drops
 * back to the fetch list's own length.
 */
void ti_k3_cpsw_est_cycle(TIK3CpswState *s, unsigned port, int64_t start_ns,
                          uint64_t period_ns);

/*
 * Bind -nic @nd to MAC port @port (1 .. num-ports) of an unrealized CPSW:
 * port 1 through the qdev NIC properties, ports 2-8 directly (they have
 * none). Marks @nd instantiated.
 */
void ti_k3_cpsw_set_port_nic(DeviceState *dev, unsigned port, NICInfo *nd);
void ti_k3_cpsw_set_serdes_lock(DeviceState *dev,
                                bool (*fn)(void *opaque, unsigned port),
                                void *opaque);
void ti_k3_cpsw_set_rgmii_sel(DeviceState *dev,
                              bool (*fn)(void *opaque, unsigned port),
                              void *opaque);
/*
 * The ECC aggregator of the CPSW's RAMs: the CPSW takes its injections
 * (header ECC, protect CRC: TRM SPRUJ52E 12.2.2.3.6.12).
 */
void ti_k3_cpsw_set_ecc_aggr(DeviceState *dev, struct TIK3SafetyState *agg);
void ti_k3_cpsw_set_rom_rx(DeviceState *dev, TIK3CpswRomRx cb, void *opaque);
void ti_k3_cpsw_rom_send(DeviceState *dev, unsigned port,
                         const uint8_t *buf, size_t size);

#endif /* HW_NET_TI_K3_CPSW_H */
