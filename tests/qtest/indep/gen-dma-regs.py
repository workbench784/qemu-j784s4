#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Generates dma-indep-regs.h from TI's register workbook (SPRUJ52E,
# J784S4_Registers_Public_20250808.xlsx, as CSV under downloads/), for
# the independent DMA tests.  Run with python3 -I:
#   python3 -I gen-dma-regs.py <workbook-csv-dir> > dma-indep-regs.h
# Per register: address of instance 0 (and of the last instance for
# arrays), the workbook reset value, the mask of plain R/W bits, and a
# flag when a field has another access type (W1TS, W1TC, NA/W, R/WTD):
# those registers are read-checked only; their side effects have their
# own cases.  Strides of the arrays (the workbook gives "+ formula") are
# from the region sizes in SPRUJ52E Table 2-1 / 2-6 and TI's drivers.
import csv, glob, os, re, sys


def sheet_csv(d, n):
    """The CSV export of workbook sheet n in folder d (its name starts
    with the sheet number, three digits)."""
    m = sorted(glob.glob(os.path.join(d, '%03d-*.csv' % n)))
    if len(m) != 1:
        sys.exit('workbook sheet %d: %d CSV files in %s' % (n, len(m), d))
    return m[0]

d = sys.argv[1]
# sheet, base-address regex (non-alias instance), name-prefix to strip,
# array strides: list of (register-name regex, stride, count)
SHEETS = [
 (210, r'^(30B0|30C0|3115|3400|3500)', 'NAVSS0_UDMAP',
  [(r'_TCHAN_TCHAN_', 0x100, 85), (r'_RCHAN_RCHAN_', 0x100, 82),
   (r'_TCHANRT_', 0x1000, 85), (r'_RCHANRT_', 0x1000, 82)]),
 (211, r'^30D0', 'NAVSS0_UDMAP', [(r'RFLOW', 0x40, 224)]),
 (209, r'^(284A|284C|285C|2A80|2AA0)', 'MCU_UDMAP',
  [(r'_TCHAN_TCHAN_', 0x100, 48), (r'_RCHAN_RCHAN_', 0x100, 48),
   (r'_TCHANRT_', 0x1000, 48), (r'_RCHANRT_', 0x1000, 48)]),
 (202, r'^(3108|3116|3200|3C00|4587)', 'NAVSS0_RINGACC',
  [(r'CFG_RING_', 0x100, 1024), (r'_MON_', 0x1000, 32), (r'_RT_', 0x1000, 1024),
   (r'ISC_RING', 0, 1)]),
 (201, r'^(2844|285D|2A28|2B80|4582)', 'MCU_RINGACC',
  [(r'CFG_RING_', 0x100, 286), (r'_MON_', 0x1000, 32), (r'_RT_', 0x1000, 286),
   (r'ISC_RING', 0, 1)]),
 (194, r'^(3112|3300 000|3340)', 'NAVSS0_PROXY',
  [(r'PROXY_CTL|PROXY_STATUS', 0x1000, 64), (r'EVT_REG', 0x1000, 64)]),
 (193, r'^(2859|2A50 000|2A58)', 'MCU_PROXY',
  [(r'PROXY_CTL|PROXY_STATUS', 0x1000, 64), (r'EVT_REG', 0x1000, 64)]),
 (196, r'^31F7', 'NAVSS0_PSILCFG', []),
 (195, r'^2A26', 'MCU_PSILCFG', []),
 (198, r'^3117', 'NAVSS0_PSILSS', []),
 (197, r'^285E', 'MCU_PSILSS', []),
 (155, r'^0340', 'USART_PSILSS', []),
 (72, r'^0340', 'CPSW_PSILSS', []),
 (84, r'^0340', 'DEBUG_PSILSS', []),
 (74, r'^0341', 'CSI_PSILSS', []),
 (95, r'^0341', 'DMPAC_VPAC_PSILSS', []),
 (165, r'^(311A|3584|3588|3590|35C0|35D0|35E0)', 'BCDMA',
  [(r'_TCHAN_TCHAN_', 0x100, 16), (r'_RCHAN_RCHAN_', 0x100, 32), (r'_RING_RING_', 0x100, 48),
   (r'_TCHANRT_', 0x1000, 16), (r'_RCHANRT_', 0x1000, 32), (r'_RINGRT_', 0x2000, 48)]),
 (219, r'^027E', 'PDMA_ECC', []),
 (212, r'^2838 1', 'MCU_UDMASS_ECC', []),
]
# registers whose write has a documented side effect beyond storing:
# never written by the generic case (their behaviour has its own cases)
NOWRITE = r'(RT_CTL_j|RCHANRT_CTL_j|TCHANRT_CTL_j|PSILCFG0_CFG_PROXY_CMDA|PROXY_CFG0_PROXY_CMDA|' \
          r'CFG0_PROXY_CMDA|_DATA_j_k|FIFO_|ISC_RING_CONTROL_j|PEER\d+_j|SWTRIG|DBGADDR|VECTOR|' \
          r'RINGRT_|_DB_j|STDATA|EOI)'
SKIPNAME = r'(PEER([1-9]|1[0-5])_j|STDATA_j_k|RESERVED_SVBUS|PROXY_BUF_DATA|_DATA_j_k|FIFO_)'

def addr_of(s):
    return int(s.replace('h', '').replace(' ', '').split('+')[0], 16)

out = []
for f, basere, tag, strides in SHEETS:
    with open(sheet_csv(d, f), newline='', encoding='utf-8') as fh:
        r = csv.reader(fh); hdr = next(r); ix = {h: i for i, h in enumerate(hdr)}
        regs = {}
        order = []
        for row in r:
            g = lambda k: row[ix[k]].strip() if k in ix and ix[k] < len(row) else ''
            if not re.match(basere, row[0]):
                continue
            name = g('Register Name')
            if re.search(SKIPNAME, name):
                continue
            key = (row[0], name)
            if not g('Bits'):
                if key in regs:
                    continue
                regs[key] = dict(addr=addr_of(row[0]), name=name, reset=g('Reset'),
                                 length=g('Length'), rw=0, special=False, fields=[])
                order.append(key)
                continue
            if key not in regs:
                continue
            reg = regs[key]
            bits = g('Bits'); acc = g('Access')
            if any(b == bits for b, _ in reg['fields']):
                continue
            reg['fields'].append((bits, acc))
            m = re.match(r'(\d+)(?::(\d+))?$', bits)
            hi = int(m.group(1)); lo = int(m.group(2) or m.group(1))
            mask = ((1 << (hi - lo + 1)) - 1) << lo
            if acc == 'R/W':
                reg['rw'] |= mask
            elif acc not in ('R', 'NONE', 'R/NA'):
                reg['special'] = True
    for key in order:
        reg = regs[key]
        if reg['length'] != '32':
            continue
        rst = int(reg['reset'].rstrip('h') or '0', 16) & 0xffffffff
        short = re.sub(r'^.*?(UDMAP0_|RINGACC0_|PROXY0_|PROXY_|PSILCFG0_|PSILSS0_|PSILSS_|BCDMA0_|PDMA_REGS_|ECCAGGR0_|CFG0_)', '', reg['name'])
        cnt, stride = 1, 0
        for rx, st, n in strides:
            if re.search(rx, reg['name']):
                cnt, stride = n, st
                break
        flags = []
        if reg['special']:
            flags.append('RF_SPECIAL')
        if re.search(NOWRITE, reg['name']):
            flags.append('RF_NOWRITE')
        out.append('    { "%s_%s", 0x%xULL, 0x%x, %d, 0x%08xu, 0x%08xu, %s },'
                   % (tag, short, reg['addr'], stride, cnt, rst, reg['rw'],
                      ' | '.join(flags) or '0'))

print('/* SPDX-License-Identifier: GPL-2.0-or-later */')
print('/* Generated by gen-dma-regs.py from SPRUJ52E\'s register workbook')
print(' * (J784S4_Registers_Public_20250808): do not edit by hand. */')
print('typedef struct DmaReg {')
print('    const char *name;')
print('    uint64_t addr;      /* instance 0 */')
print('    uint32_t stride;    /* array stride, 0 for a single register */')
print('    uint32_t count;     /* instances (channels, rings, threads) */')
print('    uint32_t reset;     /* workbook reset value */')
print('    uint32_t rw;        /* plain R/W bits */')
print('    uint32_t flags;')
print('} DmaReg;')
print('#define RF_SPECIAL 1   /* a field is W1TS/W1TC/NA-W/R-WTD */')
print('#define RF_NOWRITE 2   /* writing it has a side effect: read only here */')
print('static const DmaReg dma_regs[] = {')
print('\n'.join(out))
print('};')
