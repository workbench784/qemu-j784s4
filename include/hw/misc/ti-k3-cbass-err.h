/*
 * TI K3 CBASS null-error reporting registers (<CBASS>_ERR)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_CBASS_ERR_H
#define HW_MISC_TI_K3_CBASS_ERR_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_CBASS_ERR "ti-k3-cbass-err"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3CbassErr, TI_K3_CBASS_ERR)

#define TI_K3_CBASS_ERR_SIZE 0x400
/* GPIO output: high while an error is held (ERR_INTR_RAW_STAT bit 0) */
#define TI_K3_CBASS_ERR_OUT "err"

/* What a null error records (EXCEPTION_LOGGING_DATA0-3). */
typedef struct TIK3CbassErrInfo {
    uint64_t addr;
    uint16_t routeid;
    uint8_t privid;
    bool write;
    bool secure;
    bool priv;
    bool debug;
    bool cacheable;         /* MemTxAttrs.cacheable: DATA2 CACHEABLE */
    unsigned bytecnt;
} TIK3CbassErrInfo;

struct TIK3CbassErr {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    qemu_irq err_out;       /* TI_K3_CBASS_ERR_OUT */

    uint32_t pid;           /* property "pid": ERR_PID */
    uint32_t dest_id;
    uint32_t hdr[2];
    uint32_t data[4];
    uint32_t raw;
    uint32_t enable;
    uint32_t eoi;
    uint32_t held;          /* null errors not logged while one was held */
};

/*
 * Log a null error (CODE 0, CBASS decode error) and raise the interrupt
 * if enabled. False if an error is already held: nothing is logged.
 */
bool ti_k3_cbass_err_capture(TIK3CbassErr *s, const TIK3CbassErrInfo *e);

#endif
