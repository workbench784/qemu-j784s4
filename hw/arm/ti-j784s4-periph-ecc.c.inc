/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The ECC aggregators in peripheral sheets of TI's register workbook
 * J784S4_Registers_Public_20250808 (an ECC region of a module's sheet), made
 * generated; do not edit.
 * Row: { { QOM name, address, REV, NUM_RAMS, status words, SEC valid, DED
 * valid }, ESM, { corrected, uncorrected event (-1: no line) } }. Endpoints:
 * ti_k3_ecc_ep_tables[] by the same name (appendix sheet 9). ESM events:
 * appendix J784S4_Appendix_Public_20250628 002-interrupts-outputs.csv ("l."
 * its line); which line belongs to which aggregator: TI SDL sdl_ecc_soc.h
 * SDL_ECC_aggrTable. Not wired (destination COMPUTE_CLUSTER0_CLEC, no model
 * input): the A72SS and CFG_WRAP_0 aggregators.
 */
static const J784S4PeriphEcc j784s4_periph_ecc[] = {
    { { "pcie0_ecc_aggr0", 0x2a00000ULL, 0x66a02a01, 5, 1,
        { 0x0000001f },
        { 0x0000001f } },
      TI_J784S4_ESM_MAIN, { 369, 370 } }, /* sheet 217 l.479; 002 l.6888, l.6889 */
    { { "pcie0_ecc_aggr1", 0x2a01000ULL, 0x66a02a01, 4, 1,
        { 0x0000000f },
        { 0x0000000f } },
      TI_J784S4_ESM_MAIN, { -1, 371 } }, /* sheet 217 l.563; 002 l.6890 */
    { { "pcie1_ecc_aggr0", 0x2915000ULL, 0x66a02a01, 5, 1,
        { 0x0000001f },
        { 0x0000001f } },
      TI_J784S4_ESM_MAIN, { 373, 374 } }, /* sheet 217 l.479; 002 l.7005, l.7006 */
    { { "pcie1_ecc_aggr1", 0x2a02000ULL, 0x66a02a01, 4, 1,
        { 0x0000000f },
        { 0x0000000f } },
      TI_J784S4_ESM_MAIN, { -1, 375 } }, /* sheet 217 l.563; 002 l.7007 */
    { { "pcie2_ecc_aggr0", 0x2a04000ULL, 0x66a02a01, 5, 1,
        { 0x0000001f },
        { 0x0000001f } },
      TI_J784S4_ESM_MAIN, { 144, 145 } }, /* sheet 217 l.479; 002 l.7122, l.7123 */
    { { "pcie2_ecc_aggr1", 0x2a05000ULL, 0x66a02a01, 4, 1,
        { 0x0000000f },
        { 0x0000000f } },
      TI_J784S4_ESM_MAIN, { -1, 146 } }, /* sheet 217 l.563; 002 l.7124 */
    { { "pcie3_ecc_aggr0", 0x2a06000ULL, 0x66a02a01, 5, 1,
        { 0x0000001f },
        { 0x0000001f } },
      TI_J784S4_ESM_MAIN, { 149, 150 } }, /* sheet 217 l.479; 002 l.7239, l.7240 */
    { { "pcie3_ecc_aggr1", 0x2a07000ULL, 0x66a02a01, 4, 1,
        { 0x0000000f },
        { 0x0000000f } },
      TI_J784S4_ESM_MAIN, { -1, 151 } }, /* sheet 217 l.563; 002 l.7241 */
    { { "mmcsd0_ecc_aggr0", 0x2a24000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { 176, 177 } }, /* sheet 160 l.62; 002 l.1744, l.1745 */
    { { "mmcsd0_ecc_aggr1", 0x2a25000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { 178, 179 } }, /* sheet 160 l.62; 002 l.1746, l.1747 */
    { { "mmcsd1_ecc_aggr0", 0x2a26000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { 180, 181 } }, /* sheet 159 l.62; 002 l.1757, l.1758 */
    { { "mmcsd1_ecc_aggr1", 0x2a27000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { 182, 183 } }, /* sheet 159 l.62; 002 l.1759, l.1760 */
    { { "ufs0_ecc_aggr", 0x2a28000ULL, 0x66a0ea00, 20, 1,
        { 0x000fffff },
        { 0x000fffff } },
      TI_J784S4_ESM_MAIN, { 96, 97 } }, /* sheet 244 l.2; 002 l.7860, l.7861 */
    { { "usb0_ecc_aggr", 0x2a13000ULL, 0x66a01a01, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { 126, 127 } }, /* sheet 245 l.36; 002 l.8011, l.8012 */
    { { "vpac0_ecc_aggr", 0x2a60000ULL, 0x66a03a01, 14, 1,
        { 0x00003fff },
        { 0x00003fff } },
      TI_J784S4_ESM_MAIN, { 220, 221 } }, /* sheet 248 l.2; 002 l.8108, l.8109 */
    { { "vpac0_viss_ecc_aggr", 0x2a61000ULL, 0x66a03a01, 93, 3,
        { 0xffffffff, 0xffffffff, 0x1fffffff },
        { 0xffffffff, 0xffffffff, 0x1fffffff } },
      TI_J784S4_ESM_MAIN, { 222, 223 } }, /* sheet 248 l.140; 002 l.8110, l.8111 */
    { { "vpac0_ldc_ecc_aggr", 0x2a63000ULL, 0x66a02a01, 12, 1,
        { 0x00000fff },
        { 0x00000fff } },
      TI_J784S4_ESM_MAIN, { 226, 227 } }, /* sheet 248 l.764; 002 l.8112, l.8113 */
    { { "vpac1_ecc_aggr", 0x2a64000ULL, 0x66a03a01, 14, 1,
        { 0x00003fff },
        { 0x00003fff } },
      TI_J784S4_ESM_MAIN, { 272, 273 } }, /* sheet 248 l.2; 002 l.8170, l.8171 */
    { { "vpac1_viss_ecc_aggr", 0x2a65000ULL, 0x66a03a01, 93, 3,
        { 0xffffffff, 0xffffffff, 0x1fffffff },
        { 0xffffffff, 0xffffffff, 0x1fffffff } },
      TI_J784S4_ESM_MAIN, { 274, 275 } }, /* sheet 248 l.140; 002 l.8172, l.8173 */
    { { "vpac1_ldc_ecc_aggr", 0x2a67000ULL, 0x66a02a01, 12, 1,
        { 0x00000fff },
        { 0x00000fff } },
      TI_J784S4_ESM_MAIN, { 276, 277 } }, /* sheet 248 l.764; 002 l.8174, l.8175 */
    { { "dss_dsi0_ecc_aggr", 0x4700000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { -1, 246 } }, /* sheet 101 l.2; 002 l.3973 */
    { { "dss_dsi1_ecc_aggr", 0x4701000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MAIN, { -1, 249 } }, /* sheet 101 l.2; 002 l.3985 */
    { { "dss_edp0_core_ecc_aggr", 0x2ac0000ULL, 0x66a0ea00, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { -1, 234 } }, /* sheet 102 l.2; 002 l.4026 */
    { { "dss_edp0_phy_ecc_aggr", 0x2ac1000ULL, 0x66a0ea00, 5, 1,
        { 0x0000001f },
        { 0x0000001f } },
      TI_J784S4_ESM_MAIN, { -1, 235 } }, /* sheet 102 l.74; 002 l.4027 */
    { { "dss_edp0_dsc_ecc_aggr", 0x2ac2000ULL, 0x66a0ea00, 8, 1,
        { 0x000000ff },
        { 0x000000ff } },
      TI_J784S4_ESM_MAIN, { -1, 236 } }, /* sheet 102 l.158; 002 l.4028 */
    { { "csi_tx_if0_ecc_aggr", 0x2a38000ULL, 0x66a02a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 216, 217 } }, /* sheet 75 l.2; 002 l.1044, l.1065 */
    { { "csi_tx_if0_byte_ecc_aggr", 0x2a38400ULL, 0x66a02a01, 2, 1,
        { 0x00000003 },
        { 0x00000003 } },
      TI_J784S4_ESM_MAIN, { 214, 215 } }, /* sheet 75 l.74; 002 l.1042, l.1043 */
    { { "csi_tx_if1_ecc_aggr", 0x2a39000ULL, 0x66a02a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 282, 283 } }, /* sheet 75 l.2; 002 l.1068, l.1089 */
    { { "csi_tx_if1_byte_ecc_aggr", 0x2a39400ULL, 0x66a02a01, 2, 1,
        { 0x00000003 },
        { 0x00000003 } },
      TI_J784S4_ESM_MAIN, { 280, 281 } }, /* sheet 75 l.74; 002 l.1066, l.1067 */
    { { "mcu_i3c0_p_ecc_aggr", 0x40720000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MCU, { -1, 20 } }, /* sheet 132 l.2; 002 l.2010 */
    { { "mcu_i3c0_s_ecc_aggr", 0x40721000ULL, 0x66a0ea00, 9, 1,
        { 0x000001ff },
        { 0x000001ff } },
      TI_J784S4_ESM_MCU, { -1, 21 } }, /* sheet 132 l.62; 002 l.2011 */
    { { "mcu_i3c1_p_ecc_aggr", 0x40722000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MCU, { -1, 22 } }, /* sheet 132 l.2; 002 l.2024 */
    { { "mcu_i3c1_s_ecc_aggr", 0x40723000ULL, 0x66a0ea00, 9, 1,
        { 0x000001ff },
        { 0x000001ff } },
      TI_J784S4_ESM_MCU, { -1, 23 } }, /* sheet 132 l.62; 002 l.2025 */
    { { "mcu_fss0_hbmc_ecc_aggr", 0x47060000ULL, 0x66a0ea00, 15, 1,
        { 0x00007fff },
        { 0x00007fff } },
      TI_J784S4_ESM_MCU, { 28, 29 } }, /* sheet 120 l.69; 002 l.1909, l.1910 */
    { { "mcu_fss0_ospi0_ecc_aggr", 0x47068000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MCU, { 24, 25 } }, /* sheet 121 l.299; 002 l.1936, l.1937 */
    { { "mcu_fss0_ospi1_ecc_aggr", 0x47064000ULL, 0x66a0ea00, 1, 1,
        { 0x00000001 },
        { 0x00000001 } },
      TI_J784S4_ESM_MCU, { 26, 27 } }, /* sheet 122 l.299; 002 l.1938, l.1939 */
    { { "msram_512k0_ecc_aggr", 0x2a2f000ULL, 0x66a03a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 170, 171 } }, /* sheet 162 l.2; 002 l.5233, l.5234 */
    { { "msram_512k1_ecc_aggr", 0x2afc000ULL, 0x66a03a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 228, 229 } }, /* sheet 162 l.2; 002 l.5235, l.5236 */
    { { "msram_512k2_ecc_aggr", 0x2aff000ULL, 0x66a03a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 286, 287 } }, /* sheet 162 l.2; 002 l.5237, l.5238 */
    { { "psramecc0_ecc_aggr", 0xc00000ULL, 0x66a03a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 172, 173 } }, /* sheet 225 l.7; 002 l.7351, l.7352 */
    { { "psram2kecc0_ecc_aggr", 0xc01000ULL, 0x66a03a01, 3, 1,
        { 0x00000007 },
        { 0x00000007 } },
      TI_J784S4_ESM_MAIN, { 174, 175 } }, /* sheet 224 l.7; 002 l.7353, l.7354 */
    { { "compute_cluster0_a72ss0_common_ecc_aggr", 0x4d20010000ULL, 0x66a03a01, 47, 2,
        { 0xffffffff, 0x00007fff },
        { 0xffffffff, 0x00007fff } },
      -1, { -1, -1 } }, /* sheet 43 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss0_core0_ecc_aggr", 0x4d20010400ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 44 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss0_core1_ecc_aggr", 0x4d20010800ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 45 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss0_core2_ecc_aggr", 0x4d20010c00ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 46 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss0_core3_ecc_aggr", 0x4d20011000ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 47 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss1_common_ecc_aggr", 0x4d20020000ULL, 0x66a03a01, 47, 2,
        { 0xffffffff, 0x00007fff },
        { 0xffffffff, 0x00007fff } },
      -1, { -1, -1 } }, /* sheet 48 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss1_core0_ecc_aggr", 0x4d20020400ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 49 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss1_core1_ecc_aggr", 0x4d20020800ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 50 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss1_core2_ecc_aggr", 0x4d20020c00ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 51 l.2; to the CLEC only */
    { { "compute_cluster0_a72ss1_core3_ecc_aggr", 0x4d20021000ULL, 0x66a03a01, 25, 1,
        { 0x01ffffff },
        { 0x01ffffff } },
      -1, { -1, -1 } }, /* sheet 52 l.2; to the CLEC only */
    { { "compute_cluster0_cfg_wrap_0_ecc_aggr", 0x4d200c0000ULL, 0x66a03a01, 6, 1,
        { 0x0000003f },
        { 0x0000003f } },
      -1, { -1, -1 } }, /* sheet 57 l.6496; to the CLEC only */
};
/* Workbook conflicts:
 *   compute_cluster0_cfg_wrap_0_ecc_aggr: sheet 57 status fields ffffffff ffffffff ffffffff ffffffff 7 / ffffffff ffffffff ffffffff ffffffff 7, NUM_RAMS 6: one bit per RAM used
 */
