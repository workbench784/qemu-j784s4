/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * COMPUTE_CLUSTER0_CFG_WRAP_0 (TI register workbook
 * J784S4_Registers_Public_20250808, sheet 57) for the J784S4 SoC: made by
 * generated; do not edit.
 * The sheet's 13 PBISTs have the layout of ti_k3_pbist_regs[] (sheet 216;
 * checked by the generator) but for SCR's reset, TI_J784S4_CC_PBIST_SCR.
 * j784s4_cc_msmc1_ecc[]: the sheet's AW4-7 MSMC1 ECC aggregators (ECC0 at
 * +1400h, ECC1 at +1800h of each C71SS's 0x4D20050000 + 10000h n), REV
 * and STAT of the sheet's ecc_aggr layout, NUM_RAMS checked against the
 * appendix (sheet 9) endpoint count, one status bit per RAM.
 */
#define TI_J784S4_CC_PBIST_SCR 0x76543210fedcba98ULL  /* SCR7..SCR0 */

/*
 * HW-VERIFY(safety): the AW4-7 MSMC1 ECC aggregators' ECC_REV is 66A03A01h, the
 * MSMC_ECC_AGGR0 section's; TI: sheet 57 gives REV 66A03A01h (0x4D20000000) and
 * 66A02A01h (C71SS0, 0x4D20050000) and no section of their own, so theirs is one of
 * the two; check: on an EVM read 0x4D20051400 and 0x4D20051800
 */
static const J784S4PeriphEcc j784s4_cc_msmc1_ecc[] = {
    { { "compute_cluster0_aw4_msmc1_ecc_aggr0", 0x4d20051400ULL, 0x66a03a01, 68, 3,
        { 0xffffffff, 0xffffffff, 0x0000000f },
        { 0xffffffff, 0xffffffff, 0x0000000f } },
      -1, { -1, -1 } }, /* appendix: 68 endpoints; to the CLEC */
    { { "compute_cluster0_aw4_msmc1_ecc_aggr1", 0x4d20051800ULL, 0x66a03a01, 11, 1,
        { 0x000007ff },
        { 0x000007ff } },
      -1, { -1, -1 } }, /* appendix: 11 endpoints; to the CLEC */
    { { "compute_cluster0_aw5_msmc1_ecc_aggr0", 0x4d20061400ULL, 0x66a03a01, 68, 3,
        { 0xffffffff, 0xffffffff, 0x0000000f },
        { 0xffffffff, 0xffffffff, 0x0000000f } },
      -1, { -1, -1 } }, /* appendix: 68 endpoints; to the CLEC */
    { { "compute_cluster0_aw5_msmc1_ecc_aggr1", 0x4d20061800ULL, 0x66a03a01, 11, 1,
        { 0x000007ff },
        { 0x000007ff } },
      -1, { -1, -1 } }, /* appendix: 11 endpoints; to the CLEC */
    { { "compute_cluster0_aw6_msmc1_ecc_aggr0", 0x4d20071400ULL, 0x66a03a01, 68, 3,
        { 0xffffffff, 0xffffffff, 0x0000000f },
        { 0xffffffff, 0xffffffff, 0x0000000f } },
      -1, { -1, -1 } }, /* appendix: 68 endpoints; to the CLEC */
    { { "compute_cluster0_aw6_msmc1_ecc_aggr1", 0x4d20071800ULL, 0x66a03a01, 11, 1,
        { 0x000007ff },
        { 0x000007ff } },
      -1, { -1, -1 } }, /* appendix: 11 endpoints; to the CLEC */
    { { "compute_cluster0_aw7_msmc1_ecc_aggr0", 0x4d20081400ULL, 0x66a03a01, 68, 3,
        { 0xffffffff, 0xffffffff, 0x0000000f },
        { 0xffffffff, 0xffffffff, 0x0000000f } },
      -1, { -1, -1 } }, /* appendix: 68 endpoints; to the CLEC */
    { { "compute_cluster0_aw7_msmc1_ecc_aggr1", 0x4d20081800ULL, 0x66a03a01, 11, 1,
        { 0x000007ff },
        { 0x000007ff } },
      -1, { -1, -1 } }, /* appendix: 11 endpoints; to the CLEC */
};
