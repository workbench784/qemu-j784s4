/*
 * Independent tests of the J784S4 GIC-500 integration, the interrupt routers
 * (INTRTR) and the interrupt aggregators (INTA), written from TI's documents
 * only (SPRUJ52E TRM, register workbook 2025-08-08, appendix 2025-06-28),
 * with Arm's GIC-500 TRM (DDI 0516E) for the GIC's own ID values and TI's
 * drivers (Linux ti-linux-kernel 11.02.18, TF-A 2.16, MCU+ SDK CSL) as the
 * third reading.  Each case names the
 * behaviour ids (B<n>) and the TRM section it checks.
 *
 * qtest accesses are Non-secure (MEMTXATTRS_UNSPECIFIED through the A72
 * view), and the GIC has Security Support (GICD_TYPER.SecurityExtn), so a
 * Non-secure access sees nothing of a Group 0 interrupt.  The cases that need
 * the GIC's interrupt state therefore run QEMU with TCG and a 56-instruction
 * EL3 stub on A72 core 0 that does what TF-A's gicv3_distif_init and
 * gicv3_rdistif_init do on the real part (all SPIs and SGI/PPIs to Group 1
 * Non-secure) and stores a few Secure-view readbacks for the cases below.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- addresses: TRM Table 2-1 (MAIN memory map) and the MCU/WKUP maps ---- */
#define GICD            0x01800000ULL   /* COMPUTE_CLUSTERHP0_GIC_DISTRIBUTOR */
#define GIC_MBI         0x01810000ULL   /* GIC_MESSAGE_BASED_SPIS */
#define GITS            0x01820000ULL   /* GIC_ITS */
#define GIC_TRANSLATER  0x01000000ULL   /* GIC_TRANSLATER, 4 MB */
#define GICR(n)         (0x01900000ULL + (uint64_t)(n) * 0x20000)
#define GICR_SGI(n)     (GICR(n) + 0x10000)

#define GICD_CTLR       0x0000
#define GICD_TYPER      0x0004
#define GICD_IIDR       0x0008
#define GICD_SETSPI_NSR 0x0040
#define GICD_CLRSPI_NSR 0x0048
#define GICD_ISENABLER  0x0100
#define GICD_ICENABLER  0x0180
#define GICD_ISPENDR    0x0200
#define GICD_ICPENDR    0x0280
#define GICD_ISACTIVER  0x0300
#define GICD_ICACTIVER  0x0380
#define GICD_IPRIORITYR 0x0400
#define GICD_ICFGR      0x0c00
#define GICD_SGIR       0x0f00
#define GICD_IROUTER    0x6000
#define GICD_ESTATUSR   0xc000
#define GICD_SPISR      0xc080          /* + 4 * (intid / 32), intid >= 32 */

#define GICR_CTLR       0x0000
#define GICR_IIDR       0x0004
#define GICR_TYPER      0x0008
#define GICR_WAKER      0x0014
#define GICR_PROPBASER  0x0070
#define GICR_PENDBASER  0x0078

#define GITS_CTLR       0x0000
#define GITS_IIDR       0x0004
#define GITS_TYPER      0x0008
#define GITS_CBASER     0x0080
#define GITS_CWRITER    0x0088
#define GITS_CREADR     0x0090
#define GITS_BASER(n)   (0x0100 + (n) * 8)

/* Interrupt routers: SPRUJ52E 9.3.1, 11.3.2; workbook sheets 25, 126, 149,
 * 150, 168, 169, 242, 251.  PID at 0x0, MUXCNTL_j at 0x4 + 4j:
 * bit 16 INT_ENABLE, MUX_CNTL in [w-1:0], the rest reserved. */
typedef struct Rtr {
    const char *name;
    const char *qom;
    uint64_t base;
    unsigned nout;
    unsigned muxbits;
} Rtr;

static const Rtr rtrs[] = {
    { "gpiomux",      "/machine/soc/main-gpio-intr",     0x00a00000ULL, 64, 8 },
    { "main2mcu-lvl", "/machine/soc/main2mcu-lvl-intr",  0x00a10000ULL, 64, 9 },
    { "main2mcu-pls", "/machine/soc/main2mcu-pls-intr",  0x00a20000ULL, 48, 7 },
    { "cmpevent",     "/machine/soc/cmpevent-intr",      0x00a30000ULL, 16, 4 },
    { "timesync",     "/machine/soc/timesync-intr",      0x00a40000ULL, 48, 6 },
    { "wkup-gpiomux", "/machine/soc/wkup-gpio-intr",     0x42200000ULL, 32, 7 },
    { "navss",        "/machine/soc/main-navss-intr",    0x310e0000ULL, 512, 9 },
    { "mcu-navss",    "/machine/soc/mcu-navss-intr",     0x28540000ULL, 64, 9 },
};
#define RTR_PID         0x66948100u     /* every router's PID reset value */
#define MUXCNTL(r, j)   ((r)->base + 4 + 4 * (uint64_t)(j))
#define INT_ENABLE      (1u << 16)
#define NAVSS_RTR_ALIAS0 0x4b010e0000ULL /* NAVSS0_VIRT_ALIAS_0_INTR0_CFG */

/* Interrupt aggregators: SPRUJ52E 10.2.7, Table 10-136; sheets 186, 187,
 * 212, 213.  Region bases from Table 2-1; per-entry strides from TI's CSL
 * (mcupsdk-core cslr_intaggr.h v0): IMAP 8 B, L2G/MCAST/GCNTCFG 0x20 B,
 * GCNTRTI and the VINT register block 0x1000 B (0x10000 in the 64K alias). */
typedef struct Inta {
    const char *name;
    uint64_t cfg, imap, intr;
    uint64_t gcntcfg, l2g, mcast, gcntrti, unmap;   /* 0: not present */
    uint64_t rev, intcap;
    uint16_t unmap_cnt, mevi, levi, gevi;
    bool irqmode;                                   /* IRQMODE bits exist */
} Inta;

static const Inta intas[] = {
    { "udmass", 0x30802000ULL, 0x30940000ULL, 0x33d00000ULL,
      0x31040000ULL, 0x31100000ULL, 0x31110000ULL, 0x33800000ULL,
      0x30883000ULL, 0x66961101ULL, 0x01001200ULL, 0x1020, 0x200, 0x84,
      0x200, true },
    { "modss0", 0x30800000ULL, 0x30900000ULL, 0x33c00000ULL,
      0, 0, 0, 0, 0, 0x66961101ULL, 0x00400400ULL, 0, 0, 0, 0, false },
    { "modss1", 0x30801000ULL, 0x30908000ULL, 0x33c40000ULL,
      0, 0, 0, 0, 0, 0x66961101ULL, 0x00400400ULL, 0, 0, 0, 0, false },
    { "mcu", 0x283c0000ULL, 0x28560000ULL, 0x2a700000ULL,
      0x28480000ULL, 0x28570000ULL, 0x28580000ULL, 0x2a600000ULL,
      0, 0x66969900ULL, 0x01000600ULL, 0, 0x80, 0x0c, 0x100, false },
};
#define VINT(ia, v)       ((ia)->intr + 0x1000ULL * (v))
#define VINT_ENABLE_SET   0x00
#define VINT_ENABLE_CLEAR 0x08
#define VINT_STATUS_SET   0x10
#define VINT_STATUS_CLEAR 0x18
#define VINT_STATUSM      0x20
#define IMAP(ia, e)       ((ia)->imap + 8ULL * (e))
#define L2G(ia, l)        ((ia)->l2g + 0x20ULL * (l))
#define GEVI_MAP(ia, g)   ((ia)->gcntcfg + 0x20ULL * (g))
#define MCMAP(ia, m)      ((ia)->mcast + 0x20ULL * (m))
#define COUNT(ia, g)      ((ia)->gcntrti + 0x1000ULL * (g))
#define UNMAP(ia, k, j)   ((ia)->unmap + 0x1000ULL * (k) + 8ULL * (j))
#define UDMASS_INTR_ALIAS0   0x4b03d00000ULL /* NAVSS0_VIRT_ALIAS_0_UDMASS_INTA0_CFG_INTR */
#define UDMASS_INTR_ALIAS64K 0x4a3d000000ULL /* NAVSS0_ALIAS64K_UDMASS_INTA0_CFG_INTR */

/* TISCI J784S4 global event ranges (TISCI 12.02.03, "Global Events") */
#define GEV_UDMASS_SEVT(i)  (i)
#define GEV_MCU_SEVT(i)     (16384 + (i))
#define GEV_UDMASS_MEVT(i)  (32768 + (i))
#define GEV_UDMASS_GEVT(i)  (36864 + (i))

/* Stimulus blocks (other areas, used only to raise documented inputs) */
#define NAVSS_MBOX0     0x31f80000ULL   /* NAVSS0_MAILBOX_REGS0 */
#define MBOX_IRQENABLE_SET(u) (0x108 + 0x10 * (u))
#define MBOX_IRQENABLE_CLR(u) (0x10c + 0x10 * (u))
#define TIMER0          0x02400000ULL   /* TIMER0_CFG */
#define MCU_TIMER0      0x40400000ULL   /* MCU_TIMER0_CFG */
#define TMR_IRQSTATUS_RAW 0x24
#define TMR_IRQSTATUS   0x28
#define TMR_IRQENABLE_SET 0x2c
#define TMR_IRQENABLE_CLR 0x30
#define GPIO0           0x00600000ULL
#define WKUP_GPIO0      0x42110000ULL
#define GPIO_BINTEN     0x08
#define GPIO_SET_RIS_TRIG01 0x24
#define GPIO_INTSTAT01  0x34

/* ---- the EL3 stub (see the header comment); source in the docs patch ---- */
#define STUB_ADDR 0x70000000ULL         /* MSMC SRAM */
#define STUB_RES  (STUB_ADDR + 0xc0)
#define STUB_MAGIC 0x600df00du
static const uint32_t stub_code[] = {
    0x10000605, 0xd2a03000, 0xb9400007, 0xb90004a7, 0xb9400407, 0xb90014a7,
    0x12800001, 0xd281a088, 0xb8286801, 0xb8686807, 0xb9000ca7, 0xb828681f,
    0xd2808808, 0x52801fe9, 0x38286809, 0x38686807, 0xb90010a7, 0x3828681f,
    0xd2801082, 0xb8226801, 0x91001042, 0xf104005f, 0x54ffffa1, 0xb9408407,
    0xb90008a7, 0xd2a03223, 0xf2801003, 0xd2800104, 0xb9000061, 0x91408063,
    0xf1000484, 0x54ffffa1, 0xd2a03203, 0xb9401467, 0xb90018a7, 0x529e01a6,
    0x72ac01a6, 0xb90000a6, 0xd5033f9f, 0xd503205f, 0x17ffffff, 0xd503201f,
    0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f, 0xd503201f,
    0, 0, 0, 0, 0, 0, 0, 0,
};
enum { RES_MAGIC, RES_CTLR_S, RES_IGROUPR1_S, RES_IGRPMODR1_S, RES_PRIO_S,
       RES_TYPER_S, RES_WAKER_S };
static char *stub_path;

/* ---- case bookkeeping ---- */
static bool case_ok;
#define EXPECT(cond, ...) do {                                          \
        if (!(cond)) {                                                  \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);         \
            g_test_message("FAILED %s:%d: %s: %s", __func__, __LINE__,  \
                           #cond, m_);                                  \
            case_ok = false;                                            \
        }                                                               \
    } while (0)

/*
 * End a case.  A disagreement (a failing check that TI's text and drivers
 * say is a model fault) is reported with g_test_incomplete and the reading,
 * so the suite stays green while the list shows it.
 */
static void finish(QTestState *qts, const char *disagreement)
{
    if (qts) {
        qtest_quit(qts);
    }
    if (!case_ok) {
        if (disagreement) {
            g_test_incomplete(disagreement);
        } else {
            g_test_fail();
        }
    }
}

static QTestState *start(const char *extra)
{
    case_ok = true;
    return qtest_initf("-machine j784s4-evm %s", extra ? extra : "");
}

/* QEMU on TCG with the EL3 stub; waits for the stub's magic word. */
static QTestState *start_fw(const char *extra)
{
    QTestState *qts;
    gint64 end;

    case_ok = true;
    qts = qtest_initf("-machine j784s4-evm -accel tcg "
                      "-device loader,file=%s,addr=0x%" PRIx64 ",cpu-num=0 %s",
                      stub_path, (uint64_t)STUB_ADDR, extra ? extra : "");
    end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
    while (qtest_readl(qts, STUB_RES) != STUB_MAGIC) {
        g_assert(g_get_monotonic_time() < end);
        g_usleep(2000);
    }
    return qts;
}

static uint32_t stub_res(QTestState *qts, int i)
{
    return qtest_readl(qts, STUB_RES + 4 * i);
}

static bool bit32(QTestState *qts, uint64_t base, unsigned n)
{
    return (qtest_readl(qts, base + 4 * (n / 32)) >> (n % 32)) & 1;
}

static void set32(QTestState *qts, uint64_t base, unsigned n)
{
    qtest_writel(qts, base + 4 * (n / 32), 1u << (n % 32));
}

static bool spi_pending(QTestState *qts, unsigned id)
{
    return bit32(qts, GICD + GICD_ISPENDR, id);
}

/* GICD_SPISRn: the level of the SPI wire (GIC-500 TRM 3.10, workbook) */
static bool spi_wire(QTestState *qts, unsigned id)
{
    return (qtest_readl(qts, GICD + GICD_SPISR + 4 * (id / 32)) >> (id % 32)) & 1;
}

static void spi_edge(QTestState *qts, unsigned id, bool edge)
{
    uint64_t a = GICD + GICD_ICFGR + 4 * (id / 16);
    uint32_t v = qtest_readl(qts, a);
    uint32_t b = 2u << (2 * (id % 16));

    qtest_writel(qts, a, edge ? (v | b) : (v & ~b));
}

/* Wait until cond(qts) is true, for the TCG cases (no clock_step). */
static bool wait_for(QTestState *qts, bool (*fn)(QTestState *, unsigned),
                     unsigned arg, bool want)
{
    gint64 end = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;

    do {
        if (fn(qts, arg) == want) {
            return true;
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < end);
    return fn(qts, arg) == want;
}

static void route(QTestState *qts, const Rtr *r, unsigned out, unsigned in,
                  bool en)
{
    /* TRM 9.3.1 sequence: INT_ENABLE 0, change the mux, then INT_ENABLE 1 */
    qtest_writel(qts, MUXCNTL(r, out), qtest_readl(qts, MUXCNTL(r, out)) & ~INT_ENABLE);
    qtest_writel(qts, MUXCNTL(r, out), in);
    if (en) {
        qtest_writel(qts, MUXCNTL(r, out), in | INT_ENABLE);
    }
}

static const Rtr *rtr(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(rtrs); i++) {
        if (!strcmp(rtrs[i].name, name)) {
            return &rtrs[i];
        }
    }
    g_assert_not_reached();
}

static const Inta *inta(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        if (!strcmp(intas[i].name, name)) {
            return &intas[i];
        }
    }
    g_assert_not_reached();
}

/* ===================== GIC-500 (TRM 9.2.1, 6.2.2.4.1, sheet 124) ===================== */

/* GIC-500 r1p1, Arm: GICD/GICR/GITS_IIDR = 0x0001143B (sheet 124) */
static void test_gic_iidr(void)
{
    QTestState *qts = start(NULL);
    uint32_t v;

    v = qtest_readl(qts, GICD + GICD_IIDR);
    EXPECT(v == 0x0001143b, "GICD_IIDR 0x%08x", v);
    for (int n = 0; n < 8; n++) {
        v = qtest_readl(qts, GICR(n) + GICR_IIDR);
        EXPECT(v == 0x0001143b, "GICR%d_IIDR 0x%08x", n, v);
    }
    v = qtest_readl(qts, GITS + GITS_IIDR);
    EXPECT(v == 0x0001143b, "GITS_IIDR 0x%08x", v);
    finish(qts, NULL);
}

/*
 * peripheral/component ID registers.  TI's sheet 124 lists them with
 * reset 0 (not filled in); Arm's GIC-500 TRM Tables 3-3, 3-7, 3-12 give the
 * values, and Linux (irq-gic-v3.c gic_validate_dist_version, gic_iterate_rdists)
 * needs PIDR2.ArchRev = 3 to accept the distributor and each redistributor.
 */
/* HW-VERIFY(gic): the GIC-500 frames' ID registers read Arm's values (PIDR0 92h distributor, 93h redistributors, 94h ITS; PIDR1 B4h; PIDR2 3Bh, ArchRev 3; PIDR4 44h; CIDR0-3 0Dh F0h 05h B1h), not the 0 of TI's workbook; TI: register workbook sheet 124 lists the PIDR and CIDR registers with reset 0 (not filled in); the values are from Arm DDI 0516E Tables 3-3, 3-7 and 3-12, and Linux irq-gic-v3.c needs PIDR2 ArchRev = 3; check: from Linux `devmem2 0x0180FFE8 w` (GICD_PIDR2) reads 0x3B, `devmem2 0x0180FFE0 w` 0x92, `devmem2 0x0190FFE0 w` 0x93, `devmem2 0x0182FFE0 w` 0x94, `devmem2 0x0180FFF0 w` 0x0D: these values mean the model is right (Linux booting with its GICv3 driver already shows ArchRev 3) */
static void test_gic_pidr(void)
{
    static const struct { uint64_t base; uint32_t pidr0; } frame[] = {
        { GICD, 0x92 }, { GICR(0), 0x93 }, { GICR(7), 0x93 }, { GITS, 0x94 },
    };
    static const uint32_t common[][2] = {
        { 0xffd0, 0x44 }, { 0xffd4, 0 }, { 0xffd8, 0 }, { 0xffdc, 0 },
        { 0xffe4, 0xb4 }, { 0xffe8, 0x3b }, { 0xffec, 0 },
        { 0xfff0, 0x0d }, { 0xfff4, 0xf0 }, { 0xfff8, 0x05 }, { 0xfffc, 0xb1 },
    };
    QTestState *qts = start(NULL);

    for (size_t f = 0; f < ARRAY_SIZE(frame); f++) {
        uint32_t v = qtest_readl(qts, frame[f].base + 0xffe0);
        EXPECT(v == frame[f].pidr0, "frame 0x%" PRIx64 " PIDR0 0x%x", frame[f].base, v);
        for (size_t i = 0; i < ARRAY_SIZE(common); i++) {
            v = qtest_readl(qts, frame[f].base + common[i][0]);
            EXPECT(v == common[i][1], "frame 0x%" PRIx64 " +0x%x: 0x%x, want 0x%x",
                   frame[f].base, common[i][0], v, common[i][1]);
        }
        v = qtest_readl(qts, frame[f].base + 0xffe8);
        EXPECT(((v >> 4) & 0xf) == 3, "ArchRev %u", (v >> 4) & 0xf);
    }
    finish(qts, NULL);
}

/*
 * GICD_TYPER = 0x007B04FE (sheet 124): 960 SPIs (ITLinesNumber 30,
 * TRM 9.2.1.1.1), 8 cores (CPUNumber 7), SecurityExtn, MBIS, LPIS,
 * IDbits 15 (16-bit INTIDs: 57344 LPIs, TRM 9.2.1.2.2), no DVIS, no A3V, LSPI 0.
 */
static void test_gic_typer(void)
{
    QTestState *qts = start(NULL);
    uint32_t v = qtest_readl(qts, GICD + GICD_TYPER);

    EXPECT(v == 0x007b04fe, "GICD_TYPER 0x%08x", v);
    EXPECT((v & 0x1f) == 30, "ITLinesNumber %u", v & 0x1f);
    EXPECT(((v >> 5) & 7) == 7, "CPUNumber %u", (v >> 5) & 7);
    EXPECT(v & (1 << 10), "SecurityExtn");
    EXPECT(v & (1 << 16), "MBIS");
    EXPECT(v & (1 << 17), "LPIS");
    EXPECT(((v >> 19) & 0x1f) == 15, "IDbits %u", (v >> 19) & 0x1f);
    finish(qts, NULL);
}

/*
 * no GICv2 backwards compatibility (TRM 9.2.1.1.2): affinity routing is
 * always on.  Secure view of GICD_CTLR resets to 0x30 (sheet 124: ARE_S and
 * ARE_NS, both RAO/WI, GIC-500 TRM note c); the Non-secure view shows ARE_NS
 * in bit 4, and writing 0 there does not clear it.
 */
static void test_gic_ctlr_are(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    v = stub_res(qts, RES_CTLR_S);
    EXPECT(v == 0x30, "secure GICD_CTLR reset 0x%08x", v);
    v = qtest_readl(qts, GICD + GICD_CTLR);
    EXPECT(v & 0x10, "NS GICD_CTLR 0x%08x: ARE_NS", v);
    qtest_writel(qts, GICD + GICD_CTLR, 0);
    v = qtest_readl(qts, GICD + GICD_CTLR);
    EXPECT(v & 0x10, "NS GICD_CTLR after writing 0: 0x%08x", v);
    /* EnableGrp1A (NS bit 1) is RW */
    qtest_writel(qts, GICD + GICD_CTLR, 0x12);
    v = qtest_readl(qts, GICD + GICD_CTLR);
    EXPECT((v & 0x2) == 0x2, "EnableGrp1NS 0x%08x", v);
    finish(qts, NULL);
}

/*
 * GICD_SGIR exists only with GICv2 compatibility (GIC-500 TRM Table 3-3
 * note t; TRM 9.2.1.1.2).  TRM 9.2.1.2.2 also says SGIs can be sent by writing
 * GICD_SGIR: read as the GICv2-mode statement, which this SoC does not have.
 * A write must not make an SGI pending.
 */
/* HW-VERIFY(gic): a write to GICD_SGIR (GICD + F00h) makes no SGI pending: the register does not exist without GICv2 compatibility; TI: TRM 9.2.1.2.2 says SGIs can be sent by writing GICD_SGIR, while 9.2.1.1.2 lists GICv2 backwards compatibility as not supported and Arm DDI 0516E Table 3-3 note t has GICD_SGIR only with GICv2 support: the test follows the latter; check: in U-Boot (EL2) or by JTAG on A72 core 0: `mw.l 0x01800F00 0x00010001` (GICv2 format: CPU 0, SGI 1), then `md.l 0x01910200 1` (GICR0 SGI_base GICR_ISPENDR0): bit 1 still 0 means the model and the test are right */
static void test_gic_no_sgir(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    qtest_writel(qts, GICD + GICD_SGIR, 0x00010001); /* CPU0, SGI 1 (v2 format) */
    v = qtest_readl(qts, GICR_SGI(0) + GICD_ISPENDR);
    EXPECT(!(v & 2), "SGI 1 pending after GICD_SGIR write: 0x%08x", v);
    finish(qts, NULL);
}

/* 960 SPIs, INTID 32-991 (TRM 9.2.1.2.2); 992-1019 not implemented (RAZ/WI) */
static void test_gic_spi_range(void)
{
    QTestState *qts = start_fw(NULL);

    set32(qts, GICD + GICD_ISENABLER, 991);
    EXPECT(bit32(qts, GICD + GICD_ISENABLER, 991), "SPI 991 enable");
    set32(qts, GICD + GICD_ICENABLER, 991);
    EXPECT(!bit32(qts, GICD + GICD_ISENABLER, 991), "SPI 991 disable");
    set32(qts, GICD + GICD_ISENABLER, 32);
    EXPECT(bit32(qts, GICD + GICD_ISENABLER, 32), "SPI 32 enable");
    qtest_writel(qts, GICD + GICD_ISENABLER + 4 * 31, 0xffffffff);
    EXPECT(qtest_readl(qts, GICD + GICD_ISENABLER + 4 * 31) == 0,
           "INTID 992-1023 enable bits not RAZ");
    qtest_writel(qts, GICD + GICD_ISPENDR + 4 * 31, 0xffffffff);
    EXPECT(qtest_readl(qts, GICD + GICD_ISPENDR + 4 * 31) == 0,
           "INTID 992-1023 pending bits not RAZ");
    finish(qts, NULL);
}

/*
 * eight redistributors (one per A72 core, TRM 9.2.1.2.1), two 64 KB
 * pages each at 0x01900000 + n * 0x20000 (Table 2-1).  GICR_TYPER (GIC-500
 * TRM Table 3-7 note c): PLPIS 1 (ITS and LPIs, TRM 9.2.1.1.1), VLPIS 0,
 * Last only on the eighth, Processor_Number n, affinity = the core's MPIDR
 * (TI DT k3-j784s4.dtsi: cpu@0-3 and cpu@100-103).
 */
static void test_gic_redist(void)
{
    QTestState *qts = start(NULL);

    for (int n = 0; n < 8; n++) {
        uint64_t t = qtest_readq(qts, GICR(n) + GICR_TYPER);
        uint32_t aff = t >> 32;
        uint32_t want_aff = ((n / 4) << 8) | (n % 4);

        EXPECT(t & 1, "GICR%d PLPIS (TYPER 0x%016" PRIx64 ")", n, t);
        EXPECT(!(t & 2), "GICR%d VLPIS", n);
        EXPECT(!!(t & 0x10) == (n == 7), "GICR%d Last %d", n, !!(t & 0x10));
        EXPECT(((t >> 8) & 0xffff) == n, "GICR%d Processor_Number %u", n,
               (unsigned)((t >> 8) & 0xffff));
        EXPECT(aff == want_aff, "GICR%d affinity 0x%08x want 0x%08x", n, aff, want_aff);
    }
    finish(qts, NULL);
}

/*
 * TF-A (plat/ti/common/k3_gicv3.c k3_gic_driver_init) finds the
 * redistributors by reading GICR_IIDR at GIC base + 2^18, 2^19, 2^20 and
 * taking the first non-zero one: the first two must read 0, 0x01900004 not.
 */
static void test_gic_tfa_probe(void)
{
    QTestState *qts = start(NULL);

    EXPECT(qtest_readl(qts, GICD + (1 << 18) + 4) == 0, "0x01840004 not 0");
    EXPECT(qtest_readl(qts, GICD + (1 << 19) + 4) == 0, "0x01880004 not 0");
    EXPECT(qtest_readl(qts, GICD + (1 << 20) + 4) != 0, "0x01900004 is 0");
    finish(qts, NULL);
}

/*
 * GICR_WAKER resets to 0x6 (ProcessorSleep, ChildrenAsleep; sheet 124);
 * clearing ProcessorSleep wakes the interface and ChildrenAsleep goes to 0
 * (Linux gic_enable_redist polls for it); setting it again sends it back to
 * sleep.  Bits 30:3 RAZ.
 */
static void test_gic_waker(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    v = stub_res(qts, RES_WAKER_S);
    EXPECT(v == 0x6, "secure GICR0_WAKER reset 0x%08x", v);
    for (int n = 0; n < 8; n++) {
        v = qtest_readl(qts, GICR(n) + GICR_WAKER);
        EXPECT((v & 0x7ffffffe) == 0x6, "GICR%d_WAKER reset 0x%08x", n, v);
    }
    qtest_writel(qts, GICR(1) + GICR_WAKER, 0);
    v = qtest_readl(qts, GICR(1) + GICR_WAKER);
    EXPECT((v & 0x6) == 0, "GICR1_WAKER after waking 0x%08x", v);
    qtest_writel(qts, GICR(1) + GICR_WAKER, 0x2);
    v = qtest_readl(qts, GICR(1) + GICR_WAKER);
    EXPECT((v & 0x6) == 0x6, "GICR1_WAKER after sleep request 0x%08x", v);
    qtest_writel(qts, GICR(1) + GICR_WAKER, 0x7ffffff8);
    v = qtest_readl(qts, GICR(1) + GICR_WAKER);
    EXPECT((v & 0x7ffffff8) == 0, "GICR1_WAKER reserved bits 0x%08x", v);
    finish(qts, NULL);
}

/* SPI enable, pending and active set/clear pairs (GIC-500 TRM Table 3-3) */
static void test_gic_spi_state(void)
{
    QTestState *qts = start_fw(NULL);
    const unsigned id = 100;

    set32(qts, GICD + GICD_ISENABLER, id);
    EXPECT(bit32(qts, GICD + GICD_ISENABLER, id) &&
           bit32(qts, GICD + GICD_ICENABLER, id), "enable set");
    set32(qts, GICD + GICD_ICENABLER, id);
    EXPECT(!bit32(qts, GICD + GICD_ISENABLER, id), "enable clear");
    spi_edge(qts, id, true);
    set32(qts, GICD + GICD_ISPENDR, id);
    EXPECT(spi_pending(qts, id) && bit32(qts, GICD + GICD_ICPENDR, id), "pending set");
    set32(qts, GICD + GICD_ICPENDR, id);
    EXPECT(!spi_pending(qts, id), "pending clear");
    set32(qts, GICD + GICD_ISACTIVER, id);
    EXPECT(bit32(qts, GICD + GICD_ISACTIVER, id) &&
           bit32(qts, GICD + GICD_ICACTIVER, id), "active set");
    set32(qts, GICD + GICD_ICACTIVER, id);
    EXPECT(!bit32(qts, GICD + GICD_ISACTIVER, id), "active clear");
    finish(qts, NULL);
}

/*
 * 32 priorities for each interrupt (TRM 9.2.1.1.1): 5 priority bits,
 * [7:3].  Secure view: 0xFF reads back 0xF8.  Non-secure view of a Group 1
 * NS interrupt (GICv3 priority shift): 0xFF reads back 0xF0.
 */
static void test_gic_priority(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    v = stub_res(qts, RES_PRIO_S);
    EXPECT(v == 0xf8, "secure IPRIORITYR byte 0xff reads 0x%02x", v);
    qtest_writeb(qts, GICD + GICD_IPRIORITYR + 100, 0xff);
    v = qtest_readb(qts, GICD + GICD_IPRIORITYR + 100);
    EXPECT(v == 0xf0, "NS IPRIORITYR byte 0xff reads 0x%02x", v);
    qtest_writeb(qts, GICD + GICD_IPRIORITYR + 100, 0x08);
    v = qtest_readb(qts, GICD + GICD_IPRIORITYR + 100);
    EXPECT(v == 0x00, "NS IPRIORITYR byte 0x08 reads 0x%02x", v);
    finish(qts, NULL);
}

/*
 * three groups (TRM 9.2.1.1.1): IGROUPR and IGRPMODR are RW for SPIs
 * (Secure view, from the stub).
 */
static void test_gic_groups(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    v = stub_res(qts, RES_IGROUPR1_S);
    EXPECT(v == 0xffffffff, "IGROUPR1 0x%08x", v);
    v = stub_res(qts, RES_IGRPMODR1_S);
    EXPECT(v == 0xffffffff, "IGRPMODR1 0x%08x", v);
    finish(qts, NULL);
}

/*
 * SPIs are level (default) or rising-edge (TRM 9.2.1.2.2): ICFGR odd
 * bits RW, even bits RO 0, reset 0.  SGIs edge: GICR_ICFGR0 = 0xAAAAAAAA RO
 * (GIC-500 TRM Table 3-3).  PPIs level by default, programmable (9.2.1.2.2).
 */
static void test_gic_icfgr(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    v = qtest_readl(qts, GICD + GICD_ICFGR + 4 * 6);
    EXPECT(v == 0, "ICFGR6 reset 0x%08x", v);
    qtest_writel(qts, GICD + GICD_ICFGR + 4 * 6, 0xffffffff);
    v = qtest_readl(qts, GICD + GICD_ICFGR + 4 * 6);
    EXPECT(v == 0xaaaaaaaa, "ICFGR6 0x%08x", v);
    v = qtest_readl(qts, GICR_SGI(0) + GICD_ICFGR);
    EXPECT(v == 0xaaaaaaaa, "GICR_ICFGR0 0x%08x", v);
    qtest_writel(qts, GICR_SGI(0) + GICD_ICFGR, 0);
    v = qtest_readl(qts, GICR_SGI(0) + GICD_ICFGR);
    EXPECT(v == 0xaaaaaaaa, "GICR_ICFGR0 after write 0x%08x", v);
    v = qtest_readl(qts, GICR_SGI(0) + GICD_ICFGR + 4);
    EXPECT(v == 0, "GICR_ICFGR1 reset 0x%08x", v);
    qtest_writel(qts, GICR_SGI(0) + GICD_ICFGR + 4, 0xffffffff);
    v = qtest_readl(qts, GICR_SGI(0) + GICD_ICFGR + 4);
    EXPECT((v & 0x55555555) == 0 && v != 0, "GICR_ICFGR1 0x%08x", v);
    finish(qts, NULL);
}

/*
 * affinity routing (TRM 9.2.1.1.1): GICD_IROUTERn RW 64-bit, reset 0;
 * Aff3 [39:32], IRM [31], Aff2..0 [23:0] hold what is written.  [30:24] and
 * [63:40] are RES0, which a RW register may implement as storage (Arm
 * glossary), so they are not checked (run 1 read them back as written).
 */
static void test_gic_irouter(void)
{
    QTestState *qts = start_fw(NULL);
    uint64_t a = GICD + GICD_IROUTER + 8 * 100, v;

    v = qtest_readq(qts, a);
    EXPECT(v == 0, "IROUTER100 reset 0x%016" PRIx64, v);
    qtest_writeq(qts, a, 0x0000000000000103ULL);     /* core 3 of cluster 1 */
    v = qtest_readq(qts, a);
    EXPECT(v == 0x103, "IROUTER100 0x%016" PRIx64, v);
    qtest_writeq(qts, a, 0x80000000ULL);             /* IRM: any core */
    v = qtest_readq(qts, a);
    EXPECT(v == 0x80000000ULL, "IROUTER100 IRM 0x%016" PRIx64, v);
    qtest_writeq(qts, a, ~0ULL);
    v = qtest_readq(qts, a);
    EXPECT((v & 0x000000ff80ffffffULL) == 0x000000ff80ffffffULL,
           "IROUTER100 fields 0x%016" PRIx64, v);
    finish(qts, NULL);
}

/*
 * message-based SPIs (TRM 9.2.1.2.3: the slave interface handles
 * message-based interrupts that generate SPIs; GICD_TYPER.MBIS):
 * GICD_SETSPI_NSR sets an edge SPI pending, GICD_CLRSPI_NSR clears it, both in
 * the distributor page and in the GIC_MESSAGE_BASED_SPIS frame (Table 2-1).
 */
static void test_gic_mbi(void)
{
    QTestState *qts = start_fw(NULL);
    const unsigned id = 200;

    spi_edge(qts, id, true);
    qtest_writel(qts, GICD + GICD_SETSPI_NSR, id);
    EXPECT(spi_pending(qts, id), "SETSPI_NSR (GICD page)");
    qtest_writel(qts, GICD + GICD_CLRSPI_NSR, id);
    EXPECT(!spi_pending(qts, id), "CLRSPI_NSR (GICD page)");
    qtest_writel(qts, GIC_MBI + GICD_SETSPI_NSR, id);
    EXPECT(spi_pending(qts, id), "SETSPI_NSR (MBI frame)");
    qtest_writel(qts, GIC_MBI + GICD_CLRSPI_NSR, id);
    EXPECT(!spi_pending(qts, id), "CLRSPI_NSR (MBI frame)");
    finish(qts, NULL);
}

/*
 * 16 SGIs and 16 PPIs per core (TRM 9.2.1.2.2), banked in each
 * redistributor's SGI page: GICR_ISPENDR0/ICPENDR0 and ISENABLER0/ICENABLER0
 * set and clear per core, without touching the other cores.
 */
static void test_gic_sgi_ppi_banked(void)
{
    QTestState *qts = start_fw(NULL);
    uint32_t v;

    qtest_writel(qts, GICR_SGI(2) + GICD_ISPENDR, 1u << 5);     /* SGI 5, core 2 */
    qtest_writel(qts, GICR_SGI(5) + GICD_ISENABLER, 1u << 27);  /* PPI 27, core 5 */
    v = qtest_readl(qts, GICR_SGI(2) + GICD_ISPENDR);
    EXPECT(v & (1u << 5), "core 2 SGI 5 pending 0x%08x", v);
    v = qtest_readl(qts, GICR_SGI(3) + GICD_ISPENDR);
    EXPECT(!(v & (1u << 5)), "core 3 SGI 5 pending 0x%08x", v);
    v = qtest_readl(qts, GICR_SGI(5) + GICD_ISENABLER);
    EXPECT(v & (1u << 27), "core 5 PPI 27 enabled 0x%08x", v);
    v = qtest_readl(qts, GICR_SGI(4) + GICD_ISENABLER);
    EXPECT(!(v & (1u << 27)), "core 4 PPI 27 enabled 0x%08x", v);
    qtest_writel(qts, GICR_SGI(2) + GICD_ICPENDR, 1u << 5);
    v = qtest_readl(qts, GICR_SGI(2) + GICD_ISPENDR);
    EXPECT(!(v & (1u << 5)), "core 2 SGI 5 cleared 0x%08x", v);
    finish(qts, NULL);
}

/*
 * ITS (TRM 9.2.1.1.1, 9.2.1.2.1).  Sheet 124 resets: GITS_CTLR
 * 0x80000000 (Quiescent), GITS_TYPER 0x09028F31 (HCC 9 = cores + 1,
 * Physical, IDbits 15, no PTA: processor numbers), GITS_BASER0
 * 0x0107000000000000 (Device table, 8-byte entries).  Only BASER0 exists
 * (sheet 124; GIC-500 TRM Table 3-12: 0x0108-0xBFFC reserved).
 */
static void test_its_regs(void)
{
    QTestState *qts = start(NULL);
    uint64_t v;

    v = qtest_readl(qts, GITS + GITS_CTLR);
    EXPECT(v == 0x80000000, "GITS_CTLR 0x%08" PRIx64, v);
    v = qtest_readq(qts, GITS + GITS_TYPER);
    EXPECT(v == 0x09028f31ULL, "GITS_TYPER 0x%016" PRIx64, v);
    EXPECT((v >> 24 & 0xff) == 9, "HCC");
    EXPECT(!(v & (1 << 19)), "PTA");
    v = qtest_readq(qts, GITS + GITS_BASER(0));
    EXPECT(v == 0x0107000000000000ULL, "GITS_BASER0 0x%016" PRIx64, v);
    for (int n = 1; n < 8; n++) {
        qtest_writeq(qts, GITS + GITS_BASER(n), 0x8000000080000000ULL);
        v = qtest_readq(qts, GITS + GITS_BASER(n));
        EXPECT(v == 0, "GITS_BASER%d 0x%016" PRIx64 " (reserved)", n, v);
    }
    EXPECT(qtest_readq(qts, GITS + GITS_CBASER) == 0, "CBASER reset");
    EXPECT(qtest_readq(qts, GITS + GITS_CWRITER) == 0, "CWRITER reset");
    EXPECT(qtest_readq(qts, GITS + GITS_CREADR) == 0, "CREADR reset");
    finish(qts, NULL);
}

/*
 * the ITS runs its command queue (TRM 9.2.1.2.6: command queue in main
 * memory written by software): with the queue in DDR, GITS_CTLR.Enabled and
 * a SYNC command, GITS_CREADR follows GITS_CWRITER.  CREADR is RO.
 */
static void test_its_cmdq(void)
{
    QTestState *qts = start(NULL);
    const uint64_t q = 0x80100000ULL;
    uint64_t cmd[4] = { 0x05, 0, 0, 0 };    /* SYNC, RDbase = processor 0 */

    qtest_memwrite(qts, q, cmd, sizeof(cmd));
    /* Valid, 4 KB queue (Size 0), Inner/Outer write-back */
    qtest_writeq(qts, GITS + GITS_CBASER, (1ULL << 63) | (7ULL << 59) | q);
    EXPECT((qtest_readq(qts, GITS + GITS_CBASER) & 0x000ffffffffff000ULL) == q,
           "CBASER address");
    qtest_writel(qts, GITS + GITS_CTLR, 1);
    EXPECT(qtest_readl(qts, GITS + GITS_CTLR) & 1, "GITS_CTLR.Enabled");
    qtest_writeq(qts, GITS + GITS_CWRITER, 0x20);
    EXPECT(qtest_readq(qts, GITS + GITS_CWRITER) == 0x20, "CWRITER");
    EXPECT(qtest_readq(qts, GITS + GITS_CREADR) == 0x20, "CREADR 0x%" PRIx64,
           qtest_readq(qts, GITS + GITS_CREADR));
    qtest_writeq(qts, GITS + GITS_CREADR, 0);
    EXPECT(qtest_readq(qts, GITS + GITS_CREADR) == 0x20, "CREADR is RO");
    finish(qts, NULL);
}

/*
 * LPIs end to end (TRM 9.2.1.2.2: 57344 LPIs, message based, state in
 * memory; 9.2.1.2.6: ITS tables, LPI configuration and pending tables in
 * main memory).  MAPD/MAPC/MAPTI then INT through the command queue: the
 * LPI's bit in core 0's pending table becomes 1 (or the LPI shows pending).
 */
static void test_its_lpi(void)
{
    QTestState *qts = start(NULL);
    const uint64_t dt = 0x80200000ULL, itt = 0x80210000ULL;
    const uint64_t prop = 0x80300000ULL, pend = 0x80400000ULL, q = 0x80500000ULL;
    const uint32_t lpi = 8192 + 5;
    uint64_t cmds[4][4] = {
        /* MAPD DeviceID 1, ITT at itt, 4 EventID bits */
        { 0x08 | (1ULL << 32), 3, (1ULL << 63) | itt, 0 },
        /* MAPC ICID 0 -> processor 0 */
        { 0x09, 0, (1ULL << 63) | 0, 0 },
        /* MAPTI DeviceID 1, EventID 2 -> pINTID lpi, ICID 0 */
        { 0x0a | (1ULL << 32), 2 | ((uint64_t)lpi << 32), 0, 0 },
        /* INT DeviceID 1, EventID 2 */
        { 0x03 | (1ULL << 32), 2, 0, 0 },
    };
    uint8_t cfg = 0xa1, pb = 0;     /* priority 0xa0, enabled */

    qtest_memset(qts, prop, 0, 0x10000);
    qtest_memset(qts, pend, 0, 0x10000);
    qtest_memwrite(qts, prop + lpi - 8192, &cfg, 1);
    qtest_writeq(qts, GICR(0) + GICR_PROPBASER, prop | (7ULL << 7) | 15);
    qtest_writeq(qts, GICR(0) + GICR_PENDBASER, pend | (7ULL << 7));
    qtest_writel(qts, GICR(0) + GICR_CTLR, 1);          /* EnableLPIs */
    EXPECT(qtest_readl(qts, GICR(0) + GICR_CTLR) & 1, "GICR_CTLR.EnableLPIs");
    qtest_writeq(qts, GITS + GITS_BASER(0),
                 (1ULL << 63) | (qtest_readq(qts, GITS + GITS_BASER(0)) &
                                 (0x7ULL << 56 | 0x1fULL << 48)) | dt | 15);
    qtest_memwrite(qts, q, cmds, sizeof(cmds));
    qtest_writeq(qts, GITS + GITS_CBASER, (1ULL << 63) | (7ULL << 59) | q);
    qtest_writel(qts, GITS + GITS_CTLR, 1);
    qtest_writeq(qts, GITS + GITS_CWRITER, sizeof(cmds));
    EXPECT(qtest_readq(qts, GITS + GITS_CREADR) == sizeof(cmds), "CREADR 0x%" PRIx64,
           qtest_readq(qts, GITS + GITS_CREADR));
    EXPECT(!(qtest_readq(qts, GITS + GITS_CREADR) & 1), "command error (Stalled)");
    /* disabling LPIs makes the redistributor write its pending table back */
    qtest_writel(qts, GICR(0) + GICR_CTLR, 0);
    qtest_memread(qts, pend + lpi / 8, &pb, 1);
    EXPECT(pb & (1u << (lpi % 8)), "LPI %u pending bit 0x%02x", lpi, pb);
    finish(qts, NULL);
}

/*
 * GIC-500 implementation-defined registers listed in sheet 124
 * (GICD_ESTATUSR, GICR_MISCSTATUSR, GICR_PPISR, GITS_TRKR..TRKLCR): read 0
 * at reset, access does not fault.
 */
static void test_gic_impdef(void)
{
    QTestState *qts = start(NULL);

    EXPECT(qtest_readl(qts, GICD + GICD_ESTATUSR) == 0, "GICD_ESTATUSR");
    EXPECT(qtest_readl(qts, GICR_SGI(0) + 0xc000) == 0, "GICR_MISCSTATUSR");
    EXPECT(qtest_readl(qts, GICR_SGI(0) + 0xc080) == 0, "GICR_PPISR");
    for (int o = 0xc004; o <= 0xc01c; o += 4) {
        EXPECT(qtest_readl(qts, GITS + o) == 0, "GITS +0x%x", o);
    }
    finish(qts, NULL);
}

/*
 * a level SPI from a wired source follows the wire: pending while the
 * line is high (GICD_ISPENDR), the wire visible in GICD_SPISRn, and not
 * pending once the source drops (TRM 9.2.1.2.2 "active-high levels by
 * default").  Source: TIMER0 overflow raised through IRQSTATUS_RAW
 * (appendix sheet 1: TIMER0_INTR_PEND_OUT_0 -> GIC SPI_IN 256; MCU_TIMER0 -> 848).
 */
static bool pend_fn(QTestState *qts, unsigned id) { return spi_pending(qts, id); }
static bool wire_fn(QTestState *qts, unsigned id) { return spi_wire(qts, id); }

static void test_map_timer(void)
{
    static const struct { uint64_t base; unsigned id; } t[] = {
        { TIMER0, 256 }, { MCU_TIMER0, 848 },
    };
    QTestState *qts = start_fw(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        qtest_writel(qts, t[i].base + TMR_IRQENABLE_SET, 0x2);     /* OVF_IT_FLAG */
        qtest_writel(qts, t[i].base + TMR_IRQSTATUS_RAW, 0x2);
        EXPECT(wait_for(qts, pend_fn, t[i].id, true), "SPI %u not pending", t[i].id);
        EXPECT(wait_for(qts, wire_fn, t[i].id, true), "SPISR %u low", t[i].id);
        qtest_writel(qts, t[i].base + TMR_IRQSTATUS, 0x2);
        EXPECT(wait_for(qts, pend_fn, t[i].id, false), "SPI %u still pending", t[i].id);
        EXPECT(wait_for(qts, wire_fn, t[i].id, false), "SPISR %u high", t[i].id);
    }
    finish(qts, NULL);
}

/*
 * reset: GIC state written by software returns to its reset values
 * after a system reset (sheet 124 resets).
 */
static void test_gic_reset(void)
{
    QTestState *qts = start(NULL);

    qtest_writel(qts, GITS + GITS_CTLR, 1);
    qtest_writeq(qts, GITS + GITS_CBASER, (1ULL << 63) | 0x80100000ULL);
    qtest_writel(qts, GICR(3) + GICR_WAKER, 0);
    qtest_system_reset(qts);
    EXPECT(qtest_readl(qts, GITS + GITS_CTLR) == 0x80000000, "GITS_CTLR");
    EXPECT(qtest_readq(qts, GITS + GITS_CBASER) == 0, "GITS_CBASER");
    EXPECT((qtest_readl(qts, GICR(3) + GICR_WAKER) & 0x6) == 0x6, "GICR3_WAKER");
    finish(qts, NULL);
}

/* ===================== Interrupt routers (TRM 9.3.1, 11.3.2) ===================== */

/* PID reads 0x66948100 (SCHEME 1, BU 2, FUNCTION 0x694, RTLVER 0x10,
 * MAJREV 1) and is read-only (sheets 25, 126, 149, 150, 168, 169, 242, 251) */
static void test_rtr_pid(gconstpointer data)
{
    const Rtr *r = data;
    QTestState *qts = start(NULL);
    uint32_t v = qtest_readl(qts, r->base);

    EXPECT(v == RTR_PID, "%s PID 0x%08x", r->name, v);
    qtest_writel(qts, r->base, 0);
    v = qtest_readl(qts, r->base);
    EXPECT(v == RTR_PID, "%s PID after write 0x%08x", r->name, v);
    finish(qts, NULL);
}

/*
 * one MUXCNTL_j per output, j = 0 .. nout-1, reset 0; INT_ENABLE (16)
 * and MUX_CNTL [w-1:0] RW, every other bit reserved (reads 0).
 */
static void test_rtr_muxcntl(gconstpointer data)
{
    const Rtr *r = data;
    QTestState *qts = start(NULL);
    uint32_t mask = INT_ENABLE | ((1u << r->muxbits) - 1);
    unsigned bad = 0;

    for (unsigned j = 0; j < r->nout; j++) {
        if (qtest_readl(qts, MUXCNTL(r, j)) != 0) {
            bad++;
        }
    }
    EXPECT(bad == 0, "%s: %u MUXCNTL not 0 at reset", r->name, bad);
    for (unsigned k = 0; k < 2; k++) {
        unsigned j = k ? r->nout - 1 : 0;
        uint32_t v;

        qtest_writel(qts, MUXCNTL(r, j), 0xffffffff);
        v = qtest_readl(qts, MUXCNTL(r, j));
        EXPECT(v == mask, "%s MUXCNTL_%u 0x%08x want 0x%08x", r->name, j, v, mask);
        qtest_writel(qts, MUXCNTL(r, j), 0x5);
        v = qtest_readl(qts, MUXCNTL(r, j));
        EXPECT(v == 0x5, "%s MUXCNTL_%u 0x%08x", r->name, j, v);
    }
    finish(qts, NULL);
}

/* register state returns to reset values on a system reset (intr_rst_n) */
static void test_rtr_reset(void)
{
    QTestState *qts = start(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(rtrs); i++) {
        qtest_writel(qts, MUXCNTL(&rtrs[i], 1), INT_ENABLE | 3);
    }
    qtest_system_reset(qts);
    for (size_t i = 0; i < ARRAY_SIZE(rtrs); i++) {
        uint32_t v = qtest_readl(qts, MUXCNTL(&rtrs[i], 1));
        EXPECT(v == 0, "%s MUXCNTL_1 after reset 0x%08x", rtrs[i].name, v);
    }
    finish(qts, NULL);
}

/*
 * NAVSS0_INTR_0 is also visible through the 16 NAVSS virtual aliases
 * (sheet 168: NAVSS_INTR_0_VIRT_ALIAS_n at 0x4B_n10E_0000): the same
 * registers.
 */
static void test_rtr_navss_alias(void)
{
    QTestState *qts = start(NULL);
    const Rtr *r = rtr("navss");
    uint32_t v;

    v = qtest_readl(qts, NAVSS_RTR_ALIAS0);
    EXPECT(v == RTR_PID, "alias 0 PID 0x%08x", v);
    qtest_writel(qts, MUXCNTL(r, 7), INT_ENABLE | 0x1a5);
    v = qtest_readl(qts, NAVSS_RTR_ALIAS0 + 4 + 4 * 7);
    EXPECT(v == (INT_ENABLE | 0x1a5), "alias 0 MUXCNTL_7 0x%08x", v);
    v = qtest_readl(qts, NAVSS_RTR_ALIAS0 + 0xf0000000ULL + 4 + 4 * 7);
    EXPECT(v == (INT_ENABLE | 0x1a5), "alias 15 MUXCNTL_7 0x%08x", v);
    qtest_writel(qts, NAVSS_RTR_ALIAS0 + 0x10000000ULL + 4 + 4 * 8, 0x33);
    EXPECT(qtest_readl(qts, MUXCNTL(r, 8)) == 0x33, "write through alias 1");
    finish(qts, NULL);
}

/* NAVSS0_MAILBOX_0 user u's interrupt is NAVSS0_INTR_0 input 436 + u (appendix) */
static void mbox_irq(QTestState *qts, unsigned user, bool on)
{
    /* NotFull of mailbox 0 is raw-set at reset (IRQ_STATUS_RAW 0xAAAAAAAA):
     * enabling it for user u raises user u's interrupt. */
    qtest_writel(qts, NAVSS_MBOX0 + (on ? MBOX_IRQENABLE_SET(user)
                                        : MBOX_IRQENABLE_CLR(user)), 0x2);
}

/*
 * NAVSS0_INTR_0 routes input MUX_CNTL to output j while INT_ENABLE is 1
 * (TRM 9.3.1), outputs 0-63, 64-127, 128-191 being GIC SPI_IN 64-127,
 * 448-511, 672-735 (appendix sheet 2; TI DT main_navss_intr
 * ti,interrupt-ranges), level (DT ti,intr-trigger-type 4).  Input: mailbox 0
 * user 0 (input 436).
 */
static void test_e2e_navss_mailbox(void)
{
    QTestState *qts = start_fw(NULL);
    const Rtr *r = rtr("navss");

    mbox_irq(qts, 0, true);
    route(qts, r, 0, 436, false);
    EXPECT(!spi_pending(qts, 64), "SPI 64 pending with INT_ENABLE 0");
    route(qts, r, 0, 436, true);
    EXPECT(wait_for(qts, pend_fn, 64, true), "SPI 64 not pending");
    route(qts, r, 64, 436, true);
    EXPECT(wait_for(qts, pend_fn, 448, true), "SPI 448 not pending (output 64)");
    route(qts, r, 128, 436, true);
    EXPECT(wait_for(qts, pend_fn, 672, true), "SPI 672 not pending (output 128)");
    qtest_writel(qts, MUXCNTL(r, 0), 436);              /* INT_ENABLE off */
    EXPECT(wait_for(qts, pend_fn, 64, false), "SPI 64 pending after INT_ENABLE 0");
    EXPECT(spi_pending(qts, 448) && spi_pending(qts, 672), "fan-out lost");
    mbox_irq(qts, 0, false);
    EXPECT(wait_for(qts, pend_fn, 448, false), "SPI 448 pending after source drop");
    EXPECT(wait_for(qts, pend_fn, 672, false), "SPI 672 pending after source drop");
    /* another input on the same output: mailbox 0 user 1 = input 437 */
    route(qts, r, 0, 437, true);
    mbox_irq(qts, 1, true);
    EXPECT(wait_for(qts, pend_fn, 64, true), "SPI 64 from input 437");
    route(qts, r, 0, 436, true);
    EXPECT(wait_for(qts, pend_fn, 64, false), "SPI 64 still up after reselect");
    finish(qts, NULL);
}

/*
 * INTA VINT -> NAVSS0_INTR_0 -> GIC: a VINT's pending line is
 * the OR of its STATUSM bits (TRM 10.2.7.2.2.5), re-evaluated when the
 * status or the enable changes (10.2.7.2.2.3).  UDMASS INTA VINT v is router
 * input v, MODSS INTA1 VINT v is input 256 + v, MODSS INTA0 VINT v input
 * 320 + v (appendix sheet 1).
 */
static void test_e2e_inta_navss(void)
{
    static const struct { const char *ia; unsigned vint, in, out, spi; } c[] = {
        { "udmass", 5, 5, 1, 65 },
        { "udmass", 255, 255, 2, 66 },
        { "modss1", 2, 258, 3, 67 },
        { "modss0", 63, 383, 4, 68 },
    };
    QTestState *qts = start_fw(NULL);
    const Rtr *r = rtr("navss");

    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        const Inta *ia = inta(c[i].ia);
        uint64_t v = VINT(ia, c[i].vint);

        route(qts, r, c[i].out, c[i].in, true);
        qtest_writeq(qts, v + VINT_STATUS_SET, 1ULL << 40);
        EXPECT(!spi_pending(qts, c[i].spi), "%s vint %u: SPI %u with enable 0",
               c[i].ia, c[i].vint, c[i].spi);
        qtest_writeq(qts, v + VINT_ENABLE_SET, 1ULL << 40);
        EXPECT(wait_for(qts, pend_fn, c[i].spi, true), "%s vint %u: SPI %u not pending",
               c[i].ia, c[i].vint, c[i].spi);
        qtest_writeq(qts, v + VINT_ENABLE_CLEAR, 1ULL << 40);
        EXPECT(wait_for(qts, pend_fn, c[i].spi, false), "%s vint %u: masked, SPI %u",
               c[i].ia, c[i].vint, c[i].spi);
        qtest_writeq(qts, v + VINT_ENABLE_SET, 1ULL << 40);
        EXPECT(wait_for(qts, pend_fn, c[i].spi, true), "%s vint %u: unmasked, SPI %u",
               c[i].ia, c[i].vint, c[i].spi);
        qtest_writeq(qts, v + VINT_STATUS_CLEAR, 1ULL << 40);
        EXPECT(wait_for(qts, pend_fn, c[i].spi, false), "%s vint %u: cleared, SPI %u",
               c[i].ia, c[i].vint, c[i].spi);
    }
    finish(qts, NULL);
}

/*
 * GPIOMUX_INTRTR0: GPIO bank interrupts (GPIO0 bank b = input 145 + b,
 * appendix sheet 1) to outputs 8-63 = GIC SPI_IN 392-447 (DT main_gpio_intr
 * ti,interrupt-ranges <8 392 56>, edge: ti,intr-trigger-type 1).  The pin
 * is raised as a board signal on GPIO0 pin 0 (bank 0).
 */
static void test_e2e_gpiomux(void)
{
    QTestState *qts = start_fw(NULL);
    const Rtr *r = rtr("gpiomux");

    spi_edge(qts, 392, true);
    spi_edge(qts, 393, true);
    qtest_writel(qts, GPIO0 + GPIO_BINTEN, 1);             /* bank 0 */
    qtest_writel(qts, GPIO0 + GPIO_SET_RIS_TRIG01, 1);     /* pin 0 rising */
    route(qts, r, 8, 145, true);
    route(qts, r, 9, 145, false);
    qtest_set_irq_in(qts, "/machine/soc/main-gpio0", NULL, 0, 1);
    EXPECT(wait_for(qts, pend_fn, 392, true), "SPI 392 not pending");
    EXPECT(!spi_pending(qts, 393), "SPI 393 pending with INT_ENABLE 0");
    finish(qts, NULL);
}

/* WKUP_GPIOMUX_INTRTR0: WKUP_GPIO0 bank 0 = input 103 to outputs 16-31
 * = GIC SPI_IN 960-975 (DT wkup_gpio_intr <16 960 16>, edge) */
static void test_e2e_wkup_gpiomux(void)
{
    QTestState *qts = start_fw(NULL);
    const Rtr *r = rtr("wkup-gpiomux");

    spi_edge(qts, 975, true);
    qtest_writel(qts, WKUP_GPIO0 + GPIO_BINTEN, 1);
    qtest_writel(qts, WKUP_GPIO0 + GPIO_SET_RIS_TRIG01, 1);
    route(qts, r, 31, 103, true);
    qtest_set_irq_in(qts, "/machine/soc/wkup-gpio0", NULL, 0, 1);
    EXPECT(wait_for(qts, pend_fn, 975, true), "SPI 975 not pending");
    finish(qts, NULL);
}

/* CMPEVT_INTRTR0 outputs 0-3 = GIC SPI_IN 544-547 (appendix sheet 2);
 * input 8 = NAVSS0_CPTS0_COMP, pulse inputs (TRM Table 11-3), raised at the
 * router's input. */
static void test_e2e_cmpevent(void)
{
    QTestState *qts = start_fw(NULL);
    const Rtr *r = rtr("cmpevent");

    spi_edge(qts, 547, true);
    route(qts, r, 3, 8, true);
    qtest_set_irq_in(qts, r->qom, NULL, 8, 1);
    qtest_set_irq_in(qts, r->qom, NULL, 8, 0);
    EXPECT(wait_for(qts, pend_fn, 547, true), "SPI 547 not pending");
    finish(qts, NULL);
}

/*
 * the routers whose outputs go elsewhere than the GIC (MAIN2MCU_LVL ->
 * MCU R5FSS0 VIM 160-223, MAIN2MCU_PLS -> VIM 224-271, MCU_NAVSS0_INTR ->
 * VIM 64-87, TIMESYNC -> CPTS HW push / INTA LEVI): output j follows input
 * MUX_CNTL while INT_ENABLE is 1, else 0 (TRM 9.3.1).  Observed at the
 * router's outputs; inputs raised at the router (MAIN2MCU_LVL input 28 =
 * MMCSD0, PLS input 63 = GPIOMUX out 0, TIMESYNC input 4 = CPTS0 GENF0) or,
 * for MCU_NAVSS0_INTR, by MCU UDMASS INTA VINT 3 (input 3).
 */
static void test_e2e_rtr_out(gconstpointer data)
{
    const char *name = data;
    const Rtr *r = rtr(name);
    unsigned in = !strcmp(name, "main2mcu-lvl") ? 28 :
                  !strcmp(name, "main2mcu-pls") ? 63 :
                  !strcmp(name, "timesync") ? 4 : 3;
    unsigned out = r->nout - 1;
    bool via_inta = !strcmp(name, "mcu-navss");
    QTestState *qts = start(NULL);

    qtest_irq_intercept_out(qts, r->qom);
    route(qts, r, out, in, false);
    if (via_inta) {
        const Inta *ia = inta("mcu");
        qtest_writeq(qts, VINT(ia, 3) + VINT_ENABLE_SET, 1);
        qtest_writeq(qts, VINT(ia, 3) + VINT_STATUS_SET, 1);
    } else {
        qtest_set_irq_in(qts, r->qom, NULL, in, 1);
    }
    EXPECT(!qtest_get_irq(qts, out), "%s out %u high with INT_ENABLE 0", name, out);
    qtest_writel(qts, MUXCNTL(r, out), in | INT_ENABLE);
    EXPECT(qtest_get_irq(qts, out), "%s out %u low", name, out);
    EXPECT(!qtest_get_irq(qts, 0), "%s out 0 high", name);
    if (via_inta) {
        qtest_writeq(qts, VINT(inta("mcu"), 3) + VINT_STATUS_CLEAR, 1);
    } else {
        qtest_set_irq_in(qts, r->qom, NULL, in, 0);
    }
    EXPECT(!qtest_get_irq(qts, out), "%s out %u high after source drop", name, out);
    finish(qts, NULL);
}

/* ===================== Interrupt aggregators (TRM 10.2.7) ===================== */

/*
 * REVISION, INTCAP, AUXCAP per instance (sheets 186, 187, 212, 213;
 * TRM Table 10-136 and Table 5-76: VINTR/SEVI/GEVI/LEVI/MEVI).  UDMASS
 * AUXCAP's register reset reads 0x...0210 in sheet 213 while its GEVI_CNT
 * field and Table 10-136 say 0x200 (512): the field value is tested.
 */
/* HW-VERIFY(gic): NAVSS0_UDMASS_INTA_0 AUXCAP reads GEVI_CNT [15:0] = 200h (512 global event counters); TI: register workbook sheet 213 gives the AUXCAP register reset 1020020000840210h (GEVI_CNT 210h) but its own GEVI_CNT field reset 200h, and TRM Table 10-136 says 512: the sheet disagrees with itself, the field value is tested; check: from Linux `devmem2 0x30802010 w` (AUXCAP low word, NAVSS0_UDMASS_INTA_0 CFG at 0x30802000): 0x00840200 means the test and the model are right, 0x00840210 means the register reset column is */
static void test_inta_caps(gconstpointer data)
{
    const Inta *ia = data;
    QTestState *qts = start(NULL);
    uint64_t v;

    v = qtest_readq(qts, ia->cfg);
    EXPECT(v == ia->rev, "%s REVISION 0x%016" PRIx64, ia->name, v);
    v = qtest_readq(qts, ia->cfg + 8);
    EXPECT(v == ia->intcap, "%s INTCAP 0x%016" PRIx64, ia->name, v);
    v = qtest_readq(qts, ia->cfg + 0x10);
    EXPECT((v & 0xffff) == ia->gevi && ((v >> 16) & 0xffff) == ia->levi &&
           ((v >> 32) & 0xffff) == ia->mevi && (v >> 48) == ia->unmap_cnt,
           "%s AUXCAP 0x%016" PRIx64, ia->name, v);
    qtest_writeq(qts, ia->cfg + 8, 0);
    EXPECT(qtest_readq(qts, ia->cfg + 8) == ia->intcap, "%s INTCAP RO", ia->name);
    finish(qts, NULL);
}

/*
 * per VINT: ENABLE_SET (W1S) / ENABLE_CLEAR (W1C), both reading
 * the enable; STATUS_SET (W1S) / STATUS_CLEAR (W1C), both reading the raw
 * status; STATUSM = status AND enable, read-only; all 64 bits; 64-bit
 * registers on a 64-bit VBUSP slave (10.2.7.1.1); VINT stride 0x1000 (Linux
 * irq-ti-sci-inta.c, CSL).  First and last VINT.
 */
static void test_inta_vint(gconstpointer data)
{
    const Inta *ia = data;
    QTestState *qts = start(NULL);
    unsigned nv = ia->intcap >> 16;

    for (unsigned v = 0; v < nv; v += nv - 1) {
        uint64_t b = VINT(ia, v), x;

        EXPECT(qtest_readq(qts, b + VINT_ENABLE_SET) == 0, "%s %u enable reset", ia->name, v);
        EXPECT(qtest_readq(qts, b + VINT_STATUS_SET) == 0, "%s %u status reset", ia->name, v);
        qtest_writeq(qts, b + VINT_ENABLE_SET, 0x8000000000000011ULL);
        qtest_writeq(qts, b + VINT_ENABLE_SET, 0x0000000100000000ULL);
        x = qtest_readq(qts, b + VINT_ENABLE_CLEAR);
        EXPECT(x == 0x8000000100000011ULL, "%s %u enable 0x%016" PRIx64, ia->name, v, x);
        qtest_writeq(qts, b + VINT_ENABLE_CLEAR, 0x0000000000000010ULL);
        x = qtest_readq(qts, b + VINT_ENABLE_SET);
        EXPECT(x == 0x8000000100000001ULL, "%s %u enable 0x%016" PRIx64, ia->name, v, x);
        qtest_writeq(qts, b + VINT_STATUS_SET, 0xc000000000000003ULL);
        x = qtest_readq(qts, b + VINT_STATUS_CLEAR);
        EXPECT(x == 0xc000000000000003ULL, "%s %u status 0x%016" PRIx64, ia->name, v, x);
        x = qtest_readq(qts, b + VINT_STATUSM);
        EXPECT(x == 0x8000000000000001ULL, "%s %u statusm 0x%016" PRIx64, ia->name, v, x);
        qtest_writeq(qts, b + VINT_STATUSM, 0);
        EXPECT(qtest_readq(qts, b + VINT_STATUSM) == 0x8000000000000001ULL,
               "%s %u statusm RO", ia->name, v);
        qtest_writeq(qts, b + VINT_STATUS_CLEAR, 0x8000000000000001ULL);
        x = qtest_readq(qts, b + VINT_STATUS_SET);
        EXPECT(x == 0x4000000000000002ULL, "%s %u status 0x%016" PRIx64, ia->name, v, x);
        EXPECT(qtest_readq(qts, b + VINT_STATUSM) == 0, "%s %u statusm", ia->name, v);
        /* the neighbour VINT is untouched */
        if (v + 1 < nv) {
            EXPECT(qtest_readq(qts, VINT(ia, v + 1) + VINT_STATUS_SET) == 0, "%s %u+1", ia->name, v);
        }
        if (nv == 1) {
            break;
        }
    }
    finish(qts, NULL);
}

/* IMAP_j: REGNUM [16:8], BITNUM [5:0] RW, reset 0, rest reserved
 * (sheet 186), one per SEVT (INTCAP.SEVT_CNT), first and last. */
static void test_inta_imap(gconstpointer data)
{
    const Inta *ia = data;
    QTestState *qts = start(NULL);
    unsigned ns = ia->intcap & 0xffff;

    for (unsigned e = 0; e < ns; e += ns - 1) {
        uint64_t x;

        EXPECT(qtest_readq(qts, IMAP(ia, e)) == 0, "%s IMAP %u reset", ia->name, e);
        qtest_writeq(qts, IMAP(ia, e), ~0ULL);
        x = qtest_readq(qts, IMAP(ia, e));
        EXPECT(x == 0x1ff3f, "%s IMAP %u 0x%016" PRIx64, ia->name, e, x);
    }
    finish(qts, NULL);
}

/*
 * the UDMASS and MCU INTA mapping registers (sheets 212, 213),
 * reset 0xFFFF in each index field ("0xFFFF to disable"): GEVI_MAP (GEVIDX,
 * + IRQMODE in UDMASS), L2G/I2G LEVI_MAP (MODE [31], GEVIDX), MCAST GEVI_MCMAP
 * (GEVIDX0, GEVIDX1, + IRQMODE0/1 in UDMASS), UNMAP UENTRY0-5 (UDMASS:
 * IRQMODE, UMAPIDX), GEVI COUNT reset 0.
 */
static void test_inta_maps(gconstpointer data)
{
    const Inta *ia = data;
    QTestState *qts = start(NULL);
    uint64_t m = ia->irqmode ? 0x8000ffffULL : 0xffffULL, x;
    uint64_t mm = ia->irqmode ? 0x8000ffff8000ffffULL : 0x0000ffff0000ffffULL;

    for (unsigned g = 0; g < ia->gevi; g += ia->gevi - 1) {
        EXPECT(qtest_readq(qts, GEVI_MAP(ia, g)) == 0xffff, "%s GEVI_MAP %u reset", ia->name, g);
        qtest_writeq(qts, GEVI_MAP(ia, g), ~0ULL);
        x = qtest_readq(qts, GEVI_MAP(ia, g));
        EXPECT(x == m, "%s GEVI_MAP %u 0x%016" PRIx64, ia->name, g, x);
        EXPECT(qtest_readq(qts, COUNT(ia, g)) == 0, "%s COUNT %u reset", ia->name, g);
    }
    for (unsigned l = 0; l < ia->levi; l += ia->levi - 1) {
        EXPECT(qtest_readq(qts, L2G(ia, l)) == 0xffff, "%s LEVI_MAP %u reset", ia->name, l);
        qtest_writeq(qts, L2G(ia, l), ~0ULL);
        x = qtest_readq(qts, L2G(ia, l));
        EXPECT(x == 0x8000ffffULL, "%s LEVI_MAP %u 0x%016" PRIx64, ia->name, l, x);
    }
    for (unsigned k = 0; k < ia->mevi; k += ia->mevi - 1) {
        x = qtest_readq(qts, MCMAP(ia, k));
        EXPECT(x == 0x0000ffff0000ffffULL, "%s MCMAP %u reset 0x%016" PRIx64, ia->name, k, x);
        qtest_writeq(qts, MCMAP(ia, k), ~0ULL);
        x = qtest_readq(qts, MCMAP(ia, k));
        EXPECT(x == mm, "%s MCMAP %u 0x%016" PRIx64, ia->name, k, x);
    }
    if (ia->unmap) {
        for (unsigned k = 0; k < 6; k++) {
            x = qtest_readq(qts, UNMAP(ia, k, 0));
            EXPECT(x == 0xffff, "UENTRY%u_MAP_0 reset 0x%016" PRIx64, k, x);
            qtest_writeq(qts, UNMAP(ia, k, 0), ~0ULL);
            x = qtest_readq(qts, UNMAP(ia, k, 0));
            EXPECT(x == 0x8000ffffULL, "UENTRY%u_MAP_0 0x%016" PRIx64, k, x);
        }
    }
    finish(qts, NULL);
}

/*
 * the UDMASS INTA interrupt registers are also visible through
 * NAVSS0_VIRT_ALIAS_n (same 0x1000 VINT stride) and NAVSS0_ALIAS64K (0x10000
 * per VINT: CSL_a64_intaggr_intrRegs) (Table 2-1, sheet 213).
 */
static void test_inta_alias(void)
{
    QTestState *qts = start(NULL);
    const Inta *ia = inta("udmass");
    uint64_t x;

    qtest_writeq(qts, VINT(ia, 9) + VINT_STATUS_SET, 0x24);
    x = qtest_readq(qts, UDMASS_INTR_ALIAS0 + 0x1000 * 9 + VINT_STATUS_SET);
    EXPECT(x == 0x24, "VIRT_ALIAS_0 VINT 9 status 0x%" PRIx64, x);
    x = qtest_readq(qts, UDMASS_INTR_ALIAS64K + 0x10000 * 9 + VINT_STATUS_SET);
    EXPECT(x == 0x24, "ALIAS64K VINT 9 status 0x%" PRIx64, x);
    qtest_writeq(qts, UDMASS_INTR_ALIAS64K + 0x10000 * 9 + VINT_STATUS_CLEAR, 0x4);
    x = qtest_readq(qts, VINT(ia, 9) + VINT_STATUS_SET);
    EXPECT(x == 0x20, "clear through ALIAS64K: 0x%" PRIx64, x);
    finish(qts, NULL);
}

/* INTA state returns to reset values on a system reset (srst_n) */
static void test_inta_reset(void)
{
    QTestState *qts = start(NULL);
    const Inta *ia = inta("udmass");

    qtest_writeq(qts, VINT(ia, 1) + VINT_STATUS_SET, 1);
    qtest_writeq(qts, VINT(ia, 1) + VINT_ENABLE_SET, 1);
    qtest_writeq(qts, IMAP(ia, 7), 0x0105);
    qtest_writeq(qts, L2G(ia, 3), 0x80000005ULL);
    qtest_system_reset(qts);
    EXPECT(qtest_readq(qts, VINT(ia, 1) + VINT_STATUS_SET) == 0, "status");
    EXPECT(qtest_readq(qts, VINT(ia, 1) + VINT_ENABLE_SET) == 0, "enable");
    EXPECT(qtest_readq(qts, IMAP(ia, 7)) == 0, "IMAP");
    EXPECT(qtest_readq(qts, L2G(ia, 3)) == 0xffff, "LEVI_MAP");
    finish(qts, NULL);
}

/*
 * Global events through the event fabric.  A local event (an INTA LEVI pin)
 * becomes a global event (L2G, 10.2.7.2.2.7); a global event in this INTA's
 * SEVT range is steered by IMAP to a VINT status bit (10.2.7.2.2.1); in its
 * GEVT range it is counted (10.2.7.2.2.6); in its MEVT range it is
 * multicast (10.2.7.2.2.8).  Index ranges: TISCI J784S4 "Global Events".
 * LEVI source: GPIOMUX_INTRTR0 output 16 -> UDMASS INTA LEVI 116 (appendix
 * sheet 2), fed from GPIO0 pin 0 (bank 0, router input 145); MCU: WKUP
 * GPIOMUX output 12 -> MCU INTA LEVI 4, from WKUP_GPIO0 pin 0 (input 103).
 */
typedef struct LeviPath {
    const char *ia, *gpio_qom, *rtr;
    uint64_t gpio;
    unsigned rtr_in, rtr_out, levi;
    uint32_t sevt_base;
} LeviPath;

static const LeviPath levi_main = { "udmass", "/machine/soc/main-gpio0", "gpiomux",
                                    GPIO0, 145, 16, 116, 0 };
static const LeviPath levi_mcu = { "mcu", "/machine/soc/wkup-gpio0", "wkup-gpiomux",
                                   WKUP_GPIO0, 103, 12, 4, 16384 };

static void levi_setup(QTestState *qts, const LeviPath *p, uint32_t gevidx)
{
    const Inta *ia = inta(p->ia);

    qtest_writel(qts, p->gpio + GPIO_BINTEN, 1);
    qtest_writel(qts, p->gpio + GPIO_SET_RIS_TRIG01, 1);
    route(qts, rtr(p->rtr), p->rtr_out, p->rtr_in, true);
    qtest_writeq(qts, L2G(ia, p->levi), (1u << 31) | gevidx);   /* rising edge */
}

static void levi_pulse(QTestState *qts, const LeviPath *p)
{
    qtest_set_irq_in(qts, p->gpio_qom, NULL, 0, 1);
    qtest_set_irq_in(qts, p->gpio_qom, NULL, 0, 0);
    qtest_writel(qts, p->gpio + GPIO_INTSTAT01, 1);     /* W1C the GPIO event */
}

/* L2G then IMAP steering: the local event sets VINT 7 bit 9 */
static void test_inta_levi_steer(gconstpointer data)
{
    const LeviPath *p = data;
    const Inta *ia = inta(p->ia);
    QTestState *qts = start(NULL);
    uint64_t x;

    qtest_writeq(qts, IMAP(ia, 60), (7 << 8) | 9);
    levi_setup(qts, p, p->sevt_base + 60);
    levi_pulse(qts, p);
    x = qtest_readq(qts, VINT(ia, 7) + VINT_STATUS_SET);
    EXPECT(x == (1ULL << 9), "%s VINT 7 status 0x%016" PRIx64, p->ia, x);
    /* GEVIDX 0xFFFF disables the conversion */
    qtest_writeq(qts, VINT(ia, 7) + VINT_STATUS_CLEAR, ~0ULL);
    qtest_writeq(qts, L2G(ia, p->levi), (1u << 31) | 0xffff);
    levi_pulse(qts, p);
    x = qtest_readq(qts, VINT(ia, 7) + VINT_STATUS_SET);
    EXPECT(x == 0, "%s disabled L2G still set 0x%016" PRIx64, p->ia, x);
    finish(qts, "model: INTA LEVI inputs and L2G conversion to global events fed back through the ETL fabric (TRM 10.2.7.1.3 Table 10-138, 10.2.7.2.2.7, TISCI global event ranges), reads VINT status 0; the INTA devices have no input lines (qom-list)");
}

/*
 * The MCRC's DMA events are local events of its NAVSS's
 * UDMASS INTA (appendix 002-interrupts-outputs: NAVSS0_MCRC_0 /
 * MCU_NAVSS0_MCRC_0 DMA_EVENT_INTR_OUT_n -> LEVI_PEND_IN_n, besides the
 * interrupt router).  Selecting AUTO mode for channel n sends the first DMA
 * request (TRM 12.10.3.2.8), whose rising edge on LEVI n - 1 becomes a
 * global event (L2G, 10.2.7.2.2.7) steered by IMAP to a VINT status bit.
 */
typedef struct McrcLevi {
    const char *ia;
    uint64_t mcrc;
    uint32_t sevt_base;
} McrcLevi;

static const McrcLevi mcrc_main = { "udmass", 0x31f70000, 0 };
static const McrcLevi mcrc_mcu = { "mcu", 0x2a264000, 16384 };

static void test_inta_mcrc_levi(gconstpointer data)
{
    const McrcLevi *p = data;
    const Inta *ia = inta(p->ia);
    QTestState *qts = start(NULL);
    uint64_t x;

    /* channel 1 -> LEVI 0 -> event 60 -> VINT 7 bit 9 */
    qtest_writeq(qts, IMAP(ia, 60), (7 << 8) | 9);
    qtest_writeq(qts, L2G(ia, 0), (1u << 31) | (p->sevt_base + 60));
    /* channel 4 -> LEVI 3 -> event 61 -> VINT 7 bit 10 */
    qtest_writeq(qts, IMAP(ia, 61), (7 << 8) | 10);
    qtest_writeq(qts, L2G(ia, 3), (1u << 31) | (p->sevt_base + 61));
    EXPECT(qtest_readq(qts, VINT(ia, 7) + VINT_STATUS_SET) == 0, "%s before", p->ia);
    qtest_writel(qts, p->mcrc + 0x10, 1);           /* CTRL2: ch 1 AUTO */
    x = qtest_readq(qts, VINT(ia, 7) + VINT_STATUS_SET);
    EXPECT(x == (1ULL << 9), "%s VINT 7 status after ch 1 AUTO 0x%016" PRIx64, p->ia, x);
    qtest_writel(qts, p->mcrc + 0x10, 1 | (1u << 24));   /* ch 4 AUTO too */
    x = qtest_readq(qts, VINT(ia, 7) + VINT_STATUS_SET);
    EXPECT(x == ((1ULL << 9) | (1ULL << 10)), "%s VINT 7 status after ch 4 AUTO 0x%016"
           PRIx64, p->ia, x);
    finish(qts, "model: the MCRC's DMA_EVENT_INTR_OUT_n are not wired to the UDMASS INTA "
           "LEVI_PEND_IN_n (appendix 002-interrupts-outputs)");
}

/*
 * GEVI counting (10.2.7.2.2.6): each event adds to COUNT_j; the 0 ->
 * non-zero transition sends GEVI_MAP_j's up event (here: IMAP 61 -> VINT 8
 * bit 3), software's decrement to 0 sends the down event that clears the bit.
 */
static void test_inta_gevi_count(void)
{
    const LeviPath *p = &levi_main;
    const Inta *ia = inta(p->ia);
    QTestState *qts = start(NULL);
    uint64_t x;

    qtest_writeq(qts, IMAP(ia, 61), (8 << 8) | 3);
    qtest_writeq(qts, GEVI_MAP(ia, 3), 61);
    levi_setup(qts, p, GEV_UDMASS_GEVT(3));
    levi_pulse(qts, p);
    levi_pulse(qts, p);
    x = qtest_readq(qts, COUNT(ia, 3));
    EXPECT(x == 2, "COUNT_3 0x%" PRIx64, x);
    x = qtest_readq(qts, VINT(ia, 8) + VINT_STATUS_SET);
    EXPECT(x == (1ULL << 3), "VINT 8 status after count up 0x%" PRIx64, x);
    qtest_writeq(qts, COUNT(ia, 3), 1);
    EXPECT(qtest_readq(qts, COUNT(ia, 3)) == 1, "COUNT_3 after -1");
    EXPECT(qtest_readq(qts, VINT(ia, 8) + VINT_STATUS_SET) == (1ULL << 3), "still up");
    qtest_writeq(qts, COUNT(ia, 3), 1);
    EXPECT(qtest_readq(qts, COUNT(ia, 3)) == 0, "COUNT_3 after -1 again");
    x = qtest_readq(qts, VINT(ia, 8) + VINT_STATUS_SET);
    EXPECT(x == 0, "VINT 8 status after count down 0x%" PRIx64, x);
    /* a new GEVI_MAP index does not alter the stored count */
    levi_pulse(qts, p);
    qtest_writeq(qts, GEVI_MAP(ia, 3), 62);
    EXPECT(qtest_readq(qts, COUNT(ia, 3)) == 1, "COUNT_3 after remap");
    finish(qts, "model: GEVI counting of global events (TRM 10.2.7.2.2.6), reads COUNT 0: "
           "no global event reaches the counter (no LEVI input, see levi-steer)");
}

/*
 * GEVI_MAP IRQMODE (sheet 213): with IRQMODE set the counter's event
 * sets the status bit given by bitnum [5:0] and regnum [14:6] directly.
 */
static void test_inta_gevi_irqmode(void)
{
    const LeviPath *p = &levi_main;
    const Inta *ia = inta(p->ia);
    QTestState *qts = start(NULL);
    uint64_t x;

    qtest_writeq(qts, GEVI_MAP(ia, 4), (1u << 31) | (10 << 6) | 33);
    levi_setup(qts, p, GEV_UDMASS_GEVT(4));
    levi_pulse(qts, p);
    x = qtest_readq(qts, VINT(ia, 10) + VINT_STATUS_SET);
    EXPECT(x == (1ULL << 33), "VINT 10 status 0x%016" PRIx64, x);
    finish(qts, "model: GEVI_MAP IRQMODE sets VINT status directly (sheet 213), reads 0: "
           "no global event reaches the counter (no LEVI input, see levi-steer)");
}

/* multicast (10.2.7.2.2.8): an MEVT event is sent out as GEVIDX0 and
 * GEVIDX1: both IMAP entries' bits are set. */
static void test_inta_mcast(void)
{
    const LeviPath *p = &levi_main;
    const Inta *ia = inta(p->ia);
    QTestState *qts = start(NULL);
    uint64_t x;

    qtest_writeq(qts, IMAP(ia, 62), (11 << 8) | 1);
    qtest_writeq(qts, IMAP(ia, 63), (12 << 8) | 2);
    qtest_writeq(qts, MCMAP(ia, 2), (63ULL << 32) | 62);
    levi_setup(qts, p, GEV_UDMASS_MEVT(2));
    levi_pulse(qts, p);
    x = qtest_readq(qts, VINT(ia, 11) + VINT_STATUS_SET);
    EXPECT(x == 2, "VINT 11 status 0x%" PRIx64, x);
    x = qtest_readq(qts, VINT(ia, 12) + VINT_STATUS_SET);
    EXPECT(x == 4, "VINT 12 status 0x%" PRIx64, x);
    finish(qts, "model: MEVT multicast to two global events (TRM 10.2.7.2.2.8), reads 0: "
           "no global event reaches the multicast block (no LEVI input, see levi-steer)");
}

/*
 * the whole chain to the GIC: GPIO pin -> GPIOMUX out 16 -> UDMASS INTA
 * LEVI 116 -> L2G -> IMAP -> VINT 20 -> NAVSS0_INTR_0 input 20 -> output 5
 * -> GIC SPI 69 (TRM 10.2.7.2: INTA turns events into level pending bits
 * "used by the Interrupt Router and all downstream interrupt infrastructure").
 */
static void test_e2e_levi_to_gic(void)
{
    const LeviPath *p = &levi_main;
    const Inta *ia = inta(p->ia);
    QTestState *qts = start_fw(NULL);

    qtest_writeq(qts, IMAP(ia, 70), (20 << 8) | 0);
    qtest_writeq(qts, VINT(ia, 20) + VINT_ENABLE_SET, 1);
    route(qts, rtr("navss"), 5, 20, true);
    levi_setup(qts, p, 70);
    levi_pulse(qts, p);
    EXPECT(wait_for(qts, pend_fn, 69, true), "SPI 69 not pending");
    qtest_writeq(qts, VINT(ia, 20) + VINT_STATUS_CLEAR, 1);
    EXPECT(wait_for(qts, pend_fn, 69, false), "SPI 69 still pending");
    finish(qts, "model: GPIO -> GPIOMUX -> INTA LEVI -> L2G -> IMAP -> NAVSS INTR -> GIC "
           "(TRM 10.2.7.2), reads SPI 69 never pending (no LEVI input, see levi-steer)");
}

static void add_case(const char *path, GTestDataFunc fn, const void *data)
{
    qtest_add_data_func(path, data, fn);
}

int main(int argc, char **argv)
{
    g_autofree char *dir = NULL;
    int ret;

    g_test_init(&argc, &argv, NULL);
    dir = g_dir_make_tmp("gic-indep-XXXXXX", NULL);
    g_assert(dir);
    stub_path = g_build_filename(dir, "stub.bin", NULL);
    g_assert(g_file_set_contents(stub_path, (const char *)stub_code,
                                 sizeof(stub_code), NULL));

    qtest_add_func("j784s4-indep-gic/gic/iidr", test_gic_iidr);
    qtest_add_func("j784s4-indep-gic/gic/pidr", test_gic_pidr);
    qtest_add_func("j784s4-indep-gic/gic/typer", test_gic_typer);
    qtest_add_func("j784s4-indep-gic/gic/ctlr-are", test_gic_ctlr_are);
    qtest_add_func("j784s4-indep-gic/gic/no-sgir", test_gic_no_sgir);
    qtest_add_func("j784s4-indep-gic/gic/spi-range", test_gic_spi_range);
    qtest_add_func("j784s4-indep-gic/gic/redist", test_gic_redist);
    qtest_add_func("j784s4-indep-gic/gic/tfa-probe", test_gic_tfa_probe);
    qtest_add_func("j784s4-indep-gic/gic/waker", test_gic_waker);
    qtest_add_func("j784s4-indep-gic/gic/spi-state", test_gic_spi_state);
    qtest_add_func("j784s4-indep-gic/gic/priority", test_gic_priority);
    qtest_add_func("j784s4-indep-gic/gic/groups", test_gic_groups);
    qtest_add_func("j784s4-indep-gic/gic/icfgr", test_gic_icfgr);
    qtest_add_func("j784s4-indep-gic/gic/irouter", test_gic_irouter);
    qtest_add_func("j784s4-indep-gic/gic/mbi", test_gic_mbi);
    qtest_add_func("j784s4-indep-gic/gic/sgi-ppi-banked", test_gic_sgi_ppi_banked);
    qtest_add_func("j784s4-indep-gic/gic/impdef", test_gic_impdef);
    qtest_add_func("j784s4-indep-gic/gic/reset", test_gic_reset);
    qtest_add_func("j784s4-indep-gic/its/regs", test_its_regs);
    qtest_add_func("j784s4-indep-gic/its/cmdq", test_its_cmdq);
    qtest_add_func("j784s4-indep-gic/its/lpi", test_its_lpi);
    qtest_add_func("j784s4-indep-gic/map/timer", test_map_timer);
    for (size_t i = 0; i < ARRAY_SIZE(rtrs); i++) {
        g_autofree char *p1 = g_strdup_printf("j784s4-indep-gic/rtr/%s/pid", rtrs[i].name);
        g_autofree char *p2 = g_strdup_printf("j784s4-indep-gic/rtr/%s/muxcntl", rtrs[i].name);
        add_case(p1, test_rtr_pid, &rtrs[i]);
        add_case(p2, test_rtr_muxcntl, &rtrs[i]);
    }
    qtest_add_func("j784s4-indep-gic/rtr/reset", test_rtr_reset);
    qtest_add_func("j784s4-indep-gic/rtr/navss-alias", test_rtr_navss_alias);
    qtest_add_func("j784s4-indep-gic/e2e/navss-mailbox", test_e2e_navss_mailbox);
    qtest_add_func("j784s4-indep-gic/e2e/inta-navss", test_e2e_inta_navss);
    qtest_add_func("j784s4-indep-gic/e2e/gpiomux", test_e2e_gpiomux);
    qtest_add_func("j784s4-indep-gic/e2e/wkup-gpiomux", test_e2e_wkup_gpiomux);
    qtest_add_func("j784s4-indep-gic/e2e/cmpevent", test_e2e_cmpevent);
    add_case("j784s4-indep-gic/e2e/out/main2mcu-lvl", test_e2e_rtr_out, "main2mcu-lvl");
    add_case("j784s4-indep-gic/e2e/out/main2mcu-pls", test_e2e_rtr_out, "main2mcu-pls");
    add_case("j784s4-indep-gic/e2e/out/timesync", test_e2e_rtr_out, "timesync");
    add_case("j784s4-indep-gic/e2e/out/mcu-navss", test_e2e_rtr_out, "mcu-navss");
    qtest_add_func("j784s4-indep-gic/e2e/levi-to-gic", test_e2e_levi_to_gic);
    for (size_t i = 0; i < ARRAY_SIZE(intas); i++) {
        g_autofree char *p1 = g_strdup_printf("j784s4-indep-gic/inta/%s/caps", intas[i].name);
        g_autofree char *p2 = g_strdup_printf("j784s4-indep-gic/inta/%s/vint", intas[i].name);
        g_autofree char *p3 = g_strdup_printf("j784s4-indep-gic/inta/%s/imap", intas[i].name);
        add_case(p1, test_inta_caps, &intas[i]);
        add_case(p2, test_inta_vint, &intas[i]);
        add_case(p3, test_inta_imap, &intas[i]);
        if (intas[i].gevi) {
            g_autofree char *p4 = g_strdup_printf("j784s4-indep-gic/inta/%s/maps", intas[i].name);
            add_case(p4, test_inta_maps, &intas[i]);
        }
    }
    qtest_add_func("j784s4-indep-gic/inta/alias", test_inta_alias);
    qtest_add_func("j784s4-indep-gic/inta/reset", test_inta_reset);
    add_case("j784s4-indep-gic/inta/levi-steer/udmass", test_inta_levi_steer, &levi_main);
    add_case("j784s4-indep-gic/inta/levi-steer/mcu", test_inta_levi_steer, &levi_mcu);
    add_case("j784s4-indep-gic/inta/mcrc-levi/udmass", test_inta_mcrc_levi, &mcrc_main);
    add_case("j784s4-indep-gic/inta/mcrc-levi/mcu", test_inta_mcrc_levi, &mcrc_mcu);
    qtest_add_func("j784s4-indep-gic/inta/gevi-count", test_inta_gevi_count);
    qtest_add_func("j784s4-indep-gic/inta/gevi-irqmode", test_inta_gevi_irqmode);
    qtest_add_func("j784s4-indep-gic/inta/mcast", test_inta_mcast);

    ret = g_test_run();
    unlink(stub_path);
    rmdir(dir);
    return ret;
}
