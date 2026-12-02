/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: the J784S4 CBASS initiator-side security controls (_ISC), the
 * null-error capture by a master's own CBASS (_ERR) and the QoS maps
 * (_QOS) of CBASS_AC_NONSAFE0, CBASS_HC2_0 and the PULSAR1 CBASSes.
 *
 * TI's text: TRM SPRUJ52E 3.2.3.1 and Figure 3-3 (ISC fields: PRIV_ID,
 * PASS, SEC, NONSEC, PRIV, NOPRIV, CH_MODE, LOCK, ENABLE, DEF), 3.2.5
 * (null errors), 3.2.1 (QoS); the register workbook 20250808 _ISC, _ERR
 * and _QOS regions of sheets 12_CBASS_AC_NONSAFE0, 17_CBASS_HC2_0,
 * 228_pulsar1_mem_cbass0, 229_pulsar1_periph_switch_cbass, 6_MCU_CBASS0
 * (offsets, resets, access types); the appendix 20250628 ISC and Priv-ID
 * sheet (MMCSD0 EMMCSS_WR at 0x4589B400, default Priv-ID 128).
 *
 * - reset: endpoint resets (PRIV_ID = default Priv-ID, END_L FFFh,
 *   DEF_CONTROL Priv-ID << 8 | 4Ah) and access rules (R/W fields,
 *   END_L 11:0 read-only, DEF and ENABLE fixed in DEF_CONTROL, LOCK
 *   W1TS freezing the region, reserved offsets 0, reset);
 * - qos: QoS map resets and read-back in the four sheets;
 * - err-hc2: an eMMC0 SDMA into a hole is captured by CBASS_HC2_0_ERR
 *   with its interrupt, not by MAIN_CBASS0_ERR; the ISC's default region
 *   changes the PRIV_ID, SECURE and PRIV the logger records;
 * - firewall: MCU MSRAM's firewall (1050) allows only Priv-ID 0x55; the
 *   eMMC0 SDMA into it is blocked as Priv-ID 128 and passes once the ISC
 *   gives it 0x55; a region of the ISC making the page's accesses secure
 *   passes a secure-only slot;
 * - err-ac-ldc0, err-ac-data-mst: a decode error of a CBASS_AC_NONSAFE0
 *   master (appendix Route ID sheet: VPAC0 LDC0_M_MST 2560, with its ISC
 *   at 0x458C1C00, default Priv-ID 220; VPAC0 DATA_MST_0 2564, no ISC)
 *   is captured by CBASS_AC_NONSAFE0_ERR (0x02A85000) with its
 *   interrupt, not by MAIN_CBASS0_ERR; the LDC0 ISC's default region
 *   changes what the logger records. DRU0 stands in for the master: its
 *   "route-id" property set to the AC master's, one TR reading a hole
 *   (the VPAC UTC DMA is not modelled; the LDC's own reads: ac-ldc-*).
 * - ac-isc-regs: the 824 registers of CBASS_AC_NONSAFE0's 14 ISC
 *   endpoints (workbook sheet 12 _ISC region; appendix 003 bases, region
 *   counts and default Priv-IDs): every reset, the R/W fields of CONTROL,
 *   DEF_CONTROL and START/END, LOCK freezing a region, a system reset;
 * - ac-qos: the 622 registers of its QoS block (sheet 12 _QOS region):
 *   every reset and R/W mask, the field set of each interface against the
 *   appendix 007 capabilities (EPRIORITY only where "Transaction Priority
 *   Capable", ORDERID only where "Order ID Capable"), TRM 3.2.1's
 *   priority read-back sequence, offsets with no register reading 0;
 * - ac-isc-routes: each of the 14 endpoints on an access carrying its
 *   interface's Route ID (appendix 008; DRU0 standing in, reading a hole
 *   for a read port, writing one for a write port): the reset default
 *   region's Priv-ID in CBASS_AC_NONSAFE0_ERR, then a DEF_CONTROL with
 *   another Priv-ID, SEC and NOPRIV, then the last region by address;
 * - ac-firewall: DRU0 as DSS0 DSS_INST0_VBUSM_DMA (2592) reading MCU
 *   MSRAM behind firewall 1050: blocked as the ISC's default Priv-ID
 *   0xAD, passed once DEF_CONTROL gives the slot's Priv-ID, and a region
 *   making the page secure passing a secure-only slot.
 * - ac-ldc-err: the VPAC0 and VPAC1 LDC models' own VBUSM reads
 *   (LDC0_M_MST, Route ID 2560 / 2570, appendix 008; ISC 0x458C1C00 /
 *   0x458C2800, default Priv-ID DCh / DDh, appendix 003) of an input
 *   plane in a hole: the LDC's VBUSMR_ERR RSTATUS 1 (TRM Table 6-170),
 *   the error captured by CBASS_AC_NONSAFE0_ERR with the ISC's Priv-ID,
 *   not by MAIN_CBASS0_ERR; a DEF_CONTROL with Priv-ID 42h, SEC and
 *   NOPRIV changes what the logger records;
 * - ac-ldc-firewall: VPAC0 LDC reading its luma plane from MCU MSRAM
 *   behind firewall 1050 (Priv-ID 0x55 only): blocked as the ISC's
 *   default Priv-ID DCh (logged in the MCU _GLB, VBUSMR_ERR RSTATUS 2,
 *   protection error, TRM Table 6-170), the frame's reads pass once
 *   DEF_CONTROL gives Priv-ID 0x55.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

/* ISC endpoints (appendix ISC sheet; workbook _ISC regions) */
#define ISC_EMMC0_WR    0x4589b400ULL   /* HC2, 1 region, Priv-ID 0x80 */
#define ISC_GPU_R       0x458c5000ULL   /* AC_NONSAFE0, 48 regions, 0xBB */
#define ISC_P1_R5F2_C1W 0x458d9c00ULL   /* pulsar1 mem, 4 regions, 0xD9 */
#define ISC_P1_PBDG0R   0x458ca000ULL   /* pulsar1 periph, 4 regions, 0xD6 */
#define ISC_MCU_C0R     0x45810000ULL   /* MCU_CBASS0, 4 regions, 0x60 */
#define CTL     0x00
#define START_L 0x10
#define START_H 0x14
#define END_L   0x18
#define END_H   0x1c

#define MAIN_ERR        0x00b00000ULL
#define HC2_ERR         0x02a83000ULL
#define DEST_ID         0x04
#define HEADER0         0x24
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define RAW             0x50
#define ENABLED         0x54
#define ENABLE_SET      0x58
#define ENABLE_CLR      0x5c
#define D2_WRITE        (1u << 13)
#define D2_PRIV         (1u << 9)
#define D2_SECURE       (1u << 8)

#define AC_ERR          0x02a85000ULL
#define D2_READ         (1u << 12)
#define ISC_VPAC0_LDC0  0x458c1c00ULL   /* AC_NONSAFE0, 3 regions, 0xDC */

/* COMPUTE_CLUSTER0 DRU0 (j784s4-dru-test's channel and TR layout) */
#define DRU             0x6d000000ULL
#define DRU_CFG(c)      (DRU + 0x40000 + (c) * 0x100)
#define DRU_OES(c)      (DRU + 0x40020 + (c) * 0x100)
#define DRU_SCHED(c)    (DRU + 0x40060 + (c) * 0x100)
#define DRU_CTL(c)      (DRU + 0x60000 + (c) * 0x100)
#define DRU_CORE(c, k)  (DRU + 0xa0000 + (c) * 0x100 + (k) * 0x40)
#define DRU_EN          0x80000000u
#define DRU_TDOWN       0x40000000u
#define DRU_DST         0x80200000ULL

#define HOLE_MAIN       0x800ULL
#define HOLE_MAIN2      0x900ULL

/* firewall 1050 (MCU_MSRAM_1MB0, 0x41C00000-0x41CFFFFF), its logger */
#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define FWREG(id, r, w) (FW(id) + (r) * 0x20 + (w) * 4)
#define GLB_MCU         0x45b06000ULL
#define HEADER1         0x28
#define DATA3           0x38
#define MSRAM_BUF       0x41c10000ULL

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* resets: region 0, the last region, DEF */
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + CTL), ==, 0x8000);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + START_L), ==, 0);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + END_L), ==, 0xfff);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + 0x20), ==, 0x804a);
    g_assert_cmphex(rd(qts, ISC_GPU_R + 47 * 0x20 + CTL), ==, 0xbb00);
    g_assert_cmphex(rd(qts, ISC_GPU_R + 47 * 0x20 + END_L), ==, 0xfff);
    g_assert_cmphex(rd(qts, ISC_GPU_R + 48 * 0x20), ==, 0xbb4a);
    g_assert_cmphex(rd(qts, ISC_P1_R5F2_C1W + 0x80), ==, 0xd94a);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x80), ==, 0xd64a);
    g_assert_cmphex(rd(qts, ISC_MCU_C0R + 3 * 0x20), ==, 0x6000);
    g_assert_cmphex(rd(qts, ISC_MCU_C0R + 0x80), ==, 0x604a);

    /* access rules: R/W fields only, DEF read 0, END_L 11:0 FFFh */
    qtest_writel(qts, ISC_P1_PBDG0R + 0x20 + CTL, 0xffffffef);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + CTL), ==, 0x0f3fff2f);
    qtest_writel(qts, ISC_P1_PBDG0R + 0x20 + START_L, 0x12345678);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + START_L), ==, 0x12345678);
    qtest_writel(qts, ISC_P1_PBDG0R + 0x20 + START_H, 0xffffffff);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + START_H), ==, 0xffff);
    qtest_writel(qts, ISC_P1_PBDG0R + 0x20 + END_L, 0x87654000);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + END_L), ==, 0x87654fff);
    qtest_writel(qts, ISC_P1_PBDG0R + 0x20 + END_H, 0xffffffff);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + END_H), ==, 0xffff);
    /* DEF_CONTROL: DEF 1, CH_MODE 0, ENABLE Ah fixed */
    qtest_writel(qts, ISC_P1_PBDG0R + 0x80, 0xffffffef);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x80), ==, 0x0f3fff4a);
    /* reserved offsets inside an endpoint */
    qtest_writel(qts, ISC_P1_PBDG0R + 0x24, 0x1);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x24), ==, 0);

    /* LOCK (W1TS): the region's registers frozen, the others not */
    qtest_writel(qts, ISC_EMMC0_WR + CTL, 0x0000b31a);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + CTL), ==, 0x0000b31a);
    qtest_writel(qts, ISC_EMMC0_WR + CTL, 0x0000b200);
    qtest_writel(qts, ISC_EMMC0_WR + START_L, 0x1000);
    qtest_writel(qts, ISC_EMMC0_WR + END_L, 0x2000);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + CTL), ==, 0x0000b31a);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + START_L), ==, 0);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + END_L), ==, 0xfff);
    qtest_writel(qts, ISC_EMMC0_WR + 0x20, 0x0000c100);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + 0x20), ==, 0xc14a);
    qtest_writel(qts, ISC_EMMC0_WR + 0x20, 0x0000c010);
    qtest_writel(qts, ISC_EMMC0_WR + 0x20, 0x00000000);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + 0x20), ==, 0xc05a);

    /* a system reset: back to the workbook's resets */
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + CTL), ==, 0x8000);
    g_assert_cmphex(rd(qts, ISC_EMMC0_WR + 0x20), ==, 0x804a);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + CTL), ==, 0xd600);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x20 + START_L), ==, 0);
    g_assert_cmphex(rd(qts, ISC_P1_PBDG0R + 0x80), ==, 0xd64a);
    qtest_quit(qts);
}

/* QoS maps: reset 7000h (EPRIORITY 7), the R/W mask read back */
static void test_qos(void)
{
    static const struct {
        uint64_t a;
        uint32_t reset, rw;
    } r[] = {
        { 0x45dc1d00, 0x7000, 0x3fff7ff0 }, /* AC_NONSAFE0 VPAC0 LDC0 MAP0 */
        { 0x45dc2000, 0, 0xffffffff },      /* AC_NONSAFE0 DSS DMA GRP_MAP1 */
        { 0x45d98500, 0x7000, 0x00007ff0 }, /* HC2 PCIe0 RD MAP0 */
        { 0x45da8100, 0x7000, 0x3fff7ff0 }, /* pulsar1 mem R5FSS1 C0 RMST */
        { 0x45dca500, 0x7000, 0x3fff7ff0 }, /* pulsar1 periph PBDG WMST0 */
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        g_assert_cmphex(rd(qts, r[i].a), ==, r[i].reset);
        qtest_writel(qts, r[i].a, 0xffffffff);
        g_assert_cmphex(rd(qts, r[i].a), ==, r[i].rw);
        qtest_writel(qts, r[i].a, 0);
        g_assert_cmphex(rd(qts, r[i].a), ==, 0);
    }
    qtest_system_reset(qts);
    for (int i = 0; i < ARRAY_SIZE(r); i++) {
        g_assert_cmphex(rd(qts, r[i].a), ==, r[i].reset);
    }
    qtest_quit(qts);
}

/* main_sdhci0 (eMMC), SDHCI spec 3.00 registers */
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

    fd = g_file_open_tmp("cbass-isc-emmc-XXXXXX.img", img, NULL);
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

/* HW-VERIFY(bus): a decode (null) error of the eMMC controllers' DMA is captured by the CBASS their ISC sits in (MMCSD0: CBASS_HC2_0_ERR 0x02A83000; MMCSD1: CBASS_RC0_ERR 0x02A8C000), not by MAIN_CBASS0_ERR, because the initiator's own CBASS decodes its address first; TI: TRM SPRUJ52E 3.2.5 ("a transaction does not address any slaves based on the address map") and 3.2.3 (the ISC is hosted where the initiator enters the interconnect) do not say which of the CBASSes on the path decodes; the appendix's ISC sheet puts these ISCs in CBASS_HC2_0 and CBASS_RC0; check: on the EVM, from U-Boot, MMCSD0 SDMA of one block to the hole 0x800 (mmc read 0x800 0 1), then read ERR_INTR_RAW_STAT of 0x02A83050 and 0x00B00050: the model is right if 0x02A83050 reads 1 and 0x00B00050 reads 0, and 0x02A83034 (DATA2) bits 27:16 read 0x100 */
static void test_err_hc2(void)
{
    g_autofree char *img = NULL;
    QTestState *qts = emmc_start(&img);

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-hc2-0-err",
                                  "sysbus-irq");
    qtest_writel(qts, HC2_ERR + ENABLE_SET, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    emmc_read_to(qts, HOLE_MAIN);
    g_assert_cmphex(rd(qts, HC2_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_MAIN);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA2), ==,
                    256u << 16 | D2_WRITE | D2_PRIV | 128);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);

    /* the ISC's default region: Priv-ID 0x42, secure, NOPRIV bit 0 */
    qtest_writel(qts, ISC_EMMC0_WR + 0x20, 0x040a4200);
    qtest_writel(qts, HC2_ERR + ENABLED, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    emmc_read_to(qts, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA0), ==, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, HC2_ERR + DATA2), ==,
                    256u << 16 | D2_WRITE | D2_SECURE | 0x42);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
    qtest_quit(qts);
    unlink(img);
}

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

static void test_firewall(void)
{
    g_autofree char *img = NULL;
    QTestState *qts = emmc_start(&img);
    uint64_t blocked;

    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");

    /* Priv-ID 128 (the ISC's reset): no slot, code 3 */
    emmc_read_to(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, MSRAM_BUF), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    256u << 16 | D2_WRITE | D2_PRIV | 128);
    rd(qts, GLB_MCU + DATA3);

    /* the ISC gives eMMC0's writes Priv-ID 0x55: they pass */
    qtest_writel(qts, ISC_EMMC0_WR + 0x20, 0x5500);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    emmc_read_to(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, MSRAM_BUF), ==, 0xa5a5a5a5);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);

    /* slot 0x55 secure supervisor write only: non-secure is code 7 */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x550001);
    qtest_writel(qts, MSRAM_BUF, 0);
    emmc_read_to(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, MSRAM_BUF), ==, 0);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 7u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    256u << 16 | D2_WRITE | D2_PRIV | 0x55);
    rd(qts, GLB_MCU + DATA3);
    /* ISC region 0 over that page: secure (SEC 0xA), Priv-ID 0x55 */
    qtest_writel(qts, ISC_EMMC0_WR + START_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, ISC_EMMC0_WR + END_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, ISC_EMMC0_WR + CTL, 0x000a550a);
    emmc_read_to(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, MSRAM_BUF), ==, 0xa5a5a5a5);
    /* another page takes the default region: non-secure, blocked */
    emmc_read_to(qts, MSRAM_BUF + 0x1000);
    g_assert_cmphex(rd(qts, MSRAM_BUF + 0x1000), ==, 0);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 7u << 16);
    rd(qts, GLB_MCU + DATA3);
    qtest_quit(qts);
    unlink(img);
}

/*
 * DRU0 channel 0, direct TR (queue 3, no global event: CHOES0 FFFFh),
 * one type 8 TR moving 16 bytes from @src to @dst (PDK
 * Udma_chConfigUtc / CSL_druChSubmitTr: words 1-15, then word 0).
 */
static void dru_xfer(QTestState *qts, uint64_t src, uint64_t dst)
{
    uint32_t tr[16] = { 0 };

    tr[0] = 8;                          /* TYPE 8, completion event */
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

    /* the last TR's channel torn down (its FIFO is empty: at once) */
    if (qtest_readl(qts, DRU_CTL(0)) & DRU_EN) {
        qtest_writel(qts, DRU_CTL(0), DRU_EN | DRU_TDOWN);
    }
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

/* DRU0 reading 16 bytes at @src into DRU_DST */
static void dru_read(QTestState *qts, uint64_t src)
{
    dru_xfer(qts, src, DRU_DST);
}

static QTestState *ac_start(unsigned routeid)
{
    QTestState *qts = qtest_initf(MACHINE_ARGS
                                  " -global ti-k3-dru.route-id=%u", routeid);

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-ac-nonsafe0-err",
                                  "sysbus-irq");
    return qts;
}

/* HW-VERIFY(bus): a decode (null) error of a CBASS_AC_NONSAFE0 master (Route IDs 2560-2583, 2592-2593, 2601-2602: VPAC0/1, DMPAC0, CODEC0/1, DSS0, GPU) is captured by CBASS_AC_NONSAFE0_ERR (0x02A85000, SPI 761), not by MAIN_CBASS0_ERR, and one of a master without an ISC (VPAC DATA_MST_0/1, DMPAC0 DATA_MST) carries Priv-ID 0; TI: the appendix Route ID sheet (008) names CBASS_AC_NONSAFE0 as the CBASS each of these is connected to, TRM SPRUJ52E 3.2.5 does not say which CBASS on the path decodes, and the ISC sheet (003) gives no default Priv-ID for the DATA_MST ports; check: on the EVM run one VPAC0 UTC DRU TR (TI PDK udma_dru_test on the VPAC instance) reading the hole 0x800, then read 0x02A85050 (1 if the model is right), 0x00B00050 (0) and 0x02A85034 (bits 27:16 0xA04 or 0xA06, bits 7:0 the Priv-ID silicon gives) */
static void test_err_ac_ldc0(void)
{
    QTestState *qts = ac_start(2560);

    /* the logger at reset: PID, nothing held, no interrupt */
    g_assert_cmphex(rd(qts, AC_ERR), ==, 0x6600d101);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 0);
    qtest_writel(qts, AC_ERR + ENABLE_SET, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    /* VPAC0 LDC0_M_MST reads a hole: the ISC's reset default region */
    dru_read(qts, HOLE_MAIN);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, AC_ERR + HEADER0), ==, 7u << 24);
    g_assert_cmphex(rd(qts, AC_ERR + HEADER1), ==, 0);
    g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN);
    g_assert_cmphex(rd(qts, AC_ERR + DATA1), ==, 0);
    g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                    2560u << 16 | D2_READ | D2_PRIV | 0xdc);
    g_assert_cmphex(rd(qts, AC_ERR + DATA3), !=, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);

    /* held until cleared: a second error leaves the log as it is */
    dru_read(qts, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN);

    /*
     * Cleared; the LDC0 ISC's default region: Priv-ID 0x42, secure,
     * NOPRIV bit 0; DESTINATION_ID goes into the next HEADER0
     */
    qtest_writel(qts, ISC_VPAC0_LDC0 + 3 * 0x20, 0x040a4200);
    qtest_writel(qts, AC_ERR + DEST_ID, 0x5a);
    qtest_writel(qts, AC_ERR + ENABLED, 1);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    dru_read(qts, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, AC_ERR + HEADER0), ==, 7u << 24 | 0x5a);
    g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                    2560u << 16 | D2_READ | D2_SECURE | 0x42);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);

    /* the enable cleared: the line falls, the error stays held */
    qtest_writel(qts, AC_ERR + ENABLE_CLR, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
    qtest_quit(qts);
}

/* A master of the AC CBASS without an ISC: VPAC0 DATA_MST_0 */
static void test_err_ac_data_mst(void)
{
    QTestState *qts = ac_start(2564);

    qtest_writel(qts, AC_ERR + ENABLE_SET, 1);
    dru_read(qts, HOLE_MAIN);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN);
    g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                    2564u << 16 | D2_READ | D2_PRIV);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
    qtest_quit(qts);
}

/*
 * CBASS_AC_NONSAFE0's 14 ISC endpoints: base, region count and default
 * Priv-ID from the appendix 20250628 ISC and Priv-ID sheet (003, the same
 * as the workbook's sheet 12 _ISC bases, region numbers and PRIV_ID
 * resets), the interface's Route ID from the Route ID sheet (008).
 * @write: the interface is a write port (_W_): the stand-in writes.
 */
static const struct {
    uint64_t base;
    unsigned regions;
    uint8_t privid;
    uint16_t routeid;
    bool write;
} ac_isc[] = {
    { 0x458c0c00, 5, 0xbe, 2576, false },    /* CODEC0 SEC_M_VBUSM_R, 771 */
    { 0x458c1000, 5, 0xbe, 2577, true },     /* CODEC0 SEC_M_VBUSM_W, 772 */
    { 0x458c1c00, 3, 0xdc, 2560, false },    /* VPAC0 LDC0_M_MST, 775 */
    { 0x458c2000, 10, 0xad, 2592, false },   /* DSS0 VBUSM_DMA, 776 */
    { 0x458c2400, 10, 0xad, 2593, false },   /* DSS0 VBUSM_FBDC, 777 */
    { 0x458c2800, 3, 0xdd, 2570, false },    /* VPAC1 LDC0_M_MST, 778 */
    { 0x458c3400, 5, 0xbe, 2578, false },    /* CODEC0 PRI_M_VBUSM_R, 781 */
    { 0x458c3800, 5, 0xbe, 2579, true },     /* CODEC0 PRI_M_VBUSM_W, 782 */
    { 0x458c3c00, 5, 0xbf, 2580, false },    /* CODEC1 SEC_M_VBUSM_R, 783 */
    { 0x458c4000, 5, 0xbf, 2581, true },     /* CODEC1 SEC_M_VBUSM_W, 784 */
    { 0x458c4400, 5, 0xbf, 2582, false },    /* CODEC1 PRI_M_VBUSM_R, 785 */
    { 0x458c4800, 5, 0xbf, 2583, true },     /* CODEC1 PRI_M_VBUSM_W, 786 */
    { 0x458c5000, 48, 0xbb, 2601, false },   /* GPU M_VBUSM_R_SYNC, 788 */
    { 0x458c5800, 48, 0xbb, 2602, true },    /* GPU M_VBUSM_W_SYNC, 790 */
};

/* Every ISC register of the 14 endpoints at its workbook reset */
static unsigned ac_isc_check_resets(QTestState *qts)
{
    unsigned n = 0;

    for (int i = 0; i < ARRAY_SIZE(ac_isc); i++) {
        uint64_t b = ac_isc[i].base;
        uint32_t id = ac_isc[i].privid;

        for (unsigned r = 0; r < ac_isc[i].regions; r++) {
            uint64_t a = b + r * 0x20;

            g_assert_cmphex(rd(qts, a + CTL), ==, id << 8);
            g_assert_cmphex(rd(qts, a + START_L), ==, 0);
            g_assert_cmphex(rd(qts, a + START_H), ==, 0);
            g_assert_cmphex(rd(qts, a + END_L), ==, 0xfff);
            g_assert_cmphex(rd(qts, a + END_H), ==, 0);
            n += 5;
        }
        /* DEF_CONTROL: PRIV_ID, DEF 1, ENABLE Ah */
        g_assert_cmphex(rd(qts, b + ac_isc[i].regions * 0x20), ==,
                        id << 8 | 0x4a);
        n++;
    }
    return n;
}

static void test_ac_isc_regs(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmpuint(ac_isc_check_resets(qts), ==, 824);
    for (int i = 0; i < ARRAY_SIZE(ac_isc); i++) {
        uint64_t b = ac_isc[i].base;
        uint64_t last = b + (ac_isc[i].regions - 1) * 0x20;
        uint64_t def = b + ac_isc[i].regions * 0x20;

        /* CONTROL: the R/W fields; DEF reads 0 */
        qtest_writel(qts, b + CTL, 0xffffffef);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x0f3fff2f);
        qtest_writel(qts, b + CTL, 0);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0);
        /* no register at +4..+0xC of a region */
        for (unsigned w = 0x4; w <= 0xc; w += 4) {
            qtest_writel(qts, b + w, 0xffffffff);
            g_assert_cmphex(rd(qts, b + w), ==, 0);
        }
        /* START_L all R/W (bits 11:0 a channel number), END_L 11:0 FFFh */
        qtest_writel(qts, last + START_L, 0xfffff123);
        g_assert_cmphex(rd(qts, last + START_L), ==, 0xfffff123);
        qtest_writel(qts, last + START_H, 0xffffffff);
        g_assert_cmphex(rd(qts, last + START_H), ==, 0xffff);
        qtest_writel(qts, last + END_L, 0x12345000);
        g_assert_cmphex(rd(qts, last + END_L), ==, 0x12345fff);
        qtest_writel(qts, last + END_H, 0xffffffff);
        g_assert_cmphex(rd(qts, last + END_H), ==, 0xffff);
        /* DEF_CONTROL: DEF 1, CH_MODE 0, ENABLE Ah read-only */
        qtest_writel(qts, def, 0xffffffef);
        g_assert_cmphex(rd(qts, def), ==, 0x0f3fff4a);
        qtest_writel(qts, def, 0);
        g_assert_cmphex(rd(qts, def), ==, 0x4a);
        /* LOCK (R/W1TS) on the last region: its values cannot change */
        qtest_writel(qts, last + CTL, 0x0000a51a);
        g_assert_cmphex(rd(qts, last + CTL), ==, 0x0000a51a);
        qtest_writel(qts, last + CTL, 0);
        qtest_writel(qts, last + START_L, 0);
        qtest_writel(qts, last + END_H, 0);
        g_assert_cmphex(rd(qts, last + CTL), ==, 0x0000a51a);
        g_assert_cmphex(rd(qts, last + START_L), ==, 0xfffff123);
        g_assert_cmphex(rd(qts, last + END_H), ==, 0xffff);
        /* region 0 is not locked */
        qtest_writel(qts, b + CTL, 0x0000330a);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x0000330a);
    }
    /* a system reset: all 824 back to the workbook's resets */
    qtest_system_reset(qts);
    ac_isc_check_resets(qts);
    qtest_quit(qts);
}

/*
 * CBASS_AC_NONSAFE0's QoS block (0x45DC0000): per initiator interface
 * the link group's GRP_MAP1/GRP_MAP2 (@grp, +4; reset 0, ORDERID0-7 all
 * R/W) and MAP0..MAPn-1 (@map, +4 each; n the appendix 007 Channel
 * Count; ATYPE 29:28, VIRTID 27:16 and ASEL 11:8 R/W, all "capable" in
 * 007), from workbook sheet 12's _QOS region. @prio: 007 "Transaction
 * Priority Capable" Y: EPRIORITY 14:12 R/W, reset 7 (the workbook's MAP
 * reset 7000h; 0h where not capable). @oid: 007 "Order ID Capable" Y:
 * ORDERID 7:4 R/W.
 */
static const struct {
    uint64_t grp;
    uint64_t map;
    unsigned n;
    bool prio, oid;
} ac_qos[] = {
    { 0, 0x45dc0100, 32, false, false },         /* DMPAC0 DATA_MST */
    { 0x45dc0c00, 0x45dc0d00, 1, true, true },   /* CODEC0 SEC_M R */
    { 0x45dc1000, 0x45dc1100, 1, true, true },   /* CODEC0 SEC_M W */
    { 0, 0x45dc1500, 32, false, false },         /* VPAC0 DATA_MST_0 */
    { 0, 0x45dc1900, 64, false, false },         /* VPAC0 DATA_MST_1 */
    { 0x45dc1c00, 0x45dc1d00, 3, true, true },   /* VPAC0 LDC0_M_MST */
    { 0x45dc2000, 0x45dc2100, 10, false, true }, /* DSS0 VBUSM_DMA */
    { 0x45dc2400, 0x45dc2500, 10, false, true }, /* DSS0 VBUSM_FBDC */
    { 0x45dc2800, 0x45dc2900, 3, true, true },   /* VPAC1 LDC0_M_MST */
    { 0, 0x45dc2d00, 32, false, false },         /* VPAC1 DATA_MST_0 */
    { 0, 0x45dc3100, 64, false, false },         /* VPAC1 DATA_MST_1 */
    { 0x45dc3400, 0x45dc3500, 5, true, true },   /* CODEC0 PRI_M R */
    { 0x45dc3800, 0x45dc3900, 5, true, true },   /* CODEC0 PRI_M W */
    { 0x45dc3c00, 0x45dc3d00, 1, true, true },   /* CODEC1 SEC_M R */
    { 0x45dc4000, 0x45dc4100, 1, true, true },   /* CODEC1 SEC_M W */
    { 0x45dc4400, 0x45dc4500, 5, true, true },   /* CODEC1 PRI_M R */
    { 0x45dc4800, 0x45dc4900, 5, true, true },   /* CODEC1 PRI_M W */
    { 0x45dc5000, 0x45dc5100, 160, true, true }, /* GPU M_VBUSM_R_SYNC */
    { 0x45dc5800, 0x45dc5900, 160, true, true }, /* GPU M_VBUSM_W_SYNC */
};

/* Every QoS register at its workbook reset; the number checked */
static unsigned ac_qos_check_resets(QTestState *qts)
{
    unsigned n = 0;

    for (int i = 0; i < ARRAY_SIZE(ac_qos); i++) {
        for (unsigned k = 0; ac_qos[i].grp && k < 2; k++, n++) {
            g_assert_cmphex(rd(qts, ac_qos[i].grp + 4 * k), ==, 0);
        }
        for (unsigned c = 0; c < ac_qos[i].n; c++, n++) {
            g_assert_cmphex(rd(qts, ac_qos[i].map + 4 * c), ==,
                            ac_qos[i].prio ? 0x7000 : 0);
        }
    }
    return n;
}

static void test_ac_qos(void)
{
    /* offsets of the block with no register (DMPAC0 has no link group) */
    static const uint64_t none[] = {
        0x45dc0000, 0x45dc0008, 0x45dc0180, 0x45dc0d04, 0x45dc2128,
        0x45dc5380, 0x45dc5b80,
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmpuint(ac_qos_check_resets(qts), ==, 622);
    for (int i = 0; i < ARRAY_SIZE(ac_qos); i++) {
        uint32_t mask = 0x3fff0f00 | (ac_qos[i].prio ? 0x7000 : 0) |
                        (ac_qos[i].oid ? 0xf0 : 0);

        for (unsigned k = 0; ac_qos[i].grp && k < 2; k++) {
            uint64_t a = ac_qos[i].grp + 4 * k;

            qtest_writel(qts, a, 0xffffffff);
            g_assert_cmphex(rd(qts, a), ==, 0xffffffff);
            qtest_writel(qts, a, 0x76543210);
            g_assert_cmphex(rd(qts, a), ==, 0x76543210);
        }
        for (unsigned c = 0; c < ac_qos[i].n; c++) {
            uint64_t a = ac_qos[i].map + 4 * c;

            /*
             * TRM 3.2.1: priority 0 written; 7 written and read back
             * (0: the field is not implemented); 0 again
             */
            qtest_writel(qts, a, 0);
            g_assert_cmphex(rd(qts, a), ==, 0);
            qtest_writel(qts, a, 0x7000);
            g_assert_cmphex(rd(qts, a), ==, ac_qos[i].prio ? 0x7000 : 0);
            qtest_writel(qts, a, 0);
            g_assert_cmphex(rd(qts, a), ==, 0);
            /* every field of the interface, reserved bits 0 */
            qtest_writel(qts, a, 0xffffffff);
            g_assert_cmphex(rd(qts, a), ==, mask);
        }
    }
    for (int i = 0; i < ARRAY_SIZE(none); i++) {
        qtest_writel(qts, none[i], 0xffffffff);
        g_assert_cmphex(rd(qts, none[i]), ==, 0);
    }
    /* a system reset: all 622 back to the workbook's resets */
    qtest_system_reset(qts);
    ac_qos_check_resets(qts);
    qtest_quit(qts);
}

/* The AC master of ac_isc[@i] (DRU0 standing in) faulting at @hole */
static void ac_fault(QTestState *qts, int i, uint64_t hole)
{
    if (ac_isc[i].write) {
        dru_xfer(qts, DRU_DST, hole);
    } else {
        dru_xfer(qts, hole, DRU_DST);
    }
}

static void test_ac_isc_routes(void)
{
    for (int i = 0; i < ARRAY_SIZE(ac_isc); i++) {
        uint64_t b = ac_isc[i].base;
        uint64_t last = b + (ac_isc[i].regions - 1) * 0x20;
        uint64_t def = b + ac_isc[i].regions * 0x20;
        uint32_t rid = (uint32_t)ac_isc[i].routeid << 16;
        uint32_t dir = ac_isc[i].write ? D2_WRITE : D2_READ;
        QTestState *qts = ac_start(ac_isc[i].routeid);

        /* the reset default region: the default Priv-ID (appendix 003) */
        qtest_writel(qts, AC_ERR + ENABLE_SET, 1);
        ac_fault(qts, i, HOLE_MAIN);
        g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
        g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN);
        g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                        rid | dir | D2_PRIV | ac_isc[i].privid);
        g_assert_true(qtest_get_irq(qts, 0));
        g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);

        /*
         * DEF_CONTROL: Priv-ID 0x42, secure (SEC Ah), NOPRIV bit 0; the
         * last region enabled (Priv-ID 0x51) over page 0x1000 only
         */
        qtest_writel(qts, def, 0x040a4200);
        qtest_writel(qts, last + START_L, 0x1000);
        qtest_writel(qts, last + END_L, 0x1000);
        qtest_writel(qts, last + CTL, 0x0000510a);
        qtest_writel(qts, AC_ERR + ENABLED, 1);
        g_assert_false(qtest_get_irq(qts, 0));
        ac_fault(qts, i, HOLE_MAIN2);
        g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN2);
        g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                        rid | dir | D2_SECURE | 0x42);
        g_assert_true(qtest_get_irq(qts, 0));

        /* the region moved over page 0, where the holes are: it applies */
        qtest_writel(qts, last + START_L, 0);
        qtest_writel(qts, last + END_L, 0);
        qtest_writel(qts, AC_ERR + ENABLED, 1);
        ac_fault(qts, i, HOLE_MAIN);
        g_assert_cmphex(rd(qts, AC_ERR + DATA0), ==, HOLE_MAIN);
        g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                        rid | dir | D2_PRIV | 0x51);
        g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
        qtest_quit(qts);
    }
}

static void test_ac_firewall(void)
{
    const uint64_t isc = 0x458c2000, def = isc + 10 * 0x20;
    QTestState *qts = ac_start(2592);   /* DSS0 DSS_INST0_VBUSM_DMA */
    uint64_t blocked;

    qtest_writel(qts, MSRAM_BUF, 0x5a5a5a5a);
    qtest_writel(qts, MSRAM_BUF + 0x1000, 0x3c3c3c3c);
    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");

    /* the ISC's reset: Priv-ID 0xAD, no slot, code 3 */
    dru_read(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, DRU_DST), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    2592u << 16 | D2_READ | D2_PRIV | 0xad);
    rd(qts, GLB_MCU + DATA3);

    /* DEF_CONTROL gives the DSS DMA Priv-ID 0x55: the read passes */
    qtest_writel(qts, def, 0x5500);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    dru_read(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, DRU_DST), ==, 0x5a5a5a5a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);

    /* slot 0x55 secure supervisor read only, DEF non-secure: code 6 */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x550002);
    qtest_writel(qts, def, 0x00105500);
    qtest_writel(qts, DRU_DST, 0);
    dru_read(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, DRU_DST), ==, 0);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 6u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    2592u << 16 | D2_READ | D2_PRIV | 0x55);
    rd(qts, GLB_MCU + DATA3);
    /* region 0 over the buffer's page: secure (SEC Ah), Priv-ID 0x55 */
    qtest_writel(qts, isc + START_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, isc + END_L, (uint32_t)MSRAM_BUF);
    qtest_writel(qts, isc + CTL, 0x000a550a);
    dru_read(qts, MSRAM_BUF);
    g_assert_cmphex(rd(qts, DRU_DST), ==, 0x5a5a5a5a);
    /* the next page takes the default region: non-secure, blocked */
    qtest_writel(qts, DRU_DST, 0);
    dru_read(qts, MSRAM_BUF + 0x1000);
    g_assert_cmphex(rd(qts, DRU_DST), ==, 0);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 6u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    2592u << 16 | D2_READ | D2_PRIV | 0x55);
    rd(qts, GLB_MCU + DATA3);
    qtest_quit(qts);
}

/* VPAC LDC0 (j784s4-vpac-ldc-test's registers and frame) */
#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define VPAC_ENABLE     0x000004
#define VPAC_PIPE_CTL0  0x010000
#define VPAC_HWA2_SCH   0x0105c0
#define LDC_CTRL        0x020008
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_RD_BASE_L   0x020048
#define LDC_ERR_STATUS  0x020200
/* CTRL reset with LDC_EN, IP_DFMT 8-bit, Y only (one-shot) */
#define LDC_CTRL_Y_RUN  ((0x00022011u & ~0x78u) | (1u << 3))
#define LDC_HOLE        0x00001000u
#define ISC_VPAC1_LDC0  0x458c2800ULL   /* AC_NONSAFE0, 3 regions, 0xDD */

/* One 64 x 32 identity frame of LDC0 in @vpac, luma at @luma */
static void ldc_frame(QTestState *qts, uint64_t vpac, uint32_t luma)
{
    qtest_writel(qts, vpac + VPAC_ENABLE, 1u << 2);
    qtest_writel(qts, vpac + VPAC_HWA2_SCH, 1);
    qtest_writel(qts, vpac + LDC_COMPUTE_FRSZ, (32 << 16) | 64);
    qtest_writel(qts, vpac + LDC_INPUT_FRSZ, (32 << 16) | 64);
    qtest_writel(qts, vpac + LDC_OUT_BLKSZ, (8 << 8) | 16);
    qtest_writel(qts, vpac + LDC_RD_BASE_L, luma);
    qtest_writel(qts, vpac + LDC_CTRL, LDC_CTRL_Y_RUN);
    qtest_writel(qts, vpac + VPAC_PIPE_CTL0, 1);
    qtest_clock_step(qts, 200000);
    g_assert_cmphex(rd(qts, vpac + VPAC_PIPE_CTL0), ==, 0);
}

static QTestState *ldc_start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS ",offscope-alarm=off");

    qtest_irq_intercept_out_named(qts, "/machine/soc/cbass-ac-nonsafe0-err",
                                  "sysbus-irq");
    return qts;
}

static void test_ac_ldc_err(void)
{
    QTestState *qts = ldc_start();

    qtest_writel(qts, AC_ERR + ENABLE_SET, 1);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 0);

    /* VPAC0 LDC0_M_MST reads a hole: the ISC's reset default region */
    ldc_frame(qts, VPAC0, LDC_HOLE);
    g_assert_cmphex(rd(qts, VPAC0 + LDC_ERR_STATUS), ==, 1u << 8);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, AC_ERR + DATA0) & ~0xfffu, ==, LDC_HOLE);
    g_assert_cmphex(rd(qts, AC_ERR + DATA1), ==, 0);
    g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                    2560u << 16 | D2_READ | D2_PRIV | 0xdc);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);

    /* cleared; DEF_CONTROL: Priv-ID 0x42, secure, NOPRIV bit 0 */
    qtest_writel(qts, ISC_VPAC0_LDC0 + 3 * 0x20, 0x040a4200);
    qtest_writel(qts, AC_ERR + ENABLED, 1);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 0);
    qtest_writel(qts, VPAC0 + LDC_ERR_STATUS, 0x700);
    ldc_frame(qts, VPAC0, LDC_HOLE);
    g_assert_cmphex(rd(qts, VPAC0 + LDC_ERR_STATUS), ==, 1u << 8);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                    2560u << 16 | D2_READ | D2_SECURE | 0x42);

    /* VPAC1 LDC0_M_MST: its own Route ID and ISC (Priv-ID 0xDD) */
    qtest_writel(qts, AC_ERR + ENABLED, 1);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 0);
    ldc_frame(qts, VPAC1, LDC_HOLE);
    g_assert_cmphex(rd(qts, VPAC1 + LDC_ERR_STATUS), ==, 1u << 8);
    g_assert_cmphex(rd(qts, AC_ERR + RAW), ==, 1);
    g_assert_cmphex(rd(qts, AC_ERR + DATA2), ==,
                    2570u << 16 | D2_READ | D2_PRIV | 0xdd);
    g_assert_cmphex(rd(qts, ISC_VPAC1_LDC0 + 3 * 0x20), ==, 0xdd4a);
    g_assert_cmphex(rd(qts, MAIN_ERR + RAW), ==, 0);
    qtest_quit(qts);
}

static void test_ac_ldc_firewall(void)
{
    const uint64_t def = ISC_VPAC0_LDC0 + 3 * 0x20;
    QTestState *qts = ldc_start();
    uint64_t blocked;

    qtest_writel(qts, MSRAM_BUF, 0x5a5a5a5a);
    /* 1050 region 1 (all of MCU MSRAM): Priv-ID 0x55 all, nobody else */
    qtest_writel(qts, FWREG(1050, 1, 1), 0x55ffff);
    qtest_writel(qts, FWREG(1050, 1, 2), 0);
    qtest_writel(qts, FWREG(1050, 1, 3), 0);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");

    /* the ISC's reset: Priv-ID 0xDC, no slot, code 3 */
    ldc_frame(qts, VPAC0, (uint32_t)MSRAM_BUF);
    /* VBUSMR_ERR RSTATUS 2, protection error (TRM Table 6-170) */
    g_assert_cmphex(rd(qts, VPAC0 + LDC_ERR_STATUS) & 0x700, ==, 2u << 8);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    g_assert_cmphex(rd(qts, GLB_MCU + HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_MCU + DATA2), ==,
                    2560u << 16 | D2_READ | D2_PRIV | 0xdc);
    rd(qts, GLB_MCU + DATA3);

    /* DEF_CONTROL gives LDC0_M_MST Priv-ID 0x55: the frame's reads pass */
    qtest_writel(qts, def, 0x5500);
    qtest_writel(qts, VPAC0 + LDC_ERR_STATUS, 0x700);
    g_assert_cmphex(rd(qts, VPAC0 + LDC_ERR_STATUS), ==, 0);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    ldc_frame(qts, VPAC0, (uint32_t)MSRAM_BUF);
    g_assert_cmphex(rd(qts, VPAC0 + LDC_ERR_STATUS), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-isc/reset", test_reset);
    qtest_add_func("/j784s4-cbass-isc/qos", test_qos);
    qtest_add_func("/j784s4-cbass-isc/err-hc2", test_err_hc2);
    qtest_add_func("/j784s4-cbass-isc/firewall", test_firewall);
    qtest_add_func("/j784s4-cbass-isc/err-ac-ldc0", test_err_ac_ldc0);
    qtest_add_func("/j784s4-cbass-isc/err-ac-data-mst", test_err_ac_data_mst);
    qtest_add_func("/j784s4-cbass-isc/ac-isc-regs", test_ac_isc_regs);
    qtest_add_func("/j784s4-cbass-isc/ac-qos", test_ac_qos);
    qtest_add_func("/j784s4-cbass-isc/ac-isc-routes", test_ac_isc_routes);
    qtest_add_func("/j784s4-cbass-isc/ac-firewall", test_ac_firewall);
    qtest_add_func("/j784s4-cbass-isc/ac-ldc-err", test_ac_ldc_err);
    qtest_add_func("/j784s4-cbass-isc/ac-ldc-firewall", test_ac_ldc_firewall);
    return g_test_run();
}
