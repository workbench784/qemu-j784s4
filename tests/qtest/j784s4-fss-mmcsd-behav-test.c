/*
 * QTest: J784S4 flash and SD/eMMC subsystem behaviours: the MMCSD subsystem driving its host (SS
 * CTL_CFG to capabilities, maximum current, presets; preset enable;
 * CALIO, DLL lock against SDCLK, BIST, CMDIDLE, the receive tap window),
 * TI's host registers (version, Block Gap Control, vendor register and
 * the eMMC's RST_n, boot timeout, the tuning tap count), the OSPI
 * PHY's DLLs and TI's OSPI controller functions (auto HW polling, write
 * protection, the WEL opcode, mode bits, XIP, the STIG interrupt, the SRAM
 * partition, fill level and read watermark), the HyperBus subsystem's
 * status bits and module reset. TRM SPRUJ52E 12.3.6, 12.3.2, 12.3.3,
 * register workbook sheets 161/160 (MMCSD0/1), 122/123 (OSPI0/1) and 120
 * (MCU_FSS0_HYPERBUS1P0_0).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define SD0         0x04f80000ULL
#define SD1         0x04fb0000ULL
#define SS0         0x04f88000ULL
#define SS1         0x04fb8000ULL
#define OSPI0       0x47040000ULL
#define OSPI1       0x47050000ULL
#define OSPI1_DATA  0x700000000ULL

/* host */
#define ARGUMENT    0x08
#define TRNMOD      0x0c
#define RSP0        0x10
#define PRNSTS      0x24
#define HOSTCTL     0x28
#define BLKGAP      0x2a
#define CLKCON      0x2c
#define NORINTSTS   0x30
#define ERRINTSTS   0x32
#define NORINTSTSEN 0x34
#define ERRINTSTSEN 0x36
#define HOSTCTL2    0x3e
#define CAPAB       0x40
#define MAXCURR     0x48
#define BOOT_TO     0xf4
#define VENDOR      0xf8
#define HCVER       0xfe
/* SS */
#define CTL_CFG_1   0x10
#define CTL_CFG_2   0x14
#define CTL_CFG_3   0x18
#define CTL_CFG_4   0x1c
#define CTL_CFG_5   0x20
#define CTL_CFG_6   0x24
#define CTL_CFG_8   0x2c
#define CTL_CFG_14  0x44
#define CTL_STAT_1  0x60
#define PHY_CTRL1   0x100
#define PHY_CTRL4   0x10c
#define PHY_CTRL5   0x110
#define PHY_CTRL6   0x114
#define PHY_STAT1   0x130
#define PHY_STAT2   0x134

static uint64_t caps(QTestState *qts, uint64_t b)
{
    return qtest_readl(qts, b + CAPAB) |
           (uint64_t)qtest_readl(qts, b + CAPAB + 4) << 32;
}

/* sheets 161/160: host field resets, those the SS drives included */
static void test_host_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const uint16_t pre0[11] = { 0x100, 4, 2, 4, 2, 1, 0, 2, 0, 1, 0 };

    g_assert_cmphex(caps(qts, SD0), ==, 0x980004077cecc801ULL);
    g_assert_cmphex(caps(qts, SD1), ==, 0x180004073de8c801ULL);
    g_assert_cmphex(qtest_readl(qts, SD0 + MAXCURR), ==, 0);
    for (int i = 0; i < 11; i++) {
        g_assert_cmphex(qtest_readw(qts, SD0 + 0x60 + 2 * i), ==, pre0[i]);
    }
    /* MMCSD1's CTL_CFG_14 has no field: its HS400 preset reads 0 */
    g_assert_cmphex(qtest_readw(qts, SD1 + 0x72), ==, 0);
    g_assert_cmphex(qtest_readw(qts, SD0 + HCVER), ==, 0x1004);
    g_assert_cmphex(qtest_readb(qts, SD0 + BLKGAP), ==, 0x80);
    g_assert_cmphex(qtest_readl(qts, SD0 + VENDOR), ==, 0x4e20);
    g_assert_cmphex(qtest_readl(qts, SD0 + BOOT_TO), ==, 0);
    /* Block Gap Control keeps its boot bits; a software reset all too */
    qtest_writeb(qts, SD0 + BLKGAP, 0xe0);
    g_assert_cmphex(qtest_readb(qts, SD0 + BLKGAP), ==, 0xe0);
    qtest_writeb(qts, SD0 + CLKCON + 3, 1);             /* SWRST_FOR_ALL */
    g_assert_cmphex(qtest_readb(qts, SD0 + BLKGAP), ==, 0x80);
    /* presets are read-only */
    qtest_writew(qts, SD0 + 0x60, 0x1234);
    g_assert_cmphex(qtest_readw(qts, SD0 + 0x60), ==, 0x100);
    qtest_writel(qts, SD0 + BOOT_TO, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, SD0 + BOOT_TO), ==, 0x12345678);
    qtest_writel(qts, SD0 + VENDOR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SD0 + VENDOR), ==, 0x1ffff);
    qtest_quit(qts);
}

/* the SS's CTL_CFG writes reach the host at once */
static void test_ss_drives_host(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* TI's sdhci_am654: SLOTTYPE embedded, TUNINGFORSDR50 */
    qtest_writel(qts, SS1 + CTL_CFG_2, 0x65e8c801);
    qtest_writel(qts, SS1 + CTL_CFG_3, 0x18002407);
    g_assert_cmphex(caps(qts, SD1), ==, 0x180024077de8c801ULL);
    qtest_writel(qts, SS0 + CTL_CFG_4, 0x00abcdef);
    qtest_writel(qts, SS0 + CTL_CFG_5, 0x12);
    g_assert_cmphex(qtest_readl(qts, SD0 + MAXCURR), ==, 0x00abcdef);
    g_assert_cmphex(qtest_readl(qts, SD0 + MAXCURR + 4), ==, 0x12);
    /* CTL_CFG_6 12:0 to Preset Value 0; bits 12:11 are no preset field */
    qtest_writel(qts, SS0 + CTL_CFG_6, 0x1fff);
    g_assert_cmphex(qtest_readw(qts, SD0 + 0x60), ==, 0x07ff);
    qtest_writel(qts, SS0 + CTL_CFG_14, 0x3);
    g_assert_cmphex(qtest_readw(qts, SD0 + 0x72), ==, 3);
    qtest_quit(qts);
}

/* Preset Value Enable: the host loads SDCLK select and generator select */
static void test_preset_enable(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, SS0 + CTL_CFG_8, 0x0108);          /* HS: N = 0x108 */
    qtest_writew(qts, SD0 + CLKCON, 0x0001);
    qtest_writeb(qts, SD0 + HOSTCTL, 0x04);              /* High Speed */
    qtest_writew(qts, SD0 + HOSTCTL2, 0x8000);           /* preset enable */
    /* 15:8 the divider's low byte, 7:6 its bits 9:8 */
    g_assert_cmphex(qtest_readw(qts, SD0 + CLKCON), ==, 0x0843);
    /* 1.8 V, SDR104: Preset Value 6, 0 (base clock) */
    qtest_writew(qts, SD0 + HOSTCTL2, 0x800b);
    g_assert_cmphex(qtest_readw(qts, SD0 + CLKCON) & 0xffe0, ==, 0);
    /* a driver write of the divider is overridden while enabled */
    qtest_writew(qts, SD0 + CLKCON, 0x0401);
    g_assert_cmphex(qtest_readw(qts, SD0 + CLKCON) & 0xffe0, ==, 0);
    qtest_writew(qts, SD0 + HOSTCTL2, 0x000b);
    qtest_writew(qts, SD0 + CLKCON, 0x0401);
    g_assert_cmphex(qtest_readw(qts, SD0 + CLKCON) & 0xffe0, ==, 0x0400);
    qtest_quit(qts);
}

/* CALIO: PDB with EN_RTRIM calibrates, RETRIM recalibrates, PDB 0 drops */
static void test_calio(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1), ==, 0xe0);
    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00000001);      /* PDB, no RTRIM */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 2, ==, 0);
    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00020001);      /* RETRIM edge */
    qtest_clock_step(qts, 2000);        /* the calibration takes 2 us */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1), ==, 0xe2);
    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00010000);      /* power down */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 2, ==, 0);
    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00010001);      /* TI's probe */
    qtest_clock_step(qts, 2000);
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 2, ==, 2);
    /* MMCSD1's PHY has no CALIO or DLL: PHY_STAT_1 stays 0 */
    qtest_writel(qts, SS1 + PHY_CTRL1, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SS1 + PHY_STAT1), ==, 0);
    qtest_quit(qts);
}

/* DLLRDY: ENDLL with SDCLK inside FRQSEL's range */
static void test_dll_lock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00010003);      /* ENDLL, no clock */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 1, ==, 0);
    qtest_writew(qts, SD0 + CLKCON, 0x0007);             /* 200 MHz */
    qtest_clock_step(qts, 20000);       /* the DLL locks in 20 us */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 1, ==, 1);
    qtest_writel(qts, SS0 + PHY_CTRL5, 0x400);           /* 50-80 MHz */
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 1, ==, 0);
    qtest_writew(qts, SD0 + CLKCON, 0x0207);             /* 200 / 4 */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 1, ==, 1);
    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00010001);      /* ENDLL 0 */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 1, ==, 0);
    qtest_quit(qts);
}

/* BIST (Table 12-289): HS200 tap vector, DS pass, BISTDONE handshake */
static void test_bist(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* no SDCLK: the BIST never ends */
    qtest_writel(qts, SS0 + PHY_CTRL6, 0xc7000000);
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 8, ==, 0);
    qtest_writel(qts, SS0 + PHY_CTRL6, 0x87000000);
    qtest_writew(qts, SD0 + CLKCON, 0x0007);
    qtest_writel(qts, SS0 + PHY_CTRL6, 0xc7000000);      /* DS mode */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 8, ==, 8);
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT2), ==, 1);
    qtest_writel(qts, SS0 + PHY_CTRL6, 0x80000000);      /* START 0 */
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT1) & 8, ==, 0);
    /* HS200 with DLL, unlocked: every tap fails */
    qtest_writel(qts, SS0 + PHY_CTRL6, 0xc0000000);
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT2), ==, 0);
    qtest_writel(qts, SS0 + PHY_CTRL6, 0x80000000);
    /* locked at 200 MHz: the EVM's failing window, taps 20-27 */
    qtest_writel(qts, SS0 + PHY_CTRL1, 0x00010003);
    qtest_clock_step(qts, 20000);       /* the DLL locks in 20 us */
    qtest_writel(qts, SS0 + PHY_CTRL6, 0xc0000000);
    g_assert_cmphex(qtest_readl(qts, SS0 + PHY_STAT2), ==, 0xf00fffff);
    qtest_quit(qts);
}

/* CTL_STAT_1 SDHC_CMDIDLE follows Command Inhibit (CMD) */
static void test_cmdidle(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, SS0 + CTL_STAT_1) >> 31, ==, 1);
    g_assert_cmphex(qtest_readl(qts, SD0 + PRNSTS) & 1, ==, 0);
    qtest_quit(qts);
}

static void sd_cmd(QTestState *qts, unsigned idx, uint32_t arg, unsigned fl,
                   bool data)
{
    qtest_writel(qts, SD0 + ARGUMENT, arg);
    qtest_writel(qts, SD0 + TRNMOD, ((idx << 8 | fl) << 16) |
                 (data ? 0x10 : 0));
}

/* the eMMC up to Transfer state (as j784s4-evm-test's sdhci0 helpers) */
static void emmc_up(QTestState *qts)
{
    qtest_writeb(qts, SD0 + 0x29, 0x0b);
    qtest_writew(qts, SD0 + CLKCON, 0x0007);
    qtest_writew(qts, SD0 + NORINTSTSEN, 0xffff);
    qtest_writew(qts, SD0 + ERRINTSTSEN, 0xffff);
    sd_cmd(qts, 0, 0, 0, false);
    sd_cmd(qts, 1, 0x40000080, 0x02, false);
    sd_cmd(qts, 2, 0, 0x09, false);
    sd_cmd(qts, 3, 0x00010000, 0x1a, false);
    sd_cmd(qts, 7, 0x00010000, 0x1a, false);
    qtest_writew(qts, SD0 + NORINTSTS, 0xffff);
}

static uint32_t emmc_status(QTestState *qts)
{
    qtest_writew(qts, SD0 + NORINTSTS, 0xffff);
    qtest_writew(qts, SD0 + ERRINTSTS, 0xffff);
    sd_cmd(qts, 13, 0x00010000, 0x1a, false);
    if (qtest_readw(qts, SD0 + NORINTSTS) & 0x8000) {
        return 0xffffffff;                              /* no response */
    }
    return qtest_readl(qts, SD0 + RSP0);
}

/* VENDOR_REGISTER EMMC_HW_RESET: the eMMC resets only with RST_n enabled */
static void test_emmc_hw_reset(void)
{
    g_autofree char *img = NULL;
    int fd = g_file_open_tmp("j784s4-a15-emmc-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;
    QTestState *qts;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 2 * 4 * 1024 * 1024 + 1024 * 1024) == 0);
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=0,"
                           "format=raw,file=%s", img);
    qts = qtest_init(args);
    emmc_up(qts);
    g_assert_cmphex((emmc_status(qts) >> 9) & 0xf, ==, 4);      /* tran */
    /* RST_n_FUNCTION 0 (the card's default): the pin is ignored */
    qtest_writel(qts, SD0 + VENDOR, 0x4e22);
    qtest_writel(qts, SD0 + VENDOR, 0x4e20);
    g_assert_cmphex((emmc_status(qts) >> 9) & 0xf, ==, 4);
    /* CMD6 WRITE_BYTE EXT_CSD[162] = 1, then the pulse: back to idle */
    sd_cmd(qts, 6, 0x03a20100, 0x1b, false);
    qtest_writel(qts, SD0 + VENDOR, 0x4e22);
    qtest_writel(qts, SD0 + VENDOR, 0x4e20);
    g_assert_cmphex(emmc_status(qts), ==, 0xffffffff);          /* no RCA */
    qtest_quit(qts);
    unlink(img);
}

/* Execute Tuning lasts CTL_CFG_1 TUNINGCOUNT tuning blocks (CMD21) */
static void test_tuning_count(void)
{
    g_autofree char *img = NULL;
    int fd = g_file_open_tmp("j784s4-a15-tune-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;
    QTestState *qts;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 2 * 4 * 1024 * 1024 + 1024 * 1024) == 0);
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=0,"
                           "format=raw,file=%s", img);
    qts = qtest_init(args);
    emmc_up(qts);
    sd_cmd(qts, 6, 0x03b70200, 0x1b, false);            /* BUS_WIDTH 8 */
    qtest_writel(qts, SS0 + CTL_CFG_1, 0x031030c8);     /* 3 taps */
    qtest_writel(qts, SD0 + 0x04, 0x00010080);          /* 128 bytes */
    qtest_writew(qts, SD0 + HOSTCTL2, 0x0048);          /* 1.8 V, tune */
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(qtest_readw(qts, SD0 + HOSTCTL2) & 0xc0, ==, 0x40);
        sd_cmd(qts, 21, 0, 0x3a, true);
    }
    g_assert_cmphex(qtest_readw(qts, SD0 + HOSTCTL2) & 0xc0, ==, 0x80);
    qtest_quit(qts);
    unlink(img);
}

/* the OSPI PHY's DLLs (12.3.2.3.16): bypassed from reset, lock in master */
static void test_ospi_dll(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xbc), ==, 0);
    qtest_writel(qts, OSPI0 + 0xb8, 0x01000010);         /* master, 16 */
    /* DLL reset 1 since reset: locked at once */
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xbc), ==, 0x9003);
    qtest_writel(qts, OSPI0 + 0xb4, 0x00000000);         /* reset low */
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xbc), ==, 0);
    /* reset high with a resync: decoder outputs take the delays */
    qtest_writel(qts, OSPI0 + 0xb4, 0xc0250013);
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xbc) & 0x8001, ==, 0x8001);
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xc0), ==, 0x00250013);
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xb4) >> 31, ==, 0);  /* W */
    /* RX DLL bypass: no RX decoder output */
    qtest_writel(qts, OSPI0 + 0xb4, 0xe0250013);
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xc0), ==, 0x00250000);
    qtest_writel(qts, OSPI0 + 0xb8, 0x00800000);         /* bypass again */
    g_assert_cmphex(qtest_readl(qts, OSPI0 + 0xbc), ==, 0);
    qtest_quit(qts);
}

/* OSPI1 (mt25qu512a, blank without -drive) register offsets */
#define O_CONFIG    0x00
#define O_RD_INSTR  0x04
#define O_SRAM_PART 0x18
#define O_MODE_BIT  0x28
#define O_SRAM_FILL 0x2c
#define O_WR_COMPL  0x38
#define O_POLLS_EXP 0x3c
#define O_IRQ_STS   0x40
#define O_IRQ_MASK  0x44
#define O_WP_LOW    0x50
#define O_WP_UP     0x54
#define O_WP_CTRL   0x58
#define O_IRD_CTRL  0x60
#define O_IRD_WMARK 0x64
#define O_IRD_START 0x68
#define O_IRD_NUM   0x6c
#define O_CMD_CTRL  0x90
#define O_POLL_STS  0xb0
#define O_EXT_UPPER 0xe4

/*
 * Auto HW polling (12.3.2.3.4; WRITE_COMPLETION_CTRL, POLLING_FLASH_STATUS,
 * NO_OF_POLLS_BEF_EXP, IRQ POLL_EXP_INT), the WEL opcode (OPCODE_EXT_UPPER
 * WEL_OPCODE) and write protection (12.3.2.3.8.2) on direct writes
 */
static void test_ospi_poll_wp(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_POLL_STS), ==, 0);
    qtest_writel(qts, OSPI1_DATA + 0x1000, 0x44332211);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x1000), ==, 0x44332211);
    /* polled RDSR after the program: valid, not busy */
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_POLL_STS) & 0x101, ==, 0x100);

    /* wait for WIP = 1, which never comes: expires after 5 polls */
    qtest_writel(qts, OSPI1 + O_IRQ_MASK, 1u << 13);
    qtest_writel(qts, OSPI1 + O_POLLS_EXP, 5);
    qtest_writel(qts, OSPI1 + O_WR_COMPL, 0x0003a005);
    qtest_writel(qts, OSPI1_DATA + 0x1004, 0x88776655);
    /* the polls take virtual time (17 SPI clocks each at reset) */
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 0);
    qtest_clock_step(qts, 100000);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS) & (1u << 13), ==,
                    1u << 13);
    qtest_writel(qts, OSPI1 + O_IRQ_STS, 1u << 13);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 0);
    /* DISABLE_POLLING: no polls, no expiry */
    qtest_writel(qts, OSPI1 + O_WR_COMPL, 0x0003e005);
    qtest_writel(qts, OSPI1_DATA + 0x1008, 0x0);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 0);
    qtest_writel(qts, OSPI1 + O_WR_COMPL, 0x00010005);

    /* WEL opcode 04h (WRDI): the program finds the flash write-disabled */
    qtest_writel(qts, OSPI1 + O_EXT_UPPER, 0x04f90000);
    qtest_writel(qts, OSPI1_DATA + 0x100c, 0x0);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x100c), ==, 0xffffffff);
    qtest_writel(qts, OSPI1 + O_EXT_UPPER, 0x06f90000);

    /* block 0 (64 KiB blocks at reset) protected: rejected, interrupt */
    qtest_writel(qts, OSPI1 + O_IRQ_MASK, 1u << 4);
    qtest_writel(qts, OSPI1 + O_WP_LOW, 0);
    qtest_writel(qts, OSPI1 + O_WP_UP, 0);
    qtest_writel(qts, OSPI1 + O_WP_CTRL, 2);
    qtest_writel(qts, OSPI1_DATA + 0x2000, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x2000), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 1u << 4);
    qtest_writel(qts, OSPI1 + O_IRQ_STS, 1u << 4);
    qtest_writel(qts, OSPI1_DATA + 0x10000, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x10000), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 0);
    /* inverted: block 0 the only writable one */
    qtest_writel(qts, OSPI1 + O_WP_CTRL, 3);
    qtest_writel(qts, OSPI1_DATA + 0x2000, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x2000), ==, 0x12345678);
    qtest_writel(qts, OSPI1_DATA + 0x10004, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x10004), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 1u << 4);
    qtest_quit(qts);
}

/*
 * Mode bits after the address (DEV_INSTR_RD_CONFIG MODE_BIT_ENABLE,
 * MODE_BIT_CONFIG MODE) and XIP (CONFIG ENTER_XIP_MODE_IMM, 12.3.2.4.5-7:
 * no opcode in XIP; XIP stays for one more read once cleared). The flash
 * sees the bytes on the bus: with READ (03h), the mode byte takes the
 * place of the first data byte; in XIP the first address byte is taken
 * for the opcode.
 */
static void test_ospi_mode_xip(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, OSPI1_DATA + 0x1020, 0x11223344);
    qtest_writel(qts, OSPI1_DATA + 0x1024, 0x55667788);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x1020), ==, 0x11223344);

    qtest_writel(qts, OSPI1 + O_RD_INSTR, 0x03 | (1u << 20));
    qtest_writel(qts, OSPI1 + O_MODE_BIT, 0x25a);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x1020), ==, 0x88112233);

    /* XIP at once; read at 030010h: the flash sees 03h 00 10 20 */
    qtest_writel(qts, OSPI1 + O_MODE_BIT, 0x220);
    qtest_writel(qts, OSPI1 + O_CONFIG,
                 qtest_readl(qts, OSPI1 + O_CONFIG) | (1u << 18));
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x030010), ==, 0x11223344);
    /* cleared: XIP for the next read still, then the opcode again */
    qtest_writel(qts, OSPI1 + O_CONFIG,
                 qtest_readl(qts, OSPI1 + O_CONFIG) & ~(1u << 18));
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x030010), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x1020), ==, 0x88112233);
    qtest_writel(qts, OSPI1 + O_RD_INSTR, 0x03);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA + 0x1020), ==, 0x11223344);
    qtest_quit(qts);
}

/*
 * STIG_REQ_INT after a STIG command; the indirect read partition
 * (SRAM_PARTITION_CFG, in 4-byte SRAM locations), SRAM_FILL in locations,
 * SRAM_FULL and the read watermark (12.3.2.3.10.1)
 */
static void test_ospi_stig_sram(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, OSPI1_DATA + 0x1020, 0x11223344);
    qtest_writel(qts, OSPI1_DATA + 0x1024, 0x55667788);

    qtest_writel(qts, OSPI1 + O_IRQ_MASK, 1u << 14);
    qtest_writel(qts, OSPI1 + O_CMD_CTRL, 0x05800001);     /* RDSR, 1 byte */
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==, 1u << 14);
    qtest_writel(qts, OSPI1 + O_IRQ_STS, 1u << 14);

    /* default partition (80h locations): 10 bytes are 3 locations */
    qtest_writel(qts, OSPI1 + O_IRD_START, 0x1020);
    qtest_writel(qts, OSPI1 + O_IRD_NUM, 10);
    qtest_writel(qts, OSPI1 + O_IRD_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_SRAM_FILL), ==, 3);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA), ==, 0x55667788);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA) & 0xffff, ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_SRAM_FILL), ==, 0);
    qtest_writel(qts, OSPI1 + O_IRD_CTRL, 1u << 5);

    /*
     * ADDR 1 is 2 locations (ADDR and the holding register, TRM
     * 12.3.2.3.10.5): full at 8 bytes, the watermark of 8 reached
     */
    qtest_writel(qts, OSPI1 + O_IRQ_MASK, (1u << 12) | (1u << 6));
    qtest_writel(qts, OSPI1 + O_SRAM_PART, 1);
    qtest_writel(qts, OSPI1 + O_IRD_WMARK, 8);
    qtest_writel(qts, OSPI1 + O_IRD_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_SRAM_FILL), ==, 2);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRD_CTRL) & (1u << 3), ==,
                    1u << 3);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRQ_STS), ==,
                    (1u << 12) | (1u << 6));
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA), ==, 0x11223344);
    /* refilled with the last 2 bytes: 6 bytes, 2 locations */
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_SRAM_FILL), ==, 2);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA), ==, 0x55667788);
    /* 2 bytes: one location, partly filled */
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_SRAM_FILL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA) & 0xffff, ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + O_IRD_CTRL) & (1u << 5), ==,
                    1u << 5);
    qtest_quit(qts);
}

/* SS CTL_CFG_1 CQFMUL/CQFVAL are the host's CQ_CAPABILITIES ITCFMUL/ITCFVAL */
static void test_cq_capabilities(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, SS0 + 0x10), ==, 0x201030c8);
    g_assert_cmphex(qtest_readl(qts, SD0 + 0x204), ==, 0x30c8);
    qtest_writel(qts, SS0 + 0x10, 0x20105064);
    g_assert_cmphex(qtest_readl(qts, SD0 + 0x204), ==, 0x5064);
    g_assert_cmphex(qtest_readl(qts, SD1 + 0x204), ==, 0x30c8);
    qtest_writel(qts, SS1 + 0x10, 0x2010f3ff);
    g_assert_cmphex(qtest_readl(qts, SD1 + 0x204), ==, 0xf3ff);
    qtest_quit(qts);
}

/*
 * HyperBus (TRM 12.3.3.4.1.1 Table 12-222 steps 1-2, sheet 120): RAM_STAT
 * INIT_DONE and DLL_STAT MDLL_LOCK / SDL_LOCK come up 10 us after the
 * module's reset; WKUP PSC0 LPSC 12 (LPSC_mcu_hyperbus) in SwRstDisable
 * resets the subsystem registers, the HBMC and the ECC aggregator
 * (12.3.3.3 "all HyperBus Subsystem parts"), not the FSAS (LPSC 0).
 */
#define HPB_SS      0x47030000ULL
#define HBMC        0x47034000ULL
#define HPB_ECC     0x47060000ULL
#define FSAS        0x47010000ULL
#define WKUP_PSC    0x42000000ULL

static void hpb_lpsc(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, WKUP_PSC + 0xa00 + 4 * 12, next);
    qtest_writel(qts, WKUP_PSC + 0x120, 1);                 /* PTCMD GO0 */
    g_assert_cmphex(qtest_readl(qts, WKUP_PSC + 0x800 + 4 * 12) & 0x1f, ==,
                    next);
}

static void test_hpb_status_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* at reset: FIFO RAM initialising, DLL not locked */
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x04), ==, 0);
    qtest_clock_step(qts, 9000);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x08), ==, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x08), ==, 1);   /* INIT_DONE */
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x04), ==, 3);   /* locks */
    qtest_writel(qts, HPB_SS + 0x04, 0);                        /* R */
    qtest_writel(qts, HPB_SS + 0x08, 0);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x04), ==, 3);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x08), ==, 1);

    hpb_lpsc(qts, 3);                                           /* Enable */
    qtest_writel(qts, HBMC + 0x04, 0x80000001);                 /* IER */
    qtest_writel(qts, HBMC + 0x10, 0x40000000);                 /* MBAR0 */
    qtest_writel(qts, HBMC + 0x24, 0x80020010);                 /* MCR1 */
    qtest_writel(qts, HBMC + 0x30, 0x11223304);                 /* MTR0 */
    qtest_writel(qts, HPB_ECC + 0x80, 0x7fff);              /* SEC_EN_SET */
    qtest_writel(qts, FSAS + 0x08, 0x12345678);                 /* FRAG_ADR */
    /* Disable is no reset */
    hpb_lpsc(qts, 2);
    g_assert_cmphex(qtest_readl(qts, HBMC + 0x10), ==, 0x40000000);
    /* SwRstDisable is */
    hpb_lpsc(qts, 0);
    g_assert_cmphex(qtest_readl(qts, HBMC + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HBMC + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HBMC + 0x24), ==, 3);
    g_assert_cmphex(qtest_readl(qts, HBMC + 0x30), ==, 1);
    g_assert_cmphex(qtest_readl(qts, HPB_ECC + 0x80), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x00), ==, 0x6860e900);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, FSAS + 0x08), ==, 0x12345678);
    hpb_lpsc(qts, 3);
    qtest_clock_step(qts, 10000);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x08), ==, 1);
    g_assert_cmphex(qtest_readl(qts, HPB_SS + 0x04), ==, 3);
    g_assert_cmphex(qtest_readl(qts, HBMC + 0x10), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fss-mmcsd-behav/host-resets", test_host_resets);
    qtest_add_func("/j784s4-fss-mmcsd-behav/ss-drives-host", test_ss_drives_host);
    qtest_add_func("/j784s4-fss-mmcsd-behav/preset-enable", test_preset_enable);
    qtest_add_func("/j784s4-fss-mmcsd-behav/calio", test_calio);
    qtest_add_func("/j784s4-fss-mmcsd-behav/dll-lock", test_dll_lock);
    qtest_add_func("/j784s4-fss-mmcsd-behav/bist", test_bist);
    qtest_add_func("/j784s4-fss-mmcsd-behav/cmdidle", test_cmdidle);
    qtest_add_func("/j784s4-fss-mmcsd-behav/emmc-hw-reset", test_emmc_hw_reset);
    qtest_add_func("/j784s4-fss-mmcsd-behav/tuning-count", test_tuning_count);
    qtest_add_func("/j784s4-fss-mmcsd-behav/ospi-dll", test_ospi_dll);
    qtest_add_func("/j784s4-fss-mmcsd-behav/cq-capabilities",
                   test_cq_capabilities);
    qtest_add_func("/j784s4-fss-mmcsd-behav/ospi-poll-wp", test_ospi_poll_wp);
    qtest_add_func("/j784s4-fss-mmcsd-behav/ospi-mode-xip", test_ospi_mode_xip);
    qtest_add_func("/j784s4-fss-mmcsd-behav/ospi-stig-sram",
                   test_ospi_stig_sram);
    qtest_add_func("/j784s4-fss-mmcsd-behav/hpb-status-reset",
                   test_hpb_status_reset);
    return g_test_run();
}
