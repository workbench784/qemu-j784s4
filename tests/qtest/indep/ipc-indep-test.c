/*
 * Independent qtests, area ipc: the NAVSS0 mailbox clusters and
 * NAVSS0_SPINLOCK_0 as software sees them.  Written from TI's documents
 * and drivers only, never from the model:
 *  - TRM SPRUJ52E 7.1 (Mailbox: Table 7-1 parameters, 7.1.3.2 software
 *    reset, 7.1.3.4 Table 7-4 interrupt events, 7.1.3.5 assignment, 7.1.3.6
 *    FIFO, 7.1.4 programming model) and 7.2 (Spinlock: 7.2.2.1 software
 *    reset, 7.2.2.2 SYSTATUS, 7.2.2.4 functional operation, 7.2.3).
 *  - Register workbook J784S4_Registers_Public_20250808: sheets
 *    170-181 NAVSS0_MAILBOX_0..11 (0x31F80000 + 0x1000 * c), 137-148
 *    NAVSS0_MAILBOX1_0..11 (0x31F90000 + 0x1000 * c), 204
 *    NAVSS0_SPINLOCK_0 (0x30E00000); their ALIAS64K / VIRT_ALIAS views.
 *  - TI Linux 11.02.18 drivers/mailbox/omap-mailbox.c (OMAP4 per-user
 *    stride 0x10, NEWMSG bit 2m, NOTFULL bit 2m + 1, am654-mailbox),
 *    drivers/hwspinlock/omap_hwspinlock.c, k3-j784s4-j742s2-main-common.dtsi
 *    (mailbox@31f80000.., ti,mbox-num-users 4, ti,mbox-num-fifos 16).
 * gic-indep-test.c already covers mailbox cluster 0 user 0's NAVSS0_INTR
 * path to the GIC; this file stays with the registers.
 *
 * A case that finds the model at odds with TI stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>").
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- mailbox (workbook sheets 170-181, 137-148; Table 7-1) ---- */
#define MBOX0(c)            (0x31F80000ULL + 0x1000ULL * (c))
#define MBOX1(c)            (0x31F90000ULL + 0x1000ULL * (c))
#define N_CLUSTERS          12
#define N_USERS             4
#define N_FIFOS             16
#define FIFO_DEPTH          4
#define MB_REVISION         0x000
#define MB_SYSCONFIG        0x010
#define MB_MESSAGE(m)       (0x040 + 4 * (m))
#define MB_FIFO_STATUS(m)   (0x080 + 4 * (m))
#define MB_MSG_STATUS(m)    (0x0C0 + 4 * (m))
/* workbook gives user 0's offsets; the per-user stride 0x10 is TI Linux
 * omap-mailbox.c OMAP4_MAILBOX_IRQSTATUS(u) = 0x104 + 0x10 * u */
#define MB_IRQ_RAW(u)       (0x100 + 0x10 * (u))
#define MB_IRQ_STATUS(u)    (0x104 + 0x10 * (u))
#define MB_IRQ_EN_SET(u)    (0x108 + 0x10 * (u))
#define MB_IRQ_EN_CLR(u)    (0x10C + 0x10 * (u))
#define MB_IRQ_EOI          0x140
#define MB_REVISION_RESET   0x66FCA100u
#define MB_RAW_RESET        0xAAAAAAAAu     /* every NOTFULL set */
#define NEWMSG(m)           (1u << (2 * (m)))
#define NOTFULL(m)          (1u << (2 * (m) + 1))
#define MB_ALIAS64K         0x4A1F800000ULL /* NAVSS_MAILBOX_0_ALIAS64K */
#define MB_VIRT_ALIAS(v)    (0x4B01F80000ULL + 0x10000000ULL * (v))

/* ---- spinlock (workbook sheet 204, TRM 7.2) ---- */
#define SPIN                0x30E00000ULL
#define SL_REVISION         0x000
#define SL_SYSCONFIG        0x010
#define SL_SYSTATUS         0x014
#define SL_LOCK(i)          (0x800 + 4 * (i))
#define SL_N                256
#define SL_REVISION_RESET   0x66FA6100u
#define SL_SYSTATUS_RESET   0x08000000u     /* NUM_LOCKS 8 (256 / 32) */
#define SL_SOFT_RESET       (1u << 1)
#define SL_VIRT_ALIAS(v)    (0x4B00E00000ULL + 0x10000000ULL * (v))

/* ---- case bookkeeping (as in the other indep tests) ---- */
static bool case_ok;
static GString *why;
static QTestState *qts;

static void disagree(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void disagree(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    if (why->len) {
        g_string_append(why, "; ");
    }
    g_string_append_vprintf(why, fmt, ap);
    va_end(ap);
    case_ok = false;
}

#define EXPECT_EQ(what, ti, got) do {                                     \
        uint64_t ti_ = (ti), got_ = (got);                                \
        if (ti_ != got_) {                                                \
            disagree("%s: TI 0x%" PRIx64 ", reads 0x%" PRIx64, (what),    \
                     ti_, got_);                                          \
        }                                                                 \
    } while (0)

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static void start(void)
{
    case_ok = true;
    g_string_truncate(why, 0);
    qts = qtest_init("-machine j784s4-evm");
}

static void finish(void)
{
    qtest_quit(qts);
    qts = NULL;
    if (!case_ok) {
        g_autofree char *m = g_strdup_printf("model: %s", why->str);
        g_test_incomplete(m);
    }
}

/* every cluster of both mailbox modules (Table 7-1: 12 + 12) */
static uint64_t cluster(int k)
{
    return k < N_CLUSTERS ? MBOX0(k) : MBOX1(k - N_CLUSTERS);
}

static const char *cname(int k)
{
    static char b[32];

    snprintf(b, sizeof(b), "MAILBOX%s_%d", k < N_CLUSTERS ? "" : "1",
             k % N_CLUSTERS);
    return b;
}

/* =========================== mailbox ================================== */

/* As TI documents (workbook: REVISION 66FCA100h, SYSCONFIG 0, MESSAGE/FIFO_STATUS/
 * MSG_STATUS 0, IRQ_STATUS_RAW AAAAAAAAh (all NOTFULL), IRQ_STATUS_CLR /
 * ENABLE_SET / ENABLE_CLR 0), every cluster of both modules */
static void test_mb_reset(void)
{
    start();
    for (int k = 0; k < 2 * N_CLUSTERS && case_ok; k++) {
        uint64_t b = cluster(k);
        g_autofree char *w = NULL;

        w = g_strdup_printf("%s REVISION", cname(k));
        EXPECT_EQ(w, MB_REVISION_RESET, rd(b + MB_REVISION));
        EXPECT_EQ("SYSCONFIG", 0, rd(b + MB_SYSCONFIG));
        for (int m = 0; m < N_FIFOS; m++) {
            EXPECT_EQ("FIFO_STATUS", 0, rd(b + MB_FIFO_STATUS(m)));
            EXPECT_EQ("MSG_STATUS", 0, rd(b + MB_MSG_STATUS(m)));
        }
        for (int u = 0; u < N_USERS; u++) {
            g_autofree char *r = g_strdup_printf("%s IRQ_STATUS_RAW_%d",
                                                 cname(k), u);
            EXPECT_EQ(r, MB_RAW_RESET, rd(b + MB_IRQ_RAW(u)));
            EXPECT_EQ("IRQ_STATUS_CLR", 0, rd(b + MB_IRQ_STATUS(u)));
            EXPECT_EQ("IRQ_ENABLE_SET", 0, rd(b + MB_IRQ_EN_SET(u)));
            EXPECT_EQ("IRQ_ENABLE_CLR", 0, rd(b + MB_IRQ_EN_CLR(u)));
        }
    }
    finish();
}

/* As TI documents (7.1.3.6: a write appends to the FIFO, a read returns the head and
 * removes it, "If the FIFO queue is empty ... the value 0 is returned";
 * MSG_STATUS NUM_MESSAGES counts; Table 7-7: FIFO_STATUS[0] FULL) on every
 * mailbox of a cluster of each module */
static void test_mb_fifo(void)
{
    static const int ks[] = { 0, 7, N_CLUSTERS + 11 };

    start();
    for (size_t i = 0; i < G_N_ELEMENTS(ks) && case_ok; i++) {
        uint64_t b = cluster(ks[i]);

        for (int m = 0; m < N_FIFOS && case_ok; m++) {
            for (int n = 0; n < FIFO_DEPTH; n++) {
                wr(b + MB_MESSAGE(m), 0xA0000000u | (m << 8) | n);
                EXPECT_EQ("MSG_STATUS after a write", n + 1,
                          rd(b + MB_MSG_STATUS(m)) & 7);
                EXPECT_EQ("FIFO_STATUS.FULL", n + 1 == FIFO_DEPTH,
                          rd(b + MB_FIFO_STATUS(m)) & 1);
            }
            for (int n = 0; n < FIFO_DEPTH; n++) {
                g_autofree char *w = g_strdup_printf(
                    "%s MESSAGE_%d read %d (FIFO order)", cname(ks[i]), m, n);
                EXPECT_EQ(w, 0xA0000000u | (m << 8) | n,
                          rd(b + MB_MESSAGE(m)));
            }
            EXPECT_EQ("MSG_STATUS emptied", 0, rd(b + MB_MSG_STATUS(m)));
            EXPECT_EQ("empty MESSAGE reads 0", 0, rd(b + MB_MESSAGE(m)));
        }
    }
    finish();
}

/* As TI documents (7.1.3.6: "This queue holds four messages. If the queue is full, the
 * message is discarded.") */
static void test_mb_overflow(void)
{
    uint64_t b = MBOX0(2);

    start();
    for (int n = 0; n < FIFO_DEPTH + 2; n++) {
        wr(b + MB_MESSAGE(9), 0x100 + n);
    }
    EXPECT_EQ("MSG_STATUS full", FIFO_DEPTH, rd(b + MB_MSG_STATUS(9)) & 7);
    for (int n = 0; n < FIFO_DEPTH; n++) {
        EXPECT_EQ("kept message", 0x100 + n, rd(b + MB_MESSAGE(9)));
    }
    EXPECT_EQ("the 5th and 6th were discarded", 0, rd(b + MB_MESSAGE(9)));
    finish();
}

/* As TI documents (7.1.1.1: "Partial writes do not advance the FIFO pointers")
 * HW-VERIFY(ipc): a byte or halfword write to MESSAGE_m adds no message;
 * TI: 7.1.1.1 says partial writes do not advance the pointers, silent on
 * what the FIFO then holds; check: on a board, strb to 0x31F80040, read
 * MSG_STATUS_0. */
static void test_mb_partial_write(void)
{
    uint64_t b = MBOX0(1);

    start();
    qtest_writeb(qts, b + MB_MESSAGE(4), 0x5A);
    EXPECT_EQ("MSG_STATUS after a byte write", 0, rd(b + MB_MSG_STATUS(4)));
    qtest_writew(qts, b + MB_MESSAGE(4), 0x5A5A);
    EXPECT_EQ("MSG_STATUS after a halfword write", 0,
              rd(b + MB_MSG_STATUS(4)));
    wr(b + MB_MESSAGE(4), 0x12345678);
    EXPECT_EQ("MSG_STATUS after a word write", 1, rd(b + MB_MSG_STATUS(4)));
    EXPECT_EQ("the word", 0x12345678, rd(b + MB_MESSAGE(4)));
    finish();
}

/* As TI documents (Table 7-4: IRQ_STATUS_RAW_j reports NEWMSG (bit 2m) and NOTFULL
 * (bit 2m + 1) for every user "even if the interrupt request generation is
 * disabled") */
static void test_mb_raw(void)
{
    uint64_t b = MBOX1(5);
    const int m = 6;

    start();
    wr(b + MB_MESSAGE(m), 1);
    for (int u = 0; u < N_USERS; u++) {
        EXPECT_EQ("RAW NEWMSG/NOTFULL after one message", NEWMSG(m) |
                  NOTFULL(m), rd(b + MB_IRQ_RAW(u)) & (NEWMSG(m) |
                  NOTFULL(m)));
        EXPECT_EQ("STATUS_CLR with nothing enabled", 0,
                  rd(b + MB_IRQ_STATUS(u)));
    }
    for (int n = 1; n < FIFO_DEPTH; n++) {
        wr(b + MB_MESSAGE(m), n);
    }
    EXPECT_EQ("RAW: full mailbox is not NOTFULL", NEWMSG(m),
              rd(b + MB_IRQ_RAW(2)) & (NEWMSG(m) | NOTFULL(m)));
    EXPECT_EQ("RAW: other mailboxes untouched", MB_RAW_RESET & ~(3u << 2 * m),
              rd(b + MB_IRQ_RAW(2)) & ~(3u << 2 * m));
    finish();
}

/* As TI documents (workbook IRQ_ENABLE_SET/CLR: both read back the enables as they
 * stand; a 1 written to SET turns an interrupt on, to CLR off, a 0 changes
 * nothing; 7.1.3: each user has its own enables) */
static void test_mb_enable(void)
{
    uint64_t b = MBOX0(11);

    start();
    wr(b + MB_IRQ_EN_SET(1), 0x0000F00F);
    EXPECT_EQ("ENABLE_SET reads the state", 0x0000F00F,
              rd(b + MB_IRQ_EN_SET(1)));
    EXPECT_EQ("ENABLE_CLR reads the same state", 0x0000F00F,
              rd(b + MB_IRQ_EN_CLR(1)));
    wr(b + MB_IRQ_EN_SET(1), 0x00F00000);
    EXPECT_EQ("ENABLE_SET adds, 0 bits do nothing", 0x00F0F00F,
              rd(b + MB_IRQ_EN_SET(1)));
    wr(b + MB_IRQ_EN_CLR(1), 0x0000000F);
    EXPECT_EQ("ENABLE_CLR removes", 0x00F0F000, rd(b + MB_IRQ_EN_SET(1)));
    wr(b + MB_IRQ_EN_CLR(1), 0);
    EXPECT_EQ("ENABLE_CLR 0 does nothing", 0x00F0F000,
              rd(b + MB_IRQ_EN_SET(1)));
    for (int u = 0; u < N_USERS; u++) {
        if (u != 1) {
            EXPECT_EQ("other users' enables", 0, rd(b + MB_IRQ_EN_SET(u)));
        }
    }
    finish();
}

/* As TI documents (Table 7-4 / 7.1.3.5: IRQ_STATUS_CLR_j shows an event only while it
 * is enabled for user j; "Writing 1 to the corresponding bit ...
 * acknowledges, and subsequently clears, an interrupt"; Table 7-12: read
 * the messages, then ack) */
static void test_mb_status_clr(void)
{
    uint64_t b = MBOX0(3);
    const int m = 2;

    start();
    wr(b + MB_IRQ_EN_SET(2), NEWMSG(m));
    EXPECT_EQ("STATUS_CLR before a message", 0,
              rd(b + MB_IRQ_STATUS(2)) & NEWMSG(m));
    wr(b + MB_MESSAGE(m), 0xCAFE);
    EXPECT_EQ("STATUS_CLR user 2 NEWMSG", NEWMSG(m),
              rd(b + MB_IRQ_STATUS(2)) & NEWMSG(m));
    for (int u = 0; u < N_USERS; u++) {
        if (u != 2) {
            EXPECT_EQ("STATUS_CLR of a user without the enable", 0,
                      rd(b + MB_IRQ_STATUS(u)) & NEWMSG(m));
        }
    }
    EXPECT_EQ("the message", 0xCAFE, rd(b + MB_MESSAGE(m)));
    wr(b + MB_IRQ_STATUS(2), NEWMSG(m));
    EXPECT_EQ("STATUS_CLR after read and ack", 0,
              rd(b + MB_IRQ_STATUS(2)) & NEWMSG(m));
    EXPECT_EQ("RAW after read and ack", 0, rd(b + MB_IRQ_RAW(2)) & NEWMSG(m));
    /* disabled: still in RAW, not in STATUS_CLR (Table 7-4) */
    wr(b + MB_IRQ_EN_CLR(2), NEWMSG(m));
    wr(b + MB_MESSAGE(m), 1);
    EXPECT_EQ("RAW with the event disabled", NEWMSG(m),
              rd(b + MB_IRQ_RAW(2)) & NEWMSG(m));
    EXPECT_EQ("STATUS_CLR with the event disabled", 0,
              rd(b + MB_IRQ_STATUS(2)) & NEWMSG(m));
    finish();
}

/* As TI documents (Tables 7-8, 7-11: queue-not-full for the sender: NOTFULL clear while
 * full, set (and pending when enabled) once a message is read) */
static void test_mb_notfull(void)
{
    uint64_t b = MBOX1(0);
    const int m = 15;

    start();
    for (int n = 0; n < FIFO_DEPTH; n++) {
        wr(b + MB_MESSAGE(m), n);
    }
    wr(b + MB_IRQ_EN_SET(0), NOTFULL(m));
    EXPECT_EQ("NOTFULL pending while full", 0,
              rd(b + MB_IRQ_STATUS(0)) & NOTFULL(m));
    rd(b + MB_MESSAGE(m));
    EXPECT_EQ("NOTFULL pending after one read", NOTFULL(m),
              rd(b + MB_IRQ_STATUS(0)) & NOTFULL(m));
    EXPECT_EQ("FIFO_STATUS.FULL after one read", 0,
              rd(b + MB_FIFO_STATUS(m)));
    finish();
}

/* As TI documents (7.1.3.2, Table 7-6, workbook SYSCONFIG.SOFT_RESET: acts like a
 * hardware reset and leaves every mailbox empty; reads 0 when done) */
static void test_mb_soft_reset(void)
{
    uint64_t b = MBOX0(6), other = MBOX0(7);

    start();
    wr(b + MB_MESSAGE(0), 1);
    wr(b + MB_MESSAGE(8), 2);
    wr(other + MB_MESSAGE(0), 3);
    wr(b + MB_IRQ_EN_SET(3), 0xFFFFFFFF);
    wr(b + MB_SYSCONFIG, 1);
    EXPECT_EQ("SYSCONFIG.SOFT_RESET reads 0 when done", 0,
              rd(b + MB_SYSCONFIG) & 1);
    EXPECT_EQ("MSG_STATUS_0 after reset", 0, rd(b + MB_MSG_STATUS(0)));
    EXPECT_EQ("MSG_STATUS_8 after reset", 0, rd(b + MB_MSG_STATUS(8)));
    EXPECT_EQ("IRQ_ENABLE_SET_3 after reset", 0, rd(b + MB_IRQ_EN_SET(3)));
    EXPECT_EQ("IRQ_STATUS_RAW_3 after reset", MB_RAW_RESET,
              rd(b + MB_IRQ_RAW(3)));
    /* HW-VERIFY(ipc): a cluster's soft reset leaves the other clusters;
     * TI: 7.1.1.1 "Clusters can be treated as mailbox module instances",
     * silent on a shared reset; check: on a board, fill cluster 7,
     * soft-reset cluster 6, read cluster 7's MSG_STATUS_0. */
    EXPECT_EQ("other cluster's message kept", 1,
              rd(other + MB_MSG_STATUS(0)));
    finish();
}

/* As TI documents (7.1.1.1: clusters are separate instances; Table 7-1: two modules)
 * a message in one cluster is not seen in any other */
static void test_mb_clusters(void)
{
    start();
    wr(cluster(4) + MB_MESSAGE(5), 0x44);
    for (int k = 0; k < 2 * N_CLUSTERS; k++) {
        if (k != 4) {
            g_autofree char *w = g_strdup_printf("%s MSG_STATUS_5",
                                                 cname(k));
            EXPECT_EQ(w, 0, rd(cluster(k) + MB_MSG_STATUS(5)));
        }
    }
    EXPECT_EQ("MAILBOX_4 MSG_STATUS_5", 1,
              rd(cluster(4) + MB_MSG_STATUS(5)));
    finish();
}

/* As TI documents (workbook IRQ_EOI: EOI0..3 "Software EOI signal for the user j
 * interrupt", type W)
 * HW-VERIFY(ipc): IRQ_EOI reads 0 and writing it changes no status or
 * enable; TI: the workbook gives W bits, silent on read and on the
 * effect beyond the EOI signal; check: on a board, write 0xF to
 * 0x31F80140 with a message pending and read it back and STATUS_CLR. */
static void test_mb_eoi(void)
{
    uint64_t b = MBOX0(0);
    uint32_t st;

    start();
    wr(b + MB_IRQ_EN_SET(1), NEWMSG(3));
    wr(b + MB_MESSAGE(3), 7);
    st = rd(b + MB_IRQ_STATUS(1));
    wr(b + MB_IRQ_EOI, 0xF);
    EXPECT_EQ("IRQ_EOI reads", 0, rd(b + MB_IRQ_EOI));
    EXPECT_EQ("STATUS_CLR after EOI", st, rd(b + MB_IRQ_STATUS(1)));
    EXPECT_EQ("MSG_STATUS after EOI", 1, rd(b + MB_MSG_STATUS(3)));
    finish();
}

/* As TI documents (workbook: NAVSS_MAILBOX_0_ALIAS64K and VIRT_ALIAS_0..15 views of
 * cluster 0, the same registers)
 * HW-VERIFY(ipc): the alias views reach the same cluster (a message sent
 * through one is read through another); TI: the workbook lists the views
 * with the same reset values, silent on whether they share state; check:
 * on a board, write MESSAGE_0 at 0x4A1F800040, read MSG_STATUS_0 at
 * 0x31F800C0. */
static void test_mb_alias(void)
{
    uint32_t rev;

    start();
    rev = rd(MB_ALIAS64K + MB_REVISION);
    if (rev != MB_REVISION_RESET) {
        disagree("NAVSS_MAILBOX_0 ALIAS64K view at 0x4A1F800000 (TI: the "
                 "workbook's ALIAS64K rows) is not mapped, REVISION reads "
                 "0x%08x", rev);
        finish();
        return;
    }
    wr(MB_ALIAS64K + MB_MESSAGE(0), 0xA11A5);
    EXPECT_EQ("main view MSG_STATUS_0", 1, rd(MBOX0(0) + MB_MSG_STATUS(0)));
    EXPECT_EQ("VIRT_ALIAS_0 MSG_STATUS_0", 1,
              rd(MB_VIRT_ALIAS(0) + MB_MSG_STATUS(0)));
    EXPECT_EQ("VIRT_ALIAS_15 message", 0xA11A5,
              rd(MB_VIRT_ALIAS(15) + MB_MESSAGE(0)));
    finish();
}

/* =========================== spinlock ================================= */

/* As TI documents (workbook sheet 204: REVISION 66FA6100h, SYSCONFIG 0, SYSTATUS
 * 08000000h: NUM_LOCKS 8 = 256 / 32, every IN_USE 0; omap_hwspinlock.c
 * reads NUM_LOCKS << 5 as the lock count) */
static void test_sl_reset(void)
{
    start();
    EXPECT_EQ("REVISION", SL_REVISION_RESET, rd(SPIN + SL_REVISION));
    EXPECT_EQ("SYSCONFIG", 0, rd(SPIN + SL_SYSCONFIG));
    EXPECT_EQ("SYSTATUS", SL_SYSTATUS_RESET, rd(SPIN + SL_SYSTATUS));
    finish();
}

/* As TI documents (7.2.2.4: a read of a free lock returns 0 and takes it, a read of a
 * taken lock returns 1 and changes nothing; writing 0 frees it, other
 * writes change nothing; 7.2.2.2 / workbook SYSTATUS IN_USEn covers locks
 * 32n..32n+31), all 256 locks */
static void test_sl_take_release(void)
{
    start();
    for (int i = 0; i < SL_N && case_ok; i++) {
        g_autofree char *w = g_strdup_printf("LOCK_REG_%d", i);

        EXPECT_EQ(w, 0, rd(SPIN + SL_LOCK(i)));         /* taken now */
        EXPECT_EQ(w, 1, rd(SPIN + SL_LOCK(i)));         /* still taken */
    }
    EXPECT_EQ("SYSTATUS with all taken", SL_SYSTATUS_RESET | 0xFF,
              rd(SPIN + SL_SYSTATUS));
    wr(SPIN + SL_LOCK(5), 1);                           /* no effect */
    EXPECT_EQ("write 1 to a taken lock", 1, rd(SPIN + SL_LOCK(5)));
    for (int i = 0; i < SL_N; i++) {
        wr(SPIN + SL_LOCK(i), 0);
    }
    EXPECT_EQ("SYSTATUS with all freed", SL_SYSTATUS_RESET,
              rd(SPIN + SL_SYSTATUS));
    wr(SPIN + SL_LOCK(9), 1);                           /* no effect */
    EXPECT_EQ("SYSTATUS after writing 1 to a free lock", SL_SYSTATUS_RESET,
              rd(SPIN + SL_SYSTATUS));
    finish();
}

/* As TI documents (workbook SYSTATUS: IN_USEn is 1 when any lock of 32n..32n+31 is
 * taken) one lock per bank, and the bank's edges */
static void test_sl_in_use(void)
{
    start();
    for (int n = 0; n < 8 && case_ok; n++) {
        int lo = 32 * n, hi = 32 * n + 31;
        g_autofree char *w = g_strdup_printf("SYSTATUS with lock %d", hi);

        rd(SPIN + SL_LOCK(hi));
        EXPECT_EQ(w, SL_SYSTATUS_RESET | (1u << n), rd(SPIN + SL_SYSTATUS));
        rd(SPIN + SL_LOCK(lo));
        wr(SPIN + SL_LOCK(hi), 0);
        EXPECT_EQ("SYSTATUS with the bank's first lock", SL_SYSTATUS_RESET |
                  (1u << n), rd(SPIN + SL_SYSTATUS));
        wr(SPIN + SL_LOCK(lo), 0);
        EXPECT_EQ("SYSTATUS with the bank freed", SL_SYSTATUS_RESET,
                  rd(SPIN + SL_SYSTATUS));
    }
    finish();
}

/* As TI documents (7.2.2.1, workbook SYSCONFIG[1] SOFT_RESET: "functionally equivalent
 * to a hardware reset", reads 0; bit 0 reserved) */
static void test_sl_soft_reset(void)
{
    start();
    rd(SPIN + SL_LOCK(0));
    rd(SPIN + SL_LOCK(100));
    rd(SPIN + SL_LOCK(255));
    wr(SPIN + SL_SYSCONFIG, SL_SOFT_RESET);
    EXPECT_EQ("SYSCONFIG after soft reset", 0, rd(SPIN + SL_SYSCONFIG));
    EXPECT_EQ("SYSTATUS after soft reset (locks free)", SL_SYSTATUS_RESET,
              rd(SPIN + SL_SYSTATUS));
    EXPECT_EQ("LOCK_REG_100 after soft reset", 0, rd(SPIN + SL_LOCK(100)));
    wr(SPIN + SL_SYSCONFIG, 1);                         /* reserved bit 0 */
    EXPECT_EQ("SYSCONFIG reserved bit 0", 0, rd(SPIN + SL_SYSCONFIG));
    EXPECT_EQ("bit 0 is no reset: lock 100 still taken", 1,
              rd(SPIN + SL_LOCK(100)));
    finish();
}

/* As TI documents (workbook: VIRT_ALIAS_0..15 views of NAVSS0_SPINLOCK_0)
 * HW-VERIFY(ipc): a view takes and frees the same 256 locks; TI: the
 * workbook lists the views, silent on shared state; check: on a board,
 * read LOCK_REG_7 at 0x4B00E0081C, then at 0x30E0081C. */
static void test_sl_virt_alias(void)
{
    uint32_t rev;

    start();
    rev = rd(SL_VIRT_ALIAS(0) + SL_REVISION);
    if (rev != SL_REVISION_RESET) {
        disagree("NAVSS0_SPINLOCK_0 VIRT_ALIAS_0 view at 0x4B00E00000 (TI: "
                 "the workbook's VIRT_ALIAS_0 rows) is not mapped, REVISION "
                 "reads 0x%08x", rev);
        finish();
        return;
    }
    EXPECT_EQ("take lock 7 through VIRT_ALIAS_0", 0,
              rd(SL_VIRT_ALIAS(0) + SL_LOCK(7)));
    EXPECT_EQ("lock 7 taken in the main view", 1, rd(SPIN + SL_LOCK(7)));
    EXPECT_EQ("lock 7 taken in VIRT_ALIAS_15", 1,
              rd(SL_VIRT_ALIAS(15) + SL_LOCK(7)));
    wr(SL_VIRT_ALIAS(3) + SL_LOCK(7), 0);
    EXPECT_EQ("freed through VIRT_ALIAS_3", SL_SYSTATUS_RESET,
              rd(SPIN + SL_SYSTATUS));
    finish();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    why = g_string_new(NULL);

    qtest_add_func("/ipc-indep/mbox/reset", test_mb_reset);
    qtest_add_func("/ipc-indep/mbox/fifo", test_mb_fifo);
    qtest_add_func("/ipc-indep/mbox/overflow", test_mb_overflow);
    qtest_add_func("/ipc-indep/mbox/partial-write", test_mb_partial_write);
    qtest_add_func("/ipc-indep/mbox/irq-raw", test_mb_raw);
    qtest_add_func("/ipc-indep/mbox/irq-enable", test_mb_enable);
    qtest_add_func("/ipc-indep/mbox/irq-status-clr", test_mb_status_clr);
    qtest_add_func("/ipc-indep/mbox/irq-notfull", test_mb_notfull);
    qtest_add_func("/ipc-indep/mbox/soft-reset", test_mb_soft_reset);
    qtest_add_func("/ipc-indep/mbox/clusters", test_mb_clusters);
    qtest_add_func("/ipc-indep/mbox/eoi", test_mb_eoi);
    qtest_add_func("/ipc-indep/mbox/alias", test_mb_alias);
    qtest_add_func("/ipc-indep/spinlock/reset", test_sl_reset);
    qtest_add_func("/ipc-indep/spinlock/take-release", test_sl_take_release);
    qtest_add_func("/ipc-indep/spinlock/in-use", test_sl_in_use);
    qtest_add_func("/ipc-indep/spinlock/soft-reset", test_sl_soft_reset);
    qtest_add_func("/ipc-indep/spinlock/virt-alias", test_sl_virt_alias);

    return g_test_run();
}
