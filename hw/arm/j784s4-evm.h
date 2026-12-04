/*
 * TI J784S4 EVM machine and its board variants: the machine state, local
 * to hw/arm (j784s4-evm.c, j784s4-am69-sk.c, j784s4-aquila-am69*.c,
 * j784s4-j742s2-evm.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * j784s4-evm is TI's J784S4XEVM (hw/arm/j784s4-evm.c); am69-sk is a child
 * type for TI's SK-AM69; aquila-am69-dev and aquila-am69-clover for the
 * Toradex Aquila AM69 SoM on its two carriers (an abstract aquila-am69
 * between); j742s2-evm for TI's J742S2 EVM, the reduced die. Any other J784S4 board is j784s4-evm described by
 * configuration: its machine properties (console-uart, bare-kernel,
 * uboot-ram-size, ospiN-flash, ospiN-csM-flash, cpsw*-port*-*,
 * cpsw9g-switch-port, cpsw9g-switch, gmsl,
 * mcan-*-trcv, wake-pads, ...), -global and -device lines, gpio-wire
 * devices for its pins (hw/core/gpio-wire.c), all of which a
 * -readconfig file can hold.
 */

#ifndef HW_ARM_J784S4_EVM_H
#define HW_ARM_J784S4_EVM_H

#include "hw/misc/tps6594.h"
#include "hw/core/boards.h"
#include "hw/arm/boot.h"
#include "hw/arm/ti-j784s4.h"

/* ddr-layout= banks, at most */
#define J784S4_EVM_DDR_BANKS 4

typedef struct J784S4EvmMachineState {
    MachineState parent_obj;
    TIJ784S4State soc;
    MemoryRegion ddr[J784S4_EVM_DDR_BANKS];
    uint64_t ddr_base[J784S4_EVM_DDR_BANKS];
    uint64_t ddr_size[J784S4_EVM_DDR_BANKS];
    int ddr_banks;
    char *ddr_layout;           /* ddr-layout=, BASE:SIZE[+BASE:SIZE...] */
    struct arm_boot_info bootinfo;
    char *ospi_flash[TI_J784S4_OSPI_NUM];
    /* ospi<i>-cs<n>-flash=: the flash on chip select n (1-3), NULL none */
    char *ospi_cs_flash[TI_J784S4_OSPI_NUM][3];
    /* MCAN buses, handed to the SoC after its instance init */
    CanBusState *mcan_bus[TI_J784S4_MCAN_NUM];
    char *dtbo;                 /* overlay files, colon-separated */
    char *tispl;                /* TI's tispl.bin: the firmware path */
    char *bootmode;             /* boot pins, j784s4_evm_bootmodes[] */
    uint32_t mcu_bootmode;      /* mcu-bootmode=: MCU_BOOTMODE pins 9:0 */
    uint32_t main_bootmode;     /* main-bootmode=: BOOTMODE pins 7:0 */
    bool mcu_bootmode_set, main_bootmode_set;
    bool mcu_r5f;               /* MCU R5FSS0 core 0 */
    OnOffAuto ctrlmmr_lock;     /* CTRL_MMR kick protection (on/off/auto) */
    OnOffAuto offscope_alarm;   /* out-of-scope alarm (auto: the SoC's) */
    int psc_gate;               /* J784S4PscGateMode: MMIO gated on LPSCs */
    OnOffAuto pad_electrical;   /* PADCONFIG TX_DIS and pulls (on/off/auto) */
    char *r5f;                  /* none, mcu0 (= mcu-r5f=on) or all */
    uint32_t r5f_num;           /* R5 CPUs: 0, 1 or 8 */
    char *r5_lockstep;          /* lockstep-capable clusters (eFuse) */
    char *tiboot3;              /* TI's tiboot3.bin: the R5 boot path */
    /*
     * i2c-boot-eeprom=<file>: a 64 KiB EEPROM on MCU_I2C0 at
     * i2c-boot-eeprom-addr (0x50 or 0x51) holding the file, the medium
     * of I2C boot (TRM SPRUJ52E 4.3.10, 4.6.1).
     */
    char *i2c_boot_eeprom;
    uint8_t i2c_boot_eeprom_addr;
    uint32_t r5f_entry;
    /*
     * R5F clusters the ROM starts split (bit 0 MCU R5FSS0): Boot Info
     * core_opts bit 1 (TRM SPRUJ52E Table 4-77), No-boot/Dev-boot
     * BOOTMODE[6] (Table 4-12); handed to the DMSC.
     */
    uint32_t rom_r5_split;
    /*
     * OSPI, QSPI, SPI and xSPI boot (TRM SPRUJ52E 4.3.5-4.3.8): the
     * MCU_OSPI controller set-ups the ROM read its images through, in
     * order (the primary's, then the backup's), rom_spi_n of them; made
     * again at each system reset (the ROM runs again, rom_ospi_again).
     */
    struct {
        int port, cs;
        uint32_t config;        /* CONFIG MSTR_BAUD_DIV, CPOL/CPHA, DTR */
        uint32_t rd_instr;      /* DEV_INSTR_RD_CONFIG */
        uint32_t addr_bytes;    /* DEV_SIZE_CONFIG NUM_ADDR_BYTES */
    } rom_spi[2];
    int rom_spi_n;
    bool rom_ospi_again;
    /*
     * UART boot (TRM SPRUJ52E 4.6.9): the ROM stand-in's XMODEM-CRC
     * receiver on MCU_UART0 or WKUP_UART0 (base), run by a timer from
     * each reset (j784s4_evm_rom_uart_poll()); img is the image received
     * so far (NULL: the pins name no UART boot), frame the frame under
     * way, errors the errors since the last good frame.
     */
    struct {
        hwaddr base;
        uint8_t state;
        uint8_t blk;            /* the block number expected next */
        uint8_t max_errors;
        unsigned errors;
        unsigned flen, need;    /* bytes of the frame in, its length */
        uint8_t frame[1029];    /* STX, block, ~block, 1024 data, CRC */
        int64_t ack_ns, char_ns;
        int64_t deadline;       /* a ping or answer unanswered till then */
        int64_t last_rx;
        QEMUTimer *timer;
        GByteArray *img;
    } rom_uart;
    /*
     * Ethernet boot (TRM SPRUJ52E 4.6.6): the ROM stand-in's BOOTP and
     * TFTP client on MCU_CPSW0 port 1, run by a timer and the port's
     * received frames from each reset (j784s4_evm_rom_eth_poll()); img
     * is the image received so far (NULL: the pins name no Ethernet
     * boot), table the boot parameter table it runs from, last the last
     * frame sent (sent again on a timeout).
     */
    struct {
        int state;
        const char *mode;
        int retries;
        int64_t deadline;
        uint8_t table[0x200];
        uint8_t mac[6], server_mac[6];
        uint32_t ip, server_ip;
        uint16_t ip_id, tid, blk;
        char file[129];
        uint8_t last[600];
        size_t last_len;
        QEMUTimer *timer;
        GByteArray *img;
    } rom_eth;
    /*
     * The ROM ran (tiboot3= and pins that boot): it sets the pads of the
     * primary boot mode's interface (TRM SPRUJ52E 4.3.4-4.3.17) after
     * each system reset, j784s4_evm_rom_pads().
     */
    bool rom_pads;
    /*
     * tiboot3=medium: the ROM booted the backup mode (TRM SPRUJ52E 4.1.2,
     * 4.2.3): its pads are set after the primary's at each reset.
     */
    bool rom_backup_booted;
    /*
     * Secure boot: device-type (TI_DMSC_DEV_TYPE_*), the
     * OTP stand-ins smpkh (hex), smpkh-format spki, swrev-sbl and
     * swrev-sysfw, and what a refused tiboot3 does (rom-fail=exit).
     */
    uint8_t device_type;
    char *smpkh;
    /*
     * eFuses: efuse= register pairs (machine keys among them
     * set the properties below or above), ext-otp (hex), swrev-brdcfg,
     * keycnt and keyrev (UINT32_MAX: the DMSC's default from the device
     * type).
     */
    char *efuse;
    char *ext_otp;
    uint32_t swrev_brdcfg;
    uint32_t keycnt;
    uint32_t keyrev;
    bool smpkh_spki;
    /* bmpkh, smek, bmek, kek, soc-uid (hex; ti_j784s4_sec_fuse_names[]) */
    char *sec_fuse[TI_J784S4_SEC_FUSE_NUM];
    uint32_t swrev_sbl;
    uint32_t swrev_sysfw;
    bool auth_strict;           /* TI's documented profile only (default) */
    bool rom_fail_exit;
    gchar *tispl_buf;
    GArray *tispl_img;          /* J784S4FitImage */
    /* the cpsw*-port*-* properties: the strings given, parsed values */
    char *phy_str[TI_J784S4_CPSW_NUM][TI_J784S4_CPSW9G_PORTS][10];
    TIJ784S4PhyConf phy[TI_J784S4_CPSW_NUM][TI_J784S4_CPSW9G_PORTS];
    char *board_serial;         /* board ID EEPROM's serial, 4 ASCII chars */
    bool pmic_rtc_running;      /* PMIC-A's RTC runs at reset (rtc-running) */
    bool pmic_esm_unwired;      /* SAFETY_ERRORn pins not on PMIC-A (pmic-esm-pins=off) */
    char *gmsl;                 /* gmsl=<I2C type> at main_i2c0 0x52, or NULL */
    uint8_t *board_eeprom;      /* its initial content, the whole part */
    /*
     * Board variants: set by a child type's instance_init; each
     * skip_evm_* drops the EVM's own part so that a hook can attach the
     * board's instead.
     */
    bool skip_evm_emmc;         /* j784s4_evm_attach_emmc() */
    bool skip_evm_ospi;         /* j784s4_evm_create_ospi_flash() */
    bool skip_evm_phys;         /* j784s4_evm_apply_phys() (cpsw*-port*-*) */
    bool skip_evm_ospi1;        /* only ospi1's flash (am69-sk: none) */
    bool skip_evm_exp2;         /* the TCA6424 at main_i2c0 0x22 */
    /*
     * am69-sk runs j784s4_am69sk_init(). The board ID
     * EEPROM's address, size and BOARD_INFO name, and the wkup_gpio0
     * line PMIC-A's nINT drives, are per board (EVM: 0x50, 32 KiB,
     * "J784S4X-EVM", line 39), set in instance_init.
     */
    bool am69sk;
    uint8_t board_eeprom_addr;
    uint32_t board_eeprom_size;
    const char *board_name;     /* at most 16 chars, NUL-padded */
    uint32_t pmic_nint_line;
    TPS6594State *pmic_a;       /* the low-power modes' PMIC side */
    Notifier pmic_suspend;      /* PMIC-A's time in a PMIC_OFF suspend */
    /*
     * More boards: the SoC variant (TI_J784S4_VARIANT_*,
     * j742s2-evm: J742S2); the GPIO instance (TI_J784S4_GPIO_*) PMIC-A's
     * nINT drives (EVM wkup_gpio0; Aquila main_gpio0); board_eeprom_ti
     * false: the board ID EEPROM is blank (0xff), not TI's records
     * (Toradex keeps its config block in the eMMC); board_init, a child
     * type's hook run after the EVM's I2C targets (its own parts).
     */
    uint8_t soc_variant;
    /*
     * part=: the board's J784S4-family part (j784s4_evm_parts[]: its SoC
     * variant, cuts and JTAG_USER_ID), NULL for the board's set's default
     * (tda4vh88, or xj742s2 on j742s2-evm); on j784s4-evm, j742s2-evm and
     * the AM69 machines.
     */

    char *part;
    uint8_t pmic_nint_gpio;
    bool board_eeprom_ti;
    void (*board_init)(struct J784S4EvmMachineState *s, Error **errp);
    /* run after the SoC's instance init, before the cpsw*-port*-* apply */
    void (*board_soc_defaults)(struct J784S4EvmMachineState *s);
    /* PMIC-A's NVM values that differ from the EVM part's (tps6594 "nvm") */
    const char *pmic_nvm;
    /*
     * Aquila AM69: the SoM's HW_CFG straps on wkup_gpio0 lines 82-86 (bit
     * n = line 82 + n; bits 1:0 the RAM, Toradex's aquila-am69.c), or
     * J784S4_EVM_HW_CFG_NONE / _AUTO; aquila_carrier 0 Development
     * Board, 1 Clover.
     */
    int32_t aquila_hw_cfg;
#define J784S4_EVM_HW_CFG_NONE  (-1)    /* no straps (not an Aquila) */
#define J784S4_EVM_HW_CFG_AUTO  (-2)    /* from -m */
    uint8_t aquila_carrier;
    /*
     * RAM size the board's U-Boot passes to Linux on the tispl= path; less
     * RAM gets a warning (TI's EVM U-Boot: 32 GiB).
     */
    uint64_t uboot_ram_size;
    /*
     * The main UART that takes serial_hd(0), the SoC's console-uart
     * (machine property console-uart): 8 on the EVM (main_uart8).
     */
    uint8_t console_uart;
    /*
     * The UARTs whose CTS* pin the board drives active (machine property
     * uart-cts): bits 0-9 main_uart0-9, bit 10 mcu_uart0, bit 11
     * wkup_uart0. A UART whose CTS* is not wired reads it inactive.
     */
    uint16_t uart_cts;
    /*
     * bare-kernel=on: -kernel without -dtb is allowed, the A72s have no
     * EL3, an ELF or raw image starts at EL2 and QEMU answers PSCI.
     */
    bool bare_kernel;
    /*
     * spl-standin=on|off|auto: each reset leaves the GTC, its clock and
     * (ctrlmmr-lock=auto) the CTRL_MMR partitions' kick locks as TI's R5
     * SPL would (on), or at TI's reset values (off); auto: on
     * when A72 code boots with no R5 SPL (-kernel, tispl=).
     */
    OnOffAuto spl_standin;
    /* main-reset-kernel=restart (default halt), see main_reset_done */
    bool main_reset_restart;
    /* -kernel given and booted by arm_load_kernel() (no tiboot3=, ...) */
    bool kernel_path;
    /* rom_next_seq() before and after arm_load_kernel() (review S1) */
    unsigned kernel_rom_first, kernel_rom_end;
    /* cpsw9g-switch-port: CPSW9G port (1-8) with a ti-cpsw-peer, 0 none */
    uint8_t cpsw9g_switch_port;
    /* cpsw9g-switch: that peer's QOM type, NULL for the only one built */
    char *cpsw9g_switch;
    /* mcan-*-trcv: a transceiver type between each MCAN and its bus */
    char *mcan_trcv[TI_J784S4_MCAN_NUM];
    /* wake-pads: colon list of CTRL_MMR0 PADCONFIG numbers */
    char *wake_pads;
    GPtrArray *wake_pad_devs;
} J784S4EvmMachineState;

#define TYPE_J784S4_EVM_MACHINE MACHINE_TYPE_NAME("j784s4-evm")
OBJECT_DECLARE_SIMPLE_TYPE(J784S4EvmMachineState, J784S4_EVM_MACHINE)

#define TYPE_AM69_SK_MACHINE MACHINE_TYPE_NAME("am69-sk")
#define TYPE_AQUILA_AM69_MACHINE MACHINE_TYPE_NAME("aquila-am69")
#define TYPE_AQUILA_AM69_DEV_MACHINE MACHINE_TYPE_NAME("aquila-am69-dev")
#define TYPE_AQUILA_AM69_CLOVER_MACHINE MACHINE_TYPE_NAME("aquila-am69-clover")
#define TYPE_J742S2_EVM_MACHINE MACHINE_TYPE_NAME("j742s2-evm")

/*
 * The SK-AM69's board hook (hw/arm/j784s4-am69-sk.c), called by
 * j784s4_evm_init() after the EVM's I2C targets: its I/O expanders and
 * the camera I2C mux.
 */
void j784s4_am69sk_init(J784S4EvmMachineState *s, Error **errp);

/*
 * The Aquila AM69 SoM's parts (hw/arm/j784s4-aquila-am69.c), the
 * aquila-am69 types' board_init; the carrier's own parts after them.
 */
void j784s4_aquila_som_init(J784S4EvmMachineState *s, Error **errp);
/* The carriers' blank 24C02 at mcu_i2c0 0x57 (j784s4-aquila-am69-dev.c) */
void j784s4_aquila_carrier_eeprom(J784S4EvmMachineState *s, Error **errp);
/* The carriers' TMP1075 at mcu_i2c0 0x4f (j784s4-aquila-am69-dev.c) */
void j784s4_aquila_carrier_temp(J784S4EvmMachineState *s, Error **errp);

/* The cpsw*-port*-* properties given, over s->soc.cpsw_phy (j784s4-evm.c). */
void j784s4_evm_apply_phys(J784S4EvmMachineState *s);

#endif /* HW_ARM_J784S4_EVM_H */
