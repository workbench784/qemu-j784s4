/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 CTRL_MMR stub
 *
 * Minimal AM64x control MMR model: selected boot, reset-source and
 * security-status registers are configurable; other reads return zero
 * (logged as LOG_UNIMP on each read), writes outside the stored registers
 * below are ignored (logged as LOG_UNIMP once per word offset, since boot
 * firmware writes the lock-kick and pad-config registers many times). Log
 * lines start with the instance's canonical QOM path.
 *
 * Other K3 SoCs give each instance its own table of read-only registers
 * ("reg-offsets"/"reg-values", e.g. the J784S4's WKUP JTAGID) and may turn
 * the three AM64x registers off ("am64-regs" = false).
 *
 * Stored registers ("rw-offsets", "rw-resets", "rw-masks", one entry per
 * register): a write sets the bits of the mask and keeps the others at
 * their reset value, a read returns the stored value; device reset
 * restores the resets, and the values migrate. For the J784S4 (QEMU
 * hw/arm/ti-j784s4.c) these are the Ethernet port mode registers that
 * Linux's phy-gmii-sel writes (MCU_ENET_CTRL, CPSW2_ENET1_CTRL and
 * ENETn_CTRL; register spreadsheet J784S4_Registers_Public_20250808.xlsx,
 * sheet 76_CTRL_MMR0, measured); the MAC_ID0/1 efuse copies are
 * write-once registers ("rw-once") the SoC fills from its eFuse values.
 * "rw-allowed" (optional; if given, one entry per stored register) checks
 * a stored register against the board configuration: an entry is a
 * bitmask of values, bit v set if bits 2:0 may hold v, 0 for no check.
 * A written value outside it is kept but logged as LOG_GUEST_ERROR, once
 * per register. The J784S4 sets it for its port mode registers from the
 * machine's <cpsw>-port<n>-mode: the port mode select values
 * phy-gmii-sel writes for that mode; the SerDes lane registers stay
 * unchecked.
 * "rw-w1c" (optional; if given, one entry per stored register): bits a
 * write of 1 clears and a write of 0 keeps (status bits the model sets
 * with ti_k3_ctrlmmr_rw_set(), e.g. the J784S4's RESET_SRC_STAT).
 * Access sizes below a word reach a stored register's bytes (a model
 * choice: not found in TRM SPRUJ52E 5.1, grep for access widths, byte
 * or partial accesses: none; the workbook gives 32-bit registers only;
 * Linux's regmap uses 32-bit accesses).
 * Proxy addresses ("proxy-partitions", bit p for partition p): TRM
 * SPRUJ52E 5.1.2.1 (Tables 5-1 to 5-3) and 5.1.2.4: each 16 KiB
 * partition has its registers at a Proxy0 address (first 8 KiB, the
 * normal one) and again at a Proxy1 address (second 8 KiB); both reach
 * the same register, Proxy1 also gives exclusive write control once a
 * Px_CLAIMy bit is set (the register then is read-only at Proxy0). For a
 * partition in the mask, the per-instance registers (reg-* and rw-*) are
 * also served at their offset + 0x2000, the same storage, and an rw
 * notifier sees the Proxy0 offset. Claims: with bit (o mod 128) / 4 of
 * the partition's claim register y = (o mod 16384) / 128 set (the stored
 * register at p * 0x4000 + 0x1100 + 4y, CLAIMREG_Pp_Ry_READONLY, the
 * value of CLAIMREG_Pp_Ry at its Proxy1 address), a write through the
 * Proxy0 address is refused and raises PROXY_ERR; Proxy1 writes.
 * Kick protection ("kick-partitions", bit p for partition p; TRM SPRUJ52E
 * 5.1.2.3): LOCKp_KICK0 at p * 0x4000 + 0x1008 and LOCKp_KICK1 at
 * + 0x100c store what is written (sheet 76: 31:0 R/W, reset 0); KICK0
 * bit 0 reads UNLOCKED. Writing 68EF3490h to KICK0 and then D172BC5Ah to
 * KICK1 unlocks the partition, any other value written to either locks
 * it; reset locks all. With "lock-enforce" a locked partition refuses
 * writes to its stored registers (LOG_GUEST_ERROR); without it (default)
 * the state is kept and read back only. "reset-unlocked" (bit p) gives
 * the partitions that read unlocked after reset (the J784S4 board's
 * stand-in for TI's SPL when the machine does not run it). Not locked:
 * the kick registers and the IPC registers ("ipc", TRM 5.1.2.3), no
 * others: partition 0's interrupt and fault registers and the claim
 * registers are under their partition's lock (the text read literally).
 * Read-back of
 * KICK0's key bits 31:1 as written is a reading of the sheet's R/W, not
 * measured.
 * Errors and faults ("err-regs", TRM 5.1.2.5, Table 5-4; sheet 76
 * intr_raw_status ... fault_clear at 0x1010-0x1030): a write to a locked
 * partition sets KICK_ERR (bit 2, the TRM's LOCK_ERR), an access to an
 * offset with no register ADDR_ERR (1), a claimed write PROXY_ERR (3);
 * PROT_ERR (0) only by software (no privilege check is modelled). The raw
 * flag is set even when not enabled; INTR_RAW_STATUS R/W1TS,
 * INTR_ENABLED_STATUS_CLEAR raw & enable, W1C clearing raw; INTR_ENABLE
 * R/W1TS and INTR_ENABLE_CLEAR R/W1TC read the enables; EOI 7:0 stored;
 * the first fault's address ("fault-base" + offset), FAULT_TYPE (sheet's
 * encoding, FAULT_NS from the access) latched until FAULT_CLEAR[0];
 * FAULT_ATTR ROUTEID and PRIVID of the access from the SoC's
 * ti_k3_ctrlmmr_set_fault_ids() function (XID 0). Sysbus IRQ 0
 * (ACCESS_ERR_0) = raw & enable != 0.
 * IPC ("ipc", TRM 5.1.2.6): the stored IPC_SETx/IPC_CLRx pairs at 0x100 +
 * 4x / 0x180 + 4x; IPC_SETx[0] reads 0 (sheet: "Read returns 0"); GPIO
 * out "ipc"[x] is IPC_CLRx[0].
 * Overlays (ti_k3_ctrlmmr_add_overlay()): other models' blocks in the
 * window (the J784S4's LBIST blocks) reached through these checks.
 * "rw-we" (optional, one per stored register): a write-enable bit that
 * must be 1 in the same write for the writable bits to change.
 * "rw-wrtlock" (optional, one per stored register): bits that once set
 * make the register refuse writes until reset (PADCONFIGn bit 31 LOCK,
 * sheet 76: "locked from further writes"). "rw-once" (optional, one per
 * stored register): nonzero for a register that takes one write after
 * each reset, later writes refused (LOG_GUEST_ERROR): MAC_ID0/1, sheet
 * 76 "may be written only once after each module reset"; a write the
 * kick lock refuses does not count.
 * Stubs and paired registers (optional arrays, one entry per stored
 * register): "rw-w1s" bits a write of 1 sets and 0 keeps (R/W1TS);
 * "rw-share" the offset of another stored register whose value this one
 * is (0: its own; a SET/CLR pair such as IPC_SETn/IPC_CLRn: one value,
 * written through either register's W1S or W1C bits); "rw-andwith" the
 * offset of a register whose value masks this one's read (0: none; an
 * enabled status = raw & enable); "rw-unimp" nonzero for a register whose
 * function the SoC does not model: its first access (read or write) logs
 * one LOG_UNIMP line naming it (ti_k3_ctrlmmr_set_rw_names()), later ones
 * nothing. A rw register at a Proxy1 address of a proxied partition is
 * its own register (CLAIMREG_Pn_Rm), not the Proxy0 register's copy.
 *
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "qapi/error.h"
#include "qemu/bitmap.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-ctrlmmr.h"

#define CTRLMMR_MAIN_DEVSTAT 0x30
#define CTRLMMR_MCU_RST_SRC  0x18178
/*
 * K3_SEC_MGR_SYS_STATUS lives at offset 0x100 in the sec-ctrlmmr window.
 * It reports the device type, e.g. GP or HS.
 */
#define CTRLMMR_SEC_MGR_SYS_STATUS 0x100
#define CTRLMMR_SIZE 0x20000 /* partitions 0-7 */

#define CTRLMMR_KICK0_KEY 0x68ef3490
#define CTRLMMR_KICK1_KEY 0xd172bc5a

/* Index of rw register @offset (word offset), or -1. */
static int ti_k3_ctrlmmr_rw_find(TIK3CtrlMmrState *s, hwaddr offset)
{
    gpointer v = s->rw_index ? g_hash_table_lookup(s->rw_index,
                                    GUINT_TO_POINTER((guint)offset)) : NULL;

    return v ? GPOINTER_TO_INT(v) - 1 : -1;
}

/* The index of the value rw register @i stores to (rw-share). */
static int ti_k3_ctrlmmr_store(TIK3CtrlMmrState *s, int i)
{
    return s->rw_store ? s->rw_store[i] : i;
}

/* Logs a stub register's first access (rw-unimp), once per register. */
static void ti_k3_ctrlmmr_unimp(TIK3CtrlMmrState *s, int i, hwaddr addr,
                                bool write)
{
    g_autofree char *path = NULL;

    if (!s->num_rw_unimp || !s->rw_unimp[i] ||
        test_and_set_bit(i, s->unimp_logged)) {
        return;
    }
    path = object_get_canonical_path(OBJECT(s));
    qemu_log_mask(LOG_UNIMP, "%s: %s @0x%" HWADDR_PRIx " (%s): register "
                  "stored with its reset and access, its function not "
                  "modelled (logged once)\n", path, write ? "write" : "read",
                  addr, s->rw_names && s->rw_names[i] ? s->rw_names[i] : "?");
}

/* 0: @a is LOCKp_KICK0, 1: LOCKp_KICK1, -1: neither. */
static int ti_k3_ctrlmmr_kick_reg(TIK3CtrlMmrState *s, hwaddr a)
{
    unsigned p = a / 0x4000;
    hwaddr o = a & 0x3ffc;

    if (p < 8 && (s->kick_partitions & BIT(p)) &&
        (o == 0x1008 || o == 0x100c)) {
        return o == 0x100c;
    }
    return -1;
}

/* The Proxy0 offset of @addr: a Proxy1 address of a proxied partition. */
static hwaddr ti_k3_ctrlmmr_proxy0(TIK3CtrlMmrState *s, hwaddr addr)
{
    if ((addr & 0x2000) && (s->proxy_partitions & BIT(addr / 0x4000)) &&
        ti_k3_ctrlmmr_rw_find(s, addr & ~3) < 0) {
        return addr - 0x2000;
    }
    return addr;
}

/* Partition 0's interrupt and fault registers (TRM SPRUJ52E 5.1.2.5) */
#define CTRLMMR_INTR_RAW      0x1010
#define CTRLMMR_INTR_ENSTAT   0x1014
#define CTRLMMR_INTR_EN       0x1018
#define CTRLMMR_INTR_ENCLR    0x101c
#define CTRLMMR_EOI           0x1020
#define CTRLMMR_FAULT_ADDR    0x1024
#define CTRLMMR_FAULT_TYPE    0x1028
#define CTRLMMR_FAULT_ATTR    0x102c
#define CTRLMMR_FAULT_CLR     0x1030
#define CTRLMMR_ERR_PROT      BIT(0)
#define CTRLMMR_ERR_ADDR      BIT(1)
#define CTRLMMR_ERR_KICK      BIT(2)
#define CTRLMMR_ERR_PROXY     BIT(3)
/* IPC_SETx / IPC_CLRx (TRM 5.1.2.6) */
#define CTRLMMR_IPC_SET0      0x100
#define CTRLMMR_IPC_CLR0      0x180
#define CTRLMMR_IPC_END       0x200
/* Px_CLAIMy at its Proxy0 address (read-only there), TRM 5.1.2.4 */
#define CTRLMMR_CLAIM0        0x1100

static bool ti_k3_ctrlmmr_is_err(TIK3CtrlMmrState *s, hwaddr a)
{
    return s->err_regs && a >= CTRLMMR_INTR_RAW &&
           a < CTRLMMR_FAULT_CLR + 4;
}

static void ti_k3_ctrlmmr_err_update(TIK3CtrlMmrState *s)
{
    qemu_set_irq(s->access_err, !!(s->intr_raw & s->intr_en));
}

/*
 * An error event of Table 5-4: the raw flag is set even when not enabled,
 * the first fault's address and type are latched until FAULT_CLEAR.
 * FAULT_TYPE from the sheet's encoding (supervisor read 20h, write 10h,
 * user read 04h, write 02h), FAULT_NS from the access's security;
 * FAULT_ATTR's ROUTEID and PRIVID from the SoC (ti_k3_ctrlmmr_set_fault_ids();
 * 0 without one), XID 0.
 * HW-VERIFY(ctrl): FAULT_ADDRESS holds the full bus address (module base + offset) of the faulting access, for a Proxy1 access the Proxy1 address; TI: 5.1.2.5 and sheet 76 fault_address "Fault Address", silent on base and proxy; check: with MCU_CTRL_MMR0 partition 1 locked write 0x40F04040, then 0x40F06040 after FAULT_CLEAR, read 0x40F01024 each time (expected 0x40F04040, 0x40F06040)
 * HW-VERIFY(ctrl): FAULT_TYPE_STATUS FAULT_NS (bit 6) is 1 for a non-secure access and FAULT_TYPE 10h/02h/20h/04h follow the access's privilege; FAULT_ATTR_STATUS XID reads 0; TI: sheet 76 fault_type_status/fault_attr_status field lists only; check: from A72 EL1 non-secure write a locked register, read 0x00101028 (expected 0x50) and 0x0010102C (PRIVID 1, ROUTEID and XID as found)
 */
static void ti_k3_ctrlmmr_err(TIK3CtrlMmrState *s, uint32_t ev, hwaddr addr,
                              bool write, MemTxAttrs attrs)
{
    if (!s->err_regs) {
        return;
    }
    s->intr_raw |= ev;
    if (!s->fault_valid) {
        s->fault_valid = true;
        s->fault_addr = s->fault_base + addr;
        s->fault_type = attrs.user ? (write ? 0x02 : 0x04)
                                   : (write ? 0x10 : 0x20);
        if (!attrs.secure) {
            s->fault_type |= 0x40;
        }
        s->fault_attr = 0;
        if (s->fault_ids) {
            uint16_t routeid = 0;
            uint8_t privid = 0;

            s->fault_ids(attrs, write, &routeid, &privid);
            /* FAULT_XID 31:20 (not modelled, 0), ROUTEID 19:8, PRIVID 7:0 */
            s->fault_attr = (routeid & 0xfff) << 8 | privid;
        }
    }
    ti_k3_ctrlmmr_err_update(s);
}

static uint32_t ti_k3_ctrlmmr_err_read(TIK3CtrlMmrState *s, hwaddr a)
{
    switch (a) {
    case CTRLMMR_INTR_RAW:
        return s->intr_raw;
    case CTRLMMR_INTR_ENSTAT:
        return s->intr_raw & s->intr_en;
    case CTRLMMR_INTR_EN:
    case CTRLMMR_INTR_ENCLR:
        return s->intr_en;
    case CTRLMMR_EOI:
        return s->eoi;
    case CTRLMMR_FAULT_ADDR:
        return s->fault_addr;
    case CTRLMMR_FAULT_TYPE:
        return s->fault_type;
    case CTRLMMR_FAULT_ATTR:
        return s->fault_attr;
    default:
        return 0;           /* FAULT_CLEAR: W */
    }
}

/* @w: the written bytes in place, @bm: which bytes were written */
static void ti_k3_ctrlmmr_err_write(TIK3CtrlMmrState *s, hwaddr a,
                                    uint32_t w, uint32_t bm)
{
    switch (a) {
    case CTRLMMR_INTR_RAW:
        s->intr_raw |= w & 0xf;
        break;
    case CTRLMMR_INTR_ENSTAT:
        s->intr_raw &= ~(w & 0xf);
        break;
    case CTRLMMR_INTR_EN:
        s->intr_en |= w & 0xf;
        break;
    case CTRLMMR_INTR_ENCLR:
        s->intr_en &= ~(w & 0xf);
        break;
    case CTRLMMR_EOI:
        s->eoi = (s->eoi & ~bm & 0xff) | (w & bm & 0xff);
        break;
    case CTRLMMR_FAULT_CLR:
        if (w & 1) {
            s->fault_valid = false;
            s->fault_addr = s->fault_type = s->fault_attr = 0;
        }
        break;
    default:
        break;              /* FAULT_ADDRESS, _TYPE, _ATTR: R */
    }
    ti_k3_ctrlmmr_err_update(s);
}

/* An overlay index for window offset @a, or -1. */
static int ti_k3_ctrlmmr_overlay(TIK3CtrlMmrState *s, hwaddr a)
{
    for (unsigned i = 0; i < s->num_overlays; i++) {
        if (a >= s->overlay[i].base &&
            a < s->overlay[i].base + s->overlay[i].size) {
            return i;
        }
    }
    return -1;
}

/* @a is one of the IPC registers (an rw register in the IPC range) */
static bool ti_k3_ctrlmmr_is_ipc(TIK3CtrlMmrState *s, hwaddr a, int i)
{
    return s->ipc && i >= 0 && a >= CTRLMMR_IPC_SET0 && a < CTRLMMR_IPC_END;
}

/* A read-only register of reg-offsets at @a: its index, or -1. */
static int ti_k3_ctrlmmr_ro_find(TIK3CtrlMmrState *s, hwaddr a)
{
    for (uint32_t i = 0; i < s->num_reg_offsets; i++) {
        if (a == s->reg_offsets[i]) {
            return i;
        }
    }
    return -1;
}

/*
 * TRM 5.1.2.4: with bit (a mod 128) / 4 of Px_CLAIMy (y = (a mod 16384) /
 * 128) set, the register at Proxy0 address @a is read-only there. The
 * claim registers are rw registers (CLAIMREG_Pn_Rm and its _READONLY
 * copy at p * 0x4000 + 0x1100 + 4y); a partition without them claims
 * nothing. The partition's control space (0x1000-0x1fff: kick, claim and
 * interrupt registers) and the Proxy1 half are not claimable.
 */
/* HW-VERIFY(ctrl): the claim bit of a register at partition offset o (below 1000h) is bit (o mod 128)/4 of CLAIMREG_Px_Ry with y = o/128, and the partition's own control registers at 1000h-1FFFh (kick, claim, interrupt, fault) cannot be claimed; TI: TRM SPRUJ52E 5.1.2.4 gives x = offset/16384 and y = INT(MOD(offset,16384)/128); the bit number inside CLAIMREG and whether the control registers are claimable are not said; check: U-Boot with WKUP partition 0 unlocked (mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a): md.l 0x43000030 1 (WKUP_DEVSTAT, offset 30h, note it); mw.l 0x43003100 0x00001000 (CLAIMREG_P0_R0 at its Proxy1 address, bit 12); mw.l 0x43000030 0; md.l 0x43000030 1: unchanged if the model is right; mw.l 0x43002030 0 (the Proxy1 address) then changes it; restore the value through 0x43002030 and release with mw.l 0x43003100 0 */
static bool ti_k3_ctrlmmr_claimed(TIK3CtrlMmrState *s, hwaddr a)
{
    unsigned p = a / 0x4000;
    hwaddr in = a % 0x4000;
    uint32_t c;

    if (!(s->proxy_partitions & BIT(p)) || in >= 0x1000 ||
        !ti_k3_ctrlmmr_rw_get(s, p * 0x4000 + CTRLMMR_CLAIM0 +
                                 4 * (in / 128), &c)) {
        return false;
    }
    return c & BIT((in % 128) / 4);
}

static MemTxResult ti_k3_ctrlmmr_read(void *opaque, hwaddr addr,
                                      uint64_t *data, unsigned size,
                                      MemTxAttrs attrs)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(opaque);
    hwaddr a = ti_k3_ctrlmmr_proxy0(s, addr);
    unsigned shift = (a & 3) * 8;
    int o, i, k;

    if (ti_k3_ctrlmmr_is_err(s, a & ~3)) {
        *data = extract32(ti_k3_ctrlmmr_err_read(s, a & ~3), shift,
                          size * 8);
        return MEMTX_OK;
    }
    o = ti_k3_ctrlmmr_overlay(s, a);
    if (o >= 0) {
        *data = 0;
        memory_region_dispatch_read(s->overlay[o].mr, a - s->overlay[o].base,
                                    data, size_memop(size) | MO_LE, attrs);
        return MEMTX_OK;
    }
    i = ti_k3_ctrlmmr_ro_find(s, a);
    if (i >= 0) {
        *data = s->reg_values[i];
        return MEMTX_OK;
    }
    i = ti_k3_ctrlmmr_rw_find(s, a & ~3);
    k = ti_k3_ctrlmmr_kick_reg(s, a);
    if (i >= 0) {
        uint32_t v = s->rw_values[ti_k3_ctrlmmr_store(s, i)];

        if (s->rw_and && s->rw_and[i] >= 0) {
            v &= s->rw_values[ti_k3_ctrlmmr_store(s, s->rw_and[i])];
        }
        /* IPC_SETx[0] IPC_SET: "Read returns 0" (sheet 76) */
        if (ti_k3_ctrlmmr_is_ipc(s, a & ~3, i) &&
            (a & ~3) < CTRLMMR_IPC_CLR0) {
            v &= ~1u;
        }
        ti_k3_ctrlmmr_unimp(s, i, addr, false);
        *data = extract32(v, shift, size * 8);
        return MEMTX_OK;
    }
    if (k >= 0) {
        unsigned p = a / 0x4000;
        uint32_t v = k ? s->kick1[p] : (s->kick0[p] & ~1u) |
                                       !!(s->unlocked & BIT(p));

        *data = extract32(v, shift, size * 8);
        return MEMTX_OK;
    }
    *data = 0;
    if (s->am64_regs) {
        if (addr == CTRLMMR_MAIN_DEVSTAT) {
            *data = s->devstat;
            return MEMTX_OK;
        }
        if (addr == CTRLMMR_MCU_RST_SRC) {
            *data = s->rst_src;
            return MEMTX_OK;
        }
        if (addr == CTRLMMR_SEC_MGR_SYS_STATUS) {
            *data = s->sec_mgr_sys_status;
            return MEMTX_OK;
        }
    }
    {
        g_autofree char *path = object_get_canonical_path(OBJECT(s));

        qemu_log_mask(LOG_UNIMP,
                      "%s: unimplemented read @0x%" HWADDR_PRIx
                      " size %u returns 0\n", path, addr, size);
    }
    /* Table 5-4 ADDR_ERR: an address with no register */
    ti_k3_ctrlmmr_err(s, CTRLMMR_ERR_ADDR, addr, false, attrs);
    return MEMTX_OK;
}

void ti_k3_ctrlmmr_set_fault_ids(TIK3CtrlMmrState *s,
                                 TIK3CtrlMmrFaultIds *fn)
{
    s->fault_ids = fn;
}

void ti_k3_ctrlmmr_set_rw_names(TIK3CtrlMmrState *s, const char **names)
{
    g_free(s->rw_names);
    s->rw_names = names;
}

void ti_k3_ctrlmmr_set_rw_notify(TIK3CtrlMmrState *s,
                                 void (*fn)(void *opaque, hwaddr offset,
                                            uint32_t value),
                                 void *opaque)
{
    s->rw_notify = fn;
    s->rw_notify_opaque = opaque;
}

bool ti_k3_ctrlmmr_rw_set(TIK3CtrlMmrState *s, hwaddr offset,
                          uint32_t value, uint32_t mask)
{
    int i = s->rw_values ? ti_k3_ctrlmmr_rw_find(s, offset) : -1;

    if (i < 0) {
        return false;
    }
    mask &= s->rw_masks[i];
    i = ti_k3_ctrlmmr_store(s, i);
    s->rw_values[i] = (s->rw_values[i] & ~mask) | (value & mask);
    return true;
}

bool ti_k3_ctrlmmr_rw_force(TIK3CtrlMmrState *s, hwaddr offset,
                            uint32_t value, uint32_t mask)
{
    int i = s->rw_values ? ti_k3_ctrlmmr_rw_find(s, offset) : -1;

    if (i < 0) {
        return false;
    }
    i = ti_k3_ctrlmmr_store(s, i);
    s->rw_values[i] = (s->rw_values[i] & ~mask) | (value & mask);
    return true;
}

bool ti_k3_ctrlmmr_rw_next_reset(TIK3CtrlMmrState *s, hwaddr offset,
                                 uint32_t value)
{
    int i = s->rw_values ? ti_k3_ctrlmmr_rw_find(s, offset) : -1;

    if (i < 0) {
        return false;
    }
    i = ti_k3_ctrlmmr_store(s, i);
    s->rw_next[i] = value;
    set_bit(i, s->rw_next_set);
    return true;
}

bool ti_k3_ctrlmmr_rw_get(TIK3CtrlMmrState *s, hwaddr offset,
                          uint32_t *value)
{
    int i = s->rw_values ? ti_k3_ctrlmmr_rw_find(s, offset) : -1;

    if (i < 0) {
        return false;
    }
    *value = s->rw_values[ti_k3_ctrlmmr_store(s, i)];
    return true;
}

bool ti_k3_ctrlmmr_rw_set_modelled(TIK3CtrlMmrState *s, hwaddr offset)
{
    int i = s->rw_values ? ti_k3_ctrlmmr_rw_find(s, offset) : -1;

    if (i < 0) {
        return false;
    }
    if (s->num_rw_unimp) {
        s->rw_unimp[i] = 0;
    }
    return true;
}

static MemTxResult ti_k3_ctrlmmr_write(void *opaque, hwaddr addr,
                                       uint64_t val, unsigned size,
                                       MemTxAttrs attrs)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(opaque);
    g_autofree char *path = NULL;
    hwaddr a = ti_k3_ctrlmmr_proxy0(s, addr);
    unsigned p = a / 0x4000;
    unsigned shift = (a & 3) * 8;
    int k = ti_k3_ctrlmmr_kick_reg(s, a);
    int i = ti_k3_ctrlmmr_rw_find(s, a & ~3);
    int o = ti_k3_ctrlmmr_overlay(s, a);
    bool ro = ti_k3_ctrlmmr_ro_find(s, a) >= 0;
    bool err = ti_k3_ctrlmmr_is_err(s, a & ~3);

    if (k >= 0) {
        if (k == 0) {
            /* HW-VERIFY(ctrl): LOCKn_KICK0 reads back its key bits 31:1 as written with bit 0 the UNLOCKED status, and LOCKn_KICK1 reads back as written; TI: workbook sheet 76_CTRL_MMR0 LOCKn_KICK0/1 rows give 31:0 R/W reset 0 and KICK0 bit 0 UNLOCKED; TRM SPRUJ52E 5.1.2.3 does not say what a read of a written key returns; check: U-Boot: mw.l 0x43001008 0 (locks WKUP partition 0); mw.l 0x43001008 0x68ef3490; md.l 0x43001008 1 reads 0x68ef3490 if the model is right; mw.l 0x4300100c 0xd172bc5a; md.l 0x43001008 2: 0x68ef3491 0xd172bc5a (a chip that hides the keys reads 0x00000001 0x00000000) */
            s->kick0[p] = deposit32(s->kick0[p], shift, size * 8, val) & ~1u;
            if (s->kick0[p] != CTRLMMR_KICK0_KEY) {
                s->unlocked &= ~BIT(p);
            }
        } else {
            /* HW-VERIFY(ctrl): a partition unlocks only when LOCKn_KICK1 is written with D172BC5Ah while LOCKn_KICK0 already holds 68EF3490h; KICK1 first and KICK0 second leaves it locked; TI: TRM SPRUJ52E 5.1.2.3 gives the order KICK0 then KICK1 and that any other value locks; what the reverse order does is not said; check: U-Boot: mw.l 0x43001008 0; mw.l 0x4300100c 0 (WKUP partition 0 locked, both keys gone); mw.l 0x4300100c 0xd172bc5a; mw.l 0x43001008 0x68ef3490; md.l 0x43001008 1: the model is right if bit 0 (UNLOCKED) reads 0; then unlock in the right order again (mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a) */
            s->kick1[p] = deposit32(s->kick1[p], shift, size * 8, val);
            if (s->kick1[p] == CTRLMMR_KICK1_KEY &&
                s->kick0[p] == CTRLMMR_KICK0_KEY) {
                s->unlocked |= BIT(p);
            } else {
                s->unlocked &= ~BIT(p);
            }
        }
        return MEMTX_OK;
    }
    if (i < 0 && o < 0 && !ro && !err) {
        /* Table 5-4 ADDR_ERR; the write is ignored, logged once per offset */
        ti_k3_ctrlmmr_err(s, CTRLMMR_ERR_ADDR, addr, true, attrs);
        if (test_and_set_bit(addr / 4, s->write_logged)) {
            return MEMTX_OK;
        }
        path = object_get_canonical_path(OBJECT(s));
        qemu_log_mask(LOG_UNIMP,
                      "%s: unimplemented write @0x%" HWADDR_PRIx " size %u "
                      "value 0x%" PRIx64 " ignored (logged once per offset)\n",
                      path, addr, size, val);
        return MEMTX_OK;
    }
    /*
     * TRM 5.1.2.3: the IPC registers are not write protected. Every other
     * write to a locked partition is refused and a LOCK_ERR (Table 5-4:
     * "writing to a register in a locked CTRL_MMR partition"): also to a
     * read-only register, through the Proxy1 address, and to partition
     * 0's interrupt and fault registers and a partition's claim registers.
     * HW-VERIFY(ctrl): a write to a read-only register of a locked partition raises LOCK_ERR; TI: 5.1.2.5 Table 5-4 "writing to a register in a locked CTRL_MMR partition", silent on the register's access type; check: with WKUP_CTRL_MMR0 partition 0 locked (0x43001008 = 0) write 0x43000014 (JTAGID), read 0x43001010 after unlocking partition 0 (expected bit 2 set)
     * HW-VERIFY(ctrl): a write through the Proxy1 address of a register of a locked partition changes nothing and raises LOCK_ERR, FAULT_ADDRESS the Proxy1 address; TI: 5.1.2.3 "none of the registers within Partition i can be written to", 5.1.2.4 silent on the lock at Proxy1; check: with MCU_CTRL_MMR0 partition 1 locked write 0x40F06040 (MCU_ENET_CTRL at Proxy1), read 0x40F04040 (unchanged), 0x40F01010 (bit 2) and 0x40F01024
     * HW-VERIFY(ctrl): partition 0's kick lock covers its interrupt, EOI and fault registers, and each partition's lock its claim registers; TI: 5.1.2.3 lists only the IPC and kick registers as not write protected, silent on these; check: with CTRL_MMR0 partition 0 locked (0x00101008 = 0) write 0xF to 0x00101018 (INTR_ENABLE) and read it back (expected 0, and bit 2 of 0x00101010 set); write 1 to 0x00103100 (CLAIMREG_P0_R0) and read 0x00101100 (expected 0)
     */
    if (!ti_k3_ctrlmmr_is_ipc(s, a & ~3, i) && s->lock_enforce &&
        (s->kick_partitions & BIT(p)) && !(s->unlocked & BIT(p))) {
        path = object_get_canonical_path(OBJECT(s));
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write @0x%" HWADDR_PRIx
                      " refused: partition %u is locked (LOCK%u_KICK0/1 "
                      "not kicked)\n", path, addr, p, p);
        ti_k3_ctrlmmr_err(s, CTRLMMR_ERR_KICK, addr, true, attrs);
        return MEMTX_OK;
    }
    if (err) {
        /*
         * Partition 0's interrupt, EOI and fault registers are under its
         * kick lock like any other register (TRM 5.1.2.3 names only the
         * IPC and kick registers as not write protected; read literally,
         * the text does not decide it otherwise): a handler unlocks
         * partition 0 to clear a LOCK_ERR.
         */
        ti_k3_ctrlmmr_err_write(s, a & ~3, (uint32_t)val << shift,
                                MAKE_64BIT_MASK(shift, size * 8));
        return MEMTX_OK;
    }
    /* TRM 5.1.2.4: a claimed register is read-only at its Proxy0 address */
    if (a == addr && ti_k3_ctrlmmr_claimed(s, a)) {
        path = object_get_canonical_path(OBJECT(s));
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write @0x%" HWADDR_PRIx
                      " refused: the register is claimed (Proxy1 only)\n",
                      path, addr);
        ti_k3_ctrlmmr_err(s, CTRLMMR_ERR_PROXY, addr, true, attrs);
        return MEMTX_OK;
    }
    if (o >= 0) {
        memory_region_dispatch_write(s->overlay[o].mr,
                                     a - s->overlay[o].base, val,
                                     size_memop(size) | MO_LE, attrs);
        return MEMTX_OK;
    }
    if (i < 0) {
        return MEMTX_OK;    /* a read-only register (reg-offsets) */
    }
    if (s->num_rw_wrtlock && (s->rw_values[ti_k3_ctrlmmr_store(s, i)] &
                              s->rw_wrtlock[i])) {
        path = object_get_canonical_path(OBJECT(s));
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write @0x%" HWADDR_PRIx
                      " refused: the register's lock bit is set\n",
                      path, addr);
        return MEMTX_OK;
    }
    if (s->num_rw_once && s->rw_once[i]) {
        if (s->rw_written[i]) {
            path = object_get_canonical_path(OBJECT(s));
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write @0x%" HWADDR_PRIx
                          " refused: the register takes one write after "
                          "each reset\n", path, addr);
            return MEMTX_OK;
        }
        s->rw_written[i] = 1;
    }
    {
        uint32_t mask = s->rw_masks[i] & MAKE_64BIT_MASK(shift, size * 8);
        uint32_t w = ((uint32_t)val << shift) & mask;
        uint32_t w1c = s->num_rw_w1c ? s->rw_w1c[i] & mask : 0;
        uint32_t w1s = s->num_rw_w1s ? s->rw_w1s[i] & mask : 0;
        uint32_t plain = mask & ~w1c & ~w1s;
        int r = i;

        if (s->num_rw_we && s->rw_we[i] &&
            !(((uint32_t)val << shift) & s->rw_we[i])) {
            plain = 0;      /* its write-enable bit not set: no change */
        }
        ti_k3_ctrlmmr_unimp(s, r, addr, true);
        i = ti_k3_ctrlmmr_store(s, r);
        s->rw_values[i] = (s->rw_values[i] & ~plain) | (w & plain);
        s->rw_values[i] &= ~(w & w1c);
        s->rw_values[i] |= w & w1s;
        if (ti_k3_ctrlmmr_is_ipc(s, a & ~3, r)) {
            unsigned x = ((a & ~3) - CTRLMMR_IPC_SET0) / 4 % 32;

            qemu_set_irq(s->ipc_irq[x], s->rw_values[i] & 1);
        }
        if (s->num_rw_allowed && s->rw_allowed[i] &&
            !(s->rw_allowed[i] & BIT(s->rw_values[i] & 7)) &&
            !test_and_set_bit(i, s->allowed_logged)) {
            path = object_get_canonical_path(OBJECT(s));
            qemu_log_mask(LOG_GUEST_ERROR, "%s: offset 0x%" HWADDR_PRIx
                          " port mode %u written, but the board's port "
                          "mode allows 0x%x (bitmask of values; logged "
                          "once)\n", path, a & ~3,
                          s->rw_values[i] & 7, s->rw_allowed[i]);
        }
        if (s->rw_notify) {
            s->rw_notify(s->rw_notify_opaque, a & ~3, s->rw_values[i]);
        }
    }
    return MEMTX_OK;
}

/* HW-VERIFY(ctrl): CTRL_MMR0, MCU_CTRL_MMR0 and WKUP_CTRL_MMR0 registers take 8- and 16-bit accesses, which reach only the addressed bytes of the 32-bit register; TI: silent (TRM SPRUJ52E 5.1 and workbook sheet 76_CTRL_MMR0 give 32-bit registers only, no access width rule); check: U-Boot on the EVM: md.l 0x43000030 1 (WKUP_DEVSTAT, note the value), unlock WKUP partition 0 (mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a), mw.b 0x43000030 0xff, md.l 0x43000030 1: the model is right if only bits 7:0 changed and no abort came; write the noted value back with mw.l */
/*
 * A 64-bit access (an R5's STRD/LDRD or an A72's STP/LDP of two words,
 * which QEMU issues as one 8-byte access, target/arm/tcg/translate.c
 * STRD MO_64) reaches the two 32-bit registers at addr and addr + 4, the
 * lower address first: TI's SDL (examples/pok/main.c l.194, built by TI
 * ARM CLANG as one strd) writes LOCKn_KICK0 and LOCKn_KICK1 that way and
 * unlocks the partition on the EVM.
 */
/* HW-VERIFY(ctrl): a 64-bit store to a CTRL_MMR (an R5 STRD, an A72 STP of two W registers) is taken as two 32-bit writes, the lower address (LOCKn_KICK0) first, with no bus error, and a 64-bit load returns the two registers; TI: TRM SPRUJ52E 5.1 silent on access widths (32-bit registers only); TI's SDL examples write KICK0/KICK1 with one strd (pok_app, built by TI ARM CLANG 4.0.4) and are TI's released examples for the EVM; check: from the MCU R5F (CCS or an SDL example) strd r1, r2, [r0] with r0 = 0x43019008 (WKUP LOCK6_KICK0), r1 = 0x68ef3490, r2 = 0xd172bc5a, then ldr of 0x43019008: bit 0 (UNLOCKED) set and no data abort means the model is right */
static const MemoryRegionOps ti_k3_ctrlmmr_ops = {
    .read_with_attrs = ti_k3_ctrlmmr_read,
    .write_with_attrs = ti_k3_ctrlmmr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void ti_k3_ctrlmmr_init(Object *obj)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(obj);

    memory_region_init_io(&s->iomem, obj, &ti_k3_ctrlmmr_ops, s,
                          TYPE_TI_K3_CTRLMMR, CTRLMMR_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->access_err);
    qdev_init_gpio_out_named(DEVICE(obj), s->ipc_irq, "ipc", 32);
    s->write_logged = bitmap_new(CTRLMMR_SIZE / 4);
}

static void ti_k3_ctrlmmr_finalize(Object *obj)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(obj);

    g_free(s->write_logged);
}

static void ti_k3_ctrlmmr_realize(DeviceState *dev, Error **errp)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(dev);

    if (s->num_reg_offsets != s->num_reg_values) {
        error_setg(errp, "%s: reg-offsets and reg-values differ in length",
                   TYPE_TI_K3_CTRLMMR);
        return;
    }
    for (uint32_t i = 0; i < s->num_reg_offsets; i++) {
        if (s->reg_offsets[i] >= CTRLMMR_SIZE || (s->reg_offsets[i] & 3)) {
            error_setg(errp, "%s: reg-offsets[%u] = 0x%x is not a word "
                       "offset inside the window", TYPE_TI_K3_CTRLMMR, i,
                       s->reg_offsets[i]);
            return;
        }
    }
    if (s->num_rw_offsets != s->num_rw_resets ||
        s->num_rw_offsets != s->num_rw_masks) {
        error_setg(errp, "%s: rw-offsets, rw-resets and rw-masks differ in "
                   "length", TYPE_TI_K3_CTRLMMR);
        return;
    }
    for (uint32_t i = 0; i < s->num_rw_offsets; i++) {
        if (s->rw_offsets[i] >= CTRLMMR_SIZE || (s->rw_offsets[i] & 3)) {
            error_setg(errp, "%s: rw-offsets[%u] = 0x%x is not a word "
                       "offset inside the window", TYPE_TI_K3_CTRLMMR, i,
                       s->rw_offsets[i]);
            return;
        }
    }
    if (s->num_rw_w1c && s->num_rw_w1c != s->num_rw_offsets) {
        error_setg(errp, "%s: rw-w1c needs one entry per rw register",
                   object_get_typename(OBJECT(dev)));
        return;
    }
    if (s->num_rw_allowed && s->num_rw_allowed != s->num_rw_offsets) {
        error_setg(errp, "%s: rw-allowed needs one entry per rw-offsets "
                   "entry", TYPE_TI_K3_CTRLMMR);
        return;
    }
    if (s->num_rw_wrtlock && s->num_rw_wrtlock != s->num_rw_offsets) {
        error_setg(errp, "%s: rw-wrtlock needs one entry per rw-offsets "
                   "entry", TYPE_TI_K3_CTRLMMR);
        return;
    }
    if (s->num_rw_we && s->num_rw_we != s->num_rw_offsets) {
        error_setg(errp, "%s: rw-we needs one entry per rw-offsets entry",
                   TYPE_TI_K3_CTRLMMR);
        return;
    }
    if (s->num_rw_once && s->num_rw_once != s->num_rw_offsets) {
        error_setg(errp, "%s: rw-once needs one entry per rw-offsets "
                   "entry", TYPE_TI_K3_CTRLMMR);
        return;
    }
    if ((s->num_rw_w1s && s->num_rw_w1s != s->num_rw_offsets) ||
        (s->num_rw_share && s->num_rw_share != s->num_rw_offsets) ||
        (s->num_rw_andwith && s->num_rw_andwith != s->num_rw_offsets) ||
        (s->num_rw_unimp && s->num_rw_unimp != s->num_rw_offsets)) {
        error_setg(errp, "%s: rw-w1s, rw-share, rw-andwith and rw-unimp "
                   "need one entry per rw-offsets entry", TYPE_TI_K3_CTRLMMR);
        return;
    }
    s->rw_index = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (uint32_t i = 0; i < s->num_rw_offsets; i++) {
        /* the first entry of an offset wins, as the linear lookup did */
        if (!g_hash_table_contains(s->rw_index,
                                   GUINT_TO_POINTER(s->rw_offsets[i]))) {
            g_hash_table_insert(s->rw_index,
                                GUINT_TO_POINTER(s->rw_offsets[i]),
                                GINT_TO_POINTER(i + 1));
        }
    }
    if (s->num_rw_share || s->num_rw_andwith) {
        s->rw_store = g_new(int, s->num_rw_offsets);
        s->rw_and = g_new(int, s->num_rw_offsets);
        for (uint32_t i = 0; i < s->num_rw_offsets; i++) {
            uint32_t sh = s->num_rw_share ? s->rw_share[i] : 0;
            uint32_t an = s->num_rw_andwith ? s->rw_andwith[i] : 0;
            int j = sh ? ti_k3_ctrlmmr_rw_find(s, sh) : (int)i;

            s->rw_and[i] = an ? ti_k3_ctrlmmr_rw_find(s, an) : -1;
            if (j < 0 || (an && s->rw_and[i] < 0) ||
                (sh && s->num_rw_share && s->rw_share[j])) {
                error_setg(errp, "%s: rw-share/rw-andwith of 0x%x names no "
                           "stored register of its own", TYPE_TI_K3_CTRLMMR,
                           s->rw_offsets[i]);
                return;
            }
            s->rw_store[i] = j;
        }
    }
    s->unimp_logged = bitmap_new(s->num_rw_offsets + 1);
    s->num_rw_values = s->num_rw_offsets;
    s->rw_values = g_new0(uint32_t, s->num_rw_values);
    s->rw_written = g_new0(uint32_t, s->num_rw_values);
    s->allowed_logged = bitmap_new(s->num_rw_values + 1);
    s->rw_next = g_new0(uint32_t, s->num_rw_values + 1);
    s->rw_next_set = bitmap_new(s->num_rw_values + 1);
}

static void ti_k3_ctrlmmr_reset_hold(Object *obj, ResetType type)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(obj);

    for (uint32_t i = 0; i < s->num_rw_values; i++) {
        s->rw_values[i] = s->rw_resets[i];
        s->rw_written[i] = 0;
        if (test_and_clear_bit(i, s->rw_next_set)) {
            s->rw_values[i] = s->rw_next[i];
        }
    }
    memset(s->kick0, 0, sizeof(s->kick0));
    memset(s->kick1, 0, sizeof(s->kick1));
    s->unlocked = s->reset_unlocked & s->kick_partitions;
    s->intr_raw = s->intr_en = s->eoi = 0;
    s->fault_addr = s->fault_type = s->fault_attr = 0;
    s->fault_valid = false;
    qemu_set_irq(s->access_err, 0);
    for (int x = 0; x < 32; x++) {
        qemu_set_irq(s->ipc_irq[x], 0);
    }
}

void ti_k3_ctrlmmr_keep_on_reset(TIK3CtrlMmrState *s, hwaddr lo, hwaddr hi)
{
    for (uint32_t i = 0; s->rw_values && i < s->num_rw_offsets; i++) {
        if (s->rw_offsets[i] >= lo && s->rw_offsets[i] < hi) {
            ti_k3_ctrlmmr_rw_next_reset(s, s->rw_offsets[i],
                s->rw_values[ti_k3_ctrlmmr_store(s, i)]);
        }
    }
}

void ti_k3_ctrlmmr_next_reset_cold(TIK3CtrlMmrState *s)
{
    if (s->rw_next_set) {
        bitmap_zero(s->rw_next_set, s->num_rw_values + 1);
    }
}

void ti_k3_ctrlmmr_add_overlay(TIK3CtrlMmrState *s, hwaddr offset,
                               MemoryRegion *mr)
{
    assert(s->num_overlays < ARRAY_SIZE(s->overlay));
    s->overlay[s->num_overlays].base = offset;
    s->overlay[s->num_overlays].size = memory_region_size(mr);
    s->overlay[s->num_overlays].mr = mr;
    s->num_overlays++;
}

static void ti_k3_ctrlmmr_unrealize(DeviceState *dev)
{
    TIK3CtrlMmrState *s = TI_K3_CTRLMMR(dev);

    g_free(s->rw_values);
    s->rw_values = NULL;
    g_free(s->rw_written);
    s->rw_written = NULL;
    g_free(s->allowed_logged);
    s->allowed_logged = NULL;
    g_free(s->rw_next);
    s->rw_next = NULL;
    g_free(s->rw_next_set);
    s->rw_next_set = NULL;
    g_free(s->rw_store);
    s->rw_store = NULL;
    g_free(s->rw_and);
    s->rw_and = NULL;
    g_free(s->unimp_logged);
    s->unimp_logged = NULL;
    g_free(s->rw_names);
    s->rw_names = NULL;
    if (s->rw_index) {
        g_hash_table_destroy(s->rw_index);
        s->rw_index = NULL;
    }
}

static bool ti_k3_ctrlmmr_kick_needed(void *opaque)
{
    return TI_K3_CTRLMMR(opaque)->kick_partitions != 0;
}

static const VMStateDescription vmstate_ti_k3_ctrlmmr_kick = {
    .name = TYPE_TI_K3_CTRLMMR "/kick",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_ctrlmmr_kick_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(kick0, TIK3CtrlMmrState, 8),
        VMSTATE_UINT32_ARRAY(kick1, TIK3CtrlMmrState, 8),
        VMSTATE_UINT32(unlocked, TIK3CtrlMmrState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_ctrlmmr_err_needed(void *opaque)
{
    return TI_K3_CTRLMMR(opaque)->err_regs;
}

static const VMStateDescription vmstate_ti_k3_ctrlmmr_err = {
    .name = TYPE_TI_K3_CTRLMMR "/err",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_ctrlmmr_err_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(intr_raw, TIK3CtrlMmrState),
        VMSTATE_UINT32(intr_en, TIK3CtrlMmrState),
        VMSTATE_UINT32(eoi, TIK3CtrlMmrState),
        VMSTATE_UINT32(fault_addr, TIK3CtrlMmrState),
        VMSTATE_UINT32(fault_type, TIK3CtrlMmrState),
        VMSTATE_UINT32(fault_attr, TIK3CtrlMmrState),
        VMSTATE_BOOL(fault_valid, TIK3CtrlMmrState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_ctrlmmr_once_needed(void *opaque)
{
    return TI_K3_CTRLMMR(opaque)->num_rw_once != 0;
}

static const VMStateDescription vmstate_ti_k3_ctrlmmr_once = {
    .name = TYPE_TI_K3_CTRLMMR "/once",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_ctrlmmr_once_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_VARRAY_UINT32(rw_written, TIK3CtrlMmrState, num_rw_values,
                              0, vmstate_info_uint32, uint32_t),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_ctrlmmr = {
    .name = TYPE_TI_K3_CTRLMMR,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_VARRAY_UINT32(rw_values, TIK3CtrlMmrState, num_rw_values, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_ctrlmmr_kick,
        &vmstate_ti_k3_ctrlmmr_err,
        &vmstate_ti_k3_ctrlmmr_once,
        NULL
    },
};

static const Property ti_k3_ctrlmmr_properties[] = {
    /* Default primary bootmode is eMMC (0x9 << 3). */
    DEFINE_PROP_UINT32("devstat", TIK3CtrlMmrState, devstat, 0x48),
    /*
     * Report warm reset in MCU_RST_SRC. Cold/POR cause bits are not
     * modelled by this reset-source stub.
     */
    DEFINE_PROP_UINT32("rst-src", TIK3CtrlMmrState, rst_src, 0x1),
    /*
     * Default to SYS_STATUS_DEV_TYPE_GP (0x3), matching a model without
     * security manager and certificate authentication.
     */
    DEFINE_PROP_UINT32("sec-mgr-sys-status", TIK3CtrlMmrState,
                       sec_mgr_sys_status, 0x3),
    DEFINE_PROP_BOOL("am64-regs", TIK3CtrlMmrState, am64_regs, true),
    DEFINE_PROP_UINT32("proxy-partitions", TIK3CtrlMmrState,
                       proxy_partitions, 0),
    DEFINE_PROP_ARRAY("reg-offsets", TIK3CtrlMmrState, num_reg_offsets,
                      reg_offsets, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("reg-values", TIK3CtrlMmrState, num_reg_values,
                      reg_values, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-offsets", TIK3CtrlMmrState, num_rw_offsets,
                      rw_offsets, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-resets", TIK3CtrlMmrState, num_rw_resets,
                      rw_resets, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-masks", TIK3CtrlMmrState, num_rw_masks,
                      rw_masks, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-allowed", TIK3CtrlMmrState, num_rw_allowed,
                      rw_allowed, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_UINT32("kick-partitions", TIK3CtrlMmrState,
                       kick_partitions, 0),
    DEFINE_PROP_BOOL("lock-enforce", TIK3CtrlMmrState, lock_enforce, false),
    DEFINE_PROP_UINT32("reset-unlocked", TIK3CtrlMmrState, reset_unlocked,
                       0),
    DEFINE_PROP_BOOL("err-regs", TIK3CtrlMmrState, err_regs, false),
    DEFINE_PROP_UINT32("fault-base", TIK3CtrlMmrState, fault_base, 0),
    DEFINE_PROP_BOOL("ipc", TIK3CtrlMmrState, ipc, false),
    DEFINE_PROP_ARRAY("rw-we", TIK3CtrlMmrState, num_rw_we,
                      rw_we, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-wrtlock", TIK3CtrlMmrState, num_rw_wrtlock,
                      rw_wrtlock, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-w1s", TIK3CtrlMmrState, num_rw_w1s,
                      rw_w1s, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-share", TIK3CtrlMmrState, num_rw_share,
                      rw_share, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-andwith", TIK3CtrlMmrState, num_rw_andwith,
                      rw_andwith, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-unimp", TIK3CtrlMmrState, num_rw_unimp,
                      rw_unimp, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-once", TIK3CtrlMmrState, num_rw_once,
                      rw_once, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("rw-w1c", TIK3CtrlMmrState, num_rw_w1c,
                      rw_w1c, qdev_prop_uint32, uint32_t),
};

static void ti_k3_ctrlmmr_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_ctrlmmr_realize;
    dc->unrealize = ti_k3_ctrlmmr_unrealize;
    dc->vmsd = &vmstate_ti_k3_ctrlmmr;
    rc->phases.hold = ti_k3_ctrlmmr_reset_hold;
    device_class_set_props(dc, ti_k3_ctrlmmr_properties);
}

static const TypeInfo ti_k3_ctrlmmr_info = {
    .name = TYPE_TI_K3_CTRLMMR,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3CtrlMmrState),
    .instance_init = ti_k3_ctrlmmr_init,
    .instance_finalize = ti_k3_ctrlmmr_finalize,
    .class_init = ti_k3_ctrlmmr_class_init,
};

static void ti_k3_ctrlmmr_register_types(void)
{
    type_register_static(&ti_k3_ctrlmmr_info);
}

type_init(ti_k3_ctrlmmr_register_types)
