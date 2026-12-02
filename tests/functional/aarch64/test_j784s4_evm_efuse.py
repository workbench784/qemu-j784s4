#!/usr/bin/env python3
#
# Functional test of the J784S4 eFuses as TI's software reads them (area
# 9, docs/j784s4/blocks/dmsc-security/registers.md): TI's own boot chain (tispl.bin, u-boot.img and
# the kernel of Processor SDK Linux 11.02.02.05, as test_j784s4_evm_uboot
# builds the SD card) on a j784s4-evm whose fuses say J742S2 (WKUP
# JTAG_USER_ID PKG 2:0 = 7, TRM SPRUJ52E Table 1-2) and carry a MAC for
# the MCU CPSW (MCU MAC_ID0/1), given as efuse=.
#
# - TI U-Boot (drivers/soc/soc_ti_k3.c) reads JTAGID's part number and,
#   for 0xBB80, JTAG_USER_ID's PKG: "SoC:   J742S2 SR1.0 GP".
# - TI Linux (drivers/soc/ti/k3-socinfo.c) knows only the part number:
#   /sys/devices/soc0/family "J784S4", revision "SR1.0".
# - TI Linux's am65-cpsw-nuss reads the MCU CPSW port's MAC from MAC_ID0/1
#   (ti,syscon-efuse): the port's address is the fused MAC.
#
# The implementer's test.
#
# SPDX-License-Identifier: GPL-2.0-or-later

from qemu_test import skipBigDataTest, skipIfMissingCommands
from qemu_test import exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
# the module, not its class: a class in this namespace would run here too
import test_j784s4_evm_uboot as ub


class J784s4EvmEfuse(ub.J784s4EvmUboot):

    # the boots of the parent class run in its own file
    test_emmc_typed_boot = None
    test_sd_untyped_boot = None
    test_emmc_uboot_reset = None

    MAC = '02:11:22:33:44:55'
    EFUSE = ('JTAG_USER_ID=0x2bd00007;MCU.MAC_ID1=0x0211;'
             'MCU.MAC_ID0=0x22334455')

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs', 'mkfs.vfat', 'mcopy')
    def test_ids_and_mac(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        image = self.make_sd(boot, stage)
        tispl = self.scratch_file('tispl.bin')
        with open(tispl, 'wb') as f:
            f.write(boot['tispl.bin'])
        fuses = self.scratch_file('fuses.txt')
        with open(fuses, 'w') as f:
            f.write('# a J742S2 with a fused MCU MAC\n' +
                    self.EFUSE.replace(';', '\n') + '\n')

        self.vm.set_console()
        self.vm.add_args('-machine', f'tispl={tispl},bootmode=sd,'
                         f'efuse=@{fuses}',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=1,format=raw,file={image}',
                         *evm.qemu_log_args(self, 'efuse'))
        self.vm.launch()
        self.wait('U-Boot 2025.01', self.UBOOT_HANG)
        self.wait('SoC:   J742S2 SR1.0 GP', self.UBOOT_HANG)
        self.wait('Starting kernel', self.UBOOT_HANG)
        self.wait('j784s4-uboot-root: init started')
        self.wait(self.PROMPT)
        self.run_cmd('echo "FAM=$(cat /sys/devices/soc0/family)."',
                     'FAM=J784S4.')
        self.run_cmd('echo "REV=$(cat /sys/devices/soc0/revision)."',
                     'REV=SR1.0.')
        self.run_cmd('echo "MACS=$(cat /sys/class/net/*/address | '
                     f'grep -c {self.MAC})."', 'MACS=1.')
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=evm.scaled(60))
        self.check_console_clean()
        evm.check_qemu_log(self, ub.UBOOT_UNIMP_ALLOWED)


if __name__ == '__main__':
    J784s4EvmEfuse.main()
