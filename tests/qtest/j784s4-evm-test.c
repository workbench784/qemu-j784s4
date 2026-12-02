/*
 * QTests for the TI J784S4 EVM machine (j784s4-evm)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Register-level checks of the SoC model: CPUs, GIC, UART, CTRL_MMR,
 * SRAM and DDR, the unimplemented map, the secure proxy and TISCI, the
 * eMMC host on main_sdhci0 with its PHY stub and card, the SD slot on
 * main_sdhci1 with and without a card.
 * Patterned after tests/qtest/am64-virt-test.c.
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"
#include <sys/wait.h>

/*
 * The secure proxy's per-SoC thread directions and the DMSC's J784S4
 * tables come from other branches. Until they are merged, the tests that
 * need them are skipped: set this to 1 after the merge.
 */
#define J784S4_SOC_DATA_MERGED 1

#define MACHINE_ARGS        "-machine j784s4-evm,ctrlmmr-lock=off"

#define GICD_BASE           0x01800000ULL
#define GICD_TYPER          0x0004
#define GICR_BASE           0x01900000ULL
#define GIC_PIDR2           0xffe8
#define MAIN_UART8_BASE     0x02880000ULL
#define UART_LSR            (5 << 2)
#define WKUP_JTAGID         0x43000014ULL
#define MSMC_SRAM_BASE      0x70000000ULL
#define MSMC_SRAM_SIZE      (8 * 1024 * 1024)
#define MCU_SRAM_BASE       0x41c00000ULL
#define MCU_SRAM_SIZE       (1024 * 1024)
#define DDR_LO_BASE         0x80000000ULL
#define DDR_HI_BASE         0x880000000ULL
#define MAIN_PMX0_BASE      0x0011c000ULL
#define WKUP_PMX0_BASE      0x4301c000ULL

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define SP_SCFG_CTRL(t)     (0x32800000ULL + 0x1000 + (t) * 0x1000)
#define SP_CTRL_DIR         (1u << 31)
#define TISCI_RX            11  /* Linux reads replies here */
#define TISCI_TX            13  /* Linux sends here */
#define TISCI_HOST_A72_2    12

static void test_cpus_mpidr(void)
{
    static const uint64_t expected[] = {
        0x000, 0x001, 0x002, 0x003, 0x100, 0x101, 0x102, 0x103,
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);
    QDict *resp = qtest_qmp(qts, "{'execute': 'query-cpus-fast'}");
    QList *cpus = qdict_get_qlist(resp, "return");
    QListEntry *e;

    g_assert_cmpint(qlist_size(cpus), ==, 8);
    QLIST_FOREACH_ENTRY(cpus, e) {
        QDict *cpu = qobject_to(QDict, qlist_entry_obj(e));
        int idx = qdict_get_int(cpu, "cpu-index");
        const char *path = qdict_get_str(cpu, "qom-path");
        QDict *r;

        g_assert_cmpint(idx, >=, 0);
        g_assert_cmpint(idx, <, 8);
        g_assert_cmpstr(qdict_get_str(cpu, "target"), ==, "aarch64");
        r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                      "{'path': %s, 'property': 'mp-affinity'}}", path);
        g_assert(qdict_haskey(r, "return"));
        g_assert_cmphex(qdict_get_int(r, "return"), ==, expected[idx]);
        qobject_unref(r);
    }
    qobject_unref(resp);
    qtest_quit(qts);
}

static QDict *qom_get(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                         "{'path': %s, 'property': %s}}", path, prop);

    g_assert(qdict_haskey(r, "return"));
    return r;
}

/*
 * TRM 1.1.1 key features, 1.1.3 Table 1-1: two
 * A72SS clusters of four 64-bit Arm Cortex-A72 cores with virtualization:
 * a72[0-7] are cortex-a72 (MIDR implementer 0x41 Arm, part 0xD08, Arm's
 * Cortex-A72 TRM), AArch64, with EL2 (and EL3, TI's ATF runs there); no
 * ninth core. Cluster/core numbering: /j784s4-evm/cpus-mpidr.
 */
static void test_a72_features(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    QDict *r;

    for (int i = 0; i < 8; i++) {
        g_autofree char *path = g_strdup_printf("/machine/soc/a72[%d]", i);
        uint64_t midr;

        r = qom_get(qts, path, "midr");
        midr = qdict_get_int(r, "return");
        qobject_unref(r);
        g_assert_cmphex(midr >> 24, ==, 0x41);
        g_assert_cmphex((midr >> 4) & 0xfff, ==, 0xd08);
        r = qom_get(qts, path, "aarch64");
        g_assert_true(qdict_get_bool(r, "return"));
        qobject_unref(r);
        r = qom_get(qts, path, "has_el2");
        g_assert_true(qdict_get_bool(r, "return"));
        qobject_unref(r);
        r = qom_get(qts, path, "has_el3");
        g_assert_true(qdict_get_bool(r, "return"));
        qobject_unref(r);
    }
    r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                  "{'path': '/machine/soc/a72[8]', 'property': 'midr'}}");
    g_assert(qdict_haskey(r, "error"));
    qobject_unref(r);
    qtest_quit(qts);
}

static void test_gic(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t typer = qtest_readl(qts, GICD_BASE + GICD_TYPER);

    /* ITLinesNumber: 32 * (N + 1) interrupt lines. */
    g_assert_cmpuint(32 * ((typer & 0x1f) + 1), ==, 992);
    /* GICv3 distributor and the first and last redistributor frames. */
    g_assert_cmphex((qtest_readl(qts, GICD_BASE + GIC_PIDR2) >> 4) & 0xf,
                    ==, 3);
    g_assert_cmphex((qtest_readl(qts, GICR_BASE + GIC_PIDR2) >> 4) & 0xf,
                    ==, 3);
    g_assert_cmphex((qtest_readl(qts, GICR_BASE + 7 * 0x20000 + GIC_PIDR2)
                     >> 4) & 0xf, ==, 3);
    /* GICR_TYPER.Affinity of frame 4: cluster 1, core 0 (0x100). */
    g_assert_cmphex(qtest_readq(qts, GICR_BASE + 4 * 0x20000 + 0x8) >> 32,
                    ==, 0x100);
    /* GICR_TYPER.Last on frame 7 only. */
    g_assert_cmphex(qtest_readq(qts, GICR_BASE + 7 * 0x20000 + 0x8) & 0x10,
                    ==, 0x10);
    qtest_quit(qts);
}

static void test_uart8_idle(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* Idle 16550: THRE and TEMT set. */
    g_assert_cmphex(qtest_readl(qts, MAIN_UART8_BASE + UART_LSR) & 0x60,
                    ==, 0x60);
    /* The other UARTs are there too. */
    g_assert_cmphex(qtest_readl(qts, 0x40a00000ULL + UART_LSR) & 0x60,
                    ==, 0x60);
    g_assert_cmphex(qtest_readl(qts, 0x42300000ULL + UART_LSR) & 0x60,
                    ==, 0x60);
    g_assert_cmphex(qtest_readl(qts, 0x02890000ULL + UART_LSR) & 0x60,
                    ==, 0x60);
    qtest_quit(qts);
}

static void test_jtagid(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, WKUP_JTAGID), ==, 0x0bb8002f);
    /* The AM64x DEVSTAT is off on this instance. */
    g_assert_cmphex(qtest_readl(qts, 0x43000030ULL), ==, 0);
    /* Lock-kick writes are accepted. */
    qtest_writel(qts, 0x43001008ULL, 0x68ef3490);
    qtest_writel(qts, 0x4300100cULL, 0xd172bc5a);
    qtest_quit(qts);
}

/*
 * MCU CTRL_MMR0's MAC_ID0/1 report the first -nic's MAC as the MCU CPSW's
 * am65_cpsw_am654_get_efuse_macid() reads them (offset 0x200: bytes 2-5,
 * 0x204: bytes 0-1), R/W once after each reset (sheet 76 "may be written
 * only once after each module reset"; j784s4-efuse-test checks
 * it with efuse=); the phy-gmii-sel port mode registers are
 * stored (MCU_ENET_CTRL, CTRL_MMR0's CPSW2_ENET1_CTRL and ENET1_CTRL).
 */
#define MCU_CTRL_MMR0       0x40f00000ULL
#define CTRL_MMR0           0x00100000ULL

static void test_ctrlmmr_enet(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
                                 " -nic hubport,hubid=0,mac=02:12:34:56:78:9a");

    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x200), ==, 0x3456789a);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x204), ==, 0x0212);
    qtest_writel(qts, MCU_CTRL_MMR0 + 0x200, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x200), ==, 0);
    qtest_writel(qts, MCU_CTRL_MMR0 + 0x200, 0x3456789a);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x200), ==, 0);

    /* Resets (sheet 76_CTRL_MMR0), then Linux's RGMII mode 2; reserved 0. */
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x4040), ==, 1);
    qtest_writel(qts, MCU_CTRL_MMR0 + 0x4040, 0xffffff02);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x4040), ==, 0x2);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x4034), ==, 2);
    qtest_writel(qts, CTRL_MMR0 + 0x4034, 0x12);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x4034), ==, 0x12);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x4044), ==, 2);
    qtest_writel(qts, CTRL_MMR0 + 0x4044, 0x4);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x4044), ==, 0x4);
    /* The pad configuration RAM above CTRL_MMR0 still reads back. */
    qtest_writel(qts, MAIN_PMX0_BASE + 0x40, 0x0005000b);
    g_assert_cmphex(qtest_readl(qts, MAIN_PMX0_BASE + 0x40), ==, 0x0005000b);
    qtest_quit(qts);

    /* Without -nic: QEMU's default NIC and its MAC 52:54:00:12:34:56. */
    qts = qtest_init(MACHINE_ARGS);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x200), ==, 0x00123456);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x204), ==, 0x5254);
    qtest_quit(qts);

    /* No NIC at all: 0 (Linux then picks a random MAC). */
    qts = qtest_init(MACHINE_ARGS " -nic none");
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x200), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x204), ==, 0);
    qtest_quit(qts);
}

static void test_padconf_rw(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* main_uart8 pads (main_pmx0 0x40, 0x44) and wkup_pmx0. */
    qtest_writel(qts, MAIN_PMX0_BASE + 0x40, 0x0005000b);
    qtest_writel(qts, MAIN_PMX0_BASE + 0x44, 0x0001000b);
    qtest_writel(qts, WKUP_PMX0_BASE + 0x30, 0x00040000);
    g_assert_cmphex(qtest_readl(qts, MAIN_PMX0_BASE + 0x40), ==, 0x0005000b);
    g_assert_cmphex(qtest_readl(qts, MAIN_PMX0_BASE + 0x44), ==, 0x0001000b);
    g_assert_cmphex(qtest_readl(qts, WKUP_PMX0_BASE + 0x30), ==, 0x00040000);
    qtest_quit(qts);
}

static void test_sram_rw(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_writel(qts, MSMC_SRAM_BASE, 0xdeadbeef);
    qtest_writel(qts, MSMC_SRAM_BASE + MSMC_SRAM_SIZE - 4, 0x12345678);
    qtest_writel(qts, MCU_SRAM_BASE, 0xcafef00d);
    qtest_writel(qts, MCU_SRAM_BASE + MCU_SRAM_SIZE - 4, 0x87654321);
    g_assert_cmphex(qtest_readl(qts, MSMC_SRAM_BASE), ==, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(qts, MSMC_SRAM_BASE + MSMC_SRAM_SIZE - 4),
                    ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, MCU_SRAM_BASE), ==, 0xcafef00d);
    g_assert_cmphex(qtest_readl(qts, MCU_SRAM_BASE + MCU_SRAM_SIZE - 4),
                    ==, 0x87654321);
    qtest_quit(qts);
}

/*
 * LPIs and the ITS (TRM 9.2.1.1.1; QEMU's arm-gicv3-its at 0x01820000, its
 * GITS_TRANSLATER frame at 0x01830000). GICD_TYPER.LPIS (bit 17) is set;
 * GITS_TYPER says Physical. The TRM's reset values are 0x007b04fe and
 * 0x09028f31; QEMU's differ in fields the guest discovers (comment in
 * hw/arm/ti-j784s4.c).
 */
#define GITS_BASE           0x01820000ULL
#define GITS_CTLR           0x0000
#define GITS_TYPER          0x0008
#define GITS_CBASER         0x0080
#define GITS_CWRITER        0x0088
#define GITS_CREADR         0x0090
#define GITS_BASER(n)       (0x0100 + 8 * (n))
#define GITS_TRANSLATER     (0x10000 + 0x0040)
#define GICR_CTLR           0x0000
#define GICR_PROPBASER      0x0070
#define GICR_PENDBASER      0x0078
#define LPI_PROP            0x80100000ULL   /* 8 KiB: LPIs 8192-16383 */
#define LPI_PEND            0x80110000ULL   /* 64 KiB-aligned */
#define ITS_CMDQ            0x80120000ULL   /* one 4 KiB page */
#define ITS_DEVT            0x80130000ULL
#define ITS_ITT             0x80150000ULL

static void its_cmd(QTestState *qts, int *slot, uint64_t d0, uint64_t d1,
                    uint64_t d2)
{
    uint64_t at = ITS_CMDQ + *slot * 32;

    qtest_writeq(qts, at, d0);
    qtest_writeq(qts, at + 8, d1);
    qtest_writeq(qts, at + 16, d2);
    qtest_writeq(qts, at + 24, 0);
    (*slot)++;
    qtest_writeq(qts, GITS_BASE + GITS_CWRITER, *slot * 32);
    /* QEMU's ITS runs the queue on the CWRITER write */
    g_assert_cmphex(qtest_readq(qts, GITS_BASE + GITS_CREADR), ==,
                    *slot * 32);
}

static void test_gic_its(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t typer = qtest_readq(qts, GITS_BASE + GITS_TYPER);
    int slot = 0;

    g_assert_cmphex(qtest_readl(qts, GICD_BASE + GICD_TYPER) & (1u << 17),
                    ==, 1u << 17);
    g_assert_cmphex(typer & 1, ==, 1);      /* Physical LPIs */
    g_assert_cmphex(qtest_readq(qts, GICR_BASE + 0x8) & 1, ==, 1); /* PLPIS */
    g_assert_cmphex((qtest_readl(qts, GITS_BASE + 0xffe8) >> 4) & 0xf, ==, 3);
    /*
     * TI's GIC-500 (sheet 124 l.8565, 8601-8612): GITS_TYPER 09028F31h
     * (ITT entry 4 B, 21 DeviceID bits, HCC 9), BASER0 the device table
     * 01070000_00000000h (8-byte entries, 4 KB pages), no other BASER:
     * collections 0-8 are in the ITS.
     */
    g_assert_cmphex(typer, ==, 0x09028f31);
    g_assert_cmphex(qtest_readq(qts, GITS_BASE + GITS_BASER(0)), ==,
                    0x0107000000000000ULL);
    for (int n = 1; n < 8; n++) {
        g_assert_cmphex(qtest_readq(qts, GITS_BASE + GITS_BASER(n)), ==, 0);
    }

    /* Redistributor 0: 14 ID bits, LPIs 8192 and 8193 enabled */
    qtest_writeq(qts, GICR_BASE + GICR_PROPBASER, LPI_PROP | (14 - 1));
    qtest_writeq(qts, GICR_BASE + GICR_PENDBASER, LPI_PEND);
    qtest_writeb(qts, LPI_PROP + 0, 0xa1);
    qtest_writeb(qts, LPI_PROP + 1, 0xa1);
    qtest_writel(qts, GICR_BASE + GICR_CTLR, 1);       /* EnableLPIs */

    /* ITS: flat 4 KiB tables, a 4 KiB command queue, then enable */
    qtest_writeq(qts, GITS_BASE + GITS_BASER(0),
                 qtest_readq(qts, GITS_BASE + GITS_BASER(0)) |
                 (1ULL << 63) | ITS_DEVT);
    /* MAPC below goes to hardware collection 0 (no collection table) */
    qtest_writeq(qts, GITS_BASE + GITS_CBASER, (1ULL << 63) | ITS_CMDQ);
    qtest_writeq(qts, GITS_BASE + GITS_CWRITER, 0);
    qtest_writel(qts, GITS_BASE + GITS_CTLR, 1);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_CTLR) & 1, ==, 1);

    /* MAPD dev 0 (2 event ID bits), MAPC icid 0 -> CPU 0, MAPTI, INT */
    its_cmd(qts, &slot, 0x08, 2 - 1, (1ULL << 63) | ITS_ITT);
    its_cmd(qts, &slot, 0x09, 0, (1ULL << 63) | 0);
    its_cmd(qts, &slot, 0x0a, 0 | (8192ULL << 32), 0);
    its_cmd(qts, &slot, 0x0a, 1 | (8193ULL << 32), 0);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0);
    its_cmd(qts, &slot, 0x03, 0, 0);                   /* INT dev 0 ev 0 */
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x1);
    /* an MSI write: qtest's requester ID is 0, the device ID */
    qtest_writel(qts, GITS_BASE + GITS_TRANSLATER, 1);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x3);
    /*
     * The SoC's translater (GIC_TRANSLATER 0x01000000, the dtb's
     * synquacer-pre-its): a write at + 4 * D is DeviceID D's MSI.
     */
    qtest_writeb(qts, LPI_PROP + 2, 0xa1);
    its_cmd(qts, &slot, 0x08 | (5ULL << 32), 2 - 1,
            (1ULL << 63) | (ITS_ITT + 0x100));
    its_cmd(qts, &slot, 0x0a | (5ULL << 32), 1 | (8194ULL << 32), 0);
    qtest_writel(qts, 0x01000000 + 4 * 5, 1);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x7);
    g_assert_cmphex(qtest_readl(qts, 0x01000000 + 4 * 5), ==, 0);
    qtest_quit(qts);
}

/*
 * Redistributor reset values of the GIC-500 r1p1 (register workbook sheet
 * 124, REDISTRIBUTOR_CONTROL_LPI_n): GICR_CTLR 0h, bits 2:1 reserved (no
 * CES bit: a GICv3.0 part); GICR_TYPER lower word bits 31:24 reserved, so
 * CommonLPIAff [25:24] reads 0 (Arm DDI 0516E Table 3-7 note c lists no
 * such field). EnableLPIs set and cleared by software (QEMU's choice; TI
 * and Arm silent, HW-VERIFY in hw/intc/arm_gicv3_common.c); a system
 * reset brings CTLR back to 0.
 */
static void test_gic500_redist_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int n = 0; n < 8; n++) {
        uint64_t rd = GICR_BASE + n * 0x20000ULL;
        uint32_t typer = qtest_readl(qts, rd + 0x8);

        g_assert_cmphex(qtest_readl(qts, rd + GICR_CTLR), ==, 0);
        g_assert_cmphex(typer & (3u << 24), ==, 0);
        g_assert_cmphex(typer & 0xff0000ffu, ==, n == 7 ? 0x11 : 0x1);
        g_assert_cmphex((typer >> 8) & 0xffff, ==, n);
    }
    qtest_writel(qts, GICR_BASE + GICR_CTLR, 1);
    g_assert_cmphex(qtest_readl(qts, GICR_BASE + GICR_CTLR), ==, 1);
    qtest_writel(qts, GICR_BASE + GICR_CTLR, 0);
    g_assert_cmphex(qtest_readl(qts, GICR_BASE + GICR_CTLR), ==, 0);
    qtest_writel(qts, GICR_BASE + GICR_CTLR, 1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GICR_BASE + GICR_CTLR), ==, 0);
    qtest_quit(qts);
}

/*
 * GIC_TRANSLATER window DeviceIDs above 16 bits: GITS_TYPER gives 21
 * DeviceID bits (sheet 124, 09028F31h: Devbits 20), the 4 MB window
 * offsets from 40000h on carry DeviceIDs 10000h-FFFFFh. DeviceID 10005h
 * (offset 40014h) with a 1 MB flat device table (256 pages of 4 KB).
 */
#define ITS2_DEVT           0x80400000ULL   /* 1 MiB */
#define ITS2_ITT            0x80500000ULL

static void test_gic_translater_wide_devid(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const uint64_t devid = 0x10005;
    int slot = 0;

    qtest_writeq(qts, GICR_BASE + GICR_PROPBASER, LPI_PROP | (14 - 1));
    qtest_writeq(qts, GICR_BASE + GICR_PENDBASER, LPI_PEND);
    qtest_writeb(qts, LPI_PROP + 0, 0xa1);
    qtest_writeb(qts, LPI_PROP + 1, 0xa1);
    qtest_writel(qts, GICR_BASE + GICR_CTLR, 1);
    qtest_writeq(qts, GITS_BASE + GITS_BASER(0),
                 qtest_readq(qts, GITS_BASE + GITS_BASER(0)) |
                 (1ULL << 63) | ITS2_DEVT | (256 - 1));
    qtest_writeq(qts, GITS_BASE + GITS_CBASER, (1ULL << 63) | ITS_CMDQ);
    qtest_writeq(qts, GITS_BASE + GITS_CWRITER, 0);
    qtest_writel(qts, GITS_BASE + GITS_CTLR, 1);

    /* MAPD devid (2 event ID bits), MAPC icid 0 -> CPU 0, MAPTI ev 1 */
    its_cmd(qts, &slot, 0x08 | (devid << 32), 2 - 1,
            (1ULL << 63) | ITS2_ITT);
    its_cmd(qts, &slot, 0x09, 0, (1ULL << 63) | 0);
    its_cmd(qts, &slot, 0x0a | (devid << 32), 1 | (8193ULL << 32), 0);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0);
    /* the truncated DeviceID 0005h is not mapped: nothing may fire */
    qtest_writel(qts, 0x01000000 + 4 * (devid & 0xffff), 1);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0);
    qtest_writel(qts, 0x01000000 + 4 * devid, 1);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x2);
    /* the last DeviceID of the window, unmapped: dropped, no fault */
    qtest_writel(qts, 0x01000000 + 4 * 0xfffff, 1);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x2);
    qtest_quit(qts);
}

/*
 * GIC-500 LPI tracking and cache statistics (gic500-impdef; sheet 124
 * l.8611-8640 lists GITS_TRKCTLR..TRKLCR without their meaning, Arm DDI
 * 0516E 3.14 gives it). Writing GITS_TRKCTLR.LPI track (bit 1) captures
 * the next GITS_TRANSLATER write or INT command: GITS_TRKR bit 0 "tracked"
 * plus the first reason it failed (bit 1 DeviceID out of range, 2 DeviceID
 * unmapped, 3 EventID out of range, 4 no translation, 5 target out of
 * range, 6 pINTID above GICR_PROPBASER.IDbits), the DeviceID, EventID, and
 * on success the pINTID and target core. GITS_TRKICR/TRKLCR count ITE and
 * LPI cache hits (31:16) and misses (15:0) from the last Cache count reset
 * (GITS_TRKCTLR bit 0); MAPTI, MAPD drop ITE cache entries, INV, INVALL LPI
 * cache entries (the choices: HW-VERIFY in hw/intc/arm_gicv3_its.c).
 */
#define GITS_TRKCTLR        0xc000
#define GITS_TRKR           0xc004
#define GITS_TRKDIDR        0xc008
#define GITS_TRKPIDR        0xc00c
#define GITS_TRKVIDR        0xc010
#define GITS_TRKTGTR        0xc014
#define GITS_TRKICR         0xc018
#define GITS_TRKLCR         0xc01c
#define SOC_TRANSLATER      0x01000000ULL

/* Arm LPI track, then send DeviceID @devid's event @ev; return GITS_TRKR */
static uint32_t its_track(QTestState *qts, int *slot, uint32_t devid,
                          uint32_t ev, bool by_int)
{
    qtest_writel(qts, GITS_BASE + GITS_TRKCTLR, 2);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKR), ==, 0);
    if (by_int) {
        its_cmd(qts, slot, 0x03 | ((uint64_t)devid << 32), ev, 0);
    } else {
        qtest_writel(qts, SOC_TRANSLATER + 4 * devid, ev);
    }
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKDIDR), ==, devid);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKVIDR), ==, ev);
    return qtest_readl(qts, GITS_BASE + GITS_TRKR);
}

static void its_send(QTestState *qts, uint32_t ev, uint32_t icr, uint32_t lcr)
{
    qtest_writel(qts, SOC_TRANSLATER, ev);      /* DeviceID 0 */
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKICR), ==, icr);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKLCR), ==, lcr);
}

static void test_gic500_lpi_track(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    int slot = 0;

    /* RD0: 14 ID bits (LPIs up to 16383), EnableLPIs; ITS as gic-its */
    qtest_writeq(qts, GICR_BASE + GICR_PROPBASER, LPI_PROP | (14 - 1));
    qtest_writeq(qts, GICR_BASE + GICR_PENDBASER, LPI_PEND);
    qtest_writeb(qts, LPI_PROP + 0, 0xa1);
    qtest_writeb(qts, LPI_PROP + 1, 0xa1);
    qtest_writel(qts, GICR_BASE + GICR_CTLR, 1);
    qtest_writeq(qts, GITS_BASE + GITS_BASER(0),
                 qtest_readq(qts, GITS_BASE + GITS_BASER(0)) |
                 (1ULL << 63) | ITS_DEVT);      /* 1 page: DeviceIDs 0-511 */
    qtest_writeq(qts, GITS_BASE + GITS_CBASER, (1ULL << 63) | ITS_CMDQ);
    qtest_writeq(qts, GITS_BASE + GITS_CWRITER, 0);
    qtest_writel(qts, GITS_BASE + GITS_CTLR, 1);

    /*
     * DeviceID 0, events 0-3: ev 0 -> 8192 and ev 2 -> 20000 in collection
     * 0 (CPU 0), ev 3 -> 8195 in hardware collection 1 (never mapped);
     * DeviceID 1 mapped with no events
     */
    its_cmd(qts, &slot, 0x08, 2 - 1, (1ULL << 63) | ITS_ITT);
    its_cmd(qts, &slot, 0x09, 0, (1ULL << 63) | 0);
    its_cmd(qts, &slot, 0x0a, 0 | (8192ULL << 32), 0);
    its_cmd(qts, &slot, 0x0a, 2 | (20000ULL << 32), 0);
    its_cmd(qts, &slot, 0x0a, 3 | (8195ULL << 32), 1);
    its_cmd(qts, &slot, 0x08 | (1ULL << 32), 2 - 1,
            (1ULL << 63) | (ITS_ITT + 0x100));

    /* GITS_TRKCTLR is write-only, the others read-only */
    qtest_writel(qts, GITS_BASE + GITS_TRKDIDR, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKDIDR), ==, 0);

    /* a good LPI: tracked, pINTID 8192 to core 0, and it is pending */
    g_assert_cmphex(its_track(qts, &slot, 0, 0, false), ==, 0x01);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKPIDR), ==, 8192);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKTGTR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKCTLR), ==, 0);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x1);
    /* the failures, each with the first reason */
    g_assert_cmphex(its_track(qts, &slot, 600, 0, false), ==, 0x03);
    g_assert_cmphex(its_track(qts, &slot, 3, 0, false), ==, 0x05);
    g_assert_cmphex(its_track(qts, &slot, 0, 4, false), ==, 0x09);
    g_assert_cmphex(its_track(qts, &slot, 1, 0, false), ==, 0x11);
    g_assert_cmphex(its_track(qts, &slot, 0, 3, true), ==, 0x21);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKPIDR), ==, 0);
    g_assert_cmphex(its_track(qts, &slot, 0, 2, false), ==, 0x41);
    /* one capture per arming: the next request leaves them as they are */
    qtest_writel(qts, SOC_TRANSLATER + 4 * 1, 1);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKR), ==, 0x41);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKDIDR), ==, 0);

    /* cache statistics from a Cache count reset; ev 1 -> 8193 is new */
    qtest_writel(qts, GITS_BASE + GITS_TRKCTLR, 1);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKICR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKLCR), ==, 0);
    its_cmd(qts, &slot, 0x0a, 1 | (8193ULL << 32), 0);
    its_send(qts, 1, 0x00000001, 0x00000001);   /* both miss */
    its_send(qts, 1, 0x00010001, 0x00010001);   /* both hit */
    its_send(qts, 0, 0x00020001, 0x00020001);   /* cached before the reset */
    /* MAPTI again drops (0, 1) from the ITE cache, not 8193's LPI entry */
    its_cmd(qts, &slot, 0x0a, 1 | (8193ULL << 32), 0);
    its_send(qts, 1, 0x00020002, 0x00030001);
    /* INV drops 8193 from the LPI cache */
    its_cmd(qts, &slot, 0x0c, 1, 0);
    its_send(qts, 1, 0x00030002, 0x00030002);
    /* MAPD drops DeviceID 0's ITE entries, INVALL the whole LPI cache */
    its_cmd(qts, &slot, 0x08, 2 - 1, (1ULL << 63) | ITS_ITT);
    its_send(qts, 0, 0x00030003, 0x00040002);
    its_cmd(qts, &slot, 0x0d, 0, 0);
    its_send(qts, 0, 0x00040003, 0x00040003);
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0x3);
    /* Cache count reset zeroes both */
    qtest_writel(qts, GITS_BASE + GITS_TRKCTLR, 1);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKICR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GITS_BASE + GITS_TRKLCR), ==, 0);
    qtest_quit(qts);
}

/*
 * ddr-layout=BASE:SIZE[+BASE:SIZE...]: banks in the SoC's DDR windows
 * (2 GiB at 0x80000000, 32 GiB at 0x800000000 less its first 2 GiB,
 * TRM 8.2.3.3), adding up to -m.
 */
static void test_ddr_layout(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS ",ddr-layout=0x880000000:1G+"
                                 "0x80000000:1G+0xc0000000:1G -m 3G");
    g_autofree char *mtree = qtest_hmp(qts, "info mtree -f");

    /* the flat view: bank 0 at RAM offset 0, banks 1 and 2 from 1 GiB on */
    g_assert_nonnull(strstr(mtree, "0000000880000000-00000008bfffffff "
                            "(prio 0, ram): j784s4.ddr\r"));
    g_assert_nonnull(strstr(mtree, "0000000080000000-00000000ffffffff "
                            "(prio 0, ram): j784s4.ddr @0000000040000000"));
    qtest_writeq(qts, 0x880000000ULL, 0x1111111111111111ULL);
    qtest_writeq(qts, 0x80000000ULL, 0x2222222222222222ULL);
    qtest_writeq(qts, 0xfffffff8ULL, 0x3333333333333333ULL);
    g_assert_cmphex(qtest_readq(qts, 0x880000000ULL), ==,
                    0x1111111111111111ULL);
    g_assert_cmphex(qtest_readq(qts, 0x80000000ULL), ==,
                    0x2222222222222222ULL);
    g_assert_cmphex(qtest_readq(qts, 0xfffffff8ULL), ==,
                    0x3333333333333333ULL);
    qtest_quit(qts);

    /* TI's layout written out: 8 GiB as 2 + 6, as the default gives */
    qts = qtest_init(MACHINE_ARGS ",ddr-layout=0x80000000:2G+0x880000000:6G"
                     " -m 8G -object memory-backend-ram,id=ram,size=8G,"
                     "reserve=off -machine memory-backend=ram");
    qtest_writeq(qts, 0x880000000ULL + 6 * 0x40000000ULL - 8, 0x44);
    g_assert_cmphex(qtest_readq(qts, 0x880000000ULL + 6 * 0x40000000ULL - 8),
                    ==, 0x44);
    qtest_quit(qts);
}

static void check_ddr_layout_rejected(const char *layout, const char *m,
                                      const char *msg)
{
    g_autofree char *machine = g_strdup_printf("j784s4-evm,ddr-layout=%s",
                                               layout);
    const char *argv[] = {
        qtest_qemu_binary(NULL), "-machine", machine, "-m", m,
        "-accel", "qtest", "-display", "none", "-nodefaults",
        "-device", "no-such-device", NULL,
    };
    g_autofree char *err_out = NULL;
    g_autoptr(GError) err = NULL;
    gint status;

    g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL,
                               G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL,
                               &err_out, &status, &err));
    g_test_message("ddr-layout=%s -m %s: %s", layout, m, err_out);
    g_assert_nonnull(strstr(err_out, msg));
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 1);
}

static void test_ddr_layout_invalid(void)
{
    check_ddr_layout_rejected("0x80000000:2G", "3G", "add up to 2048 MiB");
    check_ddr_layout_rejected("0x80000000", "2G", "is not BASE:SIZE");
    check_ddr_layout_rejected("0x80000000:0", "2G", "is not BASE:SIZE");
    check_ddr_layout_rejected("0x80000000:1G:1G", "1G", "is not BASE:SIZE");
    check_ddr_layout_rejected("0x80080000:1M", "1M", "MiB-aligned");
    check_ddr_layout_rejected("0xc0000000:2G", "2G",
                              "outside the SoC's DDR windows");
    check_ddr_layout_rejected("0x40000000:1G", "1G",
                              "outside the SoC's DDR windows");
    check_ddr_layout_rejected("0xf80000000:4G", "4G",
                              "outside the SoC's DDR windows");
    /* TRM 8.2.3.3: the first 2 GB of region 1 cannot be reached */
    check_ddr_layout_rejected("0x800000000:1G", "1G",
                              "the first 2 GiB of the DDRSS's region 1");
    check_ddr_layout_rejected("0x87ff00000:2M", "2M",
                              "the first 2 GiB of the DDRSS's region 1");
    check_ddr_layout_rejected("0x80000000:1G+0xa0000000:1G", "2G",
                              "overlaps bank 0");
    check_ddr_layout_rejected("0x80000000:64M+0x84000000:64M+0x88000000:64M+"
                              "0x8c000000:64M+0x90000000:64M", "320M",
                              "at most 4 banks");
}

static void test_ddr_two_banks(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS " -m 4G");

    /* 2 GiB low, 2 GiB high: two distinct banks of one RAM. */
    qtest_writeq(qts, DDR_LO_BASE, 0x1111111111111111ULL);
    qtest_writeq(qts, DDR_LO_BASE + 0x7ffffff8ULL, 0x2222222222222222ULL);
    qtest_writeq(qts, DDR_HI_BASE, 0x3333333333333333ULL);
    qtest_writeq(qts, DDR_HI_BASE + 0x7ffffff8ULL, 0x4444444444444444ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_LO_BASE), ==, 0x1111111111111111ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_LO_BASE + 0x7ffffff8ULL), ==,
                    0x2222222222222222ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_HI_BASE), ==, 0x3333333333333333ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_HI_BASE + 0x7ffffff8ULL), ==,
                    0x4444444444444444ULL);
    qtest_quit(qts);
}

/*
 * PSRAM2KECC0 at 0x0 (2 KB) and PSRAMECC0 at 0x200000 (1 KB), TRM SPRUJ52E
 * Table 2-1, RAM (77c0fbf985). TI's U-Boot stores bi_dram[] through a NULL
 * gd->bd at 0x78-0x98 and reads it back (ab9579e4a1), and TI's SPL reads
 * 0x18 through a NULL rflow. Nothing else is mapped below main_ctrl_mmr0
 * at 0x100000: the unimplemented LOW_UNALLOCATED window (0x0-0xfffff,
 * 9f800f303d) is gone, so a CPU access at
 * 0x800-0xfffff or 0x200400-0x5fffff is a bus error, as on the board
 * (inferred: nothing there in TI's dtb or Table 2-1). qtest's own
 * accesses to nothing read 0 and drop the write.
 */
/* HW-VERIFY(bus): a CPU access between the two low RAMs and CTRL_MMR0 (0x800 to 0xfffff, and 0x200400 to 0x5fffff) takes a bus error, and PSRAM2KECC0 at 0x0 (2 KB) and PSRAMECC0 at 0x200000 (1 KB) read 0 after reset; TI: TRM SPRUJ52E Table 2-1 lists the two RAMs and nothing else there; it does not say what an access to the unlisted addresses does nor what the RAMs hold after reset; check: in U-Boot on the EVM md.l 0x0 8 and md.l 0x200000 4 right after a power-on (before U-Boot's own stores through a NULL gd->bd matter: note 0x78-0x98), then md.l 0x1000 1: a synchronous abort means the model is right about the gap (U-Boot resets after it) */
static void test_psram(void)
{
    g_autofree char *mtree = NULL;
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* Zero at reset (inferred), both ends of each RAM keep what is written */
    g_assert_cmphex(qtest_readq(qts, 0x18), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x200000), ==, 0);
    qtest_writeq(qts, 0x0, 0x0123456789abcdefULL);
    qtest_writeq(qts, 0x78, 0x0000000880000000ULL);
    qtest_writeq(qts, 0x7f8, 0x5555aaaa5555aaaaULL);
    qtest_writel(qts, 0x200000, 0x87654321);
    qtest_writel(qts, 0x2003fc, 0x12345678);
    g_assert_cmphex(qtest_readq(qts, 0x0), ==, 0x0123456789abcdefULL);
    g_assert_cmphex(qtest_readq(qts, 0x78), ==, 0x0000000880000000ULL);
    g_assert_cmphex(qtest_readq(qts, 0x7f8), ==, 0x5555aaaa5555aaaaULL);
    g_assert_cmphex(qtest_readl(qts, 0x200000), ==, 0x87654321);
    g_assert_cmphex(qtest_readl(qts, 0x2003fc), ==, 0x12345678);

    /* Their sizes: what lies just beyond each keeps nothing */
    qtest_writel(qts, 0x800, 0xa5a5a5a5);
    g_assert_cmphex(qtest_readl(qts, 0x800), ==, 0);
    qtest_writel(qts, 0xffffc, 0x5a5a5a5a);
    g_assert_cmphex(qtest_readl(qts, 0xffffc), ==, 0);
    qtest_writel(qts, 0x200400, 0xa5a5a5a5);
    g_assert_cmphex(qtest_readl(qts, 0x200400), ==, 0);
    g_assert_cmphex(qtest_readq(qts, 0x7f8), ==, 0x5555aaaa5555aaaaULL);
    g_assert_cmphex(qtest_readl(qts, 0x2003fc), ==, 0x12345678);

    /*
     * The flat view: the two RAMs, and at 0x800 and past 0x2003ff only
     * the unmodelled catch-all (a hole, a bus error)
     */
    mtree = qtest_hmp(qts, "info mtree -f");
    g_assert_nonnull(strstr(mtree, "0000000000000000-00000000000007ff "
                            "(prio 0, ram): j784s4.psram2kecc0"));
    g_assert_nonnull(strstr(mtree, "0000000000000800-00000000000fffff "
                            "(prio -2500, i/o): unmodelled"));
    g_assert_null(strstr(mtree, "LOW_UNALLOCATED"));
    g_assert_nonnull(strstr(mtree, "0000000000200000-00000000002003ff "
                            "(prio 0, ram): j784s4.psramecc0"));
    g_assert_nonnull(strstr(mtree, "0000000000200400-00000000003fffff "
                            "(prio -2500, i/o): unmodelled"));
    qtest_quit(qts);
}

/*
 * NAVSS0_MSRAM_0 (workbook sheets 163 and 188, RAM_REG BYTE3-0 R/W, reset
 * 0; TRM Table 2-1 NAVSS0_MSRAM0_SLV_RAM 0x30000000, 64 KB): plain RAM,
 * every byte lane on its own, both ends kept.
 */
static void test_navss_msram(void)
{
    g_autofree char *mtree = NULL;
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, 0x30000000ULL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x3000fffcULL), ==, 0);
    qtest_writel(qts, 0x30000000ULL, 0x11223344);
    qtest_writeb(qts, 0x30000001ULL, 0xaa);     /* BYTE1 alone */
    qtest_writew(qts, 0x30000002ULL, 0x5566);   /* BYTE3:2 */
    qtest_writeq(qts, 0x3000fff8ULL, 0x0123456789abcdefULL);
    g_assert_cmphex(qtest_readl(qts, 0x30000000ULL), ==, 0x5566aa44);
    g_assert_cmphex(qtest_readb(qts, 0x30000003ULL), ==, 0x55);
    g_assert_cmphex(qtest_readq(qts, 0x3000fff8ULL), ==,
                    0x0123456789abcdefULL);

    mtree = qtest_hmp(qts, "info mtree -f");
    g_assert_nonnull(strstr(mtree, "0000000030000000-000000003000ffff "
                            "(prio 0, ram): j784s4.navss-msram"));
    qtest_quit(qts);
}

static void test_unimplemented_reads_zero(void)
{
    static const uint64_t addrs[] = {
        0x00630100ULL,      /* MAIN_GPIO bus window, past main_gpio6 */
        0x00a94000ULL,      /* gtc0, beyond GTC_CFG1 (16 KiB) */
        0x02000100ULL,      /* main_i2c0 window, past its 0x100 registers
                             * (at 0x0 REVNB_LO reads 0x080C, sheet 131) */
        0x04104100ULL,      /* usbss0 USBSS_CMN: no register past 0x1C
                             * (sheet 245); no USB model */
        0x0d7ff000ULL,      /* PCIE0_CORE bus window, past its stub rows */
        0x44083000ULL,      /* sms debug_messages */
        0x68000000ULL,      /* C7X_AW4_7_SRAM (not in the dtb) */
        0x6f000000ULL,      /* gic500_gicc */
        /* 0x400000000 FSS region 0 is OSPI0's data (the FSS model) */
        /* MSRAM_512K0-2 (0x4f02000000) are RAM */
    };
    /* USB0, PCIE0 and the C7x SRAM window on purpose: no out-of-scope alarm */
    QTestState *qts = qtest_init(MACHINE_ARGS ",offscope-alarm=off");

    for (int i = 0; i < ARRAY_SIZE(addrs); i++) {
        qtest_writel(qts, addrs[i], 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, addrs[i]), ==, 0);
    }
    /*
     * A stubbed block's register reads TI's reset value (the stub table,
     * ti-j784s4-stub-regs.c.inc): USB0 USBSS_CMN PID (sheet 245,
     * 0x04104000, reset 68226900h, R) ignores the write.
     */
    qtest_writel(qts, 0x04104000ULL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x04104000ULL), ==, 0x68226900);
    qtest_quit(qts);
}

/*
 * The security manager's SYS_STATUS: device type GP (3) in bits 3:0, which
 * TI's U-Boot reads in get_device_type() to skip authentication.
 */
#define SEC_MGR_SYS_STATUS  0x44234100ULL

static void test_sec_mgr_gp(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, SEC_MGR_SYS_STATUS) & 0xf, ==, 3);
    qtest_quit(qts);
}

static void test_sec_proxy_direction(void)
{
    QTestState *qts;

    if (!J784S4_SOC_DATA_MERGED) {
        g_test_skip("needs the secure proxy's read-threads (other branch)");
        return;
    }
    qts = qtest_init(MACHINE_ARGS);
    /* Thread 11 is firmware-to-host (DIR set), 13 host-to-firmware. */
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_CTRL(TISCI_RX)) & SP_CTRL_DIR,
                    ==, SP_CTRL_DIR);
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_CTRL(TISCI_TX)) & SP_CTRL_DIR,
                    ==, 0);
    qtest_quit(qts);
}

/*
 * The main proxy's SEC_PROXY0_CFG_MMRS at 0x31140000 (TRM appendix sheet 5
 * row 1058) with TI's register workbook reset values (sheet 204): config
 * 0x00400172, 64-byte messages and 370 threads; pid 0x66367100. The MCU
 * proxy's at 0x285b0000 (sheet 203): config 0x0040005a, pid 0x66366900.
 * Before, the main one was unmapped (read 0 from the unimplemented layer)
 * and both had the AM64x values.
 */
#define SP_MMRS_PID         0x31140000ULL
#define SP_MMRS_CONFIG      0x31140004ULL
#define MCU_SP_MMRS_PID     0x285b0000ULL
#define MCU_SP_MMRS_CONFIG  0x285b0004ULL

static void test_sec_proxy_mmrs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, SP_MMRS_CONFIG) >> 16, ==, 64);
    g_assert_cmphex(qtest_readl(qts, SP_MMRS_CONFIG), ==, 0x00400172);
    g_assert_cmphex(qtest_readl(qts, SP_MMRS_PID), ==, 0x66367100);
    g_assert_cmphex(qtest_readl(qts, MCU_SP_MMRS_CONFIG), ==, 0x0040005a);
    g_assert_cmphex(qtest_readl(qts, MCU_SP_MMRS_PID), ==, 0x66366900);
    /*
     * Read-only: a write leaves config as it was. A host's is blocked
     * before (firewall 4704, "everyone,r"; ti-j784s4-fwl qtest-host-fwls);
     * as TIFS (the list emptied) it reaches the device, which ignores it.
     */
    qtest_writel(qts, SP_MMRS_CONFIG, 0);
    g_assert_cmphex(qtest_readl(qts, SP_MMRS_CONFIG), ==, 0x00400172);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'qtest-host-fwls', 'value': '' } }"));
    qtest_writel(qts, SP_MMRS_CONFIG, 0);
    g_assert_cmphex(qtest_readl(qts, SP_MMRS_CONFIG), ==, 0x00400172);
    qtest_quit(qts);
}

/*
 * Thread counts: 370 main, 90 MCU threads (the CONFIG THREADS resets of
 * TI's register workbook 20250808, sheets 203 (NAVSS0_SEC_PROXY_0)
 * and 202 (MCU_NAVSS0_SEC_PROXY0)). A thread TI allocates (TISCI
 * j784s4 sec_proxy.html) has a non-zero rt status (a write thread its
 * credits, a read thread bit 30); one it leaves out reads the reset 0, as
 * past the last thread. Before, main had 256 threads, MCU 128.
 */
#define MCU_SP_RT(t)        (0x2a380000ULL + (t) * 0x1000)

static void test_sec_proxy_threads(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, SP_RT(342)), !=, 0);   /* DM rx */
    g_assert_cmphex(qtest_readl(qts, SP_RT(369)), ==, 0);   /* none */
    g_assert_cmphex(qtest_readl(qts, SP_RT(370)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_SP_RT(80)), !=, 0); /* DM rx */
    g_assert_cmphex(qtest_readl(qts, MCU_SP_RT(89)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_SP_RT(90)), ==, 0);
    qtest_quit(qts);
}

/*
 * I2C_REVNB_LO 0x080C and I2C_REVNB_HI 0x5040, the resets of TI's register
 * workbook 20250808 sheet 131 (I2C0, all ten instances).
 * Before, REVNB_LO read 0x40.
 */
static void test_i2c_revnb(void)
{
    static const uint64_t i2c[] = {
        0x02000000ULL, 0x02060000ULL, 0x40b00000ULL, 0x42120000ULL,
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(i2c); i++) {
        g_assert_cmphex(qtest_readw(qts, i2c[i]), ==, 0x080c);
        g_assert_cmphex(qtest_readw(qts, i2c[i] + 4), ==, 0x5040);
    }
    qtest_quit(qts);
}

static void test_tisci_version(void)
{
    QTestState *qts;

    if (!J784S4_SOC_DATA_MERGED) {
        g_test_skip("needs the J784S4 secure proxy and DMSC (other branches)");
        return;
    }
    qts = qtest_init(MACHINE_ARGS);

    /* Drain anything queued at reset on the reply thread. */
    if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }

    /* VERSION (0x0002), host 12, seq 1, flags AOP; no secure prefix. */
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x04,
                 (1u << 24) | (TISCI_HOST_A72_2 << 16) | 0x0002);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x08, 0x00000002);
    /* Commit with the last data word. */
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x3c, 0x00000000);

    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    /* Echoed type, host and seq; ACK (flags bit 1). */
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x04), ==,
                    (1u << 24) | (TISCI_HOST_A72_2 << 16) | 0x0002);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x08) & 0x2,
                    ==, 0x2);
    qtest_quit(qts);
}

/*
 * QUERY_FW_CAPS (0x0022) as Linux's ti_sci sends it at probe: host 12
 * (A72_2) on thread 13, reply on thread 11. The reply echoes the header,
 * ACKs, and has the 64-bit capabilities after it: GENERIC (bit 0), DM
 * split mode (bit 8: TI's J784S4 SDK runs the DM apart from TIFS),
 * UDMAP multi channel config (bit 16, TISCI 12.02.03 general/core.html;
 * rm_psil.txt l.272: J7 family), and the J7 low-power bits 6, 11, 12,
 * 14, 15 (IO_ONLY_PLUS_DDR, image encryption, boardcfg managed, IRQ and
 * clock context lost; hw/misc/ti-dmsc.c "The J7 family's low-power").
 */
static void test_tisci_fw_caps(void)
{
    QTestState *qts;

    if (!J784S4_SOC_DATA_MERGED) {
        g_test_skip("needs the J784S4 secure proxy and DMSC (other branches)");
        return;
    }
    qts = qtest_init(MACHINE_ARGS);

    if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }

    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x04,
                 (7u << 24) | (TISCI_HOST_A72_2 << 16) | 0x0022);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x08, 0x00000002);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x3c, 0x00000000);

    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x04), ==,
                    (7u << 24) | (TISCI_HOST_A72_2 << 16) | 0x0022);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x08) & 0x2,
                    ==, 0x2);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x0c), ==, 0x1d941);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x10), ==, 0x0);
    qtest_quit(qts);
}

/* Send a header-only request (AOP) from host 12; return the reply flags. */
static uint32_t tisci_send_hdr(QTestState *qts, uint16_t type, uint8_t seq)
{
    uint32_t w0 = ((uint32_t)seq << 24) | (TISCI_HOST_A72_2 << 16) | type;

    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x04, w0);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x08, 0x00000002);
    qtest_writel(qts, SP_TARGET(TISCI_TX) + 0x3c, 0x00000000);
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x04), ==, w0);
    w0 = qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x08);
    /* Reading the last word pops the message. */
    qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    return w0;
}

/*
 * GET_SOC_UID is ACKed (the SoC UID from the DIE_ID fuses or soc-uid=:
 * j784s4-efuse-test), with no -d unimp line any more. From A72_2 (Linux,
 * host 12, not secure) SA2UL_GET_DKEK is refused ("Secure Queue Only",
 * TISCI security/dkek_management.html), and READ_SWREV and
 * READ_KEYCNT_KEYREV are, on a GP device ("Available in GP: No",
 * security/otp_revision.html; on HS-SE they answer the OTP's values:
 * j784s4-efuse-test).
 */
static void test_tisci_zero_ack_unimp(void)
{
    static const struct {
        uint16_t type;
        const char *line;   /* NULL: NAKed */
    } msgs[] = {
        { 0x9021, "GET_SOC_UID" },
        { 0x9029, NULL },
        { 0x9033, NULL },
        { 0x9034, NULL },
    };
    g_autofree char *log = NULL, *text = NULL;
    QTestState *qts;
    uint8_t seq = 0;
    int fd;

    if (!J784S4_SOC_DATA_MERGED) {
        g_test_skip("needs the J784S4 secure proxy and DMSC (other branches)");
        return;
    }
    fd = g_file_open_tmp("j784s4-unimp-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS " -d unimp -D %s", log);
    if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < ARRAY_SIZE(msgs); i++) {
            g_assert_cmphex(tisci_send_hdr(qts, msgs[i].type, ++seq) & 0x2,
                            ==, msgs[i].line ? 0x2 : 0);
        }
    }
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    for (int i = 0; i < ARRAY_SIZE(msgs) && msgs[i].line; i++) {
        g_assert_null(strstr(text, msgs[i].line));
    }
}

/* main_sdhci0 and its SS/PHY window */
#define SDHCI0_BASE         0x04f80000ULL
#define SDHCI0_PHY_BASE     0x04f88000ULL
#define SDHC_ARGUMENT2      0x00
#define SDHC_BLKSIZE        0x04
#define SDHC_ARGUMENT       0x08
#define SDHC_TRNMOD         0x0c    /* and CMDREG at 0x0e */
#define SDHC_RSPREG0        0x10
#define SDHC_BDATA          0x20
#define SDHC_PRNSTS         0x24
#define SDHC_PWRCON         0x29
#define SDHC_CLKCON         0x2c
#define SDHC_NORINTSTS      0x30
#define SDHC_ERRINTSTS      0x32
#define SDHC_NORINTSTSEN    0x34
#define SDHC_ERRINTSTSEN    0x36
#define SDHC_CAPAB          0x40
#define SDHC_HCVER          0xfe
#define SDHC_NIS_CMDCMP     0x0001
#define SDHC_NIS_RBUFRDY    0x0020
#define SDHC_NIS_ERR        0x8000
#define SDHC_EIS_CMDTIMEOUT 0x0001
#define SDHC_CARD_PRESENT   (1u << 16)
#define PHY_CTRL4           0x10c
#define PHY_STAT1           0x130
/*
 * Sheet 161's CAPABILITIES field resets (the SS's CTL_CFG_3:CTL_CFG_2 with
 * the 64-bit V3/V4 bits): base clock C8h (200 MHz), timeout clock 1 kHz;
 * the register row's 0x980004077CECC460 disagrees with its own fields
 */
#define SDHCI0_CAPAREG      0x980004077cecc801ULL
#define EMMC_BOOT_SIZE      (4 * 1024 * 1024)
#define EMMC_USER_SIZE      (1024 * 1024)
#define EXT_CSD_BOOT_MULT   226

/* CMDREG flags: response type, CRC and index checks, data present */
#define CMD_R136            0x09
#define CMD_R48             0x02
#define CMD_R1              0x1a
#define CMD_R1_DATA         0x3a
/* TRNMOD bits */
#define TRNS_BLK_CNT_EN     0x0002
#define TRNS_ACMD23         0x0008
#define TRNS_READ           0x0010
#define TRNS_MULTI          0x0020

static uint32_t sdhci_cmd(QTestState *qts, uint64_t base, unsigned idx,
                          uint32_t arg, unsigned flags)
{
    uint16_t sts;

    qtest_writel(qts, base + SDHC_ARGUMENT, arg);
    qtest_writel(qts, base + SDHC_TRNMOD,
                 ((idx << 8 | flags) << 16) | (flags & 0x20 ? TRNS_READ : 0));
    sts = qtest_readw(qts, base + SDHC_NORINTSTS);
    g_assert_cmphex(sts & (SDHC_NIS_CMDCMP | SDHC_NIS_ERR), ==,
                    SDHC_NIS_CMDCMP);
    qtest_writew(qts, base + SDHC_NORINTSTS, SDHC_NIS_CMDCMP);
    return qtest_readl(qts, base + SDHC_RSPREG0);
}

static uint32_t sdhci0_cmd(QTestState *qts, unsigned idx, uint32_t arg,
                           unsigned flags)
{
    return sdhci_cmd(qts, SDHCI0_BASE, idx, arg, flags);
}

/*
 * The PHY calibrates when PDB rises (TI's sdhci_am654 probe polls
 * CALDONE) and keeps what is written; the host's capabilities and spec
 * version; no card without a drive, yet SD Bus Power sticks and a command
 * times out at once.
 */
static void test_sdhci0_host(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t caps;

    g_assert_cmphex(qtest_readl(qts, SDHCI0_PHY_BASE + PHY_STAT1), ==, 0xe0);
    qtest_writel(qts, SDHCI0_PHY_BASE + 0x100, 0x00010001);   /* PDB */
    qtest_clock_step(qts, 2000);        /* the calibration: 2 us */
    g_assert_cmphex(qtest_readl(qts, SDHCI0_PHY_BASE + PHY_STAT1), ==, 0xe2);
    qtest_writel(qts, SDHCI0_PHY_BASE + PHY_CTRL4, 0x00100310);
    g_assert_cmphex(qtest_readl(qts, SDHCI0_PHY_BASE + PHY_CTRL4), ==,
                    0x00100310);

    caps = qtest_readl(qts, SDHCI0_BASE + SDHC_CAPAB) |
           (uint64_t)qtest_readl(qts, SDHCI0_BASE + SDHC_CAPAB + 4) << 32;
    g_assert_cmphex(caps, ==, SDHCI0_CAPAREG);
    /* spec 4.10, vendor 10h */
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_HCVER), ==, 0x1004);
    /* no -drive: no card */
    g_assert_cmphex(qtest_readl(qts, SDHCI0_BASE + SDHC_PRNSTS) &
                    SDHC_CARD_PRESENT, ==, 0);
    /*
     * SD Bus Power sticks all the same (an embedded slot, no card detect
     * pin: TI's driver polls the bit for 1.5 s on every power-up), and a
     * command to the absent card ends at once with a command timeout.
     */
    qtest_writeb(qts, SDHCI0_BASE + SDHC_PWRCON, 0x0b);  /* 1.8 V, on */
    g_assert_cmphex(qtest_readb(qts, SDHCI0_BASE + SDHC_PWRCON), ==, 0x0b);
    qtest_writew(qts, SDHCI0_BASE + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI0_BASE + SDHC_CLKCON, 0x0007);
    qtest_writew(qts, SDHCI0_BASE + SDHC_NORINTSTSEN, 0xffff);
    qtest_writew(qts, SDHCI0_BASE + SDHC_ERRINTSTSEN, 0xffff);
    qtest_writel(qts, SDHCI0_BASE + SDHC_ARGUMENT, 0);
    qtest_writel(qts, SDHCI0_BASE + SDHC_TRNMOD, (1 << 8 | CMD_R48) << 16);
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) &
                    (SDHC_NIS_CMDCMP | SDHC_NIS_ERR), ==,
                    SDHC_NIS_CMDCMP | SDHC_NIS_ERR);
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_ERRINTSTS), ==,
                    SDHC_EIS_CMDTIMEOUT);
    qtest_quit(qts);
}

/*
 * The eMMC from -drive if=sd,index=0: identification with the 1.8 V
 * window only (OCR bit 7, as Linux asks with TI's 1.8 V-only host), then
 * EXT_CSD read by PIO shows the two 4 MiB boot partitions, then a
 * two-block write with Auto CMD23 reaches the image file.
 */
/* Card up to Transfer state on main_sdhci0, then its EXT_CSD by CMD8 */
static void sdhci0_ext_csd(QTestState *qts, uint8_t *ext_csd)
{
    uint32_t r;

    g_assert_cmphex(qtest_readl(qts, SDHCI0_BASE + SDHC_PRNSTS) &
                    SDHC_CARD_PRESENT, ==, SDHC_CARD_PRESENT);
    qtest_writeb(qts, SDHCI0_BASE + SDHC_PWRCON, 0x0b);  /* 1.8 V, on */
    qtest_writew(qts, SDHCI0_BASE + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI0_BASE + SDHC_CLKCON, 0x0007);
    qtest_writel(qts, SDHCI0_BASE + SDHC_NORINTSTSEN, 0xffffffff);

    sdhci0_cmd(qts, 0, 0, 0);                           /* GO_IDLE */
    r = sdhci0_cmd(qts, 1, 0, CMD_R48);                 /* inquiry */
    g_assert_cmphex(r & 0x00ffff80, ==, 0x00ffff80);
    /* 1.70-1.95 V only, sector mode asked: powered up, byte mode (1 MiB) */
    r = sdhci0_cmd(qts, 1, 0x40000080, CMD_R48);
    g_assert_cmphex(r, ==, 0x80ffff80);
    sdhci0_cmd(qts, 2, 0, CMD_R136);                    /* ALL_SEND_CID */
    sdhci0_cmd(qts, 3, 0x00010000, CMD_R1);             /* SET_RCA 1 */
    sdhci0_cmd(qts, 7, 0x00010000, CMD_R1);             /* SELECT */

    qtest_writew(qts, SDHCI0_BASE + SDHC_BLKSIZE, 512);
    qtest_writew(qts, SDHCI0_BASE + SDHC_BLKSIZE + 2, 1);
    sdhci0_cmd(qts, 8, 0, CMD_R1_DATA);                 /* SEND_EXT_CSD */
    for (int i = 0; i < 100 &&
         !(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) & SDHC_NIS_RBUFRDY);
         i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) &
                    SDHC_NIS_RBUFRDY, ==, SDHC_NIS_RBUFRDY);
    for (int i = 0; i < 512; i += 4) {
        uint32_t w = qtest_readl(qts, SDHCI0_BASE + SDHC_BDATA);

        ext_csd[i] = w;
        ext_csd[i + 1] = w >> 8;
        ext_csd[i + 2] = w >> 16;
        ext_csd[i + 3] = w >> 24;
    }
}

static void test_sdhci0_emmc(void)
{
    g_autofree char *img = NULL;
    g_autofree char *args = NULL;
    uint8_t ext_csd[512];
    QTestState *qts;
    uint32_t r;
    int fd;

    fd = g_file_open_tmp("j784s4-emmc-XXXXXX.img", &img, NULL);
    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 2 * EMMC_BOOT_SIZE + EMMC_USER_SIZE) == 0);
    close(fd);
    args = g_strdup_printf(MACHINE_ARGS
                           " -drive if=sd,index=0,format=raw,file=%s", img);
    qts = qtest_init(args);

    sdhci0_ext_csd(qts, ext_csd);
    g_assert_cmpuint(ext_csd[EXT_CSD_BOOT_MULT], ==,
                     EMMC_BOOT_SIZE / (128 * 1024));

    /*
     * Two blocks by CMD25 with Auto CMD23 (block count in Argument 2), as
     * Linux's sdhci writes: the card must be back in Transfer state after
     * the last block, with no CMD12; the data lands after the two boot
     * partitions in the image file.
     */
    qtest_writew(qts, SDHCI0_BASE + SDHC_BLKSIZE + 2, 2);
    qtest_writel(qts, SDHCI0_BASE + SDHC_ARGUMENT2, 2);
    qtest_writel(qts, SDHCI0_BASE + SDHC_ARGUMENT, 0);
    qtest_writel(qts, SDHCI0_BASE + SDHC_TRNMOD,
                 (25 << 8 | CMD_R1_DATA) << 16 | TRNS_MULTI | TRNS_ACMD23 |
                 TRNS_BLK_CNT_EN);
    g_assert_cmphex(qtest_readw(qts, SDHCI0_BASE + SDHC_NORINTSTS) &
                    SDHC_NIS_CMDCMP, ==, SDHC_NIS_CMDCMP);
    qtest_writew(qts, SDHCI0_BASE + SDHC_NORINTSTS, 0xffff);
    for (int i = 0; i < 2 * 512; i += 4) {
        qtest_writel(qts, SDHCI0_BASE + SDHC_BDATA, 0x4a370000 + i);
    }
    r = sdhci0_cmd(qts, 13, 0x00010000, CMD_R1);         /* SEND_STATUS */
    g_assert_cmpuint((r >> 9) & 0xf, ==, 4);             /* tran */
    qtest_quit(qts);

    {
        g_autofree char *buf = NULL;
        gsize len;

        g_assert(g_file_get_contents(img, &buf, &len, NULL));
        g_assert_cmpuint(len, ==, 2 * EMMC_BOOT_SIZE + EMMC_USER_SIZE);
        for (int i = 0; i < 2 * 512; i += 4) {
            g_assert_cmphex(ldl_le_p(buf + 2 * EMMC_BOOT_SIZE + i), ==,
                            0x4a370000 + i);
        }
    }
    unlink(img);
}

/*
 * EXT_CSD PARTITION_CONFIG (179): 0 on the -kernel path, 0x48 (BOOT_ACK,
 * boot from boot0) with tispl=, as TI's eMMC boot guide leaves the card;
 * TI's A72 SPL reads u-boot.img from the boot partition it names.
 */
#define EXT_CSD_PART_CONFIG 179
#define TISPL_MINI          "tests/qtest/tispl-mini.itb"

static void test_sdhci0_emmc_boot_config(void)
{
    static const char *const machine[] = {
        MACHINE_ARGS, MACHINE_ARGS ",tispl=" TISPL_MINI,
    };
    static const uint8_t want[] = { 0x00, 0x48 };
    g_autofree char *img = NULL;
    int fd;

    /* built by tests/qtest/meson.build only when dtc is found */
    if (!g_file_test(TISPL_MINI, G_FILE_TEST_EXISTS)) {
        g_test_skip(TISPL_MINI " not built: dtc not found");
        return;
    }
    fd = g_file_open_tmp("j784s4-emmc-XXXXXX.img", &img, NULL);
    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 2 * EMMC_BOOT_SIZE + EMMC_USER_SIZE) == 0);
    close(fd);
    for (int i = 0; i < ARRAY_SIZE(machine); i++) {
        g_autofree char *args = g_strdup_printf(
            "%s -drive if=sd,index=0,format=raw,file=%s", machine[i], img);
        QTestState *qts = qtest_init(args);
        uint8_t ext_csd[512];

        sdhci0_ext_csd(qts, ext_csd);
        g_assert_cmphex(ext_csd[EXT_CSD_PART_CONFIG], ==, want[i]);
        qtest_quit(qts);
    }
    unlink(img);
}

/* main_sdhci1 (the micro SD slot) and its SS/PHY window */
#define SDHCI1_BASE         0x04fb0000ULL
#define SDHCI1_PHY_BASE     0x04fb8000ULL
#define PHY_CTRL1           0x100
#define PHY_CTRL5           0x110
/* sheet 160's CAPABILITIES field resets (the SS's CTL_CFG_3:CTL_CFG_2) */
#define SDHCI1_CAPAREG      0x180004073de8c801ULL
#define SD_CARD_SIZE        (1024 * 1024)
#define SD_OCR_S18A         (1u << 24)

/*
 * The empty slot: capabilities (4-bit, removable, 3.3 V and 1.8 V), spec
 * 4.10, no card, and SD Bus Power that sticks without a card (TI's driver
 * polls it for 1.5 s at probe); the SS window keeps what is written.
 */
static void test_sdhci1_host(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t caps;

    caps = qtest_readl(qts, SDHCI1_BASE + SDHC_CAPAB) |
           (uint64_t)qtest_readl(qts, SDHCI1_BASE + SDHC_CAPAB + 4) << 32;
    g_assert_cmphex(caps, ==, SDHCI1_CAPAREG);
    g_assert_cmphex(qtest_readw(qts, SDHCI1_BASE + SDHC_HCVER), ==, 0x1004);
    g_assert_cmphex(qtest_readl(qts, SDHCI1_BASE + SDHC_PRNSTS) &
                    SDHC_CARD_PRESENT, ==, 0);
    /* no card: SD Bus Power is cleared (sheet 159 POWER_CONTROL[0]) */
    qtest_writeb(qts, SDHCI1_BASE + SDHC_PWRCON, 0x0f);  /* 3.3 V, on */
    g_assert_cmphex(qtest_readb(qts, SDHCI1_BASE + SDHC_PWRCON), ==, 0x0e);
    /* the internal clock stabilises at once */
    qtest_writew(qts, SDHCI1_BASE + SDHC_CLKCON, 0x0001);
    g_assert_cmphex(qtest_readw(qts, SDHCI1_BASE + SDHC_CLKCON) & 2, ==, 2);

    qtest_writel(qts, SDHCI1_PHY_BASE + PHY_CTRL1, 0x80000000);
    qtest_writel(qts, SDHCI1_PHY_BASE + PHY_CTRL4, 0x0010010f);
    qtest_writel(qts, SDHCI1_PHY_BASE + PHY_CTRL5, 0x00000007);
    g_assert_cmphex(qtest_readl(qts, SDHCI1_PHY_BASE + PHY_CTRL1), ==,
                    0x80000000);
    g_assert_cmphex(qtest_readl(qts, SDHCI1_PHY_BASE + PHY_CTRL4), ==,
                    0x0010010f);
    /* MMCSD1's PHY_CTRL_5 has no fields (sheet 160): reads 0 */
    g_assert_cmphex(qtest_readl(qts, SDHCI1_PHY_BASE + PHY_CTRL5), ==, 0);
    /* main_sdhci0's window is a different one */
    g_assert_cmphex(qtest_readl(qts, SDHCI0_PHY_BASE + PHY_CTRL4), ==, 0);
    qtest_quit(qts);
}

/*
 * The SD card from -drive if=sd,index=1: present, identified at 3.3 V
 * (SD 2.0 CMD8, ACMD41 asking for 1.8 V gets no S18A: no UHS-I), then a
 * PIO single-block read returns the image file's second sector.
 */
static void test_sdhci1_sd(void)
{
    g_autofree char *img = NULL;
    g_autofree char *args = NULL;
    uint8_t sector[512];
    QTestState *qts;
    uint32_t r, rca;
    int fd;

    fd = g_file_open_tmp("j784s4-sd-XXXXXX.img", &img, NULL);
    g_assert(fd >= 0);
    g_assert(ftruncate(fd, SD_CARD_SIZE) == 0);
    for (int i = 0; i < 512; i++) {
        sector[i] = i * 7 + 1;
    }
    g_assert(pwrite(fd, sector, 512, 512) == 512);
    close(fd);
    args = g_strdup_printf(MACHINE_ARGS
                           " -drive if=sd,index=1,format=raw,file=%s", img);
    qts = qtest_init(args);

    g_assert_cmphex(qtest_readl(qts, SDHCI1_BASE + SDHC_PRNSTS) &
                    SDHC_CARD_PRESENT, ==, SDHC_CARD_PRESENT);
    /* the eMMC slot stays empty */
    g_assert_cmphex(qtest_readl(qts, SDHCI0_BASE + SDHC_PRNSTS) &
                    SDHC_CARD_PRESENT, ==, 0);
    /* pads to the controller (PHY_CTRL_1 IOMUX_ENABLE 0), as TI's drivers */
    qtest_writel(qts, SDHCI1_PHY_BASE + PHY_CTRL1, 0);
    qtest_writeb(qts, SDHCI1_BASE + SDHC_PWRCON, 0x0f);  /* 3.3 V, on */
    qtest_writew(qts, SDHCI1_BASE + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI1_BASE + SDHC_CLKCON, 0x0007);
    qtest_writel(qts, SDHCI1_BASE + SDHC_NORINTSTSEN, 0xffffffff);

    sdhci_cmd(qts, SDHCI1_BASE, 0, 0, 0);                   /* GO_IDLE */
    r = sdhci_cmd(qts, SDHCI1_BASE, 8, 0x1aa, CMD_R1);      /* IF_COND */
    g_assert_cmphex(r & 0xfff, ==, 0x1aa);
    /* ACMD41 with HCS, S18R and 3.2-3.4 V until the card is powered up */
    for (int i = 0; i < 10; i++) {
        sdhci_cmd(qts, SDHCI1_BASE, 55, 0, CMD_R1);
        r = sdhci_cmd(qts, SDHCI1_BASE, 41, 0x41300000, CMD_R48);
        if (r & 0x80000000) {
            break;
        }
        qtest_clock_step(qts, 100 * 1000 * 1000);
    }
    g_assert_cmphex(r & 0x80000000, ==, 0x80000000);
    g_assert_cmphex(r & SD_OCR_S18A, ==, 0);
    sdhci_cmd(qts, SDHCI1_BASE, 2, 0, CMD_R136);            /* ALL_SEND_CID */
    rca = sdhci_cmd(qts, SDHCI1_BASE, 3, 0, CMD_R48) & 0xffff0000;
    g_assert_cmphex(rca, !=, 0);
    sdhci_cmd(qts, SDHCI1_BASE, 7, rca, CMD_R1);            /* SELECT */

    qtest_writew(qts, SDHCI1_BASE + SDHC_BLKSIZE, 512);
    qtest_writew(qts, SDHCI1_BASE + SDHC_BLKSIZE + 2, 1);
    /* 1 MiB is a standard-capacity card: byte address */
    sdhci_cmd(qts, SDHCI1_BASE, 17, 512, CMD_R1_DATA);      /* READ_SINGLE */
    for (int i = 0; i < 100 &&
         !(qtest_readw(qts, SDHCI1_BASE + SDHC_NORINTSTS) & SDHC_NIS_RBUFRDY);
         i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readw(qts, SDHCI1_BASE + SDHC_NORINTSTS) &
                    SDHC_NIS_RBUFRDY, ==, SDHC_NIS_RBUFRDY);
    for (int i = 0; i < 512; i += 4) {
        uint32_t w = qtest_readl(qts, SDHCI1_BASE + SDHC_BDATA);

        g_assert_cmphex(w, ==, (uint32_t)ldl_le_p(&sector[i]));
    }
    qtest_quit(qts);
    unlink(img);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-evm/cpus-mpidr", test_cpus_mpidr);
    qtest_add_func("/j784s4-evm/a72-features", test_a72_features);
    qtest_add_func("/j784s4-evm/gic", test_gic);
    qtest_add_func("/j784s4-evm/uart8-idle", test_uart8_idle);
    qtest_add_func("/j784s4-evm/jtagid", test_jtagid);
    qtest_add_func("/j784s4-evm/padconf-rw", test_padconf_rw);
    qtest_add_func("/j784s4-evm/ctrlmmr-enet", test_ctrlmmr_enet);
    qtest_add_func("/j784s4-evm/sram-rw", test_sram_rw);
    qtest_add_func("/j784s4-evm/sec-mgr-gp", test_sec_mgr_gp);
    qtest_add_func("/j784s4-evm/ddr-two-banks", test_ddr_two_banks);
    qtest_add_func("/j784s4-evm/gic-its", test_gic_its);
    qtest_add_func("/j784s4-evm/gic500-redist-reset",
                   test_gic500_redist_reset);
    qtest_add_func("/j784s4-evm/gic-translater-wide-devid",
                   test_gic_translater_wide_devid);
    qtest_add_func("/j784s4-evm/gic500-lpi-track", test_gic500_lpi_track);
    qtest_add_func("/j784s4-evm/ddr-layout", test_ddr_layout);
    qtest_add_func("/j784s4-evm/ddr-layout-invalid", test_ddr_layout_invalid);
    qtest_add_func("/j784s4-evm/psram", test_psram);
    qtest_add_func("/j784s4-evm/navss-msram", test_navss_msram);
    qtest_add_func("/j784s4-evm/unimplemented-reads-zero",
                   test_unimplemented_reads_zero);
    qtest_add_func("/j784s4-evm/sec-proxy-direction",
                   test_sec_proxy_direction);
    qtest_add_func("/j784s4-evm/sec-proxy/mmrs", test_sec_proxy_mmrs);
    qtest_add_func("/j784s4-evm/sec-proxy/threads", test_sec_proxy_threads);
    qtest_add_func("/j784s4-evm/i2c/revnb", test_i2c_revnb);
    qtest_add_func("/j784s4-evm/tisci-version", test_tisci_version);
    qtest_add_func("/j784s4-evm/tisci-fw-caps", test_tisci_fw_caps);
    qtest_add_func("/j784s4-evm/tisci-zero-ack-unimp",
                   test_tisci_zero_ack_unimp);
    qtest_add_func("/j784s4-evm/sdhci0-host", test_sdhci0_host);
    qtest_add_func("/j784s4-evm/sdhci0-emmc", test_sdhci0_emmc);
    qtest_add_func("/j784s4-evm/sdhci0-emmc-boot-config",
                   test_sdhci0_emmc_boot_config);
    qtest_add_func("/j784s4-evm/sdhci1-host", test_sdhci1_host);
    qtest_add_func("/j784s4-evm/sdhci1-sd", test_sdhci1_sd);

    return g_test_run();
}
