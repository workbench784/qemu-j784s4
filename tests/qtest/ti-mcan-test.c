/*
 * QTests for the J784S4 MCAN (ti-mcanss + m_can) on the j784s4-evm machine
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_mcan0 and main_mcan1 share one can-bus; main_mcan2 has none. The
 * message RAM layout is TI's dtb bosch,mram-cfg <0 128 64 64 64 64 32 32>
 * as TI Linux's m_can_chip_config() programs it.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/*
 * Instance n: main_mcan0-17, then mcu_mcan0/1 (18, 19). Addresses and
 * int0 INTIDs from TI's k3-j784s4-j742s2-{main,mcu-wakeup}-common.dtsi
 * (int1 = int0 + 1, the timestamp rollover + 2 from TI's appendix).
 */
static uint64_t SS(int n)
{
    return n < 14 ? 0x02700000ULL + n * 0x10000 :
           n < 18 ? 0x02680000ULL + (n - 14) * 0x10000 :
                    0x40520000ULL + (n - 18) * 0x40000;
}

static uint64_t CORE(int n)
{
    return SS(n) + (n < 18 ? 0x1000 : 0x8000);
}

static uint64_t MRAM(int n)
{
    return n < 18 ? SS(n) + 0x8000 : SS(n) - 0x20000;
}

static int INT0_SPI(int n)
{
    return (n < 8 ? 156 + 3 * n : n < 16 ? 608 + 3 * (n - 8) :
            n < 18 ? 816 + 3 * (n - 16) : 864 + 3 * (n - 18)) - 32;
}

#define CCCR    0x18
#define DBTP    0x0c
#define NBTP    0x1c
#define TEST    0x10
#define PSR     0x44
#define IR      0x50
#define IE      0x54
#define ILS     0x58
#define ILE     0x5c
#define GFC     0x80
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF0A   0xa8
#define RXBC    0xac
#define RXF1C   0xb0
#define RXF1S   0xb4
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBCR   0xd4
#define TXBTO   0xd8
#define TXBCF   0xdc
#define TXBTIE  0xe0
#define TXBCIE  0xe4
#define TXEFC   0xf0
#define TXEFS   0xf4

#define INIT    0x1
#define CCE     0x2
#define ASM     0x4
#define MON     0x20
#define TESTEN  0x80
#define FDOE    0x100
#define BRSE    0x200
#define NISO    0x8000

#define SIDF_OFF 0x0000
#define XIDF_OFF 0x0200
#define RXF0_OFF 0x0400
#define RXF1_OFF 0x1600
#define RXB_OFF  0x2800
#define TXE_OFF  0x3a00
#define TXB_OFF  0x3b00
#define ELEM     72

static QTestState *start_opts(const char *extra)
{
    QTestState *qts = qtest_initf("-object can-bus,id=canbus "
                                  "-machine j784s4-evm,"
                                  "mcan-main0-bus=canbus,"
                                  "mcan-main1-bus=canbus "
                                  "-global m_can.timing=instant %s", extra);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static QTestState *start(void)
{
    return start_opts("");
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

static uint32_t ram(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, MRAM(n) + off);
}

/* Linux-like setup; cccr_run is CCCR once INIT is cleared. */
static void config(QTestState *q, int n, uint32_t cccr_run)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, CCCR, INIT | CCE | (cccr_run & ~(INIT | CCE)));
    wr(q, n, SIDFC, SIDF_OFF);
    wr(q, n, XIDFC, XIDF_OFF);
    wr(q, n, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, n, RXF1C, RXF1_OFF | 64 << 16);
    wr(q, n, RXBC, RXB_OFF);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXEFC, TXE_OFF | 32 << 16);
    wr(q, n, TXBC, TXB_OFF | 32 << 24);
    wr(q, n, TXESC, 7);
    wr(q, n, IE, 0x3fffffff);
    wr(q, n, ILE, 1);
    wr(q, n, TXBTIE, 0xffffffff);
}

static void run(QTestState *q, int n, uint32_t cccr_run)
{
    wr(q, n, CCCR, cccr_run & ~(INIT | CCE));
}

/* Queue one frame in the TX FIFO; returns the buffer used. */
static int tx(QTestState *q, int n, uint32_t t0, uint32_t t1,
                const uint8_t *data, int len)
{
    int put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, t0);
    qtest_writel(q, a + 4, t1);
    for (int i = 0; i < len; i += 4) {
        uint32_t w = 0;

        for (int b = 0; b < 4 && i + b < len; b++) {
            w |= (uint32_t)data[i + b] << (8 * b);
        }
        qtest_writel(q, a + 8 + i, w);
    }
    wr(q, n, TXBAR, 1u << put);
    return put;
}

static void test_reset(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, SS(0)), ==, 0x68e05101);
    g_assert_cmphex(qtest_readl(q, SS(0) + 4), ==, 0x8);
    g_assert_cmphex(qtest_readl(q, SS(0) + 8), ==, 0x6);
    g_assert_cmphex(rd(q, 0, 0x0), ==, 0x32380608);
    g_assert_cmphex(rd(q, 0, 0x4), ==, 0x87654321);
    g_assert_cmphex(rd(q, 0, 0xc), ==, 0xa33);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT);
    g_assert_cmphex(rd(q, 0, NBTP), ==, 0x06000a03);
    g_assert_cmphex(rd(q, 0, 0x28), ==, 0xffff0000);
    g_assert_cmphex(rd(q, 0, 0x2c), ==, 0xffff);
    g_assert_cmphex(rd(q, 0, PSR), ==, 0x707);
    g_assert_cmphex(rd(q, 0, 0x90), ==, 0x1fffffff);
    g_assert_cmphex(rd(q, 0, IR), ==, 0);
    /* MCU_MCAN0: wrapper 0x40520000, core 0x40528000 */
    g_assert_cmphex(qtest_readl(q, 0x40520000), ==, 0x68e05101);
    g_assert_cmphex(qtest_readl(q, 0x40528000), ==, 0x32380608);
    g_assert_cmphex(qtest_readl(q, 0x40528004), ==, 0x87654321);
    /* MAIN_MCAN17 and MCU_MCAN1 */
    g_assert_cmphex(qtest_readl(q, 0x026b1000), ==, 0x32380608);
    g_assert_cmphex(qtest_readl(q, 0x40568000), ==, 0x32380608);
    /* message RAM, ECC aggregator */
    qtest_writel(q, 0x40500000 + 0x43fc, 0xa5a5a5a5);
    g_assert_cmphex(qtest_readl(q, 0x40500000 + 0x43fc), ==, 0xa5a5a5a5);
    g_assert_cmphex(qtest_readl(q, 0x02a78000), ==, 0x66a03a01);
    g_assert_cmphex(qtest_readl(q, 0x02a7800c), ==, 2);
    qtest_quit(q);
}

static void test_init_cce(void)
{
    QTestState *q = start();

    /* protected while CCE = 0 */
    wr(q, 0, NBTP, 0x12345678);
    g_assert_cmphex(rd(q, 0, NBTP), ==, 0x06000a03);
    wr(q, 0, CCCR, INIT | CCE);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT | CCE);
    wr(q, 0, NBTP, 0x02000f05);
    g_assert_cmphex(rd(q, 0, NBTP), ==, 0x02000f05);
    /* Linux m_can_niso_supported() */
    wr(q, 0, CCCR, INIT | CCE | NISO);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT | CCE | NISO);
    wr(q, 0, CCCR, INIT | CCE);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT | CCE);
    /* clearing INIT clears CCE; then FDOE can't be set */
    wr(q, 0, CCCR, CCE);
    g_assert_cmphex(rd(q, 0, CCCR), ==, 0);
    g_assert_cmphex((rd(q, 0, PSR) >> 3) & 3, ==, 1);
    wr(q, 0, CCCR, FDOE);
    g_assert_cmphex(rd(q, 0, CCCR), ==, 0);
    /* CCE can't be set together with INIT from INIT = 0 */
    wr(q, 0, CCCR, INIT | CCE);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT);
    /* ASM: set only in config mode, cleared at any time (Bosch 3.2.x) */
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, CCCR, INIT | CCE | ASM);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT | CCE | ASM);
    wr(q, 0, CCCR, ASM);
    g_assert_cmphex(rd(q, 0, CCCR), ==, ASM);
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, CCCR), ==, 0);
    wr(q, 0, CCCR, ASM);
    g_assert_cmphex(rd(q, 0, CCCR), ==, 0);
    /* UTSU (10), WMM (11): M_CAN 3.3 only, reserved here */
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, CCCR, INIT | CCE | 0xc00);
    g_assert_cmphex(rd(q, 0, CCCR), ==, INIT | CCE);
    /* TX queue mode: TFFL and TFGI read 0, TFQPI the free buffer */
    wr(q, 0, TXBC, TXB_OFF | 32 << 24 | 1u << 30);
    g_assert_cmphex(rd(q, 0, TXFQS), ==, 0);
    wr(q, 0, TXBC, TXB_OFF | 4 << 16 | 28 << 24 | 1u << 30);
    g_assert_cmphex(rd(q, 0, TXFQS), ==, 4 << 16);
    qtest_quit(q);
}

static void test_classic(void)
{
    QTestState *q = start();
    static const uint8_t d[4] = { 0xde, 0xad, 0xbe, 0xef };
    int put;

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE);
    g_assert_false(qtest_get_irq(q, INT0_SPI(1)));

    put = tx(q, 0, 0x123 << 18, 0x5au << 24 | 1 << 23 | 4 << 16, d, 4);
    g_assert_cmpint(put, ==, 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, TXFQS) & 0x3f, ==, 32);
    g_assert_cmphex((rd(q, 0, TXFQS) >> 16) & 0x1f, ==, 1);
    g_assert_cmphex(rd(q, 0, IR) & 0x1200, ==, 0x1200);  /* TC, TEFN */
    g_assert_cmphex(rd(q, 0, TXEFS) & 0x3f, ==, 1);
    g_assert_cmphex(ram(q, 0, TXE_OFF), ==, 0x123 << 18);
    g_assert_cmphex(ram(q, 0, TXE_OFF + 4) & 0xffff0000, ==,
                    0x5au << 24 | 1 << 22 | 4 << 16);

    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, 0x123 << 18);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 4) & 0xffff0000, ==,
                    1u << 31 | 4 << 16);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 8), ==, 0xefbeadde);
    g_assert_cmphex(rd(q, 1, IR) & 1, ==, 1);
    g_assert_true(qtest_get_irq(q, INT0_SPI(1)));
    wr(q, 1, RXF0A, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex((rd(q, 1, RXF0S) >> 8) & 0x3f, ==, 1);
    wr(q, 1, IR, 0xffffffff);
    g_assert_false(qtest_get_irq(q, INT0_SPI(1)));

    /* extended and remote frames */
    tx(q, 0, 1u << 30 | 0x12345678, 8 << 16, d, 4);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + ELEM), ==, 1u << 30 | 0x12345678);
    tx(q, 0, 1u << 29 | 0x7ff << 18, 2 << 16, NULL, 0);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 2 * ELEM), ==,
                    1u << 29 | 0x7ff << 18);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    qtest_quit(q);
}

static void test_fd(void)
{
    QTestState *q = start();
    uint8_t d[64];

    for (int i = 0; i < 64; i++) {
        d[i] = i * 3 + 1;
    }
    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE);
    tx(q, 0, 0x55 << 18, 1 << 21 | 1 << 20 | 15 << 16, d, 64);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 4) & 0xffff0000, ==,
                    1u << 31 | 1 << 21 | 1 << 20 | 15 << 16);
    for (int i = 0; i < 64; i += 4) {
        g_assert_cmphex(ram(q, 1, RXF0_OFF + 8 + i), ==,
                        d[i] | d[i + 1] << 8 | d[i + 2] << 16 |
                        (uint32_t)d[i + 3] << 24);
    }
    /*
     * a classic receiver (FDOE = 0) answers an FD frame with an error
     * frame (TRM 12.4.4.3.3.3): not stored, not sent, the request pending
     */
    config(q, 1, 0);
    run(q, 1, 0);
    tx(q, 0, 0x56 << 18, 1 << 21 | 9 << 16, d, 12);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO) & 2, ==, 0);
    g_assert_cmphex(rd(q, 0, TXBRP) & 2, ==, 2);
    g_assert_cmphex(rd(q, 0, 0x40) & 0xff, ==, 8);   /* ECR.TEC */
    qtest_quit(q);
}

static void test_filters(void)
{
    QTestState *q = start();
    static const uint8_t d[1] = { 0x11 };

    config(q, 0, 0);
    config(q, 1, 0);
    /* std 0: classic 0x100/0x700 -> FIFO1; std 1: dual 0x200/0x201 reject */
    qtest_writel(q, MRAM(1) + SIDF_OFF, 2u << 30 | 2 << 27 | 0x100 << 16 |
                 0x700);
    qtest_writel(q, MRAM(1) + SIDF_OFF + 4, 1u << 30 | 3 << 27 |
                 0x200 << 16 | 0x201);
    /* std 2: dedicated RX buffer 5 for 0x7 */
    qtest_writel(q, MRAM(1) + SIDF_OFF + 8, 7u << 27 | 0x7 << 16 | 5);
    wr(q, 1, SIDFC, SIDF_OFF | 3 << 16);
    /* ext 0: classic 0x12345678 exact -> FIFO0 */
    qtest_writel(q, MRAM(1) + XIDF_OFF, 1u << 29 | 0x12345678);
    qtest_writel(q, MRAM(1) + XIDF_OFF + 4, 2u << 30 | 0x1fffffff);
    wr(q, 1, XIDFC, XIDF_OFF | 1 << 16);
    wr(q, 1, GFC, 2 << 4 | 2 << 2);     /* reject non-matching */
    run(q, 0, 0);
    run(q, 1, 0);

    tx(q, 0, 0x123 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 1, RXF1S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF1_OFF + 4) & 0xff000000, ==, 0);
    tx(q, 0, 0x201 << 18, 1 << 16, d, 1);
    tx(q, 0, 0x300 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 1, RXF1S) & 0x7f, ==, 1);
    tx(q, 0, 1u << 30 | 0x12345678, 1 << 16, d, 1);
    tx(q, 0, 1u << 30 | 0x12345679, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 4) & 0xff000000, ==, 0);
    tx(q, 0, 0x7 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 1, 0x98), ==, 1 << 5);   /* NDAT1 */
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM), ==, 0x7 << 18);
    g_assert_cmphex(rd(q, 1, IR) & (1 << 19), ==, 1 << 19);
    qtest_quit(q);
}

static void test_fifo_full(void)
{
    QTestState *q = start();
    static const uint8_t d[1] = { 0x22 };

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, RXF0C, RXF0_OFF | 2 << 16);
    run(q, 0, 0);
    run(q, 1, 0);
    for (int i = 0; i < 3; i++) {
        tx(q, 0, (0x10 + i) << 18, 1 << 16, d, 1);
    }
    g_assert_cmphex(rd(q, 1, RXF0S), ==, 1 << 25 | 1 << 24 | 2);
    g_assert_cmphex(rd(q, 1, IR) & 0xf, ==, 0xd);  /* RF0N, RF0F, RF0L */
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, 0x10 << 18);

    /* overwrite mode: the third frame replaces the oldest */
    config(q, 1, 0);
    wr(q, 1, RXF0C, 1u << 31 | RXF0_OFF | 2 << 16);
    run(q, 1, 0);
    for (int i = 0; i < 3; i++) {
        tx(q, 0, (0x20 + i) << 18, 1 << 16, d, 1);
    }
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x3f3f7f, ==, 0x010102);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, 0x22 << 18);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + ELEM), ==, 0x21 << 18);
    qtest_quit(q);
}

static void test_cancel(void)
{
    QTestState *q = start();
    static const uint8_t d[1] = { 0x33 };
    int put;

    config(q, 0, 0);
    config(q, 1, 0);
    run(q, 1, 0);
    wr(q, 0, CCCR, INIT);       /* INIT, CCE = 0: TXBAR/TXBCR writable */
    wr(q, 0, TXBCIE, 0xffffffff);
    put = tx(q, 0, 0x44 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << put);
    g_assert_cmphex(rd(q, 0, TXFQS) & 0x3f, ==, 31);
    wr(q, 0, TXBCR, 1u << put);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 1u << put);
    g_assert_cmphex(rd(q, 0, IR) & (1 << 10), ==, 1 << 10);
    run(q, 0, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    /* a pending frame goes out when INIT clears */
    wr(q, 0, CCCR, INIT);
    tx(q, 0, 0x45 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    run(q, 0, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, 0x45 << 18);
    qtest_quit(q);
}

static void test_loopback(void)
{
    QTestState *q = start();
    static const uint8_t d[2] = { 0x12, 0x34 };

    /* main_mcan2 has no bus: internal loopback (TEST | MON, LBCK) */
    config(q, 2, TESTEN | MON);
    wr(q, 2, TEST, 0x10);
    g_assert_cmphex(rd(q, 2, TEST), ==, 0x90);
    run(q, 2, TESTEN | MON);
    tx(q, 2, 0x66 << 18, 2 << 16, d, 2);
    g_assert_cmphex(rd(q, 2, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 2, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 2, RXF0_OFF), ==, 0x66 << 18);
    g_assert_cmphex(ram(q, 2, RXF0_OFF + 8), ==, 0x3412);
    qtest_quit(q);
}

static void test_ext_ts(void)
{
    QTestState *q = start();
    int spi = INT0_SPI(0) + 2;

    qtest_writel(q, SS(0) + 0x18, 1);           /* IE */
    qtest_writel(q, SS(0) + 0x24, 0);           /* prescaler 1 */
    qtest_writel(q, SS(0) + 4, 0x48);           /* EXT_TS_CNTR_EN */
    /* 65536 ICLK cycles at 125 MHz = 524288 ns */
    qtest_clock_step(q, 524000);
    g_assert_false(qtest_get_irq(q, spi));
    qtest_clock_step(q, 1000);
    g_assert_true(qtest_get_irq(q, spi));
    g_assert_cmphex(qtest_readl(q, SS(0) + 0x10), ==, 1);
    g_assert_cmphex(qtest_readl(q, SS(0) + 0x1c), ==, 1);
    g_assert_cmphex(qtest_readl(q, SS(0) + 0x28), ==, 1);
    qtest_writel(q, SS(0) + 0x0c, 1);           /* ICS */
    g_assert_false(qtest_get_irq(q, spi));
    g_assert_cmphex(qtest_readl(q, SS(0) + 0x28), ==, 0);
    /* core timestamp from the wrapper with TSCC.TSS = 2 */
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, 0x20, 2);
    /*
     * 525000 ns at 125 MHz since EXT_TS_CNTR_EN: 65625 ticks, one
     * rollover, so the 16-bit counter reads 89; 800 ns more is 100 ticks.
     */
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 89);
    qtest_clock_step(q, 800);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 189);
    /* TSS = 0: the counter reads 0 */
    wr(q, 0, 0x20, 0);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 0);
    /* TSS = 2 with the wrapper's counter disabled: 0 */
    wr(q, 0, 0x20, 2);
    qtest_writel(q, SS(0) + 4, 0x08);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 0);
    /*
     * Rate ICLK / PRESCALER, 0 as 1 (workbook sheet 155): with 2, 800 ns
     * (100 ICLK cycles) are 50 ticks; with 1, 100 ticks as with 0.
     */
    qtest_writel(q, SS(0) + 0x24, 2);
    qtest_writel(q, SS(0) + 4, 0x48);
    qtest_clock_step(q, 800);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 50);
    qtest_writel(q, SS(0) + 4, 0x08);
    qtest_writel(q, SS(0) + 0x24, 1);
    qtest_writel(q, SS(0) + 4, 0x48);
    qtest_clock_step(q, 800);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 100);
    /*
     * A prescaler write while counting keeps the count (TRM 12.4.4.3.4.1:
     * "While enabled the counter keeps incrementing"): 2 from here on,
     * 800 ns more are 50 ticks.
     */
    qtest_writel(q, SS(0) + 0x24, 2);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 100);
    qtest_clock_step(q, 800);
    g_assert_cmpuint(rd(q, 0, 0x24), ==, 150);
    qtest_quit(q);
}

/*
 * Bus Monitoring Mode (MON, no loopback): TXBRP is held in reset (TRM
 * SPRUJ52E 12.4.4.3.3.6), so a TXBAR write leaves nothing pending and
 * nothing reaches the bus.
 */
static void test_bus_monitoring(void)
{
    QTestState *q = start();
    static const uint8_t d[1] = { 0x5a };

    config(q, 0, MON);
    config(q, 1, 0);
    run(q, 1, 0);
    run(q, 0, MON);
    g_assert_cmphex(rd(q, 0, CCCR) & MON, ==, MON);
    tx(q, 0, 0x47 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    /* MON cleared (allowed at any time): the node transmits again */
    wr(q, 0, CCCR, 0);
    tx(q, 0, 0x48 << 18, 1 << 16, d, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, 0x48 << 18);
    qtest_quit(q);
}

/*
 * timing=bitrate: TI Linux's 500 kbit/s and 5 Mbit/s at 80 MHz (NBTP
 * NTSEG1 138, NTSEG2 19: 2000 ns a bit; DBTP DTSEG1 10, DTSEG2 3: 200 ns).
 * A classic standard frame with 4 bytes is 79 bits + 8 stuff bits =
 * 174 us; an FD standard frame with BRS and 64 bytes is 46 nominal and
 * 605 data bits = 213 us. The second of two queued frames goes out when
 * the first one's bus time is over, not before. bitrate is the
 * default; the other tests ask for timing=instant.
 */
static void test_bitrate(void)
{
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,"
                               "mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus");
    static uint8_t d[64];

    for (int n = 0; n < 2; n++) {
        config(q, n, FDOE | BRSE);
        wr(q, n, NBTP, 138 << 8 | 19);
        wr(q, n, DBTP, 10 << 8 | 3 << 4);
        run(q, n, FDOE | BRSE);
    }
    tx(q, 0, 0x123 << 18, 4 << 16, d, 4);
    tx(q, 0, 0x124 << 18, 4 << 16, d, 4);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 2);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    qtest_clock_step(q, 174000 - 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 2);

    /* bus free 174 us after the second frame: FD frames from then on */
    qtest_clock_step(q, 174000);
    tx(q, 0, 0x125 << 18, 1u << 21 | 1 << 20 | 15 << 16, d, 64);
    tx(q, 0, 0x126 << 18, 1u << 21 | 1 << 20 | 15 << 16, d, 64);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 3);
    qtest_clock_step(q, 213000 - 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 3);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 4);
    qtest_quit(q);
}

/*
 * Every instance's int0 and int1 reach the GIC at its INTID: a frame
 * sent with no bus (success) sets IR.TC; ILS 0 -> int0, ILS all -> int1.
 */
static void test_irq_lines(void)
{
    /*
     * each instance sends alone (18 of them on no bus at all): force-ack,
     * else the frame ends in an ACK error and IR.TC never comes
     */
    QTestState *q = start_opts("-global m_can.force-ack=on");

    for (int n = 0; n < 20; n++) {
        int spi = INT0_SPI(n);

        g_test_message("instance %d: SPI %d/%d", n, spi, spi + 1);
        g_assert_false(qtest_get_irq(q, spi));
        g_assert_false(qtest_get_irq(q, spi + 1));
        config(q, n, 0);
        wr(q, n, ILE, 3);
        run(q, n, 0);
        tx(q, n, 0x100 << 18, 1 << 16, NULL, 0);
        g_assert_cmphex(rd(q, n, IR) & 0x200, ==, 0x200);
        g_assert_true(qtest_get_irq(q, spi));
        g_assert_false(qtest_get_irq(q, spi + 1));
        wr(q, n, ILS, 0xffffffff);
        g_assert_false(qtest_get_irq(q, spi));
        g_assert_true(qtest_get_irq(q, spi + 1));
        wr(q, n, IR, 0xffffffff);
        g_assert_false(qtest_get_irq(q, spi + 1));
    }
    qtest_quit(q);
}

/*
 * No acknowledge: main_mcan0 alone on the bus (main_mcan1 in INIT) gets
 * no ack: ACK error, TEC + 8 (j784s4-mcan-func-test /ack-errors follows
 * it to error passive), the frame stays pending and is sent
 * again a frame time (174 us here) later, by itself; once main_mcan1
 * runs, the next retry goes through.
 */
static void test_no_ack_retry(void)
{
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,"
                               "mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus");
    static uint8_t d[4];

    for (int n = 0; n < 2; n++) {
        config(q, n, 0);
        wr(q, n, NBTP, 138 << 8 | 19);
    }
    run(q, 0, 0);
    tx(q, 0, 0x123 << 18, 4 << 16, d, 4);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, PSR) & 0x27, ==, 0x03);    /* LEC ACK */
    g_assert_cmphex(rd(q, 0, 0x40) & 0xff, ==, 8);      /* ECR.TEC + 8 */
    qtest_clock_step(q, 3 * 174000);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    run(q, 1, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    qtest_clock_step(q, 174000);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, 0x123 << 18);
    qtest_quit(q);
}

/*
 * The main MCANs' three lines also reach MAIN2MCU_LVL_INTRTR0 (appendix
 * 001-interrupts-inputs.csv l.2885-2896, 3007-3012, 3015-3020,
 * 3078-3107): MCAN0-3 IN_16 + 3n, MCAN4-13 IN_278 + 3(n - 4), MCAN14-15
 * IN_160 + 3(n - 14), MCAN16-17 IN_170 + 3(n - 16), in the order int0,
 * int1, EXT_TS_ROLLOVER. Router outputs 0-2 are enabled onto them.
 */
static void test_router_lines(void)
{
    static const int inst[] = { 0, 3, 4, 13, 14, 15, 16, 17 };
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global m_can.timing=instant");

    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        int n = inst[i];
        int in = n < 4 ? 16 + 3 * n : n < 14 ? 278 + 3 * (n - 4) :
                 n < 16 ? 160 + 3 * (n - 14) : 170 + 3 * (n - 16);

        g_test_message("instance %d: router inputs %d-%d", n, in, in + 2);
        for (int k = 0; k < 3; k++) {
            qtest_writel(q, 0x00a10004 + 4 * k, (1u << 16) | (in + k));
            g_assert_false(qtest_get_irq(q, k));
        }
        config(q, n, 0);
        wr(q, n, ILE, 3);
        run(q, n, 0);
        tx(q, n, 0x100 << 18, 1 << 16, NULL, 0);
        g_assert_true(qtest_get_irq(q, 0));
        g_assert_false(qtest_get_irq(q, 1));
        wr(q, n, ILS, 0xffffffff);
        g_assert_false(qtest_get_irq(q, 0));
        g_assert_true(qtest_get_irq(q, 1));
        wr(q, n, IR, 0xffffffff);
        g_assert_false(qtest_get_irq(q, 1));
        /* the wrapper's rollover line: SS IRS (raw set) and IE */
        qtest_writel(q, SS(n) + 0x18, 1);
        qtest_writel(q, SS(n) + 0x10, 1);
        g_assert_true(qtest_get_irq(q, 2));
        qtest_writel(q, SS(n) + 0x14, 1);
        g_assert_false(qtest_get_irq(q, 2));
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-mcan/reset", test_reset);
    qtest_add_func("/ti-mcan/init-cce", test_init_cce);
    qtest_add_func("/ti-mcan/classic", test_classic);
    qtest_add_func("/ti-mcan/fd", test_fd);
    qtest_add_func("/ti-mcan/filters", test_filters);
    qtest_add_func("/ti-mcan/fifo-full", test_fifo_full);
    qtest_add_func("/ti-mcan/cancel", test_cancel);
    qtest_add_func("/ti-mcan/loopback", test_loopback);
    qtest_add_func("/ti-mcan/ext-ts", test_ext_ts);
    qtest_add_func("/ti-mcan/bus-monitoring", test_bus_monitoring);
    qtest_add_func("/ti-mcan/bitrate", test_bitrate);
    qtest_add_func("/ti-mcan/irq-lines", test_irq_lines);
    qtest_add_func("/ti-mcan/router-lines", test_router_lines);
    qtest_add_func("/ti-mcan/no-ack-retry", test_no_ack_retry);
    return g_test_run();
}
