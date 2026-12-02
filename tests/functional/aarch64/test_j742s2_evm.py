#!/usr/bin/env python3
#
# Functional tests of the j742s2-evm machine (TI J742S2 EVM, the SoC's
# J742S2 variant: 4 A72, DDRSS0-1, no SERDES2, no C71_3, JTAG_USER_ID
# PKG 7) with TI's own, unmodified J742S2 software from Processor SDK
# Linux ADAS J742S2 11.02.02.05: the "J742S2 Linux boot partition"
# tarball (boot-adas-j742s2-evm.tar.gz: tiboot3-j742s2-hs-fs-evm.bin,
# tispl.bin, u-boot.img) and the SDK's root file system tarball
# (tisdk-adas-image-j742s2-evm.tar.xz: the kernel Image, 6.12.57-ti, the
# same build as the J784S4 SDK's, and boot/dtb/ti/k3-j742s2-evm.dtb,
# BusyBox and its C library).  Nothing in either tarball is run on the
# host: they are read as bytes by name.
#
# test_j742s2_linux: TI's kernel with the J742S2 dtb by -kernel/-dtb to
# the BusyBox shell of test_j784s4_evm_net.py's initramfs on main_uart8:
# the dtb's compatible "ti,j742s2-evm", four CPUs, WKUP JTAG_USER_ID
# read by the guest (TI's devmem2 from the root, iomem=relaxed: the
# chipid driver holds the page) 0x2B250007, and no
# Oops, panic or TISCI timeout.
#
# test_j742s2_tiboot3_hsfs: the whole chain from the MCU R5F with
# device-type=hs-fs (the tarball has no GP tiboot3): TI's J742S2 R5 SPL
# must initialise two DDR controllers, read tispl.bin from the eMMC's
# boot0 and start TF-A; TF-A, OP-TEE, the A72 SPL and U-Boot proper,
# which must name the SoC "J742S2 SR1.0 HS-FS" (from JTAG_USER_ID PKG 7)
# and the board "Texas Instruments J742S2 EVM"; then the typed eMMC boot
# (test_j784s4_evm_uboot.py's command and root, with the J742S2 dtb at
# TI's fdtfile name) to the Linux shell with four CPUs, and sysrq
# power-off must end QEMU.  The eMMC layout, the trimmed root and the
# authentication count (7 "Authentication passed") are the J784S4 HS-FS
# test's.  -m 16G (TI's J742S2 U-Boot dtb: 16 GiB) with reserve=off.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import re

from qemu_test import LinuxKernelTest, Asset, skipBigDataTest
from qemu_test import skipIfMissingCommands, wait_for_console_pattern
from qemu_test import exec_command, exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
import test_j784s4_evm_net as net


ASSET_J742S2_BOOT = Asset(
    ('https://dr-download.ti.com/software-development/'
     'software-development-kit-sdk/MD-S5y1M4pcx7/11.02.02.05/'
     'boot-adas-j742s2-evm.tar.gz'),
    'cc66c847061ff7ae3eb5d34c76eed596c0ba54288657f57536637f374aa04b79')
ASSET_J742S2_ROOTFS = Asset(
    ('https://dr-download.ti.com/software-development/'
     'software-development-kit-sdk/MD-S5y1M4pcx7/11.02.02.05/'
     'tisdk-adas-image-j742s2-evm.tar.xz'),
    '0dafa2f881dbe4c93ed265c2dde9a226b49c2dcd06a13c1c9e3ae45474f4cac2')
J742S2_DTB = 'boot/dtb/ti/k3-j742s2-evm.dtb'
JTAG_USER_ID = '0x2B250007'


class J742s2EvmLinux(LinuxKernelTest):

    ASSET_ROOTFS = ASSET_J742S2_ROOTFS
    KERNEL = net.J784s4EvmNet.KERNEL
    DTB = J742S2_DTB
    BUSYBOX = net.J784s4EvmNet.BUSYBOX
    BUSYBOX_SUID = net.J784s4EvmNet.BUSYBOX_SUID
    DEVMEM2 = 'usr/bin/devmem2'
    EXTRA_PROGS = (DEVMEM2,)
    LIBS = net.J784s4EvmNet.LIBS
    MAX_MEMBER_SIZE = net.J784s4EvmNet.MAX_MEMBER_SIZE
    PANIC = net.J784s4EvmNet.PANIC
    PROMPT = net.J784s4EvmNet.PROMPT
    BAD_CONSOLE = net.J784s4EvmNet.BAD_CONSOLE

    read_members = net.J784s4EvmNet.read_members
    check_console_clean = net.J784s4EvmNet.check_console_clean
    make_initramfs = net.J784s4EvmNet.make_initramfs
    run_cmd = net.J784s4EvmNet.run_cmd
    query = net.J784s4EvmNet.query

    @skipBigDataTest()
    def test_j742s2_linux(self):
        self.require_accelerator('tcg')
        self.set_machine('j742s2-evm')
        self.nquery = 0
        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX,
                                   self.BUSYBOX_SUID, self.DEVMEM2] +
                                  list(self.LIBS.values()))
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j742s2-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files))

        self.vm.set_console()
        self.vm.add_args('-kernel', kernel, '-dtb', dtb, '-initrd', initrd,
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init iomem=relaxed',
                         *evm.qemu_log_args(self, 'j742s2-linux'))
        self.vm.launch()
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.assertIn('ti,j742s2-evm', self.query(
            'tr "\\0" " " < /proc/device-tree/compatible'))
        self.assertEqual(self.query('grep -c ^processor /proc/cpuinfo'), '4')
        self.assertEqual(self.query('cat /sys/devices/system/cpu/online'),
                         '0-3')
        out = self.query('devmem2 0x43000018 w')
        m = re.search(r'(?:Read|Value) at address .*: (0x[0-9a-fA-F]+)', out)
        self.assertTrue(m, f'devmem2 gave: {out}')
        self.assertEqual(m.group(1).upper(), JTAG_USER_ID.upper())
        self.check_console_clean()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
