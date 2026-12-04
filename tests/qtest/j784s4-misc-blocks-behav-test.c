/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: TI J784S4, cases for modelled behaviours of several blocks:
 *
 *  - the VPAC ECC aggregators' serial read (VECTOR, RD_SVBUS) and their
 *    own error counts (AGGR_ENABLE / AGGR_STATUS), sheet 248;
 *  - A72 monitor mode: six breakpoints, four watchpoints (TRM 13.4.2.1,
 *    13.4.2.2);
 *  - the OSPI configuration port takes 32-bit accesses only (TRM
 *    12.3.2.3.1.2);
 *  - any master may start an indirect access and move its data (TRM
 *    12.3.2.3.10.1, 12.3.2.3.10.2);
 *  - only the MAIN UARTs have DCD, RI, DTR, DSR; the MCU and WKUP ones CTS
 *    and RTS (TRM 12.1.6.1.1);
 *  - the DDRSS bridge does not time out in low power modes (TRM 8.2.3.1.8).
 *
 * The A72 case runs the stub below on core 0 from MSMC SRAM under TCG, as
 * j784s4-a72ss-doc-behav-test.c does. The core starts at EL3, where
 * AArch64 takes no breakpoint or watchpoint exception, so the stub drops
 * to non-secure EL1h with PSTATE.D clear and takes the exceptions there
 * (MDSCR_EL1 MDE and KDE). Its source (aarch64-linux-gnu-as, objcopy -O
 * binary; the handler is the synchronous vector for the current EL with
 * SP_ELx, VBAR_EL1 + 0x200 = stub + 0xa00):
 *
 *   _start: movz x2, #0x7000, lsl #16; movk x2, #0x2000   // mailbox
 *           mrs  x3, id_aa64dfr0_el1; str x3, [x2, #0x08]
 *           mov  x20, #0                  // events so far
 *           add  x21, x2, #0x100          // next record
 *           add  x24, x2, #0x80           // the word the next event is on
 *           mov  x23, #0x1111
 *           mov  x9, #0x401; msr scr_el3, x9              // NS, RW
 *           mov  x9, #0x80000000; msr hcr_el2, x9         // RW
 *           msr  mdcr_el3, xzr; msr mdcr_el2, xzr
 *           adr  x9, vectors; msr vbar_el1, x9
 *           mov  x9, #0x1c5; msr spsr_el3, x9             // EL1h, D clear
 *           adr  x9, el1; msr elr_el3, x9; isb; eret
 *   el1:    mrs  x3, CurrentEL; str x3, [x2, #0x60]
 *           msr  oslar_el1, xzr
 *           mov  x9, #0xa000; msr mdscr_el1, x9; isb      // MDE, KDE
 *           movz x9, #0x5a5c; movk x9, #0x1234, lsl #16   // the last pairs
 *           msr  dbgbvr5_el1, x9; mrs x10, dbgbvr5_el1; str x10, [x2, #0x18]
 *           movz x9, #0x6b68; movk x9, #0x4321, lsl #16
 *           msr  dbgwvr3_el1, x9; mrs x10, dbgwvr3_el1; str x10, [x2, #0x20]
 *           adr  x9, bp0; str x9, [x2, #0x28]             // breakpoint 0
 *           msr  dbgbvr0_el1, x9
 *           mov  x9, #0x1e7; msr dbgbcr0_el1, x9; isb     // E, EL1/0, BAS
 *   bp0:    str  x23, [x2, #0x80]
 *           add  x24, x2, #0x88                           // watchpoint 0
 *           adr  x9, wpt0; str x9, [x2, #0x30]
 *           msr  dbgwvr0_el1, x24
 *           mov  x9, #0x1ff7; msr dbgwcr0_el1, x9; isb    // E, store, BAS
 *           ldr  x10, [x2, #0x88]         // a load: no event
 *           str  x23, [x2, #0x80]         // a store beside it: no event
 *   wpt0:   str  x23, [x2, #0x88]
 *           add  x24, x2, #0x90                           // breakpoint 5
 *           adr  x9, bp5; str x9, [x2, #0x38]
 *           msr  dbgbvr5_el1, x9
 *           mov  x9, #0x1e7; msr dbgbcr5_el1, x9; isb
 *   bp5:    str  x23, [x2, #0x90]
 *           add  x24, x2, #0x98                           // watchpoint 3
 *           adr  x9, wpt3; str x9, [x2, #0x40]
 *           msr  dbgwvr3_el1, x24
 *           mov  x9, #0x1ff7; msr dbgwcr3_el1, x9; isb
 *   wpt3:   str  x23, [x2, #0x98]
 *           str  x20, [x2, #0x50]         // events so far: 4
 *           mov  x9, #0x2000; msr mdscr_el1, x9; isb      // MDE clear
 *           add  x24, x2, #0xa0
 *           adr  x9, bpx; str x9, [x2, #0x48]
 *           msr  dbgbvr0_el1, x9
 *           mov  x9, #0x1e7; msr dbgbcr0_el1, x9
 *           add  x9, x2, #0xa8; msr dbgwvr0_el1, x9
 *           mov  x9, #0x1ff7; msr dbgwcr0_el1, x9; isb
 *   bpx:    str  x23, [x2, #0xa0]         // neither fires
 *           str  x23, [x2, #0xa8]
 *           str  x20, [x2, #0x58]         // still 4
 *           add  x24, x2, #0xa8
 *           mov  x23, #0x2222
 *           adr  x9, wpy; str x9, [x2, #0x68]
 *           mov  x9, #0xa000; msr mdscr_el1, x9; isb      // MDE again
 *   wpy:    str  x23, [x2, #0xa8]         // the same watchpoint fires
 *           str  x20, [x2, #0x70]         // 5
 *           dsb  sy
 *           movz w6, #0xf00d; movk w6, #0x600d, lsl #16
 *           str  w6, [x2]; dsb sy                         // MAGIC
 *   park:   wfi; b park
 *           .org 0xa00
 *   sync:   mrs  x10, esr_el1; str x10, [x21]
 *           mrs  x10, elr_el1; str x10, [x21, #8]
 *           mrs  x10, far_el1; str x10, [x21, #16]
 *           ldr  x10, [x24]; str x10, [x21, #24]          // not yet stored
 *           add  x21, x21, #32
 *           add  x20, x20, #1; str x20, [x2, #0x10]
 *           msr  dbgbcr0_el1, xzr; msr dbgbcr5_el1, xzr   // step over
 *           msr  dbgwcr0_el1, xzr; msr dbgwcr3_el1, xzr
 *           isb; eret
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

/* ---- the firewall model's identity for qtest's own accesses ---- */

#define FWL_PATH        "/machine/soc/fwl"

static void who(QTestState *qts, int privid, bool secure, bool user)
{
    qtest_qom_set_bool(qts, FWL_PATH, "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '" FWL_PATH "', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, FWL_PATH, "other-secure", secure);
    qtest_qom_set_bool(qts, FWL_PATH, "other-user", user);
}

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/* ---- the VPAC ECC aggregators ---- */

#define ESM0            0x00700000ULL

#define EA_VECTOR       0x008
#define EA_RSV_SVBUS(o) (o)             /* 0x10-0x3B: the fetched register */
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c
#define VEC_RD_SVBUS    (1u << 15)
#define VEC_DONE        (1u << 24)
#define VEC_ADDR(a)     ((uint32_t)(a) << 16)
#define EP_REV          0x10
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_REV_VAL      0x66a49a02

/* the aggregators of a VPAC that sheet 248 gives: last endpoint, DED event */
static const struct {
    const char *name;
    uint64_t addr;
    uint32_t last;
    int ded;
} vpac_aggr[] = {
    { "vpac0_viss_ecc_aggr", 0x2a61000ULL, 92, 223 },
    { "vpac0_ldc_ecc_aggr", 0x2a63000ULL, 11, 227 },
    { "vpac1_viss_ecc_aggr", 0x2a65000ULL, 92, 275 },
    { "vpac1_ldc_ecc_aggr", 0x2a67000ULL, 11, 277 },
};

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

/* the level now: the raw bit latches, so clear it and read it again */
static bool esm_level(QTestState *q, int ev)
{
    qtest_writel(q, ESM0 + 0x404 + (ev / 32) * 0x20, 1u << (ev % 32));
    return esm_raw(q, ev);
}

/*
 * VECTOR selects an endpoint; RD_SVBUS with RD_SVBUS_ADDRESS reads
 * that endpoint's register serially, RD_SVBUS_DONE says it is done and the
 * word is read in the RESERVED_SVBUS window at its offset. (The model
 * clears DONE on any VECTOR write without RD_SVBUS.)
 */
static void test_vpac_ecc_svbus(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < ARRAY_SIZE(vpac_aggr); i++) {
        uint64_t b = vpac_aggr[i].addr;
        uint32_t ep = vpac_aggr[i].last;
        uint32_t val = 0x2a + i;

        g_test_message("%s endpoint %u", vpac_aggr[i].name, ep);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_REV)), ==, 0);

        qtest_writel(q, b + EA_VECTOR, ep | VEC_RD_SVBUS | VEC_ADDR(EP_REV));
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) &
                        (VEC_DONE | 0xff07ff), ==,
                        VEC_DONE | VEC_ADDR(EP_REV) | ep);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_REV)), ==,
                        EP_REV_VAL);
        /* an offset the read did not fetch */
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_ERR_CTRL1)), ==,
                        0);

        /* a write through the window: VECTOR without RD_SVBUS, then data */
        qtest_writel(q, b + EA_VECTOR, ep);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & VEC_DONE, ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & 0x7ff, ==, ep);
        qtest_writel(q, b + EP_ERR_CTRL1, val);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_ERR_CTRL1)), ==,
                        0);

        qtest_writel(q, b + EA_VECTOR,
                     ep | VEC_RD_SVBUS | VEC_ADDR(EP_ERR_CTRL1));
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & VEC_DONE, ==,
                        VEC_DONE);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_ERR_CTRL1)), ==,
                        val);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_REV)), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_CTRL)), ==, 0);

        /* endpoint 0 is another wrapper: its ERR_CTRL1 was not written */
        qtest_writel(q, b + EA_VECTOR,
                     0 | VEC_RD_SVBUS | VEC_ADDR(EP_ERR_CTRL1));
        g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) &
                        (VEC_DONE | 0xff07ff), ==,
                        VEC_DONE | VEC_ADDR(EP_ERR_CTRL1));
        g_assert_cmphex(qtest_readl(q, b + EA_RSV_SVBUS(EP_ERR_CTRL1)), ==,
                        0);
    }
    qtest_quit(q);
}

/*
 * AGGR_ENABLE_SET / _CLR for the parity (bit 0) and timeout (bit 1)
 * errors of the aggregator itself; AGGR_STATUS_SET counts a 2-bit field
 * up (PARITY 1:0, TIMEOUT 3:2), _CLR down. An enabled non-zero count
 * drives the aggregator's uncorrected output to its ESM0 event.
 */
static void test_vpac_ecc_aggr_status(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < ARRAY_SIZE(vpac_aggr); i++) {
        uint64_t b = vpac_aggr[i].addr;
        int ded = vpac_aggr[i].ded;

        g_test_message("%s -> ESM0 %d", vpac_aggr[i].name, ded);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        qtest_writel(q, b + EA_AGGR_ST_SET, 0x1);       /* PARITY +1 */
        qtest_writel(q, b + EA_AGGR_ST_SET, 0x5);       /* both +1 */
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x6);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 0x6);
        g_assert_false(esm_raw(q, ded));

        qtest_writel(q, b + EA_AGGR_EN_SET, 0x1);       /* PARITY */
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_CLR), ==, 0x1);
        g_assert_true(esm_raw(q, ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x5);
        g_assert_true(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x4);
        g_assert_false(esm_level(q, ded));
        /* PARITY is 0: one more decrement leaves it there */
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0x4);

        for (int k = 0; k < 4; k++) {                   /* saturates at 3 */
            qtest_writel(q, b + EA_AGGR_ST_SET, 0x4);
        }
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0xc);
        /* the TIMEOUT count is not enabled: nothing */
        g_assert_false(esm_level(q, ded));

        qtest_writel(q, b + EA_AGGR_EN_SET, 0x2);       /* TIMEOUT */
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0x3);
        g_assert_true(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_EN_CLR, 0x2);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0x1);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_CLR), ==, 0x1);
        g_assert_false(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_EN_SET, 0x2);
        g_assert_true(esm_level(q, ded));
        /* the count down to 0: the level goes with the third */
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x4);
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x4);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_CLR), ==, 0x4);
        g_assert_true(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_ST_CLR, 0x4);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_ST_SET), ==, 0);
        g_assert_false(esm_level(q, ded));
        qtest_writel(q, b + EA_AGGR_EN_CLR, 0x3);
        g_assert_cmphex(qtest_readl(q, b + EA_AGGR_EN_SET), ==, 0);
    }
    qtest_quit(q);
}

/* ---- A72 monitor mode ---- */

#define STUB_BASE       0x70000000ULL
#define STUB_SYNC       0xa00           /* VBAR_EL1 (stub + 0x800) + 0x200 */
#define MBOX            0x70002000ULL
#define MB_MAGIC        0x00
#define MB_DFR0         0x08
#define MB_COUNT        0x10
#define MB_BVR5         0x18
#define MB_WVR3         0x20
#define MB_PC_BP0       0x28
#define MB_PC_WP0       0x30
#define MB_PC_BP5       0x38
#define MB_PC_WP3       0x40
#define MB_PC_BPX       0x48
#define MB_COUNT_A      0x50            /* before the part with MDE clear */
#define MB_COUNT_B      0x58            /* after it */
#define MB_CURRENTEL    0x60
#define MB_PC_WPY       0x68
#define MB_COUNT_C      0x70
#define MB_DATA(n)      (0x80 + 8 * (n))
#define MB_REC(n)       (0x100 + 32 * (n))
#define REC_ESR         0
#define REC_ELR         8
#define REC_FAR         16
#define REC_DATA        24

#define EC_BREAKPOINT_SAME_EL   0x31
#define EC_WATCHPOINT_SAME_EL   0x35
#define ESR_WNR                 (1u << 6)

static const uint32_t dbg_main[] = {
    0xd2ae0002, 0xf2840002, 0xd5380503, 0xf9000443, 0xd2800014, 0x91040055,
    0x91020058, 0xd2822237, 0xd2808029, 0xd51e1109, 0xd2b00009, 0xd51c1109,
    0xd51e133f, 0xd51c113f, 0x10003e49, 0xd518c009, 0xd28038a9, 0xd51e4009,
    0x10000089, 0xd51e4029, 0xd5033fdf, 0xd69f03e0, 0xd5384243, 0xf9003043,
    0xd510109f, 0xd2940009, 0xd5100249, 0xd5033fdf, 0xd28b4b89, 0xf2a24689,
    0xd5100589, 0xd530058a, 0xf9000c4a, 0xd28d6d09, 0xf2a86429, 0xd51003c9,
    0xd53003ca, 0xf900104a, 0x100000c9, 0xf9001449, 0xd5100089, 0xd2803ce9,
    0xd51000a9, 0xd5033fdf, 0xf9004057, 0x91022058, 0x10000109, 0xf9001849,
    0xd51000d8, 0xd283fee9, 0xd51000e9, 0xd5033fdf, 0xf940444a, 0xf9004057,
    0xf9004457, 0x91024058, 0x100000c9, 0xf9001c49, 0xd5100589, 0xd2803ce9,
    0xd51005a9, 0xd5033fdf, 0xf9004857, 0x91026058, 0x100000c9, 0xf9002049,
    0xd51003d8, 0xd283fee9, 0xd51003e9, 0xd5033fdf, 0xf9004c57, 0xf9002854,
    0xd2840009, 0xd5100249, 0xd5033fdf, 0x91028058, 0x10000149, 0xf9002449,
    0xd5100089, 0xd2803ce9, 0xd51000a9, 0x9102a049, 0xd51000c9, 0xd283fee9,
    0xd51000e9, 0xd5033fdf, 0xf9005057, 0xf9005457, 0xf9002c54, 0x9102a058,
    0xd2844457, 0x100000a9, 0xf9003449, 0xd2940009, 0xd5100249, 0xd5033fdf,
    0xf9005457, 0xf9003854, 0xd5033f9f, 0x529e01a6, 0x72ac01a6, 0xb9000046,
    0xd5033f9f, 0xd503207f, 0x17ffffff,
};
static const uint32_t dbg_sync[] = {
    0xd538520a, 0xf90002aa, 0xd538402a, 0xf90006aa, 0xd538600a, 0xf9000aaa,
    0xf940030a, 0xf9000eaa, 0x910082b5, 0x91000694, 0xf9000854, 0xd51000bf,
    0xd51005bf, 0xd51000ff, 0xd51003ff, 0xd5033fdf, 0xd69f03e0,
};
/* the marked instructions' offsets in the stub */
#define OFF_BP0         0x0b0
#define OFF_WP0         0x0d8
#define OFF_BP5         0x0f8
#define OFF_WP3         0x118
#define OFF_BPX         0x158
#define OFF_WPY         0x180
QEMU_BUILD_BUG_ON(sizeof(dbg_main) > STUB_SYNC);

static char *stub_path;

static uint64_t mb(QTestState *qts, unsigned off)
{
    return qtest_readq(qts, MBOX + off);
}

static void check_event(QTestState *qts, int n, bool wp, unsigned pc_slot,
                        uint64_t pc_off, int data, uint64_t before)
{
    uint64_t esr = mb(qts, MB_REC(n) + REC_ESR);

    g_test_message("event %d: ESR 0x%" PRIx64 " ELR 0x%" PRIx64
                   " FAR 0x%" PRIx64, n, esr, mb(qts, MB_REC(n) + REC_ELR),
                   mb(qts, MB_REC(n) + REC_FAR));
    g_assert_cmphex(esr >> 26, ==, wp ? EC_WATCHPOINT_SAME_EL :
                                        EC_BREAKPOINT_SAME_EL);
    g_assert_cmphex(esr & 0x3f, ==, 0x22);              /* debug exception */
    g_assert_cmphex(mb(qts, pc_slot), ==, STUB_BASE + pc_off);
    g_assert_cmphex(mb(qts, MB_REC(n) + REC_ELR), ==, STUB_BASE + pc_off);
    if (wp) {
        g_assert_cmphex(esr & ESR_WNR, ==, ESR_WNR);
        g_assert_cmphex(mb(qts, MB_REC(n) + REC_FAR), ==,
                        MBOX + MB_DATA(data));
    }
    /* taken before the instruction's own store */
    g_assert_cmphex(mb(qts, MB_REC(n) + REC_DATA), ==, before);
}

/*
 * C1 (13.4.2.1, 13.4.2.2): six hardware breakpoints and four watchpoints
 * a core, used in monitor mode (the debug exceptions go to the software on
 * the core; halt mode is the debugger's, QEMU's gdbstub). ID_AA64DFR0_EL1
 * gives BRPs 5 and WRPs 3 (the numbers less one); the first and the last
 * pair of each act: a breakpoint is taken at the marked instruction before
 * it runs (ESR_EL1 EC 31h, ELR_EL1 its address), a watchpoint at a store
 * to the watched word before the store (EC 35h, WnR, FAR_EL1 the word's
 * address), not at a load of it or a store beside it. With MDSCR_EL1.MDE
 * clear neither fires; set again, the watchpoint left enabled does.
 */
static void test_a72_debug_monitor(void)
{
    QTestState *qts;
    uint64_t dfr0;
    gint64 end;

    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)STUB_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, MBOX + MB_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }

    dfr0 = mb(qts, MB_DFR0);
    g_assert_cmphex((dfr0 >> 12) & 0xf, ==, 5);         /* BRPs: six */
    g_assert_cmphex((dfr0 >> 20) & 0xf, ==, 3);         /* WRPs: four */
    g_assert_cmphex((mb(qts, MB_CURRENTEL) >> 2) & 3, ==, 1);
    /* the last pair's value registers hold what is written */
    g_assert_cmphex(mb(qts, MB_BVR5), ==, 0x12345a5c);
    g_assert_cmphex(mb(qts, MB_WVR3), ==, 0x43216b68);

    g_assert_cmpuint(mb(qts, MB_COUNT_A), ==, 4);
    check_event(qts, 0, false, MB_PC_BP0, OFF_BP0, 0, 0);
    check_event(qts, 1, true, MB_PC_WP0, OFF_WP0, 1, 0);
    check_event(qts, 2, false, MB_PC_BP5, OFF_BP5, 2, 0);
    check_event(qts, 3, true, MB_PC_WP3, OFF_WP3, 3, 0);
    /* stepped over: each marked store was done after its exception */
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(mb(qts, MB_DATA(n)), ==, 0x1111);
    }

    /* MDE clear: the breakpoint and the watchpoint set there are silent */
    g_assert_cmphex(mb(qts, MB_PC_BPX), ==, STUB_BASE + OFF_BPX);
    g_assert_cmpuint(mb(qts, MB_COUNT_B), ==, 4);
    g_assert_cmphex(mb(qts, MB_DATA(4)), ==, 0x1111);
    /* MDE set: the same watchpoint fires on the next store to its word */
    check_event(qts, 4, true, MB_PC_WPY, OFF_WPY, 5, 0x1111);
    g_assert_cmphex(mb(qts, MB_DATA(5)), ==, 0x2222);
    g_assert_cmpuint(mb(qts, MB_COUNT_C), ==, 5);
    g_assert_cmpuint(mb(qts, MB_COUNT), ==, 5);
    /* no sixth record */
    g_assert_cmphex(mb(qts, MB_REC(5) + REC_ESR), ==, 0);
    qtest_quit(qts);
}

/* ---- trm-12.3.2-ospi P15, P165 ---- */

#define OSPI0           0x47040000ULL
#define OSPI1           0x47050000ULL
#define OSPI1_DATA      0x700000000ULL

#define OSPI_DEV_DELAY  0x0c
#define OSPI_IRQ_STS    0x40
#define OSPI_IRQ_MASK   0x44
#define OSPI_IRD_CTRL   0x60
#define OSPI_IRD_START  0x68
#define OSPI_IRD_NUM    0x6c
#define OSPI_IWR_CTRL   0x70
#define OSPI_IWR_START  0x78
#define OSPI_IWR_NUM    0x7c
#define OSPI_I_OP_DONE  (1u << 2)
#define OSPI_I_ALL      0x000f7fff
#define OSPI_X_START    (1u << 0)
#define OSPI_X_STATUS   (1u << 2)
#define OSPI_X_DONE     (1u << 5)

static uint8_t pat(uint32_t i)
{
    return (uint8_t)(0x31 + i * 5 + (i >> 6));
}

static uint32_t patw(uint32_t i)
{
    return pat(i) | pat(i + 1) << 8 | pat(i + 2) << 16 |
           (uint32_t)pat(i + 3) << 24;
}

/*
 * P15 (12.3.2.3.1.2): the configuration port takes 32-bit accesses only;
 * software changes a byte or a halfword by reading the word, changing it
 * and writing the word. A byte or halfword write changes nothing of the
 * register (no partial update), on both controllers; the data port has no
 * such limit (a byte and a halfword read of the flash through OSPI1's).
 */
static void test_ospi_cfg_32bit_only(void)
{
    static const uint64_t base[] = { OSPI0, OSPI1 };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(base); i++) {
        uint64_t reg = base[i] + OSPI_DEV_DELAY;
        uint32_t v;

        g_test_message("OSPI%d", i);
        g_assert_cmphex(qtest_readl(q, reg), ==, 0);
        qtest_writel(q, reg, 0x11223344);
        g_assert_cmphex(qtest_readl(q, reg), ==, 0x11223344);

        for (int o = 0; o < 4; o++) {
            qtest_writeb(q, reg + o, 0xa5);
            g_assert_cmphex(qtest_readl(q, reg), ==, 0x11223344);
        }
        qtest_writew(q, reg, 0xbbcc);
        g_assert_cmphex(qtest_readl(q, reg), ==, 0x11223344);
        qtest_writew(q, reg + 2, 0xddee);
        g_assert_cmphex(qtest_readl(q, reg), ==, 0x11223344);
        /* narrow reads: TI gives no value; they change nothing either */
        qtest_readb(q, reg);
        qtest_readb(q, reg + 3);
        qtest_readw(q, reg);
        qtest_readw(q, reg + 2);
        g_assert_cmphex(qtest_readl(q, reg), ==, 0x11223344);

        /* what TI asks for: read the word, change a byte, write the word */
        v = qtest_readl(q, reg);
        v = (v & ~0x0000ff00u) | 0x00005500;
        qtest_writel(q, reg, v);
        g_assert_cmphex(qtest_readl(q, reg), ==, 0x11225544);
        qtest_writel(q, reg, 0);
    }

    /* the data port (direct access, on at reset) takes any size */
    qtest_writel(q, OSPI1_DATA + 0x1000, patw(0));
    qtest_writel(q, OSPI1_DATA + 0x1004, patw(4));
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + 0x1000), ==, patw(0));
    g_assert_cmphex(qtest_readb(q, OSPI1_DATA + 0x1001), ==, pat(1));
    g_assert_cmphex(qtest_readw(q, OSPI1_DATA + 0x1006), ==,
                    pat(6) | pat(7) << 8);
    qtest_quit(q);
}

typedef struct Master {
    const char *name;
    int privid;
    bool secure;
} Master;

/* an indirect read of 16 bytes at @at: @a starts it, @b takes the data */
static void ospi_ind_read(QTestState *q, const Master *a, const Master *b,
                          uint32_t at, uint32_t p)
{
    g_test_message("indirect read: start %s, data %s", a->name, b->name);
    who(q, a->privid, a->secure, false);
    qtest_writel(q, OSPI1 + OSPI_IRQ_STS, OSPI_I_ALL);
    qtest_writel(q, OSPI1 + OSPI_IRD_START, at);
    qtest_writel(q, OSPI1 + OSPI_IRD_NUM, 16);
    qtest_writel(q, OSPI1 + OSPI_IRD_CTRL, OSPI_X_START);
    who(q, b->privid, b->secure, false);
    for (int i = 0; i < 16; i += 4) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA), ==, patw(p + i));
    }
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IRD_CTRL) &
                    (OSPI_X_STATUS | OSPI_X_DONE), ==, OSPI_X_DONE);
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IRQ_STS) & OSPI_I_OP_DONE,
                    ==, OSPI_I_OP_DONE);
    qtest_writel(q, OSPI1 + OSPI_IRD_CTRL, OSPI_X_DONE);
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IRD_CTRL), ==, 0);
}

/* an indirect write of 16 bytes of pat(@p...) at @at */
static void ospi_ind_write(QTestState *q, const Master *a, const Master *b,
                           uint32_t at, uint32_t p)
{
    g_test_message("indirect write: start %s, data %s", a->name, b->name);
    who(q, a->privid, a->secure, false);
    g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at), ==, 0xffffffff);
    qtest_writel(q, OSPI1 + OSPI_IRQ_STS, OSPI_I_ALL);
    qtest_writel(q, OSPI1 + OSPI_IWR_START, at);
    qtest_writel(q, OSPI1 + OSPI_IWR_NUM, 16);
    qtest_writel(q, OSPI1 + OSPI_IWR_CTRL, OSPI_X_START);
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IWR_CTRL) & OSPI_X_STATUS,
                    ==, OSPI_X_STATUS);
    who(q, b->privid, b->secure, false);
    for (int i = 0; i < 16; i += 4) {
        qtest_writel(q, OSPI1_DATA, patw(p + i));
    }
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IWR_CTRL) &
                    (OSPI_X_STATUS | OSPI_X_DONE), ==, OSPI_X_DONE);
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IRQ_STS) & OSPI_I_OP_DONE,
                    ==, OSPI_I_OP_DONE);
    qtest_writel(q, OSPI1 + OSPI_IWR_CTRL, OSPI_X_DONE);
    g_assert_cmphex(qtest_readl(q, OSPI1 + OSPI_IWR_CTRL), ==, 0);
    for (int i = 0; i < 16; i += 4) {
        g_assert_cmphex(qtest_readl(q, OSPI1_DATA + at + i), ==,
                        patw(p + i));
    }
}

/*
 * P165 (12.3.2.3.10.1, 12.3.2.3.10.2): any master may trigger an indirect
 * access and move its data, no master is special. qtest's accesses carry
 * no identity of their own; the firewall model gives them one (Priv-ID,
 * secure, privileged: its check-other inputs), an A72 (Priv-ID 1,
 * non-secure) and the MCU R5F (Priv-ID 96, secure). OSPI1 is behind
 * firewalls 1032 (registers) and 1033 (data), which system firmware leaves
 * open: nothing is blocked, and each master, and the two in turn in one
 * transfer, get the same result from the controller.
 */
static void test_ospi_indirect_any_master(void)
{
    static const Master a72 = { "A72 (1, non-secure)", 1, false };
    static const Master r5 = { "MCU R5F (96, secure)", 96, true };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < 64; i += 4) {
        qtest_writel(q, OSPI1_DATA + 0x3000 + i, patw(i));
    }
    qtest_writel(q, OSPI1 + OSPI_IRQ_MASK, OSPI_I_ALL);

    ospi_ind_read(q, &a72, &a72, 0x3000, 0);
    ospi_ind_read(q, &r5, &r5, 0x3000, 0);
    ospi_ind_read(q, &a72, &r5, 0x3010, 0x10);
    ospi_ind_read(q, &r5, &a72, 0x3020, 0x20);

    ospi_ind_write(q, &a72, &a72, 0x5000, 0x40);
    ospi_ind_write(q, &r5, &r5, 0x5100, 0x50);
    ospi_ind_write(q, &a72, &r5, 0x5200, 0x60);
    ospi_ind_write(q, &r5, &a72, 0x5300, 0x70);

    g_assert_cmpuint(qom_u64(q, FWL_PATH, "blocked"), ==, 0);
    qtest_quit(q);
}

/* ---- the UARTs' modem signals ---- */

#define MAIN_UART8      0x02880000ULL
#define MAIN_UART8_PATH "/machine/soc/main-uart[8]"
#define MAIN_UART0      0x02800000ULL
#define MAIN_UART0_PATH "/machine/soc/main-uart[0]"

enum {
    U_DLL = 0x00, U_IER = 0x04, U_DLH = 0x04, U_IIR = 0x08, U_EFR = 0x08,
    U_LCR = 0x0c, U_MCR = 0x10, U_MSR = 0x18, U_MDR1 = 0x20,
};

static uint8_t urd(QTestState *q, uint64_t base, unsigned off)
{
    return qtest_readl(q, base + off);
}

static void uwr(QTestState *q, uint64_t base, unsigned off, uint8_t v)
{
    qtest_writel(q, base + off, v);
}

/* 16x UART mode, 8N1 */
static void uart_up(QTestState *q, uint64_t base)
{
    uwr(q, base, U_LCR, 0x80);
    uwr(q, base, U_DLL, 26);
    uwr(q, base, U_DLH, 0);
    uwr(q, base, U_LCR, 0xbf);
    uwr(q, base, U_EFR, 0x10);
    uwr(q, base, U_LCR, 0x03);
    uwr(q, base, U_MDR1, 0);
}

static bool has_prop(QTestState *q, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    bool has = qdict_haskey(r, "return");

    qobject_unref(r);
    return has;
}

/*
 * (12.1.6.1.1; 12.1.6.1.4: full modem handshaking not on all
 * instances): MCU_UART0 and WKUP_UART0 have CTS and RTS only. Their MSR
 * reads 00h with nothing driven; DSR*, DCD* and RI* driven active move
 * neither MSR nor the modem status interrupt (IER[3]), and there is no
 * DTR* pin; CTS* moves MSR[4] and its change bit and raises the interrupt
 * until MSR is read; MCR[1] moves the RTS* pin. TRM 5.5.33.1: full modem
 * handshaking only on MAIN UART0 (the data sheet pins DCDn, DSRn, DTRn,
 * RIn for UART0 alone): on main_uart8 DSR* moves nothing and there is no
 * DTR* pin; on main_uart0 DSR* moves MSR and the DTR* pin exists
 * (/j784s4-uart-func/modem-inputs shows all four inputs there).
 */
static void test_uart_modem_mcu_wkup(void)
{
    static const struct {
        const char *name, *path;
        uint64_t base;
    } u[] = {
        { "mcu_uart0", "/machine/soc/mcu-uart0", 0x40a00000ULL },
        { "wkup_uart0", "/machine/soc/wkup-uart0", 0x42300000ULL },
    };
    static const char *const ext[] = { "dsr", "dcd", "ri" };

    for (int i = 0; i < ARRAY_SIZE(u); i++) {
        /* uart-cts=0: no board level on CTS* (the EVM drives mcu_uart0's) */
        QTestState *q = qtest_init("-machine j784s4-evm,uart-cts=0");
        uint64_t b = u[i].base;

        g_test_message("%s", u[i].name);
        qtest_irq_intercept_out_named(q, u[i].path, "rts-n");
        g_assert_cmphex(urd(q, b, U_MSR), ==, 0x00);
        uart_up(q, b);
        g_assert_cmphex(urd(q, b, U_MSR), ==, 0x00);
        uwr(q, b, U_IER, 0x08);                 /* modem status interrupt */
        g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x01);

        /* the signals the instance does not have */
        for (int k = 0; k < ARRAY_SIZE(ext); k++) {
            qtest_qom_set_bool(q, u[i].path, ext[k], true);
            g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x01);
            g_assert_cmphex(urd(q, b, U_MSR), ==, 0x00);
        }
        g_assert_false(has_prop(q, u[i].path, "dtr-n[0]"));

        /* CTS* */
        qtest_qom_set_bool(q, u[i].path, "cts", true);
        g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x00);
        g_assert_cmphex(urd(q, b, U_MSR), ==, 0x11);
        g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x01);
        g_assert_cmphex(urd(q, b, U_MSR), ==, 0x10);
        qtest_qom_set_bool(q, u[i].path, "cts", false);
        g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x00);
        g_assert_cmphex(urd(q, b, U_MSR), ==, 0x01);
        g_assert_cmphex(urd(q, b, U_MSR), ==, 0x00);
        g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x01);

        /* the three going inactive again: still nothing */
        for (int k = 0; k < ARRAY_SIZE(ext); k++) {
            qtest_qom_set_bool(q, u[i].path, ext[k], false);
            g_assert_cmphex(urd(q, b, U_IIR) & 0x3f, ==, 0x01);
            g_assert_cmphex(urd(q, b, U_MSR), ==, 0x00);
        }
        uwr(q, b, U_IER, 0x00);

        /* RTS*: MCR[1] = 1 drives the pin low; MCR[0] (DTR) has no pin */
        uwr(q, b, U_MCR, 0x02);
        g_assert_false(qtest_get_irq(q, 0));
        uwr(q, b, U_MCR, 0x00);
        g_assert_true(qtest_get_irq(q, 0));
        uwr(q, b, U_MCR, 0x01);
        g_assert_true(qtest_get_irq(q, 0));
        g_assert_cmphex(urd(q, b, U_MCR) & 0x03, ==, 0x01);
        uwr(q, b, U_MCR, 0x03);
        g_assert_false(qtest_get_irq(q, 0));
        uwr(q, b, U_MCR, 0x00);

        /* MAIN UART8: no DSR*, DCD*, RI*, no DTR* either */
        uart_up(q, MAIN_UART8);
        urd(q, MAIN_UART8, U_MSR);
        for (int k = 0; k < ARRAY_SIZE(ext); k++) {
            qtest_qom_set_bool(q, MAIN_UART8_PATH, ext[k], true);
            g_assert_cmphex(urd(q, MAIN_UART8, U_MSR) & 0xee, ==, 0x00);
        }
        g_assert_false(has_prop(q, MAIN_UART8_PATH, "dtr-n[0]"));

        /* MAIN UART0: DSR* is there, and DTR* */
        uart_up(q, MAIN_UART0);
        urd(q, MAIN_UART0, U_MSR);
        qtest_qom_set_bool(q, MAIN_UART0_PATH, "dsr", true);
        g_assert_cmphex(urd(q, MAIN_UART0, U_MSR) & 0x22, ==, 0x22);
        g_assert_true(has_prop(q, MAIN_UART0_PATH, "dtr-n[0]"));
        qtest_quit(q);
    }
}

/* ---- trm-8.2.3-ddrss D62 ---- */

#define DDR_SS0         0x02980000ULL
#define DDR_CTL0        0x02990000ULL
#define DDR             0x80000000ULL
#define V2A_BUS_TO      0x09c
#define V2A_INT_RAW     0x0a0
#define V2A_INT_STAT    0x0a4
#define V2A_INT_SET     0x0a8
#define V2A_TOERR       (1u << 2)
#define LP_CMD_REG      0x210           /* DENALI_CTL_132, LP_CMD 30:24 */
#define LP_STATE_REG    0x234           /* DENALI_CTL_141 */
#define DDR_INT_STATUS0 0x494           /* DENALI_CTL_293 */
#define DDR_INT_ACK0    0x49c
#define DDR_LP_DONE     (1u << 10)
#define SPI_V2A_ERR0    (249 - 32)

static void ddrss_input(QTestState *qts, const char *prop, uint64_t val)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                         "'path':'/machine/soc/ddrss','property':%s,"
                         "'value':%lld}}", prop, (long long)val);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * D62 (8.2.3.1.8): the timeout counter counts only with commands pending
 * in the bridge and the AXI bus idle, so the bridge does not time out in a
 * low power mode. With BUS_TIMER programmed and TOERR enabled, a low power
 * entry (LP_CMD), a long wait and SDRAM accesses give no TOERR, no
 * interrupt and no error response, and the data is there after the exit.
 * The timer was armed all the time: the model's stuck-AXI test input then
 * gives TOERR on the next access. (The model keeps serving SDRAM in the
 * low power state, so this shows no timeout, not that accesses wait for
 * the exit; /j784s4-ddrss-behav/lp-no-timeout is the shorter case.)
 */
static void test_ddrss_lp_no_timeout(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* CTRL_MMR0 partition 5 (the DDR registers) unlocked */
    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    qtest_writel(qts, DDR + 0x1000, 0xcafe0062);
    qtest_writel(qts, DDR_SS0 + V2A_BUS_TO, 0x100);
    g_assert_cmphex(qtest_readl(qts, DDR_SS0 + V2A_BUS_TO) & 0xffffff, ==,
                    0x100);
    qtest_writel(qts, DDR_SS0 + V2A_INT_SET, V2A_TOERR);

    /* LP_CMD 0Ah: entry (bit 1), state 2 (bits 6:2) */
    g_assert_cmphex(qtest_readl(qts, DDR_CTL0 + DDR_INT_STATUS0) &
                    DDR_LP_DONE, ==, 0);
    qtest_writel(qts, DDR_CTL0 + LP_CMD_REG, 0x0a000000);
    g_assert_cmphex(qtest_readl(qts, DDR_CTL0 + DDR_INT_STATUS0) &
                    DDR_LP_DONE, ==, DDR_LP_DONE);
    g_assert_cmphex(qtest_readl(qts, DDR_CTL0 + LP_STATE_REG) & 0x7f7f, ==,
                    0x4242);
    qtest_writel(qts, DDR_CTL0 + DDR_INT_ACK0, DDR_LP_DONE);

    /* far longer than BUS_TIMER's 256 cycles, nothing pending */
    qtest_clock_step(qts, 1000000000LL);
    g_assert_cmphex(qtest_readl(qts, DDR_SS0 + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0xcafe0062);
    qtest_writel(qts, DDR + 0x1004, 0xcafe0063);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1004), ==, 0xcafe0063);
    qtest_clock_step(qts, 1000000000LL);
    g_assert_cmphex(qtest_readl(qts, DDR_SS0 + V2A_INT_RAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDR_SS0 + V2A_INT_STAT), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));

    /* exit (LP_CMD bit 0) */
    qtest_writel(qts, DDR_CTL0 + LP_CMD_REG, 0x01000000);
    g_assert_cmphex(qtest_readl(qts, DDR_CTL0 + DDR_INT_STATUS0) &
                    DDR_LP_DONE, ==, DDR_LP_DONE);
    g_assert_cmphex(qtest_readl(qts, DDR_CTL0 + LP_STATE_REG) & 0x7f7f, ==,
                    0x4040);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0xcafe0062);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1004), ==, 0xcafe0063);
    g_assert_cmphex(qtest_readl(qts, DDR_SS0 + V2A_INT_RAW), ==, 0);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));

    /* the contrast: the interface stuck with a command pending */
    ddrss_input(qts, "test-axi-hang", 1);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0);
    qtest_clock_step(qts, 3842);    /* BUS_TIMER 100h x 16 DDR clocks */
    g_assert_cmphex(qtest_readl(qts, DDR_SS0 + V2A_INT_RAW), ==, V2A_TOERR);
    g_assert_true(qtest_get_irq(qts, SPI_V2A_ERR0));
    ddrss_input(qts, "test-axi-hang", 0);
    qtest_writel(qts, DDR_SS0 + V2A_INT_STAT, V2A_TOERR);
    g_assert_false(qtest_get_irq(qts, SPI_V2A_ERR0));
    qtest_writel(qts, DDR_SS0 + V2A_BUS_TO, 0);         /* leaves the mode */
    g_assert_cmphex(qtest_readl(qts, DDR + 0x1000), ==, 0xcafe0062);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_autofree uint32_t *img = NULL;
    size_t len = STUB_SYNC + sizeof(dbg_sync);
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);

    img = g_malloc0(len);
    memcpy(img, dbg_main, sizeof(dbg_main));
    memcpy((uint8_t *)img + STUB_SYNC, dbg_sync, sizeof(dbg_sync));
    fd = g_file_open_tmp("j784s4-misc-blocks-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, img, len) == len);
    close(fd);

    qtest_add_func("/j784s4-misc-blocks-behav/vpac-ecc-svbus",
                   test_vpac_ecc_svbus);
    qtest_add_func("/j784s4-misc-blocks-behav/vpac-ecc-aggr-status",
                   test_vpac_ecc_aggr_status);
    qtest_add_func("/j784s4-misc-blocks-behav/a72-debug-monitor",
                   test_a72_debug_monitor);
    qtest_add_func("/j784s4-misc-blocks-behav/ospi-cfg-32bit-only",
                   test_ospi_cfg_32bit_only);
    qtest_add_func("/j784s4-misc-blocks-behav/ospi-indirect-any-master",
                   test_ospi_indirect_any_master);
    qtest_add_func("/j784s4-misc-blocks-behav/uart-modem-mcu-wkup",
                   test_uart_modem_mcu_wkup);
    qtest_add_func("/j784s4-misc-blocks-behav/ddrss-lp-no-timeout",
                   test_ddrss_lp_no_timeout);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
