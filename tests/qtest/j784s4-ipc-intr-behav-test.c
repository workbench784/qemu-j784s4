/*
 * QTests: behaviours of the J784S4 mailboxes, spinlock and interrupt
 * routers as TI's documents state them (j784s4-evm)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TRM
 * SPRUJ52E 7.1 (Mailbox: Table 7-1, 7.1.1.1, 7.1.3, the programming guide
 * 7.1.4 with Tables 7-6 to 7-12), 7.2 (Spinlock: 7.2.2, Tables 7-13 to
 * 7-15), 9.1 and 9.3.1 (interrupt router instances, MUXCNTL programming
 * sequence); register workbook J784S4_Registers_Public_20250808 sheets
 * NAVSS0_MAILBOX_0-11, NAVSS0_MAILBOX1_0-11 (ALIAS64K and VIRT_ALIAS
 * views), NAVSS0_SPINLOCK_0, NAVSS0_INTR_0, NAVSS0_UDMASS_INTA_0; appendix
 * J784S4_Appendix_Public_20250628 sheet 1 (the mailbox users' lines:
 * NAVSS0_INTR_0 input 436 - 4c + u / 484 - 4c + u, main INTA LEVI 52 + 4c
 * + u / 4 + 4c + u). Everything is seen through MMIO and the GIC's or a
 * device's own lines; no model state is read.
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm"

/* Mailboxes (TRM 7.1, workbook sheets NAVSS0_MAILBOX_k / MAILBOX1_k) */
#define MBOX(m, k)          ((m) ? 0x31f90000ULL + (k) * 0x1000 : \
                                   0x31f80000ULL + (k) * 0x1000)
#define MBOX_A64K(m, k)     ((m) ? 0x4a1f900000ULL + (k) * 0x10000ULL : \
                                   0x4a1f800000ULL + (k) * 0x10000ULL)
#define MBOX_VIRT(m, n, k)  (((m) ? 0x4b01f90000ULL : 0x4b01f80000ULL) + \
                             0x10000000ULL * (n) + (k) * 0x1000)
#define MB_REVISION         0x000
#define MB_SYSCONFIG        0x010
#define MB_MESSAGE(q)       (0x040 + 4 * (q))
#define MB_FIFO_STATUS(q)   (0x080 + 4 * (q))
#define MB_MSG_STATUS(q)    (0x0c0 + 4 * (q))
#define MB_IRQ_RAW(u)       (0x100 + 0x10 * (u))
#define MB_IRQ_CLR(u)       (0x104 + 0x10 * (u))
#define MB_IRQ_EN_SET(u)    (0x108 + 0x10 * (u))
#define MB_IRQ_EN_CLR(u)    (0x10c + 0x10 * (u))
#define MB_IRQ_EOI          0x140
#define MB_NEWMSG(q)        (1u << (2 * (q)))
#define MB_NOTFULL(q)       (1u << (2 * (q) + 1))
#define MB_REV_VAL          0x66fca100u
#define MB_DEPTH            4

/* Spinlock (TRM 7.2, workbook sheet NAVSS0_SPINLOCK_0) */
#define HS                  0x30e00000ULL
#define HS_REVISION         0x000
#define HS_SYSCONFIG        0x010
#define HS_SYSTATUS         0x014
#define HS_LOCK(y)          (0x800 + 4 * (y))
#define HS_NUM_LOCKS_8      0x08000000u

/* Interrupt routers (TRM 9.3.1): PID at 0, MUXCNTL_j at 4 + 4j */
#define NAVSS_INTR          0x310e0000ULL
#define MUXCNTL(j)          (0x4 + 4 * (j))
#define INT_ENABLE          (1u << 16)
#define GIC_PATH            "/machine/soc/gic"
/* NAVSS0_INTR_0 output j (0-63) is GIC INTID 64 + j: qtest GIC input 32 + j */
#define NAVSS_OUT_SPI(j)    (64 + (j) - 32)

/* Main INTA (workbook sheet NAVSS0_UDMASS_INTA_0) */
#define INTA_L2G(n)         (0x31100000ULL + 0x20ULL * (n))   /* LEVI_MAP_n */
#define INTA_IMAP(e)        (0x30940000ULL + 8ULL * (e))
#define INTA_STATUS(v)      (0x33d00000ULL + 0x1000ULL * (v) + 0x10)
#define L2G_MODE_EDGE       (1u << 31)

/* WKUP CTRL_MMR: SW_MAIN_WARMRST (TRM 5.3, as j784s4-mainrst-test) */
#define MAIN_WARM_RST       0x43018174ULL

static const char *mbox_path(int m, int k)
{
    static char buf[48];

    snprintf(buf, sizeof(buf), "/machine/soc/mailbox%d[%d]", m, k);
    return buf;
}

/*
 * two modules of 12 clusters at
 * 0x31F80000 / 0x31F90000 + 0x1000 c, each with 16 queues of 4 32-bit
 * messages, every cluster a separate instance, each also seen at its
 * ALIAS64K view and its VIRT_ALIAS_n views (n 0-15) with the same
 * registers. Queues 4-15 are used on every cluster (queues 1 and 3 of
 * clusters 4 and 5 belong to the C7x stand-ins).
 */
static void test_mbox_layout(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t words[MB_DEPTH] = {
        0xffffffffu, 0x80000001u, 0x00000000u, 0x7ffffffeu
    };

    for (int m = 0; m < 2; m++) {
        for (int k = 0; k < 12; k++) {
            uint64_t b = MBOX(m, k);
            const int q = 4 + k;
            const int views[3] = { 0, k, 15 };
            uint32_t w = 0xa5000000u | (m << 8) | k;

            g_assert_cmphex(qtest_readl(qts, b + MB_REVISION), ==,
                            MB_REV_VAL);
            g_assert_cmphex(qtest_readl(qts, MBOX_A64K(m, k) + MB_REVISION),
                            ==, MB_REV_VAL);
            qtest_writel(qts, b + MB_MESSAGE(q), w);
            g_assert_cmpuint(qtest_readl(qts, MBOX_A64K(m, k) +
                                         MB_MSG_STATUS(q)), ==, 1);
            for (int i = 0; i < 3; i++) {
                uint64_t v = MBOX_VIRT(m, views[i], k);

                g_assert_cmphex(qtest_readl(qts, v + MB_REVISION), ==,
                                MB_REV_VAL);
                g_assert_cmpuint(qtest_readl(qts, v + MB_MSG_STATUS(q)), ==,
                                 1);
            }
            /* no other cluster, of either module, sees it */
            g_assert_cmpuint(qtest_readl(qts, MBOX(m, (k + 1) % 12) +
                                         MB_MSG_STATUS(q)), ==, 0);
            g_assert_cmpuint(qtest_readl(qts, MBOX(!m, k) +
                                         MB_MSG_STATUS(q)), ==, 0);
            /* taken through a virtual view: gone from the main one */
            g_assert_cmphex(qtest_readl(qts, MBOX_VIRT(m, 15, k) +
                                        MB_MESSAGE(q)), ==, w);
            g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(q)), ==, 0);
        }
    }

    /* 16 queues x 4 messages, 32-bit words intact, a fifth word dropped */
    for (int m = 0; m < 2; m++) {
        uint64_t b = MBOX(m, m ? 2 : 7);

        for (int q = 0; q < 16; q++) {
            for (int i = 0; i < MB_DEPTH; i++) {
                g_assert_cmpuint(qtest_readl(qts, b + MB_FIFO_STATUS(q)), ==,
                                 0);
                qtest_writel(qts, b + MB_MESSAGE(q), words[i] ^ q);
            }
            g_assert_cmpuint(qtest_readl(qts, b + MB_FIFO_STATUS(q)), ==, 1);
            qtest_writel(qts, b + MB_MESSAGE(q), 0x12345678);
            g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(q)), ==,
                             MB_DEPTH);
        }
        for (int u = 0; u < 4; u++) {
            /* every queue holds a message and none has room */
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(u)), ==,
                            0x55555555u);
        }
        for (int q = 0; q < 16; q++) {
            for (int i = 0; i < MB_DEPTH; i++) {
                g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(q)), ==,
                                words[i] ^ q);
            }
            g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(q)), ==, 0);
        }
        for (int u = 0; u < 4; u++) {
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(u)), ==,
                            0xaaaaaaaau);
        }
    }
    qtest_quit(qts);
}

/*
 * one interrupt line per user per
 * cluster, high while an enabled event is pending, to NAVSS0_INTR_0 input
 * 436 - 4c + u (MAILBOX0) or 484 - 4c + u (MAILBOX1) and to the main
 * INTA's LEVI 52 + 4c + u or 4 + 4c + u (appendix sheet 1). All 96 lines:
 * router outputs 16-19 (GIC INTID 80-83) take the cluster's four lines by
 * MUXCNTL; LEVI n goes through L2G (LEVI_MAP_n, rising edge) to global
 * event 200 + n, IMAP'd to VINT 20 (MAILBOX1) or 21 (MAILBOX0) bit
 * n - 4 / n - 52.
 */
static void test_mbox_user_lines(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const int q = 8;
    uint64_t seen[2] = { 0, 0 };    /* VINT 21 (MAILBOX0), 20 (MAILBOX1) */

    qtest_irq_intercept_in(qts, GIC_PATH);
    for (int n = 4; n < 100; n++) {
        int v = n < 52 ? 20 : 21;

        qtest_writeq(qts, INTA_IMAP(200 + n),
                     ((uint64_t)v << 8) | (n - (n < 52 ? 4 : 52)));
        qtest_writeq(qts, INTA_L2G(n), L2G_MODE_EDGE | (200 + n));
    }

    for (int m = 0; m < 2; m++) {
        for (int k = 0; k < 12; k++) {
            uint64_t b = MBOX(m, k);
            int in0 = m ? 484 - 4 * k : 436 - 4 * k;
            int levi0 = m ? 4 + 4 * k : 52 + 4 * k;
            int vint = m ? 20 : 21;

            for (int u = 0; u < 4; u++) {
                qtest_writel(qts, NAVSS_INTR + MUXCNTL(16 + u),
                             INT_ENABLE | (in0 + u));
                g_assert_false(qtest_get_irq(qts, NAVSS_OUT_SPI(16 + u)));
            }
            for (int u0 = 0; u0 < 4; u0++) {
                qtest_writel(qts, b + MB_IRQ_EN_SET(u0), MB_NEWMSG(q));
                qtest_writel(qts, b + MB_MESSAGE(q), 0x100 * m + k);
                for (int u = 0; u < 4; u++) {
                    g_assert_cmpint(qtest_get_irq(qts, NAVSS_OUT_SPI(16 + u)),
                                    ==, u == u0);
                }
                seen[m] |= 1ULL << (levi0 + u0 - (m ? 4 : 52));
                g_assert_cmphex(qtest_readq(qts, INTA_STATUS(vint)), ==,
                                seen[m]);
                /* the message read: the line falls */
                qtest_readl(qts, b + MB_MESSAGE(q));
                g_assert_false(qtest_get_irq(qts, NAVSS_OUT_SPI(16 + u0)));
                qtest_writel(qts, b + MB_IRQ_EN_CLR(u0), MB_NEWMSG(q));
            }
        }
    }
    g_assert_cmphex(seen[0], ==, (1ULL << 48) - 1);
    g_assert_cmphex(seen[1], ==, (1ULL << 48) - 1);
    qtest_quit(qts);
}

/*
 * any
 * queue y can be bound to any user j: bit 2y (new message) and 2y + 1
 * (not full) of user j's IRQ registers (0x100 + 0x10 j); RAW shows the
 * events for every user, enabled or not; STATUS_CLR only the enabled
 * ones; ENABLE_SET/CLR read the enables, write 1 sets/clears, write 0
 * does nothing; only user j's line rises. On MAILBOX1 cluster 6.
 */
static void test_mbox_any_queue_any_user(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX(1, 6);
    uint64_t raises;

    qtest_irq_intercept_out_named(qts, mbox_path(1, 6), "sysbus-irq");
    for (int y = 0; y < 16; y++) {
        for (int j = 0; j < 4; j++) {
            int s = (j + 1) % 4;            /* a sender user */

            qtest_writel(qts, b + MB_IRQ_EN_SET(j), MB_NEWMSG(y));
            qtest_writel(qts, b + MB_IRQ_EN_SET(j), 0);     /* no effect */
            qtest_writel(qts, b + MB_IRQ_EN_CLR(j), 0);     /* no effect */
            for (int u = 0; u < 4; u++) {
                uint32_t en = u == j ? MB_NEWMSG(y) : 0;

                g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_SET(u)), ==,
                                en);
                g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_CLR(u)), ==,
                                en);
                g_assert_false(qtest_get_irq(qts, u));
            }
            qtest_writel(qts, b + MB_MESSAGE(y), 0xc0de0000u | (y << 4) | j);
            for (int u = 0; u < 4; u++) {
                g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(u)) &
                                (MB_NEWMSG(y) | MB_NOTFULL(y)), ==,
                                MB_NEWMSG(y) | MB_NOTFULL(y));
                g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(u)), ==,
                                u == j ? MB_NEWMSG(y) : 0);
                g_assert_cmpint(qtest_get_irq(qts, u), ==, u == j);
            }
            /* masked: reported in RAW only */
            qtest_writel(qts, b + MB_IRQ_EN_CLR(j), MB_NEWMSG(y));
            g_assert_false(qtest_get_irq(qts, j));
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(j)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(j)) &
                            MB_NEWMSG(y), ==, MB_NEWMSG(y));
            g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==,
                            0xc0de0000u | (y << 4) | j);
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(j)) &
                            MB_NEWMSG(y), ==, 0);

            /* the same queue's not-full event on another user */
            qtest_writel(qts, b + MB_IRQ_EN_SET(s), MB_NOTFULL(y));
            g_assert_true(qtest_get_irq(qts, s));
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(s)), ==,
                            MB_NOTFULL(y));
            for (int i = 0; i < MB_DEPTH; i++) {
                qtest_writel(qts, b + MB_MESSAGE(y), i);
            }
            g_assert_false(qtest_get_irq(qts, s));
            g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(s)) &
                            MB_NOTFULL(y), ==, 0);
            qtest_readl(qts, b + MB_MESSAGE(y));
            g_assert_true(qtest_get_irq(qts, s));
            while (qtest_readl(qts, b + MB_MSG_STATUS(y))) {
                qtest_readl(qts, b + MB_MESSAGE(y));
            }
            /* an empty queue reads 0 */
            g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==, 0);
            qtest_writel(qts, b + MB_IRQ_EN_CLR(s), MB_NOTFULL(y));
            g_assert_false(qtest_get_irq(qts, s));
        }
    }

    /*
     * SYSCONFIG.SOFT_RESET of this cluster empties its
     * queues, clears its enables and lines, reads 0; cluster 7 keeps its
     * message. Before it, IRQ_EOI (workbook EOI0-3, write-only).
     */
    qtest_writel(qts, MBOX(1, 7) + MB_MESSAGE(5), 0x77);
    for (int y = 0; y < 16; y++) {
        qtest_writel(qts, b + MB_MESSAGE(y), y);
    }
    qtest_writel(qts, b + MB_IRQ_EN_SET(2), MB_NEWMSG(9));
    g_assert_true(qtest_get_irq(qts, 2));
    /* IRQ_EOI bit 2 with user 2's line high: a new edge */
    raises = qtest_get_irq_raises(qts, 2);
    qtest_writel(qts, b + MB_IRQ_EOI, 1u << 2);
    g_assert_true(qtest_get_irq(qts, 2));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, raises + 1);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EOI), ==, 0);
    qtest_writel(qts, b + MB_SYSCONFIG, 1);
    g_assert_cmphex(qtest_readl(qts, b + MB_SYSCONFIG), ==, 0);
    g_assert_false(qtest_get_irq(qts, 2));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_SET(2)), ==, 0);
    for (int y = 0; y < 16; y++) {
        g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(y)), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(0)), ==, 0xaaaaaaaau);
    g_assert_cmpuint(qtest_readl(qts, MBOX(1, 7) + MB_MSG_STATUS(5)), ==, 1);
    qtest_quit(qts);
}

/*
 * The programming guide, TRM 7.1.4, as a sender (user 0) and a receiver (user
 * 1) use queue 2
 * of MAILBOX0 cluster 9: Table 7-6 global init, Table 7-7 polling send,
 * Table 7-8 interrupt send, Table 7-9 polling receive, Tables 7-10/7-12
 * interrupt receive, Table 7-11 sending-mode service; the not-full event
 * keeps firing while the queue has room (7.1.3.5.1); an acknowledge while
 * the condition holds fires again (7.1.3.4 caution).
 */
static void test_mbox_program_guide(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX(0, 9);
    const int y = 2, tx = 0, rx = 1;
    int sent = 0, got = 0, polls = 0;

    qtest_irq_intercept_out_named(qts, mbox_path(0, 9), "sysbus-irq");

    /* state to be cleared: messages and enables */
    qtest_writel(qts, b + MB_MESSAGE(0), 1);
    qtest_writel(qts, b + MB_MESSAGE(15), 2);
    qtest_writel(qts, b + MB_IRQ_EN_SET(3), MB_NEWMSG(15));
    g_assert_true(qtest_get_irq(qts, 3));
    qtest_writel(qts, b + MB_SYSCONFIG, 0);       /* 0: no effect */
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(15)), ==, 1);

    /* Table 7-6: SOFT_RESET = 1, wait for it to read 0 */
    qtest_writel(qts, b + MB_SYSCONFIG, 1);
    while (qtest_readl(qts, b + MB_SYSCONFIG) & 1) {
        g_assert_cmpint(++polls, <, 100);
    }
    for (int q = 0; q < 16; q++) {
        g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(q)), ==, 0);
    }
    for (int u = 0; u < 4; u++) {
        g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(u)), ==, 0xaaaaaaaau);
        g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_SET(u)), ==, 0);
        g_assert_false(qtest_get_irq(qts, u));
    }

    /* Table 7-7: send while FIFO_STATUS.FULL is 0 */
    while (!(qtest_readl(qts, b + MB_FIFO_STATUS(y)) & 1)) {
        qtest_writel(qts, b + MB_MESSAGE(y), 0x1000 + sent++);
        g_assert_cmpint(sent, <=, MB_DEPTH);
    }
    g_assert_cmpint(sent, ==, MB_DEPTH);

    /* Table 7-8: full, so the sender enables its not-full event, 1 + 2y */
    qtest_writel(qts, b + MB_IRQ_EN_SET(tx), MB_NOTFULL(y));
    g_assert_false(qtest_get_irq(qts, tx));

    /* Table 7-9: the receiver polls NUM_MESSAGES and reads one */
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(y)) & 7, ==, 4);
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==, 0x1000 + got++);
    g_assert_true(qtest_get_irq(qts, tx));       /* room: not-full fires */
    g_assert_cmpuint(qtest_get_irq_raises(qts, tx), ==, 1);

    /* Table 7-11: status bit set, write the message, acknowledge */
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(tx)), ==, MB_NOTFULL(y));
    qtest_writel(qts, b + MB_MESSAGE(y), 0x1000 + sent++);
    qtest_writel(qts, b + MB_IRQ_CLR(tx), MB_NOTFULL(y));
    g_assert_false(qtest_get_irq(qts, tx));      /* full again */
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(tx)), ==, 0);

    /* 7.1.3.5.1: with room left the not-full event keeps firing */
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==, 0x1000 + got++);
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==, 0x1000 + got++);
    g_assert_true(qtest_get_irq(qts, tx));
    g_assert_cmpuint(qtest_get_irq_raises(qts, tx), ==, 2);
    qtest_writel(qts, b + MB_IRQ_CLR(tx), MB_NOTFULL(y));
    g_assert_true(qtest_get_irq(qts, tx));
    g_assert_cmpuint(qtest_get_irq_raises(qts, tx), ==, 3);   /* again */
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(tx)), ==, MB_NOTFULL(y));
    qtest_writel(qts, b + MB_IRQ_EN_CLR(tx), MB_NOTFULL(y));
    g_assert_false(qtest_get_irq(qts, tx));

    /* Table 7-10: the receiver enables its new-message event, 2y */
    qtest_writel(qts, b + MB_IRQ_EN_SET(rx), MB_NEWMSG(y));
    g_assert_true(qtest_get_irq(qts, rx));
    g_assert_cmpuint(qtest_get_irq_raises(qts, rx), ==, 1);
    /* Table 7-12: status set; an early acknowledge fires again */
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(rx)), ==, MB_NEWMSG(y));
    qtest_writel(qts, b + MB_IRQ_CLR(rx), MB_NEWMSG(y));
    g_assert_true(qtest_get_irq(qts, rx));
    g_assert_cmpuint(qtest_get_irq_raises(qts, rx), ==, 2);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(rx)), ==, MB_NEWMSG(y));
    /* read while NUM_MESSAGES != 0, then acknowledge */
    while (qtest_readl(qts, b + MB_MSG_STATUS(y)) & 7) {
        g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==,
                        0x1000 + got++);
    }
    g_assert_cmpint(got, ==, sent);
    qtest_writel(qts, b + MB_IRQ_CLR(rx), MB_NEWMSG(y));
    g_assert_false(qtest_get_irq(qts, rx));
    g_assert_cmpuint(qtest_get_irq_raises(qts, rx), ==, 2);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(rx)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(y)), ==, 0);
    /* the next message raises the receiver's line again */
    qtest_writel(qts, b + MB_MESSAGE(y), 0x2000);
    g_assert_true(qtest_get_irq(qts, rx));
    g_assert_cmpuint(qtest_get_irq_raises(qts, rx), ==, 3);
    qtest_quit(qts);
}

/*
 * (workbook IRQ_STATUS_CLR_j: "if the hardware still
 * has pending, enabled events, the interrupt will fire again in two
 * cycles"): an acknowledge of a still-pending enabled event is a new
 * interrupt: a new rising edge on user 1's line of MAILBOX0 cluster 9 and
 * MAILBOX1 cluster 10 (qtest counts the raises of the intercepted line; the
 * intercept disconnects the line's consumer, so the INTA's edge count is
 * not read here). An enabled event of the same user that the write does
 * not acknowledge keeps the line high: no new interrupt (HW-VERIFY(ipc) in
 * ti-mailbox.c).
 */
static void ack_refire(int m, int k)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX(m, k);

    qtest_irq_intercept_out_named(qts, mbox_path(m, k), "sysbus-irq");
    qtest_writel(qts, b + MB_IRQ_EN_SET(1), MB_NEWMSG(0) | MB_NEWMSG(1));
    qtest_writel(qts, b + MB_MESSAGE(0), 0xa);
    qtest_writel(qts, b + MB_MESSAGE(0), 0xb);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);

    /* acknowledged with a message still queued: fires again */
    qtest_writel(qts, b + MB_IRQ_CLR(1), MB_NEWMSG(0));
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 2);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(1)), ==, MB_NEWMSG(0));
    /* write 0: no effect, no interrupt */
    qtest_writel(qts, b + MB_IRQ_CLR(1), 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 2);

    /* queue 1 pending too: acknowledging queue 0 alone gives nothing new */
    qtest_writel(qts, b + MB_MESSAGE(1), 0xc);
    qtest_writel(qts, b + MB_IRQ_CLR(1), MB_NEWMSG(0));
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 2);
    /* both acknowledged at once while both pending: one new interrupt */
    qtest_writel(qts, b + MB_IRQ_CLR(1), MB_NEWMSG(0) | MB_NEWMSG(1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 3);

    /* emptied, then acknowledged: the line falls, nothing fires */
    qtest_readl(qts, b + MB_MESSAGE(0));
    qtest_readl(qts, b + MB_MESSAGE(0));
    qtest_readl(qts, b + MB_MESSAGE(1));
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_writel(qts, b + MB_IRQ_CLR(1), MB_NEWMSG(0) | MB_NEWMSG(1));
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 3);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(1)), ==, 0);

    /* a masked pending event: an acknowledge fires nothing */
    qtest_writel(qts, b + MB_MESSAGE(2), 0xd);
    qtest_writel(qts, b + MB_IRQ_CLR(1), MB_NEWMSG(2));
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 3);
    qtest_quit(qts);
}

static void test_mbox_ack_refire(void)
{
    ack_refire(0, 9);
    ack_refire(1, 10);
}

/*
 * workbook IRQ_STATUS_RAW_j: "writing 1 sets the bit for two cycles"
 * to test interrupt generation, still subject to the enables; writing 0
 * does nothing. The forced bit reads 1 and raises an enabled user's line
 * at once, and is gone two module clock cycles (8 ns of virtual time)
 * later, the line low again; a masked forced bit raises nothing.
 */
static void raw_pulse(int m, int k)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX(m, k);

    qtest_irq_intercept_out_named(qts, mbox_path(m, k), "sysbus-irq");
    qtest_writel(qts, b + MB_IRQ_EN_SET(1), MB_NEWMSG(0));
    g_assert_false(qtest_get_irq(qts, 1));

    /* write 1: set, reported, the line up */
    qtest_writel(qts, b + MB_IRQ_RAW(1), MB_NEWMSG(0));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(1)) & MB_NEWMSG(0), ==,
                    MB_NEWMSG(0));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(1)), ==, MB_NEWMSG(0));
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);
    /* other users untouched */
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(0)), ==, 0xaaaaaaaau);
    /* one cycle in: still set */
    qtest_clock_step(qts, 4);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(1)) & MB_NEWMSG(0), ==,
                    MB_NEWMSG(0));
    g_assert_true(qtest_get_irq(qts, 1));
    /* two cycles: gone, the line low */
    qtest_clock_step(qts, 4);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(1)), ==, 0xaaaaaaaau);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);

    /* write 0: no effect */
    qtest_writel(qts, b + MB_IRQ_RAW(1), 0);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(1)), ==, 0xaaaaaaaau);
    g_assert_false(qtest_get_irq(qts, 1));

    /* masked: the bit shows in RAW only, no interrupt, gone after 8 ns */
    qtest_writel(qts, b + MB_IRQ_RAW(1), MB_NEWMSG(1));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(1)), ==,
                    0xaaaaaaaau | MB_NEWMSG(1));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_clock_step(qts, 8);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(1)), ==, 0xaaaaaaaau);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);

    /* a forced bit over a real pending event: the event stays */
    qtest_writel(qts, b + MB_MESSAGE(0), 0x5);
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_writel(qts, b + MB_IRQ_RAW(1), MB_NEWMSG(0));
    qtest_clock_step(qts, 8);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(1)), ==, MB_NEWMSG(0));
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_quit(qts);
}

static void test_mbox_raw_pulse(void)
{
    raw_pulse(0, 9);
    raw_pulse(1, 10);
}

/*
 * the mailboxes' reset, MODSS_RST from the
 * MAIN domain (Table 7-3, Table 5-28: MAIN_PSC_0's always-on LPSC): a MAIN
 * warm reset (SW_MAIN_WARMRST) empties the queues and clears the enables
 * of both modules; so does a system reset. The
 * spinlock's locks are free again after it.
 */
static void test_mbox_main_reset(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");
    const uint64_t b[2] = { MBOX(0, 3), MBOX(1, 10) };

    for (int r = 0; r < 2; r++) {
        for (int i = 0; i < 2; i++) {
            qtest_writel(qts, b[i] + MB_MESSAGE(6 + i), 0x77);
            qtest_writel(qts, b[i] + MB_IRQ_EN_SET(2), MB_NEWMSG(6 + i));
            g_assert_cmpuint(qtest_readl(qts, b[i] + MB_MSG_STATUS(6 + i)),
                             ==, 1);
        }
        g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(17)), ==, 0);
        if (r == 0) {
            qtest_writel(qts, MAIN_WARM_RST, 0x60000);
            qtest_clock_step(qts, 1000);
        } else {
            qtest_system_reset(qts);
        }
        for (int i = 0; i < 2; i++) {
            g_assert_cmpuint(qtest_readl(qts, b[i] + MB_MSG_STATUS(6 + i)),
                             ==, 0);
            g_assert_cmphex(qtest_readl(qts, b[i] + MB_IRQ_EN_SET(2)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, b[i] + MB_IRQ_RAW(2)), ==,
                            0xaaaaaaaau);
        }
        g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==,
                        HS_NUM_LOCKS_8);
    }
    qtest_quit(qts);
}

/*
 * 256 locks at 0x800 + 4y; a
 * read of a free lock returns 0 and takes it, of a taken one 1; writing
 * 1 changes nothing, writing 0 frees; SYSTATUS NUM_LOCKS 8 and IN_USEn
 * while any of locks 32n..32n+31 is taken.
 */
static void test_spinlock_all_locks(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint32_t in_use = 0;

    g_assert_cmphex(qtest_readl(qts, HS + HS_REVISION), ==, 0x66fa6100);
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8);
    for (int y = 0; y < 256; y++) {
        g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(y)), ==, 0);
        in_use |= 1u << (y / 32);
        g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==,
                        HS_NUM_LOCKS_8 | in_use);
        g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(y)), ==, 1);
        qtest_writel(qts, HS + HS_LOCK(y), 1);
        g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(y)), ==, 1);
    }
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==, 0x080000ffu);
    for (int y = 0; y < 256; y++) {
        qtest_writel(qts, HS + HS_LOCK(y), 0);
        if (y % 32 == 31) {
            in_use &= ~(1u << (y / 32));
        }
        g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==,
                        HS_NUM_LOCKS_8 | in_use);
    }
    /* free again: the next read takes it */
    g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(128)), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 7.2.3.1.1 (HW-VERIFY on IU0):
 * after reset no lock is taken and nothing needs setting up; Table 7-13's
 * recovery (SYSTATUS IU0 set: write 0 to every LOCK_REG) frees them all;
 * Tables 7-14/7-15: a take retries while another holder has the lock and
 * succeeds once it is released.
 */
static void test_spinlock_recovery(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    int tries = 0;

    /* lock 100 alone: IN_USE3, IU0 clear */
    g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(100)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==,
                    HS_NUM_LOCKS_8 | (1u << 3));
    /* locks left taken by a crashed system */
    g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(3)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(255)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==,
                    HS_NUM_LOCKS_8 | (1u << 7) | (1u << 3) | 1u);
    /* Table 7-13 */
    if (qtest_readl(qts, HS + HS_SYSTATUS) & 1) {
        for (int y = 0; y < 256; y++) {
            qtest_writel(qts, HS + HS_LOCK(y), 0);
        }
    }
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8);

    /* Tables 7-14/7-15: another holder has lock 42 */
    g_assert_cmpuint(qtest_readl(qts, HS + HS_LOCK(42)), ==, 0);
    while (qtest_readl(qts, HS + HS_LOCK(42)) != 0) {
        if (++tries == 3) {
            qtest_writel(qts, HS + HS_LOCK(42), 0);   /* holder releases */
        }
        g_assert_cmpint(tries, <, 10);
    }
    g_assert_cmpint(tries, ==, 3);
    /* taken by us now; released by the write of 0 */
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==,
                    HS_NUM_LOCKS_8 | (1u << 1));
    qtest_writel(qts, HS + HS_LOCK(42), 0);
    g_assert_cmphex(qtest_readl(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8);
    qtest_quit(qts);
}

/*
 * TRM 9.3.1 on every router instance of TRM 9.1:
 * M inputs to N outputs, each output's MUXCNTL selects any
 * input; the programming sequence with the input active: (1) INT_ENABLE
 * 0 with the mux unchanged drops the output, (2) a new mux with
 * INT_ENABLE still 0 keeps it low, (3) INT_ENABLE 1 makes it follow the
 * new input. One input fans out to two outputs. The router's outputs are
 * taken over by qtest, its inputs driven directly.
 */
static const struct {
    const char *path;
    uint64_t base;
} routers[] = {
    { "/machine/soc/wkup-gpio-intr", 0x42200000ULL },      /* WKUP_GPIOMUX */
    { "/machine/soc/main-gpio-intr", 0x00a00000ULL },      /* GPIOMUX */
    { "/machine/soc/main2mcu-lvl-intr", 0x00a10000ULL },
    { "/machine/soc/main2mcu-pls-intr", 0x00a20000ULL },
    { "/machine/soc/main-navss-intr", 0x310e0000ULL },     /* NAVSS0_INTR_0 */
    { "/machine/soc/mcu-navss-intr", 0x28540000ULL },
    { "/machine/soc/timesync-intr", 0x00a40000ULL },
    { "/machine/soc/cmpevent-intr", 0x00a30000ULL },
};

static void test_intr_program_sequence(void)
{
    const int a = 5, c = 7, o1 = 1, o2 = 2;

    for (int i = 0; i < ARRAY_SIZE(routers); i++) {
        QTestState *qts = qtest_init(MACHINE_ARGS);
        uint64_t r = routers[i].base;
        const char *p = routers[i].path;

        g_assert_cmphex(qtest_readl(qts, r), ==, 0x66948100);   /* PID */
        qtest_irq_intercept_out(qts, p);
        qtest_set_irq_in(qts, p, NULL, a, 1);
        qtest_set_irq_in(qts, p, NULL, c, 1);
        qtest_writel(qts, r + MUXCNTL(o1), INT_ENABLE | a);
        g_assert_true(qtest_get_irq(qts, o1));
        g_assert_false(qtest_get_irq(qts, o2));

        /* (1) disable, mux unchanged */
        qtest_writel(qts, r + MUXCNTL(o1), a);
        g_assert_false(qtest_get_irq(qts, o1));
        g_assert_cmphex(qtest_readl(qts, r + MUXCNTL(o1)), ==, a);
        /* (2) new mux, still disabled */
        qtest_writel(qts, r + MUXCNTL(o1), c);
        g_assert_false(qtest_get_irq(qts, o1));
        g_assert_cmphex(qtest_readl(qts, r + MUXCNTL(o1)), ==, c);
        /* (3) enable: the new input */
        qtest_writel(qts, r + MUXCNTL(o1), INT_ENABLE | c);
        g_assert_true(qtest_get_irq(qts, o1));
        g_assert_cmphex(qtest_readl(qts, r + MUXCNTL(o1)), ==,
                        INT_ENABLE | c);
        qtest_set_irq_in(qts, p, NULL, a, 0);
        g_assert_true(qtest_get_irq(qts, o1));       /* a is not selected */
        qtest_set_irq_in(qts, p, NULL, c, 0);
        g_assert_false(qtest_get_irq(qts, o1));

        /* fan-out: input c on both outputs */
        qtest_writel(qts, r + MUXCNTL(o2), INT_ENABLE | c);
        qtest_set_irq_in(qts, p, NULL, c, 1);
        g_assert_true(qtest_get_irq(qts, o1));
        g_assert_true(qtest_get_irq(qts, o2));
        qtest_set_irq_in(qts, p, NULL, c, 0);
        g_assert_false(qtest_get_irq(qts, o1));
        g_assert_false(qtest_get_irq(qts, o2));
        qtest_quit(qts);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-ipc-intr-behav/mbox/layout", test_mbox_layout);
    qtest_add_func("/j784s4-ipc-intr-behav/mbox/user-lines",
                   test_mbox_user_lines);
    qtest_add_func("/j784s4-ipc-intr-behav/mbox/any-queue-any-user",
                   test_mbox_any_queue_any_user);
    qtest_add_func("/j784s4-ipc-intr-behav/mbox/program-guide",
                   test_mbox_program_guide);
    qtest_add_func("/j784s4-ipc-intr-behav/mbox/ack-refire",
                   test_mbox_ack_refire);
    qtest_add_func("/j784s4-ipc-intr-behav/mbox/raw-pulse",
                   test_mbox_raw_pulse);
    qtest_add_func("/j784s4-ipc-intr-behav/mbox/main-reset",
                   test_mbox_main_reset);
    qtest_add_func("/j784s4-ipc-intr-behav/spinlock/all-locks",
                   test_spinlock_all_locks);
    qtest_add_func("/j784s4-ipc-intr-behav/spinlock/recovery",
                   test_spinlock_recovery);
    qtest_add_func("/j784s4-ipc-intr-behav/intr/program-sequence",
                   test_intr_program_sequence);

    return g_test_run();
}
