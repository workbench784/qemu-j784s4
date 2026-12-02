/*
 * QTest for the J784S4 DMPAC0_CTSET_0 (ti-k3-ctset2) at 0x0F420000
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * From TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 85_DMPAC0_CTSET_0 (190 registers): every register reads TI's reset;
 * every R/W bit keeps a write and the others do not; then the behaviours
 * the model claims (hw/misc/ti-k3-ctset2.c): the self-clearing bits, the
 * CTOWNn ownership commands, CTCRn DBG_TRIG_STAT and MODESEL, the
 * interrupt views, sub-word and 64-bit accesses, and a system reset.
 * Not testable from qtest: a debug access (MemTxAttrs.debug: MODESEL
 * writes, a debugger's claim).
 *
 * The same checks run on the nine CTSETs of the compute cluster debug
 * wrapper (sheet 061; hw/arm/ti-j784s4-ccdebug.c): the cluster's and the
 * C71x AN_4-7 ones (190 registers) and the AN_4-7 CPAC0 ones at +0x8000
 * (174: no CTINTVLR0-15, whose words read 0 and take no write).
 * And on the VPAC0 / VPAC1 CTSET2 (sheet 248 region VPAC_CTSET2_WRAP_CFG_
 * CTSET2_CFG, 190 registers, the same offsets, resets and bits as sheet 85),
 * the ti-k3-ctset2 child of ti-j784s4-vpac at +0x2000.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"
#define DMPAC_BASE 0x0f420000ULL

typedef struct Inst {
    const char *name;
    uint64_t base;
    bool timers;        /* CTINTVLR0-15 present */
} Inst;

static const Inst insts[] = {
    { "cc",             0x4c30100000ULL, true },
    { "cc-an4",         0x4c33000000ULL, true },
    { "cc-an5",         0x4c33100000ULL, true },
    { "cc-an6",         0x4c33200000ULL, true },
    { "cc-an7",         0x4c33300000ULL, true },
    { "cc-an4-cpac0",   0x4c31408000ULL, false },
    { "cc-an5-cpac0",   0x4c31808000ULL, false },
    { "cc-an6-cpac0",   0x4c31c08000ULL, false },
    { "cc-an7-cpac0",   0x4c32008000ULL, false },
    /* VPAC0 / VPAC1 CTSET2 (sheet 248 VPAC_CTSET2_WRAP, ti-j784s4-vpac) */
    { "vpac0",          0x03802000ULL, true },
    { "vpac1",          0x03c02000ULL, true },
};

/* the instance under test */
static uint64_t base = DMPAC_BASE;
static bool timers = true;

#define CTINTVLR0 0x840

enum { PLAIN, SELFCLR, OWN, CTCR, IRQ };

typedef struct Reg {
    const char *name;
    uint32_t off;
    unsigned count;
    uint32_t reset;
    uint32_t rw;        /* bits a write keeps (PLAIN, CTCR) */
    int kind;
} Reg;

static const Reg regs[] = {
    { "CTSETID",       0x000,  1, 0x62800200, 0,          PLAIN },
    { "CTSETSYSCFG",   0x010,  1, 0x00000008, 0x0000000c, SELFCLR },
    { "SETSTR",        0x014,  1, 0x00000101, 0,          PLAIN },
    { "DBGTIME",       0x018,  2, 0,          0,          PLAIN },
    { "CTSETCFG",      0x024,  1, 0x20000010, 0xf000009e, PLAIN },
    { "SETSPLREG",     0x028,  1, 0,          0x000000ff, PLAIN },
    { "SETEVTENBL",    0x030,  8, 0,          0xffffffff, PLAIN },
    { "SETMSTID",      0x050,  1, 0,          0x000000ff, PLAIN },
    { "CTCNTL",        0x800,  1, 0,          0,          PLAIN },
    { "CTNUMDBG",      0x804,  1, 0,          0,          PLAIN },
    { "CTUSERACCCTL",  0x808,  1, 0,          0x00000007, PLAIN },
    { "CTSTMCNTL",     0x820,  1, 0,          0x0000001f, PLAIN },
    { "CTSTMMSTID",    0x824,  1, 0,          0x000000ff, PLAIN },
    { "CTSTMINTVL",    0x828,  1, 0,          0x00007fff, PLAIN },
    { "CTSTMSEL",      0x82c,  2, 0,          0xffffffff, PLAIN },
    { "CTINTVLR",      0x840, 16, 0,          0xffffffff, PLAIN },
    { "CTDBGSGL",      0x8a0,  8, 0,          0x000000ff, PLAIN },
    { "CTGNBL",        0x9f0,  2, 0,          0x000000ff, PLAIN },
    { "CTGRST",        0x9f8,  2, 0,          0,          SELFCLR },
    /* MODESEL (15:14) only from a debug access, DBG_TRIG_STAT (12) W1C */
    { "CTCR",          0xa00, 32, 0,          0xffff2fcf, CTCR },
    { "CTOWN",         0xa80, 32, 0x20000000, 0,          OWN },
    { "CTFILT",        0xb00, 32, 0,          0x000000ff, PLAIN },
    { "CTCNTR",        0xb80, 32, 0,          0,          PLAIN },
    { "CT_EOI",        0xc00,  1, 0,          0x00000001, PLAIN },
    { "CTIRQ",         0xc04,  4, 0,          0,          IRQ },
    { "STPTCR",        0x1800, 1, 0x00000004, 0x00000022, PLAIN },
    { "STPTID",        0x1804, 1, 0,          0x0000007f, PLAIN },
    { "STPASYNC",      0x1810, 1, 0x0000130c, 0x00001fff, PLAIN },
    { "STPFFCR",       0x1814, 1, 0,          0x00000003, SELFCLR },
    { "STPFEAT1",      0x1818, 1, 0x00000021, 0,          PLAIN },
};

static bool present(const struct Reg *r)
{
    return timers || r->off != CTINTVLR0;
}

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, base + off, v);
}

static void check_resets(QTestState *qts)
{
    unsigned n = 0;

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        for (unsigned k = 0; k < regs[i].count; k++) {
            uint32_t off = regs[i].off + 4 * k;

            if (!present(&regs[i])) {
                /* reserved here: reads 0 */
                g_assert_cmphex(rd(qts, off), ==, 0);
                continue;
            }
            if (rd(qts, off) != regs[i].reset) {
                g_test_message("%s[%u] +0x%x: 0x%08x, TI 0x%08x",
                               regs[i].name, k, off, rd(qts, off),
                               regs[i].reset);
            }
            g_assert_cmphex(rd(qts, off), ==, regs[i].reset);
            n++;
        }
    }
    g_assert_cmpuint(n, ==, timers ? 190 : 174);
}

static void check_reset_values(QTestState *qts)
{
    check_resets(qts);
    /* a word the sheet leaves out reads 0 and takes no write */
    g_assert_cmphex(rd(qts, 0x004), ==, 0);
    wr(qts, 0x004, 0xffffffff);
    g_assert_cmphex(rd(qts, 0x004), ==, 0);
    g_assert_cmphex(rd(qts, 0x1ffc), ==, 0);
    if (!timers) {
        /* no interval timers in this set: CTINTVLR0-15 words reserved */
        for (uint32_t off = CTINTVLR0; off < CTINTVLR0 + 64; off += 4) {
            wr(qts, off, 0xffffffff);
            g_assert_cmphex(rd(qts, off), ==, 0);
        }
    }
}

static void test_reset_values(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_reset_values(qts);
    qtest_quit(qts);
}

/* Write all ones, then all zeroes: R/W bits follow, the others keep. */
static void check_write_readback(QTestState *qts)
{
    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const Reg *r = &regs[i];

        if ((r->kind != PLAIN && r->kind != SELFCLR && r->kind != CTCR) ||
            !present(r)) {
            continue;
        }
        for (unsigned k = 0; k < r->count; k++) {
            uint32_t off = r->off + 4 * k;
            uint32_t keep = r->reset & ~r->rw;

            wr(qts, off, 0xffffffff);
            g_assert_cmphex(rd(qts, off), ==, keep | r->rw);
            wr(qts, off, 0);
            g_assert_cmphex(rd(qts, off), ==, keep);
            wr(qts, off, 0xa5a5a5a5);
            g_assert_cmphex(rd(qts, off), ==, keep | (0xa5a5a5a5 & r->rw));
        }
    }
}

static void test_write_readback(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_write_readback(qts);
    qtest_quit(qts);
}

/* SOFTRESET, CTGRST0/1 RESET and STPFFCR FORCEFLUSH clear themselves. */
static void check_self_clearing(QTestState *qts)
{
    wr(qts, 0x010, 0x5);            /* IDLEMODE 1, SOFTRESET */
    g_assert_cmphex(rd(qts, 0x010), ==, 0x4);
    wr(qts, 0x9f8, 0xff);
    wr(qts, 0x9fc, 0xff);
    g_assert_cmphex(rd(qts, 0x9f8), ==, 0);
    g_assert_cmphex(rd(qts, 0x9fc), ==, 0);
    wr(qts, 0x1814, 0x23);          /* FORCEFLUSH, ASYNCPE, AUTOFLUSH */
    g_assert_cmphex(rd(qts, 0x1814), ==, 0x3);
    /* SOFTRESET leaves the registers */
    wr(qts, 0x030, 0x1234);         /* SETEVTENBL1 */
    wr(qts, 0x010, 0x1);
    g_assert_cmphex(rd(qts, 0x030), ==, 0x1234);
}

static void test_self_clearing(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_self_clearing(qts);
    qtest_quit(qts);
}

/* CTOWNn: release 0, claim 1, enable 2, nop 3; reads 0/1/2, bit 29 set */
static void check_ownership(QTestState *qts)
{
    uint32_t own0 = 0xa80, own5 = 0xa94;

    wr(qts, own0, 0x80000000);      /* enable from Available: no change */
    g_assert_cmphex(rd(qts, own0), ==, 0x20000000);
    wr(qts, own0, 0x40000000);      /* claim by the application */
    g_assert_cmphex(rd(qts, own0), ==, 0x70000000);
    wr(qts, own0, 0xc0000000);      /* nop */
    g_assert_cmphex(rd(qts, own0), ==, 0x70000000);
    wr(qts, own0, 0x40000000);      /* claim again: stays Claimed */
    g_assert_cmphex(rd(qts, own0), ==, 0x70000000);
    wr(qts, own0, 0x80000000);      /* enable */
    g_assert_cmphex(rd(qts, own0), ==, 0xb0000000);
    wr(qts, own0, 0x40000000);      /* claim while Enabled: no change */
    g_assert_cmphex(rd(qts, own0), ==, 0xb0000000);
    /* DBG_OVERIDE always reads 1; reserved bits read 0 */
    wr(qts, own0, 0xdfffffff);      /* nop, DBG_OVERIDE 0 */
    g_assert_cmphex(rd(qts, own0), ==, 0xb0000000);
    /* the other counters are their own */
    g_assert_cmphex(rd(qts, own5), ==, 0x20000000);
    wr(qts, own5, 0x40000000);
    g_assert_cmphex(rd(qts, own5), ==, 0x70000000);
    /* release */
    wr(qts, own0, 0x00000000);
    g_assert_cmphex(rd(qts, own0), ==, 0x20000000);
    g_assert_cmphex(rd(qts, own5), ==, 0x70000000);
    /* a write that leaves the top byte out issues no command */
    qtest_writew(qts, base + own5, 0);
    g_assert_cmphex(rd(qts, own5), ==, 0x70000000);
    qtest_writeb(qts, base + own5 + 3, 0x00);
    g_assert_cmphex(rd(qts, own5), ==, 0x20000000);
}

static void test_ownership(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_ownership(qts);
    qtest_quit(qts);
}

/*
 * CTCRn: an application write leaves MODESEL; a 1 written to
 * DBG_TRIG_STAT (W1C) does not set it. Its clear is not shown: only a
 * debug event sets the bit, and the model has no debug event logic.
 */
static void check_ctcr(QTestState *qts)
{
    wr(qts, 0xa04, 0xc001);
    g_assert_cmphex(rd(qts, 0xa04), ==, 0x1);
    wr(qts, 0xa04, 0x1000 | 0x0301);                /* DBG_TRIG_STAT 1 */
    g_assert_cmphex(rd(qts, 0xa04), ==, 0x0301);
    wr(qts, 0xa04, 0xff3f0000 | 0x0f);
    g_assert_cmphex(rd(qts, 0xa04), ==, 0xff3f000f);
}

static void test_ctcr(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_ctcr(qts);
    qtest_quit(qts);
}

/* RAW W1S, STAT = RAW & enable and W1C, ENABLE_SET/_CLR one state */
static void check_irq_views(QTestState *qts)
{
    uint32_t raw = 0xc04, stat = 0xc08, set = 0xc0c, clr = 0xc10;

    wr(qts, raw, 0x81);
    g_assert_cmphex(rd(qts, raw), ==, 0x81);
    g_assert_cmphex(rd(qts, stat), ==, 0);
    wr(qts, raw, 0);                /* a 0 sets nothing and clears nothing */
    g_assert_cmphex(rd(qts, raw), ==, 0x81);
    wr(qts, set, 0x3);
    g_assert_cmphex(rd(qts, set), ==, 0x3);
    g_assert_cmphex(rd(qts, clr), ==, 0x3);
    g_assert_cmphex(rd(qts, stat), ==, 0x1);
    wr(qts, set, 0x80);
    g_assert_cmphex(rd(qts, stat), ==, 0x81);
    wr(qts, clr, 0x2);
    g_assert_cmphex(rd(qts, set), ==, 0x81);
    wr(qts, stat, 0x1);             /* W1C of the event */
    g_assert_cmphex(rd(qts, raw), ==, 0x80);
    g_assert_cmphex(rd(qts, stat), ==, 0x80);
    wr(qts, clr, 0xffffffff);
    g_assert_cmphex(rd(qts, stat), ==, 0);
    g_assert_cmphex(rd(qts, raw), ==, 0x80);
    wr(qts, 0xc00, 1);              /* CT_EOI */
    g_assert_cmphex(rd(qts, 0xc00), ==, 1);
}

static void test_irq_views(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_irq_views(qts);
    qtest_quit(qts);
}

/* Sub-word writes change their bytes; 8/16/64-bit reads see the word. */
static void check_widths(QTestState *qts)
{
    g_assert_cmphex(qtest_readb(qts, base + 0x003), ==, 0x62);
    g_assert_cmphex(qtest_readw(qts, base + 0x000), ==, 0x0200);
    g_assert_cmphex(qtest_readq(qts, base + 0x010), ==,
                    0x0000010100000008ULL);
    wr(qts, 0x030, 0x11223344);     /* SETEVTENBL1-4 */
    qtest_writeb(qts, base + 0x031, 0xaa);
    g_assert_cmphex(rd(qts, 0x030), ==, 0x1122aa44);
    qtest_writew(qts, base + 0x032, 0xbbcc);
    g_assert_cmphex(rd(qts, 0x030), ==, 0xbbccaa44);
    qtest_writeq(qts, base + 0x038, 0x0102030405060708ULL);
    g_assert_cmphex(rd(qts, 0x038), ==, 0x05060708);
    g_assert_cmphex(rd(qts, 0x03c), ==, 0x01020304);
    /* a byte W1C leaves the other bytes' events */
    wr(qts, 0xc04, 0x0101);
    wr(qts, 0xc0c, 0xffff);
    qtest_writeb(qts, base + 0xc08, 0x01);
    g_assert_cmphex(rd(qts, 0xc04), ==, 0x0100);
}

static void test_widths(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_widths(qts);
    qtest_quit(qts);
}

static void check_system_reset(QTestState *qts)
{
    wr(qts, 0x010, 0xc);
    wr(qts, 0x030, 0xffffffff);
    wr(qts, 0xa80, 0x40000000);
    wr(qts, 0xc04, 0x1);
    wr(qts, 0xc0c, 0x1);
    wr(qts, 0x1810, 0);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    check_resets(qts);
    g_assert_cmphex(rd(qts, 0xc0c), ==, 0);
}

static void test_system_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_system_reset(qts);
    qtest_quit(qts);
}

static void reset_machine(QTestState *qts)
{
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
}

/* One machine per instance: every check, a system reset between them. */
static void test_instance(const void *data)
{
    const Inst *in = data;
    QTestState *qts = qtest_init(MACHINE_ARGS);
    void (*const checks[])(QTestState *) = {
        check_reset_values, check_write_readback, check_self_clearing,
        check_ownership, check_ctcr, check_irq_views, check_widths,
        check_system_reset,
    };

    base = in->base;
    timers = in->timers;
    for (int i = 0; i < ARRAY_SIZE(checks); i++) {
        if (i) {
            reset_machine(qts);
        }
        checks[i](qts);
    }
    /* the DMPAC set is its own: untouched by the writes above */
    base = DMPAC_BASE;
    timers = true;
    check_resets(qts);
    qtest_quit(qts);
}

/*
 * Counters (DMPAC set; hw/misc/ti-k3-ctset2.c "Counters"): the event
 * inputs are driven from the qtest (on the SoC none is connected: TI
 * gives no input map). The counting clock is clk-hz, 720 MHz: 18 cycles
 * every 25 ns, so the clock is kept at multiples of 25 ns.
 */
#define CTSET_QOM       "/machine/soc/dmpac-ctset"
#define CTCR(n)         (0xa00 + 4 * (n))
#define CTCNTR(n)       (0xb80 + 4 * (n))
#define CTINTVLR(n)     (0x840 + 4 * (n))
#define CTGNBL0         0x9f0
#define CTGRST0         0x9f8
#define IRQRAW          0xc04
#define IRQSET          0xc0c
#define C_ENBL          (1u << 0)
#define C_RESET         (1u << 1)
#define C_CHAIN         (1u << 2)
#define C_DURMODE       (1u << 3)
#define C_CHNSDW        (1u << 7)
#define C_INT           (1u << 8)
#define C_DBG           (1u << 9)
#define C_RESTART       (1u << 10)
#define C_WDMODE        (1u << 11)
#define C_DBG_TRIG_STAT (1u << 12)
#define C_INPSEL(e)     ((uint32_t)(e) << 16)
#define C_WDRESET(e)    ((uint32_t)(e) << 24)
/* DMPAC0_INTD_0: input 193 (CTSET_PULSE) is group 6 bit 1 */
#define INTD_ENABLE6    0x0f401118ULL
#define INTD_STATUS6    0x0f401518ULL

static void evt(QTestState *qts, int e, int level)
{
    qtest_set_irq_in(qts, CTSET_QOM, "event", e, level);
}

static void pulse(QTestState *qts, int e)
{
    evt(qts, e, 1);
    evt(qts, e, 0);
}

static QTestState *counters_init(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    /* a step of 0 is refused ("FAIL could not advance time"): step 1 ns */
    int64_t t = qtest_clock_step(qts, 1);

    base = DMPAC_BASE;
    timers = true;
    if (t % 25) {
        qtest_clock_step(qts, 25 - t % 25);
    }
    return qts;
}

/* occurrence mode: rising edges of INPSEL; ENBL / CTGNBL0, RESET, CTGRST0 */
static void test_cnt_occurrence(void)
{
    QTestState *qts = counters_init();

    pulse(qts, 5);                              /* not enabled */
    wr(qts, CTCR(0), C_INPSEL(5) | C_ENBL);
    wr(qts, CTCR(3), C_INPSEL(5) | C_ENBL);
    pulse(qts, 5);
    pulse(qts, 5);
    evt(qts, 5, 1);
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 3);
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 3);
    qtest_clock_step(qts, 100000);              /* a level counts once */
    evt(qts, 5, 0);
    pulse(qts, 6);                              /* another input */
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 3);
    /* disabled: keeps its count; CTGNBL0 bit 0 enables it as well */
    wr(qts, CTCR(0), C_INPSEL(5));
    pulse(qts, 5);
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 3);
    wr(qts, CTGNBL0, 0x1);
    pulse(qts, 5);
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 4);
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 5);
    /* CTGRST0 bit 3 clears counter 3 only and reads 0 */
    wr(qts, CTGRST0, 0x8);
    g_assert_cmphex(rd(qts, CTGRST0), ==, 0);
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 0);
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 4);
    /* RESET holds the count at 0 */
    wr(qts, CTCR(0), C_INPSEL(5) | C_RESET | C_ENBL);
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 0);
    pulse(qts, 5);
    g_assert_cmphex(rd(qts, CTCNTR(0)), ==, 0);
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 1);
    /* counter 31 (no CTGNBL bit, no interval) on input 255 */
    wr(qts, CTCR(31), C_INPSEL(255) | C_ENBL | C_INT);
    pulse(qts, 255);
    g_assert_cmphex(rd(qts, CTCNTR(31)), ==, 1);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0);
    /* a system reset clears the counts */
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    check_resets(qts);
    qtest_quit(qts);
}

/* duration mode: clock cycles while INPSEL is high */
static void test_cnt_duration(void)
{
    QTestState *qts = counters_init();

    wr(qts, CTCR(1), C_INPSEL(7) | C_DURMODE | C_ENBL);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(1)), ==, 0);
    evt(qts, 7, 1);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(1)), ==, 720);
    qtest_clock_step(qts, 25);
    g_assert_cmphex(rd(qts, CTCNTR(1)), ==, 738);
    evt(qts, 7, 0);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(1)), ==, 738);
    evt(qts, 7, 1);
    qtest_clock_step(qts, 500);
    wr(qts, CTCR(1), C_INPSEL(7) | C_DURMODE);  /* disable */
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(1)), ==, 738 + 360);
    qtest_quit(qts);
}

/* interval match: INT to CTIRQSTAT_RAW and the INTD, DBG, RESTART, stop */
static void test_cnt_interval(void)
{
    QTestState *qts = counters_init();

    qtest_writel(qts, INTD_ENABLE6, 0x2);
    wr(qts, IRQSET, 0x4);
    wr(qts, CTINTVLR(2), 7200);                 /* 10 us */
    wr(qts, CTCR(2), C_INPSEL(9) | C_DURMODE | C_INT | C_DBG | C_ENBL);
    evt(qts, 9, 1);
    qtest_clock_step(qts, 9999);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS6), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0x4);
    g_assert_cmphex(qtest_readl(qts, INTD_STATUS6) & 0x2, ==, 0x2);
    g_assert_cmphex(rd(qts, CTCR(2)) & C_DBG_TRIG_STAT, ==, C_DBG_TRIG_STAT);
    /* no RESTART: stopped at the interval */
    qtest_clock_step(qts, 5000);
    g_assert_cmphex(rd(qts, CTCNTR(2)), ==, 7200);
    /* DBG_TRIG_STAT and the status clear by a 1 */
    wr(qts, CTCR(2), rd(qts, CTCR(2)));
    g_assert_cmphex(rd(qts, CTCR(2)) & C_DBG_TRIG_STAT, ==, 0);
    wr(qts, 0xc08, 0x4);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0);
    /* a reset of the count lets it run again */
    wr(qts, CTGRST0, 0x4);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(2)), ==, 720);
    evt(qts, 9, 0);

    /* RESTART: back to 0 at each match, the status stays set */
    wr(qts, CTINTVLR(3), 720);                  /* 1 us */
    wr(qts, CTCR(3), C_INPSEL(8) | C_DURMODE | C_INT | C_RESTART | C_ENBL);
    evt(qts, 8, 1);
    qtest_clock_step(qts, 999);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0x8);
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 0);
    qtest_clock_step(qts, 500);
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 360);
    qtest_clock_step(qts, 100000 + 500);        /* 100 more periods */
    g_assert_cmphex(rd(qts, CTCNTR(3)), ==, 0);
    qtest_quit(qts);
}

/* watchdog mode: INPSEL starts it, WDRESET kicks it, a match fires */
static void test_cnt_watchdog(void)
{
    QTestState *qts = counters_init();

    wr(qts, CTINTVLR(4), 1440);                 /* 2 us */
    wr(qts, CTCR(4), C_WDRESET(11) | C_INPSEL(10) | C_WDMODE | C_INT |
       C_ENBL);
    qtest_clock_step(qts, 5000);
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 0); /* not started */
    pulse(qts, 10);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 720);
    pulse(qts, 11);                             /* kick */
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 0);
    qtest_clock_step(qts, 1500);
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 1080);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0);
    qtest_clock_step(qts, 500);
    g_assert_cmphex(rd(qts, IRQRAW), ==, 0x10);
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 1440);
    /* off: no longer running; a new start event begins from 0 */
    wr(qts, CTCR(4), 0);
    wr(qts, CTCR(4), C_WDRESET(11) | C_INPSEL(10) | C_WDMODE | C_ENBL);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 1440);
    pulse(qts, 10);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, CTCNTR(4)), ==, 720);
    qtest_quit(qts);
}

/* chain: counter 7 counts counter 6's roll-overs; CHNSDW latches it */
static void test_cnt_chain(void)
{
    QTestState *qts = counters_init();

    wr(qts, CTCR(6), C_INPSEL(12) | C_DURMODE | C_CHNSDW | C_ENBL);
    wr(qts, CTCR(7), C_INPSEL(12) | C_CHAIN | C_ENBL);
    evt(qts, 12, 1);
    qtest_clock_step(qts, 6000000000LL);        /* 4320000000 cycles */
    evt(qts, 12, 0);
    pulse(qts, 12);                             /* not counted by 7 */
    g_assert_cmphex(rd(qts, CTCNTR(6)), ==, 4320000000ULL - (1ULL << 32));
    g_assert_cmphex(rd(qts, CTCNTR(7)), ==, 1);
    /* the shadow: 7 reads what it was at the last read of 6 */
    wr(qts, CTCR(7), C_INPSEL(13) | C_ENBL);    /* unchained: own input */
    pulse(qts, 13);
    g_assert_cmphex(rd(qts, CTCNTR(7)), ==, 1);
    rd(qts, CTCNTR(6));
    g_assert_cmphex(rd(qts, CTCNTR(7)), ==, 2);
    wr(qts, CTCR(6), C_INPSEL(12) | C_DURMODE | C_ENBL);
    g_assert_cmphex(rd(qts, CTCNTR(7)), ==, 2);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < ARRAY_SIZE(insts); i++) {
        g_autofree char *path =
            g_strdup_printf("/j784s4-ctset2/%s", insts[i].name);

        qtest_add_data_func(path, &insts[i], test_instance);
    }
    qtest_add_func("/j784s4-ctset2/reset-values", test_reset_values);
    qtest_add_func("/j784s4-ctset2/write-readback", test_write_readback);
    qtest_add_func("/j784s4-ctset2/self-clearing", test_self_clearing);
    qtest_add_func("/j784s4-ctset2/ownership", test_ownership);
    qtest_add_func("/j784s4-ctset2/ctcr", test_ctcr);
    qtest_add_func("/j784s4-ctset2/irq-views", test_irq_views);
    qtest_add_func("/j784s4-ctset2/widths", test_widths);
    qtest_add_func("/j784s4-ctset2/system-reset", test_system_reset);
    qtest_add_func("/j784s4-ctset2/cnt-occurrence", test_cnt_occurrence);
    qtest_add_func("/j784s4-ctset2/cnt-duration", test_cnt_duration);
    qtest_add_func("/j784s4-ctset2/cnt-interval", test_cnt_interval);
    qtest_add_func("/j784s4-ctset2/cnt-watchdog", test_cnt_watchdog);
    qtest_add_func("/j784s4-ctset2/cnt-chain", test_cnt_chain);
    return g_test_run();
}
