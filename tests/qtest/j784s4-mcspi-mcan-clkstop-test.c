/*
 * QTests of the J784S4 clock stop handshake between MAIN PSC0 and the
 * modules of its PD_mcanss LPSCs: the McSPI idle modes (TRM SPRUJ52E
 * 12.1.5.3.9.2, 12.1.5.3.9.2.1: SYSCONFIG.SIDLEMODE force / no / smart)
 * and the MCAN's graceful clock stop (12.4.4.3.3.8, 12.4.4.3.3.8.1).
 *
 * A GO that takes LPSC 41 (MCSPI0-3) or 34 (MCAN0) from Enable to Disable
 * raises the clock stop request of its modules; the LPSC moves once all
 * acknowledge, PTSTAT shows PD 1 busy until then (hw/misc/ti-k3-psc.c).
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
#define LPSC_MCSPI0_3   41

#define ENABLE          3
#define DISABLE         2

/* McSPI (sheet 157) */
#define SPI(n)          (0x02100000ULL + 0x10000ULL * (n))
#define SPI0_PATH       "/machine/soc/main_spi0"
#define HL_SYSCONFIG    0x010
#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define MODULCTRL       0x128
#define CHCONF0         0x12c
#define CHCTRL0         0x134
#define MOD_SINGLE      (1u << 0)
#define WL8             (7u << 7)
#define PINS            (3u << 17)
#define DMAW            (1u << 14)
#define I_TXE0          (1u << 0)
/* SYSCONFIG: AUTOIDLE 1, ENAWAKEUP 1 as reset; SIDLEMODE 4:3 */
#define SYSC_FORCE      0x05
#define SYSC_NOIDLE     0x0d
#define SYSC_SMART      0x15
/* HL_SYSCONFIG.IDLEMODE (bits 3:2, sheet 157): force, no, smart */
#define HL_FORCE        0x0
#define HL_NOIDLE       0x4
#define HL_SMART        0x8

/* MCAN0 (sheet 155) */
#define MCAN0_PATH      "/machine/soc/main-mcan0"
#define SS(n)           (0x02700000ULL + (n) * 0x10000ULL)
#define CORE(n)         (SS(n) + 0x1000)
#define MRAM(n)         (SS(n) + 0x8000)
#define CCCR            0x18
#define NBTP            0x1c
#define SIDFC           0x84
#define XIDFC           0x88
#define RXF0C           0xa0
#define RXF1C           0xb0
#define RXBC            0xac
#define RXESC           0xbc
#define TXBC            0xc0
#define TXFQS           0xc4
#define TXESC           0xc8
#define TXBRP           0xcc
#define TXBAR           0xd0
#define TXEFC           0xf0
#define INIT            0x1
#define CCE             0x2
#define CSA             0x8
#define CSR             0x10
#define CCCR_PWR        (CSR | CSA | CCE | INIT)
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

static uint32_t spi_rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, SPI(n) + off);
}

static void spi_wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, SPI(n) + off, v);
}

/*
 * LPSC 41 in Enable; MCSPI0 controller, CH0 on: TX0_EMPTY up. @line: the
 * MCSPI0 output to watch as qtest irq 0 (intercepted before it rises).
 * HL_SYSCONFIG.IDLEMODE is force-idle with SYSCONFIG force-idle, else
 * smart-idle as at reset (the acknowledge needs both: test_hl_idlemode).
 */
static QTestState *spi_start(uint32_t sysconfig, uint32_t irqenable,
                             uint32_t chconf_extra, const char *line)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    if (line) {
        qtest_irq_intercept_out_named(q, SPI0_PATH, line);
    }

    lpsc_go(q, LPSC_MCSPI0_3, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    spi_wr(q, 0, HL_SYSCONFIG,
           sysconfig == SYSC_FORCE ? HL_FORCE : HL_SMART);
    spi_wr(q, 0, SYSCONFIG, sysconfig);
    spi_wr(q, 0, MODULCTRL, MOD_SINGLE);
    spi_wr(q, 0, CHCONF0, PINS | WL8 | chconf_extra);
    spi_wr(q, 0, IRQENABLE, irqenable);
    spi_wr(q, 0, CHCTRL0, 1);
    g_assert_cmphex(spi_rd(q, 0, IRQSTATUS) & I_TXE0, ==, I_TXE0);
    return q;
}

/*
 * Force-idle: the request is acknowledged at once with
 * the interrupt pending; the interrupt line drops, IRQSTATUS keeps its
 * bit; the request removed (Enable again), the line comes back.
 */
static void test_force_idle(void)
{
    QTestState *q = spi_start(SYSC_FORCE, I_TXE0, 0, "sysbus-irq");

    g_assert_true(qtest_get_irq(q, 0));
    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(spi_rd(q, 0, IRQSTATUS) & I_TXE0, ==, I_TXE0);
    lpsc_go(q, LPSC_MCSPI0_3, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* Force-idle drops a raised DMA write request too (S3, M9) */
static void test_force_idle_dma(void)
{
    QTestState *q = spi_start(SYSC_FORCE, 0, DMAW, "dma-tx");

    g_assert_true(qtest_get_irq(q, 0));
    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_false(qtest_get_irq(q, 0));
    lpsc_go(q, LPSC_MCSPI0_3, ENABLE);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * No-idle: never acknowledged; the LPSC stays in Enable with
 * PD 1 busy in PTSTAT. SIDLEMODE then set to force-idle: acknowledged,
 * the LPSC moves. A GO back to Enable withdraws a waiting request.
 */
static void test_no_idle(void)
{
    QTestState *q = spi_start(SYSC_NOIDLE, 0, 0, NULL);

    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    qtest_clock_step(q, 1000 * 1000);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    spi_wr(q, 0, SYSCONFIG, SYSC_FORCE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);

    lpsc_go(q, LPSC_MCSPI0_3, ENABLE);
    spi_wr(q, 0, SYSCONFIG, SYSC_NOIDLE);
    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    lpsc_go(q, LPSC_MCSPI0_3, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    qtest_quit(q);
}

/*
 * Smart-idle (the reset SIDLEMODE): acknowledged only once no enabled
 * interrupt is pending; the channel disabled and the event cleared, the
 * LPSC moves.
 */
static void test_smart_idle(void)
{
    QTestState *q = spi_start(SYSC_SMART, I_TXE0, 0, NULL);

    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    spi_wr(q, 0, CHCTRL0, 0);
    spi_wr(q, 0, IRQSTATUS, I_TXE0);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    qtest_quit(q);
}

/*
 * CLOCKACTIVITY and AUTOIDLE (SYSCONFIG 9:8 and 0): local power
 * management of clock activity is not supported on this device (TRM
 * 12.1.5.1.2), so in smart-idle the acknowledge still waits for every
 * pending activity whatever CLOCKACTIVITY says (3: both clocks kept),
 * and AUTOIDLE 0 changes nothing either; both fields read back as
 * written.
 */
static void test_clockactivity(void)
{
    QTestState *q = spi_start(SYSC_SMART, I_TXE0, 0, NULL);
    uint32_t sysc = (SYSC_SMART & ~1u) | (3u << 8);

    spi_wr(q, 0, SYSCONFIG, sysc);
    g_assert_cmphex(spi_rd(q, 0, SYSCONFIG), ==, sysc);
    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    qtest_clock_step(q, 1000 * 1000);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    spi_wr(q, 0, SYSCONFIG, (SYSC_SMART & ~1u) | (1u << 8));
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    spi_wr(q, 0, SYSCONFIG, SYSC_SMART | (2u << 8));
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    spi_wr(q, 0, CHCTRL0, 0);
    spi_wr(q, 0, IRQSTATUS, I_TXE0);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    qtest_quit(q);
}

/*
 * HL_SYSCONFIG.IDLEMODE: it gates the acknowledge as SIDLEMODE
 * does, and both must allow it. SYSCONFIG force-idle with HL no-idle:
 * held; HL smart-idle: held while the enabled interrupt is pending, the
 * LPSC moves once it is cleared. HL force-idle with SYSCONFIG no-idle:
 * held; SYSCONFIG force-idle: acknowledged.
 */
static void test_hl_idlemode(void)
{
    QTestState *q = spi_start(SYSC_FORCE, I_TXE0, 0, NULL);

    g_assert_cmphex(spi_rd(q, 0, HL_SYSCONFIG), ==, HL_FORCE);
    spi_wr(q, 0, HL_SYSCONFIG, HL_NOIDLE);
    g_assert_cmphex(spi_rd(q, 0, HL_SYSCONFIG), ==, HL_NOIDLE);
    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    spi_wr(q, 0, HL_SYSCONFIG, HL_SMART);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    spi_wr(q, 0, CHCTRL0, 0);
    spi_wr(q, 0, IRQSTATUS, I_TXE0);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);

    lpsc_go(q, LPSC_MCSPI0_3, ENABLE);
    spi_wr(q, 0, HL_SYSCONFIG, HL_FORCE);
    spi_wr(q, 0, SYSCONFIG, SYSC_NOIDLE);
    lpsc_go(q, LPSC_MCSPI0_3, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    spi_wr(q, 0, SYSCONFIG, SYSC_FORCE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCSPI0_3), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    qtest_quit(q);
}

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

/*
 * MCAN0 (graceful clock stop): with a frame pending
 * on the bus the GO to Disable waits (CSR reads 1, PD 1 busy); once the
 * frames are out and the bus idle, INIT and the acknowledge: the LPSC
 * moves. Enable again: the request goes, CSR drops, INIT stays until
 * software clears it (P8, no AUTOWAKEUP). An idle node is acknowledged
 * at once.
 */
static void test_mcan_psc(void)
{
    QTestState *q = qtest_init("-object can-bus,id=canbus "
                               "-machine j784s4-evm,mcan-main0-bus=canbus,"
                               "mcan-main1-bus=canbus");

    lpsc_go(q, LPSC_MCAN0, ENABLE);
    lpsc_go(q, LPSC_MCAN0 + 1, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    can_config(q, 0);
    can_config(q, 1);
    can_tx(q, 0, 0x100);
    can_tx(q, 0, 0x101);
    lpsc_go(q, LPSC_MCAN0, DISABLE);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, CSR);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(can_rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, DISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    lpsc_go(q, LPSC_MCAN0, ENABLE);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    can_wr(q, 0, CCCR, 0);
    lpsc_go(q, LPSC_MCAN0, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, DISABLE);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/spi/force-idle",
                   test_force_idle);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/spi/force-idle-dma",
                   test_force_idle_dma);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/spi/no-idle", test_no_idle);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/spi/smart-idle",
                   test_smart_idle);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/spi/hl-idlemode",
                   test_hl_idlemode);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/spi/clockactivity",
                   test_clockactivity);
    qtest_add_func("/j784s4-mcspi-mcan-clkstop/mcan/psc-graceful",
                   test_mcan_psc);
    return g_test_run();
}
