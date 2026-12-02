/*
 * QTest: J784S4 DMPAC0_DRU_0, the DMPAC's UTC (hw/dma/ti-k3-dru.c)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's register workbook J784S4_Registers_Public_20250808
 * sheet 87_DMPAC0_DRU_0 (DRU_PID 662C0900h, DRU_CAPABILITIES 59000D0F00h,
 * QUEUE_CFG_j j 0-4, CHNRT CFG fields PAUSE_ON_ERR and CHAN_TYPE_OWNER
 * (no ATYPE), CHRT_CTL ENABLE, TEARDOWN and PAUSE (28:0 reserved: no
 * FORCED_TEARDOWN), the SET registers); TRM SPRUJ52E 2.1 (the regions
 * at 0x0F600000: DRU, SET +4000h, QUEUE +8000h, CHNRT +40000h, CHRT
 * +60000h, CHATOMIC +80000h, CAUSE +E0000h; no MMU and no CHCORE
 * region), 10.4.3.1.2 (a channel's configuration is written only while
 * it is disabled), 10.4.3.1.5 (teardown); the appendix
 * J784S4_Appendix_Public_20250628 "Interrupts (outputs)" of
 * DMPAC0_DRU_0 (ERROR_OUT_c, COMPLETE_OUT_c, LOCAL_OUT_EVENT_OUT_c to
 * DMPAC0_INTD_0 IP_INTR_IN 96 + c, 128 + c, 160 + c; PROT_ERR to 192).
 * Channel stride 0x100 and 32 channels: see the model's HW-VERIFY in
 * hw/arm/ti-j784s4.c.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm,offscope-alarm=off"
#define DRU                 0x0f600000ULL
#define DRU_PID             (DRU + 0x0)
#define DRU_CAP             (DRU + 0x8)
#define DRU_PRI_MASK0       (DRU + 0x40)        /* DRU0 has it, not this */
#define SET_SHARED          (DRU + 0x4000)
#define SET_COMP            (DRU + 0x4040)
#define SET_ERR             (DRU + 0x4080)
#define SET_LOCAL           (DRU + 0x40c0)
#define QCFG(j)             (DRU + 0x8000 + (j) * 8)
#define QSTATUS(j)          (DRU + 0x8040 + (j) * 8)
#define MMU_PID             (DRU + 0xa000)      /* DRU0's MMU, not here */
#define CHNRT_CFG(c)        (DRU + 0x40000 + (c) * 0x100)
#define CHNRT_OES(c)        (DRU + 0x40020 + (c) * 0x100)
#define CHNRT_SCHED(c)      (DRU + 0x40060 + (c) * 0x100)
#define CHRT_CTL(c)         (DRU + 0x60000 + (c) * 0x100)
#define CHRT_DET(c)         (DRU + 0x60010 + (c) * 0x100)
#define ATOMIC(c)           (DRU + 0x80000 + (c) * 0x100)  /* R here */
#define CORE(c)             (DRU + 0xa0000 + (c) * 0x100)  /* DRU0 only */
#define CAUSE(y)            (DRU + 0xe0000 + (y) * 8)

#define CFG_PAUSE_ON_ERR    0x80000000u
#define CFG_OWNER           0x00080000u
#define CFG_ATYPE           0x02000000u         /* DRU0's, not here */
#define CTL_EN              0x80000000u
#define CTL_TDOWN           0x40000000u
#define CTL_FTDOWN          0x10000000u         /* DRU0's, not here */

#define INTD                0x0f401000ULL
/* LEVEL set (0), line 0, group k (inputs 32k .. 32k + 31) */
#define INTD_ENABLE(k)      (INTD + 0x100 + 4 * (k))
#define INTD_STATUS(k)      (INTD + 0x500 + 4 * (k))
#define INTD_STATUS_CLR(k)  (INTD + 0x700 + 4 * (k))

static void test_ident(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, DRU_PID), ==, 0x662c0900);
    g_assert_cmphex(qtest_readl(qts, DRU_PID + 4), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DRU_CAP), ==, 0x59000d0f00ULL);
    /* read-only */
    qtest_writel(qts, DRU_PID, 0);
    qtest_writeq(qts, DRU_CAP, 0);
    g_assert_cmphex(qtest_readl(qts, DRU_PID), ==, 0x662c0900);
    g_assert_cmphex(qtest_readq(qts, DRU_CAP), ==, 0x59000d0f00ULL);
    /* no PRI_MASK0 and no MMU in this DRU: read 0, take no write */
    qtest_writeq(qts, DRU_PRI_MASK0, 0xffffffffffffffffULL);
    g_assert_cmphex(qtest_readq(qts, DRU_PRI_MASK0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MMU_PID), ==, 0);
    qtest_quit(qts);
}

static void test_queues(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* QUEUE_CFG_0..4: R/W fields of the sheet; no queue 5 */
    for (int j = 0; j < 6; j++) {
        g_assert_cmphex(qtest_readq(qts, QCFG(j)), ==, 0);
        qtest_writeq(qts, QCFG(j), 0xffffffffffffffffULL);
    }
    for (int j = 0; j < 5; j++) {
        g_assert_cmphex(qtest_readq(qts, QCFG(j)), ==, 0xffff07f7ULL);
        g_assert_cmphex(qtest_readq(qts, QSTATUS(j)), ==, 0);
    }
    g_assert_cmphex(qtest_readq(qts, QCFG(5)), ==, 0);

    /* a system reset brings TI's reset back */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readq(qts, QCFG(0)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, QCFG(4)), ==, 0);
    qtest_quit(qts);
}

static void test_channels(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* every channel 0-31 has its own configuration (not only entry 0) */
    qtest_writel(qts, CHNRT_CFG(0), CFG_OWNER);
    qtest_writel(qts, CHNRT_CFG(5), CFG_PAUSE_ON_ERR);
    qtest_writel(qts, CHNRT_CFG(31), CFG_PAUSE_ON_ERR | CFG_OWNER);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(0)), ==, CFG_OWNER);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(5)), ==, CFG_PAUSE_ON_ERR);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(31)), ==,
                    CFG_PAUSE_ON_ERR | CFG_OWNER);
    /*
     * bits 19:0 written: CHAN_TYPE_OWNER (19) takes, CHAN_TYPE (18:16,
     * R) and the reserved bits 15:0 take nothing
     */
    qtest_writel(qts, CHNRT_CFG(7), 0x000fffff);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(7)), ==, CFG_OWNER);
    /* sheet 87's CFG has no ATYPE (bit 25 reserved): it takes nothing */
    qtest_writel(qts, CHNRT_CFG(8), CFG_ATYPE | CFG_PAUSE_ON_ERR);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(8)), ==, CFG_PAUSE_ON_ERR);
    /* CHOES0 EVT_NUM (15:0) and CHST_SCHED PRIORITY (2:0) */
    qtest_writel(qts, CHNRT_OES(9), 0xffffffff);
    qtest_writel(qts, CHNRT_SCHED(9), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, CHNRT_OES(9)), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, CHNRT_SCHED(9)), ==, 7);
    /* there is no channel 32 */
    qtest_writel(qts, CHNRT_CFG(32), CFG_OWNER);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(32)), ==, 0);

    /* enabled: the configuration takes no write (TRM 10.4.3.1.2) */
    qtest_writel(qts, CHRT_CTL(5), CTL_EN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(5)), ==, CTL_EN);
    qtest_writel(qts, CHNRT_CFG(5), CFG_OWNER);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(5)), ==, CFG_PAUSE_ON_ERR);
    /* sheet 87's CTL has no FORCED_TEARDOWN (bits 28:0 reserved) */
    qtest_writel(qts, CHRT_CTL(6), CTL_EN | CTL_FTDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(6)), ==, CTL_EN);
    /* a teardown with no TR in flight completes at once: CTL clears */
    qtest_writel(qts, CHRT_CTL(5), CTL_EN | CTL_TDOWN);
    g_assert_cmphex(qtest_readl(qts, CHRT_CTL(5)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(5)), ==, 0);
    qtest_writel(qts, CHNRT_CFG(5), CFG_OWNER);
    g_assert_cmphex(qtest_readl(qts, CHNRT_CFG(5)), ==, CFG_OWNER);

    /* no CHCORE submission sets here: a write is dropped, reads 0 */
    qtest_writel(qts, CHRT_CTL(0), CTL_EN);
    qtest_writeq(qts, CORE(0) + 8, 0x1234);
    qtest_writel(qts, CORE(0), 0x8);
    g_assert_cmphex(qtest_readl(qts, CORE(0)), ==, 0);
    /* nor an atomic set: CURR_TR is read-only (sheet 87 R), empty */
    qtest_writeq(qts, ATOMIC(0), 0x8);
    g_assert_cmphex(qtest_readq(qts, ATOMIC(0)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CHRT_DET(0)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CAUSE(0)), ==, 0);
    g_assert_cmphex(qtest_readq(qts, CAUSE(1)), ==, 0);
    qtest_quit(qts);
}

static void test_events(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* enable, on INTD line 0, the DRU's inputs used below */
    qtest_writel(qts, INTD_ENABLE(3), 1u << 0);         /* ERROR 0: 96 */
    qtest_writel(qts, INTD_ENABLE(4), 1u << 3);         /* COMPLETE 3 */
    qtest_writel(qts, INTD_ENABLE(5), 1u << 31);        /* LOCAL 31 */
    qtest_writel(qts, INTD_ENABLE(6), 1u << 0);         /* PROT_ERR */
    for (int k = 3; k < 7; k++) {
        g_assert_cmphex(qtest_readl(qts, INTD_STATUS(k)), ==, 0);
    }

    qtest_writel(qts, SET_COMP, (1u << 3) | (1u << 4));
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(4)), ==, 1u << 3);
    qtest_writel(qts, SET_ERR, 1u << 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(3)), ==, 1u << 0);
    qtest_writel(qts, SET_LOCAL, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(5)), ==, 1u << 31);
    qtest_writel(qts, SET_SHARED, 1u << 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(6)), ==, 1u << 0);

    /* the SET registers are write-only */
    g_assert_cmphex(qtest_readl(qts, SET_COMP), ==, 0);

    /* cleared, and a 0 written to a SET register raises nothing */
    qtest_writel(qts, INTD_STATUS_CLR(4), 1u << 3);
    qtest_writel(qts, SET_COMP, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS(4)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/dmpac-dru/ident", test_ident);
    qtest_add_func("/j784s4/dmpac-dru/queues", test_queues);
    qtest_add_func("/j784s4/dmpac-dru/channels", test_channels);
    qtest_add_func("/j784s4/dmpac-dru/events", test_events);
    return g_test_run();
}
