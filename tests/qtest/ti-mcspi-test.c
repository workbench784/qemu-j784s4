/*
 * QTest: TI McSPI (ti-mcspi) on the j784s4-evm machine, driven in PIO
 * mode as Linux's spi-omap2-mcspi does, with spi-logger targets.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SPI0            0x02100000ULL   /* main_spi0 */
#define MCU_SPI2        0x40320000ULL   /* mcu_spi2 */

#define HL_REV          0x000
#define HL_HWINFO       0x004
#define REVISION        0x100
#define SYSCONFIG       0x110
#define SYSSTATUS       0x114
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))
#define XFERLEVEL       0x17c

#define CHCONF_WL(b)    (((b) - 1) << 7)
#define CHCONF_EPOL     (1u << 6)
#define CHCONF_RX_ONLY  (1u << 12)
#define CHCONF_TX_ONLY  (2u << 12)
#define CHCONF_IS       (1u << 18)
#define CHCONF_TURBO    (1u << 19)
#define CHCONF_DPE1     (1u << 17)
#define CHCONF_FORCE    (1u << 20)
#define CHCONF_FFER     (1u << 28)
/* Linux's and U-Boot's default pins: D0 out, D1 in (IS = 1, DPE1 = 1) */
#define PINS            (CHCONF_IS | CHCONF_DPE1)
#define CHSTAT_RXS      (1u << 0)
#define CHSTAT_TXS      (1u << 1)
#define CHSTAT_EOT      (1u << 2)
#define CHSTAT_RXFFE    (1u << 5)
#define IRQ_EOW         (1u << 17)
#define IRQ_TX_EMPTY(n) (1u << (4 * (n)))
#define IRQ_RX_FULL(n)  (1u << (4 * (n) + 2))

/* GIC SPIs from TI's k3-j784s4-evm.dtb: main_spi0 184, mcu_spi2 850 */
#define GIC_PATH        "/machine/soc/gic"
#define SPI0_GIC        184
#define MCU_SPI2_GIC    850

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t v)
{
    qtest_writel(qts, base + off, v);
}

static char *qom_get_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static int64_t qom_get_int(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

/* Linux's hw init: soft reset, master, single-channel mode */
static void mcspi_init(QTestState *qts, uint64_t base)
{
    g_assert_cmphex(rd(qts, base, HL_REV), ==, 0x40301a0b);
    g_assert_cmphex(rd(qts, base, HL_HWINFO), ==, 0x9);
    g_assert_cmphex(rd(qts, base, REVISION), ==, 0x2b);
    g_assert_cmphex(rd(qts, base, MODULCTRL), ==, 0x4);   /* MS: slave */
    g_assert_cmphex(rd(qts, base, CHCONF(0)), ==, 0x60000);
    wr(qts, base, SYSCONFIG, 0x15 | 0x2);
    g_assert_cmphex(rd(qts, base, SYSSTATUS), ==, 1);
    g_assert_cmphex(rd(qts, base, SYSCONFIG), ==, 0x15);
    wr(qts, base, MODULCTRL, 0x1);                       /* SINGLE, master */
}

/* One full-duplex PIO transaction on channel ch with FORCE as CS. */
static void xfer(QTestState *qts, uint64_t base, int ch, unsigned bits,
                 uint32_t trm, const uint32_t *tx, uint32_t *rx, int n)
{
    uint32_t conf = CHCONF_WL(bits) | CHCONF_EPOL | CHCONF_IS |
                    CHCONF_DPE1 | trm;

    wr(qts, base, CHCONF(ch), conf | CHCONF_FORCE);
    wr(qts, base, CHCTRL(ch), 1);
    for (int i = 0; i < n; i++) {
        g_assert_true(rd(qts, base, CHSTAT(ch)) & CHSTAT_TXS);
        wr(qts, base, TX(ch), tx[i]);
        if (trm == CHCONF_TX_ONLY) {
            continue;
        }
        g_assert_true(rd(qts, base, CHSTAT(ch)) & CHSTAT_RXS);
        rx[i] = rd(qts, base, RX(ch));
        g_assert_false(rd(qts, base, CHSTAT(ch)) & CHSTAT_RXS);
    }
    g_assert_true(rd(qts, base, CHSTAT(ch)) & CHSTAT_EOT);
    wr(qts, base, CHCTRL(ch), 0);
    wr(qts, base, CHCONF(ch), conf);                     /* CS off */
}

#define LOG "/machine/peripheral/log"

static void test_pio(void)
{
    QTestState *qts = qtest_init(
        "-machine j784s4-evm -global ti-mcspi.bit-timing=off "
        "-device spi-logger,id=log,bus=main_spi0,cs=1,addr-bytes=1,"
        "read-mask=0x80,size=128,table=0x10=a1b2c3,pattern=5a "
        "-device spi-logger,id=pat,bus=mcu_spi2,cs=0,pattern=0102");
    uint32_t tx[4], rx[4];
    char *s;

    mcspi_init(qts, SPI0);

    /* read 3 bytes at 0x10: address 0x90 (read bit), answers from table */
    tx[0] = 0x90; tx[1] = 0; tx[2] = 0; tx[3] = 0;
    xfer(qts, SPI0, 1, 8, 0, tx, rx, 4);
    g_assert_cmphex(rx[0], ==, 0x5a);                     /* address phase */
    g_assert_cmphex(rx[1], ==, 0xa1);
    g_assert_cmphex(rx[2], ==, 0xb2);
    g_assert_cmphex(rx[3], ==, 0xc3);
    g_assert_cmpint(qom_get_int(qts, LOG, "transactions"), ==, 1);
    s = qom_get_str(qts, LOG, "last-rx");
    g_assert_cmpstr(s, ==, "5aa1b2c3");
    g_free(s);

    /* write 2 bytes at 0x11, transmit-only mode */
    tx[0] = 0x11; tx[1] = 0xde; tx[2] = 0xad;
    xfer(qts, SPI0, 1, 8, CHCONF_TX_ONLY, tx, rx, 3);
    s = qom_get_str(qts, LOG, "last-tx");
    g_assert_cmpstr(s, ==, "11dead");
    g_free(s);

    /* read back as two 16-bit words: bytes go out MSB first */
    tx[0] = 0x9000; tx[1] = 0;
    xfer(qts, SPI0, 1, 16, 0, tx, rx, 2);
    g_assert_cmphex(rx[0], ==, 0x5aa1);       /* address, then 0x10 */
    g_assert_cmphex(rx[1], ==, 0xdead);       /* 0x11, 0x12 */
    s = qom_get_str(qts, LOG, "last-tx");
    g_assert_cmpstr(s, ==, "90000000");
    g_free(s);

    /* receive-only: enabling shifts the first word, reading the next */
    wr(qts, SPI0, CHCONF(1), CHCONF_WL(8) | CHCONF_EPOL | CHCONF_RX_ONLY |
       PINS | CHCONF_FORCE);
    wr(qts, SPI0, CHCTRL(1), 1);
    wr(qts, SPI0, TX(1), 0);                  /* Linux's dummy write */
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXS);
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x5a);
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXS);
    wr(qts, SPI0, CHCTRL(1), 0);              /* before the last read */
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x00);   /* mem[0] */
    wr(qts, SPI0, CHCONF(1), CHCONF_WL(8));
    s = qom_get_str(qts, LOG, "last-tx");
    g_assert_cmpstr(s, ==, "0000");
    g_free(s);
    g_assert_cmpint(qom_get_int(qts, LOG, "transactions"), ==, 4);

    /* channel 0 has no target: reads 0, the logger stays deselected */
    tx[0] = 0x55;
    xfer(qts, SPI0, 0, 8, 0, tx, rx, 1);
    g_assert_cmphex(rx[0], ==, 0);
    g_assert_cmpint(qom_get_int(qts, LOG, "transactions"), ==, 4);

    /* RX FIFO with WCNT: four words in receive-only mode, then EOW */
    wr(qts, SPI0, XFERLEVEL, (4 << 16) | (0 << 8));
    wr(qts, SPI0, CHCONF(1), CHCONF_WL(8) | CHCONF_RX_ONLY | CHCONF_FFER |
       PINS | CHCONF_FORCE);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(1), 1);
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);  /* no TX yet */
    wr(qts, SPI0, TX(1), 0);                  /* the dummy write starts it */
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & IRQ_EOW);
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x5a);       /* address */
    for (int i = 1; i < 4; i++) {
        g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x00);   /* mem[0..2] */
    }
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);
    wr(qts, SPI0, IRQSTATUS, IRQ_EOW);
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & IRQ_EOW);
    wr(qts, SPI0, CHCTRL(1), 0);
    wr(qts, SPI0, CHCONF(1), CHCONF_WL(8));
    s = qom_get_str(qts, LOG, "last-tx");
    g_assert_cmpstr(s, ==, "00000000");
    g_free(s);

    /* pattern mode on an MCU instance, 12-bit words */
    mcspi_init(qts, MCU_SPI2);
    tx[0] = 0xabc; tx[1] = 0x123;
    xfer(qts, MCU_SPI2, 0, 12, 0, tx, rx, 2);
    g_assert_cmphex(rx[0], ==, 0x102);
    g_assert_cmphex(rx[1], ==, 0x102);
    s = qom_get_str(qts, "/machine/peripheral/pat", "last-tx");
    g_assert_cmpstr(s, ==, "0abc0123");
    g_free(s);

    qtest_quit(qts);
}

/*
 * Receive-only PIO with TURBO the way TI's Linux 11.02.18 does it
 * (spi-omap2-mcspi.c, omap2_mcspi_txrx_pio): wait for RXS before each
 * word; with two words left disable the channel, read RX, wait for RXS
 * again and read the last word, which was in the shift register.
 */
static void turbo_rx(QTestState *qts, uint64_t base, int ch, uint32_t *rx,
                     int n)
{
    uint32_t conf = CHCONF_WL(8) | CHCONF_EPOL | CHCONF_RX_ONLY |
                    CHCONF_TURBO | PINS;

    wr(qts, base, CHCONF(ch), conf | CHCONF_FORCE);
    wr(qts, base, CHCTRL(ch), 1);
    wr(qts, base, TX(ch), 0);                 /* Linux's dummy write */
    for (int i = 0; i < n; i++) {
        g_assert_true(rd(qts, base, CHSTAT(ch)) & CHSTAT_RXS);
        if (i == n - 2) {
            wr(qts, base, CHCTRL(ch), 0);
            rx[i++] = rd(qts, base, RX(ch));
            /* the held word arrives with the channel disabled */
            g_assert_true(rd(qts, base, CHSTAT(ch)) & CHSTAT_RXS);
        } else if (i == n - 1) {
            wr(qts, base, CHCTRL(ch), 0);
        }
        rx[i] = rd(qts, base, RX(ch));
    }
    g_assert_false(rd(qts, base, CHSTAT(ch)) & CHSTAT_RXS);
    wr(qts, base, CHCTRL(ch), 1);             /* Linux's re-enable at "out:" */
    g_assert_false(rd(qts, base, CHSTAT(ch)) & CHSTAT_RXS);
    wr(qts, base, CHCTRL(ch), 0);
    wr(qts, base, CHCONF(ch), conf);          /* CS off */
}

#define TLOG "/machine/peripheral/tlog"

static void test_turbo_rx_only(void)
{
    QTestState *qts = qtest_init(
        "-machine j784s4-evm -global ti-mcspi.bit-timing=off "
        "-device spi-logger,id=tlog,bus=mcu_spi2,cs=0,pattern=a1b2c3d4e5");
    static const int lens[] = { 2, 3, 4, 64 };
    uint32_t rx[64];
    int64_t total = 0;
    char *s;

    mcspi_init(qts, MCU_SPI2);
    for (int k = 0; k < ARRAY_SIZE(lens); k++) {
        int n = lens[k];
        GString *want = g_string_new("");

        turbo_rx(qts, MCU_SPI2, 0, rx, n);
        for (int i = 0; i < n; i++) {
            static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5 };

            g_assert_cmphex(rx[i], ==, pat[i % 5]);
            g_string_append(want, "00");
        }
        /* exactly n words on the bus: none shifted after the disable */
        total++;
        g_assert_cmpint(qom_get_int(qts, TLOG, "transactions"), ==, total);
        s = qom_get_str(qts, TLOG, "last-tx");
        g_assert_cmpstr(s, ==, want->str);
        g_free(s);
        g_string_free(want, true);
    }

    /* a held word is dropped when the channel is enabled again */
    wr(qts, MCU_SPI2, CHCONF(0), CHCONF_WL(8) | CHCONF_RX_ONLY |
       CHCONF_TURBO | PINS | CHCONF_FORCE);
    wr(qts, MCU_SPI2, CHCTRL(0), 1);
    wr(qts, MCU_SPI2, TX(0), 0);              /* RX a1, b2 held */
    wr(qts, MCU_SPI2, CHCTRL(0), 0);
    wr(qts, MCU_SPI2, CHCTRL(0), 1);          /* no dummy write: no shift */
    g_assert_false(rd(qts, MCU_SPI2, CHSTAT(0)) & CHSTAT_RXS);
    wr(qts, MCU_SPI2, TX(0), 0);              /* RX c3, d4 held */
    wr(qts, MCU_SPI2, CHCTRL(0), 0);
    g_assert_cmphex(rd(qts, MCU_SPI2, RX(0)), ==, 0xc3);
    g_assert_true(rd(qts, MCU_SPI2, CHSTAT(0)) & CHSTAT_RXS);
    g_assert_cmphex(rd(qts, MCU_SPI2, RX(0)), ==, 0xd4);
    g_assert_false(rd(qts, MCU_SPI2, CHSTAT(0)) & CHSTAT_RXS);
    wr(qts, MCU_SPI2, CHCONF(0), CHCONF_WL(8));
    s = qom_get_str(qts, TLOG, "last-rx");
    g_assert_cmpstr(s, ==, "a1b2c3d4");
    g_free(s);

    qtest_quit(qts);
}

/* Four words in receive-only mode into channel 1's RX FIFO, then off. */
static void fill_rxfifo(QTestState *qts, uint32_t conf)
{
    wr(qts, SPI0, CHCTRL(1), 0);
    wr(qts, SPI0, XFERLEVEL, (4 << 16) | (0 << 8));
    wr(qts, SPI0, CHCONF(1), conf);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(1), 1);
    wr(qts, SPI0, TX(1), 0);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & IRQ_EOW);
    g_assert_false(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);
    /* disabled, so that it receives no more words after a flush */
    wr(qts, SPI0, CHCTRL(1), 0);
    g_assert_false(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);
}

static int count_lines(const char *log, const char *needle)
{
    g_autofree char *text = NULL;
    int n = 0;

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    for (const char *p = text; (p = strstr(p, needle)); p++) {
        n++;
    }
    return n;
}

/*
 * A change of CHCONF.WL or FFEW with words in the RX FIFO flushes it
 * (the model's choice: the TRM does not say) and logs a guest error once.
 */
static void test_rxfifo_mode_change(void)
{
    g_autofree char *dir = g_dir_make_tmp("ti-mcspi-XXXXXX", NULL);
    g_autofree char *log = g_strdup_printf("%s/qemu.log", dir);
    g_autofree char *args = g_strdup_printf(
        "-machine j784s4-evm -global ti-mcspi.bit-timing=off -d guest_errors -D %s "
        "-device spi-logger,id=log,bus=main_spi0,cs=1,pattern=5a", log);
    uint32_t conf = CHCONF_WL(8) | CHCONF_RX_ONLY | CHCONF_FFER |
                    PINS | CHCONF_FORCE;
    QTestState *qts;

    g_assert(dir);
    qts = qtest_init(args);
    mcspi_init(qts, SPI0);

    /* WL 8 -> 16 bits with four words in: empty afterwards */
    fill_rxfifo(qts, conf);
    wr(qts, SPI0, CHCONF(1), (conf & ~CHCONF_WL(32)) | CHCONF_WL(16));
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);

    /* FFEW set with four words in: empty, and no second log line */
    fill_rxfifo(qts, conf);
    wr(qts, SPI0, CHCONF(1), conf | (1u << 27));
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);

    /* Unchanged WL and FFEW keep the words */
    fill_rxfifo(qts, conf);
    wr(qts, SPI0, CHCONF(1), conf & ~CHCONF_FORCE);
    g_assert_false(rd(qts, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x5a);
    qtest_quit(qts);

    g_assert_cmpint(count_lines(log, "words in the RX FIFO: FIFO flushed"),
                    ==, 1);
    unlink(log);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * The interrupt line: high while IRQSTATUS & IRQENABLE is not 0. An RX
 * word (RXn_FULL) and the TX register emptying (TXn_EMPTY) raise it, a
 * write-1-to-clear of the status bit or clearing the enable lowers it.
 */
static void test_irq(void)
{
    QTestState *qts = qtest_init(
        "-machine j784s4-evm -global ti-mcspi.bit-timing=off "
        "-device spi-logger,bus=main_spi0,cs=1,pattern=5a "
        "-device spi-logger,bus=mcu_spi2,cs=0,pattern=c3");
    uint32_t conf = CHCONF_WL(8) | CHCONF_EPOL | CHCONF_IS | CHCONF_DPE1 |
                    CHCONF_FORCE;

    qtest_irq_intercept_in(qts, GIC_PATH);
    mcspi_init(qts, SPI0);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));

    /* RX1_FULL enabled: enabling the channel sets only TX1_EMPTY */
    wr(qts, SPI0, IRQENABLE, IRQ_RX_FULL(1));
    g_assert_cmphex(rd(qts, SPI0, IRQENABLE), ==, IRQ_RX_FULL(1));
    wr(qts, SPI0, CHCONF(1), conf);
    wr(qts, SPI0, CHCTRL(1), 1);
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, IRQ_TX_EMPTY(1));
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));

    /* a word in: RX1_FULL, the line goes high */
    wr(qts, SPI0, TX(1), 0x11);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & IRQ_RX_FULL(1));
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0x5a);
    /* the status bit is an event: reading RX leaves it, W1C clears it */
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    wr(qts, SPI0, IRQSTATUS, IRQ_TX_EMPTY(1));     /* another bit: stays */
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    wr(qts, SPI0, IRQSTATUS, IRQ_RX_FULL(1));
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & IRQ_RX_FULL(1));
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));

    /* TX1_EMPTY: set by the word's transfer, the line follows IRQENABLE */
    wr(qts, SPI0, TX(1), 0x22);
    (void)rd(qts, SPI0, RX(1));
    wr(qts, SPI0, IRQSTATUS, IRQ_RX_FULL(1));
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & IRQ_TX_EMPTY(1));
    wr(qts, SPI0, IRQENABLE, IRQ_TX_EMPTY(1));
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    wr(qts, SPI0, IRQENABLE, 0);
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));
    wr(qts, SPI0, IRQENABLE, IRQ_TX_EMPTY(1));
    wr(qts, SPI0, IRQSTATUS, IRQ_TX_EMPTY(1));
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));
    wr(qts, SPI0, TX(1), 0x33);
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    wr(qts, SPI0, CHCTRL(1), 0);
    wr(qts, SPI0, CHCONF(1), conf & ~CHCONF_FORCE);

    /* soft reset clears IRQSTATUS and IRQENABLE: the line drops */
    wr(qts, SPI0, SYSCONFIG, 0x15 | 0x2);
    g_assert_cmphex(rd(qts, SPI0, IRQENABLE), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));

    /* an MCU instance: its own SPI, main_spi0's line untouched */
    mcspi_init(qts, MCU_SPI2);
    wr(qts, MCU_SPI2, IRQSTATUS, 0xffffffff);
    wr(qts, MCU_SPI2, IRQENABLE, IRQ_RX_FULL(0));
    wr(qts, MCU_SPI2, CHCONF(0), conf);
    wr(qts, MCU_SPI2, CHCTRL(0), 1);
    g_assert_false(qtest_get_irq(qts, MCU_SPI2_GIC));
    wr(qts, MCU_SPI2, TX(0), 0);
    g_assert_true(qtest_get_irq(qts, MCU_SPI2_GIC));
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));
    g_assert_cmphex(rd(qts, MCU_SPI2, RX(0)), ==, 0xc3);
    wr(qts, MCU_SPI2, IRQSTATUS, IRQ_RX_FULL(0));
    g_assert_false(qtest_get_irq(qts, MCU_SPI2_GIC));
    qtest_quit(qts);
}

static void wait_migration(QTestState *qts)
{
    for (int i = 0; i < 1000; i++) {
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
        QDict *ret = qdict_get_qdict(rsp, "return");
        const char *st = qdict_haskey(ret, "status") ?
                         qdict_get_str(ret, "status") : "";
        bool done = !strcmp(st, "completed");

        g_assert_cmpstr(st, !=, "failed");
        qobject_unref(rsp);
        if (done) {
            return;
        }
        g_usleep(10 * 1000);
    }
    g_assert_not_reached();
}

/*
 * vmstate: the RX FIFO's words and level, XFERLEVEL, the word count,
 * IRQSTATUS/IRQENABLE, a channel's CHCONF and the TX register written
 * while the channel was disabled (TXS 0) survive a migration.
 */
#define MIG_ARGS "-machine j784s4-evm -global ti-mcspi.bit-timing=off " \
                 "-device spi-logger,bus=main_spi0,cs=1,pattern=a1b2c3d4 " \
                 "-device spi-logger,bus=main_spi0,cs=2,pattern=77"

static void test_vmstate(void)
{
    g_autofree char *dir = g_dir_make_tmp("ti-mcspi-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    uint32_t fconf = CHCONF_WL(8) | CHCONF_RX_ONLY | CHCONF_FFER |
                     PINS | CHCONF_FORCE;
    uint32_t conf2 = CHCONF_WL(8) | CHCONF_EPOL | CHCONF_IS | CHCONF_DPE1;
    uint32_t en = IRQ_EOW | IRQ_RX_FULL(1) | IRQ_TX_EMPTY(2);
    QTestState *src, *dst;
    uint32_t st;

    g_assert(dir);
    src = qtest_init(MIG_ARGS);
    dst = qtest_init(MIG_ARGS " -incoming defer");

    mcspi_init(src, SPI0);
    fill_rxfifo(src, fconf);            /* four words, EOW, disabled */
    wr(src, SPI0, IRQENABLE, en);
    wr(src, SPI0, CHCONF(2), conf2);
    wr(src, SPI0, TX(2), 0x5e);         /* waits for the enable */
    g_assert_false(rd(src, SPI0, CHSTAT(2)) & CHSTAT_TXS);
    st = rd(src, SPI0, IRQSTATUS);
    g_assert_true(st & IRQ_EOW);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    qtest_irq_intercept_in(dst, GIC_PATH);
    g_assert_cmphex(rd(dst, SPI0, MODULCTRL), ==, 0x1);
    g_assert_cmphex(rd(dst, SPI0, XFERLEVEL), ==, 4 << 16);
    g_assert_cmphex(rd(dst, SPI0, IRQENABLE), ==, en);
    g_assert_cmphex(rd(dst, SPI0, IRQSTATUS), ==, st);
    g_assert_cmphex(rd(dst, SPI0, CHCONF(1)), ==, fconf);
    g_assert_cmphex(rd(dst, SPI0, CHCONF(2)), ==, conf2);
    g_assert_false(rd(dst, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);
    g_assert_cmphex(rd(dst, SPI0, RX(1)), ==, 0xa1);
    g_assert_cmphex(rd(dst, SPI0, RX(1)), ==, 0xb2);
    g_assert_cmphex(rd(dst, SPI0, RX(1)), ==, 0xc3);
    g_assert_cmphex(rd(dst, SPI0, RX(1)), ==, 0xd4);
    g_assert_true(rd(dst, SPI0, CHSTAT(1)) & CHSTAT_RXFFE);
    wr(dst, SPI0, CHCONF(1), CHCONF_WL(8));

    /* the line: W1C of every status bit lowers it, the TX word raises */
    wr(dst, SPI0, IRQSTATUS, 0xffffffff);
    g_assert_false(qtest_get_irq(dst, SPI0_GIC));
    g_assert_false(rd(dst, SPI0, CHSTAT(2)) & CHSTAT_TXS);
    wr(dst, SPI0, CHCONF(2), conf2 | CHCONF_FORCE);
    wr(dst, SPI0, CHCTRL(2), 1);
    g_assert_true(qtest_get_irq(dst, SPI0_GIC));
    g_assert_true(rd(dst, SPI0, CHSTAT(2)) & CHSTAT_RXS);
    g_assert_cmphex(rd(dst, SPI0, RX(2)), ==, 0x77);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-mcspi/pio-spi-logger", test_pio);
    qtest_add_func("/ti-mcspi/turbo-rx-only", test_turbo_rx_only);
    qtest_add_func("/ti-mcspi/rxfifo-mode-change", test_rxfifo_mode_change);
    qtest_add_func("/ti-mcspi/irq", test_irq);
    qtest_add_func("/ti-mcspi/vmstate", test_vmstate);
    return g_test_run();
}
