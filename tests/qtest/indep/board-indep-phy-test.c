/*
 * Independent tests for the board devices, part 2: the DP83867
 * Ethernet PHYs of the J784S4 EVM, over the CPSW's MDIO.
 *
 * Written from TI's documents only:
 *  - DP83867IR/CR data sheet SNLS484J: 7.4.2 (SMI, extended register
 *    access), 7.4.3 (auto-negotiation), 7.5.5 (resets), 7.5.6 (power
 *    saving), chapter 8 (registers);
 *  - TI's device tree: davinci_mdio (MCU CPSW2G) and main_cpsw1_mdio each
 *    hold one "ethernet-phy@0";
 *  - third reading: Linux drivers/net/phy/dp83867.c (ti-linux 11.02.18).
 *
 *
 * The EVM's PHYs are the 48-pin RGZ device (CFG2 reset "RGZ: 0", PHYCR
 * MDI_CROSSOVER "RGZ: 10"); fields the data sheet gives as "Strap" are
 * masked out of the reset values, except where TI's dts fixes the strap
 * (PHY address 0).  The link partner is QEMU's network backend
 * (-nic order from "-machine j784s4-evm,help": MCU_CPSW0, main CPSW1);
 * the cable is pulled and plugged with the monitor's set_link.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "board-indep-common.h"

typedef struct Phy {
    const char *name;
    uint64_t mdio;
    const char *nic;        /* monitor name of the NIC (info network) */
} Phy;

static const Phy phy_mcu  = { "mcu",   BMDIO_MCU,   "ti-k3-cpsw.0" };
static const Phy phy_main = { "cpsw1", BMDIO_MAIN1, "ti-k3-cpsw.1" };

#define PHYAD 0     /* dts: ethernet-phy@0, reg = <0> */

/* IEEE and vendor registers (chapter 8) */
#define BMCR      0x00
#define BMSR      0x01
#define PHYIDR1   0x02
#define PHYIDR2   0x03
#define ANAR      0x04
#define ANLPAR    0x05
#define ANER      0x06
#define ANNPTR    0x07
#define ANNPRR    0x08
#define CFG1      0x09
#define STS1      0x0a
#define REGCR     0x0d
#define ADDAR     0x0e
#define R1KSCR    0x0f
#define PHYCR     0x10
#define PHYSTS    0x11
#define MICR      0x12
#define ISR       0x13
#define CFG2      0x14
#define RECR      0x15
#define BISCR     0x16
#define STS2      0x17
#define CFG3      0x1e
#define CTRL      0x1f
/* extended (MMD 0x1f) */
#define CFG4        0x0031
#define RGMIICTL    0x0032
#define RGMIICTL2   0x0033
#define STRAP_STS1  0x006e
#define STRAP_STS2  0x006f
#define RGMIIDCTL   0x0086
#define LOOPCR      0x00fe
#define IO_MUX_CFG  0x0170

#define BMCR_RESET     (1u << 15)
#define BMCR_LOOPBACK  (1u << 14)
#define BMCR_SPEED_LSB (1u << 13)
#define BMCR_ANEG_EN   (1u << 12)
#define BMCR_PWRDOWN   (1u << 11)
#define BMCR_ISOLATE   (1u << 10)
#define BMCR_ANEG_RST  (1u << 9)
#define BMCR_DUPLEX    (1u << 8)
#define BMCR_COLTEST   (1u << 7)
#define BMCR_SPEED_MSB (1u << 6)

#define BMSR_ANEG_DONE (1u << 5)
#define BMSR_LINK      (1u << 2)

#define PHYSTS_SPEED   (3u << 14)
#define PHYSTS_1000    (2u << 14)
#define PHYSTS_100     (1u << 14)
#define PHYSTS_DUPLEX  (1u << 13)
#define PHYSTS_RESOLVED (1u << 11)
#define PHYSTS_LINK    (1u << 10)

#define ISR_SPEED      (1u << 14)
#define ISR_DUPLEX     (1u << 13)
#define ISR_ANEG_DONE  (1u << 11)
#define ISR_LINK       (1u << 10)

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -display none "
                                 "-nic user,id=n0 -nic user,id=n1");

    bmdio_init(qts, BMDIO_MCU);
    bmdio_init(qts, BMDIO_MAIN1);
    return qts;
}

static int rd(QTestState *qts, const Phy *p, int reg)
{
    return bmdio_read(qts, p->mdio, PHYAD, reg);
}

static void wr(QTestState *qts, const Phy *p, int reg, uint16_t v)
{
    bmdio_write(qts, p->mdio, PHYAD, reg, v);
}

/* 7.4.2.1.4 Read (No Post Increment) Operation */
static int xrd(QTestState *qts, const Phy *p, int reg)
{
    wr(qts, p, REGCR, 0x001f);
    wr(qts, p, ADDAR, reg);
    wr(qts, p, REGCR, 0x401f);
    return rd(qts, p, ADDAR);
}

/* 7.4.2.1.3 Write (No Post Increment) Operation */
static void xwr(QTestState *qts, const Phy *p, int reg, uint16_t v)
{
    wr(qts, p, REGCR, 0x001f);
    wr(qts, p, ADDAR, reg);
    wr(qts, p, REGCR, 0x401f);
    wr(qts, p, ADDAR, v);
}

static void set_link(QTestState *qts, const Phy *p, bool up)
{
    g_free(qtest_hmp(qts, "set_link %s %s", p->nic, up ? "on" : "off"));
}

/* Step time until (reg & mask) == want; up to 6 s (7.4.3.8: 2-3 s). */
static bool wait_reg(QTestState *qts, const Phy *p, int reg, uint16_t mask,
                     uint16_t want)
{
    for (int t = 0; t < 600; t++) {
        int v = rd(qts, p, reg);
        if (v >= 0 && (v & mask) == want) {
            return true;
        }
        qtest_clock_step(qts, 10 * 1000 * 1000);
    }
    return false;
}

/* Wait for the live link (PHYSTS bit 10 is not latched, Table 8-16). */
static bool wait_link(QTestState *qts, const Phy *p, bool up)
{
    return wait_reg(qts, p, PHYSTS, PHYSTS_LINK, up ? PHYSTS_LINK : 0);
}

/* ------------------------------------------------------------------ */

/*
 * B-PHY-1.  7.5.4 / dts: one PHY per MDIO bus, at address 0; 8.3/8.4:
 * PHYIDR1 0x2000, PHYIDR2 OUI_LSB 101000, model 100011, revision 0001 =
 * 0xA231 (dp83867.c DP83867_PHY_ID 0x2000a231).  Both read-only.
 */
static void test_id(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    CKH(rd(qts, p, PHYIDR1), 0x2000);
    CKH(rd(qts, p, PHYIDR2), 0xa231);
    wr(qts, p, PHYIDR1, 0xffff);
    wr(qts, p, PHYIDR2, 0x0000);
    CKH(rd(qts, p, PHYIDR1), 0x2000);
    CKH(rd(qts, p, PHYIDR2), 0xa231);
    b_ck_end(qts, "SNLS484J 8.3/8.4: PHYIDR1 0x2000, PHYIDR2 0xA231, "
             "read-only");
}

/*
 * B-PHY-2.  dts: the bus holds only ethernet-phy@0: no other address
 * acknowledges (7.4.2: the PHY answers its strapped address only).
 */
static void test_only_address_0(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    GString *others = g_string_new(NULL);

    CKT((bmdio_read(qts, p->mdio, 0, BMSR)) >= (0));
    for (int a = 1; a < 32; a++) {
        if (bmdio_read(qts, p->mdio, a, PHYIDR1) >= 0) {
            g_string_append_printf(others, " %d", a);
        }
    }
    if (others->len) {
        MODEL_DISAGREES("model: TI's dts has one PHY (address 0) on the %s "
                        "MDIO bus; addresses%s acknowledge too",
                        p->name, others->str);
    }
    g_string_free(others, true);
    b_ck_end(qts, "TI's dts: one PHY per MDIO bus, at address 0");
}

/*
 * B-PHY-3.  Reset values of the registers whose defaults the data sheet
 * gives as constants (strap fields masked): Tables 8-1..8-27.
 */
static void test_reset_values(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    static const struct { int reg; uint16_t mask, val; const char *n; } t[] = {
        /* BMCR: bit 6 = 1; 12 (AN enable) and 8 (duplex) are straps */
        { BMCR,   0xeeff, 0x0040, "BMCR" },
        /* BMSR: RO/P bits 15:6, 3, 0 */
        { BMSR,   0xffc9, 0x7949, "BMSR" },
        /* ANAR: selector 00001, 8:5 strap */
        { ANAR,   0xfe1f, 0x0001, "ANAR" },
        /* ANER: bits 6, 5, 2 = 1; status bits 4, 3, 1, 0 masked */
        { ANER,   0xffe4, 0x0064, "ANER" },
        { ANNPTR, 0xffff, 0x2001, "ANNPTR" },
        /* CFG1: RGZ bit 9 = 1, bit 8 = 1 */
        { CFG1,   0xffff, 0x0300, "CFG1" },
        { REGCR,  0xffff, 0x0000, "REGCR" },
        { R1KSCR, 0xffff, 0x3000, "1KSCR" },
        /* PHYCR: 15:14 01, 13:11 010, RGZ 6:5 10, bit 3 1 */
        { PHYCR,  0xffff, 0x5048, "PHYCR" },
        { MICR,   0xffff, 0x0000, "MICR" },
        /* CFG2: Table 8-19, RGZ bit 9 = 0 */
        { CFG2,   0xffff, 0x2947, "CFG2" },
        { RECR,   0xffff, 0x0000, "RECR" },
        { BISCR,  0xffff, 0x0000, "BISCR" },
        /* CFG3: TDR_DONE (bit 1) = 1 */
        { CFG3,   0xffff, 0x0002, "CFG3" },
        { CTRL,   0xffff, 0x0000, "CTRL" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v = rd(qts, p, t[i].reg);
        if (v < 0 || (v & t[i].mask) != t[i].val) {
            b_note( " %s=0x%04x(want 0x%04x mask 0x%04x)",
                                   t[i].n, v, t[i].val, t[i].mask);
        }
    }
    b_ck_end(qts, "SNLS484J Tables 8-1..8-27 reset values");
}

/*
 * B-PHY-4.  Extended register reset values (MMD 0x1f): CFG4 Table 8-32
 * (bit 12, bit 7, 6:1 = 001000; bit 0 strap), RGMIICTL Table 8-33 (RGZ:
 * RGMII_EN 1, thresholds 10/10, both clock delays 1 = 0x00d3), RGMIICTL2
 * 0, STRAP_STS2 bit 8 = 1 ("Normal operation"), LOOPCR 0xE721 (Table
 * 8-57), IO_MUX_CFG CLK_O_SEL 01100 (7.4.2.1.7: "expected default value is
 * 0x0C10"; 4:0 is trim), STRAP_STS1 PHY address strap = 0 (dts reg 0).
 */
static void test_ext_reset_values(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    static const struct { int reg; uint16_t mask, val; const char *n; } t[] = {
        { CFG4,       0xfffe, 0x1090, "CFG4" },
        { RGMIICTL,   0xffff, 0x00d3, "RGMIICTL" },
        { RGMIICTL2,  0xffff, 0x0000, "RGMIICTL2" },
        { STRAP_STS1, 0x081f, 0x0000, "STRAP_STS1" },
        { STRAP_STS2, 0xfb88, 0x0100, "STRAP_STS2" },
        { RGMIIDCTL,  0xff11, 0x0000, "RGMIIDCTL" },
        { LOOPCR,     0xffff, 0xe721, "LOOPCR" },
        { IO_MUX_CFG, 0xffe0, 0x0c00, "IO_MUX_CFG" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v = xrd(qts, p, t[i].reg);
        if (v < 0 || (v & t[i].mask) != t[i].val) {
            b_note( " %s=0x%04x(want 0x%04x mask 0x%04x)",
                                   t[i].n, v, t[i].val, t[i].mask);
        }
    }
    b_ck_end(qts, "SNLS484J Tables 8-32..8-112 reset values of the extended "
             "registers");
}

/*
 * B-PHY-31.  Reset values of the LED, test-mode, MDIX, fast-link-drop,
 * 100BASE-TX, BIST, equaliser, DSP, receive-filter, GPIO-mux and TDR
 * registers (SNLS484J 8.22-8.24 and 8.27-8.123, the DEFAULT column of each
 * table put together; registers with strap, trim or live status fields are
 * left to B-PHY-4 or left out).  0x18-0x1A are read directly, the others
 * through REGCR/ADDAR.
 */
static void test_vendor_reset_values(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    static const struct { int reg; uint16_t val; const char *n; } t[] = {
        { 0x018, 0x6150, "LEDCR1" }, { 0x019, 0x4444, "LEDCR2" },
        { 0x01a, 0x0002, "LEDCR3" }, { 0x025, 0x0400, "TMCH_CTRL" },
        { 0x02c, 0x141f, "RAMDIX_TMR_CFG" }, { 0x02d, 0x0000, "FLD_CFG" },
        { 0x02e, 0x0221, "FLD_THR_CFG" }, { 0x043, 0x07a0, "100CR" },
        { 0x053, 0x2055, "VTM_CFG" }, { 0x07b, 0x05dc, "BICSR3" },
        { 0x07c, 0x007d, "BICSR4" }, { 0x08a, 0x0000, "CRE" },
        { 0x0a2, 0x0810, "ALFTAB" }, { 0x0a3, 0x1010, "ALFTCD" },
        { 0x0b3, 0x0088, "CRLPF" }, { 0x0c0, 0x0000, "ECRE" },
        { 0x0c6, 0x0000, "PLLCTL" }, { 0x0dd, 0x0200, "ANA_LD_DATA_CTRL" },
        { 0x0e4, 0x0000, "DSP_CFG3" }, { 0x0e9, 0x9f22, "SYNC_FIFO_CTRL" },
        { 0x0ef, 0x0000, "DSP_HYBRID_CFG2" }, { 0x100, 0x051c, "DSP_CONFIG" },
        { 0x102, 0x6333, "DSP_SEL0" }, { 0x103, 0x4454, "DSP_SEL1" },
        { 0x104, 0x2447, "DSP_SEL2" }, { 0x115, 0x3033, "DSP_FLR_SEL0" },
        { 0x118, 0x0371, "DSP_FLR_SEL3" }, { 0x11d, 0x6b6a, "DSP_FLR_TLOOP1" },
        { 0x11e, 0x2ff8, "DSP_FLR_TLOOP2" }, { 0x12c, 0x0c2d, "DSP_FFE_CFG" },
        { 0x134, 0x0004, "RXFCFG" }, { 0x136, 0x0000, "RXFPMD1" },
        { 0x137, 0x0000, "RXFPMD2" }, { 0x13c, 0x0000, "RXFPAT1" },
        { 0x15b, 0x0000, "RXFPAT32" }, { 0x171, 0x0000, "GPIO_MUX_CTRL1" },
        { 0x172, 0x0000, "GPIO_MUX_CTRL2" }, { 0x180, 0x0752, "TDR_GEN_CFG1" },
        { 0x186, 0x31d7, "TDR_THR_CFG1" }, { 0x187, 0x0d9b, "TDR_THR_CFG2" },
        { 0x189, 0x0014, "TDR_GEN_CFG5" }, { 0x1c2, 0x7e9e, "DSP_LDR_STEP4" },
        { 0x1c3, 0xf3c6, "DSP_FLR_STEP4" }, { 0x1c4, 0x01c2, "DSP_FLR_STEP5" },
        { 0x1c5, 0x1c70, "DSP_FLR_STEP67" }, { 0x1d5, 0x0f50, "PROG_GAIN" },
    };
    int bad = 0;

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v = t[i].reg < 0x20 ? rd(qts, p, t[i].reg) : xrd(qts, p, t[i].reg);

        if (v != t[i].val) {
            bad++;
            b_note(" %s(0x%03x)=0x%04x TI 0x%04x", t[i].n, t[i].reg, v,
                   t[i].val);
        }
    }
    if (bad) {
        b_note(" [%d of %d differ]", bad, (int)ARRAY_SIZE(t));
    }
    b_ck_end(qts, "SNLS484J 8.22-8.24, 8.27-8.123: reset values of the LED, "
             "FLD, BIST, DSP, receive-filter and TDR registers");
}

/*
 * B-PHY-5.  Access types: RW fields store, RO/reserved fields ignore
 * writes (Tables 8-1, 8-5, 8-8, 8-10, 8-12, 8-15, 8-17, 8-19, 8-21, 8-26).
 * "rw" = bits the tables give as RW (self-clearing and strap-forced bits
 * left out), "ro" = bits given as RO/RESERVED "writes ignored".
 */
static void test_access(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    static const struct { int reg; uint16_t rw, ro; const char *n; } t[] = {
        { ANAR,   0xadff, 0x4200, "ANAR" },
        { ANNPTR, 0xb7ff, 0x4800, "ANNPTR" },
        { CFG1,   0x1f80, 0x007f, "CFG1" },     /* test modes not entered */
        { PHYCR,  0xc063, 0x0008, "PHYCR" },    /* 13:11: driver writes */
        { MICR,   0xfd7f, 0x0280, "MICR" },
        { CFG2,   0x2f40, 0xd0bf, "CFG2" },
        { BISCR,  0xe000, 0x0f00, "BISCR" },    /* no loopback/generator */
        { CFG3,   0xfb00, 0x043c, "CFG3" },     /* INT_OE/FORCE/TDR apart */
        { REGCR,  0xc01f, 0x3fe0, "REGCR" },
        { BMSR,   0x0000, 0xffff, "BMSR" },
        { R1KSCR, 0x0000, 0xffff, "1KSCR" },
        { PHYSTS, 0x0000, 0xffff, "PHYSTS" },
        { ANER,   0x0000, 0xffff, "ANER" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v0 = rd(qts, p, t[i].reg);
        int a, b;

        wr(qts, p, t[i].reg, (v0 & ~t[i].rw) | (t[i].rw & 0xffff) |
                              (~v0 & t[i].ro));
        a = rd(qts, p, t[i].reg);
        wr(qts, p, t[i].reg, (v0 & ~t[i].rw) | (~v0 & t[i].ro));
        b = rd(qts, p, t[i].reg);
        /* status bits may move on their own: compare under the masks */
        if ((a & t[i].rw) != t[i].rw || (b & t[i].rw) != 0) {
            b_note( " %s rw 0x%04x: ones 0x%04x zeros "
                                   "0x%04x", t[i].n, t[i].rw, a, b);
        }
        if (t[i].reg != BMSR && t[i].reg != PHYSTS && t[i].reg != ANER &&
            ((a & t[i].ro) != (v0 & t[i].ro) ||
             (b & t[i].ro) != (v0 & t[i].ro))) {
            b_note( " %s ro 0x%04x: was 0x%04x, after "
                                   "writes 0x%04x 0x%04x", t[i].n, t[i].ro,
                                   v0, a, b);
        }
        wr(qts, p, t[i].reg, v0);
    }
    /* BMSR RO/P bits and 1KSCR after the write attempts */
    if ((rd(qts, p, BMSR) & 0xffc9) != 0x7949) {
        b_note( " BMSR changed by a write");
    }
    if (rd(qts, p, R1KSCR) != 0x3000) {
        b_note( " 1KSCR changed by a write");
    }
    b_ck_end(qts, "SNLS484J chapter 8 access types (RW stores, RO/reserved "
             "ignores writes)");
}

/*
 * B-PHY-6.  BMCR (Table 8-1): bits 14, 13, 12, 10, 8, 7, 6 are RW; 5:0
 * "Write ignored, read as 0".
 */
static void test_bmcr_bits(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    const uint16_t rw = BMCR_LOOPBACK | BMCR_SPEED_LSB | BMCR_ISOLATE |
                        BMCR_DUPLEX | BMCR_COLTEST | BMCR_SPEED_MSB;

    wr(qts, p, BMCR, 0x003f);          /* everything RW off, reserved on */
    CKH(rd(qts, p, BMCR) & 0x7dff, 0x0000);
    for (int b = 6; b < 15; b++) {
        if (!(rw & (1u << b))) {
            continue;
        }
        wr(qts, p, BMCR, 1u << b);
        CKH(rd(qts, p, BMCR) & 0x7dff, 1u << b);
    }
    wr(qts, p, BMCR, BMCR_ANEG_EN | BMCR_SPEED_MSB | BMCR_DUPLEX);
    CKH(rd(qts, p, BMCR) & 0x7dff, BMCR_ANEG_EN | BMCR_SPEED_MSB | BMCR_DUPLEX);
    b_ck_end(qts, "SNLS484J Table 8-1: BMCR 14,13,12,10,8,7,6 RW, 5:0 write "
             "ignored read 0");
}

/*
 * B-PHY-7.  7.4.2.1 / 8.12: REGCR function 00 = address, 01 = data without
 * post increment; ADDAR reads back the address in function 00 (7.4.2.1.2).
 */
static void test_ext_address_data(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    wr(qts, p, REGCR, 0x001f);
    wr(qts, p, ADDAR, RGMIIDCTL);
    CKH(rd(qts, p, ADDAR), RGMIIDCTL);  /* read address */
    wr(qts, p, REGCR, 0x401f);
    wr(qts, p, ADDAR, 0x00a5);
    CKH(rd(qts, p, ADDAR), 0x00a5);
    CKH(rd(qts, p, ADDAR), 0x00a5);     /* no increment */
    wr(qts, p, REGCR, 0x001f);
    CKH(rd(qts, p, ADDAR), RGMIIDCTL);  /* address kept */
    /* a second address, the first register keeps its data */
    xwr(qts, p, RGMIICTL, 0x00d1);
    CKH(xrd(qts, p, RGMIICTL), 0x00d1);
    CKH(xrd(qts, p, RGMIIDCTL), 0x00a5);
    b_ck_end(qts, "SNLS484J 7.4.2.1.1-4: REGCR function 00 address, 01 data "
             "without increment");
}

/*
 * B-PHY-8.  Table 7-3 function 10: "for both reads and writes, the value in
 * the address register is incremented" (7.4.2.1.5 / 7.4.2.1.6).
 */
static void test_ext_post_increment(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    /* write 0x0032 then 0x0033 in one run */
    wr(qts, p, REGCR, 0x001f);
    wr(qts, p, ADDAR, RGMIICTL);
    wr(qts, p, REGCR, 0x801f);
    wr(qts, p, ADDAR, 0x00d0);
    wr(qts, p, ADDAR, 0x0010);
    wr(qts, p, REGCR, 0x001f);
    CKH(rd(qts, p, ADDAR), RGMIICTL + 2);
    CKH(xrd(qts, p, RGMIICTL), 0x00d0);
    CKH(xrd(qts, p, RGMIICTL2), 0x0010);
    /* read both in one run */
    wr(qts, p, REGCR, 0x001f);
    wr(qts, p, ADDAR, RGMIICTL);
    wr(qts, p, REGCR, 0x801f);
    CKH(rd(qts, p, ADDAR), 0x00d0);
    CKH(rd(qts, p, ADDAR), 0x0010);
    wr(qts, p, REGCR, 0x001f);
    CKH(rd(qts, p, ADDAR), RGMIICTL + 2);
    b_ck_end(qts, "SNLS484J Table 7-3 function 10: address incremented after "
             "reads and writes");
}

/*
 * B-PHY-9.  Table 7-3 function 11: "for write accesses only, the value in
 * the address register is incremented.  For read accesses, the value of
 * the address register remains unchanged."
 */
static void test_ext_post_increment_write_only(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    xwr(qts, p, RGMIICTL, 0x00d3);
    xwr(qts, p, RGMIICTL2, 0x0000);
    wr(qts, p, REGCR, 0x001f);
    wr(qts, p, ADDAR, RGMIICTL);
    wr(qts, p, REGCR, 0xc01f);
    CKH(rd(qts, p, ADDAR), 0x00d3);
    CKH(rd(qts, p, ADDAR), 0x00d3);     /* reads stay */
    wr(qts, p, ADDAR, 0x00d1);                          /* 0x32, then ++ */
    CKH(rd(qts, p, ADDAR), 0x0000);     /* now 0x33 */
    wr(qts, p, ADDAR, 0x0010);                          /* 0x33, then ++ */
    wr(qts, p, REGCR, 0x001f);
    CKH(rd(qts, p, ADDAR), RGMIICTL + 2);
    CKH(xrd(qts, p, RGMIICTL), 0x00d1);
    CKH(xrd(qts, p, RGMIICTL2), 0x0010);
    b_ck_end(qts, "SNLS484J Table 7-3 function 11: address incremented after "
             "writes only");
}

/*
 * B-PHY-10.  7.4.2.1: "All accesses through registers REGCR and ADDAR must
 * use the correct DEVAD.  Transactions with other DEVAD are ignored."
 */
static void test_ext_wrong_devad(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    xwr(qts, p, RGMIIDCTL, 0x0077);
    /* DEVAD 7 (the IEEE auto-negotiation MMD): the PHY has no such MMD */
    wr(qts, p, REGCR, 0x0007);
    wr(qts, p, ADDAR, RGMIIDCTL);
    wr(qts, p, REGCR, 0x4007);
    wr(qts, p, ADDAR, 0x0011);
    CKH(xrd(qts, p, RGMIIDCTL), 0x0077);
    b_ck_end(qts, "SNLS484J 7.4.2.1: transactions with a DEVAD other than "
             "0x1f are ignored");
}

/*
 * B-PHY-11.  7.4.2.1: "The standard register set, MDIO registers 0 to 31,
 * is accessed using the normal direct-MDIO access or the indirect method,
 * except for register REGCR (0x0D) and ADDAR (0x0E)".
 */
static void test_ext_reaches_standard(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int a = xrd(qts, p, PHYIDR1), b = xrd(qts, p, PHYIDR2);

    if (a != 0x2000 || b != 0xa231) {
        MODEL_DISAGREES("model: SNLS484J 7.4.2.1 says registers 0-31 are "
                        "also reachable by the indirect method; extended "
                        "address 2/3 reads 0x%04x/0x%04x, not 0x2000/0xa231",
                        a, b);
        b_ck_end(qts, "SNLS484J 7.4.2.1: registers 0-31 also reachable by the "
                 "indirect method");
        return;
    }
    xwr(qts, p, MICR, 0x0400);
    CKH(rd(qts, p, MICR), 0x0400);
    b_ck_end(qts, "SNLS484J 7.4.2.1: registers 0-31 also reachable by the "
             "indirect method");
}

/*
 * B-PHY-12.  Extended RW fields store: RGMIICTL 7:3, 1:0 (bit 2 and 15:8
 * reserved), RGMIICTL2 bit 4, RGMIIDCTL 7:0, IO_MUX_CFG 12:8, 6, 4:0;
 * STRAP_STS1/2 are read-only (Tables 8-33, 8-34, 8-38, 8-39, 8-45, 8-112).
 */
static void test_ext_access(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    static const struct { int reg; uint16_t rw; const char *n; } t[] = {
        { RGMIICTL,   0x00fb, "RGMIICTL" },
        { RGMIICTL2,  0x0010, "RGMIICTL2" },
        { RGMIIDCTL,  0x00ff, "RGMIIDCTL" },
        { IO_MUX_CFG, 0x1f5f, "IO_MUX_CFG" },
        { STRAP_STS1, 0x0000, "STRAP_STS1" },
        { STRAP_STS2, 0x0000, "STRAP_STS2" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v0 = xrd(qts, p, t[i].reg), a, b;

        xwr(qts, p, t[i].reg, 0xffff);
        a = xrd(qts, p, t[i].reg);
        xwr(qts, p, t[i].reg, 0x0000);
        b = xrd(qts, p, t[i].reg);
        if (a != ((v0 & ~t[i].rw) | t[i].rw) || b != (v0 & ~t[i].rw)) {
            b_note( " %s (rw 0x%04x, reset 0x%04x): "
                                   "after ones 0x%04x, after zeros 0x%04x",
                                   t[i].n, t[i].rw, v0, a, b);
        }
        xwr(qts, p, t[i].reg, v0);
    }
    b_ck_end(qts, "SNLS484J Tables 8-33/34/38/39/45/112 access types");
}

/* Scribble over IEEE, vendor and extended registers. */
static void scribble(QTestState *qts, const Phy *p)
{
    wr(qts, p, ANAR, 0x0c01);           /* pause bits only */
    wr(qts, p, CFG1, 0x0200);           /* no 1000 half */
    wr(qts, p, MICR, 0x4c00);
    wr(qts, p, PHYCR, 0x9048);          /* FIFO depth 10 */
    xwr(qts, p, RGMIIDCTL, 0x0097);
    xwr(qts, p, RGMIICTL, 0x00d0);
}

/*
 * B-PHY-13.  7.5.5.2 IEEE Software Reset: BMCR bit 15 "resets the
 * IEEE-defined standard registers"; "self-clearing" (Table 8-1).  The
 * vendor-specific and extended registers keep their values (7.5.5.3 names
 * the global reset as the one that also resets those).
 * HW-VERIFY(board): BMCR.RESET leaves MICR/PHYCR and the extended registers
 * as written; TI: SNLS484J 7.5.5.2 says only "This bit resets the
 * IEEE-defined standard registers", silent on the others; check: on the
 * EVM write MICR and RGMIIDCTL (mdio tool or U-Boot "mdio write"), set
 * BMCR bit 15, read them back.
 */
static void test_bmcr_reset(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int anar0 = rd(qts, p, ANAR), cfg10 = rd(qts, p, CFG1);
    int bmcr0 = rd(qts, p, BMCR);

    scribble(qts, p);
    wr(qts, p, BMCR, BMCR_RESET | BMCR_ISOLATE);
    CKT(wait_reg(qts, p, BMCR, BMCR_RESET, 0));
    CKH(rd(qts, p, BMCR), bmcr0);
    CKH(rd(qts, p, ANAR), anar0);
    CKH(rd(qts, p, CFG1), cfg10);
    if (rd(qts, p, MICR) != 0x4c00 || rd(qts, p, PHYCR) != 0x9048 ||
        xrd(qts, p, RGMIIDCTL) != 0x0097 || xrd(qts, p, RGMIICTL) != 0x00d0) {
        MODEL_DISAGREES("model: SNLS484J 7.5.5.2 says BMCR.RESET resets the "
                        "IEEE-defined standard registers (7.5.5.3: the "
                        "extended ones need CTRL.SW_RESET); after BMCR.RESET "
                        "MICR 0x%04x PHYCR 0x%04x RGMIIDCTL 0x%04x RGMIICTL "
                        "0x%04x (written 0x4c00 0x9048 0x0097 0x00d0)",
                        rd(qts, p, MICR), rd(qts, p, PHYCR),
                        xrd(qts, p, RGMIIDCTL), xrd(qts, p, RGMIICTL));
    }
    b_ck_end(qts, "SNLS484J 7.5.5.2: BMCR.RESET self-clears and resets the "
             "IEEE-defined standard registers");
}

/*
 * B-PHY-14.  7.5.5.3 Global Software Reset: CTRL bit 15 "resets all the
 * internal circuits in the PHY including IEEE-defined registers and all
 * the extended registers ... all registers are reset to default values";
 * SC (Table 8-27).  dp83867_phy_reset() writes it and then re-writes
 * PHYCR.
 */
static void test_ctrl_sw_reset(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int anar0 = rd(qts, p, ANAR), cfg10 = rd(qts, p, CFG1);
    int dctl0 = xrd(qts, p, RGMIIDCTL), ctl0 = xrd(qts, p, RGMIICTL);

    scribble(qts, p);
    wr(qts, p, CTRL, 0x8000);
    CKT(wait_reg(qts, p, CTRL, 0xc000, 0));
    CKH(rd(qts, p, ANAR), anar0);
    CKH(rd(qts, p, CFG1), cfg10);
    CKH(rd(qts, p, MICR), 0x0000);
    CKH(rd(qts, p, PHYCR), 0x5048);
    CKH(xrd(qts, p, RGMIIDCTL), dctl0);
    CKH(xrd(qts, p, RGMIICTL), ctl0);
    b_ck_end(qts, "SNLS484J 7.5.5.3: CTRL.SW_RESET resets every register "
             "incl. extended, self-clears");
}

/*
 * B-PHY-15.  7.5.5.4 Global Software Restart: CTRL bit 14 "resets all the
 * PHY circuits except the registers in the Register File"; SC.
 */
static void test_ctrl_sw_restart(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    scribble(qts, p);
    wr(qts, p, CTRL, 0x4000);
    CKT(wait_reg(qts, p, CTRL, 0xc000, 0));
    CKH(rd(qts, p, ANAR), 0x0c01);
    CKH(rd(qts, p, CFG1), 0x0200);
    CKH(rd(qts, p, MICR), 0x4c00);
    CKH(rd(qts, p, PHYCR), 0x9048);
    CKH(xrd(qts, p, RGMIIDCTL), 0x0097);
    CKH(xrd(qts, p, RGMIICTL), 0x00d0);
    /* the link comes back after the restart */
    CKT(wait_link(qts, p, true));
    b_ck_end(qts, "SNLS484J 7.5.5.4: CTRL.SW_RESTART keeps the register file, "
             "self-clears");
}

/*
 * B-PHY-16.  7.4.3 with a 1000BASE-T full-duplex partner: BMSR.5 (AN
 * complete) and BMSR.2 (link), PHYSTS speed 10 = 1000, duplex, resolved,
 * link (Table 8-16); ANLPAR ACK and the partner's abilities (Table 8-6);
 * ANER.0 LP_AN_ABLE; STS1 partner 1000BASE-T FD and both receivers OK
 * (Table 8-11).
 */
static void test_link_up_status(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int v;

    CKT(wait_link(qts, p, true));
    rd(qts, p, BMSR);                               /* drop a latched low */
    v = rd(qts, p, BMSR);
    CKH(v & (BMSR_ANEG_DONE | BMSR_LINK), BMSR_ANEG_DONE | BMSR_LINK);
    v = rd(qts, p, PHYSTS);
    CKH(v & (PHYSTS_SPEED | PHYSTS_DUPLEX | PHYSTS_RESOLVED |
                         PHYSTS_LINK), PHYSTS_1000 | PHYSTS_DUPLEX | PHYSTS_RESOLVED | PHYSTS_LINK);
    v = rd(qts, p, ANLPAR);
    CKH(v & 0x4000, 0x4000);        /* ACK */
    CKH(v & 0x001f, 0x0001);        /* 802.3 selector */
    CKT((v & 0x01e0) != 0);             /* some 10/100 ability */
    CKH(rd(qts, p, ANER) & 1, 1);
    v = rd(qts, p, STS1);
    CKH(v & 0x3800, 0x3800);
    b_ck_end(qts, "SNLS484J Tables 8-2, 8-6, 8-7, 8-11, 8-16 with a "
             "1000BASE-T full-duplex partner");
}

/*
 * B-PHY-17.  Table 8-2 bit 2 (RO/LL): "The occurrence of a link failure
 * condition causes the Link Status bit to clear.  Once cleared, this bit
 * can only be set by establishing a good link condition and a read through
 * the management interface."  PHYSTS bit 10 is the live link.
 */
static void test_bmsr_link_latches_low(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    CKT(wait_link(qts, p, true));
    rd(qts, p, BMSR);
    CKH(rd(qts, p, BMSR) & BMSR_LINK, BMSR_LINK);
    set_link(qts, p, false);
    CKT(wait_link(qts, p, false));
    CKH(rd(qts, p, BMSR) & BMSR_LINK, 0);
    CKH(rd(qts, p, BMSR) & (BMSR_LINK | BMSR_ANEG_DONE), 0);
    /* the latched low was read while the link was down: nothing is latched
     * any more, so the returning link shows at the next read */
    set_link(qts, p, true);
    CKT(wait_link(qts, p, true));
    CKH(rd(qts, p, BMSR) & BMSR_LINK, BMSR_LINK);
    /* a drop-out between two reads is still seen (latched low) */
    set_link(qts, p, false);
    CKT(wait_link(qts, p, false));
    set_link(qts, p, true);
    CKT(wait_link(qts, p, true));
    CKH(rd(qts, p, BMSR) & BMSR_LINK, 0);
    CKH(rd(qts, p, BMSR) & BMSR_LINK, BMSR_LINK);
    b_ck_end(qts, "SNLS484J Table 8-2 bit 2: link status latches low until "
             "read; PHYSTS.10 live");
}

/*
 * B-PHY-18.  Link down clears the partner's view: PHYSTS link 0, ANLPAR
 * 0 again is not required by the text; BMSR.5 (AN complete) is 0 while
 * auto-negotiation runs without a partner (Table 8-2), PHYSTS.11 "Auto-
 * Negotiation is enabled and has not completed" = 0.
 */
static void test_link_down_status(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int v;

    CKT(wait_link(qts, p, true));
    set_link(qts, p, false);
    CKT(wait_link(qts, p, false));
    rd(qts, p, BMSR);
    v = rd(qts, p, BMSR);
    CKH(v & (BMSR_ANEG_DONE | BMSR_LINK), 0);
    v = rd(qts, p, PHYSTS);
    CKH(v & (PHYSTS_RESOLVED | PHYSTS_LINK), 0);
    CKH(rd(qts, p, STS1) & 0x3000, 0);  /* receivers */
    b_ck_end(qts, "SNLS484J Tables 8-2, 8-16: no link, auto-negotiation not "
             "complete");
}

/*
 * B-PHY-19.  8.17: "If an event has occurred since the last read of this
 * register, the corresponding status bit sets.  The status indications in
 * this register sets even if the interrupt is not enabled."  LH, COR.
 */
static void test_isr_latch_clear_on_read(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int v;

    CKT(wait_link(qts, p, true));
    CKH(rd(qts, p, MICR), 0);       /* nothing enabled */
    rd(qts, p, ISR);
    CKH(rd(qts, p, ISR), 0);        /* cleared by the read */
    set_link(qts, p, false);
    CKT(wait_link(qts, p, false));
    v = rd(qts, p, ISR);
    CKH(v & ISR_LINK, ISR_LINK);
    CKH(rd(qts, p, ISR) & ISR_LINK, 0);
    set_link(qts, p, true);
    CKT(wait_link(qts, p, true));
    v = rd(qts, p, ISR);
    CKH(v & (ISR_LINK | ISR_ANEG_DONE), ISR_LINK | ISR_ANEG_DONE);
    CKH(rd(qts, p, ISR), 0);
    /* down and up between two reads: still latched */
    set_link(qts, p, false);
    CKT(wait_link(qts, p, false));
    set_link(qts, p, true);
    CKT(wait_link(qts, p, true));
    CKH(rd(qts, p, ISR) & ISR_LINK, ISR_LINK);
    b_ck_end(qts, "SNLS484J 8.17: ISR bits latch on events even when not "
             "enabled, clear on read");
}

/*
 * B-PHY-20.  Table 8-1 bit 9: "Restart Auto-Negotiation ... self-clearing
 * ... If Auto-Negotiation is disabled (bit 12 = 0), this bit is ignored";
 * 7.4.3.6: the link drops (break_link_timer) and negotiation completes
 * again: ISR link change and AN complete.
 * HW-VERIFY(board): a restart drops the link long enough for BMSR.2 to latch
 * low and sets ISR.11 when it completes; TI: 7.4.3.6 says the partner "goes
 * into link fail mode", 8.17 lists AUTONEG_COMP_INT, neither names the
 * register sequence; check: on the EVM set BMCR bit 9, read BMSR twice and
 * ISR after the link is back.
 */
static void test_restart_autoneg(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int v;

    CKT(wait_link(qts, p, true));
    rd(qts, p, ISR);
    rd(qts, p, BMSR);
    wr(qts, p, BMCR, rd(qts, p, BMCR) | BMCR_ANEG_RST);
    CKT(wait_reg(qts, p, BMCR, BMCR_ANEG_RST, 0));
    CKT(wait_reg(qts, p, PHYSTS, PHYSTS_LINK | PHYSTS_RESOLVED,
                           PHYSTS_LINK | PHYSTS_RESOLVED));
    v = rd(qts, p, ISR);
    CKH(v & ISR_ANEG_DONE, ISR_ANEG_DONE);
    /* the link was broken on the way: BMSR.2 latched low once */
    CKH(rd(qts, p, BMSR) & BMSR_LINK, 0);
    CKH(rd(qts, p, BMSR) & (BMSR_LINK | BMSR_ANEG_DONE), BMSR_LINK | BMSR_ANEG_DONE);
    b_ck_end(qts, "SNLS484J Table 8-1 bit 9, 7.4.3.6: restart self-clears, "
             "link breaks, AN completes again");
}

/*
 * B-PHY-21.  7.4.3 priority resolution with a narrowed advertisement:
 * with CFG1 bits 9:8 = 0 (no 1000BASE-T advertised) and ANAR 100BASE-TX FD
 * the link resolves to 100 Mbit/s full duplex (PHYSTS 15:14 = 01, bit 13);
 * with only 10BASE-Te half advertised to 10 half.  Speed and duplex
 * changes set ISR bits 14 and 13 (Table 8-18).
 */
static void test_autoneg_advertisement(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int v;

    CKT(wait_link(qts, p, true));
    rd(qts, p, ISR);
    wr(qts, p, CFG1, 0x0000);
    wr(qts, p, ANAR, 0x0101);                       /* 100 FD only */
    wr(qts, p, BMCR, BMCR_ANEG_EN | BMCR_ANEG_RST);
    CKT(wait_reg(qts, p, BMCR, BMCR_ANEG_RST, 0));
    CKT(wait_reg(qts, p, PHYSTS, PHYSTS_LINK | PHYSTS_RESOLVED,
                           PHYSTS_LINK | PHYSTS_RESOLVED));
    v = rd(qts, p, PHYSTS);
    CKH(v & (PHYSTS_SPEED | PHYSTS_DUPLEX), PHYSTS_100 | PHYSTS_DUPLEX);
    v = rd(qts, p, ISR);
    CKH(v & ISR_SPEED, ISR_SPEED);
    wr(qts, p, ANAR, 0x0021);                       /* 10 half only */
    wr(qts, p, BMCR, BMCR_ANEG_EN | BMCR_ANEG_RST);
    CKT(wait_reg(qts, p, BMCR, BMCR_ANEG_RST, 0));
    CKT(wait_reg(qts, p, PHYSTS, PHYSTS_LINK | PHYSTS_RESOLVED,
                           PHYSTS_LINK | PHYSTS_RESOLVED));
    v = rd(qts, p, PHYSTS);
    CKH(v & (PHYSTS_SPEED | PHYSTS_DUPLEX), 0);
    v = rd(qts, p, ISR);
    CKH(v & (ISR_SPEED | ISR_DUPLEX), ISR_SPEED | ISR_DUPLEX);
    b_ck_end(qts, "SNLS484J 7.4.3.1: priority resolution follows the "
             "advertisement; ISR speed/duplex change");
}

/*
 * B-PHY-22.  Table 8-1 bits 12, 13/6, 8: "Auto-Negotiation Disabled - bits
 * 8 and 13 determine the port speed and duplex mode" (speed 6,13: 10 =
 * 1000, 01 = 100, 00 = 10); PHYSTS 15:14/13 show the manual configuration,
 * bit 11 "Auto-Negotiation has completed or is disabled" = 1.
 */
static void test_forced_speed(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    static const struct { uint16_t bmcr, sts; } t[] = {
        { BMCR_SPEED_LSB | BMCR_DUPLEX, PHYSTS_100 | PHYSTS_DUPLEX },
        { BMCR_SPEED_LSB,               PHYSTS_100 },
        { BMCR_DUPLEX,                  PHYSTS_DUPLEX },
        { 0,                            0 },
    };

    CKT(wait_link(qts, p, true));
    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        int v;

        wr(qts, p, BMCR, t[i].bmcr);
        CKT(wait_reg(qts, p, PHYSTS,
                               PHYSTS_SPEED | PHYSTS_DUPLEX | PHYSTS_RESOLVED,
                               t[i].sts | PHYSTS_RESOLVED));
        v = rd(qts, p, BMCR);
        CKH(v & (BMCR_ANEG_EN | BMCR_SPEED_LSB | BMCR_SPEED_MSB |
                             BMCR_DUPLEX), t[i].bmcr);
        /* Restart Auto-Negotiation is ignored while bit 12 = 0 */
        wr(qts, p, BMCR, t[i].bmcr | BMCR_ANEG_RST);
        CKH(rd(qts, p, BMCR) & BMCR_ANEG_RST, 0);
        CKH(rd(qts, p, PHYSTS) & (PHYSTS_SPEED | PHYSTS_DUPLEX), t[i].sts);
    }
    /* 7.4.3.7: back to auto-negotiation by software */
    wr(qts, p, BMCR, BMCR_ANEG_EN | BMCR_ANEG_RST);
    CKT(wait_reg(qts, p, PHYSTS,
                           PHYSTS_SPEED | PHYSTS_DUPLEX | PHYSTS_LINK,
                           PHYSTS_1000 | PHYSTS_DUPLEX | PHYSTS_LINK));
    b_ck_end(qts, "SNLS484J Table 8-1 bits 12, 13/6, 8: forced speed and "
             "duplex; PHYSTS shows them");
}

/*
 * B-PHY-23.  7.5.6.1 IEEE Power Down: BMCR bit 11: "The PHY is powered
 * down but access to the PHY through MDIO-MDC pins is retained"; left "by
 * clearing the bit 11".  STS2 bit 6 CORE_PWR_MODE: "1 = Core is in normal
 * power mode, 0 = Core is power-down mode" (Table 8-22).
 * HW-VERIFY(board): STS2 bit 6 reads 1 in normal operation; TI: Table 8-22
 * describes 1 = normal power mode but prints the default as 0; check: read
 * register 0x17 on the EVM with the link up.
 */
static void test_power_down(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int bmcr;

    CKT(wait_link(qts, p, true));
    CKH(rd(qts, p, STS2) & 0x0040, 0x0040);
    bmcr = rd(qts, p, BMCR);
    wr(qts, p, BMCR, bmcr | BMCR_PWRDOWN);
    CKH(rd(qts, p, BMCR) & BMCR_PWRDOWN, BMCR_PWRDOWN);
    CKT(wait_link(qts, p, false));
    CKH(rd(qts, p, STS2) & 0x0040, 0);
    /* registers still readable and writable */
    CKH(rd(qts, p, PHYIDR1), 0x2000);
    wr(qts, p, MICR, 0x0400);
    CKH(rd(qts, p, MICR), 0x0400);
    rd(qts, p, BMSR);
    CKH(rd(qts, p, BMSR) & BMSR_LINK, 0);
    wr(qts, p, BMCR, bmcr & ~BMCR_PWRDOWN);
    CKT(wait_link(qts, p, true));
    CKH(rd(qts, p, STS2) & 0x0040, 0x0040);
    b_ck_end(qts, "SNLS484J 7.5.6.1: BMCR.11 powers the PHY down, registers "
             "stay accessible; STS2.6");
}

/*
 * B-PHY-24.  7.5.6.1: "Take the PHY out of this mode by a power cycle,
 * software reset, or by clearing the bit 11": CTRL.SW_RESET ends power
 * down.
 */
static void test_power_down_left_by_reset(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    CKT(wait_link(qts, p, true));
    wr(qts, p, BMCR, rd(qts, p, BMCR) | BMCR_PWRDOWN);
    CKT(wait_link(qts, p, false));
    wr(qts, p, CTRL, 0x8000);
    CKT(wait_reg(qts, p, CTRL, 0xc000, 0));
    CKH(rd(qts, p, BMCR) & BMCR_PWRDOWN, 0);
    CKT(wait_link(qts, p, true));
    b_ck_end(qts, "SNLS484J 7.5.6.1: a software reset ends power down");
}

/*
 * B-PHY-25.  Table 8-20 RECR: "RO, WSC ... The counter is cleared by dummy
 * write to this register": a write stores nothing.
 */
static void test_recr(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    CKH(rd(qts, p, RECR), 0);
    wr(qts, p, RECR, 0x1234);
    CKH(rd(qts, p, RECR), 0);
    b_ck_end(qts, "SNLS484J Table 8-20: RECR read-only, a write only clears "
             "the counter");
}

/*
 * B-PHY-26.  Table 8-26 CFG3 bits 7 (INT_OE) and 6 (FORCE_INTERRUPT) are
 * RW; Table 8-19 CFG2 bit 13 INTERRUPT_POLARITY RW, default 1 (active
 * low); dp83867_config_init() sets INT_OE when an interrupt is used.
 */
static void test_int_config_bits(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    wr(qts, p, CFG3, rd(qts, p, CFG3) | 0x0080);
    CKH(rd(qts, p, CFG3) & 0x00c0, 0x0080);
    wr(qts, p, CFG3, rd(qts, p, CFG3) | 0x0040);
    CKH(rd(qts, p, CFG3) & 0x00c0, 0x00c0);
    wr(qts, p, CFG3, rd(qts, p, CFG3) & ~0x00c0);
    CKH(rd(qts, p, CFG3) & 0x00c0, 0);
    CKH(rd(qts, p, CFG2) & 0x2000, 0x2000);
    wr(qts, p, CFG2, rd(qts, p, CFG2) & ~0x2000);
    CKH(rd(qts, p, CFG2) & 0x2000, 0);
    b_ck_end(qts, "SNLS484J Tables 8-19, 8-26: INTERRUPT_POLARITY, INT_OE, "
             "FORCE_INTERRUPT are RW");
}

/*
 * B-PHY-27.  The configuration TI's Linux driver writes for the EVM's dts
 * (rgmii-rxid, ti,rx-internal-delay 2.00 ns = 0x7, ti,fifo-depth 4 bytes =
 * 0x1, ti,min-output-impedance): dp83867_config_init() and the values read
 * back as written.
 */
static void test_linux_config_init(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int v;

    /* dp83867_phy_reset(): SW_RESET, PHYCR, SW_RESTART */
    wr(qts, p, CTRL, 0x8000);
    CKT(wait_reg(qts, p, CTRL, 0xc000, 0));
    wr(qts, p, CTRL, 0x4000);
    CKT(wait_reg(qts, p, CTRL, 0xc000, 0));
    /* downshift: CFG2 bits 9:8 set, attempts 11:10 = 4 */
    v = rd(qts, p, CFG2);
    wr(qts, p, CFG2, (v & ~0x0c00) | 0x0300 | (2 << 10));
    CKH(rd(qts, p, CFG2) & 0x0f00, 0x0b00);
    /* PHYCR TX FIFO depth = 1 (4 bytes) */
    v = rd(qts, p, PHYCR);
    wr(qts, p, PHYCR, (v & ~0xc000) | (1 << 14));
    CKH(rd(qts, p, PHYCR) & 0xc000, 0x4000);
    /* rgmii-rxid: RX clock delay on, TX clock delay off */
    v = xrd(qts, p, RGMIICTL);
    xwr(qts, p, RGMIICTL, (v & ~0x3) | 0x1);
    CKH(xrd(qts, p, RGMIICTL) & 0x3, 0x1);
    /* RGMIIDCTL: rx delay 0x7 (2.00 ns) */
    v = xrd(qts, p, RGMIIDCTL);
    xwr(qts, p, RGMIIDCTL, (v & ~0x0f) | 0x7);
    CKH(xrd(qts, p, RGMIIDCTL) & 0x0f, 0x7);
    /* IO_MUX_CFG: impedance field = MIN (0x1f) */
    v = xrd(qts, p, IO_MUX_CFG);
    xwr(qts, p, IO_MUX_CFG, (v & ~0x1f) | 0x1f);
    CKH(xrd(qts, p, IO_MUX_CFG) & 0x001f, 0x001f);
    /* CFG3: INT_OE */
    wr(qts, p, CFG3, rd(qts, p, CFG3) | 0x0080);
    CKH(rd(qts, p, CFG3) & 0x0080, 0x0080);
    /* config_intr: MICR as the driver enables it */
    wr(qts, p, MICR, 0xdc1b);
    CKH(rd(qts, p, MICR), 0xdc1b);
    /* genphy: advertise all, restart AN, read status */
    wr(qts, p, ANAR, 0x0de1);
    wr(qts, p, CFG1, 0x0300);
    wr(qts, p, BMCR, BMCR_ANEG_EN | BMCR_ANEG_RST);
    CKT(wait_reg(qts, p, PHYSTS,
                           PHYSTS_SPEED | PHYSTS_DUPLEX | PHYSTS_LINK,
                           PHYSTS_1000 | PHYSTS_DUPLEX | PHYSTS_LINK));
    b_ck_end(qts, "dp83867_config_init() for the EVM's dts: every value reads "
             "back as written");
}

/*
 * B-PHY-28.  7.5.5 / power-up: a system reset is a power cycle of the
 * board: every register back at its default.
 */
static void test_system_reset(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();
    int anar0 = rd(qts, p, ANAR), dctl0 = xrd(qts, p, RGMIIDCTL);
    int ctl0 = xrd(qts, p, RGMIICTL);

    scribble(qts, p);
    qtest_system_reset(qts);
    bmdio_init(qts, p->mdio);
    CKH(rd(qts, p, ANAR), anar0);
    CKH(rd(qts, p, MICR), 0);
    CKH(rd(qts, p, PHYCR), 0x5048);
    CKH(xrd(qts, p, RGMIIDCTL), dctl0);
    CKH(xrd(qts, p, RGMIICTL), ctl0);
    b_ck_end(qts, "SNLS484J 7.5.5: power-up puts every register at its "
             "default");
}

/*
 * B-PHY-29.  The two PHYs are separate devices: a write to one bus's PHY
 * does not show on the other, and each follows its own cable.
 */
static void test_two_phys_independent(void)
{
    QTestState *qts = start();

    wr(qts, &phy_mcu, MICR, 0x0400);
    CKH(rd(qts, &phy_main, MICR), 0);
    xwr(qts, &phy_main, RGMIIDCTL, 0x0035);
    CKT(xrd(qts, &phy_mcu, RGMIIDCTL) != 0x0035);
    CKT(wait_link(qts, &phy_mcu, true));
    CKT(wait_link(qts, &phy_main, true));
    set_link(qts, &phy_mcu, false);
    CKT(wait_link(qts, &phy_mcu, false));
    CKH(rd(qts, &phy_main, PHYSTS) & PHYSTS_LINK, PHYSTS_LINK);
    b_ck_end(qts, "TI's dts: two separate PHYs on two MDIO buses");
}

/*
 * B-PHY-30.  Table 8-15 PHYCR bit 10 FORCE_LINK_GOOD: "Force link good
 * according to the selected speed": with the cable out and the speed
 * forced, the PHY reports link.
 */
static void test_force_link_good(gconstpointer data)
{
    const Phy *p = data;
    QTestState *qts = start();

    CKT(wait_link(qts, p, true));
    set_link(qts, p, false);
    CKT(wait_link(qts, p, false));
    wr(qts, p, BMCR, BMCR_SPEED_LSB | BMCR_DUPLEX);
    wr(qts, p, PHYCR, rd(qts, p, PHYCR) | 0x0400);
    if (!wait_link(qts, p, true)) {
        MODEL_DISAGREES("model: SNLS484J Table 8-15 PHYCR.FORCE_LINK_GOOD "
                        "forces link good at the selected speed; with the "
                        "cable out PHYSTS reads 0x%04x (link bit 10 = 0)",
                        rd(qts, p, PHYSTS));
        b_ck_end(qts, "SNLS484J Table 8-15 PHYCR.FORCE_LINK_GOOD forces link "
                 "at the selected speed");
        return;
    }
    CKH(rd(qts, p, PHYSTS) & (PHYSTS_SPEED | PHYSTS_DUPLEX), PHYSTS_100 | PHYSTS_DUPLEX);
    wr(qts, p, PHYCR, rd(qts, p, PHYCR) & ~0x0400);
    CKT(wait_link(qts, p, false));
    b_ck_end(qts, "SNLS484J Table 8-15 PHYCR.FORCE_LINK_GOOD forces link at "
             "the selected speed");
}

#define ADD2(name, fn) do {                                               \
        qtest_add_data_func("/board-indep/phy/mcu/" name, &phy_mcu, fn);   \
        qtest_add_data_func("/board-indep/phy/cpsw1/" name, &phy_main, fn);\
    } while (0)

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    ADD2("id", test_id);
    ADD2("only-address-0", test_only_address_0);
    ADD2("reset-values", test_reset_values);
    ADD2("ext-reset-values", test_ext_reset_values);
    ADD2("vendor-reset-values", test_vendor_reset_values);
    ADD2("access", test_access);
    ADD2("bmcr-bits", test_bmcr_bits);
    ADD2("ext-address-data", test_ext_address_data);
    ADD2("ext-post-increment", test_ext_post_increment);
    ADD2("ext-post-increment-write-only", test_ext_post_increment_write_only);
    ADD2("ext-wrong-devad", test_ext_wrong_devad);
    ADD2("ext-reaches-standard", test_ext_reaches_standard);
    ADD2("ext-access", test_ext_access);
    ADD2("bmcr-reset", test_bmcr_reset);
    ADD2("ctrl-sw-reset", test_ctrl_sw_reset);
    ADD2("ctrl-sw-restart", test_ctrl_sw_restart);
    ADD2("link-up-status", test_link_up_status);
    ADD2("bmsr-link-latches-low", test_bmsr_link_latches_low);
    ADD2("link-down-status", test_link_down_status);
    ADD2("isr-latch-clear-on-read", test_isr_latch_clear_on_read);
    ADD2("restart-autoneg", test_restart_autoneg);
    ADD2("autoneg-advertisement", test_autoneg_advertisement);
    ADD2("forced-speed", test_forced_speed);
    ADD2("power-down", test_power_down);
    ADD2("power-down-left-by-reset", test_power_down_left_by_reset);
    ADD2("recr", test_recr);
    ADD2("int-config-bits", test_int_config_bits);
    ADD2("linux-config-init", test_linux_config_init);
    ADD2("system-reset", test_system_reset);
    qtest_add_func("/board-indep/phy/two-phys-independent",
                   test_two_phys_independent);
    ADD2("force-link-good", test_force_link_good);
    return g_test_run();
}
