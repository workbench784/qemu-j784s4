/*
 * QTest for an eMMC 5.0 configured by -global emmc.<prop> (made-up MID 0x42,
 * OID 0x51, PNM QEMU01) on main_sdhci0 of the j784s4-evm machine: its CID
 * (CMD2) and EXT_CSD (CMD8) through the SDHCI, with a small image and with
 * the full size (sparse), where CMD21 (8-bit tuning block) and TRIM too;
 * CMD5 sleep and awake, and CMD0 from sleep.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define SDHCI0_BASE         0x04f80000ULL
#define SDHC_ARGUMENT2      0x00
#define SDHC_BLKSIZE        0x04
#define SDHC_ARGUMENT       0x08
#define SDHC_TRNMOD         0x0c    /* and CMDREG at 0x0e */
#define SDHC_RSPREG0        0x10
#define SDHC_BDATA          0x20
#define SDHC_PRNSTS         0x24
#define SDHC_PWRCON         0x29
#define SDHC_CLKCON         0x2c
#define SDHC_NORINTSTS      0x30
#define SDHC_ERRINTSTS      0x32
#define SDHC_NORINTSTSEN    0x34
#define SDHC_ERRINTSTSEN    0x36
#define SDHC_CAPAB          0x40
#define SDHC_HCVER          0xfe
#define SDHC_NIS_CMDCMP     0x0001
#define SDHC_NIS_RBUFRDY    0x0020
#define SDHC_NIS_ERR        0x8000
#define SDHC_EIS_CMDTIMEOUT 0x0001
#define SDHC_CARD_PRESENT   (1u << 16)

#define BOOT_SIZE           (128 * 128 * 1024)  /* 16 MiB */
#define RPMB_SIZE           (2 * 1024 * 1024)
#define SMALL_USER_SIZE     (1024 * 1024)
#define FULL_SEC_COUNT      0x02000000ULL       /* 16 GiB */
#define EXT_CSD_RPMB_MULT   168
#define EXT_CSD_SEC_CNT     212
#define EXT_CSD_BOOT_MULT   226

/* CMDREG flags: response type, CRC and index checks, data present */
#define EMMC_ARGS \
    "-global emmc.boot-partition-size=16777216 " \
    "-global emmc.rpmb-partition-size=2097152 -global emmc.cid-mid=0x42 " \
    "-global emmc.cid-oid=0x51 -global emmc.cid-pnm=QEMU01 " \
    "-global emmc.ext-csd-rev=7 -global emmc.card-type=0x17 " \
    "-global emmc.sec-feature-support=0x15 "

#define CMD_R136            0x09
#define CMD_R48             0x02
#define CMD_R1              0x1a
#define CMD_R1_DATA         0x3a
/* TRNMOD bits */
#define TRNS_BLK_CNT_EN     0x0002
#define TRNS_ACMD23         0x0008
#define TRNS_READ           0x0010
#define TRNS_MULTI          0x0020

static uint32_t sdhci_cmd(QTestState *qts, uint64_t base, unsigned idx,
                          uint32_t arg, unsigned flags)
{
    uint16_t sts;

    qtest_writel(qts, base + SDHC_ARGUMENT, arg);
    qtest_writel(qts, base + SDHC_TRNMOD,
                 ((idx << 8 | flags) << 16) | (flags & 0x20 ? TRNS_READ : 0));
    sts = qtest_readw(qts, base + SDHC_NORINTSTS);
    g_assert_cmphex(sts & (SDHC_NIS_CMDCMP | SDHC_NIS_ERR), ==,
                    SDHC_NIS_CMDCMP);
    qtest_writew(qts, base + SDHC_NORINTSTS, SDHC_NIS_CMDCMP);
    return qtest_readl(qts, base + SDHC_RSPREG0);
}

static uint32_t sdhci0_cmd(QTestState *qts, unsigned idx, uint32_t arg,
                           unsigned flags)
{
    return sdhci_cmd(qts, SDHCI0_BASE, idx, arg, flags);
}

/* Card identified (CID returned) and up to Transfer state, then EXT_CSD */
static void sdhci0_cid_ext_csd(QTestState *qts, bool sector_mode,
                               uint8_t *cid, uint8_t *ext_csd)
{
    uint32_t r;

    g_assert_cmphex(qtest_readl(qts, SDHCI0_BASE + SDHC_PRNSTS) &
                    SDHC_CARD_PRESENT, ==, SDHC_CARD_PRESENT);
    qtest_writeb(qts, SDHCI0_BASE + SDHC_PWRCON, 0x0b);  /* 1.8 V, on */
    qtest_writew(qts, SDHCI0_BASE + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI0_BASE + SDHC_CLKCON, 0x0007);
    qtest_writel(qts, SDHCI0_BASE + SDHC_NORINTSTSEN, 0xffffffff);

    sdhci0_cmd(qts, 0, 0, 0);                           /* GO_IDLE */
    sdhci0_cmd(qts, 1, 0, CMD_R48);                     /* inquiry */
    r = sdhci0_cmd(qts, 1, 0x40000080, CMD_R48);
    g_assert_cmphex(r, ==, sector_mode ? 0xc0ffff80 : 0x80ffff80);
    sdhci0_cmd(qts, 2, 0, CMD_R136);                    /* ALL_SEND_CID */
    /* CID bits 127:8 in RSPREG0-3 bits 119:0, CID[0] the MSB */
    for (int i = 0; i < 4; i++) {
        uint32_t w = qtest_readl(qts, SDHCI0_BASE + SDHC_RSPREG0 + 4 * i);

        for (int j = 0; j < 4; j++) {
            int k = 4 * i + j;          /* response byte */

            if (k < 15) {
                cid[14 - k] = w >> (8 * j);
            }
        }
    }
    sdhci0_cmd(qts, 3, 0x00010000, CMD_R1);             /* SET_RCA 1 */
    sdhci0_cmd(qts, 7, 0x00010000, CMD_R1);             /* SELECT */

    qtest_writew(qts, SDHCI0_BASE + SDHC_BLKSIZE, 512);
    qtest_writew(qts, SDHCI0_BASE + SDHC_BLKSIZE + 2, 1);
    sdhci0_cmd(qts, 8, 0, CMD_R1_DATA);                 /* SEND_EXT_CSD */
    for (int i = 0; i < 100 &&
         !(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) & SDHC_NIS_RBUFRDY);
         i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) &
                    SDHC_NIS_RBUFRDY, ==, SDHC_NIS_RBUFRDY);
    for (int i = 0; i < 512; i += 4) {
        uint32_t w = qtest_readl(qts, SDHCI0_BASE + SDHC_BDATA);

        ext_csd[i] = w;
        ext_csd[i + 1] = w >> 8;
        ext_csd[i + 2] = w >> 16;
        ext_csd[i + 3] = w >> 24;
    }
}

/* Read one data block of len bytes from the buffer port after a command */
static void sdhci0_read_block(QTestState *qts, uint8_t *buf, unsigned len)
{
    for (int i = 0; i < 100 &&
         !(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) & SDHC_NIS_RBUFRDY);
         i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) &
                    SDHC_NIS_RBUFRDY, ==, SDHC_NIS_RBUFRDY);
    for (unsigned i = 0; i < len; i += 4) {
        stl_le_p(buf + i, qtest_readl(qts, SDHCI0_BASE + SDHC_BDATA));
    }
}

/*
 * In Transfer state: an 8-bit bus (CMD6 BUS_WIDTH 2, HS_TIMING 2 HS200),
 * then CMD21 returns JEDEC's 128-byte 8-bit tuning block; then TRIM
 * (CMD35/36, CMD38 argument 1) of user sectors 0-7.
 */
static void sdhci0_tuning_trim(QTestState *qts)
{
    static const uint8_t pattern8_head[16] = {
        0xff, 0xff, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00,
        0xff, 0xff, 0xcc, 0xcc, 0xcc, 0x33, 0xcc, 0xcc,
    };
    uint8_t blk[128];

    sdhci0_cmd(qts, 6, 0x03b70200, CMD_R1);             /* BUS_WIDTH 8 */
    sdhci0_cmd(qts, 6, 0x03b90200, CMD_R1);             /* HS_TIMING HS200 */
    qtest_writew(qts, SDHCI0_BASE + SDHC_NORINTSTS, 0xffff);
    qtest_writew(qts, SDHCI0_BASE + SDHC_BLKSIZE, 128);
    sdhci0_cmd(qts, 21, 0, CMD_R1_DATA);                /* SEND_TUNING */
    sdhci0_read_block(qts, blk, sizeof(blk));
    g_assert_cmpmem(blk, 16, pattern8_head, 16);
    g_assert_cmphex(blk[127], ==, 0xee);

    sdhci0_cmd(qts, 35, 0, CMD_R1);
    sdhci0_cmd(qts, 36, 7, CMD_R1);
    sdhci0_cmd(qts, 38, 1, CMD_R1);                     /* TRIM */
    /* CMD13: no error bits (31:19), back in Transfer state (4) */
    g_assert_cmphex(sdhci0_cmd(qts, 13, 0x00010000, CMD_R1) & 0xfff81e00,
                    ==, 4 << 9);
}

static void check_emmc(uint64_t user_size, bool sector_mode)
{
    g_autofree char *img = NULL;
    uint8_t cid[15], ext_csd[512], buf[4096];
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("j784s4-emmc-XXXXXX.img", &img, NULL);
    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 2 * BOOT_SIZE + RPMB_SIZE + user_size) == 0);
    /* a pattern in the user area's first 4 KiB, for TRIM to take away */
    memset(buf, 0x5a, sizeof(buf));
    g_assert(pwrite(fd, buf, sizeof(buf), 2 * BOOT_SIZE + RPMB_SIZE) ==
             sizeof(buf));
    close(fd);
    qts = qtest_initf("-machine j784s4-evm " EMMC_ARGS
                      "-drive if=sd,index=0,format=raw,file=%s", img);
    sdhci0_cid_ext_csd(qts, sector_mode, cid, ext_csd);
    if (sector_mode) {
        sdhci0_tuning_trim(qts);
    }
    qtest_quit(qts);
    if (sector_mode) {
        uint8_t zero[sizeof(buf)] = { 0 };

        fd = open(img, O_RDONLY);
        g_assert(pread(fd, buf, sizeof(buf), 2 * BOOT_SIZE + RPMB_SIZE) ==
                 sizeof(buf));
        close(fd);
        g_assert_cmpmem(buf, sizeof(buf), zero, sizeof(zero));
    }
    unlink(img);

    g_assert_cmphex(cid[0], ==, 0x42);                  /* MID */      
    g_assert_cmphex(cid[1] & 3, ==, 1);                 /* CBX: BGA */
    g_assert_cmphex(cid[2], ==, 0x51);                  /* OID */
    g_assert_cmpmem(cid + 3, 6, "QEMU01", 6);           /* PNM */
    g_assert_cmphex(ext_csd[192], ==, 7);               /* EXT_CSD_REV 5.0 */
    g_assert_cmphex(ext_csd[196], ==, 0x17);            /* CARD_TYPE */
    g_assert_cmphex(ext_csd[231], ==, 0x15);            /* SEC_FEATURE: TRIM */
    g_assert_cmphex(ext_csd[EXT_CSD_BOOT_MULT], ==, 0x80);
    g_assert_cmphex(ext_csd[EXT_CSD_RPMB_MULT], ==, 0x10);
    if (sector_mode) {
        g_assert_cmphex(ldl_le_p(ext_csd + EXT_CSD_SEC_CNT), ==,
                        user_size / 512);
    }
}

static void test_small(void)
{
    check_emmc(SMALL_USER_SIZE, false);
}

/* A 16 GiB user area (a sparse file), in sector mode */
static void test_full_size(void)
{
    check_emmc(FULL_SEC_COUNT * 512, true);
}

/*
 * main_sdhci1 (the SD slot), empty: Host Control 1 bit 7 CD_SIG_SEL makes
 * bit 6 CD_TEST_LEVEL the card detect source; Card Inserted (bit 16)
 * follows it with the insertion and removal interrupts, Card Detect (bit
 * 18) stays the slot's (register workbook sheet 159 HOST_CONTROL1,
 * PRESENTSTATE).
 */
#define SDHCI1_BASE         0x04fb0000ULL
#define SDHC_HOSTCTL        0x28
#define SDHC_NIS_INSERT     0x0040
#define SDHC_NIS_REMOVE     0x0080
#define SDHC_CARD_DETECT    (1u << 18)

static void test_cd_test_level(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t b = SDHCI1_BASE;

    g_assert_cmphex(qtest_readl(qts, b + SDHC_PRNSTS) &
                    (SDHC_CARD_PRESENT | SDHC_CARD_DETECT), ==, 0);
    qtest_writew(qts, b + SDHC_NORINTSTSEN, SDHC_NIS_INSERT | SDHC_NIS_REMOVE);
    qtest_writeb(qts, b + SDHC_HOSTCTL, 0xc0);
    g_assert_cmphex(qtest_readl(qts, b + SDHC_PRNSTS) &
                    (SDHC_CARD_PRESENT | SDHC_CARD_DETECT), ==,
                    SDHC_CARD_PRESENT);
    g_assert_cmphex(qtest_readw(qts, b + SDHC_NORINTSTS) & SDHC_NIS_INSERT,
                    ==, SDHC_NIS_INSERT);
    qtest_writew(qts, b + SDHC_NORINTSTS, SDHC_NIS_INSERT);
    /* test level 0: removed */
    qtest_writeb(qts, b + SDHC_HOSTCTL, 0x80);
    g_assert_cmphex(qtest_readl(qts, b + SDHC_PRNSTS) & SDHC_CARD_PRESENT,
                    ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + SDHC_NORINTSTS) & SDHC_NIS_REMOVE,
                    ==, SDHC_NIS_REMOVE);
    qtest_writew(qts, b + SDHC_NORINTSTS, SDHC_NIS_REMOVE);
    /* inserted again, then back to the pin (empty): removed */
    qtest_writeb(qts, b + SDHC_HOSTCTL, 0xc0);
    g_assert_cmphex(qtest_readl(qts, b + SDHC_PRNSTS) & SDHC_CARD_PRESENT,
                    ==, SDHC_CARD_PRESENT);
    qtest_writeb(qts, b + SDHC_HOSTCTL, 0x00);
    g_assert_cmphex(qtest_readl(qts, b + SDHC_PRNSTS) & SDHC_CARD_PRESENT,
                    ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + SDHC_NORINTSTS) &
                    (SDHC_NIS_INSERT | SDHC_NIS_REMOVE), ==,
                    SDHC_NIS_INSERT | SDHC_NIS_REMOVE);
    /* the test level alone, without CD_SIG_SEL, does nothing */
    qtest_writeb(qts, b + SDHC_HOSTCTL, 0x40);
    g_assert_cmphex(qtest_readl(qts, b + SDHC_PRNSTS) & SDHC_CARD_PRESENT,
                    ==, 0);
    qtest_quit(qts);
}

/* A command the card may not answer: its ERRINTSTS, the status cleared */
static uint16_t sdhci0_cmd_err(QTestState *qts, unsigned idx, uint32_t arg,
                               unsigned flags)
{
    uint16_t err;

    qtest_writel(qts, SDHCI0_BASE + SDHC_ARGUMENT, arg);
    qtest_writel(qts, SDHCI0_BASE + SDHC_TRNMOD, (idx << 8 | flags) << 16);
    err = qtest_readw(qts, SDHCI0_BASE + SDHC_ERRINTSTS);
    qtest_writel(qts, SDHCI0_BASE + SDHC_NORINTSTS, 0xffffffff);
    return err;
}

/* From tran: CMD7 deselect (to stby), CMD5 sleep (to slp) */
static void sdhci0_sleep(QTestState *qts)
{
    uint32_t r;

    sdhci0_cmd(qts, 7, 0, 0);                           /* DESELECT */
    r = sdhci0_cmd(qts, 5, 0x00018000, CMD_R1);         /* SLEEP, RCA 1 */
    g_assert_cmpuint((r >> 9) & 0xf, ==, 3);            /* was stby */
}

/*
 * CMD5 sleep, then what the card answers asleep: nothing to CMD13, CMD0
 * back to idle (QEMU aborted in sd_mode() here, the guest's power-off),
 * CMD5 awake back to stby (ignored before)
 */
static void test_sleep_awake(void)
{
    g_autofree char *img = NULL;
    uint8_t cid[15], ext_csd[512];
    QTestState *qts;
    uint32_t r;
    int fd;

    fd = g_file_open_tmp("j784s4-emmc-XXXXXX.img", &img, NULL);
    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 2 * BOOT_SIZE + RPMB_SIZE + SMALL_USER_SIZE) == 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm " EMMC_ARGS
                      "-drive if=sd,index=0,format=raw,file=%s", img);
    sdhci0_cid_ext_csd(qts, false, cid, ext_csd);

    sdhci0_sleep(qts);
    g_assert_cmphex(sdhci0_cmd_err(qts, 13, 0x00010000, CMD_R1), ==,
                    SDHC_EIS_CMDTIMEOUT);               /* asleep: silent */
    sdhci0_cmd(qts, 0, 0, 0);                           /* GO_IDLE */
    /* identified again from idle (CMD1 ready, CID, RCA, EXT_CSD) */
    sdhci0_cid_ext_csd(qts, false, cid, ext_csd);
    g_assert_cmphex(cid[0], ==, 0x42);

    sdhci0_sleep(qts);
    r = sdhci0_cmd(qts, 5, 0x00010000, CMD_R1);         /* AWAKE */
    g_assert_cmpuint((r >> 9) & 0xf, ==, 10);           /* was slp */
    r = sdhci0_cmd(qts, 13, 0x00010000, CMD_R1);        /* SEND_STATUS */
    g_assert_cmpuint((r >> 9) & 0xf, ==, 3);            /* stby */

    qtest_quit(qts);
    unlink(img);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-emmc/cid-ext-csd", test_small);
    qtest_add_func("/j784s4-emmc/full-size", test_full_size);
    qtest_add_func("/j784s4-emmc/cd-test-level", test_cd_test_level);
    qtest_add_func("/j784s4-emmc/sleep-awake", test_sleep_awake);

    return g_test_run();
}
