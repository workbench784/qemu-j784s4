#!/usr/bin/env python3
#
# Functional test of CPSW9G (main_cpsw0, the J784S4's 8-port switch)
# with TI's own, unmodified Linux, TI's EVM dtb and TI's unmodified
# quad-port overlay k3-j784s4-evm-quad-port-eth-exp1.dtbo (applied by
# the machine's dtbo= property): ports 5-8, four QSGMII ports with a
# VSC8514 PHY each, are eth1-eth4 in Linux (eth0 MCU_CPSW0, eth5 CPSW1).
#
# Kernel, dtb, overlay, BusyBox, iproute2's ip, bridge and devlink with
# their libraries, and bridge.ko with its dependencies come from TI's
# Processor SDK Linux 11.02.02.05 root file system tarball, read as in
# test_j784s4_evm.py; nothing from it runs on the host.
#
# Each of ports 5-8 is a "-netdev dgram" over a pair of unix sockets in
# a fresh directory under /tmp to one raw-frame peer on the PC,
# j784s4_cpsw9g_peer.py beside this file (run with python3 -I), which
# answers ARP and ICMP echo and sends and records marked frames per
# port.  No network change on the PC; the other NICs are user
# networking with restrict=on.
#
# Checks, in order:
#  1. mac-only mode: eth1-eth4 link up, ping per port, a broadcast from
#     the peer on one port reaches no other port;
#  2. switch mode (devlink switch_mode, a bridge br0 of eth1-eth4):
#     ping each peer port through br0; (i) a broadcast from each port
#     reaches the three others; (ii) unknown unicast floods, then after
#     learning reaches only its port; (iii) a learned address ages out
#     (Linux's ALE ageout is a fixed 30 s, so after 70 s quiet it
#     floods again); (iv) STP state listening (the ALE's BLOCK) on a
#     port stops frames to and from it, learning (LEARN) stops them
#     but learns the source; (v) vlan_filtering with an untagged and a tagged
#     member and a non-member: egress tagging per port;
#  3. link cycling: QMP set_link off/on on each port and ip link
#     down/up; dmesg must show no teardown error or timeout, and
#     forwarding and ping still work.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm

PEER = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                    'j784s4_cpsw9g_peer.py')
NPORTS = 4                      # eth1-eth4, CPSW9G ports 5-8
SETTLE = 1.5                    # seconds for a frame to cross QEMU


class J784s4EvmCpsw9g(LinuxKernelTest):

    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    KERNEL = evm.J784s4EvmMachine.KERNEL
    DTB = evm.J784s4EvmMachine.DTB
    DTBO = 'boot/dtb/ti/k3-j784s4-evm-quad-port-eth-exp1.dtbo'
    BUSYBOX = evm.J784s4EvmMachine.BUSYBOX
    BUSYBOX_SUID = 'usr/bin/busybox.suid'
    IP = 'usr/sbin/ip.iproute2'
    BRIDGE = 'usr/sbin/bridge'
    DEVLINK = 'usr/sbin/devlink'
    LIBS = dict(evm.J784s4EvmMachine.LIBS, **{
        'libmnl.so.0': 'usr/lib/libmnl.so.0.2.0',
        'libcap.so.2': 'usr/lib/libcap.so.2.69',
        'libelf.so.1': 'usr/lib/libelf-0.191.so',
        'libz.so.1': 'usr/lib/libz.so.1.3.1',
    })
    # bridge.ko and its dependencies in modules.dep order
    MODDIR = 'usr/lib/modules/' + evm.J784s4EvmMachine.KVER + '/kernel/net/'
    MODULES = [MODDIR + 'llc/llc.ko', MODDIR + '802/stp.ko',
               MODDIR + 'ipv6/ipv6.ko', MODDIR + 'bridge/bridge.ko']
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE
    DEVLINK_DEV = 'platform/c000000.ethernet'

    PANIC = 'Kernel panic - not syncing'
    PROMPT = '~ # '
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE

    read_members = evm.J784s4EvmMachine.read_members
    check_console_clean = evm.J784s4EvmMachine.check_console_clean

    def make_initramfs(self, files):
        progs = [self.BUSYBOX, self.BUSYBOX_SUID, self.IP, self.BRIDGE,
                 self.DEVLINK]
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
        for path in progs + self.MODULES:
            cpio.file(path, files[path])
        cpio.symlink('usr/bin/busybox', 'busybox.nosuid')
        for soname, path in self.LIBS.items():
            cpio.file(path, files[path])
            if os.path.basename(path) != soname:
                cpio.symlink(os.path.join(os.path.dirname(path), soname),
                             os.path.basename(path))
        cpio.file('init', evm.INIT.encode())
        return cpio.finish()

    def run_cmd(self, command, expect):
        '''Type a command and wait for its marker, then the prompt.'''
        out = exec_command_and_wait_for_pattern(self, command, expect,
                                                self.PANIC)
        wait_for_console_pattern(self, self.PROMPT, self.PANIC)
        return out

    def query(self, expr):
        '''Run a shell command line and return its output (one line,
        newlines made blanks), found between markers that the echo of
        the command line cannot match.'''
        self.nquery += 1
        n = self.nquery
        out = self.run_cmd(f'echo "Q$(({n}+0))=[$({expr} 2>&1 | '
                           f'tr "\\n" " ")]Q$(({n}+0))/"', f']Q{n}/')
        m = re.search(rf'Q{n}=\[(.*)\]Q{n}/', out.decode(errors='replace'),
                      re.DOTALL)
        if not m:
            self.fail(f'no answer to {expr}')
        return m.group(1).strip()

    def dmesg_count(self, pattern):
        '''Lines of the kernel log matching PATTERN (grep -c).'''
        return int(self.query(f'dmesg | grep -c "{pattern}"') or 0)

    def wait_dmesg(self, pattern, before, what, timeout=60):
        '''Wait until the kernel log holds more than BEFORE lines
        matching PATTERN.  Kernel messages are kept off the console after
        boot (dmesg -n 1): one printed inside a query's answer broke its
        markers, so events are read here.'''
        timeout = int(evm.scaled(timeout))
        got = int(self.query(
            f'n=0; while [ "$(dmesg | grep -c "{pattern}")" -le {before} ] '
            f'&& [ $n -lt {timeout} ]; do sleep 1; n=$((n+1)); done; '
            f'dmesg | grep -c "{pattern}"') or 0)
        if got <= before:
            self.fail(f'{what}: no "{pattern}" in dmesg in {timeout} s')

    def link_event(self, action, port, state, what):
        '''Run ACTION (a shell command or a callable) and wait for
        "eth<PORT>: Link is <STATE>" in the kernel log.'''
        pattern = f'eth{port}: Link is {state}'
        before = self.dmesg_count(pattern)
        if callable(action):
            action()
        else:
            self.sh(action)
        self.wait_dmesg(pattern, before, what)

    def check_dmesg_clean(self):
        '''The console check, on the kernel log: after boot the console
        no longer shows kernel messages.'''
        self.check_console_clean()
        # Bracketed letters, so the echoed command line itself never
        # matches BAD_CONSOLE in a later check_console_clean().
        bad = self.query('dmesg | grep -E "[O]ops|[K]ernel panic|'
                         'ti-sc[i] .*(timed ?out|Mbox time[d]out)"')
        if bad:
            self.fail(f'bad kernel log line(s): {bad[:400]}')

    def sh(self, cmds):
        '''Run shell commands; fail unless every one succeeds.'''
        got = self.query(f'{{ {cmds}; }} && echo SH-OK')
        if not got.endswith('SH-OK'):
            self.fail(f'{cmds}: {got}')
        return got

    def peer(self, line):
        self.peer_proc.stdin.write(line + '\n')
        self.peer_proc.stdin.flush()
        answer = self.peer_proc.stdout.readline()
        if not answer:
            self.fail('the raw-frame peer is gone')
        return json.loads(answer)

    def frames(self, port, dst, src, vid, what):
        '''Send a marked frame from the peer's PORT and return
        {port: vid} of where the peer saw it come out.'''
        self.nmark += 1
        marker = f'{what}-{self.nmark}'
        if ' ' in marker:
            self.fail(f'marker {marker!r}: the peer splits on blanks')
        sent = self.peer(f'send {port} {dst} {src} {vid} {marker}')
        if sent != {'sent': port}:
            self.fail(f'{what}: the peer answered {sent}')
        time.sleep(SETTLE)
        got = {}
        for p, _, _, v, m in self.peer('seen')['seen']:
            if m == marker:
                if p in got:
                    self.fail(f'{what}: seen twice on port {p}')
                got[p] = v
        self.log.info('%s: from port %s dst %s vid %s -> %s', what, port,
                      dst, vid, got or 'nowhere')
        return got

    def expect(self, port, dst, src, vid, want, what):
        '''Like frames(), and note a mismatch with WANT; the test fails
        at its end with every mismatch, so one run shows them all.'''
        got = self.frames(port, dst, src, vid, what)
        if got != want:
            self.log.error('%s: want %s, got %s', what, want, got)
            self.problems.append(f'{what}: want {want}, got {got}')

    def ping(self, addr):
        got = self.query(f'busybox.suid ping -q -c 3 -W 2 {addr}')
        self.assertIn('3 packets transmitted, 3 packets received', got,
                      f'ping {addr}')

    def tearDown(self):
        proc = getattr(self, 'peer_proc', None)
        if proc:
            try:
                proc.stdin.write('quit\n')
                proc.stdin.flush()
            except OSError:
                pass
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        super().tearDown()
        if getattr(self, 'sockdir', None):
            shutil.rmtree(self.sockdir, ignore_errors=True)

    @skipBigDataTest()
    def test_cpsw9g_switch(self):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine('j784s4-evm')
        self.nquery = 0
        self.nmark = 0
        self.problems = []
        start = time.monotonic()

        files = self.read_members([self.KERNEL, self.DTB, self.DTBO,
                                   self.BUSYBOX, self.BUSYBOX_SUID, self.IP,
                                   self.BRIDGE, self.DEVLINK] +
                                  list(self.LIBS.values()) + self.MODULES)
        paths = {}
        for name, member, data in (
                ('kernel', 'Image', files[self.KERNEL]),
                ('dtb', 'k3-j784s4-evm.dtb', files[self.DTB]),
                ('dtbo', 'quad-port-eth-exp1.dtbo', files[self.DTBO]),
                ('initrd', 'initramfs.cpio', self.make_initramfs(files))):
            paths[name] = self.scratch_file(member)
            with open(paths[name], 'wb') as f:
                f.write(data)

        # unix socket paths must be short: a fresh directory in /tmp
        self.sockdir = tempfile.mkdtemp(prefix='cpsw9g-', dir='/tmp')
        self.peer_proc = subprocess.Popen(
            [sys.executable, '-I', PEER, self.sockdir, str(NPORTS)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.assertIn('ready', json.loads(self.peer_proc.stdout.readline()))

        macs = {i: f'02:11:22:33:55:{i:02x}' for i in range(1, NPORTS + 1)}
        nics = ['-nic', 'user,id=n0,model=ti-k3-cpsw,restrict=on,'
                'mac=02:11:22:33:44:01',
                '-nic', 'user,id=n1,model=ti-k3-cpsw,restrict=on,'
                'net=10.0.3.0/24,mac=02:11:22:33:44:02']
        for n in range(1, 5):          # CPSW9G ports 1-4, off in the dtb
            nics += ['-nic', f'user,id=u{n},model=ti-k3-cpsw,restrict=on,'
                     f'net=10.0.{10 + n}.0/24']
        # -net nic entries are bound after all -nic ones: CPSW9G 5-8
        for i in range(1, NPORTS + 1):
            d = self.sockdir
            nics += ['-netdev', f'dgram,id=p{i},local.type=unix,'
                     f'local.path={d}/qemu{i},remote.type=unix,'
                     f'remote.path={d}/peer{i}',
                     '-net', f'nic,netdev=p{i},model=ti-k3-cpsw,'
                     f'macaddr={macs[i]}']

        self.vm.set_console()
        self.vm.add_args('-m', '2G',
                         '-machine', f'dtbo={paths["dtbo"]}',
                         '-kernel', paths['kernel'],
                         '-dtb', paths['dtb'],
                         '-initrd', paths['initrd'],
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init',
                         *nics, *evm.qemu_log_args(self, 'cpsw9g'),
                         '-trace', 'ti_k3_cpsw_drop',
                         '-trace', 'ti_k3_cpsw_rx')
        self.vm.launch()

        self.wait_for_console_pattern(
            'am65-cpsw-nuss c000000.ethernet: initializing am65 cpsw nuss')
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.run_cmd('dmesg -n 1; echo "LVL$((0+1))"', 'LVL1')
        got = self.query('cat ' + ' '.join(
            f'/sys/class/net/eth{i}/address' for i in range(1, NPORTS + 1)))
        self.assertEqual(got, ' '.join(macs.values()))
        self.log.info('PHYs: %s', self.query(
            'dmesg | grep -i "vsc8514\\|c000f00.mdio"'))
        self.log.info('boot to prompt: %.0f s', time.monotonic() - start)

        # 1. mac-only mode
        for i in range(1, NPORTS + 1):
            self.link_event(f'ip link set eth{i} up', i, 'Up', f'eth{i} up')
        for i in range(1, NPORTS + 1):
            self.sh(f'ip addr add 192.168.{10 + i}.1/24 dev eth{i}')
        for i in range(1, NPORTS + 1):
            self.ping(f'192.168.{10 + i}.2')
        stats = self.peer('stats')
        self.log.info('peer after mac-only ping: %s', stats)
        for i in range(1, NPORTS + 1):
            self.assertEqual(stats['answered'][str(i)]['icmp'], 3,
                             f'echo requests on port {i}')
        rx0 = self.query('cat /sys/class/net/eth1/statistics/rx_packets')
        self.expect(1, 'ff:ff:ff:ff:ff:ff', '02:bb:00:00:00:01', '-', {},
                    'mac-only-bcast')
        rx1 = self.query('cat /sys/class/net/eth1/statistics/rx_packets')
        if int(rx1) <= int(rx0):
            self.problems.append(f'mac-only broadcast: eth1 rx_packets '
                                 f'{rx0} -> {rx1}')
        self.check_dmesg_clean()
        self.log.info('mac-only done: %.0f s', time.monotonic() - start)

        # 2. switch mode and a bridge
        self.sh('; '.join(f'ip addr flush dev eth{i}; ip link set eth{i} '
                          'down' for i in range(1, NPORTS + 1)))
        self.log.info('devlink: %s', self.query('/usr/sbin/devlink dev'))
        self.sh(f'/usr/sbin/devlink dev param set {self.DEVLINK_DEV} '
                'name switch_mode value true cmode runtime')
        self.log.info('switch_mode: %s', self.query(
            f'/usr/sbin/devlink dev param show {self.DEVLINK_DEV} '
            'name switch_mode'))
        self.sh(' && '.join('insmod /' + m for m in self.MODULES))
        # TI's order: ports up, then into the bridge.  The first port up
        # opens the CPSW, whose cpsw_ale_start() sets ALE_CLEAR: a VLAN
        # membership the bridge gave a port enslaved before that is gone.
        for i in range(1, NPORTS + 1):
            self.link_event(f'ip link set eth{i} up', i, 'Up', f'eth{i} up')
        self.sh('/usr/sbin/ip.iproute2 link add br0 type bridge')
        self.sh('; '.join(f'/usr/sbin/ip.iproute2 link set eth{i} master br0'
                          for i in range(1, NPORTS + 1)))
        self.sh('ip link set br0 up && ip addr add 192.168.20.1/24 dev br0')
        self.run_cmd('n=0; while [ $n -lt 30 ] && [ "$(/usr/sbin/bridge '
                     'link | grep -c "state forwarding")" != 4 ]; do '
                     'sleep 1; n=$((n+1)); done; echo "FWD$((2+2))"', 'FWD4')
        self.log.info('bridge link: %s', self.query('/usr/sbin/bridge link'))
        for i in range(1, NPORTS + 1):
            self.ping(f'192.168.20.{10 + i}')
        ports = set(range(1, NPORTS + 1))

        # (i) broadcast from each port reaches the others, untagged
        for a in sorted(ports):
            self.expect(a, 'ff:ff:ff:ff:ff:ff', f'02:bb:00:00:00:0{a}', '-',
                        {p: None for p in ports - {a}}, f'bcast-{a}')

        # (ii) unknown unicast floods; learned unicast reaches its port
        c1, c2 = '02:cc:00:00:00:01', '02:cc:00:00:00:02'
        self.expect(1, c2, c1, '-', {2: None, 3: None, 4: None},
                    'unknown-ucast')
        self.expect(2, c1, c2, '-', {1: None}, 'learned-ucast-2to1')
        self.expect(1, c2, c1, '-', {2: None}, 'learned-ucast-1to2')

        # (iii) ageing: Linux's ALE ageout is 30 s (fixed)
        self.log.info('fdb before ageing: %s',
                      self.query('/usr/sbin/bridge fdb show br br0'))
        # c1 -> c2 touches only c1: probe every 5 s until it floods;
        # an entry goes in one to two ageing periods (30 s each)
        learned_at = time.monotonic()
        while True:
            time.sleep(5)
            got = self.frames(1, c2, c1, '-', 'ageing-probe')
            waited = time.monotonic() - learned_at
            if got != {2: None}:
                break
            if waited > 120:
                self.fail('the learned address did not age out in 120 s')
        self.log.info('aged out after %.0f s (Linux ageout 30 s)', waited)
        if got != {2: None, 3: None, 4: None} or waited < 25:
            self.problems.append(f'ageing: after {waited:.0f} s {got}')

        # (iv) STP states.  With the bridge's STP off, Linux turns a
        # port set to blocking (4) to forwarding at once
        # (br_port_state_selection()), but listening (1) and learning
        # (2) stay; am65-cpsw-switchdev gives the ALE BLOCK for
        # listening and LEARN for learning.
        self.sh('/usr/sbin/bridge link set dev eth3 state 1')
        self.log.info('bridge link: %s', self.query('/usr/sbin/bridge link'))
        self.expect(1, 'ff:ff:ff:ff:ff:ff', '02:bb:00:00:00:01', '-',
                    {2: None, 4: None}, 'bcast-eth3-listening')
        self.expect(3, 'ff:ff:ff:ff:ff:ff', '02:bb:00:00:00:03', '-',
                    {}, 'bcast-from-eth3-listening')
        c3 = '02:cc:00:00:00:03'
        self.sh('/usr/sbin/bridge link set dev eth3 state 2')
        self.expect(3, 'ff:ff:ff:ff:ff:ff', c3, '-', {},
                    'bcast-from-eth3-learning')
        self.expect(1, c3, c1, '-', {}, 'ucast-to-eth3-learning')
        self.sh('/usr/sbin/bridge link set dev eth3 state 3')
        self.expect(1, c3, c1, '-', {3: None}, 'ucast-learned-in-learning')
        self.expect(1, 'ff:ff:ff:ff:ff:ff', '02:bb:00:00:00:01', '-',
                    {2: None, 3: None, 4: None}, 'bcast-eth3-forwarding')

        # (v) VLANs: eth1 pvid 10 untagged, eth2 tagged, eth3 untagged,
        # eth4 not a member of 10
        self.sh('/usr/sbin/ip.iproute2 link set br0 type bridge vlan_filtering 1 && '
                '/usr/sbin/bridge vlan add vid 10 dev eth1 pvid untagged && '
                '/usr/sbin/bridge vlan add vid 10 dev eth2 && '
                '/usr/sbin/bridge vlan add vid 10 dev eth3 untagged')
        self.log.info('bridge vlan: %s', self.query('/usr/sbin/bridge vlan'))
        # unknown unicast in VLAN 10 floods to its members: eth1 and
        # eth3 untagged, not eth4; then the learned address gets it
        # tagged on eth2 only.  (Linux gives external ports no
        # unregistered-multicast mask in a bridge VLAN and adds no
        # broadcast entry for it, am65_cpsw_port_vlan_add(), so a
        # broadcast in VLAN 10 is only logged.)
        d1, d2 = '02:dd:00:00:00:01', '02:dd:00:00:00:02'
        self.expect(2, d1, d2, '10', {1: None, 3: None},
                    'vlan10-tagged-in-unknown')
        self.expect(1, d2, d1, '-', {2: 10}, 'vlan10-untagged-in-learned')
        self.expect(2, d1, d2, '10', {1: None}, 'vlan10-tagged-in-learned')
        self.frames(1, 'ff:ff:ff:ff:ff:ff', d1, '-', 'vlan10-bcast')
        self.expect(4, 'ff:ff:ff:ff:ff:ff', '02:bb:00:00:00:04', '-',
                    {1: None, 2: None, 3: None}, 'vlan1-untagged-in')
        self.sh('/usr/sbin/bridge vlan add vid 1 dev eth1 pvid untagged && '
                'for i in 1 2 3; do /usr/sbin/bridge vlan del vid 10 '
                'dev eth$i; done && '
                '/usr/sbin/ip.iproute2 link set br0 type bridge vlan_filtering 0')
        self.check_dmesg_clean()
        self.log.info('switching done: %.0f s', time.monotonic() - start)

        # 3. link cycling
        self.run_cmd('dmesg -c > /dev/null; echo "CLR$((1+1))"', 'CLR2')
        for i in range(1, NPORTS + 1):
            self.link_event(lambda: self.vm.cmd('set_link', name=f'p{i}',
                                                up=False),
                            i, 'Down', f'set_link p{i} off')
            self.link_event(lambda: self.vm.cmd('set_link', name=f'p{i}',
                                                up=True),
                            i, 'Up', f'set_link p{i} on')
        self.run_cmd('j=0; while [ $j -lt 5 ]; do for i in 1 2 3 4; do '
                     'ip link set eth$i down; ip link set eth$i up; done; '
                     'sleep 2; j=$((j+1)); done; echo "CYC$((2+3))"', 'CYC5')
        self.run_cmd('n=0; while [ $n -lt 30 ] && [ "$(/usr/sbin/bridge '
                     'link | grep -c "state forwarding")" != 4 ]; do '
                     'sleep 1; n=$((n+1)); done; echo "FWD$((2+2))"', 'FWD4')
        self.log.info('link ups while cycling: %s',
                      self.query('dmesg | grep -c "Link is Up"'))
        bad = self.query('dmesg | grep -i -E "timeout|tdown|teardown"')
        self.assertEqual(bad, '', 'dmesg after link cycling')
        for a in sorted(ports):
            self.expect(a, 'ff:ff:ff:ff:ff:ff', f'02:bb:00:00:00:0{a}', '-',
                        {p: None for p in ports - {a}}, f'bcast-after-{a}')
        for i in range(1, NPORTS + 1):
            self.ping(f'192.168.20.{10 + i}')

        self.log.info('peer: %s', self.peer('stats'))
        self.log.info('interfaces: %s', self.query('cat /proc/net/dev'))
        self.check_dmesg_clean()
        self.vm.shutdown()
        evm.check_qemu_log(self)
        for path in self.qemu_logs:
            with open(path, encoding='utf-8', errors='replace') as f:
                lines = [l.rstrip() for l in f
                         if re.search(r'main_cpsw0|vsc8514|serdes|wiz|'
                                      r'tca6424', l, re.IGNORECASE)]
            self.log.info('CPSW9G/board lines in the QEMU log: %d', len(lines))
            for line in sorted(set(lines))[:40]:
                self.log.info('  %s', line)
        self.log.info('total: %.0f s', time.monotonic() - start)
        self.assertEqual(self.problems, [], 'frame checks')


if __name__ == '__main__':
    LinuxKernelTest.main()
