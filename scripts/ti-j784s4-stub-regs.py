#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Generate hw/arm/ti-j784s4-stub-regs.c.inc: TI's reset values and
# per-bit write access of the J784S4 blocks the model leaves unmodelled
# (ti-j784s4-unmodelled.c serves them), from the per-register split of
# TI's register workbook J784S4_Registers_Public_20250808 that the
# project's tools/ti-doc-split.py makes (one .md per register, with
# "Offset", "Length", "Reset", "Instances" lines and a field table; a
# long field table goes on in NAME.part02.md, ...). Only facts are taken
# (register name, address, reset value, field bit ranges and their
# access); TI's text is not copied.
#
# Output: one row per run of 32-bit words at an absolute address, sorted,
# for the words that read non-zero at reset or take a write (a run: the
# consecutive words of one register or register array with the same
# values, so an array of 1024 alike entries is one row): address, the
# number of words, reset, the masks of the bits stored (R/W), cleared by
# a 1 (R/W1TC) and set by a 1 (R/W1TS), the mask of the bits that read 0 (fields TI says read 0 or
# clear themselves, the RAZ list below), and the register. R, W, R/WD,
# R/WI, R/WTD, R/WTC and NONE bits are not stored: W reads 0; the others
# are TI's counters (TRM 12.10.6.3) and read their reset.
# Register arrays ("+ (j * Nh); where j = 0 to Md") are expanded, and
# so are the arrays with no formula whose stride and count TI gives
# elsewhere (STRIDE); the others are listed with a reason (SKIP). 64-bit
# registers give two words. Left out: PCIe's DATA_MEM windows and the
# blocks the model has (MODELLED). Anything the parser does not know is
# an error, not a silent drop.
#
# Usage: ti-j784s4-stub-regs.py <split-dir> <sheet-dir>... > OUT.c.inc
#   e.g. <trm-split>/j784s4-registers-public-20250808
#        218-217-pcie0 246-245-usb0 157-156-mcasp0
#        114-113-epwm0 ...

import os
import re
import sys

OFF = re.compile(r'^- Offset: 0x([0-9A-F]+)(?: \+ \(j \* ([0-9A-F]+)h\); '
                 r'where j = 0 to (\d+)d)? \(TI: [^\n]*\) · '
                 r'Length: (\d+) bits$', re.M)
RST = re.compile(r'^- Reset: ([0-9A-F]+)h$', re.M)
INST = re.compile(r'^- Instances: (.*)$', re.M)
ONE = re.compile(r'^(\S+) 0x([0-9A-F]+) \([0-9A-F ]+h\)$')
FORM = re.compile(r'^(\S+) ((?:[0-9A-F]{4} )*[0-9A-F]{4})h \+ formula$')
TITLE = re.compile(r'^# (\S+) \((\S+)\)(?: \(part 1 of \d+\))?$', re.M)
FIELD = re.compile(r'^\| (\d+)(?::(\d+))? \| ([^|]*) \| ([^|]*?) \|', re.M)
ROW = re.compile(r'^\| (?!Bits |---)', re.M)
STORE = {'R/W': 0, 'R/W1TC': 1, 'R/W1TS': 2}
# not stored (read their reset): R/WD, R/WI (TRM 12.10.6.3: decrement or
# increment by a write) and the timeout gaskets' R/WTD count and R/WTC
# timer (a write decrements or clears a hardware counter)
KNOWN = set(STORE) | {'R', 'W', 'R/WD', 'R/WI', 'R/WTD', 'R/WTC', 'NONE'}
RSVD = re.compile(r'RSVD|RESERVED')     # a reserved field may name no access
MAX_ARRAY = 16384
# data windows (PCIe DAT0/DAT1): memory beyond the SoC, not registers
DATA = re.compile(r'_DATA_MEM')
# registers of blocks the model has: never served by the stub (DSS0's
# whole sheet is ti-k3-dss.c's, scripts/ti-k3-dss-regs.py)
# (ti-j784s4-periph-ecc.c.inc models the PCIE0-3 and USB0 ECC_AGGRs; the
# CBASS QoS model, ti-j784s4.c, maps NAVSS0 and MCU_NAVSS0 MODSS DMSC_QOS;
# the firewall model, ti-j784s4-fwl.c, serves every DMSC_FW and DMSC_GLB
# register view, here DMPAC's and the NAVSS0/MCU_NAVSS0 MODSS ones; USB0,
# ti-k3-usbss.c: all of USBSS_CMN and RAMS_INJ_CFG, the controller's OTG
# (USBDRD) and ASF blocks, the xHC's Supported Protocol capabilities with
# their PSI dwords and its USB Legacy Support capability; the xHC's
# USBCMD/USBSTS, left out since ti-k3-usbss.c served them: the whole xHC
# (capability, operational, runtime and doorbell registers, 0x06010000
# on) is now QEMU's sysbus-xhci mapped over the stub, so the stub's other
# xHC entries are never reached, the rest of its xECP list from 0x06018000
# (TI's Cadence capabilities) still is; DMPAC0_CTSET_0,
# sheet 85, is ti-k3-ctset2.c; DMPAC0_INTD_0, sheet 92, ti-k3-dmpac-intd.c;
# DMPAC0_DOF_0, sheet 86, is ti-k3-dmpac-dof.c; DMPAC0's DMPAC_REGS
# (sheet 84) is ti-j784s4-dmpac-top.c; DMPAC0_FOCO_0/1, sheets
# 89/90, are ti-j784s4-dmpac-foco.c; ATL0, sheet 4, is ti-j784s4-atl.c;
# EPWM0-5, sheet 113, is ti-k3-epwm.c;
# the PCIE0-3 CPTS, sheet 217, is a ti-k3-cpts per instance, ti-j784s4.c
# ti_j784s4_realize_pcie(); the Root Port header words and LM registers
# hw/pci-host/ti-j7-pcie.c owns;
# DMPAC0_DRU_0, sheet 87, is hw/dma/ti-k3-dru.c; the NAVSS0 Timer
# Managers, sheets 205/206, are ti-k3-timermgr.c: every register and view
# of them; MCASP0-4, sheet 156, is hw/audio/ti-mcasp.c; GPMC0, sheet 127,
# is ti-k3-gpmc.c)
MODELLED = re.compile(r'_ECC_AGGR\d?_|^ECC_AGGR_|_MODSS_DMSC_QOS|'
                      r'^GPMC_|'
                      r'^PCIE_CORE_CPTS_CFG_CPTS_VBUSP_|'
                      r'^PCIE_CORE_DBN_CFG_PCIE_CORE_RC_I_RC_PCIE_BASE_I_'
                      r'(VENDOR_ID_DEVICE_ID|REVISION_ID_CLASS_CODE|'
                      r'RC_BAR_[01]|PCIE_IO_BASE_LIMIT(_UPPER)?|'
                      r'PCIE_PREFETCH_(BASE_LIMIT|BASE_UPPER|LIMIT_UPPER))$|'
                      r'^PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_'
                      r'(VENDOR_ID_REG|RC_BAR_CONFIG_REG)$|'
                      r'^DMPAC_CTSET_0_|^DMPAC_INTD_0_|^DMPAC_DOF_0_|'
                      r'^DMPAC_DMPAC_REGS_|'
                      r'^DMPAC_FOCO_\d_|^DMPAC_DRU_0_|'
                      r'^ATL_MMR_|^MCASP_|'
                      r'^NAVSS_TIMERMGR_[01]_|'
                      r'^EPWM_|'
                      r'_DMSC_(FW|GLB)_|'
                      r'^USB_MMR_MMRVBP_USBSS_CMN_|^USB_RAMS_INJ_CFG_|'
                      r'_USBSS_DRD_ADDR_MAP_(USBDRD|ASF)_REGISTER_BLOCK_|'
                      r'_XHCI_REGISTER_BLOCK_(XECP_SUPP_USB[23]_|XECP_PSI_|'
                      r'PSI_SUPER_SPEED$|XECP_USBLEG)|'
                      r'_XHCI_REGISTER_BLOCK_USB(CMD|STS)$')

# Registers TI gives the address of another register of the same sheet
# (two rows at one address with different resets): the one listed here
# is left out, the other keeps the address. Each entry must match a
# register, else an error. HW-VERIFY(debug) in
# ti-j784s4-debugss-wrap.c.inc names the check on a board.
SHADOWED = [
    # DEBUGSS_WRAP0 rom_table_0: ROM_ENTRY0-2 at 0x0-0x8 and
    # ROM_MANUAL_ENTRY0-63 at 0x8-0x104: ROM_ENTRY2 keeps 0x8
    (re.compile(r'^ROM_TABLE_0_[01]_ROM_MANUAL_ENTRY0$'),
     'sheet 082: ROM_ENTRY2 at the same offset 0x8'),
    # rom_table_0: COMPID0-3 all at 0x3FC: COMPID0 keeps it
    (re.compile(r'^ROM_TABLE_0_[01]_COMPID[123]$'),
     'sheet 082: COMPID0-3 all at offset 0x3FC'),
    # rom_table_1: DEBUG_CELL0-11 at 0x24-0x50, EXTCSCOMP0-11 at
    # 0x50-0x7C: DEBUG_CELL11 keeps 0x50
    (re.compile(r'^ROM_TABLE_1_[01]_EXTCSCOMP0$'),
     'sheet 082: DEBUG_CELL11 at the same offset 0x50'),
]

# Fields TI says read 0 or clear themselves (a reviewed list):
# (register, field). A listed field the sheets do not have
# is an error. kind: reads0 (TI: a read returns 0) or selfclear (TI: the
# hardware clears it; HW-VERIFY(stub) in ti-j784s4-unmodelled.c).
RAZ = {
    ('CCDEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_EOI',
     'EOI_VECT'),  # reads0 R/W 025-24-ccdebugss0
    ('CCDEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_OPCTRL',
     'FLUSH'),  # selfclear R/W 025-24-ccdebugss0
    ('CCDEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_OPCTRL',
     'OUTFLUSH'),  # selfclear R/W 025-24-ccdebugss0
    ('CCDEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_OPCTRL',
     'SYNCREQ'),  # reads0 R/W 025-24-ccdebugss0
    ('CCDEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_TBR_CTRL',
     'SRST'),  # reads0 R/W 025-24-ccdebugss0
    ('DEBUGSS_CTSET2_WRAP_CFG_CTSET2_CFG_CTGRST0',
     'RESET'),  # selfclear R/W 081-80-debugss0
    ('DEBUGSS_CTSET2_WRAP_CFG_CTSET2_CFG_CTGRST1',
     'RESET'),  # selfclear R/W 081-80-debugss0
    ('DEBUGSS_CTSET2_WRAP_CFG_CTSET2_CFG_CTSETSYSCFG',
     'SOFTRESET'),  # reads0 R/W 081-80-debugss0
    ('DEBUGSS_CTSET2_WRAP_CFG_CTSET2_CFG_STPFFCR',
     'FORCEFLUSH'),  # selfclear R/W 081-80-debugss0
    ('DEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_EOI',
     'EOI_VECT'),  # reads0 R/W 081-80-debugss0
    ('DEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_OPCTRL',
     'FLUSH'),  # selfclear R/W 081-80-debugss0
    ('DEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_OPCTRL',
     'OUTFLUSH'),  # selfclear R/W 081-80-debugss0
    ('DEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_OPCTRL',
     'SYNCREQ'),  # reads0 R/W 081-80-debugss0
    ('DEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG_TBR_CTRL',
     'SRST'),  # reads0 R/W 081-80-debugss0
    ('ELM_SYSCONFIG',
     'SOFTRESET'),  # reads0 R/W 113-112-elm0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_DTI_ATS_CTRL',
     'CONREQ'),  # selfclear R/W 218-217-pcie0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_DTI_ATS_CTRL',
     'DISCONREQ'),  # selfclear R/W 218-217-pcie0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_GEN3_GEN4_LINK_EQ_CTRL_REG',
     'EP16GRE'),  # selfclear R/W 218-217-pcie0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_GEN3_GEN4_LINK_EQ_CTRL_REG',
     'EP8GRE'),  # selfclear R/W 218-217-pcie0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_LINKWIDTH_CONTROL_REG',
     'EPLSCRL'),  # selfclear R/W 218-217-pcie0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_LINKWIDTH_CONTROL_REG',
     'RL'),  # selfclear R/W 218-217-pcie0
    ('PCIE_CORE_DBN_CFG_PCIE_CORE_LM_I_REGF_LM_PCIE_BASE_I_MARGINING_LOCAL_CONTROL_REG',
     'MSR'),  # selfclear R/W 218-217-pcie0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_EP_CMD',
     'DFLUSH'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_EP_CMD',
     'EPRST'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_EP_CMD',
     'REQ_CMPL'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CMD',
     'SDNFW'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CMD',
     'SDNLTM'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CMD',
     'SPKT'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CONF',
     'LGO_L0'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CONF',
     'LGO_SSINACT'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CONF',
     'LGO_U1'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_USBSS_DEV_REGISTER_BLOCK_USB_CONF',
     'LGO_U2'),  # selfclear R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_CRCR_HI',
     'CRPTR_H'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_CRCR_LO',
     'CA'),  # reads0 R/W1TS 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_CRCR_LO',
     'CRPTR_L'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_CRCR_LO',
     'CS'),  # reads0 R/W1TS 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_CRCR_LO',
     'RCS'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_DB0',
     'DB_STREAM_ID'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_DB0',
     'DB_TARGET'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_DB_j',
     'DB_STREAM_ID'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_DB_j',
     'DB_TARGET'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_PORTSC1USB2',
     'LWS'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_PORTSC1USB2',
     'PR'),  # selfclear R/W1TS 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_PORTSC1USB3',
     'LWS'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_PORTSC1USB3',
     'PR'),  # selfclear R/W1TS 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_PORTSC1USB3',
     'WPR'),  # reads0 R/W1TS 246-245-usb0
    # (USBCMD's CRS, CSS and HCRST: left out with USBCMD, QEMU's xHCI's)
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_XECP_AUX_CTRL_REG1',
     'FORCE_PM_STATE'),  # reads0 R/W 246-245-usb0
    ('USB_VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP_USBSS_DRD_ADDR_MAP_XHCI_REGISTER_BLOCK_XECP_PORT_1_REG',
     'U1_LFPS_TIME_WR_STROBE'),  # reads0 R/W 246-245-usb0
}
# Not in RAZ: PCIe PTM_LOCAL_CONTROL PTMRQEN (217_PCIE0). TI clears it
# only once a PTM dialog has got the PTM master time (single request
# mode); periodic mode keeps it set. A dialog needs a link partner, and a
# stubbed PCIe has none, so the bit stays as written (R/W).

# Register arrays ("_j", "_j_k" in the name) whose sheet gives no
# "where j" formula. Each one must be in STRIDE or SKIP, or be all zero
# and read-only (no row at any j); anything else is an error, not a
# silent j = 0 only. An entry that matches nothing is an
# error too.
ARRAY = re.compile(r'_[jk](?=_|$)')
# (name, stride, count): j = 0 to count - 1 at offset + j * stride
STRIDE = [
    # 112_ELM0, per syndrome polynomial: 8 (TI, ELM_IRQSTS LOC_VALID_0-7,
    # ELM_PAGE_CTRL SECTOR_0-7); 40h per syndrome, 100h per error-location
    # set (TI's kernel, drivers/mtd/nand/raw/omap_elm.c
    # SYNDROME_FRAGMENT_REG_SIZE, ERROR_LOCATION_SIZE)
    (re.compile(r'^ELM_SYNDROME_FRAGMENT_[0-6]_j$'), 0x40, 8),
    (re.compile(r'^ELM_(LOCATION_STS|ERROR_LOCATION_\d+)_j$'), 0x100, 8),
    # 245_USB0 xHCI doorbells of the device slots: an array of 32-bit
    # doorbell registers, one per slot (TI, DB_j); MaxSlots 40h (TI,
    # HCSPARAMS1 MAXSLOTS reset)
    (re.compile(r'_XHCI_REGISTER_BLOCK_DB_j$'), 4, 64),
]
# reset of entries j >= 1 where TI gives another one than j = 0's
# (GPMC_CONFIG7_j's F00h for CS1-CS7 went with GPMC0 to ti-k3-gpmc.c)
REST_RESET = {}
# (name, why): only j = 0 (the sheet's own offset) is served; the
# others read 0 and ignore writes, logged under -d unimp
SKIP = [
    (re.compile(r'^PCIE_CORE_VMAP_MMRS_(TRANS_(CTRL|REQID|VIRTID)|'
                r'EXT_DESC)_j$'),
     'TRM 12.2.3.3.8.3 gives 32 match/mask sets per VMAP but no stride; '
     'no count for EXT_DESC'),
    (re.compile(r'^NAVSS_PVU_\d_.*_TLBIF_TLB_VIRT_(CHAIN_j|'
                r'TLB_ENTRY\d_j_k)$'),
     'TRM table 5-85: 64 TLBs of 8 entries; no TLB or entry stride'),
]


class Bad(Exception):
    pass


def read_reg(paths):
    """The register's text: part 1, then the field rows of the others."""
    t = open(paths[0], encoding='utf-8').read()
    for p in paths[1:]:
        t += '\n' + ''.join(m.group(0) + '\n' for m in re.finditer(
            r'^\| .*$', open(p, encoding='utf-8').read(), re.M)
            if not m.group(0).startswith(('| Bits ', '|---')))
    return t


def bases_of(ins, path):
    out = []
    for i in ins.split(' · '):
        m = ONE.match(i) or FORM.match(i)
        if not m:
            raise Bad('%s: instance "%s" not understood' % (path, i))
        out.append(int(m.group(2).replace(' ', ''), 16))
    return out


def first(table, name, used):
    """The index of @table's first entry that matches @name, or None."""
    for i, e in enumerate(table):
        if e[0].search(name):
            used.add(i)
            return i
    return None


def parse(paths, raz_seen, used):
    path = paths[0]
    t = read_reg(paths)
    m, o, rs, ins = TITLE.search(t), OFF.search(t), RST.search(t), \
        INST.search(t)
    if not (m and o and rs and ins):
        raise Bad('%s: no title, Offset/Length, Reset or Instances line'
                  % path)
    name, width = m.group(1), int(o.group(4))
    if DATA.search(name) or MODELLED.search(name):
        return None
    if first(SHADOWED, name, used['shadowed']) is not None:
        return None
    if width not in (16, 32, 64):
        raise Bad('%s: %d-bit register' % (path, width))
    masks, raz, nfield = [0, 0, 0], 0, 0
    for f in FIELD.finditer(t):
        hi = int(f.group(1))
        lo = int(f.group(2)) if f.group(2) else hi
        acc = f.group(4).strip()
        if not acc and RSVD.match(f.group(3).strip()):
            acc = 'NONE'
        if acc not in KNOWN or hi < lo or hi >= width:
            raise Bad('%s: field %s bits %d:%d access "%s"' %
                      (path, f.group(3).strip(), hi, lo, acc))
        nfield += 1
        bits = ((1 << (hi - lo + 1)) - 1) << lo
        k = STORE.get(acc)
        if k is not None:
            masks[k] |= bits
        if (name, f.group(3).strip()) in RAZ:
            raz |= bits
            raz_seen.add((name, f.group(3).strip()))
    if nfield != len(ROW.findall(t)):
        raise Bad('%s: a field row not understood' % path)
    off = int(o.group(1), 16)
    bases = bases_of(ins.group(1), path)
    reset = int(rs.group(1), 16)
    resets = [reset]
    if o.group(2):
        if re.search(r'_k(?=_|$)', name):
            raise Bad('%s: a "where j" formula for a j_k array' % path)
        n = int(o.group(3)) + 1
        if n > MAX_ARRAY:
            raise Bad('%s: array of %d' % (path, n))
        offs = [j * int(o.group(2), 16) for j in range(n)]
    elif ARRAY.search(name):
        s = first(STRIDE, name, used['stride'])
        if s is not None:
            stride, n = STRIDE[s][1:]
            offs = [j * stride for j in range(n)]
            resets = [reset] + [REST_RESET.get(name, reset)] * (n - 1)
        elif first(SKIP, name, used['skip']) is None and \
                (reset or any(masks)):
            raise Bad('%s: array with no "where j" formula, not in STRIDE '
                      'or SKIP' % path)
        else:
            offs = [0]
    else:
        offs = [0]
    if name in REST_RESET:
        used['rest'].add(name)
        if len(resets) < 2:
            raise Bad('%s: REST_RESET for no array' % path)
    resets += [reset] * (len(offs) - len(resets))
    return dict(name=name, sheet=m.group(2), off=off, width=width,
                reset=reset, masks=masks, raz=raz,
                addrs=[(b + j, r) for b in bases
                       for j, r in zip(offs, resets)])


def registers(d):
    """Each register's files in @d: NAME.md, or NAME.part01.md, ..."""
    regs = {}
    for f in sorted(os.listdir(d)):
        if f.startswith('index') or not f.endswith('.md'):
            continue
        stem = re.sub(r'\.part\d+\.md$|\.md$', '', f)
        regs.setdefault(stem, []).append(os.path.join(d, f))
    return [sorted(v) for _, v in sorted(regs.items())]


def main():
    split, sheets = sys.argv[1], sys.argv[2:]
    words, owner = {}, {}
    nregs = 0
    raz_seen, errors = set(), []
    used = dict(stride=set(), skip=set(), rest=set(), shadowed=set())
    for sheet in sheets:
        for paths in registers(os.path.join(split, sheet)):
            try:
                r = parse(paths, raz_seen, used)
            except Bad as e:
                errors.append(str(e))
                continue
            if r is None:
                continue
            nregs += 1
            if not (r['reset'] or any(r['masks'])):
                continue
            for a, rst in r['addrs']:
                vals = [rst] + r['masks'] + [r['raz']]
                nb = r['width'] >> 3
                if a & (nb - 1):
                    raise Bad('%s at 0x%x: misaligned' % (r['name'], a))
                for b in range(a, a + nb):
                    if b in owner:
                        raise Bad('0x%x: %s and %s' % (b, owner[b],
                                                       r['name']))
                    owner[b] = r['name']
                for lane in range(0, r['width'], 32):
                    sh = (a & 3) * 8
                    w = words.setdefault((a & ~3) + lane // 8,
                                         [0, 0, 0, 0, 0, r['name']])
                    for i, v in enumerate(vals):
                        w[i] |= ((v >> lane) << sh) & 0xffffffff
    if errors:
        raise Bad('\n'.join(errors))
    missing = set(RAZ) - raz_seen
    if missing:
        raise Bad('RAZ fields not in the sheets: %s' % sorted(missing))
    for what, table in (('stride', STRIDE), ('skip', SKIP),
                        ('shadowed', SHADOWED)):
        for i, e in enumerate(table):
            if i not in used[what]:
                raise Bad('%s entry %s matches no register' %
                          (what.upper(), e[0].pattern))
    if set(REST_RESET) - used['rest']:
        raise Bad('REST_RESET not in the sheets: %s' %
                  sorted(set(REST_RESET) - used['rest']))
    print('/*\n * SPDX-License-Identifier: GPL-2.0-or-later\n *')
    print(' * Generated by scripts/ti-j784s4-stub-regs.py from the split of '
          'TI\'s\n * register workbook J784S4_Registers_Public_20250808, '
          'sheets')
    line = ' *'
    for s in sheets:
        if len(line) + len(s) > 76:
            print(line)
            line = ' *'
        line += ' ' + s
    print(line + ':')
    rows = []
    for a in sorted(words):
        p = rows[-1] if rows else None
        if p and p[0] + 4 * p[1] == a and p[2:] == words[a]:
            p[1] += 1
        else:
            rows.append([a, 1] + words[a])
    print(' * %d registers; %d words read non-zero or take a write, in %d '
          'runs.' % (nregs, len(words), len(rows)))
    print(' * Address, words, reset, R/W mask, W1TC mask, W1TS mask, read-0 '
          'mask,\n * register (each word of a run has the same values).'
          '\n * Do not edit; regenerate.\n */')
    for a, n, rst, rw, tc, ts, raz, name in rows:
        print('    { 0x%010xULL, %u, 0x%08x, 0x%08x, 0x%08x, 0x%08x, '
              '0x%08x, "%s" },' % (a, n, rst, rw, tc, ts, raz, name))


if __name__ == '__main__':
    try:
        main()
    except Bad as e:
        sys.exit('ti-j784s4-stub-regs.py: error: %s' % e)
