/*
 * QTest: single J784S4 cases (ESM, timer routing, PSI-L pairing) on the
 * j784s4-evm machine
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One case per behaviour that was modelled but had no case:
 *  - /j784s4-esm-timer-psil/esm0-pwm-pmic: TRM 12.10.2 (TRM
 *    SPRUJ52E 12.10.2.3.4): ESM0's error pin in PWM mode into PMIC-A's
 *    ESM_SoC PWM monitor;
 *  - /j784s4-esm-timer-psil/timer-main2mcu: TIMER0-19 into
 *    MAIN2MCU_LVL_INTRTR0 IN_108-127;
 *  - /j784s4-esm-timer-psil/psil-pair-cross-navss: TRM 5.5
 *    (TRM 5.5.26.2.2): a channel thread of one NAVSS paired with a
 *    thread of the other, by the pairing registers.
 * Expectations from TI's documents only; each case names them.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define US                  ((int64_t)1000)

/* ------------------------------------------------------------------ */
/*
 * T41.  TRM 12.10.2.3.4: in PWM mode the error pin toggles while there is
 * no error and "stops toggling and remains constant until the error is
 * cleared"; an external device watching the toggles sees the error. On
 * the EVM that device is PMIC-A (TPS6594-Q1): SOC_SAFETY_ERRORn, ESM0's
 * pin (TRM 5.5.14.3), is its nERR_SoC (SLVUCI2A Table 2-5). Its ESM_SoC in
 * PWM mode (data sheet SLVSEA7B 8.3.12.1.2, ESM_SOC_MODE = 1): a pulse
 * inside the HMIN/HMAX and LMIN/LMAX thresholds (15 us x (n + 1)) is good,
 * a level held past its maximum is a bad event (ESM_SOC_ERR_CNT + 2, "Each
 * time the signal further exceeds the maximum threshold, the ESM detects
 * a bad event"), a good pulse pair counts down by 1, and a count above
 * ESM_SOC_ERR_CNT_TH starts the error handling (ESM_SOC_PIN_INT).
 *
 * ESM0 runs on MAIN_SYSCLK0 / 4, 125 MHz: high 12500 clocks (100 us), low
 * 25000 (200 us). PMIC: high 60-150 us, low 150-300 us, threshold 5, both
 * delays at their maximum (0xff x 2.048 ms: no reset within the case).
 */
#define MAIN_ESM            0x00700000ULL
#define ESM_PIN_CTRL        0x40
#define ESM_PIN_STS         0x44
#define ESM_PIN_CNTR_PRE    0x4c
#define ESM_PWMH_PRE        0x54
#define ESM_PWML_PRE        0x5c
#define ESM_GRP0_RAW        0x400
#define ESM_GRP0_STS        0x404
#define ESM_GRP0_PIN_EN_SET 0x414
#define ESM_EVENT           (1u << 5)

#define WKUP_I2C0           0x42120000ULL   /* PMIC-A, 0x48 */
#define I2C_SYSC            0x10
#define I2C_IRQSTATUS_RAW   0x24
#define I2C_SYSS            0x90
#define I2C_CNT             0x98
#define I2C_DATA            0x9c
#define I2C_CON             0xa4
#define I2C_SA              0xac
#define I2C_SYSC_SRST       (1 << 1)
#define I2C_STAT_NACK       (1 << 1)
#define I2C_CON_EN          (1 << 15)
#define I2C_CON_MST         (1 << 10)
#define I2C_CON_TRX         (1 << 9)
#define I2C_CON_STP         (1 << 1)
#define I2C_CON_STT         (1 << 0)

#define PMIC                0x48
#define PM_MASK_ESM         0x59
#define PM_INT_STARTUP      0x65
#define PM_INT_MISC         0x66
#define PM_INT_ESM          0x6c
#define PM_NSLEEP_TRIGGERS  0x86
#define PM_ESM_MCU_ERR_CNT  0x97
#define PM_ESM_SOC_START    0x98
#define PM_ESM_SOC_DELAY1   0x99
#define PM_ESM_SOC_DELAY2   0x9a
#define PM_ESM_SOC_MODE     0x9b
#define PM_ESM_SOC_HMAX     0x9c
#define PM_ESM_SOC_HMIN     0x9d
#define PM_ESM_SOC_LMAX     0x9e
#define PM_ESM_SOC_LMIN     0x9f
#define PM_ESM_SOC_ERR_CNT  0xa0
#define PM_ESM_SOC_INTS     0x07            /* RST, FAIL, PIN */
#define PM_ESM_SOC_PIN_INT  0x01
#define PM_ESM_TH           5

static bool pm_tx(QTestState *q, const uint8_t *b, int n, bool stop)
{
    qtest_writew(q, WKUP_I2C0 + I2C_SA, PMIC);
    qtest_writew(q, WKUP_I2C0 + I2C_CNT, n);
    qtest_writew(q, WKUP_I2C0 + I2C_CON, I2C_CON_EN | I2C_CON_MST |
                 I2C_CON_TRX | I2C_CON_STT | (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(q, WKUP_I2C0 + I2C_DATA, b[i]);
    }
    return !(qtest_readw(q, WKUP_I2C0 + I2C_IRQSTATUS_RAW) & I2C_STAT_NACK);
}

static uint8_t pm_rd(QTestState *q, uint8_t reg)
{
    g_assert_true(pm_tx(q, &reg, 1, false));
    qtest_writew(q, WKUP_I2C0 + I2C_CNT, 1);
    qtest_writew(q, WKUP_I2C0 + I2C_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    return qtest_readw(q, WKUP_I2C0 + I2C_DATA) & 0xff;
}

static void pm_wr(QTestState *q, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };

    g_assert_true(pm_tx(q, b, 2, true));
}

static void test_esm0_pwm_pmic(void)
{
    QTestState *q = qtest_init("-global ti-k3-i2c.bus-timing=off "
                               "-machine j784s4-evm -display none "
                               "-no-shutdown -rtc clock=vm");
    unsigned stopped, later;

    /* the PMIC as TI's Linux tps6594-core leaves it: ACTIVE kept */
    qtest_writew(q, WKUP_I2C0 + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(q, WKUP_I2C0 + I2C_SYSS);
    pm_wr(q, PM_NSLEEP_TRIGGERS, (pm_rd(q, PM_NSLEEP_TRIGGERS) & 0xfc) | 0x03);
    pm_wr(q, PM_INT_MISC, 0x01);
    pm_wr(q, PM_INT_STARTUP, 0x26);

    /* ESM0: event 5 on the pin, 1 ms minimum interval, PWM 100 / 200 us */
    qtest_writel(q, MAIN_ESM + ESM_PWMH_PRE, 12500);
    qtest_writel(q, MAIN_ESM + ESM_PWML_PRE, 25000);
    qtest_writel(q, MAIN_ESM + ESM_PIN_CNTR_PRE, 125000);
    qtest_writel(q, MAIN_ESM + ESM_GRP0_PIN_EN_SET, ESM_EVENT);
    qtest_writel(q, MAIN_ESM + ESM_PIN_CTRL, 0xf0);
    g_assert_cmphex(qtest_readl(q, MAIN_ESM + ESM_PIN_STS), ==, 1);

    /* PMIC-A ESM_SoC, PWM mode, started with the pin high */
    pm_wr(q, PM_INT_ESM, 0x3f);
    pm_wr(q, PM_ESM_SOC_DELAY1, 0xff);
    pm_wr(q, PM_ESM_SOC_DELAY2, 0xff);
    pm_wr(q, PM_ESM_SOC_HMAX, 9);               /* 150 us */
    pm_wr(q, PM_ESM_SOC_HMIN, 3);               /* 60 us */
    pm_wr(q, PM_ESM_SOC_LMAX, 19);              /* 300 us */
    pm_wr(q, PM_ESM_SOC_LMIN, 9);               /* 150 us */
    pm_wr(q, PM_ESM_SOC_MODE, 0xc0 | PM_ESM_TH);
    pm_wr(q, PM_MASK_ESM, 0x38);                /* the ESM_MCU bits only */
    pm_wr(q, PM_ESM_SOC_START, 0x01);
    g_assert_cmphex(pm_rd(q, PM_ESM_SOC_ERR_CNT), ==, 0);

    /* ten periods of the pattern: the PMIC sees no error */
    qtest_clock_step(q, 3050 * US);
    g_assert_cmphex(qtest_readl(q, MAIN_ESM + ESM_PIN_STS), ==, 1);
    g_assert_cmphex(pm_rd(q, PM_ESM_SOC_ERR_CNT), ==, 0);
    g_assert_cmphex(pm_rd(q, PM_INT_ESM) & PM_ESM_SOC_INTS, ==, 0);

    /* an ESM0 error, 50 us into a high phase: the pin stops toggling */
    qtest_writel(q, MAIN_ESM + ESM_GRP0_RAW, ESM_EVENT);
    qtest_clock_step(q, 200 * US);
    g_assert_cmphex(qtest_readl(q, MAIN_ESM + ESM_PIN_STS), ==, 1);
    /* high for 250 us, past the 150 us maximum once: one bad event */
    g_assert_cmphex(pm_rd(q, PM_ESM_SOC_ERR_CNT), ==, 2);
    g_assert_cmphex(pm_rd(q, PM_INT_ESM) & PM_ESM_SOC_INTS, ==, 0);
    /* 820 us more: the count is above the threshold, the PMIC's error */
    qtest_clock_step(q, 820 * US);
    stopped = pm_rd(q, PM_ESM_SOC_ERR_CNT);
    g_assert_cmpuint(stopped, >, PM_ESM_TH);
    g_assert_cmphex(pm_rd(q, PM_INT_ESM) & PM_ESM_SOC_INTS, ==,
                    PM_ESM_SOC_PIN_INT);
    /* nERR_MCU's monitor is not started and has seen nothing */
    g_assert_cmphex(pm_rd(q, PM_ESM_MCU_ERR_CNT), ==, 0);

    /*
     * The error cleared after the minimum interval: the pattern goes on
     * and the PMIC counts good events again.
     */
    qtest_writel(q, MAIN_ESM + ESM_GRP0_STS, ESM_EVENT);
    qtest_writel(q, MAIN_ESM + ESM_PIN_CTRL, 0xf5);
    g_assert_cmphex(qtest_readl(q, MAIN_ESM + ESM_PIN_CTRL), ==, 0xf0);
    qtest_clock_step(q, 3000 * US);
    later = pm_rd(q, PM_ESM_SOC_ERR_CNT);
    g_assert_cmpuint(later, <, stopped);
    qtest_quit(q);
}

/* ------------------------------------------------------------------ */
/*
 * U14.  Appendix J784S4_Appendix_Public_20250628 sheet 1
 * (001-interrupts-inputs): TIMERn_INTR_PEND_0 is MAIN2MCU_LVL_INTRTR0
 * IN_(108 + n), n 0-19. The router (workbook sheet 149: MUXCNTL_j at
 * 4h + 4j, INT_ENABLE bit 16, ENABLE the input) passes the selected input
 * to output j while INT_ENABLE is set. The timer's line is its overflow
 * status with the enable set (TRM 12.9.3.3.12; TIMER_IRQSTATUS_RAW 24h
 * write 1 sets, TIMER_IRQSTATUS 28h write 1 clears, TIMER_IRQSTATUS_SET
 * 2Ch).
 */
#define LVL_ROUTER          0x00a10000ULL   /* MAIN2MCU_LVL_INTRTR0 */
#define MUXCNTL(j)          (0x4 + 4 * (j))
#define INT_ENABLE          (1u << 16)
#define TIMER(n)            (0x02400000ULL + 0x10000ULL * (n))
#define T_IRQSTATUS_RAW     0x24
#define T_IRQSTATUS         0x28
#define T_IRQSTATUS_SET     0x2c
#define T_OVF               (1u << 1)
#define TIMERS              20
#define TIMER_IN(n)         (108 + (n))

static void test_timer_main2mcu(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    for (int i = 0; i < TIMERS; i++) {
        qtest_writel(q, LVL_ROUTER + MUXCNTL(i), INT_ENABLE | TIMER_IN(i));
        qtest_writel(q, TIMER(i) + T_IRQSTATUS_SET, T_OVF);
    }
    for (int i = 0; i < TIMERS; i++) {
        g_test_message("TIMER%d", i);
        qtest_writel(q, TIMER(i) + T_IRQSTATUS_RAW, T_OVF);
        for (int j = 0; j < TIMERS; j++) {
            g_assert_cmpint(qtest_get_irq(q, j), ==, j == i);
        }
        /* the output follows INT_ENABLE while the line is high */
        qtest_writel(q, LVL_ROUTER + MUXCNTL(i), TIMER_IN(i));
        g_assert_false(qtest_get_irq(q, i));
        qtest_writel(q, LVL_ROUTER + MUXCNTL(i), INT_ENABLE | TIMER_IN(i));
        g_assert_true(qtest_get_irq(q, i));
        qtest_writel(q, TIMER(i) + T_IRQSTATUS, T_OVF);
        g_assert_false(qtest_get_irq(q, i));
    }
    qtest_quit(q);
}

/* ------------------------------------------------------------------ */
/*
 * I55-48.  TRM 5.5.26.2.2: "Endpoints in MCU_NAVSS0 can be paired with
 * NAVSS0 and vice versa" (one thread space, Table 5-71: NAVSS0 UDMAP
 * channels 0x1000 / 0x9000, MCU_NAVSS0 UDMAP channels 0x6000 / 0xE000).
 * Pairing is the source thread's PEER_THREAD_ID (word 0h: thread 15:0,
 * width 28:24) and PEER_CREDIT (1h) and both threads' ENABLE (2h bit 31),
 * TRM 10.2.8.2.2.4, written here through the two configuration proxies
 * (workbook sheet 195: CMDA 100h BUSY 31, DIR 30, TOUT 29, thread 15:0;
 * CMDB 104h byte enables 31:28, address; WDATA 108h; RDATA 140h). A
 * channel's PEERn register is its paired thread's realtime register
 * 400h + 4n over PSI-L (TRM 10.2.3.2.1; TCHAN_THREAD_j names the thread),
 * so with the pair across the two NAVSS it reads and writes the other
 * NAVSS's thread.
 *
 * Only the pairing and the register path are checked: the model moves no
 * data between the two UDMAPs (the row stays partial).
 */
#define PSILCFG             0x31f78000ULL   /* NAVSS0_PSILCFG_0 */
#define MCU_PSILCFG         0x2a268000ULL
#define CFG_PSIL_TO         0x10
#define CFG_CMDA            0x100
#define CFG_CMDB            0x104
#define CFG_WDATA           0x108
#define CFG_RDATA           0x140
#define CMDA_BUSY           (1u << 31)
#define CMDA_DIR_RD         (1u << 30)
#define CMDA_TOUT           (1u << 29)

#define PSIL_PEER           0x000
#define PSIL_CREDIT         0x001
#define PSIL_ENABLE         0x002
#define PSIL_CAP            0x040
#define PSIL_RT_ENABLE      0x408
#define PSIL_EN             (1u << 31)
#define PSIL_TDOWN          (1u << 30)

#define RT_PEER8            0x220

static const struct {
    const char *name;
    uint64_t proxy;         /* its NAVSS's configuration proxy */
    uint64_t gcfg;          /* UDMAP GCFG (PSIL_TO at 10h) */
    uint64_t tchan_thread;  /* TCHAN_THREAD_0 */
    uint64_t tchanrt;       /* TCHANRT of channel 0 */
    uint16_t src, dst;      /* threads of tchan 0 and rchan 0 */
} navss[2] = {
    { "NAVSS0", PSILCFG, 0x31150000ULL, 0x30b00068ULL, 0x35000000ULL,
      0x1000, 0x9000 },
    { "MCU_NAVSS0", MCU_PSILCFG, 0x285c0000ULL, 0x284a0068ULL, 0x2aa00000ULL,
      0x6000, 0xe000 },
};

static uint32_t cfg_rd(QTestState *q, uint64_t proxy, uint16_t thread,
                       uint16_t addr)
{
    uint32_t a;

    qtest_writel(q, proxy + CFG_CMDB, (0xfu << 28) | addr);
    qtest_writel(q, proxy + CFG_CMDA, CMDA_BUSY | CMDA_DIR_RD | thread);
    a = qtest_readl(q, proxy + CFG_CMDA);
    g_assert_cmphex(a & (CMDA_BUSY | CMDA_TOUT), ==, 0);
    return qtest_readl(q, proxy + CFG_RDATA);
}

static void cfg_wr(QTestState *q, uint64_t proxy, uint16_t thread,
                   uint16_t addr, uint32_t v)
{
    qtest_writel(q, proxy + CFG_CMDB, (0xfu << 28) | addr);
    qtest_writel(q, proxy + CFG_WDATA, v);
    qtest_writel(q, proxy + CFG_CMDA, CMDA_BUSY | thread);
    g_assert_cmphex(qtest_readl(q, proxy + CFG_CMDA) &
                    (CMDA_BUSY | CMDA_TOUT), ==, 0);
}

static void test_psil_pair_cross_navss(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int a = 0; a < 2; a++) {
        int b = !a;
        uint16_t src = navss[a].src, dst = navss[b].dst;
        uint32_t cap, pair;

        g_test_message("%s tchan 0 (0x%04x) to %s rchan 0 (0x%04x)",
                       navss[a].name, src, navss[b].name, dst);
        /* the destination's width and credits, read from the source side */
        cap = cfg_rd(q, navss[a].proxy, dst, PSIL_CAP);
        g_assert_cmphex(cap, ==, 0x02000007);
        pair = (cap & 0x1f000000) | dst;

        /* the pairing registers, written from the source's NAVSS */
        cfg_wr(q, navss[a].proxy, dst, PSIL_ENABLE, 0);
        cfg_wr(q, navss[a].proxy, src, PSIL_PEER, pair);
        cfg_wr(q, navss[a].proxy, src, PSIL_CREDIT, cap & 0xff);
        cfg_wr(q, navss[a].proxy, src, PSIL_ENABLE, PSIL_EN);
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, dst, PSIL_ENABLE), ==, 0);
        cfg_wr(q, navss[a].proxy, dst, PSIL_ENABLE, PSIL_EN);
        /* and seen from the destination's NAVSS */
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, src, PSIL_PEER), ==, pair);
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, src, PSIL_CREDIT), ==,
                        cap & 0xff);
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, src, PSIL_ENABLE), ==,
                        PSIL_EN);
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, dst, PSIL_ENABLE), ==,
                        PSIL_EN);

        /* the channel's PEER8 is the other NAVSS's thread register 408h */
        qtest_writel(q, navss[a].tchan_thread, dst);
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, dst, PSIL_RT_ENABLE), ==, 0);
        qtest_writel(q, navss[a].tchanrt + RT_PEER8, PSIL_EN);
        g_assert_cmphex(cfg_rd(q, navss[b].proxy, dst, PSIL_RT_ENABLE), ==,
                        PSIL_EN);
        cfg_wr(q, navss[b].proxy, dst, PSIL_RT_ENABLE, PSIL_TDOWN);
        g_assert_cmphex(qtest_readl(q, navss[a].tchanrt + RT_PEER8), ==,
                        PSIL_TDOWN);
        /* no configuration transaction timed out on either side */
        g_assert_cmphex(qtest_readl(q, navss[a].gcfg + CFG_PSIL_TO) >> 31,
                        ==, 0);
        g_assert_cmphex(qtest_readl(q, navss[a].proxy + CFG_PSIL_TO) >> 31,
                        ==, 0);
        g_assert_cmphex(qtest_readl(q, navss[b].proxy + CFG_PSIL_TO) >> 31,
                        ==, 0);

        /* undo: the next direction starts from the reset state */
        qtest_writel(q, navss[a].tchanrt + RT_PEER8, 0);
        qtest_writel(q, navss[a].tchan_thread, 0);
        cfg_wr(q, navss[a].proxy, src, PSIL_PEER, 0);
        cfg_wr(q, navss[a].proxy, src, PSIL_CREDIT, 0);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-esm-timer-psil/esm0-pwm-pmic", test_esm0_pwm_pmic);
    qtest_add_func("/j784s4-esm-timer-psil/timer-main2mcu", test_timer_main2mcu);
    qtest_add_func("/j784s4-esm-timer-psil/psil-pair-cross-navss",
                   test_psil_pair_cross_navss);
    return g_test_run();
}
