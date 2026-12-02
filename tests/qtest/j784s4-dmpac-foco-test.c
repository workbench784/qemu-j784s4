/*
 * QTest: TI J784S4 DMPAC0_FOCO_0 / DMPAC0_FOCO_1 (the DMPAC's format
 * converters and their LSEs)
 *
 * Expected values from TI's register workbook
 * J784S4_Registers_Public_20250808 sheets 89/90 (resets, field access),
 * the PDK 11.02.02.10 CSL (cslr_dmpac.h: 4 FOCO channels of 0x10 bytes;
 * cslr_lse.h: SRC_BUF_BA[4] of 4 bytes, DST[4] of 0x10 bytes) and
 * vhwa_soc.h (DMPAC SL2 512 KB at 0x4F01000000). The conversion order
 * (shift, round, mask) is the model's HW-VERIFY reading of the sheet.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"

#define FOCO_BASE(n)    (0x0f424000ULL + (n) * 0x4000)
#define FOCO_PATH(n)    ((n) ? "/machine/soc/dmpac0-foco1" \
                             : "/machine/soc/dmpac0-foco0")
#define SL2             0x4f01000000ULL
#define SL2_SIZE        0x80000

#define CH_CTRL(j)      (0x000 + (j) * 0x10)
#define CH_COUNT(j)     (0x004 + (j) * 0x10)
#define STATUS_PARAM    0x200
#define STATUS_ERROR    0x204
#define STATUS_IDLE     0x208
#define CFG_LSE         0x20c
#define SRC_CFG         0x210
#define SRC_FRAME_SIZE  0x218
#define SRC_BUF_ATTR    0x21c
#define SRC_BUF_BA(j)   (0x220 + (j) * 4)
#define DST_BUF_CFG(j)  (0x250 + (j) * 0x10)
#define DST_BUF_ATTR0(j) (0x254 + (j) * 0x10)
#define DST_BUF_BA(j)   (0x25c + (j) * 0x10)
#define PSA_SIG(j)      (0x390 + (j) * 4)
#define DBG(j)          (0x430 + (j) * 4)

#define ENABLE          0x80000000u

/* TI's sheet 89: register, reset, bits a write of ones sets (R/W) */
typedef struct {
    uint32_t off, reset, rw;
} Reg;

static const Reg regs[] = {
    { CH_CTRL(0), 0xffff0000, 0xfffff1f1 },
    { CH_COUNT(0), 0, 0xffffffff },
    { CH_CTRL(1), 0xffff0000, 0xfffff1f1 },
    { CH_COUNT(1), 0, 0xffffffff },
    { CH_CTRL(2), 0xffff0000, 0xfffff1f1 },
    { CH_COUNT(2), 0, 0xffffffff },
    { CH_CTRL(3), 0xffff0000, 0xfffff1f1 },
    { CH_COUNT(3), 0, 0xffffffff },
    { STATUS_PARAM, 0x06430121, 0 },
    { STATUS_ERROR, 0, 0 },
    { STATUS_IDLE, 0, 0 },
    { CFG_LSE, 0, 0x110 },
    { SRC_CFG, 0, 0x9f },
    { SRC_FRAME_SIZE, 0, 0x1fff1fff },
    { SRC_BUF_ATTR, 0, 0x01ffffc0 },
    { SRC_BUF_BA(0), 0, 0x80ffffc0 },
    { SRC_BUF_BA(1), 0, 0x80ffffc0 },
    { SRC_BUF_BA(2), 0, 0x80ffffc0 },
    { SRC_BUF_BA(3), 0, 0x80ffffc0 },
    { DST_BUF_CFG(0), 0, 0x3000001f },
    { DST_BUF_ATTR0(0), 0, 0x01ffffc0 },
    { DST_BUF_BA(0), 0, 0x80ffffc0 },
    { DST_BUF_CFG(1), 0, 0x3000001f },
    { DST_BUF_ATTR0(1), 0, 0x01ffffc0 },
    { DST_BUF_BA(1), 0, 0x80ffffc0 },
    { DST_BUF_CFG(2), 0, 0x3000001f },
    { DST_BUF_ATTR0(2), 0, 0x01ffffc0 },
    { DST_BUF_BA(2), 0, 0x80ffffc0 },
    { DST_BUF_CFG(3), 0, 0x3000001f },
    { DST_BUF_ATTR0(3), 0, 0x01ffffc0 },
    { DST_BUF_BA(3), 0, 0x80ffffc0 },
    { PSA_SIG(0), 0, 0 }, { PSA_SIG(1), 0, 0 },
    { PSA_SIG(2), 0, 0 }, { PSA_SIG(3), 0, 0 },
    { DBG(0), 0, 0 }, { DBG(1), 0, 0 }, { DBG(2), 0, 0 },
    { DBG(3), 0, 0 }, { DBG(4), 0, 0 },
};

static uint32_t rd(QTestState *qts, int n, uint32_t off)
{
    return qtest_readl(qts, FOCO_BASE(n) + off);
}

static void wr(QTestState *qts, int n, uint32_t off, uint32_t v)
{
    qtest_writel(qts, FOCO_BASE(n) + off, v);
}

static void pin(QTestState *qts, int n, const char *name)
{
    qtest_set_irq_in(qts, FOCO_PATH(n), name, 0, 1);
    qtest_set_irq_in(qts, FOCO_PATH(n), name, 0, 0);
}

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int n = 0; n < 2; n++) {
        for (int i = 0; i < ARRAY_SIZE(regs); i++) {
            g_assert_cmphex(rd(qts, n, regs[i].off), ==, regs[i].reset);
        }
    }
    qtest_quit(qts);
}

/* R/W bits take ones and zeros; R bits keep TI's value; reset restores */
static void test_access(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int n = 0; n < 2; n++) {
        for (int i = 0; i < ARRAY_SIZE(regs); i++) {
            const Reg *r = &regs[i];

            wr(qts, n, r->off, 0xffffffff);
            g_assert_cmphex(rd(qts, n, r->off), ==, r->reset | r->rw);
            wr(qts, n, r->off, 0);
            g_assert_cmphex(rd(qts, n, r->off), ==, r->reset & ~r->rw);
            wr(qts, n, r->off, 0xffffffff);
        }
    }
    /* byte write: only that byte */
    wr(qts, 0, CH_COUNT(1), 0);
    qtest_writeb(qts, FOCO_BASE(0) + CH_COUNT(1) + 2, 0x12);
    g_assert_cmphex(rd(qts, 0, CH_COUNT(1)), ==, 0x00120000);
    qtest_system_reset(qts);
    for (int n = 0; n < 2; n++) {
        for (int i = 0; i < ARRAY_SIZE(regs); i++) {
            g_assert_cmphex(rd(qts, n, regs[i].off), ==, regs[i].reset);
        }
    }
    qtest_quit(qts);
}

/*
 * 8-bit in, 8-bit out, channel 0: PRELOAD 1, TRIG 2, POSTLOAD 1; right
 * shift by 1 with ROUND 1, MASK 0x7f: out = ((in + 1) >> 1) & 0x7f.
 */
static void setup_8bit(QTestState *qts, int n)
{
    wr(qts, n, CH_CTRL(0), 0x007f0000 | (1 << 12) | (0 << 5) | 0x10 | 1);
    wr(qts, n, CH_COUNT(0), (2 << 16) | (1 << 8) | 1);
    wr(qts, n, SRC_CFG, 0);
    wr(qts, n, SRC_FRAME_SIZE, (2 << 16) | 4);
    wr(qts, n, SRC_BUF_ATTR, 0x40);
    wr(qts, n, SRC_BUF_BA(0), ENABLE | 0x1000);
    wr(qts, n, DST_BUF_CFG(0), 0);
    wr(qts, n, DST_BUF_ATTR0(0), 0x40);
    wr(qts, n, DST_BUF_BA(0), ENABLE | 0x2000);
}

static void test_convert8(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint8_t l0[4] = { 0x00, 0x01, 0x80, 0xff };
    static const uint8_t l1[4] = { 0x10, 0x11, 0xfe, 0x7c };
    uint8_t out[4], fill[8];

    qtest_irq_intercept_out_named(qts, FOCO_PATH(0), "done");
    qtest_memwrite(qts, SL2 + 0x1000, l0, 4);
    qtest_memwrite(qts, SL2 + 0x1040, l1, 4);
    memset(fill, 0xee, sizeof(fill));
    qtest_memwrite(qts, SL2 + 0x2000, fill, 8);
    qtest_memwrite(qts, SL2 + 0x2040, fill, 8);
    setup_8bit(qts, 0);
    pin(qts, 0, "hts-init");

    /* PRELOAD: nothing written */
    pin(qts, 0, "hts-start");
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    qtest_memread(qts, SL2 + 0x2000, out, 4);
    g_assert_cmphex(out[0], ==, 0xee);

    /* line 0 */
    pin(qts, 0, "hts-start");
    qtest_memread(qts, SL2 + 0x2000, out, 4);
    g_assert_cmphex(out[0], ==, 0x00);
    g_assert_cmphex(out[1], ==, 0x01);
    g_assert_cmphex(out[2], ==, 0x40);
    g_assert_cmphex(out[3], ==, 0x00);      /* (0xff + 1) >> 1 = 0x80, masked */
    qtest_memread(qts, SL2 + 0x2004, out, 1);
    g_assert_cmphex(out[0], ==, 0xee);      /* only WIDTH pixels */
    qtest_memread(qts, SL2 + 0x2040, out, 1);
    g_assert_cmphex(out[0], ==, 0xee);

    /* line 1 */
    pin(qts, 0, "hts-start");
    qtest_memread(qts, SL2 + 0x2040, out, 4);
    g_assert_cmphex(out[0], ==, 0x08);
    g_assert_cmphex(out[1], ==, 0x09);
    g_assert_cmphex(out[2], ==, 0x7f);
    g_assert_cmphex(out[3], ==, 0x3e);

    /* POSTLOAD and beyond: no more lines (line 2 would go to 0x2080) */
    qtest_memwrite(qts, SL2 + 0x1080, l0, 4);
    qtest_memwrite(qts, SL2 + 0x2080, fill, 4);
    pin(qts, 0, "hts-start");
    pin(qts, 0, "hts-start");
    qtest_memread(qts, SL2 + 0x2080, out, 1);
    g_assert_cmphex(out[0], ==, 0xee);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 5);

    /* a disabled channel converts nothing */
    wr(qts, 0, CH_CTRL(0), 0x007f0000);
    qtest_memwrite(qts, SL2 + 0x2000, fill, 4);
    pin(qts, 0, "hts-init");
    pin(qts, 0, "hts-start");
    pin(qts, 0, "hts-start");
    qtest_memread(qts, SL2 + 0x2000, out, 1);
    g_assert_cmphex(out[0], ==, 0xee);
    qtest_quit(qts);
}

/* FR_DONE once per frame, SL2 read / write errors, W1TC */
static void test_events(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, FOCO_PATH(1), "event");
    setup_8bit(qts, 1);
    pin(qts, 1, "hts-init");
    for (int i = 0; i < 3; i++) {
        pin(qts, 1, "hts-start");
        g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);
    }
    pin(qts, 1, "hts-start");                  /* 1 + 2 + 1 operations */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    pin(qts, 1, "hts-start");
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    pin(qts, 1, "hts-init");                   /* next frame */
    for (int i = 0; i < 4; i++) {
        pin(qts, 1, "hts-start");
    }
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 0);
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0);

    /* channel 2 reads past SL2's 512 KB: VM_RD_ERR status 1, channel 2 */
    wr(qts, 1, CH_CTRL(0), 0xffff0000);
    wr(qts, 1, CH_CTRL(2), 0xffff0001);
    wr(qts, 1, CH_COUNT(2), 1 << 16);
    wr(qts, 1, SRC_BUF_BA(2), ENABLE | SL2_SIZE);
    wr(qts, 1, DST_BUF_BA(2), ENABLE | 0x3000);
    pin(qts, 1, "hts-init");
    pin(qts, 1, "hts-start");
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0x0a);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 3);
    wr(qts, 1, STATUS_ERROR, 0x7f00);          /* other field: no change */
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0x0a);
    wr(qts, 1, STATUS_ERROR, 0x02);            /* W1TC per bit */
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0x08);
    wr(qts, 1, STATUS_ERROR, 0x1f);
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0);

    /* a line that ends past SL2: write error, channel 2 */
    wr(qts, 1, SRC_BUF_BA(2), ENABLE | 0x1000);
    wr(qts, 1, DST_BUF_BA(2), ENABLE | (SL2_SIZE - 0x40));
    wr(qts, 1, SRC_FRAME_SIZE, 0x41);
    pin(qts, 1, "hts-init");
    pin(qts, 1, "hts-start");
    g_assert_cmpuint(qtest_get_irq_raises(qts, 2), ==, 1);
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0x0a00);
    wr(qts, 1, STATUS_ERROR, 0x7f00);
    g_assert_cmphex(rd(qts, 1, STATUS_ERROR), ==, 0);
    qtest_quit(qts);
}

/*
 * FOCO_1 channels 1 and 3: 12-bit packed in (pixel width 12), SRC_LN_INC_2,
 * a 2-line source circular buffer; channel 1 out 16-bit container,
 * 12-bit pixel, MSB-aligned, left shift 2 + ROUND 3, MASK 0x3fff;
 * channel 3 out 12-bit packed, no shift, MASK 0x0f0f; 3-line output
 * circular buffer on channel 3.
 */
static void test_convert12(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    /* pixels 0x123 0x456 0x789 (3 pixels: 5 bytes) per line */
    static const uint8_t a[5] = { 0x23, 0x61, 0x45, 0x89, 0x07 };
    /* pixels 0xabc 0xdef 0x001 */
    static const uint8_t b[5] = { 0xbc, 0xfa, 0xde, 0x01, 0x00 };
    uint8_t o[8];
    uint16_t w[3];

    qtest_memwrite(qts, SL2 + 0x4000, a, 5);   /* row 0 */
    qtest_memwrite(qts, SL2 + 0x4040, b, 5);   /* row 1 */
    memset(o, 0xee, sizeof(o));
    for (int r = 0; r < 4; r++) {
        qtest_memwrite(qts, SL2 + 0x5000 + r * 0x40, o, 8);
        qtest_memwrite(qts, SL2 + 0x6000 + r * 0x40, o, 8);
    }
    wr(qts, 1, SRC_CFG, 0x80 | (1 << 2) | 1);
    wr(qts, 1, SRC_FRAME_SIZE, 3);
    wr(qts, 1, SRC_BUF_ATTR, (2 << 16) | 0x40);
    wr(qts, 1, SRC_BUF_BA(1), ENABLE | 0x4000);
    wr(qts, 1, SRC_BUF_BA(3), ENABLE | 0x4000);
    wr(qts, 1, CH_CTRL(1), 0x3fff0000 | (3 << 12) | (1 << 8) | (1 << 5) |
                           0x10 | 1);
    wr(qts, 1, CH_COUNT(1), 3 << 16);
    wr(qts, 1, DST_BUF_CFG(1), 0x10 | (2 << 2) | 1);
    wr(qts, 1, DST_BUF_ATTR0(1), 0x40);
    wr(qts, 1, DST_BUF_BA(1), ENABLE | 0x5000);
    wr(qts, 1, CH_CTRL(3), 0x0f0f0001);
    wr(qts, 1, CH_COUNT(3), 3 << 16);
    wr(qts, 1, DST_BUF_CFG(3), (1 << 2) | 1);
    wr(qts, 1, DST_BUF_ATTR0(3), (3 << 16) | 0x40);
    wr(qts, 1, DST_BUF_BA(3), ENABLE | 0x6000);
    pin(qts, 1, "hts-init");
    pin(qts, 1, "hts-start");                  /* line 0: source row 0 */
    pin(qts, 1, "hts-start");                  /* line 1: row 2 -> 0 */

    /*
     * Channel 1, line 0 at 0x5000: v = (p << 2) + 3, & 0x3fff, low 12
     * bits, MSB-aligned in 16: 0x123 -> 0x48f -> 0x48f0; 0x456 -> 0x115b
     * -> 0x15b0; 0x789 -> 0x1e27 -> 0xe270.
     */
    qtest_memread(qts, SL2 + 0x5000, w, 6);
    g_assert_cmphex(le16_to_cpu(w[0]), ==, 0x48f0);
    g_assert_cmphex(le16_to_cpu(w[1]), ==, 0x15b0);
    g_assert_cmphex(le16_to_cpu(w[2]), ==, 0xe270);
    qtest_memread(qts, SL2 + 0x5006, o, 1);
    g_assert_cmphex(o[0], ==, 0xee);
    /* line 1 at 0x5040: the source wrapped to row 0 again */
    qtest_memread(qts, SL2 + 0x5040, w, 6);
    g_assert_cmphex(le16_to_cpu(w[0]), ==, 0x48f0);

    /*
     * Channel 3, line 0 at 0x6000: p & 0x0f0f, 12-bit packed:
     * 0x103 0x406 0x709 -> 03 61 40 09 07; the last half byte kept (0xe).
     */
    qtest_memread(qts, SL2 + 0x6000, o, 5);
    g_assert_cmphex(o[0], ==, 0x03);
    g_assert_cmphex(o[1], ==, 0x61);
    g_assert_cmphex(o[2], ==, 0x40);
    g_assert_cmphex(o[3], ==, 0x09);
    g_assert_cmphex(o[4], ==, 0xe7);

    /* source row 1 (b) without SRC_LN_INC_2: line 1 -> row 1 */
    wr(qts, 1, SRC_CFG, (1 << 2) | 1);
    pin(qts, 1, "hts-init");
    pin(qts, 1, "hts-start");
    pin(qts, 1, "hts-start");
    pin(qts, 1, "hts-start");                  /* line 2: row 0, dst row 2 */
    /* channel 3 line 1 at 0x6040: 0xabc 0xdef 0x001 -> 0xa0c 0xd0f 0x001 */
    qtest_memread(qts, SL2 + 0x6040, o, 5);
    g_assert_cmphex(o[0], ==, 0x0c);
    g_assert_cmphex(o[1], ==, 0xfa);
    g_assert_cmphex(o[2], ==, 0xd0);
    g_assert_cmphex(o[3], ==, 0x01);
    g_assert_cmphex(o[4], ==, 0xe0);
    qtest_memread(qts, SL2 + 0x6080, o, 1);
    g_assert_cmphex(o[0], ==, 0x03);
    qtest_memread(qts, SL2 + 0x60c0, o, 1);   /* 3-line buffer: never */
    g_assert_cmphex(o[0], ==, 0xee);
    /* channel 1 line 1 at 0x5040: 0xabc -> 0x2af3 -> 0xaf30 */
    qtest_memread(qts, SL2 + 0x5040, w, 2);
    g_assert_cmphex(le16_to_cpu(w[0]), ==, 0xaf30);
    qtest_quit(qts);
}

#define MAIN_PSC        0x00400000ULL
#define PSC_PTCMD       (MAIN_PSC + 0x120)
#define PSC_PDCTL(n)    (MAIN_PSC + 0x300 + 4 * (n))
#define PSC_MDSTAT(n)   (MAIN_PSC + 0x800 + 4 * (n))
#define PSC_MDCTL(n)    (MAIN_PSC + 0xa00 + 4 * (n))
#define DMPAC_PD        28
#define DMPAC_LPSC      103

static void psc_go(QTestState *qts, uint32_t state)
{
    qtest_writel(qts, PSC_MDCTL(DMPAC_LPSC), state);
    qtest_writel(qts, PSC_PTCMD, 1u << DMPAC_PD);
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(DMPAC_LPSC)) & 0x3f, ==,
                    state);
}

/* DMPAC0's LPSC module reset (MAIN PSC0 LPSC 103) resets both FOCOs */
static void test_module_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* Enable, then SwRstDisable asserts the module reset */
    qtest_writel(qts, PSC_PDCTL(DMPAC_PD), 1);
    psc_go(qts, 3);
    wr(qts, 0, CH_COUNT(0), 0x5a);
    wr(qts, 1, CFG_LSE, 0x110);
    g_assert_cmphex(rd(qts, 1, CFG_LSE), ==, 0x110);
    psc_go(qts, 0);
    g_assert_cmphex(rd(qts, 0, CH_COUNT(0)), ==, 0);
    g_assert_cmphex(rd(qts, 1, CFG_LSE), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/dmpac-foco/reset", test_reset);
    qtest_add_func("/j784s4/dmpac-foco/access", test_access);
    qtest_add_func("/j784s4/dmpac-foco/convert8", test_convert8);
    qtest_add_func("/j784s4/dmpac-foco/events", test_events);
    qtest_add_func("/j784s4/dmpac-foco/convert12", test_convert12);
    qtest_add_func("/j784s4/dmpac-foco/module-reset", test_module_reset);
    return g_test_run();
}
