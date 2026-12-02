#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate the J784S4 CBASS ISC endpoint table (ti-k3-cbass-isc).

Reads the split register workbook 20250808 (registers.tsv, one row per
register with module, offset, instance address, reset and the path of
the register's own file) and takes the _ISC regions of the CBASS sheets:
6_MCU_CBASS0, 12_CBASS_AC_NONSAFE0, 14_CBASS_DATADEBUG0, 17_CBASS_HC2_0,
21_CBASS_IPPHY_SAFE0, 22_CBASS_RC0, 226_pulsar0_mem_cbass0,
228_pulsar1_mem_cbass0 and 229_pulsar1_periph_switch_cbass, and the
VPAC_DMSC_VPAC_SCRMISC region of sheet 248_VPAC0 (the ISCs of the VPAC's
SL2 masters, TRM 6.7.2.12 Figure 6-49: one sheet for VPAC0 and VPAC1, so
one endpoint per instance, named <instance>_<register prefix>); the
DMSC-side ISCs of NAVSS/DMPAC and the ring ISCs are other kinds and other
owners. Per endpoint (initiator port): base, numbered region count, the
default Priv-ID (PRIV_ID of the reset of REGION_0_CONTROL and of
DEF_CONTROL, which must agree). Checks that every endpoint has the same
register kinds at the same offsets, resets and field access types
(CONTROL R/W with DEF R and LOCK R/W1TS; DEF_CONTROL with CH_MODE and
ENABLE R; START/END_ADDRESS_L/H; END_ADDRESS_L 11:0 R), so the device can
treat them all alike.

Usage: ti-k3-cbass-isc-gen.py SPLIT_DIR > hw/misc/ti-k3-cbass-isc.c.inc
(SPLIT_DIR: the TRM split's top directory; the register files are found
relative to its parent's parent, as registers.tsv names them).
"""
import hashlib
import os
import re
import sys

SHEETS = [
    # module column, CBASS index name in ti-k3-cbass-isc.h
    ("6_MCU_CBASS0", "MCU_CBASS0"),
    ("12_CBASS_AC_NONSAFE0", "AC_NONSAFE0"),
    ("14_CBASS_DATADEBUG0", "DATADEBUG0"),
    ("17_CBASS_HC2_0", "HC2_0"),
    ("21_CBASS_IPPHY_SAFE0", "IPPHY_SAFE0"),
    ("22_CBASS_RC0", "RC0"),
    ("226_pulsar0_mem_cbass0", "PULSAR0_MEM"),
    ("228_pulsar1_mem_cbass0", "PULSAR1_MEM"),
    ("229_pulsar1_periph_switch_cbass", "PULSAR1_PERIPH"),
    ("248_VPAC0", "VPAC_SCRM"),
]

# The ISC regions whose names do not end in _ISC (module column -> region)
ISC_REGIONS = {"248_VPAC0": "VPAC_DMSC_VPAC_SCRMISC"}

FIELDS = {
    "CONTROL": "31:28|NONE 27:26|R/W 25:24|R/W 23:22|NONE 21|R/W 20|R/W "
               "19:16|R/W 15:8|R/W 7|NONE 6|R 5|R/W 4|R/W1TS 3:0|R/W",
    "DEF_CONTROL": "31:28|NONE 27:26|R/W 25:24|R/W 23:22|NONE 21|R/W "
                   "20|R/W 19:16|R/W 15:8|R/W 7|NONE 6|R 5|R 4|R/W1TS "
                   "3:0|R",
    "START_ADDRESS_L": "31:12|R/W 11:0|R/W",
    "START_ADDRESS_H": "31:16|NONE 15:0|R/W",
    "END_ADDRESS_L": "31:12|R/W 11:0|R",
    "END_ADDRESS_H": "31:16|NONE 15:0|R/W",
}
RESETS = {"START_ADDRESS_L": 0, "START_ADDRESS_H": 0,
          "END_ADDRESS_L": 0xfff, "END_ADDRESS_H": 0}
OFFS = {"CONTROL": 0x0, "START_ADDRESS_L": 0x10, "START_ADDRESS_H": 0x14,
        "END_ADDRESS_L": 0x18, "END_ADDRESS_H": 0x1c}


def fields(path):
    out = []
    for line in open(path, encoding="utf-8"):
        m = re.match(r"\| (\d+(?::\d+)?) \| [^|]* \| ([^|]+) \|", line)
        if m:
            out.append("%s|%s" % (m.group(1), m.group(2).strip()))
    return " ".join(out)


def add_reg(eps, name, cbass, a, reg, kind, reset, path, rname):
    """One register of endpoint @name at address @a."""
    e = eps.setdefault(name, {"cbass": cbass, "regions": set(), "regs": {}})
    if reg == "DEF":
        if kind != "CONTROL":
            sys.exit("DEF " + kind)
        kind = "DEF_CONTROL"
        if fields(path) != FIELDS[kind] or reset & 0xff != 0x4a:
            sys.exit("odd " + rname)
        e["def"] = (a, reset >> 8)
    else:
        n = int(reg)
        e["regions"].add(n)
        if fields(path) != FIELDS[kind]:
            sys.exit("odd fields " + rname)
        if kind == "CONTROL":
            if reset & 0xff:
                sys.exit("odd reset " + rname)
            e.setdefault("privid", set()).add(reset >> 8)
        elif reset != RESETS[kind]:
            sys.exit("odd reset " + rname)
        e["regs"][a] = (n, kind)


def main():
    split = sys.argv[1]
    root = os.path.dirname(os.path.dirname(os.path.dirname(
        os.path.abspath(split))))
    mods = dict(SHEETS)
    eps = {}
    h = hashlib.sha256()
    for line in open(os.path.join(split, "registers.tsv"), encoding="utf-8"):
        c = line.rstrip("\n").split("\t")
        if len(c) < 7 or c[1] not in mods or not (
                c[5].endswith("_ISC") or c[5] == ISC_REGIONS.get(c[1])):
            continue
        m = re.match(r"(.*)_ISC_REGION_(\d+|DEF)_(\w+)$", c[0])
        if not m:
            sys.exit("not an ISC register: " + c[0])
        reg, kind = m.group(2), m.group(3)
        inst = c[3].split()
        if len(inst) != 1 and c[1] not in ISC_REGIONS:
            sys.exit("%s: %d instances" % (c[0], len(inst)))
        reset = int(c[6].rstrip("h") or "0", 16)
        path = os.path.join(root, c[4])
        h.update(line.encode())
        h.update(open(path, "rb").read())
        for i in inst:
            iname, a = i.split("=")
            name = m.group(1) if len(inst) == 1 else iname + "_" + m.group(1)
            add_reg(eps, name, mods[c[1]], int(a, 16), reg, kind, reset,
                    path, c[0])
    out = []
    for name, e in eps.items():
        nreg = len(e["regions"])
        if e["regions"] != set(range(nreg)) or "def" not in e:
            sys.exit("regions of " + name)
        base = min(e["regs"])
        for a, (n, kind) in e["regs"].items():
            if a != base + 0x20 * n + OFFS[kind]:
                sys.exit("offset %s %d %s" % (name, n, kind))
        if e["def"][0] != base + 0x20 * nreg or e["privid"] != {e["def"][1]}:
            sys.exit("DEF of " + name)
        out.append((base, name, e["cbass"], nreg, e["def"][1]))
    out.sort()
    for i in range(1, len(out)):
        if out[i][0] < out[i - 1][0] + 0x20 * (out[i - 1][3] + 1):
            sys.exit("overlap " + out[i][1])
    print("/* SPDX-License-Identifier: GPL-2.0-or-later */")
    print("/* Generated by scripts/ti-k3-cbass-isc-gen.py: do not edit. */")
    print("/* registers.tsv rows and register files, SHA-256: %s */"
          % h.hexdigest())
    print("const TIK3CbassIscEndpoint ti_k3_cbass_isc_endpoints[] = {")
    for base, name, cbass, nreg, privid in out:
        print('    { "%s", TI_K3_CBASS_ISC_%s, 0x%08x, %d, 0x%02x },'
              % (name, cbass, base, nreg, privid))
    print("};")
    print("const int ti_k3_cbass_isc_num_endpoints = %d;" % len(out))
    sys.stderr.write("%d endpoints, %d registers\n" % (
        len(out), sum(5 * x[3] + 1 for x in out)))


main()
