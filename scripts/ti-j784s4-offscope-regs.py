#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Generate hw/arm/ti-j784s4-offscope-regs.c.inc: the register names and
# addresses of the J784S4 blocks that are out of the model's scope
# (GPU, PCIe, USB, UFS, display, audio, I3C, PVU,
# debug and trace, the video codec, the C7x beyond its boot and messaging
# path, GPMC/ELM, eQEP; hw/arm/ti-j784s4-offscope.c names the register in
# its alarm), from registers.tsv, the register index of TI's workbook
# J784S4_Registers_Public_20250808 that the project's
# tools/ti-doc-split.py makes (columns register, module, offset,
# instance_addresses, file, region, reset, source). Only facts are taken:
# register name and address. Vision (VPAC, DMPAC, CSI-RX) is left out: its
# alarm is once per block and names no register.
#
# Output, sorted by address: one row per register instance: address, the
# stride and count of a register array ("+ (j * Nh); where j = 0 to Md";
# stride 0, count 1 for one register; an array TI gives no formula for is
# its first entry only), the index of the name's prefix (TI's region name,
# the "region" column, which most names start with; -1: none) and the rest
# of the name. Left out: VIRT_ALIAS_n copies (the alarm folds their
# addresses onto the base window), PCIe's DATA_MEM windows (memory, not
# registers), and the regions the alarm does not cover (ECC aggregators,
# error injection, DMSC firewalls; ti-j784s4-offscope.c). Of a module in
# ONLY_REGION only the regions that match: sheet 29 (C71SS3) repeats DRU7's
# registers (sheet 66) and names the C7x firewalls (system firmware's).
# The C7x DRUs are named by sheets 63-66 (DRU4-7), the MSMC1_CFGS0 blocks
# by sheet 30 (C71SS0) and 29 (C71SS3): TI's workbook gives no C71SS1/2
# instance of them (the alarm names those by C71SS0's rows).
#
# Usage: ti-j784s4-offscope-regs.py <registers.tsv> > OUT.c.inc

import hashlib
import re
import sys

MODULES = [
    '128_GPU_BXS464_WRAP0_GPU_SS_0',            # GPU
    '217_PCIE0',                                # PCIe (PCIE0-3)
    '245_USB0',                                 # USB
    '244_UFS0',                                 # UFS
    '100_DSS0', '101_DSS_DSI0', '102_DSS_EDP0', '99_DPHY_TX0',  # display
    '156_MCASP0', '4_atl0',                     # audio
    '132_MCU_I3C0',                             # I3C (MCU_I3C0/1)
    '198_NAVSS0_PVU_0', '199_NAVSS0_PVU_1',     # PVU
    '60_COMPUTE_CLUSTER0_DEBUG_WRAP_', '80_DEBUGSS0',      # debug, trace
    '81_DEBUGSS_WRAP0', '24_CCDEBUGSS0', '239_STM0', '72_CPT2_AGGR1',
    '82_DEBUGSUSPENDRTR0',
    '28_CODEC0',                                # video codec (CODEC0/1)
    '30_COMPUTE_CLUSTER0_C71SS0', '29_COMPUTE_CLUSTER0_C71SS3',  # C7x
    '63_COMPUTE_CLUSTER0_DRU4', '64_COMPUTE_CLUSTER0_DRU5',
    '65_COMPUTE_CLUSTER0_DRU6', '66_COMPUTE_CLUSTER0_DRU7',
    '127_GPMC0', '112_ELM0',                    # GPMC/ELM
    '114_EQEP0',                                # eQEP (EQEP0-2)
]
ONLY_REGION = {
    '29_COMPUTE_CLUSTER0_C71SS3': re.compile(r'MSMC1_CFGS0$'),
}
OFF = re.compile(r'^0x([0-9A-F]+)(?: \+ \(j \* ([0-9A-F]+)h\); '
                 r'where j = 0 to (\d+)d)?$')
INST = re.compile(r'(\S+?)=(?:0x([0-9A-Fa-f]+)|'
                  r'((?:[0-9A-F]{4} )*[0-9A-F]{4})h \+ formula)(?=\s|$)')
SKIP_NAME = re.compile(r'VIRT_ALIAS_\d+_|_DATA_MEM')
SKIP_REGION = re.compile(r'ECC_AGGR|_INJ_CFG|_DMSC_')


def main():
    path = sys.argv[1]
    data = open(path, 'rb').read()
    lines = data.decode('utf-8').splitlines()
    head = lines[0].split('\t')
    assert head[:4] == ['register', 'module', 'offset',
                        'instance_addresses'] and head[5] == 'region', head
    want = set(MODULES)
    seen_mod = set()
    rows = set()
    for line in lines[1:]:
        f = line.split('\t')
        if f[1] not in want:
            continue
        seen_mod.add(f[1])
        name, region = f[0], f[5]
        if SKIP_NAME.search(name) or SKIP_REGION.search(region):
            continue
        if f[1] in ONLY_REGION and not ONLY_REGION[f[1]].search(region):
            continue
        m = OFF.match(f[2])
        if not m:
            raise SystemExit(f'{name}: offset {f[2]!r} not understood')
        stride = int(m.group(2), 16) if m.group(2) else 0
        count = int(m.group(3)) + 1 if m.group(3) else 1
        insts = INST.findall(f[3])
        if not insts:
            raise SystemExit(f'{name}: instances {f[3]!r} not understood')
        for _, one, form in insts:
            if one:
                rows.add((int(one, 16), 0, 1, region, name))
            else:
                rows.add((int(form.replace(' ', ''), 16), stride, count,
                          region, name))
    missing = want - seen_mod
    if missing:
        raise SystemExit(f'modules not in {path}: {sorted(missing)}')
    prefixes = sorted({r[3] for r in rows if r[4].startswith(r[3] + '_')})
    pidx = {p: i for i, p in enumerate(prefixes)}
    sha = hashlib.sha256(data).hexdigest()
    out = sys.stdout
    out.write('/*\n'
              ' * SPDX-License-Identifier: GPL-2.0-or-later\n'
              ' *\n'
              ' * Generated by scripts/ti-j784s4-offscope-regs.py from '
              'registers.tsv\n'
              ' * (TI\'s workbook J784S4_Registers_Public_20250808), '
              'SHA-256\n'
              f' * {sha}:\n'
              f' * {len(rows)} register instances of the modules\n')
    mods = ' '.join(MODULES)
    words = mods.split()
    cur = ' *'
    for w in words:
        if len(cur) + 1 + len(w) > 76:
            out.write(cur + '\n')
            cur = ' *'
        cur += ' ' + w
    out.write(cur + '.\n')
    out.write(' * Name prefixes (TI\'s region names); rows: address, array '
              'stride and\n'
              ' * count, prefix index (-1 none), rest of the name.\n'
              ' * Do not edit; regenerate.\n'
              ' */\n')
    out.write('static const char *const offscope_reg_prefix[] = {\n')
    for p in prefixes:
        out.write(f'    "{p}",\n')
    out.write('};\n\nstatic const TIJ784S4OffscopeReg offscope_regs[] = {\n')
    for addr, stride, count, region, name in sorted(rows):
        if region in pidx and name.startswith(region + '_'):
            i, rest = pidx[region], name[len(region) + 1:]
        else:
            i, rest = -1, name
        out.write(f'    {{ 0x{addr:010x}ULL, 0x{stride:x}, {count}, {i}, '
                  f'"{rest}" }},\n')
    out.write('};\n')


if __name__ == '__main__':
    main()
