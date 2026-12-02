/*
 * QTest: the J784S4 CBASS_HC2_0 register sheet (workbook module
 * 17_CBASS_HC2_0): its null-error logger (CBASS_HC2_ERR), its ISCs
 * (CBASS_HC2_ISC, all 15 endpoints) and the target firewall the appendix
 * leaves out (2551, IVUSR_DUAL_MAIN_0_V1_S, in CBASS_HC2_FW).
 *
 * TI's text: TRM SPRUJ52E 3.2.5 (null errors: one captured until
 * cleared by software), 3.2.3.1 and Figure 3-3 (ISC fields), 3.2.4.2.1
 * (firewall regions); the register workbook 20250808 sheet
 * 17_CBASS_HC2_0 (offsets, resets and access types of CBASS_HC2_ERR,
 * CBASS_HC2_ISC and CBASS_HC2_FW); the appendix 20250628 ISC and Priv-ID
 * sheet (the HC2 initiators' default Priv-IDs).
 *
 * - err: PID 66000902h, DESTINATION_ID (7:0 R/W) into HEADER0 DEST_ID
 *   with TYPE_F 7 and HEADER1 CODE 0 at an eMMC0 (MMCSD0) SDMA null
 *   error, DATA0-3, one error held until ENABLED_STAT is written 1 (a
 *   second one only counted), the log kept after the clear, log
 *   registers read-only, RAW_STAT W1TS, ENABLE_SET/CLR, EOI 15:0 R/W,
 *   the interrupt from RAW_STAT AND enable; reset;
 * - isc: every register of the 15 HC2 ISC endpoints at its reset,
 *   every CONTROL and DEF_CONTROL's R/W and fixed fields, back at reset;
 * - fw2551: the 24 regions of firewall 2551 at the workbook's resets
 *   (region 0 0x59_00000000..0x258_FFFFFFFF, region 1
 *   0x2970000..0x2971FFF), the field masks, LOCK freezing a region,
 *   back at reset;
 * - fw2551-enforce: 2551 guarding V1's ranges (its region resets): a
 *   TIFS-only region blocks Priv-ID 1, logged by CBASS_HC2_0's _GLB;
 * - usb0-isc-rd, usb0-isc-wr: the xHC of USB0 (Route IDs 304 MSTR0 and
 *   305 MSTW0, appendix 008; ISCs 0x4589A000 / 0x4589A400, default
 *   Priv-ID 155, appendix 003) fetching a command TRB from a hole and
 *   posting an event into a hole: captured by CBASS_HC2_ERR with its
 *   interrupt, not by MAIN_CBASS0_ERR, with the ISC's Priv-ID (the
 *   default region, then a numbered region over the hole's page with
 *   another Priv-ID, SEC and NOPRIV);
 * - usb0-isc-fw: MCU MSRAM's firewall (1050) allowing only Priv-ID 0x55:
 *   the xHC's event write passes once MSTW0's default region gives 0x55
 *   and is blocked (logged by the MCU _GLB logger) with the reset 155.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

/* CBASS_HC2_ERR (sheet 17_CBASS_HC2_0, region CBASS_HC2_ERR) */
#define HC2_ERR         0x02a83000ULL
#define MAIN_ERR        0x00b00000ULL
#define PID             0x00
#define DEST_ID         0x04
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define DATA3           0x38
#define RAW             0x50
#define ENABLED         0x54
#define ENABLE_SET      0x58
#define ENABLE_CLR      0x5c
#define EOI             0x60
#define D2_WRITE        (1u << 13)
#define D2_PRIV         (1u << 9)

#define HOLE_A          0x800ULL
#define HOLE_B          0x900ULL

/* ISC register words of a region (TRM Figure 3-3; workbook _ISC) */
#define CTL     0x00
#define START_L 0x10
#define START_H 0x14
#define END_L   0x18
#define END_H   0x1c

/* firewall registers: 0x45000000 + 0x400 x ID, region at +0x20 */
#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define FWREG(id, r, w) (FW(id) + (r) * 0x20 + (w) * 4)
#define FW_V1           2551

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/* main_sdhci0 (eMMC, MMCSD0), SDHCI spec 3.00 registers */
#define SDHCI0          0x04f80000ULL
#define SDHC_SYSAD      0x00
#define SDHC_BLKSIZE    0x04
#define SDHC_ARGUMENT   0x08
#define SDHC_TRNMOD     0x0c
#define SDHC_PWRCON     0x29
#define SDHC_CLKCON     0x2c
#define SDHC_NORINTSTS  0x30
#define SDHC_NORINTSTSEN 0x34
#define NIS_CMDCMP      0x0001
#define NIS_ERR         0x8000
#define CMD_R136        0x09
#define CMD_R48         0x02
#define CMD_R1          0x1a
#define CMD_R1_DATA     0x3a
#define TRNS_DMA        0x0001
#define TRNS_READ       0x0010
/* the EVM's eMMC image: two 4 MiB boot partitions, then the user area */
#define EMMC_BOOT_SIZE  (4 * 1024 * 1024)
#define EMMC_USER       (2 * EMMC_BOOT_SIZE)
#define EMMC_SIZE       (EMMC_USER + 1024 * 1024)

static void sd_cmd(QTestState *qts, unsigned idx, uint32_t arg,
                   unsigned flags, unsigned trnmod)
{
    qtest_writel(qts, SDHCI0 + SDHC_ARGUMENT, arg);
    qtest_writel(qts, SDHCI0 + SDHC_TRNMOD,
                 ((idx << 8 | flags) << 16) | trnmod);
    g_assert_cmphex(qtest_readw(qts, SDHCI0 + SDHC_NORINTSTS) &
                    (NIS_CMDCMP | NIS_ERR), ==, NIS_CMDCMP);
    qtest_writew(qts, SDHCI0 + SDHC_NORINTSTS, NIS_CMDCMP);
}

/* An eMMC with 0xA5 in user-area block 0, selected; @img: its file */
static QTestState *emmc_start(char **img)
{
    g_autofree uint8_t *blk = g_malloc(512);
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("cbass-hc2-emmc-XXXXXX.img", img, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_assert(ftruncate(fd, EMMC_SIZE) == 0);
    memset(blk, 0xa5, 512);
    g_assert(pwrite(fd, blk, 512, EMMC_USER) == 512);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS " -drive if=sd,index=0,format=raw,file=%s",
                      *img);
    qtest_writeb(qts, SDHCI0 + SDHC_PWRCON, 0x0b);      /* 1.8 V, on */
    qtest_writew(qts, SDHCI0 + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI0 + SDHC_CLKCON, 0x0007);
    qtest_writel(qts, SDHCI0 + SDHC_NORINTSTSEN, 0xffffffff);
    sd_cmd(qts, 0, 0, 0, 0);                            /* GO_IDLE */
    sd_cmd(qts, 1, 0, CMD_R48, 0);
    sd_cmd(qts, 1, 0x40000080, CMD_R48, 0);
    sd_cmd(qts, 2, 0, CMD_R136, 0);
    sd_cmd(qts, 3, 0x00010000, CMD_R1, 0);              /* SET_RCA 1 */
    sd_cmd(qts, 7, 0x00010000, CMD_R1, 0);              /* SELECT */
    return qts;
}

/* CMD17 by SDMA: block 0 written by the eMMC's DMA (EMMCSS_WR) to @dst */
static void emmc_read_to(QTestState *qts, uint64_t dst)
{
    qtest_writel(qts, SDHCI0 + SDHC_SYSAD, dst);
    qtest_writew(qts, SDHCI0 + SDHC_BLKSIZE, 512);
    qtest_writew(qts, SDHCI0 + SDHC_BLKSIZE + 2, 1);
    sd_cmd(qts, 17, 0, CMD_R1_DATA, TRNS_DMA | TRNS_READ);
}

static void test_err(void)
{
    static const uint32_t logs[] = {
        HEADER0, HEADER1, DATA0, DATA1, DATA2, DATA3,
    };
    g_autofree char *img = NULL;
    QTestState *qts = emmc_start(&img);
    uint32_t d3;
    uint64_t held;

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-hc2-0-err",
                                  "sysbus-irq");

    /* resets (sheet): PID 66000902h, everything else 0 */
    g_assert_cmphex(rd(qts, HC2_ERR + PID), ==, 0x66000902);
    for (int i = 0; i < ARRAY_SIZE(logs); i++) {
        g_assert_cmphex(rd(qts, HC2_ERR + logs[i]), ==, 0);
    }
    g_assert_cmphex(rd(qts, HC2_ERR + DEST_ID), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + ENABLED), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + ENABLE_SET), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + EOI), ==, 0);

    /* PID read-only; DESTINATION_ID 7:0 R/W; EOI 15:0 R/W */
    qtest_writel(qts, HC2_ERR + PID, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + PID), ==, 0x66000902);
    qtest_writel(qts, HC2_ERR + DEST_ID, 0xffffff5a);
    g_assert_cmphex(rd(qts, HC2_ERR + DEST_ID), ==, 0x5a);
    qtest_writel(qts, HC2_ERR + EOI, 0xabcd1234);
    g_assert_cmphex(rd(qts, HC2_ERR + EOI), ==, 0x1234);
    g_assert_false(qtest_get_irq(qts, 0));

    /* an eMMC0 write into a hole: captured here, with the interrupt */
    qtest_writel(qts, HC2_ERR + ENABLE_SET, 1);
    emmc_read_to(qts, HOLE_A);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + ENABLED), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + HEADER0), ==, 7u << 24 | 0x5a);
    g_assert_cmphex(rd(qts, HC2_ERR + HEADER1), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_A);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA1), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA2), ==,
                    256u << 16 | D2_WRITE | D2_PRIV | 128);
    d3 = rd(qts, HC2_ERR + DATA3);
    g_assert_cmphex(d3, !=, 0);
    g_assert_cmphex(d3 & ~0x3ffu, ==, 0);

    /* the log registers are read-only */
    for (int i = 0; i < ARRAY_SIZE(logs); i++) {
        qtest_writel(qts, HC2_ERR + logs[i], 0xffffffff);
    }
    g_assert_cmphex(rd(qts, HC2_ERR + HEADER0), ==, 7u << 24 | 0x5a);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_A);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA3), ==, d3);

    /* one error held: a second is counted, not logged */
    held = qom_u64(qts, "/machine/soc/cbass-hc2-0-err", "held-count");
    emmc_read_to(qts, HOLE_B);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/cbass-hc2-0-err",
                             "held-count"), >, held);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_A);

    /* ENABLE_CLR masks the line, ENABLE_SET brings it back */
    qtest_writel(qts, HC2_ERR + ENABLE_CLR, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + ENABLE_CLR), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + ENABLED), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, HC2_ERR + ENABLE_SET, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* ENABLED_STAT W1TC clears: line low, log kept, capture rearmed */
    qtest_writel(qts, HC2_ERR + ENABLED, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_A);
    qtest_writel(qts, HC2_ERR + DEST_ID, 0x21);
    emmc_read_to(qts, HOLE_B);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_B);
    g_assert_cmphex(rd(qts, HC2_ERR + HEADER0), ==, 7u << 24 | 0x21);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, HC2_ERR + ENABLED, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    /* RAW_STAT W1TS: a software-set interrupt, the log untouched */
    qtest_writel(qts, HC2_ERR + RAW, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_B);
    qtest_writel(qts, HC2_ERR + RAW, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);

    /* a system reset: back to the sheet's resets */
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, HC2_ERR + PID), ==, 0x66000902);
    g_assert_cmphex(rd(qts, HC2_ERR + DEST_ID), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(logs); i++) {
        g_assert_cmphex(rd(qts, HC2_ERR + logs[i]), ==, 0);
    }
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + ENABLE_SET), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + EOI), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
    unlink(img);
}

/*
 * The HC2 ISC endpoints: base, numbered regions (DEF_CONTROL follows
 * them), default Priv-ID (CONTROL's PRIV_ID reset). 10 x 41 + 4 x 6 + 21
 * = 455 registers.
 */
static const struct {
    uint64_t base;
    uint32_t regions;
    uint8_t privid;
} hc2_isc[] = {
    { 0x45898400, 8, 0xb3 },    /* PCIe0 PCIE_MST_RD */
    { 0x45898c00, 8, 0xb3 },    /* PCIe0 PCIE_MST_WR */
    { 0x45899400, 8, 0xb5 },    /* PCIe1 PCIE_MST_RD */
    { 0x45899c00, 8, 0xb5 },    /* PCIe1 PCIE_MST_WR */
    { 0x4589a000, 8, 0x9b },    /* USB0 MSTR0 */
    { 0x4589a400, 8, 0x9b },    /* USB0 MSTW0 */
    { 0x4589ac00, 1, 0x80 },    /* UFS0 UFSHCI_VBM_MST_RD */
    { 0x4589b000, 1, 0x80 },    /* UFS0 UFSHCI_VBM_MST_WR */
    { 0x4589b400, 1, 0x80 },    /* MMCSD0 EMMCSS_WR */
    { 0x4589b800, 1, 0x80 },    /* MMCSD0 EMMCSS_RD */
    { 0x4589bc00, 4, 0x98 },    /* SA2_UL0 CTXCACH_EXT_DMA */
    { 0x4589cc00, 8, 0xb7 },    /* PCIe2 PCIE_MST_RD */
    { 0x4589d400, 8, 0xb9 },    /* PCIe3 PCIE_MST_WR */
    { 0x4589d800, 8, 0xb7 },    /* PCIe2 PCIE_MST_WR */
    { 0x4589dc00, 8, 0xb9 },    /* PCIe3 PCIE_MST_RD */
};

static unsigned isc_check_resets(QTestState *qts)
{
    unsigned n = 0;

    for (int i = 0; i < ARRAY_SIZE(hc2_isc); i++) {
        uint64_t b = hc2_isc[i].base;
        uint32_t p = (uint32_t)hc2_isc[i].privid << 8;

        for (uint32_t r = 0; r < hc2_isc[i].regions; r++) {
            uint64_t a = b + r * 0x20;

            g_assert_cmphex(rd(qts, a + CTL), ==, p);
            g_assert_cmphex(rd(qts, a + START_L), ==, 0);
            g_assert_cmphex(rd(qts, a + START_H), ==, 0);
            g_assert_cmphex(rd(qts, a + END_L), ==, 0xfff);
            g_assert_cmphex(rd(qts, a + END_H), ==, 0);
            n += 5;
        }
        g_assert_cmphex(rd(qts, b + hc2_isc[i].regions * 0x20), ==,
                        p | 0x4a);
        n++;
    }
    return n;
}

static void test_isc(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmpuint(isc_check_resets(qts), ==, 455);

    for (int i = 0; i < ARRAY_SIZE(hc2_isc); i++) {
        uint64_t b = hc2_isc[i].base;
        uint64_t def = b + hc2_isc[i].regions * 0x20;
        uint64_t last = def - 0x20;

        /* CONTROL: NOPRIV, PRIV, PASS, NONSEC, SEC, PRIV_ID, CH_MODE, ENABLE */
        qtest_writel(qts, last + CTL, 0xffffffef);
        g_assert_cmphex(rd(qts, last + CTL), ==, 0x0f3fff2f);
        qtest_writel(qts, last + START_L, 0xfedcb987);
        g_assert_cmphex(rd(qts, last + START_L), ==, 0xfedcb987);
        qtest_writel(qts, last + START_H, 0xffffffff);
        g_assert_cmphex(rd(qts, last + START_H), ==, 0xffff);
        qtest_writel(qts, last + END_L, 0x12345000);
        g_assert_cmphex(rd(qts, last + END_L), ==, 0x12345fff);
        qtest_writel(qts, last + END_H, 0xffffffff);
        g_assert_cmphex(rd(qts, last + END_H), ==, 0xffff);
        /* DEF_CONTROL: DEF 1, CH_MODE 0 and ENABLE Ah fixed */
        qtest_writel(qts, def, 0xffffffef);
        g_assert_cmphex(rd(qts, def), ==, 0x0f3fff4a);
        qtest_writel(qts, def, 0);
        g_assert_cmphex(rd(qts, def), ==, 0x4a);
    }

    /* LOCK (R/W1TS) on a USB0 region: frozen, the region next to it not */
    qtest_writel(qts, 0x4589a000 + CTL, 0x00009b1a);
    qtest_writel(qts, 0x4589a000 + CTL, 0);
    qtest_writel(qts, 0x4589a000 + START_L, 0x1000);
    g_assert_cmphex(rd(qts, 0x4589a000 + CTL), ==, 0x00009b1a);
    g_assert_cmphex(rd(qts, 0x4589a000 + START_L), ==, 0);
    qtest_writel(qts, 0x4589a000 + 0x20 + START_L, 0x1000);
    g_assert_cmphex(rd(qts, 0x4589a000 + 0x20 + START_L), ==, 0x1000);

    qtest_system_reset(qts);
    g_assert_cmpuint(isc_check_resets(qts), ==, 455);
    qtest_quit(qts);
}

/* firewall 2551's region-address resets: START_L/H, END_L/H */
static void fw2551_resets(uint32_t r, uint32_t w[4])
{
    w[0] = 0;
    w[1] = 0;
    w[2] = 0xfff;
    w[3] = 0;
    if (r == 0) {           /* 0x59_00000000 .. 0x258_FFFFFFFF */
        w[1] = 0x59;
        w[2] = 0xffffffff;
        w[3] = 0x258;
    } else if (r == 1) {    /* 0x2970000 .. 0x2971FFF */
        w[0] = 0x02970000;
        w[2] = 0x02971fff;
    }
}

static unsigned fw2551_check_resets(QTestState *qts)
{
    unsigned n = 0;

    for (uint32_t r = 0; r < 24; r++) {
        uint32_t w[4];

        fw2551_resets(r, w);
        for (int k = 0; k < 4; k++) {   /* CONTROL, PERMISSION_0-2 */
            g_assert_cmphex(rd(qts, FWREG(FW_V1, r, k)), ==, 0);
        }
        for (int k = 0; k < 4; k++) {
            g_assert_cmphex(rd(qts, FWREG(FW_V1, r, 4 + k)), ==, w[k]);
        }
        n += 8;
    }
    return n;
}

/* HW-VERIFY(bus): firewall 2551 (IVUSR_DUAL_MAIN_0_V1_S, VUSR_DUAL0's second port) exists with 24 regions and three Priv-ID slots and guards the ranges of its region-0/1 resets (0x59_00000000..0x258_FFFFFFFF, 0x2970000..0x2971FFF), as the model does for the other workbook-only firewalls (WORKBOOK_COVER in scripts/ti-dmsc-gen-fwl.py) and as region 0 of every appendix firewall resets to its slave's range (2550: V0 at 0x2960000 and 0x58_00000000); TI: workbook 17_CBASS_HC2_0 CBASS_HC2_FW IVUSR_DUAL_MAIN_0_V1_S registers; appendix 005-target-firewalls VUSR_DUAL0 (2550 only); TRM 2.1 memory map (no V1 port: 0x2970000 and 0x59_00000000 are holes); check: on the EVM from U-Boot md.l 0x4527DC14 1 and 0x4527DC30 1 (through TIFS's view, or TISCI FWL_GET of 2551 region 0/1): 0x59 and 0x02970000 show the firewall is there; then as TIFS enable region 1 with one Priv-ID slot for TIFS only (TISCI FWL_SET 2551 region 1, control 0x20a, permission 0xcaffff), md.l 0x02970000 1 from the A72 and read CBASS_HC2_0_GLB HEADER0/HEADER1 (0x45B22824/0x45B22828): firewall ID 2551 and code 3 show V1's range is guarded */
static void test_fw2551(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmpuint(fw2551_check_resets(qts), ==, 192);

    /* field masks: CONTROL 9,8,4,3:0; PERMISSION 23:0; 4 KB addresses */
    qtest_writel(qts, FWREG(FW_V1, 5, 0), 0xffffffef);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 5, 0)), ==, 0x30f);
    for (int k = 1; k <= 3; k++) {
        qtest_writel(qts, FWREG(FW_V1, 5, k), 0xffffffff);
        g_assert_cmphex(rd(qts, FWREG(FW_V1, 5, k)), ==, 0xffffff);
    }
    qtest_writel(qts, FWREG(FW_V1, 5, 4), 0x12345678);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 5, 4)), ==, 0x12345000);
    qtest_writel(qts, FWREG(FW_V1, 5, 5), 0xffffffff);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 5, 5)), ==, 0xffff);
    qtest_writel(qts, FWREG(FW_V1, 5, 6), 0x87654000);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 5, 6)), ==, 0x87654fff);
    qtest_writel(qts, FWREG(FW_V1, 5, 7), 0xffffffff);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 5, 7)), ==, 0xffff);

    /* LOCK: region 6's registers frozen until reset, region 7 not */
    qtest_writel(qts, FWREG(FW_V1, 6, 1), 0x01ff00);
    qtest_writel(qts, FWREG(FW_V1, 6, 0), 0x1a);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 6, 0)), ==, 0x1a);
    qtest_writel(qts, FWREG(FW_V1, 6, 0), 0);
    qtest_writel(qts, FWREG(FW_V1, 6, 1), 0);
    qtest_writel(qts, FWREG(FW_V1, 6, 4), 0x1000);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 6, 0)), ==, 0x1a);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 6, 1)), ==, 0x01ff00);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 6, 4)), ==, 0);
    qtest_writel(qts, FWREG(FW_V1, 7, 4), 0x1000);
    g_assert_cmphex(rd(qts, FWREG(FW_V1, 7, 4)), ==, 0x1000);

    /* the neighbours keep their own: 2550 region 1, 2552 region 0 */
    g_assert_cmphex(rd(qts, FWREG(2550, 1, 4)), ==, 0x02960000);
    g_assert_cmphex(rd(qts, FWREG(2552, 0, 4)), ==, 0x05060000);

    qtest_system_reset(qts);
    g_assert_cmpuint(fw2551_check_resets(qts), ==, 192);
    qtest_quit(qts);
}

#define GLB_HC2         0x45b22800ULL   /* CBASS_HC2_0_GLB */

static void fw_who(QTestState *qts, int privid, bool secure)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", false);
}

/*
 * fw2551-enforce: 2551's regions guard V1's two ranges (its region-0/1
 * resets, as 2550's guard V0's): disabled (reset), every Priv-ID passes;
 * a region enabled for TIFS alone (Priv-ID 202, one slot) passes TIFS and
 * blocks an A72 non-secure access (Priv-ID 1), logged by CBASS_HC2_0's
 * _GLB (HEADER0 TYPE 1 and the firewall ID, HEADER1 code 3: no Priv-ID
 * slot, DATA0 the address); disabled again, it passes. TRM 3.2.4.2.1.
 */
static void test_fw2551_enforce(void)
{
    static const struct {
        int rg;
        uint64_t addr;
    } c[] = {
        { 1, 0x02970000ULL },
        { 1, 0x02971ffcULL },
        { 0, 0x5900000000ULL },
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        uint64_t n = qom_u64(qts, "/machine/soc/fwl", "blocked");
        uint32_t h0;

        /* reset: the region disabled, everyone passes */
        fw_who(qts, 1, false);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, n);
        /* one slot, TIFS alone: CONTROL BACKGROUND | ENABLE Ah */
        fw_who(qts, 202, true);
        qtest_writel(qts, FWREG(FW_V1, c[i].rg, 1), 202u << 16 | 0xffff);
        qtest_writel(qts, FWREG(FW_V1, c[i].rg, 0), 0x20a);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, n);
        fw_who(qts, 1, false);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                         n + 1);
        fw_who(qts, 202, true);
        h0 = qtest_readl(qts, GLB_HC2 + HEADER0);
        g_assert_cmphex(h0 >> 24, ==, 1);
        g_assert_cmpuint((h0 >> 8) & 0xffff, ==, FW_V1);
        g_assert_cmphex(qtest_readl(qts, GLB_HC2 + HEADER1), ==, 3u << 16);
        g_assert_cmphex(qtest_readl(qts, GLB_HC2 + DATA0), ==,
                        (uint32_t)c[i].addr);
        qtest_readl(qts, GLB_HC2 + DATA3);      /* releases the logger */
        /* disabled again: passes */
        qtest_writel(qts, FWREG(FW_V1, c[i].rg, 0), 0);
        fw_who(qts, 1, false);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                         n + 1);
        fw_who(qts, 202, true);
    }
    qtest_quit(qts);
}

/*
 * USB0's xHC (j784s4-usb-test's layout: the controller at 0x06000000,
 * the xHC at +0x10000, DBOFF 3000h, RTSOFF 2000h)
 */
#define USB0            0x06000000ULL
#define USBSS0_W1       0x04104004ULL
#define OTGCMD          (USB0 + 0x10)
#define USBCMD          (USB0 + 0x10080)
#define USBSTS          (USB0 + 0x10084)
#define CRCR_LO         (USB0 + 0x10098)
#define CRCR_HI         (USB0 + 0x1009c)
#define CONFIG          (USB0 + 0x100b8)
#define XHCI_DB0        (USB0 + 0x13000)
#define ERSTSZ0         (USB0 + 0x12028)
#define ERSTBA0_LO      (USB0 + 0x12030)
#define ERSTBA0_HI      (USB0 + 0x12034)
#define ERDP0_LO        (USB0 + 0x12038)
#define ERDP0_HI        (USB0 + 0x1203c)
#define TRB_C           1u
#define TRB_NOOP_CMD    (23u << 10)
#define TRB_EV_CMD_DONE 33
#define DDR             0x80000000ULL
#define ISC_USB0_R      0x4589a000ULL   /* 8 regions + DEF, Priv-ID 0x9B */
#define ISC_USB0_W      0x4589a400ULL
#define ISC_DEF         (8 * 0x20)
#define D2_READ         (1u << 12)
#define D2_SECURE       (1u << 8)
/* firewall 1050 (MCU_MSRAM_1MB0), the MCU _GLB logger */
#define GLB_MCU         0x45b06000ULL
#define MSRAM_BUF       0x41c10000ULL

/*
 * Host mode on as TI's Linux does it (cdns3-ti, drd.c), then the xHC
 * with its command ring at @cmd and one event ring segment of 16 TRBs
 * at @ring (ERST in DDR), running
 */
static QTestState *usb0_start(uint64_t cmd, uint64_t ring)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t erst = DDR + 0x100000;
    uint32_t w1 = rd(qts, USBSS0_W1) & ~1u;

    qtest_writel(qts, USBSS0_W1, w1);
    w1 = (w1 & ~0x00060000u) | 0x200;
    qtest_writel(qts, USBSS0_W1, w1);
    qtest_writel(qts, USBSS0_W1, w1 | 1);
    qtest_writel(qts, OTGCMD, 0x2 | 0x8);   /* HOST_BUS_REQ, OTG_DIS */

    qtest_writel(qts, CONFIG, 64);
    qtest_writel(qts, CRCR_LO, (uint32_t)cmd | 1);      /* RCS 1 */
    qtest_writel(qts, CRCR_HI, cmd >> 32);
    qtest_writel(qts, erst, (uint32_t)ring);
    qtest_writel(qts, erst + 4, ring >> 32);
    qtest_writel(qts, erst + 8, 16);
    qtest_writel(qts, erst + 12, 0);
    qtest_writel(qts, ERSTSZ0, 1);
    qtest_writel(qts, ERDP0_HI, ring >> 32);
    qtest_writel(qts, ERDP0_LO, (uint32_t)ring);
    qtest_writel(qts, ERSTBA0_LO, (uint32_t)erst);
    qtest_writel(qts, ERSTBA0_HI, erst >> 32);
    qtest_writel(qts, USBCMD, 0x1);                     /* R/S */
    g_assert_cmphex(rd(qts, USBSTS) & 1, ==, 0);        /* HCH */
    return qts;
}

/* a No-Op command TRB (cycle 1) at @a */
static void usb0_noop(QTestState *qts, uint64_t a)
{
    qtest_writel(qts, a, 0);
    qtest_writel(qts, a + 4, 0);
    qtest_writel(qts, a + 8, 0);
    qtest_writel(qts, a + 12, TRB_NOOP_CMD | TRB_C);
}

/* HW-VERIFY(bus): the USB0 xHC's DMA reads of its rings and contexts leave on MSTR0 (Route ID 304) and its event and context writes on MSTW0 (305), each through its own ISC in CBASS_HC2_0, whose null-error logger (0x02A83000) captures a decode error of either; TI: the appendix Route ID sheet (008) gives MSTR0 304 and MSTW0 305 and the ISC sheet (003) their ISCs 0x4589A000/0x4589A400 in CBASS_HC2_0 (default Priv-ID 155), TRM SPRUJ52E 3.2.5 does not say which CBASS on the path decodes, and nothing says which port the xHC's descriptor fetches use; check: on the EVM, U-Boot with USB0 in host mode (usb start), from TIFS-privileged JTAG point CRCR (0x06010098) at the hole 0x800 with RCS 1 and write 0 to doorbell 0 (0x06013000), then read 0x02A83050 (1 if the model is right), 0x00B00050 (0) and 0x02A83034 (0x01301000 | PRIV bit 9 | 0x9B expected) */
static void test_usb0_isc_rd(void)
{
    QTestState *qts = usb0_start(HOLE_A, DDR + 0x101000);

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-hc2-0-err",
                                  "sysbus-irq");
    qtest_writel(qts, HC2_ERR + ENABLE_SET, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    /* the command TRB fetch from the hole: MSTR0, default region 0x9B */
    qtest_writel(qts, XHCI_DB0, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_A);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA2), ==,
                    304u << 16 | D2_READ | D2_PRIV | 0x9b);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
    qtest_quit(qts);
}

static void test_usb0_isc_wr(void)
{
    uint64_t cmd = DDR + 0x103000;
    QTestState *qts = usb0_start(cmd, HOLE_B);

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-hc2-0-err",
                                  "sysbus-irq");
    qtest_writel(qts, HC2_ERR + ENABLE_SET, 1);
    /*
     * MSTW0 region 0 over page 0 (the hole's): Priv-ID 0x61, SEC Ah,
     * NOPRIV bit 0, ENABLE Ah; the default region keeps 0x9B
     */
    qtest_writel(qts, ISC_USB0_W + START_L, 0);
    qtest_writel(qts, ISC_USB0_W + END_L, 0);
    qtest_writel(qts, ISC_USB0_W + CTL, 0x040a610a);
    g_assert_cmphex(rd(qts, ISC_USB0_W + END_L), ==, 0xfff);

    /* the No-Op's completion event written to the hole: MSTW0 */
    usb0_noop(qts, cmd);
    qtest_writel(qts, XHCI_DB0, 0);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_B);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA2), ==,
                    305u << 16 | D2_WRITE | D2_SECURE | 0x61);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
    qtest_quit(qts);
}

static void test_usb0_isc_fw(void)
{
    uint64_t cmd = DDR + 0x103000;
    QTestState *qts;
    uint64_t blocked;
    uint32_t ev;

    qts = usb0_start(cmd, MSRAM_BUF);
    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);

    /* MSTW0's default region gives Priv-ID 0x55: the event lands */
    qtest_writel(qts, ISC_USB0_W + ISC_DEF, 0x5500);
    g_assert_cmphex(rd(qts, ISC_USB0_W + ISC_DEF), ==, 0x554a);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    usb0_noop(qts, cmd);
    qtest_writel(qts, XHCI_DB0, 0);
    ev = rd(qts, MSRAM_BUF + 12);
    g_assert_cmphex(ev & TRB_C, ==, TRB_C);
    g_assert_cmpint((ev >> 10) & 0x3f, ==, TRB_EV_CMD_DONE);
    g_assert_cmphex(rd(qts, MSRAM_BUF), ==, (uint32_t)cmd);
    g_assert_cmphex(rd(qts, MSRAM_BUF + 8) >> 24, ==, 1);   /* success */
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);

    /* back to the reset Priv-ID 155: no slot, code 3 */
    qtest_writel(qts, ISC_USB0_W + ISC_DEF, 0x9b00);
    usb0_noop(qts, cmd + 16);
    qtest_writel(qts, XHCI_DB0, 0);
    g_assert_cmphex(rd(qts, MSRAM_BUF + 16 + 12), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    305u << 16 | D2_WRITE | D2_PRIV | 0x9b);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-hc2/err", test_err);
    qtest_add_func("/j784s4-cbass-hc2/isc", test_isc);
    qtest_add_func("/j784s4-cbass-hc2/fw2551", test_fw2551);
    qtest_add_func("/j784s4-cbass-hc2/fw2551-enforce", test_fw2551_enforce);
    qtest_add_func("/j784s4-cbass-hc2/usb0-isc-rd", test_usb0_isc_rd);
    qtest_add_func("/j784s4-cbass-hc2/usb0-isc-wr", test_usb0_isc_wr);
    qtest_add_func("/j784s4-cbass-hc2/usb0-isc-fw", test_usb0_isc_fw);
    return g_test_run();
}
