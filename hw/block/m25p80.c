/*
 * ST M25P80 emulator. Emulate all SPI flash devices based on the m25p80 command
 * set. Known devices table current as of Jun/2012 and taken from linux.
 * See drivers/mtd/devices/m25p80.c.
 *
 * Copyright (C) 2011 Edgar E. Iglesias <edgar.iglesias@gmail.com>
 * Copyright (C) 2012 Peter A. G. Crosthwaite <peter.crosthwaite@petalogix.com>
 * Copyright (C) 2012 PetaLogix
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 or
 * (at your option) a later version of the License.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "system/block-backend.h"
#include "hw/block/block.h"
#include "hw/block/flash.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "hw/ssi/ssi.h"
#include "migration/vmstate.h"
#include "qemu/bitmap.h"
#include "qemu/bitops.h"
#include "qemu/aio-wait.h"
#include "qemu/log.h"
#include "qemu/memalign.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/error-report.h"
#include "system/runstate.h"
#include "qapi/error.h"
#include "trace.h"
#include "qom/object.h"
#include "m25p80_sfdp.h"

/* 16 MiB max in 3 byte address mode */
#define MAX_3BYTES_SIZE 0x1000000
#define SPI_NOR_MAX_ID_LEN 6

/* Fields for FlashPartInfo->flags */
enum spi_flash_option_flags {
    ER_4K                  = BIT(0),
    ER_32K                 = BIT(1),
    EEPROM                 = BIT(2),
    HAS_SR_TB              = BIT(3),
    HAS_SR_BP3_BIT6        = BIT(4),
};

typedef struct FlashPartInfo {
    const char *part_name;
    /*
     * This array stores the ID bytes.
     * The first three bytes are the JEDIC ID.
     * JEDEC ID zero means "no ID" (mostly older chips).
     */
    uint8_t id[SPI_NOR_MAX_ID_LEN];
    uint8_t id_len;
    /*
     * there is confusion between manufacturers as to what a sector is. In this
     * device model, a "sector" is the size that is erased by the ERASE_SECTOR
     * command (opcode 0xd8).
     */
    uint32_t sector_size;
    uint32_t n_sectors;
    uint32_t page_size;
    uint16_t flags;
    /*
     * Big sized spi nor are often stacked devices, thus sometime
     * replace chip erase with die erase.
     * This field inform how many die is in the chip.
     */
    uint8_t die_cnt;
    uint8_t (*sfdp_read)(uint32_t sfdp_addr);
} FlashPartInfo;

/* adapted from linux */
/* Used when the "_ext_id" is two bytes at most */
#define INFO(_part_name, _jedec_id, _ext_id, _sector_size, _n_sectors, _flags)\
    .part_name = _part_name,\
    .id = {\
        ((_jedec_id) >> 16) & 0xff,\
        ((_jedec_id) >> 8) & 0xff,\
        (_jedec_id) & 0xff,\
        ((_ext_id) >> 8) & 0xff,\
        (_ext_id) & 0xff,\
          },\
    .id_len = (!(_jedec_id) ? 0 : (3 + ((_ext_id) ? 2 : 0))),\
    .sector_size = (_sector_size),\
    .n_sectors = (_n_sectors),\
    .page_size = 256,\
    .flags = (_flags),\
    .die_cnt = 0

#define INFO6(_part_name, _jedec_id, _ext_id, _sector_size, _n_sectors, _flags)\
    .part_name = _part_name,\
    .id = {\
        ((_jedec_id) >> 16) & 0xff,\
        ((_jedec_id) >> 8) & 0xff,\
        (_jedec_id) & 0xff,\
        ((_ext_id) >> 16) & 0xff,\
        ((_ext_id) >> 8) & 0xff,\
        (_ext_id) & 0xff,\
          },\
    .id_len = 6,\
    .sector_size = (_sector_size),\
    .n_sectors = (_n_sectors),\
    .page_size = 256,\
    .flags = (_flags),\
    .die_cnt = 0

#define INFO_STACKED(_part_name, _jedec_id, _ext_id, _sector_size, _n_sectors,\
                    _flags, _die_cnt)\
    .part_name = _part_name,\
    .id = {\
        ((_jedec_id) >> 16) & 0xff,\
        ((_jedec_id) >> 8) & 0xff,\
        (_jedec_id) & 0xff,\
        ((_ext_id) >> 8) & 0xff,\
        (_ext_id) & 0xff,\
          },\
    .id_len = (!(_jedec_id) ? 0 : (3 + ((_ext_id) ? 2 : 0))),\
    .sector_size = (_sector_size),\
    .n_sectors = (_n_sectors),\
    .page_size = 256,\
    .flags = (_flags),\
    .die_cnt = _die_cnt

#define INFO6_STACKED(_part_name, _jedec_id, _ext_id, _sector_size,\
                      _n_sectors, _flags, _die_cnt)\
    .part_name = _part_name,\
    .id = {\
        ((_jedec_id) >> 16) & 0xff,\
        ((_jedec_id) >> 8) & 0xff,\
        (_jedec_id) & 0xff,\
        ((_ext_id) >> 16) & 0xff,\
        ((_ext_id) >> 8) & 0xff,\
        (_ext_id) & 0xff,\
          },\
    .id_len = 6,\
    .sector_size = (_sector_size),\
    .n_sectors = (_n_sectors),\
    .page_size = 256,\
    .flags = (_flags),\
    .die_cnt = _die_cnt

#define JEDEC_NUMONYX 0x20
#define JEDEC_WINBOND 0xEF
#define JEDEC_SPANSION 0x01

/* Numonyx (Micron) Configuration register macros */
#define VCFG_DUMMY 0x1
#define VCFG_WRAP_SEQUENTIAL 0x2
#define NVCFG_XIP_MODE_DISABLED (7 << 9)
#define NVCFG_XIP_MODE_MASK (7 << 9)
#define VCFG_XIP_MODE_DISABLED (1 << 3)
#define CFG_DUMMY_CLK_LEN 4
#define NVCFG_DUMMY_CLK_POS 12
#define VCFG_DUMMY_CLK_POS 4
#define EVCFG_OUT_DRIVER_STRENGTH_DEF 7
#define EVCFG_VPP_ACCELERATOR (1 << 3)
#define EVCFG_RESET_HOLD_ENABLED (1 << 4)
#define NVCFG_DUAL_IO_MASK (1 << 2)
#define EVCFG_DUAL_IO_DISABLED (1 << 6)
#define NVCFG_QUAD_IO_MASK (1 << 3)
#define EVCFG_QUAD_IO_DISABLED (1 << 7)
#define NVCFG_4BYTE_ADDR_MASK (1 << 0)
#define NVCFG_LOWER_SEGMENT_MASK (1 << 1)

/* Numonyx (Micron) Flag Status Register macros */
#define FSR_4BYTE_ADDR_MODE_ENABLED 0x1
#define FSR_FLASH_READY (1 << 7)

/* Spansion configuration registers macros. */
#define SPANSION_QUAD_CFG_POS 0
#define SPANSION_QUAD_CFG_LEN 1
#define SPANSION_DUMMY_CLK_POS 0
#define SPANSION_DUMMY_CLK_LEN 4
#define SPANSION_ADDR_LEN_POS 7
#define SPANSION_ADDR_LEN_LEN 1

/*
 * Spansion read mode command length in bytes,
 * the mode is currently not supported.
 */

#define SPANSION_CONTINUOUS_READ_MODE_CMD_LEN 1
#define WINBOND_CONTINUOUS_READ_MODE_CMD_LEN 1

static const FlashPartInfo known_devices[] = {
    /* Atmel -- some are (confusingly) marketed as "DataFlash" */
    { INFO("at25fs010",   0x1f6601,      0,  32 << 10,   4, ER_4K) },
    { INFO("at25fs040",   0x1f6604,      0,  64 << 10,   8, ER_4K) },

    { INFO("at25df041a",  0x1f4401,      0,  64 << 10,   8, ER_4K) },
    { INFO("at25df321a",  0x1f4701,      0,  64 << 10,  64, ER_4K) },
    { INFO("at25df641",   0x1f4800,      0,  64 << 10, 128, ER_4K) },

    { INFO("at26f004",    0x1f0400,      0,  64 << 10,   8, ER_4K) },
    { INFO("at26df081a",  0x1f4501,      0,  64 << 10,  16, ER_4K) },
    { INFO("at26df161a",  0x1f4601,      0,  64 << 10,  32, ER_4K) },
    { INFO("at26df321",   0x1f4700,      0,  64 << 10,  64, ER_4K) },

    { INFO("at45db081d",  0x1f2500,      0,  64 << 10,  16, ER_4K) },

    /*
     * Atmel EEPROMS - it is assumed, that don't care bit in command
     * is set to 0. Block protection is not supported.
     */
    { INFO("at25128a-nonjedec", 0x0,     0,         1, 131072, EEPROM) },
    { INFO("at25256a-nonjedec", 0x0,     0,         1, 262144, EEPROM) },

    /* EON -- en25xxx */
    { INFO("en25f32",     0x1c3116,      0,  64 << 10,  64, ER_4K) },
    { INFO("en25p32",     0x1c2016,      0,  64 << 10,  64, 0) },
    { INFO("en25q32b",    0x1c3016,      0,  64 << 10,  64, 0) },
    { INFO("en25p64",     0x1c2017,      0,  64 << 10, 128, 0) },
    { INFO("en25q64",     0x1c3017,      0,  64 << 10, 128, ER_4K) },

    /* GigaDevice */
    { INFO("gd25q32",     0xc84016,      0,  64 << 10,  64, ER_4K) },
    { INFO("gd25q64",     0xc84017,      0,  64 << 10, 128, ER_4K) },

    /* Intel/Numonyx -- xxxs33b */
    { INFO("160s33b",     0x898911,      0,  64 << 10,  32, 0) },
    { INFO("320s33b",     0x898912,      0,  64 << 10,  64, 0) },
    { INFO("640s33b",     0x898913,      0,  64 << 10, 128, 0) },
    { INFO("n25q064",     0x20ba17,      0,  64 << 10, 128, 0) },

    /* ISSI */
    { INFO("is25lq040b",  0x9d4013,      0,  64 << 10,   8, ER_4K) },
    { INFO("is25lp080d",  0x9d6014,      0,  64 << 10,  16, ER_4K) },
    { INFO("is25lp016d",  0x9d6015,      0,  64 << 10,  32,
           ER_4K | HAS_SR_TB) },
    { INFO("is25lp032",   0x9d6016,      0,  64 << 10,  64, ER_4K) },
    { INFO("is25lp064",   0x9d6017,      0,  64 << 10, 128, ER_4K) },
    { INFO("is25lp128",   0x9d6018,      0,  64 << 10, 256, ER_4K) },
    { INFO("is25lp256",   0x9d6019,      0,  64 << 10, 512, ER_4K) },
    { INFO("is25wp032",   0x9d7016,      0,  64 << 10,  64, ER_4K) },
    { INFO("is25wp064",   0x9d7017,      0,  64 << 10, 128, ER_4K) },
    { INFO("is25wp128",   0x9d7018,      0,  64 << 10, 256, ER_4K) },
    { INFO("is25wp256",   0x9d7019,      0,  64 << 10, 512, ER_4K),
      .sfdp_read = m25p80_sfdp_is25wp256 },

    /* Macronix */
    { INFO("mx25l2005a",  0xc22012,      0,  64 << 10,   4, ER_4K) },
    { INFO("mx25l4005a",  0xc22013,      0,  64 << 10,   8, ER_4K) },
    { INFO("mx25l8005",   0xc22014,      0,  64 << 10,  16, 0) },
    { INFO("mx25l1606e",  0xc22015,      0,  64 << 10,  32, ER_4K) },
    { INFO("mx25l3205d",  0xc22016,      0,  64 << 10,  64, 0) },
    { INFO("mx25l6405d",  0xc22017,      0,  64 << 10, 128, 0) },
    { INFO("mx25l12805d", 0xc22018,      0,  64 << 10, 256, 0) },
    { INFO("mx25l12855e", 0xc22618,      0,  64 << 10, 256, 0) },
    { INFO6("mx25l25635e", 0xc22019,     0xc22019,  64 << 10, 512,
            ER_4K | ER_32K), .sfdp_read = m25p80_sfdp_mx25l25635e },
    { INFO6("mx25l25635f", 0xc22019,     0xc22019,  64 << 10, 512,
            ER_4K | ER_32K), .sfdp_read = m25p80_sfdp_mx25l25635f },
    { INFO("mx25l25655e", 0xc22619,      0,  64 << 10, 512, 0) },
    { INFO("mx66l51235f", 0xc2201a,      0,  64 << 10, 1024, ER_4K | ER_32K) },
    { INFO("mx66u51235f", 0xc2253a,      0,  64 << 10, 1024, ER_4K | ER_32K) },
    { INFO("mx66u1g45g",  0xc2253b,      0,  64 << 10, 2048, ER_4K | ER_32K) },
    { INFO("mx66l1g45g",  0xc2201b,      0,  64 << 10, 2048, ER_4K | ER_32K),
      .sfdp_read = m25p80_sfdp_mx66l1g45g },

    /* Micron */
    { INFO("n25q032a11",  0x20bb16,      0,  64 << 10,  64, ER_4K) },
    { INFO("n25q032a13",  0x20ba16,      0,  64 << 10,  64, ER_4K) },
    { INFO("n25q064a11",  0x20bb17,      0,  64 << 10, 128, ER_4K) },
    { INFO("n25q064a13",  0x20ba17,      0,  64 << 10, 128, ER_4K) },
    { INFO("n25q128a11",  0x20bb18,      0,  64 << 10, 256, ER_4K) },
    { INFO("n25q128a13",  0x20ba18,      0,  64 << 10, 256, ER_4K) },
    { INFO("n25q256a11",  0x20bb19,      0,  64 << 10, 512, ER_4K) },
    { INFO("n25q256a13",  0x20ba19,      0,  64 << 10, 512, ER_4K),
      .sfdp_read = m25p80_sfdp_n25q256a },
    { INFO("n25q512a11",  0x20bb20,      0,  64 << 10, 1024, ER_4K) },
    /*
     * Micron MT25QU512ABB, the QSPI NOR TI's J784S4 EVM has on OSPI1: ID
     * 20 BB 20 10 44 00 as Linux's and TI U-Boot's spi-nor tables have it
     * ("mt25qu512a"; Linux gives it no size, so it reads the SFDP).
     */
    { INFO6("mt25qu512a", 0x20bb20, 0x104400, 64 << 10, 1024,
            ER_4K | ER_32K), .sfdp_read = m25p80_sfdp_mt25qu512a },
    { INFO("n25q512a13",  0x20ba20,      0,  64 << 10, 1024, ER_4K) },
    { INFO("n25q128",     0x20ba18,      0,  64 << 10, 256, 0) },
    { INFO("n25q256a",    0x20ba19,      0,  64 << 10, 512,
           ER_4K | HAS_SR_BP3_BIT6 | HAS_SR_TB),
      .sfdp_read = m25p80_sfdp_n25q256a },
   { INFO("n25q512a",    0x20ba20,      0,  64 << 10, 1024, ER_4K) },
    { INFO("n25q512ax3",  0x20ba20,  0x1000,  64 << 10, 1024, ER_4K) },
    { INFO("mt25ql512ab", 0x20ba20, 0x1044, 64 << 10, 1024, ER_4K | ER_32K) },
    /*
     * six ID bytes 2c 5b 1b 10 41 00: TI's U-Boot (SDK 11.02 tispl.bin and
     * u-boot.img, spi-nor-ids.c) matches all six for mt35xu01g
     */
    { INFO6_STACKED("mt35xu01g", 0x2c5b1b, 0x104100, 128 << 10, 1024,
                    ER_4K | ER_32K, 2),
                   .sfdp_read = m25p80_sfdp_mt35xu01g },
    { INFO_STACKED("mt35xu02gbba", 0x2c5b1c, 0x104100, 128 << 10, 2048,
                   ER_4K | ER_32K, 4),
                   .sfdp_read = m25p80_sfdp_mt35xu02g },
    { INFO_STACKED("n25q00",    0x20ba21, 0x1000, 64 << 10, 2048, ER_4K, 4) },
    { INFO_STACKED("n25q00a",   0x20bb21, 0x1000, 64 << 10, 2048, ER_4K, 4) },
    { INFO_STACKED("mt25ql01g", 0x20ba21, 0x1040, 64 << 10, 2048, ER_4K, 2) },
    { INFO_STACKED("mt25qu01g", 0x20bb21, 0x1040, 64 << 10, 2048, ER_4K, 2) },
    { INFO_STACKED("mt25ql02g", 0x20ba22, 0x1040, 64 << 10, 4096,
                   ER_4K | ER_32K, 2) },
    { INFO_STACKED("mt25qu02g", 0x20bb22, 0x1040, 64 << 10, 4096,
                   ER_4K | ER_32K, 2) },

    /*
     * Spansion -- single (large) sector size only, at least
     * for the chips listed here (without boot sectors).
     */
    { INFO("s25sl032p",   0x010215, 0x4d00,  64 << 10,  64, ER_4K) },
    { INFO("s25sl064p",   0x010216, 0x4d00,  64 << 10, 128, ER_4K) },
    { INFO("s25fl256s0",  0x010219, 0x4d00, 256 << 10, 128, 0) },
    { INFO("s25fl256s1",  0x010219, 0x4d01,  64 << 10, 512, 0) },
    { INFO6("s25fl512s",  0x010220, 0x4d0080, 256 << 10, 256, 0) },
    { INFO6("s70fl01gs",  0x010221, 0x4d0080, 256 << 10, 512, 0) },
    { INFO("s25sl12800",  0x012018, 0x0300, 256 << 10,  64, 0) },
    { INFO("s25sl12801",  0x012018, 0x0301,  64 << 10, 256, 0) },
    { INFO("s25fl129p0",  0x012018, 0x4d00, 256 << 10,  64, 0) },
    { INFO("s25fl129p1",  0x012018, 0x4d01,  64 << 10, 256, 0) },
    { INFO("s25sl004a",   0x010212,      0,  64 << 10,   8, 0) },
    { INFO("s25sl008a",   0x010213,      0,  64 << 10,  16, 0) },
    { INFO("s25sl016a",   0x010214,      0,  64 << 10,  32, 0) },
    { INFO("s25sl032a",   0x010215,      0,  64 << 10,  64, 0) },
    { INFO("s25sl064a",   0x010216,      0,  64 << 10, 128, 0) },
    { INFO("s25fl016k",   0xef4015,      0,  64 << 10,  32, ER_4K | ER_32K) },
    { INFO("s25fl064k",   0xef4017,      0,  64 << 10, 128, ER_4K | ER_32K) },

    /* Spansion --  boot sectors support  */
    { INFO6("s25fs512s",    0x010220, 0x4d0081, 256 << 10, 256, 0) },
    { INFO6("s70fs01gs",    0x010221, 0x4d0081, 256 << 10, 512, 0) },

    /*
     * Infineon (Cypress) Semper S28HS512T, 1S-1S-1S and 8D-8D-8D: uniform
     * 256 KiB sectors (CFR3N UNHYSA set), 512 B pages (CFR3N PGSZ set).
     * Its SFDP has the xSPI Profile 1.0 table, so Linux and TI's U-Boot
     * switch it to 8D-8D-8D. The ID bytes after the first three are
     * inferred, not read from a part.
     */
    { .part_name = "s28hs512t",
      /* HW-VERIFY(mmc): the EVM's OSPI flash (Infineon S28HS512T on OSPI0) answers Read ID with 34h 5Bh 1Ah 0Fh 03h 90h; TI: silent (a board part; the first three bytes are in Linux's and U-Boot's spi-nor tables, bytes 4-6 are inferred, not read from a part or its data sheet); check: Linux on the EVM: `cat /sys/bus/spi/devices/<the OSPI0 flash, e.g. spi0.0>/spi-nor/jedec_id` (or U-Boot `sf probe` with spi-nor debug): the model is right if it prints 345b1a0f0390 */
      .id = { 0x34, 0x5b, 0x1a, 0x0f, 0x03, 0x90 }, .id_len = 6,
      .sector_size = 256 << 10, .n_sectors = 256, .page_size = 512,
      .flags = 0, .die_cnt = 0, .sfdp_read = m25p80_sfdp_s28hs512t },
    /*
     * Infineon S28HS01GT (1 Gbit Semper Octal, e.g. S28HS01GTGABHB03): the S28HS512T's model at twice the size. One die (TI's U-Boot
     * treats only parts above 128 MiB as multi-die); ID bytes 4-6 inferred
     * from the S28HS512T's, the first three from Linux's and U-Boot's tables.
     */
    { .part_name = "s28hs01gt",
      .id = { 0x34, 0x5b, 0x1b, 0x0f, 0x03, 0x90 }, .id_len = 6,
      .sector_size = 256 << 10, .n_sectors = 512, .page_size = 512,
      .flags = 0, .die_cnt = 0, .sfdp_read = m25p80_sfdp_s28hs01gt },

    /* SST -- large erase sizes are "overlays", "sectors" are 4<< 10 */
    { INFO("sst25vf040b", 0xbf258d,      0,  64 << 10,   8, ER_4K) },
    { INFO("sst25vf080b", 0xbf258e,      0,  64 << 10,  16, ER_4K) },
    { INFO("sst25vf016b", 0xbf2541,      0,  64 << 10,  32, ER_4K) },
    { INFO("sst25vf032b", 0xbf254a,      0,  64 << 10,  64, ER_4K) },
    { INFO("sst25wf512",  0xbf2501,      0,  64 << 10,   1, ER_4K) },
    { INFO("sst25wf010",  0xbf2502,      0,  64 << 10,   2, ER_4K) },
    { INFO("sst25wf020",  0xbf2503,      0,  64 << 10,   4, ER_4K) },
    { INFO("sst25wf040",  0xbf2504,      0,  64 << 10,   8, ER_4K) },
    { INFO("sst25wf080",  0xbf2505,      0,  64 << 10,  16, ER_4K) },

    /* ST Microelectronics -- newer production may have feature updates */
    { INFO("m25p05",      0x202010,      0,  32 << 10,   2, 0) },
    { INFO("m25p10",      0x202011,      0,  32 << 10,   4, 0) },
    { INFO("m25p20",      0x202012,      0,  64 << 10,   4, 0) },
    { INFO("m25p40",      0x202013,      0,  64 << 10,   8, 0) },
    { INFO("m25p80",      0x202014,      0,  64 << 10,  16, 0) },
    { INFO("m25p16",      0x202015,      0,  64 << 10,  32, 0) },
    { INFO("m25p32",      0x202016,      0,  64 << 10,  64, 0) },
    { INFO("m25p64",      0x202017,      0,  64 << 10, 128, 0) },
    { INFO("m25p128",     0x202018,      0, 256 << 10,  64, 0) },
    { INFO("n25q032",     0x20ba16,      0,  64 << 10,  64, 0) },

    { INFO("m45pe10",     0x204011,      0,  64 << 10,   2, 0) },
    { INFO("m45pe80",     0x204014,      0,  64 << 10,  16, 0) },
    { INFO("m45pe16",     0x204015,      0,  64 << 10,  32, 0) },

    { INFO("m25pe20",     0x208012,      0,  64 << 10,   4, 0) },
    { INFO("m25pe80",     0x208014,      0,  64 << 10,  16, 0) },
    { INFO("m25pe16",     0x208015,      0,  64 << 10,  32, ER_4K) },

    { INFO("m25px32",     0x207116,      0,  64 << 10,  64, ER_4K) },
    { INFO("m25px32-s0",  0x207316,      0,  64 << 10,  64, ER_4K) },
    { INFO("m25px32-s1",  0x206316,      0,  64 << 10,  64, ER_4K) },
    { INFO("m25px64",     0x207117,      0,  64 << 10, 128, 0) },

    /* Winbond -- w25x "blocks" are 64k, "sectors" are 4KiB */
    { INFO("w25x10",      0xef3011,      0,  64 << 10,   2, ER_4K) },
    { INFO("w25x20",      0xef3012,      0,  64 << 10,   4, ER_4K) },
    { INFO("w25x40",      0xef3013,      0,  64 << 10,   8, ER_4K) },
    { INFO("w25x80",      0xef3014,      0,  64 << 10,  16, ER_4K) },
    { INFO("w25x16",      0xef3015,      0,  64 << 10,  32, ER_4K) },
    { INFO("w25x32",      0xef3016,      0,  64 << 10,  64, ER_4K) },
    { INFO("w25q32",      0xef4016,      0,  64 << 10,  64, ER_4K) },
    { INFO("w25q32dw",    0xef6016,      0,  64 << 10,  64, ER_4K) },
    { INFO("w25q33pw",    0xef6016,      0,  64 << 10,  64, ER_4K | ER_32K),
      .sfdp_read = m25p80_sfdp_w25q33pw },
    { INFO("w25x64",      0xef3017,      0,  64 << 10, 128, ER_4K) },
    { INFO("w25q64",      0xef4017,      0,  64 << 10, 128, ER_4K) },
    { INFO("w25q80",      0xef5014,      0,  64 << 10,  16, ER_4K) },
    { INFO("w25q80bl",    0xef4014,      0,  64 << 10,  16, ER_4K),
      .sfdp_read = m25p80_sfdp_w25q80bl },
    { INFO("w25q256",     0xef4019,      0,  64 << 10, 512, ER_4K),
      .sfdp_read = m25p80_sfdp_w25q256 },
    { INFO("w25q512jv",   0xef4020,      0,  64 << 10, 1024, ER_4K),
      .sfdp_read = m25p80_sfdp_w25q512jv },
    { INFO("w25q01jvq",   0xef4021,      0,  64 << 10, 2048, ER_4K),
      .sfdp_read = m25p80_sfdp_w25q01jvq },
    { INFO("w25q02jvm",   0xef7022,      0,  64 << 10, 4096, ER_4K),
      .sfdp_read = m25p80_sfdp_w25q02jvm },

    /* Microchip */
    { INFO("25csm04",      0x29cc00,      0x100,  64 << 10,  8, 0) },
};

typedef enum {
    NOP = 0,
    WRSR = 0x1,
    WRDI = 0x4,
    RDSR = 0x5,
    WREN = 0x6,
    BRRD = 0x16,
    BRWR = 0x17,
    JEDEC_READ = 0x9f,
    BULK_ERASE_60 = 0x60,
    BULK_ERASE = 0xc7,
    READ_FSR = 0x70,
    RDCR = 0x15,
    RDSFDP = 0x5a,

    READ = 0x03,
    READ4 = 0x13,
    FAST_READ = 0x0b,
    FAST_READ4 = 0x0c,
    DOR = 0x3b,
    DOR4 = 0x3c,
    QOR = 0x6b,
    QOR4 = 0x6c,
    DIOR = 0xbb,
    DIOR4 = 0xbc,
    QIOR = 0xeb,
    QIOR4 = 0xec,

    PP = 0x02,
    PP4 = 0x12,
    PP4_4 = 0x3e,
    DPP = 0xa2,
    QPP = 0x32,
    QPP_4 = 0x34,
    RDID_90 = 0x90,
    RDID_AB = 0xab,
    AAI_WP = 0xad,

    ERASE_4K = 0x20,
    ERASE4_4K = 0x21,
    ERASE_32K = 0x52,
    ERASE4_32K = 0x5c,
    ERASE_SECTOR = 0xd8,
    ERASE4_SECTOR = 0xdc,

    EN_4BYTE_ADDR = 0xB7,
    EX_4BYTE_ADDR = 0xE9,

    EXTEND_ADDR_READ = 0xC8,
    EXTEND_ADDR_WRITE = 0xC5,

    RESET_ENABLE = 0x66,
    RESET_MEMORY = 0x99,

    /*
     * Micron: 0x35 - enable QPI
     * Spansion: 0x35 - read control register
     * Winbond: 0x35 - quad enable
     */
    RDCR_EQIO = 0x35,
    RSTQIO = 0xf5,

    /*
     * Winbond: 0x31 - write status register 2
     */
    WRSR2 = 0x31,

    RNVCR = 0xB5,
    WNVCR = 0xB1,

    RVCR = 0x85,
    WVCR = 0x81,

    /* Numonyx: read/write enhanced volatile cfg; Cypress: RDAR (0x65) */
    REVCR = 0x65,
    WEVCR = 0x61,

    /* Cypress (Semper): write any register, exit 4-byte mode, clear SR1 */
    CYPRESS_WRAR = 0x71,
    CYPRESS_EX4B = 0xB8,
    CYPRESS_CLSR = 0x30,
    CYPRESS_CLPEF = 0x82,
    /* Semper 8D-8D-8D Read Fast (U-Boot's SPINOR_OP_CYPRESS_RD_FAST) */
    CYPRESS_RD_FAST_8D = 0xEE,

    /*
     * Micron MT35X (micron-xspi): 1S-1S-8S Octal Output Fast Read, 3- and
     * 4-byte address (U-Boot's SPINOR_OP_READ_1_1_8 and _4B), and the
     * 8D-8D-8D Fast Read (SPINOR_OP_MT_DTR_RD)
     */
    MICRON_OOR = 0x8b,
    MICRON_OOR4 = 0x7c,
    MICRON_DTR_RD = 0xfd,

    DIE_ERASE = 0xC4,
} FlashCMD;

typedef enum {
    STATE_IDLE,
    STATE_PAGE_PROGRAM,
    STATE_READ,
    STATE_COLLECTING_DATA,
    STATE_COLLECTING_VAR_LEN_DATA,
    STATE_READING_DATA,
    STATE_READING_SFDP,
} CMDState;

typedef enum {
    MAN_SPANSION,
    MAN_MACRONIX,
    MAN_NUMONYX,
    MAN_WINBOND,
    MAN_SST,
    MAN_ISSI,
    MAN_CYPRESS,
    MAN_MICRON_XSPI,
    MAN_GENERIC,
} Manufacturer;

/*
 * Cypress (Infineon) Semper register addresses for RDAR/WRAR: the low bits
 * pick STR1, STR2, CFR1-CFR5; CYPRESS_VREG selects the volatile copies.
 */
#define CYPRESS_VREG            0x800000
#define CYPRESS_REG_STR1        0x0
#define CYPRESS_REG_CFR1        0x2
#define CYPRESS_REG_CFR2        0x3
#define CYPRESS_REG_CFR3        0x4
#define CYPRESS_REG_CFR5        0x6
#define CYPRESS_CFR2_ADRBYT     BIT(7)
#define CYPRESS_CFR2_MEMLAT     0xf
#define CYPRESS_CFR3_VRGLAT_SHIFT 6
#define CYPRESS_CFR5_DDR        BIT(1)
#define CYPRESS_CFR5_OPI        BIT(0)
#define CYPRESS_NUM_CFR         5

/*
 * Micron MT35X volatile registers, by the address of Write/Read Volatile
 * Register (81h/85h): 00h I/O mode, 01h dummy cycles. The model keeps
 * them in volatile_cfg, I/O mode in bits 7:0, dummy cycles in 15:8. The
 * names and values are Linux's (micron-st.c) and U-Boot's (spi-nor-core.c
 * spi_nor_micron_octal_dtr_enable()): FFh extended SPI, E7h octal DTR,
 * 1Fh the default dummy cycles, any other value the number of cycles.
 */
#define MICRON_REG_IO_MODE      0x00
#define MICRON_REG_DUMMY        0x01
#define MICRON_NUM_REG          2
#define MICRON_IO_EXT_SPI       0xff
#define MICRON_IO_OCT_DTR       0xe7
#define MICRON_DUMMY_DEFAULT    0x1f

typedef enum {
    MODE_STD = 0,
    MODE_DIO = 1,
    MODE_QIO = 2
} SPIMode;

#define M25P80_INTERNAL_DATA_BUFFER_SZ 16

struct Flash {
    SSIPeripheral parent_obj;

    BlockBackend *blk;

    uint8_t *storage;
    uint32_t size;
    int page_size;

    uint8_t state;
    uint8_t data[M25P80_INTERNAL_DATA_BUFFER_SZ];
    uint32_t len;
    uint32_t pos;
    bool data_read_loop;
    uint8_t needed_bytes;
    uint8_t cmd_in_progress;
    uint32_t cur_addr;
    uint32_t nonvolatile_cfg;
    /* Configuration register for Macronix */
    uint32_t volatile_cfg;
    uint32_t enh_volatile_cfg;
    /* Spansion cfg registers. */
    uint8_t spansion_cr1nv;
    uint8_t spansion_cr2nv;
    uint8_t spansion_cr3nv;
    uint8_t spansion_cr4nv;
    uint8_t spansion_cr1v;
    uint8_t spansion_cr2v;
    uint8_t spansion_cr3v;
    uint8_t spansion_cr4v;
    /* Cypress Semper CFR1-CFR5, non-volatile and volatile */
    uint8_t cypress_cfr_nv[CYPRESS_NUM_CFR];
    uint8_t cypress_cfr_v[CYPRESS_NUM_CFR];
    /* 8D-8D-8D: the opcode is taken, its extension byte is still to come */
    bool cypress_ext_pending;
    uint8_t cypress_opcode;
    bool wp_level;
    bool write_enable;
    bool four_bytes_address_mode;
    bool reset_enable;
    bool quad_enable;
    bool aai_enable;
    bool block_protect0;
    bool block_protect1;
    bool block_protect2;
    bool block_protect3;
    bool top_bottom_bit;
    bool status_register_write_disabled;
    uint8_t ear;
    /*
     * Property "wel-clear": the write enable latch clears when a program
     * or erase operation ends, as on a real part (off, QEMU's behaviour
     * so far: it stays set). Property "busy-ns": for that long in virtual
     * time after a page program or an erase the status register reads
     * WIP 1 (and, with "wel-clear", WEL stays 1 until then); 0: never
     * busy. The array is written at once and other commands are taken
     * while WIP reads 1: only the status is modelled, for controllers
     * that poll it.
     * HW-VERIFY(mmc): the EVM's OSPI flashes (S28HS512T, MT25QU512A) clear the write enable latch when a page program or an erase ends (the J784S4 EVM machine sets "wel-clear" on both); TI: silent (board parts; usual SPI NOR behaviour, no data sheet of either part was read; TI's Linux and U-Boot send Write Enable before every program and erase); check: U-Boot prompt on the EVM after sf probe, by the controller's STIG registers: Write Enable (06h), a one-byte page program (02h) into an erased spot, then Read Status (05h): bit 1 reads 0
     */
    bool wel_clear;
    uint64_t busy_ns;
    /*
     * Property "micron-xspi": manufacturer 0x2C (the MT35X octal parts)
     * takes the dummy cycles of its volatile register and has the MT35X
     * commands (see micron_xspi_*() below). Off: QEMU's generic part
     * without dummy bytes, for controllers that do not send them (Xilinx
     * Versal's OSPI).
     */
    bool micron_xspi;
    int64_t busy_until;
    /*
     * RESET# (named GPIO input "RESET#", active low, high when not
     * connected): its falling edge cancels a program or erase under way
     * (the busy time ends at once) and puts the volatile state back as at
     * power-on, as the soft reset 66h/99h does; while it is low the part
     * takes no command and drives no data.
     */
    bool reset_pin_low;

    int64_t dirty_page;
    /* Image write-back: the pages not yet written; one write in flight */
    unsigned long *sync_dirty;
    unsigned long sync_npages;
    unsigned long sync_chunk_pages;
    unsigned long sync_next;
    void *sync_buf;
    QEMUIOVector sync_qiov;
    int64_t sync_off;
    bool sync_busy;
    VMChangeStateEntry *vm_change_entry;
    Notifier shutdown_notifier;

    const FlashPartInfo *pi;

};

struct M25P80Class {
    SSIPeripheralClass parent_class;
    const FlashPartInfo *pi;
};

OBJECT_DECLARE_TYPE(Flash, M25P80Class, M25P80)

static inline Manufacturer get_man(Flash *s)
{
    switch (s->pi->id[0]) {
    case 0x20:
        return MAN_NUMONYX;
    case 0xEF:
        return MAN_WINBOND;
    case 0x01:
        return MAN_SPANSION;
    case 0xC2:
        return MAN_MACRONIX;
    case 0xBF:
        return MAN_SST;
    case 0x9D:
        return MAN_ISSI;
    case 0x34:
        return MAN_CYPRESS;
    case 0x2C:
        return s->micron_xspi ? MAN_MICRON_XSPI : MAN_GENERIC;
    default:
        return MAN_GENERIC;
    }
}

/*
 * The image file follows the working copy s->storage. A sync, page or
 * erase, only marks the pages it covers in the bitmap s->sync_dirty; one
 * write per flash is in flight. Each write takes the next run of dirty
 * pages, FLASH_SYNC_CHUNK bytes at most, copies it from s->storage into
 * the one bounce buffer s->sync_buf under the BQL, clears those bits and
 * writes the copy; its completion (in the main loop, under the BQL)
 * starts the next. A page changed after its copy was taken is marked
 * again and goes out again, so every write carries current contents and
 * the order of the writes does not matter. Host memory stays at one chunk
 * however fast the guest programs or erases, and a bulk erase goes out in
 * chunks. The copy keeps a vCPU from changing a page under a write in
 * flight (that let the image take a torn page).
 *
 * A BlockBackend by default parks a write submitted in a drained section
 * until the section ends. The drain then returns with pages still to go:
 * they reach the image after savevm took its snapshot, or after migration
 * inactivated it (an assertion in the block layer), and a drain that
 * never ends (the one at exit) leaves them unwritten. So realize turns
 * that queuing off for this BlockBackend, and every drain waits until the
 * dirty set is written: the completion submits the next write before the
 * request it completes leaves the in-flight count, so the count stays up
 * until no bit is left. The wait is bounded, since the drain holds the
 * BQL and no vCPU can mark a page meanwhile. Nothing else uses this
 * BlockBackend (s->storage is read whole at realize), and flash_sync_flush
 * cannot wait on a parked write, also inside a drained section.
 *
 * The page being programmed is marked when the chip select ends or the
 * next page starts. While the VM runs, the stop handler below marks it
 * and writes every dirty page out when the VM stops (vm stop, savevm,
 * migration, exit), before the block layer is drained or inactivated.
 * A stop of a VM that is already stopped runs no handler, so a write made
 * while the VM is not running (monitor, gdbstub, qtest) marks its page at
 * once; the drains of savevm, migration (stop and inactivation) and exit
 * then wait for it as above. A shutdown notifier also writes what is left
 * when QEMU quits from a stopped VM, in the main loop before qemu_cleanup.
 * A write that fails is reported once and its range is not retried (its
 * bits were cleared when it was taken): that range of the image stays
 * stale until it changes again. Pages changed after migration inactivated
 * the image (a stopped source written by gdbstub) are not guarded.
 */
#define FLASH_SYNC_CHUNK (1 * MiB)

static void blk_sync_complete(void *opaque, int ret);

/* Unless a write is in flight, write the next dirty run out */
static void flash_sync_next(Flash *s)
{
    unsigned long first, end;
    int64_t off, len;

    if (s->sync_busy) {
        return;
    }
    /* go on from the last write, so pages marked again cannot starve the rest */
    first = find_next_bit(s->sync_dirty, s->sync_npages, s->sync_next);
    if (first >= s->sync_npages) {
        first = find_first_bit(s->sync_dirty, s->sync_npages);
        if (first >= s->sync_npages) {
            return;
        }
    }
    end = find_next_zero_bit(s->sync_dirty,
                             MIN(s->sync_npages, first + s->sync_chunk_pages),
                             first);
    bitmap_clear(s->sync_dirty, first, end - first);
    s->sync_next = end;

    off = (int64_t)first * s->pi->page_size;
    len = (int64_t)(end - first) * s->pi->page_size;
    memcpy(s->sync_buf, s->storage + off, len);
    qemu_iovec_init_buf(&s->sync_qiov, s->sync_buf, len);
    s->sync_off = off;
    s->sync_busy = true;
    blk_aio_pwritev(s->blk, off, &s->sync_qiov, 0, blk_sync_complete, s);
}

static void blk_sync_complete(void *opaque, int ret)
{
    Flash *s = opaque;

    if (ret < 0) {
        error_report_once("m25p80: write-back of %zu bytes at 0x%" PRIx64
                          " failed: %s", s->sync_qiov.size, s->sync_off,
                          strerror(-ret));
    }

    /*
     * do nothing else. Masters do not directly interact with the backing
     * store, only the working copy so no mutexing required.
     */
    s->sync_busy = false;
    flash_sync_next(s);
}

/*
 * Wait until every dirty page is in the image and no write is in flight:
 * while one is, the completion starts the next until no bit is left.
 */
static void flash_sync_flush(Flash *s)
{
    if (!s->sync_dirty) {
        return;
    }
    flash_sync_next(s);
    AIO_WAIT_WHILE(NULL, s->sync_busy);
}

static void flash_sync(Flash *s, int64_t off, int64_t len)
{
    unsigned long first, end;

    if (!s->blk || !blk_is_writable(s->blk)) {
        return;
    }

    first = off / s->pi->page_size;
    end = MIN(DIV_ROUND_UP(off + len, s->pi->page_size), s->sync_npages);
    if (first < end) {
        bitmap_set(s->sync_dirty, first, end - first);
    }
    flash_sync_next(s);
}

static void flash_sync_page(Flash *s, int page)
{
    flash_sync(s, (int64_t)page * s->pi->page_size, s->pi->page_size);
}

static inline void flash_sync_area(Flash *s, int64_t off, int64_t len)
{
    assert(!(len % BDRV_SECTOR_SIZE));
    flash_sync(s, off, len);
}

/* WIP as the status register shows it; ends the busy time when it is over */
static bool flash_busy(Flash *s)
{
    if (s->busy_until &&
        qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >= s->busy_until) {
        s->busy_until = 0;
        if (s->wel_clear) {
            s->write_enable = false;
        }
    }
    return s->busy_until != 0;
}

/* A program or erase operation was taken: busy time, then WEL clears */
static void flash_op_done(Flash *s)
{
    if (s->busy_ns) {
        s->busy_until = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->busy_ns;
    } else if (s->wel_clear) {
        s->write_enable = false;
    }
}

static void flash_erase(Flash *s, int offset, FlashCMD cmd)
{
    uint32_t len;
    uint8_t capa_to_assert = 0;

    switch (cmd) {
    case ERASE_4K:
    case ERASE4_4K:
        len = 4 * KiB;
        capa_to_assert = ER_4K;
        break;
    case ERASE_32K:
    case ERASE4_32K:
        len = 32 * KiB;
        capa_to_assert = ER_32K;
        break;
    case ERASE_SECTOR:
    case ERASE4_SECTOR:
        len = s->pi->sector_size;
        break;
    case BULK_ERASE:
        len = s->size;
        break;
    case DIE_ERASE:
        if (s->pi->die_cnt) {
            len = s->size / s->pi->die_cnt;
            offset = offset & (~(len - 1));
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: die erase is not supported"
                          " by device\n");
            return;
        }
        break;
    default:
        abort();
    }

    trace_m25p80_flash_erase(s, offset, len);

    if ((s->pi->flags & capa_to_assert) != capa_to_assert) {
        qemu_log_mask(LOG_GUEST_ERROR, "M25P80: %d erase size not supported by"
                      " device\n", len);
    }

    if (!s->write_enable) {
        qemu_log_mask(LOG_GUEST_ERROR, "M25P80: erase with write protect!\n");
        return;
    }
    memset(s->storage + offset, 0xff, len);
    flash_sync_area(s, offset, len);
    flash_op_done(s);
}

static inline void flash_sync_dirty(Flash *s, int64_t newpage)
{
    if (s->dirty_page >= 0 && s->dirty_page != newpage) {
        flash_sync_page(s, s->dirty_page);
        s->dirty_page = newpage;
    }
}

/*
 * When a running VM stops, mark the page still being programmed (chip
 * select held) and write every dirty page out. savevm stops the VM before
 * it drains, migration before it inactivates the disks and exit before it
 * closes them. A VM stopped already gets no call here: see the comment
 * above flash_sync_next. vmstate has no pre_save sync: migration saves
 * the devices after it inactivated the disks.
 */
static void m25p80_vm_state_change(void *opaque, bool running, RunState state)
{
    Flash *s = opaque;

    if (!running) {
        flash_sync_dirty(s, -1);
        flash_sync_flush(s);
    }
}

/* QEMU quits, also from a stopped VM (where no vm stop follows) */
static void m25p80_shutdown_notify(Notifier *n, void *opaque)
{
    Flash *s = container_of(n, Flash, shutdown_notifier);

    flash_sync_dirty(s, -1);
    flash_sync_flush(s);
}

static inline
void flash_write8(Flash *s, uint32_t addr, uint8_t data)
{
    uint32_t page = addr / s->pi->page_size;
    uint8_t prev = s->storage[s->cur_addr];
    uint32_t block_protect_value = (s->block_protect3 << 3) |
                                   (s->block_protect2 << 2) |
                                   (s->block_protect1 << 1) |
                                   (s->block_protect0 << 0);

    if (!s->write_enable) {
        qemu_log_mask(LOG_GUEST_ERROR, "M25P80: write with write protect!\n");
        return;
    }

    if (block_protect_value > 0) {
        uint32_t num_protected_sectors = 1 << (block_protect_value - 1);
        uint32_t sector = addr / s->pi->sector_size;

        /* top_bottom_bit == 0 means TOP */
        if (!s->top_bottom_bit) {
            if (s->pi->n_sectors <= sector + num_protected_sectors) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "M25P80: write with write protect!\n");
                return;
            }
        } else {
            if (sector < num_protected_sectors) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "M25P80: write with write protect!\n");
                return;
            }
        }
    }

    if ((prev ^ data) & data) {
        trace_m25p80_programming_zero_to_one(s, addr, prev, data);
    }

    if (s->pi->flags & EEPROM) {
        s->storage[s->cur_addr] = data;
    } else {
        s->storage[s->cur_addr] &= data;
    }

    flash_sync_dirty(s, page);
    s->dirty_page = page;
    if (!runstate_is_running()) {
        /* no vm stop will mark it (monitor, gdbstub or qtest write) */
        flash_sync_dirty(s, -1);
    }
}

/*
 * Semper in 8D-8D-8D: CFR5V's OPI and DDR bits, as U-Boot's
 * spi_nor_cypress_octal_dtr_enable() sets them (with bit 6) by WRAR.
 * The controller sends the 8D phases as plain bytes (one byte per byte
 * transferred), so here an instruction is two bytes, opcode and
 * extension, every address is 4 bytes, and the data are bytes as in 1S.
 */
static bool cypress_octal_dtr(Flash *s)
{
    uint8_t cfr5v = s->cypress_cfr_v[CYPRESS_REG_CFR5 - CYPRESS_REG_CFR1];

    return get_man(s) == MAN_CYPRESS &&
           (cfr5v & (CYPRESS_CFR5_OPI | CYPRESS_CFR5_DDR)) ==
           (CYPRESS_CFR5_OPI | CYPRESS_CFR5_DDR);
}

/*
 * The 8D-8D-8D memory array read latency from CFR2V MEMLAT, in dummy
 * bytes: the controller sends one byte per dummy cycle of an octal phase.
 * Infineon S28HS512T data sheet 002-18216 Rev. AB, Table 55 "Latency code
 * (cycles) versus frequency", the 8-8-8 column: MEMLAT 0-15 give 5, 6, 8,
 * ... 20, 22, 23 ... 28 cycles. U-Boot and Linux set 0xb (24 cycles,
 * SPINOR_REG_CYPRESS_CFR2_MEMLAT_11_24); TI's PDK board flash driver
 * (Nor_ospiSetOpcode) sets 8 with 20 dummy cycles without its PHY and
 * 0xb with 24 with it.
 */
static const uint8_t cypress_8d_memlat_cycles[16] = {
    5, 6, 8, 10, 12, 14, 16, 18, 20, 22, 23, 24, 25, 26, 27, 28,
};

static int cypress_8d_read_latency(Flash *s)
{
    unsigned memlat = s->cypress_cfr_v[CYPRESS_REG_CFR2 - CYPRESS_REG_CFR1] &
                      CYPRESS_CFR2_MEMLAT;

    return cypress_8d_memlat_cycles[memlat];
}

/*
 * The 8D-8D-8D volatile register latency from CFR3V VRGLAT, in dummy
 * bytes: 3, 4, 5, 6 cycles (data sheet Rev. AB, Table 57, the 8D-8D-8D
 * column, which holds for RDIDN_4_0, RDSR1_4_0 and RDARG_4_0 of a
 * volatile register).
 */
static int cypress_8d_reg_latency(Flash *s)
{
    return 3 + (s->cypress_cfr_v[CYPRESS_REG_CFR3 - CYPRESS_REG_CFR1] >>
                CYPRESS_CFR3_VRGLAT_SHIFT);
}

/*
 * The 8D-8D-8D Read Any Register latency (data sheet Rev. AB, 4.8.3.1):
 * CFR3V VRGLAT's for a volatile register (Table 57), CFR2V MEMLAT's for a
 * non-volatile one (Table 55).
 */
static int cypress_8d_rdar_latency(Flash *s, uint32_t addr)
{
    return (addr & CYPRESS_VREG) ? cypress_8d_reg_latency(s)
                                 : cypress_8d_read_latency(s);
}

/* Micron MT35X volatile register reg (MICRON_REG_*) */
static uint8_t micron_reg(Flash *s, unsigned reg)
{
    return extract32(s->volatile_cfg, 8 * reg, 8);
}

/*
 * MT35X in 8D-8D-8D: I/O mode E7h, written by Linux's
 * micron_st_nor_octal_dtr_en() and U-Boot's
 * spi_nor_micron_octal_dtr_enable(). As for Semper, the controller sends
 * the 8D phases as bytes: two-byte instructions (opcode and extension),
 * 4-byte addresses, one dummy byte per dummy cycle.
 */
/* HW-VERIFY(mmc): an MT35XU01G whose I/O mode register (volatile address 00h) holds a value other than FFh (extended SPI) and E7h (octal DTR with DQS), such as C7h or B7h, is not modelled: the model keeps answering in extended SPI and logs it; in 8D-8D-8D it takes 4 address bytes whatever the address mode; TI: silent (a board part; FFh and E7h are the only values Linux's micron-st.c and U-Boot's spi-nor-core.c write, both use 4-byte addresses in 8D); check: on a TDA4VP88 board from U-Boot with a spi-nor debug build, after the octal DTR switch read the ID (9Fh, 8 dummy cycles) and a known flash word with 0xFD and 3- versus 4-byte addresses */
static bool micron_octal_dtr(Flash *s)
{
    return get_man(s) == MAN_MICRON_XSPI &&
           micron_reg(s, MICRON_REG_IO_MODE) == MICRON_IO_OCT_DTR;
}

/* Semper or MT35X in 8D-8D-8D */
static bool xspi_octal_dtr(Flash *s)
{
    return cypress_octal_dtr(s) || micron_octal_dtr(s);
}

/*
 * The MT35X's dummy cycles for a memory read, as SSI bytes: the dummy
 * register's count, or with its default 1Fh 8 cycles in extended SPI (the
 * 8 that Linux and U-Boot send for Fast Read 0Bh/0Ch and Octal Output Fast
 * Read 8Bh/7Ch at the default) and 16 in 8D-8D-8D. In extended SPI the
 * dummy phase runs on one line: 8 cycles are one byte.
 */
/* HW-VERIFY(mmc): an MT35XU01G with its dummy cycle register (volatile address 01h) at the default 1Fh takes 8 dummy cycles for Fast Read (0Bh/0Ch), Octal Output Fast Read (8Bh/7Ch) and Read Volatile Register (85h) in extended SPI and 16 for reads in 8D-8D-8D, and with any other value N takes N cycles for every memory read in either mode; TI: silent (a board part; Linux and U-Boot send 8 at the default and write 20 before switching to 8D, which makes 20 the cycles of 0xFD; the 16 and the extended-SPI use of N are inferred, no Micron data sheet was read); check: on a TDA4VP88 board from U-Boot through the controller's STIG registers (FLASH_CMD_CTRL 0x47040090, FLASH_CMD_ADDR 0x47040094, data in 0x470400A0): Fast Read 0Ch of a known word with NUM_DUMMY_CYCLES 8 at the default, then WREN, 81h to address 01h with 10, and 0Ch with 8 and 10 dummy cycles: the model is right if only 10 reads the word */
static int micron_read_dummy_bytes(Flash *s)
{
    unsigned cycles = micron_reg(s, MICRON_REG_DUMMY);

    if (cycles == MICRON_DUMMY_DEFAULT) {
        cycles = micron_octal_dtr(s) ? 16 : 8;
    }
    if (micron_octal_dtr(s)) {
        return cycles;
    }
    if (cycles % 8) {
        qemu_log_mask(LOG_GUEST_ERROR, "M25P80: %u dummy cycles on one line "
                      "are not whole bytes; taking %u\n", cycles, cycles / 8);
    }
    return cycles / 8;
}

/* HW-VERIFY(mmc): an MT35XU01G's Read Volatile Register (85h) takes 8 dummy cycles after its address (one byte in extended SPI, 8 cycles in 8D-8D-8D), and Write Volatile Register (81h) clears the write enable latch when the chip select rises; TI: silent (a board part; Linux and U-Boot never read these registers, and send WREN before each 81h; no Micron data sheet was read); check: on a TDA4VP88 board from U-Boot through the STIG registers: 85h at address 01h with 8 dummy cycles reads 1Fh after reset, and Read Status (05h) after WREN, 81h reads bit 1 clear */
static uint8_t micron_read_reg(Flash *s, uint32_t addr, bool log)
{
    if (addr < MICRON_NUM_REG) {
        return micron_reg(s, addr);
    }
    if (log) {
        qemu_log_mask(LOG_UNIMP, "M25P80: read of unmodelled volatile "
                      "register 0x%" PRIx32 "\n", addr);
    }
    return 0;
}

static void micron_write_reg(Flash *s, uint32_t addr, uint8_t val)
{
    if (addr >= MICRON_NUM_REG) {
        qemu_log_mask(LOG_UNIMP, "M25P80: write of unmodelled volatile "
                      "register 0x%" PRIx32 " = 0x%02x\n", addr, val);
        return;
    }
    if (addr == MICRON_REG_IO_MODE && val != MICRON_IO_EXT_SPI &&
        val != MICRON_IO_OCT_DTR) {
        qemu_log_mask(LOG_UNIMP, "M25P80: I/O mode 0x%02x not modelled, "
                      "extended SPI stays\n", val);
    }
    s->volatile_cfg = deposit32(s->volatile_cfg, 8 * addr, 8, val);
}

static inline int get_addr_length(Flash *s)
{
   /* check if eeprom is in use */
    if (s->pi->flags == EEPROM) {
        return 2;
    }

    /* Semper and MT35X 8D-8D-8D: 4 address bytes in any address mode */
    if (xspi_octal_dtr(s)) {
        return 4;
    }

   switch (s->cmd_in_progress) {
   case RDSFDP:
       return 3;
   case PP4:
   case PP4_4:
   case QPP_4:
   case READ4:
   case QIOR4:
   case ERASE4_4K:
   case ERASE4_32K:
   case ERASE4_SECTOR:
   case FAST_READ4:
   case DOR4:
   case QOR4:
   case DIOR4:
   case MICRON_OOR4:
       return 4;
   default:
       return s->four_bytes_address_mode ? 4 : 3;
   }
}

static uint8_t flash_status_register(Flash *s)
{
    uint8_t sr;

    sr = flash_busy(s);
    sr |= (!!s->write_enable) << 1;
    sr |= (!!s->status_register_write_disabled) << 7;
    sr |= (!!s->block_protect0) << 2;
    sr |= (!!s->block_protect1) << 3;
    sr |= (!!s->block_protect2) << 4;
    if (s->pi->flags & HAS_SR_TB) {
        sr |= (!!s->top_bottom_bit) << 5;
    }
    if (s->pi->flags & HAS_SR_BP3_BIT6) {
        sr |= (!!s->block_protect3) << 6;
    }

    if (get_man(s) == MAN_MACRONIX || get_man(s) == MAN_ISSI) {
        sr |= (!!s->quad_enable) << 6;
    }
    if (get_man(s) == MAN_SST) {
        sr |= (!!s->aai_enable) << 6;
    }
    return sr;
}

/* Cypress RDAR: one register, by the address in its RDAR/WRAR map */
static uint8_t cypress_read_any_reg(Flash *s, uint32_t addr, bool log)
{
    bool vol = addr & CYPRESS_VREG;
    uint32_t reg = addr & ~CYPRESS_VREG;
    uint8_t val;

    if (reg == CYPRESS_REG_STR1) {
        return vol ? flash_status_register(s) : 0;
    }
    if (reg < CYPRESS_REG_CFR1 || reg > CYPRESS_REG_CFR5) {
        /* STR2 (no errors, nothing suspended) and the unmodelled rest */
        if (log && reg != CYPRESS_REG_STR1 + 1) {
            qemu_log_mask(LOG_UNIMP, "M25P80: RDAR of unmodelled register "
                          "0x%06" PRIx32 "\n", addr);
        }
        return 0;
    }
    if (!vol) {
        return s->cypress_cfr_nv[reg - CYPRESS_REG_CFR1];
    }
    val = s->cypress_cfr_v[reg - CYPRESS_REG_CFR1];
    if (reg == CYPRESS_REG_CFR2) {
        val &= ~CYPRESS_CFR2_ADRBYT;
        val |= s->four_bytes_address_mode ? CYPRESS_CFR2_ADRBYT : 0;
    }
    return val;
}

/*
 * Cypress WRAR. A non-volatile write here changes the volatile copy too
 * (inferred), and is not kept in the flash image.
 */
/* HW-VERIFY(mmc): a Write Any Register (71h) to one of the S28HS512T's non-volatile registers CFR1N-CFR5N changes the matching volatile register CFR1V-CFR5V at once as well; TI: silent (a board part; inferred, no data sheet was read; the model also does not keep the non-volatile value in the flash image); check: U-Boot prompt on the EVM with another boot mode at hand for recovery: read CFR4V (Read Any Register 65h at 0x800005) and CFR4N (0x000005), write CFR4N with a changed drive strength value by WRAR, read both again: the model is right if CFR4V changed too without a reset; this rewrites the flash's power-on configuration, so write the old value back */
static void cypress_write_any_reg(Flash *s, uint32_t addr, uint8_t val)
{
    uint32_t reg = addr & ~CYPRESS_VREG;

    if (reg < CYPRESS_REG_CFR1 || reg > CYPRESS_REG_CFR5) {
        qemu_log_mask(LOG_UNIMP, "M25P80: WRAR of unmodelled register "
                      "0x%06" PRIx32 " = 0x%02x\n", addr, val);
        return;
    }
    if (!(addr & CYPRESS_VREG)) {
        s->cypress_cfr_nv[reg - CYPRESS_REG_CFR1] = val;
    }
    s->cypress_cfr_v[reg - CYPRESS_REG_CFR1] = val;
    if (reg == CYPRESS_REG_CFR2) {
        s->four_bytes_address_mode = !!(val & CYPRESS_CFR2_ADRBYT);
    }
}

/*
 * MT35X commands whose collected bytes are not a memory address: in 8D
 * the dummy bytes of Read ID, Read Status and Read Flag Status; in either
 * mode the address (and data) of Write/Read Volatile Register. True if
 * handled.
 */
static bool micron_complete_collecting(Flash *s)
{
    int i, n = get_addr_length(s);
    uint32_t addr = 0;

    switch (s->cmd_in_progress) {
    case JEDEC_READ:
        for (i = 0; i < SPI_NOR_MAX_ID_LEN; i++) {
            s->data[i] = i < s->pi->id_len ? s->pi->id[i] : 0;
        }
        s->len = SPI_NOR_MAX_ID_LEN;
        s->data_read_loop = false;
        break;
    case RDSR:
    case READ_FSR:
        if (s->cmd_in_progress == RDSR) {
            s->data[0] = flash_status_register(s);
        } else {
            s->data[0] = FSR_FLASH_READY |
                (s->four_bytes_address_mode ? FSR_4BYTE_ADDR_MODE_ENABLED : 0);
        }
        s->len = 1;
        s->data_read_loop = true;
        break;
    case WVCR:
    case RVCR:
        for (i = 0; i < n; i++) {
            addr = (addr << 8) | s->data[i];
        }
        if (s->cmd_in_progress == WVCR) {
            /* one register per data byte, from the address on */
            for (i = n; i < s->len; i++) {
                micron_write_reg(s, addr + i - n, s->data[i]);
            }
            s->write_enable = false;
            s->state = STATE_IDLE;
            return true;
        }
        /* the addressed register and the following ones */
        for (i = 0; i < M25P80_INTERNAL_DATA_BUFFER_SZ; i++) {
            s->data[i] = micron_read_reg(s, addr + i, i == 0);
        }
        s->len = M25P80_INTERNAL_DATA_BUFFER_SZ;
        s->data_read_loop = false;
        break;
    default:
        return false;
    }
    s->pos = 0;
    s->state = STATE_READING_DATA;
    return true;
}

static void complete_collecting_data(Flash *s)
{
    int i, n;

    if (get_man(s) == MAN_MICRON_XSPI && micron_complete_collecting(s)) {
        return;
    }

    n = get_addr_length(s);
    s->cur_addr = (n == 3 ? s->ear : 0);
    for (i = 0; i < n; ++i) {
        s->cur_addr <<= 8;
        s->cur_addr |= s->data[i];
    }

    if (get_man(s) == MAN_CYPRESS && s->cmd_in_progress == JEDEC_READ) {
        /* 8D-8D-8D Read ID: address and latency taken, the ID follows */
        for (i = 0; i < SPI_NOR_MAX_ID_LEN; i++) {
            s->data[i] = i < s->pi->id_len ? s->pi->id[i] : 0;
        }
        s->pos = 0;
        s->len = SPI_NOR_MAX_ID_LEN;
        s->data_read_loop = false;
        s->state = STATE_READING_DATA;
        return;
    }

    if (get_man(s) == MAN_CYPRESS && s->cmd_in_progress == RDSR) {
        /*
         * 8D-8D-8D RDSR: after its 4 address bytes and the VRGLAT
         * latency, the status byte, repeated (the HW-VERIFY mark at RDSR
         * in decode_new_cmd())
         */
        s->data[0] = flash_status_register(s);
        s->pos = 0;
        s->len = 1;
        s->data_read_loop = true;
        s->state = STATE_READING_DATA;
        return;
    }

    if (get_man(s) == MAN_CYPRESS &&
        (s->cmd_in_progress == REVCR || s->cmd_in_progress == CYPRESS_WRAR)) {
        /* Register addresses, not memory ones: not masked to the size */
        uint32_t reg_addr = s->cur_addr;

        if (s->cmd_in_progress == REVCR && cypress_octal_dtr(s) &&
            s->len == n) {
            /*
             * 8D-8D-8D RDAR: the address is in; the latency follows, by
             * the register the address names (VRGLAT or MEMLAT)
             */
            s->needed_bytes = n + cypress_8d_rdar_latency(s, reg_addr);
            return;
        }
        if (s->cmd_in_progress == REVCR && cypress_octal_dtr(s)) {
            /*
             * 8D-8D-8D RDAR: the addressed register, repeated (the
             * HW-VERIFY mark at RDSR in decode_new_cmd())
             */
            s->data[0] = cypress_read_any_reg(s, reg_addr, true);
            s->pos = 0;
            s->len = 1;
            s->data_read_loop = true;
            s->state = STATE_READING_DATA;
            return;
        }

        s->state = STATE_IDLE;
        if (s->cmd_in_progress == CYPRESS_WRAR) {
            if (s->write_enable) {
                cypress_write_any_reg(s, reg_addr, s->data[n]);
            }
            s->write_enable = false;
            return;
        }
        /* RDAR reads on through the following registers */
        for (i = 0; i < M25P80_INTERNAL_DATA_BUFFER_SZ; i++) {
            /* only the addressed register is logged, not the read-ahead */
            s->data[i] = cypress_read_any_reg(s, reg_addr + i, i == 0);
        }
        s->pos = 0;
        s->len = M25P80_INTERNAL_DATA_BUFFER_SZ;
        s->data_read_loop = false;
        s->state = STATE_READING_DATA;
        return;
    }

    s->cur_addr &= s->size - 1;

    s->state = STATE_IDLE;

    trace_m25p80_complete_collecting(s, s->cmd_in_progress, n, s->ear,
                                     s->cur_addr);

    switch (s->cmd_in_progress) {
    case DPP:
    case QPP:
    case QPP_4:
    case PP:
    case PP4:
    case PP4_4:
        s->state = STATE_PAGE_PROGRAM;
        break;
    case AAI_WP:
        /* AAI programming starts from the even address */
        s->cur_addr &= ~BIT(0);
        s->state = STATE_PAGE_PROGRAM;
        break;
    case READ:
    case READ4:
    case FAST_READ:
    case FAST_READ4:
    case DOR:
    case DOR4:
    case QOR:
    case QOR4:
    case DIOR:
    case DIOR4:
    case QIOR:
    case QIOR4:
    case MICRON_OOR:
    case MICRON_OOR4:
    case MICRON_DTR_RD:
    case CYPRESS_RD_FAST_8D:
        s->state = STATE_READ;
        break;
    case ERASE_4K:
    case ERASE4_4K:
    case ERASE_32K:
    case ERASE4_32K:
    case ERASE_SECTOR:
    case ERASE4_SECTOR:
    case DIE_ERASE:
        flash_erase(s, s->cur_addr, s->cmd_in_progress);
        break;
    case WRSR:
        s->status_register_write_disabled = extract32(s->data[0], 7, 1);
        s->block_protect0 = extract32(s->data[0], 2, 1);
        s->block_protect1 = extract32(s->data[0], 3, 1);
        s->block_protect2 = extract32(s->data[0], 4, 1);
        if (s->pi->flags & HAS_SR_TB) {
            s->top_bottom_bit = extract32(s->data[0], 5, 1);
        }
        if (s->pi->flags & HAS_SR_BP3_BIT6) {
            s->block_protect3 = extract32(s->data[0], 6, 1);
        }

        switch (get_man(s)) {
        case MAN_SPANSION:
            s->quad_enable = !!(s->data[1] & 0x02);
            break;
        case MAN_ISSI:
            s->quad_enable = extract32(s->data[0], 6, 1);
            break;
        case MAN_MACRONIX:
            s->quad_enable = extract32(s->data[0], 6, 1);
            if (s->len > 1) {
                s->volatile_cfg = s->data[1];
                s->four_bytes_address_mode = extract32(s->data[1], 5, 1);
            }
            break;
        case MAN_WINBOND:
            if (s->len > 1) {
                s->quad_enable = !!(s->data[1] & 0x02);
            }
            break;
        default:
            break;
        }
        if (s->write_enable) {
            s->write_enable = false;
        }
        break;
    case WRSR2:
        switch (get_man(s)) {
        case MAN_WINBOND:
            s->quad_enable = !!(s->data[0] & 0x02);
            break;
        default:
            break;
        }
        s->write_enable = false;
        break;
    case BRWR:
    case EXTEND_ADDR_WRITE:
        s->ear = s->data[0];
        break;
    case WNVCR:
        s->nonvolatile_cfg = s->data[0] | (s->data[1] << 8);
        break;
    case WVCR:
        s->volatile_cfg = s->data[0];
        break;
    case WEVCR:
        s->enh_volatile_cfg = s->data[0];
        break;
    case RDID_90:
    case RDID_AB:
        if (get_man(s) == MAN_SST) {
            if (s->cur_addr <= 1) {
                if (s->cur_addr) {
                    s->data[0] = s->pi->id[2];
                    s->data[1] = s->pi->id[0];
                } else {
                    s->data[0] = s->pi->id[0];
                    s->data[1] = s->pi->id[2];
                }
                s->pos = 0;
                s->len = 2;
                s->data_read_loop = true;
                s->state = STATE_READING_DATA;
            } else {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "M25P80: Invalid read id address\n");
            }
        } else {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "M25P80: Read id (command 0x90/0xAB) is not supported"
                          " by device\n");
        }
        break;

    case RDSFDP:
        s->state = STATE_READING_SFDP;
        break;

    default:
        break;
    }
}

static void reset_memory(Flash *s)
{
    s->cmd_in_progress = NOP;
    s->cur_addr = 0;
    s->ear = 0;
    s->four_bytes_address_mode = false;
    s->len = 0;
    s->needed_bytes = 0;
    s->pos = 0;
    s->state = STATE_IDLE;
    s->write_enable = false;
    s->reset_enable = false;
    s->quad_enable = false;
    s->aai_enable = false;
    s->cypress_ext_pending = false;

    switch (get_man(s)) {
    case MAN_NUMONYX:
        s->volatile_cfg = 0;
        s->volatile_cfg |= VCFG_DUMMY;
        s->volatile_cfg |= VCFG_WRAP_SEQUENTIAL;
        if ((s->nonvolatile_cfg & NVCFG_XIP_MODE_MASK)
                                == NVCFG_XIP_MODE_DISABLED) {
            s->volatile_cfg |= VCFG_XIP_MODE_DISABLED;
        }
        s->volatile_cfg |= deposit32(s->volatile_cfg,
                            VCFG_DUMMY_CLK_POS,
                            CFG_DUMMY_CLK_LEN,
                            extract32(s->nonvolatile_cfg,
                                        NVCFG_DUMMY_CLK_POS,
                                        CFG_DUMMY_CLK_LEN)
                            );

        s->enh_volatile_cfg = 0;
        s->enh_volatile_cfg |= EVCFG_OUT_DRIVER_STRENGTH_DEF;
        s->enh_volatile_cfg |= EVCFG_VPP_ACCELERATOR;
        s->enh_volatile_cfg |= EVCFG_RESET_HOLD_ENABLED;
        if (s->nonvolatile_cfg & NVCFG_DUAL_IO_MASK) {
            s->enh_volatile_cfg |= EVCFG_DUAL_IO_DISABLED;
        }
        if (s->nonvolatile_cfg & NVCFG_QUAD_IO_MASK) {
            s->enh_volatile_cfg |= EVCFG_QUAD_IO_DISABLED;
        }
        if (!(s->nonvolatile_cfg & NVCFG_4BYTE_ADDR_MASK)) {
            s->four_bytes_address_mode = true;
        }
        if (!(s->nonvolatile_cfg & NVCFG_LOWER_SEGMENT_MASK)) {
            s->ear = s->size / MAX_3BYTES_SIZE - 1;
        }
        break;
    case MAN_MACRONIX:
        s->volatile_cfg = 0x7;
        break;
    case MAN_MICRON_XSPI:
        /* HW-VERIFY(mmc): an MT35XU01G comes out of power-on and soft reset (66h, 99h) in extended SPI with I/O mode FFh and dummy cycles 1Fh in its volatile registers 00h and 01h, and 3-byte address mode; TI: silent (a board part; Linux's micron-st.c names FFh "extended SPI (default)" and 1Fh "default dummy cycles" and writes them back when it leaves 8D; the non-volatile registers that seed them on a real part are not modelled); check: on a TDA4VP88 board from U-Boot before any octal switch: Read Volatile Register (85h, 3-byte address 00h, 8 dummy cycles) through the STIG registers reads FF 1F, and the same after a 66h/99h soft reset */
        s->volatile_cfg = MICRON_IO_EXT_SPI |
                          MICRON_DUMMY_DEFAULT << (8 * MICRON_REG_DUMMY);
        break;
    case MAN_CYPRESS:
        memcpy(s->cypress_cfr_v, s->cypress_cfr_nv, sizeof(s->cypress_cfr_v));
        s->four_bytes_address_mode =
            !!(s->cypress_cfr_v[CYPRESS_REG_CFR2 - CYPRESS_REG_CFR1] &
               CYPRESS_CFR2_ADRBYT);
        break;
    case MAN_SPANSION:
        s->spansion_cr1v = s->spansion_cr1nv;
        s->spansion_cr2v = s->spansion_cr2nv;
        s->spansion_cr3v = s->spansion_cr3nv;
        s->spansion_cr4v = s->spansion_cr4nv;
        s->quad_enable = extract32(s->spansion_cr1v,
                                   SPANSION_QUAD_CFG_POS,
                                   SPANSION_QUAD_CFG_LEN
                                   );
        s->four_bytes_address_mode = extract32(s->spansion_cr2v,
                SPANSION_ADDR_LEN_POS,
                SPANSION_ADDR_LEN_LEN
                );
        break;
    default:
        break;
    }

    trace_m25p80_reset_done(s);
}

static uint8_t numonyx_mode(Flash *s)
{
    if (!(s->enh_volatile_cfg & EVCFG_QUAD_IO_DISABLED)) {
        return MODE_QIO;
    } else if (!(s->enh_volatile_cfg & EVCFG_DUAL_IO_DISABLED)) {
        return MODE_DIO;
    } else {
        return MODE_STD;
    }
}

static uint8_t numonyx_extract_cfg_dummy_bytes(Flash *s)
{
    uint8_t dummy_bits;
    uint8_t mode;

    mode = numonyx_mode(s);
    dummy_bits = extract32(s->volatile_cfg, 4, 4);

    /*
     * The default nubmer of dummy cycles is only related to the SPI
     * protocol mode. For QSPI it is 10, otherwise it is 8.
     */
    if (dummy_bits == 0x0 || dummy_bits == 0xf) {
        dummy_bits = (mode == MODE_QIO) ? 10 : 8;
    }

    /*
     * Convert the number of dummy cycles to bytes.
     *
     * In the Dual I/O and Quad I/O protocols, all command phases use 2 or 4
     * lines. In standard/extended SPI mode the phase width depends on the
     * command sequence: output-only fast reads keep the dummy clocks on the
     * single address line, while input/output fast reads use the same 2-line
     * or 4-line phase as the address.
     */

    if (mode == MODE_QIO) {
        dummy_bits *= 4;
    } else if (mode == MODE_DIO) {
        dummy_bits *= 2;
    } else {
        switch (s->cmd_in_progress) {
        case QIOR:
        case QIOR4:
            dummy_bits *= 4;
            break;
        case DIOR:
        case DIOR4:
            dummy_bits *= 2;
            break;
         }
    }

    /*
     * Assert that the dummy bit count is byte-aligned
     * as SSI core can only consume whole dummy bytes.
     */
    assert(dummy_bits % 8 == 0);

    /* return the number of dummy bytes */
    return dummy_bits / 8;
}

static uint8_t macronix_extract_cfg_dummy_bytes(Flash *s, uint8_t bus_width)
{
    static const uint8_t dummy_cycles_fast[4] = { 8, 6, 8, 10 };
    static const uint8_t dummy_cycles_dio[4] = { 4, 6, 8, 10 };
    static const uint8_t dummy_cycles_qio[4] = { 6, 4, 8, 10 };
    const uint8_t *dummy_cycles = dummy_cycles_fast;
    uint8_t dummy_bits;

    switch (s->cmd_in_progress) {
    case DIOR:
    case DIOR4:
        dummy_cycles = dummy_cycles_dio;
        break;
    case QIOR:
    case QIOR4:
        dummy_cycles = dummy_cycles_qio;
        break;
    default:
        break;
    }

    dummy_bits = dummy_cycles[extract32(s->volatile_cfg, 6, 2)];
    dummy_bits *= bus_width;

    /*
     * Assert that the dummy bit count is byte-aligned
     * as SSI core can only consume whole dummy bytes.
     */
    assert(dummy_bits % 8 == 0);

    return dummy_bits / 8;
}

static uint8_t spansion_extract_cfg_dummy_bytes(Flash *s, uint8_t bus_width)
{
    uint8_t dummy_bits;

    dummy_bits = extract32(s->spansion_cr2v, SPANSION_DUMMY_CLK_POS,
                            SPANSION_DUMMY_CLK_LEN);
    dummy_bits *= bus_width;

    /*
     * Assert that the dummy bit count is byte-aligned
     * as SSI core can only consume whole dummy bytes.
     */
    assert(dummy_bits % 8 == 0);

    return dummy_bits / 8;
}

static void decode_fast_read_cmd(Flash *s)
{
    s->needed_bytes = get_addr_length(s);
    switch (get_man(s)) {
    /* Dummy cycles - modeled with bytes writes instead of bits */
    case MAN_SST:
        s->needed_bytes += 1;
        break;
    case MAN_WINBOND:
        s->needed_bytes += 1;
        break;
    case MAN_NUMONYX:
        s->needed_bytes += numonyx_extract_cfg_dummy_bytes(s);
        break;
    case MAN_MACRONIX:
        s->needed_bytes += macronix_extract_cfg_dummy_bytes(s, 1);
        break;
    case MAN_SPANSION:
        s->needed_bytes += spansion_extract_cfg_dummy_bytes(s, 1);
        break;
    case MAN_MICRON_XSPI:
        s->needed_bytes += micron_read_dummy_bytes(s);
        break;
    case MAN_CYPRESS:
        /*
         * Semper's read latency is CFR2V's MEMLAT. In 1S-1S-1S this
         * model keeps 8 cycles, the count Linux's spi-nor uses for Fast
         * Read; in 8D-8D-8D it follows MEMLAT.
         */
        s->needed_bytes += cypress_octal_dtr(s) ?
                           cypress_8d_read_latency(s) : 1;
        break;
    case MAN_ISSI:
        /*
         * The Fast Read instruction code is followed by address bytes and
         * dummy cycles, transmitted via the SI line.
         *
         * The number of dummy cycles is configurable but this is currently
         * unmodeled, hence the default value 8 is used.
         *
         * QPI (Quad Peripheral Interface) mode has different default value
         * of dummy cycles, but this is unsupported at the time being.
         */
        s->needed_bytes += 1;
        break;
    default:
        break;
    }
    s->pos = 0;
    s->len = 0;
    s->state = STATE_COLLECTING_DATA;
}

static void decode_dio_read_cmd(Flash *s)
{
    s->needed_bytes = get_addr_length(s);
    /* Dummy cycles modeled with bytes writes instead of bits */
    switch (get_man(s)) {
    case MAN_WINBOND:
        s->needed_bytes += WINBOND_CONTINUOUS_READ_MODE_CMD_LEN;
        break;
    case MAN_SPANSION:
        s->needed_bytes += SPANSION_CONTINUOUS_READ_MODE_CMD_LEN;
        s->needed_bytes += spansion_extract_cfg_dummy_bytes(s, 2);
        break;
    case MAN_NUMONYX:
        s->needed_bytes += numonyx_extract_cfg_dummy_bytes(s);
        break;
    case MAN_MACRONIX:
        s->needed_bytes += macronix_extract_cfg_dummy_bytes(s, 2);
        break;
    case MAN_ISSI:
        /*
         * The Fast Read Dual I/O instruction code is followed by address bytes
         * and dummy cycles, transmitted via the IO1 and IO0 line.
         *
         * The number of dummy cycles is configurable but this is currently
         * unmodeled, hence the default value 4 is used.
         */
        s->needed_bytes += 1;
        break;
    default:
        break;
    }
    s->pos = 0;
    s->len = 0;
    s->state = STATE_COLLECTING_DATA;
}

static void decode_qio_read_cmd(Flash *s)
{
    s->needed_bytes = get_addr_length(s);
    /* Dummy cycles modeled with bytes writes instead of bits */
    switch (get_man(s)) {
    case MAN_WINBOND:
        s->needed_bytes += WINBOND_CONTINUOUS_READ_MODE_CMD_LEN;
        s->needed_bytes += 2;
        break;
    case MAN_SPANSION:
        s->needed_bytes += SPANSION_CONTINUOUS_READ_MODE_CMD_LEN;
        s->needed_bytes += spansion_extract_cfg_dummy_bytes(s, 4);
        break;
    case MAN_NUMONYX:
        s->needed_bytes += numonyx_extract_cfg_dummy_bytes(s);
        break;
    case MAN_MACRONIX:
        s->needed_bytes += macronix_extract_cfg_dummy_bytes(s, 4);
        break;
    case MAN_ISSI:
        /*
         * The Fast Read Quad I/O instruction code is followed by address bytes
         * and dummy cycles, transmitted via the IO3, IO2, IO1 and IO0 line.
         *
         * The number of dummy cycles is configurable but this is currently
         * unmodeled, hence the default value 6 is used.
         *
         * QPI (Quad Peripheral Interface) mode has different default value
         * of dummy cycles, but this is unsupported at the time being.
         */
        s->needed_bytes += 3;
        break;
    default:
        break;
    }
    s->pos = 0;
    s->len = 0;
    s->state = STATE_COLLECTING_DATA;
}

static bool is_valid_aai_cmd(uint32_t cmd)
{
    return cmd == AAI_WP || cmd == WRDI || cmd == RDSR;
}

static void decode_new_cmd(Flash *s, uint32_t value)
{
    int i;

    /* a busy time that is over ends before the next command */
    flash_busy(s);

    s->cmd_in_progress = value;
    trace_m25p80_command_decoded(s, value);

    if (value != RESET_MEMORY) {
        s->reset_enable = false;
    }

    if (get_man(s) == MAN_SST && s->aai_enable && !is_valid_aai_cmd(value)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "M25P80: Invalid cmd within AAI programming sequence");
    }

    switch (value) {

    case ERASE_4K:
    case ERASE4_4K:
    case ERASE_32K:
    case ERASE4_32K:
    case ERASE_SECTOR:
    case ERASE4_SECTOR:
    case PP:
    case PP4:
    case DIE_ERASE:
    case RDID_90:
    case RDID_AB:
        s->needed_bytes = get_addr_length(s);
        s->pos = 0;
        s->len = 0;
        s->state = STATE_COLLECTING_DATA;
        break;
    case READ:
    case READ4:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) == MODE_STD) {
            s->needed_bytes = get_addr_length(s);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "DIO or QIO mode\n", s->cmd_in_progress);
        }
        break;
    case DPP:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) != MODE_QIO) {
            s->needed_bytes = get_addr_length(s);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "QIO mode\n", s->cmd_in_progress);
        }
        break;
    case QPP:
    case QPP_4:
    case PP4_4:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) != MODE_DIO) {
            s->needed_bytes = get_addr_length(s);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "DIO mode\n", s->cmd_in_progress);
        }
        break;

    case FAST_READ:
    case FAST_READ4:
        decode_fast_read_cmd(s);
        break;
    case DOR:
    case DOR4:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) != MODE_QIO) {
            decode_fast_read_cmd(s);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "QIO mode\n", s->cmd_in_progress);
        }
        break;
    case QOR:
    case QOR4:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) != MODE_DIO) {
            decode_fast_read_cmd(s);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "DIO mode\n", s->cmd_in_progress);
        }
        break;

    case DIOR:
    case DIOR4:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) != MODE_QIO) {
            decode_dio_read_cmd(s);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "QIO mode\n", s->cmd_in_progress);
        }
        break;

    case QIOR:
    case QIOR4:
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) != MODE_DIO) {
            decode_qio_read_cmd(s);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute cmd %x in "
                          "DIO mode\n", s->cmd_in_progress);
        }
        break;

    case WRSR:
        /*
         * If WP# is low and status_register_write_disabled is high,
         * status register writes are disabled.
         * This is also called "hardware protected mode" (HPM). All other
         * combinations of the two states are called "software protected mode"
         * (SPM), and status register writes are permitted.
         */
        if ((s->wp_level == 0 && s->status_register_write_disabled)
            || !s->write_enable) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "M25P80: Status register write is disabled!\n");
            break;
        }

        switch (get_man(s)) {
        case MAN_SPANSION:
            s->needed_bytes = 2;
            s->state = STATE_COLLECTING_DATA;
            break;
        case MAN_MACRONIX:
            s->needed_bytes = 2;
            s->state = STATE_COLLECTING_VAR_LEN_DATA;
            break;
        case MAN_WINBOND:
            s->needed_bytes = 2;
            s->state = STATE_COLLECTING_VAR_LEN_DATA;
            break;
        default:
            s->needed_bytes = 1;
            s->state = STATE_COLLECTING_DATA;
        }
        s->pos = 0;
        break;
    case WRSR2:
        /*
         * If WP# is low and status_register_write_disabled is high,
         * status register writes are disabled.
         * This is also called "hardware protected mode" (HPM). All other
         * combinations of the two states are called "software protected mode"
         * (SPM), and status register writes are permitted.
         */
        if ((s->wp_level == 0 && s->status_register_write_disabled)
            || !s->write_enable) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "M25P80: Status register 2 write is disabled!\n");
            break;
        }

        switch (get_man(s)) {
        case MAN_WINBOND:
            s->needed_bytes = 1;
            s->state = STATE_COLLECTING_DATA;
            s->pos = 0;
            break;
        default:
            break;
        }
        break;
    case WRDI:
        s->write_enable = false;
        if (get_man(s) == MAN_SST) {
            s->aai_enable = false;
        }
        break;
    case WREN:
        s->write_enable = true;
        break;

    case RDSR:
        if (cypress_octal_dtr(s)) {
            /*
             * 8D-8D-8D RDSR (RDSR1_4_0): 4 address bytes (U-Boot's and
             * Linux's s28hx_t_post_sfdp_fixup(): rdsr_addr_nbytes = 4),
             * then CFR3V VRGLAT's latency (data sheet Rev. AB, 4.8.3.2 and
             * Table 57). U-Boot and Linux send rdsr_dummy, 4 cycles from
             * the SFDP's xSPI Profile 1.0 DWORD 1 bit 28 (clear).
             */
            /* HW-VERIFY(ospi): an S28HS512T in 8D-8D-8D given more dummy cycles than its CFR3V VRGLAT latency for Read Status (05h) or Read Any Register (65h) still returns the addressed register in the data phase (the model repeats the register byte for the extra dummy cycles), as TI's U-Boot and Linux send 4 dummy cycles (xSPI Profile 1.0 DWORD 1 bit 28 = 0, JESD251's 4 cycles) to a part at VRGLAT 00 (3 cycles), and TI's CSL OSPI example reads CFR2V/CFR3V by RDAR in 8D with 4; TI: silent (the controller takes the data by the flash's DS strobe, the DQS of TRM 12.3.2.3.2.2; Infineon data sheet 002-18216 Rev. AB Table 57 gives 3 cycles for VRGLAT 00 and its SFDP Table 91 calls bit 28 = 0 "3 CK cycles"; 4.8.3.2 says Status Register 1 reads continuously only in SPI mode); check: U-Boot on the EVM after sf probe (8D-8D-8D): STIG RDSR (FLASH_CMD_CTRL 0x47040090, 4 address bytes, 2 data bytes) with 3, 4 and 5 dummy cycles after a Write Enable: the model is right if all three read 02h */
            s->needed_bytes = get_addr_length(s) +
                              cypress_8d_reg_latency(s);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        if (micron_octal_dtr(s)) {
            /*
             * MT35X 8D-8D-8D RDSR, and RDFSR below: no address, 8 dummy
             * cycles (Linux's and U-Boot's mt35xu512aba fixups:
             * rdsr_addr_nbytes 0, rdsr_dummy 8)
             */
            s->needed_bytes = 8;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        s->data[0] = flash_status_register(s);
        s->pos = 0;
        s->len = 1;
        s->data_read_loop = true;
        s->state = STATE_READING_DATA;
        break;

    case READ_FSR:
        if (micron_octal_dtr(s)) {
            s->needed_bytes = 8;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        s->data[0] = FSR_FLASH_READY;
        if (s->four_bytes_address_mode) {
            s->data[0] |= FSR_4BYTE_ADDR_MODE_ENABLED;
        }
        s->pos = 0;
        s->len = 1;
        s->data_read_loop = true;
        s->state = STATE_READING_DATA;
        break;

    case JEDEC_READ:
        if (cypress_octal_dtr(s)) {
            /*
             * Semper 8D-8D-8D Read ID (RDIDN_4_0): 4 address bytes, then
             * the VRGLAT latency, 3 cycles at its default. Linux's
             * cypress_nor_octal_dtr_en() and TI's PDK board flash driver
             * (Nor_xspiOpen) both send 4 address bytes and 3 dummy cycles.
             */
            s->needed_bytes = get_addr_length(s) + cypress_8d_reg_latency(s);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        if (micron_octal_dtr(s)) {
            /*
             * MT35X 8D-8D-8D Read ID: no address, 8 dummy cycles (Linux's
             * micron_st_nor_octal_dtr_en(): spi_nor_read_id(nor, 0, 8, ...))
             */
            s->needed_bytes = 8;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        if (get_man(s) != MAN_NUMONYX || numonyx_mode(s) == MODE_STD) {
            trace_m25p80_populated_jedec(s);
            for (i = 0; i < s->pi->id_len; i++) {
                s->data[i] = s->pi->id[i];
            }
            for (; i < SPI_NOR_MAX_ID_LEN; i++) {
                s->data[i] = 0;
            }

            s->len = SPI_NOR_MAX_ID_LEN;
            s->pos = 0;
            s->state = STATE_READING_DATA;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Cannot execute JEDEC read "
                          "in DIO or QIO mode\n");
        }
        break;

    case RDCR:
        s->data[0] = s->volatile_cfg & 0xFF;
        s->data[0] |= (!!s->four_bytes_address_mode) << 5;
        s->pos = 0;
        s->len = 1;
        s->state = STATE_READING_DATA;
        break;

    case BULK_ERASE_60:
    case BULK_ERASE:
        if (s->write_enable) {
            trace_m25p80_chip_erase(s);
            flash_erase(s, 0, BULK_ERASE);
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: chip erase with write "
                          "protect!\n");
        }
        break;
    case NOP:
        break;
    case EN_4BYTE_ADDR:
        s->four_bytes_address_mode = true;
        break;
    case EX_4BYTE_ADDR:
        s->four_bytes_address_mode = false;
        break;
    case BRRD:
    case EXTEND_ADDR_READ:
        s->data[0] = s->ear;
        s->pos = 0;
        s->len = 1;
        s->state = STATE_READING_DATA;
        break;
    case BRWR:
    case EXTEND_ADDR_WRITE:
        if (s->write_enable) {
            s->needed_bytes = 1;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        }
        break;
    case RNVCR:
        s->data[0] = s->nonvolatile_cfg & 0xFF;
        s->data[1] = (s->nonvolatile_cfg >> 8) & 0xFF;
        s->pos = 0;
        s->len = 2;
        s->state = STATE_READING_DATA;
        break;
    case WNVCR:
        if (s->write_enable && get_man(s) == MAN_NUMONYX) {
            s->needed_bytes = 2;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        }
        break;
    case RVCR:
        if (get_man(s) == MAN_MICRON_XSPI) {
            /* MT35X: address, then 8 dummy cycles */
            s->needed_bytes = get_addr_length(s) +
                              (micron_octal_dtr(s) ? 8 : 1);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        s->data[0] = s->volatile_cfg & 0xFF;
        s->pos = 0;
        s->len = 1;
        s->state = STATE_READING_DATA;
        break;
    case WVCR:
        if (s->write_enable && get_man(s) == MAN_MICRON_XSPI) {
            /*
             * MT35X: address, then one data byte per register (Linux
             * writes I/O mode and dummy cycles in one go leaving 8D); the
             * chip select ends a shorter write
             */
            s->needed_bytes = get_addr_length(s) + MICRON_NUM_REG;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_VAR_LEN_DATA;
            break;
        }
        if (s->write_enable) {
            s->needed_bytes = 1;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        }
        break;
    case REVCR:
        if (get_man(s) == MAN_CYPRESS) {
            /*
             * RDAR: the address; no latency for 1S-1S-1S register reads,
             * in 8D-8D-8D the latency follows (complete_collecting_data())
             */
            s->needed_bytes = get_addr_length(s);
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        s->data[0] = s->enh_volatile_cfg & 0xFF;
        s->pos = 0;
        s->len = 1;
        s->state = STATE_READING_DATA;
        break;
    case WEVCR:
        if (s->write_enable) {
            s->needed_bytes = 1;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        }
        break;
    case MICRON_OOR:
    case MICRON_OOR4:
        if (get_man(s) != MAN_MICRON_XSPI) {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Unknown cmd %x\n", value);
            break;
        }
        decode_fast_read_cmd(s);
        break;
    case MICRON_DTR_RD:
        if (!micron_octal_dtr(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Unknown cmd %x\n", value);
            break;
        }
        decode_fast_read_cmd(s);
        break;
    case CYPRESS_RD_FAST_8D:
        if (!cypress_octal_dtr(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Unknown cmd %x\n", value);
            break;
        }
        decode_fast_read_cmd(s);
        break;
    case CYPRESS_WRAR:
    case CYPRESS_EX4B:
    case CYPRESS_CLSR:
    case CYPRESS_CLPEF:
        if (get_man(s) != MAN_CYPRESS) {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Unknown cmd %x\n", value);
            break;
        }
        if (value == CYPRESS_WRAR) {
            /* address and one data byte; WEL is checked when complete */
            s->needed_bytes = get_addr_length(s) + 1;
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
        } else if (value == CYPRESS_EX4B) {
            s->four_bytes_address_mode = false;
        }
        /* CLSR, CLPEF: no program or erase error is ever set */
        break;
    case RESET_ENABLE:
        s->reset_enable = true;
        break;
    case RESET_MEMORY:
        if (s->reset_enable) {
            reset_memory(s);
        }
        break;
    case RDCR_EQIO:
        switch (get_man(s)) {
        case MAN_SPANSION:
            s->data[0] = (!!s->quad_enable) << 1;
            s->pos = 0;
            s->len = 1;
            s->state = STATE_READING_DATA;
            break;
        case MAN_MACRONIX:
            s->quad_enable = true;
            break;
        case MAN_WINBOND:
            s->data[0] = (!!s->quad_enable) << 1;
            s->pos = 0;
            s->len = 1;
            s->state = STATE_READING_DATA;
            break;
        default:
            break;
        }
        break;
    case RSTQIO:
        s->quad_enable = false;
        break;
    case AAI_WP:
        if (get_man(s) == MAN_SST) {
            if (s->write_enable) {
                if (s->aai_enable) {
                    s->state = STATE_PAGE_PROGRAM;
                } else {
                    s->aai_enable = true;
                    s->needed_bytes = get_addr_length(s);
                    s->state = STATE_COLLECTING_DATA;
                }
            } else {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "M25P80: AAI_WP with write protect\n");
            }
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Unknown cmd %x\n", value);
        }
        break;
    case RDSFDP:
        if (s->pi->sfdp_read) {
            s->needed_bytes = get_addr_length(s) + 1; /* SFDP addr + dummy */
            s->pos = 0;
            s->len = 0;
            s->state = STATE_COLLECTING_DATA;
            break;
        }
        /* Fallthrough */

    default:
        s->pos = 0;
        s->len = 1;
        s->state = STATE_READING_DATA;
        s->data_read_loop = true;
        s->data[0] = 0;
        qemu_log_mask(LOG_GUEST_ERROR, "M25P80: Unknown cmd %x\n", value);
        break;
    }
}

static int m25p80_cs(SSIPeripheral *ss, bool select)
{
    Flash *s = M25P80(ss);

    if (s->reset_pin_low) {
        return 0;
    }
    if (select) {
        if (s->state == STATE_COLLECTING_VAR_LEN_DATA) {
            complete_collecting_data(s);
        }
        if (s->state == STATE_PAGE_PROGRAM && s->write_enable) {
            /* the page program ends with the chip select */
            flash_op_done(s);
        }
        s->len = 0;
        s->pos = 0;
        s->state = STATE_IDLE;
        flash_sync_dirty(s, -1);
        s->data_read_loop = false;
        s->cypress_ext_pending = false;
    }

    trace_m25p80_select(s, select ? "de" : "");

    return 0;
}

static uint32_t m25p80_transfer8(SSIPeripheral *ss, uint32_t tx)
{
    Flash *s = M25P80(ss);
    uint32_t r = 0;

    if (s->reset_pin_low) {
        /* held in reset: the bus is not listened to, nothing is driven */
        return 0;
    }

    trace_m25p80_transfer(s, s->state, s->len, s->needed_bytes, s->pos,
                          s->cur_addr, (uint8_t)tx);

    switch (s->state) {

    case STATE_PAGE_PROGRAM:
        trace_m25p80_page_program(s, s->cur_addr, (uint8_t)tx);
        flash_write8(s, s->cur_addr, (uint8_t)tx);
        s->cur_addr = (s->cur_addr + 1) & (s->size - 1);

        if (get_man(s) == MAN_SST && s->aai_enable && s->cur_addr == 0) {
            /*
             * There is no wrap mode during AAI programming once the highest
             * unprotected memory address is reached. The Write-Enable-Latch
             * bit is automatically reset, and AAI programming mode aborts.
             */
            s->write_enable = false;
            s->aai_enable = false;
        }

        break;

    case STATE_READ:
        r = s->storage[s->cur_addr];
        trace_m25p80_read_byte(s, s->cur_addr, (uint8_t)r);
        s->cur_addr = (s->cur_addr + 1) & (s->size - 1);
        break;

    case STATE_COLLECTING_DATA:
    case STATE_COLLECTING_VAR_LEN_DATA:

        if (s->len >= M25P80_INTERNAL_DATA_BUFFER_SZ &&
            xspi_octal_dtr(s) && s->len < s->needed_bytes) {
            /*
             * Semper and MT35X 8D-8D-8D: address and read latency (24 or
             * 20 dummy bytes) are longer than the buffer. Only the
             * address is used, so the dummy bytes past the buffer are
             * counted, not kept.
             */
            s->len++;
            if (s->len == s->needed_bytes) {
                complete_collecting_data(s);
            }
            break;
        }

        if (s->len >= M25P80_INTERNAL_DATA_BUFFER_SZ) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "M25P80: Write overrun internal data buffer. "
                          "SPI controller (QEMU emulator or guest driver) "
                          "is misbehaving\n");
            s->len = s->pos = 0;
            s->state = STATE_IDLE;
            break;
        }

        s->data[s->len] = (uint8_t)tx;
        s->len++;

        if (s->len == s->needed_bytes) {
            complete_collecting_data(s);
        }
        break;

    case STATE_READING_DATA:

        if (s->pos >= M25P80_INTERNAL_DATA_BUFFER_SZ) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "M25P80: Read overrun internal data buffer. "
                          "SPI controller (QEMU emulator or guest driver) "
                          "is misbehaving\n");
            s->len = s->pos = 0;
            s->state = STATE_IDLE;
            break;
        }

        r = s->data[s->pos];
        trace_m25p80_read_data(s, s->pos, (uint8_t)r);
        s->pos++;
        if (s->pos == s->len) {
            s->pos = 0;
            if (!s->data_read_loop) {
                s->state = STATE_IDLE;
            }
        }
        break;
    case STATE_READING_SFDP:
        assert(s->pi->sfdp_read);
        r = s->pi->sfdp_read(s->cur_addr);
        trace_m25p80_read_sfdp(s, s->cur_addr, (uint8_t)r);
        s->cur_addr = (s->cur_addr + 1) & (M25P80_SFDP_MAX_SIZE - 1);
        break;

    default:
    case STATE_IDLE:
        if (xspi_octal_dtr(s)) {
            /* 8D-8D-8D: opcode, then its extension byte, not checked */
            if (!s->cypress_ext_pending) {
                s->cypress_opcode = tx;
                s->cypress_ext_pending = true;
                break;
            }
            s->cypress_ext_pending = false;
            decode_new_cmd(s, s->cypress_opcode);
            break;
        }
        decode_new_cmd(s, (uint8_t)tx);
        break;
    }

    return r;
}

static void m25p80_write_protect_pin_irq_handler(void *opaque, int n, int level)
{
    Flash *s = M25P80(opaque);
    /* WP# is just a single pin. */
    assert(n == 0);
    s->wp_level = !!level;
}

/*
 * HW-VERIFY(mmc): a NOR flash's RESET# going low cancels a page program or an erase under way (WIP and WEL read 0 once RESET# is high again, the interrupted page or sector holds undefined data: the model keeps the data the program had sent, the array being written at once) and returns the volatile registers to their power-on values; while RESET# is low the part ignores the bus; TI: TRM SPRUJ52E 12.3.2.3.13 says only that the flash's hardware reset can cancel a write, program or erase in progress; the parts' data sheets (S28HS512T, MT25QU512A, MT35XU01G) were not read; check: U-Boot prompt on the EVM, OSPI1 (0x47050000) by STIG: Write Enable (06h), sector erase (D8h) at a scratch sector, then at once CONFIG |= 0x60 (RESET_PIN with RESET_CFG 1), CONFIG &= ~0x20, wait 1 ms, Read Status (05h): the model is right at 00h
 */
static void m25p80_reset_pin_irq_handler(void *opaque, int n, int level)
{
    Flash *s = M25P80(opaque);
    bool low = !level;

    assert(n == 0);
    if (low && !s->reset_pin_low) {
        s->busy_until = 0;
        s->data_read_loop = false;
        reset_memory(s);
        flash_sync_dirty(s, -1);
    }
    s->reset_pin_low = low;
}

static void m25p80_realize(SSIPeripheral *ss, Error **errp)
{
    Flash *s = M25P80(ss);
    M25P80Class *mc = M25P80_GET_CLASS(s);
    int ret;

    s->pi = mc->pi;

    s->size = s->pi->sector_size * s->pi->n_sectors;
    s->dirty_page = -1;

    if (get_man(s) == MAN_CYPRESS) {
        /*
         * Semper CFR1N-CFR5N (inferred): CFR2N MEMLAT 8, 3-byte addresses;
         * CFR3N uniform sectors and 512 B pages, which the model fixes;
         * CFR4N default drive strength; CFR5N SDR, legacy SPI.
         */
        /* HW-VERIFY(mmc): the S28HS512T's non-volatile configuration registers as shipped on the EVM read CFR1N 00h, CFR2N 08h (MEMLAT 8, 3-byte addresses), CFR3N 18h (uniform sectors, 512-byte pages), CFR4N 08h, CFR5N 40h (SDR, legacy SPI); TI: silent (a board part; the values are inferred from what TI's U-Boot and Linux expect of the flash, no data sheet was read); check: U-Boot prompt on the EVM before any octal switch, through the controller's STIG registers or a spi-nor debug build: issue Read Any Register (opcode 65h) at flash addresses 0x000002 to 0x000006 (FLASH_CMD_ADDR 0x47040094, FLASH_CMD_CTRL 0x47040090, data in FLASH_RD_DATA_LOWER 0x470400A0) and compare the five bytes with 00 08 18 08 40; a board whose flash was set to boot in octal DTR will differ in CFR5N */
        static const uint8_t cfr_nv[CYPRESS_NUM_CFR] = {
            0x00, 0x08, 0x18, 0x08, 0x40,
        };
        memcpy(s->cypress_cfr_nv, cfr_nv, sizeof(cfr_nv));
    }

    if (s->blk) {
        uint64_t perm = BLK_PERM_CONSISTENT_READ |
                        (blk_supports_write_perm(s->blk) ? BLK_PERM_WRITE : 0);
        ret = blk_set_perm(s->blk, perm, BLK_PERM_ALL, errp);
        if (ret < 0) {
            return;
        }

        trace_m25p80_binding(s);
        s->storage = blk_blockalign(s->blk, s->size);

        if (!blk_check_size_and_read_all(s->blk, DEVICE(s),
                                         s->storage, s->size, errp)) {
            return;
        }
        s->sync_npages = s->size / s->pi->page_size;
        s->sync_chunk_pages = MIN(FLASH_SYNC_CHUNK, s->size) /
                              s->pi->page_size;
        s->sync_dirty = bitmap_new(s->sync_npages);
        s->sync_buf = blk_blockalign(s->blk, (size_t)s->sync_chunk_pages *
                                             s->pi->page_size);
        /* drains wait for the write-back (see above flash_sync_next) */
        blk_set_disable_request_queuing(s->blk, true);
        s->vm_change_entry =
            qemu_add_vm_change_state_handler(m25p80_vm_state_change, s);
        s->shutdown_notifier.notify = m25p80_shutdown_notify;
        qemu_register_shutdown_notifier(&s->shutdown_notifier);
    } else {
        trace_m25p80_binding_no_bdrv(s);
        s->storage = blk_blockalign(NULL, s->size);
        memset(s->storage, 0xFF, s->size);
    }

    qdev_init_gpio_in_named(DEVICE(s),
                            m25p80_write_protect_pin_irq_handler, "WP#", 1);
    qdev_init_gpio_in_named(DEVICE(s),
                            m25p80_reset_pin_irq_handler, "RESET#", 1);
}

static void m25p80_unrealize(DeviceState *dev)
{
    Flash *s = M25P80(dev);

    if (s->vm_change_entry) {
        flash_sync_dirty(s, -1);
        flash_sync_flush(s);
        qemu_del_vm_change_state_handler(s->vm_change_entry);
        s->vm_change_entry = NULL;
        notifier_remove(&s->shutdown_notifier);
    }
    g_free(s->sync_dirty);
    s->sync_dirty = NULL;
    qemu_vfree(s->sync_buf);
    s->sync_buf = NULL;
}

static void m25p80_reset(DeviceState *d)
{
    Flash *s = M25P80(d);

    s->wp_level = true;
    s->busy_until = 0;
    s->status_register_write_disabled = false;
    s->block_protect0 = false;
    s->block_protect1 = false;
    s->block_protect2 = false;
    s->block_protect3 = false;
    s->top_bottom_bit = false;

    reset_memory(s);
}

static const Property m25p80_properties[] = {
    /* This is default value for Micron flash */
    DEFINE_PROP_BOOL("write-enable", Flash, write_enable, false),
    DEFINE_PROP_UINT32("nonvolatile-cfg", Flash, nonvolatile_cfg, 0x8FFF),
    DEFINE_PROP_UINT8("spansion-cr1nv", Flash, spansion_cr1nv, 0x0),
    DEFINE_PROP_UINT8("spansion-cr2nv", Flash, spansion_cr2nv, 0x8),
    DEFINE_PROP_UINT8("spansion-cr3nv", Flash, spansion_cr3nv, 0x2),
    DEFINE_PROP_UINT8("spansion-cr4nv", Flash, spansion_cr4nv, 0x10),
    DEFINE_PROP_DRIVE("drive", Flash, blk),
    DEFINE_PROP_BOOL("wel-clear", Flash, wel_clear, false),
    DEFINE_PROP_UINT64("busy-ns", Flash, busy_ns, 0),
    DEFINE_PROP_BOOL("micron-xspi", Flash, micron_xspi, false),
};

static int m25p80_pre_load(void *opaque)
{
    Flash *s = (Flash *)opaque;

    s->data_read_loop = false;
    s->cypress_ext_pending = false;     /* without m25p80/cypress-8d */
    return 0;
}

static bool m25p80_data_read_loop_needed(void *opaque)
{
    Flash *s = (Flash *)opaque;

    return s->data_read_loop;
}

static const VMStateDescription vmstate_m25p80_data_read_loop = {
    .name = "m25p80/data_read_loop",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_data_read_loop_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(data_read_loop, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static bool m25p80_aai_enable_needed(void *opaque)
{
    Flash *s = (Flash *)opaque;

    return s->aai_enable;
}

static const VMStateDescription vmstate_m25p80_aai_enable = {
    .name = "m25p80/aai_enable",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_aai_enable_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(aai_enable, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static bool m25p80_wp_level_srwd_needed(void *opaque)
{
    Flash *s = (Flash *)opaque;

    return !s->wp_level || s->status_register_write_disabled;
}

static const VMStateDescription vmstate_m25p80_write_protect = {
    .name = "m25p80/write_protect",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_wp_level_srwd_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(wp_level, Flash),
        VMSTATE_BOOL(status_register_write_disabled, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static bool m25p80_block_protect_needed(void *opaque)
{
    Flash *s = (Flash *)opaque;

    return s->block_protect0 ||
           s->block_protect1 ||
           s->block_protect2 ||
           s->block_protect3 ||
           s->top_bottom_bit;
}

static const VMStateDescription vmstate_m25p80_block_protect = {
    .name = "m25p80/block_protect",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_block_protect_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(block_protect0, Flash),
        VMSTATE_BOOL(block_protect1, Flash),
        VMSTATE_BOOL(block_protect2, Flash),
        VMSTATE_BOOL(block_protect3, Flash),
        VMSTATE_BOOL(top_bottom_bit, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static bool m25p80_cypress_needed(void *opaque)
{
    Flash *s = (Flash *)opaque;

    return get_man(s) == MAN_CYPRESS;
}

static const VMStateDescription vmstate_m25p80_cypress = {
    .name = "m25p80/cypress",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_cypress_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(cypress_cfr_nv, Flash, CYPRESS_NUM_CFR),
        VMSTATE_UINT8_ARRAY(cypress_cfr_v, Flash, CYPRESS_NUM_CFR),
        VMSTATE_END_OF_LIST()
    }
};

/*
 * 8D-8D-8D mid-instruction: the opcode was taken and its extension byte is
 * still to come. Sent only then, so a stream to or from a QEMU without
 * the subsection works whenever no 8D opcode is half received;
 * cypress_opcode means nothing while cypress_ext_pending is false.
 */
static bool m25p80_cypress_8d_needed(void *opaque)
{
    Flash *s = (Flash *)opaque;

    return s->cypress_ext_pending;
}

static const VMStateDescription vmstate_m25p80_cypress_8d = {
    .name = "m25p80/cypress-8d",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_cypress_8d_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(cypress_ext_pending, Flash),
        VMSTATE_UINT8(cypress_opcode, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static bool m25p80_busy_needed(void *opaque)
{
    return ((Flash *)opaque)->busy_until != 0;
}

static const VMStateDescription vmstate_m25p80_busy = {
    .name = "m25p80/busy",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_busy_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_INT64(busy_until, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static bool m25p80_reset_pin_needed(void *opaque)
{
    return ((Flash *)opaque)->reset_pin_low;
}

static const VMStateDescription vmstate_m25p80_reset_pin = {
    .name = "m25p80/reset_pin",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = m25p80_reset_pin_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(reset_pin_low, Flash),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_m25p80 = {
    .name = "m25p80",
    .version_id = 0,
    .minimum_version_id = 0,
    .pre_load = m25p80_pre_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(state, Flash),
        VMSTATE_UINT8_ARRAY(data, Flash, M25P80_INTERNAL_DATA_BUFFER_SZ),
        VMSTATE_UINT32(len, Flash),
        VMSTATE_UINT32(pos, Flash),
        VMSTATE_UINT8(needed_bytes, Flash),
        VMSTATE_UINT8(cmd_in_progress, Flash),
        VMSTATE_UINT32(cur_addr, Flash),
        VMSTATE_BOOL(write_enable, Flash),
        VMSTATE_BOOL(reset_enable, Flash),
        VMSTATE_UINT8(ear, Flash),
        VMSTATE_BOOL(four_bytes_address_mode, Flash),
        VMSTATE_UINT32(nonvolatile_cfg, Flash),
        VMSTATE_UINT32(volatile_cfg, Flash),
        VMSTATE_UINT32(enh_volatile_cfg, Flash),
        VMSTATE_BOOL(quad_enable, Flash),
        VMSTATE_UINT8(spansion_cr1nv, Flash),
        VMSTATE_UINT8(spansion_cr2nv, Flash),
        VMSTATE_UINT8(spansion_cr3nv, Flash),
        VMSTATE_UINT8(spansion_cr4nv, Flash),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_m25p80_data_read_loop,
        &vmstate_m25p80_aai_enable,
        &vmstate_m25p80_write_protect,
        &vmstate_m25p80_block_protect,
        &vmstate_m25p80_cypress,
        &vmstate_m25p80_cypress_8d,
        &vmstate_m25p80_busy,
        &vmstate_m25p80_reset_pin,
        NULL
    }
};

static void m25p80_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SSIPeripheralClass *k = SSI_PERIPHERAL_CLASS(klass);
    M25P80Class *mc = M25P80_CLASS(klass);

    k->realize = m25p80_realize;
    dc->unrealize = m25p80_unrealize;
    k->transfer = m25p80_transfer8;
    k->set_cs = m25p80_cs;
    k->cs_polarity = SSI_CS_LOW;
    dc->vmsd = &vmstate_m25p80;
    device_class_set_props(dc, m25p80_properties);
    device_class_set_legacy_reset(dc, m25p80_reset);
    set_bit(DEVICE_CATEGORY_STORAGE, dc->categories);
    mc->pi = data;
    dc->desc = "Serial Flash";
}

static const TypeInfo m25p80_info = {
    .name           = TYPE_M25P80,
    .parent         = TYPE_SSI_PERIPHERAL,
    .instance_size  = sizeof(Flash),
    .class_size     = sizeof(M25P80Class),
    .abstract       = true,
};

static void m25p80_register_types(void)
{
    int i;

    type_register_static(&m25p80_info);
    for (i = 0; i < ARRAY_SIZE(known_devices); ++i) {
        const TypeInfo ti = {
            .name       = known_devices[i].part_name,
            .parent     = TYPE_M25P80,
            .class_init = m25p80_class_init,
            .class_data = &known_devices[i],
        };
        type_register_static(&ti);
    }
}

type_init(m25p80_register_types)

BlockBackend *m25p80_get_blk(DeviceState *dev)
{
    return M25P80(dev)->blk;
}
