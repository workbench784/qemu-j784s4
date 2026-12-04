/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI DMSC model: per-SoC data
 *
 * Copyright (c) 2026 Vectorfield
 *
 * The DMSC answers TISCI messages from tables chosen at realize by its
 * "soc" property. This header has no QOM dependencies, so the tables and
 * their lookups can be unit tested on their own.
 */

#ifndef HW_MISC_TI_DMSC_SOC_H
#define HW_MISC_TI_DMSC_SOC_H

/* Where a clock's default rate comes from; see ti-dmsc-j784s4.c. */
typedef enum TIDmscRateSrc {
    TI_DMSC_RATE_TI_PLL,   /* computed from TI's PLL defaults page */
    TI_DMSC_RATE_TRM,      /* TRM Table 5-35: source rate / Divider */
    TI_DMSC_RATE_UBOOT,    /* a U-Boot clk-data.c fixed or default rate */
    TI_DMSC_RATE_NAME,     /* the rate is in TI's clock name */
    TI_DMSC_RATE_INFERRED, /* one of the data file's rules, not a TI rate */
    TI_DMSC_RATE_GENERIC,  /* the generic default: no Table 5-35 row with
                            * a Typical Frequency (searched, see the data
                            * file), none on TI's pages or in U-Boot */
    TI_DMSC_RATE_EXTERNAL, /* pin or other module's output: 0 Hz, as U-Boot
                            * gives the ones it lists */
} TIDmscRateSrc;

#define TI_DMSC_CLK_OUT    (1U << 0) /* TI: "Output clock" */
#define TI_DMSC_CLK_FIXED  (1U << 1) /* the rate can't be changed */
#define TI_DMSC_CLK_MUX    (1U << 2) /* has num_parents >= 2 parent ids */
#define TI_DMSC_CLK_PARENT (1U << 3) /* a parent option of a mux */

typedef struct TIDmscClock {
    uint16_t dev;
    uint16_t clk;
    /*
     * A mux: its parents are clock ids clk + 1 .. clk + num_parents, ids
     * with no entry are holes. Others: 1.
     */
    uint16_t num_parents;
    uint16_t default_parent; /* a mux: its parent at reset; else clk */
    uint8_t flags;           /* TI_DMSC_CLK_* */
    uint8_t rate_src;        /* TIDmscRateSrc */
    uint64_t rate_hz;        /* default rate */
} TIDmscClock;

typedef struct TIDmscDevice {
    uint16_t id;
    const char *name;
} TIDmscDevice;

/*
 * A TISCI device's LPSC (TRM SPRUJ52E 5.2.2 Tables 5-11 to 5-13; psc as
 * TI U-Boot numbers them: 0 WKUP_PSC0, 1 BOLTON_PSC0, 2 PSC0). Sorted by
 * dev; a device may have more than one.
 */
typedef struct TIDmscPscDev {
    uint16_t dev;
    uint8_t psc;
    uint8_t pd;
    uint8_t lpsc;
} TIDmscPscDev;

typedef struct TIDmscHost {
    uint8_t id;
    const char *name;
    bool secure;        /* TI's hosts page: Security "Secure" */
} TIDmscHost;

typedef struct TIDmscProc {
    uint8_t id;
    const char *name;
} TIDmscProc;

/*
 * An application core the DMSC starts and stops: TISCI processor id, the
 * device id whose SET_DEVICE powers it, and its MP affinity (plus the
 * DMSC's "a53-cpu-id-base" property, 0 on the J784S4).
 */
typedef struct TIDmscCore {
    uint8_t proc_id;
    uint16_t dev_id;
    uint64_t affinity;
} TIDmscCore;

#define TI_DMSC_MAX_CORES 8

typedef struct TIDmscCoreTable {
    const TIDmscCore *cores;
    size_t num_cores;
    /*
     * The table SoCs (J784S4): a core's SET_DEVICE put takes effect once
     * the core is in WFI, as TF-A's CPU_OFF expects of the firmware (it
     * puts its own core, then goes on to WFI); PROC_REQUEST ownership is
     * checked; GET_STATUS gives the flags. False (AM64x): the series'
     * behaviour, the core goes off at once, no ownership, no flags.
     */
    bool firmware_like;
} TIDmscCoreTable;

/*
 * An R5F processor with no CPU behind it: TISCI processor id, the device
 * id of the core, and its cluster (0: MCU_R5FSS0, 1-3: R5FSS0-2). The
 * DMSC keeps its owner, boot vector, configuration and control flags
 * (ti-dmsc-proc.c), so the PROC_* messages read back what a host set.
 */
typedef struct TIDmscR5 {
    uint8_t proc_id;
    uint16_t dev_id;
    uint8_t cluster;
} TIDmscR5;

#define TI_DMSC_MAX_R5 8
#define TI_DMSC_NUM_C7X 4      /* J784S4 C71SS0-3, processors 0x30-0x33 */

typedef struct TIDmscR5Table {
    const TIDmscR5 *r5s;
    size_t num_r5s;
} TIDmscR5Table;

/*
 * Resource management: one row of TI's resource board configuration.
 * type is TISCI's unique type, (device id & 0x3ff) << 6 | (subtype & 0x3f).
 */
typedef struct TIDmscRmRange {
    uint16_t type;
    uint8_t host;
    uint16_t start;
    uint16_t num;
} TIDmscRmRange;

typedef struct TIDmscRmTable {
    /* Sorted by (type, host, start); at most two rows per (type, host). */
    const TIDmscRmRange *ranges;
    size_t num_ranges;
    /* Device ids the model answers with a NAK although they have rows. */
    const uint16_t *nak_devs;
    size_t num_nak_devs;
    /*
     * The hosts that hold-back applies to; none listed: every host. Other
     * hosts get their rows for those devices, as the firmware gives them.
     */
    const uint8_t *nak_hosts;
    size_t num_nak_hosts;
} TIDmscRmTable;

/* An RM_GET_RESOURCE_RANGE answer: the second range is 0+0 if none. */
typedef struct TIDmscRmAnswer {
    uint16_t start;
    uint16_t num;
    uint16_t start_sec;
    uint16_t num_sec;
} TIDmscRmAnswer;

#define TI_DMSC_RM_HOST_ID_ALL 128

/* sizeof TiSciMsgVersionResp.firmware_description */
#define TI_DMSC_FW_DESC_SIZE 32

/* Firewall kinds (TRM SPRUJ52E 3.2.4; appendix sheets 004-006) */
enum {
    TI_DMSC_FWL_REGION,     /* target, region based (sheet 005) */
    TI_DMSC_FWL_INITIATOR,  /* initiator side, region based (sheet 004) */
    TI_DMSC_FWL_CHANNEL,    /* channelized: one region per channel (006) */
};

typedef struct TIDmscFwl {
    uint16_t id;            /* Firewall ID */
    uint8_t slots;          /* Priv-ID slots (PERMISSION_n) per region */
    uint16_t regions;       /* regions, or channels if channelized */
    uint8_t kind;           /* TI_DMSC_FWL_* */
    uint8_t main;           /* in the MAIN device group (INIT_FWL_DEVGRP) */
} TIDmscFwl;

#define TI_DMSC_FWL_NO_OWNER 0xffU
/*
 * Owners of system firmware's boot configuration (TISCI J784S4 Firewall
 * Descriptions, "Table Guide"): TIFS (only TIFS may configure it; TISCI
 * host ID 0 is the DMSC), HSM (host 253), RM ("managed by the resource
 * manager based on the RM boardcfg": the model's RM is inside the DMSC,
 * so no host may).
 */
#define TI_DMSC_FWL_OWNER_TIFS 0x00U
#define TI_DMSC_FWL_OWNER_HSM 0xfdU
#define TI_DMSC_FWL_OWNER_RM 0xfeU

/* A region's START/END_ADDRESS reset other than 0/FFFh (the workbook's) */
typedef struct TIDmscFwlReset {
    uint16_t id, region;
    uint32_t start_l, start_h, end_l, end_h;
} TIDmscFwlReset;

/*
 * One entry of system firmware's boot configuration (TISCI 12.02.03
 * J784S4 "Firewall Descriptions"): regions (or channels) first..last of
 * firewall id get control, permissions, start..end (start == end == 0 on
 * a region: the MSMC communication memory) and the owner.
 */
typedef struct TIDmscFwlBoot {
    uint16_t id, first, last;
    uint8_t owner;          /* a host, TI_DMSC_FWL_OWNER_* or _NO_OWNER */
    uint8_t main;           /* SOC_DEVGRP_MAIN */
    uint32_t control;
    uint32_t perm[3];
    uint64_t start, end;
} TIDmscFwlBoot;

/*
 * A host ID's Priv-ID and the PERMISSION nibbles of the contexts it is
 * (secure supervisor 3:0, secure user 7:4, non-secure supervisor 11:8,
 * non-secure user 15:12; TISCI soc_firewalls "List of priv-ids").
 */
typedef struct TIDmscFwlHost {
    uint8_t host;
    uint8_t privid;
    uint16_t ctx;
} TIDmscFwlHost;

/*
 * The RM board configuration's channel firewall grants: resources @first
 * to @last of resasg unique type @type have their real-time registers
 * behind channel @ch_start + index of channelized firewall @fwl (TI PDK
 * rm_pm_hal rm/drivers/{udmap,ra,ia}/soc/<soc>/<x>_cfg.c, struct rm_mmr
 * fwl_id/fwl_ch_start). TI_DMSC_FWL_RM_DMSC_ONLY: a resource no host is
 * assigned gets TIFS's slot alone; else it keeps the boot configuration.
 * TI_DMSC_FWL_RM_AT_CFG: granted when the host configures the resource
 * (RM_PROXY_CFG), not at boot.
 */
#define TI_DMSC_FWL_RM_DMSC_ONLY 1
#define TI_DMSC_FWL_RM_AT_CFG    2
typedef struct TIDmscFwlRmMap {
    uint16_t fwl;
    uint16_t ch_start;
    uint16_t type;
    uint16_t first, last;
    uint8_t flags;
} TIDmscFwlRmMap;

typedef struct TIDmscSocData {
    const char *name;
    /*
     * The VERSION reply's firmware description; it must fit the reply's
     * 32-byte field with its NUL (TI_DMSC_FW_DESC_SIZE).
     */
    const char *fw_description;
    /* The VERSION reply's firmware_revision (the SYSFW major version). */
    uint16_t fw_revision;
    /*
     * The AM64x model's side effects: SET_DEVICE on 9, 135, 136 and
     * SET_DEVICE_RESETS on 9 start and stop CPUs, the A53 boot vectors and
     * the M4 status of the AM64x processor ids.
     */
    bool am64x_side_effects;
    uint32_t dev_id_limit; /* device ids are below this */
    /* Sorted by id. NULL: every id below dev_id_limit exists (AM64x). */
    const TIDmscDevice *devices;
    size_t num_devices;
    /* Sorted by (dev, clk). NULL: the AM64x model's fixed answers. */
    const TIDmscClock *clocks;
    size_t num_clocks;
    /* For names in traces. NULL: the AM64x model's host names. */
    const TIDmscHost *hosts;
    size_t num_hosts;
    /* NULL: the AM64x model's processor handling. */
    const TIDmscProc *procs;
    size_t num_procs;
    /* NULL: resource management is NAKed (AM64x). */
    const TIDmscRmTable *rm;
    /*
     * MSMC SRAM for QUERY_MSMC; msmc_size 0: the SoC has none and the
     * message NAKs ("enabled ONLY on SoCs that actually have MSMC memory",
     * TISCI 12.02.03 general/core.html). The board config's
     * msmc_cache_size counts msmc_cache_unit bytes, at most
     * msmc_cache_max; msmc_cache_default is the value before any board
     * config is seen.
     */
    /*
     * The SoC's resource types, Unique Type IDs (device << 6 | subtype),
     * sorted; NULL: every type is one (a type without a range NAKs).
     */
    const uint16_t *resasg_types;
    size_t num_resasg_types;
    uint64_t msmc_base;
    uint64_t msmc_size;
    uint32_t msmc_cache_unit;
    uint8_t msmc_cache_max;
    uint8_t msmc_cache_default;
    /*
     * DM split mode (QUERY_FW_CAPS bit 8): the device manager runs apart
     * from TIFS, and DM_VERSION answers dm_version; NULL: no split (the
     * AM64x's combined firmware), DM_VERSION NAKs.
     */
    const struct TIDmscDmVersion *dm_version;
    /*
     * The SoC's firewalls (TRM appendix firewall sheets, generated:
     * scripts/ti-dmsc-gen-fwl.py), served by FWL_SET/GET/CHANGE_OWNER;
     * NULL: those messages ACK with no state (the AM64x).
     */
    const struct TIDmscFwl *fwls;
    uint32_t num_fwls;
    const TIDmscFwlReset *fwl_resets;
    uint32_t num_fwl_resets;
    const TIDmscFwlBoot *fwl_boot;
    uint32_t num_fwl_boot;
    const TIDmscFwlHost *fwl_hosts;     /* sorted by host */
    uint32_t num_fwl_hosts;
    const TIDmscFwlRmMap *fwl_rm_maps;
    uint32_t num_fwl_rm_maps;
    /*
     * Applied after fwl_boot, the same way: settings of system firmware
     * that its published boot table does not show (each one a HW-VERIFY
     * where it is defined).
     */
    const TIDmscFwlBoot *fwl_boot_extra;
    uint32_t num_fwl_boot_extra;
    /*
     * TISCI device ids that RM_IRQ_SET/RELEASE take as event sources
     * whose OES registers the host programs (TI's RM registers no OES
     * handler for them): only the INTA map is made or removed
     * (ti_dmsc_rm_irq_no_oes()); NULL: none.
     */
    const uint16_t *no_oes_evt_srcs;
    size_t num_no_oes_evt_srcs;
} TIDmscSocData;

/* DM_VERSION's answer (TISCI 12.02.03 general/core.html l.869-960). */
typedef struct TIDmscDmVersion {
    uint16_t version;
    uint8_t sub_version;
    uint8_t patch_version;
    uint8_t abi_major;
    uint8_t abi_minor;
    const char *rm_pm_hal_version;      /* at most 11 characters */
    const char *sci_server_version;     /* at most 25 characters */
} TIDmscDmVersion;

/*
 * Clock outputs of the DMSC model to other device models, and the CTRL_MMR
 * timer clock selects that are the same muxes as TISCI clocks (J784S4,
 * hand-written in ti-dmsc-j784s4-clk.c).
 */
typedef struct TIDmscClkOut {
    uint16_t dev;            /* the TISCI clock whose rate the output gives */
    uint16_t clk;
} TIDmscClkOut;

typedef struct TIDmscClkSel {
    /* The TISCI mux the select is; with rate_dev, a plain clock instead. */
    uint16_t sel_dev;
    uint16_t sel_clk;
    /* Not 0: sel is no mux; value v gives the rate of (rate_dev, map[v]). */
    uint16_t rate_dev;
    const uint8_t *map;      /* select value -> parent clock id */
    uint8_t num_vals;
    uint32_t sel_mask;       /* the CLK_SEL field */
    uint32_t unimp_mask;     /* set bits the model can't follow (AFS_SRC_EN) */
    /*
     * follow_dev not 0: clock (follow_dev, follow_clk) carries the select's
     * rate, and so does mux (follow_dev, follow_mux) while it selects it.
     */
    uint16_t follow_dev;
    uint16_t follow_clk;
    uint16_t follow_mux;
} TIDmscClkSel;

/*
 * The clock engine (J784S4, ti-dmsc-j784s4-clk.c): TISCI clocks whose rate
 * and parent come from the PLL and CTRL_MMR registers, read through
 * ti_dmsc_set_clk_regs()'s callback, so that what GET_FREQ answers and
 * what the registers say are one state.
 */
enum {
    TI_DMSC_REG_MAIN_MMR,    /* CTRL_MMR0 (0x00100000) */
    TI_DMSC_REG_MCU_MMR,     /* MCU CTRL_MMR0 (0x40f00000) */
    TI_DMSC_REG_MAIN_PLL,    /* MAIN PLL_CFG (0x00680000), 4 KiB slots */
    TI_DMSC_REG_MCU_PLL,     /* MCU PLL_CFG (0x40d00000) */
    TI_DMSC_REG_WKUP_MMR,    /* WKUP CTRL_MMR0 (0x43000000) */
    /*
     * The PLL controllers PLLCTRL0 (0x00410000) and WKUP_PLLCTRL0
     * (0x42010000): read at TI_DMSC_PLLCTRL_SYSCLKOUT gives 1 when
     * SYSCLKOUT is the PLL clock (0: the bypass clock), at
     * TI_DMSC_PLLCTRL_DIV(n) the divider PLLDIVn applies after GOSET (1-32).
     */
    TI_DMSC_REG_MAIN_PLLCTRL,
    TI_DMSC_REG_WKUP_PLLCTRL,
};
#define TI_DMSC_PLLCTRL_SYSCLKOUT  0x100
#define TI_DMSC_PLLCTRL_DIV(n)     (0x118 + 4 * ((n) - 1))

/*
 * A source: a fixed rate, or HSDIV @hsdiv of PLL @pll (FRACF 16FFT); with
 * ctrl_dom, a PLL controller's output: SYSCLKOUT (that HSDIV, or the PLL
 * reference in bypass) divided by its PLLDIV@ctrl_div.
 */
#define TI_DMSC_HSDIV_VCO  0xff
typedef struct TIDmscClkNode {
    uint64_t fixed_hz;       /* not 0: a fixed source */
    uint8_t pll_dom;         /* TI_DMSC_REG_MAIN_PLL or TI_DMSC_REG_MCU_PLL */
    uint8_t pll;
    uint8_t hsdiv;           /* 0-4 divide the VCO, 5-9 CLKOUT (VCO / M2);
                              * TI_DMSC_HSDIV_VCO: the VCO output itself */
    uint8_t ctrl_dom;        /* 0 or TI_DMSC_REG_{MAIN,WKUP}_PLLCTRL */
    uint8_t ctrl_div;        /* with ctrl_dom: PLLDIV1 (1) or PLLDIV2 (2) */
} TIDmscClkNode;

enum {
    TI_DMSC_LINK_RATE,       /* node / postdiv */
    TI_DMSC_LINK_DIV,        /* node / postdiv / (field + 1) */
    TI_DMSC_LINK_MUX,        /* parent base + field, at the parent's rate */
};

typedef struct TIDmscClkLink {
    uint16_t dev;
    uint16_t clk;
    uint8_t kind;            /* TI_DMSC_LINK_* */
    uint8_t node;            /* RATE, DIV: index in the map's nodes */
    uint8_t postdiv;         /* RATE, DIV: a fixed divider (0: 1) */
    uint8_t reg_dom;         /* DIV, MUX: TI_DMSC_REG_MAIN_MMR or _MCU_MMR */
    uint16_t reg;            /* DIV, MUX: the register's offset */
    uint8_t shift;
    uint8_t width;
    uint16_t base;           /* MUX: the parent id of field value 0 */
} TIDmscClkLink;

/*
 * A clock TI's R5 SPL sets before the A72s run (its device tree's
 * assigned-clock-parents and -rates): applied at reset exit when QEMU
 * stands in for that SPL (the DMSC's "spl-clocks").
 */
typedef struct TIDmscClkSpl {
    uint16_t dev;
    uint16_t clk;
    uint16_t parent;         /* 0: keep the parent */
    uint64_t hz;
} TIDmscClkSpl;

/* Board clock (board_dev, board_clk) is parent option (dev, clk). */
typedef struct TIDmscClkBoard {
    uint16_t board_dev;
    uint16_t board_clk;
    uint16_t dev;
    uint16_t clk;
} TIDmscClkBoard;

typedef struct TIDmscClkMap {
    const TIDmscClkOut *outs;
    size_t num_outs;
    const TIDmscClkSel *sels;  /* indexed by ti_dmsc_clksel_write()'s @sel */
    size_t num_sels;
    /* The engine: RATE and DIV links first, then the MUX links. */
    const TIDmscClkNode *nodes;
    size_t num_nodes;
    const TIDmscClkLink *links;
    size_t num_links;
    uint64_t pll_ref_hz;     /* the PLLs' reference (HFOSC0) */
    /*
     * ref_dom not 0: each PLL's reference select, in that register domain:
     * MAIN PLL n at main_ref_reg + 4 n bit 0, the MCU PLLs (and the WKUP
     * PLL controller's bypass) at mcu_ref_reg bit mcu_ref_shift, the MAIN
     * PLL controller's bypass as MAIN PLL0; select 1 is main_ref1_hz
     * instead of pll_ref_hz for a MAIN PLL. For the MCU PLLs the bit is
     * a loss switch (mcu_ref_loss_switch): pll_ref_hz, or mcu_ref1_hz
     * once HFOSC0 has stopped (TIDmscState hfosc0_stopped); without the
     * switch the bit is a plain select like the MAIN one.
     */
    uint8_t ref_dom;
    uint16_t main_ref_reg;
    uint16_t mcu_ref_reg;
    uint8_t mcu_ref_shift;
    bool mcu_ref_loss_switch;
    uint64_t main_ref1_hz;
    uint64_t mcu_ref1_hz;
    /*
     * HFOSC1, the second crystal oscillator: its control register in
     * the WKUP CTRL_MMR (0: none; PD_C bit 7, BP_C bit 4). With it, a
     * main_ref1_hz of 0 means MAIN select 1 is HFOSC1 at the board's
     * "hfosc1-hz" (ti_dmsc_hfosc1_rate()).
     */
    uint32_t hfosc1_ctrl;
    /*
     * xref_shift not 0: MAIN PLL xref_pll has a second reference mux after
     * its select, at bit xref_shift of the same register; set, the PLL
     * takes a board clock whatever CLK_SEL says, at the rate of the mux
     * parent option xref_dev/xref_clk named after it (0 Hz until a
     * SET_FREQ of the board clock, TIDmscClkMap board).
     */
    uint8_t xref_pll;
    uint8_t xref_shift;
    uint16_t xref_dev;
    uint16_t xref_clk;
    /*
     * warm_byp_bits not 0: a PLL whose select register (above) has all
     * of these bits set is in bypass (every HSDIV output FREF): the MCU
     * PLLs, and the MAIN PLLs in warm_byp_main (bit n: MAIN PLL n).
     */
    uint32_t warm_byp_bits;
    uint32_t warm_byp_main;
    const TIDmscClkSpl *spl;
    size_t num_spl;
    /*
     * The SoC pseudo-device's clock outputs (the board's clocks into the
     * SoC) and the mux parents that are each: a SET_FREQ of the output
     * tells the firmware the board clock's rate (TISCI pm/clocks.html).
     */
    const TIDmscClkBoard *board;
    size_t num_board;
    /*
     * The clock of a counter QEMU runs at a fixed rate (counter_hz not 0):
     * a SET_FREQ leaving it at another rate logs a warning.
     */
    uint16_t counter_dev;
    uint16_t counter_clk;
    uint64_t counter_hz;
} TIDmscClkMap;

extern const TIDmscClkMap ti_dmsc_j784s4_clk;

extern const TIDmscSocData ti_dmsc_soc_am64x;
extern const TIDmscSocData ti_dmsc_soc_j784s4;
extern const TIDmscRmTable ti_dmsc_j784s4_rm;
/* ti-dmsc-j784s4-psc.c, generated by scripts/ti-dmsc-gen-psc.py */
extern const TIDmscPscDev ti_dmsc_j784s4_psc_devs[];
extern const size_t ti_dmsc_j784s4_num_psc_devs;
extern const uint64_t ti_dmsc_j784s4_psc_pd_off[3];

/* NULL or "am64x": the AM64x data; NULL for an unknown name. */
const TIDmscSocData *ti_dmsc_soc_find(const char *name);

/* NULL if the SoC has no device table or no device @id. */
const TIDmscDevice *ti_dmsc_soc_device(const TIDmscSocData *soc, uint32_t id);

/* Index into soc->clocks, or -1. */
int ti_dmsc_soc_clock_index(const TIDmscSocData *soc, uint32_t dev,
                            uint32_t clk);

/* Whether clock id @parent is a parent, not a hole, of soc->clocks[mux]. */
bool ti_dmsc_soc_clock_has_parent(const TIDmscSocData *soc, int mux,
                                  uint32_t parent);

/* NULL if the SoC has no host table or no host @id. */
const TIDmscHost *ti_dmsc_soc_host(const TIDmscSocData *soc, uint32_t id);

/* The SoC's cores (ti-dmsc-soc.c); NULL: none. */
const TIDmscCoreTable *ti_dmsc_soc_cores(const TIDmscSocData *soc);

/* The SoC's R5F processors without a CPU (ti-dmsc-soc.c); NULL: none. */
const TIDmscR5Table *ti_dmsc_soc_r5s(const TIDmscSocData *soc);

/* NULL if the SoC has no processor table or no processor @id. */
const TIDmscProc *ti_dmsc_soc_proc(const TIDmscSocData *soc, uint32_t id);

/*
 * The ranges of device @dev's @subtype that @host holds: false if the SoC
 * has no RM table, the device is one the model holds back, or @host has
 * no row of that type. Only bits 9:0 of @dev and 5:0 of @subtype count.
 */
bool ti_dmsc_soc_rm_range(const TIDmscSocData *soc, uint16_t dev,
                          uint8_t subtype, uint8_t host, TIDmscRmAnswer *ans);

/*
 * Whether one of @host's rows of (@dev, @subtype) holds resource @index.
 * The NAK list does not apply: it holds back the range answers, not the
 * ownership the firmware checks other RM messages against.
 */
bool ti_dmsc_soc_rm_owns(const TIDmscSocData *soc, uint16_t dev,
                         uint8_t subtype, uint8_t host, uint32_t index);

/* The same two lookups in table @rm (NULL: no table). */
bool ti_dmsc_rm_table_range(const TIDmscRmTable *rm, uint16_t dev,
                            uint8_t subtype, uint8_t host,
                            TIDmscRmAnswer *ans);
/*
 * The hosts (at most @max, in table order, each once) whose rows of
 * unique type @type hold resource @index; the NAK hold-back is not
 * applied (it shapes the model's answers, not the board configuration).
 */
int ti_dmsc_rm_table_holders(const TIDmscRmTable *rm, uint16_t type,
                             uint32_t index, uint8_t *hosts, int max);
bool ti_dmsc_rm_table_owns(const TIDmscRmTable *rm, uint16_t dev,
                           uint8_t subtype, uint8_t host, uint32_t index);

/*
 * The rate SET_FREQ and QUERY_FREQ give a clock now at @cur for a request
 * of [@min, @max] aiming at @target: @target for a changeable clock, @cur
 * for a fixed one. False (a NAK) if that rate is outside [@min, @max].
 */
bool ti_dmsc_soc_pick_rate(const TIDmscClock *c, uint64_t cur, uint64_t min,
                           uint64_t target, uint64_t max, uint64_t *rate);

#endif /* HW_MISC_TI_DMSC_SOC_H */
