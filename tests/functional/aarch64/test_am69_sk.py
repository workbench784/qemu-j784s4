#!/usr/bin/env python3
#
# Functional test of the am69-sk machine (TI SK-AM69, the J784S4 die)
# with TI's own, unmodified Linux from the SDK 11.02.02.05 rootfs
# (6.12.57-ti) and that rootfs's own SK device tree,
# boot/dtb/ti/k3-am69-sk.dtb: the kernel boots to the BusyBox shell of
# test_j784s4_evm_net.py's initramfs on main_uart8 (ttyS2, the dtb's
# stdout); the board's I2C parts bind (exp1 TCA6416 on main_i2c0, exp2
# TCA6408 and the PCA9543 mux on main_i2c1, all at the dtb's addresses);
# the SD slot's power regulator, a GPIO of exp1, comes up and the SD
# card's ext4 file system (made on the PC with mke2fs -d) mounts and
# reads back; the eMMC is found; MCU CPSW2G port 1, the board's only
# Ethernet, gets its DP83867 at MDIO 0, a DHCP lease from QEMU's user
# networking (slirp, no network change on the PC) and pings the gateway
# 3/3; no Oops, panic or TISCI timeout.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import subprocess

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
import test_j784s4_evm_net as net


class Am69SkMachine(LinuxKernelTest):

    ASSET_ROOTFS = net.J784s4EvmNet.ASSET_ROOTFS
    KERNEL = net.J784s4EvmNet.KERNEL
    DTB = 'boot/dtb/ti/k3-am69-sk.dtb'
    BUSYBOX = net.J784s4EvmNet.BUSYBOX
    BUSYBOX_SUID = net.J784s4EvmNet.BUSYBOX_SUID
    # make_initramfs (borrowed below) packs these too since w3-machines
    EXTRA_PROGS = net.J784s4EvmNet.EXTRA_PROGS
    LIBS = net.J784s4EvmNet.LIBS
    MAX_MEMBER_SIZE = net.J784s4EvmNet.MAX_MEMBER_SIZE
    PANIC = net.J784s4EvmNet.PANIC
    PROMPT = net.J784s4EvmNet.PROMPT
    BAD_CONSOLE = net.J784s4EvmNet.BAD_CONSOLE
    MAC = '02:11:22:33:44:69'
    SD_SIZE = 64 * 1024 * 1024
    EMMC_SIZE = 64 * 1024 * 1024          # user area
    EMMC_BOOT = 2 * 4 * 1024 * 1024       # the machine's two boot partitions

    read_members = net.J784s4EvmNet.read_members
    check_console_clean = net.J784s4EvmNet.check_console_clean
    make_initramfs = net.J784s4EvmNet.make_initramfs
    run_cmd = net.J784s4EvmNet.run_cmd
    query = net.J784s4EvmNet.query

    @skipBigDataTest()
    def test_am69_sk_linux(self):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine('am69-sk')
        mke2fs = shutil.which('mke2fs') or shutil.which('mkfs.ext4')
        if not mke2fs:
            self.skipTest('no mke2fs on the PC for the SD card image')
        self.nquery = 0

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX,
                                   self.BUSYBOX_SUID] +
                                  list(self.LIBS.values()))
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-am69-sk.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        sd = self.scratch_file('sd.img')
        emmc = self.scratch_file('emmc.img')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files))
        tree = self.scratch_file('sdroot')
        os.makedirs(tree, exist_ok=True)
        marker = 'am69-sk sd card ext4\n'
        with open(os.path.join(tree, 'marker.txt'), 'w',
                  encoding='ascii') as f:
            f.write(marker)
        with open(sd, 'wb') as f:
            f.truncate(self.SD_SIZE)
        subprocess.run([mke2fs, '-q', '-F', '-t', 'ext4', '-d', tree, sd],
                       check=True)
        with open(emmc, 'wb') as f:
            f.truncate(self.EMMC_SIZE + self.EMMC_BOOT)

        self.vm.set_console()
        self.vm.add_args('-kernel', kernel,
                         '-dtb', dtb,
                         '-initrd', initrd,
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init',
                         '-drive', f'if=sd,index=0,format=raw,file={emmc}',
                         '-drive', f'if=sd,index=1,format=raw,file={sd}',
                         '-nic', 'user,id=n0,model=ti-k3-cpsw,'
                         f'mac={self.MAC}',
                         *evm.qemu_log_args(self, 'am69-sk'))
        self.vm.launch()

        # 1. MCU CPSW2G and its PHY; the shell
        self.wait_for_console_pattern(
            'davinci_mdio 46000f00.mdio: phy[0]: device 46000f00.mdio:00, '
            'driver TI DP83867')
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.assertIn('ti,am69-sk', self.query(
            'tr "\\0" " " < /proc/device-tree/compatible'))
        self.assertEqual(self.query('grep -c ^processor /proc/cpuinfo'), '8')

        # 2. The I2C parts at the dtb's addresses, bound to their drivers
        got = self.query('for d in /sys/bus/i2c/devices/*-00[257][01]; do '
                         'echo ${d##*/}=$(cat $d/name)=$(basename '
                         '"$(readlink $d/driver)"); done')
        self.log.info('I2C devices: %s', got)
        devs = dict(kv.split('=', 1) for kv in got.split())
        names = {k.split('-')[1]: v for k, v in devs.items()}
        self.assertRegex(names.get('0021', ''), r'tca64(16|08)=pca953x')
        self.assertEqual(sorted(v for k, v in devs.items()
                                if k.endswith('-0021')),
                         ['tca6408=pca953x', 'tca6416=pca953x'])
        self.assertRegex(names.get('0070', ''), r'^pca9543=pca954x$')
        self.assertRegex(names.get('0051', ''), r'^24c512=')
        self.assertNotIn('0050', names)

        # 3. eMMC and SD (its vmmc is exp1 line 2); the SD's ext4 mounts
        got = self.query('cat /sys/block/mmcblk0/size '
                         '/sys/block/mmcblk1/size')
        self.assertEqual(got.split(), [str(self.EMMC_SIZE // 512),
                                       str(self.SD_SIZE // 512)])
        self.run_cmd('mkdir -p /mnt && mount -t ext4 /dev/mmcblk1 /mnt; '
                     'echo "MOUNT-RC=$?."', 'MOUNT-RC=0.')
        self.assertEqual(self.query('cat /mnt/marker.txt'), marker.strip())
        self.run_cmd('umount /mnt; echo "UMOUNT-RC=$?."', 'UMOUNT-RC=0.')

        # 4. The one Ethernet: link, DHCP, ping
        self.assertEqual(self.query('cat /sys/class/net/eth0/address'),
                         self.MAC)
        self.assertEqual(self.query('ls /sys/class/net | grep -c ^eth'), '1')
        exec_command_and_wait_for_pattern(self, 'ip link set eth0 up',
                                          'eth0: Link is Up', self.PANIC)
        self.run_cmd('udhcpc -i eth0 -s /etc/udhcpc.script -n -q -t 5',
                     'udhcpc-script: eth0 10.0.2.15/')
        got = self.query('busybox.suid ping -c 3 10.0.2.2')
        self.assertIn('3 packets transmitted, 3 packets received', got,
                      'ping 10.0.2.2')
        self.check_console_clean()
        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            text = f.read()
        self.assertNotIn('4fb0000.mmc: Power on failed', text)
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
