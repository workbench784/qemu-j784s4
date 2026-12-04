/*
 * J784S4 MMCSD behaviour:
 * the eMMC command queueing engine with a queueing card (data tasks,
 * batch order, halt, task clear, interrupt coalescing, errors and their
 * recovery), ADMA3, the "inject-error" bus faults, a block-gap stop of a
 * write, the PHY's calibration and DLL lock in virtual time, the
 * module reset that leaves the card alone, and the EVM's eMMC 5.1 card in
 * the speed modes TI's drivers ask for (HS200 tuning, HS400, DDR52) with
 * the card's CMD6 SWITCH_ERROR for modes it does not offer; the R/W1TC
 * error statuses, SWRST_FOR_CMD on the response errors, SD Bus Power off
 * and on, and the tuning command's unreported response errors.
 *
 * Sources: TI SPRUJ52E TRM 12.3.6.4.2.4 (command queueing sequences),
 * 12.3.6.3.5 (ADMA), register workbook sheet 160 (CQ_* 200h-260h,
 * ADMA3_DESC_ADDRESS, HOST_CONTROL2), sheet 161 (PHY_CTRL_1, PHY_STAT_1);
 * Linux 11.02.18 cqhci-core.c (descriptor layouts). The independent
 * cases of the area are tests/qtest/indep/mmc-indep-test.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SD0             0x04f80000ULL
#define SS0             0x04f88000ULL
#define PSC             0x00400000ULL   /* MAIN PSC0 */
#define LPSC_MMCSD0     25

#define SDMA_ADDR       0x00
#define BLKSIZE         0x04
#define ARGUMENT        0x08
#define TRNMOD          0x0c
#define RSP0            0x10
#define BDATA           0x20
#define PRNSTS          0x24
#define HOSTCTL1        0x28
#define PWRCON          0x29
#define BLKGAP          0x2a
#define CLKCON          0x2c
#define SWRST           0x2f
#define NORINTSTS       0x30
#define ERRINTSTS       0x32
#define NORINTSTSEN     0x34
#define ERRINTSTSEN     0x36
#define NORINTSIGEN     0x38
#define ACMDERR         0x3c
#define HOSTCTL2        0x3e
#define FORCE_ERR       0x52    /* FORCE_EVNT_ERR_INT_STS */
#define ADMAERR         0x54
#define ADMA3_ADDR      0x78
#define CQ_CFG          0x208
#define CQ_CTL          0x20c
#define CQ_IS           0x210
#define CQ_ISTE         0x214
#define CQ_ISGE         0x218
#define CQ_IC           0x21c
#define CQ_TDLBA        0x220
#define CQ_TDBR         0x228
#define CQ_TCN          0x22c
#define CQ_DQS          0x230
#define CQ_DPT          0x234
#define CQ_TCLR         0x238
#define CQ_SSC2         0x244
#define CQ_TERRI        0x254
#define CQ_CRI          0x258
#define CQ_CRA          0x25c
#define CQ_TERR_ID      0x260
#define PHY_CTRL1       0x100
#define PHY_CTRL5       0x110
#define PHY_STAT1       0x130

#define R1              0x1a
#define R1B             0x1b
#define DATA            0x20

#define TDL             0x90100000ULL
#define BUF_A           0x90200000ULL
#define BUF_B           0x90300000ULL
#define US              1000ULL

static char *img;

static QTestState *start_with(const char *extra)
{
    int fd = g_file_open_tmp("j784s4-mmcb-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, (8 + 16) * 1024 * 1024) == 0);
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=0,"
                           "format=raw,file=%s %s", img, extra);
    return qtest_init(args);
}

static QTestState *start(bool cmdq)
{
    return start_with(cmdq ? "-global emmc.ext-csd-rev=8"
                             " -global emmc.cmdq-depth=32" : "");
}

static void stop(QTestState *q)
{
    qtest_quit(q);
    unlink(img);
    g_free(img);
    img = NULL;
}

static uint16_t cmd(QTestState *q, unsigned idx, uint32_t arg, unsigned fl,
                    unsigned trnmod)
{
    qtest_writel(q, SD0 + ARGUMENT, arg);
    qtest_writel(q, SD0 + TRNMOD, ((idx << 8 | fl) << 16) | trnmod);
    return qtest_readw(q, SD0 + NORINTSTS);
}

static void clr(QTestState *q)
{
    qtest_writew(q, SD0 + NORINTSTS, 0xffff);
    qtest_writew(q, SD0 + ERRINTSTS, 0xffff);
}

/* host and eMMC up to Transfer state, RCA 1 */
static void emmc_up(QTestState *q)
{
    qtest_writeb(q, SD0 + PWRCON, 0x0b);
    qtest_writew(q, SD0 + CLKCON, 0x0007);
    qtest_writew(q, SD0 + NORINTSTSEN, 0xffff);
    qtest_writew(q, SD0 + ERRINTSTSEN, 0xffff);
    cmd(q, 0, 0, 0, 0);
    cmd(q, 1, 0x40000080, 0x02, 0);
    cmd(q, 2, 0, 0x09, 0);
    cmd(q, 3, 0x00010000, R1, 0);
    cmd(q, 7, 0x00010000, R1, 0);
    clr(q);
}

static unsigned card_state(QTestState *q)
{
    clr(q);
    cmd(q, 13, 0x00010000, R1, 0);
    return (qtest_readl(q, SD0 + RSP0) >> 9) & 0xf;
}

/* command queueing on in the card and the host; 32-bit ADMA2 slots */
static void cq_up(QTestState *q)
{
    emmc_up(q);
    cmd(q, 6, 0x030f0100, R1B, 0);      /* EXT_CSD[15] CMDQ_MODE_EN = 1 */
    clr(q);
    qtest_writeb(q, SD0 + HOSTCTL1, 0x10);          /* ADMA2, 32 bit */
    qtest_writew(q, SD0 + BLKSIZE, 512);
    qtest_memset(q, TDL, 0, 32 * 16);
    qtest_writel(q, SD0 + CQ_TDLBA, TDL);
    qtest_writel(q, SD0 + CQ_SSC2, 1);              /* RCA */
    qtest_writel(q, SD0 + CQ_ISTE, 0x1f);
    qtest_writel(q, SD0 + CQ_CFG, 1);
}

static void task(QTestState *q, unsigned tag, bool read, bool intr,
                 uint32_t lba, unsigned blocks, uint64_t buf)
{
    uint64_t d = 1 | 2 | (intr ? 4 : 0) | (5 << 3) | (read ? 1 << 12 : 0) |
                 ((uint64_t)blocks << 16) | ((uint64_t)lba << 32);

    qtest_writeq(q, TDL + 16 * tag, d);
    /* TRAN, End, Valid; length; address */
    qtest_writeq(q, TDL + 16 * tag + 8, 0x23 | ((blocks * 512) << 16) |
                 (buf << 32));
}

static void fill(QTestState *q, uint64_t a, unsigned n, uint8_t seed)
{
    g_autofree uint8_t *b = g_malloc(n);

    for (unsigned i = 0; i < n; i++) {
        b[i] = seed + i * 7 + (i >> 8);
    }
    qtest_memwrite(q, a, b, n);
}

static bool same(QTestState *q, uint64_t a, uint64_t b, unsigned n)
{
    g_autofree uint8_t *x = g_malloc(n), *y = g_malloc(n);

    qtest_memread(q, a, x, n);
    qtest_memread(q, b, y, n);
    return !memcmp(x, y, n);
}

/* a write task and a read task: the sequence of TRM 12.3.6.4.2.4.2/.3 */
static void test_cq_data(void)
{
    QTestState *q = start(true);

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    cq_up(q);
    fill(q, BUF_A, 4 * 512, 0x11);
    task(q, 3, false, true, 16, 4, BUF_A);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 3);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 1 << 3);
    qtest_clock_step(q, US);            /* CMD44, CMD45: queued */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DPT), ==, 1 << 3);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CRI), ==, 45);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 0);
    qtest_clock_step(q, US);            /* CMD13, CMD47, data */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DQS), ==, 1 << 3);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DPT), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 1 << 3);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 2);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CRI), ==, 47);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    /* the line: CQ signal enable and Normal Interrupt bit 14 */
    g_assert_false(qtest_get_irq(q, 3));
    qtest_writel(q, SD0 + CQ_ISGE, 2);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x4000, ==, 0x4000);
    qtest_writew(q, SD0 + NORINTSIGEN, 0x4000);
    g_assert_true(qtest_get_irq(q, 3));
    qtest_writel(q, SD0 + CQ_TCN, 1 << 3);
    qtest_writel(q, SD0 + CQ_IS, 2);
    g_assert_false(qtest_get_irq(q, 3));
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x4000, ==, 0);
    /* read it back with a task in another slot */
    qtest_memset(q, BUF_B, 0, 4 * 512);
    task(q, 9, true, true, 16, 4, BUF_B);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 9);
    qtest_clock_step(q, 2 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 1 << 9);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CRI), ==, 46);
    g_assert_true(same(q, BUF_A, BUF_B, 4 * 512));
    /* disabling the CQE clears the doorbell */
    qtest_writel(q, SD0 + CQ_CTL, 1);
    task(q, 1, true, true, 16, 1, BUF_B);
    qtest_writel(q, SD0 + CQ_TDBR, 2);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 2);
    qtest_writel(q, SD0 + CQ_CFG, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 0);
    stop(q);
}

/*
 * 12.3.6.4.2.4.2: doorbell writes are OR-ed in: with task 2 rung
 * and not yet issued, a write of 1 << 5 adds task 5 and a write of 0
 * changes nothing; both tasks then run.
 */
static void test_cq_doorbell_zero_bits(void)
{
    QTestState *q = start(true);

    cq_up(q);
    fill(q, BUF_A, 2 * 512, 0x31);
    task(q, 2, false, true, 40, 1, BUF_A);
    task(q, 5, false, true, 41, 1, BUF_A + 512);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 2);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 1 << 2);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 5);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, (1 << 2) | (1 << 5));
    qtest_writel(q, SD0 + CQ_TDBR, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, (1 << 2) | (1 << 5));
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, (1 << 2) | (1 << 5));
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    /* blocks 40 and 41 hold what the two tasks wrote */
    qtest_memset(q, BUF_B, 0, 2 * 512);
    task(q, 7, true, true, 40, 2, BUF_B);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 7);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN) & (1 << 7), ==, 1 << 7);
    g_assert_true(same(q, BUF_A, BUF_B, 2 * 512));
    stop(q);
}

/* batch order, halt between tasks, CQTCLR, CMD48, resume (12.3.6.4.2.4.4) */
static void test_cq_halt_clear(void)
{
    QTestState *q = start(true);

    cq_up(q);
    fill(q, BUF_A, 3 * 512, 0x40);
    task(q, 0, false, true, 32, 1, BUF_A);
    task(q, 1, false, true, 33, 1, BUF_A + 512);
    task(q, 2, false, true, 34, 1, BUF_A + 1024);
    qtest_writel(q, SD0 + CQ_TDBR, 7);
    qtest_clock_step(q, US);            /* all three queued in the device */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DPT), ==, 7);
    qtest_clock_step(q, US);            /* the lowest index first */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DQS), ==, 7);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 1);
    /* halt: the engine stops, software has the bus */
    qtest_writel(q, SD0 + CQ_CTL, 1);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CTL), ==, 1);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS) & 1, ==, 1);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 1);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 6);
    /* discard task 2: CMD48 to the device, CQTCLR in the CQE */
    clr(q);
    cmd(q, 48, (2 << 16) | 2, R1B, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    qtest_writel(q, SD0 + CQ_IS, 0x1f);
    qtest_writel(q, SD0 + CQ_TCLR, 4);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCLR), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 2);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DPT), ==, 2);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 8);        /* TCL */
    /* resume: task 1 runs, task 2 never does */
    qtest_writel(q, SD0 + CQ_CTL, 0);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 3);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 0);
    /* blocks 32 and 33 written, 34 not */
    qtest_memset(q, BUF_B, 0xee, 3 * 512);
    task(q, 5, true, true, 32, 3, BUF_B);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 5);
    qtest_clock_step(q, 10 * US);
    g_assert_true(same(q, BUF_A, BUF_B, 2 * 512));
    g_assert_false(same(q, BUF_A + 1024, BUF_B + 1024, 512));
    /* a command written to the host while the CQE runs is not sent */
    clr(q);
    cmd(q, 13, 0x00010000, R1, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 1, ==, 0);
    stop(q);
}

/* CQ_INTR_COALESCING: counter threshold, IC_STATUS, reset, timeout */
static void test_cq_coalescing(void)
{
    QTestState *q = start(true);

    cq_up(q);
    fill(q, BUF_A, 512, 0x70);
    qtest_writel(q, SD0 + CQ_IC, 0x80008280); /* thr 2, TO 0, WENs */
    task(q, 0, false, false, 8, 1, BUF_A);
    qtest_writel(q, SD0 + CQ_TDBR, 1);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 1);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 0);    /* INT 0 */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IC), ==, 0x80100200);
    task(q, 1, false, false, 9, 1, BUF_A);
    qtest_writel(q, SD0 + CQ_TDBR, 2);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 2);    /* 2 counted */
    /* the service routine resets the counter (bit 16) */
    qtest_writel(q, SD0 + CQ_IS, 2);
    qtest_writel(q, SD0 + CQ_TCN, 3);
    qtest_writel(q, SD0 + CQ_IC, 0x80018581); /* thr 5, 1 unit, WENs */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IC), ==, 0x80000501);
    /* one completion, then the timer: 1024 periods of 200 MHz = 5.12 us */
    task(q, 2, false, false, 10, 1, BUF_A);
    qtest_writel(q, SD0 + CQ_TDBR, 4);
    qtest_clock_step(q, 2 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 4);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 0);
    qtest_clock_step(q, 3 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 0);
    qtest_clock_step(q, 3 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 2);
    /* coalescing off: a task with INT 0 raises nothing */
    qtest_writel(q, SD0 + CQ_IS, 2);
    qtest_writel(q, SD0 + CQ_IC, 0);
    task(q, 3, false, false, 11, 1, BUF_A);
    qtest_writel(q, SD0 + CQ_TDBR, 8);
    qtest_clock_step(q, 20 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 0xc);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 0);
    stop(q);
}

static void inject(QTestState *q, unsigned bits)
{
    qobject_unref(qtest_qmp_assert_success_ref(q,
        "{'execute': 'qom-set', 'arguments': {'path': "
        "'/machine/soc/main_sdhci0', 'property': 'inject-error', "
        "'value': %u}}", bits));
}

/* task errors and the recovery of TRM 12.3.6.4.2.4.5 */
static void test_cq_errors(void)
{
    QTestState *q = start(true);
    uint32_t t;

    cq_up(q);
    fill(q, BUF_A, 512, 0x90);
    /* an invalid task descriptor: TASK_ERROR and its task ID */
    qtest_writeq(q, TDL + 16 * 6, 0);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 6);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 0x10);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TERR_ID), ==, 6);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 1 << 6);
    qtest_writel(q, SD0 + CQ_CTL, 1);
    qtest_writel(q, SD0 + CQ_CTL, 0x101);           /* clear all tasks */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CTL), ==, 1);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 0x19);
    qtest_writel(q, SD0 + CQ_IS, 0x1f);
    qtest_writel(q, SD0 + CQ_CTL, 0);
    /* a data CRC error in a read task */
    task(q, 4, true, true, 8, 1, BUF_B);
    inject(q, 0x20);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 4);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x20);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8000, ==, 0x8000);
    t = qtest_readl(q, SD0 + CQ_TERRI);
    g_assert_cmphex(t & 0xffff0000, ==, 0x80000000 | (4 << 24) | (46 << 16));
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDBR), ==, 1 << 4);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CRI), ==, 46);
    /* recovery: halt, stop the device, discard its queue, clear, resume */
    qtest_writel(q, SD0 + CQ_CTL, 1);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CTL), ==, 1);
    clr(q);
    cmd(q, 12, 0, R1B, 0);
    cmd(q, 48, 1, R1B, 0);
    qtest_writel(q, SD0 + CQ_CTL, 0x101);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q);
    qtest_writel(q, SD0 + CQ_IS, 0x1f);
    qtest_writel(q, SD0 + CQ_CTL, 0);
    /* no response to CMD44 of the next task */
    task(q, 7, false, true, 8, 1, BUF_A);
    inject(q, 0x01);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 7);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x01);
    t = qtest_readl(q, SD0 + CQ_TERRI);
    g_assert_cmphex(t & 0xffff, ==, 0x8000 | (7 << 8) | 44);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_DPT), ==, 0);
    /* halt and resume: the task is issued again and completes */
    qtest_writel(q, SD0 + CQ_CTL, 1);
    clr(q);
    qtest_writel(q, SD0 + CQ_CTL, 0);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TCN), ==, 1 << 7);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS), ==, 3);    /* HAC, TCC */
    /* a task beyond the device's end: ADDRESS_OUT_OF_RANGE in the
     * response, masked by CQ_RESP_ERR_MASK: RESP_ERR_DET */
    qtest_writel(q, SD0 + CQ_IS, 0x1f);
    task(q, 8, true, true, 0x10000000, 1, BUF_B);
    qtest_writel(q, SD0 + CQ_TDBR, 1 << 8);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_IS) & 4, ==, 4);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CRI), ==, 46);
    /* bit 31 ADDRESS_OUT_OF_RANGE, not bit 30 ADDRESS_MISALIGN */
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_CRA) & 0xc0000000u, ==,
                    0x80000000u);
    stop(q);
}

/* the card's queue by plain host commands (no CQE): CMD44/45/13/46 */
static void test_card_queue(void)
{
    QTestState *q = start(true);
    uint8_t b[512];

    emmc_up(q);
    /* off: the queue commands are illegal (no response) */
    cmd(q, 44, (1 << 30) | 1, R1, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS) & 1, ==, 1);
    clr(q);
    cmd(q, 6, 0x030f0100, R1B, 0);
    clr(q);
    /* on: CMD17 is illegal, a task is ready after CMD45 */
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 17, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS) & 1, ==, 1);
    clr(q);
    cmd(q, 44, (1 << 30) | (5 << 16) | 1, R1, 0);
    cmd(q, 13, 0x00018000, R1, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + RSP0), ==, 0);
    cmd(q, 44, (1 << 30) | (5 << 16) | 1, R1, 0);
    cmd(q, 45, 0, R1, 0);
    cmd(q, 13, 0x00018000, R1, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + RSP0), ==, 1 << 5);
    clr(q);
    cmd(q, 46, 5 << 16, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8021, ==, 0x21);
    for (int i = 0; i < 512; i += 4) {
        uint32_t v = qtest_readl(q, SD0 + BDATA);
        memcpy(b + i, &v, 4);
    }
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 2, ==, 2);
    g_assert_cmphex(card_state(q), ==, 4);
    cmd(q, 13, 0x00018000, R1, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + RSP0), ==, 0);
    stop(q);
}

/* ADMA3: two programs (write a block, read it back), one completion */
static void test_adma3(void)
{
    QTestState *q = start(false);
    uint64_t integ = TDL, c0 = TDL + 0x100, c1 = TDL + 0x200;

    emmc_up(q);
    fill(q, BUF_A, 512, 0x33);
    qtest_memset(q, BUF_B, 0, 512);
    /* command descriptors: 32-bit count, size/count, argument, mode+cmd */
    qtest_writeq(q, c0, 0x09 | (1ULL << 32));
    qtest_writeq(q, c0 + 8, 0x09 | (0x00010200ULL << 32));
    qtest_writeq(q, c0 + 16, 0x09 | (0x100ULL * 512 << 32));
    qtest_writeq(q, c0 + 24, 0x0b | ((((24ULL << 8 | R1 | DATA) << 16) |
                                      0x01) << 32));
    qtest_writeq(q, c0 + 32, 0x23 | (512 << 16) | (BUF_A << 32));
    qtest_writeq(q, c1, 0x09 | (1ULL << 32));
    qtest_writeq(q, c1 + 8, 0x09 | (0x00010200ULL << 32));
    qtest_writeq(q, c1 + 16, 0x09 | (0x100ULL * 512 << 32));
    qtest_writeq(q, c1 + 24, 0x0b | ((((17ULL << 8 | R1 | DATA) << 16) |
                                      0x11) << 32));
    qtest_writeq(q, c1 + 32, 0x23 | (512 << 16) | (BUF_B << 32));
    /* integrated descriptors: pointer, Valid; End on the last */
    qtest_writeq(q, integ, 0x39 | (c0 << 32));
    qtest_writeq(q, integ + 8, 0x3b | (c1 << 32));
    /* not in Version 4 mode: the write starts nothing */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x18);
    qtest_writel(q, SD0 + ADMA3_ADDR, integ);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + ADMA3_ADDR), ==, integ);
    /* Version 4 mode, 32-bit addressing: a write to 7Bh starts it */
    qtest_writew(q, SD0 + HOSTCTL2, 0x1000);
    qtest_writel(q, SD0 + ADMA3_ADDR, integ);
    g_assert_cmphex(qtest_readl(q, SD0 + ADMA3_ADDR), ==, integ + 8);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 2, ==, 0);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + ADMA3_ADDR), ==, integ + 16);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8002, ==, 2);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_true(same(q, BUF_A, BUF_B, 512));
    /* an integrated descriptor without Valid: ADMA error */
    clr(q);
    qtest_writeq(q, integ, 0x38 | (c0 << 32));
    qtest_writel(q, SD0 + ADMA3_ADDR, integ);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x200);
    g_assert_cmphex(qtest_readb(q, SD0 + ADMAERR) & 3, ==, 1);
    stop(q);
}

/* "inject-error": the bus faults a card cannot be made to produce */
static void test_inject(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    /* response CRC error: no data phase */
    inject(q, 0x02);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 17, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x02);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & 0x0b06, ==, 0);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q);
    cmd(q, 12, 0, R1B, 0);
    clr(q);
    /* data timeout on a read: no Buffer Read Ready, no Transfer Complete */
    inject(q, 0x10);
    cmd(q, 17, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS), ==, 0x8001);
    g_assert_cmphex(card_state(q), ==, 4);
    /* data end bit error on a write: the block is not written */
    clr(q);
    inject(q, 0x40);
    cmd(q, 24, 0, R1 | DATA, 0x00);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x40);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & 0x0506, ==, 0);
    qtest_writeb(q, SD0 + SWRST, 0x06);
    clr(q);
    cmd(q, 12, 0, R1B, 0);
    g_assert_cmphex(card_state(q), ==, 4);
    /* no response to an Auto CMD12 */
    clr(q);
    inject(q, 0x100);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 18, 0, R1 | DATA, 0x36);
    for (int i = 0; i < 512; i += 4) {
        qtest_readl(q, SD0 + BDATA);
    }
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x100);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0x02);
    /* the fault is used once */
    clr(q);
    cmd(q, 12, 0, R1B, 0);
    g_assert_cmphex(card_state(q), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    stop(q);
}

/*
 * TRM 12.3.6.4.1.10.2: Auto CMD12 errors (timeout, CRC, end bit, index)
 * show in AUTOCMD_ERR_STS with ERROR_INTR_STS AUTO_CMD; "inject-error"
 * bits 17-20 give the fault. A response error leaves the CMD12 done at
 * the card (back in transfer state); a timeout does not reach it.
 */
static void test_inject_acmd(void)
{
    static const unsigned errs[] = { 0x04, 0x08, 0x10, 0x14, 0x02 };
    QTestState *q = start(false);

    emmc_up(q);
    for (unsigned e = 0; e < ARRAY_SIZE(errs); e++) {
        clr(q);
        inject(q, 0x100 | (errs[e] << 16));
        qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
        cmd(q, 18, 0, R1 | DATA, 0x36);
        for (int i = 0; i < 512; i += 4) {
            qtest_readl(q, SD0 + BDATA);
        }
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x100);
        g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, errs[e]);
        g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8000, ==,
                        0x8000);
        clr(q);
        if (errs[e] == 0x02) {
            cmd(q, 12, 0, R1B, 0);
        }
        g_assert_cmphex(card_state(q), ==, 4);
        g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);
    }
    stop(q);
}

/* Stop At Block Gap and Continue on a PIO write (TRM 12.3.6.4.1.12.3) */
static void test_gap_write(void)
{
    QTestState *q = start(false);
    uint16_t n;

    emmc_up(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00030200);
    cmd(q, 25, 0x100 * 512, R1 | DATA, 0x26);       /* 3 blocks, ACMD12 */
    qtest_writeb(q, SD0 + BLKGAP, 0x81);
    for (int i = 0; i < 512; i += 4) {
        qtest_writel(q, SD0 + BDATA, 0x01010101 * (1 + i / 4 % 200));
    }
    n = qtest_readw(q, SD0 + NORINTSTS);
    g_assert_cmphex(n & 0x8006, ==, 0x0006);        /* gap event, complete */
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & 0x0506, ==, 0);
    qtest_writew(q, SD0 + NORINTSTS, 0x16);
    qtest_writeb(q, SD0 + BLKGAP, 0x82);            /* continue */
    g_assert_cmphex(qtest_readb(q, SD0 + BLKGAP), ==, 0x80);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x10, ==, 0x10);
    for (int b = 1; b < 3; b++) {
        for (int i = 0; i < 512; i += 4) {
            qtest_writel(q, SD0 + BDATA, 0x02020202 * b);
        }
    }
    n = qtest_readw(q, SD0 + NORINTSTS);
    g_assert_cmphex(n & 0x8002, ==, 0x0002);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(card_state(q), ==, 4);
    /* the third block is in the card */
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    clr(q);
    cmd(q, 17, 0x102 * 512, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readl(q, SD0 + BDATA), ==, 0x04040404);
    stop(q);
}

/* IO calibration and DLL lock take virtual time (sheet 161 PHY_STAT_1) */
static void test_phy_time(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010001);   /* PDB, EN_RTRIM */
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 2, ==, 0);
    qtest_clock_step(q, 1 * US);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 2, ==, 0);
    qtest_clock_step(q, 1 * US);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 2, ==, 2);
    qtest_writew(q, SD0 + CLKCON, 0x0007);          /* 200 MHz */
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010003);   /* ENDLL */
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 1, ==, 0);
    qtest_clock_step(q, 19 * US);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 1, ==, 0);
    qtest_clock_step(q, 1 * US);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 1, ==, 1);
    /* a retrim: CALDONE falls until it ends */
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00030003);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 3, ==, 1);
    qtest_clock_step(q, 2 * US);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 3, ==, 3);
    qtest_quit(q);
}

/* ti-k3-sdhci-phy "iomux-gating": IOMUX_ENABLE 1 takes the pads away */
static void test_iomux_gating(void)
{
    const uint64_t sd1 = 0x04fb0000ULL, ss1 = 0x04fb8000ULL;
    int fd = g_file_open_tmp("j784s4-mmcb-sd-XXXXXX", &img, NULL);
    g_autofree char *args = NULL;
    QTestState *q;

    g_assert(fd >= 0);
    g_assert(ftruncate(fd, 64 * 1024 * 1024) == 0);
    close(fd);
    args = g_strdup_printf("-machine j784s4-evm -drive if=sd,index=1,"
                           "format=raw,file=%s -global "
                           "ti-k3-sdhci-phy.iomux-gating=on", img);
    q = qtest_init(args);
    qtest_writeb(q, sd1 + PWRCON, 0x0f);
    qtest_writew(q, sd1 + CLKCON, 0x0007);
    qtest_writew(q, sd1 + NORINTSTSEN, 0xffff);
    qtest_writew(q, sd1 + ERRINTSTSEN, 0xffff);
    g_assert_cmphex(qtest_readl(q, ss1 + PHY_CTRL1), ==, 0x80000000);
    qtest_writel(q, sd1 + ARGUMENT, 0x1aa);
    qtest_writel(q, sd1 + TRNMOD, (8 << 8 | R1) << 16);
    g_assert_cmphex(qtest_readw(q, sd1 + ERRINTSTS), ==, 1);    /* timeout */
    qtest_writew(q, sd1 + NORINTSTS, 0xffff);
    qtest_writew(q, sd1 + ERRINTSTS, 0xffff);
    qtest_writel(q, ss1 + PHY_CTRL1, 0);
    qtest_writel(q, sd1 + ARGUMENT, 0);
    qtest_writel(q, sd1 + TRNMOD, 0);                           /* CMD0 */
    qtest_writel(q, sd1 + ARGUMENT, 0x1aa);
    qtest_writel(q, sd1 + TRNMOD, (8 << 8 | R1) << 16);
    g_assert_cmphex(qtest_readw(q, sd1 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readl(q, sd1 + RSP0), ==, 0x1aa);
    stop(q);
}

static void psc_go(QTestState *q, unsigned lpsc, unsigned state)
{
    uint32_t v = qtest_readl(q, PSC + 0xa00 + 4 * lpsc);

    qtest_writel(q, PSC + 0xa00 + 4 * lpsc, (v & ~0x1f) | state);
    qtest_writel(q, PSC + 0x120, 1);                /* PTCMD: domain 0 */
    g_assert_cmphex(qtest_readl(q, PSC + 0x800 + 4 * lpsc) & 0x1f, ==, state);
}

/* MMCSD_RST resets the host, not the card on its bus */
static void test_module_reset(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    psc_go(q, LPSC_MMCSD0, 3);
    qtest_writel(q, SD0 + CQ_TDLBA, 0x12345400);
    qtest_writel(q, SD0 + ADMA3_ADDR, 0x1000);
    /* Disable keeps the registers: clock off, out of reset */
    psc_go(q, LPSC_MMCSD0, 2);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTSEN), ==, 0x7fff);
    psc_go(q, LPSC_MMCSD0, 0);
    psc_go(q, LPSC_MMCSD0, 3);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTSEN), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + CLKCON), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + CQ_TDLBA), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + ADMA3_ADDR), ==, 0);
    /* the eMMC kept its RCA and its state */
    qtest_writeb(q, SD0 + PWRCON, 0x0b);
    qtest_writew(q, SD0 + CLKCON, 0x0007);
    qtest_writew(q, SD0 + NORINTSTSEN, 0xffff);
    qtest_writew(q, SD0 + ERRINTSTSEN, 0xffff);
    g_assert_cmphex(card_state(q), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    stop(q);
}

/* ---- the EVM's eMMC in TI's speed modes ---- */

#define PHY_CTRL4       0x10c

/* R1 of a CMD13 (the card's status) */
static uint32_t status(QTestState *q)
{
    clr(q);
    cmd(q, 13, 0x00010000, R1, 0);
    return qtest_readl(q, SD0 + RSP0);
}

/* CMD6 WRITE_BYTE; returns the CMD13 status after it */
static uint32_t switch_byte(QTestState *q, unsigned index, unsigned value)
{
    clr(q);
    cmd(q, 6, 0x03000000 | index << 16 | value << 8, R1B, 0);
    /* the R1 of CMD6 itself precedes the switch: no SWITCH_ERROR there */
    g_assert_cmphex(qtest_readl(q, SD0 + RSP0) & 0x80, ==, 0);
    return status(q);
}

static void read_ext_csd(QTestState *q, uint8_t *x)
{
    clr(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 8, 0, R1 | DATA, 0x10);
    for (int i = 0; i < 512; i += 4) {
        uint32_t v = qtest_readl(q, SD0 + BDATA);

        memcpy(x + i, &v, 4);   /* little-endian host and guest */
    }
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    clr(q);
}

static void pio_block(QTestState *q, bool read, uint32_t lba, uint32_t *buf)
{
    clr(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, read ? 17 : 24, lba, R1 | DATA, read ? 0x10 : 0x00);
    for (int i = 0; i < 128; i++) {
        if (read) {
            buf[i] = qtest_readl(q, SD0 + BDATA);
        } else {
            qtest_writel(q, SD0 + BDATA, buf[i]);
        }
    }
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8002, ==, 0x0002);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
}

/* PHY DLL for SDCLK 200 MHz (FRQSEL 0), receive tap with ITAPDLYENA */
static void dll_on(QTestState *q, unsigned tap)
{
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010001);   /* PDB, EN_RTRIM */
    qtest_clock_step(q, 2 * US);
    qtest_writel(q, SS0 + PHY_CTRL5, 0);            /* FRQSEL 0, DLL mode */
    qtest_writel(q, SS0 + PHY_CTRL1, 0x00010003);   /* ENDLL */
    qtest_clock_step(q, 20 * US);
    g_assert_cmphex(qtest_readl(q, SS0 + PHY_STAT1) & 3, ==, 3);
    qtest_writel(q, SS0 + PHY_CTRL4, 0x200);        /* ITAPCHGWIN */
    qtest_writel(q, SS0 + PHY_CTRL4, 0x300 | tap);
    qtest_writel(q, SS0 + PHY_CTRL4, 0x100 | tap);
}

/*
 * The sequence of TI's Linux mmc_select_hs400() / U-Boot
 * mmc_select_hs400() with sdhci_am654's PHY steps: 8-bit, HS200 at
 * 200 MHz with tuning (CMD21), back to high speed, 8-bit DDR, HS400; then
 * data in HS400. EXT_CSD as TI's dtb and the EVM machine give the card.
 */
static void test_emmc_hs400(void)
{
    QTestState *q = start(false);
    uint8_t x[512];
    uint32_t w[128], r[128];

    emmc_up(q);
    read_ext_csd(q, x);
    g_assert_cmpuint(x[192], ==, 8);                 /* EXT_CSD_REV 5.1 */
    g_assert_cmphex(x[196], ==, 0x57);              /* DEVICE_TYPE */
    g_assert_cmphex(x[197] & 1, ==, 1);             /* driver type 0 */
    for (int i = 0; i < 128; i++) {
        w[i] = 0x9e3779b9u * (i + 1);
    }
    pio_block(q, false, 0x40 * 512, w);             /* byte-addressed */

    g_assert_cmphex(switch_byte(q, 183, 2) & 0x80, ==, 0);  /* 8 bit */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x20);
    g_assert_cmphex(switch_byte(q, 185, 2) & 0x80, ==, 0);  /* HS200 */
    qtest_writew(q, SD0 + HOSTCTL2, 0x000b);        /* 1.8 V, SDR104 */
    qtest_writew(q, SD0 + CLKCON, 0x0007);          /* 200 MHz */
    dll_on(q, 8);
    clr(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010080);
    cmd(q, 21, 0, R1 | DATA, 0x10);                 /* SEND_TUNING_BLOCK */
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x20, ==, 0x20);
    g_assert_cmphex(qtest_readl(q, SD0 + BDATA), ==, 0xff00ffff);
    for (int i = 4; i < 128; i += 4) {
        qtest_readl(q, SD0 + BDATA);
    }
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);

    g_assert_cmphex(switch_byte(q, 185, 1) & 0x80, ==, 0);  /* HS */
    qtest_writew(q, SD0 + HOSTCTL2, 0x0008);
    g_assert_cmphex(switch_byte(q, 183, 6) & 0x80, ==, 0);  /* 8-bit DDR */
    g_assert_cmphex(switch_byte(q, 185, 3) & 0x80, ==, 0);  /* HS400 */
    qtest_writew(q, SD0 + HOSTCTL2, 0x000d);        /* 1.8 V, HS400 */
    qtest_writel(q, SS0 + PHY_CTRL4, 0x77000108);   /* STRBSEL, tap 8 */
    g_assert_cmphex((status(q) >> 9) & 0xf, ==, 4);
    pio_block(q, true, 0x40 * 512, r);
    g_assert_cmpmem(r, sizeof(r), w, sizeof(w));
    read_ext_csd(q, x);
    g_assert_cmphex(x[183], ==, 6);
    g_assert_cmphex(x[185], ==, 3);
    stop(q);
}

/*
 * HS400 is 8-bit DDR only (TRM 12.3.6.1.1): the host in HS400 with a 4-bit
 * or 1-bit bus ends every data transfer with a Data CRC Error and no data
 * (sdhci.c sdhci_ti_hs400_narrow, HW-VERIFY); commands without data work;
 * the same card at 8 bits reads the block the narrow write never reached.
 */
static void test_emmc_hs400_narrow(void)
{
    QTestState *q = start(false);
    uint32_t w[128], v[128], r[128];

    emmc_up(q);
    for (int i = 0; i < 128; i++) {
        w[i] = 0x2545f491u * (i + 3);
        v[i] = ~w[i];
    }
    g_assert_cmphex(switch_byte(q, 183, 2) & 0x80, ==, 0);  /* 8 bit */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x20);
    pio_block(q, false, 0x42 * 512, w);
    g_assert_cmphex(switch_byte(q, 185, 1) & 0x80, ==, 0);  /* HS */
    g_assert_cmphex(switch_byte(q, 183, 6) & 0x80, ==, 0);  /* 8-bit DDR */
    g_assert_cmphex(switch_byte(q, 185, 3) & 0x80, ==, 0);  /* HS400 */
    qtest_writew(q, SD0 + HOSTCTL2, 0x000d);        /* 1.8 V, HS400 */
    qtest_writew(q, SD0 + CLKCON, 0x0007);          /* 200 MHz */

    /* 4-bit write: Data CRC Error, no Buffer Write Ready / Transfer Done */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x02);
    clr(q);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 24, 0x42 * 512, R1 | DATA, 0x00);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8012, ==, 0x8000);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x0020);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & 0x0506, ==, 0);
    g_assert_cmphex((status(q) >> 9) & 0xf, ==, 6);  /* card in rcv */
    clr(q);
    cmd(q, 12, 0, R1B, 0);
    g_assert_cmphex((status(q) >> 9) & 0xf, ==, 4);

    /* 4-bit and 1-bit reads: Data CRC Error, no Buffer Read Ready */
    for (unsigned hc1 = 0x02; ; hc1 = 0x00) {
        qtest_writeb(q, SD0 + HOSTCTL1, hc1);
        clr(q);
        qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
        cmd(q, 17, 0x42 * 512, R1 | DATA, 0x10);
        g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8022, ==,
                        0x8000);
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x0020);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & 0x0a06, ==, 0);
        g_assert_cmphex((status(q) >> 9) & 0xf, ==, 4);
        if (!hc1) {
            break;
        }
    }

    /* 8 bits again: data moves, the narrow write never reached the card */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x20);
    pio_block(q, true, 0x42 * 512, r);
    g_assert_cmpmem(r, sizeof(r), w, sizeof(w));
    pio_block(q, false, 0x42 * 512, v);
    pio_block(q, true, 0x42 * 512, r);
    g_assert_cmpmem(r, sizeof(r), v, sizeof(v));
    stop(q);
}

/* DDR52 (TI's dtb mmc-ddr-1_8v): 8-bit DDR at high speed, 52 MHz */
static void test_emmc_ddr52(void)
{
    QTestState *q = start(false);
    uint32_t w[128], r[128];

    emmc_up(q);
    for (int i = 0; i < 128; i++) {
        w[i] = 0x01000193u * (i + 7);
    }
    g_assert_cmphex(switch_byte(q, 185, 1) & 0x80, ==, 0);  /* HS */
    g_assert_cmphex(switch_byte(q, 183, 6) & 0x80, ==, 0);  /* 8-bit DDR */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x24);          /* 8 bit, high speed */
    qtest_writew(q, SD0 + HOSTCTL2, 0x000c);        /* 1.8 V, DDR50 */
    qtest_writew(q, SD0 + CLKCON, 0x0207);          /* 200 / 4 = 50 MHz */
    pio_block(q, false, 0x41 * 512, w);
    pio_block(q, true, 0x41 * 512, r);
    g_assert_cmpmem(r, sizeof(r), w, sizeof(w));
    stop(q);
}

/*
 * CMD6 to a timing, driver type or bus width the card does not offer:
 * SWITCH_ERROR in the next status, cleared after it; the byte unchanged.
 */
static void test_emmc_switch_errors(void)
{
    QTestState *q = start(false);
    uint8_t x[512];

    emmc_up(q);
    g_assert_cmphex(switch_byte(q, 185, 4) & 0x80, ==, 0x80);  /* no such */
    g_assert_cmphex(status(q) & 0x80, ==, 0);       /* cleared */
    g_assert_cmphex(switch_byte(q, 185, 0x12) & 0x80, ==, 0x80); /* type 1 */
    g_assert_cmphex(switch_byte(q, 183, 0x86) & 0x80, ==, 0x80); /* strobe */
    g_assert_cmphex(switch_byte(q, 183, 3) & 0x80, ==, 0x80);
    g_assert_cmphex(switch_byte(q, 200, 1) & 0x80, ==, 0x80);  /* RO */
    read_ext_csd(q, x);
    g_assert_cmphex(x[183], ==, 0);
    g_assert_cmphex(x[185], ==, 0);
    g_assert_cmphex((status(q) >> 9) & 0xf, ==, 4);
    stop(q);

    /* QEMU's default card: high speed only */
    q = start_with("-global emmc.ext-csd-rev=5 -global emmc.card-type=0x03");
    emmc_up(q);
    g_assert_cmphex(switch_byte(q, 185, 2) & 0x80, ==, 0x80);  /* HS200 */
    g_assert_cmphex(switch_byte(q, 185, 3) & 0x80, ==, 0x80);  /* HS400 */
    g_assert_cmphex(switch_byte(q, 183, 6) & 0x80, ==, 0x80);  /* DDR */
    g_assert_cmphex(switch_byte(q, 185, 1) & 0x80, ==, 0);
    g_assert_cmphex(switch_byte(q, 183, 2) & 0x80, ==, 0);
    read_ext_csd(q, x);
    g_assert_cmphex(x[183], ==, 2);
    g_assert_cmphex(x[185], ==, 1);
    stop(q);
}

/*
 * ERROR_INTR_STS is R/W1TC (sheets 159/160): a new command leaves an
 * earlier error set (it is not even issued: Command Inhibit (CMD) is held,
 * test_cmd_not_issued); a 1 written clears only its bit, then ERROR_INTR
 */
static void test_err_sts_rw1c(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    inject(q, 0x02);                                /* response CRC */
    cmd(q, 13, 0x00010000, R1, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x02);
    qtest_writew(q, SD0 + NORINTSTS, 0x0001);       /* Command Complete */
    /* the next command leaves the error set */
    g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x8001, ==, 0x8000);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x02);
    qtest_writew(q, SD0 + ERRINTSTS, 0x01);         /* another bit: kept */
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x02);
    qtest_writew(q, SD0 + ERRINTSTS, 0x02);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8000, ==, 0);
    stop(q);
}

/*
 * TRM 12.3.6.4.1.10 (sheets 159/160 PRESENTSTATE[27], [0]): from
 * Version 4.10 Command Inhibit (CMD) stays 1 while a response error status
 * (ERROR_INTR_STS 3:0, 11), CMD_NOT_ISS_BY_ERR or AUTOCMD_ERR_STS
 * CMD_NOT_ISSUED is set; a command written then is not issued:
 * CMD_NOT_ISS_BY_ERR 1, no Command Complete, the card does not see it.
 * Software Reset For CMD Line clears them all; data errors do not hold
 * the CMD line.
 */
#define PS_INH_CMD      0x00000001u
#define PS_NOT_ISS      0x08000000u     /* CMD_NOT_ISS_BY_ERR */
#define FORCE_ACMD      0x50            /* FORCE_EVNT_ACMD_ERR_STS */

static void test_cmd_not_issued(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_NOT_ISS),
                    ==, 0);
    /* a command timeout: Command Inhibit (CMD) held, nothing else yet */
    clr(q);
    inject(q, 0x01);
    cmd(q, 13, 0x00010000, R1, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x01);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_NOT_ISS),
                    ==, PS_INH_CMD);
    /* CMD7 deselect written anyway: not issued, the card stays in tran */
    qtest_writew(q, SD0 + NORINTSTS, 0x0001);
    g_assert_cmphex(cmd(q, 7, 0, 0, 0) & 0x8001, ==, 0x8000);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_NOT_ISS),
                    ==, PS_INH_CMD | PS_NOT_ISS);
    /* the error cleared alone: CMD_NOT_ISS_BY_ERR still holds the line */
    qtest_writew(q, SD0 + ERRINTSTS, 0x01);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_NOT_ISS),
                    ==, PS_INH_CMD | PS_NOT_ISS);
    g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x0001, ==, 0);
    /* Software Reset For CMD Line frees it; the card was never deselected */
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_NOT_ISS),
                    ==, 0);
    g_assert_cmphex(card_state(q), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8001, ==, 0x0001);
    /* Response Error (bit 11, forced) holds it too; its W1C frees it */
    clr(q);
    qtest_writew(q, SD0 + FORCE_ERR, 0x0800);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    qtest_writew(q, SD0 + ERRINTSTS, 0x0800);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);
    /* Command Not Issued By Auto CMD12 Error (forced) holds it */
    qtest_writew(q, SD0 + FORCE_ACMD, 0x0080);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0x80);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x0001, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_NOT_ISS, ==,
                    PS_NOT_ISS);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    qtest_writew(q, SD0 + ERRINTSTS, 0xffff);      /* Auto CMD Error */
    clr(q);
    g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x8001, ==, 0x0001);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & (PS_INH_CMD | PS_NOT_ISS),
                    ==, 0);
    /* a data error (Data Timeout, forced) leaves the CMD line free */
    clr(q);
    qtest_writew(q, SD0 + FORCE_ERR, 0x0010);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);
    g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x0001, ==, 0x0001);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    stop(q);
}

/*
 * The bus faults of TRM 12.3.6.1 ("inject-error", no wire in the model):
 * a response's CRC, end bit and index, a read block's CRC; the CRC and
 * index checks only with COMMAND CMD_CRC_CHK_ENA / CMD_INDEX_CHK_ENA
 */
static void test_bus_faults(void)
{
    static const unsigned rsp[] = { 0x02, 0x04, 0x08 };
    QTestState *q = start(false);

    emmc_up(q);
    for (int i = 0; i < 3; i++) {
        clr(q);
        inject(q, rsp[i]);
        g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x8000, ==, 0x8000);
        g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, rsp[i]);
        g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                        PS_INH_CMD);
        qtest_writeb(q, SD0 + SWRST, 0x02);
    }
    /* checks off (COMMAND 0x02: 48-bit response only): taken as it is */
    clr(q);
    inject(q, 0x0a);
    g_assert_cmphex(cmd(q, 13, 0x00010000, 0x02, 0) & 0x8001, ==, 0x0001);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    /* the end bit is checked whatever COMMAND says */
    clr(q);
    inject(q, 0x04);
    cmd(q, 13, 0x00010000, 0x02, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x04);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    /* a read block with a bad CRC: Data CRC Error */
    clr(q);
    inject(q, 0x20);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 17, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x20);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8002, ==, 0x8000);
    stop(q);
}

static void line_ns(QTestState *q, unsigned ns)
{
    qobject_unref(qtest_qmp_assert_success_ref(q,
        "{'execute': 'qom-set', 'arguments': {'path': "
        "'/machine/soc/main_sdhci0', 'property': 'cmd-line-ns', "
        "'value': %u}}", ns));
}

/*
 * Command Inhibit (CMD) is 1 while a command is on the CMD line (TRM
 * 12.3.6.4.1.7.1.1); "cmd-line-ns" gives a command its time on the line
 */
static void test_cmd_on_line(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    line_ns(q, 5 * US);
    clr(q);
    g_assert_cmphex(cmd(q, 13, 0x00010000, R1, 0) & 0x8001, ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    /* a CMD7 deselect and a new argument written meanwhile: no effect */
    g_assert_cmphex(cmd(q, 7, 0, 0, 0) & 0x8001, ==, 0);
    qtest_clock_step(q, 4 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x0001, ==, 0);
    /* off the line: Command Complete, CMD13's own response (tran) */
    qtest_clock_step(q, 1 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8001, ==, 0x0001);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    g_assert_cmphex(qtest_readl(q, SD0 + ARGUMENT), ==, 0);
    /* Software Reset For CMD Line abandons the command on the line */
    clr(q);
    cmd(q, 13, 0x00010000, R1, 0);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);
    qtest_clock_step(q, 10 * US);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x0001, ==, 0);
    /* 0 (the default): a command ends at its write */
    line_ns(q, 0);
    g_assert_cmphex(card_state(q), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x0001, ==, 0x0001);
    stop(q);
}

/* a CMD18 of one block with Auto CMD12, read out by PIO */
static void read_acmd12(QTestState *q)
{
    qtest_writel(q, SD0 + BLKSIZE, 0x00010200);
    cmd(q, 18, 0, R1 | DATA, 0x36);
    qtest_clock_step(q, 5 * US);            /* CMD18 leaves the line */
    for (int i = 0; i < 512; i += 4) {
        qtest_readl(q, SD0 + BDATA);
    }
    qtest_writew(q, SD0 + NORINTSTS, 0xffff);  /* CMD18's own statuses */
}

/*
 * TRM 12.3.6.4.1.10.2 and AUTOCMD_ERR_STS CMD_NOT_ISSUED: a command without
 * data written while the Auto CMD12 is on the CMD line ("cmd-line-ns") is
 * not issued after an Auto CMD12 error; it holds Command Inhibit (CMD) until
 * Software Reset For CMD Line. Without the error it goes after the Auto
 * CMD12.
 */
static void test_acmd_cmd_not_issued(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    line_ns(q, 5 * US);
    clr(q);
    inject(q, 0x100 | (0x04 << 16));        /* Auto CMD12: response CRC */
    read_acmd12(q);
    /* the Auto CMD12 is on the line: no error yet, Command Inhibit 0 */
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);
    cmd(q, 13, 0x00010000, R1, 0);          /* CMD_wo_DAT */
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x100);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0x84);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    qtest_clock_step(q, 20 * US);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x0001, ==, 0);
    /* Software Reset For CMD Line clears CMD_NOT_ISSUED and the hold */
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0x04);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);

    /* no Auto CMD12 error: the waiting CMD13 goes after it */
    clr(q);
    read_acmd12(q);
    cmd(q, 13, 0x00010000, R1, 0);
    qtest_clock_step(q, 5 * US);            /* Auto CMD12 off, CMD13 on */
    g_assert_cmphex(qtest_readw(q, SD0 + ACMDERR), ==, 0);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==,
                    PS_INH_CMD);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x0001, ==, 0);
    qtest_clock_step(q, 5 * US);
    g_assert_cmphex(qtest_readl(q, SD0 + PRNSTS) & PS_INH_CMD, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8001, ==, 0x0001);
    g_assert_cmphex((qtest_readl(q, SD0 + RSP0) >> 9) & 0xf, ==, 4);
    stop(q);
}

/*
 * SWRST_FOR_CMD (4.10) clears the response errors of Command Inhibit
 * (CMD): ERROR_INTR_STS 3:0 and Response Error; the others stay
 */
static void test_swrst_cmd_errors(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    qtest_writew(q, SD0 + FORCE_ERR, 0x0b1f);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x0b1f);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_cmphex(qtest_readb(q, SD0 + SWRST), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x0310);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8000, ==, 0x8000);
    clr(q);
    /* Response Error alone: ERROR_INTR clears with it */
    qtest_writew(q, SD0 + FORCE_ERR, 0x0800);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8000, ==, 0x8000);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8000, ==, 0);
    /* a command timeout: SWRST_FOR_CMD is the recovery */
    inject(q, 0x01);
    cmd(q, 13, 0x00010000, R1, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x01);
    qtest_writeb(q, SD0 + SWRST, 0x02);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(card_state(q), ==, 4);
    stop(q);
}

/*
 * SD Bus Power off and on (TRM 12.3.6.4.1.3): the host has no bus power
 * pin, the eMMC stays powered by the board and keeps its state
 */
static void test_bus_power_cycle(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    g_assert_cmphex(card_state(q), ==, 4);
    qtest_writeb(q, SD0 + PWRCON, 0x0a);            /* SD_BUS_POWER 0 */
    g_assert_cmphex(qtest_readb(q, SD0 + PWRCON), ==, 0x0a);
    qtest_writeb(q, SD0 + PWRCON, 0x0b);
    g_assert_cmphex(card_state(q), ==, 4);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    stop(q);
}

/*
 * The tuning command's response errors are not indicated while Execute
 * Tuning is 1 (TRM 12.3.6.4.2.3.3); outside the procedure they are
 */
static void test_tuning_resp_errors(void)
{
    QTestState *q = start(false);

    emmc_up(q);
    g_assert_cmphex(switch_byte(q, 183, 2) & 0x80, ==, 0);  /* 8 bit */
    qtest_writeb(q, SD0 + HOSTCTL1, 0x20);
    g_assert_cmphex(switch_byte(q, 185, 2) & 0x80, ==, 0);  /* HS200 */
    qtest_writew(q, SD0 + HOSTCTL2, 0x000b);        /* 1.8 V, SDR104 */
    qtest_writew(q, SD0 + CLKCON, 0x0007);
    dll_on(q, 8);
    qtest_writel(q, SD0 + BLKSIZE, 0x00010080);
    /* Execute Tuning 0: a CMD21 without response times out, reported */
    clr(q);
    inject(q, 0x01);
    cmd(q, 21, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0x01);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8020, ==, 0x8000);
    /* Execute Tuning 1: no response, not indicated, no tuning block */
    clr(q);
    qtest_writew(q, SD0 + HOSTCTL2, 0x004b);
    inject(q, 0x01);
    cmd(q, 21, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8020, ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + HOSTCTL2) & 0x40, ==, 0x40);
    /* a response CRC error: not indicated, the tuning block follows */
    clr(q);
    inject(q, 0x02);
    cmd(q, 21, 0, R1 | DATA, 0x10);
    g_assert_cmphex(qtest_readw(q, SD0 + ERRINTSTS), ==, 0);
    g_assert_cmphex(qtest_readw(q, SD0 + NORINTSTS) & 0x8020, ==, 0x0020);
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mmc-behav/cq/data-tasks", test_cq_data);
    qtest_add_func("/j784s4-mmc-behav/cq/doorbell-zero-bits",
                   test_cq_doorbell_zero_bits);
    qtest_add_func("/j784s4-mmc-behav/cq/halt-clear", test_cq_halt_clear);
    qtest_add_func("/j784s4-mmc-behav/cq/coalescing", test_cq_coalescing);
    qtest_add_func("/j784s4-mmc-behav/cq/errors", test_cq_errors);
    qtest_add_func("/j784s4-mmc-behav/card-queue", test_card_queue);
    qtest_add_func("/j784s4-mmc-behav/adma3", test_adma3);
    qtest_add_func("/j784s4-mmc-behav/inject-error", test_inject);
    qtest_add_func("/j784s4-mmc-behav/inject-acmd-error", test_inject_acmd);
    qtest_add_func("/j784s4-mmc-behav/cmd-not-issued-by-error",
                   test_cmd_not_issued);
    qtest_add_func("/j784s4-mmc-behav/block-gap-write", test_gap_write);
    qtest_add_func("/j784s4-mmc-behav/bus-faults", test_bus_faults);
    qtest_add_func("/j784s4-mmc-behav/cmd-on-line", test_cmd_on_line);
    qtest_add_func("/j784s4-mmc-behav/acmd-cmd-not-issued",
                   test_acmd_cmd_not_issued);
    qtest_add_func("/j784s4-mmc-behav/phy-time", test_phy_time);
    qtest_add_func("/j784s4-mmc-behav/iomux-gating", test_iomux_gating);
    qtest_add_func("/j784s4-mmc-behav/module-reset", test_module_reset);
    qtest_add_func("/j784s4-mmc-behav/emmc/hs400", test_emmc_hs400);
    qtest_add_func("/j784s4-mmc-behav/emmc/hs400-narrow",
                   test_emmc_hs400_narrow);
    qtest_add_func("/j784s4-mmc-behav/emmc/ddr52", test_emmc_ddr52);
    qtest_add_func("/j784s4-mmc-behav/emmc/switch-errors",
                   test_emmc_switch_errors);
    qtest_add_func("/j784s4-mmc-behav/err-sts-rw1c", test_err_sts_rw1c);
    qtest_add_func("/j784s4-mmc-behav/swrst-cmd-errors",
                   test_swrst_cmd_errors);
    qtest_add_func("/j784s4-mmc-behav/bus-power-cycle",
                   test_bus_power_cycle);
    qtest_add_func("/j784s4-mmc-behav/emmc/tuning-resp-errors",
                   test_tuning_resp_errors);
    return g_test_run();
}
