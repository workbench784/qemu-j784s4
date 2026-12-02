#!/usr/bin/env python3
#
# Functional test of the j742s2-evm machine with TI's whole J742S2 chain
# (Processor SDK Linux ADAS J742S2 11.02.02.05; test_j742s2_evm.py's header
# describes it under test_j742s2_tiboot3_hsfs, and holds the assets): from
# the MCU R5F's tiboot3-j742s2-hs-fs-evm.bin with device-type=hs-fs to the
# Linux shell with four CPUs.  A file of its own so that each guest run is
# one short piece.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import skipIfMissingCommands
from qemu_test import exec_command, exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
import test_j784s4_evm_uboot as uboot
import test_j784s4_evm_tiboot3_hsfs as hsfs
import test_j742s2_evm as j742


class J742s2EvmTiboot3Hsfs(hsfs.J784s4EvmTiboot3Hsfs):

    # the J784S4 cases stay in their own files
    test_tiboot3_hsfs_emmc_boot = None
    test_tiboot3_hsfs_tampered_tispl = None
    test_tiboot3_hsfs_tampered_uboot = None
    test_emmc_uboot_reset = None

    ASSET_BOOT = j742.ASSET_J742S2_BOOT
    ASSET_ROOTFS = j742.ASSET_J742S2_ROOTFS
    DTB = j742.J742S2_DTB
    TIBOOT3 = 'tiboot3-j742s2-hs-fs-evm.bin'

    def stage_root(self):
        '''The trimmed root with the J742S2 dtb also at TI's fdtfile name
        (the parent puts self.DTB at the J784S4 EVM's name).'''
        top, kernel_size = super().stage_root()
        src = os.path.join(top, 'boot/dtb/ti/k3-j784s4-evm.dtb')
        with open(src, 'rb') as f:
            data = f.read()
        with open(os.path.join(top, 'boot/dtb/ti/k3-j742s2-evm.dtb'),
                  'wb') as f:
            f.write(data)
        return top, kernel_size

    def r5_stage(self):
        '''TI's J742S2 R5 SPL: two DDR controllers, tispl.bin's five
        images checked, TF-A started.'''
        self.wait('U-Boot SPL 2025.01')
        self.wait('SYSFW ABI: 4.0')
        self.wait('Initialized 2 DRAM controllers')
        self.wait('Trying to boot from MMC1')
        self.auth(5)
        self.wait('Starting ATF on ARM64 core')

    def a72_stage(self, kernel_size):
        self.wait('BL31: v2.13.0')
        self.wait('OP-TEE version: 4.7.0')
        self.wait('Primary CPU switching to normal world boot')
        self.wait('U-Boot SPL 2025.01')
        self.wait('DM ABI: 3.0')
        self.wait('Trying to boot from MMC1')
        self.auth(2)
        self.wait('U-Boot 2025.01')
        self.wait('SoC:   J742S2 SR1.0 HS-FS')
        self.wait('Model: Texas Instruments J742S2 EVM')
        self.wait('Hit any key')
        exec_command(self, '')
        self.wait(self.UBOOT_PROMPT)
        exec_command(self, self.EMMC_BOOTCMD)
        self.wait(f'{kernel_size} bytes read')
        self.wait('Starting kernel')
        self.wait('Booting Linux on physical CPU 0x0000000000')
        self.wait('j784s4-uboot-root: init started')
        self.wait(self.PROMPT)

    def check_shell(self, marker, partuuid):
        self.run_cmd(f'echo "{marker}=$(grep -c ^processor /proc/cpuinfo)."',
                     f'{marker}=4.')
        self.run_cmd('grep -o "root=PARTUUID=[0-9a-f-]*" /proc/cmdline',
                     f'root=PARTUUID={partuuid}')
        self.run_cmd('grep -o "ti,j742s2-evm" /proc/device-tree/compatible',
                     'ti,j742s2-evm')

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs')
    def test_j742s2_tiboot3_hsfs(self):
        self.require_accelerator('tcg')
        self.set_machine('j742s2-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        image = self.make_emmc(boot, stage)
        tiboot3 = self.scratch_file('tiboot3.bin')
        with open(tiboot3, 'wb') as f:
            f.write(self.read_tiboot3())

        self.vm.set_console()
        self.vm.add_args('-machine', f'tiboot3={tiboot3},device-type=hs-fs',
                         '-m', '16G',
                         '-object', 'memory-backend-ram,id=ram,size=16G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,file={image}',
                         *evm.qemu_log_args(self, 'j742s2-tiboot3-hsfs'))
        self.vm.launch()

        self.r5_stage()
        self.a72_stage(kernel_size)
        self.run_cmd('echo "REL=$(uname -r)."',
                     f'REL={evm.J784s4EvmMachine.KVER}.')
        self.check_shell('CPUS', '%08x-01' % self.DISK_ID_EMMC)
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=60)
        self.check_console_clean()
        self.check_auth_count(1)
        evm.check_qemu_log(self, uboot.UBOOT_UNIMP_ALLOWED)



if __name__ == '__main__':
    LinuxKernelTest.main()
