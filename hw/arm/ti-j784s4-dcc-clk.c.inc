/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The DCCs' clock inputs: TRM SPRUJ52E Table 5-35 (Clock Mapping), rows
 * MAIN_DCC_0-9 and MCU_DCC_0-2 INPUT0_CLK / INPUT1_CLK, by DCC_CLKSRC0/1
 * value: { kind, PLL, HSDIV output, fixed divider, Hz (fixed sources), TI's
 * source name }. in1[9] is values 9-F (the VBUS clock). Generated; do
 * not edit.
 */
static const J784S4DccClk j784s4_dcc_clk[13] = {
    { /* MAIN_DCC_0 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 2, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_MAIN_PLL, 0, 8, 1, 0, "MAIN_PLL_0.HSDIVOUT8_CLK" },
        { DCC_SRC_MAIN_PLL, 0, 2, 1, 0, "MAIN_PLL_0.HSDIVOUT2_CLK" },
        { DCC_SRC_MAIN_PLL, 0, 3, 1, 0, "MAIN_PLL_0.HSDIVOUT3_CLK" },
        { DCC_SRC_MAIN_PLL, 0, 4, 1, 0, "MAIN_PLL_0.HSDIVOUT4_CLK" },
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_MAIN_SYS, 0, 0, 1, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_DSS_EDP_0.PHY_LN0_TXCLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_1 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_MAIN_PLL, 0, 5, 1, 0, "MAIN_PLL_0.HSDIVOUT5_CLK" },
        { DCC_SRC_MAIN_PLL, 0, 6, 1, 0, "MAIN_PLL_0.HSDIVOUT6_CLK" },
        { DCC_SRC_MAIN_PLL, 0, 7, 1, 0, "MAIN_PLL_0.HSDIVOUT7_CLK" },
        { DCC_SRC_MAIN_PLL, 1, 0, 1, 0, "MAIN_PLL_1.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 1, 1, 1, 0, "MAIN_PLL_1.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 1, 2, 1, 0, "MAIN_PLL_1.HSDIVOUT2_CLK" },
        { DCC_SRC_MAIN_PLL, 1, 3, 1, 0, "MAIN_PLL_1.HSDIVOUT3_CLK" },
        { DCC_SRC_MAIN_PLL, 1, 6, 1, 0, "MAIN_PLL_1.HSDIVOUT6_CLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_2 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_MAIN_PLL, 1, 7, 1, 0, "MAIN_PLL_1.HSDIVOUT7_CLK" },
        { DCC_SRC_MAIN_PLL, 1, 8, 1, 0, "MAIN_PLL_1.HSDIVOUT8_CLK" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_MAIN_PLL, 2, 4, 1, 0, "MAIN_PLL_2.HSDIVOUT4_CLK" },
        { DCC_SRC_MAIN_PLL, 2, 6, 1, 0, "MAIN_PLL_2.HSDIVOUT6_CLK" },
        { DCC_SRC_MAIN_PLL, 2, 1, 2, 0, "MAIN_PLL_2.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 2, 2, 1, 0, "MAIN_PLL_2.HSDIVOUT2_CLK" },
        { DCC_SRC_MAIN_PLL, 3, 0, 1, 0, "MAIN_PLL_3.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_3 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_MAIN_PLL, 4, 0, 1, 0, "MAIN_PLL_4.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 5, 0, 2, 0, "MAIN_PLL_5.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 5, 1, 2, 0, "MAIN_PLL_5.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 9, 0, 4, 0, "MAIN_PLL_9.HSDIVOUT0_CLK" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_MAIN_PLL, 6, 0, 4, 0, "MAIN_PLL_6.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 7, 0, 4, 0, "MAIN_PLL_7.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 8, 0, 4, 0, "MAIN_PLL_8.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_4 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 2, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_MAIN_PLL, 0, 1, 2, 0, "MAIN_PLL_0.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 28, 0, 4, 0, "MAIN_PLL_28.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 12, 0, 4, 0, "MAIN_PLL_12.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 26, 0, 4, 0, "MAIN_PLL_26.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 14, 0, 4, 0, "MAIN_PLL_14.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 14, 1, 4, 0, "MAIN_PLL_14.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 27, 0, 4, 0, "MAIN_PLL_27.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 16, 0, 2, 0, "MAIN_PLL_16.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_5 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 1, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_MAIN_PLL, 19, 0, 2, 0, "MAIN_PLL_19.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 17, 0, 2, 0, "MAIN_PLL_17.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 25, 0, 2, 0, "MAIN_PLL_25.HSDIVOUT0_CLK" },
        { DCC_SRC_MAIN_PLL, 25, 1, 2, 0, "MAIN_PLL_25.HSDIVOUT1_CLK" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_EXT, 0, 0, 1, 0, "GPMC0_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_MCASP_4.MCASP_AHCLKX_POUT" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_6 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP0_ACLKX" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP0_ACLKR" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP1_ACLKX" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP1_ACLKR" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP2_ACLKX" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP2_ACLKR" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP3_ACLKX" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCASP3_ACLKR" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_7 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 2, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "AUDIO_EXT_REFCLK0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "AUDIO_EXT_REFCLK1" },
        { DCC_SRC_MAIN_PLL, 14, 2, 4, 0, "MAIN_PLL_14.HSDIVOUT2_CLK" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_EXT, 0, 0, 1, 0, "VOUT0_EXTPCLKIN" },
        { DCC_SRC_MAIN_PLL, 2, 7, 1, 0, "MAIN_PLL_2.HSDIVOUT7_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "CPTS0_RFT_CLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_8 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 2, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_FIXED, 0, 0, 1, 32000, "CLK_32K" },
        { DCC_SRC_FIXED, 0, 0, 1, 32768, "LFOSC" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_EXT_REFCLK0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_DPHY_RX_0.PPI_RX_BYTE_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_DPHY_RX_1.PPI_RX_BYTE_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_DPHY_RX_2.PPI_RX_BYTE_CLK" },
        { DCC_SRC_MAIN_PLL, 3, 1, 1, 0, "MAIN_PLL_3.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 3, 2, 1, 0, "MAIN_PLL_3.HSDIVOUT2_CLK" },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MAIN_DCC_9 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MAIN_SYS, 0, 0, 2, 0, "MAIN_SYSCLK0" },
        { DCC_SRC_MAIN_PLL, 3, 3, 1, 0, "MAIN_PLL_3.HSDIVOUT3_CLK" },
        { DCC_SRC_MAIN_PLL, 3, 4, 1, 0, "MAIN_PLL_3.HSDIVOUT4_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "RGMII1_RXC" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_MCASP_4.MCASP_AHCLKR_POUT" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "RMII_REF_CLK" },
        { DCC_SRC_MAIN_PLL, 4, 1, 1, 0, "MAIN_PLL_4.HSDIVOUT1_CLK" },
        { DCC_SRC_MAIN_PLL, 4, 2, 1, 0, "MAIN_PLL_4.HSDIVOUT2_CLK" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_MAIN_SYS, 0, 0, 4, 0, "MAIN_SYSCLK0" },
      } },
    { /* MCU_DCC_0 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_FIXED, 0, 0, 1, 32000, "CLK_32K" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MCU_SYS, 0, 0, 3, 0, "MCU_SYSCLK0" },
        { DCC_SRC_MCU_PLL, 1, 0, 2, 0, "MCU_PLL_1.HSDIVOUT0_CLK" },
        { DCC_SRC_MCU_PLL, 1, 1, 1, 0, "MCU_PLL_1.HSDIVOUT1_CLK" },
        { DCC_SRC_MCU_PLL, 1, 2, 1, 0, "MCU_PLL_1.HSDIVOUT2_CLK" },
        { DCC_SRC_MCU_PLL, 1, 3, 1, 0, "MCU_PLL_1.HSDIVOUT3_CLK" },
        { DCC_SRC_MCU_PLL, 1, 4, 1, 0, "MCU_PLL_1.HSDIVOUT4_CLK" },
        { DCC_SRC_FIXED, 0, 0, 1, 32000, "CLK_32K" },
        { DCC_SRC_FIXED, 0, 0, 1, 32768, "LFOSC" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_EXT_REFCLK0" },
        { DCC_SRC_MCU_SYS, 0, 0, 6, 0, "MCU_SYSCLK0" },
      } },
    { /* MCU_DCC_1 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_FIXED, 0, 0, 1, 32768, "LFOSC" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MCU_PLL, 2, 0, 1, 0, "MCU_PLL_2.HSDIVOUT0_CLK" },
        { DCC_SRC_MCU_PLL, 2, 1, 2, 0, "MCU_PLL_2.HSDIVOUT1_CLK" },
        { DCC_SRC_MCU_PLL, 2, 2, 1, 0, "MCU_PLL_2.HSDIVOUT2_CLK" },
        { DCC_SRC_MCU_PLL, 2, 3, 1, 0, "MCU_PLL_2.HSDIVOUT3_CLK" },
        { DCC_SRC_MCU_PLL, 2, 4, 1, 0, "MCU_PLL_2.HSDIVOUT4_CLK" },
        { DCC_SRC_MCU_PLL, 0, 0, 4, 0, "MCU_PLL_0.HSDIVOUT0_CLK" },
        { DCC_SRC_MCU_PLL, 0, 1, 1, 0, "MCU_PLL_0.HSDIVOUT1_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_OSPI0_LBCLKO" },
        { DCC_SRC_MUX, 0, 0, 1, 0, "MCU_ENET_CLKSEL[11:8]" },
        { DCC_SRC_MCU_SYS, 0, 0, 6, 0, "MCU_SYSCLK0" },
      } },
    { /* MCU_DCC_2 */
      {
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_EXT_REFCLK0" },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
      }, {
        { DCC_SRC_MCU_SYS, 0, 0, 3, 0, "MCU_SYSCLK0" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_RMII1_REF_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_RGMII1_RXC" },
        { DCC_SRC_HFOSC1, 0, 0, 1, 0, "HFOSC_1" },
        { DCC_SRC_MAIN_PLL, 1, 5, 1, 0, "MAIN_PLL_1.HSDIVOUT5_CLK" },
        { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_OSPI1_LBCLKO" },
        { DCC_SRC_NONE, 0, 0, 1, 0, NULL },
        { DCC_SRC_FIXED, 0, 0, 1, 12000000, "CLK_12M_RC" },
        { DCC_SRC_HFOSC0, 0, 0, 1, 0, "HFOSC_0" },
        { DCC_SRC_MCU_SYS, 0, 0, 6, 0, "MCU_SYSCLK0" },
      } },
};

/* MCU_DCC_1 DCC_CLKSRC1 value 8: selected by MCU_ENET_CLKSEL[11:8] */
static const J784S4DccSrc j784s4_mcu_dcc1_mux[16] = {
    { DCC_SRC_MAIN_PLL, 3, 1, 1, 0, "MAIN_PLL_3.HSDIVOUT1_CLK" },
    { DCC_SRC_MAIN_PLL, 0, 6, 1, 0, "MAIN_PLL_0.HSDIVOUT6_CLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_CPTS0_RFT_CLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "CPTS0_RFT_CLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MCU_EXT_REFCLK0" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "EXT_REFCLK1" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_0.IP2_LN0_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_0.IP2_LN1_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_0.IP2_LN2_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_0.IP2_LN3_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_1.IP2_LN0_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_1.IP2_LN1_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_0.IP1_LN2_TXMCLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "MAIN_SERDES_1.IP3_LN2_TXMCLK" },
    { DCC_SRC_MCU_PLL, 2, 1, 1, 0, "MCU_PLL_2.HSDIVOUT1_CLK" },
    { DCC_SRC_EXT, 0, 0, 1, 0, "POST_CLK_MUX.OUT0" },
};
