#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate cbass-indep-stub.h: the A72 program cbass-indep-test.c loads (copied from gen-firewall-indep-stub.py).

No assembler is assumed on the build host, so the few AArch64 instructions
the stub needs are encoded here (Arm ARM, A64 base instructions).  The stub
starts at EL3 (secure), writes MAGIC, waits for GO, then makes one access
(read or write of 32 bits at ADDR) in the mode MODE asks for:
  0 S-EL3 (secure supervisor)   1 S-EL1 (secure supervisor)
  2 S-EL0 (secure user)         3 NS-EL1 (non-secure supervisor)
  4 NS-EL0 (non-secure user)    5 S-EL3 with the MMU on
Mode 5 turns the EL3 MMU on with an identity map (translation table at
TABLE: 0-1 GB Device-nGnRnE, 1-2 GB Normal write-back, which holds MCU
MSRAM and MSMC SRAM), so its access is a cacheable one.
and stores STATUS 1 (done) with the value read, or STATUS 0xFA17 with the
ESR and the EL that took an abort.  cbass-indep change: in mode 0 the stub, after storing STATUS (done or an
EL3 abort), clears GO and waits for the next GO, so one QEMU run can make
several accesses; the other modes stop as before.  Run: python3 gen-cbass-indep-stub.py
> cbass-indep-stub.h
"""

BASE = 0x70000000          # MSMC SRAM (TRM Table 2-1)
VBAR3 = BASE + 0x800       # vector tables: 2 KB aligned
VBAR1 = BASE + 0x1000
MBOX = BASE + 0x2000
TABLE = BASE + 0x3000      # level-1 table, 4 KB aligned

# mailbox offsets
MAGIC, GO, MODE, OP, VALUE, ADDR, STATUS, RDVAL, ESR, FAULT_EL = \
    0x00, 0x04, 0x08, 0x0C, 0x10, 0x18, 0x20, 0x24, 0x28, 0x2C

SYS = {  # op0, op1, CRn, CRm, op2
    'scr_el3': (3, 6, 1, 1, 0), 'hcr_el2': (3, 4, 1, 1, 0),
    'spsr_el3': (3, 6, 4, 0, 0), 'elr_el3': (3, 6, 4, 0, 1),
    'vbar_el3': (3, 6, 12, 0, 0), 'vbar_el1': (3, 0, 12, 0, 0),
    'esr_el3': (3, 6, 5, 2, 0), 'esr_el1': (3, 0, 5, 2, 0),
    'mair_el3': (3, 6, 10, 2, 0), 'tcr_el3': (3, 6, 2, 0, 2),
    'ttbr0_el3': (3, 6, 2, 0, 0), 'sctlr_el3': (3, 6, 1, 0, 0),
}

# Mode 5's translation (Arm ARM D8: 4 KB granule, T0SZ 25 starts at level 1,
# 1 GB blocks).  MAIR attr0 0xFF Normal inner/outer write-back, attr1 0x00
# Device-nGnRnE.  Block descriptor: bits 1:0 = 01, AttrIndx 4:2, SH 9:8,
# AF 10.
MAIR = 0x00FF
TCR = (1 << 31) | (1 << 23) | (3 << 12) | (1 << 10) | (1 << 8) | 25
SCTLR = 0x30C50830 | (1 << 0) | (1 << 2) | (1 << 12)   # RES1 + M, C, I
TLBI_ALLE3 = 0xD50E871F
L1 = {0: 0x00000000 | (1 << 10) | (1 << 2) | 1,
      1: 0x40000000 | (1 << 10) | (3 << 8) | (0 << 2) | 1}


def sysenc(name):
    op0, op1, crn, crm, op2 = SYS[name]
    return ((op0 - 2) << 19) | (op1 << 16) | (crn << 12) | (crm << 8) | (op2 << 5)


class Asm:
    def __init__(self):
        self.words, self.labels, self.fix = [], {}, []

    def pc(self):
        return 4 * len(self.words)

    def label(self, name):
        self.labels[name] = self.pc()

    def emit(self, w):
        self.words.append(w & 0xFFFFFFFF)

    def org(self, off, fill=0xD503201F):
        assert self.pc() <= off, 'code overruns 0x%x' % off
        while self.pc() < off:
            self.emit(fill)                 # nop, or 0 for data

    def mov64(self, rd, val):
        self.emit(0xD2800000 | ((val & 0xFFFF) << 5) | rd)          # movz
        for hw in (1, 2, 3):
            part = (val >> (16 * hw)) & 0xFFFF
            if part:
                self.emit(0xF2800000 | (hw << 21) | (part << 5) | rd)  # movk

    def ldr_w(self, rt, rn, off):
        self.emit(0xB9400000 | ((off // 4) << 10) | (rn << 5) | rt)

    def str_w(self, rt, rn, off):
        self.emit(0xB9000000 | ((off // 4) << 10) | (rn << 5) | rt)

    def ldr_x(self, rt, rn, off):
        self.emit(0xF9400000 | ((off // 8) << 10) | (rn << 5) | rt)

    def msr(self, name, rt):
        self.emit(0xD5100000 | sysenc(name) | rt)

    def mrs(self, rt, name):
        self.emit(0xD5300000 | sysenc(name) | rt)

    def cmp_w(self, rn, imm):
        self.emit(0x7100001F | (imm << 10) | (rn << 5))              # subs wzr

    def branch(self, kind, target, rt=0):
        self.fix.append((len(self.words), kind, target, rt))
        self.emit(0)

    def resolve(self):
        for i, kind, target, rt in self.fix:
            off = (self.labels[target] - 4 * i) // 4
            if kind == 'b':
                w = 0x14000000 | (off & 0x3FFFFFF)
            elif kind == 'cbz':
                w = 0x34000000 | ((off & 0x7FFFF) << 5) | rt
            elif kind == 'beq':
                w = 0x54000000 | ((off & 0x7FFFF) << 5) | 0
            elif kind == 'adr':
                b = off * 4
                w = 0x10000000 | ((b & 3) << 29) | (((b >> 2) & 0x7FFFF) << 5) | rt
            self.words[i] = w


ISB, DSB, ERET, SELF = 0xD5033FDF, 0xD5033F9F, 0xD69F03E0, 0x14000000


def build():
    a = Asm()
    a.mov64(2, MBOX)
    a.mov64(6, 0x600DF00D)
    a.str_w(6, 2, MAGIC)
    a.emit(DSB)
    a.label('wait')
    a.ldr_w(6, 2, GO)
    a.branch('cbz', 'wait', 6)
    a.ldr_x(0, 2, ADDR)
    a.ldr_w(1, 2, VALUE)
    a.ldr_w(3, 2, OP)
    a.ldr_w(7, 2, MODE)
    a.mov64(8, VBAR3)
    a.msr('vbar_el3', 8)
    a.mov64(8, VBAR1)
    a.msr('vbar_el1', 8)
    a.mov64(8, 1 << 31)                 # HCR_EL2.RW: EL1 is AArch64
    a.msr('hcr_el2', 8)
    a.emit(ISB)
    a.branch('cbz', 'access', 7)        # mode 0: stay at EL3
    a.cmp_w(7, 5)
    a.branch('beq', 'mmu')
    # SCR_EL3 = RW | NS?, SPSR_EL3 = D, I, F masked (A open), EL1h or EL0t
    for mode, scr, spsr in ((1, 0x400, 0x2C5), (2, 0x400, 0x2C0),
                            (3, 0x401, 0x2C5)):
        a.cmp_w(7, mode)
        a.branch('beq', 'm%d' % mode)
    a.mov64(9, 0x401)
    a.mov64(10, 0x2C0)
    a.branch('b', 'go')
    for mode, scr, spsr in ((1, 0x400, 0x2C5), (2, 0x400, 0x2C0),
                            (3, 0x401, 0x2C5)):
        a.label('m%d' % mode)
        a.mov64(9, scr)
        a.mov64(10, spsr)
        a.branch('b', 'go')
    a.label('go')
    a.msr('scr_el3', 9)
    a.msr('spsr_el3', 10)
    a.branch('adr', 'access', 8)
    a.msr('elr_el3', 8)
    a.emit(ISB)
    a.emit(ERET)
    a.label('mmu')                      # mode 5: EL3, MMU and caches on
    a.mov64(8, MAIR)
    a.msr('mair_el3', 8)
    a.mov64(8, TCR)
    a.msr('tcr_el3', 8)
    a.mov64(8, TABLE)
    a.msr('ttbr0_el3', 8)
    a.emit(DSB)
    a.emit(TLBI_ALLE3)
    a.emit(DSB)
    a.emit(ISB)
    a.mov64(8, SCTLR)
    a.msr('sctlr_el3', 8)
    a.emit(ISB)
    a.label('access')
    a.branch('cbz', 'rd', 3)
    a.str_w(1, 0, 0)
    a.emit(DSB)
    a.branch('b', 'done')
    a.label('rd')
    a.ldr_w(4, 0, 0)
    a.str_w(4, 2, RDVAL)
    a.label('done')
    a.emit(DSB)
    a.mov64(6, 1)
    a.str_w(6, 2, STATUS)
    a.emit(DSB)
    a.branch('cbz', 'again', 7)         # cbass: mode 0 takes another GO
    a.emit(SELF)
    a.label('again')                    # cbass: clear GO, wait for the next
    a.str_w(31, 2, GO)
    a.emit(DSB)
    a.branch('b', 'wait')
    # vector tables: each of the 16 entries records the abort and stops
    for vbar, esr, el in ((VBAR3, 'esr_el3', 3), (VBAR1, 'esr_el1', 1)):
        a.org(vbar - BASE)
        for n in range(16):
            a.org(vbar - BASE + 0x80 * n)
            a.mrs(5, esr)
            a.str_w(5, 2, ESR)
            a.mov64(6, el)
            a.str_w(6, 2, FAULT_EL)
            a.mov64(6, 0xFA17)
            a.str_w(6, 2, STATUS)
            a.emit(DSB)
            if el == 3:                 # cbass: an EL3 abort (mode 0) too
                a.branch('cbz', 'again', 7)
            a.emit(SELF)
    a.org(TABLE - BASE, 0)              # the mailbox lies here: zeros
    for n in range(512):
        d = L1.get(n, 0)
        a.emit(d)
        a.emit(d >> 32)
    a.resolve()
    return a.words


def main():
    words = build()
    print('/* SPDX-License-Identifier: GPL-2.0-or-later */')
    print('/* Generated by gen-cbass-indep-stub.py; do not edit. */')
    print('#define FWS_BASE  0x%08xULL' % BASE)
    print('#define FWS_MBOX  0x%08xULL' % MBOX)
    for n, v in (('MAGIC', MAGIC), ('GO', GO), ('MODE', MODE), ('OP', OP),
                 ('VALUE', VALUE), ('ADDR', ADDR), ('STATUS', STATUS),
                 ('RDVAL', RDVAL), ('ESR', ESR), ('FAULT_EL', FAULT_EL)):
        print('#define FWS_%-9s 0x%02x' % (n, v))
    print('static const uint32_t fws_code[] = {')
    for i in range(0, len(words), 6):
        print('    ' + ' '.join('0x%08x,' % w for w in words[i:i + 6]))
    print('};')


if __name__ == '__main__':
    main()
