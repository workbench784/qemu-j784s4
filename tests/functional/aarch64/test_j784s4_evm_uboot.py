#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test that boots TI's own, unmodified boot chain on the
# j784s4-evm machine from the emulated eMMC and SD card to a Linux shell:
# TF-A (BL31 v2.13), OP-TEE, the A72 U-Boot SPL (all three in TI's
# tispl.bin), U-Boot proper (u-boot.img), then TI's kernel from an ext4
# root file system on the card.
#
# The boot files come from TI's "J784S4 Linux boot partition" tarball of
# Processor SDK Linux 11.02.02.05 (boot-adas-j784s4-evm.tar.gz:
# tispl.bin, u-boot.img); the kernel Image (6.12.57-ti), the EVM device
# tree, BusyBox and its C library from the SDK's root file system tarball,
# as test_j784s4_evm.py reads them.  Nothing in either tarball is run on
# the host: they are read as bytes by name.
#
# The machine runs with tispl=<tispl.bin>: QEMU loads TI's FIT as TI's R5
# SPL would (the R5 side, tiboot3.bin, is not emulated) and starts the
# A72s in TF-A; bootmode= sets the DEVSTAT boot pins.  The test builds
# the media itself, with host tools only (mkfs.vfat and mcopy for the
# FAT, mke2fs and debugfs for the ext4; the MBRs are written here), the
# same layout as the docs repo's tools/mk-uboot-media.py:
#
# - eMMC (bootmode=emmc, -drive if=sd,index=0): QEMU's emmc file layout
#   [boot0 4 MiB][boot1 4 MiB][user area 256 MiB].  boot0 holds tispl.bin
#   at sector 0x400 and u-boot.img at sector 0x1400 (TI's raw layout; the
#   SPL reads u-boot.img from there, "Trying to boot from MMC1"); the user
#   area has an MBR with one ext4 partition holding the root.  TI's
#   default environment looks on the SD card (mmcdev 1), so the test
#   stops autoboot at "Hit any key" and types at the "=> " prompt where
#   the root is (mmcdev 0, bootpart 0:1) and that there is no R5F or C7x
#   firmware and no overlay to load (dorprocboot 0, name_overlays empty).
#
# - SD card (bootmode=sd, -drive if=sd,index=1, 256 MiB): an MBR with a
#   bootable FAT partition holding tispl.bin, u-boot.img and a uEnv.txt
#   of ours (dorprocboot=0, name_overlays=) and an ext4 partition with
#   the root.  The SPL loads u-boot.img from the FAT ("Trying to boot
#   from MMC2") and TI's default environment boots the kernel from mmc
#   1:2 with nothing typed.
#
# The root is trimmed (not TI's 8 GB root): /boot/Image,
# /boot/dtb/ti/k3-j784s4-evm.dtb, BusyBox with its libraries and an
# /sbin/init script that prints a marker and starts a shell.  In each
# case the shell must see eight CPUs and the kernel command line must
# name the root partition by the MBR's disk id (root=PARTUUID=...); the
# first boot offlines cpu4-7 (cpu7 last, TF-A's CPU_OFF of a cluster) and
# onlines them again, all eight must be back; then "reboot -f" resets the machine (PSCI SYSTEM_RESET through TF-A, TISCI
# SYS_RESET), the whole chain boots a second time to the shell, and the
# guest powers off ("reboot: Power down"): TF-A's SYSTEM_OFF, a TISCI put
# of BOARD0, must end QEMU by itself.
#
# It fails if the console shows a kernel Oops, a kernel panic or a
# timed-out TISCI message, and on an unimplemented access logged by a
# watched model (test_j784s4_evm.py's check_qemu_log(), with the lines
# U-Boot makes today allowed below); every QEMU runs with
# -d unimp,guest_errors -D <output dir>/qemu-<case>.log.
#
# The machine gets 32 GiB of RAM (TI's EVM, which U-Boot's device tree
# describes) from a memory-backend-ram with reserve=off, so the host
# commits only what the guest touches (about 1.2 GB measured).

import os
import re
import struct
import subprocess
import tarfile

from qemu_test import LinuxKernelTest, Asset, skipBigDataTest
from qemu_test import skipIfMissingCommands
from qemu_test import exec_command, exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm


MiB = 1024 * 1024
SECTOR = 512

INIT = """#!/bin/busybox sh
# /sbin/init of the j784s4 U-Boot test root
B=/bin/busybox
$B mount -t proc proc /proc
$B mount -t sysfs sysfs /sys
$B mount -t devtmpfs devtmpfs /dev 2>/dev/null
$B mkdir -p /tmp /run
$B mount -t tmpfs tmpfs /tmp
$B --install -s 2>/dev/null || for a in $($B --list); do
    [ -e /bin/$a ] || $B ln -s busybox /bin/$a 2>/dev/null; done
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
echo "j784s4-uboot-root: init started"
# kernel messages off the console from here (late driver lines such as
# sdhci's "Power on failed" landed after the shell prompt)
$B dmesg -n 1
exec $B sh
"""

UENV = """# uEnv.txt for QEMU's j784s4-evm: no R5F or C7x firmware, no EthFw
# or vision-apps overlays
dorprocboot=0
name_overlays=
"""

# Unimplemented accesses inside the watched models that TI's U-Boot (SPL
# and proper) makes today, besides test_j784s4_evm.UNIMP_ALLOWED (which
# has the vendor register at 0x200 and the PHY offsets 0x014, 0x018,
# 0x10c and 0x110 that both U-Boot and Linux write).
UBOOT_UNIMP_ALLOWED = [
    # U-Boot's am654_sdhci also writes the PHY window's offset 0x100
    # (stored only by the PHY stub, docs/j784s4/blocks/mmc/model.md).
    re.compile(r'^ti_k3_sdhci_phy_write: /machine/soc/main_sdhci[01]_phy: '
               r'offset 0x100 <- '),
]


class J784s4EvmUboot(LinuxKernelTest):

    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    ASSET_BOOT = Asset(
        ('https://dr-download.ti.com/software-development/'
         'software-development-kit-sdk/MD-lOshtRwR8P/11.02.02.05/'
         'boot-adas-j784s4-evm.tar.gz'),
        'b8139d948a0d71dc6be16e176af4a6c2ee682e857eec9cd621c10947d7d0445d')

    KERNEL = evm.J784s4EvmMachine.KERNEL
    DTB = evm.J784s4EvmMachine.DTB
    BUSYBOX = evm.J784s4EvmMachine.BUSYBOX
    LIBS = evm.J784s4EvmMachine.LIBS
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE
    check_console_clean = evm.J784s4EvmMachine.check_console_clean
    read_members = evm.J784s4EvmMachine.read_members

    PANIC = 'Kernel panic - not syncing'
    # U-Boot's hang() (SPL or proper): nothing more comes, so fail at once
    # instead of waiting for meson's timeout (900 s on 2026-11-29 10:43,
    # an SPL that could not initialise the SD card)
    UBOOT_HANG = 'Please RESET the board'
    PROMPT = '~ # '
    UBOOT_PROMPT = '=> '

    EMMC_BOOT_PART = 4 * MiB        # the machine's emmc boot-partition-size
    EMMC_USER_SIZE = 256 * MiB
    TISPL_SECTOR = 0x400
    UBOOT_SECTOR = 0x1400
    SD_SIZE = 256 * MiB
    FAT_SIZE = 64 * MiB
    PART_START = 2048               # sectors: 1 MiB
    DISK_ID_SD = 0x4a3e5d10
    DISK_ID_EMMC = 0x4a3e5d20

    # Typed at U-Boot's prompt for the eMMC boot.
    EMMC_BOOTCMD = ('setenv mmcdev 0; setenv bootpart 0:1; '
                    'setenv dorprocboot 0; setenv name_overlays; boot')

    def read_boot_files(self):
        '''tispl.bin and u-boot.img from TI's boot partition tarball.'''
        found = {}
        with tarfile.open(self.ASSET_BOOT.fetch(), mode='r:gz') as tf:
            for member in tf:
                name = os.path.basename(member.name)
                if name not in ('tispl.bin', 'u-boot.img') or \
                        name in found:
                    continue
                if not member.isreg() or member.size > 16 * MiB:
                    self.fail(f'{member.name} in the boot tarball is not '
                              'a regular file of a sane size')
                found[name] = tf.extractfile(member).read()
        if len(found) != 2:
            self.fail('tispl.bin or u-boot.img not in the boot tarball')
        return found

    def stage_root(self):
        '''The trimmed root, in a host directory for mke2fs -d.'''
        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  list(self.LIBS.values()))
        interp, needed = evm.elf_needs(files[self.BUSYBOX])
        if interp not in ('/usr/lib/ld-linux-aarch64.so.1',
                          '/lib/ld-linux-aarch64.so.1'):
            self.fail(f'unexpected interpreter {interp} of BusyBox')
        for path in self.LIBS.values():
            needed += evm.elf_needs(files[path])[1]
        for lib in needed:
            if lib not in self.LIBS:
                self.fail(f'library {lib} is needed but not packed')

        top = self.scratch_file('root')
        for d in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'etc', 'mnt',
                  'sbin', 'usr/bin', 'usr/sbin', 'usr/lib', 'boot/dtb/ti'):
            os.makedirs(os.path.join(top, d), exist_ok=True)

        def put(path, data, mode=0o644):
            with open(os.path.join(top, path), 'wb') as f:
                f.write(data)
            os.chmod(os.path.join(top, path), mode)

        put('boot/Image', files[self.KERNEL])
        put('boot/dtb/ti/k3-j784s4-evm.dtb', files[self.DTB])
        put(self.BUSYBOX, files[self.BUSYBOX], 0o755)
        os.symlink('busybox.nosuid', os.path.join(top, 'usr/bin/busybox'))
        os.symlink('usr/bin', os.path.join(top, 'bin'))
        os.symlink('usr/lib', os.path.join(top, 'lib'))
        for soname, path in self.LIBS.items():
            put(path, files[path], 0o755)
            if os.path.basename(path) != soname:
                os.symlink(os.path.basename(path),
                           os.path.join(top, os.path.dirname(path), soname))
        put('sbin/init', INIT.encode(), 0o755)
        return top, len(files[self.KERNEL])

    def run_tool(self, *cmd, data=None):
        res = subprocess.run(cmd, input=data, capture_output=True,
                             timeout=120, check=False)
        if res.returncode:
            self.fail(f'{" ".join(cmd)} failed: '
                      f'{res.stderr.decode(errors="replace")}')

    @staticmethod
    def write_mbr(img, disk_id, parts):
        '''parts: (start sector, sectors, type, bootable) each.'''
        mbr = bytearray(SECTOR)
        struct.pack_into('<I', mbr, 440, disk_id)
        for i, (start, size, typ, boot) in enumerate(parts):
            struct.pack_into('<B3sB3sII', mbr, 446 + 16 * i,
                             0x80 if boot else 0, b'\xfe\xff\xff', typ,
                             b'\xfe\xff\xff', start, size)
        mbr[510:512] = b'\x55\xaa'
        with open(img, 'r+b') as f:
            f.write(mbr)

    @staticmethod
    def copy_into(img, offset, src):
        '''Copy src into img at offset, leaving zero MiBs as holes.'''
        with open(src, 'rb') as fi, open(img, 'r+b') as fo:
            pos = 0
            while True:
                chunk = fi.read(MiB)
                if not chunk:
                    break
                if chunk.count(0) != len(chunk):
                    fo.seek(offset + pos)
                    fo.write(chunk)
                pos += len(chunk)

    def make_ext4(self, stage, size, name):
        path = self.scratch_file(name)
        with open(path, 'wb') as f:
            f.truncate(size)
        self.run_tool('mke2fs', '-q', '-F', '-t', 'ext4', '-L', 'root',
                      '-E', 'root_owner=0:0', '-U', 'clear', '-d', stage,
                      path)
        self.run_tool('debugfs', '-w', '-R', 'mknod /dev/console c 5 1',
                      path)
        self.run_tool('debugfs', '-w', '-R', 'mknod /dev/null c 1 3', path)
        return path

    def make_emmc(self, boot, stage):
        img = self.scratch_file('emmc.img')
        with open(img, 'wb') as f:
            f.truncate(2 * self.EMMC_BOOT_PART + self.EMMC_USER_SIZE)
            for name, sector, limit in (
                    ('tispl.bin', self.TISPL_SECTOR, self.UBOOT_SECTOR),
                    ('u-boot.img', self.UBOOT_SECTOR,
                     self.EMMC_BOOT_PART // SECTOR)):
                if sector * SECTOR + len(boot[name]) > limit * SECTOR:
                    self.fail(f'{name} overflows its boot0 slot')
                f.seek(sector * SECTOR)
                f.write(boot[name])
        # the user area as a disk of its own, behind boot0 and boot1
        user = self.scratch_file('emmc-user.img')
        with open(user, 'wb') as f:
            f.truncate(self.EMMC_USER_SIZE)
        sectors = self.EMMC_USER_SIZE // SECTOR - self.PART_START
        self.write_mbr(user, self.DISK_ID_EMMC,
                       [(self.PART_START, sectors, 0x83, False)])
        ext = self.make_ext4(stage, sectors * SECTOR, 'emmc-root.ext4')
        self.copy_into(user, self.PART_START * SECTOR, ext)
        self.copy_into(img, 2 * self.EMMC_BOOT_PART, user)
        os.unlink(ext)
        os.unlink(user)
        return img

    def make_sd(self, boot, stage):
        img = self.scratch_file('sd.img')
        with open(img, 'wb') as f:
            f.truncate(self.SD_SIZE)
        fat_sectors = self.FAT_SIZE // SECTOR
        ext_start = self.PART_START + fat_sectors
        ext_sectors = self.SD_SIZE // SECTOR - ext_start
        self.write_mbr(img, self.DISK_ID_SD,
                       [(self.PART_START, fat_sectors, 0x0c, True),
                        (ext_start, ext_sectors, 0x83, False)])
        fat = self.scratch_file('sd-boot.vfat')
        self.run_tool('mkfs.vfat', '-n', 'BOOT', '-i', '4a3e5d10', '-C', fat,
                      str(self.FAT_SIZE // 1024))
        names = []
        for name, data in list(boot.items()) + [('uEnv.txt',
                                                  UENV.encode())]:
            path = self.scratch_file(name)
            with open(path, 'wb') as f:
                f.write(data)
            names.append(path)
        self.run_tool('mcopy', '-i', fat, *names, '::')
        self.copy_into(img, self.PART_START * SECTOR, fat)
        ext = self.make_ext4(stage, ext_sectors * SECTOR, 'sd-root.ext4')
        self.copy_into(img, ext_start * SECTOR, ext)
        os.unlink(fat)
        os.unlink(ext)
        return img

    def wait(self, pattern, failure=None):
        wait_for_console_pattern(self, pattern, failure or self.PANIC)

    def run_cmd(self, command, expect):
        '''Type a command and wait for its marker, then the prompt.'''
        exec_command_and_wait_for_pattern(self, command, expect, self.PANIC)
        self.wait(self.PROMPT)

    def boot_chain(self, spl_from, typed, kernel_size):
        '''Follow one boot from TF-A to the Linux shell.'''
        self.wait('BL31: v2.13', self.UBOOT_HANG)
        self.wait('U-Boot SPL', self.UBOOT_HANG)
        # TI's DM firmware version (DM_VERSION, FW_CAPS DM split)
        self.wait("DM ABI: 3.0 (firmware ver 0x000b 'PSDK.11.02.02.02--v11.02.15' patch_ver: 15)", self.UBOOT_HANG)
        self.wait(f'Trying to boot from {spl_from}', self.UBOOT_HANG)
        self.wait('U-Boot 2025.01', self.UBOOT_HANG)
        self.wait('Model: Texas Instruments J784S4 EVM', self.UBOOT_HANG)
        self.wait('DRAM:  2 GiB (total 32 GiB)', self.UBOOT_HANG)
        self.wait('Hit any key', self.UBOOT_HANG)
        if typed:
            exec_command(self, '')
            self.wait(self.UBOOT_PROMPT, self.UBOOT_HANG)
            exec_command(self, self.EMMC_BOOTCMD)
        self.wait(f'{kernel_size} bytes read', self.UBOOT_HANG)
        self.wait('Starting kernel', self.UBOOT_HANG)
        self.wait('Booting Linux on physical CPU 0x0000000000')
        self.wait('j784s4-uboot-root: init started')
        self.wait(self.PROMPT)

    def check_shell(self, marker, partuuid):
        self.run_cmd(f'echo "{marker}=$(grep -c ^processor /proc/cpuinfo)."',
                     f'{marker}=8.')
        self.run_cmd('grep -o "root=PARTUUID=[0-9a-f-]*" /proc/cmdline',
                     f'root=PARTUUID={partuuid}')

    def cpu_hotplug(self):
        '''Offline cluster 1 (cpu4-7), cpu7 last, and online it again.'''
        # cpu7 going off last takes TF-A's long CPU_OFF path: nine TISCI
        # messages back to back, the core's and the cluster's put among
        # them (TF-A k3_psci.c l.116-191).  Lost puts would leave the
        # cores running, and Linux would report "failed to come online".
        cpus = '/sys/devices/system/cpu'
        self.run_cmd(f'for c in 4 5 6 7; do echo 0 > {cpus}/cpu$c/online; '
                     f'done; echo "OFF=$(cat {cpus}/online)."', 'OFF=0-3.')
        self.run_cmd(f'for c in 4 5 6 7; do echo 1 > {cpus}/cpu$c/online; '
                     f'done; echo "ON=$(cat {cpus}/online)."', 'ON=0-7.')
        self.run_cmd('echo "FAILS=$(dmesg | grep -c "failed to come")."',
                     'FAILS=0.')
        self.run_cmd('echo "NOW=$(grep -c ^processor /proc/cpuinfo)."',
                     'NOW=8.')

    def boot_twice(self, bootmode, drive, spl_from, typed, partuuid):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        image = (self.make_emmc if bootmode == 'emmc' else self.make_sd)(
            boot, stage)
        tispl = self.scratch_file('tispl.bin')
        with open(tispl, 'wb') as f:
            f.write(boot['tispl.bin'])

        self.vm.set_console()
        self.vm.add_args('-machine', f'tispl={tispl},bootmode={bootmode}',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'{drive},format=raw,file={image}',
                         *evm.qemu_log_args(self, bootmode))
        self.vm.launch()

        self.boot_chain(spl_from, typed, kernel_size)
        self.check_shell('FIRST', partuuid)
        self.cpu_hotplug()
        exec_command_and_wait_for_pattern(self, 'reboot -f',
                                          'reboot: Restarting system',
                                          self.PANIC)
        self.boot_chain(spl_from, typed, kernel_size)
        self.check_shell('SECOND', partuuid)
        # BusyBox.nosuid has no poweroff applet; sysrq has.  On the
        # firmware path PSCI SYSTEM_OFF goes to TF-A, which puts TISCI
        # device 157 (BOARD0) and waits in WFI; the DMSC model turns that
        # put into a QEMU shutdown, so QEMU must exit by itself.
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=evm.scaled(60))
        self.check_console_clean()
        evm.check_qemu_log(self, UBOOT_UNIMP_ALLOWED)

    SYSFW_ABI = "SYSFW ABI: 4.0 (firmware rev 0x000b 'QEMU J784S4 DMSC')"
    DM_ABI = ("DM ABI: 3.0 (firmware ver 0x000b "
              "'PSDK.11.02.02.02--v11.02.15' patch_ver: 15)")
    SPL_FAIL = 'Please RESET the board'

    def spl_to_prompt(self):
        '''One A72 SPL run up to U-Boot's prompt, autoboot stopped.'''
        self.wait('BL31: v2.13')
        self.wait('U-Boot SPL')
        # the A72 SPL's own TISCI VERSION and DM_VERSION round trips (the
        # OP-TEE line before them has the same text, hence after "SPL")
        wait_for_console_pattern(self, self.SYSFW_ABI, self.SPL_FAIL)
        wait_for_console_pattern(self, self.DM_ABI, self.SPL_FAIL)
        wait_for_console_pattern(self, 'Trying to boot from MMC1',
                                 self.SPL_FAIL)
        wait_for_console_pattern(self, 'U-Boot 2025.01', self.SPL_FAIL)
        self.wait('Hit any key')
        exec_command(self, '')
        self.wait(self.UBOOT_PROMPT)

    @skipBigDataTest()
    def test_emmc_uboot_reset(self):
        '''U-Boot's "reset" (TISCI SYS_RESET from U-Boot proper, sysreset
        ti-sci) twice: each time the A72 SPL that follows must get its own
        answers.  Before the secure proxy cleared its read threads at a
        reset, SYS_RESET's ACK stayed queued in U-Boot's thread and the
        next SPL read it as the answer to its VERSION ("SYSFW ABI: 0.0",
        then every answer one behind, "Please RESET the board").'''
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        img = self.scratch_file('emmc.img')
        with open(img, 'wb') as f:
            f.truncate(2 * self.EMMC_BOOT_PART + self.EMMC_USER_SIZE)
            for name, sector in (('tispl.bin', self.TISPL_SECTOR),
                                 ('u-boot.img', self.UBOOT_SECTOR)):
                f.seek(sector * SECTOR)
                f.write(boot[name])
        tispl = self.scratch_file('tispl.bin')
        with open(tispl, 'wb') as f:
            f.write(boot['tispl.bin'])

        self.vm.set_console()
        self.vm.add_args('-machine', f'tispl={tispl},bootmode=emmc',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,file={img}',
                         *evm.qemu_log_args(self, 'reset'))
        self.vm.launch()
        self.spl_to_prompt()
        for _ in range(2):
            exec_command_and_wait_for_pattern(self, 'reset', 'resetting ...',
                                              self.SPL_FAIL)
            self.spl_to_prompt()
        self.vm.shutdown()
        evm.check_qemu_log(self, UBOOT_UNIMP_ALLOWED)

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs', 'mkfs.vfat', 'mcopy')
    def test_emmc_typed_boot(self):
        self.boot_twice('emmc', 'if=sd,index=0', 'MMC1', True,
                        '%08x-01' % self.DISK_ID_EMMC)

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs', 'mkfs.vfat', 'mcopy')
    def test_sd_untyped_boot(self):
        self.boot_twice('sd', 'if=sd,index=1', 'MMC2', False,
                        '%08x-02' % self.DISK_ID_SD)


if __name__ == '__main__':
    LinuxKernelTest.main()
