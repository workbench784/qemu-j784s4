#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Copyright (c) 2026 Vectorfield

"""Generate the J784S4 device-to-LPSC table for QEMU's TI DMSC model.

Writes hw/misc/ti-dmsc-j784s4-psc.c: for each TISCI device id, the LPSCs
(PSC instance, power domain, LPSC index) that TRM SPRUJ52E section 5.2.2
gives for it, and for each power domain whether the TRM says it "can be
disabled".

Input, only parsed (never executed), no network access:

  - TRM SPRUJ52E as text (tools/ti-doc-md.py's conversion), the file
    06-5-device-configuration/01-5-2-power.md, Tables 5-11 (PSC0, the
    MAIN one at 0x00400000), 5-12 (BOLTON_PSC0, 0x00420000) and 5-13
    (WKUP_PSC0, 0x42000000), "Power Management Device Level Layout":
    columns PD Index, LPSC Index, PD can be disabled, Components
    controlled by LPSC. SHA-256 of the file used:
    54c2696e43471c663bbd446fa640cb37c0c7316e1562964556bf42ac2fe09fef
  - TI's TISCI 12.02.03 J784S4 devices page as text
    (5_soc_doc/j784s4/devices.html, soc_devices.txt): device id and name.
    SHA-256 fcc4d9ba13a386d417853a3c76a684c6b611c2638144ed888407399a17a07d3c

A TRM component maps to the TISCI device of the same name (J784S4_DEV_
prefix dropped); ALIASES and BY_LPSC_NAME below are the readings where the
two names differ, each said where it is made. Components with no TISCI
device are reported and left out.

Run it with the Python interpreter in isolated mode, from the QEMU tree:

  python3 -I scripts/ti-dmsc-gen-psc.py POWER_MD SOC_DEVICES_TXT \\
      -o hw/misc/ti-dmsc-j784s4-psc.c [--report]
"""

import argparse
import re
import sys

TABLES = {'5-11': 'main', '5-12': 'bolton', '5-13': 'wkup'}
# TI U-Boot's numbering (arch/arm/mach-k3/r5/j784s4/dev-data.c soc_psc_list)
PSC_NUM = {'wkup': 0, 'bolton': 1, 'main': 2}

# TRM component name -> TISCI device name(s), where they differ. Readings.
ALIASES = {
    'DSI0': ['DSS_DSI0'],
    'CSI_TX_IF_V2_0': ['CSI_TX_IF0'],
    'CSI_TX_IF_V2_1': ['CSI_TX_IF1'],
    # The C7x LPSCs 74, 76, 89, 91 name "COMPUTE_CLUSTER0_C71SS0_n": the
    # TISCI C71SSn subsystem, its core and its MMA (LPSC names C71x_0/1,
    # c66x_0/1; TISCI's processors page: C71SSn_CORE0 is processor 0x30+n)
    'COMPUTE_CLUSTER0_C71SS0_0': ['COMPUTE_CLUSTER0_C71SS0',
                                  'COMPUTE_CLUSTER0_C71SS0_CORE0',
                                  'COMPUTE_CLUSTER0_C71SS0_MMA_0'],
    'COMPUTE_CLUSTER0_C71SS0_1': ['COMPUTE_CLUSTER0_C71SS1',
                                  'COMPUTE_CLUSTER0_C71SS1_CORE0',
                                  'COMPUTE_CLUSTER0_C71SS1_MMA_0'],
    'COMPUTE_CLUSTER0_C71SS0_2': ['COMPUTE_CLUSTER0_C71SS2',
                                  'COMPUTE_CLUSTER0_C71SS2_CORE0',
                                  'COMPUTE_CLUSTER0_C71SS2_MMA_0'],
    'COMPUTE_CLUSTER0_C71SS0_3': ['COMPUTE_CLUSTER0_C71SS3',
                                  'COMPUTE_CLUSTER0_C71SS3_CORE0',
                                  'COMPUTE_CLUSTER0_C71SS3_MMA_0'],
    # page footers run into the text conversion's last component
    'RTI16DeviceConfiguration': ['RTI16'],
    'MCU_PBIST2DeviceConfigurationn': ['MCU_PBIST2'],
    '-ceConfiguration': [],
    'GPU_BXS464_WRAP0_GPU_SS_0': ['J7AEP_GPU_BXS464_WRAP0_GPU_SS_0'],
    'GPU_BXS464_WRAP0_DFT_EMBED_PBIST_0':
        ['J7AEP_GPU_BXS464_WRAP0_DFT_EMBED_PBIST_0'],
    'K3_VPU_WAVE521CL0': ['CODEC0'],
    'K3_VPU_WAVE521CL1': ['CODEC1'],
    'MCU_ADC_0': ['MCU_ADC12FC_16FFC0'],
    'MCU_ADC_1': ['MCU_ADC12FC_16FFC1'],
    # Table 5-11 rows 78 and 79: LPSC_A72_cluster_0 lists "PBIST A72SS0",
    # LPSC_A72_cluster_0_PBIST lists "A72SS0": the components are swapped
    # against the LPSC names (cluster 1, rows 82/83, is the other way).
    # TI U-Boot's dev-data.c gives device 198 (A72SS0) LPSC 78, as the
    # names do: LPSC 78 is A72SS0 (SWAP below), 79 its PBIST.
}
SWAP = {('main', 78): ['A72SS0'], ('main', 79): []}
# LPSCs whose row names no component, mapped by the LPSC name (readings)
BY_LPSC_NAME = {
    ('main', 63): ['CPSW_9XUSS_J7AM0'],         # LPSC_9GSS, PD_9GSS
    ('main', 26): ['UFS0'],                     # LPSC_UFS_0
    ('main', 88): ['J7AEP_GPU_BXS464_WRAP0_GPUCORE_0'],   # LPSC_gpucore
}

ROW = re.compile(r'^\s*VD_\S+\s+(\S+)\s+(?:\S+\s+)?(\d+)\s+(LPSC_\S*)\s*'
                 r'(\d+)\s+(Yes|No)\b(.*)$')


def parse_trm(path):
    lines = open(path, encoding='utf-8', errors='replace').read().split('\n')
    cur = None
    rows = []
    row = None
    col = None
    for n, line in enumerate(lines, start=1):
        m = re.search(r'Table (5-1[123])\. ', line)
        if m:
            cur = TABLES[m.group(1)]
            continue
        if line.startswith('#'):        # 5.2.3, the section after 5-13
            if cur == 'wkup':
                break
            continue
        if cur is None or line.startswith('<!--') or 'www.ti.com' in line:
            continue
        m = ROW.match(line)
        if m:
            if row:
                rows.append(row)
            rest = m.group(6).strip()
            col = line.find(rest) if rest else len(line)
            row = dict(psc=cur, pd=int(m.group(2)), lpsc=int(m.group(4)),
                       name=m.group(3), canoff=m.group(5) == 'Yes',
                       text=[rest], line=n)
            continue
        if row is None or not line.strip():
            continue
        if ('VD Name' in line or 'Table' in line or 'controlled' in line or
                'Column C' in line or line.strip() in ('LPSC', 'disabled')):
            continue
        piece = line[col - 3:].strip() if len(line) > col - 3 else ''
        if piece:
            row['text'].append(piece)
    if row:
        rows.append(row)
    for r in rows:
        s = ''
        for p in r['text']:
            if not p:
                continue
            if s and not s.endswith(','):
                s += p                  # a name broken over two lines
            else:
                s += (' ' if s else '') + p
        s = re.sub(r'\([^)]*\)', '', s)
        comps = [c.replace(' ', '') for c in s.split(',')]
        r['comps'] = [re.sub(r'^DEV_', '', c) for c in comps
                      if c and c not in ('-', '--')]
    return rows


def parse_devices(path):
    lines = open(path, encoding='utf-8').read().split('\n')
    devs = {}
    for i, line in enumerate(lines):
        m = re.match(r'^J784S4_DEV_(\S+) \|', line)
        if m:
            devs[m.group(1)] = int(re.match(r'^\|(\d+) \|',
                                            lines[i - 1]).group(1))
    return devs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('power_md')
    ap.add_argument('soc_devices')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--report', action='store_true')
    a = ap.parse_args()
    rows = parse_trm(a.power_md)
    devs = parse_devices(a.soc_devices)
    for p, want in (('main', 128), ('bolton', 27), ('wkup', 22)):
        got = sorted(r['lpsc'] for r in rows if r['psc'] == p)
        if got != list(range(want)):
            sys.exit('%s: LPSCs %s, want 0-%d' % (p, got, want - 1))
    ents = []
    skipped = []
    pd_off = {0: 0, 1: 0, 2: 0}
    for r in rows:
        if r['canoff']:
            pd_off[PSC_NUM[r['psc']]] |= 1 << r['pd']
        key = (r['psc'], r['lpsc'])
        names = []
        if key in SWAP:
            names = list(SWAP[key])
        else:
            for c in r['comps']:
                names += ALIASES.get(c, [c])
        names += BY_LPSC_NAME.get(key, [])
        for nm in names:
            if nm not in devs:
                skipped.append((r['psc'], r['lpsc'], nm))
                continue
            ents.append((devs[nm], PSC_NUM[r['psc']], r['pd'], r['lpsc'],
                         nm, r['line']))
    ents.sort()
    out = []
    w = out.append
    w('/*')
    w(' * TI DMSC model: J784S4 devices and their LPSCs')
    w(' *')
    w(' * Copyright (c) 2026 Vectorfield')
    w(' *')
    w(' * SPDX-License-Identifier: GPL-2.0-or-later')
    w(' *')
    w(' * Generated by scripts/ti-dmsc-gen-psc.py (see it for the inputs and')
    w(' * their hashes): TRM SPRUJ52E 5.2.2 Tables 5-11 (PSC0, MAIN), 5-12')
    w(' * (BOLTON_PSC0) and 5-13 (WKUP_PSC0), "Components controlled by')
    w(' * LPSC", matched by name to TI\'s TISCI 12.02.03 J784S4 device ids.')
    w(' * PSC numbers as TI U-Boot\'s r5/j784s4/dev-data.c: 0 WKUP_PSC0,')
    w(' * 1 BOLTON_PSC0, 2 PSC0; its 34 device entries agree with this table')
    w(' * except device 198 A72SS0, where the TRM\'s rows 78/79 disagree with')
    w(' * their own LPSC names and U-Boot\'s LPSC 78 is taken (the script).')
    w(' * %d entries for %d devices; TISCI devices not here have no LPSC in'
      % (len(ents), len({e[0] for e in ents})))
    w(' * the TRM (wrappers, _VD pseudo devices, BOARD0, ...).')
    w(' * Do not edit by hand.')
    w(' */')
    w('#include "qemu/osdep.h"')
    w('#include "hw/misc/ti-dmsc-soc.h"')
    w('')
    w('const TIDmscPscDev ti_dmsc_j784s4_psc_devs[] = {')
    for d, p, pd, l, nm, ln in ents:
        w('    { %3d, %d, %2d, %3d },   /* %s, l.%d */' % (d, p, pd, l, nm, ln))
    w('};')
    w('')
    w('const size_t ti_dmsc_j784s4_num_psc_devs =')
    w('    ARRAY_SIZE(ti_dmsc_j784s4_psc_devs);')
    w('')
    w('/* Power domains the TRM says "can be disabled", per PSC */')
    w('const uint64_t ti_dmsc_j784s4_psc_pd_off[3] = {')
    for p in range(3):
        w('    0x%016xULL,' % pd_off[p])
    w('};')
    open(a.output, 'w').write('\n'.join(out) + '\n')
    if a.report:
        print('%d entries, %d devices; skipped: %s'
              % (len(ents), len({e[0] for e in ents}), skipped))


if __name__ == '__main__':
    main()
