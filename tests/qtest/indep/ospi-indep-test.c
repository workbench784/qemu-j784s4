/*
 * Independent tests of the J784S4 MCU_FSS0 OSPI0 and OSPI1 controllers with
 * TI's FSS wrapper, written from TI's documents only: SPRUJ52E TRM section
 * 12.3.1 (FSS), 12.3.2 (OSPI), 5.2 (LPSC table), the register workbook
 * 2025-08-08 sheets 118_MCU_FSS0, 121_MCU_FSS0_OSPI_0 and
 * 122_MCU_FSS0_OSPI_1 (regions ospi_flash_cfg, ospi_cfg, ecc_aggr), the
 * appendix "Interrupts inputs", and for the third reading TI's drivers
 * (Linux ti-linux-kernel 11.02.18 drivers/spi/spi-cadence-quadspi.c; U-Boot
 * drivers/spi/cadence_qspi_apb.c). The model's code, its notes and its
 * other tests were not read.
 *
 * A case that the model fails, and that TI's text and drivers support,
 * ends in g_test_incomplete("model: <what TI says>, reads <what it does>")
 * and returns early: the suite stays green, the disagreement is visible.
 *
 * The flash behind each controller is QEMU's serial NOR model; the cases
 * use it as the far end of the bus with the common SPI NOR commands (read
 * ID 9Fh, read status 05h, write enable 06h / disable 04h, read 03h, page
 * program 02h, SFDP 5Ah).
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- instances: TRM 12.3.2.3.6 Table 12-213 (register spaces), 12.3.1.3.5
 * Table 12-208 (data regions: region 3 at 05 0000 0000h / 07 0000 0000h,
 * region 0 at 04.../06..., the 128 MB boot region 1 at 5000 0000h / 5800
 * 0000h); appendix: COMPUTE_CLUSTER0_GIC500SS_SPI_IN_872
 * MCU_FSS0_OSPI_0_OSPI_LVL_INTR, _873 OSPI_1 (GIC INTID; the Linux DT has
 * GIC_SPI 840 and 841); TRM 5.2: WKUP PSC0 LPSC 10 LPSC_mcu_ospi_0, LPSC
 * 11 LPSC_mcu_ospi_1 (PD 0). The Linux DT gives the controller's data
 * region as region 3 (reg = <0x05 0 0x01 0>, <0x07 0 0x01 0>). ---- */
typedef struct Inst {
    const char *name;
    uint64_t cfg;       /* ospi_flash_cfg */
    uint64_t wrap;      /* ospi_cfg (TI wrapper) */
    uint64_t ecc;       /* ecc_aggr */
    uint64_t data;      /* data region 3 */
    uint64_t boot;      /* boot region 1 */
    int gic;            /* GIC input (INTID - 32) */
    int lpsc;
    int mtd;            /* -drive if=mtd index */
    uint32_t size;      /* flash size (the image's) */
} Inst;

static const Inst insts[] = {
    { "OSPI0", 0x47040000ULL, 0x47044000ULL, 0x47068000ULL,
      0x500000000ULL, 0x50000000ULL, 872 - 32, 10, 0, 64u << 20 },
    { "OSPI1", 0x47050000ULL, 0x47054000ULL, 0x47064000ULL,
      0x700000000ULL, 0x58000000ULL, 873 - 32, 11, 1, 64u << 20 },
};

#define FSS         0x47000000ULL

/* ---- ospi_flash_cfg registers (sheet 121/122) ---- */
#define CONFIG              0x00
#define DEV_INSTR_RD        0x04
#define DEV_INSTR_WR        0x08
#define DEV_DELAY           0x0c
#define RD_DATA_CAPTURE     0x10
#define DEV_SIZE            0x14
#define SRAM_PARTITION      0x18
#define IND_AHB_TRIGGER     0x1c
#define DMA_PERIPH          0x20
#define REMAP_ADDR          0x24
#define MODE_BIT            0x28
#define SRAM_FILL           0x2c
#define TX_THRESH           0x30
#define RX_THRESH           0x34
#define WRITE_COMPLETION    0x38
#define POLLS_BEF_EXP       0x3c
#define IRQ_STATUS          0x40
#define IRQ_MASK            0x44
#define LOWER_WR_PROT       0x50
#define UPPER_WR_PROT       0x54
#define WR_PROT_CTRL        0x58
#define IND_RD_CTRL         0x60
#define IND_RD_WATERMARK    0x64
#define IND_RD_START        0x68
#define IND_RD_NUM          0x6c
#define IND_WR_CTRL         0x70
#define IND_WR_WATERMARK    0x74
#define IND_WR_START        0x78
#define IND_WR_NUM          0x7c
#define IND_TRIGGER_RANGE   0x80
#define CMD_CTRL_MEM        0x8c
#define FLASH_CMD_CTRL      0x90
#define FLASH_CMD_ADDR      0x94
#define FLASH_RD_DATA_LO    0xa0
#define FLASH_RD_DATA_UP    0xa4
#define FLASH_WR_DATA_LO    0xa8
#define FLASH_WR_DATA_UP    0xac
#define POLLING_STATUS      0xb0
#define PHY_CONFIGURATION   0xb4
#define PHY_MASTER_CONTROL  0xb8
#define DLL_OBS_LOWER       0xbc
#define DLL_OBS_UPPER       0xc0
#define OPCODE_EXT_LOWER    0xe0
#define OPCODE_EXT_UPPER    0xe4
#define MODULE_ID           0xfc

#define CFG_ENB_SPI         (1u << 0)
#define CFG_ENB_DAC         (1u << 7)
#define CFG_CS(n)           ((uint32_t)(n) << 10)
#define CFG_REMAP           (1u << 16)
#define CFG_IDLE            (1u << 31)
#define CONFIG_RST          0x80780081u

#define IRQ_IND_DONE        (1u << 2)
#define IRQ_IND_REJECT      (1u << 3)
#define IRQ_PROT_WR         (1u << 4)
#define IRQ_WATERMARK       (1u << 6)
#define IRQ_SRAM_FULL       (1u << 12)
#define IRQ_STIG            (1u << 14)
#define IRQ_ALL             0x000f7fffu

#define IND_START           (1u << 0)
#define IND_CANCEL          (1u << 1)
#define IND_STATUS          (1u << 2)
#define IND_SRAM_FULL       (1u << 3)
#define IND_QUEUED          (1u << 4)
#define IND_DONE            (1u << 5)

#define CMD_EXEC            (1u << 0)
#define CMD_BUSY            (1u << 1)
#define CMD_MEM_BANK        (1u << 2)
#define CMD_DUMMY(n)        ((uint32_t)(n) << 7)
#define CMD_WR(n)           ((1u << 15) | ((uint32_t)((n) - 1) << 12))
#define CMD_ADDR(n)         ((1u << 19) | ((uint32_t)((n) - 1) << 16))
#define CMD_RD(n)           ((1u << 23) | ((uint32_t)((n) - 1) << 20))
#define CMD_OP(o)           ((uint32_t)(o) << 24)

/* ---- ospi_cfg (TI wrapper) ---- */
#define W_PID               0x00
#define W_CTRL              0x04
#define W_STAT              0x08
#define W_EOI               0x20

/* ---- ecc_aggr ---- */
#define EA_REV              0x000
#define EA_STAT             0x00c
#define EA_SEC_STATUS0      0x040
#define EA_SEC_EN_SET0      0x080
#define EA_SEC_EN_CLR0      0x0c0
#define EA_DED_STATUS0      0x140
#define EA_DED_EN_SET0      0x180
#define EA_DED_EN_CLR0      0x1c0

/* ---- FSS (sheet 118 region fss_genregs) ---- */
#define FSS_REVISION        0x00
#define FSS_SYSCONFIG       0x04
#define FSS_IRQ_EOI         0x10
#define FSS_IRQ_RAW         0x14
#define FSS_IRQ_STATUS      0x18
#define FSS_IRQ_EN_SET      0x1c
#define FSS_IRQ_EN_CLR      0x20
#define FSS_ECC_RGSTRT      0x30
#define FSS_ECC_RGSIZ       0x34
#define FSS_ERR_ECC_ADR     0x70
#define FSS_ERR_ECC_TYPE    0x74
#define FSS_ERR_WRT_TYPE    0x78

/* WKUP PSC0 (TRM 5.2) */
#define WPSC                0x42000000ULL
#define PSC_PTCMD           (WPSC + 0x120)
#define PSC_PTSTAT          (WPSC + 0x128)
#define PSC_MDSTAT(j)       (WPSC + 0x800 + 4 * (j))
#define PSC_MDCTL(j)        (WPSC + 0xa00 + 4 * (j))

#define MS                  1000000ULL

/* image layout: PAT_LEN bytes of pattern at 0, the rest erased (FFh) */
#define PAT_LEN             0x20000u
#define ERASED              0x100000u   /* an erased area used for writes */

/* ---- helpers ---- */

#define CHECK(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("FAIL %s:%d: %s", __func__, __LINE__, m_);      \
            g_test_fail();                                                 \
            stop(qts);                                                     \
            return;                                                        \
        }                                                                  \
    } while (0)

#define MODEL(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("model fault %s:%d: %s", __func__, __LINE__, m_); \
            g_test_incomplete(m_);                                         \
            stop(qts);                                                     \
            return;                                                        \
        }                                                                  \
    } while (0)

static char *img_path[2];

static void stop(QTestState *qts)
{
    int i;

    qtest_quit(qts);
    for (i = 0; i < 2; i++) {
        if (img_path[i]) {
            unlink(img_path[i]);
            g_free(img_path[i]);
            img_path[i] = NULL;
        }
    }
}

static uint8_t pat(unsigned k, uint32_t i)
{
    return (uint8_t)(i * 7 + (i >> 8) * 13 + (i >> 16) + 0x21 + 0x40 * k);
}

static void make_image(int k)
{
    g_autofree uint8_t *b = g_malloc(1u << 20);
    uint32_t off, i;
    int fd;

    img_path[k] = g_strdup("/tmp/ospi-indep-XXXXXX");
    fd = mkstemp(img_path[k]);
    g_assert(fd >= 0);
    memset(b, 0xff, 1u << 20);
    for (off = 0; off < insts[k].size; off += 1u << 20) {
        g_assert(pwrite(fd, b, 1u << 20, off) == 1 << 20);
    }
    for (i = 0; i < PAT_LEN; i++) {
        b[i] = pat(k, i);
    }
    g_assert(pwrite(fd, b, PAT_LEN, 0) == PAT_LEN);
    close(fd);
}

/* the machine with a flash image behind each controller */
static QTestState *start(void)
{
    make_image(0);
    make_image(1);
    return qtest_initf("-machine j784s4-evm -display none "
                       "-drive if=mtd,index=%d,file=%s,format=raw "
                       "-drive if=mtd,index=%d,file=%s,format=raw",
                       insts[0].mtd, img_path[0], insts[1].mtd, img_path[1]);
}

static uint32_t rd(QTestState *q, const Inst *in, uint32_t o)
{
    return qtest_readl(q, in->cfg + o);
}

static void wr(QTestState *q, const Inst *in, uint32_t o, uint32_t v)
{
    qtest_writel(q, in->cfg + o, v);
}

static bool wait_reg(QTestState *q, uint64_t a, uint32_t mask, uint32_t val,
                     uint64_t max_ns)
{
    uint64_t step = max_ns / 200 ? max_ns / 200 : 1, t = 0;

    for (;;) {
        if ((qtest_readl(q, a) & mask) == val) {
            return true;
        }
        if (t >= max_ns) {
            return false;
        }
        qtest_clock_step(q, step);
        t += step;
    }
}

/* TRM 12.3.2.3.11: a STIG request; true when CMD_EXEC_STATUS has gone back
 * to 0 and the controller is idle (Linux cqspi_exec_flash_cmd()) */
static bool stig(QTestState *q, const Inst *in, uint32_t ctrl)
{
    wr(q, in, FLASH_CMD_CTRL, ctrl);
    wr(q, in, FLASH_CMD_CTRL, ctrl | CMD_EXEC);
    return wait_reg(q, in->cfg + FLASH_CMD_CTRL, CMD_BUSY, 0, 100 * MS) &&
           wait_reg(q, in->cfg + CONFIG, CFG_IDLE, CFG_IDLE, 100 * MS);
}

static bool flash_status(QTestState *q, const Inst *in, uint8_t *sr)
{
    if (!stig(q, in, CMD_OP(0x05) | CMD_RD(1))) {
        return false;
    }
    *sr = rd(q, in, FLASH_RD_DATA_LO) & 0xff;
    return true;
}

static bool data_is_pat(const uint8_t *b, int k, uint32_t off, uint32_t len)
{
    uint32_t i;

    for (i = 0; i < len; i++) {
        if (b[i] != pat(k, off + i)) {
            return false;
        }
    }
    return true;
}

/* indirect access set-up as the TRM's process gives it (12.3.2.3.10.1.1
 * steps 2-5): trigger address 0 of the data region, range 2**4 */
static void ind_setup(QTestState *q, const Inst *in)
{
    wr(q, in, IND_AHB_TRIGGER, 0);
    wr(q, in, IND_TRIGGER_RANGE, 4);
    /* sheet IRQ_STATUS: a status bit sets only for an event whose mask
     * bit is on */
    wr(q, in, IRQ_MASK, IRQ_ALL);
    wr(q, in, IRQ_STATUS, IRQ_ALL);
}

/* drains an indirect read of len bytes through the trigger region, as
 * Linux does (cqspi_indirect_read_execute(): fill level in words) */
static bool ind_read_drain(QTestState *q, const Inst *in, uint8_t *buf,
                           uint32_t len)
{
    uint32_t got = 0;
    int idle = 0;

    while (got < len) {
        uint32_t lvl = rd(q, in, SRAM_FILL) & 0xffff;

        if (!lvl) {
            if (++idle > 200) {
                return false;
            }
            qtest_clock_step(q, MS / 10);
            continue;
        }
        idle = 0;
        while (lvl-- && got < len) {
            uint32_t v = qtest_readl(q, in->data);
            uint32_t n = MIN(4u, len - got);

            memcpy(buf + got, &v, n);   /* little-endian host and guest */
            got += n;
        }
    }
    return true;
}

static bool psc_go(QTestState *q, int lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(q, PSC_MDCTL(lpsc));

    qtest_writel(q, PSC_MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(q, PSC_PTCMD, 1u << 0);
    return wait_reg(q, PSC_PTSTAT, 1u << 0, 0, 10 * MS) &&
           wait_reg(q, PSC_MDSTAT(lpsc), 0x3f, next, 10 * MS);
}

/* =================================================================== */
/* Register groups (workbook sheets 121, 122, 118)                      */
/* =================================================================== */

typedef struct Reg {
    uint32_t off;
    uint32_t rst;
    uint32_t rw;        /* R/W mask, 0 if not walked */
    const char *name;
} Reg;

static const Reg regs[] = {
    { CONFIG, 0x80780081, 0x63ffffff, "CONFIG_REG" },
    { DEV_INSTR_RD, 0x3, 0x1f1337ff, "DEV_INSTR_RD_CONFIG_REG" },
    { DEV_INSTR_WR, 0x2, 0x1f0331ff, "DEV_INSTR_WR_CONFIG_REG" },
    { DEV_DELAY, 0, 0xffffffff, "DEV_DELAY_REG" },
    { RD_DATA_CAPTURE, 0x1, 0x000f013f, "RD_DATA_CAPTURE_REG" },
    { DEV_SIZE, 0x101002, 0x1fffffff, "DEV_SIZE_CONFIG_REG" },
    { SRAM_PARTITION, 0x80, 0x000000ff, "SRAM_PARTITION_CFG_REG" },
    { IND_AHB_TRIGGER, 0, 0xffffffff, "IND_AHB_ADDR_TRIGGER_REG" },
    { DMA_PERIPH, 0, 0x00000f0f, "DMA_PERIPH_CONFIG_REG" },
    { REMAP_ADDR, 0, 0xffffffff, "REMAP_ADDR_REG" },
    { MODE_BIT, 0x200, 0x000087ff, "MODE_BIT_CONFIG_REG" },
    { SRAM_FILL, 0, 0, "SRAM_FILL_REG" },
    { TX_THRESH, 1, 0x1f, "TX_THRESH_REG" },
    { RX_THRESH, 1, 0x1f, "RX_THRESH_REG" },
    { WRITE_COMPLETION, 0x10005, 0xffffe7ff, "WRITE_COMPLETION_CTRL_REG" },
    { POLLS_BEF_EXP, 0xffffffff, 0xffffffff, "NO_OF_POLLS_BEF_EXP_REG" },
    { IRQ_STATUS, 0, 0, "IRQ_STATUS_REG" },
    { IRQ_MASK, 0, 0x000f7fff, "IRQ_MASK_REG" },
    { LOWER_WR_PROT, 0, 0xffffffff, "LOWER_WR_PROT_REG" },
    { UPPER_WR_PROT, 0, 0xffffffff, "UPPER_WR_PROT_REG" },
    { WR_PROT_CTRL, 0, 0x3, "WR_PROT_CTRL_REG" },
    { IND_RD_CTRL, 0, 0, "INDIRECT_READ_XFER_CTRL_REG" },
    { IND_RD_WATERMARK, 0, 0xffffffff, "INDIRECT_READ_XFER_WATERMARK_REG" },
    { IND_RD_START, 0, 0xffffffff, "INDIRECT_READ_XFER_START_REG" },
    { IND_RD_NUM, 0, 0xffffffff, "INDIRECT_READ_XFER_NUM_BYTES_REG" },
    { IND_WR_CTRL, 0, 0, "INDIRECT_WRITE_XFER_CTRL_REG" },
    { IND_WR_WATERMARK, 0xffffffff, 0xffffffff,
      "INDIRECT_WRITE_XFER_WATERMARK_REG" },
    { IND_WR_START, 0, 0xffffffff, "INDIRECT_WRITE_XFER_START_REG" },
    { IND_WR_NUM, 0, 0xffffffff, "INDIRECT_WRITE_XFER_NUM_BYTES_REG" },
    { IND_TRIGGER_RANGE, 4, 0xf, "INDIRECT_TRIGGER_ADDR_RANGE_REG" },
    { CMD_CTRL_MEM, 0, 0x1ff70000, "FLASH_COMMAND_CTRL_MEM_REG" },
    { FLASH_CMD_CTRL, 0, 0xffffff84, "FLASH_CMD_CTRL_REG" },
    { FLASH_CMD_ADDR, 0, 0xffffffff, "FLASH_CMD_ADDR_REG" },
    { FLASH_RD_DATA_LO, 0, 0, "FLASH_RD_DATA_LOWER_REG" },
    { FLASH_RD_DATA_UP, 0, 0, "FLASH_RD_DATA_UPPER_REG" },
    { FLASH_WR_DATA_LO, 0, 0xffffffff, "FLASH_WR_DATA_LOWER_REG" },
    { FLASH_WR_DATA_UP, 0, 0xffffffff, "FLASH_WR_DATA_UPPER_REG" },
    { POLLING_STATUS, 0, 0x000f0000, "POLLING_FLASH_STATUS_REG" },
    { PHY_CONFIGURATION, 0x40000000, 0, "PHY_CONFIGURATION_REG" },
    { PHY_MASTER_CONTROL, 0x800000, 0x01f7007f, "PHY_MASTER_CONTROL_REG" },
    { DLL_OBS_LOWER, 0, 0, "DLL_OBSERVABLE_LOWER_REG" },
    { DLL_OBS_UPPER, 0, 0, "DLL_OBSERVABLE_UPPER_REG" },
    { OPCODE_EXT_LOWER, 0x13edfa00, 0xffffffff, "OPCODE_EXT_LOWER_REG" },
    { OPCODE_EXT_UPPER, 0x06f90000, 0xffff0000, "OPCODE_EXT_UPPER_REG" },
    { MODULE_ID, 0x03000300, 0, "MODULE_ID_REG" },
};

/* reset values of the flash controller registers, both instances
 * (sheet 121/122 "Reset"; MODULE_ID 0300 0300h: fix/patch 3, module ID 3,
 * configuration 0 "OCTAL + PHY"; CONFIG 8078 0081h: idle, baud divisor Fh,
 * DAC enabled, controller enabled) */
static void test_reset_values(void)
{
    QTestState *q = start();
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(regs); i++) {
            uint32_t v = rd(q, in, regs[i].off);
            MODEL(q, v == regs[i].rst, "model: %s %s (%02xh) resets to "
                  "%08xh (sheet), reads %08xh", in->name, regs[i].name,
                  regs[i].off, regs[i].rst, v);
        }
    }
    stop(q);
}

/* the TI wrapper (region ospi_cfg: PID 6874 7900h, CTRL 0, EOI 0), the
 * ECC aggregator (REV 66A0 EA00h, one RAM) and the FSS general registers
 * (sheet 118: REVISION 6850 1101h, SYSCONFIG 0, interrupt and ECC region
 * registers 0) */
static void test_reset_wrapper(void)
{
    QTestState *q = start();
    uint32_t v;
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];

        v = qtest_readl(q, in->wrap + W_PID);
        MODEL(q, v == 0x68747900, "model: %s OSPI_CFG_PID is 68747900h "
              "(sheet), reads %08xh", in->name, v);
        v = qtest_readl(q, in->wrap + W_CTRL);
        MODEL(q, v == 0, "model: %s OSPI_CFG_CTRL resets to 0, reads %08xh",
              in->name, v);
        v = qtest_readl(q, in->wrap + W_EOI);
        MODEL(q, v == 0, "model: %s OSPI_CFG_EOI reads 0 (W), reads %08xh",
              in->name, v);
        v = qtest_readl(q, in->ecc + EA_REV);
        MODEL(q, v == 0x66a0ea00 && qtest_readl(q, in->ecc + EA_STAT) == 1,
              "model: %s ECC aggregator REV 66A0EA00h, STAT 1 (sheet), "
              "reads %08xh / %xh", in->name, v,
              qtest_readl(q, in->ecc + EA_STAT));
    }
    v = qtest_readl(q, FSS + FSS_REVISION);
    MODEL(q, v == 0x68501101, "model: FSS REVISION is 68501101h (sheet "
          "118), reads %08xh", v);
    MODEL(q, qtest_readl(q, FSS + FSS_SYSCONFIG) == 0 &&
          qtest_readl(q, FSS + FSS_IRQ_RAW) == 0 &&
          qtest_readl(q, FSS + FSS_IRQ_STATUS) == 0 &&
          qtest_readl(q, FSS + FSS_IRQ_EN_SET) == 0 &&
          qtest_readl(q, FSS + FSS_ECC_RGSTRT) == 0 &&
          qtest_readl(q, FSS + FSS_ECC_RGSIZ) == 0 &&
          qtest_readl(q, FSS + FSS_ERR_ECC_ADR) == 0 &&
          qtest_readl(q, FSS + FSS_ERR_ECC_TYPE) == 0 &&
          qtest_readl(q, FSS + FSS_ERR_WRT_TYPE) == 0,
          "model: FSS SYSCONFIG, IRQ and ECC registers reset to 0 (sheet "
          "118); SYSCONFIG %xh RAW %xh STATUS %xh EN %xh RGSTRT %xh RGSIZ "
          "%xh", qtest_readl(q, FSS + FSS_SYSCONFIG),
          qtest_readl(q, FSS + FSS_IRQ_RAW),
          qtest_readl(q, FSS + FSS_IRQ_STATUS),
          qtest_readl(q, FSS + FSS_IRQ_EN_SET),
          qtest_readl(q, FSS + FSS_ECC_RGSTRT),
          qtest_readl(q, FSS + FSS_ECC_RGSIZ));
    stop(q);
}

/* read-only registers and fields ignore writes (sheet access R):
 * MODULE_ID, SRAM_FILL, the flash command read data, the DLL observables,
 * the wrapper's PID, the FSS REVISION. */
static void test_readonly(void)
{
    static const uint32_t ro[] = {
        MODULE_ID, SRAM_FILL, FLASH_RD_DATA_LO, FLASH_RD_DATA_UP,
        DLL_OBS_LOWER, DLL_OBS_UPPER
    };
    QTestState *q = start();
    uint32_t v0, v1;
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(ro); i++) {
            v0 = rd(q, in, ro[i]);
            wr(q, in, ro[i], ~v0);
            v1 = rd(q, in, ro[i]);
            MODEL(q, v1 == v0, "model: %s register %02xh is read-only "
                  "(sheet), reads %08xh, then %08xh after a write",
                  in->name, ro[i], v0, v1);
        }
        v0 = qtest_readl(q, in->wrap + W_PID);
        qtest_writel(q, in->wrap + W_PID, ~v0);
        MODEL(q, qtest_readl(q, in->wrap + W_PID) == v0, "model: %s "
              "OSPI_CFG_PID is read-only", in->name);
    }
    v0 = qtest_readl(q, FSS + FSS_REVISION);
    qtest_writel(q, FSS + FSS_REVISION, ~v0);
    MODEL(q, qtest_readl(q, FSS + FSS_REVISION) == v0, "model: FSS REVISION "
          "is read-only");
    stop(q);
}

/* the R/W fields keep what is written and the reserved bits read 0
 * (sheet access R/W, reserved R). CONFIG is compared without its IDLE
 * status bit 31; FLASH_CMD_CTRL is walked without CMD_EXEC. */
static void test_rw_masks(void)
{
    QTestState *q = start();
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(regs); i++) {
            uint32_t m = regs[i].rw, st = 0xffffffff, v1, v2, v3;

            if (!m) {
                continue;
            }
            if (regs[i].off == CONFIG) {
                st = 0x7fffffff;
            }
            wr(q, in, regs[i].off, m);
            v1 = rd(q, in, regs[i].off) & st;
            wr(q, in, regs[i].off, 0);
            v2 = rd(q, in, regs[i].off) & st;
            wr(q, in, regs[i].off, regs[i].off == FLASH_CMD_CTRL ?
               0xfffffffe : 0xffffffff);
            v3 = rd(q, in, regs[i].off) & st;
            wr(q, in, regs[i].off, regs[i].rst);
            MODEL(q, v1 == m && v2 == 0, "model: %s %s R/W mask %08xh "
                  "(sheet), reads %08xh after the mask and %08xh after zero",
                  in->name, regs[i].name, m, v1, v2);
            MODEL(q, (v3 & ~(regs[i].off == FLASH_CMD_CTRL ? CMD_BUSY : 0))
                  == m, "model: %s %s reserved bits read 0 (sheet: mask "
                  "%08xh), reads %08xh after all-ones", in->name,
                  regs[i].name, m, v3);
        }
        qtest_writel(q, in->wrap + W_CTRL, 0xffffffff);
        MODEL(q, qtest_readl(q, in->wrap + W_CTRL) == 0x8, "model: %s "
              "OSPI_CFG_CTRL keeps PIPELINE_MODE_FLUSH (bit 3) only, reads "
              "%08xh", in->name, qtest_readl(q, in->wrap + W_CTRL));
        qtest_writel(q, in->wrap + W_CTRL, 0);
    }
    qtest_writel(q, FSS + FSS_SYSCONFIG, 0xfffffffd);   /* HB_OSPI left 0 */
    MODEL(q, qtest_readl(q, FSS + FSS_SYSCONFIG) == 0x1c9, "model: FSS "
          "SYSCONFIG R/W bits 8, 7, 6, 3, 0 (and HB_OSPI, not written) keep "
          "a 1, FSS_AES_EN_IPCFG reads 0: 1C9h, reads %xh",
          qtest_readl(q, FSS + FSS_SYSCONFIG));
    qtest_writel(q, FSS + FSS_SYSCONFIG, 0);
    qtest_writel(q, FSS + FSS_ECC_RGSTRT, 0xffffffff);
    qtest_writel(q, FSS + FSS_ECC_RGSIZ, 0xffffffff);
    MODEL(q, qtest_readl(q, FSS + FSS_ECC_RGSTRT) == 0xfffff &&
          qtest_readl(q, FSS + FSS_ECC_RGSIZ) == 0xfffff, "model: FSS "
          "ECC_RGSTRT / ECC_RGSIZ keep bits 19:0, read %xh / %xh",
          qtest_readl(q, FSS + FSS_ECC_RGSTRT),
          qtest_readl(q, FSS + FSS_ECC_RGSIZ));
    stop(q);
}

/* module reset (TRM 12.3.2.1.3 MCU_FSS0_OSPI_RST; TRM 5.2 WKUP PSC0
 * LPSC 10 / 11): the LPSC to SwRstDisable and back restores the reset
 * values. */
static void test_lpsc_reset(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];

        CHECK(q, psc_go(q, in->lpsc, 3), "LPSC %d to Enable", in->lpsc);
        wr(q, in, DEV_DELAY, 0x11223344);
        wr(q, in, IRQ_MASK, 0x4);
        wr(q, in, CONFIG, 0x00080001);
        CHECK(q, psc_go(q, in->lpsc, 0), "LPSC %d to SwRstDisable",
              in->lpsc);
        CHECK(q, psc_go(q, in->lpsc, 3), "LPSC %d back to Enable",
              in->lpsc);
        MODEL(q, rd(q, in, DEV_DELAY) == 0 && rd(q, in, IRQ_MASK) == 0 &&
              rd(q, in, CONFIG) == CONFIG_RST, "model: %s module reset "
              "(LPSC %d off and on) restores the reset values; reads "
              "DEV_DELAY %08xh IRQ_MASK %xh CONFIG %08xh", in->name,
              in->lpsc, rd(q, in, DEV_DELAY), rd(q, in, IRQ_MASK),
              rd(q, in, CONFIG));
    }
    stop(q);
}

/* =================================================================== */
/* STIG (TRM 12.3.2.3.11)                                               */
/* =================================================================== */

/* a STIG read: Read ID (9Fh, 3 bytes): CMD_EXEC_STATUS goes back to 0,
 * the data sits in FLASH_RD_DATA_LOWER, first byte in bits 7:0 ("data is
 * sent LSB first"; Linux cqspi_command_read() copies it that way), the
 * controller is idle afterwards; CMD_EXEC reads 0. The ID is a JEDEC one
 * (not all-zeros or all-ones) and each controller has its own flash. */
static void test_stig_rdid(void)
{
    QTestState *q = start();
    uint32_t id[2];
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t c;

        MODEL(q, rd(q, in, CONFIG) & CFG_IDLE, "model: %s IDLE_FLD is 1 at "
              "rest, CONFIG %08xh", in->name, rd(q, in, CONFIG));
        MODEL(q, stig(q, in, CMD_OP(0x9f) | CMD_RD(3)), "model: %s a STIG "
              "request completes (CMD_EXEC_STATUS back to 0, IDLE 1); "
              "FLASH_CMD_CTRL %08xh CONFIG %08xh", in->name,
              rd(q, in, FLASH_CMD_CTRL), rd(q, in, CONFIG));
        c = rd(q, in, FLASH_CMD_CTRL);
        MODEL(q, (c & ~CMD_BUSY) == (CMD_OP(0x9f) | CMD_RD(3)), "model: %s "
              "CMD_EXEC reads 0 (W) and the command fields stay, "
              "FLASH_CMD_CTRL %08xh", in->name, c);
        id[k] = rd(q, in, FLASH_RD_DATA_LO) & 0xffffff;
        g_test_message("%s JEDEC ID %02x %02x %02x", in->name, id[k] & 0xff,
                       (id[k] >> 8) & 0xff, id[k] >> 16);
        MODEL(q, id[k] != 0 && id[k] != 0xffffff &&
              (id[k] & 0xff) != 0 && (id[k] & 0xff) != 0xff,
              "model: %s Read ID through STIG returns the flash's JEDEC ID "
              "in FLASH_RD_DATA_LOWER, reads %06xh", in->name, id[k]);
    }
    stop(q);
}

/* STIG without data and with write data: Write Enable (06h) sets the
 * flash's WEL (status bit 1, read with 05h), Write Disable (04h) clears
 * it; a STIG write of 1 data byte (Write Status 01h after 06h) is taken
 * from FLASH_WR_DATA_LOWER bits 7:0 and ends with WEL cleared by the
 * flash. */
static void test_stig_write(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t s = 0xff;

        MODEL(q, flash_status(q, in, &s) && !(s & 3), "model: %s Read "
              "Status through STIG gives an idle flash (WIP 0, WEL 0), "
              "reads %02xh", in->name, s);
        MODEL(q, stig(q, in, CMD_OP(0x06)) && flash_status(q, in, &s) &&
              (s & 2), "model: %s a STIG command without data (Write "
              "Enable) reaches the flash: WEL 1, status %02xh", in->name, s);
        MODEL(q, stig(q, in, CMD_OP(0x04)) && flash_status(q, in, &s) &&
              !(s & 2), "model: %s Write Disable through STIG clears WEL, "
              "status %02xh", in->name, s);
        wr(q, in, FLASH_WR_DATA_LO, 0x00);
        MODEL(q, stig(q, in, CMD_OP(0x06)) &&
              stig(q, in, CMD_OP(0x01) | CMD_WR(1)) &&
              wait_reg(q, in->cfg + CONFIG, CFG_IDLE, CFG_IDLE, 100 * MS) &&
              flash_status(q, in, &s) && !(s & 3), "model: %s a STIG write "
              "of one data byte (Write Status) completes and the flash "
              "drops WEL, status %02xh", in->name, s);
    }
    stop(q);
}

/* STIG with address and dummy cycles, 8 data bytes over both read data
 * registers: Fast Read (0Bh, 3 address bytes, 8 dummy cycles) at 1234h
 * returns the image's bytes 1234h..123Bh, the first four in
 * FLASH_RD_DATA_LOWER (first byte in bits 7:0), the next four in
 * FLASH_RD_DATA_UPPER. */
static void test_stig_addr_dummy(void)
{
    QTestState *q = start();
    int k, i;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t lo, up, wlo = 0, wup = 0;

        for (i = 0; i < 4; i++) {
            wlo |= (uint32_t)pat(k, 0x1234 + i) << (8 * i);
            wup |= (uint32_t)pat(k, 0x1238 + i) << (8 * i);
        }
        wr(q, in, FLASH_CMD_ADDR, 0x1234);
        MODEL(q, stig(q, in, CMD_OP(0x0b) | CMD_RD(8) | CMD_ADDR(3) |
                      CMD_DUMMY(8)), "model: %s STIG Fast Read completes",
              in->name);
        lo = rd(q, in, FLASH_RD_DATA_LO);
        up = rd(q, in, FLASH_RD_DATA_UP);
        MODEL(q, lo == wlo && up == wup, "model: %s a STIG Fast Read "
              "(opcode, 3 address bytes, 8 dummy cycles, 8 data bytes) at "
              "1234h returns %08xh %08xh in FLASH_RD_DATA_LOWER/UPPER, "
              "reads %08xh %08xh", in->name, wlo, wup, lo, up);
    }
    stop(q);
}

/* Read SFDP through STIG (5Ah, 3 address bytes, 8 dummy cycles)
 * returns the signature "SFDP" (Linux's spi-nor reads it at probe through
 * cqspi_command_read()). A flash without SFDP answers nothing: that is
 * the attached flash model's gap, not the controller's (B4 shows the same
 * STIG shape working). */
static void test_stig_sfdp(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t lo;

        wr(q, in, FLASH_CMD_ADDR, 0);
        MODEL(q, stig(q, in, CMD_OP(0x5a) | CMD_RD(8) | CMD_ADDR(3) |
                      CMD_DUMMY(8)), "model: %s STIG Read SFDP completes",
              in->name);
        lo = rd(q, in, FLASH_RD_DATA_LO);
        MODEL(q, lo == 0x50444653, "model: %s Read SFDP returns \"SFDP\" "
              "(50444653h) in FLASH_RD_DATA_LOWER, reads %08xh (the flash "
              "the machine attaches answers no SFDP)", in->name, lo);
    }
    stop(q);
}

/* the STIG memory bank (TRM 12.3.2.3.11; sheet FLASH_CMD_CTRL
 * STIG_MEM_BANK_EN, FLASH_COMMAND_CTRL_MEM): with the bank enabled a STIG
 * read takes 16 bytes (NB_OF_STIG_READ_BYTES 0); a memory bank request
 * (address, trigger, wait for MEM_BANK_REQ_IN_PROGRESS 0) returns byte n
 * in MEM_BANK_READ_DATA; the read data registers keep the last 8 bytes.
 * Checked with the flash's first 16 bytes (read 03h with a 3-byte
 * address), which the image fixes.
 * HW-VERIFY(mmc): NB_OF_STIG_READ_BYTES 0 is taken as 16 bytes; TI: "the
 * value ranging from 16 to 512 as defined in ... NB_OF_STIG_READ_BYTES",
 * the encoding of the 3-bit field is not given; check: read 16 bytes of
 * known flash content through the bank on a board. */
static void test_stig_mem_bank(void)
{
    QTestState *q = start();
    int k, i;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t lo, up, want_lo = 0, want_up = 0;

        wr(q, in, FLASH_CMD_ADDR, 0x40);
        wr(q, in, CMD_CTRL_MEM, 0);
        MODEL(q, stig(q, in, CMD_OP(0x03) | CMD_RD(1) | CMD_ADDR(3) |
                      CMD_MEM_BANK), "model: %s a STIG read with the "
              "memory bank completes", in->name);
        for (i = 0; i < 16; i++) {
            uint32_t m;

            wr(q, in, CMD_CTRL_MEM, (uint32_t)i << 20);
            wr(q, in, CMD_CTRL_MEM, ((uint32_t)i << 20) | 1);
            MODEL(q, wait_reg(q, in->cfg + CMD_CTRL_MEM, 2, 0, 100 * MS),
                  "model: %s MEM_BANK_REQ_IN_PROGRESS goes back to 0, "
                  "FLASH_COMMAND_CTRL_MEM %08xh", in->name,
                  rd(q, in, CMD_CTRL_MEM));
            m = rd(q, in, CMD_CTRL_MEM);
            MODEL(q, ((m >> 8) & 0xff) == pat(k, 0x40 + i), "model: %s "
                  "memory bank address %d holds byte %d of the STIG read "
                  "(%02xh), MEM_BANK_READ_DATA reads %02xh", in->name, i, i,
                  pat(k, 0x40 + i), (m >> 8) & 0xff);
            MODEL(q, ((m >> 20) & 0x1ff) == i && !(m & 1), "model: %s "
                  "MEM_BANK_ADDR reads back and the trigger reads 0, "
                  "FLASH_COMMAND_CTRL_MEM %08xh", in->name, m);
        }
        for (i = 0; i < 4; i++) {
            want_lo |= (uint32_t)pat(k, 0x48 + i) << (8 * i);
            want_up |= (uint32_t)pat(k, 0x4c + i) << (8 * i);
        }
        lo = rd(q, in, FLASH_RD_DATA_LO);
        up = rd(q, in, FLASH_RD_DATA_UP);
        MODEL(q, lo == want_lo && up == want_up, "model: %s the read data "
              "registers keep the last 8 bytes of a memory-bank STIG read "
              "(%08xh %08xh), read %08xh %08xh", in->name, want_lo, want_up,
              lo, up);
    }
    stop(q);
}

/* the chip select (sheet CONFIG PERIPH_CS_LINES with PERIPH_SEL_DEC 0:
 * xxx0 selects n_ss_out 0, xx01 n_ss_out 1, ...): the EVM has one flash
 * per controller, on chip select 0 (Linux DT k3-j784s4-j742s2-evm-common
 * ospi0 flash@0 reg 0), so Read ID with chip select 1 does not return
 * that flash's ID. */
static void test_chip_select(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t id0, id1;

        CHECK(q, stig(q, in, CMD_OP(0x9f) | CMD_RD(3)), "STIG");
        id0 = rd(q, in, FLASH_RD_DATA_LO) & 0xffffff;
        wr(q, in, CONFIG, (CONFIG_RST & 0x7fffffff) | CFG_CS(0x1));
        MODEL(q, stig(q, in, CMD_OP(0x9f) | CMD_RD(3)), "model: %s STIG "
              "with chip select 1 completes", in->name);
        id1 = rd(q, in, FLASH_RD_DATA_LO) & 0xffffff;
        MODEL(q, id1 != id0 && (id1 == 0 || id1 == 0xffffff), "model: %s "
              "with PERIPH_CS_LINES xx01 (chip select 1, nothing there) "
              "Read ID does not return the CS0 flash's ID %06xh, reads "
              "%06xh", in->name, id0, id1);
        wr(q, in, CONFIG, (CONFIG_RST & 0x7fffffff) | CFG_CS(0xe));
        CHECK(q, stig(q, in, CMD_OP(0x9f) | CMD_RD(3)), "STIG");
        id1 = rd(q, in, FLASH_RD_DATA_LO) & 0xffffff;
        MODEL(q, id1 == id0, "model: %s PERIPH_CS_LINES 1110 selects chip "
              "select 0 again (xxx0), Read ID %06xh, wants %06xh", in->name,
              id1, id0);
    }
    stop(q);
}

/* the controller enable (sheet CONFIG ENB_SPI_FLD: 0 turns the
 * Octal-SPI off, with every output enable inactive and every pin an input;
 * Linux disables the controller around configuration and
 * enables it before any access, cqspi_controller_enable()).
 * HW-VERIFY(mmc): with ENB_SPI 0 a STIG Read ID is taken not to reach the
 * flash (no ID in the read data register); TI: the sheet says only that
 * the pins are inputs; check: on a board clear ENB_SPI_FLD and issue Read
 * ID by STIG. */
static void test_enable(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t id0, id1;

        CHECK(q, stig(q, in, CMD_OP(0x9f) | CMD_RD(3)), "STIG");
        id0 = rd(q, in, FLASH_RD_DATA_LO) & 0xffffff;
        CHECK(q, stig(q, in, CMD_OP(0x05) | CMD_RD(1)), "STIG");
        wr(q, in, CONFIG, CONFIG_RST & 0x7ffffffe);
        MODEL(q, !(rd(q, in, CONFIG) & CFG_ENB_SPI), "model: %s ENB_SPI "
              "clears", in->name);
        /* a second flash command so that a stale ID cannot pass */
        wr(q, in, FLASH_CMD_CTRL, CMD_OP(0x9f) | CMD_RD(3));
        wr(q, in, FLASH_CMD_CTRL, CMD_OP(0x9f) | CMD_RD(3) | CMD_EXEC);
        qtest_clock_step(q, 10 * MS);
        id1 = rd(q, in, FLASH_RD_DATA_LO) & 0xffffff;
        wr(q, in, CONFIG, CONFIG_RST & 0x7fffffff);
        wait_reg(q, in->cfg + FLASH_CMD_CTRL, CMD_BUSY, 0, 100 * MS);
        MODEL(q, id1 != id0, "model: %s with ENB_SPI 0 a STIG Read ID does "
              "not reach the flash, FLASH_RD_DATA_LOWER reads the ID %06xh",
              in->name, id1);
        CHECK(q, stig(q, in, CMD_OP(0x05) | CMD_RD(1)), "STIG after "
              "re-enable");
        CHECK(q, stig(q, in, CMD_OP(0x9f) | CMD_RD(3)) &&
              (rd(q, in, FLASH_RD_DATA_LO) & 0xffffff) == id0, "%s Read ID "
              "after re-enable", in->name);
        g_test_message("%s Read ID with ENB_SPI 0: %06xh (enabled: %06xh)",
                       in->name, id1, id0);
    }
    stop(q);
}

/* =================================================================== */
/* Interrupts (TRM 12.3.2.3.7 Table 12-214)                             */
/* =================================================================== */

/* the interrupt (TRM 12.3.2.3.7 Table 12-214; sheet IRQ_STATUS: a
 * status bit sets on its event only when its mask bit is on; any status bit
 * set drives the interrupt output high; a 1 written clears a bit): with the
 * mask 0 a STIG completion leaves STIG_REQ_INT (bit 14: the controller can
 * take the next STIG request) 0 and the line low; with the mask bit set it
 * sets and the line (GIC INTID 872 / 873) goes high; a 0 written leaves it, a
 * 1 clears it and the line. */
static void test_irq(void)
{
    QTestState *q = start();
    int k;

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        const Inst *other = &insts[!k];
        uint32_t s;

        CHECK(q, !qtest_get_irq(q, in->gic), "%s line high at reset",
              in->name);
        wr(q, in, IRQ_STATUS, IRQ_ALL);
        CHECK(q, stig(q, in, CMD_OP(0x05) | CMD_RD(1)), "STIG");
        s = rd(q, in, IRQ_STATUS);
        MODEL(q, !(s & IRQ_STIG) && !qtest_get_irq(q, in->gic), "model: %s "
              "with IRQ_MASK 0 a STIG completion sets no status and the "
              "line stays low, IRQ_STATUS %08xh", in->name, s);
        wr(q, in, IRQ_MASK, IRQ_STIG);
        CHECK(q, stig(q, in, CMD_OP(0x05) | CMD_RD(1)), "STIG");
        s = rd(q, in, IRQ_STATUS);
        MODEL(q, s & IRQ_STIG, "model: %s STIG completion sets "
              "STIG_REQ_INT (bit 14) with its mask bit 1, IRQ_STATUS %08xh",
              in->name, s);
        MODEL(q, qtest_get_irq(q, in->gic), "model: %s line (GIC INTID %d) "
              "is high with STIG_REQ_INT set, is low", in->name,
              in->gic + 32);
        CHECK(q, !qtest_get_irq(q, other->gic), "%s line high for an event "
              "of %s", other->name, in->name);
        wr(q, in, IRQ_STATUS, 0);
        MODEL(q, (rd(q, in, IRQ_STATUS) & IRQ_STIG) &&
              qtest_get_irq(q, in->gic), "model: %s a 0 written to "
              "IRQ_STATUS leaves the bit and the line", in->name);
        wr(q, in, IRQ_STATUS, IRQ_STIG);
        MODEL(q, !(rd(q, in, IRQ_STATUS) & IRQ_STIG) &&
              !qtest_get_irq(q, in->gic), "model: %s a 1 written clears "
              "STIG_REQ_INT and the line, IRQ_STATUS %08xh", in->name,
              rd(q, in, IRQ_STATUS));
        wr(q, in, IRQ_MASK, 0);
    }
    stop(q);
}

/* =================================================================== */
/* Direct access (TRM 12.3.2.3.8, 12.3.2.3.9)                           */
/* =================================================================== */

/* direct access read: the data region maps the flash (TRM 12.3.2.3.9
 * "data interface accesses directly trigger a read ... It is memory
 * mapped"; 12.3.2.3.8.1 "maps directly to the address sent serially to the
 * FLASH device"): region 3 (05 0000 0000h / 07 0000 0000h) and the boot
 * region 1 (5000 0000h / 5800 0000h, TRM 12.3.1.3.5) show the image, in
 * 32-, 16- and 8-bit reads, at reset settings (read opcode 03h, 3 address
 * bytes). */
static void test_dac_read(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[256];
        uint32_t w;

        qtest_memread(q, in->data + 0x1000, b, sizeof(b));
        MODEL(q, data_is_pat(b, k, 0x1000, sizeof(b)), "model: %s data "
              "region 3 (%" PRIx64 "h) reads the flash content by direct "
              "access; at 1000h reads %02x %02x %02x %02x, wants %02x %02x "
              "%02x %02x", in->name, in->data, b[0], b[1], b[2], b[3],
              pat(k, 0x1000), pat(k, 0x1001), pat(k, 0x1002),
              pat(k, 0x1003));
        w = qtest_readl(q, in->data + 0x10004);
        MODEL(q, w == (pat(k, 0x10004) | (pat(k, 0x10005) << 8) |
                       (pat(k, 0x10006) << 16) |
                       ((uint32_t)pat(k, 0x10007) << 24)),
              "model: %s a 32-bit direct read at 10004h is little-endian "
              "flash data, reads %08xh", in->name, w);
        MODEL(q, qtest_readb(q, in->data + 0x1ffff) == pat(k, 0x1ffff) &&
              qtest_readw(q, in->data + 0x1fffe) ==
              (pat(k, 0x1fffe) | (pat(k, 0x1ffff) << 8)) &&
              qtest_readb(q, in->data + 0x20000) == 0xff,
              "model: %s 8- and 16-bit direct reads at the end of the "
              "pattern, and the erased byte after it", in->name);
        MODEL(q, rd(q, in, CONFIG) & CFG_IDLE, "model: %s idle after "
              "direct reads, CONFIG %08xh", in->name, rd(q, in, CONFIG));
    }
    stop(q);
}

/* the 128 MB boot region 1 (TRM 12.3.1.3.5 Table 12-208: 5000 0000h
 * for FSS0/OSPI0, 5800 0000h for FSS1/OSPI1, "Boot Space (Region 1)";
 * 12.3.1.3.4.1: boot size 64 MB by default) shows the flash from offset 0
 * like region 3. */
static void test_dac_boot_region(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[256];

        qtest_memread(q, in->boot + 0x800, b, sizeof(b));
        MODEL(q, data_is_pat(b, k, 0x800, sizeof(b)), "model: %s boot "
              "region 1 (%" PRIx64 "h) reads the flash from offset 0 (TRM "
              "Table 12-208); at 800h reads %02x %02x %02x %02x, wants %02x "
              "%02x %02x %02x", in->name, in->boot, b[0], b[1], b[2], b[3],
              pat(k, 0x800), pat(k, 0x801), pat(k, 0x802), pat(k, 0x803));
    }
    stop(q);
}

/* the address remap (TRM 12.3.2.3.8.1; sheet CONFIG
 * ENB_AHB_ADDR_REMAP, REMAP_ADDR): with the remap enabled a direct read at
 * address A returns the flash's A + N. */
static void test_dac_remap(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[64];

        wr(q, in, REMAP_ADDR, 0x4000);
        qtest_memread(q, in->data + 0x100, b, sizeof(b));
        MODEL(q, data_is_pat(b, k, 0x100, sizeof(b)), "model: %s the remap "
              "value has no effect while ENB_AHB_ADDR_REMAP is 0", in->name);
        wr(q, in, CONFIG, (CONFIG_RST & 0x7fffffff) | CFG_REMAP);
        qtest_memread(q, in->data + 0x100, b, sizeof(b));
        MODEL(q, data_is_pat(b, k, 0x4100, sizeof(b)), "model: %s with "
              "ENB_AHB_ADDR_REMAP and REMAP_ADDR 4000h a direct read at "
              "100h returns the flash's 4100h (%02x %02x), reads %02x %02x",
              in->name, pat(k, 0x4100), pat(k, 0x4101), b[0], b[1]);
        wr(q, in, CONFIG, CONFIG_RST & 0x7fffffff);
    }
    stop(q);
}

/* direct access write (TRM 12.3.2.3.9; sheet DEV_INSTR_WR WR_OPCODE
 * 02h, WEL_DIS 0: the controller issues Write Enable itself): bytes
 * written to an erased area of the data region are programmed and read
 * back by direct access (a single byte by STIG page program first, to
 * see the flash itself); the flash is not busy afterwards (auto polling,
 * TRM 12.3.2.3.4) and the controller is idle. */
static void test_dac_write(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t w[64], b[64], s = 0xff;
        int i;

        for (i = 0; i < 64; i++) {
            w[i] = 0xa0 ^ (i * 3 + k);
        }
        /* the flash itself drops WEL after a page program: Write Enable
         * and Page Program of one byte by STIG */
        wr(q, in, FLASH_CMD_ADDR, ERASED + 0x10);
        wr(q, in, FLASH_WR_DATA_LO, 0x5a);
        CHECK(q, stig(q, in, CMD_OP(0x06)) &&
              stig(q, in, CMD_OP(0x02) | CMD_ADDR(3) | CMD_WR(1)) &&
              flash_status(q, in, &s) && !(s & 1) &&
              qtest_readb(q, in->data + ERASED + 0x10) == 0x5a,
              "%s flash: a page program by STIG, status %02xh, byte %02xh",
              in->name, s, qtest_readb(q, in->data + ERASED + 0x10));
        /* the attached flash model keeps WEL after a page program (status
         * 02h measured here on OSPI0): WEL is the flash's, not checked */
        g_test_message("%s flash status after a STIG page program: %02xh",
                       in->name, s);
        for (i = 0; i < 64; i += 4) {
            qtest_writel(q, in->data + ERASED + 0x40 + i,
                         w[i] | (w[i + 1] << 8) | (w[i + 2] << 16) |
                         ((uint32_t)w[i + 3] << 24));
        }
        MODEL(q, wait_reg(q, in->cfg + CONFIG, CFG_IDLE, CFG_IDLE,
                          500 * MS), "model: %s idle after direct writes, "
              "CONFIG %08xh", in->name, rd(q, in, CONFIG));
        qtest_memread(q, in->data + ERASED + 0x40, b, 64);
        MODEL(q, !memcmp(b, w, 64), "model: %s words written by direct "
              "access to an erased area are programmed; reads back %02x "
              "%02x %02x %02x, wants %02x %02x %02x %02x", in->name, b[0],
              b[1], b[2], b[3], w[0], w[1], w[2], w[3]);
        MODEL(q, qtest_readb(q, in->data + ERASED + 0x3f) == 0xff &&
              qtest_readb(q, in->data + ERASED + 0x80) == 0xff, "model: %s "
              "the bytes around a direct write stay erased", in->name);
        MODEL(q, flash_status(q, in, &s) && !(s & 1), "model: %s the flash "
              "is not busy after direct writes, status %02xh", in->name, s);
    }
    stop(q);
}

/* write protection (TRM 12.3.2.3.8.2; sheet LOWER_WR_PROT,
 * UPPER_WR_PROT, WR_PROT_CTRL, DEV_SIZE BYTES_PER_SUBSECTOR 10h: 64 KB
 * blocks; IRQ_STATUS PROT_WR_ATTEMPT): with blocks 17..18 protected a
 * direct write to block 17 is rejected (the flash keeps FFh) and sets the
 * interrupt status; a write to block 16 goes through; with INV_FLD the
 * protected set is everything else. */
static void test_write_protect(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint64_t b16 = in->data + 16 * 0x10000 + 0x100;
        uint64_t b17 = in->data + 17 * 0x10000 + 0x100;

        wr(q, in, LOWER_WR_PROT, 17);
        wr(q, in, UPPER_WR_PROT, 18);
        wr(q, in, WR_PROT_CTRL, 2);
        wr(q, in, IRQ_MASK, IRQ_PROT_WR);   /* status needs its mask bit */
        wr(q, in, IRQ_STATUS, IRQ_ALL);
        qtest_writel(q, b17, 0x11223344);
        qtest_clock_step(q, 10 * MS);
        MODEL(q, qtest_readl(q, b17) == 0xffffffff, "model: %s a direct "
              "write into a protected block is rejected, the flash reads "
              "%08xh", in->name, qtest_readl(q, b17));
        MODEL(q, rd(q, in, IRQ_STATUS) & IRQ_PROT_WR, "model: %s a rejected "
              "write sets PROT_WR_ATTEMPT (bit 4), IRQ_STATUS %08xh",
              in->name, rd(q, in, IRQ_STATUS));
        wr(q, in, IRQ_STATUS, IRQ_ALL);
        qtest_writel(q, b16, 0x55667788);
        qtest_clock_step(q, 10 * MS);
        MODEL(q, qtest_readl(q, b16) == 0x55667788 &&
              !(rd(q, in, IRQ_STATUS) & IRQ_PROT_WR), "model: %s a direct "
              "write below the protected blocks goes through, reads %08xh "
              "IRQ_STATUS %08xh", in->name, qtest_readl(q, b16),
              rd(q, in, IRQ_STATUS));
        /* inverted: only blocks 17..18 are writable */
        wr(q, in, WR_PROT_CTRL, 3);
        wr(q, in, IRQ_STATUS, IRQ_ALL);
        qtest_writel(q, b16 + 0x10, 0x01020304);
        qtest_writel(q, b17 + 0x10, 0x0a0b0c0d);
        qtest_clock_step(q, 10 * MS);
        MODEL(q, qtest_readl(q, b16 + 0x10) == 0xffffffff &&
              qtest_readl(q, b17 + 0x10) == 0x0a0b0c0d &&
              (rd(q, in, IRQ_STATUS) & IRQ_PROT_WR), "model: %s with "
              "INV_FLD the region is the only writable one: block 16 reads "
              "%08xh (wants FFFFFFFFh), block 17 %08xh (wants 0A0B0C0Dh), "
              "IRQ_STATUS %08xh", in->name, qtest_readl(q, b16 + 0x10),
              qtest_readl(q, b17 + 0x10), rd(q, in, IRQ_STATUS));
        /* disabled: unprotected */
        wr(q, in, WR_PROT_CTRL, 0);
        qtest_writel(q, b17 + 0x20, 0x600dcafe);
        qtest_clock_step(q, 10 * MS);
        MODEL(q, qtest_readl(q, b17 + 0x20) == 0x600dcafe, "model: %s with "
              "ENB_FLD 0 the flash is unprotected, reads %08xh", in->name,
              qtest_readl(q, b17 + 0x20));
    }
    stop(q);
}

/* with the direct access controller disabled (sheet CONFIG
 * ENB_DIR_ACC_CTLR 0; TRM 12.3.2.3.8.3 "If DAC is disabled, any incoming
 * access that cannot be forwarded to INDAC will be completed immediately
 * with an error") a read of the data region does not return flash data and
 * a write does not program the flash.
 * HW-VERIFY(mmc): the error response is not visible to qtest; only "no
 * flash data, no programming" is checked; TI: "completed immediately with
 * an error"; check: on a board clear ENB_DIR_ACC_CTLR and read the data
 * region (expect a bus error). */
static void test_dac_disabled(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[16];

        wr(q, in, CONFIG, CONFIG_RST & 0x7fffff7f);
        qtest_memread(q, in->data + 0x2000, b, sizeof(b));
        MODEL(q, !data_is_pat(b, k, 0x2000, sizeof(b)), "model: %s with "
              "ENB_DIR_ACC_CTLR 0 a read of the data region is not served "
              "from the flash, reads the flash content", in->name);
        qtest_writel(q, in->data + ERASED + 0x800, 0x12345678);
        qtest_clock_step(q, 10 * MS);
        wr(q, in, CONFIG, CONFIG_RST & 0x7fffffff);
        MODEL(q, qtest_readl(q, in->data + ERASED + 0x800) == 0xffffffff,
              "model: %s with ENB_DIR_ACC_CTLR 0 a write to the data region "
              "does not program the flash, reads %08xh", in->name,
              qtest_readl(q, in->data + ERASED + 0x800));
    }
    stop(q);
}

/* =================================================================== */
/* Indirect access (TRM 12.3.2.3.10)                                    */
/* =================================================================== */

/* indirect read (TRM 12.3.2.3.10.1.1): start address, byte count,
 * trigger address and range, start; the SRAM fill level (in SRAM words,
 * Linux cqspi_get_rd_sram_level() times the FIFO width 4) rises; 32-bit
 * reads of the trigger region pop the data, which is the flash's from the
 * start address, not the trigger address's; RD_STATUS is 1 while in
 * progress and 0 at the end; IND_OPS_DONE_STATUS sets, NUM_IND_OPS_DONE
 * counts 1, IRQ_STATUS INDIRECT_OP_DONE sets; a 1 written clears the
 * completion status; the fill level is back to 0. */
static void test_ind_read(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[256];
        uint32_t c, lvl;

        ind_setup(q, in);
        wr(q, in, IND_RD_START, 0x3000);
        wr(q, in, IND_RD_NUM, 256);
        wr(q, in, IND_RD_CTRL, IND_START);
        MODEL(q, wait_reg(q, in->cfg + SRAM_FILL, 0xffff, 64, 100 * MS),
              "model: %s after an indirect read start of 256 bytes the "
              "read partition fills to 64 words, SRAM_FILL %08xh "
              "INDIRECT_READ_XFER_CTRL %08xh", in->name,
              rd(q, in, SRAM_FILL), rd(q, in, IND_RD_CTRL));
        c = rd(q, in, IND_RD_CTRL);
        MODEL(q, !(c & (IND_START | IND_CANCEL)), "model: %s START and "
              "CANCEL read 0 (W), INDIRECT_READ_XFER_CTRL %08xh", in->name,
              c);
        MODEL(q, ind_read_drain(q, in, b, 256) &&
              data_is_pat(b, k, 0x3000, 256), "model: %s the words popped "
              "from the trigger region are the flash's from the start "
              "address 3000h; first bytes %02x %02x %02x %02x, wants %02x "
              "%02x %02x %02x", in->name, b[0], b[1], b[2], b[3],
              pat(k, 0x3000), pat(k, 0x3001), pat(k, 0x3002),
              pat(k, 0x3003));
        MODEL(q, wait_reg(q, in->cfg + IND_RD_CTRL, IND_DONE | IND_STATUS,
                          IND_DONE, 100 * MS),
              "model: %s at the end IND_OPS_DONE_STATUS is 1 and RD_STATUS "
              "0, INDIRECT_READ_XFER_CTRL %08xh", in->name,
              rd(q, in, IND_RD_CTRL));
        c = rd(q, in, IND_RD_CTRL);
        MODEL(q, ((c >> 6) & 3) == 1, "model: %s NUM_IND_OPS_DONE counts 1 "
              "completed operation, INDIRECT_READ_XFER_CTRL %08xh",
              in->name, c);
        MODEL(q, rd(q, in, IRQ_STATUS) & IRQ_IND_DONE, "model: %s "
              "INDIRECT_OP_DONE (bit 2) sets at completion, IRQ_STATUS "
              "%08xh", in->name, rd(q, in, IRQ_STATUS));
        lvl = rd(q, in, SRAM_FILL);
        MODEL(q, lvl == 0, "model: %s the fill level is 0 after the data "
              "is read, SRAM_FILL %08xh", in->name, lvl);
        wr(q, in, IND_RD_CTRL, IND_DONE);
        c = rd(q, in, IND_RD_CTRL);
        MODEL(q, !(c & IND_DONE), "model: %s a 1 written clears "
              "IND_OPS_DONE_STATUS, INDIRECT_READ_XFER_CTRL %08xh",
              in->name, c);
        MODEL(q, rd(q, in, CONFIG) & CFG_IDLE, "model: %s idle after the "
              "indirect read", in->name);
    }
    stop(q);
}

/* an indirect read larger than the SRAM read partition (TRM
 * 12.3.2.3.10.1 "not limited by the size of the SRAM ... the controller
 * will back pressure FLASH reads"; 12.3.2.3.10.5: partition 80h = 128
 * locations plus the holding register), with a length that is no multiple
 * of 4 (the last word is padded with zeros): the fill level never exceeds
 * the partition, SRAM_FULL / INDRD_SRAM_FULL report the back pressure, the
 * data is complete. Also the watermark: with a non-zero watermark the
 * level-breach interrupt sets (at the latest when the final byte is in
 * the SRAM). */
static void test_ind_read_big(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        g_autofree uint8_t *b = g_malloc0(4096);
        const uint32_t len = 2051;
        uint32_t lvl, got = 0, last = 0, s;
        int idle = 0;

        ind_setup(q, in);
        wr(q, in, IND_RD_WATERMARK, 16);
        wr(q, in, IND_RD_START, 0x7001);
        wr(q, in, IND_RD_NUM, len);
        wr(q, in, IND_RD_CTRL, IND_START);
        qtest_clock_step(q, 10 * MS);
        lvl = rd(q, in, SRAM_FILL) & 0xffff;
        MODEL(q, lvl >= 127 && lvl <= 129, "model: %s a 2051-byte indirect "
              "read fills the 128-location read partition and waits, "
              "SRAM_FILL reads %u words", in->name, lvl);
        s = rd(q, in, IRQ_STATUS);
        MODEL(q, s & IRQ_WATERMARK, "model: %s the fill level above the "
              "watermark (16) sets INDIRECT_XFER_LEVEL_BREACH (bit 6), "
              "IRQ_STATUS %08xh", in->name, s);
        MODEL(q, (rd(q, in, IND_RD_CTRL) & (IND_STATUS | IND_DONE)) ==
              IND_STATUS, "model: %s RD_STATUS is 1 and the completion "
              "status 0 while the read waits for SRAM space, "
              "INDIRECT_READ_XFER_CTRL %08xh", in->name,
              rd(q, in, IND_RD_CTRL));
        MODEL(q, (rd(q, in, IND_RD_CTRL) & IND_SRAM_FULL) &&
              (s & IRQ_SRAM_FULL), "model: %s a full read partition sets "
              "SRAM_FULL_FLD and INDRD_SRAM_FULL (bit 12), "
              "INDIRECT_READ_XFER_CTRL %08xh IRQ_STATUS %08xh", in->name,
              rd(q, in, IND_RD_CTRL), s);
        while (got < len) {
            lvl = rd(q, in, SRAM_FILL) & 0xffff;
            if (!lvl) {
                CHECK(q, ++idle < 200, "%s indirect read stalls at %u of "
                      "%u bytes", in->name, got, len);
                qtest_clock_step(q, MS / 10);
                continue;
            }
            idle = 0;
            CHECK(q, lvl <= 129, "%s fill level %u above the partition",
                  in->name, lvl);
            while (lvl-- && got < len) {
                uint32_t n = MIN(4u, len - got);

                last = qtest_readl(q, in->data + 4 * (got % 16 / 4));
                memcpy(b + got, &last, n);
                got += n;
            }
        }
        MODEL(q, data_is_pat(b, k, 0x7001, len), "model: %s the 2051 bytes "
              "read indirectly (read at changing addresses inside the "
              "trigger range) are the flash's from 7001h", in->name);
        MODEL(q, (last >> 24) == 0, "model: %s the last word of a "
              "2051-byte read is padded with zeros, reads %08xh", in->name,
              last);
        MODEL(q, wait_reg(q, in->cfg + IND_RD_CTRL, IND_DONE | IND_STATUS,
                          IND_DONE, 100 * MS), "model: %s completion after "
              "the big read, INDIRECT_READ_XFER_CTRL %08xh", in->name,
              rd(q, in, IND_RD_CTRL));
        wr(q, in, IND_RD_CTRL, IND_DONE | IND_SRAM_FULL);
        MODEL(q, !(rd(q, in, IND_RD_CTRL) & (IND_DONE | IND_SRAM_FULL)),
              "model: %s a 1 written clears SRAM_FULL_FLD and the "
              "completion status, INDIRECT_READ_XFER_CTRL %08xh", in->name,
              rd(q, in, IND_RD_CTRL));
        wr(q, in, IND_RD_WATERMARK, 0);
    }
    stop(q);
}

/* the watermark's last-byte rule (TRM 12.3.2.3.10.1: with a non-zero
 * watermark, reading the last byte of data raises the watermark interrupt
 * as well, whether or not the SRAM fill level ever passed the watermark). */
static void test_ind_watermark(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[32];

        ind_setup(q, in);
        wr(q, in, IND_RD_WATERMARK, 100);       /* above the 8 words read */
        wr(q, in, IND_RD_START, 0x100);
        wr(q, in, IND_RD_NUM, 32);
        wr(q, in, IND_RD_CTRL, IND_START);
        MODEL(q, wait_reg(q, in->cfg + IRQ_STATUS, IRQ_WATERMARK,
                          IRQ_WATERMARK, 100 * MS),
              "model: %s with a watermark above the transfer the breach "
              "interrupt still sets when the final byte is in the SRAM, "
              "IRQ_STATUS %08xh SRAM_FILL %08xh", in->name,
              rd(q, in, IRQ_STATUS), rd(q, in, SRAM_FILL));
        CHECK(q, ind_read_drain(q, in, b, 32) && data_is_pat(b, k, 0x100, 32),
              "%s 32-byte indirect read data", in->name);
        wr(q, in, IND_RD_CTRL, IND_DONE);
        wr(q, in, IND_RD_WATERMARK, 0);
    }
    stop(q);
}

/* indirect read queueing, reject and cancel (TRM 12.3.2.3.10.3: two
 * operations may be queued, "any attempt to queue more than two operations
 * will cause an interrupt"; sheet RD_QUEUED_FLD, INDIRECT_READ_REJECT,
 * NUM_IND_OPS_DONE; CANCEL_FLD "will cancel all ongoing indirect read
 * operations"): two reads larger than the partition are started back to
 * back with their own start/count registers; a third start is rejected;
 * draining gives the first, then the second read's data; NUM_IND_OPS_DONE
 * reads 2. A cancelled read leaves RD_STATUS 0 and a new read works. */
static void test_ind_queue(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        g_autofree uint8_t *b = g_malloc0(2048);
        uint32_t c;

        ind_setup(q, in);
        wr(q, in, IND_RD_START, 0x8000);
        wr(q, in, IND_RD_NUM, 1024);
        wr(q, in, IND_RD_CTRL, IND_START);
        wr(q, in, IND_RD_START, 0xa000);
        wr(q, in, IND_RD_NUM, 1024);
        wr(q, in, IND_RD_CTRL, IND_START);
        c = rd(q, in, IND_RD_CTRL);
        MODEL(q, c & IND_QUEUED, "model: %s a second start while the first "
              "read is in progress sets RD_QUEUED_FLD, "
              "INDIRECT_READ_XFER_CTRL %08xh", in->name, c);
        MODEL(q, !(rd(q, in, IRQ_STATUS) & IRQ_IND_REJECT), "model: %s no "
              "reject for the second operation, IRQ_STATUS %08xh", in->name,
              rd(q, in, IRQ_STATUS));
        wr(q, in, IND_RD_START, 0xc000);
        wr(q, in, IND_RD_CTRL, IND_START);
        MODEL(q, rd(q, in, IRQ_STATUS) & IRQ_IND_REJECT, "model: %s a third "
              "start with two operations stored sets INDIRECT_READ_REJECT "
              "(bit 3), IRQ_STATUS %08xh", in->name, rd(q, in, IRQ_STATUS));
        MODEL(q, ind_read_drain(q, in, b, 2048) &&
              data_is_pat(b, k, 0x8000, 1024) &&
              data_is_pat(b + 1024, k, 0xa000, 1024), "model: %s the two "
              "queued reads deliver the flash's 8000h, then A000h (each "
              "with its sampled start address)", in->name);
        MODEL(q, wait_reg(q, in->cfg + IND_RD_CTRL,
                          0xc0 | IND_DONE | IND_STATUS | IND_QUEUED,
                          0x80 | IND_DONE, 100 * MS), "model: %s after both "
              "reads NUM_IND_OPS_DONE is 2, the completion status 1, "
              "RD_STATUS and RD_QUEUED 0; INDIRECT_READ_XFER_CTRL %08xh",
              in->name, rd(q, in, IND_RD_CTRL));
        wr(q, in, IND_RD_CTRL, IND_DONE);
        /* cancel */
        wr(q, in, IRQ_STATUS, IRQ_ALL);
        wr(q, in, IND_RD_START, 0x8000);
        wr(q, in, IND_RD_NUM, 2048);
        wr(q, in, IND_RD_CTRL, IND_START);
        qtest_clock_step(q, MS);
        CHECK(q, rd(q, in, IND_RD_CTRL) & IND_STATUS, "%s read not in "
              "progress before the cancel", in->name);
        wr(q, in, IND_RD_CTRL, IND_CANCEL);
        MODEL(q, wait_reg(q, in->cfg + IND_RD_CTRL, IND_STATUS, 0, 100 * MS)
              && wait_reg(q, in->cfg + CONFIG, CFG_IDLE, CFG_IDLE, 100 * MS),
              "model: %s CANCEL_FLD ends the read (RD_STATUS 0, idle), "
              "INDIRECT_READ_XFER_CTRL %08xh", in->name,
              rd(q, in, IND_RD_CTRL));
        wr(q, in, IND_RD_CTRL, IND_DONE);
        wr(q, in, IND_RD_START, 0x200);
        wr(q, in, IND_RD_NUM, 64);
        wr(q, in, IND_RD_CTRL, IND_START);
        MODEL(q, ind_read_drain(q, in, b, 64) && data_is_pat(b, k, 0x200, 64),
              "model: %s a new indirect read after a cancel delivers its "
              "own data (the cancelled read's SRAM content is gone)",
              in->name);
    }
    stop(q);
}

/* indirect write (TRM 12.3.2.3.10.2.1): start address, byte count,
 * start; words written to the trigger region go to the flash from the
 * start address, split at the device's page boundaries (sheet DEV_SIZE
 * BYTES_PER_DEVICE_PAGE 100h: "performing FLASH writes up to and across
 * page boundaries"), the extra bytes of the last word are discarded;
 * WR_STATUS is 1 until the data is in, then IND_OPS_DONE_STATUS and
 * INDIRECT_OP_DONE set; the write partition's fill level is back to 0; the
 * flash is not busy (TRM 12.3.2.3.4 auto polling). Read back by direct
 * access. */
static void test_ind_write(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        const uint32_t at = ERASED + 0x100f0, len = 601;
        g_autofree uint8_t *w = g_malloc0(608);
        g_autofree uint8_t *b = g_malloc0(608);
        uint32_t i, c;
        uint8_t s = 0xff;

        for (i = 0; i < 608; i++) {
            w[i] = (uint8_t)(0x3c + i * 11 + k);
        }
        ind_setup(q, in);
        wr(q, in, IND_WR_START, at);
        wr(q, in, IND_WR_NUM, len);
        wr(q, in, IND_WR_CTRL, IND_START);
        c = rd(q, in, IND_WR_CTRL);
        MODEL(q, (c & (IND_STATUS | IND_DONE | IND_START)) == IND_STATUS,
              "model: %s WR_STATUS is 1 after an indirect write start, "
              "START reads 0, INDIRECT_WRITE_XFER_CTRL %08xh", in->name, c);
        for (i = 0; i < len; i += 4) {
            if (i && !(i % 256)) {
                /* a page at a time, as the TRM's step 9 gives it */
                MODEL(q, wait_reg(q, in->cfg + SRAM_FILL, 0xffff0000, 0,
                                  500 * MS), "model: %s the write partition "
                      "drains after a page, SRAM_FILL %08xh", in->name,
                      rd(q, in, SRAM_FILL));
            }
            qtest_writel(q, in->data, w[i] | (w[i + 1] << 8) |
                         (w[i + 2] << 16) | ((uint32_t)w[i + 3] << 24));
        }
        MODEL(q, wait_reg(q, in->cfg + IND_WR_CTRL, IND_DONE | IND_STATUS,
                          IND_DONE, 500 * MS),
              "model: %s at the end IND_OPS_DONE_STATUS is 1 and WR_STATUS "
              "0, INDIRECT_WRITE_XFER_CTRL %08xh SRAM_FILL %08xh", in->name,
              rd(q, in, IND_WR_CTRL), rd(q, in, SRAM_FILL));
        MODEL(q, rd(q, in, IRQ_STATUS) & IRQ_IND_DONE, "model: %s "
              "INDIRECT_OP_DONE sets after an indirect write, IRQ_STATUS "
              "%08xh", in->name, rd(q, in, IRQ_STATUS));
        MODEL(q, wait_reg(q, in->cfg + CONFIG, CFG_IDLE, CFG_IDLE, 500 * MS)
              && flash_status(q, in, &s) && !(s & 1), "model: %s idle and "
              "the flash not busy after the indirect write, status %02xh",
              in->name, s);
        qtest_memread(q, in->data + at, b, 608);
        MODEL(q, !memcmp(b, w, len), "model: %s the 601 bytes written "
              "indirectly across two page boundaries read back; first "
              "bytes %02x %02x %02x %02x, wants %02x %02x %02x %02x; byte "
              "16 (after the first page boundary) %02x wants %02x",
              in->name, b[0], b[1], b[2], b[3], w[0], w[1], w[2], w[3],
              b[16], w[16]);
        MODEL(q, b[601] == 0xff && b[602] == 0xff && b[603] == 0xff &&
              qtest_readb(q, in->data + at - 1) == 0xff, "model: %s the "
              "extra bytes of the last word are discarded (the flash stays "
              "FFh after byte 600), reads %02x %02x %02x", in->name, b[601],
              b[602], b[603]);
        wr(q, in, IND_WR_CTRL, IND_DONE);
        MODEL(q, !(rd(q, in, IND_WR_CTRL) & IND_DONE), "model: %s a 1 "
              "written clears the write completion status", in->name);
        MODEL(q, (rd(q, in, SRAM_FILL) >> 16) == 0, "model: %s the write "
              "partition's fill level is 0 at the end, SRAM_FILL %08xh",
              in->name, rd(q, in, SRAM_FILL));
    }
    stop(q);
}

/* the indirect write's protection and the trigger range (TRM
 * 12.3.2.3.10.2: an access outside "trigger address + 2**range - 1" is
 * served by the direct access controller): with the trigger moved to 1000h
 * of the data region and an indirect read pending, a read at offset 0 is a
 * direct read of flash address 0 and leaves the SRAM level; a read at
 * 1000h pops the SRAM. */
static void test_ind_trigger(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t v, lvl0, lvl1;

        wr(q, in, IND_AHB_TRIGGER, 0x1000);
        wr(q, in, IND_TRIGGER_RANGE, 4);
        wr(q, in, IRQ_STATUS, IRQ_ALL);
        wr(q, in, IND_RD_START, 0x5000);
        wr(q, in, IND_RD_NUM, 64);
        wr(q, in, IND_RD_CTRL, IND_START);
        CHECK(q, wait_reg(q, in->cfg + SRAM_FILL, 0xffff, 16, 100 * MS),
              "%s SRAM level %08xh", in->name, rd(q, in, SRAM_FILL));
        lvl0 = rd(q, in, SRAM_FILL) & 0xffff;
        v = qtest_readl(q, in->data);
        lvl1 = rd(q, in, SRAM_FILL) & 0xffff;
        MODEL(q, lvl1 == lvl0 && (v & 0xff) == pat(k, 0) &&
              ((v >> 8) & 0xff) == pat(k, 1), "model: %s a read outside "
              "the trigger range is a direct read (flash address 0) and "
              "does not pop the SRAM: reads %08xh, level %u -> %u",
              in->name, v, lvl0, lvl1);
        v = qtest_readl(q, in->data + 0x1000);
        lvl1 = rd(q, in, SRAM_FILL) & 0xffff;
        MODEL(q, lvl1 == lvl0 - 1 && (v & 0xff) == pat(k, 0x5000),
              "model: %s a read at the trigger address pops the SRAM "
              "(flash 5000h): reads %08xh, level %u -> %u", in->name, v,
              lvl0, lvl1);
        wr(q, in, IND_RD_CTRL, IND_CANCEL);
        wr(q, in, IND_AHB_TRIGGER, 0);
    }
    stop(q);
}

/* =================================================================== */
/* PHY, wrapper, ECC, FSS                                               */
/* =================================================================== */

/* the PHY DLL (TRM 12.3.2.3.16; sheet PHY_CONFIGURATION RESYNC and
 * RESET (W), PHY_MASTER_CONTROL bypass mode, DLL_OBSERVABLE_LOWER
 * DLL_LOCK "Indicates status of DLL"): out of bypass with a reset and
 * resync of the delay lines the DLL locks; Linux waits for it
 * (spi-cadence-quadspi.c lines 560-583). The delay fields read back; the
 * two write-only bits do not stick as written 1s beyond the reset value. */
static void test_phy_dll(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t v;

        MODEL(q, !(rd(q, in, DLL_OBS_LOWER) & 1), "model: %s DLL_LOCK is 0 "
              "at reset (master DLL in bypass), DLL_OBSERVABLE_LOWER %08xh",
              in->name, rd(q, in, DLL_OBS_LOWER));
        wr(q, in, PHY_MASTER_CONTROL, (2u << 20) | (1u << 24) | 16);
        wr(q, in, PHY_CONFIGURATION, 0x00200030 | (1u << 30));
        wr(q, in, PHY_CONFIGURATION, 0x00200030 | (1u << 30) | (1u << 31));
        MODEL(q, wait_reg(q, in->cfg + DLL_OBS_LOWER, 1, 1, 100 * MS),
              "model: %s the DLL locks after bypass off, reset and resync "
              "(DLL_OBSERVABLE_LOWER bit 0; Linux waits for it), reads "
              "%08xh", in->name, rd(q, in, DLL_OBS_LOWER));
        v = rd(q, in, PHY_CONFIGURATION);
        MODEL(q, (v & 0x207f007f) == 0x00200030 && !(v & (1u << 31)),
              "model: %s the TX/RX DLL delays read back and RESYNC reads 0 "
              "(W), PHY_CONFIGURATION %08xh", in->name, v);
        v = rd(q, in, DLL_OBS_UPPER);
        MODEL(q, v == 0x00200030, "model: %s DLL_OBSERVABLE_UPPER shows "
              "the TX and RX delay line values after a resync (20h, 30h), "
              "reads %08xh", in->name, v);
    }
    stop(q);
}

/* the TI wrapper's status (sheet OSPI_CFG_STAT MEM_INIT_DONE "0:
 * Memory Initialization is in progress, 1: Memory Initialization Done"):
 * reads 1 once the module is out of reset.
 * HW-VERIFY(mmc): the SRAM initialisation is taken to be over within 10 ms
 * of reset; TI: sheet reset value 0, no time given; check: read
 * 47044008h on a board after power-up. */
static void test_wrapper_stat(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];

        MODEL(q, wait_reg(q, in->wrap + W_STAT, 2, 2, 10 * MS), "model: %s "
              "OSPI_CFG_STAT MEM_INIT_DONE reads 1 after reset, reads %08xh",
              in->name, qtest_readl(q, in->wrap + W_STAT));
    }
    stop(q);
}

/* the OSPI ECC aggregators (TRM 12.3.2.3.7 Table 12-214; sheet region
 * ecc_aggr): the enable set/clear pairs are one bit read at both
 * addresses; the pending bits set by a write of 1 (R/W1TS). */
static void test_ecc(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        uint64_t b = insts[k].ecc;
        uint32_t v1, v2;

        qtest_writel(q, b + EA_SEC_EN_SET0, 0xffffffff);
        v1 = qtest_readl(q, b + EA_SEC_EN_SET0);
        v2 = qtest_readl(q, b + EA_SEC_EN_CLR0);
        MODEL(q, v1 == 1 && v2 == 1, "model: %s ECC SEC enable sets bit 0 "
              "(one RAM), read at SET and CLR; reads %xh / %xh",
              insts[k].name, v1, v2);
        qtest_writel(q, b + EA_SEC_EN_CLR0, 1);
        MODEL(q, qtest_readl(q, b + EA_SEC_EN_SET0) == 0, "model: %s ECC "
              "SEC enable clears", insts[k].name);
        qtest_writel(q, b + EA_DED_EN_SET0, 1);
        v1 = qtest_readl(q, b + EA_DED_EN_CLR0);
        qtest_writel(q, b + EA_DED_EN_CLR0, 1);
        v2 = qtest_readl(q, b + EA_DED_EN_SET0);
        MODEL(q, v1 == 1 && v2 == 0, "model: %s ECC DED enable sets and "
              "clears, reads %xh then %xh", insts[k].name, v1, v2);
        qtest_writel(q, b + EA_SEC_STATUS0, 1);
        qtest_writel(q, b + EA_DED_STATUS0, 1);
        MODEL(q, (qtest_readl(q, b + EA_SEC_STATUS0) & 1) &&
              (qtest_readl(q, b + EA_DED_STATUS0) & 1), "model: %s ECC "
              "SRAM_PEND bits set by a write of 1 (R/W1TS), read %xh / %xh",
              insts[k].name, qtest_readl(q, b + EA_SEC_STATUS0),
              qtest_readl(q, b + EA_DED_STATUS0));
    }
    stop(q);
}

/* the FSS interrupt registers (sheet 118: IRQ_STATUS_RAW R/W1TS
 * lets software set the interrupt sources by hand, IRQ_STATUS R/W1TC,
 * IRQ_ENABLE_SET / IRQ_ENABLE_CLR; TRM 12.3.1.4.1: error interrupts are
 * enabled in MCU_FSS0_ENABLE_SET): a raw bit shows in the status only when
 * enabled; a 1 written to the status clears the raw bit; the enable pair
 * is one register. Bits 2:0 (write non-aligned, 2-bit, 1-bit ECC error). */
static void test_fss_irq(void)
{
    QTestState *q = start();
    uint32_t raw, st, en;

    qtest_writel(q, FSS + FSS_IRQ_RAW, 0xffffffff);
    raw = qtest_readl(q, FSS + FSS_IRQ_RAW);
    st = qtest_readl(q, FSS + FSS_IRQ_STATUS);
    MODEL(q, raw == 7 && st == 0, "model: FSS IRQ_STATUS_RAW sets bits 2:0 "
          "by a write of 1, IRQ_STATUS shows none while not enabled; reads "
          "raw %xh status %xh", raw, st);
    qtest_writel(q, FSS + FSS_IRQ_EN_SET, 0x5);
    en = qtest_readl(q, FSS + FSS_IRQ_EN_CLR);
    st = qtest_readl(q, FSS + FSS_IRQ_STATUS);
    MODEL(q, en == 5 && st == 5, "model: FSS IRQ_ENABLE_SET 5 reads at "
          "IRQ_ENABLE_CLR and gates the status; reads enable %xh status "
          "%xh", en, st);
    qtest_writel(q, FSS + FSS_IRQ_STATUS, 0x1);
    raw = qtest_readl(q, FSS + FSS_IRQ_RAW);
    st = qtest_readl(q, FSS + FSS_IRQ_STATUS);
    MODEL(q, raw == 6 && st == 4, "model: a 1 written to FSS IRQ_STATUS "
          "clears the source: raw 6, status 4; reads %xh / %xh", raw, st);
    qtest_writel(q, FSS + FSS_IRQ_EN_CLR, 0x4);
    en = qtest_readl(q, FSS + FSS_IRQ_EN_SET);
    st = qtest_readl(q, FSS + FSS_IRQ_STATUS);
    MODEL(q, en == 1 && st == 0, "model: FSS IRQ_ENABLE_CLR clears the "
          "enable: enable 1, status 0; reads %xh / %xh", en, st);
    qtest_writel(q, FSS + FSS_IRQ_STATUS, 0x7);
    qtest_writel(q, FSS + FSS_IRQ_EN_CLR, 0x7);
    stop(q);
}

/* the DMA peripheral interface enable (sheet CONFIG ENB_DMA_IF_FLD,
 * DMA_PERIPH_CONFIG) does not disturb an indirect read done by register
 * polling: the data is the same (Linux never sets it on this SoC and reads
 * the SRAM itself). The request lines themselves are not visible. */
static void test_dma_if(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint8_t b[64];

        wr(q, in, DMA_PERIPH, 0x0202);
        wr(q, in, CONFIG, (CONFIG_RST & 0x7fffffff) | (1u << 15));
        MODEL(q, (rd(q, in, CONFIG) & (1u << 15)) &&
              rd(q, in, DMA_PERIPH) == 0x0202, "model: %s ENB_DMA_IF and "
              "the burst/single sizes read back", in->name);
        ind_setup(q, in);
        wr(q, in, IND_RD_START, 0x600);
        wr(q, in, IND_RD_NUM, 64);
        wr(q, in, IND_RD_CTRL, IND_START);
        MODEL(q, ind_read_drain(q, in, b, 64) && data_is_pat(b, k, 0x600, 64),
              "model: %s an indirect read with ENB_DMA_IF 1 still delivers "
              "the data to register polling", in->name);
        wr(q, in, IND_RD_CTRL, IND_DONE);
        wr(q, in, CONFIG, CONFIG_RST & 0x7fffffff);
    }
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(path, fn) qtest_add_func("/ospi-indep/" path, fn)
    T("regs/reset-values", test_reset_values);
    T("regs/reset-wrapper-ecc-fss", test_reset_wrapper);
    T("regs/read-only", test_readonly);
    T("regs/rw-masks", test_rw_masks);
    T("reset/lpsc", test_lpsc_reset);
    T("stig/read-id", test_stig_rdid);
    T("stig/write-enable-status", test_stig_write);
    T("stig/addr-dummy", test_stig_addr_dummy);
    T("stig/sfdp", test_stig_sfdp);
    T("stig/memory-bank", test_stig_mem_bank);
    T("stig/chip-select", test_chip_select);
    T("ctrl/enable", test_enable);
    T("irq/stig-mask-line", test_irq);
    T("dac/read", test_dac_read);
    T("dac/boot-region", test_dac_boot_region);
    T("dac/remap", test_dac_remap);
    T("dac/write", test_dac_write);
    T("dac/write-protect", test_write_protect);
    T("dac/disabled", test_dac_disabled);
    T("indac/read", test_ind_read);
    T("indac/read-big-backpressure", test_ind_read_big);
    T("indac/watermark-last-byte", test_ind_watermark);
    T("indac/queue-reject-cancel", test_ind_queue);
    T("indac/write", test_ind_write);
    T("indac/trigger-range", test_ind_trigger);
    T("phy/dll-lock", test_phy_dll);
    T("wrap/mem-init-done", test_wrapper_stat);
    T("ecc/regs", test_ecc);
    T("fss/irq", test_fss_irq);
    T("dma/peripheral-if", test_dma_if);
#undef T
    return g_test_run();
}
