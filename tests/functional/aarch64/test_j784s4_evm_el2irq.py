#!/usr/bin/env python3
#
# Functional test: an interrupt taken at EL2 by a bare image with no
# device tree (-M j784s4-evm,bare-kernel=on -kernel <image>, no -dtb).
#
# On that path the A72s have no EL3 (SoC property a72-has-el3 off), so they
# run Non-secure only; the GIC then has no security extensions either
# (hw/arm/ti-j784s4.c, as hw/arm/virt.c with secure=off). Before that, the
# GIC kept two security states, every interrupt stayed Group 0 (QEMU's
# boot.c sets the GIC up for Non-secure only on its Linux path, never for
# an ELF), and EL2 could enable none: ISENABLER read back 0.
#
# The guest is a tiny bare-metal AArch64 image built here from the
# assembly below with the PC's aarch64-linux-gnu-gcc (the test is skipped
# without one; nothing is downloaded). Position independent: the same
# source runs as an ELF (linked at 0x90000000) and as a raw image (loaded
# at 0x80080000 behind QEMU's boot stub). CPU 0 enables the distributor
# (ARE, Group 0 and 1), then on each core, CPU 0 first, CPUs 1-7 after
# PSCI CPU_ON one by one: VBAR_EL2, HCR_EL2.IMO/FMO, ICC_SRE_EL2; the
# core's own redistributor (GICR_TYPER affinity), woken; all its SGIs and
# PPIs Group 1, the EL2 physical timer's PPI (CNTHP, INTID 26) enabled;
# PMR 0xff, IGRPEN1; CNTHP fires after 1000 ticks; IRQs unmasked; the core
# polls a flag for 0.5 s of the system counter (no WFI, so a missing
# interrupt can't hang the guest). The IRQ vector (current EL, SPx and SP0)
# acknowledges with ICC_IAR1_EL1, masks the timer, writes EOIR1 and keeps
# the INTID; any other vector keeps 0xbad<n> and ESR_EL2. Each core prints
# its EL, ISENABLER0 read back and the INTID on the console (main_uart8,
# 0x02880000, the EVM's serial_hd(0)), then CPU 0 prints the count of
# cores that took INTID 26 and calls PSCI SYSTEM_OFF.
#
# Checks: per core "at EL2", ISENABLER0 bit 26 set, "irq 0x...1a"; "8 cores
# took irq 26"; QEMU exits by SYSTEM_OFF; no unexpected unimplemented
# access in QEMU's log.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import shutil
import subprocess

from qemu_test import QemuSystemTest

import test_j784s4_evm as evm

EL2IRQ_S = r'''
    .equ    UART, 0x02880000        /* main_uart8, serial_hd(0) */
    .equ    GICD, 0x01800000
    .equ    GICR, 0x01900000
    .equ    NCPU, 8
    .equ    INTID, 26               /* CNTHP, the EL2 physical timer */
    .text
    .global _start
_start:
    mov     x19, #0
    ldr     x1, =GICD
    mov     w2, #0x13               /* ARE, EnableGrp1, EnableGrp0 */
    str     w2, [x1]
1:  ldr     w2, [x1]                /* RWP */
    tbnz    w2, #31, 1b
    b       common
secondary:
    mov     x19, x0                 /* CPU_ON context: the core number */
common:
    adr     x0, vectors
    msr     vbar_el2, x0
    mrs     x0, hcr_el2
    orr     x0, x0, #(3 << 3)       /* FMO, IMO: physical IRQ/FIQ to EL2 */
    msr     hcr_el2, x0
    mrs     x0, S3_4_C12_C9_5       /* ICC_SRE_EL2 */
    orr     x0, x0, #0xf            /* SRE, DFB, DIB, Enable */
    msr     S3_4_C12_C9_5, x0
    isb
    mrs     x3, mpidr_el1
    and     x3, x3, #0xffffff       /* Aff2:Aff1:Aff0 */
    ldr     x1, =GICR
2:  ldr     x2, [x1, #8]            /* GICR_TYPER */
    cmp     x3, x2, lsr #32
    b.eq    3f
    mov     x4, #0x20000
    tst     x2, #2                  /* VLPIS: 4 frames */
    lsl     x5, x4, #1
    csel    x4, x5, x4, ne
    add     x1, x1, x4
    tbz     x2, #4, 2b              /* not Last */
    mov     x22, #0xbad0            /* no redistributor of mine */
    mov     x23, #0
    b       report_me
3:  ldr     w2, [x1, #0x14]         /* GICR_WAKER */
    bic     w2, w2, #2              /* ProcessorSleep */
    str     w2, [x1, #0x14]
4:  ldr     w2, [x1, #0x14]
    tbnz    w2, #2, 4b              /* ChildrenAsleep */
    add     x1, x1, #0x10000        /* SGI_base */
    mov     w2, #-1
    str     w2, [x1, #0x80]         /* GICR_IGROUPR0: all Group 1 */
    mov     w2, #0x80
    strb    w2, [x1, #(0x400 + INTID)]  /* GICR_IPRIORITYR */
    mov     w2, #(1 << INTID)
    str     w2, [x1, #0x100]        /* GICR_ISENABLER0 */
    dsb     sy
    ldr     w23, [x1, #0x100]       /* read back */
    mov     x0, #0xff
    msr     S3_0_C4_C6_0, x0        /* ICC_PMR_EL1 */
    msr     S3_0_C12_C12_3, xzr     /* ICC_BPR1_EL1 */
    mov     x0, #1
    msr     S3_0_C12_C12_7, x0      /* ICC_IGRPEN1_EL1 */
    isb
    mov     x22, #0                 /* the INTID taken, set by the vector */
    mov     x0, #1000
    msr     S3_4_C14_C2_0, x0       /* CNTHP_TVAL_EL2 */
    mov     x0, #1
    msr     S3_4_C14_C2_1, x0       /* CNTHP_CTL_EL2: ENABLE, unmasked */
    isb
    mrs     x24, cntpct_el0
    ldr     x0, =100000000          /* 0.5 s at 200 MHz */
    add     x24, x24, x0
    msr     daifclr, #3             /* I, F */
5:  cbnz    x22, report_me
    mrs     x0, cntpct_el0
    cmp     x0, x24
    b.lo    5b
report_me:
    msr     daifset, #3
    msr     S3_4_C14_C2_1, xzr      /* timer off */
    adr     x0, s_core
    bl      puts
    add     x0, x19, #'0'
    bl      putc
    adr     x0, s_at
    bl      puts
    mrs     x0, CurrentEL
    lsr     x0, x0, #2
    add     x0, x0, #'0'
    bl      putc
    adr     x0, s_en
    bl      puts
    mov     x0, x23
    bl      puthex
    adr     x0, s_irq
    bl      puts
    mov     x0, x22
    bl      puthex
    adr     x0, s_nl
    bl      puts
    adr     x1, irqs
    strb    w22, [x1, x19]
    cbz     x19, primary
    adr     x1, flags
    mov     w2, #1
    dmb     sy
    strb    w2, [x1, x19]
    dsb     sy
    ldr     x0, =0x84000002         /* PSCI CPU_OFF */
    smc     #0
6:  wfi
    b       6b

primary:
    mov     x20, #1
next:
    ldr     x0, =0xc4000003         /* PSCI CPU_ON, 64-bit */
    lsr     x1, x20, #2
    lsl     x1, x1, #8
    and     x2, x20, #3
    orr     x1, x1, x2              /* target MPIDR */
    adr     x2, secondary
    mov     x3, x20
    smc     #0
    cbnz    x0, 8f                  /* not started: nothing to wait for */
    adr     x1, flags
7:  ldrb    w2, [x1, x20]           /* its line is out: one writer */
    cbz     w2, 7b
8:  add     x20, x20, #1
    cmp     x20, #NCPU
    b.lo    next

    mov     x20, #0                 /* count the cores that took INTID */
    mov     x21, #0
9:  adr     x1, irqs
    ldrb    w2, [x1, x21]
    cmp     w2, #INTID
    cinc    x20, x20, eq
    add     x21, x21, #1
    cmp     x21, #NCPU
    b.lo    9b
    adr     x0, s_hv
    bl      puts
    add     x0, x20, #'0'
    bl      putc
    adr     x0, s_took
    bl      puts
    ldr     x0, =0x84000008         /* PSCI SYSTEM_OFF */
    smc     #0
10: wfi
    b       10b

irq:
    mrs     x10, S3_0_C12_C12_0     /* ICC_IAR1_EL1 */
    msr     S3_4_C14_C2_1, xzr      /* timer off: the level drops */
    isb
    msr     S3_0_C12_C12_1, x10     /* ICC_EOIR1_EL1 */
    and     x22, x10, #0xffffff
    eret

bad:                                /* x10 = vector offset >> 7 */
    mov     x22, #0xbad0
    orr     x22, x22, x10
    mrs     x23, esr_el2
    b       report_me

/* putc(x0): wait for THRE, write THR; clobbers x1, x2 */
putc:
    ldr     x1, =UART
11: ldr     w2, [x1, #0x14]         /* LSR */
    tbz     w2, #5, 11b
    str     w0, [x1]
    ret

/* puts(x0): clobbers x0-x3, x9 */
puts:
    mov     x9, x30
    mov     x3, x0
12: ldrb    w0, [x3], #1
    cbz     w0, 13f
    bl      putc
    b       12b
13: ret     x9

/* puthex(x0): "0x" and 16 hex digits; clobbers x0-x5, x9, x10 */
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
    add     x1, x0, #'0'
    add     x0, x0, #('a' - 10)
    csel    x0, x1, x0, lo
    bl      putc
    subs    x5, x5, #4
    b.pl    14b
    ret     x10

    .ltorg
s_core:  .asciz "el2irq: core "
s_at:    .asciz " at EL"
s_en:    .asciz ", isenabler0 "
s_irq:   .asciz ", irq "
s_hv:    .asciz "el2irq: "
s_took:  .asciz " cores took irq 26\r\n"
s_nl:    .asciz "\r\n"
    .balign 16
flags:   .space NCPU
irqs:    .space NCPU

    .macro  vec n
    .balign 0x80
    .if     (\n == 1) || (\n == 5)
    b       irq
    .else
    mov     x10, #\n
    b       bad
    .endif
    .endm
    .balign 2048
vectors:
    .irp    n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
    vec     \n
    .endr
'''


class J784s4EvmEl2Irq(QemuSystemTest):

    timeout = 120

    def build(self):
        gcc = shutil.which('aarch64-linux-gnu-gcc')
        objcopy = shutil.which('aarch64-linux-gnu-objcopy')
        if not gcc or not objcopy:
            self.skipTest('no aarch64-linux-gnu-gcc/objcopy on the PC')
        src = self.scratch_file('el2irq.S')
        elf = self.scratch_file('el2irq.elf')
        raw = self.scratch_file('el2irq.bin')
        with open(src, 'w', encoding='utf-8') as f:
            f.write(EL2IRQ_S)
        subprocess.run([gcc, '-nostdlib', '-static', '-Wl,-Ttext=0x90000000',
                        '-Wl,--build-id=none', '-o', elf, src], check=True)
        subprocess.run([objcopy, '-O', 'binary', elf, raw], check=True)
        return elf, raw

    def boot(self, image, name):
        self.set_machine('j784s4-evm')
        self.require_accelerator('tcg')
        self.vm.set_console()
        self.vm.add_args('-machine', 'bare-kernel=on', '-kernel', image,
                         *evm.qemu_log_args(self, name))
        self.vm.launch()
        cores = 8
        lines = []
        while True:
            line = self.vm.console_file.readline()
            if not line:
                self.fail(f'console closed before "took irq"; got {lines}')
            line = line.decode('utf-8', errors='replace').strip()
            self.log.info('console: %s', line)
            lines.append(line)
            if line.endswith(' took irq 26'):
                break
        self.vm.wait()
        got = {line for line in lines if line.startswith('el2irq: core ')}
        want = {f'el2irq: core {n} at EL2, isenabler0 '
                f'0x{1 << 26:016x}, irq 0x{26:016x}' for n in range(cores)}
        self.assertEqual(want - got, set(), 'each core takes CNTHP at EL2')
        self.assertIn(f'el2irq: {cores} cores took irq 26', lines)
        evm.check_qemu_log(self)

    def test_el2irq_elf(self):
        elf, _ = self.build()
        self.boot(elf, 'el2irq-elf')

    def test_el2irq_raw(self):
        _, raw = self.build()
        self.boot(raw, 'el2irq-raw')


if __name__ == '__main__':
    QemuSystemTest.main()
