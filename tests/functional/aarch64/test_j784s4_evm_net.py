#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test that moves real traffic through both CPSW2G Ethernet
# ports of the j784s4-evm machine with TI's own, unmodified Linux.
#
# The kernel, the EVM device tree, BusyBox and the C library come from
# TI's Processor SDK Linux 11.02.02.05 root file system tarball, read
# as in test_j784s4_evm.py (whose asset, cpio writer and ELF reader are
# shared by import); busybox.suid is packed too, for its ping.  Nothing
# from the tarball is run on the host.
#
# The machine gets two "-nic user" (QEMU's user networking, slirp):
# n0 is ethernet0 (MCU_CPSW0, eth0 in Linux), n1 is ethernet1 (main
# CPSW1, eth1), each with a fixed MAC.  Every host socket is on
# 127.0.0.1 and every port is picked free at run time; hostfwd forwards
# two TCP ports and a UDP port of eth0 and a TCP port of eth1 into the
# guest.  The test checks that both CPSWs probe (their "set new
# flow-id-base" lines), that a DP83867 binds on both MDIO buses and
# that eth0 and eth1 carry the MACs given; brings both up and waits for
# "Link is Up"; runs udhcpc on each with a small script of its own
# (the SDK's calls /usr/sbin/ip, not packed), which must set 10.0.2.15
# and 10.0.3.15; pings both slirp gateways; then:
#
#  - TCP, the guest connecting: a host HTTP server thread serves
#    random blobs, which the guest fetches by wget through 10.0.2.2
#    (16 MiB) and 10.0.3.2 (4 MiB), and a host listener takes the
#    guest's uploads by BusyBox nc; the SHA-256 must match each time;
#  - TCP, the host connecting through hostfwd: the test sends a 4 MiB
#    blob to a tcpsvd in the guest, which stores it and answers with
#    its sha256sum, on eth0 and eth1, and fetches the 16 MiB file back
#    from a tcpsvd on eth0;
#  - UDP both ways: the test sends datagrams of many sizes to a udpsvd
#    in the guest, whose cat echoes each one back (BusyBox's tee would
#    not do: it writes byte by byte); the guest's UDP counters in
#    /proc/net/snmp must have grown by as many datagrams each way;
#  - link cycling: "ip link set eth0 down/up" twenty times; dmesg must show
#    no teardown error or timeout, and traffic must still flow; then
#    "ip link set eth1 down/up" six times (main CPSW1), checked the same
#    way, with a wget and a push on eth1 after;
#  - QMP set_link n0 off and on: Linux must see the carrier go (and its
#    "Link is Down") and come back, and traffic must flow again.
#
# The throughput of each transfer is logged (not asserted).  It fails
# if the console shows a kernel Oops, a kernel panic or a timed-out
# TISCI message, or if QEMU logs an unimplemented access in one of the
# watched models (WATCHED_UNIMP) not listed in test_j784s4_evm.py's
# UNIMP_ALLOWED (QEMU runs with -d unimp,guest_errors -D, the file in the
# test's output dir); the QEMU source commit tested is logged.

import hashlib
import http.server
import os
import re
import socket
import threading
import time

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern
from qemu_test.ports import Ports

import test_j784s4_evm as evm


# udhcpc's script: BusyBox applets only
UDHCPC_SCRIPT = """#!/bin/sh
case "$1" in
deconfig)
    ip -4 addr flush dev "$interface"
    ip link set "$interface" up ;;
bound|renew)
    ip -4 addr flush dev "$interface"
    ip addr add "$ip/${mask:-24}" dev "$interface"
    if [ -n "$router" ] && [ "$interface" = eth0 ]; then
        ip route add default via ${router%% *} dev "$interface"
    fi
    echo "udhcpc-script: $interface $ip/$mask" ;;
esac
exit 0
"""


class BlobHandler(http.server.BaseHTTPRequestHandler):
    '''Serves the server's blobs by name, from memory.'''

    def do_GET(self):
        blob = self.server.blobs.get(self.path.lstrip('/'))
        if blob is None:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header('Content-Type', 'application/octet-stream')
        self.send_header('Content-Length', str(len(blob)))
        self.end_headers()
        self.wfile.write(blob)

    def log_message(self, format, *args):     # pylint: disable=W0622
        self.server.log.debug('http: ' + format, *args)


class J784s4EvmNet(LinuxKernelTest):

    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    KERNEL = evm.J784s4EvmMachine.KERNEL
    DTB = evm.J784s4EvmMachine.DTB
    BUSYBOX = evm.J784s4EvmMachine.BUSYBOX
    BUSYBOX_SUID = 'usr/bin/busybox.suid'
    # more of the root's programs to pack (a subclass's, e.g. devmem2)
    EXTRA_PROGS = ()
    LIBS = evm.J784s4EvmMachine.LIBS
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE

    MAC0 = '02:11:22:33:44:01'
    MAC1 = '02:11:22:33:44:02'

    PANIC = 'Kernel panic - not syncing'
    PROMPT = '~ # '
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE

    read_members = evm.J784s4EvmMachine.read_members
    check_console_clean = evm.J784s4EvmMachine.check_console_clean

    def make_initramfs(self, files):
        progs = [self.BUSYBOX, self.BUSYBOX_SUID] + list(self.EXTRA_PROGS)
        for path in progs:
            interp, needs = evm.elf_needs(files[path])
            if interp not in ('/usr/lib/ld-linux-aarch64.so.1',
                              '/lib/ld-linux-aarch64.so.1'):
                self.fail(f'unexpected interpreter {interp} of {path}')
            for lib in needs:
                if lib not in self.LIBS:
                    self.fail(f'library {lib} is needed but not packed')

        cpio = evm.NewcArchive()
        for d in ('dev', 'proc', 'sys', 'tmp', 'run', 'root', 'etc'):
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
        cpio.file('etc/udhcpc.script', UDHCPC_SCRIPT.encode())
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
        the command line cannot match (the console wait returns as soon
        as its pattern is seen, even mid-line).'''
        self.nquery += 1
        n = self.nquery
        out = self.run_cmd(f'echo "Q$(({n}+0))=[$({expr} 2>&1 | '
                           f'tr "\\n" " ")]Q$(({n}+0))/"', f']Q{n}/')
        m = re.search(rf'Q{n}=\[(.*)\]Q{n}/', out.decode(errors='replace'),
                      re.DOTALL)
        if not m:
            self.fail(f'no answer to {expr}')
        return m.group(1).strip()

    def rate(self, what, nbytes, seconds):
        self.log.info('%s: %d bytes in %.2f s, %.2f MB/s', what, nbytes,
                      seconds, nbytes / seconds / 1e6)

    def start_http(self):
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0),
                                                 BlobHandler)
        server.daemon_threads = True
        server.blobs = {}
        server.log = self.log
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server

    def wget(self, server, name, gateway, keep=False):
        '''The guest fetches a blob from the host by HTTP through a
        slirp gateway; its SHA-256 must match.'''
        blob = server.blobs[name]
        port = server.server_address[1]
        start = time.monotonic()
        got = self.query(f'wget -q -O /tmp/{name} http://{gateway}:{port}/'
                         f'{name} && sha256sum /tmp/{name}')
        elapsed = time.monotonic() - start
        self.assertEqual(got.split()[0] if got else '',
                         hashlib.sha256(blob).hexdigest(),
                         f'wget of {name} via {gateway}: {got}')
        if not keep:
            self.run_cmd(f'rm /tmp/{name}; echo "RM$((1+1))"', 'RM2')
        self.rate(f'TCP host->guest, wget {name} via {gateway}', len(blob),
                  elapsed)

    def upload(self, gateway, name, blob):
        '''The guest sends /tmp/<name> (a copy of blob) to a host
        listener by nc; the listener answers with the SHA-256 of what
        it received.'''
        got = []
        with socket.create_server(('127.0.0.1', 0)) as lsock:
            lsock.settimeout(evm.scaled(300))
            port = lsock.getsockname()[1]

            def serve():
                conn, _ = lsock.accept()
                with conn:
                    conn.settimeout(evm.scaled(300))
                    data = bytearray()
                    while True:
                        chunk = conn.recv(65536)
                        if not chunk:
                            break
                        data += chunk
                    got.append(bytes(data))
                    conn.sendall(hashlib.sha256(data).hexdigest().encode())

            thread = threading.Thread(target=serve, daemon=True)
            thread.start()
            start = time.monotonic()
            answer = self.query(f'nc {gateway} {port} < /tmp/{name}')
            elapsed = time.monotonic() - start
            thread.join(60)
        self.assertEqual(len(got), 1, 'upload: no connection')
        self.assertEqual(len(got[0]), len(blob), 'upload: length')
        self.assertEqual(got[0], blob, 'upload: content')
        self.assertEqual(answer, hashlib.sha256(blob).hexdigest())
        self.rate(f'TCP guest->host, nc {name} via {gateway}', len(blob),
                  elapsed)

    def pull(self, host_port, guest_port, name, blob):
        '''The test fetches /tmp/<name> (a copy of blob) from a tcpsvd
        in the guest through hostfwd.'''
        self.run_cmd(f'tcpsvd -c 1 0 {guest_port} cat /tmp/{name} & '
                     'TP=$!; sleep 1; echo "PLISTEN$((1+1))"', 'PLISTEN2')
        start = time.monotonic()
        data = bytearray()
        with socket.create_connection(('127.0.0.1', host_port),
                                      timeout=evm.scaled(300)) as sock:
            while True:
                chunk = sock.recv(65536)
                if not chunk:
                    break
                data += chunk
        elapsed = time.monotonic() - start
        self.run_cmd('kill $TP; echo "PK$((1+1))"', 'PK2')
        self.assertEqual(len(data), len(blob), 'pull: length')
        self.assertEqual(bytes(data), blob, 'pull: content')
        self.rate(f'TCP guest->host, hostfwd {name}', len(blob), elapsed)

    def push(self, host_port, guest_port, blob, what):
        '''The test sends a blob to a tcpsvd in the guest, which stores
        it and answers with its SHA-256.'''
        self.run_cmd(f'tcpsvd -c 1 0 {guest_port} sh -c '
                     f'"cat > /tmp/in{guest_port}; '
                     f'sha256sum /tmp/in{guest_port}" & TP=$!; sleep 1; '
                     'echo "LISTEN$((1+1))"', 'LISTEN2')
        start = time.monotonic()
        with socket.create_connection(('127.0.0.1', host_port),
                                      timeout=evm.scaled(300)) as sock:
            sock.sendall(blob)
            sock.shutdown(socket.SHUT_WR)
            answer = b''
            while True:
                data = sock.recv(4096)
                if not data:
                    break
                answer += data
        elapsed = time.monotonic() - start
        self.assertEqual(answer.decode(errors='replace').split()[:1],
                         [hashlib.sha256(blob).hexdigest()],
                         f'{what}: the guest stored something else')
        self.run_cmd(f'kill $TP; rm /tmp/in{guest_port}; echo "K$((1+1))"',
                     'K2')
        self.rate(what, len(blob), elapsed)

    def udp_echo(self, host_port, count):
        '''Datagrams of many sizes to a udpsvd in the guest, whose cat
        echoes each one back.'''
        before = self.udp_counters()
        self.run_cmd('udpsvd 0 5003 cat & '
                     'UP=$!; sleep 1; echo "ULISTEN$((1+1))"', 'ULISTEN2')
        total = 0
        start = time.monotonic()
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.bind(('127.0.0.1', 0))
            sock.settimeout(10)
            for i in range(count):
                size = 8 + (i * 211) % 1465        # 8 .. 1472 bytes
                data = (i.to_bytes(4, 'big') +
                        hashlib.sha256(bytes([i % 256]) * 4).digest() * 46)
                data = data[:size]
                sock.sendto(data, ('127.0.0.1', host_port))
                echo, _ = sock.recvfrom(2048)
                self.assertEqual(echo, data, f'UDP datagram {i} echo')
                total += size
        elapsed = time.monotonic() - start
        self.run_cmd('kill $UP; echo "UK$((1+1))"', 'UK2')
        after = self.udp_counters()
        self.log.info('guest UDP counters before %s after %s', before, after)
        for key in ('InDatagrams', 'OutDatagrams'):
            self.assertGreaterEqual(after[key] - before[key], count, key)
        self.assertEqual(after['InErrors'], before['InErrors'], 'InErrors')
        self.rate(f'UDP {count} datagrams echoed', 2 * total, elapsed)

    def udp_counters(self):
        '''The guest's UDP counters, from /proc/net/snmp.'''
        words = self.query('grep "^Udp:" /proc/net/snmp').split()
        half = len(words) // 2
        names, values = words[1:half], words[half + 1:]
        return dict(zip(names, map(int, values)))

    @skipBigDataTest()
    def test_cpsw_traffic(self):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine('j784s4-evm')
        self.nquery = 0

        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX,
                                   self.BUSYBOX_SUID] +
                                  list(self.LIBS.values()))
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files))

        with Ports() as ports:
            tcp0, tcp1, udp0 = ports.find_free_ports(3)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.bind(('127.0.0.1', udp0))         # free for UDP too

        self.vm.set_console()
        self.vm.add_args('-m', '2G',
                         '-kernel', kernel,
                         '-dtb', dtb,
                         '-initrd', initrd,
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init',
                         '-nic', 'user,id=n0,model=ti-k3-cpsw,'
                         f'mac={self.MAC0},'
                         f'hostfwd=tcp:127.0.0.1:{tcp0}-:5000,'
                         f'hostfwd=udp:127.0.0.1:{udp0}-:5003',
                         '-nic', 'user,id=n1,model=ti-k3-cpsw,'
                         f'net=10.0.3.0/24,mac={self.MAC1},'
                         f'hostfwd=tcp:127.0.0.1:{tcp1}-:5001',
                         *evm.qemu_log_args(self, 'net'))
        self.vm.launch()

        # 1. Both CPSWs, both PHYs, both MACs
        self.wait_for_console_pattern(
            'davinci_mdio 46000f00.mdio: phy[0]: device 46000f00.mdio:00, '
            'driver TI DP83867')
        self.wait_for_console_pattern(
            'am65-cpsw-nuss 46000000.ethernet: set new flow-id-base 48')
        self.wait_for_console_pattern(
            'davinci_mdio c200f00.mdio: phy[0]: device c200f00.mdio:00, '
            'driver TI DP83867')
        self.wait_for_console_pattern(
            'am65-cpsw-nuss c200000.ethernet: set new flow-id-base 82')
        self.wait_for_console_pattern('j784s4-initramfs: init started')
        self.wait_for_console_pattern(self.PROMPT)
        self.assertEqual(self.query('cat /sys/class/net/eth0/address '
                                    '/sys/class/net/eth1/address'),
                         f'{self.MAC0} {self.MAC1}')

        # 2. Link, DHCP, ping
        exec_command_and_wait_for_pattern(self, 'ip link set eth0 up',
                                          'eth0: Link is Up', self.PANIC)
        exec_command_and_wait_for_pattern(self, 'ip link set eth1 up',
                                          'eth1: Link is Up', self.PANIC)
        for dev, addr in (('eth0', '10.0.2.15'), ('eth1', '10.0.3.15')):
            self.run_cmd(f'udhcpc -i {dev} -s /etc/udhcpc.script -n -q -t 5',
                         f'udhcpc-script: {dev} {addr}/')
            self.assertIn(f'inet {addr}/24',
                          self.query(f'ip -4 addr show dev {dev}'))
        for gw in ('10.0.2.2', '10.0.3.2'):
            got = self.query(f'busybox.suid ping -c 3 {gw}')
            self.assertIn('3 packets transmitted, 3 packets received', got,
                          f'ping {gw}')
        self.check_console_clean()

        # 3. TCP both ways, on both ports
        server = self.start_http()
        server.blobs['b16m'] = os.urandom(16 * 1024 * 1024)
        server.blobs['b4m'] = os.urandom(4 * 1024 * 1024)
        self.wget(server, 'b16m', '10.0.2.2', keep=True)
        self.wget(server, 'b4m', '10.0.3.2', keep=True)
        self.upload('10.0.2.2', 'b16m', server.blobs['b16m'])
        self.upload('10.0.3.2', 'b4m', server.blobs['b4m'])
        self.pull(tcp0, 5000, 'b16m', server.blobs['b16m'])
        self.run_cmd('rm /tmp/b16m /tmp/b4m; echo "RM$((2+2))"', 'RM4')
        blob = os.urandom(4 * 1024 * 1024)
        self.push(tcp0, 5000, blob, 'TCP host->guest, hostfwd eth0 4 MiB')
        self.push(tcp1, 5001, blob, 'TCP host->guest, hostfwd eth1 4 MiB')

        # 4. UDP both ways
        self.udp_echo(udp0, 200)
        self.check_console_clean()

        # 5. Link cycling, then QMP set_link
        self.run_cmd('dmesg -c > /dev/null; i=0; while [ $i -lt 20 ]; '
                     'do ip link set eth0 down; ip link set eth0 up; '
                     'sleep 2; i=$((i+1)); done; echo "CYCLED$((10+10))"',
                     'CYCLED20')
        self.run_cmd('while [ "$(cat /sys/class/net/eth0/carrier)" != 1 ]; '
                     'do sleep 1; done; echo "CARRIER$((0+1))"', 'CARRIER1')
        bad = self.query('dmesg | grep -i -E "timeout|tdown|teardown"')
        self.assertEqual(bad, '', 'dmesg after link cycling')
        self.log.info('link ups seen while cycling: %s',
                      self.query('dmesg | grep -c "eth0: Link is Up"'))
        self.wget(server, 'b4m', '10.0.2.2')

        # 6. The same on eth1 (main CPSW1), fewer cycles
        self.run_cmd('dmesg -c > /dev/null; i=0; while [ $i -lt 6 ]; '
                     'do ip link set eth1 down; ip link set eth1 up; '
                     'sleep 2; i=$((i+1)); done; echo "CYCLED$((3+3))"',
                     'CYCLED6')
        self.run_cmd('while [ "$(cat /sys/class/net/eth1/carrier)" != 1 ]; '
                     'do sleep 1; done; echo "CARRIER$((0+1))"', 'CARRIER1')
        bad = self.query('dmesg | grep -i -E "timeout|tdown|teardown"')
        self.assertEqual(bad, '', 'dmesg after eth1 link cycling')
        self.log.info('eth1 link ups seen while cycling: %s',
                      self.query('dmesg | grep -c "eth1: Link is Up"'))
        self.wget(server, 'b4m', '10.0.3.2')
        self.push(tcp1, 5001, blob, 'TCP host->guest, hostfwd eth1 after '
                  'cycling')

        self.vm.cmd('set_link', name='n0', up=False)
        wait_for_console_pattern(self, 'eth0: Link is Down', self.PANIC)
        self.assertEqual(self.query('cat /sys/class/net/eth0/carrier'), '0')
        self.vm.cmd('set_link', name='n0', up=True)
        wait_for_console_pattern(self, 'eth0: Link is Up', self.PANIC)
        self.assertEqual(self.query('cat /sys/class/net/eth0/carrier'), '1')
        self.wget(server, 'b4m', '10.0.2.2')
        self.push(tcp0, 5000, blob, 'TCP host->guest, hostfwd eth0 after set_link')

        self.log.info('interfaces: %s', self.query('cat /proc/net/dev'))
        self.check_console_clean()
        self.vm.shutdown()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
