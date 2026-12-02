/*
 * qtest for the VISS0 registers of the J784S4 VPAC model
 * (hw/misc/ti-j784s4-vpac-viss.c over hw/misc/ti-j784s4-vpac.c): every
 * register of TI's register workbook J784S4_Registers_Public_20250808
 * sheet 248_VPAC0 in the VISS0 window (VPAC offsets 0x100000-0x1FFFFF),
 * from the generated table hw/misc/ti-j784s4-vpac-regs.c.inc, and the
 * firmware-visible behaviour of the VISS LUT and RAM windows, the FCP2
 * copies, the LSE error status and the read-only constants (TRM SPRUJ52E
 * 6.7.3).  No pixel is processed by the model; none is checked here.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qemu/bswap.h"

/* The generated table, as hw/misc/ti-j784s4-vpac.c declares its rows */
typedef struct TIVpacRegDesc {
    uint32_t off;
    uint32_t reset;
    uint32_t rw;
    uint32_t w1c;
    uint32_t w1s;
    uint32_t wo;
    uint32_t ro;
    uint32_t stride;
    uint32_t count;
    uint32_t stride2;
    uint32_t count2;
} TIVpacRegDesc;

typedef struct TIVpacHtsSched {
    uint8_t dma;
    uint16_t num;
    uint32_t ctl;
    uint32_t hop;
    uint8_t nprod;
    uint32_t prod_ctl[12];
    uint32_t prod_cnt[12];
    uint16_t pa;
} TIVpacHtsSched;

#include "../../hw/misc/ti-j784s4-vpac-regs.c.inc"

#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define VISS_LO         0x100000
#define VISS_HI         0x200000

#define ENABLE          0x000004
#define   VISS0_ENABLE  BIT(0)
#define INTD_EN_L0_0    0x004100        /* line 0, level set, group 0 */
#define INTD_ST_L0_0    0x004500
#define INTD_STCLR_L0_0 0x004700
#define PIPE_CTL0       0x010000
#define HWA0_SCH        0x010100

#define VISS_FUSE       0x100004
#define VISS_CNTL       0x100010
#define   GLBCE_EN      BIT(0)
#define FREEPCLK_CFG    0x100014
#define FCP2_CNTL       0x100040
#define GLBCE_INT_STAT  0x100108
#define LSE_STATUS_ERR  0x100404
#define LSE_DST_CFG(j)  (0x100450 + (j) * 0x10)

#define GLBCE_LUT_FI    0x10382c        /* _00.._32 */
#define GLBCE_FMT0      0x1038b0
#define GLBCE_FMT1      0x1038b4
#define GLBCE_STRENGTH  0x1038c0
#define GLBCE_PERCEPT_EN 0x1038c4
#define GLBCE_REV_PERC  0x1038c8        /* _00.._64 */
#define GLBCE_FWD_PERC  0x1039cc        /* _00.._64 */
#define GLBCE_GAMMA_EN  0x103ad0
#define GLBCE_GAMMA_LUT 0x103ad4        /* _00.._256 */
#define GLBCE_TILE_POS  0x103ed8

#define FCP2            0x60000
#define CFA_INT_STATUS  0x109dd0
#define CFA_DEBUG_CTL   0x10a000
#define CFA_DEBUG_STAT  0x10a004
#define FCC_CFG_2       0x110008
#define FCC_INT_STATUS  0x110068
#define FCC_DEBUG_CTL   0x110100
#define FCC_DEBUG_STAT  0x110104
#define FCC_HIST0       0x113800
#define EE_INT_STATUS   0x150100
#define FCP2_EE_INT     0x160100
#define RAWFE_INT_STAT  0x120198
#define H3A_ADVANCED    0x12047c        /* VPAC0 0x0392047C */

/* INTD group 0 (VISS0) bits, sheet 248 ENABLE_REG_LEVEL_VPAC_OUT_n_0 */
#define EV_RAWFE_CFG_ERR        0
#define EV_GLBCE_CFG_ERR        8
#define EV_FCFA_CFG_ERR         14
#define EV_FCC_CFG_ERR          15
#define EV_FCC_HIST_READ_ERR    17
#define EV_EE_CFG_ERR           18
#define EV_LSE_SL2_RD_ERR       21
#define EV_LSE_SL2_WR_ERR       22
#define EV_LSE_CAL_VP_ERR       23
#define EV_LSE_OUT_FR_START     24

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,offscope-alarm=off");
}

static bool is_viss(const TIVpacRegDesc *d)
{
    return d->off >= VISS_LO && d->off < VISS_HI;
}

static uint32_t word_off(const TIVpacRegDesc *d, unsigned j, unsigned k)
{
    return d->off + j * d->stride + k * d->stride2;
}

static bool contiguous(const TIVpacRegDesc *d)
{
    return d->count2 == 1 && (d->count == 1 || d->stride == 4);
}

/* Every word of every VISS row of instance @b reads @want(d, off) */
static void check_all(QTestState *q, uint64_t b,
                      uint32_t (*want)(const TIVpacRegDesc *, uint32_t))
{
    unsigned rows = 0, words = 0;

    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_regs); i++) {
        const TIVpacRegDesc *d = &ti_vpac_regs[i];

        if (!is_viss(d)) {
            continue;
        }
        rows++;
        if (contiguous(d)) {
            g_autofree uint32_t *buf = g_new(uint32_t, d->count);

            qtest_memread(q, b + d->off, buf, d->count * 4);
            for (unsigned j = 0; j < d->count; j++) {
                uint32_t off = word_off(d, j, 0);

                if (le32_to_cpu(buf[j]) != want(d, off)) {
                    g_test_message("offset 0x%06x: 0x%08x, want 0x%08x",
                                   off, le32_to_cpu(buf[j]), want(d, off));
                }
                g_assert_cmphex(le32_to_cpu(buf[j]), ==, want(d, off));
            }
            words += d->count;
            continue;
        }
        for (unsigned j = 0; j < d->count; j++) {
            for (unsigned k = 0; k < d->count2; k++) {
                uint32_t off = word_off(d, j, k);

                if (qtest_readl(q, b + off) != want(d, off)) {
                    g_test_message("offset 0x%06x: want 0x%08x", off,
                                   want(d, off));
                }
                g_assert_cmphex(qtest_readl(q, b + off), ==, want(d, off));
                words++;
            }
        }
    }
    /* sheet 248: 893 VISS0 rows, 60825 words (generator count) */
    g_assert_cmpuint(rows, ==, 893);
    g_assert_cmpuint(words, ==, 60825);
}

static uint32_t want_reset(const TIVpacRegDesc *d, uint32_t off)
{
    return d->reset & ~d->wo;
}

/*
 * After writing all ones to every word in offset order: R/W and R/W1TS
 * bits 1, R/W1TC bits 0, W bits read 0, R and reserved bits keep their
 * reset, plus what the model derives from the written bits: PCLKFREE_STATE
 * follows PCLKFREE_EN, CH_DISABLED of the chroma channel of a luma channel
 * with YUV422_OUT_EN (DST_BUF_CFG_1 and _3). H3A_ADVANCED reads AF_MODE
 * only: AF_MODE is stored R/W whatever the key (sheet 248: without key
 * 0xCA00 / 0xDC00 it has no effect), ID 0xFFFF is no key so AEW_MODE keeps
 * its reset (it needs 0xDC00; TRM 6.7.3.2.4.6.5.1) and ID reads 0
 * (j784s4-vpac-viss-test /h3a-advanced).
 */
static uint32_t want_ones(const TIVpacRegDesc *d, uint32_t off)
{
    uint32_t v = (d->reset & ~(d->rw | d->w1c | d->w1s | d->wo)) |
                 d->rw | d->w1s;

    if (off == H3A_ADVANCED) {
        return (d->reset & ~d->wo) | BIT(0);            /* AF_MODE */
    }
    if (off == FREEPCLK_CFG) {
        v |= BIT(1);
    }
    if (off == LSE_DST_CFG(1) || off == LSE_DST_CFG(3)) {
        v |= BIT(31);
    }
    return v & ~d->wo;
}

static void write_all_ones(QTestState *q, uint64_t b)
{
    for (unsigned i = 0; i < ARRAY_SIZE(ti_vpac_regs); i++) {
        const TIVpacRegDesc *d = &ti_vpac_regs[i];

        if (!is_viss(d)) {
            continue;
        }
        if (contiguous(d)) {
            g_autofree uint8_t *buf = g_malloc(d->count * 4);

            memset(buf, 0xff, d->count * 4);
            qtest_memwrite(q, b + d->off, buf, d->count * 4);
            continue;
        }
        for (unsigned j = 0; j < d->count; j++) {
            for (unsigned k = 0; k < d->count2; k++) {
                qtest_writel(q, b + word_off(d, j, k), 0xffffffff);
            }
        }
    }
}

/* The GLBCE window answers only with VISS_CNTL.GLBCE_EN (TRM 6.7.3.1.8.4.2) */
static void glbce_on(QTestState *q, uint64_t b)
{
    g_assert_cmphex(qtest_readl(q, b + VISS_CNTL), ==, 0);
    qtest_writel(q, b + VISS_CNTL, GLBCE_EN);
}

static uint32_t want_reset_glbce_on(const TIVpacRegDesc *d, uint32_t off)
{
    return off == VISS_CNTL ? GLBCE_EN : want_reset(d, off);
}

/*
 * Sheet 248 reset of every VISS0 word of both instances; the access kind
 * of every field (all ones written to every word of VPAC0); TI's resets
 * again after a system reset.
 */
static void test_reset_access(void)
{
    QTestState *q = start();

    g_assert_cmpuint(ARRAY_SIZE(ti_vpac_hts_sched), >, 0);
    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? VPAC1 : VPAC0;

        glbce_on(q, b);
        check_all(q, b, want_reset_glbce_on);
    }
    write_all_ones(q, VPAC0);
    check_all(q, VPAC0, want_ones);
    qtest_system_reset(q);
    glbce_on(q, VPAC0);
    check_all(q, VPAC0, want_reset_glbce_on);
    qtest_quit(q);
}

/*
 * Read-only constants: VISS_FUSE_STATUS (GLBCE and the H3A extra features
 * present, both 0), GLBCE FORMAT_CONTROL_REG0 (DATAFORMAT 0, RGB) and
 * FORMAT_CONTROL_REG1 (AUTOPOS 1, the rest 0); writes change nothing.
 */
static void test_constants(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? VPAC1 : VPAC0;

        glbce_on(q, b);
        g_assert_cmphex(qtest_readl(q, b + VISS_FUSE), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + GLBCE_FMT0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + GLBCE_FMT1), ==, 0x40);
        qtest_writel(q, b + VISS_FUSE, 0xffffffff);
        qtest_writel(q, b + GLBCE_FMT0, 0xffffffff);
        qtest_writel(q, b + GLBCE_FMT1, 0);
        g_assert_cmphex(qtest_readl(q, b + VISS_FUSE), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + GLBCE_FMT0), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + GLBCE_FMT1), ==, 0x40);
    }
    qtest_quit(q);
}

static void sl2_err(QTestState *q, const char *dev, int line)
{
    qtest_set_irq_in(q, dev, "viss-sl2-err", line, 1);
    qtest_set_irq_in(q, dev, "viss-sl2-err", line, 0);
}

/*
 * LSE STATUS_ERROR: the last non-zero VBUSM read / write status with its
 * channel, R/W1TC; INTD events VISS0_LSE_SL2_RD_ERR / _WR_ERR; a zero
 * status changes nothing; VPORT_IN_ERR and LSE_CAL_VP_ERR never set.
 */
static void test_lse_status_error(void)
{
    QTestState *q = start();

    wr(q, INTD_EN_L0_0, 0xffffffff);
    sl2_err(q, "/machine/soc/vpac0", 0);                /* status 0 */
    sl2_err(q, "/machine/soc/vpac0", 2 * 16 + 8);       /* status 0, wr */
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0_0), ==, 0);

    sl2_err(q, "/machine/soc/vpac0", 2 * 16 + 3);       /* rd ch 2 st 3 */
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0x13);
    g_assert_cmphex(rd(q, INTD_ST_L0_0), ==, BIT(EV_LSE_SL2_RD_ERR));
    sl2_err(q, "/machine/soc/vpac0", 5 * 16 + 8 + 4);   /* wr ch 5 st 4 */
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0x2c13);
    g_assert_cmphex(rd(q, INTD_ST_L0_0), ==,
                    BIT(EV_LSE_SL2_RD_ERR) | BIT(EV_LSE_SL2_WR_ERR));
    sl2_err(q, "/machine/soc/vpac0", 1 * 16 + 1);       /* later read */
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0x2c09);
    g_assert_cmphex(rd(q, INTD_ST_L0_0) & BIT(EV_LSE_CAL_VP_ERR), ==, 0);

    wr(q, LSE_STATUS_ERR, 0x1f);                        /* W1TC read */
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0x2c00);
    wr(q, LSE_STATUS_ERR, 0x07ff7f1f);
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0);
    wr(q, INTD_STCLR_L0_0, 0xffffffff);
    g_assert_cmphex(rd(q, INTD_ST_L0_0), ==, 0);

    /* the other instance has its own input and status */
    sl2_err(q, "/machine/soc/vpac1", 8 + 7);
    g_assert_cmphex(qtest_readl(q, VPAC1 + LSE_STATUS_ERR), ==, 0x700);
    g_assert_cmphex(rd(q, LSE_STATUS_ERR), ==, 0);
    qtest_quit(q);
}

/* VISS0 on, HWA0 on pipeline 0, every group-0 INTD event enabled */
static QTestState *viss_start(uint32_t cntl)
{
    QTestState *q = start();

    wr(q, ENABLE, VISS0_ENABLE);
    wr(q, HWA0_SCH, 1);                 /* SCH_EN, PIPELINE_NUM 0 */
    wr(q, INTD_EN_L0_0, 0xffffffff);
    wr(q, VISS_CNTL, cntl);
    return q;
}

/* PIPE_EN of pipeline 0; the frame-start event (0.24) cleared again */
static void frame_begin(QTestState *q)
{
    wr(q, PIPE_CTL0, 1);
    g_assert_cmphex(rd(q, PIPE_CTL0), ==, 1);
    g_assert_cmphex(rd(q, INTD_ST_L0_0) & BIT(EV_LSE_OUT_FR_START), !=, 0);
    wr(q, INTD_STCLR_L0_0, BIT(EV_LSE_OUT_FR_START));
}

static void frame_end(QTestState *q)
{
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL0), ==, 0);
}

/* @stat reads @bit alone with INTD event @ev (-1: none), then both clear */
static void expect_err(QTestState *q, uint32_t off, uint32_t stat, int bit,
                       int ev)
{
    if (rd(q, stat) != BIT(bit)) {
        g_test_message("access of 0x%06x: 0x%06x reads 0x%x", off, stat,
                       rd(q, stat));
    }
    g_assert_cmphex(rd(q, stat), ==, BIT(bit));
    g_assert_cmphex(rd(q, INTD_ST_L0_0), ==, ev < 0 ? 0 : BIT(ev));
    wr(q, stat, BIT(bit));                              /* W1TC */
    g_assert_cmphex(rd(q, stat), ==, 0);
    wr(q, INTD_STCLR_L0_0, 0xffffffff);
}

static void expect_none(QTestState *q, uint32_t off, uint32_t stat)
{
    if (rd(q, stat) != 0) {
        g_test_message("access of 0x%06x: 0x%06x reads 0x%x", off, stat,
                       rd(q, stat));
    }
    g_assert_cmphex(rd(q, stat), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0_0), ==, 0);
}

/*
 * GLBCE LUTs (LUT_FI_00-32, REV_PERCEPT_LUT_00-64, FWD_PERCEPT_LUT_00-64,
 * WDR_GAMMA_LUT_00-256; TRM 6.7.3.1.8.4.1 "must not be changed during the
 * active frames"): a write during a VISS frame sets GLBCE_INT_STAT
 * GLBCE_CFG_ERR and INTD VISS0_GLBCE_CFG_ERR, a read does not, nor does a
 * write outside a frame; the GLBCE registers between them (PERCEPT_EN,
 * WDR_GAMMA_EN, STRENGTH_IR, TILE_OUT_POS) never do.
 */
static void test_glbce_luts(void)
{
    static const struct {
        uint32_t base;
        unsigned n;
    } lut[] = {
        { GLBCE_LUT_FI, 33 }, { GLBCE_REV_PERC, 65 },
        { GLBCE_FWD_PERC, 65 }, { GLBCE_GAMMA_LUT, 257 },
    };
    static const uint32_t not_lut[] = {
        GLBCE_STRENGTH, GLBCE_PERCEPT_EN, GLBCE_GAMMA_EN, GLBCE_TILE_POS,
    };
    QTestState *q = viss_start(GLBCE_EN);

    for (unsigned i = 0; i < ARRAY_SIZE(lut); i++) {
        for (unsigned j = 0; j < lut[i].n; j++) {
            wr(q, lut[i].base + 4 * j, j);              /* outside a frame */
        }
    }
    expect_none(q, GLBCE_LUT_FI, GLBCE_INT_STAT);
    frame_begin(q);
    for (unsigned i = 0; i < ARRAY_SIZE(not_lut); i++) {
        wr(q, not_lut[i], 1);
        expect_none(q, not_lut[i], GLBCE_INT_STAT);
    }
    for (unsigned i = 0; i < ARRAY_SIZE(lut); i++) {
        for (unsigned j = 0; j < lut[i].n; j++) {
            uint32_t off = lut[i].base + 4 * j;

            g_assert_cmphex(rd(q, off), ==, j);
            expect_none(q, off, GLBCE_INT_STAT);
            wr(q, off, j + 1);
            expect_err(q, off, GLBCE_INT_STAT, 0, EV_GLBCE_CFG_ERR);
            g_assert_cmphex(rd(q, off), ==, j + 1);     /* stored */
        }
    }
    frame_end(q);
    qtest_quit(q);
}

enum { ANY, WR_ONLY };

typedef struct LutRam {
    uint32_t off;       /* first word */
    unsigned n;         /* words */
    uint8_t acc;
    uint32_t stat;
    uint8_t bit;
    int8_t ev;
    uint32_t fcc2;      /* FLEXCC_CFG_2 enables it needs, 0: none */
} LutRam;

/*
 * The VISS LUTs and RAMs TRM 6.7.3.1.12.2 (Table 6-133) and 6.7.3.2.3.1
 * (Table 6-136) forbid during the active frame, by sheet 248's *_INT_STAT
 * fields: an access during a VISS frame sets the bit and its INTD event.
 */
static const LutRam fcp_luts[] = {
    /* FLEXCFA_INT_STATUS: LUT, PIXEL_RAM, FIR coefficients, DLUTs, CLUTs */
    { 0x108000, 320, ANY, CFA_INT_STATUS, 0, EV_FCFA_CFG_ERR, 0 },
    { 0x10c000, 2048, ANY, CFA_INT_STATUS, 1, EV_FCFA_CFG_ERR, 0 },
    { 0x10900c, 864, WR_ONLY, CFA_INT_STATUS, 2, EV_FCFA_CFG_ERR, 0 },
    { 0x158000, 639, ANY, CFA_INT_STATUS, 3, EV_FCFA_CFG_ERR, 0 },
    { 0x159000, 639, ANY, CFA_INT_STATUS, 3, EV_FCFA_CFG_ERR, 0 },
    { 0x15a000, 639, ANY, CFA_INT_STATUS, 3, EV_FCFA_CFG_ERR, 0 },
    { 0x15b000, 639, ANY, CFA_INT_STATUS, 3, EV_FCFA_CFG_ERR, 0 },
    { 0x10ac00, 320, ANY, CFA_INT_STATUS, 4, EV_FCFA_CFG_ERR, 0 },
    { 0x10b100, 320, ANY, CFA_INT_STATUS, 4, EV_FCFA_CFG_ERR, 0 },
    { 0x10b600, 320, ANY, CFA_INT_STATUS, 4, EV_FCFA_CFG_ERR, 0 },
    { 0x10bb00, 320, ANY, CFA_INT_STATUS, 4, EV_FCFA_CFG_ERR, 0 },
    /* FLEXCC_INT_STATUS: contrast LUTs C1-C3, 12-to-8 LUTs, when enabled */
    { 0x110800, 257, ANY, FCC_INT_STATUS, 5, EV_FCC_CFG_ERR, BIT(8) },
    { 0x111000, 257, ANY, FCC_INT_STATUS, 6, EV_FCC_CFG_ERR, BIT(8) },
    { 0x111800, 257, ANY, FCC_INT_STATUS, 7, EV_FCC_CFG_ERR, BIT(8) },
    { 0x112000, 257, ANY, FCC_INT_STATUS, 8, EV_FCC_CFG_ERR, BIT(1) },
    { 0x112800, 257, ANY, FCC_INT_STATUS, 9, EV_FCC_CFG_ERR, BIT(0) },
    { 0x113000, 257, ANY, FCC_INT_STATUS, 10, EV_FCC_CFG_ERR, BIT(3) },
    /* FLEXEE_INT_STATUS: EE LUT, line RAM */
    { 0x152000, 2048, ANY, EE_INT_STATUS, 0, EV_EE_CFG_ERR, 0 },
    { 0x154000, 2048, ANY, EE_INT_STATUS, 1, EV_EE_CFG_ERR, 0 },
};

static const LutRam rawfe_luts[] = {
    /* RAWFE_INT_STAT (Table 6-136) */
    { 0x121800, 320, ANY, RAWFE_INT_STAT, 0, EV_RAWFE_CFG_ERR, 0 },
    { 0x121000, 320, ANY, RAWFE_INT_STAT, 1, EV_RAWFE_CFG_ERR, 0 },
    { 0x120800, 320, ANY, RAWFE_INT_STAT, 2, EV_RAWFE_CFG_ERR, 0 },
    { 0x122000, 320, ANY, RAWFE_INT_STAT, 3, EV_RAWFE_CFG_ERR, 0 },
    { 0x122800, 320, ANY, RAWFE_INT_STAT, 4, EV_RAWFE_CFG_ERR, 0 },
    { 0x132000, 2048, ANY, RAWFE_INT_STAT, 5, EV_RAWFE_CFG_ERR, 0 },
    { 0x130000, 2048, ANY, RAWFE_INT_STAT, 6, EV_RAWFE_CFG_ERR, 0 },
    { 0x123000, 256, ANY, RAWFE_INT_STAT, 7, EV_RAWFE_CFG_ERR, 0 },
    { 0x124000, 2048, ANY, RAWFE_INT_STAT, 8, EV_RAWFE_CFG_ERR, 0 },
    { 0x128000, 4864, ANY, RAWFE_INT_STAT, 9, EV_RAWFE_CFG_ERR, 0 },
};

/* @l's first and last word, during a frame, offset by @fcp */
static void lut_check(QTestState *q, const LutRam *l, uint32_t fcp)
{
    uint32_t ends[2] = { l->off + fcp, l->off + fcp + 4 * (l->n - 1) };

    if (l->fcc2) {
        wr(q, fcp + FCC_CFG_2, 0);                      /* LUT disabled */
        rd(q, ends[0]);
        wr(q, ends[0], 1);
        expect_none(q, ends[0], l->stat + fcp);
        wr(q, fcp + FCC_CFG_2, l->fcc2);
    }
    for (int e = 0; e < 2; e++) {
        rd(q, ends[e]);
        if (l->acc == WR_ONLY) {
            expect_none(q, ends[e], l->stat + fcp);
        } else {
            expect_err(q, ends[e], l->stat + fcp, l->bit, l->ev);
        }
        wr(q, ends[e], 0x5);
        expect_err(q, ends[e], l->stat + fcp, l->bit, l->ev);
    }
    if (l->fcc2) {
        wr(q, fcp + FCC_CFG_2, 0);
    }
}

/*
 * RAWFE and FCP LUTs and RAMs: no error outside a frame; during one the
 * first and last word of each (reads too, except the CFA FIR coefficients:
 * writes only), with the FCC LUTs only while FLEXCC_CFG_2 enables them.
 */
static void test_lut_rams(void)
{
    QTestState *q = viss_start(0);

    for (unsigned i = 0; i < ARRAY_SIZE(rawfe_luts); i++) {
        rd(q, rawfe_luts[i].off);
        wr(q, rawfe_luts[i].off, 1);
    }
    for (unsigned i = 0; i < ARRAY_SIZE(fcp_luts); i++) {
        rd(q, fcp_luts[i].off);
        wr(q, fcp_luts[i].off, 1);
    }
    expect_none(q, 0x120800, RAWFE_INT_STAT);
    expect_none(q, 0x108000, CFA_INT_STATUS);
    expect_none(q, 0x110800, FCC_INT_STATUS);
    expect_none(q, 0x152000, EE_INT_STATUS);

    frame_begin(q);
    for (unsigned i = 0; i < ARRAY_SIZE(rawfe_luts); i++) {
        lut_check(q, &rawfe_luts[i], 0);
    }
    for (unsigned i = 0; i < ARRAY_SIZE(fcp_luts); i++) {
        lut_check(q, &fcp_luts[i], 0);
    }
    frame_end(q);
    qtest_quit(q);
}

/*
 * FCP2 (CFA, FCC and EE copies at +0x60000 / EE at +0x10000): with
 * FCP2_CNTL.PIXCLK_EN its LUTs and RAMs give the same errors and INTD
 * events as FCP's (into FCP2's own INT_STATUS registers); without it none.
 * FCP2's DLUTs are at 0x15C000-0x15FFFF (sheet 248 VISS_FCP2_CFA DLUT0-3).
 */
static void test_fcp2(void)
{
    QTestState *q = viss_start(0);
    LutRam l;

    frame_begin(q);
    wr(q, FCP2 + 0x108000, 1);                          /* PIXCLK_EN 0 */
    wr(q, 0x15c000, 1);
    wr(q, FCP2 + 0x110800, 1);
    wr(q, 0x162000, 1);
    expect_none(q, FCP2 + 0x108000, FCP2 + CFA_INT_STATUS);
    expect_none(q, FCP2 + 0x110800, FCP2 + FCC_INT_STATUS);
    expect_none(q, 0x162000, FCP2_EE_INT);

    wr(q, FCP2_CNTL, 1);                                /* PIXCLK_EN */
    for (unsigned i = 0; i < ARRAY_SIZE(fcp_luts); i++) {
        l = fcp_luts[i];
        if (l.stat == EE_INT_STATUS) {
            /* FCP2's EE is at +0x10000 */
            l.off += 0x10000;
            l.stat = FCP2_EE_INT;
            lut_check(q, &l, 0);
        } else if (l.off >= 0x158000 && l.off < 0x15c000) {
            /* FCP2's DLUTs are at +0x4000 */
            l.off += 0x4000;
            l.stat += FCP2;
            lut_check(q, &l, 0);
        } else {
            lut_check(q, &l, FCP2);
        }
    }
    frame_end(q);
    qtest_quit(q);
}

/*
 * FCP2 debug status: with PIXCLK_EN and DBG_EN, CFA's SOF / SOL events at
 * frame start and FCC's EOP (no output interface enabled) at its end, W1TC;
 * an FCP2 histogram read begun and not finished is reported at the next
 * frame start (FLEXCC_INT_STATUS HIST_READ_ERR, INTD FCC_HIST_READ_ERR).
 */
static void test_fcp2_debug_hist(void)
{
    QTestState *q = viss_start(0);

    wr(q, FCP2 + CFA_DEBUG_CTL, 0x7);
    wr(q, FCP2 + FCC_DEBUG_CTL, 0x1fff);
    frame_begin(q);                                     /* PIXCLK_EN 0 */
    frame_end(q);
    g_assert_cmphex(rd(q, FCP2 + CFA_DEBUG_STAT), ==, 0);
    g_assert_cmphex(rd(q, FCP2 + FCC_DEBUG_STAT), ==, 0);

    wr(q, FCP2_CNTL, 1);
    frame_begin(q);
    g_assert_cmphex(rd(q, FCP2 + CFA_DEBUG_STAT), ==, 0x6);
    g_assert_cmphex(rd(q, FCP2 + FCC_DEBUG_STAT), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, FCP2 + FCC_DEBUG_STAT), ==, BIT(12));
    wr(q, FCP2 + CFA_DEBUG_STAT, 0x6);
    wr(q, FCP2 + FCC_DEBUG_STAT, BIT(12));
    g_assert_cmphex(rd(q, FCP2 + CFA_DEBUG_STAT), ==, 0);
    g_assert_cmphex(rd(q, FCP2 + FCC_DEBUG_STAT), ==, 0);

    wr(q, INTD_STCLR_L0_0, 0xffffffff);
    rd(q, FCP2 + FCC_HIST0);                            /* begun, not done */
    frame_begin(q);
    g_assert_cmphex(rd(q, FCP2 + FCC_INT_STATUS), ==, BIT(11));
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0_0) & BIT(EV_FCC_HIST_READ_ERR), !=, 0);
    frame_end(q);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-viss-regs/reset-access", test_reset_access);
    qtest_add_func("/j784s4-vpac-viss-regs/constants", test_constants);
    qtest_add_func("/j784s4-vpac-viss-regs/lse-status-error",
                   test_lse_status_error);
    qtest_add_func("/j784s4-vpac-viss-regs/glbce-luts", test_glbce_luts);
    qtest_add_func("/j784s4-vpac-viss-regs/lut-rams", test_lut_rams);
    qtest_add_func("/j784s4-vpac-viss-regs/fcp2", test_fcp2);
    qtest_add_func("/j784s4-vpac-viss-regs/fcp2-debug-hist",
                   test_fcp2_debug_hist);
    return g_test_run();
}
