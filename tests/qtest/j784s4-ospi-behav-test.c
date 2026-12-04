/*
 * QTest: TI J784S4 OSPI0/OSPI1 and the FSS around them, by behaviour (the
 * implementer's own cases; the independent ones are
 * indep/ospi-indep-test.c).
 *
 * TI J784S4 TRM SPRUJ52E 12.3.1 (FSS) and 12.3.2 (OSPI), register workbook
 * sheets 118 (MCU_FSS0), 119 (MCU_FSS0_FSAS_0), 121/122
 * (MCU_FSS0_OSPI_0/1), 76 (CTRL_MMR_CFG0_MCU_FSS_CTRL), interrupt appendix.
 *
 * The flashes are blank (FFh) without -drive; the cases program what they
 * read. OSPI1's flash model is mt25qu512a (256-byte pages).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define OSPI0       0x47040000ULL
#define OSPI0_DATA  0x500000000ULL
#define OSPI1       0x47050000ULL
#define OSPI1_DATA  0x700000000ULL
#define OSPI1_R0    0x600000000ULL
#define OSPI1_BOOT  0x58000000ULL
#define OSPI1_WRAP  0x47054000ULL
#define OSPI1_PATH  "/machine/soc/ospi1"
#define FSS         0x47000000ULL
#define FSS_PATH    "/machine/soc/mcu_fss0"
#define FSAS        0x47010000ULL
#define REGION0     0x400000000ULL
#define GIC_FSAS    (876 - 32)  /* GIC500SS_SPI_IN_876: QEMU GIC input */
#define MCU_ESM_RAW0 0x40800400ULL
#define MCU_FSS_CTRL 0x40f040a0ULL

#define CONFIG      0x00
#define RD_INSTR    0x04
#define WR_INSTR    0x08
#define DEV_DELAY   0x0c
#define SRAM_PART   0x18
#define DMA_PERIPH  0x20
#define SRAM_FILL   0x2c
#define TX_THRESH   0x30
#define RX_THRESH   0x34
#define WR_COMPL    0x38
#define POLLS_EXP   0x3c
#define IRQ_STS     0x40
#define IRQ_MASK    0x44
#define WP_LOW      0x50
#define WP_UP       0x54
#define WP_CTRL     0x58
#define IRD_CTRL    0x60
#define IRD_WMARK   0x64
#define IRD_START   0x68
#define IRD_NUM     0x6c
#define IWR_CTRL    0x70
#define IWR_WMARK   0x74
#define IWR_START   0x78
#define IWR_NUM     0x7c
#define CMD_MEM     0x8c
#define CMD_CTRL    0x90
#define CMD_ADDR    0x94
#define RD_DATA_LO  0xa0
#define RD_DATA_UP  0xa4
#define WR_DATA_LO  0xa8
#define POLL_STS    0xb0

#define CFG_IDLE    (1u << 31)
#define CFG_RST     0x80780081

#define I_MODE_FAIL (1u << 0)
#define I_OP_DONE   (1u << 2)
#define I_REJECT    (1u << 3)
#define I_PROT      (1u << 4)
#define I_BREACH    (1u << 6)
#define I_RX_OVF    (1u << 7)
#define I_TX_NFULL  (1u << 8)
#define I_TX_FULL   (1u << 9)
#define I_RX_NEMPTY (1u << 10)
#define I_RX_FULL   (1u << 11)
#define I_SRAM_FULL (1u << 12)
#define I_POLL_EXP  (1u << 13)
#define I_STIG      (1u << 14)
#define I_ECC_FAIL  (1u << 19)
#define I_ALL       0x000f7fff

#define X_START     (1u << 0)
#define X_CANCEL    (1u << 1)
#define X_STATUS    (1u << 2)
#define X_SRAM_FULL (1u << 3)
#define X_QUEUED    (1u << 4)
#define X_DONE      (1u << 5)

/*
 * virtual time: reference clock 166 666 666 Hz (init_rclk(): the source
 * TI's dtb assigns OSPI0), baud divisor 32 at reset
 */
#define SCLK_NS     192
#define POLL_NS     (17 * SCLK_NS)
#define BYTE_NS     (8 * SCLK_NS)
/* the model polls a long busy phase every 100 us at most */
#define TI_POLL_SLACK 100000

static uint32_t rd(QTestState *q, uint32_t o)
{
    return qtest_readl(q, OSPI1 + o);
}

static void wr(QTestState *q, uint32_t o, uint32_t v)
{
    qtest_writel(q, OSPI1 + o, v);
}

/*
 * A machine whose OSPI1 reference clock (OSPI_RCLK, TRM 12.3.2.1.3 Table
 * 12-209) is MCU_PLL2_HSDIV4_CLKOUT, 166 666 666 Hz: MCU_OSPI1_CLKSEL
 * CLK_SEL 1 (sheet 76), the parent TI's k3-j784s4-evm.dtb assigns OSPI0
 * (161/9 at 166666666). At reset CLK_SEL is 0, MCU_PLL1_HSDIV4_CLKOUT.
 */
#define MCU_MMR_KICK2   0x40f09008ULL
#define MCU_OSPI1_CLKSEL 0x40f08034ULL

static QTestState *init_rclk(const char *args)
{
    QTestState *q = qtest_initf("-machine j784s4-evm %s", args);

    qtest_writel(q, MCU_MMR_KICK2, 0x68ef3490);
    qtest_writel(q, MCU_MMR_KICK2 + 4, 0xd172bc5a);
    qtest_writel(q, MCU_OSPI1_CLKSEL, 1);
    return q;
}

static uint8_t pat(uint32_t i)
{
    return (uint8_t)(0x31 + i * 5 + (i >> 6));
}

/* programs @len bytes (a multiple of 4) of pat() at @at by direct writes */
static void program(QTestState *q, uint32_t at, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 4) {
        qtest_writel(q, OSPI1_DATA + at + i,
                     pat(i) | pat(i + 1) << 8 | pat(i + 2) << 16 |
                     (uint32_t)pat(i + 3) << 24);
    }
}

static uint32_t patw(uint32_t i, unsigned n)
{
    uint32_t v = 0;

    for (unsigned k = 0; k < n; k++) {
        v |= (uint32_t)pat(i + k) << (8 * k);
    }
    return v;
}

/* a STIG command (12.3.2.3.11) */
static void stig(QTestState *q, uint32_t ctrl)
{
    wr(q, CMD_CTRL, ctrl | 1);
    g_assert_cmphex(rd(q, CMD_CTRL) & 3, ==, 0);
}

static uint8_t flash_sr(QTestState *q)
{
    stig(q, 0x05800000);
    return rd(q, RD_DATA_LO) & 0xff;
}

/*
 * The module reset restores every reset value (sheets 121/122; TRM
 * 12.3.2.1.3): here by the machine's reset, which resets the devices as
 * the LPSC's module reset does (device_cold_reset()).
 */
static const struct {
    uint32_t off, rst;
} resets[] = {
    { 0x00, CFG_RST }, { 0x04, 3 }, { 0x08, 2 }, { 0x0c, 0 }, { 0x10, 1 },
    { 0x14, 0x00101002 }, { 0x18, 0x80 }, { 0x1c, 0 }, { 0x20, 0 },
    { 0x24, 0 }, { 0x28, 0x200 }, { 0x2c, 0 }, { 0x30, 1 }, { 0x34, 1 },
    { 0x38, 0x00010005 }, { 0x3c, 0xffffffff }, { 0x40, 0 }, { 0x44, 0 },
    { 0x50, 0 }, { 0x54, 0 }, { 0x58, 0 }, { 0x60, 0 }, { 0x64, 0 },
    { 0x68, 0 }, { 0x6c, 0 }, { 0x70, 0 }, { 0x74, 0xffffffff }, { 0x78, 0 },
    { 0x7c, 0 }, { 0x80, 4 }, { 0x8c, 0 }, { 0x90, 0 }, { 0x94, 0 },
    { 0xa0, 0 }, { 0xa4, 0 }, { 0xa8, 0 }, { 0xac, 0 }, { 0xb0, 0 },
    { 0xb4, 0x40000000 }, { 0xb8, 0x00800000 }, { 0xbc, 0 }, { 0xc0, 0 },
    { 0xe0, 0x13edfa00 }, { 0xe4, 0x06f90000 }, { 0xfc, 0x03000300 },
};

static void check_resets(QTestState *q, uint64_t base)
{
    for (unsigned i = 0; i < ARRAY_SIZE(resets); i++) {
        uint32_t v = qtest_readl(q, base + resets[i].off);

        if (v != resets[i].rst) {
            g_test_message("register %02xh reads %08xh, reset value %08xh",
                           resets[i].off, v, resets[i].rst);
        }
        g_assert_cmphex(v, ==, resets[i].rst);
    }
}

static void test_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global mt25qu512a.busy-ns=5000000");
    uint64_t bases[2] = { OSPI0, OSPI1 };

    check_resets(q, OSPI0);
    check_resets(q, OSPI1);
    g_assert_cmphex(qtest_readl(q, OSPI1_WRAP + 8), ==, 0);
    qtest_clock_step(q, 20000);
    g_assert_cmphex(qtest_readl(q, OSPI1_WRAP + 8), ==, 2);

    for (int k = 0; k < 2; k++) {
        /* every register but the three with start bits and CONFIG */
        for (unsigned i = 1; i < ARRAY_SIZE(resets); i++) {
            uint32_t o = resets[i].off;

            if (o != IRD_CTRL && o != IWR_CTRL && o != CMD_CTRL &&
                o != CMD_MEM && o != IRQ_MASK) {
                qtest_writel(q, bases[k] + o, 0x5a5a5a5a);
            }
        }
        qtest_writel(q, bases[k] + CONFIG, 0x00080081);
    }
    /* state behind the registers: a STIG read, an indirect read in the
     * SRAM, a second one queued, an indirect write waiting for data, a
     * polling phase on the busy flash, a pending interrupt */
    wr(q, SRAM_PART, 0x80);
    wr(q, WR_COMPL, 0x00010005);
    wr(q, 0x04, 3);
    wr(q, 0x08, 2);
    wr(q, 0x14, 0x00101002);
    wr(q, 0x28, 0x200);
    wr(q, 0xe4, 0x06f90000);
    wr(q, 0xe0, 0x13edfa00);
    wr(q, 0x24, 0);
    wr(q, 0x1c, 0);
    wr(q, 0x80, 4);
    wr(q, WP_CTRL, 0);
    wr(q, IRQ_MASK, I_ALL);
    qtest_writel(q, OSPI1_DATA + 0x3000, 0x11223344);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    stig(q, 0x9f800000 | (2u << 20));
    wr(q, IRD_START, 0x3000);
    wr(q, IRD_NUM, 600);
    wr(q, IRD_CTRL, X_START);
    wr(q, IRD_CTRL, X_START);
    wr(q, IWR_START, 0x8000);
    wr(q, IWR_NUM, 64);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, OSPI1_DATA, 0xdeadbeef);
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 1);
    g_assert_cmphex(rd(q, IRQ_STS), !=, 0);
    qtest_writel(q, OSPI1_WRAP + 4, 8);
    qtest_writel(q, FSS + 4, 0x1c9);
    qtest_writel(q, FSS + 0x1c, 7);
    qtest_writel(q, FSS + 0x30, 0x123);

    qtest_system_reset(q);

    check_resets(q, OSPI0);
    check_resets(q, OSPI1);
    g_assert_cmphex(rd(q, IRD_CTRL), ==, 0);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_WRAP + 4), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_WRAP + 8), ==, 0);
    qtest_clock_step(q, 20000);
    g_assert_cmphex(qtest_readl(q, OSPI1_WRAP + 8), ==, 2);
    g_assert_cmphex(qtest_readl(q, FSS + 4), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS + 0x1c), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS + 0x30), ==, 0);
    /* the data window is the direct controller's again */
    qtest_clock_step(q, 10000000);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x3000), ==, 0x11223344);
    qtest_quit(q);
}

/*
 * The read partition is ADDR + 1 locations (12.3.2.3.10.5); the read
 * watermark's interrupt at the level and at the final byte
 * (12.3.2.3.10.1).
 */
static void test_read_partition_watermark(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 64);
    wr(q, IRQ_MASK, I_ALL);

    /* ADDR 2: three locations; a 16-byte read is held at 12 bytes */
    wr(q, SRAM_PART, 2);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 16);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 3);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_SRAM_FULL | X_DONE), ==,
                    X_STATUS | X_SRAM_FULL);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_SRAM_FULL);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0, 4));
    /* the last word came in: complete, no watermark set, no breach */
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_SRAM_FULL | I_OP_DONE);
    for (int i = 1; i < 4; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4 * i, 4));
    }
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    wr(q, IRD_CTRL, X_DONE | X_SRAM_FULL);
    wr(q, IRQ_STS, I_ALL);
    wr(q, SRAM_PART, 0x80);

    /* a watermark above the transfer: the breach at the final byte */
    wr(q, IRD_WMARK, 200);
    wr(q, IRD_NUM, 10);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_BREACH | I_OP_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 3);
    wr(q, IRQ_STS, I_ALL);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0, 4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4, 4));
    /* the last word is padded with zeros */
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(8, 2));
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    wr(q, IRD_CTRL, X_DONE);

    /* the level reaching the watermark, the transfer still running */
    wr(q, SRAM_PART, 3);
    wr(q, IRD_WMARK, 16);
    wr(q, IRD_NUM, 32);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_BREACH | I_SRAM_FULL);
    wr(q, IRD_CTRL, X_CANCEL);
    g_assert_cmphex(rd(q, IRD_CTRL) & X_STATUS, ==, 0);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    qtest_quit(q);
}

/*
 * Two queued indirect reads of odd lengths (12.3.2.3.10.3): each has its
 * sampled start and count, the padded last word of the first takes nothing
 * of the second; a third start is rejected.
 */
static void test_read_queue(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x2000, 32);
    wr(q, IRQ_MASK, I_ALL);
    wr(q, IRD_START, 0x2000);
    wr(q, IRD_NUM, 5);
    wr(q, IRD_CTRL, X_START);
    wr(q, IRD_START, 0x2010);
    wr(q, IRD_NUM, 7);
    wr(q, IRD_CTRL, X_START);
    /* both are in the SRAM; the bus has taken neither */
    g_assert_cmphex(rd(q, IRD_CTRL), ==, X_QUEUED | X_DONE | (2u << 6));
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE);
    wr(q, IRD_NUM, 4);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE | I_REJECT);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 3);

    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0, 4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4, 1));
    g_assert_cmphex(rd(q, IRD_CTRL) & X_QUEUED, ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0x10, 4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0x14, 3));
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    /* each 1 written to the completion status counts one down */
    wr(q, IRD_CTRL, X_DONE);
    g_assert_cmphex(rd(q, IRD_CTRL) >> 6, ==, 1);
    wr(q, IRD_CTRL, X_DONE);
    g_assert_cmphex(rd(q, IRD_CTRL), ==, 0);
    /* with the storage free a start is taken again */
    wr(q, IRQ_STS, I_ALL);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0x10, 4));
    qtest_quit(q);
}

/*
 * TRM 12.3.2.3.10.1 / 12.3.2.3.10.2: an 8-byte access across the edge of
 * the trigger range: its word inside goes to the indirect controller, the
 * other to the direct one
 */
static void test_range_edge_split(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t v;
    int n;

    program(q, 0x1000, 64);
    program(q, 0x2000, 32);
    wr(q, IRQ_MASK, I_ALL);

    /* read: the range 0x2000-0x200f, 4 bytes of 0x1000 in the SRAM */
    wr(q, 0x1c, 0x2000);
    wr(q, 0x80, 4);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 4);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRD_CTRL) & X_DONE, ==, X_DONE);
    v = qtest_readq(q, OSPI1_DATA + 0x200c);
    g_assert_cmphex(v, ==, patw(0, 4) | (uint64_t)patw(16, 4) << 32);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    wr(q, IRD_CTRL, X_DONE);
    wr(q, IRQ_STS, I_ALL);

    /* write: the range 0x3004-0x3013, a 4-byte indirect write to 0x1800 */
    wr(q, 0x1c, 0x3004);
    wr(q, IWR_START, 0x1800);
    wr(q, IWR_NUM, 4);
    wr(q, IWR_CTRL, X_START);
    qtest_writeq(q, OSPI1_DATA + 0x3000, 0x8899aabb11223344ULL);
    for (n = 0; n < 1000 && !(rd(q, IWR_CTRL) & X_DONE); n++) {
        qtest_clock_step(q, 100000);
    }
    g_assert_cmphex(rd(q, IWR_CTRL) & X_DONE, ==, X_DONE);
    wr(q, IWR_CTRL, X_DONE);
    wr(q, 0x1c, 0x8000);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x3000), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x3004), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1800), ==, 0x8899aabb);
    qtest_quit(q);
}

/*
 * The indirect write (12.3.2.3.10.2): the write burst starts with a page
 * or all remaining bytes in the SRAM, runs to the page boundary; the write
 * watermark; the discarded bytes of the last word; two queued writes and
 * the rejected third; cancel.
 */
static void test_write_pages_queue(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    const uint32_t at = 0x40f0;         /* 16 bytes below a page boundary */
    uint32_t i;

    wr(q, IRQ_MASK, I_ALL);
    wr(q, IWR_WMARK, 64);
    wr(q, IWR_START, at);
    wr(q, IWR_NUM, 301);
    wr(q, IWR_CTRL, X_START);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS);
    /* 63 words: less than a page, nothing reaches the flash */
    for (i = 0; i < 252; i += 4) {
        qtest_writel(q, OSPI1_DATA, patw(i, 4));
    }
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 63u << 16);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at), ==, 0xffffffff);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    /*
     * the 64th: a page's worth; it goes out as a burst to the page
     * boundary (16 bytes) and one for the rest, the level falling below
     * the watermark of 64
     */
    qtest_writel(q, OSPI1_DATA, patw(252, 4));
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at + 12), ==, patw(12, 4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at + 252), ==, patw(252, 4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at + 256), ==, 0xffffffff);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_BREACH);
    wr(q, IRQ_STS, I_ALL);
    /* the rest: 45 bytes in 12 words, three bytes discarded */
    for (i = 256; i < 304; i += 4) {
        g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS);
        qtest_writel(q, OSPI1_DATA, patw(i, 4));
    }
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_DONE | (1u << 6));
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    /* 45 bytes never were above the watermark: no breach */
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE);
    for (i = 0; i < 300; i += 4) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at + i), ==, patw(i, 4));
    }
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at + 300), ==,
                    0xffffff00 | pat(300));
    wr(q, IWR_CTRL, X_DONE);
    wr(q, IRQ_STS, I_ALL);
    wr(q, IWR_WMARK, 0xffffffff);

    /* two writes in storage, a third rejected */
    wr(q, IWR_START, 0x9000);
    wr(q, IWR_NUM, 6);
    wr(q, IWR_CTRL, X_START);
    wr(q, IWR_START, 0xa000);
    wr(q, IWR_NUM, 4);
    wr(q, IWR_CTRL, X_START);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS | X_QUEUED);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    wr(q, IWR_CTRL, X_START);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_REJECT);
    qtest_writel(q, OSPI1_DATA, 0x44332211);
    qtest_writel(q, OSPI1_DATA, 0x88776655);    /* 77h, 88h discarded */
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS | X_DONE | (1u << 6));
    qtest_writel(q, OSPI1_DATA, 0xccbbaa99);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_DONE | (2u << 6));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x9000), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x9004), ==, 0xffff6655);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0xa000), ==, 0xccbbaa99);
    wr(q, IWR_CTRL, X_DONE);
    wr(q, IWR_CTRL, X_DONE);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, 0);

    /* cancel: the data in the SRAM is dropped */
    wr(q, IWR_START, 0xb000);
    wr(q, IWR_NUM, 64);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, OSPI1_DATA, 0x01020304);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 1u << 16);
    wr(q, IWR_CTRL, X_CANCEL);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, 0);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0xb000), ==, 0xffffffff);
    qtest_quit(q);
}

/*
 * Auto HW polling in virtual time (12.3.2.3.4) with a flash that stays
 * busy for 1 ms after a program: IDLE, POLLING_FLASH_STATUS, the expiry
 * after NO_OF_POLLS_BEF_EXP polls, POLL_REP_DELAY, POLL_COUNT, a STIG
 * request in the phase, the indirect write waiting for it.
 */
static void test_polling_time(void)
{
    QTestState *q = init_rclk("-global mt25qu512a.busy-ns=1000000");
    uint32_t i;

    wr(q, IRQ_MASK, I_ALL);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0);
    qtest_writel(q, OSPI1_DATA + 0x1000, 0x44332211);
    /* the first poll found WIP (and WEL, kept while busy) */
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x103);
    qtest_clock_step(q, 900000);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, 200000 + TI_POLL_SLACK);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1000), ==, 0x44332211);
    /* WEL cleared with the end of the program */
    g_assert_cmphex(flash_sr(q), ==, 0);
    wr(q, IRQ_STS, I_ALL);

    /* expiry after 10 polls: the 10th at 9 periods, the expiry at 10 */
    wr(q, POLLS_EXP, 10);
    wr(q, WR_COMPL, 0x00018005);
    qtest_writel(q, OSPI1_DATA + 0x1004, 0x88776655);
    qtest_clock_step(q, 10 * POLL_NS - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x103);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, 2000000);

    /* POLL_REP_DELAY FFh and D_NSS 10h: 271 reference clocks more a poll */
    wr(q, WR_COMPL, 0xff018005);
    wr(q, DEV_DELAY, 0x10000000);
    qtest_writel(q, OSPI1_DATA + 0x1008, 0);
    qtest_clock_step(q, 10 * (POLL_NS + 271 * 6) - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    wr(q, IRQ_STS, I_ALL);
    wr(q, DEV_DELAY, 0);
    qtest_clock_step(q, 2000000);

    /* a long phase (the model thins its polls) still expires on time */
    wr(q, POLLS_EXP, 200);
    wr(q, WR_COMPL, 0x00018005);
    qtest_writel(q, OSPI1_DATA + 0x100c, 0);
    qtest_clock_step(q, 200 * POLL_NS - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, 2000000);

    /* a STIG request in the phase: the opcode only, no data taken */
    wr(q, WR_COMPL, 0x00010005);
    stig(q, 0x9f800000 | (2u << 20));
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x20bb20);
    wr(q, IRQ_STS, I_ALL);
    qtest_writel(q, OSPI1_DATA + 0x1010, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    stig(q, 0x05800000);
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x20bb20);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_STIG);
    qtest_clock_step(q, 1100000);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(flash_sr(q), ==, 0);
    wr(q, IRQ_STS, I_ALL);

    /* POLL_COUNT 3 on a ready flash: three polls at once */
    qtest_writel(q, OSPI1 + WR_COMPL, 0x00030005);

    /* an indirect write of two pages: the second waits for the first */
    wr(q, IWR_START, 0x6000);
    wr(q, IWR_NUM, 512);
    wr(q, IWR_CTRL, X_START);
    for (i = 0; i < 512; i += 4) {
        qtest_writel(q, OSPI1_DATA, patw(i, 4));
    }
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 64u << 16);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x6000), ==, patw(0, 4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x6100), ==, 0xffffffff);
    qtest_clock_step(q, 1100000);
    /* the second page is in the flash, its polling phase runs */
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x6100), ==, patw(256, 4));
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 1100000);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_DONE | (1u << 6));
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    qtest_quit(q);
}

/*
 * The DMA peripheral request lines (sheet CONFIG ENB_DMA_IF,
 * DMA_PERIPH_CONFIG, the watermark registers).
 */
static void test_dma_requests(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, OSPI1_PATH, "dma-req");
    program(q, 0x1000, 32);
    wr(q, DMA_PERIPH, (4u << 8) | 2);       /* bursts of 16, singles of 4 */
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 22);
    wr(q, IRD_CTRL, X_START);
    /* the interface is off */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    wr(q, CONFIG, CFG_RST | (1u << 15));
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0, 4));
    g_assert_true(qtest_get_irq(q, 1));         /* 18 bytes */
    /* less than a burst left: single requests down to the last bytes */
    for (int i = 1; i < 5; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4 * i, 4));
        g_assert_true(qtest_get_irq(q, 0));
        g_assert_false(qtest_get_irq(q, 1));
    }
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(20, 2));
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    wr(q, IRD_CTRL, X_DONE);

    /* below the read watermark no request, but for the tail */
    wr(q, SRAM_PART, 3);                    /* 16 bytes */
    wr(q, IRD_WMARK, 32);
    wr(q, IRD_NUM, 32);
    wr(q, IRD_CTRL, X_START);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    for (int i = 0; i < 4; i++) {
        qtest_readl(q, OSPI1_DATA);
    }
    g_assert_true(qtest_get_irq(q, 1));     /* the last 16 bytes */
    wr(q, IRD_CTRL, X_CANCEL);
    g_assert_false(qtest_get_irq(q, 1));
    wr(q, IRD_WMARK, 0);
    wr(q, SRAM_PART, 0x80);

    /* write: a burst while the transfer takes 16 bytes, then singles */
    wr(q, IWR_START, 0x7000);
    wr(q, IWR_NUM, 28);
    wr(q, IWR_CTRL, X_START);
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_false(qtest_get_irq(q, 0));
    for (int i = 0; i < 4; i++) {
        qtest_writel(q, OSPI1_DATA, patw(4 * i, 4));
    }
    g_assert_false(qtest_get_irq(q, 1));
    g_assert_true(qtest_get_irq(q, 0));
    /* above the write watermark no request */
    wr(q, IWR_WMARK, 8);
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, IWR_WMARK, 0xffffffff);
    g_assert_true(qtest_get_irq(q, 0));
    for (int i = 4; i < 7; i++) {
        qtest_writel(q, OSPI1_DATA, patw(4 * i, 4));
    }
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x7018), ==, patw(24, 4));
    qtest_quit(q);
}

/*
 * Legacy SPI mode (12.3.2.4.4; sheet CONFIG[8], TX/RX_THRESH,
 * IRQ_STATUS[11:7]).
 */
static void test_legacy(void)
{
    QTestState *q = init_rclk("");

    program(q, 0x1000, 16);
    wr(q, IRQ_MASK, I_ALL);
    wr(q, CONFIG, CFG_RST | (1u << 8));
    /* the TX FIFO is below its threshold of 1 */
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_TX_NFULL);
    wr(q, IRQ_STS, I_ALL);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_TX_NFULL);

    /* Read ID: 9Fh and three bytes to clock the answer in */
    qtest_writel(q, OSPI1_DATA, 0x0000009f);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    wr(q, IRQ_STS, I_ALL);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, BYTE_NS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_RX_NEMPTY);
    qtest_clock_step(q, 3 * BYTE_NS);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    /* the TX FIFO has run empty: the chip select goes inactive */
    qtest_clock_step(q, BYTE_NS);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA) >> 8, ==, 0x20bb20);
    wr(q, IRQ_STS, I_ALL);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_TX_NFULL);

    /* one command over two writes: Read 03h at 001000h, four data bytes */
    qtest_writel(q, OSPI1_DATA, 0x00100003);
    qtest_clock_step(q, 2 * BYTE_NS);
    qtest_writel(q, OSPI1_DATA, 0);
    qtest_clock_step(q, 7 * BYTE_NS);
    qtest_readl(q, OSPI1_DATA);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(0, 4));
    /* after a gap the chip select has dropped: no read data */
    qtest_writel(q, OSPI1_DATA, 0x00100003);
    qtest_clock_step(q, 6 * BYTE_NS);
    qtest_writel(q, OSPI1_DATA, 0);
    qtest_clock_step(q, 6 * BYTE_NS);
    qtest_readl(q, OSPI1_DATA);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA), !=, patw(0, 4));

    /* a byte and a halfword access; thresholds */
    wr(q, RX_THRESH, 3);
    wr(q, TX_THRESH, 0);
    wr(q, IRQ_STS, I_ALL);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_writeb(q, OSPI1_DATA, 0x9f);
    qtest_writew(q, OSPI1_DATA, 0);
    qtest_clock_step(q, 2 * BYTE_NS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 2 * BYTE_NS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_RX_NEMPTY);
    qtest_readb(q, OSPI1_DATA);
    g_assert_cmphex(qtest_readw(q, OSPI1_DATA), ==, 0xbb20);

    /* 16 bytes fill the TX FIFO, then the RX FIFO; one more overflows */
    wr(q, IRQ_STS, I_ALL);
    for (int i = 0; i < 4; i++) {
        qtest_writel(q, OSPI1_DATA, 0);
    }
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_TX_FULL);
    qtest_clock_step(q, 15 * BYTE_NS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_TX_FULL | I_RX_NEMPTY);
    qtest_writeb(q, OSPI1_DATA, 0);
    qtest_clock_step(q, BYTE_NS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_TX_FULL | I_RX_NEMPTY | I_RX_FULL);
    qtest_clock_step(q, BYTE_NS);
    g_assert_cmphex(rd(q, IRQ_STS), ==,
                    I_TX_FULL | I_RX_NEMPTY | I_RX_FULL | I_RX_OVF);

    /* back to the controllers: the FIFOs are dropped */
    wr(q, CONFIG, CFG_RST);
    wr(q, IRQ_STS, I_ALL);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1000), ==, patw(0, 4));
    qtest_quit(q);
}

/*
 * DEV_DELAY's four fields (sheets 121/122): D_INIT and D_AFTER lengthen
 * each poll of the auto-polling phase as D_NSS does; in legacy SPI mode
 * D_INIT delays the first bit, D_AFTER the chip select going inactive,
 * D_NSS the next activation on the same device and D_BTWN on another.
 * Reference clock 6 ns (init_rclk()).
 */
static void test_dev_delay(void)
{
    QTestState *q = init_rclk("-global mt25qu512a.busy-ns=1000000");
    uint32_t t_after = 5 * BYTE_NS + 192;

    wr(q, IRQ_MASK, I_ALL);

    /* polls: D_INIT 10h and D_AFTER 20h, 48 reference clocks more each */
    wr(q, POLLS_EXP, 10);
    wr(q, WR_COMPL, 0x00018005);
    wr(q, DEV_DELAY, 0x00002010);
    qtest_writel(q, OSPI1_DATA + 0x1000, 0);
    qtest_clock_step(q, 10 * (POLL_NS + 48 * 6) - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, 2000000);

    /* legacy mode, Read ID: the first bit 96 ns late, CS held 192 ns */
    wr(q, CONFIG, CFG_RST | (1u << 8));
    qtest_writel(q, OSPI1_DATA, 0x0000009f);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, BYTE_NS + 95);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_RX_NEMPTY);
    qtest_clock_step(q, t_after - BYTE_NS - 1);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA) >> 8, ==, 0x20bb20);

    /* D_NSS 40h: the same device again 384 ns after the chip select */
    wr(q, DEV_DELAY, 0x40000000);
    qtest_writel(q, OSPI1_DATA, 0x0000009f);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, 384 + BYTE_NS - 1);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_RX_NEMPTY);
    qtest_clock_step(q, 4 * BYTE_NS - 1);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA) >> 8, ==, 0x20bb20);

    /* D_BTWN 80h: another device (PERIPH_CS_LINES 1101b) after 768 ns */
    wr(q, DEV_DELAY, 0x40800000);
    wr(q, CONFIG, CFG_RST | (1u << 8) | (0xdu << 10));
    qtest_writel(q, OSPI1_DATA, 0x0000009f);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, 768 + BYTE_NS - 1);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_RX_NEMPTY);
    qtest_clock_step(q, 4 * BYTE_NS);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    qtest_quit(q);
}

/* MODE_M_FAIL (n_ss_in low) and ECC_FAIL (the flash's pin low) */
static void test_pins_in(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_set_irq_in(q, OSPI1_PATH, "ss-in", 0, 0);
    /* not enabled in the mask: no status bit, but the SPI is disabled */
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(rd(q, CONFIG), ==, CFG_RST & ~1u);
    qtest_set_irq_in(q, OSPI1_PATH, "ss-in", 0, 1);
    wr(q, CONFIG, CFG_RST);
    wr(q, IRQ_MASK, I_ALL);
    qtest_set_irq_in(q, OSPI1_PATH, "ss-in", 0, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_MODE_FAIL);
    g_assert_cmphex(rd(q, CONFIG) & 1, ==, 0);
    qtest_set_irq_in(q, OSPI1_PATH, "ss-in", 0, 1);
    wr(q, IRQ_STS, I_ALL);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);

    qtest_set_irq_in(q, OSPI1_PATH, "ecc-fail", 0, 1);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_set_irq_in(q, OSPI1_PATH, "ecc-fail", 0, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_ECC_FAIL);
    qtest_quit(q);
}

/* CONFIG RESET_PIN with RESET_CFG drives the reset output low */
static void test_reset_pin(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, OSPI1_PATH, "reset-out");
    wr(q, CONFIG, CFG_RST | (1u << 5) | (1u << 6));
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, CONFIG, CFG_RST | (1u << 6));
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, CONFIG, CFG_RST | (1u << 5) | (1u << 6));
    g_assert_false(qtest_get_irq(q, 0));
    /* on DQ3 (RESET_CFG 0) the dedicated pin stays high */
    wr(q, CONFIG, CFG_RST | (1u << 5));
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * TRM 12.3.2.3.13: the flash's hardware reset cancels a write, program or
 * erase in progress. On the EVM machine OSPI1's reset output 0 reaches its
 * flash's RESET# (MT25QU512A, here busy 5 ms after a program): CONFIG
 * RESET_PIN with RESET_CFG 1 ends the busy program (WIP and WEL read 0
 * after the release, where they still read 1 without it), the part takes
 * nothing while held (no status, no program), its volatile state (4-byte
 * address mode) is back at power-on; RESET_CFG 0 (reset on DQ3, not
 * modelled) leaves the flash alone.
 */
static uint8_t flash_fsr(QTestState *q)
{
    stig(q, 0x70800000);
    return rd(q, RD_DATA_LO) & 0xff;
}

static void test_reset_cancels_program(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global mt25qu512a.busy-ns=5000000");
    uint32_t rst_low = CFG_RST | (1u << 5) | (1u << 6);

    /* no auto-polling phase: the program's busy time is the flash's own */
    wr(q, WR_COMPL, 0x00014005);

    /* without the reset the program stays busy (WIP, WEL) */
    qtest_writel(q, OSPI1_DATA + 0x1000, 0x44332211);
    g_assert_cmphex(flash_sr(q), ==, 0x03);
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(flash_sr(q), ==, 0x03);
    /* the reset on DQ3 (RESET_CFG 0) does not reach the dedicated RESET# */
    wr(q, CONFIG, CFG_RST | (1u << 5));
    g_assert_cmphex(flash_sr(q), ==, 0x03);
    wr(q, CONFIG, CFG_RST);

    /* RESET# low: the part answers nothing */
    wr(q, CONFIG, rst_low);
    g_assert_cmphex(flash_sr(q), ==, 0);
    stig(q, 0x9f800000 | (2u << 20));
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0);
    /* released: the program is cancelled long before its 5 ms */
    wr(q, CONFIG, CFG_RST | (1u << 6));
    g_assert_cmphex(flash_sr(q), ==, 0);
    stig(q, 0x9f800000 | (2u << 20));
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x20bb20);

    /* a program sent while RESET# is low is not taken */
    wr(q, CONFIG, rst_low);
    qtest_writel(q, OSPI1_DATA + 0x2000, 0x12345678);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(flash_sr(q), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x2000), ==, 0xffffffff);

    /* 4-byte address mode (Enter 4-Byte Address, B7h) is volatile */
    stig(q, 0xb7000000);
    g_assert_cmphex(flash_fsr(q), ==, 0x81);
    wr(q, CONFIG, rst_low);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(flash_fsr(q), ==, 0x80);
    qtest_quit(q);
}

/* the four reset outputs: n low, the others high (sel -1: all high) */
static void check_reset_outs(QTestState *q, int sel)
{
    for (int i = 0; i < 4; i++) {
        g_assert_cmpint(qtest_get_irq(q, i), ==, i != sel);
    }
}

/*
 * TRM 12.3.2.3.13: four reset outputs, one per device; RESET_PIN drives
 * the one PERIPH_SEL_DEC (bit 9) and PERIPH_CS_LINES (bits 13-10) select
 */
static void test_reset_pin_select(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t rst = CFG_RST | (1u << 5) | (1u << 6);

    qtest_irq_intercept_out_named(q, OSPI1_PATH, "reset-out");
    wr(q, CONFIG, rst);
    check_reset_outs(q, 0);
    wr(q, CONFIG, rst | (0xdu << 10));      /* 1101b: device 1 */
    check_reset_outs(q, 1);
    wr(q, CONFIG, rst | (0xbu << 10));      /* 1011b: device 2 */
    check_reset_outs(q, 2);
    wr(q, CONFIG, rst | (0x7u << 10));      /* 0111b: device 3 */
    check_reset_outs(q, 3);
    wr(q, CONFIG, rst | (0xfu << 10));      /* 1111b: no device */
    check_reset_outs(q, -1);
    /* with the decoder the field is the device number */
    wr(q, CONFIG, rst | (1u << 9) | (2u << 10));
    check_reset_outs(q, 2);
    wr(q, CONFIG, rst | (1u << 9) | (1u << 10));
    check_reset_outs(q, 1);
    wr(q, CONFIG, rst | (1u << 9) | (5u << 10));
    check_reset_outs(q, -1);
    /* RESET_PIN cleared: all high */
    wr(q, CONFIG, (CFG_RST | (1u << 6)) | (0xdu << 10));
    check_reset_outs(q, -1);
    qtest_quit(q);
}

/*
 * TRM 12.3.2.3.13 (rows P31, P101): RESET_CFG 0 puts the flash reset on
 * DQ3 instead of the dedicated pin; RESET_PIN then drives the "reset-dq3"
 * line of the selected device low ("reset-out" stays high, reset-pin).
 */
static void test_reset_dq3(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t rst = CFG_RST | (1u << 5);

    qtest_irq_intercept_out_named(q, OSPI1_PATH, "reset-dq3");
    wr(q, CONFIG, rst);
    check_reset_outs(q, 0);
    wr(q, CONFIG, rst | (0xdu << 10));      /* 1101b: device 1 */
    check_reset_outs(q, 1);
    wr(q, CONFIG, rst | (1u << 9) | (3u << 10));
    check_reset_outs(q, 3);
    /* RESET_CFG 1: the dedicated pin, DQ3 stays high */
    wr(q, CONFIG, rst | (1u << 6));
    check_reset_outs(q, -1);
    /* RESET_PIN cleared */
    wr(q, CONFIG, CFG_RST);
    check_reset_outs(q, -1);
    qtest_quit(q);
}

/*
 * TRM 12.3.2.3.13 (row P99): the RDSR poll (POLLING_BIT_INDEX 0 at
 * POLLING_POLARITY 0) waits for WIP and WEL both 0. With the program
 * opcode 00h (a NOP) the controller's WREN leaves WEL set: the polls never
 * match and expire; at another bit index WEL does not count.
 */
static void test_polling_wel(void)
{
    QTestState *q = init_rclk("");

    wr(q, IRQ_MASK, I_ALL);
    wr(q, POLLS_EXP, 10);
    wr(q, WR_COMPL, 0x00018005);
    /* a real program: WEL cleared at its end, the first poll matches */
    qtest_writel(q, OSPI1_DATA + 0x1000, 0x44332211);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1000), ==, 0x44332211);

    /* opcode 00h: WIP 0, WEL 1, the polls expire */
    wr(q, WR_INSTR, 0);
    qtest_writel(q, OSPI1_DATA, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x102);
    qtest_clock_step(q, 10 * POLL_NS - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    wr(q, IRQ_STS, I_ALL);

    /* bit 2 at polarity 0: WEL set does not hold the phase */
    wr(q, WR_COMPL, 0x00018205);
    qtest_writel(q, OSPI1_DATA, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x102);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_quit(q);
}

static void test_hold_pin(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, OSPI1_PATH, "hold-out");
    wr(q, CONFIG, CFG_RST | (1u << 4));
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, CONFIG, CFG_RST);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * HOLD (TRM 12.3.2.3.13): CONFIG HOLD_PIN suspends a transfer and clearing
 * it resumes the transfer; a HOLD set before a transfer begins holds it
 * right after it starts; CONFIG IDLE reads 0 while HOLD suspends one and 1
 * with nothing to hold. Indirect transfers of OSPI1.
 */
#define CFG_HOLD    (1u << 4)

static void test_hold_transfer(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 64);
    wr(q, IRQ_MASK, I_ALL);

    /* nothing to hold: IDLE stays 1 */
    wr(q, CONFIG, CFG_RST | CFG_HOLD);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);

    /* a read started with HOLD set: held right after it starts */
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 16);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_STATUS);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    /* HOLD cleared: the read goes on and completes */
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 4);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4 * i, 4));
    }
    wr(q, IRD_CTRL, X_DONE);
    wr(q, IRQ_STS, I_ALL);

    /* HOLD in the middle of a read: the flash side stops, then resumes */
    wr(q, SRAM_PART, 3);
    wr(q, IRD_NUM, 32);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 4);
    wr(q, CONFIG, CFG_RST | CFG_HOLD);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4 * i, 4));
    }
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_STATUS);
    g_assert_cmphex(rd(q, IRQ_STS) & I_OP_DONE, ==, 0);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 4);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    for (int i = 4; i < 8; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4 * i, 4));
    }
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    wr(q, IRD_CTRL, X_DONE | X_SRAM_FULL);
    wr(q, IRQ_STS, I_ALL);
    wr(q, SRAM_PART, 0x80);

    /* a write started with HOLD set: its data waits in the SRAM */
    wr(q, CONFIG, CFG_RST | CFG_HOLD);
    wr(q, IWR_START, 0x2000);
    wr(q, IWR_NUM, 8);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, OSPI1_DATA, 0x44332211);
    qtest_writel(q, OSPI1_DATA, 0x88776655);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 2u << 16);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_STATUS);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x2000), ==, 0xffffffff);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(rd(q, IWR_CTRL), ==, X_DONE | (1u << 6));
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x2000), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x2004), ==, 0x88776655);
    qtest_quit(q);
}

/*
 * HOLD (TRM 12.3.2.3.13) and a STIG command: one triggered while HOLD_PIN
 * is set waits (CMD_EXEC_STATUS 1, no data, no STIG_REQ_INT, IDLE 0) and
 * runs when HOLD_PIN is cleared.
 */
static void test_hold_stig(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, IRQ_MASK, I_ALL);
    wr(q, CONFIG, CFG_RST | CFG_HOLD);
    /* read ID (9Fh), three bytes */
    wr(q, CMD_CTRL, 0x9f800000 | (2u << 20) | 1);
    g_assert_cmphex(rd(q, CMD_CTRL) & 3, ==, 3);
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    /* HOLD cleared: the command runs */
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(rd(q, CMD_CTRL) & 3, ==, 0);
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x20bb20);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_STIG);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    wr(q, IRQ_STS, I_ALL);
    /* with HOLD clear a STIG runs at once */
    stig(q, 0x9f800000 | (2u << 20));
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_STIG);
    qtest_quit(q);
}

/*
 * OSPI1's flash as the EVM's MT25QU512A: the six ID bytes, the SFDP
 * signature and density, WEL cleared by the end of a page program; the
 * STIG memory bank with NB_OF_STIG_READ_BYTES 7.
 */
static void test_flash_ospi1(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    stig(q, 0x9f800000 | (5u << 20));
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x1020bb20);
    g_assert_cmphex(rd(q, RD_DATA_UP), ==, 0x0044);
    /* Read SFDP at 0 and at 34h (BFPT DWORD 2) */
    wr(q, CMD_ADDR, 0);
    stig(q, 0x5a800000 | (3u << 20) | (1u << 19) | (2u << 16) | (8u << 7));
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x50444653);
    wr(q, CMD_ADDR, 0x34);
    stig(q, 0x5a800000 | (3u << 20) | (1u << 19) | (2u << 16) | (8u << 7));
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, 0x1fffffff);

    stig(q, 0x06000000);
    g_assert_cmphex(flash_sr(q), ==, 2);
    wr(q, CMD_ADDR, 0x5000);
    wr(q, WR_DATA_LO, 0xa5);
    stig(q, 0x02000000 | (1u << 19) | (2u << 16) | (1u << 15));
    g_assert_cmphex(flash_sr(q), ==, 0);
    g_assert_cmphex(qtest_readb(q, OSPI1_DATA + 0x5000), ==, 0xa5);
    /* without Write Enable the next program is not taken */
    wr(q, CMD_ADDR, 0x5001);
    stig(q, 0x02000000 | (1u << 19) | (2u << 16) | (1u << 15));
    g_assert_cmphex(qtest_readb(q, OSPI1_DATA + 0x5001), ==, 0xff);

    /* the memory bank's whole 512 bytes */
    wr(q, CMD_ADDR, 0x5000);
    wr(q, CMD_MEM, 7u << 16);
    stig(q, 0x03800000 | (1u << 19) | (2u << 16) | (1u << 2));
    wr(q, CMD_MEM, (7u << 16) | 1);
    g_assert_cmphex((rd(q, CMD_MEM) >> 8) & 0xff, ==, 0xa5);
    wr(q, CMD_MEM, (7u << 16) | (511u << 20) | 1);
    g_assert_cmphex((rd(q, CMD_MEM) >> 8) & 0xff, ==, 0xff);
    g_assert_cmphex(rd(q, RD_DATA_UP), ==, 0xffffffff);
    qtest_quit(q);
}

/*
 * The FSS (12.3.1; sheet 118): boot space and region 0 show the flash, the
 * boot block of MCU_FSS_CTRL, HB_OSPI, the ECC error interrupt to MCU_ESM0
 * event 30, the error captures.
 */
static void test_fss(void)
{
    /* MCU_FSS_CTRL is in MCU CTRL_MMR partition 1, locked at reset */
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    program(q, 0x1000, 16);
    g_assert_cmphex(qtest_readl(q, OSPI1_BOOT + 0x1004), ==, patw(4, 4));
    g_assert_cmphex(qtest_readw(q, OSPI1_BOOT + 0x1002), ==, patw(2, 2));
    g_assert_cmphex(qtest_readl(q, OSPI1_R0 + 0x1008), ==, patw(8, 4));
    /* a write through boot space programs the flash */
    qtest_writel(q, OSPI1_BOOT + 0x1100, 0x0badcafe);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1100), ==, 0x0badcafe);
    /* above the boot size of 64 MiB */
    g_assert_cmphex(qtest_readl(q, OSPI1_BOOT + 0x4001000), ==, 0);

    /*
     * S1 boot block 1: boot space is the flash at 64 MiB, the controller's
     * block 400h (64 KiB blocks), which the write protection shows
     */
    wr(q, IRQ_MASK, I_ALL);
    wr(q, WP_LOW, 0x400);
    wr(q, WP_UP, 0x400);
    wr(q, WP_CTRL, 2);
    qtest_writel(q, OSPI1_BOOT + 0x2000, 0x01020304);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_writel(q, MCU_FSS_CTRL, 1u << 16);
    qtest_writel(q, OSPI1_BOOT + 0x2004, 0x05060708);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_PROT);
    /* 128 MiB blocks: block 1 is at 128 MiB, block 800h */
    wr(q, IRQ_STS, I_ALL);
    qtest_writel(q, MCU_FSS_CTRL, (1u << 16) | (1u << 24));
    qtest_writel(q, OSPI1_BOOT + 0x402008, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    wr(q, WP_LOW, 0x840);
    wr(q, WP_UP, 0x840);
    qtest_writel(q, OSPI1_BOOT + 0x40200c, 0);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_PROT);
    qtest_writel(q, MCU_FSS_CTRL, 0);
    wr(q, WP_CTRL, 0);

    /* HB_OSPI: FSS0 leaves OSPI0; FSS1 is not touched */
    qtest_writel(q, OSPI0_DATA + 0x1000, 0x600dcafe);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1000), ==, 0x600dcafe);
    g_assert_cmphex(qtest_readl(q, 0x50001000), ==, 0x600dcafe);
    g_assert_cmphex(qtest_readl(q, 0x400001000ULL), ==, 0x600dcafe);
    qtest_writel(q, FSS + 4, 2);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1000), !=, 0x600dcafe);
    g_assert_cmphex(qtest_readl(q, 0x50001000), ==, 0);
    g_assert_cmphex(qtest_readl(q, 0x400001000ULL), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_BOOT + 0x1004), ==, patw(4, 4));
    qtest_writel(q, FSS + 4, 0);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1000), ==, 0x600dcafe);

    /* the interrupt: raw and enabled, at MCU_ESM0 event 30; EOI */
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 0);
    qtest_writel(q, FSS + 0x14, 1);
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 0);
    qtest_writel(q, FSS + 0x1c, 1);
    g_assert_cmphex(qtest_readl(q, FSS + 0x18), ==, 1);
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 1u << 30);
    qtest_writel(q, FSS + 0x18, 1);
    qtest_writel(q, MCU_ESM_RAW0 + 4, 1u << 30);
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 0);

    /* two ECC errors and a write error captured; the top is read, popped */
    qtest_qmp_assert_success(q, "{'execute': 'qom-set', 'arguments': {"
                             "'path': '" FSS_PATH "', 'property': "
                             "'inject-ecc-error', 'value': %" PRId64 "}}",
                             (int64_t)0x5 << 32 | 0x00123467);
    g_assert_cmphex(qtest_readl(q, FSS + 0x14), ==, 1);
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 1u << 30);
    qtest_qmp_assert_success(q, "{'execute': 'qom-set', 'arguments': {"
                             "'path': '" FSS_PATH "', 'property': "
                             "'inject-ecc-error', 'value': %" PRId64 "}}",
                             (int64_t)0x2 << 32 | 0x00200000);
    g_assert_cmphex(qtest_readl(q, FSS + 0x14), ==, 3);
    g_assert_cmphex(qtest_readl(q, FSS + 0x70), ==, 0x00123460);
    g_assert_cmphex(qtest_readl(q, FSS + 0x74), ==, 0x80000005);
    qtest_writel(q, FSS + 0x74, 0x80000000);
    g_assert_cmphex(qtest_readl(q, FSS + 0x70), ==, 0x00200000);
    g_assert_cmphex(qtest_readl(q, FSS + 0x74), ==, 0x80000002);
    qtest_writel(q, FSS + 0x74, 0x80000000);
    g_assert_cmphex(qtest_readl(q, FSS + 0x70), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS + 0x74), ==, 0);
    qtest_qmp_assert_success(q, "{'execute': 'qom-set', 'arguments': {"
                             "'path': '" FSS_PATH "', 'property': "
                             "'inject-write-error', 'value': 4660}}");
    g_assert_cmphex(qtest_readl(q, FSS + 0x14), ==, 7);
    g_assert_cmphex(qtest_readl(q, FSS + 0x78), ==, 0x80001234);
    qtest_writel(q, FSS + 0x78, 0x80000000);
    g_assert_cmphex(qtest_readl(q, FSS + 0x78), ==, 0);
    /* EOI: the line drops and comes again while an event is pending */
    qtest_writel(q, MCU_ESM_RAW0 + 4, 1u << 30);
    qtest_writel(q, FSS + 0x10, 0);
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 1u << 30);
    g_assert_cmphex(qtest_readl(q, FSS + 0x10), ==, 0);
    qtest_quit(q);
}

/*
 * The FSAS genregs (sheet 119): the interrupt quartet and its line (GIC
 * SPI_IN 876, MCU_ESM0 event 31), IRQ_EOI, FRAG_CTL, and the ECC write
 * check on FSS0's region 0 (IRQ_STATUS_RAW ECC_WRITE_NONALIGN,
 * ERR_WRT_TYPE).
 */
static uint32_t fsas_wr(QTestState *q, uint64_t off, uint32_t v)
{
    qtest_writel(q, REGION0 + off, v);
    return qtest_readl(q, FSAS + 0x14);
}

static void test_fsas(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    g_assert_cmphex(qtest_readl(q, FSAS + 0x0c), ==, 3);       /* FRAG_CTL */
    /* SYSCONFIG bit 1 is reserved here: FSS0 stays on OSPI0 */
    qtest_writel(q, FSAS + 0x04, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x04), ==, 0x1c9);
    qtest_writel(q, FSAS + 0x04, 0);
    qtest_writel(q, OSPI0_DATA + 0x800, 0x11223344);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x800), ==, 0x11223344);

    /* the line: raw and enabled, to the GIC and MCU_ESM0 event 31 */
    qtest_writel(q, FSAS + 0x14, 1);
    g_assert_false(qtest_get_irq(q, GIC_FSAS));
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 31), ==, 0);
    qtest_writel(q, FSAS + 0x1c, 1);
    g_assert_true(qtest_get_irq(q, GIC_FSAS));
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 31), ==, 1u << 31);
    g_assert_cmphex(qtest_readl(q, MCU_ESM_RAW0) & (1u << 30), ==, 0);
    qtest_writel(q, FSAS + 0x10, 0);                           /* EOI */
    g_assert_true(qtest_get_irq(q, GIC_FSAS));
    g_assert_cmphex(qtest_readl(q, FSAS + 0x10), ==, 0);
    qtest_writel(q, FSAS + 0x18, 1);                           /* W1TC */
    g_assert_false(qtest_get_irq(q, GIC_FSAS));
    g_assert_cmphex(qtest_readl(q, FSAS + 0x14), ==, 0);

    /* the write check: ECC_EN, region [0, 4 KB), the event enabled */
    qtest_writel(q, FSAS + 0x1c, 4);
    qtest_writel(q, FSAS + 0x34, 1);
    g_assert_cmphex(fsas_wr(q, 0x104, 0x12345678), ==, 0);     /* ECC off */
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x104), ==, 0x12345678);
    qtest_writel(q, FSAS + 0x04, 1);
    qtest_writel(q, FSAS + 0x34, 0);
    g_assert_cmphex(fsas_wr(q, 0x108, 0x12345678), ==, 0);     /* size 0 */
    qtest_writel(q, FSAS + 0x34, 1);
    g_assert_cmphex(fsas_wr(q, 0x1104, 0x12345678), ==, 0);    /* outside */
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1104), ==, 0x12345678);
    qtest_writel(q, 0x50000204, 0x12345678);    /* region 1: not checked */
    g_assert_cmphex(qtest_readl(q, FSAS + 0x14), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_FSAS));
    /* off a 32-byte boundary: WRT_ERR_ADR; refused, the flash keeps FFh */
    g_assert_cmphex(fsas_wr(q, 0x184, 0x0badcafe), ==, 4);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x184), ==, 0xffffffff);
    g_assert_true(qtest_get_irq(q, GIC_FSAS));
    /* aligned but short of 32 bytes: WRT_ERR_BEN */
    qtest_writew(q, REGION0 + 0x1a0, 0x5555);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1a0), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x78), ==, 0x80001000);
    qtest_writel(q, FSAS + 0x78, 0x80000000);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x78), ==, 0x80002000);
    qtest_writel(q, FSAS + 0x78, 0x80000000);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x78), ==, 0);
    qtest_writel(q, FSAS + 0x18, 4);
    g_assert_false(qtest_get_irq(q, GIC_FSAS));
    /*
     * a write across the region's start: QEMU splits the 8 bytes at 0xffc
     * into two words; the one at 0x1000 is in the region, aligned and short
     */
    qtest_writel(q, FSAS + 0x30, 1);                    /* [4 KB, 8 KB) */
    g_assert_cmphex(fsas_wr(q, 0x204, 0x12345678), ==, 0);
    qtest_writeq(q, REGION0 + 0xffc, 0);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x14), ==, 4);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x78), ==, 0x80002000);
    qtest_writel(q, FSAS + 0x78, 0x80000000);
    g_assert_cmphex(qtest_readl(q, FSAS + 0x78), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0xffc), ==, 0);
    /* the FSS's own genregs (sheet 118) saw none of it */
    g_assert_cmphex(qtest_readl(q, FSS + 0x14), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS + 0x78), ==, 0);
    qtest_quit(q);
}

/*
 * POLLING_BIT_INDEX (sheets 121/122 WRITE_COMPLETION_CTRL[10:8]: "the bit
 * index that should be polled") with a flash that stays busy for 1 ms
 * after a program: bit 2 (BP0, 0) at polarity 0 ends the auto-polling
 * phase at its first poll although WIP still reads 1; at polarity 1 no
 * poll matches and the phase expires; bit 1 (WEL, set while the program
 * runs) at polarity 1 ends it at once too.
 */
static void test_polling_bit_index(void)
{
    QTestState *q = init_rclk("-global mt25qu512a.busy-ns=1000000");

    wr(q, IRQ_MASK, I_ALL);
    wr(q, WR_COMPL, 0x00010205);                /* bit 2, polarity 0 */
    qtest_writel(q, OSPI1_DATA + 0x1000, 0x44332211);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    /* the status byte of that poll: WIP and WEL */
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x103);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 1100000);
    g_assert_cmphex(flash_sr(q), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1000), ==, 0x44332211);
    wr(q, IRQ_STS, I_ALL);

    /* bit 2 at polarity 1: never; the expiry after 10 polls */
    wr(q, POLLS_EXP, 10);
    wr(q, WR_COMPL, 0x0001a205);
    qtest_writel(q, OSPI1_DATA + 0x1004, 0x88776655);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, 10 * POLL_NS - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    wr(q, IRQ_STS, I_ALL);
    qtest_clock_step(q, 2000000);

    /* bit 1 (WEL) at polarity 1: the first poll finds it set */
    wr(q, WR_COMPL, 0x00012105);
    qtest_writel(q, OSPI1_DATA + 0x1008, 0x0c0b0a09);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(rd(q, POLL_STS), ==, 0x103);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 1100000);
    g_assert_cmphex(flash_sr(q), ==, 0);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1008), ==, 0x0c0b0a09);
    qtest_quit(q);
}

/*
 * MSTR_BAUD_DIV (sheets 121/122 CONFIG[22:19], reset Fh; TI's Linux
 * cqspi_config_baudrate_div(): divisor = DIV_ROUND_UP(ref_clk_hz, 2 *
 * sclk) - 1, so the SPI clock is the reference clock over 2 * (divisor +
 * 1)) sets the length of each auto-poll (16 + 1 SPI clocks with no dummy
 * and no chip-select gap): ten polls that never match expire after 10 *
 * 17 SPI clocks, 96 ns each with divisor 7, 192 ns at reset.
 */
static void test_baud_divisor(void)
{
    QTestState *q = init_rclk("");
    const uint64_t poll = 17 * 96;

    wr(q, IRQ_MASK, I_ALL);
    wr(q, CONFIG, (CFG_RST & ~(0xfu << 19)) | (7u << 19));
    wr(q, POLLS_EXP, 10);
    wr(q, WR_COMPL, 0x0001a205);                /* bit 2 at 1: never */
    qtest_writel(q, OSPI1_DATA + 0x1000, 0x44332211);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, 10 * poll - 50);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);

    /* divisor Fh (reset): twice as long */
    wr(q, IRQ_STS, I_ALL);
    wr(q, CONFIG, CFG_RST);
    qtest_writel(q, OSPI1_DATA + 0x1004, 0x88776655);
    qtest_clock_step(q, 20 * poll - 100);
    g_assert_cmphex(rd(q, IRQ_STS), ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_POLL_EXP);
    qtest_quit(q);
}

/*
 * CONFIG WR_PROT_FLASH (sheets 121/122 CONFIG[14]: drives the flash's
 * write-protect pin when set): the active-low WP# output
 */
static void test_wp_pin(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, OSPI1_PATH, "wp-out");
    wr(q, CONFIG, CFG_RST | (1u << 14));
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, CONFIG, CFG_RST);
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, CONFIG, CFG_RST | (1u << 14));
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * FSS0's boot space (region 1, 5000 0000h, 128 MB; Table 12-208) with the
 * a board's 128 MiB MT35XU01G on OSPI0 (TRM 12.3.1.3.4.1: the OSPI0/
 * HyperBus boot size is 64 MB unless set to 128 MB, and the boot block in
 * use can be chosen too; sheet 76 CTRLMMR_MCU_FSS_CTRL S0_BOOT_SEG 5:0,
 * S0_BOOT_SIZE 8, with a 128 MB s0_boot_size S0_BOOT_SEG uses bits [4:0]
 * alone):
 * block 0 at reset, block 1 (the flash from 64 MiB), one 128 MiB block,
 * S0_BOOT_SEG bit 5 unused with it; the S1 fields leave FSS0 alone.
 */
#define FSS0_BOOT   0x50000000ULL
#define DEV_SIZE    0x14

static void test_fss0_boot_block(void)
{
    static const struct {
        uint32_t off, val;
    } m[] = {
        { 0x0000000, 0xb0070000 }, { 0x3fffffc, 0xb00703fc },
        { 0x4000000, 0xb0071000 }, { 0x7fffffc, 0xb00717fc },
    };
    g_autofree char *path = NULL;
    int fd = g_file_open_tmp("qtest-j784s4-fss0-boot-XXXXXX", &path, NULL);
    QTestState *q;

    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, 128 * 1024 * 1024), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(m); i++) {
        uint8_t b[4] = { m[i].val, m[i].val >> 8, m[i].val >> 16,
                         m[i].val >> 24 };

        g_assert_cmpint(pwrite(fd, b, 4, m[i].off), ==, 4);
    }
    close(fd);
    /* MCU_FSS_CTRL is in MCU CTRL_MMR partition 1, locked at reset */
    q = qtest_initf("-machine j784s4-evm,ospi0-flash=mt35xu01g,"
                    "ctrlmmr-lock=off "
                    "-drive if=mtd,index=0,format=raw,file=%s", path);
    /* 4-byte addresses, Fast Read 0Ch with 8 dummy cycles (TI's Linux) */
    qtest_writel(q, OSPI0 + DEV_SIZE,
                 (qtest_readl(q, OSPI0 + DEV_SIZE) & ~0xfu) | 3);
    qtest_writel(q, OSPI0 + RD_INSTR, 0x0c | (8u << 24));
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + m[2].off), ==, m[2].val);

    /* reset: block 0 of 64 MB */
    g_assert_cmphex(qtest_readl(q, MCU_FSS_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT), ==, m[0].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x3fffffc), ==, m[1].val);
    /* S0_BOOT_SEG 1: block 1, the flash from 64 MiB */
    qtest_writel(q, MCU_FSS_CTRL, 1);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT), ==, m[2].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x3fffffc), ==, m[3].val);
    /* S0_BOOT_SIZE: one block of 128 MB, block 0 */
    qtest_writel(q, MCU_FSS_CTRL, 1u << 8);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT), ==, m[0].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x3fffffc), ==, m[1].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x4000000), ==, m[2].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x7fffffc), ==, m[3].val);
    /* 128 MB: only S0_BOOT_SEG 4:0 are used, 20h is block 0 */
    qtest_writel(q, MCU_FSS_CTRL, (1u << 8) | 0x20);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT), ==, m[0].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x4000000), ==, m[2].val);
    /* S1_BOOT_SEG / S1_BOOT_SIZE are OSPI1's: FSS0 stays on block 0 */
    qtest_writel(q, MCU_FSS_CTRL, (1u << 24) | (1u << 16));
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT), ==, m[0].val);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT + 0x3fffffc), ==, m[1].val);
    qtest_writel(q, MCU_FSS_CTRL, 0);
    g_assert_cmphex(qtest_readl(q, FSS0_BOOT), ==, m[0].val);
    qtest_quit(q);
    unlink(path);
}

/*
 * The FSAS ECC line (MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND_OUT_0) and the
 * HyperBus controller's (MCU_FSS0_HYPERBUS1P0_0_HPB_INTR_OUT_0) at the R5F
 * cores (appendix 002-interrupts-outputs: MCU_R5FSS0_CORE0/1_INTR_IN_28 /
 * _26, R5FSSx_COREy_INTR_IN_474 / _472), seen at a VIM's inputs, one QEMU
 * per VIM. The HyperBus line's source is the memory's INT# (the
 * controller's GPIO input "hpb-int"), gated by IER RPCINTE. The OTFA
 * line (input 27 / 473) is not raised here and stays low.
 */
#define HBMC_PATH   "/machine/soc/mcu_fss0_hbmc"
#define HBMC_IER    0x47034004ULL

static void fss_r5_route(const char *vim, int fsas, int hpb)
{
    QTestState *q = qtest_init("-machine j784s4-evm,r5f=all");

    qtest_irq_intercept_in(q, vim);
    g_assert_false(qtest_get_irq(q, fsas));
    g_assert_false(qtest_get_irq(q, hpb));
    qtest_writel(q, FSAS + 0x14, 1);    /* IRQ_STATUS_RAW ECC_ERROR_1BIT */
    g_assert_false(qtest_get_irq(q, fsas));
    qtest_writel(q, FSAS + 0x1c, 1);    /* IRQ_ENABLE_SET */
    g_assert_true(qtest_get_irq(q, fsas));
    g_assert_false(qtest_get_irq(q, hpb));
    g_assert_false(qtest_get_irq(q, fsas - 1));
    qtest_writel(q, FSAS + 0x18, 1);    /* IRQ_STATUS W1TC */
    g_assert_false(qtest_get_irq(q, fsas));

    qtest_set_irq_in(q, HBMC_PATH, "hpb-int", 0, 1);
    g_assert_false(qtest_get_irq(q, hpb));
    qtest_writel(q, HBMC_IER, 1);       /* RPCINTE */
    g_assert_true(qtest_get_irq(q, hpb));
    g_assert_false(qtest_get_irq(q, fsas));
    g_assert_false(qtest_get_irq(q, fsas - 1));
    qtest_set_irq_in(q, HBMC_PATH, "hpb-int", 0, 0);
    g_assert_false(qtest_get_irq(q, hpb));
    qtest_quit(q);
}

static void test_fss_r5_routes(void)
{
    fss_r5_route("/machine/soc/mcu-r5f0-vim", 28, 26);
    fss_r5_route("/machine/soc/mcu-r5f1-vim", 28, 26);
    fss_r5_route("/machine/soc/main-r5f0-0-vim", 474, 472);
}

/*
 * The TI wrapper of each OSPI (region ospi_cfg, sheets 121/122 at
 * 0x47044000 / 0x47054000) and the HyperBus subsystem's syscfg (sheet 120,
 * 0x47030000): OSPI_CFG_PID 6874 7900h and HYPERBUS_SYSCFG_REVISION_REG
 * 6860 E900h, every field R; OSPI_CFG_STAT MEM_INIT_DONE (bit 1, R) 0 at
 * reset, 1 once the wrapper's memory initialisation is over (the model:
 * 10 us after the module's reset, HW-VERIFY(mmc) in ti-k3-regstub.c);
 * HYPERBUS_SYSCFG_RAM_STAT_REG INIT_DONE (bit 0) and DLL_STAT_REG
 * MDLL_LOCK / SDL_LOCK (bits 0, 1) the same way, all read-only; again
 * after a reset. OSPI_CFG_CTRL bit 3 R/W only, OSPI_CFG_EOI W (reads 0).
 */
#define HSS 0x47030000ULL

static void check_wrap_regs(QTestState *q)
{
    static const uint64_t wrap[2] = { 0x47044000ULL, 0x47054000ULL };

    for (int k = 0; k < 2; k++) {
        g_assert_cmphex(qtest_readl(q, wrap[k]), ==, 0x68747900);
        g_assert_cmphex(qtest_readl(q, wrap[k] + 8), ==, 0);
    }
    g_assert_cmphex(qtest_readl(q, HSS), ==, 0x6860e900);
    g_assert_cmphex(qtest_readl(q, HSS + 4), ==, 0);
    g_assert_cmphex(qtest_readl(q, HSS + 8), ==, 0);
    qtest_clock_step(q, 20000);
    for (int k = 0; k < 2; k++) {
        g_assert_cmphex(qtest_readl(q, wrap[k] + 8), ==, 2);
        qtest_writel(q, wrap[k], 0);
        qtest_writel(q, wrap[k] + 8, 0);
        g_assert_cmphex(qtest_readl(q, wrap[k]), ==, 0x68747900);
        g_assert_cmphex(qtest_readl(q, wrap[k] + 8), ==, 2);
        qtest_writel(q, wrap[k] + 4, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, wrap[k] + 4), ==, 8);
        qtest_writel(q, wrap[k] + 0x20, 0xff);
        g_assert_cmphex(qtest_readl(q, wrap[k] + 0x20), ==, 0);
    }
    g_assert_cmphex(qtest_readl(q, HSS + 4), ==, 3);
    g_assert_cmphex(qtest_readl(q, HSS + 8), ==, 1);
    qtest_writel(q, HSS, 0);
    qtest_writel(q, HSS + 4, 0);
    qtest_writel(q, HSS + 8, 0);
    g_assert_cmphex(qtest_readl(q, HSS), ==, 0x6860e900);
    g_assert_cmphex(qtest_readl(q, HSS + 4), ==, 3);
    g_assert_cmphex(qtest_readl(q, HSS + 8), ==, 1);
}

static void test_wrap_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    check_wrap_regs(q);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, 0x47044004), ==, 0);
    g_assert_cmphex(qtest_readl(q, 0x47054004), ==, 0);
    check_wrap_regs(q);
    qtest_quit(q);
}

/*
 * Data integrity (12.3.2.3.15): with CONFIG CRC_ENABLE the address CRC
 * (XOR of the address bytes) follows the address, a write sends a TX CRC
 * byte after each data chunk (CHUNK_SIZE 2 at reset: 16 bytes) and a
 * write ending inside a chunk raises TX_CRC_CHUNK_BRK; a read takes two
 * RX CRC bytes after each chunk into MODE_BIT_CONFIG 31:24 / 23:16 with
 * RX_CRC_DATA_VAL, and RX_CRC_DATA_ERR when they differ from the XOR of the
 * chunk (the second byte inverted under CRC_OUT_ENABLE). A STIG command
 * sends the address CRC in place of its mode bits. The EVM's flash takes
 * no CRC, so every CRC byte lands in or comes from its array: the cases
 * see them there.
 */
#define CFG_CRC      (1u << 29)
#define MODE_BITS    0x28
#define I_CRC_ERR    (1u << 16)
#define I_CRC_VAL    (1u << 17)
#define I_CRC_BRK    (1u << 18)

static void put_bytes(QTestState *q, uint32_t at, const uint8_t *b,
                      unsigned len)
{
    for (unsigned i = 0; i < len; i += 4) {
        qtest_writel(q, OSPI1_DATA + at + i,
                     b[i] | b[i + 1] << 8 | b[i + 2] << 16 |
                     (uint32_t)b[i + 3] << 24);
    }
}

static void crc_read(QTestState *q, uint32_t at, uint32_t mode, uint32_t irq,
                     uint8_t lo, uint8_t up)
{
    wr(q, MODE_BITS, mode);
    wr(q, IRD_START, at);
    wr(q, IRD_NUM, 16);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE | irq);
    g_assert_cmphex(rd(q, MODE_BITS), ==,
                    (uint32_t)lo << 24 | (uint32_t)up << 16 | mode);
    /* the chunk's data, after the flash byte the address CRC took */
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(4 * i, 4));
    }
    wr(q, IRD_CTRL, X_DONE);
    wr(q, IRQ_STS, I_ALL);
}

static void test_crc(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint8_t b[24];
    uint8_t x = 0;

    wr(q, IRQ_MASK, I_ALL);
    g_assert_cmphex(rd(q, MODE_BITS), ==, 0x200);

    /* the flash: one byte for the address CRC, the chunk, its two CRCs */
    memset(b, 0xff, sizeof(b));
    b[0] = 0x00;
    for (int i = 0; i < 16; i++) {
        b[1 + i] = pat(i);
        x ^= pat(i);
    }
    b[17] = x;
    b[18] = x;
    put_bytes(q, 0x1230, b, 20);
    b[18] = (uint8_t)~x;
    put_bytes(q, 0x1330, b, 20);

    wr(q, CONFIG, CFG_RST | CFG_CRC);
    /* CRC, CRC: valid; under CRC_OUT_ENABLE an error; CRC, ~CRC there ok */
    crc_read(q, 0x1230, 0x200, I_CRC_VAL, x, x);
    crc_read(q, 0x1230, 0x8200, I_CRC_VAL | I_CRC_ERR, x, x);
    crc_read(q, 0x1330, 0x8200, I_CRC_VAL, x, (uint8_t)~x);
    crc_read(q, 0x1330, 0x200, I_CRC_VAL | I_CRC_ERR, x, (uint8_t)~x);
    wr(q, MODE_BITS, 0x200);

    /* an indirect write of 20 bytes: address CRC, chunk, TX CRC, 4 more */
    wr(q, IWR_START, 0x2340);
    wr(q, IWR_NUM, 20);
    wr(q, IWR_CTRL, X_START);
    for (int i = 0; i < 20; i += 4) {
        qtest_writel(q, OSPI1_DATA, patw(i, 4));
    }
    g_assert_cmphex(rd(q, IRQ_STS), ==, I_OP_DONE | I_CRC_BRK);
    wr(q, IRQ_STS, I_ALL);

    /* a direct write with 4-byte chunks: address CRC, data, TX CRC */
    wr(q, MODE_BITS, 0x000);
    qtest_writel(q, OSPI1_DATA + 0x4560, 0x44332211);
    g_assert_cmphex(rd(q, IRQ_STS) & (I_CRC_BRK | I_CRC_ERR), ==, 0);

    /* STIG page program, mode bits on: the address CRC in their place */
    wr(q, MODE_BITS, 0x2a5);
    wr(q, WR_DATA_LO, 0x44332211);
    stig(q, 0x06000000);
    wr(q, CMD_ADDR, 0x3450);
    stig(q, 0x02000000 | (1u << 19) | (1u << 18) | (2u << 16) | (1u << 15) |
         (3u << 12));

    /* CRC off: what the flash holds; a STIG without CRC sends the mode */
    wr(q, CONFIG, CFG_RST);
    stig(q, 0x06000000);
    wr(q, CMD_ADDR, 0x3460);
    stig(q, 0x02000000 | (1u << 19) | (1u << 18) | (2u << 16) | (1u << 15) |
         (3u << 12));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x3450), ==, 0x33221164);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x3454), ==, 0xffffff44);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x3460), ==, 0x332211a5);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x4560), ==, 0x33221125);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x4564), ==, 0xffff4444);

    memset(b, 0xff, sizeof(b));
    b[0] = 0x23 ^ 0x40;
    for (int i = 0; i < 16; i++) {
        b[1 + i] = pat(i);
    }
    b[17] = x;
    for (int i = 16; i < 20; i++) {
        b[2 + i] = pat(i);
    }
    for (int i = 0; i < 24; i += 4) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x2340 + i), ==,
                        b[i] | b[i + 1] << 8 | b[i + 2] << 16 |
                        (uint32_t)b[i + 3] << 24);
    }
    g_assert_cmphex(rd(q, IRQ_STS) & (I_CRC_VAL | I_CRC_ERR | I_CRC_BRK),
                    ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ospi-behav/reset", test_reset);
    qtest_add_func("/j784s4-ospi-behav/read-partition-watermark",
                   test_read_partition_watermark);
    qtest_add_func("/j784s4-ospi-behav/read-queue", test_read_queue);
    qtest_add_func("/j784s4-ospi-behav/write-pages-queue",
                   test_write_pages_queue);
    qtest_add_func("/j784s4-ospi-behav/polling-time", test_polling_time);
    qtest_add_func("/j784s4-ospi-behav/dma-requests", test_dma_requests);
    qtest_add_func("/j784s4-ospi-behav/legacy", test_legacy);
    qtest_add_func("/j784s4-ospi-behav/dev-delay", test_dev_delay);
    qtest_add_func("/j784s4-ospi-behav/reset-pin-select",
                   test_reset_pin_select);
    qtest_add_func("/j784s4-ospi-behav/range-edge-split",
                   test_range_edge_split);
    qtest_add_func("/j784s4-ospi-behav/pins-in", test_pins_in);
    qtest_add_func("/j784s4-ospi-behav/reset-pin", test_reset_pin);
    qtest_add_func("/j784s4-ospi-behav/reset-cancels-program",
                   test_reset_cancels_program);
    qtest_add_func("/j784s4-ospi-behav/hold-pin", test_hold_pin);
    qtest_add_func("/j784s4-ospi-behav/reset-dq3", test_reset_dq3);
    qtest_add_func("/j784s4-ospi-behav/polling-wel", test_polling_wel);
    qtest_add_func("/j784s4-ospi-behav/hold-transfer", test_hold_transfer);
    qtest_add_func("/j784s4-ospi-behav/hold-stig", test_hold_stig);
    qtest_add_func("/j784s4-ospi-behav/flash-ospi1", test_flash_ospi1);
    qtest_add_func("/j784s4-ospi-behav/fss", test_fss);
    qtest_add_func("/j784s4-ospi-behav/fsas", test_fsas);
    qtest_add_func("/j784s4-ospi-behav/polling-bit-index",
                   test_polling_bit_index);
    qtest_add_func("/j784s4-ospi-behav/baud-divisor", test_baud_divisor);
    qtest_add_func("/j784s4-ospi-behav/wp-pin", test_wp_pin);
    qtest_add_func("/j784s4-ospi-behav/fss0-boot-block",
                   test_fss0_boot_block);
    qtest_add_func("/j784s4-ospi-behav/fss-r5-routes", test_fss_r5_routes);
    qtest_add_func("/j784s4-ospi-behav/wrap-regs", test_wrap_regs);
    qtest_add_func("/j784s4-ospi-behav/crc", test_crc);
    return g_test_run();
}
