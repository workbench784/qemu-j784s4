/*
 * J784S4 MMCSD: behaviours of TI's TRM 12.3.6.1-12.3.6.3 (overview,
 * features, environment) that the area's other cases do not show
 * (TRM 12.3.6 named per case).
 *
 * Written from TI's documents: TRM SPRUJ52E 12.3.6.1.1 (the speed modes
 * and bus widths TI lists for MMCSD0's eMMC and MMCSD1's SD card),
 * 12.3.6.2 Table 12-288 (the CLK output); register workbook
 * J784S4_Registers_Public_20250808 sheets 160_MMCSD0 / 159_MMCSD1 (field
 * positions); the card's side as JESD84-B51 (eMMC 5.1, which TI names)
 * and the SD Physical Layer Specification 3.01 (which TI names) give it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define SD0             0x04f80000ULL   /* MMCSD0 host controller */
#define SS0             0x04f88000ULL   /* MMCSD0 subsystem and PHY */
#define SD1             0x04fb0000ULL
#define SS1             0x04fb8000ULL

/* host controller registers (sheet 160_MMCSD0 / 159_MMCSD1) */
#define BLKSIZE         0x04
#define ARGUMENT        0x08
#define TRNMOD          0x0c
#define RSP0            0x10
#define BDATA           0x20
#define HOSTCTL1        0x28
#define PWRCON          0x29
#define CLKCON          0x2c
#define SWRST           0x2f
#define NORINTSTS       0x30
#define ERRINTSTS       0x32
#define NORINTSTSEN     0x34
#define ERRINTSTSEN     0x36
#define HOSTCTL2        0x3e

/* subsystem and PHY */
#define PHY_CTRL1       0x100
#define PHY_CTRL4       0x10c
#define PHY_CTRL5       0x110
#define PHY_STAT1       0x130
#define ST1_DLLRDY      (1u << 0)

#define CC_INT_CLK_ENA  0x0001
#define CC_INT_CLK_STB  0x0002
#define CC_SD_CLK_ENA   0x0004

#define NI_CMD          0x0001
#define NI_XFER         0x0002
#define NI_BRR          0x0020
#define NI_ERR          0x8000

#define HC1_4BIT        0x02
#define HC1_HS          0x04
#define HC1_8BIT        0x20

/* COMMAND flags: response type, CRC and index checks, data present */
#define R1              0x1a
#define R1B             0x1b
#define R2              0x09
#define R3              0x02
#define DATA            0x20

#define TM_READ         0x0010

#define US              1000ULL
#define MS              (1000 * US)
#define RCA             0x00010000u

static char *img;

/* the byte at offset o of the card's user area */
static uint8_t pat(uint64_t o)
{
    return (uint8_t)(o * 11 + (o >> 9) * 5 + 3);
}

/*
 * Where the user area starts in the image: the EVM's eMMC (index 0) has
 * two 4 MiB boot partitions in front of it (j784s4-evm.c, no RPMB); an SD
 * card's image is its user area
 */
#define EMMC_USER_OFF   (8 * 1024 * 1024)

static QTestState *start_img(int index, uint64_t size)
{
    int fd = g_file_open_tmp("j784s4-mmcsd-t2a-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;
    uint8_t b[512];

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, size) == 0);
    for (unsigned blk = 0; blk < 16; blk++) {
        for (unsigned i = 0; i < 512; i++) {
            b[i] = pat(blk * 512ULL + i);
        }
        g_assert(pwrite(fd, b, 512, (index ? 0 : EMMC_USER_OFF) +
                        blk * 512) == 512);
    }
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=%d,"
                           "format=raw,file=%s", index, img);
    return qtest_init(args);
}

static void stop(QTestState *q)
{
    qtest_quit(q);
    unlink(img);
    g_free(img);
    img = NULL;
}

/* poll a register until (value & mask) == want, at most max_ns */
static bool wait_reg(QTestState *q, uint64_t a, int size, uint32_t mask,
                     uint32_t want, uint64_t max_ns)
{
    uint64_t t = 0;

    for (;;) {
        uint32_t v = size == 4 ? qtest_readl(q, a) : qtest_readw(q, a);

        if ((v & mask) == want) {
            return true;
        }
        if (t >= max_ns) {
            return false;
        }
        qtest_clock_step(q, 100 * US);
        t += 100 * US;
    }
}

static void clr(QTestState *q, uint64_t sd)
{
    qtest_writew(q, sd + NORINTSTS, 0xffff);
    qtest_writew(q, sd + ERRINTSTS, 0xffff);
}

/* ARGUMENT, then TRANSFER_MODE and COMMAND in one 32-bit write */
static uint16_t cmd(QTestState *q, uint64_t sd, unsigned idx, uint32_t arg,
                    unsigned fl, unsigned trnmod)
{
    qtest_writel(q, sd + ARGUMENT, arg);
    qtest_writel(q, sd + TRNMOD, ((idx << 8 | fl) << 16) | trnmod);
    return qtest_readw(q, sd + NORINTSTS);
}

/* internal clock, then the SD clock with divider field div (bits 15:8) */
static void clock_on(QTestState *q, uint64_t sd, uint16_t div)
{
    qtest_writew(q, sd + CLKCON, div | CC_INT_CLK_ENA);
    g_assert_true(wait_reg(q, sd + CLKCON, 2, CC_INT_CLK_STB,
                           CC_INT_CLK_STB, 150 * MS));
    qtest_writew(q, sd + CLKCON, div | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
}

/* SD clock off, then on again at the new divider */
static void clock_set(QTestState *q, uint64_t sd, uint16_t div)
{
    qtest_writew(q, sd + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, sd, div);
}

static void host_up(QTestState *q, uint64_t sd, uint8_t pwr)
{
    qtest_writeb(q, sd + PWRCON, pwr);
    clock_on(q, sd, 0);
    qtest_writew(q, sd + NORINTSTSEN, 0x7fff);
    qtest_writew(q, sd + ERRINTSTSEN, 0x7fff);
}

/* the eMMC on MMCSD0 to transfer state, RCA 1, 1-bit bus, legacy timing */
static void emmc_up(QTestState *q)
{
    int i;

    host_up(q, SD0, 0x0b);                  /* 1.8 V, bus power */
    cmd(q, SD0, 0, 0, 0, 0);
    for (i = 0; i < 100; i++) {
        clr(q, SD0);
        cmd(q, SD0, 1, 0x40000080, R3, 0);
        if (qtest_readl(q, SD0 + RSP0) & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, MS);
    }
    g_assert_cmpint(i, <, 100);
    cmd(q, SD0, 2, 0, R2, 0);
    cmd(q, SD0, 3, RCA, R1, 0);
    cmd(q, SD0, 7, RCA, R1B, 0);
    clr(q, SD0);
}

/* CMD6 WRITE_BYTE of EXT_CSD[index]; returns the following CMD13 status */
static uint32_t emmc_switch(QTestState *q, unsigned index, unsigned value)
{
    clr(q, SD0);
    cmd(q, SD0, 6, 0x03000000 | index << 16 | value << 8, R1B, 0);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + RSP0) & 0x80, ==, 0);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 13, RCA, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    return qtest_readl(q, SD0 + RSP0);
}

/* EXT_CSD byte i (CMD8 SEND_EXT_CSD through DATA_PORT) */
static uint8_t ext_csd(QTestState *q, unsigned i)
{
    uint32_t w[128];

    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 8, 0, R1 | DATA, TM_READ);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    for (int n = 0; n < 128; n++) {
        w[n] = qtest_readl(q, SD0 + BDATA);
    }
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    clr(q, SD0);
    return w[i / 4] >> (8 * (i % 4));
}

/* CMD17 of block blk (byte address: a small card), compared with the image */
static void read_check(QTestState *q, uint64_t sd, unsigned blk)
{
    clr(q, sd);
    qtest_writel(q, sd + BLKSIZE, 0x00010200);
    cmd(q, sd, 17, blk * 512, R1 | DATA, TM_READ);
    g_assert_true(wait_reg(q, sd + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    for (unsigned i = 0; i < 512; i += 4) {
        uint64_t o = blk * 512ULL + i;
        uint32_t want = pat(o) | pat(o + 1) << 8 | pat(o + 2) << 16 |
                        (uint32_t)pat(o + 3) << 24;

        g_assert_cmphex(qtest_readl(q, sd + BDATA), ==, want);
    }
    g_assert_true(wait_reg(q, sd + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, sd + ERRINTSTS), ==, 0);
    clr(q, sd);
}

/*
 * 12.3.6.1.1: MMCSD0's eMMC 5.1 card and the legacy MMC
 * SDR mode: HS_TIMING 0, HIGH_SPEED_ENA 0, SDCLK 25 MHz (200 MHz base,
 * divider field 4: 200 / (2 * 4)); data at 1, 4 and 8 bits (EXT_CSD
 * BUS_WIDTH 0, 1, 2 with HOST_CONTROL1 DATA_WIDTH / EXT_DATA_WIDTH)
 */
static void test_emmc_legacy_sdr(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);

    emmc_up(q);
    g_assert_cmpuint(ext_csd(q, 192), ==, 8);       /* EXT_CSD_REV 5.1 */
    clock_set(q, SD0, 0x0400);                      /* 25 MHz */
    qtest_writeb(q, SD0 + HOSTCTL1, 0);
    read_check(q, SD0, 3);                          /* 1 bit */
    g_assert_cmphex(emmc_switch(q, 183, 1) & 0x80, ==, 0);
    qtest_writeb(q, SD0 + HOSTCTL1, HC1_4BIT);
    read_check(q, SD0, 4);                          /* 4 bits */
    g_assert_cmphex(emmc_switch(q, 183, 2) & 0x80, ==, 0);
    qtest_writeb(q, SD0 + HOSTCTL1, HC1_8BIT);
    read_check(q, SD0, 5);                          /* 8 bits */
    g_assert_cmpuint(ext_csd(q, 185), ==, 0);       /* HS_TIMING legacy */
    g_assert_cmpuint(ext_csd(q, 183), ==, 2);
    stop(q);
}

/*
 * 12.3.6.1.1: High Speed SDR at 8 and 1 bits: HS_TIMING 1,
 * HIGH_SPEED_ENA, SDCLK 50 MHz (the 4-bit case is
 * /j784s4-mmcsd-doc/emmc/hs-sdr)
 */
static void test_emmc_hs_sdr_widths(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);

    emmc_up(q);
    g_assert_cmphex(emmc_switch(q, 185, 1) & 0x80, ==, 0);  /* HS_TIMING */
    clock_set(q, SD0, 0x0200);                      /* 50 MHz */
    g_assert_cmphex(emmc_switch(q, 183, 2) & 0x80, ==, 0);  /* 8 bits */
    qtest_writeb(q, SD0 + HOSTCTL1, HC1_HS | HC1_8BIT);
    read_check(q, SD0, 6);
    g_assert_cmphex(emmc_switch(q, 183, 0) & 0x80, ==, 0);  /* 1 bit */
    qtest_writeb(q, SD0 + HOSTCTL1, HC1_HS);
    read_check(q, SD0, 7);
    g_assert_cmpuint(ext_csd(q, 185), ==, 1);
    g_assert_cmpuint(ext_csd(q, 183), ==, 0);
    stop(q);
}

/*
 * 12.3.6.1.1: High Speed DDR at 4 bits: HS_TIMING 1, EXT_CSD
 * BUS_WIDTH 5 (4-bit DDR), HOST_CONTROL1 DATA_WIDTH and HIGH_SPEED_ENA,
 * HOST_CONTROL2 1.8 V and UHS_MODE_SELECT DDR50, SDCLK 50 MHz (the
 * 8-bit case is /j784s4-mmc-behav/emmc/ddr52)
 */
static void test_emmc_ddr_4bit(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);

    emmc_up(q);
    g_assert_cmphex(emmc_switch(q, 185, 1) & 0x80, ==, 0);  /* HS */
    g_assert_cmphex(emmc_switch(q, 183, 5) & 0x80, ==, 0);  /* 4-bit DDR */
    qtest_writeb(q, SD0 + HOSTCTL1, HC1_HS | HC1_4BIT);
    qtest_writew(q, SD0 + HOSTCTL2, 0x000c);        /* 1.8 V, DDR50 */
    clock_set(q, SD0, 0x0200);                      /* 50 MHz */
    read_check(q, SD0, 8);
    read_check(q, SD0, 9);
    g_assert_cmpuint(ext_csd(q, 183), ==, 5);
    g_assert_cmphex(qtest_readw(q, SD0 + HOSTCTL2) & 0xf, ==, 0xc);
    stop(q);
}

/*
 * 12.3.6.1.1: HS200 at 4 bits: EXT_CSD BUS_WIDTH 1, HS_TIMING 2,
 * HOST_CONTROL2 1.8 V and SDR104, SDCLK 200 MHz with the PHY's DLL
 * (FRQSEL 0) locked and receive tap 8; CMD21 returns the 64-byte 4-bit
 * tuning block (JESD84-B51: the 4-bit pattern of SD 3.01 table 4-2); data
 * then reads in HS200 (the 8-bit HS200 case is in
 * /j784s4-mmc-behav/emmc/hs400)
 */
static void test_emmc_hs200_4bit(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);
    uint32_t w[16];

    emmc_up(q);
    g_assert_cmphex(emmc_switch(q, 183, 1) & 0x80, ==, 0);  /* 4 bits */
    qtest_writeb(q, SD0 + HOSTCTL1, HC1_4BIT);
    g_assert_cmphex(emmc_switch(q, 185, 2) & 0x80, ==, 0);  /* HS200 */
    qtest_writew(q, SD0 + HOSTCTL2, 0x000b);        /* 1.8 V, SDR104 */
    clock_set(q, SD0, 0);                           /* 200 MHz */
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010001);   /* PDB, EN_RTRIM */
    qtest_clock_step(q, 10 * US);
    qtest_writel(q, SS0 + PHY_CTRL5, 0);            /* FRQSEL 200 MHz */
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010003);   /* ENDLL */
    g_assert_true(wait_reg(q, SS0 + PHY_STAT1, 4, ST1_DLLRDY, ST1_DLLRDY,
                           100 * MS));
    qtest_writel(q, SS0 + PHY_CTRL4, 0x200);        /* ITAPCHGWIN */
    qtest_writel(q, SS0 + PHY_CTRL4, 0x308);        /* ITAPDLYENA, tap 8 */
    qtest_writel(q, SS0 + PHY_CTRL4, 0x108);

    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010040);     /* 64 bytes */
    cmd(q, SD0, 21, 0, R1 | DATA, TM_READ);         /* SEND_TUNING_BLOCK */
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    for (int i = 0; i < 16; i++) {
        w[i] = qtest_readl(q, SD0 + BDATA);
    }
    g_assert_cmphex(w[0], ==, 0x00ff0fff);          /* ff 0f ff 00 */
    g_assert_cmphex(w[1], ==, 0xccc3fc0f);          /* 0f fc c3 cc */
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    read_check(q, SD0, 10);
    g_assert_cmpuint(ext_csd(q, 185), ==, 2);
    g_assert_cmpuint(ext_csd(q, 183), ==, 1);
    stop(q);
}

/*
 * 12.3.6.2 Table 12-288, CLK: the card clock goes out only with
 * CLOCK_CONTROL SD_CLK_EN: a command written while it is 0 does not go
 * out (no Command Complete, no error); with the clock on again the same
 * command completes
 */
static void test_clk_gate(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);

    emmc_up(q);
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clr(q, SD0);
    cmd(q, SD0, 13, RCA, R1, 0);
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB |
                 CC_SD_CLK_ENA);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 13, RCA, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    stop(q);
}

/*
 * 12.3.6.1.1: MMCSD1's SD card in Default Speed: the bus at
 * 3.3 V (POWER_CONTROL SD_BUS_VOLTAGE 111b), SDCLK 25 MHz; ACMD51 reads
 * the SCR: SD_SPEC 2 with SD_SPEC3 1 (Physical Layer 3.0x), bus widths 1
 * and 4; then a block of the image
 */
static void test_sd_default_speed_scr(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024);
    uint32_t rca, w0;
    int i;

    qtest_writel(q, SS1 + PHY_CTRL1, 0);            /* pads to MMCSD1 */
    host_up(q, SD1, 0x0f);                          /* 3.3 V, power */
    clock_set(q, SD1, 0x8000);                      /* base / 256 */
    cmd(q, SD1, 0, 0, 0, 0);
    cmd(q, SD1, 8, 0x1aa, R1, 0);
    for (i = 0; i < 100; i++) {
        clr(q, SD1);
        cmd(q, SD1, 55, 0, R1, 0);
        clr(q, SD1);
        cmd(q, SD1, 41, 0x40300000, R3, 0);
        if (qtest_readl(q, SD1 + RSP0) & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    g_assert_cmpint(i, <, 100);
    cmd(q, SD1, 2, 0, R2, 0);
    clr(q, SD1);
    cmd(q, SD1, 3, 0, R1, 0);
    rca = qtest_readl(q, SD1 + RSP0) & 0xffff0000u;
    g_assert_cmphex(rca, !=, 0);
    cmd(q, SD1, 7, rca, R1B, 0);
    clock_set(q, SD1, 0x0400);                      /* 25 MHz */
    g_assert_cmphex(qtest_readb(q, SD1 + PWRCON), ==, 0x0f);
    g_assert_cmphex(qtest_readb(q, SD1 + HOSTCTL1) & HC1_HS, ==, 0);

    clr(q, SD1);
    cmd(q, SD1, 55, rca, R1, 0);
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010008);     /* 8 bytes */
    g_assert_cmphex(cmd(q, SD1, 51, 0, R1 | DATA, TM_READ) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    w0 = qtest_readl(q, SD1 + BDATA);               /* SCR bytes 0-3 */
    qtest_readl(q, SD1 + BDATA);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(w0 & 0xff, ==, 0x02);           /* SCR 1.0, SD_SPEC 2 */
    g_assert_cmphex((w0 >> 8) & 0x0f, ==, 0x5);     /* 1 and 4 bits */
    g_assert_cmphex((w0 >> 23) & 1, ==, 1);         /* SD_SPEC3 */
    read_check(q, SD1, 2);
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mmcsd-t2a/emmc/legacy-sdr", test_emmc_legacy_sdr);
    qtest_add_func("/j784s4-mmcsd-t2a/emmc/hs-sdr-widths",
                   test_emmc_hs_sdr_widths);
    qtest_add_func("/j784s4-mmcsd-t2a/emmc/ddr-4bit", test_emmc_ddr_4bit);
    qtest_add_func("/j784s4-mmcsd-t2a/emmc/hs200-4bit", test_emmc_hs200_4bit);
    qtest_add_func("/j784s4-mmcsd-t2a/lines/clk-gate", test_clk_gate);
    qtest_add_func("/j784s4-mmcsd-t2a/sd/default-speed-scr",
                   test_sd_default_speed_scr);
    return g_test_run();
}
