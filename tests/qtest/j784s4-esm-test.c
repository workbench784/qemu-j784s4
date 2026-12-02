/*
 * QTests for the J784S4 ESMs (ti-k3-esm) and MCU_R5FSS0's CCMR5
 * (ti-k3-ccmr5) on the j784s4-evm machine
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define WKUP_ESM    0x42080000
#define MCU_ESM     0x40800000
#define MAIN_ESM    0x00700000
#define CCMR5       0x400f0000

#define PID         0x00
#define INFO        0x04
#define EN          0x08
#define SFT_RST     0x0c
#define ERR_RAW     0x10
#define ERR_STS     0x14
#define ERR_EN_SET  0x18
#define LOW_PRI     0x20
#define HI_PRI      0x24
#define LOW         0x28
#define HI          0x2c
#define PIN_CTRL    0x40
#define PIN_STS     0x44
#define PIN_CNTR_PRE 0x4c
#define GRP(g, r)   (0x400 + (g) * 0x20 + (r))
#define RAW         0x00
#define STS         0x04
#define INTR_EN_SET 0x08
#define INTR_EN_CLR 0x0c
#define INT_PRIO    0x10
#define PIN_EN_SET  0x14
#define PIN_EN_CLR  0x18

/* GIC SPI of ESM0's outputs (INTID 32/33/34) */
#define SPI_CFG     0
#define SPI_HI      1
#define SPI_LOW     2

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

/* Register file, reset values and U-Boot's k3_esm.c sequence on each ESM */
static void test_esm_regs(void)
{
    static const struct {
        uint64_t base;
        uint32_t pid, info;
    } esm[] = {
        { WKUP_ESM, 0x6fe04900, 0x204 },
        { MCU_ESM,  0x6fe02900, 0x104 },
        { MAIN_ESM, 0x6fe04900, 0x216 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(esm); i++) {
        uint64_t b = esm[i].base;
        int last = (esm[i].info & 0xff) - 1;

        g_assert_cmphex(qtest_readl(qts, b + PID), ==, esm[i].pid);
        g_assert_cmphex(qtest_readl(qts, b + INFO), ==, esm[i].info);
        g_assert_cmphex(qtest_readl(qts, b + EN), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + LOW_PRI), ==, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + HI_PRI), ==, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 1);

        /* k3_esm.c: soft reset, then per pin RMW of PRIO, STS, PIN_EN, INTR_EN */
        qtest_writel(qts, b + SFT_RST, 0xf);
        qtest_writel(qts, b + GRP(last, INT_PRIO), 0x80000001);
        qtest_writel(qts, b + GRP(last, STS),
                     qtest_readl(qts, b + GRP(last, STS)));
        qtest_writel(qts, b + GRP(last, PIN_EN_SET), 0x00000003);
        qtest_writel(qts, b + GRP(last, INTR_EN_SET), 0x80000003);
        qtest_writel(qts, b + EN, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + EN), ==, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, INT_PRIO)), ==,
                        0x80000001);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, PIN_EN_SET)), ==, 3);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, PIN_EN_CLR)), ==, 3);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, INTR_EN_CLR)), ==,
                        0x80000003);
        qtest_writel(qts, b + GRP(last, INTR_EN_CLR), 0x80000000);
        qtest_writel(qts, b + GRP(last, PIN_EN_CLR), 0x1);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, INTR_EN_SET)), ==, 3);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, PIN_EN_SET)), ==, 2);

        /* RAW write-1-to-set, STS (enabled) write-1-to-clear */
        qtest_writel(qts, b + GRP(0, RAW), 0x00010004);
        g_assert_cmphex(qtest_readl(qts, b + GRP(0, RAW)), ==, 0x00010004);
        g_assert_cmphex(qtest_readl(qts, b + GRP(0, STS)), ==, 0);
        qtest_writel(qts, b + GRP(0, INTR_EN_SET), 0x4);
        g_assert_cmphex(qtest_readl(qts, b + GRP(0, STS)), ==, 0x4);
        g_assert_cmphex(qtest_readl(qts, b + LOW_PRI), ==, 0xffff0002);
        g_assert_cmphex(qtest_readl(qts, b + LOW), ==, 0x1);
        qtest_writel(qts, b + GRP(0, STS), 0x00010004);
        g_assert_cmphex(qtest_readl(qts, b + GRP(0, RAW)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + LOW_PRI), ==, 0xffffffff);

        /* config error status, counters as plain registers */
        qtest_writel(qts, b + ERR_RAW, 0x1);
        qtest_writel(qts, b + ERR_EN_SET, 0x1);
        g_assert_cmphex(qtest_readl(qts, b + ERR_STS), ==, 1);
        qtest_writel(qts, b + ERR_STS, 0x1);
        g_assert_cmphex(qtest_readl(qts, b + ERR_RAW), ==, 0);
        qtest_writel(qts, b + PIN_CNTR_PRE, 0xff123456);
        g_assert_cmphex(qtest_readl(qts, b + PIN_CNTR_PRE), ==, 0x123456);

        /* soft reset clears the configuration */
        qtest_writel(qts, b + SFT_RST, 0xf);
        g_assert_cmphex(qtest_readl(qts, b + EN), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, INT_PRIO)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + GRP(last, INTR_EN_SET)), ==, 0);
    }
    qtest_quit(qts);
}

/* Injected events on ESM0: interrupts to the GIC and the error pin */
static void test_esm_event_irq(void)
{
    QTestState *qts = start();
    uint64_t b = MAIN_ESM;

    /* Event 690 (RTI2 WWD, pulse group 21): high priority, pin */
    qtest_writel(qts, b + GRP(21, INT_PRIO), 1u << 18);
    qtest_writel(qts, b + GRP(21, INTR_EN_SET), 1u << 18);
    qtest_writel(qts, b + GRP(21, PIN_EN_SET), 1u << 18);
    /* Event 10 (level group 0): low priority */
    qtest_writel(qts, b + GRP(0, INTR_EN_SET), 1u << 10);

    /* Masked while EN is not 0xF; the pin is not */
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, 690, 1);
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, 690, 0);
    g_assert_cmphex(qtest_readl(qts, b + GRP(21, STS)), ==, 1u << 18);
    g_assert_false(qtest_get_irq(qts, SPI_HI));
    g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 0);

    qtest_writel(qts, b + EN, 0xf);
    g_assert_true(qtest_get_irq(qts, SPI_HI));
    g_assert_false(qtest_get_irq(qts, SPI_LOW));
    g_assert_cmphex(qtest_readl(qts, b + HI_PRI), ==, (690u << 16) | 0xffff);
    g_assert_cmphex(qtest_readl(qts, b + HI), ==, 1u << 21);

    /* Pin stays asserted until the event is cleared and a CLEAR written */
    qtest_writel(qts, b + PIN_CTRL, 0x5);
    g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 0);
    qtest_writel(qts, b + GRP(21, STS), 1u << 18);
    g_assert_false(qtest_get_irq(qts, SPI_HI));
    g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 0);
    qtest_writel(qts, b + PIN_CTRL, 0x5);
    g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, b + PIN_CTRL), ==, 0);

    /* Level event: a clear while it is still high latches it again */
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, 10, 1);
    g_assert_true(qtest_get_irq(qts, SPI_LOW));
    g_assert_cmphex(qtest_readl(qts, b + LOW_PRI), ==, 0xffff000a);
    qtest_writel(qts, b + GRP(0, STS), 1u << 10);
    g_assert_true(qtest_get_irq(qts, SPI_LOW));
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, 10, 0);
    qtest_writel(qts, b + GRP(0, STS), 1u << 10);
    g_assert_false(qtest_get_irq(qts, SPI_LOW));

    /* Config error interrupt */
    qtest_writel(qts, b + ERR_EN_SET, 1u << 3);
    qtest_writel(qts, b + ERR_RAW, 1u << 3);
    g_assert_true(qtest_get_irq(qts, SPI_CFG));
    qtest_writel(qts, b + ERR_STS, 1u << 3);
    g_assert_false(qtest_get_irq(qts, SPI_CFG));

    /* Force error mode and back (SDL_ESM_setNError / clrNError) */
    qtest_writel(qts, b + PIN_CTRL, 0xa);
    g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 0);
    qtest_writel(qts, b + PIN_CTRL, 0x5);
    g_assert_cmphex(qtest_readl(qts, b + PIN_STS), ==, 1);
    qtest_quit(qts);
}

/*
 * CCMR5 of MCU_R5FSS0: the SDL CCM self-test per block (key 0110, STC=1,
 * STE=0, back to compare mode), error forcing and fault injection reaching
 * MCU_ESM0 events 96-99 (group 3).
 */
static void test_ccmr5(void)
{
    QTestState *qts = start();
    uint64_t m = MCU_ESM;

    qtest_writel(qts, m + GRP(3, INTR_EN_SET), 0xf);
    qtest_writel(qts, m + GRP(3, INT_PRIO), 0xf);
    qtest_writel(qts, m + EN, 0xf);

    for (int blk = 0; blk < 3; blk++) {
        uint64_t sr = CCMR5 + blk * 8, key = sr + 4;

        g_assert_cmphex(qtest_readl(qts, sr), ==, 0);
        g_assert_cmphex(qtest_readl(qts, key), ==, 0);
        qtest_writel(qts, key, 0x6);
        g_assert_cmphex(qtest_readl(qts, key), ==, 0x6);
        g_assert_cmphex(qtest_readl(qts, sr), ==, 0x100);   /* STC, !STE */
        qtest_writel(qts, key, 0x0);
        g_assert_cmphex(qtest_readl(qts, sr), ==, 0);
    }
    /* each self test pulsed CCM_COMPARE_STAT (event 100, not enabled) */
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 1u << 4);
    qtest_writel(qts, m + GRP(3, STS), 1u << 4);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 0);

    /* Error forcing on the CPU compare: CMPE1, event 97, key back to 0 */
    qtest_writel(qts, CCMR5 + 0x04, 0x9);
    g_assert_cmphex(qtest_readl(qts, CCMR5 + 0x04), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, STS)), ==, 1u << 1);
    g_assert_cmphex(qtest_readl(qts, m + HI_PRI), ==, (97u << 16) | 0xffff);
    qtest_writel(qts, CCMR5, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 0);
    qtest_writel(qts, m + GRP(3, STS), 0xf);

    /* Self-test error forcing: event 96 */
    qtest_writel(qts, CCMR5 + 0x14, 0xf);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, STS)), ==, 1u << 0);
    qtest_writel(qts, m + GRP(3, STS), 0xf);

    /* Polarity inversion: CPU compare error */
    qtest_writel(qts, CCMR5 + 0x18, 0x01);
    g_assert_cmphex(qtest_readl(qts, CCMR5 + 0x18), ==, 0x01);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, STS)), ==, 1u << 1);
    qtest_writel(qts, CCMR5 + 0x18, 0);
    qtest_writel(qts, CCMR5, 1u << 16);
    qtest_writel(qts, m + GRP(3, STS), 0xf);

    /* Injected VIM / inactivity monitor errors: events 99 / 98 */
    qtest_set_irq_in(qts, "/machine/soc/mcu_r5fss0_ccmr5", NULL, 1, 1);
    g_assert_cmphex(qtest_readl(qts, CCMR5 + 0x08), ==, 1u << 16);
    qtest_set_irq_in(qts, "/machine/soc/mcu_r5fss0_ccmr5", NULL, 2, 1);
    g_assert_cmphex(qtest_readl(qts, CCMR5 + 0x10), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, STS)), ==, 0xc);
    qtest_quit(qts);
}

/*
 * CCMR5 polarity inversion (TRM 6.3.2.5.3): the inverted CPU1 signals
 * mismatch for as long as POL_INV is set in compare mode. POL_INV set
 * during a self test raises nothing until the key returns to compare mode
 * (the TRM's check that the block left self test); CMPE1 cannot be
 * cleared, each clear raising MCU_ESM0 event 97 again, until POL_INV is 0
 * (the order of TI SDL's CCM ESM callback: POL_INV 0, then CMPE1).
 */
static void test_ccmr5_polarity(void)
{
    QTestState *qts = start();
    uint64_t m = MCU_ESM;

    /* self test, then POL_INV while the key still reads 0110 */
    qtest_writel(qts, CCMR5 + 0x04, 0x6);
    qtest_writel(qts, CCMR5 + 0x18, 0xff);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 0x100);
    qtest_writel(qts, m + GRP(3, STS), 0xffffffff);    /* event 100 */
    /* back to compare mode: the compare error appears */
    qtest_writel(qts, CCMR5 + 0x04, 0x0);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 1u << 1);
    qtest_writel(qts, m + GRP(3, STS), 1u << 1);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 0);

    /* the mismatch lasts: clearing CMPE1 raises it again */
    qtest_writel(qts, CCMR5, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 1u << 1);
    qtest_writel(qts, m + GRP(3, STS), 1u << 1);

    /* another key that ends in compare mode keeps it; only block 1 */
    qtest_writel(qts, CCMR5 + 0x0c, 0x6);
    qtest_writel(qts, CCMR5 + 0x0c, 0x0);
    g_assert_cmphex(qtest_readl(qts, CCMR5 + 0x08), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 1u << 16);

    /* POL_INV 0, then CMPE1: cleared for good */
    qtest_writel(qts, m + GRP(3, STS), 0xffffffff);
    qtest_writel(qts, CCMR5 + 0x18, 0);
    qtest_writel(qts, CCMR5, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 0);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 0);

    /* POL_INV written in compare mode: the error at once */
    qtest_writel(qts, CCMR5 + 0x18, 0x01);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 1u << 1);
    /* self test: no compare; leaving it raises the error again */
    qtest_writel(qts, CCMR5 + 0x04, 0x6);
    qtest_writel(qts, m + GRP(3, STS), 0xffffffff);
    qtest_writel(qts, CCMR5, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 0);
    qtest_writel(qts, CCMR5 + 0x04, 0x0);
    g_assert_cmphex(qtest_readl(qts, CCMR5), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, m + GRP(3, RAW)), ==, 1u << 1);
    qtest_quit(qts);
}

/*
 * The R5 cores' ECC aggregators' outputs (TI appendix interrupt outputs):
 * MCU_R5FSS0_CORE0/1 corrected / uncorrected levels to MCU_ESM0 32/33 and
 * 34/35; R5FSS0-2 CORE0/1 pulses to ESM0 640-643, 650-653, 672-675. Raised
 * here by a W1TS of the aggregator's SEC/DED_STATUS_REG0 bit 0 with its
 * enable set; a level follows the status, a pulse stays latched.
 */
static void test_r5_ecc_aggr_esm(void)
{
    static const struct {
        uint64_t aggr, esm;
        unsigned ev;
    } t[] = {
        { 0x40080000, MCU_ESM, 32 },  { 0x400c0000, MCU_ESM, 34 },
        { 0x02a68000, MAIN_ESM, 640 }, { 0x05b10000, MAIN_ESM, 642 },
        { 0x02a69000, MAIN_ESM, 650 }, { 0x05b30000, MAIN_ESM, 652 },
        { 0x02a6b000, MAIN_ESM, 672 }, { 0x05b50000, MAIN_ESM, 674 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        for (int d = 0; d < 2; d++) {
            uint64_t a = t[i].aggr + d * 0x100;
            unsigned ev = t[i].ev + d;
            uint64_t raw = t[i].esm + GRP(ev / 32, RAW);
            uint32_t bit = 1u << (ev % 32);

            g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
            qtest_writel(qts, a + 0x80, 1);         /* SEC/DED_ENABLE_SET */
            qtest_writel(qts, a + 0x40, 1);         /* SEC/DED_STATUS W1TS */
            g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, bit);
            /* the enable cleared: a level drops, a pulse stays latched */
            qtest_writel(qts, a + 0xc0, 1);
            qtest_writel(qts, t[i].esm + GRP(ev / 32, STS), bit);
            g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
        }
    }
    qtest_quit(qts);
}

/* Error injection through QMP: qom-set <esm> inject-event <n> */
static void inject(QTestState *qts, const char *path, unsigned n)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': 'inject-event', "
                         "'value': %u } }", path, n);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/* As TI's R5 SPL (k3_esm.c): the dtb's ti,esm-pins to the pin, then EN */
static void route_chain(QTestState *qts)
{
    qtest_writel(qts, MAIN_ESM + GRP(21, PIN_EN_SET), 1u << 18); /* 690 */
    qtest_writel(qts, MAIN_ESM + GRP(21, INTR_EN_SET), 1u << 18);
    qtest_writel(qts, MAIN_ESM + GRP(21, INT_PRIO), 1u << 18);
    qtest_writel(qts, MCU_ESM + GRP(2, PIN_EN_SET), 1u << 31);  /* 95 */
    qtest_writel(qts, WKUP_ESM + GRP(1, PIN_EN_SET), 1u << 31); /* 63 */
    qtest_writel(qts, MAIN_ESM + EN, 0xf);
    qtest_writel(qts, MCU_ESM + EN, 0xf);
    qtest_writel(qts, WKUP_ESM + EN, 0xf);
}

static void test_inject_chain(void)
{
    QTestState *qts = start();

    /* Not routed: the event latches, no pin, nothing downstream */
    inject(qts, "/machine/soc/esm0", 690);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(21, RAW)), ==, 1u << 18);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(2, RAW)), ==, 0);
    qtest_writel(qts, MAIN_ESM + GRP(21, RAW), 0);
    qtest_writel(qts, MAIN_ESM + GRP(21, STS), 1u << 18);
    qtest_writel(qts, MAIN_ESM + SFT_RST, 0xf);

    route_chain(qts);
    inject(qts, "/machine/soc/esm0", 690);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(21, STS)), ==, 1u << 18);
    g_assert_true(qtest_get_irq(qts, SPI_HI));
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    /* ESM0 ERR_O -> MCU_ESM0 event 95 -> its pin -> WKUP_ESM0 event 63 */
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(2, RAW)), ==, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + PIN_STS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(1, RAW)), ==, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 0);
    /* No PMIC ESM started: no reset */
    qtest_clock_step(qts, 100 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    qtest_quit(qts);
}

#define WKUP_I2C0           0x42120000ULL
#define I2C_SYSC            0x10
#define I2C_IRQSTATUS_RAW   0x24
#define I2C_SYSS            0x90
#define I2C_CNT             0x98
#define I2C_DATA            0x9c
#define I2C_CON             0xa4
#define I2C_SA              0xac
#define I2C_CON_GO          0x8603  /* EN | MST | TRX | STP | STT */

static void pmic_write(QTestState *qts, uint8_t reg, uint8_t v)
{
    qtest_writew(qts, WKUP_I2C0 + I2C_SA, 0x48);
    qtest_writew(qts, WKUP_I2C0 + I2C_CNT, 2);
    qtest_writew(qts, WKUP_I2C0 + I2C_CON, I2C_CON_GO);
    qtest_writew(qts, WKUP_I2C0 + I2C_DATA, reg);
    qtest_writew(qts, WKUP_I2C0 + I2C_DATA, v);
    g_assert_false(qtest_readw(qts, WKUP_I2C0 + I2C_IRQSTATUS_RAW) & 2);
}

/*
 * With PMIC-A's ESM_MCU started as TI's esm_pmic.c does (INT_ESM 0x3f,
 * ESM_MCU_MODE_CFG 0x60, MASK_ESM 0x07, ESM_MCU_START 1; delays 0), an
 * RTI watchdog expiry routed to the pin resets the machine through the
 * PMIC, with no watchdog action (-action watchdog=none would stop it).
 */
static void test_rti_pmic_reset(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off -action watchdog=none");
    QDict *ev;

    qtest_writew(qts, WKUP_I2C0 + I2C_SYSC, 2);
    (void)qtest_readw(qts, WKUP_I2C0 + I2C_SYSS);
    route_chain(qts);
    pmic_write(qts, 0x6c, 0x3f);
    pmic_write(qts, 0x92, 0x60);
    pmic_write(qts, 0x59, 0x07);
    pmic_write(qts, 0x8f, 0x01);

    /* watchdog2 (RTI2, ESM0 event 690): wrong key -> violation at once */
    qtest_writel(qts, 0x02220000 + 0x90, 0xa98559da);   /* DWDCTRL on */
    qtest_writel(qts, 0x02220000 + 0x9c, 0x1234);       /* WDKEY wrong */
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 0);
    qtest_clock_step(qts, 1000 * 1000);
    ev = qtest_qmp_eventwait_ref(qts, "RESET");
    g_assert_cmpstr(qdict_get_str(qdict_get_qdict(ev, "data"), "reason"),
                    ==, "guest-reset");
    qobject_unref(ev);
    qtest_quit(qts);
}

/*
 * The error pin's minimum time interval (TRM 12.10.2.3.3,
 * 12.10.2.3.5): PIN_CNTR_PRE ESM clocks (ESM0: MAIN_SYSCLK0 / 4, 125 MHz)
 * with the pin low, also after the event and a CLEAR came before its end.
 */
#define PIN_CNTR    0x48
static void test_esm_min_interval(void)
{
    QTestState *qts = start();
    uint32_t c;

    qtest_writel(qts, MAIN_ESM + PIN_CNTR_PRE, 125000);    /* 1 ms */
    qtest_writel(qts, MAIN_ESM + GRP(0, PIN_EN_SET), 1u << 4);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    qtest_writel(qts, MAIN_ESM + GRP(0, RAW), 1u << 4);    /* event 4 */
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    qtest_clock_step(qts, 400000);                          /* 0.4 ms */
    c = qtest_readl(qts, MAIN_ESM + PIN_CNTR);
    g_assert_cmpuint(c, >, 70000);
    g_assert_cmpuint(c, <=, 75000);
    /* clear the event and CLEAR: ESM_WAIT, still low */
    qtest_writel(qts, MAIN_ESM + GRP(0, STS), 1u << 4);
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0x5);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    qtest_clock_step(qts, 700000);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_CNTR), ==, 0);
    /* after the interval: the pin stays low until a CLEAR */
    qtest_writel(qts, MAIN_ESM + GRP(0, RAW), 1u << 4);
    qtest_clock_step(qts, 2000000);
    qtest_writel(qts, MAIN_ESM + GRP(0, STS), 1u << 4);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0x5);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    qtest_quit(qts);
}

/* A pulse input held high is a new event after each clear (12.10.2.3.1.2.2) */
static void test_esm_pulse_relatch(void)
{
    QTestState *qts = start();
    int ev = 20 * 32 + 3;   /* ESM0 groups 20, 21 are the pulse groups */

    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, ev, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(20, RAW)), ==, 1u << 3);
    qtest_writel(qts, MAIN_ESM + GRP(20, STS), 1u << 3);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(20, RAW)), ==, 1u << 3);
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, ev, 0);
    qtest_writel(qts, MAIN_ESM + GRP(20, STS), 1u << 3);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + GRP(20, RAW)), ==, 0);
    qtest_quit(qts);
}

/* MCU_ESM0 has no PWM registers and no PIN_CTRL PWM_EN (sheet 116) */
static void test_esm_mcu_no_pwm(void)
{
    QTestState *qts = start();

    qtest_writel(qts, MCU_ESM + 0x54, 0x1234);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + 0x54), ==, 0);
    qtest_writel(qts, WKUP_ESM + 0x54, 0x1234);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + 0x54), ==, 0x1234);
    qtest_writel(qts, MCU_ESM + PIN_CTRL, 0x30);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + PIN_CTRL), ==, 0);
    qtest_writel(qts, WKUP_ESM + PIN_CTRL, 0x30);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_CTRL), ==, 0x30);
    qtest_quit(qts);
}

/*
 * With TI's set-up (R5 SPL: ESM0 690, MCU_ESM0 95,
 * WKUP_ESM0 63 pin-enabled, PMIC ESM_MCU started with MODE_CFG 0x60 and
 * no DELAY writes; Linux starts ESM_SOC the same way) an ESM0 error also
 * reaches nERR_MCU. TPS6594 SLVSEA7B 8.7.1.136-137: ESM_MCU_DELAY1/2
 * reset 0; 8.3.12.1: delay-1 = DELAY1 x 2.048 ms, DELAY2 = 0 skips
 * delay-2. So the whole reset comes about at once (here within 1 ms of
 * virtual time), and at most (255 + 255) x 2.048 ms = 1.04 s (x 1.05)
 * with the largest delays: not about 5 s.
 */
static void nerr_mcu_case(uint8_t delay, int64_t before_ns, int64_t after_ns)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");
    QDict *r, *ev;

    qtest_writew(qts, WKUP_I2C0 + I2C_SYSC, 2);
    (void)qtest_readw(qts, WKUP_I2C0 + I2C_SYSS);
    route_chain(qts);
    pmic_write(qts, 0x6c, 0x3f);        /* INT_ESM */
    pmic_write(qts, 0x59, 0x07);        /* MASK_ESM */
    pmic_write(qts, 0x90, delay);       /* ESM_MCU_DELAY1 */
    pmic_write(qts, 0x91, delay);       /* ESM_MCU_DELAY2 */
    pmic_write(qts, 0x92, 0x60);        /* ESM_MCU_MODE_CFG */
    pmic_write(qts, 0x8f, 0x01);        /* ESM_MCU_START */
    pmic_write(qts, 0x9b, 0x60);        /* ESM_SOC_MODE_CFG */
    pmic_write(qts, 0x98, 0x01);        /* ESM_SOC_START */
    r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                  "{ 'path': '/machine/soc/esm0', 'property': "
                  "'inject-event', 'value': 690 } }");
    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
    if (before_ns) {
        qtest_clock_step(qts, before_ns);
        /* MAIN reset by ESM_SOC done, no whole reset yet: MCU side latched */
        g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(1, RAW)), ==,
                        1u << 31);
        g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 0);
    }
    qtest_clock_step(qts, after_ns);
    ev = qtest_qmp_eventwait_ref(qts, "RESET");
    qobject_unref(ev);
    /* the whole SoC was reset: the WKUP ESM too */
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(1, RAW)), ==, 0);
    qtest_quit(qts);
}

static void test_esm_nerr_mcu(void)
{
    nerr_mcu_case(0, 0, 1000 * 1000);                   /* TI's: at once */
    nerr_mcu_case(0xff, 1000 * 1000 * 1000LL,           /* 1.0 s: not yet */
                  100 * 1000 * 1000LL);                 /* 1.1 s: reset */
}

/*
 * INFO.LAST_RESET (TI MCU+ SDK esmInfo_t lastRstType: 0 POR, 1 warm) and
 * the pin across a warm reset (TRM 12.10.2.3.3, Table 12-508): a device
 * warm reset (MCU_WARM_RST_CTRL SW_WARMRST 0110) keeps WKUP_ESM0's
 * asserted pin, clears the raw status, KEY reads 0; a CLEAR releases it.
 * A POR (system_reset) gives LAST_RESET 0 and the pin idle.
 */
#define MCU_WARM_RST_CTRL   0x4301817c
static void test_esm_last_reset(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm,ctrlmmr-lock=off");
    QDict *ev;

    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + INFO) >> 31, ==, 0);
    qtest_writel(qts, WKUP_ESM + GRP(0, PIN_EN_SET), 1u << 2);
    qtest_writel(qts, WKUP_ESM + GRP(0, RAW), 1u << 2);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 0);
    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    ev = qtest_qmp_eventwait_ref(qts, "RESET");
    qobject_unref(ev);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + INFO), ==, 0x80000204);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + INFO), ==, 0x80000216);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + GRP(0, RAW)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 0);
    qtest_writel(qts, WKUP_ESM + PIN_CTRL, 0x5);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 1);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    ev = qtest_qmp_eventwait_ref(qts, "RESET");
    qobject_unref(ev);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + INFO), ==, 0x204);
    qtest_quit(qts);
}

/*
 * PWM mode of the error pin (TRM SPRUJ52E 12.10.2.3.4, 12.10.2.1; PIN_CTRL
 * PWM_EN 0xF, TI SDL SDL_ESM_PWM_PINOUT). ESM0: 125 MHz, 8 ns a clock.
 * High 12500 clocks (100 us), low 25000 (200 us).
 */
#define PWMH_CNTR   0x50
#define PWMH_PRE    0x54
#define PWML_CNTR   0x58
#define PWML_PRE    0x5c
#define US          1000LL

static void test_esm_pwm(void)
{
    QTestState *qts = start();

    qtest_writel(qts, MAIN_ESM + PWMH_PRE, 12500);
    qtest_writel(qts, MAIN_ESM + PWML_PRE, 25000);
    /* level mode: the counters do not run */
    qtest_clock_step(qts, 50 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 0);
    qtest_writel(qts, MAIN_ESM + PIN_CNTR_PRE, 125000);         /* 1 ms */
    qtest_writel(qts, MAIN_ESM + GRP(0, PIN_EN_SET), 1u << 5);
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0xf0);
    /* a full high phase first */
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 12500);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 0);
    qtest_clock_step(qts, 40 * US);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 7500);
    /* MCU_ESM0's level event 95 (ESM0's ERR_O) has not been low yet */
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(2, RAW)) >> 31, ==, 0);
    qtest_clock_step(qts, 60 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 25000);
    /* the "nerror" line follows the pin */
    g_assert_cmphex(qtest_readl(qts, MCU_ESM + GRP(2, RAW)) >> 31, ==, 1);
    /* the pattern repeats: 250 us later, 50 us into the next low phase */
    qtest_clock_step(qts, 350 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 18750);
    /* a pre-load written while running is taken at the next load */
    qtest_writel(qts, MAIN_ESM + PWML_PRE, 12500);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 18750);

    /* An error: the pin keeps its level, the count stops. */
    qtest_writel(qts, MAIN_ESM + GRP(0, RAW), 1u << 5);
    qtest_clock_step(qts, 500 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 18750);
    /* cleared inside the minimum interval: held until it is over */
    qtest_writel(qts, MAIN_ESM + GRP(0, STS), 1u << 5);
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0xf5);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_CTRL), ==, 0xf0);
    qtest_clock_step(qts, 400 * US);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 18750);
    /* 1 ms after the error the pattern goes on where it stopped */
    qtest_clock_step(qts, 150 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 12500);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 12500);
    /* the new low pre-load: 100 us high, 100 us low */
    qtest_clock_step(qts, 150 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 6250);
    qtest_clock_step(qts, 50 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);

    /* Force error holds the pin too (here high); normal mode goes on. */
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0xfa);
    qtest_clock_step(qts, 300 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 12500);
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0xf0);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 0);

    /* Back in level mode the pin is high (no error), the counters 0. */
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWML_CNTR), ==, 0);
    /* only 0xF selects PWM */
    qtest_writel(qts, MAIN_ESM + PIN_CTRL, 0x30);
    qtest_clock_step(qts, 400 * US);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, MAIN_ESM + PWMH_CNTR), ==, 0);

    /* ERR_RAW / ERR_EN: one bit per group (sheets 115-117) */
    qtest_writel(qts, MAIN_ESM + ERR_EN_SET, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN_ESM + ERR_EN_SET), ==, 0x3fffff);
    qtest_writel(qts, WKUP_ESM + ERR_RAW, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + ERR_RAW), ==, 0xf);
    qtest_quit(qts);
}

/*
 * WKUP_ESM0 has the PWM mode too (TRM SPRUJ52E 5.5.14.1: the WKUP and MAIN
 * ESMs support every ESM feature; only MCU_ESM0 lacks it), on its pin
 * MCU_SAFETY_ERRORn (5.5.14.3). WKUP_ESM0 runs on MCU_SYSCLK0 / 6, 166.67
 * MHz, 6 ns a clock: high 1667 clocks (10 us), low 3334 (20 us).
 */
static void test_esm_wkup_pwm(void)
{
    QTestState *qts = start();
    uint32_t v;

    qtest_writel(qts, WKUP_ESM + PWMH_PRE, 1667);
    qtest_writel(qts, WKUP_ESM + PWML_PRE, 3334);
    /* level mode: the counters do not run */
    qtest_clock_step(qts, 5 * US);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PWMH_CNTR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PWML_CNTR), ==, 0);
    qtest_writel(qts, WKUP_ESM + PIN_CTRL, 0xf0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_CTRL), ==, 0xf0);
    /* a full high phase first */
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, WKUP_ESM + PWMH_CNTR), ==, 1667);
    qtest_clock_step(qts, 5 * US);
    v = qtest_readl(qts, WKUP_ESM + PWMH_CNTR);
    g_assert_cmpuint(v, >=, 832);
    g_assert_cmpuint(v, <=, 835);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 1);
    /* 11 us in: the low phase, 1 us into it */
    qtest_clock_step(qts, 6 * US);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, WKUP_ESM + PWMH_CNTR), ==, 0);
    v = qtest_readl(qts, WKUP_ESM + PWML_CNTR);
    g_assert_cmpuint(v, >=, 3165);
    g_assert_cmpuint(v, <=, 3170);
    /* 31 us in: high again */
    qtest_clock_step(qts, 20 * US);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, WKUP_ESM + PWML_CNTR), ==, 0);
    /* back in level mode: the pin high (no error), the counters 0 */
    qtest_writel(qts, WKUP_ESM + PIN_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM + PIN_STS), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, WKUP_ESM + PWMH_CNTR), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, WKUP_ESM + PWML_CNTR), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-esm/regs", test_esm_regs);
    qtest_add_func("/j784s4-esm/event-irq", test_esm_event_irq);
    qtest_add_func("/j784s4-esm/ccmr5", test_ccmr5);
    qtest_add_func("/j784s4-esm/ccmr5-polarity", test_ccmr5_polarity);
    qtest_add_func("/j784s4-esm/r5-ecc-aggr", test_r5_ecc_aggr_esm);
    qtest_add_func("/j784s4-esm/inject-chain", test_inject_chain);
    qtest_add_func("/j784s4-esm/rti-pmic-reset", test_rti_pmic_reset);
    qtest_add_func("/j784s4-esm/min-interval", test_esm_min_interval);
    qtest_add_func("/j784s4-esm/pulse-relatch", test_esm_pulse_relatch);
    qtest_add_func("/j784s4-esm/mcu-no-pwm", test_esm_mcu_no_pwm);
    qtest_add_func("/j784s4-esm/nerr-mcu", test_esm_nerr_mcu);
    qtest_add_func("/j784s4-esm/last-reset", test_esm_last_reset);
    qtest_add_func("/j784s4-esm/pwm", test_esm_pwm);
    qtest_add_func("/j784s4-esm/wkup-pwm", test_esm_wkup_pwm);
    return g_test_run();
}
