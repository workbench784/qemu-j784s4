/*
 * TI DP83867 gigabit Ethernet PHY, as seen through MDIO (clause 22 and
 * its indirect MMD access)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project; the pattern (register file behind read/write
 * functions the MAC model calls, link from the NIC) is QEMU's
 * hw/net/lan9118_phy.c, no code taken. Register numbers, bits, access
 * types and reset values: TI's DP83867IR/CR data sheet SNLS484J (June
 * 2026), sections 7.4 and 7.5 (functions) and chapter 8 (register
 * tables 8-1 .. 8-151); QEMU's include/hw/net/mii.h for the IEEE 802.3
 * clause 22 names; TI's ti-linux-kernel 11.02.18 drivers/net/phy/dp83867.c
 * (read as a reference) for what TI's kernel does with them.
 *
 * Reset values: the DEFAULT column of each chapter 8 table, with the
 * straps at their mode-1 defaults (Table 7-6) but autonegotiation on, PHY
 * address 0, RGZ package where the default depends on it: BMCR 0x1140,
 * BMSR 0x7949, PHYIDR 0x2000a231, ANAR 0x01e1, ANER 0x0064, ANNPTR
 * 0x2001, CFG1 0x0300, 1KSCR 0x3000, PHYCR 0x5048, CFG2 0x2947, LEDCR1-3
 * 0x6150/0x4444/0x0002, CFG3 0x0002, and the extended (MMD 0x1f)
 * registers of the table dp83867_ext[] below (CFG4 0x1090, RGMIICTL
 * 0x00d3, STRAP_STS2 0x0100, LOOPCR 0xe721, IO_MUX_CFG 0x0c10, the DSP,
 * BIST, receive-filter and TDR registers). Which package the EVM carries
 * (RGZ or PAP: PAP takes CFG2 bit 9 and PHYCR 6:5 from straps) is not in
 * TI's documents we hold. Measured: nothing on a board.
 *
 * Modelled
 * --------
 * - Access types: each register stores its RW bits only; RO, reserved
 *   and self-clearing bits read their fixed values (chapter 8).
 * - Link: the cable follows the NIC (ti_dp83867_set_link(), called by the
 *   MAC model). Auto-negotiation (7.4.3) completes at once against a
 *   partner offering everything (10/100/1000, both duplexes, pause); the
 *   result is the best mode of the advertisement (ANAR, CFG1) as it was
 *   when the negotiation ran: a write to ANAR or CFG1 takes effect at the
 *   next negotiation (8.5). Negotiation runs when the link comes up, on
 *   BMCR restart (bit 9, ignored with bit 12 clear), when BMCR bit 12 is
 *   set (7.4.3.7), and after resets and CTRL SW_RESTART. A restart breaks
 *   the link first (7.4.3.6): BMSR link status latches low and ISR sees
 *   the link change and the completion. With bit 12 clear, BMCR's speed
 *   and duplex bits; a change of them re-establishes the link. No common
 *   mode: no link, ISR AUTONEG_ERR.
 * - BMSR, ANLPAR, ANER (LP_AN_ABLE, PAGE_RX latched and clear on read),
 *   STS1, PHYSTS (speed, duplex, page received, resolved, link, sleep).
 * - ISR (8.17): link status change, auto-negotiation complete and error,
 *   speed and duplex change, sleep mode change latch whatever MICR
 *   enables and clear on read; the INT pin MICR would drive is not
 *   modelled (TI's dtb wires none: phylib polls).
 * - Resets (7.5.5): BMCR bit 15 resets the IEEE registers 0x00-0x0f
 *   only; CTRL SW_RESET every register; CTRL SW_RESTART none (the link is
 *   re-established); all self-clear at once.
 * - Power (7.5.6): BMCR power down, PHYCR POWER_SAVE_MODE (IEEE and
 *   passive sleep: down; active sleep: down while no cable) and
 *   STANDBY_MODE take the link down, registers stay accessible; STS2
 *   CORE_PWR_MODE and PHYSTS SLEEP_MODE show it. BMCR isolate takes the
 *   link down too.
 * - PHYCR FORCE_LINK_GOOD and 100CR FORCE_100_OK: link good at the
 *   selected speed without a cable.
 * - Loopback (7.4.4): BMCR bit 14 (MII), BISCR PCS, digital and analog
 *   loops are near-end loops, reported by ti_dp83867_near_end_loopback()
 *   for a MAC model that loops frames (none calls it yet).
 * - BIST (7.4.5, 8.20, 8.21, 8.39-8.42): with the PRBS packet generator
 *   on and a near-end loop the checker locks (STS2 PRBS_LOCK, PKT_GEN_BUSY)
 *   and counts the bytes of the packets at the line rate in virtual time,
 *   without errors; leaving the loop latches PRBS_LOCK_LOST. BICSR2 bit 0
 *   locks the counts into BICSR1/2, bit 1 locks and clears them.
 * - Indirect MMD access (7.4.2.1): REGCR/ADDAR address and data functions
 *   with both post-increment modes; DEVAD 0x1f only (other DEVADs are
 *   ignored, the EEE words 3.20, 7.60, 7.61 read 0); addresses 0x00-0x1f
 *   reach the clause 22 registers except REGCR and ADDAR.
 * - TDR (CFG3 bit 0) completes at once with no reflections.
 * - Not modelled: interrupt pin, WoL, cable faults, receive errors (RECR
 *   reads 0, a write clears it), MDI-X, speed optimisation, test modes.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/net/mii.h"
#include "hw/net/ti-dp83867.h"
#include "migration/vmstate.h"
#include "trace.h"

#define DP83867_PHYID1          0x2000
#define DP83867_PHYID2          0xa231

#define DP83867_PHYCR           0x10
#define DP83867_PHYSTS          0x11
#define DP83867_MICR            0x12
#define DP83867_ISR             0x13
#define DP83867_CFG2            0x14
#define DP83867_RECR            0x15
#define DP83867_BISCR           0x16
#define DP83867_STS2            0x17
#define DP83867_LEDCR1          0x18
#define DP83867_LEDCR2          0x19
#define DP83867_LEDCR3          0x1a
#define DP83867_CFG3            0x1e
#define DP83867_CTRL            0x1f

/* Reset values and writable bits of the clause 22 registers (chapter 8) */
#define DP83867_BMCR_RESET      (MII_BMCR_AUTOEN | MII_BMCR_FD | \
                                 MII_BMCR_SPEED1000)
#define DP83867_BMCR_WMASK      0x7dc0  /* 14:10, 8:6; 15, 9 SC; 5:0 RO */
#define DP83867_BMSR_RESET      0x7949
#define DP83867_ANAR_RESET      0x01e1
#define DP83867_ANAR_WMASK      0xbdff  /* 14 and 9 RO 0 (Table 8-5) */
#define DP83867_ANER_RESET      0x0064  /* 6, 5, 2 (Table 8-7) */
#define DP83867_ANNPTR_RESET    0x2001  /* MP, null message (Table 8-8) */
#define DP83867_ANNPTR_WMASK    0xb7ff  /* 14 ACK, 11 TOG_TX RO */
#define DP83867_ANNPRR_VALUE    0x2001
#define DP83867_CFG1_RESET      (MII_CTRL1000_FULL | MII_CTRL1000_HALF)
#define DP83867_CFG1_WMASK      0xff80  /* 6:0 RO (Table 8-10) */
#define DP83867_1KSCR_VALUE     (MII_EXTSTAT_1000T_FD | MII_EXTSTAT_1000T_HD)
#define DP83867_PHYCR_RESET     0x5048
#define DP83867_PHYCR_WMASK     0xc7f7  /* 13:11 RO 010, 3 RO 1 */
/* HW-VERIFY(phy): PHYCR bits 13:11 are read-only 010 (a write of bit 11 is dropped); TI: Table 8-15 13:11 RESERVED RO 010, while Linux dp83867.c sets bit 11 (DP83867_PHYCR_RESERVED_MASK, "must be set") in SGMII mode; check: on the EVM write PHYCR 0x10 = 0x5848 and 0x4048 and read it back. */
#define DP83867_MICR_WMASK      0xfd7f  /* 9, 7 RO */
/* HW-VERIFY(board): the EVM's DP83867 PHYs are taken as the RGZ package with every strap at its mode-1 default but autonegotiation on: PHY address 0, PHYCR 5048h, CFG2 2947h, STRAP_STS1 0, STRAP_STS2 0100h (no RGMII clock skew straps); TI: data sheet SNLS484J section 8 and Table 7-6 give the values per strap mode and package, and no TI document held says which package and strap resistors the J784S4 EVM carries; check: U-Boot on the EVM right after reset (the driver rewrites some): with the PHY name from mdio list, mdio read <phy> 0x10 (PHYCR) and 0x14 (CFG2), and for the straps mdio write <phy> 0xd 0x1f, mdio write <phy> 0xe 0x6e, mdio write <phy> 0xd 0x401f, mdio read <phy> 0xe (STRAP_STS1), the same with 0x6f (STRAP_STS2): values equal to the model's mean the assumption holds; STRAP_STS1 also shows the strapped PHY address */
#define DP83867_CFG2_RESET      0x2947
#define DP83867_CFG2_WMASK      0x2f40  /* 13, 11:10, 9, 8, 6; rest RO */
#define DP83867_BISCR_WMASK     0xf0ff  /* 11:8 RO */
#define DP83867_LEDCR1_RESET    0x6150
#define DP83867_LEDCR2_RESET    0x4444
#define DP83867_LEDCR2_WMASK    0x7777  /* 15, 11, 7, 3 RO */
#define DP83867_LEDCR3_RESET    0x0002
#define DP83867_LEDCR3_WMASK    0x0007
#define DP83867_CFG3_RESET      0x0002
#define DP83867_CFG3_WMASK      0xfbc1  /* 10, 5:3 RO; 2 TDR_FAIL, 1 DONE */
#define DP83867_CFG3_TDR_DONE   (1 << 1)

#define DP83867_PHYCR_FORCE_LINK_GOOD   (1 << 10)
#define DP83867_PHYCR_PSM_SHIFT         8
#define DP83867_PHYCR_PSM_MASK          (3 << 8)
#define DP83867_PHYCR_STANDBY           (1 << 2)
#define DP83867_PSM_IEEE                1
#define DP83867_PSM_ACTIVE_SLEEP        2
#define DP83867_PSM_PASSIVE_SLEEP       3

#define DP83867_CTRL_SW_RESET   (1 << 15)
#define DP83867_CTRL_SW_RESTART (1 << 14)

#define DP83867_PHYSTS_1000     (1 << 15)
#define DP83867_PHYSTS_100      (1 << 14)
#define DP83867_PHYSTS_DUPLEX   (1 << 13)
#define DP83867_PHYSTS_PAGE     (1 << 12)
#define DP83867_PHYSTS_RESOLVED (1 << 11)
#define DP83867_PHYSTS_LINK     (1 << 10)
#define DP83867_PHYSTS_SLEEP    (1 << 6)
#define DP83867_PHYSTS_POLARITY (1 << 1)

#define DP83867_ANER_PAGE_RX    (1 << 1)
#define DP83867_ANER_LP_AN_ABLE (1 << 0)

#define DP83867_ISR_AN_ERR      (1 << 15)
#define DP83867_ISR_SPEED       (1 << 14)
#define DP83867_ISR_DUPLEX      (1 << 13)
#define DP83867_ISR_AN_COMP     (1 << 11)
#define DP83867_ISR_LINK        (1 << 10)
#define DP83867_ISR_SLEEP       (1 << 4)

#define DP83867_BISCR_COUNT_MODE    (1 << 15)
#define DP83867_BISCR_GEN_PRBS      (1 << 14)
#define DP83867_BISCR_64B           (1 << 13)
#define DP83867_BISCR_GEN_EN        (1 << 12)
#define DP83867_BISCR_LOOP_DIGITAL  (1 << 2)
#define DP83867_BISCR_LOOP_ANALOG   (1 << 3)
#define DP83867_BISCR_PCS_LOOP      0x0003

#define DP83867_STS2_PRBS_LOCK      (1 << 11)
#define DP83867_STS2_PRBS_LOST      (1 << 10)
#define DP83867_STS2_PKT_GEN_BUSY   (1 << 9)
#define DP83867_STS2_CORE_PWR       (1 << 6)

/* s->latch */
#define LATCH_ANER_PAGE         (1 << 0)
#define LATCH_PHYSTS_PAGE       (1 << 1)
#define LATCH_PRBS_LOST         (1 << 2)

/*
 * s->status: the state the ISR events are taken from. Bits 2-5 keep the
 * speed and duplex of the last link while the link is down.
 */
#define ST_LINK                 (1 << 0)
#define ST_AN                   (1 << 1)
#define ST_SPEED_SHIFT          2       /* 3:2 DP83867Speed */
#define ST_SPEED                (3 << 2)
#define ST_FULL                 (1 << 4)
#define ST_VALID                (1 << 5)    /* a link was up since reset */
#define ST_SLEEP                (1 << 6)
#define ST_AN_ERR               (1 << 7)

/* Extended registers (MMD 0x1f) the model gives a meaning to */
#define DP83867_DEVAD           0x1f
#define MMD_REGCR_FUNC_SHIFT    14
#define MMD_REGCR_DEVAD_MASK    0x1f
#define DP83867_X_100CR         0x043
#define DP83867_X_100CR_FORCE_100_OK (1 << 6)
#define DP83867_X_BICSR1        0x071
#define DP83867_X_BICSR2        0x072
#define DP83867_X_BICSR3        0x07b
#define DP83867_X_BICSR4        0x07c
#define DP83867_BICSR2_PKT_OVF  (1 << 10)
#define DP83867_BICSR2_BYTE_OVF (1 << 9)

/* Link partner: everything (an ideal switch port). */
#define DP83867_LPA             (MII_ANLPAR_ACK | MII_ANLPAR_PAUSEASY | \
                                 MII_ANLPAR_PAUSE | MII_ANLPAR_TXFD | \
                                 MII_ANLPAR_TX | MII_ANLPAR_10FD | \
                                 MII_ANLPAR_10 | MII_ANLPAR_CSMACD)

typedef enum {
    SPEED_10, SPEED_100, SPEED_1000,
} DP83867Speed;

/*
 * The extended registers of chapter 8 (8.27-8.146): reset value (the
 * DEFAULT column, straps at their defaults) and the RW bits. An address
 * not listed keeps what is written and resets to 0.
 * HW-VERIFY(phy): an MMD 0x1f address below 0x200 that chapter 8 does not list (e.g. SGMIICTL 0xd3, which Linux dp83867.c writes) stores all 16 bits and resets to 0; TI: SNLS484J chapter 8 silent on unlisted addresses; check: on the EVM write 0xffff to MMD 0x1f address 0x00d3 through REGCR/ADDAR (mdio write <phy> 0xd 0x1f; 0xe 0xd3; 0xd 0x401f; 0xe 0xffff) and read it back after a CTRL SW_RESET.
 */
typedef struct DP83867ExtReg {
    uint16_t addr;
    uint16_t reset;
    uint16_t wmask;
} DP83867ExtReg;

static const DP83867ExtReg dp83867_ext[] = {
    { 0x025, 0x0400, 0x00e0 },  /* TMCH_CTRL */
    { 0x02c, 0x141f, 0xffff },  /* RAMDIX_TMR_CFG */
    { 0x02d, 0x0000, 0xc01f },  /* FLD_CFG: 12:8 FLD_STS RO */
    { 0x02e, 0x0221, 0x0777 },  /* FLD_THR_CFG */
    /* HW-VERIFY(phy): CFG4 bits 6:5 are read-only (Table 8-32: 6:1 RESERVED RO 001000), though Linux dp83867.c writes them as the SGMII autonegotiation timer and clears bit 7 for the RX_CTRL strap quirk; TI: Table 8-32 RO, the driver treats them as RW; check: on the EVM write CFG4 (MMD 0x1f 0x0031) with 0x1000 | 0x0060 and read it back. */
    { 0x031, 0x1090, 0x0181 },  /* CFG4: 8, 7, 0 RW; 0 strap (0) */
    { 0x032, 0x00d3, 0x00fb },  /* RGMIICTL (RGZ) */
    { 0x033, 0x0000, 0x0010 },  /* RGMIICTL2 */
    { 0x043, 0x07a0, 0x0fff },  /* 100CR */
    { 0x053, 0x2055, 0x000f },  /* VTM_CFG */
    { 0x055, 0x0000, 0x0000 },  /* SKEW_FIFO */
    { 0x06e, 0x0000, 0x0000 },  /* STRAP_STS1 */
    { 0x06f, 0x0100, 0x0000 },  /* STRAP_STS2: INT_TST_MODE normal */
    { 0x071, 0x0000, 0x0000 },  /* BICSR1 (s->bicsr1) */
    { 0x072, 0x0000, 0x0000 },  /* BICSR2 (s->bicsr2) */
    { 0x07b, 0x05dc, 0xffff },  /* BICSR3: PRBS packet length 1500 */
    { 0x07c, 0x007d, 0x00ff },  /* BICSR4: IPG length */
    { 0x086, 0x0000, 0x00ff },  /* RGMIIDCTL: straps (0) */
    { 0x08a, 0x0000, 0xffff },  /* CRE */
    /* HW-VERIFY(phy): ALTFGAB/ALTFGCD (0xa0/0xa1) reset to 0 in their trim fields; TI: Tables 8-46/8-47 give the default as "trim" (per device); check: read MMD 0x1f 0x00a0 and 0x00a1 on the EVM after reset. */
    { 0x0a0, 0x0000, 0x0f0f },  /* ALTFGAB */
    { 0x0a1, 0x0000, 0x0f0f },  /* ALTFGCD */
    { 0x0a2, 0x0810, 0x3f3f },  /* ALFTAB */
    { 0x0a3, 0x1010, 0x3f3f },  /* ALFTCD */
    { 0x0b3, 0x0088, 0xffff },  /* CRLPF */
    { 0x0c0, 0x0000, 0xffff },  /* ECRE */
    { 0x0c6, 0x0000, 0x0010 },  /* PLLCTL */
    { 0x0dd, 0x0200, 0xffff },  /* ANA_LD_DATA_CTRL */
    { 0x0e4, 0x0000, 0xffff },  /* DSP_CFG3 */
    { 0x0e9, 0x9f22, 0xffff },  /* SYNC_FIFO_CTRL */
    { 0x0ef, 0x0000, 0xffff },  /* DSP_HYBRID_CFG2 */
    { 0x0fe, 0xe721, 0xffff },  /* LOOPCR */
    { 0x100, 0x051c, 0xffff },  /* DSP_CONFIG */
    { 0x102, 0x6333, 0xffff },  /* DSP_SEL0 */
    { 0x103, 0x4454, 0xffff },  /* DSP_SEL1 */
    { 0x104, 0x2447, 0xffff },  /* DSP_SEL2 */
    { 0x115, 0x3033, 0xffff },  /* DSP_FLR_SEL0 */
    { 0x118, 0x0371, 0xffff },  /* DSP_FLR_SEL3 */
    { 0x11d, 0x6b6a, 0xffff },  /* DSP_FLR_TLOOP1 */
    { 0x11e, 0x2ff8, 0xffff },  /* DSP_FLR_TLOOP2 */
    { 0x12c, 0x0c2d, 0x03ff },  /* DSP_FFE_CFG */
    { 0x134, 0x0004, 0x07b7 },  /* RXFCFG: 11 WOL_OUT_CLEAR SC */
    { 0x135, 0x0000, 0x0000 },  /* RXFSTS */
    /* 0x136-0x15f RXFPMD1-3, RXFSOP1-3, RXFPAT1-32, RXFPBM1-4: RW, 0 */
    { 0x161, 0x0000, 0x003f },  /* RXFPATC */
    /* HW-VERIFY(phy): IO_MUX_CFG resets to 0x0c10, its IO_IMPEDANCE_CTRL trim (4:0) taken as 0x10; TI: Table 8-112 gives 4:0 as TRIM, 7.4.2.1.7 says "The expected default value is 0x0C10"; check: on the EVM read MMD 0x1f 0x0170 after a power cycle (before Linux sets ti,min-output-impedance). */
    { 0x170, 0x0c10, 0x1f5f },  /* IO_MUX_CFG */
    { 0x171, 0x0000, 0xffff },  /* GPIO_MUX_CTRL1 */
    /* HW-VERIFY(phy): GPIO_MUX_CTRL2 at 0x0172 has RW bits 11:0 (Table 8-114); TI: SNLS484J gives two tables for address 0x0172, 8-114 GPIO_MUX_CTRL2 (11:0 RW) and 8-115 GPIO_MUX_CTRL (7:0 RW); check: on the EVM write MMD 0x1f 0x0172 with 0x0fff and read it back. */
    { 0x172, 0x0000, 0x0fff },  /* GPIO_MUX_CTRL2 */
    { 0x180, 0x0752, 0x1fff },  /* TDR_GEN_CFG1 */
    { 0x186, 0x31d7, 0xffff },  /* TDR_THR_CFG1 */
    { 0x187, 0x0d9b, 0xffff },  /* TDR_THR_CFG2 */
    { 0x189, 0x0014, 0xffff },  /* TDR_GEN_CFG5 */
    /* 0x190-0x1a6 TDR peak locations, amplitudes, status, signs: RO 0 */
    { 0x1c2, 0x7e9e, 0xffff },  /* DSP_LDR_STEP4 */
    { 0x1c3, 0xf3c6, 0xffff },  /* DSP_FLR_STEP4 */
    { 0x1c4, 0x01c2, 0xffff },  /* DSP_FLR_STEP5 */
    { 0x1c5, 0x1c70, 0xffff },  /* DSP_FLR_STEP67 */
    /* HW-VERIFY(phy): PROG_GAIN bits 15:4 (RESERVED, default 1111 0101) are read-only; TI: Table 8-147 gives no access type for them, bits 3:0 RW; check: on the EVM write MMD 0x1f 0x01d5 with 0x0000 and read it back (0x0f50 expected). */
    { 0x1d5, 0x0f50, 0x000f },  /* PROG_GAIN */
};

static const DP83867ExtReg *ti_dp83867_ext_find(unsigned addr)
{
    static const DP83867ExtReg ro0 = { 0, 0, 0 };

    for (size_t i = 0; i < ARRAY_SIZE(dp83867_ext); i++) {
        if (dp83867_ext[i].addr == addr) {
            return &dp83867_ext[i];
        }
    }
    if (addr >= 0x190 && addr <= 0x1a6) {
        return &ro0;                    /* TDR results */
    }
    return NULL;
}

/* IEEE registers 0x00-0x0f (BMCR reset, 7.5.5.2) */
static void ti_dp83867_reset_ieee(TIDP83867State *s)
{
    s->bmcr = DP83867_BMCR_RESET;
    s->anar = DP83867_ANAR_RESET;
    s->annptr = DP83867_ANNPTR_RESET;
    s->ctrl1000 = DP83867_CFG1_RESET;
    s->regcr = 0;
    s->addar = 0;
    s->latch &= ~LATCH_ANER_PAGE;
}

/* Every register (power-on, CTRL SW_RESET 7.5.5.3) */
static void ti_dp83867_reset_regs(TIDP83867State *s)
{
    ti_dp83867_reset_ieee(s);
    s->phycr = DP83867_PHYCR_RESET;
    s->micr = 0;
    s->isr = 0;
    s->cfg2 = DP83867_CFG2_RESET;
    s->biscr = 0;
    s->ledcr1 = DP83867_LEDCR1_RESET;
    s->ledcr2 = DP83867_LEDCR2_RESET;
    s->ledcr3 = DP83867_LEDCR3_RESET;
    s->cfg3 = DP83867_CFG3_RESET;
    s->latch = 0;
    s->bist_run = false;
    s->bist_start_ns = 0;
    s->bist_bytes = 0;
    s->bicsr1 = 0;
    s->bicsr2 = 0;
    memset(s->mmd1f, 0, sizeof(s->mmd1f));
    for (size_t i = 0; i < ARRAY_SIZE(dp83867_ext); i++) {
        s->mmd1f[dp83867_ext[i].addr] = dp83867_ext[i].reset;
    }
    trace_ti_dp83867_reset(DEVICE(s)->canonical_path);
}

static unsigned ti_dp83867_psm(TIDP83867State *s)
{
    return (s->phycr & DP83867_PHYCR_PSM_MASK) >> DP83867_PHYCR_PSM_SHIFT;
}

/*
 * Asleep (PHYSTS bit 6): passive sleep, or active sleep with no link
 * partner (Table 8-15: active sleep powers up when a partner is seen).
 * HW-VERIFY(phy): POWER_SAVE_MODE IEEE (01) and passive sleep (11) take the link down, active sleep (10) only while no cable is in, and only passive and active sleep set PHYSTS SLEEP_MODE; TI: Table 8-15 describes the modes ("power down all digital and analog blocks", "automatic power-up when link partner is detected"), Table 8-16 bit 6 says only "device currently in sleep mode"; check: on the EVM with the cable in, write PHYCR 0x10 bits 9:8 = 01, 10, 11 in turn and read PHYSTS 0x11 (bits 10, 6) and STS2 0x17 bit 6.
 */
static bool ti_dp83867_asleep(TIDP83867State *s)
{
    unsigned psm = ti_dp83867_psm(s);

    return psm == DP83867_PSM_PASSIVE_SLEEP ||
           (psm == DP83867_PSM_ACTIVE_SLEEP && !s->link_up);
}

/* The core is powered (STS2 CORE_PWR_MODE, Table 8-22). */
static bool ti_dp83867_powered(TIDP83867State *s)
{
    return !(s->bmcr & MII_BMCR_PDOWN) &&
           ti_dp83867_psm(s) != DP83867_PSM_IEEE && !ti_dp83867_asleep(s);
}

/*
 * The line side can carry a link.
 * HW-VERIFY(phy): BMCR ISOLATE takes the link down (BMSR, PHYSTS, the MAC's MDIO LINK); TI: Table 8-1 bit 10 only "Isolates the Port from the MII with the exception of the serial management", silent on the line-side link; check: on the EVM with the link up set BMCR 0x00 bit 10 and read PHYSTS 0x11 bit 10 and the switch's port LED.
 */
static bool ti_dp83867_line_ok(TIDP83867State *s)
{
    return ti_dp83867_powered(s) && !(s->bmcr & MII_BMCR_ISOLATE) &&
           !(s->phycr & DP83867_PHYCR_STANDBY);
}

/* The best mode of the negotiated advertisement; false if none. */
static bool ti_dp83867_an_best(TIDP83867State *s, DP83867Speed *speed,
                               bool *full)
{
    if (s->an_ctrl1000 & MII_CTRL1000_FULL) {
        *speed = SPEED_1000;
        *full = true;
    } else if (s->an_ctrl1000 & MII_CTRL1000_HALF) {
        *speed = SPEED_1000;
        *full = false;
    } else if (s->an_anar & MII_ANAR_TXFD) {
        *speed = SPEED_100;
        *full = true;
    } else if (s->an_anar & MII_ANAR_TX) {
        *speed = SPEED_100;
        *full = false;
    } else if (s->an_anar & MII_ANAR_10FD) {
        *speed = SPEED_10;
        *full = true;
    } else if (s->an_anar & MII_ANAR_10) {
        *speed = SPEED_10;
        *full = false;
    } else {
        return false;
    }
    return true;
}

static DP83867Speed ti_dp83867_forced(TIDP83867State *s, bool *full)
{
    *full = s->bmcr & MII_BMCR_FD;
    if (s->bmcr & MII_BMCR_SPEED1000) {
        return SPEED_1000;
    }
    return (s->bmcr & MII_BMCR_SPEED100) ? SPEED_100 : SPEED_10;
}

/* Auto-negotiation has completed (BMSR bit 5). */
static bool ti_dp83867_an_done(TIDP83867State *s)
{
    DP83867Speed sp;
    bool full;

    return (s->bmcr & MII_BMCR_AUTOEN) && s->link_up &&
           ti_dp83867_line_ok(s) && ti_dp83867_an_best(s, &sp, &full);
}

static bool ti_dp83867_an_error(TIDP83867State *s)
{
    DP83867Speed sp;
    bool full;

    return (s->bmcr & MII_BMCR_AUTOEN) && s->link_up &&
           ti_dp83867_line_ok(s) && !ti_dp83867_an_best(s, &sp, &full);
}

/*
 * Link good forced without a partner: PHYCR FORCE_LINK_GOOD, or 100CR
 * FORCE_100_OK with 100 Mbit/s forced.
 * HW-VERIFY(phy): FORCE_LINK_GOOD gives link at BMCR's speed and duplex bits also with auto-negotiation enabled and no partner (auto-negotiation then not complete, PHYSTS resolved 0), FORCE_100_OK only with 100 Mbit/s forced; TI: Table 8-15 bit 10 "Force link good according to the selected speed", Table 8-35 bit 6 "Force 100Mbps good link", silent on auto-negotiation; check: on the EVM without a cable set PHYCR 0x10 bit 10 with BMCR 0x1140 and then 0x2100, read PHYSTS 0x11.
 */
static bool ti_dp83867_forced_good(TIDP83867State *s)
{
    bool full;

    if (s->phycr & DP83867_PHYCR_FORCE_LINK_GOOD) {
        return true;
    }
    return (s->mmd1f[DP83867_X_100CR] & DP83867_X_100CR_FORCE_100_OK) &&
           !(s->bmcr & MII_BMCR_AUTOEN) &&
           ti_dp83867_forced(s, &full) == SPEED_100;
}

static bool ti_dp83867_link(TIDP83867State *s)
{
    if (!ti_dp83867_line_ok(s)) {
        return false;
    }
    if (ti_dp83867_forced_good(s)) {
        return true;
    }
    if (!s->link_up) {
        return false;
    }
    return !(s->bmcr & MII_BMCR_AUTOEN) || ti_dp83867_an_done(s);
}

bool ti_dp83867_link_is_up(TIDP83867State *s)
{
    return ti_dp83867_link(s);
}

/* The negotiated (or forced) speed and duplex. */
static DP83867Speed ti_dp83867_resolve(TIDP83867State *s, bool *full)
{
    DP83867Speed sp;

    if (ti_dp83867_an_done(s) && ti_dp83867_an_best(s, &sp, full)) {
        return sp;
    }
    return ti_dp83867_forced(s, full);
}

bool ti_dp83867_near_end_loopback(TIDP83867State *s)
{
    return ti_dp83867_powered(s) &&
           ((s->bmcr & MII_BMCR_LOOPBACK) ||
            (s->biscr & (DP83867_BISCR_PCS_LOOP | DP83867_BISCR_LOOP_DIGITAL |
                         DP83867_BISCR_LOOP_ANALOG)));
}

/*
 * BIST (7.4.5): the PRBS checker locks to the generator's packets coming
 * back through a near-end loop; it counts their bytes at the line rate.
 * HW-VERIFY(phy): the PRBS checker counts the packet bytes at the line rate (packet length 64 with BISCR bit 13, else BICSR3, then BICSR4 IPG bytes plus 8 of preamble between packets) without errors and locks only with the generator on (BISCR 12, 14) and a near-end loop (BMCR 14, BISCR 1:0 or 3:2); TI: 7.4.5 and Tables 8-21, 8-40..8-43 describe the counters, silent on the count rate and on which loops lock; check: on the EVM with BMCR 0x0140 (1000 forced) set BISCR 0x16 = 0xd004 (digital loop), wait 1 s, write BICSR2 0x72 = 1 and read BICSR1 0x71, BICSR2 and STS2 0x17.
 */
static bool ti_dp83867_bist_lock(TIDP83867State *s)
{
    return (s->biscr & DP83867_BISCR_GEN_EN) &&
           (s->biscr & DP83867_BISCR_GEN_PRBS) &&
           ti_dp83867_near_end_loopback(s);
}

static unsigned ti_dp83867_bist_len(TIDP83867State *s)
{
    unsigned len = (s->biscr & DP83867_BISCR_64B) ? 64 :
                   s->mmd1f[DP83867_X_BICSR3];

    return len ? len : 1;
}

static uint64_t ti_dp83867_bist_total(TIDP83867State *s)
{
    static const uint64_t mbps[] = { 10, 100, 1000 };
    uint64_t len, gap, ns;
    bool full;

    if (!s->bist_run) {
        return s->bist_bytes;
    }
    ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->bist_start_ns;
    len = ti_dp83867_bist_len(s);
    gap = (s->mmd1f[DP83867_X_BICSR4] & 0xff) + 8;
    /* bytes = ns * Mbit/s / 8000, of which len / (len + gap) are packet */
    return s->bist_bytes +
           muldiv64(ns, mbps[ti_dp83867_resolve(s, &full)] * len,
                    8000 * (len + gap));
}

/* Fold the bytes counted so far, before the rate may change. */
static void ti_dp83867_bist_fold(TIDP83867State *s)
{
    if (s->bist_run) {
        s->bist_bytes = ti_dp83867_bist_total(s);
        s->bist_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
}

static void ti_dp83867_bist_update(TIDP83867State *s)
{
    bool lock = ti_dp83867_bist_lock(s);

    if (lock && !s->bist_run) {
        s->bist_run = true;
        s->bist_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    } else if (!lock && s->bist_run) {
        s->bist_bytes = ti_dp83867_bist_total(s);
        s->bist_run = false;
        if (s->biscr & DP83867_BISCR_GEN_PRBS) {
            s->latch |= LATCH_PRBS_LOST;    /* the checker is still on */
        }
    }
}

/*
 * BICSR2 bit 0 locks the counters into BICSR1/2, bit 1 locks and clears
 * them (Table 8-41 notes).
 * HW-VERIFY(phy): a lock copies the byte count (wrapping in continuous mode, else stopping at 0xffff), error count 0 and both overflow flags into BICSR1/BICSR2, which keep them until the next lock; a lock-and-clear then zeroes the counters and flags, the registers keep the locked values; TI: Tables 8-40/8-41 say "locked when write is done to bit[0] or bit[1]" and "overflow is cleared when PRBS counters are cleared by setting bit #1", silent on what the registers read after a clear; check: on the EVM run the BIST of the mark above, write BICSR2 0x72 = 2, read 0x71/0x72, write 0x72 = 1, read them again.
 */
static void ti_dp83867_bist_lock_counts(TIDP83867State *s, uint16_t val)
{
    uint64_t total;

    if (!(val & 3)) {
        return;
    }
    total = ti_dp83867_bist_total(s);
    if (s->biscr & DP83867_BISCR_COUNT_MODE) {
        s->bicsr1 = total & 0xffff;
    } else {
        s->bicsr1 = MIN(total, 0xffff);
    }
    s->bicsr2 = 0;                      /* no errors through the loop */
    if (total > 0xffff) {
        s->bicsr2 |= DP83867_BICSR2_BYTE_OVF;
    }
    if (total / ti_dp83867_bist_len(s) > 0xffff) {
        s->bicsr2 |= DP83867_BICSR2_PKT_OVF;
    }
    if (val & 2) {
        s->bist_bytes = 0;
        s->bist_start_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
}

/* The state the ISR events are taken from (ST_*). */
static uint8_t ti_dp83867_status(TIDP83867State *s, bool force_down)
{
    uint8_t v = ti_dp83867_asleep(s) ? ST_SLEEP : 0;
    bool full = false;

    if (!force_down && ti_dp83867_link(s)) {
        v |= ST_LINK | ST_VALID |
             (ti_dp83867_resolve(s, &full) << ST_SPEED_SHIFT);
        v |= full ? ST_FULL : 0;
    } else {
        v |= s->status & (ST_SPEED | ST_FULL | ST_VALID);
    }
    if (!force_down && ti_dp83867_an_done(s)) {
        v |= ST_AN;
    }
    if (!force_down && ti_dp83867_an_error(s)) {
        v |= ST_AN_ERR;
    }
    return v;
}

/*
 * ISR (8.17): the events latch high (LH) whether or not MICR enables
 * them, a read clears them (COR). BMSR link status latches low (Table
 * 8-2 bit 2): a link loss reads 0 once even if the link is back.
 * While auto-negotiation has not completed, the negotiation uses the
 * advertisement as it is now; once complete, the result holds until the
 * next negotiation (8.5). force_down: the link is broken for a moment
 * (a restart, 7.4.3.6).
 * HW-VERIFY(phy): auto-negotiation, a restart and the break before it complete at once, and the speed and duplex change events compare with the last link (also across a link loss), never on the first link after reset; TI: 7.4.3.8 "typically take 2-3 seconds", 8.17 silent on what a "change" is measured against; check: on the EVM clear ISR 0x13, set BMCR 0x00 = 0x1340 with ANAR 0x0101 and CFG1 0, poll BMSR 0x01 and read ISR (expect bits 14, 11, 10).
 * HW-VERIFY(phy): base page reception latches ANER bit 1 and PHYSTS bit 12 but not ISR PAGE_RECEIVED_INT (bit 12); TI: Tables 8-7, 8-16, 8-18 name the bits, silent on whether the base page of a negotiation counts; check: on the EVM clear ISR 0x13, restart auto-negotiation (BMCR bit 9), read ISR, ANER 0x06 and PHYSTS 0x11 once the link is up.
 */
static void ti_dp83867_update_status_ex(TIDP83867State *s, bool force_down)
{
    uint8_t now, old = s->status;

    if (!(old & ST_AN)) {
        s->an_anar = s->anar;
        s->an_ctrl1000 = s->ctrl1000;
    }
    now = ti_dp83867_status(s, force_down);
    if ((now ^ old) & ST_LINK) {
        s->isr |= DP83867_ISR_LINK;
        if (!(now & ST_LINK)) {
            s->link_ll = true;
        }
    }
    if ((now & ST_AN) && !(old & ST_AN)) {
        s->isr |= DP83867_ISR_AN_COMP;
        s->latch |= LATCH_ANER_PAGE | LATCH_PHYSTS_PAGE;
    }
    if ((now & ST_AN_ERR) && !(old & ST_AN_ERR)) {
        s->isr |= DP83867_ISR_AN_ERR;
    }
    if ((now & ST_LINK) && (old & ST_VALID)) {
        if ((now ^ old) & ST_SPEED) {
            s->isr |= DP83867_ISR_SPEED;
        }
        if ((now ^ old) & ST_FULL) {
            s->isr |= DP83867_ISR_DUPLEX;
        }
    }
    if ((now ^ old) & ST_SLEEP) {
        s->isr |= DP83867_ISR_SLEEP;
    }
    s->status = now;
    ti_dp83867_bist_update(s);
}

static void ti_dp83867_update_status(TIDP83867State *s)
{
    ti_dp83867_update_status_ex(s, false);
}

/* Break the link and negotiate (or establish the forced mode) again. */
static void ti_dp83867_relink(TIDP83867State *s)
{
    ti_dp83867_update_status_ex(s, true);
    ti_dp83867_update_status_ex(s, false);
}

static uint16_t ti_dp83867_bmsr(TIDP83867State *s)
{
    uint16_t v = DP83867_BMSR_RESET;

    if (s->link_ll) {
        s->link_ll = false;     /* this read reports the loss */
        return v;
    }
    if (ti_dp83867_link(s)) {
        v |= MII_BMSR_LINK_ST;
    }
    if (ti_dp83867_an_done(s)) {
        v |= MII_BMSR_AN_COMP;
    }
    return v;
}

static uint16_t ti_dp83867_physts(TIDP83867State *s)
{
    uint16_t v = DP83867_PHYSTS_POLARITY;
    bool link = ti_dp83867_link(s);
    bool full = false;
    DP83867Speed sp;

    if (s->latch & LATCH_PHYSTS_PAGE) {
        s->latch &= ~LATCH_PHYSTS_PAGE;         /* LH, COR */
        v |= DP83867_PHYSTS_PAGE;
    }
    if (ti_dp83867_asleep(s)) {
        v |= DP83867_PHYSTS_SLEEP;
    }
    /* 11: "Auto-Negotiation has completed or is disabled" */
    if (!(s->bmcr & MII_BMCR_AUTOEN) || ti_dp83867_an_done(s)) {
        v |= DP83867_PHYSTS_RESOLVED;
    } else if (!link) {
        return v;
    }
    sp = ti_dp83867_resolve(s, &full);
    if (sp == SPEED_1000) {
        v |= DP83867_PHYSTS_1000;
    } else if (sp == SPEED_100) {
        v |= DP83867_PHYSTS_100;
    }
    if (full) {
        v |= DP83867_PHYSTS_DUPLEX;
    }
    return v | (link ? DP83867_PHYSTS_LINK : 0);
}

static uint16_t ti_dp83867_sts2(TIDP83867State *s)
{
    uint16_t v = 0;

    if (s->bist_run) {
        v |= DP83867_STS2_PRBS_LOCK;
    }
    if (s->latch & LATCH_PRBS_LOST) {
        s->latch &= ~LATCH_PRBS_LOST;           /* LH, COR */
        v |= DP83867_STS2_PRBS_LOST;
    }
    if ((s->biscr & DP83867_BISCR_GEN_EN) &&
        (s->biscr & DP83867_BISCR_GEN_PRBS) && ti_dp83867_powered(s)) {
        v |= DP83867_STS2_PKT_GEN_BUSY;         /* continuous packets */
    }
    /*
     * HW-VERIFY(phy): STS2 bit 6 CORE_PWR_MODE reads 1 while powered and awake; TI: Table 8-22 describes "1 = Core is in normal power mode" but prints the default as 0; check: on the EVM with the link up read register 0x17, then set BMCR bit 11 and read it again.
     */
    if (ti_dp83867_powered(s)) {
        v |= DP83867_STS2_CORE_PWR;
    }
    return v;
}

static void ti_dp83867_log_unimp(TIDP83867State *s, unsigned reg, bool write)
{
    if (!(s->unimp_logged & (1u << reg))) {
        s->unimp_logged |= 1u << reg;
        qemu_log_mask(LOG_UNIMP, "%s: %s of register 0x%02x not "
                      "implemented (reads 0)\n", DEVICE(s)->canonical_path,
                      write ? "write" : "read", reg);
    }
}

static uint16_t ti_dp83867_c22_read(TIDP83867State *s, unsigned reg);
static void ti_dp83867_c22_write(TIDP83867State *s, unsigned reg,
                                 uint16_t val);

static void ti_dp83867_mmd_unimp(TIDP83867State *s, unsigned devad,
                                 unsigned addr)
{
    if (!(s->mmd_unimp_logged & (1u << devad))) {
        s->mmd_unimp_logged |= 1u << devad;
        qemu_log_mask(LOG_UNIMP, "%s: MMD %u register 0x%x not implemented "
                      "(reads 0, writes ignored)\n",
                      DEVICE(s)->canonical_path, devad, addr);
    }
}

static uint16_t ti_dp83867_ext_read(TIDP83867State *s, unsigned devad,
                                    unsigned addr)
{
    if (devad != DP83867_DEVAD) {
        /* EEE: PCS EEE ability (3.20), AN EEE advertisement, LP (7.60/61) */
        if (!((devad == 3 && addr == 20) ||
              (devad == 7 && (addr == 60 || addr == 61)))) {
            ti_dp83867_mmd_unimp(s, devad, addr);
        }
        return 0;
    }
    if (addr < 0x20) {
        /* 7.4.2.1: registers 0-31 too, except REGCR and ADDAR */
        if (addr == MII_MDDACR || addr == MII_MDDAADR) {
            return 0;
        }
        return ti_dp83867_c22_read(s, addr);
    }
    switch (addr) {
    case DP83867_X_BICSR1:
        return s->bicsr1;
    case DP83867_X_BICSR2:
        return s->bicsr2;
    case 0x225: case 0x265: case 0x2a5: case 0x2e5:    /* MSE_A-D */
        return 0;
    }
    if (addr >= TI_DP83867_MMD1F_SIZE) {
        ti_dp83867_mmd_unimp(s, devad, addr);
        return 0;
    }
    return s->mmd1f[addr];
}

static void ti_dp83867_ext_write(TIDP83867State *s, unsigned devad,
                                 unsigned addr, uint16_t val)
{
    const DP83867ExtReg *r;
    uint16_t wmask = 0xffff;

    if (devad != DP83867_DEVAD) {
        /* 7.4.2.1: "Transactions with other DEVAD are ignored." */
        if (!((devad == 3 && addr == 20) ||
              (devad == 7 && (addr == 60 || addr == 61)))) {
            ti_dp83867_mmd_unimp(s, devad, addr);
        }
        return;
    }
    if (addr < 0x20) {
        if (addr != MII_MDDACR && addr != MII_MDDAADR) {
            ti_dp83867_c22_write(s, addr, val);
        }
        return;
    }
    if (addr >= TI_DP83867_MMD1F_SIZE) {
        ti_dp83867_mmd_unimp(s, devad, addr);
        return;
    }
    if (addr == DP83867_X_BICSR2) {
        ti_dp83867_bist_lock_counts(s, val);
        return;
    }
    r = ti_dp83867_ext_find(addr);
    if (r) {
        wmask = r->wmask;
    }
    ti_dp83867_bist_fold(s);    /* BICSR3/4 change the count rate */
    s->mmd1f[addr] = (s->mmd1f[addr] & ~wmask) | (val & wmask);
    ti_dp83867_update_status(s);    /* 100CR FORCE_100_OK */
}

/* ADDAR in a data function: access (devad, addar), then post-increment. */
static uint16_t ti_dp83867_mmd_data(TIDP83867State *s, bool write,
                                    uint16_t val)
{
    unsigned func = s->regcr >> MMD_REGCR_FUNC_SHIFT;
    unsigned devad = s->regcr & MMD_REGCR_DEVAD_MASK;
    unsigned addr = s->addar;
    uint16_t ret = 0;

    if (write) {
        trace_ti_dp83867_mmd_write(DEVICE(s)->canonical_path, devad,
                                   addr, val);
        ti_dp83867_ext_write(s, devad, addr, val);
    } else {
        ret = ti_dp83867_ext_read(s, devad, addr);
        trace_ti_dp83867_mmd_read(DEVICE(s)->canonical_path, devad,
                                  addr, ret);
    }
    if (func == 2 || (func == 3 && write)) {
        s->addar++;
    }
    return ret;
}

static uint16_t ti_dp83867_c22_read(TIDP83867State *s, unsigned reg)
{
    uint16_t val = 0;
    bool full;

    switch (reg) {
    case MII_BMCR:
        val = s->bmcr;
        break;
    case MII_BMSR:
        val = ti_dp83867_bmsr(s);
        break;
    case MII_PHYID1:
        val = DP83867_PHYID1;
        break;
    case MII_PHYID2:
        val = DP83867_PHYID2;
        break;
    case MII_ANAR:
        val = s->anar;
        break;
    case MII_ANLPAR:
        val = ti_dp83867_an_done(s) ? DP83867_LPA : 0;
        break;
    case MII_ANER:
        val = DP83867_ANER_RESET;
        if (ti_dp83867_an_done(s)) {
            val |= DP83867_ANER_LP_AN_ABLE;
        }
        if (s->latch & LATCH_ANER_PAGE) {
            s->latch &= ~LATCH_ANER_PAGE;       /* COR */
            val |= DP83867_ANER_PAGE_RX;
        }
        break;
    case MII_ANNP:
        val = s->annptr;
        break;
    case MII_ANLPRNP:
        /*
         * HW-VERIFY(phy): ANNPRR (0x08) reads its table default 0x2001 (the partner sends no next page) and ignores writes; TI: Table 8-9 prints the default 0x2001 and RW for NP/MP/ACK2/CODE of a receive register; check: on the EVM read register 0x08 with the link up and after writing 0x0000 to it.
         */
        val = DP83867_ANNPRR_VALUE;
        break;
    case MII_CTRL1000:
        val = s->ctrl1000;
        break;
    case MII_STAT1000:
        if (ti_dp83867_an_done(s)) {
            val = MII_STAT1000_FULL | MII_STAT1000_HALF;
        }
        if (ti_dp83867_link(s) &&
            ti_dp83867_resolve(s, &full) == SPEED_1000) {
            val |= MII_STAT1000_LOK | MII_STAT1000_ROK;
        }
        break;
    case MII_MDDACR:
        val = s->regcr;
        break;
    case MII_MDDAADR:
        if ((s->regcr >> MMD_REGCR_FUNC_SHIFT) == 0) {
            val = s->addar;
        } else {
            val = ti_dp83867_mmd_data(s, false, 0);
        }
        break;
    case MII_EXTSTAT:
        val = DP83867_1KSCR_VALUE;
        break;
    case DP83867_PHYCR:
        val = s->phycr;
        break;
    case DP83867_PHYSTS:
        val = ti_dp83867_physts(s);
        break;
    case DP83867_MICR:
        val = s->micr;
        break;
    case DP83867_ISR:
        val = s->isr;           /* clear on read */
        s->isr = 0;
        break;
    case DP83867_CFG2:
        val = s->cfg2;
        break;
    case DP83867_RECR:
        val = 0;                /* no receive errors */
        break;
    case DP83867_BISCR:
        val = s->biscr;
        break;
    case DP83867_STS2:
        val = ti_dp83867_sts2(s);
        break;
    case DP83867_LEDCR1:
        val = s->ledcr1;
        break;
    case DP83867_LEDCR2:
        val = s->ledcr2;
        break;
    case DP83867_LEDCR3:
        val = s->ledcr3;
        break;
    case DP83867_CFG3:
        /* TDR completes at once and finds nothing: TDR_DONE 1, FAIL 0 */
        val = s->cfg3 | DP83867_CFG3_TDR_DONE;
        break;
    case DP83867_CTRL:
        val = 0;                /* SW_RESET, SW_RESTART self-clear */
        break;
    default:
        ti_dp83867_log_unimp(s, reg & 0x1f, false);
        break;
    }
    return val;
}

/* The bits of BMCR whose change re-establishes the link. */
static uint16_t ti_dp83867_bmcr_mode(uint16_t bmcr)
{
    if (bmcr & MII_BMCR_AUTOEN) {
        return MII_BMCR_AUTOEN;
    }
    return bmcr & (MII_BMCR_SPEED1000 | MII_BMCR_SPEED100 | MII_BMCR_FD);
}

static void ti_dp83867_c22_write(TIDP83867State *s, unsigned reg,
                                 uint16_t val)
{
    uint16_t old;

    ti_dp83867_bist_fold(s);
    switch (reg) {
    case MII_BMCR:
        if (val & MII_BMCR_RESET) {
            /*
             * 7.5.5.2: the IEEE registers only; self-clears at once.
             * HW-VERIFY(phy): BMCR bit 15 resets registers 0x00-0x0f (BMCR, ANAR, ANNPTR, CFG1, REGCR, ADDAR) and re-establishes the link, the vendor registers 0x10-0x1f and MMD 0x1f keep their values; TI: 7.5.5.2 "resets the IEEE-defined standard registers", silent on which those are; check: on the EVM write MICR 0x12 = 0x4c00, REGCR 0x0d = 0x001f, RGMIIDCTL (MMD 0x1f 0x86) = 0x0097, set BMCR bit 15, read them back.
             */
            ti_dp83867_reset_ieee(s);
            ti_dp83867_relink(s);
            break;
        }
        old = s->bmcr;
        s->bmcr = val & DP83867_BMCR_WMASK;
        if (ti_dp83867_bmcr_mode(old) != ti_dp83867_bmcr_mode(s->bmcr) ||
            ((val & MII_BMCR_ANRESTART) && (s->bmcr & MII_BMCR_AUTOEN))) {
            ti_dp83867_relink(s);   /* restart (7.4.3.6) or new mode */
        }
        break;
    case MII_ANAR:
        s->anar = val & DP83867_ANAR_WMASK;
        break;
    case MII_ANNP:
        s->annptr = val & DP83867_ANNPTR_WMASK;
        break;
    case MII_CTRL1000:
        s->ctrl1000 = val & DP83867_CFG1_WMASK;
        break;
    case MII_MDDACR:
        s->regcr = val & 0xc01f;
        break;
    case MII_MDDAADR:
        if ((s->regcr >> MMD_REGCR_FUNC_SHIFT) == 0) {
            s->addar = val;
        } else {
            ti_dp83867_mmd_data(s, true, val);
        }
        break;
    case MII_BMSR:
    case MII_PHYID1:
    case MII_PHYID2:
    case MII_ANLPAR:
    case MII_ANER:
    case MII_ANLPRNP:
    case MII_STAT1000:
    case MII_EXTSTAT:
    case DP83867_PHYSTS:
    case DP83867_ISR:
    case DP83867_STS2:
        /* read-only */
        break;
    case DP83867_RECR:
        break;                  /* WSC: clears the (zero) error count */
    case DP83867_PHYCR:
        s->phycr = (val & DP83867_PHYCR_WMASK) |
                   (DP83867_PHYCR_RESET & ~DP83867_PHYCR_WMASK);
        break;
    case DP83867_MICR:
        s->micr = val & DP83867_MICR_WMASK;
        break;
    case DP83867_CFG2:
        s->cfg2 = (val & DP83867_CFG2_WMASK) |
                  (DP83867_CFG2_RESET & ~DP83867_CFG2_WMASK);
        break;
    case DP83867_BISCR:
        s->biscr = val & DP83867_BISCR_WMASK;
        break;
    case DP83867_LEDCR1:
        s->ledcr1 = val;
        break;
    case DP83867_LEDCR2:
        s->ledcr2 = val & DP83867_LEDCR2_WMASK;
        break;
    case DP83867_LEDCR3:
        s->ledcr3 = val & DP83867_LEDCR3_WMASK;
        break;
    case DP83867_CFG3:
        /*
         * HW-VERIFY(phy): a TDR run (CFG3 bit 0) completes at once with TDR_DONE 1, TDR_FAIL 0 and no peaks (TDR_PEAKS_* read 0), and TDR_START reads back as written; TI: Table 8-26 gives TDR_START as RW (not self-clearing) and 7.4.6.1 describes the measurement, silent on its duration; check: on the EVM write CFG3 0x1e bit 0, poll CFG3 bits 1 and 0, read MMD 0x1f 0x0190.
         */
        s->cfg3 = val & DP83867_CFG3_WMASK;
        break;
    case DP83867_CTRL:
        if (val & DP83867_CTRL_SW_RESET) {
            ti_dp83867_reset_regs(s);
            s->link_ll = false;
            ti_dp83867_relink(s);
        } else if (val & DP83867_CTRL_SW_RESTART) {
            ti_dp83867_relink(s);   /* the circuits, not the registers */
        }
        break;
    default:
        ti_dp83867_log_unimp(s, reg & 0x1f, true);
        break;
    }
    ti_dp83867_update_status(s);    /* power down, isolate, force link */
}

uint16_t ti_dp83867_read(TIDP83867State *s, unsigned reg)
{
    uint16_t val = ti_dp83867_c22_read(s, reg & 0x1f);

    trace_ti_dp83867_read(DEVICE(s)->canonical_path, reg, val);
    return val;
}

void ti_dp83867_write(TIDP83867State *s, unsigned reg, uint16_t val)
{
    trace_ti_dp83867_write(DEVICE(s)->canonical_path, reg, val);
    ti_dp83867_c22_write(s, reg & 0x1f, val);
}

void ti_dp83867_set_link(TIDP83867State *s, bool up)
{
    if (s->link_up != up) {
        trace_ti_dp83867_link(DEVICE(s)->canonical_path, up);
    }
    ti_dp83867_bist_fold(s);
    s->link_up = up;
    ti_dp83867_update_status(s);
}

void ti_dp83867_reset(TIDP83867State *s)
{
    ti_dp83867_reset_regs(s);
    s->link_ll = false;
    s->status = 0;
    s->an_anar = s->anar;
    s->an_ctrl1000 = s->ctrl1000;
    s->status = ti_dp83867_status(s, false);
    s->latch = 0;
    s->unimp_logged = 0;
    s->mmd_unimp_logged = 0;
}

static void ti_dp83867_reset_hold(Object *obj, ResetType type)
{
    ti_dp83867_reset(TI_DP83867(obj));
}

static bool ti_dp83867_isr_needed(void *opaque)
{
    return true;
}

static const VMStateDescription vmstate_ti_dp83867_isr = {
    .name = "ti-dp83867/isr",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_dp83867_isr_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(isr, TIDP83867State),
        VMSTATE_UINT8(status, TIDP83867State),
        VMSTATE_BOOL(link_ll, TIDP83867State),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_ti_dp83867 = {
    .name = "ti-dp83867",
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(link_up, TIDP83867State),
        VMSTATE_UINT16(bmcr, TIDP83867State),
        VMSTATE_UINT16(anar, TIDP83867State),
        VMSTATE_UINT16(ctrl1000, TIDP83867State),
        VMSTATE_UINT16(phycr, TIDP83867State),
        VMSTATE_UINT16(micr, TIDP83867State),
        VMSTATE_UINT16(cfg2, TIDP83867State),
        VMSTATE_UINT16(ledcr1, TIDP83867State),
        VMSTATE_UINT16(ledcr2, TIDP83867State),
        VMSTATE_UINT16(ledcr3, TIDP83867State),
        VMSTATE_UINT16(cfg3, TIDP83867State),
        VMSTATE_UINT16(regcr, TIDP83867State),
        VMSTATE_UINT16(addar, TIDP83867State),
        VMSTATE_UINT16_ARRAY(mmd1f, TIDP83867State, TI_DP83867_MMD1F_SIZE),
        VMSTATE_UINT16_V(annptr, TIDP83867State, 2),
        VMSTATE_UINT16_V(biscr, TIDP83867State, 2),
        VMSTATE_UINT16_V(an_anar, TIDP83867State, 2),
        VMSTATE_UINT16_V(an_ctrl1000, TIDP83867State, 2),
        VMSTATE_UINT8_V(latch, TIDP83867State, 2),
        VMSTATE_BOOL_V(bist_run, TIDP83867State, 2),
        VMSTATE_INT64_V(bist_start_ns, TIDP83867State, 2),
        VMSTATE_UINT64_V(bist_bytes, TIDP83867State, 2),
        VMSTATE_UINT16_V(bicsr1, TIDP83867State, 2),
        VMSTATE_UINT16_V(bicsr2, TIDP83867State, 2),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_dp83867_isr,
        NULL
    }
};

static void ti_dp83867_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    rc->phases.hold = ti_dp83867_reset_hold;
    dc->vmsd = &vmstate_ti_dp83867;
    dc->desc = "TI DP83867 Ethernet PHY";
    /* Part of a MAC model, which calls its functions. */
    dc->user_creatable = false;
}

static const TypeInfo ti_dp83867_types[] = {
    {
        .name = TYPE_TI_DP83867,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(TIDP83867State),
        .class_init = ti_dp83867_class_init,
    },
};

DEFINE_TYPES(ti_dp83867_types)
