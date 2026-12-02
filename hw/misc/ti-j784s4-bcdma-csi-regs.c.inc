/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Generated from TI's
 * register workbook J784S4_Registers_Public_20250808, sheet
 * 164_NAVSS0_BCDMA_0: the physical window's
 * registers, offset in the region (per channel/ring/entry for
 * the indexed regions), reset, R/W mask.  Do not edit; regenerate.
 */
static const BcReg gcfg_regs[] = {
    { 0x00, 0x662e8901, 0x00000000, false, "GCFG_REVISION" },
    { 0x04, 0x00000040, 0x0000ffff, false, "GCFG_PERF_CTRL" },
    { 0x08, 0x00000000, 0x00000003, true, "GCFG_EMU_CTRL" },
    { 0x10, 0x00000400, 0x8000ffff, false, "GCFG_PSIL_TO" },
    { 0x20, 0x000a800f, 0x00000000, false, "GCFG_CAP0" },
    { 0x24, 0x00000000, 0x00000000, false, "GCFG_CAP1" },
    { 0x28, 0x00802000, 0x00000000, false, "GCFG_CAP2" },
    { 0x2c, 0x00000000, 0x00000000, false, "GCFG_CAP3" },
    { 0x30, 0x00000000, 0x00000000, false, "GCFG_CAP4" },
    { 0x60, 0x00000000, 0xffffffff, true, "GCFG_PM0" },
    { 0x64, 0x00000000, 0xffffffff, true, "GCFG_PM1" },
    { 0x78, 0x00000000, 0x8000ffff, true, "GCFG_DBGADDR" },
    { 0x7c, 0x00000000, 0x00000000, false, "GCFG_DBGDATA" },
};
static const BcReg tcfg_regs[] = {
    { 0x00, 0x000a0400, 0x83000f00, true, "TCHAN_TCFG" },
    { 0x64, 0x00000000, 0x7000000f, true, "TCHAN_TPRI_CTRL" },
    { 0x68, 0x00000000, 0x0000ffff, false, "TCHAN_THREAD" },
    { 0x6c, 0x00000000, 0x00000fff, true, "TCHAN_TVIRT_CTRL" },
    { 0x70, 0x00000200, 0x000003ff, true, "TCHAN_TFIFO_DEPTH" },
    { 0x80, 0x00000000, 0x00000003, false, "TCHAN_TST_SCHED" },
};
static const BcReg rcfg_regs[] = {
    { 0x00, 0x000a0400, 0x83004c00, true, "RCHAN_RCFG" },
    { 0x64, 0x00000000, 0x7000000f, true, "RCHAN_RPRI_CTRL" },
    { 0x68, 0x00000000, 0x0000ffff, false, "RCHAN_THREAD" },
    { 0x6c, 0x00000000, 0x00000fff, true, "RCHAN_RVIRT_CTRL" },
    { 0x80, 0x00000000, 0x00000003, true, "RCHAN_RST_SCHED" },
};
static const BcReg ring_regs[] = {
    { 0x40, 0x00000000, 0xffffffff, false, "RING_BA_LO" },
    { 0x44, 0x00000000, 0x000f000f, false, "RING_BA_HI" },
    { 0x48, 0x21000000, 0x0000ffff, false, "RING_SIZE" },
};
static const BcReg cred_regs[] = {
    { 0x00, 0x00000000, 0x07ff0000, true, "CRED_CRED" },
    { 0x04, 0x00000000, 0x03000fff, true, "CRED_CRED_VIRT" },
};
