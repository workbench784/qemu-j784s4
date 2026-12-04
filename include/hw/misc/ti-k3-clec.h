/*
 * TI K3 Compute Cluster Level Event Controller (CLEC), register file
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_CLEC_H
#define HW_MISC_TI_K3_CLEC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_CLEC "ti-k3-clec"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3ClecState, TI_K3_CLEC)

#define TI_K3_CLEC_EVENTS       2048
#define TI_K3_CLEC_EVT_STRIDE   0x10000
#define TI_K3_CLEC_MMIO_SIZE    (TI_K3_CLEC_EVENTS * TI_K3_CLEC_EVT_STRIDE)
#define TI_K3_CLEC_FLAG_WORDS   (TI_K3_CLEC_EVENTS / 32)
/* SOC_EVENTS_OUT_LEVEL_k and ESM_EVENTS_OUT_LEVEL_k (TRM 9.2.2.1: 128) */
#define TI_K3_CLEC_SOC_OUTS     64
#define TI_K3_CLEC_ESM_OUTS     64
/* the sources of one ESM output (TRM Table 9-2: up to four aggregators) */
#define TI_K3_CLEC_ESM_SRCS     4
#define TI_K3_CLEC_ESM_SRC      "esm-src"   /* GPIO in k * 4 + i */
#define TI_K3_CLEC_SOC_OUT      "soc-out"   /* GPIO out k */
#define TI_K3_CLEC_ESM_OUT      "esm-out"   /* GPIO out k */
/*
 * C7X_COREPAC4..7_EVENT_OUT (appendix sheet 2: to C71SS0..3
 * MSMC_C7X_EVT_IN_0..5, a 6-bit event number): GPIO out "c7x-evt"
 * n * 64 + C7X_EVTNUM pulses once per event sent to C71SS n.
 */
#define TI_K3_CLEC_C7X_CORES    4
#define TI_K3_CLEC_C7X_EVTS     64
#define TI_K3_CLEC_C7X_EVT      "c7x-evt"
/*
 * The DRU and A72 event outputs (TRM 9.2.2.2.1 note: EXT_EVTNUM 128 and
 * up, RTMAP not looked at): GPIO out "dru-arm-evt" EXT_EVTNUM - 128
 * pulses once per event sent.
 */
#define TI_K3_CLEC_EXT_EVT_BASE 128
#define TI_K3_CLEC_EXT_EVTS     128
#define TI_K3_CLEC_EXT_EVT      "dru-arm-evt"

struct TIK3ClecState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    uint32_t mrr[TI_K3_CLEC_EVENTS];
    uint32_t gelrs;
    uint32_t gelrns;
    /* CLEC_EVT_GLOBAL_SET_FLAG_EFR_k: one pending flag per event */
    uint32_t efr[TI_K3_CLEC_FLAG_WORDS];
    /* the event inputs' levels (GPIO in j = event j) */
    uint32_t level[TI_K3_CLEC_FLAG_WORDS];
    /* CLEC_EVT_GLOBAL_DROP_FLAG_EDR_k: one dropped flag per event */
    uint32_t edr[TI_K3_CLEC_FLAG_WORDS];
    /* the ESM sources' levels, bit i of esm_src[k] = GPIO in k * 4 + i */
    uint8_t esm_src[TI_K3_CLEC_ESM_OUTS];
    uint64_t soc_out;           /* the SoC outputs' levels */
    uint64_t esm_out;           /* the ESM outputs' levels */
    qemu_irq soc_irq[TI_K3_CLEC_SOC_OUTS];
    qemu_irq esm_irq[TI_K3_CLEC_ESM_OUTS];
    qemu_irq c7x_irq[TI_K3_CLEC_C7X_CORES * TI_K3_CLEC_C7X_EVTS];
    qemu_irq ext_irq[TI_K3_CLEC_EXT_EVTS];
    bool updating, update_again;    /* re-entry (SoC out loops back in) */
    /* the SoC's word on a master without a security state (NULL: none) */
    bool (*secure_master)(MemTxAttrs attrs, hwaddr addr, bool write);
};

/*
 * @fn(attrs, addr, write) true: the master of a non-secure access
 * (MemTxAttrs.secure clear) to @addr (an offset in the CLEC) is secure to
 * the CLEC's MRR.S check all the same.
 */
void ti_k3_clec_set_secure_fn(TIK3ClecState *s,
                              bool (*fn)(MemTxAttrs, hwaddr, bool));

#endif
