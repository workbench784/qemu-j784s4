#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional tests that boot TI's own, unmodified Linux on the
# j784s4-evm machine to a BusyBox shell and run a few commands in it.
#
# This file holds the four checks' bodies (do_ti_linux_shell,
# do_emmc_persistence, do_sd_card, do_ospi_persistence) and the helpers
# the other J784S4 tests share.  Each check is its own meson test, so
# that one work unit stays short and a stopped run loses one check at
# most: test_j784s4_evm_shell.py, test_j784s4_evm_emmc.py,
# test_j784s4_evm_sd.py and test_j784s4_evm_ospi.py (one subclass with
# one test method each).  This file itself has no test method.
#
# The guest images all come from TI's Processor SDK Linux for the J784S4,
# version 11.02.02.05: its root file system tarball
# (tisdk-adas-image-j784s4-evm.tar.xz) holds the kernel Image
# (6.12.57-ti), the EVM device tree (k3-j784s4-evm.dtb), the BusyBox
# and C library that the test packs into a small initramfs, and TI's
# kernel modules, three of which are packed too (rti_wdt, omap-mailbox,
# omap_hwspinlock).  Only those members are read from the tarball, by
# name, in one pass over the xz stream; nothing in it is run on the
# host.
#
# do_ti_linux_shell (test_j784s4_evm_shell.py) checks that the TISCI driver talks to the emulated system
# controller (it prints the firmware ABI version), that the three
# interrupt routers (TISCI devices 177, 10 and 283) probe, that the
# shell runs, that the kernel sees the eight A72 cores, and that the SoC
# bus driver identifies the chip as a J784S4.  It then loads the three
# modules: omap-mailbox reports revision 0x66fca100 on its six enabled
# clusters (31f80000-31f85000), omap_hwspinlock binds 30e00000.hwlock,
# and rti_wdt (heartbeat 4 s) makes /dev/watchdog0.  CPU 7 goes offline
# (7 processors) and online again (8).  Last, /dev/watchdog0 is opened
# and pinged for six seconds without a reset; then the pings stop and
# the RTI's expiry must reset the machine (a second "Booting Linux" on
# the console, about 4 s later).  The RTI's registers, window and both
# reactions are covered in detail by tests/qtest/ti-k3-rti-test.c.
#
# do_emmc_persistence (test_j784s4_evm_emmc.py) boots the same kernel twice on one sparse
# eMMC image (-drive if=sd: two 4 MiB boot partitions, 256 MiB user
# area), with the SDK's sfdisk, mke2fs, e2fsck and mmc packed too.
# Run 1 writes a GPT, makes and mounts an ext4 file system, writes a
# file of known SHA-256 and a pattern into mmcblk0boot0, and powers
# off; the host then finds the pattern and the GPT at their offsets in
# the image file.  Run 2 checks the file system with e2fsck -fn, reads
# the file and the pattern back and reads BOOT_SIZE_MULT from EXT_CSD.
#
# do_sd_card (test_j784s4_evm_sd.py) boots it once on a sparse 64 MiB SD card image
# (-drive if=sd,index=1, main_sdhci1, the micro SD slot) with a text
# pattern the host wrote at 1 MiB.  TI's kernel must find a high speed
# SD card (mmcblk1, 64 MiB) with no "Power on failed" from 4fb0000.mmc;
# the guest reads the pattern back and writes a second one at 2 MiB
# with dd conv=fsync, which the host then finds in the image file.
#
# do_ospi_persistence (test_j784s4_evm_ospi.py) boots it twice on two 64 MiB flash images
# (-drive if=mtd, index 0 for ospi0's S28HS512T, 1 for ospi1's
# MT25QU512A, QEMU's m25p80 model mt25qu512a), with the SDK's
# mtd-utils packed.  TI's kernel must probe main_udmap (66 channels;
# 136 with the MCU UDMAP's 22 and the camera BCDMA's 48) and both OSPI controllers, which wait for its DMA_MEMCPY channel, and
# find the flashes with the partitions of TI's dtb.  Run 1 erases
# ospi.env on ospi0 and qspi.env on ospi1, writes a different 74 KiB
# text pattern to each (mtd_debug on ospi0, flashcp on ospi1), reads
# them back and powers off; the host then finds each pattern at the
# partition's offset in its image file, followed by erased bytes.
# Run 2 reads both back.  cadence-qspi reads more than 16 bytes into a
# kernel buffer by a UDMAP memcpy, so the read-backs go through the
# UDMAP's block-copy engine and the ring accelerator.
#
# It fails if the console shows a kernel Oops, a kernel panic or a
# timed-out TISCI message (ti_sci's "Mbox timedout in resp"), even when
# the shell is still reached.
#
# Every QEMU runs with -d unimp,guest_errors -D <output dir>/qemu-<vm>.log.
# At the end of a test, an unimplemented access logged by one of the
# watched models (see WATCHED_UNIMP) fails the test unless
# UNIMP_ALLOWED lists it; every other line (other regions, guest errors)
# is counted and logged.  The QEMU source commit tested is logged too.

import hashlib
import os
import re
import shutil
import signal
import stat
import struct
import subprocess
import tarfile
import time

from qemu_test import LinuxKernelTest, Asset, skipBigDataTest
from qemu_test import exec_command, exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern


# Every wait of the J784S4 tests is sized for one guest alone on an idle
# PC.  J784S4_TEST_TIME_SCALE (a factor, default 1; tools/ftest-timeout.sh
# sets it from FTEST_TIME_SCALE) stretches them for a loaded or slower PC,
# several guests side by side: scaled(60) instead of a bare 60.
TIME_SCALE = float(os.environ.get('J784S4_TEST_TIME_SCALE', '1') or 1)


def scaled(seconds):
    '''A wait of the given seconds, times J784S4_TEST_TIME_SCALE.'''
    return seconds * TIME_SCALE


INIT = """#!/bin/busybox sh
B=/bin/busybox
$B mkdir -p /proc /sys /dev /tmp /run /sbin /usr/sbin
$B mount -t proc proc /proc
$B mount -t sysfs sysfs /sys
$B mount -t devtmpfs devtmpfs /dev 2>/dev/null
$B --install -s 2>/dev/null || for a in $($B --list); do
    [ -e /bin/$a ] || $B ln -s busybox /bin/$a; done
export PATH=/bin:/sbin:/usr/bin:/usr/sbin
echo "j784s4-initramfs: init started"
exec $B sh
"""


class NewcArchive:
    '''Writer for an initramfs in the cpio "newc" format.'''

    def __init__(self):
        self.out = bytearray()
        self.ino = 1
        self.names = set()

    def _entry(self, name, mode, data=b'', rdev=(0, 0)):
        name = name.lstrip('/') or '.'
        if name in self.names:
            return
        self.names.add(name)
        nb = name.encode() + b'\0'
        hdr = '070701' + ''.join('%08X' % v for v in (
            self.ino, mode, 0, 0, 1, 0, len(data), 0, 0,
            rdev[0], rdev[1], len(nb), 0))
        self.ino += 1
        self.out += hdr.encode() + nb
        self.out += b'\0' * (-len(self.out) % 4)
        self.out += data
        self.out += b'\0' * (-len(self.out) % 4)

    def _parents(self, path):
        parts = [p for p in path.split('/') if p][:-1]
        for i in range(1, len(parts) + 1):
            self._entry('/'.join(parts[:i]), stat.S_IFDIR | 0o755)

    def dir(self, path):
        self._parents(path + '/x')

    def file(self, path, data, mode=0o755):
        self._parents(path)
        self._entry(path, stat.S_IFREG | mode, data)

    def symlink(self, path, target):
        self._parents(path)
        self._entry(path, stat.S_IFLNK | 0o777, target.encode())

    def chardev(self, path, major, minor, mode=0o600):
        self._parents(path)
        self._entry(path, stat.S_IFCHR | mode, b'', (major, minor))

    def finish(self):
        self._entry('TRAILER!!!', 0)
        self.out += b'\0' * (-len(self.out) % 512)
        return bytes(self.out)


# The watched models, by the name QEMU's log lines start with or carry
# (a model's QOM path or log prefix, an unimplemented-device region's
# name).  QEMU's unimplemented-access lines give an offset within the
# region or device, not the physical address, so the address ranges are
# matched by these names: the two CPSW2G instances (0x0c200000 main_cpsw1,
# 0x46000000 mcu_cpsw), main and MCU NAVSS ring accelerator, UDMAP and INTA
# (ti-k3-ringacc, ti-k3-udmap, ti-k3-inta; the udmap_*, mcu_udmap_*,
# mcu_ringacc_* regions), the OSPI controllers and their FSS (ospi0/1,
# xlnx-versal-ospi's "OSPI ..." lines, fss) and the SDHCIs with their PHYs
# (main_sdhci0, the eMMC, and main_sdhci1, the SD slot, with their PHYs,
# ti-k3-sdhci-phy).  main_cpsw0 (CPSW9G) and main_cpts are
# other regions.
WATCHED_UNIMP = re.compile(
    r'(?<![a-z0-9_])(mcu_cpsw|main_cpsw1|ti-k3-ringacc|ti-k3-udmap|'
    r'ti-k3-inta|udmap_\w+|mcu_udmap_\w+|mcu_ringacc_\w+|ospi[01]|OSPI|'
    r'fss|main_sdhci[01]\w*|ti-k3-sdhci-phy|sdhci)(?![a-z0-9])')
# What makes a line an unimplemented access (the rest are guest errors).
UNIMP_LINE = re.compile(r'unimplemented|not implemented|not modelled|'
                        r'unmodelled', re.IGNORECASE)
# Unimplemented accesses inside the watched models that TI's 6.12.57
# kernel makes today; only a line not matching one of these fails.
UNIMP_ALLOWED = [
    # main_sdhci0's and main_sdhci1's registers past the standard 0x100
    # (sdhci-am654's vendor registers at 0x200), unimplemented regions on
    # purpose.
    re.compile(r'^main_sdhci[01]: unimplemented device read +\(size 4, '
               r'offset 0x200\)'),
    # The SDHCI PHY stub stores sdhci-am654's PHY and DLL settings without
    # modelling them (docs/j784s4/blocks/mmc/model.md); these are the offsets TI's
    # kernel writes.  Since the stub's lines name their instance
    # (c953578a6e) they match the watch; before, they never did.  0x100
    # (PHY_CTRL1, DLL_TRIM_ICP) only with HS200.
    re.compile(r'^ti_k3_sdhci_phy_write: /machine/soc/main_sdhci[01]_phy: '
               r'offset 0x(014|018|100|10c|110) <- '),
]


def qemu_log_args(test, name):
    '''-d/-D arguments writing the VM's unimplemented and guest-error log
    into the test's output dir; the file is checked by check_qemu_log().'''
    path = os.path.join(test.outputdir, f'qemu-{name}.log')
    if not hasattr(test, 'qemu_logs'):
        test.qemu_logs = []
        log_source_commit(test)
    test.qemu_logs.append(path)
    return ['-d', 'unimp,guest_errors', '-D', path]


# The A72s' counter runs at 200 MHz (CNTFRQ, GTC CNTFID0, the GTC clock
# 61/0 after TI's R5 SPL or the DMSC standing in: MAIN PLL0 HSDIV6 / 5).
TIMER_MHZ = '200.00'


def check_timer(test):
    '''At the guest's shell: Linux's arch_timer rate is the counter's, and
    a sleep 10 takes 10 s of host time (a CNTFRQ of 250 MHz on the 200 MHz
    counter would make it 12.5 s).  @test has run_cmd(command, expect).'''
    test.run_cmd('r=$(dmesg | grep -o "arch_timer: cp15 timer.* running'
                 ' at [0-9.]*MHz" | grep -o "[0-9.]*MHz$"); echo '
                 '"ATRATE=$r."', f'ATRATE={TIMER_MHZ}MHz.')
    start = time.monotonic()
    test.run_cmd('sleep 10; echo "SLEPT-$((5*2))."', 'SLEPT-10.')
    took = time.monotonic() - start
    test.log.info('guest sleep 10 took %.2f s of host time', took)
    test.assertGreaterEqual(took, 9.8)
    test.assertLess(took, 11.8)


def check_qemu_log(test, extra_allowed=()):
    '''Fail on an unimplemented access logged by a watched model and not
    in UNIMP_ALLOWED or extra_allowed (a test's own patterns); count and
    log every other line.'''
    allowed_res = list(UNIMP_ALLOWED) + list(extra_allowed)
    new, allowed, other = [], {}, {}
    for path in getattr(test, 'qemu_logs', []):
        if not os.path.exists(path):
            continue
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                line = line.rstrip()
                if not line:
                    continue
                key = re.sub(r'0x[0-9a-f]+', '0x..', line)
                if WATCHED_UNIMP.search(line) and UNIMP_LINE.search(line):
                    if any(a.search(line) for a in allowed_res):
                        allowed[key] = allowed.get(key, 0) + 1
                    else:
                        new.append(line)
                else:
                    other[key] = other.get(key, 0) + 1
    for what, d in (('allowed', allowed), ('other', other)):
        test.log.info('QEMU log: %d %s line(s)', sum(d.values()), what)
        for key, n in sorted(d.items(), key=lambda kv: -kv[1]):
            test.log.info('  %6d  %s', n, key)
    if new:
        test.fail('unimplemented access(es) in a watched model: ' +
                  ' | '.join(new[:10]))


def log_source_commit(test):
    '''Log the QEMU source commit tested, if the source is a git tree.'''
    src = os.path.dirname(os.path.abspath(__file__))
    try:
        head = subprocess.run(['git', '-C', src, 'rev-parse', 'HEAD'],
                              capture_output=True, text=True, timeout=10,
                              check=True).stdout.strip()
        dirty = subprocess.run(['git', '-C', src, 'status', '--porcelain',
                                '--untracked-files=no'],
                               capture_output=True, text=True, timeout=10,
                               check=True).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return
    test.log.info('QEMU source commit %s%s', head,
                  ' (with uncommitted changes)' if dirty else '')


def elf_needs(data):
    '''Return (interpreter, [DT_NEEDED names]) of an AArch64 ELF.'''
    if data[:4] != b'\x7fELF' or data[4] != 2 or data[5] != 1:
        raise ValueError('not a 64-bit little-endian ELF')
    (phoff,) = struct.unpack_from('<Q', data, 0x20)
    phentsize, phnum = struct.unpack_from('<HH', data, 0x36)
    interp = None
    dyn = None
    loads = []
    for i in range(phnum):
        p_type, _, p_off, p_vaddr, _, p_filesz = \
            struct.unpack_from('<IIQQQQ', data, phoff + i * phentsize)
        if p_type == 3:
            interp = data[p_off:p_off + p_filesz].rstrip(b'\0').decode()
        elif p_type == 2:
            dyn = (p_off, p_filesz)
        elif p_type == 1:
            loads.append((p_vaddr, p_off, p_filesz))
    needed = []
    if dyn:
        strtab = None
        offs = []
        for j in range(0, dyn[1], 16):
            tag, val = struct.unpack_from('<qQ', data, dyn[0] + j)
            if tag == 0:
                break
            if tag == 1:
                offs.append(val)
            elif tag == 5:
                strtab = val
        base = None
        for vaddr, foff, fsz in loads:
            if strtab is not None and vaddr <= strtab < vaddr + fsz:
                base = strtab - vaddr + foff
        if base is not None:
            for o in offs:
                end = data.index(b'\0', base + o)
                needed.append(data[base + o:end].decode())
    return interp, needed


class J784s4EvmMachine(LinuxKernelTest):

    ASSET_ROOTFS = Asset(
        ('https://dr-download.ti.com/software-development/'
         'software-development-kit-sdk/MD-lOshtRwR8P/11.02.02.05/'
         'tisdk-adas-image-j784s4-evm.tar.xz'),
        '0447efe29a353df0f494967bbccbd9679ef8827ccd0dfb33a86cf5d86b5d069f')

    # Members read from the tarball, by their real names (/boot/Image,
    # /bin, /lib and /usr/bin/busybox are symlinks to these).
    KERNEL = 'boot/Image-6.12.57-ti-01391-gca77f7291a4f-dirty'
    DTB = 'boot/dtb/ti/k3-j784s4-evm.dtb'
    BUSYBOX = 'usr/bin/busybox.nosuid'
    LIBS = {
        'ld-linux-aarch64.so.1': 'usr/lib/ld-linux-aarch64.so.1',
        'libc.so.6': 'usr/lib/libc.so.6',
        'libm.so.6': 'usr/lib/libm.so.6',
    }
    # TI's modules; /lib/modules is usr/lib/modules in the tarball.
    KVER = '6.12.57-ti-01391-gca77f7291a4f-dirty'
    MODDIR = 'usr/lib/modules/' + KVER + '/kernel/drivers/'
    MODULES = {
        'mbox': MODDIR + 'mailbox/omap-mailbox.ko',
        'spinlock': MODDIR + 'hwspinlock/omap_hwspinlock.ko',
        'rti': MODDIR + 'watchdog/rti_wdt.ko',
    }
    MAX_MEMBER_SIZE = 128 * 1024 * 1024

    # The SDK's storage tools for the eMMC test, by their real names
    # (none is a link in the tarball), and the libraries they need,
    # by soname: real file, packed with a soname link beside it.
    STORAGE_PROGS = ['usr/sbin/mke2fs.e2fsprogs', 'usr/sbin/e2fsck',
                     'usr/sbin/sfdisk', 'usr/bin/mmc',
                     'usr/sbin/blkdiscard']
    STORAGE_LIBS = {
        'libext2fs.so.2': 'usr/lib/libext2fs.so.2.4',
        'libcom_err.so.2': 'usr/lib/libcom_err.so.2.1',
        'libblkid.so.1': 'usr/lib/libblkid.so.1.1.0',
        'libuuid.so.1': 'usr/lib/libuuid.so.1.3.0',
        'libe2p.so.2': 'usr/lib/libe2p.so.2.3',
        'libfdisk.so.1': 'usr/lib/libfdisk.so.1.1.0',
        'libsmartcols.so.1': 'usr/lib/libsmartcols.so.1.1.0',
        'libtinfo.so.5': 'usr/lib/libtinfo.so.5.9',
    }
    STORAGE_DATA = ['etc/mke2fs.conf']

    # The SDK's mtd-utils for the OSPI test (they need only libc).
    MTD_PROGS = ['usr/sbin/flash_erase', 'usr/sbin/mtd_debug',
                 'usr/sbin/mtdinfo', 'usr/sbin/flashcp.mtd-utils']

    # OSPI: each flash is a 64 MiB image; TI's dtb puts its env
    # partition (ospi.env on ospi0, qspi.env on ospi1, 256 KiB) here.
    OSPI_SIZE = 64 * 1024 * 1024
    OSPI_ENV_OFFSET = 0x680000
    OSPI_ENV_SIZE = 256 * 1024

    # eMMC image: [boot0][boot1][user area] (no RPMB)
    EMMC_BOOT_SIZE = 4 * 1024 * 1024
    EMMC_USER_SIZE = 256 * 1024 * 1024
    BOOT0_OFFSET = 4096                 # where the pattern goes in boot0

    PANIC = 'Kernel panic - not syncing'
    REBOOT = 'Booting Linux on physical CPU'

    PROMPT = '~ # '

    # Console lines that fail the test even if the shell comes up.  The
    # waits below stop at once on "Kernel panic - not syncing" (the
    # LinuxKernelTest default); the rest are checked on the console log.
    BAD_CONSOLE = re.compile(r'Oops|Kernel panic|'
                             r'ti-sci .*(timed ?out|Mbox timedout)')

    def check_console_clean(self):
        '''Fail on a bad line in the console read so far.'''
        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            bad = [line.rstrip() for line in f
                   if self.BAD_CONSOLE.search(line)]
        if bad:
            self.fail('bad console line(s): ' + ' | '.join(bad[:5]))

    def read_members(self, names):
        '''Stream the tarball once; return {name: bytes} of the regular
        files named, without extracting anything else.'''
        wanted = set(names)
        found = {}
        with tarfile.open(self.ASSET_ROOTFS.fetch(), mode='r|xz') as tf:
            for member in tf:
                name = member.name
                if name.startswith('./'):
                    name = name[2:]
                if name not in wanted or name in found:
                    continue
                if not member.isreg():
                    self.fail(f'{name} in the tarball is not a file')
                if member.size > self.MAX_MEMBER_SIZE:
                    self.fail(f'{name} in the tarball is too large')
                found[name] = tf.extractfile(member).read()
                if len(found) == len(wanted):
                    break
        missing = wanted - set(found)
        if missing:
            self.fail('not in the tarball: ' + ', '.join(sorted(missing)))
        return found

    def make_initramfs(self, files, storage=False, mtd=False):
        libs = dict(self.LIBS)
        progs = [self.BUSYBOX]
        if storage:
            libs.update(self.STORAGE_LIBS)
            progs += self.STORAGE_PROGS
        if mtd:
            progs += self.MTD_PROGS
        needed = []
        for path in progs:
            interp, prog_needs = elf_needs(files[path])
            # /lib is a symlink to usr/lib, so both names work in the guest
            if interp not in ('/usr/lib/ld-linux-aarch64.so.1',
                              '/lib/ld-linux-aarch64.so.1'):
                self.fail(f'unexpected interpreter {interp} of {path}')
            needed += prog_needs
        for path in libs.values():
            needed += elf_needs(files[path])[1]
        for lib in needed:
            if lib not in libs:
                self.fail(f'library {lib} is needed but not packed')

        cpio = NewcArchive()
        for d in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'etc'):
            cpio.dir(d)
        cpio.chardev('dev/console', 5, 1)
        cpio.chardev('dev/null', 1, 3, 0o666)
        cpio.symlink('bin', 'usr/bin')
        cpio.symlink('lib', 'usr/lib')
        cpio.file(self.BUSYBOX, files[self.BUSYBOX])
        cpio.symlink('usr/bin/busybox', 'busybox.nosuid')
        for soname, path in libs.items():
            cpio.file(path, files[path])
            if os.path.basename(path) != soname:
                cpio.symlink(os.path.join(os.path.dirname(path), soname),
                             os.path.basename(path))
        if storage:
            for path in self.STORAGE_PROGS:
                cpio.file(path, files[path])
            for path in self.STORAGE_DATA:
                cpio.file(path, files[path], 0o644)
        elif mtd:
            for path in self.MTD_PROGS:
                cpio.file(path, files[path])
        else:
            for path in self.MODULES.values():
                cpio.file(path, files[path], 0o644)
        cpio.file('init', INIT.encode())
        return cpio.finish()

    def do_ti_linux_shell(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  list(self.LIBS.values()) +
                                  list(self.MODULES.values()))
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files))

        self.vm.set_console()
        self.vm.add_args('-m', '2G',
                         '-kernel', kernel,
                         '-dtb', dtb,
                         '-initrd', initrd,
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init',
                         *qemu_log_args(self, 'shell'))
        self.vm.launch()

        self.wait_for_console_pattern(
            'ti-sci 44083000.system-controller: ABI:')
        for dev in (177, 10, 283):
            self.wait_for_console_pattern(
                f'Interrupt Router {dev} domain created')
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)

        # Each answer is echoed after a marker, so that the echo of the
        # command line itself cannot match.  Kernel messages (the eMMC
        # host's retries) can land anywhere in the output, so only
        # specific strings are waited for.
        self.run_cmd('echo "KREL=$(uname -r)"', 'KREL=6.12.57-ti')
        check_timer(self)
        self.run_cmd('echo "CPUS=$(grep -c ^processor /proc/cpuinfo)."',
                     'CPUS=8.')
        self.run_cmd('echo "FAMILY=$(cat /sys/devices/soc0/family)."',
                     'FAMILY=J784S4.')

        # The mailbox clusters that TI's dtb enables
        exec_command(self, 'insmod /' + self.MODULES['mbox'] +
                     '; echo "MBOX-RC=$?."')
        for k in range(6):
            self.wait_for_console_pattern(
                f'omap-mailbox 31f8{k}000.mailbox: '
                'omap mailbox rev 0x66fca100')
        self.wait_for_console_pattern('MBOX-RC=0.')

        self.run_cmd('insmod /' + self.MODULES['spinlock'] +
                     '; echo "SPIN-RC=$?."', 'SPIN-RC=0.')
        self.run_cmd('ls /sys/bus/platform/drivers/omap_hwspinlock/'
                     '30e00000.hwlock >/dev/null && echo "HWLOCK-$((6*7))"',
                     'HWLOCK-42')

        self.run_cmd('insmod /' + self.MODULES['rti'] +
                     ' heartbeat=4; echo "RTI-RC=$?."', 'RTI-RC=0.')
        self.run_cmd('[ -c /dev/watchdog0 ] && echo "WDOG-$((6*7))"',
                     'WDOG-42')

        # CPU hotplug through PSCI
        exec_command(self, 'echo 0 > /sys/devices/system/cpu/cpu7/online'
                     '; echo "CPUS=$(grep -c ^processor /proc/cpuinfo)."')
        self.wait_for_console_pattern('psci: CPU7 killed')
        self.wait_for_console_pattern('CPUS=7.')
        exec_command(self, 'echo 1 > /sys/devices/system/cpu/cpu7/online'
                     '; echo "CPUS=$(grep -c ^processor /proc/cpuinfo)."')
        self.wait_for_console_pattern('CPU7: Booted secondary processor')
        self.wait_for_console_pattern('CPUS=8.')
        self.check_console_clean()

        # The watchdog, last, since it cannot be stopped once opened:
        # pings for 6 s (1.5 heartbeats) must not reset the machine,
        # and once they stop it must.
        self.run_cmd('exec 3>/dev/watchdog0; for i in 1 2 3 4 5 6; do '
                     'echo p >&3; sleep 1; done; echo "PINGS=$((2*3))."',
                     'PINGS=6.', self.REBOOT)
        self.check_console_clean()
        wait_for_console_pattern(self, self.REBOOT, self.PANIC)
        self.vm.shutdown()
        check_qemu_log(self)

    # A shell command's marker and the prompt after it come within
    # seconds; a marker that never comes (a wrong expectation, a hung
    # guest) must fail the test here, not hold the run until something
    # outside stops it.
    CMD_TIMEOUT = 300

    def run_cmd(self, command, expect, failure=None, vm=None, timeout=None):
        '''Type a command and wait for its marker, then the prompt; fail
        if either has not come after timeout [CMD_TIMEOUT] seconds.'''
        limit = scaled(timeout or self.CMD_TIMEOUT)

        def late(signum, frame):
            raise TimeoutError()

        old = signal.signal(signal.SIGALRM, late)
        signal.setitimer(signal.ITIMER_REAL, limit)
        try:
            exec_command_and_wait_for_pattern(self, command, expect,
                                              failure or self.PANIC, vm=vm)
            wait_for_console_pattern(self, self.PROMPT,
                                     failure or self.PANIC, vm=vm)
        except TimeoutError:
            self.fail(f'no {expect!r} and prompt within {limit} s of typing '
                      f'{command!r}; the console is in '
                      f'{self.console_log_name}')
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
            signal.signal(signal.SIGALRM, old)

    def power_off(self, vm):
        '''Power the guest off (PSCI SYSTEM_OFF) and wait for QEMU to
        exit.  BusyBox.nosuid has no poweroff applet; sysrq has.'''
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC,
                                          vm=vm)
        vm.wait(timeout=scaled(60))

    def launch_emmc(self, name, kernel, dtb, initrd, image):
        '''Start a VM on the eMMC image; return it at the shell.'''
        vm = self.get_vm(name=name)
        vm.set_console()
        vm.add_args('-m', '2G',
                    '-kernel', kernel,
                    '-dtb', dtb,
                    '-initrd', initrd,
                    '-append', 'console=ttyS2,115200n8 '
                    'earlycon=ns16550a,mmio32,0x02880000 rdinit=/init',
                    '-drive', f'if=sd,index=0,format=raw,file={image}',
                    *qemu_log_args(self, name))
        vm.launch()
        wait_for_console_pattern(self, 'mmc0: new HS400 MMC card',
                                 self.PANIC, vm=vm)
        wait_for_console_pattern(self, 'mmcblk0boot1: mmc0:0001',
                                 self.PANIC, vm=vm)
        wait_for_console_pattern(self, 'j784s4-initramfs: init started',
                                 self.PANIC, vm=vm)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC, vm=vm)
        return vm

    def do_emmc_persistence(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  list(self.LIBS.values()) +
                                  self.STORAGE_PROGS +
                                  list(self.STORAGE_LIBS.values()) +
                                  self.STORAGE_DATA)
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        image = self.scratch_file('emmc.img')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files, storage=True))
        # sparse: only what the guest writes takes space
        with open(image, 'wb') as f:
            f.truncate(2 * self.EMMC_BOOT_SIZE + self.EMMC_USER_SIZE)

        # The guest makes both data sets with BusyBox's seq; the host
        # computes the same bytes.
        data = ''.join(f'{i}\n' for i in range(1, 200001)).encode()
        data_sha = hashlib.sha256(data).hexdigest()
        pattern = ''.join(f'boot0 {i}\n' for i in range(1, 5001)).encode()
        pattern_sha = hashlib.sha256(pattern).hexdigest()
        mkpattern = 'seq 1 5000 | sed "s/^/boot0 /" > /tmp/b0'
        seek = self.BOOT0_OFFSET // 512

        # Run 1: partition, format, write, power off
        vm = self.launch_emmc('run1', kernel, dtb, initrd, image)
        self.run_cmd('echo "SIZE=$(cat /sys/block/mmcblk0/size),'
                     '$(cat /sys/block/mmcblk0boot0/size)."',
                     'SIZE=524288,8192.', vm=vm)
        self.run_cmd('printf "label: gpt\\n,128M\\n,\\n" | '
                     'sfdisk -q /dev/mmcblk0; echo "SFDISK-RC=$?."',
                     'SFDISK-RC=0.', vm=vm)
        self.run_cmd('ls /dev/mmcblk0p1 /dev/mmcblk0p2 && '
                     'echo "PARTS-$((6*7))"', 'PARTS-42', vm=vm)
        self.run_cmd('mke2fs.e2fsprogs -q -F -t ext4 /dev/mmcblk0p1; '
                     'echo "MKFS-RC=$?."', 'MKFS-RC=0.', vm=vm)
        self.run_cmd('mkdir -p /mnt && mount -t ext4 /dev/mmcblk0p1 /mnt; '
                     'echo "MOUNT-RC=$?."', 'MOUNT-RC=0.', vm=vm)
        self.run_cmd('seq 1 200000 > /mnt/seq.txt; '
                     'echo "SHA=$(sha256sum /mnt/seq.txt | cut -c1-64)."',
                     f'SHA={data_sha}.', vm=vm)
        self.run_cmd(mkpattern + '; echo 0 > '
                     '/sys/block/mmcblk0boot0/force_ro; '
                     f'dd if=/tmp/b0 of=/dev/mmcblk0boot0 bs=512 seek={seek} '
                     'conv=fsync 2>/dev/null; echo "DD-RC=$?."',
                     'DD-RC=0.', vm=vm)
        self.run_cmd('sync; umount /mnt; echo "UMOUNT-RC=$?."',
                     'UMOUNT-RC=0.', vm=vm)
        self.power_off(vm)
        self.check_console_clean()

        # The host sees what the guest wrote, at its place in the image
        with open(image, 'rb') as f:
            f.seek(self.BOOT0_OFFSET)
            self.assertEqual(f.read(len(pattern)), pattern,
                             'boot0 pattern not at its offset in the image')
            f.seek(2 * self.EMMC_BOOT_SIZE + 512)
            self.assertEqual(f.read(8), b'EFI PART',
                             'no GPT header at LBA 1 of the user area')

        # Run 2: the same image after a restart
        vm = self.launch_emmc('run2', kernel, dtb, initrd, image)
        self.run_cmd('ls /dev/mmcblk0p1 /dev/mmcblk0p2 && '
                     'echo "PARTS-$((6*7))"', 'PARTS-42', vm=vm)
        self.run_cmd('e2fsck -fn /dev/mmcblk0p1; echo "FSCK-RC=$?."',
                     'FSCK-RC=0.', vm=vm)
        self.run_cmd('mkdir -p /mnt && mount -t ext4 -o ro /dev/mmcblk0p1 '
                     '/mnt; echo "MOUNT-RC=$?."', 'MOUNT-RC=0.', vm=vm)
        self.run_cmd('echo "SHA=$(sha256sum /mnt/seq.txt | cut -c1-64)."',
                     f'SHA={data_sha}.', vm=vm)
        self.run_cmd(f'echo "B0=$(dd if=/dev/mmcblk0boot0 bs=512 skip={seek} '
                     f'2>/dev/null | head -c {len(pattern)} | sha256sum | '
                     'cut -c1-64)."', f'B0={pattern_sha}.', vm=vm)
        self.run_cmd('mmc extcsd read /dev/mmcblk0 | grep -o '
                     '"BOOT_SIZE_MULTI: 0x[0-9a-f]*" | tr -d " "',
                     'BOOT_SIZE_MULTI:0x20', vm=vm)
        self.run_cmd('umount /mnt; echo "UMOUNT-RC=$?."', 'UMOUNT-RC=0.',
                     vm=vm)
        self.power_off(vm)
        self.check_console_clean()
        check_qemu_log(self)

    SD_SIZE = 64 * 1024 * 1024

    def do_sd_card(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  list(self.LIBS.values()) +
                                  list(self.MODULES.values()))
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        image = self.scratch_file('sd.img')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files))
        host = ''.join(f'host {i}\n' for i in range(1, 5001)).encode()
        guest = ''.join(f'guest {i}\n' for i in range(1, 5001)).encode()
        host_sha = hashlib.sha256(host).hexdigest()
        # sparse: only what is written takes space
        with open(image, 'wb') as f:
            f.truncate(self.SD_SIZE)
            f.seek(1024 * 1024)
            f.write(host)

        vm = self.get_vm(name='sd')
        vm.set_console()
        vm.add_args('-m', '2G',
                    '-kernel', kernel,
                    '-dtb', dtb,
                    '-initrd', initrd,
                    '-append', 'console=ttyS2,115200n8 '
                    'earlycon=ns16550a,mmio32,0x02880000 rdinit=/init',
                    '-drive', f'if=sd,index=1,format=raw,file={image}',
                    *qemu_log_args(self, 'sd'))
        vm.launch()
        wait_for_console_pattern(self, 'mmc1: new high speed SD card',
                                 self.PANIC, vm=vm)
        wait_for_console_pattern(self, 'mmcblk1: mmc1:', self.PANIC, vm=vm)
        wait_for_console_pattern(self, 'j784s4-initramfs: init started',
                                 self.PANIC, vm=vm)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC, vm=vm)
        self.run_cmd('echo "SIZE=$(cat /sys/block/mmcblk1/size)."',
                     'SIZE=131072.', vm=vm)
        self.run_cmd(f'echo "H=$(dd if=/dev/mmcblk1 bs=512 skip=2048 '
                     f'2>/dev/null | head -c {len(host)} | sha256sum | '
                     'cut -c1-64)."', f'H={host_sha}.', vm=vm)
        self.run_cmd('seq 1 5000 | sed "s/^/guest /" > /tmp/g; '
                     'dd if=/tmp/g of=/dev/mmcblk1 bs=512 seek=4096 '
                     'conv=fsync 2>/dev/null; echo "DD-RC=$?."',
                     'DD-RC=0.', vm=vm)
        self.power_off(vm)
        self.check_console_clean()
        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            self.assertNotIn('4fb0000.mmc: Power on failed', f.read())
        with open(image, 'rb') as f:
            f.seek(2 * 1024 * 1024)
            self.assertEqual(f.read(len(guest)), guest,
                             'guest pattern not at 2 MiB in the image')
        check_qemu_log(self)

    def launch_ospi(self, name, kernel, dtb, initrd, images):
        '''Start a VM on the two flash images; return it at the shell
        once main_udmap and both OSPI controllers have probed.'''
        vm = self.get_vm(name=name)
        vm.set_console()
        vm.add_args('-m', '2G',
                    '-kernel', kernel,
                    '-dtb', dtb,
                    '-initrd', initrd,
                    '-append', 'console=ttyS2,115200n8 '
                    'earlycon=ns16550a,mmio32,0x02880000 rdinit=/init',
                    *qemu_log_args(self, name))
        for index, image in enumerate(images):
            vm.add_args('-drive',
                        f'if=mtd,index={index},format=raw,file={image}')
        vm.launch()
        wait_for_console_pattern(self, 'ti-udma 31150000.dma-controller: '
                                 'Channels: 66 (tchan: 33, rchan: 33, '
                                 'gp-rflow: 16)', self.PANIC, vm=vm)
        for spi in ('47040000', '47050000'):
            wait_for_console_pattern(self, 'Creating 7 MTD partitions on '
                                     f'"{spi}.spi.0"', self.PANIC, vm=vm)
        wait_for_console_pattern(self, 'j784s4-initramfs: init started',
                                 self.PANIC, vm=vm)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC, vm=vm)
        # The env partitions' mtd devices, by name
        for k, part in enumerate(('ospi.env', 'qspi.env')):
            self.run_cmd(f'M{k}=$(grep \'"{part}"\' /proc/mtd | '
                         f'cut -d: -f1); echo "M{k}=${{M{k}%%[0-9]*}}."',
                         f'M{k}=mtd.', vm=vm)
        return vm

    def do_ospi_persistence(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  list(self.LIBS.values()) +
                                  self.MTD_PROGS)
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        images = [self.scratch_file('ospi0.img'),
                  self.scratch_file('ospi1.img')]
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files, mtd=True))
        # sparse; m25p80 takes an image of exactly the flash's size
        for image in images:
            with open(image, 'wb') as f:
                f.truncate(self.OSPI_SIZE)

        # A different pattern per flash, made in the guest by BusyBox's
        # seq; the host computes the same bytes.  74 KiB each: more than
        # one of ospi1's 64 KiB sectors, far more than cadence-qspi's
        # 16-byte limit for a CPU read.
        patterns = [''.join(f'ospi{k} {i}\n' for i in range(1, 7001))
                    .encode() for k in range(2)]
        shas = [hashlib.sha256(p).hexdigest() for p in patterns]
        sizes = [len(p) for p in patterns]
        for size in sizes:
            self.assertGreater(size, 64 * 1024)
            self.assertLess(size, self.OSPI_ENV_SIZE)

        # Run 1: the flashes, erase, write, read back, power off
        vm = self.launch_ospi('run1', kernel, dtb, initrd, images)
        self.run_cmd('echo "NOR=$(cat /sys/bus/spi/devices/spi0.0/spi-nor/'
                     'partname),$(cat /sys/bus/spi/devices/spi1.0/spi-nor/'
                     'partname)."', 'NOR=s28hs512t,mt25qu512a.', vm=vm)
        # 66 channels of main_udmap, 22 of the MCU UDMAP and 48 of the
        # camera BCDMA (0x311a0000, "Channels: 48", since 4f45a3d661).  A
        # wrong count fails at once instead of waiting for a marker that
        # never comes (it hung to meson's timeout when the MCU NAVSS came in).
        self.run_cmd('n=$(ls -d /sys/class/dma/dma*chan* | wc -l); '
                     'if [ "$n" = 136 ]; then echo "DMA""OK"; '
                     'else echo "DMA""BAD $n"; fi', 'DMAOK',
                     failure='DMABAD', vm=vm)
        for k, eb in enumerate((262144, 65536)):
            self.run_cmd(f'mtdinfo /dev/$M{k} > /tmp/i{k}; echo "EB{k}=$('
                         f'awk \'/^Eraseblock size/ {{print $3}}\' /tmp/i{k}).'
                         f'$(grep -c \'writable: *true\' /tmp/i{k})."',
                         f'EB{k}={eb}.1.', vm=vm)
            self.run_cmd(f'seq 1 7000 | sed "s/^/ospi{k} /" > /tmp/p{k}; '
                         f'echo "LEN{k}=$(wc -c < /tmp/p{k})."',
                         f'LEN{k}={sizes[k]}.', vm=vm)
            self.run_cmd(f'flash_erase -q /dev/$M{k} 0 0; '
                         f'echo "ERASE{k}-RC=$?."', f'ERASE{k}-RC=0.', vm=vm)
            # erased: all 0xff
            self.run_cmd(f'mtd_debug read /dev/$M{k} 0 4096 /tmp/e{k} '
                         f'>/dev/null; echo "ERASED{k}=$(tr -d \'\\377\' '
                         f'< /tmp/e{k} | wc -c)."', f'ERASED{k}=0.', vm=vm)
        self.run_cmd(f'mtd_debug write /dev/$M0 0 {sizes[0]} /tmp/p0 '
                     '>/dev/null; echo "WRITE0-RC=$?."', 'WRITE0-RC=0.',
                     vm=vm)
        # flashcp erases, writes and verifies by reading back
        self.run_cmd('flashcp.mtd-utils /tmp/p1 /dev/$M1; '
                     'echo "WRITE1-RC=$?."', 'WRITE1-RC=0.', vm=vm)
        for k in range(2):
            self.run_cmd(f'mtd_debug read /dev/$M{k} 0 {sizes[k]} /tmp/r{k} '
                         f'>/dev/null; echo "SHA{k}=$(sha256sum /tmp/r{k} | '
                         'cut -c1-64)."', f'SHA{k}={shas[k]}.', vm=vm)
        self.power_off(vm)
        self.check_console_clean()

        # The host sees each pattern at the partition's offset in its
        # image, followed by the erased rest of the sector
        for k, image in enumerate(images):
            with open(image, 'rb') as f:
                f.seek(self.OSPI_ENV_OFFSET)
                self.assertEqual(f.read(sizes[k]), patterns[k],
                                 f'ospi{k} pattern not at its offset in '
                                 'the image')
                self.assertEqual(f.read(256), b'\xff' * 256,
                                 f'ospi{k} not erased after the pattern')

        # Run 2: the same images after a restart
        vm = self.launch_ospi('run2', kernel, dtb, initrd, images)
        for k in range(2):
            self.run_cmd(f'mtd_debug read /dev/$M{k} 0 {sizes[k]} /tmp/r{k} '
                         f'>/dev/null; echo "SHA{k}=$(sha256sum /tmp/r{k} | '
                         'cut -c1-64)."', f'SHA{k}={shas[k]}.', vm=vm)
        self.power_off(vm)
        self.check_console_clean()
        check_qemu_log(self)

