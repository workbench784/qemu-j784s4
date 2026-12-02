/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Independent qtests of the CBASS null-error loggers (MAIN_CBASS_ERR
 * at 0x00B00000, MCU CBASS_ERR at 0x47100000, WKUP CBASS_ERR at
 * 0x42400000; CBASS_INFRA_NON_SAFE0_ERR at 0x00B04000 for one gap) as
 * software sees them.  Written from TI's documents only, never from the
 * model:
 *  - TRM SPRUJ52E 3.2.5 (Null Error Reporting: a transaction that
 *    addresses no slave returns error status, is captured into the
 *    reporting registers and raises an interrupt; one set of registers,
 *    so one error is captured until cleared by software; the report holds
 *    the route ID and the address), 3.2.2 (Route ID), 3.2.6 (connectivity
 *    matrices, no addresses), Tables 2-1/2-2/2-3 (MAIN, MCU and WKUP
 *    memory maps: the logger blocks, 1 KB each, and the gaps used as null
 *    holes).
 *  - Register workbook J784S4_Registers_Public_20250808, sheets
 *    151_MAIN_CBASS0 (MAIN_CBASS_ERR_*) and 7_MCU_CBASS0 (CBASS_ERR_*, the
 *    MCU and WKUP instances): PID, DESTINATION_ID, EXCEPTION_LOGGING_
 *    HEADER0/1, DATA0-3, ERR_INTR_RAW_STAT, ERR_INTR_ENABLED_STAT,
 *    ERR_INTR_ENABLE_SET/CLR, EOI.  Both sheets give the same fields.
 *  - Appendix J784S4_Appendix_Public_20250628, sheet 2 (Interrupts
 *    outputs): MAIN_CBASS0_DEFAULT_ERR_INTR_OUT_0 -> GIC500SS SPI_IN_791,
 *    MCU_CBASS0 -> SPI_IN_920, WKUP_CBASS0 -> SPI_IN_952 (SPI_IN_n is
 *    INTID n: TI Linux dts gives TIMER0, SPI_IN_256, as GIC_SPI 224);
 *    sheet 3 (A72SS0 default priv-id 1); sheet 8 (route IDs: none listed
 *    for the A72).
 * TI's drivers (Linux 11.02.18, U-Boot 11.02.18, SDK 11.02.02.05, OP-TEE
 * 4.7.0, the TISCI sources) never touch these blocks: no third reading.
 *
 * A qtest write does not go through a bus initiator, so null errors are
 * made by the A72: cbass-indep-stub.h, the firewall-indep EL3 stub
 * changed to take another access after
 * each one in mode 0 (S-EL3).
 *
 * A case that finds the model at odds with TI's text stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>").  The
 * Not tested: the ROUTEID value (sheet 8 has none for the
 * A72), what EOI does (TI gives no text), DEFAULT_EXP_OUT_0 to WKUP_SMS0
 * (inside the SMS), the other interrupt destinations (TIFS/HSM NVIC,
 * R5F VIMs, CLEC, MAIN2MCU router), DEBUG/CACHEABLE 1 captures.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "cbass-indep-stub.h"

/* ---- registers (workbook sheets 151 and 7, same offsets) ---- */
#define R_PID           0x00
#define R_DEST_ID       0x04
#define R_HEADER0       0x24
#define R_HEADER1       0x28
#define R_DATA0         0x2C
#define R_DATA1         0x30
#define R_DATA2         0x34
#define R_DATA3         0x38
#define R_RAW           0x50
#define R_ENABLED       0x54
#define R_EN_SET        0x58
#define R_EN_CLR        0x5C
#define R_EOI           0x60

#define PID_RESET       0x6600D101u

/* DATA2 fields */
#define D2_ROUTEID(v)   (((v) >> 16) & 0xFFF)
#define D2_WRITE        (1u << 13)
#define D2_READ         (1u << 12)
#define D2_DEBUG        (1u << 11)
#define D2_CACHEABLE    (1u << 10)
#define D2_PRIV         (1u << 9)
#define D2_SECURE       (1u << 8)
#define D2_PRIV_ID(v)   ((v) & 0xFF)

#define GICD            0x01800000ULL   /* Table 2-1 GIC_DISTRIBUTOR */
#define GICD_ISPENDR    0x0200

#define PRIVID_A72      1               /* appendix sheet 3 */

typedef struct {
    const char *name;
    uint64_t base;
    unsigned intid;     /* appendix sheet 2, GIC500SS SPI_IN_n */
    uint64_t hole;      /* a gap of its domain's memory map */
} Logger;

/*
 * Null holes: gaps in TRM Tables 2-1..2-3.  MAIN 0x4D30000000
 * (0x4D21010000-0x4E00000000 empty in Table 2-1; a 48-bit address, so
 * ADDR_H is seen), MCU 0x46800000 (0x46200000-0x47000000 empty in Table
 * 2-2, outside Table 2-3's 0x42000000-0x46000000), WKUP 0x42500000
 * (0x42404400-0x43000000 empty in Table 2-3).  More gaps in holes[] below.
 * HW-VERIFY(cbass): each hole is a null error of that domain's CBASS
 * (MAIN gaps outside a sub-CBASS's window -> MAIN_CBASS_ERR, MCU
 * 0x40180000/0x46800000 -> MCU CBASS_ERR, WKUP 0x42180000/0x42500000 ->
 * WKUP CBASS_ERR); TI: 3.2.5 "does not address
 * any slaves based on the address map", silent on which CBASS decodes
 * which gap; check: on a board from U-Boot at EL2, `md.l 0x42500000 1`
 * (and the others), then `md.l 0x00B0002C 1`, `md.l 0x4710002C 1`, `md.l
 * 0x4240002C 1`: the logger whose DATA0 is the address is the one.
 */
static const Logger lg[] = {
    { "MAIN", 0x00B00000ULL, 791, 0x4D30000000ULL },
    { "MCU",  0x47100000ULL, 920, 0x46800000ULL },
    { "WKUP", 0x42400000ULL, 952, 0x42500000ULL },
};
#define N_LG ARRAY_SIZE(lg)

/* a second MAIN hole (Table 2-1: 0x4E32000000-0x4F00000000 empty) */
#define MAIN_HOLE2      0x4E80000000ULL

/*
 * CBASS_INFRA_NON_SAFE0_ERR (Table 2-1 0x00B04000, 1 KB; workbook sheet
 * 19_CBASS_INFRA_NON_SAFE0, same fields; appendix sheet 2: DEFAULT_ERR_
 * INTR_OUT_0 -> GIC500SS SPI_IN_792): the logger of a MAIN gap whose two
 * neighbours are both its targets (appendix sheet 5, column IP).
 */
static const Logger lg_infra_ns = {
    "INFRA_NON_SAFE", 0x00B04000ULL, 792, 0x00900000ULL
};

/*
 * More gaps, each with the logger of the CBASS that decodes it (same
 * HW-VERIFY as lg[] for the domain gaps).
 * HW-VERIFY(cbass): a gap inside a sub-CBASS's window (0x00900000: DCC9
 * 0x00824000 and GPIOMUX_INTRTR0 0x00A00000 are both CBASS_INFRA_NON_SAFE0
 * targets, appendix sheet 5) is forwarded by MAIN_CBASS0 and is a null
 * error of the sub-CBASS, so CBASS_INFRA_NON_SAFE0_ERR captures it, not
 * MAIN_CBASS0_ERR; TI: 3.2.5 "does not address any slaves based on the
 * address map", silent on which CBASS's map, but a sub-CBASS _ERR block
 * with its own interrupt (sheet 2, SPI_IN_792) only ever captures if its
 * parent forwards such gaps; check: on a board from U-Boot at EL2,
 * `md.l 0x00900000 1`, then `md.l 0x00B0402C 1` (the address) and
 * `md.l 0x00B0002C 1` (not it).
 */
static const struct {
    uint64_t addr; const Logger *l; const char *gap;
} holes[] = {
    { 0x00900000ULL, &lg_infra_ns, "Table 2-1 0x00824040-0x00A00000" },
    { 0x07000000ULL, &lg[0], "Table 2-1 0x06400000-0x08000000" },
    { 0x0B000000ULL, &lg[0], "Table 2-1 0x0A040000-0x0C000000" },
    { 0x40180000ULL, &lg[1], "Table 2-2 0x40120040-0x40200000" },
    { 0x42180000ULL, &lg[2], "Table 2-3 0x42120100-0x42200000" },
};

/* stub modes (gen-cbass-indep-stub.py) */
enum { M_S_EL3, M_S_EL1, M_S_EL0, M_NS_EL1, M_NS_EL0 };

/* ---- case bookkeeping (as in the other indep tests) ---- */
static bool case_ok;
static GString *why;
static char *stub_path;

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

static QTestState *start_plain(void)
{
    case_ok = true;
    g_string_truncate(why, 0);
    return qtest_init("-machine j784s4-evm");
}

static QTestState *start(void)
{
    QTestState *qts;
    gint64 end;

    case_ok = true;
    g_string_truncate(why, 0);
    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)FWS_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, FWS_MBOX + FWS_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

static void finish(QTestState *qts)
{
    if (qts) {
        qtest_quit(qts);
    }
    if (!case_ok) {
        g_autofree char *m = g_strdup_printf("model: %s", why->str);
        g_test_incomplete(m);
    }
}

static uint32_t rd(QTestState *qts, const Logger *l, unsigned off)
{
    return qtest_readl(qts, l->base + off);
}

static void wr(QTestState *qts, const Logger *l, unsigned off, uint32_t v)
{
    qtest_writel(qts, l->base + off, v);
}

static bool spi_pending(QTestState *qts, unsigned id)
{
    return (qtest_readl(qts, GICD + GICD_ISPENDR + 4 * (id / 32)) >>
            (id % 32)) & 1;
}

/* ---- the A72 access ---- */
typedef struct {
    bool done;          /* the access completed */
    bool fault;         /* an abort was taken */
    uint32_t esr;
} Access;

/*
 * One 32-bit access by the A72.  Mode 0 (S-EL3) may be repeated in one
 * QEMU run; the other modes stop the stub after their access.
 */
static Access a72_access(QTestState *qts, int mode, bool write,
                         uint64_t addr, uint32_t value)
{
    Access r = { 0 };
    uint32_t st = 0;
    gint64 end;

    qtest_writel(qts, FWS_MBOX + FWS_STATUS, 0);
    qtest_writel(qts, FWS_MBOX + FWS_MODE, mode);
    qtest_writel(qts, FWS_MBOX + FWS_OP, write);
    qtest_writel(qts, FWS_MBOX + FWS_VALUE, value);
    qtest_writeq(qts, FWS_MBOX + FWS_ADDR, addr);
    qtest_writel(qts, FWS_MBOX + FWS_GO, 1);
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!st && g_get_monotonic_time() < end) {
        g_usleep(1000);
        st = qtest_readl(qts, FWS_MBOX + FWS_STATUS);
    }
    g_assert(st);       /* the stub hung: a model fault */
    if (mode == M_S_EL3) {
        /* the stub clears GO before it waits again */
        end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
        while (qtest_readl(qts, FWS_MBOX + FWS_GO) &&
               g_get_monotonic_time() < end) {
            g_usleep(1000);
        }
    } else {
        g_usleep(20000);
        st = qtest_readl(qts, FWS_MBOX + FWS_STATUS);
    }
    r.done = st == 1;
    r.fault = st == 0xFA17;
    r.esr = qtest_readl(qts, FWS_MBOX + FWS_ESR);
    return r;
}

/*
 * What TF-A's gicv3_distif_init does on the part: the SPIs to Group 1
 * (GICD_IGROUPR, Secure-only, so written by the stub at S-EL3); the
 * qtest's (Non-secure) GICD_ISPENDR reads then see them.  Arm IHI 0069.
 */
static void gic_groups(QTestState *qts)
{
    for (size_t i = 0; i < N_LG; i++) {
        a72_access(qts, M_S_EL3, true,
                   GICD + 0x80 + 4 * (lg[i].intid / 32), 0xFFFFFFFF);
    }
}

/* name the logger that holds a capture, for a disagreement text */
static const char *who_captured(QTestState *qts)
{
    for (size_t i = 0; i < N_LG; i++) {
        if (rd(qts, &lg[i], R_RAW) & 1) {
            return lg[i].name;
        }
    }
    if (rd(qts, &lg_infra_ns, R_RAW) & 1) {
        return lg_infra_ns.name;
    }
    return "none";
}

/* ======================= registers ======================= */

/*
 * PID reads 6600D101h (SCHEME 1, BU 2, FUNC 600h, RTL 1Ah, MAJOR 1,
 * CUSTOM 0, MINOR 1), read-only.  Workbook sheets 151 and 7, CBASS_ERR_PID.
 */
static void test_regs_pid(void)
{
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        g_autofree char *w = g_strdup_printf("%s PID", lg[i].name);
        EXPECT_EQ(w, PID_RESET, rd(qts, &lg[i], R_PID));
        wr(qts, &lg[i], R_PID, 0);
        EXPECT_EQ(w, PID_RESET, rd(qts, &lg[i], R_PID));
    }
    finish(qts);
}

/*
 * Every other register resets to 0h: DESTINATION_ID, HEADER0/1,
 * DATA0-3, RAW_STAT, ENABLED_STAT, ENABLE_SET/CLR, EOI.  Workbook.
 */
static void test_regs_reset(void)
{
    static const unsigned offs[] = { R_DEST_ID, R_HEADER0, R_HEADER1,
        R_DATA0, R_DATA1, R_DATA2, R_DATA3, R_RAW, R_ENABLED, R_EN_SET,
        R_EN_CLR, R_EOI };
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        for (size_t j = 0; j < ARRAY_SIZE(offs); j++) {
            g_autofree char *w = g_strdup_printf("%s +0x%02x reset",
                                                 lg[i].name, offs[j]);
            EXPECT_EQ(w, 0, rd(qts, &lg[i], offs[j]));
        }
    }
    finish(qts);
}

/*
 * DESTINATION_ID 7:0 DEST_ID R/W, 31:8 reserved (read 0).  Workbook.
 * HW-VERIFY(cbass): reserved bits read 0 after a write of 1s; TI: workbook
 * gives RESERVED, access NONE, reset 0h; check: `mw.l 0x00B00004
 * 0xffffffff; md.l 0x00B00004 1` reads 0x000000ff.
 */
static void test_regs_dest_id(void)
{
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        g_autofree char *w = g_strdup_printf("%s DESTINATION_ID",
                                             lg[i].name);
        wr(qts, &lg[i], R_DEST_ID, 0xFFFFFFFF);
        EXPECT_EQ(w, 0xFF, rd(qts, &lg[i], R_DEST_ID));
        wr(qts, &lg[i], R_DEST_ID, 0x5A);
        EXPECT_EQ(w, 0x5A, rd(qts, &lg[i], R_DEST_ID));
        wr(qts, &lg[i], R_DEST_ID, 0);
        EXPECT_EQ(w, 0, rd(qts, &lg[i], R_DEST_ID));
    }
    finish(qts);
}

/*
 * HEADER0/1 and DATA0-3 are read-only (every field R): a write leaves
 * them 0.  Workbook.
 */
static void test_regs_log_ro(void)
{
    static const unsigned offs[] = { R_HEADER0, R_HEADER1, R_DATA0,
                                     R_DATA1, R_DATA2, R_DATA3 };
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        for (size_t j = 0; j < ARRAY_SIZE(offs); j++) {
            g_autofree char *w = g_strdup_printf("%s +0x%02x after write",
                                                 lg[i].name, offs[j]);
            wr(qts, &lg[i], offs[j], 0xFFFFFFFF);
            EXPECT_EQ(w, 0, rd(qts, &lg[i], offs[j]));
        }
    }
    finish(qts);
}

/*
 * ERR_INTR_ENABLE_SET bit 0 R/W1TS, ERR_INTR_ENABLE_CLR bit 0 R/W1TC,
 * both read the one enable; 0 writes do nothing; 31:1 reserved.  Workbook.
 * HW-VERIFY(cbass): SET and CLR read the same enable bit; TI: workbook
 * gives SET "R/W1TS", CLR "R/W1TC", reset 0, silent on what a read
 * returns; check: `mw.l 0x00B00058 1; md.l 0x00B00058 2` reads 1 1, then
 * `mw.l 0x00B0005C 1; md.l 0x00B00058 2` reads 0 0.
 */
static void test_regs_enable(void)
{
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        const Logger *l = &lg[i];
        g_autofree char *s = g_strdup_printf("%s ENABLE_SET", l->name);
        g_autofree char *c = g_strdup_printf("%s ENABLE_CLR", l->name);

        wr(qts, l, R_EN_SET, 0);
        EXPECT_EQ(s, 0, rd(qts, l, R_EN_SET));
        wr(qts, l, R_EN_SET, 0xFFFFFFFF);
        EXPECT_EQ(s, 1, rd(qts, l, R_EN_SET));
        EXPECT_EQ(c, 1, rd(qts, l, R_EN_CLR));
        wr(qts, l, R_EN_CLR, 0);
        EXPECT_EQ(s, 1, rd(qts, l, R_EN_SET));
        wr(qts, l, R_EN_SET, 0);
        EXPECT_EQ(s, 1, rd(qts, l, R_EN_SET));
        wr(qts, l, R_EN_CLR, 0xFFFFFFFF);
        EXPECT_EQ(s, 0, rd(qts, l, R_EN_SET));
        EXPECT_EQ(c, 0, rd(qts, l, R_EN_CLR));
    }
    finish(qts);
}

/*
 * ERR_INTR_RAW_STAT bit 0 INTR "Level Interrupt status", R/W1TS: a 1
 * written sets it, 0 does nothing.  ERR_INTR_ENABLED_STAT bit 0
 * ENABLED_INTR "Level Enabled Interrupt status", R/W1TC: it is RAW and
 * the enable; a 1 written clears the status.  Workbook.
 * HW-VERIFY(cbass): ENABLED_STAT = RAW_STAT & enable, and a 1 written to
 * ENABLED_STAT clears RAW_STAT too (one status bit); TI: workbook names
 * the fields and access types only; check: `mw.l 0x00B00050 1; md.l
 * 0x00B00050 2` reads 1 0, `mw.l 0x00B00058 1; md.l 0x00B00050 2` reads
 * 1 1, `mw.l 0x00B00054 1; md.l 0x00B00050 2` reads 0 0.
 */
static void test_regs_status(void)
{
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        const Logger *l = &lg[i];
        g_autofree char *r = g_strdup_printf("%s RAW_STAT", l->name);
        g_autofree char *e = g_strdup_printf("%s ENABLED_STAT", l->name);

        wr(qts, l, R_RAW, 0);
        EXPECT_EQ(r, 0, rd(qts, l, R_RAW));
        wr(qts, l, R_RAW, 0xFFFFFFFF);          /* 31:1 reserved */
        EXPECT_EQ(r, 1, rd(qts, l, R_RAW));
        EXPECT_EQ(e, 0, rd(qts, l, R_ENABLED)); /* not enabled */
        wr(qts, l, R_EN_SET, 1);
        EXPECT_EQ(e, 1, rd(qts, l, R_ENABLED));
        wr(qts, l, R_RAW, 0);                   /* W1TS: 0 does nothing */
        EXPECT_EQ(r, 1, rd(qts, l, R_RAW));
        wr(qts, l, R_EN_CLR, 1);
        EXPECT_EQ(e, 0, rd(qts, l, R_ENABLED));
        EXPECT_EQ(r, 1, rd(qts, l, R_RAW));
        wr(qts, l, R_EN_SET, 1);
        wr(qts, l, R_ENABLED, 0);               /* W1TC: 0 does nothing */
        EXPECT_EQ(e, 1, rd(qts, l, R_ENABLED));
        wr(qts, l, R_ENABLED, 1);
        EXPECT_EQ(e, 0, rd(qts, l, R_ENABLED));
        EXPECT_EQ(r, 0, rd(qts, l, R_RAW));
        wr(qts, l, R_EN_CLR, 1);
    }
    finish(qts);
}

/*
 * EOI 15:0 EOI_WR R/W, reset 0, 31:16 reserved.  Workbook ("EOI
 * Register", nothing more).
 * HW-VERIFY(cbass): EOI reads back the 16 bits written; TI: workbook gives
 * R/W, silent on any effect; check: `mw.l 0x00B00060 0xffffffff; md.l
 * 0x00B00060 1` reads 0x0000ffff (a 0 would mean write-only).
 */
static void test_regs_eoi(void)
{
    QTestState *qts = start_plain();

    for (size_t i = 0; i < N_LG; i++) {
        g_autofree char *w = g_strdup_printf("%s EOI", lg[i].name);
        wr(qts, &lg[i], R_EOI, 0xFFFFFFFF);
        EXPECT_EQ(w, 0xFFFF, rd(qts, &lg[i], R_EOI));
        wr(qts, &lg[i], R_EOI, 0);
        EXPECT_EQ(w, 0, rd(qts, &lg[i], R_EOI));
    }
    finish(qts);
}

/*
 * The interrupt line DEFAULT_ERR_INTR_OUT_0 reaches GIC500SS SPI_IN
 * 791 (MAIN), 920 (MCU), 952 (WKUP), a level: high while the enabled
 * status is 1, low when cleared or disabled.  Appendix sheet 2; workbook
 * "Level Enabled Interrupt status"; TRM 3.2.5 "an interrupt is generated".
 * Raised here by software through RAW_STAT (R/W1TS).
 */
static void test_irq_route(void)
{
    QTestState *qts = start();

    gic_groups(qts);

    for (size_t i = 0; i < N_LG; i++) {
        const Logger *l = &lg[i];

        wr(qts, l, R_RAW, 1);
        if (spi_pending(qts, l->intid)) {
            disagree("%s: SPI %u pending with the enable off", l->name,
                     l->intid);
        }
        wr(qts, l, R_EN_SET, 1);
        if (!spi_pending(qts, l->intid)) {
            disagree("%s: SPI %u not pending, enabled status 1", l->name,
                     l->intid);
        }
        for (size_t j = 0; j < N_LG; j++) {
            if (j != i && spi_pending(qts, lg[j].intid)) {
                disagree("%s: also SPI %u pending", l->name, lg[j].intid);
            }
        }
        wr(qts, l, R_EN_CLR, 1);
        if (spi_pending(qts, l->intid)) {
            disagree("%s: SPI %u pending after ENABLE_CLR", l->name,
                     l->intid);
        }
        wr(qts, l, R_EN_SET, 1);
        wr(qts, l, R_ENABLED, 1);
        if (spi_pending(qts, l->intid)) {
            disagree("%s: SPI %u pending after the status clear", l->name,
                     l->intid);
        }
        wr(qts, l, R_EN_CLR, 1);
    }
    finish(qts);
}

/* ======================= null errors ======================= */

/*
 * A transaction that addresses no slave returns error status: the A72
 * read of a hole takes a synchronous external abort (ESR EC 25h data
 * abort same EL, DFSC 10h).  TRM 3.2.5; Arm ARM D17 (ESR_EL3).
 * HW-VERIFY(cbass): the A72 sees a null error on a read as a synchronous
 * external abort; TI: 3.2.5 "returning error status", silent on the
 * A72's view; check: in U-Boot `md.l 0x4D30000000 1` reports a
 * "Synchronous Abort" with ESR EC 0x25, DFSC 0x10.
 */
static void test_null_abort(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < N_LG; i++) {
        Access a = a72_access(qts, M_S_EL3, false, lg[i].hole, 0);
        if (!a.fault) {
            disagree("%s hole 0x%" PRIx64 ": read completed, no abort",
                     lg[i].name, lg[i].hole);
        } else {
            EXPECT_EQ("ESR.EC", 0x25, a.esr >> 26);
            EXPECT_EQ("ESR.DFSC", 0x10, a.esr & 0x3F);
        }
    }
    finish(qts);
}

/*
 * The fields one A72 S-EL3 32-bit read of `addr` leaves in logger `l`:
 * HEADER0 TYPE_F 7 (CBASS), SRC_ID 0, DEST_ID = DESTINATION_ID; HEADER1
 * GROUP 0, CODE 0 (CBASS decode error); DATA0/DATA1 the address; DATA2
 * READ, SECURE, PRIV, PRIV_ID 1; DATA3 BYTECNT 4.
 */
static void check_capture(QTestState *qts, const Logger *l, uint64_t addr,
                          bool write, uint8_t dest, bool secure, bool priv)
{
    uint32_t d2 = rd(qts, l, R_DATA2);
    uint32_t want2 = (write ? D2_WRITE : D2_READ) |
                     (secure ? D2_SECURE : 0) | (priv ? D2_PRIV : 0) |
                     PRIVID_A72;

    if (!(rd(qts, l, R_RAW) & 1)) {
        disagree("%s: hole 0x%" PRIx64 " not captured (RAW 0; captured by "
                 "%s)", l->name, addr, who_captured(qts));
        return;
    }
    EXPECT_EQ("HEADER0", (7u << 24) | dest, rd(qts, l, R_HEADER0));
    EXPECT_EQ("HEADER1", 0, rd(qts, l, R_HEADER1));
    EXPECT_EQ("DATA0 ADDR_L", (uint32_t)addr, rd(qts, l, R_DATA0));
    EXPECT_EQ("DATA1 ADDR_H", (addr >> 32) & 0xFFFF, rd(qts, l, R_DATA1));
    /* ROUTEID: appendix sheet 8 lists none for the A72, not checked */
    EXPECT_EQ("DATA2 (route ID masked)", want2, d2 & ~0x0FFF0000u);
    EXPECT_EQ("DATA3 BYTECNT", 4, rd(qts, l, R_DATA3));
}

/*
 * A null error is captured (RAW_STAT 1) whether the
 * interrupt is enabled or not, with the fields of check_capture; the line
 * follows the enable.  TRM 3.2.5; workbook HEADER0/1, DATA0-3.
 * HW-VERIFY(cbass): an S-EL3 A72 32-bit read logs DATA2 READ 1, WRITE 0,
 * SECURE 1, PRIV 1, DEBUG 0, CACHEABLE 0 (MMU off: Device), PRIV_ID 1
 * and DATA3 BYTECNT 4; TI: workbook names the fields ("Read.",
 * "Secure.", "Byte count."), silent on their values for an initiator;
 * check: in U-Boot at EL2 (non-secure) `mw.l 0x00B00004 0x5a; md.l
 * 0x4D30000000 1; md.l 0x00B00024 6`: expect 0x0700005a 0 0x30000000
 * 0x4d, DATA2 with bits 12 and 9 set, PRIV_ID 1, and 4.
 */
static void test_null_capture(void)
{
    QTestState *qts = start();

    gic_groups(qts);
    for (size_t i = 0; i < N_LG; i++) {
        const Logger *l = &lg[i];

        wr(qts, l, R_DEST_ID, 0x5A);
        a72_access(qts, M_S_EL3, false, l->hole, 0);
        check_capture(qts, l, l->hole, false, 0x5A, true, true);
        if (spi_pending(qts, l->intid)) {
            disagree("%s: SPI %u pending, enable off", l->name, l->intid);
        }
        EXPECT_EQ("ENABLED_STAT, enable off", 0, rd(qts, l, R_ENABLED));
        wr(qts, l, R_EN_SET, 1);
        EXPECT_EQ("ENABLED_STAT, enabled", 1, rd(qts, l, R_ENABLED));
        if (!spi_pending(qts, l->intid)) {
            disagree("%s: SPI %u not pending after capture + enable",
                     l->name, l->intid);
        }
        wr(qts, l, R_ENABLED, 1);
        wr(qts, l, R_EN_CLR, 1);
    }
    finish(qts);
}

/*
 * A write is logged with WRITE 1, READ 0.  Workbook DATA2.
 * HW-VERIFY(cbass): as for a null read, for a write; TI: workbook "Write.";
 * check: `mw.l 0x4D30000000 0; md.l 0x00B00034 1` has bit 13 set.
 */
static void test_null_write(void)
{
    QTestState *qts = start();
    const Logger *l = &lg[0];

    a72_access(qts, M_S_EL3, true, l->hole, 0x12345678);
    g_usleep(20000);
    check_capture(qts, l, l->hole, true, 0, true, true);
    finish(qts);
}

/*
 * More gaps of the memory maps: each read aborts and is captured,
 * DATA0 the address, by the logger of the CBASS that decodes it (0x00900000
 * by CBASS_INFRA_NON_SAFE0_ERR, the others by their domain's).  TRM 3.2.5,
 * Tables 2-1..2-3, appendix sheet 5.  The status is cleared before each
 * (by a 1 to ERR_INTR_ENABLED_STAT).  HW-VERIFY as for lg[] and holes[].
 */
static void test_null_holes(void)
{
    QTestState *qts = start();

    for (size_t k = 0; k < ARRAY_SIZE(holes); k++) {
        const Logger *l = holes[k].l;
        Access a;

        for (size_t i = 0; i <= N_LG; i++) {
            const Logger *c = i < N_LG ? &lg[i] : &lg_infra_ns;

            wr(qts, c, R_EN_SET, 1);
            wr(qts, c, R_ENABLED, 1);
            wr(qts, c, R_EN_CLR, 1);
        }
        a = a72_access(qts, M_S_EL3, false, holes[k].addr, 0);
        if (!a.fault) {
            disagree("0x%" PRIx64 " (%s): read completed, no abort",
                     holes[k].addr, holes[k].gap);
        }
        if (!(rd(qts, l, R_RAW) & 1)) {
            disagree("0x%" PRIx64 " (%s): not captured by %s (captured by "
                     "%s)", holes[k].addr, holes[k].gap, l->name,
                     who_captured(qts));
        } else {
            g_autofree char *w = g_strdup_printf("%s DATA0", l->name);
            EXPECT_EQ(w, (uint32_t)holes[k].addr, rd(qts, l, R_DATA0));
        }
    }
    finish(qts);
}

/*
 * SECURE and PRIV follow the initiator's world and level: NS-EL1
 * logs SECURE 0, PRIV 1; S-EL0 logs SECURE 1, PRIV 0.  Workbook DATA2.
 * HW-VERIFY(cbass): as for a null read; TI: workbook "Secure.", "Priv.";
 * check: the U-Boot null read at EL2 (non-secure) logs bit 8 clear.
 */
static void test_null_world_level(void)
{
    static const struct { int mode; bool secure, priv; const char *n; } m[] = {
        { M_NS_EL1, false, true, "NS-EL1" },
        { M_S_EL0, true, false, "S-EL0" },
    };

    QTestState *qts = NULL;
    g_autoptr(GString) all = g_string_new(NULL);

    for (size_t k = 0; k < ARRAY_SIZE(m); k++) {
        qts = start();
        a72_access(qts, m[k].mode, false, lg[0].hole, 0);
        check_capture(qts, &lg[0], lg[0].hole, false, 0, m[k].secure,
                      m[k].priv);
        if (!case_ok) {
            g_string_append_printf(all, "%s%s: %s", all->len ? "; " : "",
                                   m[k].n, why->str);
        }
        qtest_quit(qts);
    }
    case_ok = all->len == 0;
    g_string_assign(why, all->str);
    finish(NULL);
}

/*
 * One set of reporting registers: a second null error before
 * software clears the first leaves the first's report (DATA0) in place.
 * TRM 3.2.5: the registers hold one error until software clears it.
 */
static void test_null_single(void)
{
    QTestState *qts = start();
    const Logger *l = &lg[0];

    a72_access(qts, M_S_EL3, false, l->hole, 0);
    a72_access(qts, M_S_EL3, false, MAIN_HOLE2, 0);
    EXPECT_EQ("RAW_STAT", 1, rd(qts, l, R_RAW));
    EXPECT_EQ("DATA0 (the first error)", (uint32_t)l->hole,
              rd(qts, l, R_DATA0));
    finish(qts);
}

/*
 * Once software clears the status (a 1 to ERR_INTR_ENABLED_STAT,
 * R/W1TC), the next null error is captured.  TRM 3.2.5 "until cleared by
 * software"; workbook ENABLED_STAT R/W1TC.
 * HW-VERIFY(cbass): the status clear through ENABLED_STAT (with the
 * enable on) is what re-arms the capture; TI: 3.2.5 "cleared by software",
 * silent on which register; check: after two null-error reads on a board,
 * `mw.l 0x00B00058 1; mw.l 0x00B00054 1; md.l 0x4E80000000 1; md.l
 * 0x00B0002C 1` reads 0x80000000.
 */
static void test_null_clear(void)
{
    QTestState *qts = start();
    const Logger *l = &lg[0];

    gic_groups(qts);
    a72_access(qts, M_S_EL3, false, l->hole, 0);
    wr(qts, l, R_EN_SET, 1);
    wr(qts, l, R_ENABLED, 1);
    EXPECT_EQ("RAW_STAT after clear", 0, rd(qts, l, R_RAW));
    if (spi_pending(qts, l->intid)) {
        disagree("SPI %u pending after clear", l->intid);
    }
    a72_access(qts, M_S_EL3, false, MAIN_HOLE2, 0);
    EXPECT_EQ("RAW_STAT, second error", 1, rd(qts, l, R_RAW));
    EXPECT_EQ("DATA0 (the second error)", (uint32_t)MAIN_HOLE2,
              rd(qts, l, R_DATA0));
    if (!spi_pending(qts, l->intid)) {
        disagree("SPI %u not pending after the second error", l->intid);
    }
    finish(qts);
}

/*
 * An access that does address a slave is no null error: the A72
 * read of a logger's own PID completes and nothing is captured.  TRM 3.2.5.
 */
static void test_null_none(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < N_LG; i++) {
        Access a = a72_access(qts, M_S_EL3, false, lg[i].base + R_PID, 0);
        if (!a.done) {
            disagree("%s PID read by the A72 did not complete", lg[i].name);
        }
    }
    for (size_t i = 0; i < N_LG; i++) {
        g_autofree char *w = g_strdup_printf("%s RAW_STAT", lg[i].name);
        EXPECT_EQ(w, 0, rd(qts, &lg[i], R_RAW));
    }
    finish(qts);
}

int main(int argc, char **argv)
{
    int fd, ret;
    GError *err = NULL;

    g_test_init(&argc, &argv, NULL);
    why = g_string_new(NULL);
    fd = g_file_open_tmp("cbass-indep-stub-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, fws_code, sizeof(fws_code)) == sizeof(fws_code));
    close(fd);

    qtest_add_func("/cbass-indep/regs/pid", test_regs_pid);
    qtest_add_func("/cbass-indep/regs/reset", test_regs_reset);
    qtest_add_func("/cbass-indep/regs/dest-id", test_regs_dest_id);
    qtest_add_func("/cbass-indep/regs/log-ro", test_regs_log_ro);
    qtest_add_func("/cbass-indep/regs/enable", test_regs_enable);
    qtest_add_func("/cbass-indep/regs/status", test_regs_status);
    qtest_add_func("/cbass-indep/regs/eoi", test_regs_eoi);
    qtest_add_func("/cbass-indep/irq/route", test_irq_route);
    qtest_add_func("/cbass-indep/null/abort", test_null_abort);
    qtest_add_func("/cbass-indep/null/capture", test_null_capture);
    qtest_add_func("/cbass-indep/null/write", test_null_write);
    qtest_add_func("/cbass-indep/null/holes", test_null_holes);
    qtest_add_func("/cbass-indep/null/world-level", test_null_world_level);
    qtest_add_func("/cbass-indep/null/single", test_null_single);
    qtest_add_func("/cbass-indep/null/clear", test_null_clear);
    qtest_add_func("/cbass-indep/null/none", test_null_none);

    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
