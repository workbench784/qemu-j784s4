#!/usr/bin/env python3
#
# Functional test of the aquila-am69-dev machine (the Toradex Aquila AM69
# SoM on its Development Board; test_aquila_am69_clover.py is the Clover's,
# on this file's class)
# with Toradex's own, unmodified BSP 7.8.0+build.17 ("Reference Minimal
# Image", scarthgap 7.x.y release 17, from artifacts.toradex.com, free
# and anonymous): tiboot3-am69-gp-aquila.bin (Toradex's U-Boot SPL
# 2024.04 for the MCU R5F with TI's firmware and Toradex's board
# configuration), tispl.bin (TF-A, OP-TEE, the A72 SPL), u-boot.img
# (Toradex's U-Boot 2024.04) and the image's own disk
# (Aquila-AM69_Reference-Minimal-Image.wic.xz: a FAT boot partition with
# Toradex's boot.scr, Linux 6.6 Image.gz, its dtbs and overlays, and an
# ext4 root).  Nothing of it is run on the host: the files are read as
# bytes, the .wic.xz decompressed with Python's lzma.
#
# The machine runs with tiboot3=<tiboot3-am69-gp-aquila.bin> and the
# default 8 GiB (hw-cfg=auto: the RAM straps 0x02 on wkup_gpio0 82-86,
# which Toradex's R5 SPL prints as "HW CFG: 0x02" and the A72 SPL turns
# into 8 GiB).  The eMMC is laid out as Toradex's documentation and
# U-Boot environment give it (doc/board/toradex/aquila-am69.rst,
# update_tiboot3/update_tispl/update_uboot): boot0 with tiboot3.bin at
# sector 0, tispl.bin at 0x400 and u-boot.img at 0x1400; the user area
# the .wic image (padded to 1 GiB with holes).  Nothing is typed into
# Toradex's U-Boot on the Dev: its bootcmd ("bootflow scan -b") finds
# boot.scr on mmc0 and boots the kernel with
# k3-am69-aquila-dev.dtb; on Clover the test stops autoboot and sets
# fdt_board and fdtfile (the carrier config block that names it is blank).
#
# Checked on the console, in order: the R5 SPL's banner, "HW CFG",
# four DDR controllers, MMC1, TF-A and OP-TEE, the A72 SPL, U-Boot with
# Toradex's model line, the kernel's banner (6.6), the login prompt; then
# as root: the dtb's model and compatible, eight CPUs, the RAM of the
# straps, the SoM's and carrier's I2C parts bound (pmic 0x48, eeproms
# 0x50 and 0x57), eth0 (MCU CPSW2G) and eth1 (CPSW9G port 8, SGMII over
# SERDES2, its PHY at MDIO 4) present, eth1's link up.  No kernel Oops or
# panic.  Every QEMU runs with -d unimp,guest_errors -D <output
# dir>/qemu-<case>.log (logged, test_j784s4_evm.py's check_qemu_log()).
#
# SPDX-License-Identifier: GPL-2.0-or-later

import lzma
import re
import struct

from qemu_test import LinuxKernelTest, Asset, skipBigDataTest
from qemu_test import exec_command, exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm


MiB = 1024 * 1024
SECTOR = 512
BASE = ('https://artifacts.toradex.com/artifactory/tdxref-oe-prod-frankfurt/'
        'scarthgap-7.x.y/release/17/aquila-am69/tdx-xwayland/'
        'tdx-reference-minimal-image/oedeploy/')

# Unimplemented accesses Toradex's chain makes today, besides
# test_j784s4_evm.UNIMP_ALLOWED: none yet beyond U-Boot's (the SDHCI PHY
# window's 0x100 that TI's U-Boot also writes).
AQUILA_UNIMP_ALLOWED = [
    re.compile(r'^ti_k3_sdhci_phy_write: /machine/soc/main_sdhci[01]_phy: '
               r'offset 0x100 <- '),
]


class AquilaAm69(LinuxKernelTest):

    ASSET_TIBOOT3 = Asset(BASE + 'tiboot3-am69-gp-aquila.bin',
        '67840a9e80fc3dad05b178596d2663425cafddcd262d0d619548fdd0a55b13a5')
    ASSET_TISPL = Asset(BASE + 'tispl.bin',
        '9e639aa1003165d3827564ee5e4a9f841983af74c08dcd9de53284b2a89b4c78')
    ASSET_UBOOT = Asset(BASE + 'u-boot.img',
        '4019cfbe9ce37f36ba9894b0ac4905b0d8c16a4158c86cfdd6deeea7f0a69a6d')
    ASSET_WIC = Asset(BASE + 'Aquila-AM69_Reference-Minimal-Image.wic.xz',
        '1b068883dd17d713a1de25595ddf351fd55010eb80cd17c56a45a5e867af90ae')

    EMMC_BOOT_PART = 4 * MiB        # the machine's emmc boot-partition-size
    EMMC_USER_SIZE = 1024 * MiB     # the .wic (665 MiB) padded
    TISPL_SECTOR = 0x400
    UBOOT_SECTOR = 0x1400
    PANIC = 'Kernel panic - not syncing'
    UBOOT_HANG = 'Please RESET the board'
    UBOOT_PROMPT = 'Aquila AM69 # '
    LOGIN = 'login:'
    PROMPT = 'root@aquila-am69'
    BAD_CONSOLE = re.compile(r'Internal error: Oops|Kernel panic|'
                             r'Unable to handle kernel|timed out waiting '
                             r'for|ti-sci .*: Mbox send fails')
    MACS = ['02:11:22:33:44:%02x' % (0x60 + i) for i in range(10)]
    # Toradex's module config block (U-Boot board/toradex/common/
    # tdx-cfg-block.c: tags of one little-endian word, len in 32-bit
    # words 13:0, flags 15:14 = 1 valid, id 31:16; TAG_VALID 0xcf01 first,
    # TAG_HW 0x0008 = ver_major, ver_minor, ver_assembly, prodid as u16,
    # TAG_MAC 0x0000 = the six MAC bytes), in the eMMC's boot0 at its last
    # 512 bytes (TDX_CFG_BLOCK_DEV 0, PART 1, OFFSET -512), as every SoM
    # leaves Toradex's factory: an "Aquila AM69 Octa 8GB IT" (product
    # 0215) V1.1A, serial 01193046 (the MAC's last three bytes; OUI
    # 00:14:2d Toradex's).  The second MAC is the first with byte 3 + 0x10
    # (tdx-common.c).  Without it U-Boot prints "MISSING TORADEX CONFIG
    # BLOCK" and picks the V1.0 SoM's dtb, whose Ethernet differs.
    CFG_PRODID = 215
    CFG_MAC = bytes.fromhex('00142d123456')
    ETH0_MAC = '00:14:2d:12:34:56'
    ETH1_MAC = '00:14:2d:22:34:56'
    SERIAL = '01193046'

    def config_block(self):
        blk = struct.pack('<I', 0xcf01 << 16 | 1 << 14)
        blk += struct.pack('<I4H', 0x0008 << 16 | 1 << 14 | 2,
                           1, 1, 0, self.CFG_PRODID)
        blk += struct.pack('<I', 0x0000 << 16 | 1 << 14 | 2)
        blk += self.CFG_MAC + b'\0\0'
        return blk.ljust(SECTOR, b'\xff')

    def wait(self, pattern, failure=None):
        wait_for_console_pattern(self, pattern, failure or self.PANIC)

    def make_emmc(self):
        img = self.scratch_file('emmc.img')
        with open(img, 'wb') as f:
            f.truncate(2 * self.EMMC_BOOT_PART + self.EMMC_USER_SIZE)
            for asset, sector, limit in (
                    (self.ASSET_TIBOOT3, 0, self.TISPL_SECTOR),
                    (self.ASSET_TISPL, self.TISPL_SECTOR, self.UBOOT_SECTOR),
                    (self.ASSET_UBOOT, self.UBOOT_SECTOR,
                     self.EMMC_BOOT_PART // SECTOR)):
                with open(asset.fetch(), 'rb') as a:
                    data = a.read()
                if sector * SECTOR + len(data) > limit * SECTOR:
                    self.fail(f'{asset.url} overflows its boot0 slot')
                f.seek(sector * SECTOR)
                f.write(data)
            f.seek(self.EMMC_BOOT_PART - SECTOR)
            f.write(self.config_block())
            pos = 0
            with lzma.open(self.ASSET_WIC.fetch()) as w:
                while True:
                    chunk = w.read(MiB)
                    if not chunk:
                        break
                    if pos + len(chunk) > self.EMMC_USER_SIZE:
                        self.fail('the .wic image is larger than the eMMC')
                    if chunk.count(0) != len(chunk):
                        f.seek(2 * self.EMMC_BOOT_PART + pos)
                        f.write(chunk)
                    pos += len(chunk)
        return img

    def launch(self, machine, name):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine(machine)
        image = self.make_emmc()
        nics = []
        for i, mac in enumerate(self.MACS):
            # -nic order: MCU_CPSW0, main CPSW1, CPSW9G ports 1-8
            nics += ['-nic', f'user,id=n{i},model=ti-k3-cpsw,restrict=on,'
                     f'mac={mac}']
        self.vm.set_console()
        self.vm.add_args('-machine', f'tiboot3={self.ASSET_TIBOOT3.fetch()}',
                         '-drive', f'if=sd,index=0,format=raw,file={image}',
                         *nics, *evm.qemu_log_args(self, name))
        self.vm.launch()

    def to_uboot(self):
        self.wait('U-Boot SPL 2024.04', self.UBOOT_HANG)
        self.wait('HW CFG: 0x02', self.UBOOT_HANG)
        self.wait('Initialized 4 DRAM controllers', self.UBOOT_HANG)
        self.wait('Trying to boot from MMC1', self.UBOOT_HANG)
        self.wait('Starting ATF on ARM64 core', self.UBOOT_HANG)
        self.wait('BL31: ', self.UBOOT_HANG)
        self.wait('OP-TEE version: ', self.UBOOT_HANG)
        self.wait('U-Boot SPL 2024.04', self.UBOOT_HANG)
        self.wait('Trying to boot from MMC1', self.UBOOT_HANG)
        self.wait('U-Boot 2024.04', self.UBOOT_HANG)
        self.wait('Model: Toradex 0215 Aquila AM69 Octa 8GB IT V1.1A',
                  self.UBOOT_HANG)
        self.wait(f'Serial#: {self.SERIAL}', self.UBOOT_HANG)

    def to_login(self, board):
        # the V1.0 SoM's dtb: U-Boot read 0.85 V from the PMIC's BUCK5
        self.wait(f'Loading DeviceTree: k3-am69-aquila-{board}.dtb',
                  'Loading DeviceTree: k3-am69-aquila-v1.0')
        self.wait('Starting kernel')
        self.wait('Linux version 6.6.')
        self.wait(self.LOGIN)
        exec_command_and_wait_for_pattern(self, 'root', self.PROMPT,
                                          self.PANIC)

    def query(self, expr):
        '''A shell command line's output (one line, newlines made blanks),
        between markers the echo of the command line cannot match
        (test_j784s4_evm_net.py's query, with Toradex's prompt).'''
        self.nquery = getattr(self, 'nquery', 0) + 1
        n = self.nquery
        out = exec_command_and_wait_for_pattern(
            self, f'echo "Q$(({n}+0))=[$({expr} 2>&1 | tr "\\n" " ")]'
            f'Q$(({n}+0))/"', f']Q{n}/', self.PANIC)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC)
        m = re.search(rf'Q{n}=\[(.*)\]Q{n}/', out.decode(errors='replace'),
                      re.DOTALL)
        if not m:
            self.fail(f'no answer to {expr}')
        return m.group(1).strip()

    def check_linux(self, board):
        self.assertIn(f'toradex,aquila-am69-{board}',
                      self.query('tr "\\0" " " < /proc/device-tree/compatible'))
        self.assertEqual(self.query('grep -c ^processor /proc/cpuinfo'), '8')
        # 8 GiB less the kernel's reserves: between 7 and 8 GiB
        kb = int(self.query("awk '/MemTotal/ {print $2}' /proc/meminfo"))
        self.assertTrue(7 * 1024 * 1024 < kb <= 8 * 1024 * 1024, kb)
        i2c = self.query('cd /sys/bus/i2c/devices && echo *-00*')
        self.log.info('I2C devices: %s', i2c)
        for dev in ('0-0048', '0-0050', '0-0021', '1-0057'):
            self.assertIn(dev, i2c.split())
        nets = self.query('ls /sys/class/net | tr "\\n" " "').split()
        self.assertIn('eth0', nets)
        self.assertIn('eth1', nets)
        # the config block's MACs, through U-Boot's ethaddr and eth1addr
        self.assertEqual(self.query('cat /sys/class/net/eth0/address'),
                         self.ETH0_MAC)
        self.assertEqual(self.query('cat /sys/class/net/eth1/address'),
                         self.ETH1_MAC)
        self.assertEqual(self.query('hostname'),
                         f'aquila-am69-{self.SERIAL}')
        # systemd-networkd has brought eth1 up already ("eth1: Link is Up -
        # 1Gbps/Full" on the console before the login prompt)
        self.assertEqual(self.query('ip link set eth1 up; echo rc=$?'),
                         'rc=0')
        self.assertEqual(self.query('cat /sys/class/net/eth1/operstate'),
                         'up')

    def finish(self):
        exec_command_and_wait_for_pattern(self, 'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=60)
        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            text = f.read()
        bad = self.BAD_CONSOLE.search(text)
        self.assertIsNone(bad, bad and bad.group(0))
        evm.check_qemu_log(self, AQUILA_UNIMP_ALLOWED)

    @skipBigDataTest()
    def test_aquila_dev(self):
        self.launch('aquila-am69-dev', 'aquila-dev')
        self.to_uboot()
        self.to_login('dev')
        self.check_linux('dev')
        self.finish()


if __name__ == '__main__':
    LinuxKernelTest.main()
