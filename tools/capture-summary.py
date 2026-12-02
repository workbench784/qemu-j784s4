#!/usr/bin/env python3
#
# Summarise a J784S4 MMIO capture (QEMU -global ti-j784s4.capture-file=,
# QMP mmio-capture; docs/j784s4/soc/model-structure.md).
#
# Copyright (c) 2026 Vectorfield
#
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Per block: the registers touched (offset) with read and write counts,
# first and last time, the values written and read, the PCs that made
# them (symbolised against an ELF's symbol table or a System.map /
# /proc/kallsyms copy when given) and the first N accesses in order.
# Text on stdout, JSON with --json FILE.
#
# Usage:
#   capture-summary.py CAPTURE [--sysmap System.map] [--elf vmlinux]
#       [--first N] [--values N] [--pcs N] [--block GLOB] [--json OUT]
#
# CAPTURE is the JSONL or the binary ("J7CAPv1") file. An ELF or map
# given as FILE@OFFSET has OFFSET added to its symbols (a relocated
# image, e.g. KASLR's offset).

import argparse
import bisect
import fnmatch
import json
import struct
import sys
from collections import OrderedDict

MAGIC = b"J7CAPv1\n"
RESULTS = {0: "ok", 1: "error", 2: "decode-error", 4: "access-error"}
REC = struct.Struct("<BBBBHHHBBhHQQQQQQ")
assert REC.size == 64


def read_jsonl(path):
    with open(path) as f:
        for n, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            try:
                r = json.loads(line)
            except json.JSONDecodeError as e:
                # a capture cut off while QEMU ran: the last line may be
                # partial
                print("%s:%d: skipped (%s)" % (path, n, e), file=sys.stderr)
                continue
            if "schema" in r:
                continue
            for k in ("addr", "offset", "value"):
                r[k] = int(r[k], 16)
            if r["pc"] is not None:
                r["pc"] = int(r["pc"], 16)
            yield r


def read_bin(path):
    names = {}
    seq = 0
    with open(path, "rb") as f:
        data = f.read()
    pos = 0
    while pos < len(data):
        if data.startswith(MAGIC, pos):
            # an appended start writes no new magic, a new file does
            pos += len(MAGIC)
            continue
        t = data[pos]
        if t == 1:
            if pos + 6 > len(data):
                break
            kind, nid, ln = struct.unpack_from("<BHH", data, pos + 1)
            names[(kind, nid)] = data[pos + 6:pos + 6 + ln].decode()
            pos += 6 + ln
        elif t == 2:
            if pos + REC.size > len(data):
                break
            (_, flags, size, el, blk, mst, route, privid, result, cpu,
             model, t_ns, host_ns, addr, off, value, pc) = \
                REC.unpack_from(data, pos)
            pos += REC.size
            seq += 1
            iscpu = bool(flags & 2)
            yield {
                "seq": seq, "t_ns": t_ns, "host_ns": host_ns,
                "master": names.get((1, mst), "?"),
                "cpu": cpu if iscpu else None,
                "pc": pc if iscpu else None,
                "pc_exact": bool(flags & 4) if iscpu else None,
                "el": el if iscpu else None,
                "secure": bool(flags & 8),
                "route": route or None, "priv_id": privid or None,
                "op": "w" if flags & 1 else "r",
                "addr": addr, "block": names.get((0, blk), "?"),
                "offset": off, "size": size, "value": value,
                "result": RESULTS.get(result, "other"),
                "model": names.get((2, model), ""),
                "unmodelled": bool(flags & 16),
            }
        else:
            print("%s: unknown record type %d at %d" % (path, t, pos),
                  file=sys.stderr)
            break


def read_capture(path):
    with open(path, "rb") as f:
        head = f.read(len(MAGIC))
    return read_bin(path) if head == MAGIC else read_jsonl(path)


def split_offset(arg):
    if "@" in arg:
        path, off = arg.rsplit("@", 1)
        return path, int(off, 0)
    return arg, 0


def load_sysmap(arg):
    path, off = split_offset(arg)
    syms = []
    with open(path, errors="replace") as f:
        for line in f:
            p = line.split()
            if len(p) < 3 or p[1].lower() not in "ttwwv" + "dbrs":
                continue
            try:
                syms.append((int(p[0], 16) + off, 0, p[2]))
            except ValueError:
                pass
    return syms


def load_elf(arg):
    path, off = split_offset(arg)
    with open(path, "rb") as f:
        d = f.read()
    if d[:4] != b"\x7fELF":
        raise SystemExit("%s: not an ELF" % path)
    is64 = d[4] == 2
    end = "<" if d[5] == 1 else ">"
    if is64:
        shoff, = struct.unpack_from(end + "Q", d, 0x28)
        shentsize, shnum, shstrndx = struct.unpack_from(end + "HHH", d, 0x3a)
    else:
        shoff, = struct.unpack_from(end + "I", d, 0x20)
        shentsize, shnum, shstrndx = struct.unpack_from(end + "HHH", d, 0x2e)
    secs = []
    for i in range(shnum):
        b = shoff + i * shentsize
        if is64:
            (name, typ, flags, addr, offs, size, link, info, align,
             entsize) = struct.unpack_from(end + "IIQQQQIIQQ", d, b)
        else:
            (name, typ, flags, addr, offs, size, link, info, align,
             entsize) = struct.unpack_from(end + "IIIIIIIIII", d, b)
        secs.append((typ, offs, size, link, entsize))
    syms = []
    for typ, offs, size, link, entsize in secs:
        if typ not in (2, 11):          # SHT_SYMTAB, SHT_DYNSYM
            continue
        stroff = secs[link][1]
        for j in range(size // entsize):
            b = offs + j * entsize
            if is64:
                name, info, other, shndx, value, sz = \
                    struct.unpack_from(end + "IBBHQQ", d, b)
            else:
                name, value, sz, info, other, shndx = \
                    struct.unpack_from(end + "IIIBBH", d, b)
            if shndx == 0 or (info & 0xf) not in (0, 1, 2):
                continue
            e = d.index(b"\0", stroff + name)
            n = d[stroff + name:e].decode(errors="replace")
            if n and not n.startswith("$"):
                syms.append((value + off, sz, n))
    return syms


class Symbols:
    def __init__(self, syms):
        syms.sort()
        self.addrs = [s[0] for s in syms]
        self.syms = syms

    def name(self, pc):
        if pc is None:
            return None
        i = bisect.bisect_right(self.addrs, pc) - 1
        if i < 0:
            return None
        a, sz, n = self.syms[i]
        if sz and pc >= a + sz:
            return None
        # a map has no sizes: far past the last symbol is not it
        if not sz and pc - a > 0x100000:
            return None
        return "%s+0x%x" % (n, pc - a)


def hx(v):
    return "0x%x" % v


def summarise(recs, syms, first, nvalues, npcs, glob):
    blocks = OrderedDict()
    total = 0
    for r in recs:
        if glob and not fnmatch.fnmatch(r["block"].upper(), glob.upper()):
            continue
        total += 1
        b = blocks.get(r["block"])
        if b is None:
            b = blocks[r["block"]] = {
                "block": r["block"], "base": r["addr"] - r["offset"],
                "reads": 0, "writes": 0, "first_t_ns": r["t_ns"],
                "models": {}, "masters": {}, "regs": {}, "trace": [],
            }
        b["last_t_ns"] = r["t_ns"]
        rw = "writes" if r["op"] == "w" else "reads"
        b[rw] += 1
        b["models"][r["model"]] = b["models"].get(r["model"], 0) + 1
        b["masters"][r["master"]] = b["masters"].get(r["master"], 0) + 1
        g = b["regs"].get(r["offset"])
        if g is None:
            g = b["regs"][r["offset"]] = {
                "offset": r["offset"], "reads": 0, "writes": 0,
                "first_t_ns": r["t_ns"], "sizes": {},
                "written": {}, "read": {}, "pcs": {}, "results": {},
            }
        g["last_t_ns"] = r["t_ns"]
        g[rw] += 1
        g["sizes"][r["size"]] = g["sizes"].get(r["size"], 0) + 1
        vals = g["written" if r["op"] == "w" else "read"]
        vals[r["value"]] = vals.get(r["value"], 0) + 1
        who = r["master"] if r["pc"] is None else \
            "%s %s" % (r["master"], hx(r["pc"]))
        g["pcs"][(who, r["pc"])] = g["pcs"].get((who, r["pc"]), 0) + 1
        g["results"][r["result"]] = g["results"].get(r["result"], 0) + 1
        if len(b["trace"]) < first:
            b["trace"].append(r)

    out = {"records": total, "blocks": []}
    for b in blocks.values():
        regs = []
        for g in sorted(b["regs"].values(), key=lambda g: g["offset"]):
            pcs = sorted(g["pcs"].items(), key=lambda kv: -kv[1])
            regs.append({
                "offset": hx(g["offset"]),
                "addr": hx(b["base"] + g["offset"]),
                "reads": g["reads"], "writes": g["writes"],
                "first_t_ns": g["first_t_ns"], "last_t_ns": g["last_t_ns"],
                "sizes": {str(k): v for k, v in sorted(g["sizes"].items())},
                "written": [[hx(v), n] for v, n in
                            sorted(g["written"].items(),
                                   key=lambda kv: -kv[1])[:nvalues]],
                "written_distinct": len(g["written"]),
                "read": [[hx(v), n] for v, n in
                         sorted(g["read"].items(),
                                key=lambda kv: -kv[1])[:nvalues]],
                "read_distinct": len(g["read"]),
                "pcs": [{"who": w, "pc": hx(pc) if pc is not None else None,
                         "sym": syms.name(pc) if syms else None, "count": n}
                        for (w, pc), n in pcs[:npcs]],
                "pcs_distinct": len(pcs),
                "results": g["results"],
            })
        trace = []
        for r in b["trace"]:
            trace.append({
                "seq": r["seq"], "t_ns": r["t_ns"], "master": r["master"],
                "pc": hx(r["pc"]) if r["pc"] is not None else None,
                "sym": syms.name(r["pc"]) if syms else None,
                "el": r["el"], "secure": r["secure"], "op": r["op"],
                "offset": hx(r["offset"]), "size": r["size"],
                "value": hx(r["value"]), "result": r["result"],
            })
        out["blocks"].append({
            "block": b["block"], "base": hx(b["base"]),
            "reads": b["reads"], "writes": b["writes"],
            "first_t_ns": b["first_t_ns"], "last_t_ns": b["last_t_ns"],
            "models": b["models"], "masters": b["masters"],
            "registers": regs, "first_accesses": trace,
        })
    return out


def text(out, f):
    print("%d accesses in %d blocks" % (out["records"], len(out["blocks"])),
          file=f)
    for b in out["blocks"]:
        print("", file=f)
        print("== %s at %s: %d reads, %d writes, t %.6f-%.6f s; answered by "
              "%s; masters %s" % (
                  b["block"], b["base"], b["reads"], b["writes"],
                  b["first_t_ns"] / 1e9, b["last_t_ns"] / 1e9,
                  ", ".join("%s (%d)" % kv for kv in b["models"].items()),
                  ", ".join("%s (%d)" % kv for kv in b["masters"].items())),
              file=f)
        for g in b["registers"]:
            line = "  +%-8s r %-5d w %-5d t %.6f-%.6f" % (
                g["offset"], g["reads"], g["writes"],
                g["first_t_ns"] / 1e9, g["last_t_ns"] / 1e9)
            if g["written"]:
                line += "  wrote " + " ".join(
                    "%s(x%d)" % (v, n) if n > 1 else v
                    for v, n in g["written"])
                if g["written_distinct"] > len(g["written"]):
                    line += " +%d more" % (g["written_distinct"] -
                                           len(g["written"]))
            if g["read"]:
                line += "  read " + " ".join(
                    "%s(x%d)" % (v, n) if n > 1 else v for v, n in g["read"])
                if g["read_distinct"] > len(g["read"]):
                    line += " +%d more" % (g["read_distinct"] -
                                           len(g["read"]))
            bad = {k: v for k, v in g["results"].items() if k != "ok"}
            if bad:
                line += "  " + " ".join("%s(x%d)" % kv for kv in bad.items())
            print(line, file=f)
            for p in g["pcs"]:
                print("      %-40s x%d%s" % (
                    p["who"], p["count"],
                    "  " + p["sym"] if p["sym"] else ""), file=f)
            if g["pcs_distinct"] > len(g["pcs"]):
                print("      ... %d more PCs" %
                      (g["pcs_distinct"] - len(g["pcs"])), file=f)
        if b["first_accesses"]:
            print("  first %d accesses:" % len(b["first_accesses"]), file=f)
            for r in b["first_accesses"]:
                print("    #%-7d %.9f %-14s %s +%-7s %d %-18s %s%s%s" % (
                    r["seq"], r["t_ns"] / 1e9, r["master"], r["op"],
                    r["offset"], r["size"], r["value"],
                    "pc %s" % r["pc"] if r["pc"] else "",
                    " " + r["sym"] if r["sym"] else "",
                    "" if r["result"] == "ok" else " " + r["result"]),
                    file=f)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("capture")
    ap.add_argument("--sysmap", action="append", default=[],
                    help="System.map or kallsyms copy, FILE[@OFFSET]")
    ap.add_argument("--elf", action="append", default=[],
                    help="ELF with a symbol table, FILE[@OFFSET]")
    ap.add_argument("--first", type=int, default=32,
                    help="accesses per block in the ordered trace [32]")
    ap.add_argument("--values", type=int, default=8,
                    help="distinct values listed per register [8]")
    ap.add_argument("--pcs", type=int, default=8,
                    help="PCs listed per register [8]")
    ap.add_argument("--block", help="only blocks matching this glob")
    ap.add_argument("--json", help="write the summary as JSON here")
    a = ap.parse_args()

    syms = []
    for m in a.sysmap:
        syms += load_sysmap(m)
    for e in a.elf:
        syms += load_elf(e)
    out = summarise(read_capture(a.capture), Symbols(syms) if syms else None,
                    a.first, a.values, a.pcs, a.block)
    text(out, sys.stdout)
    if a.json:
        with open(a.json, "w") as f:
            json.dump(out, f, indent=1)


if __name__ == "__main__":
    main()
