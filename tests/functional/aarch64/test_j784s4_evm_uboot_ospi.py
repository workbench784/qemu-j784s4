#!/usr/bin/env python3
#
# Functional test that boots TI's own, unmodified boot chain on the
# j784s4-evm machine from OSPI flash: QEMU stands in for the R5 SPL
# (tispl=), the A72 SPL loads u-boot.img from ospi0's S28HS512T in
# 8D-8D-8D, and U-Boot proper then uses the emulated Ethernet (MCU
# CPSW2G, eth0) and the flash, and boots TI's Linux by booti.
#
# Assets: TI's J784S4 boot partition tarball of SDK 11.02.02.05
# (boot-adas-j784s4-evm.tar.gz: tiboot3.bin, tispl.bin, u-boot.img) and
# the SDK's root file system tarball, from which the kernel Image, the
# EVM dtb, BusyBox and the C library are read by name, as in
# test_j784s4_evm.py.  Nothing from either is run on the host.
#
# The ospi0 image is laid out as TI's U-Boot 11.02.18 has the EVM's
# OSPI0 partitions (tools/mk-uboot-ospi.py in the project): tiboot3.bin
# at 0x0, tispl.bin at 0x80000, u-boot.img at 0x280000, everything else
# erased (0xff).  The kernel, dtb and an initramfs go into a directory
# that QEMU's user networking serves by TFTP (-nic user,tftp=).
#
# At U-Boot's prompt the test runs: dhcp (10.0.2.15 from slirp),
# ping 10.0.2.2, tftpboot of the Image, the dtb and the initramfs;
# sf probe, sf erase / sf write / sf read / cmp of 512 KiB of the Image
# at 0x800000 (ospi.rootfs), sf erase again and a read-back compared
# with 0xff, and a 128 KiB sf write of the dtb at 0xc00000 that is left
# in place; then booti to the BusyBox shell.  Then "reboot -f" resets
# the machine, the chain boots again from OSPI, TFTP and booti again to
# the shell, and the guest powers off (sysrq o): TF-A's SYSTEM_OFF must
# end QEMU by itself.  After QEMU has quit, the
# host checks the flash image: 0x800000 erased, the dtb's first 128 KiB
# at 0xc00000.
#
# U-Boot also prints "mdio_register: non unique device name 'mdio@f00'"
# and "phy_connect() failed" for ethernet@c200000 (main CPSW1): its MDIO
# uclass names each bus by its node name (net/mdio-uclass.c l.177) and
# both CPSW2Gs' MDIO nodes are "mdio@f00" in TI's dtb, so the second
# bus is refused whatever the hardware answers.  The test checks that
# eth0 is the MCU CPSW2G and does not use eth1.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import tarfile

from qemu_test import LinuxKernelTest, Asset, skipBigDataTest
from qemu_test import exec_command, exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm


class J784s4EvmUbootOspi(LinuxKernelTest):

    ASSET_BOOT = Asset(
        ('https://dr-download.ti.com/software-development/'
         'software-development-kit-sdk/MD-lOshtRwR8P/11.02.02.05/'
         'boot-adas-j784s4-evm.tar.gz'),
        'b8139d948a0d71dc6be16e176af4a6c2ee682e857eec9cd621c10947d7d0445d')
    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    KERNEL = evm.J784s4EvmMachine.KERNEL
    DTB = evm.J784s4EvmMachine.DTB
    BUSYBOX = evm.J784s4EvmMachine.BUSYBOX
    LIBS = evm.J784s4EvmMachine.LIBS
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE
    read_members = evm.J784s4EvmMachine.read_members
    check_console_clean = evm.J784s4EvmMachine.check_console_clean
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE

    # ospi0: S28HS512T, 64 MiB; TI's U-Boot 11.02.18 partitions
    OSPI_SIZE = 64 * 1024 * 1024
    OSPI_LAYOUT = (('tiboot3.bin', 0x0), ('tispl.bin', 0x80000),
                   ('u-boot.img', 0x280000))
    SF_OFF = 0x800000           # ospi.rootfs
    SF_LEN = 0x80000            # two 256 KiB sectors
    SF_KEEP_OFF = 0xc00000
    SF_KEEP_LEN = 0x20000

    UBOOT = '=> '
    PROMPT = '~ # '
    PANIC = 'Kernel panic - not syncing'

    def boot_files(self):
        '''{name: bytes} of the three boot files from TI's tarball.'''
        names = [n for n, _ in self.OSPI_LAYOUT]
        found = {}
        with tarfile.open(self.ASSET_BOOT.fetch(), mode='r:gz') as tf:
            for m in tf:
                name = os.path.basename(m.name)
                if m.isfile() and name in names:
                    found[name] = tf.extractfile(m).read()
        self.assertEqual(sorted(found), sorted(names))
        return found

    def make_initramfs(self, files):
        cpio = evm.NewcArchive()
        for d in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'etc'):
            cpio.dir(d)
        cpio.chardev('dev/console', 5, 1)
        cpio.chardev('dev/null', 1, 3, 0o666)
        cpio.symlink('bin', 'usr/bin')
        cpio.symlink('lib', 'usr/lib')
        cpio.file(self.BUSYBOX, files[self.BUSYBOX])
        cpio.symlink('usr/bin/busybox', 'busybox.nosuid')
        for soname, path in self.LIBS.items():
            cpio.file(path, files[path])
            if os.path.basename(path) != soname:
                cpio.symlink(os.path.join(os.path.dirname(path), soname),
                             os.path.basename(path))
        # kernel messages off the console after init's marker, as in
        # test_j784s4_evm_uboot.py (a late driver line can land after the
        # shell prompt)
        init = evm.INIT.replace('exec $B sh', '$B dmesg -n 1\nexec $B sh')
        assert init != evm.INIT
        cpio.file('init', init.encode())
        return cpio.finish()

    def uboot(self, command, expect):
        '''Type a U-Boot command, wait for its line, then the prompt.'''
        exec_command_and_wait_for_pattern(self, command, expect,
                                          'Unknown command')
        wait_for_console_pattern(self, self.UBOOT)

    def to_uboot(self):
        '''SPL from OSPI (8D-8D-8D) to U-Boot proper, autoboot stopped.'''
        self.wait_for_console_pattern('U-Boot SPL')
        self.wait_for_console_pattern('Trying to boot from SPI')
        self.wait_for_console_pattern('eth0: ethernet@46000000port@1')
        self.wait_for_console_pattern('Hit any key to stop autoboot')
        exec_command(self, '')
        wait_for_console_pattern(self, self.UBOOT)

    def net_tftp(self, sizes):
        '''DHCP from slirp, ping its gateway, TFTP from slirp.'''
        self.uboot('setenv autoload no', 'autoload')
        self.uboot('dhcp', 'DHCP client bound to address 10.0.2.15')
        self.uboot('printenv ethact', 'ethact=ethernet@46000000port@1')
        self.uboot('ping 10.0.2.2', 'host 10.0.2.2 is alive')
        self.uboot('tftpboot ${loadaddr} Image',
                   f'Bytes transferred = {sizes[0]}')
        self.uboot('tftpboot ${fdtaddr} k3-j784s4-evm.dtb',
                   f'Bytes transferred = {sizes[1]}')
        self.uboot('tftpboot ${rdaddr} initramfs.cpio',
                   f'Bytes transferred = {sizes[2]}')
        self.uboot('setenv rdsize ${filesize}', 'rdsize')

    def booti_shell(self):
        '''booti the TFTP'd kernel, dtb and initramfs to the shell.'''
        self.uboot('setenv bootargs console=ttyS2,115200n8 '
                   'earlycon=ns16550a,mmio32,0x02880000 rdinit=/init',
                   'rdinit')
        exec_command_and_wait_for_pattern(
            self, 'booti ${loadaddr} ${rdaddr}:${rdsize} ${fdtaddr}',
            'Starting kernel', 'Unknown command')
        self.wait_for_console_pattern('Machine model: Texas Instruments '
                                      'J784S4 EVM')
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        exec_command_and_wait_for_pattern(
            self, 'grep -c ^processor /proc/cpuinfo', '8', self.PANIC)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC)

    @skipBigDataTest()
    def test_uboot_ospi_net(self):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine('j784s4-evm')

        boot = self.boot_files()
        ospi = self.scratch_file('ospi0.img')
        img = bytearray(b'\xff' * self.OSPI_SIZE)
        for name, off in self.OSPI_LAYOUT:
            img[off:off + len(boot[name])] = boot[name]
        with open(ospi, 'wb') as f:
            f.write(img)
        tispl = self.scratch_file('tispl.bin')
        with open(tispl, 'wb') as f:
            f.write(boot['tispl.bin'])

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  list(self.LIBS.values()))
        tftp = self.scratch_file('tftp')
        os.makedirs(tftp, exist_ok=True)
        initrd = self.make_initramfs(files)
        for name, data in (('Image', files[self.KERNEL]),
                           ('k3-j784s4-evm.dtb', files[self.DTB]),
                           ('initramfs.cpio', initrd)):
            with open(os.path.join(tftp, name), 'wb') as f:
                f.write(data)
        dtb = files[self.DTB]

        self.vm.set_console()
        self.vm.add_args('-machine',
                         f'tispl={tispl},bootmode=ospi',
                         '-m', '32G',
                         '-object',
                         'memory-backend-ram,id=ram,size=32G,reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=mtd,index=0,format=raw,file={ospi}',
                         '-nic', f'user,model=ti-k3-cpsw,tftp={tftp}',
                         *evm.qemu_log_args(self, 'uboot-ospi'))
        self.vm.launch()

        sizes = (len(files[self.KERNEL]), len(dtb), len(initrd))
        self.to_uboot()
        self.net_tftp(sizes)

        # OSPI flash in 8D: erase, write, read back, erase, read back
        off, n = f'{self.SF_OFF:#x}', f'{self.SF_LEN:#x}'
        same = f'Total of {self.SF_LEN} byte(s) were the same'
        self.uboot('sf probe', 'SF: Detected s28hs512t with page size 512 '
                   'Bytes, erase size 256 KiB, total 64 MiB')
        self.uboot(f'sf erase {off} {n}', 'Erased: OK')
        self.uboot(f'sf write ${{loadaddr}} {off} {n}', 'Written: OK')
        self.uboot(f'sf read 0x90000000 {off} {n}', 'Read: OK')
        self.uboot(f'cmp.b ${{loadaddr}} 0x90000000 {n}', same)
        self.uboot(f'sf erase {off} {n}', 'Erased: OK')
        self.uboot(f'mw.b 0x91000000 0xff {n}', 'mw.b')
        self.uboot(f'sf read 0x90000000 {off} {n}', 'Read: OK')
        self.uboot(f'cmp.b 0x90000000 0x91000000 {n}', same)
        self.uboot(f'sf write ${{fdtaddr}} {self.SF_KEEP_OFF:#x} '
                   f'{self.SF_KEEP_LEN:#x}', 'Written: OK')

        self.booti_shell()

        # reboot -f: PSCI SYSTEM_RESET through TF-A, TISCI SYS_RESET; the
        # whole chain from OSPI again, TFTP and booti again
        exec_command_and_wait_for_pattern(self, 'reboot -f',
                                          'reboot: Restarting system',
                                          self.PANIC)
        self.to_uboot()
        self.net_tftp(sizes)
        self.booti_shell()

        # BusyBox.nosuid has no poweroff applet; sysrq has.  PSCI
        # SYSTEM_OFF goes to TF-A, which puts TISCI device 157 (BOARD0);
        # the DMSC model turns that into a QEMU shutdown, so QEMU must
        # exit by itself.
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=evm.scaled(60))
        self.check_console_clean()

        with open(ospi, 'rb') as f:
            f.seek(self.SF_OFF)
            self.assertEqual(f.read(self.SF_LEN), b'\xff' * self.SF_LEN,
                             'erased range not 0xff in the image')
            f.seek(self.SF_KEEP_OFF)
            self.assertEqual(f.read(self.SF_KEEP_LEN),
                             dtb[:self.SF_KEEP_LEN],
                             'sf write not found in the image')
            f.seek(0x280000)
            self.assertEqual(f.read(len(boot['u-boot.img'])),
                             boot['u-boot.img'])
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
