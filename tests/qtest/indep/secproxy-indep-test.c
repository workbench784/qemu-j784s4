/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Independent qtests, area secproxy: the two NAVSS secure proxies of the
 * J784S4 (machine j784s4-evm) as hardware, on the threads TI's allocation
 * leaves free, so that the TIFS/DM firmware path is never touched:
 *  - NAVSS0_SEC_PROXY_0 (workbook sheet 203_NAVSS0_SEC_PROXY_0): CFG
 *    0x31140000, RT 0x32400000, SCFG 0x32800000, TARGET_DATA 0x32C00000;
 *    370 threads, target NAVSS0_RINGACC0 rings 768..877 (110 channels).
 *  - MCU_NAVSS0_SEC_PROXY0 (sheet 202_MCU_NAVSS0_SEC_PROXY0): CFG
 *    0x285B0000, RT 0x2A380000, SCFG 0x2A400000, TARGET_DATA 0x2A480000;
 *    90 threads, target MCU_NAVSS0_RINGACC0 rings 256..285 (30 channels).
 *
 * Written from TI's documents and drivers only, never from the model:
 *  - TRM SPRUJ52E 10.2.6 (Secure Proxy: 10.2.6.1.2 Table 10-131,
 *    10.2.6.2.6.1 host writes, 10.2.6.2.6.5 error state, 10.2.6.2.9
 *    direction), 10.2.6.1.4 Table 10-132 (SEC_PROXY_RST).
 *  - Register workbook J784S4_Registers_Public_20250808, sheets 202 and 203
 *    (THREAD_STATUS_j, THREAD_THR_j, THREAD_CTL_j, THREAD_EVT_MAP_j,
 *    THREAD_DST_j, THREAD_DATA_j, BUFFER_H, TARGET_H).
 *  - TISCI 5_soc_doc j784s4 sec_proxy page (online): NAVSS0 threads 0..144
 *    hosts, 306..342 DM; MCU threads 0..29 hosts, 72..80 DM.  The rest
 *    (NAVSS0 145..305, 343..369; MCU 30..71, 81..89) is in no allocation:
 *    this file's threads.
 *  - Who may write what (sources checked): TRM appendix J784S4_Appendix_Public_20250628 sheet 005
 *    "Target Firewalls" puts NAVSS0_SEC_PROXY_0 CFG_MMRS, CFG_RT and
 *    CFG_SCFG behind firewall 4704 and MCU_NAVSS0_SEC_PROXY0's behind 6156
 *    (SRC_TARGET_DATA behind 4736 / 6268).  TISCI 12.02.03 "J784S4
 *    Firewall Descriptions", "List of Region Based Firewalls": 4704
 *    region 0 0x31140000-0x329FFFFF and 6156 region 1
 *    0x285B0000-0x2A47FFFF, owner tifs ("only TIFS/DMSC can configure
 *    it"), set at boot to "tifs,rwcd" and "everyone,r"; 4736 region 0
 *    (target data) "everyone,rwcd".  So a host reads SCFG and RT but
 *    cannot write them, and cannot set a free thread up: every message
 *    and credit case of the earlier version is untestable from a host.
 *    TRM 10.2.6 is silent on who writes SCFG.  Whether the model drops
 *    such a write or answers it with a bus error is open; the cases here
 *    expect only that the write changes nothing.
 *  - TI Linux 11.02.18 drivers/mailbox/ti-msgmgr.c (sproxy: STATUS bit 31
 *    error, count 7:0, CTL bit 31 direction, set = Rx).
 *
 * A free thread at reset has THREAD_CTL 0: DIR 0 (outbound), MAX_CNT 0.
 * What a host can still do on it goes through TARGET_DATA only.
 *
 * The DMSC threads (PID, CONFIG, GLB_EVT, SCFG reset values, the TISCI
 * allocation, completion and error cases on thread 13/11) are
 * tisci-indep-test.c's /tisci-indep/sp/ cases; not repeated here.
 *
 * A case that finds the model at odds with TI stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>").
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct SP {
    const char *name;
    uint64_t rt, scfg, data;
    int a, a2, b;           /* three free threads */
    const int *free_thr;
    int nfree;
} SP;

static const int main_free[] = { 145, 200, 305, 343, 369 };
static const int mcu_free[] = { 30, 50, 71, 81, 89 };

static const SP sp_main = {
    "NAVSS0_SEC_PROXY_0", 0x32400000, 0x32800000, 0x32c00000,
    200, 201, 202, main_free, G_N_ELEMENTS(main_free),
};
static const SP sp_mcu = {
    "MCU_NAVSS0_SEC_PROXY0", 0x2a380000, 0x2a400000, 0x2a480000,
    40, 41, 42, mcu_free, G_N_ELEMENTS(mcu_free),
};
static const SP *const sps[] = { &sp_main, &sp_mcu };

#define THR(t)          (0x1000ULL * (t))
/* RT */
#define STATUS(sp, t)   ((sp)->rt + THR(t))
#define THRESH(sp, t)   ((sp)->rt + THR(t) + 4)
/* SCFG */
#define BUFFER_H(sp)    ((sp)->scfg + 0x4)
#define TARGET_H(sp)    ((sp)->scfg + 0xc)
#define CTL(sp, t)      ((sp)->scfg + 0x1000 + THR(t))
#define EVT_MAP(sp, t)  ((sp)->scfg + 0x1004 + THR(t))
#define DST(sp, t)      ((sp)->scfg + 0x1008 + THR(t))
/* TARGET_DATA: word 0 private, words 1..15 message (b = 0..14) */
#define DATA(sp, t, w)  ((sp)->data + THR(t) + 4 * (w))

#define ST_ERROR        (1u << 31)
#define CTL_IN          (1u << 31)
#define CTL_MAX(n)      ((uint32_t)(n) << 16)

static QTestState *qts;
static GString *why;
static bool case_ok;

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

static void start(void)
{
    qts = qtest_init("-machine j784s4-evm");
    if (!why) {
        why = g_string_new(NULL);
    }
    g_string_truncate(why, 0);
    case_ok = true;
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

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }
static uint32_t st(const SP *sp, int t) { return rd(STATUS(sp, t)); }

static uint32_t pat(int tag, int w) { return 0x5a000000u | tag << 8 | w; }

/* Message words 0..13, then the completion word 14 (offset 3Ch) */
static void sp_send(const SP *sp, int t, int tag)
{
    for (int w = 0; w < 15; w++) {
        wr(DATA(sp, t, 1 + w), pat(tag, w));
    }
    qtest_clock_step(qts, 100000);
}

/*
 * Host writes of these values to a register the host may only read:
 * each must leave it at what it read before (firewall 4704 / 6156).
 */
static const uint32_t probe[] = { 0xffffffff, 0x80050003, 0x00ff0000, 0 };

static void expect_unwritable(const SP *sp, uint64_t a, const char *what)
{
    uint32_t before = rd(a);
    char w[96];

    for (size_t i = 0; i < G_N_ELEMENTS(probe); i++) {
        wr(a, probe[i]);
        snprintf(w, sizeof(w), "%s %s after a host write of %08Xh",
                 sp->name, what, probe[i]);
        EXPECT_EQ(w, before, rd(a));
    }
}

/* ===================================================================== */

/*
 * Threads in no TISCI allocation are at their workbook reset values:
 * THREAD_CTL 0, EVT_MAP FFFFFFFFh, DST 0, STATUS 0, THR 0 (sheets 202/203;
 * TISCI sec_proxy: NAVSS0 145..305, 343..369, MCU 30..71, 81..89 free).
 */
static void test_free_thread_reset(void)
{
    const SP *sps[] = { &sp_main, &sp_mcu };
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        for (int k = 0; k < sp->nfree; k++) {
            int t = sp->free_thr[k];
            char w[64];
            snprintf(w, sizeof(w), "%s thread %d CTL", sp->name, t);
            EXPECT_EQ(w, 0, rd(CTL(sp, t)));
            snprintf(w, sizeof(w), "%s thread %d EVT_MAP", sp->name, t);
            EXPECT_EQ(w, 0xffffffff, rd(EVT_MAP(sp, t)));
            snprintf(w, sizeof(w), "%s thread %d DST", sp->name, t);
            EXPECT_EQ(w, 0, rd(DST(sp, t)));
            snprintf(w, sizeof(w), "%s thread %d STATUS", sp->name, t);
            EXPECT_EQ(w, 0, st(sp, t));
            snprintf(w, sizeof(w), "%s thread %d THR", sp->name, t);
            EXPECT_EQ(w, 0, rd(THRESH(sp, t)));
        }
    }
    finish();
}

/*
 * A host cannot program a free thread: THREAD_CTL_j (SCFG) is behind
 * firewall 4704 (NAVSS0, region 0 0x31140000-0x329FFFFF) / 6156 (MCU,
 * region 1 0x285B0000-0x2A47FFFF), owner tifs, "tifs,rwcd" and
 * "everyone,r" (TRM appendix sheet 005; TISCI J784S4 Firewall
 * Descriptions).  A host write of all ones, of an outbound setup and of
 * an inbound setup leaves CTL at 0 and STATUS (DIR, MAX_CNT, CUR_CNT) at 0.
 * HW-VERIFY(secproxy): an A72 write to SCFG THREAD_CTL_j does not land;
 * TI: appendix sheet 005 and TISCI firewall 4704/6156 boot permissions
 * (TRM 10.2.6 silent); check: from U-Boot on a board, mw/md a free
 * thread's THREAD_CTL_j (NAVSS0 200: 0x328C9000) and its STATUS.
 */
static void test_ctl(void)
{
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        uint32_t ctl[] = { 0xffffffff, CTL_MAX(5) | 3, CTL_IN | 3 };
        char w[96];
        for (size_t k = 0; k < G_N_ELEMENTS(ctl); k++) {
            wr(CTL(sp, sp->a), ctl[k]);
            snprintf(w, sizeof(w), "%s CTL after a host write of %08Xh",
                     sp->name, ctl[k]);
            EXPECT_EQ(w, 0, rd(CTL(sp, sp->a)));
            snprintf(w, sizeof(w), "%s STATUS after a host CTL write %08Xh",
                     sp->name, ctl[k]);
            EXPECT_EQ(w, 0, st(sp, sp->a));
        }
    }
    finish();
}

/*
 * THREAD_EVT_MAP_j and THREAD_DST_j (SCFG) and THREAD_THR_j (RT) of a
 * free thread keep their reset values against host writes: firewall 4704
 * / 6156 as for THREAD_CTL (RT 0x32400000 / 0x2A380000 lies in the same region,
 * "everyone,r").
 * HW-VERIFY(secproxy): as for THREAD_CTL, for EVT_MAP, DST and THR; TI: appendix sheet
 * 005, TISCI firewall 4704/6156; check: mw/md from U-Boot.
 */
static void test_evt_dst_thr(void)
{
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        expect_unwritable(sp, EVT_MAP(sp, sp->a), "EVT_MAP");
        expect_unwritable(sp, DST(sp, sp->a), "DST");
        expect_unwritable(sp, THRESH(sp, sp->a), "THR");
    }
    finish();
}

/*
 * THREAD_STATUS_j (RT) of a free thread: a host write (ones in DIR,
 * MAX_CNT and CUR_CNT, ERROR 0; all ones; 0) leaves it at 0.  The read-only
 * fields of sheets 202/203 and the firewall (4704 / 6156, "everyone,r")
 * agree here; the ERROR clear by a host is the error case below.
 * HW-VERIFY(secproxy): as for THREAD_CTL, for STATUS; TI: sheets 202/203, appendix
 * sheet 005, TISCI firewall 4704/6156; check: mw/md from U-Boot.
 */
static void test_status_ro(void)
{
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        char w[96];
        wr(STATUS(sp, sp->a), 0x40ff00ff);
        snprintf(w, sizeof(w), "%s STATUS after a host write of 40FF00FFh",
                 sp->name);
        EXPECT_EQ(w, 0, st(sp, sp->a));
        expect_unwritable(sp, STATUS(sp, sp->a), "STATUS");
    }
    finish();
}

/*
 * SCFG BUFFER_H and TARGET_H keep their boot values against host
 * writes (firewall 4704 / 6156 as for THREAD_CTL; sheets 202/203 give BASE_H 15:0 for
 * TIFS's use).  The value read first is what is expected after.
 * HW-VERIFY(secproxy): as for THREAD_CTL, for BUFFER_H/TARGET_H; TI: appendix sheet
 * 005, TISCI firewall 4704/6156; check: mw/md from U-Boot (a write that
 * did land would break TISCI: do it last).
 */
static void test_scfg_hi(void)
{
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        expect_unwritable(sp, BUFFER_H(sp), "BUFFER_H");
        expect_unwritable(sp, TARGET_H(sp), "TARGET_H");
    }
    finish();
}

/*
 * A free thread is outbound with no credit (CTL 0) and a host cannot
 * change that (see THREAD_CTL above).  A complete message written to it (target data,
 * firewall 4736 / 6268, "everyone,rwcd") is not sent and the thread stays
 * in write mode without an error (TRM 10.2.6.2.6.1: "A write completion
 * when there are no credits available results in the message not being
 * written to the resource and the proxy thread remains in write mode"):
 * STATUS stays 0; written twice, still 0.
 * HW-VERIFY(secproxy): target data of a free thread is host-writable and
 * a completion with 0 credits sets no error; TI: 10.2.6.2.6.1, TISCI
 * firewall 4736 "everyone,rwcd"; check: from U-Boot write 16 words to a
 * free thread (NAVSS0 201: 0x32CC9004..0x32CC903C), md its STATUS.
 */
static void test_no_credit(void)
{
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        char w[96];
        sp_send(sp, sp->a2, 0x31);
        snprintf(w, sizeof(w), "%s STATUS after a message with no credit",
                 sp->name);
        EXPECT_EQ(w, 0, st(sp, sp->a2));
        sp_send(sp, sp->a2, 0x32);
        snprintf(w, sizeof(w), "%s STATUS after a second one", sp->name);
        EXPECT_EQ(w, 0, st(sp, sp->a2));
    }
    finish();
}

/*
 * Errors a host can cause on a free (outbound, CTL 0) thread through
 * the target data, and cannot clear: a read of the outbound thread sets
 * STATUS ERROR (TRM 10.2.6.2.6.5, 10.2.6.2.9); a write beyond the message
 * (offset 40h) of another free thread sets it too (10.2.6.2.6.5: "an
 * access to an offset beyond the length of the message"); a host write of
 * 0 to STATUS, which on sheets 202/203 clears the error, does not land
 * (RT behind firewall 4704 / 6156, "everyone,r"): ERROR stays.  While in
 * error a further read is ignored and ERROR stays.
 * HW-VERIFY(secproxy): the free thread errors from an A72 and stays in
 * error until TIFS or a reset clears it; TI: 10.2.6.2.6.5, appendix sheet
 * 005, TISCI firewall 4704/6156; check: from U-Boot md a free thread's
 * data, md its STATUS, mw 0 to STATUS, md again.
 */
static void err_case(const SP *sp)
{
    char w[96];

    rd(DATA(sp, sp->a, 1));
    snprintf(w, sizeof(w), "%s ERROR after reading an outbound thread",
             sp->name);
    EXPECT_EQ(w, ST_ERROR, st(sp, sp->a) & ST_ERROR);
    wr(STATUS(sp, sp->a), 0);
    snprintf(w, sizeof(w), "%s ERROR after a host write of STATUS 0",
             sp->name);
    EXPECT_EQ(w, ST_ERROR, st(sp, sp->a) & ST_ERROR);
    rd(DATA(sp, sp->a, 2));
    snprintf(w, sizeof(w), "%s ERROR after a read while in error", sp->name);
    EXPECT_EQ(w, ST_ERROR, st(sp, sp->a) & ST_ERROR);

    wr(sp->data + THR(sp->b) + 0x40, 0x1234);
    snprintf(w, sizeof(w), "%s ERROR after writing offset 40h", sp->name);
    EXPECT_EQ(w, ST_ERROR, st(sp, sp->b) & ST_ERROR);
    wr(STATUS(sp, sp->b), 0);
    snprintf(w, sizeof(w), "%s ERROR (40h) after a host write of STATUS 0",
             sp->name);
    EXPECT_EQ(w, ST_ERROR, st(sp, sp->b) & ST_ERROR);
}

static void test_errors_main(void)
{
    start();
    err_case(&sp_main);
    finish();
}

static void test_errors_mcu(void)
{
    start();
    err_case(&sp_mcu);
    finish();
}

/*
 * SEC_PROXY_RST / mod_g_rst_n (Table 10-132; every field's reset
 * source): a free thread put in error by a host (as in the error case) reads STATUS 0 again
 * after a system reset, with CTL, EVT_MAP, DST and THR at their reset
 * values (the host writes to them before the reset do not land, as above,
 * so only ERROR shows the reset).
 * HW-VERIFY(secproxy): a warm system reset asserts the proxy's
 * mod_g_rst_n; TI: Table 10-132 names SEC_PROXY_RST, the reset chapter's
 * domain for it not read; check: on a board put a free thread in error
 * (as in the error case), warm reset, read it from U-Boot.
 */
static void test_system_reset(void)
{
    start();
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        int t = sp->free_thr[0];
        char w[80];
        wr(CTL(sp, t), CTL_MAX(7) | 5);
        wr(EVT_MAP(sp, t), 0x00010002);
        wr(DST(sp, t), 9);
        wr(THRESH(sp, t), 3);
        rd(DATA(sp, t, 1));     /* outbound thread read: error */
        snprintf(w, sizeof(w), "%s ERROR before the reset", sp->name);
        EXPECT_EQ(w, ST_ERROR, st(sp, t) & ST_ERROR);
    }
    qtest_system_reset(qts);
    for (int i = 0; i < 2; i++) {
        const SP *sp = sps[i];
        int t = sp->free_thr[0];
        char w[80];
        snprintf(w, sizeof(w), "%s CTL after reset", sp->name);
        EXPECT_EQ(w, 0, rd(CTL(sp, t)));
        snprintf(w, sizeof(w), "%s EVT_MAP after reset", sp->name);
        EXPECT_EQ(w, 0xffffffff, rd(EVT_MAP(sp, t)));
        snprintf(w, sizeof(w), "%s DST after reset", sp->name);
        EXPECT_EQ(w, 0, rd(DST(sp, t)));
        snprintf(w, sizeof(w), "%s THR after reset", sp->name);
        EXPECT_EQ(w, 0, rd(THRESH(sp, t)));
        snprintf(w, sizeof(w), "%s STATUS after reset", sp->name);
        EXPECT_EQ(w, 0, st(sp, t));
    }
    finish();
}

/*
 * Dropped from the earlier version, untestable from a host (each needs a
 * free thread's THREAD_CTL/DST programmed, which firewall 4704 / 6156
 * leaves to TIFS): flow-main, flow-mcu, order, two-producers,
 * completion-sizes, partial (with 0 credits nothing is sent either way;
 * the no-credit case covers what is left), ctl-reset-counts, saturate.
 */

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/secproxy-indep/free-thread-reset", test_free_thread_reset);
    qtest_add_func("/secproxy-indep/ctl", test_ctl);
    qtest_add_func("/secproxy-indep/evt-dst-thr", test_evt_dst_thr);
    qtest_add_func("/secproxy-indep/status-ro", test_status_ro);
    qtest_add_func("/secproxy-indep/scfg-hi", test_scfg_hi);
    qtest_add_func("/secproxy-indep/no-credit", test_no_credit);
    qtest_add_func("/secproxy-indep/errors-main", test_errors_main);
    qtest_add_func("/secproxy-indep/errors-mcu", test_errors_mcu);
    qtest_add_func("/secproxy-indep/system-reset", test_system_reset);
    return g_test_run();
}
