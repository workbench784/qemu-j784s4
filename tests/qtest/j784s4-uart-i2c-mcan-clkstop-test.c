/*
 * QTests of the J784S4 clock stop handshake between MAIN PSC0 and the
 * UART and I2C modules of its PD_mcanss LPSCs (43-45 UART0-9, 46/47
 * I2C1-6; their SYSC.IDLEMODE: force / no / smart idle, TRM SPRUJ52E
 * 12.1.6.3.4, 12.1.3.3.4), and the MCAN's wakeup paths with the request
 * driven by the PSC (12.4.4.3.3.8.1, 12.4.4.3.3.8.3).
 *
 * A GO that takes an LPSC from Enable to Disable raises the clock stop
 * request of its modules; the LPSC moves once all acknowledge, PTSTAT
 * shows PD 1 busy until then (hw/misc/ti-k3-psc.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* MAIN PSC0 (workbook sheet 221): PD 1 PD_mcanss */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       (PSC0 + 0x120)
#define PSC_PTSTAT      (PSC0 + 0x128)
#define PSC_MDSTAT(j)   (PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)    (PSC0 + 0xa00 + 4 * (j))
#define PD_MCANSS       1
#define LPSC_MCAN0      34
#define LPSC_UART2_3    44
#define LPSC_I2C1_3     46
#define ENABLE          3
#define DISABLE         2

/* MAIN UART2 (workbook sheet 244, regshift 2) */
#define UART2           0x02820000ULL
#define RHR             0x00
#define THR             0x00
#define DLL             0x00
#define DLH             0x04
#define FCR             0x08
#define LCR             0x0c
#define MCR             0x10
#define LSR             0x14
#define MDR1            0x20
#define USYSC           0x54
#define LSR_DR          0x01
#define LSR_TEMT        0x40
/* SYSC.IDLEMODE (bits 4:3): 0 force, 1 no, 2 smart */
#define IDLE_FORCE      (0u << 3)
#define IDLE_NO         (1u << 3)
#define IDLE_SMART      (2u << 3)

/* MAIN I2C1 (workbook sheet 131) */
#define I2C1            0x02010000ULL
#define I_SYSC          0x10
#define I_IRQSTATUS_RAW 0x24
#define I_CNT           0x98
#define I_CON           0xa4
#define I_SA            0xac
#define I_PSC           0xb0
#define I_SCLL          0xb4
#define I_SCLH          0xb8
#define I_ST_BB         (1u << 12)
#define I_CON_START     0x8603  /* I2C_EN, MST, TRX, STP, STT */

/* MCAN */
#define MCAN0_PATH      "/machine/soc/main-mcan0"
#define SS(n)           (0x02700000ULL + (n) * 0x10000ULL)
#define CORE(n)         (SS(n) + 0x1000)
#define MRAM(n)         (SS(n) + 0x8000)
#define SS_CTRL         0x04
#define CCCR            0x18
#define NBTP            0x1c
#define SIDFC           0x84
#define XIDFC           0x88
#define RXF0C           0xa0
#define RXF0S           0xa4
#define RXF1C           0xb0
#define RXBC            0xac
#define RXESC           0xbc
#define TXBC            0xc0
#define TXFQS           0xc4
#define TXESC           0xc8
#define TXBRP           0xcc
#define TXBAR           0xd0
#define TXBCR           0xd4
#define TXBTO           0xd8
#define TXEFC           0xf0
#define INIT            0x1
#define CCE             0x2
#define CSA             0x8
#define CSR             0x10
#define CCCR_PWR        (CSR | CSA | CCE | INIT)
/* MCANSS_CTRL (workbook sheet 155): 5 AUTOWAKEUP, 4 WAKEUPREQEN, 3 FREE */
#define AUTOWAKEUP      0x20
#define WAKEUPREQEN     0x10
#define DBGSUSP_FREE    0x08
#define TXB_OFF         0x3b00
#define ELEM            72
#define NBTP_500K       (138 << 8 | 19)
#define FRAME_4B_NS     174000

static void lpsc_go(QTestState *q, int m, uint32_t next)
{
    qtest_writel(q, PSC_MDCTL(m), (qtest_readl(q, PSC_MDCTL(m)) & ~0x1fu) |
                 next);
    qtest_writel(q, PSC_PTCMD, 1u << PD_MCANSS);
}

static uint32_t lpsc_state(QTestState *q, int m)
{
    return qtest_readl(q, PSC_MDSTAT(m)) & 0x1f;
}

static uint32_t ptstat(QTestState *q)
{
    return qtest_readl(q, PSC_PTSTAT);
}

static void assert_held(QTestState *q, int m)
{
    g_assert_cmphex(lpsc_state(q, m), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
}

static void assert_moved(QTestState *q, int m)
{
    g_assert_cmphex(lpsc_state(q, m), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
}

/* ---- UART ---- */

static uint32_t u_rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, UART2 + off);
}

static void u_wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, UART2 + off, v);
}

/*
 * LPSC 44 in Enable; UART2 in 16x mode at 115200 baud (48 MHz / 16 / 26),
 * 8N1, FIFOs on, MCR[4] loopback, SYSC.IDLEMODE @idle.
 */
static QTestState *uart_start(uint32_t idle)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    lpsc_go(q, LPSC_UART2_3, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_UART2_3), ==, ENABLE);
    u_wr(q, MDR1, 7);
    u_wr(q, LCR, 0x80);
    u_wr(q, DLL, 26);
    u_wr(q, DLH, 0);
    u_wr(q, LCR, 0x03);
    u_wr(q, MDR1, 0);
    u_wr(q, FCR, 0x07);
    u_wr(q, MCR, 0x10);
    u_wr(q, USYSC, idle);
    g_assert_cmphex(u_rd(q, USYSC), ==, idle);
    return q;
}

/* One character out and back: RX data waiting, the transmitter empty */
static void uart_loop_char(QTestState *q)
{
    u_wr(q, THR, 0x5a);
    qtest_clock_step(q, 1000 * 1000);
    g_assert_cmphex(u_rd(q, LSR) & (LSR_DR | LSR_TEMT), ==,
                    LSR_DR | LSR_TEMT);
}

/* Force-idle (SYSC reset value): acknowledged at once with data waiting */
static void test_uart_force_idle(void)
{
    QTestState *q = uart_start(IDLE_FORCE);

    uart_loop_char(q);
    lpsc_go(q, LPSC_UART2_3, DISABLE);
    assert_moved(q, LPSC_UART2_3);
    g_assert_cmphex(u_rd(q, RHR), ==, 0x5a);
    qtest_quit(q);
}

/*
 * No-idle: never acknowledged, even idle; IDLEMODE then force-idle:
 * acknowledged, the LPSC moves. A GO back to Enable withdraws a waiting
 * request.
 */
static void test_uart_no_idle(void)
{
    QTestState *q = uart_start(IDLE_NO);

    lpsc_go(q, LPSC_UART2_3, DISABLE);
    assert_held(q, LPSC_UART2_3);
    qtest_clock_step(q, 1000 * 1000);
    assert_held(q, LPSC_UART2_3);
    u_wr(q, USYSC, IDLE_FORCE);
    assert_moved(q, LPSC_UART2_3);

    lpsc_go(q, LPSC_UART2_3, ENABLE);
    u_wr(q, USYSC, IDLE_NO);
    lpsc_go(q, LPSC_UART2_3, DISABLE);
    assert_held(q, LPSC_UART2_3);
    lpsc_go(q, LPSC_UART2_3, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    g_assert_cmphex(lpsc_state(q, LPSC_UART2_3), ==, ENABLE);
    qtest_quit(q);
}

/*
 * Smart-idle: held while a character is on the line and while received
 * data waits in the RX FIFO; acknowledged once RHR is read. An idle UART
 * is acknowledged at once.
 */
static void test_uart_smart_idle(void)
{
    QTestState *q = uart_start(IDLE_SMART);

    u_wr(q, THR, 0x5a);
    g_assert_cmphex(u_rd(q, LSR) & LSR_TEMT, ==, 0);
    lpsc_go(q, LPSC_UART2_3, DISABLE);
    assert_held(q, LPSC_UART2_3);
    qtest_clock_step(q, 1000 * 1000);
    g_assert_cmphex(u_rd(q, LSR) & (LSR_DR | LSR_TEMT), ==,
                    LSR_DR | LSR_TEMT);
    assert_held(q, LPSC_UART2_3);
    g_assert_cmphex(u_rd(q, RHR), ==, 0x5a);
    assert_moved(q, LPSC_UART2_3);

    lpsc_go(q, LPSC_UART2_3, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_UART2_3), ==, ENABLE);
    lpsc_go(q, LPSC_UART2_3, DISABLE);
    assert_moved(q, LPSC_UART2_3);
    qtest_quit(q);
}

/* ---- I2C ---- */

static uint32_t i_rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, I2C1 + off);
}

static void i_wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, I2C1 + off, v);
}

/* LPSC 46 in Enable; I2C1 at 100 kHz (96 MHz / 24, SCLL 53, SCLH 55) */
static QTestState *i2c_start(uint32_t idle)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    lpsc_go(q, LPSC_I2C1_3, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_I2C1_3), ==, ENABLE);
    i_wr(q, I_PSC, 23);
    i_wr(q, I_SCLL, 53);
    i_wr(q, I_SCLH, 55);
    i_wr(q, I_SYSC, idle);
    g_assert_cmphex(i_rd(q, I_SYSC), ==, idle);
    return q;
}

/* A one-byte write to an absent target: START, address, NACK, STOP */
static void i2c_xfer(QTestState *q)
{
    i_wr(q, I_SA, 0x7f);
    i_wr(q, I_CNT, 1);
    i_wr(q, I_CON, I_CON_START);
    g_assert_cmphex(i_rd(q, I_IRQSTATUS_RAW) & I_ST_BB, ==, I_ST_BB);
}

/* Force-idle: acknowledged at once, the bus busy or not */
static void test_i2c_force_idle(void)
{
    QTestState *q = i2c_start(IDLE_FORCE);

    i2c_xfer(q);
    lpsc_go(q, LPSC_I2C1_3, DISABLE);
    assert_moved(q, LPSC_I2C1_3);
    qtest_quit(q);
}

/* No-idle: never acknowledged; force-idle written: the LPSC moves */
static void test_i2c_no_idle(void)
{
    QTestState *q = i2c_start(IDLE_NO);

    lpsc_go(q, LPSC_I2C1_3, DISABLE);
    assert_held(q, LPSC_I2C1_3);
    qtest_clock_step(q, 1000 * 1000);
    assert_held(q, LPSC_I2C1_3);
    i_wr(q, I_SYSC, IDLE_FORCE);
    assert_moved(q, LPSC_I2C1_3);
    qtest_quit(q);
}

/*
 * Smart-idle: held while the controller holds the bus (BB 1); once the
 * NACK's STOP has released it, acknowledged. An idle controller is
 * acknowledged at once.
 */
static void test_i2c_smart_idle(void)
{
    QTestState *q = i2c_start(IDLE_SMART);

    i2c_xfer(q);
    lpsc_go(q, LPSC_I2C1_3, DISABLE);
    assert_held(q, LPSC_I2C1_3);
    qtest_clock_step(q, 2 * 1000 * 1000);
    g_assert_cmphex(i_rd(q, I_IRQSTATUS_RAW) & I_ST_BB, ==, 0);
    assert_moved(q, LPSC_I2C1_3);

    lpsc_go(q, LPSC_I2C1_3, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_I2C1_3), ==, ENABLE);
    lpsc_go(q, LPSC_I2C1_3, DISABLE);
    assert_moved(q, LPSC_I2C1_3);
    qtest_quit(q);
}

/* ---- MCAN: the wakeup paths with the PSC's request ---- */

static uint32_t can_rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void can_wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

static void can_config(QTestState *q, int n)
{
    can_wr(q, n, CCCR, INIT);
    can_wr(q, n, CCCR, INIT | CCE);
    can_wr(q, n, NBTP, NBTP_500K);
    can_wr(q, n, SIDFC, 0x0000);
    can_wr(q, n, XIDFC, 0x0200);
    can_wr(q, n, RXF0C, 0x0400 | 64 << 16);
    can_wr(q, n, RXF1C, 0x1600 | 64 << 16);
    can_wr(q, n, RXBC, 0x2800);
    can_wr(q, n, RXESC, 0x777);
    can_wr(q, n, TXEFC, 0x3a00 | 32 << 16);
    can_wr(q, n, TXBC, TXB_OFF | 32 << 24);
    can_wr(q, n, TXESC, 7);
    can_wr(q, n, CCCR, 0);
}

static void can_tx(QTestState *q, int n, uint32_t id)
{
    int put = (can_rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, id << 18);
    qtest_writel(q, a + 4, 4u << 16);
    qtest_writel(q, a + 8, 0);
    can_wr(q, n, TXBAR, 1u << put);
}

/* MCAN0 and MCAN1 on one can-bus, LPSCs 34/35 in Enable, both running */
static QTestState *can_start(const char *watch)
{
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus");

    if (watch) {
        qtest_irq_intercept_out_named(q, MCAN0_PATH, watch);
    }
    lpsc_go(q, LPSC_MCAN0, ENABLE);
    lpsc_go(q, LPSC_MCAN0 + 1, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    can_config(q, 0);
    can_config(q, 1);
    return q;
}

/*
 * Automatic wakeup: MCANSS_CTRL AUTOWAKEUP and
 * WAKEUPREQEN; the GO to Disable stops the idle node (CSR, INIT), the GO
 * back to Enable removes the request and the wrapper clears INIT itself:
 * the node sends again. With AUTOWAKEUP alone INIT stays (the model's
 * reading, HW-VERIFY in ti-mcanss.c).
 */
static void test_mcan_psc_autowakeup(void)
{
    static const struct {
        uint32_t ctrl;
        uint32_t cccr_after;
    } cases[] = {
        { DBGSUSP_FREE | AUTOWAKEUP | WAKEUPREQEN, 0 },
        { DBGSUSP_FREE | AUTOWAKEUP, INIT },
    };

    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        QTestState *q = can_start(NULL);

        qtest_writel(q, SS(0) + SS_CTRL, cases[i].ctrl);
        lpsc_go(q, LPSC_MCAN0, DISABLE);
        assert_moved(q, LPSC_MCAN0);
        g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
        lpsc_go(q, LPSC_MCAN0, ENABLE);
        g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
        g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==,
                        cases[i].cccr_after);
        if (!cases[i].cccr_after) {
            can_tx(q, 0, 0x200);
            qtest_clock_step(q, 2 * FRAME_4B_NS);
            g_assert_cmphex(can_rd(q, 0, TXBTO), ==, 1);
            g_assert_cmphex(can_rd(q, 1, RXF0S) & 0x7f, ==, 1);
        }
        qtest_quit(q);
    }
}

/*
 * Wakeup request (SP24, P11, O2): with WAKEUPREQEN, after the PSC's GO
 * has stopped MCAN0, a frame from MCAN1 raises "wakeup-req" (the frame is
 * not received); it stays up until the GO back to Enable removes the
 * request, then drops.
 */
static void test_mcan_psc_wakeup_req(void)
{
    QTestState *q = can_start("wakeup-req");

    qtest_writel(q, SS(0) + SS_CTRL, DBGSUSP_FREE | WAKEUPREQEN);
    lpsc_go(q, LPSC_MCAN0, DISABLE);
    assert_moved(q, LPSC_MCAN0);
    g_assert_false(qtest_get_irq(q, 0));
    can_tx(q, 1, 0x301);
    qtest_clock_step(q, FRAME_4B_NS / 2);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(can_rd(q, 0, RXF0S) & 0x7f, ==, 0);
    can_wr(q, 1, TXBCR, 0xffffffff);    /* nobody acked it: drop it */
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    lpsc_go(q, LPSC_MCAN0, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/uart/force-idle",
                   test_uart_force_idle);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/uart/no-idle",
                   test_uart_no_idle);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/uart/smart-idle",
                   test_uart_smart_idle);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/i2c/force-idle",
                   test_i2c_force_idle);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/i2c/no-idle", test_i2c_no_idle);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/i2c/smart-idle",
                   test_i2c_smart_idle);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/mcan/psc-autowakeup",
                   test_mcan_psc_autowakeup);
    qtest_add_func("/j784s4-uart-i2c-mcan-clkstop/mcan/psc-wakeup-req",
                   test_mcan_psc_wakeup_req);
    return g_test_run();
}
