#!/usr/bin/env python3
#
# Raw-frame peer for test_j784s4_evm_cpsw9g.py (and other boards' CPSW9G
# traffic tests): one process on the PC at the far end of every CPSW9G port, each port a QEMU "-netdev dgram"
# over a pair of unix datagram sockets (one Ethernet frame per datagram,
# no header).  No network change on the PC.  Run with "python3 -I".
#
# Usage: j784s4_cpsw9g_peer.py DIR N
# For port i in 1..N it binds DIR/peer<i> and sends to DIR/qemu<i>
# (QEMU's local path).  Port i answers ARP requests and ICMP echo
# requests for the IPv4 addresses 192.168.(10+i).2 and 192.168.20.(10+i)
# with the MAC 02:aa:00:00:00:0<i>.
#
# Commands, one per line on stdin, each answered by one JSON line on
# stdout:
#   send PORT DST SRC VID MARKER  send a frame (EtherType 0x88b5, the
#                                 IEEE local experimental one) whose
#                                 payload is "MRK:" MARKER, padded to
#                                 60 bytes; VID "-" untagged, else an
#                                 802.1Q tag with that VID
#   seen                          the marked frames received since the
#                                 last "seen": [port, dst, src, vid or
#                                 null, marker]
#   stats                         frames received per port, all kinds,
#                                 and ARP/ICMP answers sent per port
#   frames                        every frame received since the last
#                                 "frames" (the last 4096 at most):
#                                 [port, dst, src, vid or null,
#                                 EtherType after the tag]
#   vlan PORT VID                 also answer ARP and ICMP echo tagged
#                                 with VID on PORT, with the same tag
#   ip PORT ADDR                  also answer for the IPv4 address ADDR
#   quit
#
# SPDX-License-Identifier: GPL-2.0-or-later

import json
import os
import select
import socket
import struct
import sys

ETH_P_EXP = 0x88b5
ETH_P_8021Q = 0x8100
MARK = b'MRK:'


def mac_bytes(text):
    return bytes(int(x, 16) for x in text.split(':'))


def mac_text(raw):
    return ':'.join(f'{b:02x}' for b in raw)


def csum(data):
    if len(data) % 2:
        data += b'\0'
    s = sum(struct.unpack(f'!{len(data) // 2}H', data))
    while s >> 16:
        s = (s & 0xffff) + (s >> 16)
    return ~s & 0xffff


class Peer:

    def __init__(self, sockdir, nports):
        self.ports = {}
        self.remote = {}
        self.mac = {}
        self.ips = {}
        self.seen = []
        self.log = []
        self.vids = {}
        self.rx = {}
        self.answered = {}
        for i in range(1, nports + 1):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            s.bind(os.path.join(sockdir, f'peer{i}'))
            self.ports[i] = s
            self.remote[i] = os.path.join(sockdir, f'qemu{i}')
            self.mac[i] = mac_bytes(f'02:aa:00:00:00:{i:02x}')
            self.ips[i] = {socket.inet_aton(f'192.168.{10 + i}.2'),
                           socket.inet_aton(f'192.168.20.{10 + i}')}
            self.rx[i] = 0
            self.vids[i] = set()
            self.answered[i] = {'arp': 0, 'icmp': 0}

    def send(self, port, frame):
        if len(frame) < 60:
            frame += b'\0' * (60 - len(frame))
        try:
            self.ports[port].sendto(frame, self.remote[port])
        except OSError:
            pass                # QEMU not there yet or gone: a lost frame

    @staticmethod
    def tag(vid):
        if vid is None:
            return b''
        return struct.pack('!HH', ETH_P_8021Q, vid)

    def answer_arp(self, port, frame, off, vid):
        htype, ptype, hlen, plen, op = struct.unpack_from('!HHBBH', frame, off)
        if (htype, ptype, hlen, plen, op) != (1, 0x0800, 6, 4, 1):
            return
        sha = frame[off + 8:off + 14]
        spa = frame[off + 14:off + 18]
        tpa = frame[off + 24:off + 28]
        if tpa not in self.ips[port]:
            return
        mac = self.mac[port]
        reply = (sha + mac + self.tag(vid) + struct.pack('!H', 0x0806) +
                 struct.pack('!HHBBH', 1, 0x0800, 6, 4, 2) +
                 mac + tpa + sha + spa)
        self.send(port, reply)
        self.answered[port]['arp'] += 1

    def answer_icmp(self, port, frame, off, vid):
        ihl = (frame[off] & 0x0f) * 4
        if frame[off] >> 4 != 4 or frame[off + 9] != 1:
            return
        total = struct.unpack_from('!H', frame, off + 2)[0]
        src = frame[off + 12:off + 16]
        dst = frame[off + 16:off + 20]
        if dst not in self.ips[port]:
            return
        icmp = bytearray(frame[off + ihl:off + total])
        if not icmp or icmp[0] != 8:
            return
        icmp[0] = 0
        icmp[2:4] = b'\0\0'
        icmp[2:4] = struct.pack('!H', csum(bytes(icmp)))
        hdr = bytearray(frame[off:off + ihl])
        hdr[8] = 64
        hdr[12:16] = dst
        hdr[16:20] = src
        hdr[10:12] = b'\0\0'
        hdr[10:12] = struct.pack('!H', csum(bytes(hdr)))
        reply = (frame[6:12] + self.mac[port] + self.tag(vid) +
                 struct.pack('!H', 0x0800) +
                 bytes(hdr) + bytes(icmp))
        self.send(port, reply)
        self.answered[port]['icmp'] += 1

    def receive(self, port, frame):
        self.rx[port] += 1
        if len(frame) < 14:
            return
        dst, src = frame[0:6], frame[6:12]
        etype = struct.unpack_from('!H', frame, 12)[0]
        off = 14
        vid = None
        if etype == ETH_P_8021Q and len(frame) >= 18:
            vid = struct.unpack_from('!H', frame, 14)[0] & 0xfff
            etype = struct.unpack_from('!H', frame, 16)[0]
            off = 18
        self.log.append([port, mac_text(dst), mac_text(src), vid, etype])
        del self.log[:-4096]
        answer = vid is None or vid in self.vids[port]
        if etype == ETH_P_EXP and frame[off:off + 4] == MARK:
            end = frame.find(b'\0', off + 4)
            marker = frame[off + 4:end if end >= 0 else len(frame)]
            self.seen.append([port, mac_text(dst), mac_text(src), vid,
                              marker.decode(errors='replace')])
        elif answer and etype == 0x0806:
            self.answer_arp(port, frame, off, vid)
        elif answer and etype == 0x0800 and dst == self.mac[port]:
            self.answer_icmp(port, frame, off, vid)

    def command(self, line):
        words = line.split()
        if not words:
            return {'error': 'empty'}
        if words[0] == 'send' and len(words) == 6:
            port, dst, src, vid, marker = words[1:]
            port = int(port)
            frame = mac_bytes(dst) + mac_bytes(src)
            if vid != '-':
                frame += struct.pack('!HH', ETH_P_8021Q, int(vid))
            frame += struct.pack('!H', ETH_P_EXP) + MARK + marker.encode()
            self.send(port, frame)
            return {'sent': port}
        if words[0] == 'seen':
            seen, self.seen = self.seen, []
            return {'seen': seen}
        if words[0] == 'frames':
            log, self.log = self.log, []
            return {'frames': log}
        if words[0] == 'vlan' and len(words) == 3:
            self.vids[int(words[1])].add(int(words[2]))
            return {'vlan': int(words[1])}
        if words[0] == 'ip' and len(words) == 3:
            self.ips[int(words[1])].add(socket.inet_aton(words[2]))
            return {'ip': int(words[1])}
        if words[0] == 'stats':
            return {'rx': self.rx, 'answered': self.answered}
        return {'error': 'unknown command ' + words[0]}

    def run(self):
        print(json.dumps({'ready': sorted(self.ports)}), flush=True)
        fds = {s.fileno(): i for i, s in self.ports.items()}
        stdin = sys.stdin.fileno()
        buf = b''
        while True:
            ready, _, _ = select.select(list(fds) + [stdin], [], [])
            for fd in ready:
                if fd in fds:
                    port = fds[fd]
                    self.receive(port, self.ports[port].recv(65536))
                    continue
                data = os.read(stdin, 4096)
                if not data:
                    return
                buf += data
                while b'\n' in buf:
                    line, buf = buf.split(b'\n', 1)
                    line = line.decode().strip()
                    if line == 'quit':
                        return
                    print(json.dumps(self.command(line)), flush=True)


def main():
    if len(sys.argv) != 3:
        sys.exit('usage: j784s4_cpsw9g_peer.py DIR N')
    peer = Peer(sys.argv[1], int(sys.argv[2]))
    try:
        peer.run()
    finally:
        for s in peer.ports.values():
            s.close()
            try:
                os.unlink(s.getsockname())
            except OSError:
                pass


if __name__ == '__main__':
    main()
