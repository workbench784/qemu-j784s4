/*
 * TI J784S4 EVM (J784S4XEVM) machine: TI's Linux on the A72s
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - DDR layout: k3-j784s4-evm.dts in mainline Linux v7.3 (2 GiB at
 *   0x80000000, 30 GiB at 0x8_8000_0000), read as a reference.
 * - Boot flow and memory map: docs/j784s4/soc/boot.md,
 *   docs/j784s4/soc/memory-map.md.
 *
 * What it does
 * ------------
 * The SoC model (hw/arm/ti-j784s4.c) plus DDR, and QEMU's own loader:
 * -kernel, -dtb, -initrd and -append go through arm_load_kernel(), which
 * starts CPU 0 at EL2 with the SMC PSCI conduit (QEMU answers PSCI since
 * the guest starts below EL3; TI's dtb asks for method = "smc") and leaves
 * CPUs 1-7 powered off until PSCI CPU_ON.
 *
 * No device tree is generated: the user gives TI's k3-j784s4-evm.dtb with
 * -dtb. -kernel without -dtb is an error on the EVM (TI's kernel has
 * nothing to boot with) unless bare-kernel=on: a hypervisor image, started
 * at EL2 with no EL3 on the A72s and QEMU's PSCI over SMC.
 *
 * Board configuration: any J784S4 board other than TI's is this machine
 * with properties, -global and -device lines (a -readconfig file holds
 * them all): console-uart=<n> (main UART on serial_hd(0)), bare-kernel,
 * uboot-ram-size, ospi<n>-flash=<m25p80 model>|none,
 * ospi<n>-cs<m>-flash=<m25p80 model>, the cpsw*-port*-*
 * PHYs, cpsw9g-switch-port=<n> (a device implementing ti-cpsw-peer,
 * /machine/cpsw9g-switch, as that port's MAC-to-MAC peer; its type from
 * cpsw9g-switch-type=<type>), gmsl=<type> (an I2C device at main_i2c0 0x52), mcan-{main,mcu}<n>-trcv=tja1043 (a
 * transceiver /machine/mcan-<dom><n>-transceiver between the MCAN and its bus),
 * wake-pads=<N>[:<N>...] (a ti-k3-pad-wake /machine/pad-wake<N> over
 * CTRL_MMR0 PADCONFIG<N>), -global emmc.<prop> (over the EVM's eMMC
 * defaults), -global ti-j784s4.<gpio>-pull-up-lo/-hi, I2C and SPI parts
 * by -device on i2c-bus.<n> (n = the SoC's i2c[] index, wkup_i2c0 = 9) and
 * main_spi<n>, and pins by -device gpio-wire (hw/core/gpio-wire.c).
 *
 * Without -kernel the machine starts with CPU 0 at its reset vector
 * and nothing to run there (useful for qtest and "info mtree" only).
 *
 * Firmware path: -machine j784s4-evm,tispl=<tispl.bin>
 * loads TI's FIT as TI's R5 SPL would (see j784s4_evm_parse_tispl()) and
 * starts CPU 0 at EL3 at TF-A's entry (the A72s' rvbar), CPUs 1-7 off,
 * without arm_load_kernel() and so without QEMU's PSCI. bootmode= sets
 * the DEVSTAT boot pins (default emmc with tispl= or tiboot3=);
 * mcu-bootmode= and main-bootmode= set them raw.
 *
 * RAM: default 2 GiB, up to 32 GiB. The first 2 GiB are at 0x80000000, the
 * rest at 0x8_8000_0000; ddr-layout=BASE:SIZE[+BASE:SIZE...] sets other
 * banks inside the SoC's DDR windows. QEMU's loader replaces the dtb's
 * /memory nodes by one node of the first bank; with more banks the machine
 * rewrites that node's "reg" to all of them (modify_dtb). The loader also adds a
 * /psci node beside TI's /firmware/psci and writes /chosen.
 * Overlays: the machine property dtbo=<file>[:<file>...] applies TI's dtb
 * overlays (e.g. k3-j784s4-evm-quad-port-eth-exp1.dtbo) to the -dtb with
 * libfdt's fdt_overlay_apply(), U-Boot's own code, before the fix-ups
 * below: a direct-boot stand-in for U-Boot's overlay step; on the
 * firmware path U-Boot applies its name_overlays itself. Any error is
 * fatal, with libfdt's message.
 *
 * Ethernet: -nic options bind in a fixed order (hw/arm/ti-j784s4.c): the
 * first MCU_CPSW0 port 1 (eth0 in TI's dtb), the second main CPSW1 port 1,
 * the third to tenth CPSW9G ports 1-8. The machine writes main CPSW1's
 * MAC as "local-mac-address" into /bus@100000/ethernet@c200000/
 * ethernet-ports/port@1 (TI's dtb has no MAC source for it), and each
 * CPSW9G port's into its port@N when that node exists and is enabled (TI's
 * overlays give them mac-address 00:00:00:00:00:00, which Linux skips).
 *
 * OSPI flashes, on chip select 0 of each controller: ospi0 an S28HS512T
 * (at 1S-1S-1S, see hw/block/m25p80.c), ospi1 an mt25qu512a for the EVM's
 * MT25QU512A (the same JEDEC ID 0x20bb20); the models can be changed with
 * the machine properties ospi0-flash and ospi1-flash (m25p80 types). Their
 * contents come from -drive if=mtd,index=0 (ospi0) and index=1 (ospi1),
 * raw images of exactly the flash size (64 MiB); without one a flash is
 * blank (0xff) and nothing is kept.
 * More flashes on the other chip selects (TRM SPRUJ52E 12.3.2.1.1: OSPI0
 * has four, OSPI1 two; 1.2.39: up to 4 devices): ospi0-cs1-flash,
 * ospi0-cs2-flash, ospi0-cs3-flash and ospi1-cs1-flash (m25p80 types,
 * none by default, as on TI's boards), backed by -drive if=mtd with
 * index 2, 3, 4 (ospi0 CS1-3) and 5 (ospi1 CS1).
 *
 * eMMC: -drive if=sd,index=0 becomes QEMU's emmc on main_sdhci0: eMMC 5.1
 * with DDR52, HS200 and HS400, 4 MiB boot partitions and no RPMB
 * (j784s4_evm_attach_emmc()).
 *
 * SD card: -drive if=sd,index=1 becomes QEMU's sd-card on main_sdhci1, the
 * micro SD slot (j784s4_evm_attach_sd()); without it the slot is empty.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qemu/host-utils.h"
#include "qemu/log.h"
#include "qemu/bswap.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "trace.h"
#include "hw/arm/boot.h"
#include "hw/arm/ti-j784s4.h"
#include "hw/i2c/ti_k3_i2c.h"
#include "hw/block/flash.h"
#include "hw/gpio/tca6424.h"
#include "hw/gpio/tca6416.h"
#include "hw/misc/tps6594.h"
#include "hw/misc/tps6287x.h"
#include "hw/nvram/eeprom_at24c.h"
#include "hw/net/ti-k3-cpsw.h"
#include "hw/net/generic-phy.h"
#include "qapi/util.h"
#include "qapi/visitor.h"
#include "qapi/qapi-visit-common.h"
#include "qapi/qapi-type-infos-common.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qemu/cutils.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "qemu/aio.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/core/qdev-properties.h"
#include "hw/sd/sd.h"
#include "hw/watchdog/ti-k3-rti.h"
#include "qom/compat-properties.h"
#include "hw/ssi/ssi.h"
#include "hw/ssi/gpio-spi.h"
#include "system/address-spaces.h"
#include "system/block-backend.h"
#include "system/blockdev.h"
#include "system/device_tree.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "hw/misc/ti-k3-cert.h"
#include "hw/net/ti-cpsw-peer.h"
#include "hw/net/can/tja1043.h"
#include "target/arm/internals.h"
#include <libfdt.h>
#include "j784s4-evm.h"

/* CTRL_MMR0 PADCONFIG0; PADCONFIG<n> is 4 * n above it */
#define J784S4_PADCONFIG0       0x0011c000
#define J784S4_PADCONFIG_NUM    256
/* WKUP_CTRL_MMR0 WKUP_PADCONFIG0-100 (register workbook sheet 76) */
#define J784S4_WKUP_PADCONFIG0  0x4301c000
#define J784S4_WKUP_PADCONFIG_NUM 101

/*
 * The EVM's eMMC on main_sdhci0, from -drive if=sd,index=0: QEMU's emmc
 * with two 4 MiB boot partitions and no RPMB (the EVM's real part and its
 * sizes are not known). The image file is [boot0][boot1][user area]; the
 * user area is the rest of the file (a power of 2 up to 2 GiB, a multiple
 * of 512 above). Without the drive there is no card.
 */
/* HW-VERIFY(board): the EVM's (and the SK-AM69's) eMMC on main_sdhci0 is QEMU's generic emmc with two 4 MiB boot partitions (BOOT_SIZE_MULT 32), no RPMB partition, QEMU's default CID and QEMU's EXT_CSD but for the revision and card type (below); TI: not established in this pass (the model's comment says the EVM's real part and its sizes are not known; TI's EVM user guide SPRUJ62 and schematic are not held and the device tree names no part); check: under Linux on the board read /sys/block/mmcblk0boot0/size (8192 sectors if the model is right), look for /dev/mmcblk0rpmb (absent if right), read /sys/block/mmcblk0/device/manfid, oemid, name and rev, and run mmc extcsd read /dev/mmcblk0 for BOOT_SIZE_MULT [226], RPMB_SIZE_MULT [168], EXT_CSD_REV [192] and DEVICE_TYPE [196]; the values read can be given to the model with -global emmc.<prop> */
#define J784S4_EVM_EMMC_BOOT_PART_SIZE  (4 * MiB)
/* EXT_CSD[179]: BOOT_ACK (bit 6), BOOT_PARTITION_ENABLE 1 = boot0 (5:3) */
#define J784S4_EVM_EMMC_BOOT_CONFIG     0x48

static void j784s4_evm_attach_emmc(J784S4EvmMachineState *s)
{
    DriveInfo *dinfo = drive_get(IF_SD, 0, 0);
    DeviceState *card;

    if (!dinfo) {
        return;
    }
    card = qdev_new(TYPE_EMMC);
    qdev_prop_set_uint64(card, "boot-partition-size",
                         J784S4_EVM_EMMC_BOOT_PART_SIZE);
    /* MMCSD0 offers 1.8 V only: the card must report OCR bit 7 */
    qdev_prop_set_bit(card, "dual-voltage", true);
    /*
     * An eMMC 5.1 part with the modes MMCSD0 and TI's EVM dtb offer
     * (mmc-ddr-1_8v, mmc-hs200-1_8v, mmc-hs400-1_8v; TRM 12.3.6 MMCSD0
     * "eMMC 5.1", HS400 in its capabilities): EXT_CSD_REV 8 and CARD_TYPE
     * 57h (HS26/HS52, DDR52 1.8 V, HS200 1.8 V, HS400 1.8 V), so TI's
     * Linux, U-Boot and PDK run the card in HS400 as their dtb and
     * configs ask (CONFIG_MMC_HS400_SUPPORT, SPL too). QEMU's default
     * (rev 5, card type 03h) left it at 52 MHz high speed.
     * HW-VERIFY(board): the EVM's eMMC is eMMC 5.1 and offers HS26/HS52,
     * DDR52 1.8 V, HS200 1.8 V and HS400 1.8 V (EXT_CSD_REV 8, DEVICE_TYPE
     * 57h), no Enhanced Strobe; TI: the part is not named in what we hold
     * (TI's dtb asks for DDR52, HS200 and HS400 at 1.8 V, the TRM gives
     * MMCSD0 as eMMC 5.1); check: Linux on the EVM: `mmc extcsd read
     * /dev/mmcblk0` (EXT_CSD_REV [192], DEVICE_TYPE [196], STROBE_SUPPORT
     * [184], DRIVER_STRENGTH [197]) and /sys/kernel/debug/mmc0/ios
     * "timing spec: 10 (mmc HS400)"
     */
    qdev_prop_set_uint8(card, "ext-csd-rev", 8);
    qdev_prop_set_uint8(card, "card-type", 0x57);
    if (s->tispl || s->tiboot3) {
        /*
         * The firmware paths: EXT_CSD PARTITION_CONFIG as TI's eMMC boot
         * guide leaves it ("mmc partconf 0 1 1 1": BOOT_ACK 1, boot from
         * boot0), with PARTITION_ACCESS 0 as after power-up. QEMU keeps no
         * EXT_CSD across runs, so the machine sets it. TI's A72 SPL reads
         * u-boot.img, and TI's R5 SPL tispl.bin, from the boot partition
         * this names (spl_mmc_emmc_boot_partition(), MMCSD_MODE_EMMCBOOT);
         * with 0 they read the user area. The -kernel path keeps 0.
         */
        qdev_prop_set_uint8(card, "boot-config",
                            J784S4_EVM_EMMC_BOOT_CONFIG);
    }
    /*
     * A board's own eMMC: -global emmc.<prop>=<value> wins over the EVM's
     * values above (boot and RPMB partition sizes, CID, EXT_CSD fields).
     */
    qdev_prop_set_globals(card);
    qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(dinfo),
                            &error_fatal);
    qdev_realize_and_unref(card, qdev_get_child_bus(s->soc.sdhci[0], "sd-bus"),
                           &error_fatal);
}

/*
 * The EVM's micro SD slot on main_sdhci1, from -drive if=sd,index=1:
 * QEMU's sd-card (SDHC/SDXC above 2 GiB, high speed, no UHS-I). Without
 * the drive the slot is empty: the host's Present State shows no card.
 */
static void j784s4_evm_attach_sd(J784S4EvmMachineState *s)
{
    DriveInfo *dinfo = drive_get(IF_SD, 0, 1);
    DeviceState *card;

    if (!dinfo) {
        return;
    }
    card = qdev_new(TYPE_SD_CARD);
    /* ACMD41 outside the card's voltage window: inactive (TRM 12.3.6.4.1.6) */
    qdev_prop_set_bit(card, "vdd-window-check", true);
    qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(dinfo),
                            &error_fatal);
    qdev_realize_and_unref(card, qdev_get_child_bus(s->soc.sdhci[1], "sd-bus"),
                           &error_fatal);
}

/*
 * The EVM's I2C targets that are modelled: exp2, the TCA6424 at main_i2c0
 * 0x22 ("ti,tca6424", TI's k3-j784s4-evm.dtb). TI's quad-port Ethernet
 * overlay takes its line 17 (ENET1_EXP_RESETZ) as the MDIO bus's
 * reset-gpios and hogs line 16 low; the base dtb hogs lines 13 and 15
 * high. Its output lines go nowhere yet.
 * The four expanders at 0x20: exp1 "ti,tca6416" on
 * main_i2c0, exp3, exp4, exp5 "ti,tca6408" on main_i2c3, main_i2c4 and
 * main_i2c5 (TI ti-linux-kernel 11.02.18 k3-j784s4-j742s2-evm-common.dtsi
 * l.1017, 1679, 1522, 1076; mainline's the same, l.809, 1253, 1093, 867).
 * Before, they did not answer. Their lines go nowhere either.
 *
 * PMIC-A, the TPS6594-Q1 at wkup_i2c0 0x48 ("ti,tps6594-q1", pmic@48 in
 * TI's k3-j784s4-j742s2-evm-common.dtsi), as /machine/pmic-a: its page 0
 * at 0x48, page 1 at 0x49, watchdog page at 0x4c. TI's R5 SPL reads its
 * SCRATCH_PAD_REG_3 and sets up its ESM; Linux binds tps6594 to it. Its
 * nINT drives wkup_gpio0 line 39 (TI's dtb: interrupts = <39
 * IRQ_TYPE_EDGE_FALLING> on wkup_gpio0). nINT is high while no interrupt
 * is pending: tps6594 sets it in its reset exit phase, after every
 * device's hold phase has run, and wkup_gpio0 keeps the levels driven
 * from outside over its own reset, so the line is high and no edge is
 * latched (the triggers are off at reset) when software starts.
 *
 * The board ID EEPROM, a CAV24C256 (32 KiB, 2-byte offsets) at wkup_i2c0
 * 0x50 ("atmel,24c256", eeprom@50 in k3-j784s4-j742s2-evm-common.dtsi),
 * as /machine/board-eeprom: an at24c-eeprom holding TI's board ID
 * records, j784s4_evm_board_eeprom_fill(). -global at24c-eeprom.drive=
 * <id> with a raw 32768-byte -drive if=none,id=<id>,format=raw,file=...
 * replaces that content with a board's dump (and keeps writes).
 *
 * The TPS62873 regulators at wkup_i2c0 0x40/0x43 are tps62873 devices
 * (/machine/vdd-cpu-avs, vdd-core-0v8). The other expanders and EEPROMs
 * stay absent and NACK.
 */
#define J784S4_EVM_BOARD_EEPROM_SIZE    (32 * KiB)
#define J784S4_EVM_I2C_BOOT_EEPROM_SIZE (64 * KiB)
#define J784S4_EVM_BOARD_NAME           "J784S4X-EVM"

/*
 * TI's AM6x/K3 board ID format, TI U-Boot 11.02.18
 * board/ti/common/board_detect.h:13,48-162 and its parser
 * ti_i2c_eeprom_am6_get(), board_detect.c:392-555, and TI's PDK reader
 * Board_getIDInfo_v2() (pdk_j784s4_11_02_02_10 ti/board/src/j784s4_evm/
 * board_info.c l.76-246, structs ti/board/board.h l.217-285), with the
 * content TI's EVM user guide SPRUJ62 section 3.8 Table 3-6 gives for
 * the J784S4 EVM (little-endian):
 *   0x000 u32 magic 0xEE3355AA
 *   0x004 BOARD_ID header {u8 id 0x01; u16 len 0x10B}: the 267 bytes of
 *         records after it, END_LIST included (TI's i2c_extended_testapp
 *         reads 0x01-0x0a and compares, i2c_extended_testapp.c l.131-132)
 *   0x007 BOARD_INFO header {0x10; u16 46} (U-Boot: len must be 46)
 *   0x00a name[16] "J784S4X-EVM", NUL-padded
 *   0x01a design rev "E1", proc number "0141", variant "01", PCB rev
 *         "E1", schematic/BOM rev "00", software rev "01", vendor "01"
 *         (Mistral), build week, build year, board 4P number "000000",
 *         serial[4] (the board-serial property, default "0001")
 *   0x038 4 DDR_INFO records {0x11; u16 2; u16 ddr_control 0xC560}, one
 *         per EMIF (PDK: BOARD_DDR_INFO_MAX 4, read while id is 0x11)
 *   0x04c MAC_INFO {0x13; u16 194; u16 mac_control 0 (one address);
 *         u8 mac[32][6]} (U-Boot: len must be 194; PDK
 *         enet_board_j784s4_evm.c l.1235-1250 takes the first address
 *         for MAIN CPSW2G): main CPSW1 port 1's MAC (its -nic), the rest 0
 *   0x111 END_LIST 0xFE; the rest 0xff, as erased.
 */
static void j784s4_evm_board_eeprom_fill(J784S4EvmMachineState *s)
{
    /* HW-VERIFY(board): the EVM's board ID EEPROM holds SPRUJ62 Table 3-6's records with its CHAR fields zero-padded to their width (DESIGN_REV E1, PROC_NBR 0141, VARIANT 01, PCB_REV E1, SCHBOM_REV 00, SWR_REV 01, VENDORID 01, BOARDID 000000), build week 01 and year 26, the four DDR_CONTROL words 0xC560 in little-endian order, MAC_CONTROL 2 bytes 0000h, the first MAC address the main CPSW1 port's and the other 31 zero; TI: SPRUJ62 3.8 Table 3-6 gives the offsets, lengths, the record ids, M_LENGTH 0x10B, DDR_CONTROL 0xC560 and MAC_CONTROL 0 but prints the CHAR values unpadded ("141", "1", "0"), leaves BUILD_WK, BUILD_YR and MAC_ADDRS blank (per board), lists MAC_CONTROL as 1B though MAC_ADDRS starts 2 bytes later, and says the first 259 bytes are programmed while its table ends at 0x111 (274 bytes); check: in U-Boot on the EVM i2c dev 0 then i2c md 0x50 0.2 0x120 (or under Linux with at24 loaded hexdump -C -n 288 /sys/bus/i2c/devices/0-0050/eeprom) and compare byte for byte with the same command on the model; a full 32768-byte dump can replace the model's content with -global at24c-eeprom.drive= */
    static const char info[] =
        "NAME------------"          /* name: s->board_name, below */
        "E1"                        /* design revision */
        "0141"                      /* proc_number */
        "01" "E1" "00" "01"         /* variant, pcb, schematic/BOM, sw rev */
        "01"                        /* vendor_id: Mistral */
        "01" "26"                   /* build_week, build_year */
        "000000";                   /* board_4p_number */
    enum {
        INFO_LEN = sizeof(info) - 1 + 4,            /* + serial: 46 */
        DDR_RECORDS = 4,
        DDR_CONTROL = 0xC560,
        MAC_LEN = 2 + 32 * 6,                       /* 194 */
        OFF_INFO = 7,
        OFF_DDR = OFF_INFO + 3 + INFO_LEN,          /* 0x38 */
        OFF_MAC = OFF_DDR + DDR_RECORDS * 5,        /* 0x4c */
        OFF_END = OFF_MAC + 3 + MAC_LEN,            /* 0x111 */
    };
    uint8_t *p = g_malloc(s->board_eeprom_size);
    uint8_t *q;

    QEMU_BUILD_BUG_ON(INFO_LEN != 46 || OFF_END != 0x111);
    s->board_eeprom = p;
    memset(p, 0xff, s->board_eeprom_size);
    if (!s->board_eeprom_ti) {
        return;     /* a blank part (Aquila's SoM 24C02) */
    }
    stl_le_p(p, 0xEE3355AA);
    p[4] = 0x01;                                    /* BOARD_ID */
    stw_le_p(p + 5, OFF_END + 1 - OFF_INFO);        /* 0x10b */
    p[OFF_INFO] = 0x10;                             /* BOARD_INFO */
    stw_le_p(p + OFF_INFO + 1, INFO_LEN);
    q = p + OFF_INFO + 3;
    memcpy(q, info, sizeof(info) - 1);
    memset(q, 0, 16);
    memcpy(q, s->board_name, MIN(strlen(s->board_name), 16));
    memcpy(q + sizeof(info) - 1, s->board_serial, 4);
    for (int i = 0; i < DDR_RECORDS; i++) {
        q = p + OFF_DDR + i * 5;
        q[0] = 0x11;                                /* DDR_INFO */
        stw_le_p(q + 1, 2);
        stw_le_p(q + 3, DDR_CONTROL);
    }
    q = p + OFF_MAC;
    q[0] = 0x13;                                    /* MAC_INFO */
    stw_le_p(q + 1, MAC_LEN);
    memset(q + 3, 0, MAC_LEN);                      /* mac_control 0: 1 */
    if (s->soc.main_cpsw1) {
        memcpy(q + 5, TI_K3_CPSW(s->soc.main_cpsw1)->port[0].conf.macaddr.a,
               6);
    }
    p[OFF_END] = 0xfe;                              /* END_LIST */
}

/*
 * PMIC-A's reset outputs (n = 0 nRSTOUT, 1 nRSTOUT_SOC, active low).
 * TI's SLVUCI2A (TPS6594133A PDN for J784S4/J721S2, 2.2 and 3.1-3.2):
 * nRSTOUT -> MCU_PORz (H_MCU_PORz_1V8), GPIO11 as nRSTOUT_SOC -> PORz
 * (H_SOC_PORz_1V8); the EVM's schematic and user guide are not in
 * downloads/, so the EVM's own wiring is inferred from that guide.
 * MCU_PORz resets all domains (TRM SPRUJ52E Table 5-29): a machine reset.
 * PORz is a MAIN-domain power-on reset, WKUP/MCU keep running (Table
 * 5-29, 5.3.7.4): the SoC's MAIN-domain reset, cause PORZ_PIN.
 */
/* HW-VERIFY(board): on the EVM PMIC-A's nRSTOUT pin drives the SoC's MCU_PORz and its GPIO11 (nRSTOUT_SOC) drives PORz, so nRSTOUT low resets every domain and nRSTOUT_SOC low only the MAIN domain while the MCU R5F runs on; TI: SLVUCI2A 2.2 Table 2-5 and 3.1-3.2 give this wiring (nRSTOUT to H_MCU_PORz_1V8, GPIO_11 to H_SOC_PORz_1V8) for TI's TPS6594133A-Q1 power design for J784S4, and TRM SPRUJ52E Table 5-29 what each SoC pin resets; that the EVM follows that design is not stated in a document held (its schematic is not held); check: on the EVM schematic follow the two nets; or from code on the MCU R5F (JTAG, or a test in the R5 SPL) clear NRSTOUT_SOC, bit 1 of MISC_CTRL (PMIC 0x48 on wkup_i2c0, register 0x81, reads 1Bh in ACTIVE; write 19h): the A72s stop and the R5F keeps running if the model is right; this resets the MAIN domain */
static void j784s4_evm_pmic_nrstout(void *opaque, int n, int level)
{
    J784S4EvmMachineState *s = opaque;

    if (s->soc.lpm_suspended || s->soc.lpm_pmic_off_request) {
        /*
         * In RETENTION the PMIC holds both resets low (SLVUCI2A 5.3.9):
         * the SoC is off. The low-power code (ti-j784s4-lpm.c) does the
         * SoC's power-on at the wake, or stands in for it: no reset here.
         */
        return;
    }
    if (!level && s->pmic_a &&
        (tps6594_pfsm_state(s->pmic_a) == TPS6594_FSM_RETENTION ||
         tps6594_pfsm_state(s->pmic_a) == TPS6594_FSM_STANDBY ||
         tps6594_pfsm_state(s->pmic_a) == TPS6594_FSM_LP_STANDBY)) {
        /*
         * RETENTION without the firmware's ENTER_SLEEP (the NSLEEP bits
         * or an I2C trigger written by software: SLVUCI2A 6.2.3 "the MCU
         * is powered off", Linux tps6594-pfsm PMIC_SET_RETENTION_STATE),
         * or TO_STANDBY (an OFF request, I2C_0, NSLEEP): the power-down
         * holds the SoC in reset from its first step (SLVSEA7B 8.3.8) and
         * takes its power: the machine is suspended (mode PMIC_OFF) until
         * the PMIC powers up again; that wake is the SoC's power-on.
         */
        ti_j784s4_lpm_pmic_off(&s->soc);
        return;
    }
    if (!level) {
        if (n) {
            ti_j784s4_main_reset_request(&s->soc,
                                         TI_J784S4_RST_SRC_PORZ_PIN);
        } else {
            /*
             * The machine reset that follows is the PMIC's own warm reset
             * (ESM, watchdog, SOFT_REBOOT, a sequence): PMIC-A, powered all
             * along, keeps its state over it, even when the reset is
             * processed after the pin has gone high again. For the SoC it
             * is MCU_PORz: a warm reset still pending is a power-on now.
             */
            ti_j784s4_next_reset_cold(&s->soc);
            if (s->pmic_a) {
                tps6594_keep_over_next_reset(s->pmic_a);
            }
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
    }
}

/*
 * PMIC-A's power-off output: high when its state machine has turned every
 * rail of the processor off (STANDBY, LP_STANDBY, RETENTION, SAFE_RECOVERY
 * without a recovery; data sheet SLVSEA7B 8.4.1, TI SLVUCI2A 5.3.1-5.3.2),
 * at the end of the power-down sequence; low again when a power-up
 * sequence starts. The board loses power but the PMIC, on its own supply,
 * waits for an ON request or a wake-up: in STANDBY/LP_STANDBY the machine
 * is suspended by the low-power code (ti_j784s4_lpm_pmic_off(), mode
 * PMIC_OFF; RETENTION is suspended at nRSTOUT), and woken when the PMIC
 * starts powering up, the SoC's power-on with the PMIC kept
 * (j784s4_evm_wakeup). SAFE_RECOVERY without a recovery waits for a power
 * cycle: a QEMU shutdown.
 */
/* HW-VERIFY(board): in STANDBY and LP_STANDBY the EVM's PMIC-A keeps its own supply and the board otherwise unpowered waits for its ON request or wake-up, which powers the board up again (no external power cycle needed); TI: SLVSEA7B 8.4.1.1 (STANDBY, LP_STANDBY) and 8.4.1.2.4 (ON requests, WKUP) describe the PMIC side, the EVM's supply wiring is not in a document held; check: on the EVM run Linux, enter STANDBY by I2C_0 with GPIO4 as WKUP1 (SLVUCI2A 6.3 sequence), press the wake-up button: the board boots again from ROM */
/* A wake asked for while the suspend is still on its way: after it. */
static void j784s4_evm_pmic_wake_bh(void *opaque)
{
    qemu_system_wakeup_request(QEMU_WAKEUP_REASON_OTHER, NULL);
}

static void j784s4_evm_pmic_powering_up(J784S4EvmMachineState *s)
{
    if (runstate_check(RUN_STATE_SUSPENDED)) {
        qemu_system_wakeup_request(QEMU_WAKEUP_REASON_OTHER, NULL);
    } else if (s->soc.lpm_suspended || s->soc.lpm_pmic_off_request) {
        aio_bh_schedule_oneshot(qemu_get_aio_context(),
                                j784s4_evm_pmic_wake_bh, s);
    }
}

static void j784s4_evm_pmic_power_off(void *opaque, int n, int level)
{
    J784S4EvmMachineState *s = opaque;
    int st = s->pmic_a ? tps6594_pfsm_state(s->pmic_a) : TPS6594_FSM_ACTIVE;

    if (level) {
        if (st == TPS6594_FSM_SAFE_RECOVERY) {
            qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        } else {
            /* normally suspended at nRSTOUT already (above, ENTER_SLEEP) */
            ti_j784s4_lpm_pmic_off(&s->soc);
        }
    } else {
        /*
         * A power-up sequence starts (any ON or wake-up request): the
         * machine wakes now, not when the rails are up, so that the
         * sequence runs in the virtual time of a running machine.
         */
        j784s4_evm_pmic_powering_up(s);
    }
}

/*
 * A suspend while PMIC-A turned the board off by itself (mode PMIC_OFF:
 * STANDBY, LP_STANDBY, RETENTION by software). The PMIC goes on in its own
 * time (the rest of its power-down sequence, the nPWRON debounce, the RTC,
 * its timers in QEMU_CLOCK_VIRTUAL), which QEMU's suspend stops with the
 * vCPUs: the virtual clock runs on (and with it the timers of the SoC
 * that is off: a limit, as -rtc clock=vm in ti-j784s4-lpm.c). A running
 * TO_RETENTION ends at once (tps6594_seq_flush), as at the firmware's
 * suspend (j784s4_evm_lpm): a wake request, which the PFSM takes only at
 * a sequence's end (SLVUCI2A Table 5-1, not IMM), is then not held up for
 * the 19.5 ms of steps that the unpowered board does not see.
 */
/* HW-VERIFY(board): the model ends TO_RETENTION at once when the machine suspends (the firmware's ENTER_SLEEP or RETENTION by software), so a wake-up edge right after the entry starts TO_ACTIVE at once; TI: SLVUCI2A Figures 5-12/5-13 give TO_RETENTION 3.5 ms of rail steps and an end 16 ms later, Table 5-1 marks WKUP1/WKUP2 and NSLEEP triggers not IMM (taken at the END of a sequence), so on hardware a wake within about 20 ms of the entry waits for the sequence's end; check: on the EVM write NSLEEP 00h (0x48:0x86) with I2C_7 set and GPIO4 armed, pull GPIO4 low 3 ms later and scope nRSTOUT: it rises about 13 ms after the end of TO_RETENTION (about 32 ms after the write) on hardware, 13 ms after the edge in the model */
static void j784s4_evm_suspend(Notifier *n, void *data)
{
    J784S4EvmMachineState *s = container_of(n, J784S4EvmMachineState,
                                            pmic_suspend);
    int st;

    if (!s->pmic_a ||
        !(s->soc.lpm_pmic_off_request ||
          (s->soc.lpm_suspended &&
           s->soc.lpm_mode == TI_J784S4_LPM_PMIC_OFF))) {
        return;
    }
    qemu_clock_enable(QEMU_CLOCK_VIRTUAL, true);
    if (tps6594_pfsm_state(s->pmic_a) == TPS6594_FSM_RETENTION) {
        tps6594_seq_flush(s->pmic_a);
    }
    st = tps6594_pfsm_state(s->pmic_a);
    if (st == TPS6594_FSM_ACTIVE || st == TPS6594_FSM_MCU_ONLY ||
        st == TPS6594_FSM_PWR_SOC_ERR) {
        /* powering up already (a wake taken at the sequence's end) */
        aio_bh_schedule_oneshot(qemu_get_aio_context(),
                                j784s4_evm_pmic_wake_bh, s);
    }
}

static void j784s4_evm_main_reset_done(void *opaque);

/*
 * The board's part of the low-power modes (hw/arm/ti-j784s4-lpm.c): what
 * TI's DM firmware does to PMIC-A on an entry, in our reading (the DM is a
 * binary): SOC_OFF puts MAGIC_SUSPEND 0xba in SCRATCH_PAD_REG_3 (the
 * value TI U-Boot 11.02.18 board/ti/j784s4/evm.c board_is_resuming()
 * looks for), GPIO6 (EN_DDR_RET_1V1, SLVUCI2A Table 2-5) high, the DDR
 * (and for IO_ONLY_PLUS_DDR the GPIO) retention selected (TRIGGER_I2C_7,
 * _5, SLVUCI2A 5.1), then NSLEEP1/2 high (the start-up's set-up) and low:
 * the PFSM goes to suspend-to-RAM. Before that the wake pin is armed as
 * SLVUCI2A 6.2.3 shows for RETENTION: GPIO4 (LP_WKUP1, SOC_PWR_WKn, active
 * low: high before the entry, a falling edge wakes) its GPIO4_INT cleared
 * and its falling edge unmasked (the EVM's NVM masks every GPIO edge,
 * MASK_GPIO1_8_FALL 0xff). On a resume where QEMU stands in for
 * the R5 SPL, what TI's SPL does (arch/arm/mach-k3/j784s4/j784s4_init.c
 * l.412-433, evm.c board_is_resuming()): GPIO6 low, NSLEEP 11 (the PFSM
 * back to ACTIVE if it is not yet), the magic cleared; GPIO4_INT cleared
 * and its falling edge masked again (SLVUCI2A 6.2.3).
 */
#define EVM_PMIC_GPIO_OUT_1         0x3d
#define EVM_PMIC_GPIO4              3       /* LP_WKUP1, "gpio" n */
#define EVM_PMIC_GPIO6_DDR_RET      (1 << 5)
#define EVM_PMIC_INT_GPIO1_8        0x64
#define EVM_PMIC_MASK_GPIO1_8_FALL  0x4f
#define EVM_PMIC_FSM_I2C_TRIGGERS   0x85
#define EVM_PMIC_FSM_NSLEEP         0x86
#define EVM_PMIC_INT_STARTUP        0x65
#define EVM_PMIC_ENABLE_INT         (1 << 1)
#define EVM_PMIC_SCRATCH_PAD_REG_3  0xcb
#define EVM_PMIC_MAGIC_SUSPEND      0xba

/* HW-VERIFY(board): at a suspend TI's DM firmware prepares PMIC-A over wkup_i2c0 in this way: GPIO4_INT cleared (INT_GPIO1_8 64h) and GPIO4's falling edge unmasked (MASK_GPIO1_8_FALL 4Fh bit 3), the magic BAh into SCRATCH_PAD_REG_3 (CBh; SOC_OFF only), GPIO6 EN_DDR_RET_1V1 high (GPIO_OUT_1 3Dh bit 5), TRIGGER_I2C_7 set (FSM_I2C_TRIGGERS 85h; TRIGGER_I2C_5 too for IO_ONLY_PLUS_DDR), then FSM_NSLEEP_TRIGGERS (86h) written 03h and 00h; TI: SLVUCI2A 5.1, 6.2.3 and Table 2-5 describe the PMIC's side of RETENTION and TI U-Boot's board_is_resuming() looks for BAh; which of these writes the DM makes, and in what order, is not documented (the DM is a binary); check: put an I2C analyser on wkup_i2c0 of an EVM running TI's SDK and run echo mem > /sys/power/state: the writes to address 0x48 before the rails drop are the list to compare; after the wake, stopped in the R5 SPL before board_is_resuming(), i2c md 0x48 0xcb 1 reads ba if the magic is right */
static void j784s4_evm_lpm(void *opaque, uint8_t mode, bool enter)
{
    J784S4EvmMachineState *s = opaque;
    TPS6594State *p = s->pmic_a;
    uint8_t v = tps6594_reg_read(p, 0, EVM_PMIC_GPIO_OUT_1);

    if (enter) {
        tps6594_reg_write(p, 0, EVM_PMIC_INT_GPIO1_8, 1 << EVM_PMIC_GPIO4);
        tps6594_reg_write(p, 0, EVM_PMIC_MASK_GPIO1_8_FALL,
                          tps6594_reg_read(p, 0, EVM_PMIC_MASK_GPIO1_8_FALL) &
                          ~(1 << EVM_PMIC_GPIO4));
        if (mode == TISCI_MSG_VALUE_SLEEP_MODE_SOC_OFF) {
            tps6594_reg_write(p, 0, EVM_PMIC_SCRATCH_PAD_REG_3,
                              EVM_PMIC_MAGIC_SUSPEND);
        }
        tps6594_reg_write(p, 0, EVM_PMIC_GPIO_OUT_1,
                          v | EVM_PMIC_GPIO6_DDR_RET);
        tps6594_reg_write(p, 0, EVM_PMIC_FSM_I2C_TRIGGERS,
                          (tps6594_reg_read(p, 0, EVM_PMIC_FSM_I2C_TRIGGERS) &
                           0xf0) | 0x80 |
                          (mode == TISCI_MSG_VALUE_SLEEP_MODE_SOC_OFF ?
                           0 : 0x20));
        /*
         * A pending ENABLE_INT (from the power-up) is an ON request that
         * keeps the PFSM in ACTIVE (SLVUCI2A 6.1-6.2): Linux's tps6594
         * driver clears it at probe; on a machine run without it the DM's
         * suspend would never reach RETENTION. Cleared here (W1C).
         */
        /* HW-VERIFY(board): TI's DM firmware clears ENABLE_INT (INT_STARTUP 65h bit 1) before its NSLEEP writes at a suspend, so that a PMIC whose start-up interrupts no software acknowledged still enters RETENTION; TI: SLVUCI2A 6.1/6.2 have software clear ENABLE_INT before NSLEEP moves the PFSM, Linux tps6594-core.c clears it at probe, the DM's own writes are not documented (binary); check: boot the EVM with Linux's tps6594 driver blacklisted, i2c md 0x48 0x65 1 reads 02h, run echo mem > /sys/power/state: the PMIC reaches RETENTION (rails down, 0x48:0x86 reads 00h after the wake button) if the DM clears it, the board stays on if not */
        tps6594_reg_write(p, 0, EVM_PMIC_INT_STARTUP, EVM_PMIC_ENABLE_INT);
        tps6594_reg_write(p, 0, EVM_PMIC_FSM_NSLEEP, 0x3);
        tps6594_reg_write(p, 0, EVM_PMIC_FSM_NSLEEP, 0x0);
        /* the machine is suspended: TO_RETENTION ends in no virtual time */
        tps6594_seq_flush(p);
    } else {
        tps6594_reg_write(p, 0, EVM_PMIC_GPIO_OUT_1,
                          v & ~EVM_PMIC_GPIO6_DDR_RET);
        tps6594_reg_write(p, 0, EVM_PMIC_FSM_NSLEEP, 0x3);
        tps6594_reg_write(p, 0, EVM_PMIC_INT_GPIO1_8, 1 << EVM_PMIC_GPIO4);
        tps6594_reg_write(p, 0, EVM_PMIC_MASK_GPIO1_8_FALL,
                          tps6594_reg_read(p, 0, EVM_PMIC_MASK_GPIO1_8_FALL) |
                          (1 << EVM_PMIC_GPIO4));
        if (tps6594_reg_read(p, 0, EVM_PMIC_SCRATCH_PAD_REG_3) ==
            EVM_PMIC_MAGIC_SUSPEND) {
            tps6594_reg_write(p, 0, EVM_PMIC_SCRATCH_PAD_REG_3, 0);
        }
    }
}

/*
 * PMIC_WAKE (high: wake) to PMIC-A's GPIO4 LP_WKUP1 as SOC_PWR_WKn, low
 * active (SLVUCI2A 6.2.3: high before the entry, a falling edge wakes).
 */
static void j784s4_evm_pmic_wake(void *opaque, int n, int level)
{
    J784S4EvmMachineState *s = opaque;

    qemu_set_irq(qdev_get_gpio_in_named(DEVICE(s->pmic_a), "gpio",
                                        EVM_PMIC_GPIO4), !level);
}

/* PMIC-A's SoC rails back on (ACTIVE): the SoC's power-up, the wake. */
static void j784s4_evm_pmic_soc_pwr(void *opaque, int n, int level)
{
    if (level && runstate_check(RUN_STATE_SUSPENDED)) {
        qemu_system_wakeup_request(QEMU_WAKEUP_REASON_OTHER, NULL);
    }
}

/*
 * The machine's wakeup (QMP system_wakeup, or the PMIC above): with the
 * PMIC still in retention it is the EVM's push button on PMIC-A (TI's
 * SDK: SW15), taken as a WKUP1 edge; then the SoC's exit.
 */
/* HW-VERIFY(board): on the EVM PMIC-A's GPIO4 (LP_WKUP1, SOC_PWR_WKn, active low) is the wake input out of RETENTION for both the SoC's PMIC_WAKE output and the wake-up push button (SW15 in TI's SDK text): a falling edge on it brings the PMIC back to ACTIVE; TI: SLVUCI2A 6.2.3 and Table 2-5 give GPIO_4 as LP_WKUP1 from SOC_PWR_WKn for TI's reference power design; the EVM's schematic (what else is on the net, the button's number) is not held; check: suspend an EVM running TI's SDK (echo mem > /sys/power/state), scope PMIC-A GPIO4 and press the button: one low pulse and a resume if the model is right; before suspending, i2c md 0x48 0x34 1 in U-Boot reads GPIO4_CONF D0h */
static void j784s4_evm_wakeup(MachineState *machine)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(machine);
    TPS6594State *p = s->pmic_a;

    if (p && tps6594_pfsm_state(p) != TPS6594_FSM_ACTIVE) {
        /* a low pulse on LP_WKUP1 (SOC_PWR_WKn): the falling edge wakes */
        j784s4_evm_pmic_wake(s, 0, 1);
        j784s4_evm_pmic_wake(s, 0, s->soc.lpm_pmic_wake_level);
    }
    if (s->soc.lpm_suspended &&
        (s->soc.lpm_cold_resume ||
         s->soc.lpm_mode == TI_J784S4_LPM_PMIC_OFF)) {
        /* the SoC's power-on: the PMIC and the isolated pads are not reset */
        if (p) {
            tps6594_keep_over_next_reset(p);
        }
        if (s->soc.lpm_mode == TISCI_MSG_VALUE_SLEEP_MODE_IO_ONLY_PLUS_DDR) {
            for (guint i = 0; s->wake_pad_devs && i < s->wake_pad_devs->len;
                 i++) {
                object_property_set_bool(g_ptr_array_index(s->wake_pad_devs,
                                                           i),
                                         "retain-next-reset", true,
                                         &error_abort);
            }
        }
    }
    ti_j784s4_lpm_wakeup(&s->soc, true);
}

static void j784s4_evm_attach_i2c_targets(J784S4EvmMachineState *s)
{
    I2CBus *main_i2c0 = ti_k3_i2c_bus(s->soc.i2c[0]);
    I2CBus *wkup_i2c0 = ti_k3_i2c_bus(s->soc.i2c[9]);
    I2CSlave *pmic_a = i2c_slave_new(TYPE_TPS6594, 0x48);
    I2CSlave *eeprom;

    if (!s->skip_evm_exp2) {
        I2CSlave *exp2 = i2c_slave_new(TYPE_TCA6424, 0x22);

        object_property_add_child(OBJECT(s), "exp2", OBJECT(exp2));
        i2c_slave_realize_and_unref(exp2, main_i2c0, &error_fatal);
        static const struct {
            const char *name, *type;
            int bus;
        } exp20[] = {
            { "exp1", TYPE_TCA6416, 0 }, { "exp3", TYPE_TCA6408, 3 },
            { "exp4", TYPE_TCA6408, 4 }, { "exp5", TYPE_TCA6408, 5 },
        };

        for (int i = 0; i < ARRAY_SIZE(exp20); i++) {
            I2CSlave *e = i2c_slave_new(exp20[i].type, 0x20);
            I2CBus *bus = ti_k3_i2c_bus(s->soc.i2c[exp20[i].bus]);

            object_property_add_child(OBJECT(s), exp20[i].name, OBJECT(e));
            i2c_slave_realize_and_unref(e, bus, &error_fatal);
        }
    }
    if (s->pmic_nvm) {
        /* the board's PMIC orderable differs from the EVM's (Aquila) */
        qdev_prop_set_string(DEVICE(pmic_a), "nvm", s->pmic_nvm);
    }
    if (s->pmic_rtc_running) {
        /* only when on, so that -global tps6594.rtc-running=on also works */
        qdev_prop_set_bit(DEVICE(pmic_a), "rtc-running", true);
    }
    object_property_add_child(OBJECT(s), "pmic-a", OBJECT(pmic_a));
    i2c_slave_realize_and_unref(pmic_a, wkup_i2c0, &error_fatal);
    /*
     * The TPS62873 buck converters (hw/misc/tps6287x.c): VDD_CPU_AVS at
     * 0x40, which TI's R5 SPL sets to the VTM's AVS class 0 voltage
     * (k3_avs, "vdd-supply-2"), and VDD_CORE_0V8 at 0x43; both start at
     * 0.800 V (SLVSFJ3E Table 7-5, the Y1 variant).
     */
    for (int i = 0; i < 2; i++) {
        I2CSlave *r = i2c_slave_new(TYPE_TPS62873, i ? 0x43 : 0x40);

        object_property_add_child(OBJECT(s), i ? "vdd-core-0v8" :
                                  "vdd-cpu-avs", OBJECT(r));
        i2c_slave_realize_and_unref(r, wkup_i2c0, &error_fatal);
    }
    /* its I2C2 (the watchdog page, I2C2_ID 0x12) on MCU_I2C0 */
    tps6594_attach_i2c2(TPS6594(pmic_a), ti_k3_i2c_bus(s->soc.i2c[7]), 0x12);
    qdev_connect_gpio_out_named(DEVICE(pmic_a), "nint", 0,
        qdev_get_gpio_in(DEVICE(&s->soc.gpio[s->pmic_nint_gpio]),
                         s->pmic_nint_line));
    /*
     * The SoC's error pins to PMIC-A's ESM inputs: on the
     * EVM MCU_SAFETY_ERRORn -> nERR_MCU (TI's U-Boot esm_pmic.c starts
     * ESM_MCU), SOC_SAFETY_ERRORn -> nERR_SoC (TI's Linux tps6594-esm.c
     * starts ESM_SOC). TI documents this wiring: SLVUCI2A ("Powering
     * Jacinto J7 SoC Family ... With TPS6594133A-Q1 PMIC", downloads/
     * ti-slvuci2-2026-11-28/slvuci2.txt) Table 2-5 (l.643-663): GPIO_3
     * nERR_SoC <- H_SOC_SAFETY_ERRn, GPIO_7 nERR_MCU <- H_MCU_SAFETY_ERRn;
     * Figure 2-4 (l.486-585) draws them from SOC_SAFETY_ERRORn and
     * MCU_SAFETY_ERRORn. That guide is TI's power design for J784S4 with
     * this PMIC; that the EVM's PMIC-A follows it is a reading (the EVM
     * schematic is not held), and TI's software above agrees.
     */
    /* HW-VERIFY(board): on the EVM the SoC's MCU_SAFETY_ERRORn pin is wired to PMIC-A GPIO7 (nERR_MCU) and SOC_SAFETY_ERRORn to PMIC-A GPIO3 (nERR_SoC), nothing else driving the two PMIC pins; TI: SLVUCI2A Table 2-5 and Figure 2-4 give this wiring for TI's TPS6594133A-Q1 power design for J784S4, and TI's esm_pmic.c and tps6594-esm.c start the two PMIC ESMs; the EVM's schematic is not held; check: in U-Boot on the EVM i2c dev 0 then i2c md 0x48 0x33 1 and i2c md 0x48 0x37 1 (GPIO3_CONF and GPIO7_CONF: 50h and 30h select nERR_SoC and nERR_MCU), and scope PMIC GPIO7 against the MCU_SAFETY_ERRORn test point while an MCU_ESM0 error is forced (the safety area's checks): both fall together if the model is right */
    /*
     * pmic-esm-pins=off: a board whose two error pins have no consumer
     * (a board-level choice): the SoC still drives
     * them (ESM PIN_STS shows the level), PMIC-A's nERR inputs stay high.
     */
    if (!s->pmic_esm_unwired) {
        qdev_connect_gpio_out_named(DEVICE(&s->soc),
            TI_J784S4_MCU_SAFETY_ERRORN, 0,
            qdev_get_gpio_in_named(DEVICE(pmic_a), "nerr-mcu", 0));
        qdev_connect_gpio_out_named(DEVICE(&s->soc),
            TI_J784S4_SOC_SAFETY_ERRORN, 0,
            qdev_get_gpio_in_named(DEVICE(pmic_a), "nerr-soc", 0));
    }
    qdev_connect_gpio_out_named(DEVICE(pmic_a), "nrstout", 0,
        qemu_allocate_irq(j784s4_evm_pmic_nrstout, s, 0));
    qdev_connect_gpio_out_named(DEVICE(pmic_a), "nrstout-soc", 0,
        qemu_allocate_irq(j784s4_evm_pmic_nrstout, s, 1));
    qdev_connect_gpio_out_named(DEVICE(pmic_a), "power-off", 0,
        qemu_allocate_irq(j784s4_evm_pmic_power_off, s, 0));
    /*
     * the low-power modes: PMIC_WAKE0 ("pmic-wake" 0) to LP_WKUP1 (GPIO4,
     * SOC_PWR_WKn); PMIC_WAKE1 is left open
     */
    /* HW-VERIFY(board): the EVM's SOC_PWR_WKn net (PMIC-A GPIO4, LP_WKUP1) comes from the SoC's PMIC_WAKE0 ball and PMIC_WAKE1 goes to no PMIC wake input; TI: SLVUCI2A Table 2-5 names the net SOC_PWR_WKn, not the SoC ball; workbook sheet 76 names PMIC_WAKE0 (MAIN_PWR_CTRL) and PMIC_WAKE1 (MCU_PWR_CTRL); check: EVM schematic, follow SOC_PWR_WKn to the SoC; or in U-Boot unlock WKUP partition 1 (mw.l 0x43005008 0x68ef3490; mw.l 0x4300500c 0xd172bc5a), mw.l 0x43004004 0x10001 and scope PMIC-A GPIO4: low if the model is right; mw.l 0x43004004 1 releases it */
    s->pmic_a = TPS6594(pmic_a);
    qdev_connect_gpio_out_named(DEVICE(&s->soc), "pmic-wake", 0,
        qemu_allocate_irq(j784s4_evm_pmic_wake, s, 0));
    j784s4_evm_pmic_wake(s, 0, 0);         /* SOC_PWR_WKn high: idle */
    qdev_connect_gpio_out_named(DEVICE(pmic_a), "soc-pwr", 0,
        qemu_allocate_irq(j784s4_evm_pmic_soc_pwr, s, 0));
    ti_j784s4_set_lpm_board(&s->soc, j784s4_evm_lpm, s);
    ti_j784s4_set_main_reset_notify(&s->soc, j784s4_evm_main_reset_done, s);

    j784s4_evm_board_eeprom_fill(s);
    eeprom = at24c_eeprom_new_rom(s->board_eeprom_addr, s->board_eeprom_size,
                                  s->board_eeprom, s->board_eeprom_size);
    object_property_add_child(OBJECT(s), "board-eeprom", OBJECT(eeprom));
    i2c_slave_realize_and_unref(eeprom, wkup_i2c0, &error_fatal);

    /*
     * i2c-boot-eeprom=<file>: the I2C boot medium, a 64 KiB EEPROM (two
     * address bytes, as the ROM's 64 KB limit of TRM 4.6.1.1.2 implies)
     * on MCU_I2C0, the I2C the ROM uses (TRM 4.3.10 Table 4-36, 4.6.1.1),
     * at i2c-boot-eeprom-addr; the file is its first bytes, the rest 0.
     */
    if (s->i2c_boot_eeprom) {
        g_autofree gchar *img = NULL;
        gsize len = 0;
        I2CSlave *boot_ee;

        if (!g_file_get_contents(s->i2c_boot_eeprom, &img, &len, NULL)) {
            error_report("j784s4-evm: i2c-boot-eeprom=%s: cannot read the "
                         "file", s->i2c_boot_eeprom);
            exit(1);
        }
        if (len > J784S4_EVM_I2C_BOOT_EEPROM_SIZE) {
            error_report("j784s4-evm: i2c-boot-eeprom=%s: %" G_GSIZE_FORMAT
                         " bytes, more than the 64 KiB EEPROM holds",
                         s->i2c_boot_eeprom, len);
            exit(1);
        }
        boot_ee = at24c_eeprom_new_rom(s->i2c_boot_eeprom_addr,
                                       J784S4_EVM_I2C_BOOT_EEPROM_SIZE,
                                       (const uint8_t *)img, len);
        /* not "i2c-boot-eeprom": that name is the machine's file property */
        object_property_add_child(OBJECT(s), "i2c-boot-medium",
                                  OBJECT(boot_ee));
        i2c_slave_realize_and_unref(boot_ee, ti_k3_i2c_bus(s->soc.i2c[7]),
                                    &error_fatal);
    }

    /*
     * gmsl=<type> (a board with a GMSL deserializer at I2C address 0x52):
     * an I2C device of that QOM type on main_i2c0, at /machine/<type>.
     * Its pins are left for the board's gpio-wire lines.
     */
    if (s->gmsl && s->gmsl[0] && strcmp(s->gmsl, "none")) {
        ObjectClass *oc = object_class_by_name(s->gmsl);
        I2CSlave *gmsl;

        if (!oc || object_class_is_abstract(oc) ||
            !object_class_dynamic_cast(oc, TYPE_I2C_SLAVE)) {
            error_report("j784s4-evm: gmsl=%s: not an I2C device type "
                         "(none, or a concrete %s subtype)", s->gmsl,
                         TYPE_I2C_SLAVE);
            exit(1);
        }
        gmsl = i2c_slave_new(s->gmsl, 0x52);
        object_property_add_child(OBJECT(s), s->gmsl, OBJECT(gmsl));
        i2c_slave_realize_and_unref(gmsl, main_i2c0, &error_fatal);
    }
}

/*
 * main CPSW1's MAC: TI's dtb gives that port no efuse syscon and no MAC
 * (MCU_CPSW0's comes from the MCU CTRL_MMR MAC_ID registers), so Linux
 * picks a random one each boot ("Use random MAC address", measured).
 * As a bootloader does from
 * its eth1addr, the machine writes the port's -nic MAC as
 * "local-mac-address" into the node the ethernet1 alias names, which
 * am65-cpsw-nuss reads first (of_get_mac_address()).
 */
#define J784S4_EVM_CPSW1_PORTS  "/bus@100000/ethernet@c200000/ethernet-ports"
#define J784S4_EVM_CPSW9G_PORTS "/bus@100000/ethernet@c000000/ethernet-ports"

static void j784s4_evm_set_port_mac(void *fdt, const char *ports, int n,
                                    DeviceState *d, bool need_enabled)
{
    g_autofree char *path = g_strdup_printf("%s/port@%d", ports, n);
    int off = fdt_path_offset(fdt, path);
    const char *st;

    if (off < 0) {
        if (!need_enabled) {
            warn_report("j784s4-evm: no %s in the dtb, the port keeps "
                        "Linux's random MAC", path);
        }
        return;
    }
    st = fdt_getprop(fdt, off, "status", NULL);
    if (need_enabled && st && strcmp(st, "okay") && strcmp(st, "ok")) {
        return;
    }
    qemu_fdt_setprop(fdt, path, "local-mac-address",
                     TI_K3_CPSW(d)->port[n - 1].conf.macaddr.a, 6);
}

/*
 * The CPSW MACs, as a bootloader writes them from its ethaddr variables:
 * main CPSW1's by node path, not by the ethernet1 alias (TI's quad-port
 * overlay moves that alias to CPSW9G port 5), and the enabled CPSW9G
 * ports'.
 */
static void j784s4_evm_set_cpsw_macs(J784S4EvmMachineState *s, void *fdt)
{
    if (s->soc.main_cpsw1) {
        j784s4_evm_set_port_mac(fdt, J784S4_EVM_CPSW1_PORTS, 1,
                                s->soc.main_cpsw1, false);
    }
    if (s->soc.main_cpsw0) {
        for (int n = 1; n <= TI_J784S4_CPSW9G_PORTS; n++) {
            j784s4_evm_set_port_mac(fdt, J784S4_EVM_CPSW9G_PORTS, n,
                                    s->soc.main_cpsw0, true);
        }
    }
}

/* Apply each dtbo= overlay in turn, as U-Boot's fdt apply does. */
static void j784s4_evm_apply_overlays(J784S4EvmMachineState *s, void *fdt)
{
    g_auto(GStrv) files = NULL;
    int ret;

    if (!s->dtbo || !*s->dtbo) {
        return;
    }
    /* the loader's buffer is fdt_totalsize(); keep it, opened in place */
    ret = fdt_open_into(fdt, fdt, fdt_totalsize(fdt));
    if (ret) {
        error_report("j784s4-evm: dtbo: the dtb: %s", fdt_strerror(ret));
        exit(1);
    }
    files = g_strsplit(s->dtbo, ":", -1);
    for (int i = 0; files[i]; i++) {
        g_autofree char *ov = NULL;
        gsize len;
        g_autoptr(GError) err = NULL;

        if (!*files[i]) {
            continue;
        }
        if (!g_file_get_contents(files[i], &ov, &len, &err)) {
            error_report("j784s4-evm: dtbo %s: %s", files[i], err->message);
            exit(1);
        }
        ret = fdt_check_header(ov);
        if (!ret && fdt_totalsize(ov) > len) {
            ret = -FDT_ERR_TRUNCATED;
        }
        if (!ret) {
            /* fdt_overlay_apply() changes and spoils the overlay */
            ret = fdt_overlay_apply(fdt, ov);
        }
        if (ret) {
            error_report("j784s4-evm: dtbo %s: %s%s", files[i],
                         fdt_strerror(ret),
                         ret == -FDT_ERR_NOSPACE ?
                         " (the dtb's buffer is full)" : "");
            exit(1);
        }
    }
}

/*
 * The SoC's DDR windows (TRM Table 2-1, NAVSS0_DDR0_MEM and _MEM1): 2 GB
 * at 0x80000000 and 32 GB at 0x8_0000_0000. Inferred, not modelled: on
 * silicon the low window is the first 2 GB of the high one; here every
 * bank is RAM of its own, consecutive parts of -m's RAM.
 */
/* HW-VERIFY(bus): the SoC's low DDR window (2 GB at 0x80000000) and the first 2 GB of the high window (0x8_0000_0000) are the same memory on silicon, while the model gives each bank RAM of its own and maps nothing at 0x8_0000_0000 to 0x8_7fff_ffff by default; TI: TRM SPRUJ52E Table 2-1 lists the two windows (NAVSS0_DDR0_MEM and _MEM1) and does not say whether they overlap in the DDR's address space; check: in U-Boot on the EVM mw.l 0x80000000 0x12345678 then md.l 0x800000000 1: the same value read back means the windows alias (the model then differs for software that uses 0x8_0000_0000 to 0x8_7fff_ffff) */
static const struct {
    uint64_t base, size;
} j784s4_evm_ddr_windows[] = {
    { 0x80000000ULL, 2 * GiB },
    { 0x800000000ULL, 32 * GiB },
};

/*
 * ddr-layout=BASE:SIZE[+BASE:SIZE...] (QEMU sizes such as 2G allowed;
 * '+' since ',' separates -machine options), up to J784S4_EVM_DDR_BANKS
 * banks in -m's RAM in that order; the sizes must add up to -m. No bank
 * may lie in the first 2 GiB of the high window (0x8_0000_0000 to
 * 0x8_7fff_ffff): TRM 8.2.3.3 says that part of the DDRSS's region 1
 * cannot be reached. Without it, TI's EVM layout: the first 2 GiB at
 * 0x80000000, the rest at 0x8_8000_0000.
 */
static void j784s4_evm_ddr_layout(J784S4EvmMachineState *s, uint64_t ram)
{
    g_auto(GStrv) banks = NULL;
    uint64_t total = 0;

    if (!s->ddr_layout) {
        s->ddr_base[0] = TI_J784S4_DDR_LO_BASE;
        s->ddr_size[0] = MIN(ram, TI_J784S4_DDR_LO_MAX);
        s->ddr_banks = 1;
        if (ram > s->ddr_size[0]) {
            s->ddr_base[1] = TI_J784S4_DDR_HI_BASE;
            s->ddr_size[1] = ram - s->ddr_size[0];
            s->ddr_banks = 2;
        }
        return;
    }
    banks = g_strsplit(s->ddr_layout, "+", -1);
    for (int i = 0; banks[i]; i++) {
        g_auto(GStrv) f = g_strsplit(banks[i], ":", -1);
        uint64_t base, size;
        bool in_window = false;

        if (i == J784S4_EVM_DDR_BANKS) {
            error_report("j784s4-evm: ddr-layout: at most %d banks",
                         J784S4_EVM_DDR_BANKS);
            exit(1);
        }
        if (g_strv_length(f) != 2 || qemu_strtou64(f[0], NULL, 0, &base) ||
            qemu_strtosz(f[1], NULL, &size) || !size) {
            error_report("j784s4-evm: ddr-layout: bank '%s' is not "
                         "BASE:SIZE (e.g. 0x80000000:2G)", banks[i]);
            exit(1);
        }
        if ((base | size) & (MiB - 1)) {
            error_report("j784s4-evm: ddr-layout: bank '%s' is not "
                         "MiB-aligned", banks[i]);
            exit(1);
        }
        for (int w = 0; w < ARRAY_SIZE(j784s4_evm_ddr_windows); w++) {
            uint64_t wb = j784s4_evm_ddr_windows[w].base;
            uint64_t ws = j784s4_evm_ddr_windows[w].size;

            in_window |= base >= wb && size <= ws && base - wb <= ws - size;
        }
        if (!in_window) {
            error_report("j784s4-evm: ddr-layout: bank '%s' is outside the "
                         "SoC's DDR windows (2 GiB at 0x80000000, 32 GiB at "
                         "0x800000000)", banks[i]);
            exit(1);
        }
        /* TRM 8.2.3.3 Table 8-16 note 1: the first 2 GB of region 1 */
        if (base < TI_J784S4_DDR_HI_BASE &&
            base + size > TI_J784S4_DDR_HI_BASE - 2 * GiB) {
            error_report("j784s4-evm: ddr-layout: bank '%s' reaches into "
                         "0x800000000-0x87fffffff, the first 2 GiB of the "
                         "DDRSS's region 1, which cannot be reached "
                         "(TRM 8.2.3.3)", banks[i]);
            exit(1);
        }
        for (int j = 0; j < i; j++) {
            if (base < s->ddr_base[j] + s->ddr_size[j] &&
                s->ddr_base[j] < base + size) {
                error_report("j784s4-evm: ddr-layout: bank '%s' overlaps "
                             "bank %d", banks[i], j);
                exit(1);
            }
        }
        s->ddr_base[i] = base;
        s->ddr_size[i] = size;
        s->ddr_banks = i + 1;
        total += size;
    }
    if (total != ram) {
        error_report("j784s4-evm: ddr-layout's banks add up to %" PRIu64
                     " MiB, -m gives %" PRIu64 " MiB", total / MiB,
                     ram / MiB);
        exit(1);
    }
}

static void j784s4_evm_modify_dtb(const struct arm_boot_info *info, void *fdt)
{
    MachineState *ms = MACHINE(qdev_get_machine());
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(ms);
    g_autofree char *node = g_strdup_printf("/memory@%" PRIx64,
                                            info->loader_start);
    g_autofree uint64_t *reg = NULL;
    uint32_t acells, scells;
    int n = 0;

    j784s4_evm_apply_overlays(s, fdt);
    j784s4_evm_set_cpsw_macs(s, fdt);
    /* QEMU's loader wrote bank 0 (loader_start, ram_size); add the rest */
    if (s->ddr_banks < 2) {
        return;
    }
    acells = qemu_fdt_getprop_cell(fdt, "/", "#address-cells", NULL,
                                   &error_fatal);
    scells = qemu_fdt_getprop_cell(fdt, "/", "#size-cells", NULL,
                                   &error_fatal);
    if (acells < 2 || scells < 2) {
        error_report("j784s4-evm: the dtb's root needs #address-cells and "
                     "#size-cells of 2 for more than one DDR bank");
        exit(1);
    }
    reg = g_new(uint64_t, 2 * s->ddr_banks);
    for (int i = 0; i < s->ddr_banks; i++) {
        reg[n++] = cpu_to_be64(s->ddr_base[i]);
        reg[n++] = cpu_to_be64(s->ddr_size[i]);
    }
    if (acells != 2 || scells != 2 ||
        qemu_fdt_setprop(fdt, node, "reg", reg, n * sizeof(*reg)) < 0) {
        error_report("j784s4-evm: couldn't write the %d DDR banks to %s",
                     s->ddr_banks, node);
        exit(1);
    }
}

/* HW-VERIFY(board): the EVM carries a Cypress S28HS512T (64 MiB, JEDEC ID 34 5b 1a) on OSPI0 chip select 0 and a Micron MT25QU512A (64 MiB, JEDEC ID 20 bb 20, answered by QEMU's n25q512a11) on OSPI1 chip select 0; TI: not established in this pass (docs/j784s4/blocks/ospi-fss/model.md names the two parts without a TI document; the EVM user guide and schematic are not held); check: under TI's Linux on the EVM read /sys/bus/spi/devices/spi0.0/spi-nor/jedec_id and partname (345b1a..., s28hs512t if right) and the same for spi1.0 (20bb20..., n25q512a or mt25qu512a), and the sfdp file beside them for a byte compare with the model's tables */
static const char * const j784s4_evm_ospi_flash_default[TI_J784S4_OSPI_NUM] = {
    "s28hs512t", "mt25qu512a",
};

/*
 * The chip selects each controller has (TRM SPRUJ52E 12.3.2.1.1, Table
 * 12-211 N_SS_OUT0-3 of MCU_FSS0_OSPI0, N_SS_OUT0-1 of MCU_FSS0_OSPI1)
 */
static const int j784s4_evm_ospi_cs_num[TI_J784S4_OSPI_NUM] = { 4, 2 };

/* The -drive if=mtd index of the flash on chip select @cs of ospi@i */
static int j784s4_evm_ospi_drive_index(int i, int cs)
{
    return cs ? TI_J784S4_OSPI_NUM + 3 * i + cs - 1 : i;
}

/* The m25p80 model on chip select @cs of ospi@i, NULL for none */
static const char *j784s4_evm_ospi_model(J784S4EvmMachineState *s, int i,
                                         int cs)
{
    const char *mdl;

    if (cs) {
        mdl = s->ospi_cs_flash[i][cs - 1];
    } else {
        mdl = s->ospi_flash[i] ? s->ospi_flash[i]
                               : j784s4_evm_ospi_flash_default[i];
    }
    return mdl && strcmp(mdl, "none") ? mdl : NULL;
}

/*
 * The flash on chip select @cs of ospi@i, backed by -drive if=mtd with
 * j784s4_evm_ospi_drive_index(); chip select 0 holds the board's flash
 * (ospi<i>-flash=), 1-3 one by ospi<i>-cs<cs>-flash=.
 */
static void j784s4_evm_create_ospi_flash(J784S4EvmMachineState *s, int i,
                                         int cs)
{
    DeviceState *ospi = s->soc.ospi[i];
    const char *mdl = j784s4_evm_ospi_model(s, i, cs);
    int index = j784s4_evm_ospi_drive_index(i, cs);
    DriveInfo *dinfo = drive_get(IF_MTD, 0, index);
    ObjectClass *oc;
    DeviceState *flash;

    if (!mdl) {
        /* none: no flash on this chip select */
        if (dinfo) {
            warn_report("j784s4-evm: -drive if=mtd,index=%d unused: no "
                        "flash on ospi%d chip select %d", index, i, cs);
        }
        return;
    }
    oc = object_class_by_name(mdl);
    if (!oc || object_class_is_abstract(oc) ||
        !object_class_dynamic_cast(oc, TYPE_M25P80)) {
        error_report("j784s4-evm: ospi%d chip select %d flash '%s' is not "
                     "an m25p80 flash model", i, cs, mdl);
        exit(1);
    }
    flash = qdev_new(mdl);
    if (dinfo) {
        qdev_prop_set_drive_err(flash, "drive", blk_by_legacy_dinfo(dinfo),
                                &error_fatal);
    }
    qdev_prop_set_uint8(flash, "cs", cs);
    /* a real NOR flash clears WEL when a program or erase ends */
    qdev_prop_set_bit(flash, "wel-clear", true);
    /*
     * TI's controller sends the dummy cycles (ti-j784s4.c "dummy-cycles"):
     * a Micron MT35X (mt35xu01g) takes them by its
     * volatile dummy register, not as QEMU's generic part without any
     */
    qdev_prop_set_bit(flash, "micron-xspi", true);
    qdev_realize_and_unref(flash, qdev_get_child_bus(ospi, "spi0"),
                           &error_fatal);
    /* sysbus IRQ 0 is the controller's interrupt, 1-4 its chip selects */
    sysbus_connect_irq(SYS_BUS_DEVICE(ospi), 1 + cs,
                       qdev_get_gpio_in_named(flash, SSI_GPIO_CS, 0));
    /* the controller's WP# output (CONFIG WR_PROT_FLASH) to the flash */
    /* HW-VERIFY(board): a board with flashes on more than one chip select of an OSPI ties WP# to the chip select 0 flash only; TI: 12.3.2.2 Table 12-211 lists no WP# pin, the controller's CONFIG WR_PROT_FLASH drives one output, and no board document held shows more than one flash per OSPI; check: on such a board's schematic, see which flashes' WP# pins the OSPI's WP# (or the GPIO standing in for it) reaches */
    if (cs == 0) {
        qdev_connect_gpio_out_named(ospi, "wp-out", 0,
                                    qdev_get_gpio_in_named(flash, "WP#", 0));
        /*
         * the controller's reset output 0 (CONFIG RESET_PIN with RESET_CFG 1,
         * TRM 12.3.2.3.13) to the flash's RESET#
         * HW-VERIFY(board): the EVM wires OSPI0_RESET_OUT0 to the S28HS512T's RESET# and OSPI1_RESET_OUT0 to the MT25QU512A's RESET#; TI: TRM SPRUJ52E 12.3.2.1.1 / 12.3.2.3.13 give the controller's reset outputs, one per device, and that the flash's hardware reset cancels a program or erase, not the board's wiring (the EVM schematic is not held; a board that drives its NOR's reset from a GPIO instead leaves the output reaching nothing, a difference the machine does not model); check: EVM schematic, the OSPI flashes' RESET# nets, or on the EVM a STIG Write Enable (06h) and sector erase (D8h) on OSPI1 followed at once by CONFIG RESET_PIN with RESET_CFG 1 (0x47050000 |= 0x60), then cleared: Read Status (05h) at 00h right after means it is wired
         */
        qdev_connect_gpio_out_named(ospi, "reset-out", 0,
                                    qdev_get_gpio_in_named(flash, "RESET#", 0));
    }
}

/*
 * Board PHYs by configuration: <cpsw>-port<n>-<field>=<value>, cpsw one of
 * mcu-cpsw (MCU_CPSW0, port 1), cpsw1 (main CPSW1, port 1), cpsw9g (ports
 * 1-8). Fields: phy (dp83867, vsc8514, base-t, base-t1, c45-multigig,
 * none), phy-addr (0-31), phy-id, phy-pma-id, phy-pcs-id, phy-an-id
 * (32 bits; the MMD ids default to phy-id), speed (Mb/s), duplex (full,
 * half; for none), master (on, off), mode (the MAC interface, Linux's
 * phy-mode: rgmii, rmii, and on cpsw9g also sgmii, qsgmii, usxgmii, the
 * modes TI's phy-gmii-sel and am65-cpsw-nuss accept for each CPSW, TI
 * 11.02.18). Unset fields keep the SoC's default (TI's EVM: rgmii, cpsw9g
 * ports 5-8 qsgmii); the generic PHY checks speed and duplex at realize.
 */
enum {
    PHYF_PHY, PHYF_ADDR, PHYF_ID, PHYF_PMA_ID, PHYF_PCS_ID, PHYF_AN_ID,
    PHYF_SPEED, PHYF_DUPLEX, PHYF_MASTER, PHYF_MODE, PHYF_NUM
};

static const char *const phy_field_name[PHYF_NUM] = {
    "phy", "phy-addr", "phy-id", "phy-pma-id", "phy-pcs-id", "phy-an-id",
    "speed", "duplex", "master", "mode",
};
QEMU_BUILD_BUG_ON(PHYF_NUM != ARRAY_SIZE(((J784S4EvmMachineState *)0)->phy_str[0][0]));

/* port modes by name, index TI_K3_CPSW_MODE_* */
static const char *const phy_mode_name[TI_K3_CPSW_MODE_NUM] = {
    /* unset: no mode checks, SGMII STATUS reads LINK | LOCK */
    [TI_K3_CPSW_MODE_UNSET] = "unset",
    [TI_K3_CPSW_MODE_RGMII] = "rgmii", [TI_K3_CPSW_MODE_RMII] = "rmii",
    [TI_K3_CPSW_MODE_SGMII] = "sgmii", [TI_K3_CPSW_MODE_QSGMII] = "qsgmii",
    [TI_K3_CPSW_MODE_USXGMII] = "usxgmii",
    [TI_K3_CPSW_MODE_2500BASEX] = "2500base-x",
};

static const struct {
    const char *prefix;
    unsigned ports;
} phy_cpsw[TI_J784S4_CPSW_NUM] = {
    [TI_J784S4_CPSW_MCU] = { "mcu-cpsw", 1 },
    [TI_J784S4_CPSW_MAIN1] = { "cpsw1", 1 },
    [TI_J784S4_CPSW_9G] = { "cpsw9g", TI_J784S4_CPSW9G_PORTS },
};

#define PHY_OPAQUE(c, n, f)     ((void *)(uintptr_t)((c) << 16 | (n) << 8 | (f)))

static bool j784s4_evm_parse_phy(TIJ784S4PhyConf *pc, unsigned f,
                                 const char *name, const char *v,
                                 Error **errp)
{
    unsigned int u;
    bool b;
    int t;

    switch (f) {
    case PHYF_PHY:
        if (!strcmp(v, "dp83867")) {
            pc->type = TI_K3_CPSW_PHY_DP83867;
        } else if (!strcmp(v, "vsc8514")) {
            pc->type = TI_K3_CPSW_PHY_VSC8514;
        } else if ((t = generic_phy_variant_parse(v)) >= 0) {
            pc->type = TI_K3_CPSW_PHY_GENERIC + t;
        } else {
            error_setg(errp, "%s: '%s' is not a PHY (dp83867, vsc8514, "
                       "base-t, base-t1, c45-multigig, none, rtl9010, "
                       "c45-multig-t1, mvq324x)", name, v);
            return false;
        }
        return true;
    case PHYF_DUPLEX:
        if (strcmp(v, "full") && strcmp(v, "half")) {
            error_setg(errp, "%s: '%s' is neither full nor half", name, v);
            return false;
        }
        pc->half_duplex = !strcmp(v, "half");
        return true;
    case PHYF_MASTER:
        if (!qapi_bool_parse(name, v, &b, errp)) {
            return false;
        }
        pc->master = b;
        return true;
    case PHYF_MODE:
        for (t = TI_K3_CPSW_MODE_UNSET; t < TI_K3_CPSW_MODE_NUM; t++) {
            if (!strcmp(v, phy_mode_name[t])) {
                pc->mode = t;
                return true;
            }
        }
        error_setg(errp, "%s: '%s' is not a port mode (rgmii, rmii, sgmii, "
                   "qsgmii, usxgmii, 2500base-x, unset)", name, v);
        return false;
    }
    if (f == PHYF_ADDR && !strcmp(v, "none")) {
        pc->addr = 0xff;            /* no MDIO address: nothing answers */
        return true;
    }
    if (qemu_strtoui(v, NULL, 0, &u) < 0) {
        error_setg(errp, "%s: '%s' is not a number", name, v);
        return false;
    }
    switch (f) {
    case PHYF_ADDR:
        if (u > 31) {
            error_setg(errp, "%s: MDIO address %u is not 0-31 or none", name,
                       u);
            return false;
        }
        pc->addr = u;
        break;
    case PHYF_ID:
        pc->id = u;
        break;
    case PHYF_PMA_ID:
        pc->pma_id = u;
        break;
    case PHYF_PCS_ID:
        pc->pcs_id = u;
        break;
    case PHYF_AN_ID:
        pc->an_id = u;
        break;
    case PHYF_SPEED:
        if (u != 10 && u != 100 && u != 1000 && u != 2500) {
            error_setg(errp, "%s: speed %u is not 10, 100, 1000 or 2500",
                       name, u);
            return false;
        }
        pc->speed = u;
        break;
    }
    return true;
}

static void j784s4_evm_get_phy(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    uintptr_t k = (uintptr_t)opaque;
    char *str = s->phy_str[k >> 16][(k >> 8) & 0xff][k & 0xff];
    char *val = g_strdup(str ? str : "");

    visit_type_str(v, name, &val, errp);
    g_free(val);
}

static void j784s4_evm_set_phy(Object *obj, Visitor *v, const char *name,
                               void *opaque, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    uintptr_t k = (uintptr_t)opaque;
    unsigned c = k >> 16, n = (k >> 8) & 0xff, f = k & 0xff;
    char *val;

    if (!visit_type_str(v, name, &val, errp)) {
        return;
    }
    if (!j784s4_evm_parse_phy(&s->phy[c][n], f, name, val, errp)) {
        g_free(val);
        return;
    }
    /* the CPSW2Gs' phy-gmii-sel (ti,am654) has no SerDes modes */
    if (f == PHYF_MODE && c != TI_J784S4_CPSW_9G &&
        s->phy[c][n].mode > TI_K3_CPSW_MODE_RMII) {
        error_setg(errp, "%s: '%s' is not a port mode of %s (rgmii, rmii)",
                   name, val, phy_cpsw[c].prefix);
        g_free(val);
        return;
    }
    g_free(s->phy_str[c][n][f]);
    s->phy_str[c][n][f] = val;
}

/* The fields given replace the SoC's defaults, before it is realized. */
void j784s4_evm_apply_phys(J784S4EvmMachineState *s)
{
    for (unsigned c = 0; c < TI_J784S4_CPSW_NUM; c++) {
        for (unsigned n = 0; n < phy_cpsw[c].ports; n++) {
            TIJ784S4PhyConf *d = &s->soc.cpsw_phy[c][n];
            TIJ784S4PhyConf *p = &s->phy[c][n];
            char **set = s->phy_str[c][n];

            d->type = set[PHYF_PHY] ? p->type : d->type;
            d->addr = set[PHYF_ADDR] ? p->addr : d->addr;
            d->id = set[PHYF_ID] ? p->id : d->id;
            d->pma_id = set[PHYF_PMA_ID] ? p->pma_id : d->pma_id;
            d->pcs_id = set[PHYF_PCS_ID] ? p->pcs_id : d->pcs_id;
            d->an_id = set[PHYF_AN_ID] ? p->an_id : d->an_id;
            d->speed = set[PHYF_SPEED] ? p->speed : d->speed;
            d->half_duplex = set[PHYF_DUPLEX] ? p->half_duplex :
                             d->half_duplex;
            d->master = set[PHYF_MASTER] ? p->master : d->master;
            d->mode = set[PHYF_MODE] ? p->mode : d->mode;
            if (set[PHYF_PHY] && p->type != TI_K3_CPSW_PHY_NONE &&
                d->addr >= 32) {
                error_report("%s-port%u-phy=%s needs %s-port%u-phy-addr",
                             phy_cpsw[c].prefix, n + 1, set[PHYF_PHY],
                             phy_cpsw[c].prefix, n + 1);
                exit(1);
            }
        }
    }
}

static void j784s4_evm_add_phy_props(ObjectClass *oc)
{
    for (unsigned c = 0; c < TI_J784S4_CPSW_NUM; c++) {
        for (unsigned n = 0; n < phy_cpsw[c].ports; n++) {
            for (unsigned f = 0; f < PHYF_NUM; f++) {
                g_autofree char *name = g_strdup_printf("%s-port%u-%s",
                    phy_cpsw[c].prefix, n + 1, phy_field_name[f]);

                object_class_property_add(oc, name, "string", &str_type_info,
                                          j784s4_evm_get_phy,
                                          j784s4_evm_set_phy, NULL,
                                          PHY_OPAQUE(c, n, f));
            }
        }
    }
    object_class_property_set_description(oc, "cpsw9g-port5-phy",
        "PHY of a CPSW port, <cpsw>-port<n>-phy for cpsw mcu-cpsw, cpsw1 "
        "(port 1) and cpsw9g (1-8): dp83867, vsc8514, base-t, base-t1, "
        "c45-multigig, none (fixed link); with -phy-addr, -phy-id, "
        "-phy-pma-id, -phy-pcs-id, -phy-an-id, -speed, -duplex, -master, "
        "-mode");
    object_class_property_set_description(oc, "cpsw9g-port5-mode",
        "MAC interface of a CPSW port (Linux's phy-mode): rgmii, rmii, and "
        "on cpsw9g sgmii, qsgmii, usxgmii; default rgmii, cpsw9g ports 5-8 "
        "qsgmii");
}

/*
 * The firmware boot path, QEMU standing in for TI's R5 SPL.
 *
 * tispl=<file> is TI's tispl.bin, a FIT (U-Boot's binman output): the
 * configuration "default" names (conf-0 in TI's), its "firmware" (TF-A)
 * and "loadables" (OP-TEE, the DM firmware, the A72 SPL) are copied to
 * their "load" addresses as the R5 SPL's load_simple_fit() does
 * (common/spl/spl_fit.c in TI's U-Boot 11.02.18). Images for another
 * arch than arm64 (the DM firmware, arch "arm32": R5 code) are skipped
 * with a trace line. On a GP device each image starts with TI's x509
 * certificate (DER, 30 82 xx xx 30 82); the R5 SPL's post-process step
 * drops it and so does this, by TI's test (any other image is raw). The configuration's "fdt" goes right behind the
 * loadable whose os is "U-Boot" (spl_fit_append_fdt(): load_addr + size
 * of the stripped image, no alignment); the R5 SPL's /fit-images record
 * in that fdt is not written. The images are QEMU ROM blobs: QEMU's ROM
 * reset handler writes them again at every system reset (TF-A's
 * SYSTEM_RESET reaches qemu_system_reset_request through the DMSC).
 * Every error is fatal.
 */
typedef struct J784S4FitImage {
    char *name;
    const uint8_t *data;        /* in tispl_buf; the fdt: its own copy */
    uint64_t size;
    uint64_t cert;              /* x509 header bytes skipped */
    uint64_t load;
} J784S4FitImage;

static G_NORETURN void j784s4_evm_tispl_fail(const char *file,
                                             const char *fmt, ...)
    G_GNUC_PRINTF(2, 3);

static void j784s4_evm_tispl_fail(const char *file, const char *fmt, ...)
{
    va_list ap;
    char *msg;

    va_start(ap, fmt);
    msg = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    error_report("j784s4-evm: tispl=%s: %s", file, msg);
    g_free(msg);    /* exit() runs no g_autofree: LeakSanitizer saw it */
    exit(1);
}

/*
 * Bytes of TI's x509 certificate at the head of @p, 0 if none: TI's test
 * exactly (TI U-Boot 11.02.18 arch/arm/mach-k3/security.c,
 * ti_secure_cert_detected() l.23-30, ti_secure_cert_length() l.33-38):
 * a certificate starts 30 82 xx xx 30 82 (two SEQUENCEs with 2-byte
 * lengths) and is be16(p + 2) + 4 bytes long. Any other image is raw.
 * A length past the image is "Invalid signing certificate size" in
 * ti_secure_image_check_binary() (l.56-60), and TI loads the image raw.
 */
static uint64_t j784s4_evm_ti_cert_len(const char *file, const char *name,
                                       const uint8_t *p, uint64_t size)
{
    uint64_t len;

    if (size < 6 || p[0] != 0x30 || p[1] != 0x82 ||
        p[4] != 0x30 || p[5] != 0x82) {
        return 0;
    }
    len = lduw_be_p(p + 2) + 4;
    if (len > size) {
        warn_report("j784s4-evm: tispl=%s: image %s: invalid signing "
                    "certificate size (%" PRIu64 " of %" PRIu64 " bytes), "
                    "loaded raw as TI's SPL does", file, name, len, size);
        return 0;
    }
    return len;
}

static uint64_t j784s4_evm_fit_addr(const char *file, const void *fit,
                                    int node, const char *name,
                                    const char *prop)
{
    int len;
    const fdt32_t *p = fdt_getprop(fit, node, prop, &len);

    if (p && len == 4) {
        return fdt32_to_cpu(p[0]);
    }
    if (p && len == 8) {
        return ((uint64_t)fdt32_to_cpu(p[0]) << 32) | fdt32_to_cpu(p[1]);
    }
    j784s4_evm_tispl_fail(file, "image %s has no \"%s\" address", name,
                          prop);
}

/*
 * String (or string list) property @prop of @node, NULL if absent; a value
 * that is empty or doesn't end in NUL is an error (a read past it before).
 */
static const char *j784s4_evm_fit_getstr(const char *file, const void *fit,
                                         int node, const char *prop,
                                         int *lenp)
{
    int len;
    const char *v = fdt_getprop(fit, node, prop, &len);

    if (!v) {
        return NULL;
    }
    if (len < 1 || v[len - 1] != '\0') {
        j784s4_evm_tispl_fail(file, "property %s of %s is not a "
                              "NUL-terminated string", prop,
                              fdt_get_name(fit, node, NULL) ?: "?");
    }
    if (lenp) {
        *lenp = len;
    }
    return v;
}

/* 32-bit cell property @prop of image @name, NULL if absent. */
static const fdt32_t *j784s4_evm_fit_u32(const char *file, const void *fit,
                                         int node, const char *name,
                                         const char *prop)
{
    int len;
    const fdt32_t *v = fdt_getprop(fit, node, prop, &len);

    if (v && len != 4) {
        j784s4_evm_tispl_fail(file, "image %s: \"%s\" is %d bytes, not 4",
                              name, prop, len);
    }
    return v;
}

/* Image @name's payload, its x509 header skipped. */
static void j784s4_evm_fit_image(const char *file, const void *fit,
                                 size_t fit_size, const char *name,
                                 bool is_fdt, J784S4FitImage *img)
{
    int images = fdt_path_offset(fit, "/images");
    int node = images < 0 ? images : fdt_subnode_offset(fit, images, name);
    const uint8_t *data;
    int len;
    uint64_t size, cert;

    if (node < 0) {
        j784s4_evm_tispl_fail(file, "no image %s (%s)", name,
                              fdt_strerror(node));
    }
    data = fdt_getprop(fit, node, "data", &len);
    if (data) {
        size = len;
    } else {
        /* external data: data-position, or data-offset past the FIT */
        const fdt32_t *pos = j784s4_evm_fit_u32(file, fit, node, name,
                                                "data-position");
        const fdt32_t *off = j784s4_evm_fit_u32(file, fit, node, name,
                                                "data-offset");
        const fdt32_t *sz = j784s4_evm_fit_u32(file, fit, node, name,
                                               "data-size");
        uint64_t start;

        if (!sz || (!pos && !off)) {
            j784s4_evm_tispl_fail(file, "image %s has no data", name);
        }
        start = pos ? fdt32_to_cpu(*pos) :
                ROUND_UP(fdt_totalsize(fit), 4) + fdt32_to_cpu(*off);
        size = fdt32_to_cpu(*sz);
        if (start > fit_size || size > fit_size - start) {
            j784s4_evm_tispl_fail(file, "image %s's data lies outside the "
                                  "file", name);
        }
        data = (const uint8_t *)fit + start;
    }
    cert = j784s4_evm_ti_cert_len(file, name, data, size);
    if (cert && cert == size) {
        /* TI's SPL would load nothing and jump to it: refused here */
        j784s4_evm_tispl_fail(file, "image %s: x509 header of %" PRIu64
                              " bytes leaves no payload", name, cert);
    }
    img->name = g_strdup(name);
    img->data = data + cert;
    img->size = size - cert;
    img->cert = cert;
    if (is_fdt) {
        /*
         * TI's fdt-0 has an x509 header too (0x6a3 bytes): libfdt wants
         * the tree 8-aligned, so check (and load) an aligned copy.
         */
        img->data = g_memdup2(img->data, img->size);
        if (img->size < sizeof(struct fdt_header) ||
            fdt_check_header(img->data) ||
            fdt_totalsize(img->data) > img->size) {
            j784s4_evm_tispl_fail(file, "image %s is no device tree", name);
        }
        img->size = fdt_totalsize(img->data);
        img->load = 0;
    } else {
        img->load = j784s4_evm_fit_addr(file, fit, node, name, "load");
    }
}

static const char *j784s4_evm_fit_str(const char *file, const void *fit,
                                      const char *name, const char *prop)
{
    int images = fdt_path_offset(fit, "/images");
    int node = images < 0 ? images : fdt_subnode_offset(fit, images, name);
    const char *v = node < 0 ? NULL :
                    j784s4_evm_fit_getstr(file, fit, node, prop, NULL);

    return v ? v : "";
}

/*
 * Parse tispl= into s->tispl_img[] and return the firmware's entry; the
 * images are placed by j784s4_evm_load_tispl() once memory exists.
 */
static uint64_t j784s4_evm_parse_tispl(J784S4EvmMachineState *s)
{
    const char *file = s->tispl;
    g_autoptr(GError) gerr = NULL;
    const void *fit;
    gsize fit_size;
    int confs, conf, len, err;
    const char *cname, *fw, *fdtname, *lp;
    J784S4FitImage img;
    uint64_t entry, last_uboot_end = 0;
    const char *last_uboot = NULL;

    if (!g_file_get_contents(file, &s->tispl_buf, &fit_size, &gerr)) {
        j784s4_evm_tispl_fail(file, "%s", gerr->message);
    }
    fit = s->tispl_buf;
    err = fit_size < sizeof(struct fdt_header) ? -FDT_ERR_TRUNCATED
                                               : fdt_check_header(fit);
    if (err || fdt_totalsize(fit) > fit_size) {
        j784s4_evm_tispl_fail(file, "not a FIT image (%s)",
                              err ? fdt_strerror(err) : "truncated");
    }
    confs = fdt_path_offset(fit, "/configurations");
    if (confs < 0) {
        j784s4_evm_tispl_fail(file, "no /configurations");
    }
    cname = j784s4_evm_fit_getstr(file, fit, confs, "default", NULL);
    conf = cname ? fdt_subnode_offset(fit, confs, cname)
                 : fdt_first_subnode(fit, confs);
    if (conf < 0) {
        j784s4_evm_tispl_fail(file, "no configuration %s",
                              cname ? cname : "at all");
    }
    cname = fdt_get_name(fit, conf, NULL);
    trace_j784s4_evm_tispl_conf(file, cname);

    fw = j784s4_evm_fit_getstr(file, fit, conf, "firmware", NULL);
    if (!fw) {
        j784s4_evm_tispl_fail(file, "configuration %s has no firmware",
                              cname);
    }
    s->tispl_img = g_array_new(false, false, sizeof(J784S4FitImage));
    j784s4_evm_fit_image(file, fit, fit_size, fw, false, &img);
    {
        int images = fdt_path_offset(fit, "/images");
        int node = fdt_subnode_offset(fit, images, fw);

        entry = fdt_getprop(fit, node, "entry", NULL) ?
                j784s4_evm_fit_addr(file, fit, node, fw, "entry") : img.load;
    }
    g_array_append_val(s->tispl_img, img);

    lp = j784s4_evm_fit_getstr(file, fit, conf, "loadables", &len);
    for (int off = 0; lp && off < len; off += strlen(lp + off) + 1) {
        const char *name = lp + off;
        const char *arch = j784s4_evm_fit_str(file, fit, name, "arch");

        if (!strcmp(name, fw)) {
            continue;   /* already loaded, as spl_fit.c */
        }
        j784s4_evm_fit_image(file, fit, fit_size, name, false, &img);
        if (strcmp(arch, "arm64")) {
            trace_j784s4_evm_tispl_skip(name, arch, img.load);
            g_free(img.name);
            continue;
        }
        g_array_append_val(s->tispl_img, img);
        if (!strcmp(j784s4_evm_fit_str(file, fit, name, "os"), "u-boot") ||
            !strcmp(j784s4_evm_fit_str(file, fit, name, "os"), "U-Boot")) {
            last_uboot = name;
            last_uboot_end = img.load + img.size;
        }
    }

    fdtname = j784s4_evm_fit_getstr(file, fit, conf, "fdt", NULL);
    if (fdtname && last_uboot) {
        j784s4_evm_fit_image(file, fit, fit_size, fdtname, true, &img);
        img.load = last_uboot_end;
        trace_j784s4_evm_tispl_fdt(fdtname, last_uboot, img.load, img.size);
        g_array_append_val(s->tispl_img, img);
    }
    return entry;
}

/*
 * cpu_reset(), then the reset exception's instruction set: an AArch32
 * core whose SCTLR.TE resets to 1 (the R5's CFGTE input, set from the
 * No-boot/Dev-boot pins, j784s4_evm_rom_dev_boot()) takes its reset
 * vector in Thumb state (Arm DDI 0406C B1.8.3).
 */
static void j784s4_evm_reset_cpu_state(CPUState *cs)
{
    ARMCPU *cpu = ARM_CPU(cs);

    cpu_reset(cs);
    if (!is_a64(&cpu->env) && !arm_feature(&cpu->env, ARM_FEATURE_M) &&
        (cpu->reset_sctlr & SCTLR_TE)) {
        cpu_set_pc(cs, cpu->env.regs[15] | 1);
    }
}

/*
 * A system reset on the firmware path (TF-A's PSCI SYSTEM_RESET, by
 * TISCI SYS_RESET to the DMSC) must reset the A72s: CPU 0 back to
 * TF-A's entry at EL3 (rvbar), CPUs 1-7 off (start-powered-off). On the
 * -kernel path arm_load_kernel() registers this; the firmware path does
 * not call it, so without this handler the CPUs kept their state and
 * CPU 0 stayed in TF-A's wait loop after the reset.
 */
static void j784s4_evm_cpu_reset(void *opaque)
{
    j784s4_evm_reset_cpu_state(CPU(opaque));
}

/*
 * Each A72 back to its realize-time state: on the tispl= path CPU 0 at
 * rvbar and CPUs 1-7 off; with the MCU R5F (tiboot3=, mcu-r5f=on) all
 * eight off, since start-powered-off is set for all of them there.
 */
static void j784s4_evm_register_a72_reset(J784S4EvmMachineState *s)
{
    for (int i = 0; i < s->soc.a72_num; i++) {
        qemu_register_reset(j784s4_evm_cpu_reset, &s->soc.a72[i]);
    }
}

/*
 * Each R5 CPU from @first on back to its realize-time state on a system
 * reset: off (start-powered-off) until TISCI releases it again. The DMSC's
 * own reset (ti_dmsc_r5_reset) clears its run state, and these put the
 * vCPUs off with it; without them a released core went on running its old
 * firmware after a reboot while GET_STATUS said halted. The -kernel path
 * gets the same from arm_load_kernel(), which resets every CPU.
 */
static void j784s4_evm_register_r5_reset(J784S4EvmMachineState *s,
                                         int first)
{
    for (int i = first; i < s->r5f_num; i++) {
        qemu_register_reset(j784s4_evm_cpu_reset, &s->soc.r5[i].cpu);
    }
}

/* Check each image lies in RAM and register it as a ROM blob. */
static void j784s4_evm_load_tispl(J784S4EvmMachineState *s)
{
    for (guint i = 0; i < s->tispl_img->len; i++) {
        J784S4FitImage *img = &g_array_index(s->tispl_img, J784S4FitImage, i);
        MemoryRegionSection sec = memory_region_find(get_system_memory(),
                                                     img->load, img->size);
        bool ram = sec.mr && memory_region_is_ram(sec.mr) &&
                   int128_get64(sec.size) == img->size;
        g_autofree char *blob = g_strdup_printf("tispl.%s", img->name);

        if (sec.mr) {
            memory_region_unref(sec.mr);
        }
        if (!ram) {
            j784s4_evm_tispl_fail(s->tispl, "image %s at 0x%" PRIx64
                                  " size 0x%" PRIx64 " is not inside RAM",
                                  img->name, img->load, img->size);
        }
        trace_j784s4_evm_tispl_image(img->name, sec.mr->name, img->load,
                                     img->size, img->cert);
        rom_add_blob_fixed_as(blob, img->data, img->size, img->load,
                              &address_space_memory);
    }
}

/*
 * After a MAIN-domain reset the A72s are off. On the chip the MCU side
 * starts them again with TISCI (TRM 5.3.7.4: "MCU_R5FSS can ... begin
 * re-configuring the MAIN domain"); on tiboot3= that is left to the
 * guest's MCU software (a SET_DEVICE ON of an A72 core starts it, as at
 * boot). tispl= has no R5 SPL to do it: the stand-in (a choice made for
 * him) is what TI's R5 SPL did at boot: tispl.bin's images copied to
 * their load addresses again and A72 core 0 started at TF-A's entry.
 * mcu-r5f=on is left to the guest's R5 software in the same way.
 *
 * -kernel (bare-kernel or not): no boot software is modelled that could
 * restart the A72s, so by default they stay off, as on the chip with no
 * MCU software. Choices made here: a warn_report
 * on stderr at each MAIN reset on this path, naming the cause from
 * RESET_SRC_STAT, so a SIL run does not look like a silent hang; and the
 * machine property main-reset-kernel=halt|restart (default halt). With
 * restart the stand-in is the tispl= one's: the kernel loader's images in
 * DDR (kernel, initrd, dtb, QEMU's boot stub) written again from QEMU's
 * ROM list (only the ROMs arm_load_kernel() registered, by their
 * registration numbers: -device loader images and any other ROM in DDR
 * are not touched), then each A72 reset as a
 * system reset does after arm_load_kernel() (core 0 at the image's
 * entry, the others off for PSCI CPU_ON). The RAM around the images is
 * not touched.
 */
static void j784s4_evm_main_reset_done(void *opaque)
{
    J784S4EvmMachineState *s = opaque;

    if (s->tispl_img) {
        for (guint i = 0; i < s->tispl_img->len; i++) {
            J784S4FitImage *img = &g_array_index(s->tispl_img,
                                                 J784S4FitImage, i);

            address_space_write(&address_space_memory, img->load,
                                MEMTXATTRS_UNSPECIFIED, img->data,
                                img->size);
        }
        for (int i = 0; i < s->soc.a72_num; i++) {
            cpu_reset(CPU(&s->soc.a72[i]));
        }
    } else if (s->kernel_path) {
        uint32_t src = s->soc.main_last_rst_src;
        const char *cause =
            src & TI_J784S4_RST_SRC_PORZ_PIN ?
                "PORz pin (PMIC nRSTOUT_SOC, e.g. an ESM_SOC error)" :
            src & TI_J784S4_RST_SRC_SW_MAIN_POR ?
                "software MAIN POR (WKUP CTRL_MMR POR_RST_CTRL)" :
            src & TI_J784S4_RST_SRC_SW_MAIN_WARMRST ?
                "software MAIN warm reset (WKUP CTRL_MMR MAIN_WARM_RST_CTRL)" :
                "not known";

        if (s->main_reset_restart) {
            warn_report("j784s4-evm: the MAIN domain was reset (cause: %s); "
                        "main-reset-kernel=restart: the A72s start the "
                        "kernel again from its entry", cause);
            for (int i = 0; i < ARRAY_SIZE(s->ddr_size); i++) {
                if (s->ddr_size[i]) {
                    rom_reload_range(&address_space_memory, s->ddr_base[i],
                                     s->ddr_size[i], s->kernel_rom_first,
                                     s->kernel_rom_end);
                }
            }
            for (int i = 0; i < s->soc.a72_num; i++) {
                arm_load_kernel_cpu_reset(&s->soc.a72[i]);
            }
        } else {
            warn_report("j784s4-evm: the MAIN domain was reset (cause: %s); "
                        "no boot software is modelled to restart the A72s, "
                        "they stay off as on the chip without MCU software "
                        "(main-reset-kernel=restart starts the kernel "
                        "again)", cause);
        }
    } else if (!s->tiboot3 && !s->mcu_r5f) {
        /*
         * No -kernel, tiboot3=, tispl= or mcu-r5f=on (e.g. -device
         * loader images only): no boot software is modelled to restart
         * the A72s; say so.

         */
        qemu_log_mask(LOG_UNIMP, "j784s4-evm: the MAIN domain was reset; "
                      "no boot software is modelled to restart the A72s "
                      "(no -kernel, tiboot3=, tispl= or mcu-r5f=on), they "
                      "stay off\n");
    }
}

static char *j784s4_evm_get_main_reset_kernel(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->main_reset_restart ?
                    "restart" : "halt");
}

static void j784s4_evm_set_main_reset_kernel(Object *obj, const char *v,
                                             Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    if (!strcmp(v, "halt")) {
        s->main_reset_restart = false;
    } else if (!strcmp(v, "restart")) {
        s->main_reset_restart = true;
    } else {
        error_setg(errp, "main-reset-kernel=%s: halt or restart", v);
    }
}

/*
 * bootmode=: the boot pins as the ROM sees them, as CTRLMMR_WKUP_DEVSTAT
 * and CTRLMMR_MAIN_DEVSTAT reset values. Bit fields: TRM SPRUJ52E
 * section 4.3.2, Tables 4-7 (MAIN BOOTMODE: bit 0 primary boot mode B,
 * bits 3:1 backup mode, bits 6:4 primary config, 7 backup config) and 4-8
 * (primary mode: B, MCU pins 5:3; OSPI 0 001, QSPI 0 010, xSPI 0 011,
 * UART 0 111, MMC/SD 1 000, eMMC 1 001); WKUP_DEVSTAT bits 7:3 MCU boot
 * source, 2:0 HFOSC0 (000 = 19.2 MHz, the EVM's), 6 MCU only (0), from
 * TI's register workbook (J784S4_Registers_Public_20250808.xlsx, sheet
 * 77, CTRL_MMR_CFG0_WKUP_DEVSTAT / _MAIN_DEVSTAT). The SPL decodes them
 * in arch/arm/mach-k3/j784s4/j784s4_init.c l.615-690 (TI U-Boot
 * 11.02.18): bootmode = WKUP[5:3] | MAIN[0] << 4; MMC/SD with MAIN bit 6
 * = 1 is MMC2 (main_sdhci1, the SD slot); eMMC is MMC1 (main_sdhci0).
 * Backup mode none (bits 3:1 = 0), POST pins 00 (POST option 1).
 * The table's wkup value is the MCU_BOOTMODE pins (9:0), main the
 * BOOTMODE pins (7:0): bootmode=X is mcu-bootmode=wkup,main-bootmode=main.
 * mcu-bootmode= and main-bootmode= set the raw pins (TRM SPRUJ52E Tables
 * 4-2 to 4-11) and win over bootmode= for the pins they give.
 */
typedef struct J784S4BootMode {
    const char *name;
    uint32_t wkup;
    uint32_t main;
} J784S4BootMode;

/* HW-VERIFY(board): the EVM's boot switches give MCU_BOOTMODE[2:0] = 000 (HFOSC0 19.2 MHz), POST pins MCU_BOOTMODE[9:8] = 00 and no backup boot mode (BOOTMODE[3:1] = 000), so bootmode=sd is MCU_BOOTMODE 000h with BOOTMODE 41h and bootmode=emmc is 008h with 01h; TI: TRM SPRUJ52E 4.3.2 Tables 4-2 to 4-9 define the pins and TI U-Boot's j784s4_init.c decodes them, but the EVM's switch table for each boot mode (user guide SPRUJ62) is not held; check: set the EVM's switches for SD boot and for eMMC boot as its user guide says and read CTRLMMR_WKUP_DEVSTAT at 0x43000030 and CTRLMMR_MAIN_DEVSTAT at 0x00100030 (U-Boot md.l 0x43000030 1 and md.l 0x00100030 1); the low 10 and low 8 bits equal to the model's values mean it is right, other backup-mode or oscillator bits are the board's to copy with mcu-bootmode= and main-bootmode= */
static const J784S4BootMode j784s4_evm_bootmodes[] = {
    { "emmc",   1 << 3, 0x01 },
    { "sd",     0 << 3, 0x41 },
    { "ospi",   1 << 3, 0x00 },
    { "qspi",   2 << 3, 0x00 },
    { "xspi",   3 << 3, 0x00 },
    { "uart",   7 << 3, 0x00 },
    { "noboot", 7 << 3, 0x01 },
};

/*
 * The boot media the pins select, as TI's ROM reads them: MCU Only (MCU
 * 6) = 0, primary mode B (BOOTMODE 0) and A (MCU 5:3), Table 4-8, backup
 * BOOTMODE 3:1, Table 4-9; MCU Only = 1, Table 4-6 (backup assigned per
 * primary; B-A combinations the table does not list are "reserved").
 */
static const char *const j784s4_boot_primary[16] = {
    "hyperflash", "ospi", "qspi", "xspi", "ethernet-rgmii", "serial-nand",
    "i2c", "uart", "mmc-sd", "emmc", "usb", "fast-xspi", "ethernet-rmii",
    "pcie", "spi", "noboot",
};
static const char *const j784s4_boot_backup[8] = {
    "none", "usb-dfu", "reserved", "uart", "ethernet", "mmc-sd", "spi", "i2c",
};

static void j784s4_evm_boot_decode(uint32_t mcu, uint32_t main,
                                   const char **primary, const char **backup)
{
    unsigned a = (mcu >> 3) & 7, b = main & 1;

    if (!(mcu & BIT(6))) {
        *primary = j784s4_boot_primary[b << 3 | a];
        *backup = j784s4_boot_backup[(main >> 1) & 7];
        return;
    }
    /* Table 4-6: B pin is MCU only's "Primary Boot Mode B" (BOOTMODE 0) */
    switch (b << 3 | a) {
    case 0x0: *primary = "hyperflash"; *backup = "uart"; break;
    case 0x1: *primary = "ospi"; *backup = "uart"; break;
    case 0x2: *primary = "qspi"; *backup = "uart"; break;
    case 0x3: *primary = "xspi"; *backup = "uart"; break;
    case 0x4: *primary = "ethernet-rgmii"; *backup = "i2c"; break;
    case 0x5: *primary = "serial-nand"; *backup = "i2c"; break;
    case 0x6: *primary = "i2c"; *backup = "uart"; break;
    case 0x7: *primary = "uart"; *backup = "i2c"; break;
    case 0xc: *primary = "ethernet-rmii"; *backup = "i2c"; break;
    case 0xe: *primary = "spi"; *backup = "uart"; break;
    case 0xb: *primary = "fast-xspi"; *backup = "uart"; break;
    default: *primary = "reserved"; *backup = "none"; break;
    }
}

static void j784s4_evm_apply_bootmode(J784S4EvmMachineState *s)
{
    const char *mode = s->bootmode ? s->bootmode :
                       (s->tispl || s->tiboot3 ? "emmc" : NULL);
    const char *primary, *backup;
    uint32_t mcu = 0, main = 0;

    if (mode) {
        size_t i;

        for (i = 0; i < ARRAY_SIZE(j784s4_evm_bootmodes); i++) {
            if (!strcmp(mode, j784s4_evm_bootmodes[i].name)) {
                mcu = j784s4_evm_bootmodes[i].wkup;
                main = j784s4_evm_bootmodes[i].main;
                break;
            }
        }
        if (i == ARRAY_SIZE(j784s4_evm_bootmodes)) {
            error_report("j784s4-evm: bootmode=%s unknown (emmc, sd, ospi, "
                         "qspi, xspi, uart, noboot)", mode);
            exit(1);
        }
    }
    /* without either, the pins read 0 (the -kernel path, as before) */
    if (s->mcu_bootmode_set) {
        mcu = s->mcu_bootmode;
    }
    if (s->main_bootmode_set) {
        main = s->main_bootmode;
    }
    s->soc.mcu_bootmode = mcu;
    s->soc.main_bootmode = main;
    j784s4_evm_boot_decode(mcu, main, &primary, &backup);
    trace_j784s4_evm_bootmode(mode ? mode : "-", mcu, main, primary, backup);
}

/*
 * The ROM stand-in's boot device (TRM SPRUJ52E 4.3): its image is always
 * the tiboot3= file, whatever medium the pins name (the model reads no
 * medium). The pins decide whether the ROM boots: No-boot/Dev-boot
 * (4.3.3: "ROM code is bypassed") and a reserved MCU-only mode with no
 * backup leave the R5 in reset; any other mode boots tiboot3= as the
 * primary mode (boot index 0).
 */
static bool j784s4_evm_rom_boots(J784S4EvmMachineState *s)
{
    const char *primary, *backup;

    j784s4_evm_boot_decode(s->soc.mcu_bootmode, s->soc.main_bootmode,
                           &primary, &backup);
    if (!strcmp(primary, "noboot") || !strcmp(primary, "reserved")) {
        warn_report("j784s4-evm: boot pins select %s: the ROM does not "
                    "boot tiboot3=, the MCU R5 stays in reset", primary);
        return false;
    }
    return true;
}

/*
 * No-boot/Dev-boot (TRM SPRUJ52E 4.3.3 Table 4-12, MCU Only = 0, primary
 * B 1, A 111): the ROM leaves the MCU R5FSS0 as BOOTMODE[7:4] say.
 * BOOTMODE[6] = 1 forces the pair split (0: the eFuse decides,
 * r5-lockstep=); BOOTMODE[5] = 1 gives it Thumb reset vectors (SCTLR.TE
 * resets to 1, the R5's CFGTE input), 0 Arm. The cores stay in reset
 * (No-boot's branch-to-self is not modelled); mcu-r5f=on with -device
 * loader stands in for the debugger that loads them. BOOTMODE[4] = 1
 * (No boot) leaves every PLL at its reset, unlocked (j784s4_no_boot()
 * in ti-j784s4.c); 0 (Dev boot) has them as TI's firmware sets them.
 */
/* HW-VERIFY(boot): in No-boot/Dev-boot, BOOTMODE[5] = 1 sets SCTLR.TE of both MCU R5FSS0 cores at reset (exceptions, reset included, taken in Thumb state) and BOOTMODE[6] = 1 starts the pair split also on a part fused lockstep-capable; TI: TRM SPRUJ52E 4.3.3 Table 4-12 names the fields "MCU R5 reset vectors: 0 ARM, 1 Thumb" and "0 split/lockstep from eFuse, 1 MCU R5 forced to split", silent on whether the vectors setting is SCTLR.TE (CFGTE) or both cores; check: EVM with BOOTMODE B 1, MCU_BOOTMODE A 111 and BOOTMODE[6:4] = 010, attach CCS to MCU R5FSS0 core 0 and core 1, read CP15 SCTLR (MRC p15,0,r0,c1,c0,0): bit 30 set on both means the model is right; with BOOTMODE[6] = 1 on a lockstep-capable part read MCU_SEC_MMR CLSTR0_CFG 0x45A50040 bit 0 = 0 (split) */
static void j784s4_evm_rom_dev_boot(J784S4EvmMachineState *s)
{
    const char *primary, *backup;
    uint32_t main = s->soc.main_bootmode;

    j784s4_evm_boot_decode(s->soc.mcu_bootmode, main, &primary, &backup);
    if (strcmp(primary, "noboot")) {
        return;
    }
    if (main & BIT(6)) {
        s->rom_r5_split |= BIT(0);
    }
    for (int i = 0; i < 2 && i < s->r5f_num; i++) {
        if (main & BIT(5)) {
            s->soc.r5[i].cpu.reset_sctlr |= SCTLR_TE;
        }
    }
    ti_dmsc_set_r5_rom_split(&s->soc.dmsc, s->rom_r5_split);
}

/*
 * tiboot3=<file>: a stand-in for TI's ROM, which is not public.
 * tiboot3.bin is an X.509 certificate (DER) followed by its components;
 * the certificate's extension 1.3.6.1.4.1.294.1.9 (ext_boot_info: U-Boot's
 * tools/binman/btool/openssl.py) lists them in file order as SEQUENCEs of
 * compType, bootCore, compOpts, destAddr, compSize, shaType, shaValue.
 * The ROM copies the R5 SPL (compType 1, bootCore 16: MCU R5FSS0 core 0)
 * and the SBL's memory load sections (compType 0x11) to their destAddrs in
 * MCU MSRAM 0x41c00000-0x41cbffff and starts the R5 at the SPL (in Thumb
 * state with compOpts bit 0); an image with only the older Boot Info
 * extension (1.3.6.1.4.1.294.1.1) is booted from it; it hands the system
 * firmware and its data (types 2, 18, 3) to the SMS, which the machine's C
 * DMSC model stands in for, so they are skipped. The ROM's boot data, read
 * by the SPL's store_boot_info_from_rom() (j784s4_init.c), is written too:
 * "EXTBOOT" and the component count at ROM_EXTENDED_BOOT_DATA_INFO and the
 * boot index (0, primary boot mode) at CONFIG_SYS_K3_BOOT_PARAM_TABLE_INDEX.
 * Not checked: signatures and hashes (GP images; an HS image would need
 * its SPL authenticated, which TI's ROM does with keys only the chip has).
 */
/* HW-VERIFY(boot): before it starts the R5 SPL the ROM writes its extended boot data to MCU SRAM: the string "EXTBOOT" with the component count at 0x41CFDB00 and the boot index (0 for the primary boot mode) at 0x41CFDBFC; TI: silent on the addresses (the ROM is not public; TRM 4.5 describes the X.509 image, not where the ROM leaves its boot data); taken from TI U-Boot 11.02.18 arch/arm/mach-k3/include/mach/j784s4_hardware.h (ROM_EXTENDED_BOOT_DATA_INFO), CONFIG_SYS_K3_BOOT_PARAM_TABLE_INDEX and store_boot_info_from_rom() in j784s4_init.c; check: JTAG on the MCU R5 core 0 (CCS), halt at the R5 SPL's entry 0x41C00000 right after power-on from the primary boot mode and read 12 bytes at 0x41CFDB00 and 4 at 0x41CFDBFC: "EXTBOOT" 00 plus the component count of tiboot3.bin, and 0, mean the model is right; repeat after forcing the backup boot mode to see the index 1 */
#define J784S4_ROM_EXTBOOT_DATA     0x41cfdb00  /* j784s4_hardware.h */
#define J784S4_ROM_BOOT_INDEX       0x41cfdbfc  /* mach-k3/Kconfig */
#define J784S4_TIBOOT3_SBL          1
#define J784S4_TIBOOT3_SBL_DATA     0x11
#define J784S4_TIBOOT3_SYSFW        2
#define J784S4_TIBOOT3_CORE_MCU_R5  16

/*
 * TRM SPRUJ52E 4.7.3 Table 4-84: MCU_MSRAM0 0x41C00000-0x41CBFFFF is the
 * only memory for the boot image (ATCM and MSMC are not powered up, BTCM
 * and 0x41CC0000-0x41CFFFFF are the ROM's own); 4.5.5.6: the SBL's
 * memory load sections must fall in the range the ROM allows too.
 */
#define J784S4_ROM_LOAD_BASE        0x41c00000ULL
#define J784S4_ROM_LOAD_END         0x41cc0000ULL

/*
 * The ROM's boot parameter tables (TRM SPRUJ52E 4.4, 4.7.2 Table 4-82):
 * the active table's index (4 bytes) followed by table 0 and table 1
 * (512 bytes each). Each table: the common header of Table 4-58 (length,
 * checksum 0 = not checked, peripheral id of Table 4-59, timeout, magic
 * 0x01AD0911, six 40-byte PLL configs) and from byte 256 the mode's part
 * with TI's defaults and the "from pins" values of section 4.3. The
 * stand-in fills table 0 for the primary mode and table 1 for the backup
 * mode; the index is 0 when the primary mode booted from its read
 * address 0, else 1 (j784s4_evm_rom_boot_medium()).
 */
/* HW-VERIFY(boot): the ROM's boot parameter tables 0 and 1 follow its table index directly, at 0x41CFDC00 and 0x41CFDE00, and hold the primary mode's and the backup mode's table; their timeout reads 0 and their six PLL configs 0; TI: TRM 4.7.2 Table 4-82 gives the order and sizes (index 4, table 0 512, table 1 512) but leaves the addresses blank, 4.4.1 does not give the timeout per mode, 4.4.2 the PLL entries are the ROM's; the index address is TI U-Boot's CONFIG_SYS_K3_BOOT_PARAM_TABLE_INDEX; check: JTAG on MCU R5 core 0 halted at 0x41C00000 after power-on from eMMC boot: read 0x41CFDC00 (expect length, 0, 101, 0, then 0x01AD0911 at +12) and 0x41CFDD00 (port 0, eMMC 1), and the timeout at +8 and the PLL configs at +16 for what the model leaves 0 */
/* HW-VERIFY(boot): in the OSPI/QSPI/SPI table (TRM Table 4-67) the "from pins" fields Mode on, clkRecovery, Internal Clk and notDAC read 0, 0, 1 and 0, and the CS read delay is 0x01010101 for SPI's read 0x03 and 0x08080808 for OSPI's 0x8B and QSPI's 0x6B; the UART table's Port (Table 4-72) and the SPI table's Port are the BOOTMODE pin's value (MCU_UART0 0, WKUP_UART0 1; SPI port 0/1); TI: Table 4-67 says "From pins" or "0x08080808 or 0x01010101 ... based on the read command" without the values, 4.3.16 Table 4-50 names the UARTs, not their port numbers; check: JTAG as above after OSPI, SPI and UART boots, read 0x41CFDD00 to 0x41CFDD38 */
/* HW-VERIFY(boot): the I2C table (TRM Table 4-66) reads Mode 0x4E (master) and Dev Addr 0, and its Busy Timeout 8000 (1 ms in microseconds, Q3) when BOOTMODE 6 = 0 or I2C is the backup mode, else 0; the Hyperflash table (Table 4-73) Csel 0 and nCsel 1; the Ethernet table (Table 4-69) for RGMII reads Clock out enable 0x11, Clk out freq 0x20 and RMII Clk In 0x61, for RMII Phy Query 0x31, Speed and Duplex 0, the Debug array empty with Debug len 0, and the backup mode's table (BOOTMODE 7 = 1, RMII with an external clock) 0x11 and 0x61; TI: the tables say "From Pins" for these fields, but 4.3.10 Table 4-35 has no master/slave pin, 4.3.4 Table 4-13 says only that one chip select is the supported configuration, 4.3.13 Tables 4-41 and 4-42 give no MCU_CLKOUT pin for RGMII nor a PHY query pin for RMII, Table 4-69 gives Speed and Duplex no default and the Debug array only as "SOC ID up to size available", and 4.4.1 the I2C backup mode no config pin; check: JTAG on MCU R5 core 0 halted at 0x41C00000 after a boot from an I2C EEPROM (BOOTMODE 6 = 0 and 1), a Hyperflash, and a TFTP server over RGMII and over RMII, read 0x41CFDD00 to 0x41CFDDFF (table 0's mode part) and compare */
#define J784S4_ROM_PARAM_TABLE(n)   (0x41cfdc00 + (n) * 0x200)
#define J784S4_ROM_PARAM_SIZE       0x200
#define J784S4_ROM_PARAM_MAGIC      0x01ad0911
#define J784S4_ROM_MMCSD_FS         0x1144d091
#define J784S4_ROM_MMCSD_RAW        0x1144c180

/* Table 4-59: the peripheral id of each mode j784s4_evm_boot_decode() names */
static const struct {
    const char *mode;
    uint16_t id;
} j784s4_rom_periph_ids[] = {
    { "ethernet", 20 }, { "ethernet-rgmii", 21 }, { "ethernet-rmii", 22 },
    { "pcie", 30 }, { "i2c", 40 }, { "spi", 50 }, { "uart", 60 },
    { "usb", 70 }, { "usb-dfu", 70 }, { "qspi", 80 }, { "ospi", 85 },
    { "hyperflash", 90 }, { "mmc-sd", 100 }, { "emmc", 101 },
    { "serial-nand", 150 }, { "fast-xspi", 160 },
};

/*
 * One boot parameter table for @mode, the BOOTMODE pins @pins; @backup:
 * the backup mode's table, whose one config pin is BOOTMODE 7 (TRM 4.3,
 * "(7)" in the tables) where the primary mode's are BOOTMODE 6:4.
 * @mac: the fused MAC address (the Ethernet table's). False when Table
 * 4-59 gives the mode no id (xSPI): no table.
 */
/* HW-VERIFY(boot): in Fast-xSPI boot the ROM's boot parameter table (id 160) holds Table 4-68 with port 0, mode on 0, instruction, address and data widths 8, address size 24, mode 0, CSEL 0, read command 0xEE, mode byte 0, 20 dummy cycles, clkRecovery 0, dqsEnable 0, ddrEnable 1, module frequency 0, bus frequency 100000 kHz, delay 0x08080808, SFDP 1, tap delay 0xFFFFFFFF, internal clock 0, indac 0, read addresses 0 and 0x400000; TI: TRM SPRUJ52E 4.4.6 Table 4-68 gives the defaults and marks mode on, the widths, CSEL, read command, dummy cycles, clkRecovery, ddrEnable, bus frequency, SFDP, internal clock and indac "From Pins", while 4.3.9 gives Fast-xSPI no pins (Tables 4-32/4-33 all don't care) and says only 8D-8D-8D, SFDP, 100 MHz with the PHY tuned and 20 dummy cycles; 0xEE pairs with 20 dummy cycles in 4.3.8; TI is silent on the table after a fall-back to non-PHY xSPI and on the tap delay the ROM writes back after its scan (left 0xFFFFFFFF); check: on the EVM with Fast-xSPI pins (MCU_BOOTMODE 018h, BOOTMODE 01h) and TI's OSPI NOR image with the tuning data in its last sector, halt MCU R5 core 0 at 0x41C00000 in CCS and read 0x41CFDC00..0x41CFDD32 */
static bool j784s4_evm_rom_param_table(uint8_t *t, const char *mode,
                                       uint32_t pins, bool backup,
                                       const uint8_t *mac)
{
    unsigned b6 = (pins >> (backup ? 7 : 6)) & 1;
    unsigned b5 = backup ? 0 : (pins >> 5) & 1;
    unsigned b4 = backup ? 0 : (pins >> 4) & 1;
    uint16_t len = 256;
    size_t i;

    for (i = 0; i < ARRAY_SIZE(j784s4_rom_periph_ids); i++) {
        if (!strcmp(mode, j784s4_rom_periph_ids[i].mode)) {
            break;
        }
    }
    if (i == ARRAY_SIZE(j784s4_rom_periph_ids)) {
        return false;
    }
    memset(t, 0, J784S4_ROM_PARAM_SIZE);
    stw_le_p(t + 4, j784s4_rom_periph_ids[i].id);
    stl_le_p(t + 12, J784S4_ROM_PARAM_MAGIC);

    if (!strcmp(mode, "mmc-sd") || !strcmp(mode, "emmc")) {
        /* Table 4-71; pins: 4.3.11 Table 4-37, 4.3.12 Table 4-39 */
        static const char fname[] = "\\tiboot3.bin";
        bool emmc = !strcmp(mode, "emmc");

        t[256] = b6;                            /* port */
        t[257] = emmc;
        t[258] = emmc;                          /* bootAck */
        t[259] = emmc;                          /* media: 1 MMC, 0 auto */
        t[260] = emmc ? 8 : (b5 ? 1 : 0);       /* busWidth, 0 = port max */
        t[261] = emmc;                          /* bootAlt */
        t[262] = b6 ? 0x33 : 0x18;              /* sigVolt */
        stl_le_p(t + 272, 40000);               /* respTimeout, ms Q3 */
        for (size_t k = 0; k < sizeof(fname) - 1; k++) {
            stw_le_p(t + 276 + 2 * k, fname[k]);    /* UTF-16 */
        }
        stl_le_p(t + 404, !emmc && b4 ? J784S4_ROM_MMCSD_RAW :
                                        J784S4_ROM_MMCSD_FS);
        stl_le_p(t + 428, 0x400000);            /* raw offset 1 */
        len = 440;
    } else if (!strcmp(mode, "ospi") || !strcmp(mode, "qspi") ||
               !strcmp(mode, "spi")) {
        /* Table 4-67; pins: 4.3.5-4.3.7 Tables 4-16, 4-19, 4-22 */
        bool spi = !strcmp(mode, "spi"), qspi = !strcmp(mode, "qspi");

        t[256] = spi ? b6 : qspi ? !b6 : 0;     /* QSPI: 0 = MCU_OSPI1 */
        t[258] = 1;                             /* instruction width */
        t[259] = 1;                             /* address width */
        t[260] = spi ? 1 : qspi ? 4 : 8;        /* data width */
        t[261] = 24;                            /* address bits */
        t[262] = spi && b5 ? 3 : 0;             /* SPI mode 0 / 3 */
        t[263] = b4;                            /* CSEL */
        t[264] = spi ? 0x03 : qspi ? 0x6b : 0x8b;   /* read command */
        t[266] = spi ? 0 : 8;                   /* dummy cycles */
        stl_le_p(t + 272, spi ? 4156 : 33000);  /* bus kHz */
        stl_le_p(t + 276, spi ? 0x01010101 : 0x08080808);
        stl_le_p(t + 280, 0xffffffff);          /* tap delay: scan */
        stl_le_p(t + 284, 1);                   /* internal clock */
        stl_le_p(t + 300, spi ? 0x4000 : 0x400000); /* read addr 1 */
        len = 312;
    } else if (!strcmp(mode, "fast-xspi")) {
        /*
         * Table 4-68; 4.3.9: Fast-xSPI's pins are all don't care, its
         * "From Pins" fields are the 8D-8D-8D SFDP boot 4.3.9 describes
         * (read 0xEE, 20 dummy cycles, 100 MHz once the PHY is tuned).
         */
        t[258] = 8;                             /* instruction width */
        t[259] = 8;                             /* address width */
        t[260] = 8;                             /* data width */
        t[261] = 24;                            /* address size */
        t[264] = 0xee;                          /* read command */
        t[266] = 20;                            /* dummy cycles */
        t[269] = 1;                             /* ddrEnable */
        stl_le_p(t + 272, 100000);              /* bus kHz */
        stl_le_p(t + 276, 0x08080808);          /* delay (not 0x03) */
        t[280] = 1;                             /* SFDP parser */
        stl_le_p(t + 282, 0xffffffff);          /* tap delay: scan */
        stl_le_p(t + 302, 0x400000);            /* read addr 1 */
        len = 306;
    } else if (!strcmp(mode, "uart")) {
        /* Table 4-72; pins: 4.3.16 Table 4-50 (BOOTMODE 4, 7 as backup) */
        t[256] = 0x49;                          /* magic */
        t[257] = 0x3f;                          /* XMODEM */
        t[260] = 10;                            /* max error count */
        t[261] = 3;                             /* ack timeout, s */
        t[262] = 20;                            /* char timeout, ms */
        stl_le_p(t + 264, backup ? b6 : (pins >> 4) & 1);
        stl_le_p(t + 268, 48000);               /* module ref clock kHz */
        stl_le_p(t + 272, 115200);
        t[277] = 8;                             /* data bits */
        t[278] = 2;                             /* stop bits Q7.1: 1 */
        t[280] = 16;                            /* oversample */
        t[281] = 0xb7;                          /* magic 2 */
        len = 282;
    } else if (!strcmp(mode, "i2c")) {
        /* Table 4-66; pins: 4.3.10 Table 4-35 (backup: none) */
        t[257] = 0x4e;                          /* master */
        stw_le_p(t + 264, 400);                 /* bus kHz */
        stw_le_p(t + 266, 0x50 | b4);           /* EEPROM address */
        stw_le_p(t + 272, 0x8000);              /* read offset 1 */
        /* BOOTMODE 6 = 0: bus reset after 1 ms, in us Q3 */
        stw_le_p(t + 280, !backup && b6 ? 0 : 1000 << 3);
        len = 282;
    } else if (!strcmp(mode, "hyperflash")) {
        /* Table 4-73; pins: 4.3.4 Table 4-13 (one chip select) */
        t[259] = 1;                             /* nCsel */
        stl_le_p(t + 268, b6 ? 166666 : 83333); /* bus kHz */
        stl_le_p(t + 288, 0x400000);            /* read offset 1 */
        len = 300;
    } else if (!strncmp(mode, "ethernet", 8)) {
        /*
         * Table 4-69; pins: 4.3.13 Tables 4-41 (RGMII), 4-42 (RMII), 4-43
         * (backup, BOOTMODE 7: 0 RGMII internal delay, 1 RMII external
         * clock)
         */
        static const char vendor[] = "TI K3 Bootp Boot";
        bool rmii = !strcmp(mode, "ethernet-rmii") ||
                    (!strcmp(mode, "ethernet") && b6);

        t[259] = rmii ? 2 : backup ? 0 : b5;    /* interface */
        t[261] = rmii && !backup && b6 ? 0x10 : 0x11;   /* MCU_CLKOUT */
        t[262] = rmii ? 0x21 : 0x20;            /* 50 / 25 MHz */
        t[263] = rmii && !backup && b5 ? 0x60 : 0x61;   /* RMII clock */
        t[264] = 0x01;                          /* port enable */
        t[265] = !rmii && !backup && b4 ? 0x30 : 0x31;  /* PHY query */
        t[268] = 1;                             /* BOOTP */
        stw_le_p(t + 270, 4000);                /* BOOTP timeout, ms */
        stw_le_p(t + 272, 1000);                /* TFTP timeout, ms */
        stw_le_p(t + 274, 10);                  /* BOOTP retries */
        stw_le_p(t + 276, 10);                  /* TFTP retries */
        memcpy(t + 280, mac, 6);                /* from the eFuse */
        memcpy(t + 300, vendor, sizeof(vendor) - 1);
        t[320] = 1;                             /* RFC 1700: Ethernet */
        memcpy(t + 321, mac, 6);
        t[329] = 7;                             /* client ID length */
        len = 512;
    }
    stw_le_p(t, len);
    return true;
}

/* One write of the ROM stand-in, held until its boot attempt boots */
typedef struct J784S4RomPut {
    char *name;
    void *data;
    size_t len;
    hwaddr addr;
} J784S4RomPut;

/*
 * tiboot3=medium: one boot attempt of the ROM stand-in (TRM SPRUJ52E
 * 4.1.2: "A backup mode is tried if primary boot mode fails"; 4.2.3
 * Figure 4-2). @soft: a refused or unparsable image is a warning that
 * marks the attempt @failed, and the next boot source is tried; what
 * the attempt writes is @staged and written only when it boots. @index
 * is the boot index written at 0x41CFDBFC (4.7.2 Table 4-82, the active
 * parameter table) and @read the active read address of the medium's
 * table (Table 4-67 Read Index, Table 4-71 RawIndex: 0 or 1).
 */
static struct {
    bool soft;
    bool failed;
    GPtrArray *staged;
    bool backup;
    uint32_t index;
    uint32_t read;
    bool uart_backup;
} j784s4_rom_try;

static void j784s4_rom_put_free(gpointer p)
{
    J784S4RomPut *w = p;

    g_free(w->name);
    g_free(w->data);
    g_free(w);
}

/*
 * What the ROM stand-in writes to on-chip memory: ROM blobs while the
 * machine is built (put back at each reset), plain writes once it runs
 * (UART boot, TRM 4.6.9: the image comes after reset); during a
 * tiboot3=medium attempt, staged until it boots.
 */
static void j784s4_evm_rom_put(const char *name, const void *data,
                               size_t len, hwaddr addr)
{
    if (j784s4_rom_try.staged) {
        J784S4RomPut *w = g_new(J784S4RomPut, 1);

        w->name = g_strdup(name);
        w->data = g_memdup2(data, len);
        w->len = len;
        w->addr = addr;
        g_ptr_array_add(j784s4_rom_try.staged, w);
        return;
    }
    if (phase_check(PHASE_MACHINE_READY)) {
        address_space_write_rom(&address_space_memory, addr,
                                MEMTXATTRS_UNSPECIFIED, data, len);
    } else {
        rom_add_blob_fixed(name, data, len, addr);
    }
}

/*
 * The active read address (0 or 1) in @mode's parameter table: Table
 * 4-67 Read Index (byte 292), Table 4-68 (byte 294), Table 4-71
 * RawIndex (byte 416).
 */
static void j784s4_evm_rom_read_index(uint8_t *t, const char *mode,
                                      uint32_t read)
{
    if (!strcmp(mode, "mmc-sd") || !strcmp(mode, "emmc")) {
        stl_le_p(t + 416, read);
    } else if (!strcmp(mode, "ospi") || !strcmp(mode, "qspi") ||
               !strcmp(mode, "spi")) {
        stl_le_p(t + 292, read);
    } else if (!strcmp(mode, "fast-xspi")) {
        stl_le_p(t + 294, read);
    }
}

/*
 * The ROM's boot data at the R5 SPL's entry: "EXTBOOT" and the
 * component count @num, the boot index (j784s4_rom_try.index: 0 for the
 * primary mode's read address 0) and the primary and backup modes'
 * tables, the read address booted from in its table's read index.
 */
static void j784s4_evm_rom_boot_data(J784S4EvmMachineState *s, uint32_t num)
{
    uint8_t rom_data[12] = "EXTBOOT";
    const char *primary, *backup;
    uint8_t t[J784S4_ROM_PARAM_SIZE];
    uint8_t mac[6];

    stl_le_p(rom_data + 8, num);
    j784s4_evm_rom_put("tiboot3.rom-boot-data", rom_data, sizeof(rom_data),
                       J784S4_ROM_EXTBOOT_DATA);
    j784s4_evm_rom_put("tiboot3.rom-boot-index",
                       (uint8_t[4]){ j784s4_rom_try.index }, 4,
                       J784S4_ROM_BOOT_INDEX);
    j784s4_evm_boot_decode(s->soc.mcu_bootmode, s->soc.main_bootmode,
                           &primary, &backup);
    ti_j784s4_efuse_mac(&s->soc, mac);
    if (j784s4_evm_rom_param_table(t, primary, s->soc.main_bootmode, false,
                                   mac)) {
        j784s4_evm_rom_read_index(t, primary, j784s4_rom_try.backup ? 0 :
                                  j784s4_rom_try.read);
        j784s4_evm_rom_put("tiboot3.rom-param-table0", t, sizeof(t),
                           J784S4_ROM_PARAM_TABLE(0));
    }
    if (j784s4_evm_rom_param_table(t, backup, s->soc.main_bootmode, true,
                                   mac)) {
        j784s4_evm_rom_read_index(t, backup, j784s4_rom_try.backup ?
                                  j784s4_rom_try.read : 0);
        j784s4_evm_rom_put("tiboot3.rom-param-table1", t, sizeof(t),
                           J784S4_ROM_PARAM_TABLE(1));
    }
}

/* One DER element at buf[*pos]: its tag and content; *pos moves past it. */
static bool j784s4_der(const uint8_t *buf, size_t end, size_t *pos,
                       uint8_t *tag, size_t *off, size_t *len)
{
    size_t p = *pos, n;

    if (p + 2 > end) {
        return false;
    }
    *tag = buf[p++];
    n = buf[p++];
    if (n & 0x80) {
        int k = n & 0x7f;

        if (k < 1 || k > 4 || p + k > end) {
            return false;
        }
        for (n = 0; k--; ) {
            n = (n << 8) | buf[p++];
        }
    }
    if (n > end - p) {
        return false;
    }
    *off = p;
    *len = n;
    *pos = p + n;
    return true;
}

/* An INTEGER or OCTET STRING element as an unsigned big-endian number. */
static bool j784s4_der_num(const uint8_t *buf, size_t end, size_t *pos,
                           uint64_t *v)
{
    uint8_t tag;
    size_t off, len;

    if (!j784s4_der(buf, end, pos, &tag, &off, &len) ||
        (tag != 0x02 && tag != 0x04)) {
        return false;
    }
    while (len > 1 && buf[off] == 0) {
        off++;
        len--;
    }
    if (len > 8) {
        return false;
    }
    for (*v = 0; len--; ) {
        *v = (*v << 8) | buf[off++];
    }
    return true;
}

/*
 * An image the ROM refuses: tiboot3=<file> stops QEMU with the reason;
 * tiboot3=medium warns and marks the attempt failed (the ROM goes on to
 * the next boot source), and the caller returns UINT32_MAX.
 */
static uint32_t j784s4_evm_tiboot3_fail(const char *file, const char *msg)
{
    if (j784s4_rom_try.soft) {
        warn_report("j784s4-evm: tiboot3=medium: %s: %s", file, msg);
        j784s4_rom_try.failed = true;
        return UINT32_MAX;
    }
    error_report("j784s4-evm: tiboot3=%s: %s", file, msg);
    exit(1);
}

/* HW-VERIFY(boot): the ROM refuses a boot image whose SBL (compType 0x1), SBL memory load section (0x11) or Boot Info image (OID 1.3.6.1.4.1.294.1.1) does not lie wholly inside MCU_MSRAM0 0x41C00000-0x41CBFFFF and starts nothing from it (the stand-in stops QEMU with the reason for tiboot3=<file>, and goes on to the next boot source for tiboot3=medium); TI: TRM SPRUJ52E 4.7.3 Table 4-84 calls that range the only memory for the boot image and 4.5.5.6 says the load sections should fall in the range the ROM allows, silent on what the ROM does with an image outside it; check: rebuild TI's GP tiboot3.bin with the SPL's load address moved to 0x41cc0000 (k3-j784s4-binman.dtsi, ti-secure-rom load = <0x41cc0000>), boot the EVM from SD with it and watch the MCU UART: no SPL banner, and in CCS MCU R5 core 0 halted with its PC in the ROM (0x41800000-0x4183FFFF), mean the model is right */
static void j784s4_evm_rom_check_load(const char *file, const char *what,
                                      uint64_t addr, uint64_t size)
{
    if (addr < J784S4_ROM_LOAD_BASE || addr > J784S4_ROM_LOAD_END ||
        size > J784S4_ROM_LOAD_END - addr) {
        g_autofree char *msg =
            g_strdup_printf("%s at 0x%" PRIx64 " size 0x%" PRIx64
                            " is not inside MCU_MSRAM0 0x41c00000-0x41cbffff,"
                            " the only memory for the boot image", what,
                            addr, size);

        j784s4_evm_tiboot3_fail(file, msg);
    }
}

/*
 * The components the MCU ROM places itself (TRM SPRUJ52E 4.5.5.3): the
 * SBL (compType 0x1, bootCore 16: MCU R5FSS0 core 0) and the SBL's
 * memory load sections (compType 0x11; TI's tiboot3 carries the DM board
 * configuration so, at 0x41c80000), each copied to its destAddr inside
 * the boot image range. True for the SBL.
 */
static bool j784s4_evm_rom_place(const char *file, uint64_t i, uint64_t type,
                                 uint64_t core, uint64_t dest,
                                 const uint8_t *data, uint64_t size)
{
    bool sbl = type == J784S4_TIBOOT3_SBL && core == J784S4_TIBOOT3_CORE_MCU_R5;
    g_autofree char *name = NULL;

    if (!sbl && type != J784S4_TIBOOT3_SBL_DATA) {
        return false;
    }
    j784s4_evm_rom_check_load(file, sbl ? "the SBL" : "an SBL load section",
                              dest, size);
    if (j784s4_rom_try.failed) {
        return false;
    }
    name = g_strdup_printf("tiboot3.comp%" PRIu64, i + 1);
    j784s4_evm_rom_put(name, data, size, dest);
    return sbl;
}

/*
 * TRM SPRUJ52E 4.5.5 and 4.5.5.3: ext_boot_info holds up to 5 components,
 * component 1 is the SBL (mandatory), and the ROM rejects any compType but
 * 0x1 (SBL), 0x2 (SYS-FW), 0x3 (SYS-FW inner certificate), 0x11 and 0x12
 * (SBL and SYS-FW memory load sections): the stand-in stops QEMU with the
 * reason, as for an image outside the boot range.
 */
#define J784S4_TIBOOT3_MAX_COMP     5

/* HW-VERIFY(boot): the ROM refuses an ext_boot_info image with more than 5 components, a first component that is not the SBL (compType 0x1) or a component of any type but 0x1, 0x2, 0x3, 0x11, 0x12, and starts nothing from it; TI: TRM SPRUJ52E 4.5.5 ("up to 5 components", component 1 mandatory and the SBL) and 4.5.5.3 ("all other component types will be rejected") give the rules, silent on whether a rejected image falls back to the backup boot mode or hangs; check: on a GP EVM boot from SD a tiboot3.bin rebuilt by binman with (a) a sixth component, (b) the SBL moved behind SYS-FW, (c) one component's compType set to 4: no R5 SPL banner on the MCU UART for each, and TI's unmodified image boots */
/* HW-VERIFY(boot): the ROM refuses an ext_boot_info image whose SYS-FW binary (compType 0x2) is not component 2, on every device type, and starts nothing from it; TI: TRM SPRUJ52E 4.5.5 ("Component2 ... if present should point to SYS-FW binary in all device types") and the table of 4.5.5.7 (Comp#2 SYS-FW binary for GP, HS-FS, HS-SE) agree, 4.5.5.5 says "fixed Component ordering" but puts the SYS-FW inner certificate at 2 and SYS-FW at 3 on HS-FS and HS-SE non-prime (TI's own HS tiboot3 from binman has SYS-FW at 2, the inner certificate at 4), none says the ROM's reaction; check: on a GP EVM boot from SD a tiboot3.bin rebuilt with the board configuration (0x12) before SYS-FW (k3-j784s4-binman.dtsi, swap the sysfw and board-cfg entries of the combined image): no R5 SPL banner on the MCU UART means the model is right, the banner means the ROM takes SYS-FW at any position */
static void j784s4_evm_rom_check_comp(const char *file, uint64_t i,
                                      uint64_t type)
{
    g_autofree char *msg = NULL;

    if (i == 0 && type != J784S4_TIBOOT3_SBL) {
        msg = g_strdup_printf("component 1 has compType 0x%" PRIx64
                              ", not the SBL (0x1)", type);
    } else if (type != J784S4_TIBOOT3_SBL && type != 2 && type != 3 &&
               type != J784S4_TIBOOT3_SBL_DATA && type != 0x12) {
        msg = g_strdup_printf("component %" PRIu64 " has compType 0x%" PRIx64
                              ", not one the ROM supports (0x1, 0x2, 0x3,"
                              " 0x11, 0x12)", i + 1, type);
    } else if (type == J784S4_TIBOOT3_SYSFW && i != 1) {
        msg = g_strdup_printf("component %" PRIu64 " has compType 0x2"
                              " (SYS-FW), which the ROM takes only as"
                              " component 2", i + 1);
    } else {
        return;
    }
    j784s4_evm_tiboot3_fail(file, msg);
}

/* HW-VERIFY(boot): an SBL memory load section (compType 0x11) whose range overlaps the SBL's (component 1) is not loaded and the SBL boots intact; TI: TRM SPRUJ52E 4.5.5 says the ROM loads the load sections "if there is no overlap in load address with executable binary info", 4.5.5.6 only that they should not overlap, neither says whether the ROM instead rejects the image; check: on a GP EVM boot from SD a tiboot3.bin whose binman dm-data load address is moved into the R5 SPL's range (load = <0x41c00100>): the SPL banner on the MCU UART means skip (the model), none means reject */
static bool j784s4_evm_rom_overlaps_sbl(uint64_t i, uint64_t type,
                                        uint64_t dest, uint64_t size,
                                        uint64_t sbl_dest, uint64_t sbl_size)
{
    bool ov = i > 0 && type == J784S4_TIBOOT3_SBL_DATA && size && sbl_size &&
              dest < sbl_dest + sbl_size && sbl_dest < dest + size;

    if (ov) {
        warn_report("j784s4-evm: tiboot3: component %" PRIu64 " (SBL load "
                    "section at 0x%" PRIx64 ") overlaps the SBL: not loaded",
                    i + 1, dest);
    }
    return ov;
}

/* HW-VERIFY(boot): bit 0 of an ext_boot_info component's compOpts (OID 1.3.6.1.4.1.294.1.9) starts the SBL in Thumb state, as bit 0 of the Boot Info extension's core_opts does (bit 1, split, is left to the machine's r5-lockstep=); TI: TRM SPRUJ52E 4.5.4.1 Tables 4-76/4-77 define core_opts (bit 1 Split, bit 0 Mode Arm/Thumb) for 1.3.6.1.4.1.294.1.1 only, 4.5.5.2 shows compOpts = 0 without its bits; TI's GP tiboot3 for J784S4 has compOpts 2 on its SBL (split, Arm), which fits the same layout; check: build tiboot3.bin with the R5 SPL in Thumb (CONFIG_SYS_THUMB_BUILD with a Thumb reset entry) and binman's ti-secure-rom core-opts = <3>, boot the EVM from SD: the SPL banner on the MCU UART means the model is right, nothing means compOpts bit 0 is not the Thumb bit */
#define J784S4_ROM_CORE_OPTS_THUMB  1
#define J784S4_ROM_CORE_OPTS_SPLIT  2

/*
 * On HS (device-type=hs-fs or hs-se) the ROM authenticates tiboot3 before
 * it runs anything (TRM SPRUJ52E 4.5.2, 4.5.5): the certificate's signature
 * with its own key, on HS-SE also SHA-512 of that key against the OTP's
 * active key hash (SMPKH, smpkh=; BMPKH, bmpkh=, at key revision 2), swrv against the OTP (swrev-sbl=), and every component's
 * SHA-512 (TIFS's over its ciphertext: it is checked but not run, the C
 * DMSC stands in for it). The first failing check is reported as
 * "j784s4-evm: tiboot3: <check>: <reason>"; false then.
 */
static bool j784s4_evm_rom_auth(J784S4EvmMachineState *s, const uint8_t *b,
                                size_t size, TiK3Cert *certp)
{
    TiK3Cert cert;
    Error *err = NULL;
    const char *check = "certificate";
    uint8_t h[64];
    size_t data;

    if (ti_k3_cert_parse(b, size, &cert, &err) < 0) {
        goto fail;
    }
    if (s->auth_strict) {
        bool inner = false;

        check = "algorithm";
        if (ti_k3_cert_check_strict(&cert, &err) < 0) {
            goto fail;
        }
        /* TRM SPRUJ52E 4.5.5.1: HS-FS/HS-SE want the TIFS inner cert */
        check = "components";
        for (uint32_t i = 0; (cert.present & TI_K3_EXT_EXT_BOOT_INFO) &&
                             i < cert.ext_boot_info.num_comp; i++) {
            inner |= cert.ext_boot_info.comp[i].comp_type == 3;
        }
        if (!inner) {
            error_setg(&err, "no TIFS inner certificate (compType 0x3)");
            goto fail;
        }
    }
    check = "signature";
    if (ti_k3_cert_verify_sig(&cert, NULL, &err) < 0) {
        goto fail;
    }
    trace_j784s4_evm_tiboot3_check("signature", "verified with its own key");
    if (s->device_type == TI_DMSC_DEV_TYPE_HS_SE) {
        /* the active key's hash: smpkh, bmpkh at key revision 2 (keyrev=) */
        const char *fuse;
        const uint8_t *want = ti_dmsc_active_pkh(&s->soc.dmsc, &fuse);

        check = "key hash";
        if (!want) {
            error_setg(&err, "key revision 2 and no %s fused", fuse);
            goto fail;
        }
        if (ti_k3_cert_key_hash(&cert, s->smpkh_spki, h, &err) < 0) {
            goto fail;
        }
        if (memcmp(h, want, sizeof(h))) {
            error_setg(&err, "SHA-512 of the certificate's key is not %s",
                       fuse);
            goto fail;
        }
        trace_j784s4_evm_tiboot3_check("key hash", want == s->soc.dmsc.smpkh ?
                                       "matches smpkh" : "matches bmpkh");
    }
    check = "swrv";
    if (!(cert.present & TI_K3_EXT_SWRV) || cert.swrv < s->swrev_sbl) {
        error_setg(&err, "swrv %u below swrev-sbl %u",
                   (cert.present & TI_K3_EXT_SWRV) ? cert.swrv : 0,
                   s->swrev_sbl);
        goto fail;
    }
    trace_j784s4_evm_tiboot3_check("swrv", "not below swrev-sbl");
    check = "component hash";
    if (!(cert.present & TI_K3_EXT_EXT_BOOT_INFO)) {
        error_setg(&err, "no ext_boot_info (.9)");
        goto fail;
    }
    data = cert.der.len;
    for (uint32_t i = 0; i < cert.ext_boot_info.num_comp; i++) {
        uint64_t n = cert.ext_boot_info.comp[i].comp_size;

        if (n > size - data) {
            error_setg(&err, "component %u runs past the file", i + 1);
            goto fail;
        }
        /* its message names the component, 1-based */
        if (ti_k3_cert_check_hash(&cert, i, b + data, n, &err) < 0) {
            goto fail;
        }
        data += n;
    }
    trace_j784s4_evm_tiboot3_check("component hash", "all match");
    *certp = cert;
    return true;

fail:
    trace_j784s4_evm_tiboot3_check(check, error_get_pretty(err));
    error_report("j784s4-evm: tiboot3: %s: %s", check, error_get_pretty(err));
    error_free(err);
    if (s->rom_fail_exit && !j784s4_rom_try.soft) {
        exit(1);
    }
    return false;
}

/*
 * The checks TI's public (GP) ROM makes on a boot image before it places
 * anything (TRM SPRUJ52E 4.5.2, 4.5.4.2, 4.5.5, 4.5.6.1.1). On a GP device
 * the certificate's key is a don't care (4.5.2) except a degenerate RSA
 * key: public (and private) exponent 1 (4.5.6.1.1, TI U-Boot's
 * ti-degenerate-key.pem), with which the signature is the padded digest
 * itself and the ROM can check "most (but not all) of the certificate"
 * (4.5.2). With such a key the stand-in checks, in order:
 *   - the signature over tbsCertificate (4.5.2, 4.5.6.1.1);
 *   - with ext_boot_info (.9): every component's hash, rejecting the whole
 *     image on any mismatch (4.5.5: validated "on HS and GP if RSA
 *     degenerate key is used for signing");
 *   - else with Image Integrity (.2): the SHA of the Boot Info image
 *     (4.5.4.2). ext_boot_info replaces .1 and .2 and the ROM skips their
 *     flow when .9 is present (4.5.5), so .2 is not checked then; one
 *     ext_boot_info component "is same as legacy flow", so .2 is checked
 *     on the same terms as a component hash: with the degenerate key only.
 * Another key, or a tiboot3 ti-k3-cert cannot parse (the qtests' minimal
 * images), boots unchecked as before. A failing check is reported as on
 * HS ("j784s4-evm: tiboot3: <check>: <reason>") and the R5 stays in
 * reset (rom-fail=exit: exit 1); false then.
 */
/* HW-VERIFY(boot): on a GP device the public ROM checks a boot image only when its certificate's RSA key is degenerate (public exponent 1): the signature over tbsCertificate, then the ext_boot_info component hashes, or for a Boot Info image the Image Integrity (1.3.6.1.4.1.294.1.2) SHA of the image, and refuses the whole image on a mismatch (the R5 is not started); with any other key it checks none of these; TI: TRM SPRUJ52E 4.5.2 says the key is a don't care on non-secure devices except a degenerate one, which allows "integrity checking of most (but not all) of the certificate", 4.5.5 that component hashes are validated "on HS and GP if RSA degenerate key is used for signing" and the full image is rejected on one mismatch, 4.5.4.2 only that .2 holds "the SHA of the boot image"; TI does not say which certificate fields "not all" leaves out, nor whether .2 is checked with another key, nor what the ROM does after a rejection (backup boot or hang); check: on a GP EVM boot from SD (a) TI's GP tiboot3.bin (binman, ti-degenerate-key.pem) with one byte of its certificate's subject changed, (b) the same image with one R5 SPL byte changed, (c) the (b) image re-signed with a normal RSA key (custMpk.pem), (d) a legacy x509_cert_rom image (.1 and .2) with one blob byte changed, signed with the degenerate key and again with a normal key: no SPL banner on the MCU UART for (a), (b) and the degenerate (d) means the model is right; a banner for (c) and the normal-key (d) confirms that only the degenerate key turns the checks on */
/* HW-VERIFY(boot): a GP ROM refuses a degenerate-key (exponent 1) image whose RSA modulus is not longer than the SHA-512 DigestInfo (83 bytes), before the signature check; TI: TRM SPRUJ52E 4.5.6.1.1 says only that the modulus must be larger than the largest DigestInfo (SHA-512 with its OID), not whether the ROM checks it or what it does if not (a modulus that short cannot hold a PKCS#1 v1.5 encoding, so the signature check would refuse it as well); check: on a GP EVM boot from SD a tiboot3.bin re-signed (openssl, -sha512) with a degenerate key of a 512-bit modulus: no SPL banner on the MCU UART means it is refused */
#define J784S4_EVM_DI_SHA512_LEN (19 + 64)

static bool j784s4_evm_rom_gp_check(J784S4EvmMachineState *s,
                                    const uint8_t *b, size_t size)
{
    TiK3Cert cert;
    Error *err = NULL;
    const char *check;
    size_t data;

    if (ti_k3_cert_parse(b, size, &cert, &err) < 0) {
        trace_j784s4_evm_tiboot3_gp_check("certificate",
                                          "not a full certificate, not "
                                          "checked");
        error_free(err);
        return true;
    }
    if (cert.key.e.len != 1 || cert.key.e.p[0] != 1) {
        trace_j784s4_evm_tiboot3_gp_check("key", "not degenerate, not "
                                          "checked");
        return true;
    }
    check = "degenerate RSA key";
    /*
     * TRM 4.5.6.1.1: the degenerate key's modulus must be larger than the
     * largest DigestInfo, SHA-512's with its OID (19 + 64 bytes)
     */
    if (cert.key.n.len <= J784S4_EVM_DI_SHA512_LEN) {
        error_setg(&err, "modulus of %zu bytes, not larger than the "
                   "SHA-512 DigestInfo (%d bytes)", cert.key.n.len,
                   J784S4_EVM_DI_SHA512_LEN);
        goto fail;
    }
    if (ti_k3_cert_verify_sig(&cert, NULL, &err) < 0) {
        goto fail;
    }
    trace_j784s4_evm_tiboot3_gp_check(check, "signature matches");
    data = cert.der.len;
    if (cert.present & TI_K3_EXT_EXT_BOOT_INFO) {
        check = "component hash";
        for (uint32_t i = 0; i < cert.ext_boot_info.num_comp; i++) {
            uint64_t n = cert.ext_boot_info.comp[i].comp_size;

            if (n > size - data) {
                error_setg(&err, "component %u runs past the file", i + 1);
                goto fail;
            }
            if (ti_k3_cert_check_hash(&cert, i, b + data, n, &err) < 0) {
                goto fail;
            }
            data += n;
        }
        trace_j784s4_evm_tiboot3_gp_check(check, "all match");
    } else if ((cert.present & TI_K3_EXT_BOOT_INFO) &&
               (cert.present & TI_K3_EXT_IMAGE_INTEG) &&
               !(cert.present & TI_K3_EXT_INTEGRITY)) {
        uint64_t n = cert.boot_info.image_size;

        check = "Image Integrity (1.3.6.1.4.1.294.1.2)";
        if (n > size - data) {
            error_setg(&err, "the image runs past the file");
            goto fail;
        }
        if (ti_k3_cert_check_hash(&cert, -1, b + data, n, &err) < 0) {
            goto fail;
        }
        trace_j784s4_evm_tiboot3_gp_check(check, "matches");
    }
    return true;

fail:
    trace_j784s4_evm_tiboot3_gp_check(check, error_get_pretty(err));
    error_report("j784s4-evm: tiboot3: %s: %s", check, error_get_pretty(err));
    error_free(err);
    if (s->rom_fail_exit && !j784s4_rom_try.soft) {
        exit(1);
    }
    return false;
}

/*
 * The security board configuration TI's ROM hands the firmware: tiboot3's
 * TIFS data component (compType 0x12) is the combined board configuration
 * (TISCI 3_boardcfg BOARDCFG_COMBINED_IMG_FORMAT; TI U-Boot 11.02.18
 * tools/binman/etype/ti_board_config.py: u8 num_elems, u8 sw_rev, then
 * per element u16 type, u16 offset, u16 size, u8 devgrp, u8 reserved,
 * the offset from the image's start; type 0xD is the security one). The
 * DMSC takes it at every reset; an image without one (a qtest's
 * synthetic tiboot3) leaves the firmware without security services.
 */
#define J784S4_TIBOOT3_TIFS_DATA    0x12

static void j784s4_evm_rom_sec_bcfg(J784S4EvmMachineState *s,
                                    const uint8_t *c, size_t len)
{
    unsigned num = len >= 2 ? c[0] : 0;

    for (unsigned i = 0; i < num && 2 + 8 * (i + 1) <= len; i++) {
        const uint8_t *d = c + 2 + 8 * i;
        size_t off = lduw_le_p(d + 2), size = lduw_le_p(d + 4);

        if (lduw_le_p(d) == TISCI_MSG_BOARD_CONFIG_SECURITY &&
            off + size <= len) {
            ti_dmsc_set_rom_sec_bcfg(&s->soc.dmsc, c + off, size);
            return;
        }
    }
}

/*
 * HS: check tiboot3 as the HS ROM does, then place the R5 SPL and the
 * ROM's boot data from the checked certificate; return the R5's entry,
 * or UINT32_MAX when the image was refused (the R5 stays in reset).
 */
static uint32_t j784s4_evm_load_tiboot3_hs(J784S4EvmMachineState *s,
                                           const char *file,
                                           const uint8_t *b, size_t size)
{
    size_t data;
    uint32_t num, entry = 0;
    bool found = false;
    TiK3Cert cert;

    /*
     * The components are placed from the certificate whose signature and
     * hashes were checked, so what is loaded is what was hashed.
     */
    if (!j784s4_evm_rom_auth(s, b, size, &cert)) {
        return UINT32_MAX;
    }
    if (!(cert.present & TI_K3_EXT_EXT_BOOT_INFO)) {
        return j784s4_evm_tiboot3_fail(file, "certificate has no ext_boot_info "
                                       "(1.3.6.1.4.1.294.1.9)");
    }
    num = cert.ext_boot_info.num_comp;
    data = cert.der.len;
    for (uint32_t i = 0; i < num; i++) {
        const TiK3CertComp *c = &cert.ext_boot_info.comp[i];
        const TiK3CertComp *c0 = &cert.ext_boot_info.comp[0];

        if (c->comp_size > size - data) {
            return j784s4_evm_tiboot3_fail(file,
                                           "component runs past the file");
        }
        trace_j784s4_evm_tiboot3_comp(i, c->comp_type, c->boot_core,
                                      c->dest_addr, c->comp_size, data);
        j784s4_evm_rom_check_comp(file, i, c->comp_type);
        if (j784s4_rom_try.failed) {
            return UINT32_MAX;
        }
        if (!j784s4_evm_rom_overlaps_sbl(i, c->comp_type, c->dest_addr,
                                         c->comp_size, c0->dest_addr,
                                         c0->comp_size) &&
            j784s4_evm_rom_place(file, i, c->comp_type, c->boot_core,
                                 c->dest_addr, b + data, c->comp_size)) {
            entry = c->dest_addr |
                    (c->comp_opts & J784S4_ROM_CORE_OPTS_THUMB);
            found = true;
        }
        if (j784s4_rom_try.failed) {
            return UINT32_MAX;
        }
        if (c->comp_type == J784S4_TIBOOT3_TIFS_DATA) {
            j784s4_evm_rom_sec_bcfg(s, b + data, c->comp_size);
        }
        data += c->comp_size;
    }
    if (!found) {
        return j784s4_evm_tiboot3_fail(file,
                                       "no R5 SPL (compType 1, bootCore 16)");
    }
    j784s4_evm_rom_boot_data(s, num);
    return entry;
}

/*
 * A GP boot image with TI's Boot Info extension 1.3.6.1.4.1.294.1.1 and
 * no ext_boot_info (TRM SPRUJ52E 4.5.4.1): bootInfo ::= SEQUENCE {
 * cert_type, boot_core, core_opts, load_addr (OCTET STRING), image_size }.
 * The image blob right behind the certificate (4.5.1) is image_size bytes,
 * copied to load_addr (not XIP); the MCU ROM runs a primary boot image
 * (cert_type 1, Table 4-74) for the MCU (boot_core 0x10, Table 4-75) and
 * starts it in Thumb state when core_opts bit 0 is set (Table 4-77);
 * core_opts bit 1 (Split) starts the MCU R5FSS0 pair split, else in
 * lockstep where its eFuse permits it (r5-lockstep=).
 * TI's own J784S4 tiboot3 images carry ext_boot_info and no Boot Info
 * (binman's combined certificate: .3, .9, .8), so the stand-in boots
 * either and does not demand .1 as 4.5.4.1's "must be present" would.
 * Only the boot index is written: there is no extended boot data.
 */
/* HW-VERIFY(boot): the MCU ROM refuses a Boot Info (OID 1.3.6.1.4.1.294.1.1) boot image whose cert_type is not 1 (primary boot image) or whose boot_core is not 10h (MCU image), and for an image it boots it writes the boot index at 0x41CFDBFC but not the "EXTBOOT" data at 0x41CFDB00; TI: TRM SPRUJ52E 4.5.4.1 Tables 4-74/4-75 give the values (2 firmware image; 00h DMSC firmware, 08h DMSC certificate, 20h reserved), silent on what the ROM does with them in a primary boot and on its boot data for such an image; check: on a GP EVM boot from SD a tiboot3.bin made by TI's legacy x509 template (binman x509_cert_rom: boot_seq certType 1, bootCore 16, destAddr 41c00000) around a small R5 program that prints on the MCU UART and dumps 0x41CFDB00 (12 bytes) and 0x41CFDBFC: it runs, with no "EXTBOOT" and index 0; then with certType 2 and with bootCore 0: nothing runs */
static uint32_t j784s4_evm_load_boot_info(J784S4EvmMachineState *s,
                                          const char *file, const uint8_t *b,
                                          size_t size, size_t cert_end)
{
    static const uint8_t oid[] = {      /* 1.3.6.1.4.1.294.1.1 */
        0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x01
    };
    const uint8_t *ext = memmem(b, cert_end, oid, sizeof(oid));
    size_t pos, off = 0, len = 0, seq_end;
    uint8_t tag;
    uint64_t f[5];      /* cert_type boot_core core_opts load_addr size */
    g_autofree char *msg = NULL;

    if (!ext) {
        return j784s4_evm_tiboot3_fail(file,
                                       "certificate has neither ext_boot_info "
                                       "(1.3.6.1.4.1.294.1.9) nor Boot Info "
                                       "(1.3.6.1.4.1.294.1.1)");
    }
    pos = ext - b + sizeof(oid);
    if (pos < cert_end && b[pos] == 0x01) {     /* critical: BOOLEAN */
        j784s4_der(b, cert_end, &pos, &tag, &off, &len);
    }
    if (!j784s4_der(b, cert_end, &pos, &tag, &off, &len) || tag != 0x04) {
        return j784s4_evm_tiboot3_fail(file,
                                       "Boot Info is not an OCTET STRING");
    }
    pos = off;
    if (!j784s4_der(b, off + len, &pos, &tag, &off, &len) || tag != 0x30) {
        return j784s4_evm_tiboot3_fail(file, "Boot Info is not a SEQUENCE");
    }
    seq_end = off + len;
    pos = off;
    for (int k = 0; k < 5; k++) {
        if (!j784s4_der_num(b, seq_end, &pos, &f[k])) {
            return j784s4_evm_tiboot3_fail(file, "bad Boot Info field");
        }
    }
    trace_j784s4_evm_tiboot3_comp(0, f[0], f[1], f[3], f[4], cert_end);
    if (f[0] != 1) {
        msg = g_strdup_printf("Boot Info cert_type %" PRIu64 " is not a "
                              "primary boot image (1)", f[0]);
        return j784s4_evm_tiboot3_fail(file, msg);
    }
    if (f[1] != J784S4_TIBOOT3_CORE_MCU_R5) {
        msg = g_strdup_printf("Boot Info boot_core 0x%" PRIx64 " is not the "
                              "MCU (0x10)", f[1]);
        return j784s4_evm_tiboot3_fail(file, msg);
    }
    if (f[4] > size - cert_end) {
        return j784s4_evm_tiboot3_fail(file, "the image runs past the file");
    }
    j784s4_evm_rom_check_load(file, "the image", f[3], f[4]);
    if (j784s4_rom_try.failed) {
        return UINT32_MAX;
    }
    j784s4_evm_rom_put("tiboot3.image", b + cert_end, f[4], f[3]);
    j784s4_evm_rom_put("tiboot3.rom-boot-index",
                       (uint8_t[4]){ j784s4_rom_try.index }, 4,
                       J784S4_ROM_BOOT_INDEX);
    if (f[2] & J784S4_ROM_CORE_OPTS_SPLIT) {
        s->rom_r5_split |= BIT(0);
    }
    return f[3] | (f[2] & J784S4_ROM_CORE_OPTS_THUMB);
}

/*
 * tiboot3=medium: the ROM stand-in takes the boot image from the medium
 * the pins select, at its offset 0, as TI's ROM reads it there (TRM
 * SPRUJ52E 4.3.5-4.3.8: read command "followed by zero for address";
 * 4.6.8: eMMC boot partition). OSPI, QSPI, SPI and xSPI (SFDP off) boot
 * read through MCU_OSPI0/1 in TI's protocol of each mode
 * (j784s4_evm_rom_spi_proto(), j784s4_evm_rom_ospi_read()); xSPI with
 * SFDP, Fast-xSPI and eMMC take the bytes from the medium's backing
 * drive, not through the controller.
 * The flash on chip select 0 of MCU_OSPI<n> is -drive if=mtd,index=<n>
 * (there is none on chip select 1); the eMMC boot partition the EVM
 * enables (boot0, J784S4_EVM_EMMC_BOOT_CONFIG) is offset 0 of the
 * -drive if=sd,index=0. The primary mode is read at read address 0 and
 * 1, then the backup mode (j784s4_evm_rom_boot_medium()).
 *   OSPI (4.3.5 Table 4-15): MCU_OSPI0, BOOTMODE4 chip select.
 *   QSPI (4.3.6 Table 4-17): BOOTMODE6 0 port 1 (MCU_OSPI1), 1 port 0;
 *     BOOTMODE4 chip select.
 *   SPI (4.3.7 Table 4-22): BOOTMODE6 0 port 0, 1 port 1; BOOTMODE4
 *     chip select.
 *   xSPI, Fast-xSPI (4.3.8, 4.3.9): MCU_OSPI0 chip select 0 (port 0).
 *   eMMC (4.6.8): the enabled boot partition.
 *   I2C (4.6.1): the EEPROM on MCU_I2C0, j784s4_evm_rom_read_i2c().
 *   UART (4.3.16, 4.6.9): the image the XMODEM receiver took after
 *     reset (j784s4_evm_rom_uart_poll()); none at machine init.
 *   MMC/SD (4.3.11 Table 4-37): port 0 MMCSD0 (the eMMC user area), 1
 *     MMCSD1 (-drive if=sd,index=1); raw mode at its offset, file system
 *     mode tiboot3.bin on FAT (j784s4_evm_rom_read_fat()); eMMC falls
 *     back to the user area's file system when boot0 holds no image.
 * Returns the image (g_free it) and its size in *size, NULL with a
 * warning when the medium holds none: the ROM tries the next source.
 * *what names the medium and read address for messages.
 */
/* HW-VERIFY(boot): in OSPI, QSPI, SPI and xSPI boot the ROM reads tiboot3.bin from offset 0 of the flash on the MCU_OSPI port and chip select the BOOTMODE pins give (QSPI BOOTMODE6 0 = MCU_OSPI1, SPI BOOTMODE6 0 = MCU_OSPI0), and in eMMC boot from offset 0 of the boot partition EXT_CSD enables; TI: TRM SPRUJ52E 4.3.5-4.3.8 Tables 4-15, 4-17, 4-22, 4-27 give the pins, the read command and "zero for address", 4.6.8 says the ROM reads the boot sector or the file system as the pins say; check: on the EVM write tiboot3.bin to the OSPI NOR at 0 (sf update in U-Boot), set the OSPI boot switches and power on: the R5 SPL banner on the MCU UART means the model is right; repeat with BOOTMODE4 = 1 (chip select 1, no flash there): no banner (the ROM goes to its backup mode) */
#define J784S4_ROM_MEDIUM_MAX       (1 * MiB)
#define J784S4_ROM_I2C_BLOCK        0x800

/*
 * I2C boot (TRM SPRUJ52E 4.3.10 Table 4-35, 4.4.4 Table 4-66, 4.6.1): the
 * ROM, I2C master on MCU_I2C0, reads the EEPROM at bus address 0x50
 * (BOOTMODE4 0) or 0x51 (1) from Read Offset 0 (default 0x0000) in
 * 0x800-byte blocks (4.6.1.1.1), each a two-byte offset write and a
 * repeated-start read; the offset is 16 bits and the bus address never
 * changes, so a read past 0xFFFF goes on at 0x0000 of the same EEPROM
 * (4.6.1.1.2: at most 64 KB can be reached). The stand-in reads
 * J784S4_ROM_MEDIUM_MAX that way; the image parser takes what the
 * certificate describes. No device answering: nothing boots.
 */
/* HW-VERIFY(boot): in I2C boot the ROM addresses the EEPROM with two offset bytes (high first) and reads it with a repeated start, block by block from offset 0, and an image longer than 64 KB reads EEPROM offset 0 again after 0xFFFF; TI: TRM SPRUJ52E 4.6.1.1.1-4.6.1.1.2 give the 0x800 blocks and the wrap, Table 4-66 the default Read Offset 0, silent on the number of offset bytes and on start/stop framing; check: on the EVM put a 24C512 (or larger, two address bytes) at 0x50 on MCU_I2C0 holding a GP tiboot3.bin of under 64 KB, set I2C boot (MCU_BOOTMODE A 110, B 0) and watch the bus with an I2C analyser: writes 50h 00 00, then reads of 0x800 bytes, and the R5 SPL banner on the MCU UART, mean the model is right */
static uint8_t *j784s4_evm_rom_read_i2c(J784S4EvmMachineState *s,
                                        bool backup, gsize *size,
                                        char **what)
{
    I2CBus *bus = ti_k3_i2c_bus(s->soc.i2c[7]);     /* MCU_I2C0 */
    /*
     * Table 4-35: BOOTMODE4 the address; MCU Only = 1 takes 0 (0x50), as
     * does the backup I2C boot (Table 4-11 gives it no config pin)
     */
    uint8_t addr = !backup && !(s->soc.mcu_bootmode & BIT(6)) &&
                   (s->soc.main_bootmode & BIT(4)) ? 0x51 : 0x50;
    uint8_t *buf;
    uint32_t off;

    *what = g_strdup_printf("i2c: MCU_I2C0 EEPROM at 0x%02x", addr);
    buf = g_malloc(J784S4_ROM_MEDIUM_MAX);
    for (off = 0; off < J784S4_ROM_MEDIUM_MAX; off += J784S4_ROM_I2C_BLOCK) {
        uint16_t at = off & 0xffff;

        if (i2c_start_send(bus, addr)) {
            i2c_end_transfer(bus);
            g_free(buf);
            warn_report("j784s4-evm: tiboot3=medium: no EEPROM answers at "
                        "%s, the MCU R5 stays in reset", *what);
            return NULL;
        }
        i2c_send(bus, at >> 8);
        i2c_send(bus, at & 0xff);
        if (i2c_start_recv(bus, addr)) {
            i2c_end_transfer(bus);
            g_free(buf);
            warn_report("j784s4-evm: tiboot3=medium: %s: read refused, the "
                        "MCU R5 stays in reset", *what);
            return NULL;
        }
        for (uint32_t i = 0; i < J784S4_ROM_I2C_BLOCK; i++) {
            buf[off + i] = i2c_recv(bus);
        }
        i2c_end_transfer(bus);
    }
    if (buf[0] != 0x30) {
        g_free(buf);
        warn_report("j784s4-evm: tiboot3=medium: %s holds no boot image at "
                    "0, the MCU R5 stays in reset", *what);
        return NULL;
    }
    trace_j784s4_evm_rom_medium(*what, (uint64_t)J784S4_ROM_MEDIUM_MAX);
    *size = J784S4_ROM_MEDIUM_MAX;
    return buf;
}

/*
 * OSPI boot through MCU_OSPI0 (TRM SPRUJ52E 4.3.5, Table 4-15): the ROM
 * speaks only 1S-1S-8S: an 8-bit command and a 24-bit address on one
 * line, then data on eight; read command 0x8B from address 0 with 8
 * dummy cycles, at 33 MHz (BOOTMODE6 0, manual tap; 1 is reserved). The
 * stand-in programs the controller (QEMU's Cadence OSPI model) that way
 * and reads the image through its direct access window, so the flash on
 * the chip select BOOTMODE4 names sees those commands and a flash that
 * does not take 0x8B in 1S-1S-8S gives no image (nothing boots):
 *   CONFIG (0x47040000): MSTR_BAUD_DIV 1, OSPI_RCLK 133.33 MHz / 4 =
 *     33.3 MHz (12.3.2.3.4: baud = ref_clk / (2 * (div + 1)));
 *     PERIPH_CS_LINES the chip select (PERIPH_SEL_DEC 0, 4'bXXX0 CS0,
 *     4'bXX01 CS1); ENB_SPI and ENB_DIR_ACC_CTLR as at reset.
 *   DEV_INSTR_RD_CONFIG (0x47040004): RD_OPCODE_NON_XIP 0x8B, INSTR_TYPE
 *     0 and ADDR_XFER_TYPE_STD_MODE 0 (one line), DATA_XFER_TYPE_EXT_MODE
 *     3 (eight lines), DDR_EN 0, DUMMY_RD_CLK_CYCLES 8.
 *   DEV_SIZE_CONFIG (0x47040014): NUM_ADDR_BYTES 2 (3 bytes), its reset
 *     value, written as the ROM would.
 * The controller is left so: software after the ROM finds these values
 * (a later system reset resets the controller and the ROM sets it again).
 */
/* HW-VERIFY(boot): after an OSPI boot (MCU_BOOTMODE B 0, A 001, BOOTMODE6 0) the ROM leaves MCU_OSPI0 with CONFIG MSTR_BAUD_DIV 1, PERIPH_CS_LINES selecting the boot chip select, direct access on, DEV_INSTR_RD_CONFIG 0x0803008B (0x8B, 8 dummy cycles, data on 8 lines, command and address on 1) and DEV_SIZE_CONFIG NUM_ADDR_BYTES 2, and reads the image by direct access; TI: TRM SPRUJ52E 4.3.5 gives the protocol (1S-1S-8S, 8-bit command, 24-bit address, 0x8B from 0, 8 dummy cycles, 33 MHz), silent on the controller registers, on direct or indirect access and on the reference clock it divides; check: on a board, a tiboot3.bin whose R5 program prints 0x47040000, 0x47040004, 0x47040014 on the MCU UART before touching OSPI, booted with the board's OSPI pins: CONFIG bits 22:19 = 1 and bits 13:10 = 1110b, DEV_INSTR_RD_CONFIG 0x0803008B and DEV_SIZE_CONFIG bits 3:0 = 2 mean the model is right */
/*
 * QSPI, SPI and xSPI boot through MCU_OSPI0/1 the same way (TRM SPRUJ52E
 * 4.3.6-4.3.8), each in its own protocol, on the port and chip select
 * j784s4_evm_rom_read_medium() takes from the pins:
 *   QSPI (4.3.6): 1S-1S-4S only, 8-bit command, 24-bit address, read
 *     0x6B from 0 with 8 dummy cycles, 33 MHz: DEV_INSTR_RD_CONFIG
 *     0x0802006B (data on four lines), MSTR_BAUD_DIV 1.
 *   SPI (4.3.7): 1S-1S-1S only, 8-bit command, 24-bit address, read 0x03
 *     from 0 with no dummy cycles, 4.156 MHz: DEV_INSTR_RD_CONFIG
 *     0x00000003, MSTR_BAUD_DIV 15 (133.33 MHz / 32 = 4.17 MHz, the
 *     slowest the divider gives); BOOTMODE5 (Table 4-22) SPI mode 0
 *     (SEL_CLK_POL 0, SEL_CLK_PHASE 0) or 3 (both 1).
 *   xSPI (4.3.8 Table 4-27), SFDP off (BOOTMODE6 0): BOOTMODE5 the read
 *     command, 0x0B (0) or 0xEE (1); BOOTMODE4 the mode:
 *     0: 1S-1S-1S, 8-bit command, 24-bit address, 8 dummy cycles, 50 MHz:
 *       DEV_INSTR_RD_CONFIG 0x080000<cmd>, MSTR_BAUD_DIV 1 (33.3 MHz:
 *       the divider gives 66.7 or 33.3 MHz from OSPI_RCLK, not 50).
 *     1: 8D-8D-8D, 8-bit command, 32-bit address, 16 (0x0B) or 20 (0xEE)
 *       dummy cycles, 25 MHz: CONFIG ENABLE_DTR_PROTOCOL and
 *       DUAL_BYTE_OPCODE_EN 1 (command and its extension byte,
 *       OPCODE_EXT_LOWER as at reset), DEV_INSTR_RD_CONFIG INSTR_TYPE 3,
 *       DDR_EN 1, address and data on eight lines, NUM_ADDR_BYTES 3 (4
 *       bytes), MSTR_BAUD_DIV 2 (22.2 MHz). The flash must already be
 *       in 8D-8D-8D out of power-on (its nonvolatile configuration): a
 *       flash in 1S-1S-1S gives no image.
 *   SFDP (BOOTMODE6 1) and Fast-xSPI: the SFDP parse and 8D switch
 *     sequence are not modelled; they read the drive as before.
 * The OSPI port 1 window is 0x7_0000_0000 (MCU_OSPI1 at 0x47050000).
 */
/* HW-VERIFY(boot): in QSPI, SPI and xSPI boot the ROM sets the MCU_OSPI controller of its port to its protocol and reads the image by direct access, leaving CONFIG MSTR_BAUD_DIV 1 (QSPI, xSPI 1S), 15 (SPI) or 2 (xSPI 8D), SEL_CLK_POL and SEL_CLK_PHASE both 1 for SPI mode 3, DEV_INSTR_RD_CONFIG 0x0802006B (QSPI), 0x00000003 (SPI), 0x0800000B/0x080000EE (xSPI 1S) or 0x1003370B/0x140337EE (xSPI 8D) and, for 8D, ENABLE_DTR_PROTOCOL and DUAL_BYTE_OPCODE_EN set and NUM_ADDR_BYTES 3; TI: TRM SPRUJ52E 4.3.6-4.3.8 give the protocols, commands, dummy cycles and the frequencies 33, 4.156, 50 and 25 MHz (4.156 = 133 MHz / 32; 50 MHz is no divider step of the 133.33 MHz OSPI_RCLK, the model takes 33.3 MHz), list "0x0b or 0xee ... 16 or 20 dummy cycles" for 8D without pairing them (the model pairs them in order), and are silent on the controller registers and the 8D command extension byte; check: on the EVM, a tiboot3.bin whose R5 program prints 0x47040000, 0x47040004, 0x47040014 and the same at 0x47050000 on the MCU UART before touching OSPI, booted in QSPI (B 0, A 010), SPI (B 1, A 110, BOOTMODE5 1) and xSPI (B 0, A 011, BOOTMODE4 0) from an image on the matching NOR: the values above mean the model is right */
static const hwaddr j784s4_rom_ospi_cfg[TI_J784S4_OSPI_NUM] = {
    0x47040000ULL, 0x47050000ULL,
};
static const hwaddr j784s4_rom_ospi_data[TI_J784S4_OSPI_NUM] = {
    0x500000000ULL, 0x700000000ULL,
};
#define J784S4_ROM_OSPI_CONFIG      0x00
#define J784S4_ROM_OSPI_RD_INSTR    0x04
#define J784S4_ROM_OSPI_DEV_SIZE    0x14
#define J784S4_ROM_OSPI_BAUD_SHIFT  19
#define J784S4_ROM_OSPI_CFG_MASK    (BIT(30) | BIT(24) | (0xfu << 19) | \
                                     (0xfu << 10) | BIT(9) | BIT(2) | BIT(1))
#define J784S4_ROM_OSPI_CPOL_CPHA   (BIT(2) | BIT(1))
#define J784S4_ROM_OSPI_DTR_DUAL    (BIT(30) | BIT(24))
#define J784S4_ROM_OSPI_ADDR_MASK   0xfu

/*
 * The controller set-up of @mode on its @port and @cs with config pins
 * @pins (BOOTMODE 6:4's places), kept in s->rom_spi[s->rom_spi_n];
 * false for a mode the stand-in does not read through the controller.
 */
static bool j784s4_evm_rom_spi_proto(J784S4EvmMachineState *s,
                                     const char *mode, int port, int cs,
                                     uint32_t pins)
{
    uint32_t baud = 1, cfg = 0, rd, addr = 2;

    if (!strcmp(mode, "ospi")) {
        rd = 0x0803008B;                    /* 1S-1S-8S, 8 dummy */
    } else if (!strcmp(mode, "qspi")) {
        rd = 0x0802006B;                    /* 1S-1S-4S, 8 dummy */
    } else if (!strcmp(mode, "spi")) {
        rd = 0x00000003;                    /* 1S-1S-1S, no dummy */
        baud = 15;
        cfg = pins & BIT(5) ? J784S4_ROM_OSPI_CPOL_CPHA : 0;
    } else if (!strcmp(mode, "xspi") && !(pins & BIT(6))) {
        uint32_t cmd = pins & BIT(5) ? 0xEE : 0x0B;

        if (pins & BIT(4)) {
            /* 8D-8D-8D: 16 or 20 dummy, all on eight lines, DDR */
            rd = ((cmd == 0xEE ? 20u : 16u) << 24) | (3u << 16) |
                 (3u << 12) | BIT(10) | (3u << 8) | cmd;
            baud = 2;
            cfg = J784S4_ROM_OSPI_DTR_DUAL;
            addr = 3;
        } else {
            rd = (8u << 24) | cmd;          /* 1S-1S-1S, 8 dummy */
        }
    } else {
        return false;
    }
    cfg |= baud << J784S4_ROM_OSPI_BAUD_SHIFT;
    if (s->rom_spi_n) {
        /* read address 1 of the same mode: the set-up it already made */
        typeof(s->rom_spi[0]) *e = &s->rom_spi[s->rom_spi_n - 1];

        if (e->port == port && e->cs == cs && e->config == cfg &&
            e->rd_instr == rd && e->addr_bytes == addr) {
            return true;
        }
    }
    assert(s->rom_spi_n < ARRAY_SIZE(s->rom_spi));
    s->rom_spi[s->rom_spi_n].port = port;
    s->rom_spi[s->rom_spi_n].cs = cs;
    s->rom_spi[s->rom_spi_n].config = cfg;
    s->rom_spi[s->rom_spi_n].rd_instr = rd;
    s->rom_spi[s->rom_spi_n].addr_bytes = addr;
    s->rom_spi_n++;
    return true;
}

/* Program set-up @i of s->rom_spi into its controller */
static void j784s4_evm_rom_spi_setup(J784S4EvmMachineState *s, int i)
{
    AddressSpace *as = &address_space_memory;
    hwaddr cfg = j784s4_rom_ospi_cfg[s->rom_spi[i].port];
    uint32_t v;

    v = address_space_ldl_le(as, cfg + J784S4_ROM_OSPI_CONFIG,
                             MEMTXATTRS_UNSPECIFIED, NULL);
    v &= ~J784S4_ROM_OSPI_CFG_MASK;
    v |= s->rom_spi[i].config;
    /* PERIPH_CS_LINES, one hot low: CS0 4'b1110, CS1 4'b1101 */
    v |= (0xfu & ~(1u << s->rom_spi[i].cs)) << 10;
    address_space_stl_le(as, cfg + J784S4_ROM_OSPI_CONFIG, v,
                         MEMTXATTRS_UNSPECIFIED, NULL);
    address_space_stl_le(as, cfg + J784S4_ROM_OSPI_RD_INSTR,
                         s->rom_spi[i].rd_instr, MEMTXATTRS_UNSPECIFIED, NULL);
    v = address_space_ldl_le(as, cfg + J784S4_ROM_OSPI_DEV_SIZE,
                             MEMTXATTRS_UNSPECIFIED, NULL);
    v = (v & ~J784S4_ROM_OSPI_ADDR_MASK) | s->rom_spi[i].addr_bytes;
    address_space_stl_le(as, cfg + J784S4_ROM_OSPI_DEV_SIZE, v,
                         MEMTXATTRS_UNSPECIFIED, NULL);
}

/* Every set-up the ROM made, in its order (after a system reset) */
static void j784s4_evm_rom_ospi_setup(J784S4EvmMachineState *s)
{
    for (int i = 0; i < s->rom_spi_n; i++) {
        j784s4_evm_rom_spi_setup(s, i);
    }
}

/*
 * Read @len bytes from offset @off of the flash on the port and chip
 * select of the newest set-up through its controller, as the ROM does.
 * At machine init the controller (and the flash on its bus) has not been
 * reset yet: reset it first, as the ROM finds it after power-on (a backup
 * on the primary's port finds the primary's set-up: no reset).
 */
static bool j784s4_evm_rom_ospi_read(J784S4EvmMachineState *s, uint8_t *buf,
                                     hwaddr off, hwaddr len)
{
    int i = s->rom_spi_n - 1, port = s->rom_spi[i].port;

    if (i == 0 || s->rom_spi[0].port != port) {
        device_cold_reset(s->soc.ospi[port]);
    }
    j784s4_evm_rom_spi_setup(s, i);
    return address_space_read(&address_space_memory,
                              j784s4_rom_ospi_data[port] + off,
                              MEMTXATTRS_UNSPECIFIED, buf, len) == MEMTX_OK;
}

/* The @len bytes read from @what: an image (returned) or none (NULL) */
static uint8_t *j784s4_evm_rom_check_medium(uint8_t *buf, int64_t len,
                                            gsize *size, const char *what)
{
    /* erased flash or an empty boot partition: no X.509 image at 0 */
    if (buf[0] != 0x30) {
        g_free(buf);
        warn_report("j784s4-evm: tiboot3=medium: %s holds no boot image",
                    what);
        return NULL;
    }
    trace_j784s4_evm_rom_medium(what, (uint64_t)len);
    *size = len;
    return buf;
}

#define J784S4_ROM_MCU_UART0        0x40a00000
#define J784S4_ROM_WKUP_UART0       0x42300000

/* Read addresses 1 (TRM SPRUJ52E Table 4-67, 4-68 Read Addr 1; 4-71) */
#define J784S4_ROM_READ_ADDR1       0x400000
#define J784S4_ROM_SPI_READ_ADDR1   0x4000

/* MMC/SD raw mode (Table 4-37 BOOTMODE4 1; a backup mode: no pin, FS) */
static bool j784s4_evm_rom_mmcsd_raw(J784S4EvmMachineState *s, bool backup)
{
    return !backup && !(s->soc.mcu_bootmode & BIT(6)) &&
           (s->soc.main_bootmode & BIT(4));
}

/* Whether @mode's table gives it a read address 1 the ROM tries */
static bool j784s4_evm_rom_has_read1(J784S4EvmMachineState *s,
                                     const char *mode, bool backup)
{
    return !strcmp(mode, "ospi") || !strcmp(mode, "qspi") ||
           !strcmp(mode, "spi") || !strcmp(mode, "xspi") ||
           !strcmp(mode, "fast-xspi") ||
           (!strcmp(mode, "mmc-sd") && j784s4_evm_rom_mmcsd_raw(s, backup));
}

/*
 * MMC/SD and eMMC file system boot (TRM SPRUJ52E 4.1.2 Table 4-1:
 * MMCSD "Boot from User Data Area (UDA) or file system", eMMC "Boot from
 * boot partition with auto-fall back to file system"; 4.4.9 Table 4-71:
 * Mode 0x1144D091 file system, file name "\tiboot3.bin"; 4.6.8): the
 * ROM stand-in finds tiboot3.bin in the root directory of a FAT12, FAT16
 * or FAT32 volume and reads it cluster by cluster along its FAT chain.
 * The volume is the whole medium (no partition table) or the first FAT
 * partition of its MBR, the active one first.
 */
/* HW-VERIFY(boot): in file system boot the ROM reads FAT12, FAT16 and FAT32, on the first FAT partition of an MBR (the active one if any is marked) or on a medium without a partition table, and loads the root directory's TIBOOT3.BIN (8.3 name, any case) along its FAT chain; an eMMC whose enabled boot partition holds no image falls back to the same on its user area; TI: TRM SPRUJ52E 4.1.2 Table 4-1 and 4.4.9 Table 4-71 say file system boot and the file "\tiboot3.bin", silent on the FAT types, the partition table and which partition; check: on the EVM boot from SD (MCU_BOOTMODE 000h, BOOTMODE 41h) with tiboot3.bin on (a) a FAT32 first partition marked active (TI's SD card image), (b) a FAT16 first partition, (c) a FAT12 superfloppy without MBR, (d) a second FAT partition after a Linux first one: the R5 SPL banner on the MCU UART for each case says which the ROM reads */
#define J784S4_ROM_FAT_NAME         "TIBOOT3 BIN"
#define J784S4_ROM_FAT_HOPS         65536

typedef struct J784S4RomFat {
    BlockBackend *blk;
    unsigned bits;                  /* 12, 16 or 32 */
    uint32_t clus_bytes;
    uint32_t clusters;              /* data clusters: 2 .. clusters + 1 */
    int64_t fat;                    /* byte offset of the first FAT */
    int64_t root;                   /* FAT12/16: the root directory */
    uint32_t root_ents;
    uint32_t root_clus;             /* FAT32: the root's first cluster */
    int64_t data;                   /* byte offset of cluster 2 */
} J784S4RomFat;

static bool j784s4_rom_fat_rd(J784S4RomFat *f, int64_t off, void *buf,
                              int64_t len)
{
    return blk_pread(f->blk, off, len, buf, 0) >= 0;
}

static bool j784s4_rom_fat_valid(J784S4RomFat *f, uint32_t c)
{
    return c >= 2 && c - 2 < f->clusters;
}

/* The cluster after @c, UINT32_MAX at its chain's end, 0 on an error */
static uint32_t j784s4_rom_fat_next(J784S4RomFat *f, uint32_t c)
{
    uint8_t e[4];
    uint32_t v;

    if (f->bits == 12) {
        if (!j784s4_rom_fat_rd(f, f->fat + c + c / 2, e, 2)) {
            return 0;
        }
        v = lduw_le_p(e);
        v = c & 1 ? v >> 4 : v & 0xfff;
        return v >= 0xff8 ? UINT32_MAX : v;
    }
    if (f->bits == 16) {
        if (!j784s4_rom_fat_rd(f, f->fat + 2 * (int64_t)c, e, 2)) {
            return 0;
        }
        v = lduw_le_p(e);
        return v >= 0xfff8 ? UINT32_MAX : v;
    }
    if (!j784s4_rom_fat_rd(f, f->fat + 4 * (int64_t)c, e, 4)) {
        return 0;
    }
    v = ldl_le_p(e) & 0x0fffffff;
    return v >= 0x0ffffff8 ? UINT32_MAX : v;
}

static int64_t j784s4_rom_fat_clus(J784S4RomFat *f, uint32_t c)
{
    return f->data + (int64_t)(c - 2) * f->clus_bytes;
}

/* A FAT boot sector @b at byte @base: the volume in *f; false if none */
static bool j784s4_rom_fat_mount(J784S4RomFat *f, const uint8_t *b,
                                 int64_t base)
{
    uint32_t bps = lduw_le_p(b + 11), spc = b[13], rsvd = lduw_le_p(b + 14);
    uint32_t nfats = b[16], ents = lduw_le_p(b + 17);
    uint32_t tot = lduw_le_p(b + 19) ? lduw_le_p(b + 19) : ldl_le_p(b + 32);
    uint32_t fatsz = lduw_le_p(b + 22) ? lduw_le_p(b + 22) : ldl_le_p(b + 36);
    uint32_t root_secs, first_data, clusters;
    unsigned bits;

    if ((b[0] != 0xeb && b[0] != 0xe9) || bps < 512 || bps > 4096 ||
        !is_power_of_2(bps) || !spc || !is_power_of_2(spc) || !rsvd ||
        !nfats || !fatsz || !tot) {
        return false;
    }
    root_secs = DIV_ROUND_UP(ents * 32, bps);
    first_data = rsvd + nfats * fatsz + root_secs;
    if (tot <= first_data) {
        return false;
    }
    clusters = (tot - first_data) / spc;
    bits = clusters < 4085 ? 12 : clusters < 65525 ? 16 : 32;
    if ((bits == 32) != !lduw_le_p(b + 22) || (bits == 32 && ents)) {
        return false;
    }
    f->clusters = clusters;
    f->bits = bits;
    f->clus_bytes = bps * spc;
    f->fat = base + (int64_t)rsvd * bps;
    f->root = f->fat + (int64_t)nfats * fatsz * bps;
    f->root_ents = ents;
    f->root_clus = ldl_le_p(b + 44);
    f->data = base + (int64_t)first_data * bps;
    return true;
}

/* The 32-byte entries @d[@n]: TIBOOT3.BIN's cluster and size; -1 at the end */
static int j784s4_rom_fat_match(const uint8_t *d, uint32_t n,
                                uint32_t *clus, uint32_t *size, bool fat32)
{
    for (uint32_t i = 0; i < n; i++, d += 32) {
        if (!d[0]) {
            return -1;
        }
        if (d[0] == 0xe5 || (d[11] & 0x18) ||
            g_ascii_strncasecmp((const char *)d, J784S4_ROM_FAT_NAME, 11)) {
            continue;
        }
        *clus = lduw_le_p(d + 26) | (fat32 ? lduw_le_p(d + 20) << 16 : 0);
        *size = ldl_le_p(d + 28);
        return 1;
    }
    return 0;
}

/* tiboot3.bin in the root directory: its cluster and size; false if none */
static bool j784s4_rom_fat_find(J784S4RomFat *f, uint32_t *clus,
                                uint32_t *size)
{
    g_autofree uint8_t *d = NULL;
    uint32_t c = f->root_clus;
    int r = 0;

    if (f->bits != 32) {
        d = g_malloc(f->root_ents * 32);
        return j784s4_rom_fat_rd(f, f->root, d, f->root_ents * 32) &&
               j784s4_rom_fat_match(d, f->root_ents, clus, size, false) > 0;
    }
    d = g_malloc(f->clus_bytes);
    for (int hops = 0; hops < J784S4_ROM_FAT_HOPS && !r; hops++) {
        if (!j784s4_rom_fat_valid(f, c) ||
            !j784s4_rom_fat_rd(f, j784s4_rom_fat_clus(f, c), d,
                               f->clus_bytes)) {
            return false;
        }
        r = j784s4_rom_fat_match(d, f->clus_bytes / 32, clus, size, true);
        c = j784s4_rom_fat_next(f, c);
    }
    return r > 0;
}

static const uint8_t j784s4_rom_fat_types[] = {
    0x01, 0x04, 0x06, 0x0b, 0x0c, 0x0e,
};

/*
 * tiboot3.bin from the FAT volume at @base of @blk (an MBR there: its
 * first FAT partition, the active one first); NULL with a warning if
 * there is none. @what names the medium for messages.
 */
static uint8_t *j784s4_evm_rom_read_fat(BlockBackend *blk, int64_t base,
                                        gsize *size, const char *what)
{
    J784S4RomFat f = { .blk = blk };
    uint8_t b[512];
    uint32_t c = 0, len = 0, got = 0, want;
    uint8_t *buf;

    if (!blk || !j784s4_rom_fat_rd(&f, base, b, sizeof(b))) {
        warn_report("j784s4-evm: tiboot3=medium: no medium at %s", what);
        return NULL;
    }
    if (!j784s4_rom_fat_mount(&f, b, base) && b[510] == 0x55 &&
        b[511] == 0xaa) {
        int64_t part = -1;

        for (int pass = 0; pass < 2 && part < 0; pass++) {
            for (int i = 0; i < 4 && part < 0; i++) {
                const uint8_t *p = b + 446 + 16 * i;

                if ((pass || p[0] == 0x80) &&
                    memchr(j784s4_rom_fat_types, p[4],
                           sizeof(j784s4_rom_fat_types))) {
                    part = base + 512 * (int64_t)ldl_le_p(p + 8);
                }
            }
        }
        if (part < 0 || !j784s4_rom_fat_rd(&f, part, b, sizeof(b)) ||
            !j784s4_rom_fat_mount(&f, b, part)) {
            f.bits = 0;
        }
    }
    if (!f.bits) {
        warn_report("j784s4-evm: tiboot3=medium: %s holds no FAT volume",
                    what);
        return NULL;
    }
    if (!j784s4_rom_fat_find(&f, &c, &len) || !len) {
        warn_report("j784s4-evm: tiboot3=medium: %s: no tiboot3.bin in the "
                    "root directory", what);
        return NULL;
    }
    want = MIN(len, J784S4_ROM_MEDIUM_MAX);
    buf = g_malloc(want);
    while (got < want) {
        uint32_t n = MIN(f.clus_bytes, want - got);

        if (!j784s4_rom_fat_valid(&f, c) ||
            !j784s4_rom_fat_rd(&f, j784s4_rom_fat_clus(&f, c), buf + got,
                               n)) {
            g_free(buf);
            warn_report("j784s4-evm: tiboot3=medium: %s: tiboot3.bin's "
                        "cluster chain is broken", what);
            return NULL;
        }
        got += n;
        c = j784s4_rom_fat_next(&f, c);
    }
    return j784s4_evm_rom_check_medium(buf, want, size, what);
}

static uint8_t *j784s4_evm_rom_read_medium(J784S4EvmMachineState *s,
                                           const char *mode, bool backup,
                                           unsigned read, gsize *size,
                                           char **what)
{
    uint32_t main = s->soc.main_bootmode;
    /* config pins: BOOTMODE 6:4; a backup mode's one pin: 7 (Table 4-11) */
    bool b6 = main & BIT(backup ? 7 : 6);
    bool b4 = !backup && (main & BIT(4));
    /* the config pins in BOOTMODE 6:4's places (a backup's: 6 only) */
    uint32_t pins = backup ? (b6 ? BIT(6) : 0) : main;
    BlockBackend *blk = NULL;
    DriveInfo *dinfo = NULL;
    int port = -1, cs = 0;
    int64_t len, off = 0;
    uint8_t *buf;

    if (!strcmp(mode, "ospi")) {
        port = 0;
        cs = b4;
    } else if (!strcmp(mode, "qspi")) {
        port = b6 ? 0 : 1;
        cs = b4;
    } else if (!strcmp(mode, "spi")) {
        port = b6 ? 1 : 0;
        cs = b4;
    } else if (!strcmp(mode, "xspi") || !strcmp(mode, "fast-xspi")) {
        port = 0;
    }
    if (port >= 0) {
        off = !read ? 0 : !strcmp(mode, "spi") ? J784S4_ROM_SPI_READ_ADDR1 :
                                                 J784S4_ROM_READ_ADDR1;
        *what = g_strdup_printf("%s: MCU_OSPI%d chip select %d at 0x%"
                                PRIx64, mode, port, cs, off);
    }
    if (port >= 0 && j784s4_evm_rom_spi_proto(s, mode, port, cs, pins)) {
        /* through the controller, in the mode's protocol (above) */
        buf = g_malloc(J784S4_ROM_MEDIUM_MAX);
        if (!j784s4_evm_rom_ospi_read(s, buf, off, J784S4_ROM_MEDIUM_MAX)) {
            g_free(buf);
            warn_report("j784s4-evm: tiboot3=medium: %s: read error", *what);
            return NULL;
        }
        return j784s4_evm_rom_check_medium(buf, J784S4_ROM_MEDIUM_MAX,
                                           size, *what);
    }
    if (port >= 0) {
        if (cs < j784s4_evm_ospi_cs_num[port] &&
            j784s4_evm_ospi_model(s, port, cs)) {
            dinfo = drive_get(IF_MTD, 0,
                              j784s4_evm_ospi_drive_index(port, cs));
        }
    } else if (!strcmp(mode, "emmc")) {
        /*
         * 4.4.9 Table 4-71, the eMMC table's bootAck 1 and bootAlt 1: the
         * ROM starts the card's boot operation (alternative boot, CMD0
         * argument 0xFFFFFFFA) and expects the boot acknowledge. The card
         * streams the partition EXT_CSD PARTITION_CONFIG [5:3]
         * BOOT_PARTITION_ENABLE names (1 boot partition 1, 2 boot
         * partition 2, 7 the user area) and sends the acknowledge only
         * with BOOT_ACK [6] set; no partition enabled or no acknowledge
         * fails the boot operation. With no image from it the ROM goes on
         * to the file system on the user area (4.1.2 Table 4-1).
         */
        /* HW-VERIFY(boot): the ROM's eMMC boot reads the partition EXT_CSD PARTITION_CONFIG BOOT_PARTITION_ENABLE enables (boot partition 1 or 2, or the user area from 0), and needs BOOT_ACK set: with BOOT_ACK 0 or BOOT_PARTITION_ENABLE 0 the boot operation fails and the ROM reads the file system on the user area; TI: TRM SPRUJ52E 4.4.9 Table 4-71 gives bootAck ("boot ack expected") and bootAlt (alternative boot via CMD0 0xFFFFFFFA) set for eMMC boot and 4.1.2 Table 4-1 "boot partition with auto-fall back to file system", silent on PARTITION_CONFIG and on a missing acknowledge (JEDEC JESD84-B51 6.3 gives both); check: on the EVM write tiboot3.bin to boot partition 2 only (mmc dev 0 2; mmc write), run mmc partconf 0 1 2 0 and power on with the eMMC boot pins: the R5 SPL banner on the MCU UART means boot partition 2 is read; then mmc partconf 0 0 2 0 (no BOOT_ACK) and power on: no banner (with no tiboot3.bin on the user area's FAT) means the ROM needs the acknowledge */
        BusState *bus = qdev_get_child_bus(s->soc.sdhci[0], "sd-bus");
        BusChild *kid = bus ? QTAILQ_FIRST(&bus->children) : NULL;
        Object *card = kid ? object_dynamic_cast(OBJECT(kid->child),
                                                 TYPE_EMMC) : NULL;
        uint64_t bsize = card ? object_property_get_uint(card,
                                    "boot-partition-size", NULL) : 0;
        uint8_t cfg = card ? object_property_get_uint(card, "boot-config",
                                                      NULL) : 0;
        unsigned en = (cfg >> 3) & 7;
        bool bootop = (cfg & BIT(6)) &&
                      ((en == 1 || en == 2) ? bsize : en == 7);
        uint8_t first = 0;

        dinfo = drive_get(IF_SD, 0, 0);
        blk = dinfo ? blk_by_legacy_dinfo(dinfo) : NULL;
        off = en == 7 ? 2 * bsize : (en - 1) * bsize;
        if (blk && blk_getlength(blk) > 2 * bsize &&
            (!bootop || (blk_pread(blk, off, 1, &first, 0) >= 0 &&
                         first != 0x30))) {
            /* 4.1.2 Table 4-1: no image from the boot operation: the FS */
            *what = g_strdup("emmc: MMCSD0 file system");
            return j784s4_evm_rom_read_fat(blk, 2 * bsize, size, *what);
        }
        if (!bootop) {
            warn_report("j784s4-evm: tiboot3=medium: emmc: the boot "
                        "operation fails (EXT_CSD PARTITION_CONFIG 0x%02x)",
                        cfg);
            return NULL;
        }
        *what = en == 7 ? g_strdup("emmc: MMCSD0 user area") :
                          g_strdup_printf("emmc: MMCSD0 boot partition %u",
                                          en);
    } else if (!strcmp(mode, "mmc-sd")) {
        /*
         * Table 4-37: port 0 MMCSD0 (the eMMC, its user area behind the
         * two boot partitions), 1 MMCSD1 (the SD card); raw mode reads
         * Raw Offset 0 or 1 (Table 4-71), file system mode is not read.
         */
        if (!j784s4_evm_rom_mmcsd_raw(s, backup)) {
            /* file system mode: the FAT volume on the card or user area */
            *what = g_strdup_printf("mmc-sd: MMCSD%d file system", b6);
            dinfo = drive_get(IF_SD, 0, b6);
            return j784s4_evm_rom_read_fat(dinfo ? blk_by_legacy_dinfo(dinfo)
                                                 : NULL,
                                           b6 ? 0 : 2 *
                                           J784S4_EVM_EMMC_BOOT_PART_SIZE,
                                           size, *what);
        }
        off = read ? J784S4_ROM_READ_ADDR1 : 0;
        *what = g_strdup_printf("mmc-sd: MMCSD%d raw at 0x%" PRIx64, b6, off);
        if (!b6) {
            off += 2 * J784S4_EVM_EMMC_BOOT_PART_SIZE;
        }
        dinfo = drive_get(IF_SD, 0, b6);
    } else if (!strcmp(mode, "i2c")) {
        return j784s4_evm_rom_read_i2c(s, backup, size, what);
    } else if (!strcmp(mode, "uart")) {
        /*
         * 4.3.16 Tables 4-48, 4-50: BOOTMODE4 (7 as a backup mode) 0
         * MCU_UART0, 1 WKUP_UART0; MCU Only (Table 4-6 has no pin for
         * it): MCU_UART0.
         */
        bool mcu = (s->soc.mcu_bootmode & BIT(6)) || !(backup ? b6 : b4);

        s->rom_uart.base = mcu ? J784S4_ROM_MCU_UART0 : J784S4_ROM_WKUP_UART0;
        *what = g_strdup_printf("uart: %s", mcu ? "MCU_UART0" : "WKUP_UART0");
        if (!s->rom_uart.img) {
            /* at machine init: the image comes over XMODEM after reset */
            s->rom_uart.img = g_byte_array_new();
            return NULL;
        }
        if (!s->rom_uart.img->len || s->rom_uart.img->data[0] != 0x30) {
            warn_report("j784s4-evm: tiboot3=medium: %s: the XMODEM image "
                        "is no boot image", *what);
            return NULL;
        }
        *size = s->rom_uart.img->len;
        return g_memdup2(s->rom_uart.img->data, s->rom_uart.img->len);
    } else if (!strncmp(mode, "ethernet", 8)) {
        /* 4.6.6, Table 4-69 port enable 01h: MCU_CPSW0 port 1 */
        *what = g_strdup_printf("%s: MCU_CPSW0 port 1 (BOOTP/TFTP)", mode);
        if (!s->rom_eth.img) {
            /* at machine init: the image comes over TFTP after reset */
            s->rom_eth.img = g_byte_array_new();
            s->rom_eth.mode = mode;
            return NULL;
        }
        if (!s->rom_eth.img->len || s->rom_eth.img->data[0] != 0x30) {
            warn_report("j784s4-evm: tiboot3=medium: %s: the TFTP image "
                        "is no boot image", *what);
            return NULL;
        }
        *size = s->rom_eth.img->len;
        return g_memdup2(s->rom_eth.img->data, s->rom_eth.img->len);
    } else {
        *what = g_strdup(mode);
        warn_report("j784s4-evm: tiboot3=medium: the ROM stand-in reads no "
                    "%s medium", mode);
        return NULL;
    }
    blk = dinfo ? blk_by_legacy_dinfo(dinfo) : NULL;
    len = blk ? blk_getlength(blk) : -1;
    if (len <= off) {
        warn_report("j784s4-evm: tiboot3=medium: no medium at %s", *what);
        return NULL;
    }
    len = MIN(len - off, J784S4_ROM_MEDIUM_MAX);
    buf = g_malloc(len);
    if (blk_pread(blk, off, len, buf, 0) < 0) {
        g_free(buf);
        warn_report("j784s4-evm: tiboot3=medium: %s: read error", *what);
        return NULL;
    }
    return j784s4_evm_rom_check_medium(buf, len, size, *what);
}

/*
 * Place the R5 SPL and the ROM's boot data; return the R5's entry, or
 * UINT32_MAX when the ROM refused the image (the R5 stays in reset).
 * GP keeps the plain DER walk it always had (a synthetic tiboot3 such as
 * the qtests' is fine), after the degenerate-key checks of
 * j784s4_evm_rom_gp_check(); HS goes through ti-k3-cert.
 */
static uint32_t j784s4_evm_load_image(J784S4EvmMachineState *s,
                                      const char *file, const uint8_t *b,
                                      gsize size)
{
    static const uint8_t oid[] = {      /* 1.3.6.1.4.1.294.1.9 */
        0x06, 0x09, 0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x09
    };
    size_t pos = 0, off, len, cert_end, seq_end, data;
    const uint8_t *ext;
    uint8_t tag;
    uint64_t total, num;
    uint32_t entry = 0;
    bool found = false;
    uint64_t sbl_dest = 0, sbl_size = 0;

    if (s->device_type != TI_DMSC_DEV_TYPE_GP) {
        return j784s4_evm_load_tiboot3_hs(s, file, b, size);
    }
    if (!j784s4_der(b, size, &pos, &tag, &off, &len) || tag != 0x30) {
        return j784s4_evm_tiboot3_fail(file,
                                       "no X.509 certificate at its start");
    }
    cert_end = pos;
    ext = memmem(b, cert_end, oid, sizeof(oid));
    if (!j784s4_evm_rom_gp_check(s, b, size)) {
        return UINT32_MAX;
    }
    if (!ext) {
        return j784s4_evm_load_boot_info(s, file, b, size, cert_end);
    }
    pos = ext - b + sizeof(oid);
    if (pos < cert_end && b[pos] == 0x01) {     /* critical: BOOLEAN */
        j784s4_der(b, cert_end, &pos, &tag, &off, &len);
    }
    if (!j784s4_der(b, cert_end, &pos, &tag, &off, &len) || tag != 0x04) {
        return j784s4_evm_tiboot3_fail(file,
                                       "ext_boot_info is not an OCTET STRING");
    }
    pos = off;
    if (!j784s4_der(b, off + len, &pos, &tag, &off, &len) || tag != 0x30) {
        return j784s4_evm_tiboot3_fail(file, "ext_boot_info is not a SEQUENCE");
    }
    seq_end = off + len;
    pos = off;
    if (!j784s4_der_num(b, seq_end, &pos, &total) ||
        !j784s4_der_num(b, seq_end, &pos, &num)) {
        return j784s4_evm_tiboot3_fail(file, "bad extImgSize or numComp");
    }
    if (num > J784S4_TIBOOT3_MAX_COMP) {
        g_autofree char *msg =
            g_strdup_printf("numComp %" PRIu64 ": the ROM takes up to 5"
                            " components", num);

        return j784s4_evm_tiboot3_fail(file, msg);
    }
    data = cert_end;
    for (uint64_t i = 0; i < num; i++) {
        uint64_t f[5];          /* compType bootCore compOpts destAddr size */
        size_t cpos;

        if (!j784s4_der(b, seq_end, &pos, &tag, &off, &len) || tag != 0x30) {
            return j784s4_evm_tiboot3_fail(file,
                                           "a component is not a SEQUENCE");
        }
        cpos = off;
        for (int k = 0; k < 5; k++) {
            if (!j784s4_der_num(b, off + len, &cpos, &f[k])) {
                return j784s4_evm_tiboot3_fail(file, "bad component field");
            }
        }
        if (f[4] > size - data) {
            return j784s4_evm_tiboot3_fail(file,
                                           "component runs past the file");
        }
        trace_j784s4_evm_tiboot3_comp(i, f[0], f[1], f[3], f[4], data);
        j784s4_evm_rom_check_comp(file, i, f[0]);
        if (j784s4_rom_try.failed) {
            return UINT32_MAX;
        }
        if (i == 0) {
            sbl_dest = f[3];
            sbl_size = f[4];
        }
        if (!j784s4_evm_rom_overlaps_sbl(i, f[0], f[3], f[4], sbl_dest,
                                         sbl_size) &&
            j784s4_evm_rom_place(file, i, f[0], f[1], f[3], b + data, f[4])) {
            entry = f[3] | (f[2] & J784S4_ROM_CORE_OPTS_THUMB);
            found = true;
        }
        if (j784s4_rom_try.failed) {
            return UINT32_MAX;
        }
        if (f[0] == J784S4_TIBOOT3_TIFS_DATA) {
            j784s4_evm_rom_sec_bcfg(s, b + data, f[4]);
        }
        data += f[4];
    }
    if (!found) {
        return j784s4_evm_tiboot3_fail(file,
                                       "no R5 SPL (compType 1, bootCore 16)");
    }
    j784s4_evm_rom_boot_data(s, num);
    return entry;
}

/*
 * One try of tiboot3=medium: the image on @mode's medium at read
 * address @read, its writes made only when it boots.
 */
static uint32_t j784s4_evm_rom_try_one(J784S4EvmMachineState *s,
                                       const char *mode, bool backup,
                                       unsigned read)
{
    g_autofree uint8_t *buf = NULL;
    g_autofree char *what = NULL;
    g_autoptr(GPtrArray) staged = NULL;
    gsize size = 0;
    uint32_t entry;

    buf = j784s4_evm_rom_read_medium(s, mode, backup, read, &size, &what);
    if (!buf) {
        return UINT32_MAX;
    }
    j784s4_rom_try.failed = false;
    j784s4_rom_try.backup = backup;
    j784s4_rom_try.index = backup || read;
    j784s4_rom_try.read = read;
    j784s4_rom_try.staged = g_ptr_array_new_with_free_func(j784s4_rom_put_free);
    entry = j784s4_evm_load_image(s, what, buf, size);
    staged = j784s4_rom_try.staged;
    j784s4_rom_try.staged = NULL;
    if (j784s4_rom_try.failed || entry == UINT32_MAX) {
        return UINT32_MAX;
    }
    for (guint i = 0; i < staged->len; i++) {
        J784S4RomPut *w = g_ptr_array_index(staged, i);

        j784s4_evm_rom_put(w->name, w->data, w->len, w->addr);
    }
    s->rom_backup_booted = backup;
    trace_j784s4_evm_rom_medium(what, size);
    return entry;
}

/*
 * tiboot3=medium (TRM SPRUJ52E 4.1.2, 4.2.3 Figure 4-2, 4.4 Tables
 * 4-67/4-68/4-71, 4.3.2.2 Table 4-9): the primary mode the pins select
 * at read address 0, then at its read address 1 (OSPI, QSPI, xSPI and
 * MMC/SD raw 0x400000, SPI 0x4000), then the backup mode the pins select
 * (BOOTMODE 3:1, or Table 4-6's for MCU Only) the same way. A missing,
 * unparsable or refused image moves on; UART waits for its XMODEM
 * image (j784s4_evm_rom_uart_boot()). The boot index at 0x41CFDBFC is 0
 * for the primary mode's read address 0, else 1.
 */
/* HW-VERIFY(boot): the ROM tries the primary boot mode's read address 1 (OSPI, QSPI, xSPI 0x400000, SPI 0x4000, MMC/SD raw 0x400000) when the image at read address 0 is missing, unparsable or refused, before the backup boot mode, and writes the boot index 1 at 0x41CFDBFC after a boot from read address 1 as after a backup-mode boot, with the read address booted from in its table's Read Index / RawIndex; eMMC boot partition, I2C and UART have one read address; TI: TRM SPRUJ52E 4.4.5 Table 4-67, 4.4.6 Table 4-68 and 4.4.9 Table 4-71 give Read Addr 1 / Raw Offset 1 as the "Backup read address" and the index fields as "Index to the active read address (0-1)", 4.7.2 Table 4-82 the word before table 0 as "Parameter table index (currently active table, 0 or 1)", 4.1.2 and 4.2.3 Figure 4-2 the backup mode after a failed primary boot (Figure 4-2 also a retry, "> 5 failed loops", not modelled); TI is silent on the order of read address 1 and the backup mode, on whether a refused (not only a missing) image moves to read address 1, and on the index after a read-address-1 boot, which a user's EVM reported as 1 at 0x41CFDBFC (OSPI, offset 0 erased, image at 0x400000); check: on the EVM erase the OSPI NOR at 0 (sf erase 0 0x40000), write tiboot3.bin at 0x400000 (sf update <addr> 0x400000 <size>), power on with the OSPI pins and halt MCU R5 core 0 at 0x41C00000 in CCS: read 0x41CFDBFC (model 1) and 0x41CFDD24, table 0's Read Index (model 1); then put at 0 a GP image whose SBL hash is wrong (degenerate key): the same boot means refusals move on too; then BOOTMODE 3:1 = 110 (SPI backup) with no image on OSPI: 0x41CFDBFC 1 and table 1 at 0x41CFDE00 the SPI table */
static uint32_t j784s4_evm_rom_boot_from(J784S4EvmMachineState *s,
                                         int first)
{
    const char *mode[2];
    uint32_t entry = UINT32_MAX;
    bool wait = false;

    j784s4_evm_boot_decode(s->soc.mcu_bootmode, s->soc.main_bootmode,
                           &mode[0], &mode[1]);
    j784s4_rom_try.soft = true;
    for (int backup = first; backup < 2 && entry == UINT32_MAX; backup++) {
        if (backup && (!strcmp(mode[1], "none") ||
                       !strcmp(mode[1], "reserved"))) {
            break;
        }
        if (backup) {
            warn_report("j784s4-evm: tiboot3=medium: the primary boot mode "
                        "%s booted nothing, the ROM tries the backup boot "
                        "mode %s", mode[0], mode[1]);
        }
        for (unsigned read = 0; read < 2 && entry == UINT32_MAX; read++) {
            if (read && !j784s4_evm_rom_has_read1(s, mode[backup], backup)) {
                break;
            }
            entry = j784s4_evm_rom_try_one(s, mode[backup], backup, read);
        }
        if (!strcmp(mode[backup], "uart") ||
            !strncmp(mode[backup], "ethernet", 8)) {
            /* the image comes over XMODEM or TFTP after reset */
            j784s4_rom_try.uart_backup = backup;
            wait = true;
            break;
        }
    }
    j784s4_rom_try.soft = false;
    if (entry == UINT32_MAX && !wait) {
        if (s->rom_fail_exit) {
            error_report("j784s4-evm: tiboot3=medium: no boot source gave "
                         "an image the ROM takes (rom-fail=exit)");
            exit(1);
        }
        warn_report("j784s4-evm: tiboot3=medium: no boot source gave an "
                    "image the ROM takes, the MCU R5 stays in reset");
    }
    return entry;
}

static uint32_t j784s4_evm_rom_boot_medium(J784S4EvmMachineState *s)
{
    return j784s4_evm_rom_boot_from(s, 0);
}

/*
 * Place the R5 SPL and the ROM's boot data from tiboot3=<file> or the
 * boot media (tiboot3=medium); return the R5's entry, or UINT32_MAX
 * when nothing boots (the R5 stays in reset).
 */
static uint32_t j784s4_evm_load_tiboot3(J784S4EvmMachineState *s)
{
    const char *file = s->tiboot3;
    g_autofree gchar *buf = NULL;
    gsize size = 0;

    if (!strcmp(file, "medium")) {
        return j784s4_evm_rom_boot_medium(s);
    }
    if (!g_file_get_contents(file, &buf, &size, NULL)) {
        return j784s4_evm_tiboot3_fail(file, "cannot read the file");
    }
    return j784s4_evm_load_image(s, file, (const uint8_t *)buf, size);
}

/*
 * UART boot (TRM SPRUJ52E 4.6.9, 4.4.10 Table 4-72, 4.3.16): after each
 * reset the ROM stand-in runs TI's XMODEM receiver on the boot UART
 * (MCU_UART0 or WKUP_UART0, BOOTMODE4), through the UART's registers as
 * TI's ROM does, polled every millisecond. It sets the UART up from its
 * own boot parameter table 0 (baud, parity, data and stop bits, 16x),
 * pings 'C', takes 128-byte (SOH) and 1024-byte (STX) CRC-16 frames
 * (block numbers from 1, wrapping 0xFF to 0; polynomial 0x1021), answers
 * each frame and EOT with ACK or NAK, and on EOT boots what it received
 * as tiboot3= would (the image's checks, its components, the boot data),
 * starting MCU R5F core 0. Errors (a bad frame, a frame broken off by the
 * inter-character timeout, an ack timeout with nothing received) count
 * up to the table's max error count, which aborts the UART boot: a UART
 * primary then goes to the backup mode (j784s4_evm_rom_uart_done()).
 */
/* HW-VERIFY(boot): the UART boot ROM pings 'C' once per ack timeout (3 s), counts each unanswered ping and each bad or broken frame as one error, restarts the count at each good frame, aborts after the table's max error count (10, about 30 s of pings with no host), answers a repeated frame (the block number before the one expected: the host missed the ACK) with ACK without taking it again, answers EOT before any frame with NAK, and programs the divisor for 115200 baud from the UART's real functional clock (96 MHz on MCU_UART0/WKUP_UART0 in the model) though its table names a 48000 kHz reference; TI: TRM SPRUJ52E 4.6.9.1 says only that the pings go on "for few seconds", Table 4-72 gives the max error count, ack timeout 3 s and char timeout 20 ms without saying what counts as an error or whether the count restarts, 4.6.9.2.1 Table 4-80 shows only ACK (or NACK) per frame and EOT; check: on the EVM set the UART boot switches (MCU_BOOTMODE[5:3] = 111, BOOTMODE 00h), open MCU_UART0's USB serial port at 115200 8N1 with a timestamping terminal and power on: the time between 'C' characters, and how long they go on, give the ping period and the abort; then send a tiboot3.bin with sx -kb (1024-byte frames) and with one frame corrupted by a script: a NAK and the frame taken again means the error path is right */
#define J784S4_XM_SOH       0x01
#define J784S4_XM_STX       0x02
#define J784S4_XM_EOT       0x04
#define J784S4_XM_ACK       0x06
#define J784S4_XM_NAK       0x15
#define J784S4_XM_PING      'C'
#define J784S4_XM_POLL_NS   (1 * SCALE_MS)

enum {
    J784S4_XM_OFF,      /* no UART boot, done or aborted */
    J784S4_XM_SETUP,    /* the UART is set up at the first poll */
    J784S4_XM_WAIT,     /* waiting for a frame or EOT */
    J784S4_XM_FRAME,    /* a frame under way */
};

/* The UART's registers (regshift 2): TRM 12.1.6.4, as TI's ROM uses them */
#define J784S4_XM_RHR       0x00
#define J784S4_XM_DLH       0x04
#define J784S4_XM_FCR       0x08
#define J784S4_XM_LCR       0x0c
#define J784S4_XM_LSR       0x14
#define J784S4_XM_MDR1      0x20

static uint8_t j784s4_xm_rd(J784S4EvmMachineState *s, hwaddr off)
{
    return address_space_ldl_le(&address_space_memory, s->rom_uart.base + off,
                                MEMTXATTRS_UNSPECIFIED, NULL);
}

static void j784s4_xm_wr(J784S4EvmMachineState *s, hwaddr off, uint8_t val)
{
    address_space_stl_le(&address_space_memory, s->rom_uart.base + off, val,
                         MEMTXATTRS_UNSPECIFIED, NULL);
}

/* Half duplex: the UART is idle whenever the ROM answers */
static void j784s4_xm_send(J784S4EvmMachineState *s, uint8_t c)
{
    j784s4_xm_wr(s, J784S4_XM_RHR, c);
}

static uint16_t j784s4_xm_crc(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;

    while (n--) {
        crc ^= *p++ << 8;
        for (int i = 0; i < 8; i++) {
            crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
        }
    }
    return crc;
}

/* Table 4-72 as the stand-in wrote it (j784s4_evm_rom_param_table()) */
static void j784s4_evm_rom_uart_setup(J784S4EvmMachineState *s)
{
    const char *primary, *backup;
    uint8_t t[J784S4_ROM_PARAM_SIZE];
    uint64_t baudbase;
    uint32_t baud, div;
    uint8_t lcr;
    uint8_t mac[6];
    Object *uart = OBJECT(s->rom_uart.base == J784S4_ROM_MCU_UART0 ?
                          &s->soc.mcu_uart0 : &s->soc.wkup_uart0);

    j784s4_evm_boot_decode(s->soc.mcu_bootmode, s->soc.main_bootmode,
                           &primary, &backup);
    memset(t, 0, sizeof(t));
    ti_j784s4_efuse_mac(&s->soc, mac);
    j784s4_evm_rom_param_table(t, primary, s->soc.main_bootmode, false, mac);
    s->rom_uart.max_errors = t[260];
    s->rom_uart.ack_ns = t[261] * NANOSECONDS_PER_SECOND;
    s->rom_uart.char_ns = t[262] * SCALE_MS;
    baud = ldl_le_p(t + 272);
    baudbase = object_property_get_uint(uart, "baudbase", &error_abort);
    div = (baudbase + baud / 2) / baud;
    lcr = (t[277] - 5) & 3;                     /* data bits */
    lcr |= t[278] > 2 ? 0x04 : 0;               /* stop bits, Q7.1 */
    lcr |= t[276] ? 0x08 | (t[276] == 2 ? 0x10 : 0) : 0;   /* parity */
    j784s4_xm_wr(s, J784S4_XM_MDR1, 7);         /* disabled while set up */
    j784s4_xm_wr(s, J784S4_XM_LCR, 0x80);
    j784s4_xm_wr(s, J784S4_XM_RHR, div & 0xff);
    j784s4_xm_wr(s, J784S4_XM_DLH, div >> 8);
    j784s4_xm_wr(s, J784S4_XM_LCR, lcr);
    j784s4_xm_wr(s, J784S4_XM_FCR, 0x07);       /* FIFOs on and cleared */
    j784s4_xm_wr(s, J784S4_XM_MDR1, 0);         /* UART 16x */
}

static void j784s4_xm_r5_on(CPUState *cs, run_on_cpu_data d);
static void j784s4_evm_rom_pads(J784S4EvmMachineState *s);

/*
 * The UART boot ended with @entry (UINT32_MAX: the receiver aborted, its
 * errors at the table's count or the image too big, or the image was
 * refused). A UART primary that failed is a failed primary boot: the ROM
 * tries the backup mode (4.2.3 Figure 4-3, Table 4-1 note 2; MCU Only:
 * Table 4-6's fixed I2C), boot index 1, its pads after the UART's. When
 * that fails too the R5 stays in reset (j784s4_evm_rom_boot_from()).
 */
static void j784s4_evm_rom_uart_done(J784S4EvmMachineState *s,
                                     uint32_t entry)
{
    s->rom_uart.state = J784S4_XM_OFF;
    if (entry == UINT32_MAX && !j784s4_rom_try.uart_backup) {
        entry = j784s4_evm_rom_boot_from(s, 1);
        if (entry != UINT32_MAX) {
            j784s4_evm_rom_pads(s);
        }
    }
    ti_dmsc_set_r5_rom_split(&s->soc.dmsc, s->rom_r5_split);
    trace_j784s4_evm_tiboot3_entry(entry);
    if (entry == UINT32_MAX) {
        return;
    }
    s->r5f_entry = entry;
    async_run_on_cpu(CPU(&s->soc.r5[0].cpu), j784s4_xm_r5_on,
                     RUN_ON_CPU_HOST_PTR(s));
}

/* An error: at the table's count the boot is aborted (false) */
static bool j784s4_evm_rom_uart_error(J784S4EvmMachineState *s,
                                      const char *why)
{
    if (++s->rom_uart.errors >= s->rom_uart.max_errors) {
        warn_report("j784s4-evm: UART boot: %s, error %u: the ROM aborts "
                    "the UART boot", why, s->rom_uart.errors);
        j784s4_evm_rom_uart_done(s, UINT32_MAX);
        return false;
    }
    return true;
}

static void j784s4_evm_rom_uart_frame(J784S4EvmMachineState *s, int64_t now)
{
    uint8_t *f = s->rom_uart.frame;
    unsigned n = s->rom_uart.need - 5;
    uint8_t blk = s->rom_uart.blk;
    bool good = (uint8_t)(f[1] ^ f[2]) == 0xff &&
                j784s4_xm_crc(f + 3, n) == lduw_be_p(f + 3 + n);

    s->rom_uart.state = J784S4_XM_WAIT;
    s->rom_uart.deadline = now + s->rom_uart.ack_ns;
    if (good && f[1] == blk) {
        if (s->rom_uart.img->len + n > J784S4_ROM_MEDIUM_MAX) {
            warn_report("j784s4-evm: UART boot: the image passes %u KiB: "
                        "the ROM aborts the UART boot",
                        (unsigned)(J784S4_ROM_MEDIUM_MAX / KiB));
            j784s4_evm_rom_uart_done(s, UINT32_MAX);
            return;
        }
        g_byte_array_append(s->rom_uart.img, f + 3, n);
        s->rom_uart.blk++;
        s->rom_uart.errors = 0;
        j784s4_xm_send(s, J784S4_XM_ACK);
    } else if (good && f[1] == (uint8_t)(blk - 1) && s->rom_uart.img->len) {
        j784s4_xm_send(s, J784S4_XM_ACK);       /* a repeat: the ACK lost */
    } else if (j784s4_evm_rom_uart_error(s, good ? "block out of order" :
                                         "bad frame")) {
        j784s4_xm_send(s, J784S4_XM_NAK);
    }
}

static void j784s4_xm_r5_on(CPUState *cs, run_on_cpu_data d)
{
    J784S4EvmMachineState *s = d.host_ptr;

    j784s4_evm_reset_cpu_state(cs);
    cpu_set_pc(cs, s->r5f_entry);
    arm_set_cpu_power_state(ARM_CPU(cs), PSCI_ON);
    cs->halted = 0;
}

/* EOT after the whole image: boot it as tiboot3= (4.6.9.3) */
static void j784s4_evm_rom_uart_boot(J784S4EvmMachineState *s)
{
    uint32_t entry;

    s->rom_uart.state = J784S4_XM_OFF;
    j784s4_rom_try.soft = true;
    entry = j784s4_evm_rom_try_one(s, "uart", j784s4_rom_try.uart_backup, 0);
    j784s4_rom_try.soft = false;
    j784s4_evm_rom_uart_done(s, entry);
}

static void j784s4_evm_rom_uart_poll(void *opaque)
{
    J784S4EvmMachineState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (s->rom_uart.state == J784S4_XM_SETUP) {
        j784s4_evm_rom_uart_setup(s);
        s->rom_uart.state = J784S4_XM_WAIT;
        s->rom_uart.deadline = now + s->rom_uart.ack_ns;
        j784s4_xm_send(s, J784S4_XM_PING);
    }
    while (s->rom_uart.state != J784S4_XM_OFF &&
           (j784s4_xm_rd(s, J784S4_XM_LSR) & 0x01)) {
        uint8_t c = j784s4_xm_rd(s, J784S4_XM_RHR);

        s->rom_uart.last_rx = now;
        if (s->rom_uart.state == J784S4_XM_FRAME) {
            s->rom_uart.frame[s->rom_uart.flen++] = c;
            if (s->rom_uart.flen == s->rom_uart.need) {
                j784s4_evm_rom_uart_frame(s, now);
            }
        } else if (c == J784S4_XM_SOH || c == J784S4_XM_STX) {
            s->rom_uart.state = J784S4_XM_FRAME;
            s->rom_uart.frame[0] = c;
            s->rom_uart.flen = 1;
            s->rom_uart.need = (c == J784S4_XM_SOH ? 128 : 1024) + 5;
        } else if (c == J784S4_XM_EOT && s->rom_uart.img->len) {
            j784s4_xm_send(s, J784S4_XM_ACK);
            j784s4_evm_rom_uart_boot(s);
            return;
        } else if (c == J784S4_XM_EOT) {
            if (j784s4_evm_rom_uart_error(s, "EOT before any frame")) {
                j784s4_xm_send(s, J784S4_XM_NAK);
            }
        }
        /* anything else between frames is line noise, dropped */
    }
    if (s->rom_uart.state == J784S4_XM_FRAME &&
        now - s->rom_uart.last_rx > s->rom_uart.char_ns) {
        /* the inter-character timeout breaks the frame off */
        s->rom_uart.state = J784S4_XM_WAIT;
        s->rom_uart.deadline = now + s->rom_uart.ack_ns;
        if (j784s4_evm_rom_uart_error(s, "inter-character timeout")) {
            j784s4_xm_send(s, J784S4_XM_NAK);
        }
    } else if (s->rom_uart.state == J784S4_XM_WAIT &&
               now >= s->rom_uart.deadline) {
        s->rom_uart.deadline = now + s->rom_uart.ack_ns;
        if (j784s4_evm_rom_uart_error(s, "ack timeout")) {
            j784s4_xm_send(s, s->rom_uart.img->len ? J784S4_XM_NAK
                                                   : J784S4_XM_PING);
        }
    }
    if (s->rom_uart.state != J784S4_XM_OFF) {
        timer_mod(s->rom_uart.timer, now + J784S4_XM_POLL_NS);
    }
}

/* Each reset: the R5 in reset and the receiver from the start */
static void j784s4_evm_rom_uart_reset(J784S4EvmMachineState *s)
{
    s->r5f_entry = UINT32_MAX;
    s->rom_backup_booted = false;
    g_byte_array_set_size(s->rom_uart.img, 0);
    s->rom_uart.state = J784S4_XM_SETUP;
    s->rom_uart.blk = 1;
    s->rom_uart.errors = 0;
    s->rom_uart.max_errors = 1;
    timer_mod(s->rom_uart.timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + J784S4_XM_POLL_NS);
}

/*
 * Ethernet boot (TRM SPRUJ52E 4.6.6, 4.4.7 Table 4-69): after each reset
 * the ROM stand-in runs TI's BOOTP and TFTP client on MCU_CPSW0 port 1's
 * wire, from its own boot parameter table: a BOOTP request (4.6.6.2.1.2:
 * broadcast from the fused MAC, IPv4 ID 1, TTL 10h, 0.0.0.0 to
 * 255.255.255.255, UDP 68 to 67, op 1, xid 1, chaddr the MAC, options 60
 * vendor class and 61 client ID) every BOOTP timeout up to the table's
 * retries; on the reply (op 2, xid 1, our chaddr) a TFTP read request for
 * the reply's boot file to its server address (RFC 1350, octet), each
 * DATA block ACKed and taken in order, the last (under 512 bytes) ending
 * the transfer: the image is then booted as tiboot3= would (4.6.6.3).
 * Only Ethernet II IPv4 UDP frames are taken: 802.3 (SNAP/LLC) frames,
 * VLAN-tagged frames and IP fragments are dropped (4.6.6.2.1,
 * 4.6.6.2.1.1). No reply within the retries, a TFTP error or an image
 * over the 768 KB the ROM loads into fails the boot: the backup mode is
 * tried (j784s4_evm_rom_uart_done()).
 */
/* HW-VERIFY(boot): the Ethernet boot stand-in sends and takes frames on MCU_CPSW0 port 1's wire directly, without programming MCU_CPSW0, NAVSS (UDMA, ring accelerator) or the PHY as TI's ROM does, so none of their registers show the ROM's set-up at SPL entry; it sends one BOOTP request and then one per BOOTP timeout (4000 ms) up to the table's 10 retries, each with IPv4 ID 1 and no UDP checksum, uses UDP port 1024 for TFTP, sends its TFTP frames with TTL 10h and IPv4 IDs counting on from 2, sends a TFTP request or ACK again per TFTP timeout (1000 ms) up to the table's 10 retries, ignores frames whose IPv4 header checksum is wrong only as far as their fields are read (it does not check it), and takes at most 768 KB (MCU MSRAM 0x41C00000-0x41CBFFFF, Table 4-84); TI: TRM SPRUJ52E 4.6.6.1 says the ROM configures the PHY, NAVSS and CPSW, 4.6.6.2.1.2.1-4.6.6.2.1.2.4 give the BOOTP frame's fields but not the retry schedule, UDP checksum or TFTP port, 4.6.6.2.1.2.5 says TFTP has no ROM-specific settings, Table 4-69 gives the timeouts and retries; check: on the EVM with the RGMII Ethernet boot pins (MCU_BOOTMODE[5:3] = 100) and no BOOTP server, capture MCU_CPSW0 port 1's wire (a PC on the RJ45, tcpdump -e -vv udp): the BOOTP requests' times, IP IDs and UDP checksum; then a BOOTP/TFTP server (dnsmasq --dhcp-boot=tiboot3.bin --enable-tftp): the TFTP request's source port and IP IDs */
#define J784S4_EN_POLL_NS   (1 * SCALE_MS)
#define J784S4_EN_PORT      1024        /* the ROM's TFTP port */
#define J784S4_EN_MAX_IMG   0xc0000     /* 4.7.3 Table 4-84: 768 KB */

enum {
    J784S4_EN_OFF,      /* no Ethernet boot, done or aborted */
    J784S4_EN_SETUP,    /* set up, first BOOTP request at the first poll */
    J784S4_EN_BOOTP,    /* waiting for the BOOTP reply */
    J784S4_EN_TFTP,     /* the TFTP transfer under way */
};

static const uint8_t j784s4_en_bcast[6] = {
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff
};

static uint16_t j784s4_en_csum(const uint8_t *p, size_t n)
{
    uint32_t sum = 0;

    for (size_t i = 0; i + 1 < n; i += 2) {
        sum += lduw_be_p(p + i);
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return ~sum;
}

/* An Ethernet II IPv4 UDP frame from the ROM, kept to be sent again */
static void j784s4_en_send(J784S4EvmMachineState *s, const uint8_t *dmac,
                           uint32_t src, uint32_t dst, uint16_t sport,
                           uint16_t dport, const uint8_t *data, size_t len)
{
    uint8_t *f = s->rom_eth.last, *ip = f + 14, *u = ip + 20;
    size_t n = 14 + 20 + 8 + len;

    assert(n <= sizeof(s->rom_eth.last));
    memset(f, 0, sizeof(s->rom_eth.last));
    memcpy(f, dmac, 6);
    memcpy(f + 6, s->rom_eth.mac, 6);
    stw_be_p(f + 12, 0x0800);
    ip[0] = 0x45;
    stw_be_p(ip + 2, 20 + 8 + len);
    stw_be_p(ip + 4, s->rom_eth.ip_id++);
    ip[8] = 0x10;                               /* TTL, 4.6.6.2.1.2.2 */
    ip[9] = 17;                                 /* UDP */
    stl_be_p(ip + 12, src);
    stl_be_p(ip + 16, dst);
    stw_be_p(ip + 10, j784s4_en_csum(ip, 20));
    stw_be_p(u, sport);
    stw_be_p(u + 2, dport);
    stw_be_p(u + 4, 8 + len);
    memcpy(u + 8, data, len);
    s->rom_eth.last_len = MAX(n, 60);
    ti_k3_cpsw_rom_send(s->soc.mcu_cpsw, 1, f, s->rom_eth.last_len);
}

/* 4.6.6.2.1.2.1-4.6.6.2.1.2.4: the BOOTP request, IPv4 ID 1 each time */
static void j784s4_evm_rom_eth_bootp(J784S4EvmMachineState *s)
{
    const uint8_t *t = s->rom_eth.table;
    uint8_t b[300] = { 0 }, *o = b + 240;
    size_t vl = strnlen((const char *)t + 300, 20), cl = MIN(t[329], 9);

    b[0] = 1;                                   /* op: request */
    b[1] = 1;                                   /* htype: Ethernet */
    b[2] = 6;                                   /* hlen */
    stl_be_p(b + 4, 1);                         /* xid */
    memcpy(b + 28, s->rom_eth.mac, 6);          /* chaddr */
    stl_be_p(b + 236, 0x63825363);              /* RFC 1497 magic cookie */
    *o++ = 60;                                  /* vendor class */
    *o++ = vl;
    memcpy(o, t + 300, vl);
    o += vl;
    *o++ = 61;                                  /* client ID */
    *o++ = cl;
    memcpy(o, t + 320, cl);
    o += cl;
    *o = 255;
    s->rom_eth.ip_id = 1;
    j784s4_en_send(s, j784s4_en_bcast, 0, 0xffffffff, 68, 67, b, sizeof(b));
    s->rom_eth.state = J784S4_EN_BOOTP;
    s->rom_eth.deadline = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                          (int64_t)lduw_le_p(t + 270) * SCALE_MS;
}

/* The Ethernet boot ended with @entry (UINT32_MAX: failed) */
static void j784s4_evm_rom_eth_done(J784S4EvmMachineState *s, uint32_t entry)
{
    s->rom_eth.state = J784S4_EN_OFF;
    timer_del(s->rom_eth.timer);
    ti_k3_cpsw_set_rom_rx(s->soc.mcu_cpsw, NULL, NULL);
    j784s4_evm_rom_uart_done(s, entry);
}

static void j784s4_evm_rom_eth_fail(J784S4EvmMachineState *s, const char *why)
{
    warn_report("j784s4-evm: tiboot3=medium: the Ethernet boot failed: %s",
                why);
    j784s4_evm_rom_eth_done(s, UINT32_MAX);
}

/* The last TFTP block: boot the image as tiboot3= (4.6.6.3) */
static void j784s4_evm_rom_eth_boot(J784S4EvmMachineState *s)
{
    uint32_t entry;

    s->rom_eth.state = J784S4_EN_OFF;
    ti_k3_cpsw_set_rom_rx(s->soc.mcu_cpsw, NULL, NULL);
    j784s4_rom_try.soft = true;
    entry = j784s4_evm_rom_try_one(s, s->rom_eth.mode,
                                   j784s4_rom_try.uart_backup, 0);
    j784s4_rom_try.soft = false;
    j784s4_evm_rom_eth_done(s, entry);
}

static void j784s4_en_tftp_send(J784S4EvmMachineState *s, uint16_t dport,
                                const uint8_t *d, size_t len)
{
    j784s4_en_send(s, s->rom_eth.server_mac, s->rom_eth.ip,
                   s->rom_eth.server_ip, J784S4_EN_PORT, dport, d, len);
    s->rom_eth.deadline = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                          (int64_t)lduw_le_p(s->rom_eth.table + 272) * SCALE_MS;
}

static void j784s4_en_ack(J784S4EvmMachineState *s, uint16_t blk)
{
    uint8_t a[4];

    stw_be_p(a, 4);                             /* ACK */
    stw_be_p(a + 2, blk);
    j784s4_en_tftp_send(s, s->rom_eth.tid, a, sizeof(a));
}

/* A frame from MCU_CPSW0 port 1's wire */
static void j784s4_evm_rom_eth_rx(void *opaque, unsigned port,
                                  const uint8_t *f, size_t n)
{
    J784S4EvmMachineState *s = opaque;
    const uint8_t *ip = f + 14, *u, *d;
    size_t ihl, tot, ulen, dl;
    uint16_t op, blk;

    if (port != 1 || n < 14 + 20 + 8 ||
        (s->rom_eth.state != J784S4_EN_BOOTP &&
         s->rom_eth.state != J784S4_EN_TFTP)) {
        return;
    }
    /*
     * 4.6.6.2.1, 4.6.6.2.1.1: IPv4 in Ethernet II (DIX) frames only: an
     * 802.3 length, a VLAN tag (8100h) or another type is dropped, as is
     * an IP fragment (MF set or a fragment offset).
     */
    if (lduw_be_p(f + 12) != 0x0800 ||
        (memcmp(f, s->rom_eth.mac, 6) && memcmp(f, j784s4_en_bcast, 6))) {
        return;
    }
    ihl = (ip[0] & 15) * 4;
    tot = lduw_be_p(ip + 2);
    if ((ip[0] >> 4) != 4 || ihl < 20 || ip[9] != 17 ||
        (lduw_be_p(ip + 6) & 0x3fff) || tot < ihl + 8 || 14 + tot > n) {
        return;
    }
    u = ip + ihl;
    ulen = lduw_be_p(u + 4);
    if (ulen < 8 || ulen > tot - ihl) {
        return;
    }
    d = u + 8;
    dl = ulen - 8;
    if (s->rom_eth.state == J784S4_EN_BOOTP) {
        uint8_t rrq[128 + 7];
        size_t fl;

        /* RFC 951: a reply (op 2) to our xid 1 and chaddr, to port 68 */
        if (lduw_be_p(u + 2) != 68 || dl < 236 || d[0] != 2 ||
            ldl_be_p(d + 4) != 1 || memcmp(d + 28, s->rom_eth.mac, 6)) {
            return;
        }
        s->rom_eth.ip = ldl_be_p(d + 16);       /* yiaddr */
        s->rom_eth.server_ip = ldl_be_p(d + 20);        /* siaddr */
        memcpy(s->rom_eth.server_mac, f + 6, 6);
        memcpy(s->rom_eth.file, d + 108, 128);
        s->rom_eth.file[128] = 0;
        fl = strlen(s->rom_eth.file);
        s->rom_eth.state = J784S4_EN_TFTP;
        s->rom_eth.retries = 0;
        s->rom_eth.blk = 1;
        s->rom_eth.tid = 0;
        g_byte_array_set_size(s->rom_eth.img, 0);
        stw_be_p(rrq, 1);                       /* RRQ */
        memcpy(rrq + 2, s->rom_eth.file, fl + 1);
        memcpy(rrq + 3 + fl, "octet", 6);
        j784s4_en_tftp_send(s, 69, rrq, fl + 9);
        return;
    }
    /* TFTP: from the server's address, its first port the transfer's */
    if (ldl_be_p(ip + 12) != s->rom_eth.server_ip ||
        lduw_be_p(u + 2) != J784S4_EN_PORT || dl < 4 ||
        (s->rom_eth.tid && lduw_be_p(u) != s->rom_eth.tid)) {
        return;
    }
    op = lduw_be_p(d);
    if (op == 5) {
        j784s4_evm_rom_eth_fail(s, "a TFTP error from the server");
        return;
    }
    if (op != 3) {
        return;
    }
    s->rom_eth.tid = lduw_be_p(u);
    blk = lduw_be_p(d + 2);
    if (blk == (uint16_t)(s->rom_eth.blk - 1)) {
        j784s4_en_ack(s, blk);                  /* our ACK was lost */
        return;
    }
    if (blk != s->rom_eth.blk) {
        return;
    }
    if (s->rom_eth.img->len + dl - 4 > J784S4_EN_MAX_IMG) {
        j784s4_evm_rom_eth_fail(s, "the image is over 768 KB");
        return;
    }
    g_byte_array_append(s->rom_eth.img, d + 4, dl - 4);
    j784s4_en_ack(s, blk);
    s->rom_eth.blk++;
    s->rom_eth.retries = 0;
    if (dl - 4 < 512) {
        j784s4_evm_rom_eth_boot(s);
    }
}

static void j784s4_evm_rom_eth_poll(void *opaque)
{
    J784S4EvmMachineState *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    const uint8_t *t = s->rom_eth.table;

    if (s->rom_eth.state == J784S4_EN_SETUP) {
        uint8_t mac[6];

        /* Table 4-69 as the stand-in wrote it */
        memset(s->rom_eth.table, 0, sizeof(s->rom_eth.table));
        ti_j784s4_efuse_mac(&s->soc, mac);
        j784s4_evm_rom_param_table(s->rom_eth.table, s->rom_eth.mode,
                                   s->soc.main_bootmode,
                                   j784s4_rom_try.uart_backup, mac);
        memcpy(s->rom_eth.mac, t + 280, 6);
        ti_k3_cpsw_set_rom_rx(s->soc.mcu_cpsw, j784s4_evm_rom_eth_rx, s);
        j784s4_evm_rom_eth_bootp(s);
    } else if (s->rom_eth.state == J784S4_EN_BOOTP &&
               now >= s->rom_eth.deadline) {
        if (++s->rom_eth.retries > lduw_le_p(t + 274)) {
            j784s4_evm_rom_eth_fail(s, "no BOOTP reply");
            return;
        }
        j784s4_evm_rom_eth_bootp(s);
    } else if (s->rom_eth.state == J784S4_EN_TFTP &&
               now >= s->rom_eth.deadline) {
        if (++s->rom_eth.retries > lduw_le_p(t + 276)) {
            j784s4_evm_rom_eth_fail(s, "the TFTP transfer timed out");
            return;
        }
        ti_k3_cpsw_rom_send(s->soc.mcu_cpsw, 1, s->rom_eth.last,
                            s->rom_eth.last_len);
        s->rom_eth.deadline = now + (int64_t)lduw_le_p(t + 272) * SCALE_MS;
    }
    if (s->rom_eth.state != J784S4_EN_OFF) {
        timer_mod(s->rom_eth.timer, now + J784S4_EN_POLL_NS);
    }
}

/* Each reset: the R5 in reset and the client from the start */
static void j784s4_evm_rom_eth_reset(J784S4EvmMachineState *s)
{
    s->r5f_entry = UINT32_MAX;
    s->rom_backup_booted = false;
    g_byte_array_set_size(s->rom_eth.img, 0);
    s->rom_eth.state = J784S4_EN_SETUP;
    s->rom_eth.retries = 0;
    ti_k3_cpsw_set_rom_rx(s->soc.mcu_cpsw, NULL, NULL);
    timer_mod(s->rom_eth.timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + J784S4_EN_POLL_NS);
}

static void j784s4_evm_r5f_reset(void *opaque)
{
    J784S4EvmMachineState *s = opaque;
    CPUState *cs = CPU(&s->soc.r5[0].cpu);

    if (s->rom_uart.timer) {
        j784s4_evm_rom_uart_reset(s);
    }
    if (s->rom_eth.timer) {
        j784s4_evm_rom_eth_reset(s);
    }
    j784s4_evm_reset_cpu_state(cs);
    if (s->r5f_entry != UINT32_MAX) {
        cpu_set_pc(cs, s->r5f_entry);
    }
}

/*
 * r5-lockstep=: the R5F clusters whose eFuse makes them lockstep-capable
 * and boot in lockstep (TRM SPRUJ52E Tables 6-16/6-17: "Defaults to a
 * value defined by eFuse"): a comma list of mcu, main0, main1, main2, or
 * none or all. Default none: every cluster split-only, as TI's EVM and
 * SK-AM69 dtbs run them (ti,cluster-mode = 0 on all four, MCU R5FSS0
 * included; the fuse of a given part is unknown). A board that runs MCU
 * R5FSS0 in lockstep says r5-lockstep=mcu in its configuration.
 */
/* HW-VERIFY(r5f): on the EVM's J784S4 part no R5F cluster is fused lockstep-capable: every cluster resets split-only (LOCKSTEP_PERMITTED 0, LOCKSTEP 0), the machine default r5-lockstep=none; TI: TRM Tables 6-16 and 6-17 say the lock/split mode "Defaults to a value defined by eFuse"; the fuse value of a given part is not in TI's documents; TI's EVM and SK-AM69 dtbs ask for split mode (ti,cluster-mode = 0) on all four clusters, which does not tell what the fuse allows; check: on the board, before Linux reconfigures the clusters (U-Boot prompt, or a Linux ti_sci debug print): send TISCI_MSG_PROC_GET_STATUS (0xC400) for processors 0x01, 0x06, 0x08 and 0x0A and print config_flags and status_flags: status bit 8 (LOCKSTEP_PERMITTED) 0 on all means the default is right for that part; 1 on a cluster means the board's configuration should list it in r5-lockstep= (config bit 8, LOCKSTEP, then shows the reset mode) */
static uint32_t j784s4_evm_lockstep_mask(const char *spec)
{
    static const char *const names[] = { "mcu", "main0", "main1", "main2" };
    g_auto(GStrv) parts = NULL;
    uint32_t mask = 0;

    if (!spec) {
        return 0;
    }
    parts = g_strsplit(spec, ",", -1);
    for (int i = 0; parts[i]; i++) {
        int n;

        if (!strcmp(parts[i], "none")) {
            continue;
        }
        if (!strcmp(parts[i], "all")) {
            mask |= 0xf;
            continue;
        }
        for (n = 0; n < 4 && strcmp(parts[i], names[n]); n++) {
            ;
        }
        if (n == 4) {
            error_report("j784s4-evm: r5-lockstep=%s: use none, all or a "
                         "list of mcu, main0, main1, main2", spec);
            exit(1);
        }
        mask |= 1U << n;
    }
    return mask;
}

/* MCAN index i's name: main_mcan0-19 first, then mcu_mcan0-1 */
static char *j784s4_evm_mcan_name(int i, const char *suffix)
{
    return i < TI_J784S4_MCAN_MAIN_NUM ?
        g_strdup_printf("mcan-main%d%s", i, suffix) :
        g_strdup_printf("mcan-mcu%d%s", i - TI_J784S4_MCAN_MAIN_NUM, suffix);
}

/*
 * The type for cpsw9g-switch-port: cpsw9g-switch-type=<type> if set (a concrete
 * device type implementing ti-cpsw-peer), else the only such type built in.
 */
static const char *j784s4_evm_switch_type(J784S4EvmMachineState *s)
{
    g_autoptr(GSList) list = NULL;
    g_autoptr(GString) names = g_string_new(NULL);
    const char *found = NULL;
    GSList *l;
    int n = 0;

    if (s->cpsw9g_switch && s->cpsw9g_switch[0]) {
        ObjectClass *oc = object_class_by_name(s->cpsw9g_switch);

        if (!oc || object_class_is_abstract(oc) ||
            !object_class_dynamic_cast(oc, TYPE_DEVICE) ||
            !object_class_dynamic_cast(oc, TYPE_TI_CPSW_PEER)) {
            error_report("j784s4-evm: cpsw9g-switch-type=%s: not a device type "
                         "implementing %s", s->cpsw9g_switch,
                         TYPE_TI_CPSW_PEER);
            exit(1);
        }
        return s->cpsw9g_switch;
    }
    list = object_class_get_list(TYPE_TI_CPSW_PEER, false);
    for (l = list; l; l = l->next) {
        if (object_class_dynamic_cast(l->data, TYPE_DEVICE)) {
            g_string_append_printf(names, "%s%s", n++ ? ", " : "",
                                   object_class_get_name(l->data));
            found = object_class_get_name(l->data);
        }
    }
    if (n != 1) {
        error_report("j784s4-evm: cpsw9g-switch-port=%u: %s %s%s; name one "
                     "with cpsw9g-switch-type=<type>", s->cpsw9g_switch_port,
                     n ? "several device types implement" :
                         "no device type implements",
                     TYPE_TI_CPSW_PEER, n ? "" : " in this build");
        if (n) {
            error_printf("the types: %s\n", names->str);
        }
        exit(1);
    }
    return found;
}

/*
 * cpsw9g-switch-port=<n>: a device implementing ti-cpsw-peer (its type
 * from cpsw9g-switch-type=<type>, else the only one built in),
 * /machine/cpsw9g-switch, is CPSW9G port n's MAC-to-MAC peer; that port
 * takes no -nic. Its own ports and settings: -global <type>.<prop>=...
 */
static void j784s4_evm_add_switch(J784S4EvmMachineState *s)
{
    DeviceState *sw;

    if (!s->cpsw9g_switch_port) {
        return;
    }
    if (s->cpsw9g_switch_port > TI_J784S4_CPSW9G_PORTS) {
        error_report("j784s4-evm: cpsw9g-switch-port=%u: use 1-%d, or 0 "
                     "for none", s->cpsw9g_switch_port,
                     TI_J784S4_CPSW9G_PORTS);
        exit(1);
    }
    sw = qdev_new(j784s4_evm_switch_type(s));
    object_property_add_child(OBJECT(s), "cpsw9g-switch", OBJECT(sw));
    qdev_realize_and_unref(sw, NULL, &error_fatal);
    s->soc.cpsw9g_peer[s->cpsw9g_switch_port - 1] =
        ti_cpsw_peer_uplink(OBJECT(sw));
}

/*
 * mcan-<dom><n>-trcv=tja1043: a transceiver (hw/net/can/tja1043.c),
 * /machine/mcan-<dom><n>-transceiver, between the MCAN and the board bus that
 * mcan-<dom><n>-bus names: the MCAN is on the transceiver's inner bus.
 * Its pins (STB_N, EN in; ERR_N out) are wired by -device gpio-wire.
 */
static void j784s4_evm_add_can_trcvs(J784S4EvmMachineState *s)
{
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        g_autofree char *name = NULL;
        ObjectClass *oc;
        DeviceState *dev;

        if (!s->mcan_trcv[i] || !s->mcan_trcv[i][0]) {
            continue;
        }
        name = j784s4_evm_mcan_name(i, "-transceiver");
        oc = object_class_by_name(s->mcan_trcv[i]);
        if (!oc || !object_class_dynamic_cast(oc, TYPE_TJA1043)) {
            error_report("j784s4-evm: %s=%s: the transceiver models are: "
                         "%s", name, s->mcan_trcv[i], TYPE_TJA1043);
            exit(1);
        }
        dev = qdev_new(s->mcan_trcv[i]);
        object_property_add_child(OBJECT(s), name, OBJECT(dev));
        if (s->mcan_bus[i]) {
            object_property_set_link(OBJECT(dev), "canbus",
                                     OBJECT(s->mcan_bus[i]), &error_fatal);
        }
        qdev_realize_and_unref(dev, NULL, &error_fatal);
        s->soc.mcan_bus[i] = tja1043_inner_bus(TJA1043(dev));
    }
}

/*
 * wake-pads=<N>[:<N>...]: a ti-k3-pad-wake (hw/misc/ti-k3-pad-wake.c),
 * /machine/pad-wake<N>, over CTRL_MMR0 PADCONFIG<N> (above the SoC's pad
 * RAM), with the WKUP_EN/WKUP_EVT latch; its "level" (QOM bool or GPIO
 * input 0) is the pad's input, its GPIO output 0 the pad's line to the
 * GPIO module, wired by -device gpio-wire.
 */
static void j784s4_evm_add_wake_pads(J784S4EvmMachineState *s)
{
    g_auto(GStrv) pads = NULL;

    if (!s->wake_pads || !s->wake_pads[0]) {
        return;
    }
    pads = g_strsplit(s->wake_pads, ":", -1);
    for (int i = 0; pads[i]; i++) {
        g_autofree char *name = NULL;
        DeviceState *wake;
        char *end;
        bool wk = pads[i][0] == 'w';
        const char *num = pads[i] + wk;
        unsigned long n = strtoul(num, &end, 0);
        unsigned long max = wk ? J784S4_WKUP_PADCONFIG_NUM :
                            J784S4_PADCONFIG_NUM;

        if (!num[0] || *end || n >= max) {
            error_report("j784s4-evm: wake-pads: '%s' is not a PADCONFIG "
                         "number 0-%d or a WKUP_PADCONFIG number w0-w%d",
                         pads[i], J784S4_PADCONFIG_NUM - 1,
                         J784S4_WKUP_PADCONFIG_NUM - 1);
            exit(1);
        }
        name = g_strdup_printf("%spad-wake%lu", wk ? "wkup-" : "", n);
        wake = qdev_new("ti-k3-pad-wake");
        if (!s->wake_pad_devs) {
            s->wake_pad_devs = g_ptr_array_new();
        }
        g_ptr_array_add(s->wake_pad_devs, wake);
        object_property_add_child(OBJECT(s), name, OBJECT(wake));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(wake), &error_fatal);
        /* over the (WKUP_)CTRL_MMR0 PADCONFIG register (priority 0) */
        memory_region_add_subregion_overlap(get_system_memory(),
                (wk ? J784S4_WKUP_PADCONFIG0 : J784S4_PADCONFIG0) + 4 * n,
                sysbus_mmio_get_region(SYS_BUS_DEVICE(wake), 0), 2);
        /* its wake-up to the IO chain: 0 MCU/WKUP IOs, 1 MAIN IOs */
        qdev_connect_gpio_out_named(wake, "wake", 0,
            qdev_get_gpio_in_named(DEVICE(&s->soc), "io-wake", wk ? 0 : 1));
    }
}

static void j784s4_evm_apply_part(J784S4EvmMachineState *s);

static void j784s4_evm_init(MachineState *machine)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    uint64_t offset = 0;

    if (machine->ram_size > TI_J784S4_DDR_MAX) {
        error_report("j784s4-evm: at most %" PRIu64 " GiB of RAM",
                     (uint64_t)(TI_J784S4_DDR_MAX / GiB));
        exit(1);
    }
    j784s4_evm_ddr_layout(s, machine->ram_size);
    if (s->tispl && (machine->kernel_filename || machine->dtb ||
                     machine->initrd_filename)) {
        error_report("j784s4-evm: tispl= boots TI's firmware; it can't be "
                     "combined with -kernel, -dtb or -initrd");
        exit(1);
    }

    if (s->tiboot3 && (s->tispl || machine->kernel_filename ||
                       machine->dtb || machine->initrd_filename)) {
        error_report("j784s4-evm: tiboot3= boots TI's R5 SPL; it can't be "
                     "combined with tispl=, -kernel, -dtb or -initrd");
        exit(1);
    }
    /*
     * The RTI watchdogs' reaction is an ESM event only (TRM SPRUJ52E
     * Table 12-488); the reset comes from the ESM set-up of TI's R5 SPL
     * (pin influence for the RTI events, the PMIC's ESM). Where no R5 SPL
     * runs (-kernel, and tispl= where QEMU stands in for it) the RTIs
     * take QEMU's watchdog action instead, so that Linux's rti_wdt still
     * reboots the machine; "-global ti-k3-rti.fallback-reset=off" undoes
     * it. A bare machine and tiboot3= behave as the board does.
     */
    if (machine->kernel_filename || s->tispl) {
        object_register_sugar_prop(TYPE_TI_K3_RTI, "fallback-reset", "on",
                                   false);
    }
    /*
     * The R5 CPUs: r5f=none (the default) adds none,
     * r5f=mcu0 is mcu-r5f=on (MCU R5FSS0 core 0 boots, the A72s off),
     * r5f=all adds all eight, off until TISCI releases them; MCU core 0
     * then boots itself only with tiboot3= or mcu-r5f=on.
     */
    if (s->r5f && strcmp(s->r5f, "none") && strcmp(s->r5f, "mcu0") &&
        strcmp(s->r5f, "all")) {
        error_report("j784s4-evm: r5f=%s: use none, mcu0 or all", s->r5f);
        exit(1);
    }
    if (s->r5f && !strcmp(s->r5f, "mcu0")) {
        s->mcu_r5f = true;
    }
    {
        bool all = s->r5f && !strcmp(s->r5f, "all");
        uint32_t n = all ? TI_J784S4_R5F_NUM
                         : (s->mcu_r5f || s->tiboot3) ? 1 : 0;
        /* the A72s of the SoC variant: 8, or 4 on J742S2 */
        int a72 = s->soc_variant == TI_J784S4_VARIANT_J742S2 ?
                  TI_J742S2_A72_NUM : TI_J784S4_A72_NUM;

        if (machine->smp.max_cpus < a72 + n) {
            /* MTTCG sizes its TCG contexts by max_cpus before the board */
            error_report("j784s4-evm: the R5F cores are CPUs %d-%u: needs "
                         "-smp maxcpus=%u or more (the default is %d), "
                         "not %u", a72, a72 + n - 1, a72 + n,
                         MACHINE_GET_CLASS(machine)->default_cpus,
                         machine->smp.max_cpus);
            exit(1);
        }
        s->r5f_num = n;
    }

    if (machine->kernel_filename && !machine->dtb && !s->bare_kernel) {
        error_report("j784s4-evm: -kernel needs -dtb (TI's "
                     "k3-j784s4-evm.dtb), or bare-kernel=on for an image "
                     "that needs none; the machine generates no device "
                     "tree");
        exit(1);
    }
    if (machine->firmware) {
        error_report("j784s4-evm: -bios is not supported; use -kernel or "
                     "tispl=");
        exit(1);
    }

    object_initialize_child(OBJECT(machine), "soc", &s->soc, TYPE_TI_J784S4);
    qdev_prop_set_uint8(DEVICE(&s->soc), "console-uart", s->console_uart);
    j784s4_evm_apply_part(s);
    qdev_prop_set_uint8(DEVICE(&s->soc), "soc-variant", s->soc_variant);
    if (s->aquila_hw_cfg == J784S4_EVM_HW_CFG_AUTO) {
        /*
         * hw-cfg=auto (the Aquila default): the RAM straps that match -m,
         * Toradex's aquila-am69.c HW_CFG_MEM_SZ_*: 0x02 8 GiB, 0x03 16
         * GiB (one rank; 0x01 is the two-rank 16 GiB part), 0x00 32 GiB
         * (any other size: 32 GiB's straps, U-Boot then describes 32 GiB).
         */
        s->aquila_hw_cfg = machine->ram_size == 8 * GiB ? 0x02 :
                           machine->ram_size == 16 * GiB ? 0x03 : 0x00;
    }
    if (s->aquila_hw_cfg >= 0) {
        /*
         * Aquila AM69: the SoM's HW_CFG straps, pull resistors on
         * MCU_ADC1_AIN3-7 = WKUP_GPIO0_82-86 (TDA4VH data sheet SPRSP79D
         * Table 5-1, mux mode 7): a 1 bit is a pull-up the line reads
         * high, over any -global wkup-gpio0-pull-up-hi bits.
         */
        uint64_t hi = object_property_get_uint(OBJECT(&s->soc),
                                               "wkup-gpio0-pull-up-hi",
                                               &error_abort);

        hi &= ~(0x1fULL << (82 - 64));
        hi |= (uint64_t)(s->aquila_hw_cfg & 0x1f) << (82 - 64);
        object_property_set_uint(OBJECT(&s->soc), "wkup-gpio0-pull-up-hi",
                                 hi, &error_abort);
    }
    if (machine->kernel_filename && !machine->dtb) {
        /*
         * bare-kernel=on, the hypervisor path: no EL3 on the
         * A72s, so arm_load_kernel() starts an ELF at EL2 too (with EL3 it
         * would start a non-Linux image at EL3 and turn QEMU's SMC PSCI
         * off); QEMU plays EL3 and answers PSCI over SMC.
         */
        qdev_prop_set_bit(DEVICE(&s->soc), "a72-has-el3", false);
    }
    if (s->board_soc_defaults) {
        /* a board type's PHYs and the like, under the user's properties */
        s->board_soc_defaults(s);
    }
    if (!s->skip_evm_phys) {
        j784s4_evm_apply_phys(s);
    }
    /* before realize: the switch's uplink is SoC state read at realize */
    j784s4_evm_add_switch(s);
    memcpy(s->soc.mcan_bus, s->mcan_bus, sizeof(s->mcan_bus));
    /* before realize: the MCANs behind transceivers get their buses */
    j784s4_evm_add_can_trcvs(s);
    j784s4_evm_apply_bootmode(s);
    s->soc.mcu_r5f = s->mcu_r5f || s->tiboot3;
    /*
     * The ROM runs only when the pins select a boot mode (TRM SPRUJ52E
     * 4.3.3: No-boot "ROM code is bypassed"); asked once, it warns.
     */
    s->soc.rom_boot = s->tiboot3 && j784s4_evm_rom_boots(s);
    s->soc.ctrlmmr_lock = s->ctrlmmr_lock;
    /* auto: the SoC's own (on, or -global ti-j784s4.offscope-alarm=) */
    if (s->offscope_alarm != ON_OFF_AUTO_AUTO) {
        object_property_set_bool(OBJECT(&s->soc), "offscope-alarm",
                                 s->offscope_alarm == ON_OFF_AUTO_ON,
                                 &error_fatal);
    }
    s->soc.psc_gate = s->psc_gate;
    s->soc.pad_electrical = s->pad_electrical;
    s->soc.r5f_num = s->r5f_num;
    s->soc.r5_lockstep_en = j784s4_evm_lockstep_mask(s->r5_lockstep);
    s->soc.r5_boot_notify = s->tiboot3 != NULL;
    /*
     * A72 code with no R5 SPL in front: QEMU leaves what that SPL would.
     * pad-electrical=auto reads it too (ti-j784s4-pads.c): no SPL
     * programs the board's pads.
     */
    if (s->spl_standin == ON_OFF_AUTO_ON && s->tiboot3) {
        error_report("j784s4-evm: spl-standin=on stands in for TI's R5 SPL, "
                     "which tiboot3= runs");
        exit(1);
    }
    s->soc.spl_standin = s->spl_standin == ON_OFF_AUTO_AUTO ?
        !s->tiboot3 && (machine->kernel_filename || s->tispl) :
        s->spl_standin == ON_OFF_AUTO_ON;
    if (s->device_type == TI_DMSC_DEV_TYPE_HS_SE && !s->smpkh) {
        error_report("j784s4-evm: device-type=hs-se needs smpkh= (the OTP's "
                     "SHA-512 of the customer key, 128 hex digits)");
        exit(1);
    }
    s->soc.device_type = s->device_type;
    s->soc.smpkh = s->smpkh;
    s->soc.efuse = s->efuse;
    s->soc.ext_otp = s->ext_otp;
    s->soc.swrev_sbl = s->swrev_sbl;
    s->soc.swrev_brdcfg = s->swrev_brdcfg;
    s->soc.keycnt = s->keycnt;
    s->soc.keyrev = s->keyrev;
    s->soc.smpkh_spki = s->smpkh_spki;
    for (int i = 0; i < TI_J784S4_SEC_FUSE_NUM; i++) {
        s->soc.sec_fuse[i] = s->sec_fuse[i];
    }
    /*
     * The security board configuration reaches TI's firmware from
     * tiboot3 (j784s4_evm_rom_sec_bcfg()). Where QEMU stands in for the
     * whole boot chain (tispl=, -kernel) TI's default one stands in too;
     * a bare machine has none until a guest sends it.
     */
    s->soc.sec_bcfg_standin = !s->tiboot3 &&
                              (s->tispl || machine->kernel_filename);
    s->soc.swrev_sysfw = s->swrev_sysfw;
    s->soc.auth_strict = s->auth_strict;
    /* a low-power exit: through TI's R5 SPL, or QEMU's stand-in for it */
    /*
     * The plain machine (no tispl=, no -kernel) is the SoC as hardware:
     * a low-power exit is its power-on with DDR kept, whoever boots it.
     */
    s->soc.lpm_cold_resume = s->tiboot3 || (!s->tispl &&
                                            !machine->kernel_filename);
    s->soc.lpm_core_resume = s->tispl != NULL;
    qemu_register_wakeup_support();
    s->pmic_suspend.notify = j784s4_evm_suspend;
    qemu_register_suspend_notifier(&s->pmic_suspend);
    if (s->tispl) {
        s->soc.a72_rvbar = j784s4_evm_parse_tispl(s);
        if (machine->ram_size < s->uboot_ram_size) {
            /*
             * TI's U-Boot dtb describes 32 GiB (2 GiB at 0x80000000, 30 GiB
             * at 0x880000000) and U-Boot hands that to Linux, which panics
             * in paging_init with less. Not an error: U-Boot alone, or
             * Linux with mem= in U-Boot's optargs, runs with less. The
             * size is the board's (uboot-ram-size: 32 GiB on the EVM).
             */
            uint64_t g = s->uboot_ram_size / GiB;

            warn_report("%s: tispl= with %" PRIu64 " MiB of RAM: "
                        "the board's U-Boot passes %" PRIu64 " GiB to "
                        "Linux, which panics with less; use -m %" PRIu64
                        "G with -object memory-backend-ram,id=ram,size=%"
                        PRIu64 "G,reserve=off -machine memory-backend=ram "
                        "(host memory is committed only as the guest "
                        "touches it)", object_get_typename(OBJECT(machine)),
                        machine->ram_size / MiB, g, g, g);
        }
    }
    sysbus_realize(SYS_BUS_DEVICE(&s->soc), &error_fatal);
    /* the board's level on each UART's CTS* pin (uart-cts) */
    for (int i = 0; i < TI_J784S4_MAIN_UART_NUM + 2; i++) {
        AM64Uart *u = i < TI_J784S4_MAIN_UART_NUM ? &s->soc.main_uart[i] :
                      i == TI_J784S4_MAIN_UART_NUM ? &s->soc.mcu_uart0 :
                      &s->soc.wkup_uart0;

        if (s->uart_cts & (1u << i)) {
            object_property_set_bool(OBJECT(u), "cts", true, &error_abort);
        }
    }
    for (int i = 0; i < TI_J784S4_OSPI_NUM && !s->skip_evm_ospi; i++) {
        if (i == 1 && s->skip_evm_ospi1) {
            continue;
        }
        for (int cs = 0; cs < j784s4_evm_ospi_cs_num[i]; cs++) {
            j784s4_evm_create_ospi_flash(s, i, cs);
        }
    }
    if (!s->skip_evm_emmc) {
        j784s4_evm_attach_emmc(s);
    }
    j784s4_evm_attach_sd(s);
    j784s4_evm_attach_i2c_targets(s);
    j784s4_evm_add_wake_pads(s);
    if (s->am69sk) {
        /* the SK-AM69's expanders and mux, where the EVM's exp2 was */
        j784s4_am69sk_init(s, &error_fatal);
    }
    if (s->board_init) {
        /* a board type's own parts (aquila-am69-*) */
        s->board_init(s, &error_fatal);
    }

    /* the banks are consecutive parts of machine->ram, in the given order */
    for (int i = 0; i < s->ddr_banks; i++) {
        g_autofree char *name = s->ddr_layout ?
            g_strdup_printf("j784s4.ddr%d", i) :
            g_strdup(i ? "j784s4.ddr-hi" : "j784s4.ddr-lo");

        memory_region_init_alias(&s->ddr[i], OBJECT(machine), name,
                                 machine->ram, offset, s->ddr_size[i]);
        memory_region_add_subregion(sysmem, s->ddr_base[i], &s->ddr[i]);
        ti_j784s4_ddr_add_bank(&s->soc, sysmem, s->ddr_base[i], &s->ddr[i],
                               s->ddr_size[i]);
        offset += s->ddr_size[i];
    }

    j784s4_evm_rom_dev_boot(s);
    if (s->tiboot3) {
        /*
         * The R5 boot path: the R5 starts in its SPL as TI's ROM leaves it;
         * the A72s stay off (start-powered-off) until the SPL starts them.
         */
        s->rom_spi_n = 0;
        s->r5f_entry = s->soc.rom_boot ? j784s4_evm_load_tiboot3(s) :
                                         UINT32_MAX;
        /*
         * the ROM's MCU_OSPI set-ups, again after each system reset
         * (j784s4_evm_machine_reset(), once the devices are reset)
         */
        s->rom_ospi_again = s->rom_spi_n > 0;
        /* the ROM's pad set-up, at each system reset (machine reset) */
        s->rom_pads = s->soc.rom_boot;
        /* the image's core_opts Split (Boot Info) */
        ti_dmsc_set_r5_rom_split(&s->soc.dmsc, s->rom_r5_split);
        if (s->r5f_entry == UINT32_MAX) {
            /* refused by the ROM: the R5 stays in reset, QEMU runs on */
            CPU(&s->soc.r5[0].cpu)->start_powered_off = true;
        }
        if (s->rom_uart.img) {
            /* UART boot: the image comes after each reset */
            s->rom_uart.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                             j784s4_evm_rom_uart_poll, s);
        }
        if (s->rom_eth.img) {
            /* Ethernet boot: the image comes after each reset */
            s->rom_eth.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                            j784s4_evm_rom_eth_poll, s);
        }
        qemu_register_reset(j784s4_evm_r5f_reset, s);
        j784s4_evm_register_r5_reset(s, 1);
        /*
         * A system reset (Linux reboot: TF-A's SYSTEM_RESET, TISCI
         * SYS_RESET) powers all eight A72s off again, as at cold boot
         * (start-powered-off with the R5); the SPL restarts core 0 by
         * MAIN PSC LPSC 80. Without this the old A72 code kept running
         * while the R5 SPL started again.
         */
        j784s4_evm_register_a72_reset(s);
        trace_j784s4_evm_tiboot3_entry(s->r5f_entry);
        return;
    }
    if (s->mcu_r5f) {
        /*
         * The R5 at its reset vector, ATCM 0, as -device loader sets it
         * (the loader's own reset handler, registered after this one, puts
         * its PC on top); the A72s off, as above.
         */
        j784s4_evm_register_r5_reset(s, 0);
        j784s4_evm_register_a72_reset(s);
        return;
    }
    if (s->tispl) {
        /*
         * The firmware path: CPU 0 resets into EL3 at TF-A's entry (rvbar),
         * CPUs 1-7 stay off until TF-A's PSCI CPU_ON asks the DMSC; no
         * arm_load_kernel(), so no QEMU PSCI (TF-A answers PSCI at EL3).
         */
        j784s4_evm_load_tispl(s);
        j784s4_evm_register_a72_reset(s);
        j784s4_evm_register_r5_reset(s, 0);
        trace_j784s4_evm_tispl_entry(s->soc.a72_rvbar);
        return;
    }

    s->bootinfo.ram_size = s->ddr_size[0];
    s->bootinfo.loader_start = s->ddr_base[0];
    s->bootinfo.board_id = -1;
    s->bootinfo.psci_conduit = QEMU_PSCI_CONDUIT_SMC;
    for (int i = 0; i < TI_J784S4_A72_NUM; i++) {
        /* QEMU's PSCI is TI's BL31 here (target/arm/tcg/psci.c) */
        s->soc.a72[i].psci_k3_bl31 = true;
        /*
         * SYSTEM_RESET as TI's BL31 makes it: k3_system_reset() sends
         * TISCI SYS_RESET, WKUP_DMSC0's warm reset, "equivalent to
         * MCU_RESETz" (TRM SPRUJ52E Table 5-29; 5.3.7.3 for what it
         * keeps): the same warm reset as the tispl= path's, RESET_SRC_STAT
         * WARM_OUT_RST, pad config, DEVSTAT, power monitors, ESM pin and
         * VTM kept (ti_j784s4_warm_reset_request()), not a power-on.
         */
        /* HW-VERIFY(ctrl): a Linux reboot (PSCI SYSTEM_RESET) on the J784S4 is WKUP_DMSC0's warm reset, recorded as RESET_SRC_STAT WARM_OUT_RST (bit 16), with the pad configuration and DEVSTAT kept; TI: TRM SPRUJ52E Table 5-29 and 5.3.7.3 give the DMSC warm reset and what MCU_RESETz keeps, silent on PSCI; the route PSCI SYSTEM_RESET -> TISCI SYS_RESET is TI's TF-A (plat/ti/k3/common k3_system_reset, ti_sci_core_reboot), the source is not in the repo; check: EVM (or a TDA4VP88 board) with TI's SDK: in U-Boot unlock WKUP partition 0 (mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a), clear the causes (mw.l 0x43000050 0x01190b0b), boot Linux, run reboot, stop in U-Boot, md.l 0x43000050 1: the model is right at 0x00010000 */
        /* HW-VERIFY(ctrl): PSCI SYSTEM_RESET2 is not offered on the J784S4 (PSCI_FEATURES returns NOT_SUPPORTED, so Linux reboots with SYSTEM_RESET whatever reboot= mode it is given) and the model keeps QEMU's NOT_SUPPORTED for it; TI: silent (no PSCI in the TRM); TI's BL31 k3 platform is read as giving no system_reset2 hook, the source is not in the repo; check: EVM, Linux: a kernel module or U-Boot "smc 0x8400000a 0x84000012" (PSCI_FEATURES of SYSTEM_RESET2) returns 0xffffffff (NOT_SUPPORTED) if the model is right */
        s->soc.a72[i].psci_system_reset = ti_j784s4_sys_reset;
        s->soc.a72[i].psci_system_reset_opaque = &s->soc;
    }
    s->bootinfo.modify_dtb = j784s4_evm_modify_dtb;
    s->kernel_path = machine->kernel_filename != NULL;
    s->kernel_rom_first = rom_next_seq();
    arm_load_kernel(&s->soc.a72[0], machine, &s->bootinfo);
    s->kernel_rom_end = rom_next_seq();
}

static char *j784s4_evm_get_ospi0_flash(Object *obj, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    return g_strdup(s->ospi_flash[0] ? s->ospi_flash[0]
                                     : j784s4_evm_ospi_flash_default[0]);
}

static void j784s4_evm_set_ospi0_flash(Object *obj, const char *v,
                                       Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->ospi_flash[0]);
    s->ospi_flash[0] = g_strdup(v);
}

static char *j784s4_evm_get_ospi1_flash(Object *obj, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    return g_strdup(s->ospi_flash[1] ? s->ospi_flash[1]
                                     : j784s4_evm_ospi_flash_default[1]);
}

static void j784s4_evm_set_ospi1_flash(Object *obj, const char *v,
                                       Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->ospi_flash[1]);
    s->ospi_flash[1] = g_strdup(v);
}

/* ospi<I>-cs<C>-flash=: the flash on chip select C (1-3) of ospi<I> */
#define J784S4_EVM_OSPI_CS_FLASH_PROP(I, C)                                  \
static char *j784s4_evm_get_ospi##I##_cs##C##_flash(Object *obj,            \
                                                   Error **errp)            \
{                                                                           \
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);                     \
                                                                            \
    return g_strdup(s->ospi_cs_flash[I][C - 1] ?                            \
                    s->ospi_cs_flash[I][C - 1] : "none");                   \
}                                                                           \
                                                                            \
static void j784s4_evm_set_ospi##I##_cs##C##_flash(Object *obj,             \
                                                  const char *v,            \
                                                  Error **errp)             \
{                                                                           \
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);                     \
                                                                            \
    g_free(s->ospi_cs_flash[I][C - 1]);                                     \
    s->ospi_cs_flash[I][C - 1] = g_strdup(v);                               \
}

J784S4_EVM_OSPI_CS_FLASH_PROP(0, 1)
J784S4_EVM_OSPI_CS_FLASH_PROP(0, 2)
J784S4_EVM_OSPI_CS_FLASH_PROP(0, 3)
J784S4_EVM_OSPI_CS_FLASH_PROP(1, 1)

static char *j784s4_evm_get_board_serial(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->board_serial);
}

static void j784s4_evm_set_board_serial(Object *obj, const char *v,
                                        Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    if (strlen(v) != 4 || !g_str_is_ascii(v) ||
        !g_ascii_isprint(v[0]) || !g_ascii_isprint(v[1]) ||
        !g_ascii_isprint(v[2]) || !g_ascii_isprint(v[3])) {
        error_setg(errp, "board-serial must be 4 printable ASCII characters");
        return;
    }
    g_free(s->board_serial);
    s->board_serial = g_strdup(v);
}

static char *j784s4_evm_get_dtbo(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->dtbo);
}

static char *j784s4_evm_get_ddr_layout(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->ddr_layout);
}

static void j784s4_evm_set_ddr_layout(Object *obj, const char *v,
                                      Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->ddr_layout);
    s->ddr_layout = g_strdup(v);
}

static void j784s4_evm_set_dtbo(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->dtbo);
    s->dtbo = g_strdup(v);
}

static char *j784s4_evm_get_tispl(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->tispl);
}

static void j784s4_evm_set_tispl(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->tispl);
    s->tispl = g_strdup(v);
}

/*
 * part=: the J784S4-family part on the board, by TI's base part number
 * (data sheet SPRSP79D 9.1.2 Table 9-1, field BBBBBBBB; Table 4-1): the
 * SoC variant with that part's cuts and its WKUP JTAG_USER_ID (DEVICE_ID
 * from Table 4-1, PKG 5: the ALY package, TRM SPRUJ52E Table 1-2).
 * tda4vh88: the full part, the model's default (as before); tda4vp88:
 * C71SS0-2, DDRSS0-2, one video codec, DEVICE_FEATURE1/3/4 to match;
 * xj784s4: the preproduction superset (Table 4-1 note 10), the full die;
 * tda4ah88 and tda4ap88: tda4vh88 and tda4vp88 without the GPU (Table
 * 4-1 GPU "No", DEVICE_ID 0x2BC8 and 0x2BD8): the SoC's has-gpu property
 * off, so no GPU wrapper at 0x4e20000000 and DEVICE_FEATURE1 bit 12
 * clear (ti_j784s4_realize_gpu() says what stays).
 * On j742s2-evm (the J742S2 die), the parts of data sheet SPRSPB4C (9.1.2
 * Table 8-1, Table 4-1), JTAG_USER_ID PKG 7 (AND, 27 mm): xj742s2, the
 * preproduction superset (note 10, DEVICE_ID 0x2B25), the machine's
 * default (as before); tda4vpe6 (0x2BEA), tda4ape6 (0x2BEB), tda4vpe4
 * (0x2BE8) and tda4ape4 (0x2BE9), each with the SoC's fused-cuts on
 * (DEVICE_FEATURE0/1/3 show A72 cluster 1, C71SS3, DDRSS2/3 and SERDES2
 * off: Table 4-1 "Quad Core", "Tri Core", "No", note 6); the A parts
 * without the GPU (has-gpu off), the xPE4 parts also without SERDES0
 * (note 6), VPAC1 (VPAC "1") and CODEC1 ("Enc/Dec 480MP/s"): has-serdes0,
 * has-vpac1, has-codec1 off. Their MSMC "4MB" is not cut (a HW-VERIFY in
 * hw/arm/ti-j784s4.c).
 * On am69-sk and aquila-am69* (the J784S4 die as AM69/AM69A), the parts
 * of data sheet SPRSP92F (11.1.2 Table 11-1, Table 4-1), JTAG_USER_ID PKG
 * 5 (ALY, the family's one package): am69a98 (0x2BE0), am69a78 (0x2BE2,
 * GPU "No": has-gpu off) and am6958 (0x2BE3, C7x/MMA, DMPAC and VPAC
 * "No": has-c7x, has-dmpac, has-vpac0 and has-vpac1 off), all with UFS
 * "No" (has-ufs off). The default (no part=) stays tda4vh88 (0x2BC0), as
 * before: neither the data sheet nor the board files held name the part
 * on the SK-AM69 or the Aquila AM69 SoM. Not cut: R5F, listed as two
 * dual cores (device management, general compute; note 11 reserves
 * R5FSS1 for TI code) against the die's four clusters, which TI's own
 * SK-AM69 dtb all enables.
 * HW-VERIFY(efuse): the SK-AM69 and the Aquila AM69 SoM read WKUP JTAG_USER_ID 0x2BC00005 (TDA4VH88, the model's default on these machines); TI: SPRSP92F Table 4-1 gives the AM69 parts DEVICE_ID 2BE0h (AM69A98), 2BE2h (AM69A78) and 2BE3h (AM6958) and 11.1.2 the ALY package only, and its 4.1 says the Aquila AM69 is "based on our AM69" with a 32 TOPS NPU (AM6958 has no C7x/MMA), but no document held names the part either board carries; check: U-Boot md.l 0x43000018 1 on each board, then make the part read the machine's default
 * HW-VERIFY(r5f): on the AM69 parts all four R5F clusters (MCU_R5FSS0, R5FSS0-2) are present and DEVICE_FEATURE1 (0x43000064) bits 5:0 read 1 as on TDA4VH88; TI: SPRSP92F Table 4-1 lists Arm R5F "Dual Core" for device management and "Dual Core" for general compute (TDA4VH88: "Octal Core") and note 11 reserves MCU_R5FSS0 and R5FSS1 for TI code, while TI's k3-am69-sk dtb (SDK 11.02.02.05) enables main_r5fss0-2; check: U-Boot md.l 0x43000064 1 on an SK-AM69 (bits 5:0)
 * Offered on j784s4-evm, j742s2-evm and the AM69 machines
 * (j784s4_evm_instance_init()), each with its own set of parts: part=
 * takes no other set's part. An explicit -global
 * ti-j784s4.jtag-user-id= or efuse=JTAG_USER_ID= still wins.
 * PCIe: TDA4xP allows "1x4L or 2x2L" of the four controllers (SPRSP79D
 * Table 4-1 note 12), a limit on use; the J742S2 parts the same (SPRSPB4C
 * Table 4-1 note 12, every part). Sheet 76 has PCIe enable fuses for two
 * of the four controllers, DEVICE_FEATURE3 bits 4 PCIE0 and 5 PCIE1 (none
 * for PCIE2/3), but no data sheet gives a part fewer PCIe instances, so
 * both stay set on every part. The model's four PCIe controllers
 * (hw/pci-host/ti-j7-pcie.c: link state with no device, CP_INTD, the
 * SERDES gate, the Root Port's IDs) are on every part, so no part cuts
 * anything there.
 * CPSW9G: TDA4xP is listed with "4 port" against TDA4xH's 8, and note 7
 * of SPRSP79D Table 4-1 makes it a cap on how many ports a board uses,
 * any four of the eight; no register reads differently by part (one
 * DEVICE_FEATURE6 bit for the whole switch, a fixed port count in
 * SUBSYSTEM_CONFIG), so main_cpsw0 keeps its 8 ports on every part.
 * HW-VERIFY(serdes): on TDA4VP88 all four PCIe controllers (PCIE0-3) and their SERDES lanes are present and answer as on TDA4VH88, and only their use is limited to one x4 or two x2 links (no PCIe fuse bit; the model gives every part all four ti-j7-pcie controllers); TI: SPRSP79D Table 4-1 gives TDA4xP PCIE "1x4L or 2x2L" and note 12: "the system designer can choose any available PCIe instances or available PORTS, but must limit to a maximum of 1x4L or 2x2L", silent on what a third controller or more lanes do; sheet 76's DEVICE_FEATURE3 has PCIE0 (bit 4) and PCIE1 (bit 5) enable fuses (none for PCIE2/3), with no part's value; check: on a TDA4VP88 board read each PCIe controller's first word (U-Boot md.l 0x02900000 1, 0x02910000 1, 0x02920000 1, 0x02930000 1) with its LPSC on, and note value or abort
 */
/* the AM69 machines' set of parts (j784s4_evm_part_set()) */
#define J784S4_EVM_PARTS_AM69   0xff

static const struct {
    const char *name;
    uint8_t set;            /* soc_variant (the die), or AM69 */
    uint8_t variant;
    uint32_t jtag_user_id;
    bool gpu;
    bool pe4;               /* no SERDES0, VPAC1, CODEC1 (TDA4xPE4) */
    bool fused_cuts;
    bool no_ufs;            /* no UFS0 (the AM69 parts) */
    bool no_vision;         /* no C7x/MMA, DMPAC, VPAC (AM6958) */
} j784s4_evm_parts[] = {
    /* the J784S4 die (j784s4-evm); the first of a die is its default */
    { "tda4vh88", TI_J784S4_VARIANT_J784S4, TI_J784S4_VARIANT_J784S4,
      TI_J784S4_JTAG_USER_ID, true, false, false },
    { "tda4ah88", TI_J784S4_VARIANT_J784S4, TI_J784S4_VARIANT_J784S4,
      TI_TDA4AH88_JTAG_USER_ID, false, false, false },
    { "tda4vp88", TI_J784S4_VARIANT_J784S4, TI_J784S4_VARIANT_TDA4XP,
      TI_TDA4VP88_JTAG_USER_ID, true, false, false },
    { "tda4ap88", TI_J784S4_VARIANT_J784S4, TI_J784S4_VARIANT_TDA4XP,
      TI_TDA4AP88_JTAG_USER_ID, false, false, false },
    { "xj784s4",  TI_J784S4_VARIANT_J784S4, TI_J784S4_VARIANT_J784S4,
      TI_XJ784S4_JTAG_USER_ID, true, false, false },
    /* the J742S2 die (j742s2-evm) */
    { "xj742s2",  TI_J784S4_VARIANT_J742S2, TI_J784S4_VARIANT_J742S2,
      TI_J742S2_JTAG_USER_ID, true, false, false },
    { "tda4vpe6", TI_J784S4_VARIANT_J742S2, TI_J784S4_VARIANT_J742S2,
      TI_TDA4VPE6_JTAG_USER_ID, true, false, true },
    { "tda4ape6", TI_J784S4_VARIANT_J742S2, TI_J784S4_VARIANT_J742S2,
      TI_TDA4APE6_JTAG_USER_ID, false, false, true },
    { "tda4vpe4", TI_J784S4_VARIANT_J742S2, TI_J784S4_VARIANT_J742S2,
      TI_TDA4VPE4_JTAG_USER_ID, true, true, true },
    { "tda4ape4", TI_J784S4_VARIANT_J742S2, TI_J784S4_VARIANT_J742S2,
      TI_TDA4APE4_JTAG_USER_ID, false, true, true },
    /* the AM69 machines (the J784S4 die): the default as before */
    { "tda4vh88", J784S4_EVM_PARTS_AM69, TI_J784S4_VARIANT_J784S4,
      TI_J784S4_JTAG_USER_ID, true, false, false },
    { "am69a98", J784S4_EVM_PARTS_AM69, TI_J784S4_VARIANT_J784S4,
      TI_AM69A98_JTAG_USER_ID, true, false, false, true, false },
    { "am69a78", J784S4_EVM_PARTS_AM69, TI_J784S4_VARIANT_J784S4,
      TI_AM69A78_JTAG_USER_ID, false, false, false, true, false },
    { "am6958", J784S4_EVM_PARTS_AM69, TI_J784S4_VARIANT_J784S4,
      TI_AM6958_JTAG_USER_ID, true, false, false, true, true },
};

/* the board's set of parts: its die's, or the AM69 machines' */
static uint8_t j784s4_evm_part_set(J784S4EvmMachineState *s)
{
    if (object_dynamic_cast(OBJECT(s), TYPE_AM69_SK_MACHINE) ||
        object_dynamic_cast(OBJECT(s), TYPE_AQUILA_AM69_MACHINE)) {
        return J784S4_EVM_PARTS_AM69;
    }
    return s->soc_variant;
}

static char *j784s4_evm_get_part(Object *obj, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    if (s->part) {
        return g_strdup(s->part);
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_evm_parts); i++) {
        if (j784s4_evm_parts[i].set == j784s4_evm_part_set(s)) {
            return g_strdup(j784s4_evm_parts[i].name);
        }
    }
    return g_strdup("");
}

static void j784s4_evm_set_part(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    g_autoptr(GString) names = g_string_new(NULL);
    const char *last = NULL;

    for (int i = 0; i < ARRAY_SIZE(j784s4_evm_parts); i++) {
        if (j784s4_evm_parts[i].set != j784s4_evm_part_set(s)) {
            continue;
        }
        if (!g_ascii_strcasecmp(v, j784s4_evm_parts[i].name)) {
            g_free(s->part);
            s->part = g_strdup(j784s4_evm_parts[i].name);
            return;
        }
        if (last) {
            g_string_append_printf(names, "%s%s", names->len ? ", " : "",
                                   last);
        }
        last = j784s4_evm_parts[i].name;
    }
    error_setg(errp, "part must be %s or %s", names->str, last);
}

/*
 * Apply part= before the SoC realizes: its variant, its has-gpu,
 * has-serdes0, has-vpac0, has-vpac1, has-codec1, has-ufs, has-c7x,
 * has-dmpac and fused-cuts properties, and its
 * JTAG_USER_ID unless -global ti-j784s4.jtag-user-id= gave one (the SoC's
 * globals are applied when it is initialized).
 */
static void j784s4_evm_apply_part(J784S4EvmMachineState *s)
{
    if (!s->part) {
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_evm_parts); i++) {
        /* part= takes only the board's own set's parts */
        if (!strcmp(s->part, j784s4_evm_parts[i].name) &&
            j784s4_evm_parts[i].set == j784s4_evm_part_set(s)) {
            DeviceState *soc = DEVICE(&s->soc);
            bool vision = !j784s4_evm_parts[i].no_vision;

            s->soc_variant = j784s4_evm_parts[i].variant;
            qdev_prop_set_bit(soc, "has-gpu", j784s4_evm_parts[i].gpu);
            qdev_prop_set_bit(soc, "has-serdes0", !j784s4_evm_parts[i].pe4);
            qdev_prop_set_bit(soc, "has-vpac0", vision);
            qdev_prop_set_bit(soc, "has-vpac1",
                              !j784s4_evm_parts[i].pe4 && vision);
            qdev_prop_set_bit(soc, "has-codec1", !j784s4_evm_parts[i].pe4);
            qdev_prop_set_bit(soc, "has-ufs", !j784s4_evm_parts[i].no_ufs);
            qdev_prop_set_bit(soc, "has-c7x", vision);
            qdev_prop_set_bit(soc, "has-dmpac", vision);
            qdev_prop_set_bit(soc, "fused-cuts",
                              j784s4_evm_parts[i].fused_cuts);
            if (!object_property_get_uint(OBJECT(&s->soc), "jtag-user-id",
                                          &error_abort)) {
                qdev_prop_set_uint32(DEVICE(&s->soc), "jtag-user-id",
                                     j784s4_evm_parts[i].jtag_user_id);
            }
            return;
        }
    }
    g_assert_not_reached();
}

static const char *const j784s4_evm_dev_types[] = { "gp", "hs-fs", "hs-se" };

static char *j784s4_evm_get_device_type(Object *obj, Error **errp)
{
    return g_strdup(j784s4_evm_dev_types[J784S4_EVM_MACHINE(obj)->device_type]);
}

static void j784s4_evm_set_device_type(Object *obj, const char *v,
                                       Error **errp)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_evm_dev_types); i++) {
        if (!strcmp(v, j784s4_evm_dev_types[i])) {
            J784S4_EVM_MACHINE(obj)->device_type = i;
            return;
        }
    }
    error_setg(errp, "device-type must be gp, hs-fs or hs-se");
}

/*
 * efuse=: the eFuses, "NAME=value,..." (';' also separates; ",," on the
 * command line), or "@path" for a file of NAME=value lines ('#' starts a
 * comment). NAME is an eFuse-loaded CTRL_MMR register (TI's sheet 76
 * name, checked when the SoC realizes;
 * docs/j784s4/blocks/clocks-reset-power/registers.md) or one of the
 * machine's fuse properties below, set as if given on its own (a later
 * -machine option of the same name wins over it): the security fuses
 * (device-type, smpkh, smpkh-format, swrev-sbl, swrev-sysfw,
 * swrev-brdcfg, keycnt, keyrev, ext-otp, bmpkh, smek, bmek, kek,
 * soc-uid) and the R5F lockstep fuses
 * (r5-lockstep). One file then holds a whole part's fuses.
 */
static const char *const j784s4_evm_fuse_props[] = {
    "device-type", "smpkh", "smpkh-format", "swrev-sbl", "swrev-sysfw",
    "swrev-brdcfg", "keycnt", "keyrev", "ext-otp", "r5-lockstep",
    "bmpkh", "smek", "bmek", "kek", "soc-uid",
};

static char *j784s4_evm_get_efuse(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->efuse);
}

static void j784s4_evm_set_efuse(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    g_autofree char *text = NULL;
    g_autoptr(GString) out = g_string_new("");
    g_auto(GStrv) pairs = NULL;

    if (v[0] == '@') {
        g_auto(GStrv) lines = NULL;
        g_autoptr(GString) all = g_string_new("");

        if (!g_file_get_contents(v + 1, &text, NULL, NULL)) {
            error_setg(errp, "efuse: cannot read %s", v + 1);
            return;
        }
        lines = g_strsplit(text, "\n", -1);
        for (int i = 0; lines[i]; i++) {
            char *hash = strchr(lines[i], '#');

            if (hash) {
                *hash = 0;
            }
            g_string_append_printf(all, "%s;", lines[i]);
        }
        pairs = g_strsplit(all->str, ";", -1);
    } else {
        pairs = g_strsplit_set(v, ",;", -1);
    }
    for (int i = 0; pairs[i]; i++) {
        char *p = g_strstrip(pairs[i]), *eq = strchr(p, '=');
        bool prop = false;

        if (!*p) {
            continue;
        }
        if (eq) {
            g_autofree char *key = g_strstrip(g_strndup(p, eq - p));

            for (size_t k = 0; k < ARRAY_SIZE(j784s4_evm_fuse_props); k++) {
                if (!strcmp(key, j784s4_evm_fuse_props[k])) {
                    prop = true;
                }
            }
            if (prop && !object_property_parse(obj, key, g_strstrip(eq + 1),
                                               errp)) {
                return;
            }
        }
        if (!prop) {
            g_string_append_printf(out, "%s%s", out->len ? ";" : "", p);
        }
    }
    g_free(s->efuse);
    s->efuse = g_strdup(out->str);
}

static char *j784s4_evm_get_ext_otp(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->ext_otp);
}

static void j784s4_evm_set_ext_otp(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    if (strlen(v) > 256 || strspn(v, "0123456789abcdefABCDEF") != strlen(v)) {
        error_setg(errp, "ext-otp must be up to 256 hex digits (32 MMRs, "
                   "MMR 0 first)");
        return;
    }
    g_free(s->ext_otp);
    s->ext_otp = g_strdup(v);
}

static char *j784s4_evm_get_smpkh(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->smpkh);
}

static void j784s4_evm_set_smpkh(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    if (strlen(v) != 128 || strspn(v, "0123456789abcdefABCDEF") != 128) {
        error_setg(errp, "smpkh must be 128 hex digits (a SHA-512)");
        return;
    }
    g_free(s->smpkh);
    s->smpkh = g_strdup(v);
}

/* bmpkh, smek, bmek, kek, soc-uid: hex digit strings; opaque: the slot */
static void j784s4_evm_get_sec_fuse(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp)
{
    char **slot = opaque;
    char *val = *slot ? *slot : (char *)"";

    visit_type_str(v, name, &val, errp);
}

static void j784s4_evm_set_sec_fuse(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp)
{
    char **slot = opaque;
    size_t want = !strcmp(name, "bmpkh") ? 128 : 64;
    g_autofree char *val = NULL;

    if (!visit_type_str(v, name, &val, errp)) {
        return;
    }
    if (strlen(val) != want || strspn(val, "0123456789abcdefABCDEF") != want) {
        error_setg(errp, "%s must be %zu hex digits", name, want);
        return;
    }
    g_free(*slot);
    *slot = g_steal_pointer(&val);
}

static char *j784s4_evm_get_smpkh_format(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->smpkh_spki ? "spki"
                                                        : "rsapublickey");
}

static void j784s4_evm_set_smpkh_format(Object *obj, const char *v,
                                        Error **errp)
{
    if (strcmp(v, "spki") && strcmp(v, "rsapublickey")) {
        error_setg(errp, "smpkh-format must be rsapublickey or spki");
        return;
    }
    J784S4_EVM_MACHINE(obj)->smpkh_spki = !strcmp(v, "spki");
}

static char *j784s4_evm_get_rom_fail(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->rom_fail_exit ? "exit" : "hang");
}

static void j784s4_evm_set_rom_fail(Object *obj, const char *v, Error **errp)
{
    if (strcmp(v, "exit") && strcmp(v, "hang")) {
        error_setg(errp, "rom-fail must be hang or exit");
        return;
    }
    J784S4_EVM_MACHINE(obj)->rom_fail_exit = !strcmp(v, "exit");
}

static char *j784s4_evm_get_tiboot3(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->tiboot3);
}

static void j784s4_evm_set_tiboot3(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->tiboot3);
    s->tiboot3 = g_strdup(v);
}

static char *j784s4_evm_get_i2c_boot_eeprom(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->i2c_boot_eeprom);
}

static void j784s4_evm_set_i2c_boot_eeprom(Object *obj, const char *v,
                                           Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->i2c_boot_eeprom);
    s->i2c_boot_eeprom = g_strdup(v);
}

static bool j784s4_evm_get_pmic_rtc_running(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->pmic_rtc_running;
}

static void j784s4_evm_set_pmic_rtc_running(Object *obj, bool v,
                                            Error **errp)
{
    J784S4_EVM_MACHINE(obj)->pmic_rtc_running = v;
}

static bool j784s4_evm_get_pmic_esm_pins(Object *obj, Error **errp)
{
    return !J784S4_EVM_MACHINE(obj)->pmic_esm_unwired;
}

static void j784s4_evm_set_pmic_esm_pins(Object *obj, bool v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->pmic_esm_unwired = !v;
}

static char *j784s4_evm_get_gmsl(Object *obj, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    return g_strdup(s->gmsl && s->gmsl[0] ? s->gmsl : "none");
}

static void j784s4_evm_set_gmsl(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->gmsl);
    s->gmsl = strcmp(v, "none") ? g_strdup(v) : NULL;
}

static char *j784s4_evm_get_r5f(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->r5f);
}

static void j784s4_evm_set_r5f(Object *obj, const char *v, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->r5f);
    s->r5f = g_strdup(v);
}

static char *j784s4_evm_get_r5_lockstep(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->r5_lockstep);
}

static void j784s4_evm_set_r5_lockstep(Object *obj, const char *v,
                                       Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->r5_lockstep);
    s->r5_lockstep = g_strdup(v);
}

static bool j784s4_evm_get_auth_strict(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->auth_strict;
}

static void j784s4_evm_set_auth_strict(Object *obj, bool v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->auth_strict = v;
}

static int j784s4_evm_get_ctrlmmr_lock(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->ctrlmmr_lock;
}

static void j784s4_evm_set_ctrlmmr_lock(Object *obj, int v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->ctrlmmr_lock = v;
}

static int j784s4_evm_get_offscope_alarm(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->offscope_alarm;
}

static void j784s4_evm_set_offscope_alarm(Object *obj, int v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->offscope_alarm = v;
}

/* psc-gate: off, log, on (J784S4PscGateMode, ti-j784s4-psc-gate.c) */
static const char *const j784s4_evm_psc_gate_names[] = { "off", "log", "on" };

static char *j784s4_evm_get_psc_gate(Object *obj, Error **errp)
{
    return g_strdup(j784s4_evm_psc_gate_names[
                        J784S4_EVM_MACHINE(obj)->psc_gate]);
}

static void j784s4_evm_set_psc_gate(Object *obj, const char *v, Error **errp)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_evm_psc_gate_names); i++) {
        if (!strcmp(v, j784s4_evm_psc_gate_names[i])) {
            J784S4_EVM_MACHINE(obj)->psc_gate = i;
            return;
        }
    }
    error_setg(errp, "psc-gate: '%s' is not off, log or on", v);
}

static int j784s4_evm_get_pad_electrical(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->pad_electrical;
}

static void j784s4_evm_set_pad_electrical(Object *obj, int v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->pad_electrical = v;
}

static bool j784s4_evm_get_mcu_r5f(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->mcu_r5f;
}

static void j784s4_evm_set_mcu_r5f(Object *obj, bool v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->mcu_r5f = v;
}

static void j784s4_evm_get_pins(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    uint32_t val = !strcmp(name, "mcu-bootmode") ? s->mcu_bootmode :
                   s->main_bootmode;

    visit_type_uint32(v, name, &val, errp);
}

static void j784s4_evm_set_pins(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    bool mcu = !strcmp(name, "mcu-bootmode");
    uint32_t val;

    if (!visit_type_uint32(v, name, &val, errp)) {
        return;
    }
    if (val > (mcu ? 0x3ff : 0xff)) {
        error_setg(errp, "%s=0x%x: the pins are %s", name, val,
                   mcu ? "MCU_BOOTMODE 9:0" : "BOOTMODE 7:0");
        return;
    }
    if (mcu) {
        s->mcu_bootmode = val;
        s->mcu_bootmode_set = true;
    } else {
        s->main_bootmode = val;
        s->main_bootmode_set = true;
    }
}

static char *j784s4_evm_get_bootmode(Object *obj, Error **errp)
{
    return g_strdup(J784S4_EVM_MACHINE(obj)->bootmode);
}

static void j784s4_evm_set_bootmode(Object *obj, const char *v,
                                    Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    g_free(s->bootmode);
    s->bootmode = g_strdup(v);
}

/*
 * MCAN buses: mcan-main0-bus .. mcan-main17-bus and
 * mcan-mcu0-bus, mcan-mcu1-bus link an instance to a can-bus object,
 * e.g. -object can-bus,id=can0 -machine mcan-mcu0-bus=can0,
 * mcan-main16-bus=can0. An instance without a bus still runs (loopback;
 * its frames go nowhere and succeed).
 */
static void j784s4_evm_add_mcan_props(ObjectClass *oc)
{
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        g_autofree char *name = i < TI_J784S4_MCAN_MAIN_NUM ?
            g_strdup_printf("mcan-main%d-bus", i) :
            g_strdup_printf("mcan-mcu%d-bus", i - TI_J784S4_MCAN_MAIN_NUM);

        object_class_property_add_link(oc, name, TYPE_CAN_BUS,
            offsetof(J784S4EvmMachineState, mcan_bus) +
            i * sizeof(CanBusState *),
            object_property_allow_set_link, OBJ_PROP_LINK_STRONG);
        object_class_property_set_description(oc, name,
            "can-bus object for this MCAN instance");
    }
}

/*
 * The pads the ROM sets for its boot interface (TRM SPRUJ52E 4.3.4 to
 * 4.3.17, the "Pin Usage" tables 4-14 to 4-52): each pad's PADCONFIG
 * (WKUP_CTRL_MMR0 / CTRL_MMR0 + 0x1C000 + 4n, register workbook sheet 76)
 * gets the table's pinmux (MUXMODE 3:0), pull enable (PULLUDEN 16, active
 * low: every table says Disable, so 1), pull direction (PULLTYPESEL 17,
 * Up 1, Down 0; Fast-xSPI's n/a leaves it), driver index 0 (DRV_STR
 * 20:19) and Rx En/Dis (RXACTIVE 18); TX_DIS 21 is cleared (the tables
 * are silent: HW-VERIFY below). The other bits keep their values. The
 * primary mode's pads, then, when the ROM booted the backup mode
 * (j784s4_evm_rom_boot_from()), the backup's, its one config pin
 * BOOTMODE7 (Table 4-11) in its table's field. The device pins are the
 * data sheet's (SPRSP79D Table 5-1) PADCONFIG numbers: MCU_OSPI0 CLK
 * W0, LBCLKO W1, DQS W2, D0-D7 W3-W10, CSn0 W11, CSn1 W12, CSn2 W14, CSn3
 * W15; MCU_OSPI1 CLK W16, D0-D3 W19-W22, CSn0 W23, CSn1 W24;
 * WKUP_GPIO0_12/13 (MCU_UART0 TXD/RXD at mux 0) W60/W61; WKUP_UART0 RXD
 * W44, TXD W45; MCU_I2C0 SCL W66, SDA W67; MMC1 DAT3-DAT0 60-63, CLKLB
 * 64, CLK 65, CMD 66 (MAIN);
 * MCU_RGMII1 TX_CTL W26, RX_CTL W27, TD3-TD0 W28-W31, TXC W32, RXC W33,
 * RD3-RD0 W34-W37, MCU_MDIO0 MDIO W38, MDC W39 (TDA4VP data sheet Table
 * 5-1, the same balls).
 * Per mode and config pin (BOOTMODE 6:4, MCU Only = 1 reads them 0, the
 * tables' "MCU Only=1 Value"):
 *   OSPI, xSPI, Fast-xSPI, Serial NAND (Tables 4-16, 4-28, 4-34, 4-52):
 *     MCU_OSPI0 all 13 pins, mux 0;
 *   Hyperflash (Table 4-14): the same at mux 1, CSn2 and CSn3 at mux 2
 *     with Rx;
 *   QSPI (4-17): BOOTMODE6 1 port 0 (Table 4-18: OSPI0 CLK, D0-D3,
 *     CSn0/1), 0 port 1 (4-19: the same of OSPI1);
 *   SPI (4-22): BOOTMODE6 0 port 0 (4-23: OSPI0 CLK, D0, D1, CSn0/1),
 *     1 port 1 (4-24);
 *   I2C (4-36): MCU_I2C0 SCL and SDA, Rx on both;
 *   UART (4-48): BOOTMODE4 0 MCU_UART0 on WKUP_GPIO0_12/13 (4-49), 1
 *     WKUP_UART0 (4-50); TXD Rx off, RXD Rx on;
 *   MMC/SD (4-37): BOOTMODE6 1 port 1 (4-38: DAT3-DAT0, CLKB, CLK, CMD;
 *     BOOTMODE5 1, 1-bit: of the data lines DAT0 only); port 0 has no
 *     pin mux (nor eMMC's port 0, 4.3.12);
 *   Ethernet RGMII (4-41, 4-44): MCU_RGMII1's 12 pins at mux 0, pull
 *     Down, Rx on RX_CTL, RXC, RD3-RD0; MCU_MDIO0 MDIO (Rx) and MDC, pull
 *     Up, only with BOOTMODE4 0 (link status by MDIO PHY scan, note 1);
 *   Ethernet RMII (4-42, 4-45): TX_CTL (CRS_DV), RX_CTL (RX_ER), TD1,
 *     TD0, TXC (TX_EN), RXC (REF_CLK), RD1, RD0 at mux 1, pull Down, Rx
 *     on CRS_DV, RX_ER, REF_CLK, RXD1/0; MCU_MDIO0 as above, always.
 * Not set: eMMC port 1 (TI gives no table), MCU_CLKOUT0 of RMII's
 * BOOTMODE6 (not in Table 4-45), MMC1_SDCD of Table 4-38 (the data
 * sheet has no ball of that name: MMC1_SDCD is mux 8 of another pad, not
 * Table 4-38's mux 0); USB and PCIe boot are out of scope.
 */
/* HW-VERIFY(boot): the ROM clears TX_DIS on every pad of its boot interface's "Pin Usage" table (inputs too) and leaves ST_EN, DEBOUNCE_SEL and the deep-sleep and wake fields at their reset values; it sets the pads before it reads the medium, the primary mode's first and the backup mode's only when it goes to the backup; MCU_MDIO0 is set in a backup RGMII boot (BOOTMODE7 0: Table 4-43 gives no link status field, read as PHY scan); TI's "MMC1_CLKB" of Table 4-38 is the MMC1_CLKLB pad (CTRL_MMR0 PADCONFIG64, no ball); TI: TRM SPRUJ52E Tables 4-14 to 4-52 give pull enable, pull direction, driver index, Rx and pinmux only, and name the pins without PADCONFIG numbers; check: on the EVM, a tiboot3.bin whose R5 program prints WKUP_PADCONFIG0-24 (0x4301C000-0x4301C060) before touching any pad, booted from OSPI (and QSPI, SPI, UART, I2C, SD from MMC1): bit 21 clear and bits 20:16 and 3:0 as the table says mean the model is right; the MAIN PADCONFIG64 (0x0011C100) value after an SD boot shows CLKB */
typedef struct J784S4RomPad {
    bool wkup;
    uint8_t pad;
    uint8_t mux;
    bool rx;
} J784S4RomPad;

#define J784S4_PAD_MUXMODE      0xfu
#define J784S4_PAD_PULLUDEN     (1u << 16)      /* 1: pull disabled */
#define J784S4_PAD_PULLTYPESEL  (1u << 17)      /* 1: pull up */
#define J784S4_PAD_RXACTIVE     (1u << 18)
#define J784S4_PAD_DRV_STR      (3u << 19)
#define J784S4_PAD_TX_DIS       (1u << 21)
#define J784S4_PAD_FIRST        0x1c000

/* MCU_OSPI0 CLK, LBCLKO, DQS, D0-D7, CSn0, CSn1 */
static const J784S4RomPad j784s4_rom_pads_ospi0[] = {
    { true, 0, 0, false }, { true, 1, 0, false }, { true, 2, 0, true },
    { true, 3, 0, true }, { true, 4, 0, true }, { true, 5, 0, true },
    { true, 6, 0, true }, { true, 7, 0, true }, { true, 8, 0, true },
    { true, 9, 0, true }, { true, 10, 0, true },
    { true, 11, 0, false }, { true, 12, 0, false },
};
/* Table 4-14: MCU_HYPERBUS0 on the same pins, CSn2/CSn3 at mux 2 */
static const J784S4RomPad j784s4_rom_pads_hyperflash[] = {
    { true, 0, 1, false }, { true, 1, 1, false }, { true, 2, 1, true },
    { true, 3, 1, true }, { true, 4, 1, true }, { true, 5, 1, true },
    { true, 6, 1, true }, { true, 7, 1, true }, { true, 8, 1, true },
    { true, 9, 1, true }, { true, 10, 1, true },
    { true, 11, 1, false }, { true, 12, 1, false },
    { true, 14, 2, true }, { true, 15, 2, true },
};
static const J784S4RomPad j784s4_rom_pads_qspi0[] = {
    { true, 0, 0, false }, { true, 3, 0, true }, { true, 4, 0, true },
    { true, 5, 0, true }, { true, 6, 0, true },
    { true, 11, 0, false }, { true, 12, 0, false },
};
static const J784S4RomPad j784s4_rom_pads_qspi1[] = {
    { true, 16, 0, false }, { true, 19, 0, true }, { true, 20, 0, true },
    { true, 21, 0, true }, { true, 22, 0, true },
    { true, 23, 0, false }, { true, 24, 0, false },
};
static const J784S4RomPad j784s4_rom_pads_spi0[] = {
    { true, 0, 0, false }, { true, 3, 0, true }, { true, 4, 0, true },
    { true, 11, 0, false }, { true, 12, 0, false },
};
static const J784S4RomPad j784s4_rom_pads_spi1[] = {
    { true, 16, 0, false }, { true, 19, 0, true }, { true, 20, 0, true },
    { true, 23, 0, false }, { true, 24, 0, false },
};
static const J784S4RomPad j784s4_rom_pads_i2c[] = {
    { true, 66, 0, true }, { true, 67, 0, true },
};
static const J784S4RomPad j784s4_rom_pads_uart0[] = {
    { true, 60, 0, false }, { true, 61, 0, true },
};
static const J784S4RomPad j784s4_rom_pads_uart1[] = {
    { true, 45, 0, false }, { true, 44, 0, true },
};
/* Table 4-44: MCU_RGMII1 at mux 0; MCU_MDIO0 MDIO, MDC */
static const J784S4RomPad j784s4_rom_pads_rgmii[] = {
    { true, 26, 0, false }, { true, 27, 0, true }, { true, 28, 0, false },
    { true, 29, 0, false }, { true, 30, 0, false }, { true, 31, 0, false },
    { true, 32, 0, false }, { true, 33, 0, true }, { true, 34, 0, true },
    { true, 35, 0, true }, { true, 36, 0, true }, { true, 37, 0, true },
};
static const J784S4RomPad j784s4_rom_pads_mdio[] = {
    { true, 38, 0, true }, { true, 39, 0, false },
};
/* Table 4-45: MCU_RMII1 on the RGMII1 pads at mux 1 */
static const J784S4RomPad j784s4_rom_pads_rmii[] = {
    { true, 26, 1, true }, { true, 27, 1, true }, { true, 30, 1, false },
    { true, 31, 1, false }, { true, 32, 1, false }, { true, 33, 1, true },
    { true, 36, 1, true }, { true, 37, 1, true },
};
/* Table 4-38: DAT0 first (the 1-bit mode's), then DAT1-DAT3 */
static const J784S4RomPad j784s4_rom_pads_mmc1[] = {
    { false, 63, 0, true }, { false, 64, 0, true }, { false, 65, 0, true },
    { false, 66, 0, true },
    { false, 62, 0, true }, { false, 61, 0, true }, { false, 60, 0, true },
};

/* pull direction: Up, Down, or n/a (left) */
enum { J784S4_ROM_PULL_NA, J784S4_ROM_PULL_UP, J784S4_ROM_PULL_DOWN };

static void j784s4_evm_rom_pad_set(J784S4EvmMachineState *s,
                                   const J784S4RomPad *p, int pull)
{
    TIK3CtrlMmrState *mmr = p->wkup ? &s->soc.wkup_ctrlmmr :
                                      TI_K3_CTRLMMR(s->soc.main_ctrlmmr);
    hwaddr off = J784S4_PAD_FIRST + 4 * p->pad;
    uint32_t mask = J784S4_PAD_MUXMODE | J784S4_PAD_PULLUDEN |
                    J784S4_PAD_RXACTIVE | J784S4_PAD_DRV_STR |
                    J784S4_PAD_TX_DIS;
    uint32_t v = p->mux | J784S4_PAD_PULLUDEN |
                 (p->rx ? J784S4_PAD_RXACTIVE : 0);

    if (pull != J784S4_ROM_PULL_NA) {
        mask |= J784S4_PAD_PULLTYPESEL;
        v |= pull == J784S4_ROM_PULL_UP ? J784S4_PAD_PULLTYPESEL : 0;
    }
    if (!ti_k3_ctrlmmr_rw_force(mmr, off, v, mask) ||
        !ti_k3_ctrlmmr_rw_get(mmr, off, &v)) {
        return;
    }
    /* the pad model: a GPIO pad muxed away, as on a guest's write */
    ti_j784s4_pad_written(&s->soc, p->wkup, off, v);
}

static void j784s4_evm_rom_pads_set(J784S4EvmMachineState *s,
                                    const J784S4RomPad *t, size_t n,
                                    int pull)
{
    for (size_t i = 0; i < n; i++) {
        j784s4_evm_rom_pad_set(s, &t[i], pull);
    }
}

/* The pads of @mode, its config pins @pins in BOOTMODE 6:4's places */
static void j784s4_evm_rom_mode_pads(J784S4EvmMachineState *s,
                                     const char *mode, uint32_t pins)
{
    const J784S4RomPad *t = NULL;
    size_t n = 0;
    int pull = J784S4_ROM_PULL_UP;

#define J784S4_ROM_PADS(a) (t = (a), n = ARRAY_SIZE(a))
    if (!strcmp(mode, "ospi") || !strcmp(mode, "xspi") ||
        !strcmp(mode, "serial-nand")) {
        J784S4_ROM_PADS(j784s4_rom_pads_ospi0);
    } else if (!strcmp(mode, "fast-xspi")) {
        J784S4_ROM_PADS(j784s4_rom_pads_ospi0);
        pull = J784S4_ROM_PULL_NA;              /* Table 4-34: n/a */
    } else if (!strcmp(mode, "hyperflash")) {
        J784S4_ROM_PADS(j784s4_rom_pads_hyperflash);
    } else if (!strcmp(mode, "qspi")) {
        if (pins & BIT(6)) {
            J784S4_ROM_PADS(j784s4_rom_pads_qspi0);
        } else {
            J784S4_ROM_PADS(j784s4_rom_pads_qspi1);
        }
    } else if (!strcmp(mode, "spi")) {
        if (pins & BIT(6)) {
            J784S4_ROM_PADS(j784s4_rom_pads_spi1);
        } else {
            J784S4_ROM_PADS(j784s4_rom_pads_spi0);
        }
    } else if (!strcmp(mode, "i2c")) {
        J784S4_ROM_PADS(j784s4_rom_pads_i2c);
    } else if (!strcmp(mode, "uart")) {
        if (pins & BIT(4)) {
            J784S4_ROM_PADS(j784s4_rom_pads_uart1);
        } else {
            J784S4_ROM_PADS(j784s4_rom_pads_uart0);
        }
    } else if (!strcmp(mode, "mmc-sd") && (pins & BIT(6))) {
        J784S4_ROM_PADS(j784s4_rom_pads_mmc1);
        if (pins & BIT(5)) {
            n = 4;                              /* 1-bit: DAT0 only */
        }
    } else if (!strcmp(mode, "ethernet-rgmii")) {
        J784S4_ROM_PADS(j784s4_rom_pads_rgmii);
        pull = J784S4_ROM_PULL_DOWN;
        if (!(pins & BIT(4))) {                 /* MDIO PHY scan */
            j784s4_evm_rom_pads_set(s, j784s4_rom_pads_mdio,
                                    ARRAY_SIZE(j784s4_rom_pads_mdio),
                                    J784S4_ROM_PULL_UP);
        }
    } else if (!strcmp(mode, "ethernet-rmii")) {
        J784S4_ROM_PADS(j784s4_rom_pads_rmii);
        pull = J784S4_ROM_PULL_DOWN;
        j784s4_evm_rom_pads_set(s, j784s4_rom_pads_mdio,
                                ARRAY_SIZE(j784s4_rom_pads_mdio),
                                J784S4_ROM_PULL_UP);
    }
#undef J784S4_ROM_PADS
    j784s4_evm_rom_pads_set(s, t, n, pull);
}

/*
 * The primary mode's pads, then the backup's when it booted. The backup's
 * one config pin, BOOTMODE7 (TRM SPRUJ52E 4.3.2.4 Table 4-11), is the
 * field each mode's table names: SPI and MMC/SD the port (Tables 4-22,
 * 4-37, "6 (7)"), UART the port (Table 4-50, "4 (7)"), Ethernet the
 * interface (Table 4-43: 0 RGMII with internal Tx delay, 1 RMII with
 * external clock); the other fields read 0. MCU Only = 1: Table 4-6's
 * fixed backup, config pins 0.
 */
static void j784s4_evm_rom_pads(J784S4EvmMachineState *s)
{
    uint32_t main = s->soc.main_bootmode;
    uint32_t pins = s->soc.mcu_bootmode & BIT(6) ? 0 : main;
    bool b7 = !(s->soc.mcu_bootmode & BIT(6)) && (main & BIT(7));
    const char *primary, *backup;

    j784s4_evm_boot_decode(s->soc.mcu_bootmode, main, &primary, &backup);
    j784s4_evm_rom_mode_pads(s, primary, pins);
    if (!s->rom_backup_booted) {
        return;
    }
    pins = 0;
    if (!strcmp(backup, "spi") || !strcmp(backup, "mmc-sd")) {
        pins = b7 ? BIT(6) : 0;
    } else if (!strcmp(backup, "uart")) {
        pins = b7 ? BIT(4) : 0;
    } else if (!strcmp(backup, "ethernet")) {
        backup = b7 ? "ethernet-rmii" : "ethernet-rgmii";
    }
    j784s4_evm_rom_mode_pads(s, backup, pins);
}

/*
 * The devices' reset, then the SoC's hold while the VTM's maximum
 * temperature alert is high (ti_j784s4_reset_end()). After an OSPI, QSPI,
 * SPI or xSPI boot the ROM sets MCU_OSPI0/1 up again once the controller
 * is reset: here, not in a qemu_register_reset() handler, which runs
 * before the system bus's devices (registered after machine init) and
 * whose writes the controller's reset would undo.
 */
static void j784s4_evm_machine_reset(MachineState *machine, ResetType type)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(machine);

    ti_j784s4_reset_begin(&s->soc);
    qemu_devices_reset(type);
    if (s->rom_ospi_again) {
        j784s4_evm_rom_ospi_setup(s);
    }
    if (s->rom_pads) {
        j784s4_evm_rom_pads(s);
    }
    ti_j784s4_reset_end(&s->soc);
}

static void j784s4_evm_machine_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    static const char * const valid_cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-a72"),
        NULL
    };

    mc->desc = "TI J784S4 EVM (J784S4XEVM, 8 Cortex-A72)";
    mc->init = j784s4_evm_init;
    mc->reset = j784s4_evm_machine_reset;
    mc->wakeup = j784s4_evm_wakeup;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a72");
    mc->valid_cpu_types = valid_cpu_types;
    mc->min_cpus = TI_J784S4_A72_NUM;
    /*
     * The vCPU budget counts the MCU R5F (as xlnx-versal-virt counts its
     * RPU): MTTCG allocates one TCG context per max_cpus at accelerator
     * init, before the board knows whether mcu-r5f or tiboot3 is set.
     * -smp 8 still runs the A72 side alone.
     */
    mc->max_cpus = TI_J784S4_CPU_NUM;
    mc->default_cpus = TI_J784S4_CPU_NUM;
    mc->default_ram_size = 2 * GiB;
    mc->default_ram_id = "j784s4.ddr";
    /*
     * Board parts made by -device that are bridges on the system bus
     * (their own bus must be reachable for bus=; hw/ssi/gpio-spi.c).
     */
    machine_class_allow_dynamic_sysbus_dev(mc, TYPE_GPIO_SPI);

    object_class_property_add_str(oc, "ospi0-flash",
                                  j784s4_evm_get_ospi0_flash,
                                  j784s4_evm_set_ospi0_flash);
    object_class_property_set_description(oc, "ospi0-flash",
        "m25p80 flash model on ospi0 chip select 0 (default s28hs512t)");
    object_class_property_add_str(oc, "ospi1-flash",
                                  j784s4_evm_get_ospi1_flash,
                                  j784s4_evm_set_ospi1_flash);
    object_class_property_set_description(oc, "ospi1-flash",
        "m25p80 flash model on ospi1 chip select 0 (default mt25qu512a)");
    object_class_property_add_str(oc, "ospi0-cs1-flash",
                                  j784s4_evm_get_ospi0_cs1_flash,
                                  j784s4_evm_set_ospi0_cs1_flash);
    object_class_property_set_description(oc, "ospi0-cs1-flash",
        "m25p80 flash model on ospi0 chip select 1 (default none; "
        "-drive if=mtd,index=2)");
    object_class_property_add_str(oc, "ospi0-cs2-flash",
                                  j784s4_evm_get_ospi0_cs2_flash,
                                  j784s4_evm_set_ospi0_cs2_flash);
    object_class_property_set_description(oc, "ospi0-cs2-flash",
        "m25p80 flash model on ospi0 chip select 2 (default none; "
        "-drive if=mtd,index=3)");
    object_class_property_add_str(oc, "ospi0-cs3-flash",
                                  j784s4_evm_get_ospi0_cs3_flash,
                                  j784s4_evm_set_ospi0_cs3_flash);
    object_class_property_set_description(oc, "ospi0-cs3-flash",
        "m25p80 flash model on ospi0 chip select 3 (default none; "
        "-drive if=mtd,index=4)");
    object_class_property_add_str(oc, "ospi1-cs1-flash",
                                  j784s4_evm_get_ospi1_cs1_flash,
                                  j784s4_evm_set_ospi1_cs1_flash);
    object_class_property_set_description(oc, "ospi1-cs1-flash",
        "m25p80 flash model on ospi1 chip select 1 (default none; "
        "-drive if=mtd,index=5)");
    object_class_property_add_str(oc, "ddr-layout",
                                  j784s4_evm_get_ddr_layout,
                                  j784s4_evm_set_ddr_layout);
    object_class_property_set_description(oc, "ddr-layout",
        "DDR banks, BASE:SIZE[+BASE:SIZE...] (up to 4, MiB-aligned, in the "
        "SoC's DDR windows 0x80000000-0xffffffff and 0x880000000-"
        "0xfffffffff, adding up to -m); default 2 GiB at 0x80000000, the "
        "rest at 0x880000000");
    object_class_property_add_str(oc, "dtbo", j784s4_evm_get_dtbo,
                                  j784s4_evm_set_dtbo);
    object_class_property_set_description(oc, "dtbo",
        "Device tree overlays applied to -dtb, file[:file...]; stands in "
        "for U-Boot's overlay step on direct boot. -nic order: MCU_CPSW0, "
        "main CPSW1, then CPSW9G ports 1-8");
    object_class_property_add_str(oc, "tispl", j784s4_evm_get_tispl,
                                  j784s4_evm_set_tispl);
    object_class_property_set_description(oc, "tispl",
        "TI's tispl.bin (FIT): load TF-A, OP-TEE and the A72 SPL as TI's "
        "R5 SPL does and start CPU 0 at EL3 in TF-A (instead of -kernel)");
    object_class_property_add_str(oc, "tiboot3", j784s4_evm_get_tiboot3,
                                  j784s4_evm_set_tiboot3);
    object_class_property_set_description(oc, "tiboot3",
        "TI's tiboot3.bin (GP): as TI's ROM, place its R5 SPL and the ROM's "
        "boot data and start MCU R5F core 0 there, the A72s off; "
        "tiboot3=medium reads it from the boot medium the pins select "
        "(OSPI/QSPI/SPI/xSPI flash, eMMC boot partition, MMC/SD raw, I2C "
        "EEPROM, XMODEM-CRC on the boot UART after reset); a missing or "
        "refused image there moves on to the medium's read address 1 "
        "(0x400000, SPI 0x4000), then to the backup boot mode the pins "
        "select, boot index 1 at 0x41cfdbfc");
    object_class_property_add_str(oc, "i2c-boot-eeprom",
                                  j784s4_evm_get_i2c_boot_eeprom,
                                  j784s4_evm_set_i2c_boot_eeprom);
    object_class_property_set_description(oc, "i2c-boot-eeprom",
        "file for a 64 KiB EEPROM on MCU_I2C0 (at i2c-boot-eeprom-addr), "
        "the medium tiboot3=medium reads in I2C boot");
    object_class_property_add_str(oc, "device-type",
                                  j784s4_evm_get_device_type,
                                  j784s4_evm_set_device_type);
    object_class_property_set_description(oc, "device-type",
        "gp (default), hs-fs or hs-se: SEC_MGR SYS_STATUS, and on hs-* the "
        "ROM stand-in (tiboot3=) and the DMSC's PROC_AUTH_BOOT authenticate");
    object_class_property_add_str(oc, "efuse", j784s4_evm_get_efuse,
                                  j784s4_evm_set_efuse);
    object_class_property_set_description(oc, "efuse",
        "eFuse-loaded CTRL_MMR values: NAME=value,... (TI's register names, "
        "pairs split by ; (or ,, on the command line), e.g. "
        "DEVICE_FEATURE0=0x1;WKUP.DIE_ID0=0x12345678, or @file; the "
        "machine's fuse properties (keycnt=, ext-otp=, ...) may be among "
        "them");
    object_class_property_add_str(oc, "ext-otp", j784s4_evm_get_ext_otp,
                                  j784s4_evm_set_ext_otp);
    object_class_property_set_description(oc, "ext-otp",
        "extended OTP's fused content, up to 256 hex digits, MMR 0 first "
        "(TISCI READ_OTP_MMR on hs-fs/hs-se)");
    object_class_property_add_str(oc, "smpkh", j784s4_evm_get_smpkh,
                                  j784s4_evm_set_smpkh);
    object_class_property_set_description(oc, "smpkh",
        "OTP stand-in: SHA-512 of the customer key, 128 hex digits (hs-se)");
    object_class_property_add_str(oc, "smpkh-format",
                                  j784s4_evm_get_smpkh_format,
                                  j784s4_evm_set_smpkh_format);
    object_class_property_set_description(oc, "smpkh-format",
        "what smpkh hashes: rsapublickey (default) or spki (TI: not public)");
    object_class_property_add_str(oc, "rom-fail", j784s4_evm_get_rom_fail,
                                  j784s4_evm_set_rom_fail);
    object_class_property_set_description(oc, "rom-fail",
        "a tiboot3 the HS ROM refuses: hang (default: R5 in reset) or exit");
    object_class_property_add_bool(oc, "auth-strict",
                                   j784s4_evm_get_auth_strict,
                                   j784s4_evm_set_auth_strict);
    object_class_property_set_description(oc, "auth-strict",
        "hs-*: authenticate only TI's documented profile, RSA-4096, PKCS#1 "
        "v1.5, SHA-512, and (ROM) a tiboot3 with the TIFS inner certificate "
        "(default on); off: any key and scheme the parser accepts");
    object_class_property_add_str(oc, "psc-gate", j784s4_evm_get_psc_gate,
                                  j784s4_evm_set_psc_gate);
    object_class_property_set_description(oc, "psc-gate",
        "device MMIO gated on its PSC LPSC (ti-j784s4-psc-gate.c): off "
        "(default), every device answers whatever its LPSC; log, an "
        "access to a module whose LPSC is not Enable or whose power domain "
        "is off goes through, logged once per window (LOG_GUEST_ERROR, "
        "trace j784s4_psc_gate); on, such an access reads 0 and drops "
        "the write");
    object_class_property_add_enum(oc, "ctrlmmr-lock", "OnOffAuto",
                                   &OnOffAuto_type_info,
                                   j784s4_evm_get_ctrlmmr_lock,
                                   j784s4_evm_set_ctrlmmr_lock);
    object_class_property_set_description(oc, "ctrlmmr-lock",
        "CTRL_MMR kick protection (TRM SPRUJ52E 5.1.2.3): on, every "
        "partition is locked at reset and refuses register writes until "
        "its LOCKn_KICK0/1 are written with the keys; auto (default), the "
        "same, but with spl-standin on (its auto: -kernel or tispl= with "
        "no tiboot3=, so no TI R5 SPL runs) the partitions TI's SPL "
        "mmr_unlock()s start unlocked, as that SPL leaves them; off, the "
        "kick state is only stored");
    object_class_property_add_enum(oc, "offscope-alarm", "OnOffAuto",
                                   &OnOffAuto_type_info,
                                   j784s4_evm_get_offscope_alarm,
                                   j784s4_evm_set_offscope_alarm);
    object_class_property_set_description(oc, "offscope-alarm",
        "a warning on stderr when software uses a block that is out of "
        "the model's scope (GPU, PCIe, USB, UFS, display, audio, vision, "
        "I3C, PVU translation, debug and trace, video codec, the C7x "
        "beyond its boot and messaging path, GPMC/ELM, eQEP; "
        "docs/j784s4/soc/model-structure.md), "
        "once per register (vision: once per block), counted in qom-get "
        "/machine/soc offscope-alarms; the shut-off path (TISCI, PSC, the "
        "block's own reset and power controls) stays quiet: on, auto "
        "(default, the SoC's: on unless -global "
        "ti-j784s4.offscope-alarm=off), off for tests that use the blocks "
        "on purpose");
    object_class_property_add_enum(oc, "pad-electrical", "OnOffAuto",
                                   &OnOffAuto_type_info,
                                   j784s4_evm_get_pad_electrical,
                                   j784s4_evm_set_pad_electrical);
    object_class_property_set_description(oc, "pad-electrical",
        "PADCONFIGn TX_DIS and pulls on the GPIO pads (register sheet 76): "
        "on, a GPIO output reaches its pad only with TX_DIS 0 (1 at reset) "
        "and an undriven pad reads its PULLUDEN/PULLTYPESEL pull; auto "
        "(default), the same, but off with spl-standin on (its auto: -kernel "
        "or tispl= with no tiboot3=, so no TI R5 SPL programs the board's "
        "pads); off, every pad drives and no pad pulls");
    object_class_property_add_bool(oc, "mcu-r5f", j784s4_evm_get_mcu_r5f,
                                   j784s4_evm_set_mcu_r5f);
    object_class_property_set_description(oc, "mcu-r5f",
        "Add MCU R5FSS0 core 0 (CPU 8, a cortex-r5f; the A72s off) at its "
        "reset vector, for -device loader");
    object_class_property_add_str(oc, "r5f", j784s4_evm_get_r5f,
                                  j784s4_evm_set_r5f);
    object_class_property_set_description(oc, "r5f",
        "R5F cores as CPUs 8-15: none (default), mcu0 (as mcu-r5f=on) or "
        "all (all eight split-mode cores, off until TISCI releases them)");
    object_class_property_add_str(oc, "r5-lockstep",
                                  j784s4_evm_get_r5_lockstep,
                                  j784s4_evm_set_r5_lockstep);
    object_class_property_set_description(oc, "r5-lockstep",
        "R5F clusters fused lockstep-capable, booting in lockstep: none "
        "(default), all or a list of mcu, main0, main1, main2");
    object_class_property_add_str(oc, "bootmode", j784s4_evm_get_bootmode,
                                  j784s4_evm_set_bootmode);
    object_class_property_add(oc, "mcu-bootmode", "uint32", NULL,
                              j784s4_evm_get_pins, j784s4_evm_set_pins,
                              NULL, NULL);
    object_class_property_set_description(oc, "mcu-bootmode",
        "MCU_BOOTMODE pins 9:0 (TRM Table 4-2: 9:8 POST, 6 MCU only, 5:3 "
        "primary mode A, 2:0 PLL config); wins over bootmode=");
    object_class_property_add(oc, "main-bootmode", "uint32", NULL,
                              j784s4_evm_get_pins, j784s4_evm_set_pins,
                              NULL, NULL);
    object_class_property_set_description(oc, "main-bootmode",
        "BOOTMODE pins 7:0 (TRM Table 4-7: 7 backup config, 6:4 primary "
        "config, 3:1 backup mode, 0 primary mode B); wins over bootmode=");
    object_class_property_set_description(oc, "bootmode",
        "Boot pins (WKUP/MAIN DEVSTAT): emmc, sd, ospi, qspi, xspi, uart, "
        "noboot; default emmc with tispl= or tiboot3=, else all pins 0");
    object_class_property_add_str(oc, "board-serial",
                                  j784s4_evm_get_board_serial,
                                  j784s4_evm_set_board_serial);
    object_class_property_set_description(oc, "board-serial",
        "Serial in the board ID EEPROM at wkup_i2c0 0x50, 4 ASCII "
        "characters (default 0001)");
    object_class_property_add_bool(oc, "pmic-rtc-running",
                                   j784s4_evm_get_pmic_rtc_running,
                                   j784s4_evm_set_pmic_rtc_running);
    object_class_property_set_description(oc, "pmic-rtc-running",
        "PMIC-A (TPS6594) RTC running at reset from QEMU's RTC time "
        "(-rtc base=); default off: frozen at 0, as in the data sheet");
    object_class_property_add_bool(oc, "pmic-esm-pins",
                                   j784s4_evm_get_pmic_esm_pins,
                                   j784s4_evm_set_pmic_esm_pins);
    object_class_property_set_description(oc, "pmic-esm-pins",
        "MCU_SAFETY_ERRORn and SOC_SAFETY_ERRORn wired to PMIC-A's "
        "nERR_MCU (GPIO7) and nERR_SoC (GPIO3) as on the EVM (default on); "
        "off: no consumer, as on a board that leaves them unwired");
    object_class_property_add_str(oc, "gmsl", j784s4_evm_get_gmsl,
                                  j784s4_evm_set_gmsl);
    object_class_property_set_description(oc, "gmsl",
        "GMSL deserializer on main_i2c0 at 0x52: none (default) or the "
        "QOM type of an I2C device, created at /machine/<type>");
    j784s4_evm_add_phy_props(oc);
    j784s4_evm_add_mcan_props(oc);
}

static void j784s4_evm_get_spl_standin(Object *obj, Visitor *v,
                                      const char *name, void *opaque,
                                      Error **errp)
{
    OnOffAuto val = J784S4_EVM_MACHINE(obj)->spl_standin;

    visit_type_OnOffAuto(v, name, &val, errp);
}

static void j784s4_evm_set_spl_standin(Object *obj, Visitor *v,
                                      const char *name, void *opaque,
                                      Error **errp)
{
    visit_type_OnOffAuto(v, name, &J784S4_EVM_MACHINE(obj)->spl_standin,
                         errp);
}

static bool j784s4_evm_get_bare_kernel(Object *obj, Error **errp)
{
    return J784S4_EVM_MACHINE(obj)->bare_kernel;
}

static void j784s4_evm_set_bare_kernel(Object *obj, bool v, Error **errp)
{
    J784S4_EVM_MACHINE(obj)->bare_kernel = v;
}

/* a string property kept in the char * at opaque */
static void j784s4_evm_get_strp(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    char **p = opaque;
    char *str = g_strdup(*p ? *p : "");

    visit_type_str(v, name, &str, errp);
    g_free(str);
}

static void j784s4_evm_set_strp(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    char **p = opaque;
    char *str;

    if (!visit_type_str(v, name, &str, errp)) {
        return;
    }
    g_free(*p);
    *p = str;
}

static void j784s4_evm_instance_init(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    /*
     * part= on j784s4-evm, j742s2-evm and the AM69 machines (an instance
     * property, each with its own set of parts); j742s2-evm's own
     * instance_init sets its die after this, the setter reads it when
     * -machine part= is applied.
     */
    if (!strcmp(object_get_typename(obj), TYPE_J784S4_EVM_MACHINE)) {
        object_property_add_str(obj, "part", j784s4_evm_get_part,
                                j784s4_evm_set_part);
        object_property_set_description(obj, "part",
            "the J784S4 part (TI base part number, SPRSP79D Table 4-1): "
            "tda4vh88 (default), tda4ah88 (no GPU), tda4vp88 (C7x tri "
            "core, DDRSS0-2, one video codec), tda4ap88 (tda4vp88 without "
            "the GPU) or xj784s4; sets the SoC variant, its GPU and "
            "JTAG_USER_ID");
    } else if (!strcmp(object_get_typename(obj), TYPE_J742S2_EVM_MACHINE)) {
        object_property_add_str(obj, "part", j784s4_evm_get_part,
                                j784s4_evm_set_part);
        object_property_set_description(obj, "part",
            "the J742S2 part (TI base part number, SPRSPB4C Table 4-1): "
            "xj742s2 (default, the superset), tda4vpe6, tda4ape6 (no "
            "GPU), tda4vpe4 (no SERDES0, one VPAC, one video codec) or "
            "tda4ape4 (tda4vpe4 without the GPU); sets the SoC's cuts and "
            "JTAG_USER_ID");
    } else if (object_dynamic_cast(obj, TYPE_AM69_SK_MACHINE) ||
               object_dynamic_cast(obj, TYPE_AQUILA_AM69_MACHINE)) {
        object_property_add_str(obj, "part", j784s4_evm_get_part,
                                j784s4_evm_set_part);
        object_property_set_description(obj, "part",
            "the AM69 part (TI base part number, SPRSP92F Table 4-1): "
            "tda4vh88 (default, as before), am69a98, am69a78 (no GPU) or "
            "am6958 (no C7x/MMA, DMPAC or VPAC); all AM69 parts without "
            "UFS; sets the SoC's cuts and JTAG_USER_ID");
    }

    s->board_serial = g_strdup("0001");
    s->uboot_ram_size = 32 * GiB;
    s->console_uart = 8;           /* main_uart8, the EVM console */
    /*
     * CTS* and RTS* are wired on main_uart8 (pads AF37/AG37) and mcu_uart0
     * (H37/K37): TI's k3-j784s4-j742s2-evm-common.dtsi muxes them
     * (main_uart8_default_pins, mcu_uart0_default_pins); wkup_uart0 has
     * RXD/TXD only, the other UARTs are not pinned out there.
     */
    /* HW-VERIFY(uart): on the J784S4 EVM the CTS* inputs of main_uart8 and mcu_uart0 read active (MSR[4] = 1) with a terminal open on the board's USB serial port, and every other UART's CTS* reads inactive; TI: k3-j784s4-j742s2-evm-common.dtsi muxes UART8_CTSn/RTSn and MCU_UART0_CTSn/RTSn as plain inputs and outputs, no schematic is held that shows what drives them, and the TRM is silent on an input that is not pinned out; check: under TI's Linux on the EVM with a terminal open on each USB serial port, devmem2 0x02880018 and 0x40a00018 (MSR; bit 4 set = active), then the same on wkup_uart0 0x42300018 and an unused main UART with its clock on */
    s->uart_cts = (1 << 8) | (1 << 10);
    s->board_eeprom_addr = 0x50;
    s->i2c_boot_eeprom_addr = 0x50;
    s->board_eeprom_size = J784S4_EVM_BOARD_EEPROM_SIZE;
    s->board_name = J784S4_EVM_BOARD_NAME;
    s->pmic_nint_line = 39;
    s->pmic_nint_gpio = TI_J784S4_GPIO_WKUP0;
    s->board_eeprom_ti = true;
    s->aquila_hw_cfg = J784S4_EVM_HW_CFG_NONE;
    /*
     * OTP software revisions: 1, the sw-rev TI's binman writes into every
     * certificate (k3-j784s4-binman.dtsi), so TI's images pass (inferred:
     * a real device's fused value is its owner's).
     */
    s->swrev_sbl = 1;
    s->swrev_sysfw = 1;
    s->swrev_brdcfg = 1;    /* Key Writer guide: factory value 1 */
    s->keycnt = UINT32_MAX;
    s->keyrev = UINT32_MAX;
    object_property_add_uint32_ptr(obj, "swrev-brdcfg", &s->swrev_brdcfg,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "swrev-brdcfg",
        "OTP: the secure board configuration's software revision "
        "(TISCI READ_SWREV 2, HS-SE; default 1, the factory value)");
    object_property_add_uint32_ptr(obj, "keycnt", &s->keycnt,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "keycnt",
        "OTP: key count (TISCI READ_KEYCNT_KEYREV, HS-SE; default 1 on "
        "hs-se, else 0)");
    object_property_add_uint32_ptr(obj, "keyrev", &s->keyrev,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "keyrev",
        "OTP: key revision (default 1 on hs-se, else 0; not above keycnt)");
    s->auth_strict = true;
    {
        static const char *const desc[TI_J784S4_SEC_FUSE_NUM] = {
            "OTP: SHA-512 of the backup customer key (128 hex digits; key "
            "count 2 with it)",
            "OTP stand-in: the key an HS-SE security board configuration "
            "is encrypted with (64 hex digits; a test value)",
            "OTP stand-in: the backup encryption key, used at key revision "
            "2 (64 hex digits; a test value)",
            "OTP stand-in: the key the derived KEK comes from (64 hex "
            "digits; default made from the SoC UID)",
            "the SoC UID TISCI GET_SOC_UID returns (64 hex digits; default "
            "the SHA-256 of the DIE_ID fuses)",
        };

        for (int i = 0; i < TI_J784S4_SEC_FUSE_NUM; i++) {
            object_property_add(obj, ti_j784s4_sec_fuse_names[i], "string",
                                &str_type_info, j784s4_evm_get_sec_fuse,
                                j784s4_evm_set_sec_fuse, NULL,
                                &s->sec_fuse[i]);
            object_property_set_description(obj, ti_j784s4_sec_fuse_names[i],
                                            desc[i]);
        }
    }
    object_property_add_uint32_ptr(obj, "swrev-sbl", &s->swrev_sbl,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "swrev-sbl",
        "OTP stand-in: lowest tiboot3 swrv the HS ROM accepts (default 1)");
    object_property_add_uint32_ptr(obj, "swrev-sysfw", &s->swrev_sysfw,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "swrev-sysfw",
        "OTP stand-in: lowest swrv PROC_AUTH_BOOT accepts (default 1)");
    /* board configuration (see the file's header) */
    object_property_add_uint8_ptr(obj, "console-uart", &s->console_uart,
                                  OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "console-uart",
        "main UART (0-9) that takes serial_hd(0) (default the board's)");
    object_property_add_uint8_ptr(obj, "i2c-boot-eeprom-addr",
                                  &s->i2c_boot_eeprom_addr,
                                  OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "i2c-boot-eeprom-addr",
        "I2C address of the i2c-boot-eeprom EEPROM (default 0x50)");
    object_property_add_uint16_ptr(obj, "uart-cts", &s->uart_cts,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "uart-cts",
        "UARTs whose CTS* pin the board drives active, a bit mask: bits "
        "0-9 main_uart0-9, 10 mcu_uart0, 11 wkup_uart0 (default the "
        "board's wiring)");
    object_property_add_uint64_ptr(obj, "uboot-ram-size", &s->uboot_ram_size,
                                   OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "uboot-ram-size",
        "RAM (bytes) the board's U-Boot passes to Linux on the tispl= path; "
        "less RAM gets a warning (default the board's)");
    object_property_add_bool(obj, "bare-kernel", j784s4_evm_get_bare_kernel,
                             j784s4_evm_set_bare_kernel);
    object_property_set_description(obj, "bare-kernel",
        "on: -kernel without -dtb allowed, the A72s without EL3, the image "
        "starts at EL2 and QEMU answers PSCI over SMC (default off)");
    object_property_add(obj, "spl-standin", "OnOffAuto",
                        &OnOffAuto_type_info,
                        j784s4_evm_get_spl_standin,
                        j784s4_evm_set_spl_standin, NULL, NULL);
    object_property_set_description(obj, "spl-standin",
        "on: each reset leaves the GTC on at 200 MHz (CNTCR 3, CNTFID0, "
        "GTC_CLKSEL 1) and, with ctrlmmr-lock=auto, the CTRL_MMR partitions "
        "TI's R5 SPL unlocks open, as that SPL would; off: TI's reset "
        "values (the GTC off, every partition locked); auto (default): on "
        "with -kernel or tispl=");
    object_property_add_str(obj, "main-reset-kernel",
                            j784s4_evm_get_main_reset_kernel,
                            j784s4_evm_set_main_reset_kernel);
    object_property_set_description(obj, "main-reset-kernel",
        "-kernel path, after a MAIN-only reset (PORz): halt = the A72s stay "
        "off, as without MCU software; restart = the kernel's images "
        "written again and the A72s started at its entry (default halt)");
    object_property_add_uint8_ptr(obj, "cpsw9g-switch-port",
                                  &s->cpsw9g_switch_port,
                                  OBJ_PROP_FLAG_READWRITE);
    object_property_set_description(obj, "cpsw9g-switch-port",
        "CPSW9G port (1-8) whose MAC-to-MAC peer is a ti-cpsw-peer "
        "device, /machine/cpsw9g-switch (default 0, none)");
    object_property_add(obj, "cpsw9g-switch-type", "string", &str_type_info,
                        j784s4_evm_get_strp,
                        j784s4_evm_set_strp, NULL, &s->cpsw9g_switch);
    object_property_set_description(obj, "cpsw9g-switch-type",
        "QOM type of the cpsw9g-switch-port peer, a device implementing "
        "ti-cpsw-peer (default: the only such type built in)");
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        g_autofree char *name = j784s4_evm_mcan_name(i, "-trcv");

        object_property_add(obj, name, "string", &str_type_info,
                            j784s4_evm_get_strp,
                            j784s4_evm_set_strp, NULL, &s->mcan_trcv[i]);
        object_property_set_description(obj, name,
            "CAN transceiver model between this MCAN and its bus (tja1043; "
            "default none)");
    }
    object_property_add(obj, "wake-pads", "string", &str_type_info,
                        j784s4_evm_get_strp,
                        j784s4_evm_set_strp, NULL, &s->wake_pads);
    object_property_set_description(obj, "wake-pads",
        "colon list of CTRL_MMR0 PADCONFIG numbers with a wake-up latch "
        "(ti-k3-pad-wake, /machine/pad-wake<N>; default none)");
}

/* The property strings; qom-test builds and frees machine objects. */
static void j784s4_evm_instance_finalize(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    for (int i = 0; i < TI_J784S4_OSPI_NUM; i++) {
        g_free(s->ospi_flash[i]);
        for (int cs = 0; cs < ARRAY_SIZE(s->ospi_cs_flash[i]); cs++) {
            g_free(s->ospi_cs_flash[i][cs]);
        }
    }
    for (int c = 0; c < TI_J784S4_CPSW_NUM; c++) {
        for (int n = 0; n < TI_J784S4_CPSW9G_PORTS; n++) {
            for (int f = 0; f < ARRAY_SIZE(s->phy_str[c][n]); f++) {
                g_free(s->phy_str[c][n][f]);
            }
        }
    }
    g_free(s->dtbo);
    g_free(s->tispl);
    g_free(s->bootmode);
    g_free(s->r5f);
    g_free(s->tiboot3);
    g_free(s->i2c_boot_eeprom);
    g_free(s->smpkh);
    for (int k = 0; k < TI_J784S4_SEC_FUSE_NUM; k++) {
        g_free(s->sec_fuse[k]);
    }
    g_free(s->efuse);
    g_free(s->ext_otp);
    g_free(s->board_serial);
    g_free(s->ddr_layout);
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        g_free(s->mcan_trcv[i]);
    }
    g_free(s->wake_pads);
    g_free(s->gmsl);
    g_free(s->cpsw9g_switch);
}

static const TypeInfo j784s4_evm_machine_types[] = {
    {
        .name = TYPE_J784S4_EVM_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(J784S4EvmMachineState),
        .instance_init = j784s4_evm_instance_init,
        .instance_finalize = j784s4_evm_instance_finalize,
        .class_init = j784s4_evm_machine_class_init,
    },
};

DEFINE_TYPES(j784s4_evm_machine_types)
