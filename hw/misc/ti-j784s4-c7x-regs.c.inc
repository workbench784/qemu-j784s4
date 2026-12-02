/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * C71SS MMRs (MSMC1_CFGS0 at +0x0, DRU at +0x200000 of the instance
 * base 0x68800000 + 16 MB k) as a stub, generated from TI's register
 * workbook
 * J784S4_Registers_Public_20250808 sheets 30-40 (C71SS0-3 columns;
 * "l." is the sheet file line): { offset, count, stride, reset, rw,
 * wo, w1ts, w1tc, name } per register, masks from the fields' access.
 * Sheet 29 (C71SS3) checked: registers at the same offsets, resets and R/W
 * bits: yes. Names differ in case and index order; its DRU_UTLB
 * rows have no array formula (the count is
 * sheet 40's). Sheets 30, 32, 34, 40 give the C71SS0 address only; the
 * other instances are taken at + 16 MB k as in the other sheets.
 * Workbook conflict: register Reset vs its fields' resets at
 *   0x6000, 0x6008, 0x6010, 0x6018, 0x6020, 0x6028, 0x6030, 0x6038
 *   0x6040, 0x6048, 0x6050, 0x6058, 0x6060, 0x6100, 0x6200
 * (field SBNDM_NRT[7:0] 3Fh, register 40h): the register Reset is used.
 * 113 workbook registers, 143 rows (two shared offsets merged, DRU_CHCORE k
 * unrolled). Generated; do not edit.
 */
    { 0x000000, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_pid" }, /* 031-30 l.2 */
    { 0x001000, 1, 0x0, 0x0ULL,
      0x50fULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_cache_ctrl" }, /* 031-30 l.5 */
    { 0x001008, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_cache_stat" }, /* 031-30 l.13 */
    { 0x002048, 1, 0x0, 0x0ULL,
      0x1ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_cohctrl" }, /* 031-30 l.15 */
    { 0x003080, 1, 0x0, 0x80000000ULL,
      0x800000ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_smedcc" }, /* 031-30 l.18 */
    { 0x004000, 1, 0x0, 0x0ULL,
      0x0ULL, 0x11ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_wbinv_ctrl" }, /* 031-30 l.23 */
    { 0x005000, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_smestat" }, /* 031-30 l.30 */
    { 0x005008, 1, 0x0, 0x0ULL,
      0x0ULL, 0x1ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_smirstat/smirws" }, /* 031-30 l.33 */
    { 0x005010, 1, 0x0, 0x0ULL,
      0x0ULL, 0x1ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_smirc" }, /* 031-30 l.39 */
    { 0x005018, 1, 0x0, 0x0ULL,
      0x0ULL, 0x1ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_smiestat/smiews" }, /* 031-30 l.42 */
    { 0x005020, 1, 0x0, 0x0ULL,
      0x0ULL, 0x1ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_smiec" }, /* 031-30 l.48 */
    { 0x006000, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh0" }, /* 031-30 l.51 */
    { 0x006008, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh1" }, /* 031-30 l.60 */
    { 0x006010, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh2" }, /* 031-30 l.69 */
    { 0x006018, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh3" }, /* 031-30 l.78 */
    { 0x006020, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh4" }, /* 031-30 l.87 */
    { 0x006028, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh5" }, /* 031-30 l.96 */
    { 0x006030, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh6" }, /* 031-30 l.105 */
    { 0x006038, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh7" }, /* 031-30 l.114 */
    { 0x006040, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh8" }, /* 031-30 l.123 */
    { 0x006048, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh9" }, /* 031-30 l.132 */
    { 0x006050, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh10" }, /* 031-30 l.141 */
    { 0x006058, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh11" }, /* 031-30 l.150 */
    { 0x006060, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndcoh12" }, /* 031-30 l.159 */
    { 0x006100, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbnddru" }, /* 031-30 l.168 */
    { 0x006200, 1, 0x0, 0x3f003f003f0040ULL,
      0xff00ff00ff00ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_sbndresp" }, /* 031-30 l.177 */
    { 0x007000, 1, 0x0, 0x0ULL,
      0x10f3fff001fULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_dbgtagctl" }, /* 031-30 l.186 */
    { 0x007080, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_dbgtagview" }, /* 031-30 l.195 */
    { 0x008000, 1, 0x0, 0x303ULL,
      0xf0f3333ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_rt_way_select" }, /* 031-30 l.207 */
    { 0x008008, 1, 0x0, 0x303ULL,
      0xf0f3333ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_nrt_way_select" }, /* 031-30 l.220 */
    { 0x00a000, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_null_slv_stat0" }, /* 031-30 l.233 */
    { 0x00a008, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_null_slv_stat1" }, /* 031-30 l.235 */
    { 0x00a018, 1, 0x0, 0x0ULL,
      0xffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "MSMC1_CFGS0_null_slv_cnt" }, /* 031-30 l.250 */
    { 0x200000, 1, 0x0, 0x662c0902ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_dru_pid" }, /* 032-31 l.2 */
    { 0x200008, 1, 0x0, 0x188d9000d0f20ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_dru_capabilities" }, /* 032-31 l.11 */
    { 0x200040, 1, 0x0, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_dru_pri_mask0" }, /* 032-31 l.40 */
    { 0x204000, 1, 0x0, 0x0ULL,
      0x0ULL, 0x1ULL, 0x0ULL, 0x0ULL,
      "DRU_SET_dru_shared_evt_set" }, /* 040-39 l.2 */
    { 0x204040, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_SET_dru_comp_evt_set0" }, /* 040-39 l.5 */
    { 0x204080, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_SET_dru_err_evt_set0" }, /* 040-39 l.39 */
    { 0x2040c0, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_SET_dru_local_evt_set0" }, /* 040-39 l.73 */
    { 0x208000, 7, 0x8, 0x0ULL,
      0xffff07f7ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_QUEUE_cfg_j" }, /* 039-38 l.2 */
    { 0x208040, 7, 0x8, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_QUEUE_status_j" }, /* 039-38 l.11 */
    { 0x20a000, 1, 0x0, 0x60f00000ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_MMU_PID" }, /* 038-37 l.2 */
    { 0x20a100, 1, 0x0, 0x0ULL,
      0x81ff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TDRR" }, /* 038-37 l.12 */
    { 0x20a140, 1, 0x0, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TDFAR" }, /* 038-37 l.23 */
    { 0x20a200, 1, 0x0, 0x0ULL,
      0x0ULL, 0xff07ffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TLB_INV" }, /* 038-37 l.25 */
    { 0x20a280, 1, 0x0, 0x0ULL,
      0x1ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TLB_INVC" }, /* 038-37 l.34 */
    { 0x20a2c0, 1, 0x0, 0x0ULL,
      0x0ULL, 0x3307fULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TLB_DBG" }, /* 038-37 l.37 */
    { 0x20a300, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TLB_DBG_DATA0" }, /* 038-37 l.44 */
    { 0x20a340, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TLB_DBG_DATA1" }, /* 038-37 l.56 */
    { 0x20a400, 1, 0x0, 0x0ULL,
      0x80000000000000ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_SCR" }, /* 038-37 l.65 */
    { 0x20a440, 1, 0x0, 0x0ULL,
      0x1ffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TCR0" }, /* 038-37 l.76 */
    { 0x20a480, 1, 0x0, 0x0ULL,
      0x1ffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TCR1" }, /* 038-37 l.85 */
    { 0x20a4c0, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TBR0" }, /* 038-37 l.94 */
    { 0x20a500, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TBR1" }, /* 038-37 l.99 */
    { 0x20a540, 1, 0x0, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_MAR" }, /* 038-37 l.104 */
    { 0x20a580, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TDAR" }, /* 038-37 l.113 */
    { 0x20a800, 1, 0x0, 0x0ULL,
      0x80000000000000ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_SCR_GS" }, /* 038-37 l.118 */
    { 0x20a840, 1, 0x0, 0x0ULL,
      0x1ffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TCR0_GS" }, /* 038-37 l.129 */
    { 0x20a880, 1, 0x0, 0x0ULL,
      0x1ffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TCR1_GS" }, /* 038-37 l.138 */
    { 0x20a8c0, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TBR0_GS" }, /* 038-37 l.147 */
    { 0x20a900, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TBR1_GS" }, /* 038-37 l.152 */
    { 0x20a940, 1, 0x0, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_MAR_GS" }, /* 038-37 l.157 */
    { 0x20a980, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TDAR_GS" }, /* 038-37 l.166 */
    { 0x20ac00, 1, 0x0, 0x0ULL,
      0x80000000000000ffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_SCR_S" }, /* 038-37 l.171 */
    { 0x20ac40, 1, 0x0, 0x0ULL,
      0x1ffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TCR0_S" }, /* 038-37 l.182 */
    { 0x20ac80, 1, 0x0, 0x0ULL,
      0x1ffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TCR1_S" }, /* 038-37 l.191 */
    { 0x20acc0, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TBR0_S" }, /* 038-37 l.200 */
    { 0x20ad00, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TBR1_S" }, /* 038-37 l.205 */
    { 0x20ad40, 1, 0x0, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_MAR_S" }, /* 038-37 l.210 */
    { 0x20ad80, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_TDAR_S" }, /* 038-37 l.219 */
    { 0x20b800, 1, 0x0, 0x0ULL,
      0x3fULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_VCR" }, /* 038-37 l.224 */
    { 0x20b840, 1, 0x0, 0x0ULL,
      0x7fffeULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_VTCR" }, /* 038-37 l.232 */
    { 0x20b880, 1, 0x0, 0x0ULL,
      0xff00ffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_VTBR" }, /* 038-37 l.242 */
    { 0x20b8c0, 1, 0x0, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_MMU_VTDAR" }, /* 038-37 l.247 */
    { 0x20c000, 8, 0x40, 0x0ULL,
      0xfffff71fffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_UTLB_RD_UTLB_MATCH_MATCH_j" }, /* 041-40 l.2 */
    { 0x20d000, 8, 0x40, 0x0ULL,
      0xffffffff0fffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_UTLB_RD_UTLB_ATTR_ATTR_j" }, /* 041-40 l.13 */
    { 0x20e000, 8, 0x40, 0x0ULL,
      0xfffff71fffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_UTLB_WR_UTLB_MATCH_MATCH_j" }, /* 041-40 l.21 */
    { 0x20f000, 8, 0x40, 0x0ULL,
      0xffffffff0fffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_UTLB_WR_UTLB_ATTR_ATTR_j" }, /* 041-40 l.32 */
    { 0x240000, 32, 0x100, 0x0ULL,
      0x82080000ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHNRT_CHNRT_cfg_j" }, /* 036-35 l.2 */
    { 0x240020, 32, 0x100, 0x0ULL,
      0xffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHNRT_CHNRT_choes0_j" }, /* 036-35 l.11 */
    { 0x240060, 32, 0x100, 0x0ULL,
      0x7ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHNRT_CHNRT_chst_sched_j" }, /* 036-35 l.14 */
    { 0x260000, 32, 0x100, 0x0ULL,
      0xf0000000ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHRT_CHRT_chrt_ctl_j" }, /* 037-36 l.2 */
    { 0x260008, 32, 0x100, 0x0ULL,
      0x7ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHRT_CHRT_chrt_swtrig_j" }, /* 037-36 l.9 */
    { 0x260010, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHRT_CHRT_chrt_status_det_j" }, /* 037-36 l.14 */
    { 0x260018, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CHRT_CHRT_chrt_status_cnt_j" }, /* 037-36 l.24 */
    { 0x280000, 32, 0x100, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word0_1_j" }, /* 033-32 l.2 */
    { 0x280008, 32, 0x100, 0x0ULL,
      0xffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word2_3_j" }, /* 033-32 l.6 */
    { 0x280010, 32, 0x100, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word4_5_j" }, /* 033-32 l.9 */
    { 0x280018, 32, 0x100, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word6_7_j" }, /* 033-32 l.13 */
    { 0x280020, 32, 0x100, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word8_9_j" }, /* 033-32 l.16 */
    { 0x280028, 32, 0x100, 0x0ULL,
      0xffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word10_11_j" }, /* 033-32 l.19 */
    { 0x280030, 32, 0x100, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word12_13_j" }, /* 033-32 l.22 */
    { 0x280038, 32, 0x100, 0x0ULL,
      0xffffffffffffffffULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_atomic_submit_curr_tr_word14_15_j" }, /* 033-32 l.25 */
    { 0x280040, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word0_1_0_j" }, /* 033-32 l.30 */
    { 0x280048, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word2_3_0_j" }, /* 033-32 l.34 */
    { 0x280050, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word4_5_0_j" }, /* 033-32 l.37 */
    { 0x280058, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word6_7_0_j" }, /* 033-32 l.41 */
    { 0x280060, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word8_9_0_j" }, /* 033-32 l.44 */
    { 0x280068, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word10_11_0_j" }, /* 033-32 l.47 */
    { 0x280070, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word12_13_0_j" }, /* 033-32 l.50 */
    { 0x280078, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word14_15_0_j" }, /* 033-32 l.53 */
    { 0x280080, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word0_1_1_j" }, /* 033-32 l.30 */
    { 0x280088, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word2_3_1_j" }, /* 033-32 l.34 */
    { 0x280090, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word4_5_1_j" }, /* 033-32 l.37 */
    { 0x280098, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word6_7_1_j" }, /* 033-32 l.41 */
    { 0x2800a0, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word8_9_1_j" }, /* 033-32 l.44 */
    { 0x2800a8, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word10_11_1_j" }, /* 033-32 l.47 */
    { 0x2800b0, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word12_13_1_j" }, /* 033-32 l.50 */
    { 0x2800b8, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word14_15_1_j" }, /* 033-32 l.53 */
    { 0x2800c0, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word0_1_2_j" }, /* 033-32 l.30 */
    { 0x2800c8, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word2_3_2_j" }, /* 033-32 l.34 */
    { 0x2800d0, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word4_5_2_j" }, /* 033-32 l.37 */
    { 0x2800d8, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word6_7_2_j" }, /* 033-32 l.41 */
    { 0x2800e0, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word8_9_2_j" }, /* 033-32 l.44 */
    { 0x2800e8, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word10_11_2_j" }, /* 033-32 l.47 */
    { 0x2800f0, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word12_13_2_j" }, /* 033-32 l.50 */
    { 0x2800f8, 32, 0x100, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_ATOMIC_CHATOMIC_DEBUG_DEBUG_next_tr_word14_15_2_j" }, /* 033-32 l.53 */
    { 0x2a0000, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word0_1_0_j" }, /* 035-34 l.2 */
    { 0x2a0008, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word2_3_0_j" }, /* 035-34 l.6 */
    { 0x2a0010, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word4_5_0_j" }, /* 035-34 l.9 */
    { 0x2a0018, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word6_7_0_j" }, /* 035-34 l.13 */
    { 0x2a0020, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word8_9_0_j" }, /* 035-34 l.16 */
    { 0x2a0028, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word10_11_0_j" }, /* 035-34 l.19 */
    { 0x2a0030, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word12_13_0_j" }, /* 035-34 l.22 */
    { 0x2a0038, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word14_15_0_j" }, /* 035-34 l.25 */
    { 0x2a0040, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word0_1_1_j" }, /* 035-34 l.2 */
    { 0x2a0048, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word2_3_1_j" }, /* 035-34 l.6 */
    { 0x2a0050, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word4_5_1_j" }, /* 035-34 l.9 */
    { 0x2a0058, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word6_7_1_j" }, /* 035-34 l.13 */
    { 0x2a0060, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word8_9_1_j" }, /* 035-34 l.16 */
    { 0x2a0068, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word10_11_1_j" }, /* 035-34 l.19 */
    { 0x2a0070, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word12_13_1_j" }, /* 035-34 l.22 */
    { 0x2a0078, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word14_15_1_j" }, /* 035-34 l.25 */
    { 0x2a0080, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word0_1_2_j" }, /* 035-34 l.2 */
    { 0x2a0088, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word2_3_2_j" }, /* 035-34 l.6 */
    { 0x2a0090, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word4_5_2_j" }, /* 035-34 l.9 */
    { 0x2a0098, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word6_7_2_j" }, /* 035-34 l.13 */
    { 0x2a00a0, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word8_9_2_j" }, /* 035-34 l.16 */
    { 0x2a00a8, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word10_11_2_j" }, /* 035-34 l.19 */
    { 0x2a00b0, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word12_13_2_j" }, /* 035-34 l.22 */
    { 0x2a00b8, 32, 0x100, 0x0ULL,
      0x0ULL, 0xffffffffffffffffULL, 0x0ULL, 0x0ULL,
      "DRU_CHCORE_CHCORE_CORE_submit_word14_15_2_j" }, /* 035-34 l.25 */
    { 0x2e0000, 1, 0x0, 0x0ULL,
      0x0ULL, 0x0ULL, 0x0ULL, 0x0ULL,
      "DRU_CAUSE_CAUSE_cause" }, /* 034-33 l.2 */
