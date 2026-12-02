/*
 * QTest for the PMSAv7 MPU of a Cortex-M3: region lookup with an aligned
 * and with a misaligned region base (MPU_RBAR), run on mps2-an385 under
 * TCG.
 *
 * The machine starts stopped (-S); the test pokes a small Thumb program
 * with its vector table to SSRAM1 at 0, and a parameter block to 0x200,
 * then resets the machine (the CPU takes its SP and PC from the table)
 * and lets it run. The program maps 0-0xffff (code, parameters, stack)
 * as region 0, programs region 1 from the parameters, turns the MPU on
 * (PRIVDEFENA off: an address outside every region faults) and stores
 * and loads three probe addresses. The MemManage fault escalates to
 * HardFault (SHCSR.MEMFAULTENA is 0); the handler flags the fault and
 * skips the 16-bit access. Results go back to the parameter block.
 *
 * "Software must ensure that the value written to the ADDR field aligns
 * with the size of the selected region" (Armv7-M ARM, DDI0403E.b, B3.5.8
 * MPU_RBAR), but the ValidateAddress() pseudocode (B3.5.3) compares only
 * address<31:lsbit> with base_address<31:lsbit>: the region covers the
 * size-aligned block that holds the base. QEMU does that, and logs a
 * guest error once, when MPU_RBAR or MPU_RASR is written with the region
 * enabled.
 *
 * The program was assembled with clang --target=armv7m-none-eabi
 * -mcpu=cortex-m3 from the instructions in the comments.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define PROG            0x40
#define PARAM           0x200
#define P_RBAR          (PARAM + 0x00)
#define P_RASR          (PARAM + 0x04)
#define P_ADDR(i)       (PARAM + 0x08 + 4 * (i))
#define P_DONE          (PARAM + 0x1c)
#define P_FAULT(i)      (PARAM + 0x20 + 8 * (i))
#define P_LOADED(i)     (PARAM + 0x24 + 8 * (i))
#define NPROBES         3
#define DONE            0xd0e

#define RASR_EN         1
#define RASR_AP_RW      (3 << 24)
#define RASR_64K        (RASR_AP_RW | (15 << 1) | RASR_EN)  /* 2^(15 + 1) */

static const uint32_t vectors[] = {
    0x00001000,     /* initial SP */
    0x00000041,     /* reset */
    0x000000b9,     /* NMI: hang */
    0x000000bb,     /* HardFault */
    0x000000b9,     /* MemManage: hang */
    0x000000b9,     /* BusFault: hang */
    0x000000b9,     /* UsageFault: hang */
    0x000000b9,     /* reserved */
};

static const uint16_t prog[] = {
    0xf240, 0x2900,  /* 0x40 reset: movw r9, #0x200: PARAM */
    0xf64e, 0x5890,  /* 0x44   movw r8, #0xed90 */
    0xf2ce, 0x0800,  /* 0x48   movt r8, #0xe000: MPU_TYPE */
    0x2000,          /* 0x4c   movs r0, #0 */
    0xf8c8, 0x0008,  /* 0x4e   str.w r0, [r8, #8]: MPU_RNR = 0 */
    0xf8c8, 0x000c,  /* 0x52   str.w r0, [r8, #12]: MPU_RBAR = 0 */
    0xf240, 0x001f,  /* 0x56   movw r0, #0x001f */
    0xf2c0, 0x3000,  /* 0x5a   movt r0, #0x0300 */
    0xf8c8, 0x0010,  /* 0x5e   str.w r0, [r8, #16]: MPU_RASR = 64K rw */
    0x2001,          /* 0x62   movs r0, #1 */
    0xf8c8, 0x0008,  /* 0x64   str.w r0, [r8, #8]: MPU_RNR = 1 */
    0xf8d9, 0x0000,  /* 0x68   ldr.w r0, [r9] */
    0xf8c8, 0x000c,  /* 0x6c   str.w r0, [r8, #12]: MPU_RBAR = P_RBAR */
    0xf8d9, 0x0004,  /* 0x70   ldr.w r0, [r9, #4] */
    0xf8c8, 0x0010,  /* 0x74   str.w r0, [r8, #16]: MPU_RASR = P_RASR */
    0x2001,          /* 0x78   movs r0, #1 */
    0xf8c8, 0x0004,  /* 0x7a   str.w r0, [r8, #4]: MPU_CTRL = ENABLE */
    0xf3bf, 0x8f4f,  /* 0x7e   dsb sy */
    0xf3bf, 0x8f6f,  /* 0x82   isb sy */
    0x2400,          /* 0x86   movs r4, #0 */
    0xf109, 0x0508,  /* 0x88   add.w r5, r9, #8: probe addresses */
    0xf109, 0x0620,  /* 0x8c   add.w r6, r9, #0x20: results */
    0xf855, 0x0b04,  /* 0x90 1: ldr r0, [r5], #4 */
    0xf04f, 0x0b00,  /* 0x94   mov.w r11, #0 */
    0x2200,          /* 0x98   movs r2, #0 */
    0xf080, 0x01a5,  /* 0x9a   eor r1, r0, #0xa5 */
    0x6001,          /* 0x9e   str r1, [r0] */
    0x6802,          /* 0xa0   ldr r2, [r0] */
    0xf846, 0xbb04,  /* 0xa2   str r11, [r6], #4: fault flag */
    0xf846, 0x2b04,  /* 0xa6   str r2, [r6], #4: value loaded */
    0x3401,          /* 0xaa   adds r4, #1 */
    0x2c03,          /* 0xac   cmp r4, #3 */
    0xd1ef,          /* 0xae   bne 1b */
    0xf640, 0x500e,  /* 0xb0   movw r0, #0xd0e */
    0xf8c9, 0x001c,  /* 0xb4   str.w r0, [r9, #0x1c]: done */
    0xe7fe,          /* 0xb8 hang: b hang */
    0xf04f, 0x0b01,  /* 0xba HardFault: mov.w r11, #1 */
    0x9806,          /* 0xbe   ldr r0, [sp, #24]: stacked PC */
    0x3002,          /* 0xc0   adds r0, #2: skip the access */
    0x9006,          /* 0xc2   str r0, [sp, #24] */
    0x4770,          /* 0xc4   bx lr */
};

/*
 * Run the program with region 1 = @rbar, @rasr and the probes @addr;
 * check each probe faults as @fault says, and return how many guest
 * error lines name MPU_RBAR[1].
 */
static int run_probes(uint32_t rbar, uint32_t rasr,
                      const uint32_t addr[NPROBES],
                      const bool fault[NPROBES])
{
    g_autofree char *log = NULL;
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    QTestState *qts;
    gint64 end;
    int fd, n = 0;

    fd = g_file_open_tmp("mps2-mpu-XXXXXX.log", &log, NULL);
    g_assert(fd >= 0);
    close(fd);

    qts = qtest_initf("-machine mps2-an385 -d guest_errors -D %s "
                      "-S -accel tcg", log);
    for (size_t i = 0; i < ARRAY_SIZE(vectors); i++) {
        qtest_writel(qts, 4 * i, vectors[i]);
    }
    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        qtest_writew(qts, PROG + 2 * i, prog[i]);
    }
    qtest_writel(qts, P_RBAR, rbar);
    qtest_writel(qts, P_RASR, rasr);
    for (int i = 0; i < NPROBES; i++) {
        qtest_writel(qts, P_ADDR(i), addr[i]);
        qtest_writel(qts, addr[i], 0);
    }
    /* The CPU read its SP and PC at power-on, before the table was here */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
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
        if (strstr(lines[i], "MPU_RBAR[1]")) {
            g_test_message("log: %s", lines[i]);
            n++;
        }
    }
    return n;
}

/* Aligned 64 KB region at 1 MB: inside works, either side faults. */
static void test_aligned(void)
{
    static const uint32_t addr[NPROBES] = {
        0x00100100, 0x00110000, 0x000ffff0,
    };
    static const bool fault[NPROBES] = { false, true, true };

    g_assert_cmpint(run_probes(0x00100000, RASR_64K, addr, fault), ==, 0);
}

/*
 * 64 KB region based at 0x00208000: it covers 0x00200000-0x0020ffff,
 * below the base too; 0x00210100, within 64 KB of the base but above
 * the aligned block, faults. Logged once, at the MPU_RASR write that
 * enables the region.
 */
static void test_misaligned(void)
{
    static const uint32_t addr[NPROBES] = {
        0x00200100, 0x0020c000, 0x00210100,
    };
    static const bool fault[NPROBES] = { false, false, true };

    g_assert_cmpint(run_probes(0x00208000, RASR_64K, addr, fault), ==, 1);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_accel("tcg") && qtest_has_machine("mps2-an385")) {
        qtest_add_func("/mps2-mpu/aligned", test_aligned);
        qtest_add_func("/mps2-mpu/misaligned", test_misaligned);
    }
    return g_test_run();
}
