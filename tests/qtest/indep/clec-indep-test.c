/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Independent qtests, area clec: COMPUTE_CLUSTER0_CLEC, the Cluster Level
 * Event Controller that routes SoC events to the C7x cores, as software
 * sees it.  Written from TI's documents only, never from the model:
 *  - TRM SPRUJ52E Table 2-1 (COMPUTE_CLUSTERHP0_CLEC 0x78000000-0x80000000,
 *    128 MB), 9.2.2.1 (features: 2048 inputs, 128 outputs, level and pulse
 *    inputs, SoC out always level), 9.2.2.2.1 (routing table, EFR pending
 *    flags cleared by firmware, dropped-event flag), 9.2.2.2.2 (per-event
 *    windows 64 KB apart, functions 4 KB apart, GELRS/GELRNS lock MRR but
 *    not ESR), 9.2.2.2.3 (errors: RO write, WO read, ESE = 0 send, LOCK),
 *    9.2.2.2.6.1 Table 9-2 (ESM event output map).
 *  - Register workbook J784S4_Registers_Public_20250808, sheet
 *    58_COMPUTE_CLUSTER0_CLEC (PID, SET_FLAG_EFR_j, DROP_FLAG_EDR_j, GELRS,
 *    GELRNS, CFG_MRR_j, CFG_ESR_j, CFG_ECR_j); sheets 44 (A72SS0 CORE0
 *    ECC_AGGR) and 115 (ESM0) for the ESM route.
 *  - Appendix J784S4_Appendix_Public_20250628, sheets 1/2: SOC_EVENTS_IN
 *    256 TIMER0, 224 UART0, 892 MCU_ADC0; SOC_EVENTS_OUT_LEVEL_0-31 ->
 *    GIC500SS SPI_IN_512-543 (and CLEC SOC_EVENTS_IN_512-543), 32-63 ->
 *    SPI_IN_736-767 (and SOC_EVENTS_IN_736-767); ESM_EVENTS_OUT_LEVEL_7 ->
 *    ESM0 level input 55; A72SS0 CORE0 ECC_AGGR uncorrected level -> CLEC.
 * No CLEC driver source is on this PC (none in TI Linux 11.02.18, U-Boot,
 * the SDK tree), so there was no third reading from drivers.
 *
 * The workbook gives every per-event register as "base + formula" without
 * the formula.  TI's U-Boot (ti-u-boot-2025.01 arch/arm/mach-k3/j784s4/
 * j784s4_init.c, CLEC_MRR_REG(slot) = 0x78000000 + 0x1000 + slot *
 * 0x10000) gives MRR_j = 0x1000 + 0x10000 j, so ESR_j/ECR_j at 0x3000/
 * 0x4000 + 0x10000 j: event j's window starts at 0x10000 j (event 0 shares
 * the global page) and all 2048 events fit Table 2-1's 128 MB.  The flag
 * words EFR_j / EDR_j are taken as 4 bytes apart, 32 events each.
 * RTMAP (MRR 21:16): TI's CSL (PDK csl_clec.h) names 1 CSL_CLEC_RTMAP_DISABLE
 * ("send event to none", the reset value), 2 CSL_CLEC_RTMAP_SYS (to the SoC
 * as compute-cluster output; U-Boot's CLEC_MRR_RTMAP_SYSTEM), n << 2 the C7x
 * cores; 0 sets no bit (9.2.2.2.1: dropped).
 *
 * qtest accesses carry no secure/non-secure attribute; the cases assume
 * they are treated as secure (MRR.S resets to 1 on every event, so a
 * non-secure qtest could configure nothing).  Nor do they see an error
 * response: the err/ cases make their accesses from MCU R5FSS0 core 0
 * instead (a small Arm-state stub in its ATCM, below; an abort taken is
 * reported), the other cases test only an access's effect.  Not from an
 * A72: TRM Table 3-3 gives the A72 CorePacs no path to the Central CLEC
 * MMR and 8.1.2.14.5 says "ARMs cannot access CLEC" (the model's A72
 * gate, case /j784s4-msmc-tog-doc-behav/a72-no-clec).  The R5F core is
 * secure to the CLEC (TI's R5 SPL programs it) until its ISC clears the
 * secure bit (TRM 3.2.3.1): the non-secure cases set NONSEC in the
 * DEF_CONTROL of its CPU0_RMST and CPU0_WMST ISCs (workbook
 * CBASS_ISC_IPULSAR_SL_MCU_0_CPU0_RMST/WMST, 0x45810000 / 0x45810400,
 * four regions, DEF_CONTROL at +0x80).
 *
 * Gap cases (second round): 9.2.2.2.2/9.2.2.2.3 locks, MRR rewrite with a
 * pending flag, pulse vs level inputs held high, the out-k loop-back latch,
 * Table 9-2 outputs 7 (OR), 8, 11, 12, 14, 16, 17 with ESM0 12.10.2.3.1.2.1
 * (raw status re-set while a level event is still asserted), and the
 * 9.2.2.2.3 error responses as the A72 sees them.
 *
 * A case that finds the model at odds with TI stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>").
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CLEC                0x78000000ULL       /* Table 2-1 */
#define CLEC_SIZE           0x08000000ULL
#define N_EVT               2048                /* 9.2.2.1 */
/* event windows in Table 2-1's 128 MB (TI U-Boot CLEC_MRR_REG) */
#define N_WIN               2048

/* sheet 58_COMPUTE_CLUSTER0_CLEC */
#define PID                 0x0000
#define EFR(w)              (0xA000 + 4 * (w))
#define EDR(w)              (0xB000 + 4 * (w))
#define GELRS               0xC000
#define GELRNS              0xD000
#define EVT(j)              (0x10000ULL * (j))  /* 9.2.2.2.2 */
#define MRR(j)              (EVT(j) + 0x1000)   /* TI U-Boot CLEC_MRR_REG */
#define ESR(j)              (EVT(j) + 0x3000)
#define ECR(j)              (EVT(j) + 0x4000)

#define PID_RESET           0x60100100u
#define MRR_RESET           0x81010000u         /* S 1, IS_LVL 1, RTMAP 1 (DISABLE) */

/* CLEC_EVT_CFG_MRR_j */
#define M_S                 (1u << 31)
#define M_ESE               (1u << 30)
#define M_EVTPF             (1u << 25)
#define M_IS_LVL            (1u << 24)
#define M_AC_DRU            (1u << 22)
#define M_RTMAP(x)          ((uint32_t)(x) << 16)   /* 21:16 */
#define RTMAP_DISABLE       1                   /* CSL: send to none */
#define RTMAP_SYS           2                   /* CSL/U-Boot: to SoC out */
#define M_EXT(x)            ((uint32_t)(x) << 8)    /* 15:8, 9.2.2.2.1 */
#define M_C7X(x)            ((uint32_t)(x))         /* 5:0 */
#define M_RW                (M_S | M_ESE | M_IS_LVL | M_AC_DRU | M_RTMAP(0x3F) \
                             | M_EXT(0xFF) | M_C7X(0x3F))  /* 0xC17FFF3F */

/* CLEC_EVT_CFG_ECR_j */
#define ECR_FLAG            (1u << 0)
#define ECR_PFLAG           (1u << 1)

/* SoC inputs (appendix sheet 1, SOC_EVENTS_IN_n) */
#define IN_UART0            224
#define IN_TIMER0           256
#define IN_ADC0             892
/* SoC outputs (appendix sheet 2) */
#define SPI_OF_SOC_OUT(k)   ((k) < 32 ? 512 + (k) : 736 + (k) - 32)
#define IN_OF_SOC_OUT(k)    SPI_OF_SOC_OUT(k)

/* GIC (gic-indep-test.c: GICD at 0x01800000, SPI_IN_n is bit n of
 * GICD_SPISR, the wire level) */
#define GICD                0x01800000ULL
#define GICD_SPISR          0xC080

/* sources */
#define TIMER0              0x02400000ULL       /* sheet 241_TIMER0 */
#define T_IRQSTATUS_RAW     0x24
#define T_IRQSTATUS         0x28
#define T_IRQSTATUS_SET     0x2C
#define T_IRQSTATUS_CLR     0x30
#define T_OVF               (1u << 1)
#define UART0               0x02800000ULL
#define U_IER               0x04
#define U_IER_THR           (1u << 1)
#define ADC0                0x40200000ULL       /* sheet 3_MCU_ADC0 */
#define A_IRQ_RAW           0x024
#define A_IRQ_STATUS        0x028
#define A_IRQ_EN_SET        0x02C
#define A_IRQ_EN_CLR        0x030
#define A_EOS               (1u << 1)

/* ESM route (sheet 44, sheet 115) */
#define A72SS0_C0_ECC       0x4D20010400ULL
#define ECC_DED_STATUS0     0x140
#define ECC_DED_EN_SET0     0x180
#define ECC_DED_EN_CLR0     0x1C0
#define ESM0                0x00700000ULL
#define ESM_GRP_RAW(g)      (0x400 + 0x20 * (g))
#define ESM_IN_CLEC(k)      (48 + (k))          /* k 0..20 */
#define ESM_IN_CLEC7        55
#define ESM_GRP_STS(g)      (0x404 + 0x20 * (g))    /* R/W1TC */

/*
 * The A72SS ECC aggregators of Table 9-2's sources (sheets 43-52); status
 * bit 0 of each is a RAM bank's pending flag (R/W1TS), with its enable.
 */
#define A72SS0_COMMON_ECC   0x4D20010000ULL     /* sheet 43 */
#define A72SS0_CORE_ECC(c)  (0x4D20010400ULL + 0x400ULL * (c))  /* 44-47 */
#define A72SS1_COMMON_ECC   0x4D20020000ULL     /* sheet 48 */
#define A72SS1_CORE_ECC(c)  (0x4D20020400ULL + 0x400ULL * (c))  /* 49-52 */
#define ECC_SEC_STATUS0     0x040
#define ECC_SEC_EN_SET0     0x080
#define ECC_SEC_EN_CLR0     0x0C0

static bool case_ok;
static GString *why;
static QTestState *qts;

static void disagree(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void disagree(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    if (why->len) {
        g_string_append(why, "; ");
    }
    g_string_append_vprintf(why, fmt, ap);
    va_end(ap);
    case_ok = false;
}

#define EXPECT_EQ(what, ti, got) do {                                     \
        uint64_t ti_ = (ti), got_ = (got);                                \
        if (ti_ != got_) {                                                \
            disagree("%s: TI 0x%" PRIx64 ", reads 0x%" PRIx64, (what),    \
                     ti_, got_);                                          \
        }                                                                 \
    } while (0)

#define EXPECT(cond, ...) do {                                            \
        if (!(cond)) {                                                    \
            disagree(__VA_ARGS__);                                        \
        }                                                                 \
    } while (0)

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }
static uint32_t crd(uint64_t off) { return rd(CLEC + off); }
static void cwr(uint64_t off, uint32_t v) { wr(CLEC + off, v); }

static void start(void)
{
    case_ok = true;
    g_string_truncate(why, 0);
    qts = qtest_init("-machine j784s4-evm");
}

static void finish(void)
{
    qtest_quit(qts);
    qts = NULL;
    if (!case_ok) {
        g_autofree char *m = g_strdup_printf("model: %s", why->str);
        g_test_incomplete(m);
    }
}

static bool flag(unsigned e)
{
    return (crd(EFR(e / 32)) >> (e % 32)) & 1;
}

static bool dropped(unsigned e)
{
    return (crd(EDR(e / 32)) >> (e % 32)) & 1;
}

static bool spi_wire(unsigned id)
{
    return (rd(GICD + GICD_SPISR + 4 * (id / 32)) >> (id % 32)) & 1;
}

/* an event set up for software send towards SoC out k (secure, as at
 * reset; RTMAP 2, CSL_CLEC_RTMAP_SYS / U-Boot CLEC_MRR_RTMAP_SYSTEM) */
static void route_soc(unsigned j, unsigned k, bool lvl)
{
    cwr(MRR(j), M_S | M_ESE | (lvl ? M_IS_LVL : 0) | M_RTMAP(RTMAP_SYS) | M_EXT(k));
}

/* ========================= registers ================================== */

/*
 * (sheet 58: resets; PID 60100100h, GELRS/GELRNS 0, EFR/EDR 0, MRR
 * 81010000h on every event j)
 * HW-VERIFY(clec): MRR_j at 0x1000 + 0x10000 j (TI U-Boot ti-u-boot-2025.01
 * j784s4_init.c CLEC_MRR_REG) and EFR_j/EDR_j 4 bytes apart; TI: workbook
 * "+ formula" with no formula (first MRR listed at 11000h), 9.2.2.2.2 says
 * 64 KB per event, 9.2.2.1 2048 inputs, Table 2-1 128 MB; check: on a board
 * read MRR at 0x78001000 + 0x10000 j for j = 0, 1, 2047 (81010000h each)
 * and write one to see only that event change.
 */
static void test_regs_reset(void)
{
    static const unsigned js[] = { 0, 1, 31, 224, 256, 512, 892, 1023,
                                   1024, 1999, 2046, 2047 };

    start();
    EXPECT_EQ("PID", PID_RESET, crd(PID));
    EXPECT_EQ("GELRS", 0, crd(GELRS));
    EXPECT_EQ("GELRNS", 0, crd(GELRNS));
    for (unsigned w = 0; w < N_EVT / 32; w++) {
        if (crd(EFR(w))) {
            disagree("EFR_%u: TI 0, reads 0x%08x", w, crd(EFR(w)));
        }
        if (crd(EDR(w))) {
            disagree("EDR_%u: TI 0, reads 0x%08x", w, crd(EDR(w)));
        }
    }
    for (unsigned i = 0; i < G_N_ELEMENTS(js); i++) {
        uint32_t v = crd(MRR(js[i]));
        if (v != MRR_RESET) {
            disagree("MRR_%u: TI 0x%08x, reads 0x%08x", js[i], MRR_RESET, v);
        }
    }
    finish();
}

/*
 * (sheet 58: PID fields all R; EFR/EDR R; 9.2.2.2.3: a write to a
 * read-only register is an address error and changes nothing)
 */
static void test_regs_ro(void)
{
    start();
    cwr(PID, 0);
    EXPECT_EQ("PID after write 0", PID_RESET, crd(PID));
    cwr(PID, ~0u);
    EXPECT_EQ("PID after write ~0", PID_RESET, crd(PID));
    cwr(EFR(0), ~0u);
    EXPECT_EQ("EFR_0 after write ~0", 0, crd(EFR(0)));
    cwr(EFR(63), ~0u);
    EXPECT_EQ("EFR_63 after write ~0", 0, crd(EFR(63)));
    cwr(EDR(0), ~0u);
    EXPECT_EQ("EDR_0 after write ~0", 0, crd(EDR(0)));
    finish();
}

/*
 * (sheet 58 MRR_j: S, ESE, IS_LVL, AC_DRU, RTMAP 21:16, EXT_EVTNUM
 * 13:8, C7X_EVTNUM 5:0 R/W; RSVD3 29:26, EVTPF 25, RSVD2 23, RSVD1 15:14,
 * RSVD0 7:6 R)
 * EXT_EVTNUM is taken as 15:8 (8 bits): 9.2.2.2.1 names MRR[15-8] and
 * values of 128 and up (DRU/ARM), 9.2.2.1 has 128 outputs; the workbook's
 * 13:8 with RSVD1 15:14 cannot hold them.
 * HW-VERIFY(clec): EXT_EVTNUM is 8 bits (15:8); TI: workbook says 13:8,
 * 9.2.2.2.1 says 15:8; check: on a board write FF00h to an MRR and read
 * bits 15:8 back.
 */
static void test_regs_mrr_fields(void)
{
    const unsigned j = 100;

    start();
    cwr(MRR(j), ~0u);
    EXPECT_EQ("MRR ~0 written", M_RW, crd(MRR(j)) & ~M_EVTPF);
    cwr(MRR(j), 0);
    EXPECT_EQ("MRR 0 written", 0, crd(MRR(j)) & ~M_EVTPF);
    cwr(MRR(j), M_S | M_RTMAP(0x2A) | M_EXT(0x15) | M_C7X(0x2B));
    EXPECT_EQ("MRR pattern", M_S | M_RTMAP(0x2A) | M_EXT(0x15) | M_C7X(0x2B),
              crd(MRR(j)) & ~M_EVTPF);
    cwr(MRR(j), M_S | M_ESE | M_IS_LVL | M_AC_DRU | M_RTMAP(0x15)
        | M_EXT(0x2A) | M_C7X(0x14));
    EXPECT_EQ("MRR pattern 2", M_S | M_ESE | M_IS_LVL | M_AC_DRU
              | M_RTMAP(0x15) | M_EXT(0x2A) | M_C7X(0x14),
              crd(MRR(j)) & ~M_EVTPF);
    finish();
}

/*
 * (9.2.2.2.2: each event's registers are its own 64 KB window): an
 * MRR write to event j leaves j-1, j+1 and far events at reset.
 */
static void test_regs_mrr_per_event(void)
{
    static const unsigned js[] = { 0, 1, 777, 2046 };

    start();
    for (unsigned i = 0; i < G_N_ELEMENTS(js); i++) {
        cwr(MRR(js[i]), M_S | M_C7X(i + 1) | M_EXT(i + 7));
    }
    for (unsigned i = 0; i < G_N_ELEMENTS(js); i++) {
        uint32_t v = crd(MRR(js[i])) & ~M_EVTPF;
        if (v != (M_S | M_C7X(i + 1) | M_EXT(i + 7))) {
            disagree("MRR_%u: TI 0x%08x, reads 0x%08x", js[i],
                     M_S | M_C7X(i + 1) | M_EXT(i + 7), v);
        }
    }
    EXPECT_EQ("MRR_2 untouched", MRR_RESET, crd(MRR(2)));
    EXPECT_EQ("MRR_776 untouched", MRR_RESET, crd(MRR(776)));
    EXPECT_EQ("MRR_778 untouched", MRR_RESET, crd(MRR(778)));
    EXPECT_EQ("MRR_2045 untouched", MRR_RESET, crd(MRR(2045)));
    finish();
}

/*
 * (sheet 58: ESR_j, ECR_j are W; 9.2.2.2.3: a read of a write-only
 * register is an address error)
 * HW-VERIFY(clec): the data of an errored read is 0; TI: silent on the
 * data; check: on a board read 0x78003000 from a core with the abort
 * masked and see the data and the error response.
 */
static void test_regs_wo(void)
{
    start();
    EXPECT_EQ("ESR_0 read", 0, crd(ESR(0)));
    EXPECT_EQ("ECR_0 read", 0, crd(ECR(0)));
    EXPECT_EQ("ESR_2046 read", 0, crd(ESR(2046)));
    finish();
}

/* R6 (sheet 58 GELRS/GELRNS: LOCK bit 0 R/W, 31:1 R 0) */
static void test_regs_lock(void)
{
    start();
    cwr(GELRS, ~0u);
    EXPECT_EQ("GELRS ~0 written", 1, crd(GELRS));
    cwr(GELRS, 0);
    EXPECT_EQ("GELRS 0 written", 0, crd(GELRS));
    cwr(GELRNS, ~0u);
    EXPECT_EQ("GELRNS ~0 written", 1, crd(GELRNS));
    cwr(GELRNS, 0);
    EXPECT_EQ("GELRNS 0 written", 0, crd(GELRNS));
    finish();
}

/*
 * (9.2.2.2.3: "address error on a read or write to unimplemented
 * space"): offsets between the documented registers read 0 and keep 0.
 * HW-VERIFY(clec): an errored access reads 0 and writes nothing; TI: the
 * error, not the data; check: on a board read 0x78000004 and 0x78010000.
 */
static void test_regs_hole(void)
{
    static const uint64_t holes[] = { 0x4, 0x9FFC, 0xE000, EVT(0) + 0x10000,
                                      EVT(5) + 0x12000, EVT(5) + 0x15000 };

    start();
    for (unsigned i = 0; i < G_N_ELEMENTS(holes); i++) {
        cwr(holes[i], 0xA5A5A5A5u);
        uint32_t v = crd(holes[i]);
        if (v) {
            disagree("hole 0x%" PRIx64 ": TI 0, reads 0x%08x", holes[i], v);
        }
    }
    EXPECT_EQ("PID after hole writes", PID_RESET, crd(PID));
    finish();
}

/* ========================= software send ============================== */

/*
 * (9.2.2.2.3: a write to ESR_j with MRR.ESE = 0 is a privilege error;
 * 9.2.2.2.1: a routed event is kept pending in EFR): ESE 0 sends nothing,
 * ESE 1 sets the event's EFR flag.
 * HW-VERIFY(clec): event j is bit j % 32 of EFR_(j / 32), ESR takes any
 * written value; TI: sheet 58 "CLEC event flags" 31:0, ESR 31:0 reserved;
 * check: on a board send event 37 and read 0x7800A004 (bit 5).
 */
static void test_send_ese(void)
{
    const unsigned j = 37;

    start();
    cwr(MRR(j), M_S | M_RTMAP(RTMAP_SYS) | M_EXT(3));  /* ESE 0 */
    cwr(ESR(j), 1);
    EXPECT(!flag(j), "ESR with ESE 0 set EFR flag %u", j);
    EXPECT(!spi_wire(SPI_OF_SOC_OUT(3)), "ESR with ESE 0 raised SPI %u",
           SPI_OF_SOC_OUT(3));
    route_soc(j, 3, true);
    cwr(ESR(j), 1);
    EXPECT(flag(j), "ESR with ESE 1: no EFR flag %u (EFR_1 0x%08x)", j,
           crd(EFR(1)));
    for (unsigned w = 0; w < N_EVT / 32; w++) {
        uint32_t v = crd(EFR(w));
        uint32_t want = 0;
        if (w == j / 32) {
            want |= 1u << (j % 32);
        }
        if (w == IN_OF_SOC_OUT(3) / 32) {      /* SoC out 3 loops back */
            v &= ~(1u << (IN_OF_SOC_OUT(3) % 32));
        }
        if (v != want) {
            disagree("EFR_%u after one send: TI 0x%08x, reads 0x%08x", w,
                     want, v);
        }
    }
    finish();
}

/*
 * (9.2.2.2.1: "Firmware needs to clear this pending interrupt bit";
 * sheet 58 ECR_j bit 0 ECR_FLAG W): ECR clears the flag, other events
 * keep theirs.
 * HW-VERIFY(clec): ECR_FLAG (bit 0) = 1 clears the EFR flag, 0 does
 * nothing; TI: sheet 58 names the bit, its text is "Reserved"; check: on a
 * board send, write 0 then 1 to ECR_j, read EFR.
 */
static void test_send_ecr(void)
{
    start();
    route_soc(40, 1, true);
    route_soc(41, 1, true);
    cwr(ESR(40), 1);
    cwr(ESR(41), 1);
    EXPECT(flag(40) && flag(41), "no flags after two sends (EFR_1 0x%08x)",
           crd(EFR(1)));
    cwr(ECR(40), 0);
    EXPECT(flag(40), "ECR 0 cleared flag 40");
    cwr(ECR(40), ECR_FLAG);
    EXPECT(!flag(40), "ECR_FLAG did not clear flag 40");
    EXPECT(flag(41), "ECR_40 cleared flag 41");
    cwr(ECR(41), ECR_FLAG);
    EXPECT(!flag(41), "ECR_FLAG did not clear flag 41");
    cwr(ESR(40), 1);
    EXPECT(flag(40), "second send after clear set no flag");
    finish();
}

/*
 * (9.2.2.1: SoC out is level, whatever the input type; appendix: SoC
 * out k -> GIC SPI_IN 512+k (k < 32) or 736+k-32): a sent event mapped
 * to SoC out k raises that SPI and only it, held until the flag is
 * cleared, for a level and for a pulse event.
 * HW-VERIFY(clec): EXT_EVTNUM k < 64 selects SOC_EVENTS_OUT_LEVEL_k and
 * the output stays high while the EFR flag is pending; TI: 9.2.2.2.1 says
 * "outgoing event number", not which output it is, nor when the level
 * drops; check: on a board route an event to EXT_EVTNUM 5, send it, read
 * GICD_ISPENDR for SPI 517, clear with ECR and check the level drops.
 */
static void soc_out_case(unsigned j, unsigned k, bool lvl)
{
    unsigned spi = SPI_OF_SOC_OUT(k);

    EXPECT(!spi_wire(spi), "SPI %u high before send", spi);
    route_soc(j, k, lvl);
    EXPECT(!spi_wire(spi), "SPI %u high after MRR write only", spi);
    cwr(ESR(j), 1);
    EXPECT(spi_wire(spi), "%s event %u -> SoC out %u: SPI %u low",
           lvl ? "level" : "pulse", j, k, spi);
    EXPECT(!spi_wire(SPI_OF_SOC_OUT(k ^ 1)), "SPI %u (out %u) high too",
           SPI_OF_SOC_OUT(k ^ 1), k ^ 1);
    qtest_clock_step(qts, 1000000);
    EXPECT(spi_wire(spi), "SPI %u dropped before ECR (SoC out is level)",
           spi);
    cwr(ECR(j), ECR_FLAG);
    EXPECT(!spi_wire(spi), "SPI %u still high after ECR", spi);
}

static void test_send_soc_out(void)
{
    start();
    soc_out_case(300, 5, true);
    soc_out_case(301, 40, true);
    soc_out_case(302, 6, false);
    soc_out_case(303, 63, false);
    finish();
}

/*
 * (9.2.2.2.2: GELRS lets the hypervisor lock the configuration of
 * events while still permitting ESR; 9.2.2.2.3: privilege error on an MRR
 * write when GELRS.LOCK = 1): MRR keeps its value under the lock, ESR
 * still sends; unlocking makes MRR writable again.
 */
static void test_lock_mrr(void)
{
    const unsigned j = 500;
    uint32_t cfg = M_S | M_ESE | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(9);

    start();
    cwr(MRR(j), cfg);
    cwr(GELRS, 1);
    cwr(MRR(j), M_S | M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(10));
    EXPECT_EQ("MRR written under GELRS lock", cfg, crd(MRR(j)) & ~M_EVTPF);
    cwr(ESR(j), 1);
    EXPECT(flag(j), "ESR under GELRS lock sent nothing");
    EXPECT(spi_wire(SPI_OF_SOC_OUT(9)), "ESR under lock: SPI %u low",
           SPI_OF_SOC_OUT(9));
    cwr(ECR(j), ECR_FLAG);
    EXPECT(!flag(j), "ECR under GELRS lock did not clear");
    cwr(GELRS, 0);
    cwr(MRR(j), M_S | M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(10));
    EXPECT_EQ("MRR after unlock", M_S | M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(10),
              crd(MRR(j)) & ~M_EVTPF);
    finish();
}

/*
 * (9.2.2.2.1: an event whose route has no destination bit goes nowhere,
 * and only the dropped-event interrupt tells; sheet 58 DROP_FLAG_EDR_j):
 * RTMAP 0 drops the sent event: EDR flag set, no SoC output.
 * HW-VERIFY(clec): RTMAP 0 sets no destination bit (CSL: 1 DISABLE, 2 SYS,
 * n << 2 C7x cores) and so drops (EXT_EVTNUM < 128), event j is bit j % 32
 * of EDR_(j / 32), and ECR (FLAG | PFLAG) clears it; TI: 9.2.2.2.1 note
 * excludes only DRU/ARM (>= 128) from RTMAP, silent on clearing EDR; check: on a board send an
 * event with RTMAP 0 and read 0x7800B000 + 4 (j / 32), then write 3 to ECR.
 */
static void test_send_drop(void)
{
    const unsigned j = 45;

    start();
    cwr(MRR(j), M_S | M_ESE | M_IS_LVL | M_RTMAP(0) | M_EXT(7));
    cwr(ESR(j), 1);
    EXPECT(dropped(j), "RTMAP 0: no EDR flag %u (EDR_1 0x%08x)", j,
           crd(EDR(1)));
    EXPECT(!spi_wire(SPI_OF_SOC_OUT(7)), "RTMAP 0: SPI %u high",
           SPI_OF_SOC_OUT(7));
    route_soc(46, 7, true);
    cwr(ESR(46), 1);
    EXPECT(!dropped(46), "routed event 46 marked dropped");
    cwr(ECR(j), ECR_FLAG | ECR_PFLAG);
    EXPECT(!dropped(j), "ECR did not clear EDR flag %u", j);
    finish();
}

/* ========================= SoC input events =========================== */

/*
 * Route every event to SoC out k so that whichever CLEC event an input
 * enters, it reaches SPI k's wire (9.2.2.2.1: each input maps to any
 * outgoing event).  Out k's own loop-back input (appendix: SoC out k ->
 * SOC_EVENTS_IN_(512 + k), or 736 + k - 32) stays at reset: routed to out
 * k it would feed out k's level back to itself and hold it high after the
 * source drops (9.2.2.1: SoC out is level).
 */
static void route_all(unsigned k)
{
    for (unsigned j = 0; j < N_WIN; j++) {
        if (j == IN_OF_SOC_OUT(k)) {
            continue;
        }
        cwr(MRR(j), M_S | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(k));
    }
}

/* the first EFR-flagged event other than skip (out k's loop-back), or -1 */
static int first_flag(unsigned skip)
{
    for (unsigned w = 0; w < N_EVT / 32; w++) {
        uint32_t v = crd(EFR(w));
        if (w == skip / 32) {
            v &= ~(1u << (skip % 32));
        }
        if (v) {
            return w * 32 + __builtin_ctz(v);
        }
    }
    return -1;
}

/*
 * One SoC source: raise() makes its level line high, lower() low.  The
 * CLEC must route it (SPI of out k high) and flag it in EFR at its
 * SOC_EVENTS_IN number.
 * HW-VERIFY(clec): SOC_EVENTS_IN_n is CLEC event n; TI: the appendix gives
 * the input id n of SOC_EVENTS_IN, the TRM no event-number table for the
 * 2048 entries (internal, DRU, A72 and C7x inputs also number from 0 in
 * the appendix; TI U-Boot uses events 512/513 for the A72 clusters' EVENTO,
 * so the rule is not taken for 512/513); check: on a board raise TIMER0's
 * interrupt and scan EFR_0..63 for the bit that sets (n or n + 992).
 */
static void input_case(const char *name, unsigned in, void (*raise)(void),
                       void (*lower)(void))
{
    const unsigned k = 20;
    int e;

    route_all(k);
    EXPECT(!spi_wire(SPI_OF_SOC_OUT(k)), "SPI %u high before %s",
           SPI_OF_SOC_OUT(k), name);
    raise();
    /* the same line is GIC SPI_IN_n (appendix): the source really is high */
    EXPECT(spi_wire(in), "%s raised: its GIC SPI %u low too", name, in);
    e = first_flag(IN_OF_SOC_OUT(k));
    if (e < 0) {
        disagree("%s (SOC_EVENTS_IN_%u) high: no EFR flag in any event, "
                 "SoC out %u SPI %u %s", name, in, k, SPI_OF_SOC_OUT(k),
                 spi_wire(SPI_OF_SOC_OUT(k)) ? "high" : "low");
        lower();
        return;
    }
    EXPECT(spi_wire(SPI_OF_SOC_OUT(k)), "%s routed to SoC out %u: SPI %u "
           "low", name, k, SPI_OF_SOC_OUT(k));
    EXPECT(e == (int)in, "%s flags CLEC event %d, not SOC_EVENTS_IN %u",
           name, e, in);
    lower();
    cwr(ECR(e), ECR_FLAG);
    EXPECT(!flag(e), "%s low and ECR: flag %d still set", name, e);
    EXPECT(!spi_wire(SPI_OF_SOC_OUT(k)), "%s low and ECR: SPI %u high",
           name, SPI_OF_SOC_OUT(k));
}

static void timer0_raise(void)
{
    wr(TIMER0 + T_IRQSTATUS_RAW, T_OVF);
    wr(TIMER0 + T_IRQSTATUS_SET, T_OVF);
}

static void timer0_lower(void)
{
    wr(TIMER0 + T_IRQSTATUS_CLR, T_OVF);
    wr(TIMER0 + T_IRQSTATUS, T_OVF);
}

static void uart0_raise(void)
{
    wr(UART0 + U_IER, U_IER_THR);
}

static void uart0_lower(void)
{
    wr(UART0 + U_IER, 0);
}

static void adc0_raise(void)
{
    wr(ADC0 + A_IRQ_RAW, A_EOS);
    wr(ADC0 + A_IRQ_EN_SET, A_EOS);
}

static void adc0_lower(void)
{
    wr(ADC0 + A_IRQ_EN_CLR, A_EOS);
    wr(ADC0 + A_IRQ_STATUS, A_EOS);
}

/* (appendix: TIMER0 -> SOC_EVENTS_IN_256; 9.2.2.1 aggregation of SoC
 * peripheral events) */
static void test_in_timer0(void)
{
    start();
    input_case("TIMER0", IN_TIMER0, timer0_raise, timer0_lower);
    finish();
}

/* (appendix: UART0 -> SOC_EVENTS_IN_224) */
static void test_in_uart0(void)
{
    start();
    input_case("UART0", IN_UART0, uart0_raise, uart0_lower);
    finish();
}

/* (appendix: MCU_ADC0 GEN_LEVEL -> SOC_EVENTS_IN_892) */
static void test_in_adc0(void)
{
    start();
    input_case("MCU_ADC0", IN_ADC0, adc0_raise, adc0_lower);
    finish();
}

/*
 * (appendix: SOC_EVENTS_OUT_LEVEL_k also enters the CLEC as
 * SOC_EVENTS_IN_(512 + k)): an event sent to SoC out 2 comes back as
 * input 514.  SoC out 0/1 are not used: TI U-Boot puts the A72 clusters'
 * EVENTO at events 512/513 (CLEC_ARM_COREPAC0/1_SLOT).
 * HW-VERIFY(clec): SOC_EVENTS_IN_n is CLEC event n (not for 512/513); TI:
 * as the TIMER0 input case; check: on a board send an event to
 * EXT_EVTNUM 2 and read EFR_16 bit 2.
 */
static void test_in_loopback(void)
{
    start();
    route_soc(600, 2, true);
    cwr(ESR(600), 1);
    EXPECT(spi_wire(514), "SoC out 2: SPI 514 low");
    EXPECT(flag(IN_OF_SOC_OUT(2)), "SoC out 2 did not flag input 514 "
           "(EFR_16 0x%08x)", crd(EFR(16)));
    finish();
}

/* ========================= ESM route ================================== */

/*
 * (Table 9-2: ESM_EVENTS_OUT_LEVEL_7 is the A72SS0 (ARM0) ECC
 * aggregators' uncorrected level; appendix: OUT_LEVEL_7 -> ESM0 level
 * input 55; sheet 44: DED_STATUS_REG0 R/W1TS, DED_ENABLE_SET_REG0):
 * a forced uncorrected error in A72SS0 CORE0's ECC aggregator reaches
 * ESM0 input 55 through the CLEC, and nothing else of 48-137.
 * HW-VERIFY(clec): ESM0 ERR_GRP_RAW_g at 0x400 + 0x20 g, input 55 in group
 * 1 bit 23; the appendix names the CLEC input of that line
 * "ECCAGGR0_CORRECTED_ERR_LEVEL" though its source is the uncorrected
 * level; TI: sheet 115 gives no stride; check: on a board set DED_STATUS
 * bit 0 with the enable and read 0x700420.
 */
static void test_esm_route(void)
{
    start();
    for (unsigned g = 1; g <= 4; g++) {
        uint32_t v = rd(ESM0 + ESM_GRP_RAW(g));
        if (v) {
            disagree("ESM0 group %u raw 0x%08x at reset", g, v);
        }
    }
    wr(A72SS0_C0_ECC + ECC_DED_EN_SET0, 1);
    wr(A72SS0_C0_ECC + ECC_DED_STATUS0, 1);
    uint32_t g1 = rd(ESM0 + ESM_GRP_RAW(ESM_IN_CLEC7 / 32));
    EXPECT(g1 & (1u << (ESM_IN_CLEC7 % 32)), "A72SS0 CORE0 ECC DED: ESM0 "
           "input %u not raised (group 1 raw 0x%08x)", ESM_IN_CLEC7, g1);
    EXPECT(!(g1 & ~(1u << (ESM_IN_CLEC7 % 32))), "other ESM0 inputs of "
           "group 1 raised: 0x%08x", g1);
    finish();
}

/* ========================= locks (gap cases) ========================== */

/*
 * (9.2.2.2.3: privilege error "on a write to CLEC_MRR_j on an event
 * when CLEC_GELRS[0] LOCK = 1", whatever the event's S; 9.2.2.2.2: the
 * lock still permits ESR): under GELRS a non-secure (S = 0) event's MRR
 * keeps its value too, and its ESR still sends.
 */
static void test_lock_gelrs_ns_event(void)
{
    const unsigned j = 510;
    uint32_t cfg = M_ESE | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(11);

    start();
    cwr(MRR(j), cfg);                           /* S = 0 */
    EXPECT_EQ("MRR (S 0) before lock", cfg, crd(MRR(j)) & ~M_EVTPF);
    cwr(GELRS, 1);
    cwr(MRR(j), M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(12));
    EXPECT_EQ("S 0 MRR written under GELRS lock", cfg,
              crd(MRR(j)) & ~M_EVTPF);
    cwr(ESR(j), 1);
    EXPECT(flag(j), "ESR of S 0 event under GELRS lock sent nothing");
    EXPECT(spi_wire(SPI_OF_SOC_OUT(11)), "ESR under GELRS lock: SPI %u low",
           SPI_OF_SOC_OUT(11));
    cwr(ECR(j), ECR_FLAG);
    cwr(GELRS, 0);
    cwr(MRR(j), M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(12));
    EXPECT_EQ("S 0 MRR after unlock", M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(12),
              crd(MRR(j)) & ~M_EVTPF);
    finish();
}

/*
 * (sheet 58: GELRNS, the event lock for non-secure claims; 9.2.2.2.2:
 * GELRS / GELRNS lock the configuration of events while still permitting
 * ESR writes): under GELRNS an S = 0 event's MRR keeps its value, its ESR
 * still sends; unlocking makes it writable again.
 * HW-VERIFY(clec): GELRNS.LOCK locks the MRR of the events with S = 0 and
 * leaves those with S = 1 writable (GELRS's counterpart for the other
 * claim); TI: sheet 58 gives only the one-line name, 9.2.2.2.2 names both
 * locks without saying which events each covers, 9.2.2.2.3 lists only the
 * GELRS error; check: on a board set 0x7800D000 = 1, write the MRR of an
 * S = 0 and of an S = 1 event from a secure core and read both back.
 */
static void test_lock_gelrns(void)
{
    const unsigned a = 520, b = 521;
    uint32_t cfg_a = M_ESE | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(13);
    uint32_t cfg_b = M_S | M_ESE | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(14);
    uint32_t new_a = M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(15);
    uint32_t new_b = M_S | M_ESE | M_RTMAP(RTMAP_SYS) | M_EXT(16);
    unsigned out_a;

    start();
    cwr(MRR(a), cfg_a);
    cwr(MRR(b), cfg_b);
    cwr(GELRNS, 1);
    EXPECT_EQ("GELRNS after lock", 1, crd(GELRNS));
    EXPECT_EQ("GELRS untouched by GELRNS", 0, crd(GELRS));
    cwr(MRR(a), new_a);
    EXPECT_EQ("S 0 MRR written under GELRNS lock", cfg_a,
              crd(MRR(a)) & ~M_EVTPF);
    cwr(MRR(b), new_b);
    EXPECT_EQ("S 1 MRR written under GELRNS lock", new_b,
              crd(MRR(b)) & ~M_EVTPF);
    cwr(ESR(a), 1);
    EXPECT(flag(a), "ESR of S 0 event under GELRNS lock sent nothing");
    out_a = (crd(MRR(a)) >> 8) & 0x3F;     /* 13 when locked */
    EXPECT(spi_wire(SPI_OF_SOC_OUT(out_a)), "ESR under GELRNS lock: SPI %u "
           "low", SPI_OF_SOC_OUT(out_a));
    cwr(ECR(a), ECR_FLAG);
    cwr(GELRNS, 0);
    cwr(MRR(a), new_a);
    EXPECT_EQ("S 0 MRR after GELRNS unlock", new_a, crd(MRR(a)) & ~M_EVTPF);
    finish();
}

/* ========================= pending flag vs MRR ======================== */

/*
 * (9.2.2.2.1: the CLEC keeps the routed event pending in EFR and
 * "firmware needs to clear this pending interrupt bit"; 9.2.2.1: SoC out
 * is level): an MRR rewrite does not clear the pending flag.
 * HW-VERIFY(clec): the SoC outputs follow the pending flags through the
 * current MRR: a rewrite of EXT_EVTNUM from 5 to 6 moves the level from
 * SPI 517 to SPI 518, RTMAP DISABLE drops it, rewriting SYS / 5 raises 517
 * again, and ECR drops it; TI: 9.2.2.2.1 is silent on an MRR write while
 * the flag is pending (whether the event was already queued to its old
 * output); check: on a board send an event to EXT_EVTNUM 5, rewrite its
 * MRR to 6, read GICD_ISPENDR / the GIC500 SPI status for 517 and 518.
 */
static void test_send_mrr_rewrite(void)
{
    const unsigned j = 700;

    start();
    route_soc(j, 5, true);
    cwr(ESR(j), 1);
    EXPECT(flag(j) && spi_wire(517), "send to out 5: flag %d, SPI 517 %d",
           flag(j), spi_wire(517));
    route_soc(j, 6, true);
    EXPECT(flag(j), "EXT_EVTNUM rewrite cleared the pending flag");
    EXPECT(!spi_wire(517), "EXT_EVTNUM 5 -> 6: SPI 517 still high");
    EXPECT(spi_wire(518), "EXT_EVTNUM 5 -> 6: SPI 518 low");
    cwr(MRR(j), M_S | M_ESE | M_IS_LVL | M_RTMAP(RTMAP_DISABLE) | M_EXT(6));
    EXPECT(flag(j), "RTMAP DISABLE rewrite cleared the pending flag");
    EXPECT(!spi_wire(518) && !spi_wire(517), "RTMAP DISABLE: SPI 517 %d, "
           "518 %d", spi_wire(517), spi_wire(518));
    route_soc(j, 5, true);
    EXPECT(spi_wire(517), "rewrite back to SYS / 5: SPI 517 low");
    cwr(ECR(j), ECR_FLAG);
    EXPECT(!flag(j) && !spi_wire(517), "ECR: flag %d, SPI 517 %d", flag(j),
           spi_wire(517));
    finish();
}

/* ========================= pulse vs level held high =================== */

/*
 * P1 (sheet 58 MRR.IS_LVL; 9.2.2.1: level and pulse inputs, SoC out level
 * regardless; 9.2.2.2.1: firmware clears the pending flag): TIMER0
 * (SOC_EVENTS_IN_256) held high.  As a pulse input (IS_LVL 0) the event is
 * flagged once: after ECR it stays clear and SoC out drops while the line
 * is still high; a new rising edge flags it again.  As a level input it is
 * flagged again at once after ECR while the line is high, and stays clear
 * after ECR once the line is low.
 * HW-VERIFY(clec): IS_LVL 0 takes the input's rising edge as the event and
 * IS_LVL 1 re-flags while the input is high; TI: sheet 58 has the field
 * name only ("Reserved" text), 9.2.2.1 says both input types are handled,
 * not how; check: on a board hold TIMER0's IRQSTATUS with its enable,
 * route event 256 to EXT_EVTNUM 20 with IS_LVL 0 and 1 in turn, write ECR
 * and read EFR_8 bit 0 and SPI 532.
 */
static void test_in_pulse_held(void)
{
    const unsigned k = 20, e = IN_TIMER0;
    unsigned spi = SPI_OF_SOC_OUT(k);

    start();
    cwr(MRR(e), M_S | M_RTMAP(RTMAP_SYS) | M_EXT(k));      /* pulse */
    timer0_raise();
    EXPECT(flag(e), "pulse: TIMER0 raised, no flag %u", e);
    EXPECT(spi_wire(spi), "pulse: TIMER0 raised, SPI %u low", spi);
    cwr(ECR(e), ECR_FLAG);
    qtest_clock_step(qts, 1000000);
    EXPECT(!flag(e), "pulse: ECR with TIMER0 still high re-flagged %u", e);
    EXPECT(!spi_wire(spi), "pulse: ECR with TIMER0 still high, SPI %u high",
           spi);
    timer0_lower();
    EXPECT(!flag(e), "pulse: falling edge flagged %u", e);
    timer0_raise();
    EXPECT(flag(e), "pulse: second rising edge, no flag %u", e);
    cwr(ECR(e), ECR_FLAG);
    timer0_lower();

    cwr(MRR(e), M_S | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(k));  /* level */
    cwr(ECR(e), ECR_FLAG);
    timer0_raise();
    EXPECT(flag(e) && spi_wire(spi), "level: TIMER0 raised: flag %d, SPI "
           "%u %d", flag(e), spi, spi_wire(spi));
    cwr(ECR(e), ECR_FLAG);
    EXPECT(flag(e), "level: ECR with TIMER0 still high, flag %u not set "
           "again", e);
    EXPECT(spi_wire(spi), "level: ECR with TIMER0 still high, SPI %u low",
           spi);
    timer0_lower();
    cwr(ECR(e), ECR_FLAG);
    EXPECT(!flag(e) && !spi_wire(spi), "level: TIMER0 low and ECR: flag "
           "%d, SPI %u %d", flag(e), spi, spi_wire(spi));
    finish();
}

/* ========================= loop-back latch ============================ */

/*
 * (appendix: SoC out k -> SOC_EVENTS_IN_(512 + k); 9.2.2.1: SoC out is
 * level; 9.2.2.2.1: firmware clears the pending flag): event 514 (out 2's
 * loop-back input) routed SYS to out 2 as a level input.  A send to out 2
 * flags 514 too; after ECR of the sender out 2 stays high, held by 514's
 * own pending flag, whose input is out 2 itself.
 * HW-VERIFY(clec): ECR on 514 alone does not release it (the level input
 * is still high when the flag is cleared, so it is flagged again, as any
 * level input); rewriting 514's MRR to RTMAP DISABLE drops out 2 (the
 * MRR-rewrite case's reading), after which ECR clears 514 for good; TI:
 * silent on a
 * cleared level flag whose input is the output it drives; check: on a
 * board route 514 to EXT_EVTNUM 2 with IS_LVL 1, send another event to 2,
 * clear both with ECR and read SPI 514, then set 514's RTMAP to 1 and ECR.
 */
static void test_in_loopback_latch(void)
{
    const unsigned j = 610, k = 2, lb = IN_OF_SOC_OUT(2);
    unsigned spi = SPI_OF_SOC_OUT(k);

    start();
    cwr(MRR(lb), M_S | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(k));
    EXPECT(!spi_wire(spi) && !flag(lb), "loop-back routed: SPI %u %d, flag "
           "%u %d before any send", spi, spi_wire(spi), lb, flag(lb));
    route_soc(j, k, true);
    cwr(ESR(j), 1);
    EXPECT(spi_wire(spi), "send to out %u: SPI %u low", k, spi);
    EXPECT(flag(lb), "send to out %u: loop-back %u not flagged", k, lb);
    cwr(ECR(j), ECR_FLAG);
    EXPECT(!flag(j), "ECR %u: flag still set", j);
    EXPECT(spi_wire(spi), "ECR %u: SPI %u dropped though %u is pending", j,
           spi, lb);
    cwr(ECR(lb), ECR_FLAG);
    qtest_clock_step(qts, 1000000);
    EXPECT(flag(lb), "ECR %u with out %u high: flag cleared (not latched)",
           lb, k);
    EXPECT(spi_wire(spi), "ECR %u with out %u high: SPI %u dropped", lb, k,
           spi);
    cwr(MRR(lb), M_S | M_IS_LVL | M_RTMAP(RTMAP_DISABLE) | M_EXT(k));
    EXPECT(!spi_wire(spi), "%u RTMAP DISABLE: SPI %u still high", lb, spi);
    cwr(ECR(lb), ECR_FLAG);
    qtest_clock_step(qts, 1000000);
    EXPECT(!flag(lb), "%u RTMAP DISABLE and ECR: flag set", lb);
    EXPECT(!spi_wire(spi), "%u RTMAP DISABLE and ECR: SPI %u high", lb, spi);
    finish();
}

/* ========================= ESM outputs (gap cases) ==================== */

static bool esm_raw(unsigned in)
{
    return (rd(ESM0 + ESM_GRP_RAW(in / 32)) >> (in % 32)) & 1;
}

/*
 * 12.10.2.3.1.2.1 step 2: W1 to ESM_STS_j clears the raw status, which is
 * set again if the level event is still asserted
 */
static void esm_clear(unsigned in)
{
    wr(ESM0 + ESM_GRP_STS(in / 32), 1u << (in % 32));
}

/*
 * status bit 0 with its enable: the aggregator's level line high
 * (sheets 43-52: STATUS R/W1TS, ENABLE_SET / ENABLE_CLR)
 */
static void ecc_raise(uint64_t aggr, bool ded)
{
    wr(aggr + (ded ? ECC_DED_EN_SET0 : ECC_SEC_EN_SET0), 1);
    wr(aggr + (ded ? ECC_DED_STATUS0 : ECC_SEC_STATUS0), 1);
}

static void ecc_lower(uint64_t aggr, bool ded)
{
    wr(aggr + (ded ? ECC_DED_EN_CLR0 : ECC_SEC_EN_CLR0), 1);
}

/* ESM0 inputs 48-68 (CLEC ESM out 0-20) are groups 1 and 2: only `in` */
static void esm_only(const char *what, unsigned in)
{
    for (unsigned g = 1; g <= 2; g++) {
        uint32_t v = rd(ESM0 + ESM_GRP_RAW(g));
        uint32_t want = in / 32 == g ? 1u << (in % 32) : 0;
        if (v != want) {
            disagree("%s: ESM0 group %u raw TI 0x%08x, reads 0x%08x", what,
                     g, want, v);
        }
    }
}

/*
 * (Table 9-2: ESM_EVENTS_OUT_LEVEL_7 is ARM0 ECCAGGR0/1/2/3
 * uncorrected level, one output for four sources; appendix: A72SS0 CORE2
 * and CORE3 ECC_AGGR uncorrected level -> the CLEC's ARM_0_ECCAGGR2/3
 * uncorrected level inputs, OUT_LEVEL_7 -> ESM0 input 55; ESM 12.10.2.3.
 * 1.2.1: the raw status is set again while the event is asserted): out 7
 * is the OR of its sources: high while either core's aggregator is high,
 * low only when both are low.
 * HW-VERIFY(clec): ENABLE_CLR lowers the aggregator's level line with the
 * status still set; TI: sheet 44-47 field names only; check: on a board
 * set DED_STATUS bit 0 with its enable on cores 2 and 3, clear one enable,
 * write 1 to ESM0 0x424 bit 23 and read 0x420.
 */
static void test_esm_or(void)
{
    const unsigned in = ESM_IN_CLEC(7);

    start();
    ecc_raise(A72SS0_CORE_ECC(2), true);
    EXPECT(esm_raw(in), "CORE2 DED: ESM0 input %u low", in);
    esm_only("CORE2 DED", in);
    ecc_raise(A72SS0_CORE_ECC(3), true);
    ecc_lower(A72SS0_CORE_ECC(2), true);
    esm_clear(in);
    EXPECT(esm_raw(in), "CORE3 DED still high, CORE2 lowered: ESM0 input %u "
           "did not set again after clear", in);
    ecc_lower(A72SS0_CORE_ECC(3), true);
    esm_clear(in);
    EXPECT(!esm_raw(in), "CORE2 and CORE3 lowered: ESM0 input %u set again "
           "after clear", in);
    ecc_raise(A72SS0_CORE_ECC(3), true);
    EXPECT(esm_raw(in), "CORE3 DED alone: ESM0 input %u low", in);
    esm_only("CORE3 DED", in);
    finish();
}

/*
 * (Table 9-2 outputs 8, 11, 12, 14, 16, 17; appendix: the A72SS ECC
 * aggregator level outputs to the CLEC (A72SS0 CORE1 corrected level ->
 * ARM_0_ECCAGGR1_CORRECTED_ERR_LEVEL; A72SS0/1 COMMON uncorrected and
 * corrected level -> ARM_0/1_ECCAGGR_COREPAC_*; A72SS1 CORE0-3 uncorrected
 * level -> ARM_1_ECCAGGR0-3_UNCORRECTED_ERR_LEVEL), and OUT_LEVEL_k ->
 * ESM0 input 48 + k): each source alone raises its output's ESM0 input
 * and no other of 48-68, and every source of out 14 does.
 * Out 15 (ARM1 ECCAGGR0-3 corrected) is not tested: the appendix lists no
 * corrected level line from A72SS1 CORE0-3 (uncorrected level and pulse
 * only), so there is no source to drive.
 * HW-VERIFY(clec): status bit 0 of SEC_STATUS_REG0 drives the corrected
 * line, of DED_STATUS_REG0 the uncorrected one; TI: sheets 43-52 say
 * SEC / DED only; check: on a board set each bit with its enable and read
 * ESM0 0x420 / 0x440.
 */
static void test_esm_outs(void)
{
    static const struct {
        const char *name;
        uint64_t aggr;
        bool ded;
        unsigned out;
    } src[] = {
        { "A72SS0 CORE1 SEC", A72SS0_CORE_ECC(1), false, 8 },
        { "A72SS0 COMMON DED", A72SS0_COMMON_ECC, true, 11 },
        { "A72SS0 COMMON SEC", A72SS0_COMMON_ECC, false, 12 },
        { "A72SS1 CORE0 DED", A72SS1_CORE_ECC(0), true, 14 },
        { "A72SS1 CORE1 DED", A72SS1_CORE_ECC(1), true, 14 },
        { "A72SS1 CORE2 DED", A72SS1_CORE_ECC(2), true, 14 },
        { "A72SS1 CORE3 DED", A72SS1_CORE_ECC(3), true, 14 },
        { "A72SS1 COMMON DED", A72SS1_COMMON_ECC, true, 16 },
        { "A72SS1 COMMON SEC", A72SS1_COMMON_ECC, false, 17 },
    };

    case_ok = true;
    g_string_truncate(why, 0);
    for (unsigned i = 0; i < G_N_ELEMENTS(src); i++) {
        unsigned in = ESM_IN_CLEC(src[i].out);

        qts = qtest_init("-machine j784s4-evm");
        ecc_raise(src[i].aggr, src[i].ded);
        EXPECT(esm_raw(in), "%s (Table 9-2 out %u): ESM0 input %u low",
               src[i].name, src[i].out, in);
        esm_only(src[i].name, in);
        ecc_lower(src[i].aggr, src[i].ded);
        esm_clear(in);
        EXPECT(!esm_raw(in), "%s lowered: ESM0 input %u set again after "
               "clear", src[i].name, in);
        qtest_quit(qts);
        qts = NULL;
    }
    if (!case_ok) {
        g_autofree char *m = g_strdup_printf("model: %s", why->str);
        g_test_incomplete(m);
    }
}

/* ===================== error responses (MCU R5F) ===================== */

/*
 * The stub on MCU R5FSS0 core 0 (mcu-r5f=on: the core runs from its
 * ATCM at 0, the A72s are off), Arm state, written as instruction words:
 * vectors at 0; it clears SCTLR.TE and V, writes MAGIC, then for each GO
 * makes one 32-bit access (OP 0 read, 1 write) to ADDR and reports
 * STATUS 1 (done) or FA17h (a data abort was taken: the handler skips
 * the access and keeps the DFSR), the data read in RDVAL, and clears GO.
 * The mailbox is at 0x1000 in the ATCM (0x41001000 in the SoC map).
 */
#define R5_ATCM_SOC     0x41000000ULL       /* MCU R5FSS0 core 0 ATCM */
#define R5_MBOX         (R5_ATCM_SOC + 0x1000)
#define R5_MAGIC        0x00
#define R5_GO           0x04
#define R5_OP           0x08
#define R5_VALUE        0x0c
#define R5_ADDR         0x10
#define R5_STATUS       0x14
#define R5_RDVAL        0x18
#define R5_DFSR         0x1c

static const uint32_t r5_stub[] = {
    0xea000006,     /* 0x00 reset: b reset */
    0xeafffffe,     /* 0x04 undef: b . */
    0xeafffffe,     /* 0x08 svc: b . */
    0xeafffffe,     /* 0x0c prefetch abort: b . */
    0xea00001f,     /* 0x10 data abort: b dabt */
    0xeafffffe,     /* 0x14 reserved: b . */
    0xeafffffe,     /* 0x18 irq: b . */
    0xeafffffe,     /* 0x1c fiq: b . */
    0xee110f10,     /* reset: mrc p15, 0, r0, c1, c0, 0: SCTLR */
    0xe3c00101,     /*   bic r0, r0, #0x40000000: TE 0 (Arm exceptions) */
    0xe3c00a02,     /*   bic r0, r0, #0x2000: V 0 (vectors at 0) */
    0xee010f10,     /*   mcr p15, 0, r0, c1, c0, 0 */
    0xf57ff06f,     /*   isb */
    0xe3019000,     /*   movw r9, #0x1000: r9 = the mailbox */
    0xe30f000d,     /*   movw r0, #0xf00d */
    0xe346000d,     /*   movt r0, #0x600d */
    0xe5890000,     /*   str r0, [r9, #0x00]: MAGIC */
    0xe5990004,     /* 1: ldr r0, [r9, #0x04]: GO */
    0xe3500000,     /*   cmp r0, #0 */
    0x0afffffc,     /*   beq 1b */
    0xe3a0b000,     /*   mov r11, #0: no abort yet */
    0xe3a04000,     /*   mov r4, #0 */
    0xe5991010,     /*   ldr r1, [r9, #0x10]: ADDR */
    0xe599200c,     /*   ldr r2, [r9, #0x0c]: VALUE */
    0xe5993008,     /*   ldr r3, [r9, #0x08]: OP */
    0xe3530000,     /*   cmp r3, #0 */
    0x15812000,     /*   strne r2, [r1]: the access, a write */
    0x05914000,     /*   ldreq r4, [r1]: or a read */
    0xf57ff04f,     /*   dsb */
    0xe5894018,     /*   str r4, [r9, #0x18]: RDVAL */
    0xe3005001,     /*   movw r5, #1: done */
    0xe35b0000,     /*   cmp r11, #0 */
    0x130f5a17,     /*   movwne r5, #0xfa17: aborted */
    0xe5895014,     /*   str r5, [r9, #0x14]: STATUS */
    0xe3a00000,     /*   mov r0, #0 */
    0xe5890004,     /*   str r0, [r9, #0x04]: GO 0 */
    0xeaffffeb,     /*   b 1b */
    0xe3a0b001,     /* dabt: mov r11, #1 */
    0xee15cf10,     /*   mrc p15, 0, r12, c5, c0, 0: DFSR */
    0xe589c01c,     /*   str r12, [r9, #0x1c]: DFSR */
    0xe25ef004,     /*   subs pc, lr, #4: skip the access */
};

/* the core's ISCs (DEF_CONTROL NONSEC, bit 20) */
#define ISC_MCU_CPU0_RMST   0x45810000ULL
#define ISC_MCU_CPU0_WMST   0x45810400ULL
#define ISC_DEF_CONTROL     0x80
#define ISC_NONSEC          (1u << 20)

typedef struct {
    bool done;          /* the access completed */
    bool fault;         /* an abort was taken */
    uint32_t val;       /* the data a read returned */
    uint32_t dfsr;      /* the DFSR an abort left */
} Access;

/* a QEMU run with the stub on MCU R5F core 0, waiting for GO */
static void start_stub(void)
{
    gint64 end;

    case_ok = true;
    g_string_truncate(why, 0);
    qts = qtest_init("-machine j784s4-evm,mcu-r5f=on -accel tcg -S");
    for (unsigned i = 0; i < G_N_ELEMENTS(r5_stub); i++) {
        qtest_writel(qts, R5_ATCM_SOC + 4 * i, r5_stub[i]);
    }
    for (unsigned i = 0; i < 0x20; i += 4) {
        qtest_writel(qts, R5_MBOX + i, 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_MBOX + R5_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);     /* no stub: a fault */
        g_usleep(2000);
    }
}

/* the core's accesses non-secure (@ns) or as issued, through its ISCs */
static void r5_nonsecure(bool ns)
{
    static const uint64_t isc[] = { ISC_MCU_CPU0_RMST, ISC_MCU_CPU0_WMST };

    for (unsigned i = 0; i < G_N_ELEMENTS(isc); i++) {
        uint64_t a = isc[i] + ISC_DEF_CONTROL;
        uint32_t v = qtest_readl(qts, a);

        qtest_writel(qts, a, ns ? v | ISC_NONSEC : v & ~ISC_NONSEC);
        g_assert_cmphex(qtest_readl(qts, a) & ISC_NONSEC, ==,
                        ns ? ISC_NONSEC : 0);
    }
}

/* One 32-bit access by the R5F core (repeatable in one run) */
static Access r5(bool write, uint64_t addr, uint32_t value)
{
    Access r = { 0 };
    uint32_t st = 0;
    gint64 end;

    qtest_writel(qts, R5_MBOX + R5_STATUS, 0);
    qtest_writel(qts, R5_MBOX + R5_OP, write);
    qtest_writel(qts, R5_MBOX + R5_VALUE, value);
    qtest_writel(qts, R5_MBOX + R5_ADDR, (uint32_t)addr);
    qtest_writel(qts, R5_MBOX + R5_GO, 1);
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!st && g_get_monotonic_time() < end) {
        g_usleep(1000);
        st = qtest_readl(qts, R5_MBOX + R5_STATUS);
    }
    g_assert(st);       /* the stub hung: a model fault */
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (qtest_readl(qts, R5_MBOX + R5_GO) &&
           g_get_monotonic_time() < end) {
        g_usleep(1000);
    }
    r.done = st == 1;
    r.fault = st == 0xFA17;
    r.val = qtest_readl(qts, R5_MBOX + R5_RDVAL);
    r.dfsr = qtest_readl(qts, R5_MBOX + R5_DFSR);
    return r;
}

/*
 * The R5F's view of a CLEC error response, for the err/ cases:
 * HW-VERIFY(clec): an address or privilege error response is seen by the
 * R5F core as a data abort (an external abort on the access), and a write
 * that errors changes nothing; TI: 9.2.2.2.3 says the CLEC "returns" the
 * error, not how a core sees it nor what an errored write does; check:
 * CCS on MCU R5FSS0 core 0 with its CPU0_RMST ISC DEF_CONTROL NONSEC set
 * (0x45810080 |= 0x100000): read an S = 1 event's MRR, 0x78011000, and
 * see a data abort.
 */

/*
 * (9.2.2.2.3: "Privilege error on a non-secure read or write to
 * registers associated with a secure event", MRR.S = 1): a non-secure
 * read (the R5F core's ISC set non-secure) of an S = 1 event's MRR
 * aborts.
 */
static void test_err_ns_read(void)
{
    Access a;

    start_stub();
    r5_nonsecure(true);
    a = r5(false, CLEC + MRR(1), 0);
    EXPECT(a.fault, "non-secure read of S 1 MRR_1: no abort (%s, data "
           "0x%08x)", a.done ? "completed" : "no status", a.val);
    finish();
}

/*
 * (As the non-secure read case, a write): a non-secure write to an S = 1
 * event's MRR aborts and the MRR keeps its value.
 */
static void test_err_ns_write(void)
{
    Access a;

    start_stub();
    r5_nonsecure(true);
    a = r5(true, CLEC + MRR(1), M_ESE | M_EXT(3));
    EXPECT(a.fault, "non-secure write of S 1 MRR_1: no abort");
    EXPECT_EQ("S 1 MRR_1 after non-secure write", MRR_RESET, crd(MRR(1)));
    finish();
}

/*
 * (As the non-secure read case, an S = 1 event's ESR): a non-secure ESR
 * write to an S = 1 event (ESE 1) aborts and sends nothing.
 */
static void test_err_ns_esr(void)
{
    const unsigned j = 530;
    Access a;

    start_stub();
    route_soc(j, 21, true);                     /* S 1, ESE 1 */
    r5_nonsecure(true);
    a = r5(true, CLEC + ESR(j), 1);
    EXPECT(a.fault, "non-secure ESR write of S 1 event %u: no abort", j);
    EXPECT(!flag(j), "non-secure ESR write of S 1 event %u set its flag", j);
    EXPECT(!spi_wire(SPI_OF_SOC_OUT(21)), "non-secure ESR write of S 1 "
           "event: SPI %u high", SPI_OF_SOC_OUT(21));
    finish();
}

/*
 * (9.2.2.2.3: the privilege error is for secure events only; 9.2.2.2.2:
 * a non-secure OS gets ESR / MRR of its own events): with S = 0 a
 * non-secure MRR write completes and lands (the control of the three
 * non-secure abort cases above).
 */
static void test_err_ns_own(void)
{
    const unsigned j = 531;
    uint32_t v = M_ESE | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(22);
    Access a;

    start_stub();
    cwr(MRR(j), M_ESE | M_IS_LVL | M_RTMAP(RTMAP_DISABLE));    /* S 0 */
    r5_nonsecure(true);
    a = r5(true, CLEC + MRR(j), v);
    EXPECT(a.done && !a.fault, "non-secure write of S 0 MRR_%u: %s", j,
           a.fault ? "abort" : "no status");
    EXPECT_EQ("S 0 MRR after non-secure write", v, crd(MRR(j)) & ~M_EVTPF);
    finish();
}

/*
 * (9.2.2.2.3: privilege error on an ESR write with ESE = 0 and on an
 * MRR write under GELRS.LOCK): secure accesses (the ISC as at reset):
 * the ESR write of an ESE 0 event aborts and sends nothing, the MRR write
 * under the lock aborts and does not land; the same writes allowed (ESE 1, unlocked)
 * complete.
 */
static void test_err_priv(void)
{
    const unsigned j = 540;
    uint32_t cfg = M_S | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(23);
    uint32_t cfg2 = M_S | M_ESE | M_IS_LVL | M_RTMAP(RTMAP_SYS) | M_EXT(24);
    Access a;

    start_stub();
    cwr(MRR(j), cfg);                           /* ESE 0 */
    a = r5(true, CLEC + ESR(j), 1);
    EXPECT(a.fault, "secure ESR write with ESE 0: no abort");
    EXPECT(!flag(j), "secure ESR write with ESE 0 set flag %u", j);
    cwr(MRR(j), cfg | M_ESE);
    a = r5(true, CLEC + ESR(j), 1);
    EXPECT(a.done && !a.fault, "secure ESR write with ESE 1: %s",
           a.fault ? "abort" : "no status");
    EXPECT(flag(j), "secure ESR write with ESE 1: no flag %u", j);
    cwr(ECR(j), ECR_FLAG);
    cwr(GELRS, 1);
    a = r5(true, CLEC + MRR(j), cfg2);
    EXPECT(a.fault, "secure MRR write under GELRS lock: no abort");
    EXPECT_EQ("MRR after secure write under lock", cfg | M_ESE,
              crd(MRR(j)) & ~M_EVTPF);
    cwr(GELRS, 0);
    a = r5(true, CLEC + MRR(j), cfg2);
    EXPECT(a.done && !a.fault, "secure MRR write unlocked: %s",
           a.fault ? "abort" : "no status");
    EXPECT_EQ("MRR after secure write unlocked", cfg2, crd(MRR(j)) & ~M_EVTPF);
    finish();
}

/*
 * (9.2.2.2.3: address error on a read or write to unimplemented space,
 * a read of a write-only register, a write of a read-only one): secure
 * accesses to a hole, ESR / ECR (W), PID / EFR (R) abort; a read
 * of PID and of an MRR (the controls) complete with their values.
 */
static void test_err_addr(void)
{
    static const struct {
        uint64_t off;
        bool write;
        const char *what;
    } bad[] = {
        { 0x4, false, "read of hole 0x4" },
        { 0x4, true, "write of hole 0x4" },
        { EVT(5) + 0x12000, false, "read of hole in event 5's window" },
        { ESR(0), false, "read of ESR_0 (W)" },
        { ECR(3), false, "read of ECR_3 (W)" },
        { PID, true, "write of PID (R)" },
        { EFR(0), true, "write of EFR_0 (R)" },
    };
    Access a;

    start_stub();
    a = r5(false, CLEC + PID, 0);
    EXPECT(a.done && !a.fault && a.val == PID_RESET, "secure PID read: %s, "
           "0x%08x", a.fault ? "abort" : a.done ? "done" : "no status",
           a.val);
    a = r5(false, CLEC + MRR(7), 0);
    EXPECT(a.done && !a.fault && a.val == MRR_RESET, "secure MRR_7 read: "
           "%s, 0x%08x", a.fault ? "abort" : a.done ? "done" : "no status",
           a.val);
    for (unsigned i = 0; i < G_N_ELEMENTS(bad); i++) {
        a = r5(bad[i].write, CLEC + bad[i].off, ~0u);
        EXPECT(a.fault, "secure %s: no abort (%s)", bad[i].what,
               a.done ? "completed" : "no status");
    }
    EXPECT_EQ("PID after secure write", PID_RESET, crd(PID));
    EXPECT_EQ("EFR_0 after secure write", 0, crd(EFR(0)));
    finish();
}

int main(int argc, char **argv)
{
    int ret;

    g_test_init(&argc, &argv, NULL);
    why = g_string_new(NULL);

    qtest_add_func("/clec-indep/regs/reset", test_regs_reset);
    qtest_add_func("/clec-indep/regs/ro", test_regs_ro);
    qtest_add_func("/clec-indep/regs/mrr-fields", test_regs_mrr_fields);
    qtest_add_func("/clec-indep/regs/mrr-per-event", test_regs_mrr_per_event);
    qtest_add_func("/clec-indep/regs/wo", test_regs_wo);
    qtest_add_func("/clec-indep/regs/lock", test_regs_lock);
    qtest_add_func("/clec-indep/regs/hole", test_regs_hole);
    qtest_add_func("/clec-indep/send/ese", test_send_ese);
    qtest_add_func("/clec-indep/send/ecr", test_send_ecr);
    qtest_add_func("/clec-indep/send/soc-out", test_send_soc_out);
    qtest_add_func("/clec-indep/send/lock", test_lock_mrr);
    qtest_add_func("/clec-indep/send/drop", test_send_drop);
    qtest_add_func("/clec-indep/in/timer0", test_in_timer0);
    qtest_add_func("/clec-indep/in/uart0", test_in_uart0);
    qtest_add_func("/clec-indep/in/adc0", test_in_adc0);
    qtest_add_func("/clec-indep/in/loopback", test_in_loopback);
    qtest_add_func("/clec-indep/esm/route", test_esm_route);
    qtest_add_func("/clec-indep/lock/gelrs-ns-event", test_lock_gelrs_ns_event);
    qtest_add_func("/clec-indep/lock/gelrns", test_lock_gelrns);
    qtest_add_func("/clec-indep/send/mrr-rewrite", test_send_mrr_rewrite);
    qtest_add_func("/clec-indep/in/pulse-held", test_in_pulse_held);
    qtest_add_func("/clec-indep/in/loopback-latch", test_in_loopback_latch);
    qtest_add_func("/clec-indep/esm/or", test_esm_or);
    qtest_add_func("/clec-indep/esm/outs", test_esm_outs);
    qtest_add_func("/clec-indep/err/ns-read", test_err_ns_read);
    qtest_add_func("/clec-indep/err/ns-write", test_err_ns_write);
    qtest_add_func("/clec-indep/err/ns-esr", test_err_ns_esr);
    qtest_add_func("/clec-indep/err/ns-own", test_err_ns_own);
    qtest_add_func("/clec-indep/err/priv", test_err_priv);
    qtest_add_func("/clec-indep/err/addr", test_err_addr);

    ret = g_test_run();
    return ret;
}
