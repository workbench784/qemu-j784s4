system_ss.add(when: 'CONFIG_APPLESMC', if_true: files('applesmc.c'))

system_ss.add(when: 'CONFIG_EDU', if_true: files('edu.c'))
system_ss.add(when: 'CONFIG_FW_CFG_DMA', if_true: files('vmcoreinfo.c'))
system_ss.add(when: 'CONFIG_ISA_DEBUG', if_true: files('debugexit.c'))
system_ss.add(when: 'CONFIG_ISA_TESTDEV', if_true: files('pc-testdev.c'))
system_ss.add(when: 'CONFIG_PCI_TESTDEV', if_true: files('pci-testdev.c'))
system_ss.add(when: 'CONFIG_IOMMU_TESTDEV', if_true: files('iommu-testdev.c'))
system_ss.add(when: 'CONFIG_UNIMP', if_true: files('unimp.c'))
system_ss.add(when: 'CONFIG_EMPTY_SLOT', if_true: files('empty_slot.c'))
system_ss.add(when: 'CONFIG_LED', if_true: files('led.c'))
system_ss.add(when: 'CONFIG_PVPANIC_COMMON', if_true: files('pvpanic.c'))

# ARM devices
system_ss.add(when: 'CONFIG_PL310', if_true: files('arm_l2x0.c'))
system_ss.add(when: 'CONFIG_INTEGRATOR_DEBUG', if_true: files('arm_integrator_debug.c'))
system_ss.add(when: 'CONFIG_A9SCU', if_true: files('a9scu.c'))
system_ss.add(when: 'CONFIG_ARM11SCU', if_true: files('arm11scu.c'))

system_ss.add(when: 'CONFIG_ARM_V7M', if_true: files('armv7m_ras.c'))

# Mac devices
system_ss.add(when: 'CONFIG_MOS6522', if_true: files('mos6522.c'))
stub_ss.add(files('mos6522-stub.c'))
system_ss.add(when: 'CONFIG_DJMEMC', if_true: files('djmemc.c'))
system_ss.add(when: 'CONFIG_IOSB', if_true: files('iosb.c'))

# virt devices
system_ss.add(when: 'CONFIG_VIRT_CTRL', if_true: files('virt_ctrl.c'))

# RISC-V devices
system_ss.add(when: 'CONFIG_K230', if_true: files('k230_ddr.c'))
system_ss.add(when: 'CONFIG_MCHP_PFSOC_DMC', if_true: files('mchp_pfsoc_dmc.c'))
system_ss.add(when: 'CONFIG_MCHP_PFSOC_IOSCB', if_true: files('mchp_pfsoc_ioscb.c'))
system_ss.add(when: 'CONFIG_MCHP_PFSOC_SYSREG', if_true: files('mchp_pfsoc_sysreg.c'))
system_ss.add(when: 'CONFIG_SIFIVE_TEST', if_true: files('sifive_test.c'))
system_ss.add(when: 'CONFIG_SIFIVE_E_PRCI', if_true: files('sifive_e_prci.c'))
system_ss.add(when: 'CONFIG_SIFIVE_E_AON', if_true: files('sifive_e_aon.c'))
system_ss.add(when: 'CONFIG_SIFIVE_U_OTP', if_true: files('sifive_u_otp.c'))
system_ss.add(when: 'CONFIG_SIFIVE_U_PRCI', if_true: files('sifive_u_prci.c'))
system_ss.add(when: 'CONFIG_K230_DECOMP_GZIP', if_true: files('k230_decomp_gzip.c'))
system_ss.add(when: 'CONFIG_SOPHGO_CV1800B_CLK', if_true: files('cv1800b_clk.c'))
system_ss.add(when: 'CONFIG_TENSTORRENT', if_true: files('tt_atlantis_prcm.c'))

subdir('macio')

# ivshmem devices
system_ss.add(when: 'CONFIG_IVSHMEM_DEVICE', if_true: files('ivshmem-pci.c'))
system_ss.add(when: 'CONFIG_IVSHMEM_FLAT_DEVICE', if_true: files('ivshmem-flat.c'))

system_ss.add(when: 'CONFIG_ALLWINNER_SRAMC', if_true: files('allwinner-sramc.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_A10_CCM', if_true: files('allwinner-a10-ccm.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_A10_DRAMC', if_true: files('allwinner-a10-dramc.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-h3-ccu.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-cpucfg.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-h3-dramc.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-h3-sysctrl.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_H3', if_true: files('allwinner-sid.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_R40', if_true: files('allwinner-r40-ccu.c'))
system_ss.add(when: 'CONFIG_ALLWINNER_R40', if_true: files('allwinner-r40-dramc.c'))
system_ss.add(when: 'CONFIG_AXP2XX_PMU', if_true: files('axp2xx.c'))
system_ss.add(when: 'CONFIG_REALVIEW', if_true: files('arm_sysctl.c'))
system_ss.add(when: 'CONFIG_ECCMEMCTL', if_true: files('eccmemctl.c'))
system_ss.add(when: 'CONFIG_EXYNOS4', if_true: files('exynos4210_pmu.c', 'exynos4210_clk.c', 'exynos4210_rng.c'))
system_ss.add(when: 'CONFIG_FSL_IMX25_CCM', if_true: files('imx25_ccm.c'))
system_ss.add(when: 'CONFIG_FSL_IMX31_CCM', if_true: files('imx31_ccm.c'))
system_ss.add(when: 'CONFIG_FSL_IMX6_CCM', if_true: files('imx6_ccm.c'))
system_ss.add(when: 'CONFIG_FSL_IMX6_SRC', if_true: files('imx6_src.c'))
system_ss.add(when: 'CONFIG_FSL_IMX6UL_CCM', if_true: files('imx6ul_ccm.c'))
system_ss.add(when: 'CONFIG_FSL_IMX7_CCM', if_true: files('imx7_ccm.c'))
system_ss.add(when: 'CONFIG_FSL_IMX7_GPR', if_true: files('imx7_gpr.c'))
system_ss.add(when: 'CONFIG_FSL_IMX7_SNVS', if_true: files('imx7_snvs.c'))
system_ss.add(when: 'CONFIG_FSL_IMX7_SRC', if_true: files('imx7_src.c'))
system_ss.add(when: 'CONFIG_FSL_IMX8MP_ANALOG', if_true: files('imx8mp_analog.c'))
system_ss.add(when: 'CONFIG_FSL_IMX8MP_CCM', if_true: files('imx8mp_ccm.c'))
system_ss.add(when: 'CONFIG_IMX_CCM', if_true: files('imx_ccm.c'))
system_ss.add(when: 'CONFIG_IMX_RNG', if_true: files('imx_rngc.c'))
system_ss.add(when: 'CONFIG_MAX78000_AES', if_true: files('max78000_aes.c'))
system_ss.add(when: 'CONFIG_MAX78000_GCR', if_true: files('max78000_gcr.c'))
system_ss.add(when: 'CONFIG_MAX78000_ICC', if_true: files('max78000_icc.c'))
system_ss.add(when: 'CONFIG_MAX78000_TRNG', if_true: files('max78000_trng.c'))
system_ss.add(when: 'CONFIG_NPCM7XX', if_true: files(
  'npcm_clk.c',
  'npcm_gcr.c',
  'npcm7xx_mft.c',
  'npcm7xx_pwm.c',
  'npcm7xx_rng.c',
))
system_ss.add(when: 'CONFIG_OMAP', if_true: files(
  'omap_clk.c',
))
system_ss.add(when: 'CONFIG_RASPI', if_true: files(
  'bcm2835_mbox.c',
  'bcm2835_mphi.c',
  'bcm2835_property.c',
  'bcm2835_rng.c',
  'bcm2835_thermal.c',
  'bcm2835_cprman.c',
  'bcm2835_powermgt.c',
  'bcm2838_rng200.c',
  'bcm2838_thermal.c',
))

system_ss.add(when: 'CONFIG_SLAVIO', if_true: files('slavio_misc.c'))
system_ss.add(when: 'CONFIG_ZYNQ', if_true: files('zynq_slcr.c'))
system_ss.add(when: 'CONFIG_XLNX_ZYNQ_DDRC', if_true: files('xlnx-zynq-ddrc.c'))
system_ss.add(when: 'CONFIG_XLNX_ZYNQMP_ARM', if_true: files('xlnx-zynqmp-crf.c'))
system_ss.add(when: 'CONFIG_XLNX_ZYNQMP_ARM', if_true: files('xlnx-zynqmp-apu-ctrl.c'))
system_ss.add(when: 'CONFIG_XLNX_VERSAL', if_true: files(
  'xlnx-versal-crl.c',
  'xlnx-versal-xramc.c',
  'xlnx-versal-pmc-iou-slcr.c',
  'xlnx-versal-cfu.c',
  'xlnx-cfi-if.c',
  'xlnx-versal-cframe-reg.c',
))
system_ss.add(when: 'CONFIG_XLNX_VERSAL_TRNG', if_true: files(
  'xlnx-versal-trng.c',
))
system_ss.add(when: 'CONFIG_STM32_RCC', if_true: files('stm32_rcc.c'))
system_ss.add(when: 'CONFIG_STM32F2XX_SYSCFG', if_true: files('stm32f2xx_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32F4XX_SYSCFG', if_true: files('stm32f4xx_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32F4XX_EXTI', if_true: files('stm32f4xx_exti.c'))
system_ss.add(when: 'CONFIG_STM32L4X5_EXTI', if_true: files('stm32l4x5_exti.c'))
system_ss.add(when: 'CONFIG_STM32L4X5_SYSCFG', if_true: files('stm32l4x5_syscfg.c'))
system_ss.add(when: 'CONFIG_STM32L4X5_RCC', if_true: files('stm32l4x5_rcc.c'))
system_ss.add(when: 'CONFIG_MPS2_FPGAIO', if_true: files('mps2-fpgaio.c'))
system_ss.add(when: 'CONFIG_MPS2_SCC', if_true: files('mps2-scc.c'))

system_ss.add(when: 'CONFIG_TI_DMSC', if_true: files('ti-dmsc.c', 'ti-dmsc-soc.c',
                                                     'ti-dmsc-j784s4.c',
                                                     'ti-dmsc-j784s4-rm.c',
                                                     'ti-dmsc-j784s4-clk.c',
                                                     'ti-dmsc-j784s4-psc.c',
                                                     'ti-dmsc-navss.c',
                                                     'ti-dmsc-proc.c', 'ti-dmsc-auth.c', 'ti-dmsc-otp.c',
                                                     'ti-sa2ul-trng.c', 'ti-sa2ul.c',
                                                     'ti-sa2ul-sha.c'))
system_ss.add(when: 'CONFIG_TI_RAT', if_true: files('ti-rat.c'))
system_ss.add(when: 'CONFIG_TI_K3_CTRLMMR', if_true: files('ti-k3-ctrlmmr.c'))
system_ss.add(when: 'CONFIG_TI_K3_PAD_WAKE', if_true: files('ti-k3-pad-wake.c'))
system_ss.add(when: 'CONFIG_TI_J7_SERDES10G', if_true: files('ti-j7-serdes10g.c'))
system_ss.add(when: 'CONFIG_TI_K3_GTC', if_true: files('ti-k3-gtc.c'))
system_ss.add(when: 'CONFIG_TI_K3_CERT', if_true: files('ti-k3-cert.c', 'ti-k3-rsa.c'))
system_ss.add(when: 'CONFIG_TI_K3_DDRSS', if_true: files('ti-k3-ddrss.c'))
system_ss.add(when: 'CONFIG_TI_K3_SDHCI_PHY', if_true: files('ti-k3-sdhci-phy.c'))
system_ss.add(when: 'CONFIG_TI_K3_USBSS', if_true: files('ti-k3-usbss.c'))
system_ss.add(when: 'CONFIG_TI_J784S4_GPU', if_true: files('ti-j784s4-gpu.c'))
system_ss.add(when: 'CONFIG_TI_K3_WAVE521', if_true: files('ti-k3-wave521.c'))
system_ss.add(when: 'CONFIG_TI_K3_CBASS_ERR', if_true: files('ti-k3-cbass-err.c'))
system_ss.add(when: 'CONFIG_TI_K3_STOG', if_true: files('ti-k3-stog.c'))
system_ss.add(when: 'CONFIG_TI_K3_CBASS_ERR', if_true: files('ti-k3-cbass-qos.c'))
system_ss.add(when: 'CONFIG_TI_K3_CBASS_ERR', if_true: files('ti-k3-cbass-isc.c'))
system_ss.add(when: 'CONFIG_TI_K3_TRNG', if_true: files('ti-k3-trng.c'))
system_ss.add(when: 'CONFIG_TI_SEC_PROXY', if_true: files('ti-sec-proxy.c'))
system_ss.add(when: 'CONFIG_TI_MAILBOX', if_true: files('ti-mailbox.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-vpac.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-c7x.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-navss-virtid.c',
                                                       'ti-j784s4-modss-isc.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-vpac-ldc.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-atl.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-vpac-viss.c'))
system_ss.add(when: 'CONFIG_TI_K3_HWSPINLOCK', if_true: files('ti-k3-hwspinlock.c'))
system_ss.add(when: 'CONFIG_TI_K3_ELM', if_true: files('ti-k3-elm.c'))
system_ss.add(when: 'CONFIG_TI_K3_GPMC', if_true: files('ti-k3-gpmc.c'))
system_ss.add(when: 'CONFIG_TI_K3_CTSET2', if_true: files('ti-k3-ctset2.c'))
system_ss.add(when: 'CONFIG_TI_K3_BWLIM', if_true: files('ti-k3-bwlim.c'))
system_ss.add(when: 'CONFIG_TI_K3_PVU', if_true: files('ti-k3-pvu.c', 'ti-k3-pvu-core.c'))
system_ss.add(when: 'CONFIG_TI_K3_DMPAC_INTD', if_true: files('ti-k3-dmpac-intd.c'))
system_ss.add(when: 'CONFIG_TI_K3_DMPAC_DOF', if_true: files('ti-k3-dmpac-dof.c'))
system_ss.add(when: 'CONFIG_TI_K3_DMPAC_SDE', if_true: files('ti-k3-dmpac-sde.c'))
system_ss.add(when: 'CONFIG_TI_K3_PLL', if_true: files('ti-k3-pll.c', 'ti-k3-pllctrl.c'))
system_ss.add(when: 'CONFIG_TI_K3_PSC', if_true: files('ti-k3-psc.c'))
system_ss.add(when: 'CONFIG_TI_K3_CLEC', if_true: files('ti-k3-clec.c'))
system_ss.add(when: 'CONFIG_TI_K3_ESM', if_true: files('ti-k3-esm.c'))
system_ss.add(when: 'CONFIG_TI_K3_CCMR5', if_true: files('ti-k3-ccmr5.c'))
system_ss.add(when: 'CONFIG_TI_K3_R5FSS_EVNTBUS', if_true: files('ti-k3-r5fss-evntbus.c'))
system_ss.add(when: 'CONFIG_TI_K3_VTM', if_true: files('ti-k3-vtm.c'))
system_ss.add(when: 'CONFIG_TI_J784S4_CSI2', if_true: files('ti-j784s4-csi2.c', 'ti-j784s4-csi2tx.c', 'ti-j784s4-bcdma-csi.c'))
system_ss.add(when: 'CONFIG_TI_J784S4_DMPAC_FOCO', if_true: files('ti-j784s4-dmpac-foco.c'))
system_ss.add(when: 'CONFIG_TI_J784S4_DMPAC_HTS', if_true: files('ti-j784s4-dmpac-hts.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-dmpac-isc.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-j784s4-dmpac-top.c'))
system_ss.add(when: 'CONFIG_TI_K3_SAFETY', if_true: files('ti-k3-safety.c', 'ti-k3-regstub.c'))
system_ss.add(when: 'CONFIG_TI_K3_I3C', if_true: files('ti-k3-i3c.c'))
system_ss.add(when: 'CONFIG_TI_J784S4', if_true: files('ti-k3-ddpa.c'))
system_ss.add(when: 'CONFIG_TI_K3_SAFETY', if_true: files('ti-k3-fss.c', 'ti-k3-hbmc.c'))
system_ss.add(when: 'CONFIG_TI_K3_CC_CFG', if_true: files('ti-k3-cc-cfg.c'))
system_ss.add(when: 'CONFIG_TI_J7_DDRSS', if_true: files('ti-j7-ddrss.c'))
system_ss.add(when: 'CONFIG_TI_J7_MSMC', if_true: files('ti-j7-msmc.c', 'ti-j7-nbss.c',
                                                              'ti-j7-cc-boot.c', 'ti-j7-cc-privid.c'))
system_ss.add(when: 'CONFIG_TZ_MPC', if_true: files('tz-mpc.c'))
system_ss.add(when: 'CONFIG_TZ_MSC', if_true: files('tz-msc.c'))
system_ss.add(when: 'CONFIG_TZ_PPC', if_true: files('tz-ppc.c'))
system_ss.add(when: 'CONFIG_IOTKIT_SECCTL', if_true: files('iotkit-secctl.c'))
system_ss.add(when: 'CONFIG_IOTKIT_SYSCTL', if_true: files('iotkit-sysctl.c'))
system_ss.add(when: 'CONFIG_IOTKIT_SYSINFO', if_true: files('iotkit-sysinfo.c'))
system_ss.add(when: 'CONFIG_ARMSSE_CPU_PWRCTRL', if_true: files('armsse-cpu-pwrctrl.c'))
system_ss.add(when: 'CONFIG_ARMSSE_CPUID', if_true: files('armsse-cpuid.c'))
system_ss.add(when: 'CONFIG_ARMSSE_MHU', if_true: files('armsse-mhu.c'))

system_ss.add(when: 'CONFIG_PVPANIC_ISA', if_true: files('pvpanic-isa.c'))
system_ss.add(when: 'CONFIG_PVPANIC_PCI', if_true: files('pvpanic-pci.c'))
system_ss.add(when: 'CONFIG_PVPANIC_MMIO', if_true: files('pvpanic-mmio.c'))
system_ss.add(when: 'CONFIG_AUX', if_true: files('auxbus.c'))
system_ss.add(when: 'CONFIG_ASPEED_SOC', if_true: files(
  'aspeed_acry.c',
  'aspeed_hace.c',
  'aspeed_lpc.c',
  'aspeed_ltpi.c',
  'aspeed_pwm.c',
  'aspeed_scu.c',
  'aspeed_sbc.c',
  'aspeed_sdmc.c',
  'aspeed_xdma.c',
  'aspeed_peci.c',
  'aspeed_sli.c'))

system_ss.add(when: 'CONFIG_MSF2', if_true: files('msf2-sysreg.c'))
system_ss.add(when: 'CONFIG_NRF51_SOC', if_true: files('nrf51_rng.c'))

system_ss.add(when: 'CONFIG_GRLIB', if_true: files('grlib_ahb_apb_pnp.c'))

system_ss.add(when: 'CONFIG_I2C_ECHO', if_true: files('i2c-echo.c'))

system_ss.add(when: 'CONFIG_AVR_POWER', if_true: files('avr_power.c'))

system_ss.add(when: 'CONFIG_MAC_VIA', if_true: files('mac_via.c'))

specific_ss.add(when: 'CONFIG_MIPS_CPS', if_true: files('mips_cmgcr.c', 'mips_cpc.c'))
specific_ss.add(when: 'CONFIG_MIPS_ITU', if_true: files('mips_itu.c'))

specific_ss.add(when: 'CONFIG_RISCV_MIPS_CMGCR', if_true: files('riscv_cmgcr.c'))
specific_ss.add(when: 'CONFIG_RISCV_MIPS_CPC', if_true: files('riscv_cpc.c'))
if igvm.found()
   system_ss.add(when: 'CONFIG_FW_CFG_DMA', if_true: files('vmlaunchupdate.c'))
endif

system_ss.add(when: 'CONFIG_SBSA_REF', if_true: files('sbsa_ec.c'))

# HPPA devices
system_ss.add(when: 'CONFIG_LASI', if_true: files('lasi.c'))

system_ss.add(when: 'CONFIG_AXIADO_CLK', if_true: files('axiado_clk.c'))

# Qualcomm Hexagon DSP subsystems
system_ss.add(when: 'CONFIG_QCOM_QDSP6SS_CLK', if_true: files('qcom-qdsp6ss-clk.c'))
system_ss.add(when: 'CONFIG_TPS6594', if_true: files('tps6594.c'))
system_ss.add(when: 'CONFIG_GPIO_FAN', if_true: files('gpio-fan.c'))
system_ss.add(when: 'CONFIG_TPS6287X', if_true: files('tps6287x.c'))
system_ss.add(when: 'CONFIG_TPS389006', if_true: files('tps389006.c'))
system_ss.add(when: 'CONFIG_OV5640', if_true: files('ov5640.c'))
