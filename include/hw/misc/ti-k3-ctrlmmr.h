/*
 * TI K3 CTRL_MMR stub
 *
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_CTRLMMR_H
#define HW_MISC_TI_K3_CTRLMMR_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_CTRLMMR "ti-k3-ctrlmmr"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3CtrlMmrState, TI_K3_CTRLMMR)

struct TIK3CtrlMmrState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    uint32_t devstat;
    uint32_t rst_src;
    uint32_t sec_mgr_sys_status;
    /*
     * Per-instance read-only registers: reg-values[i] is read at
     * reg-offsets[i]. They are looked up before the AM64x registers.
     */
    uint32_t num_reg_offsets;
    uint32_t *reg_offsets;
    uint32_t num_reg_values;
    uint32_t *reg_values;
    /*
     * Per-instance stored registers: rw-offsets[i] reads rw_values[i],
     * reset to rw-resets[i]; a write changes the bits of rw-masks[i].
     */
    uint32_t num_rw_offsets;
    uint32_t *rw_offsets;
    uint32_t num_rw_resets;
    uint32_t *rw_resets;
    uint32_t num_rw_masks;
    uint32_t *rw_masks;
    uint32_t num_rw_values;
    uint32_t *rw_values;
    /*
     * "rw-allowed" (optional, one per register): bit v set if the value v
     * of bits 2:0 is allowed (0: no check); another value written is
     * logged as LOG_GUEST_ERROR, once per register (allowed_logged).
     */
    /* Called after a guest write of an rw register (NULL: none) */
    /* FAULT_ATTR's ROUTEID and PRIVID of a faulting access, or NULL */
    void (*fault_ids)(MemTxAttrs attrs, bool write, uint16_t *routeid,
                      uint8_t *privid);
    void (*rw_notify)(void *opaque, hwaddr offset, uint32_t value);
    void *rw_notify_opaque;
    uint32_t num_rw_allowed;
    uint32_t *rw_allowed;
    /* "rw-w1c" (optional, one per stored register): write-1-to-clear bits */
    uint32_t num_rw_w1c;
    uint32_t *rw_w1c;
    /* "rw-w1s", "rw-share", "rw-andwith", "rw-unimp": see the .c header */
    uint32_t num_rw_w1s;
    uint32_t *rw_w1s;
    uint32_t num_rw_share;
    uint32_t *rw_share;
    uint32_t num_rw_andwith;
    uint32_t *rw_andwith;
    uint32_t num_rw_unimp;
    uint32_t *rw_unimp;
    int *rw_store;          /* value index of each rw register (rw-share) */
    int *rw_and;            /* rw-andwith index, -1 none */
    unsigned long *unimp_logged;
    const char **rw_names;  /* owned; entries static, NULL: no name */
    unsigned long *allowed_logged;
    /*
     * "rw-wrtlock" (optional, one per stored register): bits that, once
     * set in the stored value, make the register refuse writes until
     * reset (PADCONFIGn LOCK, bit 31).
     */
    uint32_t num_rw_wrtlock;
    uint32_t *rw_wrtlock;
    /*
     * "rw-once" (optional, one per stored register): nonzero for a
     * register that takes one write after each reset and refuses the
     * later ones (J784S4 MCU MAC_ID0/1, sheet 76: "may be written only
     * once after each module reset"); rw_written[i] is set by that write.
     */
    uint32_t num_rw_once;
    uint32_t *rw_once;
    uint32_t *rw_written;
    /* rw offset -> index + 1, for the lookup */
    GHashTable *rw_index;
    /*
     * One-shot values for the next reset (ti_k3_ctrlmmr_rw_next_reset()):
     * rw_next[i] replaces rw-resets[i] once if bit i of rw_next_set is set.
     */
    uint32_t *rw_next;
    unsigned long *rw_next_set;
    /*
     * "kick-partitions": bit p set gives partition p its LOCKp_KICK0/1
     * registers at p * 0x4000 + 0x1008/0x100c (TRM SPRUJ52E 5.1.2.3).
     * "lock-enforce": a locked partition refuses writes to its stored
     * registers (off: the kick state is kept and read back only).
     */
    uint32_t kick_partitions;
    bool lock_enforce;
    uint32_t kick0[8];
    uint32_t kick1[8];
    uint32_t unlocked;      /* bit p: partition p unlocked */
    /*
     * "reset-unlocked": the partitions that read unlocked after a reset
     * (bit p; ANDed with kick-partitions), the state a boot stage the
     * machine skips (TI's SPL mmr_unlock()) leaves; 0: all locked.
     */
    uint32_t reset_unlocked;
    /*
     * "err-regs": partition 0's interrupt and fault registers at
     * 0x1010-0x1030 (TRM SPRUJ52E 5.1.2.5) are modelled: LOCK_ERR (the
     * sheet's KICK_ERR), ADDR_ERR and PROXY_ERR are detected, the first
     * fault latched, ACCESS_ERR_0 (sysbus IRQ 0) = raw & enable.
     * "fault-base": the window's bus address, added to FAULT_ADDRESS.
     */
    bool err_regs;
    uint32_t fault_base;
    uint32_t intr_raw;
    uint32_t intr_en;
    uint32_t eoi;
    uint32_t fault_addr;
    uint32_t fault_type;
    uint32_t fault_attr;
    bool fault_valid;
    qemu_irq access_err;
    /*
     * "ipc": IPC_SETx (0x100 + 4x) and IPC_CLRx (0x180 + 4x) stored
     * registers are the IPC registers (TRM 5.1.2.6): not kick protected,
     * IPC_SETx[0] reads 0, GPIO out "ipc"[x] follows IPC_CLRx[0].
     */
    bool ipc;
    qemu_irq ipc_irq[32];
    /*
     * Register blocks of other models inside the window (the LBIST
     * blocks of partition 3), reached through the CTRL_MMR so its kick
     * lock, proxy addresses and claims apply (ti_k3_ctrlmmr_add_overlay).
     */
    struct {
        hwaddr base, size;
        MemoryRegion *mr;
    } overlay[32];
    unsigned num_overlays;
    /*
     * "rw-we" (optional, one per stored register): a write-enable bit;
     * the register's writable bits change only in a write with it set
     * (the bit itself is not stored). PMCTRL_SYS PMIC_EN.
     */
    uint32_t num_rw_we;
    uint32_t *rw_we;
    /*
     * "proxy-partitions": bit p set serves partition p's reg-* and rw-*
     * registers also at their Proxy1 address, offset + 0x2000.
     */
    uint32_t proxy_partitions;
    /* "am64-regs": serve DEVSTAT, MCU_RST_SRC and SEC_MGR_SYS_STATUS. */
    bool am64_regs;
    /* Word offsets whose write has been logged (LOG_UNIMP, once each). */
    unsigned long *write_logged;
};

/*
 * Names for the rw registers' -d unimp line (@names[i] for rw-offsets[i],
 * g_new'd array of static strings; the device frees the array).
 */
/*
 * @fn gives the Route ID and Priv ID of an access for FAULT_ATTR_STATUS
 * (sheet 76: FAULT_ROUTEID 19:8, FAULT_PRIVID 7:0); without one they
 * read 0.
 */
typedef void TIK3CtrlMmrFaultIds(MemTxAttrs attrs, bool write,
                                 uint16_t *routeid, uint8_t *privid);
void ti_k3_ctrlmmr_set_fault_ids(TIK3CtrlMmrState *s,
                                 TIK3CtrlMmrFaultIds *fn);
void ti_k3_ctrlmmr_set_rw_names(TIK3CtrlMmrState *s, const char **names);

/* @fn is called with the offset and new value after each rw write. */
void ti_k3_ctrlmmr_set_rw_notify(TIK3CtrlMmrState *s,
                                 void (*fn)(void *opaque, hwaddr offset,
                                            uint32_t value),
                                 void *opaque);

/*
 * Sets the @mask bits of rw register @offset to @value's, as another model
 * (the DMSC's firmware) writes it; no notifier call. False: no such
 * register.
 */
bool ti_k3_ctrlmmr_rw_set(TIK3CtrlMmrState *s, hwaddr offset,
                          uint32_t value, uint32_t mask);
/*
 * As ti_k3_ctrlmmr_rw_set() but for every bit of @mask, also the bits a
 * guest cannot write (status bits the SoC model drives).
 */
bool ti_k3_ctrlmmr_rw_force(TIK3CtrlMmrState *s, hwaddr offset,
                            uint32_t value, uint32_t mask);
/*
 * Register @offset reads @value after the next device reset instead of its
 * reset value (once): a status a warm reset keeps. Not migrated (set just
 * before a reset request).
 */
bool ti_k3_ctrlmmr_rw_next_reset(TIK3CtrlMmrState *s, hwaddr offset,
                                 uint32_t value);
/*
 * Stub register @offset now has a model (another device acts on it): its
 * accesses are no longer logged under -d unimp. False: no such register.
 */
bool ti_k3_ctrlmmr_rw_set_modelled(TIK3CtrlMmrState *s, hwaddr offset);
/* The stored value of rw register @offset; false if it is none. */
bool ti_k3_ctrlmmr_rw_get(TIK3CtrlMmrState *s, hwaddr offset,
                          uint32_t *value);
/*
 * Every rw register in [@lo, @hi) keeps its current value over the next
 * device reset (ti_k3_ctrlmmr_rw_next_reset() for each): registers a warm
 * reset does not reset (TRM SPRUJ52E 5.3.7.3 1d, the pad configuration).
 */
void ti_k3_ctrlmmr_keep_on_reset(TIK3CtrlMmrState *s, hwaddr lo, hwaddr hi);
/*
 * The next device reset is a power-on after all: every value set by
 * ti_k3_ctrlmmr_rw_next_reset() or ti_k3_ctrlmmr_keep_on_reset() is
 * dropped, the registers take their reset values.
 */
void ti_k3_ctrlmmr_next_reset_cold(TIK3CtrlMmrState *s);
/*
 * Serves @mr at window offset @offset (and at its Proxy1 address when
 * the partition is proxied): accesses go through the CTRL_MMR's kick
 * lock, claims and fault capture, then to @mr. Call before realize ends
 * or at machine init; at most 32.
 */
void ti_k3_ctrlmmr_add_overlay(TIK3CtrlMmrState *s, hwaddr offset,
                               MemoryRegion *mr);

#endif
