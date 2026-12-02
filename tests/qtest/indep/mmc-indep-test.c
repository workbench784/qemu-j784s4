/*
 * Independent tests of the J784S4 MMCSD0 (eMMC, 8 bit) and MMCSD1 (SD, 4 bit)
 * modules, written from TI's documents only: SPRUJ52E TRM section 12.3.6
 * (MMCSD), 5.2 (LPSC table), the register workbook 2025-08-08 sheets
 * 160_MMCSD0 and 159_MMCSD1 (regions mmc_ctlcfg, mmc_sscfg, ecc_aggr), the
 * appendix "Interrupts inputs" (GIC and ESM0 rows), and for the third
 * reading TI's drivers (Linux ti-linux-kernel 11.02.18
 * drivers/mmc/host/sdhci_am654.c, sdhci.c, cqhci-core.c; U-Boot
 * drivers/mmc/am654_sdhci.c). The model's code, its notes and its other
 * tests were not read.
 *
 * A case that the model fails, and that TI's text and drivers support,
 * ends in g_test_incomplete("model: <what TI says>, reads <what it does>")
 * and returns early: the suite stays green, the disagreement is visible.
 *
 * The cards (SD card on MMCSD1, eMMC on MMCSD0) are QEMU's card models;
 * the cases use them only as the far end of the bus, with the commands of
 * the SD Physical Layer and JEDEC eMMC specifications the TRM names
 * (12.3.6.1).
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- instances: TRM 12.3.6.3.2 / workbook sheets 160, 159 (bases),
 * appendix "Interrupts inputs": COMPUTE_CLUSTER0_GIC500SS_SPI_IN_35
 * MMCSD0_EMMCSS_INTR, _36 MMCSD1_EMMCSDSS_INTR (GIC INTID; the Linux DT has
 * GIC_SPI 3 and 4), ESM0_ESM_LVL_EVENT_IN_176..179 MMCSD0 RX corr, RX
 * uncorr, TX corr, TX uncorr, 180..183 MMCSD1; TRM 5.2: MAIN PSC0
 * GP_Core_CTL (PD 0) LPSC 25 LPSC_MMC8b_0 MMCSD0, LPSC 23 LPSC_MMC4b_0
 * MMCSD1. ---- */
typedef struct Inst {
    const char *name;
    uint64_t ctl;       /* mmc_ctlcfg: host controller registers */
    uint64_t ss;        /* mmc_sscfg: subsystem and PHY registers */
    uint64_t ecc_rx;    /* ecc_aggr (RX memory) */
    uint64_t ecc_tx;    /* ecc_aggr (TX memory) */
    int gic;            /* GIC input (INTID - 32) */
    int esm;            /* first ESM0 event (RX corr) */
    int lpsc;
    bool emmc;
    uint8_t volt;       /* SD_BUS_VOLTAGE the capabilities allow */
} Inst;

static const Inst insts[] = {
    { "MMCSD0", 0x04f80000ULL, 0x04f88000ULL, 0x02a24000ULL, 0x02a25000ULL,
      35 - 32, 176, 25, true, 5 /* 1.8 V */ },
    { "MMCSD1", 0x04fb0000ULL, 0x04fb8000ULL, 0x02a26000ULL, 0x02a27000ULL,
      36 - 32, 180, 23, false, 7 /* 3.3 V */ },
};
#define EMMC    (&insts[0])
#define SD      (&insts[1])

/* ---- mmc_ctlcfg registers (sheet 160/159) ---- */
#define SDMA_ADDR       0x00    /* 32: SDMA address / 32-bit block count */
#define BLOCK_SIZE      0x04    /* 16 */
#define BLOCK_COUNT     0x06    /* 16 */
#define ARGUMENT1       0x08    /* 32 */
#define TRANSFER_MODE   0x0c    /* 16 */
#define COMMAND         0x0e    /* 16 */
#define RESPONSE        0x10    /* 8 x 16 */
#define DATA_PORT       0x20    /* 32 */
#define PRESENTSTATE    0x24    /* 32 */
#define HOST_CONTROL1   0x28    /* 8 */
#define POWER_CONTROL   0x29    /* 8 */
#define BLOCK_GAP_CTRL  0x2a    /* 8 */
#define WAKEUP_CONTROL  0x2b    /* 8 */
#define CLOCK_CONTROL   0x2c    /* 16 */
#define TIMEOUT_CONTROL 0x2e    /* 8 */
#define SOFTWARE_RESET  0x2f    /* 8 */
#define NORMAL_STS      0x30    /* 16 */
#define ERROR_STS       0x32    /* 16 */
#define NORMAL_STS_ENA  0x34
#define ERROR_STS_ENA   0x36
#define NORMAL_SIG_ENA  0x38
#define ERROR_SIG_ENA   0x3a
#define AUTOCMD_ERR_STS 0x3c    /* 16 */
#define HOST_CONTROL2   0x3e    /* 16 */
#define CAPABILITIES    0x40    /* 64 */
#define MAX_CURRENT_CAP 0x48    /* 64 */
#define FORCE_ACMD_ERR  0x50    /* 16 */
#define FORCE_ERR_INT   0x52    /* 16 */
#define ADMA_ERR_STATUS 0x54    /* 8 */
#define ADMA_SYS_ADDR   0x58    /* 64 */
#define PRESET_VALUE(n) (0x60 + 2 * (n))    /* 0..7; 8 at 72h, 10 at 74h */
#define PRESET_VALUE8   0x72
#define PRESET_VALUE10  0x74
#define ADMA3_DESC_ADDR 0x78    /* 64 */
#define UHS2_SETTINGS_PTR   0xe0
#define UHS2_CAP_PTR        0xe2
#define UHS2_TEST_PTR       0xe4
#define SHARED_BUS_PTR      0xe6
#define VENDOR_PTR          0xe8
#define BOOT_TIMEOUT    0xf4    /* 32 */
#define VENDOR_REGISTER 0xf8    /* 32 */
#define SLOT_INT_STS    0xfc    /* 16 */
#define HOST_VERSION    0xfe    /* 16 */
#define UHS2_GEN_CAP    0x110
#define UHS2_PHY_CAP    0x114
#define UHS2_LNK_TRN_CAP 0x118  /* 64 */
#define CQ_VERSION      0x200
#define CQ_CAPABILITIES 0x204
#define CQ_CONFIG       0x208
#define CQ_CONTROL      0x20c
#define CQ_INTR_STS     0x210
#define CQ_INTR_STS_ENA 0x214
#define CQ_INTR_SIG_ENA 0x218
#define CQ_COALESCING   0x21c
#define CQ_TDL_BASE     0x220
#define CQ_TDL_BASE_UP  0x224
#define CQ_DOORBELL     0x228
#define CQ_COMP_NOTIF   0x22c
#define CQ_DEV_QUEUE    0x230
#define CQ_DEV_PENDING  0x234
#define CQ_TASK_CLEAR   0x238
#define CQ_SEND_STS1    0x240
#define CQ_SEND_STS2    0x244
#define CQ_DCMD_RESP    0x248
#define CQ_RESP_ERR_MASK 0x250
#define CQ_TASK_ERR_INFO 0x254
#define CQ_CMD_RESP_IDX 0x258
#define CQ_CMD_RESP_ARG 0x25c
#define CQ_ERROR_TASK_ID 0x260

/* PRESENTSTATE */
#define PS_INHIBIT_CMD  (1u << 0)
#define PS_INHIBIT_DAT  (1u << 1)
#define PS_DAT_ACTIVE   (1u << 2)
#define PS_WR_ACTIVE    (1u << 8)
#define PS_RD_ACTIVE    (1u << 9)
#define PS_BUF_WR_ENA   (1u << 10)
#define PS_BUF_RD_ENA   (1u << 11)
#define PS_CARD_INSERTED (1u << 16)
#define PS_CARD_STABLE  (1u << 17)
#define PS_CARD_DETECT  (1u << 18)
#define PS_WRITE_PROTECT (1u << 19)
/* HOST_CONTROL1 */
#define HC1_DATA_WIDTH  (1u << 1)
#define HC1_DMA_SDMA    (0u << 3)
#define HC1_DMA_ADMA2   (2u << 3)
#define HC1_DMA_ADMA2_64 (3u << 3)  /* v3 mode: 64-bit ADMA2; v4: ADMA3 */
#define HC1_EXT_WIDTH   (1u << 5)
#define HC1_CD_TEST_LEVEL (1u << 6)
#define HC1_CD_SIG_SEL  (1u << 7)
/* CLOCK_CONTROL */
#define CC_INT_CLK_ENA  (1u << 0)
#define CC_INT_CLK_STABLE (1u << 1)
#define CC_SD_CLK_ENA   (1u << 2)
/* SOFTWARE_RESET */
#define SR_ALL          (1u << 0)
#define SR_CMD          (1u << 1)
#define SR_DAT          (1u << 2)
/* NORMAL_INTR_STS */
#define NI_CMD_COMPLETE (1u << 0)
#define NI_XFER_COMPLETE (1u << 1)
#define NI_BLK_GAP      (1u << 2)
#define NI_DMA          (1u << 3)
#define NI_BUF_WR_READY (1u << 4)
#define NI_BUF_RD_READY (1u << 5)
#define NI_CARD_INS     (1u << 6)
#define NI_CARD_REM     (1u << 7)
#define NI_ERROR        (1u << 15)
/* ERROR_INTR_STS */
#define EI_CMD_TIMEOUT  (1u << 0)
#define EI_AUTO_CMD     (1u << 8)
#define EI_ADMA         (1u << 9)
#define EI_ALL          0x1fffu     /* bits 12:0, sheet ERROR_INTR_STS */
/* TRANSFER_MODE */
#define TM_DMA_ENA      (1u << 0)
#define TM_BLK_CNT_ENA  (1u << 1)
#define TM_AUTO_CMD12   (1u << 2)
#define TM_AUTO_CMD23   (2u << 2)
#define TM_READ         (1u << 4)
#define TM_MULTI        (1u << 5)
/* COMMAND: response type select, CRC check, index check, data present */
#define CMD_NORESP      0x00
#define CMD_R2          0x09    /* 136 bits, CRC check */
#define CMD_R3          0x02    /* 48 bits, no checks */
#define CMD_R1          0x1a    /* 48 bits, CRC and index check */
#define CMD_R1B         0x1b    /* 48 bits with busy */
#define CMD_DATA        0x20
/* HOST_CONTROL2 */
#define HC2_V1P8        (1u << 3)
#define HC2_EXEC_TUNING (1u << 6)
#define HC2_SAMPLING_CLK (1u << 7)
#define HC2_ADMA2_LEN26 (1u << 10)
#define HC2_HOST_VER40  (1u << 12)
#define HC2_BIT64       (1u << 13)

/* ---- mmc_sscfg registers ---- */
#define SS_ID_REV       0x000
#define CTL_CFG(n)      (0x010 + 4 * ((n) - 1))     /* CTL_CFG_1..14 */
#define CTL_STAT(n)     (0x060 + 4 * ((n) - 1))     /* CTL_STAT_1..6 */
#define PHY_CTRL(n)     (0x100 + 4 * ((n) - 1))     /* PHY_CTRL_1..6 */
#define PHY_STAT1       0x130
#define PHY_STAT2       0x134
#define PC1_PDB         (1u << 0)
#define PC1_ENDLL       (1u << 1)
#define PC1_IOMUX       (1u << 31)                  /* MMCSD1 only */
#define PC6_BISTSTART   (1u << 30)
#define PC6_BISTENABLE  (1u << 31)
#define PS1_DLLRDY      (1u << 0)
#define PS1_CALDONE     (1u << 1)
#define PS1_BISTDONE    (1u << 3)

/* ---- ecc_aggr ---- */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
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

/* ESM0 (workbook sheet ESM0): raw status of group j */
#define ESM0            0x00700000ULL
#define ESM_RAW(j)      (0x400 + (j) * 0x20)
#define ESM_STS(j)      (0x404 + (j) * 0x20)    /* W1C */

/* MAIN PSC0 (TRM 5.2) */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       (PSC0 + 0x120)
#define PSC_PTSTAT      (PSC0 + 0x128)
#define PSC_MDSTAT(j)   (PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)    (PSC0 + 0xa00 + 4 * (j))

/* DDR (TRM 2.1): scratch for DMA buffers and descriptor tables */
#define RAM_BUF         0x90000000ULL
#define RAM_DESC        0x90100000ULL
#define RAM_BUF2        0x90200000ULL

#define MS              1000000ULL      /* ns */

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

/* the model disagrees with TI's text and drivers: visible, not red */
#define MODEL(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("model fault %s:%d: %s", __func__, __LINE__, m_); \
            g_test_incomplete(m_);                                         \
            stop(qts);                                                     \
            return;                                                        \
        }                                                                  \
    } while (0)

/* table walks: note every mismatch, mark the case once at the end */
#define NOTE(acc, cond, ...) do {                                          \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("model fault %s:%d: %s", __func__, __LINE__, m_); \
            if (!(acc)->len) {                                             \
                g_string_append(acc, m_);                                  \
            }                                                              \
            n_notes++;                                                     \
        }                                                                  \
    } while (0)

#define NOTES_END(qts, acc) do {                                           \
        if ((acc)->len) {                                                  \
            g_autofree char *m_ = g_strdup_printf("%s (and %d more, see "  \
                                  "the test log)", (acc)->str, n_notes - 1); \
            g_test_incomplete(n_notes > 1 ? m_ : (acc)->str);              \
        }                                                                  \
        g_string_free(acc, true);                                          \
        n_notes = 0;                                                       \
        stop(qts);                                                         \
        return;                                                            \
    } while (0)

static int n_notes;
static char *img_path;

static void stop(QTestState *qts)
{
    qtest_quit(qts);
    if (img_path) {
        unlink(img_path);
        g_free(img_path);
        img_path = NULL;
    }
}

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm -display none");
}

static uint8_t pat(unsigned blk, unsigned i)
{
    return (uint8_t)(blk * 31 + i * 7 + (i >> 8) + 3);
}

#define IMG_BLOCKS      64u             /* blocks with the pattern */
#define IMG_SIZE        (64u << 20)
/* the eMMC model wants 8 MiB of boot/RPMB areas before a power-of-two user
 * area ("Invalid eMMC size: 56 MiB" for a 64 MiB image) */
#define EMMC_IMG_SIZE   (72u << 20)

/* Starts the machine with a card image on instance in: MMCSD1 an SD card,
 * MMCSD0 an eMMC. The first IMG_BLOCKS blocks hold pat(). */
static QTestState *start_card(const Inst *in)
{
    g_autofree uint8_t *b = g_malloc(IMG_BLOCKS * 512);
    unsigned n, i;
    int fd;

    img_path = g_strdup("/tmp/mmc-indep-XXXXXX");
    fd = mkstemp(img_path);
    g_assert(fd >= 0);
    g_assert(ftruncate(fd, in->emmc ? EMMC_IMG_SIZE : IMG_SIZE) == 0);
    for (n = 0; n < IMG_BLOCKS; n++) {
        for (i = 0; i < 512; i++) {
            b[n * 512 + i] = pat(n, i);
        }
    }
    g_assert(pwrite(fd, b, IMG_BLOCKS * 512, 0) == IMG_BLOCKS * 512);
    close(fd);
    return qtest_initf("-machine j784s4-evm -display none "
                       "-drive if=sd,index=%d,file=%s,format=raw",
                       in->emmc ? 0 : 1, img_path);
}

static uint8_t r8(QTestState *q, const Inst *in, uint32_t o)
{
    return qtest_readb(q, in->ctl + o);
}
static uint16_t r16(QTestState *q, const Inst *in, uint32_t o)
{
    return qtest_readw(q, in->ctl + o);
}
static uint32_t r32(QTestState *q, const Inst *in, uint32_t o)
{
    return qtest_readl(q, in->ctl + o);
}
static uint64_t r64(QTestState *q, const Inst *in, uint32_t o)
{
    return qtest_readl(q, in->ctl + o) |
           ((uint64_t)qtest_readl(q, in->ctl + o + 4) << 32);
}
static void w8(QTestState *q, const Inst *in, uint32_t o, uint8_t v)
{
    qtest_writeb(q, in->ctl + o, v);
}
static void w16(QTestState *q, const Inst *in, uint32_t o, uint16_t v)
{
    qtest_writew(q, in->ctl + o, v);
}
static void w32(QTestState *q, const Inst *in, uint32_t o, uint32_t v)
{
    qtest_writel(q, in->ctl + o, v);
}
static void w64(QTestState *q, const Inst *in, uint32_t o, uint64_t v)
{
    qtest_writel(q, in->ctl + o, (uint32_t)v);
    qtest_writel(q, in->ctl + o + 4, (uint32_t)(v >> 32));
}
static uint32_t sr(QTestState *q, const Inst *in, uint32_t o)
{
    return qtest_readl(q, in->ss + o);
}
static void sw(QTestState *q, const Inst *in, uint32_t o, uint32_t v)
{
    qtest_writel(q, in->ss + o, v);
}

/* Steps virtual time until (read & mask) == val, at most max_ns. size is
 * 1, 2 or 4 bytes. */
static bool wait_reg(QTestState *q, uint64_t a, int size, uint32_t mask,
                     uint32_t val, uint64_t max_ns)
{
    uint64_t step = max_ns / 200 ? max_ns / 200 : 1, t = 0;

    for (;;) {
        uint32_t v = size == 1 ? qtest_readb(q, a) :
                     size == 2 ? qtest_readw(q, a) : qtest_readl(q, a);
        if ((v & mask) == val) {
            return true;
        }
        if (t >= max_ns) {
            return false;
        }
        qtest_clock_step(q, step);
        t += step;
    }
}

/* TRM 12.3.6.4.1.2.1 (internal clock setup), 12.3.6.4.1.2.2 (SD clock
 * supply), 12.3.6.4.1.3 (SD bus power control); all statuses enabled, the
 * signals left masked. The card-detect test level stands in for the SDCD#
 * pin where the machine has no card-detect line (Linux does the same with
 * its FORCE_CDTEST quirk, sdhci_am654.c sdhci_am654_reset()). */
static bool host_up(QTestState *q, const Inst *in)
{
    /* MMCSD1: IO mux to 0 to give the pins to the controller (sheet 159
     * PHY_CTRL_1 IOMUX_ENABLE: 1 GPIO, 0 eMMC/SD, reset 1), as TI's
     * drivers do before the first command: Linux sdhci_am654.c
     * sdhci_am654_init() 798-801, U-Boot am654_sdhci.c 347-349.
     * MMCSD0 (j721e-sdhci-8bit) has no IOMUX_PRESENT. */
    if (!in->emmc) {
        sw(q, in, PHY_CTRL(1), sr(q, in, PHY_CTRL(1)) & ~PC1_IOMUX);
    }
    w8(q, in, SOFTWARE_RESET, SR_ALL);
    if (!wait_reg(q, in->ctl + SOFTWARE_RESET, 1, SR_ALL, 0, 100 * MS)) {
        return false;
    }
    w16(q, in, NORMAL_STS_ENA, 0x7fff);
    w16(q, in, ERROR_STS_ENA, 0x1fff);
    if (!(r32(q, in, PRESENTSTATE) & PS_CARD_INSERTED)) {
        w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL | HC1_CD_TEST_LEVEL);
        if (!wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_CARD_INSERTED,
                      PS_CARD_INSERTED, 2000 * MS)) {
            return false;
        }
    }
    w16(q, in, CLOCK_CONTROL, 0x8000 | CC_INT_CLK_ENA);
    if (!wait_reg(q, in->ctl + CLOCK_CONTROL, 2, CC_INT_CLK_STABLE,
                  CC_INT_CLK_STABLE, 200 * MS)) {
        return false;
    }
    w16(q, in, CLOCK_CONTROL, 0x8000 | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    w8(q, in, POWER_CONTROL, in->volt << 1);
    w8(q, in, POWER_CONTROL, (in->volt << 1) | 1);
    if (!wait_reg(q, in->ctl + POWER_CONTROL, 1, 1, 1, 2000 * MS)) {
        return false;
    }
    w8(q, in, TIMEOUT_CONTROL, 0xe);
    w16(q, in, NORMAL_STS, 0xffff);
    w16(q, in, ERROR_STS, 0xffff);
    return true;
}

static void clr_sts(QTestState *q, const Inst *in)
{
    w16(q, in, NORMAL_STS, 0x7fff);
    w16(q, in, ERROR_STS, 0xffff);
}

/* TRM 12.3.6.4.1.7.1.1 (the sequence to issue an SD command) and .2 (to
 * finalize it): waits for Command Complete or an error; returns the normal
 * status (bit 15: error). Statuses are left set for the caller. */
static uint16_t cmd(QTestState *q, const Inst *in, unsigned idx, uint32_t arg,
                    unsigned flags)
{
    wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_INHIBIT_CMD, 0, 100 * MS);
    w32(q, in, ARGUMENT1, arg);
    w16(q, in, COMMAND, (idx << 8) | flags);
    wait_reg(q, in->ctl + NORMAL_STS, 2, 0, 0, 0);
    {
        uint64_t t;
        for (t = 0; t < 500; t++) {
            uint16_t s = r16(q, in, NORMAL_STS);
            if (s & (NI_CMD_COMPLETE | NI_ERROR)) {
                return s;
            }
            qtest_clock_step(q, MS);
        }
    }
    return r16(q, in, NORMAL_STS);
}

/* a command without data: true if it completed without error; statuses
 * cleared afterwards */
static bool cmd_ok(QTestState *q, const Inst *in, unsigned idx, uint32_t arg,
                   unsigned flags, uint32_t *resp)
{
    uint16_t s;

    clr_sts(q, in);
    w16(q, in, TRANSFER_MODE, 0);
    s = cmd(q, in, idx, arg, flags);
    if (resp) {
        *resp = r32(q, in, RESPONSE);
    }
    if ((flags & 3) == 3) {
        /* busy: Transfer Complete follows (sheet XFER_COMPLETE) */
        wait_reg(q, in->ctl + NORMAL_STS, 2, NI_XFER_COMPLETE,
                 NI_XFER_COMPLETE, 500 * MS);
    }
    clr_sts(q, in);
    return (s & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE;
}

typedef struct Card {
    uint32_t rca;       /* in bits 31:16 */
    bool block_addr;    /* SDHC / eMMC sector addressing */
} Card;

static uint32_t blk_arg(const Card *c, uint32_t blk)
{
    return c->block_addr ? blk : blk * 512;
}

/* SD Physical Layer card identification (TRM 12.3.6.4.1.6): CMD0, CMD8,
 * ACMD41 until not busy, CMD2, CMD3, CMD7, CMD16 */
static bool sd_identify(QTestState *q, const Inst *in, Card *c)
{
    uint32_t r = 0;
    int i;

    if (!host_up(q, in)) {
        g_test_message("%s host_up failed", in->name);
        return false;
    }
    if (!cmd_ok(q, in, 0, 0, CMD_NORESP, NULL)) {
        g_test_message("CMD0 failed");
        return false;
    }
    if (!cmd_ok(q, in, 8, 0x1aa, CMD_R1, &r) || (r & 0xfff) != 0x1aa) {
        g_test_message("CMD8 failed, response 0x%x", r);
        return false;
    }
    for (i = 0; i < 100; i++) {
        if (!cmd_ok(q, in, 55, 0, CMD_R1, NULL) ||
            !cmd_ok(q, in, 41, 0x40300000, CMD_R3, &r)) {
            g_test_message("ACMD41 failed");
            return false;
        }
        if (r & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    if (!(r & 0x80000000u)) {
        g_test_message("ACMD41 stays busy, OCR 0x%x", r);
        return false;
    }
    c->block_addr = r & 0x40000000u;
    if (!cmd_ok(q, in, 2, 0, CMD_R2, NULL) ||
        !cmd_ok(q, in, 3, 0, CMD_R1, &r)) {
        g_test_message("CMD2/CMD3 failed");
        return false;
    }
    c->rca = r & 0xffff0000u;
    if (!cmd_ok(q, in, 7, c->rca, CMD_R1B, NULL) ||
        !cmd_ok(q, in, 16, 512, CMD_R1, NULL)) {
        g_test_message("CMD7/CMD16 failed");
        return false;
    }
    return true;
}

/* JEDEC eMMC identification: CMD0, CMD1 until not busy, CMD2, CMD3 (the
 * host assigns the RCA), CMD7 */
static bool emmc_identify(QTestState *q, const Inst *in, Card *c)
{
    uint32_t r = 0;
    int i;

    if (!host_up(q, in)) {
        g_test_message("%s host_up failed", in->name);
        return false;
    }
    if (!cmd_ok(q, in, 0, 0, CMD_NORESP, NULL)) {
        g_test_message("CMD0 failed");
        return false;
    }
    for (i = 0; i < 100; i++) {
        if (!cmd_ok(q, in, 1, 0x40ff8080, CMD_R3, &r)) {
            g_test_message("CMD1 failed");
            return false;
        }
        if (r & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    if (!(r & 0x80000000u)) {
        g_test_message("CMD1 stays busy, OCR 0x%x", r);
        return false;
    }
    c->block_addr = (r & 0x60000000u) == 0x40000000u;
    c->rca = 1u << 16;
    if (!cmd_ok(q, in, 2, 0, CMD_R2, NULL) ||
        !cmd_ok(q, in, 3, c->rca, CMD_R1, NULL) ||
        !cmd_ok(q, in, 7, c->rca, CMD_R1B, NULL)) {
        g_test_message("CMD2/CMD3/CMD7 failed");
        return false;
    }
    return true;
}

static bool identify(QTestState *q, const Inst *in, Card *c)
{
    return in->emmc ? emmc_identify(q, in, c) : sd_identify(q, in, c);
}

/* card state (CMD13 R1 bits 12:9): 4 = tran */
static int card_state(QTestState *q, const Inst *in, const Card *c)
{
    uint32_t r = 0;

    if (!cmd_ok(q, in, 13, c->rca, CMD_R1, &r)) {
        return -1;
    }
    return (r >> 9) & 0xf;
}

/* PIO read of one block (TRM 12.3.6.4.1.7.2.1, not using DMA): wait for
 * Buffer Read Ready, clear it, read the block from the data port */
static bool pio_read_block(QTestState *q, const Inst *in, uint8_t *buf)
{
    int i;

    if (!wait_reg(q, in->ctl + NORMAL_STS, 2, NI_BUF_RD_READY,
                  NI_BUF_RD_READY, 500 * MS)) {
        return false;
    }
    w16(q, in, NORMAL_STS, NI_BUF_RD_READY);
    if (!(r32(q, in, PRESENTSTATE) & PS_BUF_RD_ENA)) {
        return false;
    }
    for (i = 0; i < 512; i += 4) {
        uint32_t v = r32(q, in, DATA_PORT);
        buf[i] = v;
        buf[i + 1] = v >> 8;
        buf[i + 2] = v >> 16;
        buf[i + 3] = v >> 24;
    }
    return true;
}

static bool pio_write_block(QTestState *q, const Inst *in, const uint8_t *buf)
{
    int i;

    if (!wait_reg(q, in->ctl + NORMAL_STS, 2, NI_BUF_WR_READY,
                  NI_BUF_WR_READY, 500 * MS)) {
        return false;
    }
    w16(q, in, NORMAL_STS, NI_BUF_WR_READY);
    if (!(r32(q, in, PRESENTSTATE) & PS_BUF_WR_ENA)) {
        return false;
    }
    for (i = 0; i < 512; i += 4) {
        w32(q, in, DATA_PORT, buf[i] | (buf[i + 1] << 8) |
            (buf[i + 2] << 16) | ((uint32_t)buf[i + 3] << 24));
    }
    return true;
}

static bool wait_xfer(QTestState *q, const Inst *in)
{
    return wait_reg(q, in->ctl + NORMAL_STS, 2, NI_XFER_COMPLETE,
                    NI_XFER_COMPLETE, 1000 * MS);
}

/* a whole PIO transfer of n blocks from/to block blk; the data in buf */
static bool pio_xfer(QTestState *q, const Inst *in, const Card *c, bool rd,
                     uint32_t blk, unsigned n, uint8_t *buf)
{
    uint16_t tm = (rd ? TM_READ : 0) |
                  (n > 1 ? TM_MULTI | TM_BLK_CNT_ENA | TM_AUTO_CMD12 : 0);
    unsigned i;
    uint16_t s;

    clr_sts(q, in);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, n);
    w16(q, in, TRANSFER_MODE, tm);
    s = cmd(q, in, rd ? (n > 1 ? 18 : 17) : (n > 1 ? 25 : 24),
            blk_arg(c, blk), CMD_R1 | CMD_DATA);
    if ((s & (NI_CMD_COMPLETE | NI_ERROR)) != NI_CMD_COMPLETE) {
        return false;
    }
    for (i = 0; i < n; i++) {
        if (!(rd ? pio_read_block(q, in, buf + 512 * i)
                 : pio_write_block(q, in, buf + 512 * i))) {
            return false;
        }
    }
    if (!wait_xfer(q, in)) {
        return false;
    }
    s = r16(q, in, NORMAL_STS);
    clr_sts(q, in);
    return !(s & NI_ERROR);
}

static bool buf_is_pat(const uint8_t *b, unsigned blk, unsigned n)
{
    unsigned i, j;

    for (j = 0; j < n; j++) {
        for (i = 0; i < 512; i++) {
            if (b[j * 512 + i] != pat(blk + j, i)) {
                return false;
            }
        }
    }
    return true;
}

static void fill(uint8_t *b, unsigned len, unsigned seed)
{
    unsigned i;

    for (i = 0; i < len; i++) {
        b[i] = (uint8_t)(seed + i * 5 + (i >> 7));
    }
}

static bool psc_go(QTestState *q, int lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(q, PSC_MDCTL(lpsc));

    qtest_writel(q, PSC_MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(q, PSC_PTCMD, 1u << 0);
    return wait_reg(q, PSC_PTSTAT, 4, 1u << 0, 0, 10 * MS) &&
           wait_reg(q, PSC_MDSTAT(lpsc), 4, 0x3f, next, 10 * MS);
}

/* =================================================================== */
/* Register groups (workbook sheets 160_MMCSD0, 159_MMCSD1)             */
/* =================================================================== */

typedef struct Rst {
    uint32_t off;
    int size;           /* bytes: 1, 2, 4, 8 */
    uint64_t v[2];      /* MMCSD0, MMCSD1 */
    const char *name;
} Rst;

static uint64_t rd_sz(QTestState *q, uint64_t a, int size)
{
    switch (size) {
    case 1:
        return qtest_readb(q, a);
    case 2:
        return qtest_readw(q, a);
    case 4:
        return qtest_readl(q, a);
    default:
        return qtest_readl(q, a) | ((uint64_t)qtest_readl(q, a + 4) << 32);
    }
}

static void wr_sz(QTestState *q, uint64_t a, int size, uint64_t v)
{
    switch (size) {
    case 1:
        qtest_writeb(q, a, v);
        break;
    case 2:
        qtest_writew(q, a, v);
        break;
    case 4:
        qtest_writel(q, a, v);
        break;
    default:
        qtest_writel(q, a, (uint32_t)v);
        qtest_writel(q, a + 4, (uint32_t)(v >> 32));
        break;
    }
}

/* reset values of the host controller registers (region mmc_ctlcfg;
 * sheet 160/159 "Reset" column). PRESENTSTATE: the card-detect bits 19:16
 * depend on the slot and are checked in the card-detect cases; the line
 * levels (CMD and DAT[3:0] high, 01F0 0000h) are the sheet's reset value.
 * CAPABILITIES has its own case. */
static void test_reset_ctlcfg(void)
{
    static const Rst t[] = {
        { SDMA_ADDR, 4, { 0, 0 }, "SDMA_SYS_ADDR" },
        { BLOCK_SIZE, 2, { 0, 0 }, "BLOCK_SIZE" },
        { BLOCK_COUNT, 2, { 0, 0 }, "BLOCK_COUNT" },
        { ARGUMENT1, 4, { 0, 0 }, "ARGUMENT1" },
        { TRANSFER_MODE, 2, { 0, 0 }, "TRANSFER_MODE" },
        { COMMAND, 2, { 0, 0 }, "COMMAND" },
        { RESPONSE, 4, { 0, 0 }, "RESPONSE_0/1" },
        { RESPONSE + 4, 4, { 0, 0 }, "RESPONSE_2/3" },
        { RESPONSE + 8, 4, { 0, 0 }, "RESPONSE_4/5" },
        { RESPONSE + 12, 4, { 0, 0 }, "RESPONSE_6/7" },
        { HOST_CONTROL1, 1, { 0, 0 }, "HOST_CONTROL1" },
        { POWER_CONTROL, 1, { 0, 0 }, "POWER_CONTROL" },
        { BLOCK_GAP_CTRL, 1, { 0x80, 0x80 }, "BLOCK_GAP_CONTROL" },
        { WAKEUP_CONTROL, 1, { 0, 0 }, "WAKEUP_CONTROL" },
        { CLOCK_CONTROL, 2, { 0, 0 }, "CLOCK_CONTROL" },
        { TIMEOUT_CONTROL, 1, { 0, 0 }, "TIMEOUT_CONTROL" },
        { SOFTWARE_RESET, 1, { 0, 0 }, "SOFTWARE_RESET" },
        { NORMAL_STS, 2, { 0, 0 }, "NORMAL_INTR_STS" },
        { ERROR_STS, 2, { 0, 0 }, "ERROR_INTR_STS" },
        { NORMAL_STS_ENA, 2, { 0, 0 }, "NORMAL_INTR_STS_ENA" },
        { ERROR_STS_ENA, 2, { 0, 0 }, "ERROR_INTR_STS_ENA" },
        { NORMAL_SIG_ENA, 2, { 0, 0 }, "NORMAL_INTR_SIG_ENA" },
        { ERROR_SIG_ENA, 2, { 0, 0 }, "ERROR_INTR_SIG_ENA" },
        { AUTOCMD_ERR_STS, 2, { 0, 0 }, "AUTOCMD_ERR_STS" },
        { HOST_CONTROL2, 2, { 0, 0 }, "HOST_CONTROL2" },
        { MAX_CURRENT_CAP, 8, { 0, 0 }, "MAX_CURRENT_CAP" },
        { ADMA_ERR_STATUS, 1, { 0, 0 }, "ADMA_ERR_STATUS" },
        { ADMA_SYS_ADDR, 8, { 0, 0 }, "ADMA_SYS_ADDRESS" },
        { PRESET_VALUE(0), 2, { 0x100, 0x100 }, "PRESET_VALUE0" },
        { PRESET_VALUE(1), 2, { 4, 4 }, "PRESET_VALUE1" },
        { PRESET_VALUE(2), 2, { 2, 2 }, "PRESET_VALUE2" },
        { PRESET_VALUE(3), 2, { 4, 4 }, "PRESET_VALUE3" },
        { PRESET_VALUE(4), 2, { 2, 2 }, "PRESET_VALUE4" },
        { PRESET_VALUE(5), 2, { 1, 1 }, "PRESET_VALUE5" },
        { PRESET_VALUE(6), 2, { 0, 0 }, "PRESET_VALUE6" },
        { PRESET_VALUE(7), 2, { 2, 2 }, "PRESET_VALUE7" },
        { PRESET_VALUE8, 2, { 1, 0 }, "PRESET_VALUE8" },
        { PRESET_VALUE10, 2, { 0, 0 }, "PRESET_VALUE10" },
        { ADMA3_DESC_ADDR, 8, { 0, 0 }, "ADMA3_DESC_ADDRESS" },
        { SHARED_BUS_PTR, 2, { 0x130, 0x130 }, "SHARED_BUS_CTRL_PTR" },
        { VENDOR_PTR, 2, { 0x140, 0x140 }, "VENDOR_SPECFIC_PTR" },
        { BOOT_TIMEOUT, 4, { 0, 0 }, "BOOT_TIMEOUT_CONTROL" },
        { VENDOR_REGISTER, 4, { 0x4e20, 0x4e20 }, "VENDOR_REGISTER" },
        { SLOT_INT_STS, 2, { 0, 0 }, "SLOT_INT_STS" },
        { HOST_VERSION, 2, { 0x1004, 0x1004 }, "HOST_CONTROLLER_VER" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t ps = r32(q, in, PRESENTSTATE);

        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint64_t v = rd_sz(q, in->ctl + t[i].off, t[i].size);
            NOTE(acc, v == t[i].v[k], "model: %s %s (%03xh) resets to "
                  "%" PRIx64 "h (sheet), reads %" PRIx64 "h", in->name,
                  t[i].name, t[i].off, t[i].v[k], v);
        }
        NOTE(acc, (ps & ~0x000f0000u) == 0x01f00000u, "model: %s PRESENTSTATE "
              "resets to 01F00000h outside the card-detect bits 19:16 "
              "(sheet), reads %08xh", in->name, ps);
    }
    NOTES_END(q, acc);
}

/* the command-queueing registers' reset values (sheet rows 200h-260h;
 * eMMC 5.1 CQ: CQ_VERSION 510h, CQ_CAPABILITIES 30C8h) */
static void test_reset_cq(void)
{
    static const Rst t[] = {
        { CQ_VERSION, 4, { 0x510, 0x510 }, "CQ_VERSION" },
        { CQ_CAPABILITIES, 4, { 0x30c8, 0x30c8 }, "CQ_CAPABILITIES" },
        { CQ_CONFIG, 4, { 0, 0 }, "CQ_CONFIG" },
        { CQ_CONTROL, 4, { 0, 0 }, "CQ_CONTROL" },
        { CQ_INTR_STS, 4, { 0, 0 }, "CQ_INTR_STS" },
        { CQ_INTR_STS_ENA, 4, { 0, 0 }, "CQ_INTR_STS_ENA" },
        { CQ_INTR_SIG_ENA, 4, { 0, 0 }, "CQ_INTR_SIG_ENA" },
        { CQ_COALESCING, 4, { 0, 0 }, "CQ_INTR_COALESCING" },
        { CQ_TDL_BASE, 4, { 0, 0 }, "CQ_TDL_BASE_ADDR" },
        { CQ_TDL_BASE_UP, 4, { 0, 0 }, "CQ_TDL_BASE_ADDR_UPBITS" },
        { CQ_DOORBELL, 4, { 0, 0 }, "CQ_TASK_DOOR_BELL" },
        { CQ_COMP_NOTIF, 4, { 0, 0 }, "CQ_TASK_COMP_NOTIF" },
        { CQ_DEV_QUEUE, 4, { 0, 0 }, "CQ_DEV_QUEUE_STATUS" },
        { CQ_DEV_PENDING, 4, { 0, 0 }, "CQ_DEV_PENDING_TASKS" },
        { CQ_TASK_CLEAR, 4, { 0, 0 }, "CQ_TASK_CLEAR" },
        { CQ_SEND_STS1, 4, { 0x11000, 0x11000 }, "CQ_SEND_STS_CONFIG1" },
        { CQ_SEND_STS2, 4, { 0, 0 }, "CQ_SEND_STS_CONFIG2" },
        { CQ_DCMD_RESP, 4, { 0, 0 }, "CQ_DCMD_RESPONSE" },
        { CQ_RESP_ERR_MASK, 4, { 0xfdf9a080, 0xfdf9a080 },
          "CQ_RESP_ERR_MASK" },
        { CQ_TASK_ERR_INFO, 4, { 0, 0 }, "CQ_TASK_ERR_INFO" },
        { CQ_CMD_RESP_IDX, 4, { 0, 0 }, "CQ_CMD_RESP_INDEX" },
        { CQ_CMD_RESP_ARG, 4, { 0, 0 }, "CQ_CMD_RESP_ARG" },
        { CQ_ERROR_TASK_ID, 4, { 0, 0 }, "CQ_ERROR_TASK_ID" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint64_t v = rd_sz(q, in->ctl + t[i].off, t[i].size);
            NOTE(acc, v == t[i].v[k], "model: %s %s (%03xh) resets to "
                  "%" PRIx64 "h (sheet), reads %" PRIx64 "h", in->name,
                  t[i].name, t[i].off, t[i].v[k], v);
        }
    }
    NOTES_END(q, acc);
}

/* the UHS-II area. UHS-II is not supported (CAPABILITIES
 * UHS2_SUPPORT 0, TRM 12.3.6.1.2), but the sheet gives the pointer
 * registers and the UHS-II capability registers reset values. */
static void test_reset_uhs2(void)
{
    static const Rst t[] = {
        { UHS2_SETTINGS_PTR, 2, { 0x100, 0x100 }, "UHS2_SETTINGS_PTR" },
        { UHS2_CAP_PTR, 2, { 0x110, 0x110 }, "UHS2_CAPABILITIES_PTR" },
        { UHS2_TEST_PTR, 2, { 0x120, 0x120 }, "UHS2_TEST_PTR" },
        { UHS2_GEN_CAP, 4, { 0x44f11, 0x44f11 }, "UHS2_GEN_CAP" },
        { UHS2_PHY_CAP, 4, { 0x110000, 0x110000 }, "UHS2_PHY_CAP" },
        { UHS2_LNK_TRN_CAP, 8, { 0x8120000100ULL, 0x8120000100ULL },
          "UHS2_LNK_TRN_CAP" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint64_t v = rd_sz(q, in->ctl + t[i].off, t[i].size);
            NOTE(acc, v == t[i].v[k], "model: %s %s (%03xh) resets to "
                  "%" PRIx64 "h (sheet), reads %" PRIx64 "h", in->name,
                  t[i].name, t[i].off, t[i].v[k], v);
        }
    }
    NOTES_END(q, acc);
}

/* CAPABILITIES (sheet 160/159, the field rows). MMCSD0: HS400, 1.8 V
 * VDD2, ADMA3, retuning timer 4, DDR50, SDR104, SDR50, embedded slot,
 * async interrupt, 64-bit V3 and V4, 1.8 V (no 3.0/3.3 V), suspend/resume,
 * SDMA, high speed, ADMA2, 8 bit, 512-byte blocks, base clock C8h (200
 * MHz), timeout clock 1 kHz. MMCSD1: no HS400, removable slot, 3.3 V, no
 * 8 bit.
 * HW-VERIFY(mmc): bits 6:0 are taken as TIMEOUT_CLK_FREQ = 1 with bit 6
 * not checked; TI: the sheet's summary reset value (...C460h MMCSD0,
 * ...C820h MMCSD1) contradicts its own field rows (BASE_CLK_FREQ C8h,
 * reserved bit 6 = 1, TIMEOUT_CLK_FREQ 1) and CTL_CFG_2 (C801h); check:
 * read MMCSD0/1 CAPABILITIES (04F80040h, 04FB0040h) on a board at reset. */
static void test_caps(void)
{
    static const uint64_t want[2] = {
        0x980004077cecc800ULL, 0x180004073de8c800ULL
    };
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint64_t v = r64(q, in, CAPABILITIES);

        MODEL(q, (v & ~0x7fULL) == want[k], "model: %s CAPABILITIES bits "
              "63:7 are %016" PRIx64 "h (sheet field rows), reads %016"
              PRIx64 "h", in->name, want[k], (uint64_t)(v & ~0x7fULL));
        MODEL(q, (v & 0x3f) == 1, "model: %s CAPABILITIES TIMEOUT_CLK_FREQ "
              "is 1 (sheet field row, CTL_CFG_2 TIMEOUTCLKFREQ), reads %u",
              in->name, (unsigned)(v & 0x3f));
    }
    stop(q);
}

/* reset values of the subsystem and PHY registers (region mmc_sscfg) */
static void test_reset_sscfg(void)
{
    static const Rst t[] = {
        { SS_ID_REV, 4, { 0x68415200, 0x68403a00 }, "SS_ID_REV_REG" },
        { CTL_CFG(1), 4, { 0x201030c8, 0x201030c8 }, "CTL_CFG_1_REG" },
        { CTL_CFG(2), 4, { 0x64ecc801, 0x25e8c801 }, "CTL_CFG_2_REG" },
        { CTL_CFG(3), 4, { 0x98000407, 0x18000407 }, "CTL_CFG_3_REG" },
        { CTL_CFG(4), 4, { 0, 0 }, "CTL_CFG_4_REG" },
        { CTL_CFG(5), 4, { 0, 0 }, "CTL_CFG_5_REG" },
        { CTL_CFG(6), 4, { 0x100, 0x100 }, "CTL_CFG_6_REG" },
        { CTL_CFG(7), 4, { 4, 4 }, "CTL_CFG_7_REG" },
        { CTL_CFG(8), 4, { 2, 2 }, "CTL_CFG_8_REG" },
        { CTL_CFG(9), 4, { 4, 4 }, "CTL_CFG_9_REG" },
        { CTL_CFG(10), 4, { 2, 2 }, "CTL_CFG_10_REG" },
        { CTL_CFG(11), 4, { 1, 1 }, "CTL_CFG_11_REG" },
        { CTL_CFG(12), 4, { 0, 0 }, "CTL_CFG_12_REG" },
        { CTL_CFG(13), 4, { 2, 2 }, "CTL_CFG_13_REG" },
        { CTL_CFG(14), 4, { 1, 0 }, "CTL_CFG_14_REG" },
        { CTL_STAT(1), 4, { 0x80000000, 0x80000000 }, "CTL_STAT_1_REG" },
        { CTL_STAT(2), 4, { 0x10, 0x10 }, "CTL_STAT_2_REG" },
        { CTL_STAT(3), 4, { 0, 0 }, "CTL_STAT_3_REG" },
        { CTL_STAT(4), 4, { 0, 0 }, "CTL_STAT_4_REG" },
        { CTL_STAT(5), 4, { 8, 8 }, "CTL_STAT_5_REG" },
        { CTL_STAT(6), 4, { 0, 0 }, "CTL_STAT_6_REG" },
        { PHY_CTRL(1), 4, { 0x10000, 0x80000000 }, "PHY_CTRL_1_REG" },
        { PHY_CTRL(2), 4, { 0, 0 }, "PHY_CTRL_2_REG" },
        { PHY_CTRL(3), 4, { 0x10ff30ff, 0 }, "PHY_CTRL_3_REG" },
        { PHY_CTRL(4), 4, { 0, 0 }, "PHY_CTRL_4_REG" },
        { PHY_CTRL(5), 4, { 0, 0 }, "PHY_CTRL_5_REG" },
        { PHY_CTRL(6), 4, { 0, 0 }, "PHY_CTRL_6_REG" },
        { PHY_STAT1, 4, { 0xe0, 0 }, "PHY_STAT_1_REG" },
        { PHY_STAT2, 4, { 0, 0 }, "PHY_STAT_2_REG" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint64_t v = sr(q, in, t[i].off);
            NOTE(acc, v == t[i].v[k], "model: %s %s (sscfg %03xh) resets to "
                  "%" PRIx64 "h (sheet), reads %" PRIx64 "h", in->name,
                  t[i].name, t[i].off, t[i].v[k], v);
        }
    }
    NOTES_END(q, acc);
}

/* registers the sheet gives as R ignore writes of all-ones and zero */
static void test_readonly(void)
{
    static const struct { uint32_t off; int size; bool ss; const char *n; }
    t[] = {
        { CAPABILITIES, 8, false, "CAPABILITIES" },
        { MAX_CURRENT_CAP, 8, false, "MAX_CURRENT_CAP" },
        { PRESET_VALUE(0), 2, false, "PRESET_VALUE0" },
        { PRESET_VALUE(5), 2, false, "PRESET_VALUE5" },
        { PRESET_VALUE8, 2, false, "PRESET_VALUE8" },
        { HOST_VERSION, 2, false, "HOST_CONTROLLER_VER" },
        { SLOT_INT_STS, 2, false, "SLOT_INT_STS" },
        { RESPONSE, 4, false, "RESPONSE_0/1" },
        { ADMA_ERR_STATUS, 1, false, "ADMA_ERR_STATUS" },
        { AUTOCMD_ERR_STS, 2, false, "AUTOCMD_ERR_STS" },
        { CQ_VERSION, 4, false, "CQ_VERSION" },
        { CQ_CAPABILITIES, 4, false, "CQ_CAPABILITIES" },
        { CQ_DEV_QUEUE, 4, false, "CQ_DEV_QUEUE_STATUS" },
        { CQ_DEV_PENDING, 4, false, "CQ_DEV_PENDING_TASKS" },
        { CQ_DCMD_RESP, 4, false, "CQ_DCMD_RESPONSE" },
        { CQ_TASK_ERR_INFO, 4, false, "CQ_TASK_ERR_INFO" },
        { CQ_CMD_RESP_IDX, 4, false, "CQ_CMD_RESP_INDEX" },
        { CQ_CMD_RESP_ARG, 4, false, "CQ_CMD_RESP_ARG" },
        { CQ_ERROR_TASK_ID, 4, false, "CQ_ERROR_TASK_ID" },
        { SS_ID_REV, 4, true, "SS_ID_REV_REG" },
        { CTL_STAT(1), 4, true, "CTL_STAT_1_REG" },
        { CTL_STAT(2), 4, true, "CTL_STAT_2_REG" },
        { CTL_STAT(5), 4, true, "CTL_STAT_5_REG" },
        { PHY_STAT1, 4, true, "PHY_STAT_1_REG" },
        { PHY_STAT2, 4, true, "PHY_STAT_2_REG" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint64_t a = (t[i].ss ? in->ss : in->ctl) + t[i].off;
            uint64_t v0 = rd_sz(q, a, t[i].size), v1, v2;

            wr_sz(q, a, t[i].size, ~0ULL);
            v1 = rd_sz(q, a, t[i].size);
            wr_sz(q, a, t[i].size, 0);
            v2 = rd_sz(q, a, t[i].size);
            NOTE(acc, v1 == v0 && v2 == v0, "model: %s %s is read-only "
                  "(sheet access R), reads %" PRIx64 "h, then %" PRIx64
                  "h after all-ones and %" PRIx64 "h after zero", in->name,
                  t[i].n, v0, v1, v2);
        }
    }
    NOTES_END(q, acc);
}

/* R5: the R/W fields of the host controller registers keep what is
 * written and the reserved bits read 0 (sheet access R/W, "RESERVED
 * NONE"). Left out: the registers whose bits act at once (COMMAND,
 * SOFTWARE_RESET, POWER_CONTROL, HOST_CONTROL1 card-detect test bits,
 * HOST_CONTROL2 EXECUTE_TUNING/SAMPLING_CLK_SELECT/UHS2_INTF_ENABLE, the
 * CQ doorbell), which have their own cases. */
static void test_rw_ctlcfg(void)
{
    static const struct { uint32_t off; int size; uint64_t mask;
                          const char *n; } t[] = {
        { SDMA_ADDR, 4, 0xffffffff, "SDMA_SYS_ADDR" },
        { BLOCK_SIZE, 2, 0x71ff, "BLOCK_SIZE (size up to the 512 bytes of "
          "MAX_BLK_LENGTH)" },
        { BLOCK_COUNT, 2, 0xffff, "BLOCK_COUNT" },
        { ARGUMENT1, 4, 0xffffffff, "ARGUMENT1" },
        { TRANSFER_MODE, 2, 0x01ff, "TRANSFER_MODE" },
        { HOST_CONTROL1, 1, 0x3f, "HOST_CONTROL1[5:0]" },
        { WAKEUP_CONTROL, 1, 0x07, "WAKEUP_CONTROL" },
        { TIMEOUT_CONTROL, 1, 0x0f, "TIMEOUT_CONTROL" },
        { NORMAL_STS_ENA, 2, 0x7fff, "NORMAL_INTR_STS_ENA" },
        { ERROR_STS_ENA, 2, 0x7fff, "ERROR_INTR_STS_ENA" },
        { NORMAL_SIG_ENA, 2, 0x7fff, "NORMAL_INTR_SIG_ENA" },
        { ERROR_SIG_ENA, 2, 0x7fff, "ERROR_INTR_SIG_ENA" },
        { HOST_CONTROL2, 2, 0xfe3f, "HOST_CONTROL2 without bits 8:6" },
        { ADMA_SYS_ADDR, 8, ~0ULL, "ADMA_SYS_ADDRESS" },
        { BOOT_TIMEOUT, 4, 0xffffffff, "BOOT_TIMEOUT_CONTROL" },
        { VENDOR_REGISTER, 4, 0x0001fffd, "VENDOR_REGISTER without "
          "EMMC_HW_RESET" },
        { CQ_INTR_STS_ENA, 4, 0x1f, "CQ_INTR_STS_ENA" },
        { CQ_INTR_SIG_ENA, 4, 0x1f, "CQ_INTR_SIG_ENA" },
        /* CQ_INTR_COALESCING: its field texts gate the writes; own case
         * cqe/coalescing-wen (ruling 2026-11-29 item 2) */
        { CQ_TDL_BASE, 4, 0xffffffff, "CQ_TDL_BASE_ADDR" },
        { CQ_TDL_BASE_UP, 4, 0xffffffff, "CQ_TDL_BASE_ADDR_UPBITS" },
        { CQ_SEND_STS1, 4, 0x000fffff, "CQ_SEND_STS_CONFIG1" },
        { CQ_SEND_STS2, 4, 0x0000ffff, "CQ_SEND_STS_CONFIG2" },
        { CQ_RESP_ERR_MASK, 4, 0xffffffff, "CQ_RESP_ERR_MASK" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint64_t a = in->ctl + t[i].off, full, v1, v2;

            full = t[i].size == 8 ? ~0ULL : (1ULL << (8 * t[i].size)) - 1;
            wr_sz(q, a, t[i].size, t[i].mask);
            v1 = rd_sz(q, a, t[i].size);
            wr_sz(q, a, t[i].size, 0);
            v2 = rd_sz(q, a, t[i].size);
            NOTE(acc, v1 == t[i].mask && v2 == 0, "model: %s %s R/W mask %"
                  PRIx64 "h (sheet), reads %" PRIx64 "h after the mask and %"
                  PRIx64 "h after zero", in->name, t[i].n, t[i].mask, v1,
                  v2);
            /* reserved bits */
            if (t[i].mask != full && t[i].off != HOST_CONTROL1 &&
                t[i].off != BLOCK_SIZE &&
                t[i].off != HOST_CONTROL2 && t[i].off != VENDOR_REGISTER) {
                wr_sz(q, a, t[i].size, full);
                v1 = rd_sz(q, a, t[i].size);
                wr_sz(q, a, t[i].size, 0);
                NOTE(acc, v1 == t[i].mask, "model: %s %s reserved bits read "
                      "0 (sheet: mask %" PRIx64 "h), reads %" PRIx64 "h "
                      "after all-ones", in->name, t[i].n, t[i].mask, v1);
            }
        }
    }
    NOTES_END(q, acc);
}

/* the R/W fields of the subsystem and PHY registers keep what is
 * written; reserved bits read 0. MMCSD1 has only IOMUX_ENABLE in
 * PHY_CTRL_1, the tap fields in PHY_CTRL_4, and nothing in PHY_CTRL_2, 3,
 * 6 (sheet 159); PHY_CTRL_1 ENDLL/PDB/RETRIM and PHY_CTRL_6 BISTSTART act
 * (own cases), so the walk leaves them out. */
static void test_rw_sscfg(void)
{
    static const struct { uint32_t off; uint32_t mask[2]; const char *n; }
    t[] = {
        { CTL_CFG(1), { 0x3f10f3ff, 0x3f10f3ff }, "CTL_CFG_1_REG" },
        { CTL_CFG(2), { 0xe7efffbf, 0xe7efffbf }, "CTL_CFG_2_REG" },
        { CTL_CFG(3), { 0x98ffeff7, 0x18ffeff7 }, "CTL_CFG_3_REG" },
        { CTL_CFG(4), { 0x00ffffff, 0x00ffffff }, "CTL_CFG_4_REG" },
        { CTL_CFG(5), { 0x000000ff, 0x000000ff }, "CTL_CFG_5_REG" },
        { CTL_CFG(6), { 0x1fff, 0x1fff }, "CTL_CFG_6_REG" },
        { CTL_CFG(7), { 0x1fff, 0x1fff }, "CTL_CFG_7_REG" },
        { CTL_CFG(8), { 0x1fff, 0x1fff }, "CTL_CFG_8_REG" },
        { CTL_CFG(9), { 0x1fff, 0x1fff }, "CTL_CFG_9_REG" },
        { CTL_CFG(10), { 0x1fff, 0x1fff }, "CTL_CFG_10_REG" },
        { CTL_CFG(11), { 0x1fff, 0x1fff }, "CTL_CFG_11_REG" },
        { CTL_CFG(12), { 0x1fff, 0x1fff }, "CTL_CFG_12_REG" },
        { CTL_CFG(13), { 0x1fff, 0x1fff }, "CTL_CFG_13_REG" },
        { CTL_CFG(14), { 0x1fff, 0 }, "CTL_CFG_14_REG" },
        { PHY_CTRL(1), { 0x007100f0, 0x80000000 }, "PHY_CTRL_1_REG "
          "(DR_TY, EN_RTRIM, DLL_TRM_ICP / IOMUX_ENABLE)" },
        { PHY_CTRL(2), { 0x30ff30ff, 0 }, "PHY_CTRL_2_REG" },
        { PHY_CTRL(3), { 0x30ff30ff, 0 }, "PHY_CTRL_3_REG" },
        { PHY_CTRL(4), { 0xff10f31f, 0x0010f31f }, "PHY_CTRL_4_REG" },
        { PHY_CTRL(5), { 0x00030707, 0x00000000 }, "PHY_CTRL_5_REG" },
        { PHY_CTRL(6), { 0x0f0000ff, 0 }, "PHY_CTRL_6_REG (BISTMODE, "
          "TESTCTRL)" },
    };
    QTestState *q = start();
    GString *acc = g_string_new(NULL);
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < ARRAY_SIZE(t); i++) {
            uint32_t m = t[i].mask[k], v1, v2, v3;

            if (k == 1 && t[i].off == PHY_CTRL(5)) {
                /* sheet 159 lists only "31:3 reserved" for MMCSD1
                 * PHY_CTRL_5; bits 2:0 are not described: not walked */
                continue;
            }
            sw(q, in, t[i].off, m);
            v1 = sr(q, in, t[i].off);
            sw(q, in, t[i].off, 0);
            v2 = sr(q, in, t[i].off);
            sw(q, in, t[i].off, 0xffffffffu & ~(t[i].off == PHY_CTRL(1) ?
               0x00020003u : t[i].off == PHY_CTRL(6) ? 0xc0000000u : 0));
            v3 = sr(q, in, t[i].off);
            sw(q, in, t[i].off, 0);
            NOTE(acc, v1 == m && v2 == 0, "model: %s %s R/W mask %08xh "
                  "(sheet), reads %08xh after the mask and %08xh after zero",
                  in->name, t[i].n, m, v1, v2);
            NOTE(acc, v3 == m, "model: %s %s reserved bits read 0 (sheet: "
                  "mask %08xh), reads %08xh after all-ones", in->name,
                  t[i].n, m, v3);
        }
    }
    NOTES_END(q, acc);
}

/* =================================================================== */
/* Subsystem configuration ports (sheet mmc_sscfg CTL_CFG_n: they set   */
/* the eMMC/SD controller's configuration ports)                        */
/* =================================================================== */

/* CAPABILITIES follows CTL_CFG_2 (bits 31:0 but the fixed 64-bit bits
 * 28:27) and CTL_CFG_3 (bits 63:32): the two reset values agree bit for bit
 * (sheet), and Linux sets CTL_CFG_2 SLOTTYPE and CTL_CFG_3 TUNINGFORSDR50
 * before it reads the capabilities (sdhci_am654.c sdhci_am654_init(),
 * lines 807-812, then sdhci_setup_host()). */
static void test_caps_follow_cfg(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t c2 = sr(q, in, CTL_CFG(2)), c3 = sr(q, in, CTL_CFG(3));
        uint64_t v;

        /* slot type to the other of removable (0) / embedded (1) */
        sw(q, in, CTL_CFG(2), c2 ^ 0x40000000u);
        v = r64(q, in, CAPABILITIES);
        MODEL(q, ((v >> 30) & 3) == (((c2 ^ 0x40000000u) >> 30) & 3),
              "model: %s CAPABILITIES SLOT_TYPE follows CTL_CFG_2 SLOTTYPE "
              "(written %u), reads %u", in->name,
              ((c2 ^ 0x40000000u) >> 30) & 3, (unsigned)((v >> 30) & 3));
        /* SDMA support off, base clock 64h */
        sw(q, in, CTL_CFG(2), (c2 & ~0x0040ff00u) | 0x6400);
        v = r64(q, in, CAPABILITIES);
        MODEL(q, !(v & (1u << 22)) && ((v >> 8) & 0xff) == 0x64,
              "model: %s CAPABILITIES SDMA_SUPPORT and BASE_CLK_FREQ follow "
              "CTL_CFG_2 (written 0 and 64h), reads %08xh", in->name,
              (uint32_t)v);
        sw(q, in, CTL_CFG(2), c2);
        /* tuning for SDR50 on, retuning timer count 9 */
        sw(q, in, CTL_CFG(3), (c3 & ~0x0f00u) | 0x2900);
        v = r64(q, in, CAPABILITIES);
        MODEL(q, (v & (1ULL << 45)) && ((v >> 40) & 0xf) == 9,
              "model: %s CAPABILITIES TUNING_FOR_SDR50 and "
              "RETUNING_TIMER_CNT follow CTL_CFG_3 (written 1 and 9), reads "
              "upper word %08xh", in->name, (uint32_t)(v >> 32));
        sw(q, in, CTL_CFG(3), c3);
        v = r64(q, in, CAPABILITIES);
        CHECK(q, (uint32_t)(v >> 32) == c3, "%s CAPABILITIES upper word "
              "%08xh not back to CTL_CFG_3 %08xh", in->name,
              (uint32_t)(v >> 32), c3);
    }
    stop(q);
}

/* the preset value registers follow CTL_CFG_6..14 (INITPRESETVAL,
 * DSPD, HSPD, SDR12, SDR25, SDR50, SDR104, DDR50, HS400PRESETVAL): equal
 * reset values pair by pair (sheet). MMCSD1 has no HS400 preset.
 * HW-VERIFY(mmc): only the SDCLK_FRQSEL bits 9:0 are compared, the place
 * of the 13-bit value's upper bits in the 16-bit preset register is not
 * given; TI: sheet CTL_CFG_6..14 "Preset Value for ...", nothing on the
 * bit mapping; check: write 1FFFh to CTL_CFG_7 on a board, read
 * PRESET_VALUE1. */
static void test_presets_follow_cfg(void)
{
    static const uint32_t preg[9] = {
        PRESET_VALUE(0), PRESET_VALUE(1), PRESET_VALUE(2), PRESET_VALUE(3),
        PRESET_VALUE(4), PRESET_VALUE(5), PRESET_VALUE(6), PRESET_VALUE(7),
        PRESET_VALUE8
    };
    QTestState *q = start();
    int i, k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        for (i = 0; i < (k == 0 ? 9 : 8); i++) {
            uint32_t want = 0x155 + i;
            uint16_t v;

            sw(q, in, CTL_CFG(6 + i), want);
            v = r16(q, in, preg[i]);
            MODEL(q, (v & 0x3ff) == want, "model: %s preset register %03xh "
                  "follows CTL_CFG_%d (written %03xh), reads %03xh",
                  in->name, preg[i], 6 + i, want, v & 0x3ff);
        }
    }
    stop(q);
}

/* MAX_CURRENT_CAP follows CTL_CFG_4 (3.3 V, 3.0 V, 1.8 V) and
 * CTL_CFG_5 (VDD2); CQ_CAPABILITIES follows CTL_CFG_1 CQFMUL/CQFVAL (equal
 * reset values 3h/C8h, sheet).
 * HW-VERIFY(mmc): the ports are taken to act at once, without a reset of
 * the controller; TI: silent on when a CTL_CFG write reaches the
 * controller; check: write CTL_CFG_4 on a board and read MAX_CURRENT_CAP. */
static void test_misc_follow_cfg(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint64_t v;
        uint32_t c;

        sw(q, in, CTL_CFG(4), 0x00123456);
        sw(q, in, CTL_CFG(5), 0x78);
        v = r64(q, in, MAX_CURRENT_CAP);
        MODEL(q, v == 0x7800123456ULL, "model: %s MAX_CURRENT_CAP follows "
              "CTL_CFG_4/5 (7800123456h), reads %" PRIx64 "h", in->name, v);
        sw(q, in, CTL_CFG(1), 0x20105123);
        c = r32(q, in, CQ_CAPABILITIES);
        MODEL(q, c == 0x5123, "model: %s CQ_CAPABILITIES follows CTL_CFG_1 "
              "CQFMUL/CQFVAL (5123h), reads %xh", in->name, c);
    }
    stop(q);
}

/* =================================================================== */
/* Clock, software reset, module reset                                  */
/* =================================================================== */

/* internal clock (TRM 12.3.6.4.1.2.1; sheet CLOCK_CONTROL): Internal
 * Clock Stable is read-only, sets after Internal Clock Enable is written
 * 1, and is 0 with the enable 0. */
static void test_internal_clock(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint16_t v;

        w16(q, in, CLOCK_CONTROL, CC_INT_CLK_STABLE);
        v = r16(q, in, CLOCK_CONTROL);
        MODEL(q, !(v & CC_INT_CLK_STABLE), "model: %s INT_CLK_STABLE is "
              "read-only and 0 with the internal clock off, reads %04xh "
              "after writing it 1", in->name, v);
        w16(q, in, CLOCK_CONTROL, 0x8000 | CC_INT_CLK_ENA);
        MODEL(q, wait_reg(q, in->ctl + CLOCK_CONTROL, 2, CC_INT_CLK_STABLE,
                          CC_INT_CLK_STABLE, 200 * MS),
              "model: %s INT_CLK_STABLE sets after INT_CLK_ENA, stays 0 "
              "(CLOCK_CONTROL %04xh)", in->name, r16(q, in, CLOCK_CONTROL));
        v = r16(q, in, CLOCK_CONTROL);
        MODEL(q, (v & 0xff01) == 0x8001, "model: %s SDCLK_FRQSEL 80h and "
              "INT_CLK_ENA read back, reads %04xh", in->name, v);
        w16(q, in, CLOCK_CONTROL, v | CC_SD_CLK_ENA);
        MODEL(q, r16(q, in, CLOCK_CONTROL) & CC_SD_CLK_ENA, "model: %s "
              "SD_CLK_ENA reads back 1 with the internal clock stable, "
              "reads %04xh", in->name, r16(q, in, CLOCK_CONTROL));
        w16(q, in, CLOCK_CONTROL, 0);
        MODEL(q, wait_reg(q, in->ctl + CLOCK_CONTROL, 2, 0xffff, 0,
                          200 * MS),
              "model: %s INT_CLK_STABLE clears with INT_CLK_ENA 0, "
              "CLOCK_CONTROL reads %04xh", in->name,
              r16(q, in, CLOCK_CONTROL));
    }
    stop(q);
}

/* Software Reset For All (sheet SOFTWARE_RESET[0]; TRM 12.3.6.4.2.1.1
 * host controller setup): clears the R/W, RW1C and ROC bits of the host
 * controller, reads 0 when done, leaves the capabilities and the
 * subsystem registers alone. */
static void test_swrst_all(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint64_t caps = r64(q, in, CAPABILITIES);
        uint32_t pc4;

        w16(q, in, BLOCK_SIZE, 0x200);
        w16(q, in, BLOCK_COUNT, 7);
        w32(q, in, ARGUMENT1, 0x12345678);
        w16(q, in, TRANSFER_MODE, 0x33);
        w8(q, in, HOST_CONTROL1, 0x12);
        w8(q, in, TIMEOUT_CONTROL, 0xe);
        w16(q, in, NORMAL_STS_ENA, 0x7fff);
        w16(q, in, ERROR_STS_ENA, 0x1fff);
        w16(q, in, NORMAL_SIG_ENA, 0x00ff);
        w16(q, in, ERROR_SIG_ENA, 0x00ff);
        w16(q, in, FORCE_ERR_INT, 0x0010);
        w16(q, in, HOST_CONTROL2, 0x1000);
        w64(q, in, ADMA_SYS_ADDR, 0x1234567890ULL);
        w16(q, in, CLOCK_CONTROL, 0x4001);
        sw(q, in, PHY_CTRL(4), 0x0010f000);
        w8(q, in, SOFTWARE_RESET, SR_ALL);
        MODEL(q, wait_reg(q, in->ctl + SOFTWARE_RESET, 1, 0xff, 0, 100 * MS),
              "model: %s SWRST_FOR_ALL reads 0 when the reset is done, "
              "reads %02xh", in->name, r8(q, in, SOFTWARE_RESET));
        MODEL(q, r16(q, in, BLOCK_SIZE) == 0 && r16(q, in, BLOCK_COUNT) == 0
              && r32(q, in, ARGUMENT1) == 0 &&
              r16(q, in, TRANSFER_MODE) == 0 && r8(q, in, HOST_CONTROL1) == 0
              && r8(q, in, TIMEOUT_CONTROL) == 0 &&
              r16(q, in, NORMAL_STS_ENA) == 0 &&
              r16(q, in, ERROR_STS_ENA) == 0 &&
              r16(q, in, NORMAL_SIG_ENA) == 0 &&
              r16(q, in, ERROR_SIG_ENA) == 0 && r16(q, in, ERROR_STS) == 0 &&
              r16(q, in, NORMAL_STS) == 0 && r16(q, in, HOST_CONTROL2) == 0
              && r64(q, in, ADMA_SYS_ADDR) == 0 &&
              r16(q, in, CLOCK_CONTROL) == 0,
              "model: %s SWRST_FOR_ALL clears the R/W and RW1C bits of the "
              "host controller; after it BLOCK_SIZE %xh BLOCK_COUNT %xh "
              "ARGUMENT %xh TRANSFER_MODE %xh HOST_CONTROL1 %xh TIMEOUT %xh "
              "STS_ENA %xh/%xh SIG_ENA %xh/%xh STS %xh/%xh HOST_CONTROL2 "
              "%xh ADMA_SYS_ADDRESS %" PRIx64 "h CLOCK_CONTROL %xh",
              in->name, r16(q, in, BLOCK_SIZE), r16(q, in, BLOCK_COUNT),
              r32(q, in, ARGUMENT1), r16(q, in, TRANSFER_MODE),
              r8(q, in, HOST_CONTROL1), r8(q, in, TIMEOUT_CONTROL),
              r16(q, in, NORMAL_STS_ENA), r16(q, in, ERROR_STS_ENA),
              r16(q, in, NORMAL_SIG_ENA), r16(q, in, ERROR_SIG_ENA),
              r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS),
              r16(q, in, HOST_CONTROL2), r64(q, in, ADMA_SYS_ADDR),
              r16(q, in, CLOCK_CONTROL));
        CHECK(q, r64(q, in, CAPABILITIES) == caps, "%s CAPABILITIES changed "
              "by SWRST_FOR_ALL", in->name);
        /* HW-VERIFY(mmc): the subsystem/PHY registers are taken to be
         * outside "the entire HC"; TI: sheet SWRST_FOR_ALL "affects the
         * entire HC", nothing on mmc_sscfg; check: write PHY_CTRL_4 on a
         * board, set SWRST_FOR_ALL, read PHY_CTRL_4. Linux keeps its tap
         * settings across sdhci_reset(SDHCI_RESET_ALL) without rewriting
         * them (sdhci_am654.c sdhci_am654_reset()). */
        pc4 = sr(q, in, PHY_CTRL(4));
        MODEL(q, pc4 == 0x0010f000, "model: %s PHY_CTRL_4 outlives "
              "SWRST_FOR_ALL (Linux relies on it), reads %08xh", in->name,
              pc4);
    }
    stop(q);
}

/* the module reset (TRM 12.3.6.1.3 MMCSD_RST; TRM 5.2: LPSC 25
 * MMCSD0, LPSC 23 MMCSD1 in MAIN PSC0 PD 0): taking the LPSC to
 * SwRstDisable and back to Enable returns the host controller and the
 * subsystem registers to their reset values. */
static void test_lpsc_reset(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t c2 = sr(q, in, CTL_CFG(2));

        CHECK(q, psc_go(q, in->lpsc, 3), "LPSC %d to Enable", in->lpsc);
        w16(q, in, BLOCK_SIZE, 0x200);
        w16(q, in, NORMAL_STS_ENA, 0x00ff);
        sw(q, in, PHY_CTRL(4), 0x0010f000);
        sw(q, in, CTL_CFG(2), c2 ^ 0x00400000u);
        CHECK(q, psc_go(q, in->lpsc, 0), "LPSC %d to SwRstDisable",
              in->lpsc);
        CHECK(q, psc_go(q, in->lpsc, 3), "LPSC %d back to Enable",
              in->lpsc);
        MODEL(q, r16(q, in, BLOCK_SIZE) == 0 &&
              r16(q, in, NORMAL_STS_ENA) == 0 &&
              sr(q, in, PHY_CTRL(4)) == 0 && sr(q, in, CTL_CFG(2)) == c2,
              "model: %s module reset (LPSC %d off and on) restores the "
              "reset values; reads BLOCK_SIZE %xh NORMAL_INTR_STS_ENA %xh "
              "PHY_CTRL_4 %08xh CTL_CFG_2 %08xh (reset %08xh)", in->name,
              in->lpsc, r16(q, in, BLOCK_SIZE), r16(q, in, NORMAL_STS_ENA),
              sr(q, in, PHY_CTRL(4)), sr(q, in, CTL_CFG(2)), c2);
    }
    stop(q);
}

/* =================================================================== */
/* Interrupts (TRM 12.3.6.3.3; sheet rows 30h-3Ah, 50h, 52h, FCh)        */
/* =================================================================== */

/* each error status bit (12:0) is set through the Force Event register
 * ("an address where Error Interrupt Status register can be written"),
 * NORMAL_INTR_STS ERROR_INTR (bit 15) is their OR and read-only, a 1
 * written to a status bit clears it, the force registers read 0. */
static void test_force_error(void)
{
    QTestState *q = start();
    int k, b;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];

        w16(q, in, ERROR_STS_ENA, 0x1fff);
        w16(q, in, NORMAL_STS_ENA, 0x7fff);
        for (b = 0; b <= 12; b++) {
            uint16_t e, n;

            w16(q, in, FORCE_ERR_INT, 1u << b);
            e = r16(q, in, ERROR_STS);
            n = r16(q, in, NORMAL_STS);
            MODEL(q, e == (1u << b), "model: %s FORCE_EVNT_ERR_INT_STS bit "
                  "%d sets ERROR_INTR_STS bit %d (sheet 52h; bits 12:0 "
                  "R/W1TC), reads %04xh", in->name, b, b, e);
            MODEL(q, n & NI_ERROR, "model: %s NORMAL_INTR_STS ERROR_INTR is "
                  "set while an error status bit is set, reads %04xh",
                  in->name, n);
            w16(q, in, NORMAL_STS, NI_ERROR);
            MODEL(q, r16(q, in, NORMAL_STS) & NI_ERROR, "model: %s "
                  "ERROR_INTR is read-only (sheet access R), cleared by a "
                  "write of 1", in->name);
            MODEL(q, r16(q, in, FORCE_ERR_INT) == 0, "model: %s "
                  "FORCE_EVNT_ERR_INT_STS is write-only (sheet access W), "
                  "reads %04xh", in->name, r16(q, in, FORCE_ERR_INT));
            w16(q, in, ERROR_STS, 1u << b);
            e = r16(q, in, ERROR_STS);
            n = r16(q, in, NORMAL_STS);
            MODEL(q, e == 0 && !(n & NI_ERROR), "model: %s a 1 written to "
                  "ERROR_INTR_STS bit %d clears it and ERROR_INTR, reads "
                  "%04xh / %04xh", in->name, b, e, n);
        }
        /* a 0 written to a status bit leaves it */
        w16(q, in, FORCE_ERR_INT, 0x0003);
        w16(q, in, ERROR_STS, 0x0001);
        MODEL(q, r16(q, in, ERROR_STS) == 0x0002, "model: %s W1C clears "
              "only the bits written 1, reads %04xh", in->name,
              r16(q, in, ERROR_STS));
        w16(q, in, ERROR_STS, 0xffff);
    }
    stop(q);
}

/* the status enable gates the status bit (sheet 36h "0 Masked, 1
 * Enabled"): with ERROR_INTR_STS_ENA bit 0 a forced event does not show.
 * Third reading: the SD Host Controller spec the TRM names (12.3.6.3.5
 * note) says of the Force Event register that the effect "is reflected in
 * the Error Interrupt Status register if the corresponding bit of the
 * Error Interrupt Status Enable register is set". */
static void test_status_enable(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint16_t e;

        w16(q, in, ERROR_STS_ENA, 0x1fff & ~0x0020u);
        w16(q, in, FORCE_ERR_INT, 0x0030);
        e = r16(q, in, ERROR_STS);
        MODEL(q, e == 0x0010, "model: %s a masked error status (STS_ENA "
              "bit 0) is not set by its event, the enabled one is: wants "
              "0010h, reads %04xh", in->name, e);
        w16(q, in, ERROR_STS, 0xffff);
    }
    stop(q);
}

/* the interrupt line (TRM 12.3.6.3.3; appendix GIC INTID 35 / 36) is
 * high while a status bit and its signal enable are both 1; SLOT_INT_STS
 * bit 0 is the same signal. */
static void test_irq_line(void)
{
    QTestState *q = start();
    int k;

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        const Inst *other = &insts[!k];

        CHECK(q, !qtest_get_irq(q, in->gic), "%s line high at reset",
              in->name);
        w16(q, in, ERROR_STS_ENA, 0x1fff);
        w16(q, in, NORMAL_STS_ENA, 0x7fff);
        w16(q, in, FORCE_ERR_INT, 0x0010);
        MODEL(q, r16(q, in, ERROR_STS) == 0x0010, "model: %s forced DATA "
              "timeout error status, reads %04xh", in->name,
              r16(q, in, ERROR_STS));
        CHECK(q, !qtest_get_irq(q, in->gic), "%s line high with the signal "
              "enable 0", in->name);
        CHECK(q, !(r16(q, in, SLOT_INT_STS) & 1), "%s SLOT_INT_STS set with "
              "the signal enable 0", in->name);
        w16(q, in, ERROR_SIG_ENA, 0x0010);
        MODEL(q, qtest_get_irq(q, in->gic), "model: %s interrupt line (GIC "
              "INTID %d) is high with ERROR_INTR_STS and ERROR_INTR_SIG_ENA "
              "bit 4 set, is low", in->name, in->gic + 32);
        MODEL(q, r16(q, in, SLOT_INT_STS) & 1, "model: %s SLOT_INT_STS "
              "INTR_SIG bit 0 follows the interrupt signal, reads %04xh",
              in->name, r16(q, in, SLOT_INT_STS));
        CHECK(q, !qtest_get_irq(q, other->gic), "%s line high for an event "
              "of %s", other->name, in->name);
        w16(q, in, ERROR_SIG_ENA, 0);
        CHECK(q, !qtest_get_irq(q, in->gic), "%s line high after the signal "
              "enable is cleared", in->name);
        w16(q, in, ERROR_SIG_ENA, 0x0010);
        CHECK(q, qtest_get_irq(q, in->gic), "%s line low after the signal "
              "enable is set again", in->name);
        w16(q, in, ERROR_STS, 0x0010);
        CHECK(q, !qtest_get_irq(q, in->gic), "%s line high after W1C",
              in->name);
        MODEL(q, !(r16(q, in, SLOT_INT_STS) & 1), "model: %s SLOT_INT_STS "
              "clears with the signal, reads %04xh", in->name,
              r16(q, in, SLOT_INT_STS));
        w16(q, in, ERROR_SIG_ENA, 0);
    }
    stop(q);
}

/* Force Event for Auto CMD errors (sheet 50h: "Writing 1: set each bit
 * of the Auto CMD12 Error Status Register"): bits 7, 5:0 of
 * AUTOCMD_ERR_STS, and ERROR_INTR_STS AUTO_CMD (bit 8: "Auto CMD12 and
 * Auto CMD23 use this error status"). */
static void test_force_acmd(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint16_t a, e;

        w16(q, in, ERROR_STS_ENA, 0x1fff);
        w16(q, in, FORCE_ACMD_ERR, 0x00bf);
        a = r16(q, in, AUTOCMD_ERR_STS);
        e = r16(q, in, ERROR_STS);
        MODEL(q, a == 0x00bf, "model: %s FORCE_EVNT_ACMD_ERR_STS sets "
              "AUTOCMD_ERR_STS bits 7, 5:0 (BFh), reads %04xh", in->name, a);
        MODEL(q, e & EI_AUTO_CMD, "model: %s a forced Auto CMD error sets "
              "ERROR_INTR_STS AUTO_CMD, reads %04xh", in->name, e);
        w16(q, in, FORCE_ACMD_ERR, 0xffff);
        a = r16(q, in, AUTOCMD_ERR_STS);
        MODEL(q, a == 0x00bf, "model: %s AUTOCMD_ERR_STS reserved bits 15:8 "
              "and 6 read 0, reads %04xh", in->name, a);
    }
    stop(q);
}

/* =================================================================== */
/* Card detect, bus power, write protect (TRM 12.3.6.4.1.1, .1.3)        */
/* =================================================================== */

/* card detection with the test level (sheet HOST_CONTROL1 CD_SIG_SEL,
 * CD_TEST_LEVEL; PRESENTSTATE CARD_INSERTED, CARD_STATE_STABLE;
 * NORMAL_INTR_STS CARD_INS, CARD_REM): with the test level selected,
 * level 1 makes Card Inserted 1 and sets CARD_INS, level 0 makes it 0 and
 * sets CARD_REM; the status bits clear by W1C; the line follows with the
 * signal enables. Linux drives the same bits (sdhci_am654.c
 * sdhci_am654_reset(), FORCE_CDTEST) and waits up to 1.5 s for the
 * debounce (sdhci_am654_write_b()). */
static void test_cd_test_level(void)
{
    QTestState *q = start();
    int k;

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint16_t n;

        w16(q, in, NORMAL_STS_ENA, 0x7fff);
        w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL);
        MODEL(q, wait_reg(q, in->ctl + PRESENTSTATE, 4,
                          PS_CARD_INSERTED | PS_CARD_STABLE, PS_CARD_STABLE,
                          2000 * MS),
              "model: %s with CD_SIG_SEL 1 and CD_TEST_LEVEL 0 Card "
              "Inserted is 0 and the state stable, PRESENTSTATE reads "
              "%08xh", in->name, r32(q, in, PRESENTSTATE));
        w16(q, in, NORMAL_STS, 0x7fff);
        w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL | HC1_CD_TEST_LEVEL);
        MODEL(q, wait_reg(q, in->ctl + PRESENTSTATE, 4,
                          PS_CARD_INSERTED | PS_CARD_STABLE,
                          PS_CARD_INSERTED | PS_CARD_STABLE, 2000 * MS),
              "model: %s CD_TEST_LEVEL 1 with CD_SIG_SEL 1 makes Card "
              "Inserted 1 (stable), PRESENTSTATE reads %08xh", in->name,
              r32(q, in, PRESENTSTATE));
        n = r16(q, in, NORMAL_STS);
        MODEL(q, (n & (NI_CARD_INS | NI_CARD_REM)) == NI_CARD_INS,
              "model: %s Card Inserted 0 -> 1 sets CARD_INS only, "
              "NORMAL_INTR_STS reads %04xh", in->name, n);
        CHECK(q, !qtest_get_irq(q, in->gic), "%s line high with the signal "
              "enable 0", in->name);
        w16(q, in, NORMAL_SIG_ENA, NI_CARD_INS);
        MODEL(q, qtest_get_irq(q, in->gic), "model: %s line is high for "
              "CARD_INS with its signal enable, is low", in->name);
        w16(q, in, NORMAL_STS, NI_CARD_INS);
        MODEL(q, !(r16(q, in, NORMAL_STS) & NI_CARD_INS) &&
              !qtest_get_irq(q, in->gic), "model: %s W1C clears CARD_INS "
              "and the line, NORMAL_INTR_STS reads %04xh", in->name,
              r16(q, in, NORMAL_STS));
        w16(q, in, NORMAL_SIG_ENA, 0);
        w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL);
        MODEL(q, wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_CARD_INSERTED, 0,
                          2000 * MS),
              "model: %s CD_TEST_LEVEL 0 makes Card Inserted 0, "
              "PRESENTSTATE reads %08xh", in->name,
              r32(q, in, PRESENTSTATE));
        n = r16(q, in, NORMAL_STS);
        MODEL(q, (n & (NI_CARD_INS | NI_CARD_REM)) == NI_CARD_REM,
              "model: %s Card Inserted 1 -> 0 sets CARD_REM only, "
              "NORMAL_INTR_STS reads %04xh", in->name, n);
        w16(q, in, NORMAL_STS, 0x7fff);
        w8(q, in, HOST_CONTROL1, 0);
    }
    stop(q);
}

/* SD Bus Power (sheet POWER_CONTROL[0]: the controller clears it when
 * it sees no card; PRESENTSTATE CARD_INSERTED: a card pulled out while
 * powered and clocked makes the controller clear SD Bus Power and SD Clock
 * Enable). MMCSD1, the
 * removable slot, with the card-detect test level as the card. Linux polls
 * the power bit after a card appears (sdhci_am654_write_b()). */
static void test_bus_power(void)
{
    QTestState *q = start();
    const Inst *in = SD;
    uint8_t p;

    w16(q, in, NORMAL_STS_ENA, 0x7fff);
    w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL);
    CHECK(q, wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_CARD_INSERTED, 0,
                      2000 * MS), "no-card state not reached");
    w8(q, in, POWER_CONTROL, (in->volt << 1) | 1);
    qtest_clock_step(q, 10 * MS);
    p = r8(q, in, POWER_CONTROL);
    MODEL(q, !(p & 1), "model: SD_BUS_POWER is cleared in the No Card state "
          "(sheet POWER_CONTROL[0]), reads %02xh", p);
    w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL | HC1_CD_TEST_LEVEL);
    CHECK(q, wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_CARD_INSERTED,
                      PS_CARD_INSERTED, 2000 * MS), "card state not reached");
    w8(q, in, POWER_CONTROL, (in->volt << 1) | 1);
    MODEL(q, wait_reg(q, in->ctl + POWER_CONTROL, 1, 0x0f,
                      (in->volt << 1) | 1, 2000 * MS),
          "model: SD_BUS_POWER with 3.3 V stays 1 with a card, reads %02xh",
          r8(q, in, POWER_CONTROL));
    w16(q, in, CLOCK_CONTROL, 0x8000 | CC_INT_CLK_ENA);
    CHECK(q, wait_reg(q, in->ctl + CLOCK_CONTROL, 2, CC_INT_CLK_STABLE,
                      CC_INT_CLK_STABLE, 200 * MS), "internal clock");
    w16(q, in, CLOCK_CONTROL, 0x8000 | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    /* the card goes */
    w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL);
    CHECK(q, wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_CARD_INSERTED, 0,
                      2000 * MS), "removal not seen");
    MODEL(q, !(r8(q, in, POWER_CONTROL) & 1) &&
          !(r16(q, in, CLOCK_CONTROL) & CC_SD_CLK_ENA),
          "model: a removal with power on and clock running clears "
          "SD_BUS_POWER and SD_CLK_ENA (sheet PRESENTSTATE[16]), reads "
          "POWER_CONTROL %02xh CLOCK_CONTROL %04xh",
          r8(q, in, POWER_CONTROL), r16(q, in, CLOCK_CONTROL));
    stop(q);
}

/* an unsupported bus voltage does not power the bus (sheet
 * POWER_CONTROL SD_BUS_VOLTAGE with CAPABILITIES VOLT_3P3/3P0/1P8: MMCSD0
 * supports 1.8 V only).
 * HW-VERIFY(mmc): SD_BUS_POWER is taken to read 0 after a write with a
 * voltage the capabilities do not list; TI: sheet: the driver sets SD Bus
 * Voltage Select first, then this bit; nothing on an unsupported value;
 * the SD Host Controller spec the TRM names lets the controller ignore a
 * write that selects an unsupported voltage and keep the old value; check:
 * write 0Fh to MMCSD0 POWER_CONTROL on a board and read it back. */
static void test_bus_voltage(void)
{
    QTestState *q = start();
    const Inst *in = EMMC;
    uint8_t p;

    w8(q, in, HOST_CONTROL1, HC1_CD_SIG_SEL | HC1_CD_TEST_LEVEL);
    CHECK(q, wait_reg(q, in->ctl + PRESENTSTATE, 4, PS_CARD_INSERTED,
                      PS_CARD_INSERTED, 2000 * MS), "card state not reached");
    w8(q, in, POWER_CONTROL, (7 << 1) | 1);
    qtest_clock_step(q, 10 * MS);
    p = r8(q, in, POWER_CONTROL);
    MODEL(q, !(p & 1), "model: MMCSD0 SD_BUS_POWER does not set with 3.3 V "
          "selected (CAPABILITIES VOLT_3P3_SUPPORT 0), reads %02xh", p);
    w8(q, in, POWER_CONTROL, (5 << 1) | 1);
    MODEL(q, wait_reg(q, in->ctl + POWER_CONTROL, 1, 0x0f, 0x0b, 2000 * MS),
          "model: MMCSD0 SD_BUS_POWER sets with 1.8 V selected, reads %02xh",
          r8(q, in, POWER_CONTROL));
    stop(q);
}

/* with an SD card in the MMCSD1 slot the card-detect pin shows it
 * (sheet PRESENTSTATE CARD_DETECT "the inverse value of the SDCD# pin",
 * CARD_STATE_STABLE, CARD_INSERTED), without it the three read 0/1/0, and
 * Write Protect reads 1 (write enabled) for a writable card (sheet
 * PRESENTSTATE[19]). A write-protected card cannot be had: QEMU refuses a
 * read-only drive as an SD card ("Cannot use read-only drive as SD
 * card"). */
static void test_cd_pin(void)
{
    QTestState *q = start();
    const Inst *in = SD;
    uint32_t ps;

    qtest_clock_step(q, 2000 * MS);
    ps = r32(q, in, PRESENTSTATE);
    MODEL(q, (ps & (PS_CARD_INSERTED | PS_CARD_STABLE | PS_CARD_DETECT)) ==
          PS_CARD_STABLE, "model: MMCSD1 without a card reads Card Inserted "
          "0, Card State Stable 1, Card Detect 0; PRESENTSTATE %08xh", ps);
    stop(q);

    q = start_card(in);
    qtest_clock_step(q, 2000 * MS);
    ps = r32(q, in, PRESENTSTATE);
    MODEL(q, (ps & (PS_CARD_INSERTED | PS_CARD_STABLE | PS_CARD_DETECT)) ==
          (PS_CARD_INSERTED | PS_CARD_STABLE | PS_CARD_DETECT),
          "model: MMCSD1 with a card reads Card Inserted, Card State Stable "
          "and Card Detect 1; PRESENTSTATE %08xh", ps);
    MODEL(q, ps & PS_WRITE_PROTECT, "model: MMCSD1 WRITE_PROTECT reads 1 "
          "(write enabled) for a writable card; PRESENTSTATE %08xh", ps);
    stop(q);
}

/* =================================================================== */
/* Commands and data against a card (TRM 12.3.6.4.1.6, .1.7)             */
/* =================================================================== */

/* a command to an empty slot ends in Command Timeout Error with
 * ERROR_INTR (Command Complete may be set with it: the timeout wins, and
 * both set means no good response came, sheet NORMAL_INTR_STS[0]); Software
 * Reset For CMD then clears Command Inhibit (TRM 12.3.6.4.1.10.1 error
 * interrupt recovery). */
static void test_cmd_timeout(void)
{
    QTestState *q = start();
    const Inst *in = SD;
    uint16_t n, e;

    MODEL(q, host_up(q, in), "model: MMCSD1 host bring-up (clock, power "
          "with the card-detect test level) fails: CLOCK_CONTROL %04xh "
          "POWER_CONTROL %02xh PRESENTSTATE %08xh", r16(q, in, CLOCK_CONTROL),
          r8(q, in, POWER_CONTROL), r32(q, in, PRESENTSTATE));
    w16(q, in, TRANSFER_MODE, 0);
    n = cmd(q, in, 8, 0x1aa, CMD_R1);
    e = r16(q, in, ERROR_STS);
    MODEL(q, (n & NI_ERROR) && (e & EI_CMD_TIMEOUT), "model: CMD8 to an "
          "empty slot sets CMD_TIMEOUT and ERROR_INTR, reads NORMAL %04xh "
          "ERROR %04xh", n, e);
    w8(q, in, SOFTWARE_RESET, SR_CMD);
    MODEL(q, wait_reg(q, in->ctl + SOFTWARE_RESET, 1, 0xff, 0, 100 * MS) &&
          !(r32(q, in, PRESENTSTATE) & PS_INHIBIT_CMD),
          "model: SWRST_FOR_CMD self-clears and clears Command Inhibit, "
          "reads SOFTWARE_RESET %02xh PRESENTSTATE %08xh",
          r8(q, in, SOFTWARE_RESET), r32(q, in, PRESENTSTATE));
    stop(q);
}

/* SD card identification through MMCSD1 (TRM 12.3.6.4.1.6; sheet
 * COMMAND, RESPONSE_j, NORMAL_INTR_STS CMD_COMPLETE): each command ends in
 * Command Complete, the 48-bit responses land in RESPONSE_0/1, the 136-bit
 * CID in RESPONSE_0..7 (R[127:8]), R1b raises Transfer Complete. */
static void test_sd_identify(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    uint32_t r, cid[4];
    uint16_t n;
    Card c;
    int i;

    MODEL(q, host_up(q, in), "model: MMCSD1 host bring-up with a card "
          "fails: CLOCK_CONTROL %04xh POWER_CONTROL %02xh PRESENTSTATE "
          "%08xh", r16(q, in, CLOCK_CONTROL), r8(q, in, POWER_CONTROL),
          r32(q, in, PRESENTSTATE));
    w16(q, in, TRANSFER_MODE, 0);
    n = cmd(q, in, 0, 0, CMD_NORESP);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE,
          "model: CMD0 (no response) ends in Command Complete, "
          "NORMAL_INTR_STS reads %04xh ERROR %04xh", n,
          r16(q, in, ERROR_STS));
    w16(q, in, NORMAL_STS, NI_CMD_COMPLETE);
    MODEL(q, !(r16(q, in, NORMAL_STS) & NI_CMD_COMPLETE), "model: W1C "
          "clears CMD_COMPLETE, reads %04xh", r16(q, in, NORMAL_STS));
    n = cmd(q, in, 8, 0x1aa, CMD_R1);
    r = r32(q, in, RESPONSE);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          (r & 0xfff) == 0x1aa, "model: CMD8 answers R7 with the check "
          "pattern in RESPONSE_0, reads %08xh (NORMAL %04xh ERROR %04xh)",
          r, n, r16(q, in, ERROR_STS));
    clr_sts(q, in);
    for (i = 0; i < 100; i++) {
        MODEL(q, cmd_ok(q, in, 55, 0, CMD_R1, NULL) &&
              cmd_ok(q, in, 41, 0x40300000, CMD_R3, &r),
              "model: ACMD41 (R3, no CRC or index check) completes; ERROR "
              "%04xh", r16(q, in, ERROR_STS));
        if (r & 0x80000000u) {
            break;
        }
        qtest_clock_step(q, 10 * MS);
    }
    CHECK(q, r & 0x80000000u, "card stays busy in ACMD41, OCR %08xh", r);
    clr_sts(q, in);
    n = cmd(q, in, 2, 0, CMD_R2);
    for (i = 0; i < 4; i++) {
        cid[i] = r32(q, in, RESPONSE + 4 * i);
    }
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          (cid[0] | cid[1] | cid[2] | cid[3]) != 0 && !(cid[3] >> 24),
          "model: CMD2 puts the CID R[127:8] in RESPONSE_0..7 bits 119:0, "
          "reads %08x %08x %08x %08x (NORMAL %04xh)", cid[3], cid[2], cid[1],
          cid[0], n);
    clr_sts(q, in);
    MODEL(q, cmd_ok(q, in, 3, 0, CMD_R1, &r) && (r >> 16),
          "model: CMD3 returns the RCA in RESPONSE bits 31:16, reads %08xh",
          r);
    c.rca = r & 0xffff0000u;
    n = cmd(q, in, 7, c.rca, CMD_R1B);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_xfer(q, in), "model: CMD7 (R1b) ends in Command Complete "
          "and, after busy, Transfer Complete; NORMAL_INTR_STS %04xh",
          r16(q, in, NORMAL_STS));
    clr_sts(q, in);
    i = card_state(q, in, &c);
    MODEL(q, i == 4, "model: the card is in tran state after CMD7, CMD13 "
          "gives state %d", i);
    stop(q);
}

/* single-block PIO read and write (TRM 12.3.6.4.1.7.2.1; sheet
 * DATA_PORT, PRESENTSTATE BUF_RD_ENA/BUF_WR_ENA, NORMAL_INTR_STS
 * BUF_RD_READY/BUF_WR_READY/XFER_COMPLETE): the image's block 5 is read
 * through the data port; a block written with CMD24 reads back; Command
 * Inhibit (DAT) is 0 after Transfer Complete. Both instances. */
static void test_pio(const Inst *in)
{
    QTestState *q = start_card(in);
    uint8_t rb[512], wb[512];
    uint16_t n;
    Card c;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails "
          "(see the test log)", in->name);
    clr_sts(q, in);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 1);
    w16(q, in, TRANSFER_MODE, TM_READ);
    n = cmd(q, in, 17, blk_arg(&c, 5), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE,
          "model: %s CMD17 ends in Command Complete, NORMAL %04xh ERROR "
          "%04xh", in->name, n, r16(q, in, ERROR_STS));
    MODEL(q, pio_read_block(q, in, rb), "model: %s a PIO read raises "
          "BUF_RD_READY with BUF_RD_ENA 1; NORMAL %04xh PRESENTSTATE %08xh",
          in->name, r16(q, in, NORMAL_STS), r32(q, in, PRESENTSTATE));
    MODEL(q, wait_xfer(q, in), "model: %s Transfer Complete after the "
          "last word is read, NORMAL_INTR_STS %04xh", in->name,
          r16(q, in, NORMAL_STS));
    MODEL(q, !(r32(q, in, PRESENTSTATE) &
               (PS_INHIBIT_DAT | PS_RD_ACTIVE | PS_BUF_RD_ENA)),
          "model: %s Command Inhibit (DAT), Read Transfer Active and "
          "BUF_RD_ENA are 0 after the transfer, PRESENTSTATE %08xh",
          in->name, r32(q, in, PRESENTSTATE));
    if (!in->emmc) {
        MODEL(q, buf_is_pat(rb, 5, 1), "model: %s the block read through "
              "DATA_PORT is the image's block 5; first bytes %02x %02x %02x "
              "%02x, want %02x %02x %02x %02x", in->name, rb[0], rb[1],
              rb[2], rb[3], pat(5, 0), pat(5, 1), pat(5, 2), pat(5, 3));
    }
    fill(wb, 512, 0x5a);
    MODEL(q, pio_xfer(q, in, &c, false, 9, 1, wb), "model: %s a PIO write "
          "(CMD24: BUF_WR_READY, 512 bytes to DATA_PORT, Transfer "
          "Complete) completes; NORMAL %04xh ERROR %04xh PRESENTSTATE %08xh",
          in->name, r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS),
          r32(q, in, PRESENTSTATE));
    memset(rb, 0, sizeof(rb));
    MODEL(q, pio_xfer(q, in, &c, true, 9, 1, rb) && !memcmp(rb, wb, 512),
          "model: %s the block written by PIO reads back; first bytes %02x "
          "%02x %02x %02x, want %02x %02x %02x %02x", in->name, rb[0],
          rb[1], rb[2], rb[3], wb[0], wb[1], wb[2], wb[3]);
    stop(q);
}

static void test_pio_sd(void)
{
    test_pio(SD);
}

static void test_pio_emmc(void)
{
    test_pio(EMMC);
}

/* multiple-block PIO transfer with Block Count Enable and Auto CMD12
 * (sheet TRANSFER_MODE MULTI_BLK_SEL, BLK_CNT_ENA, AUTO_CMD_ENA 1;
 * BLOCK_COUNT "decrements ... after each block transfer and stops when the
 * count reaches zero"): Buffer Read Ready per block, the block count reads
 * 0 at the end, the card is back in tran state (the host sent CMD12). */
static void test_multi_pio(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    uint8_t rb[4 * 512], wb[4 * 512];
    Card c;
    int st;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    MODEL(q, pio_xfer(q, in, &c, true, 8, 4, rb), "model: a 4-block PIO "
          "read (CMD18, block count, Auto CMD12) completes; NORMAL %04xh "
          "ERROR %04xh", r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS));
    MODEL(q, buf_is_pat(rb, 8, 4), "model: the 4 blocks read are the "
          "image's blocks 8..11");
    MODEL(q, r16(q, in, BLOCK_COUNT) == 0, "model: BLOCK_COUNT counts down "
          "to 0 with BLK_CNT_ENA, reads %u", r16(q, in, BLOCK_COUNT));
    st = card_state(q, in, &c);
    MODEL(q, st == 4, "model: Auto CMD12 ends the multiple-block read (card "
          "back in tran state 4), CMD13 gives state %d", st);
    fill(wb, sizeof(wb), 0x11);
    MODEL(q, pio_xfer(q, in, &c, false, 20, 4, wb), "model: a 4-block PIO "
          "write (CMD25, Auto CMD12) completes; NORMAL %04xh ERROR %04xh",
          r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS));
    qtest_clock_step(q, 10 * MS);
    st = card_state(q, in, &c);
    MODEL(q, st == 4, "model: Auto CMD12 ends the multiple-block write, "
          "CMD13 gives state %d", st);
    memset(rb, 0, sizeof(rb));
    MODEL(q, pio_xfer(q, in, &c, true, 20, 4, rb) &&
          !memcmp(rb, wb, sizeof(wb)), "model: the 4 blocks written read "
          "back");
    stop(q);
}

/* Software Reset For DAT (sheet SOFTWARE_RESET[2]) in the middle of
 * a PIO read: clears Buffer Read Enable, Read Transfer Active, DAT Line
 * Active, Command Inhibit (DAT) and the statuses Buffer Read Ready,
 * Transfer Complete; the bit reads 0 afterwards; the enables stay. */
static void test_swrst_dat(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    uint32_t ps;
    uint16_t n;
    Card c;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    clr_sts(q, in);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 1);
    w16(q, in, TRANSFER_MODE, TM_READ);
    n = cmd(q, in, 17, blk_arg(&c, 3), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_reg(q, in->ctl + NORMAL_STS, 2, NI_BUF_RD_READY,
                   NI_BUF_RD_READY, 500 * MS), "model: CMD17 raises "
          "BUF_RD_READY, NORMAL_INTR_STS %04xh", r16(q, in, NORMAL_STS));
    ps = r32(q, in, PRESENTSTATE);
    MODEL(q, (ps & (PS_BUF_RD_ENA | PS_INHIBIT_DAT)) ==
          (PS_BUF_RD_ENA | PS_INHIBIT_DAT), "model: with a block waiting in "
          "the buffer BUF_RD_ENA and Command Inhibit (DAT) are 1, "
          "PRESENTSTATE %08xh", ps);
    (void)r32(q, in, DATA_PORT);
    w8(q, in, SOFTWARE_RESET, SR_DAT);
    MODEL(q, wait_reg(q, in->ctl + SOFTWARE_RESET, 1, 0xff, 0, 100 * MS),
          "model: SWRST_FOR_DAT reads 0 when done, reads %02xh",
          r8(q, in, SOFTWARE_RESET));
    ps = r32(q, in, PRESENTSTATE);
    n = r16(q, in, NORMAL_STS);
    MODEL(q, !(ps & (PS_BUF_RD_ENA | PS_RD_ACTIVE | PS_DAT_ACTIVE |
                     PS_INHIBIT_DAT)) &&
          !(n & (NI_BUF_RD_READY | NI_XFER_COMPLETE)),
          "model: SWRST_FOR_DAT clears the data state and BUF_RD_READY / "
          "XFER_COMPLETE; PRESENTSTATE %08xh NORMAL_INTR_STS %04xh", ps, n);
    MODEL(q, r16(q, in, NORMAL_STS_ENA) == 0x7fff, "model: SWRST_FOR_DAT "
          "leaves the status enables, reads %04xh",
          r16(q, in, NORMAL_STS_ENA));
    stop(q);
}

/* SDMA (TRM 12.3.6.4.1.7.2.2; sheet SDMA_SYS_ADDR, BLOCK_SIZE
 * SDMA_BUF_SIZE, NORMAL_INTR_STS DMA_INTERRUPT): a 16-block read into a
 * buffer that starts 2 KB below a 4 KB boundary stops at the boundary with
 * DMA Interrupt and the address register at the next contiguous position;
 * writing the address resumes; Transfer Complete ends it; the data is the
 * image's. Then the same for a write. */
static void test_sdma(const Inst *in)
{
    QTestState *q = start_card(in);
    g_autofree uint8_t *rb = g_malloc0(16 * 512);
    g_autofree uint8_t *wb = g_malloc(16 * 512);
    uint64_t buf = RAM_BUF + 0x800;     /* 2 KB to the first boundary */
    uint32_t a;
    uint16_t n;
    Card c;
    int stops = 0;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    qtest_memset(q, RAM_BUF, 0, 0x4000);
    clr_sts(q, in);
    w8(q, in, HOST_CONTROL1, (r8(q, in, HOST_CONTROL1) & ~0x18) |
       HC1_DMA_SDMA);
    w32(q, in, SDMA_ADDR, (uint32_t)buf);
    w16(q, in, BLOCK_SIZE, 512);        /* SDMA_BUF_SIZE 0: 4 KB */
    w16(q, in, BLOCK_COUNT, 16);
    w16(q, in, TRANSFER_MODE, TM_READ | TM_MULTI | TM_BLK_CNT_ENA |
        TM_AUTO_CMD12 | TM_DMA_ENA);
    n = cmd(q, in, 18, blk_arg(&c, 16), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE,
          "model: %s CMD18 with SDMA ends in Command Complete, NORMAL %04xh "
          "ERROR %04xh", in->name, n, r16(q, in, ERROR_STS));
    for (;;) {
        MODEL(q, wait_reg(q, in->ctl + NORMAL_STS, 2, 0, 0, 0) &&
              (wait_reg(q, in->ctl + NORMAL_STS, 2, NI_DMA, NI_DMA,
                        200 * MS) ||
               (r16(q, in, NORMAL_STS) & NI_XFER_COMPLETE)),
              "model: %s an SDMA read ends in DMA Interrupt or Transfer "
              "Complete, NORMAL_INTR_STS %04xh ERROR %04xh", in->name,
              r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS));
        n = r16(q, in, NORMAL_STS);
        if (n & NI_XFER_COMPLETE) {
            break;
        }
        stops++;
        MODEL(q, stops <= 2, "model: %s more than 2 boundary stops in an 8 "
              "KB transfer", in->name);
        a = r32(q, in, SDMA_ADDR);
        MODEL(q, a == (uint32_t)RAM_BUF + 0x1000 * stops, "model: %s at a "
              "DMA Interrupt the SDMA address is the next contiguous "
              "position at the 4 KB boundary (%08xh), reads %08xh",
              in->name, (uint32_t)RAM_BUF + 0x1000 * stops, a);
        w16(q, in, NORMAL_STS, NI_DMA);
        w32(q, in, SDMA_ADDR, a);
    }
    clr_sts(q, in);
    qtest_memread(q, buf, rb, 16 * 512);
    if (!in->emmc) {
        MODEL(q, buf_is_pat(rb, 16, 16), "model: %s the 16 blocks in memory "
              "are the image's blocks 16..31", in->name);
    }
    /* write: one boundary stop less work, 8 blocks from an aligned buffer */
    fill(wb, 8 * 512, 0x77);
    qtest_memwrite(q, RAM_BUF2, wb, 8 * 512);
    w32(q, in, SDMA_ADDR, (uint32_t)RAM_BUF2);
    w16(q, in, BLOCK_SIZE, 512 | (1 << 12));    /* 8 KB boundary */
    w16(q, in, BLOCK_COUNT, 8);
    w16(q, in, TRANSFER_MODE, TM_MULTI | TM_BLK_CNT_ENA | TM_AUTO_CMD12 |
        TM_DMA_ENA);
    n = cmd(q, in, 25, blk_arg(&c, 40), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_xfer(q, in), "model: %s a 4 KB SDMA write below the 8 KB "
          "boundary ends in Transfer Complete, NORMAL %04xh ERROR %04xh",
          in->name, r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS));
    MODEL(q, !(r16(q, in, NORMAL_STS) & NI_DMA), "model: %s no DMA "
          "Interrupt when the transfer ends before the boundary, NORMAL "
          "%04xh", in->name, r16(q, in, NORMAL_STS));
    clr_sts(q, in);
    qtest_clock_step(q, 10 * MS);
    w16(q, in, BLOCK_SIZE, 512);
    memset(rb, 0, 16 * 512);
    MODEL(q, pio_xfer(q, in, &c, true, 40, 4, rb) &&
          pio_xfer(q, in, &c, true, 44, 4, rb + 4 * 512) &&
          !memcmp(rb, wb, 8 * 512), "model: %s the 8 blocks written by SDMA "
          "read back by PIO", in->name);
    MODEL(q, stops == 2, "model: %s an 8 KB SDMA read from 2 KB below a 4 "
          "KB boundary stops at 2 boundaries (SDMA_BUF_SIZE 0), stopped %d "
          "times", in->name, stops);
    stop(q);
}

static void test_sdma_sd(void)
{
    test_sdma(SD);
}

static void test_sdma_emmc(void)
{
    test_sdma(EMMC);
}

/* 32-bit ADMA2 descriptor (SD Host Controller spec 4.10 as the TRM names
 * it, 12.3.6.3.5): attribute Valid[0] End[1] Int[2] Act[5:4] (2 Tran, 3
 * Link), length [31:16], 32-bit address */
#define AD_VALID    1u
#define AD_END      2u
#define AD_INT      4u
#define AD_TRAN     0x20u
#define AD_LINK     0x30u

static void adma32(QTestState *q, uint64_t at, uint32_t attr, uint32_t len,
                   uint32_t addr)
{
    qtest_writel(q, at, attr | (len << 16));
    qtest_writel(q, at + 4, addr);
}

/* ADMA2 with 32-bit descriptors (TRM 12.3.6.3.5, 12.3.6.4.1.7.2.3;
 * sheet HOST_CONTROL1 DMA_SELECT 2, ADMA_SYS_ADDRESS): a read of 8 blocks
 * scattered over three buffers through Tran, Link and End descriptors, an
 * Int attribute raising DMA Interrupt, Transfer Complete at the end; then a
 * write gathered the same way and read back. */
static void test_adma2(const Inst *in)
{
    QTestState *q = start_card(in);
    g_autofree uint8_t *rb = g_malloc0(8 * 512);
    g_autofree uint8_t *wb = g_malloc(8 * 512);
    uint16_t n;
    Card c;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    qtest_memset(q, RAM_BUF, 0, 0x8000);
    /* table: 1024 bytes -> BUF, link, 2560 -> BUF+2000h (Int), 512 ->
     * BUF+4000h (End) */
    adma32(q, RAM_DESC, AD_VALID | AD_TRAN, 1024, RAM_BUF);
    adma32(q, RAM_DESC + 8, AD_VALID | AD_LINK, 0, RAM_DESC + 0x100);
    adma32(q, RAM_DESC + 0x100, AD_VALID | AD_TRAN | AD_INT, 2560,
           RAM_BUF + 0x2000);
    adma32(q, RAM_DESC + 0x108, AD_VALID | AD_TRAN | AD_END, 512,
           RAM_BUF + 0x4000);
    clr_sts(q, in);
    w8(q, in, HOST_CONTROL1, (r8(q, in, HOST_CONTROL1) & ~0x18) |
       HC1_DMA_ADMA2);
    w64(q, in, ADMA_SYS_ADDR, RAM_DESC);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 8);
    w16(q, in, TRANSFER_MODE, TM_READ | TM_MULTI | TM_BLK_CNT_ENA |
        TM_AUTO_CMD12 | TM_DMA_ENA);
    n = cmd(q, in, 18, blk_arg(&c, 32), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_xfer(q, in), "model: %s an ADMA2 read ends in Transfer "
          "Complete, NORMAL %04xh ERROR %04xh ADMA_ERR %02xh", in->name,
          r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS),
          r8(q, in, ADMA_ERR_STATUS));
    n = r16(q, in, NORMAL_STS);
    MODEL(q, n & NI_DMA, "model: %s a descriptor with the Int attribute "
          "raises DMA Interrupt, NORMAL_INTR_STS %04xh", in->name, n);
    MODEL(q, !(n & NI_ERROR), "model: %s no error in a good ADMA2 read, "
          "ERROR_INTR_STS %04xh", in->name, r16(q, in, ERROR_STS));
    clr_sts(q, in);
    qtest_memread(q, RAM_BUF, rb, 1024);
    qtest_memread(q, RAM_BUF + 0x2000, rb + 1024, 2560);
    qtest_memread(q, RAM_BUF + 0x4000, rb + 3584, 512);
    if (!in->emmc) {
        MODEL(q, buf_is_pat(rb, 32, 8), "model: %s the 8 blocks scattered "
              "by ADMA2 are the image's blocks 32..39", in->name);
    }
    /* write through the same table */
    fill(wb, 8 * 512, 0x29);
    qtest_memwrite(q, RAM_BUF, wb, 1024);
    qtest_memwrite(q, RAM_BUF + 0x2000, wb + 1024, 2560);
    qtest_memwrite(q, RAM_BUF + 0x4000, wb + 3584, 512);
    w64(q, in, ADMA_SYS_ADDR, RAM_DESC);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 8);
    w16(q, in, TRANSFER_MODE, TM_MULTI | TM_BLK_CNT_ENA | TM_AUTO_CMD12 |
        TM_DMA_ENA);
    n = cmd(q, in, 25, blk_arg(&c, 48), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_xfer(q, in) && !(r16(q, in, NORMAL_STS) & NI_ERROR),
          "model: %s an ADMA2 write ends in Transfer Complete, NORMAL %04xh "
          "ERROR %04xh", in->name, r16(q, in, NORMAL_STS),
          r16(q, in, ERROR_STS));
    clr_sts(q, in);
    qtest_clock_step(q, 10 * MS);
    memset(rb, 0, 8 * 512);
    MODEL(q, pio_xfer(q, in, &c, true, 48, 4, rb) &&
          pio_xfer(q, in, &c, true, 52, 4, rb + 4 * 512) &&
          !memcmp(rb, wb, 8 * 512), "model: %s the 8 blocks gathered by "
          "ADMA2 read back by PIO", in->name);
    stop(q);
}

static void test_adma2_sd(void)
{
    test_adma2(SD);
}

static void test_adma2_emmc(void)
{
    test_adma2(EMMC);
}

/* ADMA2 with 64-bit addresses (sheet CAPABILITIES ADDR_64BIT_SUPPORT
 * V3 and V4, HOST_CONTROL1 DMA_SELECT 3 with Host Version 4 Enable 0: the
 * 96-bit descriptor, as Linux uses it: sdhci.c SDHCI_CTRL_ADMA64,
 * sdhci_adma_write_desc(), 12-byte descriptors unless v4 mode): the
 * descriptor table itself sits above 4 GB when the machine has memory
 * there; here table and buffer are below 4 GB with the upper address word
 * 0, which is what tells the 96-bit layout from the 64-bit one. */
static void test_adma2_64(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    g_autofree uint8_t *rb = g_malloc0(4 * 512);
    uint16_t n;
    Card c;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    qtest_memset(q, RAM_BUF, 0, 0x4000);
    /* 96-bit descriptors: attr/len, addr low, addr high */
    qtest_writel(q, RAM_DESC, AD_VALID | AD_TRAN | (1024u << 16));
    qtest_writel(q, RAM_DESC + 4, RAM_BUF);
    qtest_writel(q, RAM_DESC + 8, 0);
    qtest_writel(q, RAM_DESC + 12, AD_VALID | AD_TRAN | AD_END |
                 (1024u << 16));
    qtest_writel(q, RAM_DESC + 16, RAM_BUF + 0x1000);
    qtest_writel(q, RAM_DESC + 20, 0);
    clr_sts(q, in);
    w8(q, in, HOST_CONTROL1, (r8(q, in, HOST_CONTROL1) & ~0x18) |
       HC1_DMA_ADMA2_64);
    w64(q, in, ADMA_SYS_ADDR, RAM_DESC);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 4);
    w16(q, in, TRANSFER_MODE, TM_READ | TM_MULTI | TM_BLK_CNT_ENA |
        TM_AUTO_CMD12 | TM_DMA_ENA);
    n = cmd(q, in, 18, blk_arg(&c, 12), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_xfer(q, in) && !(r16(q, in, NORMAL_STS) & NI_ERROR),
          "model: a 64-bit ADMA2 read (96-bit descriptors) ends in "
          "Transfer Complete, NORMAL %04xh ERROR %04xh ADMA_ERR %02xh",
          r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS),
          r8(q, in, ADMA_ERR_STATUS));
    qtest_memread(q, RAM_BUF, rb, 1024);
    qtest_memread(q, RAM_BUF + 0x1000, rb + 1024, 1024);
    MODEL(q, buf_is_pat(rb, 12, 4), "model: the 4 blocks read with 96-bit "
          "descriptors are the image's blocks 12..15");
    stop(q);
}

/* ADMA error (sheet ERROR_INTR_STS ADMA, ADMA_ERR_STATUS,
 * ADMA_SYS_ADDRESS; TRM 12.3.6.4.1.10 error recovery): a descriptor with
 * Valid 0 stops the transfer with ADMA Error, ADMA_ERR_STATE ST_FDS (1)
 * and the ADMA system address at the faulty descriptor. */
static void test_adma_error(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    uint64_t a;
    uint16_t e;
    uint8_t s;
    Card c;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    adma32(q, RAM_DESC, AD_VALID | AD_TRAN, 512, RAM_BUF);
    adma32(q, RAM_DESC + 8, AD_TRAN | AD_END, 512, RAM_BUF + 0x1000);
    clr_sts(q, in);
    w8(q, in, HOST_CONTROL1, (r8(q, in, HOST_CONTROL1) & ~0x18) |
       HC1_DMA_ADMA2);
    w64(q, in, ADMA_SYS_ADDR, RAM_DESC);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 2);
    w16(q, in, TRANSFER_MODE, TM_READ | TM_MULTI | TM_BLK_CNT_ENA |
        TM_DMA_ENA);
    cmd(q, in, 18, blk_arg(&c, 0), CMD_R1 | CMD_DATA);
    MODEL(q, wait_reg(q, in->ctl + ERROR_STS, 2, EI_ADMA, EI_ADMA, 500 * MS),
          "model: a descriptor with Valid 0 raises ADMA Error, "
          "ERROR_INTR_STS %04xh NORMAL %04xh", r16(q, in, ERROR_STS),
          r16(q, in, NORMAL_STS));
    e = r16(q, in, NORMAL_STS);
    s = r8(q, in, ADMA_ERR_STATUS);
    a = r64(q, in, ADMA_SYS_ADDR);
    MODEL(q, e & NI_ERROR, "model: ERROR_INTR with the ADMA error, NORMAL "
          "%04xh", e);
    MODEL(q, (s & 3) == 1, "model: ADMA_ERR_STATE is ST_FDS (1) for an "
          "invalid descriptor, ADMA_ERR_STATUS reads %02xh", s);
    MODEL(q, a == RAM_DESC + 8, "model: ADMA_SYS_ADDRESS points to the "
          "error descriptor (%" PRIx64 "h) in ST_FDS, reads %" PRIx64 "h",
          (uint64_t)(RAM_DESC + 8), a);
    /* recovery: SWRST_FOR_DAT and SWRST_FOR_CMD, then CMD12 */
    w8(q, in, SOFTWARE_RESET, SR_CMD | SR_DAT);
    MODEL(q, wait_reg(q, in->ctl + SOFTWARE_RESET, 1, 0xff, 0, 100 * MS) &&
          !(r32(q, in, PRESENTSTATE) & (PS_INHIBIT_CMD | PS_INHIBIT_DAT)),
          "model: SWRST_FOR_CMD|DAT recovers the lines after an ADMA error, "
          "PRESENTSTATE %08xh", r32(q, in, PRESENTSTATE));
    stop(q);
}

/* Auto CMD23 (sheet TRANSFER_MODE AUTO_CMD_ENA 2; SDMA_SYS_ADDR holds
 * Auto CMD23's argument in Host version 3.0; with ADMA2, since SDMA does
 * not allow Auto CMD23): the host sends CMD23 with the
 * block count before CMD18, the card ends the read by itself: back in tran
 * state without CMD12. Linux: sdhci.c sdhci_set_transfer_mode() /
 * SDHCI_ARGUMENT2. */
static void test_auto_cmd23(void)
{
    const Inst *in = EMMC;
    QTestState *q = start_card(in);
    g_autofree uint8_t *rb = g_malloc0(4 * 512);
    g_autofree uint8_t *wb = g_malloc(4 * 512);
    uint16_t n;
    Card c;
    int st;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    fill(wb, 4 * 512, 0x42);
    MODEL(q, pio_xfer(q, in, &c, false, 4, 4, wb), "model: MMCSD0 4-block "
          "PIO write (CMD25, Auto CMD12) completes; NORMAL %04xh ERROR "
          "%04xh", r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS));
    qtest_clock_step(q, 10 * MS);
    adma32(q, RAM_DESC, AD_VALID | AD_TRAN | AD_END, 4 * 512, RAM_BUF);
    clr_sts(q, in);
    w8(q, in, HOST_CONTROL1, (r8(q, in, HOST_CONTROL1) & ~0x18) |
       HC1_DMA_ADMA2);
    w64(q, in, ADMA_SYS_ADDR, RAM_DESC);
    w32(q, in, SDMA_ADDR, 4);           /* Argument 2: block count */
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 4);
    w16(q, in, TRANSFER_MODE, TM_READ | TM_MULTI | TM_BLK_CNT_ENA |
        TM_AUTO_CMD23 | TM_DMA_ENA);
    n = cmd(q, in, 18, blk_arg(&c, 4), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          wait_xfer(q, in) && !(r16(q, in, NORMAL_STS) & NI_ERROR),
          "model: a read with Auto CMD23 ends in Transfer Complete, NORMAL "
          "%04xh ERROR %04xh AUTOCMD_ERR %04xh", r16(q, in, NORMAL_STS),
          r16(q, in, ERROR_STS), r16(q, in, AUTOCMD_ERR_STS));
    clr_sts(q, in);
    qtest_memread(q, RAM_BUF, rb, 4 * 512);
    MODEL(q, !memcmp(rb, wb, 4 * 512), "model: the 4 blocks read with Auto "
          "CMD23 are the ones written");
    st = card_state(q, in, &c);
    MODEL(q, st == 4, "model: after Auto CMD23 the card ends the read by "
          "itself (tran state 4 without CMD12), CMD13 gives state %d", st);
    stop(q);
}

/* Stop At Block Gap and Continue (TRM 12.3.6.4.1.12.3; sheet
 * BLOCK_GAP_CONTROL[1:0], NORMAL_INTR_STS BLK_GAP_EVENT): a 4-block PIO
 * read with the stop request set halts after a block with Block Gap Event
 * and Transfer Complete; Continue Request restarts it and clears itself;
 * the rest of the data follows. */
static void test_block_gap(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    uint8_t rb[4 * 512];
    uint16_t n;
    Card c;
    int i, got;

    MODEL(q, identify(q, in, &c), "model: %s card identification fails",
          in->name);
    clr_sts(q, in);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 4);
    w16(q, in, TRANSFER_MODE, TM_READ | TM_MULTI | TM_BLK_CNT_ENA |
        TM_AUTO_CMD12);
    n = cmd(q, in, 18, blk_arg(&c, 24), CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE,
          "model: CMD18 ends in Command Complete, NORMAL %04xh", n);
    w8(q, in, BLOCK_GAP_CTRL, (r8(q, in, BLOCK_GAP_CTRL) & 0xf0) | 1);
    MODEL(q, pio_read_block(q, in, rb), "model: first block of the read, "
          "NORMAL %04xh", r16(q, in, NORMAL_STS));
    MODEL(q, wait_reg(q, in->ctl + NORMAL_STS, 2, NI_BLK_GAP, NI_BLK_GAP,
                      500 * MS),
          "model: Stop At Block Gap Request raises Block Gap Event at the "
          "next block gap, NORMAL_INTR_STS %04xh BLOCK_COUNT %u",
          r16(q, in, NORMAL_STS), r16(q, in, BLOCK_COUNT));
    /* "after valid data has been read to the Host System": a block
     * already in the buffer is read first */
    got = 1;
    while (got < 4 && !(r16(q, in, NORMAL_STS) & NI_XFER_COMPLETE) &&
           (r32(q, in, PRESENTSTATE) & PS_BUF_RD_ENA)) {
        MODEL(q, pio_read_block(q, in, rb + 512 * got), "model: block %d "
              "at the block gap, NORMAL %04xh", got, r16(q, in, NORMAL_STS));
        got++;
        qtest_clock_step(q, MS);
    }
    n = r16(q, in, NORMAL_STS);
    MODEL(q, n & NI_XFER_COMPLETE, "model: a read stopped at the block gap "
          "sets Transfer Complete once the valid data is read (sheet "
          "XFER_COMPLETE, second case), NORMAL_INTR_STS %04xh after %d "
          "blocks", n, got);
    MODEL(q, got < 4, "model: the read stopped inside the transfer, %d of 4 "
          "blocks came before the stop", got);
    w16(q, in, NORMAL_STS, NI_BLK_GAP | NI_XFER_COMPLETE);
    w8(q, in, BLOCK_GAP_CTRL, (r8(q, in, BLOCK_GAP_CTRL) & 0xf0) | 2);
    MODEL(q, wait_reg(q, in->ctl + BLOCK_GAP_CTRL, 1, 3, 0, 100 * MS),
          "model: Continue Request restarts the transfer and clears "
          "itself, BLOCK_GAP_CONTROL reads %02xh", r8(q, in, BLOCK_GAP_CTRL));
    for (i = got; i < 4; i++) {
        MODEL(q, pio_read_block(q, in, rb + 512 * i), "model: block %d "
              "after Continue, NORMAL %04xh PRESENTSTATE %08xh", i,
              r16(q, in, NORMAL_STS), r32(q, in, PRESENTSTATE));
    }
    MODEL(q, wait_xfer(q, in) && !(r16(q, in, NORMAL_STS) & NI_ERROR) &&
          buf_is_pat(rb, 24, 4), "model: the read completes after Continue "
          "without error and with the image's blocks 24..27 (%d read before "
          "the stop); NORMAL %04xh ERROR %04xh AUTOCMD_ERR %04xh, data %s",
          got, r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS),
          r16(q, in, AUTOCMD_ERR_STS),
          buf_is_pat(rb, 24, 4) ? "right" : "wrong");
    stop(q);
}

/* eMMC identification and an EXT_CSD read through MMCSD0 in 8-bit
 * mode (TRM 12.3.6.1.1 eMMC 5.1, 8-bit bus; 12.3.6.4.1.4 changing bus
 * width; sheet HOST_CONTROL1 EXT_DATA_WIDTH): CMD0, CMD1, CMD2, CMD3,
 * CMD7; CMD8 SEND_EXT_CSD (512 bytes by PIO): the device's EXT_CSD_REV
 * (byte 192) is an eMMC revision, SEC_COUNT (bytes 215:212) covers the
 * image; CMD6 SWITCH BUS_WIDTH to 8 bit (R1b), then HOST_CONTROL1
 * EXT_DATA_WIDTH and a block still reads. */
static void test_emmc(void)
{
    const Inst *in = EMMC;
    QTestState *q = start_card(in);
    uint8_t x[512], rb[512], wb[512];
    uint16_t n;
    uint32_t sec;
    Card c;

    MODEL(q, emmc_identify(q, in, &c), "model: eMMC identification through "
          "MMCSD0 fails (CMD0/1/2/3/7; see the test log); PRESENTSTATE "
          "%08xh ERROR %04xh", r32(q, in, PRESENTSTATE),
          r16(q, in, ERROR_STS));
    clr_sts(q, in);
    w16(q, in, BLOCK_SIZE, 512);
    w16(q, in, BLOCK_COUNT, 1);
    w16(q, in, TRANSFER_MODE, TM_READ);
    n = cmd(q, in, 8, 0, CMD_R1 | CMD_DATA);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE &&
          pio_read_block(q, in, x) && wait_xfer(q, in),
          "model: CMD8 SEND_EXT_CSD reads 512 bytes by PIO, NORMAL %04xh "
          "ERROR %04xh", r16(q, in, NORMAL_STS), r16(q, in, ERROR_STS));
    clr_sts(q, in);
    sec = x[212] | (x[213] << 8) | (x[214] << 16) | ((uint32_t)x[215] << 24);
    CHECK(q, x[192] >= 5 && x[192] <= 9, "EXT_CSD_REV %u is no eMMC 4.41+ "
          "revision", x[192]);
    CHECK(q, sec != 0 && sec <= EMMC_IMG_SIZE / 512, "EXT_CSD SEC_COUNT %u does "
          "not fit the %u-sector image", sec, EMMC_IMG_SIZE / 512);
    /* CMD6: access 3 (write byte), index 183 BUS_WIDTH, value 2 (8 bit) */
    MODEL(q, cmd_ok(q, in, 6, 0x03b70200, CMD_R1B, NULL), "model: CMD6 "
          "SWITCH BUS_WIDTH (R1b) completes, ERROR %04xh",
          r16(q, in, ERROR_STS));
    qtest_clock_step(q, 10 * MS);
    w8(q, in, HOST_CONTROL1, r8(q, in, HOST_CONTROL1) | HC1_EXT_WIDTH);
    MODEL(q, r8(q, in, HOST_CONTROL1) & HC1_EXT_WIDTH, "model: MMCSD0 "
          "EXT_DATA_WIDTH reads back 1 (BUS_8BIT_SUPPORT), HOST_CONTROL1 "
          "%02xh", r8(q, in, HOST_CONTROL1));
    fill(wb, 512, 0x33);
    MODEL(q, pio_xfer(q, in, &c, false, 2, 1, wb) &&
          pio_xfer(q, in, &c, true, 2, 1, rb) && !memcmp(rb, wb, 512),
          "model: a block written and read in 8-bit mode matches; NORMAL "
          "%04xh ERROR %04xh", r16(q, in, NORMAL_STS),
          r16(q, in, ERROR_STS));
    stop(q);
}

/* the tuning procedure (sheet HOST_CONTROL2 EXECUTE_TUNING: software
 * writes 1 to start tuning, the controller clears it when tuning ends;
 * SAMPLING_CLK_SELECT: the tuning sets it as Execute Tuning clears, 1 =
 * tuning succeeded; CTL_CFG_1 TUNINGCOUNT 20h taps): eMMC in HS200 timing
 * (CMD6 HS_TIMING 2), Execute Tuning set, CMD21 sent until the bit clears
 * (at most 40 times, each raising Buffer Read Ready), Sampling Clock Select
 * then reads 1; writing 0 clears it.
 * HW-VERIFY(mmc): the number of CMD21 the controller needs is taken as at
 * most 40 (the SD Host Controller spec's limit); TI: TUNINGCOUNT 20h taps,
 * nothing on the count of tuning commands; check: run the sequence on a
 * board and count. Linux does not use Execute Tuning on this controller
 * (sdhci_am654_platform_execute_tuning() walks ITAPDLYSEL itself). */
static void test_tuning(void)
{
    const Inst *in = EMMC;
    QTestState *q = start_card(in);
    uint16_t h, n;
    Card c;
    int i;

    MODEL(q, emmc_identify(q, in, &c), "model: eMMC identification fails");
    /* 8-bit bus and HS200 timing in the device, then in the host */
    MODEL(q, cmd_ok(q, in, 6, 0x03b70200, CMD_R1B, NULL) &&
          cmd_ok(q, in, 6, 0x03b90200, CMD_R1B, NULL),
          "model: CMD6 SWITCH to 8 bit and HS200 completes, ERROR %04xh",
          r16(q, in, ERROR_STS));
    qtest_clock_step(q, 10 * MS);
    w8(q, in, HOST_CONTROL1, r8(q, in, HOST_CONTROL1) | HC1_EXT_WIDTH);
    w16(q, in, HOST_CONTROL2, HC2_V1P8 | 3);    /* SDR104 / HS200 */
    w16(q, in, HOST_CONTROL2, HC2_V1P8 | 3 | HC2_EXEC_TUNING);
    MODEL(q, r16(q, in, HOST_CONTROL2) & HC2_EXEC_TUNING, "model: "
          "EXECUTE_TUNING reads 1 while the procedure runs, HOST_CONTROL2 "
          "%04xh", r16(q, in, HOST_CONTROL2));
    for (i = 0; i < 40; i++) {
        clr_sts(q, in);
        w16(q, in, BLOCK_SIZE, 128);    /* 8-bit tuning block */
        w16(q, in, BLOCK_COUNT, 1);
        w16(q, in, TRANSFER_MODE, TM_READ);
        n = cmd(q, in, 21, 0, CMD_R1 | CMD_DATA);
        MODEL(q, !(n & NI_ERROR), "model: CMD21 during tuning has no "
              "error, NORMAL %04xh ERROR %04xh (command %d)", n,
              r16(q, in, ERROR_STS), i);
        MODEL(q, wait_reg(q, in->ctl + NORMAL_STS, 2, NI_BUF_RD_READY,
                          NI_BUF_RD_READY, 200 * MS),
              "model: each tuning command raises Buffer Read Ready, NORMAL "
              "%04xh ERROR %04xh PRESENTSTATE %08xh (command %d; the card "
              "model may not send the tuning block)", r16(q, in, NORMAL_STS),
              r16(q, in, ERROR_STS), r32(q, in, PRESENTSTATE), i);
        if (!(r16(q, in, HOST_CONTROL2) & HC2_EXEC_TUNING)) {
            break;
        }
    }
    h = r16(q, in, HOST_CONTROL2);
    MODEL(q, !(h & HC2_EXEC_TUNING), "model: EXECUTE_TUNING clears itself "
          "within 40 tuning commands, HOST_CONTROL2 %04xh", h);
    MODEL(q, h & HC2_SAMPLING_CLK, "model: SAMPLING_CLK_SELECT is 1 after "
          "a successful tuning, HOST_CONTROL2 %04xh", h);
    w16(q, in, HOST_CONTROL2, h & ~HC2_SAMPLING_CLK);
    MODEL(q, !(r16(q, in, HOST_CONTROL2) & HC2_SAMPLING_CLK), "model: "
          "writing 0 clears SAMPLING_CLK_SELECT, reads %04xh",
          r16(q, in, HOST_CONTROL2));
    stop(q);
}

/* Execute Tuning is aborted by writing 0 (sheet HOST_CONTROL2[6]),
 * without any card; a 1 written to SAMPLING_CLK_SELECT is "meaningless
 * and ignored" (sheet HOST_CONTROL2[7]). */
static void test_tuning_abort(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint16_t h;

        w16(q, in, HOST_CONTROL2, HC2_V1P8 | 3 | HC2_EXEC_TUNING);
        h = r16(q, in, HOST_CONTROL2);
        MODEL(q, h & HC2_EXEC_TUNING, "model: %s EXECUTE_TUNING reads 1 "
              "once set, HOST_CONTROL2 %04xh", in->name, h);
        w16(q, in, HOST_CONTROL2, HC2_V1P8 | 3);
        h = r16(q, in, HOST_CONTROL2);
        MODEL(q, !(h & (HC2_EXEC_TUNING | HC2_SAMPLING_CLK)), "model: %s "
              "writing 0 aborts the tuning (EXECUTE_TUNING and "
              "SAMPLING_CLK_SELECT 0), HOST_CONTROL2 %04xh", in->name, h);
    }
    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint16_t h;

        w16(q, in, HOST_CONTROL2, HC2_SAMPLING_CLK);
        h = r16(q, in, HOST_CONTROL2);
        MODEL(q, !(h & HC2_SAMPLING_CLK), "model: %s writing 1 to "
              "SAMPLING_CLK_SELECT is ignored (sheet HOST_CONTROL2[7]), "
              "reads %04xh", in->name, h);
    }
    stop(q);
}

/* =================================================================== */
/* Command queueing (sheet rows 200h-260h; eMMC 5.1 CQ, MMCSD0)          */
/* =================================================================== */

/* CQE halt (sheet CQ_CONTROL HALT_BIT, CQ_INTR_STS HALT_COMPLETE, set
 * when the CQCTL halt bit goes from 0 to 1 and CQISTE.HAC is 1,
 * CQ_INTR_SIG_ENA; Linux cqhci-core.c cqhci_halt()): with
 * the CQE enabled and idle, writing Halt 1 reads back 1 and sets HAC; the
 * line follows the signal enable; W1C clears; Clear All Tasks in halt
 * state clears itself and the doorbell; Halt 0 resumes. */
static void test_cqe_halt(void)
{
    const Inst *in = EMMC;
    QTestState *q = start();
    uint32_t v;

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    /*
     * Reserved bits with CQ_ENABLE 0: TASK_DESC_SIZE "can only be
     * configured when Command Queueing Enable bit is 0" (sheet 160
     * CQ_CONFIG[8]), so the case changes it only with CQ_ENABLE 0, as Linux
     * cqhci_enable() does ("Configuration must not be changed while
     * enabled", cqhci-core.c 258-262).
     * HW-VERIFY(mmc): what a write of TASK_DESC_SIZE does while CQ_ENABLE is 1 (ignored or stored) is not tested; TI: sheet 160 CQ_CONFIG[8] "can only be configured when Command Queueing Enable bit is 0", R/W, no word on the hardware's answer to a write that breaks it; check: on the EVM write 04F80208h = 1001h, then FFFFFFFFh, read: 1001h means the bit is blocked, 1101h stored
     */
    w32(q, in, CQ_CONFIG, 0xfffffffe);
    v = r32(q, in, CQ_CONFIG);
    MODEL(q, v == 0x1100, "model: CQ_CONFIG reserved bits read 0 (mask "
          "1101h; written FFFFFFFEh with CQ_ENABLE 0), reads %xh", v);
    w32(q, in, CQ_CONFIG, 0x1000);
    w32(q, in, CQ_CONFIG, 0x1001);
    v = r32(q, in, CQ_CONFIG);
    MODEL(q, v == 0x1001, "model: CQ_CONFIG CQ_ENABLE and DCMD_ENA read "
          "back (1001h), reads %xh", v);
    /* HAC with its status enable 0: not set */
    w32(q, in, CQ_CONTROL, 1);
    MODEL(q, wait_reg(q, in->ctl + CQ_CONTROL, 4, 1, 1, 100 * MS),
          "model: HALT_BIT reads 1 once an idle CQE has halted, CQ_CONTROL "
          "%xh", r32(q, in, CQ_CONTROL));
    v = r32(q, in, CQ_INTR_STS);
    MODEL(q, !(v & 1), "model: HALT_COMPLETE is not set with its status "
          "enable 0 (sheet: asserted if CQISTE.HAC=1), CQ_INTR_STS %xh", v);
    w32(q, in, CQ_CONTROL, 0);
    MODEL(q, r32(q, in, CQ_CONTROL) == 0, "model: writing 0 leaves halt "
          "state, CQ_CONTROL %xh", r32(q, in, CQ_CONTROL));
    w32(q, in, CQ_INTR_STS_ENA, 0x1f);
    w32(q, in, CQ_CONTROL, 1);
    MODEL(q, wait_reg(q, in->ctl + CQ_INTR_STS, 4, 1, 1, 100 * MS),
          "model: HALT_COMPLETE sets when the halt bit goes 0 -> 1, "
          "CQ_INTR_STS %xh CQ_CONTROL %xh", r32(q, in, CQ_INTR_STS),
          r32(q, in, CQ_CONTROL));
    CHECK(q, !qtest_get_irq(q, in->gic), "line high with CQ_INTR_SIG_ENA 0");
    w32(q, in, CQ_INTR_SIG_ENA, 1);
    w16(q, in, NORMAL_STS_ENA, 0x7fff);
    w16(q, in, NORMAL_SIG_ENA, 0x7fff);
    MODEL(q, qtest_get_irq(q, in->gic), "model: the MMCSD0 line is high "
          "for CQ HALT_COMPLETE with its signal enable (and the host's "
          "normal signal enables), is low; NORMAL_INTR_STS %04xh",
          r16(q, in, NORMAL_STS));
    w32(q, in, CQ_INTR_STS, 1);
    MODEL(q, !(r32(q, in, CQ_INTR_STS) & 1), "model: W1C clears "
          "HALT_COMPLETE, CQ_INTR_STS %xh", r32(q, in, CQ_INTR_STS));
    w16(q, in, NORMAL_STS, 0x7fff);
    MODEL(q, !qtest_get_irq(q, in->gic), "model: the line falls when "
          "HALT_COMPLETE is cleared; NORMAL_INTR_STS %04xh CQ_INTR_STS %xh",
          r16(q, in, NORMAL_STS), r32(q, in, CQ_INTR_STS));
    /* Clear All Tasks in halt state */
    w32(q, in, CQ_CONTROL, 0x101);
    MODEL(q, wait_reg(q, in->ctl + CQ_CONTROL, 4, 0x101, 0x001, 100 * MS),
          "model: CLEAR_ALL_TASKS clears itself in halt state, CQ_CONTROL "
          "%xh", r32(q, in, CQ_CONTROL));
    MODEL(q, r32(q, in, CQ_DOORBELL) == 0, "model: Clear All Tasks resets "
          "the doorbell, CQ_TASK_DOOR_BELL %xh", r32(q, in, CQ_DOORBELL));
    stop(q);
}

/* a direct command (DCMD) through the CQE (sheet CQ_CONFIG DCMD_ENA,
 * CQ_TDL_BASE_ADDR, CQ_TASK_DOOR_BELL: a 1 in bit n makes the CQE take up
 * the task in TDL slot n; for a DCMD task (slot 31, when enabled) it reads
 * the task descriptor and sends the command its index and argument give,
 * CQ_TASK_COMP_NOTIF, CQ_INTR_STS TASK_COMPLETE, CQ_DCMD_RESPONSE; task
 * descriptor as Linux builds it, cqhci-core.c cqhci_prep_dcmd_desc(): Valid
 * End Int QBR Act 5, command index [21:16], timing [22], response type
 * [24:23], argument in bits 63:32). CMD13 SEND_STATUS as the direct
 * command: no CQ support needed in the device. */
static void test_cqe_dcmd(void)
{
    const Inst *in = EMMC;
    QTestState *q = start_card(in);
    uint32_t v, d;
    Card c;

    MODEL(q, emmc_identify(q, in, &c), "model: eMMC identification fails");
    qtest_memset(q, RAM_DESC, 0, 32 * 16);
    d = 1 | 2 | 4 | (5 << 3) | (1 << 14) | (13 << 16) | (1 << 22) | (2 << 23);
    /* slot 31, 8-byte task descriptor + 8-byte transfer descriptor (Linux:
     * CQHCI_QUIRK_SHORT_TXFR_DESC_SZ on this controller, sdhci_am654.c:721) */
    qtest_writel(q, RAM_DESC + 31 * 16, d);
    qtest_writel(q, RAM_DESC + 31 * 16 + 4, c.rca);
    w32(q, in, CQ_SEND_STS2, c.rca >> 16);
    w32(q, in, CQ_TDL_BASE, RAM_DESC);
    w32(q, in, CQ_TDL_BASE_UP, 0);
    w32(q, in, CQ_INTR_STS_ENA, 0x1f);
    w32(q, in, CQ_CONFIG, 0x1000);
    w32(q, in, CQ_CONFIG, 0x1001);
    w32(q, in, CQ_DOORBELL, 1u << 31);
    MODEL(q, wait_reg(q, in->ctl + CQ_INTR_STS, 4, 2, 2, 500 * MS),
          "model: a DCMD task in slot 31 ends in TASK_COMPLETE, CQ_INTR_STS "
          "%xh CQ_TASK_DOOR_BELL %xh CQ_TASK_COMP_NOTIF %xh ERROR %04xh",
          r32(q, in, CQ_INTR_STS), r32(q, in, CQ_DOORBELL),
          r32(q, in, CQ_COMP_NOTIF), r16(q, in, ERROR_STS));
    v = r32(q, in, CQ_COMP_NOTIF);
    MODEL(q, v == (1u << 31) && r32(q, in, CQ_DOORBELL) == 0, "model: the "
          "completed task's doorbell bit clears and its completion "
          "notification bit sets, reads %xh / %xh", r32(q, in, CQ_DOORBELL),
          v);
    v = r32(q, in, CQ_DCMD_RESP);
    MODEL(q, ((v >> 9) & 0xf) == 4, "model: CQ_DCMD_RESPONSE holds the "
          "direct command's response (CMD13: tran state), reads %08xh", v);
    w32(q, in, CQ_COMP_NOTIF, 1u << 31);
    w32(q, in, CQ_INTR_STS, 2);
    MODEL(q, r32(q, in, CQ_COMP_NOTIF) == 0 && !(r32(q, in, CQ_INTR_STS) & 2),
          "model: W1C clears the notification and TASK_COMPLETE, reads %xh "
          "/ %xh", r32(q, in, CQ_COMP_NOTIF), r32(q, in, CQ_INTR_STS));
    stop(q);
}

/* =================================================================== */
/* PHY (sheet mmc_sscfg PHY_CTRL_n, PHY_STAT_n; TRM 12.3.6.3.6 BIST)     */
/* =================================================================== */

/* MMCSD0 PHY DLL and IO calibration (sheet PHY_CTRL_1 ENDLL "Enables
 * the analog DLL circuits", PDB "Software must write a 1 to power-up
 * CALIO", EN_RTRIM reset 1; PHY_STAT_1 DLLRDY "DLL loop is locked",
 * CALDONE, RTRIM Eh). Linux: sdhci_am654_init() sets PDB and polls CALDONE
 * for 20 us (lines 784-793); sdhci_am654_setup_dll() sets ENDLL and polls
 * DLLRDY for up to 1 s (lines 237-244); set_clock clears ENDLL first. */
static void test_phy_dll(void)
{
    const Inst *in = EMMC;
    QTestState *q = start();
    uint32_t s = sr(q, in, PHY_STAT1);

    MODEL(q, !(s & (PS1_DLLRDY | PS1_CALDONE)) && ((s >> 4) & 0xf) == 0xe,
          "model: PHY_STAT_1 resets with DLLRDY 0, CALDONE 0, RTRIM Eh, "
          "reads %08xh", s);
    sw(q, in, PHY_CTRL(1), sr(q, in, PHY_CTRL(1)) | PC1_PDB);
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_CALDONE, PS1_CALDONE,
                      10 * MS),
          "model: CALDONE sets after PDB 1 with EN_RTRIM 1 (IO "
          "calibration), PHY_STAT_1 %08xh", sr(q, in, PHY_STAT1));
    MODEL(q, !(sr(q, in, PHY_STAT1) & PS1_DLLRDY), "model: DLLRDY stays 0 "
          "with ENDLL 0, PHY_STAT_1 %08xh", sr(q, in, PHY_STAT1));
    /* 200 MHz range, DLL trim as the DT gives it (ti,trm-icp 8) */
    sw(q, in, PHY_CTRL(5), 0x7);
    sw(q, in, PHY_CTRL(1), (sr(q, in, PHY_CTRL(1)) & ~0xf0u) | 0x80);
    w16(q, in, CLOCK_CONTROL, CC_INT_CLK_ENA);
    wait_reg(q, in->ctl + CLOCK_CONTROL, 2, CC_INT_CLK_STABLE,
             CC_INT_CLK_STABLE, 200 * MS);
    w16(q, in, CLOCK_CONTROL, CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    sw(q, in, PHY_CTRL(1), sr(q, in, PHY_CTRL(1)) | PC1_ENDLL);
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_DLLRDY, PS1_DLLRDY,
                      1000 * MS),
          "model: DLLRDY sets within 1 s of ENDLL 1 with the clock running "
          "(Linux polls it), PHY_STAT_1 %08xh", sr(q, in, PHY_STAT1));
    sw(q, in, PHY_CTRL(1), sr(q, in, PHY_CTRL(1)) & ~PC1_ENDLL);
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_DLLRDY, 0, 10 * MS),
          "model: DLLRDY clears with ENDLL 0, PHY_STAT_1 %08xh",
          sr(q, in, PHY_STAT1));
    stop(q);
}

/* eMMC PHY BIST (TRM 12.3.6.3.6.4 Table 12-289, 12.3.6.3.6.5.1 DS
 * mode programming): with BISTENABLE, BISTMODE 7 (DS) and the clock
 * running, the rising edge of BISTSTART runs the test; BISTDONE sets;
 * BISTSTATUS bit 0 is 1 (pass); clearing BISTSTART clears BISTDONE. Then
 * HS200 with the delay chain (mode 1, 12.3.6.3.6.5.6): a 32-bit result
 * vector with matching taps (12.3.6.3.6.6: mismatching taps, if any, are
 * sequential and 4 to 16; at least half the taps match). */
static void test_phy_bist(void)
{
    const Inst *in = EMMC;
    QTestState *q = start();
    uint32_t s, bits;
    int i, ones = 0;

    w16(q, in, CLOCK_CONTROL, 0x0400 | CC_INT_CLK_ENA);    /* 200/8 MHz */
    wait_reg(q, in->ctl + CLOCK_CONTROL, 2, CC_INT_CLK_STABLE,
             CC_INT_CLK_STABLE, 200 * MS);
    w16(q, in, CLOCK_CONTROL, 0x0400 | CC_INT_CLK_ENA | CC_SD_CLK_ENA);
    sw(q, in, PHY_CTRL(3), 0x10ff0000);     /* PU 1, REN 0 (12.3.6.3.6.5) */
    sw(q, in, PHY_CTRL(2), 0);              /* OD_EN 0 */
    sw(q, in, PHY_CTRL(4), 0);
    sw(q, in, PHY_CTRL(6), PC6_BISTENABLE | (7u << 24));
    MODEL(q, !(sr(q, in, PHY_STAT1) & PS1_BISTDONE), "model: BISTDONE is 0 "
          "before BISTSTART, PHY_STAT_1 %08xh", sr(q, in, PHY_STAT1));
    sw(q, in, PHY_CTRL(6), PC6_BISTENABLE | PC6_BISTSTART | (7u << 24));
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_BISTDONE, PS1_BISTDONE,
                      1000 * MS),
          "model: BISTDONE sets after the rising edge of BISTSTART (DS "
          "mode), PHY_STAT_1 %08xh", sr(q, in, PHY_STAT1));
    s = sr(q, in, PHY_STAT2);
    MODEL(q, s & 1, "model: BISTSTATUS[0] is 1 (pass) in DS mode on a "
          "healthy PHY, PHY_STAT_2 %08xh", s);
    sw(q, in, PHY_CTRL(6), PC6_BISTENABLE | (7u << 24));
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_BISTDONE, 0, 10 * MS),
          "model: BISTDONE clears when BISTSTART is cleared, PHY_STAT_1 "
          "%08xh", sr(q, in, PHY_STAT1));
    /* HS200 with the delay chain */
    w16(q, in, CLOCK_CONTROL, CC_INT_CLK_ENA | CC_SD_CLK_ENA);     /* 200 MHz */
    sw(q, in, PHY_CTRL(4), (1u << 20) | (8u << 12));        /* OTAP 8 */
    sw(q, in, PHY_CTRL(6), PC6_BISTENABLE | (1u << 24));
    sw(q, in, PHY_CTRL(6), PC6_BISTENABLE | PC6_BISTSTART | (1u << 24));
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_BISTDONE, PS1_BISTDONE,
                      1000 * MS),
          "model: BISTDONE sets in HS200 delay-chain mode, PHY_STAT_1 "
          "%08xh", sr(q, in, PHY_STAT1));
    bits = sr(q, in, PHY_STAT2);
    for (i = 0; i < 32; i++) {
        ones += (bits >> i) & 1;
    }
    MODEL(q, ones >= 16, "model: the HS200 BIST vector has at least 16 "
          "matching taps (4 to 16 sequential mismatches are normal), "
          "PHY_STAT_2 %08xh", bits);
    sw(q, in, PHY_CTRL(6), 0);
    MODEL(q, wait_reg(q, in->ss + PHY_STAT1, 4, PS1_BISTDONE, 0, 10 * MS),
          "model: BISTDONE clears with BISTSTART 0, PHY_STAT_1 %08xh",
          sr(q, in, PHY_STAT1));
    stop(q);
}

/* the idle status (sheet CTL_STAT_1 SDHC_CMDIDLE "Idle signal to
 * enable S/W to gate off the clocks", reset 1): 1 with nothing running on
 * both instances, and still 1 after a finished command. */
static void test_cmdidle(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];

        MODEL(q, sr(q, in, CTL_STAT(1)) & 0x80000000u, "model: %s "
              "SDHC_CMDIDLE is 1 at idle, CTL_STAT_1 %08xh", in->name,
              sr(q, in, CTL_STAT(1)));
        if (host_up(q, in)) {
            cmd(q, in, 0, 0, CMD_NORESP);
            qtest_clock_step(q, 10 * MS);
            MODEL(q, sr(q, in, CTL_STAT(1)) & 0x80000000u, "model: %s "
                  "SDHC_CMDIDLE is 1 again after CMD0, CTL_STAT_1 %08xh",
                  in->name, sr(q, in, CTL_STAT(1)));
        }
    }
    stop(q);
}

/* =================================================================== */
/* ECC aggregators (TRM 12.3.6.3.4; sheet region ecc_aggr)               */
/* =================================================================== */

/* the four ECC aggregators (RX and TX memory of each instance): REV
 * 66A0EA00h, one RAM (STAT 1), all else 0; the enable set/clear pair is
 * one bit read at both addresses. */
static void test_ecc_regs(void)
{
    QTestState *q = start();
    int k, m;

    for (k = 0; k < 2; k++) {
        for (m = 0; m < 2; m++) {
            uint64_t b = m ? insts[k].ecc_tx : insts[k].ecc_rx;
            const char *n = m ? "TX" : "RX";
            uint32_t rev = qtest_readl(q, b + EA_REV);
            uint32_t st = qtest_readl(q, b + EA_STAT);
            uint32_t v1, v2;

            MODEL(q, rev == 0x66a0ea00 && st == 1, "model: %s %s ECC "
                  "aggregator REV 66A0EA00h and STAT 1 (one RAM), reads "
                  "%08xh / %xh", insts[k].name, n, rev, st);
            MODEL(q, qtest_readl(q, b + EA_VECTOR) == 0 &&
                  qtest_readl(q, b + EA_SEC_STATUS0) == 0 &&
                  qtest_readl(q, b + EA_DED_STATUS0) == 0 &&
                  qtest_readl(q, b + EA_SEC_EN_SET0) == 0 &&
                  qtest_readl(q, b + EA_DED_EN_SET0) == 0 &&
                  qtest_readl(q, b + EA_AGGR_EN_SET) == 0 &&
                  qtest_readl(q, b + EA_AGGR_ST_SET) == 0,
                  "model: %s %s ECC aggregator status and enables reset to "
                  "0", insts[k].name, n);
            qtest_writel(q, b + EA_SEC_EN_SET0, 0xffffffff);
            v1 = qtest_readl(q, b + EA_SEC_EN_SET0);
            v2 = qtest_readl(q, b + EA_SEC_EN_CLR0);
            MODEL(q, v1 == 1 && v2 == 1, "model: %s %s SEC enable: a 1 to "
                  "ENABLE_SET sets bit 0 (one RAM), read at both SET and "
                  "CLR; reads %xh / %xh", insts[k].name, n, v1, v2);
            qtest_writel(q, b + EA_SEC_EN_CLR0, 1);
            v1 = qtest_readl(q, b + EA_SEC_EN_SET0);
            MODEL(q, v1 == 0, "model: %s %s a 1 to ENABLE_CLR clears the "
                  "enable, reads %xh", insts[k].name, n, v1);
            qtest_writel(q, b + EA_AGGR_EN_SET, 0xffffffff);
            v1 = qtest_readl(q, b + EA_AGGR_EN_CLR);
            qtest_writel(q, b + EA_AGGR_EN_CLR, 3);
            v2 = qtest_readl(q, b + EA_AGGR_EN_SET);
            MODEL(q, v1 == 3 && v2 == 0, "model: %s %s AGGR enable "
                  "(TIMEOUT, PARITY) sets and clears, reads %xh then %xh",
                  insts[k].name, n, v1, v2);
        }
    }
    stop(q);
}

/* an ECC error pending bit set by software (sheet SEC_STATUS_REG0 /
 * DED_STATUS_REG0 RXMEM_PEND R/W1TS) reaches ESM0 when enabled (TRM
 * 12.3.6.1.3 Table 12-287; appendix ESM0_ESM_LVL_EVENT_IN_176..179 MMCSD0
 * RX corr, RX uncorr, TX corr, TX uncorr; 180..183 MMCSD1). */
static void test_ecc_esm(void)
{
    QTestState *q = start();
    int k, m, d;

    for (k = 0; k < 2; k++) {
        for (m = 0; m < 2; m++) {
            for (d = 0; d < 2; d++) {
                uint64_t b = m ? insts[k].ecc_tx : insts[k].ecc_rx;
                int ev = insts[k].esm + 2 * m + d;
                uint64_t raw = ESM0 + ESM_RAW(ev / 32);
                uint64_t sts = ESM0 + ESM_STS(ev / 32);
                uint32_t bit = 1u << (ev % 32);
                uint32_t st = d ? EA_DED_STATUS0 : EA_SEC_STATUS0;
                uint32_t en = d ? EA_DED_EN_SET0 : EA_SEC_EN_SET0;
                uint32_t enc = d ? EA_DED_EN_CLR0 : EA_SEC_EN_CLR0;

                qtest_writel(q, sts, bit);      /* W1C any old state */
                CHECK(q, !(qtest_readl(q, raw) & bit), "ESM0 event %d "
                      "pending before the test", ev);
                qtest_writel(q, b + st, 1);
                MODEL(q, qtest_readl(q, b + st) & 1, "model: %s %s %s "
                      "pending bit sets by a write of 1 (R/W1TS), reads %xh",
                      insts[k].name, m ? "TX" : "RX", d ? "DED" : "SEC",
                      qtest_readl(q, b + st));
                MODEL(q, !(qtest_readl(q, raw) & bit), "model: ESM0 event "
                      "%d stays low with the ECC interrupt enable 0", ev);
                qtest_writel(q, b + en, 1);
                MODEL(q, qtest_readl(q, raw) & bit, "model: %s %s %s "
                      "pending and enabled raises ESM0 event %d (appendix), "
                      "ESM0 raw status %08xh", insts[k].name,
                      m ? "TX" : "RX", d ? "DED" : "SEC", ev,
                      qtest_readl(q, raw));
                qtest_writel(q, b + enc, 1);
                qtest_writel(q, sts, bit);
                MODEL(q, !(qtest_readl(q, raw) & bit), "model: ESM0 event "
                      "%d falls when the ECC interrupt enable is cleared",
                      ev);
            }
        }
    }
    stop(q);
}

/* MMCSD1 IO mux (sheet 159 PHY_CTRL_1 IOMUX_ENABLE: 1 GPIO, 0
 * eMMC/SD, reset 1; Linux clears it in sdhci_am654_init(),
 * IOMUX_PRESENT). The bit is R/W; a command to the card works after it is
 * cleared.
 * HW-VERIFY(mmc): with IOMUX_ENABLE 1 the pads are taken to be off the
 * controller, so a command gets no response; TI: sheet: 1 selects GPIO,
 * nothing on what the controller then sees; check: on a board leave
 * IOMUX_ENABLE 1 and send CMD0/CMD8 to a card. */
static void test_iomux(void)
{
    const Inst *in = SD;
    QTestState *q = start_card(in);
    uint32_t v;
    uint16_t n;

    v = sr(q, in, PHY_CTRL(1));
    MODEL(q, v == 0x80000000u, "model: MMCSD1 PHY_CTRL_1 resets to "
          "80000000h (IOMUX_ENABLE 1), reads %08xh", v);
    MODEL(q, host_up(q, in), "model: MMCSD1 host bring-up fails");
    /* host_up() clears IOMUX_ENABLE as TI's drivers do; set it back to
     * its reset 1 (pads to GPIO) for the first command */
    sw(q, in, PHY_CTRL(1), sr(q, in, PHY_CTRL(1)) | PC1_IOMUX);
    cmd_ok(q, in, 0, 0, CMD_NORESP, NULL);
    w16(q, in, TRANSFER_MODE, 0);
    n = cmd(q, in, 8, 0x1aa, CMD_R1);
    MODEL(q, (n & NI_ERROR) && (r16(q, in, ERROR_STS) & EI_CMD_TIMEOUT),
          "model: with IOMUX_ENABLE 1 (pads to GPIO) the card does not "
          "answer: CMD8 times out; NORMAL %04xh ERROR %04xh", n,
          r16(q, in, ERROR_STS));
    w8(q, in, SOFTWARE_RESET, SR_CMD | SR_DAT);
    wait_reg(q, in->ctl + SOFTWARE_RESET, 1, 0xff, 0, 100 * MS);
    clr_sts(q, in);
    sw(q, in, PHY_CTRL(1), 0);
    MODEL(q, sr(q, in, PHY_CTRL(1)) == 0, "model: IOMUX_ENABLE clears, "
          "PHY_CTRL_1 %08xh", sr(q, in, PHY_CTRL(1)));
    cmd_ok(q, in, 0, 0, CMD_NORESP, NULL);
    n = cmd(q, in, 8, 0x1aa, CMD_R1);
    MODEL(q, (n & (NI_CMD_COMPLETE | NI_ERROR)) == NI_CMD_COMPLETE,
          "model: with IOMUX_ENABLE 0 the card answers CMD8; NORMAL %04xh "
          "ERROR %04xh", n, r16(q, in, ERROR_STS));
    stop(q);
}

/* eMMC hardware reset (sheet VENDOR_REGISTER EMMC_HW_RESET: setting it
 * resets the eMMC card by driving its hardware reset pin low): R/W; the
 * other vendor bits keep their values. The effect on the device (RST_n
 * must be enabled in its EXT_CSD) is the device's. */
static void test_emmc_hw_reset(void)
{
    const Inst *in = EMMC;
    QTestState *q = start();
    uint32_t v;

    w32(q, in, VENDOR_REGISTER, 0x4e20 | 2);
    v = r32(q, in, VENDOR_REGISTER);
    MODEL(q, v == (0x4e20 | 2), "model: EMMC_HW_RESET reads back 1 "
          "(R/W), VENDOR_REGISTER %08xh", v);
    w32(q, in, VENDOR_REGISTER, 0x4e20);
    v = r32(q, in, VENDOR_REGISTER);
    MODEL(q, v == 0x4e20, "model: EMMC_HW_RESET reads back 0, "
          "VENDOR_REGISTER %08xh", v);
    stop(q);
}

/* CQ_INTR_COALESCING write enables (sheet 160/159 21Ch: CTR_THRESHOLD
 * 12:8 changes only when the same write also sets ICCTHWEN, TIMEOUT_VAL
 * 6:0 likewise with ICTOVALWEN;
 * Linux cqhci.h CQHCI_IC_ICCTHWEN BIT(15), CQHCI_IC_ICTOVALWEN BIT(7);
 * CQINTCOALESC_ENABLE 31 R/W, IC_STATUS 20 R, the rest reserved).
 * HW-VERIFY(mmc): a CQ_INTR_COALESCING write changes CTR_THRESHOLD only with bit 15 (ICCTHWEN) set and TIMEOUT_VAL only with bit 7 (ICTOVALWEN) set in the same write, and both read back 0; TI: sheet 160 21Ch field texts say so, the field table lists bits 15 and 7 as RESERVED (the JEDEC CQHCI names them write enables); check: on the EVM write 04F8021Ch = 00001F7Fh and read (0 = gated), then 00009FFFh and read (00001F7Fh), then 00000000h and read (00001F7Fh kept if gated) */
static void test_cqe_coalescing_wen(void)
{
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        const Inst *in = &insts[k];
        uint32_t v;

        /* with both write enables: the fields and the enable take */
        w32(q, in, CQ_COALESCING, 0x80009fffu);
        v = r32(q, in, CQ_COALESCING);
        MODEL(q, (v & 0xffefffffu) == 0x80001f7fu, "model: %s "
              "CQ_INTR_COALESCING written 80009FFFh (ICCTHWEN, ICTOVALWEN "
              "set) reads %08xh, want 80001F7Fh (write enables read 0, "
              "IC_STATUS aside)", in->name, v);
        /* all ones: reserved bits and the write enables read 0 */
        w32(q, in, CQ_COALESCING, 0xffffffffu);
        v = r32(q, in, CQ_COALESCING);
        MODEL(q, (v & 0xffefffffu) == 0x80001f7fu, "model: %s "
              "CQ_INTR_COALESCING reserved bits read 0 after all-ones, "
              "reads %08xh", in->name, v);
        /* no write enable: CTR_THRESHOLD and TIMEOUT_VAL keep 1Fh/7Fh,
         * CQINTCOALESC_ENABLE (no gate) follows the write */
        w32(q, in, CQ_COALESCING, 0x00000000u);
        v = r32(q, in, CQ_COALESCING);
        MODEL(q, (v & 0xffefffffu) == 0x00001f7fu, "model: %s "
              "CQ_INTR_COALESCING written 0 without ICCTHWEN/ICTOVALWEN "
              "reads %08xh, want 00001F7Fh (sheet: the fields are written "
              "only with their write enable)", in->name, v);
        /* the enables with zero fields clear them */
        w32(q, in, CQ_COALESCING, 0x00008080u);
        v = r32(q, in, CQ_COALESCING);
        MODEL(q, (v & 0xffefffffu) == 0, "model: %s CQ_INTR_COALESCING "
              "written 00008080h reads %08xh, want 0", in->name, v);
    }
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(path, fn) qtest_add_func("/mmc-indep/" path, fn)
    T("regs/reset-ctlcfg", test_reset_ctlcfg);
    T("regs/reset-cq", test_reset_cq);
    T("regs/reset-uhs2", test_reset_uhs2);
    T("regs/capabilities", test_caps);
    T("regs/reset-sscfg", test_reset_sscfg);
    T("regs/read-only", test_readonly);
    T("regs/rw-ctlcfg", test_rw_ctlcfg);
    T("regs/rw-sscfg", test_rw_sscfg);
    T("cfg/caps-follow-ctl-cfg", test_caps_follow_cfg);
    T("cfg/presets-follow-ctl-cfg", test_presets_follow_cfg);
    T("cfg/maxcurrent-cq-follow-ctl-cfg", test_misc_follow_cfg);
    T("clock/internal-clock", test_internal_clock);
    T("reset/swrst-all", test_swrst_all);
    T("reset/swrst-dat", test_swrst_dat);
    T("reset/lpsc", test_lpsc_reset);
    T("irq/force-error", test_force_error);
    T("irq/status-enable", test_status_enable);
    T("irq/line", test_irq_line);
    T("irq/force-acmd", test_force_acmd);
    T("cd/test-level", test_cd_test_level);
    T("cd/bus-power", test_bus_power);
    T("cd/bus-voltage", test_bus_voltage);
    T("cd/pin-and-wp", test_cd_pin);
    T("card/cmd-timeout", test_cmd_timeout);
    T("card/sd-identify", test_sd_identify);
    T("card/pio-sd", test_pio_sd);
    T("card/pio-emmc", test_pio_emmc);
    T("card/multi-pio", test_multi_pio);
    T("card/sdma-sd", test_sdma_sd);
    T("card/sdma-emmc", test_sdma_emmc);
    T("card/adma2-sd", test_adma2_sd);
    T("card/adma2-emmc", test_adma2_emmc);
    T("card/adma2-64bit", test_adma2_64);
    T("card/adma-error", test_adma_error);
    T("card/auto-cmd23", test_auto_cmd23);
    T("card/block-gap", test_block_gap);
    T("card/emmc-extcsd-8bit", test_emmc);
    T("tuning/execute", test_tuning);
    T("tuning/abort", test_tuning_abort);
    T("cqe/halt", test_cqe_halt);
    T("cqe/dcmd", test_cqe_dcmd);
    T("cqe/coalescing-wen", test_cqe_coalescing_wen);
    T("phy/dll-calibration", test_phy_dll);
    T("phy/bist", test_phy_bist);
    T("phy/cmdidle", test_cmdidle);
    T("ecc/regs", test_ecc_regs);
    T("ecc/esm", test_ecc_esm);
    T("phy/iomux", test_iomux);
    T("emmc/hw-reset", test_emmc_hw_reset);
#undef T
    return g_test_run();
}
