/*
 * QEMU ARM TCG-only CPUs.
 *
 * Copyright (c) 2012 SUSE LINUX Products GmbH
 *
 * This code is licensed under the GNU GPL v2 or later.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "cpu.h"
#include "accel/tcg/cpu-ops.h"
#include "internals.h"
#if !defined(CONFIG_USER_ONLY)
#include "hw/core/boards.h"
#endif
#include "cpregs.h"
#include "hw/core/qdev-properties.h"


static void arm926_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);

    cpu->dtb_compatible = "arm,arm926";
    set_feature(&cpu->env, ARM_FEATURE_V5);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_TEST_CLEAN);
    SET_IDREG(&cpu->isar, MIDR, 0x41069265);

    cpu->reset_fpsid = 0x41011090;
    cpu->ctr = 0x1dd20d2;
    cpu->reset_sctlr = 0x00050078;

    /*
     * ARMv5 does not have the ID_ISAR registers, but we can still
     * set the field to indicate Jazelle support within QEMU.
     */
    FIELD_DP32_IDREG(&cpu->isar, ID_ISAR1, JAZELLE, 1);
    /*
     * Similarly, we need to set MVFR0 fields to enable vfp and short vector
     * support even though ARMv5 doesn't have this register.
     */
    cpu->isar.mvfr0 = FIELD_DP32(cpu->isar.mvfr0, MVFR0, FPSHVEC, 1);
    cpu->isar.mvfr0 = FIELD_DP32(cpu->isar.mvfr0, MVFR0, FPSP, 1);
    cpu->isar.mvfr0 = FIELD_DP32(cpu->isar.mvfr0, MVFR0, FPDP, 1);
}

static void arm946_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);

    cpu->dtb_compatible = "arm,arm946";
    set_feature(&cpu->env, ARM_FEATURE_V5);
    set_feature(&cpu->env, ARM_FEATURE_PMSA);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    SET_IDREG(&cpu->isar, MIDR, 0x41059461);
    cpu->ctr = 0x0f004006;
    cpu->reset_sctlr = 0x00000078;
}

static void arm1026_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);

    cpu->dtb_compatible = "arm,arm1026";
    set_feature(&cpu->env, ARM_FEATURE_V5);
    set_feature(&cpu->env, ARM_FEATURE_AUXCR);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_TEST_CLEAN);
    SET_IDREG(&cpu->isar, MIDR, 0x4106a262);
    cpu->reset_fpsid = 0x410110a0;
    cpu->ctr = 0x1dd20d2;
    cpu->reset_sctlr = 0x00050078;
    cpu->reset_auxcr = 1;

    /*
     * ARMv5 does not have the ID_ISAR registers, but we can still
     * set the field to indicate Jazelle support within QEMU.
     */
    FIELD_DP32_IDREG(&cpu->isar, ID_ISAR1, JAZELLE, 1);
    /*
     * Similarly, we need to set MVFR0 fields to enable vfp and short vector
     * support even though ARMv5 doesn't have this register.
     */
    cpu->isar.mvfr0 = FIELD_DP32(cpu->isar.mvfr0, MVFR0, FPSHVEC, 1);
    cpu->isar.mvfr0 = FIELD_DP32(cpu->isar.mvfr0, MVFR0, FPSP, 1);
    cpu->isar.mvfr0 = FIELD_DP32(cpu->isar.mvfr0, MVFR0, FPDP, 1);

    {
        /* The 1026 had an IFAR at c6,c0,0,1 rather than the ARMv6 c6,c0,0,2 */
        ARMCPRegInfo ifar = {
            .name = "IFAR", .cp = 15, .crn = 6, .crm = 0, .opc1 = 0, .opc2 = 1,
            .access = PL1_RW,
            .fieldoffset = offsetof(CPUARMState, cp15.ifar_ns),
            .resetvalue = 0
        };
        define_one_arm_cp_reg(cpu, &ifar);
    }
}

static void arm1136_r2_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;
    /*
     * What qemu calls "arm1136_r2" is actually the 1136 r0p2, ie an
     * older core than plain "arm1136". In particular this does not
     * have the v6K features.
     * These ID register values are correct for 1136 but may be wrong
     * for 1136_r2 (in particular r0p2 does not actually implement most
     * of the ID registers).
     */

    cpu->dtb_compatible = "arm,arm1136";
    set_feature(&cpu->env, ARM_FEATURE_V6);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_DIRTY_REG);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_BLOCK_OPS);
    SET_IDREG(isar, MIDR, 0x4107b362);
    cpu->reset_fpsid = 0x410120b4;
    cpu->isar.mvfr0 = 0x11111111;
    cpu->isar.mvfr1 = 0x00000000;
    cpu->ctr = 0x1dd20d2;
    cpu->reset_sctlr = 0x00050078;
    SET_IDREG(isar, ID_PFR0, 0x111);
    SET_IDREG(isar, ID_PFR1, 0x1);
    SET_IDREG(isar, ID_DFR0, 0x2);
    SET_IDREG(isar, ID_AFR0, 0x3);
    SET_IDREG(isar, ID_MMFR0, 0x01130003);
    SET_IDREG(isar, ID_MMFR1, 0x10030302);
    SET_IDREG(isar, ID_MMFR2, 0x01222110);
    SET_IDREG(isar, ID_ISAR0, 0x00140011);
    SET_IDREG(isar, ID_ISAR1, 0x12002111);
    SET_IDREG(isar, ID_ISAR2, 0x11231111);
    SET_IDREG(isar, ID_ISAR3, 0x01102131);
    SET_IDREG(isar, ID_ISAR4, 0x141);
    cpu->reset_auxcr = 7;
}

static void arm1136_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,arm1136";
    set_feature(&cpu->env, ARM_FEATURE_V6K);
    set_feature(&cpu->env, ARM_FEATURE_V6);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_DIRTY_REG);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_BLOCK_OPS);
    SET_IDREG(isar, MIDR, 0x4117b363);
    cpu->reset_fpsid = 0x410120b4;
    cpu->isar.mvfr0 = 0x11111111;
    cpu->isar.mvfr1 = 0x00000000;
    cpu->ctr = 0x1dd20d2;
    cpu->reset_sctlr = 0x00050078;
    SET_IDREG(isar, ID_PFR0, 0x111);
    SET_IDREG(isar, ID_PFR1, 0x1);
    SET_IDREG(isar, ID_DFR0, 0x2);
    SET_IDREG(isar, ID_AFR0, 0x3);
    SET_IDREG(isar, ID_MMFR0, 0x01130003);
    SET_IDREG(isar, ID_MMFR1, 0x10030302);
    SET_IDREG(isar, ID_MMFR2, 0x01222110);
    SET_IDREG(isar, ID_ISAR0, 0x00140011);
    SET_IDREG(isar, ID_ISAR1, 0x12002111);
    SET_IDREG(isar, ID_ISAR2, 0x11231111);
    SET_IDREG(isar, ID_ISAR3, 0x01102131);
    SET_IDREG(isar, ID_ISAR4, 0x141);
    cpu->reset_auxcr = 7;
}

static void arm1176_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,arm1176";
    set_feature(&cpu->env, ARM_FEATURE_V6K);
    set_feature(&cpu->env, ARM_FEATURE_VAPA);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_DIRTY_REG);
    set_feature(&cpu->env, ARM_FEATURE_CACHE_BLOCK_OPS);
    set_feature(&cpu->env, ARM_FEATURE_EL3);
    SET_IDREG(isar, MIDR, 0x410fb767);
    cpu->reset_fpsid = 0x410120b5;
    cpu->isar.mvfr0 = 0x11111111;
    cpu->isar.mvfr1 = 0x00000000;
    cpu->ctr = 0x1dd20d2;
    cpu->reset_sctlr = 0x00050078;
    SET_IDREG(isar, ID_PFR0, 0x111);
    SET_IDREG(isar, ID_PFR1, 0x11);
    SET_IDREG(isar, ID_DFR0, 0x33);
    SET_IDREG(isar, ID_AFR0, 0);
    SET_IDREG(isar, ID_MMFR0, 0x01130003);
    SET_IDREG(isar, ID_MMFR1, 0x10030302);
    SET_IDREG(isar, ID_MMFR2, 0x01222100);
    SET_IDREG(isar, ID_ISAR0, 0x0140011);
    SET_IDREG(isar, ID_ISAR1, 0x12002111);
    SET_IDREG(isar, ID_ISAR2, 0x11231121);
    SET_IDREG(isar, ID_ISAR3, 0x01102131);
    SET_IDREG(isar, ID_ISAR4, 0x01141);
    cpu->reset_auxcr = 7;
}

static void arm11mpcore_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,arm11mpcore";
    set_feature(&cpu->env, ARM_FEATURE_V6K);
    set_feature(&cpu->env, ARM_FEATURE_VAPA);
    set_feature(&cpu->env, ARM_FEATURE_MPIDR);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    SET_IDREG(isar, MIDR, 0x410fb022);
    cpu->reset_fpsid = 0x410120b4;
    cpu->isar.mvfr0 = 0x11111111;
    cpu->isar.mvfr1 = 0x00000000;
    cpu->ctr = 0x1d192992; /* 32K icache 32K dcache */
    cpu->reset_sctlr = 0x00054078;
    SET_IDREG(isar, ID_PFR0, 0x111);
    SET_IDREG(isar, ID_PFR1, 0x1);
    SET_IDREG(isar, ID_DFR0, 0);
    SET_IDREG(isar, ID_AFR0, 0x2);
    SET_IDREG(isar, ID_MMFR0, 0x01100103);
    SET_IDREG(isar, ID_MMFR1, 0x10020302);
    SET_IDREG(isar, ID_MMFR2, 0x01222000);
    SET_IDREG(isar, ID_ISAR0, 0x00100011);
    SET_IDREG(isar, ID_ISAR1, 0x12002111);
    SET_IDREG(isar, ID_ISAR2, 0x11221011);
    SET_IDREG(isar, ID_ISAR3, 0x01102131);
    SET_IDREG(isar, ID_ISAR4, 0x141);
    cpu->reset_auxcr = 1;
}

static const ARMCPRegInfo cortexa8_cp_reginfo[] = {
    { .name = "L2LOCKDOWN", .cp = 15, .crn = 9, .crm = 0, .opc1 = 1, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "L2AUXCR", .cp = 15, .crn = 9, .crm = 0, .opc1 = 1, .opc2 = 2,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
};

static void cortex_a8_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,cortex-a8";
    set_feature(&cpu->env, ARM_FEATURE_V7);
    set_feature(&cpu->env, ARM_FEATURE_NEON);
    /*
     * The Cortex-A8 doesn't have CPACR.ASEDIS and HCPTR.TASE,
     * so don't set ARM_FEATURE_NEON_TRAPS.
     */
    set_feature(&cpu->env, ARM_FEATURE_THUMB2EE);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_EL3);
    set_feature(&cpu->env, ARM_FEATURE_PMU);
    SET_IDREG(isar, MIDR, 0x410fc080);
    cpu->reset_fpsid = 0x410330c0;
    cpu->isar.mvfr0 = 0x11110222;
    cpu->isar.mvfr1 = 0x00011111;
    cpu->ctr = 0x82048004;
    cpu->reset_sctlr = 0x00c50078;
    SET_IDREG(isar, ID_PFR0, 0x1031);
    SET_IDREG(isar, ID_PFR1, 0x11);
    SET_IDREG(isar, ID_DFR0, 0x400);
    SET_IDREG(isar, ID_AFR0, 0);
    SET_IDREG(isar, ID_MMFR0, 0x31100003);
    SET_IDREG(isar, ID_MMFR1, 0x20000000);
    SET_IDREG(isar, ID_MMFR2, 0x01202000);
    SET_IDREG(isar, ID_MMFR3, 0x11);
    SET_IDREG(isar, ID_ISAR0, 0x00101111);
    SET_IDREG(isar, ID_ISAR1, 0x12112111);
    SET_IDREG(isar, ID_ISAR2, 0x21232031);
    SET_IDREG(isar, ID_ISAR3, 0x11112131);
    SET_IDREG(isar, ID_ISAR4, 0x00111142);
    cpu->isar.dbgdidr = 0x15141000;
    SET_IDREG(isar, CLIDR, (1 << 27) | (2 << 24) | 3);
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 0, 0xe007e01a); /* 16k L1 dcache. */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 1, 0x2007e01a); /* 16k L1 icache. */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 2, 0xf0000000); /* No L2 icache. */
    cpu->reset_auxcr = 2;
    cpu->isar.reset_pmcr_el0 = 0x41002000;
    define_arm_cp_regs(cpu, cortexa8_cp_reginfo);
}

static const ARMCPRegInfo cortexa9_cp_reginfo[] = {
    /*
     * power_control should be set to maximum latency. Again,
     * default to 0 and set by private hook
     */
    { .name = "A9_PWRCTL", .cp = 15, .crn = 15, .crm = 0, .opc1 = 0, .opc2 = 0,
      .access = PL1_RW, .resetvalue = 0,
      .fieldoffset = offsetof(CPUARMState, cp15.c15_power_control) },
    { .name = "A9_DIAG", .cp = 15, .crn = 15, .crm = 0, .opc1 = 0, .opc2 = 1,
      .access = PL1_RW, .resetvalue = 0,
      .fieldoffset = offsetof(CPUARMState, cp15.c15_diagnostic) },
    { .name = "A9_PWRDIAG", .cp = 15, .crn = 15, .crm = 0, .opc1 = 0, .opc2 = 2,
      .access = PL1_RW, .resetvalue = 0,
      .fieldoffset = offsetof(CPUARMState, cp15.c15_power_diagnostic) },
    { .name = "NEONBUSY", .cp = 15, .crn = 15, .crm = 1, .opc1 = 0, .opc2 = 0,
      .access = PL1_RW, .resetvalue = 0, .type = ARM_CP_CONST },
    /* TLB lockdown control */
    { .name = "TLB_LOCKR", .cp = 15, .crn = 15, .crm = 4, .opc1 = 5, .opc2 = 2,
      .access = PL1_W, .resetvalue = 0, .type = ARM_CP_NOP },
    { .name = "TLB_LOCKW", .cp = 15, .crn = 15, .crm = 4, .opc1 = 5, .opc2 = 4,
      .access = PL1_W, .resetvalue = 0, .type = ARM_CP_NOP },
    { .name = "TLB_VA", .cp = 15, .crn = 15, .crm = 5, .opc1 = 5, .opc2 = 2,
      .access = PL1_RW, .resetvalue = 0, .type = ARM_CP_CONST },
    { .name = "TLB_PA", .cp = 15, .crn = 15, .crm = 6, .opc1 = 5, .opc2 = 2,
      .access = PL1_RW, .resetvalue = 0, .type = ARM_CP_CONST },
    { .name = "TLB_ATTR", .cp = 15, .crn = 15, .crm = 7, .opc1 = 5, .opc2 = 2,
      .access = PL1_RW, .resetvalue = 0, .type = ARM_CP_CONST },
};

static void cortex_a9_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,cortex-a9";
    set_feature(&cpu->env, ARM_FEATURE_V7);
    set_feature(&cpu->env, ARM_FEATURE_NEON);
    set_feature(&cpu->env, ARM_FEATURE_NEON_TRAPS);
    set_feature(&cpu->env, ARM_FEATURE_THUMB2EE);
    set_feature(&cpu->env, ARM_FEATURE_EL3);
    set_feature(&cpu->env, ARM_FEATURE_PMU);
    /*
     * Note that A9 supports the MP extensions even for
     * A9UP and single-core A9MP (which are both different
     * and valid configurations; we don't model A9UP).
     */
    set_feature(&cpu->env, ARM_FEATURE_V7MP);
    set_feature(&cpu->env, ARM_FEATURE_CBAR);
    set_feature(&cpu->env, ARM_FEATURE_D32DIS);
    SET_IDREG(isar, MIDR, 0x410fc090);
    cpu->reset_fpsid = 0x41033090;
    cpu->isar.mvfr0 = 0x11110222;
    cpu->isar.mvfr1 = 0x01111111;
    cpu->ctr = 0x80038003;
    cpu->reset_sctlr = 0x00c50078;
    SET_IDREG(isar, ID_PFR0, 0x1031);
    SET_IDREG(isar, ID_PFR1, 0x11);
    SET_IDREG(isar, ID_DFR0, 0x000);
    SET_IDREG(isar, ID_AFR0, 0);
    SET_IDREG(isar, ID_MMFR0, 0x00100103);
    SET_IDREG(isar, ID_MMFR1, 0x20000000);
    SET_IDREG(isar, ID_MMFR2, 0x01230000);
    SET_IDREG(isar, ID_MMFR3, 0x00002111);
    SET_IDREG(isar, ID_ISAR0, 0x00101111);
    SET_IDREG(isar, ID_ISAR1, 0x13112111);
    SET_IDREG(isar, ID_ISAR2, 0x21232041);
    SET_IDREG(isar, ID_ISAR3, 0x11112131);
    SET_IDREG(isar, ID_ISAR4, 0x00111142);
    cpu->isar.dbgdidr = 0x35141000;
    SET_IDREG(isar, CLIDR, (1 << 27) | (1 << 24) | 3);
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 0, 0xe00fe019); /* 16k L1 dcache. */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 1, 0x200fe019); /* 16k L1 icache. */
    cpu->isar.reset_pmcr_el0 = 0x41093000;
    define_arm_cp_regs(cpu, cortexa9_cp_reginfo);
}

#ifndef CONFIG_USER_ONLY
static uint64_t a15_l2ctlr_read(CPUARMState *env, const ARMCPRegInfo *ri)
{
    MachineState *ms = MACHINE(qdev_get_machine());

    /*
     * Linux wants the number of processors from here.
     * Might as well set the interrupt-controller bit too.
     */
    return ((ms->smp.cpus - 1) << 24) | (1 << 23);
}
#endif

static const ARMCPRegInfo cortexa15_cp_reginfo[] = {
#ifndef CONFIG_USER_ONLY
    { .name = "L2CTLR", .cp = 15, .crn = 9, .crm = 0, .opc1 = 1, .opc2 = 2,
      .access = PL1_RW, .resetvalue = 0, .readfn = a15_l2ctlr_read,
      .writefn = arm_cp_write_ignore, },
#endif
    { .name = "L2ECTLR", .cp = 15, .crn = 9, .crm = 0, .opc1 = 1, .opc2 = 3,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
};

static void cortex_a7_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,cortex-a7";
    set_feature(&cpu->env, ARM_FEATURE_V7VE);
    set_feature(&cpu->env, ARM_FEATURE_NEON);
    set_feature(&cpu->env, ARM_FEATURE_NEON_TRAPS);
    set_feature(&cpu->env, ARM_FEATURE_THUMB2EE);
    set_feature(&cpu->env, ARM_FEATURE_GENERIC_TIMER);
    set_feature(&cpu->env, ARM_FEATURE_BACKCOMPAT_CNTFRQ);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CBAR_RO);
    set_feature(&cpu->env, ARM_FEATURE_EL2);
    set_feature(&cpu->env, ARM_FEATURE_EL3);
    set_feature(&cpu->env, ARM_FEATURE_PMU);
    set_feature(&cpu->env, ARM_FEATURE_D32DIS);
    SET_IDREG(isar, MIDR, 0x410fc075);
    cpu->reset_fpsid = 0x41023075;
    cpu->isar.mvfr0 = 0x10110222;
    cpu->isar.mvfr1 = 0x11111111;
    cpu->ctr = 0x84448003;
    cpu->reset_sctlr = 0x00c50078;
    SET_IDREG(isar, ID_PFR0, 0x00001131);
    SET_IDREG(isar, ID_PFR1, 0x00011011);
    SET_IDREG(isar, ID_DFR0, 0x02010555);
    SET_IDREG(isar, ID_AFR0, 0x00000000);
    SET_IDREG(isar, ID_MMFR0, 0x10101105);
    SET_IDREG(isar, ID_MMFR1, 0x40000000);
    SET_IDREG(isar, ID_MMFR2, 0x01240000);
    SET_IDREG(isar, ID_MMFR3, 0x02102211);
    /*
     * a7_mpcore_r0p5_trm, page 4-4 gives 0x01101110; but
     * table 4-41 gives 0x02101110, which includes the arm div insns.
     */
    SET_IDREG(isar, ID_ISAR0, 0x02101110);
    SET_IDREG(isar, ID_ISAR1, 0x13112111);
    SET_IDREG(isar, ID_ISAR2, 0x21232041);
    SET_IDREG(isar, ID_ISAR3, 0x11112131);
    SET_IDREG(isar, ID_ISAR4, 0x10011142);
    cpu->isar.dbgdidr = 0x3515f005;
    cpu->isar.dbgdevid = 0x01110f13;
    cpu->isar.dbgdevid1 = 0x1;
    SET_IDREG(isar, CLIDR, 0x0a200023);
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 0, 0x701fe00a); /* 32K L1 dcache */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 1, 0x201fe00a); /* 32K L1 icache */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 2, 0x711fe07a); /* 4096K L2 unified cache */
    cpu->isar.reset_pmcr_el0 = 0x41072000;
    define_arm_cp_regs(cpu, cortexa15_cp_reginfo); /* Same as A15 */
}

static void cortex_a15_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    cpu->dtb_compatible = "arm,cortex-a15";
    set_feature(&cpu->env, ARM_FEATURE_V7VE);
    set_feature(&cpu->env, ARM_FEATURE_NEON);
    set_feature(&cpu->env, ARM_FEATURE_NEON_TRAPS);
    set_feature(&cpu->env, ARM_FEATURE_THUMB2EE);
    set_feature(&cpu->env, ARM_FEATURE_GENERIC_TIMER);
    set_feature(&cpu->env, ARM_FEATURE_BACKCOMPAT_CNTFRQ);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    set_feature(&cpu->env, ARM_FEATURE_CBAR_RO);
    set_feature(&cpu->env, ARM_FEATURE_EL2);
    set_feature(&cpu->env, ARM_FEATURE_EL3);
    set_feature(&cpu->env, ARM_FEATURE_PMU);
    /* r4p0 cpu, not requiring expensive tlb flush errata */
    SET_IDREG(isar, MIDR, 0x414fc0f0);
    SET_IDREG(isar, REVIDR, 0);
    cpu->reset_fpsid = 0x410430f0;
    cpu->isar.mvfr0 = 0x10110222;
    cpu->isar.mvfr1 = 0x11111111;
    cpu->ctr = 0x8444c004;
    cpu->reset_sctlr = 0x00c50078;
    SET_IDREG(isar, ID_PFR0, 0x00001131);
    SET_IDREG(isar, ID_PFR1, 0x00011011);
    SET_IDREG(isar, ID_DFR0, 0x02010555);
    SET_IDREG(isar, ID_AFR0, 0x00000000);
    SET_IDREG(isar, ID_MMFR0, 0x10201105);
    SET_IDREG(isar, ID_MMFR1, 0x20000000);
    SET_IDREG(isar, ID_MMFR2, 0x01240000);
    SET_IDREG(isar, ID_MMFR3, 0x02102211);
    SET_IDREG(isar, ID_ISAR0, 0x02101110);
    SET_IDREG(isar, ID_ISAR1, 0x13112111);
    SET_IDREG(isar, ID_ISAR2, 0x21232041);
    SET_IDREG(isar, ID_ISAR3, 0x11112131);
    SET_IDREG(isar, ID_ISAR4, 0x10011142);
    cpu->isar.dbgdidr = 0x3515f021;
    cpu->isar.dbgdevid = 0x01110f13;
    cpu->isar.dbgdevid1 = 0x0;
    SET_IDREG(isar, CLIDR, 0x0a200023);
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 0, 0x701fe00a); /* 32K L1 dcache */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 1, 0x201fe00a); /* 32K L1 icache */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 2, 0x711fe07a); /* 4096K L2 unified cache */
    cpu->isar.reset_pmcr_el0 = 0x410F3000;
    define_arm_cp_regs(cpu, cortexa15_cp_reginfo);
}

/*
 * TCM region registers. Without "tcm-region-regs" they read 0 and ignore
 * writes, as QEMU's dummies did. With it (layout as Arm's Cortex-R4/R5
 * TRMs give it, ARM DDI 0460D 4.3.23/4.3.24: base [31:12], size [6:2]
 * read-only, ENABLE [0]) the base
 * and ENABLE are held and the board's hook follows them. They stay in
 * the migrated register list as the constants were (raw value 0 when off).
 */
static void tcm_region_notify(ARMCPU *cpu)
{
    if (cpu->tcm_region_hook) {
        cpu->tcm_region_hook(cpu, cpu->tcm_region_hook_opaque);
    }
}

static uint64_t tcm_region_read(CPUARMState *env, const ARMCPRegInfo *ri)
{
    ARMCPU *cpu = env_archcpu(env);
    int i = ri->opc2;

    if (!cpu->tcm_region_regs) {
        return 0;
    }
    return cpu->tcm_region[i] | (cpu->tcm_region_size[i] & 0x7c);
}

static void tcm_region_write(CPUARMState *env, const ARMCPRegInfo *ri,
                             uint64_t value)
{
    ARMCPU *cpu = env_archcpu(env);

    if (!cpu->tcm_region_regs) {
        return;
    }
    cpu->tcm_region[ri->opc2] = value & 0xfffff001;
    tcm_region_notify(cpu);
}

static uint64_t tcm_region_raw_read(CPUARMState *env, const ARMCPRegInfo *ri)
{
    ARMCPU *cpu = env_archcpu(env);

    return cpu->tcm_region_regs ? cpu->tcm_region[ri->opc2] : 0;
}

static void tcm_region_reset(CPUARMState *env, const ARMCPRegInfo *ri)
{
    ARMCPU *cpu = env_archcpu(env);

    if (!cpu->tcm_region_regs) {
        return;
    }
    if (ri->opc2) {     /* ATCM, DDI 0460D Table 4-44 */
        cpu->tcm_region[1] = (cpu->tcm_loczrama ? 0 : cpu->tcm_init_base) |
                             cpu->tcm_initrama;
    } else {            /* BTCM, Table 4-43 */
        cpu->tcm_region[0] = (cpu->tcm_loczrama ? cpu->tcm_init_base : 0) |
                             cpu->tcm_initramb;
    }
    cpu->tcm_region[ri->opc2] &= 0xfffff001;
    tcm_region_notify(cpu);
}

/*
 * Peripheral interface region registers (ARM DDI 0460D 4.3.x: Normal AXI
 * c15, 0, c0, 1; Virtual AXI c15, 0, c0, 2; AHB c15, 0, c0, 3): base
 * [31:12], size [5:1], enable [0], [11:6] reserved. Without them every
 * access UNDEFs, as the R5 has no dummy c15 space. They hold what is
 * written and reset from the board's pins; after each write and reset
 * the board's "r5_ppr_hook" follows them (the J784S4 gates the core's VIM
 * and RAT by the AHB = VBUSP port's enable and window).
 */
/* HW-VERIFY(r5f): the R5F peripheral interface region registers are MRC/MCR p15, 0, <Rt>, c15, c0, 1 (Normal AXI = TI's VBUSM normal port), c15, c0, 2 (Virtual AXI = VBUSM virtual port) and c15, c0, 3 (AHB = TI's VBUSP port), each base [31:12], size [5:1] (log2(bytes) - 9: 8 MB 0xE, 16 MB 0xF, 32 MB 0x10), enable [0], all three fields writable at PL1; TI: TRM Tables 6-16/6-17 give each port's reset enable, base and size but no register encoding; the encoding is Arm DDI 0460D's (Cortex-R5 TRM, c15 peripheral interface region registers), taken by the model writer; check: on a MAIN R5F core (R5FSS0 core 0) after reset read MRC p15, 0, r0, c15, c0, 1 / 2 / 3: 0x02000021, 0x02000020 and 0x0F80001D mean the model is right; on MCU R5FSS0 core 0 0, 0 and 0x4000001F */
#define R5_PPR_MASK 0xfffff03fu

static uint64_t r5_ppr_read(CPUARMState *env, const ARMCPRegInfo *ri)
{
    return env_archcpu(env)->r5_ppr[ri->opc2 - 1];
}

static void r5_ppr_write(CPUARMState *env, const ARMCPRegInfo *ri,
                         uint64_t value)
{
    ARMCPU *cpu = env_archcpu(env);

    cpu->r5_ppr[ri->opc2 - 1] = value & R5_PPR_MASK;
    if (cpu->r5_ppr_hook) {
        cpu->r5_ppr_hook(cpu, cpu->r5_ppr_hook_opaque);
    }
}

static void r5_ppr_reset(CPUARMState *env, const ARMCPRegInfo *ri)
{
    ARMCPU *cpu = env_archcpu(env);

    cpu->r5_ppr[ri->opc2 - 1] = cpu->r5_ppr_reset[ri->opc2 - 1] &
                                R5_PPR_MASK;
    if (cpu->r5_ppr_hook) {
        cpu->r5_ppr_hook(cpu, cpu->r5_ppr_hook_opaque);
    }
}

static const ARMCPRegInfo cortexr5_cp_reginfo[] = {
    { .name = "BTCM", .cp = 15, .opc1 = 0, .crn = 9, .crm = 1, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_IO,
      .readfn = tcm_region_read, .writefn = tcm_region_write,
      .raw_readfn = tcm_region_raw_read, .raw_writefn = tcm_region_write,
      .resetfn = tcm_region_reset },
    { .name = "ATCM", .cp = 15, .opc1 = 0, .crn = 9, .crm = 1, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_IO,
      .readfn = tcm_region_read, .writefn = tcm_region_write,
      .raw_readfn = tcm_region_raw_read, .raw_writefn = tcm_region_write,
      .resetfn = tcm_region_reset },
    { .name = "DCACHE_INVAL", .cp = 15, .opc1 = 0, .crn = 15, .crm = 5,
      .opc2 = 0, .access = PL1_W, .type = ARM_CP_NOP },
    { .name = "NAXIPIRR", .cp = 15, .opc1 = 0, .crn = 15, .crm = 0,
      .opc2 = 1, .access = PL1_RW, .type = ARM_CP_IO,
      .readfn = r5_ppr_read, .writefn = r5_ppr_write,
      .resetfn = r5_ppr_reset },
    { .name = "VAXIPIRR", .cp = 15, .opc1 = 0, .crn = 15, .crm = 0,
      .opc2 = 2, .access = PL1_RW, .type = ARM_CP_IO,
      .readfn = r5_ppr_read, .writefn = r5_ppr_write,
      .resetfn = r5_ppr_reset },
    { .name = "AHBPIRR", .cp = 15, .opc1 = 0, .crn = 15, .crm = 0,
      .opc2 = 3, .access = PL1_RW, .type = ARM_CP_IO,
      .readfn = r5_ppr_read, .writefn = r5_ppr_write,
      .resetfn = r5_ppr_reset },
};

static const Property r5_tcm_region_props[] = {
    DEFINE_PROP_BOOL("tcm-region-regs", ARMCPU, tcm_region_regs, false),
    DEFINE_PROP_BOOL("tcm-initrama", ARMCPU, tcm_initrama, false),
    DEFINE_PROP_BOOL("tcm-initramb", ARMCPU, tcm_initramb, false),
    DEFINE_PROP_BOOL("tcm-loczrama", ARMCPU, tcm_loczrama, false),
    DEFINE_PROP_UINT32("tcm-init-base", ARMCPU, tcm_init_base, 0),
    DEFINE_PROP_UINT32("ppx-normal", ARMCPU, r5_ppr_reset[0], 0),
    DEFINE_PROP_UINT32("ppx-virtual", ARMCPU, r5_ppr_reset[1], 0),
    DEFINE_PROP_UINT32("ppx-ahb", ARMCPU, r5_ppr_reset[2], 0),
};

static void cortex_r5_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    set_feature(&cpu->env, ARM_FEATURE_V7);
    set_feature(&cpu->env, ARM_FEATURE_V7MP);
    set_feature(&cpu->env, ARM_FEATURE_PMSA);
    set_feature(&cpu->env, ARM_FEATURE_PMU);
    SET_IDREG(isar, MIDR, 0x411fc153); /* r1p3 */
    SET_IDREG(isar, ID_PFR0, 0x0131);
    SET_IDREG(isar, ID_PFR1, 0x001);
    SET_IDREG(isar, ID_DFR0, 0x010400);
    SET_IDREG(isar, ID_AFR0, 0x0);
    SET_IDREG(isar, ID_MMFR0, 0x0210030);
    SET_IDREG(isar, ID_MMFR1, 0x00000000);
    SET_IDREG(isar, ID_MMFR2, 0x01200000);
    SET_IDREG(isar, ID_MMFR3, 0x0211);
    SET_IDREG(isar, ID_ISAR0, 0x02101111);
    SET_IDREG(isar, ID_ISAR1, 0x13112111);
    SET_IDREG(isar, ID_ISAR2, 0x21232141);
    SET_IDREG(isar, ID_ISAR3, 0x01112131);
    SET_IDREG(isar, ID_ISAR4, 0x0010142);
    SET_IDREG(isar, ID_ISAR5, 0x0);
    SET_IDREG(isar, ID_ISAR6, 0x0);
    cpu->mp_is_up = true;
    cpu->pmsav7_dregion = 16;
    cpu->isar.reset_pmcr_el0 = 0x41151800;
    /*
     * Cache identification (ARM DDI 0460D 4.3.3, 4.3.20, 4.3.21): 32 KB
     * L1 instruction and data caches, 4-way, 32-byte lines (the size the
     * SoC's integration picks; TRM SPRUJ52E 6.3.2.2.1). CTR: ARMv7 format,
     * DminLine and IminLine 8 words, PIPT instruction cache. CLIDR: one
     * level, separate I and D (Ctype1 011b), LoUU and LoC 1. CCSIDR:
     * WT, WB, RA and WA all set, NumSets 255, Associativity 3, LineSize 1.
     * QEMU models no cache contents; these only tell software the geometry
     * its maintenance loops walk.
     * HW-VERIFY(r5f): a J784S4 R5F reads CTR 8003C003h, CLIDR 09000003h
     * and CCSIDR F01FE019h for both L1 caches; TI: 6.3.2.2.1 gives 32 KB
     * each, not the register values (Arm DDI 0460D gives the encodings per
     * cache size); check: MRC p15,0,r0,c0,c0,1 / p15,1,r0,c0,c0,1 and,
     * after CSSELR 0 and 1, p15,1,r0,c0,c0,0 on any R5F core.
     */
    cpu->ctr = 0x8003c003;
    SET_IDREG(isar, CLIDR, 0x09000003);
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 0, 0xf01fe019); /* 32K L1 dcache */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 1, 0xf01fe019); /* 32K L1 icache */
    /*
     * ACTLR (ARM DDI 0460D 4.3.17, Table 4-25): read/write; reset CEC
     * b100, the TCM ECC check enables [27:25] from PARECCENRAMm and the
     * external error enables [2:0] from ERRENRAMm (pins: 0 here), the
     * rest 0; [18] reserved. Stored only: QEMU has no caches, branch
     * predictor or TCM ECC for the bits to act on (a TCM ECC check enable
     * is read by the SoC where it models an injected TCM error).
     */
    /* HW-VERIFY(r5f): the R5F cores' ACTLR resets to 00000020h: the TCM ECC check enables ATCMPCEN, B0TCMPCEN and B1TCMPCEN (bits 25-27) and the external error enables (bits 2:0) reset to 0; TI: TRM 6.3.2.3 names ACTLR.ATCMPCEN, B0TCMPCEN and B1TCMPCEN as the TCM ECC enables but not their reset; Arm DDI 0460D Table 4-25 takes their reset from the PARECCENRAM pins, which TI's documents do not give (0 assumed); check: JTAG on any R5F core held at its first instruction (MCU R5 core 0 at the R5 SPL's entry 0x41C00000, or a MAIN core started halted through remoteproc): read ACTLR (MRC p15, 0, r0, c1, c0, 1): 0x00000020 means the model is right; bits 27:25 set mean the SoC ties the ECC enables high */
    cpu->reset_auxcr = 0x20;
    cpu->auxcr_writable = 0xfffbffff;
    /*
     * SCTLR (ARM DDI 0460D 4.3.16, Table 4-24): the should-be-one bits
     * [23:22], FI [21], [18], [16], Z [11] and [6:3] read 1; TE, NMFI, EE,
     * IE and V come from pins (0 here; a board sets TE and NMFI at the
     * core's reset, NMFI is read-only: sctlr_write()).
     * HW-VERIFY(r5f): a J784S4 R5F's SCTLR reads 0x00E50878 after reset (TEINIT, NMFI_EN 0); TI: silent (Arm DDI 0460D Table 4-24 gives the bits, the pins' values on this SoC are not stated); check: firmware reads SCTLR (MRC p15,0,r0,c1,c0,0) first thing after reset
     */
    cpu->reset_sctlr = 0x00e50878;
    define_arm_cp_regs(cpu, cortexr5_cp_reginfo);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[0]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[1]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[2]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[3]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[4]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[5]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[6]);
    qdev_property_add_static(DEVICE(obj), &r5_tcm_region_props[7]);
}

static const ARMCPRegInfo cortex_r52_cp_reginfo[] = {
    { .name = "CPUACTLR", .cp = 15, .opc1 = 0, .crm = 15,
      .access = PL1_RW, .type = ARM_CP_CONST | ARM_CP_64BIT, .resetvalue = 0 },
    { .name = "IMP_ATCMREGIONR",
      .cp = 15, .opc1 = 0, .crn = 9, .crm = 1, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_BTCMREGIONR",
      .cp = 15, .opc1 = 0, .crn = 9, .crm = 1, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_CTCMREGIONR",
      .cp = 15, .opc1 = 0, .crn = 9, .crm = 1, .opc2 = 2,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_CSCTLR",
      .cp = 15, .opc1 = 1, .crn = 9, .crm = 1, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_BPCTLR",
      .cp = 15, .opc1 = 1, .crn = 9, .crm = 1, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_MEMPROTCLR",
      .cp = 15, .opc1 = 1, .crn = 9, .crm = 1, .opc2 = 2,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_SLAVEPCTLR",
      .cp = 15, .opc1 = 0, .crn = 11, .crm = 0, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_PERIPHREGIONR",
      .cp = 15, .opc1 = 0, .crn = 15, .crm = 0, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_FLASHIFREGIONR",
      .cp = 15, .opc1 = 0, .crn = 15, .crm = 0, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_BUILDOPTR",
      .cp = 15, .opc1 = 0, .crn = 15, .crm = 2, .opc2 = 0,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_PINOPTR",
      .cp = 15, .opc1 = 0, .crn = 15, .crm = 2, .opc2 = 7,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_QOSR",
      .cp = 15, .opc1 = 1, .crn = 15, .crm = 3, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_BUSTIMEOUTR",
      .cp = 15, .opc1 = 1, .crn = 15, .crm = 3, .opc2 = 2,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_INTMONR",
      .cp = 15, .opc1 = 1, .crn = 15, .crm = 3, .opc2 = 4,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_ICERR0",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 0, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_ICERR1",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 0, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_DCERR0",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 1, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_DCERR1",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 1, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_TCMERR0",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 2, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_TCMERR1",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 2, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_TCMSYNDR0",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 2, .opc2 = 2,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_TCMSYNDR1",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 2, .opc2 = 3,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_FLASHERR0",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 3, .opc2 = 0,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_FLASHERR1",
      .cp = 15, .opc1 = 2, .crn = 15, .crm = 3, .opc2 = 1,
      .access = PL1_RW, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_CDBGDR0",
      .cp = 15, .opc1 = 3, .crn = 15, .crm = 0, .opc2 = 0,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_CBDGBR1",
      .cp = 15, .opc1 = 3, .crn = 15, .crm = 0, .opc2 = 1,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_TESTR0",
      .cp = 15, .opc1 = 4, .crn = 15, .crm = 0, .opc2 = 0,
      .access = PL1_R, .type = ARM_CP_CONST, .resetvalue = 0 },
    { .name = "IMP_TESTR1",
      .cp = 15, .opc1 = 4, .crn = 15, .crm = 0, .opc2 = 1,
      .access = PL1_W, .type = ARM_CP_NOP, .resetvalue = 0 },
    { .name = "IMP_CDBGDCI",
      .cp = 15, .opc1 = 0, .crn = 15, .crm = 15, .opc2 = 0,
      .access = PL1_W, .type = ARM_CP_NOP, .resetvalue = 0 },
    { .name = "IMP_CDBGDCT",
      .cp = 15, .opc1 = 3, .crn = 15, .crm = 2, .opc2 = 0,
      .access = PL1_W, .type = ARM_CP_NOP, .resetvalue = 0 },
    { .name = "IMP_CDBGICT",
      .cp = 15, .opc1 = 3, .crn = 15, .crm = 2, .opc2 = 1,
      .access = PL1_W, .type = ARM_CP_NOP, .resetvalue = 0 },
    { .name = "IMP_CDBGDCD",
      .cp = 15, .opc1 = 3, .crn = 15, .crm = 4, .opc2 = 0,
      .access = PL1_W, .type = ARM_CP_NOP, .resetvalue = 0 },
    { .name = "IMP_CDBGICD",
      .cp = 15, .opc1 = 3, .crn = 15, .crm = 4, .opc2 = 1,
      .access = PL1_W, .type = ARM_CP_NOP, .resetvalue = 0 },
};


static void cortex_r52_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    ARMISARegisters *isar = &cpu->isar;

    set_feature(&cpu->env, ARM_FEATURE_V8);
    set_feature(&cpu->env, ARM_FEATURE_EL2);
    set_feature(&cpu->env, ARM_FEATURE_PMSA);
    set_feature(&cpu->env, ARM_FEATURE_NEON);
    set_feature(&cpu->env, ARM_FEATURE_NEON_TRAPS);
    set_feature(&cpu->env, ARM_FEATURE_GENERIC_TIMER);
    set_feature(&cpu->env, ARM_FEATURE_BACKCOMPAT_CNTFRQ);
    set_feature(&cpu->env, ARM_FEATURE_CBAR_RO);
    set_feature(&cpu->env, ARM_FEATURE_AUXCR);
    SET_IDREG(isar, MIDR, 0x411fd133); /* r1p3 */
    SET_IDREG(isar, REVIDR, 0);
    cpu->reset_fpsid = 0x41034023;
    cpu->isar.mvfr0 = 0x10110222;
    cpu->isar.mvfr1 = 0x12111111;
    cpu->isar.mvfr2 = 0x00000043;
    cpu->ctr = 0x8144c004;
    cpu->reset_sctlr = 0x30c50838;
    SET_IDREG(isar, ID_PFR0, 0x00000131);
    SET_IDREG(isar, ID_PFR1, 0x10111001);
    SET_IDREG(isar, ID_DFR0, 0x03010006);
    SET_IDREG(isar, ID_AFR0, 0x00000000);
    SET_IDREG(isar, ID_MMFR0, 0x00211040);
    SET_IDREG(isar, ID_MMFR1, 0x40000000);
    SET_IDREG(isar, ID_MMFR2, 0x01200000);
    SET_IDREG(isar, ID_MMFR3, 0xf0102211);
    SET_IDREG(isar, ID_MMFR4, 0x00000010);
    SET_IDREG(isar, ID_ISAR0, 0x02101110);
    SET_IDREG(isar, ID_ISAR1, 0x13112111);
    SET_IDREG(isar, ID_ISAR2, 0x21232142);
    SET_IDREG(isar, ID_ISAR3, 0x01112131);
    SET_IDREG(isar, ID_ISAR4, 0x00010142);
    SET_IDREG(isar, ID_ISAR5, 0x00010001);
    cpu->isar.dbgdidr = 0x77168000;
    SET_IDREG(isar, CLIDR, (1 << 27) | (1 << 24) | 0x3);
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 0, 0x700fe01a); /* 32KB L1 dcache */
    SET_IDREG_DEMUX(isar, CCSIDR_EL1, 1, 0x201fe00a); /* 32KB L1 icache */

    cpu->pmsav7_dregion = 16;
    cpu->pmsav8r_hdregion = 16;

    define_arm_cp_regs(cpu, cortex_r52_cp_reginfo);
}

static void cortex_r5f_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);

    cortex_r5_initfn(obj);
    cpu->isar.mvfr0 = 0x10110221;
    cpu->isar.mvfr1 = 0x00000011;
}

static void ti925t_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    set_feature(&cpu->env, ARM_FEATURE_V4T);
    set_feature(&cpu->env, ARM_FEATURE_OMAPCP);
    SET_IDREG(&cpu->isar, MIDR, ARM_CPUID_TI925T);
    cpu->ctr = 0x5109149;
    cpu->reset_sctlr = 0x00000070;
}

static void sa1100_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);

    cpu->dtb_compatible = "intel,sa1100";
    set_feature(&cpu->env, ARM_FEATURE_STRONGARM);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    SET_IDREG(&cpu->isar, MIDR, 0x4401A11B);
    cpu->reset_sctlr = 0x00000070;
}

static void sa1110_initfn(Object *obj)
{
    ARMCPU *cpu = ARM_CPU(obj);
    set_feature(&cpu->env, ARM_FEATURE_STRONGARM);
    set_feature(&cpu->env, ARM_FEATURE_DUMMY_C15_REGS);
    SET_IDREG(&cpu->isar, MIDR, 0x6901B119);
    cpu->reset_sctlr = 0x00000070;
}

static const ARMCPUInfo arm_tcg_cpus[] = {
    { .name = "arm926",      .initfn = arm926_initfn },
    { .name = "arm946",      .initfn = arm946_initfn },
    { .name = "arm1026",     .initfn = arm1026_initfn },
    /*
     * What QEMU calls "arm1136-r2" is actually the 1136 r0p2, i.e. an
     * older core than plain "arm1136". In particular this does not
     * have the v6K features.
     */
    { .name = "arm1136-r2",  .initfn = arm1136_r2_initfn },
    { .name = "arm1136",     .initfn = arm1136_initfn },
    { .name = "arm1176",     .initfn = arm1176_initfn },
    { .name = "arm11mpcore", .initfn = arm11mpcore_initfn },
    { .name = "cortex-a7",   .initfn = cortex_a7_initfn },
    { .name = "cortex-a8",   .initfn = cortex_a8_initfn },
    { .name = "cortex-a9",   .initfn = cortex_a9_initfn },
    { .name = "cortex-a15",  .initfn = cortex_a15_initfn },
    { .name = "cortex-r5",   .initfn = cortex_r5_initfn },
    { .name = "cortex-r5f",  .initfn = cortex_r5f_initfn },
    { .name = "cortex-r52",  .initfn = cortex_r52_initfn },
    { .name = "ti925t",      .initfn = ti925t_initfn },
    { .name = "sa1100",      .initfn = sa1100_initfn },
    { .name = "sa1110",      .initfn = sa1110_initfn },
};

static void arm_tcg_cpu_register_types(void)
{
    size_t i;

    for (i = 0; i < ARRAY_SIZE(arm_tcg_cpus); ++i) {
        arm_cpu_register(&arm_tcg_cpus[i]);
    }
}

type_init(arm_tcg_cpu_register_types)
