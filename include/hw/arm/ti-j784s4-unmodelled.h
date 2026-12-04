/*
 * TI J784S4: the unmodelled parts of the SoC's map
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_TI_J784S4_UNMODELLED_H
#define HW_ARM_TI_J784S4_UNMODELLED_H

#include "hw/core/qdev.h"
#include "qom/object.h"
#include "system/memory.h"
#include "hw/misc/ti-k3-cbass-err.h"
#include "hw/misc/ti-k3-cbass-isc.h"
#include "hw/misc/ti-j784s4-modss-isc.h"
#include "hw/arm/ti-j784s4-alias-map.h"
#include "qemu/thread.h"
#include "qemu/notify.h"

#define TYPE_TI_J784S4_UNMODELLED "ti-j784s4-unmodelled"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4Unmodelled, TI_J784S4_UNMODELLED)

/* What an access to an unmodelled region does. */
typedef enum {
    TI_J784S4_UNMOD_LOG,    /* read 0, write ignored, -d unimp logs it */
    TI_J784S4_UNMOD_FAULT,  /* a bus error back to the master */
    TI_J784S4_UNMOD_STOP,   /* log, then stop the VM (RUN_STATE_DEBUG) */
    TI_J784S4_UNMOD__MAX,
} TIJ784S4UnmodPolicy;

/* The CBASSes whose null errors the catch-all reports (ti-k3-cbass-err). */
enum {
    TI_J784S4_UNMOD_CBASS_MAIN,
    TI_J784S4_UNMOD_CBASS_MCU,
    TI_J784S4_UNMOD_CBASS_WKUP,
    TI_J784S4_UNMOD_CBASS_NUM,
};

/* What a region is. */
typedef enum {
    TI_J784S4_UNMOD_HOLE,       /* nothing in the TRM's map */
    TI_J784S4_UNMOD_BLOCK,      /* a block of the map, not modelled */
    TI_J784S4_UNMOD_EXTERNAL,   /* a window that leaves the SoC */
} TIJ784S4UnmodKind;

/* A named part of the map: its policy and what it saw. */
typedef struct TIJ784S4UnmodEntry {
    const char *name;
    hwaddr base;
    uint64_t size;
    TIJ784S4UnmodKind kind;
    TIJ784S4UnmodPolicy policy;
    uint64_t reads;
    uint64_t writes;
} TIJ784S4UnmodEntry;

/* A dtb-named block or bus window: a region of its own. */
typedef struct TIJ784S4UnmodRegion {
    MemoryRegion mr;
    TIJ784S4Unmodelled *s;
    TIJ784S4UnmodEntry e;
} TIJ784S4UnmodRegion;

/*
 * The TRM's map flattened: [start, next segment's start) is answered by
 * entry @idx of trm (the smallest TRM region there), or by the hole (-1).
 */
typedef struct TIJ784S4UnmodSegment {
    hwaddr start;
    int32_t idx;
} TIJ784S4UnmodSegment;

/* What the MMIO capture records (ti-j784s4-capture.c). */
typedef struct TIJ784S4CaptureSel {
    uint8_t *seg;           /* per segment: 0 not named, 1 in, 2 out */
    size_t n_seg;
    bool unmod;             /* every access no model answers */
    GArray *ranges;         /* of TIJ784S4CaptureRange */
    uint64_t n_in;          /* segments in */
    char *blocks;
    char *ranges_str;
} TIJ784S4CaptureSel;

/* The MMIO capture (docs/j784s4/soc/model-structure.md). */
typedef struct TIJ784S4Capture {
    /* properties */
    char *file;             /* capture-file: where to record; none: off */
    char *format;           /* capture-format: jsonl (default) or bin */
    char *blocks;           /* capture-blocks: globs, "unmodelled", -glob */
    char *ranges;           /* capture-ranges: BASE+SIZE or BASE-END */
    bool start;             /* capture-start: record from the start: on */

    QemuMutex lock;         /* the file, the counters and the name ids */
    FILE *f;
    char *cur_file;
    bool bin;
    bool active;
    uint64_t records;
    GHashTable *ids;        /* bin: name -> id + 1 */
    TIJ784S4CaptureSel *sel;
    GPtrArray *old_sels;    /* replaced selections, freed at exit */
    /* regions outside the system memory that its aliases map: first start */
    TIJ784S4AliasTable *aliases;
    Notifier init_done;
    Notifier exit;
} TIJ784S4Capture;

/*
 * The out-of-scope alarm (ti-j784s4-offscope.c,
 * docs/j784s4/soc/model-structure.md).
 */
struct TIJ784S4OffscopeRange;
struct TIJ784S4OffscopeStat;
typedef struct TIJ784S4Offscope {
    bool alarm;             /* property offscope-alarm: on by default */
    QemuMutex lock;         /* the counters and the registers seen */
    struct TIJ784S4OffscopeRange *ranges;   /* sorted, apart */
    size_t n_ranges;
    hwaddr max_end;
    /* regions outside the system memory that its aliases map there */
    TIJ784S4AliasTable aliases;
    struct TIJ784S4OffscopeStat *stat;      /* one per block */
    GHashTable *words;      /* word address -> what it saw */
    uint64_t total;
    Notifier init_done;
} TIJ784S4Offscope;

struct TIJ784S4Unmodelled {
    DeviceState parent_obj;

    /* properties */
    char *policy;           /* blocks and external windows: log */
    char *hole_policy;      /* holes: fault (a bus error, as before) */
    char *override;         /* NAME=POLICY[,NAME=POLICY...], NAME a glob */
    char *map_file;         /* where the flat map goes, for the plugin */
    bool null_err;          /* hole accesses logged as null errors: on */
    /* the CBASS null-error loggers: MAIN_CBASS0, MCU_CBASS0, WKUP_CBASS0 */
    TIK3CbassErr *cbass_err[TI_J784S4_UNMOD_CBASS_NUM];

    TIJ784S4UnmodPolicy policy_v;
    TIJ784S4UnmodPolicy hole_policy_v;
    GPtrArray *overrides;   /* of TIJ784S4UnmodOverride */
    GPtrArray *regions;     /* of TIJ784S4UnmodRegion (dtb-named) */
    Notifier init_done;

    /* the TRM's map and the hole: one region under everything */
    MemoryRegion catchall;
    TIJ784S4UnmodEntry *trm;        /* one per TRM region, table order */
    size_t n_trm;
    TIJ784S4UnmodEntry hole;
    TIJ784S4UnmodSegment *segs;     /* sorted by start, segs[0].start 0 */
    size_t n_segs;

    TIJ784S4Capture cap;
    TIJ784S4Offscope off;

    /* TI's reset values of the stubbed blocks: one per table row */
    uint32_t *stub_val;
    uint32_t n_stub;
};

/* Who made an access (ti_j784s4_who). */
typedef enum {
    TI_J784S4_WHO_DMA,      /* a DMA master with a TI Route ID */
    TI_J784S4_WHO_CPU,      /* an A72 or an R5 core */
    TI_J784S4_WHO_QTEST,    /* qtest's own access */
    TI_J784S4_WHO_REQ,      /* a master with another requester_id */
    TI_J784S4_WHO_UNKNOWN,  /* none of these: dma/unknown */
} TIJ784S4WhoKind;

typedef struct TIJ784S4Who {
    TIJ784S4WhoKind kind;
    char name[24];          /* a72-N, mcu-r5f0-N, main-r5fK-N, qtest */
    const char *module;     /* DMA: TI's module and interface, or NULL */
    const char *iface;
    int cpu_index;          /* CPU: QEMU's cpu index, else -1 */
    uint64_t pc;            /* CPU: the PC of the access */
    bool pc_exact;          /* from TCG's unwind data (else the TB's) */
    int el;                 /* CPU: exception level */
    bool secure;            /* MemTxAttrs.secure */
    uint16_t routeid;       /* TI Route ID, 0 if none */
    uint8_t privid;         /* TI Priv ID, 0 if none */
    uint16_t requester;     /* REQ: MemTxAttrs.requester_id */
} TIJ784S4Who;

/*
 * Who made the access now being dispatched with @attrs (a write if
 * @write): a TI Route ID in the attributes first, then the CPU running,
 * then qtest. Called from within a MemoryRegion access.
 */
void ti_j784s4_who(MemTxAttrs attrs, bool write, TIJ784S4Who *w);

/*
 * The secure bit @w issues into its ISC (before the ISC's SEC/NONSEC):
 * an MCU R5F core's set, a MAIN R5F core's clear (the model's reading,
 * HW-VERIFY at the definition), every other master's MemTxAttrs.secure.
 * The one input
 * of both the firewall and null-error path (ti_j784s4_unmod_who()) and
 * the CLEC's MRR.S check (ti-j784s4.c ti_j784s4_clec_secure()).
 */
bool ti_j784s4_who_issued_secure(const TIJ784S4Who *w, MemTxAttrs attrs);

/*
 * The A72 cores' Priv IDs in ti_j784s4_who() follow @cc's CPU_PRIVID
 * registers (NULL: Priv ID 1, system firmware's).
 */
struct TIJ7CcPrividState;
void ti_j784s4_who_set_cc_privid(struct TIJ7CcPrividState *cc);

/*
 * The originator of an access: its description into @line (NULL: none)
 * and its Route ID, Priv ID, secure, privilege and debug into @e (the
 * CBASS null error loggers and the firewalls, ti-j784s4-fwl.c), after
 * the master's ISC where the model knows it (@e->addr is the address the
 * ISC matches); returns
 * its kind (TI_J784S4_WHO_REQ and _UNKNOWN: no modelled master).
 */
TIJ784S4WhoKind ti_j784s4_unmod_who(GString *line, MemTxAttrs attrs,
                                    bool write, TIK3CbassErrInfo *e);

/*
 * The CBASS ISCs whose settings ti_j784s4_unmod_who() applies to the
 * masters it knows the ISC of, and whose CBASS null-error loggers take a
 * DMA master's hole access (hw/misc/ti-k3-cbass-isc.c).
 */
void ti_j784s4_unmodelled_set_isc(TIK3CbassIsc *isc);

/* Those CBASS ISCs (NULL before ti_j784s4_unmodelled_set_isc()) */
TIK3CbassIsc *ti_j784s4_unmodelled_isc(void);

/*
 * The NAVSS MODSS DMSC-side ISCs (proxies, secure proxies, MCU ring
 * accelerator; hw/misc/ti-j784s4-modss-isc.c), applied by
 * ti_j784s4_unmod_who() to the masters of their ports.
 */
void ti_j784s4_unmodelled_set_modss_isc(TIJ784S4ModssIsc *isc);

/*
 * The sub-CBASS null-error loggers that take a hole between two of their
 * CBASS's targets (hw/arm/ti-j784s4-cbass-targets.c.inc): how many, the
 * SoC child name of logger @i, and its device, set by the SoC.
 */
size_t ti_j784s4_unmodelled_num_sub_err(void);
const char *ti_j784s4_unmodelled_sub_err_dev(size_t i);
void ti_j784s4_unmodelled_set_sub_err(size_t i, TIK3CbassErr *err);

/*
 * The part of the machine's map holding @addr: the smallest TRM region
 * (SPRUJ52E Tables 2-1 to 2-3), or the hole; its segment number in
 * *@seg (for ti_j784s4_unmodelled_seg_*), its name and base. False before
 * the TRM map is built.
 */
bool ti_j784s4_unmodelled_lookup(TIJ784S4Unmodelled *s, hwaddr addr,
                                 size_t *seg, const char **name,
                                 hwaddr *base);

/* The segments [first, last] that [@base, @base + @size) covers. */
bool ti_j784s4_unmodelled_seg_range(TIJ784S4Unmodelled *s, hwaddr base,
                                    uint64_t size, size_t *first,
                                    size_t *last);

/*
 * Cover [@base, @base + @size) of @mr with a region named @name at
 * @priority. The device must be realized.
 */
void ti_j784s4_unmodelled_add(TIJ784S4Unmodelled *s, MemoryRegion *mr,
                              const char *name, hwaddr base, uint64_t size,
                              TIJ784S4UnmodKind kind, int priority);
/*
 * An access passed on by a model overlaying part of an unmodelled block:
 * handled as the smallest unmodelled region at @addr (or the catch-all).
 */
MemTxResult ti_j784s4_unmodelled_dispatch(TIJ784S4Unmodelled *s,
                                          hwaddr addr, bool write,
                                          uint64_t *value, unsigned size,
                                          MemTxAttrs attrs);

/*
 * The TRM's map (SPRUJ52E Tables 2-1 to 2-3) and the hole: one region
 * below everything else in @mr over the whole 48-bit space, which looks
 * the address up in the flattened table per access.
 */
/*
 * The Route ID and Priv ID of the originator of an access (a DMA master's
 * Route ID in @attrs, else the running CPU; 0 for qtest and unknown), as
 * the unmodelled regions' error records give them.
 */
void ti_j784s4_access_ids(MemTxAttrs attrs, bool write, uint16_t *routeid,
                          uint8_t *privid);
void ti_j784s4_unmodelled_add_trm_map(TIJ784S4Unmodelled *s, MemoryRegion *mr);
/* Back to TI's reset values in the stubbed blocks (a MAIN-domain reset) */
void ti_j784s4_unmodelled_reset_stubs(TIJ784S4Unmodelled *s);

/* The MMIO capture (ti-j784s4-capture.c): properties, start at init. */
void ti_j784s4_capture_init(TIJ784S4Unmodelled *s);
void ti_j784s4_capture_realize(TIJ784S4Unmodelled *s, Error **errp);

/* The out-of-scope alarm (ti-j784s4-offscope.c): properties, hook. */
void ti_j784s4_offscope_init(TIJ784S4Unmodelled *s);
void ti_j784s4_offscope_realize(TIJ784S4Unmodelled *s, Error **errp);

#endif
