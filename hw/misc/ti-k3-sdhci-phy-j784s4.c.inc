/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * J784S4 MMCSD SS/PHY window tables (sheets 160/159 mmc_sscfg), generated
 * from TI's register workbook J784S4_Registers_Public_20250808; do not
 * edit.
 * {offset, reset, R/W mask, name}
 */
static const TIK3SdhciPhyReg ti_k3_sdhci_phy_mmcsd0[] = {
    { 0x000, 0x68415200, 0x00000000, "MMC_SSCFG_SS_ID_REV_REG" }, /* l.764 */
    { 0x010, 0x201030c8, 0x3f10f3ff, "MMC_SSCFG_CTL_CFG_1_REG" }, /* l.770 */
    { 0x014, 0x64ecc801, 0xe7efffbf, "MMC_SSCFG_CTL_CFG_2_REG" }, /* l.779 */
    { 0x018, 0x98000407, 0x98ffeff7, "MMC_SSCFG_CTL_CFG_3_REG" }, /* l.797 */
    { 0x01c, 0x00000000, 0x00ffffff, "MMC_SSCFG_CTL_CFG_4_REG" }, /* l.816 */
    { 0x020, 0x00000000, 0x000000ff, "MMC_SSCFG_CTL_CFG_5_REG" }, /* l.821 */
    { 0x024, 0x00000100, 0x00001fff, "MMC_SSCFG_CTL_CFG_6_REG" }, /* l.824 */
    { 0x028, 0x00000004, 0x00001fff, "MMC_SSCFG_CTL_CFG_7_REG" }, /* l.827 */
    { 0x02c, 0x00000002, 0x00001fff, "MMC_SSCFG_CTL_CFG_8_REG" }, /* l.830 */
    { 0x030, 0x00000004, 0x00001fff, "MMC_SSCFG_CTL_CFG_9_REG" }, /* l.833 */
    { 0x034, 0x00000002, 0x00001fff, "MMC_SSCFG_CTL_CFG_10_REG" }, /* l.836 */
    { 0x038, 0x00000001, 0x00001fff, "MMC_SSCFG_CTL_CFG_11_REG" }, /* l.839 */
    { 0x03c, 0x00000000, 0x00001fff, "MMC_SSCFG_CTL_CFG_12_REG" }, /* l.842 */
    { 0x040, 0x00000002, 0x00001fff, "MMC_SSCFG_CTL_CFG_13_REG" }, /* l.845 */
    { 0x044, 0x00000001, 0x00001fff, "MMC_SSCFG_CTL_CFG_14_REG" }, /* l.848 */
    { 0x060, 0x80000000, 0x00000000, "MMC_SSCFG_CTL_STAT_1_REG" }, /* l.851 */
    { 0x064, 0x00000010, 0x00000000, "MMC_SSCFG_CTL_STAT_2_REG" }, /* l.855 */
    { 0x068, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_STAT_3_REG" }, /* l.858 */
    { 0x06c, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_STAT_4_REG" }, /* l.861 */
    { 0x070, 0x00000008, 0x00000000, "MMC_SSCFG_CTL_STAT_5_REG" }, /* l.864 */
    { 0x074, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_STAT_6_REG" }, /* l.867 */
    { 0x100, 0x00010000, 0x007300f3, "MMC_SSCFG_PHY_CTRL_1_REG" }, /* l.870 */
    { 0x104, 0x00000000, 0x30ff30ff, "MMC_SSCFG_PHY_CTRL_2_REG" }, /* l.881 */
    { 0x108, 0x10ff30ff, 0x30ff30ff, "MMC_SSCFG_PHY_CTRL_3_REG" }, /* l.892 */
    { 0x10c, 0x00000000, 0xff10f31f, "MMC_SSCFG_PHY_CTRL_4_REG" }, /* l.903 */
    { 0x110, 0x00000000, 0x00030707, "MMC_SSCFG_PHY_CTRL_5_REG" }, /* l.914 */
    { 0x114, 0x00000000, 0xcf0000ff, "MMC_SSCFG_PHY_CTRL_6_REG" }, /* l.922 */
    { 0x130, 0x000000e0, 0x00000000, "MMC_SSCFG_PHY_STAT_1_REG" }, /* l.929 */
    { 0x134, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_STAT_2_REG" }, /* l.936 */
    { 0xffff }
};

static const TIK3SdhciPhyReg ti_k3_sdhci_phy_mmcsd1[] = {
    { 0x000, 0x68403a00, 0x00000000, "MMC_SSCFG_SS_ID_REV_REG" }, /* l.764 */
    { 0x010, 0x201030c8, 0x3f10f3ff, "MMC_SSCFG_CTL_CFG_1_REG" }, /* l.770 */
    { 0x014, 0x25e8c801, 0xe7efffbf, "MMC_SSCFG_CTL_CFG_2_REG" }, /* l.779 */
    { 0x018, 0x18000407, 0x18ffeff7, "MMC_SSCFG_CTL_CFG_3_REG" }, /* l.797 */
    { 0x01c, 0x00000000, 0x00ffffff, "MMC_SSCFG_CTL_CFG_4_REG" }, /* l.815 */
    { 0x020, 0x00000000, 0x000000ff, "MMC_SSCFG_CTL_CFG_5_REG" }, /* l.820 */
    { 0x024, 0x00000100, 0x00001fff, "MMC_SSCFG_CTL_CFG_6_REG" }, /* l.823 */
    { 0x028, 0x00000004, 0x00001fff, "MMC_SSCFG_CTL_CFG_7_REG" }, /* l.826 */
    { 0x02c, 0x00000002, 0x00001fff, "MMC_SSCFG_CTL_CFG_8_REG" }, /* l.829 */
    { 0x030, 0x00000004, 0x00001fff, "MMC_SSCFG_CTL_CFG_9_REG" }, /* l.832 */
    { 0x034, 0x00000002, 0x00001fff, "MMC_SSCFG_CTL_CFG_10_REG" }, /* l.835 */
    { 0x038, 0x00000001, 0x00001fff, "MMC_SSCFG_CTL_CFG_11_REG" }, /* l.838 */
    { 0x03c, 0x00000000, 0x00001fff, "MMC_SSCFG_CTL_CFG_12_REG" }, /* l.841 */
    { 0x040, 0x00000002, 0x00001fff, "MMC_SSCFG_CTL_CFG_13_REG" }, /* l.844 */
    { 0x044, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_CFG_14_REG" }, /* l.847 */
    { 0x060, 0x80000000, 0x00000000, "MMC_SSCFG_CTL_STAT_1_REG" }, /* l.849 */
    { 0x064, 0x00000010, 0x00000000, "MMC_SSCFG_CTL_STAT_2_REG" }, /* l.853 */
    { 0x068, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_STAT_3_REG" }, /* l.856 */
    { 0x06c, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_STAT_4_REG" }, /* l.859 */
    { 0x070, 0x00000008, 0x00000000, "MMC_SSCFG_CTL_STAT_5_REG" }, /* l.862 */
    { 0x074, 0x00000000, 0x00000000, "MMC_SSCFG_CTL_STAT_6_REG" }, /* l.865 */
    { 0x100, 0x80000000, 0x80000000, "MMC_SSCFG_PHY_CTRL_1_REG" }, /* l.868 */
    { 0x104, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_CTRL_2_REG" }, /* l.871 */
    { 0x108, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_CTRL_3_REG" }, /* l.873 */
    { 0x10c, 0x00000000, 0x0010f31f, "MMC_SSCFG_PHY_CTRL_4_REG" }, /* l.875 */
    { 0x110, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_CTRL_5_REG" }, /* l.885 */
    { 0x114, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_CTRL_6_REG" }, /* l.887 */
    { 0x130, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_STAT_1_REG" }, /* l.889 */
    { 0x134, 0x00000000, 0x00000000, "MMC_SSCFG_PHY_STAT_2_REG" }, /* l.891 */
    { 0xffff }
};

static const struct {
    const char *name;
    const TIK3SdhciPhyReg *regs;
} ti_k3_sdhci_phy_tables[] = {
    { "j784s4-mmcsd0", ti_k3_sdhci_phy_mmcsd0 },
    { "j784s4-mmcsd1", ti_k3_sdhci_phy_mmcsd1 },
};
