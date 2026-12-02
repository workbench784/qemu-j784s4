#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate hw/display/cdns-mhdp8546-regs.c.inc from TI's J784S4 register
workbook (SPRUJ52 register sheet 102 (DSS_EDP0)), region
DSS_EDP_V2A_CORE_VP_REGS_APB (the MHDP8546 APB space at 0x0a000000).

Usage: ti-mhdp-gen-regs.py <sheet-dir> > hw/display/cdns-mhdp8546-regs.c.inc

One row per register: offset from 0x0a000000, count and stride, reset, and
the field access masks: R/W -> wmask, W -> wo (write-only, reads 0),
R -> read-only.  The last number of a row is the sheet line of the register.

Left out: IRAM/DRAM (0x10000/0x20000, plain RAM in the model), the rows at
0x30a00 and up (the DPTX PHY, beyond the dtb's 0x30a00 window: SERDES4's
model), and the formula blocks whose base the sheet does not give (clock
meter, audio, PIF).  Two formula blocks get the bases TI's Linux driver uses
(cdns-mhdp8546-core.h CDNS_SOURCE_VIDEO_IF(s) = 0xb00 + 0x20 s and
CDNS_DPTX_STREAM(s) = 0x3000 + 0x80 s), 4 instances each (CDNS_CFGS0
VIDEO_STREAM_NUMBER 4).
"""
import csv, glob, os, re, sys

REGION = 'DSS_EDP_V2A_CORE_VP_REGS_APB'
VIF = {'BND_HSYNC2VSYNC_P', 'HSYNC2VSYNC_F1_L1_P', 'HSYNC2VSYNC_F2_L1_P',
       'HSYNC2VSYNC_STATUS_P', 'HSYNC2VSYNC_POL_CTRL_P', 'DSC_CTRL_P'}
STREAM = {'MSA_HORIZONTAL_0_P', 'MSA_HORIZONTAL_1_P', 'MSA_VERTICAL_0_P',
          'MSA_VERTICAL_1_P', 'MSA_MISC_P', 'STREAM_CONFIG_P',
          'AUDIO_PACK_STATUS_P', 'VIF_STATUS_P', 'PCK_STUFF_STATUS_0_P',
          'PCK_STUFF_STATUS_1_P', 'INFO_PACK_STATUS_P', 'STREAM_CONFIG_2_P',
          'DP_HORIZONTAL_P', 'DP_VERTICAL_0_P', 'DP_VERTICAL_1_P',
          'DP_BLOCK_SDP_P', 'DP_MST_SLOT_ALLOCATE_P',
          'RATE_GOVERNING_CTRL_P', 'DP_FRAMER_PXL_REPR_P', 'DP_FRAMER_SP_P',
          'AUDIO_PACK_CONTROL_P', 'LINE_THRESH_P', 'DP_VB_ID_P',
          'DP_FIELDSEQ_3D_P', 'DP_FRONT_BACK_PORCH_P', 'DP_BYTE_COUNT_P'}
BLOCKS = {'vif': (0xb00, 0x20, VIF), 'stream': (0x3000, 0x80, STREAM)}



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


def hexval(v):
    v = v.strip()
    return int(v[:-1], 16) if v.endswith('h') else int(v or '0', 0)


def main():
    path = sheet_csv(sys.argv[1], 103)
    regs = []
    seen = set()
    cur = None
    with open(path, encoding='utf-8', newline='') as f:
        r = csv.reader(f)
        next(r)
        line = r.line_num
        for row in r:
            ln, line = line + 1, r.line_num
            if len(row) < 10 or row[3] != REGION:
                cur = None
                continue
            name = row[4][len(REGION) + 1:]
            if row[5] == '':
                cur = None
                if 'formula' in row[0]:
                    blk = [k for k, v in BLOCKS.items() if name in v[2]]
                    if not blk or name in seen:
                        continue
                    base, stride, _ = BLOCKS[blk[0]]
                    off = base + hexval(row[2])
                    cnt = 4
                else:
                    off = int(row[0].split('h')[0].replace(' ', ''), 16)
                    off -= 0x0a000000
                    cnt, stride = 1, 0
                    if off >= 0x30a00:
                        continue
                seen.add(name)
                cur = [off, cnt, stride, hexval(row[8]), 0, 0, ln, name]
                regs.append(cur)
                continue
            if cur is None or name != cur[7]:
                continue
            m = bits(row[5])
            if row[7] == 'R/W':
                cur[4] |= m
            elif row[7] == 'W':
                cur[5] |= m
    regs.sort()
    print('/* SPDX-License-Identifier: GPL-2.0-or-later */')
    print('/* Generated: do not edit; see scripts/ti-mhdp-gen-regs.py. */')
    print()
    print('/* cdns_mhdp_regs: generated from workbook sheet 102 (DSS_EDP0),'
          ' region')
    print(' * %s, by scripts/ti-mhdp-gen-regs.py */' % REGION)
    print('static const CdnsMhdpReg cdns_mhdp_regs[] = {')
    for off, cnt, stride, rst, wm, wo, ln, name in regs:
        print('    { 0x%05x, %d, 0x%03x, 0x%08x, 0x%08x, 0x%08x, %5d, "%s" },'
              % (off, cnt, stride, rst, wm, wo, ln, name))
    print('};')


if __name__ == '__main__':
    main()
