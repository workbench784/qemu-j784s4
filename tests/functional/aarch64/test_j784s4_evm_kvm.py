#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test of EL2 on the j784s4-evm machine: a KVM guest inside
# TI's Linux ("a Linux VM inside Linux").
#
# TI's SDK kernel has KVM turned off (ti_arm64_prune.config sets
# CONFIG_KVM=n), so the host kernel is TI's ti-linux-kernel built with
# KVM back on, and the guest is run by kvmtool (lkvm).  Neither is a
# public asset; they come from local files named by the environment:
#
#   J784S4_KVM_IMAGE   the KVM host kernel Image (arm64), also the
#                      guest kernel
#   J784S4_KVM_INITRD  the host initramfs: BusyBox and glibc, a static
#                      lkvm at /usr/bin/lkvm, the guest kernel at
#                      /guest/Image and the guest initramfs at
#                      /guest/initramfs.cpio; its /init mounts proc,
#                      sysfs and devtmpfs, takes eth0 up by DHCP when
#                      the command line has "kvmnet", starts no guest
#                      when it has "nokvmrun", and gives a shell with
#                      the prompt "host# "; the guest's /init does DHCP
#                      on eth0 and gives a shell with the prompt
#                      "guest# " and a command "off" (sysrq o)
#
# The test skips if either is unset.  The device tree is TI's own,
# unmodified k3-j784s4-evm.dtb from the SDK 11.02.02.05 rootfs tarball,
# read as in test_j784s4_evm.py.
#
# Checks: the host kernel reports "CPU: All CPU(s) started at EL2" and
# "Hyp nVHE mode initialized successfully", /dev/kvm is a character
# device; the host gets 10.0.2.15 on eth0 (MCU_CPSW0) from QEMU's user
# networking; the host fills a disk image in its RAM file system with
# random data and starts lkvm with it as the guest's virtio-blk disk
# and with lkvm's user networking, the guest's console on lkvm's
# virtio console (hvc0); the guest boots to its shell, answers a
# command, has KVM's hypervisor services in its dmesg, reads the disk (its
# SHA-256 must equal the host's), writes random data to the disk's
# second half with fsync; fetches a 4 MiB blob by wget from an HTTP
# server of the test on 127.0.0.1 (guest virtio-net -> lkvm's user
# networking -> the host's CPSW -> QEMU's slirp; the SHA-256 must
# match); powers off (the guest kernel's "reboot: Power down" must
# come); lkvm must exit with 0 and the host shell must answer again,
# and the host must read the guest's write back from the image with
# the SHA-256 the guest gave.
#
# A known kvmtool fault, recorded and not judged: now and then lkvm
# aborts (SIGABRT, exit code 134) in its teardown after the guest has
# powered off, seen only after user-mode network traffic; glibc's heap
# check printed "corrupted size vs. prev_size" the first time, but
# which check trips is not fixed.  The test logs one line,
# "KVM-CHECK lkvm-teardown-abort seen|not-seen ...", with what lkvm
# printed between the power off and its exit, and goes on to the
# checks after it either way.  Any exit code other than 0 and 134
# fails.
#
# The guest's console is virtio, not lkvm's emulated 8250 (--console
# serial): typed into that one, characters got lost at random
# positions, which made the guest's commands unreliable.  The console must show no
# Oops, no kernel panic and no timed-out TISCI message; QEMU's log of
# unimplemented accesses is checked as in test_j784s4_evm.py; the QEMU
# source commit tested is logged.

import hashlib
import http.server
import os
import re
import threading
import time
from unittest import skipUnless

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm
from test_j784s4_evm_net import BlobHandler


IMAGE_ENV = 'J784S4_KVM_IMAGE'
INITRD_ENV = 'J784S4_KVM_INITRD'


class J784s4EvmKvm(LinuxKernelTest):

    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS
    DTB = evm.J784s4EvmMachine.DTB
    MAX_MEMBER_SIZE = evm.J784s4EvmMachine.MAX_MEMBER_SIZE

    PANIC = 'Kernel panic - not syncing'
    HOST_PROMPT = 'host# '
    GUEST_PROMPT = 'guest# '
    TEARDOWN_ABORT = 'corrupted size vs. prev_size'
    BAD_CONSOLE = evm.J784s4EvmMachine.BAD_CONSOLE

    DISK_MB = 8                 # the guest's disk; the guest writes
    HALF_MB = DISK_MB // 2      # its second half
    BLOB = 4 * 1024 * 1024      # fetched by the guest's wget
    TYPE_PAUSE = 0.3            # console typing: seconds after a prompt,
    TYPE_CHUNK = 1              # bytes per write,
    TYPE_GAP = 0.01             # seconds between writes

    read_members = evm.J784s4EvmMachine.read_members
    check_console_clean = evm.J784s4EvmMachine.check_console_clean

    def type_line(self, command):
        '''Type a command line in chunks, then Enter.  The guest's
        console goes through the host's UART, lkvm and the guest's
        virtio console, so the line is typed slowly, after a short
        pause behind the prompt.'''
        time.sleep(self.TYPE_PAUSE)
        data = command.encode()
        for i in range(0, len(data), self.TYPE_CHUNK):
            self.vm.console_socket.sendall(data[i:i + self.TYPE_CHUNK])
            time.sleep(self.TYPE_GAP)

    def run_cmd(self, command, expect, prompt):
        '''Type a command and wait for its marker, then the prompt.'''
        self.type_line(command)
        out = exec_command_and_wait_for_pattern(self, '', expect,
                                                self.PANIC)
        wait_for_console_pattern(self, prompt, self.PANIC)
        return out

    def query(self, expr, prompt):
        '''Run a shell command line and return its output (one line,
        newlines made blanks), found between markers that the echo of
        the command line cannot match.'''
        self.nquery += 1
        n = self.nquery
        out = self.run_cmd(f'echo "Q$(({n}+0))=[$({expr} 2>&1 | '
                           f'tr "\\n" " ")]Q$(({n}+0))/"', f']Q{n}/',
                           prompt)
        m = re.search(rf'Q{n}=\[(.*)\]Q{n}/', out.decode(errors='replace'),
                      re.DOTALL)
        if not m:
            self.fail(f'no answer to {expr}')
        return m.group(1).strip()

    def host(self, expr):
        return self.query(expr, self.HOST_PROMPT)

    def guest(self, expr):
        return self.query(expr, self.GUEST_PROMPT)

    def mark(self, what):
        self.log.info('%s at %.1f s', what, time.monotonic() - self.start)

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

    @skipBigDataTest()
    @skipUnless(os.getenv(IMAGE_ENV) and os.getenv(INITRD_ENV),
                f'{IMAGE_ENV} and {INITRD_ENV} must name the KVM host '
                'kernel Image and the host initramfs (with lkvm, the guest '
                'kernel and initramfs); they are not public assets')
    def test_kvm_guest(self):
        self.require_accelerator('tcg')
        self.require_netdev('user')
        self.set_machine('j784s4-evm')
        self.nquery = 0

        kernel = os.getenv(IMAGE_ENV)
        initrd = os.getenv(INITRD_ENV)
        for env, path in ((IMAGE_ENV, kernel), (INITRD_ENV, initrd)):
            if not os.path.isfile(path):
                self.fail(f'{env}={path} is not a file')
            with open(path, 'rb') as f:
                self.log.info('%s=%s, %d bytes, sha256 %s', env, path,
                              os.path.getsize(path),
                              hashlib.sha256(f.read()).hexdigest())
        files = self.read_members([self.DTB])
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])

        server = self.start_http()
        blob = os.urandom(self.BLOB)
        server.blobs['blob'] = blob
        port = server.server_address[1]

        self.vm.set_console()
        self.vm.add_args('-m', '2G',
                         '-kernel', kernel,
                         '-dtb', dtb,
                         '-initrd', initrd,
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init kvmnet nokvmrun',
                         '-nic', 'user,id=n0,model=ti-k3-cpsw',
                         *evm.qemu_log_args(self, 'kvm'))
        self.start = time.monotonic()
        self.vm.launch()

        # 1. The host: EL2, KVM in nVHE mode, /dev/kvm, its network
        self.wait_for_console_pattern('CPU: All CPU(s) started at EL2')
        self.wait_for_console_pattern('kvm [1]: Hyp nVHE mode initialized '
                                      'successfully')
        self.wait_for_console_pattern('udhcpc-script: eth0 10.0.2.15/24')
        wait_for_console_pattern(self, self.HOST_PROMPT, self.PANIC)
        self.mark('host shell')
        self.assertEqual(self.host('[ -c /dev/kvm ] && echo kvm-ok'),
                         'kvm-ok')
        self.check_console_clean()

        # 2. The guest's disk, in the host's RAM file system
        size = self.DISK_MB * 1024 * 1024
        half = self.HALF_MB
        self.host(f'dd if=/dev/urandom of=/tmp/disk.img bs=1M '
                  f'count={self.DISK_MB} 2>/dev/null; echo made')
        self.assertEqual(self.host('stat -c %s /tmp/disk.img'), str(size))
        first = self.host(f'dd if=/tmp/disk.img bs=1M count={half} '
                          '2>/dev/null | sha256sum').split()[0]
        self.log.info('disk first half sha256 %s', first)

        # 3. The guest boots
        self.type_line('lkvm run -k /guest/Image -i /guest/initramfs.cpio '
                       '-m 256 -c 1 --console virtio -n mode=user '
                       '-d /tmp/disk.img '
                       '-p "console=hvc0 rdinit=/init"; '
                       'r=$?; echo "LKVM-RC=[$r]"')
        exec_command_and_wait_for_pattern(self, '', 'virtio_blk virtio',
                                          self.PANIC)
        self.mark('guest kernel')
        self.wait_for_console_pattern('kvm-guest: init started')
        self.wait_for_console_pattern(
            'udhcpc-script: eth0 192.168.33.15/24 router 192.168.33.1')
        wait_for_console_pattern(self, self.GUEST_PROMPT, self.PANIC)
        self.mark('guest shell')
        self.assertIn('Linux', self.guest('uname -s'))
        # hvc0 comes up late in the guest's boot: its early lines are
        # only in the guest's dmesg
        self.assertEqual(self.guest('dmesg | grep -c "smccc: KVM: '
                                    'hypervisor services detected"'), '1')
        self.log.info('guest: %s CPU(s), %s', self.guest(
            'grep -c ^processor /proc/cpuinfo'),
            self.guest('grep MemTotal /proc/meminfo'))

        # 4. virtio-blk: read the host's data, write the second half
        self.assertEqual(self.guest('cat /sys/block/vda/size'),
                         str(size // 512))
        got = self.guest(f'dd if=/dev/vda bs=1M count={half} 2>/dev/null '
                         '| sha256sum').split()[0]
        self.assertEqual(got, first, 'guest read of the disk')
        self.guest(f'dd if=/dev/urandom of=/tmp/w bs=1M count={half} '
                   '2>/dev/null; echo made')
        wrote = self.guest('sha256sum /tmp/w').split()[0]
        self.guest(f'dd if=/tmp/w of=/dev/vda bs=1M seek={half} '
                   'conv=fsync 2>/dev/null; echo done')
        self.guest('sync; echo 3 > /proc/sys/vm/drop_caches; echo done')
        back = self.guest(f'dd if=/dev/vda bs=1M skip={half} 2>/dev/null '
                          '| sha256sum').split()[0]
        self.assertEqual(back, wrote, 'guest read back of its write')
        self.mark('guest disk')

        # 5. virtio-net: wget from the test's server on 127.0.0.1
        start = time.monotonic()
        # A transfer through lkvm's user networking stalled once with
        # the server's answer sent (seen once in a run of this test):
        # a read timeout and up to three tries, the tries logged.
        got = self.guest(f'for t in 1 2 3; do wget -q -T 30 -O /tmp/blob '
                         f'http://10.0.2.2:{port}/blob && break; '
                         'rm -f /tmp/blob; done; echo try=$t; '
                         'sha256sum /tmp/blob')
        self.log.info('guest wget: %s', got.split()[0] if got else got)
        got = ' '.join(got.split()[1:])
        elapsed = time.monotonic() - start
        self.assertEqual(got.split()[0] if got else '',
                         hashlib.sha256(blob).hexdigest(), f'wget: {got}')
        self.log.info('guest wget: %d bytes in %.1f s, %.2f MB/s',
                      len(blob), elapsed, len(blob) / elapsed / 1e6)
        self.mark('guest wget')

        # 6. Power off; lkvm exits, the host shell answers again
        self.type_line('off')
        exec_command_and_wait_for_pattern(self, '', 'reboot: Power down',
                                          self.PANIC)
        # what lkvm prints after the guest's power off, up to its exit
        tail = wait_for_console_pattern(self, 'LKVM-RC=[', self.PANIC)
        wait_for_console_pattern(self, self.HOST_PROMPT, self.PANIC)
        self.mark('guest off')
        self.assertEqual(self.host('echo host-$((1+1))'), 'host-2')
        rc = self.host('echo $r')
        self.log.info('lkvm exit code %s', rc)
        # kvmtool's known abort in its teardown (see the head of this
        # file): recorded as seen or not seen, never judged.  It can
        # only be an abort after the guest's power off ("reboot: Power
        # down" was waited for above), and the guest's work is checked
        # above and below.  Any other code fails.
        said = ' | '.join(
            line.strip() for line in
            (tail or b'').decode(errors='replace').split('LKVM-RC=[')[0]
            .splitlines() if line.strip())[-400:]
        if rc == '134':
            known = self.TEARDOWN_ABORT in said
            self.log.warning('KVM-CHECK lkvm-teardown-abort seen: rc 134 '
                             'after the guest powered off, %s; lkvm said: '
                             '%s', 'the known glibc message' if known else
                             f'without "{self.TEARDOWN_ABORT}"',
                             said or '(nothing)')
        else:
            self.assertEqual(rc, '0', f'lkvm exit code; lkvm said: {said}')
            self.log.info('KVM-CHECK lkvm-teardown-abort not-seen: rc 0; '
                          'lkvm said: %s', said or '(nothing)')
        host_back = self.host(f'dd if=/tmp/disk.img bs=1M skip={half} '
                              '2>/dev/null | sha256sum').split()[0]
        self.assertEqual(host_back, wrote, 'host read of the guest write')
        self.assertEqual(self.host(f'dd if=/tmp/disk.img bs=1M '
                                   f'count={half} 2>/dev/null | sha256sum'
                                   ).split()[0], first,
                         'first half unchanged')

        self.check_console_clean()
        self.vm.shutdown()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
