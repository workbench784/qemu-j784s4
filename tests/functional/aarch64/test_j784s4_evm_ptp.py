#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test of the CPTS (the time sync module of the CPSW Ethernet
# switches) of the j784s4-evm machine with TI's own, unmodified Linux:
# a full IEEE 1588 synchronization by linuxptp's ptp4l with hardware
# time stamps.
#
# The kernel, the EVM device tree, BusyBox, ptp4l, phc_ctl, ethtool and
# their libraries come from TI's Processor SDK Linux 11.02.02.05 root
# file system tarball, read as in test_j784s4_evm.py (whose asset, cpio
# writer and ELF reader are shared by import).  Nothing from the tarball
# is run on the host.
#
# The machine's two CPSW2G ports are on one QEMU hub and nothing else is
# (no host network): n0 is ethernet0 (MCU_CPSW0, eth0), n1 is ethernet1
# (main CPSW1, eth1).  Each CPSW has a CPTS of its own, a PTP hardware
# clock in Linux.  In the guest, PTP_SCRIPT
#
#  - shows that ptp4l alone fails on TI's kernel (the control): TI's
#    am65-cpsw-nuss driver of ti-linux-6.12.y answers the time stamping
#    ioctls with rx_filter 15 (HWTSTAMP_FILTER_PTP_V2_EVENT |
#    HWTSTAMP_FILTER_PTP_V1_L4_EVENT; TI commit d21961c, mainline
#    97248adb5a3b), which linuxptp refuses ("The current filter does not
#    match the required"); mainline fixed the driver in 840c9d13cb1c
#    ("net: ethernet: ti: am65-cpsw-nuss: Fix rx_filter value for PTP
#    support").  It is software in TI's kernel, the same on a board;
#  - steps eth1's clock to 1 000 000 s, far from eth0's;
#  - runs TI's documented line (Processor SDK Linux 11.02.02, "CPSW PTP":
#    ptp4l -E -2 -H -i ethX [-s] -l 6 -m -q -f ptp.cfg, ptp.cfg being
#    "tx_timestamp_timeout 400") as master on eth0 and as slave on eth1,
#    each with our LD_PRELOAD shim hwts15.so, which gives ptp4l the fixed
#    driver's answer (15 becomes 12, or 3 after a PTPv1 request) and
#    changes nothing else.  The shim is ours, not TI's; its source is
#    hwts15.c beside this file and HWTS15_SO is its build (the build line
#    is in the source; the host of the test needs no cross compiler).
#
# The test passes when the control failed as described, the slave's
# first offset showed the step (above 1e14 ns), the slave reached s2
# (its servo locked) within S2_LIMIT seconds of its start, no ptp4l
# reported a fault or a missing time stamp, and each of the slave's last
# 10 "master offset" values is within OFFSET_BOUND ns.
#
# OFFSET_BOUND: without -icount the two time stamps of a frame (the
# sender's CPTS when the frame leaves, the receiver's when it arrives)
# are taken some tens of host microseconds apart, a delay that varies
# with the host's load; ptp4l sees it as path delay and as offset noise.
# Measured on the development host (two runs, 88 and 29 offsets in s2):
# path delay 23 to 34 us (60 us with tracing on), offsets after the
# first three within -43 408 .. +44 744 ns and -41 431 .. +53 964 ns,
# median |offset| 8 us.  The bound is 250 us: about five times the
# largest value measured, and 4e9 times below the 1e15 ns the clocks
# started apart.
#
# It also fails if the console shows a kernel Oops, a kernel panic or a
# timed-out TISCI message, or if QEMU logs an unimplemented access in
# one of the watched models (test_j784s4_evm.py).

import base64
import os
import re

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm


PTP_CFG = """[global]
tx_timestamp_timeout 400
"""

PTP_SCRIPT = r'''#!/bin/sh
# ptp4l master on eth0 (MCU_CPSW0) and slave on eth1 (main CPSW1), each
# with its own CPTS PHC, L2 transport, hardware time stamps, E2E delay:
# TI's SDK line "ptp4l -E -2 -H -i ethX [-s] -l 6 -m -q -f ptp.cfg" with
# ptp.cfg "tx_timestamp_timeout 400", plus our LD_PRELOAD shim hwts15.so
# (TI's 6.12.57 driver answers rx_filter 15, which linuxptp refuses) and a
# second UDS address for the second ptp4l on one machine.
# $1: seconds the slave runs [90]
RUN=${1:-90}
mkdir -p /var/run
ip link set eth0 up; ip link set eth1 up
n=0
while [ "$(cat /sys/class/net/eth0/carrier 2>/dev/null)$(cat /sys/class/net/eth1/carrier 2>/dev/null)" != 11 ] && [ $n -lt 30 ]; do
  sleep 1; n=$((n + 1))
done
echo "PTP: carrier eth0 $(cat /sys/class/net/eth0/carrier) eth1 $(cat /sys/class/net/eth1/carrier) after $n s"
P0=/dev/ptp$(ethtool -T eth0 | sed -n 's/.*PTP Hardware Clock: //p')
P1=/dev/ptp$(ethtool -T eth1 | sed -n 's/.*PTP Hardware Clock: //p')
echo "PTP: eth0 PHC $P0 ($(cat /sys/class/ptp/${P0#/dev/}/clock_name)) eth1 PHC $P1 ($(cat /sys/class/ptp/${P1#/dev/}/clock_name))"
echo "PTP: control, no shim (expected: TI's rx_filter 15 refused by linuxptp)"
ptp4l -E -2 -H -i eth1 -s -l 7 -m -q -f /ptp.cfg > /tmp/c.log 2>&1 &
C=$!
sleep 3; kill $C; wait $C 2>/dev/null
grep -E 'rx_filter|filter does not|FAULTY|failed' /tmp/c.log | sed 's/^/PTPCTL: /'
echo "PTP: step the slave's PHC away"
phc_ctl $P1 set 1000000 2>&1 | grep "set clock" | sed "s,^,PTP: ,"
echo "PTP: before: $(phc_ctl $P0 get 2>&1 | grep "clock time")"
echo "PTP: before: $(phc_ctl $P1 get 2>&1 | grep "clock time")"
LD_PRELOAD=/hwts15.so ptp4l -E -2 -H -i eth0 -l 6 -m -q -f /ptp.cfg > /tmp/m.log 2>&1 &
M=$!
sleep 2
echo "PTP: slave start"
LD_PRELOAD=/hwts15.so ptp4l -E -2 -H -i eth1 -s -l 6 -m -q -f /ptp.cfg \
    --uds_address /var/run/ptp4l-s --uds_ro_address /var/run/ptp4l-sro 2>&1 |
    sed 's/^/PTPS: /' &
sleep $RUN
S=$(pidof ptp4l)
echo "PTP: after: $(phc_ctl $P0 get 2>&1 | grep "clock time")"
echo "PTP: after: $(phc_ctl $P1 get 2>&1 | grep "clock time")"
kill $S; sleep 1
sed 's/^/PTPM: /' /tmp/m.log
dmesg | grep -i -E 'cpts|ptp|timestamp|Oops' | sed 's/^/PTPK: /' | tail -20
ethtool -S eth0 | grep -i -E 'cpts|ts_' | sed 's/^/PTPE0: /'
ethtool -S eth1 | grep -i -E 'cpts|ts_' | sed 's/^/PTPE1: /'
echo "PTPSYNC-DONE"
'''

# hwts15.so: aarch64-linux-gnu-gcc 13.3.0 build of hwts15.c (base64)
HWTS15_SO = """
f0VMRgIBAQAAAAAAAAAAAAMAtwABAAAAAAAAAAAAAABAAAAAAAAAAKgQAAAAAAAAAAAAAEAAOAAG
AEAADwAOAAEAAAAFAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAmAMAAAAAAACYAwAAAAAAAAAQ
AAAAAAAAAQAAAAYAAADwDgAAAAAAAPAeAAAAAAAA8B4AAAAAAAAYAQAAAAAAACABAAAAAAAAABAA
AAAAAAACAAAABgAAAPAOAAAAAAAA8B4AAAAAAADwHgAAAAAAAPAAAAAAAAAA8AAAAAAAAAAIAAAA
AAAAAFDldGQEAAAATAMAAAAAAABMAwAAAAAAAEwDAAAAAAAAFAAAAAAAAAAUAAAAAAAAAAQAAAAA
AAAAUeV0ZAYAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAEAAAAAAA
AABS5XRkBAAAAPAOAAAAAAAA8B4AAAAAAADwHgAAAAAAABABAAAAAAAAEAEAAAAAAAABAAAAAAAA
AAIAAAACAAAAAQAAAAYAAAAAAAAAAQAAQAIAAAAAAAAAoZ+pDwAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAHAAAAEAAAAAAAAAAAAAAAAAAAAAAAAAABAAAAEgAGAGACAAAAAAAA7AAAAAAAAAAA
aW9jdGwAX19lcnJub19sb2NhdGlvbgAAIAAAAAAAAAIEAAABAAAAAAAAAAAAAADwe7+pEAAAsBH+
R/kQ4j+RIAIf1h8gA9UfIAPVHyAD1RAAANARAkD5EAIAkSACH9b9e7up5DWRkiQABIv9AwCRnwQA
8eYDAZHkQwGR5QCAEvMLAPnjAwKq5BMCqeSHnxpfAADx5hsA+YQYQHrlfwcpBACA0uInAPnAAABU
ZAhA+QI2kdKfAADxIBBC+uABAFQAfECT4gMDqqgDgNIBAADU8wMAqgAD+LeEAAC0gAhAuR88AHGA
AQBU4AMTKvMLQPn9e8WowANf1oIIQLkFAADQQgwAUV8IAHHih58aoggAuez//xcCAADQgAGAUmEA
gFJCCEC5XwAAcQAAgRqACAC57v//F8f//5fhAwCq4gMTSwAAgBIiAAC56f//FwEbAzsQAAAAAQAA
ABT///8oAAAAEAAAAAAAAAABelIABHgeARsMHwAgAAAAGAAAAOT+///sAAAAAEEOUJ0KnglIkwhc
Ct7d0w4AQQsAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAD1/v9vAAAAAJABAAAAAAAABQAAAAAAAAAAAgAAAAAAAAYAAAAAAAAAuAEAAAAAAAAKAAAA
AAAAABgAAAAAAAAACwAAAAAAAAAYAAAAAAAAAAMAAAAAAAAA6B8AAAAAAAACAAAAAAAAABgAAAAA
AAAAFAAAAAAAAAAHAAAAAAAAABcAAAAAAAAAGAIAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAADwHgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAADACAAAAAAAA
R0NDOiAoVWJ1bnR1IDEzLjMuMC02dWJ1bnR1Mn4yNC4wNC4xKSAxMy4zLjAAAC5zaHN0cnRhYgAu
Z251Lmhhc2gALmR5bnN5bQAuZHluc3RyAC5yZWxhLnBsdAAudGV4dAAuZWhfZnJhbWVfaGRyAC5l
aF9mcmFtZQAuZHluYW1pYwAuZ290AC5nb3QucGx0AC5ic3MALmNvbW1lbnQAAAAAAAAAAAAAAAAA
AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAALAAAA
9v//bwIAAAAAAAAAkAEAAAAAAACQAQAAAAAAACQAAAAAAAAAAgAAAAAAAAAIAAAAAAAAAAAAAAAA
AAAAFQAAAAsAAAACAAAAAAAAALgBAAAAAAAAuAEAAAAAAABIAAAAAAAAAAMAAAABAAAACAAAAAAA
AAAYAAAAAAAAAB0AAAADAAAAAgAAAAAAAAAAAgAAAAAAAAACAAAAAAAAGAAAAAAAAAAAAAAAAAAA
AAEAAAAAAAAAAAAAAAAAAAAlAAAABAAAAEIAAAAAAAAAGAIAAAAAAAAYAgAAAAAAABgAAAAAAAAA
AgAAAAsAAAAIAAAAAAAAABgAAAAAAAAAKgAAAAEAAAAGAAAAAAAAADACAAAAAAAAMAIAAAAAAAAw
AAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAC8AAAABAAAABgAAAAAAAABgAgAAAAAAAGAC
AAAAAAAA7AAAAAAAAAAAAAAAAAAAABAAAAAAAAAAAAAAAAAAAAA1AAAAAQAAAAIAAAAAAAAATAMA
AAAAAABMAwAAAAAAABQAAAAAAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAQwAAAAEAAAACAAAA
AAAAAGADAAAAAAAAYAMAAAAAAAA4AAAAAAAAAAAAAAAAAAAACAAAAAAAAAAAAAAAAAAAAE0AAAAG
AAAAAwAAAAAAAADwHgAAAAAAAPAOAAAAAAAA8AAAAAAAAAADAAAAAAAAAAgAAAAAAAAAEAAAAAAA
AABWAAAAAQAAAAMAAAAAAAAA4B8AAAAAAADgDwAAAAAAAAgAAAAAAAAAAAAAAAAAAAAIAAAAAAAA
AAgAAAAAAAAAWwAAAAEAAAADAAAAAAAAAOgfAAAAAAAA6A8AAAAAAAAgAAAAAAAAAAAAAAAAAAAA
CAAAAAAAAAAIAAAAAAAAAGQAAAAIAAAAAwAAAAAAAAAIIAAAAAAAAAgQAAAAAAAACAAAAAAAAAAA
AAAAAAAAAAQAAAAAAAAAAAAAAAAAAABpAAAAAQAAADAAAAAAAAAAAAAAAAAAAAAIEAAAAAAAAC0A
AAAAAAAAAAAAAAAAAAABAAAAAAAAAAEAAAAAAAAAAQAAAAMAAAAAAAAAAAAAAAAAAAAAAAAANRAA
AAAAAAByAAAAAAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAAAAAAA==
"""


class J784s4EvmPtp(LinuxKernelTest):

    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    KERNEL = evm.J784s4EvmMachine.KERNEL
    DTB = evm.J784s4EvmMachine.DTB
    BUSYBOX = evm.J784s4EvmMachine.BUSYBOX
    PROGS = ['usr/sbin/ptp4l', 'usr/sbin/phc_ctl', 'usr/sbin/ethtool']
    LIBS = dict(evm.J784s4EvmMachine.LIBS)
    LIBS['libmnl.so.0'] = 'usr/lib/libmnl.so.0.2.0'
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE

    MAC0 = '02:00:00:00:00:10'
    MAC1 = '02:00:00:00:00:11'

    RUN_SECONDS = 60            # the slave's run, guest time
    S2_LIMIT = 30               # slave start to s2, guest seconds
    OFFSET_BOUND = 250000       # ns, see the head comment

    PANIC = 'Kernel panic - not syncing'
    PROMPT = '~ # '
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE

    read_members = evm.J784s4EvmMachine.read_members
    check_console_clean = evm.J784s4EvmMachine.check_console_clean

    def make_initramfs(self, files):
        progs = [self.BUSYBOX] + self.PROGS
        for path in progs:
            interp, needs = evm.elf_needs(files[path])
            if interp not in ('/usr/lib/ld-linux-aarch64.so.1',
                              '/lib/ld-linux-aarch64.so.1'):
                self.fail(f'unexpected interpreter {interp} of {path}')
            for lib in needs:
                if lib not in self.LIBS:
                    self.fail(f'library {lib} is needed but not packed')

        cpio = evm.NewcArchive()
        for d in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'etc',
                  'var/run'):
            cpio.dir(d)
        cpio.chardev('dev/console', 5, 1)
        cpio.chardev('dev/null', 1, 3, 0o666)
        cpio.symlink('bin', 'usr/bin')
        cpio.symlink('lib', 'usr/lib')
        for path in progs:
            cpio.file(path, files[path])
        cpio.symlink('usr/bin/busybox', 'busybox.nosuid')
        for soname, path in self.LIBS.items():
            cpio.file(path, files[path])
            if os.path.basename(path) != soname:
                cpio.symlink(os.path.join(os.path.dirname(path), soname),
                             os.path.basename(path))
        cpio.file('hwts15.so', base64.b64decode(HWTS15_SO))
        cpio.file('ptp.cfg', PTP_CFG.encode(), 0o644)
        cpio.file('ptp-sync.sh', PTP_SCRIPT.encode())
        cpio.file('init', evm.INIT.encode())
        return cpio.finish()

    @skipBigDataTest()
    def test_ptp4l_sync(self):
        self.require_accelerator('tcg')
        self.require_netdev('hubport')
        self.set_machine('j784s4-evm')

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX] +
                                  self.PROGS + list(self.LIBS.values()))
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
                         '-nic', 'hubport,hubid=0,id=n0,model=ti-k3-cpsw,'
                         f'mac={self.MAC0}',
                         '-nic', 'hubport,hubid=0,id=n1,model=ti-k3-cpsw,'
                         f'mac={self.MAC1}',
                         *evm.qemu_log_args(self, 'ptp'))
        self.vm.launch()

        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        exec_command_and_wait_for_pattern(
            self, f'sh /ptp-sync.sh {self.RUN_SECONDS}', 'PTPSYNC-DONE',
            self.PANIC)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC)

        with open(self.console_log_name, encoding='utf-8',
                  errors='replace') as f:
            console = f.read()
        ptp = [line for line in console.splitlines() if 'PTP' in line]
        for line in ptp:
            self.log.info('%s', line.rstrip())

        # the control: TI's driver answer, refused by linuxptp
        self.assertRegex(console, r'PTPCTL: .*rx_filter 15 not 12 or 9')
        self.assertRegex(console, r'PTPCTL: .*The current filter does not '
                         'match the required')

        # no fault and no missing time stamp, on either side
        for bad in ('FAULTY', 'timed out while polling for tx timestamp',
                    'does not match the required', 'SIOCSHWTSTAMP failed',
                    'received DELAY_REQ without timestamp',
                    'received SYNC without timestamp'):
            hits = [line for line in ptp
                    if bad in line and 'PTPCTL:' not in line]
            self.assertEqual(hits, [], f'ptp4l: {bad}')
        self.assertRegex(console, r'PTPM: .*assuming the grand master role')
        self.assertRegex(console, r'PTPS: .*UNCALIBRATED to SLAVE on '
                         'MASTER_CLOCK_SELECTED')

        start = re.search(r'PTPS: ptp4l\[([0-9.]+)\]: selected /dev/ptp',
                          console)
        self.assertIsNotNone(start, 'the slave did not start')
        offsets = [(float(m.group(1)), int(m.group(2)), m.group(3),
                    int(m.group(4)))
                   for m in re.finditer(
                       r'PTPS: ptp4l\[([0-9.]+)\]: master offset +(-?\d+) '
                       r'(s\d) freq +[-+]\d+ path delay +(-?\d+)', console)]
        self.assertGreater(len(offsets), 20, 'too few offset lines')
        self.assertGreater(abs(offsets[0][1]), 10 ** 14,
                           'the first offset does not show the step')
        locked = [o for o in offsets if o[2] == 's2']
        self.assertGreater(len(locked), 10, 'the slave did not reach s2')
        to_s2 = locked[0][0] - float(start.group(1))
        self.log.info('slave start to s2: %.1f s (guest)', to_s2)
        self.assertLess(to_s2, self.S2_LIMIT)
        last = offsets[-10:]
        self.assertEqual([o[2] for o in last], ['s2'] * 10,
                         'the slave left s2')
        values = [o[1] for o in last]
        self.log.info('last 10 offsets (ns): %s; path delays (ns): %s',
                      values, [o[3] for o in last])
        self.assertLessEqual(max(abs(v) for v in values), self.OFFSET_BOUND,
                             f'last 10 offsets {values}')

        self.check_console_clean()
        self.vm.shutdown()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
