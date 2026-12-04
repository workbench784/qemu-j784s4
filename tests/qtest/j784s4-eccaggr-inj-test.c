/*
 * QTest: J784S4 ECC aggregator injection behaviours of TRM SPRUJ52E
 * 12.10.6 (TRM 12.10.6):
 *
 * - 12.10.6.2.7.1.3: on an inject-only wrapper the IP detects the
 *   injected error and may route it to an ESM event of its own. The A72
 *   clusters (TRM 6.2.2.9.3, 6.2.2.9.4 RAM IDs, 6.2.2.4.2 nINTERRIRQ;
 *   appendix sheet 2: A72SS0 ARM0_INTERRIRQ to ESM0 event 40, A72SS1
 *   ARM1_INTERRIRQ to 42).
 * - 12.10.6.3.2 ECC_ENABLE "Enable ECC generation" (model choice for what
 *   a row written without ECC reads as: HW-VERIFY in ti-k3-safety.c).
 * - 12.10.6.3.2 FORCE_SEC / FORCE_DED / FORCE_N_ROW apply to writes in
 *   write-through mode (which wrappers: the aggregator's "write-through"
 *   property, HW-VERIFY in ti-k3-safety.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

/* aggregator registers (TRM 12.10.6.2.2) */
#define EA_VECTOR       0x008
#define EA_SEC_STATUS   0x040
#define EA_SEC_EN_SET   0x080
#define EA_DED_STATUS   0x140
#define EA_DED_EN_SET   0x180
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)

/* endpoint registers (TRM 12.10.6.3) */
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT2    0x24
#define CTRL_ENABLE     0x01
#define CTRL_CHECK      0x02
#define CTRL_RMW        0x04
#define CTRL_FORCE_SEC  0x08
#define CTRL_FORCE_DED  0x10
#define CTRL_N_ROW      0x20
#define CTRL_ONCE       0x40
#define CTRL_RESET      0x187           /* ECC mode */
#define CTRL_RESET_IO   0x181           /* inject only */
#define IO_KEEP         0x180   /* CHECK_PARITY, CHECK_SVBUS_TIMEOUT */
#define IO_DED          (IO_KEEP | CTRL_FORCE_DED | CTRL_N_ROW | CTRL_ONCE)
#define IO_SEC          (IO_KEEP | CTRL_FORCE_SEC | CTRL_N_ROW | CTRL_ONCE)

#define MSRAM_AGGR      0x4070b000ULL   /* MCU_MSRAM_1MB0, endpoint 0 */
#define MSRAM           0x41c00000ULL   /* 64-bit rows */
#define A72SS0_CLUSTER  0x4d20010000ULL /* ..._A72SS0_COMMON_ECC_AGGR */
#define A72SS0_CORE0    0x4d20010400ULL
#define A72SS1_CORE1    0x4d20020800ULL

/* ESM0 (TRM 12.10.2): events 32-63 are group 1 */
#define ESM0            0x00700000ULL
#define ESM_RAW1        (ESM0 + 0x420)
#define ESM_STS1        (ESM0 + 0x424)
#define EV40            (1u << 8)
#define EV42            (1u << 10)

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

static uint32_t svbus_read(QTestState *qts, uint64_t b, uint32_t ep,
                           uint32_t off)
{
    wr(qts, b + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        if (rd(qts, b + EA_VECTOR) & VEC_DONE) {
            return rd(qts, b + off);
        }
        qtest_clock_step(qts, 1000);
    }
    g_assert_not_reached();
}

static void svbus_write(QTestState *qts, uint64_t b, uint32_t ep,
                        uint32_t off, uint32_t v)
{
    wr(qts, b + EA_VECTOR, ep);
    wr(qts, b + off, v);
}

/*
 * 12.10.6.2.7.1.3, 12.10.6.2.7.4.3 step 5): an inject-only wrapper's
 * error is the IP's to detect. A72SS0's CLUSTER aggregator RAM 4 (L2
 * data): a FORCE_DED raises the cluster's nINTERRIRQ (ESM0 event 40), the
 * aggregator itself counts and flags nothing; ERROR_ONCE clears the force
 * bit. A FORCE_SEC is corrected inside the A72: no event. RAM 28 (L2
 * dirty, not in Table 6-4's list): no event. A CORE aggregator's L1
 * D-cache data RAM (8) of A72SS1: event 42; its L1 D-cache tag (16): none.
 */
static void test_inject_only_ip(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = A72SS0_CLUSTER;

    g_assert_cmphex(rd(qts, ESM_RAW1) & (EV40 | EV42), ==, 0);
    wr(qts, b + EA_SEC_EN_SET, 0x10);
    wr(qts, b + EA_DED_EN_SET, 0x10);
    g_assert_cmphex(svbus_read(qts, b, 4, EP_CTRL), ==, CTRL_RESET_IO);

    svbus_write(qts, b, 4, EP_CTRL, IO_DED);
    g_assert_cmphex(rd(qts, ESM_RAW1) & (EV40 | EV42), ==, EV40);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 0x10, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 0x10, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 4, EP_ERR_STAT1), ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 4, EP_CTRL) & ~CTRL_N_ROW, ==,
                    IO_KEEP | CTRL_ONCE);   /* FORCE_DED cleared */
    wr(qts, ESM_STS1, EV40);                    /* ESM: write 1 clears */
    g_assert_cmphex(rd(qts, ESM_RAW1) & EV40, ==, 0);

    /* single-bit: corrected in the A72, no event */
    svbus_write(qts, b, 4, EP_CTRL, IO_SEC);
    g_assert_cmphex(rd(qts, ESM_RAW1) & EV40, ==, 0);
    /* L2 dirty RAM: not one Table 6-4 names */
    svbus_write(qts, b, 28, EP_CTRL, IO_DED);
    g_assert_cmphex(rd(qts, ESM_RAW1) & EV40, ==, 0);
    /* CORE0's L1 D-cache data RAM: the same cluster's event */
    svbus_write(qts, A72SS0_CORE0, 8, EP_CTRL, IO_DED);
    g_assert_cmphex(rd(qts, ESM_RAW1) & (EV40 | EV42), ==, EV40);

    /* A72SS1 CORE1: L1 D-cache data to event 42, tag RAM nothing */
    svbus_write(qts, A72SS1_CORE1, 16, EP_CTRL, IO_DED);
    g_assert_cmphex(rd(qts, ESM_RAW1) & EV42, ==, 0);
    svbus_write(qts, A72SS1_CORE1, 15, EP_CTRL, IO_DED);
    g_assert_cmphex(rd(qts, ESM_RAW1) & EV42, ==, EV42);
    qtest_quit(qts);
}

/*
 * 12.10.6.3.2 (ECC_ENABLE "Enable ECC generation"; the note: ECC is
 * bypassed when ECC_ENABLE and ECC_CHECK are both 0): on the MCU MSRAM a
 * row whose data changes while ECC_ENABLE is 0 keeps the old data's ECC;
 * a read with ECC_CHECK on reports it (model: DED, data as stored). A row
 * rewritten with its own data, and reads with the check off, report
 * nothing; a write with ECC_ENABLE 1 makes the row good again.
 */
static void test_ecc_enable(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = MSRAM_AGGR;

    wr(qts, MSRAM + 0x100, 0x11111111);         /* row 20h */
    wr(qts, MSRAM + 0x200, 0x44444444);         /* row 40h */
    wr(qts, b + EA_DED_EN_SET, 1);
    wr(qts, b + EA_SEC_EN_SET, 1);

    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET & ~CTRL_ENABLE);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_CTRL), ==, 0x186);
    wr(qts, MSRAM + 0x100, 0x22222222);         /* no ECC generated */
    wr(qts, MSRAM + 0x200, 0x44444444);         /* same data: ECC holds */
    /* the check on, generation still off: the stale row is seen */
    g_assert_cmphex(rd(qts, MSRAM + 0x200), ==, 0x44444444);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x22222222);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 1);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT1) & 0xc, ==, 0x4);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT2), ==, 0x20);
    svbus_write(qts, b, 0, EP_ERR_STAT1, 3u << 10);     /* CLR_ECC_DED */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);

    /* both off: ECC bypassed, nothing reported */
    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET & ~(CTRL_ENABLE | CTRL_CHECK));
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x22222222);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);

    /* back to reset: the row still holds no ECC of its data */
    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET);
    rd(qts, MSRAM + 0x104);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 1);
    svbus_write(qts, b, 0, EP_ERR_STAT1, 3u << 10);
    /* rewritten with generation on: good again */
    wr(qts, MSRAM + 0x100, 0x33333333);
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x33333333);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT1) & 0xf, ==, 0);
    qtest_quit(qts);
}

/*
 * ENABLE_RMW (TRM 12.10.6.2.7.4.3 field table, 12.10.6.3.2 note): with
 * read-modify-write disabled ECC detection and correction no longer work,
 * and once it is enabled again the RAM must be rewritten to correct the
 * ECC codes. The MCU MSRAM (64-bit rows): a 32-bit write with ENABLE_RMW
 * 0 leaves its row without the ECC of its data, which no read reports
 * while ENABLE_RMW is 0; with ENABLE_RMW 1 again a read reports it (DED,
 * ECC_ERR_STAT2 the row) until the row is rewritten. A full 64-bit write
 * with ENABLE_RMW 0 gives the row its ECC.
 */
static void test_enable_rmw(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = MSRAM_AGGR;

    wr(qts, b + EA_DED_EN_SET, 1);
    wr(qts, b + EA_SEC_EN_SET, 1);
    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET & ~CTRL_RMW);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_CTRL), ==, 0x183);
    wr(qts, MSRAM + 0x100, 0x22222222);         /* row 20h: partial */
    qtest_writeq(qts, MSRAM + 0x200, 0x5555555566666666ULL);  /* row 40h */
    /* detection off while ENABLE_RMW is 0 */
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x22222222);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);

    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET);
    g_assert_cmphex(qtest_readq(qts, MSRAM + 0x200), ==,
                    0x5555555566666666ULL);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    rd(qts, MSRAM + 0x104);                     /* the stale row */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 1);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT1) & 0xc, ==, 0x4);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT2), ==, 0x20);
    svbus_write(qts, b, 0, EP_ERR_STAT1, 3u << 10);     /* CLR_ECC_DED */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    /* rewritten with read-modify-write on: good again */
    wr(qts, MSRAM + 0x100, 0x33333333);
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x33333333);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT1) & 0xf, ==, 0);
    qtest_quit(qts);
}

/*
 * 12.10.6.3.2, 12.10.6.2.7.4.3 field table): in write-through mode a
 * write to the armed row is an access that takes the error. With the
 * aggregators' "write-through" property on, the MCU MSRAM's FORCE_SEC
 * with ERROR_ONCE on row 20h is reported by a write of the row (SEC
 * status, ECC_ERR_STAT2 the row, the force bit cleared) and the data is
 * stored as written; FORCE_DED with FORCE_N_ROW on any written row.
 * Without the property (every instance's default) a write takes nothing
 * and the next read does.
 */
static void test_write_through(void)
{
    QTestState *qts = qtest_init(MACHINE
                                 " -global ti-k3-ecc-aggr.write-through=on");
    uint64_t b = MSRAM_AGGR;

    wr(qts, b + EA_SEC_EN_SET, 1);
    wr(qts, b + EA_DED_EN_SET, 1);
    svbus_write(qts, b, 0, EP_ERR_CTRL1, 0x20);
    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET | CTRL_FORCE_SEC | CTRL_ONCE);
    wr(qts, MSRAM + 0x108, 0x55555555);         /* row 21h: not armed */
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);
    wr(qts, MSRAM + 0x100, 0x66666666);         /* row 20h */
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 1);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT2), ==, 0x20);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_CTRL), ==,
                    CTRL_RESET | CTRL_ONCE);
    svbus_write(qts, b, 0, EP_ERR_STAT1, 3u << 8);      /* CLR_ECC_SEC */
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x66666666);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);

    svbus_write(qts, b, 0, EP_CTRL,
                CTRL_RESET | CTRL_FORCE_DED | CTRL_N_ROW | CTRL_ONCE);
    wr(qts, MSRAM + 0x400, 0x77777777);         /* row 80h */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 1);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_ERR_STAT2), ==, 0x80);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_CTRL) & CTRL_FORCE_DED, ==, 0);
    qtest_quit(qts);

    /* the default: reads only */
    qts = qtest_init(MACHINE);
    wr(qts, b + EA_SEC_EN_SET, 1);
    svbus_write(qts, b, 0, EP_ERR_CTRL1, 0x20);
    svbus_write(qts, b, 0, EP_CTRL, CTRL_RESET | CTRL_FORCE_SEC | CTRL_ONCE);
    wr(qts, MSRAM + 0x100, 0x66666666);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 0, EP_CTRL), ==,
                    CTRL_RESET | CTRL_FORCE_SEC | CTRL_ONCE);
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x66666666);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-eccaggr-inj/inject-only-ip", test_inject_only_ip);
    qtest_add_func("/j784s4-eccaggr-inj/ecc-enable", test_ecc_enable);
    qtest_add_func("/j784s4-eccaggr-inj/write-through", test_write_through);
    qtest_add_func("/j784s4-eccaggr-inj/enable-rmw", test_enable_rmw);
    return g_test_run();
}
