/*
 * QTests for the J784S4 mailboxes and hardware spinlock (j784s4-evm)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Register values from TI's SPRUJ52E register spreadsheet, sheets
 * NAVSS0_MAILBOX_0 and NAVSS0_SPINLOCK_0; FIFO depth from the TRM's
 * Table 7-1. The checks follow what Linux v7.3's omap-mailbox and
 * omap_hwspinlock drivers do with these blocks.
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm"

#define MBOX0(k)            (0x31f80000ULL + (k) * 0x1000)
#define MBOX1(k)            (0x31f90000ULL + (k) * 0x1000)
#define MB_REVISION         0x000
#define MB_SYSCONFIG        0x010
#define MB_MESSAGE(m)       (0x040 + 4 * (m))
#define MB_FIFO_STATUS(m)   (0x080 + 4 * (m))
#define MB_MSG_STATUS(m)    (0x0c0 + 4 * (m))
#define MB_IRQ_RAW(u)       (0x100 + 0x10 * (u))
#define MB_IRQ_CLR(u)       (0x104 + 0x10 * (u))
#define MB_IRQ_EN_SET(u)    (0x108 + 0x10 * (u))
#define MB_IRQ_EN_CLR(u)    (0x10c + 0x10 * (u))
#define MB_IRQ_EOI          0x140
#define MB_NEWMSG(m)        (1u << (2 * (m)))
#define MB_NOTFULL(m)       (1u << (2 * (m) + 1))

#define HWSPINLOCK          0x30e00000ULL
#define HS_REVISION         0x000
#define HS_SYSCONFIG        0x010
#define HS_SYSSTATUS        0x014
#define HS_LOCK(n)          (0x800 + 4 * (n))
/* NAVSS0_SPINLOCK_0's VIRT_ALIAS_n views (workbook sheet 204) */
#define HS_VIRT_ALIAS(n)    (0x4b00e00000ULL + 0x10000000ULL * (n))

static void test_mailbox_revision(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int k = 0; k < 12; k++) {
        g_assert_cmphex(qtest_readl(qts, MBOX0(k) + MB_REVISION), ==,
                        0x66fca100);
        g_assert_cmphex(qtest_readl(qts, MBOX1(k) + MB_REVISION), ==,
                        0x66fca100);
        /* All 16 FIFOs empty and not full, for every user. */
        for (int u = 0; u < 4; u++) {
            g_assert_cmphex(qtest_readl(qts, MBOX0(k) + MB_IRQ_RAW(u)), ==,
                            0xaaaaaaaa);
        }
    }
    qtest_quit(qts);
}

static void test_mailbox_fifo(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX0(1);
    const int m = 3;

    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, b + MB_FIFO_STATUS(m)), ==, 0);

    qtest_writel(qts, b + MB_MESSAGE(m), 0x11110000);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(0)) &
                    (MB_NEWMSG(m) | MB_NOTFULL(m)), ==,
                    MB_NEWMSG(m) | MB_NOTFULL(m));

    for (int i = 1; i < 4; i++) {
        qtest_writel(qts, b + MB_MESSAGE(m), 0x11110000 + i);
        g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, i + 1);
    }
    /* Depth 4: full, NOTFULL gone for every user, a fifth write dropped. */
    g_assert_cmpuint(qtest_readl(qts, b + MB_FIFO_STATUS(m)), ==, 1);
    for (int u = 0; u < 4; u++) {
        g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(u)) & MB_NOTFULL(m),
                        ==, 0);
    }
    qtest_writel(qts, b + MB_MESSAGE(m), 0xdeadbeef);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 4);

    /* Other FIFOs and clusters untouched. */
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m + 1)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MBOX0(0) + MB_MSG_STATUS(m)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, MBOX1(1) + MB_MSG_STATUS(m)), ==, 0);

    /* Read back in order; then empty, reading 0. */
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(m)), ==,
                        0x11110000 + i);
    }
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, b + MB_FIFO_STATUS(m)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(m)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(0)), ==, 0xaaaaaaaa);

    /* SOFT_RESET empties every FIFO and reads back 0. */
    qtest_writel(qts, b + MB_MESSAGE(15), 0x5);
    qtest_writel(qts, b + MB_SYSCONFIG, 1);
    g_assert_cmpuint(qtest_readl(qts, b + MB_SYSCONFIG), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(15)), ==, 0);
    qtest_quit(qts);
}

static void test_mailbox_irq(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX0(2);
    const int m = 5, user = 1;

    /* The cluster's four user interrupt outputs (sysbus IRQs 0-3). */
    qtest_irq_intercept_out_named(qts, "/machine/soc/mailbox0[2]",
                                  "sysbus-irq");
    for (int u = 0; u < 4; u++) {
        g_assert_false(qtest_get_irq(qts, u));
    }

    /* A message without an enable: raw status only. */
    qtest_writel(qts, b + MB_MESSAGE(m), 0xabcd);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(user)) & MB_NEWMSG(m),
                    ==, MB_NEWMSG(m));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(user)), ==, 0);
    g_assert_false(qtest_get_irq(qts, user));

    /* Enable NEWMSG for this FIFO on user 1: its line rises, no other. */
    qtest_writel(qts, b + MB_IRQ_EN_SET(user), MB_NEWMSG(m));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_SET(user)), ==,
                    MB_NEWMSG(m));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_CLR(user)), ==,
                    MB_NEWMSG(m));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(user)), ==, MB_NEWMSG(m));
    g_assert_true(qtest_get_irq(qts, user));
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_false(qtest_get_irq(qts, 2));
    g_assert_false(qtest_get_irq(qts, 3));

    /* Clearing the status while the FIFO holds a message: fires again. */
    qtest_writel(qts, b + MB_IRQ_CLR(user), MB_NEWMSG(m));
    g_assert_true(qtest_get_irq(qts, user));

    /* Reading the message drops the line; status then clears. */
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(m)), ==, 0xabcd);
    g_assert_false(qtest_get_irq(qts, user));
    qtest_writel(qts, b + MB_IRQ_CLR(user), MB_NEWMSG(m));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(user)), ==, 0);

    /* Another message raises it again; ENABLE_CLR masks it. */
    qtest_writel(qts, b + MB_MESSAGE(m), 0x1);
    g_assert_true(qtest_get_irq(qts, user));
    qtest_writel(qts, b + MB_IRQ_EN_CLR(user), MB_NEWMSG(m));
    g_assert_false(qtest_get_irq(qts, user));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_SET(user)), ==, 0);

    /* NOTFULL on user 3: high while not full, low when full. */
    qtest_writel(qts, b + MB_IRQ_EN_SET(3), MB_NOTFULL(m));
    g_assert_true(qtest_get_irq(qts, 3));
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, b + MB_MESSAGE(m), 0x2 + i);
    }
    g_assert_cmpuint(qtest_readl(qts, b + MB_FIFO_STATUS(m)), ==, 1);
    g_assert_false(qtest_get_irq(qts, 3));
    qtest_readl(qts, b + MB_MESSAGE(m));
    g_assert_true(qtest_get_irq(qts, 3));

    /* SOFT_RESET drops enables and lines. */
    qtest_writel(qts, b + MB_SYSCONFIG, 1);
    g_assert_false(qtest_get_irq(qts, 3));
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EN_SET(3)), ==, 0);
    qtest_quit(qts);
}

/*
 * IRQ_EOI (workbook: EOIu, "Software EOI signal for the user u
 * interrupt"): a still-pending user line gives a new rising edge, as TI's
 * EOI registers do ("another interrupt will be triggered if interrupt
 * sources remain"); a user with nothing pending, the reserved bits and
 * the read-back are unchanged. HW-VERIFY(mailbox-eoi) in the model.
 */
static void test_mailbox_eoi(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const char *path[2] = { "/machine/soc/mailbox0[10]",
                            "/machine/soc/mailbox1[9]" };
    const uint64_t base[2] = { MBOX0(10), MBOX1(9) };
    const int m = 11;

    for (int i = 0; i < 2; i++) {
        uint64_t b = base[i];

        if (i) {
            qtest_quit(qts);
            qts = qtest_init(MACHINE_ARGS);
        }
        qtest_irq_intercept_out_named(qts, path[i], "sysbus-irq");
        qtest_writel(qts, b + MB_IRQ_EN_SET(2), MB_NEWMSG(m));
        qtest_writel(qts, b + MB_MESSAGE(m), 0x1234);
        g_assert_true(qtest_get_irq(qts, 2));
        g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 1);

        /* EOI2 with the message still queued: one more edge, still high */
        qtest_writel(qts, b + MB_IRQ_EOI, 1u << 2);
        g_assert_true(qtest_get_irq(qts, 2));
        g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 2);
        /* EOI0/1/3 and reserved bits: those users have nothing pending */
        qtest_writel(qts, b + MB_IRQ_EOI, 0xfffffffbu);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 2);
        for (int u = 0; u < 4; u++) {
            if (u != 2) {
                g_assert_false(qtest_get_irq(qts, u));
                g_assert_cmpuint(qtest_get_irq_raises(qts, u), ==, 0);
            }
        }
        /* write-only: reads 0; status and queue untouched */
        g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_EOI), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_CLR(2)), ==,
                        MB_NEWMSG(m));
        g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 1);

        /* message read: line drops; EOI then gives no edge */
        g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(m)), ==, 0x1234);
        g_assert_false(qtest_get_irq(qts, 2));
        qtest_writel(qts, b + MB_IRQ_EOI, 0xf);
        g_assert_false(qtest_get_irq(qts, 2));
        g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 2);

        /* masked event pending (enable cleared): no edge either */
        qtest_writel(qts, b + MB_MESSAGE(m), 0x5);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 3);
        qtest_writel(qts, b + MB_IRQ_EN_CLR(2), MB_NEWMSG(m));
        g_assert_false(qtest_get_irq(qts, 2));
        qtest_writel(qts, b + MB_IRQ_EOI, 1u << 2);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 3);
    }
    qtest_quit(qts);
}

/*
 * Byte and halfword access (ti-mailbox's ti_mailbox_read_any/write_any):
 * a partial write is ignored without a bus
 * error and adds no message (TRM 7.1.1.1: partial writes do not advance
 * the FIFO pointers); a partial read returns the addressed bytes of the
 * 32-bit value, of MESSAGE_m the queue head's, without popping it (TI is
 * silent on partial reads: HW-VERIFY(ipc) in ti-mailbox.c).
 */
static void test_mailbox_partial(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX0(3);
    const int m = 5;

    /* empty queue: a byte write adds nothing, no new-message event */
    qtest_writeb(qts, b + MB_MESSAGE(m), 0x55);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(0)) & MB_NEWMSG(m), ==,
                    0);
    g_assert_cmphex(qtest_readl(qts, b + MB_FIFO_STATUS(m)), ==, 0);

    /* one word queued: a byte write leaves it alone */
    qtest_writel(qts, b + MB_MESSAGE(m), 0x11223344);
    qtest_writeb(qts, b + MB_MESSAGE(m), 0x55);
    qtest_writeb(qts, b + MB_MESSAGE(m) + 3, 0x66);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 1);

    /* partial reads give their bytes of the head (and of REVISION), no pop */
    g_assert_cmphex(qtest_readb(qts, b + MB_MESSAGE(m)), ==, 0x44);
    g_assert_cmphex(qtest_readb(qts, b + MB_MESSAGE(m) + 3), ==, 0x11);
    g_assert_cmphex(qtest_readw(qts, b + MB_MESSAGE(m) + 2), ==, 0x1122);
    g_assert_cmphex(qtest_readb(qts, b + MB_REVISION + 1), ==, 0xa1);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 1);

    /* the 32-bit read takes the word that was queued */
    g_assert_cmphex(qtest_readl(qts, b + MB_MESSAGE(m)), ==, 0x11223344);
    g_assert_cmpuint(qtest_readl(qts, b + MB_MSG_STATUS(m)), ==, 0);
    qtest_quit(qts);
}

static void test_mailbox_bounds(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MBOX1(11);

    /* Holes and offsets past IRQ_EOI read 0 and ignore writes. */
    g_assert_cmphex(qtest_readl(qts, b + 0x004), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + 0x150), ==, 0);
    qtest_writel(qts, b + 0x150, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, b + 0x1fc), ==, 0);
    qtest_writel(qts, b + 0x140, 0xf);   /* IRQ_EOI: accepted */
    g_assert_cmphex(qtest_readl(qts, b + MB_IRQ_RAW(3)), ==, 0xaaaaaaaa);
    /* The 0x200 block ends; the rest of the 4 KiB step reads as zero. */
    g_assert_cmphex(qtest_readl(qts, b + 0x200), ==, 0);
    qtest_quit(qts);
}

static void test_hwspinlock(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_REVISION), ==,
                    0x66fa6100);
    /* 256 locks (NUM_LOCKS = 8), none in use. */
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000000);

    /* Take: read 0; take again: read 1; free: write 0; take: read 0. */
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(5)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(5)), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(6)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000001);
    qtest_writel(qts, HWSPINLOCK + HS_LOCK(5), 1);  /* no effect */
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(5)), ==, 1);
    qtest_writel(qts, HWSPINLOCK + HS_LOCK(5), 0);
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(5)), ==, 0);

    /* The last lock and its IN_USE7 flag. */
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(255)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000081);
    qtest_writel(qts, HWSPINLOCK + HS_LOCK(255), 0);
    qtest_writel(qts, HWSPINLOCK + HS_LOCK(6), 0);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000001);

    /* SOFT_RESET (SYSCONFIG bit 1) frees all; bit 0 does nothing. */
    qtest_writel(qts, HWSPINLOCK + HS_SYSCONFIG, 1);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000001);
    qtest_writel(qts, HWSPINLOCK + HS_SYSCONFIG, 2);
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_SYSCONFIG), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000000);

    /* Past lock 255: no lock, reads 0 every time. */
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(256)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(256)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000000);

    /* A system reset frees the locks too. */
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(40)), ==, 0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000000);
    qtest_quit(qts);
}

/*
 * The sixteen VIRT_ALIAS views (workbook sheet 204_NAVSS0_SPINLOCK_0,
 * VIRT_ALIAS_n_SPINLOCK0_CFG at 0x4B00E00000 + 0x10000000 n): each reads
 * the block's REVISION and SYSSTATUS, and takes and frees the same locks.
 */
static void test_hwspinlock_virt_alias(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(qts, HS_VIRT_ALIAS(n) + HS_REVISION), ==,
                        0x66fa6100);
        g_assert_cmphex(qtest_readl(qts, HS_VIRT_ALIAS(n) + HS_SYSSTATUS),
                        ==, 0x08000000);
    }
    /* Taken through view 0: taken in the main view and in view 15. */
    g_assert_cmpuint(qtest_readl(qts, HS_VIRT_ALIAS(0) + HS_LOCK(7)), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(7)), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, HS_VIRT_ALIAS(15) + HS_LOCK(7)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000001);
    /* Freed through view 3. */
    qtest_writel(qts, HS_VIRT_ALIAS(3) + HS_LOCK(7), 0);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000000);
    /* Taken in the main view, the last lock; SOFT_RESET through view 9. */
    g_assert_cmpuint(qtest_readl(qts, HWSPINLOCK + HS_LOCK(255)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, HS_VIRT_ALIAS(9) + HS_SYSSTATUS), ==,
                    0x08000080);
    qtest_writel(qts, HS_VIRT_ALIAS(9) + HS_SYSCONFIG, 2);
    g_assert_cmphex(qtest_readl(qts, HWSPINLOCK + HS_SYSSTATUS), ==,
                    0x08000000);
    g_assert_cmpuint(qtest_readl(qts, HS_VIRT_ALIAS(12) + HS_LOCK(255)), ==,
                     0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-ipc/mailbox-revision", test_mailbox_revision);
    qtest_add_func("/j784s4-ipc/mailbox-fifo", test_mailbox_fifo);
    qtest_add_func("/j784s4-ipc/mailbox-irq", test_mailbox_irq);
    qtest_add_func("/j784s4-ipc/mailbox-bounds", test_mailbox_bounds);
    qtest_add_func("/j784s4-ipc/mailbox-eoi", test_mailbox_eoi);
    qtest_add_func("/j784s4-ipc/mailbox-partial", test_mailbox_partial);
    qtest_add_func("/j784s4-ipc/hwspinlock", test_hwspinlock);
    qtest_add_func("/j784s4-ipc/hwspinlock-virt-alias",
                   test_hwspinlock_virt_alias);

    return g_test_run();
}
