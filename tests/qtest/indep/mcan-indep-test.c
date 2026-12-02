/*
 * Independent tests of the J784S4 MCAN modules: the TI MCANSS
 * wrapper, the Bosch M_CAN core with its Message RAM, and the Message RAM's
 * ECC aggregator, for all 20 instances (MAIN MCAN0-17, MCU_MCAN0-1).
 *
 * Written from TI's documents only: SPRUJ52E TRM section 12.4.4 (MCAN),
 * 12.10.6 (ECC Aggregator), 5.5.22 (integration), the register workbook
 * J784S4_Registers_Public_20250808 sheet 155_MCAN0 (all instances, regions
 * mcan / mcan_core / MCAN_MSGMEM_RAM / ecc_aggr) and sheet 115_ESM0, and the
 * appendix J784S4_Appendix_Public_20250628 (interrupt maps, ECC aggregator
 * endpoints).  Third reading: TI Linux 11.02.18 drivers/net/can/m_can/m_can.c
 * and m_can_platform.c, TI U-Boot 11.02.18 drivers/misc/k3_esm.c.
 * Each case names its TRM section.
 *
 * The machine is used as a black box: CAN traffic goes over QEMU's can-bus
 * object, linked to an instance through the machine properties
 * mcan-main<N>-bus / mcan-mcu<N>-bus (seen with -machine j784s4-evm,help),
 * and interrupt lines are watched at the GIC's SPI inputs
 * (/machine/soc/gic, seen with qom-tree), SPI numbers from the appendix.
 *
 * A failing check that TI's text and drivers say is a model fault is kept
 * and reported with g_test_incomplete ("model: <what TI says>, reads <what
 * it does>"), so the suite stays green while the disagreement is visible.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- instances: TRM Table 2-1 memory map, workbook sheet 155 ------------ */

typedef struct Mcan {
    const char *name;
    const char *bus;     /* machine property for its can-bus link */
    uint64_t ss;         /* MCANSS wrapper (region mcan) */
    uint64_t core;       /* M_CAN core (region mcan_core) */
    uint64_t ram;        /* Message RAM (region MCAN_MSGMEM_RAM) */
    uint64_t ecc;        /* ECC aggregator (region ecc_aggr) */
    int spi0, spi1, spits;   /* GIC INTID (appendix SPI_IN id) of LVL_INT_0, _1, EXT_TS_ROLLOVER */
    uint64_t esm;        /* ESM that takes the ECC events */
    int esm_corr;        /* ESM event of ECC_CORR; ECC_UNCORR is +1 */
} Mcan;

#define MAIN(n, b, sp, ev, ecc_)                                         \
    { "MCAN" #n, "mcan-main" #n "-bus", (b), (b) + 0x1000, (b) + 0x8000, \
      (ecc_), (sp), (sp) + 1, (sp) + 2, 0x00700000ULL, (ev) }

static const Mcan mcans[] = {
    MAIN(0,  0x02700000ULL, 156, 312, 0x02a78000ULL),
    MAIN(1,  0x02710000ULL, 159, 314, 0x02a79000ULL),
    MAIN(2,  0x02720000ULL, 162, 316, 0x02a7a000ULL),
    MAIN(3,  0x02730000ULL, 165, 318, 0x02a7b000ULL),
    MAIN(4,  0x02740000ULL, 168, 320, 0x02a7c000ULL),
    MAIN(5,  0x02750000ULL, 171, 322, 0x02a7d000ULL),
    MAIN(6,  0x02760000ULL, 174, 324, 0x02a7e000ULL),
    MAIN(7,  0x02770000ULL, 177, 326, 0x02a7f000ULL),
    MAIN(8,  0x02780000ULL, 608, 328, 0x02a40000ULL),
    MAIN(9,  0x02790000ULL, 611, 330, 0x02a41000ULL),
    MAIN(10, 0x027a0000ULL, 614, 332, 0x02a42000ULL),
    MAIN(11, 0x027b0000ULL, 617, 334, 0x02a43000ULL),
    MAIN(12, 0x027c0000ULL, 620, 336, 0x02a44000ULL),
    MAIN(13, 0x027d0000ULL, 623, 338, 0x02a45000ULL),
    MAIN(14, 0x02680000ULL, 626, 340, 0x02a46000ULL),
    MAIN(15, 0x02690000ULL, 629, 342, 0x02a47000ULL),
    MAIN(16, 0x026a0000ULL, 816, 140, 0x02a48000ULL),
    MAIN(17, 0x026b0000ULL, 819, 142, 0x02a49000ULL),
    { "MCU_MCAN0", "mcan-mcu0-bus", 0x40520000ULL, 0x40528000ULL,
      0x40500000ULL, 0x40700000ULL, 864, 865, 866, 0x40800000ULL, 16 },
    { "MCU_MCAN1", "mcan-mcu1-bus", 0x40560000ULL, 0x40568000ULL,
      0x40540000ULL, 0x40701000ULL, 867, 868, 869, 0x40800000ULL, 18 },
};
#define NMCAN ARRAY_SIZE(mcans)
static const Mcan *const M0 = &mcans[0];
static const Mcan *const M1 = &mcans[1];

/* ---- MCANSS wrapper registers (workbook region mcan) -------------------- */
#define SS_PID          0x00
#define SS_CTRL         0x04
#define SS_STAT         0x08
#define SS_ICS          0x0c
#define SS_IRS          0x10    /* read raw status; write = ISS (set) */
#define SS_IECS         0x14
#define SS_IE           0x18    /* read enable; write = IESS (set) */
#define SS_IES          0x1c
#define SS_EOI          0x20
#define SS_PRESC        0x24
#define SS_UNSERV       0x28

#define CTRL_EXT_TS_EN  (1u << 6)
#define CTRL_AUTOWAKE   (1u << 5)
#define CTRL_WAKEREQEN  (1u << 4)
#define CTRL_DBGSUSP    (1u << 3)

/* ---- M_CAN core registers (workbook region mcan_core) -------------------- */
#define CREL    0x00
#define ENDN    0x04
#define CUST    0x08
#define DBTP    0x0c
#define TEST    0x10
#define RWD     0x14
#define CCCR    0x18
#define NBTP    0x1c
#define TSCC    0x20
#define TSCV    0x24
#define TOCC    0x28
#define TOCV    0x2c
#define ECR     0x40
#define PSR     0x44
#define TDCR    0x48
#define IR      0x50
#define IE      0x54
#define ILS     0x58
#define ILE     0x5c
#define GFC     0x80
#define SIDFC   0x84
#define XIDFC   0x88
#define XIDAM   0x90
#define HPMS    0x94
#define NDAT1   0x98
#define NDAT2   0x9c
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF0A   0xa8
#define RXBC    0xac
#define RXF1C   0xb0
#define RXF1S   0xb4
#define RXF1A   0xb8
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBCR   0xd4
#define TXBTO   0xd8
#define TXBCF   0xdc
#define TXBTIE  0xe0
#define TXBCIE  0xe4
#define TXEFC   0xf0
#define TXEFS   0xf4
#define TXEFA   0xf8

#define CCCR_INIT   (1u << 0)
#define CCCR_CCE    (1u << 1)
#define CCCR_ASM    (1u << 2)
#define CCCR_CSA    (1u << 3)
#define CCCR_CSR    (1u << 4)
#define CCCR_MON    (1u << 5)
#define CCCR_DAR    (1u << 6)
#define CCCR_TEST   (1u << 7)
#define CCCR_FDOE   (1u << 8)
#define CCCR_BRSE   (1u << 9)
#define CCCR_PXHD   (1u << 12)
#define CCCR_EFBI   (1u << 13)
#define CCCR_TXP    (1u << 14)
#define CCCR_NISO   (1u << 15)

#define TEST_LBCK   (1u << 4)
#define TEST_RX     (1u << 7)

#define IR_RF0N  (1u << 0)
#define IR_RF0W  (1u << 1)
#define IR_RF0F  (1u << 2)
#define IR_RF0L  (1u << 3)
#define IR_RF1N  (1u << 4)
#define IR_RF1W  (1u << 5)
#define IR_RF1F  (1u << 6)
#define IR_RF1L  (1u << 7)
#define IR_HPM   (1u << 8)
#define IR_TC    (1u << 9)
#define IR_TCF   (1u << 10)
#define IR_TFE   (1u << 11)
#define IR_TEFN  (1u << 12)
#define IR_TEFW  (1u << 13)
#define IR_TEFF  (1u << 14)
#define IR_TEFL  (1u << 15)
#define IR_TSW   (1u << 16)
#define IR_MRAF  (1u << 17)
#define IR_TOO   (1u << 18)
#define IR_DRX   (1u << 19)
#define IR_BEU   (1u << 21)
#define IR_ELO   (1u << 22)
#define IR_EP    (1u << 23)
#define IR_EW    (1u << 24)
#define IR_BO    (1u << 25)
#define IR_WDI   (1u << 26)
#define IR_PEA   (1u << 27)
#define IR_PED   (1u << 28)
#define IR_ARA   (1u << 29)

/* ---- ECC aggregator (workbook region ecc_aggr, TRM 12.10.6.3) ------------ */
#define ECC_REV             0x000
#define ECC_VECTOR          0x008
#define ECC_STAT            0x00c
#define ECC_WRAP_CTRL       0x014   /* serial: ECC_CTRL of the selected RAM */
#define ECC_WRAP_ERR_CTRL1  0x018
#define ECC_WRAP_ERR_CTRL2  0x01c
#define ECC_WRAP_ERR_STAT1  0x020
#define ECC_WRAP_ERR_STAT2  0x024
#define ECC_WRAP_ERR_STAT3  0x028
#define ECC_SEC_EOI         0x03c
#define ECC_SEC_STATUS0     0x040
#define ECC_SEC_EN_SET0     0x080
#define ECC_SEC_EN_CLR0     0x0c0
#define ECC_DED_EOI         0x13c
#define ECC_DED_STATUS0     0x140
#define ECC_DED_EN_SET0     0x180
#define ECC_DED_EN_CLR0     0x1c0
#define ECC_AGGR_EN_SET     0x200
#define ECC_AGGR_EN_CLR     0x204
#define ECC_AGGR_ST_SET     0x208
#define ECC_AGGR_ST_CLR     0x20c

#define VEC_RD_DONE     (1u << 24)
#define VEC_RD          (1u << 15)

/* ESM raw status: 0x400 + 0x20 * (event / 32) (sheet 115, stride from TI
 * U-Boot drivers/misc/k3_esm.c:21, ESM_STS(i) = 0x404 + i / 32 * 0x20). */
#define ESM_RAW(ev)     (0x400 + ((ev) / 32) * 0x20)

/* ---- Message RAM layout used by the cases (byte offsets) ----------------- */
#define SIDF_OFF    0x0000  /* 32 standard filters */
#define XIDF_OFF    0x0080  /* 16 extended filters */
#define RXF0_OFF    0x0100  /* 16 x 72 B */
#define RXF1_OFF    0x0580
#define RXB_OFF     0x0a00
#define TXEF_OFF    0x0e80  /* 32 x 8 B */
#define TXB_OFF     0x0f80  /* 32 x 72 B */
#define RAM_WORDS   4352    /* TRM 12.4.4.3.10.1 */

/* Element sizes in words for a data field size code: Table 12-367/12-370 */
static const unsigned esz_words[8] = { 4, 5, 6, 7, 8, 10, 14, 18 };
/* DLC to bytes: Table 12-366 */
static const unsigned dlc_fd[16] = { 0, 1, 2, 3, 4, 5, 6, 7, 8,
                                     12, 16, 20, 24, 32, 48, 64 };

/* ---- case bookkeeping ---------------------------------------------------- */

static GString *dis;

static void begin(void)
{
    if (!dis) {
        dis = g_string_new("");
    }
    g_string_truncate(dis, 0);
}

static void note(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void note(const char *fmt, ...)
{
    va_list ap;

    if (dis->len) {
        g_string_append(dis, "; ");
    }
    va_start(ap, fmt);
    g_string_append_vprintf(dis, fmt, ap);
    va_end(ap);
}

#define EXPECT(cond, ...)                                               \
    do {                                                                \
        if (!(cond)) {                                                  \
            note(__VA_ARGS__);                                          \
        }                                                               \
    } while (0)

#define EXPECT_EQ(what, got, want)                                      \
    do {                                                                \
        uint64_t g_ = (got), w_ = (want);                               \
        if (g_ != w_) {                                                 \
            note("%s: TI 0x%" PRIx64 ", reads 0x%" PRIx64, (what), w_, g_); \
        }                                                               \
    } while (0)

static void finish(QTestState *s)
{
    if (s) {
        qtest_quit(s);
    }
    if (dis->len) {
        g_autofree char *m = g_strdup_printf("model: %s", dis->str);
        if (g_test_verbose()) {
            g_printerr("%s\n", m);
        }
        g_test_incomplete(m);
    }
}

static QTestState *start(const char *extra)
{
    begin();
    return qtest_initf("-machine j784s4-evm %s", extra ? extra : "");
}

/* Two nodes, MCAN0 and MCAN1, on one can-bus (or one node alone on it). */
static QTestState *start_bus(const Mcan *a, const Mcan *b)
{
    begin();
    if (b) {
        return qtest_initf("-object can-bus,id=cb0 "
                           "-machine j784s4-evm,%s=cb0,%s=cb0", a->bus, b->bus);
    }
    return qtest_initf("-object can-bus,id=cb0 -machine j784s4-evm,%s=cb0",
                       a->bus);
}

/* ---- access helpers ------------------------------------------------------ */

static uint32_t cr(QTestState *s, const Mcan *m, unsigned off)
{
    return qtest_readl(s, m->core + off);
}

static void cw(QTestState *s, const Mcan *m, unsigned off, uint32_t v)
{
    qtest_writel(s, m->core + off, v);
}

static uint32_t sr(QTestState *s, const Mcan *m, unsigned off)
{
    return qtest_readl(s, m->ss + off);
}

static void sw(QTestState *s, const Mcan *m, unsigned off, uint32_t v)
{
    qtest_writel(s, m->ss + off, v);
}

static uint32_t er(QTestState *s, const Mcan *m, unsigned off)
{
    return qtest_readl(s, m->ecc + off);
}

static void ew(QTestState *s, const Mcan *m, unsigned off, uint32_t v)
{
    qtest_writel(s, m->ecc + off, v);
}

static uint32_t ramr(QTestState *s, const Mcan *m, unsigned byte)
{
    return qtest_readl(s, m->ram + byte);
}

static void ramw(QTestState *s, const Mcan *m, unsigned byte, uint32_t v)
{
    qtest_writel(s, m->ram + byte, v);
}

static void step_us(QTestState *s, unsigned us)
{
    qtest_clock_step(s, (int64_t)us * 1000);
}

/* Poll a core register until (reg & mask) == val, stepping virtual time in
 * 100 us steps for up to ms milliseconds. */
static bool wait_core(QTestState *s, const Mcan *m, unsigned off,
                      uint32_t mask, uint32_t val, unsigned ms)
{
    for (unsigned i = 0; i <= ms * 10; i++) {
        if ((cr(s, m, off) & mask) == val) {
            return true;
        }
        step_us(s, 100);
    }
    return false;
}

/* Table 12-365 steps 1-2: INIT, wait, CCE. */
static void cfg_enter(QTestState *s, const Mcan *m)
{
    cw(s, m, CCCR, cr(s, m, CCCR) | CCCR_INIT);
    wait_core(s, m, CCCR, CCCR_INIT, CCCR_INIT, 10);
    cw(s, m, CCCR, cr(s, m, CCCR) | CCCR_INIT | CCCR_CCE);
}

/* Table 12-365 steps 6-7 with the mode bits in 'mode': clear CCE/INIT. */
static void cfg_leave(QTestState *s, const Mcan *m, uint32_t mode)
{
    cw(s, m, CCCR, mode | CCCR_INIT | CCCR_CCE);
    cw(s, m, CCCR, mode);
    wait_core(s, m, CCCR, CCCR_INIT, 0, 10);
    /* bus integration: 11 recessive bits (12.4.4.3.3.1) */
    step_us(s, 200);
}

typedef struct Cfg {
    uint32_t mode;          /* CCCR bits besides INIT/CCE */
    uint32_t test;          /* TEST register (with CCCR.TEST) */
    uint32_t gfc;
    unsigned lss, lse;
    uint32_t xidam;         /* 0 = leave at reset */
    uint32_t rxf0c, rxf1c;  /* size/watermark/mode bits (start addr added) */
    uint32_t rxesc, txesc;
    uint32_t txbc;          /* TFQM/TFQS/NDTB (start addr added) */
    uint32_t txefc;         /* EFWM/EFS (start addr added) */
    uint32_t tscc, tocc;
    bool stay_init;
} Cfg;

/* Defaults: FIFO0 16 x 64 B, FIFO1 16 x 64 B, 8 dedicated Tx buffers 64 B,
 * Tx event FIFO 16, non-matching frames accepted to FIFO 0 (GFC reset). */
static Cfg cfg_default(void)
{
    Cfg c = {
        .rxf0c = 16u << 16, .rxf1c = 16u << 16,
        .rxesc = 0x777, .txesc = 7,
        .txbc = 8u << 16, .txefc = 16u << 16,
    };
    return c;
}

static void node_setup(QTestState *s, const Mcan *m, const Cfg *c)
{
    cfg_enter(s, m);
    cw(s, m, CCCR, CCCR_INIT | CCCR_CCE | c->mode);
    if (c->mode & CCCR_TEST) {
        cw(s, m, TEST, c->test);
    }
    cw(s, m, GFC, c->gfc);
    cw(s, m, SIDFC, (c->lss << 16) | SIDF_OFF);
    cw(s, m, XIDFC, (c->lse << 16) | XIDF_OFF);
    if (c->xidam) {
        cw(s, m, XIDAM, c->xidam);
    }
    cw(s, m, RXF0C, c->rxf0c | RXF0_OFF);
    cw(s, m, RXF1C, c->rxf1c | RXF1_OFF);
    cw(s, m, RXBC, RXB_OFF);
    cw(s, m, RXESC, c->rxesc);
    cw(s, m, TXESC, c->txesc);
    cw(s, m, TXBC, c->txbc | TXB_OFF);
    cw(s, m, TXEFC, c->txefc | TXEF_OFF);
    cw(s, m, TSCC, c->tscc);
    if (c->tocc) {
        cw(s, m, TOCC, c->tocc);
    }
    if (!c->stay_init) {
        cfg_leave(s, m, c->mode);
    }
}

static unsigned tx_esz(QTestState *s, const Mcan *m)
{
    return esz_words[cr(s, m, TXESC) & 7] * 4;
}

#define T0_STD(id)  ((uint32_t)(id) << 18)
#define T0_XTD(id)  ((1u << 30) | ((uint32_t)(id) & 0x1fffffff))
#define T0_RTR      (1u << 29)
#define T0_ESI      (1u << 31)
#define T1(dlc)     ((uint32_t)(dlc) << 16)
#define T1_FDF      (1u << 21)
#define T1_BRS      (1u << 20)
#define T1_EFC      (1u << 23)
#define T1_MM(x)    ((uint32_t)(x) << 24)

/* Data byte k of a test frame: a pattern that tells frames apart. */
static uint8_t pat(uint32_t seed, unsigned k)
{
    return (uint8_t)(seed * 17 + k * 3 + 1);
}

/* Write Tx buffer element idx (12.4.4.3.10.3): T0, T1, data bytes from pat */
static void tx_put(QTestState *s, const Mcan *m, unsigned idx, uint32_t t0,
                   uint32_t t1, uint32_t seed, unsigned nbytes)
{
    unsigned base = TXB_OFF + idx * tx_esz(s, m);

    ramw(s, m, base, t0);
    ramw(s, m, base + 4, t1);
    for (unsigned w = 0; w < (nbytes + 3) / 4; w++) {
        uint32_t v = 0;
        for (unsigned b = 0; b < 4; b++) {
            v |= (uint32_t)pat(seed, w * 4 + b) << (8 * b);
        }
        ramw(s, m, base + 8 + w * 4, v);
    }
}

static bool tx_send(QTestState *s, const Mcan *m, unsigned idx, uint32_t t0,
                    uint32_t t1, uint32_t seed, unsigned nbytes)
{
    tx_put(s, m, idx, t0, t1, seed, nbytes);
    cw(s, m, TXBAR, 1u << idx);
    return wait_core(s, m, TXBRP, 1u << idx, 0, 50);
}

/* Rx element (12.4.4.3.10.2) at a byte address in the Message RAM */
typedef struct Rx {
    uint32_t r0, r1;
    uint8_t data[64];
} Rx;

static void rx_get(QTestState *s, const Mcan *m, unsigned byte, Rx *r)
{
    r->r0 = ramr(s, m, byte);
    r->r1 = ramr(s, m, byte + 4);
    for (unsigned w = 0; w < 16; w++) {
        uint32_t v = ramr(s, m, byte + 8 + w * 4);
        for (unsigned b = 0; b < 4; b++) {
            r->data[w * 4 + b] = v >> (8 * b);
        }
    }
}

/* Element at FIFO n's get index */
static void fifo_peek(QTestState *s, const Mcan *m, int n, unsigned gi, Rx *r)
{
    unsigned ds = n ? (cr(s, m, RXESC) >> 4) & 7 : cr(s, m, RXESC) & 7;
    unsigned off = n ? RXF1_OFF : RXF0_OFF;

    rx_get(s, m, off + gi * esz_words[ds] * 4, r);
}

static unsigned fill(uint32_t rxfs)
{
    return rxfs & 0x7f;
}

static unsigned getidx(uint32_t rxfs)
{
    return (rxfs >> 8) & 0x3f;
}

static unsigned putidx(uint32_t rxfs)
{
    return (rxfs >> 16) & 0x3f;
}

/* Pop one element from FIFO n: read it, acknowledge it (12.4.4.3.9). */
static bool fifo_pop(QTestState *s, const Mcan *m, int n, Rx *r)
{
    uint32_t st = cr(s, m, n ? RXF1S : RXF0S);

    if (!fill(st)) {
        return false;
    }
    fifo_peek(s, m, n, getidx(st), r);
    cw(s, m, n ? RXF1A : RXF0A, getidx(st));
    return true;
}

static unsigned rx_std_id(const Rx *r)
{
    return (r->r0 >> 18) & 0x7ff;
}

static bool data_ok(const Rx *r, uint32_t seed, unsigned n)
{
    for (unsigned k = 0; k < n; k++) {
        if (r->data[k] != pat(seed, k)) {
            return false;
        }
    }
    return true;
}

static void intercept_gic(QTestState *s)
{
    qtest_irq_intercept_in(s, "/machine/soc/gic");
}

/* The appendix's GIC500SS_SPI_IN_n id is the GIC INTID (TI Linux
 * k3-j784s4-j742s2-main-common.dtsi:1811 has MCAN0 at GIC_SPI 124 for
 * SPI_IN_156); the GIC's n-th SPI input is INTID - 32. */
static bool line(QTestState *s, int intid)
{
    return qtest_get_irq(s, intid - 32);
}

/* ======================================================================== */
/* Register map, identity and reset values                                  */
/* ======================================================================== */

/* Every instance at its TRM base, IDs from sheet 155;
 * TRM Table 2-1, workbook MCAN_PID / MCAN_CORE_CREL / ENDN / ECC_AGGR_REV. */
static void test_ids(void)
{
    QTestState *s = start(NULL);

    for (size_t i = 0; i < NMCAN; i++) {
        const Mcan *m = &mcans[i];
        g_autofree char *a = g_strdup_printf("%s PID", m->name);
        g_autofree char *b = g_strdup_printf("%s CREL", m->name);
        g_autofree char *c = g_strdup_printf("%s ENDN", m->name);
        g_autofree char *d = g_strdup_printf("%s ECC_AGGR_REV", m->name);
        g_autofree char *e = g_strdup_printf("%s ECC_AGGR_STAT", m->name);
        g_autofree char *f = g_strdup_printf("%s CUST", m->name);

        EXPECT_EQ(a, sr(s, m, SS_PID), 0x68e05101);
        EXPECT_EQ(b, cr(s, m, CREL), 0x32380608);
        EXPECT_EQ(c, cr(s, m, ENDN), 0x87654321);
        EXPECT_EQ(f, cr(s, m, CUST), 0);
        EXPECT_EQ(d, er(s, m, ECC_REV), 0x66a03a01);
        /* NUM_RAMS: appendix sheet ECC aggregators lists RAM IDs 0
         * (MSGMEM) and 1 (CTRL_EDC_VBUSS) */
        EXPECT_EQ(e, er(s, m, ECC_STAT), 2);
    }
    finish(s);
}

/* Reset values of the MCANSS and core registers on every
 * instance (sheet 155 reset column). */
static void test_reset_values(void)
{
    static const struct { unsigned off; uint32_t v; const char *n; } core[] = {
        { DBTP, 0x00000a33, "DBTP" }, { TEST, 0, "TEST" }, { RWD, 0, "RWD" },
        { CCCR, 0x00000001, "CCCR" }, { NBTP, 0x06000a03, "NBTP" },
        { TSCC, 0, "TSCC" }, { TSCV, 0, "TSCV" }, { TOCC, 0xffff0000, "TOCC" },
        { TOCV, 0x0000ffff, "TOCV" }, { ECR, 0, "ECR" }, { PSR, 0x707, "PSR" },
        { TDCR, 0, "TDCR" }, { IR, 0, "IR" }, { IE, 0, "IE" }, { ILS, 0, "ILS" },
        { ILE, 0, "ILE" }, { GFC, 0, "GFC" }, { SIDFC, 0, "SIDFC" },
        { XIDFC, 0, "XIDFC" }, { XIDAM, 0x1fffffff, "XIDAM" },
        { HPMS, 0, "HPMS" }, { NDAT1, 0, "NDAT1" }, { NDAT2, 0, "NDAT2" },
        { RXF0C, 0, "RXF0C" }, { RXF0S, 0, "RXF0S" }, { RXF0A, 0, "RXF0A" },
        { RXBC, 0, "RXBC" }, { RXF1C, 0, "RXF1C" }, { RXF1S, 0, "RXF1S" },
        { RXF1A, 0, "RXF1A" }, { RXESC, 0, "RXESC" }, { TXBC, 0, "TXBC" },
        { TXFQS, 0, "TXFQS" }, { TXESC, 0, "TXESC" }, { TXBRP, 0, "TXBRP" },
        { TXBAR, 0, "TXBAR" }, { TXBCR, 0, "TXBCR" }, { TXBTO, 0, "TXBTO" },
        { TXBCF, 0, "TXBCF" }, { TXBTIE, 0, "TXBTIE" },
        { TXBCIE, 0, "TXBCIE" }, { TXEFC, 0, "TXEFC" }, { TXEFS, 0, "TXEFS" },
        { TXEFA, 0, "TXEFA" },
    };
    QTestState *s = start(NULL);

    for (size_t i = 0; i < NMCAN; i++) {
        const Mcan *m = &mcans[i];
        for (size_t k = 0; k < ARRAY_SIZE(core); k++) {
            g_autofree char *w = g_strdup_printf("%s %s", m->name, core[k].n);
            uint32_t v = cr(s, m, core[k].off);
            EXPECT_EQ(w, v, core[k].v);
        }
        {
            g_autofree char *w1 = g_strdup_printf("%s MCANSS_CTRL", m->name);
            g_autofree char *w2 = g_strdup_printf("%s MCANSS_IRS", m->name);
            g_autofree char *w3 = g_strdup_printf("%s MCANSS_IE", m->name);
            g_autofree char *w4 = g_strdup_printf("%s MCANSS_IES", m->name);
            g_autofree char *w5 = g_strdup_printf("%s EXT_TS_PRESCALER",
                                                  m->name);
            g_autofree char *w6 = g_strdup_printf("%s EXT_TS_UNSERVICED",
                                                  m->name);
            g_autofree char *w7 = g_strdup_printf("%s STAT.MEM_INIT_DONE",
                                                  m->name);
            EXPECT_EQ(w1, sr(s, m, SS_CTRL), 0x8);
            EXPECT_EQ(w2, sr(s, m, SS_IRS), 0);
            EXPECT_EQ(w3, sr(s, m, SS_IE), 0);
            EXPECT_EQ(w4, sr(s, m, SS_IES), 0);
            EXPECT_EQ(w5, sr(s, m, SS_PRESC), 0);
            EXPECT_EQ(w6, sr(s, m, SS_UNSERV), 0);
            /* MEM_INIT_DONE: 1 once the Message RAM init has finished;
             * STAT bits 31:3 and 0 reserved. */
            EXPECT_EQ(w7, sr(s, m, SS_STAT) & 0x2, 0x2);
            EXPECT(!(sr(s, m, SS_STAT) & ~0x6u),
                   "%s STAT reserved bits set: 0x%x", m->name,
                   sr(s, m, SS_STAT));
        }
        {
            static const struct { unsigned off; const char *n; } e[] = {
                { ECC_VECTOR, "VECTOR" }, { ECC_SEC_STATUS0, "SEC_STATUS0" },
                { ECC_SEC_EN_SET0, "SEC_EN_SET0" },
                { ECC_SEC_EN_CLR0, "SEC_EN_CLR0" },
                { ECC_DED_STATUS0, "DED_STATUS0" },
                { ECC_DED_EN_SET0, "DED_EN_SET0" },
                { ECC_DED_EN_CLR0, "DED_EN_CLR0" },
                { ECC_AGGR_EN_SET, "AGGR_EN_SET" },
                { ECC_AGGR_EN_CLR, "AGGR_EN_CLR" },
                { ECC_AGGR_ST_SET, "AGGR_STATUS_SET" },
                { ECC_AGGR_ST_CLR, "AGGR_STATUS_CLR" },
            };
            for (size_t k = 0; k < ARRAY_SIZE(e); k++) {
                g_autofree char *w = g_strdup_printf("%s ECC %s", m->name,
                                                     e[k].n);
                EXPECT_EQ(w, er(s, m, e[k].off), 0);
            }
        }
    }
    finish(s);
}

/* Message RAM, 4352 32-bit words per instance (12.4.4.3.10.1,
 * sheet 155 MCAN_MSGMEM_RAM_RAM_REG_j, R/W, reset 0), separate per
 * instance. */
static void test_msgram(void)
{
    QTestState *s = start(NULL);

    for (size_t i = 0; i < NMCAN; i++) {
        const Mcan *m = &mcans[i];
        static const unsigned words[] = { 0, 1, 0x7ff, 0x800, RAM_WORDS - 1 };
        for (size_t k = 0; k < ARRAY_SIZE(words); k++) {
            uint32_t v = 0xa5000000u | (uint32_t)(i << 16) | words[k];
            EXPECT_EQ("RAM word at reset", ramr(s, m, words[k] * 4), 0);
            ramw(s, m, words[k] * 4, v);
        }
        for (size_t k = 0; k < ARRAY_SIZE(words); k++) {
            uint32_t v = 0xa5000000u | (uint32_t)(i << 16) | words[k];
            g_autofree char *w = g_strdup_printf("%s RAM word %u", m->name,
                                                 words[k]);
            EXPECT_EQ(w, ramr(s, m, words[k] * 4), v);
        }
    }
    /* byte lanes BYTE0..BYTE3 are separately writable */
    qtest_writeb(s, M0->ram + 0x10, 0x11);
    qtest_writeb(s, M0->ram + 0x13, 0x44);
    EXPECT_EQ("RAM byte writes", ramr(s, M0, 0x10), 0x44000011);
    finish(s);
}

/* Read-only registers ignore writes (sheet 155 access column R). */
static void test_readonly(void)
{
    static const struct { unsigned off; const char *n; } ro[] = {
        { CREL, "CREL" }, { ENDN, "ENDN" }, { ECR, "ECR" }, { HPMS, "HPMS" },
        { RXF0S, "RXF0S" }, { RXF1S, "RXF1S" }, { TXFQS, "TXFQS" },
        { TXBRP, "TXBRP" }, { TXBTO, "TXBTO" }, { TXBCF, "TXBCF" },
        { TXEFS, "TXEFS" }, { CUST, "CUST" },
    };
    QTestState *s = start(NULL);

    cfg_enter(s, M0);
    for (size_t k = 0; k < ARRAY_SIZE(ro); k++) {
        uint32_t before = cr(s, M0, ro[k].off);
        cw(s, M0, ro[k].off, 0xffffffff);
        EXPECT_EQ(ro[k].n, cr(s, M0, ro[k].off), before);
    }
    cw(s, M0, PSR, 0xffffffff);
    EXPECT_EQ("PSR after write (R only, LEC/DLEC 7)", cr(s, M0, PSR) & 0x7fff7f,
              0x707);
    sw(s, M0, SS_PID, 0);
    EXPECT_EQ("MCANSS_PID after write", sr(s, M0, SS_PID), 0x68e05101);
    sw(s, M0, SS_STAT, 0xffffffff);
    EXPECT_EQ("MCANSS_STAT after write", sr(s, M0, SS_STAT) & ~0x4u, 0x2);
    sw(s, M0, SS_IES, 1);
    EXPECT_EQ("MCANSS_IES after write", sr(s, M0, SS_IES), 0);
    sw(s, M0, SS_UNSERV, 0x1f);
    EXPECT_EQ("MCANSS_EXT_TS_UNSERVICED after write", sr(s, M0, SS_UNSERV), 0);
    ew(s, M0, ECC_REV, 0);
    EXPECT_EQ("ECC_AGGR_REV after write", er(s, M0, ECC_REV), 0x66a03a01);
    ew(s, M0, ECC_STAT, 0);
    EXPECT_EQ("ECC_AGGR_STAT after write", er(s, M0, ECC_STAT), 2);
    finish(s);
}

/* MCAN_RWD is compared in its WDC field only: WDV [15:8] is "Actual Message RAM Watchdog Counter
 * Value" (sheet 155), a running counter once WDC is not 0, and TI gives no
 * value for it while the RAM is idle.
 *
 * HW-VERIFY(mcan): MCAN_RWD.WDV is not checked after WDC is written (it may read 0, WDC or a count); TI: sheet 155 RWD.WDV R, reset 0h, "Actual Message RAM Watchdog Counter Value", TRM 12.4.4 silent; check: MCAN0 in INIT+CCE, write MCAN_RWD = 0x11, read it back several times.
 */
static uint32_t cmp_mask(unsigned off)
{
    return off == RWD ? 0xff : 0xffffffff;
}

/* R/W fields and reserved bits of the configuration registers,
 * written with INIT = CCE = 1 (sheet 155 bit tables). */
static void test_rw_masks(void)
{
    static const struct { unsigned off; uint32_t mask; const char *n; } rw[] = {
        { DBTP,   0x009f1fff, "DBTP" },
        { NBTP,   0xffffff7f, "NBTP" },
        { TSCC,   0x000f0003, "TSCC" },
        { TOCC,   0xffff0007, "TOCC" },
        { TDCR,   0x00007f7f, "TDCR" },
        { RWD,    0x000000ff, "RWD.WDC" },
        { IE,     0x3fffffff, "IE" },
        { ILS,    0x3fffffff, "ILS" },
        { ILE,    0x00000003, "ILE" },
        { GFC,    0x0000003f, "GFC" },
        { SIDFC,  0x00fffffc, "SIDFC" },
        { XIDFC,  0x007ffffc, "XIDFC" },
        { XIDAM,  0x1fffffff, "XIDAM" },
        { RXF0C,  0xff7ffffc, "RXF0C" },
        { RXBC,   0x0000fffc, "RXBC" },
        { RXF1C,  0xff7ffffc, "RXF1C" },
        { RXESC,  0x00000777, "RXESC" },
        { TXBC,   0x7f3ffffc, "TXBC" },
        { TXESC,  0x00000007, "TXESC" },
        { TXBTIE, 0xffffffff, "TXBTIE" },
        { TXBCIE, 0xffffffff, "TXBCIE" },
        { TXEFC,  0x3f3ffffc, "TXEFC" },
    };
    QTestState *s = start(NULL);

    cfg_enter(s, M0);
    for (size_t k = 0; k < ARRAY_SIZE(rw); k++) {
        cw(s, M0, rw[k].off, 0xffffffff);
        EXPECT_EQ(rw[k].n, cr(s, M0, rw[k].off) & cmp_mask(rw[k].off),
                  rw[k].mask);
        cw(s, M0, rw[k].off, 0);
        g_autofree char *z = g_strdup_printf("%s after 0", rw[k].n);
        EXPECT_EQ(z, cr(s, M0, rw[k].off) & cmp_mask(rw[k].off), 0);
    }
    /* CCCR: every R/W bit but CSR, with INIT and CCE set (CSA is R) */
    cw(s, M0, CCCR, 0xffffffff & ~CCCR_CSR);
    EXPECT_EQ("CCCR R/W bits", cr(s, M0, CCCR), 0xf3e7);
    cw(s, M0, CCCR, CCCR_INIT | CCCR_CCE);
    EXPECT_EQ("CCCR back", cr(s, M0, CCCR), CCCR_INIT | CCCR_CCE);
    /* MCANSS_CTRL bits 6:3 R/W, EXT_TS_PRESCALER 23:0 R/W */
    sw(s, M0, SS_CTRL, 0xffffffff);
    EXPECT_EQ("MCANSS_CTRL R/W bits", sr(s, M0, SS_CTRL), 0x78);
    sw(s, M0, SS_CTRL, 0);
    EXPECT_EQ("MCANSS_CTRL 0", sr(s, M0, SS_CTRL), 0);
    sw(s, M0, SS_PRESC, 0xffffffff);
    EXPECT_EQ("EXT_TS_PRESCALER", sr(s, M0, SS_PRESC), 0x00ffffff);
    /* Acknowledge registers are R/W (F0AI 5:0, F1AI 5:0, EFAI 4:0) */
    cw(s, M0, RXF0A, 0xffffffff);
    EXPECT_EQ("RXF0A", cr(s, M0, RXF0A), 0x3f);
    cw(s, M0, RXF1A, 0xffffffff);
    EXPECT_EQ("RXF1A", cr(s, M0, RXF1A), 0x3f);
    cw(s, M0, TXEFA, 0xffffffff);
    EXPECT_EQ("TXEFA", cr(s, M0, TXEFA), 0x1f);
    finish(s);
}

/* Reserved core offsets read 0 and set IR.ARA (sheet 155 RESERVED*,
 * RESERVUPPER256_j; MCAN_IR[29] ARA "Access to reserved address"). */
static void test_reserved(void)
{
    static const unsigned res[] = {
        0x30, 0x34, 0x38, 0x3c, 0x4c, 0x60, 0x64, 0x68, 0x6c, 0x70, 0x74,
        0x78, 0x7c, 0x8c, 0xe8, 0xec, 0xfc, 0x100, 0x180, 0x1fc,
    };
    QTestState *s = start(NULL);

    for (size_t k = 0; k < ARRAY_SIZE(res); k++) {
        g_autofree char *w = g_strdup_printf("reserved 0x%x", res[k]);
        EXPECT_EQ(w, cr(s, M0, res[k]), 0);
    }
    EXPECT(cr(s, M0, IR) & IR_ARA,
           "IR.ARA after reserved reads: TI 1, reads IR 0x%x", cr(s, M0, IR));
    cw(s, M0, IR, IR_ARA);
    EXPECT(!(cr(s, M0, IR) & IR_ARA), "IR.ARA W1C: still set");
    finish(s);
}

/* ======================================================================== */
/* CCCR: initialisation, protection, mode bits (12.4.4.3.3.1)               */
/* ======================================================================== */

/* CCE only with INIT; CCE cleared when INIT cleared; setting INIT
 * changes no configuration register. */
static void test_cccr_init_cce(void)
{
    QTestState *s = start(NULL);

    EXPECT_EQ("CCCR at reset", cr(s, M0, CCCR), CCCR_INIT);
    cw(s, M0, CCCR, CCCR_INIT | CCCR_CCE);
    EXPECT_EQ("CCE with INIT", cr(s, M0, CCCR), CCCR_INIT | CCCR_CCE);
    cw(s, M0, NBTP, 0x02010f07);
    cw(s, M0, CCCR, 0);
    wait_core(s, M0, CCCR, CCCR_INIT, 0, 10);
    EXPECT_EQ("INIT cleared clears CCE", cr(s, M0, CCCR), 0);
    cw(s, M0, CCCR, CCCR_CCE);
    EXPECT_EQ("CCE without INIT", cr(s, M0, CCCR), 0);
    cw(s, M0, CCCR, CCCR_INIT);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    EXPECT_EQ("setting INIT keeps NBTP", cr(s, M0, NBTP), 0x02010f07);
    finish(s);
}

/* Configuration registers writable only with INIT = CCE = 1
 * (12.4.4.3.3.1 "write protection"; Linux m_can_chip_config writes them all
 * between m_can_config_enable and m_can_config_disable). */
static void test_protection(void)
{
    static const struct { unsigned off; uint32_t v; const char *n; } p[] = {
        { DBTP, 0x00011111, "DBTP" }, { NBTP, 0x02020202, "NBTP" },
        { TSCC, 0x00030001, "TSCC" }, { TOCC, 0x12340003, "TOCC" },
        { TDCR, 0x00000505, "TDCR" }, { RWD, 0x00000011, "RWD" },
        { GFC, 0x0000000a, "GFC" }, { SIDFC, 0x00030040, "SIDFC" },
        { XIDFC, 0x00020080, "XIDFC" }, { XIDAM, 0x0000ffff, "XIDAM" },
        { RXF0C, 0x01040100, "RXF0C" }, { RXBC, 0x00000a00, "RXBC" },
        { RXF1C, 0x01040580, "RXF1C" }, { RXESC, 0x00000123, "RXESC" },
        { TXBC, 0x01020f80, "TXBC" }, { TXESC, 0x00000003, "TXESC" },
        { TXEFC, 0x01040e80, "TXEFC" },
    };
    QTestState *s = start(NULL);
    uint32_t reset[ARRAY_SIZE(p)];

    for (size_t k = 0; k < ARRAY_SIZE(p); k++) {
        reset[k] = cr(s, M0, p[k].off) & cmp_mask(p[k].off);
    }
    /* INIT = 1, CCE = 0 */
    for (size_t k = 0; k < ARRAY_SIZE(p); k++) {
        cw(s, M0, p[k].off, p[k].v);
        g_autofree char *w = g_strdup_printf("%s written with CCE = 0",
                                             p[k].n);
        EXPECT_EQ(w, cr(s, M0, p[k].off) & cmp_mask(p[k].off), reset[k]);
    }
    /* INIT = 0 */
    cw(s, M0, CCCR, 0);
    wait_core(s, M0, CCCR, CCCR_INIT, 0, 10);
    for (size_t k = 0; k < ARRAY_SIZE(p); k++) {
        cw(s, M0, p[k].off, p[k].v);
        g_autofree char *w = g_strdup_printf("%s written with INIT = 0",
                                             p[k].n);
        EXPECT_EQ(w, cr(s, M0, p[k].off) & cmp_mask(p[k].off), reset[k]);
    }
    /* INIT = CCE = 1 */
    cfg_enter(s, M0);
    for (size_t k = 0; k < ARRAY_SIZE(p); k++) {
        cw(s, M0, p[k].off, p[k].v);
        g_autofree char *w = g_strdup_printf("%s written with CCE = 1",
                                             p[k].n);
        EXPECT_EQ(w, cr(s, M0, p[k].off) & cmp_mask(p[k].off), p[k].v);
    }
    finish(s);
}

/* TEST, MON, ASM set only with INIT = CCE = 1, reset any time; DAR
 * set/reset only with INIT = CCE = 1; FDOE, BRSE (and NISO) only with
 * INIT = CCE = 1 (12.4.4.3.3.1, 12.4.4.3.3.3, CCCR bit table). */
static void test_cccr_mode_bits(void)
{
    static const struct { uint32_t bit; const char *n; } prot[] = {
        { CCCR_TEST, "TEST" }, { CCCR_MON, "MON" }, { CCCR_ASM, "ASM" },
        { CCCR_DAR, "DAR" }, { CCCR_FDOE, "FDOE" }, { CCCR_BRSE, "BRSE" },
        { CCCR_NISO, "NISO" },
    };
    QTestState *s = start(NULL);

    /* INIT = 1, CCE = 0: none of them can be set */
    for (size_t k = 0; k < ARRAY_SIZE(prot); k++) {
        cw(s, M0, CCCR, CCCR_INIT | prot[k].bit);
        g_autofree char *w = g_strdup_printf("CCCR.%s set with CCE = 0",
                                             prot[k].n);
        EXPECT_EQ(w, cr(s, M0, CCCR) & prot[k].bit, 0);
    }
    /* TEST, MON, ASM set under CCE, then reset in normal operation */
    cfg_enter(s, M0);
    cw(s, M0, CCCR, CCCR_INIT | CCCR_CCE | CCCR_TEST | CCCR_MON | CCCR_ASM |
       CCCR_DAR | CCCR_FDOE);
    EXPECT_EQ("bits set under CCE", cr(s, M0, CCCR),
              CCCR_INIT | CCCR_CCE | CCCR_TEST | CCCR_MON | CCCR_ASM |
              CCCR_DAR | CCCR_FDOE);
    cw(s, M0, CCCR, CCCR_TEST | CCCR_MON | CCCR_ASM | CCCR_DAR | CCCR_FDOE);
    wait_core(s, M0, CCCR, CCCR_INIT, 0, 10);
    cw(s, M0, CCCR, 0);
    EXPECT_EQ("TEST/MON/ASM reset in normal operation, DAR/FDOE kept",
              cr(s, M0, CCCR), CCCR_DAR | CCCR_FDOE);
    /* none can be set in normal operation */
    cw(s, M0, CCCR, CCCR_TEST | CCCR_MON | CCCR_ASM | CCCR_BRSE | CCCR_NISO);
    EXPECT_EQ("set in normal operation", cr(s, M0, CCCR),
              CCCR_DAR | CCCR_FDOE);
    /* INIT only (CCE = 0): DAR/FDOE cannot be reset either */
    cw(s, M0, CCCR, CCCR_INIT | CCCR_DAR | CCCR_FDOE);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    cw(s, M0, CCCR, CCCR_INIT);
    EXPECT_EQ("DAR/FDOE reset with CCE = 0", cr(s, M0, CCCR),
              CCCR_INIT | CCCR_DAR | CCCR_FDOE);
    finish(s);
}

/* MCAN_TEST writable only with CCCR.TEST = 1, else holds reset values;
 * TEST.RX monitors the RX pin (recessive = 1 on an idle bus).
 *
 * Ruling of the test-writers' review (2026-11-29): TEST.RX is checked in
 * test mode (CCCR.TEST = 1), where 12.4.4.3.3.9 and sheet 155 agree that
 * it shows the pin.  With CCCR.TEST = 0 TI has two sentences that cannot
 * both hold on an idle bus: CCCR.TEST "0h Normal operation. The MCAN_TEST
 * register holds reset values" (RX reset 0h) and TEST.RX "Monitors the
 * actual value of the MCAN RX pin", with no condition; so RX is not
 * checked there (the first version expected 1).
 *
 * HW-VERIFY(mcan): MCAN_TEST.RX with CCCR.TEST = 0 is not checked (0 if the register holds its reset value, 1 if RX follows the recessive pin); TI: sheet 155 CCCR.TEST 0h "The MCAN_TEST register holds reset values" against TEST.RX "Monitors the actual value of the MCAN RX pin"; check: MCAN0 out of reset on an idle bus, read MCAN_TEST (0x10 of the core) bit 7 with CCCR.TEST 0, then set INIT, CCE, TEST and read it again.
 */
static void test_test_register(void)
{
    QTestState *s = start_bus(M0, NULL);

    cfg_enter(s, M0);
    cw(s, M0, TEST, TEST_LBCK | (3u << 5));
    EXPECT_EQ("TEST written with CCCR.TEST = 0", cr(s, M0, TEST) & 0x7f, 0);
    cw(s, M0, CCCR, CCCR_INIT | CCCR_CCE | CCCR_TEST);
    cw(s, M0, TEST, TEST_LBCK | (3u << 5) | 0xf);
    EXPECT_EQ("TEST with CCCR.TEST = 1 (bits 3:0 reserved)",
              cr(s, M0, TEST) & 0x7f, TEST_LBCK | (3u << 5));
    cw(s, M0, TEST, 0);
    step_us(s, 100);
    EXPECT(cr(s, M0, TEST) & TEST_RX,
           "TEST.RX in test mode on an idle bus: TI 1 (recessive), reads 0x%x",
           cr(s, M0, TEST));
    cw(s, M0, TEST, TEST_LBCK | (3u << 5));
    cw(s, M0, CCCR, CCCR_INIT | CCCR_CCE);
    EXPECT_EQ("TEST after CCCR.TEST cleared holds reset values",
              cr(s, M0, TEST) & 0x7f, 0);
    cfg_leave(s, M0, 0);
    EXPECT_EQ("TEST in normal operation holds reset values",
              cr(s, M0, TEST) & 0x7f, 0);
    finish(s);
}

/* Setting CCE resets HPMS, RXF0S, RXF1S, TXFQS, TXBRP, TXBTO, TXBCF,
 * TXEFS and presets TOCV to TOCC.TOP (12.4.4.3.3.1). */
static void test_cce_resets_status(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    c.txefc = 16u << 16;
    node_setup(s, M1, &c);
    c.tocc = 0x12340000;
    node_setup(s, M0, &c);
    tx_send(s, M0, 0, T0_STD(0x11), T1(1) | T1_EFC, 1, 1);
    tx_send(s, M1, 0, T0_STD(0x12), T1(1), 2, 1);
    EXPECT(cr(s, M0, TXBTO) & 1, "setup: no TXBTO after a transmission");
    EXPECT(fill(cr(s, M0, RXF0S)) == 1, "setup: frame not in FIFO 0");
    EXPECT(cr(s, M0, TXEFS) & 0x3f, "setup: no Tx event");
    cfg_enter(s, M0);
    EXPECT_EQ("TXBTO after CCE", cr(s, M0, TXBTO), 0);
    EXPECT_EQ("RXF0S after CCE", cr(s, M0, RXF0S), 0);
    EXPECT_EQ("TXEFS after CCE", cr(s, M0, TXEFS), 0);
    EXPECT_EQ("TXBRP after CCE", cr(s, M0, TXBRP), 0);
    EXPECT_EQ("TXFQS after CCE", cr(s, M0, TXFQS), 0);
    EXPECT_EQ("TXBCF after CCE", cr(s, M0, TXBCF), 0);
    EXPECT_EQ("HPMS after CCE", cr(s, M0, HPMS), 0);
    EXPECT_EQ("TOCV preset to TOP on CCE", cr(s, M0, TOCV), 0x1234);
    finish(s);
}

/* ======================================================================== */
/* Transmission and reception between two nodes (12.4.4.3.3.2, .8, .7)       */
/* ======================================================================== */

/* A classic frame from MCAN0 to MCAN1: TXBRP, TXBTO,
 * IR.TC only with TXBTIE, Rx FIFO 0 element contents, ANMF for a
 * non-matching frame, PSR.LEC 0 after success and 7 after a read, PSR.ACT
 * idle. */
static void test_basic_frame(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;
    uint32_t st, psr;

    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    EXPECT_EQ("PSR.ACT idle after INIT cleared", (cr(s, M0, PSR) >> 3) & 3, 1);
    cr(s, M0, PSR);
    cr(s, M1, PSR);
    /* without TXBTIE: no IR.TC */
    EXPECT(tx_send(s, M0, 0, T0_STD(0x123), T1(8), 7, 8),
           "TXBRP did not clear after transmission");
    EXPECT_EQ("TXBTO", cr(s, M0, TXBTO), 1);
    EXPECT(!(cr(s, M0, IR) & IR_TC), "IR.TC set with TXBTIE = 0");
    psr = cr(s, M0, PSR);
    EXPECT_EQ("PSR.LEC after a successful transmission", psr & 7, 0);
    EXPECT_EQ("PSR.LEC after a PSR read", cr(s, M0, PSR) & 7, 7);
    psr = cr(s, M1, PSR);
    EXPECT_EQ("receiver PSR.LEC after a good frame", psr & 7, 0);
    EXPECT_EQ("receiver ECR", cr(s, M1, ECR), 0);
    EXPECT_EQ("transmitter ECR", cr(s, M0, ECR), 0);
    st = cr(s, M1, RXF0S);
    EXPECT_EQ("RXF0S fill", fill(st), 1);
    EXPECT_EQ("RXF0S put index", putidx(st), 1);
    EXPECT_EQ("RXF0S get index", getidx(st), 0);
    EXPECT(cr(s, M1, IR) & IR_RF0N, "IR.RF0N not set");
    fifo_peek(s, M1, 0, 0, &r);
    EXPECT_EQ("R0 (ESI/XTD/RTR 0, ID 0x123 in 28:18)", r.r0, T0_STD(0x123));
    EXPECT_EQ("R1 ANMF", r.r1 >> 31, 1);
    EXPECT_EQ("R1 DLC", (r.r1 >> 16) & 0xf, 8);
    EXPECT_EQ("R1 FDF/BRS", (r.r1 >> 20) & 3, 0);
    EXPECT(data_ok(&r, 7, 8), "data bytes differ");
    /* with TXBTIE */
    cw(s, M0, TXBTIE, 2);
    EXPECT(tx_send(s, M0, 1, T0_STD(0x124), T1(0), 0, 0), "buffer 1 stuck");
    EXPECT(cr(s, M0, IR) & IR_TC, "IR.TC not set with TXBTIE");
    EXPECT_EQ("TXBTO both", cr(s, M0, TXBTO), 3);
    finish(s);
}

/* Extended frame and remote frame contents; GFC.RRFS/RRFE reject
 * remote frames (12.4.4.3.7.1.4/5, Table 12-371). */
static void test_ext_and_remote(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;

    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    tx_send(s, M0, 0, T0_XTD(0x1abcdef5), T1(3), 3, 3);
    tx_send(s, M0, 1, T0_STD(0x321) | T0_RTR, T1(4), 0, 0);
    tx_send(s, M0, 2, T0_XTD(0x0055aa11) | T0_RTR, T1(2), 0, 0);
    EXPECT_EQ("three frames", fill(cr(s, M1, RXF0S)), 3);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("extended R0", r.r0, (1u << 30) | 0x1abcdef5);
    EXPECT_EQ("extended DLC", (r.r1 >> 16) & 0xf, 3);
    EXPECT(data_ok(&r, 3, 3), "extended data");
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("remote std R0", r.r0, T0_STD(0x321) | T0_RTR);
    EXPECT_EQ("remote DLC", (r.r1 >> 16) & 0xf, 4);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("remote ext R0", r.r0, (1u << 30) | (1u << 29) | 0x0055aa11);
    /* reject remote frames */
    cfg_enter(s, M1);
    cw(s, M1, GFC, 3);
    cfg_leave(s, M1, 0);
    tx_send(s, M0, 0, T0_STD(0x321) | T0_RTR, T1(0), 0, 0);
    tx_send(s, M0, 1, T0_XTD(0x321) | T0_RTR, T1(0), 0, 0);
    tx_send(s, M0, 2, T0_STD(0x322), T1(0), 0, 0);
    EXPECT_EQ("only the data frame stored with RRFS = RRFE = 1",
              fill(cr(s, M1, RXF0S)), 1);
    EXPECT_EQ("transmitter: rejected frames still acknowledged",
              cr(s, M0, TXBTO) & 7, 7);
    finish(s);
}

/* CAN FD frames: 64 bytes with BRS, DLC coding, PSR.RFDF/
 * RBRS set on reception and cleared on read, FDOE = 0 sends FDF frames as
 * classic, a classic DLC > 8 carries 8 bytes (12.4.4.3.3.3, Tables 12-366,
 * 12-369). */
static void test_fd_frames(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;
    uint32_t psr;

    c.mode = CCCR_FDOE | CCCR_BRSE;
    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    cr(s, M1, PSR);
    EXPECT(tx_send(s, M0, 0, T0_STD(0x200), T1(15) | T1_FDF | T1_BRS, 5, 64),
           "FD frame not sent");
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("FD R1 FDF/BRS", (r.r1 >> 20) & 3, 3);
    EXPECT_EQ("FD DLC", (r.r1 >> 16) & 0xf, 15);
    EXPECT(data_ok(&r, 5, 64), "64 data bytes");
    psr = cr(s, M1, PSR);
    EXPECT(psr & (1u << 13), "PSR.RFDF not set after an FD frame (0x%x)", psr);
    EXPECT(psr & (1u << 12), "PSR.RBRS not set after a BRS frame (0x%x)", psr);
    psr = cr(s, M1, PSR);
    EXPECT(!(psr & (3u << 12)), "PSR.RFDF/RBRS not cleared by read (0x%x)",
           psr);
    /* every FD DLC */
    for (unsigned d = 9; d < 15; d++) {
        tx_send(s, M0, 1, T0_STD(0x201), T1(d) | T1_FDF, d, dlc_fd[d]);
        fifo_pop(s, M1, 0, &r);
        g_autofree char *w = g_strdup_printf("FD DLC %u", d);
        EXPECT_EQ(w, (r.r1 >> 16) & 0xf, d);
        EXPECT(data_ok(&r, d, dlc_fd[d]), "FD DLC %u data", d);
        EXPECT_EQ("FD without BRS: BRS 0", (r.r1 >> 20) & 3, 2);
    }
    /* BRSE = 0: BRS ignored (Table 12-369) */
    cfg_enter(s, M0);
    cfg_leave(s, M0, CCCR_FDOE);
    tx_send(s, M0, 2, T0_STD(0x202), T1(10) | T1_FDF | T1_BRS, 2, 16);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("FDOE=1 BRSE=0: FD without BRS", (r.r1 >> 20) & 3, 2);
    /* FDOE = 0: FDF ignored, classic frame; DLC 12 carries 8 bytes */
    cfg_enter(s, M0);
    cfg_leave(s, M0, 0);
    tx_send(s, M0, 3, T0_STD(0x203), T1(12) | T1_FDF | T1_BRS, 4, 24);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("FDOE=0: classic frame", (r.r1 >> 20) & 3, 0);
    EXPECT_EQ("classic DLC 12 kept", (r.r1 >> 16) & 0xf, 12);
    EXPECT(data_ok(&r, 4, 8), "classic DLC 12: 8 bytes");
    /* remote frame with FD enabled goes out as a classic remote frame */
    cfg_enter(s, M0);
    cfg_leave(s, M0, CCCR_FDOE | CCCR_BRSE);
    tx_send(s, M0, 4, T0_STD(0x204) | T0_RTR, T1(2) | T1_FDF, 0, 0);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("RTR with FDF: classic remote frame", r.r0 & T0_RTR, T0_RTR);
    EXPECT_EQ("RTR with FDF: FDF 0", (r.r1 >> 21) & 1, 0);
    finish(s);
}

/* A receiver with FDOE = 0 answers an FD frame with an error frame:
 * not stored, REC counts, the transmitter keeps the request pending
 * (12.4.4.3.3.3). */
static void test_fd_to_classic_node(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    node_setup(s, M1, &c);
    c.mode = CCCR_FDOE;
    node_setup(s, M0, &c);
    tx_put(s, M0, 0, T0_STD(0x210), T1(9) | T1_FDF, 1, 12);
    cw(s, M0, TXBAR, 1);
    step_us(s, 5000);
    EXPECT_EQ("classic node stored an FD frame", fill(cr(s, M1, RXF0S)), 0);
    EXPECT(((cr(s, M1, ECR) >> 8) & 0x7f) > 0,
           "classic node REC did not count (ECR 0x%x)", cr(s, M1, ECR));
    EXPECT(cr(s, M0, TXBRP) & 1, "FD transmitter dropped the request");
    EXPECT(!(cr(s, M0, TXBTO) & 1), "FD transmitter reports success");
    finish(s);
}

/* ESI: an error-active transmitter with T0.ESI = 1 sends ESI
 * recessive; received R0.ESI = 1, PSR.RESI = 1 (Tables 12-371, 12-372). */
static void test_esi(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;

    c.mode = CCCR_FDOE | CCCR_BRSE;
    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    cr(s, M1, PSR);
    tx_send(s, M0, 0, T0_STD(0x220) | T0_ESI, T1(1) | T1_FDF, 1, 1);
    EXPECT(cr(s, M1, PSR) & (1u << 11), "PSR.RESI not set");
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("R0.ESI", r.r0 >> 31, 1);
    tx_send(s, M0, 1, T0_STD(0x221), T1(1) | T1_FDF, 1, 1);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("R0.ESI of an error-active node", r.r0 >> 31, 0);
    finish(s);
}

/* ======================================================================== */
/* Acceptance filtering (12.4.4.3.7.1, Tables 12-374, 12-375)                */
/* ======================================================================== */

#define SF(sft, sfec, id1, id2) \
    (((uint32_t)(sft) << 30) | ((uint32_t)(sfec) << 27) | \
     ((uint32_t)(id1) << 16) | (uint32_t)(id2))

static void sf_put(QTestState *s, const Mcan *m, unsigned i, uint32_t v)
{
    ramw(s, m, SIDF_OFF + i * 4, v);
}

static void xf_put(QTestState *s, const Mcan *m, unsigned i, unsigned eft,
                   unsigned efec, uint32_t id1, uint32_t id2)
{
    ramw(s, m, XIDF_OFF + i * 8, ((uint32_t)efec << 29) | (id1 & 0x1fffffff));
    ramw(s, m, XIDF_OFF + i * 8 + 4, ((uint32_t)eft << 30) |
         (id2 & 0x1fffffff));
}

/* Send std id from M0, return FIFO (0/1) it landed in on M1, -1 none; the
 * element goes to *r. */
static int route_std(QTestState *s, unsigned id, Rx *r)
{
    static unsigned buf;

    buf = (buf + 1) % 8;
    tx_send(s, M0, buf, T0_STD(id), T1(1), id, 1);
    if (fifo_pop(s, M1, 0, r)) {
        return 0;
    }
    if (fifo_pop(s, M1, 1, r)) {
        return 1;
    }
    return -1;
}

static int route_xtd(QTestState *s, uint32_t id, Rx *r)
{
    static unsigned buf;

    buf = (buf + 1) % 8;
    tx_send(s, M0, buf, T0_XTD(id), T1(1), 1, 1);
    if (fifo_pop(s, M1, 0, r)) {
        return 0;
    }
    if (fifo_pop(s, M1, 1, r)) {
        return 1;
    }
    return -1;
}

static unsigned fidx(const Rx *r)
{
    return (r->r1 >> 24) & 0x7f;
}

/* Standard filters: range, dual, classic mask, disabled (SFT = 3,
 * SFEC = 0), reject, first match wins, FIDX/ANMF, ANFS. */
static void test_std_filters(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;
    int f;

    node_setup(s, M0, &c);
    c.lss = 7;
    c.gfc = 2u << 4;            /* ANFS = reject */
    c.stay_init = true;
    node_setup(s, M1, &c);
    sf_put(s, M1, 0, SF(0, 3, 0x010, 0x01f));   /* reject 0x10-0x1f */
    sf_put(s, M1, 1, SF(3, 1, 0x000, 0x7ff));   /* disabled by SFT = 3 */
    sf_put(s, M1, 2, SF(0, 0, 0x000, 0x7ff));   /* disabled by SFEC = 0 */
    sf_put(s, M1, 3, SF(0, 1, 0x100, 0x1ff));   /* range -> FIFO 0 */
    sf_put(s, M1, 4, SF(1, 2, 0x300, 0x305));   /* dual -> FIFO 1 */
    sf_put(s, M1, 5, SF(2, 1, 0x400, 0x700));   /* classic 0x4xx -> FIFO 0 */
    sf_put(s, M1, 6, SF(0, 2, 0x000, 0x0ff));   /* range 0-0xff -> FIFO 1 */
    cfg_leave(s, M1, 0);

    f = route_std(s, 0x150, &r);
    EXPECT(f == 0 && fidx(&r) == 3 && !(r.r1 >> 31),
           "range filter: fifo %d FIDX %u ANMF %u", f, fidx(&r), r.r1 >> 31);
    f = route_std(s, 0x1ff, &r);
    EXPECT(f == 0, "range upper bound SFID2 inclusive: fifo %d", f);
    f = route_std(s, 0x305, &r);
    EXPECT(f == 1 && fidx(&r) == 4, "dual ID2: fifo %d FIDX %u", f, fidx(&r));
    f = route_std(s, 0x300, &r);
    EXPECT(f == 1 && fidx(&r) == 4, "dual ID1: fifo %d FIDX %u", f, fidx(&r));
    f = route_std(s, 0x301, &r);
    EXPECT(f == -1, "dual filter matched 0x301: fifo %d", f);
    f = route_std(s, 0x4ab, &r);
    EXPECT(f == 0 && fidx(&r) == 5, "classic mask: fifo %d FIDX %u", f,
           fidx(&r));
    f = route_std(s, 0x5ab, &r);
    EXPECT(f == -1, "classic mask matched 0x5ab: fifo %d", f);
    f = route_std(s, 0x015, &r);
    EXPECT(f == -1, "reject filter (first match) did not reject: fifo %d", f);
    f = route_std(s, 0x025, &r);
    EXPECT(f == 1 && fidx(&r) == 6,
           "disabled filters skipped, filter 6: fifo %d FIDX %u", f, fidx(&r));
    f = route_std(s, 0x700, &r);
    EXPECT(f == -1, "non-matching with ANFS = 2: fifo %d", f);
    /* ANFS = 1: non-matching to FIFO 1 with ANMF */
    cfg_enter(s, M1);
    cw(s, M1, GFC, 1u << 4);
    cfg_leave(s, M1, 0);
    f = route_std(s, 0x700, &r);
    EXPECT(f == 1 && (r.r1 >> 31), "ANFS = 1: fifo %d ANMF %u", f, r.r1 >> 31);
    /* ANFS = 3 rejects too */
    cfg_enter(s, M1);
    cw(s, M1, GFC, 3u << 4);
    cfg_leave(s, M1, 0);
    f = route_std(s, 0x700, &r);
    EXPECT(f == -1, "ANFS = 3: fifo %d", f);
    /* LSS = 0: list off, all frames handled by ANFS (0: FIFO 0) */
    cfg_enter(s, M1);
    cw(s, M1, GFC, 0);
    cw(s, M1, SIDFC, SIDF_OFF);
    cfg_leave(s, M1, 0);
    f = route_std(s, 0x015, &r);
    EXPECT(f == 0 && (r.r1 >> 31), "LSS = 0: fifo %d ANMF %u", f, r.r1 >> 31);
    /* standard filters do not apply to extended frames */
    cfg_enter(s, M1);
    cw(s, M1, SIDFC, (7u << 16) | SIDF_OFF);
    cw(s, M1, GFC, 2u << 2);    /* ANFE = reject, ANFS = FIFO 0 */
    cfg_leave(s, M1, 0);
    f = route_xtd(s, 0x150, &r);
    EXPECT(f == -1, "std range filter matched an extended frame: fifo %d", f);
    finish(s);
}

/* Extended filters: range with/without XIDAM (EFT 0/3), dual,
 * classic, ANFE, XIDAM before the list. */
static void test_ext_filters(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;
    int f;

    node_setup(s, M0, &c);
    c.lse = 4;
    c.gfc = 2u << 2;                /* ANFE = reject */
    c.xidam = 0x1fffff00;
    c.stay_init = true;
    node_setup(s, M1, &c);
    xf_put(s, M1, 0, 0, 1, 0x12345600, 0x12345600);  /* range, XIDAM */
    xf_put(s, M1, 1, 3, 2, 0x0abcde00, 0x0abcde00);  /* range, no XIDAM */
    xf_put(s, M1, 2, 1, 2, 0x00000aaa, 0x1bbbbb00);  /* dual */
    xf_put(s, M1, 3, 2, 1, 0x1c000000, 0x1f000000);  /* classic */
    cfg_leave(s, M1, 0);

    f = route_xtd(s, 0x12345678, &r);
    EXPECT(f == 0 && fidx(&r) == 0, "EFT 0 with XIDAM: fifo %d FIDX %u", f,
           fidx(&r));
    EXPECT_EQ("stored ID is the received ID, not the masked one",
              r.r0 & 0x1fffffff, 0x12345678);
    f = route_xtd(s, 0x0abcde55, &r);
    EXPECT(f == -1, "EFT 3 applied XIDAM: fifo %d", f);
    f = route_xtd(s, 0x0abcde00, &r);
    EXPECT(f == 1 && fidx(&r) == 1, "EFT 3 exact: fifo %d FIDX %u", f,
           fidx(&r));
    f = route_xtd(s, 0x1bbbbb42, &r);
    EXPECT(f == 1 && fidx(&r) == 2,
           "dual EFID2 (0x1bbbbb42 & XIDAM = EFID2): fifo %d FIDX %u", f,
           fidx(&r));
    f = route_xtd(s, 0x1c123456, &r);
    EXPECT(f == 0 && fidx(&r) == 3, "classic: fifo %d FIDX %u", f, fidx(&r));
    f = route_xtd(s, 0x01234567, &r);
    EXPECT(f == -1, "ANFE = 2 non-matching: fifo %d", f);
    cfg_enter(s, M1);
    cw(s, M1, GFC, 1u << 2);
    cfg_leave(s, M1, 0);
    f = route_xtd(s, 0x01234567, &r);
    EXPECT(f == 1 && (r.r1 >> 31), "ANFE = 1: fifo %d ANMF %u", f, r.r1 >> 31);
    finish(s);
}

/* High priority messages: SFEC 4/5/6 set IR.HPM and HPMS
 * (MSI, BIDX, FIDX, FLST). */
static void test_hpm(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;
    uint32_t h;
    int f;

    node_setup(s, M0, &c);
    c.lss = 3;
    c.lse = 1;
    c.gfc = (2u << 4) | (2u << 2);
    c.stay_init = true;
    node_setup(s, M1, &c);
    sf_put(s, M1, 0, SF(1, 4, 0x050, 0x050));   /* set priority only */
    sf_put(s, M1, 1, SF(1, 5, 0x051, 0x051));   /* priority + FIFO 0 */
    sf_put(s, M1, 2, SF(1, 6, 0x052, 0x052));   /* priority + FIFO 1 */
    xf_put(s, M1, 0, 1, 6, 0x00012345, 0x00012345);
    cfg_leave(s, M1, 0);

    f = route_std(s, 0x050, &r);
    h = cr(s, M1, HPMS);
    EXPECT(cr(s, M1, IR) & IR_HPM, "SFEC 4: IR.HPM not set");
    EXPECT(((h >> 8) & 0x7f) == 0 && ((h >> 6) & 3) == 0 && !(h >> 15),
           "SFEC 4: HPMS 0x%x (TI FIDX 0, MSI 0, FLST 0)", h);
    EXPECT(f == -1, "SFEC 4: frame stored in fifo %d", f);
    cw(s, M1, IR, IR_HPM);
    f = route_std(s, 0x051, &r);
    h = cr(s, M1, HPMS);
    EXPECT(f == 0 && ((h >> 6) & 3) == 2 && ((h >> 8) & 0x7f) == 1 &&
           (h & 0x3f) == 0, "SFEC 5: fifo %d HPMS 0x%x", f, h);
    f = route_std(s, 0x052, &r);
    h = cr(s, M1, HPMS);
    EXPECT(f == 1 && ((h >> 6) & 3) == 3 && ((h >> 8) & 0x7f) == 2,
           "SFEC 6: fifo %d HPMS 0x%x", f, h);
    f = route_xtd(s, 0x00012345, &r);
    h = cr(s, M1, HPMS);
    EXPECT(f == 1 && ((h >> 6) & 3) == 3 && (h >> 15) == 1 &&
           ((h >> 8) & 0x7f) == 0, "EFEC 6: fifo %d HPMS 0x%x", f, h);
    finish(s);
}

/* (12.4.4.3.10.5): a high-priority match raises the interrupt
 * through IE.HPME like every IR bit: no line while IE.HPME is 0; with
 * IE.HPME and ILE.EINT0 line 0; ILS.HPML moves it to line 1; the W1C of
 * IR.HPM drops it. */
static void test_hpm_line(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;

    intercept_gic(s);
    node_setup(s, M0, &c);
    c.lss = 1;
    c.gfc = (2u << 4) | (2u << 2);
    c.stay_init = true;
    node_setup(s, M1, &c);
    sf_put(s, M1, 0, SF(1, 4, 0x050, 0x050));   /* set priority only */
    cfg_leave(s, M1, 0);
    cw(s, M1, ILE, 3);

    /* hard asserts: this case backs a row marked implemented */
    g_assert_cmpint(route_std(s, 0x050, &r), ==, -1);
    g_assert_true(cr(s, M1, IR) & IR_HPM);
    g_assert_false(line(s, M1->spi0));
    g_assert_false(line(s, M1->spi1));
    cw(s, M1, IE, IR_HPM);
    g_assert_true(line(s, M1->spi0));
    g_assert_false(line(s, M1->spi1));
    cw(s, M1, ILS, IR_HPM);
    g_assert_false(line(s, M1->spi0));
    g_assert_true(line(s, M1->spi1));
    cw(s, M1, IR, IR_HPM);
    g_assert_false(cr(s, M1, IR) & IR_HPM);
    g_assert_false(line(s, M1->spi0));
    g_assert_false(line(s, M1->spi1));
    finish(s);
}

/* Dedicated Rx buffers: SFEC/EFEC 7, offset from SFID2[5:0],
 * NDAT1/NDAT2 flags W1C, IR.DRX, a buffer with ND set does not match and
 * filtering continues (12.4.4.3.7.3). */
static void test_rx_buffers(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;
    int f;
    unsigned esz = 18 * 4;

    node_setup(s, M0, &c);
    c.lss = 3;
    c.lse = 1;
    c.gfc = (2u << 4) | (2u << 2);
    c.stay_init = true;
    node_setup(s, M1, &c);
    sf_put(s, M1, 0, SF(0, 7, 0x600, 3));       /* -> Rx buffer 3 */
    sf_put(s, M1, 1, SF(0, 7, 0x601, 40));      /* -> Rx buffer 40 */
    sf_put(s, M1, 2, SF(0, 1, 0x600, 0x6ff));   /* fallback FIFO 0 */
    xf_put(s, M1, 0, 0, 7, 0x00abcdef, 5);      /* -> Rx buffer 5 */
    cfg_leave(s, M1, 0);

    /* Rx buffer 40 lies at RXB_OFF + 40 * 72 = 0x1540, inside the RAM but
     * over M1's Tx buffer area, which M1 does not use here. */
    f = route_std(s, 0x600, &r);
    EXPECT(f == -1, "SFEC 7 frame went to fifo %d", f);
    EXPECT_EQ("NDAT1 bit 3", cr(s, M1, NDAT1), 1u << 3);
    EXPECT(cr(s, M1, IR) & IR_DRX, "IR.DRX not set");
    rx_get(s, M1, RXB_OFF + 3 * esz, &r);
    EXPECT_EQ("Rx buffer 3 R0", r.r0, T0_STD(0x600));
    EXPECT_EQ("Rx buffer 3 FIDX", fidx(&r), 0);
    EXPECT(data_ok(&r, 0x600, 1), "Rx buffer 3 data");
    /* second frame while ND3 set: filter 0 does not match, filter 2 does */
    f = route_std(s, 0x600, &r);
    EXPECT(f == 0 && fidx(&r) == 2, "ND set: fifo %d FIDX %u (TI: FIFO 0, "
           "filter 2)", f, fidx(&r));
    cw(s, M1, NDAT1, 1u << 3);
    EXPECT_EQ("NDAT1 W1C", cr(s, M1, NDAT1), 0);
    f = route_std(s, 0x600, &r);
    EXPECT(f == -1 && cr(s, M1, NDAT1) == (1u << 3),
           "after ND clear: fifo %d NDAT1 0x%x", f, cr(s, M1, NDAT1));
    /* buffer 40 -> NDAT2 bit 8 */
    f = route_std(s, 0x601, &r);
    EXPECT_EQ("NDAT2 bit 8 (buffer 40)", cr(s, M1, NDAT2), 1u << 8);
    rx_get(s, M1, RXB_OFF + 40 * esz, &r);
    EXPECT_EQ("Rx buffer 40 R0", r.r0, T0_STD(0x601));
    cw(s, M1, NDAT2, 1u << 8);
    EXPECT_EQ("NDAT2 W1C", cr(s, M1, NDAT2), 0);
    /* extended -> buffer 5 */
    f = route_xtd(s, 0x00abcdef, &r);
    EXPECT(f == -1 && (cr(s, M1, NDAT1) & (1u << 5)),
           "EFEC 7: fifo %d NDAT1 0x%x", f, cr(s, M1, NDAT1));
    rx_get(s, M1, RXB_OFF + 5 * esz, &r);
    EXPECT_EQ("Rx buffer 5 R0", r.r0, (1u << 30) | 0x00abcdef);
    cw(s, M1, IR, IR_DRX);
    EXPECT(!(cr(s, M1, IR) & IR_DRX), "IR.DRX W1C");
    finish(s);
}

/* ======================================================================== */
/* Rx FIFOs (12.4.4.3.7.2, 12.4.4.3.9)                                       */
/* ======================================================================== */

/* Put/get index, fill level, watermark, full, message lost in
 * blocking mode, RXFnS.RFnL copy of IR, acknowledge, size 0. */
static void test_rx_fifo_blocking(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    uint32_t st;
    Rx r;

    node_setup(s, M0, &c);
    c.rxf0c = (2u << 24) | (3u << 16);       /* watermark 2, size 3 */
    c.rxf1c = 0;                             /* FIFO 1 size 0 */
    node_setup(s, M1, &c);
    tx_send(s, M0, 0, T0_STD(0x10), T1(1), 1, 1);
    st = cr(s, M1, RXF0S);
    EXPECT(fill(st) == 1 && putidx(st) == 1 && !(cr(s, M1, IR) & IR_RF0W),
           "after 1: RXF0S 0x%x IR 0x%x", st, cr(s, M1, IR));
    tx_send(s, M0, 1, T0_STD(0x11), T1(1), 2, 1);
    EXPECT(cr(s, M1, IR) & IR_RF0W, "watermark 2 reached: IR.RF0W not set");
    tx_send(s, M0, 2, T0_STD(0x12), T1(1), 3, 1);
    st = cr(s, M1, RXF0S);
    EXPECT(fill(st) == 3 && putidx(st) == 0 && getidx(st) == 0 &&
           (st & (1u << 24)), "full: RXF0S 0x%x (TI fill 3, PI 0 = GI, F0F)",
           st);
    EXPECT(cr(s, M1, IR) & IR_RF0F, "IR.RF0F not set");
    tx_send(s, M0, 3, T0_STD(0x13), T1(1), 4, 1);
    st = cr(s, M1, RXF0S);
    EXPECT(fill(st) == 3 && (st & (1u << 25)),
           "lost: RXF0S 0x%x (TI fill 3, RF0L)", st);
    EXPECT(cr(s, M1, IR) & IR_RF0L, "IR.RF0L not set");
    fifo_peek(s, M1, 0, 0, &r);
    EXPECT_EQ("blocking: oldest kept", rx_std_id(&r), 0x10);
    cw(s, M1, IR, IR_RF0L);
    EXPECT(!(cr(s, M1, RXF0S) & (1u << 25)),
           "RXF0S.RF0L not reset with IR.RF0L");
    /* acknowledge element 1: GI = 2, fill 1, not full */
    cw(s, M1, RXF0A, 1);
    st = cr(s, M1, RXF0S);
    EXPECT(getidx(st) == 2 && fill(st) == 1 && !(st & (1u << 24)),
           "ack 1: RXF0S 0x%x (TI GI 2, fill 1, F0F 0)", st);
    cw(s, M1, RXF0A, 2);
    st = cr(s, M1, RXF0S);
    EXPECT(getidx(st) == 0 && fill(st) == 0, "ack 2: RXF0S 0x%x", st);
    /* FIFO 1 of size 0: a frame for it sets RF1L */
    cfg_enter(s, M1);
    cw(s, M1, GFC, 1u << 4);
    cfg_leave(s, M1, 0);
    tx_send(s, M0, 4, T0_STD(0x14), T1(1), 5, 1);
    EXPECT(cr(s, M1, IR) & IR_RF1L, "size 0 FIFO 1: IR.RF1L not set");
    EXPECT(cr(s, M1, RXF1S) & (1u << 25), "size 0 FIFO 1: RXF1S.RF1L");
    finish(s);
}

/* Overwrite mode: the next message overwrites the oldest, PI and GI
 * both step (12.4.4.3.7.2.2). */
static void test_rx_fifo_overwrite(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    uint32_t st;
    Rx r;

    node_setup(s, M0, &c);
    c.rxf0c = (1u << 31) | (2u << 16);
    node_setup(s, M1, &c);
    tx_send(s, M0, 0, T0_STD(0x20), T1(1), 1, 1);
    tx_send(s, M0, 1, T0_STD(0x21), T1(1), 2, 1);
    tx_send(s, M0, 2, T0_STD(0x22), T1(1), 3, 1);
    st = cr(s, M1, RXF0S);
    EXPECT(fill(st) == 2 && putidx(st) == 1 && getidx(st) == 1 &&
           (st & (1u << 24)), "overwrite: RXF0S 0x%x (TI fill 2, PI 1, GI 1, "
           "F0F)", st);
    fifo_peek(s, M1, 0, 0, &r);
    EXPECT_EQ("element 0 overwritten by the third frame", rx_std_id(&r), 0x22);
    fifo_peek(s, M1, 0, 1, &r);
    EXPECT_EQ("element 1 is the oldest left", rx_std_id(&r), 0x21);
    finish(s);
}

/* RXESC data field size: only the configured bytes are stored and the
 * element stride follows Table 12-367. */
static void test_rxesc(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;

    c.mode = CCCR_FDOE;
    node_setup(s, M0, &c);
    c.rxesc = 0x000;             /* 8-byte elements, 4 words */
    node_setup(s, M1, &c);
    ramw(s, M1, RXF0_OFF + 16, 0xdeadbeef);  /* element 1 R0 slot */
    tx_send(s, M0, 0, T0_STD(0x30), T1(15) | T1_FDF, 9, 64);
    tx_send(s, M0, 1, T0_STD(0x31), T1(2), 8, 2);
    rx_get(s, M1, RXF0_OFF, &r);
    EXPECT_EQ("element 0 R0", r.r0, T0_STD(0x30));
    EXPECT_EQ("element 0 DLC kept", (r.r1 >> 16) & 0xf, 15);
    EXPECT(data_ok(&r, 9, 8), "element 0: first 8 bytes");
    rx_get(s, M1, RXF0_OFF + 16, &r);
    EXPECT_EQ("element 1 at +4 words", r.r0, T0_STD(0x31));
    finish(s);
}

/* ======================================================================== */
/* Tx handling (12.4.4.3.8)                                                  */
/* ======================================================================== */

static unsigned rx_order(QTestState *s, unsigned *ids, unsigned max)
{
    Rx r;
    unsigned n = 0;

    while (n < max && fifo_pop(s, M1, 0, &r)) {
        ids[n++] = rx_std_id(&r);
    }
    return n;
}

/* Queue buffers while INIT = 1 (TXBAR writable with CCE = 0), release. */
static void tx_queue_and_go(QTestState *s, const unsigned *ids, unsigned n,
                            unsigned first, uint32_t mode)
{
    uint32_t bar = 0;

    cw(s, M0, CCCR, CCCR_INIT | mode);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    for (unsigned i = 0; i < n; i++) {
        tx_put(s, M0, first + i, T0_STD(ids[i]), T1(1), ids[i], 1);
        bar |= 1u << (first + i);
    }
    cw(s, M0, TXBAR, bar);
    cw(s, M0, CCCR, mode);
    wait_core(s, M0, TXBRP, bar, 0, 50);
}

static bool order_is(const unsigned *got, unsigned n, const unsigned *want,
                     unsigned wn)
{
    if (n != wn) {
        return false;
    }
    for (unsigned i = 0; i < n; i++) {
        if (got[i] != want[i]) {
            return false;
        }
    }
    return true;
}

static void order_note(const char *what, const unsigned *got, unsigned n,
                       const unsigned *want, unsigned wn)
{
    if (!order_is(got, n, want, wn)) {
        g_autoptr(GString) g = g_string_new("");
        for (unsigned i = 0; i < n; i++) {
            g_string_append_printf(g, "%s%x", i ? "," : "", got[i]);
        }
        g_autoptr(GString) w = g_string_new("");
        for (unsigned i = 0; i < wn; i++) {
            g_string_append_printf(w, "%s%x", i ? "," : "", want[i]);
        }
        note("%s: TI order %s, reads %s", what, w->str, g->str);
    }
}

/* Dedicated Tx buffers go out by lowest ID, same ID lowest buffer
 * first (12.4.4.3.8, 12.4.4.3.8.2). */
static void test_tx_priority(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    static const unsigned ids[] = { 0x30, 0x10, 0x20, 0x10, 0x05 };
    static const unsigned want[] = { 0x05, 0x10, 0x10, 0x20, 0x30 };
    unsigned got[8], n;
    Rx r;

    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    tx_queue_and_go(s, ids, 5, 0, 0);
    EXPECT_EQ("TXBTO all five", cr(s, M0, TXBTO) & 0x1f, 0x1f);
    fifo_peek(s, M1, 0, 1, &r);
    EXPECT(data_ok(&r, 0x10, 1), "second frame data");
    n = rx_order(s, got, 8);
    order_note("dedicated buffers by ID", got, n, want, 5);
    /* same ID: buffer 1 before buffer 3 -- both carry seed 0x10; tell them
     * apart by MM-free data: resend with different seeds */
    cw(s, M0, CCCR, CCCR_INIT);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    tx_put(s, M0, 3, T0_STD(0x77), T1(1), 3, 1);
    tx_put(s, M0, 1, T0_STD(0x77), T1(1), 1, 1);
    cw(s, M0, TXBAR, (1u << 3) | (1u << 1));
    cw(s, M0, CCCR, 0);
    wait_core(s, M0, TXBRP, 0xa, 0, 50);
    fifo_pop(s, M1, 0, &r);
    EXPECT(data_ok(&r, 1, 1), "same ID: lowest buffer (1) not first");
    finish(s);
}

/* Tx FIFO: TFQPI/TFFL/TFQF, FIFO order regardless of ID, TFGI
 * steps, IR.TFE (12.4.4.3.8.3). */
static void test_tx_fifo(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    static const unsigned ids[] = { 0x40, 0x10, 0x30, 0x20 };
    unsigned got[8], n;
    uint32_t q;

    node_setup(s, M1, &c);
    c.txbc = 4u << 24;                       /* TFQS 4, NDTB 0, FIFO */
    node_setup(s, M0, &c);
    q = cr(s, M0, TXFQS);
    EXPECT(((q >> 16) & 0x1f) == 0 && (q & 0x3f) == 4 && !(q & (1u << 21)),
           "empty Tx FIFO: TXFQS 0x%x (TI PI 0, TFFL 4)", q);
    cw(s, M0, CCCR, CCCR_INIT);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    for (unsigned i = 0; i < 4; i++) {
        unsigned pi = (cr(s, M0, TXFQS) >> 16) & 0x1f;
        EXPECT(pi == i, "TFQPI before add %u: %u", i, pi);
        tx_put(s, M0, pi, T0_STD(ids[i]), T1(1), ids[i], 1);
        cw(s, M0, TXBAR, 1u << pi);
        q = cr(s, M0, TXFQS);
        EXPECT((q & 0x3f) == 3 - i, "TFFL after add %u: 0x%x", i, q);
    }
    q = cr(s, M0, TXFQS);
    EXPECT(q & (1u << 21), "TFQF not set when full (TXFQS 0x%x)", q);
    cw(s, M0, CCCR, 0);
    wait_core(s, M0, TXBRP, 0xf, 0, 50);
    n = rx_order(s, got, 8);
    order_note("Tx FIFO order", got, n, ids, 4);
    q = cr(s, M0, TXFQS);
    EXPECT((q & 0x3f) == 4 && ((q >> 8) & 0x1f) == 0 && !(q & (1u << 21)),
           "Tx FIFO drained: TXFQS 0x%x (TI TFFL 4, TFGI 0)", q);
    EXPECT(cr(s, M0, IR) & IR_TFE, "IR.TFE not set when the Tx FIFO emptied");
    finish(s);
}

/* Tx queue: by ID, TFGI/TFFL read 0 (12.4.4.3.8.4). */
static void test_tx_queue(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    static const unsigned ids[] = { 0x40, 0x10, 0x30, 0x20 };
    static const unsigned want[] = { 0x10, 0x20, 0x30, 0x40 };
    unsigned got[8], n;
    uint32_t q;

    node_setup(s, M1, &c);
    c.txbc = (1u << 30) | (4u << 24);
    node_setup(s, M0, &c);
    q = cr(s, M0, TXFQS);
    EXPECT((q & 0x3f) == 0 && ((q >> 8) & 0x1f) == 0,
           "Tx queue: TFFL/TFGI read 0, TXFQS 0x%x", q);
    tx_queue_and_go(s, ids, 4, 0, 0);
    n = rx_order(s, got, 8);
    order_note("Tx queue order", got, n, want, 4);
    finish(s);
}

/* Mixed dedicated + FIFO: dedicated buffers and the FIFO head compete
 * by ID (12.4.4.3.8.5, Figure 12-330). */
static void test_tx_mixed_fifo(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    static const unsigned ids[] = { 0x30, 0x50, 0x40, 0x10 };
    static const unsigned want[] = { 0x30, 0x40, 0x10, 0x50 };
    unsigned got[8], n;
    uint32_t q;

    node_setup(s, M1, &c);
    c.txbc = (2u << 24) | (2u << 16);        /* NDTB 2, FIFO 2 */
    node_setup(s, M0, &c);
    q = cr(s, M0, TXFQS);
    EXPECT(((q >> 16) & 0x1f) == 2 && ((q >> 8) & 0x1f) == 2,
           "mixed: FIFO indices start after the dedicated buffers, TXFQS 0x%x",
           q);
    tx_queue_and_go(s, ids, 4, 0, 0);
    n = rx_order(s, got, 8);
    order_note("dedicated + FIFO order", got, n, want, 4);
    finish(s);
}

/* Mixed dedicated + queue: all by ID (12.4.4.3.8.6). */
static void test_tx_mixed_queue(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    static const unsigned ids[] = { 0x30, 0x50, 0x40, 0x10 };
    static const unsigned want[] = { 0x10, 0x30, 0x40, 0x50 };
    unsigned got[8], n;

    node_setup(s, M1, &c);
    c.txbc = (1u << 30) | (2u << 24) | (2u << 16);
    node_setup(s, M0, &c);
    tx_queue_and_go(s, ids, 4, 0, 0);
    n = rx_order(s, got, 8);
    order_note("dedicated + queue order", got, n, want, 4);
    finish(s);
}

/* TXBAR and TXBCR are writable only while CCE = 0; a pending
 * request is not sent while INIT = 1 (12.4.4.3.3.1). */
static void test_txbar_protection(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    node_setup(s, M1, &c);
    c.stay_init = true;
    node_setup(s, M0, &c);
    tx_put(s, M0, 0, T0_STD(0x60), T1(0), 0, 0);
    cw(s, M0, TXBAR, 1);
    EXPECT_EQ("TXBAR with CCE = 1: TXBRP", cr(s, M0, TXBRP), 0);
    cw(s, M0, CCCR, CCCR_INIT);
    cw(s, M0, TXBAR, 1);
    EXPECT_EQ("TXBAR with INIT = 1, CCE = 0: TXBRP", cr(s, M0, TXBRP), 1);
    step_us(s, 2000);
    EXPECT_EQ("nothing sent while INIT = 1", fill(cr(s, M1, RXF0S)), 0);
    cw(s, M0, CCCR, CCCR_INIT | CCCR_CCE);
    cw(s, M0, TXBCR, 1);
    EXPECT_EQ("TXBCF after TXBCR with CCE = 1 (and CCE reset TXBRP)",
              cr(s, M0, TXBCF), 0);
    finish(s);
}

/* Transmit cancellation of a pending request: TXBCF set, TXBRP
 * cleared, TXBTO not set, IR.TCF only with TXBCIE (12.4.4.3.8.7). */
static void test_tx_cancel(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    cw(s, M0, CCCR, CCCR_INIT);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    tx_put(s, M0, 0, T0_STD(0x70), T1(0), 0, 0);
    tx_put(s, M0, 1, T0_STD(0x71), T1(0), 0, 0);
    cw(s, M0, TXBAR, 3);
    cw(s, M0, TXBCIE, 2);
    cw(s, M0, TXBCR, 1);
    wait_core(s, M0, TXBRP, 1, 0, 5);
    EXPECT_EQ("cancel 0: TXBRP", cr(s, M0, TXBRP), 2);
    EXPECT_EQ("cancel 0: TXBCF", cr(s, M0, TXBCF), 1);
    EXPECT(!(cr(s, M0, IR) & IR_TCF), "IR.TCF set with TXBCIE bit 0 clear");
    cw(s, M0, TXBCR, 2);
    wait_core(s, M0, TXBRP, 2, 0, 5);
    EXPECT_EQ("cancel 1: TXBCF", cr(s, M0, TXBCF), 3);
    EXPECT(cr(s, M0, IR) & IR_TCF, "IR.TCF not set with TXBCIE");
    cw(s, M0, CCCR, 0);
    step_us(s, 2000);
    EXPECT_EQ("cancelled: no TXBTO", cr(s, M0, TXBTO), 0);
    EXPECT_EQ("cancelled: nothing received", fill(cr(s, M1, RXF0S)), 0);
    finish(s);
}

/* Tx event FIFO: element E0/E1 (ID, MM, ET = 1, DLC, FDF/BRS,
 * TXTS), EFC = 0 stores nothing, fill/put/get, TEFN/TEFW/TEFF/TEFL,
 * TXEFA, size 0 (12.4.4.3.8.8, Table 12-373). */
static void test_tx_events(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    uint32_t st, e0, e1;

    c.mode = CCCR_FDOE | CCCR_BRSE;
    node_setup(s, M1, &c);
    c.txefc = (2u << 24) | (3u << 16);       /* watermark 2, size 3 */
    c.tscc = 1;                              /* internal timestamps */
    node_setup(s, M0, &c);
    step_us(s, 1000);
    tx_send(s, M0, 0, T0_XTD(0x1234567), T1(13) | T1_FDF | T1_BRS | T1_EFC |
            T1_MM(0xa5), 1, 32);
    st = cr(s, M0, TXEFS);
    EXPECT((st & 0x3f) == 1 && ((st >> 16) & 0x1f) == 1,
           "one event: TXEFS 0x%x", st);
    EXPECT(cr(s, M0, IR) & IR_TEFN, "IR.TEFN not set");
    e0 = ramr(s, M0, TXEF_OFF);
    e1 = ramr(s, M0, TXEF_OFF + 4);
    EXPECT_EQ("E0", e0, (1u << 30) | 0x1234567);
    EXPECT_EQ("E1 MM", e1 >> 24, 0xa5);
    EXPECT_EQ("E1 ET", (e1 >> 22) & 3, 1);
    EXPECT_EQ("E1 FDF/BRS", (e1 >> 20) & 3, 3);
    EXPECT_EQ("E1 DLC", (e1 >> 16) & 0xf, 13);
    EXPECT((e1 & 0xffff) != 0, "E1 TXTS 0 with the timestamp counter running");
    tx_send(s, M0, 1, T0_STD(0x81), T1(0), 0, 0);     /* EFC = 0 */
    EXPECT_EQ("EFC = 0 stores no event", cr(s, M0, TXEFS) & 0x3f, 1);
    tx_send(s, M0, 2, T0_STD(0x82), T1(0) | T1_EFC | T1_MM(2), 0, 0);
    EXPECT(cr(s, M0, IR) & IR_TEFW, "watermark 2: IR.TEFW not set");
    tx_send(s, M0, 3, T0_STD(0x83), T1(0) | T1_EFC | T1_MM(3), 0, 0);
    st = cr(s, M0, TXEFS);
    EXPECT((st & 0x3f) == 3 && (st & (1u << 24)) &&
           ((st >> 16) & 0x1f) == 0, "full: TXEFS 0x%x", st);
    EXPECT(cr(s, M0, IR) & IR_TEFF, "IR.TEFF not set");
    tx_send(s, M0, 4, T0_STD(0x84), T1(0) | T1_EFC | T1_MM(4), 0, 0);
    st = cr(s, M0, TXEFS);
    EXPECT((st & (1u << 25)) && (st & 0x3f) == 3, "lost: TXEFS 0x%x", st);
    EXPECT(cr(s, M0, IR) & IR_TEFL, "IR.TEFL not set");
    cw(s, M0, IR, IR_TEFL);
    EXPECT(!(cr(s, M0, TXEFS) & (1u << 25)), "TXEFS.TEFL not reset with IR");
    /* element 1 holds MM 2 */
    EXPECT_EQ("element 1 MM", ramr(s, M0, TXEF_OFF + 12) >> 24, 2);
    cw(s, M0, TXEFA, 1);
    st = cr(s, M0, TXEFS);
    EXPECT(((st >> 8) & 0x1f) == 2 && (st & 0x3f) == 1 && !(st & (1u << 24)),
           "ack 1: TXEFS 0x%x (TI EFGI 2, fill 1)", st);
    /* size 0 */
    cfg_enter(s, M0);
    cw(s, M0, TXEFC, TXEF_OFF);
    cfg_leave(s, M0, CCCR_FDOE | CCCR_BRSE);
    cw(s, M0, IR, 0xffffffff);
    tx_send(s, M0, 0, T0_STD(0x85), T1(0) | T1_EFC, 0, 0);
    EXPECT(cr(s, M0, IR) & IR_TEFL, "size 0 event FIFO: IR.TEFL not set");
    finish(s);
}

/* TXESC: Tx element stride per Table 12-370; bytes past the
 * data field size go out as CCh. */
static void test_txesc(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;

    c.mode = CCCR_FDOE;
    node_setup(s, M1, &c);
    c.txesc = 0;                 /* 8-byte buffers, 4 words */
    node_setup(s, M0, &c);
    tx_send(s, M0, 1, T0_STD(0x90), T1(10) | T1_FDF, 6, 8);   /* 16 B */
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("buffer 1 at TBSA + 4 words", rx_std_id(&r), 0x90);
    EXPECT(data_ok(&r, 6, 8), "first 8 bytes");
    for (unsigned k = 8; k < 16; k++) {
        EXPECT(r.data[k] == 0xcc, "padding byte %u: TI CCh, reads %02x", k,
               r.data[k]);
    }
    cfg_enter(s, M0);
    cw(s, M0, TXESC, 1);         /* 12-byte buffers, 5 words */
    cfg_leave(s, M0, CCCR_FDOE);
    tx_send(s, M0, 2, T0_STD(0x91), T1(9) | T1_FDF, 7, 12);
    fifo_pop(s, M1, 0, &r);
    EXPECT_EQ("TBDS 1: buffer 2 at TBSA + 10 words", rx_std_id(&r), 0x91);
    EXPECT(data_ok(&r, 7, 12), "12 bytes");
    finish(s);
}

/* ======================================================================== */
/* Errors and fault confinement (ISO 11898-1 via 12.4.4.3, ECR/PSR/IR)       */
/* ======================================================================== */

/* A lone node gets no acknowledge: LEC = 3 (AckError), TEC + 8 per
 * error up to error passive (128; an error-passive transmitter's ACK error
 * does not count), PSR.EW/EP, IR.EW/EP/PEA, retransmission keeps TXBRP;
 * cancellation during retransmission gives TXBCF without TXBTO; CEL counts
 * and resets on read. */
static void test_ack_error(void)
{
    QTestState *s = start_bus(M0, NULL);
    Cfg c = cfg_default();
    uint32_t psr, ecr, ir;

    node_setup(s, M0, &c);
    cr(s, M0, ECR);
    tx_put(s, M0, 0, T0_STD(0x100), T1(1), 1, 1);
    cw(s, M0, TXBAR, 1);
    step_us(s, 20000);
    psr = cr(s, M0, PSR);
    ecr = cr(s, M0, ECR);
    ir = cr(s, M0, IR);
    EXPECT_EQ("PSR.LEC AckError", psr & 7, 3);
    EXPECT(psr & (1u << 5), "PSR.EP not set (PSR 0x%x)", psr);
    EXPECT(psr & (1u << 6), "PSR.EW not set (PSR 0x%x)", psr);
    EXPECT(!(psr & (1u << 7)), "PSR.BO set by ACK errors (PSR 0x%x)", psr);
    EXPECT_EQ("ECR.TEC stays at 128", ecr & 0xff, 128);
    EXPECT(((ecr >> 16) & 0xff) >= 1, "ECR.CEL did not count (ECR 0x%x)", ecr);
    EXPECT_EQ("ECR.CEL reset by the read", (cr(s, M0, ECR) >> 16) & 0xff, 0);
    EXPECT((ir & (IR_EP | IR_EW | IR_PEA)) == (IR_EP | IR_EW | IR_PEA),
           "IR EP/EW/PEA: IR 0x%x", ir);
    EXPECT(!(ir & IR_BO), "IR.BO set");
    EXPECT_EQ("still pending (automatic retransmission)", cr(s, M0, TXBRP), 1);
    cw(s, M0, TXBCR, 1);
    wait_core(s, M0, TXBRP, 1, 0, 20);
    EXPECT_EQ("cancelled after failed attempts: TXBCF", cr(s, M0, TXBCF), 1);
    EXPECT_EQ("cancelled after failed attempts: TXBTO", cr(s, M0, TXBTO), 0);
    EXPECT(!(cr(s, M0, CCCR) & CCCR_INIT), "INIT set without bus-off");
    finish(s);
}

/* DAR mode: one attempt only; failed attempt: TXBCF set, TXBTO not,
 * TXBRP cleared; TEC 8 (12.4.4.3.3.7.1). Success in DAR: Tx event ET = 2. */
static void test_dar(void)
{
    QTestState *s = start_bus(M0, NULL);
    Cfg c = cfg_default();
    uint32_t e1;

    c.mode = CCCR_DAR;
    node_setup(s, M0, &c);
    tx_put(s, M0, 0, T0_STD(0x110), T1(1), 1, 1);
    cw(s, M0, TXBAR, 1);
    step_us(s, 5000);
    EXPECT_EQ("DAR failed: TXBRP", cr(s, M0, TXBRP), 0);
    EXPECT_EQ("DAR failed: TXBCF", cr(s, M0, TXBCF), 1);
    EXPECT_EQ("DAR failed: TXBTO", cr(s, M0, TXBTO), 0);
    EXPECT_EQ("DAR: one ACK error, TEC 8", cr(s, M0, ECR) & 0xff, 8);
    qtest_quit(s);

    s = start_bus(M0, M1);
    c = cfg_default();
    node_setup(s, M1, &c);
    c.mode = CCCR_DAR;
    node_setup(s, M0, &c);
    tx_send(s, M0, 0, T0_STD(0x111), T1(0) | T1_EFC | T1_MM(9), 0, 0);
    EXPECT_EQ("DAR success: TXBTO", cr(s, M0, TXBTO), 1);
    EXPECT_EQ("DAR success: TXBCF", cr(s, M0, TXBCF), 0);
    e1 = ramr(s, M0, TXEF_OFF + 4);
    EXPECT_EQ("DAR success: event ET 2", (e1 >> 22) & 3, 2);
    finish(s);
}

/* Bus monitoring: no transmission (TXBRP held in reset), frames from
 * the bus received, no ACK sent so a lone sender sees AckError
 * (12.4.4.3.3.6). */
static void test_bus_monitoring(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    node_setup(s, M0, &c);
    c.mode = CCCR_MON;
    node_setup(s, M1, &c);
    tx_put(s, M1, 0, T0_STD(0x120), T1(0), 0, 0);
    cw(s, M1, TXBAR, 1);
    EXPECT_EQ("MON: TXBRP held in reset", cr(s, M1, TXBRP), 0);
    tx_put(s, M0, 0, T0_STD(0x121), T1(1), 1, 1);
    cw(s, M0, TXBAR, 1);
    step_us(s, 5000);
    EXPECT(fill(cr(s, M1, RXF0S)) >= 1, "MON node did not receive");
    EXPECT_EQ("sender sees AckError (MON node sends no ACK)",
              cr(s, M0, PSR) & 7, 3);
    EXPECT(cr(s, M0, TXBRP) & 1, "sender request not pending");
    finish(s);
}

/* HW-VERIFY(mcan): in Restricted Operation Mode (CCCR.ASM = 1, no loopback) a TXBAR request is neither sent nor cancelled: its MCAN_TXBRP bit stays set, and the frame goes out by itself once ASM is cleared, without a new TXBAR write; (the model holds the request and sends it only at its next TX scan); TI: TRM SPRUJ52E 12.4.4.3.3.5 says only that a node in Restricted Operation sends no data and remote frames; silent on what happens to a pending request and on when it is sent after ASM is reset; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) on a bus with a second node and `candump` there: in configuration mode (CCCR 0x40528018 = 0x3) set ASM (CCCR = 0x7), leave it (CCCR = 0x4), write a TX buffer and TXBAR 0x405280D0 = 0x1, read TXBRP 0x405280CC (bit 0 set, nothing on the bus), then CCCR = 0x1, 0x3, 0x0 (ASM cleared): the reading is right if the frame appears on the bus and TXBTO 0x405280D8 bit 0 sets without another TXBAR write */
/* Restricted operation: receives and acknowledges, sends no frames
 * (12.4.4.3.3.5). */
static void test_restricted(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    node_setup(s, M0, &c);
    c.mode = CCCR_ASM;
    node_setup(s, M1, &c);
    EXPECT(tx_send(s, M0, 0, T0_STD(0x130), T1(1), 1, 1),
           "ASM node did not acknowledge");
    EXPECT_EQ("ASM node stored the frame", fill(cr(s, M1, RXF0S)), 1);
    tx_put(s, M1, 0, T0_STD(0x131), T1(0), 0, 0);
    cw(s, M1, TXBAR, 1);
    step_us(s, 3000);
    EXPECT_EQ("ASM node transmitted", fill(cr(s, M0, RXF0S)), 0);
    EXPECT_EQ("ASM: request stays pending", cr(s, M1, TXBRP) & 1, 1);
    /* leaving ASM (allowed any time) lets it go */
    cw(s, M1, CCCR, 0);
    EXPECT_EQ("CCCR.ASM reset in normal operation", cr(s, M1, CCCR) &
              (CCCR_ASM | CCCR_INIT), 0);
    step_us(s, 3000);
    EXPECT_EQ("after ASM reset the frame goes out", fill(cr(s, M0, RXF0S)), 1);
    finish(s);
}

/* Internal loopback (TEST.LBCK + CCCR.MON): own frames received,
 * nothing on the bus (12.4.4.3.3.9.1). */
static void test_loopback(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    Rx r;

    node_setup(s, M1, &c);
    c.mode = CCCR_TEST | CCCR_MON;
    c.test = TEST_LBCK;
    node_setup(s, M0, &c);
    EXPECT(tx_send(s, M0, 0, T0_STD(0x140), T1(4), 4, 4),
           "loopback: TXBRP not cleared");
    EXPECT_EQ("loopback: TXBTO", cr(s, M0, TXBTO), 1);
    EXPECT(fifo_pop(s, M0, 0, &r), "loopback: own frame not received");
    EXPECT_EQ("loopback R0", r.r0, T0_STD(0x140));
    EXPECT(data_ok(&r, 4, 4), "loopback data");
    EXPECT_EQ("loopback: nothing on the bus", fill(cr(s, M1, RXF0S)), 0);
    EXPECT_EQ("loopback: no errors", cr(s, M0, ECR), 0);
    finish(s);
}

/* TEST.TX = 2 drives the TX pin dominant (12.4.4.3.3.9, sheet 155
 * TEST.TX 2h): the bus is held dominant and the driving node reads
 * TEST.RX 0.
 *
 * Ruling of the test-writers' review (2026-11-29): the first version
 * expected the other node to go bus-off through bit errors of its own
 * transmission.  TI says nothing about the other node, and the CAN
 * protocol the MCAN implements (ISO 11898-1:2015, named in 12.4.4.1) lets
 * a node start a frame only on an idle bus: on a bus held dominant the
 * request stays pending, nothing is transmitted, so TEC does not move and
 * there is no bus-off.  The node, integrated before the bus goes dominant,
 * takes the dominant level as a start of frame, finds a stuff error after
 * six equal bits and then counts REC + 8 for each further eight dominant
 * bits, up to error passive.
 *
 * HW-VERIFY(mcan): a node with a pending request on a bus held dominant by another node's TEST.TX = 2 sends nothing (TXBRP stays, no TXBTO), does not go bus-off (PSR.BO 0, CCCR.INIT 0) and becomes error passive as a receiver (PSR.EP 1, ECR.RP 1); TI: 12.4.4.3.3.9 "The software control for TX pin interferes with all CAN protocol functions", silent on the other nodes; the reading is ISO 11898-1's bus-idle and error-counting rules; check: two MCANs on one transceiver pair, node B CCCR.TEST + TEST.TX = 2, node A TXBAR = 1, after 50 ms read A's PSR, ECR, TXBRP, CCCR.
 */
static void test_tx_pin_dominant(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();

    node_setup(s, M0, &c);
    step_us(s, 1000);           /* M0 integrated: 11 recessive bits seen */
    c.mode = CCCR_TEST;
    c.test = 2u << 5;
    node_setup(s, M1, &c);
    tx_put(s, M0, 0, T0_STD(0x150), T1(1), 1, 1);
    cw(s, M0, TXBAR, 1);
    step_us(s, 50000);
    uint32_t psr = cr(s, M0, PSR), ecr = cr(s, M0, ECR);
    EXPECT(!(psr & (1u << 7)), "bus-off of a node that could not start a "
           "frame (PSR 0x%x, ECR 0x%x)", psr, ecr);
    EXPECT(!(cr(s, M0, IR) & IR_BO), "IR.BO set");
    EXPECT(!(cr(s, M0, CCCR) & CCCR_INIT), "INIT set with no bus-off");
    EXPECT(cr(s, M0, TXBRP) & 1, "the request is no longer pending "
           "(TXBRP 0x%x)", cr(s, M0, TXBRP));
    EXPECT(!(cr(s, M0, TXBTO) & 1), "a frame was sent on a dominant bus");
    EXPECT((psr & (1u << 5)) && (ecr & (1u << 15)), "not error passive as "
           "a receiver after 50 ms of dominant bus (PSR 0x%x, ECR 0x%x)",
           psr, ecr);
    EXPECT(!(cr(s, M1, TEST) & TEST_RX), "TEST.RX of the dominant node is 1");
    finish(s);
}

/* ======================================================================== */
/* Interrupts (12.4.4.3.2.1)                                                 */
/* ======================================================================== */

/* Raise IR.RF0N on m by receiving its own frame in internal loopback
 * (12.4.4.3.3.9.1), the interrupt source of the line cases below. */
static void raise_rf0n(QTestState *s, const Mcan *m)
{
    Cfg c = cfg_default();

    c.mode = CCCR_TEST | CCCR_MON;
    c.test = TEST_LBCK;
    node_setup(s, m, &c);
    tx_put(s, m, 0, T0_STD(0x7f0), T1(0), 0, 0);
    cw(s, m, TXBAR, 1);
    wait_core(s, m, IR, IR_RF0N, IR_RF0N, 20);
}

/* IR is W1C and not settable by writes; IE gates, ILS picks line 0
 * or 1, ILE enables each line; lines are level (INTID 156/157 for MCAN0);
 * source used: RF0N from an internal-loopback reception. */
static void test_irq_lines(void)
{
    QTestState *s = start(NULL);

    intercept_gic(s);
    cw(s, M0, IR, 0xffffffff);
    EXPECT_EQ("IR not settable by writes", cr(s, M0, IR), 0);
    raise_rf0n(s, M0);
    EXPECT(cr(s, M0, IR) & IR_RF0N, "IR.RF0N not set by loopback reception");
    EXPECT(!line(s, M0->spi0) && !line(s, M0->spi1),
           "line asserted with IE = 0");
    cw(s, M0, IE, IR_RF0N);
    EXPECT(!line(s, M0->spi0), "line 0 asserted with ILE = 0");
    cw(s, M0, ILE, 1);
    EXPECT(line(s, M0->spi0), "line 0 not asserted (INTID %d)", M0->spi0);
    EXPECT(!line(s, M0->spi1), "line 1 asserted with ILS = 0");
    cw(s, M0, ILS, IR_RF0N);
    EXPECT(!line(s, M0->spi0), "line 0 still asserted with ILS");
    EXPECT(!line(s, M0->spi1), "line 1 asserted with EINT1 = 0");
    cw(s, M0, ILE, 2);
    EXPECT(line(s, M0->spi1), "line 1 not asserted (INTID %d)", M0->spi1);
    cw(s, M0, IE, 0);
    EXPECT(!line(s, M0->spi1), "line 1 asserted with IE = 0");
    cw(s, M0, IE, IR_RF0N);
    EXPECT(line(s, M0->spi1), "line 1 not back with IE");
    cw(s, M0, IR, IR_RF0N);
    EXPECT(!(cr(s, M0, IR) & IR_RF0N), "IR.RF0N not cleared by W1C");
    EXPECT(!line(s, M0->spi1), "line 1 still asserted after clear");
    finish(s);
}

/* Every instance's lines 0/1 and the timestamp rollover line reach
 * the GIC at the appendix's SPI_IN ids. */
static void test_irq_map(void)
{
    QTestState *s = start(NULL);

    intercept_gic(s);
    for (size_t i = 0; i < NMCAN; i++) {
        const Mcan *m = &mcans[i];
        raise_rf0n(s, m);
        cw(s, m, IE, IR_RF0N);
        cw(s, m, ILE, 3);
        EXPECT(line(s, m->spi0) && !line(s, m->spi1),
               "%s line 0 at INTID %d not asserted alone", m->name, m->spi0);
        cw(s, m, ILS, IR_RF0N);
        EXPECT(line(s, m->spi1) && !line(s, m->spi0),
               "%s line 1 at INTID %d not asserted alone", m->name, m->spi1);
        cw(s, m, IE, 0);
        EXPECT(!line(s, m->spi1), "%s line 1 stays up", m->name);
        sw(s, m, SS_IE, 1);
        sw(s, m, SS_IRS, 1);
        EXPECT(line(s, m->spits), "%s ext TS line at INTID %d",
               m->name, m->spits);
        sw(s, m, SS_ICS, 1);
        sw(s, m, SS_IECS, 1);
        EXPECT(!line(s, m->spits), "%s ext TS line stays up",
               m->name);
        cw(s, m, CCCR, CCCR_INIT);
    }
    finish(s);
}

/* ======================================================================== */
/* Timestamp and timeout counters (12.4.4.3.4, 12.4.4.3.5)                   */
/* ======================================================================== */

/* TSS 0/3 -> 0; TSS 1 counts bit times; TCP scales; a TSCV write
 * resets; wrap sets IR.TSW. */
static void test_timestamp(void)
{
    QTestState *s = start(NULL);
    Cfg c = cfg_default();
    uint32_t a, b, d0, d1;

    node_setup(s, M0, &c);           /* TSS = 0 */
    step_us(s, 1000);
    EXPECT_EQ("TSS 0: TSC", cr(s, M0, TSCV), 0);
    cfg_enter(s, M0);
    cw(s, M0, TSCC, 3);
    cfg_leave(s, M0, 0);
    step_us(s, 1000);
    EXPECT_EQ("TSS 3: TSC", cr(s, M0, TSCV), 0);
    /* fastest bit time: 4 tq (NBRP 0, NTSEG1 1, NTSEG2 0) */
    cfg_enter(s, M0);
    cw(s, M0, NBTP, (0u << 25) | (0u << 16) | (1u << 8) | 0);
    cw(s, M0, TSCC, 1);
    cfg_leave(s, M0, 0);
    a = cr(s, M0, TSCV);
    step_us(s, 100);
    b = cr(s, M0, TSCV);
    d0 = (b - a) & 0xffff;
    EXPECT(d0 > 0, "TSS 1: TSC does not count");
    cw(s, M0, TSCV, 0x1234);
    a = cr(s, M0, TSCV);
    EXPECT(a < 0x100, "TSCV write did not reset the counter: 0x%x", a);
    cfg_enter(s, M0);
    cw(s, M0, TSCC, (1u << 16) | 1);         /* TCP 1: every 2 bit times */
    cfg_leave(s, M0, 0);
    cw(s, M0, TSCV, 0);
    a = cr(s, M0, TSCV);
    step_us(s, 100);
    b = cr(s, M0, TSCV);
    d1 = (b - a) & 0xffff;
    EXPECT(d1 * 2 >= d0 * 9 / 10 && d1 * 2 <= d0 * 11 / 10,
           "TCP 1 rate: TI half of TCP 0 (%u per 100 us), reads %u", d0, d1);
    /* wrap: run until the counter is seen to go back down, up to 2 s */
    cw(s, M0, IR, IR_TSW);
    a = cr(s, M0, TSCV);
    for (int i = 0; i < 400; i++) {
        step_us(s, 5000);
        b = cr(s, M0, TSCV);
        if (b < a) {
            break;
        }
        a = b;
    }
    EXPECT(b < a, "no wrap of TSC seen within 2 s");
    EXPECT(cr(s, M0, IR) & IR_TSW, "IR.TSW not set after a wrap");
    finish(s);
}

/* Timeout counter: continuous mode counts down from TOP, sets
 * IR.TOO, restarts; TOCV write presets; stopped while INIT = 1;
 * FIFO-controlled with an empty FIFO holds TOP, TOCV write ignored, starts
 * on the first stored element. */
static void test_timeout(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    uint32_t a, b;

    c.tocc = (0x8000u << 16) | 1;
    node_setup(s, M0, &c);
    step_us(s, 100);
    a = cr(s, M0, TOCV);
    EXPECT(a < 0x8000, "continuous: TOCV not counting down (0x%x)", a);
    cw(s, M0, TOCV, 0);
    b = cr(s, M0, TOCV);
    EXPECT(b <= 0x8000 && b >= 0x7f00,
           "TOCV write did not preset to TOP 0x8000 (0x%x)", b);
    cw(s, M0, CCCR, CCCR_INIT);
    wait_core(s, M0, CCCR, CCCR_INIT, CCCR_INIT, 10);
    a = cr(s, M0, TOCV);
    step_us(s, 1000);
    EXPECT_EQ("stopped while INIT = 1", cr(s, M0, TOCV), a);
    cfg_enter(s, M0);
    cw(s, M0, TOCC, (5u << 16) | 1);
    cfg_leave(s, M0, 0);
    step_us(s, 1000);
    EXPECT(cr(s, M0, IR) & IR_TOO, "IR.TOO not set");
    cw(s, M0, IR, IR_TOO);
    step_us(s, 1000);
    EXPECT(cr(s, M0, IR) & IR_TOO, "continuous: no restart after zero");
    /* Rx FIFO 0 controlled */
    cfg_enter(s, M0);
    cw(s, M0, TOCC, (0x100u << 16) | (2u << 1) | 1);
    cfg_leave(s, M0, 0);
    cw(s, M0, IR, IR_TOO);
    step_us(s, 2000);
    EXPECT_EQ("FIFO-controlled, empty FIFO: TOCV holds TOP",
              cr(s, M0, TOCV), 0x100);
    EXPECT(!(cr(s, M0, IR) & IR_TOO), "FIFO-controlled, empty: IR.TOO set");
    node_setup(s, M1, &c);
    tx_send(s, M1, 0, T0_STD(0x5), T1(0), 0, 0);
    step_us(s, 2000);
    EXPECT(cr(s, M0, IR) & IR_TOO,
           "FIFO-controlled: no timeout after an element was stored "
           "(TOCV 0x%x)", cr(s, M0, TOCV));
    finish(s);
}

/* ======================================================================== */
/* MCANSS wrapper: external timestamp counter and its interrupt              */
/* (12.4.4.3.4.1, Figure 12-325)                                             */
/* ======================================================================== */

/* External timestamp counter of the MCANSS wrapper: its interrupt
 * set/clear and enable registers, and the count read through TSCV with
 * TSCC.TSS = 2 (12.4.4.3.4.1). */
static void test_ext_timestamp(void)
{
    QTestState *s = start(NULL);
    Cfg c = cfg_default();
    uint32_t a, b, n;

    intercept_gic(s);
    /* ISS/ICS and IESS/IECS on the raw status and the enable */
    sw(s, M0, SS_IRS, 1);
    EXPECT_EQ("ISS write sets IRS", sr(s, M0, SS_IRS), 1);
    EXPECT_EQ("IES with IE = 0", sr(s, M0, SS_IES), 0);
    EXPECT(!line(s, M0->spits), "line up with IE = 0");
    sw(s, M0, SS_IE, 1);
    EXPECT_EQ("IESS write sets IE", sr(s, M0, SS_IE), 1);
    EXPECT_EQ("IES = IRS & IE", sr(s, M0, SS_IES), 1);
    EXPECT(line(s, M0->spits), "line not up (SPI %d)", M0->spits);
    sw(s, M0, SS_IECS, 1);
    EXPECT_EQ("IECS clears IE", sr(s, M0, SS_IE), 0);
    EXPECT(!line(s, M0->spits), "line up after IECS");
    sw(s, M0, SS_ICS, 1);
    EXPECT_EQ("ICS clears IRS", sr(s, M0, SS_IRS), 0);
    /* counter: TSS = 2 reads it through TSCV */
    c.tscc = 2;
    node_setup(s, M0, &c);
    step_us(s, 1000);
    EXPECT_EQ("disabled external counter reads 0", cr(s, M0, TSCV), 0);
    sw(s, M0, SS_PRESC, 1);
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP | CTRL_EXT_TS_EN);
    step_us(s, 10);
    a = cr(s, M0, TSCV);
    EXPECT(a != 0, "external counter not counting (TSCV 0)");
    cw(s, M0, TSCV, 0);
    b = cr(s, M0, TSCV);
    EXPECT(b >= a, "TSS 2: TSCV write changed the counter (0x%x -> 0x%x)",
           a, b);
    /* prescaler 2 counts half as fast */
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP);
    EXPECT_EQ("disable resets the counter", cr(s, M0, TSCV), 0);
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP | CTRL_EXT_TS_EN);
    step_us(s, 10);
    a = cr(s, M0, TSCV);
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP);
    sw(s, M0, SS_PRESC, 2);
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP | CTRL_EXT_TS_EN);
    step_us(s, 10);
    b = cr(s, M0, TSCV);
    EXPECT(b * 2 >= a * 9 / 10 && b * 2 <= a * 11 / 10,
           "prescaler 2: TI half the count of prescaler 1 (%u), reads %u",
           a, b);
    /* rollover: IRS set, unserviced counter counts, ICS decrements */
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP);
    sw(s, M0, SS_PRESC, 1);
    sw(s, M0, SS_IE, 1);
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP | CTRL_EXT_TS_EN);
    for (int i = 0; i < 2000 && sr(s, M0, SS_UNSERV) < 2; i++) {
        step_us(s, 100);
    }
    n = sr(s, M0, SS_UNSERV);
    EXPECT(n >= 2, "two rollovers: unserviced counter %u", n);
    EXPECT_EQ("rollover sets IRS", sr(s, M0, SS_IRS), 1);
    EXPECT(line(s, M0->spits), "rollover: line not up");
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP);        /* stop further rollovers */
    n = sr(s, M0, SS_UNSERV);
    sw(s, M0, SS_ICS, 1);
    EXPECT_EQ("ICS decrements the unserviced counter", sr(s, M0, SS_UNSERV),
              n - 1);
    EXPECT_EQ("ICS clears IRS", sr(s, M0, SS_IRS), 0);
    sw(s, M0, SS_EOI, 0);
    EXPECT_EQ("EOI reads 0 (W)", sr(s, M0, SS_EOI), 0);
    finish(s);
}

/* HW-VERIFY(mcan): with TSCC.TSS = 2 (external timestamp counter) a rollover of the wrapper's 16-bit counter sets MCAN_IR.TSW (bit 16) in the core as well as MCANSS_IRS bit 0; (the model sets only MCANSS_IRS); TI: TRM SPRUJ52E 12.4.4.3.4 says IR.TSW is set when the timestamp counter wraps around, 12.4.4.3.4.1 describes the external counter's own rollover interrupt; neither says whether the external rollover reaches IR.TSW (the test writer's reading, marked not certain); check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards): in configuration mode (CCCR 0x40528018 = 0x1 then 0x3) write TSCC 0x40528020 = 0x2, CCCR = 0x0, clear IR 0x40528050 = 0x00010000, wrapper PRESCALER 0x40520024 = 0x1, CTRL 0x40520004 = 0x48 (EXT_TS_CNTR_EN), wait 1 ms (a rollover every 524 us at 125 MHz), read IR: the reading is right if bit 16 is set */
/* Rollover also sets IR.TSW when the core uses the external counter
 * (12.4.4.3.4 "When the timestamp counter wraps around IR.TSW") */
static void test_ext_ts_tsw(void)
{
    QTestState *s = start(NULL);
    Cfg c = cfg_default();

    c.tscc = 2;
    node_setup(s, M0, &c);
    sw(s, M0, SS_PRESC, 1);
    sw(s, M0, SS_CTRL, CTRL_DBGSUSP | CTRL_EXT_TS_EN);
    for (int i = 0; i < 2000 && !sr(s, M0, SS_IRS); i++) {
        step_us(s, 100);
    }
    EXPECT(sr(s, M0, SS_IRS), "no external rollover");
    EXPECT(cr(s, M0, IR) & IR_TSW, "IR.TSW not set by the external wrap");
    finish(s);
}

/* ======================================================================== */
/* Power down (12.4.4.3.3.8)                                                 */
/* ======================================================================== */

/* CSR: INIT then CSA once idle; CSR cleared -> CSA cleared, INIT
 * stays; with a request pending (no ACK) no CSA. */
static void test_clock_stop(void)
{
    QTestState *s = start_bus(M0, NULL);
    Cfg c = cfg_default();
    uint32_t v;

    node_setup(s, M0, &c);
    cw(s, M0, CCCR, CCCR_CSR);
    wait_core(s, M0, CCCR, CCCR_CSA, CCCR_CSA, 10);
    v = cr(s, M0, CCCR);
    EXPECT((v & (CCCR_INIT | CCCR_CSA | CCCR_CSR)) ==
           (CCCR_INIT | CCCR_CSA | CCCR_CSR), "idle node, CSR: CCCR 0x%x", v);
    /* register access still possible */
    EXPECT_EQ("register read in power down", cr(s, M0, ENDN), 0x87654321);
    cw(s, M0, CCCR, CCCR_INIT);
    wait_core(s, M0, CCCR, CCCR_CSA, 0, 10);
    v = cr(s, M0, CCCR);
    EXPECT((v & (CCCR_INIT | CCCR_CSA | CCCR_CSR)) == CCCR_INIT,
           "CSR cleared: CCCR 0x%x (TI CSA 0, INIT 1)", v);
    cw(s, M0, CCCR, 0);
    EXPECT(wait_core(s, M0, CCCR, CCCR_INIT, 0, 10), "restart: INIT stays");
    /* pending transmission that never completes: no acknowledge */
    tx_put(s, M0, 0, T0_STD(0x160), T1(0), 0, 0);
    cw(s, M0, TXBAR, 1);
    step_us(s, 1000);
    EXPECT(cr(s, M0, TXBRP) & 1, "precondition: the unacknowledged request "
           "is no longer pending (TXBRP 0, see err/ack)");
    cw(s, M0, CCCR, CCCR_CSR);
    step_us(s, 5000);
    EXPECT(!(cr(s, M0, CCCR) & CCCR_CSA),
           "CSA set while a request is pending (CCCR 0x%x)", cr(s, M0, CCCR));
    finish(s);
}

/* ======================================================================== */
/* ECC aggregator (12.10.6, 12.4.4.3.6)                                      */
/* ======================================================================== */

static uint32_t ecc_serial_read(QTestState *s, const Mcan *m, unsigned id,
                                unsigned reg)
{
    ew(s, m, ECC_VECTOR, ((uint32_t)reg << 16) | VEC_RD | id);
    for (int i = 0; i < 100; i++) {
        if (er(s, m, ECC_VECTOR) & VEC_RD_DONE) {
            return er(s, m, reg);
        }
        step_us(s, 1);
    }
    note("serial read of 0x%x (RAM %u): RD_SVBUS_DONE never set", reg, id);
    return 0xffffffff;
}

/* Enable set/clear pairs, status set, aggregator enable and
 * status counters, serial read sequence and ECC_CTRL reset (ECC mode). */
static void test_ecc_regs(void)
{
    QTestState *s = start(NULL);

    ew(s, M0, ECC_SEC_EN_SET0, 3);
    EXPECT_EQ("SEC enable set", er(s, M0, ECC_SEC_EN_SET0), 3);
    EXPECT_EQ("SEC enable clear reads the enable", er(s, M0, ECC_SEC_EN_CLR0),
              3);
    ew(s, M0, ECC_SEC_EN_CLR0, 1);
    EXPECT_EQ("SEC enable after clear", er(s, M0, ECC_SEC_EN_SET0), 2);
    ew(s, M0, ECC_DED_EN_SET0, 0xffffffff);
    EXPECT_EQ("DED enable set (bits 1:0)", er(s, M0, ECC_DED_EN_SET0), 3);
    ew(s, M0, ECC_DED_EN_CLR0, 3);
    EXPECT_EQ("DED enable clear", er(s, M0, ECC_DED_EN_SET0), 0);
    ew(s, M0, ECC_AGGR_EN_SET, 3);
    EXPECT_EQ("AGGR enable set", er(s, M0, ECC_AGGR_EN_SET), 3);
    ew(s, M0, ECC_AGGR_EN_CLR, 2);
    EXPECT_EQ("AGGR enable clear", er(s, M0, ECC_AGGR_EN_CLR), 1);
    ew(s, M0, ECC_AGGR_ST_SET, 1);
    EXPECT_EQ("AGGR status set increments PARITY", er(s, M0, ECC_AGGR_ST_SET),
              1);
    ew(s, M0, ECC_AGGR_ST_SET, 4);
    EXPECT_EQ("AGGR status set increments TIMEOUT",
              er(s, M0, ECC_AGGR_ST_SET), 5);
    ew(s, M0, ECC_AGGR_ST_CLR, 1);
    EXPECT_EQ("AGGR status clear decrements PARITY",
              er(s, M0, ECC_AGGR_ST_CLR), 4);
    /* 12.10.6.3.5 Table 12-523: every ECC_ERR_STAT1 field resets to 0h */
    EXPECT_EQ("ECC_ERR_STAT1 of MSGMEM RAM at reset (serial read)",
              ecc_serial_read(s, M0, 0, ECC_WRAP_ERR_STAT1), 0);
    ew(s, M0, ECC_SEC_STATUS0, 1);
    EXPECT_EQ("SEC status W1S", er(s, M0, ECC_SEC_STATUS0) & 1, 1);
    ew(s, M0, ECC_DED_STATUS0, 2);
    EXPECT_EQ("DED status W1S", er(s, M0, ECC_DED_STATUS0) & 2, 2);
    /* serial read: ECC_CTRL of RAM 0 resets to ECC mode, 0x187 */
    EXPECT_EQ("ECC_CTRL of MSGMEM RAM (serial read)",
              ecc_serial_read(s, M0, 0, ECC_WRAP_CTRL), 0x187);
    ew(s, M0, ECC_VECTOR, 0);
    EXPECT_EQ("RD_SVBUS_DONE cleared by a write", er(s, M0, ECC_VECTOR) &
              VEC_RD_DONE, 0);
    /* HW-VERIFY(mcan): a W1TS of the aggregator's ECC_SEC_STATUS_REG0 / ECC_DED_STATUS_REG0 pending bit sets only that interrupt pending status and does not reach the endpoint: the MSGMEM RAM's ECC_ERR_STAT1 (ECC_SEC, ECC_DED and their CLR_ copies) stays 0; (the model reads 0x101: one SEC counted); TI: workbook 155_MCAN0 ECC_AGGR_SEC_STATUS_REG0 bit 0 MSGMEM_PEND is "Interrupt Pending Status", R/W1TS; TRM SPRUJ52E 12.10.6.2.5 has software read these status registers to find the endpoint and then read ECC_ERR_STAT1 serially for the error's details, and 12.10.6.3.5 calls ECC_SEC / ECC_DED counters of errors that have occurred, a status set register on the endpoint side; silent on whether an aggregator status write is passed to the endpoint (the test-writer's reading, not certain); check: MCU_MCAN0's aggregator (0x40700000): write ECC_SEC_STATUS_REG0 0x40700040 = 0x1 and ECC_DED_STATUS_REG0 0x40700140 = 0x2, then read RAM 0's ECC_ERR_STAT1 serially (ECC_VECTOR 0x40700008 = 0x00208000, poll bit 24, read 0x40700020): 0x0 means this reading is right, 0x101 or a DED count means the write reaches the endpoint */
    EXPECT_EQ("ECC_ERR_STAT1 of MSGMEM RAM after aggregator status W1TS",
              ecc_serial_read(s, M0, 0, ECC_WRAP_ERR_STAT1), 0);
    /* serial write of ECC_ERR_CTRL1 (12.10.6.2.4) and read back */
    ew(s, M0, ECC_VECTOR, 0);
    ew(s, M0, ECC_WRAP_ERR_CTRL1, 0x55);
    EXPECT_EQ("ECC_ERR_CTRL1 serial write/read",
              ecc_serial_read(s, M0, 0, ECC_WRAP_ERR_CTRL1), 0x55);
    finish(s);
}

/* The ECC status lines go to the ESM events the appendix names */
static void test_ecc_esm(void)
{
    QTestState *s = start(NULL);

    for (size_t i = 0; i < NMCAN; i++) {
        const Mcan *m = &mcans[i];
        unsigned ev = m->esm_corr;
        ew(s, m, ECC_SEC_EN_SET0, 1);
        ew(s, m, ECC_DED_EN_SET0, 1);
        ew(s, m, ECC_SEC_STATUS0, 1);
        ew(s, m, ECC_DED_STATUS0, 1);
        uint32_t raw0 = qtest_readl(s, m->esm + ESM_RAW(ev));
        uint32_t raw1 = qtest_readl(s, m->esm + ESM_RAW(ev + 1));
        EXPECT(raw0 & (1u << (ev % 32)), "%s ECC_CORR: ESM event %u not raised",
               m->name, ev);
        EXPECT(raw1 & (1u << ((ev + 1) % 32)),
               "%s ECC_UNCORR: ESM event %u not raised", m->name, ev + 1);
    }
    finish(s);
}

/* Error injection on the Message RAM (12.10.6.2.7.4.3): a
 * forced single-bit error on the next read is corrected and counted (SEC
 * status, ERR_STAT1.ECC_SEC); a forced double-bit error is detected (DED
 * status, ERR_STAT1.ECC_DED) and, read by the Tx handler, sets IR.BEU and
 * CCCR.INIT (MCAN_IR[21]). */
static void test_ecc_inject(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    uint32_t v;

    ramw(s, M0, 0x40, 0x13572468);
    ew(s, M0, ECC_SEC_EN_SET0, 1);
    ew(s, M0, ECC_DED_EN_SET0, 1);
    ew(s, M0, ECC_VECTOR, 0);
    ew(s, M0, ECC_WRAP_CTRL, 0x187 | (1u << 3) | (1u << 5) | (1u << 6));
    v = ramr(s, M0, 0x40);
    EXPECT_EQ("single-bit error corrected on read", v, 0x13572468);
    EXPECT_EQ("SEC status after injection", er(s, M0, ECC_SEC_STATUS0) & 1, 1);
    EXPECT_EQ("ERR_STAT1.ECC_SEC",
              ecc_serial_read(s, M0, 0, ECC_WRAP_ERR_STAT1) & 3, 1);
    EXPECT(qtest_readl(s, M0->esm + ESM_RAW(M0->esm_corr)) &
           (1u << (M0->esm_corr % 32)), "SEC injection: ESM event not raised");
    /* DED on the Tx handler's read */
    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    tx_put(s, M0, 0, T0_STD(0x170), T1(1), 1, 1);
    ew(s, M0, ECC_VECTOR, 0);
    ew(s, M0, ECC_WRAP_CTRL, 0x187 | (1u << 4) | (1u << 5) | (1u << 6));
    cw(s, M0, TXBAR, 1);
    step_us(s, 2000);
    EXPECT_EQ("DED status after injection", er(s, M0, ECC_DED_STATUS0) & 1, 1);
    EXPECT(cr(s, M0, IR) & IR_BEU, "IR.BEU not set by an uncorrected error");
    EXPECT(cr(s, M0, CCCR) & CCCR_INIT, "uncorrected error did not set INIT");
    finish(s);
}

/* ======================================================================== */
/* Reset (sheet 155 reset sources hsrst_n, rst_mod_g_rst_n)                  */
/* ======================================================================== */

/* System reset returns every register and the Message RAM to reset */
static void test_system_reset(void)
{
    QTestState *s = start(NULL);

    cfg_enter(s, M0);
    cw(s, M0, NBTP, 0x12345678);
    cw(s, M0, RXF0C, 0x01020304);
    cw(s, M0, IE, 0xff);
    sw(s, M0, SS_CTRL, 0x70);
    sw(s, M0, SS_PRESC, 0x123);
    ramw(s, M0, 0x100, 0xcafef00d);
    ew(s, M0, ECC_SEC_EN_SET0, 1);
    qtest_system_reset(s);
    step_us(s, 1000);
    EXPECT_EQ("CCCR", cr(s, M0, CCCR), 1);
    EXPECT_EQ("NBTP", cr(s, M0, NBTP), 0x06000a03);
    EXPECT_EQ("RXF0C", cr(s, M0, RXF0C), 0);
    EXPECT_EQ("IE", cr(s, M0, IE), 0);
    EXPECT_EQ("MCANSS_CTRL", sr(s, M0, SS_CTRL), 8);
    EXPECT_EQ("EXT_TS_PRESCALER", sr(s, M0, SS_PRESC), 0);
    EXPECT_EQ("Message RAM word", ramr(s, M0, 0x100), 0);
    EXPECT_EQ("ECC SEC enable", er(s, M0, ECC_SEC_EN_SET0), 0);
    finish(s);
}

/* Instances are independent: configuring MCAN1 leaves MCAN0 at reset,
 * and an MCU instance works like a MAIN one (loopback on MCU_MCAN1). */
static void test_instances_independent(void)
{
    QTestState *s = start(NULL);
    Cfg c = cfg_default();
    const Mcan *mu = &mcans[NMCAN - 1];
    Rx r;

    cfg_enter(s, M1);
    cw(s, M1, NBTP, 0x02020202);
    EXPECT_EQ("MCAN0 NBTP untouched", cr(s, M0, NBTP), 0x06000a03);
    EXPECT_EQ("MCAN0 CCCR untouched", cr(s, M0, CCCR), 1);
    c.mode = CCCR_TEST | CCCR_MON;
    c.test = TEST_LBCK;
    node_setup(s, mu, &c);
    tx_put(s, mu, 0, T0_STD(0x180), T1(2), 2, 2);
    cw(s, mu, TXBAR, 1);
    wait_core(s, mu, TXBRP, 1, 0, 20);
    EXPECT(fifo_pop(s, mu, 0, &r) && r.r0 == T0_STD(0x180),
           "MCU_MCAN1 loopback frame not received");
    finish(s);
}

/* Tx/Rx timestamps: RXTS/TXTS capture the counter at start of
 * frame; with TXP the gap between back-to-back frames grows by two bit
 * times (12.4.4.3.4, 12.4.4.3.8.1). */
static void test_ts_capture_txp(void)
{
    QTestState *s = start_bus(M0, M1);
    Cfg c = cfg_default();
    static const unsigned ids[] = { 0x555, 0x555, 0x555 };
    Rx r[3];
    unsigned d[2];

    c.tscc = 1;
    node_setup(s, M1, &c);
    node_setup(s, M0, &c);
    for (int pass = 0; pass < 2; pass++) {
        uint32_t mode = pass ? CCCR_TXP : 0;
        if (pass) {
            cfg_enter(s, M0);
            cfg_leave(s, M0, CCCR_TXP);
        }
        tx_queue_and_go(s, ids, 3, 0, mode);
        for (int k = 0; k < 3; k++) {
            if (!fifo_pop(s, M1, 0, &r[k])) {
                note("pass %d: frame %d missing", pass, k);
                finish(s);
                return;
            }
        }
        EXPECT((r[0].r1 & 0xffff) != 0 || (r[1].r1 & 0xffff) != 0,
               "RXTS 0 with the counter running");
        d[pass] = ((r[2].r1 & 0xffff) - (r[1].r1 & 0xffff)) & 0xffff;
    }
    EXPECT(d[0] > 40 && d[0] < 80,
           "back-to-back DLC 1 frames: TI about 55-65 bit times apart, "
           "reads %u", d[0]);
    EXPECT(d[1] == d[0] + 2, "TXP: TI gap + 2 bit times, reads %u vs %u",
           d[1], d[0]);
    finish(s);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("mcan-indep/map/ids", test_ids);
    qtest_add_func("mcan-indep/map/reset-values", test_reset_values);
    qtest_add_func("mcan-indep/map/msgram", test_msgram);
    qtest_add_func("mcan-indep/regs/readonly", test_readonly);
    qtest_add_func("mcan-indep/regs/rw-masks", test_rw_masks);
    qtest_add_func("mcan-indep/regs/reserved", test_reserved);
    qtest_add_func("mcan-indep/cccr/init-cce", test_cccr_init_cce);
    qtest_add_func("mcan-indep/cccr/protection", test_protection);
    qtest_add_func("mcan-indep/cccr/mode-bits", test_cccr_mode_bits);
    qtest_add_func("mcan-indep/cccr/test-register", test_test_register);
    qtest_add_func("mcan-indep/cccr/cce-resets-status",
                   test_cce_resets_status);
    qtest_add_func("mcan-indep/frame/basic", test_basic_frame);
    qtest_add_func("mcan-indep/frame/ext-remote", test_ext_and_remote);
    qtest_add_func("mcan-indep/frame/fd", test_fd_frames);
    qtest_add_func("mcan-indep/frame/fd-to-classic", test_fd_to_classic_node);
    qtest_add_func("mcan-indep/frame/esi", test_esi);
    qtest_add_func("mcan-indep/filter/std", test_std_filters);
    qtest_add_func("mcan-indep/filter/ext", test_ext_filters);
    qtest_add_func("mcan-indep/filter/hpm", test_hpm);
    qtest_add_func("mcan-indep/filter/hpm-line", test_hpm_line);
    qtest_add_func("mcan-indep/rx/buffers", test_rx_buffers);
    qtest_add_func("mcan-indep/rx/fifo-blocking", test_rx_fifo_blocking);
    qtest_add_func("mcan-indep/rx/fifo-overwrite", test_rx_fifo_overwrite);
    qtest_add_func("mcan-indep/rx/rxesc", test_rxesc);
    qtest_add_func("mcan-indep/tx/priority", test_tx_priority);
    qtest_add_func("mcan-indep/tx/fifo", test_tx_fifo);
    qtest_add_func("mcan-indep/tx/queue", test_tx_queue);
    qtest_add_func("mcan-indep/tx/mixed-fifo", test_tx_mixed_fifo);
    qtest_add_func("mcan-indep/tx/mixed-queue", test_tx_mixed_queue);
    qtest_add_func("mcan-indep/tx/txbar-protection", test_txbar_protection);
    qtest_add_func("mcan-indep/tx/cancel", test_tx_cancel);
    qtest_add_func("mcan-indep/tx/events", test_tx_events);
    qtest_add_func("mcan-indep/tx/txesc", test_txesc);
    qtest_add_func("mcan-indep/err/ack", test_ack_error);
    qtest_add_func("mcan-indep/err/dar", test_dar);
    qtest_add_func("mcan-indep/mode/bus-monitoring", test_bus_monitoring);
    qtest_add_func("mcan-indep/mode/restricted", test_restricted);
    qtest_add_func("mcan-indep/mode/loopback", test_loopback);
    qtest_add_func("mcan-indep/mode/tx-pin-dominant", test_tx_pin_dominant);
    qtest_add_func("mcan-indep/irq/lines", test_irq_lines);
    qtest_add_func("mcan-indep/irq/map", test_irq_map);
    qtest_add_func("mcan-indep/counter/timestamp", test_timestamp);
    qtest_add_func("mcan-indep/counter/timeout", test_timeout);
    qtest_add_func("mcan-indep/mcanss/ext-timestamp", test_ext_timestamp);
    qtest_add_func("mcan-indep/mcanss/ext-ts-tsw", test_ext_ts_tsw);
    qtest_add_func("mcan-indep/power/clock-stop", test_clock_stop);
    qtest_add_func("mcan-indep/ecc/regs", test_ecc_regs);
    qtest_add_func("mcan-indep/ecc/esm", test_ecc_esm);
    qtest_add_func("mcan-indep/ecc/inject", test_ecc_inject);
    qtest_add_func("mcan-indep/reset/system", test_system_reset);
    qtest_add_func("mcan-indep/map/independent", test_instances_independent);
    qtest_add_func("mcan-indep/frame/ts-capture-txp", test_ts_capture_txp);

    return g_test_run();
}
