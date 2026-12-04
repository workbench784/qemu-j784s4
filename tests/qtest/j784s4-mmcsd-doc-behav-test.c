/*
 * J784S4 MMCSD: behaviours of TI's TRM 12.3.6 that the area's other cases
 * do not show (TRM 12.3.6 named per case).
 *
 * Written from TI's documents: TRM SPRUJ52E 12.3.6.3.6 (eMMC PHY BIST),
 * 12.3.6.4.1 (sequences: clock, commands, transfers, abort, error
 * recovery, wakeup, Stop At Block Gap), 12.3.6.4.1.6 (SD card
 * initialisation), 12.3.6.4.2.1.1 (version 4 set-up); register workbook
 * J784S4_Registers_Public_20250808 sheets 160_MMCSD0 / 159_MMCSD1 (field
 * positions); where TI points to the SD Host Controller Simplified
 * Specification 4.10 (12.3.6.3.5) the case says so.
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
#define IRQ_SD1         4               /* GIC SPI of MMCSD1 */

/* host controller (mmc_ctlcfg) */
#define SDMA_ADDR       0x00
#define BLKSIZE         0x04
#define ARGUMENT        0x08
#define TRNMOD          0x0c
#define COMMAND         0x0e
#define RSP0            0x10
#define RSP6            0x1c
#define BDATA           0x20
#define PRNSTS          0x24
#define HOSTCTL1        0x28
#define PWRCON          0x29
#define BLKGAP          0x2a
#define WAKCON          0x2b
#define CLKCON          0x2c
#define SWRST           0x2f
#define NORINTSTS       0x30
#define ERRINTSTS       0x32
#define NORINTSTSEN     0x34
#define ERRINTSTSEN     0x36
#define NORINTSIGEN     0x38
#define ERRINTSIGEN     0x3a
#define HOSTCTL2        0x3e
#define ADMAERR         0x54
#define ADMASA          0x58
#define PRESET(n)       (0x60 + 2 * (n))

/* subsystem and PHY (mmc_sscfg) */
#define PHY_CTRL1       0x100
#define PHY_CTRL4       0x10c
#define PHY_CTRL5       0x110
#define PHY_CTRL6       0x114
#define PHY_STAT1       0x130
#define PHY_STAT2       0x134

/* CLOCK_CONTROL */
#define CC_INT_CLK_ENA  0x0001
#define CC_INT_CLK_STB  0x0002
#define CC_SD_CLK_ENA   0x0004
#define CC_PLL_ENA      0x0008

/* NORMAL_INTR_STS / ERROR_INTR_STS */
#define NI_CMD          0x0001
#define NI_XFER         0x0002
#define NI_GAP          0x0004
#define NI_DMA          0x0008
#define NI_BWR          0x0010
#define NI_BRR          0x0020
#define NI_INS          0x0040
#define NI_REM          0x0080
#define NI_ERR          0x8000
#define EI_CMD_TIMEOUT  0x0001
#define EI_DATA_CRC     0x0020
#define EI_ADMA         0x0200

/* PRESENTSTATE */
#define PS_INH_CMD      (1u << 0)
#define PS_INH_DAT      (1u << 1)
#define PS_DAT_ACTIVE   (1u << 2)
#define PS_WR_ACTIVE    (1u << 8)
#define PS_RD_ACTIVE    (1u << 9)
#define PS_DAT30        (0xfu << 20)
#define PS_CMD_LVL      (1u << 24)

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

/* PHY_CTRL_6, PHY_STAT_1 */
#define BIST_ENABLE     (1u << 31)
#define BIST_START      (1u << 30)
#define BIST_MODE(m)    ((uint32_t)(m) << 24)
#define ST1_DLLRDY      (1u << 0)
#define ST1_BISTDONE    (1u << 3)

#define DESC            0x90100000ULL   /* DDR: descriptors */
#define BUF             0x90200000ULL   /* DDR: data */
#define US              1000ULL
#define MS              (1000 * US)
#define RCA             0x00010000u

static char *img;

/* the byte at offset o of the card's user area */
static uint8_t pat(uint64_t o)
{
    return (uint8_t)(o * 7 + (o >> 9) * 13 + 1);
}

/*
 * Where the user area starts in the image: the EVM's eMMC (index 0) has
 * two 4 MiB boot partitions in front of it (j784s4-evm.c
 * J784S4_EVM_EMMC_BOOT_PART_SIZE, no RPMB; QEMU's emmc puts them at the
 * image's start); an SD card's image is its user area
 */
#define EMMC_USER_OFF   (8 * 1024 * 1024)

static QTestState *start_img(int index, uint64_t size, bool pattern,
                             const char *extra)
{
    int fd = g_file_open_tmp("j784s4-mmcsd-doc-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, size) == 0);
    if (pattern) {
        uint8_t b[512];

        for (unsigned blk = 0; blk < 64; blk++) {
            for (unsigned i = 0; i < 512; i++) {
                b[i] = pat(blk * 512ULL + i);
            }
            g_assert(pwrite(fd, b, 512, (index ? 0 : EMMC_USER_OFF) +
                            blk * 512) == 512);
        }
    }
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=%d,"
                           "format=raw,file=%s %s", index, img, extra);
    return qtest_init(args);
}

static QTestState *start_emmc(void)
{
    return start_img(0, 24 * 1024 * 1024, true, "");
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

static unsigned card_state(QTestState *q, uint64_t sd)
{
    clr(q, sd);
    g_assert_cmphex(cmd(q, sd, 13, RCA, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    return (qtest_readl(q, sd + RSP0) >> 9) & 0xf;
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
    cmd(q, SD0, 2, 0, R2, 0);
    cmd(q, SD0, 3, RCA, R1, 0);
    cmd(q, SD0, 7, RCA, R1B, 0);
    clr(q, SD0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    clr(q, SD0);
}

/* one 512-byte block out of the buffer, compared with image block blk */
static void read_block(QTestState *q, uint64_t sd, unsigned blk)
{
    g_assert_true(wait_reg(q, sd + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    qtest_writew(q, sd + NORINTSTS, NI_BRR);
    for (unsigned i = 0; i < 512; i += 4) {
        uint32_t w = qtest_readl(q, sd + BDATA);
        uint64_t o = blk * 512ULL + i;
        uint32_t want = pat(o) | pat(o + 1) << 8 | pat(o + 2) << 16 |
                        (uint32_t)pat(o + 3) << 24;

        g_assert_cmphex(w, ==, want);
    }
}

static void write_block(QTestState *q, uint64_t sd, uint8_t seed)
{
    g_assert_true(wait_reg(q, sd + NORINTSTS, 2, NI_BWR, NI_BWR, 10 * MS));
    qtest_writew(q, sd + NORINTSTS, NI_BWR);
    for (unsigned i = 0; i < 512; i += 4) {
        qtest_writel(q, sd + BDATA, 0x01010101u * (uint8_t)(seed + i / 4));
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

/* ---- 12.3.6.3.6 eMMC PHY BIST ---- */

/* the PHY's DLL on (PHY_CTRL_5 FRQSEL for the SD clock), DLLRDY awaited */
static void dll_on(QTestState *q, unsigned frqsel)
{
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010001);   /* PDB, EN_RTRIM */
    qtest_clock_step(q, 10 * US);
    qtest_writel(q, SS0 + PHY_CTRL5, frqsel << 8);
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010003);   /* ENDLL */
    g_assert_true(wait_reg(q, SS0 + PHY_STAT1, 4, ST1_DLLRDY, ST1_DLLRDY,
                           100 * MS));
}

static void dll_off(QTestState *q)
{
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010001);
    qtest_writel(q, SS0 + PHY_CTRL5, 0);
}

/* BISTSTART rising, BISTDONE, BISTSTATUS; BISTSTART 0 clears BISTDONE */
static uint32_t bist_run(QTestState *q, unsigned mode)
{
    uint32_t st;

    qtest_writel(q, SS0 + PHY_CTRL6, BIST_ENABLE | BIST_MODE(mode));
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & ST1_BISTDONE, ==, 0);
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_ENABLE | BIST_START |
                 BIST_MODE(mode));
    g_assert_true(wait_reg(q, SS0 + PHY_STAT1, 4, ST1_BISTDONE,
                           ST1_BISTDONE, 100 * MS));
    st = qtest_readl(q, SS0 + PHY_STAT2);
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_ENABLE | BIST_MODE(mode));
    g_assert_true(wait_reg(q, SS0 + PHY_STAT1, 4, ST1_BISTDONE, 0, 10 * MS));
    return st;
}

/*
 * M17-M27, M33-M34: the non-HS200 modes with their configurations
 * (12.3.6.3.6.5.2-.5.5, .5.8): one run, BISTSTATUS[0] 1 is a pass
 */
static void test_bist_modes(void)
{
    QTestState *q = start_emmc();

    /* 50 MHz: base 200 MHz / (2 * 2) (12.3.6.3.6.3) */
    clock_on(q, SD0, 0x0200);
    qtest_writel(q, SS0 + PHY_CTRL4, (1u << 20) | (4u << 12)); /* OTAP */
    dll_off(q);
    g_assert_cmphex(bist_run(q, 6) & 1, ==, 1);     /* HS, delay chain */
    g_assert_cmphex(bist_run(q, 4) & 1, ==, 1);     /* DDR52, delay chain */
    dll_on(q, 4);                                   /* 80 to 50 MHz */
    g_assert_cmphex(bist_run(q, 5) & 1, ==, 1);     /* HS with DLL */
    g_assert_cmphex(bist_run(q, 3) & 1, ==, 1);     /* DDR52 with DLL */
    /* HS400: 200 MHz, DLL for 200 to 170 MHz, ITAPDLYENA 0, STRBSEL */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD0, 0);
    dll_off(q);
    qtest_writel(q, SS0 + PHY_CTRL4, (0x77u << 24) | (1u << 20) |
                 (4u << 12));
    dll_on(q, 0);
    g_assert_cmphex(bist_run(q, 2) & 1, ==, 1);
    stop(q);
}

/* 4 to 16 failing taps, all consecutive (around the 32 taps) */
static void check_hs200_vector(uint32_t v)
{
    int zeros = 32 - __builtin_popcount(v);
    int runs = 0;

    g_assert_cmpint(zeros, >=, 4);
    g_assert_cmpint(zeros, <=, 16);
    for (int i = 0; i < 32; i++) {
        bool now = !((v >> i) & 1), prev = !((v >> ((i + 31) % 32)) & 1);

        runs += now && !prev;
    }
    g_assert_cmpint(runs, ==, 1);
}

/*
 * HS200 with DLL (12.3.6.3.6.5.7): after DLLRDY one
 * match bit per receive tap; the failing taps form one run of 4 to 16
 * (12.3.6.3.6.6); the delay-chain mode gives the same kind of vector
 */
static void test_bist_hs200(void)
{
    QTestState *q = start_emmc();

    clock_on(q, SD0, 0);                            /* 200 MHz */
    qtest_writel(q, SS0 + PHY_CTRL4, (1u << 20) | (8u << 12));
    dll_on(q, 0);
    check_hs200_vector(bist_run(q, 0));
    dll_off(q);
    check_hs200_vector(bist_run(q, 1));
    stop(q);
}

/*
 * BISTSTART starts the BIST on its rising edge only with
 * BISTENABLE 1 (Table 12-289), and the BIST runs on SDCLK, which
 * software must provide through CLOCK_CONTROL (12.3.6.3.6.3)
 */
static void test_bist_start(void)
{
    QTestState *q = start_emmc();

    clock_on(q, SD0, 0x0400);                       /* 25 MHz, DS */
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_MODE(7));
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_START | BIST_MODE(7));
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & ST1_BISTDONE, ==, 0);
    qtest_writel(q, SS0 + PHY_CTRL6, 0);
    /* no SDCLK: nothing runs */
    qtest_writew(q, SD0 + CLKCON, 0x0400 | CC_INT_CLK_ENA);
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_ENABLE | BIST_MODE(7));
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_ENABLE | BIST_START |
                 BIST_MODE(7));
    qtest_clock_step(q, 10 * MS);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & ST1_BISTDONE, ==, 0);
    /* with SDCLK the next rising edge runs it */
    qtest_writew(q, SD0 + CLKCON, 0x0400 | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    g_assert_cmphex(bist_run(q, 7) & 1, ==, 1);
    stop(q);
}

/* PHY_CTRL_4: an output tap, and the input tap enable and select */
#define OTAP(n)         ((1u << 20) | ((uint32_t)(n) << 12))
#define ITAP_ENA        (1u << 8)
#define SELDLYRXCLK     (1u << 16)          /* PHY_CTRL_5 */

/*
 * outside HS200 the BIST runs once
 * with the programmed phases and reports one result in BISTSTATUS[0]
 * (12.3.6.3.6.1, Table 12-289); in these modes the receive path has no
 * phase shift (12.3.6.3.6.2.1-.2.5) and in HS400 the strobe captures the
 * data (12.3.6.3.6.2.8), so the receive tap the PHY is given does not
 * change the result, even a tap at which the HS200 run (which steps
 * through all 32 taps itself) shows a mismatch
 */
static void test_bist_rx_tap(void)
{
    QTestState *q = start_emmc();
    static const unsigned modes50[] = { 6, 4 };
    uint32_t v;
    unsigned bad;

    /* HS200 with the delay chain: find a receive tap that mismatches */
    clock_on(q, SD0, 0);                            /* 200 MHz */
    qtest_writel(q, SS0 + PHY_CTRL4, OTAP(8));
    v = bist_run(q, 1);
    g_assert_cmphex(v, !=, 0xffffffffu);
    bad = __builtin_ctz(~v);
    g_test_message("receive tap %u mismatches in HS200 (vector %08x)", bad,
                   v);
    /* HS400 with the DLL: the input tap enabled at that tap, or off */
    qtest_writel(q, SS0 + PHY_CTRL4, (0x77u << 24) | OTAP(4) | ITAP_ENA |
                 bad);
    dll_on(q, 0);
    g_assert_cmphex(bist_run(q, 2), ==, 1);
    qtest_writel(q, SS0 + PHY_CTRL4, (0x77u << 24) | OTAP(4) | bad);
    g_assert_cmphex(bist_run(q, 2), ==, 1);
    dll_off(q);
    /* DS at 25 MHz with the delay line's input tap at that tap */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD0, 0x0400);
    qtest_writel(q, SS0 + PHY_CTRL5, SELDLYRXCLK);
    qtest_writel(q, SS0 + PHY_CTRL4, ITAP_ENA | bad);
    g_assert_cmphex(bist_run(q, 7), ==, 1);
    /* 50 MHz: the delay-chain modes */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD0, 0x0200);
    qtest_writel(q, SS0 + PHY_CTRL4, OTAP(4) | ITAP_ENA | bad);
    for (unsigned i = 0; i < ARRAY_SIZE(modes50); i++) {
        g_assert_cmphex(bist_run(q, modes50[i]), ==, 1);
    }
    /* the DLL modes with the DLL's receive tap at that tap */
    dll_on(q, 4);
    qtest_writel(q, SS0 + PHY_CTRL4, OTAP(4) | ITAP_ENA | bad);
    g_assert_cmphex(bist_run(q, 5), ==, 1);
    g_assert_cmphex(bist_run(q, 3), ==, 1);
    stop(q);
}

/*
 * the BIST verifies the PHY including
 * its DLL (12.3.6.3.6.3), so a DLL mode is run after DLLRDY
 * (12.3.6.3.6.5.3.2, .5.5.2, .5.7.2, .5.8.2 step 1): without the DLL
 * locked it does not pass; the delay-chain modes have the DLL off
 * (12.3.6.3.6.2.3, .2.5, .2.7) and pass without it
 */
static void test_bist_dll_lock(void)
{
    QTestState *q = start_emmc();

    clock_on(q, SD0, 0x0200);                       /* 50 MHz */
    qtest_writel(q, SS0 + PHY_CTRL4, OTAP(4));
    dll_off(q);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & ST1_DLLRDY, ==, 0);
    g_assert_cmphex(bist_run(q, 6), ==, 1);         /* HS, delay chain */
    g_assert_cmphex(bist_run(q, 4), ==, 1);         /* DDR52, delay chain */
    g_assert_cmphex(bist_run(q, 5) & 1, ==, 0);     /* HS with DLL */
    g_assert_cmphex(bist_run(q, 3) & 1, ==, 0);     /* DDR52 with DLL */
    dll_on(q, 4);
    g_assert_cmphex(bist_run(q, 5), ==, 1);
    g_assert_cmphex(bist_run(q, 3), ==, 1);
    /* 200 MHz with the DLL off: HS200 and HS400 with DLL do not pass */
    dll_off(q);
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD0, 0);
    g_assert_cmphex(bist_run(q, 0), ==, 0);         /* HS200 with DLL */
    g_assert_cmphex(bist_run(q, 2) & 1, ==, 0);     /* HS400 */
    g_assert_cmphex(bist_run(q, 1), !=, 0);         /* HS200, delay chain */
    dll_on(q, 0);
    g_assert_cmphex(bist_run(q, 0), !=, 0);
    g_assert_cmphex(bist_run(q, 2), ==, 1);
    stop(q);
}

/*
 * with BISTENABLE 1 the BIST controller drives the PHY's data path
 * in place of the host (Table 12-289; the host should be off during
 * BIST, 12.3.6.3.6.3): a host command reaches no card and ends in
 * Command Timeout; with BISTENABLE 0 the host's signals are connected
 * again and the card answers
 */
static void test_bist_host_off(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_ENABLE | BIST_MODE(7));
    clr(q, SD0);
    cmd(q, SD0, 13, RCA, R1, 0);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x02, 0, 10 * MS));
    /* the BIST itself runs meanwhile (DS: SDCLK 25 MHz) */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD0, 0x0400);
    g_assert_cmphex(bist_run(q, 7), ==, 1);
    qtest_writel(q, SS0 + PHY_CTRL6, BIST_MODE(7));
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.2 SD clock control ---- */

/*
 * with PRESET_VALUE_ENA the host sets SDCLK_FRQSEL,
 * SDCLK_FRQSEL_UPBITS, CLKGEN_SEL (and the driver strength) from the
 * Preset Value register of the bus speed mode selected
 * (12.3.6.4.1.2.1 step 2, 12.3.6.4.1.2.3 step 3; sheet PRESET_VALUEn)
 */
static void check_preset(QTestState *q, unsigned uhs, unsigned preset)
{
    uint16_t p, cc, h2;

    qtest_writew(q, SD0 + HOSTCTL2, 0x8000 | 0x0008 | uhs);
    p = qtest_readw(q, SD0 + PRESET(preset));
    cc = qtest_readw(q, SD0 + CLKCON);
    h2 = qtest_readw(q, SD0 + HOSTCTL2);
    g_assert_cmphex(cc >> 8, ==, p & 0xff);
    g_assert_cmphex((cc >> 6) & 3, ==, (p >> 8) & 3);
    g_assert_cmphex((cc >> 5) & 1, ==, (p >> 10) & 1);
    g_assert_cmphex((h2 >> 4) & 3, ==, p >> 14);
}

static void test_clock_presets(void)
{
    QTestState *q = start_emmc();

    clock_on(q, SD0, 0x0400);
    /* SDR104 (HS200), SDR50, SDR25: Preset Value 6, 5, 4 */
    g_assert_cmphex(qtest_readw(q, SD0 + PRESET(6)) & 0x3ff, !=,
                    qtest_readw(q, SD0 + PRESET(5)) & 0x3ff);
    g_assert_cmphex(qtest_readw(q, SD0 + PRESET(5)) & 0x3ff, !=,
                    qtest_readw(q, SD0 + PRESET(4)) & 0x3ff);
    check_preset(q, 3, 6);
    check_preset(q, 2, 5);
    check_preset(q, 1, 4);
    check_preset(q, 3, 6);
    stop(q);
}

/*
 * PLL_ENA after the internal clock, INT_CLK_STABLE then
 * 1 (12.3.6.4.1.2.1 steps 5-6); SD_CLK_ENA 0 stops SDCLK, so nothing
 * goes out, while the internal clock runs on; a frequency change with
 * SDCLK stopped and PLL_ENA 0 (12.3.6.4.1.2.3)
 */
static void test_clock_pll_sdclk(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_SD_CLK_ENA |
                 CC_PLL_ENA);
    g_assert_true(wait_reg(q, SD0 + CLKCON, 2, CC_INT_CLK_STB | CC_PLL_ENA,
                           CC_INT_CLK_STB | CC_PLL_ENA, 150 * MS));
    /* SD clock stop: no command on the bus, internal clock still stable */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_PLL_ENA);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & CC_INT_CLK_STB, ==,
                    CC_INT_CLK_STB);
    clr(q, SD0);
    cmd(q, SD0, 13, RCA, R1, 0);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    /* frequency change to base / 4 (50 MHz) */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA);
    qtest_writew(q, SD0 + CLKCON, 0x0200 | CC_INT_CLK_ENA);
    qtest_writew(q, SD0 + CLKCON, 0x0200 | CC_INT_CLK_ENA | CC_PLL_ENA);
    g_assert_true(wait_reg(q, SD0 + CLKCON, 2, CC_INT_CLK_STB,
                           CC_INT_CLK_STB, 150 * MS));
    qtest_writew(q, SD0 + CLKCON, 0x0200 | CC_INT_CLK_ENA | CC_PLL_ENA |
                 CC_SD_CLK_ENA);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON), ==, 0x0200 |
                    CC_INT_CLK_ENA | CC_INT_CLK_STB | CC_PLL_ENA |
                    CC_SD_CLK_ENA);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    /* the PHY's DLL locks with FRQSEL for 80 to 50 MHz */
    dll_on(q, 4);
    stop(q);
}

/*
 * CLKGEN_SEL selects the Programmable Clock Mode only where the
 * host has one: with CAPABILITIES Clock Multiplier 0 (MMCSD0's reset,
 * subsystem CTL_CFG_3 bits 23:16) the bit is read-only 0, with a
 * non-zero multiplier it is R/W (sheet 160 CLOCK_CONTROL[5]; TRM
 * 12.3.6.4.1.2.1 step 1)
 */
#define CTL_CFG_3       0x018
#define CC_CLKGEN_SEL   0x0020

static void test_clock_clkgen_sel(void)
{
    QTestState *q = start_emmc();
    uint32_t c3 = qtest_readl(q, SS0 + CTL_CFG_3);

    g_assert_cmphex((qtest_readl(q, SD0 + 0x44) >> 16) & 0xff, ==, 0);
    qtest_writew(q, SD0 + CLKCON, CC_CLKGEN_SEL | CC_INT_CLK_ENA);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & CC_CLKGEN_SEL, ==, 0);
    qtest_writel(q, SS0 + CTL_CFG_3, (c3 & ~0x00ff0000u) | 0x00010000u);
    g_assert_cmphex((qtest_readl(q, SD0 + 0x44) >> 16) & 0xff, ==, 1);
    qtest_writew(q, SD0 + CLKCON, CC_CLKGEN_SEL | CC_INT_CLK_ENA);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON) & CC_CLKGEN_SEL, ==,
                    CC_CLKGEN_SEL);
    stop(q);
}

/* ---- 12.3.6.4.1.7 SD transaction generation, 12.3.6.4.1.8 abort ---- */

/* the write of COMMAND's upper byte issues the command */
static void test_cmd_upper_byte(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SD0 + ARGUMENT, RCA);
    qtest_writew(q, SD0 + TRNMOD, 0);
    qtest_writeb(q, SD0 + COMMAND, R1);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    qtest_writeb(q, SD0 + COMMAND + 1, 13);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_CMD, NI_CMD, MS));
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    stop(q);
}

/*
 * an infinite read (MULTI_BLK_SEL 1, BLK_CNT_ENA 0) runs
 * until an abort; while Command Inhibit (DAT) is 1 a data command is not
 * issued, a command without data is, and so is an abort command
 * (12.3.6.4.1.7.1.1 steps 2-4, 12.3.6.4.1.7.2 (3), 12.3.6.4.1.8,
 * 12.3.6.4.1.8.1)
 */
static void test_infinite_abort(void)
{
    QTestState *q = start_emmc();
    int b;

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00000200);
    cmd(q, SD0, 18, 2 * 512, R1 | DATA, TM_READ | TM_MULTI);
    for (b = 2; b < 6; b++) {
        read_block(q, SD0, b);
    }
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_XFER, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_DAT, ==,
                    PS_INH_DAT);
    /* a data command waits for Command Inhibit (DAT) */
    clr(q, SD0);
    cmd(q, SD0, 17, 0, R1 | DATA, TM_READ);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_CMD, ==, 0);
    /* a command without the DAT lines goes out: the card sends data */
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 13, RCA, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 5);
    /* asynchronous abort: CMD12 as an abort command, then both resets */
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x06, 0, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_DAT | PS_INH_CMD),
                    ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * Auto CMD12 ends a multiple-block read with Transfer Complete; its
 * response is the one the driver reads for the last block's errors
 * (12.3.6.4.1.7.1.2 notes 2, 3): RESPONSE_6/7 (R[39:8] of the auto
 * command, SD Host Controller spec 4.10), while RESPONSE_0/1 keep the
 * read command's
 */
static void test_auto_cmd12_response(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 4 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    read_block(q, SD0, 4);
    read_block(q, SD0, 5);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP6) >> 9) & 0xf, ==, 5);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * SDMA in version 4 mode (HOST_VER40_ENA 1): the address in
 * ADMA_SYS_ADDRESS, a stop with DMA Interrupt at each 4 KB boundary with
 * the address at the next position, a write of ADMA_SYS_ADDRESS resumes;
 * the end is Transfer Complete (12.3.6.4.1.7.2.2 steps 1, 10-14)
 */
static void test_sdma_v4(void)
{
    QTestState *q = start_emmc();
    uint64_t a = BUF + 0x800;
    int stops = 0;

    emmc_up(q);
    qtest_memset(q, BUF, 0, 0x3000);
    qtest_writew(q, SD0 + HOSTCTL2, 0x1008);    /* v4, 1.8 V */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x00);          /* SDMA */
    qtest_writel(q, SD0 + ADMASA, (uint32_t)a);
    qtest_writel(q, SD0 + ADMASA + 4, 0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00100200);     /* 16 x 512, 4 KB */
    cmd(q, SD0, 18, 0, R1 | DATA,
        TM_DMA | TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    for (;;) {
        uint64_t t;

        for (t = 0; t < 100 * MS; t += 100 * US) {
            if (qtest_readw(q, SD0 + NORINTSTS) & (NI_DMA | NI_XFER)) {
                break;
            }
            qtest_clock_step(q, 100 * US);
        }
        g_assert_cmpuint(t, <, 100 * MS);
        if (qtest_readw(q, SD0 + NORINTSTS) & NI_XFER) {
            break;
        }
        stops++;
        a = qtest_readl(q, SD0 + ADMASA);
        g_assert_cmphex(a & 0xfff, ==, 0);
        qtest_writew(q, SD0 + NORINTSTS, NI_DMA);
        qtest_writel(q, SD0 + ADMASA, (uint32_t)a);
    }
    g_assert_cmpint(stops, ==, 2);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_DMA, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_true(mem_is_image(q, BUF + 0x800, 0, 16 * 512));
    stop(q);
}

/*
 * 12.3.6.4.1.7.2.2 step 11: an SDMA transfer that ends exactly at a
 * buffer boundary: Transfer Complete, and no DMA Interrupt for that last
 * boundary (Transfer Complete has the priority). 16 x 512 bytes from a
 * 4 KB aligned address, 4 KB boundary: one DMA Interrupt at 4 KB, then
 * the end at 8 KB with Transfer Complete alone.
 */
static void test_sdma_end_on_boundary(void)
{
    QTestState *q = start_emmc();
    uint64_t a = BUF;
    int stops = 0;

    emmc_up(q);
    qtest_memset(q, BUF, 0, 0x3000);
    qtest_writew(q, SD0 + HOSTCTL2, 0x1008);    /* v4, 1.8 V */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x00);          /* SDMA */
    qtest_writel(q, SD0 + ADMASA, (uint32_t)a);
    qtest_writel(q, SD0 + ADMASA + 4, 0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00100200);     /* 16 x 512, 4 KB */
    cmd(q, SD0, 18, 0, R1 | DATA,
        TM_DMA | TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    for (;;) {
        uint64_t t;

        for (t = 0; t < 100 * MS; t += 100 * US) {
            if (qtest_readw(q, SD0 + NORINTSTS) & (NI_DMA | NI_XFER)) {
                break;
            }
            qtest_clock_step(q, 100 * US);
        }
        g_assert_cmpuint(t, <, 100 * MS);
        if (qtest_readw(q, SD0 + NORINTSTS) & NI_XFER) {
            break;
        }
        stops++;
        a = qtest_readl(q, SD0 + ADMASA);
        g_assert_cmphex(a, ==, BUF + 0x1000 * stops);
        qtest_writew(q, SD0 + NORINTSTS, NI_DMA);
        qtest_writel(q, SD0 + ADMASA, (uint32_t)a);
    }
    g_assert_cmpint(stops, ==, 1);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_DMA, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_true(mem_is_image(q, BUF, 0, 16 * 512));
    stop(q);
}

static void adma2_desc128(QTestState *q, uint64_t at, uint16_t attr,
                          uint16_t len, uint64_t addr)
{
    uint8_t d[16] = {};

    d[0] = attr;
    d[1] = attr >> 8;
    d[2] = len;
    d[3] = len >> 8;
    for (int i = 0; i < 8; i++) {
        d[4 + i] = addr >> (8 * i);
    }
    qtest_memwrite(q, at, d, sizeof(d));
}

/*
 * version 4 set-up with 64-bit addressing (12.3.6.4.2.1.1 step 7:
 * HOST_VER40_ENA, BIT64_ADDRESSING as CAPABILITIES ADDR_64BIT_SUPPORT_V4
 * allows): ADMA2 descriptors of 128 bits (SD Host Controller spec 4.10),
 * read scattered into two buffers
 */
static void test_adma2_v4_64(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    g_assert_cmphex(qtest_readl(q, SD0 + 0x40) & (1u << 27), ==, 1u << 27);
    qtest_memset(q, BUF, 0, 0x2000);
    qtest_memset(q, DESC, 0, 64);
    adma2_desc128(q, DESC, 0x21, 512, BUF);                 /* Tran */
    adma2_desc128(q, DESC + 16, 0x23, 512, BUF + 0x1000);   /* Tran, End */
    qtest_writew(q, SD0 + HOSTCTL2, 0x3008);    /* v4, 64 bit, 1.8 V */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x10);          /* ADMA2 */
    qtest_writel(q, SD0 + ADMASA, (uint32_t)DESC);
    qtest_writel(q, SD0 + ADMASA + 4, (uint32_t)(DESC >> 32));
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 16 * 512, R1 | DATA,
        TM_DMA | TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER,
                           100 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_true(mem_is_image(q, BUF, 16, 512));
    g_assert_true(mem_is_image(q, BUF + 0x1000, 17, 512));
    stop(q);
}

/*
 * ADMA_ERR_STATUS tells why an ADMA error came: descriptors that
 * end (End) before the block count is done give the length mismatch
 * (bit 2) with ADMA Error (12.3.6.4.1.7.2.3 step 15; sheet
 * ADMA_ERR_STATUS); the abort and the resets recover
 */
static void test_adma_length(void)
{
    QTestState *q = start_emmc();
    uint8_t d[8] = { 0x23, 0, 0x00, 0x02 };

    emmc_up(q);
    d[4] = (uint8_t)BUF;
    d[5] = (uint8_t)(BUF >> 8);
    d[6] = (uint8_t)(BUF >> 16);
    d[7] = (uint8_t)(BUF >> 24);
    qtest_memwrite(q, DESC, d, sizeof(d));
    qtest_writeb(q, SD0 + HOSTCTL1, 0x10);          /* ADMA2, 32 bit */
    qtest_writel(q, SD0 + ADMASA, (uint32_t)DESC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_DMA | TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_ADMA, EI_ADMA,
                           100 * MS));
    g_assert_cmphex(qtest_readb(q, SD0 + ADMAERR) & 0x04, ==, 0x04);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * after an ADMA error the driver writes 1 to ADMA_ERR_STATE (12.3.6.4.1.7.2.3
 * step 14): the register is read-only (sheet ADMA_ERR_STATUS, access R), so
 * the write leaves it; clearing ADMA Error in ERROR_INTR_STS leaves it too,
 * for step 15 to read the cause; Software Reset For All clears it
 */
static void test_adma_err_write(void)
{
    QTestState *q = start_emmc();
    uint8_t d[8] = { 0x23, 0, 0x00, 0x02 };
    uint8_t v;

    emmc_up(q);
    d[4] = (uint8_t)BUF;
    d[5] = (uint8_t)(BUF >> 8);
    d[6] = (uint8_t)(BUF >> 16);
    d[7] = (uint8_t)(BUF >> 24);
    qtest_memwrite(q, DESC, d, sizeof(d));
    qtest_writeb(q, SD0 + HOSTCTL1, 0x10);          /* ADMA2, 32 bit */
    qtest_writel(q, SD0 + ADMASA, (uint32_t)DESC);
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_DMA | TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_ADMA, EI_ADMA,
                           100 * MS));
    v = qtest_readb(q, SD0 + ADMAERR);
    g_assert_cmphex(v & 0x04, ==, 0x04);
    g_assert_cmphex(v & 0x03, !=, 0x02);            /* never 10b */
    qtest_writeb(q, SD0 + ADMAERR, 0x03);           /* step 14 */
    g_assert_cmphex(qtest_readb(q, SD0 + ADMAERR), ==, v);
    qtest_writel(q, SD0 + ADMAERR, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, SD0 + ADMAERR), ==, v);
    qtest_writew(q, SD0 + ERRINTSTS, EI_ADMA);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS) & EI_ADMA, ==, 0);
    g_assert_cmphex(qtest_readb(q, SD0 + ADMAERR), ==, v);
    qtest_writeb(q, SD0 + SWRST, 0x01);             /* For All */
    g_assert_cmphex(qtest_readb(q, SD0 + ADMAERR), ==, 0);
    stop(q);
}

/* ---- 12.3.6.4.1.12 Stop At Block Gap / Continue ---- */

/*
 * a read stop at a gap: DATA_LINE_ACTIVE 0 and
 * Block Gap Event first, RD_XFER_ACTIVE 0 with Transfer Complete when
 * the buffer is empty; Continue only with STOP_AT_BLK_GAP 0, which sets
 * the two active bits again and clears itself; the end by length without
 * Block Gap Event (12.3.6.4.1.12.3); then a synchronous abort at a gap
 * (12.3.6.4.1.8.2)
 */
static void test_gap_read(void)
{
    QTestState *q = start_emmc();
    uint32_t ps;

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 8 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    qtest_writeb(q, SD0 + BLKGAP, 0x81);            /* stop at the gap */
    read_block(q, SD0, 8);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_GAP | NI_BRR,
                           NI_GAP | NI_BRR, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_XFER, ==, 0);
    ps = qtest_readl(q, SD0 + PRNSTS);
    g_assert_cmphex(ps & (PS_DAT_ACTIVE | PS_RD_ACTIVE), ==, PS_RD_ACTIVE);
    read_block(q, SD0, 9);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_RD_ACTIVE, ==, 0);
    /* Continue while the stop request is still 1: not taken */
    clr(q, SD0);
    qtest_writeb(q, SD0 + BLKGAP, 0x83);
    qtest_clock_step(q, MS);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_BRR, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_DAT_ACTIVE, ==, 0);
    /* the driver clears the request, then Continue */
    qtest_writeb(q, SD0 + BLKGAP, 0x80);
    qtest_writeb(q, SD0 + BLKGAP, 0x82);
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP) & 0x03, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_RD_ACTIVE, ==,
                    PS_RD_ACTIVE);
    read_block(q, SD0, 10);
    /* the last block: DATA_LINE_ACTIVE 0, no Block Gap Event */
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    ps = qtest_readl(q, SD0 + PRNSTS);
    g_assert_cmphex(ps & (PS_DAT_ACTIVE | PS_RD_ACTIVE), ==, PS_RD_ACTIVE);
    read_block(q, SD0, 11);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_GAP, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_RD_ACTIVE, ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);

    /* synchronous abort: stop at a gap, Transfer Complete, CMD12, resets */
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 8 * 512, R1 | DATA, TM_BCNT | TM_READ | TM_MULTI);
    qtest_writeb(q, SD0 + BLKGAP, 0x81);
    read_block(q, SD0, 8);
    read_block(q, SD0, 9);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER | NI_GAP,
                           NI_XFER | NI_GAP, MS));
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    qtest_writeb(q, SD0 + BLKGAP, 0x80);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * a read stop with Read Wait on (RDWAIT_CTRL 1): the stop is accepted at
 * the gap as without it, DATA_LINE_ACTIVE 0 and Block Gap Event first,
 * RD_XFER_ACTIVE 0 with Transfer Complete once the buffer is read;
 * RDWAIT_CTRL keeps its 1 through the stop and the Continue
 * (12.3.6.4.1.12.3)
 */
static void test_gap_read_wait(void)
{
    QTestState *q = start_emmc();
    uint32_t ps;

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00040200);
    cmd(q, SD0, 18, 8 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    qtest_writeb(q, SD0 + BLKGAP, 0x85);    /* Read Wait, stop at the gap */
    read_block(q, SD0, 8);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_GAP | NI_BRR,
                           NI_GAP | NI_BRR, 10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_XFER, ==, 0);
    ps = qtest_readl(q, SD0 + PRNSTS);
    g_assert_cmphex(ps & (PS_DAT_ACTIVE | PS_RD_ACTIVE), ==, PS_RD_ACTIVE);
    read_block(q, SD0, 9);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_RD_ACTIVE, ==, 0);
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP) & 0x07, ==, 0x05);
    /* the driver clears the request, then Continue */
    clr(q, SD0);
    qtest_writeb(q, SD0 + BLKGAP, 0x84);
    qtest_writeb(q, SD0 + BLKGAP, 0x86);
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP) & 0x07, ==, 0x04);
    ps = qtest_readl(q, SD0 + PRNSTS);
    g_assert_cmphex(ps & PS_RD_ACTIVE, ==, PS_RD_ACTIVE);
    read_block(q, SD0, 10);
    read_block(q, SD0, 11);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_GAP, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_RD_ACTIVE, ==, 0);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/*
 * a stop request during the last block is not
 * accepted: the transfer ends normally with Transfer Complete and no
 * Block Gap Event, the active bits 0 (12.3.6.4.1.12.3, 12.3.6.4.1.12.4)
 */
static void test_gap_last_block(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    /* read */
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 12 * 512, R1 | DATA,
        TM_BCNT | TM_ACMD12 | TM_READ | TM_MULTI);
    read_block(q, SD0, 12);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    qtest_writeb(q, SD0 + BLKGAP, 0x81);
    read_block(q, SD0, 13);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_GAP, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) &
                    (PS_RD_ACTIVE | PS_DAT_ACTIVE | PS_INH_DAT), ==, 0);
    qtest_writeb(q, SD0 + BLKGAP, 0x80);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    /* write */
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 25, 40 * 512, R1 | DATA, TM_BCNT | TM_ACMD12 | TM_MULTI);
    write_block(q, SD0, 0x31);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BWR, NI_BWR, 10 * MS));
    qtest_writeb(q, SD0 + BLKGAP, 0x81);
    write_block(q, SD0, 0x57);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER,
                           10 * MS));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & NI_GAP, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) &
                    (PS_WR_ACTIVE | PS_DAT_ACTIVE | PS_INH_DAT), ==, 0);
    qtest_writeb(q, SD0 + BLKGAP, 0x80);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    /* both blocks reached the card */
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 17, 41 * 512, R1 | DATA, TM_READ);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD0 + BDATA), ==, 0x57575757u);
    stop(q);
}

/* ---- 12.3.6.4.1.10 error recovery: the line levels ---- */

/*
 * PRESENTSTATE shows the CMD and DAT[3:0] levels (Table
 * 12-288 lines; sheet PRESENTSTATE[24:20]); after a DAT-line error, its
 * reset and the abort, the DAT lines read high: a recoverable error
 * (12.3.6.4.1.10.1 steps 6-17)
 */
static void test_line_levels(void)
{
    QTestState *q = start_emmc();

    emmc_up(q);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_CMD_LVL | PS_DAT30),
                    ==, PS_CMD_LVL | PS_DAT30);
    /* a data CRC error on a multiple-block read */
    qobject_unref(qtest_qmp_assert_success_ref(q,
        "{'execute': 'qom-set', 'arguments': {'path': "
        "'/machine/soc/main_sdhci0', 'property': 'inject-error', "
        "'value': %u}}", EI_DATA_CRC));
    qtest_writel(q, SD0 + BLKSIZE, 0x00020200);
    cmd(q, SD0, 18, 0, R1 | DATA, TM_BCNT | TM_READ | TM_MULTI);
    g_assert_true(wait_reg(q, SD0 + ERRINTSTS, 2, EI_DATA_CRC, EI_DATA_CRC,
                           10 * MS));
    qtest_writew(q, SD0 + ERRINTSIGEN, 0);
    qtest_writeb(q, SD0 + SWRST, 0x04);             /* DAT line error */
    g_assert_true(wait_reg(q, SD0 + SWRST, 1, 0x04, 0, 10 * MS));
    clr(q, SD0);
    g_assert_cmphex(cmd(q, SD0, 12, 0, R1B | ABORT, 0) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    g_assert_true(wait_reg(q, SD0 + PRNSTS, 4, PS_INH_CMD | PS_INH_DAT, 0,
                           10 * MS));
    qtest_clock_step(q, 50 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_CMD_LVL | PS_DAT30),
                    ==, PS_CMD_LVL | PS_DAT30);
    g_assert_cmpuint(card_state(q, SD0), ==, 4);
    stop(q);
}

/* ---- 12.3.6.4.1.11 wakeup (MMCSD1, card detect by the test level) ---- */

/*
 * wakeup factors in WAKEUP_CONTROL: with the signal enables
 * cleared, an enabled card insertion or removal still wakes the system
 * (the module's one interrupt request); a factor not enabled does not
 * (12.3.6.4.1.11 figures 12-200, 12-201; sheet WAKEUP_CONTROL)
 */
static void test_wakeup(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    qtest_writew(q, SD1 + NORINTSTSEN, NI_INS | NI_REM);
    qtest_writew(q, SD1 + NORINTSIGEN, 0);
    clr(q, SD1);
    /* before standby: insertion enabled as a wakeup factor */
    qtest_writeb(q, SD1 + WAKCON, 0x02);
    g_assert_false(qtest_get_irq(q, IRQ_SD1));
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);          /* card in */
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_INS, NI_INS, 2000 * MS));
    g_assert_true(qtest_get_irq(q, IRQ_SD1));
    /* after the wakeup: factors off, statuses cleared */
    qtest_writeb(q, SD1 + WAKCON, 0x00);
    qtest_writew(q, SD1 + NORINTSTS, NI_INS);
    g_assert_false(qtest_get_irq(q, IRQ_SD1));
    /* a removal with only insertion enabled: no wakeup */
    qtest_writeb(q, SD1 + WAKCON, 0x02);
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);          /* card out */
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_REM, NI_REM, 2000 * MS));
    g_assert_false(qtest_get_irq(q, IRQ_SD1));
    qtest_writeb(q, SD1 + WAKCON, 0x00);
    qtest_writew(q, SD1 + NORINTSTS, NI_REM);
    /* removal enabled */
    qtest_writeb(q, SD1 + WAKCON, 0x04);
    qtest_writeb(q, SD1 + HOSTCTL1, 0xc0);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_INS, NI_INS, 2000 * MS));
    qtest_writew(q, SD1 + NORINTSTS, NI_INS);
    g_assert_false(qtest_get_irq(q, IRQ_SD1));
    qtest_writeb(q, SD1 + HOSTCTL1, 0x80);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_REM, NI_REM, 2000 * MS));
    g_assert_true(qtest_get_irq(q, IRQ_SD1));
    qtest_quit(q);
}

/* ---- 12.3.6.4.1.6 SD card initialisation (MMCSD1) ---- */

static void sd_host_up(QTestState *q)
{
    qtest_writel(q, SS1 + PHY_CTRL1, 0);            /* pads to MMCSD1 */
    host_up(q, SD1, 0x0f);                          /* 3.3 V, power */
    qtest_writew(q, SD1 + CLKCON, CC_INT_CLK_ENA);
    clock_on(q, SD1, 0x8000);                       /* base / 256 */
}

/*
 * CMD5 gets no answer from a memory card without SDIO
 * (Command Timeout); ACMD41 with voltage window 0 only reads the OCR and
 * leaves the card in idle (CMD2 is not answered); with the window and HCS
 * the card leaves busy and CCS tells a high-capacity card (12.3.6.4.1.6
 * steps 5-6, 12, 19-24)
 */
static void test_sd_init(void)
{
    QTestState *q = start_img(1, 4ULL * 1024 * 1024 * 1024, false, "");
    uint32_t ocr = 0;
    int i;

    sd_host_up(q);
    cmd(q, SD1, 0, 0, 0, 0);
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 8, 0x1aa, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_cmphex(qtest_readl(q, SD1 + RSP0) & 0xfff, ==, 0x1aa);
    /* CMD5: no SDIO function, no response */
    clr(q, SD1);
    cmd(q, SD1, 5, 0, R3, 0);
    g_assert_true(wait_reg(q, SD1 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, SD1 + SWRST, 0x02);
    /* ACMD41 inquiry: OCR, initialisation not started */
    clr(q, SD1);
    cmd(q, SD1, 55, 0, R1, 0);
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 41, 0, R3, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    ocr = qtest_readl(q, SD1 + RSP0);
    g_assert_cmphex(ocr & 0x80000000u, ==, 0);     /* not ready */
    clr(q, SD1);
    cmd(q, SD1, 2, 0, R2, 0);
    g_assert_true(wait_reg(q, SD1 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, SD1 + SWRST, 0x02);
    /* initialisation with HCS until busy is released */
    for (i = 0; i < 100; i++) {
        clr(q, SD1);
        cmd(q, SD1, 55, 0, R1, 0);
        clr(q, SD1);
        cmd(q, SD1, 41, 0x40300000, R3, 0);
        ocr = qtest_readl(q, SD1 + RSP0);
        if (ocr & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    g_assert_cmpint(i, <, 100);
    g_assert_cmphex(ocr & 0x40000000u, ==, 0x40000000u);    /* CCS */
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 2, 0, R2, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    stop(q);
}

/* the command gets no response: Command Timeout, CMD line reset after */
static void no_response(QTestState *q, unsigned idx, uint32_t arg,
                        unsigned fl)
{
    clr(q, SD1);
    cmd(q, SD1, idx, arg, fl, 0);
    g_assert_true(wait_reg(q, SD1 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, SD1 + SWRST, 0x02);
}

/*
 * ACMD41 that offers only a supply voltage outside the card's window
 * (OCR bit 7, the low voltage range, where the card takes 2.7-3.6 V,
 * bits 23:15) gets no response and puts the card in inactive state: it
 * answers nothing after, CMD0 included (12.3.6.4.1.6 steps 14 and 21)
 */
static void test_sd_acmd41_window(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, false, "");

    sd_host_up(q);
    cmd(q, SD1, 0, 0, 0, 0);
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 8, 0x1aa, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 55, 0, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    no_response(q, 41, 0x40000080, R3);             /* HCS, 1.7-1.95 V */
    no_response(q, 55, 0, R1);
    cmd(q, SD1, 0, 0, 0, 0);
    no_response(q, 8, 0x1aa, R1);
    no_response(q, 55, 0, R1);
    stop(q);
}

/*
 * the bus width: ACMD6 switches the card to 4 bits and
 * HOST_CONTROL1 DATA_WIDTH 1 the host (12.3.6.4.1.4 steps 4-5); the SD
 * status (ACMD13) then shows the 4-bit bus
 */
static void test_sd_bus_width(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, false, "");
    uint32_t rca, w;
    int i;

    sd_host_up(q);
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
    cmd(q, SD1, 55, rca, R1, 0);
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 6, 2, R1, 0) & (NI_CMD | NI_ERR), ==, NI_CMD);
    qtest_writeb(q, SD1 + HOSTCTL1, 0x02);          /* 4-bit */
    g_assert_cmphex(qtest_readb(q, SD1 + HOSTCTL1) & 0x02, ==, 0x02);
    clr(q, SD1);
    cmd(q, SD1, 55, rca, R1, 0);
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010040);     /* 64 bytes */
    cmd(q, SD1, 13, 0, R1 | DATA, TM_READ);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    w = qtest_readl(q, SD1 + BDATA);
    g_assert_cmphex((w >> 6) & 3, ==, 2);           /* DAT_BUS_WIDTH 4 */
    for (i = 4; i < 64; i += 4) {
        qtest_readl(q, SD1 + BDATA);
    }
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    stop(q);
}

/* MMCSD1's SD card to transfer state; returns its RCA (bits 31:16) */
static uint32_t sd_up(QTestState *q)
{
    uint32_t rca;
    int i;

    sd_host_up(q);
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
 * the card reports a command's errors in its R1 status
 * (12.3.6.4.1.7.1.2 step 7: here BLOCK_LEN_ERROR, bit 29, for a block
 * length of 0); a locked card shows CARD_IS_LOCKED (bit 25) in the CMD55
 * response (12.3.6.4.1.6 step 13) and cannot change its bus width until
 * it is unlocked (12.3.6.4.1.4): ACMD6 gets no answer while it is locked,
 * and is taken after the card is unlocked (here by a forced erase)
 */
static void test_sd_lock(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, false, "");
    uint32_t rca = sd_up(q);

    g_assert_cmphex(cmd(q, SD1, 16, 0, R1, 0) & (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_cmphex(qtest_readl(q, SD1 + RSP0) & (1u << 29), ==, 1u << 29);
    clr(q, SD1);
    cmd(q, SD1, 16, 6, R1, 0);
    sd_lock_cmd(q, 0x05);                           /* set password, lock */
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 55, rca, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    g_assert_cmphex(qtest_readl(q, SD1 + RSP0) & (1u << 25), ==, 1u << 25);
    clr(q, SD1);
    cmd(q, SD1, 6, 2, R1, 0);                       /* ACMD6: refused */
    g_assert_true(wait_reg(q, SD1 + ERRINTSTS, 2, EI_CMD_TIMEOUT,
                           EI_CMD_TIMEOUT, 10 * MS));
    qtest_writeb(q, SD1 + SWRST, 0x02);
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
    clr(q, SD1);
    cmd(q, SD1, 55, rca, R1, 0);
    g_assert_cmphex(qtest_readl(q, SD1 + RSP0) & (1u << 25), ==, 0);
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 6, 2, R1, 0) & (NI_CMD | NI_ERR), ==, NI_CMD);
    stop(q);
}

/*
 * after a write, ACMD22 (SEND_NUM_WR_BLOCKS) gives the number of
 * blocks written well, for a retry after an error (12.3.6.4.1.10): a
 * 32-bit count, most significant byte first (SD Physical Layer
 * Specification 3.01, which TI names in 12.3.6.1.1), so one block reads
 * as bytes 00 00 00 01 through the little-endian DATA_PORT
 */
static void test_sd_num_wr_blocks(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, false, "");
    uint32_t rca = sd_up(q);

    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010200);
    g_assert_cmphex(cmd(q, SD1, 24, 6 * 512, R1 | DATA, 0) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    write_block(q, SD1, 0x40);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, 10 * MS));
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 55, rca, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010004);
    g_assert_cmphex(cmd(q, SD1, 22, 0, R1 | DATA, TM_READ) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    g_assert_cmphex(qtest_readl(q, SD1 + BDATA), ==, 0x01000000);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    stop(q);
}

/*
 * 12.3.6.4.1.6 step 25: a card of 2 GB or less answers ACMD41 (HCS
 * 1) with CCS 0 once busy ends: a Standard Capacity card (byte
 * addressing); the 4 GB card of /j784s4-mmcsd-doc/sd/init gives CCS 1
 */
static void test_sd_ccs0(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, false, "");
    uint32_t ocr = 0;
    int i;

    sd_host_up(q);
    cmd(q, SD1, 0, 0, 0, 0);
    cmd(q, SD1, 8, 0x1aa, R1, 0);
    for (i = 0; i < 100; i++) {
        clr(q, SD1);
        cmd(q, SD1, 55, 0, R1, 0);
        clr(q, SD1);
        cmd(q, SD1, 41, 0x40300000, R3, 0);
        ocr = qtest_readl(q, SD1 + RSP0);
        if (ocr & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    g_assert_cmpint(i, <, 100);
    g_assert_cmphex(ocr & 0x40000000u, ==, 0);              /* CCS 0 */
    stop(q);
}

/*
 * 12.3.6.4.1.7.1.2 note 3: with no Auto CMD12, the error of the
 * last block read (a CMD18 running past the end of the card) shows in
 * the response of the next command (here the CMD12 software sends), and
 * only there: the CMD13 after it is clean. 64 MB SD card (byte
 * addressing), CMD18 at the last block, block count 2.
 * The bit is OUT_OF_RANGE (bit 31), as TI's note 3 and the SD spec
 * (4.10.1) name it, and ADDRESS_ERROR (bit 30, misaligned) stays clear.
 */
static void test_sd_error_next_r1(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, false, "");
    uint32_t rca = sd_up(q);
    uint32_t r;

    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00020200);
    g_assert_cmphex(cmd(q, SD1, 18, 64 * 1024 * 1024 - 512, R1 | DATA,
                        TM_BCNT | TM_READ | TM_MULTI) & (NI_CMD | NI_ERR),
                    ==, NI_CMD);
    g_assert_cmphex(qtest_readl(q, SD1 + RSP0) & 0xc0000000u, ==, 0);
    for (int blk = 0; blk < 2; blk++) {
        g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BRR, NI_BRR,
                               10 * MS));
        qtest_writew(q, SD1 + NORINTSTS, NI_BRR);
        for (unsigned i = 0; i < 512; i += 4) {
            (void)qtest_readl(q, SD1 + BDATA);
        }
    }
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER,
                           10 * MS));
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 12, 0, R1B, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    r = qtest_readl(q, SD1 + RSP0);
    g_assert_cmphex(r & 0xc0000000u, ==, 0x80000000u);    /* OUT_OF_RANGE */
    g_assert_true(wait_reg(q, SD1 + PRNSTS, 4, PS_INH_DAT | PS_INH_CMD, 0,
                           10 * MS));
    clr(q, SD1);
    g_assert_cmphex(cmd(q, SD1, 13, rca, R1, 0) & (NI_CMD | NI_ERR), ==,
                    NI_CMD);
    r = qtest_readl(q, SD1 + RSP0);
    g_assert_cmphex(r & 0xc0000000u, ==, 0);
    g_assert_cmpuint((r >> 9) & 0xf, ==, 4);
    stop(q);
}

/* ---- 12.3.6.3.1 the subsystem's reset ---- */

#define PSC0            0x00400000ULL
#define PSC_PTCMD       (PSC0 + 0x120)
#define PSC_PTSTAT      (PSC0 + 0x128)
#define PSC_MDSTAT(j)   (PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)    (PSC0 + 0xa00 + 4 * (j))
#define EA_SEC_EN_SET0  0x080               /* ECC aggregator */
#define EA_DED_EN_SET0  0x180

static void psc_go(QTestState *q, unsigned lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(q, PSC_MDCTL(lpsc));

    qtest_writel(q, PSC_MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(q, PSC_PTCMD, 1);
    g_assert_true(wait_reg(q, PSC_PTSTAT, 4, 1, 0, 10 * MS));
    g_assert_true(wait_reg(q, PSC_MDSTAT(lpsc), 4, 0x3f, next, 10 * MS));
}

/*
 * the reset of the MMCSD subsystem (MMCSD_RST, Table 12-286; the
 * module's LPSC through SwRstDisable, TRM 5.2) resets all of its parts
 * (12.3.6.3.1, Figure 12-173): the host controller, the subsystem and PHY
 * registers and the two ECC aggregators (RXMEM, TXMEM); the other
 * instance keeps its values
 */
static void test_reset_ecc_aggr(void)
{
    static const struct {
        unsigned lpsc;
        uint64_t sd, ss, aggr[2];
    } in[2] = {
        { 25, SD0, SS0, { 0x02a24000ULL, 0x02a25000ULL } },
        { 23, SD1, SS1, { 0x02a26000ULL, 0x02a27000ULL } },
    };
    QTestState *q = start_emmc();

    for (int k = 0; k < 2; k++) {
        psc_go(q, in[k].lpsc, 3);
    }
    for (int k = 0; k < 2; k++) {
        int o = !k;

        for (int j = 0; j < 2; j++) {
            for (int a = 0; a < 2; a++) {
                qtest_writel(q, in[j].aggr[a] + EA_SEC_EN_SET0, 1);
                qtest_writel(q, in[j].aggr[a] + EA_DED_EN_SET0, 1);
            }
            qtest_writew(q, in[j].sd + BLKSIZE, 0x200);
        }
        psc_go(q, in[k].lpsc, 0);                   /* SwRstDisable */
        psc_go(q, in[k].lpsc, 3);
        g_assert_cmphex(qtest_readw(q, in[k].sd + BLKSIZE), ==, 0);
        g_assert_cmphex(qtest_readw(q, in[o].sd + BLKSIZE), ==, 0x200);
        for (int a = 0; a < 2; a++) {
            g_assert_cmphex(qtest_readl(q, in[k].aggr[a] + EA_SEC_EN_SET0),
                            ==, 0);
            g_assert_cmphex(qtest_readl(q, in[k].aggr[a] + EA_DED_EN_SET0),
                            ==, 0);
            g_assert_cmphex(qtest_readl(q, in[o].aggr[a] + EA_SEC_EN_SET0),
                            ==, 1);
            g_assert_cmphex(qtest_readl(q, in[o].aggr[a] + EA_DED_EN_SET0),
                            ==, 1);
        }
    }
    stop(q);
}

/* ---- 12.3.6.1.1 features: eMMC High Speed SDR, SD High Speed ---- */

/* eMMC CMD6 (write byte): the R1 of CMD6, then the status by CMD13 */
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

/*
 * MMCSD0's eMMC in High Speed SDR (12.3.6.1.1): HS_TIMING 1
 * and a 4-bit bus by CMD6, HOST_CONTROL1 HIGH_SPEED_ENA and DATA_WIDTH,
 * SDCLK 50 MHz; EXT_CSD shows both and the data read is the image's
 */
static void test_emmc_hs_sdr(void)
{
    QTestState *q = start_emmc();
    uint32_t w[128];

    emmc_up(q);
    g_assert_cmphex(emmc_switch(q, 185, 1) & 0x80, ==, 0);   /* HS_TIMING */
    g_assert_cmphex(emmc_switch(q, 183, 1) & 0x80, ==, 0);   /* 4 bits */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x06);  /* HIGH_SPEED_ENA, DATA_WIDTH */
    qtest_writew(q, SD0 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD0, 0x0200);                       /* 200 / 4 = 50 MHz */
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 8, 0, R1 | DATA, TM_READ);          /* SEND_EXT_CSD */
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    for (int i = 0; i < 128; i++) {
        w[i] = qtest_readl(q, SD0 + BDATA);
    }
    g_assert_cmphex((w[183 / 4] >> (8 * (183 % 4))) & 0xff, ==, 1);
    g_assert_cmphex((w[185 / 4] >> (8 * (185 % 4))) & 0xff, ==, 1);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    clr(q, SD0);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, SD0, 17, 7 * 512, R1 | DATA, TM_READ);
    read_block(q, SD0, 7);
    g_assert_true(wait_reg(q, SD0 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    stop(q);
}

/* CMD6 SWITCH_FUNC: the 64-byte status, function group 1's in w[] */
static void sd_switch_func(QTestState *q, uint32_t arg, uint32_t *w)
{
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010040);
    g_assert_cmphex(cmd(q, SD1, 6, arg, R1 | DATA, TM_READ) &
                    (NI_CMD | NI_ERR), ==, NI_CMD);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_BRR, NI_BRR, 10 * MS));
    for (int i = 0; i < 16; i++) {
        w[i] = qtest_readl(q, SD1 + BDATA);
    }
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
}

/*
 * MMCSD1's SD card in High Speed (12.3.6.1.1; the switch function
 * of the SD Physical Layer Specification 3.01 TI names): the check
 * (mode 0) lists access mode High Speed (group 1, function 1) and gives
 * it as selectable; the set (mode 1) switches to it; the host then runs
 * with HIGH_SPEED_ENA at 50 MHz and reads the image
 */
static void test_sd_high_speed(void)
{
    QTestState *q = start_img(1, 64 * 1024 * 1024, true, "");
    uint32_t w[16];

    sd_up(q);
    sd_switch_func(q, 0x00fffff1, w);
    g_assert_cmphex((w[3] >> 8) & 0x02, ==, 0x02);  /* bit 401 */
    g_assert_cmphex(w[4] & 0x0f, ==, 1);
    sd_switch_func(q, 0x80fffff1, w);
    g_assert_cmphex(w[4] & 0x0f, ==, 1);
    qtest_writeb(q, SD1 + HOSTCTL1, 0x04);          /* HIGH_SPEED_ENA */
    qtest_writew(q, SD1 + CLKCON, CC_INT_CLK_ENA | CC_INT_CLK_STB);
    clock_on(q, SD1, 0x0200);                       /* 50 MHz */
    clr(q, SD1);
    qtest_writel(q, SD1 + BLKSIZE, 0x00010200);
    cmd(q, SD1, 17, 3 * 512, R1 | DATA, TM_READ);
    read_block(q, SD1, 3);
    g_assert_true(wait_reg(q, SD1 + NORINTSTS, 2, NI_XFER, NI_XFER, MS));
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-mmcsd-doc/bist/modes", test_bist_modes);
    qtest_add_func("/j784s4-mmcsd-doc/bist/hs200", test_bist_hs200);
    qtest_add_func("/j784s4-mmcsd-doc/bist/start", test_bist_start);
    qtest_add_func("/j784s4-mmcsd-doc/bist/rx-tap", test_bist_rx_tap);
    qtest_add_func("/j784s4-mmcsd-doc/bist/dll-lock", test_bist_dll_lock);
    qtest_add_func("/j784s4-mmcsd-doc/bist/host-off", test_bist_host_off);
    qtest_add_func("/j784s4-mmcsd-doc/reset/ecc-aggr", test_reset_ecc_aggr);
    qtest_add_func("/j784s4-mmcsd-doc/emmc/hs-sdr", test_emmc_hs_sdr);
    qtest_add_func("/j784s4-mmcsd-doc/sd/high-speed", test_sd_high_speed);
    qtest_add_func("/j784s4-mmcsd-doc/sd/num-wr-blocks",
                   test_sd_num_wr_blocks);
    qtest_add_func("/j784s4-mmcsd-doc/sd/acmd41-window",
                   test_sd_acmd41_window);
    qtest_add_func("/j784s4-mmcsd-doc/clock/presets", test_clock_presets);
    qtest_add_func("/j784s4-mmcsd-doc/clock/pll-sdclk", test_clock_pll_sdclk);
    qtest_add_func("/j784s4-mmcsd-doc/clock/clkgen-sel",
                   test_clock_clkgen_sel);
    qtest_add_func("/j784s4-mmcsd-doc/cmd/upper-byte", test_cmd_upper_byte);
    qtest_add_func("/j784s4-mmcsd-doc/cmd/infinite-abort",
                   test_infinite_abort);
    qtest_add_func("/j784s4-mmcsd-doc/xfer/auto-cmd12-response",
                   test_auto_cmd12_response);
    qtest_add_func("/j784s4-mmcsd-doc/xfer/sdma-v4", test_sdma_v4);
    qtest_add_func("/j784s4-mmcsd-doc/xfer/adma2-v4-64", test_adma2_v4_64);
    qtest_add_func("/j784s4-mmcsd-doc/xfer/adma-length", test_adma_length);
    qtest_add_func("/j784s4-mmcsd-doc/xfer/adma-err-write",
                   test_adma_err_write);
    qtest_add_func("/j784s4-mmcsd-doc/gap/read", test_gap_read);
    qtest_add_func("/j784s4-mmcsd-doc/gap/read-wait", test_gap_read_wait);
    qtest_add_func("/j784s4-mmcsd-doc/gap/last-block", test_gap_last_block);
    qtest_add_func("/j784s4-mmcsd-doc/lines/levels", test_line_levels);
    qtest_add_func("/j784s4-mmcsd-doc/wakeup/insert-remove", test_wakeup);
    qtest_add_func("/j784s4-mmcsd-doc/sd/init", test_sd_init);
    qtest_add_func("/j784s4-mmcsd-doc/sd/bus-width", test_sd_bus_width);
    qtest_add_func("/j784s4-mmcsd-doc/sd/lock", test_sd_lock);
    qtest_add_func("/j784s4-mmcsd-doc/sd/ccs0", test_sd_ccs0);
    qtest_add_func("/j784s4-mmcsd-doc/sd/error-next-r1",
                   test_sd_error_next_r1);
    qtest_add_func("/j784s4-mmcsd-doc/xfer/sdma-end-on-boundary",
                   test_sdma_end_on_boundary);
    return g_test_run();
}
