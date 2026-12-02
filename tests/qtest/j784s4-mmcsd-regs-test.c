/*
 * QTest: MMCSD0/1 registers the other MMC tests do not measure.
 *
 * The host's read-only pointer registers (sheets 160/161 mmc_ctlcfg
 * 0x0E0-0x0E8: UHS2_SETTINGS_PTR 100h, UHS2_CAPABILITIES_PTR 110h,
 * UHS2_TEST_PTR 120h, SHARED_BUS_CTRL_PTR 130h, VENDOR_SPECFIC_PTR 140h):
 * TI's values, a write changes none.
 *
 * The four ECC aggregators of MMCSD0/1 (workbook sheets 160/161
 * MMCSD0/1 ECC_AGGR rows; TRM SPRUJ52E 12.3.6 and 12.10.6), every register
 * of TI's rows measured on every instance:
 *   ECC_AGGR_REV, _VECTOR, _STAT, _RESERVED_SVBUS_j (the serial read
 *   window), _SEC/_DED_EOI_REG, _SEC/_DED_STATUS_REG0,
 *   _SEC/_DED_ENABLE_SET/CLR_REG0, _AGGR_ENABLE_SET/CLR,
 *   _AGGR_STATUS_SET/CLR.
 * Behaviour: resets; VECTOR's serial read (RD_SVBUS -> RD_SVBUS_DONE, the
 * RAM wrapper's register in the window) and serial write; the status /
 * enable set-clear pairs and the level outputs to ESM0 (events 176-183);
 * the pulse outputs on a new error and on EOI while pending; a forced
 * SEC / DED on the FIFO RAM counted in the wrapper's ECC_ERR_STAT1 and
 * cleared through it; AGGR_STATUS counting up / down (saturating) and,
 * enabled, the uncorrected output.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM0            0x00700000ULL

#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SVBUS(j)     (0x010 + 4 * (j))
#define EA_SEC_EOI      0x03c
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_SEC_EN_CLR0  0x0c0
#define EA_DED_EOI      0x13c
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EA_DED_EN_CLR0  0x1c0
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c

#define V_RD_SVBUS      (1u << 15)
#define V_DONE          (1u << 24)

/* the RAM wrapper's registers (TRM 12.10.6.3) through the window */
#define EP_REV          0x10
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_REV_VAL      0x66a49a02u
#define CTRL_RESET      0x187u
#define CTRL_FORCE_SEC  (1u << 3)
#define CTRL_FORCE_DED  (1u << 4)
#define CTRL_ONCE       (1u << 6)

static const struct {
    const char *name;   /* QOM child of the SoC */
    uint64_t addr;
    int corr, uncorr;   /* ESM0 events (TI appendix 002) */
} aggr[] = {
    { "mmcsd0_ecc_aggr0", 0x02a24000ULL, 176, 177 },    /* MMCSD0 RXMEM */
    { "mmcsd0_ecc_aggr1", 0x02a25000ULL, 178, 179 },    /* MMCSD0 TXMEM */
    { "mmcsd1_ecc_aggr0", 0x02a26000ULL, 180, 181 },    /* MMCSD1 RXMEM */
    { "mmcsd1_ecc_aggr1", 0x02a27000ULL, 182, 183 },    /* MMCSD1 TXMEM */
};

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

/* ESM_RAW_j is W1TS; ESM_STS_j (RAW + 4) clears an event by W1C */
static void esm_clear(QTestState *q, int ev)
{
    qtest_writel(q, ESM0 + 0x404 + (ev / 32) * 0x20, 1u << (ev % 32));
}

/* a serial read (TRM 12.10.6.2.3) of RAM 0's register at @off */
static uint32_t svbus_read(QTestState *q, uint64_t b, uint32_t off)
{
    qtest_writel(q, b + EA_VECTOR, (off << 16) | V_RD_SVBUS);
    g_assert_true(qtest_readl(q, b + EA_VECTOR) & V_DONE);
    return qtest_readl(q, b + off);
}

/* a serial write (12.10.6.2.4): select RAM 0, write the offset */
static void svbus_write(QTestState *q, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(q, b + EA_VECTOR, 0);
    qtest_writel(q, b + off, v);
}

/* every register's reset, as TI's rows give it */
static void test_reset(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;

        g_test_message("%s @0x%" PRIx64, aggr[i].name, b);
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, 0x66a0ea00);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, 1);
        for (int j = 0; j < 8; j++) {
            g_assert_cmphex(qtest_readl(q, b + EA_SVBUS(j)), ==, 0);
        }
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_EN_SET0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_EN_CLR0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_EN_SET0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_EN_CLR0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_CLR), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 0);
        /* REV and STAT are read-only */
        qtest_writel(q, b + EA_REV, 0);
        qtest_writel(q, b + EA_STAT, 0x7ff);
        g_assert_cmphex(qtest_readl(q, b + EA_REV), ==, 0x66a0ea00);
        g_assert_cmphex(qtest_readl(q, b + EA_STAT), ==, 1);
    }
    qtest_quit(q);
}

/*
 * VECTOR: ECC_VECTOR 10:0, RD_SVBUS 15 (W1TS), RD_SVBUS_ADDRESS 23:16,
 * RD_SVBUS_DONE 24 (set by the read, cleared by the next VECTOR write);
 * the window (RESERVED_SVBUS) holds the register the serial read fetched.
 */
static void test_vector(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;

        g_test_message("%s", aggr[i].name);
        qtest_writel(q, b + EA_VECTOR, 0xffffffff & ~V_RD_SVBUS);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0x00ff07ff);
        qtest_writel(q, b + EA_VECTOR, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0);
        /* serial reads of the wrapper's REV and ECC_CTRL */
        g_assert_cmphex(svbus_read(q, b, EP_REV), ==, EP_REV_VAL);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==,
                        V_DONE | V_RD_SVBUS | (EP_REV << 16));
        /* only the fetched offset carries the data */
        g_assert_cmphex(qtest_readl(q, b + EP_CTRL), ==, 0);
        g_assert_cmphex(svbus_read(q, b, EP_CTRL), ==, CTRL_RESET);
        /* a VECTOR write without RD_SVBUS clears RD_SVBUS_DONE */
        qtest_writel(q, b + EA_VECTOR, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & V_DONE, ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EP_CTRL), ==, 0);
        /* serial writes, read back serially */
        svbus_write(q, b, EP_ERR_CTRL1, 0x1234);
        svbus_write(q, b, EP_ERR_CTRL2, 0x00090005);
        g_assert_cmphex(svbus_read(q, b, EP_ERR_CTRL1), ==, 0x1234);
        g_assert_cmphex(svbus_read(q, b, EP_ERR_CTRL2), ==, 0x00090005);
    }
    qtest_quit(q);
}

/*
 * SEC/DED STATUS (R/W1TS, one bit: NUM_RAMS 1) and ENABLE_SET/CLR (R/W1TS,
 * R/W1TC, both read the enable): pending and enabled is the level to ESM0
 */
static void test_status_enable_esm(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;

        g_test_message("%s -> ESM0 %d / %d", aggr[i].name, aggr[i].corr,
                       aggr[i].uncorr);
        for (int d = 0; d < 2; d++) {
            uint64_t o = d ? 0x100 : 0;
            int ev = d ? aggr[i].uncorr : aggr[i].corr;

            qtest_writel(q, b + o + EA_SEC_EN_SET0, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_EN_SET0), ==, 1);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_EN_CLR0), ==, 1);
            g_assert_false(esm_raw(q, ev));
            qtest_writel(q, b + o + EA_SEC_EN_CLR0, 1);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_EN_SET0), ==, 0);
            /* pending, not enabled: no event */
            qtest_writel(q, b + o + EA_SEC_STATUS0, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_STATUS0), ==, 1);
            g_assert_false(esm_raw(q, ev));
            /* W1TS: a 0 written clears nothing */
            qtest_writel(q, b + o + EA_SEC_STATUS0, 0);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_STATUS0), ==, 1);
            qtest_writel(q, b + o + EA_SEC_EN_SET0, 1);
            g_assert_true(esm_raw(q, ev));
            /* the level goes with the enable: clear it, the ESM re-arms */
            qtest_writel(q, b + o + EA_SEC_EN_CLR0, 1);
            esm_clear(q, ev);
            g_assert_false(esm_raw(q, ev));
            qtest_writel(q, b + o + EA_SEC_EN_SET0, 1);
            g_assert_true(esm_raw(q, ev));
            /* the endpoint's CLR field drops a status software set */
            svbus_write(q, b, EP_ERR_STAT1, d ? 0x400 : 0x100);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_STATUS0), ==, 0);
            esm_clear(q, ev);
            g_assert_false(esm_raw(q, ev));
            /* the other kind is untouched */
            g_assert_cmphex(qtest_readl(q, b + (d ? 0 : 0x100) +
                                        EA_SEC_STATUS0), ==, 0);
        }
    }
    qtest_quit(q);
}

/*
 * The outputs seen at the aggregator (sysbus-irq 0 corrected level,
 * 1 uncorrected level, 2/3 their pulses): a pulse for each new error,
 * EOI re-pulses while still pending and not otherwise.
 */
static void test_eoi_pulse(void)
{
    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        QTestState *q = start();
        uint64_t b = aggr[i].addr;
        g_autofree char *path = g_strdup_printf("/machine/soc/%s",
                                                aggr[i].name);

        g_test_message("%s", path);
        qtest_irq_intercept_out_named(q, path, "sysbus-irq");
        for (int d = 0; d < 2; d++) {
            uint64_t o = d ? 0x100 : 0;
            unsigned n = qtest_get_irq_raises(q, 2 + d);
            unsigned other = qtest_get_irq_raises(q, 2 + !d);

            g_assert_false(qtest_get_irq(q, d));
            /* EOI with nothing pending: no pulse */
            qtest_writel(q, b + o + EA_SEC_EOI, 1);
            g_assert_cmpuint(qtest_get_irq_raises(q, 2 + d), ==, n);
            /* a new error, enabled: the level and one pulse */
            qtest_writel(q, b + o + EA_SEC_EN_SET0, 1);
            qtest_writel(q, b + o + EA_SEC_STATUS0, 1);
            g_assert_true(qtest_get_irq(q, d));
            g_assert_cmpuint(qtest_get_irq_raises(q, 2 + d), ==, ++n);
            /* EOI 0: nothing; EOI 1 while pending: one more pulse */
            qtest_writel(q, b + o + EA_SEC_EOI, 0);
            g_assert_cmpuint(qtest_get_irq_raises(q, 2 + d), ==, n);
            qtest_writel(q, b + o + EA_SEC_EOI, 1);
            g_assert_cmpuint(qtest_get_irq_raises(q, 2 + d), ==, ++n);
            g_assert_cmphex(qtest_readl(q, b + o + EA_SEC_EOI), ==, 0);
            /* the other kind's lines did not move */
            g_assert_false(qtest_get_irq(q, !d));
            g_assert_cmpuint(qtest_get_irq_raises(q, 2 + !d), ==, other);
            /* serviced: the level drops, EOI pulses no more */
            svbus_write(q, b, EP_ERR_STAT1, d ? 0x400 : 0x100);
            g_assert_false(qtest_get_irq(q, d));
            qtest_writel(q, b + o + EA_SEC_EOI, 1);
            g_assert_cmpuint(qtest_get_irq_raises(q, 2 + d), ==, n);
            qtest_writel(q, b + o + EA_SEC_EN_CLR0, 1);
        }
        qtest_quit(q);
    }
}

/*
 * A forced SEC, then DED, on the RAM (the FIFO the model has no accesses
 * of reports at once): ECC_ERR_STAT1 counts, the status bit, the ESM event,
 * ERROR_ONCE drops the force bit; the CLR fields count down and clear.
 */
static void test_inject(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;
        uint32_t st;

        g_test_message("%s", aggr[i].name);
        qtest_writel(q, b + EA_SEC_EN_SET0, 1);
        qtest_writel(q, b + EA_DED_EN_SET0, 1);
        svbus_write(q, b, EP_ERR_CTRL1, 7);
        svbus_write(q, b, EP_CTRL, CTRL_RESET | CTRL_FORCE_SEC | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
        g_assert_true(esm_raw(q, aggr[i].corr));
        g_assert_false(esm_raw(q, aggr[i].uncorr));
        g_assert_cmphex(svbus_read(q, b, EP_CTRL) & CTRL_FORCE_SEC, ==, 0);
        st = svbus_read(q, b, EP_ERR_STAT1);
        g_assert_cmphex(st & 3, ==, 1);             /* ECC_SEC 1 */
        g_assert_cmphex(st & 0xc, ==, 0);           /* ECC_DED 0 */
        svbus_write(q, b, EP_CTRL, CTRL_RESET | CTRL_FORCE_DED | CTRL_ONCE);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 1);
        g_assert_true(esm_raw(q, aggr[i].uncorr));
        st = svbus_read(q, b, EP_ERR_STAT1);
        g_assert_cmphex(st & 0xc, ==, 4);           /* ECC_DED 1 */
        /* the CLR fields (R/WD) count down: status bits drop */
        svbus_write(q, b, EP_ERR_STAT1, 0x100);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 1);
        svbus_write(q, b, EP_ERR_STAT1, 0x400);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
        g_assert_cmphex(svbus_read(q, b, EP_ERR_STAT1) & 0xf, ==, 0);
        /* forcing nothing with checks off: no error */
        svbus_write(q, b, EP_CTRL, CTRL_RESET);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 0);
    }
    qtest_quit(q);
}

/*
 * AGGR_ENABLE_SET/CLR (PARITY bit 0, TIMEOUT bit 1; R/W1TS, R/W1TC) and
 * AGGR_STATUS_SET/CLR (PARITY 1:0, TIMEOUT 3:2: R/WI counts up by one per
 * field written non-zero, saturating at 3; R/WD counts down; both read
 * the counts); an enabled non-zero count is an uncorrected error.
 */
static void test_aggr(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;
        int ev = aggr[i].uncorr;

        g_test_message("%s", aggr[i].name);
        qtest_writel(q, b + EA_AGGR_EN_SET, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 3);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_CLR), ==, 3);
        qtest_writel(q, b + EA_AGGR_EN_CLR, 1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 2);
        qtest_writel(q, b + EA_AGGR_EN_CLR, 2);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);

        /* PARITY counts 1, 2, 3, 3 */
        for (int k = 1; k <= 4; k++) {
            qtest_writel(q, b + EA_AGGR_ST_SET, 1);
            g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, MIN(k, 3));
        }
        /* TIMEOUT once (any non-zero field value counts one) */
        qtest_writel(q, b + EA_AGGR_ST_SET, 0xc);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 0x7);
        g_assert_false(esm_raw(q, ev));         /* not enabled */
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
        /* TIMEOUT enabled: the uncorrected event */
        qtest_writel(q, b + EA_AGGR_EN_SET, 2);
        g_assert_true(esm_raw(q, ev));
        g_assert_false(esm_raw(q, aggr[i].corr));
        /* TIMEOUT counted down to 0: the level drops, the ESM re-arms */
        qtest_writel(q, b + EA_AGGR_ST_CLR, 4);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x3);
        esm_clear(q, ev);
        g_assert_false(esm_raw(q, ev));
        /* PARITY enabled (count 3) */
        qtest_writel(q, b + EA_AGGR_EN_SET, 1);
        g_assert_true(esm_raw(q, ev));
        for (int k = 2; k >= 0; k--) {
            qtest_writel(q, b + EA_AGGR_ST_CLR, 2);
            g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, k);
        }
        qtest_writel(q, b + EA_AGGR_ST_CLR, 3);  /* stays 0 */
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        esm_clear(q, ev);
        g_assert_false(esm_raw(q, ev));
        qtest_writel(q, b + EA_AGGR_EN_CLR, 3);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);
    }
    qtest_quit(q);
}

/* the read-only pointers of both hosts, 16-bit (their width) and 32-bit */
static void test_ptr(void)
{
    static const uint64_t host[2] = { 0x04f80000ULL, 0x04fb0000ULL };
    static const struct {
        uint32_t off;
        uint16_t val;
    } ptr[] = {
        { 0x0e0, 0x100 }, { 0x0e2, 0x110 }, { 0x0e4, 0x120 },
        { 0x0e6, 0x130 }, { 0x0e8, 0x140 },
    };
    QTestState *q = start();

    for (int h = 0; h < 2; h++) {
        uint64_t b = host[h];

        g_test_message("MMCSD%d host @0x%" PRIx64, h, b);
        for (int i = 0; i < ARRAY_SIZE(ptr); i++) {
            g_assert_cmphex(qtest_readw(q, b + ptr[i].off), ==, ptr[i].val);
            qtest_writew(q, b + ptr[i].off, 0xffff);
            qtest_writew(q, b + ptr[i].off, 0);
            g_assert_cmphex(qtest_readw(q, b + ptr[i].off), ==, ptr[i].val);
        }
        qtest_writel(q, b + 0x0e0, 0);
        qtest_writel(q, b + 0x0e4, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, b + 0x0e0), ==, 0x01100100);
        g_assert_cmphex(qtest_readl(q, b + 0x0e4), ==, 0x01300120);
        g_assert_cmphex(qtest_readw(q, b + 0x0e8), ==, 0x0140);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mmcsd-regs/ptr", test_ptr);
    qtest_add_func("/j784s4-mmcsd-regs/ecc-reset", test_reset);
    qtest_add_func("/j784s4-mmcsd-regs/ecc-vector", test_vector);
    qtest_add_func("/j784s4-mmcsd-regs/ecc-status-enable-esm",
                   test_status_enable_esm);
    qtest_add_func("/j784s4-mmcsd-regs/ecc-eoi-pulse", test_eoi_pulse);
    qtest_add_func("/j784s4-mmcsd-regs/ecc-inject", test_inject);
    qtest_add_func("/j784s4-mmcsd-regs/ecc-aggr", test_aggr);
    return g_test_run();
}
