#!/usr/bin/env python3
#
# Functional test of the Private example board: QEMU's am69-sk machine as
# the plain AM69 part (part=am6958) with docs/config/j7/private.cfg
# (-readconfig), a made-up board given as configuration only, booting
# TI's own, unmodified SDK Linux (11.02.02.05 rootfs, 6.12.57-ti) with
# TI's k3-am69-sk.dtb and the board's overlay docs/config/j7/private.dts,
# built here by dtc (the test is skipped without dtc). Kernel, dtb,
# BusyBox, devmem2 and TI's rtc-ds1307 module come from the rootfs
# tarball, read as in test_am69_sk.py; nothing from it runs on the host.
#
# Checks, in the guest:
#  1. the part: JTAG_USER_ID reads the AM6958's 0x2BE30005;
#  2. mcu_i2c0: the TCA6416 at 0x20 as a 16-line gpiochip, mcu_i2c1: the
#     TCA6408 at 0x20 as an 8-line gpiochip, both bound to pca953x with
#     the overlay's line names; the TCA6408's reset line, the TCA6416's
#     P00, driven high (out of reset) by pca953x;
#  3. the gpio-hog on the TCA6408's P0 (the buck's enable) output high;
#  4. the RX8130 RTC at mcu_i2c0 0x32 bound to rtc-ds1307: its time read
#     through sysfs, then set with hwclock and read back;
#  5. the status LED (leds-gpio on the TCA6416's P01): brightness 1 and 0,
#     seen as the line's output level.
# The RA8000CE RTC and the TPS62872 buck converter have no driver in TI's
# kernel; the qtest tests/qtest/am69-private-test.c reaches them. It
# fails on a kernel Oops, panic or TISCI timeout on the console, or a
# watched unimplemented access in QEMU's log (test_j784s4_evm.py).
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import re
import shutil
import subprocess
import time

from qemu_test import LinuxKernelTest, skipBigDataTest

import test_j784s4_evm as evm
import test_j784s4_evm_net as net

SRC = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..',
                                   '..'))
CFG = os.path.join(SRC, 'docs', 'config', 'j7', 'private.cfg')
DTS = os.path.join(SRC, 'docs', 'config', 'j7', 'private.dts')

KVER = evm.J784s4EvmMachine.KVER
MODDIR = 'usr/lib/modules/' + KVER + '/kernel/drivers/'
# The SDK's modules.dep gives rtc-ds1307.ko no dependencies; the
# expanders' pca953x and leds-gpio are built in.
MODULES = [MODDIR + 'rtc/rtc-ds1307.ko']

I2C = '/sys/bus/i2c/devices/'
LED = '/sys/class/leds/private:green:status'


def line_names(label):
    '''The gpio-line-names of the overlay node with this label.'''
    with open(DTS, encoding='utf-8') as f:
        text = f.read()
    m = re.search(label + r':\s*gpio@20\s*\{(.*?)\n\t*\};', text, re.S)
    if not m:
        return []
    m = re.search(r'gpio-line-names\s*=\s*(.*?);', m.group(1), re.S)
    return [n for n in re.findall(r'"([^"]*)"', m.group(1)) if n] if m \
        else []


class Am69Private(LinuxKernelTest):

    ASSET_ROOTFS = net.J784s4EvmNet.ASSET_ROOTFS
    KERNEL = net.J784s4EvmNet.KERNEL
    DTB = 'boot/dtb/ti/k3-am69-sk.dtb'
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
        for path in progs + MODULES:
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
        self.assertEqual(m.group(1).upper(), '0X2BE30005')

    def chip_lines(self, dev):
        '''The debugfs gpio section of the chip whose parent is dev.'''
        return self.query(f'sed -n "/parent: i2c\\/{dev}/,/^$/p" '
                          '/sys/kernel/debug/gpio')

    def check_expanders(self):
        '''Both expanders at 0x20, their gpiochips, names, reset, hog.'''
        got = self.query(f'for d in {I2C}*-0020; do '
                         'echo ${d##*/}=$(cat $d/name)='
                         '$(basename "$(readlink $d/driver)"); done')
        self.log.info('expanders: %s', got)
        devs = {v.split('=', 1)[1]: v.split('=', 1)[0] for v in got.split()}
        self.assertIn('tca6416=pca953x', devs, got)
        self.assertIn('tca6408=pca953x', devs, got)
        self.run_cmd('mount -t debugfs none /sys/kernel/debug; '
                     'echo "DBG$((0+1))"', 'DBG1')
        self.devs = {}
        for name, label, count in (('tca6416', 'private_pexp', 16),
                                   ('tca6408', 'private_pexp2', 8)):
            dev = devs[name + '=pca953x']
            self.devs[name] = dev
            lines = self.chip_lines(dev)
            self.log.info('%s lines: %s', name, lines)
            m = re.search(r'GPIOs (\d+)-(\d+), parent: i2c/' + dev, lines)
            self.assertTrue(m, f'no gpiochip of the {name}')
            self.assertEqual(int(m.group(2)) - int(m.group(1)) + 1, count)
            for n in line_names(label):
                self.assertIn(n, lines, f'{name} line name')
        # pca953x takes the TCA6408 out of reset: the line driven high
        self.assertRegex(self.chip_lines(self.devs['tca6416']),
                         r'\|reset\s*\) out hi')
        # the hog keeps the buck's enable high
        self.assertRegex(self.chip_lines(self.devs['tca6408']),
                         r'\|private-pwr-en\s*\) out hi')

    def check_rtc(self):
        '''The RX8130 through rtc-ds1307: read, set, read back.'''
        dev = self.query(f'for d in {I2C}*-0032; do '
                         'echo ${d##*/}=$(cat $d/name)='
                         '$(basename "$(readlink $d/driver)"); done')
        self.log.info('RTC device: %s', dev)
        self.assertRegex(dev, r'^\d+-0032=rx8130=rtc-ds1307$')
        rtc = self.query('for r in /sys/class/rtc/rtc*; do '
                         'case "$(readlink $r/device)" in *-0032) '
                         'echo ${r##*/};; esac; done')
        self.assertRegex(rtc, r'^rtc\d+$')
        r = '/sys/class/rtc/' + rtc
        got = self.query(f'cat {r}/since_epoch')
        self.log.info('RX8130 at boot: %s %s (%s s)', self.query(
            f'cat {r}/date'), self.query(f'cat {r}/time'), got)
        # at power-up the clock is QEMU's RTC time (rx8130.c)
        self.assertLess(abs(int(got) - time.time()), 3600)
        self.run_cmd('date -u -s "2030-06-15 12:00:00" >/dev/null; '
                     f'hwclock -u -w -f /dev/{rtc}; echo "HWC-RC=$?."',
                     'HWC-RC=0.')
        self.assertEqual(self.query(f'cat {r}/date'), '2030-06-15')
        self.assertIn('2030', self.query(f'hwclock -u -r -f /dev/{rtc}'))

    def check_led(self):
        '''leds-gpio on the TCA6416's P01: the line follows brightness.'''
        self.assertEqual(self.query(f'cat {LED}/max_brightness'), '1')
        led = r'\|private:green:status\s*\) out '
        for value, level in (('1', 'hi'), ('0', 'lo')):
            self.run_cmd(f'echo {value} > {LED}/brightness; '
                         f'echo "LED$((0+{value}))."', f'LED{value}.')
            self.assertEqual(self.query(f'cat {LED}/brightness'), value)
            self.assertRegex(self.chip_lines(self.devs['tca6416']),
                             led + level)

    @skipBigDataTest()
    def test_am69_private(self):
        self.require_accelerator('tcg')
        self.set_machine('am69-sk')
        dtc = shutil.which('dtc')
        if not dtc:
            self.skipTest('no dtc on the PC for the board overlay')
        self.nquery = 0

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX,
                                   self.BUSYBOX_SUID] + self.PROGS +
                                  list(self.LIBS.values()) + MODULES)
        paths = {}
        for name, member, data in (
                ('kernel', 'Image', files[self.KERNEL]),
                ('dtb', 'k3-am69-sk.dtb', files[self.DTB]),
                ('initrd', 'initramfs.cpio', self.make_initramfs(files))):
            paths[name] = self.scratch_file(member)
            with open(paths[name], 'wb') as f:
                f.write(data)
        dtbo = self.scratch_file('private.dtbo')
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
                         *evm.qemu_log_args(self, 'private'))
        self.vm.launch()

        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.run_cmd('dmesg -n 1; echo "LVL$((0+1))"', 'LVL1')
        failed, got = self.insmod(MODULES)
        self.assertEqual(failed, 0, 'insmod: ' + got)

        self.check_part()
        self.check_expanders()
        self.check_rtc()
        self.check_led()

        self.log.info('kernel: %s', self.query(
            'dmesg | grep -i -E "pca95|rtc|ds1307|leds|gpio|private" '
            '| head -40'))
        self.check_console_clean()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
