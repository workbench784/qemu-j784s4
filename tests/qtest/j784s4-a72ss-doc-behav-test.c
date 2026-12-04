/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: J784S4 A72SS overview behaviours, TRM SPRUJ52E 6.2.1
 * (TRM 6.2.1), and the
 * core revision of TRM 6.2.2.2.
 *
 * TI's statements: 6.2.1.1 (two quad-core Cortex-A72 clusters; AArch32
 * and AArch64 execution states) and 6.2.1.2 (all exception levels EL0-3,
 * Neon, the Armv8 cryptography extensions, 48 KB L1 instruction and 32 KB
 * L1 data cache per core, a 2 MB shared L2 per cluster, the GICv3
 * architecture, PMUv3); TI's k3-j784s4-evm.dtb (SDK 11.02.02.05) for the
 * cores' MPIDR values (cpu@0-3, cpu@100-103) and the L1 line length and
 * sets (cpu nodes: i-/d-cache-line-size 40h, i-/d-cache-sets 100h).
 * Software sees these in the A72's identification registers; the field
 * positions are Arm's (Arm ARM DDI 0487, ID_AA64PFR0_EL1, ID_AA64ISAR0_EL1,
 * ID_AA64DFR0_EL1, MIDR_EL1, MPIDR_EL1, CLIDR_EL1, CCSIDR_EL1 in the
 * 32-bit format), the A72's part number Arm's (Cortex-A72 TRM DDI 0488,
 * MIDR_EL1 410FD08xh). The eight cores' affinities are read where software
 * on one core sees them, in the GIC-500 redistributors' GICR_TYPER (sheet
 * 124: GICR_TYPER_UPPER is the affinity, GICR_TYPER_LOWER bits 23:8 the
 * processor number, bit 4 Last).
 *
 * A72 core 0 runs the stub below from MSMC SRAM under TCG, as in
 * j784s4-gic-behav-test.c, stores the registers in a mailbox and parks.
 * Its source (aarch64-linux-gnu-as, objcopy -O binary):
 *
 *   _start: movz x2, #0x7000, lsl #16; movk x2, #0x2000   // mailbox
 *           mrs x3, CurrentEL;        str x3, [x2, #0x08]
 *           mrs x3, midr_el1;         str x3, [x2, #0x10]
 *           mrs x3, mpidr_el1;        str x3, [x2, #0x18]
 *           mrs x3, id_aa64pfr0_el1;  str x3, [x2, #0x20]
 *           mrs x3, id_aa64isar0_el1; str x3, [x2, #0x28]
 *           mrs x3, id_aa64dfr0_el1;  str x3, [x2, #0x30]
 *           mrs x3, clidr_el1;        str x3, [x2, #0x38]
 *           mov x4, #0; msr csselr_el1, x4; isb            // L1 data
 *           mrs x3, ccsidr_el1;       str x3, [x2, #0x40]
 *           mov x4, #1; msr csselr_el1, x4; isb            // L1 instruction
 *           mrs x3, ccsidr_el1;       str x3, [x2, #0x48]
 *           mov x4, #2; msr csselr_el1, x4; isb            // L2
 *           mrs x3, ccsidr_el1;       str x3, [x2, #0x50]
 *           dsb sy
 *           movz w6, #0xf00d; movk w6, #0x600d, lsl #16
 *           str w6, [x2]; dsb sy                          // MAGIC
 *   park:   wfi; b park
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

/* the stub, at the start of MSMC SRAM (TRM Table 2-1) */
#define STUB_BASE       0x70000000ULL
#define MBOX            0x70002000ULL
#define MB_MAGIC        0x00
#define MB_CURRENTEL    0x08
#define MB_MIDR         0x10
#define MB_MPIDR        0x18
#define MB_PFR0         0x20
#define MB_ISAR0        0x28
#define MB_DFR0         0x30
#define MB_CLIDR        0x38
#define MB_CCSIDR_L1D   0x40
#define MB_CCSIDR_L1I   0x48
#define MB_CCSIDR_L2    0x50

/* COMPUTE_CLUSTER0_GIC500SS redistributors, one 128 KB frame pair a core */
#define GICR(n)         (0x01900000ULL + 0x20000ULL * (n))
#define GICR_TYPER_LO   0x0008
#define GICR_TYPER_HI   0x000c

#define A72_CORES       8
#define A72_PER_CLUSTER 4

static const uint32_t stub_code[] = {
    0xd2ae0002, 0xf2840002, 0xd5384243, 0xf9000443, 0xd5380003, 0xf9000843,
    0xd53800a3, 0xf9000c43, 0xd5380403, 0xf9001043, 0xd5380603, 0xf9001443,
    0xd5380503, 0xf9001843, 0xd5390023, 0xf9001c43, 0xd2800004, 0xd51a0004,
    0xd5033fdf, 0xd5390003, 0xf9002043, 0xd2800024, 0xd51a0004, 0xd5033fdf,
    0xd5390003, 0xf9002443, 0xd2800044, 0xd51a0004, 0xd5033fdf, 0xd5390003,
    0xf9002843, 0xd5033f9f, 0x529e01a6, 0x72ac01a6, 0xb9000046, 0xd5033f9f,
    0xd503207f, 0x17ffffff,
};
static char *stub_path;

static QTestState *start(void)
{
    QTestState *qts;
    gint64 end;

    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      stub_path, (uint64_t)STUB_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, MBOX + MB_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

static uint64_t field(uint64_t v, unsigned pos, unsigned len)
{
    return (v >> pos) & ((1ULL << len) - 1);
}

/* CCSIDR_EL1, 32-bit format: sets [27:13], ways [12:3], line [2:0] */
static uint64_t ccsidr_sets(uint64_t c)
{
    return field(c, 13, 15) + 1;
}

static uint64_t ccsidr_line(uint64_t c)
{
    return 1ULL << (field(c, 0, 3) + 4);
}

static uint64_t ccsidr_size(uint64_t c)
{
    return ccsidr_sets(c) * (field(c, 3, 10) + 1) * ccsidr_line(c);
}

/*
 * A1 (6.2.1.1: two quad-core Cortex-A72 clusters). The core running the
 * stub is a Cortex-A72 (MIDR: implementer 41h Arm, part D08h) and is
 * core 0 of cluster 0 (MPIDR Aff1 0, Aff0 0). Its GIC sees eight cores:
 * redistributor n carries affinity cluster n / 4, core n % 4 (TI's DT
 * cpu@0-3, cpu@100-103), processor number n, and the eighth is the last.
 */
static void test_two_quad_clusters(void)
{
    QTestState *qts = start();
    uint64_t midr = qtest_readq(qts, MBOX + MB_MIDR);
    uint64_t mpidr = qtest_readq(qts, MBOX + MB_MPIDR);

    g_assert_cmphex(field(midr, 24, 8), ==, 0x41);
    g_assert_cmphex(field(midr, 4, 12), ==, 0xd08);
    g_assert_cmphex(field(mpidr, 0, 8), ==, 0);        /* Aff0: core 0 */
    g_assert_cmphex(field(mpidr, 8, 8), ==, 0);        /* Aff1: cluster 0 */
    for (int n = 0; n < A72_CORES; n++) {
        uint32_t lo = qtest_readl(qts, GICR(n) + GICR_TYPER_LO);
        uint32_t hi = qtest_readl(qts, GICR(n) + GICR_TYPER_HI);

        g_assert_cmphex(hi, ==, ((n / A72_PER_CLUSTER) << 8) |
                                (n % A72_PER_CLUSTER));
        g_assert_cmphex(field(lo, 8, 16), ==, n);
        g_assert_cmphex(field(lo, 4, 1), ==, n == A72_CORES - 1);
    }
    qtest_quit(qts);
}

/*
 * A2 (6.2.1.1: AArch32 and AArch64 execution states; 6.2.1.2: all
 * exception levels EL0-3). Out of reset the core runs at EL3, and
 * ID_AA64PFR0_EL1 gives each of EL0, EL1, EL2 and EL3 as executing in
 * both AArch64 and AArch32 (field value 2).
 */
static void test_exec_states(void)
{
    QTestState *qts = start();
    uint64_t pfr0 = qtest_readq(qts, MBOX + MB_PFR0);

    g_assert_cmphex(field(qtest_readq(qts, MBOX + MB_CURRENTEL), 2, 2),
                    ==, 3);
    for (int el = 0; el < 4; el++) {
        g_assert_cmphex(field(pfr0, 4 * el, 4), ==, 2);
    }
    qtest_quit(qts);
}

/*
 * A3 (6.2.1.2: Advanced SIMD and floating point (Neon); Armv8
 * cryptography extensions). ID_AA64PFR0_EL1 FP and AdvSIMD 0
 * (implemented); ID_AA64ISAR0_EL1 AES 2 (AES and PMULL), SHA1 1, SHA2 1.
 */
static void test_neon_crypto(void)
{
    QTestState *qts = start();
    uint64_t pfr0 = qtest_readq(qts, MBOX + MB_PFR0);
    uint64_t isar0 = qtest_readq(qts, MBOX + MB_ISAR0);

    g_assert_cmphex(field(pfr0, 16, 4), ==, 0);         /* FP */
    g_assert_cmphex(field(pfr0, 20, 4), ==, 0);         /* AdvSIMD */
    g_assert_cmphex(field(isar0, 4, 4), ==, 2);         /* AES, PMULL */
    g_assert_cmphex(field(isar0, 8, 4), ==, 1);         /* SHA1 */
    g_assert_cmphex(field(isar0, 12, 4), ==, 1);        /* SHA256 */
    qtest_quit(qts);
}

/*
 * A4 (6.2.1.2: 48 KB L1 instruction and 32 KB L1 data cache per core,
 * 2 MB shared L2). CLIDR_EL1: level 1 separate instruction and data
 * caches (Ctype1 3), level 2 unified (Ctype2 4). CCSIDR_EL1 per level
 * (CSSELR_EL1 0, 1, 2): 32 KB, 48 KB and 2 MB; the L1 caches in 64-byte
 * lines and 256 sets (TI's DT), the L2 in 64-byte lines (TI's DT).
 */
static void test_caches(void)
{
    QTestState *qts = start();
    uint64_t clidr = qtest_readq(qts, MBOX + MB_CLIDR);
    uint64_t l1d = qtest_readq(qts, MBOX + MB_CCSIDR_L1D);
    uint64_t l1i = qtest_readq(qts, MBOX + MB_CCSIDR_L1I);
    uint64_t l2 = qtest_readq(qts, MBOX + MB_CCSIDR_L2);

    g_assert_cmphex(field(clidr, 0, 3), ==, 3);
    g_assert_cmphex(field(clidr, 3, 3), ==, 4);
    g_assert_cmpuint(ccsidr_size(l1d), ==, 32 * 1024);
    g_assert_cmpuint(ccsidr_size(l1i), ==, 48 * 1024);
    g_assert_cmpuint(ccsidr_size(l2), ==, 2 * 1024 * 1024);
    g_assert_cmpuint(ccsidr_line(l1d), ==, 64);
    g_assert_cmpuint(ccsidr_line(l1i), ==, 64);
    g_assert_cmpuint(ccsidr_line(l2), ==, 64);
    g_assert_cmpuint(ccsidr_sets(l1d), ==, 256);
    g_assert_cmpuint(ccsidr_sets(l1i), ==, 256);
    qtest_quit(qts);
}

/*
 * A5 (6.2.1.2: Arm GICv3 architecture, the interface with the GIC-500):
 * the core has the GICv3 system register CPU interface,
 * ID_AA64PFR0_EL1 GIC 1.
 */
static void test_gicv3_cpuif(void)
{
    QTestState *qts = start();

    g_assert_cmphex(field(qtest_readq(qts, MBOX + MB_PFR0), 24, 4), ==, 1);
    qtest_quit(qts);
}

/* A6 (6.2.1.2: Performance Monitor Unit, PMUv3): ID_AA64DFR0_EL1 PMUVer 1 */
static void test_pmuv3(void)
{
    QTestState *qts = start();

    g_assert_cmphex(field(qtest_readq(qts, MBOX + MB_DFR0), 8, 4), ==, 1);
    qtest_quit(qts);
}

/*
 * P1 of TRM 6.2.2 (6.2.2.2 Table 6-3 note:
 * the A72 core revision is r1p0). MIDR_EL1 (Arm ARM DDI 0487: implementer
 * [31:24], variant [23:20], architecture [19:16], part [15:4], revision
 * [3:0]) reads 411FD080h: Arm, variant 1, Armv8 (Fh), Cortex-A72, rev 0.
 */
static void test_midr_r1p0(void)
{
    QTestState *qts = start();
    uint64_t midr = qtest_readq(qts, MBOX + MB_MIDR);

    g_assert_cmphex(field(midr, 20, 4), ==, 1);         /* r1 */
    g_assert_cmphex(field(midr, 0, 4), ==, 0);          /* p0 */
    g_assert_cmphex(midr, ==, 0x411fd080);
    qtest_quit(qts);
}

/*
 * TRM 6.2.2.9.1: while an A72 core is in WFI or WFE its CPU ECC aggregator
 * (COMPUTE_CLUSTER0_A72SSn_COREc_ECC_AGGR, TRM Table 2-1) cannot be reached,
 * and the cluster's L2 aggregator (A72SSn_COMMON_ECC_AGGR) not while the L2
 * is in WFI; the access ends in an error response, which reads 0 here. Their
 * ECC_REV (+0h) otherwise reads 66A03A01h (workbook sheet 43). The busy
 * stub stores the mailbox magic and spins (b .), the words of the stub
 * above.
 */
#define A72SS_COMMON(n) (0x4d20010000ULL + 0x10000ULL * (n))
#define A72SS_CORE(n, c) (A72SS_COMMON(n) + 0x400ULL * ((c) + 1))
#define ECC_REV_A72     0x66a03a01u

static const uint32_t busy_code[] = {
    0xd2ae0002, 0xf2840002, 0x529e01a6, 0x72ac01a6, 0xb9000046, 0x14000000,
};
static char *busy_path;

static QTestState *start_busy(void)
{
    QTestState *qts;
    gint64 end;

    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0",
                      busy_path, (uint64_t)STUB_BASE);
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, MBOX + MB_MAGIC) != 0x600df00du) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

/*
 * A4 and P5 (6.2.2.9.1). Core 0 of A72SS0 parked in WFI, cores 1-3 and
 * all of A72SS1 off: core 0's aggregator and A72SS0's L2 one answer with
 * an error; core 1's (off) and A72SS1's (cluster off) answer.
 */
static void test_ecc_aggr_wfi(void)
{
    QTestState *qts = start();
    gint64 end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;

    /* the stub reaches its wfi just after the magic */
    while (qtest_readl(qts, A72SS_CORE(0, 0)) != 0) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    g_assert_cmphex(qtest_readl(qts, A72SS_COMMON(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, A72SS_CORE(0, 1)), ==, ECC_REV_A72);
    g_assert_cmphex(qtest_readl(qts, A72SS_CORE(0, 3)), ==, ECC_REV_A72);
    g_assert_cmphex(qtest_readl(qts, A72SS_COMMON(1)), ==, ECC_REV_A72);
    g_assert_cmphex(qtest_readl(qts, A72SS_CORE(1, 0)), ==, ECC_REV_A72);
    qtest_quit(qts);
}

/*
 * A4 and P5, the other side: with core 0 running (not in WFI or WFE) its
 * aggregator and the L2 one answer.
 */
static void test_ecc_aggr_running(void)
{
    QTestState *qts = start_busy();

    g_assert_cmphex(qtest_readl(qts, A72SS_CORE(0, 0)), ==, ECC_REV_A72);
    g_assert_cmphex(qtest_readl(qts, A72SS_COMMON(0)), ==, ECC_REV_A72);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-a72ss-doc-behav-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, stub_code, sizeof(stub_code)) == sizeof(stub_code));
    close(fd);
    fd = g_file_open_tmp("j784s4-a72ss-doc-busy-XXXXXX", &busy_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, busy_code, sizeof(busy_code)) == sizeof(busy_code));
    close(fd);

    qtest_add_func("/j784s4-a72ss-doc-behav/two-quad-clusters",
                   test_two_quad_clusters);
    qtest_add_func("/j784s4-a72ss-doc-behav/exec-states", test_exec_states);
    qtest_add_func("/j784s4-a72ss-doc-behav/neon-crypto", test_neon_crypto);
    qtest_add_func("/j784s4-a72ss-doc-behav/caches", test_caches);
    qtest_add_func("/j784s4-a72ss-doc-behav/gicv3-cpuif", test_gicv3_cpuif);
    qtest_add_func("/j784s4-a72ss-doc-behav/pmuv3", test_pmuv3);
    qtest_add_func("/j784s4-a72ss-doc-behav/midr-r1p0", test_midr_r1p0);
    qtest_add_func("/j784s4-a72ss-doc-behav/ecc-aggr-wfi", test_ecc_aggr_wfi);
    qtest_add_func("/j784s4-a72ss-doc-behav/ecc-aggr-running",
                   test_ecc_aggr_running);
    ret = g_test_run();
    unlink(busy_path);
    g_free(busy_path);
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
