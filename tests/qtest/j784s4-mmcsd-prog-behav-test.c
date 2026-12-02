/*
 * J784S4 MMCSD: behaviours of TI's MMCSD programming guide, TRM 12.3.6.4
 * (TRM 12.3.6.4 named per case; the
 * response check and ACMD12_NOT_EXEC are rows M71/M72/M97 of
 * TRM 12.3.6).
 *
 * Written from TI's documents: TRM SPRUJ52E 12.3.6.4.1 (sequences: the
 * statuses waited for, card detection, SD clock, SD card initialisation,
 * command and data transactions, ADMA, error recovery, Stop At Block Gap)
 * and 12.3.6.4.2 (driver flows: tuning, command queueing); register workbook
 * J784S4_Registers_Public_20250808 sheets 160_MMCSD0 / 159_MMCSD1 (field
 * positions, TRANSFER_MODE response check). The tuning block is the eMMC's
 * 8-bit HS200 pattern of JEDEC JESD84 (TRM 12.3.6.3.6.1 names it).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SD0             0x04f80000ULL   /* MMCSD0 host controller */
#define SD1             0x04fb0000ULL

/* host controller (mmc_ctlcfg) */
#define BLKSIZE         0x04
#define ARGUMENT        0x08
#define TRNMOD          0x0c
#define RSP0            0x10
#define BDATA           0x20
#define PRNSTS          0x24
#define HOSTCTL1        0x28
#define PWRCON          0x29
#define BLKGAP          0x2a
#define CLKCON          0x2c
#define TOCTL           0x2e            /* TIMEOUT_CONTROL */
#define SWRST           0x2f
#define NORINTSTS       0x30
#define ERRINTSTS       0x32
#define NORINTSTSEN     0x34
#define ERRINTSTSEN     0x36
#define NORINTSIGEN     0x38
#define ACMDERR         0x3c
#define ADMAERR         0x54
#define ADMASYSADDR     0x58

/* CLOCK_CONTROL */
#define CC_INT_CLK_ENA  0x0001
#define CC_INT_CLK_STB  0x0002
#define CC_SD_CLK_ENA   0x0004

/* NORMAL_INTR_STS / ERROR_INTR_STS */
#define NI_CMD          0x0001
#define NI_XFER         0x0002
#define NI_GAP          0x0004
#define NI_BWR          0x0010
#define NI_BRR          0x0020
#define NI_INS          0x0040
#define NI_REM          0x0080
#define NI_ERR          0x8000
#define EI_CMD_TIMEOUT  0x0001
#define EI_DATA_TIMEOUT 0x0010
#define EI_DATA_CRC     0x0020
#define EI_DATA_ENDBIT  0x0040
#define EI_AUTO_CMD     0x0100
#define EI_ADMA         0x0200
#define EI_RESP         0x0800

/* PRESENTSTATE */
#define PS_INH_CMD      (1u << 0)
#define PS_INH_DAT      (1u << 1)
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
#define AD_TRAN         0x20u

#define RAM_BUF         0x90000000ULL   /* DDR */
#define RAM_DESC        0x90100000ULL

#define US              1000ULL
#define MS              (1000 * US)
#define RCA             0x00010000u

static char *img;

/*
 * Where the eMMC's user area starts in the image: the EVM's eMMC (index 0)
 * has two 4 MiB boot partitions in front of it (j784s4-evm.c, no RPMB;
 * QEMU's emmc puts them at the image's start)
 */
#define EMMC_USER_OFF   (8 * 1024 * 1024)

/* the byte at offset o of the eMMC's user area */
static uint8_t pat(uint64_t o)
{
    return (uint8_t)(o * 5 + (o >> 9) * 11 + 3);
}

static QTestState *start_emmc_with(const char *extra)
{
    int fd = g_file_open_tmp("j784s4-mmcsd-prog-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;
    uint8_t b[512];

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 24 * 1024 * 1024) == 0);
    for (unsigned blk = 0; blk < 64; blk++) {
        for (unsigned i = 0; i < 512; i++) {
            b[i] = pat(blk * 512ULL + i);
        }
        g_assert(pwrite(fd, b, 512, EMMC_USER_OFF + blk * 512) == 512);
    }
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=0,"
                           "format=raw,file=%s %s", img, extra);
    return qtest_init(args);
}

static QTestState *start_emmc(void)
{
    return start_emmc_with("");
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

/* a command the card does not answer: Command Timeout, CMD line reset */
static void no_answer(QTestState *q, uint64_t sd, unsigned idx, uint32_t arg,
                      unsigned fl)
{
    clr(q, sd);
    cmd(q, sd, idx, arg, fl, 0);
    g_assert_true(wait_reg(q, sd + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, sd + SWRST, 0x02);
    g_assert_true(wait_reg(q, sd + SWRST, 1, 0x02, 0, 10 * MS));
    clr(q, sd);
}

/* the host's "inject-error": the faults the next command meets */
static void inject(QTestState *q, unsigned bits)
{
    qobject_unref(qtest_qmp_assert_success_ref(q,
        "{'execute': 'qom-set', 'arguments': {'path': "
        "'/machine/soc/main_sdhci0', 'property': 'inject-error', "
        "'value': %u}}", bits));
}

/* internal clock (12.3.6.4.1.2.1), SD clock (12.3.6.4.1.2.2), enables */
static void host_up(QTestState *q, uint64_t sd, uint8_t pwr)
{
    qtest_writeb(q, sd + PWRCON, pwr);
    qtest_writew(q, sd + CLKCON, CC_INT_CLK_ENA);
    g_assert_true(wait_reg(q, sd + CLKCON, 2, CC_INT_CLK_STB,
                           CC_INT_CLK_STB, 150 * MS));
    qtest_writew(q, sd + CLKCON, CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    qtest_writew(q, sd + NORINTSTSEN, 0x7fff);
    qtest_writew(q, sd + ERRINTSTSEN, 0x7fff);
}

static unsigned card_state(QTestState *q, uint64_t sd)
{
    clr(q, sd);
    g_assert_cmphex(cmd(q, sd, 13, RCA, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    return (qtest_readl(q, sd + RSP0) >> 9) & 0xf;
}

/* the eMMC from idle to transfer state: CMD1 until ready, CID, RCA 1 */
static void emmc_identify(QTestState *q)
{
    int i;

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
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    clr(q, SD0);
}

/* the eMMC on MMCSD0 to transfer state, RCA 1, 512-byte blocks */
static void emmc_up(QTestState *q)
{
    host_up(q, SD0, 0x0b);                  /* 1.8 V, bus power */
    cmd(q, SD0, 0, 0, 0, 0);
    emmc_identify(q);
}

/* one 512-byte block out of the buffer, compared with image block blk */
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

static void write_block(QTestState *q, uint8_t seed)
{
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BWR, NI_BWR, 10 * MS));
    qtest_writew(q, SD0 + NORINTSTS, NI_BWR);
    for (unsigned i = 0; i < 512; i += 4) {
        qtest_writel(q, SD0 + BDATA, 0x01010101u * (uint8_t)(seed + i / 4));
    }
}

/* EXT_CSD (CMD8, 512 bytes by PIO) */
static void read_ext_csd(QTestState *q, uint8_t *b)
{
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    g_assert_cmphex(cmd(q, SD0, 8, 0, R1 | DATA, TM_READ) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    qtest_writew(q, SD0 + NORINTSTS, NI_BRR);
    for (unsigned i = 0; i < 512; i += 4) {
        uint32_t w = qtest_readl(q, SD0 + BDATA);

        memcpy(b + i, &w, 4);
    }
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    clr(q, SD0);
}

/* ---- 12.3.6.4.1.1 card detection ---- */

/*
 * P1: CARD_INSERTION and CARD_REMOVAL are events of Card Inserted: one
 * per change, cleared by a 1 (step 1), and not set again while the card
 * stays in or out (12.3.6.4.1.1). MMCSD1, Card Inserted from the card
 * detect test level (HOST_CONTROL1 CD_SIG_SEL, CD_TEST_LEVEL).
 */
static void test_cd_events(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writew(q, SD1 + NORINTSTSEN, NI_INS | NI_REM);
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);          /* level 0: no card */
    g_assert_true(wait_reg(q, SD1 + PRNSTS, 4, PS_CARD_INS, 0, 100 * MS));
    clr(q, SD1);
    /* insertion */
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_INS, NI_INS, 100 * MS));
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_REM, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD1 + PRNSTS) & PS_CARD_INS, ==,
                    PS_CARD_INS);
    qtest_writew(q, SD1 + NORINTSTS, NI_INS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_INS | NI_REM), ==,
                    0);
    /* the card stays: no new event */
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);
    qtest_clock_step(q, 100 * MS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_INS | NI_REM), ==,
                    0);
    g_assert_cmphex(qtest_readl(q, SD1 + PRNSTS) & PS_CARD_INS, ==,
                    PS_CARD_INS);
    /* removal */
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_REM, NI_REM, 100 * MS));
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & NI_INS, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD1 + PRNSTS) & PS_CARD_INS, ==, 0);
    qtest_writew(q, SD1 + NORINTSTS, NI_REM);
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);
    qtest_clock_step(q, 100 * MS);
    g_assert_cmphex(qtest_readw(q, SD1 + NORINTSTS) & (NI_INS | NI_REM), ==,
                    0);
    qtest_quit(q);
}

/* ---- 12.3.6.4.1.2.2 SD clock, 12.3.6.4.1.7 transactions ---- */

/*
 * P2: the driver must not stop the SD clock while Command Inhibit (DAT)
 * or (CMD) is 1 (12.3.6.4.1.2.2): Command Inhibit (DAT) reads 1 from the
 * data command to the end of the transfer, between the blocks too while
 * the driver empties or fills the buffer, and 0 after Transfer Complete;
 * a read and a write of four blocks with Auto CMD12
 */
static void test_inhibit_dat(void)
{
    QTestState *q = start_emmc();
    unsigned b;

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 8 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    for (b = 8; b < 12; b++) {
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                        PS_INH_DAT);
        qtest_clock_step(q, MS);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                        PS_INH_DAT);
        read_block(q, b);
    }
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    /* write */
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 25, 32 * 512, R1 | DATA, TM_BCNT | TM_ACMD12 | TM_MULTI);
    for (b = 0; b < 4; b++) {
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                        PS_INH_DAT);
        qtest_clock_step(q, MS);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                        PS_INH_DAT);
        write_block(q, 0x40 + b);
    }
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER,
                           10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * P4: step (4) of the command completion (12.3.6.4.1.7.1.2): a command
 * without data and without busy ends at Command Complete, no Transfer
 * Complete follows; one with busy (R1b, here CMD6) ends in Transfer
 * Complete as well
 */
static void test_xfer_complete(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    clr(q, SD0);
    cmd(q, SD0, 13, RCA, R1, 0);
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, NI_CMD);
    clr(q, SD0);
    cmd(q, SD0, 6, 0x03b70000, R1B, 0);     /* EXT_CSD BUS_WIDTH 1 bit */
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_CMD | NI_XFER,
                           NI_CMD | NI_XFER, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    stop(q);
}

/*
 * P5: a single block transfer (MULTI_BLK_SEL 0) moves one block
 * (12.3.6.4.1.7.2 (1): the count is always one): Transfer Complete after
 * it, no further Buffer Read Ready, although BLOCK_COUNT holds 5 with
 * BLK_CNT_ENA 1
 */
static void test_single_block(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00050200);
    cmd(q, SD0, 17, 3 * 512, R1 | DATA, TM_BCNT | TM_READ);
    read_block(q, 3);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_BRR, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * P6: TI's steps say "write 1 to NORMAL_INTR_STS_ENA[1] XFER_COMPLETE to
 * clear" (12.3.6.4.1.7.2.1 step 20 and others); NORMAL_INTR_STS_ENA is an
 * enable (sheet R/W): a 1 there leaves the status set; the status clears
 * by a 1 written to NORMAL_INTR_STS (sheet RW1C)
 */
static void test_status_not_enable(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 17, 0, R1 | DATA, TM_READ);
    read_block(q, 0);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    qtest_writew(q, SD0 + NORINTSTSEN, 0x7fff);     /* the 1 of the text */
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_XFER, ==, NI_XFER);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTSEN), ==, 0x7fff);
    qtest_writew(q, SD0 + NORINTSTS, NI_XFER);      /* the status register */
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_XFER, ==, 0);
    stop(q);
}

/* ---- 12.3.6.4.1.5 timeout setting on the DAT line (row M54) ---- */

/* CMD13 sent with Data Present, read: the eMMC answers but sends no data */
static uint16_t status_read(QTestState *q, unsigned counter_value)
{
    clr(q, SD0);
    qtest_writeb(q, SD0 + TOCTL, counter_value);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010040);
    return cmd(q, SD0, 13, RCA, R1 | DATA, TM_READ);
}

/*
 * TRM 12.3.6: TIMEOUT_CONTROL COUNTER_VALUE
 * n sets when a read whose data does not come ends in Data Timeout Error:
 * TMCLK * 2^(13 + n) (sheets 160/159 TIMEOUT_CONTROL; ERROR_INTR_STS[4]
 * "Read Data Timeout"), TMCLK the host's 1 ms timer (sheets 160/161
 * mmc_sscfg CTL_CFG_2 TIMEOUTCLKFREQ). Command Inhibit (DAT) holds until
 * then; Software Reset For DAT Line ends the wait without the error.
 */
static void test_dat_timeout(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    for (unsigned n = 0; n < 2; n++) {
        uint64_t interval = (8192ULL << n) * MS;

        g_assert_cmphex(status_read(q, n) & (NI_CMD | NI_ERR), ==, NI_CMD);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                        PS_INH_DAT);
        qtest_clock_step(q, interval - MS);
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                        PS_INH_DAT);
        qtest_clock_step(q, 2 * MS);
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, EI_DATA_TIMEOUT);
        g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_ERR, ==, NI_ERR);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==, 0);
        g_assert_cmpuint(card_state(q, SD0), ==, 4);
    }
    g_assert_cmphex(status_read(q, 0) & (NI_CMD | NI_ERR), ==, NI_CMD);
    qtest_writeb(q, SD0 + SWRST, 0x04);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x04, 0, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==, 0);
    qtest_clock_step(q, 8192 * MS + MS);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    stop(q);
}

/* ---- 12.3.6.4.1.6 card initialisation (SD interface) ---- */

/*
 * P3: a card that is not an SD memory card fails TI's SD initialisation:
 * MMCSD0's eMMC does not answer CMD8 (step 3: legacy and not-SD cards do
 * not), nor CMD55 (step 13: no answer, not an SD card), nor CMD41 (step
 * 13: no good ACMD41 response, step 28/31); the same card then comes up
 * as an eMMC by CMD1
 */
static void test_emmc_not_sd(void)
{
    QTestState *q = start_emmc();

    host_up(q, SD0, 0x0b);
    cmd(q, SD0, 0, 0, 0, 0);
    no_answer(q, SD0, 8, 0x1aa, R1);
    no_answer(q, SD0, 55, 0, R1);
    no_answer(q, SD0, 41, 0, R3);
    emmc_identify(q);
    stop(q);
}

/* ---- 12.3.6.4.1.10 error recovery ---- */

/*
 * P7: CMD12 to a card already in transfer state is not answered
 * (12.3.6.4.1.10.2 step 8): Command Timeout Error; after the CMD line
 * reset CMD13 shows tran, which the driver takes as a successful abort
 * (12.3.6.4.1.10 implementation note)
 */
static void test_cmd12_in_tran(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    no_answer(q, SD0, 12, 0, R1B | ABORT);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.12.3 Stop At Block Gap / Continue ---- */

/*
 * P8, P9: the implementation note of 12.3.6.4.1.12.3: STOP_AT_BLK_GAP is
 * set and cleared by the driver only: it reads 1 after the stop, its
 * Block Gap Event and Transfer Complete; BLK_GAP_EVENT and XFER_COMPLETE
 * are set by the host and cleared by the driver, each by a 1 written to
 * it alone; Continue with STOP_AT_BLK_GAP 0 in the same write restarts
 * the read (12.3.6.4.1.12.1 step 14)
 */
static void test_gap_driver_bits(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 16 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    qtest_writeb(q, SD0 + BLKGAP, 0x01);
    read_block(q, 16);
    read_block(q, 17);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_GAP | NI_XFER,
                           NI_GAP | NI_XFER, MS));
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP) & 0x03, ==, 0x01);
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP) & 0x03, ==, 0x01);
    /* each status by a 1 of its own */
    qtest_writew(q, SD0 + NORINTSTS, NI_GAP);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & (NI_GAP | NI_XFER), ==,
                    NI_XFER);
    qtest_writew(q, SD0 + NORINTSTS, NI_XFER);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & (NI_GAP | NI_XFER), ==,
                    0);
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP) & 0x03, ==, 0x01);
    /* Continue and the request cleared in one write */
    qtest_writeb(q, SD0 + BLKGAP, 0x02);
    g_assert_true(wait_reg(q, SD0 + BLKGAP, 1, 0x03, 0, MS));
    read_block(q, 18);
    read_block(q, 19);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_GAP, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.2.3 tuning ---- */

/* JEDEC JESD84 HS200 tuning block for the 8-bit bus (128 bytes) */
static const uint8_t tuning8[128] = {
    0xff, 0xff, 0x00, 0xff, 0xff, 0xff, 0x00, 0x00,
    0xff, 0xff, 0xcc, 0xcc, 0xcc, 0x33, 0xcc, 0xcc,
    0xcc, 0x33, 0x33, 0xcc, 0xcc, 0xcc, 0xff, 0xff,
    0xff, 0xee, 0xff, 0xff, 0xff, 0xee, 0xee, 0xff,
    0xff, 0xff, 0xdd, 0xff, 0xff, 0xff, 0xdd, 0xdd,
    0xff, 0xff, 0xff, 0xbb, 0xff, 0xff, 0xff, 0xbb,
    0xbb, 0xff, 0xff, 0xff, 0x77, 0xff, 0xff, 0xff,
    0x77, 0x77, 0xff, 0x77, 0xbb, 0xdd, 0xee, 0xff,
    0xff, 0xff, 0xff, 0x00, 0xff, 0xff, 0xff, 0x00,
    0x00, 0xff, 0xff, 0xcc, 0xcc, 0xcc, 0x33, 0xcc,
    0xcc, 0xcc, 0x33, 0x33, 0xcc, 0xcc, 0xcc, 0xff,
    0xff, 0xff, 0xee, 0xff, 0xff, 0xff, 0xee, 0xee,
    0xff, 0xff, 0xff, 0xdd, 0xff, 0xff, 0xff, 0xdd,
    0xdd, 0xff, 0xff, 0xff, 0xbb, 0xff, 0xff, 0xff,
    0xbb, 0xbb, 0xff, 0xff, 0xff, 0x77, 0xff, 0xff,
    0xff, 0x77, 0x77, 0xff, 0x77, 0xbb, 0xdd, 0xee,
};

/*
 * P13: Figure 12-216: CMD21 on the 8-bit bus returns the 128-byte tuning
 * block through the buffer with Buffer Read Ready; the driver reads and
 * compares it, the command ends in Transfer Complete, the card is back
 * in tran for the next tap
 */
static void test_tuning_block(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 6, 0x03b70200, R1B, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);           /* EXT_CSD BUS_WIDTH 8 bit */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x20);          /* EXT_DATA_WIDTH */
    for (int tap = 0; tap < 2; tap++) {
        clr(q, SD0);
        qtest_writel(q, SD0 + BLKSIZE, 0x00010080);
        cmd(q, SD0, 21, 0, R1 | DATA, TM_READ);
        g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR,
                               10 * MS));
        qtest_writew(q, SD0 + NORINTSTS, NI_BRR);
        for (unsigned i = 0; i < 128; i += 4) {
            uint32_t want = tuning8[i] | tuning8[i + 1] << 8 |
                            tuning8[i + 2] << 16 |
                            (uint32_t)tuning8[i + 3] << 24;

            g_assert_cmphex(qtest_readl(q, SD0 + BDATA), ==, want);
        }
        g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
        g_assert_cmpuint(card_state(q, SD0), ==, 4);
    }
    stop(q);
}

#define HOSTCTL2        0x3e
#define HC2_V1P8        0x0008
#define HC2_EXEC_TUNING 0x0040
#define HC2_SAMPLING    0x0080
#define SS0_CTL_CFG_1   0x04f88010ULL   /* MMCSD0 subsystem CTL_CFG_1_REG */
#define CTL_CFG_1_RESET 0x201030c8u     /* TUNINGCOUNT 20h */

/*
 * Execute Tuning with CMD21 until the host clears it; the number of
 * tuning commands it took (each ends in Buffer Read Ready)
 */
static unsigned run_tuning(QTestState *q)
{
    unsigned n;

    qtest_writew(q, SD0 + HOSTCTL2, HC2_V1P8 | 3);      /* HS200 */
    qtest_writew(q, SD0 + HOSTCTL2, HC2_V1P8 | 3 | HC2_EXEC_TUNING);
    g_assert_cmphex(qtest_readw(q, SD0 + HOSTCTL2) & HC2_EXEC_TUNING, ==,
                    HC2_EXEC_TUNING);
    for (n = 0; n < 64; n++) {
        if (!(qtest_readw(q, SD0 + HOSTCTL2) & HC2_EXEC_TUNING)) {
            break;
        }
        clr(q, SD0);
        qtest_writel(q, SD0 + BLKSIZE, 0x00010080);
        cmd(q, SD0, 21, 0, R1 | DATA, TM_READ);
        g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR,
                               10 * MS));
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    }
    return n;
}

/*
 * P12: 12.3.6.4.2.3.3: the host clears Execute Tuning when the tuning
 * completes (Sampling Clock Select 1) and also when it has not completed
 * within 40 tuning commands; a failed tuning keeps Sampling Clock Select
 * 0. With CTL_CFG_1 TUNINGCOUNT 3Fh (63 taps) the procedure ends at the
 * 40th CMD21 with Sampling Clock Select 0 and no error status; back at
 * the reset count 20h it completes after 32 commands with Sampling Clock
 * Select 1. The card stays in tran throughout.
 */
static void test_tuning_limit(void)
{
    QTestState *q = start_emmc();
    unsigned n;

    emmc_up(q);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 6, 0x03b70200, R1B, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);           /* EXT_CSD BUS_WIDTH 8 bit */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x20);          /* EXT_DATA_WIDTH */
    g_assert_cmphex(qtest_readl(q, SS0_CTL_CFG_1), ==, CTL_CFG_1_RESET);

    qtest_writel(q, SS0_CTL_CFG_1,
                 (CTL_CFG_1_RESET & ~(0x3fu << 24)) | (0x3fu << 24));
    n = run_tuning(q);
    g_assert_cmpuint(n, ==, 40);
    g_assert_cmphex(qtest_readw(q, SD0 + HOSTCTL2) &
                    (HC2_EXEC_TUNING | HC2_SAMPLING), ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);

    qtest_writel(q, SS0_CTL_CFG_1, CTL_CFG_1_RESET);
    n = run_tuning(q);
    g_assert_cmpuint(n, ==, 32);
    g_assert_cmphex(qtest_readw(q, SD0 + HOSTCTL2) &
                    (HC2_EXEC_TUNING | HC2_SAMPLING), ==, HC2_SAMPLING);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.2.4 command queueing ---- */

/*
 * P14: Figure 12-217 / Table 12-292 step 1: command queueing is set up in
 * the device first: EXT_CSD CMDQ_SUPPORT [308] and CMDQ_DEPTH [307] give
 * the eMMC's queue (32 tasks: N - 1), the queue commands are refused
 * while CMDQ_MODE_EN [15] is 0; CMD6 sets it and EXT_CSD reads it back 1
 * (the figure's check)
 */
static void test_cq_device_enable(void)
{
    QTestState *q = start_emmc_with("-global emmc.ext-csd-rev=8"
                                    " -global emmc.cmdq-depth=32");
    uint8_t b[512];

    emmc_up(q);
    read_ext_csd(q, b);
    g_assert_cmpuint(b[308] & 1, ==, 1);
    g_assert_cmpuint(b[307] & 0x1f, ==, 31);
    g_assert_cmpuint(b[15] & 1, ==, 0);
    no_answer(q, SD0, 44, (1u << 30) | (5 << 16) | 1, R1);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 6, 0x030f0100, R1B, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    read_ext_csd(q, b);
    g_assert_cmpuint(b[15] & 1, ==, 1);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 44, (1u << 30) | (5 << 16) | 1, R1, 0) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    stop(q);
}

/* ---- 12.3.6.4.1.7.1.2 response check (rows M71, M72) ---- */

/*
 * TRANSFER_MODE RESP_INTR_DIS 1: no Command Complete whatever its
 * enables (sheet TRANSFER_MODE[8]; 12.3.6.4.1.7.1.2 step 1 skips its
 * wait); RESP_ERR_CHK_ENA 1 with RESP_TYPE 0 (R1): an R1 response
 * with one of the sheet's error bits (here BLOCK_LEN_ERROR, bit 29, for a
 * block length of 0) raises Response Error (ERROR_INTR_STS[11]); a good
 * response raises nothing; with the check off the error stays in the
 * response for the driver (step 7)
 */
static void test_response_check(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    clr(q, SD0);
    cmd(q, SD0, 13, RCA, R1, TM_RESP_INT_DIS);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    /* the host checks: Response Error */
    clr(q, SD0);
    cmd(q, SD0, 16, 0, R1, TM_RESP_INT_DIS | TM_RESP_CHK);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, 0xffff, EI_RESP, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, NI_ERR);
    /* a good response: nothing */
    clr(q, SD0);
    cmd(q, SD0, 16, 512, R1, TM_RESP_INT_DIS | TM_RESP_CHK);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    /* the driver checks: Command Complete, the error in the response */
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 16, 0, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_cmphex(qtest_readl(q, SD0 + RSP0) & (1u << 29), ==, 1u << 29);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.10.2 Auto CMD12 error recovery (row M97) ---- */

/*
 * A data error ends a multiple-block transfer before its Auto CMD12
 * went out: AUTOCMD_ERR_STS ACMD12_NOT_EXEC with Auto CMD Error
 * (ERROR_INTR_STS[8]) beside the data error (sheets AUTOCMD_ERR_STS[0],
 * ERROR_INTR_STS[8]); step 1 of 12.3.6.4.1.10.2 then sends CMD12 itself,
 * which the card answers (it was not stopped). Without Auto CMD12 the bit
 * stays 0. A read (Data CRC) and a write (Data End Bit).
 */
static void test_acmd12_not_exec(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    /* read */
    inject(q, EI_DATA_CRC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_CRC, EI_DATA_CRC,
                           10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==,
                    EI_DATA_CRC | EI_AUTO_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0x01);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    /* write */
    inject(q, EI_DATA_ENDBIT);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 25, 40 * 512, R1 | DATA, TM_BCNT | TM_ACMD12 | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_ENDBIT,
                           EI_DATA_ENDBIT, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==,
                    EI_DATA_ENDBIT | EI_AUTO_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0x01);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    /* no Auto CMD12: the data error alone */
    inject(q, EI_DATA_CRC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_CRC, EI_DATA_CRC,
                           10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, EI_DATA_CRC);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q, SD0);
    cmd(q, SD0, 12, 0, R1B | ABORT, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1 "wait for interrupts" ---- */

/*
 * P17: a status the flows wait for is set by its event and stays set
 * until the driver writes 1 to it, with the signal enables off too (a
 * polling driver), so a wait that starts after the event falls through
 * (12.3.6.4.1): Command Complete, Buffer Read Ready and Transfer Complete
 * of a single block read, each read 50 ms after its event
 */
static void test_status_latched(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writew(q, SD0 + NORINTSIGEN, 0);
    clr(q, SD0);
    cmd(q, SD0, 13, RCA, R1, 0);
    qtest_clock_step(q, 50 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, NI_CMD);
    qtest_writew(q, SD0 + NORINTSTS, NI_CMD);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 17, 5 * 512, R1 | DATA, TM_READ);
    qtest_clock_step(q, 50 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, NI_CMD | NI_BRR);
    read_block(q, 5);
    qtest_clock_step(q, 50 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, NI_CMD | NI_XFER);
    qtest_writew(q, SD0 + NORINTSTS, NI_XFER);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, NI_CMD);
    qtest_writew(q, SD0 + NORINTSTS, NI_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    stop(q);
}

/*
 * P18: error interrupt recovery (12.3.6.4.1.10.1 steps 5-12): the data
 * error statuses (D06-04) survive the DAT and CMD line resets, so the
 * driver still reads and saves them after the resets (step 8; for the
 * card driver, 12.3.6.4.1.10) and clears them with 1s (step 9); the abort
 * command then shows its own statuses alone (step 12). A Data CRC Error
 * of a multiple-block read without Auto CMD12; CMD12 is answered without
 * error and the card is back in tran.
 */
static void test_save_errors(void)
{
    QTestState *q = start_emmc();
    uint16_t saved;

    emmc_up(q);
    inject(q, EI_DATA_CRC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_CRC, EI_DATA_CRC,
                           10 * MS));
    /* steps 3-7: the line resets */
    qtest_writeb(q, SD0 + SWRST, 0x06);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x06, 0, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_INH_DAT),
                    ==, 0);
    /* step 8: still there to be saved */
    qtest_clock_step(q, 10 * MS);
    saved = qtest_readw(q, SD0 + ERRINTSTS);
    g_assert_cmphex(saved, ==, EI_DATA_CRC);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_ERR, ==, NI_ERR);
    /* step 9: cleared by 1s */
    qtest_writew(q, SD0 + ERRINTSTS, saved);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_ERR, ==, 0);
    /* steps 10-12: the abort command's own statuses */
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.7 transactions: commands during a transfer, ADMA ---- */

/*
 * P19: note 1 of 12.3.6.4.1.7.1.2: while the driver waits for Transfer
 * Complete it issues only commands that use neither data nor busy: CMD13
 * during a multiple-block read goes out and is answered (Command
 * Complete, the card in its data state, 5) and the read goes on to
 * Transfer Complete; a data command written meanwhile is not issued
 * (Command Inhibit (DAT), 12.3.6.4.1.7.1.1 step 4)
 */
static void test_cmd_during_data(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 20 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    read_block(q, 20);
    read_block(q, 21);
    qtest_writew(q, SD0 + NORINTSTS, NI_CMD);
    g_assert_cmphex(cmd(q, SD0, 13, RCA, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 5);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                    PS_INH_DAT);
    /* a data command now: not issued */
    qtest_writew(q, SD0 + NORINTSTS, NI_CMD);
    cmd(q, SD0, 17, 0, R1 | DATA, TM_READ);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_CMD, ==, 0);
    read_block(q, 22);
    read_block(q, 23);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * P20: ADMA (12.3.6.4.1.7.2.3 steps 11-15): an ADMA error (here the
 * second descriptor without Valid: ADMA_ERR_STATE ST_FDS) ends the
 * host's transfer without Transfer Complete, but not the card's: CMD13
 * shows it still in its data state (5); the abort command (CMD12, step
 * 15) returns it to tran and the line resets free the host
 */
static void test_adma_abort(void)
{
    QTestState *q = start_emmc();
    uint8_t b[512];

    emmc_up(q);
    qtest_writel(q, RAM_DESC, AD_VALID | AD_TRAN | (512u << 16));
    qtest_writel(q, RAM_DESC + 4, (uint32_t)RAM_BUF);
    qtest_writel(q, RAM_DESC + 8, AD_TRAN | (512u << 16));
    qtest_writel(q, RAM_DESC + 12, (uint32_t)RAM_BUF + 512);
    qtest_writeb(q, SD0 + HOSTCTL1, 2 << 3);        /* ADMA2, 32 bit */
    qtest_writel(q, SD0 + ADMASYSADDR, (uint32_t)RAM_DESC);
    qtest_writel(q, SD0 + ADMASYSADDR + 4, 0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 30 * 512, R1 | DATA,
        TM_DMA | TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_ADMA, EI_ADMA,
                           100 * MS));
    g_assert_cmphex(qtest_readb(q, SD0 + ADMAERR) & 0x03, ==, 0x01);
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_XFER, ==, 0);
    /* the first descriptor's block is in memory */
    qtest_memread(q, RAM_BUF, b, sizeof(b));
    for (unsigned i = 0; i < sizeof(b); i++) {
        g_assert_cmphex(b[i], ==, pat(30 * 512ULL + i));
    }
    /* the card still sends */
    qtest_writew(q, SD0 + NORINTSTS, NI_CMD);
    g_assert_cmphex(cmd(q, SD0, 13, RCA, R1, 0) & NI_CMD, ==, NI_CMD);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 5);
    /* step 15: the abort command, then the line resets */
    qtest_writew(q, SD0 + NORINTSTS, NI_CMD);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & NI_CMD, ==, NI_CMD);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x06, 0, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_INH_DAT),
                    ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-mmcsd-prog/cd/events", test_cd_events);
    qtest_add_func("/j784s4-mmcsd-prog/xfer/inhibit-dat", test_inhibit_dat);
    qtest_add_func("/j784s4-mmcsd-prog/cmd/xfer-complete",
                   test_xfer_complete);
    qtest_add_func("/j784s4-mmcsd-prog/xfer/single-block",
                   test_single_block);
    qtest_add_func("/j784s4-mmcsd-prog/irq/status-not-enable",
                   test_status_not_enable);
    qtest_add_func("/j784s4-mmcsd-prog/timeout/dat-read", test_dat_timeout);
    qtest_add_func("/j784s4-mmcsd-prog/init/emmc-not-sd", test_emmc_not_sd);
    qtest_add_func("/j784s4-mmcsd-prog/abort/cmd12-in-tran",
                   test_cmd12_in_tran);
    qtest_add_func("/j784s4-mmcsd-prog/gap/driver-bits",
                   test_gap_driver_bits);
    qtest_add_func("/j784s4-mmcsd-prog/tuning/block", test_tuning_block);
    qtest_add_func("/j784s4-mmcsd-prog/tuning/limit", test_tuning_limit);
    qtest_add_func("/j784s4-mmcsd-prog/cq/device-enable",
                   test_cq_device_enable);
    qtest_add_func("/j784s4-mmcsd-prog/cmd/response-check",
                   test_response_check);
    qtest_add_func("/j784s4-mmcsd-prog/recovery/acmd12-not-exec",
                   test_acmd12_not_exec);
    qtest_add_func("/j784s4-mmcsd-prog/irq/latched", test_status_latched);
    qtest_add_func("/j784s4-mmcsd-prog/recovery/save-errors",
                   test_save_errors);
    qtest_add_func("/j784s4-mmcsd-prog/cmd/during-data",
                   test_cmd_during_data);
    qtest_add_func("/j784s4-mmcsd-prog/recovery/adma-abort",
                   test_adma_abort);
    return g_test_run();
}
