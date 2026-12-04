/*
 * QTest for the J784S4 safety-block stubs (ti-k3-safety): PBIST, LBIST,
 * DCC, MCRC64, ECC aggregators and WKUP POST_STAT. Each test starts a
 * block the way TI U-Boot k3_bist.c or TI SDL do and checks done / pass,
 * and that registers read back.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define PBIST14         0x033c0000
#define MCU_PBIST0      0x40e00000
#define MCU_LBIST       0x40f0c000
#define MAIN_R5F2_LBIST 0x0010c1a0
#define WKUP_POST_STAT  0x4300c2c0
#define DCC0            0x00800000
#define MCU_DCC2        0x40120000
#define MCU_MCRC        0x2a264000
#define MCU_R5_ECC0     0x40080000
#define MCU_MSRAM_ECC   0x4070b000
#define CTRL_MMR0       0x00100000
#define A72_1_PBIST1    0x4d10020400ull
#define MSMC_PBIST0     0x4d10000000ull

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static void pbist_run(QTestState *q, uint64_t base, uint32_t margin,
                      uint32_t dlr)
{
    qtest_writel(q, base + 0x180, 1);           /* PACT */
    qtest_writel(q, base + 0x1b4, margin);      /* MARGIN_MODE */
    qtest_writel(q, base + 0x164, dlr);         /* DLR */
    qtest_writel(q, base + 0x16c, 9);           /* STR */
    qtest_writel(q, base + 0x16c, 1);
}

/* TI's failure-insertion program, TRM Table 5-87: RF0L..RF10U, D, E */
static void pbist_neg_program(QTestState *q, uint64_t base)
{
    static const uint32_t rf[22] = {
        0x00000001, 0x00003123, 0x0513fc02, 0x00000002, 0x00000003,
        0x00000000, 0x00000004, 0x00000028, 0x64000044, 0x00000000,
        0x0006a006, 0x00000000, 0x00000007, 0x0000a0a0, 0x00000008,
        0x00000064, 0x00000009, 0x0000a5a5, 0x0000000a, 0x00000079,
        0x00000000, 0x00000001,
    };

    qtest_writel(q, base + 0x180, 1);           /* PACT */
    for (int i = 0; i < 22; i++) {
        qtest_writel(q, base + (i & 1 ? 0x40 : 0) + 4 * (i / 2), rf[i]);
    }
    qtest_writel(q, base + 0x120, 0xaaaaaaaa);  /* D */
    qtest_writel(q, base + 0x124, 0xaaaaaaaa);  /* E */
}

static void test_pbist(void)
{
    QTestState *q = start();

    /*
     * U-Boot pbist_self_test(): PBIST_TEST_MODE, DLR ROM|CAM -> pass.
     * PACT first: with PACT 0 no access goes through (TRM 12.10.5.5.2.1).
     */
    qtest_writel(q, PBIST14 + 0x1c4, 3);        /* PACT 0: dropped */
    qtest_writel(q, PBIST14 + 0x180, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1c4), ==, 0xffffffff);
    qtest_writel(q, PBIST14 + 0x1c4, 3);        /* ALGO */
    qtest_writel(q, PBIST14 + 0x1c8, 0xcccccc); /* RINFO */
    pbist_run(q, PBIST14, 0x7, 0x14);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x190), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1c4), ==, 3);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1c8), ==, 0xcccccc);
    g_assert_cmphex(qtest_readq(q, PBIST14 + 0x190), ==, 0);
    /*
     * failure insertion (negative test) with TI's program (Table 5-87):
     * TRM 12.10.5.5.2.2 expects FSRF0/1 = 1, FSRA0/1 = 0,
     * FSRDL0/1 = 0xffffffff
     */
    pbist_neg_program(q, PBIST14);
    pbist_run(q, PBIST14, 0xf, 0x10);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x190), ==, 1);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x194), ==, 1);
    g_assert_cmphex(qtest_readq(q, PBIST14 + 0x1a0), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1a8), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1b0), ==, 0xffffffff);
    /*
     * ROM test: MARGIN_MODE 0xf, DLR 0x310; no vector of TRM 5.5.27.1.1.3
     * programmed and D = E = 0 -> pass with FSRDL0 = D
     */
    qtest_writel(q, PBIST14 + 0x120, 0);
    qtest_writel(q, PBIST14 + 0x124, 0);
    pbist_run(q, PBIST14, 0xf, 0x310);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x190), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x194), ==, 0);
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1a8), ==, 0);
    /* compute-cluster PBISTs above 4 GiB (TRM Table 5-86) */
    pbist_run(q, A72_1_PBIST1, 0x7, 0x14);
    g_assert_cmphex(qtest_readl(q, A72_1_PBIST1 + 0x164), ==, 0x14);
    g_assert_cmphex(qtest_readq(q, A72_1_PBIST1 + 0x190), ==, 0);
    pbist_neg_program(q, MSMC_PBIST0);
    pbist_run(q, MSMC_PBIST0, 0xf, 0x10);
    g_assert_cmphex(qtest_readq(q, MSMC_PBIST0 + 0x190), ==,
                    0x100000001ull);
    /* an MCU instance as well */
    pbist_run(q, MCU_PBIST0, 0x7, 0x14);
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + 0x190), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + 0x164), ==, 0x14);
    qtest_quit(q);
}

static void test_lbist(void)
{
    QTestState *q = start();
    uint32_t ctrl;

    /*
     * POST (pins 9:8 = 00, option 1): SMS LBIST, MCU LBIST and PBIST
     * done, no fail, MCU MISR 0
     */
    g_assert_cmphex(qtest_readl(q, WKUP_POST_STAT), ==, 0x103);
    g_assert_cmphex(qtest_readl(q, MCU_LBIST + 0x1c), ==, 0);

    /* U-Boot lbist_start() on MAIN R5FSS2 */
    qtest_writel(q, MAIN_R5F2_LBIST + 0x04, 0x3ac0f04);   /* PATCOUNT */
    qtest_writel(q, MAIN_R5F2_LBIST + 0x08, 0xffffffff);  /* SEED0 */
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + 0x04), ==, 0x3ac0f04);
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + 0x08), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + 0x18) & 0x80000000,
                    ==, 0);
    ctrl = qtest_readl(q, MAIN_R5F2_LBIST) | 0xf000;
    qtest_writel(q, MAIN_R5F2_LBIST, ctrl);
    qtest_writel(q, MAIN_R5F2_LBIST, ctrl | 0x80000000);
    qtest_writel(q, MAIN_R5F2_LBIST, ctrl | 0x8f000000);
    qtest_clock_step(q, 100 * 1000);                      /* run: 10 us */
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + 0x18) & 0x80008000,
                    ==, 0x80000000);
    /* U-Boot lbist_get_misr(): OUT_MUX_CTL 2 (MISR), MISR_MUX_CTL 0 */
    qtest_writel(q, MAIN_R5F2_LBIST + 0x18, 0x200);
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + 0x1c), ==, 0x71d66f87);
    g_assert_cmphex(qtest_readl(q, MAIN_R5F2_LBIST + 0x18), ==, 0x80000200);

    /* every MAIN instance (sheet 76) reads its TRM 5.5.21 expected MISR */
    static const struct { uint32_t off, misr; } inst[] = {
        { 0xc000, 0x71d66f87 }, { 0xc020, 0x71d66f87 },
        { 0xc040, 0x53e1ef7b }, { 0xc060, 0x5c43b468 },
        { 0xc080, 0x57b0478f }, { 0xc0a0, 0x57b0478f },
        { 0xc0c0, 0x57b0478f }, { 0xc0e0, 0x57b0478f },
        { 0xc100, 0x14df0200 }, { 0xc120, 0x14df0200 },
        { 0xc180, 0xec6abe22 }, { 0xc1a0, 0x71d66f87 },
        { 0xc500, 0x87da5a92 }, { 0xc520, 0x87da5a92 },
        { 0xc540, 0x87da5a92 }, { 0xc560, 0x87da5a92 },
        { 0xc580, 0x87da5a92 }, { 0xc5a0, 0x87da5a92 },
        { 0xc5c0, 0x87da5a92 }, { 0xc5e0, 0x87da5a92 },
    };
    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        uint32_t b = CTRL_MMR0 + inst[i].off;

        qtest_writel(q, b, 0x8f00f000);
        qtest_clock_step(q, 100 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x18) & 0x80000000, ==,
                        0x80000000);
        qtest_writel(q, b + 0x18, 0x200);                 /* MISR */
        g_assert_cmphex(qtest_readl(q, b + 0x1c), ==, inst[i].misr);
    }
    qtest_quit(q);
}

static void test_dcc(void)
{
    QTestState *q = start();
    uint32_t bases[] = { DCC0, MCU_DCC2 };

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        uint32_t b = bases[i];

        g_assert_cmphex(qtest_readl(q, b + 0x00), ==, 0x5555);
        g_assert_cmphex(qtest_readl(q, b + 0x04), ==, 0x40010300);
        qtest_writel(q, b + 0x08, 0x12345);       /* CNTSEED0 */
        qtest_writel(q, b + 0x0c, 0x100);         /* VALIDSEED0 */
        qtest_writel(q, b + 0x10, 0x23456);       /* CNTSEED1 */
        qtest_writel(q, b + 0x28, 0xa002);        /* CLKSRC0 */
        g_assert_cmphex(qtest_readl(q, b + 0x08), ==, 0x12345);
        g_assert_cmphex(qtest_readl(q, b + 0x10), ==, 0x23456);
        g_assert_cmphex(qtest_readl(q, b + 0x28), ==, 0xa002);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 0);
        /*
         * Clock0 CLK_12M_RC, COUNT0 12000 (1 ms), VALID0 1200 (0.1 ms);
         * Clock1 the VBUS clock (value 9: 125 MHz MAIN, 166.67 MHz MCU,
         * TRM Table 5-35), COUNT1 1.05 ms of it: inside the window.
         * Single shot (SINGLESHOT 0xA), DCCENA 0xA: done when COUNT0 and
         * VALID0 reach 0, DCCENA then reads 5 (sheet 77, TRM 12.10.1.2.4).
         */
        qtest_writel(q, b + 0x08, 12000);
        qtest_writel(q, b + 0x0c, 1200);
        qtest_writel(q, b + 0x10, b == DCC0 ? 131250 : 175000);
        qtest_writel(q, b + 0x24, 0xa009);        /* CLKSRC1 */
        qtest_writel(q, b + 0x00, 0xaaaa);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 0);  /* still counting */
        qtest_clock_step(q, 1200 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 2);  /* DONE, no ERR */
        g_assert_cmphex(qtest_readl(q, b + 0x00), ==, 0xaaa5);
        qtest_writel(q, b + 0x14, 2);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 0);
        /* TI SDL's start: DCCENA 0xF, single shot 0xB (ends at COUNT1 0) */
        qtest_writel(q, b + 0x00, 0xab0f);
        qtest_clock_step(q, 1200 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 2);
        g_assert_cmphex(qtest_readl(q, b + 0x00), ==, 0xab05);
        qtest_writel(q, b + 0x14, 2);
        /* DCCENA 5 stops: no run, no done */
        qtest_writel(q, b + 0x00, 0xaa05);
        qtest_clock_step(q, 1200 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 0);
        /* continuous (SINGLESHOT 5 or 0): no done, no error in the window */
        qtest_writel(q, b + 0x00, 0xa5aa);
        qtest_clock_step(q, 5000 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 0);
        qtest_writel(q, b + 0x00, 0xa00f);
        qtest_clock_step(q, 5000 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + 0x00), ==, 0xa00f);
        /* Clock1 too early (0.6 ms): ERRFLG, the error count */
        qtest_writel(q, b + 0x00, 0xa005);
        qtest_writel(q, b + 0x10, b == DCC0 ? 75000 : 100000);
        qtest_writel(q, b + 0x00, 0xa00f);
        qtest_clock_step(q, 1200 * 1000);
        g_assert_cmphex(qtest_readl(q, b + 0x14), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + 0x34), ==, 1);
    }
    qtest_quit(q);
}

static void test_mcrc(void)
{
    QTestState *q = start();

    /* data capture (mode 0): a PSA_SIGREG write plants a seed */
    qtest_writel(q, MCU_MCRC + 0x60, 0x89abcdef);     /* PSA_SIGREGL1 */
    qtest_writel(q, MCU_MCRC + 0x64, 0x01234567);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==,
                    0x0123456789abcdefull);
    /* CRC_REG holds the pre-determined value written (TRM 12.10.3.2.6) */
    qtest_writel(q, MCU_MCRC + 0x68, 0xcafef00d);
    qtest_writel(q, MCU_MCRC + 0x6c, 0x12345678);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x68), ==,
                    0x12345678cafef00dull);
    qtest_writel(q, MCU_MCRC + 0x10, 3);              /* CTRL2: full CPU */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x10), ==, 3);
    qtest_writel(q, MCU_MCRC + 0x40, 0x10);           /* PCOUNT1 */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x40), ==, 0x10);
    qtest_writel(q, MCU_MCRC + 0x00, 1);              /* PSA_SWRE1 */
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==, 0);
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    /*
     * CRC64 x^64 + x^4 + x^3 + x + 1 (TRM 12.10.3.2.4): one pattern d
     * from signature s gives (s ^ d) * x^64 mod P; a 32-bit write is a
     * zero-padded pattern. Values from a reference computation.
     */
    qtest_writel(q, MCU_MCRC + 0x60, 1);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==, 0x1b);
    qtest_writel(q, MCU_MCRC + 0x00, 1);
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    qtest_writel(q, MCU_MCRC + 0x60, 0x89abcdef);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==, 0xd4d1ee7b9ull);
    qtest_writel(q, MCU_MCRC + 0x64, 0x01234567);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==,
                    0x184bb2486e3a6e93ull);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x70), ==,   /* SECSIG */
                    0x184bb2486e3a6e93ull);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x78), ==,   /* RAW_DATA */
                    0x0123456700000000ull);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x68), ==,   /* unchanged */
                    0x12345678cafef00dull);
    /* one 64-bit pattern (SDL's 64-bit write) */
    qtest_writel(q, MCU_MCRC + 0x00, 1);
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    qtest_writeq(q, MCU_MCRC + 0x60, 0x0123456789abcdefull);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==,
                    0x184bb2ec4d1ee7b9ull);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x38), ==, 0);   /* BUSY */
    qtest_writel(q, MCU_MCRC + 0x18, 0x1f);           /* INTS */
    qtest_writel(q, MCU_MCRC + 0x20, 0x01);           /* INTR */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x18), ==, 0x1e);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0);   /* STATUS */
    qtest_quit(q);
}

/*
 * TRM 12.10.3.2.4 / 12.10.3.2.6: byte, halfword, word and doubleword
 * access to PSA_SIGREG and CRC_REG; a narrow PSA write is one pattern with
 * the unwritten byte lanes zero. 12.10.3.2.11.7: a channel is restarted
 * with byte writes of CTRL0 / CTRL2. Signatures from the model's PSA bit
 * order (data bit 63 first, as TI Linux mcrc64.c's software CRC).
 */
static void test_mcrc_narrow(void)
{
    QTestState *q = start();

    qtest_writel(q, MCU_MCRC + 0x10, 0x0303);         /* ch 1, 2 full CPU */
    qtest_writel(q, MCU_MCRC + 0x00, 0x0101);         /* PSA_SWRE1/2 */
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    /* a byte write of 1 is the pattern 1, as a 32-bit write of 1 */
    qtest_writeb(q, MCU_MCRC + 0x60, 1);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==, 0x1b);
    qtest_writel(q, MCU_MCRC + 0x00, 1);
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    /* a byte in lane 1 of PSA_SIGREGL1: the pattern 000000000000A500h */
    qtest_writeb(q, MCU_MCRC + 0x61, 0xa5);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==, 0xe9700);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x78), ==, 0xa500); /* RAW */
    /* a halfword in lanes 6-7 (PSA_SIGREGH1 + 2): BEEF000000000000h */
    qtest_writew(q, MCU_MCRC + 0x66, 0xbeef);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==,
                    0xdab90000008e7199ull);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x78), ==,
                    0xbeef000000000000ull);
    /* the same two patterns as 64-bit writes give the same signature */
    qtest_writel(q, MCU_MCRC + 0x00, 0x0100);
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    qtest_writeq(q, MCU_MCRC + 0xa0, 0xa500);
    qtest_writeq(q, MCU_MCRC + 0xa0, 0xbeef000000000000ull);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0xa0), ==,
                    0xdab90000008e7199ull);
    /* sub-word reads give the lanes */
    g_assert_cmphex(qtest_readb(q, MCU_MCRC + 0x67), ==, 0xda);
    g_assert_cmphex(qtest_readw(q, MCU_MCRC + 0x60), ==, 0x7199);
    /* CRC_REG takes byte and halfword writes, lane by lane */
    qtest_writel(q, MCU_MCRC + 0x68, 0x11223344);
    qtest_writeb(q, MCU_MCRC + 0x69, 0xaa);
    qtest_writew(q, MCU_MCRC + 0x6e, 0x5566);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x68), ==,
                    0x556600001122aa44ull);

    /* restart channel 2 alone by byte writes (12.10.3.2.11.7) */
    qtest_writeb(q, MCU_MCRC + 0x01, 1);              /* PSA_SWRE2 */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x00), ==, 0x100);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0xa0), ==, 0);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==,   /* ch 1 kept */
                    0xdab90000008e7199ull);
    qtest_writeb(q, MCU_MCRC + 0x11, 0);              /* CH2_MODE: capture */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x10), ==, 0x0003);
    qtest_writeb(q, MCU_MCRC + 0x11, 3);              /* CH2_MODE: full CPU */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x10), ==, 0x0303);
    qtest_writeb(q, MCU_MCRC + 0x01, 0);              /* release */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x00), ==, 0);
    qtest_writeb(q, MCU_MCRC + 0xa0, 1);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0xa0), ==, 0x1b);
    g_assert_cmphex(qtest_readq(q, MCU_MCRC + 0x60), ==,
                    0xdab90000008e7199ull);
    qtest_quit(q);
}

/* a debug (monitor "x", MemTxAttrs.debug) 32-bit read of addr */
static uint32_t debug_readl(QTestState *q, uint64_t addr)
{
    g_autofree char *out = qtest_hmp(q, "x /1wx 0x%" PRIx64, addr);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
}

/*
 * TRM 12.10.3.2.13: an emulator read has no side effect: INT_OFFSET keeps
 * the flag, and a CURSEC read does not unfreeze CURSEC (12.10.3.2.10).
 */
static void test_mcrc_debug(void)
{
    QTestState *q = start();

    qtest_writel(q, MCU_MCRC + 0x40, 1);              /* PCOUNT1 */
    qtest_writel(q, MCU_MCRC + 0x44, 1);              /* SCOUNT1 */
    qtest_writel(q, MCU_MCRC + 0x18, 0x02);           /* INTS: CH1 fail */
    qtest_writel(q, MCU_MCRC + 0x10, 1);              /* CH1 AUTO */
    qtest_writel(q, MCU_MCRC + 0x68, 0);
    qtest_writel(q, MCU_MCRC + 0x6c, 0);
    qtest_writel(q, MCU_MCRC + 0x60, 1);              /* a failing sector */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0x02);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x48), ==, 1);   /* CURSEC */
    /* the debugger sees the offset; the flag stays */
    g_assert_cmphex(debug_readl(q, MCU_MCRC + 0x30), ==, 1);
    g_assert_cmphex(debug_readl(q, MCU_MCRC + 0x30), ==, 1);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0x02);
    /* the functional read clears it */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x30), ==, 1);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x30), ==, 0);

    /*
     * The fail above was taken after a CURSEC read: a second fail with
     * the flag cleared but CURSEC only read by the debugger is an overrun
     * (CURSEC stays frozen).
     */
    qtest_writel(q, MCU_MCRC + 0x00, 1);              /* PSA_SWRE1: re-arm */
    qtest_writel(q, MCU_MCRC + 0x00, 0);
    qtest_writel(q, MCU_MCRC + 0x68, 0);
    qtest_writel(q, MCU_MCRC + 0x6c, 0);
    qtest_writel(q, MCU_MCRC + 0x60, 1);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28) & 0x04, ==, 0);
    qtest_writel(q, MCU_MCRC + 0x28, 0x02);           /* STATUS: W1C fail */
    g_assert_cmphex(debug_readl(q, MCU_MCRC + 0x48), ==, 1);
    qtest_writel(q, MCU_MCRC + 0x68, 0);
    qtest_writel(q, MCU_MCRC + 0x6c, 0);
    qtest_writel(q, MCU_MCRC + 0x60, 1);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28) & 0x04, ==, 0x04);
    qtest_quit(q);
}

static uint32_t ecc_svbus_read(QTestState *q, uint64_t b, uint32_t ram,
                               uint32_t off)
{
    qtest_writel(q, b + 0x08, ram | (off << 16) | 0x8000);
    g_assert_cmphex(qtest_readl(q, b + 0x08) & 0x01000000, ==, 0x01000000);
    return qtest_readl(q, b + off);
}

static void test_ecc(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, MCU_R5_ECC0 + 0x00), ==, 0x66a02a01);
    g_assert_cmphex(qtest_readl(q, MCU_R5_ECC0 + 0x0c), ==, 0x24);
    g_assert_cmphex(qtest_readl(q, MCU_MSRAM_ECC + 0x0c), ==, 3);
    /* 8- and 16-bit reads: the byte lanes of the 32-bit register */
    g_assert_cmphex(qtest_readb(q, MCU_R5_ECC0 + 0x00), ==, 0x01);
    g_assert_cmphex(qtest_readb(q, MCU_R5_ECC0 + 0x01), ==, 0x2a);
    g_assert_cmphex(qtest_readb(q, MCU_R5_ECC0 + 0x03), ==, 0x66);
    g_assert_cmphex(qtest_readw(q, MCU_R5_ECC0 + 0x00), ==, 0x2a01);
    g_assert_cmphex(qtest_readw(q, MCU_R5_ECC0 + 0x02), ==, 0x66a0);
    g_assert_cmphex(qtest_readb(q, MCU_R5_ECC0 + 0x0c), ==, 0x24);
    /* a sub-word write is dropped: VECTOR keeps its value */
    qtest_writel(q, MCU_R5_ECC0 + 0x08, 2);
    qtest_writeb(q, MCU_R5_ECC0 + 0x08, 3);
    qtest_writew(q, MCU_R5_ECC0 + 0x08, 3);
    g_assert_cmphex(qtest_readl(q, MCU_R5_ECC0 + 0x08) & 0x7ff, ==, 2);
    /* wrapper CTRL of RAM 2 written through VECTOR, read back */
    qtest_writel(q, MCU_R5_ECC0 + 0x08, 2);
    qtest_writel(q, MCU_R5_ECC0 + 0x14, 0x7);
    qtest_writel(q, MCU_R5_ECC0 + 0x08, 3);
    qtest_writel(q, MCU_R5_ECC0 + 0x14, 0x5);
    g_assert_cmphex(ecc_svbus_read(q, MCU_R5_ECC0, 2, 0x14), ==, 0x7);
    g_assert_cmphex(ecc_svbus_read(q, MCU_R5_ECC0, 3, 0x14), ==, 0x5);
    /* error status: none */
    for (uint32_t off = 0x20; off < 0x2c; off += 4) {
        qtest_writel(q, MCU_R5_ECC0 + 0x08, 2);
        qtest_writel(q, MCU_R5_ECC0 + off, 0xffffffff);
        g_assert_cmphex(ecc_svbus_read(q, MCU_R5_ECC0, 2, off), ==, 0);
    }
    /* enable set/clear pairs, status 0 */
    qtest_writel(q, MCU_R5_ECC0 + 0x80, 0xf0);
    qtest_writel(q, MCU_R5_ECC0 + 0xc0, 0x30);
    g_assert_cmphex(qtest_readl(q, MCU_R5_ECC0 + 0x80), ==, 0xc0);
    g_assert_cmphex(qtest_readl(q, MCU_R5_ECC0 + 0xc0), ==, 0xc0);
    qtest_writel(q, MCU_MSRAM_ECC + 0x200, 3);
    g_assert_cmphex(qtest_readl(q, MCU_MSRAM_ECC + 0x204), ==, 3);
    g_assert_cmphex(qtest_readl(q, MCU_MSRAM_ECC + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_MSRAM_ECC + 0x140), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_MSRAM_ECC + 0x208), ==, 0);
    qtest_quit(q);
}

static void test_reset(void)
{
    QTestState *q = start();

    qtest_writel(q, DCC0 + 0x08, 0x1234);
    qtest_writel(q, DCC0 + 0x00, 0xaaaa);
    qtest_writel(q, PBIST14 + 0x180, 1);
    qtest_writel(q, PBIST14 + 0x1c4, 3);
    qtest_qmp_assert_success(q, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x180), ==, 0);
    qtest_writel(q, PBIST14 + 0x180, 1);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x00), ==, 0x5555);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x14), ==, 0);
    /* ALGO resets to all ones (sheet 216 l.226) */
    g_assert_cmphex(qtest_readl(q, PBIST14 + 0x1c4), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, MCU_R5_ECC0 + 0x0c), ==, 0x24);
    qtest_quit(q);
}

/*
 * Sheet resets and access per register group (TI register
 * workbook J784S4_Registers_Public_20250808, the .inc's line numbers).
 */
#define ECC_AGGR0       0x00c02000      /* sheet 104: NUM_RAMS 59 */
#define MCU_ECC_AGGR0   0x47200000      /* sheet 158 */
#define NAVSS_MCRC      0x31f70000
#define ESM0_BASE       0x00700000
#define MCU_ESM0_BASE   0x40800000
#define GIC_DCC0_DONE   (328 - 32)      /* appendix: GIC500SS_SPI_IN_328 */

static void test_pbist_sheet(void)
{
    QTestState *q = start();
    static const struct { uint32_t off, val; } r[] = {
        /* SCR: the sheet's fields SCR3..0 76h 54h 32h 10h */
        { 0x164, 0x208 }, { 0x170, 0x76543210 }, { 0x174, 0xfedcba98 },
        { 0x17c, 0x68 }, { 0x188, 0x9 }, { 0x1c0, 0x3 },
        { 0x1c4, 0xffffffff }, { 0x1c8, 0xffffffff }, { 0x1cc, 0xffffffff },
        { 0x190, 0 }, { 0x1b8, 0 },
    };

    qtest_writel(q, MCU_PBIST0 + 0x180, 1);            /* PACT */
    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + r[i].off), ==, r[i].val);
    }
    /* R/W stored; FSRF (R) ignores writes; reserved reads 0 */
    qtest_writel(q, MCU_PBIST0 + 0x000, 0x12345678);   /* RF0L 31:0 */
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + 0x000), ==, 0x12345678);
    qtest_writel(q, MCU_PBIST0 + 0x100, 0x12345678);   /* A0: 15:0 only */
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + 0x100), ==, 0x5678);
    qtest_writel(q, MCU_PBIST0 + 0x190, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + 0x190), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_PBIST0 + 0x80), ==, 0);
    qtest_quit(q);
}

static void test_dcc_sheet(void)
{
    QTestState *q = start();

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x00), ==, 0x5555);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x04), ==, 0x40010300);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x2c), ==, 0x555);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x30), ==, 0x7);
    qtest_writel(q, DCC0 + 0x04, 0);                /* DCCREV: R */
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x04), ==, 0x40010300);
    qtest_writel(q, DCC0 + 0x34, 0xffffffff);       /* DCCERRCNT R/W */
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x34), ==, 0x3ff);
    /* single shot with DONEENA on: DONEFLG and the done interrupt */
    g_assert_false(qtest_get_irq(q, GIC_DCC0_DONE));
    /* seeds 0 (TI: undefined operation): the model ends the shot at once */
    qtest_writel(q, DCC0 + 0x00, 0xfa5f);  /* DONE 0xF, SHOT 0xA, ERR 5, ENA 0xF */
    qtest_clock_step(q, 20000);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x14), ==, 0x2);
    g_assert_true(qtest_get_irq(q, GIC_DCC0_DONE));
    qtest_writel(q, DCC0 + 0x14, 0x2);              /* W1C */
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x14), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_DCC0_DONE));
    /* DONEENA 5 masks the line */
    qtest_writel(q, DCC0 + 0x00, 0x5a5f);
    qtest_clock_step(q, 20000);
    g_assert_cmphex(qtest_readl(q, DCC0 + 0x14), ==, 0x2);
    g_assert_false(qtest_get_irq(q, GIC_DCC0_DONE));
    qtest_quit(q);
}

static void test_mcrc_sheet(void)
{
    QTestState *q = start();
    uint64_t a, b;

    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x140), ==, 0x7);
    qtest_writel(q, NAVSS_MCRC + 0x140, 0);         /* MCRC_BUS_SEL R/W */
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x140), ==, 0);
    qtest_writel(q, NAVSS_MCRC + 0x30, 0x1234);     /* INT_OFFSET_REG: R */
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x30), ==, 0);
    /* full-CPU mode (3) on channels 1 and 2 */
    qtest_writel(q, NAVSS_MCRC + 0x10, 0x0303);
    qtest_writel(q, NAVSS_MCRC + 0x00, 0x0101);     /* PSA_SWRE1/2 */
    qtest_writel(q, NAVSS_MCRC + 0x00, 0);
    qtest_writeq(q, NAVSS_MCRC + 0x60, 0x0123456789abcdefull);
    /* the same pattern through channel 2's 128-byte copy block (W) */
    qtest_writeq(q, NAVSS_MCRC + 0x280 + 0x18, 0x0123456789abcdefull);
    a = qtest_readq(q, NAVSS_MCRC + 0x60);
    b = qtest_readq(q, NAVSS_MCRC + 0xa0);
    g_assert_cmphex(a, !=, 0);
    g_assert_cmphex(a, ==, b);
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x280), ==, 0);  /* W: 0 */
    qtest_quit(q);
}

/*
 * NAVSS0_VIRT_ALIAS_n_MCRC0_S_CFG_MCRC64 (TRM 2.1; sheet 183's 65 rows at
 * VIRT_ALIAS_15): the same MCRC as 0x31f70000, register for register and
 * signature for signature.
 */
#define NAVSS_MCRC_ALIAS(n)     (0x4b01f70000ull + 0x10000000ull * (n))

static void test_mcrc_virt_alias(void)
{
    QTestState *q = start();
    uint64_t a15 = NAVSS_MCRC_ALIAS(15);
    uint64_t sig;

    /* resets through every window: MCRC_BUS_SEL 7h, the rest 0 */
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(q, NAVSS_MCRC_ALIAS(n) + 0x140), ==, 0x7);
        g_assert_cmphex(qtest_readl(q, NAVSS_MCRC_ALIAS(n) + 0x10), ==, 0);
    }
    /* alias -> base */
    qtest_writel(q, a15 + 0x10, 0x0303);            /* CTRL2: ch 1, 2 CPU */
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x10), ==, 0x0303);
    qtest_writel(q, a15 + 0x40, 0x10);              /* PCOUNT_REG1 */
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x40), ==, 0x10);
    qtest_writel(q, a15 + 0x68, 0xcafef00d);        /* CRC_REGL1 */
    qtest_writel(q, a15 + 0x6c, 0x12345678);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0x68), ==,
                    0x12345678cafef00dull);
    /* base -> alias */
    qtest_writel(q, NAVSS_MCRC + 0x140, 0);         /* MCRC_BUS_SEL */
    g_assert_cmphex(qtest_readl(q, a15 + 0x140), ==, 0);
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC_ALIAS(0) + 0x140), ==, 0);
    qtest_writel(q, NAVSS_MCRC + 0x18, 0x1f);       /* INTS */
    g_assert_cmphex(qtest_readl(q, a15 + 0x18), ==, 0x1f);
    qtest_writel(q, a15 + 0x20, 0x01);              /* INTR clears in base */
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x18), ==, 0x1e);

    /*
     * one PSA: reset through the base, pattern through the alias; the
     * signature is test_mcrc()'s 64-bit pattern value, seen in both
     */
    qtest_writel(q, NAVSS_MCRC + 0x00, 1);          /* PSA_SWRE1 */
    qtest_writel(q, NAVSS_MCRC + 0x00, 0);
    g_assert_cmphex(qtest_readq(q, a15 + 0x60), ==, 0);
    qtest_writeq(q, a15 + 0x60, 0x0123456789abcdefull);
    sig = qtest_readq(q, NAVSS_MCRC + 0x60);
    g_assert_cmphex(sig, ==, 0x184bb2ec4d1ee7b9ull);
    g_assert_cmphex(qtest_readq(q, a15 + 0x60), ==, sig);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC_ALIAS(3) + 0x60), ==, sig);
    g_assert_cmphex(qtest_readq(q, a15 + 0x78), ==,  /* RAW_DATA */
                    0x0123456789abcdefull);
    /* a second pattern through the base advances the alias's signature */
    qtest_writeq(q, NAVSS_MCRC + 0x60, 0x0123456789abcdefull);
    g_assert_cmphex(qtest_readq(q, a15 + 0x60), !=, sig);
    g_assert_cmphex(qtest_readq(q, a15 + 0x60), ==,
                    qtest_readq(q, NAVSS_MCRC + 0x60));
    g_assert_cmphex(qtest_readl(q, a15 + 0x28), ==, 0);   /* STATUS */
    g_assert_cmphex(qtest_readl(q, a15 + 0x38), ==, 0);   /* BUSY */
    qtest_quit(q);
}

/*
 * PSA_SIGREG in data capture mode (CHn_MODE 0, the reset) and through the
 * 128-byte copy blocks (I0_PSA_SIGREGn_CPY_j, W, "the result can be found
 * in the PSASIG1 register"):
 * - the model's HW-VERIFY at mcrc_psa_write(): a narrow write in data
 *   capture mode plants only its byte lanes (its own check, on channel 1);
 * - narrow writes to a CPY block are channel n's PSA_SIGREG at the lanes
 *   of the address (offset in the block mod 8): data capture on channel 3;
 *   compression on channel 2 in Full-CPU mode gives the signatures of the
 *   same patterns written to PSA_SIGREG (test_mcrc_narrow), RAW_DATAREG2
 *   the pattern; the block reads 0 (W).
 */
static void test_mcrc_capture_cpy(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x10), ==, 0);   /* capture */
    qtest_writel(q, NAVSS_MCRC + 0x60, 0x11223344);
    qtest_writeb(q, NAVSS_MCRC + 0x61, 0xaa);
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x60), ==, 0x1122aa44);
    qtest_writel(q, NAVSS_MCRC + 0x64, 0x55667788);
    qtest_writew(q, NAVSS_MCRC + 0x66, 0xbeef);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0x60), ==,
                    0xbeef77881122aa44ull);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0x78), ==,       /* RAW */
                    0xbeef000000000000ull);

    /* channel 3, data capture, through its block at 0x300 */
    qtest_writel(q, NAVSS_MCRC + 0x300 + 0x10, 0x11223344);
    qtest_writeb(q, NAVSS_MCRC + 0x300 + 0x19, 0xaa);
    qtest_writew(q, NAVSS_MCRC + 0x300 + 0x7e, 0xbeef);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xe0), ==,
                    0xbeef00001122aa44ull);

    /* channel 2, Full-CPU, through its block at 0x280 */
    qtest_writel(q, NAVSS_MCRC + 0x10, 0x0300);
    qtest_writel(q, NAVSS_MCRC + 0x00, 0x0100);           /* PSA_SWRE2 */
    qtest_writel(q, NAVSS_MCRC + 0x00, 0);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xa0), ==, 0);
    qtest_writeb(q, NAVSS_MCRC + 0x280 + 0x41, 0xa5);     /* lane 1 */
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xa0), ==, 0xe9700);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xb8), ==, 0xa500);
    qtest_writew(q, NAVSS_MCRC + 0x280 + 0x7e, 0xbeef);   /* lanes 6-7 */
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xa0), ==,
                    0xdab90000008e7199ull);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xb8), ==,
                    0xbeef000000000000ull);
    g_assert_cmphex(qtest_readl(q, NAVSS_MCRC + 0x280 + 0x40), ==, 0);
    g_assert_cmphex(qtest_readb(q, NAVSS_MCRC + 0x280 + 0x7f), ==, 0);
    /* channel 1 (data capture) and 3 untouched */
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0x60), ==,
                    0xbeef77881122aa44ull);
    g_assert_cmphex(qtest_readq(q, NAVSS_MCRC + 0xe0), ==,
                    0xbeef00001122aa44ull);
    qtest_quit(q);
}

/*
 * CRC_INT_OFFSET_REG (sheet 182: CRC 7:0, "Reading the offset register
 * automatically clears the respective interrupt flag"): a byte or
 * halfword read of lanes 1-3 reads 0 and leaves the flag; the read of
 * byte 0 returns the offset and clears it.
 */
static void test_mcrc_int_offset_lanes(void)
{
    QTestState *q = start();

    qtest_writel(q, MCU_MCRC + 0x40, 1);              /* PCOUNT1 */
    qtest_writel(q, MCU_MCRC + 0x44, 1);              /* SCOUNT1 */
    qtest_writel(q, MCU_MCRC + 0x18, 0x02);           /* INTS: CH1 fail */
    qtest_writel(q, MCU_MCRC + 0x10, 1);              /* CH1 AUTO */
    qtest_writel(q, MCU_MCRC + 0x68, 0);
    qtest_writel(q, MCU_MCRC + 0x6c, 0);
    qtest_writel(q, MCU_MCRC + 0x60, 1);              /* a failing sector */
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0x02);
    g_assert_cmphex(qtest_readb(q, MCU_MCRC + 0x31), ==, 0);
    g_assert_cmphex(qtest_readb(q, MCU_MCRC + 0x33), ==, 0);
    g_assert_cmphex(qtest_readw(q, MCU_MCRC + 0x32), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0x02);
    g_assert_cmphex(qtest_readb(q, MCU_MCRC + 0x30), ==, 1);
    g_assert_cmphex(qtest_readl(q, MCU_MCRC + 0x28), ==, 0);
    g_assert_cmphex(qtest_readw(q, MCU_MCRC + 0x30), ==, 0);
    qtest_quit(q);
}

static void test_ecc_sheet(void)
{
    QTestState *q = start();
    uint32_t raw;

    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x00), ==, 0x66a03a01);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x0c), ==, 59);
    g_assert_cmphex(qtest_readl(q, MCU_ECC_AGGR0 + 0x0c), ==, 89);
    /* SEC_STATUS_REG1 bit 26 (ECCAGG_PEND) R/W1TS; bit 27 does not exist */
    qtest_writel(q, ECC_AGGR0 + 0x44, 0x0c000000);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x44), ==, 0x04000000);
    /* enabled: the corrected level event, ESM0 event 422 (appendix) */
    raw = qtest_readl(q, ESM0_BASE + 0x400 + 13 * 0x20);
    g_assert_cmphex(raw & (1u << 6), ==, 0);
    qtest_writel(q, ECC_AGGR0 + 0x84, 0x04000000);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0xc4), ==, 0x04000000);
    raw = qtest_readl(q, ESM0_BASE + 0x400 + 13 * 0x20);
    g_assert_cmphex(raw & (1u << 6), ==, 1u << 6);
    /*
     * clear through the endpoint's ERR_STAT1 (RAM 58 = 32 + 26): bits 9:8
     * decrement the pending count (CLR_ECC_SEC / COR_PEND_CLR, TRM
     * 12.10.6.3.5, 12.10.6.3.12)
     */
    qtest_writel(q, ECC_AGGR0 + 0x08, 58);
    qtest_writel(q, ECC_AGGR0 + 0x20, 1u << 8);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x44), ==, 0);
    /*
     * endpoint 3, group 0 a parity checker (appendix sheet 9): a FORCE_DE
     * (checks on) causes no failure, TRM 12.10.6.2.7.3 "A 2 bit injection
     * on parity will not cause a failure"; a FORCE_SE is non-correctable
     * there (12.10.6.2.5) and sets its DED bit
     */
    qtest_writel(q, ECC_AGGR0 + 0x08, 3);
    qtest_writel(q, ECC_AGGR0 + 0x14, 0x12);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x140) & 8, ==, 0);
    qtest_writel(q, ECC_AGGR0 + 0x08, 3);
    qtest_writel(q, ECC_AGGR0 + 0x14, 0x0a);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x140) & 8, ==, 8);
    /* AGGR_STATUS_SET counts up (R/WI), CLR down (R/WD) */
    qtest_writel(q, ECC_AGGR0 + 0x208, 1);
    qtest_writel(q, ECC_AGGR0 + 0x208, 1);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x208), ==, 2);
    qtest_writel(q, ECC_AGGR0 + 0x20c, 1);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR0 + 0x20c), ==, 1);
    /* MCU_mcu_ecc_aggr0 uncorrected -> MCU_ESM0 event 71 (group 2 bit 7) */
    qtest_writel(q, MCU_ECC_AGGR0 + 0x180, 1);
    qtest_writel(q, MCU_ECC_AGGR0 + 0x140, 1);
    raw = qtest_readl(q, MCU_ESM0_BASE + 0x400 + 2 * 0x20);
    g_assert_cmphex(raw & (1u << 7), ==, 1u << 7);
    qtest_quit(q);
}

/*
 * Endpoint kinds (appendix sheet 9): NAVSS0_VIRTSS_ECC_AGGR_0 endpoint 0
 * is an interconnect endpoint with checker groups redundant (0), EDC (1)
 * and parity (2-5); CSI_RX_IF0's endpoint 2 is an inject-only wrapper.
 */
#define VIRTSS_AGGR     0x31002000
#define VIRTSS_ALIAS(n) (0x4b01002000ull + 0x10000000ull * (n))
#define CSI_RX0_AGGR    0x02a30000
/* its endpoint 49, group 3: a 12-bit redundant checker (sheet 9) */
#define MSMC0_AGGR      0x4d20000000ull

static void cbass_inject_ep(QTestState *q, uint64_t b, unsigned ep,
                            unsigned grp, unsigned bit, uint32_t force)
{
    qtest_writel(q, b + 0x08, ep);
    qtest_writel(q, b + 0x14, 0x2);                 /* ECC_CHECK */
    qtest_writel(q, b + 0x18, bit << 16 | grp);     /* ERR_CTRL1 */
    qtest_writel(q, b + 0x14, 0x2 | force);         /* FORCE_SE / _DE */
}

/*
 * endpoint 0 with its pending counts cleared first (read, write back the
 * *_PEND_CLR fields): ECC_CBASS_ERR_STAT1 captures only when all are 0
 * (TRM 12.10.6.2.5)
 */
static void cbass_inject(QTestState *q, uint64_t b, unsigned grp,
                         unsigned bit, uint32_t force)
{
    uint32_t st = ecc_svbus_read(q, b, 0, 0x20);

    qtest_writel(q, b + 0x08, 0);
    qtest_writel(q, b + 0x20, st & 0xff00);
    g_assert_cmphex(ecc_svbus_read(q, b, 0, 0x20) & 0xffff, ==, 0);
    cbass_inject_ep(q, b, 0, grp, bit, force);
}

static void test_ecc_endpoints(void)
{
    QTestState *q = start();

    /* ECC_CBASS_ERR_STAT2 ERR_BIT (TRM 12.10.6.3.13) */
    cbass_inject(q, VIRTSS_AGGR, 1, 5, 0x8);
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x20) >> 16, ==, 1);
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x24), ==, 5);
    cbass_inject(q, VIRTSS_AGGR, 1, 3, 0x10);       /* DE: not captured */
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x24), ==, 5);
    cbass_inject(q, VIRTSS_AGGR, 0, 0, 0x8);        /* redundant, 1 bit */
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x24), ==, 0);
    cbass_inject_ep(q, MSMC0_AGGR, 49, 3, 4, 0x8);  /* redundant: the bit */
    g_assert_cmphex(ecc_svbus_read(q, MSMC0_AGGR, 49, 0x24), ==, 4);
    /* FORCE_DE on a redundant or parity group: one more INJ_UNC (the SE
     * above was one), ERR_BIT stays */
    cbass_inject_ep(q, MSMC0_AGGR, 49, 3, 7, 0x10);
    g_assert_cmphex(ecc_svbus_read(q, MSMC0_AGGR, 49, 0x20) & 0xc0, ==, 0x80);
    g_assert_cmphex(ecc_svbus_read(q, MSMC0_AGGR, 49, 0x24), ==, 4);
    cbass_inject(q, VIRTSS_AGGR, 1, 6, 0x8);
    cbass_inject(q, VIRTSS_AGGR, 2, 0, 0x10);       /* parity, DE */
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x24), ==, 6);
    cbass_inject(q, VIRTSS_AGGR, 1, 7, 0x8);
    cbass_inject(q, VIRTSS_AGGR, 2, 3, 0x8);        /* parity: segment 0 */
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x24), ==, 0);
    /* serial writes do not reach ERR_STAT2 (R) */
    cbass_inject(q, VIRTSS_AGGR, 1, 9, 0x8);
    qtest_writel(q, VIRTSS_AGGR + 0x24, 0xffffffff);
    g_assert_cmphex(ecc_svbus_read(q, VIRTSS_AGGR, 0, 0x24), ==, 9);

    /*
     * Inject only (TRM 12.10.6.2.7.4.3 table): ECC_CHECK / ENABLE_RMW not
     * writable, ECC_ENABLE cleared by any write
     */
    g_assert_cmphex(ecc_svbus_read(q, CSI_RX0_AGGR, 2, 0x14), ==, 0x181);
    qtest_writel(q, CSI_RX0_AGGR + 0x08, 2);
    qtest_writel(q, CSI_RX0_AGGR + 0x14, 0x1c7);
    g_assert_cmphex(ecc_svbus_read(q, CSI_RX0_AGGR, 2, 0x14), ==, 0x1c0);
    /* the full wrapper beside it keeps them (endpoint 1) */
    qtest_writel(q, CSI_RX0_AGGR + 0x08, 1);
    qtest_writel(q, CSI_RX0_AGGR + 0x14, 0x1c7);
    g_assert_cmphex(ecc_svbus_read(q, CSI_RX0_AGGR, 1, 0x14), ==, 0x1c7);
    qtest_writel(q, CSI_RX0_AGGR + 0x14, 0x187);

    /*
     * ECC_ERR_STAT1 ECC_SEC / ECC_DED of an inject-only wrapper "not
     * used" (12.10.6.3.5): a write sets no aggregator status; PARITY_ERR
     * still does (DED)
     */
    qtest_writel(q, CSI_RX0_AGGR + 0x80, 0x6);
    qtest_writel(q, CSI_RX0_AGGR + 0x180, 0x6);
    qtest_writel(q, CSI_RX0_AGGR + 0x08, 2);
    qtest_writel(q, CSI_RX0_AGGR + 0x20, 0x5);
    g_assert_cmphex(ecc_svbus_read(q, CSI_RX0_AGGR, 2, 0x20), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x140), ==, 0);
    qtest_writel(q, CSI_RX0_AGGR + 0x08, 2);
    qtest_writel(q, CSI_RX0_AGGR + 0x20, 0x20);
    g_assert_cmphex(ecc_svbus_read(q, CSI_RX0_AGGR, 2, 0x20), ==, 0x2020);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x40), ==, 0);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x140), ==, 0x4);
    /* a SEC bit software set (W1TS) still goes with CLR_ECC_SEC */
    qtest_writel(q, CSI_RX0_AGGR + 0x40, 0x4);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x40), ==, 0x4);
    qtest_writel(q, CSI_RX0_AGGR + 0x08, 2);
    qtest_writel(q, CSI_RX0_AGGR + 0x20, 0x100);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x40), ==, 0);
    /* a full wrapper's ECC_SEC write still sets its SEC status */
    qtest_writel(q, CSI_RX0_AGGR + 0x08, 1);
    qtest_writel(q, CSI_RX0_AGGR + 0x20, 0x1);
    g_assert_cmphex(qtest_readl(q, CSI_RX0_AGGR + 0x40), ==, 0x2);

    /*
     * NAVSS0_VIRT_ALIAS_0..15_VIRTSS_ECCAGGR_CFG (TRM 2.1, sheet 215): the
     * same aggregator
     */
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(q, VIRTSS_ALIAS(n)), ==, 0x66a03a01);
        g_assert_cmphex(qtest_readl(q, VIRTSS_ALIAS(n) + 0x0c), ==, 0x39);
    }
    qtest_writel(q, VIRTSS_ALIAS(0) + 0x80, 0x1);
    g_assert_cmphex(qtest_readl(q, VIRTSS_AGGR + 0x80), ==, 0x1);
    g_assert_cmphex(qtest_readl(q, VIRTSS_ALIAS(15) + 0x80), ==, 0x1);
    qtest_writel(q, VIRTSS_AGGR + 0xc0, 0x1);
    g_assert_cmphex(qtest_readl(q, VIRTSS_ALIAS(7) + 0x80), ==, 0);
    qtest_quit(q);
}

/*
 * DCC0 / DCC9 done into MAIN2MCU_LVL_INTRTR0 inputs 88 / 209 (appendix
 * 002-interrupts-outputs.csv; the router is in the model).
 */
static void test_dcc_router(void)
{
    static const struct { uint64_t base; int in; } c[] = {
        { DCC0, 88 }, { DCC0 + 9 * 0x4000, 209 },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        QTestState *q = start();

        qtest_irq_intercept_in(q, "/machine/soc/main2mcu-lvl-intr");
        g_assert_false(qtest_get_irq(q, c[i].in));
        qtest_writel(q, c[i].base, 0xfa5f);     /* done enabled, one shot */
        qtest_clock_step(q, 20000);
        g_assert_true(qtest_get_irq(q, c[i].in));
        qtest_writel(q, c[i].base + 0x14, 0x2);
        g_assert_false(qtest_get_irq(q, c[i].in));
        qtest_quit(q);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-safety/pbist", test_pbist);
    qtest_add_func("/j784s4-safety/lbist", test_lbist);
    qtest_add_func("/j784s4-safety/dcc", test_dcc);
    qtest_add_func("/j784s4-safety/mcrc", test_mcrc);
    qtest_add_func("/j784s4-safety/mcrc-narrow", test_mcrc_narrow);
    qtest_add_func("/j784s4-safety/mcrc-debug", test_mcrc_debug);
    qtest_add_func("/j784s4-safety/ecc", test_ecc);
    qtest_add_func("/j784s4-safety/reset", test_reset);
    qtest_add_func("/j784s4-safety/pbist-sheet", test_pbist_sheet);
    qtest_add_func("/j784s4-safety/dcc-sheet", test_dcc_sheet);
    qtest_add_func("/j784s4-safety/mcrc-sheet", test_mcrc_sheet);
    qtest_add_func("/j784s4-safety/mcrc-virt-alias", test_mcrc_virt_alias);
    qtest_add_func("/j784s4-safety/mcrc-capture-cpy", test_mcrc_capture_cpy);
    qtest_add_func("/j784s4-safety/mcrc-int-offset-lanes",
                   test_mcrc_int_offset_lanes);
    qtest_add_func("/j784s4-safety/ecc-sheet", test_ecc_sheet);
    qtest_add_func("/j784s4-safety/ecc-endpoints", test_ecc_endpoints);
    qtest_add_func("/j784s4-safety/dcc-router", test_dcc_router);
    return g_test_run();
}
