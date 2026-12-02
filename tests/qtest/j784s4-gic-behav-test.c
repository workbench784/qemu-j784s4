/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: J784S4 GIC-500 distributor and A72 timer PPI behaviours (the
 * implementer's tests, not the independent test-writer's):
 * (register workbook J784S4_Registers_Public_
 * 20250808 sheet 124 COMPUTE_CLUSTER0_GIC500SS, region GIC_GIC_DISTRIBUTOR;
 * TRM SPRUJ52E 9.2.1.1.1, 9.2.1.1.2, 9.2.1.2.2) and the A72 generic timer
 * PPIs (TRM Table 6-4; TI's DT
 * k3-j784s4-j742s2-common.dtsi timer node: PPIs 13 CNTPS, 14 CNTPNS,
 * 11 CNTV, 10 CNTHP); and the GIC's CPU side (SGIs from the
 * system registers, the CPU interface's IRQ/FIQ/VIRQ/VFIQ, acknowledge,
 * EOI, priority mask), the PMU and maintenance PPIs (TI's DT PPI 7 and
 * 9) and the 64-entry LPI cache, TRM 9.2.1.2.2.
 *
 * The sheet gives the distributor's fields by bit position only; the
 * meanings are Arm's GICv3 names for those positions (Arm IHI 0069,
 * GIC-500 TRM DDI 0516E).
 *
 * The GIC has two security states (GICD_TYPER.SecurityExtn = 1) and every
 * interrupt is Group 0 out of reset, while qtest's accesses are
 * Non-secure: the Secure view is read and written by A72 core 0 at EL3,
 * running the stub below from MSMC SRAM under TCG, one request per
 * mailbox GO: a 32-bit access, a timer set-up, one MSR or MRS of the
 * core's GIC CPU interface, PMU or EL2 registers (tables wtab/rtab), or a
 * probe at Non-secure EL1 (ERET with all interrupts masked: ISR_EL1, then
 * optionally ICC_IAR1/IAR0_EL1 and the matching EOIR, back by SMC).
 * Its source (aarch64-linux-gnu-as, objcopy -O binary):
 *
 *   _start: movz x2, #0x7000, lsl #16; movk x2, #0x2000   // mailbox
 *           adr  x9, _start; msr vbar_el3, x9; isb        // SMC: +0x400
 *           movz w6, #0xf00d; movk w6, #0x600d, lsl #16
 *           str  w6, [x2]; dsb sy                         // MAGIC
 *   wait:   ldr  w6, [x2, #4]; cbz w6, wait               // GO
 *           ldr  w3, [x2, #8]; ldr w1, [x2, #12]; ldr x0, [x2, #16]
 *           cmp  w3, #1; b.eq wr; cmp w3, #2; b.eq tmr
 *           cmp  w3, #3; b.eq sysw; cmp w3, #4; b.eq sysr
 *           cmp  w3, #5; b.eq probe
 *           ldr  w4, [x0]; str w4, [x2, #24]; b done      // OP 0: read
 *   wr:     str  w1, [x0]; dsb sy; b done                 // OP 1: write
 *   tmr:    msr  cntps_cval_el1, xzr; msr cnthp_cval_el2, xzr
 *           msr  cntp_cval_el0, xzr;  msr cntv_cval_el0, xzr
 *           ubfx x5, x1, #0, #1; msr cntps_ctl_el1, x5    // OP 2: VALUE
 *           ubfx x5, x1, #1, #1; msr cnthp_ctl_el2, x5    // bit n enables
 *           ubfx x5, x1, #2, #1; msr cntp_ctl_el0, x5     // timer n
 *           ubfx x5, x1, #3, #1; msr cntv_ctl_el0, x5
 *           b    done
 *   sysw:   ldr  x1, [x2, #40]                            // OP 3: MSR
 *           adr  x9, wtab; add x9, x9, x0, lsl #3; br x9  // wtab[ADDR]
 *   sysr:   adr  x9, rtab; add x9, x9, x0, lsl #3; br x9  // OP 4: MRS
 *   rdone:  str  w4, [x2, #24]; lsr x6, x4, #32; str w6, [x2, #32]; b done
 *   probe:  mrs  x10, scr_el3; mov x9, #0x401; msr scr_el3, x9 // OP 5:
 *           mov  x9, #0x3c5; msr spsr_el3, x9             // NS EL1h,
 *           adr  x9, el1; msr elr_el3, x9; isb; eret      // DAIF masked
 *   el1:    mrs  x4, isr_el1; mov x5, #1023
 *           tbz  x1, #0, 1f; mrs x5, icc_iar1_el1         // VALUE bit 0
 *           tbnz x1, #2, 1f; msr icc_eoir1_el1, x5        // bit 2: no EOI
 *   1:      tbz  x1, #1, 2f; mrs x5, icc_iar0_el1         // bit 1
 *           tbnz x1, #2, 2f; msr icc_eoir0_el1, x5
 *   2:      smc  #0
 *   smcret: msr  scr_el3, x10; isb
 *           str  w4, [x2, #24]; str w5, [x2, #36]         // ISR, IAR
 *   done:   isb; mov w6, #1; str w6, [x2, #28]; dsb sy    // STATUS
 *           str  wzr, [x2, #4]; dsb sy; b wait            // GO = 0
 *   wtab:   msr icc_sgi0r_el1, x1; b done    // then, 8 bytes each:
 *           // icc_sgi1r_el1, icc_asgi1r_el1, icc_pmr_el1, icc_igrpen0_el1,
 *           // icc_igrpen1_el3, icc_eoir0_el1, icc_eoir1_el1, hcr_el2,
 *           // ich_hcr_el2, ich_vmcr_el2, ich_lr0_el2, pmcr_el0,
 *           // pmintenset_el1, pmovsset_el0, pmovsclr_el0 (enum W_*)
 *   rtab:   mrs x4, isr_el1; b rdone         // then: icc_iar0_el1,
 *           // icc_iar1_el1, icc_hppir0_el1, icc_hppir1_el1, icc_rpr_el1,
 *           // ich_misr_el2, ich_lr0_el2, icc_pmr_el1 (enum R_*)
 *           .org 0x400
 *           b    smcret                      // lower EL AArch64 sync
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define GICD            0x01800000ULL   /* COMPUTE_CLUSTER0_GIC500SS distributor */
#define GICR_SGI(n)     (0x01900000ULL + 0x20000ULL * (n) + 0x10000)

#define GICD_CTLR       0x0000
#define GICD_TYPER      0x0004
#define GICD_IIDR       0x0008
#define GICD_IGROUPR    0x0080
#define GICD_ISENABLER  0x0100
#define GICD_ICENABLER  0x0180
#define GICD_ISPENDR    0x0200
#define GICD_ICPENDR    0x0280
#define GICD_ISACTIVER  0x0300
#define GICD_ICACTIVER  0x0380
#define GICD_IPRIORITYR 0x0400
#define GICD_ITARGETSR  0x0800
#define GICD_ICFGR      0x0c00
#define GICD_IGRPMODR   0x0d00
#define GICD_NSACR      0x0e00
#define GICD_SGIR       0x0f00
#define GICD_IROUTER    0x6000

#define GICR_RD(n)      (0x01900000ULL + 0x20000ULL * (n))
#define GICR_CTLR       0x0000
#define GICR_WAKER      0x0014
#define GICR_PROPBASER  0x0070
#define GICR_PENDBASER  0x0078
#define GICR_IGROUPR0   0x0080
#define GICR_ISENABLER0 0x0100
#define GICR_ISPENDR0   0x0200
#define GICR_ICPENDR0   0x0280
#define GICR_ISACTIVER0 0x0300
#define GICR_IPRIORITYR 0x0400
#define GICR_IGRPMODR0  0x0d00

/* ISR_EL1 A, I, F (Arm ARM D19.2) and the HCR_EL2 bits the probes use */
#define ISR_AIF         0x1c0
#define ISR_I           0x080
#define ISR_F           0x040
#define HCR_RW          (1ULL << 31)
#define HCR_IMO         (1ULL << 4)
#define HCR_FMO         (1ULL << 3)

/* the ITS (sheet 124 GIC_ITS_CONTROL) and the SoC's TRANSLATER window */
#define GITS            0x01820000ULL
#define GITS_CTLR       0x0000
#define GITS_CBASER     0x0080
#define GITS_CWRITER    0x0088
#define GITS_CREADR     0x0090
#define GITS_BASER0     0x0100
#define GITS_TRKCTLR    0xc000
#define GITS_TRKICR     0xc018
#define GITS_TRKLCR     0xc01c
#define SOC_TRANSLATER  0x01000000ULL
#define LPI_PROP        0x80100000ULL   /* DDR: LPIs 8192-16383 */
#define LPI_PEND        0x80110000ULL
#define ITS_CMDQ        0x80120000ULL   /* one 4 KiB page, 128 commands */
#define ITS_DEVT        0x80130000ULL
#define ITS_ITT         0x80150000ULL

/* CMPEVENT_INTRTR0: output 0 is GIC SPI_IN 544 (appendix sheet 2) */
#define CMPEVT_MUXCNTL(j) (0x00a30000ULL + 4 + 4 * (j))
#define INT_ENABLE      (1u << 16)
#define CMPEVT_SPI      544

/* the stub, at the start of MSMC SRAM (TRM Table 2-1) */
#define STUB_BASE       0x70000000ULL
#define MBOX            0x70002000ULL
#define MB_MAGIC        0x00
#define MB_GO           0x04
#define MB_OP           0x08
#define MB_VALUE        0x0c
#define MB_ADDR         0x10
#define MB_RDVAL        0x18
#define MB_STATUS       0x1c
#define MB_RDHI         0x20    /* MRS: bits 63:32 */
#define MB_RD2          0x24    /* probe: the INTID ICC_IAR*_EL1 gave */
#define MB_VAL64        0x28    /* MSR: the value */
enum { OP_READ, OP_WRITE, OP_TIMERS, OP_MSR, OP_MRS, OP_PROBE };
enum {
    W_SGI0R, W_SGI1R, W_ASGI1R, W_PMR, W_IGRPEN0, W_IGRPEN1_EL3, W_EOIR0,
    W_EOIR1, W_HCR_EL2, W_ICH_HCR, W_ICH_VMCR, W_ICH_LR0, W_PMCR,
    W_PMINTENSET, W_PMOVSSET, W_PMOVSCLR,
};
enum {
    R_ISR, R_IAR0, R_IAR1, R_HPPIR0, R_HPPIR1, R_RPR, R_ICH_MISR, R_ICH_LR0,
    R_PMR,
};
/* OP_PROBE VALUE bits: acknowledge Group 1 / Group 0, and no EOI */
#define PROBE_G1        (1u << 0)
#define PROBE_G0        (1u << 1)
#define PROBE_NO_EOI    (1u << 2)

static const uint32_t stub_code[] = {
    0xd2ae0002, 0xf2840002, 0x10000009, 0xd51ec009, 0xd5033fdf, 0x529e01a6,
    0x72ac01a6, 0xb9000046, 0xd5033f9f, 0xb9400446, 0x34ffffe6, 0xb9400843,
    0xb9400c41, 0xf9400840, 0x7100047f, 0x54000180, 0x7100087f, 0x540001a0,
    0x71000c7f, 0x54000300, 0x7100107f, 0x54000340, 0x7100147f, 0x540003e0,
    0xb9400004, 0xb9001844, 0x14000034, 0xb9000001, 0xd5033f9f, 0x14000031,
    0xd51fe25f, 0xd51ce25f, 0xd51be25f, 0xd51be35f, 0xd3400025, 0xd51fe225,
    0xd3410425, 0xd51ce225, 0xd3420825, 0xd51be225, 0xd3430c25, 0xd51be325,
    0x14000024, 0xf9401441, 0x10000529, 0x8b000d29, 0xd61f0120, 0x100008c9,
    0x8b000d29, 0xd61f0120, 0xb9001844, 0xd360fc86, 0xb9002046, 0x14000019,
    0xd53e110a, 0xd2808029, 0xd51e1109, 0xd28078a9, 0xd51e4009, 0x10000089,
    0xd51e4029, 0xd5033fdf, 0xd69f03e0, 0xd538c104, 0xd2807fe5, 0x36000081,
    0xd538cc05, 0x37100041, 0xd518cc25, 0x36080081, 0xd538c805, 0x37100041,
    0xd518c825, 0xd4000003, 0xd51e110a, 0xd5033fdf, 0xb9001844, 0xb9002445,
    0xd5033fdf, 0x52800026, 0xb9001c46, 0xd5033f9f, 0xb900045f, 0xd5033f9f,
    0x17ffffb5, 0xd518cbe1, 0x17fffff8, 0xd518cba1, 0x17fffff6, 0xd518cbc1,
    0x17fffff4, 0xd5184601, 0x17fffff2, 0xd518ccc1, 0x17fffff0, 0xd51ecce1,
    0x17ffffee, 0xd518c821, 0x17ffffec, 0xd518cc21, 0x17ffffea, 0xd51c1101,
    0x17ffffe8, 0xd51ccb01, 0x17ffffe6, 0xd51ccbe1, 0x17ffffe4, 0xd51ccc01,
    0x17ffffe2, 0xd51b9c01, 0x17ffffe0, 0xd5189e21, 0x17ffffde, 0xd51b9e61,
    0x17ffffdc, 0xd51b9c61, 0x17ffffda, 0xd538c104, 0x17ffffbc, 0xd538c804,
    0x17ffffba, 0xd538cc04, 0x17ffffb8, 0xd538c844, 0x17ffffb6, 0xd538cc44,
    0x17ffffb4, 0xd538cb64, 0x17ffffb2, 0xd53ccb44, 0x17ffffb0, 0xd53ccc04,
    0x17ffffae, 0xd5384604, 0x17ffffac,
    [256] = 0x17ffff4a,                         /* 0x400: b smcret */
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

/* One request to the stub: a Secure EL3 access, or the timers. */
static uint32_t stub_req(QTestState *qts, int op, uint64_t addr, uint32_t val)
{
    gint64 end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;

    qtest_writel(qts, MBOX + MB_STATUS, 0);
    qtest_writel(qts, MBOX + MB_OP, op);
    qtest_writel(qts, MBOX + MB_VALUE, val);
    qtest_writeq(qts, MBOX + MB_ADDR, addr);
    qtest_writel(qts, MBOX + MB_GO, 1);
    /* the stub stores STATUS, then clears GO */
    while (qtest_readl(qts, MBOX + MB_GO)) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(500);
    }
    g_assert_cmphex(qtest_readl(qts, MBOX + MB_STATUS), ==, 1);
    return op == OP_READ ? qtest_readl(qts, MBOX + MB_RDVAL) : 0;
}

static uint32_t s_rd(QTestState *qts, uint64_t addr)
{
    return stub_req(qts, OP_READ, addr, 0);
}

static void s_wr(QTestState *qts, uint64_t addr, uint32_t val)
{
    stub_req(qts, OP_WRITE, addr, val);
}

/* MSR / MRS of register @reg (W_* / R_*) on core 0 at EL3 */
static void msr(QTestState *qts, int reg, uint64_t val)
{
    qtest_writeq(qts, MBOX + MB_VAL64, val);
    stub_req(qts, OP_MSR, reg, 0);
}

static uint64_t mrs(QTestState *qts, int reg)
{
    stub_req(qts, OP_MRS, reg, 0);
    return qtest_readl(qts, MBOX + MB_RDVAL) |
           (uint64_t)qtest_readl(qts, MBOX + MB_RDHI) << 32;
}

/*
 * Core 0 at Non-secure EL1 (SCR_EL3.NS, RW; HCR_EL2 as last written),
 * PSTATE.DAIF all set so nothing is taken: ISR_EL1, and with PROBE_G1 /
 * PROBE_G0 the INTID ICC_IAR1_EL1 / ICC_IAR0_EL1 gives into *@iar (EOIed
 * through ICC_EOIR1/EOIR0_EL1 unless PROBE_NO_EOI).
 */
static uint32_t probe(QTestState *qts, uint32_t flags, uint32_t *iar)
{
    stub_req(qts, OP_PROBE, 0, flags);
    if (iar) {
        *iar = qtest_readl(qts, MBOX + MB_RD2);
    }
    return qtest_readl(qts, MBOX + MB_RDVAL);
}

/* Secure / Non-secure distributor accesses */
#define SD(off)         s_rd(qts, GICD + (off))
#define SDW(off, v)     s_wr(qts, GICD + (off), (v))
#define ND(off)         qtest_readl(qts, GICD + (off))
#define NDW(off, v)     qtest_writel(qts, GICD + (off), (v))

/* register n of a one-bit-per-INTID array, and the INTID's bit */
#define W1(base, id)    ((base) + 4 * ((id) / 32))
#define B1(id)          (1u << ((id) % 32))

/*
 * the distributor frame is at 0180 0000h (sheet 124 instance);
 * GICD_IROUTERn is given as two 32-bit words, LOWER (Aff1 15:8, Aff0 7:0,
 * IRM 31) and UPPER (reserved), reset 0. TI's Linux writes the register
 * as one 64-bit access (irq-gic-v3.c gic_write_irouter, writeq_relaxed):
 * both forms reach the same register.
 */
static void test_frame(void)
{
    QTestState *qts = start();
    const uint64_t r32 = GICD_IROUTER + 8 * 32;     /* 6100h */

    g_assert_cmphex(SD(GICD_IIDR), ==, 0x0001143b);
    g_assert_cmphex(SD(r32), ==, 0);
    g_assert_cmphex(SD(r32 + 4), ==, 0);
    SDW(r32, 0x0103);                               /* cluster 1, core 3 */
    g_assert_cmphex(SD(r32), ==, 0x0103);
    g_assert_cmphex(SD(r32 + 4), ==, 0);
    /* SPI 32 to Non-secure Group 1, then the 64-bit Non-secure access */
    SDW(GICD_IGROUPR + 4, 1);
    g_assert_cmphex(qtest_readq(qts, GICD + r32), ==, 0x0103);
    qtest_writeq(qts, GICD + r32, 0x0002);
    g_assert_cmphex(SD(r32), ==, 0x0002);
    g_assert_cmphex(SD(r32 + 4), ==, 0);
    qtest_quit(qts);
}

/*
 * GICD_IIDR 0001143Bh (GIC-500 r1p1: ProductID 0,
 * Variant 1, Revision 1, Implementer 43Bh) and GICD_TYPER 007B04FEh
 * (ITLinesNumber 1Eh, CPUNumber 7, SecurityExtn 1, MBIS 1, LPIS 1,
 * IDbits Fh, the rest 0), the same in both security views; the sheet's
 * "R/W" for them is a generator artifact (gic-and-routers.md): writes
 * from either view leave them unchanged.
 */
static void test_identity(void)
{
    QTestState *qts = start();
    uint32_t t;

    t = SD(GICD_TYPER);
    g_assert_cmphex(t, ==, 0x007b04fe);
    g_assert_cmphex(t & 0x1f, ==, 0x1e);            /* ITLinesNumber */
    g_assert_cmphex((t >> 5) & 7, ==, 7);           /* CPUNumber: 8 cores */
    g_assert_cmphex((t >> 10) & 1, ==, 1);          /* SecurityExtn */
    g_assert_cmphex((t >> 16) & 3, ==, 3);          /* MBIS, LPIS */
    g_assert_cmphex((t >> 19) & 0x1f, ==, 0xf);     /* IDbits: 16 */
    g_assert_cmphex(ND(GICD_TYPER), ==, 0x007b04fe);
    g_assert_cmphex(SD(GICD_IIDR), ==, 0x0001143b);
    g_assert_cmphex(ND(GICD_IIDR), ==, 0x0001143b);
    for (int k = 0; k < 2; k++) {
        uint32_t v = k ? 0 : 0xffffffff;

        SDW(GICD_TYPER, v);
        SDW(GICD_IIDR, v);
        NDW(GICD_TYPER, v);
        NDW(GICD_IIDR, v);
        g_assert_cmphex(SD(GICD_TYPER), ==, 0x007b04fe);
        g_assert_cmphex(SD(GICD_IIDR), ==, 0x0001143b);
    }
    qtest_quit(qts);
}

/*
 * 960 SPIs, INTID 32-991 (TRM 9.2.1.1.1, 9.2.1.2.2; TYPER
 * ITLinesNumber 1Eh): INTID 32 and 991 take enables and priorities,
 * 992-1023 have none (ISENABLER31, IPRIORITYR248 read 0, writes ignored).
 */
static void test_spi_range(void)
{
    QTestState *qts = start();

    SDW(W1(GICD_ISENABLER, 32), ~0u);
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 32)), ==, ~0u);
    SDW(W1(GICD_ISENABLER, 991), ~0u);
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 991)), ==, ~0u);
    SDW(W1(GICD_ISENABLER, 992), ~0u);
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 992)), ==, 0);
    SDW(W1(GICD_ICENABLER, 32), ~0u);
    SDW(W1(GICD_ICENABLER, 991), ~0u);
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 32)), ==, 0);
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 991)), ==, 0);
    /*
     * priorities: 988-991 in IPRIORITYR247, 992-995 would be IPRIORITYR248;
     * 32 priorities (TRM 9.2.1.1.1): the top five bits of each byte
     */
    SDW(GICD_IPRIORITYR + 988, ~0u);
    g_assert_cmphex(SD(GICD_IPRIORITYR + 988), ==, 0xf8f8f8f8);
    SDW(GICD_IPRIORITYR + 992, ~0u);
    g_assert_cmphex(SD(GICD_IPRIORITYR + 992), ==, 0);
    qtest_quit(qts);
}

/*
 * GICD_CTLR resets to 30h (bits 5 and 4, affinity routing for
 * both security states, set out of reset: no GICv2 compatibility, TRM
 * 9.2.1.1.2); they read as one and ignore writes; bits 30:7 and 3 are
 * unused (reserved); bits 2:0 are the group enables. The Non-secure view shows
 * ARE_NS in bit 4 and EnableGrp1A (the Secure bit 1) in bit 1, the only
 * bit it can write.
 */
static void test_ctlr(void)
{
    QTestState *qts = start();

    g_assert_cmphex(SD(GICD_CTLR), ==, 0x30);
    g_assert_cmphex(ND(GICD_CTLR), ==, 0x10);
    SDW(GICD_CTLR, 0);
    g_assert_cmphex(SD(GICD_CTLR), ==, 0x30);
    SDW(GICD_CTLR, 0x37);
    g_assert_cmphex(SD(GICD_CTLR), ==, 0x37);
    g_assert_cmphex(ND(GICD_CTLR), ==, 0x12);
    SDW(GICD_CTLR, 0x7fffff88);                     /* reserved bits only */
    g_assert_cmphex(SD(GICD_CTLR), ==, 0x30);
    NDW(GICD_CTLR, 0x37);
    g_assert_cmphex(SD(GICD_CTLR), ==, 0x32);
    NDW(GICD_CTLR, 0);
    g_assert_cmphex(SD(GICD_CTLR), ==, 0x30);
    qtest_quit(qts);
}

/*
 * no GICv2 compatibility (TRM 9.2.1.1.2), and sheet 124 has no
 * register at F00h: a GICv2-style GICD_SGIR write (target list core 0,
 * or "this core", SGI 1) makes no SGI pending on any core, while the
 * redistributor's GICR_ISPENDR0 does set SGI 1 (the SGIs live there).
 */
static void test_no_sgir(void)
{
    QTestState *qts = start();

    s_wr(qts, GICR_SGI(0) + GICR_ISPENDR0, 1u << 1);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & 0xffff, ==,
                    1u << 1);
    s_wr(qts, GICR_SGI(0) + GICR_ICPENDR0, 1u << 1);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & 0xffff, ==, 0);
    SDW(GICD_SGIR, 0x00010001);
    SDW(GICD_SGIR, 0x02000001);
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(s_rd(qts, GICR_SGI(n) + GICR_ISPENDR0) & 0xffff,
                        ==, 0);
    }
    qtest_quit(qts);
}

/*
 * per-SPI enable, pending and active in set/clear register pairs
 * (ISENABLER/ICENABLER, ISPENDR/ICPENDR, ISACTIVER/ICACTIVER 1-30), reset
 * 0: a 1 written to the set register sets the bit, to the clear register
 * clears it, both read the state, a 0 changes nothing. SPI 100: no source
 * drives it with the routers at reset.
 */
static void test_spi_state(void)
{
    static const struct { unsigned set, clr; } pair[] = {
        { GICD_ISENABLER, GICD_ICENABLER },
        { GICD_ISPENDR, GICD_ICPENDR },
        { GICD_ISACTIVER, GICD_ICACTIVER },
    };
    QTestState *qts = start();

    for (int p = 0; p < ARRAY_SIZE(pair); p++) {
        /* pending also shows a level input: checked for SPI 100's word */
        for (int w = 1; w <= 30 && pair[p].set != GICD_ISPENDR; w += 29) {
            g_assert_cmphex(SD(pair[p].set + 4 * w), ==, 0);
        }
        g_assert_cmphex(SD(W1(pair[p].set, 100)), ==, 0);
        SDW(W1(pair[p].set, 100), B1(100));
        g_assert_cmphex(SD(W1(pair[p].set, 100)), ==, B1(100));
        g_assert_cmphex(SD(W1(pair[p].clr, 100)), ==, B1(100));
        SDW(W1(pair[p].set, 100), 0);
        SDW(W1(pair[p].clr, 100), 0);
        g_assert_cmphex(SD(W1(pair[p].set, 100)), ==, B1(100));
        SDW(W1(pair[p].clr, 100), B1(100));
        g_assert_cmphex(SD(W1(pair[p].set, 100)), ==, 0);
        g_assert_cmphex(SD(W1(pair[p].clr, 100)), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * three groups (TRM 9.2.1.1.1) from GICD_IGROUPRn and
 * GICD_IGRPMODRn, reset 0: every SPI Group 0. IGROUPR 0 / IGRPMODR 0 is
 * Group 0, 1 / 0 Non-secure Group 1, 0 / 1 Secure Group 1; both registers
 * are Secure only (Non-secure reads 0, writes ignored), and a Non-secure
 * access reaches only the Non-secure Group 1 SPI (SPIs 100, 101, 102).
 */
static void test_groups(void)
{
    QTestState *qts = start();

    for (int w = 1; w <= 30; w += 29) {
        g_assert_cmphex(SD(GICD_IGROUPR + 4 * w), ==, 0);
        g_assert_cmphex(SD(GICD_IGRPMODR + 4 * w), ==, 0);
    }
    SDW(W1(GICD_IGROUPR, 101), B1(101));
    SDW(W1(GICD_IGRPMODR, 102), B1(102));
    g_assert_cmphex(SD(W1(GICD_IGROUPR, 101)), ==, B1(101));
    g_assert_cmphex(SD(W1(GICD_IGRPMODR, 102)), ==, B1(102));
    g_assert_cmphex(ND(W1(GICD_IGROUPR, 101)), ==, 0);
    g_assert_cmphex(ND(W1(GICD_IGRPMODR, 102)), ==, 0);
    NDW(W1(GICD_IGROUPR, 101), ~0u);
    NDW(W1(GICD_IGRPMODR, 102), ~0u);
    g_assert_cmphex(SD(W1(GICD_IGROUPR, 101)), ==, B1(101));
    g_assert_cmphex(SD(W1(GICD_IGRPMODR, 102)), ==, B1(102));
    NDW(W1(GICD_ISENABLER, 100), B1(100) | B1(101) | B1(102));
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 100)), ==, B1(101));
    g_assert_cmphex(ND(W1(GICD_ISENABLER, 100)), ==, B1(101));
    SDW(W1(GICD_ISENABLER, 100), B1(100) | B1(102));
    g_assert_cmphex(ND(W1(GICD_ISENABLER, 100)), ==, B1(101));
    NDW(W1(GICD_ICENABLER, 100), ~0u);
    g_assert_cmphex(SD(W1(GICD_ISENABLER, 100)), ==, B1(100) | B1(102));
    qtest_quit(qts);
}

static bool spi_pending_s(QTestState *qts, unsigned id)
{
    return SD(W1(GICD_ISPENDR, id)) & B1(id);
}

/*
 * SPIs are active-high level by default, rising edge when
 * programmed (TRM 9.2.1.2.2): GICD_ICFGR2-61 reset 0, the odd bit of each
 * two-bit field selects edge, the even bit reads 0. With SPI 544
 * (CMPEVENT_INTRTR0 output 0, its input 1 driven by qtest): level, the
 * pending state follows the input; edge, the rising edge latches pending
 * until GICD_ICPENDR clears it.
 */
static void test_icfgr(void)
{
    QTestState *qts = start();
    const unsigned f = GICD_ICFGR + 4 * (CMPEVT_SPI / 16);

    for (int n = 2; n <= 61; n += 59) {
        g_assert_cmphex(SD(GICD_ICFGR + 4 * n), ==, 0);
    }
    SDW(GICD_ICFGR + 4 * 6, ~0u);
    g_assert_cmphex(SD(GICD_ICFGR + 4 * 6), ==, 0xaaaaaaaa);
    SDW(GICD_ICFGR + 4 * 6, 0);
    g_assert_cmphex(SD(GICD_ICFGR + 4 * 6), ==, 0);

    qtest_writel(qts, CMPEVT_MUXCNTL(0), INT_ENABLE | 1);
    g_assert_false(spi_pending_s(qts, CMPEVT_SPI));
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 1, 1);
    g_assert_true(spi_pending_s(qts, CMPEVT_SPI));
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 1, 0);
    g_assert_false(spi_pending_s(qts, CMPEVT_SPI));
    /* rising edge: field 0 of ICFGR34 */
    SDW(f, 2u << (2 * (CMPEVT_SPI % 16)));
    g_assert_cmphex(SD(f), ==, 2u << (2 * (CMPEVT_SPI % 16)));
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 1, 1);
    g_assert_true(spi_pending_s(qts, CMPEVT_SPI));
    qtest_set_irq_in(qts, "/machine/soc/cmpevent-intr", NULL, 1, 0);
    g_assert_true(spi_pending_s(qts, CMPEVT_SPI));
    SDW(W1(GICD_ICPENDR, CMPEVT_SPI), B1(CMPEVT_SPI));
    g_assert_false(spi_pending_s(qts, CMPEVT_SPI));
    qtest_quit(qts);
}

/*
 * Non-secure access control per interrupt, two bits each
 * (GICD_NSACR0-61, reset 0, Secure only). For the Group 0 SPI 100
 * (NSACR6 bits 9:8): 0 keeps it from the Non-secure side, 1 lets it set
 * the pending state, 2 also clear it (Arm's NS_access encodings).
 */
static void test_nsacr(void)
{
    QTestState *qts = start();
    const unsigned n6 = GICD_NSACR + 4 * 6;

    for (int n = 2; n <= 61; n += 59) {
        g_assert_cmphex(SD(GICD_NSACR + 4 * n), ==, 0);
    }
    SDW(n6, 0x55555555);
    g_assert_cmphex(SD(n6), ==, 0x55555555);
    g_assert_cmphex(ND(n6), ==, 0);
    NDW(n6, 0);
    g_assert_cmphex(SD(n6), ==, 0x55555555);

    SDW(n6, 0);
    NDW(W1(GICD_ISPENDR, 100), B1(100));
    g_assert_false(spi_pending_s(qts, 100));
    SDW(n6, 1u << 8);
    NDW(W1(GICD_ISPENDR, 100), B1(100));
    g_assert_true(spi_pending_s(qts, 100));
    NDW(W1(GICD_ICPENDR, 100), B1(100));
    g_assert_true(spi_pending_s(qts, 100));
    SDW(n6, 2u << 8);
    NDW(W1(GICD_ICPENDR, 100), B1(100));
    g_assert_false(spi_pending_s(qts, 100));
    qtest_quit(qts);
}

/*
 * GICD_ITARGETSR8-247 are listed with reset 0; with affinity
 * routing always on (no GICv2 compatibility) they read 0 and ignore
 * writes, from either view.
 */
static void test_itargetsr(void)
{
    QTestState *qts = start();
    static const unsigned n[] = { 8, 100, 247 };

    for (int i = 0; i < ARRAY_SIZE(n); i++) {
        g_assert_cmphex(SD(GICD_ITARGETSR + 4 * n[i]), ==, 0);
        SDW(GICD_ITARGETSR + 4 * n[i], ~0u);
        NDW(GICD_ITARGETSR + 4 * n[i], ~0u);
        g_assert_cmphex(SD(GICD_ITARGETSR + 4 * n[i]), ==, 0);
        g_assert_cmphex(ND(GICD_ITARGETSR + 4 * n[i]), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * the distributor's entries for INTID 0-31 (IGROUPR0,
 * IGRPMODR0, NSACR0-1 listed in the sheet; enables, pending, active,
 * priority, configuration) read 0 and ignore writes: the SGIs and PPIs
 * live in each core's redistributor (TRM 9.2.1.2.1), whose registers the
 * writes leave alone and which take writes themselves.
 */
static void test_sgi_ppi_raz(void)
{
    static const unsigned off[] = {
        GICD_IGROUPR, GICD_ISENABLER, GICD_ISPENDR, GICD_ISACTIVER,
        GICD_IPRIORITYR, GICD_IPRIORITYR + 28, GICD_ICFGR, GICD_ICFGR + 4,
        GICD_IGRPMODR, GICD_NSACR, GICD_NSACR + 4,
    };
    QTestState *qts = start();
    uint32_t grp = s_rd(qts, GICR_SGI(0) + GICR_IGROUPR0);
    uint32_t en = s_rd(qts, GICR_SGI(0) + GICR_ISENABLER0);
    uint32_t pend = s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0);

    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        g_assert_cmphex(SD(off[i]), ==, 0);
        SDW(off[i], ~0u);
        g_assert_cmphex(SD(off[i]), ==, 0);
    }
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_IGROUPR0), ==, grp);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISENABLER0), ==, en);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0), ==, pend);
    s_wr(qts, GICR_SGI(0) + GICR_IGROUPR0, ~grp);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_IGROUPR0), ==, ~grp);
    qtest_quit(qts);
}

/*
 * Each A72 core's generic timers interrupt it through its
 * own PPIs (TRM Table 6-4 nCNTPSIRQ, nCNTHPIRQ, nCNTPNSIRQ, nCNTVIRQ; TI's
 * DT: PPI 13, 10, 14, 11 = INTID 29, 26, 30, 27). Core 0's timer with
 * CVAL 0 and IMASK 0 meets its condition at once: the level PPI shows
 * pending in core 0's redistributor (and not in core 1's) while the timer
 * is enabled, and no longer once it is disabled.
 */
static void test_a72_timer_ppis(void)
{
    static const struct { uint32_t en; unsigned intid; } t[] = {
        { 1u << 0, 29 },        /* CNTPS: secure EL1 physical, PPI 13 */
        { 1u << 1, 26 },        /* CNTHP: EL2 physical, PPI 10 */
        { 1u << 2, 30 },        /* CNTP: non-secure EL1 physical, PPI 14 */
        { 1u << 3, 27 },        /* CNTV: virtual, PPI 11 */
    };
    const uint32_t all = (1u << 26) | (1u << 27) | (1u << 29) | (1u << 30);
    QTestState *qts = start();

    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & all, ==, 0);
    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        stub_req(qts, OP_TIMERS, 0, t[i].en);
        g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & all, ==,
                        1u << t[i].intid);
        g_assert_cmphex(s_rd(qts, GICR_SGI(1) + GICR_ISPENDR0) & all, ==, 0);
        stub_req(qts, OP_TIMERS, 0, 0);
        g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & all, ==, 0);
    }
    qtest_quit(qts);
}

/*
 * The other per-core PPIs of TRM Table 6-4 at the INTIDs of
 * TI's DT (k3-j784s4-evm.dtb: pmu PPI 7, the GIC node's maintenance
 * interrupt PPI 9): nPMUIRQ, high while a PMU overflow flag with its
 * interrupt enabled is set and PMCR.E is 1 (Arm DDI 0487 D13, PMINTENSET),
 * is INTID 23 of the core's own redistributor; nVCPUMNTIRQ, the virtual
 * CPU interface's maintenance interrupt (ICH_HCR_EL2.En with UIE and no
 * valid list register: ICH_MISR_EL2.U), is INTID 25.
 */
static void test_a72_pmu_maint_ppis(void)
{
    const uint32_t ppis = (1u << 23) | (1u << 25);
    QTestState *qts = start();

    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & ppis, ==, 0);
    msr(qts, W_PMCR, 1);                            /* E */
    msr(qts, W_PMINTENSET, 1u << 31);               /* cycle counter */
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & ppis, ==, 0);
    msr(qts, W_PMOVSSET, 1u << 31);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & ppis, ==,
                    1u << 23);
    g_assert_cmphex(s_rd(qts, GICR_SGI(1) + GICR_ISPENDR0) & ppis, ==, 0);
    msr(qts, W_PMOVSCLR, 1u << 31);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & ppis, ==, 0);

    msr(qts, W_ICH_HCR, 0x3);                       /* En, UIE */
    g_assert_cmphex(mrs(qts, R_ICH_MISR), ==, 0x2); /* U */
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & ppis, ==,
                    1u << 25);
    g_assert_cmphex(s_rd(qts, GICR_SGI(1) + GICR_ISPENDR0) & ppis, ==, 0);
    msr(qts, W_ICH_HCR, 0);
    g_assert_cmphex(s_rd(qts, GICR_SGI(0) + GICR_ISPENDR0) & ppis, ==, 0);
    qtest_quit(qts);
}

static uint32_t sgi_pending(QTestState *qts, int n)
{
    return s_rd(qts, GICR_SGI(n) + GICR_ISPENDR0) & 0xffff;
}

/*
 * SGIs from the system registers (TRM 9.2.1.2.2: "SGIs can be sent
 * using ... Arm system
 * registers"; the register fields are Arm's, IHI 0069 ICC_SGI0R_EL1):
 * core 0 at EL3 sends SGIs through ICC_SGI0R_EL1 to the cores its
 * target list names in the Aff1 cluster it gives (cluster 0 core 0;
 * cluster 1 cores 1 and 2 = cores 5 and 6), with IRM 1 to every core but
 * itself; each lands pending in that core's own redistributor. Group:
 * from the Secure state ICC_SGI0R_EL1 sends Group 0, ICC_SGI1R_EL1
 * Secure Group 1 and ICC_ASGI1R_EL1 Non-secure Group 1, each taken only
 * by an SGI configured in that group (GICR_IGROUPR0, GICR_IGRPMODR0).
 */
static void test_sgi_send(void)
{
    QTestState *qts = start();

    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(sgi_pending(qts, n), ==, 0);
    }
    msr(qts, W_SGI0R, (1ULL << 24) | 0x1);
    msr(qts, W_SGI0R, (2ULL << 24) | (1ULL << 16) | 0x6);
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(sgi_pending(qts, n), ==,
                        n == 0 ? 1u << 1 : n == 5 || n == 6 ? 1u << 2 : 0);
    }
    msr(qts, W_SGI0R, (3ULL << 24) | (1ULL << 40));
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(sgi_pending(qts, n), ==,
                        n == 0 ? 1u << 1 :
                        (1u << 3) | (n == 5 || n == 6 ? 1u << 2 : 0));
        s_wr(qts, GICR_SGI(n) + GICR_ICPENDR0, 0xffff);
        g_assert_cmphex(sgi_pending(qts, n), ==, 0);
    }

    /* core 1: SGI 4 Secure Group 1, SGI 5 Non-secure Group 1 */
    s_wr(qts, GICR_SGI(1) + GICR_IGRPMODR0, 1u << 4);
    s_wr(qts, GICR_SGI(1) + GICR_IGROUPR0, 1u << 5);
    msr(qts, W_ASGI1R, (4ULL << 24) | 0x2);
    msr(qts, W_SGI1R, (5ULL << 24) | 0x2);
    msr(qts, W_SGI0R, (5ULL << 24) | 0x2);
    g_assert_cmphex(sgi_pending(qts, 1), ==, 0);
    msr(qts, W_SGI1R, (4ULL << 24) | 0x2);
    g_assert_cmphex(sgi_pending(qts, 1), ==, 1u << 4);
    msr(qts, W_ASGI1R, (5ULL << 24) | 0x2);
    g_assert_cmphex(sgi_pending(qts, 1), ==, (1u << 4) | (1u << 5));
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(sgi_pending(qts, n) & ~0x30u, ==, 0);
        if (n != 1) {
            g_assert_cmphex(sgi_pending(qts, n), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* GICD group enables, core 0 awake, its SGI @id enabled at priority @prio */
static void cpuif_setup(QTestState *qts, int id, uint8_t prio)
{
    const uint64_t pri = GICR_SGI(0) + GICR_IPRIORITYR + (id & ~3);

    SDW(GICD_CTLR, 0x37);       /* EnableGrp0, Grp1NS, Grp1S; ARE */
    s_wr(qts, GICR_RD(0) + GICR_WAKER, 0);
    s_wr(qts, pri, (s_rd(qts, pri) & ~(0xffu << 8 * (id & 3))) |
                   (uint32_t)prio << 8 * (id & 3));
    s_wr(qts, GICR_SGI(0) + GICR_ISENABLER0, 1u << id);
}

/*
 * The physical CPU interface (TRM 6.2.2.4.1: the A72 gets IRQ
 * and FIQ from the GIC-500; Arm IHI 0069 for the ICC_* registers), on
 * core 0 at EL3 with a Group 0 SGI 1 at priority 80h: pending, it is
 * signalled as FIQ (ISR_EL1.F) and ICC_HPPIR0_EL1 names it; the priority
 * mask ICC_PMR_EL1 = 80h holds it back (no FIQ, ICC_IAR0_EL1 gives 1023,
 * still pending), 88h lets it through; ICC_IAR0_EL1 acknowledges it
 * (active, not pending, running priority 80h, no FIQ); ICC_EOIR0_EL1 ends
 * it (inactive, idle priority FFh).
 */
static void test_cpuif_fiq(void)
{
    const uint64_t sgi0 = GICR_SGI(0);
    QTestState *qts = start();

    cpuif_setup(qts, 1, 0x80);
    msr(qts, W_PMR, 0xf8);
    msr(qts, W_IGRPEN0, 1);
    g_assert_cmphex(mrs(qts, R_ISR) & ISR_AIF, ==, 0);
    msr(qts, W_SGI0R, (1ULL << 24) | 0x1);
    g_assert_cmphex(mrs(qts, R_ISR) & ISR_AIF, ==, ISR_F);
    g_assert_cmphex(mrs(qts, R_HPPIR0), ==, 1);

    msr(qts, W_PMR, 0x80);
    g_assert_cmphex(mrs(qts, R_PMR), ==, 0x80);
    g_assert_cmphex(mrs(qts, R_ISR) & ISR_AIF, ==, 0);
    g_assert_cmphex(mrs(qts, R_IAR0), ==, 1023);
    g_assert_cmphex(sgi_pending(qts, 0), ==, 1u << 1);
    msr(qts, W_PMR, 0x88);
    g_assert_cmphex(mrs(qts, R_ISR) & ISR_AIF, ==, ISR_F);

    g_assert_cmphex(mrs(qts, R_IAR0), ==, 1);
    g_assert_cmphex(s_rd(qts, sgi0 + GICR_ISACTIVER0) & 0xffff, ==, 1u << 1);
    g_assert_cmphex(sgi_pending(qts, 0), ==, 0);
    g_assert_cmphex(mrs(qts, R_RPR), ==, 0x80);
    g_assert_cmphex(mrs(qts, R_ISR) & ISR_AIF, ==, 0);
    msr(qts, W_EOIR0, 1);
    g_assert_cmphex(s_rd(qts, sgi0 + GICR_ISACTIVER0) & 0xffff, ==, 0);
    g_assert_cmphex(mrs(qts, R_RPR), ==, 0xff);
    qtest_quit(qts);
}

/*
 * SGIs at Non-secure EL1 (Linux's view): a Non-secure Group 1 SGI 6
 * (sent by ICC_ASGI1R_EL1) is signalled as IRQ (ISR_EL1.I), a Group 0
 * one as FIQ; ICC_IAR1_EL1 acknowledges SGI 6 and ICC_EOIR1_EL1 ends it
 * (neither pending nor active after); acknowledged without the EOI it
 * stays active.
 */
static void test_cpuif_irq_ns(void)
{
    const uint64_t sgi0 = GICR_SGI(0);
    QTestState *qts = start();
    uint32_t iar = 0;

    cpuif_setup(qts, 6, 0x80);
    cpuif_setup(qts, 1, 0x80);
    s_wr(qts, sgi0 + GICR_IGROUPR0, 1u << 6);
    msr(qts, W_PMR, 0xf8);
    msr(qts, W_IGRPEN0, 1);
    msr(qts, W_IGRPEN1_EL3, 0x3);       /* EnableGrp1NS, EnableGrp1S */
    msr(qts, W_HCR_EL2, HCR_RW);
    g_assert_cmphex(probe(qts, 0, NULL) & ISR_AIF, ==, 0);

    msr(qts, W_SGI0R, (1ULL << 24) | 0x1);
    g_assert_cmphex(probe(qts, 0, NULL) & ISR_AIF, ==, ISR_F);
    s_wr(qts, sgi0 + GICR_ICPENDR0, 1u << 1);

    msr(qts, W_ASGI1R, (6ULL << 24) | 0x1);
    g_assert_cmphex(sgi_pending(qts, 0), ==, 1u << 6);
    g_assert_cmphex(probe(qts, PROBE_G1, &iar) & ISR_AIF, ==, ISR_I);
    g_assert_cmpuint(iar, ==, 6);
    g_assert_cmphex(sgi_pending(qts, 0), ==, 0);
    g_assert_cmphex(s_rd(qts, sgi0 + GICR_ISACTIVER0) & 0xffff, ==, 0);
    g_assert_cmphex(probe(qts, 0, NULL) & ISR_AIF, ==, 0);

    msr(qts, W_ASGI1R, (6ULL << 24) | 0x1);
    g_assert_cmphex(probe(qts, PROBE_G1 | PROBE_NO_EOI, &iar) & ISR_AIF, ==,
                    ISR_I);
    g_assert_cmpuint(iar, ==, 6);
    g_assert_cmphex(s_rd(qts, sgi0 + GICR_ISACTIVER0) & 0xffff, ==, 1u << 6);
    qtest_quit(qts);
}

/*
 * VIRQ and VFIQ (TRM 6.2.2.4.1; the A72's GICv3 virtual CPU
 * interface, Arm IHI 0069 ICH_LR<n>_EL2): with HCR_EL2.IMO/FMO set and
 * ICH_HCR_EL2.En, a pending Group 1 list register entry (vINTID 42,
 * priority 80h, under ICH_VMCR_EL2 VPMR F8h with both virtual groups
 * enabled) is a virtual IRQ at Non-secure EL1 (ISR_EL1.I there),
 * acknowledged through ICC_IAR1_EL1 (vINTID 42) and ended through
 * ICC_EOIR1_EL1 (the entry's state back to invalid); a Group 0 entry
 * (vINTID 43) is a virtual FIQ, acknowledged through ICC_IAR0_EL1
 * (state active). The physical side is masked (ICC_PMR_EL1 0).
 */
static void test_cpuif_virtual(void)
{
    const uint64_t pend = 1ULL << 62, grp1 = 1ULL << 60, pri = 0x80ULL << 48;
    QTestState *qts = start();
    uint32_t iar = 0;

    msr(qts, W_PMR, 0);
    msr(qts, W_HCR_EL2, HCR_RW | HCR_IMO | HCR_FMO);
    msr(qts, W_ICH_VMCR, 0xf8000003);       /* VPMR F8h, VENG1, VENG0 */
    msr(qts, W_ICH_HCR, 1);                 /* En */
    g_assert_cmphex(probe(qts, 0, NULL) & ISR_AIF, ==, 0);

    msr(qts, W_ICH_LR0, pend | grp1 | pri | 42);
    g_assert_cmphex(probe(qts, PROBE_G1, &iar) & ISR_AIF, ==, ISR_I);
    g_assert_cmpuint(iar, ==, 42);
    g_assert_cmphex(mrs(qts, R_ICH_LR0) >> 62, ==, 0);

    msr(qts, W_ICH_LR0, pend | pri | 43);
    g_assert_cmphex(probe(qts, PROBE_G0 | PROBE_NO_EOI, &iar) & ISR_AIF, ==,
                    ISR_F);
    g_assert_cmpuint(iar, ==, 43);
    g_assert_cmphex(mrs(qts, R_ICH_LR0) >> 62, ==, 2);
    qtest_quit(qts);
}

static void its_cmd(QTestState *qts, int *slot, uint64_t d0, uint64_t d1,
                    uint64_t d2)
{
    uint64_t at = ITS_CMDQ + *slot * 32;

    qtest_writeq(qts, at, d0);
    qtest_writeq(qts, at + 8, d1);
    qtest_writeq(qts, at + 16, d2);
    qtest_writeq(qts, at + 24, 0);
    (*slot)++;
    qtest_writeq(qts, GITS + GITS_CWRITER, *slot * 32);
    g_assert_cmphex(qtest_readq(qts, GITS + GITS_CREADR), ==, *slot * 32);
}

/* send events @first..@last of DeviceID 0 through the TRANSLATER window */
static void its_send(QTestState *qts, int first, int last)
{
    for (int e = first; e <= last; e++) {
        qtest_writel(qts, SOC_TRANSLATER, e);
    }
}

/*
 * "The GIC keeps a small 64-entries cache on-board" for LPIs
 * (TRM 9.2.1.2.2), seen through the GIC-500's cache statistics
 * (GITS_TRKCTLR bit 0 Cache count reset, GITS_TRKICR / GITS_TRKLCR hits
 * 31:16, misses 15:0: Arm DDI 0516E 3.14; sheet 124 lists the registers).
 * DeviceID 0's events 0-64 map to LPIs 8192-8256 on core 0: 64 different
 * LPIs miss once and then all hit (they fit); a 65th evicts one, so a
 * third pass over the first 64 misses at least once (which one goes is
 * the replacement policy, not tested).
 */
static void test_lpi_cache(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t icr, lcr;
    int slot = 0;

    qtest_writeq(qts, GICR_RD(0) + GICR_PROPBASER, LPI_PROP | (14 - 1));
    qtest_writeq(qts, GICR_RD(0) + GICR_PENDBASER, LPI_PEND);
    for (int e = 0; e <= 64; e++) {
        qtest_writeb(qts, LPI_PROP + e, 0xa1);
    }
    qtest_writel(qts, GICR_RD(0) + GICR_CTLR, 1);   /* EnableLPIs */
    qtest_writeq(qts, GITS + GITS_BASER0,
                 qtest_readq(qts, GITS + GITS_BASER0) |
                 (1ULL << 63) | ITS_DEVT);
    qtest_writeq(qts, GITS + GITS_CBASER, (1ULL << 63) | ITS_CMDQ);
    qtest_writeq(qts, GITS + GITS_CWRITER, 0);
    qtest_writel(qts, GITS + GITS_CTLR, 1);
    its_cmd(qts, &slot, 0x08, 7 - 1, (1ULL << 63) | ITS_ITT);  /* MAPD */
    its_cmd(qts, &slot, 0x09, 0, (1ULL << 63) | 0);            /* MAPC */
    for (int e = 0; e <= 64; e++) {                             /* MAPTI */
        its_cmd(qts, &slot, 0x0a, e | ((8192ULL + e) << 32), 0);
    }

    qtest_writel(qts, GITS + GITS_TRKCTLR, 1);
    g_assert_cmphex(qtest_readl(qts, GITS + GITS_TRKLCR), ==, 0);
    its_send(qts, 0, 63);
    g_assert_cmphex(qtest_readl(qts, GITS + GITS_TRKLCR), ==, 0x00000040);
    g_assert_cmphex(qtest_readl(qts, GITS + GITS_TRKICR), ==, 0x00000040);
    its_send(qts, 0, 63);
    g_assert_cmphex(qtest_readl(qts, GITS + GITS_TRKLCR), ==, 0x00400040);
    g_assert_cmphex(qtest_readl(qts, GITS + GITS_TRKICR), ==, 0x00400040);
    its_send(qts, 64, 64);
    g_assert_cmphex(qtest_readl(qts, GITS + GITS_TRKLCR), ==, 0x00400041);
    its_send(qts, 0, 63);
    lcr = qtest_readl(qts, GITS + GITS_TRKLCR);
    icr = qtest_readl(qts, GITS + GITS_TRKICR);
    for (int k = 0; k < 2; k++) {
        uint32_t v = k ? icr : lcr;

        g_assert_cmpuint((v >> 16) + (v & 0xffff), ==, 0x40 + 0x41 + 0x40);
        g_assert_cmpuint(v & 0xffff, >, 0x41);
    }
    g_assert_cmphex(qtest_readb(qts, LPI_PEND + 8192 / 8), ==, 0xff);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-gic-behav-XXXXXX", &stub_path, &err);
    g_assert_no_error(err);
    g_assert(write(fd, stub_code, sizeof(stub_code)) == sizeof(stub_code));
    close(fd);

    qtest_add_func("/j784s4-gic-behav/gicd/frame", test_frame);
    qtest_add_func("/j784s4-gic-behav/gicd/identity", test_identity);
    qtest_add_func("/j784s4-gic-behav/gicd/spi-range", test_spi_range);
    qtest_add_func("/j784s4-gic-behav/gicd/ctlr", test_ctlr);
    qtest_add_func("/j784s4-gic-behav/gicd/no-sgir", test_no_sgir);
    qtest_add_func("/j784s4-gic-behav/gicd/spi-state", test_spi_state);
    qtest_add_func("/j784s4-gic-behav/gicd/groups", test_groups);
    qtest_add_func("/j784s4-gic-behav/gicd/icfgr", test_icfgr);
    qtest_add_func("/j784s4-gic-behav/gicd/nsacr", test_nsacr);
    qtest_add_func("/j784s4-gic-behav/gicd/itargetsr", test_itargetsr);
    qtest_add_func("/j784s4-gic-behav/gicd/sgi-ppi-raz", test_sgi_ppi_raz);
    qtest_add_func("/j784s4-gic-behav/a72/timer-ppis", test_a72_timer_ppis);
    qtest_add_func("/j784s4-gic-behav/a72/pmu-maint-ppis",
                   test_a72_pmu_maint_ppis);
    qtest_add_func("/j784s4-gic-behav/cpuif/sgi-send", test_sgi_send);
    qtest_add_func("/j784s4-gic-behav/cpuif/fiq-ack-eoi-pmr", test_cpuif_fiq);
    qtest_add_func("/j784s4-gic-behav/cpuif/irq-ns", test_cpuif_irq_ns);
    qtest_add_func("/j784s4-gic-behav/cpuif/virq-vfiq", test_cpuif_virtual);
    qtest_add_func("/j784s4-gic-behav/its/lpi-cache-64", test_lpi_cache);
    ret = g_test_run();
    unlink(stub_path);
    g_free(stub_path);
    return ret;
}
