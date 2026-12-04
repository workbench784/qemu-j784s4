/*
 * J784S4 MMCSD: the 12.3.6 statements no other list had a row for
 * (TRM 12.3.6 named per case).
 *
 * Written from TI's documents: TRM SPRUJ52E 12.3.6.4.1.1 (card detection),
 * 12.3.6.4.1.2.3 (SD clock frequency change), 12.3.6.4.1.9 (bus speed mode
 * of a locked card), 12.3.6.4.1.7.2.3 (ADMA transfer with response check),
 * 12.3.6.4.1.10.2 (Auto CMD12 error recovery); register workbook
 * J784S4_Registers_Public_20250808 sheets 160_MMCSD0 / 159_MMCSD1 (field
 * positions; ERROR_INTR_STS[8] on how long AUTOCMD_ERR_STS is valid). The
 * switch function command CMD6 and the lock command CMD42 are those of the
 * SD Physical Layer Specification 3.01, which TI names in 12.3.6.1.1.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SD0             0x04f80000ULL   /* MMCSD0 host controller */
#define SS0             0x04f88000ULL   /* MMCSD0 subsystem and PHY */
#define SD1             0x04fb0000ULL
#define SS1             0x04fb8000ULL

/* host controller (mmc_ctlcfg) */
#define BLKSIZE         0x04
#define ARGUMENT        0x08
#define TRNMOD          0x0c
#define RSP0            0x10
#define BDATA           0x20
#define PRNSTS          0x24
#define HOSTCTL1        0x28
#define PWRCON          0x29
#define CLKCON          0x2c
#define SWRST           0x2f
#define NORINTSTS       0x30
#define ERRINTSTS       0x32
#define NORINTSTSEN     0x34
#define ERRINTSTSEN     0x36
#define ACMDERR         0x3c
#define HOSTCTL2        0x3e
#define CAPAB_HI        0x44
#define ADMASYSADDR     0x58
#define PRESET(n)       (0x60 + 2 * (n))

/* subsystem (mmc_ss) */
#define CTL_CFG_3       0x018
#define PHY_CTRL1       0x100

/* CLOCK_CONTROL */
#define CC_INT_CLK_ENA  0x0001
#define CC_INT_CLK_STB  0x0002
#define CC_SD_CLK_ENA   0x0004

/* HOST_CONTROL2 */
#define H2_V18          0x0008
#define H2_PRESET_ENA   0x8000

/* NORMAL_INTR_STS / ERROR_INTR_STS */
#define NI_CMD          0x0001
#define NI_XFER         0x0002
#define NI_BWR          0x0010
#define NI_BRR          0x0020
#define NI_INS          0x0040
#define NI_REM          0x0080
#define NI_ERR          0x8000
#define EI_CMD_TIMEOUT  0x0001
#define EI_DATA_TIMEOUT 0x0010
#define EI_DATA_CRC     0x0020
#define EI_AUTO_CMD     0x0100

/* AUTOCMD_ERR_STS */
#define AE_NOT_EXEC     0x0001
#define AE_TIMEOUT      0x0002

/* PRESENTSTATE */
#define PS_CARD_INS     (1u << 16)

/* COMMAND low byte */
#define R1              0x1a
#define R1B             0x1b
#define R2              0x09
#define R3              0x02            /* 48 bit, no CRC or index check */
#define DATA            0x20
#define ABORT           0xc0

/* TRANSFER_MODE */
#define TM_DMA          0x0001
#define TM_BCNT         0x0002
#define TM_ACMD12       0x0004
#define TM_READ         0x0010
#define TM_MULTI        0x0020
#define TM_RESP_CHK     0x0080          /* RESP_ERR_CHK_ENA, RESP_TYPE 0 R1 */
#define TM_RESP_INT_DIS 0x0100          /* RESP_INTR_DIS */

/* ADMA2 32-bit descriptor: attribute, length (31:16), address */
#define AD_VALID        0x01u
#define AD_END          0x02u
#define AD_TRAN         0x20u

#define RAM_BUF         0x90000000ULL   /* DDR */
#define RAM_DESC        0x90100000ULL

#define US              1000ULL
#define MS              (1000 * US)
#define RCA             0x00010000u     /* the eMMC's, given by CMD3 */

static char *img;

/*
 * Where the eMMC's user area starts in the image: the EVM's eMMC (index 0)
 * has two 4 MiB boot partitions in front of it (j784s4-evm.c, no RPMB;
 * QEMU's emmc puts them at the image's start); an SD card's image (index
 * 1) is its user area
 */
#define EMMC_USER_OFF   (8 * 1024 * 1024)

/* the byte at offset o of the eMMC's user area */
static uint8_t pat(uint64_t o)
{
    return (uint8_t)(o * 3 + (o >> 9) * 17 + 5);
}

static QTestState *start_img(int index, uint64_t size)
{
    int fd = g_file_open_tmp("j784s4-mmcsd-t4-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, size) == 0);
    if (index == 0) {
        uint8_t b[512];

        for (unsigned blk = 0; blk < 64; blk++) {
            for (unsigned i = 0; i < 512; i++) {
                b[i] = pat(blk * 512ULL + i);
            }
            g_assert(pwrite(fd, b, 512, EMMC_USER_OFF + blk * 512) == 512);
        }
    }
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=%d,"
                           "format=raw,file=%s", index, img);
    return qtest_init(args);
}

static void stop(QTestState *q)
{
    qtest_quit(q);
    if (img) {
        unlink(img);
        g_free(img);
        img = NULL;
    }
}

/* poll a register until (value & mask) == want, at most max_ns */
static bool wait_reg(QTestState *q, uint64_t a, int size, uint32_t mask,
                     uint32_t want, uint64_t max_ns)
{
    uint64_t t = 0;

    for (;;) {
        uint32_t v = size == 4 ? qtest_readl(q, a) :
                     size == 2 ? qtest_readw(q, a) : qtest_readb(q, a);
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

/* internal clock (12.3.6.4.1.2.1), then SD clock (12.3.6.4.1.2.2) */
static void clock_on(QTestState *q, uint64_t sd, uint16_t div)
{
    qtest_writew(q, sd + CLKCON, div | CC_INT_CLK_ENA);
    g_assert_true(wait_reg(q, sd + CLKCON, 2, CC_INT_CLK_STB,
                           CC_INT_CLK_STB, 150 * MS));
    qtest_writew(q, sd + CLKCON, div | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
}

static void host_up(QTestState *q, uint64_t sd, uint8_t pwr)
{
    qtest_writeb(q, sd + PWRCON, pwr);
    clock_on(q, sd, 0);
    qtest_writew(q, sd + NORINTSTSEN, 0x7fff);
    qtest_writew(q, sd + ERRINTSTSEN, 0x7fff);
}

/* CMD13: the card's R1 status, read with no error */
static uint32_t card_status(QTestState *q, uint64_t sd, uint32_t rca)
{
    clr(q, sd);
    g_assert_cmphex(cmd(q, sd, 13, rca, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    return qtest_readl(q, sd + RSP0);
}

static unsigned card_state(QTestState *q, uint64_t sd, uint32_t rca)
{
    return (card_status(q, sd, rca) >> 9) & 0xf;
}

/* the eMMC on MMCSD0 to transfer state, RCA 1, 512-byte blocks */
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
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 2, 0, R2, 0) & (NI_CMD | NI_ERR), ==, NI_CMD);
    cmd(q, SD0, 3, RCA, R1, 0);
    cmd(q, SD0, 7, RCA, R1B, 0);
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    clr(q, SD0);
}

/* MMCSD1's SD card to transfer state; returns its RCA (bits 31:16) */
static uint32_t sd_up(QTestState *q)
{
    uint32_t rca;
    int i;

    qtest_writel(q, SS1 + PHY_CTRL1, 0);            /* pads to MMCSD1 */
    host_up(q, SD1, 0x0f);                          /* 3.3 V, power */
    qtest_writew(q, SD1 + CLKCON, CC_INT_CLK_ENA);
    clock_on(q, SD1, 0x8000);                       /* base / 256 */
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
    clr(q, SD1);
    return rca;
}

/* one 512-byte block out of MMCSD0's buffer, compared with image block blk */
static void read_block(QTestState *q, unsigned blk)
{
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    qtest_writew(q, SD0 + NORINTSTS, NI_BRR);
    for (unsigned i = 0; i < 512; i += 4) {
        uint32_t w = qtest_readl(q, SD0 + BDATA);
        uint64_t o = blk * 512ULL + i;
        uint32_t want = pat(o) | pat(o + 1) << 8 | pat(o + 2) << 16 |
                        (uint32_t)pat(o + 3) << 24;

        g_assert_cmphex(w, ==, want);
    }
}

static bool mem_is_image(QTestState *q, uint64_t a, unsigned blk,
                         unsigned len)
{
    g_autofree uint8_t *b = g_malloc(len);

    qtest_memread(q, a, b, len);
    for (unsigned i = 0; i < len; i++) {
        if (b[i] != pat(blk * 512ULL + i)) {
            return false;
        }
    }
    return true;
}

/* the host's "inject-error": the faults the next command meets */
static void inject(QTestState *q, unsigned bits)
{
    qobject_unref(qtest_qmp_assert_success_ref(q,
        "{'execute': 'qom-set', 'arguments': {'path': "
        "'/machine/soc/main_sdhci0', 'property': 'inject-error', "
        "'value': %u}}", bits));
}

/* the same on MMCSD1 */
static void inject1(QTestState *q, unsigned bits)
{
    qobject_unref(qtest_qmp_assert_success_ref(q,
        "{'execute': 'qom-set', 'arguments': {'path': "
        "'/machine/soc/main_sdhci1', 'property': 'inject-error', "
        "'value': %u}}", bits));
}

/* ---- 12.3.6.4.1.1 card detection ---- */

/*
 * Card detection needs the CARD_INSERTION and CARD_REMOVAL status
 * enables (step 1): with both 0 an insertion and a removal change Card
 * Inserted and set neither status, and enabling them afterwards brings no
 * late event; with both 1 the same insertion sets CARD_INSERTION. MMCSD1,
 * Card Inserted from the card detect test level (HOST_CONTROL1 CD_SIG_SEL,
 * CD_TEST_LEVEL).
 */
static void test_cd_status_enables_off(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writew(q, SD1 + NORINTSTSEN, 0);
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);          /* level 0: no card */
    g_assert_true(wait_reg(q, SD1 + PRNSTS, 4, PS_CARD_INS, 0, 100 * MS));
    clr(q, SD1);
    /* insertion */
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);
    g_assert_true(wait_reg(q, SD1 + PRNSTS, 4, PS_CARD_INS, PS_CARD_INS,
                           100 * MS));
    qtest_clock_step(q, 100 * MS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_INS | NI_REM), ==,
                    0);
    /* removal */
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);
    g_assert_true(wait_reg(q, SD1 + PRNSTS, 4, PS_CARD_INS, 0, 100 * MS));
    qtest_clock_step(q, 100 * MS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_INS | NI_REM), ==,
                    0);
    /* the enables now: nothing of the two changes is reported late */
    qtest_writew(q, SD1 + NORINTSTSEN, NI_INS | NI_REM);
    qtest_clock_step(q, 100 * MS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_INS | NI_REM), ==,
                    0);
    /* with the enables the same insertion is an event */
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_INS | NI_REM, NI_INS,
                           100 * MS));
    g_assert_cmphex(qtest_readl(q, SD1 + PRNSTS) & PS_CARD_INS, ==,
                    PS_CARD_INS);
    qtest_quit(q);
}

/* ---- 12.3.6.4.1.2.3 SD clock frequency change ---- */

/*
 * With PRESET_VALUE_ENA 0 the clock parameters are the ones the
 * driver wrote to CLOCK_CONTROL (step 3): a new UHS_MODE_SELECT leaves
 * SDCLK_FRQSEL (15:8), its upper bits (7:6) and CLKGEN_SEL (5) as
 * written. With PRESET_VALUE_ENA 1 the same selection replaces them by
 * the mode's Preset Value, and the driver's next write holds again once
 * the enable is back at 0. MMCSD0 with a Clock Multiplier (subsystem
 * CTL_CFG_3 bits 23:16), so that CLKGEN_SEL is R/W.
 */
#define MY_CLK          0x12a0  /* FRQSEL 0x12, upper bits 2, CLKGEN_SEL 1 */
#define MY_CLK_AS_PRESET 0x0612 /* the same in a Preset Value's 10:0 */

static void test_clock_preset_off(void)
{
    static const uint8_t preset_of_uhs[4] = { 3, 4, 5, 6 };
    QTestState *q = start_img(0, 24 * 1024 * 1024);
    uint32_t c3 = qtest_readl(q, SS0 + CTL_CFG_3);
    uint16_t p, cc;

    qtest_writel(q, SS0 + CTL_CFG_3, (c3 & ~0x00ff0000u) | 0x00010000u);
    g_assert_cmphex((qtest_readl(q, SD0 + CAPAB_HI) >> 16) & 0xff, ==, 1);
    clock_on(q, SD0, MY_CLK);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & 0xffe0, ==, MY_CLK);
    /* SDR104 (HS200), SDR50, SDR25, SDR12 at 1.8 V: nothing changes */
    for (int uhs = 3; uhs >= 0; uhs--) {
        qtest_writew(q, SD0 + HOSTCTL2, H2_V18 | uhs);
        g_assert_cmphex(qtest_readw(q, SD0 + HOSTCTL2) & (H2_PRESET_ENA | 7),
                        ==, uhs);
        g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & 0xffe0, ==, MY_CLK);
        /* the mode's Preset Value is another setting than the driver's */
        g_assert_cmphex(qtest_readw(q, SD0 + PRESET(preset_of_uhs[uhs])) &
                        0x07ff, !=, MY_CLK_AS_PRESET);
    }
    /* PRESET_VALUE_ENA 1: the host takes the Preset Value of SDR104 */
    qtest_writew(q, SD0 + HOSTCTL2, H2_PRESET_ENA | H2_V18 | 3);
    p = qtest_readw(q, SD0 + PRESET(6));
    cc = qtest_readw(q, SD0 + CLKCON);
    g_assert_cmphex(cc >> 8, ==, p & 0xff);
    g_assert_cmphex((cc >> 6) & 3, ==, (p >> 8) & 3);
    g_assert_cmphex((cc >> 5) & 1, ==, (p >> 10) & 1);
    g_assert_cmphex(cc & 0xffe0, !=, MY_CLK);
    /* back at 0: the driver's write is the setting, a new mode keeps it */
    qtest_writew(q, SD0 + HOSTCTL2, H2_V18 | 3);
    qtest_writew(q, SD0 + CLKCON, MY_CLK | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & 0xffe0, ==, MY_CLK);
    qtest_writew(q, SD0 + HOSTCTL2, H2_V18 | 2);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & 0xffe0, ==, MY_CLK);
    stop(q);
}

/* ---- 12.3.6.4.1.9 changing the bus speed mode ---- */

/* CMD42 with a 6-byte block: flags, password length 4, "abcd" */
static void sd_lock_cmd(QTestState *q, uint8_t flags)
{
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010006);
    g_assert_cmphex(cmd(q, SD1, 42, 0, R1 | DATA, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BWR, NI_BWR, 10 * MS));
    qtest_writel(q, SD1 + BDATA, flags | 0x04u << 8 | 'a' << 16 |
                 (uint32_t)'b' << 24);
    qtest_writew(q, SD1 + BDATA, 'c' | 'd' << 8);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, 10 * MS));
}

/*
 * The bus speed mode of a locked card cannot be changed, the card is
 * unlocked first (the note of 12.3.6.4.1.9): the switch function command
 * CMD6 in set mode (High Speed, function group 1) gets no answer from the
 * locked card (Command Timeout, no data), and after the unlock (here a
 * forced erase) the same command is answered and its status block names
 * function 1 as selected. MMCSD1's SD card.
 */
static void test_sd_locked_switch(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024);
    uint32_t rca = sd_up(q);
    uint32_t w[16];

    clr(q, SD1);
    cmd(q, SD1, 16, 6, R1, 0);
    sd_lock_cmd(q, 0x05);                           /* set password, lock */
    g_assert_cmphex(card_status(q, SD1, rca) & (1u << 25), ==, 1u << 25);
    /* locked: the switch is refused */
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010040);
    cmd(q, SD1, 6, 0x80fffff1, R1 | DATA, TM_READ);
    g_assert_true(wait_reg(q, SD1 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_XFER | NI_BRR),
                    ==, 0);
    qtest_writeb(q, SD1 + SWRST, 0x06);
    g_assert_true(wait_reg(q, SD1 + SWRST, 1, 0x06, 0, 10 * MS));
    g_assert_cmphex(card_status(q, SD1, rca) & (1u << 25), ==, 1u << 25);
    /* unlocked by a forced erase (CMD42 one byte, ERASE) */
    clr(q, SD1);
    cmd(q, SD1, 16, 1, R1, 0);
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010001);
    g_assert_cmphex(cmd(q, SD1, 42, 0, R1 | DATA, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BWR, NI_BWR, 10 * MS));
    qtest_writeb(q, SD1 + BDATA, 0x08);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, 10 * MS));
    g_assert_cmphex(card_status(q, SD1, rca) & (1u << 25), ==, 0);
    /* the same switch is taken now */
    clr(q, SD1);
    cmd(q, SD1, 16, 512, R1, 0);
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010040);
    g_assert_cmphex(cmd(q, SD1, 6, 0x80fffff1, R1 | DATA, TM_READ) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    for (int i = 0; i < 16; i++) {
        w[i] = qtest_readl(q, SD1 + BDATA);
    }
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(w[4] & 0x0f, ==, 1);            /* group 1: function 1 */
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS), ==, 0);
    stop(q);
}

/* ---- 12.3.6.4.1.7.2.3 ADMA transfer ---- */

/* two 512-byte ADMA2 descriptors (32 bit), then CMD18 for blocks blk, +1 */
static uint16_t adma_read2(QTestState *q, unsigned blk, unsigned trnmod)
{
    qtest_memset(q, RAM_BUF, 0, 0x2000);
    qtest_writel(q, RAM_DESC, AD_VALID | AD_TRAN | (512u << 16));
    qtest_writel(q, RAM_DESC + 4, (uint32_t)RAM_BUF);
    qtest_writel(q, RAM_DESC + 8, AD_VALID | AD_END | AD_TRAN | (512u << 16));
    qtest_writel(q, RAM_DESC + 12, (uint32_t)RAM_BUF + 0x1000);
    qtest_writeb(q, SD0 + HOSTCTL1, 2 << 3);        /* ADMA2, 32 bit */
    qtest_writel(q, SD0 + ADMASYSADDR, (uint32_t)RAM_DESC);
    qtest_writel(q, SD0 + ADMASYSADDR + 4, 0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    clr(q, SD0);
    cmd(q, SD0, 18, blk * 512, R1 | DATA,
        TM_DMA | TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI | trnmod);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER,
                           100 * MS));
    return qtest_readw(q, SD0 + NORINTSTS);
}

/*
 * With the response check on (TRANSFER_MODE RESP_ERR_CHK_ENA 1,
 * RESP_INTR_DIS 1, RESP_TYPE R1) an ADMA transfer ends in Transfer
 * Complete with no Command Complete (steps 2, 8): an ADMA2 read of two
 * blocks puts the data in memory, XFER_COMPLETE 1, CMD_COMPLETE 0, no
 * error. The same read without the response check sets both statuses.
 */
static void test_adma_response_check(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);
    uint16_t ni;

    emmc_up(q);
    ni = adma_read2(q, 20, TM_RESP_CHK | TM_RESP_INT_DIS);
    g_assert_cmphex(ni & (NI_CMD | NI_XFER | NI_ERR), ==, NI_XFER);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_true(mem_is_image(q, RAM_BUF, 20, 512));
    g_assert_true(mem_is_image(q, RAM_BUF + 0x1000, 21, 512));
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    /* response check off: Command Complete beside Transfer Complete */
    ni = adma_read2(q, 22, 0);
    g_assert_cmphex(ni & (NI_CMD | NI_XFER | NI_ERR), ==, NI_CMD | NI_XFER);
    g_assert_true(mem_is_image(q, RAM_BUF, 22, 512));
    g_assert_true(mem_is_image(q, RAM_BUF + 0x1000, 23, 512));
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.10.2 Auto CMD12 error recovery ---- */

/* steps 6-8: Software Reset For CMD Line, then CMD12, no status cleared */
static void recovery_cmd12(QTestState *q)
{
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x02, 0, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS) & EI_AUTO_CMD, ==,
                    EI_AUTO_CMD);
    qtest_writew(q, SD0 + NORINTSTS, 0x7fff);       /* the normal ones only */
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & NI_CMD, ==, NI_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS) & (EI_AUTO_CMD | 0x000f),
                    ==, EI_AUTO_CMD);
}

/*
 * Step 10 reads AUTOCMD_ERR_STS again after the recovery CMD12 of
 * step 8: the register still tells what happened to the Auto CMD12,
 * because it is valid while Auto CMD Error (ERROR_INTR_STS[8]) is 1
 * (sheet 160 ERROR_INTR_STS[8]) and the driver has not cleared that bit.
 * Two transfers: an Auto CMD12 that went out and got no response
 * (TIMEOUT, ACMD12_NOT_EXEC 0: step 10 goes on to step 11), and one that
 * could not go out after a data error (ACMD12_NOT_EXEC 1). After the
 * driver clears Auto CMD Error the next command reads 0.
 */
static void test_acmd_err_kept(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);

    emmc_up(q);
    /* the Auto CMD12 is sent and not answered */
    inject(q, EI_AUTO_CMD);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 18, 5 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    read_block(q, 5);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_AUTO_CMD, EI_AUTO_CMD,
                           10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, EI_AUTO_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, AE_TIMEOUT);
    recovery_cmd12(q);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, AE_TIMEOUT);
    /* a second command changes nothing either */
    qtest_writew(q, SD0 + NORINTSTS, 0x7fff);
    g_assert_cmphex(cmd(q, SD0, 13, RCA, R1, 0) & NI_CMD, ==, NI_CMD);
    g_assert_cmpuint((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, AE_TIMEOUT);
    /* Auto CMD Error cleared: the next command starts from 0 */
    qtest_writew(q, SD0 + ERRINTSTS, EI_AUTO_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);

    /* a data error: the Auto CMD12 is not sent */
    inject(q, EI_DATA_CRC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_CRC, EI_DATA_CRC,
                           10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==,
                    EI_DATA_CRC | EI_AUTO_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, AE_NOT_EXEC);
    recovery_cmd12(q);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, AE_NOT_EXEC);
    /* steps 14-15, then the statuses cleared: the next command reads 0 */
    qtest_writeb(q, SD0 + SWRST, 0x04);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x04, 0, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, AE_NOT_EXEC);
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);
    /* a good transfer after the recovery */
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 18, 7 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    read_block(q, 7);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);
    stop(q);
}

/*
 * The card in its data state, as step 8 finds it: a multiple block read
 * with no Auto CMD12 failed on a data CRC error, the lines reset (the
 * host's error ends its DMA, not the card's transfer: P20)
 */
static void card_in_data_state(QTestState *q)
{
    clr(q, SD0);
    inject(q, EI_DATA_CRC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_CRC, EI_DATA_CRC,
                           10 * MS));
    qtest_writeb(q, SD0 + SWRST, 0x06);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x06, 0, 10 * MS));
    clr(q, SD0);
}

/*
 * Step 5 tells the recovery CMD12's outcome: a CMD-line error (D03-00)
 * is non-recoverable, a Data Timeout Error alone (D04: the card's busy
 * not released in time) is recoverable. The host gives both outcomes of
 * an R1b CMD12 (the bus faults by "inject-error"): a bad response CRC
 * gives Command CRC Error with no Transfer Complete; a busy past the
 * timeout gives Command Complete and Data Timeout Error alone, no
 * Transfer Complete. After the line resets the card answers in tran.
 */
static void test_recovery_cmd12_outcome(void)
{
    QTestState *q = start_img(0, 24 * 1024 * 1024);

    emmc_up(q);
    /* CMD-line error: non-recoverable */
    card_in_data_state(q);
    inject(q, 0x02);                                /* Command CRC */
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) &
                    (NI_XFER | NI_ERR), ==, NI_ERR);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x02);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x02, 0, 10 * MS));
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    /* Data Timeout Error alone: recoverable */
    card_in_data_state(q);
    inject(q, EI_DATA_TIMEOUT);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) &
                    (NI_CMD | NI_XFER | NI_ERR), ==, NI_CMD | NI_ERR);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, EI_DATA_TIMEOUT);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x06, 0, 10 * MS));
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    /* the fault is used once: the next CMD12 ends in Transfer Complete */
    card_in_data_state(q);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) &
                    (NI_CMD | NI_XFER | NI_ERR), ==, NI_CMD | NI_XFER);
    g_assert_cmpuint(card_state(q, SD0, RCA), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.6 SD memory card identification ---- */

/*
 * Step 4: the host checks the CRC of the CMD8 response, a bad CRC giving
 * Command CRC Error; it does so with COMMAND CMD_CRC_CHK_ENA 1 (sheet 159
 * COMMAND), and likewise the index with CMD_INDEX_CHK_ENA. A bad CRC
 * (the bus fault by "inject-error") with the check on: Command CRC Error;
 * with CMD_CRC_CHK_ENA 0 the response is taken, R7
 * echoes the check pattern. A bad index with CMD_INDEX_CHK_ENA 0: no
 * error either. MMCSD1's SD card after CMD0.
 */
static void test_sd_cmd8_crc_check(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024);

    qtest_writel(q, SS1 + PHY_CTRL1, 0);            /* pads to MMCSD1 */
    host_up(q, SD1, 0x0f);
    qtest_writew(q, SD1 + CLKCON, CC_INT_CLK_ENA);
    clock_on(q, SD1, 0x8000);
    cmd(q, SD1, 0, 0, 0, 0);
    clr(q, SD1);
    inject1(q, 0x02);
    g_assert_cmphex(cmd(q, SD1, 8, 0x1aa, R1, 0) & NI_ERR, ==, NI_ERR);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS), ==, 0x02);
    qtest_writeb(q, SD1 + SWRST, 0x02);
    g_assert_true(wait_reg(q, SD1 + SWRST, 1, 0x02, 0, 10 * MS));
    clr(q, SD1);
    inject1(q, 0x02);
    g_assert_cmphex(cmd(q, SD1, 8, 0x1aa, R1 & ~0x08, 0) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD1 + RSP0) & 0xfff, ==, 0x1aa);
    clr(q, SD1);
    inject1(q, 0x08);                               /* Command Index */
    g_assert_cmphex(cmd(q, SD1, 8, 0x1aa, R1 & ~0x10, 0) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS), ==, 0);
    clr(q, SD1);
    inject1(q, 0x08);
    g_assert_cmphex(cmd(q, SD1, 8, 0x1aa, R1, 0) & NI_ERR, ==, NI_ERR);
    g_assert_cmphex(qtest_readw(q, SD1 + ERRINTSTS), ==, 0x08);
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-mmcsd-t4/cd/status-enables-off",
                   test_cd_status_enables_off);
    qtest_add_func("/j784s4-mmcsd-t4/clock/preset-off",
                   test_clock_preset_off);
    qtest_add_func("/j784s4-mmcsd-t4/sd/locked-switch",
                   test_sd_locked_switch);
    qtest_add_func("/j784s4-mmcsd-t4/xfer/adma-response-check",
                   test_adma_response_check);
    qtest_add_func("/j784s4-mmcsd-t4/recovery/acmd-err-kept",
                   test_acmd_err_kept);
    qtest_add_func("/j784s4-mmcsd-t4/recovery/cmd12-outcome",
                   test_recovery_cmd12_outcome);
    qtest_add_func("/j784s4-mmcsd-t4/sd/cmd8-crc-check",
                   test_sd_cmd8_crc_check);
    return g_test_run();
}
