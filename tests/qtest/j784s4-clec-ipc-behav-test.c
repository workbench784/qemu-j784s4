/*
 * QTest: the J784S4 CLEC's C7x messaging path (COMPUTE_CLUSTER0_CLEC)
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 9.2.2.1 (the CLEC
 * distributes aggregated events to the C71SS, single-cast and broadcast;
 * SoC out is always level), 9.2.2.2.1 (for each port in the destination
 * bitmap that has a bit set the event is queued to that destination; no
 * bit set drops it and asserts the dropped event; RTMAP don't care for
 * EXT_EVTNUM 128 and up, the DRU and ARM events; pending information in
 * EFR, cleared by firmware), 9.2.2.2.3 (ESR with MRR.ESE 0 is a
 * privilege error); register workbook J784S4_Registers_Public_20250808
 * sheet 58_COMPUTE_CLUSTER0_CLEC (MRR_j fields S 31, ESE 30, IS_LVL 24,
 * RTMAP 21:16, EXT_EVTNUM 15:8, C7X_EVTNUM 5:0; ESR_j, ECR_j, EFR_k,
 * EDR_k), sheets 170 NAVSS0_MAILBOX_0 (MESSAGE_m, IRQ_ENABLE_SET_u);
 * appendix J784S4_Appendix_Public_20250628 sheet 1 (NAVSS0_INTR_0 input
 * 436 = NAVSS0_MAILBOX_0 PEND_INTR_OUT_0) and sheet 2 (NAVSS0_INTR_0
 * out 16 to CLEC SOC_EVENTS_IN_80 and GIC500SS SPI_IN_80; CLEC
 * C7X_COREPAC4..7_EVENT_OUT_OUT_0..5 to C71SS0..3_CORE0
 * MSMC_C7X_EVT_IN_0..5, a 6-bit event number); TRM 9.3.1 (the router's
 * MUXCNTL, INT_ENABLE bit 16).
 *
 * The machine gives C71SS n's event input as the CLEC's GPIO out
 * "c7x-evt" n * 64 + C7X_EVTNUM (one pulse per event); RTMAP bit 2 + n
 * is C71SS n (TI's CSL: the CPU bits are 5:2; which bit is which core is
 * TI-silent: HW-VERIFY in hw/misc/ti-k3-clec.c). Event j's registers sit
 * at MRR_j = 0x78001000 + 0x10000 j (TI U-Boot CLEC_MRR_REG), SoC input
 * n is CLEC event n (HW-VERIFY in hw/arm/ti-j784s4.c).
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
#define M_C7X(x)            ((uint32_t)(x))
#define RTMAP_DISABLE       0x01                /* CSL: send to none */
#define RTMAP_SYS           0x02                /* CSL: to SoC out */
#define RTMAP_C7X(n)        (0x04u << (n))      /* C71SS n */
#define RTMAP_C7X_ALL       0x3c
#define ECR_FLAG            1u

#define N_C7X               4                   /* C71SS0..3 */
#define N_C7X_EVT           64                  /* C7X_EVTNUM 5:0 */
#define C7X_LINE(n, k)      ((n) * N_C7X_EVT + (k))

/* SoC out k: GIC SPI_IN 512 + k, 736 + k - 32 (appendix sheet 2) */
#define GICD_SPISR          (0x01800000ULL + 0xC080)

#define MBOX0               0x31f80000ULL       /* NAVSS0_MAILBOX_0 */
#define MB_MESSAGE(m)       (0x040 + 4 * (m))
#define MB_IRQ_EN_SET(u)    (0x108 + 0x10 * (u))
#define MB_NEWMSG(m)        (1u << (2 * (m)))
#define NAVSS_INTR          0x310e0000ULL       /* NAVSS0_INTR_0 */
#define MUXCNTL(j)          (0x4 + 4 * (j))
#define INT_ENABLE          (1u << 16)
#define NAVSS_IN_MBOX0_U0   436
#define NAVSS_OUT           16
#define CLEC_IN_NAVSS_OUT16 80

static unsigned raises[N_C7X * N_C7X_EVT];

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, CLEC_PATH, "c7x-evt");
    memset(raises, 0, sizeof(raises));
    return qts;
}

/* the C7x lines that pulsed since the last call: exactly @want (or none) */
static void expect_c7x(QTestState *qts, int want_n, int want_k, int times)
{
    for (int n = 0; n < N_C7X; n++) {
        for (int k = 0; k < N_C7X_EVT; k++) {
            unsigned now = qtest_get_irq_raises(qts, C7X_LINE(n, k));
            unsigned d = now - raises[C7X_LINE(n, k)];

            raises[C7X_LINE(n, k)] = now;
            if ((want_n < 0 || n == want_n) && k == want_k) {
                g_assert_cmpuint(d, ==, times);
            } else {
                g_assert_cmpuint(d, ==, 0);
            }
            /* an event, not a level: the line is low again */
            g_assert_false(qtest_get_irq(qts, C7X_LINE(n, k)));
        }
    }
}

static bool flag(QTestState *qts, uint64_t base, unsigned j)
{
    return (qtest_readl(qts, base + 4 * (j / 32)) >> (j % 32)) & 1;
}

static bool soc_out(QTestState *qts, unsigned k)
{
    unsigned id = k < 32 ? 512 + k : 736 + k - 32;

    return (qtest_readl(qts, GICD_SPISR + 4 * (id / 32)) >> (id % 32)) & 1;
}

/*
 * 9.2.2.2.1 single-cast: an event whose bitmap has one C7x bit goes to
 * that core only, with its C7X_EVTNUM; the CLEC keeps it pending in EFR
 * until firmware clears it with ECR; each send is one event.
 */
static void test_single_cast(void)
{
    QTestState *qts = start();
    static const unsigned evtnum[] = { 0, 21, 63 };

    for (int n = 0; n < N_C7X; n++) {
        for (unsigned i = 0; i < ARRAY_SIZE(evtnum); i++) {
            unsigned j = 300 + 4 * n + i, k = evtnum[i];

            qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_C7X(n)) |
                         M_C7X(k));
            expect_c7x(qts, 0, 0, 0);
            qtest_writel(qts, ESR(j), 0);
            expect_c7x(qts, n, k, 1);
            g_assert_true(flag(qts, EFR(0), j));
            g_assert_false(flag(qts, EDR(0), j));
            g_assert_false(soc_out(qts, 0));
            qtest_writel(qts, ECR(j), ECR_FLAG);
            g_assert_false(flag(qts, EFR(0), j));
            expect_c7x(qts, 0, 0, 0);
            /* sent again: one more event */
            qtest_writel(qts, ESR(j), 0);
            expect_c7x(qts, n, k, 1);
            qtest_writel(qts, ECR(j), ECR_FLAG);
        }
    }
    qtest_quit(qts);
}

/*
 * 9.2.2.1 / 9.2.2.2.1 broadcast: all four C7x bits send the event to
 * every core at once; with RTMAP_SYS too it also raises its SoC out
 * (EXT_EVTNUM 3: SPI_IN 515), held until ECR (SoC out is level).
 */
static void test_broadcast(void)
{
    QTestState *qts = start();
    unsigned j = 400;

    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_C7X_ALL) | M_C7X(9));
    qtest_writel(qts, ESR(j), 0);
    expect_c7x(qts, -1, 9, 1);
    g_assert_true(flag(qts, EFR(0), j));
    qtest_writel(qts, ECR(j), ECR_FLAG);

    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_C7X_ALL | RTMAP_SYS) |
                 M_EXT(3) | M_C7X(45));
    g_assert_false(soc_out(qts, 3));
    qtest_writel(qts, ESR(j), 0);
    expect_c7x(qts, -1, 45, 1);
    g_assert_true(soc_out(qts, 3));
    qtest_writel(qts, ECR(j), ECR_FLAG);
    g_assert_false(soc_out(qts, 3));
    expect_c7x(qts, 0, 0, 0);

    /* two cores of four: C71SS1 and C71SS3 */
    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_C7X(1) | RTMAP_C7X(3)) |
                 M_C7X(5));
    qtest_writel(qts, ESR(j), 0);
    for (int n = 0; n < N_C7X; n++) {
        unsigned now = qtest_get_irq_raises(qts, C7X_LINE(n, 5));

        g_assert_cmpuint(now - raises[C7X_LINE(n, 5)], ==,
                         n == 1 || n == 3);
        raises[C7X_LINE(n, 5)] = now;
    }
    expect_c7x(qts, 0, 0, 0);
    qtest_quit(qts);
}

/*
 * Nothing reaches a C7x: RTMAP 1 (CSL DISABLE, the reset value) sends
 * to none; RTMAP 0 drops the event (its EDR flag, 9.2.2.2.1); with
 * EXT_EVTNUM 128 and up RTMAP is "don't care" (DRU / ARM events,
 * 9.2.2.2.1 note); ESR with ESE 0 sends nothing (9.2.2.2.3).
 */
static void test_not_sent(void)
{
    QTestState *qts = start();
    unsigned j = 500;

    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_DISABLE) | M_C7X(7));
    qtest_writel(qts, ESR(j), 0);
    expect_c7x(qts, 0, 0, 0);
    qtest_writel(qts, ECR(j), ECR_FLAG);

    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(0) | M_C7X(7));
    qtest_writel(qts, ESR(j), 0);
    expect_c7x(qts, 0, 0, 0);
    g_assert_true(flag(qts, EDR(0), j));
    g_assert_false(flag(qts, EFR(0), j));
    qtest_writel(qts, ECR(j), ECR_FLAG);
    g_assert_false(flag(qts, EDR(0), j));

    qtest_writel(qts, MRR(j), M_ESE | M_RTMAP(RTMAP_C7X_ALL) | M_EXT(192) |
                 M_C7X(7));
    qtest_writel(qts, ESR(j), 0);
    expect_c7x(qts, 0, 0, 0);
    qtest_writel(qts, ECR(j), ECR_FLAG);

    qtest_writel(qts, MRR(j), M_RTMAP(RTMAP_C7X_ALL) | M_C7X(7));
    qtest_writel(qts, ESR(j), 0);
    expect_c7x(qts, 0, 0, 0);
    g_assert_false(flag(qts, EFR(0), j));
    qtest_quit(qts);
}

/*
 * The C7x messaging path end to end: a message to NAVSS0_MAILBOX_0 with
 * NEWMSG enabled for user 0 raises PEND_INTR_OUT_0 (NAVSS0_INTR_0 input
 * 436); MUXCNTL_16 takes it to out 16, CLEC SOC_EVENTS_IN_80; MRR_80
 * (a level input) sends it to C71SS2 as C7X_EVTNUM 17. Each message after
 * the C7x has read the last one and cleared the CLEC flag (ECR_80) is one
 * more event; while the flag is pending the SoC copy is not routed to
 * the SoC (RTMAP has no SYS bit).
 */
static void test_mailbox_to_c7x(void)
{
    QTestState *qts = start();
    unsigned j = CLEC_IN_NAVSS_OUT16;

    qtest_writel(qts, MRR(j), M_IS_LVL | M_RTMAP(RTMAP_C7X(2)) | M_C7X(17));
    qtest_writel(qts, NAVSS_INTR + MUXCNTL(NAVSS_OUT),
                 INT_ENABLE | NAVSS_IN_MBOX0_U0);
    qtest_writel(qts, MBOX0 + MB_IRQ_EN_SET(0), MB_NEWMSG(0));
    expect_c7x(qts, 0, 0, 0);

    qtest_writel(qts, MBOX0 + MB_MESSAGE(0), 0x1234);
    expect_c7x(qts, 2, 17, 1);
    g_assert_true(flag(qts, EFR(0), j));
    for (unsigned k = 0; k < 64; k++) {
        g_assert_false(soc_out(qts, k));
    }

    /* the C7x reads its message and clears the CLEC flag */
    g_assert_cmphex(qtest_readl(qts, MBOX0 + MB_MESSAGE(0)), ==, 0x1234);
    qtest_writel(qts, ECR(j), ECR_FLAG);
    g_assert_false(flag(qts, EFR(0), j));
    expect_c7x(qts, 0, 0, 0);

    qtest_writel(qts, MBOX0 + MB_MESSAGE(0), 0x5678);
    expect_c7x(qts, 2, 17, 1);
    g_assert_cmphex(qtest_readl(qts, MBOX0 + MB_MESSAGE(0)), ==, 0x5678);
    qtest_writel(qts, ECR(j), ECR_FLAG);

    /* rerouted to C71SS0 event 2: the next message goes there */
    qtest_writel(qts, MRR(j), M_IS_LVL | M_RTMAP(RTMAP_C7X(0)) | M_C7X(2));
    qtest_writel(qts, MBOX0 + MB_MESSAGE(0), 0x9abc);
    expect_c7x(qts, 0, 2, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-clec-ipc-behav/c7x/single-cast",
                   test_single_cast);
    qtest_add_func("/j784s4-clec-ipc-behav/c7x/broadcast", test_broadcast);
    qtest_add_func("/j784s4-clec-ipc-behav/c7x/not-sent", test_not_sent);
    qtest_add_func("/j784s4-clec-ipc-behav/c7x/mailbox",
                   test_mailbox_to_c7x);
    return g_test_run();
}
