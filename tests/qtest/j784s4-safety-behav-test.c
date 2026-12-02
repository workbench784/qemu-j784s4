/*
 * QTest: J784S4 safety-area behaviours not shown elsewhere.
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.10.2.3.3 and
 * Table 12-508 (ESM error pin and reset), 5.3 (MAIN warm reset and
 * power-on reset, CTRLMMR_WKUP MAIN_WARM_RST_CTRL / POR_RST_CTRL /
 * MCU_WARM_RST_CTRL), 12.10.1.2.1 with Figures 12-567 / 12-568 (DCC
 * clock not present), 5.4.3 Table 5-35 (DCC clock inputs), the appendix
 * interrupt sheets (DCC error levels to the ESMs), TRM 2.1 / 2.2 memory
 * maps and register workbook J784S4_Registers_Public_20250808 sheets 161,
 * 162, 223, 224, 225 (on-chip RAMs and their ECC aggregators), 237 and
 * 238 (SEC_MMR), 78 (WKUP_DDPA0), TRM 12.10.6.2.3 / 12.10.6.3.1 (serial
 * read, ECC wrapper REV), and TRM 5.3.1 Figure 5-8, 5.5.14.3 and Table
 * 12-509 (the ESMs' error pins SOC_SAFETY_ERRORn / MCU_SAFETY_ERRORn).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

/* ESM (sheets 115-117) */
#define ESM0            0x00700000ULL
#define MCU_ESM0        0x40800000ULL
#define ESM_EN          0x08
#define ESM_PIN_CTRL    0x40
#define ESM_PIN_STS     0x44
#define ESM_PIN_CNTR_PRE 0x4c
#define ESM_RAW(j)      (0x400 + (j) * 0x20)
#define ESM_PEN_SET(j)  (0x414 + (j) * 0x20)
#define PIN_KEY_CLEAR   0x5

/* CTRLMMR_WKUP (sheet 76) reset controls */
#define WKUP_CTRL       0x43000000ULL
#define POR_RST_CTRL    (WKUP_CTRL + 0x18170)
#define MAIN_WARM_RST   (WKUP_CTRL + 0x18174)
#define MCU_WARM_RST    (WKUP_CTRL + 0x1817c)
#define SW_RST_6        0x00060000      /* 4'b0110 in bits 19:16 */

/* DCC (sheet 77) */
#define DCC0            0x00800000ULL
#define MCU_DCC0        0x40100000ULL
#define DCC_GCTRL       0x00
#define DCC_CNTSEED0    0x08
#define DCC_VALIDSEED0  0x0c
#define DCC_CNTSEED1    0x10
#define DCC_STATUS      0x14
#define DCC_CNT0        0x18
#define DCC_VALID0      0x1c
#define DCC_CNT1        0x20
#define DCC_CLKSRC1     0x24
#define DCC_CLKSRC0     0x28
#define DCC_ERRFLG      (1u << 0)
/* DONEENA A, SINGLESHOT 5 (continuous), ERRENA A, DCCENA A */
#define DCC_GO          0xa5aa

/* ECC aggregator (sheets 161, 162, 224, 225) */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_STATUS   0x040
#define EA_SEC_EN_SET   0x080
#define EA_SEC_EN_CLR   0x0c0
#define EA_DED_STATUS   0x140
#define EA_DED_EN_SET   0x180
#define EA_DED_EN_CLR   0x1c0
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)
#define EP_REV          0x10
#define WRAP_REV        0x66a49a02u     /* TRM 12.10.6.3.1 */

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

static bool pin_active(QTestState *qts, uint64_t esm)
{
    return !(rd(qts, esm + ESM_PIN_STS) & 1);   /* VAL: the pin level */
}

/* An event with pin influence asserts @esm's error pin (12.10.2.3.3) */
static void esm_assert_pin(QTestState *qts, uint64_t esm)
{
    wr(qts, esm + ESM_PIN_CNTR_PRE, 125);       /* a short interval */
    wr(qts, esm + ESM_PEN_SET(0), 1u << 5);
    wr(qts, esm + ESM_EN, 0xf);
    wr(qts, esm + ESM_RAW(0), 1u << 5);
    g_assert_true(pin_active(qts, esm));
    qtest_clock_step(qts, 100 * 1000);          /* the interval is over */
}

/*
 * B-ESM-25: a warm reset leaves the error pin as it was; its logic is
 * reset by a POR alone (TRM 12.10.2.3.3).
 * Table 12-508: after a warm reset with the error asserted the pin stays
 * low and KEY reads 0 (normal mode); after POR the pin is high. A MAIN
 * warm reset (SW_MAIN_WARMRST) on ESM0: the pin stays asserted while the
 * registers are back at their reset (the event and its pin enable are
 * gone), and a CLEAR then releases it. A MAIN power-on reset
 * (SW_MAIN_POR) with the pin asserted leaves it high.
 */
static void test_esm_main_warm_reset(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_false(pin_active(qts, ESM0));      /* after POR: high */
    esm_assert_pin(qts, ESM0);
    wr(qts, MAIN_WARM_RST, SW_RST_6);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)), ==, 0);
    g_assert_cmphex(rd(qts, ESM0 + ESM_PEN_SET(0)), ==, 0);
    g_assert_cmphex(rd(qts, ESM0 + ESM_PIN_CTRL) & 0xf, ==, 0);
    g_assert_true(pin_active(qts, ESM0));       /* unchanged */
    qtest_clock_step(qts, 100 * 1000);
    g_assert_true(pin_active(qts, ESM0));       /* until a CLEAR */
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts, ESM0));

    /* the error pin logic is reset by a POR */
    esm_assert_pin(qts, ESM0);
    wr(qts, POR_RST_CTRL, SW_RST_6);
    qtest_clock_step(qts, 1000);
    g_assert_false(pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * B-ESM-25 on the device warm reset (SW_MCU_WARMRST, TRM 5.3): ESM0's and
 * MCU_ESM0's pins asserted before it stay asserted after it, the
 * registers are back at reset; a CLEAR releases each.
 */
static void test_esm_mcu_warm_reset(void)
{
    QTestState *qts = qtest_init(MACHINE);
    QDict *ev;

    esm_assert_pin(qts, ESM0);
    esm_assert_pin(qts, MCU_ESM0);
    wr(qts, MCU_WARM_RST, SW_RST_6);
    ev = qtest_qmp_eventwait_ref(qts, "RESET");
    qobject_unref(ev);
    for (int i = 0; i < 2; i++) {
        uint64_t esm = i ? MCU_ESM0 : ESM0;

        g_test_message("%s", i ? "MCU_ESM0" : "ESM0");
        g_assert_cmphex(rd(qts, esm + ESM_RAW(0)), ==, 0);
        g_assert_cmphex(rd(qts, esm + ESM_PEN_SET(0)), ==, 0);
        g_assert_cmphex(rd(qts, esm + ESM_PIN_CTRL) & 0xf, ==, 0);
        g_assert_true(pin_active(qts, esm));
        wr(qts, esm + ESM_PIN_CTRL, PIN_KEY_CLEAR);
        g_assert_false(pin_active(qts, esm));
    }
    qtest_quit(qts);
}

static void set_hfosc0_stopped(QTestState *qts, bool stopped)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', "
                         "'property': 'hfosc0-stopped', 'value': %i } }",
                         stopped);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static bool esm_raw_bit(QTestState *qts, uint64_t esm, int ev)
{
    return rd(qts, esm + ESM_RAW(ev / 32)) & (1u << (ev % 32));
}

/*
 * B-DCC-16, Clock0 not present (TRM 12.10.1.2.1, Figure 12-568): MCU_DCC0
 * counts HFOSC_0 (DCC_CLKSRC0 0) against LFOSC, 32768 Hz (DCC_CLKSRC1 7;
 * Table 5-35). With the board's HFOSC0 stopped COUNT0 and VALID0 do not
 * count; counter 1 runs out (33 cycles, about 1 ms) before COUNT0 reaches
 * 0: an error, the counters stop. MCU_DCC0's error level is MCU_ESM0
 * event 86 (appendix).
 */
static void test_dcc_clock0_absent(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = MCU_DCC0;

    set_hfosc0_stopped(qts, true);
    wr(qts, b + DCC_CLKSRC0, 0xa000);
    wr(qts, b + DCC_CLKSRC1, 0xa007);
    wr(qts, b + DCC_CNTSEED0, 1000);
    wr(qts, b + DCC_VALIDSEED0, 100);
    wr(qts, b + DCC_CNTSEED1, 33);
    g_assert_false(esm_raw_bit(qts, MCU_ESM0, 86));
    wr(qts, b + DCC_GCTRL, DCC_GO);
    qtest_clock_step(qts, 500 * 1000);
    g_assert_cmphex(rd(qts, b + DCC_STATUS) & DCC_ERRFLG, ==, 0);
    qtest_clock_step(qts, 2500 * 1000);
    g_assert_cmphex(rd(qts, b + DCC_STATUS) & DCC_ERRFLG, ==, DCC_ERRFLG);
    g_assert_cmpuint(rd(qts, b + DCC_CNT0), ==, 1000);
    g_assert_cmpuint(rd(qts, b + DCC_VALID0), ==, 100);
    g_assert_cmpuint(rd(qts, b + DCC_CNT1), ==, 0);
    g_assert_true(esm_raw_bit(qts, MCU_ESM0, 86));
    /* the counters stay stopped */
    qtest_clock_step(qts, 3000 * 1000);
    g_assert_cmpuint(rd(qts, b + DCC_CNT0), ==, 1000);
    g_assert_cmpuint(rd(qts, b + DCC_VALID0), ==, 100);
    qtest_quit(qts);
}

/*
 * B-DCC-16, Clock1 not present (Figure 12-567): DCC0 counts CLK_12M_RC
 * (DCC_CLKSRC0 2) against HFOSC_0 (DCC_CLKSRC1 5; Table 5-35), HFOSC0
 * stopped: COUNT0 (12000, 1 ms) and VALID0 (1200, 0.1 ms) run out while
 * counter 1 does not count: an error at the end of the VALID0 window,
 * COUNT1 still at its seed. DCC0's error level is ESM0 event 104.
 */
static void test_dcc_clock1_absent(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = DCC0;

    set_hfosc0_stopped(qts, true);
    wr(qts, b + DCC_CLKSRC0, 0xa002);
    wr(qts, b + DCC_CLKSRC1, 0xa005);
    wr(qts, b + DCC_CNTSEED0, 12000);
    wr(qts, b + DCC_VALIDSEED0, 1200);
    wr(qts, b + DCC_CNTSEED1, 20000);
    g_assert_false(esm_raw_bit(qts, ESM0, 104));
    wr(qts, b + DCC_GCTRL, DCC_GO);
    qtest_clock_step(qts, 900 * 1000);
    g_assert_cmphex(rd(qts, b + DCC_STATUS) & DCC_ERRFLG, ==, 0);
    qtest_clock_step(qts, 2100 * 1000);
    g_assert_cmphex(rd(qts, b + DCC_STATUS) & DCC_ERRFLG, ==, DCC_ERRFLG);
    g_assert_cmpuint(rd(qts, b + DCC_CNT0), ==, 0);
    g_assert_cmpuint(rd(qts, b + DCC_VALID0), ==, 0);
    g_assert_cmpuint(rd(qts, b + DCC_CNT1), ==, 20000);
    g_assert_true(esm_raw_bit(qts, ESM0, 104));
    qtest_quit(qts);
}

/*
 * the on-chip RAMs at their TRM 2.1/2.2 bases and
 * sizes, R/W words, reset 0 (sheets 161, 223, 224, 225 RAM_REG[_j]):
 * MCU_MSRAM_1MB0 0x41C00000 1 MB, MCU_PSRAM0 0x40280000 512 B (j 0-127),
 * PSRAM2KECC0 0x0 2 KB (j 0-511), PSRAMECC0 0x200000 1 KB (j 0-255).
 */
static void test_rams(void)
{
    static const struct {
        const char *name;
        uint64_t base, size;
    } ram[] = {
        { "MCU_MSRAM_1MB0", 0x41c00000ULL, 1 * MiB },
        { "MCU_PSRAM0", 0x40280000ULL, 512 },
        { "PSRAM2KECC0", 0x00000000ULL, 2 * KiB },
        { "PSRAMECC0", 0x00200000ULL, 1 * KiB },
    };
    QTestState *qts = qtest_init(MACHINE);

    for (int i = 0; i < ARRAY_SIZE(ram); i++) {
        uint64_t first = ram[i].base, last = ram[i].base + ram[i].size - 4;

        g_test_message("%s", ram[i].name);
        g_assert_cmphex(rd(qts, first), ==, 0);
        g_assert_cmphex(rd(qts, first + ram[i].size / 2), ==, 0);
        g_assert_cmphex(rd(qts, last), ==, 0);
        wr(qts, first, 0xa5c30f01 + i);
        wr(qts, last, 0x5a3cf0fe - i);
        qtest_writeb(qts, first + ram[i].size / 2 + 1, 0x7e);
        g_assert_cmphex(rd(qts, first), ==, 0xa5c30f01 + i);
        g_assert_cmphex(rd(qts, last), ==, 0x5a3cf0fe - i);
        g_assert_cmphex(rd(qts, first + ram[i].size / 2), ==, 0x7e00);
    }
    qtest_quit(qts);
}

static bool svbus_read(QTestState *qts, uint64_t b, uint32_t ep,
                       uint32_t off, uint32_t *val)
{
    wr(qts, b + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        if (rd(qts, b + EA_VECTOR) & VEC_DONE) {
            *val = rd(qts, b + off);
            return true;
        }
        qtest_clock_step(qts, 1000);
    }
    return false;
}

/*
 * the aggregators of the on-chip RAMs (sheets 161, 162,
 * 224, 225): REV, STAT (NUM_RAMS 3) and the other reset values; VECTOR's
 * R/W fields (ECC_VECTOR 10:0, RD_SVBUS_ADDRESS 23:16), a serial read of
 * the RAM endpoint's ECC_WRAP_REV through RD_SVBUS / RD_SVBUS_DONE and the
 * RESERVED_SVBUS window, DONE cleared by any write; SEC/DED STATUS_REG0
 * R/W1TS, ENABLE_SET (R/W1TS) / ENABLE_CLR (R/W1TC) one state, 3
 * endpoint bits; AGGR_ENABLE_SET/CLR (PARITY 0, TIMEOUT 1) one state;
 * AGGR_STATUS_SET (R/WI) / AGGR_STATUS_CLR (R/WD): 2-bit PARITY (1:0) and
 * TIMEOUT (3:2) counts that a write increments / decrements. The RAM
 * endpoint: 0 (RAMECC0) on MSRAM, 1 (SRAM) on the PSRAMs.
 */
static void test_ecc_aggr(void)
{
    static const struct {
        const char *name;
        uint64_t base;
        uint32_t rev, ram;
    } ag[] = {
        { "MCU_MSRAM_1MB0", 0x4070b000ULL, 0x66a02a01, 0 },
        { "MSRAM_512K0", 0x02a2f000ULL, 0x66a03a01, 0 },
        { "MSRAM_512K1", 0x02afc000ULL, 0x66a03a01, 0 },
        { "MSRAM_512K2", 0x02aff000ULL, 0x66a03a01, 0 },
        { "PSRAM2KECC0", 0x00c01000ULL, 0x66a03a01, 1 },
        { "PSRAMECC0", 0x00c00000ULL, 0x66a03a01, 1 },
    };
    QTestState *qts = qtest_init(MACHINE);

    for (int i = 0; i < ARRAY_SIZE(ag); i++) {
        uint64_t b = ag[i].base;
        uint32_t v = 0;

        g_test_message("%s @0x%" PRIx64, ag[i].name, b);
        g_assert_cmphex(rd(qts, b + EA_REV), ==, ag[i].rev);
        g_assert_cmphex(rd(qts, b + EA_STAT), ==, 3);
        g_assert_cmphex(rd(qts, b + EA_VECTOR), ==, 0);
        for (uint32_t o = EA_SEC_STATUS; o <= EA_DED_EN_CLR; o += 0x40) {
            g_assert_cmphex(rd(qts, b + o), ==, 0);
        }
        for (uint32_t o = EA_AGGR_EN_SET; o <= EA_AGGR_ST_CLR; o += 4) {
            g_assert_cmphex(rd(qts, b + o), ==, 0);
        }

        /* VECTOR */
        wr(qts, b + EA_VECTOR, 0xffffffff & ~VEC_RD);
        g_assert_cmphex(rd(qts, b + EA_VECTOR), ==, 0x00ff07ff);
        wr(qts, b + EA_VECTOR, 0);
        g_assert_cmphex(rd(qts, b + EA_VECTOR), ==, 0);
        g_assert_true(svbus_read(qts, b, ag[i].ram, EP_REV, &v));
        g_assert_cmphex(v, ==, WRAP_REV);
        wr(qts, b + EA_VECTOR, ag[i].ram);
        g_assert_cmphex(rd(qts, b + EA_VECTOR), ==, ag[i].ram);

        /* SEC / DED enables and status */
        for (int k = 0; k < 2; k++) {
            uint32_t d = k ? 0x100 : 0;

            wr(qts, b + EA_SEC_EN_SET + d, 0xffffffff);
            g_assert_cmphex(rd(qts, b + EA_SEC_EN_SET + d), ==, 7);
            g_assert_cmphex(rd(qts, b + EA_SEC_EN_CLR + d), ==, 7);
            wr(qts, b + EA_SEC_EN_CLR + d, 2);
            g_assert_cmphex(rd(qts, b + EA_SEC_EN_SET + d), ==, 5);
            g_assert_cmphex(rd(qts, b + EA_SEC_EN_CLR + d), ==, 5);
            wr(qts, b + EA_SEC_EN_CLR + d, 0xffffffff);
            g_assert_cmphex(rd(qts, b + EA_SEC_EN_SET + d), ==, 0);
            wr(qts, b + EA_SEC_STATUS + d, 1u << ag[i].ram);
            g_assert_cmphex(rd(qts, b + EA_SEC_STATUS + d), ==,
                            1u << ag[i].ram);
            wr(qts, b + EA_SEC_STATUS + d, 0);
            g_assert_cmphex(rd(qts, b + EA_SEC_STATUS + d), ==,
                            1u << ag[i].ram);
        }

        /* AGGR_ENABLE */
        wr(qts, b + EA_AGGR_EN_SET, 0xffffffff);
        g_assert_cmphex(rd(qts, b + EA_AGGR_EN_SET), ==, 3);
        g_assert_cmphex(rd(qts, b + EA_AGGR_EN_CLR), ==, 3);
        wr(qts, b + EA_AGGR_EN_CLR, 1);
        g_assert_cmphex(rd(qts, b + EA_AGGR_EN_SET), ==, 2);
        g_assert_cmphex(rd(qts, b + EA_AGGR_EN_CLR), ==, 2);
        wr(qts, b + EA_AGGR_EN_CLR, 2);
        g_assert_cmphex(rd(qts, b + EA_AGGR_EN_SET), ==, 0);

        /* AGGR_STATUS: 2-bit counters */
        wr(qts, b + EA_AGGR_ST_SET, 1);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_SET), ==, 1);
        wr(qts, b + EA_AGGR_ST_SET, 1);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_SET), ==, 2);
        wr(qts, b + EA_AGGR_ST_SET, 4);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_SET), ==, 6);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_CLR), ==, 6);
        wr(qts, b + EA_AGGR_ST_CLR, 1);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_SET), ==, 5);
        wr(qts, b + EA_AGGR_ST_CLR, 5);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_SET), ==, 0);
        g_assert_cmphex(rd(qts, b + EA_AGGR_ST_CLR), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * A hard check: TRM 12.10.6.3.13 ECC_CBASS_ERR_STAT2
 * ERR_BIT is "always valid for EDC single bit corrected errors". On
 * dom0_ecc_aggr20 (0x02AE0000, sheet 95), endpoint 14 group 1 is an EDC
 * checker (appendix sheet 9): a FORCE_SE injection of bit 5 (12.10.6.2.6,
 * ECC_CBASS_ERR_CTRL1 ECC_BIT1 24:16, ECC_GRP 15:0) is a corrected error,
 * ERR_STAT1 INJ_COR_PEND 1 and ERR_GRP 1, and ERR_BIT reads 5.
 */
static void test_eccaggr_err_bit(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = 0x02ae0000ULL;
    uint32_t v = 0;

    wr(qts, b + EA_VECTOR, 14);
    wr(qts, b + 0x14, 0x2);                     /* ECC_CBASS_CTRL ECC_CHECK */
    wr(qts, b + 0x18, (5u << 16) | 1);          /* ECC_BIT1 5, group 1 */
    wr(qts, b + 0x14, 0x2 | (1u << 3));         /* FORCE_SE */
    g_assert_true(svbus_read(qts, b, 14, 0x20, &v));
    g_assert_cmphex((v >> 4) & 3, ==, 1);       /* INJ_COR_PEND */
    g_assert_cmphex(v >> 16, ==, 1);            /* ERR_GRP */
    g_assert_true(svbus_read(qts, b, 14, 0x24, &v));
    g_assert_cmphex(v & 0xffff, ==, 5);         /* ERR_BIT */
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & (1u << 14), ==, 1u << 14);
    qtest_quit(qts);
}

/*
 * CLSTR0_DEF of the MCU cluster (sheet 237,
 * 2FF10h: two cores, not a DSP, an R5), its cores' COREm_CFG (880h) and
 * BOOTVECT_LO/HI (41800000h / 0h) at reset, and CLSTRn_PMCTRL / CLSTRn_PMSTAT (sheets 237,
 * 238: R, 0h, "Not used for Pulsar / C66") of the MCU cluster and the
 * three MAIN clusters: read 0, a write changes nothing.
 */
static void test_secmmr_cluster(void)
{
    static const uint64_t clstr[] = {
        0x45a50000ULL, 0x45a40000ULL, 0x45a41000ULL, 0x45a42000ULL,
    };
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(rd(qts, 0x45a50000ULL + 0x20), ==, 0x2ff10);
    /* MCU cluster cores: COREm_CFG 880h, BOOTVECT_LO 41800000h, _HI 0 */
    for (int k = 0; k < 2; k++) {
        uint64_t core = 0x45a50100ULL + 0x80 * k;

        g_assert_cmphex(rd(qts, core), ==, 0x880);
        g_assert_cmphex(rd(qts, core + 0x10), ==, 0x41800000);
        g_assert_cmphex(rd(qts, core + 0x14), ==, 0);
    }
    for (int c = 0; c < ARRAY_SIZE(clstr); c++) {
        for (uint32_t o = 0x80; o <= 0x90; o += 0x10) {
            g_test_message("0x%" PRIx64, clstr[c] + o);
            g_assert_cmphex(rd(qts, clstr[c] + o), ==, 0);
            wr(qts, clstr[c] + o, 0xffffffff);
            g_assert_cmphex(rd(qts, clstr[c] + o), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * workbook sheet 78, WKUP_DDPA0 at 0x42060000:
 * - DEBUGSS_<kind>_REQ_SET (R/W1TS) reads the raw interrupt flag of each
 *   of the 32 power-AP ports, a 1 written sets it, a 0 does nothing;
 *   DEBUGSS_<kind>_REQ_CLR (R/W1TC) reads the same flags masked by
 *   DDPA_INT_EN_SET/CLR, a 1 written clears the flag; the four kinds
 *   INHIBITSLEEP, FORCEACTIVE, BLOCKRESET, ASSERTRESET have their own;
 * - DDPA_INT_EN_SET / DDPA_INT_EN_CLR set to 1 / to 0 "the bit contents
 *   of DDPA_INT_EN_SET/CLR": one enable per port;
 * - DEBUGSS_INHIBITSLEEP / FORCEACTIVE ACK_SET (R/W1TS) sets the
 *   acknowledgement, ACK_CLR (R/W1TC) clears it; BLOCKRESET and
 *   ASSERTRESET have none (A4h-C4h and D4h-F4h: STAT, REQ_SET, REQ_CLR);
 * - PSC_<kind>_SET_j / PSC_<kind>_CLR_j (j 0-1, 64 PSC ports) set to 1 /
 *   to 0 "the bit contents of PSC_<kind>_SET/CLR";
 * - BYPASS_OVERRIDE: PORT bit 0 R/W, 31:1 reserved (NONE, 0h);
 * - every register 0h at reset (reset source rstn_mod_g_rst_n) but
 *   REVISION_REG 6A200100h, again after a power-on reset.
 * REQ_STAT is the level of the Power-AP's request inputs: 0 with no
 * debugger attached. Not checked: what a debugger's request does (REQ_STAT,
 * the flag it raises) and what the PSC answers in PSC_<kind>_STAT_j.
 */
#define DDPA            0x42060000ULL
#define DDPA_BYPASS     0x244
#define DDPA_INT_EN_SET 0x248
#define DDPA_INT_EN_CLR 0x258

static const struct {
    uint32_t stat, set, clr, ack;
} ddpa_dbg[] = {
    { 0x04, 0x14, 0x24, 0x34 },         /* INHIBITSLEEP */
    { 0x54, 0x64, 0x74, 0x84 },         /* FORCEACTIVE */
    { 0xa4, 0xb4, 0xc4, 0 },            /* BLOCKRESET: no ACK */
    { 0xd4, 0xe4, 0xf4, 0 },            /* ASSERTRESET: no ACK */
};

static const struct {
    uint32_t set, clr, stat;
} ddpa_psc[] = {
    { 0x104, 0x124, 0x144 },            /* INHIBITSLEEP */
    { 0x164, 0x184, 0x1a4 },            /* FORCEACTIVE */
    { 0x1c4, 0x1e4, 0 },                /* BLOCKRESET: no STAT */
    { 0x204, 0x224, 0 },                /* ASSERTRESET: no STAT */
};

/* every register of sheet 78 but REVISION_REG reads its reset 0h */
static void ddpa_check_reset(QTestState *qts)
{
    g_assert_cmphex(rd(qts, DDPA), ==, 0x6a200100);
    for (int i = 0; i < ARRAY_SIZE(ddpa_dbg); i++) {
        g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[i].stat), ==, 0);
        g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[i].set), ==, 0);
        g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[i].clr), ==, 0);
        if (ddpa_dbg[i].ack) {
            g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[i].ack), ==, 0);
            g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[i].ack + 0x10), ==, 0);
        }
        for (int j = 0; j < 2; j++) {
            g_assert_cmphex(rd(qts, DDPA + ddpa_psc[i].set + 4 * j), ==, 0);
            g_assert_cmphex(rd(qts, DDPA + ddpa_psc[i].clr + 4 * j), ==, 0);
            if (ddpa_psc[i].stat) {
                g_assert_cmphex(rd(qts, DDPA + ddpa_psc[i].stat + 4 * j),
                                ==, 0);
            }
        }
    }
    g_assert_cmphex(rd(qts, DDPA + DDPA_BYPASS), ==, 0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_SET), ==, 0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_CLR), ==, 0);
}

static void test_ddpa(void)
{
    QTestState *qts = qtest_init(MACHINE);

    ddpa_check_reset(qts);

    /* INT_EN_SET / INT_EN_CLR: one enable per port, ports 8-11 on */
    wr(qts, DDPA + DDPA_INT_EN_SET, 0x00000ff0);
    wr(qts, DDPA + DDPA_INT_EN_SET, 0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_SET), ==, 0xff0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_CLR), ==, 0xff0);
    wr(qts, DDPA + DDPA_INT_EN_CLR, 0x000000f0);
    wr(qts, DDPA + DDPA_INT_EN_CLR, 0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_SET), ==, 0xf00);
    g_assert_cmphex(rd(qts, DDPA + DDPA_INT_EN_CLR), ==, 0xf00);

    /* REQ_SET raw, REQ_CLR masked; each kind its own flags */
    for (int i = 0; i < ARRAY_SIZE(ddpa_dbg); i++) {
        uint64_t set = DDPA + ddpa_dbg[i].set, clr = DDPA + ddpa_dbg[i].clr;
        uint32_t f = 0x80000301u | (0x10000u << i);

        g_assert_cmphex(rd(qts, set), ==, 0);
        wr(qts, set, f);
        wr(qts, set, 0);
        g_assert_cmphex(rd(qts, set), ==, f);
        g_assert_cmphex(rd(qts, clr), ==, 0x300);
        g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[i].stat), ==, 0);
        wr(qts, clr, 0x80000101u);              /* ports 0, 8, 31 */
        wr(qts, clr, 0);
        g_assert_cmphex(rd(qts, set), ==, 0x200 | (0x10000u << i));
        g_assert_cmphex(rd(qts, clr), ==, 0x200);
    }
    /* the enable masks the CLR view only; a masked flag still clears */
    wr(qts, DDPA + DDPA_INT_EN_CLR, 0x200);
    wr(qts, DDPA + DDPA_INT_EN_SET, 0x10000);
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[0].set), ==, 0x10200);
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[0].clr), ==, 0x10000);
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[1].clr), ==, 0);
    wr(qts, DDPA + ddpa_dbg[0].clr, 0x200);
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[0].set), ==, 0x10000);
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[1].set), ==, 0x20200);

    /* ACK_SET sets the acknowledgement, ACK_CLR clears it */
    for (int i = 0; i < 2; i++) {
        uint64_t ack = DDPA + ddpa_dbg[i].ack;

        g_assert_cmphex(rd(qts, ack), ==, 0);
        wr(qts, ack, 0x00018001);
        wr(qts, ack, 0);
        g_assert_cmphex(rd(qts, ack), ==, 0x18001);
        wr(qts, ack + 0x10, 0x00008000);
        wr(qts, ack + 0x10, 0);
        g_assert_cmphex(rd(qts, ack), ==, 0x10001);
    }
    /* ... apart from the request flags */
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[0].set), ==, 0x10000);
    g_assert_cmphex(rd(qts, DDPA + ddpa_dbg[1].set), ==, 0x20200);

    /* PSC_<kind>_SET_j / CLR_j: one state per word, per kind */
    for (int i = 0; i < ARRAY_SIZE(ddpa_psc); i++) {
        for (int j = 0; j < 2; j++) {
            uint64_t s = DDPA + ddpa_psc[i].set + 4 * j;
            uint64_t c = DDPA + ddpa_psc[i].clr + 4 * j;
            uint32_t v = (0x11u << (8 * j)) | (1u << (24 + i)) | 0x80000000u;

            g_assert_cmphex(rd(qts, s), ==, 0);
            wr(qts, s, v);
            wr(qts, s, 0);
            g_assert_cmphex(rd(qts, s), ==, v);
            g_assert_cmphex(rd(qts, c), ==, v);
            wr(qts, c, 0x80000000u | (1u << (8 * j)));
            wr(qts, c, 0);
            g_assert_cmphex(rd(qts, s), ==, (0x10u << (8 * j)) |
                                            (1u << (24 + i)));
            g_assert_cmphex(rd(qts, c), ==, (0x10u << (8 * j)) |
                                            (1u << (24 + i)));
        }
        g_assert_cmphex(rd(qts, DDPA + ddpa_psc[i].set), ==,
                        0x10 | (1u << (24 + i)));
    }

    /* BYPASS_OVERRIDE: bit 0 only */
    wr(qts, DDPA + DDPA_BYPASS, 0xffffffff);
    g_assert_cmphex(rd(qts, DDPA + DDPA_BYPASS), ==, 1);
    wr(qts, DDPA + DDPA_BYPASS, 0);
    g_assert_cmphex(rd(qts, DDPA + DDPA_BYPASS), ==, 0);
    wr(qts, DDPA + DDPA_BYPASS, 1);

    /* a power-on reset: back to TI's reset values */
    qtest_system_reset(qts);
    ddpa_check_reset(qts);
    qtest_quit(qts);
}

/*
 * TRM 5.3.1 Figure 5-8; 5.5.14.3, Figure 5-25: ESM0's
 * error pin is SOC_SAFETY_ERRORn; WKUP_ESM0's is MCU_SAFETY_ERRORn, which
 * also carries MCU_ESM0's error (MCU_ESM0's ERR_O is a WKUP_ESM0 event,
 * not a pin of its own). The pins are active low. TRM Table 12-509:
 * PIN_CTRL KEY Ah forces the error pin active from idle, KEY written back
 * to normal (0h) returns it to idle.
 */
#define WKUP_ESM0       0x42080000ULL
#define PIN_KEY_FORCE   0xa
#define SOC_PATH        "/machine/soc"

static void test_esm_safety_pins(void)
{
    QTestState *qts = qtest_init(MACHINE);

    /* SOC_SAFETY_ERRORn: ESM0's pin, not MCU_ESM0's or WKUP_ESM0's */
    qtest_irq_intercept_out_named(qts, SOC_PATH, "soc-safety-errorn");
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    wr(qts, ESM0 + ESM_PIN_CTRL, 0);
    g_assert_true(qtest_get_irq(qts, 0));       /* idle: high */
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    g_assert_false(qtest_get_irq(qts, 0));      /* error: low */
    wr(qts, ESM0 + ESM_PIN_CTRL, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, WKUP_ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    wr(qts, MCU_ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    qtest_quit(qts);

    /* MCU_SAFETY_ERRORn: WKUP_ESM0's pin, MCU_ESM0's through it */
    qts = qtest_init(MACHINE);
    qtest_irq_intercept_out_named(qts, SOC_PATH, "mcu-safety-errorn");
    wr(qts, WKUP_ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    wr(qts, WKUP_ESM0 + ESM_PIN_CTRL, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, WKUP_ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, WKUP_ESM0 + ESM_PIN_CTRL, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    g_assert_true(qtest_get_irq(qts, 0));       /* not ESM0's pin */
    wr(qts, ESM0 + ESM_PIN_CTRL, 0);
    /* WKUP_ESM0 event 63 (MCU_ESM0's ERR_O, TI's dtb) with pin influence */
    wr(qts, WKUP_ESM0 + ESM_PEN_SET(1), 1u << 31);
    wr(qts, WKUP_ESM0 + ESM_EN, 0xf);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, MCU_ESM0 + ESM_PIN_CTRL, PIN_KEY_FORCE);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2 (TRM 12.10.2.3, 12.10.2.3.1.2.2,
 * 12.10.2.3.1.3.1, 12.10.2.3.1.3.2, 12.10.2.3.2, 12.10.2.3.3), on ESM0
 * with its event input lines driven from the test:
 * - a level event input is active high: a high line sets RAW_j; with the
 *   event at high priority (INT_PRIO 1) a W1C to STS_j while the line is
 *   still high sets the raw status again and the high interrupt stays;
 *   once the line is low a W1C drops it; EOI leaves the level interrupt
 *   as it is;
 * - a pulse event latches a rising edge: a W1C to STS_j clears the raw
 *   status and drops the level interrupt (low and high priority); a line
 *   that stays high is a new event when it is cleared in the ESM;
 * - an event enabled for the interrupt and the error pin raises both;
 * - one CLEAR (PIN_CTRL KEY 5h) after the minimum time releases the pin
 *   once every pin-enabled event is cleared, however many there were; a
 *   further CLEAR with nothing pending changes nothing.
 * ESM0's interrupts: GIC SPI_IN_33 high, SPI_IN_34 low (appendix sheet 2).
 */
#define GIC_PATH        "/machine/soc/gic"
#define GIC_ESM0_HI     (33 - 32)
#define GIC_ESM0_LOW    (34 - 32)
#define ESM_EOI         0x30
#define ESM_STS(j)      (0x404 + (j) * 0x20)
#define ESM_IEN_SET(j)  (0x408 + (j) * 0x20)
#define ESM_PRIO(j)     (0x410 + (j) * 0x20)

static void esm0_line(QTestState *qts, unsigned n, int level)
{
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, n, level);
}

static void test_esm_doc_events(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const unsigned lvl = 5, lvl2 = 6;           /* group 0: level events */
    const unsigned pls = 660, pg = 660 / 32;    /* group 20: pulse events */
    const uint32_t pb = 1u << (660 % 32);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_EN, 0xf);

    /* level input, active high */
    wr(qts, ESM0 + ESM_IEN_SET(0), 1u << lvl);
    esm0_line(qts, lvl, 1);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & (1u << lvl), ==, 1u << lvl);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_LOW));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));
    /* high priority: still asserted, the W1C does not stick */
    wr(qts, ESM0 + ESM_PRIO(0), 1u << lvl);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    wr(qts, ESM0 + ESM_STS(0), 1u << lvl);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & (1u << lvl), ==, 1u << lvl);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    for (uint32_t k = 0; k < 3; k++) {
        wr(qts, ESM0 + ESM_EOI, k);             /* the level stays */
        g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    }
    esm0_line(qts, lvl, 0);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    wr(qts, ESM0 + ESM_STS(0), 1u << lvl);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & (1u << lvl), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));

    /* pulse input, low priority: a rising edge latches */
    wr(qts, ESM0 + ESM_IEN_SET(pg), pb);
    esm0_line(qts, pls, 1);
    esm0_line(qts, pls, 0);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(pg)) & pb, ==, pb);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_LOW));
    wr(qts, ESM0 + ESM_STS(pg), pb);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(pg)) & pb, ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    /* a line that stays high: a new event when cleared in the ESM */
    esm0_line(qts, pls, 1);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_LOW));
    wr(qts, ESM0 + ESM_STS(pg), pb);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(pg)) & pb, ==, pb);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_LOW));
    esm0_line(qts, pls, 0);
    wr(qts, ESM0 + ESM_STS(pg), pb);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    /* pulse input, high priority */
    wr(qts, ESM0 + ESM_PRIO(pg), pb);
    esm0_line(qts, pls, 1);
    esm0_line(qts, pls, 0);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    wr(qts, ESM0 + ESM_STS(pg), pb);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(pg)) & pb, ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));

    /* interrupt and error pin at once; two pin events, one CLEAR */
    wr(qts, ESM0 + ESM_PIN_CNTR_PRE, 125);      /* a short interval */
    wr(qts, ESM0 + ESM_IEN_SET(0), 1u << lvl2);
    wr(qts, ESM0 + ESM_PEN_SET(0), (1u << lvl) | (1u << lvl2));
    g_assert_false(pin_active(qts, ESM0));
    esm0_line(qts, lvl, 1);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    g_assert_true(pin_active(qts, ESM0));
    esm0_line(qts, lvl2, 1);
    qtest_clock_step(qts, 100 * 1000);          /* the interval is over */
    esm0_line(qts, lvl, 0);
    esm0_line(qts, lvl2, 0);
    wr(qts, ESM0 + ESM_STS(0), (1u << lvl) | (1u << lvl2));
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(0)) & ((1u << lvl) | (1u << lvl2)),
                    ==, 0);
    g_assert_true(pin_active(qts, ESM0));       /* no CLEAR yet */
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts, ESM0));
    wr(qts, ESM0 + ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts, ESM0));
    qtest_quit(qts);
}

/*
 * TRM 12.10.6 (TRM 12.10.6.2.4,
 * 12.10.6.2.5, 12.10.6.2.7.4.1, 12.10.6.2.7.4.4):
 * - MCU_ESM0 set up by TI's sequence of 12.10.6.2.7.4.1 (SFT_RST Fh, W1C
 *   of ERR_STS, ERR_EN_SET, W1C of STS_j, INTR_EN_SET_j, INT_PRIO_j,
 *   PIN_EN_SET_j, EN Fh) for event 64, the MCU_MSRAM_1MB0 aggregator's
 *   corrected level (appendix sheet 2): an enabled SEC status of the
 *   aggregator gives MCU_ESM0 a high-priority level event and the error pin;
 * - ECC_SEC_EOI_REG has no function for a level output: the level stays
 *   until the status or its enable goes;
 * - a serial write needs ECC_VECTOR only once for successive writes to the
 *   same endpoint;
 * - a 0 written to a *_PEND_CLR field of ECC_CBASS_ERR_STAT1 leaves that
 *   count (dom0_ecc_aggr20 endpoint 14, group 1 an EDC checker, appendix
 *   sheet 9);
 * - 12.10.6.2.7.3: a 2-bit injection on a parity checker group causes no
 *   failure.
 */
#define MSRAM_AGGR      0x4070b000ULL
#define EA_SEC_EOI      0x03c
#define ESM_SFT_RST     0x0c
#define ESM_ERR_STS     0x14
#define ESM_ERR_EN_SET  0x18
#define ESM_HI          0x2c
#define ESM_HI_PRI      0x24

static void test_eccaggr_doc(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = 0x02ae0000ULL;
    uint32_t v = 0;

    /* 12.10.6.2.7.4.1 on MCU_ESM0, event 64 (group 2 bit 0) */
    wr(qts, MCU_ESM0 + ESM_SFT_RST, 0xf);
    wr(qts, MCU_ESM0 + ESM_ERR_STS, 0xf);
    wr(qts, MCU_ESM0 + ESM_ERR_EN_SET, 0xf);
    wr(qts, MCU_ESM0 + ESM_STS(2), 1);
    wr(qts, MCU_ESM0 + ESM_IEN_SET(2), 1);
    wr(qts, MCU_ESM0 + ESM_PRIO(2), 1);
    wr(qts, MCU_ESM0 + ESM_PEN_SET(2), 1);
    wr(qts, MCU_ESM0 + ESM_EN, 0xf);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_HI), ==, 0);
    g_assert_false(pin_active(qts, MCU_ESM0));
    wr(qts, MSRAM_AGGR + EA_SEC_EN_SET, 1);
    wr(qts, MSRAM_AGGR + EA_SEC_STATUS, 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_RAW(2)) & 1, ==, 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_HI), ==, 1u << 2);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_HI_PRI), ==, 0xffff0040);
    g_assert_true(pin_active(qts, MCU_ESM0));
    /* EOI: the level output stays */
    wr(qts, MSRAM_AGGR + EA_SEC_EOI, 1);
    wr(qts, MCU_ESM0 + ESM_STS(2), 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_RAW(2)) & 1, ==, 1);
    /* the enable taken away: the level drops */
    wr(qts, MSRAM_AGGR + EA_SEC_EN_CLR, 1);
    wr(qts, MCU_ESM0 + ESM_STS(2), 1);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_RAW(2)) & 1, ==, 0);
    g_assert_cmphex(rd(qts, MCU_ESM0 + ESM_HI), ==, 0);

    /* 12.10.6.2.4: ECC_VECTOR once, then two serial writes */
    wr(qts, MSRAM_AGGR + EA_VECTOR, 0);
    wr(qts, MSRAM_AGGR + 0x18, 0x12);           /* ECC_ERR_CTRL1 */
    wr(qts, MSRAM_AGGR + 0x1c, 0x34);           /* ECC_ERR_CTRL2 */
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x18, &v));
    g_assert_cmphex(v, ==, 0x12);
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x1c, &v));
    g_assert_cmphex(v, ==, 0x34);

    /* 12.10.6.2.5: a 0 in a *_PEND_CLR field leaves that count */
    wr(qts, b + EA_VECTOR, 14);
    wr(qts, b + 0x14, 0x2);                     /* ECC_CBASS_CTRL ECC_CHECK */
    wr(qts, b + 0x18, 1);                       /* group 1 */
    wr(qts, b + 0x14, 0x2 | (1u << 3));         /* FORCE_SE */
    wr(qts, b + 0x14, 0x2 | (1u << 4));         /* FORCE_DE */
    g_assert_true(svbus_read(qts, b, 14, 0x20, &v));
    g_assert_cmphex((v >> 4) & 3, ==, 1);       /* INJ_COR_PEND */
    g_assert_cmphex((v >> 6) & 3, ==, 1);       /* INJ_UNC_PEND */
    wr(qts, b + EA_VECTOR, 14);
    wr(qts, b + 0x20, 1u << 12);                /* INJ_COR_PEND_CLR 1 only */
    g_assert_true(svbus_read(qts, b, 14, 0x20, &v));
    g_assert_cmphex((v >> 4) & 3, ==, 0);
    g_assert_cmphex((v >> 6) & 3, ==, 1);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & (1u << 14), ==, 0);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & (1u << 14), ==, 1u << 14);

    /*
     * 12.10.6.2.7.3: "A 2 bit injection on parity will not cause a
     * failure": FORCE_DE on a parity checker group (NAVSS0_VIRTSS_ECC_AGGR_0
     * endpoint 0, group 2, appendix sheet 9) completes with no error; a
     * single-bit injection there is detected (non-correctable, 12.10.6.2.5)
     */
    b = 0x31002000ULL;
    wr(qts, b + EA_SEC_EN_SET, 1);
    wr(qts, b + EA_DED_EN_SET, 1);
    wr(qts, b + EA_VECTOR, 0);
    wr(qts, b + 0x14, 0x2);
    wr(qts, b + 0x18, 2);
    wr(qts, b + 0x14, 0x2 | (1u << 4));         /* FORCE_DE */
    g_assert_true(svbus_read(qts, b, 0, 0x14, &v));
    g_assert_cmphex(v & (1u << 4), ==, 0);      /* done */
    g_assert_true(svbus_read(qts, b, 0, 0x20, &v));
    g_assert_cmphex(v & 0xff, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & 1, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 0);
    wr(qts, b + EA_VECTOR, 0);
    wr(qts, b + 0x14, 0x2 | (1u << 3));         /* FORCE_SE */
    g_assert_true(svbus_read(qts, b, 0, 0x20, &v));
    g_assert_cmphex((v >> 6) & 3, ==, 1);       /* INJ_UNC_PEND */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & 1, ==, 1);
    qtest_quit(qts);

    /*
     * 12.10.6.2.7.4.3 (ECC_CTRL fields) and 12.10.6.2.7.1 (once or on
     * repeated reads) on MCU_MSRAM_1MB0's RAM, endpoint 0, ECC_BIT1 5,
     * FORCE_SEC with FORCE_N_ROW: with ECC_CHECK 0 the error is neither
     * corrected nor reported; with ECC_CHECK and no ERROR_ONCE every read
     * injects again (ECC_SEC counts 2, FORCE_SEC stays); with ERROR_ONCE
     * one read does and FORCE_SEC clears.
     */
    qts = qtest_init(MACHINE);
    wr(qts, MSRAM_AGGR + EA_SEC_EN_SET, 1);
    wr(qts, 0x41c00100ULL, 0);
    wr(qts, MSRAM_AGGR + EA_VECTOR, 0);
    wr(qts, MSRAM_AGGR + 0x1c, 5);              /* ECC_ERR_CTRL2 ECC_BIT1 */
    wr(qts, MSRAM_AGGR + 0x14, 0x185 | 0x08 | 0x20);
    g_assert_cmphex(rd(qts, 0x41c00100ULL), ==, 0x20);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x20, &v));
    g_assert_cmphex(v & 3, ==, 0);
    wr(qts, MSRAM_AGGR + EA_VECTOR, 0);
    wr(qts, MSRAM_AGGR + 0x14, 0x187 | 0x08 | 0x20);
    g_assert_cmphex(rd(qts, 0x41c00100ULL), ==, 0);
    g_assert_cmphex(rd(qts, 0x41c00100ULL), ==, 0);
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x20, &v));
    g_assert_cmphex(v & 3, ==, 2);              /* ECC_SEC */
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 1);
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x14, &v));
    g_assert_cmphex(v & 0x08, ==, 0x08);
    wr(qts, MSRAM_AGGR + EA_VECTOR, 0);
    wr(qts, MSRAM_AGGR + 0x20, 2u << 8);        /* CLR_ECC_SEC 2 */
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    wr(qts, MSRAM_AGGR + EA_VECTOR, 0);
    wr(qts, MSRAM_AGGR + 0x14, 0x187 | 0x08 | 0x20 | 0x40);
    g_assert_cmphex(rd(qts, 0x41c00100ULL), ==, 0);
    g_assert_cmphex(rd(qts, 0x41c00100ULL), ==, 0);
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x20, &v));
    g_assert_cmphex(v & 3, ==, 1);
    g_assert_true(svbus_read(qts, MSRAM_AGGR, 0, 0x14, &v));
    g_assert_cmphex(v & 0x08, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-safety-behav/esm-main-warm-reset",
                   test_esm_main_warm_reset);
    qtest_add_func("/j784s4-safety-behav/esm-mcu-warm-reset",
                   test_esm_mcu_warm_reset);
    qtest_add_func("/j784s4-safety-behav/dcc-clock0-absent",
                   test_dcc_clock0_absent);
    qtest_add_func("/j784s4-safety-behav/dcc-clock1-absent",
                   test_dcc_clock1_absent);
    qtest_add_func("/j784s4-safety-behav/rams", test_rams);
    qtest_add_func("/j784s4-safety-behav/ecc-aggr", test_ecc_aggr);
    qtest_add_func("/j784s4-safety-behav/eccaggr-err-bit",
                   test_eccaggr_err_bit);
    qtest_add_func("/j784s4-safety-behav/secmmr-cluster",
                   test_secmmr_cluster);
    qtest_add_func("/j784s4-safety-behav/ddpa", test_ddpa);
    qtest_add_func("/j784s4-safety-behav/esm-safety-pins",
                   test_esm_safety_pins);
    qtest_add_func("/j784s4-safety-behav/esm-doc-events",
                   test_esm_doc_events);
    qtest_add_func("/j784s4-safety-behav/eccaggr-doc", test_eccaggr_doc);
    return g_test_run();
}
