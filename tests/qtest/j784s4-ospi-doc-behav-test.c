/*
 * QTest: TI J784S4 OSPI0 by the behaviours of TRM SPRUJ52E 12.3.2 that the
 * docs list (TRM 12.3.2) shows on no
 * other case: the data decoder, the trigger range before an indirect
 * transfer is set up, an indirect read waiting for its data, the size of
 * the last indirect access, indirect reads and writes together, the SRAM
 * partition's ends, STIG mode bits and write data, WEL_DIS, the dummy
 * lanes of INSTR_TYPE, address bytes and page size, read mode bits, the
 * remap on the DAC path only, a STIG during an indirect read, XIP.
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
#define RD_INSTR    0x04
#define WR_INSTR    0x08
#define DEV_SIZE    0x14
#define SRAM_PART   0x18
#define REMAP       0x24
#define MODE_BIT    0x28
#define SRAM_FILL   0x2c
#define IRD_CTRL    0x60
#define IRD_START   0x68
#define IRD_NUM     0x6c
#define IWR_CTRL    0x70
#define IWR_START   0x78
#define IWR_NUM     0x7c
#define CMD_CTRL    0x90
#define CMD_ADDR    0x94
#define RD_DATA_LO  0xa0
#define WR_DATA_LO  0xa8
#define WR_DATA_UP  0xac

#define CFG_RST     0x80780081
#define CFG_IDLE    (1u << 31)
#define CFG_DECODER (1u << 23)
#define CFG_XIP_IMM (1u << 18)
#define CFG_XIP     (1u << 17)
#define CFG_REMAP   (1u << 16)

#define DEV_SIZE_RST 0x00101002 /* 3 address bytes, 256-byte pages */
#define MODE_BIT_RST 0x00000200

#define X_START     (1u << 0)
#define X_CANCEL    (1u << 1)
#define X_STATUS    (1u << 2)
#define X_SRAM_FULL (1u << 3)
#define X_DONE      (1u << 5)

/* STIG (FLASH_CMD_CTRL) */
#define C_OP(o)     ((uint32_t)(o) << 24)
#define C_RD(n)     ((1u << 23) | ((uint32_t)((n) - 1) << 20))
#define C_ADDR3     ((1u << 19) | (2u << 16))
#define C_MODE      (1u << 18)
#define C_WR(n)     ((1u << 15) | ((uint32_t)((n) - 1) << 12))

static uint32_t rd(QTestState *q, uint32_t o)
{
    return qtest_readl(q, OSPI0 + o);
}

static void wr(QTestState *q, uint32_t o, uint32_t v)
{
    qtest_writel(q, OSPI0 + o, v);
}

/* the byte programmed at flash address @a */
static uint8_t pat(uint32_t a)
{
    return (uint8_t)(0x31 + a * 5 + (a >> 6));
}

static uint32_t patw(uint32_t a, unsigned n)
{
    uint32_t v = 0;

    for (unsigned k = 0; k < n; k++) {
        v |= (uint32_t)pat(a + k) << (8 * k);
    }
    return v;
}

/* programs @len bytes (a multiple of 4) of pat() at @at by direct writes */
static void program(QTestState *q, uint32_t at, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 4) {
        qtest_writel(q, D0 + at + i, patw(at + i, 4));
    }
}

/* a STIG command (12.3.2.4.3) */
static void stig(QTestState *q, uint32_t ctrl)
{
    wr(q, CMD_CTRL, ctrl | 1);
    g_assert_cmphex(rd(q, CMD_CTRL) & 3, ==, 0);
}

/*
 * 12.3.2.1.1: the programmable data decoder (CONFIG ENABLE_AHB_DECODER)
 * picks the chip select from the device sizes (DEV_SIZE_CONFIG
 * MEM_SIZE_ON_CSn): with chip select 0 at 512 Mbit, 64 MiB on is chip
 * select 1, where there is no device; at 1 Gbit it is chip select 0 again.
 */
static void test_decoder(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 8);
    /* decoder off: chip select 0, the 24 low address bits */
    g_assert_cmphex(qtest_readl(q, D0 + 0x4001000), ==, patw(0x1000, 4));
    wr(q, CONFIG, CFG_RST | CFG_DECODER);
    g_assert_cmphex(qtest_readl(q, D0 + 0x1000), ==, patw(0x1000, 4));
    g_assert_cmphex(qtest_readl(q, D0 + 0x4001000), ==, 0);
    wr(q, DEV_SIZE, DEV_SIZE_RST | (1u << 21));
    g_assert_cmphex(qtest_readl(q, D0 + 0x4001000), ==, patw(0x1000, 4));
    qtest_quit(q);
}

/*
 * 12.3.2.3.8.3: accesses reach the INDAC only once software has set
 * it up: the trigger range (offset 0, 16 bytes at reset) reads the flash
 * directly before an indirect read is started and after it is drained.
 */
static void test_trigger_idle(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0, 8);
    program(q, 0x1000, 8);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0, 4));
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 8);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000, 4));
    g_assert_cmphex(qtest_readl(q, D0 + 4), ==, patw(0x1004, 4));
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0, 4));
    qtest_quit(q);
}

/*
 * 12.3.2.3.10.1: a read in the trigger range whose data is not in the
 * SRAM yet waits for it. The flash stays busy 1 ms after a program; the
 * indirect read waits for the auto-poll phase (12.3.2.3.4) with nothing in
 * the SRAM, and a read of the trigger range still returns the flash data.
 */
static void test_wait_data(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global s28hs512t.busy-ns=1000000");

    program(q, 0x1000, 8);
    qtest_clock_step(q, 2000000);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    qtest_writel(q, D0 + 0x2000, 0x11223344);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, 0);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 8);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 0);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_STATUS);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000, 4));
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1004, 4));
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    qtest_clock_step(q, 2000000);
    g_assert_cmphex(rd(q, CONFIG) & CFG_IDLE, ==, CFG_IDLE);
    g_assert_cmphex(qtest_readl(q, D0 + 0x2000), ==, 0x11223344);
    qtest_quit(q);
}

/*
 * 12.3.2.3.10.1 / .2: word accesses until the last word of an
 * indirect transfer; the last read may be a halfword or a byte, the last
 * write a halfword or a byte.
 */
static void test_last_access_size(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 8);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 7);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000, 4));
    g_assert_cmphex(qtest_readw(q, D0), ==, patw(0x1004, 2));
    g_assert_cmphex(qtest_readb(q, D0), ==, pat(0x1006));
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL), ==, 0);

    wr(q, IWR_START, 0x9000);
    wr(q, IWR_NUM, 7);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, D0, 0x44332211);
    qtest_writew(q, D0, 0x6655);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_STATUS);
    qtest_writeb(q, D0, 0x77);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9000), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9004), ==, 0xff776655);
    qtest_quit(q);
}

/*
 * 12.3.2.3.10.4: an indirect read may be started while an indirect
 * write runs (waiting for its data), and an indirect write while read
 * data is still in the SRAM.
 */
static void test_read_during_write(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 8);
    wr(q, IWR_START, 0x9100);
    wr(q, IWR_NUM, 8);
    wr(q, IWR_CTRL, X_START);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 8);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IWR_CTRL) & X_STATUS, ==, X_STATUS);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000, 4));
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1004, 4));
    qtest_writel(q, D0, 0x44332211);
    qtest_writel(q, D0, 0x88776655);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9100), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9104), ==, 0x88776655);

    /* the reverse: a write started with read data in the SRAM */
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 2);
    wr(q, IWR_START, 0x9200);
    wr(q, IWR_NUM, 4);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, D0, 0x0d0c0b0a);
    g_assert_cmphex(rd(q, IWR_CTRL) & X_STATUS, ==, 0);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000, 4));
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1004, 4));
    g_assert_cmphex(rd(q, IRD_CTRL) & X_STATUS, ==, 0);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9200), ==, 0x0d0c0b0a);
    qtest_quit(q);
}

/*
 * 12.3.2.3.10.5: SRAM_PARTITION_CFG ADDR n gives the reads n + 1
 * locations and the writes 256 - n; only the low 8 bits of a fill level
 * are readable, so a full 256-location read partition reads 0.
 */
static void test_partition_ends(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 16);
    /* ADDR 00h: one read location (the holding registers) */
    wr(q, SRAM_PART, 0x00);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 16);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 1);
    g_assert_cmphex(rd(q, IRD_CTRL) & X_SRAM_FULL, ==, X_SRAM_FULL);
    for (uint32_t i = 0; i < 16; i += 4) {
        g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000 + i, 4));
    }
    g_assert_cmphex(rd(q, IRD_CTRL) & X_STATUS, ==, 0);
    wr(q, IRD_CTRL, X_DONE | X_SRAM_FULL);

    /* ADDR FFh: 256 read locations; full, the level reads 0 */
    wr(q, SRAM_PART, 0xff);
    wr(q, IRD_START, 0);
    wr(q, IRD_NUM, 1024);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 0);
    qtest_readl(q, D0);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 255);
    wr(q, IRD_CTRL, X_CANCEL);
    wr(q, IRD_CTRL, X_DONE);

    /* ADDR FFh: one write location, so each word starts a burst */
    wr(q, IWR_START, 0x9300);
    wr(q, IWR_NUM, 8);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, D0, 0x44332211);
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 0);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9300), ==, 0x44332211);
    qtest_writel(q, D0, 0x88776655);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    wr(q, IWR_CTRL, X_DONE);

    /* ADDR 80h: 128 write locations, the first word waits for the rest */
    wr(q, SRAM_PART, 0x80);
    wr(q, IWR_START, 0x9400);
    wr(q, IWR_NUM, 8);
    wr(q, IWR_CTRL, X_START);
    qtest_writel(q, D0, 0x44332211);
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 1);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9400), ==, 0xffffffff);
    qtest_writel(q, D0, 0x88776655);
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9400), ==, 0x44332211);
    qtest_quit(q);
}

/*
 * 12.3.2.3.11.1: with ENB_MODE_BIT the STIG sends MODE_BIT_CONFIG
 * MODE right after the address (READ 03h takes it as its first data
 * clock); write data come from FLASH_WR_DATA_LOWER, then UPPER, LSB first.
 */
static void test_stig_mode_write(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 16);
    wr(q, MODE_BIT, MODE_BIT_RST | 0xa5);
    wr(q, CMD_ADDR, 0x1000);
    stig(q, C_OP(0x03) | C_RD(4) | C_ADDR3);
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, patw(0x1000, 4));
    stig(q, C_OP(0x03) | C_RD(4) | C_ADDR3 | C_MODE);
    g_assert_cmphex(rd(q, RD_DATA_LO), ==, patw(0x1001, 4));

    stig(q, C_OP(0x06));
    wr(q, CMD_ADDR, 0x9500);
    wr(q, WR_DATA_LO, 0x44332211);
    wr(q, WR_DATA_UP, 0x88776655);
    stig(q, C_OP(0x02) | C_ADDR3 | C_WR(8));
    g_assert_cmphex(qtest_readl(q, D0 + 0x9500), ==, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9504), ==, 0x88776655);
    qtest_quit(q);
}

/*
 * 12.3.2.3.13: the controller sends WREN before each direct write
 * unless DEV_INSTR_WR_CONFIG WEL_DIS is set; then software sends it.
 */
static void test_wel_dis(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, WR_INSTR, 0x02 | (1u << 8));
    qtest_writel(q, D0 + 0x9600, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9600), ==, 0xffffffff);
    stig(q, C_OP(0x06));
    qtest_writel(q, D0 + 0x9600, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9600), ==, 0x44332211);
    wr(q, WR_INSTR, 0x02);
    qtest_writel(q, D0 + 0x9604, 0x88776655);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9604), ==, 0x88776655);
    qtest_quit(q);
}

/*
 * 12.3.2.3.14 and Table 12-217: with INSTR_TYPE not 0 the address
 * transfer types are don't-care and address, mode and dummy phases run on
 * INSTR_TYPE's lanes: one dummy cycle on 8 lanes is a byte, which READ 03h
 * takes as its first data clock and page program 02h as its first byte.
 */
static void test_instr_type_dummy(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 16);
    /* INSTR_TYPE 0, the address phase on 1 lane: 8 cycles are a byte */
    wr(q, RD_INSTR, 0x03 | (8u << 24));
    g_assert_cmphex(qtest_readl(q, D0 + 0x1000), ==, patw(0x1001, 4));
    /* INSTR_TYPE 3 (octal), ADDR_XFER_TYPE 0: 1 cycle on 8 lanes */
    wr(q, RD_INSTR, 0x03 | (3u << 8) | (1u << 24));
    g_assert_cmphex(qtest_readl(q, D0 + 0x1000), ==, patw(0x1001, 4));
    /* the write register's dummy phase as well */
    wr(q, RD_INSTR, 0x03 | (3u << 8));
    wr(q, WR_INSTR, 0x02 | (1u << 24));
    qtest_writel(q, D0 + 0x9700, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9700), ==, 0x33221100);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9704), ==, 0xffffff44);
    qtest_quit(q);
}

/*
 * 12.3.2.4.1: DEV_SIZE_CONFIG gives the address bytes (4 for
 * READ4 13h / PP4 12h) and the page size the indirect write bursts on
 * (16 bytes here: the burst starts with 16 bytes in the SRAM).
 */
static void test_addr_bytes_page_size(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t i;

    program(q, 0x1000, 8);
    wr(q, DEV_SIZE, DEV_SIZE_RST | 1);
    wr(q, RD_INSTR, 0x13);
    wr(q, WR_INSTR, 0x12);
    g_assert_cmphex(qtest_readl(q, D0 + 0x1000), ==, patw(0x1000, 4));
    qtest_writel(q, D0 + 0x9800, 0x44332211);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9800), ==, 0x44332211);
    wr(q, RD_INSTR, 0x03);
    wr(q, WR_INSTR, 0x02);

    wr(q, DEV_SIZE, (DEV_SIZE_RST & ~0xfff0u) | (16u << 4));
    wr(q, IWR_START, 0x9900);
    wr(q, IWR_NUM, 32);
    wr(q, IWR_CTRL, X_START);
    for (i = 0; i < 12; i += 4) {
        qtest_writel(q, D0, patw(0x9900 + i, 4));
    }
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 3);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9900), ==, 0xffffffff);
    qtest_writel(q, D0, patw(0x990c, 4));
    g_assert_cmphex(rd(q, SRAM_FILL) >> 16, ==, 0);
    g_assert_cmphex(qtest_readl(q, D0 + 0x9900), ==, patw(0x9900, 4));
    g_assert_cmphex(qtest_readl(q, D0 + 0x990c), ==, patw(0x990c, 4));
    for (i = 16; i < 32; i += 4) {
        qtest_writel(q, D0, patw(0x9900 + i, 4));
    }
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(qtest_readl(q, D0 + 0x991c), ==, patw(0x991c, 4));
    qtest_quit(q);
}

/*
 * 12.3.2.4.2 steps 4 and 7: with DEV_INSTR_RD_CONFIG
 * MODE_BIT_ENABLE the MODE byte follows the address of direct and
 * indirect reads; REMAP_ADDR moves direct accesses only.
 */
static void test_read_mode_remap(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 16);
    program(q, 0x2000, 16);
    program(q, 0x3000, 8);
    wr(q, MODE_BIT, MODE_BIT_RST | 0xa5);
    wr(q, RD_INSTR, 0x03 | (1u << 20));
    g_assert_cmphex(qtest_readl(q, D0 + 0x1000), ==, patw(0x1001, 4));
    wr(q, IRD_START, 0x2000);
    wr(q, IRD_NUM, 4);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x2001, 4));
    wr(q, RD_INSTR, 0x03);

    wr(q, REMAP, 0x1000);
    wr(q, CONFIG, CFG_RST | CFG_REMAP);
    g_assert_cmphex(qtest_readl(q, D0 + 0x2000), ==, patw(0x3000, 4));
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x2000, 4));
    qtest_quit(q);
}

/*
 * 12.3.2.4.3: a STIG command goes before data-interface reads: it is
 * served while an indirect read is held back by a full read partition,
 * and the indirect read goes on afterwards.
 */
static void test_stig_during_read(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t id;

    program(q, 0x1000, 32);
    stig(q, C_OP(0x9f) | C_RD(3));
    id = rd(q, RD_DATA_LO) & 0xffffff;
    stig(q, C_OP(0x05) | C_RD(1));
    g_assert_cmphex(rd(q, RD_DATA_LO) & 0xffffff, !=, id);

    wr(q, SRAM_PART, 2);
    wr(q, IRD_START, 0x1000);
    wr(q, IRD_NUM, 32);
    wr(q, IRD_CTRL, X_START);
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_SRAM_FULL), ==,
                    X_STATUS | X_SRAM_FULL);
    stig(q, C_OP(0x9f) | C_RD(3));
    g_assert_cmphex(rd(q, RD_DATA_LO) & 0xffffff, ==, id);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 3);
    for (uint32_t i = 0; i < 32; i += 4) {
        g_assert_cmphex(qtest_readl(q, D0), ==, patw(0x1000 + i, 4));
    }
    g_assert_cmphex(rd(q, IRD_CTRL) & X_STATUS, ==, 0);
    qtest_quit(q);
}

/*
 * 12.3.2.4.5-7 (sheet CONFIG[18:17]): in XIP the read
 * opcode is left out and the mode bits follow the address. With 3-byte
 * addresses a direct read at 03_1000h then gives the flash 03h (READ),
 * 10h, 00h and the mode byte 00h: a read of 10_0000h; with the opcode it
 * reads 03_1001h (erased). ENTER_XIP_MODE_IMM acts at once; ENTER_XIP_MODE
 * after one read that still sends the opcode; either cleared, XIP stays
 * for one more read.
 */
static void test_xip(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    const uint64_t a = D0 + 0x031000;
    const uint32_t x = patw(0x100000, 4);

    program(q, 0x100000, 8);
    wr(q, MODE_BIT, MODE_BIT_RST);
    wr(q, RD_INSTR, 0x03 | (1u << 20));
    g_assert_cmphex(qtest_readl(q, a), ==, 0xffffffff);

    wr(q, CONFIG, CFG_RST | CFG_XIP_IMM);
    g_assert_cmphex(qtest_readl(q, a), ==, x);
    g_assert_cmphex(qtest_readl(q, a), ==, x);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(qtest_readl(q, a), ==, x);
    g_assert_cmphex(qtest_readl(q, a), ==, 0xffffffff);

    wr(q, CONFIG, CFG_RST | CFG_XIP);
    g_assert_cmphex(qtest_readl(q, a), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, a), ==, x);
    g_assert_cmphex(qtest_readl(q, a), ==, x);
    wr(q, CONFIG, CFG_RST);
    g_assert_cmphex(qtest_readl(q, a), ==, x);
    g_assert_cmphex(qtest_readl(q, a), ==, 0xffffffff);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(path, fn) qtest_add_func("/j784s4-ospi-doc-behav/" path, fn)
    T("decoder", test_decoder);
    T("trigger-idle", test_trigger_idle);
    T("wait-data", test_wait_data);
    T("last-access-size", test_last_access_size);
    T("read-during-write", test_read_during_write);
    T("partition-ends", test_partition_ends);
    T("stig-mode-write", test_stig_mode_write);
    T("wel-dis", test_wel_dis);
    T("instr-type-dummy", test_instr_type_dummy);
    T("addr-bytes-page-size", test_addr_bytes_page_size);
    T("read-mode-remap", test_read_mode_remap);
    T("stig-during-read", test_stig_during_read);
    T("xip", test_xip);
#undef T
    return g_test_run();
}
