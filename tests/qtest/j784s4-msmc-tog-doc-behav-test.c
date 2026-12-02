/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: behaviours of TRM SPRUJ52E 8.1.2 (MSMC Functional Description)
 * that the MSMC tests (the /a72-indep/msmc/ and /j784s4-boot/msmc- cases)
 * do not show: rows M22, M25, M38, M57, M90, M94 and M26 of
 * TRM 8.1.2.
 *
 * - fw-fail (M22): 8.1.2.12, the MSMC has no firewall of its own and
 *   relies on the system firewalls in front of its entry points; a
 *   transaction that fails them returns a protection error and has no
 *   side effect; 8.1.2.5 and 8.1.2.8, a firewall failure does not raise
 *   the null slave error event. A NAVSS0 initiator (Route ID 160,
 *   NAVSS0_PROXY_0 DST: appendix 20250628 sheet 008) reaches the MSMC
 *   SRAM through the NAVSS0_VIRTSS firewalls 5140 and 5141 (appendix sheet
 *   005: NB_SLV0/1__MEM0, 0x60000000-0x7FFFFFFF; their registers at
 *   0x45000000 + 0x400 x ID, TRM 3.2.4). With their region over the SRAM
 *   disabled the read is refused by the firewall ("no region hit", TRM
 *   Table 3-2 code 2, logged in NAVSS0_VIRTSS_DMSC_GLB, workbook
 *   0x45B0B800), and the MSMC's null slave event (SMIRSTAT, workbook sheet
 *   59 0x6E005008) and capture (NULL_SLV_STAT0 0x6E00A000, NULL_SLV_CNT
 *   0x6E00A018) stay 0.
 * - prot-over-addr (M25): 8.1.2.5, protection error status wins over
 *   addressing error status when both apply. The same initiator reads
 *   past the 8 MB of SRAM (Table 8-6), an invalid memory range (Table 8-4,
 *   addressing error) that no region of its firewalls covers: the
 *   firewall refuses it and the null slave stays clear; the same address
 *   read by the test itself (no firewall on its path) is the null slave's
 *   addressing error and sets the event.
 * - ddr-hole (M38): Table 8-6 note (1), the first 2 GB of the 32 GB
 *   external SDRAM window at 0x8_0000_0000 are inaccessible; with 4 GB of
 *   DDR the upper 2 GB follow at 0x8_8000_0000.
 *
 * - a72-no-dru (TRM 8.1.2): TRM Table 3-3
 *   (Compute Cluster Connectivity Matrix) gives A72 CorePac 0 and 1 no
 *   connection to the Central DRU MMR, and 8.1.2.14.5 says the ARMs
 *   cannot program DRU TRs or use the DRU; DRU0's configuration is in the
 *   MSMC's internal window (Table 8-6), so the MSMC null slave (8.1.2.5)
 *   takes an A72 access there: the A72 sees an error (a synchronous
 *   external abort, ESR EC 25h DFSC 10h, Arm ARM D17), the write does not
 *   land, and SMIRSTAT and NULL_SLV_STAT0/1 record it (a reading: the
 *   model's HW-VERIFY(bus) at ti_j784s4_dru_gate_refuse()). A system
 *   initiator (qtest) reads DRU0, and the A72 reaches what Table 3-3
 *   gives it, Y: the MSMC L3 MMR and the AW-A DRU MMR (C71SS0's DRU at
 *   0x68A00000, Table 2-1 COMPUTE_CLUSTERHP0_AW4_DRU_DRU). The A72's
 *   accesses come from the cbass-indep EL3 stub (indep/cbass-indep-stub.h:
 *   one 32-bit access per GO, an abort reported with its ESR).
 *
 * - a72-no-clec (M90): the same for the CLEC (Table 3-3:
 *   A72 CorePac 0 and 1 N to the Central CLEC MMR; 8.1.2.14.5: "ARMs
 *   cannot access CLEC"): an A72 read or write of the CLEC, secure EL3 or
 *   non-secure EL1, aborts, changes nothing, and is the null slave's
 *   (SMIRSTAT, NULL_SLV_STAT0/1; the model's HW-VERIFY(bus) at
 *   ti_j784s4_realize_clec()); qtest reaches it.
 *
 * - sram-window (M94): 8.1.2.3.2, as the cache grows (CACHE_CTRL
 *   CACHE_SIZE, Table 8-3: way groups backed with data) the memory-mapped
 *   SRAM shrinks by the same amount from the top, leaving one contiguous
 *   window from the SRAM base; the space the cache holds answers an
 *   addressing error (the null slave, 8.1.2.5). With 8 MB of SRAM (Table
 *   8-6) in 8 way groups (Table 8-2), one way group per MB (the reading
 *   /a72-indep/msmc/cache-carveout also takes), CACHE_SIZE n leaves
 *   0x7000_0000 to 0x7000_0000 + (8 - n) MB; at 8 nothing is left.
 * - null-capture (M26): 8.1.2.5, the null slave captures of the command
 *   ADDR, BYTECNT, ROUTEID, PRIVID, OPCODE, MEMTYPE, EMU, SEC and PRIV
 *   (NULL_SLV_STAT0/1, workbook sheet 59: PRIV 53:52, SECURE 48, EMU 44,
 *   PRIVID 31:24, ROUTEID 23:12, BYTECNT 9:0). An A72 core's read past
 *   the SRAM carries the core's Priv ID (CC_COREPAC0_CORE0_CPU_PRIVID,
 *   workbook sheet 61, 0x45830000) and its world and level: S-EL3 and
 *   NS-EL1 are privileged, S-EL0 is not, NS-EL1 is non-secure; nothing
 *   here is a debugger's access (EMU 0). A DRU0 read with Route ID 160 in
 *   the carved-out cache space carries ROUTEID 160. TI gives no encoding
 *   of PRIV, OPCODE or MEMTYPE: a privileged access is checked for a PRIV
 *   other than a user one's, OPCODE and MEMTYPE are not checked.
 *
 * DRU0 (COMPUTE_CLUSTER0, 0x6D000000) stands in for the NAVSS0 initiator:
 * its "route-id" property set to 160, one direct TR reading 16 bytes, as
 * j784s4-cbass-isc-test does for the CBASS_AC_NONSAFE0 masters.
 *
 * Copyright (c) 2026 Vectorfield
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "indep/cbass-indep-stub.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

/* NAVSS0_PROXY_0 DST (appendix 20250628 sheet 008) */
#define NAVSS0_ROUTE    160

/* firewalls 5140 and 5141: region r's CONTROL */
#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define FW_CONTROL(id, r) (FW(id) + (r) * 0x20)
#define FW_ENABLE       0xau
#define FW_BACKGROUND   0x100u

/* NAVSS0_VIRTSS_DMSC_GLB (workbook NAVSS0_VIRTSS_CBASS_0) */
#define GLB             0x45b0b800ULL
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA2           0x34
#define DATA3           0x38
#define D2_READ         (1u << 12)

/* MSMC_CFGS0 (workbook sheet 59) and its SRAM (TRM Table 8-6) */
#define MSMC            0x6e000000ULL
#define SMIRSTAT        (MSMC + 0x5008)
#define NULL_SLV_STAT0  (MSMC + 0xa000)
#define NULL_SLV_STAT1  (MSMC + 0xa008)
#define STAT1_BYTECNT   0x3ffULL
#define STAT1_ROUTEID(v) (((v) >> 12) & 0xfff)
#define STAT1_PRIVID(v) (((v) >> 24) & 0xff)
#define STAT1_EMU       (1ULL << 44)
#define STAT1_SECURE    (1ULL << 48)
#define STAT1_PRIV(v)   (((v) >> 52) & 3)
#define NULL_SLV_CNT    (MSMC + 0xa018)
#define SMIRC           (MSMC + 0x5010)
#define CACHE_CTRL      (MSMC + 0x1000)
#define CACHE_SIZE_MASK 0xfULL
#define SZ_TRANSITION   (1ULL << 4)
#define MSMC_SRAM       0x70000000ULL
#define MSMC_SRAM_SIZE  0x00800000ULL
#define MB              0x00100000ULL

/* COMPUTE_CLUSTER0 CC_COREPAC0_CORE0_CPU_PRIVID (workbook sheet 61) */
#define CPU_PRIVID_A72_0 0x45830000ULL

/* DRU0 channel 0 (TRM 10.4; workbook sheet 063) */
#define DRU             0x6d000000ULL
#define DRU_CFG(c)      (DRU + 0x40000 + (c) * 0x100)
#define DRU_OES(c)      (DRU + 0x40020 + (c) * 0x100)
#define DRU_SCHED(c)    (DRU + 0x40060 + (c) * 0x100)
#define DRU_CTL(c)      (DRU + 0x60000 + (c) * 0x100)
#define DRU_CORE(c, k)  (DRU + 0xa0000 + (c) * 0x100 + (k) * 0x40)
#define DRU_EN          0x80000000u
#define DRU_TDOWN       0x40000000u
#define DRU_DST         0x80200000ULL

/* C71SS0's DRU (TRM Table 2-1 COMPUTE_CLUSTERHP0_AW4_DRU_DRU) */
#define AW4_DRU         0x68a00000ULL
/* the CLEC (Table 2-1 COMPUTE_CLUSTERHP0_CLEC; sheet 58: PID, MRR_j) */
#define CLEC            0x78000000ULL
#define CLEC_PID_RESET  0x60100100u
#define CLEC_GELRS      (CLEC + 0xc000)
#define CLEC_MRR(j)     (CLEC + 0x1000 + (j) * 0x10000ULL)
#define CLEC_MRR_RESET  0x81010000u

/* the DDR windows (TRM Table 8-6) */
#define DDR_HOLE        0x800000000ULL
#define DDR_HI          0x880000000ULL

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/*
 * DRU0 channel 0, direct TR (queue 3, no global event: CHOES0 FFFFh),
 * one type 8 TR moving 16 bytes from @src to DRU_DST (PDK
 * Udma_chConfigUtc / CSL_druChSubmitTr: words 1-15, then word 0).
 */
static void dru_read(QTestState *qts, uint64_t src)
{
    uint32_t tr[16] = { 0 };
    const uint64_t dst = DRU_DST;

    tr[0] = 8;                          /* TYPE 8, completion event */
    tr[1] = 16 | 1u << 16;              /* ICNT0 16, ICNT1 1 */
    tr[2] = (uint32_t)src;
    tr[3] = src >> 32;
    tr[4] = 16;                         /* DIM1 */
    tr[5] = 1 | 1u << 16;               /* ICNT2, ICNT3 */
    tr[6] = 16;                         /* DIM2 */
    tr[7] = 16;                         /* DIM3 */
    tr[9] = 16;                         /* DDIM1 */
    tr[10] = (uint32_t)dst;
    tr[11] = dst >> 32;
    tr[12] = 16;                        /* DDIM2 */
    tr[13] = 16;                        /* DDIM3 */
    tr[14] = 16 | 1u << 16;             /* DICNT0 16, DICNT1 1 */
    tr[15] = 1 | 1u << 16;              /* DICNT2, DICNT3 */

    /* the last TR's channel torn down (its FIFO is empty: at once) */
    if (qtest_readl(qts, DRU_CTL(0)) & DRU_EN) {
        qtest_writel(qts, DRU_CTL(0), DRU_EN | DRU_TDOWN);
    }
    qtest_writel(qts, DRU_CTL(0), 0);
    qtest_writeq(qts, DRU_CFG(0), 0);
    qtest_writeq(qts, DRU_OES(0), 0xffff);
    qtest_writeq(qts, DRU_SCHED(0), 3);
    qtest_writel(qts, DRU_CTL(0), DRU_EN);
    for (int i = 1; i < 16; i++) {
        qtest_writel(qts, DRU_CORE(0, 2) + 4 * i, tr[i]);
    }
    qtest_writel(qts, DRU_CORE(0, 2), tr[0]);
}

static QTestState *navss_start(void)
{
    return qtest_initf(MACHINE_ARGS " -global ti-k3-dru.route-id=%u",
                       NAVSS0_ROUTE);
}

/* The firewall's log of a refused read at @addr: no region hit */
static void check_fw_log(QTestState *qts, uint64_t addr)
{
    uint32_t h0 = qtest_readl(qts, GLB + HEADER0);
    uint32_t d2 = qtest_readl(qts, GLB + DATA2);
    unsigned src_id = (h0 >> 8) & 0xffff;

    g_assert_cmphex(h0 >> 24, ==, 1);                   /* firewall */
    g_assert_true(src_id == 5140 || src_id == 5141);
    g_assert_cmphex(qtest_readl(qts, GLB + HEADER1), ==, 2u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB + DATA0), ==, (uint32_t)addr);
    g_assert_cmphex((d2 >> 16) & 0xfff, ==, NAVSS0_ROUTE);
    g_assert_true(d2 & D2_READ);
    qtest_readl(qts, GLB + DATA3);                      /* clears pend */
}

static void check_null_slave_clear(QTestState *qts)
{
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 0);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, 0);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 0);
}

/* the A72 stub (indep/cbass-indep-stub.h), loaded at FWS_BASE */
static char *stub_path;

static QTestState *a72_start(void)
{
    QTestState *qts;
    gint64 end;

    qts = qtest_initf(MACHINE_ARGS " -accel tcg -device loader,file=%s,"
                      "addr=0x%" PRIx64 ",cpu-num=0", stub_path,
                      (uint64_t)FWS_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, FWS_MBOX + FWS_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

typedef struct {
    bool done;          /* completed */
    bool fault;         /* an abort was taken */
    uint32_t val;       /* a read's value */
    uint32_t esr;
} A72Access;

/* the stub's modes (indep/gen-cbass-indep-stub.py) */
enum { M_S_EL3, M_S_EL1, M_S_EL0, M_NS_EL1, M_NS_EL0 };

/*
 * One 32-bit access by A72 core 0 in @mode; S-EL3 may be repeated in one
 * QEMU run, the other modes stop the stub after their access.
 */
static A72Access a72_access_mode(QTestState *qts, int mode, bool write,
                                 uint64_t addr, uint32_t value)
{
    A72Access r = { 0 };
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
    g_assert(st);
    if (mode == M_S_EL3) {
        /* the stub clears GO before it waits for the next one */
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
    r.val = qtest_readl(qts, FWS_MBOX + FWS_RDVAL);
    r.esr = qtest_readl(qts, FWS_MBOX + FWS_ESR);
    return r;
}

/* One 32-bit access by A72 core 0 at S-EL3 (the stub's mode 0) */
static A72Access a72_access(QTestState *qts, bool write, uint64_t addr,
                            uint32_t value)
{
    return a72_access_mode(qts, M_S_EL3, write, addr, value);
}

/* no A72 path to DRU0's configuration (Table 3-3, 8.1.2.14.5) */
static void test_a72_no_dru(void)
{
    QTestState *qts = a72_start();
    uint32_t pid = qtest_readl(qts, DRU);
    uint64_t cfg = qtest_readq(qts, DRU_CFG(0));
    uint64_t stat1;
    A72Access a;

    /* a system initiator reaches DRU0 (DRU_PID, workbook sheet 063) */
    g_assert_cmphex(pid, !=, 0);
    check_null_slave_clear(qts);

    /* the A72's read: the null slave answers with an error */
    a = a72_access(qts, false, DRU, 0);
    g_assert_true(a.fault);
    g_assert_cmphex(a.esr >> 26, ==, 0x25);         /* data abort, same EL */
    g_assert_cmphex(a.esr & 0x3f, ==, 0x10);        /* synchronous external */
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, DRU);
    stat1 = qtest_readq(qts, NULL_SLV_STAT1);
    g_assert_cmphex(stat1 & STAT1_BYTECNT, ==, 4);
    g_assert_true(stat1 & STAT1_SECURE);            /* S-EL3 */
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 1);

    /* its write to channel 0's CHNRT CFG does not land either */
    a = a72_access(qts, true, DRU_CFG(0), 0x80000);
    g_assert_true(a.fault);
    g_assert_cmphex(qtest_readq(qts, DRU_CFG(0)), ==, cfg);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 2);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, DRU); /* one held */
    g_assert_cmphex(qtest_readl(qts, DRU), ==, pid);

    /* Table 3-3 Y: the MSMC L3 MMR and the AW-A DRU MMR */
    a = a72_access(qts, false, SMIRSTAT, 0);
    g_assert_true(a.done);
    g_assert_cmphex(a.val, ==, 1);
    a = a72_access(qts, false, AW4_DRU, 0);
    g_assert_true(a.done);
    g_assert_cmphex(a.val, ==, qtest_readl(qts, AW4_DRU));
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 2);
    qtest_quit(qts);
}

/*
 * no A72 path to the CLEC (TRM Table 3-3: A72 CorePac 0 and 1 N to
 * the Central CLEC MMR; 8.1.2.14.5: "ARMs cannot access CLEC"). As for
 * DRU0, the A72's access is the MSMC null slave's: an abort, nothing
 * reaches the CLEC, SMIRSTAT and the NULL_SLV capture are set. Secure
 * EL3 (which the CLEC's own MRR.S check would let through) and
 * non-secure EL1 alike.
 */
static void test_a72_no_clec(void)
{
    QTestState *qts = a72_start();
    uint64_t stat1;
    A72Access a;

    /* a system initiator reaches the CLEC (its PID, sheet 58) */
    g_assert_cmphex(qtest_readl(qts, CLEC), ==, CLEC_PID_RESET);
    check_null_slave_clear(qts);

    /* the A72's read of the PID: the null slave answers with an error */
    a = a72_access(qts, false, CLEC, 0);
    g_assert_true(a.fault);
    g_assert_cmphex(a.esr >> 26, ==, 0x25);         /* data abort, same EL */
    g_assert_cmphex(a.esr & 0x3f, ==, 0x10);        /* synchronous external */
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, CLEC);
    stat1 = qtest_readq(qts, NULL_SLV_STAT1);
    g_assert_cmphex(stat1 & STAT1_BYTECNT, ==, 4);
    g_assert_true(stat1 & STAT1_SECURE);            /* S-EL3 */
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 1);

    /* its secure write of MRR_1 (S 1 at reset) does not land */
    a = a72_access(qts, true, CLEC_MRR(1), 0x40000000u);
    g_assert_true(a.fault);
    g_assert_cmphex(qtest_readl(qts, CLEC_MRR(1)), ==, CLEC_MRR_RESET);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 2);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, CLEC); /* held */

    /* non-secure EL1: GELRS (no event's register) is refused all the same */
    qtest_writel(qts, CLEC_GELRS, 1);
    a = a72_access_mode(qts, M_NS_EL1, true, CLEC_GELRS, 0);
    g_assert_true(a.fault);
    g_assert_cmphex(qtest_readl(qts, CLEC_GELRS), ==, 1);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_CNT), ==, 3);
    qtest_quit(qts);
}

/* CACHE_CTRL CACHE_SIZE @n, then the transition polled to its end */
static void set_cache_size(QTestState *qts, uint64_t n)
{
    uint64_t v = qtest_readq(qts, CACHE_CTRL) & ~CACHE_SIZE_MASK;
    gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

    qtest_writeq(qts, CACHE_CTRL, v | n);
    while (qtest_readq(qts, CACHE_CTRL) & SZ_TRANSITION) {
        g_assert(g_get_monotonic_time() < end);
        qtest_clock_step(qts, 1000);    /* the window is virtual time */
    }
    g_assert_cmphex(qtest_readq(qts, CACHE_CTRL) & CACHE_SIZE_MASK, ==, n);
}

/* SMIRC: the null slave event cleared, its capture re-armed */
static void null_slave_clear(QTestState *qts)
{
    qtest_writeq(qts, SMIRC, 1);
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 0);
}

/* what the cache leaves is one window from the SRAM base */
static void test_sram_window(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint64_t sizes[] = { 0, 1, 3, 7, 8 };

    for (int i = 0; i < ARRAY_SIZE(sizes); i++) {
        uint64_t n = sizes[i];
        uint64_t end = MSMC_SRAM + MSMC_SRAM_SIZE - n * MB;
        uint32_t tag = 0x5a000000u | (uint32_t)n << 8;

        /* 8.1.1.1: from one non-zero size to another through 0 */
        set_cache_size(qts, 0);
        set_cache_size(qts, n);
        null_slave_clear(qts);
        if (end > MSMC_SRAM) {
            /* memory from the base up to the cache: first, middle, last */
            const uint64_t a[] = {
                MSMC_SRAM, MSMC_SRAM + (end - MSMC_SRAM) / 2, end - 4,
            };

            for (int k = 0; k < ARRAY_SIZE(a); k++) {
                qtest_writel(qts, a[k], tag | k);
            }
            for (int k = 0; k < ARRAY_SIZE(a); k++) {
                g_assert_cmphex(qtest_readl(qts, a[k]), ==, tag | k);
            }
            g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 0);
        }
        if (n) {
            /* the cache's first word: an addressing error */
            qtest_readl(qts, end);
            g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 1);
            g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, end);
        }
    }
    set_cache_size(qts, 0);
    qtest_quit(qts);
}

/*
 * the A72's read past the SRAM in @mode; the capture's PRIVID,
 * SECURE, PRIV and EMU. @privid: written to the core's CPU_PRIVID first
 * (0: left as system firmware set it).
 */
static void check_a72_capture(int mode, uint8_t privid, bool secure,
                              bool priv)
{
    QTestState *qts = a72_start();
    const uint64_t bad = MSMC_SRAM + MSMC_SRAM_SIZE + 0x1000;
    uint64_t stat1;
    A72Access a;

    if (privid) {
        qtest_writel(qts, CPU_PRIVID_A72_0, privid);
    }
    privid = qtest_readl(qts, CPU_PRIVID_A72_0) & 0xff;
    check_null_slave_clear(qts);
    a = a72_access_mode(qts, mode, false, bad, 0);
    g_assert_true(a.fault);
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, bad);
    stat1 = qtest_readq(qts, NULL_SLV_STAT1);
    g_assert_cmphex(stat1 & STAT1_BYTECNT, ==, 4);
    g_assert_cmphex(STAT1_PRIVID(stat1), ==, privid);
    g_assert_cmphex(!!(stat1 & STAT1_SECURE), ==, secure);
    g_assert_cmphex(!!STAT1_PRIV(stat1), ==, priv);
    g_assert_cmphex(stat1 & STAT1_EMU, ==, 0);
    qtest_quit(qts);
}

/* the null slave's capture of the command's originator */
static void test_null_capture(void)
{
    QTestState *qts;
    uint64_t stat1;

    check_a72_capture(M_S_EL3, 0x2d, true, true);
    check_a72_capture(M_NS_EL1, 0, false, true);
    check_a72_capture(M_S_EL0, 0, true, false);

    /* a NAVSS0 initiator (Route ID 160) reading the cache's space */
    qts = navss_start();
    set_cache_size(qts, 1);
    check_null_slave_clear(qts);
    dru_read(qts, MSMC_SRAM + MSMC_SRAM_SIZE - MB + 0x100);
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==,
                    MSMC_SRAM + MSMC_SRAM_SIZE - MB + 0x100);
    stat1 = qtest_readq(qts, NULL_SLV_STAT1);
    g_assert_cmphex(STAT1_ROUTEID(stat1), ==, NAVSS0_ROUTE);
    g_assert_cmphex(stat1 & STAT1_EMU, ==, 0);
    qtest_quit(qts);
}

/* a firewall failure in front of the MSMC SRAM */
static void test_fw_fail(void)
{
    QTestState *qts = navss_start();
    const uint64_t a = MSMC_SRAM + 0x1000;
    const int fw[] = { 5140, 5141 };
    uint64_t blocked;

    qtest_writel(qts, a, 0x5a5a5a5a);
    /* the boot configuration: region 0 (background) open to everyone */
    dru_read(qts, a);
    g_assert_cmphex(qtest_readl(qts, DRU_DST), ==, 0x5a5a5a5a);
    check_null_slave_clear(qts);

    /* region 0 of both firewalls disabled: no region holds the SRAM */
    for (int i = 0; i < ARRAY_SIZE(fw); i++) {
        g_assert_cmphex(qtest_readl(qts, FW_CONTROL(fw[i], 0)), ==,
                        FW_BACKGROUND | FW_ENABLE);
        qtest_writel(qts, FW_CONTROL(fw[i], 0), FW_BACKGROUND);
    }
    qtest_writel(qts, DRU_DST, 0);
    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    dru_read(qts, a);
    g_assert_cmphex(qtest_readl(qts, DRU_DST), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    check_fw_log(qts, a);
    /* the MSMC's null slave saw nothing */
    check_null_slave_clear(qts);
    qtest_quit(qts);
}

/* protection error over addressing error */
static void test_prot_over_addr(void)
{
    QTestState *qts = navss_start();
    const uint64_t bad = MSMC_SRAM + MSMC_SRAM_SIZE + 0x1000;
    uint64_t blocked;

    blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    dru_read(qts, bad);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), >,
                     blocked);
    check_fw_log(qts, bad);
    check_null_slave_clear(qts);

    /* no firewall on the test's own path: the null slave takes it */
    qtest_readl(qts, bad);
    g_assert_cmphex(qtest_readq(qts, SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, NULL_SLV_STAT0), ==, bad);
    qtest_quit(qts);
}

/* 0x8_0000_0000-0x8_7FFF_FFFF holds nothing */
static void test_ddr_hole(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS " -m 4G");

    qtest_writeq(qts, DDR_HI, 0x1234567887654321ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_HI), ==, 0x1234567887654321ULL);
    qtest_writeq(qts, DDR_HOLE, 0x1111111111111111ULL);
    qtest_writeq(qts, DDR_HI - 8, 0x2222222222222222ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_HOLE), ==, 0);
    g_assert_cmphex(qtest_readq(qts, DDR_HI - 8), ==, 0);
    /* nor did the writes reach the DDR behind the low or high window */
    g_assert_cmphex(qtest_readq(qts, 0x80000000ULL), !=,
                    0x1111111111111111ULL);
    g_assert_cmphex(qtest_readq(qts, DDR_HI), ==, 0x1234567887654321ULL);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("msmc-doc-behav-stub-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, fws_code, sizeof(fws_code)) == sizeof(fws_code));
    close(fd);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/fw-fail", test_fw_fail);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/prot-over-addr",
                   test_prot_over_addr);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/ddr-hole", test_ddr_hole);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/a72-no-dru", test_a72_no_dru);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/a72-no-clec",
                   test_a72_no_clec);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/sram-window",
                   test_sram_window);
    qtest_add_func("/j784s4-msmc-tog-doc-behav/null-capture",
                   test_null_capture);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
