#!/usr/bin/env python3
#
# Functional test of the Kowalski example board: QEMU's j784s4-evm with
# docs/config/j7/kowalski.cfg (-readconfig), a made-up networked board
# given as configuration only, booting TI's own, unmodified Linux from
# the SDK 11.02.02.05 rootfs (6.12.57-ti) with TI's EVM dtb, TI's
# quad-port overlay k3-j784s4-evm-quad-port-eth-exp1.dtbo and the
# board's overlay docs/config/j7/kowalski.dts, built here by dtc (the
# test is skipped without dtc). Kernel, dtb, overlay, BusyBox, iproute2's
# ip, can-utils and TI's modules come from the rootfs tarball, read as in
# test_j784s4_evm.py; nothing from it runs on the host.
#
# Checks, in the guest:
#  1. Ethernet: each PHY with its driver and link: the DP83867s of
#     MCU_CPSW0 and main CPSW1, the 1000BASE-T1 and 2.5G PHYs of CPSW9G
#     ports 1 and 2 (Linux's Generic PHY, 1000 Mb/s), the VSC8514 of
#     ports 5-8; a DHCP lease and ping 3/3 on ports 1 and 2;
#  2. wkup_i2c0: the TMP1075 bound to lm75 with a hwmon reading of the
#     board's 41.5 C, the 24C02 bound to at24 (256 bytes, blank, a write
#     read back), the board ID EEPROM's magic, the TPS6594 bound;
#  3. CAN: mcu_mcan0 and mcu_mcan1 up at 500 kbit/s, each behind its
#     TJA1043 (Normal while the link is up: Linux's tcan1043 driver drives
#     STB_N and EN), one frame each way, Standby again once a link is
#     down;
#  4. OSPI1: the flash Linux found, its JEDEC ID and SFDP.
# It fails on a kernel Oops, panic or TISCI timeout on the console, or a
# watched unimplemented access in QEMU's log (test_j784s4_evm.py).
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import shutil
import subprocess

from qemu_test import LinuxKernelTest, skipBigDataTest

import test_j784s4_evm as evm
import test_j784s4_evm_net as net

SRC = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..',
                                   '..'))
CFG = os.path.join(SRC, 'docs', 'config', 'j7', 'kowalski.cfg')
DTS = os.path.join(SRC, 'docs', 'config', 'j7', 'kowalski.dts')

KVER = evm.J784s4EvmMachine.KVER
MODDIR = 'usr/lib/modules/' + KVER + '/kernel/'
# insmod order: dependencies first (the SDK's modules.dep)
MODULES = [MODDIR + m for m in (
    'drivers/mux/mux-gpio.ko', 'drivers/phy/phy-can-transceiver.ko',
    'net/can/can.ko', 'net/can/can-raw.ko', 'drivers/net/can/dev/can-dev.ko',
    'drivers/net/can/m_can/m_can.ko',
    'drivers/net/can/m_can/m_can_platform.ko',
    'drivers/hwmon/lm75.ko', 'drivers/misc/eeprom/at24.ko')]

# The board's PHYs by MDIO device: driver, as Linux names it
PHYS = {
    '46000f00.mdio:00': 'TI DP83867',           # MCU_CPSW0
    'c200f00.mdio:00': 'TI DP83867',            # main CPSW1
    'c000f00.mdio:01': 'Generic PHY',           # CPSW9G port 1, BASE-T1
    'c000f00.mdio:02': 'Generic PHY',           # CPSW9G port 2, 2.5G
    'c000f00.mdio:10': 'VSC8514',               # CPSW9G ports 5-8
    'c000f00.mdio:11': 'VSC8514',
    'c000f00.mdio:12': 'VSC8514',
    'c000f00.mdio:13': 'VSC8514',
}


class J784s4Kowalski(LinuxKernelTest):

    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    KERNEL = evm.J784s4EvmMachine.KERNEL
    DTB = evm.J784s4EvmMachine.DTB
    DTBO = 'boot/dtb/ti/k3-j784s4-evm-quad-port-eth-exp1.dtbo'
    BUSYBOX = evm.J784s4EvmMachine.BUSYBOX
    BUSYBOX_SUID = 'usr/bin/busybox.suid'
    PROGS = ['usr/sbin/ip.iproute2', 'usr/bin/cansend.can-utils',
             'usr/bin/candump.can-utils']
    LIBS = dict(evm.J784s4EvmMachine.LIBS, **{
        'libmnl.so.0': 'usr/lib/libmnl.so.0.2.0',
        'libcap.so.2': 'usr/lib/libcap.so.2.69',
        'libelf.so.1': 'usr/lib/libelf-0.191.so',
        'libz.so.1': 'usr/lib/libz.so.1.3.1',
    })
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE
    PANIC = net.J784s4EvmNet.PANIC
    PROMPT = net.J784s4EvmNet.PROMPT
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE

    read_members = evm.J784s4EvmMachine.read_members
    check_console_clean = evm.J784s4EvmMachine.check_console_clean
    run_cmd = net.J784s4EvmNet.run_cmd
    query = net.J784s4EvmNet.query

    def make_initramfs(self, files):
        progs = [self.BUSYBOX, self.BUSYBOX_SUID] + self.PROGS
        for path in progs + [lib for lib in self.LIBS.values()
                             if 'ld-linux' not in lib]:
            interp, needs = evm.elf_needs(files[path])
            if path in progs and interp not in (
                    '/usr/lib/ld-linux-aarch64.so.1',
                    '/lib/ld-linux-aarch64.so.1'):
                self.fail(f'unexpected interpreter {interp} of {path}')
            for lib in needs:
                if lib not in self.LIBS:
                    self.fail(f'library {lib} of {path} is not packed')

        cpio = evm.NewcArchive()
        for d in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'etc'):
            cpio.dir(d)
        cpio.chardev('dev/console', 5, 1)
        cpio.chardev('dev/null', 1, 3, 0o666)
        cpio.symlink('bin', 'usr/bin')
        cpio.symlink('lib', 'usr/lib')
        for path in progs + MODULES:
            cpio.file(path, files[path])
        cpio.symlink('usr/bin/busybox', 'busybox.nosuid')
        for soname, path in self.LIBS.items():
            cpio.file(path, files[path])
            if os.path.basename(path) != soname:
                cpio.symlink(os.path.join(os.path.dirname(path), soname),
                             os.path.basename(path))
        cpio.file('etc/udhcpc.script', net.UDHCPC_SCRIPT.encode())
        cpio.file('init', evm.INIT.encode())
        return cpio.finish()

    def trcv_mode(self, n):
        return self.vm.cmd('qom-get',
                           path=f'/machine/mcan-mcu{n}-transceiver',
                           property='mode')

    def check_ethernet(self):
        '''Each PHY bound to its driver, every port's link up; traffic on
        CPSW9G ports 1 and 2.'''
        self.run_cmd('for i in $(ls /sys/class/net | grep ^eth); do '
                     'ip link set $i up; done; echo "UP$((0+1))"', 'UP1')
        n = len(PHYS)
        got = self.query(
            f'n=0; while [ "$(cat /sys/class/net/eth*/carrier 2>/dev/null '
            f'| grep -c 1)" -lt {n} ] && [ $n -lt {int(evm.scaled(90))} ]; '
            f'do sleep 1; n=$((n+1)); done; '
            f'cat /sys/class/net/eth*/carrier 2>/dev/null | grep -c 1')
        self.log.info('links up: %s of %d', got, n)
        got = self.query(
            'for i in /sys/class/net/eth*; do p=$(readlink $i/phydev); '
            'echo "${i##*/},${p##*/},$(basename "$(readlink '
            '$i/phydev/driver)"),$(cat $i/carrier),$(cat $i/speed);"; done')
        self.log.info('PHYs: %s', got)
        ports = {}
        for item in got.split(';'):
            f = [x.strip() for x in item.split(',')]
            if len(f) == 5 and f[1]:
                ports[f[1]] = {'eth': f[0], 'driver': f[2],
                               'carrier': f[3], 'speed': f[4]}
        self.assertEqual(sorted(ports), sorted(PHYS))
        for mdio, driver in PHYS.items():
            self.assertIn(driver, ports[mdio]['driver'], mdio)
            self.assertEqual(ports[mdio]['carrier'], '1', mdio)
        for mdio in ('c000f00.mdio:01', 'c000f00.mdio:02'):
            self.assertEqual(ports[mdio]['speed'], '1000', mdio)

        for mdio, subnet in (('c000f00.mdio:01', 11),
                             ('c000f00.mdio:02', 12)):
            eth = ports[mdio]['eth']
            self.run_cmd(f'udhcpc -i {eth} -s /etc/udhcpc.script -n -q -t 5',
                         f'udhcpc-script: {eth} 10.0.{subnet}.15/')
            got = self.query(f'busybox.suid ping -c 3 -I {eth} '
                             f'10.0.{subnet}.2')
            self.assertIn('3 packets transmitted, 3 packets received', got,
                          f'ping through {eth} ({mdio})')

    def check_i2c(self):
        '''wkup_i2c0 (Linux's i2c-0): the TMP1075, the 24C02, the board ID
        EEPROM and the PMIC.'''
        d = '/sys/bus/i2c/devices/0-00'
        got = self.query(f'for a in 48 4f 50 51; do echo $a=$(cat {d}$a/name)'
                         f'=$(basename "$(readlink {d}$a/driver)"); done')
        self.log.info('wkup_i2c0: %s', got)
        devs = dict(kv.split('=', 1) for kv in got.split())
        self.assertIn('tps6594', devs['48'])
        self.assertEqual(devs['4f'], 'tmp1075=lm75')
        self.assertEqual(devs['50'], '24c256=at24')
        self.assertEqual(devs['51'], '24c02=at24')
        self.assertEqual(self.query(f'cat {d}4f/hwmon/hwmon*/temp1_input'),
                         '41500')
        ee = f'{d}51/eeprom'
        self.assertEqual(self.query(f'wc -c < {ee}'), '256')
        # TI's BusyBox od has no -A/-N/-t: four bytes by dd, octal by od -b
        self.assertEqual(self.head4(ee), '000 000 000 000')
        self.run_cmd(f'printf kowalski | dd of={ee} bs=1 seek=16 '
                     f'conv=notrunc 2>/dev/null; echo "EEW$((0+1))"', 'EEW1')
        # query() adds 2>&1 after the line: dd's own 2>/dev/null in a subshell,
        # a space before it, else $(( reads as arithmetic
        self.assertEqual(self.query(f' (dd if={ee} bs=1 skip=16 count=8 '
                                    f'2>/dev/null)'), 'kowalski')
        self.assertEqual(self.head4(f'{d}50/eeprom'),
                         '252 125 063 356')    # aa 55 33 ee

    def head4(self, path):
        '''The first four bytes of a file, in octal as od -b gives them.'''
        return self.query(f'dd if={path} bs=1 count=4 2>/dev/null | od -b'
                          " | head -1 | cut -d' ' -f2-")

    def check_can(self):
        '''mcu_mcan0 (A) and mcu_mcan1 (B), each on its TJA1043.'''
        self.assertEqual(self.trcv_mode(0), 'standby')
        self.assertEqual(self.trcv_mode(1), 'standby')
        # query() wraps the line in $( ); a second $( ) would run the name
        ifc = ('for n in /sys/class/net/can*; do case $(readlink $n/device)'
               ' in *{0}*) echo ${{n##*/}};; esac; done')
        a = self.query(ifc.format('40528000'))
        b = self.query(ifc.format('40568000'))
        self.log.info('mcu_mcan0 %s, mcu_mcan1 %s', a, b)
        self.assertRegex(a, r'^can\d+$')
        self.assertRegex(b, r'^can\d+$')
        ip = '/usr/sbin/ip.iproute2'
        self.run_cmd(f'{ip} link set {a} type can bitrate 500000 && '
                     f'{ip} link set {b} type can bitrate 500000 && '
                     f'{ip} link set {a} up && {ip} link set {b} up; '
                     f'echo "CANUP=$?."', 'CANUP=0.')
        self.assertEqual(self.trcv_mode(0), 'normal')
        self.assertEqual(self.trcv_mode(1), 'normal')
        for src, dst, frame, want in (
                (a, b, '123#DEADBEEF', r'123\s+\[4\]\s+DE AD BE EF'),
                (b, a, '456#CAFE', r'456\s+\[2\]\s+CA FE')):
            got = self.query(f'candump.can-utils -n 1 {dst} > /tmp/dump & '
                             f'sleep 1; cansend.can-utils {src} {frame}; '
                             f'sleep 2; kill $! 2>/dev/null; cat /tmp/dump')
            self.log.info('%s -> %s: %s', src, dst, got)
            self.assertRegex(got, want, f'{frame} from {src} to {dst}')
        self.run_cmd(f'{ip} link set {a} down; echo "CANDOWN$((0+1))"',
                     'CANDOWN1')
        self.assertEqual(self.trcv_mode(0), 'standby')
        self.assertEqual(self.trcv_mode(1), 'normal')

    def check_ospi1(self):
        '''OSPI1's flash as Linux's spi-nor found it.'''
        got = self.query('for d in /sys/bus/spi/devices/*; do '
                         'case $(readlink -f $d) in *47050000*) '
                         'cat $d/spi-nor/partname $d/spi-nor/jedec_id; '
                         'head -c 4 $d/spi-nor/sfdp; echo;; esac; done')
        self.log.info('OSPI1: %s', got)
        self.assertEqual(got.split(), ['mt25qu512a', '20bb20104400', 'SFDP'])

    @skipBigDataTest()
    def test_j784s4_kowalski(self):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine('j784s4-evm')
        dtc = shutil.which('dtc')
        if not dtc:
            self.skipTest('no dtc on the PC for the board overlay')
        self.nquery = 0

        files = self.read_members([self.KERNEL, self.DTB, self.DTBO,
                                   self.BUSYBOX, self.BUSYBOX_SUID] +
                                  self.PROGS + list(self.LIBS.values()) +
                                  MODULES)
        paths = {}
        for name, member, data in (
                ('kernel', 'Image', files[self.KERNEL]),
                ('dtb', 'k3-j784s4-evm.dtb', files[self.DTB]),
                ('quad', 'quad-port-eth-exp1.dtbo', files[self.DTBO]),
                ('initrd', 'initramfs.cpio', self.make_initramfs(files))):
            paths[name] = self.scratch_file(member)
            with open(paths[name], 'wb') as f:
                f.write(data)
        dtbo = self.scratch_file('kowalski.dtbo')
        subprocess.run([dtc, '-@', '-q', '-I', 'dts', '-O', 'dtb', '-o',
                        dtbo, DTS], check=True)

        # MCU_CPSW0, main CPSW1, then CPSW9G ports 1-8 (3 and 4 unused)
        nics = ['-nic', 'user,model=ti-k3-cpsw,restrict=on,'
                'mac=02:11:22:33:44:01',
                '-nic', 'user,model=ti-k3-cpsw,restrict=on,net=10.0.3.0/24,'
                'mac=02:11:22:33:44:02']
        for port in range(1, 9):
            nics += ['-nic', 'user,model=ti-k3-cpsw,restrict=on,'
                     f'net=10.0.{10 + port}.0/24']

        self.vm.set_console()
        self.vm.add_args('-readconfig', CFG,
                         '-machine', f'dtbo={paths["quad"]}:{dtbo}',
                         '-kernel', paths['kernel'],
                         '-dtb', paths['dtb'],
                         '-initrd', paths['initrd'],
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init',
                         *nics, *evm.qemu_log_args(self, 'kowalski'))
        self.vm.launch()

        self.wait_for_console_pattern(
            'am65-cpsw-nuss c000000.ethernet: initializing am65 cpsw nuss')
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.run_cmd('dmesg -n 1; echo "LVL$((0+1))"', 'LVL1')
        got = self.query('f=0; for m in ' +
                         ' '.join('/' + m for m in MODULES) +
                         '; do insmod $m || f=$((f+1)); done; sleep 3; '
                         'echo "FAILED=$f"')
        self.assertIn('FAILED=0', got, 'insmod: ' + got)

        self.check_ethernet()
        self.check_i2c()
        self.check_can()
        self.check_ospi1()
        self.log.info('kernel: %s', self.query(
            'dmesg | grep -i -E "spi-nor|at24|lm75|tcan|m_can" | head -20'))
        self.check_console_clean()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
