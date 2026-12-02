/*
 * QTest: the j784s4-evm DMSC queues TISCI requests sent back to back
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TF-A's PSCI CPU_OFF sends its messages without waiting for an answer
 * (flags 0); for the last core of a cluster nine: WAIT_PROC_BOOT_STATUS
 * (WFI), the core's put, SET_CTRL AINACTS, SET_CTRL L2FLUSHREQ, WAIT
 * L2F_DONE, SET_CTRL clear L2FLUSHREQ, SET_CTRL ACINACTM, WAIT
 * STANDBYWFIL2 and the cluster's put (TF-A e0c4d3903b
 * plat/ti/k3/common/k3_psci.c l.116-191; J784S4 processors from 32,
 * core devices from 202, cluster devices from 198, board_def.h). Before
 * each message it waits for a credit on its write thread (drivers/ti/ipc/
 * sec_proxy.c l.135-147). Before the per-client queue, a message that
 * arrived before the DMSC's bottom half ran overwrote the one before:
 * a lost put left the core
 * running and the next CPU_ON did nothing.
 *
 * qtest_burst() sends a group of commands in one transmission, so QEMU
 * runs them without its main loop (the DMSC's bottom half) in between,
 * up to the 1024 bytes the qtest server reads at a time.
 *
 * cpu-off-burst: CPU_ON of processor 39 (cpu7, device 209, the last core
 * of cluster 1, device 199); the nine CPU_OFF messages in two bursts
 * (credits checked before each, as TF-A does); then CPU_ON at a second
 * vector must run code there (proof that the put stopped the core).
 * overflow: completing more messages than the thread's depth (10 for
 * TF-A's thread 2, TISCI J784S4 sec_proxy.html): each completion with no
 * credit is not sent (the thread stays in write mode with the message in
 * its buffer, TRM SPRUJ52E 10.2.6.2.6.1), with a LOG_GUEST_ERROR line.
 *
 * The answers pile up on the secure proxy's read thread, which queues
 * them up to its depth (30 for TF-A's thread 1, TI's: PDK
 * tisci_sec_proxy_j784s4.h TISCI_SEC_PROXY_A72_0_READ_RESPONSE_NUM_MESSAGES
 * 30U; before, it held one message and each answer overwrote the one
 * before). The requests go in bursts of at most the write thread's depth
 * (10), each drained before the next, as TF-A waits for credits:
 * read-queue: thirty VERSION requests; the thread counts thirty answers,
 * read back in order, the count going down by one each.
 * read-overflow: thirty-two answers for a depth of 30: the first thirty
 * stay, in order, the last two are dropped with a LOG_GUEST_ERROR line
 * each.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define FIT                 "tests/qtest/tispl-mini.itb"
#define SP_TARGET(t)        ((uint64_t)0x32c00000 + (t) * 0x1000)
#define SP_RT(t)            ((uint64_t)0x32400000 + (t) * 0x1000)
#define MSG_BYTES           60

#define AOP                 (1u << 1)
#define ACK                 (1u << 1)

#define VERSION             0x0002
#define SET_DEVICE          0x0200
#define PROC_REQUEST        0xc000
#define SET_CONFIG          0xc100
#define SET_CTRL            0xc101
#define GET_STATUS          0xc400
#define WAIT_PROC_BOOT      0xc401

#define DEV_ON              2
#define DEV_AUTO_OFF        0
#define CTRL_ACINACTM       0x001
#define CTRL_AINACTS        0x002
#define CTRL_L2FLUSHREQ     0x100
#define ST_WFI              0x02
#define ST_L2F_DONE         0x10
#define ST_STANDBYWFIL2     0x20

#define PROC                39
#define DEV                 209
#define CLUSTER_DEV         199

#define TFA_REQ             2
#define TFA_ANS             1
#define TFA_DEPTH           10
#define TFA_ANS_DEPTH       30
#define SKIP                4   /* TF-A's secure header word */
#define HOST                10

#define CPU0_ENTRY          0x70000000ULL
#define VEC1                0x70010000ULL
#define VEC2                0x70020000ULL
#define MARKER_OFF          20

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type, uint32_t flags)
{
    static uint8_t seq;
    Msg m = { { 0 } };
    uint8_t *h = &m.b[SKIP];

    stw_le_p(&h[0], type);
    h[2] = HOST;
    h[3] = ++seq;
    stl_le_p(&h[4], flags);
    return m;
}

static uint8_t *pl(Msg *m)
{
    return &m->b[SKIP + 8];
}

static Msg proc_m(uint16_t type, uint32_t flags)
{
    Msg m = msg(type, flags);

    pl(&m)[0] = PROC;
    return m;
}

static Msg config_m(uint64_t bv)
{
    Msg m = proc_m(SET_CONFIG, AOP);

    stl_le_p(pl(&m) + 1, (uint32_t)bv);
    stl_le_p(pl(&m) + 5, bv >> 32);
    return m;
}

static Msg ctrl_m(uint32_t flags, uint32_t set, uint32_t clr)
{
    Msg m = proc_m(SET_CTRL, flags);

    stl_le_p(pl(&m) + 1, set);
    stl_le_p(pl(&m) + 5, clr);
    return m;
}

static Msg device_m(uint32_t flags, uint32_t dev, uint8_t state)
{
    Msg m = msg(SET_DEVICE, flags);

    stl_le_p(pl(&m), dev);
    pl(&m)[8] = state;
    return m;
}

static Msg wait_m(uint32_t flags, uint32_t set_all)
{
    Msg m = proc_m(WAIT_PROC_BOOT, flags);

    stl_le_p(pl(&m) + 5, set_all);
    return m;
}

/* One qtest "write" of the 15 words; the access to word 15 commits. */
static void append_write(GString *cmds, const Msg *m)
{
    g_string_append_printf(cmds, "write 0x%" PRIx64 " 0x%x 0x",
                           SP_TARGET(TFA_REQ) + 4, MSG_BYTES);
    for (int i = 0; i < MSG_BYTES; i++) {
        g_string_append_printf(cmds, "%02x", m->b[i]);
    }
    g_string_append_c(cmds, '\n');
}

static uint32_t credits(QTestState *qts)
{
    return qtest_readl(qts, SP_RT(TFA_REQ)) & 0xff;
}

/* Wait for the bottom half to take every queued request. */
static void wait_drained(QTestState *qts)
{
    for (int i = 0; i < 500 && credits(qts) != TFA_DEPTH; i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(credits(qts), ==, TFA_DEPTH);
}

/* A request with AOP, one at a time; returns the ACK bit. */
static bool sci_send(QTestState *qts, const Msg *req)
{
    g_autoptr(GString) cmds = g_string_new(NULL);
    Msg r;
    int i;

    append_write(cmds, req);
    qtest_burst(qts, cmds->str, NULL);
    for (i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(TFA_ANS)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TFA_ANS)) & 0xff, >, 0);
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TFA_ANS) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[SKIP]), ==, lduw_le_p(&req->b[SKIP]));
    g_assert_cmpuint(r.b[SKIP + 3], ==, req->b[SKIP + 3]);
    return ldl_le_p(&r.b[SKIP + 4]) & ACK;
}

/* adr x0, marker; movz w1, #val; str w1, [x0]; wfi; b .-4; marker: 0 */
static void put_code(QTestState *qts, uint64_t at, uint16_t val)
{
    qtest_writel(qts, at + 0, 0x100000a0);
    qtest_writel(qts, at + 4, 0x52800001 | ((uint32_t)val << 5));
    qtest_writel(qts, at + 8, 0xb9000001);
    qtest_writel(qts, at + 12, 0xd503207f);
    qtest_writel(qts, at + 16, 0x17ffffff);
    qtest_writel(qts, at + MARKER_OFF, 0);
}

static bool poll_marker(QTestState *qts, uint64_t at, uint32_t val)
{
    for (int i = 0; i < 500; i++) {
        if (qtest_readl(qts, at + MARKER_OFF) == val) {
            return true;
        }
        g_usleep(10 * 1000);
    }
    return false;
}

static void drain_answers(QTestState *qts)
{
    while (qtest_readl(qts, SP_RT(TFA_ANS)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TFA_ANS) + 0x3c);
    }
}

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,tispl=" FIT
                                  " -accel tcg -S %s", extra);

    /* CPU 0 waits in WFI at TF-A's entry. */
    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    put_code(qts, VEC1, 0x1234);
    put_code(qts, VEC2, 0x5678);
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    drain_answers(qts);
    return qts;
}

/* TF-A's CPU_ON: PROC_REQUEST, SET_CONFIG, SET_CTRL, SET_DEVICE ON. */
static void cpu_on(QTestState *qts, uint64_t vec)
{
    Msg m = proc_m(PROC_REQUEST, AOP);

    g_assert_true(sci_send(qts, &m));
    m = config_m(vec);
    g_assert_true(sci_send(qts, &m));
    m = ctrl_m(AOP, 0, CTRL_L2FLUSHREQ | CTRL_AINACTS | CTRL_ACINACTM);
    g_assert_true(sci_send(qts, &m));
    m = device_m(AOP, DEV, DEV_ON);
    g_assert_true(sci_send(qts, &m));
}

static void test_cpu_off_burst(void)
{
    QTestState *qts = start("");
    const Msg off[] = {
        wait_m(0, ST_WFI),
        device_m(0, DEV, DEV_AUTO_OFF),
        ctrl_m(0, CTRL_AINACTS, 0),
        ctrl_m(0, CTRL_L2FLUSHREQ, 0),
        wait_m(0, ST_L2F_DONE),
        ctrl_m(0, 0, CTRL_L2FLUSHREQ),
        ctrl_m(0, CTRL_ACINACTM, 0),
        wait_m(0, ST_STANDBYWFIL2),
        device_m(0, CLUSTER_DEV, DEV_AUTO_OFF),
    };
    g_autoptr(GString) cmds = g_string_new(NULL);
    uint64_t vals[8];
    int i;

    cpu_on(qts, VEC1);
    g_assert_true(poll_marker(qts, VEC1, 0x1234));

    /* Six messages and a credit read in one burst: two credits left. */
    g_assert_cmpuint(credits(qts), ==, TFA_DEPTH);
    for (i = 0; i < 6; i++) {
        append_write(cmds, &off[i]);
    }
    g_string_append_printf(cmds, "readl 0x%" PRIx64 "\n", SP_RT(TFA_REQ));
    qtest_burst(qts, cmds->str, vals);
    g_assert_cmpuint(vals[6] & 0xff, ==, TFA_DEPTH - 6);

    /* The other three, after waiting for three credits. */
    for (i = 0; i < 500 && credits(qts) < 3; i++) {
        g_usleep(10 * 1000);
    }
    g_string_truncate(cmds, 0);
    for (i = 6; i < 9; i++) {
        append_write(cmds, &off[i]);
    }
    qtest_burst(qts, cmds->str, NULL);
    wait_drained(qts);

    /* No message asked for an answer. */
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TFA_ANS)) & 0xff, ==, 0);

    /* The put stopped the core: CPU_ON at VEC2 runs the code there. */
    cpu_on(qts, VEC2);
    g_assert_true(poll_marker(qts, VEC2, 0x5678));
    qtest_quit(qts);
}

static void test_overflow(void)
{
    g_autofree char *log = NULL;
    g_autofree char *out = NULL;
    g_autofree char *arg = NULL;
    g_autoptr(GString) cmds = g_string_new(NULL);
    g_autoptr(GError) err = NULL;
    const char *needle = "message completed with no credit";
    Msg m = ctrl_m(0, 0, 0);
    uint64_t vals[TFA_DEPTH + 3];
    QTestState *qts;
    int fd, n = 0;
    const char *p;

    fd = g_file_open_tmp("j784s4-dmsc-queue-XXXXXX.log", &log, &err);
    g_assert_no_error(err);
    close(fd);
    arg = g_strdup_printf("-d guest_errors -D %s", log);
    qts = start(arg);

    /* The message's words once; then each write of word 15 completes it. */
    for (int i = 0; i < MSG_BYTES / 4 - 1; i++) {
        qtest_writel(qts, SP_TARGET(TFA_REQ) + 4 + 4 * i,
                     ldl_le_p(&m.b[4 * i]));
    }
    for (int i = 0; i < TFA_DEPTH + 2; i++) {
        g_string_append_printf(cmds, "writel 0x%" PRIx64 " 0x%x\n",
                               SP_TARGET(TFA_REQ) + 0x3c,
                               ldl_le_p(&m.b[MSG_BYTES - 4]));
    }
    g_string_append_printf(cmds, "readl 0x%" PRIx64 "\n", SP_RT(TFA_REQ));
    qtest_burst(qts, cmds->str, vals);
    g_assert_cmpuint(vals[TFA_DEPTH + 2] & 0xff, ==, 0);
    wait_drained(qts);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &out, NULL, &err));
    g_assert_no_error(err);
    for (p = out; (p = strstr(p, needle)); p++) {
        n++;
    }
    g_assert_cmpint(n, ==, 2);
    unlink(log);
}

static uint32_t answers(QTestState *qts)
{
    return qtest_readl(qts, SP_RT(TFA_ANS)) & 0xff;
}

/*
 * Commit n VERSION requests (AOP) in bursts of at most TFA_DEPTH, each
 * drained before the next; their seqs in seqs[].
 */
static void version_burst(QTestState *qts, int n, uint8_t *seqs)
{
    for (int done = 0; done < n;) {
        g_autoptr(GString) cmds = g_string_new(NULL);
        int k = MIN(n - done, TFA_DEPTH);

        for (int i = 0; i < k; i++) {
            Msg m = msg(VERSION, AOP);

            seqs[done + i] = m.b[SKIP + 3];
            append_write(cmds, &m);
        }
        qtest_burst(qts, cmds->str, NULL);
        wait_drained(qts);
        done += k;
    }
}

/* Read the n queued answers: in order of seqs[], the count one less each. */
static void read_answers(QTestState *qts, int n, const uint8_t *seqs)
{
    for (int i = 0; i < n; i++) {
        uint8_t r[MSG_BYTES];

        g_assert_cmpuint(answers(qts), ==, n - i);
        for (int w = 0; w < MSG_BYTES / 4; w++) {
            stl_le_p(&r[4 * w],
                     qtest_readl(qts, SP_TARGET(TFA_ANS) + 4 + 4 * w));
        }
        g_assert_cmphex(lduw_le_p(&r[SKIP]), ==, VERSION);
        g_assert_cmpuint(r[SKIP + 3], ==, seqs[i]);
        g_assert_true(ldl_le_p(&r[SKIP + 4]) & ACK);
    }
    g_assert_cmpuint(answers(qts), ==, 0);
}

static void wait_answers(QTestState *qts, uint32_t n)
{
    for (int i = 0; i < 500 && answers(qts) < n; i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(answers(qts), ==, n);
}

static void test_read_queue(void)
{
    QTestState *qts = start("");
    uint8_t seqs[TFA_ANS_DEPTH];

    /* A full write thread's answers fit. */
    version_burst(qts, TFA_DEPTH, seqs);
    wait_answers(qts, TFA_DEPTH);
    read_answers(qts, TFA_DEPTH, seqs);

    version_burst(qts, TFA_ANS_DEPTH, seqs);
    wait_answers(qts, TFA_ANS_DEPTH);
    read_answers(qts, TFA_ANS_DEPTH, seqs);

    /* The thread is usable again: one more round trip. */
    version_burst(qts, 1, seqs);
    wait_answers(qts, 1);
    read_answers(qts, 1, seqs);
    qtest_quit(qts);
}

static void test_read_overflow(void)
{
    g_autofree char *log = NULL;
    g_autofree char *out = NULL;
    g_autofree char *arg = NULL;
    g_autoptr(GError) err = NULL;
    const char *needle = "read thread 1 full";
    uint8_t seqs[TFA_ANS_DEPTH + 2];
    QTestState *qts;
    int fd, n = 0;
    const char *p;

    fd = g_file_open_tmp("j784s4-sp-read-XXXXXX.log", &log, &err);
    g_assert_no_error(err);
    close(fd);
    arg = g_strdup_printf("-d guest_errors -D %s", log);
    qts = start(arg);

    version_burst(qts, TFA_ANS_DEPTH, seqs);
    wait_answers(qts, TFA_ANS_DEPTH);
    /* Two more while the thread is full: answered, and dropped. */
    version_burst(qts, 2, &seqs[TFA_ANS_DEPTH]);
    g_assert_cmpuint(answers(qts), ==, TFA_ANS_DEPTH);
    read_answers(qts, TFA_ANS_DEPTH, seqs);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &out, NULL, &err));
    g_assert_no_error(err);
    for (p = out; (p = strstr(p, needle)); p++) {
        n++;
    }
    g_assert_cmpint(n, ==, 2);
    unlink(log);
}

/*
 * The A72 hosts' other write threads (TI PDK j784s4 tisci_sec_proxy.h
 * l.179-259): TF-A's low priority 3 (mainline TF-A v2.16.0 sends there,
 * ti_sci_transport.h l.21-22) and OP-TEE's 8, both secure framing, and
 * Linux's high priority 12, plain framing; each is answered on its host's
 * response thread, and the write thread's credits are its depth (20, 20,
 * 2). Before, nothing read 3, 8 and 12: mainline TF-A timed out on every
 * TISCI call and its PSCI CPU_ON failed.
 */
static void test_a72_write_threads(void)
{
    static const struct {
        uint16_t req, ans;
        uint8_t host, skip;
        uint32_t depth;
    } t[] = {
        { 3, 1, 10, 4, 20 }, { 8, 6, 11, 4, 20 }, { 12, 11, 12, 0, 2 },
    };
    QTestState *qts = start("");

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        uint8_t m[MSG_BYTES] = { 0 }, r[MSG_BYTES];
        uint8_t *h = &m[t[i].skip];
        int n;

        /* Leftovers (Linux's boot notification on 11) go first. */
        while (qtest_readl(qts, SP_RT(t[i].ans)) & 0xff) {
            qtest_readl(qts, SP_TARGET(t[i].ans) + 0x3c);
        }
        g_assert_cmpuint(qtest_readl(qts, SP_RT(t[i].req)) & 0xff, ==,
                         t[i].depth);
        stw_le_p(&h[0], VERSION);
        h[2] = t[i].host;
        h[3] = 0x40 + i;
        stl_le_p(&h[4], AOP);
        for (int w = 0; w < MSG_BYTES / 4; w++) {
            qtest_writel(qts, SP_TARGET(t[i].req) + 4 + 4 * w,
                         ldl_le_p(&m[4 * w]));
        }
        for (n = 0; n < 500 && !(qtest_readl(qts, SP_RT(t[i].ans)) & 0xff);
             n++) {
            g_usleep(10 * 1000);
        }
        g_assert_cmpuint(qtest_readl(qts, SP_RT(t[i].ans)) & 0xff, ==, 1);
        for (int w = 0; w < MSG_BYTES / 4; w++) {
            stl_le_p(&r[4 * w],
                     qtest_readl(qts, SP_TARGET(t[i].ans) + 4 + 4 * w));
        }
        g_assert_cmphex(lduw_le_p(&r[t[i].skip]), ==, VERSION);
        g_assert_cmpuint(r[t[i].skip + 3], ==, 0x40 + i);
        g_assert_true(ldl_le_p(&r[t[i].skip + 4]) & ACK);
        g_assert_cmpuint(qtest_readl(qts, SP_RT(t[i].ans)) & 0xff, ==, 0);
    }
    qtest_quit(qts);
}

/*
 * a72-read-threads: the read notify and read response threads of the
 * TISCI hosts A72_0 .. A72_8 (TI PDK tisci_sec_proxy_j784s4.h
 * TISCI_SEC_PROXY_A72_k_READ_*_THREAD_ID: 0/1, 5/6, ... 35/36, 80/81)
 * read as firmware-to-host threads (RT status DIR, bit 30, set, no
 * credits), and their write threads (k*5 + 2, + 3; 82, 83) as host-to-
 * firmware ones. Before, A72_8's 80 and 81 were write threads.
 */
static void test_a72_read_threads(void)
{
    static const uint32_t rd[] = {
        0, 1, 5, 6, 10, 11, 15, 16, 20, 21, 25, 26, 30, 31, 35, 36, 80, 81,
    };
    static const uint32_t wr[] = {
        2, 3, 7, 8, 12, 13, 17, 18, 22, 23, 27, 28, 32, 33, 37, 38, 82, 83,
    };
    QTestState *qts = start("");

    for (size_t i = 0; i < ARRAY_SIZE(rd); i++) {
        uint32_t st = qtest_readl(qts, SP_RT(rd[i]));

        g_assert_cmphex(st & 0x40000000, ==, 0x40000000);
        /* MAX_CNT: THREAD_CTL MAX_CNT, the thread's Number of Messages */
        g_assert_cmphex(st & 0x00ff0000, !=, 0);
    }
    for (size_t i = 0; i < ARRAY_SIZE(wr); i++) {
        g_assert_cmphex(qtest_readl(qts, SP_RT(wr[i])) & 0x40000000, ==, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-evm/dmsc/cpu-off-burst", test_cpu_off_burst);
        qtest_add_func("/j784s4-evm/dmsc/overflow", test_overflow);
        qtest_add_func("/j784s4-evm/sec-proxy/read-queue", test_read_queue);
        qtest_add_func("/j784s4-evm/sec-proxy/read-overflow",
                       test_read_overflow);
        qtest_add_func("/j784s4-evm/dmsc/a72-write-threads",
                       test_a72_write_threads);
        qtest_add_func("/j784s4-evm/sec-proxy/a72-read-threads",
                       test_a72_read_threads);
    }
    return g_test_run();
}
