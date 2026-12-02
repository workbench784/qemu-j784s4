/*
 * QTest: J784S4 GPMC0 (TRM SPRUJ52E 12.3.4, register workbook sheet
 * 127_GPMC0): every register's reset and write mask, the chip-select
 * decode of the data window and its errors (ERRORNOTSUPPADD, overlap,
 * ERRORTIMEOUT on a monitored WAIT pin), the WAIT pins (status, edge
 * detection, interrupt line, GIC INTID 40), nWP, the Hamming ECC
 * (8 and 16 columns, two sizes, the pointer, freeze at 10, TI's 1-bit
 * error rule), the BCH ECC against TI's ELM worked examples (12.3.5.3.2
 * BCH8, 12.3.5.3.3 BCH16 polynomial 0), a BCH8 page encoded, read back
 * with three errors and located by ELM0, BCH_SWDATA in manual mode, the
 * prefetch and write-posting engine (FIFO, COUNTVALUE, TERMINALCOUNT,
 * FIFO event, SYNCHROMODE), the soft reset and the LPSC 8 module reset.
 *
 * Expected BCH and Hamming values were computed offline from TI's
 * definitions (12.3.4.3.11.3): the BCH remainder of the message (bytes
 * in address order, MSB first) times x^(13 t) modulo the generator over
 * GF(2^13), x^13 + x^4 + x^3 + x + 1, which gives TI's 12.3.5.3.2 and
 * 12.3.5.3.3 syndromes for their error addresses; Hamming row and
 * column parities of Figures 12-154 to 12-159.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define GPMC            0x05390000ULL
#define DATA            0x20000000ULL
#define ELM             0x05380000ULL
#define PSC             0x00400000ULL   /* MAIN PSC0 */
#define LPSC_GPMC_ELM   8

#define REVISION        0x000
#define SYSCONFIG       0x010
#define SYSSTATUS       0x014
#define IRQSTATUS       0x018
#define IRQENABLE       0x01c
#define TIMEOUT_CONTROL 0x040
#define ERR_ADDRESS     0x044
#define ERR_TYPE        0x048
#define CONFIG          0x050
#define STATUS          0x054
#define CS_CONFIG(j, n) (0x060 + 0x30 * (j) + 4 * ((n) - 1))   /* n 1-7 */
#define NAND_COMMAND(j) (0x07c + 0x30 * (j))
#define NAND_ADDRESS(j) (0x080 + 0x30 * (j))
#define NAND_DATA(j)    (0x084 + 0x30 * (j))
#define PF_CONFIG1      0x1e0
#define PF_CONFIG2      0x1e4
#define PF_CONTROL      0x1ec
#define PF_STATUS       0x1f0
#define ECC_CONFIG      0x1f4
#define ECC_CONTROL     0x1f8
#define ECC_SIZE_CONFIG 0x1fc
#define ECC_RESULT(j)   (0x200 + 4 * (j))                    /* j 0-8 */
#define BCH_RESULT(k, j) ((k) < 4 ? 0x240 + 0x10 * (j) + 4 * (k) : \
                          0x300 + 0x10 * (j) + 4 * ((k) - 4))
#define BCH_SWDATA      0x2d0

/* ELM0 (sheet 112) */
#define ELM_LOCCFG      0x020
#define ELM_FRAG(i, k)  (0x400 + 0x40 * (i) + 4 * (k))
#define ELM_LOCSTS(i)   (0x800 + 0x100 * (i))
#define ELM_ERRLOC(i, n) (0x880 + 0x100 * (i) + 4 * (n))

#define ECC_BCH         (1u << 16)
#define ECC_T(t)        ((t) == 4 ? 0u : (t) == 8 ? 1u << 12 : 2u << 12)
#define ECC_WRAP(m)     ((m) << 8)
#define ECC_16B         (1u << 7)
#define ECC_SECTORS(n)  (((n) - 1) << 4)
#define ECC_CS(c)       ((c) << 1)
#define ECC_EN          1u
#define ECCCLEAR        (1u << 8)
#define SIZES(s1, s0)   (0xc0300000u | ((s1) << 22) | ((s0) << 12))

#define GICD_ISPENDR(n) (0x01800200ULL + 4 * (n))

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, GPMC + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, GPMC + off, v);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, "/machine/soc/gpmc0", "sysbus-irq");
    return q;
}

static void wait_pin(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, "/machine/soc/gpmc0", "wait", n, level);
}

/* the test page: an LCG, x = (75 x + 74) mod 65537, low byte */
static void page(uint8_t *buf, int n)
{
    uint32_t x = 0x1234;

    for (int i = 0; i < n; i++) {
        x = (x * 75 + 74) % 65537;
        buf[i] = x;
    }
}

/* @n bytes (n % 4 == 0) to GPMC_NAND_DATA_j as 32-bit little-endian */
static void nand_write(QTestState *q, int cs, const uint8_t *b, int n)
{
    for (int i = 0; i < n; i += 4) {
        wr(q, NAND_DATA(cs), ldl_le_p(b + i));
    }
}

/* CS0 as a 16 MB region at 0x20000000, 8-bit NAND */
static void cs0_nand(QTestState *q)
{
    wr(q, CS_CONFIG(0, 7), 0x00000f00);             /* off to configure */
    wr(q, CS_CONFIG(0, 1), 0x00000800);             /* NAND, 8 bit */
    wr(q, CS_CONFIG(0, 7), 0x00000f60);             /* 20h, 16 MB, valid */
}

/* sheet 127: every register's reset */
static void test_reset(void)
{
    static const uint32_t cs_reset[7] = {
        0, 0x00101001, 0x22060514, 0x10057016, 0x010f1111, 0x8f070000,
        0x00000f00,
    };
    QTestState *q = start();

    g_assert_cmphex(rd(q, REVISION), ==, 0x60);
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    g_assert_cmphex(rd(q, IRQENABLE), ==, 0);
    g_assert_cmphex(rd(q, TIMEOUT_CONTROL), ==, 0x1ff0);
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0);
    g_assert_cmphex(rd(q, CONFIG), ==, 0xa00);
    g_assert_cmphex(rd(q, STATUS), ==, 1);
    for (int j = 0; j < 8; j++) {
        for (int n = 1; n <= 7; n++) {
            uint32_t want = (j == 0 && n == 7) ? 0xf40 : cs_reset[n - 1];

            g_assert_cmphex(rd(q, CS_CONFIG(j, n)), ==, want);
        }
        g_assert_cmphex(rd(q, NAND_COMMAND(j)), ==, 0);
        g_assert_cmphex(rd(q, NAND_ADDRESS(j)), ==, 0);
        g_assert_cmphex(rd(q, NAND_DATA(j)), ==, 0);
    }
    g_assert_cmphex(rd(q, PF_CONFIG1), ==, 0x4000);
    g_assert_cmphex(rd(q, PF_CONFIG2), ==, 0);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, PF_STATUS), ==, 0);
    g_assert_cmphex(rd(q, ECC_CONFIG), ==, 0x1030);
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, ECC_SIZE_CONFIG), ==, 0xfffff000);
    for (int j = 0; j < 9; j++) {
        g_assert_cmphex(rd(q, ECC_RESULT(j)), ==, 0);
    }
    for (int j = 0; j < 8; j++) {
        for (int k = 0; k < 7; k++) {
            g_assert_cmphex(rd(q, BCH_RESULT(k, j)), ==, 0);
        }
    }
    g_assert_cmphex(rd(q, BCH_SWDATA), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* sheet 127 field access: R/W bits stick, R and reserved bits do not */
static void test_masks(void)
{
    static const uint32_t cs_mask[7] = {
        0xffef3f13, 0x001f1f8f, 0x771f1fff, 0x1f8fffff, 0x0f1f1f1f,
        0x9f0f0fcf, 0x00000f7f,
    };
    QTestState *q = start();

    wr(q, REVISION, 0xffffffff);
    g_assert_cmphex(rd(q, REVISION), ==, 0x60);
    wr(q, SYSCONFIG, 0xfffffffd);                   /* all but bit 1 */
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0x19);
    wr(q, SYSSTATUS, 0xffffffff);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0);
    wr(q, IRQENABLE, 0xffffffff);
    g_assert_cmphex(rd(q, IRQENABLE), ==, 0xf03);
    wr(q, IRQENABLE, 0);
    wr(q, IRQSTATUS, 0xffffffff);                   /* W1C, nothing set */
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    wr(q, TIMEOUT_CONTROL, 0xffffffff);
    g_assert_cmphex(rd(q, TIMEOUT_CONTROL), ==, 0x1ff1);
    wr(q, ERR_ADDRESS, 0xffffffff);
    wr(q, ERR_TYPE, 0xfffffffe);
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0);
    wr(q, CONFIG, 0xffffffff);
    g_assert_cmphex(rd(q, CONFIG), ==, 0xf13);
    wr(q, STATUS, 0);
    g_assert_cmphex(rd(q, STATUS), ==, 1);
    for (int j = 0; j < 8; j++) {
        for (int n = 1; n <= 7; n++) {
            wr(q, CS_CONFIG(j, n), 0xffffffff);
            g_assert_cmphex(rd(q, CS_CONFIG(j, n)), ==, cs_mask[n - 1]);
            wr(q, CS_CONFIG(j, n), 0);
            g_assert_cmphex(rd(q, CS_CONFIG(j, n)), ==, 0);
        }
    }
    wr(q, PF_CONFIG1, 0xffffffff);
    g_assert_cmphex(rd(q, PF_CONFIG1), ==, 0x7f8f7fbd);    /* bit 1 R0 */
    wr(q, PF_CONFIG1, 0x4000);
    wr(q, PF_CONFIG2, 0xffffffff);
    g_assert_cmphex(rd(q, PF_CONFIG2), ==, 0x3fff);
    wr(q, PF_STATUS, 0xffffffff);
    g_assert_cmphex(rd(q, PF_STATUS), ==, 0);
    wr(q, ECC_CONFIG, 0xfffffffe);                  /* all but ECCENABLE */
    g_assert_cmphex(rd(q, ECC_CONFIG), ==, 0x13ffe);
    wr(q, ECC_CONTROL, 0xffffffff);                 /* ECCCLEAR reads 0 */
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 0xf);
    wr(q, ECC_SIZE_CONFIG, 0);
    g_assert_cmphex(rd(q, ECC_SIZE_CONFIG), ==, 0);
    wr(q, ECC_SIZE_CONFIG, 0xffffffff);
    g_assert_cmphex(rd(q, ECC_SIZE_CONFIG), ==, 0xfffff1ff);
    wr(q, ECC_RESULT(0), 0xffffffff);
    wr(q, BCH_RESULT(0, 0), 0xffffffff);
    wr(q, BCH_RESULT(6, 7), 0xffffffff);
    g_assert_cmphex(rd(q, ECC_RESULT(0)), ==, 0);
    g_assert_cmphex(rd(q, BCH_RESULT(0, 0)), ==, 0);
    g_assert_cmphex(rd(q, BCH_RESULT(6, 7)), ==, 0);
    /* sub-word writes merge into the register */
    qtest_writeb(q, GPMC + CS_CONFIG(2, 3) + 1, 0x05);
    g_assert_cmphex(rd(q, CS_CONFIG(2, 3)), ==, 0x00000500);
    g_assert_cmphex(qtest_readw(q, GPMC + TIMEOUT_CONTROL), ==, 0x1ff1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* 12.3.4.3.7.1 / 12.3.4.3.7.4: decode, ERRORNOTSUPPADD, first error kept */
static void test_decode(void)
{
    QTestState *q = start();

    /* CS0 resets valid at base 0: 0x20000000 is in no chip-select */
    g_assert_cmphex(qtest_readl(q, DATA), ==, 0);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x211);    /* RD, NOTSUPPADD */
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x20000000);
    qtest_writel(q, DATA + 0x100, 1);               /* not logged */
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x20000000);
    wr(q, ERR_TYPE, 0x1);                           /* ERRORVALID W1TC */
    g_assert_cmphex(rd(q, ERR_TYPE) & 1, ==, 0);
    qtest_writel(q, DATA + 0x100, 1);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x111);    /* WR, NOTSUPPADD */
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x20000100);
    wr(q, ERR_TYPE, 0x1);

    /* CS0 at 20h, 16 MB: inside no error, 0x21000000 is outside */
    cs0_nand(q);
    qtest_readl(q, DATA + 0xfffffc);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x110);    /* fields kept, !VALID */
    qtest_readb(q, DATA + 0x1000000);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x211);
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x21000000);
    wr(q, ERR_TYPE, 0x1);

    /* CS1 at 20h, 128 MB (mask 8h): 0x21000000 is CS1's, 0x20000000 both */
    wr(q, CS_CONFIG(1, 7), 0x00000860);
    qtest_readl(q, DATA + 0x1000000);
    g_assert_cmphex(rd(q, ERR_TYPE) & 1, ==, 0);
    qtest_readl(q, DATA + 0x7fffffc);
    g_assert_cmphex(rd(q, ERR_TYPE) & 1, ==, 0);
    qtest_readl(q, DATA + 0x40);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x211);    /* overlap */
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x20000040);
    wr(q, ERR_TYPE, 0x1);
    /* CSVALID off: the region goes */
    wr(q, CS_CONFIG(1, 7), 0x00000820);
    qtest_readl(q, DATA + 0x40);
    qtest_readl(q, DATA + 0x2000000);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x211);
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x22000000);
    g_assert_false(qtest_get_irq(q, 0));            /* no GPMC interrupt */
    qtest_quit(q);
}

/* 12.3.4.3.11.2 / Table 12-230: WAIT pins, edge detection, the line */
static void test_wait(void)
{
    QTestState *q = start();

    wr(q, IRQENABLE, 0xf00);
    /* WAIT0 active low (CONFIG bit 8 = 0): rising is wait to no-wait */
    wait_pin(q, 0, 1);
    g_assert_cmphex(rd(q, STATUS), ==, 0x101);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x100);
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, IRQSTATUS, 0x100);
    g_assert_false(qtest_get_irq(q, 0));
    wait_pin(q, 0, 0);                              /* to wait: nothing */
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    g_assert_cmphex(rd(q, STATUS), ==, 0x1);
    /* WAIT1 active high (reset A00h): falling is the transition */
    wait_pin(q, 1, 1);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    wait_pin(q, 1, 0);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x200);
    /* polarity is programmable: WAIT3 active low now */
    wr(q, CONFIG, 0x200);
    wait_pin(q, 3, 1);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0xa00);
    g_assert_cmphex(rd(q, STATUS), ==, 0x801);
    /* the line is IRQSTATUS & IRQENABLE */
    wr(q, IRQENABLE, 0);
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, IRQENABLE, 0x800);
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, IRQSTATUS, 0xfff);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * The level line at the A72 GIC (appendix interrupt outputs, GPMC0:
 * GIC500SS_SPI_IN_40, INTID 40): GICD_ISPENDR1 bit 8 follows it.
 */
static void test_gic_line(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global ti-j784s4.a72-has-el3=off");

    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(1)) & BIT(8), ==, 0);
    wr(q, IRQENABLE, 0x100);
    wait_pin(q, 0, 1);
    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(1)) & BIT(8), ==, BIT(8));
    wr(q, IRQSTATUS, 0x100);
    g_assert_cmphex(qtest_readl(q, GICD_ISPENDR(1)) & BIT(8), ==, 0);
    qtest_quit(q);
}

/* GPMC_CONFIG WRITEPROTECT drives nWP */
static void test_wp(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(q, "/machine/soc/gpmc0", "wp");
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, CONFIG, 0xa10);
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, CONFIG, 0xa00);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* 12.3.4.3.7.4 ERRORTIMEOUT: a monitored WAIT pin that stays active */
static void test_timeout(void)
{
    QTestState *q = start();

    cs0_nand(q);
    wr(q, CS_CONFIG(0, 7), 0x00000f00);
    wr(q, CS_CONFIG(0, 1), 0x00400000);             /* WAITREADMON, WAIT0 */
    wr(q, CS_CONFIG(0, 7), 0x00000f60);
    /* WAIT0 low = active (active low): no time-out armed, no error */
    qtest_readl(q, DATA);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0);
    wr(q, TIMEOUT_CONTROL, 0x1ff1);
    qtest_readl(q, DATA + 8);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0x205);    /* RD, TIMEOUT */
    g_assert_cmphex(rd(q, ERR_ADDRESS), ==, 0x20000008);
    wr(q, ERR_TYPE, 1);
    qtest_writel(q, DATA, 0);                       /* writes not watched */
    g_assert_cmphex(rd(q, ERR_TYPE) & 1, ==, 0);
    wait_pin(q, 0, 1);                              /* ready */
    qtest_readl(q, DATA);
    g_assert_cmphex(rd(q, ERR_TYPE) & 1, ==, 0);
    qtest_quit(q);
}

/* 12.3.4.3.11.3.1: Hamming code, results, sizes, pointer */
static void test_hamming(void)
{
    QTestState *q = start();
    uint8_t buf[512];
    uint32_t good, bad;

    page(buf, sizeof(buf));
    /* result 1 over 256 bytes (ECCSIZE0 7Fh), result 2 over 24 (ECCSIZE1) */
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, ECC_SIZE_CONFIG, SIZES(11, 127) | 0x2);
    wr(q, ECC_CONFIG, ECC_CS(0) | ECC_EN);
    nand_write(q, 0, buf, 256);
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 2);
    g_assert_cmphex(rd(q, ECC_RESULT(0)), ==, 0x03af0450);
    nand_write(q, 0, buf + 256, 24);
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 3);
    g_assert_cmphex(rd(q, ECC_RESULT(1)), ==, 0x00b0004f);
    /* another chip-select is not counted */
    nand_write(q, 1, buf, 16);
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 3);

    /* 512 bytes; TI's rule: one flipped bit gives o = address, e = ~o */
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    g_assert_cmphex(rd(q, ECC_RESULT(0)), ==, 0);
    g_assert_cmphex(rd(q, ECC_RESULT(1)), ==, 0);
    wr(q, ECC_SIZE_CONFIG, SIZES(255, 255));
    nand_write(q, 0, buf, 512);
    good = rd(q, ECC_RESULT(0));
    g_assert_cmphex(good, ==, 0x02020dfd);
    buf[0x123] ^= 1 << 5;
    nand_write(q, 0, buf, 512);
    bad = rd(q, ECC_RESULT(1));
    g_assert_cmphex((good ^ bad) >> 16, ==, (0x123 << 3) | 5);
    g_assert_cmphex((good ^ bad) & 0xfff, ==, ~((0x123 << 3) | 5) & 0xfff);
    buf[0x123] ^= 1 << 5;

    /* after result 9 the pointer stays at 10 and ECCENABLE clears */
    wr(q, ECC_CONTROL, 9);
    wr(q, ECC_SIZE_CONFIG, SIZES(0, 0));            /* 2 bytes */
    wr(q, NAND_DATA(0), 0x0000f7fc);                /* 4 byte cycles */
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 10);
    g_assert_cmphex(rd(q, ECC_CONFIG) & ECC_EN, ==, 0);
    g_assert_cmphex(rd(q, ECC_RESULT(0)), ==, good);
    /* ECCPOINTER 0 disables the engine */
    wr(q, ECC_CONFIG, ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, 0);
    g_assert_cmphex(rd(q, ECC_CONFIG) & ECC_EN, ==, 0);

    /* 4 bytes through the data window (ECCSIZE0 1) */
    cs0_nand(q);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, ECC_SIZE_CONFIG, SIZES(0, 1));
    wr(q, ECC_CONFIG, ECC_CS(0) | ECC_EN);
    qtest_writew(q, DATA + 0x10, lduw_le_p(buf));
    qtest_writew(q, DATA + 0x12, lduw_le_p(buf + 2));
    g_assert_cmphex(rd(q, ECC_RESULT(0)), ==, 0x001b0004);
    qtest_quit(q);
}

/* 12.3.4.3.11.3.1.6: 16 columns on a 16-bit chip-select */
static void test_hamming16(void)
{
    QTestState *q = start();
    uint8_t buf[512];

    page(buf, sizeof(buf));
    wr(q, CS_CONFIG(1, 1), 0x00001800);             /* NAND, 16 bit */
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, ECC_SIZE_CONFIG, SIZES(255, 127) | 0x1);  /* 512 B = 256 words */
    wr(q, ECC_CONFIG, ECC_16B | ECC_CS(1) | ECC_EN);
    nand_write(q, 1, buf, 512);
    g_assert_cmphex(rd(q, ECC_CONTROL), ==, 2);
    /* the same parities as 8 columns over the little-endian bytes */
    g_assert_cmphex(rd(q, ECC_RESULT(0)), ==, 0x02020dfd);
    qtest_quit(q);
}

/*
 * BCH against TI's ELM worked examples: a 512-byte sector of zeros with
 * errors at bit addresses p (byte 511 - p / 8, bit p % 8) gives the
 * syndrome polynomial TI lists (12.3.5.3.2 BCH8, 12.3.5.3.3 BCH16 0).
 */
static void bch_ti(QTestState *q, int t, const int *p, int np,
                   const uint32_t *want, int words)
{
    uint8_t buf[512] = { 0 };

    for (int i = 0; i < np; i++) {
        buf[511 - p[i] / 8] |= 1 << (p[i] % 8);
    }
    wr(q, ECC_SIZE_CONFIG, SIZES(0, 0));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(t) | ECC_WRAP(1) | ECC_SECTORS(1) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 512);
    for (int k = 0; k < words; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, want[k]);
    }
}

static void test_bch_ti(void)
{
    static const int p8[] = { 0x1af, 0x426, 0x775, 0xd7c };
    static const uint32_t s8[4] = {
        0xfb0d0980, 0xe44f767b, 0x16abe115, 0x0000000a,
    };
    static const int p16[] = { 0x1fe, 0x617, 0x650, 0xa83 };
    static const uint32_t s16[7] = {
        0xe0b718ef, 0xa329aa05, 0x8330b5cc, 0xb0693db2, 0x318e05be,
        0x12addb5a, 0xe8b0,
    };
    QTestState *q = start();

    bch_ti(q, 8, p8, 4, s8, 4);
    g_assert_cmphex(rd(q, BCH_RESULT(4, 0)), ==, 0);
    bch_ti(q, 16, p16, 4, s16, 7);
    qtest_quit(q);
}

/* encoding a page: two sectors, BCH4 / BCH8 / BCH16 remainders */
static void test_bch_encode(void)
{
    static const uint32_t r4[2] = { 0x802644da, 0x00091221 };
    static const uint32_t r8[4] = {
        0xd848f0c4, 0x13ccc304, 0x6b70dbb3, 0x000000fc,
    };
    static const uint32_t r16[7] = {
        0x16a1d46a, 0x0d8468c6, 0xbacc4b7e, 0x3e398501, 0x64a01ad4,
        0xe6d77e99, 0xf87f,
    };
    QTestState *q = start();
    uint8_t buf[512];

    page(buf, sizeof(buf));
    /* Linux's write setup: mode 6, size0 0, size1 20h; two sectors */
    wr(q, ECC_SIZE_CONFIG, SIZES(0x20, 0));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(8) | ECC_WRAP(6) | ECC_SECTORS(2) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 512);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, r8[k]);
        g_assert_cmphex(rd(q, BCH_RESULT(k, 1)), ==, 0);
    }
    nand_write(q, 0, buf, 512);                     /* sector 1, same data */
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 1)), ==, r8[k]);
    }
    /* the spare: size1 nibbles OFF per sector, then the page is done */
    nand_write(q, 0, buf, 32);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, r8[k]);
        g_assert_cmphex(rd(q, BCH_RESULT(k, 1)), ==, r8[k]);
    }
    /* ECCCLEAR clears every result */
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    g_assert_cmphex(rd(q, BCH_RESULT(0, 1)), ==, 0);

    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(4) | ECC_WRAP(6) | ECC_SECTORS(1) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 512);
    g_assert_cmphex(rd(q, BCH_RESULT(0, 0)), ==, r4[0]);
    g_assert_cmphex(rd(q, BCH_RESULT(1, 0)), ==, r4[1]);

    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(16) | ECC_WRAP(6) | ECC_SECTORS(1) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 512);
    for (int k = 0; k < 7; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, r16[k]);
    }
    qtest_quit(q);
}

/*
 * A BCH8 page round trip, as TI's Linux driver does it: encode (mode 6),
 * read the codeword back with three bit errors through mode 1 (13 ECC
 * bytes processed, 1 pad byte not), give the remainder to ELM0 as its
 * syndrome and get the error locations (12.3.5.2.5: bit addresses from
 * the end of the processed stream).
 */
static void test_bch_elm(void)
{
    QTestState *q = start();
    uint8_t buf[528] = { 0 };
    uint32_t r[4];

    page(buf, 512);
    wr(q, ECC_SIZE_CONFIG, SIZES(0x20, 0));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(8) | ECC_WRAP(6) | ECC_SECTORS(1) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 512);
    for (int k = 0; k < 4; k++) {
        r[k] = rd(q, BCH_RESULT(k, 0));
    }
    /* the 13 ECC bytes after the data, highest-order first */
    for (int i = 0; i < 13; i++) {
        int bit = 8 * (12 - i);

        buf[512 + i] = r[bit / 32] >> (bit % 32);
    }

    /* clean read: data + ECC is a codeword, the remainder is 0 */
    wr(q, ECC_SIZE_CONFIG, SIZES(2, 26));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(8) | ECC_WRAP(1) | ECC_SECTORS(1) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 528);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, 0);
    }

    /* three errors: data byte 0 bit 7, byte 100 bit 0, ECC byte 3 bit 2 */
    buf[0] ^= 0x80;
    buf[100] ^= 0x01;
    buf[515] ^= 0x04;
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    nand_write(q, 0, buf, 528);
    g_assert_cmphex(rd(q, BCH_RESULT(0, 0)), ==, 0x01612633);
    g_assert_cmphex(rd(q, BCH_RESULT(3, 0)), ==, 0x21);
    for (int k = 0; k < 4; k++) {
        qtest_writel(q, ELM + ELM_FRAG(0, k), rd(q, BCH_RESULT(k, 0)));
    }
    qtest_writel(q, ELM + ELM_FRAG(0, 4), 0);
    qtest_writel(q, ELM + ELM_FRAG(0, 5), 0);
    /* 525 bytes = 41Ah nibbles, BCH8 */
    qtest_writel(q, ELM + ELM_LOCCFG, (0x41a << 16) | 1);
    qtest_writel(q, ELM + ELM_FRAG(0, 6), 1u << 16);
    g_assert_cmphex(qtest_readl(q, ELM + ELM_LOCSTS(0)), ==, 0x100 | 3);
    g_assert_cmphex(qtest_readl(q, ELM + ELM_ERRLOC(0, 0)), ==, 74);
    g_assert_cmphex(qtest_readl(q, ELM + ELM_ERRLOC(0, 1)), ==, 3392);
    g_assert_cmphex(qtest_readl(q, ELM + ELM_ERRLOC(0, 2)), ==, 4199);
    qtest_quit(q);
}

/* manual mode (0h) through GPMC_BCH_SWDATA: size0 on, size1 skipped */
static void test_bch_swdata(void)
{
    static const uint32_t r100[4] = {
        0xde1f6ae6, 0x5e08aec5, 0xaf509f37, 0x00000019,
    };
    static const uint32_t r5[4] = {
        0x4e14a665, 0xbb07ddf1, 0x72458592, 0x000000c4,
    };
    QTestState *q = start();
    uint8_t buf[100];

    page(buf, sizeof(buf));
    /* 100 bytes as 50 16-bit words, 200 nibbles on */
    wr(q, ECC_SIZE_CONFIG, SIZES(0, 200));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(8) | ECC_WRAP(0) | ECC_16B | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    for (int i = 0; i < 100; i += 2) {
        wr(q, BCH_SWDATA, 0xffff0000 | lduw_le_p(buf + i));
    }
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, r100[k]);
    }
    wr(q, BCH_SWDATA, 0x5a5a);                      /* sequence done */
    g_assert_cmphex(rd(q, BCH_RESULT(0, 0)), ==, r100[0]);

    /*
     * TI's 12.3.4.3.11.3.2.2.3.1 example: 5 nibbles on, 3 off, two 16-bit
     * accesses; nibbles in byte address order, high nibble first:
     * 3, 4, 1, 2, C on; D, A, B off
     */
    wr(q, ECC_SIZE_CONFIG, SIZES(3, 5));
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, BCH_SWDATA, 0x1234);
    wr(q, BCH_SWDATA, 0xabcd);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, r5[k]);
    }
    /* a disabled engine takes nothing */
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(8) | ECC_16B);
    wr(q, BCH_SWDATA, 0x1234);
    g_assert_cmphex(rd(q, BCH_RESULT(0, 0)), ==, 0);

    /* 8-bit data: bits 15:8 are not taken; BCH4, 4 nibbles */
    wr(q, ECC_SIZE_CONFIG, SIZES(0, 4));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(4) | ECC_WRAP(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, BCH_SWDATA, 0x775a);
    wr(q, BCH_SWDATA, 0x88c3);
    g_assert_cmphex(rd(q, BCH_RESULT(0, 0)), ==, 0x1383a6f0);
    g_assert_cmphex(rd(q, BCH_RESULT(1, 0)), ==, 0x00071581);
    qtest_quit(q);
}

/* 12.3.4.3.11.4.2/3: prefetch, FIFO, COUNTVALUE, TERMINALCOUNT, events */
static void test_prefetch(void)
{
    QTestState *q = start();

    cs0_nand(q);
    wr(q, PF_CONFIG2, 100);
    wr(q, PF_CONFIG1, (32 << 8) | 0x80);            /* CS0, 32 B, enabled */
    wr(q, IRQSTATUS, 0x3);
    wr(q, PF_CONTROL, 1);
    wr(q, IRQENABLE, 0x3);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 1);
    g_assert_cmphex(rd(q, PF_STATUS), ==, (64u << 24) | 0x10000 | 36);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x1);
    g_assert_true(qtest_get_irq(q, 0));
    /* configuration is locked while running */
    wr(q, PF_CONFIG2, 7);
    g_assert_cmphex(rd(q, PF_CONFIG2), ==, 100);
    /* level: still 64 bytes, a W1C does not clear it */
    wr(q, IRQSTATUS, 0x1);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x1);
    for (int i = 0; i < 8; i++) {
        qtest_readl(q, DATA + 4 * i);               /* any CS0 address */
    }
    g_assert_cmphex(rd(q, PF_STATUS), ==, (64u << 24) | 0x10000 | 4);
    for (int i = 0; i < 8; i++) {
        qtest_readl(q, DATA + 0x800);
    }
    /* the last 4 fetched: COUNTVALUE 0, engine stopped, TERMINALCOUNT */
    g_assert_cmphex(rd(q, PF_STATUS), ==, (36u << 24) | 0x10000);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x3);
    for (int i = 0; i < 9; i++) {
        qtest_readl(q, DATA);
    }
    g_assert_cmphex(rd(q, PF_STATUS), ==, 0);
    wr(q, IRQSTATUS, 0x3);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    /* empty: reads give the last byte again, nothing is logged */
    qtest_readb(q, DATA);
    g_assert_cmphex(rd(q, ERR_TYPE), ==, 0);
    /* NAND_DATA_0 still reaches the device past the FIFO */
    rd(q, NAND_DATA(0));
    g_assert_cmphex(rd(q, PF_STATUS), ==, 0);

    /* SYNCHROMODE: started, waits for WAIT0's no-wait edge */
    wr(q, PF_CONFIG1, (32 << 8) | 0x80 | 0x08);
    wr(q, PF_CONFIG2, 16);
    wr(q, PF_CONTROL, 1);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 1);
    g_assert_cmphex(rd(q, PF_STATUS), ==, 16);
    wait_pin(q, 0, 1);
    g_assert_cmphex(rd(q, PF_STATUS), ==, 16u << 24);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x102);
    /* STARTENGINE needs ENABLEENGINE */
    wr(q, PF_CONFIG1, 0);
    wr(q, PF_CONTROL, 1);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 0);
    qtest_quit(q);
}

/* 12.3.4.3.11.4.4/5: write posting, with the BCH engine on the way */
static void test_posting(void)
{
    static const uint32_t r8[4] = {
        0xd848f0c4, 0x13ccc304, 0x6b70dbb3, 0x000000fc,
    };
    QTestState *q = start();
    uint8_t buf[512];

    page(buf, sizeof(buf));
    cs0_nand(q);
    wr(q, ECC_SIZE_CONFIG, SIZES(0x20, 0));
    wr(q, ECC_CONFIG, ECC_BCH | ECC_T(8) | ECC_WRAP(6) | ECC_SECTORS(1) |
       ECC_CS(0) | ECC_EN);
    wr(q, ECC_CONTROL, ECCCLEAR | 1);
    wr(q, PF_CONFIG2, 512);
    wr(q, PF_CONFIG1, (64 << 8) | 0x80 | 0x1);      /* posting, 64 B */
    wr(q, PF_CONTROL, 1);
    g_assert_cmphex(rd(q, PF_STATUS), ==, (64u << 24) | 0x10000 | 512);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x1);     /* 64 free places */
    for (int i = 0; i < 508; i += 4) {
        qtest_writel(q, DATA + 0x40, ldl_le_p(buf + i));
    }
    g_assert_cmphex(rd(q, PF_STATUS), ==, (64u << 24) | 0x10000 | 4);
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 1);
    qtest_writel(q, DATA + 0x40, ldl_le_p(buf + 508));
    g_assert_cmphex(rd(q, PF_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, PF_STATUS) & 0x3fff, ==, 0);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0x3);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(rd(q, BCH_RESULT(k, 0)), ==, r8[k]);
    }
    /* the engine stopped: the FIFO takes bytes, nothing drains them */
    wr(q, IRQSTATUS, 0x3);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    qtest_writel(q, DATA, 0x12345678);
    g_assert_cmphex(rd(q, PF_STATUS) >> 24, ==, 60);
    qtest_quit(q);
}

/* GPMC_SYSCONFIG bit 1 resets the module; RESETDONE then reads 1 */
static void test_softreset(void)
{
    QTestState *q = start();

    wr(q, SYSCONFIG, 0x19);
    wr(q, CS_CONFIG(3, 7), 0x00000f7f);
    wr(q, IRQENABLE, 0x100);
    wait_pin(q, 0, 1);
    g_assert_true(qtest_get_irq(q, 0));
    wr(q, SYSCONFIG, 0x2);
    g_assert_cmphex(rd(q, SYSCONFIG), ==, 0);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 1);
    g_assert_cmphex(rd(q, CS_CONFIG(3, 7)), ==, 0xf00);
    g_assert_cmphex(rd(q, CS_CONFIG(0, 7)), ==, 0xf40);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, STATUS), ==, 0x101);      /* the pin stays */
    qtest_quit(q);
}

static void psc_go(QTestState *q, unsigned lpsc, unsigned state)
{
    uint32_t v = qtest_readl(q, PSC + 0xa00 + 4 * lpsc);

    qtest_writel(q, PSC + 0xa00 + 4 * lpsc, (v & ~0x1f) | state);
    qtest_writel(q, PSC + 0x120, 1);                /* PTCMD: domain 0 */
    g_assert_cmphex(qtest_readl(q, PSC + 0x800 + 4 * lpsc) & 0x1f, ==,
                    state);
}

/* LPSC 8 (GPMC0 and ELM0) in SwRstDisable resets the module */
static void test_module_reset(void)
{
    QTestState *q = start();

    psc_go(q, LPSC_GPMC_ELM, 3);
    wr(q, CS_CONFIG(5, 2), 0x1f1f8f);
    wr(q, IRQENABLE, 0x100);
    wait_pin(q, 0, 1);
    g_assert_true(qtest_get_irq(q, 0));
    psc_go(q, LPSC_GPMC_ELM, 2);                    /* disable keeps */
    g_assert_cmphex(rd(q, CS_CONFIG(5, 2)), ==, 0x1f1f8f);
    psc_go(q, LPSC_GPMC_ELM, 0);
    psc_go(q, LPSC_GPMC_ELM, 3);
    g_assert_cmphex(rd(q, CS_CONFIG(5, 2)), ==, 0x00101001);
    g_assert_cmphex(rd(q, IRQSTATUS), ==, 0);
    g_assert_cmphex(rd(q, SYSSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/gpmc/reset", test_reset);
    qtest_add_func("/j784s4/gpmc/masks", test_masks);
    qtest_add_func("/j784s4/gpmc/decode", test_decode);
    qtest_add_func("/j784s4/gpmc/wait", test_wait);
    qtest_add_func("/j784s4/gpmc/gic-line", test_gic_line);
    qtest_add_func("/j784s4/gpmc/wp", test_wp);
    qtest_add_func("/j784s4/gpmc/timeout", test_timeout);
    qtest_add_func("/j784s4/gpmc/hamming", test_hamming);
    qtest_add_func("/j784s4/gpmc/hamming16", test_hamming16);
    qtest_add_func("/j784s4/gpmc/bch-ti", test_bch_ti);
    qtest_add_func("/j784s4/gpmc/bch-encode", test_bch_encode);
    qtest_add_func("/j784s4/gpmc/bch-elm", test_bch_elm);
    qtest_add_func("/j784s4/gpmc/bch-swdata", test_bch_swdata);
    qtest_add_func("/j784s4/gpmc/prefetch", test_prefetch);
    qtest_add_func("/j784s4/gpmc/posting", test_posting);
    qtest_add_func("/j784s4/gpmc/softreset", test_softreset);
    qtest_add_func("/j784s4/gpmc/module-reset", test_module_reset);
    return g_test_run();
}
