/*
 * J784S4 HFOSC0 clock loss, PLL lock loss and the PLLs over a warm reset
 *
 * TRM SPRUJ52E 5.4.7.2 (HFOSC0 clock loss detection, Figure 5-14), Table
 * 5-41 and sheet 76 MCU_PLL_CLKSEL[8] CLKLOSS_SWTCH_EN: the bit enables
 * the switch of MCU PLL0-2 to CLK_12M_RC when HFOSC0 stops, it selects
 * nothing while HFOSC0 runs. 5.4.8.4.1.2.2: the PLL lock signal goes to
 * an ESM (appendix: MCU PLL n MCU_ESM0 level event n, MAIN PLL n ESM0
 * level event n). 5.3.8 Tables 5-32/5-33 and sheet 76 *_PLL*_CLKSEL
 * BYPASS_SW_OVRD (31) / BYP_WARM_RST (23): a warm reset resets no PLL,
 * sets BYP_WARM_RST of the PLLs it bypasses, which with BYPASS_SW_OVRD
 * keep them in bypass until software clears the bit.
 *
 * A PLL whose reference returns (HFOSC0 back, the MCU PLLs on the RC
 * oscillator) locks again after 128 FPFD cycles (ti-k3-pll.c, 6.7 us at
 * 19.2 MHz): relock() steps the virtual clock past that.
 *
 * The board's HFOSC0 stops with qom-set /machine/soc hfosc0-stopped.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "j784s4-tisci.h"

#define WKUP_MMR            0x43000000ULL
#define RESET_SRC_STAT      (WKUP_MMR + 0x50)
#define MCU_PLL_CLKSEL      (WKUP_MMR + 0x8050)
#define MAIN_PLL_CLKSEL(n)  (WKUP_MMR + 0x8080 + 4 * (n))
#define MAIN_WARM_RST_CTRL  (WKUP_MMR + 0x18174)
#define MCU_WARM_RST_CTRL   (WKUP_MMR + 0x1817c)
#define CLKLOSS_SWTCH_EN    (1u << 8)
#define BYP_WARM_RST        (1u << 23)
#define BYPASS_SW_OVRD      (1u << 31)

#define MCU_PLL(n)          (0x40d00000ULL + (n) * 0x1000)
#define MAIN_PLL(n)         (0x00680000ULL + (n) * 0x1000)
#define PLL_KICK0           0x10
#define PLL_KICK1           0x14
#define PLL_STAT            0x24
#define PLL_HSDIV0          0x80

#define WKUP_ESM            0x42080000ULL
#define MCU_ESM             0x40800000ULL
#define MAIN_ESM            0x00700000ULL
#define ESM_EN              0x08
#define ESM_LOW_PRI         0x20
#define ESM_LOW             0x28
#define ESM_PIN_STS         0x44
#define GRP(g, r)           (0x400 + (g) * 0x20 + (r))
#define RAW                 0x00
#define STS                 0x04
#define INTR_EN_SET         0x08
#define PIN_EN_SET          0x14
#define WKUP_ESM_CLKLOSS    (1u << 0)   /* WKUP_ESM0 level event 0 */

/*
 * TISCI clocks: MCU_SYSCLK0 / 2, GTC, UART0, TIMER8 (MAIN PLL1), MCSPI0
 * CLKSPIREF (MAIN PLL0 HSDIV5, no mux: a MAIN reset leaves it on PLL0)
 */
#define MCU_SYSCLK0_DIV2(q) tisci_get((q), TISCI_GET_FREQ, 63, 19)
#define GTC_CLK(q)          tisci_get((q), TISCI_GET_FREQ, 61, 0)
#define UART0_FCLK(q)       tisci_get((q), TISCI_GET_FREQ, 146, 0)
#define TIMER8_PLL1(q)      tisci_get((q), TISCI_GET_FREQ, 105, 12)
#define MCSPI0_PLL0(q)      tisci_get((q), TISCI_GET_FREQ, 376, 0)

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static void set_hfosc0_stopped(QTestState *qts, bool stopped)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', "
                         "'property': 'hfosc0-stopped', 'value': %i } }",
                         stopped);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static uint32_t wait_src(QTestState *qts, uint32_t bits)
{
    uint32_t v = 0;

    for (int i = 0; i < 200; i++) {
        v = qtest_readl(qts, RESET_SRC_STAT);
        if ((v & bits) == bits) {
            break;
        }
        g_usleep(10 * 1000);
    }
    return v;
}

static bool pll_locked(QTestState *qts, uint64_t pll)
{
    return qtest_readl(qts, pll + PLL_STAT) & 1;
}

/* Past a PLL's lock window: 128 FPFD cycles of 19.2 MHz, 6.7 us. */
static void relock(QTestState *qts)
{
    qtest_clock_step(qts, 20 * 1000);
}

/* CLKLOSS_SWTCH_EN set with HFOSC0 running: nothing changes. */
static void test_switch_enable(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, MCU_PLL_CLKSEL), ==, 0x00800000);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    qtest_writel(qts, MCU_PLL_CLKSEL, CLKLOSS_SWTCH_EN);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL_CLKSEL), ==, CLKLOSS_SWTCH_EN);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    g_assert_true(pll_locked(qts, MCU_PLL(0)));
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(0, RAW)) & 7, ==, 0);
    qtest_quit(qts);
}

/*
 * HFOSC0 stops with the switch enabled: the MCU PLLs relock on the RC
 * oscillator (12.5 MHz) after one lock loss each (MCU_ESM0 0-2); the MAIN
 * PLLs on HFOSC0 lose their reference (ESM0 event n, LOCK 0, 0 Hz) and
 * those on HFOSC1 run on. HFOSC0 back: all as before.
 */
static void test_loss_switched(void)
{
    QTestState *qts = start();
    uint64_t gtc = GTC_CLK(qts);    /* MAIN PLL0 HSDIV6 as reset */
    uint64_t hz;

    g_assert_cmpuint(gtc, !=, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(0, RAW)) & 7, ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(0, RAW)), ==, 0);
    qtest_writel(qts, MCU_PLL_CLKSEL, CLKLOSS_SWTCH_EN);
    set_hfosc0_stopped(qts, true);
    /* relocking, BYP_ON_LOCKLOSS set: FREF (the RC, 12.5 MHz) meanwhile */
    g_assert_false(pll_locked(qts, MCU_PLL(0)));
    hz = MCU_SYSCLK0_DIV2(qts);
    g_assert_cmpuint(hz, >, 0);
    g_assert_cmpuint(hz, <=, 12500000);
    relock(qts);
    g_assert_true(pll_locked(qts, MCU_PLL(0)));
    hz = MCU_SYSCLK0_DIV2(qts);
    g_assert_cmpuint(hz, >, 325000000);     /* 500 MHz * 12.5 / 19.2 */
    g_assert_cmpuint(hz, <, 326000000);
    g_assert_true(pll_locked(qts, MCU_PLL(1)));
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(0, RAW)) & 7, ==, 7);
    /* the relock is over: a clear stays clear */
    qtest_writel(qts, MCU_ESM + GRP(0, STS), 7);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(0, RAW)) & 7, ==, 0);
    /* MAIN PLL0 (GTC) and PLL1 (UART0) on HFOSC0: no reference */
    g_assert_false(pll_locked(qts, MAIN_PLL(0)));
    g_assert_false(pll_locked(qts, MAIN_PLL(1)));
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(0, RAW)) & 3, ==, 3);
    g_assert_cmpuint(GTC_CLK(qts), ==, 0);
    g_assert_cmpuint(UART0_FCLK(qts), ==, 0);
    /* PLL1 moved to HFOSC1 is no longer on the stopped clock */
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), 1);
    relock(qts);
    g_assert_true(pll_locked(qts, MAIN_PLL(1)));
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), 0);
    g_assert_false(pll_locked(qts, MAIN_PLL(1)));

    set_hfosc0_stopped(qts, false);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    g_assert_false(pll_locked(qts, MAIN_PLL(0)));   /* relocking */
    relock(qts);
    g_assert_true(pll_locked(qts, MAIN_PLL(0)));
    g_assert_cmpuint(GTC_CLK(qts), ==, gtc);
    g_assert_cmpuint(UART0_FCLK(qts), !=, 0);
    qtest_writel(qts, MAIN_ESM + GRP(0, STS), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(0, RAW)), ==, 0);
    qtest_quit(qts);
}

/*
 * HFOSC0 stops without the switch: the MCU PLLs stay unlocked, their
 * lock-loss event stays up and reaches MCU_SAFETY_ERRORn through
 * MCU_ESM0's pin and WKUP_ESM0 event 63 where software routes it.
 */
static void test_loss_unswitched(void)
{
    QTestState *qts = start();

    qtest_writel(qts, MCU_ESM + GRP(0, PIN_EN_SET), 1);         /* PLL0 */
    qtest_writel(qts, MCU_ESM + ESM_EN, 0xf);
    qtest_writel(qts, WKUP_ESM + GRP(1, PIN_EN_SET), 1u << 31); /* 63 */
    qtest_writel(qts, WKUP_ESM + ESM_EN, 0xf);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_PIN_STS), ==, 1);

    set_hfosc0_stopped(qts, true);
    g_assert_false(pll_locked(qts, MCU_PLL(0)));
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(0, RAW)) & 7, ==, 7);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + ESM_PIN_STS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(1, RAW)), ==, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_PIN_STS), ==, 0);
    /* armed now: the MCU PLLs switch to the RC oscillator and relock */
    qtest_writel(qts, MCU_PLL_CLKSEL, CLKLOSS_SWTCH_EN);
    relock(qts);
    g_assert_true(pll_locked(qts, MCU_PLL(0)));
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), >, 325000000);
    qtest_quit(qts);
}

/*
 * 5.4.7.2: HFOSC0's stop is reported to WKUP_ESM0 whatever
 * CLKLOSS_SWTCH_EN says; WKUP_ESM0 can interrupt WKUP_DMSC0 and the MCU
 * R5FSS (its low-priority interrupt, MCU R5 VIM 98) and drives
 * MCU_SAFETY_ERRORn low once the event is routed to the pin. The event
 * number is not TI's (HW-VERIFY(safety) in hw/arm/ti-j784s4.c): level
 * event 0, high while HFOSC0 is stopped.
 */
static void test_wkup_esm_event(void)
{
    QTestState *qts = start();

    qtest_writel(qts, WKUP_ESM + GRP(0, INTR_EN_SET), WKUP_ESM_CLKLOSS);
    qtest_writel(qts, WKUP_ESM + GRP(0, PIN_EN_SET), WKUP_ESM_CLKLOSS);
    qtest_writel(qts, WKUP_ESM + ESM_EN, 0xf);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) &
                    WKUP_ESM_CLKLOSS, ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_LOW_PRI), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_PIN_STS), ==, 1);

    /* unswitched: the event, the MCU's interrupt, the pin low */
    set_hfosc0_stopped(qts, true);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) &
                    WKUP_ESM_CLKLOSS, ==, WKUP_ESM_CLKLOSS);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, STS)) &
                    WKUP_ESM_CLKLOSS, ==, WKUP_ESM_CLKLOSS);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_LOW_PRI), ==, 0xffff0000);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_LOW) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_PIN_STS), ==, 0);
    /* a level: cleared while HFOSC0 is still stopped, it sets again */
    qtest_writel(qts, WKUP_ESM + GRP(0, STS), WKUP_ESM_CLKLOSS);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) &
                    WKUP_ESM_CLKLOSS, ==, WKUP_ESM_CLKLOSS);
    /* HFOSC0 back: the event clears and stays clear */
    set_hfosc0_stopped(qts, false);
    relock(qts);
    qtest_writel(qts, WKUP_ESM + GRP(0, STS), WKUP_ESM_CLKLOSS);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) &
                    WKUP_ESM_CLKLOSS, ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_LOW_PRI), ==, 0xffffffff);

    /* with the switch armed the loss is reported the same */
    qtest_writel(qts, MCU_PLL_CLKSEL, CLKLOSS_SWTCH_EN);
    set_hfosc0_stopped(qts, true);
    relock(qts);
    g_assert_true(pll_locked(qts, MCU_PLL(0)));
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) &
                    WKUP_ESM_CLKLOSS, ==, WKUP_ESM_CLKLOSS);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ESM_LOW_PRI), ==, 0xffff0000);

    /* a system reset clears the ESM; the stopped HFOSC0 sets it again */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)) &
                    WKUP_ESM_CLKLOSS, ==, WKUP_ESM_CLKLOSS);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, INTR_EN_SET)), ==, 0);
    qtest_quit(qts);
}

/*
 * BYPASS_SW_OVRD with BYP_WARM_RST holds a PLL in bypass (FREF out);
 * the reset-isolated MAIN PLLs (1-3, 16, 17, 19) ignore the bits.
 */
static void test_warm_bypass_bits(void)
{
    QTestState *qts = start();
    uint64_t gtc, hz;

    /* GTC_CLK on MAIN PLL0 HSDIV6 (parent 2), as TI's R5 SPL sets it */
    g_assert_true(tisci_set_parent(qts, 61, 0, 2));
    gtc = GTC_CLK(qts);

    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    /* reset value 800000h: BYP_WARM_RST set, the override off */
    qtest_writel(qts, MCU_PLL_CLKSEL, BYPASS_SW_OVRD | BYP_WARM_RST);
    hz = MCU_SYSCLK0_DIV2(qts);
    g_assert_cmpuint(hz, >, 0);
    g_assert_cmpuint(hz, <=, 19200000);
    g_assert_true(pll_locked(qts, MCU_PLL(0)));
    qtest_writel(qts, MCU_PLL_CLKSEL, BYPASS_SW_OVRD);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);

    g_assert_cmpuint(GTC_CLK(qts), ==, gtc);
    g_assert_cmpuint(TIMER8_PLL1(qts), ==, 192000000);
    qtest_writel(qts, MAIN_PLL_CLKSEL(0), BYPASS_SW_OVRD | BYP_WARM_RST);
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), BYPASS_SW_OVRD | BYP_WARM_RST);
    g_assert_cmpuint(GTC_CLK(qts), ==, 19200000);   /* FREF, HSDIV6 out */
    g_assert_cmpuint(TIMER8_PLL1(qts), ==, 192000000);
    qtest_writel(qts, MAIN_PLL_CLKSEL(0), BYPASS_SW_OVRD);
    g_assert_cmpuint(GTC_CLK(qts), ==, gtc);
    qtest_quit(qts);
}

/*
 * Over a warm reset: the selects are kept, BYP_WARM_RST set in the PLLs
 * the reset bypasses (a MAIN warm reset: the MAIN ones only) and cleared
 * in the reset-isolated ones; the PLLs keep their programming. A
 * power-on reset puts everything back. MAIN PLL0 is watched through
 * MCSPI0's CLKSPIREF (HSDIV5): the GTC's mux (CTRL_MMR0 GTC_CLKSEL) and
 * its TISCI parent are reset with the MAIN domain.
 */
static void test_warm_reset(void)
{
    QTestState *qts = start();
    uint32_t pll14_hsdiv0 = qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0);
    uint64_t spi = MCSPI0_PLL0(qts);

    g_assert_cmpuint(spi, !=, 0);
    g_assert_cmpuint(spi, !=, 19200000);
    qtest_writel(qts, MCU_PLL_CLKSEL, BYPASS_SW_OVRD);
    qtest_writel(qts, MAIN_PLL_CLKSEL(0), BYPASS_SW_OVRD);
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), BYP_WARM_RST);
    qtest_writel(qts, MAIN_PLL(14) + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, MAIN_PLL(14) + PLL_KICK1, 0xd172bc5a);
    qtest_writel(qts, MAIN_PLL(14) + PLL_HSDIV0, 0x8005);
    g_assert_cmpuint(MCSPI0_PLL0(qts), ==, spi);

    /* SW_MAIN_WARMRST */
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, 2), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL_CLKSEL), ==, BYPASS_SW_OVRD);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(0)), ==,
                    BYPASS_SW_OVRD | BYP_WARM_RST);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0), ==, 0x8005);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    g_assert_cmpuint(MCSPI0_PLL0(qts), ==, 19200000);  /* FREF */
    qtest_writel(qts, MAIN_PLL_CLKSEL(0), BYPASS_SW_OVRD);
    g_assert_cmpuint(MCSPI0_PLL0(qts), ==, spi);

    /* SW_MCU_WARMRST: the whole device */
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), BYP_WARM_RST);
    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, 1), ==, 3);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL_CLKSEL), ==,
                    BYPASS_SW_OVRD | BYP_WARM_RST);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(0)), ==,
                    BYPASS_SW_OVRD | BYP_WARM_RST);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0), ==, 0x8005);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), <=, 19200000);
    g_assert_cmpuint(MCSPI0_PLL0(qts), ==, 19200000);
    qtest_writel(qts, MCU_PLL_CLKSEL, BYPASS_SW_OVRD);
    qtest_writel(qts, MAIN_PLL_CLKSEL(0), BYPASS_SW_OVRD);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    g_assert_cmpuint(MCSPI0_PLL0(qts), ==, spi);

    /* MCU_PORz */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL_CLKSEL), ==, 0x00800000);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(0)), ==, 0x00800000);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0), ==,
                    pll14_hsdiv0);
    g_assert_cmpuint(MCU_SYSCLK0_DIV2(qts), ==, 500000000);
    g_assert_cmpuint(MCSPI0_PLL0(qts), ==, spi);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-clkloss/switch-enable", test_switch_enable);
    qtest_add_func("/j784s4-clkloss/loss-switched", test_loss_switched);
    qtest_add_func("/j784s4-clkloss/loss-unswitched", test_loss_unswitched);
    qtest_add_func("/j784s4-clkloss/wkup-esm-event", test_wkup_esm_event);
    qtest_add_func("/j784s4-clkloss/warm-bypass-bits",
                   test_warm_bypass_bits);
    qtest_add_func("/j784s4-clkloss/warm-reset", test_warm_reset);
    return g_test_run();
}
