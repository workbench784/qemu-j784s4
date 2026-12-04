/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: J784S4 A72 debug authentication from the compute cluster's
 * DBG_CFG words (TRM SPRUJ52E 13.3.12: the security manager may allow
 * non-invasive debug only; sheet 61: COMPUTE_CLUSTER0_CC_DBG_CFG at
 * 45900000h, COREPACp_COREc_DBG_CFG at 10h + 10h p + 4 c, DBGEN 3:0,
 * NIDEN 7:4, SPIDEN 11:8, SPNIDEN 15:12, reset Ah each).
 *
 * The fields are enabled only at Ah, as the R5F cores' SEC_MMR0 DBG_CFG.
 * DBGEN low makes the core ignore debug events; DBGEN and NIDEN both low
 * stop its PMU counters, the cycle counter too with PMCR.DP (Arm ARM DDI
 * 0487: event counting is prohibited while external non-invasive debug
 * is disabled). With NIDEN alone the core is in the non-invasive-only
 * mode: its counters count.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * A72 core 0 (COREPAC0 CORE0) runs the stub below from MSMC SRAM at EL3
 * under TCG. With PMCR.E and DP set and the cycle counter enabled, on
 * each new request word it stores the cycles PMCCNTR_EL0 counted over a
 * short loop, then the request. (Event counters 0-5 are not used: with
 * EL2 implemented and not enabled in Secure state, QEMU takes MDCR_EL2's
 * HPMN as 0 at EL3 and keeps them disabled.)
 * Its source (aarch64-linux-gnu-as, objcopy -O binary):
 *
 *   _start: movz x2, #0x7000, lsl #16
 *   movk x2, #0x2000              // mailbox
 *   mrs x3, mdcr_el3
 *   orr x3, x3, #0x20000          // SPME: count in Secure state
 *   msr mdcr_el3, x3
 *   mov x3, #0x21
 *   msr pmcr_el0, x3            // E, DP
 *   movz x3, #0x8000, lsl #16
 *   msr pmcntenset_el0, x3      // cycle counter
 *   isb
 *   mov w5, #0                    // last request served
 *   loop:   ldr w4, [x2, #4]       // request
 *   cmp w4, w5
 *   b.eq loop
 *   mov w5, w4
 *   isb
 *   mrs x6, pmccntr_el0
 *   mov x7, #0x4000
 *   spin:   subs x7, x7, #1
 *   b.ne spin
 *   isb
 *   mrs x3, pmccntr_el0
 *   sub x3, x3, x6
 *   str w3, [x2, #8]              // cycles counted
 *   dsb sy
 *   str w5, [x2, #12]             // done = request
 *   dsb sy
 *   b loop
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define STUB_BASE       0x70000000ULL   /* MSMC SRAM (TRM Table 2-1) */
#define MBOX            0x70002000ULL
#define MB_REQ          0x04
#define MB_COUNT        0x08
#define MB_DONE         0x0c

#define CC_DBG_CFG      0x45900000ULL   /* COMPUTE_CLUSTER0_CC_DBG_CFG */
#define CORE_DBG(p, c)  (CC_DBG_CFG + 0x10 + 0x10 * (p) + 4 * (c))

static const uint32_t stub_code[] = {
    0xd2ae0002, 0xf2840002, 0xd53e1323, 0xb26f0063, 0xd51e1323, 0xd2800423,
    0xd51b9c03, 0xd2b00003, 0xd51b9c23, 0xd5033fdf, 0x52800005, 0xb9400444,
    0x6b05009f, 0x54ffffc0, 0x2a0403e5, 0xd5033fdf, 0xd53b9d06, 0xd2880007,
    0xf10004e7, 0x54ffffe1, 0xd5033fdf, 0xd53b9d03, 0xcb060063, 0xb9000843,
    0xd5033f9f, 0xb9000c45, 0xd5033f9f, 0x17fffff0,
};
static char *stub_path;

/* one request to core 0: the cycles its PMU cycle counter counted */
static uint32_t cycles(QTestState *qts, uint32_t req)
{
    gint64 end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;

    qtest_writel(qts, MBOX + MB_REQ, req);
    while (qtest_readl(qts, MBOX + MB_DONE) != req) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(1000);
    }
    return qtest_readl(qts, MBOX + MB_COUNT);
}

/*
 * TRM 13.3.12: COREPAC0_CORE0_DBG_CFG gates A72 core 0's PMU counting
 * (cycle counter, PMCR.DP): it counts while DBGEN or NIDEN is Ah
 * (NIDEN alone: non-invasive debug only), stops with both off or at
 * any value but Ah; another core's word
 * and the MSMC word change nothing for core 0.
 */
static void test_dbg_cfg_pmu(void)
{
    static const struct {
        uint64_t reg;
        uint32_t cfg;
        bool counts;
    } c[] = {
        { CORE_DBG(0, 0), 0xaaaa, true },  /* reset: all enabled */
        { CORE_DBG(0, 0), 0xaaa0, true },  /* NIDEN only: non-invasive */
        { CORE_DBG(0, 0), 0xaa00, false },  /* DBGEN, NIDEN off */
        { CORE_DBG(0, 0), 0x000a, true },  /* DBGEN only */
        { CORE_DBG(0, 0), 0xaa55, false },  /* 5h: not Ah, off */
        { CORE_DBG(0, 0), 0xaa5a, true },  /* DBGEN Ah, NIDEN 5h */
        { CORE_DBG(0, 0), 0xaaaa, true },  /* enabled again */
        { CORE_DBG(0, 1), 0x0000, true },  /* core 1's word: not core 0's */
        { CORE_DBG(1, 0), 0x0000, true },  /* cluster 1 core 0's word */
        { CC_DBG_CFG, 0x0000, true },      /* the MSMC's word */
        { CORE_DBG(0, 0), 0x0000, false },  /* all off */
    };
    QTestState *qts;
    gint64 end;

    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)STUB_BASE);
    g_assert_cmphex(qtest_readl(qts, CORE_DBG(0, 0)), ==, 0xaaaa);
    /* the stub is up once it has served a first request */
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    qtest_writel(qts, MBOX + MB_REQ, 1);
    while (qtest_readl(qts, MBOX + MB_DONE) != 1) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    g_assert_cmpuint(qtest_readl(qts, MBOX + MB_COUNT), >, 0);

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        qtest_writel(qts, c[i].reg, c[i].cfg);
        g_assert_cmphex(qtest_readl(qts, c[i].reg), ==, c[i].cfg);
        if (c[i].counts) {
            g_assert_cmpuint(cycles(qts, 2 + i), >, 0);
        } else {
            g_assert_cmpuint(cycles(qts, 2 + i), ==, 0);
        }
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-a72-dbgauth-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, stub_code, sizeof(stub_code)) == sizeof(stub_code));
    close(fd);

    qtest_add_func("/j784s4-a72-dbgauth/dbg-cfg-pmu", test_dbg_cfg_pmu);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
