/*
 * QTest for the J784S4 DDRSS model's MSMC2DDR bridge: inline ECC errors
 * (injected the way TI U-Boot's `ddr ecc_err` does), the bridge's opcode,
 * EDC errors (their logs and the write itself) and AXI timeout events
 * and the global error lines (through the
 * model's test inputs), the performance counters' other selections, which
 * DDRSS serves an address with several active, the ECC cache's last line,
 * SDRAM_3QT and the index clamp, the LPSC reset of DDR2 and DDR3, the
 * ECC aggregators' EDC interconnect endpoints and AGGR registers, the
 * leaky/drain threshold fix-ups and PI_153 after the init.
 *
 * TI: TRM SPRUJ52E 8.2.3.1.4-8.2.3.1.8, 8.2.3.2, 8.1.2.14.6; register
 * workbook sheets 79 (DDRSS0) and 76 (CTRL_MMR0); TI U-Boot 11.02.18
 * cmd/ti/ddr4.c, drivers/ram/k3-ddrss/k3-ddrss.c.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SS(n)               (0x02980000ULL + (n) * 0x20000)
#define CTL(n)              (0x02990000ULL + (n) * 0x20000)
#define AGGR_CTL(n)         (0x4d200b0000ULL + (n) * 0xc00)
#define DDR                 0x80000000ULL

#define V2A_CTL             0x020
#define V2A_AERR_LOG1       0x070
#define V2A_AERR_LOG2       0x074
#define V2A_OERR_LOG        0x078
#define V2A_1B_ERR_CNT      0x080
#define V2A_1B_ERR_LOG1     0x084
#define V2A_1B_ERR_LOG2     0x088
#define V2A_2B_ERR_LOG1     0x08c
#define V2A_2B_ERR_LOG2     0x090
#define V2A_BUS_TO          0x09c
#define V2A_INT_RAW         0x0a0
#define V2A_INT_STAT        0x0a4
#define V2A_INT_SET         0x0a8
#define PERF_CNT_SEL        0x100
#define PERF_CNT(k)         (0x104 + 4 * ((k) - 1))
#define ECC_CTRL            0x120
#define ECC_RID_INDX        0x124
#define ECC_RID_VAL         0x128
#define ECC_R0_STR          0x130
#define ECC_R0_END          0x134
#define ECC_1B_ERR_CNT      0x150
#define ECC_1B_ERR_THRSH    0x154
#define ECC_1B_ERR_ADR      0x158
#define ECC_1B_ERR_MSK      0x15c
#define ECC_2B_ERR_ADR      0x160
#define ECC_2B_ERR_MSK      0x164

#define OERR                (1u << 0)
#define AERR                (1u << 1)
#define TOERR               (1u << 2)
#define ECC1B               (1u << 3)
#define ECC2B               (1u << 4)
#define ECCM1B              (1u << 5)

#define ESM0_RAW(ev)        (0x00700400ULL + ((ev) / 32) * 0x20)
#define ESM_BIT(ev)         (1u << ((ev) % 32))
/* QEMU GIC inputs: the appendix's SPI_IN_n (INTID n) less 32 */
#define SPI_V2A_ERR0        (249 - 32)
#define SPI_HS_PHY0         (250 - 32)
#define SPI_HS_PHY1         (254 - 32)

#define PSC0                0x00400000ULL
#define BOLTON_PSC0         0x00420000ULL

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* CTRL_MMR0 partition 5 (the DDR registers) unlocked */
    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static void input(QTestState *qts, const char *prop, uint64_t val)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                         "'path':'/machine/soc/ddrss','property':%s,"
                         "'value':%lld}}", prop, (long long)val);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/* ESM0 raw event bit: level events show while the line is high */
static bool esm(QTestState *qts, int ev)
{
    qtest_writel(qts, ESM0_RAW(ev) + 4, ESM_BIT(ev));
    return qtest_readl(qts, ESM0_RAW(ev)) & ESM_BIT(ev);
}

/* TI U-Boot's `ddr ecc_err`: the range off, data ^ err written, range on */
static void ecc_inject(QTestState *qts, uint64_t addr, uint64_t err)
{
    uint32_t str = qtest_readl(qts, SS(0) + ECC_R0_STR);
    uint32_t end = qtest_readl(qts, SS(0) + ECC_R0_END);

    qtest_writel(qts, SS(0) + ECC_R0_END, str);
    qtest_writel(qts, SS(0) + ECC_R0_STR, end);
    qtest_writeq(qts, addr, qtest_readq(qts, addr) ^ err);
    qtest_writel(qts, SS(0) + ECC_R0_END, end);
    qtest_writel(qts, SS(0) + ECC_R0_STR, str);
}

/*
 * Inline ECC (TRM 8.2.3.1.4, 8.2.3.1.4.2): a 1-bit error is corrected in
 * the returned data, counted, its address in the 2-deep FIFO, ECC1BERR at
 * the threshold; the SDRAM is not corrected until software rewrites it; a
 * 2-bit error returns zeroes with ECC2BERR and its own log; 1-bit errors
 * in two data words of one burst are ECCM1BERR.
 */
static void test_ecc(void)
{
    QTestState *qts = start();
    const uint64_t a = DDR + 0x00100040, b = DDR + 0x00200088;
    const uint64_t pat = 0x1122334455667788ULL;

    for (int k = 0; k < 16; k++) {
        qtest_writeq(qts, DDR + 0x00100000 + 8 * k, pat + k);
    }
    qtest_writeq(qts, a, pat);
    qtest_writeq(qts, b, ~pat);
    /* k3_ddrss_lpddr4_ecc_init(): range 0 = the first 256 MB */
    qtest_writel(qts, SS(0) + ECC_R0_STR, 0);
    qtest_writel(qts, SS(0) + ECC_R0_END, 0x0fff);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x13);      /* EN, RMW_EN, WR_ALLOC */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_CNT, 1);
    qtest_writel(qts, SS(0) + V2A_INT_SET, ECC1B | ECC2B | ECCM1B);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x17);      /* ECC_CK */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_THRSH, 1);

    /* no error: nothing counted */
    g_assert_cmphex(qtest_readq(qts, a), ==, pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 0);

    /* one flipped bit */
    ecc_inject(qts, a, 1ull << 17);
    g_assert_cmphex(qtest_readq(qts, a), ==, pat);          /* corrected */
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, ECC1B);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_STAT), ==, ECC1B);
    g_assert_true(esm(qts, 298));       /* DDR0_DDRSS_DRAM_ECC_CORR_ERR */
    g_assert_false(esm(qts, 299));
    /* the line's address (64-byte units), quantum 0 of the line */
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==,
                    0x00100040 >> 6);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_MSK), ==, 0x1);
    /* service: count cleared by 1 only, FIFO popped, status W1C */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_CNT, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 1);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_CNT, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 0);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_MSK), ==, 0);
    qtest_writel(qts, SS(0) + V2A_INT_STAT, ECC1B);
    g_assert_false(esm(qts, 298));

    /* "the SDRAM is not corrected": the next read counts again */
    g_assert_cmphex(qtest_readl(qts, a), ==, (uint32_t)pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, ECC1B);
    /* below the threshold no interrupt: threshold 5, count 1 -> 2 */
    qtest_writel(qts, SS(0) + V2A_INT_STAT, ECC1B);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_THRSH, 5);
    qtest_readq(qts, a);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    /* software rewrites the word: no error any more */
    qtest_writeq(qts, a, pat);
    qtest_readq(qts, a);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 2);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_CNT, 1);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==, 0);

    /* ECC_CK off: an error is not looked for */
    ecc_inject(qts, a, 1);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x13);
    g_assert_cmphex(qtest_readq(qts, a), ==, pat ^ 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 0);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x17);
    qtest_writeq(qts, a, pat);

    /* two flipped bits: zeroes, ECC2BERR, the 2-bit log; no 1-bit count */
    ecc_inject(qts, b, 0x3);
    g_assert_cmphex(qtest_readq(qts, b), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, ECC2B);
    g_assert_true(esm(qts, 299));       /* DDR0_DDRSS_DRAM_ECC_UNCORR_ERR */
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_2B_ERR_ADR), ==,
                    0x00200080 >> 6);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_2B_ERR_MSK), ==, 0x2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 0);
    qtest_writel(qts, SS(0) + ECC_2B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_2B_ERR_ADR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_2B_ERR_MSK), ==, 0);
    qtest_writel(qts, SS(0) + V2A_INT_STAT, ECC2B);
    g_assert_false(esm(qts, 299));
    qtest_writeq(qts, b, ~pat);
    g_assert_cmphex(qtest_readq(qts, b), ==, ~pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);

    /* 1-bit errors in two data words of one burst: ECCM1BERR, uncorrected */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_THRSH, 0);     /* no ECC1BERR */
    ecc_inject(qts, DDR + 0x00100000, 1);
    ecc_inject(qts, DDR + 0x00100010, 1ull << 63);
    g_assert_cmphex(qtest_readq(qts, DDR + 0x00100000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, ECCM1B);
    g_assert_true(esm(qts, 299));
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==,
                    0x00100000 >> 6);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_MSK), ==, 0x5);
    /* COR_ECC_THRESH = 2: "3 or more": the two are corrected now */
    qtest_writel(qts, SS(0) + V2A_INT_STAT, ECCM1B);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x217);
    g_assert_cmphex(qtest_readq(qts, DDR + 0x00100000), ==, pat);
    g_assert_cmphex(qtest_readq(qts, DDR + 0x00100010), ==, pat + 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    /* the FIFO is 2 deep: a third line's error is not logged */
    ecc_inject(qts, DDR + 0x00100040, 2);
    qtest_readq(qts, DDR + 0x00100040);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==,
                    0x00100000 >> 6);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==, 0);

    /* an address outside the protected range is never checked */
    qtest_writeq(qts, DDR + 0x20000000, pat);
    ecc_inject(qts, DDR + 0x20000000, 0xff);
    g_assert_cmphex(qtest_readq(qts, DDR + 0x20000000), ==, pat ^ 0xff);
    qtest_quit(qts);
}

/* TRM 8.2.3.1.5: an unsupported opcode: OERR, the first one logged */
static void test_opcode(void)
{
    QTestState *qts = start();

    qtest_writel(qts, SS(0) + V2A_INT_SET, OERR);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    input(qts, "test-opcode-err", 0x2a << 12 | 0x123);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, OERR);
    g_assert_true(qtest_get_irq(qts, SPI_V2A_ERR0));
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_OERR_LOG), ==, 0x2a123);
    g_assert_cmphex(qtest_readl(qts, SS(1) + V2A_INT_RAW), ==, 0);
    /* the log keeps the earliest VBUSM.C command with a bad opcode */
    input(qts, "test-opcode-err", 0x15 << 12 | 0x456);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_OERR_LOG), ==, 0x2a123);
    qtest_writel(qts, SS(0) + V2A_OERR_LOG, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_OERR_LOG), ==, 0x2a123);
    qtest_writel(qts, SS(0) + V2A_OERR_LOG, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_OERR_LOG), ==, 0);
    input(qts, "test-opcode-err", 3u << 28 | 0x15 << 12 | 0x456);
    g_assert_cmphex(qtest_readl(qts, SS(3) + V2A_OERR_LOG), ==, 0x15456);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_OERR_LOG), ==, 0);
    qtest_writel(qts, SS(0) + V2A_INT_STAT, OERR);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    qtest_quit(qts);
}

/* TRM 8.2.3.1.7: EDC errors on write data: count, logs, the aggregator */
static void test_edc(void)
{
    QTestState *qts = start();
    const uint64_t adr = 0x12345660;

    qtest_writel(qts, AGGR_CTL(0) + 0x080, 0x10);   /* SEC enable, bit 4 */
    qtest_writel(qts, AGGR_CTL(0) + 0x180, 0x10);   /* DED enable */
    g_assert_false(esm(qts, 294));
    input(qts, "test-edc-err", 0x101ull << 48 | 0xabcull << 36 | adr);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_CNT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_LOG1), ==,
                    0x101 << 16 | 0xabc);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_LOG2), ==, adr >> 5);
    g_assert_cmphex(qtest_readl(qts, AGGR_CTL(0) + 0x040), ==, 0x10);
    g_assert_true(esm(qts, 294));       /* DDR0 CTL_ECC_AGGR_CORR_ERR */
    g_assert_false(esm(qts, 295));
    /* a second one: counted, the log keeps the first */
    input(qts, "test-edc-err", 0x002ull << 48 | 0x111ull << 36 | 0x40);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_CNT), ==, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_LOG2), ==, adr >> 5);
    qtest_writel(qts, SS(0) + V2A_1B_ERR_LOG1, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_LOG1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_LOG2), ==, 0);
    qtest_writel(qts, SS(0) + V2A_1B_ERR_CNT, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_CNT), ==, 0);
    /* a 2-bit error: its own log, the DED status, no count */
    input(qts, "test-edc-err", 1ull << 59 | 0x222ull << 36 | adr);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_2B_ERR_LOG1), ==, 0x222);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_2B_ERR_LOG2), ==, adr >> 5);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_1B_ERR_CNT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, AGGR_CTL(0) + 0x140), ==, 0x10);
    g_assert_true(esm(qts, 295));
    qtest_writel(qts, SS(0) + V2A_2B_ERR_LOG1, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_2B_ERR_LOG2), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 8.2.3.1.7: the write whose data had an EDC error still goes to the
 * SDRAM: corrected for a 1-bit error, "as a normal write" corrupting the
 * SDRAM for a 2-bit one, with no write error status. The test input's
 * write carries the quantum's data already there; a 2-bit error flips the
 * input's bit position and the next bit of the 256-bit quantum.
 */
static void test_edc_write(void)
{
    QTestState *qts = start();
    const uint64_t a = 0x00300020;          /* a 256-bit quantum */
    const uint64_t pat = 0x0123456789abcdefULL;

    for (int k = 0; k < 4; k++) {
        qtest_writeq(qts, DDR + a + 8 * k, pat + k);
    }
    qtest_writel(qts, SS(0) + PERF_CNT_SEL, 0);     /* all four: writes */
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 0);

    /* 1-bit: "corrected and written to the SDRAM": one write, data intact */
    input(qts, "test-edc-err", 0x005ull << 48 | 0x333ull << 36 | (a + 8));
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 1);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(qtest_readq(qts, DDR + a + 8 * k), ==, pat + k);
    }
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);

    /* 2-bit: the write is done as is, bits 63 and 64 of the quantum */
    input(qts, "test-edc-err", 1ull << 59 | 0x03full << 48 |
          0x444ull << 36 | (a + 0x1f));
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 2);
    g_assert_cmphex(qtest_readq(qts, DDR + a), ==, pat ^ (1ull << 63));
    g_assert_cmphex(qtest_readq(qts, DDR + a + 8), ==, (pat + 1) ^ 1);
    g_assert_cmphex(qtest_readq(qts, DDR + a + 16), ==, pat + 2);
    g_assert_cmphex(qtest_readq(qts, DDR + a + 24), ==, pat + 3);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_2B_ERR_LOG2), ==, a >> 5);
    /* no error status: no bridge event, the neighbours untouched */
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DDR + a - 8), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DDR + a + 32), ==, 0);

    /*
     * Under inline ECC the bridge computes the ECC of the data it writes:
     * a quantum with a pending 1-bit ECC error, overwritten by a 2-bit
     * EDC write, reads back corrupted but with no ECC error.
     */
    qtest_writel(qts, SS(0) + ECC_R0_STR, 0);
    qtest_writel(qts, SS(0) + ECC_R0_END, 0x0fff);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x13);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x17);
    ecc_inject(qts, DDR + a + 16, 1ull << 3);
    input(qts, "test-edc-err", 1ull << 59 | 0x0ffull << 48 | a);
    g_assert_cmphex(qtest_readq(qts, DDR + a), ==, pat ^ (1ull << 63) ^ 1);
    g_assert_cmphex(qtest_readq(qts, DDR + a + 16), ==, (pat + 2) ^ (1 << 3));
    g_assert_cmphex(qtest_readq(qts, DDR + a + 24), ==,
                    (pat + 3) ^ (1ull << 63));
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    /* the injecting CPU write and this one */
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 4);

    /* DDRSS1 serves no address with DDRSS0 alone active: nothing written */
    input(qts, "test-edc-err", 1ull << 60 | 1ull << 59 | a);
    g_assert_cmphex(qtest_readl(qts, SS(1) + V2A_2B_ERR_LOG2), ==, a >> 5);
    g_assert_cmphex(qtest_readq(qts, DDR + a + 8), ==, (pat + 1) ^ 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 4);
    qtest_quit(qts);
}

/*
 * TRM 8.2.3.1.8: the AXI interface hangs: TOERR, error responses; the
 * timeout mode lasts after the hang, until BUS_TIMER = 0 or a DDRSS reset.
 * The counter runs from the first command that cannot go and expires
 * BUS_TIMER x 16 DDR clocks later (1066 MHz in the model: BUS_TIMER 1000h
 * is 65536 cycles, 61478 ns; the reset value FFFFFFh 251815609 ns).
 */
static void test_axi_timeout(void)
{
    QTestState *qts = start();

    qtest_writel(qts, DDR + 0x1000, 0xcafe0001);
    qtest_writel(qts, SS(0) + V2A_INT_SET, TOERR);
    /* the reset value; no count while no command is pending */
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_BUS_TO), ==, 0xffffff);
    input(qts, "test-axi-hang", 1);
    qtest_clock_step(qts, 300000000);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    /* a read cannot go: no timeout within 251815609 ns */
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0);
    qtest_clock_step(qts, 251815608);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    /* the interface works again first: the command goes, no timeout */
    input(qts, "test-axi-hang", 0);
    qtest_clock_step(qts, 300000000);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0xcafe0001);

    /* BUS_TIMER 1000h: TOERR at 61478 ns, a second access moves nothing */
    qtest_writel(qts, SS(0) + V2A_BUS_TO, 0x1000);
    input(qts, "test-axi-hang", 1);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0);
    qtest_clock_step(qts, 30000);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0);
    qtest_clock_step(qts, 31477);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, TOERR);
    g_assert_true(qtest_get_irq(qts, SPI_V2A_ERR0));
    /* the interface works again: still "terminates any new commands" */
    input(qts, "test-axi-hang", 0);
    qtest_writel(qts, SS(0) + V2A_INT_STAT, TOERR);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    qtest_writel(qts, DDR + 0x1000, 0xdead0002);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    /* BUS_TIMER = 0 exits the timeout mode; the write was terminated */
    qtest_writel(qts, SS(0) + V2A_BUS_TO, 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0xcafe0001);

    /* again, left by the DDRSS reset (LPSC_EMIF_CFG_0, PSC0 module 15) */
    qtest_writel(qts, SS(0) + V2A_BUS_TO, 0x100);
    qtest_writel(qts, PSC0 + 0xa00 + 4 * 15, 3);
    qtest_writel(qts, PSC0 + 0x120, 1);
    input(qts, "test-axi-hang", 1);
    qtest_readl(qts, DDR + 0x1000);
    qtest_clock_step(qts, 3842);             /* 100h x 16 cycles: 3842 ns */
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, TOERR);
    input(qts, "test-axi-hang", 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0);
    qtest_writel(qts, PSC0 + 0xa00 + 4 * 15, 0);
    qtest_writel(qts, PSC0 + 0x120, 1);
    qtest_writel(qts, PSC0 + 0xa00 + 4 * 15, 3);
    qtest_writel(qts, PSC0 + 0x120, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_BUS_TO), ==, 0xffffff);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0xcafe0001);
    qtest_quit(qts);
}

/* The controller's and PHY's global error lines (TRM 8.2.3.2, appendix) */
static void test_global_err(void)
{
    QTestState *qts = start();

    g_assert_false(qtest_get_irq(qts, SPI_HS_PHY0));
    input(qts, "test-global-err", 0x1);         /* DDR0 HS_PHY */
    g_assert_true(qtest_get_irq(qts, SPI_HS_PHY0));
    g_assert_true(esm(qts, 34));
    g_assert_false(esm(qts, 33));
    input(qts, "test-global-err", 0x6);         /* DDR0 fatal, non-fatal */
    g_assert_false(qtest_get_irq(qts, SPI_HS_PHY0));
    g_assert_false(esm(qts, 34));
    g_assert_true(esm(qts, 33));
    g_assert_true(esm(qts, 32));
    input(qts, "test-global-err", 0x1 << 4);    /* DDR1 HS_PHY: SPI_IN 254 */
    g_assert_false(esm(qts, 33));
    g_assert_true(qtest_get_irq(qts, SPI_HS_PHY1));
    input(qts, "test-global-err", 0);
    g_assert_false(qtest_get_irq(qts, SPI_HS_PHY1));
    qtest_quit(qts);
}

/*
 * Several DDRSS active (TRM 8.1.2.14.6; sheet 76 14100h-14110h): 4 KB
 * stripes in turn over the four, each DDRSS counting its own commands,
 * and each checking its own SDRAM size at its own address.
 */
static void test_multi_ddr(void)
{
    QTestState *qts = start();

    /* written before the load: no effect yet (all to DDRSS0) */
    qtest_writel(qts, 0x00114100, 3u << 24 | 12u << 16 | 3);
    qtest_writel(qts, 0x00114104, 0xf);
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, SS(n) + PERF_CNT(1)), ==, 0);
    }
    qtest_writel(qts, DDR, 1);
    qtest_writel(qts, DDR + 0x1000, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, SS(1) + PERF_CNT(1)), ==, 0);
    /* DDR_CFG_LOAD = 0110b */
    qtest_writel(qts, 0x00114110, 0x60000000);
    for (int k = 0; k < 8; k++) {
        qtest_writel(qts, DDR + 0x1000 * k, 0x100 + k);
    }
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 4);
    for (int n = 1; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, SS(n) + PERF_CNT(1)), ==, 2);
        g_assert_cmphex(qtest_readl(qts, SS(n) + PERF_CNT(2)), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, DDR + 0x6000), ==, 0x106);
    g_assert_cmphex(qtest_readl(qts, SS(2) + PERF_CNT(2)), ==, 1);
    /* a later change is not latched */
    qtest_writel(qts, 0x00114104, 0x1);
    qtest_writel(qts, 0x00114110, 0x60000000);
    qtest_writel(qts, DDR + 0x3000, 0x103);
    g_assert_cmphex(qtest_readl(qts, SS(3) + PERF_CNT(1)), ==, 3);

    /* DDRSS1 has 256 MB: its stripes from 1 GB on are beyond it */
    qtest_writel(qts, SS(1) + V2A_CTL,
                 (qtest_readl(qts, SS(1) + V2A_CTL) & ~0x3e0u) | 12 << 5);
    qtest_writel(qts, DDR + 0x3fffd000, 0x11);      /* DDRSS1, its last 4 KB */
    g_assert_cmphex(qtest_readl(qts, DDR + 0x3fffd000), ==, 0x11);
    g_assert_cmphex(qtest_readl(qts, SS(1) + V2A_INT_RAW), ==, 0);
    qtest_writel(qts, DDR + 0x40000000, 0x22);      /* DDRSS0: fine */
    g_assert_cmphex(qtest_readl(qts, DDR + 0x40000000), ==, 0x22);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x40001010), ==, 0); /* DDRSS1 */
    g_assert_cmphex(qtest_readl(qts, SS(1) + V2A_INT_RAW), ==, AERR);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    /* its own address: 256 MB + 0x10 */
    g_assert_cmphex(qtest_readl(qts, SS(1) + V2A_AERR_LOG2), ==, 0x1000);
    g_assert_cmphex(qtest_readl(qts, SS(1) + V2A_AERR_LOG1), ==, 0x10 << 16);
    qtest_quit(qts);
}

/* The flat view of the system address space has the bridge's overlay at base */
static bool overlay_at(QTestState *qts, const char *base)
{
    g_autofree char *mtree = qtest_hmp(qts, "info mtree -f");
    g_autofree char *want = g_strdup_printf("%s-", base);
    const char *as = strstr(mtree, "AS \"memory\"");
    const char *end, *p;

    g_assert(as);
    end = strstr(as, "FlatView #");
    for (p = strstr(as, "ti-j7-ddrss.bridge0-beyond"); p && (!end || p < end);
         p = strstr(p + 1, "ti-j7-ddrss.bridge0-beyond")) {
        const char *line = p;

        while (line > as && line[-1] != '\n') {
            line--;
        }
        if (strstr(line, want) && strstr(line, want) < p) {
            return true;
        }
    }
    return false;
}

static bool overlay_any(QTestState *qts)
{
    g_autofree char *mtree = qtest_hmp(qts, "info mtree -f");
    const char *as = strstr(mtree, "AS \"memory\"");
    const char *end, *p;

    g_assert(as);
    end = strstr(as, "FlatView #");
    p = strstr(as, "ti-j7-ddrss.bridge0-beyond");
    return p && (!end || p < end);
}

/*
 * The hybrid setting TI's J742S2 R5 SPL latches (MULTI_DDR_CFG0 0x000b0003:
 * granule 128 B, window 16 GB; MULTI_DDR_CFG1 0x203: EMIF0 and EMIF1
 * active, EMIF1 separated, not interleaved; V2A_CTL 0x0ff18253 on both:
 * REGION_IDX 19 > SDRAM_IDX 18). Every address is inside its DDRSS's SDRAM,
 * so no bridge overlay may cover the DDR: under one a DMA master's
 * "memory only" access (the MMCSD's ADMA data) is refused as not RAM, and
 * the SPL's eMMC read of tispl.bin failed (j742s2-tiboot3, -70).
 */
static void test_hybrid_sep(void)
{
    QTestState *qts = start();

    for (int n = 0; n < 2; n++) {
        qtest_writel(qts, SS(n) + V2A_CTL, 0x0ff18253);
    }
    qtest_writel(qts, 0x00114100, 0x000b0003);
    qtest_writel(qts, 0x00114104, 0x203);
    qtest_writel(qts, 0x00114110, 0x60000001);
    g_assert_false(overlay_any(qts));
    qtest_writel(qts, DDR + 0x22fff9c0, 0x5a5a);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x22fff9c0), ==, 0x5a5a);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);

    /* DDRSS0 (the window's only interleaved EMIF) has 256 MB: beyond it */
    qtest_writel(qts, SS(0) + V2A_CTL,
                 (qtest_readl(qts, SS(0) + V2A_CTL) & ~0x3e0u) | 12 << 5);
    g_assert_true(overlay_at(qts, "0000000090000000"));
    qtest_writel(qts, DDR + 0x0ffff000, 0x11);      /* its last 4 KB */
    g_assert_cmphex(qtest_readl(qts, DDR + 0x0ffff000), ==, 0x11);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x10000000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, AERR);
    qtest_quit(qts);
}

/* PERF_CNT_SEL (sheet 79 100h): MRR, MRW and RMW read commands */
static void test_perf_sel(void)
{
    QTestState *qts = start();

    /* counter 1 RMW reads (2), 2 writes (0), 3 MRR (6), 4 MRW (7) */
    qtest_writel(qts, SS(0) + PERF_CNT_SEL, 7 << 24 | 6 << 16 | 0 << 8 | 2);
    qtest_writel(qts, CTL(0) + 0x280, 1u << 24 | 5 << 8);   /* READ_MODEREG */
    qtest_writel(qts, CTL(0) + 0x280, 1u << 24 | 4 << 8);
    qtest_writel(qts, CTL(0) + 0x27c, 1u << 25 | 2);        /* WRITE_MODEREG */
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(3)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(4)), ==, 1);
    /* a sub-quantum write is a read-modify-write only with inline ECC */
    qtest_writel(qts, DDR + 0x100, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(2)), ==, 1);
    qtest_writel(qts, SS(0) + ECC_R0_STR, 0);
    qtest_writel(qts, SS(0) + ECC_R0_END, 0xfff);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x3);
    qtest_writel(qts, DDR + 0x100, 2);
    qtest_writeq(qts, DDR + 0x108, 3);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(1)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(2)), ==, 3);
    /* read-only; DDRSS1 saw nothing */
    qtest_writel(qts, SS(0) + PERF_CNT(2), 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + PERF_CNT(2)), ==, 3);
    g_assert_cmphex(qtest_readl(qts, SS(1) + PERF_CNT(2)), ==, 0);
    qtest_quit(qts);
}

/* V2A_CTL_REG: the index clamp and SDRAM_3QT; the ECC cache's last line */
static void test_v2a_ctl(void)
{
    QTestState *qts = start();
    uint32_t v = qtest_readl(qts, SS(0) + V2A_CTL);

    /* a value written above 0x13 reads back as 0x13 */
    qtest_writel(qts, SS(0) + V2A_CTL, v | 0x3ff);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_CTL) & 0x3ff, ==,
                    0x13 << 5 | 0x13);
    /* 256 MB with SDRAM_3QT is 192 MB */
    qtest_writel(qts, SS(0) + V2A_CTL, (v & ~0x3e0u) | 12 << 5 | 1 << 10);
    qtest_readl(qts, DDR + 0x0bfffffc);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    qtest_readl(qts, DDR + 0x0c000000);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, AERR);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG2), ==, 0x0c00);
    /* the log holds the first address until it is cleared */
    qtest_readl(qts, DDR + 0x0d001234);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG2), ==, 0x0c00);
    qtest_writel(qts, SS(0) + V2A_AERR_LOG1, 1);
    qtest_readb(qts, DDR + 0x0d001234);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG2), ==, 0x0d00);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG1), ==,
                    0x1234u << 16);

    /* all 128 ECC cache lines allocated: "unallocates the 127th" */
    for (uint32_t k = 0; k < 128; k++) {
        qtest_writel(qts, SS(2) + ECC_RID_INDX, k);
        qtest_writel(qts, SS(2) + ECC_RID_VAL, 0x8000 | k);
    }
    qtest_writel(qts, SS(2) + ECC_RID_INDX, 126);
    g_assert_cmphex(qtest_readl(qts, SS(2) + ECC_RID_VAL), ==, 0x8000 | 126);
    qtest_writel(qts, SS(2) + ECC_RID_INDX, 127);
    g_assert_cmphex(qtest_readl(qts, SS(2) + ECC_RID_VAL), ==, 127);
    qtest_quit(qts);
}

/* DDRSSn_RST for DDR2 (PSC0 121, PD 38) and DDR3 (BOLTON_PSC0 13, PD 3) */
static void test_lpsc(void)
{
    QTestState *qts = start();
    static const struct {
        uint64_t psc;
        int lpsc, pd, ddr;
    } t[] = { { PSC0, 121, 38, 2 }, { BOLTON_PSC0, 13, 3, 3 },
              { PSC0, 16, 0, 1 } };

    for (int k = 0; k < G_N_ELEMENTS(t); k++) {
        uint64_t ptcmd = t[k].psc + 0x120 + (t[k].pd >= 32 ? 4 : 0);
        int n = t[k].ddr;

        qtest_writel(qts, t[k].psc + 0x300 + 4 * t[k].pd, 1);
        qtest_writel(qts, t[k].psc + 0xa00 + 4 * t[k].lpsc, 3);
        qtest_writel(qts, ptcmd, 1u << (t[k].pd % 32));
        g_assert_cmphex(qtest_readl(qts, t[k].psc + 0x800 + 4 * t[k].lpsc) &
                        0x1f, ==, 3);
        qtest_writel(qts, CTL(n) + 0x50, 0x01010000);       /* CTL_20 */
        qtest_writel(qts, SS(n) + V2A_BUS_TO, 0x1234);
        qtest_writel(qts, AGGR_CTL(n) + 0x080, 0x3f);
        qtest_writel(qts, SS(n) + ECC_RID_VAL, 0x8001);
        qtest_writel(qts, CTL(0) + 0x50, 0x01000000);
        /* Disable (out of reset, clock off) is no reset */
        qtest_writel(qts, t[k].psc + 0xa00 + 4 * t[k].lpsc, 2);
        qtest_writel(qts, ptcmd, 1u << (t[k].pd % 32));
        g_assert_cmphex(qtest_readl(qts, CTL(n) + 0x50), ==, 0x01010000);
        /* SyncReset is */
        qtest_writel(qts, t[k].psc + 0xa00 + 4 * t[k].lpsc, 1);
        qtest_writel(qts, ptcmd, 1u << (t[k].pd % 32));
        qtest_writel(qts, t[k].psc + 0xa00 + 4 * t[k].lpsc, 3);
        qtest_writel(qts, ptcmd, 1u << (t[k].pd % 32));
        g_assert_cmphex(qtest_readl(qts, CTL(n) + 0x50), ==, 0);
        g_assert_cmphex(qtest_readl(qts, SS(n) + V2A_BUS_TO), ==, 0xffffff);
        g_assert_cmphex(qtest_readl(qts, AGGR_CTL(n) + 0x080), ==, 0);
        g_assert_cmphex(qtest_readl(qts, SS(n) + ECC_RID_VAL), ==, 0);
        g_assert_cmphex(qtest_readl(qts, CTL(0) + 0x50), ==, 0x01000000);
    }
    qtest_quit(qts);
}

/* An endpoint register over the aggregator's serial bus (TRM 12.10.6.2.3) */
static uint32_t sv_read(QTestState *qts, uint64_t aggr, int ram, int off)
{
    qtest_writel(qts, aggr + 0x08, off << 16 | 0x8000 | ram);
    g_assert_true(qtest_readl(qts, aggr + 0x08) & (1u << 24));
    return qtest_readl(qts, aggr + off);
}

static void sv_write(QTestState *qts, uint64_t aggr, int ram, int off,
                     uint32_t v)
{
    qtest_writel(qts, aggr + 0x08, ram);
    qtest_writel(qts, aggr + off, v);
}

/*
 * The aggregators' EDC interconnect endpoints (appendix sheet 9, TRM
 * 12.10.6.2.6, 12.10.6.3.9-13): what TI SDL's ddr_t7_ip_fma test does on
 * every endpoint of DDRn's CTL and CFG aggregators, a corrected error on
 * an EDC checker group, FORCE_N_BIT, a W1TS status bit, the VBUS
 * aggregator's one endpoint.
 */
static void test_aggr_edc(void)
{
    QTestState *qts = start();
    static const struct { int ddr, a, ram, grp; } par[] = {
        { 0, 0, 0, 4 }, { 1, 0, 2, 248 }, { 2, 2, 1, 16 }, { 3, 2, 5, 4 },
    };
    static const int esm_corr[4][3] = {
        { 294, 296, 292 }, { 346, 348, 344 }, { 354, 356, 352 },
        { 266, 268, 264 },
    };

    for (int k = 0; k < G_N_ELEMENTS(par); k++) {
        uint64_t b = AGGR_CTL(par[k].ddr) + par[k].a * 0x400;
        int ram = par[k].ram, ev = esm_corr[par[k].ddr][par[k].a] + 1;

        g_assert_cmphex(qtest_readl(qts, b + 0x0c), ==, 6);   /* NUM_RAMS */
        g_assert_cmphex(sv_read(qts, b, ram, 0x14), ==, 0x2);  /* CHECK */
        qtest_writel(qts, b + 0x200, 1);                  /* PARITY enable */
        g_assert_cmphex(qtest_readl(qts, b + 0x200), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x204), ==, 1);
        qtest_writel(qts, b + 0x180, 0x3f);               /* DED enables */
        sv_write(qts, b, ram, 0x18, 2 << 16 | par[k].grp);
        sv_write(qts, b, ram, 0x1c, 2);
        g_assert_false(esm(qts, ev));
        sv_write(qts, b, ram, 0x14, 0x20a);   /* CHECK, FORCE_SE, As */
        /* a parity checker: an uncorrected (injected) error */
        g_assert_cmphex(qtest_readl(qts, b + 0x140), ==, 1u << ram);
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 0);
        g_assert_true(esm(qts, ev));
        g_assert_false(esm(qts, ev - 1));
        g_assert_cmphex(sv_read(qts, b, ram, 0x14), ==, 0x202);
        g_assert_cmphex(sv_read(qts, b, ram, 0x20), ==,
                        par[k].grp << 16 | 0x4040);
        g_assert_cmphex(sv_read(qts, b, ram, 0x24), ==, 0);
        /* the clear of the count (SDL's ESM handler), then the EOI */
        sv_write(qts, b, ram, 0x20, 1u << 14);
        qtest_writel(qts, b + 0x13c, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x140), ==, 0);
        g_assert_false(esm(qts, ev));
        g_assert_cmphex(sv_read(qts, b, ram, 0x20), ==, par[k].grp << 16);
    }

    /* DDR0 CTL endpoint 2, group 20: an EDC checker corrects one bit */
    {
        uint64_t b = AGGR_CTL(0);

        qtest_writel(qts, b + 0x80, 0x3f);
        sv_write(qts, b, 2, 0x18, 7 << 16 | 20);
        sv_write(qts, b, 2, 0x14, 0x2a);      /* FORCE_SE | FORCE_N_BIT */
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 1u << 2);
        g_assert_true(esm(qts, 294));
        g_assert_false(esm(qts, 295));
        g_assert_cmphex(sv_read(qts, b, 2, 0x20), ==, 20 << 16 | 0x1010);
        g_assert_cmphex(sv_read(qts, b, 2, 0x24), ==, 7);
        /* FORCE_N_BIT: set up for the next bit, FORCE_SE dropped */
        g_assert_cmphex(sv_read(qts, b, 2, 0x18), ==, 8 << 16 | 20);
        g_assert_cmphex(sv_read(qts, b, 2, 0x14), ==, 0x22);
        /* a second: the count goes to 2; one clear leaves 1 pending */
        sv_write(qts, b, 2, 0x14, 0x2a);
        g_assert_cmphex(sv_read(qts, b, 2, 0x20) & 0xff, ==, 0x20);
        sv_write(qts, b, 2, 0x20, 1u << 12);
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 1u << 2);
        sv_write(qts, b, 2, 0x20, 1u << 12);
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 0);
        g_assert_false(esm(qts, 294));
        /* checkers off: no injection */
        sv_write(qts, b, 2, 0x14, 0x0);
        sv_write(qts, b, 2, 0x14, 0x8);
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 0);
        g_assert_cmphex(sv_read(qts, b, 2, 0x14), ==, 0x8);
        /* a W1TS bit stays until the endpoint's count is cleared */
        qtest_writel(qts, b + 0x40, 1u << 3);
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 1u << 3);
        g_assert_true(esm(qts, 294));
        sv_write(qts, b, 3, 0x20, 1u << 8);
        g_assert_cmphex(qtest_readl(qts, b + 0x40), ==, 0);
        /* the VBUS aggregator has one endpoint; RAM ID 1 is nothing */
        g_assert_cmphex(qtest_readl(qts, b + 0x40c), ==, 1);
        sv_write(qts, b + 0x400, 1, 0x18, 5);
        g_assert_cmphex(sv_read(qts, b + 0x400, 1, 0x18), ==, 0);
        sv_write(qts, b + 0x400, 0, 0x18, 5);
        g_assert_cmphex(sv_read(qts, b + 0x400, 0, 0x18), ==, 5);
    }
    qtest_quit(qts);
}

/* AGGR_ENABLE / AGGR_STATUS set and clear (sheet 79 200h-20Ch) */
static void test_aggr_status(void)
{
    QTestState *qts = start();
    uint64_t b = AGGR_CTL(1) + 0x800;       /* DDR1 CFG: ESM 344/345 */

    qtest_writel(qts, b + 0x208, 1);
    qtest_writel(qts, b + 0x208, 3);
    qtest_writel(qts, b + 0x208, 4);
    g_assert_cmphex(qtest_readl(qts, b + 0x208), ==, 0x6);
    g_assert_cmphex(qtest_readl(qts, b + 0x20c), ==, 0x6);
    g_assert_false(esm(qts, 345));
    qtest_writel(qts, b + 0x200, 2);        /* TIMEOUT enable */
    g_assert_true(esm(qts, 345));
    g_assert_false(esm(qts, 344));
    qtest_writel(qts, b + 0x20c, 4);
    g_assert_cmphex(qtest_readl(qts, b + 0x208), ==, 0x2);
    g_assert_false(esm(qts, 345));
    qtest_writel(qts, b + 0x200, 1);
    g_assert_true(esm(qts, 345));
    qtest_writel(qts, b + 0x204, 3);
    g_assert_cmphex(qtest_readl(qts, b + 0x200), ==, 0);
    g_assert_false(esm(qts, 345));
    for (int k = 0; k < 5; k++) {
        qtest_writel(qts, b + 0x208, 1);    /* saturates at 3 */
    }
    g_assert_cmphex(qtest_readl(qts, b + 0x208), ==, 0x3);
    qtest_quit(qts);
}

/* V2A_LEAKY_THRESH / V2A_DRAIN_THRESH write fix-ups (sheet 79 68h, 6Ch) */
static void test_thresh(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, SS(0) + 0x68), ==, 0x002000ff);
    g_assert_cmphex(qtest_readl(qts, SS(0) + 0x6c), ==, 0x004003ff);
    qtest_writel(qts, SS(0) + 0x68, 0x00010003);
    g_assert_cmphex(qtest_readl(qts, SS(0) + 0x68), ==, 0x00ff00ff);
    qtest_writel(qts, SS(0) + 0x68, 0x00020004);
    g_assert_cmphex(qtest_readl(qts, SS(0) + 0x68), ==, 0x00020004);
    qtest_writel(qts, SS(0) + 0x68, 0x00000010);
    g_assert_cmphex(qtest_readl(qts, SS(0) + 0x68), ==, 0x00ff0010);
    qtest_writel(qts, SS(2) + 0x6c, 0x000f001f);
    g_assert_cmphex(qtest_readl(qts, SS(2) + 0x6c), ==, 0x03ff03ff);
    qtest_writel(qts, SS(2) + 0x6c, 0x00100020);
    g_assert_cmphex(qtest_readl(qts, SS(2) + 0x6c), ==, 0x00100020);
    qtest_writel(qts, SS(2) + 0x6c, 0x0010001f);
    g_assert_cmphex(qtest_readl(qts, SS(2) + 0x6c), ==, 0x001003ff);
    qtest_quit(qts);
}

/* PI_153: PI_DLL_LOCK and PI_FREQ_NUMBER_STATUS after the init */
static void test_pi_dll_lock(void)
{
    QTestState *qts = start();
    const uint64_t req = 0x00114080, ack = 0x001140c0;

    g_assert_cmphex(qtest_readl(qts, CTL(0) + 0x2264), ==, 0);
    /* LPDDR4: five frequency handshakes, the last to set 2 */
    qtest_writel(qts, CTL(0), 0xb01);
    for (int k = 0; k < 5; k++) {
        g_assert_true(qtest_readl(qts, req) & 0x80);
        g_assert_cmphex(qtest_readl(qts, CTL(0) + 0x2264), ==, 0);
        qtest_writel(qts, ack, 1);
        qtest_writel(qts, ack, 0);
    }
    g_assert_cmphex(qtest_readl(qts, CTL(0) + 0x2264), ==, 0x201);
    /* the R fields keep their values over a write */
    qtest_writel(qts, CTL(0) + 0x2264, 0x00031f00);
    g_assert_cmphex(qtest_readl(qts, CTL(0) + 0x2264), ==, 0x30201);
    /* another class: done at once, no handshake */
    qtest_writel(qts, CTL(1), 0xa01);
    g_assert_cmphex(qtest_readl(qts, CTL(1) + 0x2264), ==, 0x1);
    qtest_quit(qts);
}

/*
 * TRM 8.2.3.1.6 (D46): an access beyond the connected SDRAM logs its
 * address and the master's Route ID, V2A_AERR_LOG1 AERR_ROUTE_ID 11:0
 * (sheet 79 70h). The master: compute cluster DRU0 (0x6D000000) carrying
 * Route ID 160 (its "route-id" property), channel 0, one direct type 8 TR
 * reading 16 bytes (PDK CSL_druChSubmitTr: words 1-15, then word 0), as
 * j784s4-msmc-tog-doc-behav-test does.
 */
#define DRU                 0x6d000000ULL
#define DRU_CFG(c)          (DRU + 0x40000 + (c) * 0x100)
#define DRU_OES(c)          (DRU + 0x40020 + (c) * 0x100)
#define DRU_SCHED(c)        (DRU + 0x40060 + (c) * 0x100)
#define DRU_CTL(c)          (DRU + 0x60000 + (c) * 0x100)
#define DRU_CORE(c, k)      (DRU + 0xa0000 + (c) * 0x100 + (k) * 0x40)
#define DRU_EN              0x80000000u
#define DRU_ROUTE           160

static void dru_read(QTestState *qts, uint64_t src, uint64_t dst)
{
    uint32_t tr[16] = { 0 };

    tr[0] = 8;                          /* TYPE 8 */
    tr[1] = 16 | 1u << 16;              /* ICNT0 16, ICNT1 1 */
    tr[2] = (uint32_t)src;
    tr[3] = src >> 32;
    tr[4] = 16;                         /* DIM1 */
    tr[5] = 1 | 1u << 16;               /* ICNT2, ICNT3 */
    tr[6] = 16;                         /* DIM2 */
    tr[7] = 16;                         /* DIM3 */
    tr[9] = 16;                         /* DDIM1 */
    tr[10] = (uint32_t)dst;
    tr[11] = dst >> 32;
    tr[12] = 16;                        /* DDIM2 */
    tr[13] = 16;                        /* DDIM3 */
    tr[14] = 16 | 1u << 16;             /* DICNT0 16, DICNT1 1 */
    tr[15] = 1 | 1u << 16;              /* DICNT2, DICNT3 */

    qtest_writel(qts, DRU_CTL(0), 0);
    qtest_writeq(qts, DRU_CFG(0), 0);
    qtest_writeq(qts, DRU_OES(0), 0xffff);
    qtest_writeq(qts, DRU_SCHED(0), 3);
    qtest_writel(qts, DRU_CTL(0), DRU_EN);
    for (int i = 1; i < 16; i++) {
        qtest_writel(qts, DRU_CORE(0, 2) + 4 * i, tr[i]);
    }
    qtest_writel(qts, DRU_CORE(0, 2), tr[0]);
}

static void test_aerr_route(void)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm "
                                  "-global ti-k3-dru.route-id=%u",
                                  DRU_ROUTE);
    uint32_t v;

    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    v = qtest_readl(qts, SS(0) + V2A_CTL);
    /* connected SDRAM 256 MB: SDRAM_IDX 12 */
    qtest_writel(qts, SS(0) + V2A_CTL, (v & ~0x3e0u) | 12 << 5);
    dru_read(qts, DDR + 0x10101230, DDR + 0x2000);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW) & AERR, ==, AERR);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG1), ==,
                    0x1230u << 16 | DRU_ROUTE);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG2), ==, 0x1010);
    /* writing 0x1 clears the log; an access with no Route ID logs 0 */
    qtest_writel(qts, SS(0) + V2A_AERR_LOG1, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG1), ==, 0);
    qtest_readl(qts, DDR + 0x10204560);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG1), ==,
                    0x4560u << 16);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_AERR_LOG2), ==, 0x1020);
    qtest_quit(qts);
}

/*
 * TRM 8.2.3.1.8 (D62): the timeout counter does not count while the
 * controller is in a low power mode, so the bridge does not time out
 * there. BUS_TIMER non-zero and TOERR enabled, an LP_CMD entry (CTL_132
 * 30:24 = 0Ah) and SDRAM reads and writes: no TOERR, no error response,
 * the data intact after the LP_CMD exit (01h).
 */
#define CTL_132             0x0210
#define CTL_INT_STATUS_0    0x0494
#define LP_DONE             (1u << 10)

static void test_lp_no_timeout(void)
{
    QTestState *qts = start();

    qtest_writel(qts, DDR + 0x3000, 0x5a5a0001);
    qtest_writel(qts, SS(0) + V2A_BUS_TO, 0x100);
    qtest_writel(qts, SS(0) + V2A_INT_SET, TOERR);
    qtest_writel(qts, CTL(0) + CTL_132, 0x0au << 24);
    g_assert_true(qtest_readl(qts, CTL(0) + CTL_INT_STATUS_0) & LP_DONE);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x3000), ==, 0x5a5a0001);
    qtest_writel(qts, DDR + 0x3004, 0x5a5a0002);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x3004), ==, 0x5a5a0002);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    qtest_writel(qts, CTL(0) + CTL_132, 0x01u << 24);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x3000), ==, 0x5a5a0001);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x3004), ==, 0x5a5a0002);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_BUS_TO), ==, 0x100);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-bridge/ecc", test_ecc);
    qtest_add_func("/j784s4-ddrss-bridge/opcode", test_opcode);
    qtest_add_func("/j784s4-ddrss-bridge/edc", test_edc);
    qtest_add_func("/j784s4-ddrss-bridge/edc-write", test_edc_write);
    qtest_add_func("/j784s4-ddrss-bridge/axi-timeout", test_axi_timeout);
    qtest_add_func("/j784s4-ddrss-bridge/global-err", test_global_err);
    qtest_add_func("/j784s4-ddrss-bridge/multi-ddr", test_multi_ddr);
    qtest_add_func("/j784s4-ddrss-bridge/hybrid-sep", test_hybrid_sep);
    qtest_add_func("/j784s4-ddrss-bridge/perf-sel", test_perf_sel);
    qtest_add_func("/j784s4-ddrss-bridge/v2a-ctl", test_v2a_ctl);
    qtest_add_func("/j784s4-ddrss-bridge/lpsc", test_lpsc);
    qtest_add_func("/j784s4-ddrss-bridge/aggr-edc", test_aggr_edc);
    qtest_add_func("/j784s4-ddrss-bridge/aggr-status", test_aggr_status);
    qtest_add_func("/j784s4-ddrss-bridge/thresh", test_thresh);
    qtest_add_func("/j784s4-ddrss-bridge/pi-dll-lock", test_pi_dll_lock);
    qtest_add_func("/j784s4-ddrss-bridge/aerr-route", test_aerr_route);
    qtest_add_func("/j784s4-ddrss-bridge/lp-no-timeout", test_lp_no_timeout);
    return g_test_run();
}
