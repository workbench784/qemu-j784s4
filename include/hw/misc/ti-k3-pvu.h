/*
 * TI K3 NAVSS Peripheral Virtualization Unit (PVU), with the two timeout
 * gaskets of the J784S4's PVU0. Behaviour, sources and limits:
 * hw/misc/ti-k3-pvu-core.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_PVU_H
#define HW_MISC_TI_K3_PVU_H

#include "hw/core/sysbus.h"
#include "exec/memattrs.h"
#include "qom/object.h"

#define TI_K3_PVU_NUM_TLBS      64      /* CONFIG.TLBS, Table 5-85 */
#define TI_K3_PVU_NUM_ENTRIES   8       /* CONFIG.TLB_ENTRIES */
#define TI_K3_PVU_TLB_STRIDE    0x1000  /* TLB j at j x 4 KB (HW-VERIFY) */
#define TI_K3_PVU_MMRS_SIZE     0x1000
#define TI_K3_PVU_TLB_SIZE      0x40000
#define TI_K3_PVU_TLB64K_SIZE   0x400000
#define TI_K3_PVU_TOG_SIZE      0x400

/* Register blocks of the generated table (ti-k3-pvu-regs.c.inc) */
enum {
    TI_K3_PVU_BLK_MMRS,
    TI_K3_PVU_BLK_TLB,
    TI_K3_PVU_BLK_SRC_TOG,
    TI_K3_PVU_BLK_CFG_TOG,
};

/* The two gaskets (PVU0 only) */
enum { TI_K3_PVU_TOG_SRC, TI_K3_PVU_TOG_CFG, TI_K3_PVU_NUM_TOGS };

#define TI_K3_PVU_MMRS_WORDS    (0x154 / 4)
#define TI_K3_PVU_TOG_WORDS     (0x4c / 4)

/*
 * One transaction as it reaches the PVU (the CBA bus signals TRM 8.3.2
 * names): @atype 1 marks an intermediate (virtual) address, the only
 * kind the PVU translates; @chan_class is chanID bits 11:10 (the DMA
 * class, 8.3.2.6); @priv 1 supervisor, 0 user (priv[0]); @exec an
 * instruction fetch (dtype[0] = 1); @pfable a prefetchable access.
 * @route_id and @priv_id only go into the fault log.
 */
typedef struct TIK3PvuTxn {
    uint64_t addr;
    uint32_t len;
    uint16_t virtid;
    uint8_t chan_class;
    uint8_t atype;
    bool write;
    bool exec;
    bool priv;
    bool secure;
    bool pfable;
    uint8_t priv_id;
    uint16_t route_id;
} TIK3PvuTxn;

typedef enum TIK3PvuOutcome {
    TI_K3_PVU_PASSED,       /* not translated (atype != 1, PVU/TLB off) */
    TI_K3_PVU_TRANSLATED,
    TI_K3_PVU_FAULTED,      /* flushed: a later slave returns a bus error */
} TIK3PvuOutcome;

/* Fault codes (EXCEPTION_LOGGING_HEADER1.CODE) */
enum {
    TI_K3_PVU_CODE_MISS = 0,
    TI_K3_PVU_CODE_VIRTID = 1,
    TI_K3_PVU_CODE_READ = 3,
    TI_K3_PVU_CODE_WRITE = 4,
    TI_K3_PVU_CODE_EXEC = 5,
    TI_K3_PVU_CODE_PREFETCH = 6,
    TI_K3_PVU_CODE_FLUSH = 0xff,    /* the SRC gasket flushed it (no log) */
};

typedef struct TIK3PvuResult {
    TIK3PvuOutcome outcome;
    uint64_t addr;          /* the output address */
    uint8_t atype;          /* the output atype */
    bool secure;            /* after SEC_DEM */
    int tlb;                /* the TLB that matched (or was disabled), -1 */
    int entry;              /* the entry that matched, -1 */
    uint8_t code;           /* TI_K3_PVU_CODE_* when FAULTED */
    bool logged;            /* the fault went into the log */
} TIK3PvuResult;

/* Everything the guest sees; no QOM, so a unit test can run it. */
typedef struct TIK3PvuCore {
    /* configuration */
    uint8_t src_id;         /* HEADER0.SRC_ID (Table 5-85: 16 / 17) */
    bool has_tog;           /* PVU0's two gaskets */
    void (*set_irq)(void *opaque, bool level);
    /* a gasket's error output (ERR != 0), PVU0 only */
    void (*set_tog_irq)(void *opaque, int tog, bool level);
    void *opaque;
    /* state */
    uint32_t mmrs[TI_K3_PVU_MMRS_WORDS];
    uint32_t chain[TI_K3_PVU_NUM_TLBS];
    /*
     * word w (0..7) of entry k at [k * 8 + w], at 0x20 + 0x20 k + 4 w of
     * the TLB (ENTRY3 and ENTRY7 reserved)
     */
    uint32_t entry[TI_K3_PVU_NUM_TLBS][TI_K3_PVU_NUM_ENTRIES * 8];
    uint32_t tog[TI_K3_PVU_NUM_TOGS][TI_K3_PVU_TOG_WORDS];
    bool irq_level;
    bool tog_level[TI_K3_PVU_NUM_TOGS];
} TIK3PvuCore;

void ti_k3_pvu_core_reset(TIK3PvuCore *c);
/* @off a byte offset in the block; @bm the bytes written (0xff per lane) */
uint32_t ti_k3_pvu_mmrs_read(TIK3PvuCore *c, uint32_t off);
void ti_k3_pvu_mmrs_write(TIK3PvuCore *c, uint32_t off, uint32_t val,
                          uint32_t bm);
uint32_t ti_k3_pvu_tlb_read(TIK3PvuCore *c, uint32_t off);
void ti_k3_pvu_tlb_write(TIK3PvuCore *c, uint32_t off, uint32_t val,
                         uint32_t bm);
uint32_t ti_k3_pvu_tog_read(TIK3PvuCore *c, int tog, uint32_t off);
void ti_k3_pvu_tog_write(TIK3PvuCore *c, int tog, uint32_t off,
                         uint32_t val, uint32_t bm);
/* the gasket is in flush mode (FLUSH.FL = Fh) */
bool ti_k3_pvu_tog_flushing(TIK3PvuCore *c, int tog);
/*
 * an access of @size bytes at @addr to the gaskets' self-test target:
 * true when an armed gasket timed it out (logged; answer a bus error)
 */
bool ti_k3_pvu_tog_timeout(TIK3PvuCore *c, uint64_t addr, unsigned size,
                           bool write);
/* register name at @off of @blk, NULL for a reserved word */
const char *ti_k3_pvu_reg_name(int blk, uint32_t off);
void ti_k3_pvu_translate(TIK3PvuCore *c, const TIK3PvuTxn *t,
                         TIK3PvuResult *r);

#define TYPE_TI_K3_PVU "ti-k3-pvu"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PvuState, TI_K3_PVU)

struct TIK3PvuState {
    SysBusDevice parent_obj;

    MemoryRegion mmrs;      /* IO_PVUx_CFG_MMRS, 4 KB */
    MemoryRegion tlb;       /* IO_PVUx_CFG_TLBIF_TLB, 256 KB */
    MemoryRegion tlb64k;    /* ALIAS64K_IO_PVUx_CFG_TLBIF_TLB, 4 MB */
    MemoryRegion tog[TI_K3_PVU_NUM_TOGS];   /* PVU0_SRC/CFG_TOG_CFG, 1 KB */
    qemu_irq irq;           /* EXP_INTR */
    qemu_irq tog_irq[TI_K3_PVU_NUM_TOGS];   /* the gaskets' error levels */

    TIK3PvuCore core;
    char *probe_result;     /* the "translate" property's last answer */
};

/*
 * A DMA master's access through the PVU (@t's addr, len, direction and
 * signals): translated and done on the system address space with
 * @attrs (secure as the PVU leaves it); a faulted access reads zeros
 * and returns MEMTX_ERROR, as TI's later slave flushes it (8.3.2.9).
 */
MemTxResult ti_k3_pvu_dma_rw(TIK3PvuState *s, const TIK3PvuTxn *t,
                             void *buf, MemTxAttrs attrs);

#endif
