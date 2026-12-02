#!/usr/bin/env python3
#
# Functional test of the Rico example board: QEMU's j742s2-evm with
# docs/config/j7/rico.cfg (-readconfig), a made-up camera board given as
# configuration only, booting TI's own, unmodified J742S2 SDK Linux
# (11.02.02.05 rootfs, 6.12.57-ti) with TI's k3-j742s2-evm.dtb and the
# board's overlay docs/config/j7/rico.dts, built here by dtc (the test is
# skipped without dtc). Kernel, dtb, BusyBox, devmem2 and TI's modules
# come from the rootfs tarball, read as in test_j742s2_evm.py; nothing
# from it runs on the host.
#
# Checks, in the guest:
#  1. the part: JTAG_USER_ID reads the TDA4APE6's 0x2BEB0007;
#  2. main_i2c5: the PCA9543 bound to pca954x with its two channel
#     buses; the OV5640 on channel 0 bound to ov5640 (its chip ID read
#     through the switch); the TCA6424 as a 24-line gpiochip with the
#     overlay's line names;
#  3. the fan: gpio-fan's hwmon device "gpio_fan" and its cooling
#     device; full speed and off by pwm1, seen as the fan model's supply
#     (QOM "powered") through the TCA6424's P10;
#  4. main_spi0: spidev on chip select 0, four bytes read back as the
#     SPI target's pattern "RICO";
#  5. OSPI0: the MT35XU01G found by spi-nor (JEDEC ID 2c5b1b) and the
#     overlay's partition rico.data in /proc/mtd.
# The CSI-2 receiver's modules are loaded too and what they make is
# logged, not checked (the model streams no image). The RX6110 RTC and
# the TPS62873 buck converter have no driver in TI's kernel; the qtest
# tests/qtest/j742s2-rico-test.c reaches them. It fails on a kernel
# Oops, panic or TISCI timeout on the console, or a watched
# unimplemented access in QEMU's log (test_j784s4_evm.py).
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import re
import shutil
import subprocess

from qemu_test import LinuxKernelTest, skipBigDataTest

import test_j784s4_evm as evm
import test_j784s4_evm_net as net
import test_j742s2_evm as j742s2

SRC = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..',
                                   '..'))
CFG = os.path.join(SRC, 'docs', 'config', 'j7', 'rico.cfg')
DTS = os.path.join(SRC, 'docs', 'config', 'j7', 'rico.dts')

KVER = evm.J784s4EvmMachine.KVER
MODDIR = 'usr/lib/modules/' + KVER + '/kernel/drivers/'
# insmod order: dependencies first (the SDK's modules.dep)
MODULES = [MODDIR + m for m in (
    'media/mc/mc.ko', 'media/v4l2-core/videodev.ko',
    'media/v4l2-core/v4l2-async.ko', 'media/v4l2-core/v4l2-fwnode.ko',
    'media/i2c/ov5640.ko', 'hwmon/gpio-fan.ko',
    'spi/spi-omap2-mcspi.ko', 'spi/spidev.ko')]
# The CSI-2 receiver path (j721e-csi2rx, cdns-csi2rx, the DPHY): loaded,
# its result logged only
CSI_MODULES = [MODDIR + m for m in (
    'media/common/videobuf2/videobuf2-common.ko',
    'media/common/videobuf2/videobuf2-memops.ko',
    'media/common/videobuf2/videobuf2-dma-contig.ko',
    'media/common/videobuf2/videobuf2-v4l2.ko',
    'media/platform/cadence/cdns-csi2rx.ko',
    'media/platform/ti/j721e-csi2rx/j721e-csi2rx.ko',
    'phy/cadence/cdns-dphy.ko', 'phy/cadence/cdns-dphy-rx.ko')]

I2C = '/sys/bus/i2c/devices/'


class J742s2Rico(LinuxKernelTest):

    ASSET_ROOTFS = j742s2.ASSET_J742S2_ROOTFS
    KERNEL = net.J784s4EvmNet.KERNEL
    DTB = j742s2.J742S2_DTB
    BUSYBOX = net.J784s4EvmNet.BUSYBOX
    BUSYBOX_SUID = net.J784s4EvmNet.BUSYBOX_SUID
    PROGS = ['usr/bin/devmem2']
    LIBS = net.J784s4EvmNet.LIBS
    MAX_MEMBER_SIZE = net.J784s4EvmNet.MAX_MEMBER_SIZE
    PANIC = net.J784s4EvmNet.PANIC
    PROMPT = net.J784s4EvmNet.PROMPT
    BAD_CONSOLE = net.J784s4EvmNet.BAD_CONSOLE

    read_members = net.J784s4EvmNet.read_members
    check_console_clean = net.J784s4EvmNet.check_console_clean
    run_cmd = net.J784s4EvmNet.run_cmd
    query = net.J784s4EvmNet.query

    def make_initramfs(self, files):
        progs = [self.BUSYBOX, self.BUSYBOX_SUID] + self.PROGS
        for path in progs:
            interp, needs = evm.elf_needs(files[path])
            if interp not in ('/usr/lib/ld-linux-aarch64.so.1',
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
        for path in progs + MODULES + CSI_MODULES:
            cpio.file(path, files[path])
        cpio.symlink('usr/bin/busybox', 'busybox.nosuid')
        for soname, path in self.LIBS.items():
            cpio.file(path, files[path])
            if os.path.basename(path) != soname:
                cpio.symlink(os.path.join(os.path.dirname(path), soname),
                             os.path.basename(path))
        cpio.file('init', evm.INIT.encode())
        return cpio.finish()

    def insmod(self, modules):
        '''insmod each, in order; the number that failed.'''
        got = self.query('f=0; for m in ' +
                         ' '.join('/' + m for m in modules) +
                         '; do insmod $m || f=$((f+1)); done; sleep 3; '
                         'echo "FAILED=$f"')
        m = re.search(r'FAILED=(\d+)', got)
        self.assertTrue(m, 'insmod: ' + got)
        return int(m.group(1)), got

    def check_part(self):
        out = self.query('devmem2 0x43000018 w')
        m = re.search(r'(?:Read|Value) at address .*: (0x[0-9a-fA-F]+)', out)
        self.assertTrue(m, f'devmem2 gave: {out}')
        self.assertEqual(m.group(1).upper(), '0X2BEB0007')

    def check_i2c(self):
        '''The switch, the sensor behind it, the expander.'''
        mux = self.query(f'for d in {I2C}*-0070; do '
                         'echo ${d##*/}=$(cat $d/name)='
                         '$(basename "$(readlink $d/driver)"); done')
        self.log.info('PCA9543: %s', mux)
        self.assertRegex(mux, r'^\d+-0070=pca9543=pca954x$')
        bus = mux.split('-', 1)[0]
        chans = self.query(f'for d in {I2C}i2c-*; do '
                           f'case "$(cat $d/name)" in "i2c-{bus}-mux "*) '
                           'echo "${d##*/}:$(cat $d/name)";; esac; done')
        self.log.info('mux channels: %s', chans)
        m = re.search(r'i2c-(\d+):i2c-\d+-mux \(chan_id 0\)', chans)
        self.assertTrue(m, f'no channel 0 bus: {chans}')
        self.assertIn('(chan_id 1)', chans)
        cam = f'{I2C}{m.group(1)}-003c'
        self.assertEqual(self.query(f' (cat {cam}/name; '
                                    f'basename "$(readlink {cam}/driver)")'),
                         'ov5640 ov5640')

        exp = f'{I2C}{bus}-0022'
        self.assertEqual(self.query(f' (cat {exp}/name; '
                                    f'basename "$(readlink {exp}/driver)")'),
                         'tca6424 pca953x')
        # TI's kernel has no GPIO sysfs: the chip and its lines from debugfs
        self.run_cmd('mount -t debugfs none /sys/kernel/debug; '
                     'echo "DBG$((0+1))"', 'DBG1')
        lines = self.query('sed -n "/{0}-0022/,/^$/p" '
                           '/sys/kernel/debug/gpio'.format(bus))
        self.log.info('TCA6424 lines: %s', lines)
        m = re.search(r'GPIOs (\d+)-(\d+), parent: i2c/' + bus + '-0022',
                      lines)
        self.assertTrue(m, 'no gpiochip of the TCA6424')
        self.assertEqual(int(m.group(2)) - int(m.group(1)) + 1, 24)
        for name in ('CAM_PWDN', 'CAM_RESETB', 'FAN_EN', 'CAM_SUPPLY_EN',
                     'CAM_SUPPLY_PG'):
            self.assertIn(name, lines)

    def fan_powered(self):
        return self.vm.cmd('qom-get', path='/machine/peripheral/fan',
                           property='powered')

    def check_fan(self):
        '''gpio-fan on the TCA6424's P10, which powers the fan model.'''
        hw = self.query('for h in /sys/class/hwmon/hwmon*; do '
                        '[ "$(cat $h/name)" = gpio_fan ] && echo $h; done')
        self.assertRegex(hw, r'^/sys/class/hwmon/hwmon\d+$')
        self.assertIn('gpio-fan', self.query(
            'cat /sys/class/thermal/cooling_device*/type'))
        self.log.info('fan at probe: %s rpm, powered %s',
                      self.query(f'cat {hw}/fan1_input'), self.fan_powered())
        self.run_cmd(f'echo 1 > {hw}/pwm1_enable; echo 255 > {hw}/pwm1; '
                     'echo "FANON$((0+1))"', 'FANON1')
        self.assertEqual(self.query(f'cat {hw}/fan1_input'), '3600')
        self.assertTrue(self.fan_powered())
        self.run_cmd(f'echo 0 > {hw}/pwm1; echo "FANOFF$((0+1))"', 'FANOFF1')
        self.assertEqual(self.query(f'cat {hw}/fan1_input'), '0')
        self.assertFalse(self.fan_powered())

    def check_spi(self):
        '''spidev on main_spi0 CS 0; the target answers its pattern.'''
        dev = self.query('for d in /sys/bus/spi/devices/*; do '
                         '[ "$(cat $d/modalias)" = spi:dh2228fv ] && '
                         'echo ${d##*/}; done')
        self.log.info('spidev device: %s', dev)
        self.assertRegex(dev, r'^spi\d+\.0$')
        node = '/dev/spidev' + dev[3:]
        before = self.vm.cmd('qom-get', path='/machine/peripheral/spi-target',
                             property='transactions')
        # TI's BusyBox od has no -A/-N/-t: four bytes by dd, octal by od -b
        got = self.query(f'dd if={node} bs=4 count=1 2>/dev/null | od -b'
                         " | head -1 | cut -d' ' -f2-")
        self.assertEqual(got, '122 111 103 117')      # "RICO"
        after = self.vm.cmd('qom-get', path='/machine/peripheral/spi-target',
                            property='transactions')
        self.assertGreater(after, before)

    def check_ospi0(self):
        '''OSPI0's MT35XU01G as spi-nor found it; the overlay's partition.'''
        got = self.query('for d in /sys/bus/spi/devices/*; do '
                         'case $(readlink -f $d) in *47040000*) '
                         'cat $d/spi-nor/jedec_id; '
                         'head -c 4 $d/spi-nor/sfdp; echo;; esac; done')
        self.log.info('OSPI0: %s', got)
        self.assertEqual(got.split()[1:], ['SFDP'])
        self.assertTrue(got.startswith('2c5b1b'), got)
        mtd = self.query('cat /proc/mtd')
        self.log.info('/proc/mtd: %s', mtd)
        self.assertRegex(mtd, r'04000000 [0-9a-f]+ "rico\.data"')

    @skipBigDataTest()
    def test_j742s2_rico(self):
        self.require_accelerator('tcg')
        self.set_machine('j742s2-evm')
        dtc = shutil.which('dtc')
        if not dtc:
            self.skipTest('no dtc on the PC for the board overlay')
        self.nquery = 0

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX,
                                   self.BUSYBOX_SUID] + self.PROGS +
                                  list(self.LIBS.values()) + MODULES +
                                  CSI_MODULES)
        paths = {}
        for name, member, data in (
                ('kernel', 'Image', files[self.KERNEL]),
                ('dtb', 'k3-j742s2-evm.dtb', files[self.DTB]),
                ('initrd', 'initramfs.cpio', self.make_initramfs(files))):
            paths[name] = self.scratch_file(member)
            with open(paths[name], 'wb') as f:
                f.write(data)
        dtbo = self.scratch_file('rico.dtbo')
        subprocess.run([dtc, '-@', '-q', '-I', 'dts', '-O', 'dtb', '-o',
                        dtbo, DTS], check=True)

        self.vm.set_console()
        self.vm.add_args('-readconfig', CFG,
                         '-machine', f'dtbo={dtbo}',
                         '-kernel', paths['kernel'],
                         '-dtb', paths['dtb'],
                         '-initrd', paths['initrd'],
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init iomem=relaxed',
                         *evm.qemu_log_args(self, 'rico'))
        self.vm.launch()

        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.run_cmd('dmesg -n 1; echo "LVL$((0+1))"', 'LVL1')
        failed, got = self.insmod(MODULES)
        self.assertEqual(failed, 0, 'insmod: ' + got)

        self.check_part()
        self.check_i2c()
        self.check_fan()
        self.check_spi()
        self.check_ospi0()

        failed, got = self.insmod(CSI_MODULES)
        self.log.info('CSI-2 modules: %d failed; video nodes: %s', failed,
                      self.query(' (ls /dev/video* /dev/v4l-subdev* '
                                 '/dev/media* 2>/dev/null)'))
        self.log.info('kernel: %s', self.query(
            'dmesg | grep -i -E "pca95|ov5640|gpio-fan|gpio_fan|spi-nor|'
            'spidev|mcspi|csi|dphy|rico" | head -40'))
        self.check_console_clean()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
