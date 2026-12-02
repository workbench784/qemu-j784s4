/*
 * QTest for the PMSAv7 MPU of a Cortex-R5: region lookup with an
 * aligned and with a misaligned region base (DRBAR), run on the RPU of
 * xlnx-zcu102 under TCG.
 *
 * The machine starts with rpu-cpu[0] as its boot CPU (-smp 6, the APUs
 * powered off) and stopped (-S); the test pokes a small ARM program to
 * the R5's high vectors in OCM (0xffff0000) and a parameter block to
 * 0xfffc0100, then lets it run. The program maps OCM as region 0,
 * programs region 1 from the parameters, turns the MPU on (background
 * region off: an address outside every region aborts) and stores and
 * loads three probe addresses. Its data abort handler flags the fault
 * and skips the access. Results go back to the parameter block.
 *
 * A DRBAR not aligned to the DRSR size is UNPREDICTABLE on the R profile;
 * QEMU ignores the base's low bits (the region covers the size-aligned
 * block that holds the base) and logs a guest error once, when DRBAR or
 * DRSR is written with the region enabled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define R5_VECTORS      0xffff0000
#define PARAM           0xfffc0100
#define P_DRBAR         (PARAM + 0x00)
#define P_DRSR          (PARAM + 0x04)
#define P_ADDR(i)       (PARAM + 0x08 + 4 * (i))
#define P_DONE          (PARAM + 0x1c)
#define P_FAULT(i)      (PARAM + 0x20 + 8 * (i))
#define P_LOADED(i)     (PARAM + 0x24 + 8 * (i))
#define NPROBES         3
#define DONE            0xd0e

#define DRSR_EN         1
#define DRSR_64K        ((15 << 1) | DRSR_EN)   /* 2^(15 + 1) bytes */

static const uint32_t prog[] = {
    0xea000006,     /* 0x00 reset: b reset */
    0xeafffffe,     /* 0x04 undef: b . */
    0xeafffffe,     /* 0x08 svc: b . */
    0xeafffffe,     /* 0x0c prefetch abort: b . */
    0xe3a0b001,     /* 0x10 data abort: mov r11, #1 */
    0xe25ef004,     /* 0x14   subs pc, lr, #4: skip the access */
    0xeafffffe,     /* 0x18 irq: b . */
    0xeafffffe,     /* 0x1c fiq: b . */
    0xe3009100,     /* reset: movw r9, #0x0100 */
    0xe34f9ffc,     /*   movt r9, #0xfffc: r9 = PARAM */
    0xe3a00000,     /*   mov r0, #0 */
    0xee060f12,     /*   mcr p15, 0, r0, c6, c2, 0: RGNR = 0 */
    0xe3000000,     /*   movw r0, #0 */
    0xe34f0ffc,     /*   movt r0, #0xfffc */
    0xee060f11,     /*   mcr p15, 0, r0, c6, c1, 0: DRBAR = OCM */
    0xe3a00c03,     /*   mov r0, #0x300 */
    0xee060f91,     /*   mcr p15, 0, r0, c6, c1, 4: DRACR = rw */
    0xe3a00023,     /*   mov r0, #0x23 */
    0xee060f51,     /*   mcr p15, 0, r0, c6, c1, 2: DRSR = 256 KB, on */
    0xe3a00001,     /*   mov r0, #1 */
    0xee060f12,     /*   mcr p15, 0, r0, c6, c2, 0: RGNR = 1 */
    0xe5990000,     /*   ldr r0, [r9, #0] */
    0xee060f11,     /*   mcr DRBAR = P_DRBAR */
    0xe3a00c03,     /*   mov r0, #0x300 */
    0xee060f91,     /*   mcr DRACR = rw */
    0xe5990004,     /*   ldr r0, [r9, #4] */
    0xee060f51,     /*   mcr DRSR = P_DRSR */
    0xee110f10,     /*   mrc p15, 0, r0, c1, c0, 0: SCTLR */
    0xe3800001,     /*   orr r0, r0, #1: M */
    0xf57ff04f,     /*   dsb */
    0xee010f10,     /*   mcr p15, 0, r0, c1, c0, 0 */
    0xf57ff06f,     /*   isb */
    0xe3a04000,     /*   mov r4, #0 */
    0xe2895008,     /*   add r5, r9, #8: probe addresses */
    0xe2896020,     /*   add r6, r9, #0x20: results */
    0xe4950004,     /* 1: ldr r0, [r5], #4 */
    0xe3a0b000,     /*   mov r11, #0 */
    0xe3a02000,     /*   mov r2, #0 */
    0xe22010a5,     /*   eor r1, r0, #0xa5 */
    0xe5801000,     /*   str r1, [r0] */
    0xe5902000,     /*   ldr r2, [r0] */
    0xe486b004,     /*   str r11, [r6], #4: fault flag */
    0xe4862004,     /*   str r2, [r6], #4: value loaded */
    0xe2844001,     /*   add r4, r4, #1 */
    0xe3540003,     /*   cmp r4, #3 */
    0x1afffff4,     /*   bne 1b */
    0xe3000d0e,     /*   movw r0, #0xd0e */
    0xe589001c,     /*   str r0, [r9, #0x1c]: done */
    0xeafffffe,     /*   b . */
};

/*
 * Run the program with region 1 = @drbar, @drsr and the probes @addr;
 * check each probe faults as @fault says, and return how many guest
 * error lines name DRBAR[1].
 */
static int run_probes(uint32_t drbar, uint32_t drsr,
                      const uint32_t addr[NPROBES],
                      const bool fault[NPROBES])
{
    g_autofree char *log = NULL;
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    QTestState *qts;
    gint64 end;
    int fd, n = 0;

    fd = g_file_open_tmp("rpu-mpu-XXXXXX.log", &log, NULL);
    g_assert(fd >= 0);
    close(fd);

    qts = qtest_initf("-machine xlnx-zcu102 -smp 6 "
                      "-global 'xlnx-zynqmp.boot-cpu=rpu-cpu[0]' "
                      "-d guest_errors -D %s -S -accel tcg", log);
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        qtest_writel(qts, R5_VECTORS + 4 * i, prog[i]);
    }
    qtest_writel(qts, P_DRBAR, drbar);
    qtest_writel(qts, P_DRSR, drsr);
    for (int i = 0; i < NPROBES; i++) {
        qtest_writel(qts, P_ADDR(i), addr[i]);
        qtest_writel(qts, addr[i], 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");

    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(qts, P_DONE) != DONE &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, P_DONE), ==, DONE);

    for (int i = 0; i < NPROBES; i++) {
        uint32_t want = fault[i] ? 0 : addr[i] ^ 0xa5;

        g_test_message("probe 0x%08" PRIx32 ": fault %" PRIu32
                       ", loaded 0x%" PRIx32, addr[i],
                       qtest_readl(qts, P_FAULT(i)),
                       qtest_readl(qts, P_LOADED(i)));
        g_assert_cmpuint(qtest_readl(qts, P_FAULT(i)), ==, fault[i]);
        g_assert_cmphex(qtest_readl(qts, P_LOADED(i)), ==, want);
        g_assert_cmphex(qtest_readl(qts, addr[i]), ==, want);
    }
    qtest_quit(qts);

    g_assert(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        if (strstr(lines[i], "DRBAR[1]")) {
            g_test_message("log: %s", lines[i]);
            n++;
        }
    }
    return n;
}

/* Aligned 64 KB region at 1 MB: inside works, either side aborts. */
static void test_aligned(void)
{
    static const uint32_t addr[NPROBES] = {
        0x00100100, 0x00110000, 0x000ffff0,
    };
    static const bool fault[NPROBES] = { false, true, true };

    g_assert_cmpint(run_probes(0x00100000, DRSR_64K, addr, fault), ==, 0);
}

/*
 * 64 KB region based at 0x00208000: it covers 0x00200000-0x0020ffff,
 * below the base too; 0x00210100, within 64 KB of the base but above
 * the aligned block, aborts. Logged once.
 */
static void test_misaligned(void)
{
    static const uint32_t addr[NPROBES] = {
        0x00200100, 0x0020c000, 0x00210100,
    };
    static const bool fault[NPROBES] = { false, false, true };

    g_assert_cmpint(run_probes(0x00208000, DRSR_64K, addr, fault), ==, 1);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_accel("tcg") && qtest_has_machine("xlnx-zcu102")) {
        qtest_add_func("/xlnx-zynqmp-rpu-mpu/aligned", test_aligned);
        qtest_add_func("/xlnx-zynqmp-rpu-mpu/misaligned", test_misaligned);
    }
    return g_test_run();
}
