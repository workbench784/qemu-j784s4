/*
 * QTest: J784S4 behaviours of several small blocks that had no
 * case yet.
 *
 * Expectations from TI's documents only:
 *  - TRM SPRUJ52E 6.4.2.6 Table 6-113 (the C71x DSP ECC aggregator's RAM
 *    IDs 0-18), 12.10.6.2.2 / 12.10.6.2.3 (aggregator registers, serial
 *    read through ECC_VECTOR: RAM ID 10:0, RD_SVBUS 15, RD_SVBUS_ADDRESS
 *    23:16, RD_SVBUS_DONE 24); register workbook
 *    J784S4_Registers_Public_20250808 sheets 53-56 (C71SS0-3 ECC_AGGR at
 *    0x4D20050000 + 0x10000 k: REV 66A02A01h, STAT 13h);
 *  - TRM 3.2.4.2.1 (region firewall: CONTROL ENABLE/LOCK/BACKGROUND/
 *    CACHE_MODE, 4 KB granular START/END, the exception notification
 *    set by PEND_SET, cleared by PEND_CLEAR, either bit reading its
 *    state); workbook sheet 29 (FW_MAIN_FW at 0x45043800, 2 regions, and
 *    0x45043C00, 8 regions: fields and resets), sheets 41 and 42
 *    (L2PIPE_FW_MAIN_GLB at 0x45BC2000 + 0x800 k, MDMA_FW_MAIN_GLB at
 *    0x45BC2400 + 0x800 k for C71SS0-3: pid 66084101h, the rest 0h);
 *  - TRM 7.2.1 and 7.2.2.4 (spinlock: one command at a time, each
 *    processed fully before the next; a read of a free lock returns 0 and
 *    takes it, of a taken lock 1; writing 0 frees it, writing 1 does
 *    nothing); workbook sheet 204 (NAVSS0_SPINLOCK_0 at 0x30E00000,
 *    SYSTATUS 14h: NUM_LOCKS 31:24 = 8, IN_USE bit n for locks
 *    32n..32n+31; LOCK_REG_y at 800h + 4y).
 *
 * A check where the model is at odds with TI's document ends the case in
 * g_test_incomplete("model: ...") so the suite stays green while the
 * disagreement stays visible.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm"

/* C71SS ECC aggregators (sheets 53-56) */
#define C71_EA(k)       (0x4d20050000ULL + 0x10000ULL * (k))
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_REV_C71      0x66a02a01u
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)
#define EP_CTRL         0x14            /* endpoint register, 12.10.6.3 */
#define C71_RAM_IDS     19              /* Table 6-113: RAM IDs 0-18 */

/* C71SS firewalls (sheet 29) */
#define FW270           0x45043800ULL   /* 2 regions */
#define FW271           0x45043c00ULL   /* 8 regions */
#define FW_REG(b, i, o) ((b) + 0x20 * (i) + (o))
#define FW_CONTROL      0x00
#define FW_PERM0        0x04
#define FW_START_L      0x10
#define FW_START_H      0x14
#define FW_END_L        0x18
#define FW_END_H        0x1c
#define FW_LOCK         (1u << 4)

/* their exception loggers (sheets 41, 42) */
#define GLB_L2PIPE(k)   (0x45bc2000ULL + 0x800 * (k))
#define GLB_MDMA(k)     (0x45bc2400ULL + 0x800 * (k))
#define GLB_PID         0x00
#define GLB_DEST_ID     0x04
#define GLB_LOG_CTRL    0x20
#define GLB_HEADER0     0x24
#define GLB_PEND_SET    0x40
#define GLB_PEND_CLR    0x44
#define GLB_PID_C71     0x66084101u

/* NAVSS0_SPINLOCK_0 (sheet 204) */
#define HS              0x30e00000ULL
#define HS_SYSTATUS     0x14
#define HS_LOCK(y)      (0x800 + 4 * (y))
#define HS_NUM_LOCKS_8  0x08000000u

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

/* 12.10.6.2.3: a serial read of endpoint @ep's register at @off */
static bool svbus_read(QTestState *qts, uint64_t b, uint32_t ep,
                       uint32_t off, uint32_t *val)
{
    wr(qts, b + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        uint32_t v = rd(qts, b + EA_VECTOR);

        if (v & VEC_DONE) {
            g_assert_cmphex(v & 0x7ff, ==, ep);
            *val = rd(qts, b + off);
            return true;
        }
        qtest_clock_step(qts, 1000);
    }
    return false;
}

/*
 * TRM 6.4: each C71SS has its own ECC aggregator (four, at
 * the sheet 53-56 bases) whose RAM IDs are Table 6-113's: STAT gives 19
 * RAMs (IDs 0-18), and every RAM ID the table names an endpoint for (all
 * but the reserved 4 and 5) answers a serial read (RD_SVBUS_DONE, the
 * VECTOR's RAM ID kept). Reserved IDs are not read: TI does not say what
 * they answer.
 */
static void test_c71ss_ecc_aggr(void)
{
    QTestState *qts = qtest_init(MACHINE);

    for (int k = 0; k < 4; k++) {
        uint64_t b = C71_EA(k);

        g_test_message("C71SS%d ECC_AGGR @0x%" PRIx64, k, b);
        g_assert_cmphex(rd(qts, b + EA_REV), ==, EA_REV_C71);
        g_assert_cmphex(rd(qts, b + EA_STAT) & 0x7ff, ==, C71_RAM_IDS);
        g_assert_cmphex(rd(qts, b + EA_VECTOR), ==, 0);
        for (uint32_t ep = 0; ep < C71_RAM_IDS; ep++) {
            uint32_t v;

            if (ep == 4 || ep == 5) {
                continue;
            }
            g_assert_true(svbus_read(qts, b, ep, EP_CTRL, &v));
        }
    }
    qtest_quit(qts);
}

/*
 * TRM 6.4 (TRM 3.2.4.2.1, sheet 29): the C71SS region
 * firewall registers FW_MAIN_FW (2 regions at 0x45043800, 8 at
 * 0x45043C00) reset to 0 but END_ADDRESS_L FFFh; START/END are 4 KB
 * granular (START bits 11:0 read 0, END bits 11:0 read FFFh), the _H
 * words hold address bits 47:32 (15:0); PERMISSION_0 23:0 and CONTROL
 * CACHE_MODE, BACKGROUND, LOCK, ENABLE are R/W; once LOCK is set the
 * region's registers cannot be changed.
 */
static void test_c71ss_fw_regions(void)
{
    static const struct {
        uint64_t base;
        int regions;
    } fw[] = { { FW270, 2 }, { FW271, 8 } };
    QTestState *qts = qtest_init(MACHINE);

    for (int f = 0; f < ARRAY_SIZE(fw); f++) {
        for (int i = 0; i < fw[f].regions; i++) {
            uint64_t b = fw[f].base;

            g_assert_cmphex(rd(qts, FW_REG(b, i, FW_CONTROL)), ==, 0);
            g_assert_cmphex(rd(qts, FW_REG(b, i, FW_PERM0)), ==, 0);
            g_assert_cmphex(rd(qts, FW_REG(b, i, FW_START_L)), ==, 0);
            g_assert_cmphex(rd(qts, FW_REG(b, i, FW_START_H)), ==, 0);
            g_assert_cmphex(rd(qts, FW_REG(b, i, FW_END_L)), ==, 0xfff);
            g_assert_cmphex(rd(qts, FW_REG(b, i, FW_END_H)), ==, 0);
        }
    }

    /* the last region of the 8-region firewall (C71SS3's initiator side) */
    wr(qts, FW_REG(FW271, 7, FW_START_L), 0xffffffff);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_START_L)), ==, 0xfffff000);
    wr(qts, FW_REG(FW271, 7, FW_START_H), 0xffffffff);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_START_H)), ==, 0xffff);
    wr(qts, FW_REG(FW271, 7, FW_END_L), 0);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_END_L)), ==, 0xfff);
    wr(qts, FW_REG(FW271, 7, FW_END_H), 0xffffffff);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_END_H)), ==, 0xffff);
    wr(qts, FW_REG(FW271, 7, FW_PERM0), 0xffffffff);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_PERM0)), ==, 0x00ffffff);
    wr(qts, FW_REG(FW271, 7, FW_CONTROL), 0x30a);   /* CACHE, BG, enable */
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_CONTROL)), ==, 0x30a);
    wr(qts, FW_REG(FW271, 7, FW_CONTROL), 0);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_CONTROL)), ==, 0);

    /* LOCK: the region's configuration cannot be changed any more */
    wr(qts, FW_REG(FW271, 7, FW_START_L), 0x12345000);
    wr(qts, FW_REG(FW271, 7, FW_CONTROL), FW_LOCK);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_CONTROL)), ==, FW_LOCK);
    wr(qts, FW_REG(FW271, 7, FW_START_L), 0x54321000);
    wr(qts, FW_REG(FW271, 7, FW_PERM0), 0);
    wr(qts, FW_REG(FW271, 7, FW_CONTROL), 0);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_START_L)), ==, 0x12345000);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_PERM0)), ==, 0x00ffffff);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 7, FW_CONTROL)), ==, FW_LOCK);
    /* another region of the same firewall is not locked */
    wr(qts, FW_REG(FW271, 6, FW_START_L), 0x54321000);
    g_assert_cmphex(rd(qts, FW_REG(FW271, 6, FW_START_L)), ==, 0x54321000);
    qtest_quit(qts);
}

/*
 * TRM 6.4 (TRM 3.2.4.2.1, sheets 41/42): each C71SS's two
 * exception loggers (L2PIPE and MDMA _GLB) start with nothing logged and
 * the notification low; PEND_SET sets the notification, PEND_CLEAR clears
 * it, and either bit reads its state; logging control and destination ID
 * keep what is written.
 */
static void test_c71ss_fw_glb_pend(void)
{
    QTestState *qts = qtest_init(MACHINE);

    for (int k = 0; k < 4; k++) {
        uint64_t g[2] = { GLB_L2PIPE(k), GLB_MDMA(k) };

        for (int j = 0; j < 2; j++) {
            uint64_t b = g[j];

            g_test_message("C71SS%d %s _GLB @0x%" PRIx64, k,
                           j ? "MDMA" : "L2PIPE", b);
            for (uint32_t o = GLB_DEST_ID; o <= GLB_PEND_CLR; o += 4) {
                if (o == 0x08 || (o > 0x08 && o < GLB_LOG_CTRL) ||
                    o == 0x3c) {
                    continue;               /* no register there */
                }
                g_assert_cmphex(rd(qts, b + o), ==, 0);
            }
            wr(qts, b + GLB_PEND_SET, 1);
            g_assert_cmphex(rd(qts, b + GLB_PEND_SET), ==, 1);
            g_assert_cmphex(rd(qts, b + GLB_PEND_CLR), ==, 1);
            wr(qts, b + GLB_PEND_SET, 0);           /* W1TS: 0 no effect */
            g_assert_cmphex(rd(qts, b + GLB_PEND_SET), ==, 1);
            wr(qts, b + GLB_PEND_CLR, 1);
            g_assert_cmphex(rd(qts, b + GLB_PEND_SET), ==, 0);
            g_assert_cmphex(rd(qts, b + GLB_PEND_CLR), ==, 0);
            wr(qts, b + GLB_LOG_CTRL, 1);           /* DISABLE_F */
            g_assert_cmphex(rd(qts, b + GLB_LOG_CTRL), ==, 1);
            wr(qts, b + GLB_LOG_CTRL, 0);
            wr(qts, b + GLB_DEST_ID, 0x3c);
            g_assert_cmphex(rd(qts, b + GLB_DEST_ID), ==, 0x3c);
            g_assert_cmphex(rd(qts, b + GLB_HEADER0), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * Sheets 41/42: the pid of all eight C71SS exception loggers is
 * 66084101h (each sheet lists the C71SS0-3 instances with one reset).
 */
static void test_c71ss_fw_glb_pid(void)
{
    QTestState *qts = qtest_init(MACHINE);

    for (int k = 0; k < 4; k++) {
        /* read-only: a write leaves it */
        wr(qts, GLB_L2PIPE(k) + GLB_PID, 0);
        wr(qts, GLB_MDMA(k) + GLB_PID, 0);
        g_assert_cmphex(rd(qts, GLB_L2PIPE(k) + GLB_PID), ==, GLB_PID_C71);
        g_assert_cmphex(rd(qts, GLB_MDMA(k) + GLB_PID), ==, GLB_PID_C71);
    }
    qtest_quit(qts);
}

/*
 * TRM 7.2.2.4, 7.2.1: the spinlock takes one command at
 * a time and finishes it before the next: commands to locks of different
 * IN_USE groups, interleaved, each see the previous one's effect at
 * once (the test-and-set of a read, the free of a write of 0, the
 * SYSTATUS IN_USE flags after each). Two masters racing cannot be made
 * from qtest; this shows the command-by-command order.
 */
static void test_spinlock_one_command(void)
{
    static const int y[] = { 3, 77, 255 };          /* groups 0, 2, 7 */
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8);
    /* take all three, one read each, interleaved with status reads */
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[0])), ==, 0);
    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8 | 0x01);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[1])), ==, 0);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[0])), ==, 1);
    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8 | 0x05);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[2])), ==, 0);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[1])), ==, 1);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[2])), ==, 1);
    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8 | 0x85);

    /* free the middle one; the next read of it takes it again at once */
    wr(qts, HS + HS_LOCK(y[1]), 0);
    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8 | 0x81);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[1])), ==, 0);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[1])), ==, 1);
    /* a write of 1 changes nothing; a write of 0 then a read: free, taken */
    wr(qts, HS + HS_LOCK(y[0]), 1);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[0])), ==, 1);
    wr(qts, HS + HS_LOCK(y[0]), 0);
    g_assert_cmpuint(rd(qts, HS + HS_LOCK(y[0])), ==, 0);
    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8 | 0x85);
    for (int i = 0; i < ARRAY_SIZE(y); i++) {
        wr(qts, HS + HS_LOCK(y[i]), 0);
    }
    g_assert_cmphex(rd(qts, HS + HS_SYSTATUS), ==, HS_NUM_LOCKS_8);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-misc-doc-behav/c71ss/ecc-aggr-ram-ids",
                   test_c71ss_ecc_aggr);
    qtest_add_func("/j784s4-misc-doc-behav/c71ss/fw-regions",
                   test_c71ss_fw_regions);
    qtest_add_func("/j784s4-misc-doc-behav/c71ss/fw-glb-pend",
                   test_c71ss_fw_glb_pend);
    qtest_add_func("/j784s4-misc-doc-behav/c71ss/fw-glb-pid",
                   test_c71ss_fw_glb_pid);
    qtest_add_func("/j784s4-misc-doc-behav/spinlock/one-command-at-a-time",
                   test_spinlock_one_command);
    return g_test_run();
}
