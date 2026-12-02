/*
 * TI K3 CPSW address lookup engine (ALE): the register file, the table
 * and the forwarding decision, free of QOM so a unit test can run it
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/ti-k3-cpsw-ale.c for the sources and the limits.
 */

#ifndef HW_NET_TI_K3_CPSW_ALE_H
#define HW_NET_TI_K3_CPSW_ALE_H

/* Port count, host port 0 counted: CPSW2G 2, CPSW9G 9. */
#define TI_K3_ALE_MAX_PORTS         9
/*
 * Table entries: CPSW2G 64 (TRM SPRUJ52E 12.2.1.1.1), CPSW9G 1024
 * (12.2.2.1.1; sheet 71 ALE_STATUS KLUENTRIES 1, TABLEIDX 9:0).
 */
#define TI_K3_ALE_MAX_ENTRIES       1024
#define TI_K3_ALE_ENTRY_WORDS       3
#define TI_K3_ALE_MSK_MUX_NUM       8
/* Policers: STATUS 15:8 times 8 (Linux cpsw_ale.c); CPSW9G 12 x 8. */
#define TI_K3_ALE_MAX_POLICERS      96
#define TI_K3_ALE_POL_WORDS         8   /* 0x100 .. 0x11c per entry */

/* Register offsets (TRM SPRUJ52E sheet 69, ALE at CPSW_NU + 0x1e000). */
#define TI_K3_ALE_MOD_VER           0x000
#define TI_K3_ALE_STATUS            0x004
#define TI_K3_ALE_CONTROL           0x008
#define TI_K3_ALE_CTRL2             0x00c
#define TI_K3_ALE_PRESCALE          0x010
#define TI_K3_ALE_AGING_CTRL        0x014
#define TI_K3_ALE_NXT_HDR           0x01c
#define TI_K3_ALE_TBLCTL            0x020
#define TI_K3_ALE_TBLW2             0x034
#define TI_K3_ALE_TBLW1             0x038
#define TI_K3_ALE_TBLW0             0x03c
#define TI_K3_ALE_PORTCTL0          0x040
#define TI_K3_ALE_UVLAN_MEMBER      0x090
#define TI_K3_ALE_UVLAN_URCAST      0x094
#define TI_K3_ALE_UVLAN_RMCAST      0x098
#define TI_K3_ALE_UVLAN_UNTAG       0x09c
#define TI_K3_ALE_FAST_LUT          0x0b4   /* sheets 69/70: R/W, 8:0 */
#define TI_K3_ALE_STAT_DIAG         0x0b8   /* PBCAST 15, PORT 11:8, STAT 3:0 */
#define TI_K3_ALE_OAM_LB_CTRL       0x0bc
#define TI_K3_ALE_MSK_MUX0          0x0c0
#define TI_K3_ALE_EGRESSOP          0x0fc
#define TI_K3_ALE_POL_ENTRY0        0x100   /* PORT_OUI .. CIR */
#define TI_K3_ALE_POL_TBLCTL        0x120
#define TI_K3_ALE_POL_CTL           0x124
#define TI_K3_ALE_POL_TEST_CTL      0x128
#define TI_K3_ALE_POL_HIT_STATUS    0x12c
#define TI_K3_ALE_THREADMAPDEF      0x134
#define TI_K3_ALE_THREADMAPCTL      0x138
#define TI_K3_ALE_THREADMAPVAL      0x13c

/* ALE_CONTROL bits (Linux cpsw_ale.c ale_controls[]). */
#define TI_K3_ALE_CTL_ENABLE        (1u << 31)
#define TI_K3_ALE_CTL_CLEAR         (1u << 30)
#define TI_K3_ALE_CTL_AGE_OUT_NOW   (1u << 29)
#define TI_K3_ALE_CTL_UPD_STATIC    (1u << 15)
#define TI_K3_ALE_CTL_UVLAN_NO_LEARN (1u << 13)
#define TI_K3_ALE_CTL_P0_UNI_FLOOD  (1u << 8)
#define TI_K3_ALE_CTL_VID0_MODE     (1u << 6)
#define TI_K3_ALE_CTL_OUI_DENY      (1u << 5)
#define TI_K3_ALE_CTL_BCAST_MCAST   (1u << 3)   /* rate limit: transmit mode */
#define TI_K3_ALE_CTL_AUTH_MODE     (1u << 1)
#define TI_K3_ALE_CTL_RATE_LIMIT    (1u << 0)
#define TI_K3_ALE_CTL_BYPASS        (1u << 4)
#define TI_K3_ALE_CTL_VLAN_NOLEARN  (1u << 7)
#define TI_K3_ALE_CTL_VLAN_AWARE    (1u << 2)

/* ALE_TBLCTL */
#define TI_K3_ALE_TBLCTL_WRITE      (1u << 31)

/* PORTCTL bits */
#define TI_K3_ALE_PORT_STATE_MASK   3
#define TI_K3_ALE_PORT_STATE_DISABLE 0
#define TI_K3_ALE_PORT_STATE_BLOCK  1
#define TI_K3_ALE_PORT_STATE_LEARN  2
#define TI_K3_ALE_PORT_STATE_FWD    3
#define TI_K3_ALE_PORT_DROP_UNTAGGED (1u << 2)
#define TI_K3_ALE_PORT_VID_INGRESS  (1u << 3)
#define TI_K3_ALE_PORT_MIRROR_SP    (1u << 7)
#define TI_K3_ALE_PORT_TRUNKEN      (1u << 10)  /* TRUNKNUM 9:8 */
#define TI_K3_ALE_PORT_DIS_PAUTHMOD (1u << 12)
#define TI_K3_ALE_PORT_DROP_DUAL_VLAN (1u << 14)
#define TI_K3_ALE_PORT_DROP_DOUBLE_VLAN (1u << 15)
#define TI_K3_ALE_PORT_NOLEARN      (1u << 4)
#define TI_K3_ALE_PORT_NO_SA_UPDATE (1u << 5)
#define TI_K3_ALE_PORT_MACONLY      (1u << 11)
#define TI_K3_ALE_PORT_MACONLY_CAF  (1u << 13)

/* THREADMAPDEF */
#define TI_K3_ALE_THREAD_DEF_EN     (1u << 15)
#define TI_K3_ALE_THREAD_DEF_VAL    0x3f

/* Entry types, bits 61:60 */
#define TI_K3_ALE_TYPE_FREE         0
#define TI_K3_ALE_TYPE_ADDR         1
#define TI_K3_ALE_TYPE_VLAN         2
#define TI_K3_ALE_TYPE_VLAN_ADDR    3

/* Unicast type, bits 63:62 (TRM table 12-119) */
#define TI_K3_ALE_UCAST_PERSISTENT  0
#define TI_K3_ALE_UCAST_UNTOUCHED   1
#define TI_K3_ALE_UCAST_OUI         2
#define TI_K3_ALE_UCAST_TOUCHED     3

typedef struct TIK3CpswAle {
    /* configuration, set by ti_k3_cpsw_ale_init() */
    uint32_t num_entries;
    uint32_t num_ports;         /* including the host port */
    bool nu_vlan;               /* NU VLAN entry layout (CPSW2G) */
    uint32_t mod_ver;
    uint32_t status;

    /* registers */
    uint32_t control;
    uint32_t ctrl2;
    uint32_t prescale;
    uint32_t aging_ctrl;
    uint32_t nxt_hdr;
    uint32_t tblctl;
    uint32_t tblw[TI_K3_ALE_ENTRY_WORDS];   /* [0] = TBLW0, bits 31:0 */
    uint32_t portctl[TI_K3_ALE_MAX_PORTS];
    uint32_t uvlan_member;
    uint32_t uvlan_urcast;
    uint32_t uvlan_rmcast;
    uint32_t uvlan_untag;
    uint32_t oam_lb_ctrl;
    uint32_t msk_mux[TI_K3_ALE_MSK_MUX_NUM];
    uint32_t egressop;
    uint32_t thread_def;
    uint32_t thread_ctl;
    uint32_t thread_val;

    /* policers: the registers, the table (stored only, no metering) */
    uint32_t num_policers;      /* from STATUS, set at init */
    uint32_t pol_regs[TI_K3_ALE_POL_WORDS];
    uint32_t pol_tblctl;
    uint32_t pol_ctl;
    uint32_t pol_test_ctl;
    uint32_t pol_hit;
    uint32_t policer[TI_K3_ALE_MAX_POLICERS][TI_K3_ALE_POL_WORDS];
    /* per classifier: THREADMAPVAL, hit bits (31-29), PIR/CIR counters */
    uint32_t pol_thread[TI_K3_ALE_MAX_POLICERS];
    uint32_t pol_hits[TI_K3_ALE_MAX_POLICERS];
    int64_t pol_pir[TI_K3_ALE_MAX_POLICERS];
    int64_t pol_cir[TI_K3_ALE_MAX_POLICERS];
    int64_t pol_time[TI_K3_ALE_MAX_POLICERS];  /* ns of the last update */
    uint32_t pol_yellow;        /* yellow frames seen, for YELLOWTHRESH */
    uint32_t fast_lut;          /* FAST_LUT: a bit per port */
    uint32_t stat_diag;         /* STAT_DIAG, with the instance's mask */
    /* EGRESSOP of each classifier (written and read with POLICETBLCTL) */
    uint32_t pol_egress[TI_K3_ALE_MAX_POLICERS];
    /* rate limit: the prescale pulse last seen, the ports' counters */
    uint64_t rl_pulse;
    uint8_t rl_bc[TI_K3_ALE_MAX_PORTS];
    uint8_t rl_mc[TI_K3_ALE_MAX_PORTS];
    /* set by the caller before a register access or a lookup */
    int dscp_pri;   /* DSCP priority of an untagged IP frame, else -1 */
    int64_t now_ns;
    uint64_t clock_hz;          /* the ALE clock the counters run at */
    /*
     * The frame has an error or is a MAC control frame the port passed
     * (MAC_CONTROL RX_CEF_EN/RX_CSF_EN/RX_CMF_EN, TRM SPRUJ52E
     * 12.2.1.2.6.1.1, 12.2.2.3.6.1.1): no ALE learning, updating or
     * touching and no drop due to rate limiting; the caller sends it to
     * the host port only.
     */
    bool err_frame;

    /* not migrated: log once when learning finds the table full */
    bool learn_full_logged;
    bool pol_unimp_logged;

    /* table: entry[i][0] = bits 31:0 (TBLW0) ... [2] = bits 95:64 */
    uint32_t table[TI_K3_ALE_MAX_ENTRIES][TI_K3_ALE_ENTRY_WORDS];
} TIK3CpswAle;

/* What ti_k3_cpsw_ale_route() decided, for the statistics. */
typedef enum TIK3CpswAleReason {
    TI_K3_ALE_FWD = 0,          /* forwarded to the returned ports */
    TI_K3_ALE_DROP_DISABLED,    /* ALE not enabled */
    TI_K3_ALE_DROP_PORT_STATE,  /* ingress port not forwarding */
    TI_K3_ALE_DROP_BLOCKED,     /* destination entry blocked */
    TI_K3_ALE_DROP_NO_PORT,     /* no destination port left */
    TI_K3_ALE_DROP_SA,          /* blocked or secure source address */
    TI_K3_ALE_DROP_POLICE,      /* red or yellow drop of the policer */
    TI_K3_ALE_DROP_SECURITY,    /* multicast SA, dual VLAN, length, IP */
    TI_K3_ALE_DROP_RATE_LIMIT,  /* broadcast/multicast rate limit */
    TI_K3_ALE_DROP_VLAN,        /* VLAN ingress check, DROP_UN_TAGGED */
} TIK3CpswAleReason;

/* The whole decision for one frame. */
typedef struct TIK3CpswAleRoute {
    uint32_t mask;              /* destination ports, bit n = port n */
    uint32_t untag;             /* ports that send it without a tag */
    bool vlan_aware;            /* egress edits the tag (else as is) */
    uint16_t tci;               /* the tag to add: priority and VID */
    TIK3CpswAleReason reason;
    bool pol_match;             /* a policer/classifier entry matched */
    uint8_t color;              /* TI_K3_ALE_GREEN/YELLOW/RED (policing) */
    int32_t thread;             /* classifier thread ID, -1: none */
    uint32_t events;            /* TI_K3_ALE_EV_*: for the statistics */
    /*
     * The egress operation of a matching classifier (EGRESSOP: EGRESS_OP
     * 31:24, 0 none, FFh swap SA and DA, else the InterVLAN operation the
     * port applies), or FFh << 24 for an OAM loopback echo.
     */
    uint32_t egress_op;
    bool pri_tagged;            /* came priority-tagged (VID 0 = port VLAN) */
} TIK3CpswAleRoute;

/*
 * What a lookup saw, for the port's ALE statistics (TRM SPRUJ52E
 * 12.2.1.2.6.18.1.19.x): DA equal to SA, a blocked DA or SA, a secure SA
 * from another port, and an unknown source address by the destination's
 * kind (unicast, multicast, broadcast).
 */
#define TI_K3_ALE_EV_DA_EQ_SA       (1u << 0)
#define TI_K3_ALE_EV_BLOCK          (1u << 1)
#define TI_K3_ALE_EV_SECURE         (1u << 2)
#define TI_K3_ALE_EV_UNKN_UNI       (1u << 3)
#define TI_K3_ALE_EV_UNKN_MLT       (1u << 4)
#define TI_K3_ALE_EV_UNKN_BRD       (1u << 5)
/* drops with their own counter (TRM Table 12-146; sheet 71 STAT_n_ALE_*) */
#define TI_K3_ALE_EV_AUTH           (1u << 6)   /* adc, 0xa4 */
#define TI_K3_ALE_EV_VID_INGRESS    (1u << 7)   /* vicdc, 0x94 */
#define TI_K3_ALE_EV_RATE_LIMIT     (1u << 8)   /* rldc, 0x90 */
#define TI_K3_ALE_EV_MULT_SA        (1u << 9)   /* smdc, 0xcc */
#define TI_K3_ALE_EV_DUAL_VLAN      (1u << 10)  /* vddc, 0xd0 */
#define TI_K3_ALE_EV_LEN_ERR        (1u << 11)  /* etdc, 0xd4 */
#define TI_K3_ALE_EV_NXT_HDR        (1u << 12)  /* nldc, 0xd8 */
#define TI_K3_ALE_EV_FRAG           (1u << 13)  /* frdc, 0xdc */

#define TI_K3_ALE_GREEN             0
#define TI_K3_ALE_YELLOW            1
#define TI_K3_ALE_RED               2

void ti_k3_cpsw_ale_init(TIK3CpswAle *ale, uint32_t num_entries,
                         uint32_t num_ports, bool nu_vlan,
                         uint32_t mod_ver, uint32_t status);
void ti_k3_cpsw_ale_reset(TIK3CpswAle *ale);
/* False: not a register the core models (the caller logs it). */
bool ti_k3_cpsw_ale_read(TIK3CpswAle *ale, uint32_t offset, uint32_t *val);
bool ti_k3_cpsw_ale_write(TIK3CpswAle *ale, uint32_t offset, uint32_t val);

/*
 * The ports (bit n = port n) a frame received on @src_port goes to.
 * @frame is the Ethernet frame (destination MAC first, at least 14
 * bytes); @port_vlan is the ingress port's PORT_VLAN register (its VID in
 * 11:0 is the VLAN of an untagged frame). @reason may be NULL.
 */
uint32_t ti_k3_cpsw_ale_route(TIK3CpswAle *ale, unsigned src_port,
                              const uint8_t *frame, size_t len,
                              uint32_t port_vlan, TIK3CpswAleReason *reason);

/*
 * As ti_k3_cpsw_ale_route(), with the egress VLAN decision. Both learn
 * the source address (TRM §12.2.1.2.6.1.12.4) and touch it.
 */
void ti_k3_cpsw_ale_lookup(TIK3CpswAle *ale, unsigned src_port,
                           const uint8_t *frame, size_t len,
                           uint32_t port_vlan, TIK3CpswAleRoute *r);

/*
 * The frame as it leaves @port (not the host): with VLAN_AWARE a port in
 * r->untag gets it without the 802.1Q tag, other ports with one (r->tci
 * added when it came untagged). @out has room for @len + 4 bytes.
 * Returns the new length.
 */
size_t ti_k3_cpsw_ale_egress(const TIK3CpswAleRoute *r, unsigned port,
                             const uint8_t *in, size_t len, uint8_t *out);

/*
 * One ageing pass (CONTROL.AGE_OUT_NOW, and the CPSW's ageing timer):
 * ageable unicast entries not touched since the last pass are freed,
 * touched ones become untouched. Returns the number freed.
 */
unsigned ti_k3_cpsw_ale_age(TIK3CpswAle *ale);

/*
 * The automatic ageing period in ns from AGING_TIMER (bits 23:0, in
 * units of 1e6 cycles of the @clock_hz ALE clock, as Linux's
 * cpsw_ale_hw_aging_timer_start() computes it); 0 = no automatic ageing.
 */
uint64_t ti_k3_cpsw_ale_aging_period_ns(const TIK3CpswAle *ale,
                                        uint64_t clock_hz);

/* The default thread (THREADMAPDEF), or 0 when it is not enabled. */
uint32_t ti_k3_cpsw_ale_default_thread(const TIK3CpswAle *ale);

/* Field helpers, bit 0 = TBLW0 bit 0; exported for the unit test. */
uint32_t ti_k3_cpsw_ale_get_field(const uint32_t *entry, unsigned start,
                                  unsigned bits);
void ti_k3_cpsw_ale_set_field(uint32_t *entry, unsigned start, unsigned bits,
                              uint32_t value);

#endif /* HW_NET_TI_K3_CPSW_ALE_H */
