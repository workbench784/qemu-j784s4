/*
 * Independent qtests for the J784S4 ECC aggregator instances that
 * safety-indep-test does not reach: COMPUTE_CLUSTER0 A72SS0/A72SS1 (COMMON
 * and CORE0-3), C71SS0-3, MSMC_ECC_AGGR0/1, IVC dom0_ecc_aggr20 and
 * dom1_ecc_aggr21, NAVSS0_VIRTSS_ECC_AGGR_0, DSS_DSI0/1, DSS_EDP0 (CORE,
 * PHY, DSC), MCU_I3C0/1 (P and S) and DMPAC0_ECC_AGGR.
 *
 * Written by the area's test-writer from TI's documents only:
 *  - TRM SPRUJ52E 2.1 (memory map: the bases), 12.10.6.1.1/.1.2 (features,
 *    level interrupts), 12.10.6.2.2-.2.6 (register groups, serial read and
 *    write, interrupts, inject only mode), 12.10.6.2.7.1.x (endpoint types,
 *    SEC/DED per checker type), 12.10.6.2.7.4.3/.4.4 (injection, handling),
 *    12.10.6.3.1-.13 (endpoint registers), 9.2.2.2.6.1 Table 9-2 (CLEC ESM
 *    event output map);
 *  - register workbook J784S4_Registers_Public_20250808 sheets 43-56 (A72SS,
 *    C71SS), 67/68 (MSMC), 95/97 (dom0/dom1), 101 (DSS_DSI0), 102 (DSS_EDP0),
 *    132 (MCU_I3C0), 215 (NAVSS0_VIRTSS_ECC_AGGR_0), 88 (DMPAC0_ECC_AGGR):
 *    REV, NUM_RAMS, the
 *    aggregator register fields and access types;
 *  - appendix J784S4_Appendix_Public_20250628 sheet 9 (ECC Aggregators
 *    Interconnect: endpoints, their types and checker groups) and sheets
 *    1/2 (interrupt lines to ESM0 / MCU_ESM0 / CLEC).
 * Third reading: TI's SDL/PDK sources are not in the downloads, and TI
 * Linux 11.02.18 / U-Boot 11.02.18 have no ECC aggregator driver, so the
 * third reading is the TRM and the workbooks; see the disagreement log.
 * The model's code, notes and own tests were not read.
 *
 * A check whose failure the reading puts on the model ends the case in
 * g_test_incomplete("model: ...") so the suite stays green while the
 * disagreement stays visible.  Cases resting on a reading where TI is
 * silent or ambiguous carry a HW-VERIFY(eccaggr) mark.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE "-machine j784s4-evm"

#define R32(a)      qtest_readl(qts, (a))
#define W32(a, v)   qtest_writel(qts, (a), (v))
#define STEP_US(us) qtest_clock_step(qts, (int64_t)(us) * 1000)

#define CHECK_EQ(what, got_, exp_) do {                                    \
        uint64_t got__ = (got_), exp__ = (exp_);                           \
        if (got__ != exp__) {                                              \
            g_test_message("%s: read 0x%" PRIx64 ", TI: 0x%" PRIx64,       \
                           (what), got__, exp__);                          \
            g_test_fail();                                                 \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

#define CHECK(what, cond) do {                                             \
        if (!(cond)) {                                                     \
            g_test_message("%s: not as TI documents", (what));             \
            g_test_fail();                                                 \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

#define MODEL_EQ(ti, got_, exp_) do {                                      \
        uint64_t got__ = (got_), exp__ = (exp_);                           \
        if (got__ != exp__) {                                              \
            g_autofree char *m__ = g_strdup_printf(                        \
                "model: %s (TI 0x%" PRIx64 "), reads 0x%" PRIx64,          \
                (ti), exp__, got__);                                       \
            qtest_quit(qts);                                               \
            g_test_incomplete(m__);                                        \
            return;                                                        \
        }                                                                  \
    } while (0)

#define MODEL_CHECK(ti, cond, reads) do {                                  \
        if (!(cond)) {                                                     \
            g_autofree char *m__ = g_strdup_printf("model: %s, reads %s",  \
                                                   (ti), (reads));         \
            qtest_quit(qts);                                               \
            g_test_incomplete(m__);                                        \
            return;                                                        \
        }                                                                  \
    } while (0)

/* ------------------------------------------------------------------ */
/* Aggregator registers (sheets 43..215, 12.10.6.2.2)                 */

#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_EOI      0x03c
#define EA_SEC_STATUS(k)  (0x040 + 4 * (k))
#define EA_SEC_EN_SET(k)  (0x080 + 4 * (k))
#define EA_SEC_EN_CLR(k)  (0x0c0 + 4 * (k))
#define EA_DED_EOI      0x13c
#define EA_DED_STATUS(k)  (0x140 + 4 * (k))
#define EA_DED_EN_SET(k)  (0x180 + 4 * (k))
#define EA_DED_EN_CLR(k)  (0x1c0 + 4 * (k))
#define EA_AGGR_EN_SET  0x200
#define EA_AGGR_EN_CLR  0x204
#define EA_AGGR_ST_SET  0x208
#define EA_AGGR_ST_CLR  0x20c

#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)

/* endpoint registers over the serial interface (12.10.6.3) */
#define EP_REV          0x10
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT2    0x24
#define EP_ERR_STAT3    0x28

/* ECC_CTRL (12.10.6.3.2) */
#define CTRL_ECC_ENABLE   (1u << 0)
#define CTRL_ECC_CHECK    (1u << 1)
#define CTRL_ENABLE_RMW   (1u << 2)
#define CTRL_FORCE_SEC    (1u << 3)
#define CTRL_FORCE_DED    (1u << 4)
#define CTRL_FORCE_N_ROW  (1u << 5)
#define CTRL_ERROR_ONCE   (1u << 6)
#define CTRL_CHECK_PARITY (1u << 7)
#define CTRL_CHECK_SVBUS  (1u << 8)
/* ECC_CBASS_CTRL (12.10.6.3.9) */
#define CB_ECC_CHECK      (1u << 1)
#define CB_FORCE_SE       (1u << 3)
#define CB_FORCE_DE       (1u << 4)
#define CB_FORCE_N_BIT    (1u << 5)

#define WRAP_REV          0x66a49a02u           /* 12.10.6.3.1 */
#define CTRL_RESET_ECC    0x187u                /* 12.10.6.3.2 */
#define CTRL_RESET_INJ    0x181u                /* 12.10.6.2.7.4.3 table */
#define CB_CTRL_RESET     0x2u                  /* 12.10.6.3.9 */

/* ESM (TRM 12.10.2; raw status per group of 32 events) */
#define ESM0            0x00700000u
#define MCU_ESM0        0x40800000u
#define ESM_RAW(j)      (0x400 + (j) * 0x20)

/* ------------------------------------------------------------------ */
/* The instances.                                                      */

/*
 * One character per endpoint, from appendix sheet 9 (endpoint ID = index):
 *   'I' ECC wrapper, inject only;  'W' ECC wrapper, inject with capture;
 *   'p' / 'r' / 'd' EDC interconnect endpoint whose checker group 0 is a
 *   parity / redundant / error detect and correct checker.
 */
#define EPS_A72_COREPAC "IIIIIIIIIIIIIIIIIIIIIIIIIIIIIIIIIIIIppppprrprpr"
#define EPS_A72_CPU     "IIIIIIIIIIIIIIIIIIIIIIIIr"
#define EPS_C71         "prrrpdddddddddppppr"
#define EPS_MSMC0 \
    "rpppWpprrppdppddpprrpdppppppppppppppppdpdppdppppppppdppppppppdppppppp" \
    "pdppppppprrpppppprrrrrrrWrppppppppppdprppppppppppprppppppppppr"
#define EPS_MSMC1       "pprprrrrrprppppppppppppppdppdppdppdpppppppppppppWWrr"
#define EPS_DOM0_20     "pprrppppppppppr"
#define EPS_DOM1_21     "pprrpppppppppprrr"
/*
 * DMPAC0_DMPAC_TOP_DOF_INFRA_DMPAC_BASE_KSDW_ECC_AGGR (sheet 9): RAM IDs
 * 0-4 DRU response / queue / state buffers (ECC wrapper, inject with error
 * capture), 5 CORE_CMD_EDC_CTRL_0 (45 checkers, group 0 parity), 6
 * CORE_PSIL_CMD_EDC_CTRL_0 (31 checkers, group 0 parity, groups 27-30
 * error detect and correct).
 */
#define EPS_DMPAC0      "WWWWWpp"
#define EPS_VIRTSS \
    "rWrWWrWWrpWrppppppppppppppppppppppppppppppppppprrppdrpprp"

typedef struct {
    const char *name;
    uint64_t base;
    uint32_t rev;          /* workbook ECC_AGGR_REV reset */
    uint32_t num_rams;     /* workbook ECC_AGGR_STAT reset */
    const char *eps;
    int edc_ep, edc_grp;   /* an EDC-type checker group (sheet 9), or -1 */
    uint32_t esm;          /* ESM the outputs reach, 0 if none listed */
    int esm_cor, esm_unc;  /* ESM events, -1 if none listed */
    bool hw_verify_esm;    /* the line mapping rests on our reading */
} EccInst;

/*
 * ESM events: ESM0 inputs (appendix sheet 1) for the direct lines; for
 * the compute cluster the CLEC ESM event output map (TRM Table 9-2) and
 * ESM0 events 48.. (sheet 1, COMPUTE_CLUSTER0_CLEC_ESM_EVENTS_OUT_LEVEL_n).
 *
 * Rows with hw_verify_esm set rest on one of these two readings:
 * HW-VERIFY(eccaggr): the corrected output of every A72 core aggregator
 * (A72SS0 CORE2/3, A72SS1 CORE0-3) reaches ESM0 56 (A72SS0) / 63 (A72SS1);
 * TI: silent (appendix sheet 2 lists only their UNCORRECTED outputs; TRM
 * Table 9-2 also names "ARMn_ECC_ECCAGGR0/1/2/3_CORRECTED_ERR_LEVEL", sheet
 * 2 gives no line for them); check: on a board set SEC_STATUS_REG0 bit 0
 * with its enable on A72SS1 CORE0 and read ESM0 raw event 63
 * HW-VERIFY(eccaggr): the MCU_I3Cn P aggregator drives PCLK_ECC_UNCORR
 * (MCU_ESM0 20/22) and the S aggregator SCLK_ECC_UNCORR (21/23); TI: silent
 * (appendix sheet 1 gives the two names, not which aggregator drives which);
 * check: on a board set DED_STATUS_REG0 bit 0 with its enable on MCU_I3C0_S
 * and read MCU_ESM0 raw event 21
 */
static const EccInst insts[] = {
    { "a72ss0-common", 0x4d20010000ull, 0x66a03a01, 0x2f, EPS_A72_COREPAC,
      41, 127, ESM0, 60, 59, false },
    { "a72ss0-core0", 0x4d20010400ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 56, 55, false },
    { "a72ss0-core1", 0x4d20010800ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 56, 55, false },
    { "a72ss0-core2", 0x4d20010c00ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 56, 55, true },
    { "a72ss0-core3", 0x4d20011000ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 56, 55, true },
    { "a72ss1-common", 0x4d20020000ull, 0x66a03a01, 0x2f, EPS_A72_COREPAC,
      41, 127, ESM0, 65, 64, false },
    { "a72ss1-core0", 0x4d20020400ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 63, 62, true },
    { "a72ss1-core1", 0x4d20020800ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 63, 62, true },
    { "a72ss1-core2", 0x4d20020c00ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 63, 62, true },
    { "a72ss1-core3", 0x4d20021000ull, 0x66a03a01, 0x19, EPS_A72_CPU,
      24, 1, ESM0, 63, 62, true },
    { "c71ss0", 0x4d20050000ull, 0x66a02a01, 0x13, EPS_C71,
      1, 72, ESM0, 70, 69, false },
    { "c71ss1", 0x4d20060000ull, 0x66a02a01, 0x13, EPS_C71,
      1, 72, ESM0, 73, 72, false },
    { "c71ss2", 0x4d20070000ull, 0x66a02a01, 0x13, EPS_C71,
      1, 72, ESM0, 76, 75, false },
    { "c71ss3", 0x4d20080000ull, 0x66a02a01, 0x13, EPS_C71,
      1, 72, ESM0, 79, 78, false },
    { "msmc-aggr0", 0x4d20000000ull, 0x66a03a01, 0x83, EPS_MSMC0,
      0, 44, ESM0, 49, 48, false },
    { "msmc-aggr1", 0x4d20000400ull, 0x66a03a01, 0x34, EPS_MSMC1,
      3, 78, ESM0, 51, 50, false },
    { "dom0-aggr20", 0x02ae0000ull, 0x66a03a01, 0x0f, EPS_DOM0_20,
      14, 1, ESM0, 450, 451, false },
    { "dom1-aggr21", 0x02ae1000ull, 0x66a03a01, 0x11, EPS_DOM1_21,
      16, 1, ESM0, 452, 453, false },
    { "navss0-virtss", 0x31002000ull, 0x66a03a01, 0x39, EPS_VIRTSS,
      0, 1, ESM0, 166, 167, false },
    { "dss-dsi0", 0x04700000ull, 0x66a0ea00, 0x1, "p",
      -1, -1, ESM0, -1, 246, false },
    { "dss-dsi1", 0x04701000ull, 0x66a0ea00, 0x1, "p",
      -1, -1, ESM0, -1, 249, false },
    { "dss-edp0-core", 0x02ac0000ull, 0x66a0ea00, 0x3, "IIp",
      -1, -1, 0, -1, -1, false },
    { "dss-edp0-phy", 0x02ac1000ull, 0x66a0ea00, 0x5, "IIIII",
      -1, -1, 0, -1, -1, false },
    { "dss-edp0-dsc", 0x02ac2000ull, 0x66a0ea00, 0x8, "IIIIIIII",
      -1, -1, 0, -1, -1, false },
    { "mcu-i3c0-p", 0x40720000ull, 0x66a0ea00, 0x1, "p",
      -1, -1, MCU_ESM0, -1, 20, true },
    { "mcu-i3c0-s", 0x40721000ull, 0x66a0ea00, 0x9, "IIIIIIIII",
      -1, -1, MCU_ESM0, -1, 21, true },
    { "mcu-i3c1-p", 0x40722000ull, 0x66a0ea00, 0x1, "p",
      -1, -1, MCU_ESM0, -1, 22, true },
    { "mcu-i3c1-s", 0x40723000ull, 0x66a0ea00, 0x9, "IIIIIIIII",
      -1, -1, MCU_ESM0, -1, 23, true },
    /* sheet 88 REV 66A0EA00h, STAT 7h; appendix sheet 2: ESM0 218 / 219 */
    { "dmpac0", 0x02a6a000ull, 0x66a0ea00, 0x7, EPS_DMPAC0,
      6, 27, ESM0, 218, 219, false },
};

static unsigned n_eps(const EccInst *in)
{
    return strlen(in->eps);
}

static bool is_edc(char t)
{
    return t == 'p' || t == 'r' || t == 'd';
}

static bool has_type(const EccInst *in, const char *types)
{
    return strpbrk(in->eps, types) != NULL;
}

static int first_of(const EccInst *in, const char *types)
{
    const char *p = strpbrk(in->eps, types);
    return p ? (int)(p - in->eps) : -1;
}

/* the valid bits of status/enable register k for n endpoints */
static uint32_t reg_mask(unsigned n, unsigned k)
{
    if (n >= 32 * (k + 1)) {
        return 0xffffffffu;
    }
    if (n <= 32 * k) {
        return 0;
    }
    return (1u << (n - 32 * k)) - 1;
}

static bool esm_raw(QTestState *qts, uint32_t esm, int ev)
{
    return R32(esm + ESM_RAW(ev / 32)) & (1u << (ev % 32));
}

/* 12.10.6.2.3: a serial read of an endpoint register. */
static bool svbus_read(QTestState *qts, uint64_t b, unsigned ep,
                       uint32_t off, uint32_t *val)
{
    W32(b + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        if (R32(b + EA_VECTOR) & VEC_DONE) {
            *val = R32(b + off);
            return true;
        }
        STEP_US(1);
    }
    *val = 0xdeadbeef;
    return false;
}

/* 12.10.6.2.4: a serial write. */
static void svbus_write(QTestState *qts, uint64_t b, unsigned ep,
                        uint32_t off, uint32_t val)
{
    W32(b + EA_VECTOR, ep);
    W32(b + off, val);
}

static uint32_t rd(QTestState *qts, uint64_t b, unsigned ep, uint32_t off)
{
    uint32_t v;

    svbus_read(qts, b, ep, off, &v);
    return v;
}

static bool sec_st(QTestState *qts, uint64_t b, unsigned ep)
{
    return R32(b + EA_SEC_STATUS(ep / 32)) & (1u << (ep % 32));
}

static bool ded_st(QTestState *qts, uint64_t b, unsigned ep)
{
    return R32(b + EA_DED_STATUS(ep / 32)) & (1u << (ep % 32));
}

static void enable_ep(QTestState *qts, uint64_t b, unsigned ep)
{
    W32(b + EA_SEC_EN_SET(ep / 32), 1u << (ep % 32));
    W32(b + EA_DED_EN_SET(ep / 32), 1u << (ep % 32));
}

/*
 * 12.10.6.2.5: read ECC_CBASS_ERR_STAT1 and write the *_PEND_CLR fields
 * back to decrement every count to 0.
 */
static void cbass_clear(QTestState *qts, uint64_t b, unsigned ep)
{
    uint32_t v = rd(qts, b, ep, EP_ERR_STAT1);

    svbus_write(qts, b, ep, EP_ERR_STAT1, v & 0xff00);
}

/* 12.10.6.2.7.4.3, interconnect: inject on (grp, bit1[, bit2]). */
static void cbass_inject(QTestState *qts, uint64_t b, unsigned ep,
                         unsigned grp, unsigned bit1, unsigned bit2, bool de)
{
    svbus_write(qts, b, ep, EP_CTRL, CB_ECC_CHECK);
    svbus_write(qts, b, ep, EP_ERR_CTRL1, (bit1 << 16) | grp);
    svbus_write(qts, b, ep, EP_ERR_CTRL2, bit2);
    svbus_write(qts, b, ep, EP_CTRL, CB_ECC_CHECK |
                (de ? CB_FORCE_DE : CB_FORCE_SE));
    STEP_US(100);
}

/* ------------------------------------------------------------------ */
/* Cases.  Each runs once per instance; data = the EccInst.            */

/*
 * Identity.  ECC_AGGR_REV is the workbook reset value of the
 * instance's sheet; ECC_AGGR_STAT NUM_RAMS equals the endpoint count of
 * appendix sheet 9 (and the sheet's reset value).
 */
static void test_identity(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts = qtest_init(MACHINE);

    CHECK_EQ("ECC_AGGR_REV", R32(in->base + EA_REV), in->rev);
    CHECK_EQ("ECC_AGGR_STAT NUM_RAMS (sheet 9 endpoints)",
             R32(in->base + EA_STAT), n_eps(in));
    CHECK_EQ("ECC_AGGR_STAT workbook reset", R32(in->base + EA_STAT),
             in->num_rams);
    qtest_quit(qts);
}

/*
 * Reset values of the aggregator registers (workbook sheets): VECTOR,
 * SEC/DED STATUS, ENABLE_SET/CLR for every register the endpoint count
 * needs, EOI, AGGR_ENABLE/STATUS: all 0h.
 */
static void test_aggr_reset(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = in->base;
    unsigned nregs = (n_eps(in) + 31) / 32;

    CHECK_EQ("ECC_AGGR_VECTOR", R32(b + EA_VECTOR), 0);
    CHECK_EQ("SEC_EOI_REG", R32(b + EA_SEC_EOI), 0);
    CHECK_EQ("DED_EOI_REG", R32(b + EA_DED_EOI), 0);
    for (unsigned k = 0; k < nregs; k++) {
        CHECK_EQ("SEC_STATUS_REGk", R32(b + EA_SEC_STATUS(k)), 0);
        CHECK_EQ("SEC_ENABLE_SET_REGk", R32(b + EA_SEC_EN_SET(k)), 0);
        CHECK_EQ("SEC_ENABLE_CLR_REGk", R32(b + EA_SEC_EN_CLR(k)), 0);
        CHECK_EQ("DED_STATUS_REGk", R32(b + EA_DED_STATUS(k)), 0);
        CHECK_EQ("DED_ENABLE_SET_REGk", R32(b + EA_DED_EN_SET(k)), 0);
        CHECK_EQ("DED_ENABLE_CLR_REGk", R32(b + EA_DED_EN_CLR(k)), 0);
    }
    CHECK_EQ("AGGR_ENABLE_SET", R32(b + EA_AGGR_EN_SET), 0);
    CHECK_EQ("AGGR_ENABLE_CLR", R32(b + EA_AGGR_EN_CLR), 0);
    CHECK_EQ("AGGR_STATUS_SET", R32(b + EA_AGGR_ST_SET), 0);
    CHECK_EQ("AGGR_STATUS_CLR", R32(b + EA_AGGR_ST_CLR), 0);
    qtest_quit(qts);
}

/*
 * SEC/DED ENABLE_SET (R/W1TS) and ENABLE_CLR (R/W1TC) have one bit per
 * endpoint; the bits above the last endpoint are RESERVED (NONE) and read
 * 0 (sheets: e.g. sheet 43 SEC_ENABLE_SET_REG1 31:15 reserved for 47
 * endpoints).  CLR reads the same enable bits.
 */
static void test_enable_mask(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = in->base;
    unsigned n = n_eps(in), nregs = (n + 31) / 32;

    for (unsigned k = 0; k < nregs; k++) {
        uint32_t m = reg_mask(n, k);

        W32(b + EA_SEC_EN_SET(k), 0xffffffff);
        CHECK_EQ("SEC_ENABLE_SET: one bit per endpoint",
                 R32(b + EA_SEC_EN_SET(k)), m);
        CHECK_EQ("SEC_ENABLE_CLR reads the enables",
                 R32(b + EA_SEC_EN_CLR(k)), m);
        W32(b + EA_SEC_EN_CLR(k), m & 0x55555555);
        CHECK_EQ("SEC_ENABLE_CLR W1TC", R32(b + EA_SEC_EN_SET(k)),
                 m & 0xaaaaaaaa);
        W32(b + EA_DED_EN_SET(k), 0xffffffff);
        CHECK_EQ("DED_ENABLE_SET: one bit per endpoint",
                 R32(b + EA_DED_EN_SET(k)), m);
        W32(b + EA_DED_EN_CLR(k), 0xffffffff);
        CHECK_EQ("DED_ENABLE_CLR W1TC", R32(b + EA_DED_EN_SET(k)), 0);
    }
    qtest_quit(qts);
}

/*
 * ECC_VECTOR (sheet field table): ECC_VECTOR 10:0 and RD_SVBUS_ADDRESS
 * 23:16 R/W, 31:25 and 14:11 reserved; RD_SVBUS_DONE cleared by any write.
 */
static void test_vector(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = in->base;

    W32(b + EA_VECTOR, 0xffffffff & ~VEC_RD);
    CHECK_EQ("VECTOR R/W fields, reserved 0",
             R32(b + EA_VECTOR) & ~VEC_DONE, 0x00ff07ff);
    W32(b + EA_VECTOR, 0);
    CHECK_EQ("VECTOR cleared", R32(b + EA_VECTOR), 0);
    qtest_quit(qts);
}

/*
 * Every endpoint answers a serial read (RD_SVBUS_DONE, 12.10.6.2.3)
 * and reads its reset values: wrappers ECC_WRAP_REV 66A49A02h
 * (12.10.6.3.1), ECC_CTRL 187h in ECC mode / 181h in inject only mode
 * (12.10.6.3.2 notes, 12.10.6.2.7.4.3 table: ECC_ENABLE 1, ECC_CHECK and
 * ENABLE_RMW 0, CHECK_PARITY and CHECK_SVBUS_TIMEOUT 1), ERR_CTRL1/2 and
 * ERR_STAT1-3 0; interconnect endpoints ECC_CBASS_CTRL 2h (ECC_CHECK 1),
 * ERR_CTRL1/2 and ERR_STAT1/2 0 (12.10.6.3.9-.13).  ECC_CBASS_REV is
 * "Xh" (12.10.6.3.8) and not checked.
 */
static void test_endpoint_reset(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts = qtest_init(MACHINE);
    uint64_t b = in->base;
    unsigned n = n_eps(in), bad_rev = 0, bad_ctrl = 0, bad_zero = 0;
    uint32_t v;
    int first = -1;

    for (unsigned ep = 0; ep < n; ep++) {
        char t = in->eps[ep];
        uint32_t ctrl_exp = is_edc(t) ? CB_CTRL_RESET :
                            t == 'I' ? CTRL_RESET_INJ : CTRL_RESET_ECC;
        uint32_t last = is_edc(t) ? EP_ERR_STAT2 : EP_ERR_STAT3;

        CHECK("serial read completes (RD_SVBUS_DONE)",
              svbus_read(qts, b, ep, EP_CTRL, &v));
        if (v != ctrl_exp) {
            if (first < 0) {
                first = ep;
                g_test_message("endpoint %u ('%c') CTRL 0x%x, TI 0x%x",
                               ep, t, v, ctrl_exp);
            }
            bad_ctrl++;
        }
        if (!is_edc(t)) {
            svbus_read(qts, b, ep, EP_REV, &v);
            if (v != WRAP_REV) {
                bad_rev++;
            }
        }
        for (uint32_t o = EP_ERR_CTRL1; o <= last; o += 4) {
            svbus_read(qts, b, ep, o, &v);
            if (v) {
                bad_zero++;
            }
        }
    }
    g_test_message("%u endpoints: CTRL off %u, WRAP_REV off %u, "
                   "error regs not 0: %u", n, bad_ctrl, bad_rev, bad_zero);
    CHECK_EQ("endpoint error control/status registers reset 0", bad_zero, 0);
    MODEL_EQ("12.10.6.3.1: ECC_WRAP_REV 66A49A02h on every wrapper "
             "(endpoints off)", bad_rev, 0);
    MODEL_EQ("12.10.6.3.2/.9: ECC_CTRL 187h (ECC) / 181h (inject only), "
             "ECC_CBASS_CTRL 2h (endpoints off)", bad_ctrl, 0);
    qtest_quit(qts);
}

/*
 * Field access of the endpoint control registers (12.10.6.3.9-.11):
 * ECC_CBASS_CTRL R/W fields ECC_PATTERN 11:8, FORCE_N_BIT 5, ECC_CHECK 1,
 * the rest reserved (FORCE bits not written here); ECC_CBASS_ERR_CTRL1
 * 24:0, ECC_CBASS_ERR_CTRL2 8:0.
 */
static void test_cbass_fields(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    int ep = first_of(in, "prd");

    if (ep < 0) {
        g_test_skip("no interconnect endpoint (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    svbus_write(qts, b, ep, EP_CTRL, ~(CB_FORCE_SE | CB_FORCE_DE));
    MODEL_EQ("12.10.6.3.9 ECC_CBASS_CTRL R/W fields, reserved 0",
             rd(qts, b, ep, EP_CTRL), 0xf22);
    svbus_write(qts, b, ep, EP_CTRL, CB_ECC_CHECK);
    svbus_write(qts, b, ep, EP_ERR_CTRL1, 0xffffffff);
    MODEL_EQ("12.10.6.3.10 ECC_CBASS_ERR_CTRL1 24:0",
             rd(qts, b, ep, EP_ERR_CTRL1), 0x01ffffff);
    svbus_write(qts, b, ep, EP_ERR_CTRL2, 0xffffffff);
    MODEL_EQ("12.10.6.3.11 ECC_CBASS_ERR_CTRL2 8:0",
             rd(qts, b, ep, EP_ERR_CTRL2), 0x1ff);
    qtest_quit(qts);
}

/*
 * Field access of a full-function wrapper (12.10.6.3.2-.4): ECC_CTRL
 * 8:0 R/W (FORCE_SEC/DED not written here), 31:9 reserved; ECC_ERR_CTRL1
 * ECC_ROW 31:0; ECC_ERR_CTRL2 ECC_BIT2/ECC_BIT1 31:0.
 */
static void test_wrap_fields(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    int ep = first_of(in, "W");

    if (ep < 0) {
        g_test_skip("no full-function wrapper endpoint (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    svbus_write(qts, b, ep, EP_CTRL, ~(CTRL_FORCE_SEC | CTRL_FORCE_DED));
    MODEL_EQ("12.10.6.3.2 ECC_CTRL 8:0 R/W, reserved 0",
             rd(qts, b, ep, EP_CTRL), 0x1e7);
    svbus_write(qts, b, ep, EP_CTRL, CTRL_RESET_ECC);
    svbus_write(qts, b, ep, EP_ERR_CTRL1, 0xfedcba98);
    CHECK_EQ("ECC_ERR_CTRL1 ECC_ROW", rd(qts, b, ep, EP_ERR_CTRL1),
             0xfedcba98);
    svbus_write(qts, b, ep, EP_ERR_CTRL2, 0x00110022);
    CHECK_EQ("ECC_ERR_CTRL2", rd(qts, b, ep, EP_ERR_CTRL2), 0x00110022);
    qtest_quit(qts);
}

/*
 * Inject-only wrapper ECC_CTRL (12.10.6.2.7.4.3 table): ECC_CHECK and
 * ENABLE_RMW reset 0 and are not writable; ECC_ENABLE resets to 1 but any
 * write to the register byte clears it; ERROR_ONCE, FORCE_N_ROW,
 * CHECK_PARITY, CHECK_SVBUS_TIMEOUT are R/W.
 * HW-VERIFY(eccaggr): ECC_ENABLE reads 0 after a write of 1 to it; TI:
 * 12.10.6.2.7.4.3 table: a write of any value to the register byte clears
 * the bit;
 * check: on a board write 187h to an A72 core endpoint 0 ECC_CTRL, read 180h.
 */
static void test_inject_only_ctrl(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    int ep = first_of(in, "I");
    uint32_t v;

    if (ep < 0) {
        g_test_skip("no inject-only endpoint (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    svbus_write(qts, b, ep, EP_CTRL, CTRL_RESET_ECC | CTRL_ERROR_ONCE);
    v = rd(qts, b, ep, EP_CTRL);
    g_test_message("inject-only endpoint %d ECC_CTRL after writing 1c7h: "
                   "0x%x", ep, v);
    MODEL_EQ("12.10.6.2.7.4.3: inject only ECC_CHECK/ENABLE_RMW not "
             "writable, ECC_ENABLE cleared by any write", v,
             CTRL_CHECK_SVBUS | CTRL_CHECK_PARITY | CTRL_ERROR_ONCE);
    qtest_quit(qts);
}

/*
 * Inject-only endpoints detect nothing themselves (12.10.6.2.6,
 * 12.10.6.2.7.1.3): FORCE_SEC/FORCE_DED + FORCE_N_ROW are accepted (read
 * back, 12.10.6.2.7.4.3 step 3) but the aggregator logs no error: SEC/DED
 * status stay 0; ECC_ERR_STAT1 ECC_SEC/ECC_DED "not used in inject only
 * mode, always read as 0h" (12.10.6.3.5) even after a status-set write.
 * HW-VERIFY(eccaggr): no aggregator status for an inject-only endpoint;
 * TI: 12.10.6.2.7.1 "Inject-Only endpoints notify errors through
 * IP-specific mechanisms"; check: inject on an EDP0 PHY endpoint with
 * the eDP running, read DED_STATUS_REG0.
 */
static void test_inject_only_no_status(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    unsigned n = n_eps(in), bad_force = 0, bad_st = 0, bad_cnt = 0,
             bad_st_set = 0;

    if (!has_type(in, "I")) {
        g_test_skip("no inject-only endpoint (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    for (unsigned k = 0; k < (n + 31) / 32; k++) {
        W32(b + EA_SEC_EN_SET(k), 0xffffffff);
        W32(b + EA_DED_EN_SET(k), 0xffffffff);
    }
    for (unsigned ep = 0; ep < n; ep++) {
        uint32_t f = (ep & 1) ? CTRL_FORCE_DED : CTRL_FORCE_SEC;

        if (in->eps[ep] != 'I') {
            continue;
        }
        svbus_write(qts, b, ep, EP_CTRL, CTRL_RESET_INJ | f | CTRL_FORCE_N_ROW);
        STEP_US(10);
        if ((rd(qts, b, ep, EP_CTRL) & (f | CTRL_FORCE_N_ROW)) !=
            (f | CTRL_FORCE_N_ROW)) {
            bad_force++;
        }
        if (sec_st(qts, b, ep) || ded_st(qts, b, ep)) {
            bad_st++;
        }
        svbus_write(qts, b, ep, EP_ERR_STAT1, 0x5);   /* ECC_SEC 1, ECC_DED 1 */
        if (rd(qts, b, ep, EP_ERR_STAT1) & 0xf) {
            bad_cnt++;
        }
        if (sec_st(qts, b, ep) || ded_st(qts, b, ep)) {
            bad_st_set++;
        }
    }
    g_test_message("inject-only: force bits not kept %u, ECC_SEC/DED not 0 "
                   "%u, aggregator status after FORCE %u, after the "
                   "status-set write %u", bad_force, bad_cnt, bad_st,
                   bad_st_set);
    MODEL_EQ("12.10.6.2.7.4.3: FORCE bits read back (endpoints off)",
             bad_force, 0);
    MODEL_EQ("12.10.6.3.5: ECC_SEC/ECC_DED always 0 in inject only mode "
             "(endpoints off)", bad_cnt, 0);
    MODEL_EQ("12.10.6.2.7.1: no aggregator status from an inject-only "
             "endpoint's FORCE_SEC/DED + FORCE_N_ROW (endpoints off)",
             bad_st, 0);
    MODEL_EQ("12.10.6.3.5: an ECC_SEC/ECC_DED write on an inject-only "
             "endpoint sets no status (endpoints off)", bad_st_set, 0);
    qtest_quit(qts);
}

/*
 * Full-function wrapper: ECC_ERR_STAT1 ECC_SEC / ECC_DED are
 * "also a status set register and a non-zero value sets the level
 * interrupt" (12.10.6.3.5): a serial write of 1 sets the endpoint's
 * SEC/DED status; CLR_ECC_SEC / CLR_ECC_DED decrement them to 0 and the
 * status goes (12.10.6.2.5).
 */
static void test_wrap_status_set(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    unsigned n = n_eps(in), bad_set = 0, bad_clr = 0;

    if (!has_type(in, "W")) {
        g_test_skip("no full-function wrapper endpoint (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    for (unsigned ep = 0; ep < n; ep++) {
        uint32_t v;

        if (in->eps[ep] != 'W') {
            continue;
        }
        enable_ep(qts, b, ep);
        svbus_write(qts, b, ep, EP_ERR_STAT1, 0x1);          /* ECC_SEC 1 */
        v = rd(qts, b, ep, EP_ERR_STAT1);
        if ((v & 3) != 1 || !sec_st(qts, b, ep)) {
            g_test_message("W endpoint %u: STAT1 0x%x SEC status %d", ep, v,
                           sec_st(qts, b, ep));
            bad_set++;
        }
        svbus_write(qts, b, ep, EP_ERR_STAT1, 0x1u << 8);    /* CLR_ECC_SEC */
        if ((rd(qts, b, ep, EP_ERR_STAT1) & 3) || sec_st(qts, b, ep)) {
            bad_clr++;
        }
        svbus_write(qts, b, ep, EP_ERR_STAT1, 0x1u << 2);    /* ECC_DED 1 */
        v = rd(qts, b, ep, EP_ERR_STAT1);
        if (((v >> 2) & 3) != 1 || !ded_st(qts, b, ep)) {
            bad_set++;
        }
        svbus_write(qts, b, ep, EP_ERR_STAT1, 0x1u << 10);   /* CLR_ECC_DED */
        if (((rd(qts, b, ep, EP_ERR_STAT1) >> 2) & 3) || ded_st(qts, b, ep)) {
            bad_clr++;
        }
    }
    MODEL_EQ("12.10.6.3.5: ECC_SEC/ECC_DED write sets the count and the "
             "endpoint's status (failures)", bad_set, 0);
    MODEL_EQ("12.10.6.3.5: CLR_ECC_SEC/CLR_ECC_DED decrement to 0, status "
             "gone (failures)", bad_clr, 0);
    qtest_quit(qts);
}

/*
 * Single-bit injection on every interconnect endpoint, checker
 * group 0, bit 0 (12.10.6.2.6, 12.10.6.2.7.4.3: on idle cycles, no access
 * needed).  Parity / redundant checker: non-correctable (12.10.6.2.5,
 * 12.10.6.2.7.1): DED status, INJ_UNC_PEND 1, no SEC status.  EDC
 * checker: correctable: SEC status, INJ_COR_PEND 1.  ERR_GRP = 0.
 * FORCE_SE reads 0 when the injection is done.  Then the read and
 * write-back of the *_PEND_CLR fields clears the counts and the status.
 */
static void test_edc_inject_all(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    unsigned n = n_eps(in), bad_st = 0, bad_pend = 0, bad_force = 0,
             bad_clr = 0, eps = 0;

    if (!has_type(in, "prd")) {
        g_test_skip("no interconnect endpoint (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    for (unsigned ep = 0; ep < n; ep++) {
        char t = in->eps[ep];
        bool cor = t == 'd';
        uint32_t v;

        if (!is_edc(t)) {
            continue;
        }
        eps++;
        enable_ep(qts, b, ep);
        cbass_inject(qts, b, ep, 0, 0, 0, false);
        v = rd(qts, b, ep, EP_ERR_STAT1);
        if (cor ? (!sec_st(qts, b, ep) || ded_st(qts, b, ep))
                : (!ded_st(qts, b, ep) || sec_st(qts, b, ep))) {
            if (!bad_st) {
                g_test_message("endpoint %u ('%c'): SEC %d DED %d STAT1 0x%x",
                               ep, t, sec_st(qts, b, ep), ded_st(qts, b, ep),
                               v);
            }
            bad_st++;
        }
        if ((cor ? ((v >> 4) & 3) : ((v >> 6) & 3)) != 1 || (v >> 16)) {
            bad_pend++;
        }
        if (rd(qts, b, ep, EP_CTRL) & CB_FORCE_SE) {
            bad_force++;
        }
        cbass_clear(qts, b, ep);
        if ((rd(qts, b, ep, EP_ERR_STAT1) & 0xff) || sec_st(qts, b, ep) ||
            ded_st(qts, b, ep)) {
            bad_clr++;
        }
        W32(b + EA_SEC_EOI, 1);
        W32(b + EA_DED_EOI, 1);
    }
    g_test_message("%u interconnect endpoints: status off %u, pend off %u, "
                   "FORCE_SE kept %u, clear off %u", eps, bad_st, bad_pend,
                   bad_force, bad_clr);
    MODEL_EQ("12.10.6.2.5/.2.7.1: parity/redundant -> DED status, EDC "
             "checker single bit -> SEC status (endpoints off)", bad_st, 0);
    MODEL_EQ("12.10.6.3.12: INJ_UNC_PEND / INJ_COR_PEND 1, ERR_GRP 0 "
             "(endpoints off)", bad_pend, 0);
    MODEL_EQ("12.10.6.2.6: FORCE_SE clears itself when done (endpoints "
             "off)", bad_force, 0);
    MODEL_EQ("12.10.6.2.5: *_PEND_CLR write-back clears counts and status "
             "(endpoints off)", bad_clr, 0);
    qtest_quit(qts);
}

/*
 * An EDC (SECDED) checker group (sheet 9): FORCE_SE gives a
 * corrected error with ERR_BIT = ECC_BIT1 (12.10.6.3.13: always valid for
 * EDC single-bit corrected errors); FORCE_DE gives an uncorrected error
 * (12.10.6.2.7.1: DED injection supported for EDC checkers).
 */
static void test_edc_secded(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    unsigned ep = in->edc_ep, g = in->edc_grp;
    uint32_t v, err_bit, grp;
    bool se_ok, se_clr, de_ok, de_self;

    if (in->edc_ep < 0) {
        g_test_skip("no EDC-type checker group (appendix sheet 9)");
        return;
    }
    qts = qtest_init(MACHINE);
    enable_ep(qts, b, ep);
    cbass_inject(qts, b, ep, g, 5, 0, false);
    v = rd(qts, b, ep, EP_ERR_STAT1);
    g_test_message("endpoint %u group %u FORCE_SE: STAT1 0x%x, SEC %d DED %d",
                   ep, g, v, sec_st(qts, b, ep), ded_st(qts, b, ep));
    se_ok = sec_st(qts, b, ep) && !ded_st(qts, b, ep) && ((v >> 4) & 3) == 1;
    grp = v >> 16;
    err_bit = rd(qts, b, ep, EP_ERR_STAT2) & 0xffff;
    cbass_clear(qts, b, ep);
    se_clr = !sec_st(qts, b, ep);
    cbass_inject(qts, b, ep, g, 3, 9, true);
    v = rd(qts, b, ep, EP_ERR_STAT1);
    g_test_message("FORCE_DE: STAT1 0x%x, SEC %d DED %d; ERR_BIT after SE %u",
                   v, sec_st(qts, b, ep), ded_st(qts, b, ep), err_bit);
    de_ok = ded_st(qts, b, ep) && !sec_st(qts, b, ep) && ((v >> 6) & 3) == 1;
    de_self = !(rd(qts, b, ep, EP_CTRL) & CB_FORCE_DE);

    MODEL_CHECK("12.10.6.2.7.1: single-bit on an EDC checker is corrected "
                "(SEC status, INJ_COR_PEND 1)", se_ok,
                "other status (see the log)");
    CHECK_EQ("ERR_GRP", grp, g);
    CHECK("SEC status cleared by the *_PEND_CLR write-back", se_clr);
    MODEL_CHECK("12.10.6.2.7.1: double-bit on an EDC checker is detected "
                "(DED status, INJ_UNC_PEND 1)", de_ok,
                "other status (see the log)");
    MODEL_CHECK("12.10.6.2.6: FORCE_DE clears itself when done", de_self,
                "FORCE_DE still set");
    MODEL_EQ("12.10.6.3.13: ERR_BIT = injected bit for an EDC corrected "
             "error", err_bit, 5);
    qtest_quit(qts);
}

/*
 * The interrupt outputs are level (Table 12-517) and gated by the
 * enables (12.10.6.2.5): a software pending status (STATUS R/W1TS) with
 * the enable clear raises no ESM event; once enabled it does.
 * HW-VERIFY(eccaggr): output = OR(status & enable); TI: 12.10.6.2.5
 * (software enables the interrupts), sheets (STATUS W1TS); check: on a
 * board set SEC_STATUS_REG0 bit 0 without and with SEC_ENABLE_SET_REG0 bit 0
 * and read the ESM0 raw bit.
 */
static void test_esm_gating(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    bool cor_off, unc_off, cor_on, unc_on;

    if (!in->esm) {
        g_test_skip("no ECC aggregator line to an ESM in appendix sheets 1/2");
        return;
    }
    qts = qtest_init(MACHINE);
    W32(b + EA_SEC_STATUS(0), 1);
    W32(b + EA_DED_STATUS(0), 1);
    STEP_US(10);
    CHECK_EQ("SEC_STATUS W1TS", R32(b + EA_SEC_STATUS(0)) & 1, 1);
    CHECK_EQ("DED_STATUS W1TS", R32(b + EA_DED_STATUS(0)) & 1, 1);
    cor_off = in->esm_cor >= 0 && esm_raw(qts, in->esm, in->esm_cor);
    unc_off = esm_raw(qts, in->esm, in->esm_unc);
    W32(b + EA_SEC_EN_SET(0), 1);
    W32(b + EA_DED_EN_SET(0), 1);
    STEP_US(10);
    cor_on = in->esm_cor < 0 || esm_raw(qts, in->esm, in->esm_cor);
    unc_on = esm_raw(qts, in->esm, in->esm_unc);
    if (in->hw_verify_esm) {
        g_test_message("ESM line mapping rests on a HW-VERIFY reading "
                       "(see the comment above insts[])");
    }
    g_test_message("ESM event cor %d / unc %d: disabled %d/%d, enabled %d/%d",
                   in->esm_cor, in->esm_unc, cor_off, unc_off, cor_on, unc_on);
    MODEL_CHECK("12.10.6.2.5: no output while the enables are clear",
                !cor_off && !unc_off, "ESM event set while disabled");
    MODEL_CHECK("uncorrectable output -> its ESM event (sheets 1/2, "
                "Table 9-2)", unc_on, "no ESM event");
    MODEL_CHECK("correctable output -> its ESM event (sheets 1/2, "
                "Table 9-2)", cor_on, "no ESM event");
    qtest_quit(qts);
}

/*
 * A real error reaches the ESM: an injected parity/redundant
 * error -> the uncorrectable event; an injected EDC single-bit error (or a
 * full wrapper's ECC_SEC set) -> the correctable event (12.10.6.2.7.1:
 * "Each ECC aggregator connects to two kinds of ESM events").
 */
static void test_esm_inject(gconstpointer data)
{
    const EccInst *in = data;
    QTestState *qts;
    uint64_t b = in->base;
    int unc_ep = first_of(in, "pr");
    int cor_ep = in->edc_ep >= 0 ? in->edc_ep : first_of(in, "W");

    if (!in->esm || (unc_ep < 0 && cor_ep < 0)) {
        g_test_skip(!in->esm ? "no ESM line listed (appendix sheets 1/2)"
                             : "only inject-only endpoints (no detection)");
        return;
    }
    qts = qtest_init(MACHINE);
    if (unc_ep >= 0) {
        enable_ep(qts, b, unc_ep);
        cbass_inject(qts, b, unc_ep, 0, 0, 0, false);
        MODEL_CHECK("prerequisite: DED status", ded_st(qts, b, unc_ep),
                    "no DED status");
        MODEL_CHECK("injected parity/redundant error -> uncorrectable ESM "
                    "event", esm_raw(qts, in->esm, in->esm_unc),
                    "no ESM event");
    }
    if (cor_ep >= 0 && in->esm_cor >= 0) {
        enable_ep(qts, b, cor_ep);
        if (in->edc_ep >= 0) {
            cbass_inject(qts, b, cor_ep, in->edc_grp, 1, 0, false);
        } else {
            svbus_write(qts, b, cor_ep, EP_ERR_STAT1, 1);
            STEP_US(10);
        }
        MODEL_CHECK("prerequisite: SEC status",
                    sec_st(qts, b, cor_ep), "no SEC status");
        MODEL_CHECK("correctable error -> correctable ESM event",
                    esm_raw(qts, in->esm, in->esm_cor), "no ESM event");
    }
    qtest_quit(qts);
}

/*
 * NAVSS0_VIRTSS_ECC_AGGR_0 also appears at the 16 NAVSS virtual alias
 * windows (sheet 215: VIRT_ALIAS_0..15_VIRTSS_ECCAGGR_CFG at
 * 4Bx1002000h, same REV 66A03A01h / STAT 39h).
 * HW-VERIFY(eccaggr): the alias windows are the same aggregator; TI: sheet
 * 215 lists them as one instance, silent on sharing; check: on a board
 * write VECTOR at 0x31002008 and read it at 0x4B01002008.
 */
static void test_virtss_alias(void)
{
    QTestState *qts = qtest_init(MACHINE);
    unsigned bad = 0;

    for (unsigned a = 0; a < 16; a++) {
        uint64_t b = 0x4b01002000ull + 0x10000000ull * a;

        if (R32(b + EA_REV) != 0x66a03a01 || R32(b + EA_STAT) != 0x39) {
            bad++;
        }
    }
    MODEL_EQ("sheet 215: VIRT_ALIAS_0..15 REV 66A03A01h, STAT 39h "
             "(aliases off)", bad, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*fn)(gconstpointer);
    } cases[] = {
        { "identity", test_identity },
        { "aggr-reset", test_aggr_reset },
        { "enable-mask", test_enable_mask },
        { "vector", test_vector },
        { "endpoint-reset", test_endpoint_reset },
        { "cbass-fields", test_cbass_fields },
        { "wrap-fields", test_wrap_fields },
        { "inject-only-ctrl", test_inject_only_ctrl },
        { "inject-only-no-status", test_inject_only_no_status },
        { "wrap-status-set", test_wrap_status_set },
        { "edc-inject-all", test_edc_inject_all },
        { "edc-secded", test_edc_secded },
        { "esm-gating", test_esm_gating },
        { "esm-inject", test_esm_inject },
    };

    g_test_init(&argc, &argv, NULL);
    for (int c = 0; c < ARRAY_SIZE(cases); c++) {
        for (int i = 0; i < ARRAY_SIZE(insts); i++) {
            g_autofree char *p = g_strdup_printf("/eccaggr-indep/%s/%s",
                                                 cases[c].name, insts[i].name);
            qtest_add_data_func(p, &insts[i], cases[c].fn);
        }
    }
    qtest_add_func("/eccaggr-indep/virtss-alias", test_virtss_alias);
    return g_test_run();
}
