/*
 * Generic Ethernet PHYs with only IEEE 802.3 registers: 1000BASE-T,
 * 100/1000BASE-T1, a clause-45 2.5GBASE-T class PHY, "none" (a MAC-only
 * port with a fixed link), the Realtek RTL9010 (BASE-T1 with Realtek's
 * paged registers) and a clause-45-only 2.5GBASE-T1 PHY
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/generic-phy-core.c for the registers, sources and limits.
 */

#ifndef HW_NET_GENERIC_PHY_H
#define HW_NET_GENERIC_PHY_H

#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_GENERIC_PHY "generic-phy"
OBJECT_DECLARE_SIMPLE_TYPE(GenericPhyState, GENERIC_PHY)

typedef enum GenericPhyVariant {
    GENERIC_PHY_BASE_T = 0,     /* clause 22 10/100/1000BASE-T */
    GENERIC_PHY_BASE_T1,        /* 100/1000BASE-T1 (802.3bw/bp) */
    GENERIC_PHY_C45_MULTIGIG,   /* clause 45 2.5GBASE-T (802.3bz) */
    GENERIC_PHY_NONE,           /* no PHY on MDIO: fixed link */
    GENERIC_PHY_RTL9010,        /* Realtek RTL9010 100/1000BASE-T1 */
    GENERIC_PHY_C45_MULTIG_T1,  /* clause 45 only 2.5GBASE-T1 (802.3ch) */
    GENERIC_PHY_MVQ324X,        /* Marvell MVQ324x: c45-multig-t1 + c22 */
    GENERIC_PHY_NVARIANTS
} GenericPhyVariant;

#define GENERIC_PHY_RTL_SLOTS   32

/* The register file, without QOM, so a unit test can link it alone. */
typedef struct GenericPhyRegs {
    /* configuration, set before reset */
    uint32_t variant;           /* GenericPhyVariant */
    uint32_t phy_id;            /* registers 2/3 and every MMD's 2/3 */
    uint32_t pma_id;            /* MMD 1 2/3; 0: phy_id */
    uint32_t pcs_id;            /* MMD 3 2/3; 0: phy_id */
    uint32_t an_id;             /* MMD 7 2/3; 0: phy_id */
    uint32_t speed;             /* Mb/s: 10, 100, 1000, 2500 */
    bool half_duplex;           /* base-t and none only */
    bool master;                /* BASE-T1 / 1000BASE-T role */

    /* state */
    bool link_up;               /* the NIC's link */
    uint16_t bmcr;
    uint16_t anar;
    uint16_t ctrl1000;
    uint16_t mmd_ctrl;          /* register 13: function 15:14, devad 4:0 */
    uint16_t mmd_addr;          /* register 14 in the address function */
    uint16_t pma_ctrl1;         /* 1.0 */
    uint16_t pma_ctrl2;         /* 1.7 */
    uint16_t pma_bt1_ctrl;      /* 1.2100 */
    uint16_t pma_1000bt1_ctrl;  /* 1.2304 */
    uint16_t pma_1000bt1_train; /* 1.2306 */
    uint16_t pcs_ctrl1;         /* 3.0 */
    uint16_t pcs_1000bt1_ctrl;  /* 3.2304 */
    uint16_t an_ctrl1;          /* 7.0 */
    uint16_t an_adv;            /* 7.16 */
    uint16_t an_mgbt_ctrl;      /* 7.32 */
    uint16_t an_t1_ctrl;        /* 7.512 */
    uint16_t an_t1_adv[3];      /* 7.514-516 */
    bool role_master;           /* resolved role (RTL9010: at soft reset) */
    /* rtl9010: register 31 page, sparse paged store of registers 16-30 */
    uint16_t rtl_page;
    uint16_t rtl_insr;          /* 0x1d, read to clear */
    uint16_t rtl_ginmr;         /* page 0xa42 0x14: 1 = masked */
    /* mvq324x: MMD 3 0x8010 interrupt enable, 0x8011 status */
    uint16_t mv_int_en;
    uint16_t mv_int_stat;
    bool in_reset;              /* the reset-n input held low */
    uint32_t rtl_key[GENERIC_PHY_RTL_SLOTS];    /* 0 free, else tagged key */
    uint16_t rtl_val[GENERIC_PHY_RTL_SLOTS];

    /* LOG_UNIMP once: bit 0 clause 22 vendor registers, bit n MMD n */
    uint32_t unimp_logged;
} GenericPhyRegs;

/*
 * Checks the configuration and fills in the variant's default speed for
 * speed 0; NULL if fine, else a static message.
 */
const char *generic_phy_core_check(GenericPhyRegs *r);
uint16_t generic_phy_core_read(GenericPhyRegs *r, unsigned reg);
void generic_phy_core_write(GenericPhyRegs *r, unsigned reg, uint16_t val);
/* Clause 45 access (also what registers 13/14 reach). */
uint16_t generic_phy_core_c45_read(GenericPhyRegs *r, unsigned devad,
                                   unsigned reg);
void generic_phy_core_c45_write(GenericPhyRegs *r, unsigned devad,
                                unsigned reg, uint16_t val);
void generic_phy_core_reset(GenericPhyRegs *r);
/* The reset-n pin: low resets and holds (no MDIO answer), high releases. */
void generic_phy_core_set_reset(GenericPhyRegs *r, bool held);
/* A rising edge of the wake input: out of power-down, wake event. */
void generic_phy_core_wake(GenericPhyRegs *r);
/* The interrupt output: an unmasked event pending (active high). */
bool generic_phy_core_irq(GenericPhyRegs *r);
void generic_phy_core_set_link(GenericPhyRegs *r, bool up);
bool generic_phy_core_link_is_up(GenericPhyRegs *r);
/* Whether the PHY answers clause 22 frames (else only clause 45). */
bool generic_phy_core_has_c22(GenericPhyRegs *r);
/* Parses "base-t" etc.; -1 if unknown. */
int generic_phy_variant_parse(const char *name);
const char *generic_phy_variant_name(unsigned variant);

struct GenericPhyState {
    DeviceState parent_obj;
    GenericPhyRegs r;
    qemu_irq irq;               /* GPIO out "int" */
    bool wake_level;            /* GPIO in "wake" */
};

/* The MAC-facing interface, in the shape of ti-dp83867's. */
uint16_t generic_phy_read(GenericPhyState *s, unsigned reg);
void generic_phy_write(GenericPhyState *s, unsigned reg, uint16_t val);
void generic_phy_reset(GenericPhyState *s);
void generic_phy_set_link(GenericPhyState *s, bool up);
bool generic_phy_link_is_up(GenericPhyState *s);
uint16_t generic_phy_c45_read(GenericPhyState *s, unsigned devad,
                              unsigned reg);
void generic_phy_c45_write(GenericPhyState *s, unsigned devad, unsigned reg,
                           uint16_t val);
bool generic_phy_has_c22(GenericPhyState *s);

#endif /* HW_NET_GENERIC_PHY_H */
