#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# The event bits of TI's J784S4 DMPAC0_INTD_0 (register workbook
# J784S4_Registers_Public_20250808, sheet 92_DMPAC0_INTD_0) for
# hw/misc/ti-k3-dmpac-intd.c, from the per-register split the project's
# tools/ti-doc-split.py makes (one .md per register; names and numbers only).
#
# Usage: ti-k3-dmpac-intd.py <sheet-dir> > hw/misc/ti-k3-dmpac-intd-regs.c.inc
#   e.g. <trm-split>/j784s4-registers-public-20250808/
#        093-92-dmpac0-intd-0
#
# Checks, else it stops: the sheet has 119 registers; every ENABLE,
# ENABLE_CLR, STATUS and STATUS_CLR register of the two lines (OUT_0, OUT_1)
# and both input sets (LEVEL, PULSE) sits at its place in the layout
# (ENABLE 0x100, ENABLE_CLR 0x300, STATUS 0x500, STATUS_CLR 0x700; + set
# 0x38 + line 0x1C + group 4) with reset 0, the fields of all sixteen
# registers of one group give the same bits, except that STATUS_CLR lacks
# the level-type inputs, whose STATUS fields are R (the others R/W1TS);
# ENABLE fields are R/W1TS and the _CLR fields R/W1TC; REVISION, EOI_REG, INTR_VECTOR_REG and
# the four INTR_VECTOR_REG_<set>_DMPAC_OUT_<n> are at 0x0, 0x10, 0x14 and
# 0xA80 + 4 (2 set + n).
import os
import re
import sys

PREFIX = 'DMPAC_INTD_0_CP_INTD_CFG_INTD_CFG_'
GROUPS = 7
FIELD = re.compile(r'^\| (\d+)(?::(\d+))? \| (\w+) \| ([^|]*?) \| '
                   r'([0-9A-Fa-f]+)h \|', re.M)
OFFSET = re.compile(r'^- Offset: 0x([0-9A-Fa-f]+) ', re.M)
RESET = re.compile(r'^- Reset: ([0-9A-Fa-f]+)h', re.M)
KINDS = (('ENABLE_REG', 0x100, 'R/W1TS'), ('ENABLE_CLR_REG', 0x300, 'R/W1TC'),
         ('STATUS_REG', 0x500, 'R/W1TS'), ('STATUS_CLR_REG', 0x700, 'R/W1TC'))
FIXED = {'REVISION': 0x0, 'EOI_REG': 0x10, 'INTR_VECTOR_REG': 0x14}


def fail(msg):
    sys.exit('ti-k3-dmpac-intd.py: ' + msg)


def read(d, name):
    try:
        with open(os.path.join(d, PREFIX + name + '.md')) as f:
            t = f.read()
    except OSError:
        fail('%s: not in the sheet' % name)
    off = int(OFFSET.search(t).group(1), 16)
    reset = int(RESET.search(t).group(1), 16)
    fields = []
    for hi, lo, fname, access, _ in FIELD.findall(t):
        if fname == 'RESERVED':
            continue
        fields.append((int(hi), int(lo or hi), fname, access.strip()))
    return off, reset, fields


def main():
    if len(sys.argv) != 2:
        fail('usage: ti-k3-dmpac-intd.py <sheet-dir>')
    d = sys.argv[1]
    regs = [f for f in os.listdir(d) if f.startswith(PREFIX)]
    if len(regs) != 119:
        fail('%d registers, expected 119' % len(regs))
    for name, want in FIXED.items():
        off, _, _ = read(d, name)
        if off != want:
            fail('%s at 0x%x' % (name, off))
    for s, sname in enumerate(('LEVEL', 'PULSE')):
        for n in range(2):
            off, _, _ = read(d, 'INTR_VECTOR_REG_%s_DMPAC_OUT_%d' % (sname, n))
            if off != 0xa80 + 4 * (2 * s + n):
                fail('INTR_VECTOR_REG_%s_DMPAC_OUT_%d at 0x%x'
                     % (sname, n, off))
    masks = []
    levels = []
    names = {}
    for k in range(GROUPS):
        got = {}
        level = None
        for kind, base, access in KINDS:
            for s, sname in enumerate(('LEVEL', 'PULSE')):
                for n in range(2):
                    reg = '%s_%s_DMPAC_OUT_%d_%d' % (kind, sname, n, k)
                    off, reset, fields = read(d, reg)
                    if off != base + 0x38 * s + 0x1c * n + 4 * k:
                        fail('%s at 0x%x' % (reg, off))
                    if reset:
                        fail('%s reset %x' % (reg, reset))
                    m = lv = 0
                    for hi, lo, fname, acc in fields:
                        if hi != lo:
                            fail('%s %s %d:%d' % (reg, fname, hi, lo))
                        if kind == 'STATUS_REG' and acc == 'R':
                            lv |= 1 << lo
                        elif acc != access:
                            fail('%s %s %s' % (reg, fname, acc))
                        m |= 1 << lo
                        if kind == 'STATUS_REG' and s == 0 and n == 0:
                            names[32 * k + lo] = re.sub(
                                r'^STATUS_LEVEL_DMPAC_OUT_0_', '', fname)
                    if kind == 'STATUS_REG':
                        if level is None:
                            level = lv
                        elif lv != level:
                            fail('%s level bits %08x, not %08x'
                                 % (reg, lv, level))
                    if got.setdefault(kind, m) != m:
                        fail('%s bits %08x, not %08x' % (reg, m, got[kind]))
        mask = got['ENABLE_REG']
        if got['ENABLE_CLR_REG'] != mask or got['STATUS_REG'] != mask:
            fail('group %d: ENABLE_CLR or STATUS bits differ' % k)
        if got['STATUS_CLR_REG'] != mask & ~level:
            fail('group %d: STATUS_CLR bits %08x, expected %08x'
                 % (k, got['STATUS_CLR_REG'], mask & ~level))
        masks.append(mask)
        levels.append(level)
    print('/*')
    print(' * SPDX-License-Identifier: GPL-2.0-or-later')
    print(' *')
    print(' * Generated by scripts/ti-k3-dmpac-intd.py from the split of TI\'s')
    print(' * register workbook J784S4_Registers_Public_20250808, sheet')
    print(' * 92_DMPAC0_INTD_0 (119 registers). Do not edit; regenerate.')
    print(' * The event bits of each group k (INTD input 32 k + bit): the')
    print(' * same in ENABLE, ENABLE_CLR, STATUS and STATUS_CLR of both lines')
    print(' * and both input sets.')
    print(' */')
    print('static const uint32_t dmpac_intd_group_mask[%d] = {' % GROUPS)
    for k, m in enumerate(masks):
        print('    0x%08x, /* group %d */' % (m, k))
    print('};')
    print()
    print('/* level-type inputs: STATUS read-only, no STATUS_CLR bit */')
    print('static const uint32_t dmpac_intd_group_level[%d] = {' % GROUPS)
    for k, m in enumerate(levels):
        print('    0x%08x, /* group %d */' % (m, k))
    print('};')
    print()
    print('/* the workbook\'s event name of each input (STATUS field) */')
    print('static const char *const dmpac_intd_event_name[%d] = {'
          % (32 * GROUPS))
    for ev in sorted(names):
        print('    [%d] = "%s",' % (ev, names[ev]))
    print('};')


if __name__ == '__main__':
    main()
