slow_qtests = {
  'ahci-test': 150,
  'aspeed_smc-test': 360,
  'bios-tables-test' : 910,
  'cdrom-test' : 610,
  'device-introspect-test' : 720,
  'ide-test' : 120,
  'migration-test' : 480,
  'npcm7xx_pwm-test': 300,
  'npcm7xx_watchdog_timer-test': 120,
  'qmp-cmd-test' : 120,
  'qom-test' : 900,
  'stm32l4x5_usart-test' : 600,
  'test-hmp' : 240,
  'pxe-test': 610,
  'prom-env-test': 360,
  'boot-serial-test': 360,
  'qos-test': 120,
  'vmgenid-test': 610,
}

# Independent tests (tests/qtest/indep/<name>.c), written from TI's documents
# only, never from the model's code.
qtests_indep = ['csi-indep-test', 'safety-indep-test', 'ctrl-indep-test', 'gic-indep-test', 'clk-indep-test', 'tisci-indep-test', 'a72-indep-test', 'cpsw-indep-test', 'cpsw-indep-switch-test', 'cpsw-indep-ale-test', 'cpsw-indep-host-test', 'gpio-indep-test', 'mcspi-indep-test', 'mcan-indep-test', 'dmtimer-indep-test', 'uart-indep-test', 'dma-indep-test', 'i2c-indep-test', 'c7x-indep-test', 'r5f-indep-test', 'sleep-indep-test', 'board-indep-exp-test', 'board-indep-phy-test', 'board-indep-pmic-test', 'board-indep-pmic-wd-test', 'board-indep-pmic-pfsm-test', 'board-indep-exp8-test', 'vtm-indep-test', 'serdes-indep-test', 'ddrss-indep-test', 'efuse-indep-test', 'mmc-indep-test', 'ospi-indep-test', 'ipc-indep-test', 'adc-indep-test', 'timesync-indep-test', 'firewall-indep-test', 'secproxy-indep-test', 'clec-indep-test', 'cbass-indep-test', 'eccaggr-indep-test', 'fss-indep-test', 'stubs-indep-test', 'holes-indep-test', 'tda4vp88-indep-test']

# J784S4 and TI qtests that need more than meson's 60 s default on a
# loaded host but stay in the default (quick) setup, unlike slow_qtests:
# 4x their time in the qtest-aarch64 suite at 4 processes, rounded up to
# 30 s (measured at 7dada281f6, where a j784s4-evm start takes 0.7 s:
# each subtest starts
# its own machine).
ti_qtest_timeouts = {
  'c7x-indep-test': 300,
  'efuse-indep-test': 180,
  'clk-indep-test': 240,
  'safety-indep-test': 300,
  'eccaggr-indep-test': 900,
  'csi-indep-test': 180,
  'j784s4-csi2-test': 180,
  'dma-indep-test': 360,
  'cpsw-indep-test': 300,
  'cpsw-indep-switch-test': 300,
  'cpsw-indep-host-test': 300,
  'cpsw-indep-ale-test': 300,
  'j784s4-cpsw9g-behav-test': 180,
  'j784s4-trm-12.2.2-cpsw0-test': 180,
  'gic-indep-test': 600,
  'gpio-indep-test': 600,
  'mcspi-indep-test': 240,
  'j784s4-mcspi-prog-doc-behav-test': 150,
  'mmc-indep-test': 300,
  'j784s4-ospi-behav-test': 300,
  'j784s4-ospi-doc-behav-test': 300,
  'j784s4-mcspi-doc-behav-test': 120,
  'j784s4-mcspi-t3-test': 120,
  'j784s4-fw-memmap-behav-test': 240,
  'j784s4-fwl-rest-test': 180,
  'j784s4-modss-fwl2-test': 180,
  'j784s4-gic-behav-test': 240,
  'j784s4-esm-ecc-doc-behav-test': 120,
  'j784s4-esm-t3-doc-behav-test': 120,
  'j784s4-a72ss-doc-behav-test': 120,
  'j784s4-a72-dbgauth-test': 120,
  'j784s4-cbass-err-cacheable-test': 120,
  'j784s4-secproxy-target-test': 120,
  'j784s4-misc-blocks-behav-test': 120,
  'j784s4-bootrom-behav-test': 180,
  'j784s4-rom-backup-indep-test': 300,
  'j784s4-dma-op-rx-doc-behav-test': 180,
  'j784s4-epwm-ecap-behav-test': 300,
  'ospi-indep-test': 300,
  'j784s4-ospi-doc-behav2-test': 300,
  'mcan-indep-test': 300,
  'uart-indep-test': 300,
  'i2c-indep-test': 300,
  'board-indep-exp-test': 300,
  'board-indep-phy-test': 300,
  'board-indep-pmic-test': 600,
  'board-indep-pmic-wd-test': 600,
  'board-indep-pmic-pfsm-test': 900,
  'board-indep-exp8-test': 300,
  'j784s4-boot-test': 90,
  'j784s4-codec-test': 90,
  'j784s4-timer-behav-test': 120,
  'j784s4-timermgr-doc-behav-test': 120,
  'j784s4-timermgr-misc-t3-test': 120,
  'j784s4-rti-dmtimer-doc-behav-test': 120,
  'j784s4-integ-behav-test': 120,
  'j784s4-integ55-behav-test': 120,
  'j784s4-integ-navss-test': 120,
  'j784s4-integ55-fix-test': 120,
  'j784s4-trm-5.5-integration-b-test': 60,
  'j784s4-esm-timer-psil-test': 120,
  'j784s4-epwm-ecap-behav2-test': 120,
  'j784s4-diag-doc-behav-test': 240,
  'j784s4-mcrc-t2-behav-test': 120,
  'j784s4-offscope-pcr-behav-test': 120,
  'j784s4-epwm-ecap-doc-behav-test': 120,
  'j784s4-ctrlmmr-test': 120,
  'j784s4-ctrlmmr0-regcap-test': 120,
  'j784s4-mcu-ctrlmmr0-regcap-test': 120,
  'j784s4-wkup-ctrlmmr0-regcap-test': 120,
  'j784s4-power-reset-cpsw-stats-test': 120,
  'j784s4-cpts-cbass-fw-test': 60,
  'j784s4-mcspi-target-pdma-test': 60,
  'j784s4-wkup-memmap-test': 60,
  'j784s4-ctrlmmr-t2a-test': 120,
  'j784s4-tda4vp88-test': 180,
  'j784s4-kowalski-test': 120,
  'j742s2-evm-test': 120,
  'j742s2-rico-test': 120,
  'mc33978-test': 120,
  'mc33972-test': 120,
  'cd1030-test': 120,
  'am69-private-test': 120,
  'j784s4-evm-test': 150,
  'j784s4-fidelity-test': 360,
  'j784s4-mcan-ecc-test': 240,
  'j784s4-r5cores-test': 360,
  'j784s4-r5-qos-test': 300,
  'j784s4-pulsar1-cbass-test': 180,
  'j784s4-vbusp-safeg-test': 180,
  'j784s4-r5fss0-mem-cbass-test': 180,
  'j784s4-r5spl-test': 180,
  'j784s4-single-cases-test': 120,
  'j784s4-r5f-vim-doc-behav-test': 180,
  'j784s4-secure-boot-test': 180,
  'j784s4-vmstate-test': 120,
  'j784s4-bist-doc-behav-test': 120,
  'j784s4-r5fss-t2c-doc-test': 120,
  'j784s4-dcc-doc-behav-test': 120,
  'j784s4-periph-t3-behav-test': 120,
  'j784s4-lbist-reset-test': 60,
  'j784s4-lbist-sig-test': 60,
  'ctrl-indep-test': 240,
  'dmtimer-indep-test': 240,
  'firewall-indep-test': 300,
  'stubs-indep-test': 240,
  'holes-indep-test': 180,
  'a72-indep-test': 120,
  'j784s4-epwm-ecap-test': 120,
  'ti-k3-cpsw-test': 150,
  'ti-k3-cpsw-ports-test': 120,
  'ti-k3-cpsw-regs-test': 90,
  'j784s4-cpsw2g-behav-test': 120,
  'ti-k3-cpsw-host-test': 120,
  'j784s4-cpsw-doc-behav-test': 300,
  'ti-k3-cpsw2g-host-test': 240,
  'ti-k3-cpsw2g-cases-test': 180,
  'ti-k3-cpsw9g-fc-test': 120,
  'ti-k3-cpsw9g-pfc-rules-test': 120,
  'ti-k3-cpsw9g-regs-test': 120,
  'j784s4-cpsw0-ptp-test': 240,
  'j784s4-cpsw0-host-test': 240,
  'j784s4-cpsw0-avb-test': 120,
  'tisci-indep-test': 240,
  'j784s4-proxy-doc-behav-test': 90,
  'ti-k3-intr-test': 90,
  'j784s4-inta-doc-behav-test': 180,
  'j784s4-ringacc-doc-behav-test': 120,
  'j784s4-mmcsd-t2a-behav-test': 120,
  'j784s4-ipc-intr-behav-test': 180,
  'ti-k3-uart-test': 90,
  'j784s4-uart-func-test': 90,
  'j784s4-uart-behav-test': 300,
  'j784s4-uart-doc-behav-test': 180,
  'j784s4-uart-t4-test': 120,
  'ti-k3-udmap-test': 90,
  'j784s4-vpac-viss-regs-test': 180,
  'j784s4-vpac0-regcap-test': 300,
  'j784s4-navss-doc-behav-test': 120,
  'j784s4-pdma-doc-behav-test': 300,
  'j784s4-navss-t3-behav-test': 120,
  'j784s4-dma-op-tx-doc-behav-test': 150,
  'j784s4-dma-op-todo-test': 120,
  'j784s4-trm-10.1.3-dma-op-test': 120,
  'tps6594-test': 90,
  'tps6594-device-test': 90,
  'j784s4-pmic-behav-test': 90,
  'r5f-indep-test': 300,
  'sleep-indep-test': 600,
  'vtm-indep-test': 300,
  'j784s4-trm-5.5-integration-a-test': 180,
  'j784s4-csi-rx-behav-test': 180,
}

qtests_generic = [
  'cdrom-test',
  'device-introspect-test',
  'machine-none-test',
  'qmp-test',
  'qmp-cmd-test',
  'qom-test',
]
if have_hmp
  qtests_generic += [
    'test-hmp',
  ]
endif
qtests_generic += [
  'qos-test',
  'readconfig-test',
  'netdev-socket',
]
if enable_modules
  qtests_generic += [ 'modules-test' ]
endif

qtests_pci = \
  (config_all_devices.has_key('CONFIG_VGA') ? ['display-vga-test'] : []) +                  \
  (config_all_devices.has_key('CONFIG_IVSHMEM_DEVICE') ? ['ivshmem-test'] : [])

qtests_cxl = \
  (config_all_devices.has_key('CONFIG_CXL') ? ['cxl-test'] : [])

# FIXME: Get rid of get_option('default_devices') here and check
#        for the availability of the default NICs in the tests
qtests_filter = \
  (get_option('default_devices') and slirp.found() ? ['test-netfilter'] : []) + \
  (get_option('default_devices') and host_os != 'windows' ? ['test-filter-buffer'] : []) + \
  (get_option('default_devices') and host_os != 'windows' ? ['test-filter-mirror'] : []) + \
  (get_option('default_devices') and host_os != 'windows' ? ['test-filter-redirector'] : [])

qtests_i386 = \
  (slirp.found() ? ['pxe-test'] : []) + \
  qtests_filter + \
  (config_all_devices.has_key('CONFIG_ACPI_VMGENID') ? ['vmgenid-test'] : []) +             \
  (config_all_devices.has_key('CONFIG_AHCI_ICH9') and have_tools ? ['ahci-test'] : []) +    \
  (config_all_devices.has_key('CONFIG_AHCI_ICH9') ? ['tco-test'] : []) +                    \
  (config_all_devices.has_key('CONFIG_FDC_ISA') ? ['fdc-test'] : []) +                      \
  (config_all_devices.has_key('CONFIG_I440FX') ? ['fw_cfg-test'] : []) +                    \
  (config_all_devices.has_key('CONFIG_Q35') ? ['e820-test'] : []) +                          \
  (config_all_devices.has_key('CONFIG_FW_CFG_DMA') ? ['vmcoreinfo-test'] : []) +            \
  (config_all_devices.has_key('CONFIG_Q35') ? ['dump-test'] : []) +                         \
  (igvm.found() and
   config_all_devices.has_key('CONFIG_FW_CFG_DMA') ? ['launchupdate-test'] : []) +          \
  (config_all_devices.has_key('CONFIG_I440FX') ? ['i440fx-test'] : []) +                    \
  (config_all_devices.has_key('CONFIG_I440FX') ? ['ide-test'] : []) +                       \
  (config_all_devices.has_key('CONFIG_I440FX') ? ['numa-test'] : []) +                      \
  (config_all_devices.has_key('CONFIG_I440FX') ? ['test-x86-cpuid-compat'] : []) +          \
  (config_all_devices.has_key('CONFIG_ISA_TESTDEV') ? ['endianness-test'] : []) +           \
  ['boot-serial-test'] + \
  (config_all_devices.has_key('CONFIG_ISA_IPMI_KCS') ? ['ipmi-kcs-test'] : []) +            \
  (host_os == 'linux' and                                                                  \
   config_all_devices.has_key('CONFIG_ISA_IPMI_BT') and
   config_all_devices.has_key('CONFIG_IPMI_EXTERN') ? ['ipmi-bt-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_WDT_IB700') ? ['wdt_ib700-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_PVPANIC_ISA') ? ['pvpanic-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_PVPANIC_PCI') ? ['pvpanic-pci-test'] : []) +          \
  (config_all_devices.has_key('CONFIG_HDA') ? ['intel-hda-test'] : []) +                    \
  (config_all_devices.has_key('CONFIG_I82801B11') ? ['i82801b11-test'] : []) +             \
  (config_all_devices.has_key('CONFIG_IOH3420') ? ['ioh3420-test'] : []) +                  \
  (config_all_devices.has_key('CONFIG_LPC_ICH9') ? ['lpc-ich9-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_MC146818RTC') ? ['rtc-test'] : []) +                  \
  (config_all_devices.has_key('CONFIG_USB_UHCI') ? ['usb-hcd-uhci-test'] : []) +            \
  (config_all_devices.has_key('CONFIG_USB_UHCI') and                                        \
   config_all_devices.has_key('CONFIG_USB_EHCI') ? ['usb-hcd-ehci-test'] : []) +            \
  (config_all_devices.has_key('CONFIG_USB_XHCI_NEC') ? ['usb-hcd-xhci-test'] : []) +        \
  (config_all_devices.has_key('CONFIG_TPM_CRB') ? ['tpm-crb-test'] : []) +                  \
  (config_all_devices.has_key('CONFIG_TPM_CRB') ? ['tpm-crb-swtpm-test'] : []) +            \
  (config_all_devices.has_key('CONFIG_TPM_TIS_ISA') ? ['tpm-tis-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_TPM_TIS_ISA') ? ['tpm-tis-swtpm-test'] : []) +        \
  (config_all_devices.has_key('CONFIG_RTL8139_PCI') ? ['rtl8139-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_E1000E_PCI_EXPRESS') ? ['fuzz-e1000e-test'] : []) +   \
  (config_all_devices.has_key('CONFIG_MEGASAS_SCSI_PCI') ? ['fuzz-megasas-test'] : []) +    \
  (config_all_devices.has_key('CONFIG_LSI_SCSI_PCI') ? ['fuzz-lsi53c895a-test'] : []) +     \
  (config_all_devices.has_key('CONFIG_VIRTIO_SCSI') ? ['fuzz-virtio-scsi-test'] : []) +     \
  (config_all_devices.has_key('CONFIG_VIRTIO_BALLOON') ? ['virtio-balloon-test'] : []) + \
  (config_all_devices.has_key('CONFIG_Q35') ? ['q35-test'] : []) +                          \
  (config_all_devices.has_key('CONFIG_SB16') ? ['fuzz-sb16-test'] : []) +                   \
  (config_all_devices.has_key('CONFIG_SDHCI_PCI') ? ['fuzz-sdcard-test'] : []) +            \
  (config_all_devices.has_key('CONFIG_ESP_PCI') ? ['am53c974-test'] : []) +                 \
  (config_all_devices.has_key('CONFIG_AMD_IOMMU') ? ['amd-iommu-test'] : []) +             \
  (config_all_devices.has_key('CONFIG_VTD') ? ['intel-iommu-test'] : []) +                 \
  (config_all_devices.has_key('CONFIG_VTD') and
   config_all_devices.has_key('CONFIG_IOMMU_TESTDEV') ? ['iommu-intel-test', 'iommu-intel-inv-test'] : []) +      \
  (host_os != 'windows' and                                                                \
   config_all_devices.has_key('CONFIG_ACPI_ERST') ? ['erst-test'] : []) +                   \
  (config_all_devices.has_key('CONFIG_PCIE_PORT') and                                       \
   config_all_devices.has_key('CONFIG_VIRTIO_NET') and                                      \
   config_all_devices.has_key('CONFIG_Q35') and                                             \
   config_all_devices.has_key('CONFIG_VIRTIO_PCI') and                                      \
   slirp.found() ? ['virtio-net-failover'] : []) +                                          \
  (unpack_edk2_blobs and                                                                    \
   config_all_devices.has_key('CONFIG_HPET') and                                            \
   config_all_devices.has_key('CONFIG_PARALLEL') ? ['bios-tables-test'] : []) +             \
  qtests_pci +                                                                              \
  qtests_cxl +                                                                              \
  [
   'hd-geo-test',
   'boot-order-test',
   'device-plug-test',
   'drive_del-test',
   'cpu-plug-test',
   'migration-test',
  ]

if dbus_display and config_all_devices.has_key('CONFIG_VGA')
  qtests_i386 += ['dbus-display-test']
endif

dbus_daemon = find_program('dbus-daemon', required: false)
if dbus_daemon.found() and gdbus_codegen.found()
  qtests_i386 += ['dbus-vmstate-test']
  dbus_vmstate1 = custom_target('dbus-vmstate description',
                                build_by_default: true,
                                output: [ 'dbus-vmstate1.h', 'dbus-vmstate1.c'],
                                input: meson.project_source_root() / 'backends/dbus-vmstate1.xml',
                                command: [gdbus_codegen, '@INPUT@',
                                          '--interface-prefix', 'org.qemu',
                                          '--output-directory', meson.current_build_dir(),
                                          '--generate-c-code', '@BASENAME@']).to_list()
else
  dbus_vmstate1 = []
endif

qtests_x86_64 = qtests_i386

qtests_alpha = ['boot-serial-test'] + \
  qtests_filter + \
  (config_all_devices.has_key('CONFIG_VGA') ? ['display-vga-test'] : [])

qtests_avr = [ 'boot-serial-test' ]

qtests_hppa = \
  (config_all_accel.has_key('CONFIG_TCG') and \
   config_all_devices.has_key('CONFIG_GENERIC_LOADER') ? ['hppa-fpu-test'] : []) + \
  qtests_filter + \
  (config_all_devices.has_key('CONFIG_VGA') ? ['display-vga-test'] : [])

qtests_loongarch64 = qtests_filter + \
  (config_all_devices.has_key('CONFIG_LOONGARCH_VIRT') ? ['numa-test'] : []) + \
  (unpack_edk2_blobs ? ['bios-tables-test'] : []) + \
  ['boot-serial-test',
   'cpu-plug-test',
   'migration-test']

qtests_m68k = ['boot-serial-test'] + \
  qtests_filter

qtests_microblaze = ['boot-serial-test'] + \
  qtests_filter

qtests_mips = \
  qtests_filter + \
  (config_all_devices.has_key('CONFIG_ISA_TESTDEV') ? ['endianness-test'] : []) +            \
  (config_all_devices.has_key('CONFIG_VGA') ? ['display-vga-test'] : [])

qtests_mipsel = qtests_mips
qtests_mips64 = qtests_mips
qtests_mips64el = qtests_mips

qtests_ppc = \
  qtests_filter + \
  (config_all_devices.has_key('CONFIG_ISA_TESTDEV') ? ['endianness-test'] : []) +            \
  (config_all_accel.has_key('CONFIG_TCG') ? ['prom-env-test'] : []) +                              \
  (config_all_accel.has_key('CONFIG_TCG') ? ['boot-serial-test'] : []) +                           \
  ['boot-order-test']

qtests_ppc64 = \
  qtests_ppc + \
  (config_all_devices.has_key('CONFIG_PSERIES') ? ['device-plug-test'] : []) +               \
  (config_all_devices.has_key('CONFIG_POWERNV') ? ['pnv-xscom-test'] : []) +                 \
  (config_all_devices.has_key('CONFIG_POWERNV') ? ['pnv-xive2-test'] : []) +                 \
  (config_all_devices.has_key('CONFIG_POWERNV') ? ['pnv-spi-seeprom-test'] : []) +           \
  (config_all_devices.has_key('CONFIG_POWERNV') ? ['pnv-host-i2c-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_POWERNV') ? ['pnv-phb-test'] : []) +                  \
  (config_all_devices.has_key('CONFIG_PSERIES') ? ['numa-test'] : []) +                      \
  (config_all_devices.has_key('CONFIG_PSERIES') ? ['rtas-test'] : []) +                      \
  (slirp.found() ? ['pxe-test'] : []) +              \
  (config_all_devices.has_key('CONFIG_USB_UHCI') ? ['usb-hcd-uhci-test'] : []) +             \
  (config_all_devices.has_key('CONFIG_USB_XHCI_NEC') ? ['usb-hcd-xhci-test'] : []) +         \
  qtests_pci + ['migration-test', 'cpu-plug-test', 'drive_del-test']

qtests_sh4 = (config_all_devices.has_key('CONFIG_ISA_TESTDEV') ? ['endianness-test'] : []) + \
  (config_all_devices.has_key('CONFIG_PFLASH_CFI02') and
   config_all_devices.has_key('CONFIG_R2D') ? ['pflash-cfi02-test'] : [])
qtests_sh4eb = (config_all_devices.has_key('CONFIG_ISA_TESTDEV') ? ['endianness-test'] : [])

qtests_sparc = ['prom-env-test', 'm48t59-test', 'boot-serial-test'] + \
  qtests_filter

qtests_sparc64 = \
  (config_all_devices.has_key('CONFIG_ISA_TESTDEV') ? ['endianness-test'] : []) +            \
  qtests_filter + \
  ['prom-env-test', 'boot-serial-test']

qtests_npcm7xx = \
  ['npcm7xx_adc-test',
   'npcm7xx_gpio-test',
   'npcm7xx_pwm-test',
   'npcm7xx_rng-test',
   'npcm7xx_sdhci-test',
   'npcm7xx_smbus-test',
   'npcm7xx_timer-test',
   'npcm7xx_watchdog_timer-test'] + \
   (slirp.found() ? ['npcm7xx_emc-test'] : [])
qtests_npcm8xx = \
  ['npcm_gmac-test']
qtests_aspeed = \
  ['aspeed-acry-test',
   'aspeed_gpio-test',
   'aspeed_hace-test',
   'aspeed-sbc-test',
   'aspeed_scu-test',
   'aspeed_smc-test']
qtests_aspeed64 = \
  ['ast2700-gpio-test',
   'ast2700-hace-test',
   'ast2700-sgpio-test',
   'ast2700-smc-test']

qtests_stm32l4x5 = \
  ['stm32l4x5_exti-test',
   'stm32l4x5_syscfg-test',
   'stm32l4x5_rcc-test',
   'stm32l4x5_gpio-test',
   'stm32l4x5_usart-test']

qtests_exynos4210 = \
  ['exynos4210_uart_fifo-test']

qtests_arm = \
  (config_all_devices.has_key('CONFIG_OLIMEX_STM32_H405') ? \
   ['stm32f405-timer-test', 'stm32f405-rcc-test'] : []) + \
  (config_all_devices.has_key('CONFIG_NETDUINO2') and
   config_all_devices.has_key('CONFIG_SSI_M25P80') ? ['stm32f2xx-spi-test'] : []) + \
  (config_all_devices.has_key('CONFIG_MPS2') ? ['sse-timer-test'] : []) + \
  (config_all_accel.has_key('CONFIG_TCG') and config_all_devices.has_key('CONFIG_MPS2') ? \
    ['mps2-mpu-test'] : []) + \
  (config_all_devices.has_key('CONFIG_CMSDK_APB_DUALTIMER') ? ['cmsdk-apb-dualtimer-test'] : []) + \
  (config_all_devices.has_key('CONFIG_CMSDK_APB_TIMER') ? ['cmsdk-apb-timer-test'] : []) + \
  (config_all_devices.has_key('CONFIG_STELLARIS') or
   config_all_devices.has_key('CONFIG_MPS2') ? ['cmsdk-apb-watchdog-test'] : []) + \
  (config_all_devices.has_key('CONFIG_ASPEED_SOC') ? qtests_aspeed : []) + \
  (config_all_devices.has_key('CONFIG_NPCM7XX') ? qtests_npcm7xx : []) + \
  (config_all_devices.has_key('CONFIG_ZYNQ') ? ['xilinx-zynq-sdhci-test'] : []) + \
  (config_all_devices.has_key('CONFIG_GENERIC_LOADER') ? ['hexloader-test'] : []) + \
  (config_all_devices.has_key('CONFIG_TPM_TIS_I2C') ? ['tpm-tis-i2c-test', 'tpm-tis-i2c-swtpm-test'] : []) + \
  (config_all_devices.has_key('CONFIG_VEXPRESS') ? ['test-arm-mptimer'] : []) + \
  (config_all_devices.has_key('CONFIG_MICROBIT') ? ['microbit-test'] : []) + \
  (config_all_devices.has_key('CONFIG_STM32L4X5_SOC') ? qtests_stm32l4x5 : []) + \
  (config_all_devices.has_key('CONFIG_FSI_APB2OPB_ASPEED') ? ['aspeed_fsi-test'] : []) + \
  (config_all_devices.has_key('CONFIG_CAN_FLEXCAN') ? ['flexcan-test'] : []) + \
  (config_all_devices.has_key('CONFIG_STM32L4X5_SOC') and
   config_all_devices.has_key('CONFIG_DM163')? ['dm163-test'] : []) + \
  ['arm-cpu-features',
   'boot-serial-test'] + \
  (config_all_devices.has_key('CONFIG_ALLWINNER_A10')? ['allwinner-gpio-test'] : [])

# TODO: once aarch64 TCG is fixed on ARM 32 bit host, make bios-tables-test unconditional
qtests_aarch64 = \
  (cpu != 'arm' and unpack_edk2_blobs ? ['bios-tables-test'] : []) +                            \
  (config_all_accel.has_key('CONFIG_TCG') and config_all_devices.has_key('CONFIG_TPM_TIS_SYSBUS') ?            \
    ['tpm-tis-device-test', 'tpm-tis-device-swtpm-test'] : []) +                                         \
  (config_all_devices.has_key('CONFIG_XLNX_ZYNQMP_ARM') ? ['xlnx-can-test', 'fuzz-xlnx-dp-test'] : []) + \
  (config_all_accel.has_key('CONFIG_TCG') and config_all_devices.has_key('CONFIG_XLNX_ZYNQMP_ARM') ? \
    ['xlnx-zynqmp-rpu-mpu-test'] : []) + \
  (config_all_devices.has_key('CONFIG_XLNX_VERSAL') ? ['xlnx-canfd-test', 'xlnx-versal-trng-test'] : []) + \
  (config_all_devices.has_key('CONFIG_RASPI') ? ['bcm2835-dma-test', 'bcm2835-i2c-test', 'bcm2835-ic-test'] : []) +  \
  (config_all_devices.has_key('CONFIG_RASPI') and host_os != 'windows' ?
    ['bcm2838-genet-test'] : []) + \
  (config_all_accel.has_key('CONFIG_TCG') and                                            \
   config_all_devices.has_key('CONFIG_TPM_TIS_I2C') ? ['tpm-tis-i2c-test', 'tpm-tis-i2c-swtpm-test'] : []) + \
  (config_all_devices.has_key('CONFIG_ASPEED_SOC') ? qtests_aspeed64 : []) + \
  (config_all_devices.has_key('CONFIG_NPCM8XX') ? qtests_npcm8xx : []) + \
  (config_all_devices.has_key('CONFIG_EXYNOS4') ? qtests_exynos4210 : []) + \
  (config_all_devices.has_key('CONFIG_IOMMU_TESTDEV') and
   config_all_devices.has_key('CONFIG_ARM_VIRT') ?
   ['iommu-smmuv3-test'] : []) + \
  (config_all_devices.has_key('CONFIG_WDT_SBSA') ? ['sbsa-gwdt-test'] : []) + \
  (config_all_devices.has_key('CONFIG_AM64_VIRT') ?
   ['am64-virt-test', 'ti-am64-i2c-test', 'am64-adma-pacing-test',
    'ti-sec-proxy-test', 'ti-dmsc-j784s4-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-ospi-doc-behav2-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-trm-12.5.2.4-mcasp-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-cpts-timesync-delay-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-ctrlmmr-t2a-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-ctrlmmr-hi-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-ctrlmmr-left-test'] : []) + \
  (config_all_devices.has_key('CONFIG_J784S4_EVM') ?
   ['j784s4-power-reset-cpsw-stats-test', 'j784s4-cpts-cbass-fw-test', 'j784s4-mcspi-target-pdma-test', 'j784s4-wkup-memmap-test',
    'j784s4-evm-test', 'j784s4-lpm-test', 'j784s4-ctrlmmr-test', 'j784s4-ctrlmmr0-regcap-test', 'j784s4-mcu-ctrlmmr0-regcap-test', 'j784s4-wkup-ctrlmmr0-regcap-test', 'j784s4-secure-boot-test', 'j784s4-efuse-test', 'j784s4-boot-test', 'ti-k3-intr-test', 'j784s4-ipc-test',
    'j784s4-ipc-intr-behav-test',
    'ti-k3-dmtimer-v2-test', 'j784s4-dmtimer-regs-test',
    'j784s4-dmtimer-func-test', 'j784s4-dmtimer-gaps-test', 'ti-k3-rti-test', 'j784s4-ospi-test',
    'j784s4-epwm-ecap-test', 'j784s4-epwm-ecap-behav-test', 'j784s4-integ-behav-test', 'j784s4-integ55-behav-test',
    'j784s4-integ-navss-test',
    'j784s4-integ55-fix-test',
    'j784s4-trm-5.5-integration-b-test',
    'ti-k3-navss-test', 'ti-k3-psilss-test', 'ti-k3-timermgr-test', 'ti-k3-udmap-test', 'ti-k3-adc-test', 'j784s4-adc-inputs-test', 'ti-k3-pdma-test', 'j784s4-pdma-inst-test', 'j784s4-csi2-test', 'j784s4-bcdma-regs-test', 'j784s4-dma-op-test', 'j784s4-atl-test', 'j784s4-csi2tx-test', 'j784s4-dsi-test', 'j784s4-vpac-test', 'j784s4-vpac-ldc-test', 'j784s4-mcasp-test', 'ti-k3-cpsw-test', 'ti-k3-cpts-test',
    'j784s4-esm-timer-psil-test',
    'j784s4-csi-rx-regcap-test', 'j784s4-csi-tx-regcap-test',
    'j784s4-dphy-rx-regcap-test', 'j784s4-dphy-tx-regcap-test',
    'j784s4-bcdma-regcap-test',
    'j784s4-ctrlmmr-ifctl-test',
    'j784s4-ctrlmmr-pads-test',
    'j784s4-udma-echan-test',
    'j784s4-trm-6.7.2-vpac-ss-test',
    'j784s4-trm-12.2.2-cpsw0-test',
    'j784s4-trm-10.4-dru-ecc-test',
    'j784s4-dru-test', 'j784s4-dru-fmt-test', 'j784s4-dru-nb-behav-test', 'j784s4-vpac-utc-test',
    'j784s4-dma-arch-behav-test',
    'j784s4-udma-behav-test',
    'j784s4-inta-doc-behav-test',
    'j784s4-dma-op-tx-doc-behav-test',
    'j784s4-cpsw9g-behav-test',
    'j784s4-vmstate-test', 'j784s4-dss-test', 'j784s4-gpu-test', 'j784s4-dmsc-cores-test',
    'j784s4-pdma-doc-behav-test',
    'j784s4-tisci-behav-test',
    'j784s4-dmsc-queue-test', 'j784s4-clk-test', 'ti-k3-pll-psc-test',
    'j784s4-trm-11-cpts-rclk-test',
    'j784s4-dmsc-psc-test',
    'j784s4-pulsar1-cbass-test',
    'j784s4-vbusp-safeg-test',
    'j784s4-r5fss0-mem-cbass-test',
    'j784s4-dma-op-rx-doc-behav-test',
    'j784s4-dma-op-todo-test',
    'j784s4-trm-10.1.3-dma-op-test',
    'j784s4-vpac-nf-test',
    'j784s4-vpac-intd-test',
    'j784s4-vpac-hts-test',
    'j784s4-trm-6.7.4-ldc-nf-test',
    'j784s4-trm-12.7.1-csi-rx-test',
    'j784s4-trm-3.2.1-qos-test',
    'j784s4-epwm-ecap-behav2-test',
    'j784s4-epwm-ecap-doc-behav-test',
    'j784s4-r5spl-test', 'j784s4-r5cores-test', 'j784s4-c7x-test',
    'ti-j7-serdes10g-test', 'ti-j7-pcie-test', 'j784s4-ddrss-bridge-test',
    'j784s4-ddrss-train-test', 'j784s4-ddrss-dfs-test', 'j784s4-ddrss-req-test',
    'j784s4-ddrss-behav-test', 'j784s4-misc-blocks-behav-test',
    'j784s4-ddrss-bist-test', 'j784s4-cpsw0-avb-test',
    'tca6424-test',
    'tps6594-test', 'tps6287x-test', 'tps6594-device-test', 'ti-dp83867-test',
    'j784s4-board-eeprom-test', 'am69-sk-test', 'aquila-am69-test', 'j742s2-evm-test',
    'j742s2-rico-test', 'am69-private-test', 'mc33978-test',
    'mc33972-test',
    'cd1030-test',
    'j784s4-tda4vp88-test', 'j784s4-kowalski-test',
    'j784s4-vpac-msc-test', 'j784s4-vpac-ldc-rows3-test',
    'j784s4-vpac-ldc-steps-test',
    'j784s4-timer-behav-test',
    'j784s4-timermgr-doc-behav-test',
    'j784s4-timermgr-misc-t3-test',
    'j784s4-rti-dmtimer-doc-behav-test',
    'j784s4-vpac-ldc-behav-test',
    'j784s4-vpac-ldc-rows2-test',
    'j784s4-vpac-ldc-rd-test',
    'ra8000ce-test', 'rx6110-test', 'rx8130-test', 'tmp1075-test', 'tps389006-test', 'j784s4-emmc-test',
    'j784s4-fss-mmcsd-reset-test', 'j784s4-fsas-test', 'j784s4-fss-mmcsd-behav-test', 'j784s4-mmc-behav-test',
    'j784s4-otfa-behav-test',
    'j784s4-fss-doc-behav-test',
    'j784s4-ospi-behav-test', 'j784s4-pmic-behav-test', 'j784s4-bootrom-behav-test',
    'j784s4-rom-backup-indep-test',
    'j784s4-ddrss-mr-test', 'j784s4-ddrss0-regcap-test',
    'j784s4-ospi-doc-behav-test',
    'j784s4-trm-12.3.2-ospi-test',
    'j784s4-fw-memmap-behav-test',
    'ti-k3-cbass-err-test', 'j784s4-stog-test',
    'j784s4-timeout-gasket-test',
    'j784s4-interconnect-doc-behav-test',
    'j784s4-errata-test', 'j784s4-fidelity-test', 'j784s4-unmodelled-test',
    'j784s4-ch1-test',
    'j784s4-coresight-test',
    'j784s4-stm-test',
    'j784s4-misc-doc-behav-test',
    'j784s4-ctset2-test',
    'j784s4-vpac-top-test',
    'j784s4-vpac-regs-test', 'j784s4-vpac0-regcap-test',
    'j784s4-bwlim-test',
    'j784s4-ccdebug-test',
    'j784s4-trm-stubs-test',
    'j784s4-small-regs-test',
    'j784s4-debugss-wrap-test',
    'j784s4-gic-rtr-map-test',
    'j784s4-dmpac-intd-test',
    'j784s4-dmpac-dof-test',
    'j784s4-dmpac-sde-test',
    'j784s4-dmpac-dru-test',
    'j784s4-dmpac0-regcap-test',
    'j784s4-dmpac0-ctset-regcap-test',
    'j784s4-dmpac0-dof-regcap-test',
    'j784s4-dmpac0-foco0-regcap-test',
    'j784s4-dmpac0-foco1-regcap-test',
    'j784s4-dmpac0-hts-regcap-test',
    'j784s4-dmpac0-intd-regcap-test',
    'j784s4-dmpac0-sde-regcap-test',
    'j784s4-dru-pdma-behav-test',
    'j784s4-trm-3.2.3-isc-test',
    'j784s4-dmpac-isc-test',
    'j784s4-dmpac-top-test',
    'j784s4-capture-test', 'j784s4-codec-test', 'j784s4-wkup-map-test', 'j784s4-offscope-test',
    'j784s4-trm-2.3-hsm-sram-test',

    'j784s4-vpac-viss-test', 'j784s4-trm-6.7.3.1-viss-hist-test',
    'j784s4-trm-6.7.3.3-viss-cac-test',
    'j784s4-vpac-scrm-test',
    'j784s4-vpac-viss-regs-test',
    'j784s4-cbass-sysic-test',
    'j784s4-navss0-modss-qos-test',
    'j784s4-fwl-test', 'j784s4-navss-virtid-test', 'j784s4-modss-isc-test',
    'j784s4-cc-dmsc-glb-test',
    'j784s4-cbass-stubs-test', 'j784s4-navss-alias-test',
    'j784s4-pvu-test', 'j784s4-secproxy-holes-strict-test',
    'j784s4-single-cases-test',
    'j784s4-modss-fwl2-test',
    'j784s4-fwl-rest-test',
    'j784s4-msmc-tog-doc-behav-test', 'j784s4-msmc-busy-test',
    'j784s4-cbass-mcu-wbfw-test',
    'j784s4-trm-8.3-pvu-chain-test',
    'j784s4-udmass-fwl-test', 'j784s4-memmap-behav-test',
    'j784s4-modss-fwl-test',
    'j784s4-cbass-hc2-test', 'j784s4-cbass-hc2-regcap-test',
    'j784s4-cbass-rc-qos-mmcsd1-test',
    'j784s4-cbass-hc2-qos-mmcsd0-test',
    'j784s4-cbass-isc-test', 'j784s4-cbass-sub-err-test',
    'j784s4-vpac-scrp-test',
    'j784s4-mcspi-prog-doc-behav-test',
    'j784s4-cbass-wbfw-test',
    'j784s4-cbass-wbfw-main-test',
    'j784s4-cbass-ac-qos-regcap-test',
    'j784s4-cbass-ac-qos-ldc-test',
    'j784s4-r5-qos-test',
    'ti-mcspi-test', 'j784s4-mcspi-regs-test', 'j784s4-mcspi-func-test',
    'j784s4-mcspi-target-test', 'j784s4-mcspi-timing-test',
    'j784s4-mcspi-mcan-clkstop-test', 'j784s4-uart-i2c-mcan-clkstop-test',
    'j784s4-model-trm-mcan-test',
    'j784s4-mcspi-dma-test', 'j784s4-mcspi-behav-test',
    'j784s4-mcspi-doc-behav-test',
    'j784s4-mcspi-t2-test',
    'j784s4-mcspi-t3-test',
    'ti-k3-uart-test', 'j784s4-uart-regs-test',
    'j784s4-uart-func-test', 'j784s4-uart-behav-test', 'j784s4-uart-irda-test',
    'ti-k3-gpio-test', 'j784s4-gpio-test',
    'j784s4-uart-doc-behav-test',
    'j784s4-uart-t4-test',
    'j784s4-io-behav-test',
    'j784s4-intro-behav-test',
    'j784s4-trm-1.2-gtc-test',
    'j784s4-gpio-behav-test',
    'j784s4-eccaggr-inj-test',
    'j784s4-mmcsd-prog-behav-test',
    'j784s4-mmcsd-t4-test',
    'j784s4-gpio-doc-behav-test',
    'j784s4-periph-t3-behav-test',
    'j784s4-gpio-gate-test',
    'j784s4-lbist-reset-test',
    'j784s4-lbist-sig-test',
    'ti-mcan-test',
    'j784s4-mcan-regs-test', 'j784s4-mcan-func-test', 'j784s4-mcan-ecc-test',
    'j784s4-mcan-dma-test', 'j784s4-mcan-behav-test', 'j784s4-mcan-rxtx-test', 'j784s4-mcan-pwr-test',
    'j784s4-mcan-todo-test',
    'j784s4-eqep-test',
    'j784s4-mcan-mraf-test',
    'j784s4-mcan-testtx-test',
    'j784s4-mcan-fdts-test',
    'j784s4-mcan-t2a-test',
    'j784s4-modss-lpsc-test',
    'can-host-chardev-test', 'j784s4-can-trcv-test', 'j784s4-gpio-fan-test', 'j784s4-esm-test', 'j784s4-mainrst-test',
    'j784s4-gic-err-esm-test', 'j784s4-gic-behav-test', 'j784s4-gic-ppisr-test', 'j784s4-r5f-doc-behav-test',
    'j784s4-a72ss-doc-behav-test',
    'j784s4-a72-dbgauth-test',
    'j784s4-cbass-err-cacheable-test',
    'j784s4-secproxy-target-test',
    'j784s4-clkloss-test', 'j784s4-hfosc1-test', 'j784s4-pll-lockloss-test', 'j784s4-psc-reset-behav-test',
    'j784s4-trm-5.3-reset-test',
    'j784s4-trm-6.1-compute-cluster-test',
    'j784s4-safety-behav-test', 'j784s4-esm-ecc-doc-behav-test', 'j784s4-csi-rx-behav-test',
    'j784s4-esm-t3-doc-behav-test',
    'j784s4-esm-t2-doc-behav-test',
    'j784s4-bist-doc-behav-test',
    'j784s4-eccaggr-t2-behav-test',
    'j784s4-spinlock-lpsc-test',
    'j784s4-udmass-lpsc-test',
    'j784s4-uart-lpsc-test',
    'j784s4-adc-lpsc-test',
    'j784s4-wkup-lpsc-test',
    'j784s4-power-behav-test',
    'j784s4-esm-split-doc-behav-test',
    'j784s4-dphy-rx-behav-test',
    'j784s4-dcc-doc-behav-test',
    'j784s4-r5f-vim-doc-behav-test',
    'j784s4-vtm-test', 'j784s4-mhdp-test', 'j784s4-edp-test', 'j784s4-safety-test', 'j784s4-periph-ecc-test', 'j784s4-navss-ecc-test', 'j784s4-mmcsd-regs-test', 'j784s4-pok-test',
    'j784s4-i2c-regs-test', 'j784s4-i2c-xfer-test', 'j784s4-i2c-target-test', 'j784s4-i2c-al-test', 'j784s4-i2c-wake-test', 'j784s4-usb-test',
    'j784s4-navss0-msram-ecc-test',
    'j784s4-secproxy-regs-test', 'j784s4-proxy-alias-test',
    'j784s4-secproxy-tisci-gaps-test',
    'j784s4-secproxy-cases-test',
    'j784s4-proxy-doc-behav-test',
    'j784s4-navss-doc-behav-test',
    'j784s4-mcu-ring-msram-test',
    'j784s4-navss-t3-behav-test',
    'j784s4-psil-doc-behav-test',
    'j784s4-ringacc-doc-behav-test',
    'j784s4-navss-t2-behav-test',
    'j784s4-trm-1.1.3-proxy-test',
    'j784s4-r5fss-t2c-doc-test',
    'j784s4-dmpac-foco-test', 'j784s4-sa2ul-test', 'ti-sa2ul-test',
    'ti-sa2ul-hash-test', 'j784s4-vpac-ecc-test', 'j784s4-fwl-tisci-test',
    'j784s4-clec-ipc-behav-test', 'j784s4-clec-ext-behav-test',
    'j784s4-diag-doc-behav-test',
    'j784s4-periph-t2-behav-test',
    'j784s4-mcrc-t2-behav-test',
    'j784s4-i2c-behav-test', 'j784s4-adc-behav-test',
    'j784s4-trm-12.1.3-i2c-target-test',
    'j784s4-mmcsd-doc-behav-test',
    'j784s4-mmcsd-t2a-behav-test',
    'j784s4-mmcsd-powercycle-test',
    'j784s4-offscope-pcr-behav-test',
    'j784s4-trm-5.5-integration-a-test',
    'j784s4-ufs-test', 'j784s4-bolt-psc-test', 'j784s4-dmpac-hts-test', 'j784s4-elm-gpmc-test',
    'j784s4-pbist-test', 'j784s4-cc-pbist-test', 'j784s4-cc-cfg-test', 'j784s4-cc-cfgwrap-test', 'j784s4-cc-ecc-aggr-test', 'j784s4-pll-ss-test', 'j784s4-pll-rules-test', 'j784s4-pll-bcfg-test', 'j784s4-clk-efuse-behav-test', 'ti-k3-cpsw-ports-test', 'j784s4-hbmc-test',
    'j784s4-gpmc-test',
    'j784s4-cpsw-doc-behav-test',
    'j784s4-cpsw0-ptp-test',
    'j784s4-cpsw2g-rows-test',
    'ti-k3-cpsw2g-host-test', 'ti-k3-cpsw2g-cases-test', 'ti-k3-cpsw-host-test', 'j784s4-memif-close-test',
    'j784s4-cpsw0-host-test', 'j784s4-cpts-comp-test',
    'ti-k3-cpsw9g-fc-test', 'ti-k3-cpsw9g-pfc-rules-test', 'ti-k3-cpsw9g-regs-test', 'ti-k3-cpsw-regs-test',
    'j784s4-cpsw2g-behav-test'] + qtests_indep : []) + \
  qtests_cxl +                                                                                  \
  ['arm-cpu-features',
   'numa-test',
   'boot-serial-test',
   'migration-test']

qtests_s390x = \
  (slirp.found() ? ['pxe-test'] : []) + \
  qtests_filter + \
  ['boot-serial-test',
   'drive_del-test',
   'device-plug-test',
   'virtio-ccw-test',
   'cpu-plug-test',
   'migration-test']

qtests_riscv32 = \
  (config_all_devices.has_key('CONFIG_SIFIVE_E_AON') ? ['sifive-e-aon-watchdog-test'] : [])

qtests_riscv64 = ['riscv-csr-test'] + \
  (unpack_edk2_blobs ? ['bios-tables-test'] : []) + \
  (config_all_devices.has_key('CONFIG_IOMMU_TESTDEV') and
   config_all_devices.has_key('CONFIG_RISCV_IOMMU') ?
   ['iommu-riscv-test'] : []) + \
  (config_all_devices.has_key('CONFIG_K230') ?
   ['k230-ddr-test', 'k230-wdt-test', 'k230-gsdma-test', 'k230-decomp-gzip-test'] : []) + \
   ['milkv-duo-test']

qtests_hexagon = ['boot-serial-test', 'hexagon-config-test', 'l2vic-test',
                  'qcom-dsp-test',
                  'qct-qtimer-test']

qos_test_ss = ss.source_set()
qos_test_ss.add(
  'ac97-test.c',
  'adc128d818-test.c',
  'adm1272-test.c',
  'adm1266-test.c',
  'ds1338-test.c',
  'e1000-test.c',
  'eepro100-test.c',
  'es1370-test.c',
  'lsm303dlhc-mag-test.c',
  'isl_pmbus_vr-test.c',
  'max34451-test.c',
  'megasas-test.c',
  'ne2000-test.c',
  'tulip-test.c',
  'nvme-test.c',
  'pca9545-test.c',
  'pca9552-test.c',
  'pca9554-test.c',
  'pca9555-test.c',
  'pci-test.c',
  'pcnet-test.c',
  'rs5c372-test.c',
  'sdhci-test.c',
  'spapr-phb-test.c',
  'tmp105-test.c',
  'emc141x-test.c',
  'usb-hcd-ohci-test.c',
  'virtio-test.c',
  'virtio-blk-test.c',
  'virtio-net-test.c',
  'virtio-rng-test.c',
  'virtio-scsi-test.c',
  'virtio-iommu-test.c',
  'vmxnet3-test.c',
  'igb-test.c',
  'ufs-test.c',
  'riscv-iommu-test.c',
)

if config_all_devices.has_key('CONFIG_VIRTIO_SERIAL')
  qos_test_ss.add(files('virtio-serial-test.c'))
endif
if config_all_devices.has_key('CONFIG_IP_OCTAL_232')
  qos_test_ss.add(files('ipoctal232-test.c'))
endif

if host_os != 'windows'
  qos_test_ss.add(files('e1000e-test.c'))
endif
if have_virtfs
  qos_test_ss.add(files('virtio-9p-test.c'))
  qos_test_ss.add(files('virtio-9p-race-test.c'))
endif
if have_vhost_user
  qos_test_ss.add(files('vhost-user-test.c'))
endif
if have_tools and have_vhost_user_blk_server
  qos_test_ss.add(files('vhost-user-blk-test.c'))
endif

tpmemu_files = ['tpm-emu.c', 'tpm-util.c', 'tpm-tests.c']

test_migration_files = [files(
  'migration/bootfile.c',
  'migration/framework.c',
  'migration/migration-qmp.c',
  'migration/migration-util.c',
  'migration/compression-tests.c',
  'migration/cpr-tests.c',
  'migration/file-tests.c',
  'migration/misc-tests.c',
  'migration/precopy-tests.c',
  'migration/postcopy-tests.c',
)]

migration_tls_files = []
if gnutls.found()
  migration_tls_files = [files('migration/tls-tests.c',
                               '../unit/crypto-tls-psk-helpers.c'), gnutls]

  if tasn1.found()
    migration_tls_files += [files('../unit/crypto-tls-x509-helpers.c'), tasn1]
  endif
endif

migration_colo_files = []
if get_option('replication').allowed()
  migration_colo_files = [files('migration/colo-tests.c')]
endif

qtests = {
  'aspeed-acry-test': [files('aspeed-acry-test.c'),
                       crypto],
  'aspeed_hace-test': [files('aspeed-hace-utils.c', 'aspeed_hace-test.c'),
                       crypto],
  'aspeed-sbc-test': [files('aspeed-sbc-test.c'), crypto],
  'aspeed_smc-test': files('aspeed-smc-utils.c', 'aspeed_smc-test.c'),
  'ast2700-hace-test': [files('aspeed-hace-utils.c', 'ast2700-hace-test.c'),
                        crypto],
  'ast2700-smc-test': files('aspeed-smc-utils.c', 'ast2700-smc-test.c'),
  'bios-tables-test': [io, 'boot-sector.c', 'acpi-utils.c', 'tpm-emu.c'],
  'cdrom-test': files('boot-sector.c'),
  'dbus-vmstate-test': files('migration/migration-qmp.c',
                             'migration/migration-util.c') + dbus_vmstate1 +
                       [gio],
  'erst-test': files('erst-test.c'),
  'ivshmem-test': [rt, '../../contrib/ivshmem-server/ivshmem-server.c'],
  'migration-test': test_migration_files + migration_tls_files + migration_colo_files,
  'pxe-test': files('boot-sector.c'),
  'pnv-xive2-test': files('pnv-xive2-common.c', 'pnv-xive2-flush-sync.c',
                          'pnv-xive2-nvpg_bar.c'),
  'qos-test': [chardev, io, qos_test_ss.apply({}).sources()],
  'tpm-crb-swtpm-test': [io, tpmemu_files],
  'tpm-crb-test': [io, tpmemu_files],
  'tpm-tis-swtpm-test': [io, tpmemu_files, 'tpm-tis-util.c'],
  'tpm-tis-test': [io, tpmemu_files, 'tpm-tis-util.c'],
  'tpm-tis-i2c-test': [io, tpmemu_files, 'tpm-tis-i2c-util.c', 'qtest_aspeed.c'],
  'tpm-tis-i2c-swtpm-test': [io, tpmemu_files, 'tpm-tis-i2c-util.c', 'qtest_aspeed.c'],
  'tpm-tis-device-swtpm-test': [io, tpmemu_files, 'tpm-tis-util.c'],
  'tpm-tis-device-test': [io, tpmemu_files, 'tpm-tis-util.c'],
  'virtio-net-failover': test_migration_files,
  'vmgenid-test': files('boot-sector.c', 'acpi-utils.c'),
  'netdev-socket': files('netdev-socket.c', '../unit/socket-helpers.c'),
}

if vnc.found()
  gvnc = dependency('gvnc-1.0', method: 'pkg-config', required: false)
  if gvnc.found()
    qtests += {'vnc-display-test': [gvnc, keymap_targets]}
    qtests_generic += [ 'vnc-display-test' ]
    if have_qemu_vnc and dbus_display and config_all_devices.has_key('CONFIG_VGA')
      dbus_vnc_test_deps = [dbus_display1, qemu_vnc1, gio, gvnc, keymap_targets]
      if gnutls.found() and tasn1.found()
        dbus_vnc_test_deps += [files('../unit/crypto-tls-x509-helpers.c'),
                               gnutls, tasn1]
      endif
      qtests += {'dbus-vnc-test': dbus_vnc_test_deps}
      qtests_x86_64 += ['dbus-vnc-test']
    endif
  endif
endif

if dbus_display
  qtests += {'dbus-display-test': [dbus_display1, gio]}
endif

# The small FIT that the j784s4 boot-path qtests load with tispl= is built
# here from its device tree source (tests/data/j784s4/tispl-mini.dts); the
# qtests read it as tests/qtest/tispl-mini.itb, relative to the build
# directory. Without dtc the qtests below are skipped; the evm and vmstate
# qtests skip only their one case that uses it.
j784s4_tispl_qtests = ['j784s4-boot-test', 'j784s4-r5fss0-mem-cbass-test',
                       'j784s4-vbusp-safeg-test', 'j784s4-dmsc-cores-test',
                       'j784s4-dmsc-psc-test', 'j784s4-dmsc-queue-test',
                       'j784s4-fw-memmap-behav-test', 'j784s4-pulsar1-cbass-test',
                       'j784s4-r5-qos-test', 'j784s4-r5cores-test']
qtest_data_deps = {}
dtc_prog = find_program('dtc', required: false)
if dtc_prog.found()
  j784s4_tispl_mini = custom_target('tispl-mini.itb',
    input: files('../data/j784s4/tispl-mini.dts'),
    output: 'tispl-mini.itb',
    command: [dtc_prog, '-I', 'dts', '-O', 'dtb', '-o', '@OUTPUT@', '@INPUT@'])
  foreach t : j784s4_tispl_qtests + ['j784s4-evm-test', 'j784s4-vmstate-test']
    qtest_data_deps += {t: [j784s4_tispl_mini]}
  endforeach
else
  message('dtc not found: the j784s4 qtests that need tispl-mini.itb are skipped')
endif

qtest_executables = {}
foreach dir : target_dirs
  if not dir.endswith('-softmmu')
    continue
  endif

  target_base = dir.split('-')[0]
  qtest_emulator = emulators['qemu-system-' + target_base]
  target_qtests = get_variable('qtests_' + target_base, []) + qtests_generic
  has_kvm = ('CONFIG_KVM' in config_all_accel and host_os == 'linux'
             and cpu == target_base and fs.exists('/dev/kvm'))

  test_deps = roms
  # TI K3 boot certificate vectors (tests/data/ti-k3-cert/meson.build)
  if target_base == 'aarch64'
    test_deps += ti_k3_cert_vectors
  endif
  qtest_env = environment()
  if have_tools
    qtest_env.set('QTEST_QEMU_IMG', './qemu-img')
    test_deps += [qemu_img]
  endif
  qtest_env.set('G_TEST_DBUS_DAEMON', meson.project_source_root() / 'tests/dbus-daemon.sh')
  qtest_env.set('QTEST_QEMU_BINARY', './qemu-system-' + target_base)
  if have_tools and have_vhost_user_blk_server
    qtest_env.set('QTEST_QEMU_STORAGE_DAEMON_BINARY', './storage-daemon/qemu-storage-daemon')
    test_deps += [qsd]
  endif
  if have_qemu_vnc
    qtest_env.set('QTEST_QEMU_VNC_BINARY', './tools/qemu-vnc/qemu-vnc')
    test_deps += [qemu_vnc]
  endif

  qtest_env.set('PYTHON', python.full_path())

  foreach test : target_qtests
    # Executables are shared across targets, declare them only the first time we
    # encounter them
    if not qtest_executables.has_key(test)
      # the independent tests live in indep/
      src = [(test in qtests_indep ? 'indep/' : '') + test + '.c']
      deps = [qemuutil, qos]
      if test in qtests
        # use a sourceset to quickly separate sources and deps
        test_ss = ss.source_set()
        test_ss.add(qtests[test])
        src += test_ss.all_sources()
        deps += test_ss.all_dependencies()
      endif
      qtest_executables += {
        test: executable(test, src, dependencies: deps)
      }
    endif

    test_args = ['--tap', '-k']

    if test == 'migration-test' and has_kvm
      test_args += ['--full']
    endif

    if not dtc_prog.found() and test in j784s4_tispl_qtests
      test('qtest-@0@/@1@'.format(target_base, test), python,
           args: ['-c', 'print("1..0 # SKIP tispl-mini.itb not built: dtc not found")'],
           protocol: 'tap',
           suite: ['qtest', 'qtest-' + target_base])
      continue
    endif

    test('qtest-@0@/@1@'.format(target_base, test),
         qtest_executables[test],
         depends: [test_deps, qtest_emulator, emulator_modules,
                   qtest_data_deps.get(test, [])],
         env: qtest_env,
         args: test_args,
         protocol: 'tap',
         timeout: slow_qtests.get(test, ti_qtest_timeouts.get(test, 60)),
         priority: slow_qtests.get(test, ti_qtest_timeouts.get(test, 60)),
         suite: ['qtest', 'qtest-' + target_base] +
                (slow_qtests.has_key(test) ? ['slow'] : []))

    # The strict run of an independent test (indep-strict.py): the same
    # binary and expectations, every g_test_incomplete (a disagreement with
    # TI's documents, OK in the suite above) counted as a failure, per case.
    # Run it with --suite qtest-strict or --suite strict-<area> (board, uart,
    # gpio, gic, ...); the suite thorough keeps it out of the default runs.
    if test in qtests_indep
      test('qtest-@0@/@1@-strict'.format(target_base, test),
           python,
           args: [files('indep-strict.py'), qtest_executables[test], test_args],
           depends: [test_deps, qtest_emulator, emulator_modules,
                     qtest_executables[test]],
           env: qtest_env,
           protocol: 'exitcode',
           timeout: ti_qtest_timeouts.get(test, 60) * 2,
           priority: ti_qtest_timeouts.get(test, 60),
           suite: ['qtest-strict', 'strict-' + test.split('-indep')[0],
                   'thorough'])
    endif
  endforeach
endforeach
