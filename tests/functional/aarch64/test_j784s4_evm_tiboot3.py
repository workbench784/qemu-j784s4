#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test that boots TI's whole, unmodified production boot chain
# on the j784s4-evm machine, from the MCU R5F to a Linux shell on the
# A72s: TI's GP tiboot3.bin (the R5 U-Boot SPL with TIFS and its board
# configuration) on the MCU R5F, which reads tispl.bin from the eMMC's
# boot0 partition and starts A72 core 0 in TF-A (BL31 v2.13), then
# OP-TEE 4.7.0, the A72 U-Boot SPL, U-Boot proper (u-boot.img) and TI's
# 6.12.57-ti kernel from an ext4 root on the eMMC's user area.
#
# The machine runs with tiboot3=<tiboot3-j784s4-gp-evm.bin> and nothing
# else: no tispl= (the R5 SPL loads it, as on the board) and no
# bootmode= (with tiboot3= the boot pins default to eMMC, and the eMMC's
# EXT_CSD boots from boot0).  tiboot3-j784s4-gp-evm.bin, tispl.bin and
# u-boot.img come from TI's "J784S4 Linux boot partition" tarball of
# Processor SDK Linux 11.02.02.05 (boot-adas-j784s4-evm.tar.gz, the
# asset test_j784s4_evm_uboot.py uses, same SHA-256); the root from the
# SDK's root file system tarball.  Nothing in either tarball is run on
# the host: they are read as bytes by name.
#
# The eMMC image, the trimmed root and the typed U-Boot commands are
# test_j784s4_evm_uboot.py's (its eMMC case): this class inherits them
# from J784s4EvmUboot and drops that class's two test methods, so they
# run only once, from their own file.  A file of its own, not a third
# case there: its meson timeout covers the R5 stage (TCG for both CPU
# types), and tools/uboot-ftest-run.sh keeps its two cases.
#
# Everything prints on serial 0 (main_uart8): the R5 SPL's dts takes the
# board's stdout-path, as the A72 side does.  The test checks, in order:
# the R5 SPL's banner and DRAM setup, "Trying to boot from MMC1",
# "Starting ATF on ARM64 core", TF-A's and OP-TEE's banners, the A72 SPL
# and U-Boot, then stops autoboot, types the eMMC boot command, and at
# the Linux shell checks the kernel release (6.12.57-ti-01391-
# gca77f7291a4f-dirty, test_j784s4_evm.py's KVER), eight CPUs and the
# root partition.  Then "reboot -f" resets the machine (PSCI
# SYSTEM_RESET through TF-A, TISCI SYS_RESET): all eight A72s must be
# off again and the R5 back in its SPL, so the whole chain runs a second
# time, from the R5 SPL's banner and DRAM setup to a Linux shell with
# eight CPUs (test_j784s4_evm_uboot.py's reboot, on this path).  It
# ends with sysrq power-off, which must end QEMU by itself (TF-A's
# SYSTEM_OFF, a TISCI put of BOARD0).  It fails on the
# R5 SPL's "TIFS lpm save addr fail" (TISCI_MSG_LPM_SAVE_ADDR NAKed),
# on test_j784s4_evm.py's bad console lines, and on a new unimplemented
# access by a watched model (with -d unimp,guest_errors -D <output
# dir>/qemu-tiboot3-emmc.log).

import os
import re
import tarfile

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import skipIfMissingCommands
from qemu_test import exec_command, exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
# The module, not the class: a TestCase class among this module's names
# would be collected and run again here.
import test_j784s4_evm_uboot as uboot


class J784s4EvmTiboot3(uboot.J784s4EvmUboot):

    # not collected here (unittest only takes callable test* attributes)
    test_emmc_typed_boot = None
    test_sd_untyped_boot = None

    TIBOOT3 = 'tiboot3-j784s4-gp-evm.bin'
    BAD_CONSOLE = re.compile(evm.J784s4EvmMachine.BAD_CONSOLE.pattern +
                             r'|TIFS lpm save addr fail')

    def read_tiboot3(self):
        '''TI's GP tiboot3 from the same boot partition tarball.'''
        with tarfile.open(self.ASSET_BOOT.fetch(), mode='r:gz') as tf:
            for member in tf:
                if os.path.basename(member.name) != self.TIBOOT3:
                    continue
                if not member.isreg() or member.size > 4 * uboot.MiB:
                    self.fail(f'{member.name} in the boot tarball is not '
                              'a regular file of a sane size')
                return tf.extractfile(member).read()
        self.fail(f'{self.TIBOOT3} not in the boot tarball')
        return None

    def r5_stage(self):
        '''TI's R5 SPL on the MCU R5F, up to the A72 start.'''
        self.wait('U-Boot SPL 2025.01')
        self.wait('SYSFW ABI: 4.0')
        self.wait('Initialized 4 DRAM controllers')   # the R5 SPL only
        self.wait('Trying to boot from MMC1')
        self.wait('Skipping authentication on GP device')
        self.wait('Starting ATF on ARM64 core')

    def a72_stage(self, kernel_size):
        '''TF-A, OP-TEE, the A72 SPL and U-Boot, typed, to the shell.'''
        self.wait('BL31: v2.13.0')
        self.wait('OP-TEE version: 4.7.0')
        self.wait('Primary CPU switching to normal world boot')
        self.wait('U-Boot SPL 2025.01')
        # TI's DM firmware version (DM_VERSION, FW_CAPS DM split)
        self.wait("DM ABI: 3.0 (firmware ver 0x000b 'PSDK.11.02.02.02--v11.02.15' patch_ver: 15)")
        self.wait('Trying to boot from MMC1')
        self.wait('U-Boot 2025.01')
        self.wait('Model: Texas Instruments J784S4 EVM')
        self.wait('Hit any key')
        exec_command(self, '')
        self.wait(self.UBOOT_PROMPT)
        exec_command(self, self.EMMC_BOOTCMD)
        self.wait(f'{kernel_size} bytes read')
        self.wait('Starting kernel')
        self.wait('Booting Linux on physical CPU 0x0000000000')
        self.wait('j784s4-uboot-root: init started')
        self.wait(self.PROMPT)

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs')
    def test_tiboot3_emmc_boot(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        image = self.make_emmc(boot, stage)
        tiboot3 = self.scratch_file('tiboot3.bin')
        with open(tiboot3, 'wb') as f:
            f.write(self.read_tiboot3())

        self.vm.set_console()
        # VDD_CPU_AVS's AVS class 0 fuse at 0.825 V (VID 3Ch), not the
        # regulator's 0.800 V start (see the check after the boot)
        self.vm.add_args('-machine', f'tiboot3={tiboot3},'
                         'efuse=VTM_CFG1_VD_OPPVID_2=0x3c00',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,file={image}',
                         *evm.qemu_log_args(self, 'tiboot3-emmc'))
        self.vm.launch()

        self.r5_stage()
        self.a72_stage(kernel_size)
        # TI's R5 SPL (11.02.18) probes k3_avs, which finds AVS0_SUP and
        # OPP_1 in the VTM, but never addresses the TPS62873 at wkup_i2c0
        # 0x40 (measured: no I2C transfer to 0x40 in the whole boot, in an
        # I2C trace of this test). Read from
        # U-Boot's source: tps6287x_regulator has no set_enable, so
        # regulator_autoset() of the always-on supply ends in -ENOSYS and
        # regulator_post_probe() (regulator-uclass.c, "ret != ENOSYS")
        # fails the probe: k3_avs has no supply and leaves the voltage.
        # 0.800 V stays; 0.825 V here would mean a U-Boot that programs it.
        self.assertEqual(self.vm.cmd('qom-get', path='/machine/vdd-cpu-avs',
                                     property='microvolt'), 800000)
        self.assertEqual(self.vm.cmd('qom-get', path='/machine/vdd-core-0v8',
                                     property='microvolt'), 800000)
        self.run_cmd('echo "REL=$(uname -r)."',
                     f'REL={evm.J784s4EvmMachine.KVER}.')
        self.check_shell('CPUS', '%08x-01' % self.DISK_ID_EMMC)
        evm.check_timer(self)
        exec_command_and_wait_for_pattern(self, 'reboot -f',
                                          'reboot: Restarting system',
                                          self.PANIC)
        self.r5_stage()
        self.a72_stage(kernel_size)
        self.check_shell('SECOND', '%08x-01' % self.DISK_ID_EMMC)
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=evm.scaled(60))
        self.check_console_clean()
        evm.check_qemu_log(self, uboot.UBOOT_UNIMP_ALLOWED)


if __name__ == '__main__':
    LinuxKernelTest.main()
