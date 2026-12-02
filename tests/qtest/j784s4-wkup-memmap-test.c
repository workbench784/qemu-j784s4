/*
 * QTest: J784S4 WKUP memory map:
 *
 * TRM SPRUJ52E 2.3 Table 2-3 (WKUP memory map): each of the 49 WKUP
 * regions, base to end address (exclusive), is a slave that answers: a
 * read of its first and of its last 32-bit word completes and no CBASS
 * logs a null error (MAIN_CBASS0_ERR 0x00B00000, MCU_CBASS0_ERR
 * 0x47100000, WKUP_CBASS0_ERR 0x42400000: ERR_INTR_RAW_STAT 0x50 stays
 * 0, TRM 3.2.5). The three WKUP-named regions that only Table 2-1 lists
 * answer the same. A location no table names (0x42020000, between
 * WKUP_PLLCTRL0 and WKUP_VTM0) is reserved (TRM 2.1, 2.3): its read is a
 * null error, logged with its address (EXCEPTION_LOGGING_DATA0 0x2C) by
 * one of the three loggers.
 *
 * HW-VERIFY(bus): a read inside any Table 2-3 region, including the SMS
 * blocks and the firewall/ISC/QoS windows, completes from the A72 without
 * a CBASS null error (a firewall may still refuse it, logged elsewhere);
 * TI: 2.3 gives base and end only, 3.2.5 says a null error is an access
 * no slave decodes; check: on an EVM read the last word of each Table 2-3
 * region with devmem2, then ERR_INTR_RAW_STAT of the three CBASS loggers
 * (0x00B00050, 0x47100050, 0x42400050): all 0.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MAIN_ERR        0x00b00000ULL
#define MCU_ERR         0x47100000ULL
#define WKUP_ERR        0x42400000ULL
#define ERR_DATA0       0x2c
#define ERR_RAW         0x50
#define ERR_ENABLED     0x54

#define WKUP_HOLE       0x42020000ULL

typedef struct {
    const char *name;
    uint64_t base, end;         /* end exclusive, as TI's table */
} Region;

/* TRM SPRUJ52E Table 2-3 WKUP Domain Memory Map */
static const Region wkup_map[] = {
    { "WKUP_PSC0", 0x42000000ULL, 0x42001000ULL },
    { "WKUP_PLLCTRL0", 0x42010000ULL, 0x42010200ULL },
    { "WKUP_VTM0_MMR_VBUSP_CFG1", 0x42040000ULL, 0x42040400ULL },
    { "WKUP_VTM0_MMR_VBUSP_CFG2", 0x42050000ULL, 0x42050400ULL },
    { "WKUP_DDPA0", 0x42060000ULL, 0x42060400ULL },
    { "WKUP_ESM0_CFG", 0x42080000ULL, 0x42081000ULL },
    { "WKUP_GPIO1", 0x42100000ULL, 0x42100100ULL },
    { "WKUP_GPIO0", 0x42110000ULL, 0x42110100ULL },
    { "WKUP_I2C0_CFG", 0x42120000ULL, 0x42120100ULL },
    { "WKUP_GPIOMUX_INTRTR0_CFG", 0x42200000ULL, 0x42200400ULL },
    { "WKUP_UART0", 0x42300000ULL, 0x42300200ULL },
    { "WKUP_CBASS0_ERR", 0x42400000ULL, 0x42400400ULL },
    { "WKUP_FW_CBASS0_ERR", 0x42404000ULL, 0x42404400ULL },
    { "WKUP_CTRL_MMR0_CFG0", 0x43000000ULL, 0x43020000ULL },
    { "WKUP_SMS0_ECC_AGGR", 0x43700000ULL, 0x43700400ULL },
    { "WKUP_SMS0_HSM_ECC", 0x43701000ULL, 0x43701400ULL },
    { "WKUP_SMS0_TIFS_DMSS_HSM_ECC", 0x43702000ULL, 0x43702400ULL },
    { "WKUP_SMS0_HSM_WDT_RTI", 0x43935000ULL, 0x43935100ULL },
    { "WKUP_SMS0_HSM_CTRL_MMR", 0x43936000ULL, 0x43937000ULL },
    { "WKUP_SMS0_HSM_RAT_MMRS", 0x43A00000ULL, 0x43A01000ULL },
    { "WKUP_SMS0_HSM_SRAM0_0", 0x43C00000ULL, 0x43C20000ULL },
    { "WKUP_SMS0_HSM_SRAM0_1", 0x43C20000ULL, 0x43C30000ULL },
    { "WKUP_SMS0_HSM_SRAM1", 0x43C30000ULL, 0x43C40000ULL },
    { "WKUP_SMS0_TIFS_SRAM0", 0x44040000ULL, 0x44060000ULL },
    { "WKUP_SMS0_TIFS_SRAM1_0", 0x44060000ULL, 0x44068000ULL },
    { "WKUP_SMS0_TIFS_SRAM1_1", 0x44068000ULL, 0x4406C000ULL },
    { "WKUP_SMS0_PWR", 0x44130000ULL, 0x44130800ULL },
    { "WKUP_SMS0_DMTIMER0", 0x44133000ULL, 0x44133400ULL },
    { "WKUP_SMS0_DMTIMER1", 0x44134000ULL, 0x44134400ULL },
    { "WKUP_SMS0_WDT_RTI", 0x44135000ULL, 0x44135100ULL },
    { "WKUP_SMS0_RTI", 0x44135100ULL, 0x44135200ULL },
    { "WKUP_SMS0_RAT", 0x44200000ULL, 0x44201000ULL },
    { "WKUP_SMS0_SEC", 0x44230000ULL, 0x44231000ULL },
    { "WKUP_SMS0_SECMGR", 0x44234000ULL, 0x44238000ULL },
    { "WKUP_SMS0_DMTIMER2", 0x44238000ULL, 0x44238400ULL },
    { "WKUP_SMS0_DMTIMER3", 0x44239000ULL, 0x44239400ULL },
    { "WKUP_SMS0_AES", 0x4423C000ULL, 0x4423E000ULL },
    { "WKUP_SMS0_TIFS_DMSS_HSM", 0x44800000ULL, 0x45000000ULL },
    { "WKUP_SMS0_FW", 0x45000000ULL, 0x46000000ULL },
    { "WKUP_CBASS0_FW", 0x45020000ULL, 0x45030000ULL },
    { "WKUP_SMS0_CBASS_FW", 0x45080000ULL, 0x450A0000ULL },
    { "WKUP_SMS0_HSM_CBASS_FW", 0x450A0000ULL, 0x450B0000ULL },
    { "WKUP_SMS0_CBASS_ISC", 0x45808000ULL, 0x45809000ULL },
    { "WKUP_SMS0_HSM_CBASS_ISC", 0x4580A000ULL, 0x4580B000ULL },
    { "WKUP_SMS0_DMSS_HSM_FWMGR_CFG", 0x4580B000ULL, 0x4580B400ULL },
    { "WKUP_SMS0_CBASS_GLB", 0x45B00000ULL, 0x45B00400ULL },
    { "WKUP_SMS0_HSM_CBASS_GLB", 0x45B00800ULL, 0x45B00C00ULL },
    { "WKUP_CBASS0_GLB", 0x45B02000ULL, 0x45B02400ULL },
    { "WKUP_CBASS0_QOS", 0x45D00000ULL, 0x45D00800ULL },
};

/* WKUP-named regions in TRM Table 2-1 only (not in Table 2-3) */
static const Region wkup_in_main_map[] = {
    { "WKUP_ECC_AGGR0_REGS", 0x42410000ULL, 0x42410400ULL },
    { "WKUP_VTM0_ECCAGGR_CFG", 0x42810000ULL, 0x42810400ULL },
    { "WKUP_VDC_INFRA_VBUSP_32B_SRC_SAFEG0_CFG", 0x42900000ULL, 0x42900400ULL },
};

static const uint64_t loggers[] = { MAIN_ERR, MCU_ERR, WKUP_ERR };

static void assert_no_null_error(QTestState *q, const char *name,
                                 uint64_t addr)
{
    for (size_t i = 0; i < ARRAY_SIZE(loggers); i++) {
        uint32_t raw = qtest_readl(q, loggers[i] + ERR_RAW);

        if (raw) {
            g_test_message("%s: read of 0x%" PRIx64 " logged by 0x%" PRIx64
                           " (DATA0 0x%08x)", name, addr, loggers[i],
                           qtest_readl(q, loggers[i] + ERR_DATA0));
        }
        g_assert_cmphex(raw, ==, 0);
    }
}

static void check_regions(QTestState *q, const Region *r, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        g_assert_cmphex(r[i].end, >, r[i].base);
        qtest_readl(q, r[i].base);
        assert_no_null_error(q, r[i].name, r[i].base);
        qtest_readl(q, r[i].end - 4);
        assert_no_null_error(q, r[i].name, r[i].end - 4);
    }
}

/* TRM 2.3 Table 2-3 (A1), TRM 2.1 Table 2-1 WKUP rows (A5) */
static void test_wkup_map(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    g_assert_cmpuint(ARRAY_SIZE(wkup_map), ==, 49);
    check_regions(q, wkup_map, ARRAY_SIZE(wkup_map));
    check_regions(q, wkup_in_main_map, ARRAY_SIZE(wkup_in_main_map));
    qtest_quit(q);
}

/* TRM 2.1/2.3: locations no table names are reserved: a null error (A3) */
static void test_wkup_hole(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    unsigned hits = 0;

    assert_no_null_error(q, "before", 0);
    g_assert_cmphex(qtest_readl(q, WKUP_HOLE), ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(loggers); i++) {
        if (qtest_readl(q, loggers[i] + ERR_RAW) & 1) {
            g_assert_cmphex(qtest_readl(q, loggers[i] + ERR_DATA0), ==,
                            (uint32_t)WKUP_HOLE);
            hits++;
        }
    }
    g_assert_cmpuint(hits, ==, 1);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-wkup-memmap/wkup-map", test_wkup_map);
    qtest_add_func("/j784s4-wkup-memmap/wkup-hole", test_wkup_hole);
    return g_test_run();
}
