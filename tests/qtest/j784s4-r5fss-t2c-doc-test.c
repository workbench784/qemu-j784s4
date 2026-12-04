/*
 * QTest: J784S4 R5FSS behaviours of TRM SPRUJ52E 6.3.2.2, 6.3.2.7,
 * 6.3.2.8 and 6.3.2.12 that no other case shows
 * (TRM 6.3.2), written from TI's text.
 *
 * MCU R5FSS0 core 0 runs a few words of code from tiboot3 (MCU MSRAM
 * 0x41c00000, as in j784s4-r5spl-test) under TCG; the qtest drives the
 * rest from the SoC side.
 *
 * - tcm-shared (6.3.2.2.2): data an external master writes into a
 *   TCM through the TCM slave port is seen by the R5F's next load from
 *   its own view, and the R5F's store is seen from outside, no cache
 *   maintenance on either side (ATCM at 0 in the core's view, at
 *   0x41000000 in the SoC's).
 * - rat-sizes (T13-T15, 6.3.2.7.2/6.3.2.7.3): a 1-byte region translates
 *   that byte only; a 2 GB region (SIZE 31) translates every address in
 *   it into the 48-bit space (0x80000000 -> 0x8_8000_0000, DDR above the
 *   low 2 GB); a word store that starts outside a 2-byte region and ends
 *   inside it is a boundary crossing: logged (DATA0 = its address,
 *   pending set) and annulled (TRM 8.4.1.1): the store does not land.
 * - ecc-event-map (T7-T12, 6.3.2.8 Table 6-24, 6.3.2.12 Tables 6-25 and
 *   6-26): an error injected through core 0's ECC aggregator (RAM ID in
 *   ECC_VECTOR) counts in the event bus counter of its RAM's class in
 *   CPU0's SB/MB_ERR_CNT_STATUS, a TCM error also in the load/store
 *   unit's; the core-1 registers and the prefetch-unit counters stay 0.
 * - cache-id (6.3.2.2.1): the core finds its separate 32 KB L1
 *   instruction and data caches through CTR, CLIDR and CCSIDR (CSSELR
 *   0 = L1 data, 1 = L1 instruction): 4-way, 32-byte lines.
 * - ecc-decrement-race (6.3.2.12): an event that arrives between
 *   software's status read and its decrement write is not lost: the
 *   decrement leaves it counted and the interrupt asserted.
 * - one-power-domain (6.3.2.4.1): each R5FSS's two cores sit in one
 *   power domain (TRM 5.2.2 Tables 5-11 and 5-13): MDCFG.PWRDOM of both
 *   core LPSCs names the same domain (MCU_R5FSS0 LPSC 19/20 PD 1,
 *   R5FSS0 93/94 PD 24, R5FSS1 96/97 PD 25, R5FSS2 122/123 PD 39), and
 *   one GO of that domain moves both cores' LPSCs together while a GO
 *   of another cluster's domain leaves them as they are.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define SBL_ADDR            0x41c00000
#define RES                 0x41c08000      /* results, flag at +0xfc */
#define RES_DONE            (RES + 0xfc)
#define D                   0x41c09000      /* RAT input addresses */
#define T                   0x41c09400      /* RAT targets */
#define DONE                0xd0e

#define A_MOVW(rd, v)       (0xe3000000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_MOVT(rd, v)       (0xe3400000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_MOV32(rd, v)      A_MOVW(rd, (v) & 0xffff), A_MOVT(rd, (v) >> 16)
#define A_LDR(rt, rn, off)  (0xe5900000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_STR(rt, rn, off)  (0xe5800000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_STRB(rt, rn, off) (0xe5c00000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_CMP_R3(v)         (0xe3530000 | (v))
#define A_BNE_BACK3         0x1afffffc      /* to the LDR two before */
#define A_B_SELF            0xeafffffe
#define A_MCR_ACTLR_R3      0xee013f30      /* mcr p15, 0, r3, c1, c0, 1 */
#define A_MCR_PMCR_R3       0xee093f1c      /* mcr p15, 0, r3, c9, c12, 0 */
#define SET(rb, off, v)     A_MOV32(3, v), A_STR(3, rb, off)
#define RD(rb, off, i)      A_LDR(3, rb, off), A_STR(3, 5, 4 * (i))
#define FLAG(v)             A_MOVW(3, v), A_STR(3, 5, 0xfc)

static char *write_tiboot3(const uint8_t *sbl, size_t sbl_len);

static QTestState *run_r5(const uint32_t *prog, size_t n, const char *extra)
{
    g_autofree uint8_t *sbl = g_malloc(4 * n);
    g_autofree char *path = NULL;
    QTestState *qts;

    for (size_t i = 0; i < n; i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, 4 * n);
    qts = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s "
                      "-accel tcg %s", path, extra);
    unlink(path);
    return qts;
}

static void wait_flag(QTestState *qts, uint32_t want)
{
    gint64 end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;

    while (qtest_readl(qts, RES_DONE) != want &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(qts, RES_DONE), ==, want);
}

/* ------------------------------------------------------------------ */
/* tiboot3: an X.509 certificate carrying the SBL (as j784s4-r5spl-test) */

static void der(GByteArray *out, uint8_t tag, const uint8_t *data,
                size_t len)
{
    uint8_t hdr[6] = { tag };
    size_t n = 1;

    if (len < 0x80) {
        hdr[n++] = len;
    } else {
        hdr[n++] = 0x82;
        hdr[n++] = len >> 8;
        hdr[n++] = len;
    }
    g_byte_array_append(out, hdr, n);
    g_byte_array_append(out, data, len);
}

static void der_int(GByteArray *out, uint32_t v)
{
    uint8_t b[5] = { 0, v >> 24, v >> 16, v >> 8, v };

    der(out, 0x02, b, 5);
}

static char *write_tiboot3(const uint8_t *sbl, size_t sbl_len)
{
    static const uint8_t oid[] = {
        0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x09
    };
    g_autoptr(GByteArray) comp = g_byte_array_new();
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) infoseq = g_byte_array_new();
    g_autoptr(GByteArray) ext = g_byte_array_new();
    g_autoptr(GByteArray) cert = g_byte_array_new();
    g_autoptr(GError) err = NULL;
    char *path;
    int fd;

    der_int(comp, 1);           /* compType */
    der_int(comp, 16);          /* bootCore */
    der_int(comp, 0);           /* compOpts */
    der_int(comp, SBL_ADDR);    /* destAddr */
    der_int(comp, sbl_len);     /* compSize */
    der_int(info, sbl_len);     /* extImgSize */
    der_int(info, 1);           /* numComp */
    der(info, 0x30, comp->data, comp->len);
    der(infoseq, 0x30, info->data, info->len);
    der(ext, 0x06, oid, sizeof(oid));
    der(ext, 0x04, infoseq->data, infoseq->len);
    der(cert, 0x30, ext->data, ext->len);
    g_byte_array_append(cert, sbl, sbl_len);

    fd = g_file_open_tmp("j784s4-t2c-tiboot3-XXXXXX.bin", &path, &err);
    g_assert_no_error(err);
    g_assert_cmpint(write(fd, cert->data, cert->len), ==, cert->len);
    close(fd);
    return path;
}

/* ------------------------------------------------------------------ */
/* TCM data shared with an external master (6.3.2.2.2)                */

#define MCU_C0_ATCM_SOC     0x41000000

static void test_tcm_shared(void)
{
    static const uint32_t prog[] = {
        A_MOV32(5, RES),
        A_MOVW(0, 0),                           /* r0 = ATCM (local 0) */
        FLAG(1),                                /* ready */
        A_LDR(3, 0, 0x100), A_CMP_R3(0x5a), A_BNE_BACK3,
        A_MOVW(3, 0xa5), A_STR(3, 0, 0x104),    /* R5F store */
        FLAG(DONE),
        A_B_SELF,
    };
    QTestState *qts = run_r5(prog, ARRAY_SIZE(prog), "");

    wait_flag(qts, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_C0_ATCM_SOC + 0x104), ==, 0);
    qtest_writel(qts, MCU_C0_ATCM_SOC + 0x100, 0x5a);   /* slave port */
    wait_flag(qts, DONE);
    g_assert_cmphex(qtest_readl(qts, MCU_C0_ATCM_SOC + 0x104), ==, 0xa5);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* T13-T15: RAT region sizes and the reverse boundary crossing         */

#define RAT_EXC_DATA0       0x82c
#define RAT_EXC_PEND        0x840

static void test_rat_sizes(void)
{
    static const uint32_t prog[] = {
        A_MOV32(5, RES),
        A_MOV32(0, 0x40f90000),                 /* r0 = the RAT */
        A_MOV32(1, D),
        SET(0, 0x848, 1),                       /* EXCEPTION_ENABLE_SET */
        /* region 0: 1 byte at D + 0x38 -> T + 0x38 */
        SET(0, 0x024, D + 0x38), SET(0, 0x028, T + 0x38), SET(0, 0x02c, 0),
        SET(0, 0x020, 0x80000000),
        /* region 1: 2 GB at 0x80000000 -> 0x8_8000_0000 */
        SET(0, 0x034, 0x80000000), SET(0, 0x038, 0x80000000),
        SET(0, 0x03c, 0x8),
        SET(0, 0x030, 0x8000001f),
        /* region 2: 2 bytes at D + 0x12 -> T + 0x12 */
        SET(0, 0x044, D + 0x12), SET(0, 0x048, T + 0x12), SET(0, 0x04c, 0),
        SET(0, 0x040, 0x80000001),
        A_MOVW(6, 0x11), A_STRB(6, 1, 0x38),    /* in region 0 */
        A_MOVW(6, 0x22), A_STRB(6, 1, 0x39),    /* next byte: outside */
        RD(0, RAT_EXC_PEND, 0),                 /* [0] no crossing */
        A_MOV32(7, 0x80000100),
        A_MOV32(6, 0xcafe0001), A_STR(6, 7, 0), /* via region 1 */
        RD(7, 0, 1),                            /* [1] read back */
        A_MOV32(6, 0x44332211), A_STR(6, 1, 0x10), /* D+0x10..0x13 */
        RD(0, RAT_EXC_PEND, 2),                 /* [2] pending */
        RD(0, RAT_EXC_DATA0, 3),                /* [3] input address */
        FLAG(DONE),
        A_B_SELF,
    };
    QTestState *qts = run_r5(prog, ARRAY_SIZE(prog), "-m 4G");

    wait_flag(qts, DONE);
    /* 1-byte region: that byte translated, the next one not */
    g_assert_cmphex(qtest_readb(qts, T + 0x38), ==, 0x11);
    g_assert_cmphex(qtest_readb(qts, D + 0x38), ==, 0);
    g_assert_cmphex(qtest_readb(qts, D + 0x39), ==, 0x22);
    g_assert_cmphex(qtest_readb(qts, T + 0x39), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RES + 0), ==, 0);
    /* 2 GB region: into DDR above the low 2 GB */
    g_assert_cmphex(qtest_readl(qts, RES + 4), ==, 0xcafe0001);
    g_assert_cmphex(qtest_readl(qts, 0x880000100ULL), ==, 0xcafe0001);
    g_assert_cmphex(qtest_readl(qts, 0x80000100), ==, 0);
    /*
     * outside-to-inside crossing: logged and annulled (TRM 8.4.1.1): the
     * store lands neither untranslated nor translated
     */
    g_assert_cmphex(qtest_readl(qts, RES + 8), ==, 1);
    g_assert_cmphex(qtest_readl(qts, RES + 12), ==, D + 0x10);
    g_assert_cmphex(qtest_readl(qts, D + 0x10), ==, 0);
    g_assert_cmphex(qtest_readw(qts, T + 0x12), ==, 0);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* Event bus counters per RAM class (Tables 6-24..6-26)                */

#define MCU_R5_ECC0         0x40080000      /* core 0's aggregator */
#define ECC_FORCE_SEC       0x08
#define ECC_FORCE_DED       0x10
#define ECC_CTRL_BASE       0x07
#define EVB                 0x4072f000      /* MCU_R5FSS0 EVNT_BUS */
#define EVB_SB0             (EVB + 0x04)
#define EVB_SB1             (EVB + 0x08)
#define EVB_MB0             (EVB + 0x0c)
#define EVB_MB1             (EVB + 0x10)
#define EVB_ESM_STATUS      (EVB + 0x14)
#define EVB_ESM_CLR         (EVB + 0x1c)
#define MCU_ESM0_RAW1       0x40800420      /* events 32-63 */

static void ecc_inject(QTestState *qts, uint32_t ram, uint32_t force)
{
    qtest_writel(qts, MCU_R5_ECC0 + 0x08, ram);
    qtest_writel(qts, MCU_R5_ECC0 + 0x18, 0);
    qtest_writel(qts, MCU_R5_ECC0 + 0x14, ECC_CTRL_BASE | force);
}

/* core 0 exports its events (PMCR.X) with all TCM ECC checks on */
static const uint32_t ecc_prog[] = {
    A_MOV32(5, RES),
    A_MOV32(3, 0x0e000020), A_MCR_ACTLR_R3,     /* xTCMPCEN, CEC */
    A_MOVW(3, 0x10), A_MCR_PMCR_R3,             /* PMCR.X */
    FLAG(DONE),
    A_B_SELF,
};

static void test_ecc_event_map(void)
{
    static const struct {
        uint32_t ram, force, sb0, mb0;
    } step[] = {
        /* RAM ID       force           CPU0 SB           CPU0 MB */
        { 4,  ECC_FORCE_SEC, 0x00004, 0x0000 },  /* IDATA0 -> SB EB1 */
        { 7,  ECC_FORCE_DED, 0x00008, 0x0000 },  /* IDATA3 DED: SB EB1 */
        { 8,  ECC_FORCE_SEC, 0x00018, 0x0000 },  /* DTAG0 -> SB EB2 */
        { 12, ECC_FORCE_DED, 0x00018, 0x0040 },  /* DDIRTY -> MB EB3 */
        { 20, ECC_FORCE_SEC, 0x00058, 0x0040 },  /* DDATA7 -> SB EB3 */
        { 22, ECC_FORCE_DED, 0x00058, 0x0144 },  /* ATCM1 -> MB EB4+EB1 */
        { 24, ECC_FORCE_SEC, 0x04458, 0x0144 },  /* B0TCM1 -> SB EB5+EB7 */
        { 23, ECC_FORCE_DED, 0x04458, 0x0548 },  /* B0TCM0 -> MB EB5+EB1 */
        { 25, ECC_FORCE_SEC, 0x09458, 0x0548 },  /* B1TCM0 -> SB EB6+EB7 */
        { 26, ECC_FORCE_DED, 0x09458, 0x154c },  /* B1TCM1 -> MB EB6+EB1 */
    };
    QTestState *qts = run_r5(ecc_prog, ARRAY_SIZE(ecc_prog), "");

    wait_flag(qts, DONE);
    g_assert_cmphex(qtest_readl(qts, EVB_SB0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EVB_MB0), ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(step); i++) {
        g_test_message("RAM ID %u force 0x%x", step[i].ram, step[i].force);
        ecc_inject(qts, step[i].ram, step[i].force);
        g_assert_cmphex(qtest_readl(qts, EVB_SB0), ==, step[i].sb0);
        g_assert_cmphex(qtest_readl(qts, EVB_MB0), ==, step[i].mb0);
    }
    /* prefetch-unit TCM events: SB EVNT_BUS8 (17:16), MB EVNT_BUS0 (1:0) */
    g_assert_cmphex(qtest_readl(qts, EVB_SB0) & 0x30000, ==, 0);
    g_assert_cmphex(qtest_readl(qts, EVB_MB0) & 0x3, ==, 0);
    /* core 0's events never count for core 1 */
    g_assert_cmphex(qtest_readl(qts, EVB_SB1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EVB_MB1), ==, 0);
    /* CPU0 single-bit and multi-bit interrupts: MCU_ESM0 50 and 51 */
    g_assert_cmphex(qtest_readl(qts, EVB_ESM_STATUS), ==, 0x3);
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW1) & 0xc0000, ==, 0xc0000);
    qtest_quit(qts);
}

static void test_ecc_decrement_race(void)
{
    QTestState *qts = run_r5(ecc_prog, ARRAY_SIZE(ecc_prog), "");
    uint32_t seen;

    wait_flag(qts, DONE);
    ecc_inject(qts, 9, ECC_FORCE_SEC);          /* DTAG1: SB EB2 = 1 */
    seen = qtest_readl(qts, EVB_SB0);           /* software's read */
    g_assert_cmphex(seen, ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, EVB_ESM_STATUS), ==, 0x1);
    ecc_inject(qts, 10, ECC_FORCE_SEC);         /* a new one meanwhile */
    qtest_writel(qts, EVB_ESM_CLR, 1u << 2);    /* decrement EB2 once */
    g_assert_cmphex(qtest_readl(qts, EVB_SB0), ==, 0x10);  /* not lost */
    g_assert_cmphex(qtest_readl(qts, EVB_ESM_STATUS), ==, 0x1);
    qtest_writel(qts, EVB_ESM_CLR, 1u << 2);
    g_assert_cmphex(qtest_readl(qts, EVB_SB0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, EVB_ESM_STATUS), ==, 0);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* The L1 cache geometry through the cache identification registers */

#define A_MRC_CTR_R3        0xee103f30      /* mrc p15, 0, r3, c0, c0, 1 */
#define A_MRC_CLIDR_R3      0xee303f30      /* mrc p15, 1, r3, c0, c0, 1 */
#define A_MRC_CCSIDR_R3     0xee303f10      /* mrc p15, 1, r3, c0, c0, 0 */
#define A_MCR_CSSELR_R3     0xee403f10      /* mcr p15, 2, r3, c0, c0, 0 */
#define A_ISB               0xf57ff06f      /* isb sy */

static void test_cache_id(void)
{
    static const uint32_t prog[] = {
        A_MOV32(5, RES),
        A_MRC_CTR_R3, A_STR(3, 5, 0),
        A_MRC_CLIDR_R3, A_STR(3, 5, 4),
        A_MOVW(3, 0), A_MCR_CSSELR_R3, A_ISB,   /* L1 data */
        A_MRC_CCSIDR_R3, A_STR(3, 5, 8),
        A_MOVW(3, 1), A_MCR_CSSELR_R3, A_ISB,   /* L1 instruction */
        A_MRC_CCSIDR_R3, A_STR(3, 5, 12),
        FLAG(DONE),
        A_B_SELF,
    };
    QTestState *qts = run_r5(prog, ARRAY_SIZE(prog), "");
    uint32_t d, i;

    wait_flag(qts, DONE);
    /* CTR: ARMv7 format, 8-word lines both sides, PIPT I-cache */
    g_assert_cmphex(qtest_readl(qts, RES + 0), ==, 0x8003c003);
    /* CLIDR: level 1 only, separate instruction and data caches */
    g_assert_cmphex(qtest_readl(qts, RES + 4), ==, 0x09000003);
    d = qtest_readl(qts, RES + 8);
    i = qtest_readl(qts, RES + 12);
    g_assert_cmphex(d, ==, 0xf01fe019);
    g_assert_cmphex(i, ==, 0xf01fe019);
    /* size = sets * ways * line bytes = 32 KB each */
    g_assert_cmpuint((((d >> 13) & 0x7fff) + 1) * (((d >> 3) & 0x3ff) + 1) *
                     (16u << (d & 7)), ==, 32 * 1024);
    g_assert_cmpuint((((i >> 13) & 0x7fff) + 1) * (((i >> 3) & 0x3ff) + 1) *
                     (16u << (i & 7)), ==, 32 * 1024);
    qtest_quit(qts);
}

#define T_WKUP_PSC  0x42000000
#define T_MAIN_PSC  0x00400000

static void test_one_power_domain(void)
{
    static const struct { uint32_t base; unsigned c0, c1, pd; } t[] = {
        { T_WKUP_PSC, 19, 20, 1 },
        { T_MAIN_PSC, 93, 94, 24 },
        { T_MAIN_PSC, 96, 97, 25 },
        { T_MAIN_PSC, 122, 123, 39 & 0x1f },   /* PWRDOM is 5 bits */
    };
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (unsigned i = 0; i < ARRAY_SIZE(t); i++) {
        g_assert_cmphex(qtest_readl(qts, t[i].base + 0x600 + t[i].c0 * 4),
                        ==, t[i].pd << 16);
        g_assert_cmphex(qtest_readl(qts, t[i].base + 0x600 + t[i].c1 * 4),
                        ==, t[i].pd << 16);
    }
    /*
     * R5FSS0: both cores' LPSCs to SyncReset (1, no core powered on) by
     * one GO of PD 24; a GO of PD 25 (R5FSS1) does not move them.
     */
    qtest_writel(qts, T_MAIN_PSC + 0x300 + 24 * 4, 1);
    qtest_writel(qts, T_MAIN_PSC + 0xa00 + 93 * 4, 1);
    qtest_writel(qts, T_MAIN_PSC + 0xa00 + 94 * 4, 1);
    qtest_writel(qts, T_MAIN_PSC + 0x120, 1u << 25);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x800 + 93 * 4) & 0x3f,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x800 + 94 * 4) & 0x3f,
                    ==, 0);
    qtest_writel(qts, T_MAIN_PSC + 0x120, 1u << 24);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x200 + 24 * 4) & 0x1f,
                    ==, 1);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x800 + 93 * 4) & 0x3f,
                    ==, 1);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x800 + 94 * 4) & 0x3f,
                    ==, 1);
    /* and both back to SwRstDisable with the domain off, in one GO */
    qtest_writel(qts, T_MAIN_PSC + 0xa00 + 93 * 4, 0);
    qtest_writel(qts, T_MAIN_PSC + 0xa00 + 94 * 4, 0);
    qtest_writel(qts, T_MAIN_PSC + 0x300 + 24 * 4, 0);
    qtest_writel(qts, T_MAIN_PSC + 0x120, 1u << 24);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x200 + 24 * 4) & 0x1f,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x800 + 93 * 4) & 0x3f,
                    ==, 0);
    g_assert_cmphex(qtest_readl(qts, T_MAIN_PSC + 0x800 + 94 * 4) & 0x3f,
                    ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-r5fss-t2c-doc/tcm-shared", test_tcm_shared);
        qtest_add_func("/j784s4-r5fss-t2c-doc/rat-sizes", test_rat_sizes);
        qtest_add_func("/j784s4-r5fss-t2c-doc/ecc-event-map",
                       test_ecc_event_map);
        qtest_add_func("/j784s4-r5fss-t2c-doc/cache-id", test_cache_id);
        qtest_add_func("/j784s4-r5fss-t2c-doc/ecc-decrement-race",
                       test_ecc_decrement_race);
        qtest_add_func("/j784s4-r5fss-t2c-doc/one-power-domain",
                       test_one_power_domain);
    }
    return g_test_run();
}
