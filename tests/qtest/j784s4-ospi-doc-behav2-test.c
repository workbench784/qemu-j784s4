/*
 * QTest: TI J784S4 OSPI0 by the behaviours of TRM SPRUJ52E 12.3.2 that the
 * docs list (TRM 12.3.2) shows on no other case,
 * second part (the first: j784s4-ospi-doc-behav-test.c): the trigger range
 * of indirect writes, the write protection's block size, the reference
 * clock's CLKSEL mux, indirect writes before indirect reads.
 *
 * OSPI0 is a board's usual boot controller (octal NOR on chip select 0);
 * the j784s4-evm puts a blank (FFh) 64 MiB flash with 3-byte addresses
 * there. The cases program what they read by direct writes.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define OSPI0       0x47040000ULL
#define D0          0x500000000ULL

#define CONFIG      0x00
#define DEV_SIZE    0x14
#define IND_TRIG    0x1c
#define SRAM_FILL   0x2c
#define WR_COMPL    0x38
#define POLLS_EXP   0x3c
#define IRQ_STS     0x40
#define IRQ_MASK    0x44
#define LOWER_WP    0x50
#define UPPER_WP    0x54
#define WP_CTRL     0x58
#define IRD_CTRL    0x60
#define IRD_START   0x68
#define IRD_NUM     0x6c
#define IWR_CTRL    0x70
#define IWR_START   0x78
#define IWR_NUM     0x7c
#define TRIG_RANGE  0x80

#define DEV_SIZE_RST 0x00101002 /* 3 address bytes, 256-byte pages */

#define CFG_IDLE    (1u << 31)

#define X_START     (1u << 0)
#define X_STATUS    (1u << 2)
#define X_DONE      (1u << 5)

#define I_PROT_WR   (1u << 4)
#define I_POLL_EXP  (1u << 13)

/* MCU_CTRL_MMR0 partition 2 (sheet 76; TRM 5.1.2.3 kick protection) */
#define MCU_MMR_KICK2    0x40f09008ULL
#define MCU_OSPI0_CLKSEL 0x40f08030ULL

static uint32_t rd(QTestState *q, uint32_t o)
{
    return qtest_readl(q, OSPI0 + o);
}

static void wr(QTestState *q, uint32_t o, uint32_t v)
{
    qtest_writel(q, OSPI0 + o, v);
}

/*
 * P166, P175, 12.3.2.3.10.2: an indirect write takes its data anywhere in
 * IND_AHB_ADDR_TRIGGER .. + 2^INDIRECT_TRIGGER_ADDR_RANGE - 1 (reset 4:
 * 16 bytes), in any order; a write just past the range is not the
 * INDAC's: the DAC programs it at its own flash address and the SRAM
 * keeps its level. With range 5 the next 16 bytes are the INDAC's too.
 */
static void test_write_trigger_range(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, IND_TRIG, 0x1000);
    g_assert_cmphex(rd(q, TRIG_RANGE), ==, 4);
    wr(q, IWR_START, 0x9400);
    wr(q, IWR_NUM, 8);
    wr(q, IWR_CTRL, X_START);
    /* the range's last word: into the SRAM */
    qtest_writel(q, D0 + 0x100c, 0x44332211);
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 1);
    /* the word after it: a direct write of flash 1010h */
    qtest_writel(q, D0 + 0x1010, 0x0d0c0b0a);
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 1);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_STATUS);
    /* the range's first word completes the transfer */
    qtest_writel(q, D0 + 0x1000, 0x88776655);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9400), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9404), ==, 0x88776655);
    g_assert_cmphex(qtest_readl(q, D0 + 0x1010), ==, 0x0d0c0b0a);
    wr(q, IWR_CTRL, X_DONE);

    /* range 5: 32 bytes, 101Ch is inside */
    wr(q, TRIG_RANGE, 5);
    wr(q, IWR_START, 0x9500);
    wr(q, IWR_NUM, 4);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, D0 + 0x101c, 0x5a5a1234);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9500), ==, 0x5a5a1234);
    g_assert_cmphex(qtest_readl(q, D0 + 0x101c), ==, 0xffffffff);
    qtest_quit(q);
}

/*
 * P178, 12.3.2.3.8.2: the write protection's blocks are of the size
 * DEV_SIZE_CONFIG BYTES_PER_SUBSECTOR gives (2^n bytes; 10h, 64 KiB, at
 * reset): block 3 protected is 3000h-3FFFh with 4 KiB blocks (0Ch) and
 * 30000h-3FFFFh with 64 KiB blocks.
 */
static void test_wp_block_size(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, IRQ_MASK, I_PROT_WR);
    wr(q, LOWER_WP, 3);
    wr(q, UPPER_WP, 3);
    wr(q, WP_CTRL, 2);
    wr(q, DEV_SIZE, (DEV_SIZE_RST & ~(0x1fu << 16)) | (0xcu << 16));
    qtest_writel(q, D0 + 0x3100, 0x11223344);
    g_assert_cmphex(qtest_readl(q, D0 + 0x3100), ==, 0xffffffff);
    g_assert_cmphex(rd(q, IRQ_STS) & I_PROT_WR, ==, I_PROT_WR);
    wr(q, IRQ_STS, I_PROT_WR);
    qtest_writel(q, D0 + 0x4100, 0x55667788);
    g_assert_cmphex(qtest_readl(q, D0 + 0x4100), ==, 0x55667788);
    qtest_writel(q, D0 + 0x30100, 0x01020304);
    g_assert_cmphex(qtest_readl(q, D0 + 0x30100), ==, 0x01020304);
    g_assert_cmphex(rd(q, IRQ_STS) & I_PROT_WR, ==, 0);

    /* 64 KiB blocks: 3000h is block 0, 30000h block 3 */
    wr(q, DEV_SIZE, DEV_SIZE_RST);
    qtest_writel(q, D0 + 0x3104, 0x0a0b0c0d);
    g_assert_cmphex(qtest_readl(q, D0 + 0x3104), ==, 0x0a0b0c0d);
    qtest_writel(q, D0 + 0x30104, 0x99aabbcc);
    g_assert_cmphex(qtest_readl(q, D0 + 0x30104), ==, 0xffffffff);
    g_assert_cmphex(rd(q, IRQ_STS) & I_PROT_WR, ==, I_PROT_WR);
    qtest_quit(q);
}

/*
 * Ten auto polls that never match (WIP awaited at 1 on an idle flash,
 * NO_OF_POLLS_BEF_EXP 10) after a direct write at @off: POLL_EXP_INT must
 * not be set @lo ns later and must be set @hi ns later.
 */
static void poll_expiry(QTestState *q, uint32_t off, uint64_t lo,
                        uint64_t hi)
{
    wr(q, IRQ_STS, I_POLL_EXP);
    qtest_writel(q, D0 + off, 0x44332211);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    qtest_clock_step(q, lo);
    g_assert_cmphex(rd(q, IRQ_STS) & I_POLL_EXP, ==, 0);
    qtest_clock_step(q, hi - lo);
    g_assert_cmphex(rd(q, IRQ_STS) & I_POLL_EXP, ==, I_POLL_EXP);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
}

/*
 * P9, 12.3.2.1.3 Table 12-209: the reference clock OSPI_RCLK comes
 * through the mux of CTRLMMR_MCU_OSPI0_CLKSEL CLK_SEL (sheet 76: 0
 * MCU_PLL1_HSDIV4_CLKOUT, 1 MCU_PLL2_HSDIV4_CLKOUT), and the SPI clock
 * is OSPI_RCLK over 2 * (MSTR_BAUD_DIV + 1) (P18): 32 at reset. With
 * TISCI's PLL defaults for the EVM's 19.2 MHz HFOSC0 (MCU PLL1 2400 MHz,
 * HSDIV4 / 18; MCU PLL2 2000 MHz, HSDIV4 / 12) OSPI_RCLK is 133.33 MHz
 * at reset and 166.67 MHz with CLK_SEL 1 (TI's dtb assigns OSPI0 that
 * parent, 161/9 at 166666666): an auto poll of 17 SPI clocks takes
 * 4080 ns, then 3264 ns, and ten of them 40.8 us, then 32.64 us.
 */
static void test_rclk_select(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, IRQ_MASK, I_POLL_EXP);
    wr(q, POLLS_EXP, 10);
    wr(q, WR_COMPL, 0x0001a005);    /* WIP awaited at 1, expiry on */
    g_assert_cmphex(qtest_readl(q, MCU_OSPI0_CLKSEL), ==, 0);
    poll_expiry(q, 0x2000, 40800 - 400, 40800 + 400);

    qtest_writel(q, MCU_MMR_KICK2, 0x68ef3490);
    qtest_writel(q, MCU_MMR_KICK2 + 4, 0xd172bc5a);
    qtest_writel(q, MCU_OSPI0_CLKSEL, 1);
    g_assert_cmphex(qtest_readl(q, MCU_OSPI0_CLKSEL), ==, 1);
    poll_expiry(q, 0x2004, 32640 - 100, 32640 + 100);

    qtest_writel(q, MCU_OSPI0_CLKSEL, 0);
    poll_expiry(q, 0x2008, 40800 - 400, 40800 + 400);
    qtest_quit(q);
}

/*
 * P72, 12.3.2.3.10.4: indirect writes take precedence over indirect reads.
 * With the flash busy for 1 ms after a direct write (the auto-poll phase,
 * 12.3.2.3.4), an indirect write with all its data in the SRAM and then an
 * indirect read of the same flash word both wait; when the phase ends the
 * write goes first (and its own phase), so the read brings the word just
 * written, not the erased one it would have found first.
 */
static void test_write_precedence(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global s28hs512t.busy-ns=1000000");

    qtest_writel(q, D0 + 0x2000, 0x01020304);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    wr(q, IWR_START, 0x9800);
    wr(q, IWR_NUM, 4);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, D0, 0xa1b2c3d4);
    wr(q, IRD_START, 0x9800);
    wr(q, IRD_NUM, 4);
    wr(q, IRD_CTRL, X_START);
    /* both wait: the write's word in the SRAM, nothing read yet */
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_STATUS);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 1u << 16);
    qtest_clock_step(q, 3000000);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 1);
    g_assert_cmphex(qtest_readl(q, D0), ==, 0xa1b2c3d4);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(path, fn) qtest_add_func("/j784s4-ospi-doc-behav/" path, fn)
    T("write-trigger-range", test_write_trigger_range);
    T("wp-block-size", test_wp_block_size);
    T("rclk-select", test_rclk_select);
    T("write-precedence", test_write_precedence);
#undef T
    return g_test_run();
}
