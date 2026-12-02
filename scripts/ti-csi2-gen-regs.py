#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate hw/misc/ti-j784s4-csi2-regs.c.inc from TI's J784S4 register
workbook (SPRUJ52 register sheets 74 (CSI_RX_IF0) and 98 (DPHY_RX0)).

Usage: ti-csi2-gen-regs.py <sheet-dir> > hw/misc/ti-j784s4-csi2-regs.c.inc
       ti-csi2-gen-regs.py <sheet-dir> tx > hw/misc/ti-j784s4-csi2tx-regs.c.inc
         (CSI_TX_IF, workbook sheet 75 (CSI_TX_IF0): TX_SHIM at 0x0000,
          VBUS2APB_WRAP CSI2TX_V2 at 0x4000, CP_INTD at 0x8000 of the
          0x04400000 window; its two ECC aggregator regions left out)

One row per register (arrays: count and stride from the sheet's formula):
offset from the block base (instance 0 address minus base), reset, and the
field access masks: R/W -> wmask, R/W1TC -> w1c, R/W1TS -> w1s, W -> wo
(write-only, reads 0), R / NONE -> read-only.  The last number
of a row is the sheet line of the register.  ecc_aggr rows (a separate
block at 0x02a30000) are left out.
"""
import csv, glob, os, re, sys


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

def parse(path, base, skip_regions):
    rows = []
    cur = None
    with open(path, encoding='utf-8') as f:
        r = csv.reader(f)
        h = next(r)
        prev = r.line_num
        for row in r:
            ln, prev = prev + 1, r.line_num
            d = dict(zip(h, row))
            if d['Region'] in skip_regions:
                continue
            if d['Bits'] == '':
                addr = int(row[0].split('h')[0].replace(' ', ''), 16)
                cnt, stride = 1, 0
                m = re.search(r'\(j \* ([0-9A-F]+)h\); where j = 0 to (\d+)',
                              d['Register Offset'])
                if m:
                    stride = int(m.group(1), 16)
                    cnt = int(m.group(2)) + 1
                elif d['Register Name'].startswith('CSI_RX_IF_CNTX_CNTL_'):
                    # The sheet gives no formula here; its description says
                    # "each of 32 possible channel contexts", and TI's Linux
                    # j721e-csi2rx.c:30 SHIM_DMACNTX(i) = 0x20 + i * 0x20.
                    cnt, stride = 32, 0x20
                cur = dict(off=addr - base, name=d['Register Name'],
                           reset=int(d['Reset'].rstrip('h'), 16),
                           wmask=0, w1c=0, w1s=0, wo=0, cnt=cnt,
                           stride=stride, line=ln)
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
    return rows

def emit(name, sheet, rows):
    print('/* %s: generated from %s by scripts/ti-csi2-gen-regs.py */' %
          (name, sheet))
    print('static const TIJ784S4CsiReg %s[] = {' % name)
    for r in rows:
        print('    { 0x%04x, %2d, 0x%03x, 0x%08x, 0x%08x, 0x%08x, 0x%08x, '
              '0x%08x, %4d, "%s" },' %
              (r['off'], r['cnt'], r['stride'], r['reset'], r['wmask'],
               r['w1c'], r['w1s'], r['wo'], r['line'], r['name']))
    print('};\n')

d = sys.argv[1]
which = sys.argv[2] if len(sys.argv) > 2 else 'rx'
print('/* SPDX-License-Identifier: GPL-2.0-or-later */')
print('/* Generated: do not edit; see scripts/ti-csi2-gen-regs.py. */\n')
if which == 'tx':
    emit('ti_csi2tx_regs', 'workbook sheet 75 (CSI_TX_IF0)',
         parse(sheet_csv(d, 76), 0x04400000,
               {'csi_tx_if_ECC_AGGR_CFG', 'csi_tx_if_ECC_AGGR_BYTE_CFG'}))
else:
    emit('ti_csi2rx_regs', 'workbook sheet 74 (CSI_RX_IF0)',
         parse(sheet_csv(d, 75), 0x04500000,
               {'ecc_aggr'}))
    emit('ti_dphy_rx_regs', 'workbook sheet 98 (DPHY_RX0)',
         parse(sheet_csv(d, 99), 0x04580000, set()))
