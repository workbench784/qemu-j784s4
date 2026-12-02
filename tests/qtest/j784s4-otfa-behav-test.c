/*
 * QTest: TI J784S4 MCU_FSS0_FSAS_0 OTFA (on-the-fly AES/MAC on FSS0's
 * data path), by behaviour: its interrupt registers and line, the line's
 * R5F routes, bypass, the region write protection and the idle status.
 *
 * Sources: TI register workbook J784S4_Registers_Public_20250808 sheet 119
 * (MCU_FSS0_FSAS_0: fss_fsas_otfa_regs at 4702 0000h; FSS_DAT_REG0 "FSAS
 * data region0", FSS_DAT_REG1 "FSAS boot data region1", FSS_DAT_REG3
 * "FSAS bypass data region3"); TRM SPRUJ52E 12.3.1 (Figure 12-135: FSS0
 * through MCU_FSS0_FSAS0, OTFA and ECC; Table 12-208 the regions); the
 * interrupt appendix (MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND_OUT_0 to
 * GIC500SS_SPI_IN_875, MCU_R5FSS0_CORE0/1_INTR_IN_27 and
 * R5FSSx_COREy_INTR_IN_473). Where TI gives only a field name the reading
 * taken is the HW-VERIFY in hw/misc/ti-k3-fss.c. The AES and MAC engine is
 * not modelled (only what secure boot needs is); no key material is
 * written here: key and IV words keep TI's
 * reset value 0.
 *
 * The flashes are blank (FFh) without -drive; a word written through
 * region 3 (OSPI0's direct window) programs the flash.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define OTFA            0x47020000ULL
#define O_ISR           0x008
#define O_IS            0x00c
#define O_IES           0x010
#define O_IEC           0x014
#define O_CCFG          0x018
#define O_CSTATUS       0x01c
#define O_RGCFG(r)      (0x020 + 0x80 * (r))
#define O_RGST(r)       (0x028 + 0x80 * (r))
#define O_RGSI(r)       (0x02c + 0x80 * (r))
#define O_IRQADDINFO0   0x220
#define O_IRQADDINFO1   0x224

#define CCFG_MASTER_EN_RD   0x80000000u
#define CCFG_OTFA_WAIT      0x00000100u
#define RGCFG_WRT_PROTECT   0x10u
#define WRT_ERR(r)          (0x100u << (r))

#define REGION0         0x400000000ULL  /* FSS0 region 0, "FSAS data" */
#define BOOT0           0x50000000ULL   /* FSS0 region 1, "FSAS boot data" */
#define OSPI0_DATA      0x500000000ULL  /* region 3, "FSAS bypass data" */

#define GIC_OTFA        (875 - 32)      /* GIC500SS_SPI_IN_875 */
#define GIC_FSAS_ECC    (876 - 32)

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    return q;
}

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, OTFA + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, OTFA + off, v);
}

/*
 * ISR / IS / IES / IEC (sheet 119: 15:12 MAC_ERR, 11:8 WRT_ERR, 7:4
 * REGION_BV, 3:0 CTR_WKV, one bit per region; 31:16 reserved; all four
 * plain "R/W") read as a set / clear quartet, and the OTFA line
 * (GIC500SS_SPI_IN_875) high while an event is raw and enabled.
 */
static void test_irq(void)
{
    QTestState *q = start();

    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    wr(q, O_ISR, 0xffffffff);
    g_assert_cmphex(rd(q, O_ISR), ==, 0xffff);
    g_assert_cmphex(rd(q, O_IS), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    wr(q, O_IS, 0xffff);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);

    /* one event per kind and region: CTR_WKV 0, REGION_BV 1, WRT_ERR 2 */
    wr(q, O_ISR, 0x0421);
    wr(q, O_IES, 0xffff0400);
    g_assert_cmphex(rd(q, O_IES), ==, 0x0400);
    g_assert_cmphex(rd(q, O_IEC), ==, 0x0400);
    g_assert_cmphex(rd(q, O_IS), ==, 0x0400);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    g_assert_false(qtest_get_irq(q, GIC_FSAS_ECC));

    /* a 0 written changes nothing */
    wr(q, O_ISR, 0);
    wr(q, O_IS, 0);
    wr(q, O_IES, 0);
    wr(q, O_IEC, 0);
    g_assert_cmphex(rd(q, O_ISR), ==, 0x0421);
    g_assert_cmphex(rd(q, O_IES), ==, 0x0400);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));

    /* IEC takes the enable away: the line drops, the event stays */
    wr(q, O_IEC, 0x0400);
    g_assert_cmphex(rd(q, O_IS), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    g_assert_cmphex(rd(q, O_ISR), ==, 0x0421);
    /* MAC_ERR of region 3 enabled and raised */
    wr(q, O_IES, 0x8000);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    wr(q, O_ISR, 0x8000);
    g_assert_cmphex(rd(q, O_IS), ==, 0x8000);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    /* a 1 written to IS clears the event: the line drops */
    wr(q, O_IS, 0x8000);
    g_assert_cmphex(rd(q, O_ISR), ==, 0x0421);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));

    /* the module reset clears events and enables */
    wr(q, O_IES, 0xffff);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);
    g_assert_cmphex(rd(q, O_IES), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    qtest_quit(q);
}

/*
 * The OTFA line at the R5F VIMs (appendix: MCU_R5FSS0_CORE0/1_INTR_IN_27,
 * R5FSSx_COREy_INTR_IN_473), one QEMU per VIM; the FSAS ECC line next to
 * it (28 / 474) stays low.
 */
static void r5_route(const char *vim, int in)
{
    QTestState *q = qtest_init("-machine j784s4-evm,r5f=all");

    qtest_irq_intercept_in(q, vim);
    g_assert_false(qtest_get_irq(q, in));
    wr(q, O_ISR, 0x0100);
    g_assert_false(qtest_get_irq(q, in));
    wr(q, O_IES, 0x0100);
    g_assert_true(qtest_get_irq(q, in));
    g_assert_false(qtest_get_irq(q, in + 1));
    g_assert_false(qtest_get_irq(q, in - 1));
    wr(q, O_IS, 0x0100);
    g_assert_false(qtest_get_irq(q, in));
    qtest_quit(q);
}

static void test_r5_routes(void)
{
    r5_route("/machine/soc/mcu-r5f0-vim", 27);
    r5_route("/machine/soc/mcu-r5f1-vim", 27);
    r5_route("/machine/soc/main-r5f0-0-vim", 473);
}

/* program a word of the blank flash through region 3 */
static void program(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, OSPI0_DATA + off, v);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + off), ==, v);
}

/* region r: [start, start + size) in 4 KB steps, WRT_PROTECT */
static void region(QTestState *q, int r, uint32_t start, uint32_t size,
                   uint32_t cfg)
{
    wr(q, O_RGST(r), start);
    wr(q, O_RGSI(r), size);
    wr(q, O_RGCFG(r), cfg);
}

/*
 * CCFG MASTER_EN_RD 0 (reset): "Disabled and Bypass mode active": a region
 * set up with WRT_PROTECT checks nothing, data passes both ways. With
 * MASTER_EN_RD 1 and no region (R_SIZE 0), or outside every region, data
 * passes too (TI silent: HW-VERIFY in hw/misc/ti-k3-fss.c).
 */
static void test_bypass(void)
{
    QTestState *q = start();

    program(q, 0x2000, 0x11223344);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x2000), ==, 0x11223344);
    g_assert_cmphex(qtest_readl(q, BOOT0 + 0x2000), ==, 0x11223344);

    wr(q, O_IES, 0xffff);
    region(q, 0, 0x2, 0x1, RGCFG_WRT_PROTECT);
    qtest_writel(q, REGION0 + 0x2004, 0x55667788);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x2004), ==, 0x55667788);
    qtest_writel(q, BOOT0 + 0x2008, 0x01020304);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x2008), ==, 0x01020304);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);
    g_assert_cmphex(rd(q, O_IRQADDINFO0), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));

    /* enabled, but the region has size 0: no region */
    wr(q, O_RGSI(0), 0);
    wr(q, O_CCFG, CCFG_MASTER_EN_RD);
    g_assert_cmphex(rd(q, O_CCFG), ==, CCFG_MASTER_EN_RD);
    qtest_writel(q, REGION0 + 0x200c, 0x0a0b0c0d);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x200c), ==, 0x0a0b0c0d);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x2000), ==, 0x11223344);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    qtest_quit(q);
}

/*
 * With MASTER_EN_RD 1 a write through FSS0's region 0 or region 1 into a
 * region whose RGCFGr WRT_PROTECT is set raises that region's WRT_ERR
 * (ISR bit 8 + r), IRQADDINFO0 IRQ_MADDR takes the write's flash offset,
 * and the flash keeps its data; reads are not affected; region 3 (bypass)
 * and writes outside the region, or with WRT_PROTECT 0, go through.
 */
static void test_write_protect(void)
{
    QTestState *q = start();

    program(q, 0x2100, 0xcafef00d);
    region(q, 1, 0x2, 0x1, RGCFG_WRT_PROTECT);         /* [8 KB, 12 KB) */
    wr(q, O_CCFG, CCFG_MASTER_EN_RD);
    wr(q, O_IES, WRT_ERR(1));

    /* reads in the region pass */
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x2100), ==, 0xcafef00d);
    g_assert_cmphex(qtest_readl(q, BOOT0 + 0x2100), ==, 0xcafef00d);

    /* a word into the region: refused, the event and its address */
    qtest_writel(q, REGION0 + 0x2004, 0x12345678);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x2004), ==, 0xffffffff);
    g_assert_cmphex(rd(q, O_ISR), ==, WRT_ERR(1));
    g_assert_cmphex(rd(q, O_IS), ==, WRT_ERR(1));
    g_assert_cmphex(rd(q, O_IRQADDINFO0), ==, 0x2004);
    g_assert_cmphex(rd(q, O_IRQADDINFO1), ==, 0);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    wr(q, O_IS, WRT_ERR(1));
    g_assert_cmphex(rd(q, O_ISR), ==, 0);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));

    /* just below and just above the region: passed, no event */
    qtest_writel(q, REGION0 + 0x1ffc, 0x0000aaaa);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1ffc), ==, 0x0000aaaa);
    qtest_writel(q, REGION0 + 0x3000, 0x0000bbbb);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x3000), ==, 0x0000bbbb);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);
    g_assert_cmphex(rd(q, O_IRQADDINFO0), ==, 0x2004);

    /* the last 8 bytes of the region, through boot space (block 0) */
    qtest_writeq(q, BOOT0 + 0x2ff8, 0);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x2ff8), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x2ffc), ==, 0xffffffff);
    g_assert_cmphex(rd(q, O_ISR), ==, WRT_ERR(1));
    g_assert_cmphex(rd(q, O_IRQADDINFO0), ==, 0x2ff8);
    g_assert_true(qtest_get_irq(q, GIC_OTFA));
    wr(q, O_IS, WRT_ERR(1));

    /* region 3 is the bypass window: not checked */
    qtest_writel(q, OSPI0_DATA + 0x2010, 0x00c0ffee);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x2010), ==, 0x00c0ffee);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);

    /* the event of region 3's slot: bit 11, raw only while not enabled */
    region(q, 3, 0x10, 0x10, RGCFG_WRT_PROTECT);       /* [64 KB, 128 KB) */
    qtest_writel(q, REGION0 + 0x1fffc, 0x44332211);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x1fffc), ==, 0xffffffff);
    g_assert_cmphex(rd(q, O_ISR), ==, WRT_ERR(3));
    g_assert_cmphex(rd(q, O_IS), ==, 0);
    g_assert_cmphex(rd(q, O_IRQADDINFO0), ==, 0x1fffc);
    g_assert_false(qtest_get_irq(q, GIC_OTFA));
    wr(q, O_IS, WRT_ERR(3));

    /* WRT_PROTECT 0: the region takes writes */
    wr(q, O_RGCFG(1), 0);
    qtest_writel(q, REGION0 + 0x2004, 0x12345678);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x2004), ==, 0x12345678);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);

    /* MASTER_EN_RD 0 again: bypass, region 3's protection off too */
    wr(q, O_CCFG, 0);
    qtest_writel(q, REGION0 + 0x10000, 0x0000cccc);
    g_assert_cmphex(qtest_readl(q, OSPI0_DATA + 0x10000), ==, 0x0000cccc);
    g_assert_cmphex(rd(q, O_ISR), ==, 0);

    /* the module reset clears the captured address */
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, O_IRQADDINFO0), ==, 0);
    g_assert_cmphex(rd(q, O_RGCFG(1)), ==, 0);
    qtest_quit(q);
}

/*
 * CSTATUS: BUSY / CRYPTO_BUSY "0 No transactions are active" when read
 * between accesses, also with CCFG OTFA_WAIT set; the stall counters
 * (W1TC) stay 0 with no AES engine to wait for.
 */
static void test_status(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, O_CSTATUS), ==, 0);
    wr(q, O_CCFG, CCFG_MASTER_EN_RD);
    qtest_writel(q, REGION0 + 0x4000, 0x13572468);
    g_assert_cmphex(qtest_readl(q, REGION0 + 0x4000), ==, 0x13572468);
    g_assert_cmphex(rd(q, O_CSTATUS), ==, 0);
    wr(q, O_CSTATUS, 0xffffffff);
    g_assert_cmphex(rd(q, O_CSTATUS), ==, 0);
    wr(q, O_CCFG, CCFG_MASTER_EN_RD | CCFG_OTFA_WAIT);
    g_assert_cmphex(rd(q, O_CCFG), ==, CCFG_MASTER_EN_RD | CCFG_OTFA_WAIT);
    g_assert_cmphex(rd(q, O_CSTATUS), ==, 0);
    wr(q, O_CCFG, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-otfa-behav/irq", test_irq);
    qtest_add_func("/j784s4-otfa-behav/r5-routes", test_r5_routes);
    qtest_add_func("/j784s4-otfa-behav/bypass", test_bypass);
    qtest_add_func("/j784s4-otfa-behav/write-protect", test_write_protect);
    qtest_add_func("/j784s4-otfa-behav/status", test_status);
    return g_test_run();
}
