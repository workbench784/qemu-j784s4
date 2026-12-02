#!/usr/bin/env python3
#
# Functional test: the J784S4's unmodelled map under the "fault" policy,
# seen by an A72. A tiny bare-metal image at EL2
# (-M j784s4-evm,bare-kernel=on, as test_j784s4_evm_el2irq.py) loads from
# pcie0_rc (a block of TI's dtb, unmodelled; policy fault by
# -global ti-j784s4.unmodelled-override=pcie0_rc=fault), from a hole (0x800,
# fault by default) and from a TRM-only block left at log
# (DFTSS0, 0xd10000; STOG0 at 0x780000 is modelled now).
# The faulting loads
# take a synchronous external abort at EL2 (ESR_EL2 EC 0x25, DFSC 0x10);
# the handler prints ESR, FAR and ELR and steps over the load. The
# -d unimp log must name each region and the originator: a72-0, the
# load's PC (= ELR), EL2, NS and the A72's default Priv ID; the hole read
# is held in MAIN_CBASS0_ERR (TRM SPRUJ52E 3.2.5), which the image reads
# back and prints. test_monitor_read: the monitor's xp of a hole is logged
# but not held in MAIN_CBASS0_ERR (no modelled master: a choice).
#
# Copyright (c) 2026 Vectorfield
#
# SPDX-License-Identifier: GPL-2.0-or-later

import os
import re
import shutil
import subprocess

from qemu_test import QemuSystemTest

UNMOD_S = r'''
    .equ    UART, 0x02880000        /* main_uart8, serial_hd(0) */
    .text
    .global _start
_start:
    mrs     x0, mpidr_el1
    and     x0, x0, #0xff
    cbnz    x0, park
    adr     x0, vectors
    msr     vbar_el2, x0
    isb
    ldr     x1, =0x02900010         /* pcie0_rc: fault */
    ldr     w2, [x1]
    ldr     x1, =0x800              /* hole: fault */
    ldr     w2, [x1]
    ldr     x1, =0xd10004           /* TRM block: log, reads 0 */
    mov     w2, #0x55
    ldr     w2, [x1]
    adr     x0, s_log
    bl      puts
    mov     x0, x2
    bl      puthex
    adr     x0, s_nl
    bl      puts
    ldr     x11, =0x00b00000        /* MAIN_CBASS0_ERR */
    adr     x0, s_cerr
    bl      puts
    ldr     w0, [x11, #0x2c]        /* EXCEPTION_LOGGING_DATA0 */
    bl      puthex
    adr     x0, s_data2
    bl      puts
    ldr     w0, [x11, #0x34]        /* EXCEPTION_LOGGING_DATA2 */
    bl      puthex
    adr     x0, s_nl
    bl      puts
    ldr     x0, =0x84000008         /* PSCI SYSTEM_OFF */
    smc     #0
park:
    wfi
    b       park

sync:
    adr     x0, s_esr
    bl      puts
    mrs     x0, esr_el2
    bl      puthex
    adr     x0, s_far
    bl      puts
    mrs     x0, far_el2
    bl      puthex
    adr     x0, s_elr
    bl      puts
    mrs     x0, elr_el2
    bl      puthex
    adr     x0, s_nl
    bl      puts
    mrs     x0, elr_el2
    add     x0, x0, #4
    msr     elr_el2, x0
    eret

bad:
    adr     x0, s_bad
    bl      puts
    ldr     x0, =0x84000008
    smc     #0

putc:
    ldr     x7, =UART
11: ldr     w8, [x7, #0x14]         /* LSR */
    tbz     w8, #5, 11b
    str     w0, [x7]
    ret

puts:
    mov     x9, x30
    mov     x3, x0
12: ldrb    w0, [x3], #1
    cbz     w0, 13f
    bl      putc
    b       12b
13: ret     x9

puthex:
    mov     x10, x30
    mov     x4, x0
    mov     x0, #'0'
    bl      putc
    mov     x0, #'x'
    bl      putc
    mov     x5, #60
14: lsr     x0, x4, x5
    and     x0, x0, #0xf
    cmp     x0, #10
    add     x6, x0, #'0'
    add     x0, x0, #('a' - 10)
    csel    x0, x6, x0, lo
    bl      putc
    subs    x5, x5, #4
    b.pl    14b
    ret     x10

    .ltorg
s_esr:   .asciz "unmod: abort esr "
s_far:   .asciz " far "
s_elr:   .asciz " elr "
s_log:   .asciz "unmod: log read "
s_cerr:  .asciz "unmod: null-err data0 "
s_data2: .asciz " data2 "
s_bad:   .asciz "unmod: unexpected exception\r\n"
s_nl:    .asciz "\r\n"

    .macro  vec n
    .balign 0x80
    .if     (\n == 4)
    b       sync                    /* current EL, SPx, synchronous */
    .else
    b       bad
    .endif
    .endm
    .balign 2048
vectors:
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    vec     \n
    .endr
'''


class J784s4Unmodelled(QemuSystemTest):

    timeout = 120

    def build(self):
        gcc = shutil.which('aarch64-linux-gnu-gcc')
        if not gcc:
            self.skipTest('no aarch64-linux-gnu-gcc on the PC')
        src = self.scratch_file('unmod.S')
        elf = self.scratch_file('unmod.elf')
        with open(src, 'w', encoding='utf-8') as f:
            f.write(UNMOD_S)
        subprocess.run([gcc, '-nostdlib', '-static', '-Wl,-Ttext=0x90000000',
                        '-Wl,--build-id=none', '-o', elf, src], check=True)
        return elf

    def test_fault(self):
        elf = self.build()
        log = os.path.join(self.outputdir, 'qemu-unmod.log')
        self.set_machine('j784s4-evm')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-machine', 'bare-kernel=on', '-kernel', elf,
                         '-global',
                         'ti-j784s4.unmodelled-override=pcie0_rc=fault',
                         '-d', 'unimp', '-D', log)
        self.vm.launch()
        lines = []
        while True:
            line = self.vm.console_file.readline()
            if not line:
                self.fail(f'console closed before "null-err"; got {lines}')
            line = line.decode('utf-8', errors='replace').strip()
            self.log.info('console: %s', line)
            lines.append(line)
            if line.startswith('unmod: null-err'):
                break
        self.vm.wait()
        aborts = [re.match(r'unmod: abort esr (0x[0-9a-f]+) far (0x[0-9a-f]+)'
                           r' elr (0x[0-9a-f]+)', l) for l in lines]
        aborts = [m for m in aborts if m]
        self.assertEqual(len(aborts), 2, lines)
        for m, far in zip(aborts, (0x02900010, 0x800)):
            esr = int(m.group(1), 16)
            self.assertEqual(esr >> 26, 0x25, 'data abort, same EL')
            self.assertEqual(esr & 0x3f, 0x10, 'synchronous external abort')
            self.assertEqual(int(m.group(2), 16), far)
        self.assertIn('unmod: log read 0x0000000000000000', lines)
        # MAIN_CBASS0_ERR holds the hole read: address 0x800; DATA2 READ
        # (bit 12), PRIV (9: EL2), not SECURE, PRIV_ID 1 (A72SS0_CORE0's
        # default Priv ID), ROUTEID 0
        self.assertIn('unmod: null-err data0 0x0000000000000800 data2 '
                      '0x0000000000001201', lines)
        with open(log, encoding='utf-8', errors='replace') as f:
            text = f.read()
        self.log.info('qemu log:\n%s', text)
        pc0 = int(aborts[0].group(3), 16)
        pc1 = int(aborts[1].group(3), 16)
        self.assertIn('pcie0_rc: unimplemented device read  (size 4, offset '
                      '0x0010) unmodelled block at 0x2900010 (TRM '
                      'PCIE0_CORE_PCIE_INTD_CFG_INTD_CFG+0x10) [fault] by '
                      f'a72-0 (cpu 0) pc 0x{pc0:x} EL2 NS', text)
        self.assertIn('hole: unmodelled read  (size 4, address 0x800) between'
                      ' PSRAM2KECC0_RAM and CTRL_MMR0_CFG0 [fault, null-err '
                      'MAIN_CBASS0_ERR] by a72-0 (cpu 0) '
                      f'pc 0x{pc1:x} EL2 NS priv-id 1', text)
        self.assertRegex(text, r'DFTSS0: '
                         r'unimplemented device read  \(size 4, offset '
                         r'0x004\) unmodelled block at 0xd10004 \[log\] by '
                         r'a72-0 \(cpu 0\) pc 0x9[0-9a-f]+ EL2 NS')

    def hmp(self, line):
        return self.vm.cmd('human-monitor-command', command_line=line)

    def test_monitor_read(self):
        elf = self.build()
        log = os.path.join(self.outputdir, 'qemu-unmod-xp.log')
        self.set_machine('j784s4-evm')
        self.require_accelerator('tcg')
        self.vm.add_args('-S', '-machine', 'bare-kernel=on', '-kernel', elf,
                         '-d', 'unimp', '-D', log)
        self.vm.launch()
        out = self.hmp('xp /1wx 0x900')
        self.log.info('xp of the hole: %r', out)
        # MAIN_CBASS0_ERR ERR_INTR_RAW_STAT (0x50) and DATA0 (0x2c)
        raw = self.hmp('xp /1wx 0xb00050')
        data0 = self.hmp('xp /1wx 0xb0002c')
        self.log.info('RAW_STAT %r DATA0 %r', raw, data0)
        self.vm.shutdown()
        self.assertRegex(raw, r':\s+0x00000000\s*$')
        self.assertRegex(data0, r':\s+0x00000000\s*$')
        with open(log, encoding='utf-8', errors='replace') as f:
            text = f.read()
        self.log.info('qemu log:\n%s', text)
        hole = [l for l in text.splitlines() if 'address 0x900)' in l]
        self.assertTrue(hole, 'the xp of the hole is logged')
        self.assertNotIn('null-err', hole[0])
        self.assertIn('by dma/unknown', hole[0])


if __name__ == '__main__':
    QemuSystemTest.main()
