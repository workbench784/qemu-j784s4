#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate hw/misc/ti-dmsc-j784s4-mux.c.inc and check the clock engine's
mux links against TI's documents.

For every TISCI mux (TI's clocks page, as scripts/ti-dmsc-gen-tables.py
reads it) whose rows in TRM SPRUJ52E Table 5-35 name a CTRL_MMR select
(the Mux Select column, e.g. GPMC_CLKSEL[1:0]), the select is looked up
in TI's register workbook sheet 76 (CTRL_MMR0 / MCU_CTRL_MMR0 /
WKUP_CTRL_MMR0: address, field bits) and written as an LMUX() link:
select value v is TISCI parent clk + 1 + v (the generator's rule for the
Default Mux Value).  Each value's Table 5-35 source is checked against the
TISCI parent's name where both name a PLL HSDIV output, a SYSCLK0, HFOSC0/1
or CLK_12M_RC; a mux with a mismatch, a value with no TISCI parent, or a
select not in sheet 76 is reported and not linked.

Selects in _CTRL registers (TIMERn_CTRL CASCADE_EN, MCU_SPI1_CTRL,
USB0_CTRL) are linked too: hw/arm/ti-j784s4.c stores them.

Muxes linked by hand in hw/misc/ti-dmsc-j784s4-clk.c (an LMUX() line or a
TIDmscClkSel entry there) are compared, not emitted: the report says
whether the hand link has the register, shift, width and base TI gives.

usage: j784s4-mux-links.py TISCI_DIR CLK_DATA_C TRM_MD SHEET76_CSV CLK_C OUT
"""
import csv
import importlib.util
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
GEN = os.path.join(HERE, '..', '..', 'scripts', 'ti-dmsc-gen-tables.py')
DOMS = ('MAIN', 'MCU', 'WKUP')
ROW = re.compile(r'^ ([A-Z][A-Z0-9_]*)\s{2,}([A-Za-z0-9_\[\]:.]+)\s{2,}'
                 r'(\S+)\s+(\d+)\s+([A-Z][A-Z0-9_]*(?:\[[\d:]*\]?)?)\s+'
                 r'(-?\d+)\b')
DONE = re.compile(r'^[A-Z0-9_]+\[\d+(?::\d+)?\]$')


def sheet76(path):
    """Register name -> (domain, offset, {field: (lo, width)})."""
    regs = {}
    with open(path, newline='', encoding='utf-8') as f:
        for r in csv.DictReader(f):
            name = r['Register Name'].replace('CTRL_MMR_CFG0_', '')
            addr = [(d, r[k].strip()) for d, k in
                    zip(DOMS, ('CTRL_MMR0', 'MCU_CTRL_MMR0', 'WKUP_CTRL_MMR0'))
                    if r[k].strip()]
            if not addr or name.endswith('_PROXY'):
                continue
            d, a = addr[0]
            off = int(a.replace(' ', '').rstrip('h'), 16) & 0xffff
            e = regs.setdefault(name, (d, off, {}))
            if r['Bits'] and r['Access'].startswith('R/W'):
                b = [int(x) for x in r['Bits'].split(':')]
                hi, lo = b[0], b[-1]
                e[2][r['Field']] = (lo, hi - lo + 1)
    return regs


def sel_of(lines, ln):
    """The Mux Select text of Table 5-35 line @ln (1-based), unwrapped."""
    m = ROW.match(lines[ln - 1])
    if not m:
        return None, None
    sel, c = m.group(5).strip(), m.start(5)
    nx = lines[ln] if ln < len(lines) else ''
    # a select wrapped onto the next line, in its column
    if (not DONE.match(sel) and len(nx) > c and nx[c] != ' '
            and nx[c - 1] == ' ' and not re.match(r'^ [A-Z]', nx)):
        sel += nx[c:].split()[0]
    return sel, int(m.group(6))


def src_key(s):
    """A comparable key of a source name (Table 5-35's or TISCI's)."""
    s = s.upper()
    m = re.search(r'(MAIN|MCU)_(?:PLL_?)?(\d+)[._]HSDIV(?:OUT)?(\d)', s)
    if m:
        return 'PLL %s %s %s' % m.groups()
    m = re.search(r'(MAIN|MCU)_PLL(\d+)_HSDIV(\d)', s)
    if m:
        return 'PLL %s %s %s' % m.groups()
    m = re.search(r'(MAIN|WKUP)_0_CHIP_DIV1|(MAIN|MCU)_SYSCLK0', s)
    if m:
        return 'SYS ' + {'MCU': 'WKUP'}.get(m.group(m.lastindex),
                                            m.group(m.lastindex))
    m = re.search(r'HFOSC_?(\d)', s)
    if m:
        return 'HFOSC%s' % m.group(1)
    if 'RCOSC_12P5M' in s or 'CLK_12M_RC' in s:
        return 'RC12M'
    return None


def main():
    tisci, clk_data, trm, s76, clk_c, out = sys.argv[1:7]
    spec = importlib.util.spec_from_file_location('gen', GEN)
    gen = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gen)
    g = gen.Gen(tisci, clk_data, trm)
    lines = open(trm, encoding='utf-8').read().split('\n')
    regs = sheet76(s76)
    src = open(clk_c, encoding='utf-8').read()
    hand = {}
    for m in re.finditer(r'LMUX\((\d+), (\d+), (\w+), (0x[0-9a-f]+), (\d+), '
                         r'(\d+)\)', src):
        hand[int(m.group(1)), int(m.group(2))] = (
            m.group(3), int(m.group(4), 16), 0, int(m.group(5)),
            int(m.group(6)))
    for m in re.finditer(r'\{ (\d+), (\d+), TI_DMSC_LINK_MUX, 0, 0, '
                         r'TI_DMSC_REG_(\w+)_MMR, (0x[0-9a-f]+), (\d+), '
                         r'(\d+), (\d+) \}', src):
        hand[int(m.group(1)), int(m.group(2))] = (
            m.group(3), int(m.group(4), 16), int(m.group(5)),
            int(m.group(6)), int(m.group(7)))
    for m in re.finditer(r'MMCAN\((\d+)\)', src):
        n = int(m.group(1))
        hand[245 + n, 1] = ('MAIN', 0x8480 + 4 * n, 0, 2, 2)
    sels = set(int(x) for x in re.findall(r'(?:EVEN|RTI)\((\d+),', src))
    sels |= set(int(x) for x in re.findall(r'AFS\((\d+)\)', src))
    sels |= set(int(x) for x in re.findall(r'ODD\((\d+),', src))
    names = {(d, c): n for d, c, _, _, _, _, _, n, _ in g.table}
    rep, emit = [], []
    for d, c, np_, dp, flags, cls, rate, name, why in g.table:
        if 'MUX' not in flags:
            continue
        t = g.trm_rows(d, name) or []
        vals = {}
        for r in t:
            s, v = sel_of(lines, r['line'])
            if s and v >= 0:
                vals.setdefault(s, {})[v] = r
        if not vals:
            rep.append('%3d/%-3d %-46s no select in Table 5-35%s'
                       % (d, c, name[4:50],
                          ' (hand: %s)' % (hand.get((d, c)),)
                          if (d, c) in hand else ''))
            continue
        if len(vals) > 1:
            rep.append('%3d/%-3d %-46s several selects %s: not linked'
                       % (d, c, name[4:50], sorted(vals)))
            continue
        (s, vs), = vals.items()
        m = re.match(r'^([A-Z0-9_]+?)\s*(?:\[(\d+)(?::(\d+))?\])?$', s)
        reg = m.group(1)
        if reg not in regs:
            rep.append('%3d/%-3d %-46s %s: no such register in sheet 76'
                       % (d, c, name[4:50], s))
            continue
        dom, off, fields = regs[reg]
        if m.group(2):
            hi = int(m.group(2))
            lo = int(m.group(3)) if m.group(3) else hi
            shift, width = lo, hi - lo + 1
        else:
            f = [x for x in fields.items() if 'SEL' in x[0]]
            if len(f) != 1:
                rep.append('%3d/%-3d %-46s %s: field unclear %s'
                           % (d, c, name[4:50], s, sorted(fields)))
                continue
            shift, width = f[0][1]
        bad = []
        for v, r in sorted(vs.items()):
            p = c + 1 + v
            if p >= dp + np_ or p < dp:
                bad.append('value %d: no TISCI parent' % v)
                continue
            a, b = src_key(r['src']), src_key(names.get((d, p), ''))
            if a and b and a != b:
                bad.append('value %d: %s vs TISCI %s' % (v, r['src'],
                                                         names[d, p][4:]))
        line = '%3d/%-3d %-46s %s %s 0x%04x [%d:%d] base %d (l.%d)' % (
            d, c, name[4:50], s, dom, off, shift + width - 1, shift, c + 1,
            min(r['line'] for r in vs.values()))
        if bad:
            rep.append(line + ' MISMATCH ' + '; '.join(bad))
            continue
        if d in sels:
            rep.append(line + ' hand: a TIDmscClkSel (timer/RTI select)')
            continue
        if (d, c) in hand:
            h = hand.get((d, c))
            want = (dom, off, shift, width, c + 1)
            rep.append(line + (' hand: same' if h == want
                               else ' hand DIFFERS: %s' % (h,)))
            continue
        emit.append((d, c, dom, off, shift, width, c + 1, name, s))
        rep.append(line + ' linked')
    with open(out, 'w', encoding='utf-8') as f:
        f.write('/*\n * SPDX-' 'License-Identifier: GPL-2.0-or-later\n *\n'
                ' * Generated by tools/clk/j784s4-mux-links.py: the TISCI '
                'muxes whose TRM\n * Table 5-35 rows name a CTRL_MMR select '
                '(sheet 76 address and field),\n * as LMUXS(dev, clk, '
                'domain, offset, shift, width, parent of value 0).\n'
                ' * Do not edit; regenerate.\n */\n')
        for d, c, dom, off, sh, w, b, name, s in emit:
            f.write('    LMUXS(%d, %d, %s, 0x%04x, %d, %d, %d), /* %s */\n'
                    % (d, c, dom, off, sh, w, b, s[:24]))
    print('\n'.join(rep))
    print('muxes: linked %d; hand %d; report lines %d'
          % (len(emit), sum('hand' in x for x in rep), len(rep)))


if __name__ == '__main__':
    main()
