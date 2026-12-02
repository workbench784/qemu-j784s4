/*
 * QTests of the J784S4 MCAN: the TX pin under software control
 * (MCAN_TEST[6-5] TX = 2h / 3h) and the high priority message interrupt
 * on its interrupt line.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TRM SPRUJ52E 12.4.4.3.3.9 (Test Modes: the TX pin "can drive
 * constant dominant or recessive values"), 12.4.4.3.3.9.1 (internal
 * loopback), 12.4.4.3.10.5 (SFEC 4-6: priority) and the register workbook
 * sheet 155 (MCAN_CORE_TEST TX: 2h "Dominant (0) level at the MCAN TX
 * pin", 3h "Recessive (1) at the MCAN TX pin"; IR/IE/ILS/ILE HPM).
 * TI gives the pin's level, so that no frame reaches the bus; what the
 * node itself then reads is the model's reading, under the HW-VERIFY
 * marks of hw/net/can/m_can.c m_can_tx_pin_forced(), repeated at the
 * cases that check it.
 *
 * main_mcan0 and main_mcan1 on one can-bus, message RAM as TI's dtb
 * bosch,mram-cfg (ti-mcan-test's layout).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static uint64_t SS(int n)
{
    return 0x02700000ULL + n * 0x10000;
}

static uint64_t CORE(int n)
{
    return SS(n) + 0x1000;
}

static uint64_t MRAM(int n)
{
    return SS(n) + 0x8000;
}

/* MCANn int0 at the GIC (SPI number); int1 is the next one */
static int INT0_SPI(int n)
{
    return 156 + 3 * n - 32;
}

#define TEST    0x10
#define CCCR    0x18
#define NBTP    0x1c
#define ECR     0x40
#define PSR     0x44
#define IR      0x50
#define IE      0x54
#define ILS     0x58
#define ILE     0x5c
#define SIDFC   0x84
#define XIDFC   0x88
#define HPMS    0x94
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXBC    0xac
#define RXF1C   0xb0
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBTO   0xd8
#define TXBCF   0xdc
#define TXEFC   0xf0

#define INIT    0x1
#define CCE     0x2
#define MON     0x20
#define DAR     0x40
#define TESTEN  0x80

#define TEST_LBCK   0x10
#define TEST_TX(v)  ((uint32_t)(v) << 5)
#define TEST_RX     0x80

#define IR_RF0N (1u << 0)
#define IR_HPM  (1u << 8)
#define IR_PEA  (1u << 27)

#define PSR_BO  0x80

#define SIDF_OFF 0x0000
#define XIDF_OFF 0x0200
#define RXF0_OFF 0x0400
#define RXF1_OFF 0x1600
#define RXB_OFF  0x2800
#define TXE_OFF  0x3a00
#define TXB_OFF  0x3b00
#define ELEM     72

/* 500 kbit/s at the 80 MHz cclk: NBRP 0, NTSEG1 138, NTSEG2 19 (160 tq) */
#define NBTP_500K   (138 << 8 | 19)

#define STD(id)     ((uint32_t)(id) << 18)
#define DLC(n)      ((uint32_t)(n) << 16)

static QTestState *start(void)
{
    QTestState *q = qtest_initf("-object can-bus,id=canbus "
                                "-machine j784s4-evm,mcan-main0-bus=canbus,"
                                "mcan-main1-bus=canbus "
                                "-global m_can.timing=instant");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    return q;
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

/* configuration mode with the Linux-like layout; stays in INIT | CCE */
static void config(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, CCCR, INIT | CCE | cccr);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, SIDFC, SIDF_OFF);
    wr(q, n, XIDFC, XIDF_OFF);
    wr(q, n, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, n, RXF1C, RXF1_OFF | 64 << 16);
    wr(q, n, RXBC, RXB_OFF);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXEFC, TXE_OFF | 32 << 16);
    wr(q, n, TXBC, TXB_OFF | 32 << 24);
    wr(q, n, TXESC, 7);
}

static void run(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, cccr & ~(INIT | CCE));
}

/* one frame into the TX FIFO; returns its buffer */
static int tx(QTestState *q, int n, uint32_t t0, uint32_t t1, uint32_t d0)
{
    int put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, t0);
    qtest_writel(q, a + 4, t1);
    qtest_writel(q, a + 8, d0);
    wr(q, n, TXBAR, 1u << put);
    return put;
}

/* Rx FIFO 0 fill level */
static unsigned fill(QTestState *q, int n)
{
    return rd(q, n, RXF0S) & 0x7f;
}

/* the ID word of Rx FIFO 0 element i */
static uint32_t rx_id(QTestState *q, int n, unsigned i)
{
    return qtest_readl(q, MRAM(n) + RXF0_OFF + i * ELEM) & STD(0x7ff);
}

/* both nodes running, node 0 with CCCR.TEST (and more) */
static QTestState *start_test_mode(uint32_t cccr0)
{
    QTestState *q = start();

    config(q, 0, TESTEN | cccr0);
    config(q, 1, 0);
    run(q, 0, TESTEN | cccr0);
    run(q, 1, 0);
    return q;
}

/*
 * TEST.TX = 3: "Recessive (1) at the MCAN TX pin" (sheet 155), a constant
 * recessive value (TRM 12.4.4.3.3.9): the frame requested is not on the
 * bus (the other node stores nothing and counts no error), TEST.RX reads
 * the idle bus. The requesting node (the model's reading): Bit0Error,
 * IR.PEA, TEC + 8, the request pending. CCCR.TEST cleared ("The MCAN_TEST
 * register holds reset values", sheet 155 CCCR.TEST): the pin is the
 * core's again and the frame goes out.
 * HW-VERIFY(mcan): with CCCR.TEST = 1 and TEST.TX = 3 (TX pin constantly recessive, no loopback) a Tx request is not sent and stays pending: each try reads PSR.LEC = 5 (Bit0Error), sets IR.PEA and adds 8 to TEC, the node reaches Bus_Off after 32 tries, and with CCCR.DAR = 1 the first try sets the buffer's TXBCF bit; TI: sheet 155 TEST.TX 3h "Recessive (1) at the MCAN TX pin" and TRM SPRUJ52E 12.4.4.3.3.9 "it can drive constant dominant or recessive values", "The software control for TX pin interferes with all CAN protocol functions"; silent on what the transmitting core reads and on the fate of the request; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) on a bus with a second node and `candump` there: CCCR 0x40528018 = 0x1, 0x3, 0x83, then 0x80 (TEST, running), TEST 0x40528010 = 0x60, write a Tx buffer and TXBAR 0x405280D0 = 0x1; nothing on the bus is TI's text; then read PSR 0x40528044 (LEC 5, later BO), ECR 0x40528040 (TEC rising by 8), TXBRP 0x405280CC (bit 0 set until Bus_Off): the reading is right if they read so
 */
static void test_recessive(void)
{
    QTestState *q = start_test_mode(0);

    wr(q, 0, TEST, TEST_TX(3));
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX(3) | TEST_RX);
    tx(q, 0, STD(0x321), DLC(1), 0x5a);
    /* TI: nothing on the bus */
    g_assert_cmpuint(fill(q, 1), ==, 0);
    g_assert_cmphex(rd(q, 1, IR) & IR_RF0N, ==, 0);
    g_assert_cmphex(rd(q, 1, PSR) & 7, ==, 7);          /* LEC: no event */
    g_assert_cmphex(rd(q, 1, ECR), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    /* the model's reading of the sender */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 5);          /* Bit0Error */
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 8);       /* TEC */
    g_assert_cmphex(rd(q, 0, IR) & IR_PEA, ==, IR_PEA);

    /* test mode left: the register at its reset value, the frame sent */
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, TEST), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(fill(q, 1), ==, 1);
    g_assert_cmphex(rx_id(q, 1, 0), ==, STD(0x321));
    qtest_quit(q);
}

/*
 * TEST.TX = 3, the request left alone: still nothing on the bus after 20
 * ms; the node is Bus_Off with CCCR.INIT set (the model's reading, the
 * mark at test_recessive()). With CCCR.DAR one try: TXBCF.
 */
static void test_recessive_busoff(void)
{
    QTestState *q = start_test_mode(0);

    wr(q, 0, TEST, TEST_TX(3));
    tx(q, 0, STD(0x322), DLC(1), 0);
    qtest_clock_step(q, 20000000);
    g_assert_cmpuint(fill(q, 1), ==, 0);
    g_assert_cmphex(rd(q, 1, ECR), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    g_assert_cmphex(rd(q, 0, CCCR) & INIT, ==, INIT);
    qtest_quit(q);

    q = start_test_mode(DAR);
    wr(q, 0, TEST, TEST_TX(3));
    tx(q, 0, STD(0x323), DLC(1), 0);
    g_assert_cmpuint(fill(q, 1), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 1);
    qtest_clock_step(q, 20000000);
    g_assert_cmpuint(fill(q, 1), ==, 0);
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 8);       /* one try only */
    qtest_quit(q);
}

/*
 * TEST.TX = 2: "Dominant (0) level at the MCAN TX pin" (sheet 155): the
 * frame the same node requests is not on the bus (the other node stores
 * nothing), TEST.RX reads 0. The request stays pending with no error
 * counted (the model's reading) and goes out when TEST.TX is written 0.
 * HW-VERIFY(mcan): with CCCR.TEST = 1 and TEST.TX = 2 (TX pin constantly dominant, no loopback) a Tx request of the same node is not started: MCAN_TXBRP stays set, no TXBTO, PSR.LEC and ECR of that node unchanged, and the frame goes out by itself once TEST.TX is written 0 or CCCR.TEST is cleared; TI: sheet 155 TEST.TX 2h "Dominant (0) level at the MCAN TX pin", TRM SPRUJ52E 12.4.4.3.3.9 as above; silent on the node's own requests and error counters (a core that reads its own dominant level may count stuff errors as the other nodes do); check: MCU_MCAN0 as above with CCCR = 0x80, TEST = 0x40, a Tx buffer and TXBAR = 0x1: read TXBRP (bit 0 set), PSR and ECR (the reading is right if LEC stays 7 and the counters 0), then TEST = 0x0: the frame appears on the second node's `candump` and TXBTO 0x405280D8 bit 0 sets
 */
static void test_dominant(void)
{
    QTestState *q = start_test_mode(0);

    wr(q, 0, TEST, TEST_TX(2));
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX(2));    /* RX 0 */
    tx(q, 0, STD(0x324), DLC(1), 0);
    qtest_clock_step(q, 20000000);
    /* TI: nothing but the dominant level on the bus */
    g_assert_cmpuint(fill(q, 1), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    /* the model's reading of the sender */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, PSR) & 0xe7, ==, 7);       /* no BO/EW/EP, LEC 7 */
    g_assert_cmphex(rd(q, 0, ECR), ==, 0);

    wr(q, 0, TEST, 0);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_RX);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(fill(q, 1), ==, 1);
    g_assert_cmphex(rx_id(q, 1, 0), ==, STD(0x324));
    qtest_quit(q);
}

/*
 * Loopback with the pin held. External loopback (TEST.LBCK without MON,
 * which TI lists as not supported, TRM 12.4.4.1.2; the model sends the
 * frame on the bus too): with TEST.TX = 3 or 2 the frame is taken inside
 * and not sent on the bus (the model's reading). Internal loopback (LBCK
 * and CCCR.MON): "TX pin is held recessive" whatever TEST.TX says (TRM
 * 12.4.4.3.3.9.1), the frame is taken inside.
 * HW-VERIFY(mcan): in external loopback (TEST.LBCK = 1, CCCR.MON = 0) with TEST.TX = 2 or 3 a Tx request completes (TXBTO set, the frame in the node's own Rx FIFO) and nothing is sent on the bus; TI: TRM SPRUJ52E 12.4.4.1.2 lists external loopback as not supported, 12.4.4.3.3.9 gives the TX pin a constant level; silent on the two together; check: MCU_MCAN0 as above with CCCR = 0x80, TEST = 0x70, a Tx buffer and TXBAR = 0x1: read TXBTO and RXF0S 0x405280A4 and watch `candump` on the second node (nothing)
 */
static void test_loopback(void)
{
    QTestState *q = start_test_mode(0);

    wr(q, 0, TEST, TEST_LBCK | TEST_TX(3));
    tx(q, 0, STD(0x325), DLC(1), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(fill(q, 0), ==, 1);
    g_assert_cmpuint(fill(q, 1), ==, 0);
    wr(q, 0, TEST, TEST_LBCK | TEST_TX(2));
    tx(q, 0, STD(0x326), DLC(1), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 3);
    g_assert_cmpuint(fill(q, 0), ==, 2);
    g_assert_cmpuint(fill(q, 1), ==, 0);
    /* the pin given back: the model's external loopback sends on the bus */
    wr(q, 0, TEST, TEST_LBCK);
    tx(q, 0, STD(0x327), DLC(1), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 7);
    g_assert_cmpuint(fill(q, 0), ==, 3);
    g_assert_cmpuint(fill(q, 1), ==, 1);
    g_assert_cmphex(rx_id(q, 1, 0), ==, STD(0x327));
    qtest_quit(q);

    /* internal loopback */
    q = start_test_mode(MON);
    wr(q, 0, TEST, TEST_LBCK | TEST_TX(3));
    tx(q, 0, STD(0x328), DLC(1), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(fill(q, 0), ==, 1);
    g_assert_cmphex(rx_id(q, 0, 0), ==, STD(0x328));
    g_assert_cmpuint(fill(q, 1), ==, 0);
    g_assert_cmphex(rd(q, 0, ECR), ==, 0);
    qtest_quit(q);
}

/*
 * The high priority message interrupt on its line
 * (TRM 12.4.4.3.10.5 SFEC 5h "Set priority and store in FIFO 0 if filter
 * matches"; sheet 155 IR.HPM, IE.HPME, ILS.HPML, ILE.EINT0/EINT1): a
 * frame that matches no priority filter leaves both lines low; a match
 * sets IR.HPM and, with IE.HPME, the line ILS.HPML selects; IE.HPME or
 * the line's ILE bit cleared takes it away; writing 1 to IR.HPM clears
 * it.
 */
static void test_hpm_line(void)
{
    QTestState *q = start();
    int spi = INT0_SPI(1);
    uint32_t hpms;

    config(q, 0, 0);
    config(q, 1, 0);
    /* one standard filter: classic, ID 0x100 mask 0x7ff, SFEC 5 */
    qtest_writel(q, MRAM(1) + SIDF_OFF,
                 2u << 30 | 5u << 27 | 0x100u << 16 | 0x7ff);
    wr(q, 1, SIDFC, SIDF_OFF | 1 << 16);
    wr(q, 1, IE, IR_HPM);
    wr(q, 1, ILS, 0);
    wr(q, 1, ILE, 3);
    run(q, 0, 0);
    run(q, 1, 0);
    g_assert_false(qtest_get_irq(q, spi));
    g_assert_false(qtest_get_irq(q, spi + 1));

    /* no match: stored by the reset MCAN_GFC, no priority event */
    tx(q, 0, STD(0x200), DLC(1), 0);
    g_assert_cmphex(rd(q, 1, IR) & (IR_HPM | IR_RF0N), ==, IR_RF0N);
    g_assert_false(qtest_get_irq(q, spi));
    g_assert_false(qtest_get_irq(q, spi + 1));

    tx(q, 0, STD(0x100), DLC(1), 0);
    g_assert_cmphex(rd(q, 1, IR) & IR_HPM, ==, IR_HPM);
    hpms = rd(q, 1, HPMS);
    g_assert_cmphex((hpms >> 6) & 3, ==, 2);            /* MSI: FIFO 0 */
    g_assert_cmphex((hpms >> 8) & 0xff, ==, 0);         /* FIDX 0, standard */
    g_assert_true(qtest_get_irq(q, spi));
    g_assert_false(qtest_get_irq(q, spi + 1));

    wr(q, 1, ILS, IR_HPM);                              /* HPML: line 1 */
    g_assert_false(qtest_get_irq(q, spi));
    g_assert_true(qtest_get_irq(q, spi + 1));
    wr(q, 1, IE, 0);
    g_assert_false(qtest_get_irq(q, spi + 1));
    g_assert_cmphex(rd(q, 1, IR) & IR_HPM, ==, IR_HPM); /* the flag stays */
    wr(q, 1, IE, IR_HPM);
    g_assert_true(qtest_get_irq(q, spi + 1));
    wr(q, 1, ILE, 1);                                   /* EINT1 = 0 */
    g_assert_false(qtest_get_irq(q, spi));
    g_assert_false(qtest_get_irq(q, spi + 1));
    wr(q, 1, ILE, 3);
    g_assert_true(qtest_get_irq(q, spi + 1));

    wr(q, 1, IR, IR_HPM);
    g_assert_cmphex(rd(q, 1, IR) & IR_HPM, ==, 0);
    g_assert_false(qtest_get_irq(q, spi));
    g_assert_false(qtest_get_irq(q, spi + 1));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/mcan-testtx/recessive", test_recessive);
    qtest_add_func("/j784s4/mcan-testtx/recessive-busoff",
                   test_recessive_busoff);
    qtest_add_func("/j784s4/mcan-testtx/dominant", test_dominant);
    qtest_add_func("/j784s4/mcan-testtx/loopback", test_loopback);
    qtest_add_func("/j784s4/mcan-testtx/hpm-line", test_hpm_line);
    return g_test_run();
}
