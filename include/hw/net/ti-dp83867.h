/*
 * TI DP83867 gigabit Ethernet PHY, as seen through MDIO (clause 22 and
 * its indirect MMD access)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/ti-dp83867.c for the sources and the limits.
 */

#ifndef HW_NET_TI_DP83867_H
#define HW_NET_TI_DP83867_H

#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_TI_DP83867 "ti-dp83867"
OBJECT_DECLARE_SIMPLE_TYPE(TIDP83867State, TI_DP83867)

/* Vendor MMD (DEVAD 0x1f) registers kept: 0x020 .. 0x1ff. */
#define TI_DP83867_MMD1F_SIZE   0x200

struct TIDP83867State {
    DeviceState parent_obj;

    bool link_up;           /* the cable: the NIC's link */

    uint16_t bmcr;
    uint16_t anar;
    uint16_t ctrl1000;      /* 0x09 CFG1 */
    uint16_t phycr;         /* 0x10 */
    uint16_t micr;          /* 0x12 */
    uint16_t isr;           /* 0x13: latched events, clear on read */
    uint8_t status;         /* link, AN, speed, duplex, sleep as last seen */
                            /* (speed and duplex of the last link kept) */
    bool link_ll;           /* BMSR link status latched low */
    uint16_t cfg2;          /* 0x14 */
    uint16_t ledcr1;        /* 0x18 */
    uint16_t ledcr2;        /* 0x19 */
    uint16_t ledcr3;        /* 0x1a */
    uint16_t cfg3;          /* 0x1e */
    uint16_t regcr;         /* 0x0d */
    uint16_t addar;         /* 0x0e: the MMD address */
    uint16_t mmd1f[TI_DP83867_MMD1F_SIZE];
    /* vmstate version 2 */
    uint16_t annptr;        /* 0x07 */
    uint16_t biscr;         /* 0x16 */
    uint16_t an_anar;       /* ANAR and CFG1 as the last negotiation used */
    uint16_t an_ctrl1000;
    uint8_t latch;          /* page received (ANER, PHYSTS), PRBS lock lost */
    bool bist_run;          /* the PRBS checker is locked and counting */
    int64_t bist_start_ns;  /* virtual time bist_run began */
    uint64_t bist_bytes;    /* bytes counted before bist_start_ns */
    uint16_t bicsr1;        /* 0x71: byte count as last locked */
    uint16_t bicsr2;        /* 0x72: overflow flags as last locked */

    uint32_t unimp_logged;      /* clause-22 registers logged once */
    uint32_t mmd_unimp_logged;  /* MMD devices logged once */
};

uint16_t ti_dp83867_read(TIDP83867State *s, unsigned reg);
void ti_dp83867_write(TIDP83867State *s, unsigned reg, uint16_t val);
/* Power-on reset (the MAC model calls it from its own reset). */
void ti_dp83867_reset(TIDP83867State *s);
/* The cable side: the link follows the NIC. */
void ti_dp83867_set_link(TIDP83867State *s, bool up);
/* Link up as the MDIO LINK register reports it. */
bool ti_dp83867_link_is_up(TIDP83867State *s);
/*
 * A near-end loopback (MII, PCS, digital or analog: SNLS484J 7.4.4.1) is
 * selected and the PHY is powered: the MAC's transmit data comes back on
 * its receive side. For a MAC model that loops frames; none calls it yet.
 */
bool ti_dp83867_near_end_loopback(TIDP83867State *s);

#endif /* HW_NET_TI_DP83867_H */
