/*
 * qtest for the J784S4 VPAC Multi-Scaler (MSC) registers
 * (hw/misc/ti-j784s4-vpac-msc.c.inc in the VPAC model).  Values: TI's
 * register workbook J784S4_Registers_Public_20250808 sheet 248_VPAC0
 * (MSC_CFG_VP_CFG_VP at window offset 0x0c0000, MSC_CFG_VP_LSE_CFG_VP at
 * 0x0c0800); behaviour: TRM SPRUJ52E 6.7.5.  Interrupt line: TI appendix
 * 002-interrupts-outputs.csv (VPAC0_VPAC_LEVEL_OUT_0 GIC SPI_IN 200).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define SPI_VPAC0(k)    (168 + (k))     /* SPI_IN 200 + k */

#define ENABLE          0x000004
#define   ENABLE_MSC    BIT(4)
#define INTD_EN_L(n, k) (0x004100 + (n) * 0x20 + (k) * 4)
#define INTD_ST_L(n, k) (0x004500 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_L(n, k) (0x004700 + (n) * 0x20 + (k) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA4_SCH        0x010a80
#define HWA4_HOP        0x010a84
#define HWA4_WDT        0x010a88
#define   WDT_EN        BIT(0)
#define   WDT_STATUS    BIT(1)
#define   WDT_MODE      BIT(2)
#define HWA5_SCH        0x010ce0
#define HWA5_HOP        0x010ce4

#define MSC_CONTROL     0x0c0004
#define MSC_FILT_CFG(j) (0x0c0010 + (j) * 0x20)
#define LSE_STATUS_ERROR 0x0c0804
#define LSE_IDLE        0x0c0808
#define LSE_SRC_BUF_BA(t, k) (0x0c0820 + (t) * 0x20 + (k) * 4)
#define LSE_DST_BUF_CFG(j) (0x0c0850 + (j) * 0x10)
#define LSE_DST_BUF_BA(j) (0x0c085c + (j) * 0x10)
#define BUF_EN          BIT(31)
#define THREAD_MAP_1    BIT(7)

/* STATUS_IDLE_MODE: VM_RD_PORT 0, VM_WR_PORT 1, IN 7:4, OUT 21:12 */
#define IDLE_PORTS      0x3
#define IDLE_IN(t)      BIT(4 + (t))
#define IDLE_OUT(j)     BIT(12 + (j))

/*
 * INTD group 2: MSC LSE_FR_DONE_EVT_0/1 bits 0/1, SL2_RD_ERR 2, SL2_WR_ERR
 * 3 (TRM Table 6-122, sheet 248 ENABLE_REG_LEVEL_VPAC_OUT_n_2); group 3: HTS
 */
#define EV_FR_DONE(t)   BIT(t)
#define EV_SL2_RD       BIT(2)
#define EV_SL2_WR       BIT(3)
#define EV_PIPE_DONE(p) BIT(p)
#define EV_WDT_HWA4     BIT(24)

/* PSC0: VPAC0 is LPSC 106 in power domain 29 (TRM 5.3.2 Table 5-28) */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124   /* GO of PDs 32-63 */
#define PSC_PDCTL(d)    (0x300 + (d) * 4)
#define PSC_MDSTAT(m)   (0x800 + (m) * 4)
#define PSC_MDCTL(m)    (0xa00 + (m) * 4)

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

/*
 * Every MSC core and MSC LSE row of sheet 248 (generated from the model's
 * table hw/misc/ti-j784s4-vpac-regs.c.inc, itself generated from
 * the workbook): offset, reset, R/W mask, R/W1TC mask,
 * stride and count, second stride and count.  Bits in neither mask are R
 * or reserved: they keep the reset value.
 */
static const struct {
    uint32_t off, reset, rw, w1c, stride, n, stride2, n2;
} msc_regs[] = {
    { 0x0c0000, 0x64c20100, 0x00000000, 0x0, 0x0, 1, 0, 1 }, /* REVISION */
    { 0x0c0004, 0x0, 0x00000001, 0x0, 0x0, 1, 0, 1 }, /* CONTROL */
    { 0x0c0010, 0x200000, 0x007fffff, 0x0, 0x20, 10, 0, 1 }, /* FILT_CFG_j */
    { 0x0c0014, 0x0, 0x1fff1fff, 0x0, 0x20, 10, 0, 1 }, /* FILT_SRC_ROI_j */
    { 0x0c0018, 0x0, 0x1fff1fff, 0x0, 0x20, 10, 0, 1 }, /* FILT_OUT_SIZE_j */
    { 0x0c001c, 0x0, 0x7fff7fff, 0x0, 0x20, 10, 0, 1 }, /* FILT_FIRINC_j */
    { 0x0c0020, 0x0, 0x0fff0fff, 0x0, 0x20, 10, 0, 1 }, /* FILT_ACC_INIT_j */
    { 0x0c0180, 0x0, 0x3fffffff, 0x0, 0x8, 2, 0, 1 }, /* COEF_SP_C210_j */
    { 0x0c0184, 0x0, 0x000fffff, 0x0, 0x8, 2, 0, 1 }, /* COEF_SP_C43_j */
    { 0x0c0200, 0x0, 0x3fffffff, 0x0, 0x100, 4, 8, 32 }, /* COEF_MP_PH_C210_j_k */
    { 0x0c0204, 0x0, 0x000fffff, 0x0, 0x100, 4, 8, 32 }, /* COEF_MP_PH_C43_j_k */
    { 0x0c0800, 0x466ac292, 0x00000000, 0x0, 0x0, 1, 0, 1 }, /* STATUS_PARAM */
    { 0x0c0804, 0x0, 0x00000000, 0x7f1f, 0x0, 1, 0, 1 }, /* STATUS_ERROR */
    { 0x0c0808, 0x0, 0x00000000, 0x0, 0x0, 1, 0, 1 }, /* STATUS_IDLE_MODE */
    { 0x0c080c, 0x0, 0x00000113, 0x0, 0x0, 1, 0, 1 }, /* CFG_LSE */
    { 0x0c0810, 0x0, 0x003fff9f, 0x0, 0x20, 2, 0, 1 }, /* SRC_CFG_j */
    { 0x0c0818, 0x0, 0x1fff1fff, 0x0, 0x20, 2, 0, 1 }, /* SRC_FRAME_SIZE_j */
    { 0x0c081c, 0x0, 0xffffffc0, 0x0, 0x20, 2, 0, 1 }, /* SRC_BUF_ATTR_j */
    { 0x0c0820, 0x0, 0xf8ffffc0, 0x0, 0x20, 2, 4, 4 }, /* SRC_BUF_BA_j_k */
    { 0x0c0850, 0x0, 0x3000079f, 0x0, 0x10, 10, 0, 1 }, /* DST_BUF_CFG_j */
    { 0x0c0854, 0x0, 0x01ffffc0, 0x0, 0x10, 10, 0, 1 }, /* DST_BUF_ATTR0_j */
    { 0x0c085c, 0x0, 0xe0ffffc0, 0x0, 0x10, 10, 0, 1 }, /* DST_BUF_BA_j */
    { 0x0c093c, 0x8, 0x0000003f, 0x0, 0x0, 1, 0, 1 }, /* DST_COMMON_CFG */
    { 0x0c0940, 0x0, 0x00000000, 0x0, 0x4, 10, 0, 1 }, /* PSA_SIGNATURE_j */
    { 0x0c0970, 0x0, 0x0000007f, 0x0, 0x0, 1, 0, 1 }, /* SRC0_CFG1 */
    { 0x0c0974, 0x0, 0x00001fff, 0x0, 0x0, 1, 0, 1 }, /* SRC0_FRAME_SIZE1 */
    { 0x0c0990, 0x0, 0x0000007f, 0x0, 0x0, 1, 0, 1 }, /* SRC1_CFG1 */
    { 0x0c0994, 0x0, 0x00001fff, 0x0, 0x0, 1, 0, 1 }, /* SRC1_FRAME_SIZE1 */
    { 0x0c09e0, 0x0, 0x00000000, 0x0, 0x4, 5, 0, 1 }, /* DBG_j */
};

#define MSC_NWORDS      380

/* Every word of the MSC rows: its offset and row */
static int msc_words(uint32_t *off, int *row)
{
    int n = 0;

    for (int i = 0; i < ARRAY_SIZE(msc_regs); i++) {
        for (int j = 0; j < msc_regs[i].n; j++) {
            for (int k = 0; k < msc_regs[i].n2; k++) {
                g_assert_cmpint(n, <, MSC_NWORDS);
                off[n] = msc_regs[i].off + j * msc_regs[i].stride +
                         k * msc_regs[i].stride2;
                row[n++] = i;
            }
        }
    }
    return n;
}

static void check_resets(QTestState *q, uint64_t b)
{
    uint32_t off[MSC_NWORDS];
    int row[MSC_NWORDS];

    g_assert_cmpint(msc_words(off, row), ==, MSC_NWORDS);
    for (int n = 0; n < MSC_NWORDS; n++) {
        g_assert_cmphex(qtest_readl(q, b + off[n]), ==,
                        msc_regs[row[n]].reset);
    }
}

static void sl2_err(QTestState *q, const char *dev, int line)
{
    qtest_set_irq_in(q, dev, "msc-sl2-err", line, 1);
    qtest_set_irq_in(q, dev, "msc-sl2-err", line, 0);
}

/*
 * TI's reset of every MSC word (380) of both instances at power-on, and
 * of VPAC0 again after a system reset with every word written and an SL2
 * read and write error captured
 */
static void test_reset(void)
{
    QTestState *q = start();
    uint32_t off[MSC_NWORDS];
    int row[MSC_NWORDS];

    check_resets(q, VPAC0);
    check_resets(q, VPAC1);
    msc_words(off, row);
    for (int n = 0; n < MSC_NWORDS; n++) {
        wr(q, off[n], 0x5a5a5a5a);
    }
    sl2_err(q, "/machine/soc/vpac0", (3 << 3) | 1);
    sl2_err(q, "/machine/soc/vpac0", 0x80 | (9 << 3) | 2);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x4a19);
    g_assert_cmphex(rd(q, MSC_FILT_CFG(9)), ==, 0x5a5a5a5a & 0x7fffff);
    qtest_system_reset(q);
    check_resets(q, VPAC0);
    qtest_quit(q);
}

/*
 * Sheet 248 access of every MSC word: all ones then all zeros written,
 * R/W bits follow, R/W1TC bits (STATUS_ERROR) stay clear, R and reserved
 * bits keep TI's reset (REVISION, STATUS_PARAM, STATUS_IDLE_MODE between
 * frames, PSA_SIGNATURE_j, DBG_j, the ADDR_6_LSB / BUF_STRIDE_6_LSB bits,
 * DST_BUF_CFG_j CH_DISABLED although YUV422_OUT_EN is written: no MSC
 * output is a YUV422 luma channel, see the HW-VERIFY in the model).
 * VPAC1's MSC keeps its reset.
 */
static void test_access(void)
{
    QTestState *q = start();
    uint32_t off[MSC_NWORDS];
    int row[MSC_NWORDS];

    msc_words(off, row);
    for (int n = 0; n < MSC_NWORDS; n++) {
        uint32_t rw = msc_regs[row[n]].rw;
        uint32_t keep = msc_regs[row[n]].reset & ~(rw | msc_regs[row[n]].w1c);

        wr(q, off[n], 0xffffffff);
        g_assert_cmphex(rd(q, off[n]), ==, keep | rw);
        wr(q, off[n], 0);
        g_assert_cmphex(rd(q, off[n]), ==, keep);
        wr(q, off[n], 0xffffffff);
    }
    check_resets(q, VPAC1);
    /* offsets with no register between the MSC rows read 0, keep nothing */
    wr(q, 0x0c0008, 0xffffffff);
    g_assert_cmphex(rd(q, 0x0c0008), ==, 0);
    wr(q, 0x0c0968, 0xffffffff);
    g_assert_cmphex(rd(q, 0x0c0968), ==, 0);
    wr(q, 0x0c0a30, 0xffffffff);                   /* DBG_j HW-VERIFY */
    g_assert_cmphex(rd(q, 0x0c0a30), ==, 0);
    qtest_quit(q);
}

/*
 * VPAC_MSC_LSE_SL2_RD_ERR / SL2_WR_ERR (TRM 6.7.5.3.2.2-3, 6.7.5.8.1.6):
 * STATUS_ERROR keeps the last non-zero status with its channel, R/W1TC
 * per field; each error pulses INTD group 2 bit 2 (read) / 3 (write) to
 * VPAC_LEVEL_OUT_0; a status of 0 or a channel the MSC does not have
 * changes nothing; VPAC1 is separate; an error does not end a frame.
 */
static void test_sl2_err(void)
{
    QTestState *q = start();
    const char *v0 = "/machine/soc/vpac0", *v1 = "/machine/soc/vpac1";

    wr(q, INTD_EN_L(0, 2), EV_SL2_RD | EV_SL2_WR);
    sl2_err(q, v0, (3 << 3) | 1);                   /* input 3, addressing */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x19);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_SL2_RD);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    sl2_err(q, v0, 2 << 3);                         /* status 0: success */
    sl2_err(q, v0, (4 << 3) | 3);                   /* no input 4 */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x19);
    sl2_err(q, v0, (1 << 3) | 5);                   /* the last one kept */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x0d);
    sl2_err(q, v0, 0x80 | (9 << 3) | 3);            /* output 9, timeout */
    sl2_err(q, v0, 0x80 | (10 << 3) | 1);           /* no output 10 */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x4b0d);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_SL2_RD | EV_SL2_WR);
    g_assert_cmphex(qtest_readl(q, VPAC1 + LSE_STATUS_ERROR), ==, 0);
    /* W1TC per field */
    wr(q, LSE_STATUS_ERROR, 0x1f);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x4b00);
    wr(q, LSE_STATUS_ERROR, 0x0100);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x4a00);
    wr(q, LSE_STATUS_ERROR, 0x7f00);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0);
    /* the INTD status is the event's: cleared in STATUS_CLR only */
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_SL2_RD | EV_SL2_WR);
    wr(q, INTD_CLR_L(0, 2), EV_SL2_RD | EV_SL2_WR);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    /* VPAC1's input */
    sl2_err(q, v1, 0x80 | (0 << 3) | 7);
    g_assert_cmphex(qtest_readl(q, VPAC1 + LSE_STATUS_ERROR), ==, 0x0700);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);
    /* inside a thread-0 frame: kept, the frame still ends */
    wr(q, ENABLE, ENABLE_MSC);
    wr(q, MSC_CONTROL, 1);
    wr(q, LSE_SRC_BUF_BA(0, 0), BUF_EN | 0x1000);
    wr(q, LSE_DST_BUF_BA(6), BUF_EN | 0x8000);
    wr(q, HWA4_SCH, 0x1000 | 1 | (2 << 1));
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0) | EV_SL2_RD | EV_SL2_WR);
    wr(q, PIPE_CTL(2), 1);
    sl2_err(q, v0, 0x80 | (6 << 3) | 2);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x3200);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(6));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_SL2_WR | EV_FR_DONE(0));
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x3200);
    qtest_quit(q);
}

/* Thread 0 with input buffer 0 and output channel @out on pipeline @p */
static void setup_thread0(QTestState *q, int p, int out)
{
    wr(q, ENABLE, ENABLE_MSC);
    wr(q, MSC_CONTROL, 1);
    wr(q, LSE_SRC_BUF_BA(0, 0), BUF_EN | 0x1000);
    wr(q, LSE_DST_BUF_CFG(out), 0);                 /* THREAD_MAP 0 */
    wr(q, LSE_DST_BUF_BA(out), BUF_EN | 0x8000);
    wr(q, HWA4_SCH, 0x1000 | 1 | (p << 1));
}

/*
 * A thread-0 frame (TRM 6.7.5.3.2.1, 6.7.5.4.3.3): the LSE is ACTIVE on
 * input channel 0, output channel 2 and both VBUSM ports while it runs;
 * at the end FR_DONE_EVT_0 (INTD 2.0), PIPE_DONE and IDLE again.
 */
static void test_frame_thread0(void)
{
    QTestState *q = start();

    setup_thread0(q, 0, 2);
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0) | EV_FR_DONE(1));
    wr(q, INTD_EN_L(0, 3), EV_PIPE_DONE(0));
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(2));
    g_assert_cmphex(extract32(rd(q, HWA4_SCH), 7, 4), ==, 1);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_FR_DONE(0));
    g_assert_cmphex(rd(q, INTD_ST_L(0, 3)), ==, EV_PIPE_DONE(0));
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_quit(q);
}

/*
 * Thread 1 (HWA5): only the outputs whose THREAD_MAP is 1 are ACTIVE; an
 * enabled output mapped to thread 0 stays IDLE; FR_DONE_EVT_1 (INTD 2.1).
 */
static void test_frame_thread1(void)
{
    QTestState *q = start();

    wr(q, ENABLE, ENABLE_MSC);
    wr(q, MSC_CONTROL, 1);
    wr(q, LSE_SRC_BUF_BA(1, 2), BUF_EN | 0x2000);  /* buffer 2 is enough */
    wr(q, LSE_DST_BUF_CFG(3), THREAD_MAP_1);
    wr(q, LSE_DST_BUF_BA(3), BUF_EN | 0x4000);
    wr(q, LSE_DST_BUF_CFG(7), THREAD_MAP_1);
    wr(q, LSE_DST_BUF_BA(7), BUF_EN | 0x6000);
    wr(q, LSE_DST_BUF_CFG(8), THREAD_MAP_1);       /* not enabled */
    wr(q, LSE_DST_BUF_BA(0), BUF_EN | 0x8000);     /* thread 0 */
    wr(q, HWA5_SCH, 0x1000 | 1 | (3 << 1));
    wr(q, INTD_EN_L(1, 2), EV_FR_DONE(0) | EV_FR_DONE(1));
    wr(q, PIPE_CTL(3), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==,
                    IDLE_PORTS | IDLE_IN(1) | IDLE_OUT(3) | IDLE_OUT(7));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(3)), ==, 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(1, 2)), ==, EV_FR_DONE(1));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(1)));
    qtest_quit(q);
}

/* Both threads in one pipeline: both ACTIVE, both FR_DONE events */
static void test_frame_both(void)
{
    QTestState *q = start();

    setup_thread0(q, 5, 0);
    wr(q, LSE_SRC_BUF_BA(1, 0), BUF_EN | 0x3000);
    wr(q, LSE_DST_BUF_CFG(9), THREAD_MAP_1);
    wr(q, LSE_DST_BUF_BA(9), BUF_EN | 0xa000);
    wr(q, HWA5_SCH, 0x1000 | 1 | (5 << 1));
    wr(q, HWA5_HOP, 0);                             /* no TDONE count */
    wr(q, HWA4_HOP, 0);
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0) | EV_FR_DONE(1));
    wr(q, PIPE_CTL(5), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) |
                    IDLE_IN(1) | IDLE_OUT(0) | IDLE_OUT(9));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(5)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==,
                    EV_FR_DONE(0) | EV_FR_DONE(1));
    qtest_quit(q);
}

/*
 * CONTROL.MSC_ENABLE clear (sheet 248 CONTROL; 6.7.5.8.1.1): the thread
 * does not run, the pipeline holds, the LSE stays IDLE and the HWA4 HTS
 * watchdog (WDTIMER resets to 0: armed here with WDTIMER_EN and
 * WDTIMER_MODE, 128K cycles of 720 MHz = 182 us) fires; setting
 * MSC_ENABLE lets the frame finish.
 */
static void test_msc_enable_gates(void)
{
    QTestState *q = start();

    setup_thread0(q, 1, 4);
    wr(q, MSC_CONTROL, 0);
    wr(q, HWA4_WDT, WDT_EN | WDT_MODE);
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0));
    wr(q, INTD_EN_L(0, 3), EV_PIPE_DONE(1) | EV_WDT_HWA4);
    wr(q, PIPE_CTL(1), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, 1);    /* held */
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, HWA4_WDT) & WDT_STATUS, ==, WDT_STATUS);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 3)), ==, EV_WDT_HWA4);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(0)));
    wr(q, MSC_CONTROL, 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(4));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_FR_DONE(0));
    g_assert_cmphex(rd(q, INTD_ST_L(0, 3)), ==,
                    EV_WDT_HWA4 | EV_PIPE_DONE(1));
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    qtest_quit(q);
}

/*
 * The VPAC_REGS ENABLE bit 4 (MSC clock) gates the MSC as well, with
 * CONTROL.MSC_ENABLE set.
 */
static void test_top_enable_gates(void)
{
    QTestState *q = start();

    setup_thread0(q, 2, 1);
    wr(q, ENABLE, 0);
    wr(q, PIPE_CTL(2), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(2)), ==, 1);
    wr(q, ENABLE, ENABLE_MSC);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(2)), ==, 0);
    qtest_quit(q);
}

/*
 * A thread needs an enabled input buffer and an enabled output channel
 * mapped to it (6.7.5.8.1.4, sheet SRC_BUF_BA ENABLE): without either the
 * frame never ends; the missing enable, written later, releases it.
 */
static void test_channels_needed(void)
{
    QTestState *q = start();

    /* no input buffer enabled */
    setup_thread0(q, 4, 5);
    wr(q, LSE_SRC_BUF_BA(0, 0), 0x1000);
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0));
    wr(q, PIPE_CTL(4), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(4)), ==, 1);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);
    wr(q, LSE_SRC_BUF_BA(0, 3), BUF_EN | 0x1000);  /* any of the four */
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(4)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_FR_DONE(0));
    wr(q, 0x004700 + 2 * 4, EV_FR_DONE(0));         /* STATUS_CLR */

    /* output 5 enabled but mapped to thread 1: thread 0 has none */
    wr(q, LSE_DST_BUF_CFG(5), THREAD_MAP_1);
    wr(q, PIPE_CTL(4), 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(4)), ==, 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    wr(q, LSE_DST_BUF_CFG(5), 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(5));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(4)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_FR_DONE(0));

    /* output channel disabled: held again */
    wr(q, 0x004700 + 2 * 4, EV_FR_DONE(0));
    wr(q, LSE_DST_BUF_BA(5), 0x8000);
    wr(q, PIPE_CTL(4), 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(4)), ==, 1);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);
    qtest_quit(q);
}

/* VPAC1's MSC is its own: a VPAC0 frame leaves VPAC1's LSE IDLE */
static void test_vpac1_separate(void)
{
    QTestState *q = start();

    setup_thread0(q, 0, 0);
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(0));
    g_assert_cmphex(qtest_readl(q, VPAC1 + LSE_IDLE), ==, 0);
    g_assert_cmphex(qtest_readl(q, VPAC1 + MSC_CONTROL), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.5.1.2 and 6.7.5.8.1.1: the MSC checks none of its parameters,
 * software keeps the LSE and core settings consistent.  Every core word
 * and every LSE frame, buffer and format word written all ones (filters
 * on, ROIs and output sizes beyond the input, odd strides and phases): a
 * thread-0 frame still ends with FR_DONE_EVT_0 and no error status.  The
 * LSE has 10 output channels and no more: an 11th at DST_BUF_BA_j's
 * stride is no register and runs no thread.
 */
static void test_no_param_check(void)
{
    QTestState *q = start();
    uint32_t off[MSC_NWORDS];
    int row[MSC_NWORDS];
    int nw = msc_words(off, row);

    for (int n = 0; n < nw; n++) {
        uint32_t base = msc_regs[row[n]].off;

        /* the run controls (CONTROL, CFG_LSE, channel enables, thread map) */
        if (base == MSC_CONTROL || base == 0x0c080c ||
            base == LSE_SRC_BUF_BA(0, 0) || base == LSE_DST_BUF_CFG(0) ||
            base == LSE_DST_BUF_BA(0) || base == LSE_STATUS_ERROR) {
            continue;
        }
        wr(q, off[n], 0xffffffff);
    }
    wr(q, ENABLE, ENABLE_MSC);
    wr(q, MSC_CONTROL, 1);
    wr(q, LSE_SRC_BUF_BA(0, 0), BUF_EN | 0x1000);
    wr(q, LSE_DST_BUF_BA(10), BUF_EN | 0x8000);     /* no output 10 */
    g_assert_cmphex(rd(q, LSE_DST_BUF_BA(10)), ==, 0);
    wr(q, HWA4_SCH, 0x1000 | 1);                    /* pipeline 0 */
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0));
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);

    wr(q, LSE_DST_BUF_BA(2), BUF_EN | 0x8000);     /* THREAD_MAP 0 */
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(2));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, EV_FR_DONE(0));
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, MSC_FILT_CFG(9)), ==, 0x007fffff);
    qtest_quit(q);
}

/* PD @pd on, LPSC @lpsc to @next (0 SwRstDisable, 2 Disable, 3 Enable) */
static void psc_set(QTestState *q, int pd, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(q, PSC0 + PSC_MDCTL(lpsc));

    qtest_writel(q, PSC0 + PSC_PDCTL(pd), 1);
    qtest_writel(q, PSC0 + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(q, PSC0 + (pd < 32 ? PSC_PTCMD : PSC_PTCMD_H),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

/*
 * TRM 6.7.5.7: one synchronous reset resets the whole MSC; it is VPAC0's
 * MSC_RST, driven by the PSC module reset of LPSC 106 (TRM 6.7.2.3, 5.3.2
 * Table 5-28).  Every MSC word written, an SL2 read error kept and a
 * thread-0 frame running: Disable keeps them; SwRstDisable brings all 380
 * words back to TI's resets and drops the frame (no FR_DONE_EVT_0 once the
 * module is enabled again); VPAC1's MSC (LPSC 112) keeps its words.
 */
static void test_lpsc_reset(void)
{
    QTestState *q = start();
    uint32_t off[MSC_NWORDS];
    int row[MSC_NWORDS];
    int nw = msc_words(off, row);

    psc_set(q, 29, 106, 3);
    for (int n = 0; n < nw; n++) {
        wr(q, off[n], 0x5a5a5a5a);
    }
    qtest_writel(q, VPAC1 + MSC_FILT_CFG(9), 0x1234);
    setup_thread0(q, 0, 2);
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0));
    sl2_err(q, "/machine/soc/vpac0", (3 << 3) | 1);
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, IDLE_PORTS | IDLE_IN(0) | IDLE_OUT(2));

    psc_set(q, 29, 106, 2);                         /* Disable: kept */
    g_assert_cmphex(rd(q, MSC_FILT_CFG(9)), ==, 0x5a5a5a5a & 0x7fffff);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x19);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);

    psc_set(q, 29, 106, 0);                         /* module reset */
    psc_set(q, 29, 106, 3);
    check_resets(q, VPAC0);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    wr(q, INTD_EN_L(0, 2), EV_FR_DONE(0));
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(0)));
    g_assert_cmphex(qtest_readl(q, VPAC1 + MSC_FILT_CFG(9)), ==, 0x1234);
    qtest_quit(q);
}

/*
 * VPAC1 (0x03C00000, TRM 2.1 Table 2-1 VPAC1_PAR_VPAC_MSC_CFG_VP at
 * 0x03CC0000) has the MSC and NF CONTROL registers at VPAC0's offsets
 * with sheet 248's access: MSC CONTROL bit 0 R/W, NF CONTROL 10:6
 * reserved (read 0, ignore writes).  Each instance keeps its own value,
 * and VPAC1's module reset (MAIN PSC PD 34, LPSC 112) puts both of
 * VPAC1's back to 0 and leaves VPAC0's.
 */
#define NF_CONTROL      0x0c2004
#define NF_CONTROL_RW   0xfffff83fu

static void test_vpac1_controls(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, VPAC1 + MSC_CONTROL), ==, 0);
    g_assert_cmphex(qtest_readl(q, VPAC1 + NF_CONTROL), ==, 0);
    qtest_writel(q, VPAC1 + MSC_CONTROL, 0xffffffff);
    qtest_writel(q, VPAC1 + NF_CONTROL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, VPAC1 + MSC_CONTROL), ==, 1);
    g_assert_cmphex(qtest_readl(q, VPAC1 + NF_CONTROL), ==, NF_CONTROL_RW);
    g_assert_cmphex(rd(q, MSC_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, NF_CONTROL), ==, 0);

    wr(q, NF_CONTROL, 0x00000041);                  /* bit 6 reserved */
    g_assert_cmphex(rd(q, NF_CONTROL), ==, 0x00000001);
    qtest_writel(q, VPAC1 + NF_CONTROL, 0x00000400);   /* bit 10 reserved */
    g_assert_cmphex(qtest_readl(q, VPAC1 + NF_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, NF_CONTROL), ==, 0x00000001);
    qtest_writel(q, VPAC1 + MSC_CONTROL, 0);
    g_assert_cmphex(qtest_readl(q, VPAC1 + MSC_CONTROL), ==, 0);

    qtest_writel(q, VPAC1 + MSC_CONTROL, 1);
    qtest_writel(q, VPAC1 + NF_CONTROL, 0x0000f800);
    wr(q, MSC_CONTROL, 1);
    psc_set(q, 34, 112, 3);
    psc_set(q, 34, 112, 0);                         /* VPAC1 module reset */
    psc_set(q, 34, 112, 3);
    g_assert_cmphex(qtest_readl(q, VPAC1 + MSC_CONTROL), ==, 0);
    g_assert_cmphex(qtest_readl(q, VPAC1 + NF_CONTROL), ==, 0);
    g_assert_cmphex(rd(q, MSC_CONTROL), ==, 1);
    g_assert_cmphex(rd(q, NF_CONTROL), ==, 0x00000001);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-msc/reset", test_reset);
    qtest_add_func("/j784s4-vpac-msc/access", test_access);
    qtest_add_func("/j784s4-vpac-msc/sl2-err", test_sl2_err);
    qtest_add_func("/j784s4-vpac-msc/frame-thread0", test_frame_thread0);
    qtest_add_func("/j784s4-vpac-msc/frame-thread1", test_frame_thread1);
    qtest_add_func("/j784s4-vpac-msc/frame-both", test_frame_both);
    qtest_add_func("/j784s4-vpac-msc/msc-enable-gates",
                   test_msc_enable_gates);
    qtest_add_func("/j784s4-vpac-msc/top-enable-gates",
                   test_top_enable_gates);
    qtest_add_func("/j784s4-vpac-msc/channels-needed", test_channels_needed);
    qtest_add_func("/j784s4-vpac-msc/vpac1-separate", test_vpac1_separate);
    qtest_add_func("/j784s4-vpac-msc/no-param-check", test_no_param_check);
    qtest_add_func("/j784s4-vpac-msc/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-vpac-msc/vpac1-controls", test_vpac1_controls);
    return g_test_run();
}
