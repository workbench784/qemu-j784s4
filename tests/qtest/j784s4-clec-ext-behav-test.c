/*
 * QTest: the J784S4 CLEC's DRU and A72 event destinations
 * (COMPUTE_CLUSTER0_CLEC, EXT_EVTNUM 128 and up)
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 9.2.2.1 (the CLEC
 * distributes aggregated events to the C71SS, the A72s, the DRUs and the
 * SoC), 9.2.2.2.1 (each incoming event mapped to any outgoing event
 * number; no bitmap bit set drops it; note: events mapped to the DRU and
 * ARM look at the event number only, RTMAP is don't care for EXT_EVNUM
 * 128 or higher; pending information in EFR, cleared by firmware);
 * register workbook J784S4_Registers_Public_20250808 sheet
 * 58_COMPUTE_CLUSTER0_CLEC (MRR_j fields ESE 30, RTMAP 21:16, EXT_EVTNUM
 * 15:8; ESR_j, ECR_j, EFR_k, EDR_k). TI U-Boot's R5 SPL routes slots
 * 512/513 (the A72 clusters' EVENTO) with EXT_EVTNUM 192/193.
 *
 * The CLEC gives the DRU/A72 event EXT_EVTNUM as one pulse of its GPIO
 * out "dru-arm-evt" EXT_EVTNUM - 128 (which number is which receiver is
 * TI-silent: HW-VERIFY in hw/misc/ti-k3-clec.c). Event j's registers sit
 * at MRR_j = 0x78001000 + 0x10000 j; SoC out k comes back as CLEC
 * event 512 + k (HW-VERIFYs in hw/misc/ti-k3-clec.c, hw/arm/ti-j784s4.c).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm"
#define CLEC_PATH           "/machine/soc/clec"

#define CLEC                0x78000000ULL       /* Table 2-1 */
#define EFR(w)              (CLEC + 0xA000 + 4 * (w))
#define EDR(w)              (CLEC + 0xB000 + 4 * (w))
#define MRR(j)              (CLEC + 0x10000ULL * (j) + 0x1000)
#define ESR(j)              (CLEC + 0x10000ULL * (j) + 0x3000)
#define ECR(j)              (CLEC + 0x10000ULL * (j) + 0x4000)
#define M_ESE               (1u << 30)
#define M_IS_LVL            (1u << 24)
#define M_RTMAP(x)          ((uint32_t)(x) << 16)
#define M_EXT(x)            ((uint32_t)(x) << 8)
#define RTMAP_DISABLE       0x01                /* CSL: send to none */
#define RTMAP_SYS           0x02                /* CSL: to SoC out */
#define RTMAP_C7X_ALL       0x3c
#define ECR_FLAG            1u

#define EXT_BASE            128
#define N_EXT               128                 /* EXT_EVTNUM 128-255 */

static unsigned raises[N_EXT];

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, CLEC_PATH, "dru-arm-evt");
    memset(raises, 0, sizeof(raises));
    return qts;
}

/* the lines that pulsed since the last call: line @ext only, @times */
static void expect_ext(QTestState *qts, int ext, unsigned times)
{
    for (int k = 0; k < N_EXT; k++) {
        unsigned now = qtest_get_irq_raises(qts, k);
        unsigned d = now - raises[k];

        raises[k] = now;
        g_assert_cmpuint(d, ==, k + EXT_BASE == ext ? times : 0);
        /* an event, not a level: the line is low again */
        g_assert_false(qtest_get_irq(qts, k));
    }
}

static bool flag(QTestState *qts, uint64_t base, unsigned j)
{
    return (qtest_readl(qts, base + 4 * (j / 32)) >> (j % 32)) & 1;
}

/*
 * 9.2.2.2.1 note: an event with EXT_EVTNUM 128 or more goes to its DRU /
 * ARM event whatever RTMAP holds: none, DISABLE, SYS, the C7x bits; with
 * RTMAP 0 it is not dropped (no EDR flag) but pending in EFR.
 */
static void test_rtmap_dont_care(void)
{
    static const uint32_t rtmaps[] = {
        0, RTMAP_DISABLE, RTMAP_SYS, RTMAP_C7X_ALL, 0x3f,
    };
    QTestState *qts = start();
    unsigned j = 300;

    for (size_t i = 0; i < ARRAY_SIZE(rtmaps); i++) {
        unsigned ext = 128 + 31 * i;

        qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(rtmaps[i]) | M_EXT(ext));
        qtest_writel(qts, ESR(j), 0);
        expect_ext(qts, ext, 1);
        g_assert_true(flag(qts, EFR(0), j));
        g_assert_false(flag(qts, EDR(0), j));
        qtest_writel(qts, ECR(j), ECR_FLAG);
        g_assert_false(flag(qts, EFR(0), j));
    }
    qtest_quit(qts);
}

/*
 * 9.2.2.2.1: each incoming event maps to any outgoing number: the ends
 * of the range, 128 and 255, each reach their own event only; below 128
 * no DRU / ARM event is sent.
 */
static void test_range(void)
{
    QTestState *qts = start();
    unsigned j = 1000;

    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(127));
    qtest_writel(qts, ESR(j), 0);
    expect_ext(qts, -1, 0);
    qtest_writel(qts, ECR(j), ECR_FLAG);

    qtest_writel(qts, MRR(j), M_ESE | M_EXT(128));
    qtest_writel(qts, ESR(j), 0);
    expect_ext(qts, 128, 1);
    qtest_writel(qts, ECR(j), ECR_FLAG);

    qtest_writel(qts, MRR(j), M_ESE | M_EXT(255));
    qtest_writel(qts, ESR(j), 0);
    expect_ext(qts, 255, 1);
    qtest_writel(qts, ECR(j), ECR_FLAG);

    /* the MRR without ESE: an ESR write is refused, nothing is sent */
    qtest_writel(qts, MRR(j), M_EXT(255));
    qtest_writel(qts, ESR(j), 0);
    expect_ext(qts, -1, 0);
    qtest_quit(qts);
}

/*
 * Every event is one more DRU / ARM event, also while the first is still
 * pending in EFR (each ESR write is a new event, 9.2.2.1).
 */
static void test_each_event(void)
{
    QTestState *qts = start();
    unsigned j = 7;

    qtest_writel(qts, MRR(j), M_ESE | M_EXT(200));
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, ESR(j), 0);
    }
    expect_ext(qts, 200, 3);
    g_assert_true(flag(qts, EFR(0), j));
    qtest_quit(qts);
}

/*
 * An input event (not an ESR write): U-Boot's slot 512 with EXT_EVTNUM
 * 192. SoC out 0 is CLEC event 512's input, so an event routed to SoC
 * out 0 is the rising edge that sends 512's DRU / ARM event once.
 */
static void test_input_slot(void)
{
    QTestState *qts = start();
    unsigned j = 5;

    qtest_writel(qts, MRR(512), M_IS_LVL | M_EXT(192));
    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(0));
    expect_ext(qts, -1, 0);
    qtest_writel(qts, ESR(j), 0);
    expect_ext(qts, 192, 1);
    g_assert_true(flag(qts, EFR(0), 512));
    g_assert_false(flag(qts, EDR(0), 512));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-clec-ext-behav/ext/rtmap-dont-care",
                   test_rtmap_dont_care);
    qtest_add_func("/j784s4-clec-ext-behav/ext/range", test_range);
    qtest_add_func("/j784s4-clec-ext-behav/ext/each-event", test_each_event);
    qtest_add_func("/j784s4-clec-ext-behav/ext/input-slot", test_input_slot);
    return g_test_run();
}
