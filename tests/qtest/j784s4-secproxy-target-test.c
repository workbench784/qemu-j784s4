/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: 64-bit accesses to a thread's data in the J784S4 main secure
 * proxy's target data window (NAVSS0_SEC_PROXY_0, hw/misc/ti-sec-proxy.c;
 * TRM 10.2.6).
 *
 * TI's statement, TRM SPRUJ52E 10.2.6.2.2.3 (Completion Byte): the
 * completion byte is the final byte of the message; a byte, 32-bit or
 * 64-bit access may write it alike; a write is
 * complete, and the message sent, only when it is written, and a read is
 * complete only when it is read. The 8-, 16- and 32-bit accesses are
 * j784s4-secproxy-regs-test's completion-byte; this is the 64-bit one.
 *
 * The 64-bit accesses are made by an A72 (core 0 under TCG, the stub
 * below, at EL3 with the MMU off): a qtest readq/writeq never reaches the
 * device as one 64-bit access when the region's largest valid access is
 * smaller (the flat view splits it first), so it cannot show that the
 * window takes a 64-bit bus access; a core's load or store does.
 *
 * Threads (TISCI 12.02.03 J784S4 sec_proxy page,
 * hw/arm/ti-j784s4-secproxy.c.inc): A72_0 (host 10) sends on thread 3
 * (low_priority, 20 messages) and is answered on thread 1 (response).
 * A72_0 is the secure host: the stub runs at EL3, secure, and the boot
 * firewall over the target data (4720, TISCI 12.02.03 Firewall
 * Descriptions, hw/misc/ti-dmsc-j784s4-fwl.c.inc) opens threads 0-9 to
 * Priv ID 1 secure only and threads 10-39 to Priv ID 1 non-secure only,
 * so a secure core's access to A72_2's thread 13 takes an external abort
 * (code 6/7): the 60 s step timeout of this test at 316d20c6c0.
 * A72_0 is a Secure host (TISCI hosts.html): its messages, and the DMSC's
 * answers to it, carry the secure header word (integrity check, reserved)
 * before the TISCI header, so the request is word 1 the secure header,
 * word 2 the TISCI header, word 3 the flags; without it the DMSC read the
 * flags word as the header (host 0, no AOP) and never answered (the
 * wait_cur timeout of f391cf0fb8).
 *
 * The stub runs from MSMC SRAM (as j784s4-a72ss-doc-behav-test.c's), works
 * in four steps and waits before each for the test to write the step's
 * number to the mailbox (STEP); it writes the number back (DONE) when the
 * step's accesses are made. No assembler was used: the words are encoded
 * by hand from the Arm ARM (DDI 0487, C6.2: MOVZ/MOVK, LDR/STR immediate
 * unsigned offset, SUBS immediate, B.cond, WFI, B), one mnemonic a word:
 *
 *   _start: movz x2, #0x7000, lsl #16    // d2ae0002  mailbox 0x70002000
 *           movk x2, #0x2000             // f2840002
 *           movz x4, #0x32c0, lsl #16    // d2a65804  thread 3's data
 *           movk x4, #0x3000             // f2860004  0x32c03000
 *           movz x7, #0x32c0, lsl #16    // d2a65807  thread 1's data
 *           movk x7, #0x1000             // f2820007  0x32c01000
 *   w1:     ldr w5, [x2]                 // b9400045  STEP
 *           cmp w5, #1                   // 710004bf
 *           b.ne w1                      // 54ffffc1
 *           ldr x3, [x2, #0x20]          // f9401043  W12
 *           str x3, [x4, #0x30]          // f9001883  words 12, 13
 *           mov w6, #1                   // 52800026
 *           str w6, [x2, #8]             // b9000846  DONE
 *   w2:     ldr w5, [x2]                 // b9400045
 *           cmp w5, #2                   // 710008bf
 *           b.ne w2                      // 54ffffc1
 *           ldr x3, [x2, #0x28]          // f9401443  W14
 *           str x3, [x4, #0x38]          // f9001c83  words 14, 15: sends
 *           mov w6, #2                   // 52800046
 *           str w6, [x2, #8]             // b9000846
 *   w3:     ldr w5, [x2]                 // b9400045
 *           cmp w5, #3                   // 71000cbf
 *           b.ne w3                      // 54ffffc1
 *           ldr x3, [x7]                 // f94000e3  words 0, 1
 *           str x3, [x2, #0x30]          // f9001843  R0
 *           ldr x3, [x7, #0x30]          // f94018e3  words 12, 13
 *           str x3, [x2, #0x38]          // f9001c43  R12
 *           mov w6, #3                   // 52800066
 *           str w6, [x2, #8]             // b9000846
 *   w4:     ldr w5, [x2]                 // b9400045
 *           cmp w5, #4                   // 710010bf
 *           b.ne w4                      // 54ffffc1
 *           ldr x3, [x7, #0x38]          // f9401ce3  words 14, 15: takes
 *           str x3, [x2, #0x40]          // f9002043  R14
 *           mov w6, #4                   // 52800086
 *           str w6, [x2, #8]             // b9000846
 *   park:   wfi                          // d503207f
 *           b park                       // 17ffffff
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define RT              0x32400000ULL
#define TARGET          0x32c00000ULL
#define THR(t)          (0x1000ULL * (t))
#define STATUS(t)       (RT + THR(t))
#define ST_CUR(v)       ((v) & 0xff)

#define TX              3
#define RX              1
#define HOST            10
#define TX_CREDITS      20
#define MSG_VERSION     0x0002
#define FLAG_AOP        (1u << 1)
#define FLAG_ACK        (1u << 1)
#define SEQ             0x64u

/* the stub, at the start of MSMC SRAM (TRM Table 2-1), and its mailbox */
#define STUB_BASE       0x70000000ULL
#define MBOX            0x70002000ULL
#define MB_STEP         0x00
#define MB_DONE         0x08
#define MB_W12          0x20
#define MB_W14          0x28
#define MB_R0           0x30
#define MB_R12          0x38
#define MB_R14          0x40

/* what the core stores to words 12..15 of the request */
#define W12             0x0d0d0d0d0c0c0c0cULL
#define W14             0x0f0f0f0f0e0e0e0eULL

static const uint32_t stub_code[] = {
    0xd2ae0002, 0xf2840002, 0xd2a65804, 0xf2860004, 0xd2a65807, 0xf2820007,
    0xb9400045, 0x710004bf, 0x54ffffc1, 0xf9401043, 0xf9001883, 0x52800026,
    0xb9000846,
    0xb9400045, 0x710008bf, 0x54ffffc1, 0xf9401443, 0xf9001c83, 0x52800046,
    0xb9000846,
    0xb9400045, 0x71000cbf, 0x54ffffc1, 0xf94000e3, 0xf9001843, 0xf94018e3,
    0xf9001c43, 0x52800066, 0xb9000846,
    0xb9400045, 0x710010bf, 0x54ffffc1, 0xf9401ce3, 0xf9002043, 0x52800086,
    0xb9000846,
    0xd503207f, 0x17ffffff,
};
static char *stub_path;

/* Let the core make step @n's accesses; false if it never reports them. */
static bool step(QTestState *qts, uint32_t n)
{
    gint64 end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;

    qtest_writel(qts, MBOX + MB_STEP, n);
    while (qtest_readl(qts, MBOX + MB_DONE) != n) {
        if (g_get_monotonic_time() > end) {
            return false;
        }
        g_usleep(2000);
    }
    return true;
}

/* The clock runs by itself under TCG: wait for a thread's count. */
static bool wait_cur(QTestState *qts, uint64_t status, unsigned want)
{
    gint64 end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;

    while (ST_CUR(qtest_readl(qts, status)) != want) {
        if (g_get_monotonic_time() > end) {
            return false;
        }
        g_usleep(2000);
    }
    return true;
}

/* Read a word through the monitor's x (a debug access: no side effect) */
static uint32_t debug_readl(QTestState *qts, uint64_t addr)
{
    g_autofree char *out = qtest_hmp(qts, "x /1wx 0x%" PRIx64, addr);
    const char *p = strstr(out, ": 0x");

    g_assert_nonnull(p);
    return g_ascii_strtoull(p + 2, NULL, 16);
}

/*
 * TRM 10.2.6.2.2.3: a TISCI VERSION request from A72_0 (secure
 * framing: word 1 the secure header, 2 the TISCI header, 3 the flags):
 * words 1..11 by 32-bit writes, words 12..15 by two 64-bit stores of the
 * core. The store at 0x30 does not hold the completion byte and only stores its
 * data; the one at 0x38 holds it and sends the message: the DMSC answers
 * on thread 1. There a 64-bit load at 0 and at 0x30 returns the data and
 * leaves the message pending; the 64-bit load at 0x38 takes it.
 */
static void test_completion_64bit(void)
{
    QTestState *qts;
    uint64_t tx = TARGET + THR(TX), rx = TARGET + THR(RX);
    uint64_t r0;

    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)STUB_BASE);

    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(TX))), ==, TX_CREDITS);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    qtest_writel(qts, tx + 4, 0);                       /* secure header */
    qtest_writel(qts, tx + 8, MSG_VERSION | HOST << 16 | SEQ << 24);
    qtest_writel(qts, tx + 12, FLAG_AOP);
    for (int w = 4; w < 12; w++) {
        qtest_writel(qts, tx + 4 * w, 0);
    }
    qtest_writeq(qts, MBOX + MB_W12, W12);
    qtest_writeq(qts, MBOX + MB_W14, W14);

    /* 64-bit store below the completion byte: stored, not sent */
    g_assert_true(step(qts, 1));
    g_usleep(50000);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(TX))), ==, TX_CREDITS);
    g_assert_cmphex(debug_readl(qts, tx + 0x30), ==, (uint32_t)W12);
    g_assert_cmphex(debug_readl(qts, tx + 0x34), ==, W12 >> 32);

    /* 64-bit store holding the completion byte: sent, answered */
    g_assert_true(step(qts, 2));
    g_assert_true(wait_cur(qts, STATUS(RX), 1));
    g_assert_cmphex(debug_readl(qts, tx + 0x38), ==, (uint32_t)W14);
    g_assert_cmphex(debug_readl(qts, tx + 0x3c), ==, W14 >> 32);

    /* 64-bit loads below the completion byte: data, message kept */
    g_assert_true(step(qts, 3));
    r0 = qtest_readq(qts, MBOX + MB_R0);
    /* the answer: word 1 the secure header, 2 the TISCI header, 3 flags */
    g_assert_cmphex(qtest_readl(qts, rx + 8) & 0xffff, ==, MSG_VERSION);
    g_assert_cmphex(qtest_readl(qts, rx + 8) >> 24, ==, SEQ);
    g_assert_cmphex(qtest_readl(qts, rx + 12) & FLAG_ACK, ==, FLAG_ACK);
    g_assert_cmphex((uint32_t)r0, ==, qtest_readl(qts, rx));
    g_assert_cmphex(r0 >> 32, ==, qtest_readl(qts, rx + 4));
    g_assert_cmphex(qtest_readq(qts, MBOX + MB_R12), ==,
                    qtest_readl(qts, rx + 0x30) |
                    (uint64_t)qtest_readl(qts, rx + 0x34) << 32);
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 1);

    /* 64-bit load holding the completion byte: the message is taken */
    g_assert_true(step(qts, 4));
    g_assert_cmpuint(ST_CUR(qtest_readl(qts, STATUS(RX))), ==, 0);
    g_assert_cmphex(qtest_readl(qts, rx + 8), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-secproxy-target-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, stub_code, sizeof(stub_code)) == sizeof(stub_code));
    close(fd);

    qtest_add_func("/j784s4-secproxy-target/completion-64bit",
                   test_completion_64bit);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
