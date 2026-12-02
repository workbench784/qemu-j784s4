#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test that boots TI's whole, unmodified HS-FS boot chain on
# the j784s4-evm machine with device-type=hs-fs, from the MCU R5F to a
# Linux shell on the A72s: test_j784s4_evm_tiboot3.py's GP run with TI's
# HS-FS tiboot3 (tiboot3-j784s4-hs-fs-evm.bin, from the same boot
# partition tarball of Processor SDK Linux 11.02.02.05, read as bytes by
# name, nothing in it run on the host) in place of the GP one.
#
# On hs-fs the machine's ROM stand-in checks tiboot3's certificate (its
# signature against the certificate's own key, the component hashes, the
# SWRV) before it places the R5 SPL, and the DMSC model answers
# TISCI_MSG_PROC_AUTH_BOOT_IMAGE, so TI's R5 SPL checks the five images
# of tispl.bin (TF-A, OP-TEE, the A72 SPL and two device trees) and TI's
# A72 SPL the two of u-boot.img: seven "Authentication passed" per boot,
# where the GP chain prints "Skipping authentication on GP device".
# U-Boot proper must report the SoC as "J784S4 SR1.0 HS-FS".
#
# The test checks, in order: the R5 SPL's banner and DRAM setup, three
# authentications, two more, "Starting ATF on ARM64 core", TF-A's and
# OP-TEE's banners, the A72 SPL and its two authentications, U-Boot as
# HS-FS, then types the eMMC boot command (test_j784s4_evm_uboot.py's)
# and at the Linux shell checks the kernel release, eight CPUs and the
# root partition.  "reboot -f" runs the whole chain a second time, to a
# Linux shell with eight CPUs; sysrq power-off must end QEMU.  Any
# "Authentication failed" ends the wait at once; at the end the console
# must hold exactly 14 "Authentication passed" (7 per boot) and no
# "Authentication failed", next to the GP test's bad console lines and
# its unimplemented-access check (-d unimp,guest_errors -D <output
# dir>/qemu-tiboot3-hsfs-emmc.log).
#
# Two more cases boot the same chain with one payload byte flipped in the
# first FIT image of tispl.bin, then of u-boot.img (0x100 bytes past the
# image's TI certificate, so the certificate parses and only the
# payload's hash is wrong; the copy is made in memory, the eMMC with only
# boot0 in the scratch dir): the DMSC NAKs PROC_AUTH_BOOT_IMAGE and TI's
# R5 SPL, then TI's A72 SPL, prints "Authentication failed!" and stops
# ("Please RESET the board"), never reaching TF-A, then U-Boot proper.
# A refused tiboot3 (flipped bytes, low SWRV, wrong smpkh) is the ROM
# stand-in's and is covered by qtest j784s4-secure-boot-test (/rom/...).

import re
import struct

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import skipIfMissingCommands, wait_for_console_pattern
from qemu_test import exec_command, exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
# Modules, not classes: a TestCase class among this module's names would
# be collected and run again here.
import test_j784s4_evm_uboot as uboot
import test_j784s4_evm_tiboot3 as gp


FDT_BEGIN_NODE, FDT_END_NODE, FDT_PROP, FDT_NOP, FDT_END = 1, 2, 3, 4, 9


def fit_first_image(fit):
    '''(offset, size) in the file of the first image under /images of a
    FIT, its data inline ("data") or external ("data-offset" after the
    FDT, or "data-position").'''
    magic, total, off_struct, off_strings = struct.unpack_from('>4I', fit)
    if magic != 0xd00dfeed:
        raise ValueError('not an FDT')
    pos, path, props = off_struct, [], {}
    while True:
        tok, = struct.unpack_from('>I', fit, pos)
        pos += 4
        if tok == FDT_BEGIN_NODE:
            end = fit.index(b'\0', pos)
            path.append(fit[pos:end].decode())
            pos = (end + 4) & ~3
        elif tok == FDT_END_NODE:
            if len(path) == 3 and path[1] == 'images':
                break           # the first image node is complete
            path.pop()
        elif tok == FDT_PROP:
            size, name_off = struct.unpack_from('>II', fit, pos)
            pos += 8
            end = fit.index(b'\0', off_strings + name_off)
            name = fit[off_strings + name_off:end].decode()
            if len(path) == 3 and path[1] == 'images':
                props[name] = (pos, size)
            pos = (pos + size + 3) & ~3
        elif tok == FDT_NOP:
            pass
        else:
            raise ValueError('FIT has no image node')

    def u32(name):
        return struct.unpack_from('>I', fit, props[name][0])[0]

    if 'data' in props:
        return props['data']
    if 'data-position' in props:
        return u32('data-position'), u32('data-size')
    if 'data-offset' in props:
        return ((total + 3) & ~3) + u32('data-offset'), u32('data-size')
    raise ValueError('first FIT image has no data')


def tamper_first_image(fit):
    '''A copy of a FIT with one payload byte of its first image flipped:
    the image is TI's certificate (DER) and then the payload, and the byte
    is 0x100 into the payload, so the certificate still parses and only
    the payload's hash is wrong.'''
    off, size = fit_first_image(fit)
    if fit[off] != 0x30 or fit[off + 1] != 0x82:
        raise ValueError('first FIT image does not start with a certificate')
    cert_len = 4 + (fit[off + 2] << 8 | fit[off + 3])
    if cert_len + 0x100 >= size:
        raise ValueError('first FIT image has no payload past its certificate')
    out = bytearray(fit)
    out[off + cert_len + 0x100] ^= 0x01
    return bytes(out)


class J784s4EvmTiboot3Hsfs(gp.J784s4EvmTiboot3):

    # the GP run stays in its own file
    test_tiboot3_emmc_boot = None

    TIBOOT3 = 'tiboot3-j784s4-hs-fs-evm.bin'
    AUTH_OK = 'Authentication passed'
    AUTH_FAIL = 'Authentication failed'
    AUTH_PER_BOOT = 7
    BAD_CONSOLE = re.compile(gp.J784s4EvmTiboot3.BAD_CONSOLE.pattern +
                             r'|Authentication failed'
                             r'|Skipping authentication on GP device')

    def auth(self, count):
        '''count authentications, failing at once on a refused one.'''
        for _ in range(count):
            wait_for_console_pattern(self, self.AUTH_OK, self.AUTH_FAIL)

    def r5_stage(self):
        '''TI's R5 SPL on the MCU R5F, checking tispl.bin's five images.'''
        self.wait('U-Boot SPL 2025.01')
        self.wait('SYSFW ABI: 4.0')
        self.wait('Initialized 4 DRAM controllers')   # the R5 SPL only
        self.wait('Trying to boot from MMC1')
        self.auth(3)
        self.wait('Loading Environment from nowhere')
        self.auth(2)
        self.wait('Starting ATF on ARM64 core')

    def a72_stage(self, kernel_size):
        '''TF-A, OP-TEE, the A72 SPL (u-boot.img's two images checked)
        and U-Boot on HS-FS, typed, to the shell.'''
        self.wait('BL31: v2.13.0')
        self.wait('OP-TEE version: 4.7.0')
        self.wait('Primary CPU switching to normal world boot')
        self.wait('U-Boot SPL 2025.01')
        # TI's DM firmware version (DM_VERSION, FW_CAPS DM split)
        self.wait("DM ABI: 3.0 (firmware ver 0x000b 'PSDK.11.02.02.02--v11.02.15' patch_ver: 15)")
        self.wait('Trying to boot from MMC1')
        self.auth(2)
        self.wait('U-Boot 2025.01')
        self.wait('SoC:   J784S4 SR1.0 HS-FS')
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

    def check_auth_count(self, boots):
        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            text = f.read()
        self.assertEqual(text.count(self.AUTH_OK), self.AUTH_PER_BOOT * boots,
                         f'"{self.AUTH_OK}" lines')
        self.assertEqual(text.count(self.AUTH_FAIL), 0,
                         f'"{self.AUTH_FAIL}" lines')

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs')
    def test_tiboot3_hsfs_emmc_boot(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        image = self.make_emmc(boot, stage)
        tiboot3 = self.scratch_file('tiboot3.bin')
        with open(tiboot3, 'wb') as f:
            f.write(self.read_tiboot3())

        self.vm.set_console()
        self.vm.add_args('-machine', f'tiboot3={tiboot3},device-type=hs-fs',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,file={image}',
                         *evm.qemu_log_args(self, 'tiboot3-hsfs-emmc'))
        self.vm.launch()

        self.r5_stage()
        self.a72_stage(kernel_size)
        self.run_cmd('echo "REL=$(uname -r)."',
                     f'REL={evm.J784s4EvmMachine.KVER}.')
        self.check_shell('CPUS', '%08x-01' % self.DISK_ID_EMMC)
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
        self.check_auth_count(2)
        evm.check_qemu_log(self, uboot.UBOOT_UNIMP_ALLOWED)


    def make_boot0(self, boot):
        '''An eMMC with tispl.bin and u-boot.img in boot0 and an empty
        user area: a refused image stops the chain before any root.'''
        img = self.scratch_file('emmc-boot0.img')
        with open(img, 'wb') as f:
            f.truncate(2 * self.EMMC_BOOT_PART + self.EMMC_USER_SIZE)
            for name, sector in (('tispl.bin', self.TISPL_SECTOR),
                                 ('u-boot.img', self.UBOOT_SECTOR)):
                f.seek(sector * uboot.SECTOR)
                f.write(boot[name])
        return img

    def launch_tampered(self, name):
        '''Boot TI's HS-FS chain with one payload byte flipped in the first
        FIT image of name (tispl.bin or u-boot.img).'''
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        boot[name] = tamper_first_image(boot[name])
        image = self.make_boot0(boot)
        tiboot3 = self.scratch_file('tiboot3.bin')
        with open(tiboot3, 'wb') as f:
            f.write(self.read_tiboot3())
        self.vm.set_console()
        self.vm.add_args('-machine', f'tiboot3={tiboot3},device-type=hs-fs',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,file={image}')
        self.vm.launch()

    def refused(self, before):
        '''The SPL's NAK path: "Authentication failed!" and its stop, with
        nothing of the next stage (before) on the console.'''
        wait_for_console_pattern(self, 'Authentication failed!', before)
        wait_for_console_pattern(self, 'Please RESET the board', before)
        self.vm.shutdown()
        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            text = f.read()
        self.assertNotIn(before, text)
        return text

    @skipBigDataTest()
    def test_tiboot3_hsfs_tampered_tispl(self):
        '''TI's R5 SPL refuses a tispl.bin with a flipped byte: the DMSC
        NAKs PROC_AUTH_BOOT_IMAGE on the first image's hash.'''
        self.launch_tampered('tispl.bin')
        self.wait('Trying to boot from MMC1')
        text = self.refused('Starting ATF')
        self.assertEqual(text.count(self.AUTH_OK), 3)

    @skipBigDataTest()
    def test_tiboot3_hsfs_tampered_uboot(self):
        '''TI's A72 SPL refuses a u-boot.img with a flipped byte after the
        R5 SPL passed all of tispl.bin: U-Boot proper never starts.'''
        self.launch_tampered('u-boot.img')
        self.r5_stage()
        self.wait('BL31: v2.13.0')
        self.wait('U-Boot SPL 2025.01')
        self.wait('Trying to boot from MMC1')
        text = self.refused('SoC:   J784S4')     # U-Boot proper only
        self.assertEqual(text.count(self.AUTH_OK), 5)


if __name__ == '__main__':
    LinuxKernelTest.main()
