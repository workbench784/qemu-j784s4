/*
 * TI J742S2 EVM (J742S2XH01EVM; TDA4VPE/TDA4APE, the reduced J784S4 die,
 * 4 Cortex-A72): j742s2-evm
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Board page: docs/j784s4/boards/j742s2-evm.md.
 * - The die: TI data sheet SPRSPB4C "TDA4VPE-Q1, TDA4APE-Q1" (June 2024,
 *   revised August 2026) Table 4-1:

 *   quad-core A72, octal R5F, tri-core C7x, DDRSS0-1 (DDRSS2/3 "No"),
 *   SERDES2 lanes not supported (note 6), CPSW9G at most 4 ports (note
 *   7), DEVICE_ID 0x2BEA/0x2BEB/0x2BE8/0x2BE9 per part and 0x2B25 for
 *   the superset J742S2 (note 10); TRM SPRUJ52E Table 1-2: JTAGID
 *   PARTNO 0xBB80 for J784S4 and J742S2, JTAG_USER_ID PKG 7 "J742S2
 *   device in AND 27mm package".
 * - The board: TI ti-linux-kernel 11.02.18 arch/arm64/boot/dts/ti/
 *   k3-j742s2-evm.dts (the SDK 11.02.02.05 J742S2 rootfs's
 *   k3-j742s2-evm.dtb): the J784S4 EVM's common dtsi
 *   (k3-j784s4-j742s2-evm-common.dtsi: the same UART, PHYs, EEPROM 0x50,
 *   PMIC, expanders), memory@80000000 16 GiB as 2 GiB at 0x8000_0000 and
 *   14 GiB at 0x8_8000_0000; k3-j742s2.dtsi: cpu@0-3 only.
 * - TI U-Boot 11.02.18: j742s2_evm_{r5,a72}_defconfig include the J784S4
 *   EVM's; j784s4_init.c MAX_DDR_CONTROLLERS 2; soc_ti_k3.c names the SoC
 *   "J742S2" from JTAG_USER_ID PKG 7; the clock and power-domain data are
 *   the J784S4 tables (the model's DMSC answers as on J784S4).
 *
 * What it does
 * ------------
 * A child type of j784s4-evm with all its properties and boot paths, the
 * SoC with soc-variant=1 (J742S2, hw/arm/ti-j784s4.c): A72 cluster 1 not
 * created (CPUs 0-3 are the A72s, the R5Fs follow from CPU 4), DDRSS0-1
 * only, no SERDES2, no C71_3, WKUP JTAG_USER_ID 0x2b250007 (the
 * superset's DEVICE_ID, PKG 7). part= picks a production part instead
 * (tda4vpe6, tda4ape6, tda4vpe4, tda4ape4: its DEVICE_ID and Table 4-1's
 * cuts; hw/arm/j784s4-evm.c, j784s4_evm_parts[]). Board ID EEPROM at
 * 0x50 as on the EVM with the name "J742S2XH01EVM" (the data sheet's EVM
 * name; no U-Boot reads it). The
 * vCPU budget: -smp 4 to 12 (4 A72 + 8 R5F), default 12. Default RAM 2
 * GiB as the EVM; the board's 16 GiB (TI's U-Boot dtb) needs -m 16G with
 * a reserve=off memory backend (uboot_ram_size 16 GiB).
 *
 * Left as on the J784S4 (docs/j784s4/boards/j742s2-evm.md): CPSW9G keeps 8 MAC
 * ports (the limit of 4 used ports is the board's), PCIe2/3 and the
 * watchdogs of the absent cores stay in the catch-all map or modelled as
 * on J784S4, the DMSC's device and processor tables are J784S4's (a
 * TISCI request for A72SS1 is accepted; arm_set_cpu_on finds no core).
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "j784s4-evm.h"

static void j742s2_evm_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "TI J742S2 EVM (TDA4VPE/APE, the reduced J784S4 die, "
               "4 Cortex-A72)";
    mc->min_cpus = TI_J742S2_A72_NUM;
    mc->max_cpus = TI_J742S2_A72_NUM + TI_J784S4_R5F_NUM;
    mc->default_cpus = TI_J742S2_A72_NUM + TI_J784S4_R5F_NUM;
}

/*
 * HW-VERIFY(j742s2): WKUP JTAG_USER_ID (0x43000018) of TI's J742S2 EVM reads 0x2b250007 (DEVICE_ID 0x2B25, the superset XJ742S2, PKG 7); TI: SPRSPB4C Table 4-1 note 10 gives 0x2B25 for "the superset device", TRM SPRUJ52E Table 1-2 PKG 7, neither says which part the EVM carries nor bits 15:3; check: read 0x43000018 on the EVM (U-Boot: md.l 0x43000018 1)
 * HW-VERIFY(j742s2): on the reduced die the absent blocks' addresses (DDRSS2/3 0x029d0000/0x029f0000, SERDES2/WIZ2 0x05020000, C71SS3, A72SS1's cores) behave as unmapped space (the catch-all policy), and PCIe2/3, RTI watchdogs 4-7 and CPSW9G ports 5-8 as on J784S4; TI: SPRSPB4C Table 4-1 lists the features as absent, the TRM (one for both dies) gives no register behaviour for them; check: on the EVM read the first word of each block (md.l) and note value or abort
 * HW-VERIFY(j742s2): a TISCI request for an A72SS1 core, C71SS3, DDR2/3 or SERDES2 device is answered as on J784S4 (ACK); TI: silent (TI's U-Boot uses the J784S4 clock and power-domain tables for J742S2); check: on the EVM request an A72SS1 core's device (its ID from TI's TISCI J784S4 device list) with TISCI GET_DEVICE and note ACK or NAK
 * HW-VERIFY(j742s2): the board ID EEPROM's name field is "J742S2XH01EVM"; TI: the data sheet's EVM name, no TI software held reads it; check: U-Boot "i2c dev 0; i2c md 0x50 0 0x40" on the EVM
 */
static void j742s2_evm_instance_init(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    s->soc_variant = TI_J784S4_VARIANT_J742S2;
    s->board_name = "J742S2XH01EVM";
    /* TI's j742s2 U-Boot dtb: memory@80000000 16 GiB */
    s->uboot_ram_size = 16 * GiB;
}

static const TypeInfo j742s2_evm_machine_types[] = {
    {
        .name = TYPE_J742S2_EVM_MACHINE,
        .parent = TYPE_J784S4_EVM_MACHINE,
        .instance_init = j742s2_evm_instance_init,
        .class_init = j742s2_evm_class_init,
    },
};

DEFINE_TYPES(j742s2_evm_machine_types)
