#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate the J784S4 firewall tables (DMSC store and SoC enforcement).

Inputs, all TI's (paths as converted under downloads/):
  APPENDIX  TRM SPRUJ52E appendix 20250628 (md/j784s4-appendix-public-...):
            004-initiator-firewalls.csv, 005-target-firewalls.csv,
            006-channelized-target-firewalls.csv
  WORKBOOK  register workbook 20250808 (md/j784s4-registers-public-...):
            the CBASS_FW region reset values, the _GLB loggers' PIDs;
            sheet 248_VPAC0's SCRMFW and SCRPFW registers for VPAC_SCR's
            firewalls (below), which the appendix lacks
  FWTXT     TISCI 12.02.03 "J784S4 Firewall Descriptions"
            (tisci-msgs-2026-11-29/soc_firewalls.txt): the regions and
            channels system firmware configures at boot, their owners, and
            the priv-id table
  MEMMAP    TRM 03-2-memory-maps.md (Tables 2-1 to 2-3): the _GLB bases
  GOLDEN    (optional) TI PDK 11.02.02.17 boot/sbl/example/boot_app/soc/
            j784s4/safety_checkers_regcfg.h, tifs_fwlConfig: the CBASS_FW
            registers as TI read them after boot (CONTROL and slots of the
            boot entries where it has them)

Outputs:
  DMSC_INC  hw/misc/ti-dmsc-j784s4-fwl.c.inc: one row per Firewall ID (ID,
            Priv-ID slots, regions or channels, kind, MAIN devgrp), the
            workbook's non-default START/END resets, the boot configuration
  ARM_INC   hw/arm/ti-j784s4-fwl.c.inc: the protected address ranges (from
            the appendix's Start/End Address per interface) with the
            Firewall ID, channel numbering, master path and logger; the
            _GLB exception loggers

A channelized firewall's channels are numbered across its channel groups
in sheet order (each group's registers follow the previous group's at
0x20 a channel: 4224 at 0x45420000 with 1024, then 0x45428000 with 32).

Firewalls the workbook has and the appendix sheets lack become region
based ones with the workbook's regions and slots (register view only;
those of WORKBOOK_COVER also checked over their region resets' ranges).
Usage: ti-dmsc-gen-fwl.py APPENDIX WORKBOOK FWTXT MEMMAP DMSC_INC ARM_INC
       [GOLDEN]
"""
import csv
import glob
import hashlib
import os
import re
import sys

KINDS = (("004-initiator-firewalls.csv", "TI_DMSC_FWL_INITIATOR"),
         ("005-target-firewalls.csv", "TI_DMSC_FWL_REGION"),
         ("006-channelized-target-firewalls.csv", "TI_DMSC_FWL_CHANNEL"))

# The IPs (CBASSes) outside the MAIN device group (TISCI soc_devgrps:
# MCU_WAKEUP); everything else is MAIN.
NOT_MAIN = {"MCU_CBASS0", "WKUP_CBASS0", "SMS_TIFS_CBASS", "SMS_HSM_CBASS",
            "NAVSS_MCU_J7_MODSS_CBASS"}

# Protected ranges that are a subsystem's local addresses, not the SoC's
# (no SoC master reaches them at those addresses): the DMSC's ROM at 0,
# DMPAC's SL2 at 0. Not enforced.
LOCAL = {(512, "IROM__SLV__ROM"), (6016, None), (6017, None), (6018, None),
         (6019, None)}

# The DRUs' channelized firewalls (304, 368, 400, 432, 464; sheet 006,
# interface DRU_ATOMIC, 32 channels of 256 bytes at 0x80000-0x81FFF): the
# range is an offset in the DRU's own MMR space, the CHATOMIC block (TI
# PDK cslr_dru.h: 0x100 a channel from 0x80000), so the DRU's base (its
# MMR_..._CFG_DRU interface in sheet 005) is added. They log in that
# DRU's MMR firewall's _GLB (the memory map gives no _GLB at the
# channelized firewall's own base + 0xB80000).
# HW-VERIFY(bus): DRU_ATOMIC 0x80000-0x81FFF of the DRU channelized
# firewalls is the offset of each DRU's CHATOMIC channel blocks from its
# MMR base (DRU0 0x6D080000 + 0x100 n, DRU4 0x68A80000 ...), and a
# violation logs in the DRU's MMR_FW _GLB (DRU0 0x45BC8000); TI: the
# appendix gives 0x00080000-0x00081FFF with no base, the CHATOMIC block
# sits at +0x80000 with 0x100 a channel (cslr_dru.h, workbook sheet 063),
# Tables 2-1 to 2-3 list no _GLB at 0x45BCC000; check: as TIFS by TISCI
# enable firewall 304 channel 3 with one slot for Priv-ID 96 only, read
# 0x6D080300 from an A72 and read 0x45BC8024/0x45BC8028.
DRU_ATOMIC = "DRU_ATOMIC"
# TRM 10.4.3.6 adds to the channelized firewall's DRU_ATOMIC channels each
# channel's CHRT_CTL and CHRT_SWTRIG (CHRT block +0x60000, 0x100 a channel,
# the two registers at +0x00 and +0x08) and its nonatomic submission sets
# SUBMIT_WORD0_1_j_k to SUBMIT_WORD14_15_j_k (CHCORE block +0xA0000, 0x100
# a channel, sets k 0-2 at +0x00/+0x40/+0x80): rows with the same channel
# numbering, guarding only the first `len` bytes of each channel's block.
# HW-VERIFY(bus): a DRU's channelized firewall (DRU0: 304) guards channel
# j's CHRT_CTL/CHRT_SWTRIG (DRU0 0x6D060000 + 0x100 j, 16 bytes) and its
# three nonatomic submission sets (0x6D0A0000 + 0x100 j, 0xC0 bytes) with
# channel j's permissions, and nothing else of the CHRT block (STATUS_DET,
# STATUS_CNT); TI: TRM 10.4.3.6 lists those registers, the appendix gives
# the firewall only DRU_ATOMIC 0x80000-0x81FFF, 32 channels of 256 bytes;
# check: as TIFS by TISCI enable firewall 304 channel 3 with one slot for
# Priv-ID 96 only, then from an A72 (Priv-ID 1) write 0x6D060300 and
# 0x6D0A0300 (bus errors, logged at 0x45BC8000 with SRC_ID 304) and read
# 0x6D060310 (no error).
DRU_CHAN_GUARD = ((0x60000, 0x10, "DRU_CHRT_CTL_SWTRIG"),
                  (0xA0000, 0xC0, "DRU_CHCORE_SUBMIT"))
LOGS_AS = {}

# The logger (_GLB block) of each IP's firewalls: the TRM's names for
# them (Tables 2-1 to 2-3). MSMC and the compute cluster's initiator
# firewalls log in the COMPUTE_CLUSTERHP0_..._GLB at the firewall's own
# base + 0xB80000 (e.g. 264 at 0x45042000, AW4 L2PIPE GLB at 0x45BC2000).
GLB_OF_IP = {
    "SMS_TIFS_CBASS": "WKUP_SMS0_CBASS_GLB",
    "SMS_HSM_CBASS": "WKUP_SMS0_HSM_CBASS_GLB",
    "WKUP_CBASS0": "WKUP_CBASS0_GLB",
    "MCU_CBASS0": "MCU_CBASS0_GLB",
    "NAVSS_MCU_J7_MODSS_CBASS": "MCU_NAVSS0_MODSS_DMSC_GLB",
    "MAIN_CBASS0": "MAIN_CBASS0_GLB",
    "CBASS_INFRA_NON_SAFE0": "CBASS_INFRA_NON_SAFE0_GLB",
    "NAVSS512J7AM_MODSS_CBASS": "NAVSS0_MODSS_DMSC_GLB",
    "NAVSS512J7AM_UDMASS_CBASS": "NAVSS0_UDMASS_DMSC_GLB",
    "NAVSS512J7AM_VIRTSS_DATA_CBASS": "NAVSS0_VIRTSS_DMSC_GLB",
    "DMPAC_TOP_DOF_INFRA_DMPAC_BASE_CFG_SCR": "DMPAC0_CFG_DMSC_GLB",
    "DMPAC_TOP_DOF_INFRA_DMPAC_BASE_SL2": "DMPAC0_SL2_DMSC_GLB",
    "PULSAR0_MEM_CBASS0": "AM_PULSAR0_MEM_CBASS0_GLB",
    "PULSAR0_SLV_CBASS0": "AM_PULSAR0_SLV_CBASS0_GLB",
    "PULSAR1_MEM_CBASS0": "AM_PULSAR1_MEM_CBASS0_GLB",
}
for _n in ("CBASS_AC_CFG0", "CBASS_AC_CFG_NONSAFE0", "CBASS_AC_NONSAFE0",
           "CBASS_CSI0", "CBASS_DATADEBUG0", "CBASS_HC2_0", "CBASS_HC_CFG0",
           "CBASS_IPPHY0", "CBASS_IPPHY_SAFE0", "CBASS_RC0", "CBASS_RC_CFG0"):
    GLB_OF_IP[_n] = _n + "_GLB"

# The VPACs' own firewalls, which appendix sheets 004-006 lack: TRM SPRUJ52E
# 6.7.2.12 Figure 6-49 (the VPAC FW/ISC summary: Firewall IDs, region
# counts, block offsets) and register workbook 20250808 sheet 248_VPAC0
# (regions VPAC_DMSC_VPAC_SCRMFW and VPAC_DMSC_VPAC_SCRPFW: CONTROL,
# PERMISSION_0-2 and START/END_ADDRESS_L/H of each region, at 0x45000000 +
# 0x400 x ID; their START/END resets are read with the other firewalls'
# below). SCRM: the four SL2 (MSRAM) banks, resets bank-local addresses.
# SCRP: the slaves of the VPAC's configuration interconnect, resets
# VPAC-local addresses.
# Firewall ID -> (instance, workbook block name, regions); 3 Priv-ID slots
# each (PERMISSION_0-2). VPAC0's IDs are Figure 6-49's; VPAC1's follow from
# its instance addresses by the ID rule (Figure 6-49 shows one VPAC:
# HW-VERIFY in hw/misc/ti-dmsc-j784s4.c). No boot entry (TISCI
# soc_firewalls has none: reset values until a host programs them). SCRM
# (SL2 banks 0-3): enforced the same way over bank m of the VPAC's SL2 (its
# region resets 0x0-0x1FFFF: 128 KB a bank, 4 x 128 KB = the 512 KB SL2),
# START/END compared bank-local, logged in the VPAC's SCRMGLB.
# HW-VERIFY(vpac-sl2): bank m is the SL2's contiguous 128 KB at window +
# m x 0x20000 and its firewall compares the address less that base; TI:
# Table 2-1 names the window CBASS_STRIPE_MSRAM_SLV (a striped bank
# interleave, granule not given), 6.7.2.5 says nothing of the banks; check:
# on a board enable 6081 region 0 (0x0-0x1FFFF) for one Priv-ID only, read
# 0x4F00020000 and 0x4F00000040 from another master and read
# VPAC0_DMSC_VPAC_SCRMGLB HEADER0 (0x45B0D824) after each. SCRP:
# enforced like WORKBOOK_COVER's firewalls over the merged ranges of their
# region resets, placed in the VPAC's window (VPAC_LOCAL) and with region
# START/END compared VPAC-local (the cover row's `local`), logged in the
# VPAC's SCRPGLB; 6048/6064 (ECC_AGGR, under SoC firewalls 2719/2720 at
# 0x02A6xxxx) and 6049/6065 (VPAC_REGS, no region reset) get no cover row.
# HW-VERIFY(bus): SCRP regions match VPAC-local addresses (an access at the
# VPAC window base + START..END); TI: the workbook's resets are VPAC-local
# (6051 HTS 0x10000-0x1FFFF), the TRM says nothing of the compare; check:
# on a board enable 6051 region 0 for one Priv-ID only, read 0x03810000
# from another master and read VPAC0_DMSC_VPAC_SCRPGLB HEADER0 (0x45B0DC24).
VPAC_SCR = {}
for _v, _p, _m in (("VPAC0", 6048, 6080), ("VPAC1", 6064, 6084)):
    for _i, _b, _n in ((0, "ECC_AGGR_CFG", 2), (1, "VPAC_REGS_CFG", 1),
                       (2, "INTD_CFG", 8), (3, "HTS_CFG", 8),
                       (4, "CTSET_CFG", 1), (5, "VISS0_CFG", 4),
                       (7, "LDC0_CFG", 4), (9, "MSC_CFG", 2),
                       (10, "NF_CFG", 1), (11, "UTC0_SLV_CFG", 8),
                       (12, "UTC1_SLV_CFG", 8)):
        VPAC_SCR[_p + _i] = (_v, "SCRPFW_%s_FW" % _b, _n)
    for _i in range(4):
        VPAC_SCR[_m + _i] = (_v, "SCRMFW_MSRAM%d_FW" % _i, 8)
VPAC_SCR_REGIONS = ("VPAC_DMSC_VPAC_SCRMFW", "VPAC_DMSC_VPAC_SCRPFW")
VPAC_LOCAL = {"VPAC0": 0x03800000, "VPAC1": 0x03C00000}  # TRM Table 2-1
VPAC_SL2 = {"VPAC0": 0x4F00000000, "VPAC1": 0x4F00400000}  # TRM Table 2-1
VPAC_SL2_BANK = 0x20000
for _v in VPAC_LOCAL:
    GLB_OF_IP[_v + "_SCRP"] = _v + "_DMSC_VPAC_SCRPGLB"
    GLB_OF_IP[_v + "_SCRM"] = _v + "_DMSC_VPAC_SCRMGLB"


def add_vpac_scr(fw):
    """VPAC_SCR's firewalls into @fw, the appendix's firewalls."""
    for fid, (inst, blk, nreg) in sorted(VPAC_SCR.items()):
        if fid in fw:
            sys.exit("firewall %d is in the appendix now: drop it from "
                     "VPAC_SCR" % fid)
        fw[fid] = {"slots": 3, "regions": nreg, "kind": "TI_DMSC_FWL_REGION",
                   "ip": inst, "tgt": blk,
                   "base": 0x45000000 + fid * 0x400, "groups": {}}

# Master paths (TI_J784S4_FWL_PATH_*): which masters cross a firewall.
# NAVSS0's VIRTSS data CBASS ports (north bridge NB_SLVn to MSMC and DDR,
# AC_SLVn to the SoC) carry NAVSS0's own masters only; an initiator
# firewall checks its own cluster only (DRU0: its tagged accesses); the
# C7x and DRU1-4 initiators are not modelled masters.
INITIATOR_PATH = {257: "A72SS0", 259: "A72SS1", 284: "DRU0"}

# Workbook-only firewalls whose targets the register workbook places: their
# protected ranges are the distinct (merged) ranges of their regions'
# START/END resets, as the appendix's ranges are for the firewalls it lists
# (e.g. 2714 region 0 resets to CODEC0's 0x04210000-0x0421FFFF). Logged in
# their CBASS's _GLB. ID: (CBASS of the _GLB, target, interface).
# HW-VERIFY(bus): these firewalls guard the ranges of their region resets;
# TI: the appendix's firewall sheets do not list them, the workbook gives
# only the resets (2307 0x02608000, 2817 0x02610000, 2818 0x02612000, 2819
# 0x02614000: 4 KB each, the TRM memory map's gasket windows are 1 KB;
# 2824 0x03330000, 2713 0x04200000-0x04202FFF and 0x04205000-0x04205FFF are
# in no memory-map table; 2551, VUSR_DUAL0's second port V1, 0x02970000-
# 0x02971FFF and 0x59_00000000-0x258_FFFFFFFF, next to V0's 0x02960000 and
# 0x58_00000000 of the appendix's 2550, in no memory-map table either);
# check: on a board, as TIFS enable region 0 of the firewall with one
# Priv-ID slot for TIFS only, read the range's first word from an A72 and
# read the CBASS's _GLB HEADER0/HEADER1.
WORKBOOK_COVER = {
    2307: ("CBASS_RC0", "ISLAVE_SAFETY_GASKET_MAIN_RC2CFG_0", "CFG"),
    2551: ("CBASS_HC2_0", "IVUSR_DUAL_MAIN_0", "V1_S"),
    2713: ("CBASS_AC_CFG_NONSAFE0", "IK3_VXE384MP2_MAIN_0", "S_VBUSM"),
    2817: ("CBASS_AC_CFG0", "ISLAVE_SAFETY_GASKET_MAIN_NAVSS2AC_0", "CFG"),
    2818: ("CBASS_AC_CFG0", "ISLAVE_SAFETY_GASKET_MAIN_ACCFG2ACCFG_0", "CFG"),
    2819: ("CBASS_AC_CFG0", "ISLAVE_SAFETY_GASKET_MAIN_ACCFG2ACCFG_1", "CFG"),
    2824: ("CBASS_AC_CFG0", "IK3_PBIST_8C28P_WRAP_MAIN_AC_ENCODER_0", "CFG"),
}

# The workbook-only firewalls of MAIN_CBASS0, CBASS_IPPHY_SAFE0, CBASS_CSI0
# and CBASS_HC_CFG0 (one region each), as WORKBOOK_COVER above.
# HW-VERIFY(bus): these firewalls guard the ranges of their region resets;
# TI: the appendix's firewall sheets do not list them, the workbook gives
# only region 0's resets (25 0x00780000, 2069 0x02616000, 2115 0x0260A000:
# 4 KB each over the TRM memory map's 1 KB STOG windows
# MAIN_INFRA_TO_MAIN_INFRA_STOG0, IPPHY_TO_RTI_GPU_STOG8,
# IPPHY_TO_IPPHY_STOG1; 2444 0x033B0000 and 2586 0x02AFE000 are in no
# memory-map table); check: as for WORKBOOK_COVER.
WORKBOOK_COVER.update({
    25: ("MAIN_CBASS0", "ISLAVE_SAFETY_GASKET_MAIN_INFRA_0", "CFG"),
    2069: ("CBASS_IPPHY_SAFE0", "ISLAVE_SAFETY_GASKET_MAIN_RTI_GPU_0", "CFG"),
    2115: ("CBASS_IPPHY_SAFE0", "ISLAVE_SAFETY_GASKET_MAIN_IPPHY_0", "CFG"),
    2444: ("CBASS_CSI0", "IK3_PBIST_8C28P_WRAP_MAIN_CSI", "CFG"),
    2586: ("CBASS_HC_CFG0", "IVUSR_DUAL_MAIN_0", "V1_CTL_ECC"),
})

# The workbook-only firewalls of MCU_CBASS0 and WKUP_CBASS0 (one region
# each), as WORKBOOK_COVER above.
# HW-VERIFY(bus): these firewalls guard the ranges of their region resets;
# TI: the appendix's firewall sheets do not list them, the workbook gives
# only region 0's resets (1269 0x40731000, 1270 0x40732000, 179
# 0x42900000: 4 KB each, the config blocks of the source safety gaskets
# MCU_vdc_infra_vbusp_32b_src_safeg0, MCU_vdc_soc_fw_vbusp_32b_src_safeg1
# and WKUP_vdc_infra_vbusp_32b_src_safeg0, register workbook sheets
# 246/247); check: as for WORKBOOK_COVER, with MCU_CBASS0_GLB 0x45B06000
# and WKUP_CBASS0_GLB 0x45B02000.
WORKBOOK_COVER.update({
    179: ("WKUP_CBASS0", "IVDC_INFRA_SAFEG_VBUSP_32B_REF_WKUP2MAIN_INFRA_SAFEG",
          "CFG"),
    1269: ("MCU_CBASS0", "IVDC_INFRA_SAFEG_VBUSP_32B_REF_MCU2MAIN_INFRA_SAFEG",
           "CFG"),
    1270: ("MCU_CBASS0", "IVDC_SOC_FW_SAFEG_VBUSP_32B_REF_FWMCU2MAIN_SAFEG",
           "CFG"),
})


def sha(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest()


def rows(path):
    return list(csv.DictReader(open(path, encoding="utf-8-sig")))


def parse_fwtxt(path):
    """The boot configuration tables and priv-id table of soc_firewalls."""
    txt = open(path, encoding="utf-8").read()

    def table(a, b, n):
        sec = txt[txt.index(a):txt.index(b)]
        t = [x.strip() for x in sec.split("|")][1 + n + 1:]
        out, i = [], 0
        while i + n <= len(t) and t[i].isdigit():
            out.append(t[i:i + n])
            i += n
            if i >= len(t) or t[i] != "":
                break
            i += 1
        return out
    reg = table("## List of Region Based Firewalls",
                "## List of Channelized Firewalls", 10)
    ch = table("## List of Channelized Firewalls", "## List of priv-ids", 8)
    sec = txt[txt.index("## List of priv-ids"):]
    t = [x.strip() for x in sec.split("|")]
    users = {}
    hosts = {}
    i = t.index("HOST-IDs") + 2
    while i + 7 <= len(t) and re.match(r"^[a-z0-9_]+$", t[i]):
        name, pid, s, ns, p, u, hl = t[i:i + 7]
        users[name] = (int(pid), s == "True", ns == "True", p == "True",
                       u == "True")
        for h in hl.split(","):
            if h.strip().isdigit():
                hosts[int(h)] = name
        i += 8
    return reg, ch, users, hosts


def parse_golden(path):
    """TI PDK's after-boot firewall dump (safety_checkers_regcfg.h,
    tifs_fwlConfig): {(fwl, region): [CONTROL, PERMISSION_0-2, START_L,
    START_H, END_L, END_H]}."""
    src = open(path, encoding="utf-8").read()
    body = src[src.index("tifs_fwlConfig["):]
    out = {}
    for m in re.finditer(r"\{\s*(\d+)U,\s*/\* fwlId \*/\s*(\d+)U,"
                         r"\s*/\* numRegions \*/\s*(\d+)U,.*?\{\s*/\*.*?"
                         r"\*/(.*?)\n   \},", body, re.S):
        fid = int(m.group(1))
        for rg, cells in enumerate(re.findall(r"\{([^{}]*)\}",
                                              m.group(4))):
            out[(fid, rg)] = [int(x.strip().rstrip("U"), 16)
                              for x in cells.split(",")]
    return out


def perm(users, cell):
    """'user,rwcd' -> PERMISSION word (TRM 3.2.4, Figure 3-5)."""
    if not cell:
        return 0
    name, rights = cell.split(",")
    pid, s, ns, p, u = users[name]
    bits = 0
    for ok, shift in ((s and p, 0), (s and u, 4), (ns and p, 8),
                      (ns and u, 12)):
        if ok:
            bits |= (("w" in rights) << 0 | ("r" in rights) << 1 |
                     ("c" in rights) << 2 | ("d" in rights) << 3) << shift
    return pid << 16 | bits


OWNERS = {"tifs": "TI_DMSC_FWL_OWNER_TIFS", "hsm": "TI_DMSC_FWL_OWNER_HSM",
          "rm": "TI_DMSC_FWL_OWNER_RM", "none": "TI_DMSC_FWL_NO_OWNER"}


def main():
    appdir, wbdir, fwtxt, memmap, out_dmsc, out_arm = sys.argv[1:7]
    golden = parse_golden(sys.argv[7]) if len(sys.argv) > 7 else {}
    fw = {}
    cover = []
    sums = []
    for name, kind in KINDS:
        path = os.path.join(appdir, name)
        sums.append((name, sha(path)))
        for row in rows(path):
            fid = int(row["Firewall ID"])
            slots = int(row["Number of Priv IDs per Region"])
            base = int(row["Firewall Physical Address"], 16)
            ip = row["IP"]
            tgt = row.get("Target") or row.get("Initiator")
            iface = row["Interface"]
            lo = int(row["Start Address"], 16)
            hi = int(row["End Address"], 16)
            old = fw.get(fid)
            if old and old["kind"] != kind:
                sys.exit("firewall %d in two sheets" % fid)
            if not old:
                old = fw[fid] = {"slots": slots, "regions": 0, "kind": kind,
                                 "ip": ip, "tgt": tgt, "base": base,
                                 "groups": {}}
            old["slots"] = max(old["slots"], slots)
            if kind == "TI_DMSC_FWL_CHANNEL":
                nch = int(row["Number of Channels"])
                size = int(row["Channel Size in bytes"])
                if base not in old["groups"]:
                    first = old["regions"]
                    if base != 0x45000000 + fid * 0x400 + first * 0x20:
                        sys.exit("firewall %d group at %#x" % (fid, base))
                    old["groups"][base] = first
                    old["regions"] += nch
                first = old["groups"][base]
            else:
                if base != 0x45000000 + fid * 0x400:
                    sys.exit("%s: firewall %d at %#x, not 0x45000000 + "
                             "0x400 id" % (name, fid, base))
                old["regions"] = max(old["regions"],
                                     int(row["Firewall Regions"]))
                first, size = 0, 0
            if (fid, iface) in LOCAL or (fid, None) in LOCAL:
                continue
            if iface == DRU_ATOMIC:
                mmr = [c for c in cover if c[7] == tgt and
                       c[8].endswith("_MMR_CFG_DRU")]
                if len(mmr) != 1:
                    sys.exit("firewall %d: no DRU base for %s" % (fid, tgt))
                lo += mmr[0][0]
                hi += mmr[0][0]
                LOGS_AS[fid] = mmr[0][2]
                for off, ln, what in DRU_CHAN_GUARD:
                    cover.append((mmr[0][0] + off,
                                  mmr[0][0] + off + nch * size - 1, fid,
                                  first, size, "TI_J784S4_FWL_PATH_ALL", ip,
                                  tgt, what, base, ln))
            if kind == "TI_DMSC_FWL_INITIATOR":
                if fid not in INITIATOR_PATH:
                    continue
                path_c = "TI_J784S4_FWL_PATH_" + INITIATOR_PATH[fid]
            elif (ip == "NAVSS512J7AM_VIRTSS_DATA_CBASS" and
                  re.match(r"^(NB|AC)_SLV", iface)):
                path_c = "TI_J784S4_FWL_PATH_NAVSS0"
            else:
                path_c = "TI_J784S4_FWL_PATH_ALL"
            cover.append((lo, hi, fid, first, size, path_c, ip, tgt, iface,
                          base))

    # Workbook: FW region reset addresses, GLB PIDs.
    wb_sum = hashlib.sha256()
    add_vpac_scr(fw)
    resets = {}
    pids = {}
    wbonly = {}
    for f in sorted(glob.glob(os.path.join(wbdir, "*.csv"))):
        data = open(f, "rb").read()
        rr = list(csv.reader(data.decode("utf-8-sig").splitlines()))
        if not rr or len(rr[0]) < 3:
            continue
        hdr = rr[0]
        ninst = 1 if hdr[1] == "Length" else 2
        col = {n: i for i, n in enumerate(hdr[ninst:], ninst)}
        # The _GLB PIDs from every instance column (those before the
        # first of Length / Register Offset): sheets 41/42 give four,
        # C71SS0-3, and C71SS2's pair (0x45BC3000/3400) read 0 when only
        # two were taken. Region resets keep the first two columns.
        meta = [i for i, n in enumerate(hdr)
                if n in ("Length", "Register Offset")]
        npid = max(ninst, meta[0]) if meta else ninst
        hit = False
        for r in rr[1:]:
            if len(r) < len(hdr) or r[col["Field"]] != "":
                continue
            reg = r[col["Register Name"]]
            region = r[col["Region"]]
            if region in VPAC_SCR_REGIONS:
                region = "VPAC_SCR_FW"  # CBASS_FW registers: scanned below
            if reg.upper().endswith("GLB_PID"):
                for k in range(npid):
                    try:
                        a = int(r[k].replace(" ", "").rstrip("h"), 16)
                    except ValueError:
                        continue
                    pids[a] = int(r[col["Reset"]].rstrip("h") or "0", 16)
                    hit = True
            for k in range(ninst):
                try:
                    a = int(r[k].replace(" ", "").rstrip("h"), 16)
                except ValueError:
                    continue
                m = re.search(r"_REGION_(\d+)_(START|END)_ADDRESS_([LH])$",
                              reg)
                mp = re.search(r"_REGION_(\d+)_PERMISSION_(\d)$", reg)
                if region.upper().endswith("_FW") and (m or mp) and \
                        0x45000000 <= a < 0x45700000 and \
                        (a - 0x45000000) // 0x400 not in fw:
                    # A firewall of the workbook the appendix sheets lack:
                    # region based, its regions and Priv-ID slots as the
                    # workbook's registers give them.
                    fid = (a - 0x45000000) // 0x400
                    rg = (a - 0x45000000) % 0x400 // 0x20
                    if rg != int((m or mp).group(1)):
                        continue    # a region of the firewall before it
                    # the MCU/WKUP sheets' firewalls are outside MAIN
                    mcu = re.search(r"-(mcu|wkup)-", os.path.basename(f))
                    v = wbonly.setdefault(fid, {"regions": 0, "slots": 1,
                                                "ip": "MCU_CBASS0" if mcu
                                                else region})
                    v["regions"] = max(v["regions"], rg + 1)
                    if mp:
                        v["slots"] = max(v["slots"], int(mp.group(2)) + 1)
                if region.upper().endswith("_FW") and m and \
                        0x45000000 <= a < 0x45800000:
                    fid = (a - 0x45000000) // 0x400
                    rg = (a - 0x45000000) % 0x400 // 0x20
                    if (fid not in fw and fid not in wbonly) or \
                            rg != int(m.group(1)):
                        continue
                    w = {"START": 0, "END": 2}[m.group(2)] + \
                        (m.group(3) == "H")
                    v = int(r[col["Reset"]].rstrip("h") or "0", 16)
                    resets.setdefault((fid, rg), [0, 0, 0xfff, 0])[w] = v
                    hit = True
        if hit:
            wb_sum.update(data)
    resets = {k: v for k, v in resets.items() if v != [0, 0, 0xfff, 0]}
    for fid, v in wbonly.items():
        fw[fid] = {"slots": v["slots"], "regions": v["regions"],
                   "kind": "TI_DMSC_FWL_REGION", "ip": v["ip"],
                   "tgt": "(register workbook only)",
                   "base": 0x45000000 + fid * 0x400, "groups": {}}
    for fid, (ip, tgt, iface) in sorted(WORKBOOK_COVER.items()):
        if fid not in wbonly:
            sys.exit("WORKBOOK_COVER: %d is not a workbook-only firewall"
                     % fid)
        rr = sorted({(rs[1] << 32 | rs[0], rs[3] << 32 | rs[2])
                     for (f, rg), rs in resets.items() if f == fid})
        merged = []
        for lo, hi in rr:
            if merged and lo <= merged[-1][1] + 1:
                merged[-1][1] = max(merged[-1][1], hi)
            else:
                merged.append([lo, hi])
        for lo, hi in merged:
            cover.append((lo, hi, fid, 0, 0, "TI_J784S4_FWL_PATH_ALL", ip,
                          tgt, iface, fw[fid]["base"]))
    for fid, (inst, blk, nreg) in sorted(VPAC_SCR.items()):
        if not blk.startswith(("SCRPFW_", "SCRMFW_")):
            continue
        rr = sorted({(rs[1] << 32 | rs[0], rs[3] << 32 | rs[2])
                     for (f, rg), rs in resets.items() if f == fid})
        merged = []
        for lo, hi in rr:
            if merged and lo <= merged[-1][1] + 1:
                merged[-1][1] = max(merged[-1][1], hi)
            else:
                merged.append([lo, hi])
        if blk.startswith("SCRMFW_"):
            loc = VPAC_SL2[inst] + int(blk[12]) * VPAC_SL2_BANK
            ip, iface = inst + "_SCRM", "SL2"
        else:
            loc = VPAC_LOCAL[inst]
            ip, iface = inst + "_SCRP", "CFG"
        for lo, hi in merged:
            cover.append((loc + lo, loc + hi, fid, 0, 0,
                          "TI_J784S4_FWL_PATH_ALL", ip,
                          inst + " " + blk[7:-3], iface, fw[fid]["base"],
                          0, loc))

    # The GLB loggers of Tables 2-1 to 2-3.
    glbs = {}
    lines = open(memmap, encoding="utf-8").read().splitlines()
    for i, ln in enumerate(lines):
        m = re.match(r"^\s*(\S+)\s+0x00(45B[0-9A-F]{5})\s+0x00", ln)
        if not m:
            continue
        nm = m.group(1)
        if nm.endswith("_G") and i + 1 < len(lines) and \
                lines[i + 1].strip() == "LB":
            nm += "LB"
        if not nm.endswith("GLB"):
            continue
        a = int(m.group(2), 16)
        glbs[a] = nm
    glb_list = sorted(glbs.items())
    glb_index = {nm: i for i, (a, nm) in enumerate(glb_list)}
    glb_by_base = {a: i for i, (a, nm) in enumerate(glb_list)}

    def glb_of(fid, ip):
        fid = LOGS_AS.get(fid, fid)
        if ip in GLB_OF_IP:
            return glb_index.get(GLB_OF_IP[ip], -1)
        return glb_by_base.get(fw[fid]["base"] + 0xB80000, -1)

    # VPAC_SCR against the workbook: no reset of a region past the count
    for fid, rg in resets:
        if fid in VPAC_SCR and rg >= VPAC_SCR[fid][2]:
            sys.exit("VPAC_SCR: firewall %d has region %d" % (fid, rg))

    # Boot configuration.
    breg, bch, users, hosts = parse_fwtxt(fwtxt)
    boot = []
    for r in breg:
        fid, rg, owner, bgfg, dg, lo, hi = (int(r[0]), int(r[1]), r[2], r[3],
                                            r[4], r[5], r[6])
        if fid not in fw:
            sys.exit("boot config: firewall %d not in the appendix" % fid)
        if lo:
            lo, hi = int(lo, 16), int(hi, 16)
        else:
            # No address in TI's table: the firewall's whole protected
            # range (one interface), or for 5140/5141 region 23 the MSMC
            # communication memory the DMSC places (TI's note below the
            # table: "based on the MSMC memory configuration").
            cs = [c for c in cover if c[2] == fid]
            if fid in (5140, 5141) and rg == 23:
                lo = hi = 0
            else:
                lo = min(c[0] for c in cs)
                hi = max(c[1] for c in cs)
        ctl = 0xa | 0x200 | ((bgfg == "Background") << 8)
        p = [perm(users, x) for x in r[7:10]]
        boot.append((fid, rg, rg, OWNERS[owner], dg == "SOC_DEVGRP_MAIN",
                     ctl, p, lo, hi))
    for r in bch:
        fid, owner, dg, c0, c1 = int(r[0]), r[1], r[2], int(r[3]), int(r[4])
        p = [perm(users, x) for x in r[5:8]]
        boot.append((fid, c0, c1, OWNERS[owner], dg == "SOC_DEVGRP_MAIN",
                     0xa | 0x200, p, 0, 0))

    # TI's after-boot values where TI PDK's safety checker dump has them
    # (CONTROL and PERMISSION_0-2; the addresses stay TISCI's): each boot
    # entry's regions the dump holds take the dump's words, and the rest of
    # the entry (channels beyond the dump's first one or two) those of the
    # entry's last region in the dump. A region with no owner whose dump
    # CONTROL is not enabled keeps TISCI's values (software may have
    # removed it before the dump: TI's SBL removes MCU MSRAM region 1).
    n_golden = 0
    if golden:
        nb = []
        for e in boot:
            fid, a, b, own, mn, ctl, p, lo, hi = e
            last = None
            for rg in range(a, b + 1):
                g = golden.get((fid, rg))
                if g and own == OWNERS["none"] and (g[0] & 0xf) != 0xa:
                    g = None
                if g:
                    last = g
                    n_golden += 1
                    nb.append((fid, rg, rg, own, mn, g[0], g[1:4], lo, hi))
                elif last is not None:
                    nb.append((fid, rg, rg, own, mn, last[0], last[1:4],
                               lo, hi))
                else:
                    # not in the dump: TISCI's slots, and the CONTROL the
                    # dump shows for this firewall's first channel
                    g0 = golden.get((fid, 0))
                    if g0 and fw[fid]["kind"] == "TI_DMSC_FWL_CHANNEL" \
                            and (g0[0] & 0xf) == 0xa:
                        ctl = g0[0]
                    nb.append((fid, rg, rg, own, mn, ctl, p, lo, hi))
        # merge runs of equal consecutive entries back into ranges
        boot = []
        for e in nb:
            if boot and boot[-1][0] == e[0] and boot[-1][2] + 1 == e[1] and \
                    boot[-1][3:] == e[3:] and \
                    golden.get((e[0], e[1])) is None:
                boot[-1] = boot[-1][:2] + (e[2],) + boot[-1][3:]
            else:
                boot.append(e)

    with open(out_dmsc, "w") as o:
        w = o.write
        w("/* SPDX-License-Identifier: GPL-2.0-or-later */\n")
        w("/* Generated by scripts/ti-dmsc-gen-fwl.py: do not edit. */\n")
        w("/*\n * J784S4 firewalls: TRM SPRUJ52E appendix 20250628, sheets\n")
        for name, s in sums:
            w(" *   %s sha256 %s\n" % (name, s))
        w(" * register workbook 20250808 FW/GLB sheets sha256 %s\n"
          % wb_sum.hexdigest())
        w(" * TISCI 12.02.03 soc_firewalls.txt sha256 %s\n" % sha(fwtxt))
        if golden:
            w(" * TI PDK safety_checkers_regcfg.h sha256 %s (%d regions "
              "after boot)\n" % (sha(sys.argv[7]), n_golden))
        w(" * %d firewall IDs, %d regions/channels; %d region resets; "
          "%d boot entries.\n */\n" %
          (len(fw), sum(v["regions"] for v in fw.values()), len(resets),
           len(boot)))
        w("static const TIDmscFwl j784s4_fwls[] = {\n")
        for fid in sorted(fw):
            v = fw[fid]
            w("    { %5d, %d, %4d, %s, %d }, /* %s %s */\n"
              % (fid, v["slots"], v["regions"], v["kind"],
                 v["ip"] not in NOT_MAIN, v["ip"], v["tgt"]))
        w("};\n\n/* START/END_ADDRESS L, H, L, H resets other than 0, 0, "
          "FFFh, 0 */\n")
        w("static const TIDmscFwlReset j784s4_fwl_resets[] = {\n")
        for (fid, rg), v in sorted(resets.items()):
            w("    { %5d, %2d, 0x%08x, 0x%04x, 0x%08x, 0x%04x },\n"
              % (fid, rg, v[0], v[1], v[2], v[3]))
        w("};\n\n/*\n * System firmware's boot configuration (TISCI "
          "soc_firewalls): ID, first and\n * last region or channel, owner, "
          "MAIN devgrp, CONTROL (ENABLE Ah,\n * CACHE_MODE, BACKGROUND), "
          "PERMISSION_0-2, START, END (0, 0: the DMSC's\n * MSMC "
          "communication memory).\n */\n")
        w("static const TIDmscFwlBoot j784s4_fwl_boot[] = {\n")
        for fid, a, b, own, mn, ctl, p, lo, hi in boot:
            w("    { %5d, %4d, %4d, %s, %d, 0x%03x, { 0x%06x, 0x%06x, "
              "0x%06x }, 0x%x, 0x%x },\n"
              % (fid, a, b, own, mn, ctl, p[0], p[1], p[2], lo, hi))
        w("};\n")
        w("\n/*\n * Host IDs and their Priv-ID (TISCI soc_firewalls "
          "\"List of priv-ids\"): host,\n * Priv-ID, and the "
          "PERMISSION nibbles of the contexts the host is (secure\n"
          " * supervisor 3:0, secure user 7:4, non-secure supervisor "
          "11:8, non-secure\n * user 15:12).\n */\n")
        w("static const TIDmscFwlHost j784s4_fwl_hosts[] = {\n")
        for h in sorted(hosts):
            pid, hs, hns, hp, hu = users[hosts[h]]
            ctx = 0
            for ok, shift in ((hs and hp, 0), (hs and hu, 4),
                              (hns and hp, 8), (hns and hu, 12)):
                if ok:
                    ctx |= 0xf << shift
            w("    { %3d, %3d, 0x%04x }, /* %s */\n"
              % (h, pid, ctx, hosts[h]))
        w("};\n")

    cover.sort()
    with open(out_arm, "w") as o:
        w = o.write
        w("/* SPDX-License-Identifier: GPL-2.0-or-later */\n")
        w("/* Generated by scripts/ti-dmsc-gen-fwl.py: do not edit. */\n")
        w("/*\n * J784S4 firewall coverage (TRM SPRUJ52E appendix 20250628 "
          "sheets 004-006,\n * Start/End Address per interface) and the "
          "_GLB exception loggers (TRM\n * Tables 2-1 to 2-3, %s; PIDs "
          "from the register workbook 20250808).\n * Workbook-only firewalls "
          "%s: the ranges\n * of their region resets (register workbook "
          "20250808, WORKBOOK_COVER).\n */\n"
          % (os.path.basename(memmap),
             ", ".join(str(f) for f in sorted(WORKBOOK_COVER))))
        w("static const TIJ784S4FwlGlb j784s4_fwl_glbs[] = {\n")
        for a, nm in glb_list:
            w('    { "%s", 0x%08x, 0x%08x },\n' % (nm, a, pids.get(a, 0)))
        w("};\n\n")
        w("static const TIJ784S4FwlCover j784s4_fwl_cover[] = {\n")
        for lo, hi, fid, first, size, path_c, ip, tgt, iface, base, \
                *ln in cover:
            ln = "".join(", %d" % v if not k else ", 0x%x" % v
                         for k, v in enumerate(ln))
            w("    { 0x%011x, 0x%011x, %5d, %4d, %5d, %s, %3d%s }, "
              "/* %s %s */\n"
              % (lo, hi, fid, first, size, path_c, glb_of(fid, ip), ln, tgt,
                 iface))
        w("};\n")
    print("%d firewalls, %d regions, %d resets, %d boot, %d cover, %d glb"
          % (len(fw), sum(v["regions"] for v in fw.values()), len(resets),
             len(boot), len(cover), len(glb_list)), file=sys.stderr)
    nog = sorted({c[6] for c in cover if glb_of(c[2], c[6]) < 0})
    print("no logger: %s" % nog, file=sys.stderr)


main()
