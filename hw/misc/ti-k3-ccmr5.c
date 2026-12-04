/*
 * TI K3 R5FSS CCMR5 (CPU compare module for lockstep), J784S4
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers: TI SDL sdlr_mcu_armss_ccmr5.h (r5/v0, mcupsdk-core, read
 *   as a reference, nothing copied; SHA-256 a0f92a46...) and TI's J784S4
 *   register spreadsheet (J784S4_Registers_Public_20250808, sheet
 *   R5FSS0_COMMON0, region COMPARE_CFG at 0x05B00000 / 0x05B20000 /
 *   0x05B40000 / MCU 0x400F0000): CCMSR1/2/3 at 0x00/0x08/0x10 (CMPE b16
 *   R/W1C, STC b8 R, STET b1 R, STE b0 R), CCMKEYR1/2/3 at 0x04/0x0c/0x14
 *   (MKEY[3:0]: 0000 compare mode, 0110 self-test, 1001 error forcing,
 *   1111 self-test error forcing; other keys mean compare mode), CCMPOLCNTRL
 *   0x18 (POL_INV[7:0]). All reset 0. Block 1 compares the CPU outputs,
 *   2 the VIM, 3 is the inactivity (bus) monitor. CCMSR5/6 of the SDL
 *   header are AM263Px only and not here.
 * - Outputs: TI appendix (J784S4 interrupt inputs): MCU_ESM0 pulse events
 *   96 SELFTEST_ERR, 97 COMPARE_ERR, 98 BUS_MONITOR_ERR, 99
 *   VIM_COMPARE_ERR from MCU_R5FSS0_COMMON0, and 100 CCM_COMPARE_STAT:
 *   TRM Table 6-15 has one line for it, "R5FSS CCMR5 in self test or
 *   split mode interrupt", a pulse; read here as: pulsed when a compare
 *   block is put in self test (key 0110). No pulse is made for split
 *   mode (the CCMR5 has no mode input in the model, and TI's text gives
 *   no moment for it).
 *   HW-VERIFY(r5f): CCM_COMPARE_STAT pulses once when a CCMR5 block's key goes to 0110 (self test), and not otherwise; TI: TRM Table 6-15 "R5FSS CCMR5 in self test or split mode interrupt", Pulse, no other text; check: lockstep MCU_R5FSS0, clear MCU_ESM0 event 100 status, write 0x6 to 0x400F0004, read MCU_ESM0 raw status of event 100; and read it after reset in split mode
 * - Driver: TI SDL sdl_mcu_armss_ccmr5.c (key writes by field insert, CMPE
 *   cleared by writing 1, STC/STE read back).
 * - Modes: TRM SPRUJ52E 6.3.2.5.1 (Table 6-18). Self test (6.3.2.5.1.3):
 *   STC1 or STE1/STET1 set at the end, and the key register keeps showing
 *   0110 until another key is written. Error forcing (6.3.2.5.1.6) sets
 *   CMPE1 and asserts the compare error signal for one cycle, then the
 *   mode switches back by itself and the key reads 0000. Self-test error
 *   forcing (6.3.2.5.1.7) forces the self test error signal and the key
 *   is switched to 0000 after one clock cycle.
 *
 * From TI's J784S4 TRM SPRUJ52E §6.3.2.5 (Tables 6-18 to 6-20) and
 * register sheet 230
 * --------------------------------------------------------------------
 * - Self test (0110): the key reads 0110 until another is written; STC
 *   is set when the test is done and cleared on switching to another
 *   mode (sheet 230 CCMSR1 STC1). The model's test passes at once (STE,
 *   STET 0); the TRM's takes 4 match + 2n mismatch CPU cycles (a choice:
 *   the model's core 1 doesn't execute).
 * - Error forcing (1001) sets CMPE and pulses the block's compare error
 *   output (§6.3.2.5.1.6: this mode forces a compare mismatch, so CMPE1
 *   and the compare error signal are raised, not the self test error
 *   flag and signal); self-test error forcing (1111) pulses
 *   SELFTEST_ERR (§6.3.2.5.1.7); both last one cycle and the key then
 *   reads 0000. Table 6-18's row for 1001 shows "Error" in the self test
 *   error signal column too, against the prose; the model follows the
 *   prose.
 * - A nonzero POL_INV while block 1 is in compare mode is a CPU compare
 *   error that lasts as long as both hold (§6.3.2.5.3: the XOR sits
 *   between CPU1's delay flops, so CPU1's inverted outputs differ from
 *   CPU0's on every cycle; sheet 230's POL_INV: any one inverted signal
 *   causes a compare error). See ccmr5_pol_mismatch().
 *
 * Limits
 * ------
 * - No comparison of the two cores: the model's core 1 doesn't execute.
 *   A compare error is only raised by the keys above, POL_INV or the
 *   qdev GPIO inputs 0..2 (blocks 1..3, rising edge), for fault injection.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "hw/misc/ti-k3-ccmr5.h"
#include "migration/vmstate.h"

#define SR_CMPE     (1u << 16)
#define SR_STC      (1u << 8)
#define SR_STET     (1u << 1)
#define SR_STE      (1u << 0)

#define MKEY_COMPARE        0x0
#define MKEY_SELF_TEST      0x6
#define MKEY_ERR_FORCE      0x9
#define MKEY_ST_ERR_FORCE   0xf

#define R_POLCNTRL  0x18

static const int ccmr5_block_irq[TI_K3_CCMR5_BLOCKS] = {
    TI_K3_CCMR5_IRQ_COMPARE,
    TI_K3_CCMR5_IRQ_VIM_COMPARE,
    TI_K3_CCMR5_IRQ_BUS_MONITOR,
};

static void ccmr5_pulse(TIK3Ccmr5State *s, int irq)
{
    qemu_irq_pulse(s->irq[irq]);
}

static void ccmr5_compare_error(TIK3Ccmr5State *s, int b)
{
    s->sr[b] |= SR_CMPE;
    ccmr5_pulse(s, ccmr5_block_irq[b]);
}

/*
 * Polarity inversion (TRM 6.3.2.5.3): while POL_INV is nonzero and block 1
 * compares (key 0000) the mismatch is permanent, so CMPE1 cannot stay
 * cleared and the compare error keeps being asserted. QEMU has no cycles:
 * the error (CMPE1 and a COMPARE_ERR pulse) is raised at each point where
 * software can see it start again: a POL_INV write that leaves the
 * mismatch on, a key write that puts block 1 back in compare mode with
 * POL_INV set (the TRM's check that the block has left self test: no error
 * means "the CCMR5 block has not switched back to functional mode yet"),
 * and a write of 1 to CMPE1 while it lasts. TI SDL's CCM ESM callback
 * (sdl_ccm_test_app, SDL_CCM_ESM_callBackFunction) writes POL_INV 0 before
 * it clears CMPE1, which on silicon ends the error.
 * HW-VERIFY(r5f): with POL_INV nonzero in compare mode, a write of 1 to CMPE1 leaves it set and pulses COMPARE_ERR (MCU_ESM0 event 97) again, and a key write of 0000 after a self test (0110) with POL_INV already set raises CMPE1 and event 97; TI: TRM 6.3.2.5.3 says the inversion "will cause a CPU compare error generation" and is the check that the block has switched back to functional mode, sheet 230 CCMSR1 CMPE1 "CPU signal compare mismatch"; how often the pulse-type compare error output fires during a lasting mismatch is not stated (read as: at each of the moments above); check: lockstep MCU_R5FSS0 with MCU_ESM0 event 97 not routed to the error pin: write 6 to CCMKEYR1 0x400F0004, 1 to CCMPOLCNTRL 0x400F0018 (no error expected), 0 to 0x400F0004: CCMSR1 0x400F0000 bit 16 and MCU_ESM0 raw status 0x40800460 bit 1 set; clear the ESM bit (write 2 to 0x40800464) and write 0x10000 to 0x400F0000: bit 16 reads 1 again and the ESM bit sets again; write 0 to 0x400F0018, then 0x10000 to 0x400F0000: bit 16 reads 0
 */
static bool ccmr5_pol_mismatch(TIK3Ccmr5State *s)
{
    return s->polcntrl && s->key[0] == MKEY_COMPARE;
}

/*
 * The compare itself is a stub: QEMU does not run CPU1 as the checker in
 * lockstep (the SoC holds it), so a CPU, VIM or inactivity-monitor
 * mismatch never comes from execution, as on a fault-free pair whose
 * registers software initialised (TRM 6.3.2.5.1.2 Note); errors come from
 * the forcing keys, POL_INV and the fault-injection inputs.
 * CCM_COMPARE_STAT is not driven. Said once under -d unimp.
 */
static void ccmr5_log_once(TIK3Ccmr5State *s)
{
    if (!s->logged) {
        s->logged = true;
        qemu_log_mask(LOG_UNIMP, "%s: lockstep compare not modelled (CPU1 "
                      "does not execute: no mismatch from execution); "
                      "CCM_COMPARE_STAT not driven\n",
                      object_get_canonical_path_component(OBJECT(s)));
    }
}

static uint64_t ccmr5_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3Ccmr5State *s = opaque;

    if (addr < R_POLCNTRL) {
        int b = addr / 8;

        return (addr & 4) ? s->key[b] : s->sr[b];
    }
    if (addr == R_POLCNTRL) {
        return s->polcntrl;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad read offset 0x%" HWADDR_PRIx "\n",
                  TYPE_TI_K3_CCMR5, addr);
    return 0;
}

static void ccmr5_write(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size)
{
    TIK3Ccmr5State *s = opaque;
    uint32_t v = val;

    ccmr5_log_once(s);

    if (addr < R_POLCNTRL) {
        int b = addr / 8;
        bool was = ccmr5_pol_mismatch(s);

        if (!(addr & 4)) {
            /* CCMSRn: only CMPE is writable, 1 clears */
            s->sr[b] &= ~(v & SR_CMPE);
            if (b == 0 && (v & SR_CMPE) && was) {
                ccmr5_compare_error(s, 0);  /* the mismatch lasts */
            }
            return;
        }
        s->sr[b] &= ~SR_STC;
        switch (v & 0xf) {
        /* HW-VERIFY(r5f): the CCMR5 self test (MKEY 0110b) completes at once: CCMSRn.STC reads 1 on the first read after the key write, with STE and STET 0; TI: TRM 6.3.2.5.1.3 says STC is set when the self test is done and gives its length (4 match plus 2n mismatch test cycles, as the model's header quotes it); the model collapses the time to zero (a choice); check: on a part whose MCU R5FSS0 runs in lockstep, from code on the MCU R5 or JTAG: write 6 to CCMKEYR1 at 0x400F0004 and read CCMSR1 at 0x400F0000 in a tight loop, counting reads until bit 8 (STC) is 1: software that works with zero reads on the model must also tolerate the count seen; bits 0 and 1 must be 0 at the end */
        case MKEY_SELF_TEST:
            if (s->key[b] != MKEY_SELF_TEST) {
                ccmr5_pulse(s, TI_K3_CCMR5_IRQ_COMPARE_STAT);
            }
            s->key[b] = MKEY_SELF_TEST;
            s->sr[b] = (s->sr[b] & ~(SR_STE | SR_STET)) | SR_STC;
            break;
        /* HW-VERIFY(r5f): CCMR5 error forcing (MKEY 1001b) sets CMPE and pulses only the block's compare error output (MCU_ESM0 event 97 for block 1), not the self test error output (event 96); TI: TRM 6.3.2.5.1.6 prose: error forcing forces a compare mismatch that sets CMPE1 and raises the compare error signal, in place of the self test error flag and signal; Table 6-18's row for 1001 shows "Error" in the self test error signal column too: the TRM disagrees with itself, the prose is followed; check: on a lockstep MCU R5FSS0 with MCU_ESM0's events 96 and 97 disabled as interrupts (the PMIC or reset reaction otherwise fires): write 9 to CCMKEYR1 0x400F0004, then read MCU_ESM0's raw status for events 96-127 at 0x40800460: bit 1 (event 97) set and bit 0 (event 96) clear means the model is right; clear with a write of 3 to 0x40800464 and of 0x10000 to CCMSR1 0x400F0000 */
        case MKEY_ERR_FORCE:
            s->key[b] = MKEY_COMPARE;
            ccmr5_compare_error(s, b);
            break;
        case MKEY_ST_ERR_FORCE:
            /*
             * HW-VERIFY(r5f): in self-test error forcing (1111) the compare
             * stays on: with a CPU1 signal inverted (POL_INV) the forced
             * self-test error comes with a compare error and CMPE1, and no
             * compare-disabled window is modelled; TI: TRM 6.3.2.5.1.7 says
             * both "the compare unit is still running in lockstep mode" and
             * "the core compare disabled signal is asserted on entry and
             * de-asserted when complete", while Table 6-18 (key 1111) gives
             * the compare error signal and CMPE1 as enabled (the model
             * follows the table); check: lockstep MCU_R5FSS0, write 1 to
             * CCMPOLCNTRL 0x400F0018 while the key is 0110 (self test), then
             * 0xF to CCMKEYR1 0x400F0004: CCMSR1 0x400F0000 bit 16 (CMPE1)
             * set and MCU_ESM0 events 96 and 97 raised mean the model is right
             */
            s->key[b] = MKEY_COMPARE;
            ccmr5_pulse(s, TI_K3_CCMR5_IRQ_SELFTEST);
            break;
        default:
            s->key[b] = MKEY_COMPARE;
            break;
        }
        if (!was && ccmr5_pol_mismatch(s)) {
            ccmr5_compare_error(s, 0);      /* back in compare, inverted */
        }
        return;
    }
    if (addr == R_POLCNTRL) {
        s->polcntrl = v & 0xff;
        if (ccmr5_pol_mismatch(s)) {
            ccmr5_compare_error(s, 0);
        }
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: bad write offset 0x%" HWADDR_PRIx
                  " value 0x%" PRIx32 "\n", TYPE_TI_K3_CCMR5, addr, v);
}

static const MemoryRegionOps ccmr5_ops = {
    .read = ccmr5_read,
    .write = ccmr5_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* Fault injection: input b (0..2) raises block b+1's compare error. */
static void ccmr5_inject(void *opaque, int n, int level)
{
    if (level) {
        ccmr5_compare_error(opaque, n);
    }
}

static void ccmr5_reset_hold(Object *obj, ResetType type)
{
    TIK3Ccmr5State *s = TI_K3_CCMR5(obj);

    memset(s->sr, 0, sizeof(s->sr));
    memset(s->key, 0, sizeof(s->key));
    s->polcntrl = 0;
}

static void ccmr5_init(Object *obj)
{
    TIK3Ccmr5State *s = TI_K3_CCMR5(obj);

    memory_region_init_io(&s->iomem, obj, &ccmr5_ops, s, TYPE_TI_K3_CCMR5,
                          TI_K3_CCMR5_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    for (int i = 0; i < TI_K3_CCMR5_IRQ_NUM; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq[i]);
    }
    qdev_init_gpio_in(DEVICE(s), ccmr5_inject, TI_K3_CCMR5_BLOCKS);
}

static const VMStateDescription vmstate_ti_k3_ccmr5 = {
    .name = TYPE_TI_K3_CCMR5,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(sr, TIK3Ccmr5State, TI_K3_CCMR5_BLOCKS),
        VMSTATE_UINT32_ARRAY(key, TIK3Ccmr5State, TI_K3_CCMR5_BLOCKS),
        VMSTATE_UINT32(polcntrl, TIK3Ccmr5State),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_ccmr5_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->vmsd = &vmstate_ti_k3_ccmr5;
    dc->desc = "TI K3 R5FSS CCMR5 compare module";
    rc->phases.hold = ccmr5_reset_hold;
}

static const TypeInfo ti_k3_ccmr5_info = {
    .name = TYPE_TI_K3_CCMR5,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3Ccmr5State),
    .instance_init = ccmr5_init,
    .class_init = ti_k3_ccmr5_class_init,
};

static void ti_k3_ccmr5_register_types(void)
{
    type_register_static(&ti_k3_ccmr5_info);
}

type_init(ti_k3_ccmr5_register_types)
