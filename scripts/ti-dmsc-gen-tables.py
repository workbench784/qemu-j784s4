#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Copyright (c) 2026 Vectorfield

"""Generate the J784S4 TISCI tables for QEMU's TI DMSC model.

Writes hw/misc/ti-dmsc-j784s4.c: the device, host, processor and clock
tables of the J784S4 (TDA4VH), with each clock's parents and default rate.

Inputs, all only parsed (never executed), no network access:

  - TI's TISCI User Guide, version 12.02.03, J784S4 pages devices.html,
    clocks.html, pll_data.html, processors.html and hosts.html, from
    https://software-dl.ti.com/tisci/esd/latest/5_soc_doc/j784s4/ ,
    all five in one directory (TISCI_DIR);
  - U-Boot's arch/arm/mach-k3/r5/j784s4/clk-data.c at commit
    0ed1a87ad81f (CLK_DATA);
  - TI's J784S4 TRM SPRUJ52E, section 5.4 Clocking as text, with Table
    5-35 "Clock Mapping" (03-5-4-clocking.md; TRM_CLOCKING): the source
    and fixed divider of the bus and functional clocks (rate class TRM);
  - optionally, for --test-out, a Linux v7.3 source tree (--linux), whose
    arch/arm64/boot/dts/ti/k3-j784s4-evm.dts and the .dtsi files it
    includes give the (device, clock) pairs and power-domain device ids
    that tests/unit/test-ti-dmsc-soc.c checks against the tables.

Run it with the Python interpreter in isolated mode, from the QEMU tree:

  python3 -I scripts/ti-dmsc-gen-tables.py TISCI_DIR CLK_DATA TRM_CLOCKING \\
      -o hw/misc/ti-dmsc-j784s4.c \\
      [--linux LINUX_DIR --test-out tests/unit/test-ti-dmsc-soc.c] \\
      [--report]

With the inputs above, both outputs are byte-identical to the committed
files.  The C header and footer, the test's code and the provenance and
inference notes are templates in this script; keep them in step with it.
"""

import argparse
import os
import re
import sys
from collections import Counter
from html.parser import HTMLParser

GENERIC = 200000000


class T(HTMLParser):
    """Flatten an HTML page into table rows, paragraphs and h3 headings."""

    def __init__(s):
        super().__init__()
        s.items = []
        s.cell = None
        s.row = None
        s.p = None

    def handle_starttag(s, t, a):
        if t == 'tr':
            s.row = []
        elif t in ('td', 'th') and s.row is not None:
            s.cell = ''
        elif t in ('p', 'h3'):
            s.p = ''

    def handle_endtag(s, t):
        if t in ('td', 'th') and s.cell is not None:
            s.row.append(' '.join(s.cell.split()))
            s.cell = None
        elif t == 'tr' and s.row is not None:
            s.items.append(('row', s.row))
            s.row = None
        elif t in ('p', 'h3') and s.p is not None:
            s.items.append((t, ' '.join(s.p.split())))
            s.p = None

    def handle_data(s, d):
        if s.cell is not None:
            s.cell += d
        if s.p is not None:
            s.p += d


def read(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def parse(path):
    t = T()
    t.feed(read(path))
    return t.items


# --- TRM SPRUJ52E Table 5-35 "Clock Mapping", the fixed-divider bus clocks

# TRM source name -> the clock-data name whose rate the model gives it
TRM_SRC = {
    'MAIN_SYSCLK0': 'k3_pll_ctrl_wrap_main_0_chip_div1_clk_clk',
    'MCU_SYSCLK0': 'k3_pll_ctrl_wrap_wkup_0_chip_div1_clk_clk',
    'CLK_12M_RC': 'j7am_wakeup_16ff_wkup_0_wkup_rcosc_12p5m_clk',
}
# TISCI port -> other TRM port names of the same role (bus or functional)
TRM_BUS = ['VBUS', 'ICLK', 'FICLK', 'OCP', 'TIMERICLK', 'MCANSSICLK']
TRM_ALIAS = {
    'VBUS': TRM_BUS, 'MMR': TRM_BUS, 'CLK': TRM_BUS, 'PCIECBA': TRM_BUS,
    'TIMERHCLK': ['TIMERICLK'], 'PISYS': ['SYS'], 'TIMERTCLK': ['FCLK'],
    'MCANSSCCLK': ['MCANSSFCLK'], 'MCANSSHCLK': ['MCANSSICLK'],
    'CLKSPIREF': ['FCLK'], 'EMMCSSVBUS': ['EMMCSSICLK'],
    'EMMCSSXIN': ['EMMCSSFCLK'], 'ADC': ['CLK'],
}
TRM_DEV = {'MMCSD0': 'MAIN_EMMC8_0', 'MMCSD1': 'MAIN_EMMC4_0'}
# TISCI mux -> its Table 5-35 module and port, where the names differ
# (Mux Value order checked against TISCI's parents by name, 2026-11-29)
TRM_MUX = {
    'DEV_MMCSD1_EMMCSDSS_XIN_CLK': ('MAIN_EMMC4_0', 'EMMCSDSS_FCLK'),
    'DEV_MCU_CPSW0_CPTS_RFT_CLK': ('MCU_CPSW2_0', 'CPTS_RFT_CLK'),
    'DEV_CPSW1_CPTS_RFT_CLK': ('MAIN_CPSW2_0', 'CPTS_RFT_CLK'),
    'DEV_CPSW_9XUSS_J7AM0_CPTS_RFT_CLK': ('MAIN_CPSW9_0', 'CPTS_RFT_CLK'),
    'DEV_MCU_FSS0_OSPI_0_OSPI_RCLK_CLK': ('MCU_OSPI_0', 'RCLK'),
    'DEV_MCU_FSS0_OSPI_1_OSPI_RCLK_CLK': ('MCU_OSPI_1', 'RCLK'),
    'DEV_GPMC0_FUNC_CLK': ('MAIN_GPMC_0', 'FCLK'),
    'DEV_MCU_MCAN0_MCANSS_CCLK_CLK': ('MCU_MCAN_0', 'FCLK'),
    'DEV_MCU_MCAN1_MCANSS_CCLK_CLK': ('MCU_MCAN_1', 'FCLK'),
}
TRM_MUX.update({'DEV_MCAN%d_MCANSS_CCLK_CLK' % i:
                ('MAIN_MCANSS_%d' % i, 'MCANSS_FCLK') for i in range(18)})


def trm_hz(s):
    m = re.match(r'([\d.]+)\s*([KMG]?)[Hh][Zz]', s.strip())
    if not m:
        return None
    return float(m.group(1)) * {'': 1, 'K': 1e3, 'M': 1e6,
                                'G': 1e9}[m.group(2).upper()]


def trm_mod(d):
    d = d.upper()
    if not d.startswith(('MCU_', 'WKUP_', 'MAIN_')):
        d = 'MAIN_' + d
    d = (d.replace('ADC12FC_16FFC', 'ADC').replace('MCSPI', 'SPI')
         .replace('MCAN', 'MCANSS'))
    return d.replace('_', '')


def trm_port(p):
    p = p.upper().replace('VBUSP', 'VBUS')
    return re.sub(r'_CLK$', '', p).replace('_', '')


def trm_table(path):
    """Table 5-35's rows by (module, port), as text columns."""
    freq = re.compile(r'(\[[^\]]*\]?.*|\d[\d.]*\s*[KMG]?[Hh][Zz])\s*$')
    rows, inside = [], False
    lines = read(path).split('\n')
    for i, ln in enumerate(lines, 1):
        if 'Table 5-35. Clock Mapping' in ln:
            inside = True
        if inside and re.match(r'\s*Table 5-36', ln):
            break
        if not inside or re.match(r'^ (WKUP|MCU|MAIN) Domain\s*$', ln):
            continue
        m = re.match(r'^ ([A-Z][A-Z0-9_]*)\s{2,}([A-Za-z0-9_\[\]:.]+)'
                     r'\s{2,}(\S+)\s+(\d+)?(.*)$', ln)
        if m:
            mod, port, src, div, rest = m.groups()
            fr = ''
            fm = freq.search(rest)
            if fm and ('Hz' in fm.group(1) or 'HZ' in fm.group(1)
                       or (fm.group(1).startswith('[')
                           and ',' in fm.group(1))):
                fr = fm.group(1).strip()
                rest = rest[:fm.start()]
            # Default Mux Value -1: no select register ("[]")
            nums = re.findall(r'(?<![\[:\w-])(-?\d+)(?![\]:\w])', rest)
            mv = nums[-2] if len(nums) >= 2 else (nums[-1] if nums else '')
            dv = nums[-1] if len(nums) >= 2 else ''
            # a source name wrapped onto the next line, in its column
            nx = lines[i] if i < len(lines) else ''
            c = m.start(3)
            if (src.endswith(('.HSDIV', '_')) and len(nx) > c
                    and nx[:c].strip() == '' and nx[c] != ' '):
                src += nx[c:].split()[0]
            rows.append(dict(line=i, mod=mod, port=port, src=src,
                             div=int(div) if div else 1, mux=mv, dflt=dv,
                             freq=fr))
        elif re.match(r'^ [A-Z][A-Z0-9_]*\s*$', ln) and rows:
            rows[-1]['mod'] += ln.strip()   # wrapped module name
    by = {}
    for r in rows:
        mod = r['mod']
        k = (trm_mod(mod) if mod.startswith(('MCU', 'WKUP', 'MAIN'))
             else mod.replace('_', ''))
        by.setdefault((k, trm_port(r['port'])), []).append(r)
    return by


class Gen:
    def __init__(self, tisci_dir, clk_data, trm):
        dl = tisci_dir
        self.notes = []
        # --- devices
        devs = self.devs = {}
        for k, v in parse(os.path.join(dl, 'devices.html')):
            if k == 'row' and len(v) == 2 and v[0].isdigit():
                devs[int(v[0])] = v[1]
        # --- clocks
        clks = self.clks = {}
        cur = None
        for k, v in parse(os.path.join(dl, 'clocks.html')):
            if k == 'p':
                m = re.match(r'Device:\s*(\S+)\s*\(ID = (\d+)\)', v)
                if m:
                    cur = int(m.group(2))
                    assert devs[cur] == m.group(1)
                    clks.setdefault(cur, [])
            elif (k == 'row' and cur is not None and len(v) == 3
                  and v[0].isdigit()):
                clks[cur].append([int(v[0]), v[1], v[2]])
        # --- processors
        self.procs = []
        for k, v in parse(os.path.join(dl, 'processors.html')):
            if k == 'row' and len(v) == 3 and v[0].startswith('0x'):
                self.procs.append((int(v[0], 16), v[1]))
        # --- hosts
        self.hosts = []
        for k, v in parse(os.path.join(dl, 'hosts.html')):
            if k == 'row' and len(v) == 4 and v[0].isdigit():
                assert v[2] in ('Secure', 'Non Secure'), v
                self.hosts.append((int(v[0]), v[1], v[2] == 'Secure'))
        # --- PLL defaults, 19.2 MHz crystal table (the first one)
        txt = read(os.path.join(dl, 'pll_data.html'))
        i = txt.find('Frequency of 19.2 MHz')
        assert i > 0
        tab = txt[i:txt.find('</table>', i)]
        pll = self.pll = {}
        t = T()
        t.feed(tab)
        for k, v in t.items:
            if k != 'row' or not v or '(' not in v[0]:
                continue
            name = re.search(r'\((\w+)\)', v[0]).group(1).lower()
            clkout = int(v[1].rstrip('U'))
            m2 = int(v[5])
            hs = [None if x == 'NA' else int(x) for x in v[6:16]]
            pll[name] = (clkout, m2, hs)
        # --- U-Boot clk-data.c
        ub = read(clk_data)
        self.ub_parents = {}
        for m in re.finditer(r'(\w+)_parents\[\] = \{(.*?)\};', ub, re.S):
            self.ub_parents[m.group(1)] = [
                None if x.strip() == 'NULL' else x.strip().strip('"')
                for x in m.group(2).split(',') if x.strip()]
        self.ub_clk = {}
        for m in re.finditer(r'\t(CLK_\w+)\("(\w+)",\s*([^\n]*)\),\n', ub):
            kind, name = m.group(1), m.group(2)
            rest = [x.strip() for x in m.group(3).split(',')]
            self.ub_clk[name] = (kind, rest)
        self.ub_dev = {}
        for m in re.finditer(r'DEV_CLK\((\d+), (\d+), "(\w+)"\)', ub):
            self.ub_dev[(int(m.group(1)), int(m.group(2)))] = m.group(3)
        self.generic_src = {}
        self.trm = trm_table(trm)
        self.trm_stat = Counter()
        self.mux_trm = []
        self.table = self.build()

    def trm_rows(self, d, n):
        """Table 5-35's rows of clock n of device d: by module and port, or
        a port of the same role (TRM_ALIAS); None if it has none."""
        dn = TRM_DEV.get(self.devname(d), self.devname(d))
        pre = 'DEV_' + self.devname(d) + '_'
        md = trm_mod(dn)
        pt = trm_port(n[len(pre):] if n.startswith(pre) else n)
        t = self.trm.get((md, pt))
        for a in ([] if t else TRM_ALIAS.get(pt, [])):
            t = self.trm.get((md, a))
            if t:
                break
        return t

    def trm_mux_default(self, d, cid, n, ps):
        """Table 5-35's Default Mux Value of mux (d, cid), as a parent id.

        The mux's rows (as trm_rows) must give one Default Mux Value, 0 or
        more (-1 is a mux with no select register), with a row whose Mux
        Value it is; Mux Value v is TI's parent cid + 1 + v, which must be
        one of TI's parents.  Else None: parent index 0 is kept.
        """
        t = self.trm_rows(d, n)
        if n in TRM_MUX:
            t = [x for rs in self.trm.values() for x in rs
                 if (x['mod'], x['port']) == TRM_MUX[n]]
            assert t, n
        ds = sorted({x['dflt'] for x in t or [] if x['dflt'] != ''})
        if not t or len(t) < 2 or not ds:
            return None
        if len(ds) != 1 or int(ds[0]) < 0:
            self.mux_trm.append((d, cid, n, None, t[0]['line'],
                                 'Default Mux Value %s: not used'
                                 % '/'.join(ds)))
            return None
        v = int(ds[0])
        row = [x for x in t if x['mux'] == ds[0]]
        if not row or cid + 1 + v not in ps:
            self.mux_trm.append((d, cid, n, None, t[0]['line'],
                                 'Default Mux Value %d: no such row or '
                                 'parent' % v))
            return None
        self.mux_trm.append((d, cid, n, v, row[0]['line'],
                             row[0]['src'] + ' = TI ' + self.clk_name(
                                 d, cid + 1 + v)))
        return cid + 1 + v, row[0]

    def trm_rate(self, d, n, cls, rate):
        """TRM Table 5-35's rate for a GEN or INF clock that differs.

        The clock matches a row by module and port (or a port of the same
        role, TRM_ALIAS); of a mux's rows the one whose Mux Value is the
        Default Mux Value.  Its rate is the row's Source at the model's
        rate (TRM_SRC, or a PLL HSDIV output from TI's PLL page) divided by
        the row's Divider; the row's Typical Frequency must agree within
        5 % (the TRM rounds: 167 MHz, 12 MHz for 12.5 MHz).  A clock with
        no row, no Typical Frequency or one within 1 % of the present rate
        keeps its rate.
        """
        t = self.trm_rows(d, n)
        if not t:
            self.trm_stat['no row', cls] += 1
            return None
        tr = ([x for x in t if x['dflt'] != '' and x['mux'] == x['dflt']]
              or t)[0]
        f = trm_hz(tr['freq']) if not tr['freq'].startswith('[') else None
        if f is None:
            self.trm_stat['no frequency', cls] += 1
            return None
        if abs(f - rate) <= 0.01 * f + 1000:
            self.trm_stat['same', cls] += 1
            return None
        src = TRM_SRC.get(tr['src'])
        m = re.match(r'^(MAIN|MCU)_PLL_(\d+)\.HSDIVOUT(\d)_CLK$', tr['src'])
        if m:
            src = 'hsdiv4_16fft_%s_%s_hsdivout%s_clk' % (
                m.group(1).lower(), m.group(2), m.group(3))
        sr = self.src_rate(src) if src else None
        if not sr:
            self.trm_stat['source without rate', cls] += 1
            return None
        r = sr[0] // tr['div']
        assert abs(r - f) <= 0.05 * f, (d, n, r, tr)
        self.trm_stat['changed', cls] += 1
        return (r, 'TRM', 'TRM Table 5-35 l.%d: %s %s = %s / %d, %s'
                % (tr['line'], tr['mod'], tr['port'], tr['src'], tr['div'],
                   tr['freq']))

    def src_rate(self, s, depth=0):
        """Rate of a source clock name (lower case): (rate, class, why)."""
        pll, ub_clk, ub_parents = self.pll, self.ub_clk, self.ub_parents
        s = re.sub(r'_dup\d+$', '', s)
        # A numbered PLL-controller or HSDIV output, ..._clk<n>, is that
        # output / n: TI's register workbook sheet 76 names each one so
        # where a CTRL_MMR select picks it (MCU_ENET_CLKSEL 15 "MCU_SYSCLK0
        # / 2", MCU_R5_CORE0_CLKSEL 1 "MCU_SYSCLK0/3", MCU_TIMERn_CLKSEL 1
        # "MCU_SYSCLK0 / 4", GPMC_CLKSEL 1-3 "MAIN_PLL2_HSDIV1_CLKOUT / 6",
        # "/ 4", "MAIN_SYSCLK0 / 4", MCU_CLKOUT0_CTRL 0-1 "RGMII_MHZ_50_CLK
        # (50 MHz)", "/ 2 (25 MHz)" of MCU PLL2 HSDIV0's 250 MHz).  TRM
        # Table 5-35 gives these rows Divider 1 (its POST_CLK_MUX.OUT0 and
        # MAIN_SYSCLK0 rows): the sheet's divided source is taken.
        m = re.match(r'^(k3_pll_ctrl_wrap_\w+_chip_div1_clk_clk'
                     r'|\w+_hsdivout\d_clk)(\d+)$', s)
        if m and depth == 0 and int(m.group(2)) > 1:
            r = self.src_rate(m.group(1), depth + 1)
            if r:
                n = int(m.group(2))
                return (r[0] // n, r[1],
                        r[2] + ' / %d (the name\'s _clk%d)' % (n, n))
        s = re.sub(r'(_clk)\d+$', r'\1', s)
        m = re.match(r'^(?:hsdiv\d|postdiv\d)_16fft_(main|mcu)_(\d+)'
                     r'_hsdivout(\d)_clk$', s)
        if m:
            p = pll.get('pllfracf2_ssmod_16fft_%s_%s'
                        % (m.group(1), m.group(2)))
            j = int(m.group(3))
            if p and p[2][j]:
                clkout, m2, hs = p
                r = clkout * m2 // hs[j] if j <= 4 else clkout // hs[j]
                return r, 'TI_PLL', s
        m = re.match(r'^pllfracf2_ssmod_16fft_(main|mcu)_(\d+)'
                     r'_fout(vcop|postdiv)_clk$', s)
        if m:
            p = pll.get('pllfracf2_ssmod_16fft_%s_%s'
                        % (m.group(1), m.group(2)))
            if p:
                return ((p[0] * p[1] if m.group(3) == 'vcop' else p[0]),
                        'TI_PLL', s)
        if re.match(r'^(main|mcu)_timer_clksel_out\d+$', s):
            # CTRL_MMR's TIMERn_CLKSEL / MCU_TIMERn_CLKSEL reset to 0,
            # HFOSC0_CLKOUT (TI's register spreadsheet 20250808, sheet 77,
            # CTRL_MMR_CFG0_TIMER1_CLKSEL and _MCU_TIMER1_CLKSEL); nothing
            # in TISCI says the firmware changes them.
            return (19200000, 'INFERRED',
                    'CTRL_MMR timer clksel reset 0: HFOSC0_CLKOUT')
        if re.match(r'^main_timer1[79]_afs_en_out0$', s):
            # TIMER17 and TIMER19 take TIMER16's and TIMER18's clock select
            # output (the spreadsheet's TIMER16_CLKSEL AFS_SRC_EN note);
            # its reset, AFS_SRC_EN 0 and CLK_SEL 0, is HFOSC0_CLKOUT.
            return (19200000, 'INFERRED',
                    'CTRL_MMR TIMER16/18_CLKSEL reset: HFOSC0_CLKOUT')
        if s.startswith('usart_programmable_clock_divider_out'):
            k = ub_clk.get(s)
            if k and k[0] == 'CLK_DIV_DEFFREQ':
                return int(k[1][-1]), 'UBOOT', s
            return (48000000, 'INFERRED',
                    s + ' (as out0: U-Boot DEFFREQ 48 MHz)')
        if (s.startswith('k3_pll_ctrl_wrap_')
                and s.endswith('_chip_div1_clk_clk')):
            sysclk = s.replace('_chip_div1_clk_clk', '_sysclkout_clk')
            par = ub_parents[sysclk][1]   # the PLL output, not the bypass
            r, c, w = self.src_rate(par, depth + 1)
            return (r, 'INFERRED',
                    s + ' (= ' + par + ', PLLCTRL divider 1 assumed)')
        if s in ub_clk:
            kind, rest = ub_clk[s]
            if kind == 'CLK_FIXED_RATE':
                r = int(rest[0])
                return r, ('UBOOT' if r else 'EXTERNAL'), s
            if kind.endswith('_DEFFREQ'):
                return int(rest[-1]), 'UBOOT', s
            if kind == 'CLK_MUX':
                par = [x for x in ub_parents[rest[0].replace('_parents', '')]
                       if x][0]
                r, c, w = self.src_rate(par, depth + 1)
                return (r, ('INFERRED' if c != 'EXTERNAL' else c),
                        s + ' (mux at reset index 0: ' + par + ')')
        if s.startswith('board_0_') or s.startswith('wiz16b8m4ct3_'):
            return 0, 'EXTERNAL', s
        if (re.search(r'(_pout|_atclk_out(_\d)?|_genf\d|_timer_pwm'
                      r'|_clkspio_clk)$', s) or '_mphy_' in s):
            return 0, 'EXTERNAL', s + ' (output of another module or pin)'
        if s == 'gluelogic_lpxosc_clkout':
            return 32768, 'INFERRED', s + ' (32.768 kHz crystal assumed)'
        return None

    @staticmethod
    def name_rate(n):
        m = re.search(r'_MHZ_(\d+)(?:_|$)', n)
        if m:
            return int(m.group(1)) * 1000000
        m = re.search(r'_(\d+)P(\d+)M(?:_|$)', n)
        if m:
            return int(float(m.group(1) + '.' + m.group(2)) * 1000000)
        m = re.search(r'_(\d+)M_CLK$', n)
        if m:
            return int(m.group(1)) * 1000000
        return None

    def clk_name(self, d, c):
        return [r[1] for r in self.clks[d] if r[0] == c][0]

    def devname(self, d):
        return self.devs[d][len('J784S4_DEV_'):]

    def build(self):
        """Rows [dev, clk, nparents, defparent, flags, cls, rate, name, why]"""
        table = []
        for d in sorted(self.clks):
            rows = self.clks[d]
            # merge duplicate ids (TI lists 404/3, 404/4 as both input and
            # output)
            merged = []
            for r in rows:
                if merged and merged[-1][0] == r[0]:
                    assert merged[-1][1] == r[1]
                    merged[-1][2] += ' + ' + r[2]
                    self.notes.append('dup %d/%d %s'
                                      % (d, r[0], merged[-1][2]))
                else:
                    merged.append(list(r))
            names = {r[1]: r[0] for r in merged}
            parents_of = {}
            for cid, n, f in merged:
                if f.startswith('Parent input clock option to '):
                    tgt = f.split()[-1]
                    parents_of.setdefault(names[tgt], []).append(cid)
            ent = {}
            for cid, n, f in merged:
                flags = []
                if 'Output clock' in f:
                    flags.append('OUT')
                if f.startswith('Parent'):
                    flags.append('PARENT')
                    tgt = f.split()[-1]
                    src = n[len(tgt + '_PARENT_'):].lower()
                    sr = self.src_rate(src)
                    if sr is None:
                        sr = (GENERIC, 'GENERIC', src)
                        self.generic_src[src] = \
                            self.generic_src.get(src, 0) + 1
                    rate, cls, why = sr
                    ent[cid] = [d, cid, 1, cid, flags, cls, rate, n, why]
                elif cid in parents_of:
                    ps = parents_of[cid]
                    flags.append('MUX')
                    ent[cid] = [d, cid, ps[-1] - cid, None, flags, None,
                                None, n, '']
                else:
                    sr = None
                    nr = self.name_rate(n)
                    if (d, cid) in self.ub_dev:
                        sr = self.src_rate(self.ub_dev[(d, cid)])
                        if sr:
                            sr = (sr[0], sr[1], 'U-Boot dev clk -> ' + sr[2])
                    if sr is None and nr is not None:
                        sr = (nr, 'NAME', 'rate in the name')
                    if sr is None and re.match(
                            r'^DEV_(MCU_|WKUP_)?UART\d+_FCLK_CLK$', n):
                        sr = (48000000, 'INFERRED',
                              'UART functional clock: TF-A '
                              'K3_USART_CLK_SPEED, U-Boot out0')
                    if sr is None:
                        sr = (GENERIC, 'GENERIC', '')
                    if sr[1] in ('GENERIC', 'INFERRED'):
                        sr = self.trm_rate(d, n, sr[1], sr[0]) or sr
                    ent[cid] = [d, cid, 1, cid, flags, sr[1], sr[0], n,
                                sr[2]]
            for cid, ps in parents_of.items():
                e = ent[cid]
                td = self.trm_mux_default(d, cid, e[7], ps)
                if td:
                    dp = td[0]
                    why = ('default parent %d (TRM Table 5-35 l.%d: Default'
                           ' Mux Value %d, %s)' % (dp, td[1]['line'],
                                                   dp - cid - 1,
                                                   td[1]['src']))
                else:
                    dp = cid + 1 if (cid + 1) in ps else ps[0]
                    why = ('default parent %d (mux reset index 0 assumed)'
                           % dp)
                e[3] = dp
                pe = ent[dp]
                e[5], e[6] = pe[5], pe[6]
                e[8] = why
                if e[5] in ('TI_PLL', 'UBOOT'):
                    e[5] = 'INFERRED'
            if d == 61:
                ent[0][6] = 200000000
                ent[0][5] = 'INFERRED'
                ent[0][8] = ('GTC at 200 MHz: TF-A SYS_COUNTER_FREQ_IN_TICKS;'
                             ' TI PLL table gives parent 1 %d' % ent[1][6])
            for e in ent.values():
                # CLK_32K's own output (TRM SPRUJ52E 5.4.7.1.2: CLK_12M_RC
                # divided down) at the rate its mux parent options carry
                if (e[7].endswith('WKUP_RCOSC_32K_CLK') and 'MUX' not in e[4]
                        and e[5] == 'GENERIC'):
                    sr = self.src_rate('j7am_wakeup_16ff_wkup_0_'
                                       'wkup_rcosc_32k_clk')
                    if sr:
                        e[5], e[6] = 'UBOOT', sr[0]
                        e[8] = 'rcosc 32k: as its mux parents (' + sr[2] + ')'
            table += [ent[c] for c in sorted(ent)]
        return table

    @staticmethod
    def fixed(e):
        """Oscillator-, name- and external-rated clocks can't be changed."""
        if 'MUX' in e[4]:
            return False
        return (e[5] in ('NAME', 'EXTERNAL')
                or re.search(r'osc', e[8]) is not None)

    def emit(self):
        devs, hosts, procs, table = (self.devs, self.hosts, self.procs,
                                     self.table)
        L = []
        w = L.append
        cls_map = {'TI_PLL': 'PLL', 'TRM': 'TRM', 'UBOOT': 'UB',
                   'NAME': 'NM', 'INFERRED': 'INF', 'GENERIC': 'GEN', 'EXTERNAL': 'EXT'}
        w('/* Devices: TI J784S4 devices.html, %d entries, ids %d..%d */'
          % (len(devs), min(devs), max(devs)))
        w('static const TIDmscDevice j784s4_devices[] = {')
        for d in sorted(devs):
            w('    { %d, "%s" },' % (d, self.devname(d)))
        w('};')
        w('')
        w('/* Hosts: TI J784S4 hosts.html, %d entries */' % len(hosts))
        w('static const TIDmscHost j784s4_hosts[] = {')
        for p, n, sec in hosts:
            w('    { %d, "%s", %s },' % (p, n, 'true' if sec else 'false'))
        w('};')
        w('')
        w('/* Processors: TI J784S4 processors.html, %d entries */'
          % len(procs))
        w('static const TIDmscProc j784s4_procs[] = {')
        for p, n in procs:
            w('    { 0x%02x, "%s" },' % (p, n))
        w('};')
        w('')
        w('/*')
        w(' * Clocks: TI J784S4 clocks.html, %d entries.' % len(table))
        w(' * MUX(dev, clk, num_parents, default_parent, src, rate)')
        w(' * IN/OUT/PAR(dev, clk, flags, src, rate); src as TI_DMSC_RATE_*.')
        w(' */')
        w('static const TIDmscClock j784s4_clocks[] = {')
        last = None
        for e in table:
            d, cid, np, dp, flags, cls, rate, n, why = e
            if d != last:
                w('    /* %d %s */' % (d, self.devname(d)))
                last = d
            fl = []
            if 'OUT' in flags:
                fl.append('OUTP')
            if self.fixed(e):
                fl.append('FIX')
            fls = ' | '.join(fl) if fl else '0'
            pre = 'DEV_' + self.devname(d) + '_'
            short = n[len(pre):] if n.startswith(pre) else n
            if '_PARENT_' in short:
                short = short.replace(short.split('_PARENT_')[0]
                                      + '_PARENT_', '< ')
            if 'MUX' in flags:
                s = ('    MUX(%d, %d, %d, %d, %s, %s, %d),'
                     % (d, cid, np, dp, fls, cls_map[cls], rate))
            elif 'PARENT' in flags:
                s = ('    PAR(%d, %d, %s, %s, %d),'
                     % (d, cid, fls, cls_map[cls], rate))
            else:
                s = ('    CLK(%d, %d, %s, %s, %d),'
                     % (d, cid, fls, cls_map[cls], rate))
            c = ' /* %s */' % short
            if len(s) + len(c) <= 80:
                w(s + c)
            else:
                w('    /* %s */' % short if len(short) + 10 <= 80
                  else '    /* %s */' % short[:66])
                w(s)
        w('};')
        return C_HEAD + '\n'.join(L) + '\n' + C_FOOT

    def report(self, out):
        table = self.table
        p = lambda *a: print(*a, file=out)
        p('devices', len(self.devs), 'hosts', len(self.hosts),
          'procs', len(self.procs), 'clocks', len(table))
        p('muxes', sum('MUX' in e[4] for e in table),
          'parents', sum('PARENT' in e[4] for e in table),
          'max num_parents', max(e[2] for e in table),
          'max clk id', max(e[1] for e in table))
        p('rate classes', Counter(e[5] for e in table))
        p('fixed', sum(self.fixed(e) for e in table))
        p('TRM Table 5-35, GEN and INF clocks:', sorted(self.trm_stat.items()))
        for e in table:
            if e[5] == 'TRM':
                p('  TRM %d/%d %s %d: %s' % (e[0], e[1], e[7], e[6], e[8]))
        p('muxes with Table 5-35 rows:', len(self.mux_trm))
        for m in self.mux_trm:
            p('  MUXDFLT %d/%d %s value %s l.%d %s' % m)
        p('PLL table rows', len(self.pll))
        for k in sorted(self.pll):
            p('  ', k, self.pll[k])
        p('notes', self.notes)
        p('parent sources with generic rate:',
          sorted(self.generic_src.items(), key=lambda x: -x[1]))
        # cross-check against U-Boot defaults
        for n in ('hsdiv4_16fft_main_1_hsdivout0_clk',
                  'hsdiv4_16fft_mcu_1_hsdivout3_clk',
                  'hsdiv4_16fft_mcu_2_hsdivout4_clk',
                  'pllfracf2_ssmod_16fft_main_1_foutvcop_clk',
                  'pllfracf2_ssmod_16fft_mcu_1_foutvcop_clk',
                  'pllfracf2_ssmod_16fft_main_0_foutvcop_clk'):
            p('crosscheck', n, 'TI', self.src_rate(n),
              'U-Boot', self.ub_clk.get(n))


# --- Linux device tree scan, for the unit test's DT lists

DTS_DIR = 'arch/arm64/boot/dts/ti'
DTS_TOP = 'k3-j784s4-evm.dts'


def dt_sources(linux):
    """The EVM .dts and every .dtsi it includes, in include order."""
    base = os.path.join(linux, DTS_DIR)
    seen = []

    def walk(name):
        if name in seen:
            return
        seen.append(name)
        for m in re.finditer(r'^\s*#include\s+"([^"]+\.dtsi)"',
                             read(os.path.join(base, name)), re.M):
            walk(m.group(1))
    walk(DTS_TOP)
    return [os.path.join(base, n) for n in seen]


def dt_refs(linux):
    clocks = set()
    pds = set()
    for path in dt_sources(linux):
        txt = read(path)
        txt = re.sub(r'/\*.*?\*/', ' ', txt, flags=re.S)
        txt = re.sub(r'//[^\n]*', ' ', txt)
        for m in re.finditer(r'(?<![\w,-])([\w,-]+)\s*=\s*([^;]*);', txt):
            prop, val = m.group(1), m.group(2)
            if prop in ('clocks', 'assigned-clocks',
                        'assigned-clock-parents'):
                for c in re.finditer(r'&k3_clks\s+(\d+)\s+(\d+)', val):
                    clocks.add((int(c.group(1)), int(c.group(2))))
            elif prop == 'power-domains':
                for c in re.finditer(r'&k3_pds\s+(\d+)\b', val):
                    pds.add(int(c.group(1)))
    return sorted(clocks), sorted(pds)


def wrap(items, width=79):
    lines = []
    line = '   '
    for it in items:
        if len(line) + 1 + len(it) > width:
            lines.append(line)
            line = '   '
        line += ' ' + it
    lines.append(line)
    return '\n'.join(lines) + '\n'


def emit_test(linux):
    clocks, pds = dt_refs(linux)
    return (T_HEAD + wrap(['{ %d, %d },' % c for c in clocks]) + T_MID
            + wrap(['%d,' % d for d in pds]) + T_TAIL)


def write(path, text):
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def main():
    ap = argparse.ArgumentParser(
        description='Generate hw/misc/ti-dmsc-j784s4.c from TI\'s TISCI '
        'J784S4 pages and U-Boot\'s j784s4 clk-data.c.')
    ap.add_argument('tisci_dir', help='directory with TI\'s devices.html, '
                    'clocks.html, pll_data.html, processors.html, '
                    'hosts.html')
    ap.add_argument('clk_data', help='U-Boot arch/arm/mach-k3/r5/j784s4/'
                    'clk-data.c')
    ap.add_argument('trm', help='TRM SPRUJ52E section 5.4 as text, with '
                    'Table 5-35 (03-5-4-clocking.md)')
    ap.add_argument('-o', '--output', required=True,
                    help='C file to write (hw/misc/ti-dmsc-j784s4.c)')
    ap.add_argument('--linux', help='Linux source tree (v7.3) for the DT '
                    'scan of --test-out')
    ap.add_argument('--test-out', help='unit test to write '
                    '(tests/unit/test-ti-dmsc-soc.c); needs --linux')
    ap.add_argument('--report', action='store_true',
                    help='print counts and cross-checks to stdout')
    args = ap.parse_args()
    if bool(args.linux) != bool(args.test_out):
        ap.error('--linux and --test-out go together')

    g = Gen(args.tisci_dir, args.clk_data, args.trm)
    write(args.output, g.emit())
    if args.test_out:
        write(args.test_out, emit_test(args.linux))
    if args.report:
        g.report(sys.stdout)


# --- templates

C_HEAD = '''/*
 * TI DMSC model: J784S4 (TDA4VH) SoC data
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * The tables below were generated by scripts/ti-dmsc-gen-tables.py from:
 *
 *  - TI, TISCI User Guide, "J784S4 Devices Descriptions",
 *    https://software-dl.ti.com/tisci/esd/latest/5_soc_doc/j784s4/devices.html
 *  - TI, TISCI User Guide, "J784S4 Clock Identifiers",
 *    https://software-dl.ti.com/tisci/esd/latest/5_soc_doc/j784s4/clocks.html
 *  - TI, TISCI User Guide, "J784S4 PLL Defaults" (the table for a 19.2 MHz
 *    crystal),
 *    https://software-dl.ti.com/tisci/esd/latest/5_soc_doc/j784s4/pll_data.html
 *  - TI, TISCI User Guide, "J784S4 Host Descriptions",
 *    https://software-dl.ti.com/tisci/esd/latest/5_soc_doc/j784s4/hosts.html
 *  - TI, TISCI User Guide, "J784S4 Processor Descriptions",
 *  https://software-dl.ti.com/tisci/esd/latest/5_soc_doc/j784s4/processors.html
 *    All five pages show TISCI documentation version 12.02.03; fetched
 *    2026-11-27.
 *  - U-Boot, arch/arm/mach-k3/r5/j784s4/clk-data.c (GPL-2.0-or-later,
 *    Copyright (C) 2020-2026 Texas Instruments Incorporated), upstream
 *    master at 0ed1a87ad81f, fetched 2026-11-27, used as data only: its
 *    device-clock to source mapping, its fixed and default rates, and its
 *    mux parent lists.
 *  - TI, J784S4 Technical Reference Manual SPRUJ52E, section 5.4
 *    Clocking, Table 5-35 "Clock Mapping" (as text,
 *    06-5-device-configuration/03-5-4-clocking.md of TI's PDF): each
 *    module clock's source, fixed divider and typical frequency.
 *
 * What is taken from a document, and what is inferred
 * ---------------------------------------------------
 *  - Device, host and processor ids and names, which host is secure (the
 *    host page's Security column), clock ids, which clock is a mux and
 *    which ids are its parents: TI's pages, as listed.  Ids TI doesn't
 *    list do not exist here (the model NAKs them).
 *  - A mux's num_parents is the span of its parent ids, so parent index i is
 *    clock id clk + 1 + i; ids in the span that TI doesn't list are holes
 *    (TI's pages have them, e.g. device 2 clock 0: parents 1, 2, 5, 6, 7).
 *    Inferred from Linux's sci-clk, which probes clk + 1 .. clk + n and skips
 *    ids that NAK, and from U-Boot's NULL entries in mux parent lists.
 *  - TI's page lists the 2 OBSCLK inputs of BOARD0 (157/247, 157/280) as
 *    "Input clock" with parents: taken as muxes.  It lists 404-407/3-4 twice
 *    (input and output): one entry each.
 *  - Non-mux clocks have one parent (num_parents 1).
 *  - Rates (rate_src, TI_DMSC_RATE_*):
 *    PLL  computed from TI's PLL defaults page (19.2 MHz crystal):
 *         HSDIV0-4 = CLKOUT * M2 / div, HSDIV5-9 = CLKOUT / div, as the page
 *         gives.  They agree with all six U-Boot defaults they overlap.
 *    TRM  TRM Table 5-35: a clock that the rules below would give GEN or
 *         INF, that matches a table row (module and port, or a port of the
 *         same role: VBUSP/MMR/CLK = VBUS/ICLK/OCP, CLKSPIREF = FCLK,
 *         TIMER_HCLK = TIMER_ICLK, PISYS = SYS_CLK ...; of a mux's rows the
 *         one with Mux Value = Default Mux Value), whose Typical Frequency
 *         differs from that rate by more than 1 %: the row's Source at the
 *         model's rate (MAIN_SYSCLK0 500 MHz, MCU_SYSCLK0 1 GHz, CLK_12M_RC
 *         12.5 MHz, a PLL HSDIV output as PLL) divided by the row's Divider,
 *         e.g. the MAIN bus clocks 125 MHz (/4), the MCU and WKUP ones
 *         166666666 Hz (/6), MCSPI CLKSPIREF 50 MHz.  The Typical Frequency
 *         is the check (within 5 %: the TRM rounds 166.67 to 167 MHz and
 *         12.5 to 12 MHz).  142 clocks.  Clocks with no matching row or no
 *         Typical Frequency (most: board, SerDes, CPSW, PCIe lane, DCC,
 *         McASP, DSS clocks) keep the rules below.
 *    UB   a U-Boot fixed or default rate (e.g. 12.5 MHz and 32 kHz RC
 *         oscillators, USART divider 0 at 48 MHz).
 *    NM   the rate is in TI's clock name (e.g. RGMII_MHZ_250).
 *    INF  inferred, one rule each:
 *         - a mux runs from its parent at reset, at that parent's rate:
 *           where the mux's rows in TRM Table 5-35 give one Default Mux
 *           Value v (0 or more), TI's parent clk + 1 + v (Mux Value v);
 *           73 muxes, all v 0 but MMCSD1 EMMCSDSS_XIN_CLK (141, 4) v 1
 *           (l.1633-1651; sheet 76 EMMC1_CLKSEL resets to 1h) and
 *           MCU_CPSW0 CPTS_RFT_CLK (63, 3) v 15 (l.361-392,
 *           POST_CLK_MUX.OUT0, TI's parent 19; sheet 76 MCU_ENET_CLKSEL
 *           CPTS_CLKSEL resets to Fh).  Else the parent at index 0
 *           (register reset value 0 assumed; first listed parent where
 *           index 0 is a hole);
 *         - HFOSC0 is 19.2 MHz (the EVM crystal; TI's first PLL table);
 *         - the PLLCTRL chip_div1 clocks run from the PLL output with
 *           divider 1 (MAIN 500 MHz, WKUP 1 GHz; TRM Table 5-35's
 *           MAIN_SYSCLK0 and MCU_SYSCLK0 rows give 500 MHz and 1 GHz for
 *           the modules on them with Divider 1); a clock on them with
 *           another Divider in that table is TRM;
 *         - a numbered output, *_CHIP_DIV1_CLK_CLK<n> or *_HSDIVOUT<k>_CLK<n>
 *           (n 2-10, 18 parents), is that output / n: sheet 76 names each
 *           where a CTRL_MMR select picks it ("MCU_SYSCLK0 / 2" / 3 / 4,
 *           "MAIN_PLL2_HSDIV1_CLKOUT / 6" / 4, "MAIN_SYSCLK0 / 4",
 *           "RGMII_MHZ_50_CLK / 2"); Table 5-35's Divider 1 there loses;
 *         - UART functional clocks are 48 MHz (U-Boot sets USART divider 0
 *           to 48 MHz; TF-A's K3_USART_CLK_SPEED is 48 MHz); MCU and WKUP
 *           UART0 run from 96 MHz MCU PLL1 HSDIV3, their muxes' index 0;
 *         - the GTC clock (61, 0) is 200 MHz, the counter frequency TF-A
 *           assumes; TI's PLL page puts its parent 1 at 250 MHz.  Unsettled.
 *    GEN  no source at all: 200 MHz, the generic rate of the AM64x model.
 *    EXT  a board pin, SerDes lane or another module's output: 0 Hz
 *         (U-Boot gives 0 for the ones it lists).
 *  - FIX marks clocks whose rate can't be changed (oscillators, rates from
 *    names, external clocks): SET/QUERY_FREQ only accept their own rate.
 *  - Real minimum and maximum rates are not documented and not modelled.
 */

#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

#define FIX  TI_DMSC_CLK_FIXED
#define OUTP TI_DMSC_CLK_OUT

#define PLL TI_DMSC_RATE_TI_PLL
#define TRM TI_DMSC_RATE_TRM
#define UB  TI_DMSC_RATE_UBOOT
#define NM  TI_DMSC_RATE_NAME
#define INF TI_DMSC_RATE_INFERRED
#define GEN TI_DMSC_RATE_GENERIC
#define EXT TI_DMSC_RATE_EXTERNAL

#define CLK(d, c, f, s, r) { d, c, 1, c, f, s, r }
#define PAR(d, c, f, s, r) { d, c, 1, c, (f) | TI_DMSC_CLK_PARENT, s, r }
#define MUX(d, c, n, p, f, s, r) { d, c, n, p, (f) | TI_DMSC_CLK_MUX, s, r }

'''

C_FOOT = '''
#undef FIX
#undef OUTP
#undef PLL
#undef TRM
#undef UB
#undef NM
#undef INF
#undef GEN
#undef EXT
#undef CLK
#undef PAR
#undef MUX

const TIDmscSocData ti_dmsc_soc_j784s4 = {
    .name = "j784s4",
    .fw_description = "QEMU J784S4 DMSC",
    /*
     * SYSFW 11.x (TI's Processor SDK 11.02 tiboot3.bin carries
     * "11.2.15--v11.02.15 (Fancy Rat)"); 9.0.1 reported rev 0x0009.
     */
    .fw_revision = 0x000b,
    .am64x_side_effects = false,
    .dev_id_limit = 434,
    .devices = j784s4_devices,
    .num_devices = ARRAY_SIZE(j784s4_devices),
    .clocks = j784s4_clocks,
    .num_clocks = ARRAY_SIZE(j784s4_clocks),
    .hosts = j784s4_hosts,
    .num_hosts = ARRAY_SIZE(j784s4_hosts),
    .procs = j784s4_procs,
    .num_procs = ARRAY_SIZE(j784s4_procs),
    .rm = &ti_dmsc_j784s4_rm, /* ti-dmsc-j784s4-rm.c */
};
'''

T_HEAD = '''/*
 * Unit tests for the TI DMSC model's per-SoC data (J784S4 tables)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

static const TIDmscSocData *j7(void)
{
    return ti_dmsc_soc_find("j784s4");
}

static const TIDmscClock *clk(uint32_t dev, uint32_t c)
{
    int idx = ti_dmsc_soc_clock_index(j7(), dev, c);

    return idx < 0 ? NULL : &j7()->clocks[idx];
}

static void test_find(void)
{
    g_assert(ti_dmsc_soc_find(NULL) == &ti_dmsc_soc_am64x);
    g_assert(ti_dmsc_soc_find("am64x") == &ti_dmsc_soc_am64x);
    g_assert(ti_dmsc_soc_find("j784s4") == &ti_dmsc_soc_j784s4);
    g_assert_null(ti_dmsc_soc_find("j721e"));
    g_assert_null(ti_dmsc_soc_find(""));

    /* The AM64x keeps the series' behaviour: no tables, side effects. */
    g_assert_true(ti_dmsc_soc_am64x.am64x_side_effects);
    g_assert_cmpuint(ti_dmsc_soc_am64x.dev_id_limit, ==, 168);
    g_assert_null(ti_dmsc_soc_am64x.devices);
    g_assert_null(ti_dmsc_soc_am64x.clocks);
    g_assert_null(ti_dmsc_soc_am64x.procs);
    g_assert_false(ti_dmsc_soc_j784s4.am64x_side_effects);

    /* The VERSION description fits its 32-byte field with the NUL. */
    g_assert_cmpstr(ti_dmsc_soc_am64x.fw_description, ==,
                    "QEMU_TI_DMSC (Wadims DMSC)");
    g_assert_cmpstr(ti_dmsc_soc_j784s4.fw_description, ==,
                    "QEMU J784S4 DMSC");
    g_assert_cmpuint(strlen(ti_dmsc_soc_am64x.fw_description), <,
                     TI_DMSC_FW_DESC_SIZE);
    g_assert_cmpuint(strlen(ti_dmsc_soc_j784s4.fw_description), <,
                     TI_DMSC_FW_DESC_SIZE);
}

/* TI's devices.html: 413 ids from 0 to 433, sorted, all below the limit. */
static void test_devices(void)
{
    const TIDmscSocData *s = j7();

    g_assert_cmpuint(s->num_devices, ==, 413);
    g_assert_cmpuint(s->devices[0].id, ==, 0);
    g_assert_cmpuint(s->devices[s->num_devices - 1].id, ==, 433);
    g_assert_cmpuint(s->dev_id_limit, ==, 434);
    for (size_t i = 1; i < s->num_devices; i++) {
        g_assert_cmpuint(s->devices[i - 1].id, <, s->devices[i].id);
    }
    g_assert_cmpstr(ti_dmsc_soc_device(s, 395)->name, ==, "UART8");
    g_assert_cmpstr(ti_dmsc_soc_device(s, 9)->name, ==,
                    "WKUP_J7AM_WAKEUP_16FF0");
    g_assert_cmpstr(ti_dmsc_soc_device(s, 61)->name, ==, "GTC0");
    /* Gaps in TI's list and ids past the end don't exist. */
    g_assert_null(ti_dmsc_soc_device(s, 4));
    g_assert_null(ti_dmsc_soc_device(s, 12));
    g_assert_null(ti_dmsc_soc_device(s, 434));
    g_assert_null(ti_dmsc_soc_device(s, 0xffffffff));
    g_assert_null(ti_dmsc_soc_device(&ti_dmsc_soc_am64x, 1));
}

static void test_hosts_procs(void)
{
    const TIDmscSocData *s = j7();

    g_assert_cmpuint(s->num_hosts, ==, 38);
    g_assert_cmpstr(ti_dmsc_soc_host(s, 12)->name, ==, "A72_2");
    g_assert_null(ti_dmsc_soc_host(s, 1));
    g_assert_cmpuint(s->num_procs, ==, 21);
    g_assert_cmpstr(ti_dmsc_soc_proc(s, 0x01)->name, ==, "MCU_R5FSS0_CORE0");
    g_assert_cmpstr(ti_dmsc_soc_proc(s, 0x0b)->name, ==, "R5FSS2_CORE1");
    g_assert_cmpstr(ti_dmsc_soc_proc(s, 0x33)->name, ==,
                    "COMPUTE_CLUSTER0_C71SS3_CORE0");
    /* AM64x processor ids that the J784S4 doesn't have. */
    g_assert_null(ti_dmsc_soc_proc(s, 0x18));
    g_assert_null(ti_dmsc_soc_proc(s, 0x03));
}

/* Table shape: sorted, unique, every device known, muxes well formed. */
static void test_clock_table(void)
{
    const TIDmscSocData *s = j7();
    size_t muxes = 0, parents = 0;

    g_assert_cmpuint(s->num_clocks, ==, 2869);
    for (size_t i = 0; i < s->num_clocks; i++) {
        const TIDmscClock *c = &s->clocks[i];

        g_assert_nonnull(ti_dmsc_soc_device(s, c->dev));
        if (i) {
            const TIDmscClock *p = &s->clocks[i - 1];

            g_assert_true(p->dev < c->dev ||
                          (p->dev == c->dev && p->clk < c->clk));
        }
        g_assert_cmpint(ti_dmsc_soc_clock_index(s, c->dev, c->clk), ==, i);
        if (c->flags & TI_DMSC_CLK_MUX) {
            size_t real = 0;

            muxes++;
            g_assert_cmpuint(c->num_parents, >=, 2);
            g_assert_true(ti_dmsc_soc_clock_has_parent(s, i,
                                                       c->default_parent));
            for (uint32_t p = c->clk + 1; p <= c->clk + c->num_parents; p++) {
                real += ti_dmsc_soc_clock_has_parent(s, i, p);
            }
            /* The last id of the span is a parent, not a hole. */
            g_assert_true(ti_dmsc_soc_clock_has_parent(
                              s, i, c->clk + c->num_parents));
            g_assert_cmpuint(real, >=, 2);
            g_assert_false(ti_dmsc_soc_clock_has_parent(s, i, c->clk));
            g_assert_false(ti_dmsc_soc_clock_has_parent(
                               s, i, c->clk + c->num_parents + 1));
            g_assert_false(c->flags & TI_DMSC_CLK_FIXED);
        } else {
            g_assert_cmpuint(c->num_parents, ==, 1);
            g_assert_cmpuint(c->default_parent, ==, c->clk);
        }
        if (c->flags & TI_DMSC_CLK_PARENT) {
            parents++;
        }
        g_assert_cmpuint(c->rate_src, <=, TI_DMSC_RATE_EXTERNAL);
        if (c->rate_src == TI_DMSC_RATE_EXTERNAL) {
            g_assert_cmpuint(c->rate_hz, ==, 0);
        }
    }
    g_assert_cmpuint(muxes, ==, 174);
    g_assert_cmpuint(parents, ==, 1218);
}

/* The clocks the console and the timer need. */
static void test_clock_musts(void)
{
    const TIDmscSocData *s = j7();
    const TIDmscClock *c;

    /* DEV_UART8_FCLK_CLK: an input clock, 48 MHz. */
    c = clk(395, 0);
    g_assert_nonnull(c);
    g_assert_cmpuint(c->num_parents, ==, 1);
    g_assert_false(c->flags & TI_DMSC_CLK_MUX);
    g_assert_cmpuint(c->rate_hz, ==, 48000000);
    g_assert_nonnull(clk(395, 3));
    g_assert_null(clk(395, 1));
    g_assert_null(clk(395, 2));
    g_assert_null(clk(395, 4));

    /* DEV_GTC0_GTC_CLK: a mux of 16 at 200 MHz, parents 11, 12, 14 real. */
    c = clk(61, 0);
    g_assert_nonnull(c);
    g_assert_true(c->flags & TI_DMSC_CLK_MUX);
    g_assert_cmpuint(c->num_parents, ==, 16);
    g_assert_cmpuint(c->default_parent, ==, 1);
    g_assert_cmpuint(c->rate_hz, ==, 200000000);
    for (uint32_t p = 1; p <= 16; p++) {
        g_assert_true(ti_dmsc_soc_clock_has_parent(s, clk(61, 0) - s->clocks,
                                                   p));
    }
    g_assert_nonnull(clk(61, 17));
    g_assert_null(clk(61, 18));

    /* Device 2 clock 0: parents 1, 2, 5, 6, 7; ids 3 and 4 are holes. */
    c = clk(2, 0);
    g_assert_cmpuint(c->num_parents, ==, 7);
    g_assert_true(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 2));
    g_assert_false(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 3));
    g_assert_false(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 4));
    g_assert_true(ti_dmsc_soc_clock_has_parent(s, c - s->clocks, 5));
    g_assert_null(clk(2, 3));

    /* MCU_UART0: a mux of 2, at its 96 MHz parent 1. */
    c = clk(149, 0);
    g_assert_cmpuint(c->num_parents, ==, 2);
    g_assert_cmpuint(c->default_parent, ==, 1);
    g_assert_cmpuint(c->rate_hz, ==, 96000000);

    /* Clock ids past 255 (BOARD0) are in the table. */
    g_assert_nonnull(clk(157, 312));
    g_assert_cmpuint(clk(157, 280)->num_parents, ==, 32);

    /* Devices without clocks and unknown devices have none. */
    g_assert_null(clk(4, 0));
    g_assert_null(clk(434, 0));
    g_assert_cmpint(ti_dmsc_soc_clock_index(&ti_dmsc_soc_am64x, 395, 0), ==,
                    -1);
}

/*
 * The rates that Linux's EVM device tree assigns are reachable: each
 * assigned parent runs at the assigned rate (the rates come from TI's PLL
 * defaults page, not from the device tree).
 */
static void test_clock_dt_rates(void)
{
    g_assert_cmpuint(clk(0, 2)->rate_hz, ==, 60000000);
    g_assert_cmpuint(clk(1, 2)->rate_hz, ==, 60000000);
    g_assert_cmpuint(clk(161, 9)->rate_hz, ==, 166666666);
    g_assert_cmpuint(clk(402, 4)->rate_hz, ==, 19200000);
    g_assert_cmpuint(clk(402, 3)->default_parent, ==, 4);
    g_assert_true(ti_dmsc_soc_clock_has_parent(j7(), clk(161, 7) - j7()->clocks,
                                               9));
}

static void test_pick_rate(void)
{
    const TIDmscClock *c = clk(161, 7);
    const TIDmscClock *fixed = clk(402, 4);
    uint64_t r = 0;

    g_assert_false(c->flags & TI_DMSC_CLK_FIXED);
    g_assert_true(ti_dmsc_soc_pick_rate(c, 133333333, 150000000, 166666666,
                                        183333332, &r));
    g_assert_cmpuint(r, ==, 166666666);
    g_assert_false(ti_dmsc_soc_pick_rate(c, 1, 10, 9, 20, &r));
    g_assert_false(ti_dmsc_soc_pick_rate(c, 1, 20, 15, 10, &r));

    g_assert_true(fixed->flags & TI_DMSC_CLK_FIXED);
    g_assert_true(ti_dmsc_soc_pick_rate(fixed, 19200000, 17280000, 19200000,
                                        21120000, &r));
    g_assert_cmpuint(r, ==, 19200000);
    g_assert_false(ti_dmsc_soc_pick_rate(fixed, 19200000, 22000000,
                                         24000000, 26000000, &r));
}

/*
 * Every (device, clock) pair in a clocks, assigned-clocks or
 * assigned-clock-parents property of Linux v7.3's k3-j784s4-evm.dts and the
 * J784S4 and J784S4/J742S2 .dtsi files it includes, enabled or not.
 */
static const uint16_t dt_clocks[][2] = {
'''

T_MID = '''};

/* Every device id in a power-domains property of the same files. */
static const uint16_t dt_power_domains[] = {
'''

T_TAIL = '''};

static void test_dt_ids(void)
{
    for (size_t i = 0; i < ARRAY_SIZE(dt_clocks); i++) {
        g_assert_nonnull(clk(dt_clocks[i][0], dt_clocks[i][1]));
    }
    for (size_t i = 0; i < ARRAY_SIZE(dt_power_domains); i++) {
        g_assert_nonnull(ti_dmsc_soc_device(j7(), dt_power_domains[i]));
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-dmsc-soc/find", test_find);
    g_test_add_func("/ti-dmsc-soc/j784s4/devices", test_devices);
    g_test_add_func("/ti-dmsc-soc/j784s4/hosts-procs", test_hosts_procs);
    g_test_add_func("/ti-dmsc-soc/j784s4/clock-table", test_clock_table);
    g_test_add_func("/ti-dmsc-soc/j784s4/clock-musts", test_clock_musts);
    g_test_add_func("/ti-dmsc-soc/j784s4/clock-dt-rates", test_clock_dt_rates);
    g_test_add_func("/ti-dmsc-soc/j784s4/pick-rate", test_pick_rate);
    g_test_add_func("/ti-dmsc-soc/j784s4/dt-ids", test_dt_ids);
    return g_test_run();
}
'''


if __name__ == '__main__':
    main()
