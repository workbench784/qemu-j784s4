/*
 * QTest for the J784S4 DDRSS model's LPDDR4 mode registers: the
 * controller's mode register data words (MRx_DATA_Fn_c, MR13/16/17/23,
 * MRSINGLE_DATA_c, MRW_DFS_UPDATE_FRC, FSP_PHY_UPDATE_MRW, FSP_WR/OP_
 * CURRENT, NO_MRW_INIT, DFIBUS_FREQ_INIT, PWRUP_SREFRESH_EXIT): their
 * resets and access, the init's mode register writes, the single write
 * (WRITE_MODEREG bit 23), the FSP write (bit 26) and a hardware DFS with
 * the memory's two frequency set point copies (MR13 FSP-WR), read back
 * with READ_MODEREG. The PI's mode register programming at init
 * (PI_DRAM_INIT_EN, TI's EVM setting, with the PI's PI_MRx_DATA words,
 * PI_CS_MAP, PI_PWRUP_SREFRESH_EXIT, PI_NO_MRW_INIT, DFIBUS_BOOT_FREQ) and
 * FSP_OP/WR_CURRENT after the init. The automatic MR4 temperature check
 * (MRR_TEMPCHK_NORM_THRESHOLD_Fn, AUTO_TEMPCHK_VAL_0/1, INT_STATUS_0 bit 28)
 * as TI's Linux driver drivers/memory/k3-ddr.c uses it. MRW_STATUS
 * (READ_MODEREG 7:0) bit 0 for a write to a chip select the controller
 * lacks.
 *
 * TI: register workbook sheet 79 (DDRSS0, the same for DDRSS0-3: CTL_19-21,
 * CTL_88, CTL_159-164, CTL_175-192, CTL_278, CTL_293-296, PI_14, PI_134,
 * PI_135, PI_139, PI_259-266, PI_275-298); TRM SPRUJ52E 8.2.3.6.9,
 * 8.2.3.6.10.1.1-3, 8.2.3.8.1. The memory's side
 * (which registers have two copies, which are writable) is JEDEC LPDDR4's.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define NDDR                4
#define CTL(n)              (0x02990000ULL + (n) * 0x20000)
#define C(k)                (4 * (k))
#define P(k)                (0x2000 + 4 * (k))

#define NO_MRW_REG          C(19)       /* NO_MRW_INIT 16 */
#define NO_MRW_INIT         (1u << 16)
#define FREQ_INIT_REG       C(20)       /* DFIBUS_FREQ_INIT 25:24 */
#define SREF_EXIT_REG       C(88)       /* PWRUP_SREFRESH_EXIT 0 */
#define WRITE_MODEREG       C(159)
#define MRW_GO              (1u << 25)
#define MRW_FSP             (1u << 26)
#define MRW_ALL             (1u << 24)
#define MRW_ONE             (1u << 23)
#define READ_MODEREG        C(160)
#define MRR_DATA            C(161)
#define MRW_PROG_ERR        (1u << 0)   /* MRW_STATUS, READ_MODEREG 7:0 */
#define SS(n)               (0x02980000ULL + (n) * 0x20000)
#define PERF_CNT_SEL        0x100
#define PERF_CNT1           0x104
#define DFS_FRC_REG         C(164)      /* MRW_DFS_UPDATE_FRC 1:0 */
#define MR23_REG            C(190)
#define PHY_MRW_REG         C(191)      /* FSP_PHY_UPDATE_MRW 24 */
#define FSP_REG             C(192)      /* FSP_WR_CURRENT 24, _OP_ 16 */
#define CS_MAP_REG          C(278)      /* CS_MAP 17:16 */
#define INT_STATUS_0        C(293)
#define INT_STATUS_1        C(294)
#define INT_ACK_0           C(295)
#define INT_ACK_1           C(296)
#define MR_READ_DONE        (1u << 27)  /* INT_STATUS_0 */
#define MR_WRITE_DONE_1     (1u << 2)   /* INT_STATUS_1: interrupt 34 */

#define FSP_CLKCHNG_REQ(n)  (0x00114080ULL + 0x10 * (n))
#define FSP_CLKCHNG_ACK(n)  (0x001140c0ULL + 0x10 * (n))
#define CHNG_FSP_REQ(n)     (0x00114000ULL + 0x10 * (n))
#define CHNG_FSP_ACK(n)     (0x00114004ULL + 0x10 * (n))
#define DFS_EN_REG          C(149)      /* DFS_ENABLE 24 */

/* the words of this test: offset, the R/W bits of sheet 79 (resets 0) */
static const struct {
    const char *name;
    uint32_t off;
    uint32_t rw;
} regs[] = {
    { "CTL_19", C(19), 0x01010100 }, { "CTL_20", C(20), 0x03013f01 },
    { "CTL_88", C(88), 0x07010101 }, { "CTL_164", C(164), 0x03ff0003 },
    { "CTL_175", C(175), 0xffffffff }, { "CTL_176", C(176), 0xffffffff },
    { "CTL_177", C(177), 0xffffffff }, { "CTL_178", C(178), 0xffff00ff },
    { "CTL_179", C(179), 0xffffffff }, { "CTL_180", C(180), 0xffffffff },
    { "CTL_181", C(181), 0xff00ffff }, { "CTL_182", C(182), 0xffffffff },
    { "CTL_183", C(183), 0xffffffff }, { "CTL_184", C(184), 0xffffffff },
    { "CTL_185", C(185), 0x00ffffff }, { "CTL_186", C(186), 0xffffffff },
    { "CTL_187", C(187), 0xffffffff }, { "CTL_188", C(188), 0xffffffff },
    { "CTL_189", C(189), 0xffffff00 }, { "CTL_190", C(190), 0x010101ff },
    { "CTL_191", C(191), 0x01000000 }, { "CTL_192", C(192), 0x01010101 },
    { "CTL_21", C(21), 0x1f1f1f03 }, { "PI_14", P(14), 0x0f011f0f },
    { "PI_134", P(134), 0x0101010f }, { "PI_135", P(135), 0x01010100 },
    { "PI_139", P(139), 0xffff0101 }, { "PI_259", P(259), 0xff0f0f0f },
    { "PI_260", P(260), 0xffffffff }, { "PI_261", P(261), 0xffffffff },
    { "PI_262", P(262), 0xffffffff }, { "PI_263", P(263), 0xffffffff },
    { "PI_264", P(264), 0xffffffff }, { "PI_265", P(265), 0xffffffff },
    { "PI_266", P(266), 0x0fffffff },
};
/* PI_275-298 (PI_MRx_DATA_F<f>_<c>): every bit R/W, reset 0 */
#define PI_MR_FSP_FIRST     275
#define PI_MR_FSP_LAST      298

/*
 * MRx_DATA_F<copy>_<chip> (TRM 8.2.3.6.10.1.1): CTL word, shift; MR12
 * and MR14 (written by the controller only with FSP_PHY_UPDATE_MRW 0)
 * last
 */
#define F(w, sh)            { C(w), sh }
static const struct {
    unsigned mr;
    struct {
        uint32_t off;
        unsigned shift;
    } f[2][3];
} mrs[] = {
    { 1, { { F(175, 0), F(175, 16), F(176, 0) },
           { F(182, 16), F(183, 0), F(183, 16) } } },
    { 2, { { F(175, 8), F(175, 24), F(176, 8) },
           { F(182, 24), F(183, 8), F(183, 24) } } },
    { 3, { { F(176, 24), F(177, 0), F(177, 8) },
           { F(184, 8), F(184, 16), F(184, 24) } } },
    { 11, { { F(178, 16), F(178, 24), F(179, 0) },
            { F(186, 0), F(186, 8), F(186, 16) } } },
    { 22, { { F(181, 24), F(182, 0), F(182, 8) },
            { F(189, 8), F(189, 16), F(189, 24) } } },
    { 12, { { F(179, 8), F(179, 16), F(179, 24) },
            { F(186, 24), F(187, 0), F(187, 8) } } },
    { 14, { { F(180, 8), F(180, 16), F(180, 24) },
            { F(187, 24), F(188, 0), F(188, 8) } } },
};
#define MRS_ALWAYS          5
/* MR13_DATA_c, MR16_DATA_c, MR17_DATA_c, MRSINGLE_DATA_c */
static const struct {
    uint32_t off;
    unsigned shift;
} mr13[2] = { F(180, 0), F(187, 16) }, mr16[2] = { F(181, 0), F(188, 16) },
  mr17[2] = { F(181, 8), F(188, 24) }, single[2] = { F(176, 16), F(184, 0) };
#undef F

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* CTRL_MMR0 partition 5 (the DDR registers) unlocked */
    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    return qts;
}

static uint32_t rd(QTestState *qts, int n, uint32_t off)
{
    return qtest_readl(qts, CTL(n) + off);
}

static void wr(QTestState *qts, int n, uint32_t off, uint32_t v)
{
    qtest_writel(qts, CTL(n) + off, v);
}

static void set_byte(QTestState *qts, int n, uint32_t off, unsigned shift,
                     uint8_t v)
{
    wr(qts, n, off, (rd(qts, n, off) & ~(0xffu << shift)) |
                    ((uint32_t)v << shift));
}

/* the test's MRx_DATA value of a copy and chip */
static uint8_t val(unsigned mr, unsigned cs, unsigned copy)
{
    return (mr * 5 + cs * 0x40 + copy * 0x11 + 1) & 0xff;
}

/* every MRx_DATA_F<copy>_<chip>, MR13 (FSP-WR = chip), MR16/17/23 */
static void config(QTestState *qts, int n)
{
    for (unsigned cs = 0; cs < 2; cs++) {
        for (size_t k = 0; k < G_N_ELEMENTS(mrs); k++) {
            for (unsigned f = 0; f < 3; f++) {
                set_byte(qts, n, mrs[k].f[cs][f].off, mrs[k].f[cs][f].shift,
                         val(mrs[k].mr, cs, f));
            }
        }
        set_byte(qts, n, mr13[cs].off, mr13[cs].shift, cs ? 0x48 : 0x08);
        set_byte(qts, n, mr16[cs].off, mr16[cs].shift, 0x16 + cs);
        set_byte(qts, n, mr17[cs].off, mr17[cs].shift, 0x17 + cs);
    }
    wr(qts, n, MR23_REG, 0x23);
    wr(qts, n, CS_MAP_REG, 3u << 16);
    wr(qts, n, FREQ_INIT_REG, 1u << 24);
}

/* an LPDDR4 init with its frequency handshakes */
static void lp4_init(QTestState *qts, int n)
{
    int hs = 0;

    wr(qts, n, C(0), 0xb00);
    wr(qts, n, C(0), 0xb01);
    while (qtest_readl(qts, FSP_CLKCHNG_REQ(n)) & 0x80) {
        g_assert_cmpint(hs, <, 8);
        qtest_writel(qts, FSP_CLKCHNG_ACK(n), 1);
        qtest_writel(qts, FSP_CLKCHNG_ACK(n), 0);
        hs++;
    }
    g_assert_cmphex(rd(qts, n, INT_STATUS_0) & (1u << 9), ==, 1u << 9);
}

static uint8_t mrr(QTestState *qts, int n, unsigned cs, unsigned mr)
{
    uint32_t v;

    wr(qts, n, INT_ACK_0, MR_READ_DONE);
    wr(qts, n, READ_MODEREG, 1u << 24 | cs << 16 | mr << 8);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0) & MR_READ_DONE, ==,
                    MR_READ_DONE);
    /* the trigger reads back 0 (7:0: MRW_STATUS) */
    g_assert_cmphex(rd(qts, n, READ_MODEREG) & ~0xffu, ==,
                    cs << 16 | mr << 8);
    v = rd(qts, n, MRR_DATA);
    g_assert_cmphex(v >> 8, ==, cs);
    return v & 0xff;
}

static void mrw(QTestState *qts, int n, uint32_t cmd)
{
    wr(qts, n, INT_ACK_1, MR_WRITE_DONE_1);
    wr(qts, n, WRITE_MODEREG, cmd | MRW_GO);
    g_assert_cmphex(rd(qts, n, INT_STATUS_1) & MR_WRITE_DONE_1, ==,
                    MR_WRITE_DONE_1);
    g_assert_cmphex(rd(qts, n, WRITE_MODEREG), ==, cmd);
}

/* a single write of @v to MR @mr of chip @cs */
static void mrw_one(QTestState *qts, int n, unsigned cs, unsigned mr,
                    uint8_t v)
{
    set_byte(qts, n, single[cs].off, single[cs].shift, v);
    mrw(qts, n, MRW_ONE | cs << 8 | mr);
}

static void check_copy(QTestState *qts, int n, unsigned cs, unsigned copy,
                       size_t count)
{
    for (size_t k = 0; k < count; k++) {
        uint8_t got = mrr(qts, n, cs, mrs[k].mr);

        if (got != val(mrs[k].mr, cs, copy)) {
            g_error("DDRSS%d chip %u MR%u: 0x%02x, expected 0x%02x (copy %u)",
                    n, cs, mrs[k].mr, got, val(mrs[k].mr, cs, copy), copy);
        }
    }
}

/* resets 0, R/W fields stored, R fields read 0 */
static void test_access(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        for (size_t k = 0; k < G_N_ELEMENTS(regs); k++) {
            uint32_t v = rd(qts, n, regs[k].off);

            if (v) {
                g_error("DDRSS%d %s reset: 0x%08x", n, regs[k].name, v);
            }
            wr(qts, n, regs[k].off, 0xffffffff);
            v = rd(qts, n, regs[k].off);
            if (v != regs[k].rw) {
                g_error("DDRSS%d %s: 0x%08x, expected 0x%08x", n,
                        regs[k].name, v, regs[k].rw);
            }
            wr(qts, n, regs[k].off, 0);
            g_assert_cmphex(rd(qts, n, regs[k].off), ==, 0);
        }
        for (unsigned w = PI_MR_FSP_FIRST; w <= PI_MR_FSP_LAST; w++) {
            g_assert_cmphex(rd(qts, n, P(w)), ==, 0);
            wr(qts, n, P(w), 0xffffffff);
            g_assert_cmphex(rd(qts, n, P(w)), ==, 0xffffffff);
            wr(qts, n, P(w), 0);
            g_assert_cmphex(rd(qts, n, P(w)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * The init writes MR13_DATA_c, then copy DFIBUS_FREQ_INIT (1) into the set
 * point MR13 bit 6 selects, MR16/17/23; the other set point stays 0
 */
static void test_init(void)
{
    QTestState *qts = start();
    uint32_t perf;

    for (int n = 0; n < NDDR; n++) {
        config(qts, n);
        g_assert_cmphex(mrr(qts, n, 0, 1), ==, 0);
        lp4_init(qts, n);
        for (unsigned cs = 0; cs < 2; cs++) {
            check_copy(qts, n, cs, 1, G_N_ELEMENTS(mrs));
            g_assert_cmphex(mrr(qts, n, cs, 13), ==, cs ? 0x48 : 0x08);
            g_assert_cmphex(mrr(qts, n, cs, 16), ==, 0x16 + cs);
            g_assert_cmphex(mrr(qts, n, cs, 17), ==, 0x17 + cs);
            g_assert_cmphex(mrr(qts, n, cs, 23), ==, 0x23);
            /* MR4 the model's 03h, the read only MR5 and MR8 0 */
            g_assert_cmphex(mrr(qts, n, cs, 4), ==, 0x03);
            g_assert_cmphex(mrr(qts, n, cs, 5), ==, 0);
            g_assert_cmphex(mrr(qts, n, cs, 8), ==, 0);
        }
        /* chip 0's other set point (FSP-WR 1 by a single MR13 write) */
        mrw_one(qts, n, 0, 13, 0x48);
        g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0x48);
        g_assert_cmphex(mrr(qts, n, 0, 1), ==, 0);
        mrw_one(qts, n, 0, 1, 0x5a);
        g_assert_cmphex(mrr(qts, n, 0, 1), ==, 0x5a);
        mrw_one(qts, n, 0, 13, 0x08);
        g_assert_cmphex(mrr(qts, n, 0, 1), ==, val(1, 0, 1));
        /* MR16 has one copy; MR5 and chip 2 are not written */
        mrw_one(qts, n, 0, 16, 0x61);
        g_assert_cmphex(mrr(qts, n, 0, 16), ==, 0x61);
        mrw_one(qts, n, 0, 5, 0x77);
        g_assert_cmphex(mrr(qts, n, 0, 5), ==, 0);
        /*
         * chip select 2 (no such chip): MRW_STATUS bit 0, the programming
         * error, no Mode Register Write command counted (PERF_CNT_SEL 7h);
         * the next write that reaches a chip clears it
         */
        qtest_writel(qts, SS(n) + PERF_CNT_SEL, 7);
        perf = qtest_readl(qts, SS(n) + PERF_CNT1);
        g_assert_cmphex(rd(qts, n, READ_MODEREG) & 0xff, ==, 0);
        mrw(qts, n, MRW_ONE | 2 << 8 | 1);
        g_assert_cmphex(rd(qts, n, READ_MODEREG) & 0xff, ==, MRW_PROG_ERR);
        g_assert_cmphex(qtest_readl(qts, SS(n) + PERF_CNT1), ==, perf);
        g_assert_cmphex(mrr(qts, n, 2, 1), ==, 0);
        g_assert_cmphex(mrr(qts, n, 1, 1), ==, val(1, 1, 1));
        g_assert_cmphex(rd(qts, n, READ_MODEREG) & 0xff, ==, MRW_PROG_ERR);
        mrw(qts, n, MRW_ALL | MRW_ONE | 2 << 8 | 16);  /* bit 24: 15:8 unused */
        g_assert_cmphex(rd(qts, n, READ_MODEREG) & 0xff, ==, 0);
        g_assert_cmphex(qtest_readl(qts, SS(n) + PERF_CNT1), ==, perf + 1);
        g_assert_cmphex(mrr(qts, n, 0, 16), ==, 0x77);  /* MRSINGLE_DATA_0 */
    }
    qtest_quit(qts);
}

/* chip select map, NO_MRW_INIT, PWRUP_SREFRESH_EXIT, FSP_PHY_UPDATE_MRW */
static void test_init_options(void)
{
    QTestState *qts = start();
    int n = 1;

    /* one chip select: chip 1 not written; FSP_PHY_UPDATE_MRW: no MR12/14 */
    config(qts, n);
    wr(qts, n, CS_MAP_REG, 1u << 16);
    wr(qts, n, PHY_MRW_REG, 1u << 24);
    wr(qts, n, FREQ_INIT_REG, 2u << 24);
    lp4_init(qts, n);
    check_copy(qts, n, 0, 2, MRS_ALWAYS);
    g_assert_cmphex(mrr(qts, n, 0, 12), ==, 0);
    g_assert_cmphex(mrr(qts, n, 0, 14), ==, 0);
    g_assert_cmphex(mrr(qts, n, 1, 1), ==, 0);
    g_assert_cmphex(mrr(qts, n, 1, 13), ==, 0);

    /* PWRUP_SREFRESH_EXIT: the memory keeps its values */
    wr(qts, n, SREF_EXIT_REG, 1);
    wr(qts, n, FREQ_INIT_REG, 0);
    lp4_init(qts, n);
    check_copy(qts, n, 0, 2, MRS_ALWAYS);

    /* NO_MRW_INIT: the memory's reset values (0) */
    wr(qts, n, SREF_EXIT_REG, 0);
    wr(qts, n, NO_MRW_REG, NO_MRW_INIT);
    lp4_init(qts, n);
    g_assert_cmphex(mrr(qts, n, 0, 1), ==, 0);
    g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0);

    /* both cleared: copy 0 written */
    wr(qts, n, NO_MRW_REG, 0);
    lp4_init(qts, n);
    check_copy(qts, n, 0, 0, MRS_ALWAYS);
    qtest_quit(qts);
}

/*
 * The FSP write (TRM 8.2.3.6.10.1.2): MR13 = MR13_DATA_c with bit 6
 * FSP_WR_CURRENT and bit 7 FSP_OP_CURRENT, then copy MRW_DFS_UPDATE_FRC
 * of MR1/2/3/11/22 (MR12/14 too with FSP_PHY_UPDATE_MRW 0) into FSP-WR
 */
static void test_fsp_write(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        config(qts, n);
        lp4_init(qts, n);

        /* both chips, set point 1 (in use too), copy 2, without MR12/14 */
        wr(qts, n, FSP_REG, 1u << 24 | 1u << 16);
        wr(qts, n, DFS_FRC_REG, 2);
        wr(qts, n, PHY_MRW_REG, 1u << 24);
        mrw(qts, n, MRW_FSP | MRW_ALL);
        for (unsigned cs = 0; cs < 2; cs++) {
            g_assert_cmphex(mrr(qts, n, cs, 13), ==, 0xc8);
            check_copy(qts, n, cs, 2, MRS_ALWAYS);
        }
        /* chip 0's set point 1 had no MR12/14; chip 1's has copy 1's */
        g_assert_cmphex(mrr(qts, n, 0, 12), ==, 0);
        g_assert_cmphex(mrr(qts, n, 0, 14), ==, 0);
        g_assert_cmphex(mrr(qts, n, 1, 12), ==, val(12, 1, 1));
        g_assert_cmphex(mrr(qts, n, 1, 14), ==, val(14, 1, 1));

        /* chip 0 alone, set point 0, copy 0 with MR12/14 */
        wr(qts, n, FSP_REG, 0);
        wr(qts, n, DFS_FRC_REG, 0);
        wr(qts, n, PHY_MRW_REG, 0);
        mrw(qts, n, MRW_FSP | 0 << 8);
        g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0x08);
        check_copy(qts, n, 0, 0, G_N_ELEMENTS(mrs));
        /* chip 1 unchanged: set point 1, copy 2 */
        g_assert_cmphex(mrr(qts, n, 1, 13), ==, 0xc8);
        check_copy(qts, n, 1, 2, MRS_ALWAYS);

        /* MRW_DFS_UPDATE_FRC 3 (no copy): MR13 alone */
        wr(qts, n, FSP_REG, 1u << 24);
        wr(qts, n, DFS_FRC_REG, 3);
        mrw(qts, n, MRW_FSP | 1 << 8);
        g_assert_cmphex(mrr(qts, n, 1, 13), ==, 0x48);
        check_copy(qts, n, 1, 2, MRS_ALWAYS);
    }
    qtest_quit(qts);
}

/* a processor initiated frequency change to copy @type */
static void proc_change(QTestState *qts, int n, uint32_t type)
{
    qtest_writel(qts, CHNG_FSP_REQ(n), type);
    qtest_writel(qts, CHNG_FSP_REQ(n), 0x100 | type);
    g_assert_cmphex(qtest_readl(qts, CHNG_FSP_ACK(n)), ==, 0x80);
    qtest_writel(qts, CHNG_FSP_REQ(n), type);
}

/*
 * A hardware DFS (DFS_ENABLE, TRM 8.2.3.6.10.1.3): the copy changed to
 * goes into the new set point, MR13 ends with FSP-OP = FSP-WR = it
 */
static void test_dfs(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        config(qts, n);
        wr(qts, n, DFS_EN_REG, 1u << 24);
        lp4_init(qts, n);
        g_assert_cmphex(rd(qts, n, FSP_REG), ==, 0);

        proc_change(qts, n, 2);
        g_assert_cmphex(rd(qts, n, FSP_REG) & 0x01010000, ==, 1u << 16);
        for (unsigned cs = 0; cs < 2; cs++) {
            g_assert_cmphex(mrr(qts, n, cs, 13), ==, 0xc0);
            check_copy(qts, n, cs, 2, G_N_ELEMENTS(mrs));
        }

        proc_change(qts, n, 0);
        g_assert_cmphex(rd(qts, n, FSP_REG) & 0x01010000, ==, 1u << 24);
        for (unsigned cs = 0; cs < 2; cs++) {
            g_assert_cmphex(mrr(qts, n, cs, 13), ==, 0x00);
            check_copy(qts, n, cs, 0, G_N_ELEMENTS(mrs));
            /* set point 1 still holds copy 2 */
            mrw_one(qts, n, cs, 13, 0x40);
            check_copy(qts, n, cs, 2, G_N_ELEMENTS(mrs));
        }
    }
    qtest_quit(qts);
}

/*
 * The PI's words: PI_MRx_DATA_F<f>_<c> (MR1/2/3/11 in PI_(275 + 6 c + 2 f),
 * MR12/14/22/23 in the next word), PI_MR13/15/16/17/20/32/40_DATA_c
 * (seven bytes per chip select from PI_259 bits 31:24)
 */
static const unsigned pi_fsp_mrs[] = { 1, 2, 3, 11, 12, 14, 22, 23 };
static const unsigned pi_one_mrs[] = { 13, 15, 16, 17, 20, 32, 40 };
#define PI_TRAINED          G_N_ELEMENTS(pi_fsp_mrs)    /* all set points */

static uint8_t pval(unsigned mr, unsigned cs, unsigned copy)
{
    return (mr * 7 + cs * 0x30 + copy * 0x0b + 0x80) & 0xff;
}

static void set_pi_byte(QTestState *qts, int n, unsigned b, uint8_t v)
{
    set_byte(qts, n, P(0) + (b & ~3u), 8 * (b & 3), v);
}

/* every PI_MRx word of chip selects 0-3; PI_MR13_DATA_c = @mr13 */
static void pi_config(QTestState *qts, int n, uint8_t mr13)
{
    for (unsigned cs = 0; cs < 4; cs++) {
        for (unsigned f = 0; f < 3; f++) {
            for (unsigned k = 0; k < G_N_ELEMENTS(pi_fsp_mrs); k++) {
                set_pi_byte(qts, n, 4 * (275 + 6 * cs + 2 * f + k / 4) + k % 4,
                            pval(pi_fsp_mrs[k], cs, f));
            }
        }
        for (unsigned k = 0; k < G_N_ELEMENTS(pi_one_mrs); k++) {
            set_pi_byte(qts, n, 4 * 259 + 3 + 7 * cs + k,
                        k ? pval(pi_one_mrs[k], cs, 0) : mr13);
        }
    }
    wr(qts, n, P(139), 1u << 8);            /* PI_DRAM_INIT_EN */
    wr(qts, n, NO_MRW_REG, NO_MRW_INIT);    /* as TI's EVM */
}

static void check_pi_copy(QTestState *qts, int n, unsigned cs,
                          unsigned copy)
{
    /* MR23 has one copy: the last one written */
    for (size_t k = 0; k < PI_TRAINED - 1; k++) {
        uint8_t got = mrr(qts, n, cs, pi_fsp_mrs[k]);

        if (got != pval(pi_fsp_mrs[k], cs, copy)) {
            g_error("DDRSS%d chip %u MR%u: 0x%02x, expected 0x%02x (PI copy "
                    "%u)", n, cs, pi_fsp_mrs[k], got,
                    pval(pi_fsp_mrs[k], cs, copy), copy);
        }
    }
}

/*
 * TI's way (TRM 8.2.3.8.1): PI_DRAM_INIT_EN with the controller's
 * NO_MRW_INIT; two ranks (PI_CS_MAP f): five handshakes, copies 1, 2, 0, 1,
 * 2, each into the set point not in use: set point 1 ends with copy 2,
 * set point 0 with copy 1, MR13 = PI_MR13_DATA_c with FSP-OP = FSP-WR = 1,
 * and CTL_192 reports set point 1 (DFS_ALWAYS_WRITE_FSP kept)
 */
static void test_pi_init(void)
{
    QTestState *qts = start();

    for (int n = 0; n < NDDR; n++) {
        config(qts, n);
        pi_config(qts, n, 0x08);
        wr(qts, n, P(14), 0x0800000f);
        wr(qts, n, FSP_REG, 1);
        lp4_init(qts, n);
        g_assert_cmphex(rd(qts, n, FSP_REG), ==, 0x01010001);
        for (unsigned cs = 0; cs < 2; cs++) {
            g_assert_cmphex(mrr(qts, n, cs, 13), ==, 0xc8);
            check_pi_copy(qts, n, cs, 2);
            g_assert_cmphex(mrr(qts, n, cs, 23), ==, pval(23, cs, 2));
            for (unsigned k = 1; k < G_N_ELEMENTS(pi_one_mrs); k++) {
                g_assert_cmphex(mrr(qts, n, cs, pi_one_mrs[k]), ==,
                                pval(pi_one_mrs[k], cs, 0));
            }
            /* the other set point */
            mrw_one(qts, n, cs, 13, 0x88);
            check_pi_copy(qts, n, cs, 1);
        }
    }
    qtest_quit(qts);
}

/*
 * One rank (PI_CS_MAP 5): three handshakes (1, 2, 0), chip 1 not written;
 * PI_MR13_DATA with FSP-OP 1 starts from set point 1; then
 * PI_PWRUP_SREFRESH_EXIT (memory kept), PI_NO_MRW_INIT (reset values), and
 * PI_DRAM_INIT_EN clear (the controller's NO_MRW_INIT: reset values; then
 * the controller's copies)
 */
static void test_pi_init_options(void)
{
    QTestState *qts = start();
    int n = 2;

    config(qts, n);
    pi_config(qts, n, 0x80);
    wr(qts, n, P(14), 0x05);
    wr(qts, n, CS_MAP_REG, 1u << 16);
    lp4_init(qts, n);
    /* set point 0 copy 0 (in use), set point 1 copy 2 */
    g_assert_cmphex(rd(qts, n, FSP_REG), ==, 0);
    g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0x00);
    check_pi_copy(qts, n, 0, 0);
    mrw_one(qts, n, 0, 13, 0x40);
    check_pi_copy(qts, n, 0, 2);
    mrw_one(qts, n, 0, 13, 0x00);
    g_assert_cmphex(mrr(qts, n, 1, 1), ==, 0);
    g_assert_cmphex(mrr(qts, n, 1, 13), ==, 0);

    wr(qts, n, P(134), 1u << 16);
    pi_config(qts, n, 0x08);
    lp4_init(qts, n);
    check_pi_copy(qts, n, 0, 0);
    g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0x00);

    wr(qts, n, P(134), 0);
    wr(qts, n, P(135), 1u << 16);
    lp4_init(qts, n);
    g_assert_cmphex(mrr(qts, n, 0, 1), ==, 0);
    g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0);

    /* the PI's words leave the controller path */
    wr(qts, n, P(135), 0);
    mrw_one(qts, n, 0, 1, 0x5a);
    wr(qts, n, P(139), 0);
    lp4_init(qts, n);
    g_assert_cmphex(mrr(qts, n, 0, 1), ==, 0);
    wr(qts, n, NO_MRW_REG, 0);
    wr(qts, n, FREQ_INIT_REG, 2u << 24);
    lp4_init(qts, n);
    check_copy(qts, n, 0, 2, G_N_ELEMENTS(mrs));
    g_assert_cmphex(mrr(qts, n, 0, 13), ==, 0x08);
    qtest_quit(qts);
}

#define TEMPCHK_F0          C(124)      /* NORM_THRESHOLD_F0 15:0 */
#define TEMPCHK_F1          C(125)      /* NORM_THRESHOLD_F1 31:16 */
#define TEMPCHK_F2          C(127)      /* NORM_THRESHOLD_F2 15:0 */
#define TEMP_REG0           C(162)      /* AUTO_TEMPCHK_VAL_0 23:8 */
#define TEMP_REG1           C(163)      /* AUTO_TEMPCHK_VAL_1 15:0 */
#define INT_MASK_0          C(297)
#define TEMP_CHANGE         (1u << 28)  /* INT_STATUS_0, k3-ddr.c's TUF */

/* the controllers' GIC inputs: SPI_IN_n less 32 (DT: GIC_SPI 216 ...) */
static const int spi_controller[NDDR] = { 216, 220, 244, 534 };

static void dram_temp(QTestState *qts, uint64_t val)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                         "'path':'/machine/soc/ddrss',"
                         "'property':'test-dram-temp','value':%lld}}",
                         (long long)val);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * The automatic temperature check: off with TI's EVM thresholds (0), on
 * it reads MR4 of both chips into AUTO_TEMPCHK_VAL_0/1 (one nibble OP7,
 * OP2:0 per device); a refresh rate change (the memory's TUF) sets
 * INT_STATUS_0 bit 28, the interrupt TI's Linux k3-ddr.c unmasks, reads
 * the fields of and acknowledges. Check off: MR4 reads give the TUF once.
 */
static void test_temp_check(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int n = 0; n < NDDR; n++) {
        uint64_t hot = (0x3333ull & ~(0xfull << (4 * n))) |
                       (6ull << (4 * n));

        config(qts, n);
        lp4_init(qts, n);
        g_assert_cmphex(rd(qts, n, TEMP_REG0), ==, 0);
        g_assert_cmphex(rd(qts, n, TEMP_REG1), ==, 0);
        g_assert_cmphex(mrr(qts, n, 0, 4), ==, 0x03);
        g_assert_cmphex(mrr(qts, n, 1, 4), ==, 0x03);

        /* k3_ddr_probe(): the TUF interrupt alone unmasked */
        wr(qts, n, INT_MASK_0, ~TEMP_CHANGE);
        wr(qts, n, C(298), 0x1fff);
        wr(qts, n, INT_ACK_0, 0xffffffff);
        wr(qts, n, INT_ACK_1, 0xfff);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));

        /* the check on (every frequency copy): normal temperature */
        wr(qts, n, TEMPCHK_F0, 0x00100010);
        wr(qts, n, TEMPCHK_F1, 0x00100000);
        wr(qts, n, TEMPCHK_F2, 0x00100010);
        g_assert_cmphex(rd(qts, n, TEMP_REG0), ==, 0x00333300);
        g_assert_cmphex(rd(qts, n, TEMP_REG1), ==, 0x00003333);
        g_assert_cmphex(rd(qts, n, INT_STATUS_0) & TEMP_CHANGE, ==, 0);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        /* read only: a write keeps them */
        wr(qts, n, TEMP_REG0, 0);
        wr(qts, n, TEMP_REG1, 0);
        g_assert_cmphex(rd(qts, n, TEMP_REG0), ==, 0x00333300);
        g_assert_cmphex(rd(qts, n, TEMP_REG1), ==, 0x00003333);

        /* hotter: refresh rate 0.25x (6), TUF in every nibble */
        dram_temp(qts, hot);
        g_assert_cmphex(rd(qts, n, INT_STATUS_0) & TEMP_CHANGE, ==,
                        TEMP_CHANGE);
        g_assert_true(qtest_get_irq(qts, spi_controller[n]));
        for (int o = 0; o < NDDR; o++) {
            if (o != n) {
                g_assert_false(qtest_get_irq(qts, spi_controller[o]));
            }
        }
        g_assert_cmphex(rd(qts, n, TEMP_REG0), ==, 0x00eeee00);
        g_assert_cmphex(rd(qts, n, TEMP_REG1), ==, 0x0000eeee);
        /* k3_ddr_irq_handler(): its four fields, max 6, then the ack */
        g_assert_cmphex((rd(qts, n, TEMP_REG0) >> 8) & 7, ==, 6);
        g_assert_cmphex((rd(qts, n, TEMP_REG0) >> 16) & 7, ==, 6);
        g_assert_cmphex(rd(qts, n, TEMP_REG1) & 7, ==, 6);
        g_assert_cmphex((rd(qts, n, TEMP_REG1) >> 8) & 7, ==, 6);
        wr(qts, n, INT_ACK_0, TEMP_CHANGE);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        /* the automatic read took the TUF */
        g_assert_cmphex(mrr(qts, n, 0, 4), ==, 0x06);
        g_assert_cmphex(mrr(qts, n, 1, 4), ==, 0x06);

        /*
         * check off: the values stay, the TUF waits for an MR4 read. The
         * threshold of the copy in use (CTL_153 CURRENT_REG_COPY) first:
         * while it is still set, a threshold write runs the check again,
         * which reads MR4 without the TUF (6, not 0xe).
         */
        {
            static const uint32_t th[] = { TEMPCHK_F0, TEMPCHK_F1,
                                           TEMPCHK_F2 };
            unsigned cur = rd(qts, n, C(153)) & 3;

            wr(qts, n, th[cur > 2 ? 2 : cur], 0);
            for (int k = 0; k < 3; k++) {
                wr(qts, n, th[k], 0);
            }
        }
        dram_temp(qts, 0x3333);
        g_assert_cmphex(rd(qts, n, INT_STATUS_0) & TEMP_CHANGE, ==, 0);
        g_assert_cmphex(rd(qts, n, TEMP_REG0), ==, 0x00eeee00);
        g_assert_cmphex(mrr(qts, n, 0, 4), ==, 0x83);
        g_assert_cmphex(mrr(qts, n, 0, 4), ==, 0x03);
        g_assert_cmphex(mrr(qts, n, 1, 4), ==, 0x83);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-mr/access", test_access);
    qtest_add_func("/j784s4-ddrss-mr/init", test_init);
    qtest_add_func("/j784s4-ddrss-mr/init-options", test_init_options);
    qtest_add_func("/j784s4-ddrss-mr/fsp-write", test_fsp_write);
    qtest_add_func("/j784s4-ddrss-mr/dfs", test_dfs);
    qtest_add_func("/j784s4-ddrss-mr/pi-init", test_pi_init);
    qtest_add_func("/j784s4-ddrss-mr/pi-init-options", test_pi_init_options);
    qtest_add_func("/j784s4-ddrss-mr/temp-check", test_temp_check);
    return g_test_run();
}
