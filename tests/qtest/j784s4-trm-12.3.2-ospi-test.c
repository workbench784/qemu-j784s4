/*
 * QTest: TI J784S4 OSPI0, behaviour cases for the rows of
 * TRM 12.3.2 (TRM SPRUJ52E 12.3.2) that were partial
 * only for want of a case: P15 (the configuration port takes 32-bit
 * accesses only) and P165 (any bus master may start an indirect access).
 *
 * OSPI0 is a board's usual boot controller (octal NOR on chip select 0);
 * the j784s4-evm puts a blank (FFh) flash with 3-byte addresses there. The
 * cases program what they read by direct writes.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define OSPI0       0x47040000ULL
#define D0          0x500000000ULL

#define RD_INSTR    0x04
#define SRAM_FILL   0x2c
#define IRD_CTRL    0x60
#define IRD_START   0x68
#define IRD_NUM     0x6c
#define IWR_CTRL    0x70
#define IWR_START   0x78
#define IWR_NUM     0x7c

#define X_START     (1u << 0)
#define X_STATUS    (1u << 2)
#define X_DONE      (1u << 5)

#define FWL         "/machine/soc/fwl"

static uint32_t rd(QTestState *q, uint32_t o)
{
    return qtest_readl(q, OSPI0 + o);
}

static void wr(QTestState *q, uint32_t o, uint32_t v)
{
    qtest_writel(q, OSPI0 + o, v);
}

/* the byte programmed at flash address @a */
static uint8_t pat(uint32_t a)
{
    return (uint8_t)(0x52 + a * 7 + (a >> 5));
}

static uint32_t patw(uint32_t a)
{
    uint32_t v = 0;

    for (unsigned k = 0; k < 4; k++) {
        v |= (uint32_t)pat(a + k) << (8 * k);
    }
    return v;
}

/* programs @len bytes (a multiple of 4) of pat() at @at by direct writes */
static void program(QTestState *q, uint32_t at, uint32_t len)
{
    for (uint32_t i = 0; i < len; i += 4) {
        qtest_writel(q, D0 + at + i, patw(at + i));
    }
}

/*
 * P15, 12.3.2.3.1.2: the configuration port takes 32-bit accesses only and
 * software read-modify-writes a byte or a halfword. A byte or a halfword
 * write to DEV_INSTR_RD_CONFIG (OSPI0 0x47040004), on any lane, leaves the
 * register as it was; the same value written as a word lands.
 */
static void test_cfg_word_only(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t v0, v1;

    wr(q, RD_INSTR, 0x0b);
    v0 = rd(q, RD_INSTR);
    g_assert_cmphex(v0 & 0xff, ==, 0x0b);

    qtest_writeb(q, OSPI0 + RD_INSTR, 0xec);
    qtest_writeb(q, OSPI0 + RD_INSTR + 1, 0x01);
    qtest_writeb(q, OSPI0 + RD_INSTR + 3, 0x08);
    g_assert_cmphex(rd(q, RD_INSTR), ==, v0);
    qtest_writew(q, OSPI0 + RD_INSTR, 0x00ec);
    qtest_writew(q, OSPI0 + RD_INSTR + 2, 0x0800);
    g_assert_cmphex(rd(q, RD_INSTR), ==, v0);

    /* the read-modify-write software does instead */
    v1 = (v0 & ~0xffu) | 0xec;
    wr(q, RD_INSTR, v1);
    g_assert_cmphex(rd(q, RD_INSTR), ==, v1);
    qtest_quit(q);
}

/* qtest's accesses as the master @privid (see hw/arm/ti-j784s4-fwl.c) */
static void master(QTestState *q, int privid, bool secure)
{
    qtest_qom_set_bool(q, FWL, "check-other", true);
    qobject_unref(qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '" FWL "', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(q, FWL, "other-secure", secure);
    qtest_qom_set_bool(q, FWL, "other-user", false);
}

/* an indirect read of 8 bytes at @at: set up by @a, drained by @b */
static void read_by(QTestState *q, uint32_t at, int a, bool as, int b, bool bs)
{
    master(q, a, as);
    wr(q, IRD_START, at);
    wr(q, IRD_NUM, 8);
    wr(q, IRD_CTRL, X_START);
    master(q, b, bs);
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(at));
    g_assert_cmphex(qtest_readl(q, D0), ==, patw(at + 4));
    g_assert_cmphex(rd(q, IRD_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
    g_assert_cmphex(rd(q, SRAM_FILL) & 0xffff, ==, 0);
}

/* an indirect write of 8 bytes at @at: set up by @a, its data from @b */
static void write_by(QTestState *q, uint32_t at, int a, bool as,
                     int b, bool bs)
{
    master(q, a, as);
    wr(q, IWR_START, at);
    wr(q, IWR_NUM, 8);
    wr(q, IWR_CTRL, X_START);
    master(q, b, bs);
    qtest_writel(q, D0, patw(at));
    qtest_writel(q, D0, patw(at + 4));
    g_assert_cmphex(rd(q, IWR_CTRL) & (X_STATUS | X_DONE), ==, X_DONE);
}

/*
 * P165, 12.3.2.3.10.1 / .2: any bus master may start an indirect access.
 * An indirect read and an indirect write are each set up by one master and
 * their data moved by another, an A72 (Priv ID 1, non-secure) and an R5F
 * (Priv ID 96, secure) in turn; both complete alike, with the same flash
 * data a direct read gives.
 */
static void test_any_master(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    program(q, 0x1000, 16);
    read_by(q, 0x1000, 1, false, 96, true);
    read_by(q, 0x1008, 96, true, 1, false);

    write_by(q, 0x9000, 1, false, 96, true);
    write_by(q, 0x9008, 96, true, 1, false);
    qtest_qom_set_bool(q, FWL, "check-other", false);
    for (uint32_t a = 0x9000; a < 0x9010; a += 4) {
        g_assert_cmphex(qtest_readl(q, D0 + a), ==, patw(a));
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
#define T(path, fn) \
    qtest_add_func("/j784s4-trm-12.3.2-ospi/" path, fn)
    T("cfg-word-only", test_cfg_word_only);
    T("any-master", test_any_master);
#undef T
    return g_test_run();
}
