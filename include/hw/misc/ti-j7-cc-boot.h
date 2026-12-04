/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 compute cluster boot and power control registers
 * (COMPUTE_CLUSTERHP0_DMSC_BOOT, 0x45A00000).
 */
#ifndef HW_MISC_TI_J7_CC_BOOT_H
#define HW_MISC_TI_J7_CC_BOOT_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"
#include "hw/misc/ti-dmsc.h"

#define TYPE_TI_J7_CC_BOOT "ti-j7-cc-boot"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7CcBootState, TI_J7_CC_BOOT)

#define TI_J7_CC_BOOT_SIZE    0x10000   /* TRM Table 2-1: 64 KB */
#define TI_J7_CC_BOOT_NCOMMON 14        /* 0x00-0x34 */
#define TI_J7_CC_BOOT_NPORTS  8         /* a page each at 0x1000 (n + 1) */
#define TI_J7_CC_BOOT_NPORT   14        /* 0x00-0x34 of a port's page */
/*
 * FFI timeout gaskets (GPIO out "ffi-timed-out"): line n is MSMC port n's
 * (PM_FFI_CONFIGn), line 8 + k DRUk's (PM_FFI_DRUk_CONFIG, k 0-9).
 * GPIO in "ffi-hang" (same lines) is the far side of that interface not
 * answering (a test input: no master or slave hangs in QEMU otherwise).
 */
#define TI_J7_CC_BOOT_FFI_DRU0 8
#define TI_J7_CC_BOOT_NFFI     18

struct TIJ7CcBootState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    uint32_t common[TI_J7_CC_BOOT_NCOMMON];
    uint32_t port[TI_J7_CC_BOOT_NPORTS][TI_J7_CC_BOOT_NPORT];
    bool warned;                /* LOG_UNIMP once */
    uint32_t ffi_timed_out;     /* the gaskets' sticky timeouts, by line */
    qemu_irq ffi_out[TI_J7_CC_BOOT_NFFI];
    uint32_t ffi_hang;          /* "ffi-hang" input levels, by line */
    /* a gasket's counter expiry (virtual ns), -1 while it does not count */
    int64_t ffi_deadline[TI_J7_CC_BOOT_NFFI];
    QEMUTimer *ffi_timer;       /* at the earliest ffi_deadline */
    /*
     * The DMSC whose A72 cores ports 0 and 1 hold (link "dmsc"): their
     * RST_VEC registers are its boot vectors, PM_STATUS follows its cores.
     * NULL: the registers are stored only.
     */
    TIDmscState *dmsc;
};

#endif /* HW_MISC_TI_J7_CC_BOOT_H */
