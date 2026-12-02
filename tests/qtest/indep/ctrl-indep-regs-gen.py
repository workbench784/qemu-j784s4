#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate ctrl-indep-regs.h, the register table of the independent CTRL_MMR
tests (tests/qtest/indep/ctrl-indep-test.c), from TI's register workbook.

    python3 -I ctrl-indep-regs-gen.py <CSV of workbook sheet 76 (CTRL_MMR0)> > ctrl-indep-regs.h

Input: sheet 76_CTRL_MMR0 of J784S4_Registers_Public_20250808.xlsx (SPRUJ52E),
as converted to CSV by the project's tools/ti-doc-md.py (the CSV itself is TI's
and is not committed). Columns: the three instance bases (CTRL_MMR0,
MCU_CTRL_MMR0, WKUP_CTRL_MMR0; the filled one names the instance), Length,
Register Offset, Region, Register Name, Bits, Field, Access, Reset, Reset
Value Type, Description, First_Row (1 on a register's header row).

Only facts go into the header: offsets, names, reset values and access masks.
No description text is copied. Per register:
  reset  the register's reset value (header row)
  known  bits whose reset is defined: fields with a numeric reset and not
         "efuse", plus the reserved (NONE) bits, which read as the header's
         value; fields with reset X or efuse are left out
  rw r w1ts w1tc w   bit masks of the fields with that access
  flags  see CTRL_F_* below: which generic checks a register is left out of,
         by name, and why (each has a dedicated case in the test, or cannot be
         tested from what TI documents)
Proxy1 copies (*_PROXY, CLAIMREG_Px_Ry) are not listed; the generator checks
that each register has one at +0x2000 in its partition with the same reset.
Workbook quirk: JTAG_USER_ID (WKUP 0x18, TRM Table 1-2) has no header row, its
fields follow JTAGID's; the overlapping fields are dropped from JTAGID and
the register is tested by hand from Table 1-2.
"""
import csv
import re
import sys

INST = {0: 'CTRL_MAIN', 1: 'CTRL_MCU', 2: 'CTRL_WKUP'}

# name pattern -> flag; first match wins for the class flags, all F_NO* apply
FLAGS = [
    (r'^LOCK\d_KICK[01]$', 'CTRL_F_KICK'),
    (r'^IPC_(SET|CLR)\d+$', 'CTRL_F_IPC'),
    (r'^(intr_|eoi$|fault_)', 'CTRL_F_INTR'),
    (r'^CLAIMREG_', 'CTRL_F_CLAIM'),
    # SW reset triggers (TRM 5.3.3, Table 5-29): writing 0110 resets
    (r'^(POR_RST_CTRL|MAIN_WARM_RST_CTRL|MCU_WARM_RST_CTRL)$', 'CTRL_F_NOWR'),
    # write 1 to clear (workbook field text)
    (r'^RESET_SRC_STAT$', 'CTRL_F_NOWR'),
    # written only once after reset (workbook field text)
    (r'^MAC_ID[01]$', 'CTRL_F_NOWR'),
    # clear bits always read 0 (workbook field text)
    (r'^POK_ISO_ACTION_CLR$', 'CTRL_F_NOWR'),
    # magic-word latch, isolates I/Os (workbook field text)
    (r'^(HYPERNET|MCU_GEN)_WAKE_CTRL$', 'CTRL_F_NOWR'),
    # write-enable bit per field (workbook register text)
    (r'^PMCTRL_SYS$', 'CTRL_F_NOWR'),
    # PWR_EN drives PMIC_PWR_EN1, the MAIN supply (workbook field text)
    (r'^MAIN_PWR_CTRL$', 'CTRL_F_NOWR'),
    # starts LBIST (workbook field text; LBIST is the safety area)
    (r'_LBIST_CTRL$', 'CTRL_F_NOWR'),
    # DDR FSP handshake and config latch (TRM 5.1.2.11; DDRSS area)
    (r'^(CHNG_DDR\d_FSP_REQ\d|DDR\d_FSP_CLKCHNG_ACK\d|DDR_CFG_LOAD)$', 'CTRL_F_NOWR'),
    # ACK bits cleared by hardware while the GPU request is low
    (r'^GPU\d_PWR_ACK$', 'CTRL_F_NOWR'),
    # status bits that follow the control bits of the same register
    (r'^(PMCTRL_IO_\d|MAIN_MTOG\d+_CTRL|MCU_MTOG\d+_CTRL)$', 'CTRL_F_RFB'),
    # bit 31 LOCK keeps the pad register from further writes (workbook)
    (r'^PADCONFIG\d+$', 'CTRL_F_PADLOCK'),
    # bit 31 WRTLOCK locks the register until the next module reset
    (r'^(WWD\d+|MCU_RTI\d)_CLKSEL$', 'CTRL_F_PADLOCK'),
]


def hx(s):
    s = s.strip().replace(' ', '')
    if s.endswith('h'):
        s = s[:-1]
    return int(s, 16)


def bits(b):
    m = re.match(r'^(\d+)(?::(\d+))?$', b.strip())
    if not m:
        raise ValueError('bits ' + b)
    hi = int(m.group(1))
    lo = int(m.group(2)) if m.group(2) else hi
    return (((1 << (hi - lo + 1)) - 1) << lo), lo


def main():
    rows = [r + [''] * (14 - len(r))
            for r in csv.reader(open(sys.argv[1], newline='', encoding='utf-8'))]
    hdr = rows[0]
    assert hdr[:3] == ['CTRL_MMR0', 'MCU_CTRL_MMR0', 'WKUP_CTRL_MMR0'], hdr
    regs = []
    cur = None
    for r in rows[1:]:
        if r[13].strip() == '1':
            inst = [i for i in range(3) if r[i].strip()]
            assert len(inst) == 1, r[:7]
            name = r[6].strip()
            assert name.startswith('CTRL_MMR_CFG0_'), name
            cur = {'inst': inst[0], 'off': hx(r[4]), 'name': name[14:],
                   'reset': hx(r[10]), 'fields': [], 'used': 0}
            regs.append(cur)
        elif r[7].strip():
            mask, lo = bits(r[7])
            if cur['used'] & mask:
                print('/* dropped overlapping field %s %s of %s */'
                      % (r[7], r[8], cur['name']), file=sys.stderr)
                continue
            cur['used'] |= mask
            cur['fields'].append((mask, lo, r[8].strip(), r[9].strip(),
                                  r[10].strip(), r[11].strip()))
    by_key = {(g['inst'], g['off']): g for g in regs}
    out = []
    for g in regs:
        n = g['name']
        if n.endswith('_PROXY') or re.match(r'^CLAIMREG_P\d+_R\d+$', n):
            continue
        part = g['off'] // 0x4000
        assert g['off'] % 0x4000 < 0x2000, n
        px = by_key.get((g['inst'], g['off'] + 0x2000))
        assert px is not None and px['reset'] == g['reset'], n
        known = rw = r_ = w1ts = w1tc = w = 0
        known = 0xffffffff
        for mask, lo, fname, acc, rst, typ in g['fields']:
            if acc == 'R/W':
                rw |= mask
            elif acc == 'R':
                r_ |= mask
            elif acc == 'R/W1TS':
                w1ts |= mask
            elif acc == 'R/W1TC':
                w1tc |= mask
            elif acc == 'W':
                w |= mask
            elif acc in ('NONE', ''):
                pass
            else:
                raise ValueError(acc)
            if acc not in ('NONE', '') and (rst in ('X', 'Xh') or typ == 'efuse'):
                known &= ~mask
        flags = []
        for pat, fl in FLAGS:
            if re.search(pat, n) and fl not in flags:
                flags.append(fl)
        out.append((INST[g['inst']], part, g['off'], n, g['reset'], known,
                    rw, r_, w1ts, w1tc, w, ' | '.join(flags) or '0'))
    print('/* SPDX-License-Identifier: GPL-2.0-or-later */')
    print('/*')
    print(' * Generated by tests/qtest/indep/ctrl-indep-regs-gen.py from SPRUJ52E\'s')
    print(' * register workbook J784S4_Registers_Public_20250808.xlsx, sheet')
    print(' * 76_CTRL_MMR0 (offsets, names, reset values, access masks only).')
    print(' * Do not edit; rerun the generator.')
    print(' */')
    print('/* inst, partition, offset, name, reset, known, rw, r, w1ts, w1tc, w, flags */')
    print('static const CtrlReg ctrl_regs[] = {')
    for t in out:
        print('    { %s, %d, 0x%05x, "%s", 0x%08x, 0x%08x, 0x%08x, 0x%08x, '
              '0x%08x, 0x%08x, 0x%08x, %s },' % t)
    print('};')
    print('#define CTRL_NREGS %d' % len(out))


if __name__ == '__main__':
    main()
