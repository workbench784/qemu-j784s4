/*
 * QTests of the J784S4 MCANs' module reset from MAIN PSC0 (TRM SPRUJ52E
 * 5.3.2 Table 5-28: psc_mod_mnlp_main_mcanss_n drives the MCANSS's
 * mcanss_rst_mod_g_rst_n; 5.2.2 Table 5-11: LPSC 34-37 MCAN0-3, 38
 * MCAN4-9, 39 MCAN10-17) and of the wakeup request dropping on that reset
 * with the clock stop request still applied (12.4.4.3.3.8.3).
 * Behaviour rows in the project's docs tree: TRM 12.4.4.x MCAN rows
 * P7, P8, P11; TRM 12.4.4.
 *
 * A GO that takes an MCAN LPSC from Enable to SwRstDisable first raises
 * the clock stop request and waits for the acknowledge (graceful: the
 * pending frames go out), then the LPSC moves and its "lpsc-rst" pulse
 * resets the MCANSS: wrapper, core and message RAM (hw/arm/ti-j784s4.c
 * ti_j784s4_mcan_resets(), hw/net/can/ti-mcanss.c ti_mcanss_module_reset()).
 * Enable -> Disable -> Enable keeps the module out of reset: no reset.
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
#define LPSC_MCAN4_9    38
#define LPSC_MCAN10_17  39
#define SWRSTDISABLE    0
#define DISABLE         2
#define ENABLE          3

/* MCAN0-13: wrapper at 0x02700000 + n * 0x10000 (sheet 155) */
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
#define TXEFC           0xf0
#define INIT            0x1
#define CCE             0x2
#define CSA             0x8
#define CSR             0x10
#define CCCR_PWR        (CSR | CSA | CCE | INIT)
/* resets: MCANSS_CTRL 8h (DBGSUSP_FREE), MCAN_NBTP 06000A03h */
#define SS_CTRL_RESET   0x8
#define NBTP_RESET      0x06000a03
/* MCANSS_CTRL: 4 WAKEUPREQEN, 3 DBGSUSP_FREE */
#define WAKEUPREQEN     0x10
#define DBGSUSP_FREE    0x08
#define TXB_OFF         0x3b00
#define ELEM            72
#define SPARE_WORD      (TXB_OFF + 31 * ELEM)   /* Tx buffer 31: unused */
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
 * MCAN0's module reset (Table 5-28): Enable -> Disable -> Enable keeps
 * its registers and message RAM (P8: INIT stays for software to clear).
 * A GO to SwRstDisable with a frame pending waits for the graceful clock
 * stop (SP22, P7: the frame goes out whole, PD 1 busy until then), then
 * the reset: NBTP, MCANSS_CTRL and the message RAM back to reset, CSR and
 * INIT while the request stays applied; MCAN1 (LPSC 35) keeps its state.
 * Enable again: the request goes, INIT stays (reset value).
 */
static void test_lpsc_reset(void)
{
    QTestState *q = can_start(NULL);

    qtest_writel(q, SS(0) + SS_CTRL, DBGSUSP_FREE | WAKEUPREQEN);
    qtest_writel(q, MRAM(0) + SPARE_WORD, 0x12345678);

    /* Disable and back: no module reset */
    lpsc_go(q, LPSC_MCAN0, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, DISABLE);
    lpsc_go(q, LPSC_MCAN0, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    g_assert_cmphex(can_rd(q, 0, NBTP), ==, NBTP_500K);
    g_assert_cmphex(qtest_readl(q, SS(0) + SS_CTRL), ==,
                    DBGSUSP_FREE | WAKEUPREQEN);
    g_assert_cmphex(qtest_readl(q, MRAM(0) + SPARE_WORD), ==, 0x12345678);
    can_wr(q, 0, CCCR, 0);

    /* SwRstDisable with a frame pending: the clock stop first */
    can_tx(q, 0, 0x100);
    lpsc_go(q, LPSC_MCAN0, SWRSTDISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    g_assert_cmphex(ptstat(q), ==, 1u << PD_MCANSS);
    g_assert_cmphex(can_rd(q, 0, NBTP), ==, NBTP_500K);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(can_rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, SWRSTDISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);

    /* the module reset */
    g_assert_cmphex(can_rd(q, 0, NBTP), ==, NBTP_RESET);
    g_assert_cmphex(can_rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_cmphex(qtest_readl(q, SS(0) + SS_CTRL), ==, SS_CTRL_RESET);
    g_assert_cmphex(qtest_readl(q, MRAM(0) + SPARE_WORD), ==, 0);
    g_assert_cmphex(can_rd(q, 1, NBTP), ==, NBTP_500K);

    lpsc_go(q, LPSC_MCAN0, ENABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, ENABLE);
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    qtest_quit(q);
}

/*
 * The shared LPSCs: SwRstDisable of LPSC 38 resets MCAN4 and MCAN9 (all
 * of MCAN4-9), not MCAN10 (LPSC 39).
 */
static void test_lpsc_reset_shared(void)
{
    static const int nodes[] = { 4, 9, 10 };
    QTestState *q = qtest_init("-machine j784s4-evm");

    lpsc_go(q, LPSC_MCAN4_9, ENABLE);
    lpsc_go(q, LPSC_MCAN10_17, ENABLE);
    for (int i = 0; i < ARRAY_SIZE(nodes); i++) {
        can_wr(q, nodes[i], CCCR, INIT);
        can_wr(q, nodes[i], CCCR, INIT | CCE);
        can_wr(q, nodes[i], NBTP, NBTP_500K);
        g_assert_cmphex(can_rd(q, nodes[i], NBTP), ==, NBTP_500K);
    }
    lpsc_go(q, LPSC_MCAN4_9, SWRSTDISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN4_9), ==, SWRSTDISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    lpsc_go(q, LPSC_MCAN4_9, ENABLE);
    g_assert_cmphex(can_rd(q, 4, NBTP), ==, NBTP_RESET);
    g_assert_cmphex(can_rd(q, 9, NBTP), ==, NBTP_RESET);
    g_assert_cmphex(can_rd(q, 4, CCCR) & CCCR_PWR, ==, INIT);
    g_assert_cmphex(can_rd(q, 10, NBTP), ==, NBTP_500K);
    g_assert_cmphex(can_rd(q, 10, CCCR) & CCCR_PWR, ==, INIT | CCE);
    qtest_quit(q);
}

/*
 * P11 (12.4.4.3.3.8.3): with WAKEUPREQEN, MCAN0 stopped by the GO to
 * Disable, a frame from MCAN1 raises "wakeup-req"; the GO to SwRstDisable
 * (the module reset, the clock stop request still applied) drops it.
 */
static void test_wakeup_module_reset(void)
{
    QTestState *q = can_start("wakeup-req");

    qtest_writel(q, SS(0) + SS_CTRL, DBGSUSP_FREE | WAKEUPREQEN);
    lpsc_go(q, LPSC_MCAN0, DISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, DISABLE);
    g_assert_false(qtest_get_irq(q, 0));
    can_tx(q, 1, 0x301);
    qtest_clock_step(q, FRAME_4B_NS / 2);
    g_assert_true(qtest_get_irq(q, 0));
    can_wr(q, 1, TXBCR, 0xffffffff);    /* nobody acked it: drop it */
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_true(qtest_get_irq(q, 0));

    lpsc_go(q, LPSC_MCAN0, SWRSTDISABLE);
    g_assert_cmphex(lpsc_state(q, LPSC_MCAN0), ==, SWRSTDISABLE);
    g_assert_cmphex(ptstat(q), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_cmphex(qtest_readl(q, SS(0) + SS_CTRL), ==, SS_CTRL_RESET);

    lpsc_go(q, LPSC_MCAN0, ENABLE);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(can_rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-model-trm-mcan/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-model-trm-mcan/lpsc-reset-shared",
                   test_lpsc_reset_shared);
    qtest_add_func("/j784s4-model-trm-mcan/wakeup-module-reset",
                   test_wakeup_module_reset);
    return g_test_run();
}
