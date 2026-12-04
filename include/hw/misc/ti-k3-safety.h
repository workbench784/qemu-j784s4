/*
 * TI K3 safety blocks: PBIST, LBIST, DCC, MCRC64, ECC aggregator
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_SAFETY_H
#define HW_MISC_TI_K3_SAFETY_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_SAFETY   "ti-k3-safety"
#define TYPE_TI_K3_PBIST    "ti-k3-pbist"
#define TYPE_TI_K3_LBIST    "ti-k3-lbist"
#define TYPE_TI_K3_DCC      "ti-k3-dcc"
#define TYPE_TI_K3_MCRC     "ti-k3-mcrc"
#define TYPE_TI_K3_ECC_AGGR "ti-k3-ecc-aggr"

OBJECT_DECLARE_TYPE(TIK3SafetyState, TIK3SafetyClass, TI_K3_SAFETY)

#define TI_K3_SAFETY_WORDS      (0x400 / 4)
#define TI_K3_ECC_MAX_RAMS      256
/* ECC RAM / EDC wrapper registers reached through VECTOR: 0x10..0x3b */
#define TI_K3_ECC_WRAP_WORDS    12

typedef enum {
    TI_K3_SAFETY_PBIST,
    TI_K3_SAFETY_LBIST,
    TI_K3_SAFETY_DCC,
    TI_K3_SAFETY_MCRC,
    TI_K3_SAFETY_ECC,
} TIK3SafetyKind;

/* One 32-bit word of a register sheet (generated tables) */
typedef struct TIK3SafetyReg {
    uint16_t off;
    uint32_t reset, rw, w1ts, w1tc, wo;
    const char *name;
} TIK3SafetyReg;

/* An ECC aggregator instance of TI's register workbook */
#define TI_K3_ECC_MAX_STATUS    8
typedef struct TIK3EccAggrInfo {
    const char *name;
    uint64_t addr;
    uint32_t rev, num_rams, nwords;
    uint32_t sec[TI_K3_ECC_MAX_STATUS], ded[TI_K3_ECC_MAX_STATUS];
} TIK3EccAggrInfo;

extern const TIK3EccAggrInfo ti_k3_ecc_aggr_info[];
extern const unsigned ti_k3_ecc_aggr_info_num;

/*
 * Outputs (sysbus IRQs), per kind: PBIST 0 DFT_PBIST_CPU (done), 1
 * DFT_PBIST_SAFETY_ERROR; DCC 0 INTR_DONE, 1 INTR_ERR; MCRC 0-3
 * DMA_EVENT, 4 INTAGGR_VINTR_PEND; ECC aggregator 0 corrected level, 1
 * uncorrected level, 2 / 3 the same as pulses. LBIST: 0 BIST_DONE.
 */
#define TI_K3_SAFETY_IRQS       5

struct TIK3SafetyClass {
    SysBusDeviceClass parent_class;
    TIK3SafetyKind kind;
    uint32_t size;
};

/*
 * ECC aggregator: called when software writes a RAM wrapper's ECC_CTRL
 * (wrapper offset 0x14) through the aggregator, with the RAM ID, the
 * value written and that RAM's ECC_ERR_CTRL1 (the row), so the RAM's
 * owner can apply FORCE_SEC/FORCE_DED/FORCE_N_ROW/ERROR_ONCE.
 */
typedef void TIK3EccInjectFn(void *opaque, unsigned ram, uint32_t ctrl,
                             uint32_t row);

/*
 * DCC: the rate in Hz of a clock input now: @input 0 (DCC_CLKSRC0) or 1
 * (DCC_CLKSRC1), @src the selected source (input 0: 0-2, 3 the VBUS
 * clock; input 1: 0-8, 9 the VBUS clock). 0: the clock is not present.
 */
/*
 * An ECC wrapper's error on @row of RAM @ram: @ded uncorrected.  Also the
 * forced error of an inject only wrapper, which the RAM's user detects
 * itself (TRM 12.10.6.2.7.1.3).
 */
typedef void TIK3EccErrorFn(void *opaque, unsigned ram, uint32_t row,
                            bool ded);

/*
 * ECC aggregator: the row RAM @ram's user reads now. True with *@row set
 * for a RAM whose read enable is tied on (it reads its read address all
 * the time, TRM 12.1.1.3.4.1); false: the aggregator knows no reads of it.
 */
typedef bool TIK3EccRowFn(void *opaque, unsigned ram, uint32_t *row);

typedef uint64_t TIK3DccClkFn(void *opaque, unsigned input, unsigned src);
/*
 * DCC: the cycles clock input @input from source @src gives between
 * virtual times @ta and @tb (ns) beyond its rate's (TIK3DccClkFn) share
 * (a spread-spectrum PLL's triangle); same opaque as the rate's.
 */
typedef double TIK3DccDevFn(void *opaque, unsigned input, unsigned src,
                            int64_t ta, int64_t tb);

/* An ECC aggregator endpoint of TI's appendix sheet 9 */
typedef struct TIK3EccEndpoint {
    uint8_t edc;            /* 1 EDC interconnect, 0 ECC (RAM) wrapper */
    uint8_t inject_only;
    uint16_t row_width;     /* wrapper: bits per RAM row */
    uint32_t chk_first;     /* EDC: first checker group in the checker list */
    uint16_t chk_num;
} TIK3EccEndpoint;

typedef struct TIK3EccEpTable {
    const char *name;       /* the aggregator's QOM name in the SoC */
    const TIK3EccEndpoint *ep;
    unsigned num;
} TIK3EccEpTable;

/* A ROM test vector of TRM 5.5.27.1.1.3 (cms -1: the table gives none) */
typedef struct TIK3PbistRom {
    uint32_t ramt, csr;
    int32_t cms;
    uint16_t ca[4], cl[4], inc[4];
    uint32_t misr;
} TIK3PbistRom;

#define TI_K3_DCC_FIFO_DEPTH    4
#define TI_K3_MCRC_CHANNELS     4

typedef struct TIK3McrcChan {
    uint32_t pat_left;      /* data pattern counter (down) */
    uint32_t sec_cnt;       /* sector counter (up), within the block */
    uint8_t mode;           /* the mode the counters were started for */
    bool busy;
    bool crc_fresh;         /* CRC_REG written since the last compare */
    bool cursec_read;       /* CURSEC read since the last CRC fail */
    bool fail_latched;      /* CURSEC frozen by a CRC fail */
    bool secsig_unread;     /* Semi-CPU: SECSIG not read since its update */
    uint8_t tmo_phase;      /* 0 off, 1 watchdog pre-load, 2 block pre-load */
    int64_t tmo_deadline;   /* virtual ns */
} TIK3McrcChan;
struct TIK3SafetyState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;

    uint32_t regs[TI_K3_SAFETY_WORDS];
    uint32_t wrap[TI_K3_ECC_MAX_RAMS][TI_K3_ECC_WRAP_WORDS];

    /* properties */
    uint32_t misr;      /* LBIST: MISR after a run */
    uint32_t lbist_run_ns;  /* LBIST: "lbist-run-ns", a run's duration */
    int64_t lbist_end;      /* LBIST: virtual ns the running run ends */
    uint32_t num_rams;  /* ECC aggregator: STAT NUM_RAMS */
    uint32_t rev;       /* ECC aggregator: REV */
    int32_t ecc_info;   /* ECC aggregator: index in ti_k3_ecc_aggr_info */
    uint64_t pbist_faults;  /* PBIST: "test-fault-groups", RAM groups */
    uint64_t pbist_scr_reset;   /* PBIST: "scr-reset", SCR's sheet reset */

    qemu_irq irq[TI_K3_SAFETY_IRQS];
    const TIK3SafetyReg *map[TI_K3_SAFETY_WORDS];   /* sheet row per word */
    uint32_t sec_valid[TI_K3_ECC_MAX_STATUS];   /* ECC: status bits that exist */
    uint32_t ded_valid[TI_K3_ECC_MAX_STATUS];
    uint32_t nwords;    /* ECC: SEC/DED status words */
    bool unimp_logged;  /* the kind's unmodelled function logged once */

    TIK3EccInjectFn *inject;    /* ECC aggregator: see TIK3EccInjectFn */
    void *inject_opaque;
    TIK3EccErrorFn *error_fn;   /* ECC aggregator: see TIK3EccErrorFn */
    void *error_opaque;
    TIK3EccRowFn *row_fn;       /* ECC aggregator: see TIK3EccRowFn */
    void *row_opaque;

    /* ECC aggregator: endpoints (NULL: every one a full ECC wrapper) */
    char *ep_table;             /* property: name in ti_k3_ecc_ep_tables */
    const TIK3EccEndpoint *ep;
    unsigned ep_num;
    /* per endpoint pending counts: wrapper SEC, DED, parity; EDC COR, UNC,
     * INJ_COR, INJ_UNC (0-3 each) */
    uint8_t ecc_cnt[TI_K3_ECC_MAX_RAMS][4];
    uint32_t svbus_data;        /* the last serial read's data */
    /* ECC: SEC (0) / DED (1) pending bits set by software (status W1TS) */
    uint32_t ecc_sw_pend[2][TI_K3_ECC_MAX_STATUS];
    /*
     * a RAM behind an ECC wrapper, trapped while an injection is armed,
     * ECC generation is off (ECC_ENABLE 0) or rows hold no valid ECC
     */
    MemoryRegion *ecc_ram[TI_K3_ECC_MAX_RAMS];
    MemoryRegion *ecc_trap[TI_K3_ECC_MAX_RAMS];
    /* rows written with ECC_ENABLE 0 (no ECC of their data), per RAM;
     * not migrated (a migrated RAM reads its rows as good) */
    unsigned long *ecc_stale[TI_K3_ECC_MAX_RAMS];
    uint32_t ecc_stale_rows[TI_K3_ECC_MAX_RAMS];
    /* property "write-through": the wrappers run in write-through mode */
    bool ecc_write_through;
    /* RAMs read by their IP's model (ti_k3_ecc_aggr_set_ram_user()) */
    uint32_t ecc_ram_user[TI_K3_ECC_MAX_STATUS];

    /* DCC */
    QEMUTimer *timer;           /* DCC window end; MCRC timeouts */
    TIK3DccClkFn *dcc_clk;
    TIK3DccDevFn *dcc_dev;
    void *dcc_clk_opaque;
    bool dcc_run;
    int64_t dcc_t0;             /* virtual ns of the last (re)load */
    uint64_t dcc_hz[2];         /* the two clocks' rates at the load */
    uint32_t dcc_seed[3];       /* COUNT0, VALID0, COUNT1 at the load */
    uint32_t dcc_cnt[3];        /* the counts while stopped */
    uint32_t dcc_fifo[3][TI_K3_DCC_FIFO_DEPTH];
    uint8_t dcc_fifo_rd[3], dcc_fifo_num[3];

    /* MCRC */
    uint32_t mcrc_hz;           /* property: FICLK */
    int64_t mcrc_pwdn_t0;       /* virtual ns PWDN was set */
    TIK3McrcChan mcrc[TI_K3_MCRC_CHANNELS];
};

/* True if appendix sheet 9's endpoints of aggregator @name are known */
bool ti_k3_ecc_aggr_has_endpoints(const char *name);
void ti_k3_dcc_set_clk(TIK3SafetyState *s, TIK3DccClkFn *fn, void *opaque);
void ti_k3_dcc_set_clk_dev(TIK3SafetyState *s, TIK3DccDevFn *fn);
/* ECC aggregator: @mr is the RAM behind ECC wrapper endpoint @ram */
void ti_k3_ecc_aggr_set_ram(TIK3SafetyState *s, unsigned ram,
                            MemoryRegion *mr);

/*
 * ECC aggregator: the RAM behind ECC wrapper endpoint @ram is not memory
 * the CPU reaches but its IP's own storage, which the IP's model reads
 * row by row through ti_k3_ecc_aggr_ram_read(): an injection waits for
 * the next such read instead of being reported at once.
 */
void ti_k3_ecc_aggr_set_ram_user(TIK3SafetyState *s, unsigned ram);
/*
 * ECC aggregator: the IP reads @row of RAM @ram (set_ram_user), @v the
 * row's stored data (bit 0 its first bit): an armed injection for the row
 * is seen and logged as the wrapper logs it; returns the data the IP gets
 * (a forced DED: ECC_ERR_CTRL2's two bits flipped; a forced SEC: as
 * stored, corrected, unless ECC_CHECK is off).
 */
uint64_t ti_k3_ecc_aggr_ram_read(TIK3SafetyState *s, unsigned ram,
                                 uint32_t row, uint64_t v);

void ti_k3_ecc_aggr_set_inject(TIK3SafetyState *s, TIK3EccInjectFn *fn,
                               void *opaque);

/*
 * ECC aggregator: @fn is told of each error an ECC wrapper detects and
 * logs (ECC_CHECK on, not inject only) on an access of @row of its RAM
 * (ti_k3_ecc_aggr_set_ram()), or at once for a wrapper without one: the
 * wrapper's side band error signals to the RAM's user, such as M_CAN's
 * bit error input (TRM 12.4.4.3.6.1 "It has side band signals for error
 * notification", MCAN_CORE_IR[21] BEU). For an inject-only wrapper @fn is
 * told of each injected error instead: the IP's own ECC logic is the one
 * that detects it (TRM 12.10.6.2.7.1.3), and @fn is that logic.
 */
void ti_k3_ecc_aggr_set_error_fn(TIK3SafetyState *s, TIK3EccErrorFn *fn,
                                 void *opaque);

/*
 * ECC aggregator, for the owner of an injection (ti_k3_ecc_aggr_set_inject()):
 * the forced error of RAM @ram's wrapper is seen on @row, logged as the
 * wrapper logs it (ECC_ERR_STAT1 ECC_BIT1 = @bit, or ECC_ERR_CTRL2's when
 * @bit < 0); with @log false the force is only used up (ERROR_ONCE).
 */
void ti_k3_ecc_aggr_wrap_error(TIK3SafetyState *s, unsigned ram, uint32_t row,
                               int bit, bool log);
/* ECC aggregator: RAM @ram's wrapper register at @off (0x10..0x3b) */
uint32_t ti_k3_ecc_aggr_wrap_reg(TIK3SafetyState *s, unsigned ram,
                                 unsigned off);

/*
 * ECC aggregator: the RAMs whose read row @fn gives (TIK3EccRowFn); the
 * RAM's user calls ti_k3_ecc_aggr_row_changed() when RAM @ram's read row
 * changes, which is a read of the new row.
 */
void ti_k3_ecc_aggr_set_row_fn(TIK3SafetyState *s, TIK3EccRowFn *fn,
                               void *opaque);
void ti_k3_ecc_aggr_row_changed(TIK3SafetyState *s, unsigned ram);

#endif
