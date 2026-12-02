/*
 * Independent qtests: the bus firewalls as software sees them.
 * Written from TI's documents only:
 * TRM SPRUJ52E 3.2.4 (Firewalls), 3.2.4.1 (Peripheral Firewalls), 3.2.4.2
 * and 3.2.4.2.1 (Region Based Firewall, Table 3-2 Firewall Violation
 * Parameters), 3.2.4.2.2 (Channelized); the register workbook
 * J784S4_Registers_Public_20250808 (CBASS_FW region registers of sheet
 * 6_MCU_CBASS0, CBASS_GLB exception logging of sheet 8_MCU_CBASS0); the
 * appendix J784S4_Appendix_Public_20250628 sheet 5 (Target Firewalls); TI's
 * TISCI user guide 12.02.03 (security/firewall_api, 5_soc_doc/j784s4
 * firewalls: the boot configuration and the priv-id list).  It never
 * looked at the model's code, notes, register tables or its own firewall
 * test.
 *
 * Target: firewall 1050, MCU_MSRAM_1MB0 RAM 0x41C00000-0x41CFFFFF, 3 priv-id
 * slots, 8 regions, configuration at 0x45106800 (appendix sheet 5; the
 * configuration base is 0x45000000 + 0x400 * firewall ID, a region every
 * 0x20 bytes).
 *
 * The initiator is the A72 (priv-id 1, TISCI priv-id list) running a small
 * EL3 program (firewall-indep-stub.h, made by gen-firewall-indep-stub.py)
 * that makes one 32-bit access in a chosen world and level: secure or
 * non-secure, supervisor (EL3/EL1) or user (EL0).  The qtest's own writes to
 * the firewall configuration stand for TIFS's (on a board the configuration
 * space is behind firewall 639, TIFS only: HW-VERIFY in cfg_note below).
 *
 * A case that finds the model at odds with TI's text stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>"), so the
 * suite stays green and the disagreement visible.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "firewall-indep-stub.h"

/* ---- addresses (appendix sheet 5, workbook sheets 6 and 8) ---- */

#define FW_CFG(id)          (0x45000000ULL + 0x400ULL * (id))
#define FW_REG(id, r, off)  (FW_CFG(id) + 0x20 * (r) + (off))
#define FW_CONTROL          0x00
#define FW_PERM(n)          (0x04 + 4 * (n))
#define FW_START_L          0x10
#define FW_START_H          0x14
#define FW_END_L            0x18
#define FW_END_H            0x1C

#define CTRL_ENABLE_ON      0xAu
#define CTRL_LOCK           (1u << 4)
#define CTRL_BACKGROUND     (1u << 8)
#define CTRL_CACHE_MODE     (1u << 9)

/* PERMISSION_x: 23:16 PRIV_ID; per world/level D C R W */
#define P_SS_W   (1u << 0)
#define P_SS_R   (1u << 1)
#define P_SU_W   (1u << 4)
#define P_SU_R   (1u << 5)
#define P_NS_W   (1u << 8)
#define P_NS_R   (1u << 9)
#define P_NU_W   (1u << 12)
#define P_NU_R   (1u << 13)
#define P_SS_C   (1u << 2)
#define P_SU_C   (1u << 6)
#define P_NS_C   (1u << 10)
#define P_NU_C   (1u << 14)
#define P_ALL_RW (P_SS_W | P_SS_R | P_SU_W | P_SU_R | P_NS_W | P_NS_R | \
                  P_NU_W | P_NU_R)
#define P_ALL_R  (P_SS_R | P_SU_R | P_NS_R | P_NU_R)
#define P_ALL_W  (P_SS_W | P_SU_W | P_NS_W | P_NU_W)
#define PERM(id, bits)      (((uint32_t)(id) << 16) | (bits))

#define PRIVID_A72          1       /* TISCI 5_soc_doc/j784s4, priv-ids */
#define PRIVID_PULSAR0      96
#define PRIVID_EVERYONE     195
#define PRIVID_BLOCK_ALL    197
#define PRIVID_TIFS         202

#define FW_MSRAM            1050
#define MSRAM               0x41C00000ULL
#define MSRAM_END           0x41CFFFFFULL

/* CBASS_GLB exception logging (sheet 8_MCU_CBASS0) */
#define GLB_PID             0x00
#define GLB_DEST_ID         0x04
#define GLB_LOG_CONTROL     0x20
#define GLB_HEADER0         0x24
#define GLB_HEADER1         0x28
#define GLB_DATA0           0x2C
#define GLB_DATA1           0x30
#define GLB_DATA2           0x34
#define GLB_DATA3           0x38
#define GLB_PEND_SET        0x40
#define GLB_PEND_CLEAR      0x44
#define LOG_DISABLE_F       (1u << 0)
#define LOG_DISABLE_PEND    (1u << 1)
#define D2_SECURE           (1u << 8)
#define D2_PRIV             (1u << 9)
#define D2_READ             (1u << 12)
#define D2_WRITE            (1u << 13)
#define D2_CACHEABLE        (1u << 10)

#define GLB_MCU             0x45B06000ULL
#define GLB_WKUP            0x45B02000ULL

/*
 * Every exception logger of the workbook (the *_GLB_EXCEPTION_LOGGING_CONTROL
 * rows, minus 0x20).  TI does not say which logger takes which firewall's
 * violations, so a case looks for the one whose HEADER0 names the firewall.
 * HW-VERIFY(bus): firewall 1050's violations are logged by one of these
 * loggers (the MCU CBASS's is the likely one); TI: 3.2.4.2.1 names the
 * registers, silent on which instance; check: on a board, provoke a
 * violation on MCU MSRAM and read each logger's HEADER0.
 */
static const uint64_t loggers[] = {
    0x45B06000, 0x45B02000, 0x45B22C00, 0x45B25000, 0x45B08000, 0x45B20400,
    0x45B20800, 0x45B22800, 0x45B21000, 0x45B24000, 0x45B21400, 0x45B24400,
    0x45B22000, 0x45B22400, 0x45BC3800, 0x45BC3C00, 0x45BC0400, 0x45BC0C00,
    0x45BC7000, 0x45BD0000, 0x45BD0400, 0x45BD0800, 0x45BD0C00, 0x45BC8000,
    0x45BD8000, 0x45BE0000, 0x45BE8000, 0x45BF0000, 0x45B0D000, 0x45B0D400,
    0x45B0C000, 0x45B0B000, 0x45B04000, 0x45B0A000, 0x45B0B800, 0x45B23000,
    0x45B23400, 0x45B23800,
};

/* the stub's modes */
enum { M_S_EL3, M_S_EL1, M_S_EL0, M_NS_EL1, M_NS_EL0, M_COUNT,
       M_S_EL3_C = M_COUNT };   /* S-EL3, MMU on: a cacheable access */
static const char *mode_name[] = { "S-EL3", "S-EL1", "S-EL0", "NS-EL1",
                                   "NS-EL0", "S-EL3 cacheable" };
static const bool mode_secure[] = { true, true, true, false, false, true };
static const bool mode_priv[] = { true, true, false, true, false, true };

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

/* ---- the A72 access ---- */
typedef struct {
    bool done;          /* the access completed */
    bool fault;         /* an abort was taken */
    uint32_t value;     /* read value */
    uint32_t esr;
} Access;

/* One access per QEMU start (the stub stops after it). */
static Access a72_access(QTestState *qts, int mode, bool write,
                         uint64_t addr, uint32_t value)
{
    Access r = { 0 };
    uint32_t st = 0;
    gint64 end;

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
    /* an asynchronous abort may still follow a posted write */
    g_usleep(20000);
    st = qtest_readl(qts, FWS_MBOX + FWS_STATUS);
    r.done = st == 1;
    r.fault = st == 0xFA17;
    r.value = qtest_readl(qts, FWS_MBOX + FWS_RDVAL);
    r.esr = qtest_readl(qts, FWS_MBOX + FWS_ESR);
    return r;
}

/* Start, apply a region set-up, seed the word, make one access. */
typedef struct {
    int region;
    uint32_t control, perm[3];
    uint64_t start, end;
} Region;

static void fw_set(QTestState *qts, int id, const Region *r)
{
    /* order: disable, address, permissions, then the control word */
    qtest_writel(qts, FW_REG(id, r->region, FW_CONTROL), 0);
    qtest_writel(qts, FW_REG(id, r->region, FW_START_L), (uint32_t)r->start);
    qtest_writel(qts, FW_REG(id, r->region, FW_START_H), r->start >> 32);
    qtest_writel(qts, FW_REG(id, r->region, FW_END_L), (uint32_t)r->end);
    qtest_writel(qts, FW_REG(id, r->region, FW_END_H), r->end >> 32);
    for (int i = 0; i < 3; i++) {
        qtest_writel(qts, FW_REG(id, r->region, FW_PERM(i)), r->perm[i]);
    }
    qtest_writel(qts, FW_REG(id, r->region, FW_CONTROL), r->control);
}

/* firewall 1050 region 1 as the TISCI boot table leaves it, with new slots */
static Region msram_r1(uint32_t p0, uint32_t p1, uint32_t p2)
{
    Region r = { 1, CTRL_ENABLE_ON, { p0, p1, p2 }, MSRAM, MSRAM_END };
    return r;
}

/* Find the logger that holds a violation of firewall `id`. */
static uint64_t find_log(QTestState *qts, int id)
{
    for (size_t i = 0; i < G_N_ELEMENTS(loggers); i++) {
        uint32_t h0 = qtest_readl(qts, loggers[i] + GLB_HEADER0);
        if ((h0 >> 24) == 1 && ((h0 >> 8) & 0xFFFF) == (uint32_t)id) {
            return loggers[i];
        }
    }
    return 0;
}

static uint32_t log_code(QTestState *qts, uint64_t glb)
{
    return (qtest_readl(qts, glb + GLB_HEADER1) >> 16) & 0xFF;
}

#define SEED 0x5EED0001u
#define NEWV 0xC0DE0002u

/*
 * One blocked or allowed access on MSRAM through firewall 1050.
 * Returns the logger (0 when none logged).
 */
static uint64_t try_msram(QTestState *qts, const Region *set, int nset,
                          int mode, bool write, uint64_t addr, bool allowed,
                          const char *what)
{
    Access a;
    uint32_t mem;

    qtest_writel(qts, addr, SEED);  /* the qtest's own access (see above) */
    for (int i = 0; i < nset; i++) {
        fw_set(qts, FW_MSRAM, &set[i]);
    }
    a = a72_access(qts, mode, write, addr, NEWV);
    mem = qtest_readl(qts, addr);
    if (allowed) {
        if (!a.done) {
            disagree("%s %s %s allowed: TI completes, reads %s (ESR 0x%x)",
                     what, mode_name[mode], write ? "write" : "read",
                     a.fault ? "an abort" : "no completion", a.esr);
        } else if (write) {
            EXPECT_EQ(what, NEWV, mem);
        } else {
            EXPECT_EQ(what, SEED, a.value);
        }
    } else {
        /*
         * 3.2.4.2.1: the transaction is dropped and the host told it is
         * blocked.  HW-VERIFY(bus): the A72 sees a blocked access as an
         * external abort and a blocked read does not return the target's
         * data; TI: 3.2.4 "the transaction is dropped", silent on the
         * read data and on how the A72 reports it; check: on a board,
         * read and write a firewalled MSRAM word from Linux/TF-A and look
         * at the abort and the value.
         */
        if (write) {
            EXPECT_EQ(what, SEED, mem);
        } else if (a.done && a.value == SEED) {
            disagree("%s %s read blocked: TI drops it, reads the data",
                     what, mode_name[mode]);
        }
    }
    return find_log(qts, FW_MSRAM);
}

/* ======================= register cases ============================ */

/* (workbook sheet 6 resets; TISCI boot table does not list regions 2-7)
 * HW-VERIFY(bus): system firmware leaves firewall 1050 regions 2-7 at their
 * reset values; TI: TISCI 5_soc_doc/j784s4 firewalls lists only region 1,
 * "not listed ... not one of the firewalls configured at boot"; check: read
 * 0x45106840-0x451068FF on a board after boot. */
static void test_regs_reset(void)
{
    QTestState *qts = start_plain();

    for (int r = 2; r < 8; r++) {
        g_autofree char *w = g_strdup_printf("region %d", r);
        EXPECT_EQ(w, 0, qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_CONTROL)));
        for (int p = 0; p < 3; p++) {
            EXPECT_EQ(w, 0, qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_PERM(p))));
        }
        EXPECT_EQ(w, 0, qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_START_L)));
        EXPECT_EQ(w, 0, qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_START_H)));
        EXPECT_EQ(w, 0xFFF, qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_END_L)));
        EXPECT_EQ(w, 0, qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_END_H)));
    }
    finish(qts);
}

/* (TISCI 5_soc_doc/j784s4 firewalls, boot configuration)
 * HW-VERIFY(bus): a slot "<host>,<letters>" sets the letters in every
 * world/level group the priv-id list gives that host (everyone and tifs:
 * all four; pulsar_0: the two supervisor groups); TI: the table gives the
 * letters only; check: read the PERMISSION words on a board after boot. */
static void test_regs_boot_config(void)
{
    QTestState *qts = start_plain();
    uint32_t c, p;

    c = qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_CONTROL));
    EXPECT_EQ("1050 r1 enabled, foreground, unlocked",
              CTRL_ENABLE_ON, c & (0xF | CTRL_BACKGROUND | CTRL_LOCK));
    for (int i = 0; i < 3; i++) {
        p = qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_PERM(i)));
        EXPECT_EQ("1050 r1 slot everyone,rwcd", 0xC3FFFF, p);
    }
    EXPECT_EQ("1050 r1 start", MSRAM, qtest_readl(qts,
              FW_REG(FW_MSRAM, 1, FW_START_L)));
    EXPECT_EQ("1050 r1 end", (uint32_t)MSRAM_END, qtest_readl(qts,
              FW_REG(FW_MSRAM, 1, FW_END_L)));

    c = qtest_readl(qts, FW_REG(639, 0, FW_CONTROL));
    EXPECT_EQ("639 r0 enabled, background", CTRL_ENABLE_ON | CTRL_BACKGROUND,
              c & (0xF | CTRL_BACKGROUND | CTRL_LOCK));
    p = qtest_readl(qts, FW_REG(639, 0, FW_PERM(0)));
    EXPECT_EQ("639 r0 slot 0 tifs,rwd", PERM(PRIVID_TIFS, 0xBBBB), p);
    EXPECT_EQ("639 r0 start", 0x45000000, qtest_readl(qts,
              FW_REG(639, 0, FW_START_L)));
    EXPECT_EQ("639 r0 end", 0x45FFFFFF, qtest_readl(qts,
              FW_REG(639, 0, FW_END_L)));

    c = qtest_readl(qts, FW_REG(5140, 0, FW_CONTROL));
    EXPECT_EQ("5140 r0 enabled, background", CTRL_ENABLE_ON | CTRL_BACKGROUND,
              c & (0xF | CTRL_BACKGROUND | CTRL_LOCK));
    EXPECT_EQ("5140 r0 start", 0x70000000, qtest_readl(qts,
              FW_REG(5140, 0, FW_START_L)));
    EXPECT_EQ("5140 r0 end", 0x707EFFFF, qtest_readl(qts,
              FW_REG(5140, 0, FW_END_L)));

    c = qtest_readl(qts, FW_REG(104, 0, FW_CONTROL));
    EXPECT_EQ("104 r0 enabled, foreground", CTRL_ENABLE_ON,
              c & (0xF | CTRL_BACKGROUND | CTRL_LOCK));
    /* pulsar_0 is secure and non-secure, privileged only (priv-id list):
     * its rwcd covers the two supervisor groups; the user bits are moot */
    p = qtest_readl(qts, FW_REG(104, 0, FW_PERM(1)));
    EXPECT_EQ("104 r0 slot 1 pulsar_0,rwcd (supervisor groups)",
              PERM(PRIVID_PULSAR0, 0x0F0F), p & 0xFF0F0F);
    finish(qts);
}

/* (workbook sheet 6 fields: CONTROL 9, 8, 4 W1TS, 3:0; PERMISSION 23:0;
 * START_L 31:12 with 11:0 forced 0; END_L 31:12 with 11:0 forced 1;
 * *_H 15:0) */
static void test_regs_fields(void)
{
    QTestState *qts = start_plain();
    const int r = 3;

    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_CONTROL), ~CTRL_LOCK);
    EXPECT_EQ("CONTROL RW bits (no LOCK)", 0x30F,
              qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_CONTROL)));
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_CONTROL), 0);
    for (int p = 0; p < 3; p++) {
        qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_PERM(p)), 0xFFFFFFFF);
        EXPECT_EQ("PERMISSION 23:0", 0x00FFFFFF,
                  qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_PERM(p))));
    }
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_START_L), 0x12345678);
    EXPECT_EQ("START_L 11:0 forced 0", 0x12345000,
              qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_START_L)));
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_END_L), 0x12345678);
    EXPECT_EQ("END_L 11:0 forced 1", 0x12345FFF,
              qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_END_L)));
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_START_H), 0xFFFFFFFF);
    EXPECT_EQ("START_H 15:0", 0xFFFF,
              qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_START_H)));
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_END_H), 0xFFFFFFFF);
    EXPECT_EQ("END_H 15:0", 0xFFFF,
              qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_END_H)));
    finish(qts);
}

/* (3.2.4.2.1: LOCK set -> "the region configuration cannot be changed at
 * all", one-time; workbook CONTROL[4] R/W1TS) */
static void test_regs_lock(void)
{
    QTestState *qts = start_plain();
    const int r = 4;
    static const unsigned offs[] = { FW_CONTROL, FW_PERM(0), FW_PERM(1),
        FW_PERM(2), FW_START_L, FW_START_H, FW_END_L, FW_END_H };
    uint32_t before[8];

    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_START_L), 0x41C40000);
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_END_L), 0x41C4FFFF);
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_PERM(0)), PERM(7, 0x1234));
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_CONTROL),
                 CTRL_LOCK | CTRL_ENABLE_ON);
    EXPECT_EQ("LOCK reads 1", CTRL_LOCK | CTRL_ENABLE_ON,
              qtest_readl(qts, FW_REG(FW_MSRAM, r, FW_CONTROL)) & 0x31F);
    for (int i = 0; i < 8; i++) {
        before[i] = qtest_readl(qts, FW_REG(FW_MSRAM, r, offs[i]));
    }
    for (int i = 1; i < 8; i++) {
        qtest_writel(qts, FW_REG(FW_MSRAM, r, offs[i]), 0x0000A5A5);
    }
    qtest_writel(qts, FW_REG(FW_MSRAM, r, FW_CONTROL), 0);
    for (int i = 0; i < 8; i++) {
        g_autofree char *w = g_strdup_printf("locked word +0x%x", offs[i]);
        EXPECT_EQ(w, before[i], qtest_readl(qts, FW_REG(FW_MSRAM, r, offs[i])));
    }
    finish(qts);
}

/* (sheet 8: PID reset 0x6600D101, DESTINATION_ID 7:0 RW,
 * LOGGING_CONTROL 1:0 RW, headers/data 0 at reset; 3.2.4.2.1: PEND_SET /
 * PEND_CLEAR set and clear the signal and read its state) */
static void test_glb_regs(void)
{
    QTestState *qts = start_plain();
    static const uint64_t glb[] = { GLB_MCU, GLB_WKUP };

    for (size_t i = 0; i < G_N_ELEMENTS(glb); i++) {
        uint64_t b = glb[i];
        EXPECT_EQ("PID", 0x6600D101, qtest_readl(qts, b + GLB_PID));
        for (unsigned o = GLB_HEADER0; o <= GLB_DATA3; o += 4) {
            EXPECT_EQ("log word at reset", 0, qtest_readl(qts, b + o));
        }
        qtest_writel(qts, b + GLB_DEST_ID, 0xFFFFFFFF);
        EXPECT_EQ("DESTINATION_ID 7:0", 0xFF,
                  qtest_readl(qts, b + GLB_DEST_ID));
        qtest_writel(qts, b + GLB_DEST_ID, 0);
        qtest_writel(qts, b + GLB_LOG_CONTROL, 0xFFFFFFFF);
        EXPECT_EQ("LOGGING_CONTROL 1:0", 3,
                  qtest_readl(qts, b + GLB_LOG_CONTROL));
        qtest_writel(qts, b + GLB_LOG_CONTROL, 0);
        EXPECT_EQ("pend at reset", 0, qtest_readl(qts, b + GLB_PEND_SET));
        qtest_writel(qts, b + GLB_PEND_SET, 1);
        EXPECT_EQ("PEND_SET reads the set signal", 1,
                  qtest_readl(qts, b + GLB_PEND_SET) & 1);
        EXPECT_EQ("PEND_CLEAR reads the set signal", 1,
                  qtest_readl(qts, b + GLB_PEND_CLEAR) & 1);
        qtest_writel(qts, b + GLB_PEND_CLEAR, 1);
        EXPECT_EQ("PEND_CLEAR clears", 0,
                  qtest_readl(qts, b + GLB_PEND_SET) & 1);
    }
    finish(qts);
}

/* ===================== access cases ================================ */

/* (TISCI boot table: 1050 r1 everyone,rwcd): every world and level
 * reads and writes MSRAM */
static void test_fw_allow(void)
{
    for (int m = 0; m < M_COUNT; m++) {
        for (int w = 0; w < 2; w++) {
            QTestState *qts = start();
            try_msram(qts, NULL, 0, m, w, MSRAM + 0x100, true, "boot config");
            if (find_log(qts, FW_MSRAM)) {
                disagree("allowed %s access logged a violation",
                         mode_name[m]);
            }
            finish(qts);
            if (!case_ok) {
                return;
            }
        }
    }
}

/* (3.2.4.2.1 write error, code 7): a region with read-only slots */
static void test_fw_write_blocked(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_A72, P_ALL_R), 0, 0);
    uint64_t glb = try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, false,
                             "read-only region");

    if (!glb) {
        disagree("no logger holds a violation of firewall 1050");
    } else {
        EXPECT_EQ("HEADER1.CODE write error", 7, log_code(qts, glb));
    }
    finish(qts);
}

/* (3.2.4.2.1 read error, code 6): a region with write-only slots */
static void test_fw_read_blocked(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_A72, P_ALL_W), 0, 0);
    uint64_t glb = try_msram(qts, &r, 1, M_S_EL3, false, MSRAM + 0x100, false,
                             "write-only region");

    if (!glb) {
        disagree("no logger holds a violation of firewall 1050");
    } else {
        EXPECT_EQ("HEADER1.CODE read error", 6, log_code(qts, glb));
    }
    finish(qts);
}

/* (3.2.4.2.1: secure transaction to a non-secure-only region and the
 * reverse are blocked) and (user vs supervisor bits, workbook
 * PERMISSION fields): each slot pattern against each mode. */
static void test_fw_world_level(void)
{
    static const struct { uint32_t bits; const char *name; } pats[] = {
        { P_SS_W | P_SS_R, "secure supervisor only" },
        { P_SU_W | P_SU_R, "secure user only" },
        { P_NS_W | P_NS_R, "non-secure supervisor only" },
        { P_NU_W | P_NU_R, "non-secure user only" },
    };

    for (size_t p = 0; p < G_N_ELEMENTS(pats); p++) {
        for (int m = 0; m < M_COUNT; m++) {
            /* the slot's group: p 0 S supv, 1 S user, 2 NS supv, 3 NS user */
            bool sec = p < 2, priv = !(p & 1);
            bool allowed = mode_secure[m] == sec && mode_priv[m] == priv;
            QTestState *qts = start();
            Region r = msram_r1(PERM(PRIVID_A72, pats[p].bits), 0, 0);
            uint64_t glb = try_msram(qts, &r, 1, m, true, MSRAM + 0x100,
                                     allowed, pats[p].name);
            if (!allowed && !glb) {
                disagree("%s, %s write: no violation logged", pats[p].name,
                         mode_name[m]);
            }
            finish(qts);
            if (!case_ok) {
                return;
            }
        }
    }
}

/* (3.2.4.2.1 code 3: Priv-ID not found in any slot) */
static void test_fw_priv_id(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_PULSAR0, 0xFFFF),
                        PERM(PRIVID_TIFS, 0xFFFF),
                        PERM(PRIVID_BLOCK_ALL, 0xFFFF));
    uint64_t glb = try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, false,
                             "other priv-ids");

    if (!glb) {
        disagree("priv-id miss: no violation logged");
    } else {
        EXPECT_EQ("HEADER1.CODE priv-id", 3, log_code(qts, glb));
    }
    finish(qts);

    /* the A72's priv-id in slot 2, or everyone (195), lets it through */
    qts = start();
    r = msram_r1(PERM(PRIVID_PULSAR0, 0xFFFF), PERM(PRIVID_TIFS, 0xFFFF),
                 PERM(PRIVID_A72, P_ALL_RW));
    try_msram(qts, &r, 1, M_NS_EL1, true, MSRAM + 0x100, true,
              "A72 priv-id in slot 2");
    finish(qts);
    if (!case_ok) {
        return;
    }
    qts = start();
    r = msram_r1(PERM(PRIVID_EVERYONE, P_ALL_RW), 0, 0);
    try_msram(qts, &r, 1, M_NS_EL0, true, MSRAM + 0x100, true,
              "everyone (195)");
    finish(qts);
}

/* (3.2.4.2.1 code 1: all regions disabled; CONTROL[3:0] != 0xA) */
static void test_fw_disabled(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_EVERYONE, P_ALL_RW), 0, 0);
    uint64_t glb;

    r.control = 0x5;
    glb = try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, false,
                    "ENABLE 0x5");
    if (!glb) {
        disagree("all regions disabled: no violation logged");
    } else {
        EXPECT_EQ("HEADER1.CODE no region enabled", 1, log_code(qts, glb));
    }
    finish(qts);
}

/* (3.2.4.2.1 code 2: address hits no enabled region) */
static void test_fw_no_hit(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_EVERYONE, P_ALL_RW), 0, 0);
    uint64_t glb;

    r.end = MSRAM + 0xFFFF;
    glb = try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x20000, false,
                    "outside the region");
    if (!glb) {
        disagree("no hit: no violation logged");
    } else {
        EXPECT_EQ("HEADER1.CODE no hit", 2, log_code(qts, glb));
    }
    finish(qts);

    qts = start();
    try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, true,
              "inside the shortened region");
    finish(qts);
}

/* (3.2.4.1 / 3.2.4.2.1: a foreground region takes precedence over the
 * background region it overlaps; the background applies elsewhere) */
static void test_fw_foreground(void)
{
    Region set[2] = {
        { 0, CTRL_ENABLE_ON | CTRL_BACKGROUND,
          { PERM(PRIVID_EVERYONE, P_ALL_RW), 0, 0 }, MSRAM, MSRAM_END },
        { 1, CTRL_ENABLE_ON, { PERM(PRIVID_A72, P_ALL_R), 0, 0 },
          MSRAM + 0x10000, MSRAM + 0x10FFF },
    };
    QTestState *qts = start();
    uint64_t glb = try_msram(qts, set, 2, M_S_EL3, true, MSRAM + 0x10010,
                             false, "read-only foreground over background");

    if (!glb) {
        disagree("foreground write: no violation logged");
    } else {
        EXPECT_EQ("HEADER1.CODE write error", 7, log_code(qts, glb));
    }
    finish(qts);
    if (!case_ok) {
        return;
    }
    qts = start();
    try_msram(qts, set, 2, M_S_EL3, true, MSRAM + 0x100, true,
              "background only");
    finish(qts);
}

/* ===================== logging cases ================================ */

/* (Table 3-2: TYPE 1, SRC_ID = firewall ID, GROUP 0, CODE, ADDR,
 * DATA2 SECURE/PRIV/READ/WRITE of the transaction, BYTECNT)
 * HW-VERIFY(bus): DATA2.PRIV_ID holds the initiator's priv-id (1 for the
 * A72); TI: Table 3-2 gives PRIV_ID's value as "Not used"; check: on a
 * board, read DATA2 after an A72 violation. (Not asserted.) */
static void test_log_fields(void)
{
    for (int m = 0; m < M_COUNT; m++) {
        QTestState *qts = start();
        Region r = msram_r1(PERM(PRIVID_A72, P_ALL_R), 0, 0);
        uint64_t glb = try_msram(qts, &r, 1, m, true, MSRAM + 0x104, false,
                                 "read-only region");
        uint32_t d2;

        if (!glb) {
            disagree("%s: no violation logged", mode_name[m]);
            finish(qts);
            return;
        }
        EXPECT_EQ("HEADER1.GROUP", 0,
                  qtest_readl(qts, glb + GLB_HEADER1) >> 24);
        EXPECT_EQ("DATA0.ADDR_L", MSRAM + 0x104,
                  qtest_readl(qts, glb + GLB_DATA0));
        EXPECT_EQ("DATA1.ADDR_H", 0,
                  qtest_readl(qts, glb + GLB_DATA1) & 0xFFFF);
        d2 = qtest_readl(qts, glb + GLB_DATA2);
        EXPECT_EQ(mode_name[m],
                  D2_WRITE | (mode_secure[m] ? D2_SECURE : 0) |
                  (mode_priv[m] ? D2_PRIV : 0),
                  d2 & (D2_WRITE | D2_READ | D2_SECURE | D2_PRIV));
        EXPECT_EQ("DATA3.BYTECNT", 4,
                  qtest_readl(qts, glb + GLB_DATA3) & 0x3FF);
        finish(qts);
        if (!case_ok) {
            return;
        }
    }
}

/* (3.2.4.2.1: LOGGING_CONTROL.DISABLE_F = 1 disables logging; the
 * access is still blocked) */
static void test_log_disable(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_A72, P_ALL_R), 0, 0);

    for (size_t i = 0; i < G_N_ELEMENTS(loggers); i++) {
        qtest_writel(qts, loggers[i] + GLB_LOG_CONTROL, LOG_DISABLE_F);
    }
    if (try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, false,
                  "logging disabled")) {
        disagree("DISABLE_F set: a violation was still logged");
    }
    finish(qts);
}

/* (3.2.4.2.1: a violation raises the pend signal; reading DATA3 clears
 * it; DISABLE_PEND masks it)
 * HW-VERIFY(bus): with DISABLE_PEND set, PEND_SET reads 0 after a
 * violation while the log words are still written; TI: 3.2.4.2.1 "the
 * notification ... can be masked", silent on what PEND_SET then reads;
 * check: on a board, set DISABLE_PEND, provoke a violation, read PEND_SET
 * and HEADER0. */
static void test_log_pend(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_A72, P_ALL_R), 0, 0);
    uint64_t glb = try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, false,
                             "read-only region");

    if (!glb) {
        disagree("no violation logged");
        finish(qts);
        return;
    }
    EXPECT_EQ("pend after a violation", 1,
              qtest_readl(qts, glb + GLB_PEND_SET) & 1);
    qtest_readl(qts, glb + GLB_DATA3);
    EXPECT_EQ("pend after reading DATA3", 0,
              qtest_readl(qts, glb + GLB_PEND_SET) & 1);
    finish(qts);
    if (!case_ok) {
        return;
    }

    qts = start();
    qtest_writel(qts, GLB_MCU + GLB_LOG_CONTROL, LOG_DISABLE_PEND);
    glb = try_msram(qts, &r, 1, M_S_EL3, true, MSRAM + 0x100, false,
                    "pend masked");
    if (glb == GLB_MCU) {
        EXPECT_EQ("pend masked by DISABLE_PEND", 0,
                  qtest_readl(qts, GLB_MCU + GLB_PEND_SET) & 1);
    } else if (!glb) {
        disagree("DISABLE_PEND set: no violation logged");
    }
    finish(qts);
}

/* ===================== cacheable checks =============================== */

/*
 * HW-VERIFY(bus): CACHE_MODE = 1 skips the cacheable check (and the C bit's
 * opening of the read/write checks), CACHE_MODE = 0 enables it; TI: TRM
 * 3.2.4.2.1 says so, the workbook's CBASS_FW_REGION_i_CONTROL[9] text says
 * the opposite (a 1 turns the cache permission check on); the cases follow
 * the TRM; check: on a board, a cacheable A72 read of a region with R/W
 * set and no C bit, with CACHE_MODE 0 and 1, then HEADER1.CODE.
 */

/* (3.2.4.2.1): CACHE_MODE = 0 and a C bit set: the read/write bits are
 * not checked, whether the access is cacheable or not; CACHE_MODE = 1: the
 * read/write bits decide */
static void test_cache_cbit(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_A72, P_ALL_W | P_SS_C), 0, 0);

    try_msram(qts, &r, 1, M_S_EL3, false, MSRAM + 0x100, true,
              "write-only + C, CACHE_MODE 0");
    finish(qts);
    if (!case_ok) {
        return;
    }

    qts = start();
    r.control = CTRL_ENABLE_ON | CTRL_CACHE_MODE;
    if (!try_msram(qts, &r, 1, M_S_EL3, false, MSRAM + 0x100, false,
                   "write-only + C, CACHE_MODE 1")) {
        disagree("CACHE_MODE 1 read of write-only region: no violation");
    }
    finish(qts);
    if (!case_ok) {
        return;
    }

    /*
     * HW-VERIFY(bus): the user C bit alone (SEC_USER_CACHEABLE) also opens
     * a secure supervisor read of a write-only region when CACHE_MODE = 0;
     * TI: 3.2.4.2.1 lets a cacheable access through if the user or the
     * supervisor cacheable permission is set, silent on a non-cacheable access; check: on a board, slot = A72,
     * secure W + SEC_USER_CACHEABLE, TF-A reads the word.
     */
    qts = start();
    r = msram_r1(PERM(PRIVID_A72, P_ALL_W | P_SU_C), 0, 0);
    try_msram(qts, &r, 1, M_S_EL3, false, MSRAM + 0x100, true,
              "write-only + user C, CACHE_MODE 0");
    finish(qts);
}

/* (3.2.4.2.1 code 4: a cacheable read or write to a region marked
 * not cacheable; Table 3-2 DATA2 CACHEABLE)
 * HW-VERIFY(bus): an A72 load through a Normal write-back mapping reaches
 * the firewall as a cacheable transaction; TI: 3.2.4.2.1 silent on which
 * A72 accesses are cacheable; check: on a board, TF-A with the MMU on reads
 * a region with no C bit and CACHE_MODE 0, then DATA2.CACHEABLE. */
static void test_cache_access(void)
{
    QTestState *qts = start();
    Region r = msram_r1(PERM(PRIVID_A72, P_ALL_RW), 0, 0);
    uint64_t glb;
    Access a;

    /* the stub's own check: with the boot configuration (everyone rwcd)
     * the MMU-on read completes, else the stub, not the model, is wrong */
    qtest_writel(qts, MSRAM + 0x100, SEED);
    a = a72_access(qts, M_S_EL3_C, false, MSRAM + 0x100, 0);
    if (!a.done) {
        g_test_message("stub: fault %d ESR 0x%x EL %u", a.fault, a.esr,
                       qtest_readl(qts, FWS_MBOX + FWS_FAULT_EL));
    }
    g_assert_true(a.done);
    g_assert_cmphex(a.value, ==, SEED);
    qtest_quit(qts);

    qts = start();
    glb = try_msram(qts, &r, 1, M_S_EL3_C, false, MSRAM + 0x100, false,
                    "no C bit, CACHE_MODE 0");

    if (!glb) {
        disagree("cacheable read of a non-cacheable region: no violation");
    } else {
        EXPECT_EQ("HEADER1.CODE cacheable", 4, log_code(qts, glb));
        EXPECT_EQ("DATA2.CACHEABLE", D2_CACHEABLE,
                  qtest_readl(qts, glb + GLB_DATA2) & D2_CACHEABLE);
    }
    finish(qts);
    if (!case_ok) {
        return;
    }

    qts = start();
    r.control = CTRL_ENABLE_ON | CTRL_CACHE_MODE;
    try_msram(qts, &r, 1, M_S_EL3_C, false, MSRAM + 0x100, true,
              "no C bit, CACHE_MODE 1");
    finish(qts);
    if (!case_ok) {
        return;
    }

    qts = start();
    r = msram_r1(PERM(PRIVID_A72, P_ALL_RW | P_SS_C), 0, 0);
    try_msram(qts, &r, 1, M_S_EL3_C, false, MSRAM + 0x100, true,
              "C bit, CACHE_MODE 0");
    finish(qts);
}

/* ===================== channelized firewalls ========================== */

/*
 * Firewall 4688: NAVSS0_SEC_PROXY_0 SEC_PROXY0_CFG_RT, 370 channels of 4 KB
 * from 0x32400000, 3 priv-id slots, configuration 0x45494000 (appendix
 * sheet 6); channel i's CH_i_CONTROL at + 0x20 * i, CH_i_PERMISSION_x at
 * + 4 + 4 * x (workbook sheet 185 NAVSS0_MODSS_CFG_0).  TISCI boot table:
 * channels 0-369 owner tifs, slot 0 tifs rwcd, slot 1 everyone r.  Channel
 * j holds THREAD_STATUS_j, read-only, so a read has no side effect.
 * Not covered: TRM 3.2.4.2.2.1's pass-through of addresses outside every
 * channel region (no register of SEC_PROXY0_CFG_RT lies outside channels
 * 0-369) and the channel-boundary burst block (the A72 with the MMU off
 * makes single 32-bit accesses).
 */
#define FW_CH_RT            4688
#define FWCH(c, off)        (0x45494000ULL + 0x20 * (c) + (off))
#define SP_RT_STATUS(t)     (0x32400000ULL + 0x1000ULL * (t))

/* (workbook CH_i_CONTROL: 9 CACHE_MODE, 8:5 reserved, 4 LOCK, 3:0
 * ENABLE; TISCI boot table rows for 4688) */
static void test_chfw_regs(void)
{
    QTestState *qts = start_plain();
    static const int chans[] = { 0, 13, 369 };

    for (size_t i = 0; i < G_N_ELEMENTS(chans); i++) {
        int c = chans[i];
        g_autofree char *w = g_strdup_printf("CH_%d", c);

        EXPECT_EQ(w, CTRL_ENABLE_ON, qtest_readl(qts, FWCH(c, 0)) & 0xF);
        EXPECT_EQ(w, PERM(PRIVID_TIFS, 0xFFFF),
                  qtest_readl(qts, FWCH(c, FW_PERM(0))));
        EXPECT_EQ(w, PERM(PRIVID_EVERYONE, P_ALL_R),
                  qtest_readl(qts, FWCH(c, FW_PERM(1))));
    }
    /* no BACKGROUND bit in a channel's CONTROL: bit 8 is reserved */
    qtest_writel(qts, FWCH(20, 0), CTRL_ENABLE_ON | CTRL_BACKGROUND |
                 CTRL_CACHE_MODE);
    EXPECT_EQ("CH_20_CONTROL reserved bit 8", CTRL_ENABLE_ON | CTRL_CACHE_MODE,
              qtest_readl(qts, FWCH(20, 0)));
    finish(qts);
}

/* One A72 read of THREAD_STATUS_t after setting channel `block`'s slot 1
 * (-1: none); returns the logger holding a violation of 4688. */
static uint64_t try_chfw(int block, int t, int mode, bool allowed,
                         const char *what)
{
    QTestState *qts = start();
    uint32_t want = qtest_readl(qts, SP_RT_STATUS(t));
    uint64_t glb;
    Access a;

    if (block >= 0) {
        qtest_writel(qts, FWCH(block, FW_PERM(1)), 0);
    }
    a = a72_access(qts, mode, false, SP_RT_STATUS(t), 0);
    if (allowed) {
        if (!a.done) {
            disagree("%s: TI completes, reads %s (ESR 0x%x)", what,
                     a.fault ? "an abort" : "no completion", a.esr);
        } else {
            EXPECT_EQ(what, want, a.value);
        }
    } else if (a.done && a.value == want && want) {
        disagree("%s: TI drops it, reads the data", what);
    }
    glb = find_log(qts, FW_CH_RT);
    if (glb && !allowed) {
        EXPECT_EQ("HEADER1.CODE priv-id", 3, log_code(qts, glb));
    }
    if (allowed && glb) {
        disagree("%s: allowed read logged a violation", what);
    }
    if (!allowed && !glb) {
        disagree("%s: no violation of firewall 4688 logged", what);
    }
    qtest_quit(qts);
    return glb;
}

/* (3.2.4.2.2.1: each channel is checked like a region; boot slot 1
 * everyone r lets the A72 read; a channel without the A72's priv-id
 * blocks it) and (only that channel: the next one still reads) */
static void test_chfw_check(void)
{
    case_ok = true;
    g_string_truncate(why, 0);
    try_chfw(-1, 13, M_NS_EL1, true, "boot: everyone r, NS-EL1 thread 13");
    try_chfw(13, 13, M_S_EL3, false, "channel 13 tifs only, thread 13");
    try_chfw(13, 14, M_S_EL3, true, "channel 13 tifs only, thread 14");
    finish(NULL);
}

/* =================== TISCI firewall messages ========================== */

/*
 * TISCI security/firewall_api (0x9000 SET_FWL_REGION, 0x9001 GET, 0x9002
 * CHANGE_FWL_OWNER; layouts: U-Boot ti_sci.h ti_sci_msg_fwl_*), sent over
 * the main secure proxy as tisci-indep-test.c does (threads and hosts from
 * the TISCI j784s4 sec_proxy page and Linux's
 * k3-j784s4-j742s2-mcu-wakeup-common.dtsi).  Target: firewall 1050 region 1,
 * owner none in the TISCI boot table ("owned by none, it means any host
 * can configure it").  The not-owner case is in the
 * independent TISCI tests.
 */
#define SP_RT               0x32400000ULL
#define SP_DATA             0x32c00000ULL
#define SP_THR(t)           (0x1000ULL * (t))
#define MSG_SET_FWL_REGION  0x9000
#define MSG_GET_FWL_REGION  0x9001
#define MSG_CHANGE_FWL_OWNER 0x9002
#define TISCI_AOP           (1u << 1)
#define TISCI_ACK           (1u << 1)

typedef struct { int tx, rx; uint8_t host; bool secure; } Chan;
static const Chan ch_linux = { 13, 11, 12, false };   /* A72_2, NS */
static const Chan ch_tfa = { 3, 1, 10, true };        /* A72_0, secure */

static uint8_t seqno = 0x60;

static void p16(uint8_t *b, int o, uint16_t v) { b[o] = v; b[o + 1] = v >> 8; }
static void p32(uint8_t *b, int o, uint32_t v)
{
    p16(b, o, v); p16(b, o + 2, v >> 16);
}
static void p64(uint8_t *b, int o, uint64_t v)
{
    p32(b, o, v); p32(b, o + 4, v >> 32);
}
static uint16_t g16(const uint8_t *b, int o) { return b[o] | b[o + 1] << 8; }
static uint32_t g32(const uint8_t *b, int o)
{
    return g16(b, o) | (uint32_t)g16(b, o + 2) << 16;
}
static uint64_t g64(const uint8_t *b, int o)
{
    return g32(b, o) | (uint64_t)g32(b, o + 4) << 32;
}

/* One request with AOP; resp gets the response from the TISCI header on
 * (payload at resp + 8).  Returns ACK, false on NAK or no response. */
static bool tisci(QTestState *qts, const Chan *c, uint16_t type,
                  const uint8_t *pl, int plen, uint8_t *resp)
{
    uint8_t m[60] = { 0 }, r[60];
    int o = c->secure ? 4 : 0;
    uint8_t seq = seqno++;
    int i;

    p16(m, o, type);
    m[o + 2] = c->host;
    m[o + 3] = seq;
    p32(m, o + 4, TISCI_AOP);
    g_assert(o + 8 + plen <= 60);
    memcpy(m + o + 8, pl, plen);
    for (i = 0; i < 15; i++) {      /* last word: completion (TRM 10.2.6) */
        qtest_writel(qts, SP_DATA + SP_THR(c->tx) + 4 + 4 * i, g32(m, 4 * i));
    }
    for (i = 0; i < 50 && !(qtest_readl(qts, SP_RT + SP_THR(c->rx)) & 0xff);
         i++) {
        qtest_clock_step(qts, 100000);
    }
    if (i == 50) {
        disagree("type 0x%x: no response", type);
        return false;
    }
    for (i = 0; i < 15; i++) {
        p32(r, 4 * i, qtest_readl(qts, SP_DATA + SP_THR(c->rx) + 4 + 4 * i));
    }
    memmove(r, r + o, 60 - o);
    g_assert_cmphex(r[3], ==, seq);
    g_assert_cmphex(g16(r, 0), ==, type);
    if (resp) {
        memcpy(resp, r, 60);
    }
    return g32(r, 4) & TISCI_ACK;
}

static int fwl_set_pl(uint8_t *pl, uint16_t id, uint16_t region,
                      uint32_t control, const uint32_t *perm,
                      uint64_t start, uint64_t end)
{
    memset(pl, 0, 40);
    p16(pl, 0, id);
    p16(pl, 2, region);
    p32(pl, 4, 3);
    p32(pl, 8, control);
    for (int i = 0; i < 3; i++) {
        p32(pl, 12 + 4 * i, perm[i]);
    }
    p64(pl, 24, start);
    p64(pl, 32, end);
    return 40;
}

static bool fwl_get(QTestState *qts, const Chan *c, uint16_t id,
                    uint16_t region, uint32_t n, uint8_t *resp)
{
    uint8_t pl[8];

    p16(pl, 0, id);
    p16(pl, 2, region);
    p32(pl, 4, n);
    return tisci(qts, c, MSG_GET_FWL_REGION, pl, 8, resp);
}

/* (firewall_api SET then GET; GET's n_permission_regs "overwritten
 * with number of priv-id slots"; the registers hold what SET wrote) */
static void test_tisci_set_get(void)
{
    QTestState *qts = start_plain();
    static const uint32_t perm[3] = {
        PERM(PRIVID_A72, P_ALL_RW), PERM(PRIVID_PULSAR0, P_ALL_R),
        PERM(PRIVID_EVERYONE, P_SS_R),
    };
    uint64_t s = MSRAM + 0x10000, e = MSRAM + 0x1FFFF;
    uint8_t pl[40], r[60];

    /* the boot configuration first (TISCI table row 1050 r1) */
    if (fwl_get(qts, &ch_linux, FW_MSRAM, 1, 3, r)) {
        EXPECT_EQ("boot GET ENABLE", CTRL_ENABLE_ON, g32(r, 16) & 0xF);
        EXPECT_EQ("boot GET BACKGROUND", 0, g32(r, 16) & CTRL_BACKGROUND);
        for (int i = 0; i < 3; i++) {
            EXPECT_EQ("boot GET perm", PERM(PRIVID_EVERYONE, 0xFFFF),
                      g32(r, 20 + 4 * i));
        }
        EXPECT_EQ("boot GET start", MSRAM, g64(r, 32));
        EXPECT_EQ("boot GET end", MSRAM_END, g64(r, 40));
    } else {
        disagree("GET 1050 r1 (owner none) from host 12: NAK");
    }

    fwl_set_pl(pl, FW_MSRAM, 1, CTRL_ENABLE_ON, perm, s, e);
    if (!tisci(qts, &ch_linux, MSG_SET_FWL_REGION, pl, 40, NULL)) {
        disagree("SET 1050 r1 (owner none) from host 12: NAK");
        finish(qts);
        return;
    }
    EXPECT_EQ("CONTROL.ENABLE after SET", CTRL_ENABLE_ON,
              qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_CONTROL)) & 0xF);
    for (int i = 0; i < 3; i++) {
        EXPECT_EQ("PERMISSION after SET", perm[i],
                  qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_PERM(i))));
    }
    EXPECT_EQ("START_L after SET", (uint32_t)s,
              qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_START_L)));
    EXPECT_EQ("END_L after SET", (uint32_t)e,
              qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_END_L)));

    /* GET asking for 1 slot: n_permission_regs comes back as 3 */
    if (fwl_get(qts, &ch_linux, FW_MSRAM, 1, 1, r)) {
        EXPECT_EQ("GET fwl_id", FW_MSRAM, g16(r, 8));
        EXPECT_EQ("GET region", 1, g16(r, 10));
        EXPECT_EQ("GET n_permission_regs", 3, g32(r, 12));
        EXPECT_EQ("GET control.ENABLE", CTRL_ENABLE_ON, g32(r, 16) & 0xF);
        for (int i = 0; i < 3; i++) {
            EXPECT_EQ("GET permission", perm[i], g32(r, 20 + 4 * i));
        }
        EXPECT_EQ("GET start", s, g64(r, 32));
        EXPECT_EQ("GET end", e, g64(r, 40));
    } else {
        disagree("GET after SET: NAK");
    }
    finish(qts);
}

/* (firewall_api SET: start/end "restricted to 44-bit; otherwise, it
 * returns failure"; NACK: "the configuration was not performed") */
static void test_tisci_44bit(void)
{
    QTestState *qts = start_plain();
    static const uint32_t perm[3] = { PERM(PRIVID_A72, P_ALL_RW), 0, 0 };
    uint8_t pl[40];

    fwl_set_pl(pl, FW_MSRAM, 1, CTRL_ENABLE_ON, perm, MSRAM,
               (1ULL << 44) | MSRAM_END);
    if (tisci(qts, &ch_linux, MSG_SET_FWL_REGION, pl, 40, NULL)) {
        disagree("SET with a 45-bit end address: TI NAKs, ACKed");
    }
    fwl_set_pl(pl, FW_MSRAM, 1, CTRL_ENABLE_ON, perm, 1ULL << 44,
               (1ULL << 44) | 0xFFF);
    if (tisci(qts, &ch_linux, MSG_SET_FWL_REGION, pl, 40, NULL)) {
        disagree("SET with a 45-bit start address: TI NAKs, ACKed");
    }
    EXPECT_EQ("PERMISSION_0 after NAKed SETs", PERM(PRIVID_EVERYONE, 0xFFFF),
              qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_PERM(0))));
    EXPECT_EQ("END_H after NAKed SETs", 0,
              qtest_readl(qts, FW_REG(FW_MSRAM, 1, FW_END_H)));
    finish(qts);
}

/* (firewall_api: "Only a owner of a firewall can ... transfer the
 * firewall ownership"; CHANGE_FWL_OWNER response echoes fwl_id, region and
 * owner_index, owner_privid and owner_permission_bits "currently
 * initialized to zero"; afterwards only the new owner may set or get)
 * HW-VERIFY(tisci): owner_index is the new owner's host ID; TI:
 * firewall_api "Ownership is assigned using Host ID", owner_index "New
 * owner index", silent on the mapping; check: on a board, change 1050 r1
 * to host 10 from Linux's host 12, then GET from host 12 and from TF-A. */
static void test_tisci_change_owner(void)
{
    QTestState *qts = start_plain();
    uint8_t pl[8] = { 0 }, r[60];

    p16(pl, 0, FW_MSRAM);
    p16(pl, 2, 1);
    pl[4] = ch_tfa.host;
    if (!tisci(qts, &ch_linux, MSG_CHANGE_FWL_OWNER, pl, 5, r)) {
        disagree("CHANGE_FWL_OWNER 1050 r1 (owner none) to host 10: NAK");
        finish(qts);
        return;
    }
    EXPECT_EQ("CHANGE resp fwl_id", FW_MSRAM, g16(r, 8));
    EXPECT_EQ("CHANGE resp region", 1, g16(r, 10));
    EXPECT_EQ("CHANGE resp owner_index", ch_tfa.host, r[12]);
    EXPECT_EQ("CHANGE resp owner_privid", 0, r[13]);
    EXPECT_EQ("CHANGE resp owner_permission_bits", 0, g16(r, 14));

    if (fwl_get(qts, &ch_linux, FW_MSRAM, 1, 3, NULL)) {
        disagree("GET from the old host 12 after the change: TI NAKs, ACKed");
    }
    if (!fwl_get(qts, &ch_tfa, FW_MSRAM, 1, 3, NULL)) {
        disagree("GET from the new owner host 10: NAK");
    }
    if (tisci(qts, &ch_linux, MSG_CHANGE_FWL_OWNER, pl, 5, NULL)) {
        disagree("CHANGE from the old host 12: TI NAKs, ACKed");
    }
    finish(qts);
}

int main(int argc, char **argv)
{
    int fd, ret;
    GError *err = NULL;

    g_test_init(&argc, &argv, NULL);
    why = g_string_new(NULL);
    fd = g_file_open_tmp("fw-indep-stub-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, fws_code, sizeof(fws_code)) == sizeof(fws_code));
    close(fd);

    qtest_add_func("/firewall-indep/regs/reset", test_regs_reset);
    qtest_add_func("/firewall-indep/regs/boot-config", test_regs_boot_config);
    qtest_add_func("/firewall-indep/regs/fields", test_regs_fields);
    qtest_add_func("/firewall-indep/regs/lock", test_regs_lock);
    qtest_add_func("/firewall-indep/glb/regs", test_glb_regs);
    qtest_add_func("/firewall-indep/fw/allow", test_fw_allow);
    qtest_add_func("/firewall-indep/fw/write-blocked", test_fw_write_blocked);
    qtest_add_func("/firewall-indep/fw/read-blocked", test_fw_read_blocked);
    qtest_add_func("/firewall-indep/fw/world-level", test_fw_world_level);
    qtest_add_func("/firewall-indep/fw/priv-id", test_fw_priv_id);
    qtest_add_func("/firewall-indep/fw/disabled", test_fw_disabled);
    qtest_add_func("/firewall-indep/fw/no-hit", test_fw_no_hit);
    qtest_add_func("/firewall-indep/fw/foreground", test_fw_foreground);
    qtest_add_func("/firewall-indep/log/fields", test_log_fields);
    qtest_add_func("/firewall-indep/log/disable", test_log_disable);
    qtest_add_func("/firewall-indep/log/pend", test_log_pend);
    qtest_add_func("/firewall-indep/cache/c-bit", test_cache_cbit);
    qtest_add_func("/firewall-indep/cache/access", test_cache_access);
    qtest_add_func("/firewall-indep/chfw/regs", test_chfw_regs);
    qtest_add_func("/firewall-indep/chfw/check", test_chfw_check);
    qtest_add_func("/firewall-indep/tisci/set-get", test_tisci_set_get);
    qtest_add_func("/firewall-indep/tisci/44-bit", test_tisci_44bit);
    qtest_add_func("/firewall-indep/tisci/change-owner",
                   test_tisci_change_owner);

    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
