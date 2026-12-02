/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: a CBASS null error logs the access's cacheable attribute.
 *
 * TI's text: TRM SPRUJ52E 3.2.5 (a transaction that addresses no slave
 * is captured with its attributes) and the _ERR sheets of the register
 * workbook (152-151 MAIN_CBASS_ERR: EXCEPTION_LOGGING_DATA2 bit 10
 * CACHEABLE, 12 READ, 13 WRITE). Which A72 accesses are cacheable is the
 * model's reading (the HW-VERIFY(bus) mark at e->cacheable in
 * hw/arm/ti-j784s4-unmodelled.c): target/arm's MemTxAttrs.cacheable,
 * as the firewalls read it.
 *
 * /j784s4-cbass-err-cacheable/a72: A72 core 0 runs the stub below from
 * MSMC SRAM at EL3 with the MMU off and SCTLR_EL3.I set. A data read of
 * the hole 0x2000 (Device memory: not cacheable) is captured in
 * MAIN_CBASS0_ERR with CACHEABLE 0; after the clear, an instruction
 * fetch from the hole 0x800 (Normal write-through with I set, Arm ARM
 * AArch64.S1DisabledOutput) is captured with CACHEABLE 1 and the other
 * DATA2 fields unchanged. The two holes are on different 4 KB pages, so
 * the fetch fills its own TLB entry.
 *
 * Stub (no assembler on the build PC: the words below were encoded by
 * hand; mailbox x2 = 0x70002000: +0 magic, +4 exceptions taken, +8 go):
 *
 *   0x000  movz x2, #0x7000, lsl #16; movk x2, #0x2000
 *          movz x5, #0x800                 // fetch target (hole)
 *          movz x8, #0x2000                // data target (hole)
 *          movz x1, #0x7000, lsl #16; movk x1, #0x800
 *          msr vbar_el3, x1                // vectors at 0x70000800
 *          mrs x3, sctlr_el3; orr x3, x3, #0x1000; msr sctlr_el3, x3; isb
 *          movz w6, #0xf00d; movk w6, #0x600d, lsl #16
 *          str w6, [x2]; dsb sy            // MAGIC
 *   0x03c  1: ldr w7, [x2, #8]; cbz w7, 1b // wait for go
 *          ldr w4, [x8]                    // data read of the hole
 *   0x048  handler: ldr w6, [x2, #4]; add w6, w6, #1; str w6, [x2, #4]
 *          dsb sy
 *   0x058  2: ldr w7, [x2, #8]; cmp w7, w6; b.ls 2b   // go > count
 *          cmp w6, #1; b.ne park
 *          br x5                           // fetch from the hole
 *   0x070  park: wfi; b park
 *   0x800  b handler                       // current EL, SP0, sync
 *   0xa00  b handler                       // current EL, SPx, sync
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define STUB_BASE       0x70000000ULL
#define MBOX            0x70002000ULL
#define MB_MAGIC        0x00
#define MB_COUNT        0x04
#define MB_GO           0x08

#define MAIN_ERR        0x00b00000ULL
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define DATA3           0x38
#define RAW             0x50
#define ENABLED         0x54

#define D2_CACHEABLE    (1u << 10)
#define D2_READ         (1u << 12)
#define D2_WRITE        (1u << 13)

#define HOLE_FETCH      0x800u
#define HOLE_DATA       0x2000u

static const uint32_t stub_code[0xa04 / 4] = {
    0xd2ae0002, 0xf2840002, 0xd2810005, 0xd2840008,
    0xd2ae0001, 0xf2810001, 0xd51ec001, 0xd53e1003,
    0xb2740063, 0xd51e1003, 0xd5033fdf, 0x529e01a6,
    0x72ac01a6, 0xb9000046, 0xd5033f9f,
    /* 0x03c */
    0xb9400847, 0x34ffffe7, 0xb9400104,
    /* 0x048 handler */
    0xb9400446, 0x110004c6, 0xb9000446, 0xd5033f9f,
    /* 0x058 */
    0xb9400847, 0x6b0600ff, 0x54ffffc9, 0x710004df,
    0x54000041, 0xd61f00a0,
    /* 0x070 park */
    0xd503207f, 0x17ffffff,
    [0x800 / 4] = 0x17fffe12,
    [0xa00 / 4] = 0x17fffd92,
};
static char *stub_path;

static bool poll_word(QTestState *qts, uint64_t at, uint32_t val)
{
    gint64 end = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

    while (qtest_readl(qts, at) != val) {
        if (g_get_monotonic_time() > end) {
            return false;
        }
        g_usleep(2000);
    }
    return true;
}

static void err_clear(QTestState *qts)
{
    qtest_writel(qts, MAIN_ERR + ENABLED, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + RAW), ==, 0);
}

static void test_a72(void)
{
    QTestState *qts;
    uint32_t d2_data, d2_fetch;

    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)STUB_BASE);
    g_assert_true(poll_word(qts, MBOX + MB_MAGIC, 0x600df00du));

    /* the data read: Device memory, not cacheable */
    err_clear(qts);
    qtest_writel(qts, MBOX + MB_GO, 1);
    g_assert_true(poll_word(qts, MBOX + MB_COUNT, 1));
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + DATA0), ==, HOLE_DATA);
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + DATA1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + DATA3), ==, 4);
    d2_data = qtest_readl(qts, MAIN_ERR + DATA2);
    g_assert_cmphex(d2_data & (D2_READ | D2_WRITE), ==, D2_READ);
    g_assert_cmphex(d2_data & D2_CACHEABLE, ==, 0);

    /* the instruction fetch: MMU off, SCTLR_EL3.I set: cacheable */
    err_clear(qts);
    qtest_writel(qts, MBOX + MB_GO, 2);
    g_assert_true(poll_word(qts, MBOX + MB_COUNT, 2));
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + RAW), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + DATA0), ==, HOLE_FETCH);
    g_assert_cmphex(qtest_readl(qts, MAIN_ERR + DATA1), ==, 0);
    d2_fetch = qtest_readl(qts, MAIN_ERR + DATA2);
    g_assert_cmphex(d2_fetch & D2_CACHEABLE, ==, D2_CACHEABLE);
    /* Route ID, READ, PRIV, SECURE and Priv-ID as for the data read */
    g_assert_cmphex(d2_fetch & ~D2_CACHEABLE, ==, d2_data);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-cbass-err-cacheable-XXXXXX", &stub_path,
                         &err);
    g_assert_no_error(err);
    g_assert(write(fd, stub_code, sizeof(stub_code)) == sizeof(stub_code));
    close(fd);
    qtest_add_func("/j784s4-cbass-err-cacheable/a72", test_a72);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
