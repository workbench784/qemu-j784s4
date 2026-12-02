#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate hw/display/ti-j784s4-dsi-regs.c.inc from TI's J784S4 register
workbook (J784S4_Registers_Public_20250808, sheets 101 (DSS_DSI0) and
99 (DPHY_TX0), as CSV).

Usage: ti-dsi-gen-regs.py <sheet-dir> > hw/display/ti-j784s4-dsi-regs.c.inc

One row per register: offset from its block base (instance 0 address minus
base), reset, and the field access masks: R/W -> wmask, R/W1TC -> w1c,
R/W1TS -> w1s, W -> wo (write-only, reads 0), R / NONE -> read-only.  The
last number of a row is the sheet line of the register.  The DSI ECC
aggregator rows (region DSS_DSI_DSI_TOP_ECC_AGGR_SYS_CFG, 0x04700000) are
left out: hw/arm/ti-j784s4-periph-ecc.c.inc models that block.
"""
import csv, glob, os, sys



def sheet_csv(d, n):
    """The CSV export of workbook sheet n in folder d (its name starts
    with the sheet number, three digits)."""
    m = sorted(glob.glob(os.path.join(d, '%03d-*.csv' % n)))
    if len(m) != 1:
        sys.exit('workbook sheet %d: %d CSV files in %s' % (n, len(m), d))
    return m[0]

def bits(b):
    if ':' in b:
        hi, lo = (int(x) for x in b.split(':'))
    else:
        hi = lo = int(b)
    return ((1 << (hi - lo + 1)) - 1) << lo


def parse(path, col, base, region):
    rows = []
    cur = None
    with open(path, encoding='utf-8') as f:
        r = csv.reader(f)
        h = next(r)
        prev = r.line_num
        for row in r:
            ln, prev = prev + 1, r.line_num
            d = dict(zip(h, row))
            if d['Region'] != region:
                continue
            if d['Bits'] == '':
                addr = int(d[col].split('h')[0].replace(' ', ''), 16)
                cur = dict(off=addr - base, name=d['Register Name'],
                           reset=int(d['Reset'].rstrip('h'), 16),
                           wmask=0, w1c=0, w1s=0, wo=0, line=ln)
                rows.append(cur)
                continue
            m = bits(d['Bits'])
            a = d['Access']
            if a == 'R/W':
                cur['wmask'] |= m
            elif a == 'R/W1TC':
                cur['w1c'] |= m
            elif a == 'R/W1TS':
                cur['w1s'] |= m
            elif a == 'W':
                cur['wo'] |= m
            elif a not in ('R', 'NONE'):
                sys.exit('%s: unknown access %s' % (d['Register Name'], a))
    return rows


def emit(name, sheet, rows, prefix):
    print('/* %s: generated from %s by scripts/ti-dsi-gen-regs.py */' %
          (name, sheet))
    print('static const TIJ784S4DsiReg %s[] = {' % name)
    for r in rows:
        n = r['name']
        if n.startswith(prefix):
            n = n[len(prefix):]
        print('    { 0x%03x, 0x%08x, 0x%08x, 0x%08x, 0x%08x, 0x%08x, '
              '%4d, "%s" },' %
              (r['off'], r['reset'], r['wmask'], r['w1c'], r['w1s'],
               r['wo'], r['line'], n))
    print('};\n')


d = sys.argv[1]
dsi = sheet_csv(d, 102)
dphy = sheet_csv(d, 100)
print('/* SPDX-License-Identifier: GPL-2.0-or-later */')
print('/* Generated: do not edit; see scripts/ti-dsi-gen-regs.py. */\n')
emit('ti_dsi_regs', 'workbook sheet 101 (DSS_DSI0)',
     parse(dsi, 'DSS_DSI0', 0x04800000, 'DSI_TOP_VBUSP_CFG_DSI_0_DSI'),
     'DSI_TOP_VBUSP_CFG_DSI_0_DSI_')
emit('ti_dsi_wrap_regs', 'workbook sheet 101 (DSS_DSI0)',
     parse(dsi, 'DSS_DSI0', 0x04710000, 'dsi'), 'DSS_DSI_')
emit('ti_dphy_tx_regs', 'workbook sheet 99 (DPHY_TX0)',
     parse(dphy, 'DPHY_TX0', 0x04480000, 'DPHY_TX'), 'DPHY_TX_')
