#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Generate the register tables of the J784S4 GPU wrapper (sheet
# 128_GPU_BXS464_WRAP0_GPU_SS_0 of TI's register workbook
# J784S4_Registers_Public_20250808) from the split of TI's documents the
# project's tools/ti-doc-split.py makes. Only facts are taken (register
# names, offsets, reset values, field bit ranges and their access); TI's
# text is not copied.
#
#   model: hw/misc/ti-j784s4-gpu-regs.c.inc, from the per-register files:
#          offset, reset, the bits a write stores (R/W, less the bits the
#          hardware clears itself: SELFCLEAR), the write-only bits (W).
#   test:  tests/qtest/j784s4-gpu-regs.h, for the qtest: the reset values
#          from the split's registers.tsv, the masks from the files.
#   limiter: tests/qtest/j784s4-gpu-limiter-regs.h, for the qtest of the
#          GPU's two bus bandwidth limiters (sheets 133 and 134, 32-bit,
#          served by the stub table): absolute address, reset
#          (registers.tsv), R/W bits (the files).
# Both modes stop if the two sources give different offsets or resets.
#
# The workbook's register resets of USC_DM_SLOT0-3 do not fit 64 bits
# (10000000000000180h: all ones through a 64-bit double); those four take
# the reset their fields give (every slot Fh), listed in WIDE. PDS_CTRL and
# the twelve PERF_SELECTn have the same rounding (the workbook cell holds
# it) but fit; they keep TI's register reset (HW-VERIFY in the model).
#
# Usage: ti-j784s4-gpu-regs.py <split-dir> model|test|limiter > OUT
#   <split-dir>: the TRM split's top directory

import os
import re
import sys

MODULE = '128_GPU_BXS464_WRAP0_GPU_SS_0'
SHEET = ('j784s4-registers-public-20250808/'
         '129-128-gpu-bxs464-wrap0-gpu-ss-0')
PREFIX = 'GPU_BXS464_WRAP_GPU_SS_0_CORE_MMRS_RGX_CR_'
COUNT = 933
SIZE = 0x80000

# R/W bits TI's text says the hardware clears when the operation they start
# is over: the model's operations are over at once, so they are not stored.
SELFCLEAR = {
    'PM_TASK_VHEAP_LOAD': ('PENDING',),
    'PM_TASK_VHEAP_CLEAR': ('PENDING',),
    'PM_TASK_VHEAP_STORE': ('PENDING',),
    'TFBC_ZLS_COMPRESSOR_CFI': ('PENDING',),
    'TFBC_PBE_COMPRESSOR_CFI': ('PENDING',),
    'FWCORE_MEM_CTRL_INVAL': ('TLB', 'PC', 'PD', 'PT'),
}

WIDE = {'USC_DM_SLOT0', 'USC_DM_SLOT1', 'USC_DM_SLOT2', 'USC_DM_SLOT3'}

OFF = re.compile(r'^- Offset: 0x([0-9A-F]+) \(TI: [^\n]*\) · '
                 r'Length: (\d+) bits$', re.M)
RST = re.compile(r'^- Reset: ([0-9A-F]+)h$', re.M)
FIELD = re.compile(r'^\| (\d+)(?::(\d+))? \| ([^|]*) \| ([^|]*?) \| '
                   r'([0-9A-F]+)h \|', re.M)
ROW = re.compile(r'^\| (?!Bits |---)', re.M)


def die(msg):
    sys.exit('ti-j784s4-gpu-regs: ' + msg)


def from_files(split):
    d = os.path.join(split, SHEET)
    files = {}
    for f in sorted(os.listdir(d)):
        if f.startswith('index') or not f.endswith('.md'):
            continue
        stem = re.sub(r'\.part\d+\.md$|\.md$', '', f)
        files.setdefault(stem, []).append(os.path.join(d, f))
    regs, raw, seen, wide = {}, {}, set(), set()
    for stem, paths in files.items():
        t = ''
        for p in paths:
            with open(p, encoding='utf-8') as fh:
                t += fh.read() + '\n'
        name = stem[len(PREFIX):]
        if not stem.startswith(PREFIX):
            die('%s: not the module\'s name prefix' % stem)
        o, r = OFF.search(t), RST.search(t)
        if not o or not r or o.group(2) != '64':
            die('%s: no Offset/Reset line or not 64 bits' % stem)
        # a long field table's further parts repeat the table head
        rows = [m for m in ROW.finditer(t)]
        fields = list(FIELD.finditer(t))
        if not fields or len(rows) != len(fields):
            die('%s: a field row not understood' % stem)
        rw = wo = used = by_field = 0
        for f in fields:
            hi = int(f.group(1))
            lo = int(f.group(2)) if f.group(2) else hi
            fname, acc = f.group(3).strip(), f.group(4).strip()
            bits = ((1 << (hi - lo + 1)) - 1) << lo
            if acc not in ('R', 'W', 'R/W') or hi < lo or hi > 63 or \
                    used & bits:
                die('%s: field %s access "%s" or overlap' %
                    (stem, fname, acc))
            used |= bits
            by_field |= (int(f.group(5), 16) << lo) & bits
            if acc == 'W':
                wo |= bits
            elif acc == 'R/W':
                if fname in SELFCLEAR.get(name, ()):
                    seen.add((name, fname))
                else:
                    rw |= bits
        reset = int(r.group(1), 16)
        raw[int(o.group(1), 16)] = (name, reset)
        if reset >> 64:
            reset = by_field
            wide.add(name)
        if reset & wo:
            die('%s: a write-only bit with a non-zero reset' % stem)
        regs[int(o.group(1), 16)] = (name, reset, rw, wo)
    want = {(n, f) for n, fs in SELFCLEAR.items() for f in fs}
    if seen != want:
        die('SELFCLEAR fields the sheet does not have: %s' % (want - seen))
    if wide != WIDE:
        die('resets wider than 64 bits: %s' % sorted(wide))
    return regs, raw


def from_tsv(split):
    regs = {}
    with open(os.path.join(split, 'registers.tsv'), encoding='utf-8') as fh:
        for line in fh:
            c = line.rstrip('\n').split('\t')
            if c[1] == MODULE:
                regs[int(c[2], 16)] = (c[0][len(PREFIX):],
                                       int(c[6].rstrip('h'), 16))
    return regs


LIMITERS = (('133_Igpu_main_0_m0_vbusm_r_asyn', 0x48006000),
            ('134_Igpu_main_0_m0_vbusm_w_asyn', 0x48007000))
LIMITER_COUNT = 23


def limiter(split):
    rows = []
    with open(os.path.join(split, 'registers.tsv'), encoding='utf-8') as fh:
        tsv = [line.rstrip('\n').split('\t') for line in fh]
    for module, base in LIMITERS:
        regs = [c for c in tsv if c[1] == module]
        if len(regs) != LIMITER_COUNT:
            die('%s: %d registers, want %d' % (module, len(regs),
                                               LIMITER_COUNT))
        for c in regs:
            with open(os.path.join(os.path.dirname(split.rstrip('/')),
                                   '..', '..', c[4]), encoding='utf-8') as fh:
                t = fh.read()
            o = OFF.search(t)
            if not o or o.group(2) != '32' or int(o.group(1), 16) != \
                    int(c[2], 16):
                die('%s: offset or length' % c[0])
            rw = by_field = 0
            for f in FIELD.finditer(t):
                hi = int(f.group(1))
                lo = int(f.group(2)) if f.group(2) else hi
                bits = ((1 << (hi - lo + 1)) - 1) << lo
                by_field |= (int(f.group(5), 16) << lo) & bits
                if f.group(4).strip() == 'R/W':
                    rw |= bits
            reset = int(c[6].rstrip('h'), 16)
            if reset != by_field:
                die('%s: register and field resets differ' % c[0])
            rows.append((base + int(c[2], 16), reset, rw, c[0]))
    print('/*\n * SPDX-License-Identifier: GPL-2.0-or-later\n *\n'
          ' * Generated by scripts/ti-j784s4-gpu-regs.py (limiter) from the'
          '\n * split of TI\'s register workbook J784S4_Registers_Public_'
          '20250808,\n * sheets %s:\n * %d 32-bit registers: address, '
          'reset (registers.tsv), R/W bits,\n * name.\n'
          ' * Do not edit; regenerate.\n */' %
          (' and '.join(m for m, _ in LIMITERS), len(rows)))
    for addr, reset, rw, name in sorted(rows):
        print('    { 0x%08x, 0x%08x, 0x%08x,\n      "%s" },' %
              (addr, reset, rw, name))


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in ('model', 'test', 'limiter'):
        die('usage: ti-j784s4-gpu-regs.py <split-dir> model|test|limiter')
    if sys.argv[2] == 'limiter':
        limiter(sys.argv[1])
        return
    (files, raw), tsv = from_files(sys.argv[1]), from_tsv(sys.argv[1])
    if len(files) != COUNT or sorted(files) != sorted(tsv):
        die('%d registers in the files, %d in registers.tsv, want %d' %
            (len(files), len(tsv), COUNT))
    for off, (name, _, _, _) in files.items():
        if tsv[off] != raw[off]:
            die('%s: the files and registers.tsv differ' % name)
        if off % 8 or off + 8 > SIZE:
            die('%s: offset 0x%x' % (name, off))
    print('/*\n * SPDX-License-Identifier: GPL-2.0-or-later\n *\n'
          ' * Generated by scripts/ti-j784s4-gpu-regs.py (%s) from the\n'
          ' * split of TI\'s register workbook J784S4_Registers_Public_'
          '20250808,\n * sheet %s:\n * %d 64-bit registers.' %
          (sys.argv[2], MODULE, COUNT))
    if sys.argv[2] == 'model':
        print(' * Offset, reset, stored (R/W) bits, write-only bits, name '
              '(after\n * %s).' % PREFIX)
    else:
        print(' * Offset, reset (registers.tsv; the fields\' for '
              'USC_DM_SLOTn), stored\n * bits, name.')
    print(' * Do not edit; regenerate.\n */')
    for off in sorted(files):
        name, reset, rw, wo = files[off]
        if sys.argv[2] == 'model':
            print('    { 0x%05x, 0x%016xULL, 0x%016xULL,\n'
                  '      0x%016xULL, "%s" },' % (off, reset, rw, wo, name))
        else:
            reset_tsv = tsv[off][1] if name not in WIDE else reset
            print('    { 0x%05x, 0x%016xULL, 0x%016xULL,\n      "%s" },' %
                  (off, reset_tsv, rw, name))


if __name__ == '__main__':
    main()
