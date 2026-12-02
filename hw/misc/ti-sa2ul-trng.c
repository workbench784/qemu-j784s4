/*
 * TI SA2UL true random number generator (EIP-76 register subset)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The TRNG of the J784S4's MCU SA2UL sits at 0x40910000 (OP-TEE 4.7.0
 * core/arch/arm/plat-k3/platform_config.h: SA2UL_BASE 0x40900000 for
 * j721e and j784s4, RNG_BASE = SA2UL_BASE + 0x10000; measured: OP-TEE
 * polled 0x40910010 before this model existed). OP-TEE's driver
 * (drivers/sa2ul_rng.c) programs CONFIG, ALARMCNT, FRODETUNE, FROENABLE and CONTROL (ENABLE_TRNG, bit 10), then
 * for each 128 bits polls STATUS.READY (bit 0), reads OUTPUT_0..3 and
 * acknowledges with INTACK (0x10) = READY. Modelled: every register below
 * 0x80 reads back what was written, except STATUS, which reads READY
 * while CONTROL.ENABLE_TRNG is set (never SHUTDOWN_OFLO), and OUTPUT_0..3,
 * which give fresh bytes from qemu_guest_getrandom() on each read while
 * READY, i.e. while ENABLE_TRNG is set, and 0 otherwise (the EIP-76's
 * outputs are valid only after READY, a model choice: the TRNG has no
 * register sheet or text in TRM SPRUJ52E or its workbook, grep trng);
 * INTACK writes are dropped. Not modelled: the FROs, alarms, the startup
 * cycles, the interrupt, and registers from 0x80 on (RAZ/WI, logged).
 * TRM SPRUJ52E names the block MCU_SA3_SS0_EIP_76 (Table 2-2, 128 B; the
 * MCU SA3UL's), region 3 of firewall 1196 (appendix 005).
 *
 * A second instance is the main SA2UL's TRNG, SA2_UL0_EIP_76 at
 * 0x04e10000 (Table 2-1, 128 B; firewall 2578; PSC0 LPSC 32 with the
 * SA2UL), TI's dtb rng@4e10000 "inside-secure,safexcel-eip76" under
 * crypto@4e00000, which Linux's omap-rng (eip76 variant) drives once the
 * SA2UL driver has populated it: CONTROL = 0x2, then unless CONTROL bit
 * 10 is set CONFIG = 0x00220005, FRODETUNE = 0, FROENABLE = 0x00ffffff,
 * CONTROL = 0x400; REV at 0x7c; per 16 bytes STATUS.READY, OUTPUT_0-3 by
 * memcpy_fromio() (8-byte reads on arm64: taken and split into two 4-byte
 * reads, low word first) and INTACK = 1. The same register behaviour
 * serves both. TI's appendix lists no interrupt of either EIP-76 (TI's
 * dtb gives the main one GIC SPI 11): none is wired.
 */

#include "qemu/osdep.h"
#include "qemu/guest-random.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-sa2ul-trng.h"

#define RNG_OUTPUT_3   0x0c
#define RNG_STATUS     0x10 /* reads STATUS, writes INTACK */
#define RNG_CONTROL    0x14
#define RNG_READY      (1U << 0)
#define ENABLE_TRNG    (1U << 10)

static uint64_t ti_sa2ul_trng_read(void *opaque, hwaddr addr, unsigned size)
{
    TISa2ulTrngState *s = opaque;
    uint32_t v;

    if (addr >= TI_SA2UL_TRNG_NREGS * 4) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul-trng: read of 0x%" HWADDR_PRIx
                      " not modelled\n", addr);
        return 0;
    }
    if (addr <= RNG_OUTPUT_3) {
        if (!(s->regs[RNG_CONTROL / 4] & ENABLE_TRNG)) {
            return 0; /* no READY, no valid output */
        }
        qemu_guest_getrandom_nofail(&v, sizeof(v));
        return v;
    }
    /* HW-VERIFY(boot): the MCU SA2UL's TRNG is an EIP-76 at 0x40910000 whose STATUS (0x40910010) reads READY (bit 0) at every read while CONTROL (0x40910014) has ENABLE_TRNG (bit 10) set, with no start-up time and never SHUTDOWN_OFLO, and whose OUTPUT_0-3 (0x40910000-0C) read 0 while it is not enabled; TI: silent (TRM SPRUJ52E and its register workbook have no TRNG register sheet or text; the base and the register use are from OP-TEE 4.7.0 plat-k3 platform_config.h and drivers/sa2ul_rng.c); check: JTAG on an A72 core in the secure world (the firewall gives OP-TEE the TRNG; Linux reads would fault), or a debug print in OP-TEE's sa2ul_rng.c: read 0x40910014 and 0x40910010 after OP-TEE's init, and time the first READY after ENABLE_TRNG is set: the model is right for the driver if READY comes back after each INTACK write (0x40910010 = 1); the delay and any SHUTDOWN_OFLO are the hardware's */
    if (addr == RNG_STATUS) {
        return (s->regs[RNG_CONTROL / 4] & ENABLE_TRNG) ? RNG_READY : 0;
    }
    /* HW-VERIFY(boot): the MCU SA2UL TRNG's OPTIONS (0x40910078) and EIP_REV (0x4091007C) read 0, and its CONFIG, ALARMCNT, FRODETUNE and FROENABLE registers read back what was written; TI: silent (no TRNG register sheet in TRM SPRUJ52E or its workbook; OP-TEE's driver does not read OPTIONS or EIP_REV); check: JTAG on an A72 core in the secure world: memory read of 0x40910078 and 0x4091007C: real EIP-76 hardware is expected to show a non-zero revision, so note the two values for the model */
    return s->regs[addr / 4];
}

static void ti_sa2ul_trng_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    TISa2ulTrngState *s = opaque;

    if (addr >= TI_SA2UL_TRNG_NREGS * 4) {
        qemu_log_mask(LOG_UNIMP, "ti-sa2ul-trng: write of 0x%" HWADDR_PRIx
                      " not modelled\n", addr);
        return;
    }
    if (addr <= RNG_STATUS) {
        return; /* outputs read-only, INTACK: nothing pending to clear */
    }
    s->regs[addr / 4] = val;
}

/* HW-VERIFY(sa2ul): an EIP-76 of the SA2UL/SA3UL takes 64-bit reads of OUTPUT_0-3 as two 32-bit reads, low word first (Linux's memcpy_fromio() in omap-rng.c issues 8-byte reads on arm64); TI: silent (TRM SPRUJ52E Tables 2-1/2-2 give only SA2_UL0_EIP_76 and MCU_SA3_SS0_EIP_76, 128 B); check: on a J784S4 EVM under TI's SDK Linux with the sa2ul driver probed, head -c 64 /dev/hwrng | xxd with 4e10000.rng as rng_current: data without an SError means 64-bit reads work */
static const MemoryRegionOps ti_sa2ul_trng_ops = {
    .read = ti_sa2ul_trng_read,
    .write = ti_sa2ul_trng_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static void ti_sa2ul_trng_reset(DeviceState *dev)
{
    TISa2ulTrngState *s = TI_SA2UL_TRNG(dev);

    memset(s->regs, 0, sizeof(s->regs));
}

static void ti_sa2ul_trng_init(Object *obj)
{
    TISa2ulTrngState *s = TI_SA2UL_TRNG(obj);

    memory_region_init_io(&s->iomem, obj, &ti_sa2ul_trng_ops, s,
                          TYPE_TI_SA2UL_TRNG, TI_SA2UL_TRNG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const VMStateDescription vmstate_ti_sa2ul_trng = {
    .name = TYPE_TI_SA2UL_TRNG,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TISa2ulTrngState, TI_SA2UL_TRNG_NREGS),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_sa2ul_trng_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_sa2ul_trng_reset);
    dc->vmsd = &vmstate_ti_sa2ul_trng;
}

static const TypeInfo ti_sa2ul_trng_info = {
    .name = TYPE_TI_SA2UL_TRNG,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TISa2ulTrngState),
    .instance_init = ti_sa2ul_trng_init,
    .class_init = ti_sa2ul_trng_class_init,
};

static void ti_sa2ul_trng_register(void)
{
    type_register_static(&ti_sa2ul_trng_info);
}

type_init(ti_sa2ul_trng_register)
