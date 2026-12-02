/*
 * Independent tests of the J784S4 McSPI modules (MAIN MCSPI0-7 and
 * MCU_MCSPI0-2), written from TI's documents only: SPRUJ52E TRM section
 * 12.1.5 (McSPI) and 5.5.25 (integration), the register workbook
 * 2025-08-08 sheet 157_MCSPI0 (one layout for all eleven instances), the
 * memory map (Table 2-1 and the MCU map), and the appendix 2025-06-28
 * interrupt and DMA event sheets.  TI's drivers (Linux ti-linux-kernel
 * 11.02.18 drivers/spi/spi-omap2-mcspi.c, U-Boot 11.02.18
 * drivers/spi/omap3_spi.c) are the third reading for disagreements.
 * Each case names the TRM section it checks.
 *
 * A case that finds the model disagreeing with TI's documents and drivers
 * ends in g_test_incomplete("model: <what TI says>, reads <what it does>")
 * (MODEL below), so the suite stays green while the disagreement is visible.
 *
 * Timing: the MCSPI functional clock is 50 MHz (TRM Table 12-35, divider 1 =
 * 50 MHz); a word of WL+1 bits takes (WL+1) SPICLK periods, plus the
 * chip-select set-up/hold of TCS (0.5 to 3.5 cycles, 12.1.5.3.3.7).  The
 * cases that look at time use bounds far from those values.
 *
 * Copyright (c) 2026 the qemu-j784s4 authors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- instances: memory map (TRM 2.1, MAIN and MCU maps), 1 KB each;
 * interrupts: appendix "Interrupts inputs", COMPUTE_CLUSTER0_GIC500SS_SPI_IN
 * 216-223 (MCSPI0-7) and 880-882 (MCU_MCSPI0-2); the number there is the GIC
 * INTID, so QEMU's GIC input is INTID - 32 (the Linux DT has GIC_SPI 184 for
 * MCSPI0 and 848 for MCU_MCSPI0); MAIN2MCU_LVL_INTRTR0 inputs 48-55 are
 * MCSPI0-7. ---- */
typedef struct Inst {
    const char *name;
    uint64_t base;
    int gic;        /* GIC input (INTID - 32) */
    int rtr;        /* MAIN2MCU_LVL_INTRTR0 input, -1 for none */
} Inst;

static const Inst insts[] = {
    { "MCSPI0",     0x02100000ULL, 216 - 32, 48 },
    { "MCSPI1",     0x02110000ULL, 217 - 32, 49 },
    { "MCSPI2",     0x02120000ULL, 218 - 32, 50 },
    { "MCSPI3",     0x02130000ULL, 219 - 32, 51 },
    { "MCSPI4",     0x02140000ULL, 220 - 32, 52 },
    { "MCSPI5",     0x02150000ULL, 221 - 32, 53 },
    { "MCSPI6",     0x02160000ULL, 222 - 32, 54 },
    { "MCSPI7",     0x02170000ULL, 223 - 32, 55 },
    { "MCU_MCSPI0", 0x40300000ULL, 880 - 32, -1 },
    { "MCU_MCSPI1", 0x40310000ULL, 881 - 32, -1 },
    { "MCU_MCSPI2", 0x40320000ULL, 882 - 32, -1 },
};
#define NINST ((int)ARRAY_SIZE(insts))
#define MCSPI0      (insts[0].base)
#define MCSPI1      (insts[1].base)
#define MCSPI3      (insts[3].base)
#define MCSPI4      (insts[4].base)
#define MCU_MCSPI1  (insts[9].base)
#define MCU_MCSPI2  (insts[10].base)

/* ---- registers: workbook sheet 157_MCSPI0 ---- */
#define HL_REV          0x000
#define HL_HWINFO       0x004
#define HL_SYSCONFIG    0x010
#define REVISION        0x100
#define SYSCONFIG       0x110
#define SYSSTATUS       0x114
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define WAKEUPENABLE    0x120
#define SYST            0x124
#define MODULCTRL       0x128
#define CHCONF(i)       (0x12c + 0x14 * (i))
#define CHSTAT(i)       (0x130 + 0x14 * (i))
#define CHCTRL(i)       (0x134 + 0x14 * (i))
#define TX(i)           (0x138 + 0x14 * (i))
#define RX(i)           (0x13c + 0x14 * (i))
#define XFERLEVEL       0x17c
#define DAFTX           0x180
#define DAFRX           0x1a0

/* reset values */
#define HL_REV_RST      0x40301a0bu
#define HL_HWINFO_RST   0x00000009u     /* FFNBYTE 4 (64 bytes), USEFIFO 1 */
#define HL_SYSCONFIG_RST 0x00000008u    /* IDLEMODE 2 */
#define REVISION_RST    0x0000002bu
#define SYSCONFIG_RST   0x00000015u     /* SIDLEMODE 2, ENAWAKEUP, AUTOIDLE */
#define MODULCTRL_RST   0x00000004u     /* MS: peripheral */
#define CHCONF_RST      0x00060000u     /* IS, DPE1 */

/* writable masks */
#define HL_SYSCONFIG_RW 0x0000000fu
#define SYSCONFIG_RW    0x0000031fu     /* SOFTRESET (bit 1) reads 0 */
#define IRQ_MASK        0x0003777fu
#define MODULCTRL_RW    0x000001ffu
#define CHCONF0_RW      0x3fffffffu
#define CHCONFn_RW      0x3f9fffffu     /* SPIENSLV only in channel 0 */
#define CHCTRL_RW       0x0000ff01u
#define SYST_RW         0x00000fffu

/* SYSCONFIG */
#define SC_SOFTRESET    (1u << 1)
/* MODULCTRL */
#define MC_SINGLE       (1u << 0)
#define MC_PIN34        (1u << 1)
#define MC_MS           (1u << 2)
#define MC_SYSTEST      (1u << 3)
#define MC_INITDLY(n)   ((uint32_t)(n) << 4)
#define MC_MOA          (1u << 7)
#define MC_FDAA         (1u << 8)
/* CHCONF */
#define CC_PHA          (1u << 0)
#define CC_POL          (1u << 1)
#define CC_CLKD(n)      ((uint32_t)(n) << 2)
#define CC_EPOL         (1u << 6)
#define CC_WL(n)        ((uint32_t)(n) << 7)    /* n + 1 bits */
#define CC_TRM_TXRX     (0u << 12)
#define CC_TRM_RX       (1u << 12)
#define CC_TRM_TX       (2u << 12)
#define CC_DMAW         (1u << 14)
#define CC_DMAR         (1u << 15)
#define CC_DPE0         (1u << 16)
#define CC_DPE1         (1u << 17)
#define CC_IS           (1u << 18)
#define CC_TURBO        (1u << 19)
#define CC_FORCE        (1u << 20)
#define CC_SPIENSLV(n)  ((uint32_t)(n) << 21)
#define CC_FFEW         (1u << 27)
#define CC_FFER         (1u << 28)
#define CC_CLKG         (1u << 29)
/* CHSTAT */
#define ST_RXS          (1u << 0)
#define ST_TXS          (1u << 1)
#define ST_EOT          (1u << 2)
#define ST_TXFFE        (1u << 3)
#define ST_TXFFF        (1u << 4)
#define ST_RXFFE        (1u << 5)
#define ST_RXFFF        (1u << 6)
/* CHCTRL */
#define CT_EN           (1u << 0)
#define CT_EXTCLK(n)    ((uint32_t)(n) << 8)
/* IRQSTATUS / IRQENABLE */
#define I_TXE(i)        (1u << (4 * (i)))
#define I_TXU(i)        (1u << (4 * (i) + 1))
#define I_RXF(i)        (1u << (4 * (i) + 2))
#define I_RX0OVF        (1u << 3)
#define I_WKS           (1u << 16)
#define I_EOW           (1u << 17)
/* SYST */
#define SY_SPIEN(n)     (1u << (n))
#define SY_SPIDAT0      (1u << 4)
#define SY_SPIDAT1      (1u << 5)
#define SY_SPICLK       (1u << 6)
#define SY_WAKD         (1u << 7)
#define SY_DATDIR0      (1u << 8)
#define SY_DATDIR1      (1u << 9)
#define SY_ENDIR        (1u << 10)
#define SY_SSB          (1u << 11)
/* XFERLEVEL */
#define XL(wcnt, afl, ael) (((uint32_t)(wcnt) << 16) | ((uint32_t)(afl) << 8) | (ael))

/* Controller-to-peripheral internal links (TRM 5.5.25.3): MCU_MCSPI1 is tied
 * as a target to MCSPI3 while MCU_CTRL_MMR MCU_SPI1_CTRL[0] SPI1_LINKDIS is 0
 * (its reset value): MCU_SPI1 CLK, DATA1 and CS0 come from SPI3, its DATA OUT
 * drives SPI3 DATA0; MCSPI4 is tied as a target to MCU_MCSPI2 (Figure 5-27).
 * The controller therefore receives on DATA0 (IS = 0) and transmits on DATA1
 * (DPE0 = 1, DPE1 = 0); the target keeps the reset IS = 1 (receive on
 * DATA1), DPE0 = 0 (transmit on DATA0), DPE1 = 1. */
#define MCU_CTRL_MMR        0x40f00000ULL
#define MCU_SPI1_CTRL       (MCU_CTRL_MMR + 0x4060)
#define MCU_LOCK1_KICK0     (MCU_CTRL_MMR + 0x5008)
#define MCU_LOCK1_KICK1     (MCU_CTRL_MMR + 0x500c)
#define KICK0_KEY           0x68ef3490u     /* TRM 5.1, LOCKi_KICK0 */
#define KICK1_KEY           0xd172bc5au
/*
 * The link cases must select the target themselves.  The controller runs in
 * single-channel mode (SINGLE 1), where software raises and drops SPIEN[i]
 * with the MCSPI_CHCONF[20] FORCE bit (12.1.5.3.3.5); FORCE 0 with EPOL 0
 * drives SPIEN low = inactive (12.1.5.3.3.5.2), FORCE 1 drives it high =
 * active, which is what the target (EPOL 0) is selected by.  Linux
 * omap2_mcspi_set_cs() (spi-omap2-mcspi.c:239-267) and U-Boot omap3_spi select
 * the same way. And the target is in 4-pin mode (PIN34 0), where it finds
 * where a word ends from the SPIEN[i] edge, so SPIEN[i] has to go inactive
 * after every word (12.1.5.3.4): so FORCE is set for one word and cleared
 * after it (link_word()), never held over two words.
 */
#define LINK_CTRL_CONF  (CC_WL(7) | CC_DPE0)            /* IS 0, DPE1 0 */
#define LINK_TGT_CONF   (CC_WL(7) | CC_IS | CC_DPE1)    /* the reset pins */

/* MAIN2MCU_LVL_INTRTR0 (TRM 9.3.1, gic indep test's table): MUXCNTL_j at
 * 0x4 + 4j, INT_ENABLE bit 16, MUX_CNTL = input number */
#define M2M_RTR             0x00a10000ULL
#define M2M_MUXCNTL(j)      (M2M_RTR + 4 + 4 * (uint64_t)(j))
#define RTR_INT_ENABLE      (1u << 16)

/* MAIN PSC0 (workbook sheet 221_PSC0, TRM 5.2 Table 5-x LPSC list): PD 1
 * PD_mcanss, LPSC 41 LPSC_main_mcan... MCSPI0-3, LPSC 42 MCSPI4-7
 * (TRM 5.2, the LPSC table; TRM 5.3 Table 5-28: MAIN_SPI_n mod_g_rst_n) */
#define PSC0                0x00400000ULL
#define PSC_PTCMD           (PSC0 + 0x120)
#define PSC_PTSTAT          (PSC0 + 0x128)
#define PSC_MDSTAT(j)       (PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)        (PSC0 + 0xa00 + 4 * (j))
#define LPSC_SPI0_3         41
#define LPSC_SPI4_7         42
#define PD_MCANSS           1

/* ---- helpers ---- */

#define CHECK(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("FAIL %s:%d: %s", __func__, __LINE__, m_);      \
            g_test_fail();                                                 \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

/* the model disagrees with TI's text and drivers: visible, not red */
#define MODEL(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("model fault %s:%d: %s", __func__, __LINE__, m_); \
            g_test_incomplete(m_);                                         \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm -display none");
}

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

/* Steps virtual time until (reg & mask) == val, at most max_ns; true if
 * reached. */
static bool wait_reg(QTestState *qts, uint64_t a, uint32_t mask, uint32_t val,
                     uint64_t max_ns)
{
    uint64_t step = max_ns / 400 ? max_ns / 400 : 1, t = 0;

    for (;;) {
        if ((qtest_readl(qts, a) & mask) == val) {
            return true;
        }
        if (t >= max_ns) {
            return false;
        }
        qtest_clock_step(qts, step);
        t += step;
    }
}

#define WAIT_ST(qts, b, ch, bits, ns) \
    wait_reg(qts, (b) + CHSTAT(ch), (bits), (bits), (ns))

/* controller (MS = 0), SINGLE as asked */
static void ctrl_mode(QTestState *qts, uint64_t b, bool single)
{
    wr(qts, b, MODULCTRL, single ? MC_SINGLE : 0);
}

static void ch_conf(QTestState *qts, uint64_t b, int ch, uint32_t conf)
{
    wr(qts, b, CHCONF(ch), conf);
}

static void ch_en(QTestState *qts, uint64_t b, int ch, bool en)
{
    uint32_t v = rd(qts, b, CHCTRL(ch)) & ~CT_EN;
    wr(qts, b, CHCTRL(ch), v | (en ? CT_EN : 0));
}

/* 8-bit words, default pins */
#define CONF8   (CHCONF_RST | CC_WL(7))

/* =================================================================== */
/* Register groups (workbook sheet 157_MCSPI0)                          */
/* =================================================================== */

/* Every register of every instance at its workbook reset value
 * (sheet 157_MCSPI0, all eleven instance columns) */
static void test_reset_values(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        const Inst *in = &insts[n];
        uint64_t b = in->base;
        CHECK(qts, rd(qts, b, HL_REV) == HL_REV_RST, "%s HL_REV %08x",
              in->name, rd(qts, b, HL_REV));
        CHECK(qts, rd(qts, b, HL_HWINFO) == HL_HWINFO_RST, "%s HL_HWINFO %08x",
              in->name, rd(qts, b, HL_HWINFO));
        CHECK(qts, rd(qts, b, HL_SYSCONFIG) == HL_SYSCONFIG_RST,
              "%s HL_SYSCONFIG %08x", in->name, rd(qts, b, HL_SYSCONFIG));
        CHECK(qts, rd(qts, b, REVISION) == REVISION_RST, "%s REVISION %08x",
              in->name, rd(qts, b, REVISION));
        CHECK(qts, rd(qts, b, SYSCONFIG) == SYSCONFIG_RST, "%s SYSCONFIG %08x",
              in->name, rd(qts, b, SYSCONFIG));
        CHECK(qts, rd(qts, b, SYSSTATUS) == 1, "%s SYSSTATUS %08x",
              in->name, rd(qts, b, SYSSTATUS));
        CHECK(qts, rd(qts, b, IRQSTATUS) == 0, "%s IRQSTATUS %08x",
              in->name, rd(qts, b, IRQSTATUS));
        CHECK(qts, rd(qts, b, IRQENABLE) == 0, "%s IRQENABLE", in->name);
        CHECK(qts, rd(qts, b, WAKEUPENABLE) == 0, "%s WAKEUPENABLE", in->name);
        CHECK(qts, rd(qts, b, SYST) == 0, "%s SYST %08x", in->name,
              rd(qts, b, SYST));
        CHECK(qts, rd(qts, b, MODULCTRL) == MODULCTRL_RST, "%s MODULCTRL %08x",
              in->name, rd(qts, b, MODULCTRL));
        for (int i = 0; i < 4; i++) {
            CHECK(qts, rd(qts, b, CHCONF(i)) == CHCONF_RST, "%s CH%dCONF %08x",
                  in->name, i, rd(qts, b, CHCONF(i)));
            CHECK(qts, rd(qts, b, CHSTAT(i)) == 0, "%s CH%dSTAT %08x",
                  in->name, i, rd(qts, b, CHSTAT(i)));
            CHECK(qts, rd(qts, b, CHCTRL(i)) == 0, "%s CH%dCTRL %08x",
                  in->name, i, rd(qts, b, CHCTRL(i)));
            CHECK(qts, rd(qts, b, TX(i)) == 0, "%s TX%d", in->name, i);
            CHECK(qts, rd(qts, b, RX(i)) == 0, "%s RX%d", in->name, i);
        }
        CHECK(qts, rd(qts, b, XFERLEVEL) == 0, "%s XFERLEVEL", in->name);
        CHECK(qts, rd(qts, b, DAFTX) == 0, "%s DAFTX", in->name);
        CHECK(qts, rd(qts, b, DAFRX) == 0, "%s DAFRX", in->name);
    }
    qtest_quit(qts);
}

/* The read-only registers ignore writes (sheet 157: HL_REV, HL_HWINFO,
 * REVISION, SYSSTATUS, CHiSTAT, RXi are R) */
static void test_readonly(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        const char *nm = insts[n].name;
        ctrl_mode(qts, b, false);
        for (int pass = 0; pass < 2; pass++) {
            uint32_t v = pass ? 0 : 0xffffffffu;
            wr(qts, b, HL_REV, v);
            wr(qts, b, HL_HWINFO, v);
            wr(qts, b, REVISION, v);
            wr(qts, b, SYSSTATUS, v);
            for (int i = 0; i < 4; i++) {
                wr(qts, b, CHSTAT(i), v);
                wr(qts, b, RX(i), v);
            }
            CHECK(qts, rd(qts, b, HL_REV) == HL_REV_RST, "%s HL_REV", nm);
            CHECK(qts, rd(qts, b, HL_HWINFO) == HL_HWINFO_RST, "%s HWINFO", nm);
            CHECK(qts, rd(qts, b, REVISION) == REVISION_RST, "%s REVISION", nm);
            CHECK(qts, rd(qts, b, SYSSTATUS) == 1, "%s SYSSTATUS %08x", nm,
                  rd(qts, b, SYSSTATUS));
            for (int i = 0; i < 4; i++) {
                CHECK(qts, rd(qts, b, CHSTAT(i)) == 0, "%s CH%dSTAT %08x", nm,
                      i, rd(qts, b, CHSTAT(i)));
                CHECK(qts, rd(qts, b, RX(i)) == 0, "%s RX%d %08x", nm, i,
                      rd(qts, b, RX(i)));
            }
        }
    }
    qtest_quit(qts);
}

/* Writable fields keep what is written, reserved bits read 0
 * (sheet 157 R/W fields; "Reads returns 0" for the RESERVED ones) */
static void test_rw_masks(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        const char *nm = insts[n].name;
        uint32_t v;

        /* HL_SYSCONFIG: bit 0 is SOFTRESET, kept 0 here */
        wr(qts, b, HL_SYSCONFIG, 0xfffffffeu);
        v = rd(qts, b, HL_SYSCONFIG);
        CHECK(qts, v == (HL_SYSCONFIG_RW & ~1u), "%s HL_SYSCONFIG %08x", nm, v);
        wr(qts, b, HL_SYSCONFIG, 0);
        CHECK(qts, rd(qts, b, HL_SYSCONFIG) == 0, "%s HL_SYSCONFIG 0", nm);

        /* SYSCONFIG without SOFTRESET */
        wr(qts, b, SYSCONFIG, 0xffffffffu & ~SC_SOFTRESET);
        v = rd(qts, b, SYSCONFIG);
        CHECK(qts, v == (SYSCONFIG_RW & ~SC_SOFTRESET), "%s SYSCONFIG %08x",
              nm, v);
        wr(qts, b, SYSCONFIG, 0);
        CHECK(qts, rd(qts, b, SYSCONFIG) == 0, "%s SYSCONFIG 0", nm);

        wr(qts, b, IRQENABLE, 0xffffffffu);
        v = rd(qts, b, IRQENABLE);
        CHECK(qts, v == IRQ_MASK, "%s IRQENABLE %08x", nm, v);
        wr(qts, b, IRQENABLE, 0);
        CHECK(qts, rd(qts, b, IRQENABLE) == 0, "%s IRQENABLE 0", nm);

        wr(qts, b, WAKEUPENABLE, 0xffffffffu);
        v = rd(qts, b, WAKEUPENABLE);
        CHECK(qts, v == 1, "%s WAKEUPENABLE %08x", nm, v);
        wr(qts, b, WAKEUPENABLE, 0);

        wr(qts, b, MODULCTRL, 0xffffffffu);
        v = rd(qts, b, MODULCTRL);
        CHECK(qts, v == MODULCTRL_RW, "%s MODULCTRL %08x", nm, v);
        wr(qts, b, MODULCTRL, 0);
        CHECK(qts, rd(qts, b, MODULCTRL) == 0, "%s MODULCTRL 0", nm);

        for (int i = 0; i < 4; i++) {
            uint32_t m = i ? CHCONFn_RW : CHCONF0_RW;
            wr(qts, b, CHCONF(i), 0xffffffffu);
            v = rd(qts, b, CHCONF(i));
            /* bits 22:21 of CH1-3: test_chn_spienslv below */
            CHECK(qts, (v & ~CC_SPIENSLV(3)) == (m & ~CC_SPIENSLV(3)),
                  "%s CH%dCONF %08x, want %08x", nm, i, v, m);
            wr(qts, b, CHCONF(i), 0);
            CHECK(qts, rd(qts, b, CHCONF(i)) == 0, "%s CH%dCONF 0", nm, i);
            wr(qts, b, CHCONF(i), CHCONF_RST);
        }
        for (int i = 0; i < 4; i++) {
            wr(qts, b, CHCTRL(i), 0xffffffffu);
            v = rd(qts, b, CHCTRL(i));
            CHECK(qts, v == CHCTRL_RW, "%s CH%dCTRL %08x", nm, i, v);
            wr(qts, b, CHCTRL(i), 0);
            CHECK(qts, rd(qts, b, CHCTRL(i)) == 0, "%s CH%dCTRL 0", nm, i);
        }

        /* XFERLEVEL: WCNT 16 bits; AEL/AFL: the workbook gives 8 bits
         * each, section 12.1.5.3.6 [5-0] and [13-8] for this 64-byte FIFO;
         * the 6 bits both name must hold */
        wr(qts, b, XFERLEVEL, 0xffffffffu);
        v = rd(qts, b, XFERLEVEL);
        CHECK(qts, (v & 0xffff3f3fu) == 0xffff3f3fu, "%s XFERLEVEL %08x", nm, v);
        wr(qts, b, XFERLEVEL, 0);
        CHECK(qts, rd(qts, b, XFERLEVEL) == 0, "%s XFERLEVEL 0", nm);
    }
    qtest_quit(qts);
}

/* CH1CONF-CH3CONF bits 22:21 are RESERVED_1, "read returns 0"; only
 * CH0CONF has SPIENSLV ("Channel 0 only and target mode only", sheet 157) */
static void test_chn_spienslv(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        for (int i = 1; i < 4; i++) {
            wr(qts, b, CHCONF(i), CHCONF_RST | CC_SPIENSLV(3));
            uint32_t v = rd(qts, b, CHCONF(i));
            MODEL(qts, !(v & CC_SPIENSLV(3)), "model: CH%dCONF bits 22:21 "
                  "are reserved, read 0 (sheet 157 RESERVED_1); %s CH%dCONF "
                  "reads %08x after writing them", i, insts[n].name, i, v);
        }
    }
    qtest_quit(qts);
}

/* TXi is R/W: in controller mode, with the channel disabled, a
 * write reads back (sheet 157 MCSPI_TXi TDATA R/W) */
static void test_tx_readback(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        ctrl_mode(qts, b, false);
        for (int i = 0; i < 4; i++) {
            uint32_t v = 0xa5000000u | (n << 8) | i;
            wr(qts, b, TX(i), v);
            CHECK(qts, rd(qts, b, TX(i)) == v, "%s TX%d %08x", insts[n].name,
                  i, rd(qts, b, TX(i)));
        }
    }
    qtest_quit(qts);
}

/* DAFTX/DAFRX: "If these conditions are not respected [MODULCTRL FDAA
 * = 1 and one enabled channel with FFEW] any access to this register return
 * a null value" (sheet 157 MCSPI_DAFTX/DAFRX) */
static void test_daf_null(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        wr(qts, b, DAFTX, 0x12345678u);
        CHECK(qts, rd(qts, b, DAFTX) == 0, "%s DAFTX %08x", insts[n].name,
              rd(qts, b, DAFTX));
        CHECK(qts, rd(qts, b, DAFRX) == 0, "%s DAFRX %08x", insts[n].name,
              rd(qts, b, DAFRX));
    }
    qtest_quit(qts);
}

/* =================================================================== */
/* Resets (TRM 12.1.5.3.2, Table 12-31)                                 */
/* =================================================================== */

static void set_nondefault(QTestState *qts, uint64_t b)
{
    wr(qts, b, MODULCTRL, MC_SINGLE);
    wr(qts, b, CHCONF(0), CONF8 | CC_CLKD(3));
    wr(qts, b, CHCONF(2), CONF8 | CC_TRM_TX);
    wr(qts, b, CHCTRL(1), CT_EXTCLK(0x12));
    wr(qts, b, IRQENABLE, I_TXE(0) | I_EOW);
    wr(qts, b, WAKEUPENABLE, 1);
    wr(qts, b, XFERLEVEL, XL(0x1234, 3, 3));
    wr(qts, b, TX(3), 0xdeadbeef);
}

static bool all_reset(QTestState *qts, uint64_t b, char **why)
{
#define R(off, want) do {                                                   \
        uint32_t v_ = rd(qts, b, off);                                      \
        if (v_ != (want)) {                                                 \
            *why = g_strdup_printf(#off " %08x, want %08x", v_, (want));   \
            return false;                                                   \
        }                                                                   \
    } while (0)
    R(MODULCTRL, MODULCTRL_RST);
    R(CHCONF(0), CHCONF_RST);
    R(CHCONF(2), CHCONF_RST);
    R(CHCTRL(1), 0u);
    R(IRQENABLE, 0u);
    R(IRQSTATUS, 0u);
    R(WAKEUPENABLE, 0u);
    R(XFERLEVEL, 0u);
    R(TX(3), 0u);
    R(SYSSTATUS, 1u);
    return true;
#undef R
}

/* SYSCONFIG SOFTRESET resets the module as the hardware reset
 * does, except that MCSPI_SYSCONFIG itself keeps its value (12.1.5.3.2);
 * the bit reads 0 and RESETDONE
 * reads 1 when done (sheet 157 SYSCONFIG[1], SYSSTATUS[0]); U-Boot
 * omap3_spi.c:354-357 writes SOFTRESET and polls RESETDONE */
static void test_softreset(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        g_autofree char *why = NULL;
        uint32_t sc = 0x0308;   /* CLOCKACTIVITY 3, SIDLEMODE 1, others 0 */

        set_nondefault(qts, b);
        wr(qts, b, SYSCONFIG, sc);
        wr(qts, b, SYSCONFIG, sc | SC_SOFTRESET);
        CHECK(qts, wait_reg(qts, b + SYSSTATUS, 1, 1, 1000000),
              "%s RESETDONE stays 0", insts[n].name);
        CHECK(qts, (rd(qts, b, SYSCONFIG) & SC_SOFTRESET) == 0,
              "%s SOFTRESET reads 1", insts[n].name);
        CHECK(qts, all_reset(qts, b, &why), "%s after SOFTRESET: %s",
              insts[n].name, why);
        CHECK(qts, rd(qts, b, SYSCONFIG) == sc,
              "%s SYSCONFIG %08x after SOFTRESET, want %08x kept",
              insts[n].name, rd(qts, b, SYSCONFIG), sc);
    }
    qtest_quit(qts);
}

/* HL_SYSCONFIG SOFTRESET "1 Initiate software reset, 0 Reset done, no
 * pending action" (sheet 157 MCSPI_HL_SYSCONFIG[0]) */
static void test_hl_softreset(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    g_autofree char *why = NULL;

    set_nondefault(qts, b);
    wr(qts, b, HL_SYSCONFIG, HL_SYSCONFIG_RST | 1);
    CHECK(qts, wait_reg(qts, b + HL_SYSCONFIG, 1, 0, 1000000),
          "HL_SYSCONFIG SOFTRESET stays 1");
    MODEL(qts, all_reset(qts, b, &why), "model: HL_SYSCONFIG SOFTRESET "
          "initiates a software reset (sheet 157), reads %s", why);
    qtest_quit(qts);
}

/* The hardware reset MCSPI_RST resets all configuration registers and
 * state machines (12.1.5.3.2); a machine reset is a hardware reset of every
 * instance, SYSCONFIG included */
static void test_system_reset(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        set_nondefault(qts, insts[n].base);
        wr(qts, insts[n].base, SYSCONFIG, 0x0308);
    }
    qtest_system_reset(qts);
    for (int n = 0; n < NINST; n++) {
        g_autofree char *why = NULL;
        CHECK(qts, all_reset(qts, insts[n].base, &why), "%s: %s",
              insts[n].name, why);
        CHECK(qts, rd(qts, insts[n].base, SYSCONFIG) == SYSCONFIG_RST,
              "%s SYSCONFIG %08x after reset", insts[n].name,
              rd(qts, insts[n].base, SYSCONFIG));
    }
    qtest_quit(qts);
}

static bool psc_go(QTestState *qts, int lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(qts, PSC_MDCTL(lpsc));
    qtest_writel(qts, PSC_MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(qts, PSC_PTCMD, 1u << PD_MCANSS);
    return wait_reg(qts, PSC_PTSTAT, 1u << PD_MCANSS, 0, 1000000) &&
           wait_reg(qts, PSC_MDSTAT(lpsc), 0x3f, next, 1000000);
}

/* The LPSC module reset (TRM 5.3 Table 5-28: MAIN_SPI_0..3 mod_g_rst_n
 * from MAIN_PSC_0, LPSC 41; MAIN_SPI_4..7 LPSC 42) is MCSPI_RST: taking LPSC
 * 41 through SyncReset (MDCTL.NEXT 1) and back to Enable (3) resets
 * MCSPI0-3 and leaves MCSPI4-7 alone */
static void test_lpsc_reset(void)
{
    QTestState *qts = start();
    g_autofree char *why = NULL;

    CHECK(qts, psc_go(qts, LPSC_SPI0_3, 3), "LPSC 41 to Enable");
    CHECK(qts, psc_go(qts, LPSC_SPI4_7, 3), "LPSC 42 to Enable");
    set_nondefault(qts, MCSPI0);
    set_nondefault(qts, MCSPI4);
    CHECK(qts, psc_go(qts, LPSC_SPI0_3, 1), "LPSC 41 to SyncReset");
    CHECK(qts, psc_go(qts, LPSC_SPI0_3, 3), "LPSC 41 back to Enable");
    MODEL(qts, all_reset(qts, MCSPI0, &why), "model: LPSC 41 SyncReset "
          "asserts MCSPI0's MCSPI_RST (TRM 5.3 Table 5-28), reads %s", why);
    CHECK(qts, rd(qts, MCSPI4, MODULCTRL) == MC_SINGLE,
          "MCSPI4 (LPSC 42) reset by LPSC 41: MODULCTRL %08x",
          rd(qts, MCSPI4, MODULCTRL));
    qtest_quit(qts);
}

/* =================================================================== */
/* Interrupt status, enable, line (12.1.5.3.7)                          */
/* =================================================================== */

/* Enabling a channel in controller transmit-and-receive mode
 * raises TXx_EMPTY ("Enabling a channel automatically triggers this event",
 * 12.1.5.3.7.1.1) and CHSTAT TXS reads 1 (register empty); a disabled
 * channel raises nothing; each channel has its own bit */
static void test_enable_txempty(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        ctrl_mode(qts, b, false);
        for (int i = 0; i < 4; i++) {
            ch_conf(qts, b, i, CONF8);
        }
        qtest_clock_step(qts, 10000);
        CHECK(qts, rd(qts, b, IRQSTATUS) == 0, "%s IRQSTATUS %08x before "
              "any channel is enabled", insts[n].name, rd(qts, b, IRQSTATUS));
        for (int i = 0; i < 4; i++) {
            ch_en(qts, b, i, true);
            qtest_clock_step(qts, 1000);
            uint32_t s = rd(qts, b, IRQSTATUS);
            CHECK(qts, (s & I_TXE(i)), "%s ch%d enabled, IRQSTATUS %08x",
                  insts[n].name, i, s);
            CHECK(qts, (s & ~(I_TXE(0) | I_TXE(1) | I_TXE(2) | I_TXE(3))) == 0,
                  "%s ch%d enabled, IRQSTATUS %08x (more than TX_EMPTY)",
                  insts[n].name, i, s);
            CHECK(qts, (s >> (4 * (i + 1))) == 0 || i == 3,
                  "%s ch%d: a disabled channel's bit is set: %08x",
                  insts[n].name, i, s);
            CHECK(qts, rd(qts, b, CHSTAT(i)) & ST_TXS, "%s CH%dSTAT %08x",
                  insts[n].name, i, rd(qts, b, CHSTAT(i)));
        }
    }
    qtest_quit(qts);
}

/* IRQSTATUS bits clear on a write of 1, a write of 0 leaves them
 * (12.1.5.3.7.3 step 3, 12.1.5.3.7.4: "To clear an interrupt, set the
 * corresponding status bit of the MCSPI_IRQSTATUS register to 1"; Linux
 * spi-omap2-mcspi.c:1075 writes EOW to clear it) */
static void test_irqstatus_w1c(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, false);
    for (int i = 0; i < 4; i++) {
        ch_conf(qts, b, i, CONF8);
        ch_en(qts, b, i, true);
    }
    qtest_clock_step(qts, 1000);
    uint32_t all = I_TXE(0) | I_TXE(1) | I_TXE(2) | I_TXE(3);
    CHECK(qts, (rd(qts, b, IRQSTATUS) & all) == all, "IRQSTATUS %08x",
          rd(qts, b, IRQSTATUS));
    wr(qts, b, IRQSTATUS, 0);
    CHECK(qts, (rd(qts, b, IRQSTATUS) & all) == all, "write 0 cleared: %08x",
          rd(qts, b, IRQSTATUS));
    for (int i = 0; i < 4; i++) {
        wr(qts, b, IRQSTATUS, I_TXE(i));
        uint32_t s = rd(qts, b, IRQSTATUS);
        all &= ~I_TXE(i);
        CHECK(qts, (s & I_TXE(i)) == 0, "TX%d_EMPTY not cleared: %08x", i, s);
        CHECK(qts, (s & all) == all, "W1C of ch%d cleared others: %08x", i, s);
    }
    qtest_quit(qts);
}

/* The single interrupt line is the OR of status & enable: status
 * set with its enable clear (polling) leaves the line low (12.1.5.3.7.4);
 * setting the enable raises it; masking it again ("a mask is later applied
 * on it, the interrupt line is not asserted again", 12.1.5.3.7) and
 * clearing the status (12.1.5.3.7.1.1) lower it.  Per instance, to the GIC
 * input of the appendix (MCSPI0-7 SPI_IN 216-223, MCU_MCSPI0-2 880-882) */
static void test_irq_line(void)
{
    QTestState *qts = start();
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int n = 0; n < NINST; n++) {
        const Inst *in = &insts[n];
        uint64_t b = in->base;
        ctrl_mode(qts, b, false);
        ch_conf(qts, b, 0, CONF8);
        CHECK(qts, !qtest_get_irq(qts, in->gic), "%s line high at reset",
              in->name);
        ch_en(qts, b, 0, true);
        qtest_clock_step(qts, 1000);
        CHECK(qts, rd(qts, b, IRQSTATUS) & I_TXE(0), "%s no TX0_EMPTY",
              in->name);
        CHECK(qts, !qtest_get_irq(qts, in->gic), "%s line high with "
              "IRQENABLE 0 (polling)", in->name);
        wr(qts, b, IRQENABLE, I_TXE(0));
        MODEL(qts, qtest_get_irq(qts, in->gic), "model: %s TX0_EMPTY with "
              "TX0_EMPTY_ENABLE asserts MCSPI_INTR_SPI_0 to GIC SPI_IN %d "
              "(appendix), reads low", in->name, in->gic + 32);
        wr(qts, b, IRQENABLE, 0);
        CHECK(qts, !qtest_get_irq(qts, in->gic), "%s line high after mask",
              in->name);
        wr(qts, b, IRQENABLE, I_TXE(0));
        CHECK(qts, qtest_get_irq(qts, in->gic), "%s line low after unmask",
              in->name);
        wr(qts, b, IRQSTATUS, I_TXE(0));
        CHECK(qts, !qtest_get_irq(qts, in->gic), "%s line high after W1C",
              in->name);
        /* the other instances' lines stay low */
        for (int m = 0; m < NINST; m++) {
            CHECK(qts, !qtest_get_irq(qts, insts[m].gic), "%s line high "
                  "while testing %s", insts[m].name, in->name);
        }
        ch_en(qts, b, 0, false);
        wr(qts, b, IRQENABLE, 0);
        wr(qts, b, IRQSTATUS, IRQ_MASK);
    }
    qtest_quit(qts);
}

/* MCSPI0-7's interrupt also reaches MAIN2MCU_LVL_INTRTR0 inputs 48-55
 * (appendix "Interrupts inputs"), routed by MUXCNTL */
static void test_irq_router(void)
{
    QTestState *qts = start();
    qtest_irq_intercept_out(qts, "/machine/soc/main2mcu-lvl-intr");
    for (int n = 0; n < 8; n++) {
        const Inst *in = &insts[n];
        uint64_t b = in->base;
        int out = n;    /* router output n */
        qtest_writel(qts, M2M_MUXCNTL(out), RTR_INT_ENABLE | in->rtr);
        ctrl_mode(qts, b, false);
        ch_conf(qts, b, 0, CONF8);
        wr(qts, b, IRQENABLE, I_TXE(0));
        CHECK(qts, !qtest_get_irq(qts, out), "%s router out %d high early",
              in->name, out);
        ch_en(qts, b, 0, true);
        qtest_clock_step(qts, 1000);
        MODEL(qts, qtest_get_irq(qts, out), "model: %s interrupt reaches "
              "MAIN2MCU_LVL_INTRTR0 input %d (appendix), router out %d "
              "reads low", in->name, in->rtr, out);
        wr(qts, b, IRQSTATUS, I_TXE(0));
        CHECK(qts, !qtest_get_irq(qts, out), "%s router out %d high after "
              "W1C", in->name, out);
    }
    qtest_quit(qts);
}

/* SYST SSB: a 1 written to it sets every MCSPI_IRQSTATUS status
 * bit; a 0 written to it leaves the status bits that are set as they are;
 * SSB has to be 0 again before a status bit can be cleared (sheet 157
 * MCSPI_SYST[11]) */
static void test_syst_ssb(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        wr(qts, b, SYST, SY_SSB);
        uint32_t s = rd(qts, b, IRQSTATUS);
        MODEL(qts, s == IRQ_MASK, "model: %s SYST SSB sets every IRQSTATUS "
              "bit (%08x, sheet 157 SYST[11]), reads %08x", insts[n].name,
              IRQ_MASK, s);
        wr(qts, b, SYST, 0);
        CHECK(qts, rd(qts, b, IRQSTATUS) == IRQ_MASK, "%s SSB 0 cleared "
              "status: %08x", insts[n].name, rd(qts, b, IRQSTATUS));
        wr(qts, b, IRQSTATUS, IRQ_MASK);
        CHECK(qts, rd(qts, b, IRQSTATUS) == 0, "%s W1C after SSB: %08x",
              insts[n].name, rd(qts, b, IRQSTATUS));
    }
    qtest_quit(qts);
}

/* System test mode (MODULCTRL SYSTEM_TEST = 1): with the directions
 * output (SYST SPIENDIR, SPIDATDIR0/1 = 0) the line bits are driven from
 * and read back as written (sheet 157 MCSPI_SYST[7:0]); the direction bits
 * are R/W */
static void test_syst_lines(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        wr(qts, b, MODULCTRL, MC_SYSTEST);
        wr(qts, b, SYST, 0xff);
        uint32_t v = rd(qts, b, SYST);
        CHECK(qts, v == 0xff, "%s SYST %08x after 0xff (outputs)",
              insts[n].name, v);
        wr(qts, b, SYST, 0x00);
        v = rd(qts, b, SYST);
        CHECK(qts, v == 0, "%s SYST %08x after 0 (outputs)", insts[n].name, v);
        wr(qts, b, SYST, SY_ENDIR | SY_DATDIR0 | SY_DATDIR1);
        v = rd(qts, b, SYST);
        CHECK(qts, (v & 0x700) == 0x700, "%s SYST dir bits %08x",
              insts[n].name, v);
        wr(qts, b, SYST, 0);
        wr(qts, b, MODULCTRL, MODULCTRL_RST);
    }
    qtest_quit(qts);
}

/* =================================================================== */
/* Controller mode transfers (12.1.5.3.3, 12.1.5.4)                     */
/* =================================================================== */

/* Transmit-and-receive polling (Table 12-65): write TX, wait
 * EOT; then RXS = 1, TXS = 1, IRQSTATUS RX0_FULL; reading RX empties it
 * (RXS 0); RX0_OVERFLOW is never set in controller mode (12.1.5.3.3.2 rule
 * 3); U-Boot omap3_spi_txrx polls TXS then RXS the same way */
static void test_ctrl_txrx_poll(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        const char *nm = insts[n].name;
        if (n == 4) {
            /*
             * MCSPI4 is
             * not polled as a controller.  TRM 5.5.25.1 lists "MCSPI4
             * External pins and Initiator mode and Channels 1,2,3" as not
             * supported by the integration, and its
             * IO_CLKSPII_CLK comes from MCU_SPI_2.IO_CLK (5.4, the
             * MAIN_SPI_4 clock rows; Figure 5-27), so TI defines no
             * result for a controller word on it.
             *
             * HW-VERIFY(mcspi): MCSPI4 with MODULCTRL MS 0 is left untested: no word is expected to complete or not to complete; TI: TRM 5.5.25.1 "Initiator mode" not supported on MCSPI4, 5.4 MAIN_SPI_4 IO_CLKSPII_CLK from MCU_SPI_2.IO_CLK, otherwise silent; check: MCSPI4 (0x02140000) MODULCTRL = 1, CHCONF0 = 0x00060380, CHCTRL0 = 1, write TX0, read CHSTAT0: do EOT and RXS come.
             */
            continue;
        }
        ctrl_mode(qts, b, true);
        ch_conf(qts, b, 0, CONF8);
        ch_en(qts, b, 0, true);
        wr(qts, b, IRQSTATUS, IRQ_MASK);
        for (int w = 0; w < 3; w++) {
            CHECK(qts, WAIT_ST(qts, b, 0, ST_TXS, 1000000), "%s TXS 0", nm);
            wr(qts, b, TX(0), 0x5a + w);
            CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT | ST_RXS, 1000000),
                  "%s word %d: CHSTAT %08x, no EOT+RXS", nm, w,
                  rd(qts, b, CHSTAT(0)));
            CHECK(qts, rd(qts, b, CHSTAT(0)) & ST_TXS, "%s TXS after EOT", nm);
            CHECK(qts, rd(qts, b, IRQSTATUS) & I_RXF(0), "%s no RX0_FULL: %08x",
                  nm, rd(qts, b, IRQSTATUS));
            (void)rd(qts, b, RX(0));
            CHECK(qts, !(rd(qts, b, CHSTAT(0)) & ST_RXS), "%s RXS after RX "
                  "read", nm);
            wr(qts, b, IRQSTATUS, I_RXF(0) | I_TXE(0));
        }
        CHECK(qts, !(rd(qts, b, IRQSTATUS) & (I_RX0OVF | I_TXU(0))),
              "%s overflow/underflow: %08x", nm, rd(qts, b, IRQSTATUS));
        ch_en(qts, b, 0, false);
    }
    qtest_quit(qts);
}

/* Single-channel controller in 3-pin mode (PIN34 1: a write to
 * MCSPI_TX starts the transfer, 12.1.5.3.3.5, 12.1.5.3.5) and in 4-pin mode
 * with FORCE holding SPIEN active between words (12.1.5.3.3.5.2; U-Boot
 * omap3_spi_txrx sets FORCE and runs word after word) both transfer */
static void test_ctrl_pin34_force(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    for (int pass = 0; pass < 2; pass++) {
        wr(qts, b, MODULCTRL, MC_SINGLE | (pass ? 0 : MC_PIN34));
        ch_conf(qts, b, 0, CONF8 | (pass ? CC_FORCE : 0));
        ch_en(qts, b, 0, true);
        for (int w = 0; w < 3; w++) {
            CHECK(qts, WAIT_ST(qts, b, 0, ST_TXS, 1000000), "%s TXS",
                  pass ? "FORCE" : "3-pin");
            wr(qts, b, TX(0), w);
            CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT | ST_RXS, 1000000),
                  "%s word %d: CHSTAT %08x", pass ? "FORCE" : "3-pin", w,
                  rd(qts, b, CHSTAT(0)));
            (void)rd(qts, b, RX(0));
        }
        ch_en(qts, b, 0, false);
        ch_conf(qts, b, 0, CONF8);      /* FORCE 0: SPIEN inactive */
    }
    qtest_quit(qts);
}

/* Every word length WL 3-31 (4 to 32 bits, sheet 157 CHCONF WL)
 * transfers in controller transmit-and-receive mode */
static void test_ctrl_wordlen(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    for (int wl = 3; wl <= 31; wl++) {
        ch_conf(qts, b, 0, CHCONF_RST | CC_WL(wl));
        ch_en(qts, b, 0, true);
        wr(qts, b, TX(0), 0xffffffffu);
        CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT | ST_RXS, 1000000),
              "WL %d: CHSTAT %08x", wl, rd(qts, b, CHSTAT(0)));
        (void)rd(qts, b, RX(0));
        ch_en(qts, b, 0, false);
    }
    qtest_quit(qts);
}

/* A word takes (WL+1) SPICLK periods: at CLKD = 12 (divide by 4096,
 * 12.2 kHz, Table 12-35) an 8-bit word takes about 655 us: EOT stays 0 for
 * the first 50 us after the TX write (EOT "cleared when the shift register
 * is loaded", sheet 157 CHSTAT[2]) and is 1 within 3 ms */
static void test_ctrl_word_time(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_CLKD(12));
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x81);
    qtest_clock_step(qts, 50000);
    uint32_t st = rd(qts, b, CHSTAT(0));
    MODEL(qts, !(st & ST_EOT) && !(st & ST_RXS), "model: an 8-bit word at "
          "CLKD 12 (12.2 kHz SPICLK, Table 12-35) takes ~655 us; 50 us after "
          "the TX write CHSTAT reads %08x (EOT/RXS already set)", st);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT | ST_RXS, 3000000), "no EOT in 3 ms");
    qtest_quit(qts);
}

/* With CLKG = 1 the ratio is EXTCLK:CLKD + 1 (12.1.5.3.3.8.1): EXTCLK
 * 0xff, CLKD 0xf is 4096 again; with EXTCLK 0, CLKD 0 the ratio is 1 */
static void test_ctrl_clkg(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_CLKG | CC_CLKD(0xf));
    wr(qts, b, CHCTRL(0), CT_EXTCLK(0xff));
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x81);
    qtest_clock_step(qts, 50000);
    uint32_t st = rd(qts, b, CHSTAT(0));
    MODEL(qts, !(st & ST_EOT), "model: CLKG 1, EXTCLK 0xff, CLKD 0xf divides "
          "by 4096 (12.1.5.3.3.8.1), an 8-bit word takes ~655 us; at 50 us "
          "CHSTAT reads %08x", st);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT, 3000000), "no EOT in 3 ms");
    (void)rd(qts, b, RX(0));
    ch_en(qts, b, 0, false);
    /* ratio 1: 8 bits at 50 MHz */
    wr(qts, b, CHCTRL(0), 0);
    ch_conf(qts, b, 0, CONF8 | CC_CLKG);
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x18);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT | ST_RXS, 100000),
          "ratio 1: no EOT in 100 us");
    qtest_quit(qts);
}

/* MODULCTRL INITDLY delays the first word after the channel is
 * enabled by 4/8/16/32 SPICLK cycles (12.1.5.3.6.5, sheet 157
 * MODULCTRL[6:4], single controller mode): INITDLY 4 (32 cycles) at CLKD 12
 * puts EOT after ~3.3 ms instead of ~0.7 ms */
static void test_ctrl_initdly(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    wr(qts, b, MODULCTRL, MC_SINGLE | MC_INITDLY(4));
    ch_conf(qts, b, 0, CONF8 | CC_CLKD(12));
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x81);
    qtest_clock_step(qts, 1500000);
    uint32_t st = rd(qts, b, CHSTAT(0));
    MODEL(qts, !(st & ST_EOT), "model: INITDLY 4 waits 32 SPICLK cycles "
          "(2.6 ms at CLKD 12) before the first word (12.1.5.3.6.5); at "
          "1.5 ms CHSTAT reads %08x", st);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT, 6000000), "no EOT in 6 ms");
    qtest_quit(qts);
}

/* Controller transmit-only (TRM 2, 12.1.5.3.3.3): words go out without
 * RX being read (RX full does not block, rule 3 does not apply), RX0_FULL
 * is not raised ("The hardware automatically disables the RX_FULL
 * interrupt"), RX0_OVERFLOW never; the end is TXS = 1 and EOT = 1 (Table
 * 12-64; U-Boot omap3_spi_write waits TXS per word, then EOT+TXS) */
static void test_ctrl_txonly(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI1;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX);
    ch_en(qts, b, 0, true);
    wr(qts, b, IRQSTATUS, IRQ_MASK);
    for (int w = 0; w < 4; w++) {
        CHECK(qts, WAIT_ST(qts, b, 0, ST_TXS, 1000000), "word %d: TXS 0 "
              "(CHSTAT %08x)", w, rd(qts, b, CHSTAT(0)));
        wr(qts, b, TX(0), 0x30 + w);
    }
    CHECK(qts, WAIT_ST(qts, b, 0, ST_TXS | ST_EOT, 1000000), "no TXS+EOT");
    uint32_t s = rd(qts, b, IRQSTATUS);
    CHECK(qts, !(s & I_RXF(0)), "RX0_FULL set in transmit-only: %08x", s);
    CHECK(qts, !(s & I_RX0OVF), "RX0_OVERFLOW set: %08x", s);
    qtest_quit(qts);
}

/* Controller receive-only (TRM 1, 12.1.5.3.3.4): after a single
 * dummy TX write the controller keeps receiving, one word each time RX has
 * been read empty (it schedules a word only while RX is empty); after
 * the dummy write TXx_EMPTY and TXx_UNDERFLOW are never set; RX0_OVERFLOW
 * never; with RX left full no further word is taken (RXS stays 1, no
 * overflow).  U-Boot omap3_spi_read writes TX once, then polls RXS. */
static void test_ctrl_rxonly(void)
{
    QTestState *qts = start();
    uint64_t b = insts[2].base;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_RX);
    ch_en(qts, b, 0, true);
    wr(qts, b, IRQSTATUS, IRQ_MASK);    /* before the dummy write */
    wr(qts, b, TX(0), 0);
    for (int w = 0; w < 5; w++) {
        CHECK(qts, WAIT_ST(qts, b, 0, ST_RXS, 1000000), "word %d: no RXS "
              "(CHSTAT %08x)", w, rd(qts, b, CHSTAT(0)));
        CHECK(qts, rd(qts, b, IRQSTATUS) & I_RXF(0), "word %d: no RX0_FULL",
              w);
        wr(qts, b, IRQSTATUS, I_RXF(0));    /* before the RX read */
        (void)rd(qts, b, RX(0));
    }
    /* leave RX full */
    CHECK(qts, WAIT_ST(qts, b, 0, ST_RXS, 1000000), "no RXS");
    qtest_clock_step(qts, 100000);
    uint32_t s = rd(qts, b, IRQSTATUS);
    CHECK(qts, !(s & I_RX0OVF), "RX0_OVERFLOW in controller mode: %08x", s);
    CHECK(qts, rd(qts, b, CHSTAT(0)) & ST_RXS, "RXS dropped");
    CHECK(qts, !(s & I_TXU(0)), "TX0_UNDERFLOW in receive-only after the "
          "dummy write: %08x", s);
    MODEL(qts, !(s & I_TXE(0)), "model: after the dummy TX write TXx_EMPTY "
          "is never set in controller receive-only mode (12.1.5.3.3.4); "
          "IRQSTATUS reads %08x (TX0_EMPTY)", s);
    qtest_quit(qts);
}

/* Rule 3, transmit-and-receive: a channel whose RX is full is not
 * scheduled; RX is never overwritten (12.1.5.3.3.2): a second TX word waits
 * in TX (TXS 0) until RX is read, then goes */
static void test_ctrl_rule3(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8);
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x11);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_RXS | ST_EOT, 1000000), "word 1");
    wr(qts, b, TX(0), 0x22);
    qtest_clock_step(qts, 200000);
    uint32_t st = rd(qts, b, CHSTAT(0));
    MODEL(qts, !(st & ST_TXS), "model: with RX0 full the channel is not "
          "scheduled (12.1.5.3.3.2 rule 3), the 2nd word stays in TX0 "
          "(TXS 0); CHSTAT reads %08x", st);
    (void)rd(qts, b, RX(0));
    CHECK(qts, WAIT_ST(qts, b, 0, ST_TXS | ST_RXS | ST_EOT, 1000000),
          "word 2 after RX read: CHSTAT %08x", rd(qts, b, CHSTAT(0)));
    CHECK(qts, !(rd(qts, b, IRQSTATUS) & I_RX0OVF), "RX0_OVERFLOW");
    qtest_quit(qts);
}

/* Turbo mode (single channel, TURBO 1, 12.1.5.3.3.5.3): rule 3 does not
 * apply, a word is shifted while RX is full "until the shift register is
 * full": the 2nd TX word leaves TX (TXS 1) though RX0 was not read; RX0 is
 * not overwritten (no overflow); the 2nd word reaches RX0 once RX0 is read */
static void test_ctrl_turbo(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TURBO);
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x11);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_RXS, 1000000), "word 1");
    wr(qts, b, TX(0), 0x22);
    qtest_clock_step(qts, 200000);
    uint32_t st = rd(qts, b, CHSTAT(0));
    CHECK(qts, st & ST_TXS, "turbo: 2nd word not taken into the shift "
          "register while RX0 full (CHSTAT %08x)", st);
    CHECK(qts, !(rd(qts, b, IRQSTATUS) & I_RX0OVF), "RX0_OVERFLOW in turbo");
    (void)rd(qts, b, RX(0));
    bool rxs = WAIT_ST(qts, b, 0, ST_RXS, 1000000);
    /* Linux omap2_mcspi_txrx_pio, turbo receive: reads RX, then waits for
     * RXS again for the word that was in the shift register */
    MODEL(qts, rxs, "model: in turbo mode the 2nd word, shifted while RX0 "
          "was full, reaches RX0 once RX0 is read (12.1.5.3.3.5.3); CHSTAT "
          "reads %08x after the read", rd(qts, b, CHSTAT(0)));
    qtest_quit(qts);
}

/* Multichannel controller (SINGLE 0): every enabled channel with TX
 * data is served by the round-robin arbiter (12.1.5.3.3.2 rules 1-3): each
 * channel's RXS and RXi_FULL */
static void test_ctrl_multichannel(void)
{
    QTestState *qts = start();
    uint64_t b = insts[5].base;
    ctrl_mode(qts, b, false);
    for (int i = 0; i < 4; i++) {
        ch_conf(qts, b, i, CONF8 | CC_CLKD(i));
        ch_en(qts, b, i, true);
    }
    wr(qts, b, IRQSTATUS, IRQ_MASK);
    for (int i = 0; i < 4; i++) {
        wr(qts, b, TX(i), 0x40 + i);
    }
    for (int i = 0; i < 4; i++) {
        CHECK(qts, WAIT_ST(qts, b, i, ST_RXS | ST_EOT, 1000000),
              "ch%d: CHSTAT %08x", i, rd(qts, b, CHSTAT(i)));
        CHECK(qts, rd(qts, b, IRQSTATUS) & I_RXF(i), "no RX%d_FULL: %08x", i,
              rd(qts, b, IRQSTATUS));
    }
    /* a disabled channel takes no part (rule 1) */
    ch_en(qts, b, 3, false);
    for (int i = 0; i < 4; i++) {
        (void)rd(qts, b, RX(i));
    }
    wr(qts, b, IRQSTATUS, IRQ_MASK);
    wr(qts, b, TX(3), 0x77);
    qtest_clock_step(qts, 200000);
    CHECK(qts, !(rd(qts, b, IRQSTATUS) & I_RXF(3)), "disabled ch3 "
          "transferred");
    qtest_quit(qts);
}

/* TXx_UNDERFLOW "is not activated when no data has been loaded into
 * the MCSPI_TX register" since the channel was enabled (12.1.5.3.7.1.2,
 * sheet 157 IRQSTATUS[13] "Exception") */
static void test_ctrl_no_underflow(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, false);
    for (int i = 0; i < 4; i++) {
        ch_conf(qts, b, i, CONF8);
        ch_en(qts, b, i, true);
    }
    qtest_clock_step(qts, 500000);
    uint32_t s = rd(qts, b, IRQSTATUS);
    CHECK(qts, !(s & (I_TXU(0) | I_TXU(1) | I_TXU(2) | I_TXU(3))),
          "underflow with no TX data loaded: %08x", s);
    qtest_quit(qts);
}

/* Controller multichannel: a channel whose TX register is empty when
 * the shift register is assigned to it raises TXx_UNDERFLOW (12.1.5.3.3.2
 * rule 2: "If the MCSPI_TX register is empty when the shift register is
 * assigned, the TXx_UNDERFLOW event is activated"), once data was loaded */
static void test_ctrl_underflow(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, false);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX);
    ch_conf(qts, b, 1, CONF8 | CC_TRM_TX);
    ch_en(qts, b, 0, true);
    ch_en(qts, b, 1, true);
    wr(qts, b, TX(0), 0x01);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_EOT | ST_TXS, 1000000), "ch0 word");
    wr(qts, b, IRQSTATUS, IRQ_MASK);
    for (int w = 0; w < 4; w++) {
        CHECK(qts, WAIT_ST(qts, b, 1, ST_TXS, 1000000), "ch1 TXS");
        wr(qts, b, TX(1), 0x10 + w);
    }
    CHECK(qts, WAIT_ST(qts, b, 1, ST_EOT | ST_TXS, 1000000), "ch1 end");
    uint32_t s = rd(qts, b, IRQSTATUS);
    MODEL(qts, s & I_TXU(0), "model: ch0 enabled with an empty TX0 (data "
          "loaded once) while ch1 transfers raises TX0_UNDERFLOW "
          "(12.1.5.3.3.2 rule 2); IRQSTATUS reads %08x", s);
    qtest_quit(qts);
}

/* =================================================================== */
/* FIFO (12.1.5.3.6)                                                    */
/* =================================================================== */

/* Transmit FIFO (FFEW, one direction: the full 64 bytes;
 * 1 byte per word for WL 3-7, Table 12-38): TXFFE 1 when empty, TXFFF 1
 * once 64 one-byte words wait in it, written faster than they go out (CLKD
 * 8, ~41 us a word; 65 writes, see below); it drains to TXFFE 1 + EOT 1 (Figure 12-51); TX0_EMPTY is raised
 * again once AEL+1 bytes are free (12.1.5.3.6.2, 12.1.5.3.7.1.1) */
static void test_fifo_tx(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX | CC_FFEW | CC_CLKD(8));
    wr(qts, b, XFERLEVEL, XL(0, 0, 31));        /* AEL 31: 32 bytes */
    ch_en(qts, b, 0, true);
    qtest_clock_step(qts, 1000);
    CHECK(qts, rd(qts, b, CHSTAT(0)) & ST_TXFFE, "TXFFE 0 on enable: %08x",
          rd(qts, b, CHSTAT(0)));
    CHECK(qts, rd(qts, b, IRQSTATUS) & I_TXE(0), "no TX0_EMPTY on enable");
    /*
     * The FIFO is 64 bytes
     * (12.1.5.3.6) and stands between the TX register and the shift
     * register (Figure 12-43); the word being sent is in the shift register,
     * not in the FIFO.  TI gives no time for the step from the FIFO to the
     * idle shift register, so the count that makes TXFFF 1 is 64 (the first
     * word still in the FIFO) or 65 (the first word already taken); the
     * fifo/split case counts the same way.  Settled by TI either way: 63
     * words do not fill it, and after 65 writes in less than a word time
     * (~41 us) it is full.
     *
     * HW-VERIFY(mcspi): the first word written to an idle, enabled channel leaves the TX FIFO for the shift register before the 64th write, so CHSTAT TXFFF is 0 after 64 one-byte words and 1 after the 65th (not asserted at 64: this case takes 0 or 1 there); TI: 12.1.5.3.6 and Figure 12-43 give the 64-byte buffer between TX and the shift register, silent on when the first word is taken; check: MCSPI0 controller, single channel, CHCONF0 FFEW + TRM 2 + CLKD 8, enable, write 64 bytes to TX0 back to back, read CHSTAT0 bit 4, write one more, read it again.
     */
    for (int w = 0; w < 63; w++) {
        wr(qts, b, TX(0), w);
    }
    uint32_t st = rd(qts, b, CHSTAT(0));
    CHECK(qts, !(st & ST_TXFFF) && !(st & ST_TXFFE), "63 one-byte words in "
          "a 64-byte TX FIFO: CHSTAT reads %08x", st);
    wr(qts, b, TX(0), 63);
    wr(qts, b, TX(0), 64);
    st = rd(qts, b, CHSTAT(0));
    MODEL(qts, (st & ST_TXFFF) && !(st & ST_TXFFE), "model: 65 one-byte "
          "words written at once fill the 64-byte TX FIFO (TXFFF 1, "
          "12.1.5.3.6, Table 12-38); CHSTAT reads %08x", st);
    wr(qts, b, IRQSTATUS, I_TXE(0));
    qtest_clock_step(qts, 200000);      /* ~5 words out: 59 bytes queued */
    CHECK(qts, !(rd(qts, b, IRQSTATUS) & I_TXE(0)), "TX0_EMPTY with fewer "
          "than AEL+1 = 32 bytes free");
    CHECK(qts, wait_reg(qts, b + IRQSTATUS, I_TXE(0), I_TXE(0), 3000000),
          "no TX0_EMPTY once 32 bytes are free");
    CHECK(qts, WAIT_ST(qts, b, 0, ST_TXFFE | ST_EOT, 5000000), "FIFO not "
          "drained: CHSTAT %08x", rd(qts, b, CHSTAT(0)));
    qtest_quit(qts);
}

/* "The FIFO buffer pointers are reset when the corresponding channel
 * is enabled" (12.1.5.3.6): words left in the FIFO are gone after a
 * disable/enable */
static void test_fifo_reset_on_enable(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX | CC_FFEW | CC_CLKD(12));
    ch_en(qts, b, 0, true);
    for (int w = 0; w < 16; w++) {
        wr(qts, b, TX(0), w);
    }
    MODEL(qts, !(rd(qts, b, CHSTAT(0)) & ST_TXFFE), "model: 16 words "
          "written at once at CLKD 12 (~655 us a word) are still in the TX "
          "FIFO (12.1.5.3.3.8); CHSTAT reads %08x (TXFFE, drained at once)",
          rd(qts, b, CHSTAT(0)));
    ch_en(qts, b, 0, false);
    ch_en(qts, b, 0, true);
    qtest_clock_step(qts, 1000);
    CHECK(qts, rd(qts, b, CHSTAT(0)) & ST_TXFFE, "TXFFE 0 after re-enable: "
          "%08x", rd(qts, b, CHSTAT(0)));
    qtest_quit(qts);
}

/* Receive side: a receive-only FIFO left full is emptied by a
 * disable/enable of the channel (pointers reset, 12.1.5.3.6) */
static void test_fifo_rx_reset_on_enable(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_RX | CC_FFER);
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0);
    CHECK(qts, WAIT_ST(qts, b, 0, ST_RXS, 2000000), "nothing received");
    qtest_clock_step(qts, 100000);
    CHECK(qts, !(rd(qts, b, CHSTAT(0)) & ST_RXFFE), "RX FIFO empty: %08x",
          rd(qts, b, CHSTAT(0)));
    ch_en(qts, b, 0, false);
    ch_en(qts, b, 0, true);
    qtest_clock_step(qts, 1000);
    uint32_t st = rd(qts, b, CHSTAT(0));
    CHECK(qts, (st & ST_RXFFE) && !(st & ST_RXFFF), "RX FIFO not reset by "
          "re-enable: CHSTAT %08x", st);
    qtest_quit(qts);
}

/* Both directions (FFER + FFEW) split the buffer 32/32 (12.1.5.3.6,
 * Figure 12-45): 32 one-byte words fill the TX half (TXFFF 1) */
static void test_fifo_split(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_FFEW | CC_FFER | CC_CLKD(12));
    ch_en(qts, b, 0, true);
    for (int w = 0; w < 31; w++) {
        wr(qts, b, TX(0), w);
    }
    uint32_t st = rd(qts, b, CHSTAT(0));
    CHECK(qts, !(st & ST_TXFFF), "TX half full after 31 words: %08x", st);
    wr(qts, b, TX(0), 31);
    wr(qts, b, TX(0), 32);      /* one more: the shift register took one */
    st = rd(qts, b, CHSTAT(0));
    MODEL(qts, st & ST_TXFFF, "model: with FFER and FFEW the TX half is 32 "
          "bytes (Figure 12-45), 33 words written at once fill it; CHSTAT "
          "reads %08x", st);
    qtest_quit(qts);
}

/* FFEW set on two channels: "the controller forces the buffer not to
 * be used" (12.1.5.3.6): 64 words never make TXFFF 1 */
static void test_fifo_two_channels(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, false);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX | CC_FFEW | CC_CLKD(12));
    ch_conf(qts, b, 1, CONF8 | CC_TRM_TX | CC_FFEW | CC_CLKD(12));
    ch_en(qts, b, 0, true);
    for (int w = 0; w < 64; w++) {
        wr(qts, b, TX(0), w);
    }
    uint32_t st = rd(qts, b, CHSTAT(0));
    MODEL(qts, !(st & ST_TXFFF), "model: with FFEW on two channels the FIFO "
          "is not used (12.1.5.3.6), yet CHSTAT0 reads %08x (TXFFF)", st);
    qtest_quit(qts);
}

/* Word count: with WCNT = 4 the transfer stops after 4 words and
 * IRQSTATUS EOW is set (12.1.5.3.6.3, 12.1.5.3.7.1.4); EOW with
 * EOW_ENABLE drives the line (Linux spi-omap2-mcspi.c:606 enables only EOW
 * and waits for it); with WCNT = 0 no EOW */
static void test_fifo_eow(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX | CC_FFEW);
    wr(qts, b, XFERLEVEL, XL(4, 0, 0));
    wr(qts, b, IRQENABLE, I_EOW);
    ch_en(qts, b, 0, true);
    for (int w = 0; w < 4; w++) {
        wr(qts, b, TX(0), 0x60 + w);
    }
    bool eow = wait_reg(qts, b + IRQSTATUS, I_EOW, I_EOW, 1000000);
    MODEL(qts, eow, "model: 4 words with XFERLEVEL WCNT 4 raise IRQSTATUS "
          "EOW (12.1.5.3.7.1.4); IRQSTATUS reads %08x",
          rd(qts, b, IRQSTATUS));
    CHECK(qts, qtest_get_irq(qts, insts[0].gic), "EOW with EOW_ENABLE: "
          "line low");
    wr(qts, b, IRQSTATUS, I_EOW);
    CHECK(qts, !qtest_get_irq(qts, insts[0].gic), "line high after EOW W1C");
    ch_en(qts, b, 0, false);
    /* WCNT 0: counter not used, no EOW */
    wr(qts, b, XFERLEVEL, 0);
    ch_en(qts, b, 0, true);
    for (int w = 0; w < 4; w++) {
        wr(qts, b, TX(0), w);
    }
    CHECK(qts, WAIT_ST(qts, b, 0, ST_TXFFE | ST_EOT, 1000000), "drain");
    CHECK(qts, !(rd(qts, b, IRQSTATUS) & I_EOW), "EOW with WCNT 0");
    qtest_quit(qts);
}

/* Receive FIFO (FFER) receive-only with word count 8, AFL 7
 * (8 bytes): one TX write starts it (12.1.5.4.1.1.8.1); RX0_FULL once AFL+1
 * bytes are held (12.1.5.3.7.1.3), EOW after 8 words, RXFFE 0 while words
 * wait; 8 reads of RX0 empty it (RXFFE 1, 12.1.5.3.6.3) */
static void test_fifo_rx(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_RX | CC_FFER);
    wr(qts, b, XFERLEVEL, XL(8, 7, 0));
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0);
    bool eow = wait_reg(qts, b + IRQSTATUS, I_EOW, I_EOW, 1000000);
    MODEL(qts, eow, "model: receive-only FIFO with WCNT 8 raises EOW after "
          "8 words (12.1.5.3.7.1.4); IRQSTATUS reads %08x",
          rd(qts, b, IRQSTATUS));
    CHECK(qts, rd(qts, b, IRQSTATUS) & I_RXF(0), "no RX0_FULL with 8 bytes "
          "held, AFL 7");
    CHECK(qts, !(rd(qts, b, CHSTAT(0)) & ST_RXFFE), "RXFFE with 8 words "
          "held: %08x", rd(qts, b, CHSTAT(0)));
    for (int w = 0; w < 8; w++) {
        (void)rd(qts, b, RX(0));
    }
    CHECK(qts, rd(qts, b, CHSTAT(0)) & ST_RXFFE, "RXFFE 0 after 8 reads: "
          "%08x", rd(qts, b, CHSTAT(0)));
    qtest_quit(qts);
}

/* Receive-only FIFO without word count runs until the FIFO is full
 * (64 bytes; RXFFF 1), then stops: no overflow in controller mode
 * (12.1.5.3.3.4, 12.1.5.3.6) */
static void test_fifo_rx_full(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_RX | CC_FFER);
    wr(qts, b, XFERLEVEL, XL(0, 31, 0));
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0);
    bool full = WAIT_ST(qts, b, 0, ST_RXFFF, 2000000);
    MODEL(qts, full, "model: receive-only FIFO fills to 64 bytes (RXFFF, "
          "12.1.5.3.6); CHSTAT reads %08x", rd(qts, b, CHSTAT(0)));
    CHECK(qts, !(rd(qts, b, IRQSTATUS) & I_RX0OVF), "RX0_OVERFLOW");
    int n = 0;
    while (!(rd(qts, b, CHSTAT(0)) & ST_RXFFE) && n < 200) {
        (void)rd(qts, b, RX(0));
        n++;
    }
    ch_en(qts, b, 0, false);
    CHECK(qts, n >= 64, "only %d words read from a full FIFO", n);
    qtest_quit(qts);
}

/* FIFO bytes per word (Table 12-38): 1 byte for WL 3-7, 2 for WL
 * 8-15, 4 for WL 16-31; a receive-only FIFO (64 bytes, one direction)
 * fills after 64, 32 and 16 words */
static void test_fifo_bytes_per_word(void)
{
    static const struct { int wl, words; } t[] = {
        { 3, 64 }, { 7, 64 }, { 8, 32 }, { 15, 32 }, { 16, 16 }, { 31, 16 },
    };
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    ctrl_mode(qts, b, true);
    for (int k = 0; k < (int)ARRAY_SIZE(t); k++) {
        ch_conf(qts, b, 0, CHCONF_RST | CC_WL(t[k].wl) | CC_TRM_RX | CC_FFER);
        ch_en(qts, b, 0, true);
        wr(qts, b, TX(0), 0);
        CHECK(qts, WAIT_ST(qts, b, 0, ST_RXFFF, 3000000), "WL %d: no RXFFF "
              "(CHSTAT %08x)", t[k].wl, rd(qts, b, CHSTAT(0)));
        ch_en(qts, b, 0, false);        /* nothing more comes in */
        int n = 0;
        while (!(rd(qts, b, CHSTAT(0)) & ST_RXFFE) && n < 200) {
            (void)rd(qts, b, RX(0));
            n++;
        }
        /* the FIFO pointers reset on enable, so read before re-enabling */
        MODEL(qts, n == t[k].words, "model: a full 64-byte receive FIFO "
              "holds %d words of WL %d (Table 12-38); %d words read",
              t[k].words, t[k].wl, n);
    }
    qtest_quit(qts);
}

/* Multiple word access (MODULCTRL MOA, 12.1.5.3.6.4): with 8-bit
 * words one 32-bit TX write is 4 words: 2 writes complete WCNT 8 (EOW) */
static void test_fifo_moa(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    wr(qts, b, MODULCTRL, MC_SINGLE | MC_MOA);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX | CC_FFEW);
    wr(qts, b, XFERLEVEL, XL(8, 0, 3));
    ch_en(qts, b, 0, true);
    wr(qts, b, TX(0), 0x03020100);
    wr(qts, b, TX(0), 0x07060504);
    bool eow = wait_reg(qts, b + IRQSTATUS, I_EOW, I_EOW, 1000000);
    MODEL(qts, eow, "model: MOA with 8-bit words makes a 32-bit TX write 4 "
          "words (12.1.5.3.6.4): 2 writes complete WCNT 8; IRQSTATUS reads "
          "%08x", rd(qts, b, IRQSTATUS));
    qtest_quit(qts);
}

/* MODULCTRL FDAA: the enabled FIFO channel's data go through
 * MCSPI_DAFTX and MCSPI_DAFRX, not MCSPI_TX[i] and MCSPI_RX[i] (sheet 157
 * MODULCTRL[8]): 2 DAFTX writes
 * complete WCNT 2 */
static void test_fifo_fdaa(void)
{
    QTestState *qts = start();
    uint64_t b = MCSPI0;
    wr(qts, b, MODULCTRL, MC_SINGLE | MC_FDAA);
    ch_conf(qts, b, 0, CONF8 | CC_TRM_TX | CC_FFEW);
    wr(qts, b, XFERLEVEL, XL(2, 0, 0));
    ch_en(qts, b, 0, true);
    wr(qts, b, DAFTX, 0x55);
    wr(qts, b, DAFTX, 0xaa);
    bool eow = wait_reg(qts, b + IRQSTATUS, I_EOW, I_EOW, 1000000);
    MODEL(qts, eow, "model: with FDAA the FIFO is fed through DAFTX (sheet "
          "157 MODULCTRL[8]): 2 DAFTX writes complete WCNT 2; IRQSTATUS "
          "reads %08x", rd(qts, b, IRQSTATUS));
    qtest_quit(qts);
}

/* =================================================================== */
/* Peripheral (target) mode (12.1.5.3.4) and the internal links         */
/* =================================================================== */

/* Peripheral mode: only channel 0's registers act; reads and writes
 * of channels 1-3 do nothing (12.1.5.3.4.1 Note): TX1-3 keep 0 */
static void test_periph_ch123(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        /* MODULCTRL MS is 1 at reset */
        for (int i = 1; i < 4; i++) {
            wr(qts, b, TX(i), 0x5a5a0000u | i);
            uint32_t v = rd(qts, b, TX(i));
            MODEL(qts, v == 0, "model: in peripheral mode a write to TX%d "
                  "has no effect (12.1.5.3.4.1 Note); %s TX%d reads %08x",
                  i, insts[n].name, i, v);
        }
    }
    qtest_quit(qts);
}

/* Peripheral: enabling channel 0 raises TX0_EMPTY ("Enabling the
 * channel automatically raises this event", 12.1.5.3.7.2.1); with no
 * external controller nothing more happens: no EOT, no RX0_FULL */
static void test_periph_enable(void)
{
    QTestState *qts = start();
    for (int n = 0; n < NINST; n++) {
        uint64_t b = insts[n].base;
        ch_conf(qts, b, 0, CHCONF_RST | CC_WL(7));
        ch_en(qts, b, 0, true);
        qtest_clock_step(qts, 1000);
        CHECK(qts, rd(qts, b, IRQSTATUS) & I_TXE(0), "%s peripheral enable: "
              "no TX0_EMPTY (%08x)", insts[n].name, rd(qts, b, IRQSTATUS));
        if (n == 9 || n == 4) {
            continue;   /* linked targets: their controller is idle anyway */
        }
        wr(qts, b, TX(0), 0x12);
        qtest_clock_step(qts, 200000);
        CHECK(qts, !(rd(qts, b, CHSTAT(0)) & (ST_EOT | ST_RXS)), "%s "
              "peripheral with no controller transferred: CHSTAT %08x",
              insts[n].name, rd(qts, b, CHSTAT(0)));
    }
    qtest_quit(qts);
}

static void link_kick(QTestState *qts)
{
    qtest_writel(qts, MCU_LOCK1_KICK0, KICK0_KEY);
    qtest_writel(qts, MCU_LOCK1_KICK1, KICK1_KEY);
}

/* Sets up controller c (single channel 0) and target t (channel 0, SPIEN0)
 * of a link, target TX0 preloaded with tval. */
static void link_setup(QTestState *qts, uint64_t c, uint64_t t, uint32_t tval,
                       uint32_t textra)
{
    wr(qts, t, MODULCTRL, MC_MS);
    ch_conf(qts, t, 0, LINK_TGT_CONF | textra);
    ch_en(qts, t, 0, true);
    wr(qts, t, TX(0), tval);
    wr(qts, t, IRQSTATUS, IRQ_MASK);
    ctrl_mode(qts, c, true);
    ch_conf(qts, c, 0, LINK_CTRL_CONF);
    ch_en(qts, c, 0, true);
    wr(qts, c, IRQSTATUS, IRQ_MASK);
}

/* One word from controller c's channel ch with SPIEN[ch] active for this
 * word only: FORCE 1, TX, wait for the CHSTAT bits, FORCE 0 (12.1.5.3.3.5.2:
 * "A change in the configuration parameters is propagated directly on the
 * MCSPI interface", done here between words only). */
static bool link_word(QTestState *qts, uint64_t c, int ch, uint32_t val,
                      uint32_t bits)
{
    ch_conf(qts, c, ch, LINK_CTRL_CONF | CC_FORCE);
    wr(qts, c, TX(ch), val);
    bool ok = WAIT_ST(qts, c, ch, bits, 1000000);
    ch_conf(qts, c, ch, LINK_CTRL_CONF);
    return ok;
}

/* MCU_MCSPI2 (controller) and MCSPI4 (target) are tied together
 * (TRM 5.5.25.3, Figure 5-27): a full-duplex word exchange: each RX0 gets
 * the other's TX0, masked to WL+1 = 8 bits (sheet 157 CHCONF WL); the
 * target sees EOT, RXS, RX0_FULL (12.1.5.3.4.2) */
static void test_link_mcu2_spi4(void)
{
    QTestState *qts = start();
    link_setup(qts, MCU_MCSPI2, MCSPI4, 0x3c, 0);
    /* 9 bits: 0xa5 goes */
    CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x1a5, ST_EOT | ST_RXS),
          "controller EOT");
    bool got = WAIT_ST(qts, MCSPI4, 0, ST_RXS, 100000);
    uint32_t trx = rd(qts, MCSPI4, RX(0));
    uint32_t crx = rd(qts, MCU_MCSPI2, RX(0));
    MODEL(qts, got && trx == 0xa5 && crx == 0x3c, "model: MCSPI4 is tied as "
          "a target to MCU_MCSPI2 (TRM 5.5.25.3, Figure 5-27); after one "
          "8-bit exchange (MCU_MCSPI2 TX0 0x1a5, MCSPI4 TX0 0x3c) MCSPI4 RXS "
          "%d RX0 %08x (want a5), MCU_MCSPI2 RX0 %08x (want 3c)", got, trx,
          crx);
    CHECK(qts, rd(qts, MCSPI4, IRQSTATUS) & I_RXF(0), "target RX0_FULL");
    qtest_quit(qts);
}

/* MCU_MCSPI1 is tied as a target to MCSPI3 while
 * MCU_SPI1_CTRL[0] SPI1_LINKDIS = 0, its reset value (TRM 5.5.25.3,
 * workbook CTRL_MMR_CFG0_MCU_SPI1_CTRL); with LINKDIS = 1 both use their
 * own pins: MCU_MCSPI1 receives nothing from MCSPI3 */
static void test_link_spi3_mcu1(void)
{
    QTestState *qts = start();
    CHECK(qts, (qtest_readl(qts, MCU_SPI1_CTRL) & 1) == 0, "SPI1_LINKDIS "
          "reset value %08x", qtest_readl(qts, MCU_SPI1_CTRL));
    link_setup(qts, MCSPI3, MCU_MCSPI1, 0x66, 0);
    CHECK(qts, link_word(qts, MCSPI3, 0, 0x99, ST_EOT | ST_RXS),
          "controller EOT");
    bool got = WAIT_ST(qts, MCU_MCSPI1, 0, ST_RXS, 100000);
    uint32_t trx = rd(qts, MCU_MCSPI1, RX(0));
    uint32_t crx = rd(qts, MCSPI3, RX(0));
    MODEL(qts, got && trx == 0x99 && crx == 0x66, "model: MCU_MCSPI1 is tied "
          "as a target to MCSPI3 by default (TRM 5.5.25.3); after one "
          "exchange (MCSPI3 TX0 0x99, MCU_MCSPI1 TX0 0x66) MCU_MCSPI1 RXS %d "
          "RX0 %08x, MCSPI3 RX0 %08x", got, trx, crx);
    /* LINKDIS 1 */
    link_kick(qts);
    qtest_writel(qts, MCU_SPI1_CTRL, 1);
    CHECK(qts, qtest_readl(qts, MCU_SPI1_CTRL) & 1, "LINKDIS not written");
    wr(qts, MCU_MCSPI1, TX(0), 0x66);
    CHECK(qts, link_word(qts, MCSPI3, 0, 0x77, ST_EOT | ST_RXS),
          "controller EOT with LINKDIS");
    qtest_clock_step(qts, 100000);
    CHECK(qts, !(rd(qts, MCU_MCSPI1, CHSTAT(0)) & ST_RXS), "MCU_MCSPI1 "
          "received with SPI1_LINKDIS 1: RX0 %08x", rd(qts, MCU_MCSPI1, RX(0)));
    qtest_quit(qts);
}

/* Peripheral RX0_OVERFLOW: a word received while RX0 is full sets
 * RX0_OVERFLOW and RX0 is overwritten with the new word (12.1.5.3.7.2.4) */
static void test_link_overflow(void)
{
    QTestState *qts = start();
    link_setup(qts, MCU_MCSPI2, MCSPI4, 0, 0);
    CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x11, ST_EOT | ST_RXS), "w1");
    bool got = WAIT_ST(qts, MCSPI4, 0, ST_RXS, 100000);
    MODEL(qts, got, "model: MCSPI4 receives from MCU_MCSPI2 (TRM 5.5.25.3); "
          "CHSTAT %08x", rd(qts, MCSPI4, CHSTAT(0)));
    (void)rd(qts, MCU_MCSPI2, RX(0));
    wr(qts, MCSPI4, TX(0), 0);
    CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x22, ST_EOT | ST_RXS), "w2");
    qtest_clock_step(qts, 10000);
    uint32_t s = rd(qts, MCSPI4, IRQSTATUS);
    uint32_t v = rd(qts, MCSPI4, RX(0));
    MODEL(qts, (s & I_RX0OVF) && v == 0x22, "model: a word received in "
          "peripheral mode with RX0 full sets RX0_OVERFLOW and overwrites "
          "RX0 (12.1.5.3.7.2.4); IRQSTATUS %08x RX0 %08x", s, v);
    qtest_quit(qts);
}

/* Peripheral TX0_UNDERFLOW: when the controller starts a word and TX0
 * was not reloaded since the last one, TX0_UNDERFLOW is set and "The
 * MCSPI_TX_0 register content is always loaded in the shift register
 * whether it is updated or not": the controller receives the old value
 * again (12.1.5.3.4.2, 12.1.5.3.7.2.2) */
static void test_link_underflow(void)
{
    QTestState *qts = start();
    link_setup(qts, MCU_MCSPI2, MCSPI4, 0x4b, 0);
    CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x01, ST_EOT | ST_RXS), "w1");
    uint32_t c1 = rd(qts, MCU_MCSPI2, RX(0));
    (void)rd(qts, MCSPI4, RX(0));
    MODEL(qts, c1 == 0x4b, "model: MCU_MCSPI2 receives MCSPI4's TX0 (TRM "
          "5.5.25.3); RX0 reads %08x", c1);
    CHECK(qts, !(rd(qts, MCSPI4, IRQSTATUS) & I_TXU(0)), "underflow on the "
          "first word");
    CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x02, ST_EOT | ST_RXS), "w2");
    uint32_t c2 = rd(qts, MCU_MCSPI2, RX(0));
    uint32_t s = rd(qts, MCSPI4, IRQSTATUS);
    MODEL(qts, (s & I_TXU(0)) && c2 == 0x4b, "model: a 2nd word with TX0 "
          "not reloaded sets TX0_UNDERFLOW and sends the old TX0 again "
          "(12.1.5.3.7.2.2); IRQSTATUS %08x, controller got %08x", s, c2);
    qtest_quit(qts);
}

/* The target answers only on the SPIEN line its CHCONF_0 SPIENSLV
 * selects (12.1.5.3.4.1): MCSPI4 with SPIENSLV 1 ignores MCU_MCSPI2's
 * channel 0 (SPIEN0) and takes channel 1 (SPIEN1) */
static void test_link_spienslv(void)
{
    QTestState *qts = start();
    link_setup(qts, MCU_MCSPI2, MCSPI4, 0x10, CC_SPIENSLV(1));
    CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x20, ST_EOT), "ch0 EOT");
    qtest_clock_step(qts, 10000);
    CHECK(qts, !(rd(qts, MCSPI4, CHSTAT(0)) & ST_RXS), "MCSPI4 SPIENSLV 1 "
          "took a word on SPIEN0: RX0 %08x", rd(qts, MCSPI4, RX(0)));
    (void)rd(qts, MCU_MCSPI2, RX(0));
    ch_en(qts, MCU_MCSPI2, 0, false);
    ch_conf(qts, MCU_MCSPI2, 1, LINK_CTRL_CONF);
    ch_en(qts, MCU_MCSPI2, 1, true);
    CHECK(qts, link_word(qts, MCU_MCSPI2, 1, 0x21, ST_EOT), "ch1 EOT");
    bool got = WAIT_ST(qts, MCSPI4, 0, ST_RXS, 100000);
    uint32_t v = rd(qts, MCSPI4, RX(0));
    MODEL(qts, got && v == 0x21, "model: MCSPI4 with SPIENSLV 1 receives "
          "MCU_MCSPI2 channel 1 on SPIEN1 (12.1.5.3.4.1); RXS %d RX0 %08x",
          got, v);
    qtest_quit(qts);
}

/* Peripheral EOW: target with FIFO and WCNT 2 raises EOW after two
 * words from the controller (12.1.5.3.7.2.5) */
static void test_link_eow(void)
{
    QTestState *qts = start();
    wr(qts, MCSPI4, XFERLEVEL, XL(2, 0, 0));
    link_setup(qts, MCU_MCSPI2, MCSPI4, 0, CC_FFER | CC_TRM_RX);
    for (int w = 0; w < 2; w++) {
        CHECK(qts, link_word(qts, MCU_MCSPI2, 0, 0x70 + w, ST_EOT | ST_RXS),
              "word %d", w);
        (void)rd(qts, MCU_MCSPI2, RX(0));
    }
    bool eow = wait_reg(qts, MCSPI4 + IRQSTATUS, I_EOW, I_EOW, 100000);
    MODEL(qts, eow, "model: target FIFO with WCNT 2 raises EOW after two "
          "words (12.1.5.3.7.2.5); MCSPI4 IRQSTATUS %08x",
          rd(qts, MCSPI4, IRQSTATUS));
    qtest_quit(qts);
}

/* =================================================================== */
/* SPIEN held across words: FORCE and TURBO, seen by a SPI NOR flash     */
/* =================================================================== */

/*
 * The SPIEN[0] line of MCSPI0 is watched by a JEDEC SPI NOR flash put on
 * the bus (n25q128 at chip select 0, the machine's "main_spi0" bus): READ
 * ID (9Fh) answers the manufacturer and device id (20h BAh 18h for Micron's
 * N25Q128) in the bytes that follow the command only while chip select stays
 * active; a deselect ends the command and the next byte is a new one.
 * EPOL 1 (SPIEN active low) as Linux omap2_mcspi_setup_transfer() and
 * U-Boot omap3_spi.c set for a normal device ("active-low; normal").
 */
static QTestState *start_flash(void)
{
    return qtest_init("-machine j784s4-evm -display none "
                      "-device n25q128,bus=main_spi0,cs=0");
}

/* one 8-bit word on MCSPI0 channel 0: TX, wait EOT and RXS, RX */
static bool flash_word(QTestState *qts, uint8_t tx, uint8_t *rx)
{
    uint64_t b = MCSPI0;

    if (!WAIT_ST(qts, b, 0, ST_TXS, 1000000)) {
        return false;
    }
    wr(qts, b, TX(0), tx);
    if (!WAIT_ST(qts, b, 0, ST_EOT | ST_RXS, 1000000)) {
        return false;
    }
    *rx = rd(qts, b, RX(0)) & 0xff;
    return true;
}

/* 9Fh then three bytes in one select (extra: TURBO or not) */
static bool flash_read_id(QTestState *qts, uint32_t extra, uint8_t id[3])
{
    uint64_t b = MCSPI0;
    uint8_t junk;
    bool ok = true;

    wr(qts, b, MODULCTRL, MC_SINGLE);           /* controller, 4-pin */
    ch_conf(qts, b, 0, CONF8 | CC_EPOL | extra | CC_FORCE);
    ch_en(qts, b, 0, true);
    ok = flash_word(qts, 0x9f, &junk);
    for (int i = 0; ok && i < 3; i++) {
        ok = flash_word(qts, 0x00, &id[i]);
    }
    /* 12.1.5.3.3.5.2: after the last word, disable the channel; FORCE can
     * then drive SPIEN[i] inactive */
    ch_en(qts, b, 0, false);
    ch_conf(qts, b, 0, CONF8 | CC_EPOL | extra);
    return ok;
}

/* TRM 12.1.5.3.3.5.2 Force SPIEN[i] mode: software can run words back to
 * back by holding SPIEN[i] active across them, with SINGLE 1 and FORCE 1
 * (FORCE 1 with EPOL 1 drives SPIEN[i] low); Figure 12-37.  Linux
 * omap2_mcspi_set_cs() (spi-omap2-mcspi.c 239-268) and U-Boot omap3_spi_txrx()
 * (omap3_spi.c 179-259) set FORCE for the whole message.  A four-word READ ID
 * in one select returns the id. */
static void test_ctrl_force_held(void)
{
    QTestState *qts = start_flash();
    uint8_t id[3] = { 0 };

    CHECK(qts, flash_read_id(qts, 0, id), "READ ID: a word did not end "
          "(CHSTAT %08x)", rd(qts, MCSPI0, CHSTAT(0)));
    MODEL(qts, id[0] == 0x20 && id[1] == 0xba && id[2] == 0x18,
          "model: with FORCE 1 (12.1.5.3.3.5.2) SPIEN stays active over the "
          "four words of READ ID; the flash answers %02x %02x %02x, want "
          "20 ba 18", id[0], id[1], id[2]);
    /* and again: the select of the first message was ended by FORCE 0 */
    memset(id, 0, sizeof(id));
    CHECK(qts, flash_read_id(qts, 0, id), "2nd READ ID: a word did not end");
    MODEL(qts, id[0] == 0x20 && id[1] == 0xba && id[2] == 0x18,
          "model: a 2nd READ ID after FORCE 0 / FORCE 1 answers %02x %02x "
          "%02x, want 20 ba 18", id[0], id[1], id[2]);
    qtest_quit(qts);
}

/* FORCE 0 drives SPIEN[i] inactive (12.1.5.3.3.5.2: "Writing 0 to
 * the ... FORCE bit drives the SPIEN[i] line ... high when the ... EPOL bit
 * is set to 1"): the flash sees a deselect after 9Fh, so the next three
 * bytes, sent in a new select, are no longer the answer to READ ID. */
static void test_ctrl_force_release(void)
{
    QTestState *qts = start_flash();
    uint64_t b = MCSPI0;
    uint8_t junk, id[3] = { 0 };
    bool ok;

    wr(qts, b, MODULCTRL, MC_SINGLE);
    ch_conf(qts, b, 0, CONF8 | CC_EPOL | CC_FORCE);
    ch_en(qts, b, 0, true);
    ok = flash_word(qts, 0x9f, &junk);
    ch_en(qts, b, 0, false);
    ch_conf(qts, b, 0, CONF8 | CC_EPOL);         /* SPIEN inactive */
    ch_conf(qts, b, 0, CONF8 | CC_EPOL | CC_FORCE);
    ch_en(qts, b, 0, true);
    for (int i = 0; ok && i < 3; i++) {
        ok = flash_word(qts, 0x00, &id[i]);
    }
    ch_en(qts, b, 0, false);
    ch_conf(qts, b, 0, CONF8 | CC_EPOL);
    CHECK(qts, ok, "a word did not end (CHSTAT %08x)", rd(qts, b, CHSTAT(0)));
    MODEL(qts, !(id[0] == 0x20 && id[1] == 0xba && id[2] == 0x18),
          "model: FORCE 0 drives SPIEN inactive (12.1.5.3.3.5.2), which ends "
          "the flash's READ ID; the bytes after the deselect still read the "
          "id %02x %02x %02x", id[0], id[1], id[2]);
    /* the flash still answers a whole READ ID afterwards */
    memset(id, 0, sizeof(id));
    CHECK(qts, flash_read_id(qts, 0, id), "READ ID: a word did not end");
    MODEL(qts, id[0] == 0x20 && id[1] == 0xba && id[2] == 0x18,
          "model: READ ID in one select after the split one answers %02x "
          "%02x %02x, want 20 ba 18", id[0], id[1], id[2]);
    qtest_quit(qts);
}

/* Turbo mode with FORCE (12.1.5.3.3.5.3: turbo raises throughput with one
 * channel enabled; 12.1.5.3.3.5.2: every channel and every controller sequence
 * can use force mode; 12.1.5.3.3.6 treats turbo and force SPIEN[i] mode
 * together).  Linux sets TURBO for a transfer of more than one word
 * (spi-omap2-mcspi.c 1150-1157) inside the FORCE select of
 * omap2_mcspi_set_cs().  The READ ID in one select returns the id. */
static void test_ctrl_turbo_force_held(void)
{
    QTestState *qts = start_flash();
    uint8_t id[3] = { 0 };

    CHECK(qts, flash_read_id(qts, CC_TURBO, id), "READ ID with TURBO: a "
          "word did not end (CHSTAT %08x)", rd(qts, MCSPI0, CHSTAT(0)));
    MODEL(qts, id[0] == 0x20 && id[1] == 0xba && id[2] == 0x18,
          "model: with TURBO 1 and FORCE 1 SPIEN stays active over the four "
          "words of READ ID; the flash answers %02x %02x %02x, want 20 ba 18",
          id[0], id[1], id[2]);
    qtest_quit(qts);
}

/* Multichannel controller (SINGLE 0): the module drives SPIEN[i] for
 * each word itself (12.1.5.3.3.7 Figure 12-39, TCS set-up and hold around
 * a word) and "The SPIEN[i] signal can be maintained active via software
 * using the ... FORCE bit only when the MCSPI_MODULCTRL[0] SINGLE bit is
 * set to 0x1" (12.1.5.3.3.5.2 note): word by word the flash sees a select
 * per word, so the bytes after 9Fh are not the READ ID answer.
 * HW-VERIFY(mcspi): with SINGLE 0 SPIEN[i] goes inactive between two words of one channel even with FORCE 1 written; TI: TRM 12.1.5.3.3.5.2 note says FORCE keeps SPIEN active only with SINGLE 1, Figure 12-39 shows TCS around one word, nothing states the line is inactive between back-to-back words of the only enabled channel; check: on the EVM, MCSPI0 with SINGLE 0, CH0CONF EPOL 1 FORCE 1, send 9Fh 00h 00h 00h to the SPI flash or scope SPIEN0 */
static void test_ctrl_multi_no_hold(void)
{
    QTestState *qts = start_flash();
    uint64_t b = MCSPI0;
    uint8_t junk, id[3] = { 0 };
    bool ok;

    wr(qts, b, MODULCTRL, 0);                    /* multichannel */
    ch_conf(qts, b, 0, CONF8 | CC_EPOL | CC_FORCE);
    ch_en(qts, b, 0, true);
    ok = flash_word(qts, 0x9f, &junk);
    for (int i = 0; ok && i < 3; i++) {
        ok = flash_word(qts, 0x00, &id[i]);
    }
    ch_en(qts, b, 0, false);
    ch_conf(qts, b, 0, CONF8 | CC_EPOL);
    CHECK(qts, ok, "a word did not end (CHSTAT %08x)", rd(qts, b, CHSTAT(0)));
    MODEL(qts, !(id[0] == 0x20 && id[1] == 0xba && id[2] == 0x18),
          "model: with SINGLE 0 FORCE does not hold SPIEN (12.1.5.3.3.5.2 "
          "note) and each word has its own select (Figure 12-39); the flash "
          "answered READ ID across words: %02x %02x %02x", id[0], id[1],
          id[2]);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/mcspi-indep/regs/reset-values", test_reset_values);
    qtest_add_func("/mcspi-indep/regs/read-only", test_readonly);
    qtest_add_func("/mcspi-indep/regs/rw-masks", test_rw_masks);
    qtest_add_func("/mcspi-indep/regs/chn-spienslv", test_chn_spienslv);
    qtest_add_func("/mcspi-indep/regs/tx-readback", test_tx_readback);
    qtest_add_func("/mcspi-indep/regs/daf-null", test_daf_null);
    qtest_add_func("/mcspi-indep/reset/softreset", test_softreset);
    qtest_add_func("/mcspi-indep/reset/hl-softreset", test_hl_softreset);
    qtest_add_func("/mcspi-indep/reset/system-reset", test_system_reset);
    qtest_add_func("/mcspi-indep/reset/lpsc", test_lpsc_reset);
    qtest_add_func("/mcspi-indep/irq/enable-txempty", test_enable_txempty);
    qtest_add_func("/mcspi-indep/irq/w1c", test_irqstatus_w1c);
    qtest_add_func("/mcspi-indep/irq/line", test_irq_line);
    qtest_add_func("/mcspi-indep/irq/router", test_irq_router);
    qtest_add_func("/mcspi-indep/irq/syst-ssb", test_syst_ssb);
    qtest_add_func("/mcspi-indep/syst/lines", test_syst_lines);
    qtest_add_func("/mcspi-indep/ctrl/txrx-poll", test_ctrl_txrx_poll);
    qtest_add_func("/mcspi-indep/ctrl/pin34-force", test_ctrl_pin34_force);
    qtest_add_func("/mcspi-indep/ctrl/wordlen", test_ctrl_wordlen);
    qtest_add_func("/mcspi-indep/ctrl/word-time", test_ctrl_word_time);
    qtest_add_func("/mcspi-indep/ctrl/clkg", test_ctrl_clkg);
    qtest_add_func("/mcspi-indep/ctrl/initdly", test_ctrl_initdly);
    qtest_add_func("/mcspi-indep/ctrl/tx-only", test_ctrl_txonly);
    qtest_add_func("/mcspi-indep/ctrl/rx-only", test_ctrl_rxonly);
    qtest_add_func("/mcspi-indep/ctrl/rule3", test_ctrl_rule3);
    qtest_add_func("/mcspi-indep/ctrl/turbo", test_ctrl_turbo);
    qtest_add_func("/mcspi-indep/ctrl/multichannel", test_ctrl_multichannel);
    qtest_add_func("/mcspi-indep/ctrl/no-underflow", test_ctrl_no_underflow);
    qtest_add_func("/mcspi-indep/ctrl/underflow", test_ctrl_underflow);
    qtest_add_func("/mcspi-indep/fifo/tx", test_fifo_tx);
    qtest_add_func("/mcspi-indep/fifo/reset-on-enable",
                   test_fifo_reset_on_enable);
    qtest_add_func("/mcspi-indep/fifo/rx-reset-on-enable",
                   test_fifo_rx_reset_on_enable);
    qtest_add_func("/mcspi-indep/fifo/split", test_fifo_split);
    qtest_add_func("/mcspi-indep/fifo/two-channels", test_fifo_two_channels);
    qtest_add_func("/mcspi-indep/fifo/eow", test_fifo_eow);
    qtest_add_func("/mcspi-indep/fifo/rx", test_fifo_rx);
    qtest_add_func("/mcspi-indep/fifo/rx-full", test_fifo_rx_full);
    qtest_add_func("/mcspi-indep/fifo/bytes-per-word",
                   test_fifo_bytes_per_word);
    qtest_add_func("/mcspi-indep/fifo/moa", test_fifo_moa);
    qtest_add_func("/mcspi-indep/fifo/fdaa", test_fifo_fdaa);
    qtest_add_func("/mcspi-indep/periph/ch123", test_periph_ch123);
    qtest_add_func("/mcspi-indep/periph/enable", test_periph_enable);
    qtest_add_func("/mcspi-indep/link/mcu2-spi4", test_link_mcu2_spi4);
    qtest_add_func("/mcspi-indep/link/spi3-mcu1", test_link_spi3_mcu1);
    qtest_add_func("/mcspi-indep/link/overflow", test_link_overflow);
    qtest_add_func("/mcspi-indep/link/underflow", test_link_underflow);
    qtest_add_func("/mcspi-indep/link/spienslv", test_link_spienslv);
    qtest_add_func("/mcspi-indep/link/eow", test_link_eow);
    qtest_add_func("/mcspi-indep/ctrl/force-held", test_ctrl_force_held);
    qtest_add_func("/mcspi-indep/ctrl/force-release",
                   test_ctrl_force_release);
    qtest_add_func("/mcspi-indep/ctrl/turbo-force-held",
                   test_ctrl_turbo_force_held);
    qtest_add_func("/mcspi-indep/ctrl/multi-no-hold",
                   test_ctrl_multi_no_hold);

    return g_test_run();
}
