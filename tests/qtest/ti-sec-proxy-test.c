/*
 * QTests for the TI K3 secure proxy (ti-sec-proxy), on the am64-virt machine
 *
 * The am64-virt machine uses the default SoC data: 32 threads, 0x80000
 * regions and no "read-threads" list, so the AM64x odd/even rule applies.
 * One test overrides "num-threads" and "read-threads" with -global, which
 * reaches the SoC's child device; 256 threads with 1 MiB regions need the
 * J784S4 machine (its own qtest).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define SP_SCFG_BASE    0x4A400000ULL
#define SP_RT_BASE      0x4A600000ULL
#define SP_TARGET_BASE  0x4D000000ULL
#define SP_REGION_SIZE  0x80000ULL
#define SP_NUM_THREADS  32
#define SP_STRIDE       0x1000ULL

/* Linux ti-msgmgr.c am654 layout */
#define SP_CTRL(t)      (SP_SCFG_BASE + SP_STRIDE + (t) * SP_STRIDE)
#define SP_RT(t)        (SP_RT_BASE + (t) * SP_STRIDE)
#define SP_TARGET(t)    (SP_TARGET_BASE + (t) * SP_STRIDE)

#define SP_CTRL_DIR     (1u << 31)
#define SP_RT_DIR       (1u << 30)

static QTestState *sp_init(void)
{
    return qtest_init("-machine am64-virt");
}

/* AM64x rule: even threads are firmware-to-host (DIR=1), odd host-write. */
static void test_dir_am64x_rule(void)
{
    QTestState *qts = sp_init();

    for (int t = 0; t < SP_NUM_THREADS; t++) {
        uint32_t want = (t % 2) ? 0 : SP_CTRL_DIR;

        g_assert_cmphex(qtest_readl(qts, SP_CTRL(t)) & SP_CTRL_DIR, ==, want);
        g_assert_cmphex(qtest_readl(qts, SP_RT(t)) & SP_RT_DIR, ==,
                        (t % 2) ? 0 : SP_RT_DIR);
    }
    /* Host-write threads report 16 credits. */
    g_assert_cmphex(qtest_readl(qts, SP_RT(13)) & 0xff, ==, 16);
    /* Byte access to the top lane of the control register. */
    g_assert_cmphex(qtest_readb(qts, SP_CTRL(12) + 3), ==, 0x80);
    g_assert_cmphex(qtest_readb(qts, SP_CTRL(13) + 3), ==, 0x00);
    /* The global scfg window below 0x1000 is not a thread. */
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_BASE), ==, 0);
    qtest_quit(qts);
}

/* Threads past num-threads but inside the region read 0, writes are safe. */
static void test_thread_out_of_range(void)
{
    QTestState *qts = sp_init();
    uint64_t last = SP_REGION_SIZE / SP_STRIDE - 1;

    for (uint64_t t = SP_NUM_THREADS; t <= last; t += 19) {
        g_assert_cmphex(qtest_readl(qts, SP_RT(t)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, SP_TARGET(t) + 0x4), ==, 0);
        qtest_writel(qts, SP_TARGET(t) + 0x4, 0xdeadbeef);
        /* A commit-point write on a missing thread must be dropped. */
        qtest_writel(qts, SP_TARGET(t) + 0x3c, 0xdeadbeef);
        g_assert_cmphex(qtest_readl(qts, SP_TARGET(t) + 0x3c), ==, 0);
        qtest_writel(qts, SP_RT(t), 0xffffffff);
    }
    g_assert_cmphex(qtest_readl(qts, SP_RT(last) + SP_STRIDE - 4), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(last) + SP_STRIDE - 4), ==, 0);
    /* scfg: thread 32's control register is the first one past the count. */
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(SP_NUM_THREADS)), ==, 0);
    qtest_writel(qts, SP_CTRL(SP_NUM_THREADS), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_BASE + SP_REGION_SIZE - 4),
                    ==, 0);

    /* Valid threads are unaffected. */
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(SP_NUM_THREADS - 2)), ==,
                    SP_CTRL_DIR);
    g_assert_cmphex(qtest_readl(qts, SP_RT(SP_NUM_THREADS - 1)) & 0xff,
                    ==, 16);
    qtest_quit(qts);
}

/* Word indexes past the 16-word message window read 0 and are dropped. */
static void test_word_past_window(void)
{
    QTestState *qts = sp_init();

    for (uint64_t off = 0x40; off < SP_STRIDE; off += 0x1c4) {
        g_assert_cmphex(qtest_readl(qts, SP_TARGET(0) + off), ==, 0);
        g_assert_cmphex(qtest_readb(qts, SP_TARGET(31) + off + 1), ==, 0);
        qtest_writel(qts, SP_TARGET(1) + off, 0xdeadbeef);
        qtest_writeb(qts, SP_TARGET(31) + off + 3, 0xa5);
    }
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(0) + SP_STRIDE - 4), ==, 0);
    qtest_writel(qts, SP_TARGET(1) + SP_STRIDE - 4, 0xdeadbeef);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(1) + SP_STRIDE - 4), ==, 0);

    /*
     * An access past the message puts the thread in error state (TRM
     * 10.2.6.2.6.5): RT STATUS ERROR (bit 31) set, until written 0.
     */
    for (int t = 0; t < 32; t += 31) {
        g_assert_cmphex(qtest_readl(qts, SP_RT(t)) & (1u << 31), ==,
                        1u << 31);
        qtest_writel(qts, SP_RT(t), 0);
        g_assert_cmphex(qtest_readl(qts, SP_RT(t)) & (1u << 31), ==, 0);
    }
    g_assert_cmphex(qtest_readl(qts, SP_RT(1)) & (1u << 31), ==, 1u << 31);
    qtest_writel(qts, SP_RT(1), 0);

    /*
     * Cleared, the thread works again: an R5 secure-host TISCI VERSION
     * request on thread 1 is answered on thread 0. The writes past the
     * window above must not have committed or corrupted anything. Thread
     * 0 queues: the boot notification the DMSC sent at reset is read first.
     */
    while (qtest_readl(qts, SP_RT(0)) & 0xff) {
        qtest_readl(qts, SP_TARGET(0) + 0x3c);
    }
    qtest_writel(qts, SP_TARGET(1) + 0x04, 0x00000000);
    qtest_writel(qts, SP_TARGET(1) + 0x08, 0x0a230002);
    qtest_writel(qts, SP_TARGET(1) + 0x0c, 0x00000002);
    qtest_writel(qts, SP_TARGET(1) + 0x3c, 0x00000000);
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(0)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(0)) & 0xff, >, 0);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(0) + 0x08) & 0xffff,
                    ==, 0x0002);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(0) + 0x0c) & 0x2, ==, 0x2);
    /* Reading the last word completes the read and clears the count. */
    qtest_readl(qts, SP_TARGET(0) + 0x3c);
    g_assert_cmphex(qtest_readl(qts, SP_RT(0)) & 0xff, ==, 0);
    qtest_quit(qts);
}

/*
 * SCFG global registers (workbook sheet 203 l.56-79): reset 0 (TARGET_L:
 * the "scfg-target-l" property, 0 on the am64-virt), writable bits only.
 */
static void test_scfg_global(void)
{
    QTestState *qts = sp_init();
    static const uint32_t mask[5] = {
        0xffffffff, 0xffff, 0xffffffff, 0xffff, 0x1f,
    };

    for (int i = 0; i < 5; i++) {
        g_assert_cmphex(qtest_readl(qts, SP_SCFG_BASE + 4 * i), ==, 0);
        qtest_writel(qts, SP_SCFG_BASE + 4 * i, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, SP_SCFG_BASE + 4 * i), ==, mask[i]);
    }
    qtest_writeb(qts, SP_SCFG_BASE + 0x9, 0x12);
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_BASE + 0x8), ==, 0xffff12ff);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, SP_SCFG_BASE + 0x8), ==, 0);
    qtest_quit(qts);
}

/*
 * SCFG per thread (sheet 203 l.82-102): THREAD_CTL MAX_CNT 23:16 and
 * QUEUE 15:0 stored, DIR the model's; EVT_MAP reset 0xFFFFFFFF; DST 15:0.
 * RT (l.36-55): THR_CNT 7:0 R/W, STATUS MAX_CNT of an outbound thread
 * follows CTL MAX_CNT.
 */
static void test_scfg_thread_rt(void)
{
    QTestState *qts = sp_init();

    g_assert_cmphex(qtest_readl(qts, SP_CTRL(1)), ==, 0);   /* outbound */
    qtest_writel(qts, SP_CTRL(1), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(1)), ==, 0x00ffffff);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(0)), ==, SP_CTRL_DIR);
    qtest_writel(qts, SP_CTRL(0), 0x00050007);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(0)), ==, SP_CTRL_DIR | 0x50007);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(5) + 4), ==, 0xffffffff);
    qtest_writel(qts, SP_CTRL(5) + 4, 0x00120034);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(5) + 4), ==, 0x00120034);
    qtest_writel(qts, SP_CTRL(5) + 8, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(5) + 8), ==, 0xffff);

    g_assert_cmphex(qtest_readl(qts, SP_RT(3) + 4), ==, 0);
    qtest_writel(qts, SP_RT(3) + 4, 0x1234);
    g_assert_cmphex(qtest_readl(qts, SP_RT(3) + 4), ==, 0x34);
    qtest_writel(qts, SP_CTRL(1), 0x000a0000);
    g_assert_cmphex((qtest_readl(qts, SP_RT(1)) >> 16) & 0xff, ==, 0x0a);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(5) + 4), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SP_RT(3) + 4), ==, 0);
    qtest_quit(qts);
}

/*
 * The error state (TRM 10.2.6.2.6.5): writing an inbound thread sets RT
 * STATUS ERROR, data accesses are then ignored; writing ERROR 0 clears it.
 * A write to the private word 0 of an outbound thread is ignored
 * (10.2.6.2.2.2) and sets no error.
 */
static void test_error_state(void)
{
    QTestState *qts = sp_init();

    qtest_writel(qts, SP_TARGET(0) + 4, 0x1);           /* thread 0: in */
    g_assert_cmphex(qtest_readl(qts, SP_RT(0)) & (1u << 31), ==, 1u << 31);
    qtest_writel(qts, SP_RT(0), 1u << 31);              /* written 1: kept */
    g_assert_cmphex(qtest_readl(qts, SP_RT(0)) & (1u << 31), ==, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, SP_TARGET(0) + 8), ==, 0);
    qtest_writeb(qts, SP_RT(0) + 3, 0);
    g_assert_cmphex(qtest_readl(qts, SP_RT(0)) & (1u << 31), ==, 0);

    qtest_readl(qts, SP_TARGET(1) + 4);                 /* thread 1: out */
    g_assert_cmphex(qtest_readl(qts, SP_RT(1)) & (1u << 31), ==, 1u << 31);
    qtest_writel(qts, SP_RT(1), 0);
    qtest_writel(qts, SP_TARGET(1), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, SP_RT(1)) & (1u << 31), ==, 0);
    qtest_system_reset(qts);
    qtest_writel(qts, SP_TARGET(0) + 4, 0x1);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, SP_RT(0)) & (1u << 31), ==, 0);
    qtest_quit(qts);
}

/* J784S4: SCFG TARGET_L resets, sheet 203 l.65-66 and sheet 204 l.65. */
static void test_j784s4_target_l(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, 0x2a400008ULL), ==, 0x2b100000);
    g_assert_cmphex(qtest_readl(qts, 0x32800008ULL), ==, 0x38300000);
    g_assert_cmphex(qtest_readl(qts, 0x32800000ULL + 0x1004), ==,
                    0xffffffff);
    qtest_quit(qts);
}

/*
 * A non-empty "read-threads" list replaces the odd/even rule: only the
 * listed threads are firmware-to-host (J784S4 style: Linux reads thread 11
 * and writes thread 13). num-threads=64 still fits the 0x80000 regions.
 */
static void test_read_threads_list(void)
{
    QTestState *qts = qtest_init(
        "-machine am64-virt "
        "-global driver=ti.sec-proxy,property=num-threads,value=64 "
        "-global driver=ti.sec-proxy,property=read-threads,value=11");

    for (int t = 0; t < 64; t++) {
        uint32_t want = (t == 11) ? SP_CTRL_DIR : 0;

        g_assert_cmphex(qtest_readl(qts, SP_CTRL(t)), ==, want);
        g_assert_cmphex(qtest_readl(qts, SP_RT(t)) & SP_RT_DIR, ==,
                        (t == 11) ? SP_RT_DIR : 0);
    }
    /* Thread 13 is a host-write thread with 16 credits. */
    g_assert_cmphex(qtest_readl(qts, SP_RT(13)) & 0xff, ==, 16);
    /* Threads past the raised count are still bounded. */
    g_assert_cmphex(qtest_readl(qts, SP_RT(64)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SP_CTRL(64)), ==, 0);
    qtest_quit(qts);
}

/*
 * A DMSC rx or tx thread past the proxy's threads is a realize error, not
 * a thread that silently never answers: with 8 or 17 threads the AM64x
 * DMSC's client threads (up to 17) are out of range and QEMU stops at
 * start with the DMSC's message.
 */
static void check_bad_threads(const char *num, const char *msg)
{
    g_autofree char *g = g_strdup_printf(
        "driver=ti.sec-proxy,property=num-threads,value=%s", num);
    const char *argv[] = {
        getenv("QTEST_QEMU_BINARY"), "-machine", "am64-virt", "-global", g,
        "-display", "none", "-nodefaults", "-S", NULL,
    };
    g_autofree char *out = NULL, *err = NULL;
    g_autoptr(GError) gerr = NULL;
    int status;

    g_assert(argv[0]);
    g_assert(g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_DEFAULT, NULL,
                          NULL, &out, &err, &status, &gerr));
    g_assert_true(WIFEXITED(status) && WEXITSTATUS(status) != 0);
    if (!strstr(err, msg)) {
        g_printerr("stderr: %s\n", err);
    }
    g_assert_nonnull(strstr(err, msg));
}

static void test_dmsc_thread_past_proxy(void)
{
    check_bad_threads("8", "ti-dmsc: rx thread 9 / tx thread 8 past the "
                      "main proxy's 8 threads");
    check_bad_threads("17", "ti-dmsc: rx thread 17 / tx thread 16 past the "
                      "main proxy's 17 threads");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/ti-sec-proxy/dir-am64x-rule", test_dir_am64x_rule);
    qtest_add_func("/ti-sec-proxy/thread-out-of-range",
                   test_thread_out_of_range);
    qtest_add_func("/ti-sec-proxy/word-past-window", test_word_past_window);
    qtest_add_func("/ti-sec-proxy/read-threads-list", test_read_threads_list);
    qtest_add_func("/ti-sec-proxy/scfg-global", test_scfg_global);
    qtest_add_func("/ti-sec-proxy/scfg-thread-rt", test_scfg_thread_rt);
    qtest_add_func("/ti-sec-proxy/error-state", test_error_state);
    qtest_add_func("/ti-sec-proxy/j784s4-target-l", test_j784s4_target_l);
    qtest_add_func("/ti-sec-proxy/dmsc-thread-past-proxy",
                   test_dmsc_thread_past_proxy);

    return g_test_run();
}
