/*
 * qtest: TI J784S4 STM0 (STM-500, TRM SPRUJ52E 13.3.5; register sheet
 * 239_STM0 csstm; behaviour per Arm IHI 0054A, see hw/arm/ti-j784s4-stm.c).
 *
 * reset: every csstm word reads TI's reset (sheet 239), stimulus reads 0.
 * lock-claim: STMLAR/STMLSR software lock, STMCLAIMSET/CLR claim tag.
 * ports: STMTCSR.EN, STMSPER, STMSPSCR (PORTCTL/PORTSEL), STMSPMSCR.
 * packets: data/flag/trigger locations, marked, timestamps (TSEN,
 *   FORCETS, OVERTS), overrides (STMSPOVERRIDER/STMSPMOVERRIDER),
 *   compression, STMTSFREQR, STMSYNCR periods.
 * triggers: STMSPTER single/multi shot, TRIGSTATUS/TRIGCLEAR, ATB
 *   triggers, TRIG locations.
 * misc: DMA start/stop/status, hardware-event banks and STMHEMCR,
 *   integration mode (STMITCTRL, STMITTRIGGER drive "trigout").
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CFG         0x4C3D200000ULL
#define STIM        0x09000000ULL
#define DEV         "/machine/soc/stm0"
#define KEY         0xC5ACCE55u

#define DMASTARTR   0xC04
#define DMASTOPR    0xC08
#define DMASTATR    0xC0C
#define DMACTLR     0xC10
#define HEER        0xD00
#define HETER       0xD20
#define HEBSR       0xD60
#define HEMCR       0xD64
#define HEEXTMUXR   0xD68
#define SPER        0xE00
#define SPTER       0xE20
#define SPSCR       0xE60
#define SPMSCR      0xE64
#define SPOVER      0xE68
#define SPMOVER     0xE6C
#define SPTRIGCSR   0xE70
#define TCSR        0xE80
#define TSSTIMR     0xE84
#define TSFREQR     0xE8C
#define SYNCR       0xE90
#define AUXCR       0xE94
#define ITTRIGGER   0xEE8
#define ITATBCTR2   0xEF0
#define ITCTRL      0xF00
#define CLAIMSET    0xFA0
#define CLAIMCLR    0xFA4
#define LAR         0xFB0
#define LSR         0xFB4

/* stimulus port @p, location @loc (Arm IHI 0054A Table 3-1) */
#define PORT(p, loc)    (STIM + ((uint64_t)(p) << 8) + (loc))
#define G_DMTS  0x00
#define G_DM    0x08
#define G_DTS   0x10
#define G_D     0x18
#define G_FLAG  0x68
#define G_TRIG  0x78
#define I_D     0x98

static uint32_t rd(QTestState *q, unsigned off)
{
    return qtest_readl(q, CFG + off);
}

static void wr(QTestState *q, unsigned off, uint32_t v)
{
    qtest_writel(q, CFG + off, v);
}

static QDict *qom_get(QTestState *q, const char *prop)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':%s}}", DEV, prop);

    g_assert(qdict_haskey(r, "return"));
    return r;
}

static uint64_t count(QTestState *q, const char *prop)
{
    QDict *r = qom_get(q, prop);
    uint64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static char *last(QTestState *q)
{
    QDict *r = qom_get(q, "last-msg");
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

/* the last packet's text starts with @want */
static void check_last(QTestState *q, const char *want)
{
    g_autofree char *s = last(q);

    if (!g_str_has_prefix(s, want)) {
        g_error("last STM packet '%s', expected '%s...'", s, want);
    }
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, LAR, KEY);
    return q;
}

static void test_reset(void)
{
    static const struct {
        unsigned off;
        uint32_t val;
    } r[] = {
        { DMASTARTR, 0 }, { DMASTOPR, 0 }, { DMASTATR, 0 }, { DMACTLR, 0 },
        { 0xCFC, 0x2 }, { HEER, 0 }, { HETER, 0 }, { HEBSR, 0 },
        { HEMCR, 0 }, { HEEXTMUXR, 0 }, { 0xDF4, 0x80 },
        { 0xDF8, 0x200035 }, { 0xDFC, 0x11 }, { SPER, 0 }, { SPTER, 0 },
        { SPSCR, 0 }, { SPMSCR, 0 }, { SPOVER, 0 }, { SPMOVER, 0 },
        { SPTRIGCSR, 0 }, { TCSR, 0x4 }, { TSSTIMR, 0 }, { TSFREQR, 0 },
        { SYNCR, 0 }, { AUXCR, 0 }, { 0xEA0, 0x6587D1 },
        { 0xEA4, 0x114F2 }, { 0xEA8, 0x7F }, { ITTRIGGER, 0 },
        { 0xEEC, 0 }, { ITATBCTR2, 0 }, { 0xEF4, 0 }, { 0xEF8, 0 },
        { ITCTRL, 0 }, { CLAIMSET, 0xF }, { CLAIMCLR, 0 }, { LAR, 0 },
        { LSR, 0x3 }, { 0xFB8, 0xAA }, { 0xFBC, 0x47710A63 },
        { 0xFC8, 0x10000 }, { 0xFCC, 0x63 }, { 0xFD0, 0x4 }, { 0xFD4, 0 },
        { 0xFD8, 0 }, { 0xFDC, 0 }, { 0xFE0, 0x63 }, { 0xFE4, 0xB9 },
        { 0xFE8, 0x1B }, { 0xFEC, 0 }, { 0xFF0, 0xD }, { 0xFF4, 0x90 },
        { 0xFF8, 0x5 }, { 0xFFC, 0xB1 },
    };
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        g_assert_cmphex(rd(q, r[i].off), ==, r[i].val);
    }
    /* read-only words keep TI's values when written (unlocked) */
    wr(q, LAR, KEY);
    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        if (r[i].off >= 0xFB8 || r[i].off == 0xCFC ||
            (r[i].off >= 0xDF4 && r[i].off <= 0xDFC) ||
            (r[i].off >= 0xEA0 && r[i].off <= 0xEA8)) {
            wr(q, r[i].off, ~r[i].val);
            g_assert_cmphex(rd(q, r[i].off), ==, r[i].val);
        }
    }
    /* TCSR: SYNCEN reads 1, BUSY 0, only EN/TSEN/COMPEN/TRACEID store */
    wr(q, TCSR, 0xFFFFFFFE);
    g_assert_cmphex(rd(q, TCSR), ==, 0x007F0026);
    /* the stimulus ports read 0 */
    g_assert_cmphex(qtest_readl(q, PORT(0, G_D)), ==, 0);
    g_assert_cmphex(qtest_readq(q, PORT(5, I_D)), ==, 0);
    /* a system reset brings TI's values back */
    wr(q, SPER, 0x1234);
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, SPER), ==, 0);
    g_assert_cmphex(rd(q, TCSR), ==, 0x4);
    g_assert_cmphex(rd(q, LSR), ==, 0x3);
    qtest_quit(q);
}

static void test_lock_claim(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, SPER, 0xF);                   /* locked: ignored */
    g_assert_cmphex(rd(q, SPER), ==, 0);
    wr(q, LAR, KEY);
    g_assert_cmphex(rd(q, LSR), ==, 0x1);
    wr(q, SPER, 0xF);
    g_assert_cmphex(rd(q, SPER), ==, 0xF);
    wr(q, LAR, 0);
    g_assert_cmphex(rd(q, LSR), ==, 0x3);
    wr(q, SPER, 0);
    g_assert_cmphex(rd(q, SPER), ==, 0xF);
    wr(q, LAR, KEY);
    wr(q, CLAIMSET, 0x15);              /* bit 4 not implemented */
    g_assert_cmphex(rd(q, CLAIMSET), ==, 0xF);
    g_assert_cmphex(rd(q, CLAIMCLR), ==, 0x5);
    wr(q, CLAIMCLR, 0x1);
    g_assert_cmphex(rd(q, CLAIMCLR), ==, 0x4);
    qtest_quit(q);
}

static void test_ports(void)
{
    QTestState *q = start();
    uint64_t n;

    /* STM off: nothing */
    wr(q, SPER, 0xFFFFFFFF);
    qtest_writel(q, PORT(0, G_D), 1);
    g_assert_cmpuint(count(q, "msg-count"), ==, 0);
    /* enabling makes an ASYNC */
    wr(q, TCSR, 1);
    g_assert_cmpuint(count(q, "msg-count"), ==, 1);
    check_last(q, "ASYNC");
    /* STMSPER bit 0, PORTCTL 0: ports 0, 32, 64 ... */
    wr(q, SPER, 1);
    n = count(q, "msg-count");
    qtest_writel(q, PORT(0, G_D), 0x11223344);
    check_last(q, "M0 C0 D32 G 0x11223344");
    qtest_writel(q, PORT(1, G_D), 2);
    qtest_writel(q, PORT(32, G_D), 3);
    check_last(q, "M0 C32 D32 G 0x3");
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 2);
    /* PORTCTL 3, PORTSEL group 1 (000_0000_0001_1): only port 32 */
    wr(q, SPSCR, (0x3u << 20) | 3);
    qtest_writel(q, PORT(0, G_D), 4);
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 2);
    qtest_writel(q, PORT(32, G_D), 5);
    check_last(q, "M0 C32 D32 G 0x5");
    /* PORTSEL 100_0000_0000_0: every group */
    wr(q, SPSCR, (0x800u << 20) | 3);
    qtest_writel(q, PORT(64, G_D), 6);
    check_last(q, "M0 C64 D32 G 0x6");
    /* PORTCTL 1: the selection is for STMSPTER only */
    wr(q, SPSCR, (0x3u << 20) | 1);
    qtest_writel(q, PORT(0, G_D), 7);
    check_last(q, "M0 C0 D32 G 0x7");
    /* STMSPMSCR: master 1 only (qtest writes as master 0) */
    wr(q, SPSCR, 0);
    wr(q, SPMSCR, (0x3u << 15) | 1);
    n = count(q, "msg-count");
    qtest_writel(q, PORT(0, G_D), 8);
    g_assert_cmpuint(count(q, "msg-count"), ==, n);
    wr(q, SPMSCR, (0x1u << 15) | 1);    /* master 0 */
    qtest_writel(q, PORT(0, G_D), 9);
    check_last(q, "M0 C0 D32 G 0x9");
    /* the top channel, 64-bit and 8-bit data */
    wr(q, SPMSCR, 0);
    wr(q, SPER, 0x80000001);
    qtest_writeq(q, PORT(0xFFFF, G_D), 0x0102030405060708ULL);
    check_last(q, "M0 C65535 D64 G 0x102030405060708");
    qtest_writeb(q, PORT(0, G_D), 0xAB);
    check_last(q, "M0 C0 D8 G 0xab");
    /* reserved and unaligned locations make nothing */
    n = count(q, "msg-count");
    qtest_writel(q, PORT(0, 0x20), 1);
    qtest_writel(q, PORT(0, 0x44), 1);
    qtest_writel(q, PORT(0, G_D + 4), 1);
    g_assert_cmpuint(count(q, "msg-count"), ==, n);
    /* STM off again: nothing */
    wr(q, TCSR, 0);
    qtest_writel(q, PORT(0, G_D), 1);
    g_assert_cmpuint(count(q, "msg-count"), ==, n);
    qtest_quit(q);
}

static void test_packets(void)
{
    QTestState *q = start();

    wr(q, SPER, 1);
    wr(q, TCSR, 1 | (0x22 << 16));
    /* marked; a timestamp location without TSEN has no timestamp */
    qtest_writel(q, PORT(0, G_DM), 1);
    check_last(q, "M0 C0 D32M G 0x1");
    qtest_writel(q, PORT(0, G_DMTS), 2);
    check_last(q, "M0 C0 D32M G 0x2");
    /* TSEN: the TS locations carry a timestamp */
    wr(q, TCSR, 3 | (0x22 << 16));
    qtest_writel(q, PORT(0, G_DTS), 3);
    check_last(q, "M0 C0 D32 G TS 0x3 @");
    qtest_writel(q, PORT(0, G_D), 4);
    check_last(q, "M0 C0 D32 G 0x4");
    /* FORCETS: the next packet only */
    wr(q, TSSTIMR, 1);
    qtest_writel(q, PORT(0, G_D), 5);
    check_last(q, "M0 C0 D32 G TS 0x5 @");
    qtest_writel(q, PORT(0, G_D), 6);
    check_last(q, "M0 C0 D32 G 0x6");
    /* FORCETS without TSEN is ignored */
    wr(q, TCSR, 1);
    wr(q, TSSTIMR, 1);
    wr(q, TCSR, 3);
    qtest_writel(q, PORT(0, G_D), 7);
    check_last(q, "M0 C0 D32 G 0x7");
    /* OVERTS: every packet */
    wr(q, SPOVER, 4);
    qtest_writel(q, PORT(0, G_D), 8);
    check_last(q, "M0 C0 D32 G TS 0x8 @");
    wr(q, SPOVER, 0);
    /* invariant timing location; OVERCTL 1 makes port 0 guaranteed */
    qtest_writel(q, PORT(0, I_D), 9);
    check_last(q, "M0 C0 D32 I 0x9");
    wr(q, SPOVER, (1u << 15) | 1);
    qtest_writel(q, PORT(0, I_D), 10);
    check_last(q, "M0 C0 D32 G 0xa");
    /* OVERCTL 2 on ports 0-1 makes them invariant timing */
    wr(q, SPOVER, (2u << 15) | 2);
    qtest_writel(q, PORT(0, G_D), 11);
    check_last(q, "M0 C0 D32 I 0xb");
    /* STMSPMOVERRIDER: master 1 only, so master 0 is not overridden */
    wr(q, SPMOVER, (0x3u << 15) | 1);
    qtest_writel(q, PORT(0, G_D), 12);
    check_last(q, "M0 C0 D32 G 0xc");
    wr(q, SPMOVER, 0);
    wr(q, SPOVER, 0);
    /* flags and triggers */
    qtest_writel(q, PORT(0, G_FLAG), 0);
    check_last(q, "M0 C0 FLAG G");
    qtest_writel(q, PORT(0, 0x60), 0);
    check_last(q, "M0 C0 FLAG G TS");
    qtest_writel(q, PORT(0, 0xF8), 0);
    check_last(q, "M0 C0 TRIG I");
    /* COMPEN: the value's size */
    wr(q, TCSR, 1 | (1 << 5));
    qtest_writel(q, PORT(0, G_D), 0x12);
    check_last(q, "M0 C0 D8 G 0x12");
    qtest_writeq(q, PORT(0, G_D), 0x12345);
    check_last(q, "M0 C0 D32 G 0x12345");
    /* STMTSFREQR makes a FREQ packet when EN and TSEN */
    wr(q, TSFREQR, 1000);
    check_last(q, "M0 C0 D32 G 0x12345");
    wr(q, TCSR, 3);
    wr(q, TSFREQR, 200000000);
    check_last(q, "FREQ 200000000");
    g_assert_cmphex(rd(q, TSFREQR), ==, 200000000);
    qtest_quit(q);
}

static void test_sync(void)
{
    QTestState *q = start();
    uint64_t n;

    wr(q, SPER, 1);
    wr(q, TCSR, 1);
    /* a write with EN makes an ASYNC at once; COUNT 11:3 stores */
    n = count(q, "msg-count");
    wr(q, SYNCR, 0xFFFF);
    g_assert_cmphex(rd(q, SYNCR), ==, 0x1FF8);
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 1);
    check_last(q, "ASYNC");
    /* MODE 0, 16 bytes: a 32-bit packet is 5 bytes, the 4th reaches it */
    wr(q, SYNCR, 16);
    n = count(q, "msg-count");
    for (int i = 0; i < 3; i++) {
        qtest_writel(q, PORT(0, G_D), i);
    }
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 3);
    qtest_writel(q, PORT(0, G_D), 3);
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 5);
    check_last(q, "ASYNC");
    /* MODE 1, N = 5: 32 bytes; 7 packets (35) */
    wr(q, SYNCR, (1 << 12) | (5 << 7));
    n = count(q, "msg-count");
    for (int i = 0; i < 6; i++) {
        qtest_writel(q, PORT(0, G_D), i);
    }
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 6);
    qtest_writel(q, PORT(0, G_D), 6);
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 8);
    /* 0: no periodic ASYNC */
    wr(q, SYNCR, 0);
    n = count(q, "msg-count");
    for (int i = 0; i < 20; i++) {
        qtest_writel(q, PORT(0, G_D), i);
    }
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 20);
    qtest_quit(q);
}

static void test_triggers(void)
{
    QTestState *q = start();
    uint64_t t;

    wr(q, SPER, 3);
    wr(q, SPTER, 1);
    wr(q, TCSR, 1 | (0x15 << 16));
    /* multi-shot: every match; TRIGSTATUS reads 0 */
    t = count(q, "trig-count");
    qtest_writel(q, PORT(0, G_D), 1);
    qtest_writel(q, PORT(0, G_D), 2);
    qtest_writel(q, PORT(1, G_D), 3);    /* no trigger enable */
    g_assert_cmpuint(count(q, "trig-count"), ==, t + 2);
    g_assert_cmphex(rd(q, SPTRIGCSR), ==, 0);
    /* single-shot: the first only, until TRIGCLEAR */
    wr(q, SPTRIGCSR, 1);
    qtest_writel(q, PORT(0, G_D), 4);
    qtest_writel(q, PORT(0, G_D), 5);
    g_assert_cmpuint(count(q, "trig-count"), ==, t + 3);
    g_assert_cmphex(rd(q, SPTRIGCSR), ==, 3);
    wr(q, SPTRIGCSR, 1 | 4);
    g_assert_cmphex(rd(q, SPTRIGCSR), ==, 1);
    /* ATBTRIGEN_TE: the ATB trigger with TRACEID */
    wr(q, SPTRIGCSR, 1 | 8);
    qtest_writel(q, PORT(0, G_D), 6);
    g_assert_cmpuint(count(q, "trig-count"), ==, t + 4);
    check_last(q, "M0 C0 D32 G 0x6");   /* the ATB trigger came first */
    wr(q, SPTRIGCSR, 1 | 4 | 8);
    qtest_writel(q, PORT(0, 0x78), 0);  /* a TRIG location: SW trigger */
    g_assert_cmpuint(count(q, "trig-count"), ==, t + 6);
    check_last(q, "M0 C0 TRIG G");
    /* PORTCTL 1, group 1: port 0's trigger enable no longer applies */
    wr(q, SPTRIGCSR, 0);
    wr(q, SPSCR, (0x3u << 20) | 1);
    t = count(q, "trig-count");
    qtest_writel(q, PORT(0, G_D), 7);
    g_assert_cmpuint(count(q, "trig-count"), ==, t);
    qtest_writel(q, PORT(32, G_D), 8);
    g_assert_cmpuint(count(q, "trig-count"), ==, t + 1);
    /* ATBTRIGEN_DIR on a TRIG location; a disabled port triggers nothing */
    wr(q, SPSCR, 0);
    wr(q, SPTRIGCSR, 0x10);
    qtest_writel(q, PORT(0, 0x78), 0);
    check_last(q, "M0 C0 TRIG G");
    wr(q, SPER, 0);
    t = count(q, "trig-count");
    qtest_writel(q, PORT(0, 0x78), 0);
    qtest_writel(q, PORT(0, G_D), 0);
    g_assert_cmpuint(count(q, "trig-count"), ==, t);
    qtest_quit(q);
}

static void test_atb_trigger_text(void)
{
    QTestState *q = start();

    wr(q, SPER, 1);
    wr(q, SPTER, 1);
    wr(q, SPTRIGCSR, 8);
    wr(q, TCSR, 1 | (0x15 << 16));
    /* a FLAG location matched by STMSPTER: the ATB trigger, then FLAG */
    wr(q, SPTRIGCSR, 0);
    wr(q, SPTRIGCSR, 0x10);
    qtest_writel(q, PORT(0, 0x78), 0);
    check_last(q, "M0 C0 TRIG G");
    /* with no packet after it, the ATB trigger is the last */
    wr(q, SPTRIGCSR, 8);
    wr(q, SPER, 1);
    wr(q, TCSR, 1 | (0x15 << 16));
    qtest_writel(q, PORT(0, G_FLAG), 0);
    check_last(q, "M0 C0 FLAG G");
    qtest_quit(q);
}

static void test_dma_he(void)
{
    QTestState *q = start();

    /* DMA: START makes STATUS 1, STOP 0; writes of 0 do nothing */
    wr(q, DMASTARTR, 0);
    g_assert_cmphex(rd(q, DMASTATR), ==, 0);
    wr(q, DMASTARTR, 1);
    g_assert_cmphex(rd(q, DMASTATR), ==, 1);
    g_assert_cmphex(rd(q, DMASTARTR), ==, 0);
    wr(q, DMASTOPR, 0);
    g_assert_cmphex(rd(q, DMASTATR), ==, 1);
    wr(q, DMASTOPR, 1);
    g_assert_cmphex(rd(q, DMASTATR), ==, 0);
    wr(q, DMACTLR, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, DMACTLR), ==, 0xC);
    /* hardware events: two banks of 32 (NUMHE 64) */
    wr(q, HEER, 0xA5A5A5A5);
    wr(q, HETER, 0x0F0F0F0F);
    wr(q, HEBSR, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, HEBSR), ==, 1);
    g_assert_cmphex(rd(q, HEER), ==, 0);
    g_assert_cmphex(rd(q, HETER), ==, 0);
    wr(q, HEER, 0x5A5A5A5A);
    wr(q, HETER, 0xF0F0F0F0);
    wr(q, HEBSR, 0);
    g_assert_cmphex(rd(q, HEER), ==, 0xA5A5A5A5);
    g_assert_cmphex(rd(q, HETER), ==, 0x0F0F0F0F);
    wr(q, HEBSR, 1);
    g_assert_cmphex(rd(q, HEER), ==, 0x5A5A5A5A);
    g_assert_cmphex(rd(q, HETER), ==, 0xF0F0F0F0);
    /* STMHEMCR: ERRDETECT (R), TRIGSTATUS (R), TRIGCLEAR (W) read 0 */
    wr(q, HEMCR, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, HEMCR), ==, 0x93);
    wr(q, HEEXTMUXR, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, HEEXTMUXR), ==, 0xFF);
    wr(q, AUXCR, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, AUXCR), ==, 0x87);
    qtest_quit(q);
}

static void test_integration(void)
{
    QTestState *q = start();
    uint64_t n;

    qtest_irq_intercept_out_named(q, DEV, "trigout");
    /* outside integration mode STMITTRIGGER drives nothing */
    wr(q, ITTRIGGER, 0xF);
    for (int i = 0; i < 4; i++) {
        g_assert_false(qtest_get_irq(q, i));
    }
    wr(q, ITCTRL, 0xFFFFFFFF);
    g_assert_cmphex(rd(q, ITCTRL), ==, 1);
    wr(q, ITTRIGGER, 0x5);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    g_assert_true(qtest_get_irq(q, 2));
    g_assert_false(qtest_get_irq(q, 3));
    g_assert_cmphex(rd(q, ITTRIGGER), ==, 0);   /* write-only */
    wr(q, ITTRIGGER, 0xA);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_true(qtest_get_irq(q, 3));
    /* integration mode: stimulus writes trace nothing */
    wr(q, SPER, 1);
    wr(q, TCSR, 1);
    n = count(q, "msg-count");
    qtest_writel(q, PORT(0, G_D), 1);
    g_assert_cmpuint(count(q, "msg-count"), ==, n);
    g_assert_cmphex(rd(q, ITATBCTR2), ==, 0);
    /* leaving it lowers the outputs */
    wr(q, ITCTRL, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_false(qtest_get_irq(q, i));
    }
    qtest_writel(q, PORT(0, G_D), 2);
    g_assert_cmpuint(count(q, "msg-count"), ==, n + 1);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-stm/reset", test_reset);
    qtest_add_func("/j784s4-stm/lock-claim", test_lock_claim);
    qtest_add_func("/j784s4-stm/ports", test_ports);
    qtest_add_func("/j784s4-stm/packets", test_packets);
    qtest_add_func("/j784s4-stm/sync", test_sync);
    qtest_add_func("/j784s4-stm/triggers", test_triggers);
    qtest_add_func("/j784s4-stm/atb-trigger", test_atb_trigger_text);
    qtest_add_func("/j784s4-stm/dma-he", test_dma_he);
    qtest_add_func("/j784s4-stm/integration", test_integration);
    return g_test_run();
}
