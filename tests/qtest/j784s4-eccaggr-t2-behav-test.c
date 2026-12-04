/*
 * QTest: J784S4 ECC aggregator behaviours of TRM SPRUJ52E 12.10.6.
 *
 * Expectations from TI's documents only: TRM 12.10.6.1, 12.10.6.1.1,
 * 12.10.6.2.1-12.10.6.2.6, 12.10.6.2.7.1.1, 12.10.6.2.7.1.2,
 * 12.10.6.2.7.1.4, 12.10.6.2.7.4.1-12.10.6.2.7.4.4 and 12.10.6.3 (the
 * endpoint registers); register workbook J784S4_Registers_Public_20250808
 * (the aggregators' REV, NUM_RAMS and status words); appendix
 * J784S4_Appendix_Public_20250628 sheet 9 (endpoint kinds, checker types,
 * RAM row widths) and sheet 2 (ECC_AGGR0's levels to ESM0 events 422/423).
 *
 * Instances: MCU_MSRAM_1MB0's aggregator (4070 B000h; endpoint 0 the ECC
 * wrapper of the MCU MSRAM at 41C0 0000h, 64-bit rows; endpoint 1 an
 * interconnect endpoint), dom0_ecc_aggr20 (02AE 0000h; endpoint 14 an
 * interconnect endpoint: group 0 a redundant checker, group 1 an EDC one),
 * NAVSS0_VIRTSS_ECC_AGGR_0 (3100 2000h, 57 endpoints; endpoint 0
 * interconnect, endpoint 1 an ECC wrapper, endpoint 40 interconnect with a
 * parity checker as group 0), MCU_NAVSS0_UDMASS_ECC_AGGR0 (2838 1000h, 98
 * endpoints; endpoints 5 and 8 ECC wrappers) and ECC_AGGR0 (00C0 2000h;
 * endpoint 3 group 0 a parity checker).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

/* aggregator registers (TRM 12.10.6.2.2) */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_STATUS   0x040
#define EA_SEC_EN_SET   0x080
#define EA_SEC_EN_CLR   0x0c0
#define EA_DED_STATUS   0x140
#define EA_DED_EN_SET   0x180
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)

/* endpoint registers through the serial interface (TRM 12.10.6.3) */
#define EP_REV          0x10
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT2    0x24
#define EP_ERR_STAT3    0x28
#define WRAP_REV        0x66a49a02u     /* TRM 12.10.6.3.1 */
#define CTRL_FORCE_SEC  0x08
#define CTRL_FORCE_N_ROW 0x20
#define CB_CHECK        0x02            /* ECC_CBASS_CTRL ECC_CHECK */
#define CB_FORCE_SE     0x08
#define CB_FORCE_DE     0x10
#define CB_FORCE_N_BIT  0x20

#define MSRAM_AGGR      0x4070b000ULL
#define MSRAM           0x41c00000ULL
#define DOM0_AGGR20     0x02ae0000ULL
#define VIRTSS_AGGR     0x31002000ULL
#define UDMASS_AGGR     0x28381000ULL
#define ECC_AGGR0       0x00c02000ULL

/* ESM (TRM 12.10.2) */
#define ESM0            0x00700000ULL
#define ESM_EN          0x08
#define ESM_SFT_RST     0x0c
#define ESM_LOW         0x28
#define ESM_HI          0x2c
#define ESM_PIN_STS     0x44
#define ESM_RAW(j)      (0x400 + (j) * 0x20)
#define ESM_STS(j)      (0x404 + (j) * 0x20)
#define ESM_IEN_SET(j)  (0x408 + (j) * 0x20)
#define ESM_PRIO(j)     (0x410 + (j) * 0x20)
#define ESM_PEN_SET(j)  (0x414 + (j) * 0x20)
#define GIC_PATH        "/machine/soc/gic"
#define GIC_ESM0_HI     (33 - 32)
#define GIC_ESM0_LOW    (34 - 32)

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

/* TRM 12.10.6.2.3: VECTOR with RD_SVBUS, poll RD_SVBUS_DONE, read @off */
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

/* TRM 12.10.6.2.4: a serial write to endpoint @ep's register @off */
static void svbus_write(QTestState *qts, uint64_t b, uint32_t ep,
                        uint32_t off, uint32_t v)
{
    wr(qts, b + EA_VECTOR, ep);
    wr(qts, b + off, v);
}

/*
 * 12.10.6.1, 12.10.6.1.1: an endpoint is an ECC (RAM) wrapper or an
 * interconnect ECC component, and one aggregator can have both kinds.
 * The kind shows in the endpoint's registers: a wrapper has ECC_WRAP_REV
 * 66A49A02h and ECC_CTRL 187h, an interconnect endpoint ECC_CBASS_CTRL 2h.
 */
static void test_endpoint_kinds(void)
{
    QTestState *qts = qtest_init(MACHINE);

    /* MCU MSRAM: endpoint 0 the RAM's wrapper */
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_REV), ==, WRAP_REV);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_CTRL), ==, 0x187);
    /* dom0_ecc_aggr20 endpoint 14: interconnect */
    g_assert_cmphex(svbus_read(qts, DOM0_AGGR20, 14, EP_CTRL), ==, 0x2);
    /* VIRTSS: endpoint 0 interconnect, endpoint 1 a wrapper */
    g_assert_cmphex(svbus_read(qts, VIRTSS_AGGR, 0, EP_CTRL), ==, 0x2);
    g_assert_cmphex(svbus_read(qts, VIRTSS_AGGR, 1, EP_REV), ==, WRAP_REV);
    g_assert_cmphex(svbus_read(qts, VIRTSS_AGGR, 1, EP_CTRL), ==, 0x187);
    qtest_quit(qts);
}

/*
 * 12.10.6.2.1: each endpoint has its own ID that selects it; 12.10.6.1.1:
 * up to 256 endpoints, one bit each in the status and enable words. On
 * VIRTSS (57 endpoints) endpoint 40 is bit 8 of the second word, the words
 * have bits for the endpoints that exist only, the third word is reserved.
 */
static void test_endpoint_ids(void)
{
    QTestState *qts = qtest_init(MACHINE);

    /* MCU MSRAM endpoints 0 and 1 keep their own ERR_CTRL1 */
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_CTRL1, 0x55);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 1, EP_ERR_CTRL1), ==, 0);
    svbus_write(qts, MSRAM_AGGR, 1, EP_ERR_CTRL1, 0x66);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_CTRL1), ==, 0x55);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 1, EP_ERR_CTRL1), ==, 0x66);

    /* VIRTSS endpoint 40, group 0 (parity): non-correctable */
    svbus_write(qts, VIRTSS_AGGR, 40, EP_CTRL, CB_CHECK | CB_FORCE_SE);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_DED_STATUS + 4), ==, 1u << 8);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_DED_STATUS), ==, 0);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_SEC_STATUS + 4), ==, 0);

    /* the second word has bits for endpoints 32-56 only */
    wr(qts, VIRTSS_AGGR + EA_SEC_EN_SET + 4, 0xffffffff);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_SEC_EN_SET + 4), ==, 0x01ffffff);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_SEC_EN_CLR + 4), ==, 0x01ffffff);
    wr(qts, VIRTSS_AGGR + EA_SEC_STATUS + 4, 0xffffffff);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_SEC_STATUS + 4), ==, 0x01ffffff);
    wr(qts, VIRTSS_AGGR + EA_SEC_EN_SET + 8, 0xffffffff);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_SEC_EN_SET + 8), ==, 0);
    g_assert_cmphex(rd(qts, VIRTSS_AGGR + EA_SEC_STATUS + 8), ==, 0);
    qtest_quit(qts);
}

/*
 * 12.10.6.2.2: the aggregator's registers take 1 KB, part of it reserved:
 * reserved offsets read 0 and keep nothing written (a 15-endpoint
 * aggregator has one status word: 44h is reserved too).
 */
static void test_reserved(void)
{
    QTestState *qts = qtest_init(MACHINE);
    static const uint32_t off[] = { 0x044, 0x210, 0x300, 0x3fc };

    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        wr(qts, DOM0_AGGR20 + off[i], 0xffffffff);
        g_assert_cmphex(rd(qts, DOM0_AGGR20 + off[i]), ==, 0);
    }
    g_assert_cmphex(rd(qts, DOM0_AGGR20 + EA_REV), ==, 0x66a03a01);
    g_assert_cmphex(rd(qts, DOM0_AGGR20 + EA_STAT), ==, 15);
    g_assert_cmphex(rd(qts, DOM0_AGGR20 + EA_SEC_STATUS), ==, 0);
    qtest_quit(qts);
}

/*
 * 12.10.6.2.1 / 12.10.6.2.3: endpoint registers are reached over the
 * serial interface, the aggregator's window shows what a serial read
 * fetched: RD_SVBUS_ADDRESS selects the register. TI's example: VECTOR
 * 0010 8005h (endpoint 5, address 10h, RD_SVBUS), poll RD_SVBUS_DONE, read
 * ECC_WRAP_REV. 12.10.6.2.4's example: VECTOR 8, ECC_CTRL Fh.
 */
static void test_serial_access(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = UDMASS_AGGR;
    int polls = 0;

    g_assert_cmphex(rd(qts, b + EA_REV), ==, 0x66a02a01);
    g_assert_cmphex(rd(qts, b + EA_STAT), ==, 98);
    g_assert_cmphex(rd(qts, b + EP_REV), ==, 0);    /* nothing fetched */

    wr(qts, b + EA_VECTOR, 0x00108005);
    while (!(rd(qts, b + EA_VECTOR) & VEC_DONE)) {
        g_assert_cmpint(++polls, <, 100);
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(rd(qts, b + EA_VECTOR), ==, 0x01108005);
    g_assert_cmphex(rd(qts, b + EP_REV), ==, WRAP_REV);
    g_assert_cmphex(rd(qts, b + EP_CTRL), ==, 0);   /* not the one read */

    /* RD_SVBUS_ADDRESS 14h: ECC_CTRL at 14h, 10h no longer */
    g_assert_cmphex(svbus_read(qts, b, 5, EP_CTRL), ==, 0x187);
    g_assert_cmphex(rd(qts, b + EP_REV), ==, 0);

    /* 12.10.6.2.4: VECTOR 8, then ECC_CTRL Fh */
    wr(qts, b + EA_VECTOR, 0x8);
    wr(qts, b + EP_CTRL, 0xf);
    g_assert_cmphex(svbus_read(qts, b, 8, EP_CTRL), ==, 0xf);
    g_assert_cmphex(svbus_read(qts, b, 5, EP_CTRL), ==, 0x187);
    qtest_quit(qts);
}

/*
 * MCU MSRAM endpoint 0 (64-bit rows, appendix sheet 9: a full-function
 * wrapper with an accessible RAM):
 * - 12.10.6.2.7.4.2 step 4: ENABLE_RMW, ECC_CHECK, ECC_ENABLE written 1;
 * - 12.10.6.2.7.1.1 / 12.10.6.2.7.4.3 step 4: a FORCE_SEC at ECC_ROW 21h
 *   is seen on an access of that row only;
 * - 12.10.6.1.1 / 12.10.6.2.7.4.4 step 1: ECC_ERR_STAT2 gives the row
 *   (offset 8 x row in the RAM), ECC_ERR_STAT1 ECC_BIT1 the bit;
 * - 12.10.6.2.7.4.3 step 1: with FORCE_N_ROW ECC_ROW is ignored, the
 *   row accessed is the one captured.
 */
static void test_status_info(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint32_t v;

    wr(qts, MSRAM + 0x100, 0x11111111);
    wr(qts, MSRAM + 0x108, 0x22222222);
    wr(qts, MSRAM + 0x180, 0x33333333);
    wr(qts, MSRAM_AGGR + EA_SEC_EN_SET, 1);

    v = svbus_read(qts, MSRAM_AGGR, 0, EP_CTRL);
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL, v | 0x7);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_CTRL), ==, 0x187);

    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_CTRL1, 0x21);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_CTRL2, 3);
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL, 0x187 | CTRL_FORCE_SEC);
    /* no access of row 21h: no error */
    g_assert_cmphex(rd(qts, MSRAM + 0x100), ==, 0x11111111);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1) & 3, ==, 0);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    /* row 21h: corrected, counted, captured */
    g_assert_cmphex(rd(qts, MSRAM + 0x108), ==, 0x22222222);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 1);
    v = svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1);
    g_assert_cmphex(v & 3, ==, 1);              /* ECC_SEC */
    g_assert_cmphex(v >> 16, ==, 3);            /* ECC_BIT1 */
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT2), ==, 0x21);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT1, 3u << 8);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);

    /* FORCE_N_ROW: ECC_ROW 21h ignored, row 30h (offset 180h) captured */
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL,
                0x187 | CTRL_FORCE_SEC | CTRL_FORCE_N_ROW);
    g_assert_cmphex(rd(qts, MSRAM + 0x180), ==, 0x33333333);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 1);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT2), ==, 0x30);
    svbus_write(qts, MSRAM_AGGR, 0, EP_CTRL, 0x187);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT1, 3u << 8);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    g_assert_cmphex(rd(qts, MSRAM + 0x180), ==, 0x33333333);
    g_assert_cmphex(svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1) & 3, ==, 0);
    qtest_quit(qts);
}

/*
 * 12.10.6.2.5: ECC_DED_INT for a parity error and a serial timeout of a
 * wrapper endpoint: ECC_ERR_STAT1 PARITY_ERR (6:5) and ECC_ERR_STAT3
 * SVBUS_TIMEOUT_ERR (1), set here by their W1S fields, raise the
 * endpoint's DED status, not SEC; their clear fields drop it.
 */
static void test_ded_causes(void)
{
    QTestState *qts = qtest_init(MACHINE);

    wr(qts, MSRAM_AGGR + EA_DED_EN_SET, 1);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT3, 0x2);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_DED_STATUS) & 1, ==, 1);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT3, 0x200);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_DED_STATUS) & 1, ==, 0);

    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT1, 1u << 5);
    g_assert_cmphex((svbus_read(qts, MSRAM_AGGR, 0, EP_ERR_STAT1) >> 5) & 3,
                    ==, 1);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_DED_STATUS) & 1, ==, 1);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_SEC_STATUS) & 1, ==, 0);
    svbus_write(qts, MSRAM_AGGR, 0, EP_ERR_STAT1, 1u << 13);
    g_assert_cmphex(rd(qts, MSRAM_AGGR + EA_DED_STATUS) & 1, ==, 0);
    qtest_quit(qts);
}

/*
 * dom0_ecc_aggr20 endpoint 14 (interconnect):
 * - 12.10.6.2.7.1.2: the checker type decides the result of the same
 *   FORCE_SE: group 0 (redundant) non-correctable, group 1 (EDC) corrected;
 * - 12.10.6.2.5: after a *_PEND_CLR write the status is clear at the first
 *   poll; a decrement larger than the count leaves 0 (TI: "should not");
 * - 12.10.6.2.6: ECC_CBASS_ERR_CTRL1/2 written alone inject nothing; both
 *   force bits at once (TI: must not) inject nothing; ECC_PATTERN is kept.
 */
static void test_cbass_inject(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = DOM0_AGGR20;
    const uint32_t bit = 1u << 14;
    uint32_t v;

    /* group 0, redundant */
    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK);
    svbus_write(qts, b, 14, EP_ERR_CTRL1, 0);
    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK | CB_FORCE_SE);
    v = svbus_read(qts, b, 14, EP_ERR_STAT1);
    g_assert_cmphex((v >> 6) & 3, ==, 1);       /* INJ_UNC_PEND */
    g_assert_cmphex((v >> 4) & 3, ==, 0);       /* INJ_COR_PEND */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & bit, ==, bit);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & bit, ==, 0);
    svbus_write(qts, b, 14, EP_ERR_STAT1, 1u << 14);   /* INJ_UNC_PEND_CLR */
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & bit, ==, 0);

    /* group 1, EDC */
    svbus_write(qts, b, 14, EP_ERR_CTRL1, 1);
    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK | CB_FORCE_SE);
    v = svbus_read(qts, b, 14, EP_ERR_STAT1);
    g_assert_cmphex((v >> 4) & 3, ==, 1);
    g_assert_cmphex((v >> 6) & 3, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & bit, ==, bit);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & bit, ==, 0);
    /* INJ_COR_PEND_CLR 3 against a count of 1: 0, status clear at once */
    svbus_write(qts, b, 14, EP_ERR_STAT1, 3u << 12);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & bit, ==, 0);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_STAT1) & 0xff, ==, 0);

    /* ERR_CTRL1/2 alone: nothing injected */
    svbus_write(qts, b, 14, EP_ERR_CTRL1, (5u << 16) | 1);
    svbus_write(qts, b, 14, EP_ERR_CTRL2, 0x1ff);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_STAT1) & 0xff, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & bit, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & bit, ==, 0);

    /* both force bits: no injection, both stay until written 0 */
    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK | CB_FORCE_SE | CB_FORCE_DE);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_CTRL), ==, 0x1a);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_STAT1) & 0xff, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & bit, ==, 0);
    g_assert_cmphex(rd(qts, b + EA_DED_STATUS) & bit, ==, 0);
    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_CTRL), ==, CB_CHECK);

    /* ECC_PATTERN 5: kept, the injection as without it */
    svbus_write(qts, b, 14, EP_CTRL, 0x500 | CB_CHECK | CB_FORCE_SE);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_CTRL), ==, 0x500 | CB_CHECK);
    g_assert_cmphex((svbus_read(qts, b, 14, EP_ERR_STAT1) >> 4) & 3, ==, 1);
    g_assert_cmphex(rd(qts, b + EA_SEC_STATUS) & bit, ==, bit);
    qtest_quit(qts);
}

/*
 * 12.10.6.2.6 and 12.10.6.3.9 FORCE_N_BIT on dom0_ecc_aggr20 endpoint 14,
 * group 1 (EDC): with FORCE_N_BIT 0 the injection keeps ECC_BIT1/ECC_GRP
 * ("Keep current settings after injection"); with it 1 the fields move
 * to the next bit ("Increment to next bit or group after injection"),
 * FORCE_N_BIT itself stays set, and the next injection needs only
 * FORCE_SE written again: a second injection, a second pending count.
 */
static void test_cbass_force_n_bit(void)
{
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = DOM0_AGGR20;
    const uint32_t cn = CB_CHECK | CB_FORCE_N_BIT;
    uint32_t v;

    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK);
    svbus_write(qts, b, 14, EP_ERR_CTRL1, 1);     /* bit 0, group 1 */
    svbus_write(qts, b, 14, EP_CTRL, CB_CHECK | CB_FORCE_SE);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_CTRL), ==, CB_CHECK);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_CTRL1), ==, 1);
    v = svbus_read(qts, b, 14, EP_ERR_STAT1);
    g_assert_cmphex((v >> 4) & 3, ==, 1);       /* INJ_COR_PEND */
    svbus_write(qts, b, 14, EP_ERR_STAT1, 3u << 12);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_STAT1) & 0xff, ==, 0);

    svbus_write(qts, b, 14, EP_CTRL, cn | CB_FORCE_SE);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_CTRL), ==, cn);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_CTRL1), ==, (1u << 16) | 1);
    g_assert_cmphex((svbus_read(qts, b, 14, EP_ERR_STAT1) >> 4) & 3, ==, 1);

    svbus_write(qts, b, 14, EP_CTRL, cn | CB_FORCE_SE);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_CTRL), ==, cn);
    g_assert_cmphex(svbus_read(qts, b, 14, EP_ERR_CTRL1), ==, (2u << 16) | 1);
    g_assert_cmphex((svbus_read(qts, b, 14, EP_ERR_STAT1) >> 4) & 3, ==, 2);
    qtest_quit(qts);
}

/*
 * 12.10.6.2.7.4.1 on ESM0 for ECC_AGGR0's events (appendix sheet 2: 422
 * corrected, 423 uncorrected; group 13 bits 6 and 7), set up together in
 * one pass: 422 with its interrupt (low priority first), no pin; 423 with
 * the pin, no interrupt. Before ESM_EN = Fh no interrupt reaches the GIC.
 * 12.10.6.1.1: the aggregator's correctable and non-correctable outputs.
 * Corrected: endpoint 58's status bit set by software (SEC_STATUS_REG1 bit
 * 26, R/W1TS); uncorrected: a FORCE_SE on endpoint 3's parity group 0.
 */
static bool pin_active(QTestState *qts)
{
    return !(rd(qts, ESM0 + ESM_PIN_STS) & 1);
}

static void test_esm_setup(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t ev422 = 1u << 6, ev423 = 1u << 7, g13 = 1u << 13;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM0 + ESM_SFT_RST, 0xf);
    wr(qts, ESM0 + ESM_STS(13), ev422 | ev423);
    wr(qts, ESM0 + ESM_IEN_SET(13), ev422);
    wr(qts, ESM0 + ESM_PEN_SET(13), ev423);
    g_assert_false(pin_active(qts));

    wr(qts, ECC_AGGR0 + EA_SEC_EN_SET + 4, 1u << 26);
    wr(qts, ECC_AGGR0 + EA_DED_EN_SET, 1u << 3);

    /* corrected output, ESM_EN not yet Fh: latched, no interrupt */
    wr(qts, ECC_AGGR0 + EA_SEC_STATUS + 4, 1u << 26);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(13)) & (ev422 | ev423), ==, ev422);
    g_assert_cmphex(rd(qts, ESM0 + ESM_LOW), ==, g13);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));
    g_assert_false(pin_active(qts));
    /* step 8 */
    wr(qts, ESM0 + ESM_EN, 0xf);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_LOW));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));
    /* INT_PRIO 1: the high-priority interrupt instead */
    wr(qts, ESM0 + ESM_PRIO(13), ev422);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    g_assert_cmphex(rd(qts, ESM0 + ESM_HI), ==, g13);
    g_assert_false(pin_active(qts));

    /* the aggregator's enable taken away: the event can be cleared */
    wr(qts, ECC_AGGR0 + EA_SEC_EN_CLR + 4, 1u << 26);
    wr(qts, ESM0 + ESM_STS(13), ev422);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(13)) & ev422, ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));
    /* set up once: the next corrected error raises it again */
    wr(qts, ECC_AGGR0 + EA_SEC_EN_SET + 4, 1u << 26);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(13)) & ev422, ==, ev422);
    g_assert_true(qtest_get_irq(qts, GIC_ESM0_HI));
    wr(qts, ECC_AGGR0 + EA_SEC_EN_CLR + 4, 1u << 26);
    wr(qts, ESM0 + ESM_STS(13), ev422);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));

    /* uncorrected output: no interrupt enable, the pin */
    svbus_write(qts, ECC_AGGR0, 3, EP_CTRL, CB_CHECK | CB_FORCE_SE);
    g_assert_cmphex(rd(qts, ECC_AGGR0 + EA_DED_STATUS) & (1u << 3), ==,
                    1u << 3);
    g_assert_cmphex(rd(qts, ESM0 + ESM_RAW(13)) & (ev422 | ev423), ==, ev423);
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_HI));
    g_assert_false(qtest_get_irq(qts, GIC_ESM0_LOW));
    g_assert_true(pin_active(qts));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-eccaggr-t2/endpoint-kinds", test_endpoint_kinds);
    qtest_add_func("/j784s4-eccaggr-t2/endpoint-ids", test_endpoint_ids);
    qtest_add_func("/j784s4-eccaggr-t2/reserved", test_reserved);
    qtest_add_func("/j784s4-eccaggr-t2/serial-access", test_serial_access);
    qtest_add_func("/j784s4-eccaggr-t2/status-info", test_status_info);
    qtest_add_func("/j784s4-eccaggr-t2/ded-causes", test_ded_causes);
    qtest_add_func("/j784s4-eccaggr-t2/cbass-inject", test_cbass_inject);
    qtest_add_func("/j784s4-eccaggr-t2/cbass-force-n-bit",
                   test_cbass_force_n_bit);
    qtest_add_func("/j784s4-eccaggr-t2/esm-setup", test_esm_setup);
    return g_test_run();
}
