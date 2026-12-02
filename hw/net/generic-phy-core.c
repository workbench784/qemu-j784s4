/*
 * Generic Ethernet PHYs with only IEEE 802.3 registers: the register file
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * For boards whose PHYs have no model of their own: the MAC's driver
 * binds a generic driver (Linux: "Generic PHY", "Generic Clause 45 PHY")
 * by an ID it does not know, so only the standard registers matter.
 * Variants:
 *
 * - base-t: clause 22 10/100/1000BASE-T. BMCR, BMSR, IDs, ANAR, ANLPAR,
 *   ANER, CTRL1000, STAT1000, ESTATUS; "speed" (10, 100, 1000) limits the
 *   abilities. Registers 13/14 reach the MMDs, of which only the EEE
 *   ability/advertisement words exist (read 0: no EEE).
 * - base-t1: 100/1000BASE-T1 (802.3bw, 802.3bp), clause 22 and clause 45
 *   MMDs 1 (PMA/PMD), 3 (PCS), 7 (BASE-T1 AN), by registers 13/14 or by a
 *   clause 45 bus: 1.0/1.1 control/status 1, 1.7 type 0x3d (BASE-T1),
 *   1.11 extended ability (BASE-T1), 1.18 BASE-T1 ability, 1.2100 BASE-T1
 *   PMA/PMD control (master/slave value bit 14, type 3:0), and for 1000:
 *   1.2304 1000BASE-T1 PMA control, 1.2305 status, 1.2306 training, 3.2304
 *   1000BASE-T1 PCS control, 3.2305 PCS status; 7.512 BASE-T1 AN control,
 *   7.513 status, 7.514-516 advertisement, 7.517-519 link partner. The
 *   link is forced (AN off) at reset, at "speed" (100, 1000), full duplex.
 * - c45-multigig: a 2.5GBASE-T PHY (802.3bz): 1.4 speed ability, 1.7 type
 *   0x30, 1.11 ability with the 2.5G/5G bit, 1.21 2.5G/5G ability, 3.32
 *   PCS status, 7.0/7.1 AN, 7.16/7.19 base page, 7.32/7.33 MGBASE-T AN
 *   control/status; IDs per MMD (pma-id, pcs-id, an-id). It also answers
 *   clause 22 as a 1000BASE-T PHY, as most 2.5GBASE-T PHYs do (inferred).
 * - none: no PHY on MDIO (every read 0xffff); the link follows the NIC,
 *   at "speed" and duplex: a MAC-only port with a fixed link.
 * - rtl9010: Realtek RTL9010 100/1000BASE-T1 (
 *   datasheet NDA-only, so the shape of Realtek's RTL9000A in Linux
 *   realtek_main.c and a public debugging note): base-t1, plus register 9 bit
 * 11
 *   master/slave configuration (read/write, takes effect at a BMCR soft
 *   reset; at power-on the "master" property), register 10 bit 14 the
 *   resolved role and bits 13:12 receivers OK while the link is up,
 *   register 31 the page select (12 bits), registers 16-30 of any page a
 *   sparse store that reads back what was written (0 otherwise, 32 slots;
 *   page 0xa42 register 0x14, RTL9000A's GINMR, is one of them), register
 *   0x1d (INSR) on every page reads and clears bit 4 latched at each link
 *   change and bit 7 at a wake (the interrupt output: below).
 * - c45-multig-t1: a clause-45-only 2.5GBASE-T1 PHY (IEEE 802.3ch; the
 *   Marvell 88Q3344 / MV-Q3244 class, research §2): no
 *   clause 22 (reads 0xffff, and the MAC sees no ACK), MMD 1 1.0 speed 2.5G
 *   (0x2058), 1.1 link, 1.4 2.5G ability, 1.7 type 0x3d (BASE-T1), 1.11
 *   the BASE-T1 bit, 1.18 bit 4 MultiGBASE-T1 ability, 1.2100 master bit 14
 *   and type 4 (2.5GBASE-T1); MMD 3 3.0, 3.1 link, 3.4 2.5G ability; MMD 7
 *   the BASE-T1 AN registers 7.512-519 with 7.515 bit 8 for 2.5GBASE-T1.
 *   The 802.3ch codes (1.18 bit 4, 1.2100 type 4, 7.515 bit 8) are from
 *   memory of 802.3ch, not checked against its text; Linux has none of
 *   them. IDs per MMD; no vendor registers (Marvell's are NDA).
 * - mvq324x: a Marvell MVQ324x "Acacia" (as known of it: clause 22,
 *   ID 0x0141/0x0f20, master forced): c45-multig-t1 that also answers clause 22 (BMCR forced
 *   1000 full, the nearest clause 22 has to 2500; BMSR link; ESTATUS
 *   1000BASE-T1 full; MMDs through 13/14). Vendor registers, chosen
 *   here (datasheet NDA): MMD 3 0x8010 interrupt enable and
 *   0x8011 status, read to clear, bit 6 link up and bit 7 link down as
 *   Linux's marvell-88q2xxx.c has them for the 88Q2xxx, bit 0 wake
 *   (chosen); MMD 1 0xc050 boot status (the address of marvell10g.c's
 *   MV_PMA_BOOT, bit 0 fatal reads 0), bit 4 firmware ready (1 whenever
 *   the PHY answers: no firmware load is modelled), bit 5 sleep ready
 *   (1 while the link is down: nothing keeps it awake). Both chosen.
 * - every variant with a clause 22 view (rtl9010, mvq324x) has an
 *   interrupt output, active high here (pin polarity unknown): rtl9010
 *   INSR (0x1d) & ~GINMR (page 0xa42 0x14, 1 = masked, reset 0xffff, as
 *   Linux's RTL9000A driver uses them), INSR bit 4 link change and
 *   bit 7 wake (chosen); mvq324x 0x8011 & 0x8010. A reset-n input (low
 *   resets and holds: no MDIO answer, no link) and a wake input (rising
 *   edge: power-down off, wake event).
 *
 * Sources: IEEE 802.3-2022 clauses 22 and 45 and the register numbers and
 * bits in TI ti-linux-kernel 11.02.18 include/uapi/linux/mii.h and mdio.h
 * (MDIO_PMA_PMD_BT1*, MDIO_AN_T1_*, MDIO_PCS_1000BT1_*, MDIO_AN_10GBT_*,
 * MDIO_PMA_NG_EXTABLE_*). The 1000BASE-T1 PMA status/training layout
 * (1.2305, 1.2306) is from memory of 802.3bp: 1.2305 reads 0 (no
 * optional ability), 1.2306 is stored.
 *
 * Inferred: the clause 22 view of a BASE-T1 PHY (no such registers in
 * 802.3bw/bp): BMSR has extended status and, for 1000BASE-T1, ESTATUS
 * shows 1000BASE-T full duplex, for 100BASE-T1 BMSR shows 100BASE-TX full
 * duplex, so a clause 22 driver finds one link mode at the PHY's speed;
 * BMSR has no autonegotiation ability (BASE-T1 AN is in MMD 7).
 *
 * Link as ti-dp83867: it follows the NIC; autonegotiation, when enabled,
 * completes at once with a link partner that has the same abilities and
 * the opposite master/slave role; power-down, isolate and PMA low power
 * take the link down; reset bits reset all control registers and clear.
 *
 * Not modelled: vendor registers (clause 22 16-31, MMDs other than 1, 3,
 * 7 and the EEE words; read 0, LOG_UNIMP once per MMD), next pages, EEE,
 * loopback, cable diagnostics, OAM, interrupts, 5G and 10G.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/net/generic-phy.h"

/* clause 22 */
#define BMCR_RESET          0x8000
#define BMCR_SPEED100       0x2000
#define BMCR_ANENABLE       0x1000
#define BMCR_PDOWN          0x0800
#define BMCR_ISOLATE        0x0400
#define BMCR_ANRESTART      0x0200
#define BMCR_FULLDPLX       0x0100
#define BMCR_SPEED1000      0x0040
#define BMSR_100FULL        0x4000
#define BMSR_100HALF        0x2000
#define BMSR_10FULL         0x1000
#define BMSR_10HALF         0x0800
#define BMSR_ESTATEN        0x0100
#define BMSR_MFPS           0x0040
#define BMSR_ANEGCOMPLETE   0x0020
#define BMSR_ANEGCAPABLE    0x0008
#define BMSR_LSTATUS        0x0004
#define BMSR_EXTCAP         0x0001
#define ESTATUS_1000_TFULL  0x2000
#define ESTATUS_1000_THALF  0x1000
#define LPA_BASE            0x45e1  /* ACK, pause, 100/10 full/half */
#define STAT1000_LP         0x3c00  /* local/remote OK, LP 1000 full/half */
#define STAT1000_MSRES      0x4000  /* resolved as master */
#define CTRL1000_MS_MANUAL  0x1000
#define CTRL1000_MS_MASTER  0x0800

/* clause 45 */
#define MMD_PMA             1
#define MMD_PCS             3
#define MMD_AN              7
#define DEVS_C22            0x0001
#define DEVS_PMA            0x0002
#define DEVS_PCS            0x0008
#define DEVS_AN             0x0080
#define C45_STAT2_PRESENT   0x8000
#define C45_STAT1_LSTATUS   0x0004
#define C45_CTRL1_LPOWER    0x0800
#define PMA_CTRL1_SPEED2_5G 0x2058
#define PMA_CTRL2_2_5GBT    0x0030
#define PMA_CTRL2_BASET1    0x003d
#define PMA_SPEED_2_5G      0x2000
#define PMA_SPEED_1000      0x0010
#define PMA_SPEED_100       0x0020
#define PCS_SPEED_2_5G      0x0040
#define PMA_EXTABLE_1000BT  0x0020
#define PMA_EXTABLE_100BTX  0x0080
#define PMA_EXTABLE_BT1     0x0800
#define PMA_EXTABLE_NBT     0x4000
#define PMA_BT1_B100        0x0001
#define PMA_BT1_B1000       0x0002
#define PMA_BT1_CTRL_MST    0x4000
#define PMA_BT1_CTRL_B1000  0x0001
#define PCS_1000BT1_LINK    0x0004
#define PCS_10GBRT_STAT1_OK 0x1001  /* receive link, block lock */
#define AN_CTRL1_XNP        0x2000
#define AN_STAT1_LPABLE     0x0001
#define AN_STAT1_ABLE       0x0008
#define AN_STAT1_COMPLETE   0x0020
#define AN_MGBT_ADV2_5G     0x0080
#define AN_MGBT_MS_MANUAL   0x8000
#define AN_MGBT_MS_MASTER   0x4000
#define AN_MGBT_STAT_LP2_5G 0x0020
#define AN_MGBT_STAT_OK     0x3000  /* local and remote receiver OK */
#define AN_MGBT_STAT_MS     0x4000
#define AN_T1_SELECTOR      0x0001
#define AN_T1_ACK           0x4000
#define AN_T1_M_1000BT1     0x0080
#define AN_T1_M_100BT1      0x0020
#define AN_T1_M_MST         0x0010
/* HW-VERIFY(board): the 2.5GBASE-T1 (IEEE 802.3ch) register codes of the c45-multig-t1 and mvq324x variants: PMA register 1.18 bit 4 MultiGBASE-T1 ability, register 1.2100 type field 4 for 2.5GBASE-T1, auto-negotiation register 7.515 bit 8; TI: not a TI part; written from memory of IEEE 802.3ch, not checked against the standard, and Linux has none of them; check: against IEEE 802.3ch-2020 clause 45, or on a TDA4VP88 board with an MVQ324x read it at its MDIO address through CPSW9G clause 45 accesses (MMD 1 registers 18 and 2100, MMD 7 register 515) and compare */
#define AN_T1_M_2500BT1     0x0100  /* 802.3ch, from memory */
#define PMA_BT1_MGBT1       0x0010  /* 1.18.4, 802.3ch, from memory */
#define PMA_BT1_CTRL_B2500  0x0004  /* 1.2100 type, 802.3ch, from memory */

/* Realtek (RTL9010) */
#define RTL_PAGE            31
#define RTL_INSR            0x1d
#define RTL_INSR_LINK       0x0010
/* HW-VERIFY(board): the RTL9010 is shaped after Realtek's RTL9000A as Linux's realtek driver knows it: page select in register 31, interrupt mask GINMR at page A42h register 14h (1 = masked, reset FFFFh), interrupt status INSR at register 1Dh, read to clear, with bit 4 link change and bit 7 wake (bit 7 chosen), master/slave in register 9 bit 11; TI: not a TI part; Realtek's RTL9010 data sheet is NDA-only and was not read; check: on a TDA4VP88 board with an RTL9010, with the data sheet at hand: read the PHY at its MDIO address (registers 2, 3, 9, 0x1d; write 31 = 0xa42 and read 0x14) and compare ids, reset values and interrupt bits; unplug the T1 link and see which INSR bit sets */
#define RTL_INSR_WAKE       0x0080  /* chosen */
#define RTL_GINMR_PAGE      0xa42
#define RTL_GINMR           0x14

/* Marvell (MVQ324x), chosen: see the variant list */
#define MV_INT_EN           0x8010  /* MMD 3 */
#define MV_INT_STAT         0x8011
#define MV_INT_WAKE         0x0001
#define MV_INT_LINK_UP      0x0040
#define MV_INT_LINK_DOWN    0x0080
#define MV_INT_MASK         0x00c1
#define MV_BOOT             0xc050  /* MMD 1 */
#define MV_BOOT_FW_READY    0x0010
#define MV_BOOT_SLEEP_READY 0x0020
#define STAT1000_RX_OK      0x3000  /* local and remote receiver OK */

static bool is_t1(GenericPhyRegs *r)
{
    return r->variant == GENERIC_PHY_BASE_T1 ||
           r->variant == GENERIC_PHY_RTL9010;
}

/* MultiGBASE-T1 on clause 45 */
static bool is_mt1(GenericPhyRegs *r)
{
    return r->variant == GENERIC_PHY_C45_MULTIG_T1 ||
           r->variant == GENERIC_PHY_MVQ324X;
}

/* a BASE-T1 clause 22 view (forced, no clause 28 autonegotiation) */
static bool c22_t1(GenericPhyRegs *r)
{
    return is_t1(r) || r->variant == GENERIC_PHY_MVQ324X;
}

static bool no_c22(GenericPhyRegs *r)
{
    return r->variant == GENERIC_PHY_NONE ||
           r->variant == GENERIC_PHY_C45_MULTIG_T1;
}

bool generic_phy_core_has_c22(GenericPhyRegs *r)
{
    return !no_c22(r) && !r->in_reset;
}

/* MMD 1 2100, 2304-2306; MMD 3 2304-2305; MMD 7 512-519; EEE */
#define PMA_BT1_CTRL        2100
#define BT1000_CTRL         2304
/* HW-VERIFY(board): 1000BASE-T1 PMA registers 1.2305 (status, reads 0: no optional abilities) and 1.2306 (training, stored) have the layout remembered from IEEE 802.3bp; TI: not a TI part; written from memory of IEEE 802.3bp clause 45, not checked against the standard; check: against IEEE 802.3bp-2016 clause 45, or read MMD 1 registers 2305 and 2306 of a real 1000BASE-T1 PHY with link up (e.g. an RTL9010, through registers 13 and 14) and compare */
#define BT1000_STAT         2305
#define BT1000_TRAIN        2306
#define AN_T1_CTRL          512
#define AN_T1_STAT          513
#define AN_T1_ADV           514
#define AN_T1_LP            517
#define PCS_EEE_ABLE        20
#define AN_EEE_ADV          60
#define AN_EEE_LPABLE       61

static const char *const variant_names[GENERIC_PHY_NVARIANTS] = {
    [GENERIC_PHY_BASE_T] = "base-t",
    [GENERIC_PHY_BASE_T1] = "base-t1",
    [GENERIC_PHY_C45_MULTIGIG] = "c45-multigig",
    [GENERIC_PHY_NONE] = "none",
    [GENERIC_PHY_RTL9010] = "rtl9010",
    [GENERIC_PHY_C45_MULTIG_T1] = "c45-multig-t1",
    [GENERIC_PHY_MVQ324X] = "mvq324x",
};

int generic_phy_variant_parse(const char *name)
{
    for (int i = 0; i < GENERIC_PHY_NVARIANTS; i++) {
        if (!strcmp(name, variant_names[i])) {
            return i;
        }
    }
    return -1;
}

const char *generic_phy_variant_name(unsigned variant)
{
    return variant < GENERIC_PHY_NVARIANTS ? variant_names[variant] : "?";
}

const char *generic_phy_core_check(GenericPhyRegs *r)
{
    switch (r->variant) {
    case GENERIC_PHY_BASE_T:
        r->speed = r->speed ? r->speed : 1000;
        if (r->speed != 10 && r->speed != 100 && r->speed != 1000) {
            return "base-t speed must be 10, 100 or 1000";
        }
        break;
    case GENERIC_PHY_BASE_T1:
    case GENERIC_PHY_RTL9010:
        r->speed = r->speed ? r->speed : 1000;
        if (r->speed != 100 && r->speed != 1000) {
            return "base-t1 and rtl9010 speed must be 100 or 1000";
        }
        break;
    case GENERIC_PHY_C45_MULTIG_T1:
    case GENERIC_PHY_MVQ324X:
        r->speed = r->speed ? r->speed : 2500;
        if (r->speed != 2500) {
            return "c45-multig-t1 and mvq324x speed must be 2500";
        }
        break;
    case GENERIC_PHY_C45_MULTIGIG:
        r->speed = r->speed ? r->speed : 2500;
        if (r->speed != 2500) {
            return "c45-multigig speed must be 2500";
        }
        break;
    case GENERIC_PHY_NONE:
        r->speed = r->speed ? r->speed : 1000;
        if (r->speed != 10 && r->speed != 100 && r->speed != 1000 &&
            r->speed != 2500) {
            return "fixed-link speed must be 10, 100, 1000 or 2500";
        }
        if (r->half_duplex && r->speed > 100) {
            return "half duplex only at 10 or 100";
        }
        return NULL;
    default:
        return "unknown PHY variant";
    }
    if (r->half_duplex) {
        return "half duplex is only for a fixed link (none)";
    }
    return NULL;
}

static void unimp_once(GenericPhyRegs *r, unsigned devad, unsigned reg,
                       bool write)
{
    uint32_t bit = 1u << (devad & 31);

    if (!(r->unimp_logged & bit)) {
        r->unimp_logged |= bit;
        if (devad) {
            qemu_log_mask(LOG_UNIMP, "generic-phy (%s): %s of MMD %u register "
                          "%u (0x%x) not modelled; this MMD's others are "
                          "not logged\n", variant_names[r->variant],
                          write ? "write" : "read", devad, reg, reg);
        } else {
            qemu_log_mask(LOG_UNIMP, "generic-phy (%s): %s of vendor "
                          "register %u not modelled; the others are not "
                          "logged\n", variant_names[r->variant],
                          write ? "write" : "read", reg);
        }
    }
}

void generic_phy_core_reset(GenericPhyRegs *r)
{
    bool g = r->speed >= 1000;

    r->bmcr = 0;
    r->anar = 0;
    r->ctrl1000 = 0;
    r->mmd_ctrl = 0;
    r->mmd_addr = 0;
    r->pma_ctrl1 = 0;
    r->pma_ctrl2 = 0;
    r->pma_bt1_ctrl = 0;
    r->pma_1000bt1_ctrl = 0;
    r->pma_1000bt1_train = 0;
    r->pcs_ctrl1 = 0;
    r->pcs_1000bt1_ctrl = 0;
    r->an_ctrl1 = 0;
    r->an_adv = 0;
    r->an_mgbt_ctrl = 0;
    r->an_t1_ctrl = 0;
    memset(r->an_t1_adv, 0, sizeof(r->an_t1_adv));
    r->role_master = r->master;
    r->rtl_page = 0;
    r->rtl_insr = 0;
    r->rtl_ginmr = 0xffff;
    r->mv_int_en = 0;
    r->mv_int_stat = 0;
    memset(r->rtl_key, 0, sizeof(r->rtl_key));
    memset(r->rtl_val, 0, sizeof(r->rtl_val));

    switch (r->variant) {
    case GENERIC_PHY_BASE_T:
    case GENERIC_PHY_C45_MULTIGIG:
        r->bmcr = BMCR_ANENABLE | BMCR_FULLDPLX |
                  (g ? BMCR_SPEED1000 : r->speed == 100 ? BMCR_SPEED100 : 0);
        r->anar = r->speed >= 100 ? 0x01e1 : 0x0061;
        r->ctrl1000 = g ? 0x0300 : 0;
        if (r->master) {
            r->ctrl1000 |= CTRL1000_MS_MANUAL | CTRL1000_MS_MASTER;
        }
        if (r->variant == GENERIC_PHY_C45_MULTIGIG) {
            r->pma_ctrl1 = PMA_CTRL1_SPEED2_5G;
            r->pma_ctrl2 = PMA_CTRL2_2_5GBT;
            r->pcs_ctrl1 = PMA_CTRL1_SPEED2_5G;
            r->an_ctrl1 = BMCR_ANENABLE | AN_CTRL1_XNP;
            r->an_adv = 0x01e1;
            r->an_mgbt_ctrl = AN_MGBT_ADV2_5G |
                              (r->master ? AN_MGBT_MS_MANUAL |
                                           AN_MGBT_MS_MASTER : 0);
        }
        break;
    case GENERIC_PHY_RTL9010:
        r->ctrl1000 = r->master ? CTRL1000_MS_MASTER : 0;
        /* fall through */
    case GENERIC_PHY_BASE_T1:
        r->bmcr = BMCR_FULLDPLX | (g ? BMCR_SPEED1000 : BMCR_SPEED100);
        r->pma_ctrl1 = g ? BMCR_SPEED1000 : BMCR_SPEED100;
        r->pma_ctrl2 = PMA_CTRL2_BASET1;
        r->pma_bt1_ctrl = (r->master ? PMA_BT1_CTRL_MST : 0) |
                          (g ? PMA_BT1_CTRL_B1000 : 0);
        r->pcs_ctrl1 = r->pma_ctrl1;
        r->an_t1_adv[0] = AN_T1_SELECTOR;
        r->an_t1_adv[1] = (g ? AN_T1_M_1000BT1 : AN_T1_M_100BT1) |
                          (r->master ? AN_T1_M_MST : 0);
        break;
    case GENERIC_PHY_MVQ324X:
        r->bmcr = BMCR_FULLDPLX | BMCR_SPEED1000;
        /* fall through */
    case GENERIC_PHY_C45_MULTIG_T1:
        r->pma_ctrl1 = PMA_CTRL1_SPEED2_5G;
        r->pma_ctrl2 = PMA_CTRL2_BASET1;
        r->pma_bt1_ctrl = (r->master ? PMA_BT1_CTRL_MST : 0) |
                          PMA_BT1_CTRL_B2500;
        r->pcs_ctrl1 = PMA_CTRL1_SPEED2_5G;
        r->an_t1_adv[0] = AN_T1_SELECTOR;
        r->an_t1_adv[1] = AN_T1_M_2500BT1 | (r->master ? AN_T1_M_MST : 0);
        break;
    default:
        break;
    }
}

void generic_phy_core_set_reset(GenericPhyRegs *r, bool held)
{
    if (held) {
        generic_phy_core_reset(r);
    }
    r->in_reset = held;
}

void generic_phy_core_wake(GenericPhyRegs *r)
{
    if (r->in_reset || r->variant == GENERIC_PHY_NONE) {
        return;
    }
    r->bmcr &= ~BMCR_PDOWN;
    r->pma_ctrl1 &= ~C45_CTRL1_LPOWER;
    if (r->variant == GENERIC_PHY_RTL9010) {
        r->rtl_insr |= RTL_INSR_WAKE;
    } else if (r->variant == GENERIC_PHY_MVQ324X) {
        r->mv_int_stat |= MV_INT_WAKE;
    }
}

bool generic_phy_core_irq(GenericPhyRegs *r)
{
    if (r->in_reset) {
        return false;
    }
    switch (r->variant) {
    case GENERIC_PHY_RTL9010:
        return r->rtl_insr & ~r->rtl_ginmr;
    case GENERIC_PHY_MVQ324X:
        return r->mv_int_stat & r->mv_int_en;
    default:
        return false;
    }
}

bool generic_phy_core_link_is_up(GenericPhyRegs *r)
{
    if (r->variant == GENERIC_PHY_NONE) {
        return r->link_up;
    }
    return r->link_up && !r->in_reset && !(r->bmcr & (BMCR_PDOWN | BMCR_ISOLATE)) &&
           !(r->pma_ctrl1 & C45_CTRL1_LPOWER);
}

void generic_phy_core_set_link(GenericPhyRegs *r, bool up)
{
    if (r->variant == GENERIC_PHY_RTL9010 && r->link_up != up) {
        r->rtl_insr |= RTL_INSR_LINK;
    }
    if (r->variant == GENERIC_PHY_MVQ324X && r->link_up != up) {
        r->mv_int_stat |= up ? MV_INT_LINK_UP : MV_INT_LINK_DOWN;
    }
    r->link_up = up;
}

/* clause 28 autonegotiation (the clause 22 view) completed */
static bool c22_an_done(GenericPhyRegs *r)
{
    return !c22_t1(r) && (r->bmcr & BMCR_ANENABLE) &&
           generic_phy_core_link_is_up(r);
}

static uint16_t c22_bmsr(GenericPhyRegs *r)
{
    uint16_t v = BMSR_EXTCAP;

    if (c22_t1(r)) {
        v |= r->speed >= 1000 ? BMSR_ESTATEN : BMSR_100FULL;
    } else {
        v |= BMSR_MFPS | BMSR_ANEGCAPABLE | BMSR_10FULL | BMSR_10HALF;
        v |= r->speed >= 100 ? BMSR_100FULL | BMSR_100HALF : 0;
        v |= r->speed >= 1000 ? BMSR_ESTATEN : 0;
        v |= c22_an_done(r) ? BMSR_ANEGCOMPLETE : 0;
    }
    return v | (generic_phy_core_link_is_up(r) ? BMSR_LSTATUS : 0);
}

static uint32_t mmd_id(GenericPhyRegs *r, unsigned devad)
{
    uint32_t id = devad == MMD_PMA ? r->pma_id :
                  devad == MMD_PCS ? r->pcs_id :
                  devad == MMD_AN ? r->an_id : 0;

    return id ? id : r->phy_id;
}

static uint16_t mmd_devs(GenericPhyRegs *r)
{
    switch (r->variant) {
    case GENERIC_PHY_BASE_T1:
    case GENERIC_PHY_RTL9010:
    case GENERIC_PHY_C45_MULTIG_T1:
        return DEVS_PMA | DEVS_PCS | DEVS_AN;
    case GENERIC_PHY_C45_MULTIGIG:
    case GENERIC_PHY_MVQ324X:
        return DEVS_C22 | DEVS_PMA | DEVS_PCS | DEVS_AN;
    default:
        return 0;
    }
}

static bool t1_an_done(GenericPhyRegs *r)
{
    return (r->an_t1_ctrl & BMCR_ANENABLE) && generic_phy_core_link_is_up(r);
}

static bool mg_an_done(GenericPhyRegs *r)
{
    return (r->an_ctrl1 & BMCR_ANENABLE) && generic_phy_core_link_is_up(r);
}

/* HW-VERIFY(board): the MVQ324x's vendor registers are chosen: MMD 3 register 8010h interrupt enable and 8011h status (read to clear; bit 6 link up, bit 7 link down, bit 0 wake), MMD 1 register C050h boot status (bit 4 firmware ready, bit 5 sleep ready, bit 0 fatal), and a clause 22 view with id 0141h/0F20h and BMCR forced to 1000 full; TI: not a TI part; Marvell's data sheet is NDA-only; the interrupt bits are the 88Q2xxx's in Linux marvell-88q2xxx.c and the boot status address is marvell10g.c's; check: on a TDA4VP88 board with an MVQ324x and Marvell's data sheet: read the PHY at its MDIO address (clause 22 registers 2 and 3; clause 45 3.0x8010, 3.0x8011, 1.0xC050) and compare ids, layout and reset values; whether the part answers clause 22 at all is part of the check */
/* The MVQ324x's vendor registers (chosen, see the variant list). */
static bool mv_reg(GenericPhyRegs *r, unsigned devad, unsigned reg,
                   bool write, uint16_t val, uint16_t *v)
{
    if (r->variant != GENERIC_PHY_MVQ324X) {
        return false;
    }
    if (devad == MMD_PCS && reg == MV_INT_EN) {
        if (write) {
            r->mv_int_en = val & MV_INT_MASK;
        }
        *v = r->mv_int_en;
        return true;
    }
    if (devad == MMD_PCS && reg == MV_INT_STAT) {
        *v = r->mv_int_stat;
        if (!write) {
            r->mv_int_stat = 0;
        }
        return true;
    }
    if (devad == MMD_PMA && reg == MV_BOOT) {
        *v = MV_BOOT_FW_READY |
             (generic_phy_core_link_is_up(r) ? 0 : MV_BOOT_SLEEP_READY);
        return true;
    }
    return false;
}

/* A clause 45 register this variant has: *v its value. */
static bool c45_get(GenericPhyRegs *r, unsigned devad, unsigned reg,
                    uint16_t *v)
{
    bool t1 = is_t1(r);
    bool mg = r->variant == GENERIC_PHY_C45_MULTIGIG;
    bool mt1 = is_mt1(r);
    bool g1 = t1 && r->speed >= 1000;
    bool up = generic_phy_core_link_is_up(r);

    /* EEE: the words exist for every variant and say "no EEE" */
    if ((devad == MMD_PCS && reg == PCS_EEE_ABLE) ||
        (devad == MMD_AN && (reg == AN_EEE_ADV || reg == AN_EEE_LPABLE))) {
        *v = 0;
        return true;
    }
    if (!(mmd_devs(r) & (1u << devad))) {
        return false;
    }
    switch (reg) {
    case 2:
        *v = mmd_id(r, devad) >> 16;
        return true;
    case 3:
        *v = mmd_id(r, devad);
        return true;
    case 5:
        *v = mmd_devs(r);
        return true;
    case 6:
    case 14:
    case 15:
        *v = 0;
        return true;
    case 8:
        *v = C45_STAT2_PRESENT;
        return true;
    }
    switch (devad) {
    case MMD_PMA:
        switch (reg) {
        case 0:
            *v = r->pma_ctrl1;
            return true;
        case 1:
            *v = up ? C45_STAT1_LSTATUS : 0;
            return true;
        case 4:
            *v = mg ? PMA_SPEED_2_5G | PMA_SPEED_1000 | PMA_SPEED_100 :
                 mt1 ? PMA_SPEED_2_5G : 0;
            return true;
        case 7:
            *v = r->pma_ctrl2;
            return true;
        case 11:
            *v = t1 || mt1 ? PMA_EXTABLE_BT1 :
                 PMA_EXTABLE_NBT | PMA_EXTABLE_1000BT | PMA_EXTABLE_100BTX;
            return true;
        case 18:
            *v = mt1 ? PMA_BT1_MGBT1 : !t1 ? 0 :
                 g1 ? PMA_BT1_B100 | PMA_BT1_B1000 : PMA_BT1_B100;
            return true;
        case 21:
            *v = mg ? 0x0001 : 0;   /* MDIO_PMA_NG_EXTABLE_2_5GBT */
            return true;
        case PMA_BT1_CTRL:
            *v = r->pma_bt1_ctrl;
            return t1 || mt1;
        case BT1000_CTRL:
            *v = r->pma_1000bt1_ctrl;
            return g1;
        case BT1000_STAT:
            *v = 0;
            return g1;
        case BT1000_TRAIN:
            *v = r->pma_1000bt1_train;
            return g1;
        }
        return false;
    case MMD_PCS:
        switch (reg) {
        case 0:
            *v = r->pcs_ctrl1;
            return true;
        case 1:
            *v = up ? C45_STAT1_LSTATUS : 0;
            return true;
        case 4:
            *v = mg || mt1 ? PCS_SPEED_2_5G : 0;
            return true;
        case 32:
            *v = up ? PCS_10GBRT_STAT1_OK : 0;
            return mg;
        case BT1000_CTRL:
            *v = r->pcs_1000bt1_ctrl;
            return g1;
        case BT1000_STAT:
            *v = up ? PCS_1000BT1_LINK : 0;
            return g1;
        }
        return false;
    case MMD_AN:
        if (mg) {
            switch (reg) {
            case 0:
                *v = r->an_ctrl1;
                return true;
            case 1:
                *v = AN_STAT1_ABLE | (up ? C45_STAT1_LSTATUS : 0) |
                     (mg_an_done(r) ? AN_STAT1_COMPLETE | AN_STAT1_LPABLE :
                      0);
                return true;
            case 16:
                *v = r->an_adv;
                return true;
            case 19:
                *v = mg_an_done(r) ? LPA_BASE : 0;
                return true;
            case 32:
                *v = r->an_mgbt_ctrl;
                return true;
            case 33:
                *v = !mg_an_done(r) ? 0 :
                     AN_MGBT_STAT_LP2_5G | AN_MGBT_STAT_OK |
                     (r->role_master ? AN_MGBT_STAT_MS : 0);
                return true;
            }
            return false;
        }
        switch (reg) {
        case AN_T1_CTRL:
            *v = r->an_t1_ctrl;
            return true;
        case AN_T1_STAT:
            *v = AN_STAT1_ABLE | (up ? C45_STAT1_LSTATUS : 0) |
                 (t1_an_done(r) ? AN_STAT1_COMPLETE | AN_STAT1_LPABLE : 0);
            return true;
        case AN_T1_ADV ... AN_T1_ADV + 2:
            *v = r->an_t1_adv[reg - AN_T1_ADV];
            return true;
        case AN_T1_LP ... AN_T1_LP + 2:
            *v = 0;
            if (t1_an_done(r)) {
                /* the same speed, the other role */
                *v = reg == AN_T1_LP ? AN_T1_SELECTOR | AN_T1_ACK :
                     reg == AN_T1_LP + 1 ?
                     (r->an_t1_adv[1] & (AN_T1_M_1000BT1 | AN_T1_M_100BT1 |
                                         AN_T1_M_2500BT1)) |
                     (r->role_master ? 0 : AN_T1_M_MST) : 0;
            }
            return true;
        }
        return false;
    }
    return false;
}

uint16_t generic_phy_core_c45_read(GenericPhyRegs *r, unsigned devad,
                                   unsigned reg)
{
    uint16_t v;

    devad &= 31;
    reg &= 0xffff;
    if (r->variant == GENERIC_PHY_NONE || r->in_reset) {
        return 0xffff;
    }
    if (mv_reg(r, devad, reg, false, 0, &v) || c45_get(r, devad, reg, &v)) {
        return v;
    }
    unimp_once(r, devad, reg, false);
    return 0;
}

void generic_phy_core_c45_write(GenericPhyRegs *r, unsigned devad,
                                unsigned reg, uint16_t val)
{
    uint16_t v;
    bool t1 = is_t1(r) || is_mt1(r);
    bool mg = r->variant == GENERIC_PHY_C45_MULTIGIG;
    bool g1 = is_t1(r) && r->speed >= 1000;

    devad &= 31;
    reg &= 0xffff;
    if (r->variant == GENERIC_PHY_NONE || r->in_reset ||
        mv_reg(r, devad, reg, true, val, &v)) {
        return;
    }
    if (!c45_get(r, devad, reg, &v)) {
        unimp_once(r, devad, reg, true);
        return;
    }
    /* a reset bit (15 of a control register) resets the PHY's controls */
    if ((val & BMCR_RESET) &&
        ((reg == 0 && devad != MMD_AN) || (reg == 0 && mg) ||
         (reg == AN_T1_CTRL && devad == MMD_AN && t1) ||
         (reg == BT1000_CTRL && g1))) {
        generic_phy_core_reset(r);
        return;
    }
    switch (devad) {
    case MMD_PMA:
        switch (reg) {
        case 0:
            r->pma_ctrl1 = val & 0x7fff;
            break;
        case 7:
            r->pma_ctrl2 = val & 0x003f;
            break;
        case PMA_BT1_CTRL:
            r->pma_bt1_ctrl = val & 0x400f;
            break;
        case BT1000_CTRL:
            r->pma_1000bt1_ctrl = val & 0x7fff;
            break;
        case BT1000_TRAIN:
            r->pma_1000bt1_train = val;
            break;
        }
        break;
    case MMD_PCS:
        if (reg == 0) {
            r->pcs_ctrl1 = val & 0x7fff;
        } else if (reg == BT1000_CTRL) {
            r->pcs_1000bt1_ctrl = val & 0x7fff;
        }
        break;
    case MMD_AN:
        if (mg && reg == 0) {
            r->an_ctrl1 = val & 0x7fff & ~BMCR_ANRESTART;
        } else if (mg && reg == 16) {
            r->an_adv = val;
        } else if (mg && reg == 32) {
            r->an_mgbt_ctrl = val;
        } else if (t1 && reg == AN_T1_CTRL) {
            r->an_t1_ctrl = val & 0x7fff & ~BMCR_ANRESTART;
        } else if (t1 && reg >= AN_T1_ADV && reg <= AN_T1_ADV + 2) {
            r->an_t1_adv[reg - AN_T1_ADV] = val;
        }
        break;
    }
    /* other registers it has are read-only: the write is dropped */
}

/* registers 13/14: clause 45 by clause 22 (IEEE 802.3 22.2.4.3.11/12) */
static uint16_t mmd_data(GenericPhyRegs *r, bool write, uint16_t val)
{
    unsigned func = r->mmd_ctrl >> 14;
    unsigned devad = r->mmd_ctrl & 0x1f;
    uint16_t ret = 0;

    if (func == 0) {
        if (write) {
            r->mmd_addr = val;
        }
        return r->mmd_addr;
    }
    if (write) {
        generic_phy_core_c45_write(r, devad, r->mmd_addr, val);
    } else {
        ret = generic_phy_core_c45_read(r, devad, r->mmd_addr);
    }
    if (func == 2 || (func == 3 && write)) {
        r->mmd_addr++;
    }
    return ret;
}

/*
 * The RTL9010's own clause 22 registers: 9, 10, 31 and the paged 16-30.
 * True if reg is one of them (*v the value read).
 */
static bool rtl_reg(GenericPhyRegs *r, unsigned reg, bool write,
                    uint16_t val, uint16_t *v)
{
    uint32_t key = 1u << 31 | (uint32_t)r->rtl_page << 8 | reg;
    int free = -1;

    switch (reg) {
    case 9:
        if (write) {
            r->ctrl1000 = val & CTRL1000_MS_MASTER;
        }
        *v = r->ctrl1000;
        return true;
    case 10:
        *v = !generic_phy_core_link_is_up(r) ? 0 :
             STAT1000_RX_OK | (r->role_master ? STAT1000_MSRES : 0);
        return true;
    case RTL_PAGE:
        if (write) {
            r->rtl_page = val & 0xfff;
        }
        *v = r->rtl_page;
        return true;
    case 16 ... 30:
        if (reg == RTL_GINMR && r->rtl_page == RTL_GINMR_PAGE) {
            if (write) {
                r->rtl_ginmr = val;
            }
            *v = r->rtl_ginmr;
            return true;
        }
        if (reg == RTL_INSR) {
            *v = r->rtl_insr;
            if (!write) {
                r->rtl_insr = 0;
            }
            return true;
        }
        break;
    default:
        return false;
    }
    for (unsigned i = 0; i < GENERIC_PHY_RTL_SLOTS; i++) {
        if (r->rtl_key[i] == key) {
            if (write) {
                r->rtl_val[i] = val;
            }
            *v = r->rtl_val[i];
            return true;
        }
        if (!r->rtl_key[i] && free < 0) {
            free = i;
        }
    }
    *v = 0;
    if (write && free >= 0) {
        r->rtl_key[free] = key;
        r->rtl_val[free] = val;
    } else if (write) {
        unimp_once(r, 0, reg, true);    /* the store is full: dropped */
    }
    return true;
}

uint16_t generic_phy_core_read(GenericPhyRegs *r, unsigned reg)
{
    bool g = r->speed >= 1000;
    bool t1 = c22_t1(r);
    bool rtl = r->variant == GENERIC_PHY_RTL9010;
    uint16_t v;

    if (no_c22(r) || r->in_reset) {
        return 0xffff;
    }
    if (rtl && rtl_reg(r, reg & 31, false, 0, &v)) {
        return v;
    }
    switch (reg & 31) {
    case 0:
        return r->bmcr;
    case 1:
        return c22_bmsr(r);
    case 2:
        return r->phy_id >> 16;
    case 3:
        return r->phy_id & 0xffff;
    case 4:
        return t1 ? 0 : r->anar;
    case 5:
        return c22_an_done(r) ? LPA_BASE : 0;
    case 6:
        return c22_an_done(r) ? 0x0001 : 0;     /* LP AN able */
    case 9:
        return t1 || !g ? 0 : r->ctrl1000;
    case 10:
        return !g || !c22_an_done(r) ? 0 :
               STAT1000_LP | (r->role_master ? STAT1000_MSRES : 0);
    case 13:
        return r->mmd_ctrl;
    case 14:
        return mmd_data(r, false, 0);
    case 15:
        return !g ? 0 :
               t1 ? ESTATUS_1000_TFULL : ESTATUS_1000_TFULL |
                                         ESTATUS_1000_THALF;
    case 7:
    case 8:
    case 11:
    case 12:
        return 0;
    default:
        unimp_once(r, 0, reg & 31, false);
        return 0;
    }
}

void generic_phy_core_write(GenericPhyRegs *r, unsigned reg, uint16_t val)
{
    bool t1 = c22_t1(r);
    uint16_t ms;

    if (no_c22(r) || r->in_reset) {
        return;
    }
    if (r->variant == GENERIC_PHY_RTL9010 &&
        rtl_reg(r, reg & 31, true, val, &ms)) {
        return;
    }
    switch (reg & 31) {
    case 0:
        if ((val & BMCR_RESET) && r->variant == GENERIC_PHY_RTL9010) {
            /* the role configured in register 9 takes effect now */
            ms = r->ctrl1000 & CTRL1000_MS_MASTER;
            generic_phy_core_reset(r);
            r->ctrl1000 = ms;
            r->role_master = ms;
            r->pma_bt1_ctrl = (r->pma_bt1_ctrl & ~PMA_BT1_CTRL_MST) |
                              (ms ? PMA_BT1_CTRL_MST : 0);
            r->an_t1_adv[1] = (r->an_t1_adv[1] & ~AN_T1_M_MST) |
                              (ms ? AN_T1_M_MST : 0);
        } else if (val & BMCR_RESET) {
            generic_phy_core_reset(r);
        } else {
            r->bmcr = val & 0x7dc0;     /* restart self-clears at once */
        }
        break;
    case 4:
        if (!t1) {
            r->anar = val;
        }
        break;
    case 9:
        if (!t1 && r->speed >= 1000) {
            r->ctrl1000 = val;
        }
        break;
    case 13:
        r->mmd_ctrl = val & 0xc01f;
        break;
    case 14:
        mmd_data(r, true, val);
        break;
    case 1 ... 3:
    case 5 ... 8:
    case 10 ... 12:
    case 15:
        break;      /* read-only or unused: dropped */
    default:
        unimp_once(r, 0, reg & 31, true);
        break;
    }
}
