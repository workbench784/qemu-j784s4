/*
 * QTest: the J784S4's CBASS null-error registers (ti-k3-cbass-err)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * MAIN_CBASS0_ERR (0x00B00000), MCU_CBASS0_ERR (0x47100000) and
 * WKUP_CBASS0_ERR (0x42400000), TRM SPRUJ52E 3.2.5 and the register
 * workbook's _ERR sheets: reset values; a hole access captured (address,
 * Route ID, read/write, byte count, TYPE_F 7, CODE 0) with the interrupt
 * raised when enabled and cleared by ENABLED_STAT W1C; a second error
 * while one is held not logged but counted in held-count, which a system
 * reset clears with the registers; a hole in the MCU or WKUP map logged by
 * that CBASS; no capture for a block or with null-err=off; an SDHCI SDMA
 * to a hole, captured by eMMC0's own CBASS_HC2_0_ERR (its ISC's CBASS),
 * named by its Route ID (MMCSD0 EMMCSS_WR 256) and its default Priv ID
 * (128, appendix ISC and Priv ID sheet) in the -d unimp line and in
 * DATA2; a main UDMAP block-copy TR whose destination, then
 * source, is a hole named by UDMA0.UMEMW 170 / UMEMR 171 the same way,
 * its TR response CBA status 1; a TR to a TRM block under "fault" with
 * CBA status 4; an ADMA2 buffer in a hole refused with the master named.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"
#define MAIN_ERR        0x00b00000ULL
#define MCU_ERR         0x47100000ULL
#define WKUP_ERR        0x42400000ULL
#define HC2_ERR         0x02a83000ULL   /* CBASS_HC2_0_ERR */
#define ERR_PID         0x00
#define ERR_DEST_ID     0x04
#define HDR0            0x24
#define HDR1            0x28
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
#define D2_READ         (1u << 12)
#define D2_PRIV         (1u << 9)   /* !MemTxAttrs.user */

/* Holes: nothing in TRM Tables 2-1 (MAIN), 2-2 (MCU), 2-3 (WKUP) there */
#define HOLE_MAIN       0x800ULL        /* PSRAM2KECC0_RAM .. CTRL_MMR0 */
#define HOLE_MAIN2      0x900ULL
#define HOLE_MCU        0x40108000ULL   /* MCU_DCC0 .. MCU_DCC1 */
#define HOLE_WKUP       0x42020000ULL   /* WKUP_PLLCTRL0 .. WKUP_VTM0 */
#define TRM_BLOCK       0xd10004ULL     /* TRM-only block (DFTSS0), no hole */

static uint32_t rd(QTestState *qts, uint64_t base, unsigned off)
{
    return qtest_readl(qts, base + off);
}

static int64_t held_count(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-get','arguments':{"
                         "'path':'/machine/soc/main-cbass0-err',"
                         "'property':'held-count'}}");
    int64_t n = qdict_get_int(r, "return");

    qobject_unref(r);
    return n;
}

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint64_t base[] = { MAIN_ERR, MCU_ERR, WKUP_ERR };

    for (int i = 0; i < ARRAY_SIZE(base); i++) {
        g_assert_cmphex(rd(qts, base[i], ERR_PID), ==, 0x6600d101);
        for (unsigned off = ERR_DEST_ID; off <= EOI; off += 4) {
            g_assert_cmphex(rd(qts, base[i], off), ==, 0);
        }
        qtest_writel(qts, base[i] + ERR_DEST_ID, 0x1a5);
        g_assert_cmphex(rd(qts, base[i], ERR_DEST_ID), ==, 0xa5);
    }
    qtest_quit(qts);
}

/* HW-VERIFY(bus): a CBASS null error is captured only while ERR_INTR_RAW_STAT bit 0 is 0; writing 1 to ERR_INTR_ENABLED_STAT clears the raw status and rearms the capture, a read of EXCEPTION_LOGGING_DATA3 does not; an error that arrives while one is held is not logged; TI: TRM SPRUJ52E 3.2.5 says only one error can be captured until cleared by software and the _ERR sheets (152-151 MAIN_CBASS0, 008-7 MCU/WKUP_CBASS0) give access types only; for the firewall exception loggers TI says a read of DATA3 clears the notification, a hint the other way; check: Linux on the EVM: devmem2 0x800 (a hole: bus error); devmem2 0x00b00050 reads 1 and devmem2 0x00b0002c reads 0x800; devmem2 0x900; 0x00b0002c still reads 0x800; read 0x00b00038 (DATA3), then 0x00b00050: still 1 if the model is right; devmem2 0x00b00054 w 1; 0x00b00050 reads 0; devmem2 0x900; 0x00b0002c reads 0x900 */
/* HW-VERIFY(bus): after the clear the null-error log registers (EXCEPTION_LOGGING_HEADER0/1, DATA0-3) keep the last captured values until the next capture; writing 1 to ERR_INTR_RAW_STAT sets the bit (and the interrupt if enabled) without loading the log; ERR_EOI stores its 16 bits and does nothing else; offsets the sheets do not list read 0; TI: silent (the _ERR sheets give the access types R, R/W1TS, R/W1TC and R/W only); check: Linux on the EVM: devmem2 0x800 (bus error), devmem2 0x00b00054 w 1 (clear); devmem2 0x00b0002c still reads 0x800 if the model is right; devmem2 0x00b00050 w 1: 0x00b00050 reads 1 and 0x00b0002c is unchanged; devmem2 0x00b00054 w 1; devmem2 0x00b00060 w 0x1234 reads back 0x1234 */
static void test_capture(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, "/machine/soc/main-cbass0-err",
                                  "sysbus-irq");
    qtest_writel(qts, MAIN_ERR + ERR_DEST_ID, 0x42);
    qtest_writel(qts, HOLE_MAIN, 0x12345678);
    g_assert_cmphex(rd(qts, MAIN_ERR, HDR0), ==, 0x07000042);
    g_assert_cmphex(rd(qts, MAIN_ERR, HDR1), ==, 0);    /* CODE 0 */
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, HOLE_MAIN);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA1), ==, 0);
    /* qtest: no Route ID, no Priv ID */
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA2), ==, D2_WRITE);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA3), ==, 4);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, ENABLED), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));

    qtest_writel(qts, MAIN_ERR + ENABLE_SET, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, ENABLE_CLR), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, ENABLED), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* held: a second error is not logged */
    g_assert_cmphex(qtest_readw(qts, HOLE_MAIN2), ==, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, HOLE_MAIN);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA2), ==, D2_WRITE);
    g_assert_cmpint(held_count(qts), ==, 1);

    qtest_writel(qts, MAIN_ERR + EOI, 0x10001);
    g_assert_cmphex(rd(qts, MAIN_ERR, EOI), ==, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* cleared by software: ENABLED_STAT W1C, the log is kept */
    qtest_writel(qts, MAIN_ERR + ENABLED, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, HOLE_MAIN);

    /* rearmed: the next error is logged */
    g_assert_cmphex(qtest_readw(qts, HOLE_MAIN2), ==, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA2), ==, D2_READ);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA3), ==, 2);
    g_assert_true(qtest_get_irq(qts, 0));

    /* ENABLE_CLR drops the line; RAW W1TS sets it without a capture */
    qtest_writel(qts, MAIN_ERR + ENABLE_CLR, 1);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, MAIN_ERR + ENABLED, 1);
    qtest_writel(qts, MAIN_ERR + RAW, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    qtest_writel(qts, MAIN_ERR + ENABLE_SET, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* reset: the registers and held-count back to 0 */
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, 0);
    g_assert_cmpint(held_count(qts), ==, 0);
    qtest_quit(qts);
}

/* HW-VERIFY(bus): the CBASS that logs a null error is picked by the hole's neighbours in TRM Tables 2-1 to 2-3: both in the WKUP table, WKUP_CBASS0_ERR; both MCU or WKUP, MCU_CBASS0_ERR; otherwise and above the map, MAIN_CBASS0_ERR; so 0x40108000 is logged in MCU_CBASS0_ERR and 0x42020000 in WKUP_CBASS0_ERR; TI: silent (TRM SPRUJ52E 3.2.6 gives each CBASS's connections, not its own address map; the workbook has 22 more _ERR blocks the model never uses); check: Linux on the EVM: devmem2 0x40108000 (bus error), then read ERR_INTR_RAW_STAT of all three (0x00b00050, 0x47100050, 0x42400050): the model is right if only 0x47100050 reads 1 and 0x4710002c (DATA0) reads 0x40108000; clear it (devmem2 0x47100054 w 1); devmem2 0x42020000: only 0x42400050 reads 1 */
static void test_domains(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_writel(qts, HOLE_MCU, 1);
    g_assert_cmphex(rd(qts, MCU_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MCU_ERR, DATA0), ==, HOLE_MCU);
    g_assert_cmphex(qtest_readl(qts, HOLE_WKUP), ==, 0);
    g_assert_cmphex(rd(qts, WKUP_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, WKUP_ERR, DATA0), ==, HOLE_WKUP);
    g_assert_cmphex(rd(qts, WKUP_ERR, DATA2), ==, D2_READ);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    /* a block is a slave that answers: no null error */
    g_assert_cmphex(qtest_readl(qts, TRM_BLOCK), ==, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    qtest_quit(qts);

    qts = qtest_init(MACHINE_ARGS " -global ti-j784s4.null-err=off");
    qtest_writel(qts, HOLE_MAIN, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, 0);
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
#define EMMC_SIZE       (2 * 4 * 1024 * 1024 + 1024 * 1024)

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

/* HW-VERIFY(bus): a DMA master's null error is logged with PRIV = 1 (DATA2 bit 9), and the UDMAP ports (Route IDs 168-171, 3586-3587) with PRIV_ID 0; TI: the appendix ISC and Priv ID sheet (003-isc-and-priv-id.csv) has no row for the UDMAPs (the ring accelerators have 74/82, MMCSD0/1 128/129); the PRIV bit of a DMA access is not described; check: no direct check for the UDMAP; closest observable: on the EVM make the eMMC controller (MMCSD0) do an SDMA transfer to the hole 0x800 from U-Boot by hand and read 0x02a83034 (CBASS_HC2_0_ERR DATA2, eMMC0 enters through CBASS_HC2_0): the model is right at ROUTEID 256 (write) or 257 (read), PRIV_ID 128 and bit 9 set */
static void test_sdhci_dma(void)
{
    g_autofree char *img = NULL, *log = NULL, *text = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("cbass-err-emmc-XXXXXX.img", &img, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_assert(ftruncate(fd, EMMC_SIZE) == 0);
    close(fd);
    fd = g_file_open_tmp("cbass-err-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS " -d unimp -D %s"
                      " -drive if=sd,index=0,format=raw,file=%s", log, img);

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

    /* CMD17 by SDMA into a hole: the eMMC's block is a DMA write there */
    qtest_writel(qts, SDHCI0 + SDHC_SYSAD, HOLE_MAIN);
    qtest_writew(qts, SDHCI0 + SDHC_BLKSIZE, 512);
    qtest_writew(qts, SDHCI0 + SDHC_BLKSIZE + 2, 1);
    sd_cmd(qts, 17, 0, CMD_R1_DATA, TRNS_DMA | TRNS_READ);
    /* eMMC0's own CBASS (its ISC's, CBASS_HC2_0) logs it */
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    g_assert_cmphex(rd(qts, HC2_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, HC2_ERR, DATA0), ==, HOLE_MAIN);
    g_assert_cmphex(rd(qts, HC2_ERR, DATA2), ==,
                    256u << 16 | D2_WRITE | D2_PRIV | 128);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    unlink(img);
    if (!strstr(text, "null-err CBASS_HC2_0_ERR] by dma MMCSD0 EMMCSS_WR "
                "(route 256) priv-id 128")) {
        g_printerr("log:\n%s\n", text);
    }
    g_assert_nonnull(strstr(text, "hole: unmodelled write (size 8, "
                            "address 0x800"));
    g_assert_nonnull(strstr(text, "null-err CBASS_HC2_0_ERR] by dma MMCSD0 "
                            "EMMCSS_WR (route 256) priv-id 128"));
    g_assert_nonnull(strstr(text, "null-err held CBASS_HC2_0_ERR] by dma "
                            "MMCSD0 EMMCSS_WR (route 256)"));
}

/*
 * ADMA2 data is memory only; a descriptor whose
 * buffer is a hole is refused before the catch-all (no null error), the
 * transfer ends with ADMA error, and the -d guest_errors line names the
 * master by its "dma-master" name.
 */
#define SDHC_HOSTCTL        0x28
#define SDHC_ADMASYSADDR    0x58
#define SDHC_ERRINTSTS      0x32
#define CTRL_ADMA2_32       0x10
#define EIS_ADMAERR         0x0200
#define ADMA_DESC           0x80100000ULL

static void test_sdhci_adma(void)
{
    g_autofree char *img = NULL, *log = NULL, *text = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("cbass-err-emmc-XXXXXX.img", &img, NULL);
    g_assert_cmpint(fd, >=, 0);
    g_assert(ftruncate(fd, EMMC_SIZE) == 0);
    close(fd);
    fd = g_file_open_tmp("cbass-err-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS " -d unimp,guest_errors -D %s"
                      " -drive if=sd,index=0,format=raw,file=%s", log, img);

    qtest_writeb(qts, SDHCI0 + SDHC_PWRCON, 0x0b);
    qtest_writew(qts, SDHCI0 + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI0 + SDHC_CLKCON, 0x0007);
    qtest_writel(qts, SDHCI0 + SDHC_NORINTSTSEN, 0xffffffff);
    sd_cmd(qts, 0, 0, 0, 0);
    sd_cmd(qts, 1, 0, CMD_R48, 0);
    sd_cmd(qts, 1, 0x40000080, CMD_R48, 0);
    sd_cmd(qts, 2, 0, CMD_R136, 0);
    sd_cmd(qts, 3, 0x00010000, CMD_R1, 0);
    sd_cmd(qts, 7, 0x00010000, CMD_R1, 0);

    /* one ADMA2 32-bit descriptor: valid, end, tran, 512 bytes to a hole */
    qtest_writel(qts, ADMA_DESC, 0x23 | 512u << 16);
    qtest_writel(qts, ADMA_DESC + 4, HOLE_MAIN);
    qtest_writeb(qts, SDHCI0 + SDHC_HOSTCTL, CTRL_ADMA2_32);
    qtest_writel(qts, SDHCI0 + SDHC_ADMASYSADDR, ADMA_DESC);
    qtest_writew(qts, SDHCI0 + SDHC_BLKSIZE, 512);
    qtest_writew(qts, SDHCI0 + SDHC_BLKSIZE + 2, 1);
    qtest_writel(qts, SDHCI0 + SDHC_ARGUMENT, 0);
    qtest_writel(qts, SDHCI0 + SDHC_TRNMOD,
                 ((17u << 8 | CMD_R1_DATA) << 16) | TRNS_DMA | TRNS_READ);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readw(qts, SDHCI0 + SDHC_ERRINTSTS) & EIS_ADMAERR,
                    ==, EIS_ADMAERR);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    unlink(img);
    if (!strstr(text, "sdhci: ADMA data write to 0x800 by MMCSD0")) {
        g_printerr("log:\n%s\n", text);
    }
    g_assert_nonnull(strstr(text, "sdhci: ADMA data write to 0x800 by "
                            "MMCSD0 (route 256/257) refused (not RAM), "
                            "ADMA error"));
}

/*
 * Main NAVSS UDMAP, a block-copy TR over TISCI as k3-udma sets it up
 * (tests/qtest/ti-k3-udmap-test.c test_memcpy, without the interrupt):
 * a TR whose destination, then whose source, is a hole. TR data carries
 * UDMA0.UMEMW 170 for writes, UDMA0.UMEMR 171 for reads (TRM SPRUJ52E
 * Table 5-72; the port per direction is the model's choice).
 */
#define SP_TARGET(t)    (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)        (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX        11
#define TISCI_TX        13
#define HOST_A72_2      12
#define MSG_BYTES       60
#define TISCI_AOP       (1U << 1)
#define TISCI_ACK       (1U << 1)
#define RM_RING_CFG     0x1110
#define TX_CH_CFG       0x1205
#define RX_CH_CFG       0x1215
#define PSIL_PAIR       0x1280
#define UDMAP_DEV       319
#define NAVSS_DEV       280
#define RINGACC_DEV     315
#define TX_VALID        0x4e1f
#define RX_VALID        0x5e1f
#define BCOPY           12
#define CQ              878
#define RCHANRT(c)      (0x34000000ULL + (c) * 0x1000)
#define TCHANRT(c)      (0x35000000ULL + (c) * 0x1000)
#define CTL_EN          (1U << 31)
#define RING_RT(r)      (0x3c000000ULL + (r) * 0x1000)
#define RING_FIFO(r)    (0x38000000ULL + (r) * 0x1000)
#define RING_OCC        0x18
#define FIFO_HEAD       0x000
#define FIFO_TAIL       0x200
#define RAM             0x80000000ULL
#define RING0_MEM       (RAM + 0x100000)
#define CQ_MEM          (RAM + 0x101000)
#define DESC            (RAM + 0x102000)
#define SRC             (RAM + 0x200000)
#define DST             (RAM + 0x300000)
#define TR_LEN          64

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], TISCI_AOP);
    return m;
}

static bool tisci(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    return ldl_le_p(&resp.b[4]) & TISCI_ACK;
}

static bool ring_cfg(QTestState *qts, uint16_t ring, uint64_t base)
{
    Msg m = msg(RM_RING_CFG);

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], RINGACC_DEV);
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], 16);
    m.b[28] = 1;                        /* mode: MESSAGE */
    m.b[29] = 1;                        /* size: 8-byte elements */
    return tisci(qts, &m);
}

static bool ch_cfg(QTestState *qts, bool tx)
{
    Msg m = msg(tx ? TX_CH_CFG : RX_CH_CFG);

    stl_le_p(&m.b[8], tx ? TX_VALID : RX_VALID);
    stw_le_p(&m.b[12], UDMAP_DEV);
    stw_le_p(&m.b[14], 0);
    if (tx) {
        m.b[20] = BCOPY;
        stw_le_p(&m.b[22], 4);
        stw_le_p(&m.b[25], CQ);
    } else {
        stw_le_p(&m.b[16], 4);
        stw_le_p(&m.b[18], CQ);
        m.b[30] = BCOPY;
    }
    m.b[33] = 3;
    return tisci(qts, &m);
}

static bool psil_pair(QTestState *qts)
{
    Msg m = msg(PSIL_PAIR);

    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], 0x1000);
    stl_le_p(&m.b[16], 0x9000);
    return tisci(qts, &m);
}

static void wait_occ(QTestState *qts, uint32_t ring, uint32_t occ)
{
    for (int i = 0; i < 500; i++) {
        if ((qtest_readl(qts, RING_RT(ring) + RING_OCC) & 0x1fffff) == occ) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_cmpuint(qtest_readl(qts, RING_RT(ring) + RING_OCC) & 0x1fffff,
                     ==, occ);
}

/* One type-15 TR of TR_LEN bytes, pushed on tchan 0's ring; completes on CQ */
static void udmap_copy(QTestState *qts, uint64_t src, uint64_t dst)
{
    uint8_t z[64 * 3 + 8] = { 0 };
    uint64_t t = DESC + 64;

    qtest_memwrite(qts, DESC, z, sizeof(z));
    qtest_writel(qts, DESC, 3U << 30);
    qtest_writel(qts, DESC + 4, (2U << 24) | 0x3fff);
    qtest_writel(qts, DESC + 8, CQ);
    qtest_writel(qts, DESC + 128, 0xff);
    qtest_writel(qts, t, 15 | (0x94U << 24));
    qtest_writew(qts, t + 4, TR_LEN);
    qtest_writew(qts, t + 6, 1);
    qtest_writeq(qts, t + 8, src);
    qtest_writel(qts, t + 16, TR_LEN);
    qtest_writew(qts, t + 20, 1);
    qtest_writew(qts, t + 22, 1);
    qtest_writel(qts, t + 36, TR_LEN);
    qtest_writeq(qts, t + 40, dst);
    qtest_writew(qts, t + 56, TR_LEN);
    qtest_writew(qts, t + 58, 1);
    qtest_writew(qts, t + 60, 1);
    qtest_writew(qts, t + 62, 1);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, DESC);
    wait_occ(qts, CQ, 1);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(CQ) + FIFO_HEAD + 0x1f8), ==,
                    DESC);
}

static void udmap_setup(QTestState *qts)
{
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    g_assert_true(ring_cfg(qts, 0, RING0_MEM));
    g_assert_true(ring_cfg(qts, CQ, CQ_MEM));
    g_assert_true(ch_cfg(qts, true));
    g_assert_true(ch_cfg(qts, false));
    g_assert_true(psil_pair(qts));
    qtest_writel(qts, RCHANRT(0), CTL_EN);
    qtest_writel(qts, TCHANRT(0), CTL_EN);
}

/*
 * A TR to a TRM block under the "fault" policy
 * (a slave error, MEMTX_ERROR) answers TRANSFER_ERR with CBA status 4
 * (data error): 0x41 for the write, 0xc1 for the read; no null error.
 */
static void test_udmap_cba4(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS
                                 " -global ti-j784s4.unmodelled-policy=fault");

    udmap_setup(qts);
    udmap_copy(qts, SRC, TRM_BLOCK);
    g_assert_cmphex(qtest_readb(qts, DESC + 128), ==, 0x41);
    udmap_copy(qts, TRM_BLOCK, DST);
    g_assert_cmphex(qtest_readb(qts, DESC + 128), ==, 0xc1);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    /* the default "log" policy: the block answers, status 0 */
    qtest_quit(qts);
    qts = qtest_init(MACHINE_ARGS);
    udmap_setup(qts);
    udmap_copy(qts, SRC, TRM_BLOCK);
    g_assert_cmphex(qtest_readb(qts, DESC + 128), ==, 0);
    qtest_quit(qts);
}

/* HW-VERIFY(bus): main UDMAP traffic (TR data and descriptors alike) leaves through port UDMA0.UMEMR (Route ID 171) for reads and UDMA0.UMEMW (170) for writes, never MEM0 168 or MEM1 169; the MCU UDMAP uses 3587 and 3586; TI: TRM SPRUJ52E Tables 5-72 and 5-75 list the ports with their Route IDs; which port carries what is not said; check: no direct check; closest observable: the ROUTEID field (DATA2 bits 27:16) of a CBASS null-error or firewall exception log after a UDMA transfer to a bad address on the EVM */
static void test_udmap_dma(void)
{
    g_autofree char *log = NULL, *text = NULL;
    QTestState *qts;
    int fd;

    fd = g_file_open_tmp("cbass-err-XXXXXX.log", &log, NULL);
    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf(MACHINE_ARGS " -d unimp,guest_errors -D %s", log);
    udmap_setup(qts);

    /* destination a hole: the TR's write is UMEMW's */
    udmap_copy(qts, SRC, HOLE_MAIN);
    /* TR response: TRANSFER_ERR, write, CBA 1 (decode error) */
    g_assert_cmphex(qtest_readb(qts, DESC + 128), ==, 0x11);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, HOLE_MAIN);
    /* PRIV_ID 0: NAVSS0_UDMAP_0 has no row in the Priv ID sheet */
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA2), ==,
                    170u << 16 | D2_WRITE | D2_PRIV);

    /* rearmed; source a hole: the TR's read is UMEMR's */
    qtest_writel(qts, MAIN_ERR + ENABLED, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    udmap_copy(qts, HOLE_MAIN2, DST);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 1);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA0), ==, HOLE_MAIN2);
    g_assert_cmphex(rd(qts, MAIN_ERR, DATA2), ==,
                    171u << 16 | D2_READ | D2_PRIV);
    g_assert_cmphex(qtest_readb(qts, DESC + 128), ==, 0x91);
    g_assert_cmphex(rd(qts, MCU_ERR, RAW), ==, 0);

    /*
     * A descriptor pointer and a ring base in a
     * hole are memory-only accesses, refused before the catch-all (no
     * null error); the UDMAP and the ring accelerator name the master in
     * their own guest_errors line, the ring's once.
     */
    qtest_writel(qts, MAIN_ERR + ENABLED, 1);
    qtest_writeq(qts, RING_FIFO(0) + FIFO_TAIL + 0x1f8, HOLE_MAIN);
    for (int i = 0; i < 50; i++) {
        g_usleep(1000);
        qtest_readl(qts, RING_RT(CQ) + RING_OCC);
    }
    g_assert_true(ring_cfg(qts, 5, HOLE_MAIN2));
    qtest_writeq(qts, RING_FIFO(5) + FIFO_TAIL + 0x1f8, 0x1234);
    qtest_writeq(qts, RING_FIFO(5) + FIFO_TAIL + 0x1f8, 0x5678);
    g_assert_cmphex(rd(qts, MAIN_ERR, RAW), ==, 0);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    {
        g_autofree char *want = g_strdup_printf(
            "NAVSS0_UDMAP_0 (route 171) reading 0x%" PRIx64,
            (uint64_t)HOLE_MAIN);
        g_autofree char *ring = g_strdup_printf(
            "ring 5: bus error writing ring memory at 0x%" PRIx64
            " by NAVSS0_RINGACC_0 RINGACC0.DST (route 200)",
            (uint64_t)HOLE_MAIN2);
        const char *p = strstr(text, ring);

        if (!strstr(text, want) || !p) {
            g_printerr("log:\n%s\n", text);
        }
        g_assert_nonnull(strstr(text, want));
        g_assert_nonnull(p);
        g_assert_null(strstr(p + 1, "ring 5: bus error"));
    }
    if (!strstr(text, "UDMA0.UMEMR (route 171)")) {
        g_printerr("log:\n%s\n", text);
    }
    g_assert_nonnull(strstr(text, "null-err MAIN_CBASS0_ERR] by dma "
                            "NAVSS0_UDMAP_0 UDMA0.UMEMW (route 170)"));
    g_assert_nonnull(strstr(text, "null-err MAIN_CBASS0_ERR] by dma "
                            "NAVSS0_UDMAP_0 UDMA0.UMEMR (route 171)"));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cbass-err/reset", test_reset);
    qtest_add_func("/ti-k3-cbass-err/capture", test_capture);
    qtest_add_func("/ti-k3-cbass-err/domains", test_domains);
    qtest_add_func("/ti-k3-cbass-err/sdhci-dma", test_sdhci_dma);
    qtest_add_func("/ti-k3-cbass-err/udmap-dma", test_udmap_dma);
    qtest_add_func("/ti-k3-cbass-err/udmap-cba4", test_udmap_cba4);
    qtest_add_func("/ti-k3-cbass-err/sdhci-adma", test_sdhci_adma);
    return g_test_run();
}
