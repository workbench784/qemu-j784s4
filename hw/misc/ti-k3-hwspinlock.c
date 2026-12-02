/*
 * TI K3 hardware spinlock (NAVSS0_SPINLOCK_0, "ti,am654-hwspinlock")
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers from TI's SPRUJ52E TRM register spreadsheet
 *   J784S4_Registers_Public_20250808.xlsx, sheet NAVSS0_SPINLOCK_0
 *   (base 0x30e00000): REVISION 0x000 = 0x66FA6100; SYSCONFIG 0x010,
 *   bit 1 SOFT_RESET ("free all of the locks", reads 0); SYSTATUS 0x014
 *   reset 0x08000000, 31:24 NUM_LOCKS = locks / 32, 7:0 IN_USE7..0 (one
 *   flag per group of 32 locks); LOCK_REG_j at 0x800 + 4j, j = 0..255:
 *   read 0 = the lock was free and is now granted (TAKEN becomes 1),
 *   read 1 = taken; write 0 frees, write 1 has no effect.
 * - What Linux reads: drivers/hwspinlock/omap_hwspinlock.c in Linux v7.3
 *   (read as a reference, nothing copied): SYSSTATUS >> 24 must have
 *   exactly one of its four low bits set and be at most 8; locks =
 *   value * 32; trylock is a read returning 0, unlock a write of 0.
 * - New for the J784S4 model; the AM64x series has no spinlock model.
 *
 * Limits
 * ------
 * - One instance at the address TI's device tree gives; the SoC maps
 *   the sixteen VIRT_ALIAS_n views (other addresses, the same locks) as
 *   memory aliases of its region (hw/arm/ti-j784s4.c).
 * - No bus-initiator tracking: any access may take or free any lock, as
 *   on the hardware.
 * - Power: the SoC resets the device (every lock free) on the module
 *   reset of its LPSC (TRM 7.2.2.2: powering off loses the locks); no
 *   Power Idle handshake.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/core/sysbus.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-hwspinlock.h"
#include "migration/vmstate.h"
#include "trace.h"

#define HWSPINLOCK_REVISION     0x000
#define HWSPINLOCK_SYSCONFIG    0x010
#define HWSPINLOCK_SOFT_RESET   (1u << 1)
#define HWSPINLOCK_SYSSTATUS    0x014
#define HWSPINLOCK_NUM_LOCKS_SHIFT 24
#define HWSPINLOCK_LOCK_BASE    0x800

static uint32_t ti_k3_hwspinlock_sysstatus(TIK3HwSpinlockState *s)
{
    uint32_t val = (s->num_locks / 32) << HWSPINLOCK_NUM_LOCKS_SHIFT;

    for (int g = 0; g < ARRAY_SIZE(s->taken); g++) {
        if (s->taken[g]) {
            val |= 1u << g;
        }
    }
    return val;
}

static bool ti_k3_hwspinlock_index(TIK3HwSpinlockState *s, hwaddr off,
                                   unsigned *lock)
{
    if (off < HWSPINLOCK_LOCK_BASE) {
        return false;
    }
    *lock = (off - HWSPINLOCK_LOCK_BASE) / 4;
    return *lock < s->num_locks;
}

static uint64_t ti_k3_hwspinlock_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3HwSpinlockState *s = opaque;
    uint32_t val = 0;
    unsigned lock;

    switch (off) {
    case HWSPINLOCK_REVISION:
        val = s->revision;
        break;
    case HWSPINLOCK_SYSCONFIG:
        val = 0;
        break;
    case HWSPINLOCK_SYSSTATUS:
        val = ti_k3_hwspinlock_sysstatus(s);
        trace_ti_k3_hwspinlock_sysstatus(val);
        break;
    default:
        if (ti_k3_hwspinlock_index(s, off, &lock)) {
            uint32_t bit = 1u << (lock % 32);

            /* Test and set: the value read is the state before. */
            val = !!(s->taken[lock / 32] & bit);
            s->taken[lock / 32] |= bit;
            trace_ti_k3_hwspinlock_lock(lock, val);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "%s: read of unknown offset 0x%" HWADDR_PRIx "\n",
                          TYPE_TI_K3_HWSPINLOCK, off);
        }
        break;
    }
    return val;
}

static void ti_k3_hwspinlock_soft_reset(TIK3HwSpinlockState *s)
{
    memset(s->taken, 0, sizeof(s->taken));
}

static void ti_k3_hwspinlock_write(void *opaque, hwaddr off, uint64_t val,
                                   unsigned size)
{
    TIK3HwSpinlockState *s = opaque;
    unsigned lock;

    switch (off) {
    case HWSPINLOCK_REVISION:
    case HWSPINLOCK_SYSSTATUS:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: write to read-only offset 0x%" HWADDR_PRIx "\n",
                      TYPE_TI_K3_HWSPINLOCK, off);
        break;
    case HWSPINLOCK_SYSCONFIG:
        if (val & HWSPINLOCK_SOFT_RESET) {
            ti_k3_hwspinlock_soft_reset(s);
        }
        break;
    default:
        if (ti_k3_hwspinlock_index(s, off, &lock)) {
            /* Writing 0 frees the lock; writing 1 does nothing. */
            if (!(val & 1)) {
                s->taken[lock / 32] &= ~(1u << (lock % 32));
                trace_ti_k3_hwspinlock_unlock(lock);
            }
        } else {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "%s: write to unknown offset 0x%" HWADDR_PRIx "\n",
                          TYPE_TI_K3_HWSPINLOCK, off);
        }
        break;
    }
}

static const MemoryRegionOps ti_k3_hwspinlock_ops = {
    .read = ti_k3_hwspinlock_read,
    .write = ti_k3_hwspinlock_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void ti_k3_hwspinlock_reset(DeviceState *dev)
{
    ti_k3_hwspinlock_soft_reset(TI_K3_HWSPINLOCK(dev));
}

static void ti_k3_hwspinlock_realize(DeviceState *dev, Error **errp)
{
    TIK3HwSpinlockState *s = TI_K3_HWSPINLOCK(dev);
    uint32_t groups = s->num_locks / 32;

    /* NUM_LOCKS must be 1, 2, 4 or 8 groups of 32 (what Linux accepts). */
    if (s->num_locks % 32 || !is_power_of_2(groups) ||
        s->num_locks > TI_K3_HWSPINLOCK_MAX_LOCKS) {
        error_setg(errp, "num-locks must be 32, 64, 128 or 256");
        return;
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_k3_hwspinlock_ops, s,
                          TYPE_TI_K3_HWSPINLOCK, TI_K3_HWSPINLOCK_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);
}

static const VMStateDescription vmstate_ti_k3_hwspinlock = {
    .name = TYPE_TI_K3_HWSPINLOCK,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(taken, TIK3HwSpinlockState,
                             TI_K3_HWSPINLOCK_MAX_LOCKS / 32),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_hwspinlock_properties[] = {
    DEFINE_PROP_UINT32("num-locks", TIK3HwSpinlockState, num_locks,
                       TI_K3_HWSPINLOCK_MAX_LOCKS),
    DEFINE_PROP_UINT32("revision", TIK3HwSpinlockState, revision,
                       0x66FA6100),
};

static void ti_k3_hwspinlock_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_k3_hwspinlock_reset);
    dc->realize = ti_k3_hwspinlock_realize;
    dc->vmsd = &vmstate_ti_k3_hwspinlock;
    dc->user_creatable = false;
    device_class_set_props(dc, ti_k3_hwspinlock_properties);
}

static const TypeInfo ti_k3_hwspinlock_types[] = {
    {
        .name = TYPE_TI_K3_HWSPINLOCK,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3HwSpinlockState),
        .class_init = ti_k3_hwspinlock_class_init,
    },
};

DEFINE_TYPES(ti_k3_hwspinlock_types)
