/*
 * Microchip (Microsemi) VSC8514 quad QSGMII gigabit PHY, one of its four
 * PHYs as seen through MDIO (clause 22 with the page register 31)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/vsc8514-core.c for the sources and the limits.
 */

#ifndef HW_NET_VSC8514_H
#define HW_NET_VSC8514_H

#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_VSC8514 "vsc8514"
OBJECT_DECLARE_SIMPLE_TYPE(VSC8514State, VSC8514)

/* Pages kept: standard, extended 1-4, GPIO, test, token ring. */
#define VSC8514_NPAGES      8
#define VSC8514_NREGS       32
/* CSR words (target, address) kept; more are logged and dropped. */
#define VSC8514_CSR_SLOTS   64
/* MMD words (devad, address) kept behind registers 13/14; more dropped. */
#define VSC8514_MMD_SLOTS   16

/* The register file, without QOM, so a unit test can link it alone. */
typedef struct VSC8514Regs {
    uint8_t port;           /* 0-3: this PHY's place in the package */
    bool link_up;
    uint16_t page;          /* register 31 */
    uint16_t bmcr;
    uint16_t anar;
    uint16_t ctrl1000;
    uint16_t regs[VSC8514_NPAGES][VSC8514_NREGS];
    uint32_t csr_key[VSC8514_CSR_SLOTS];
    uint32_t csr_val[VSC8514_CSR_SLOTS];
    uint32_t csr_count;
    uint16_t mmd_ctrl;      /* register 13: function 15:14, devad 4:0 */
    uint16_t mmd_addr;      /* register 14 in the address function */
    uint32_t mmd_key[VSC8514_MMD_SLOTS];
    uint16_t mmd_val[VSC8514_MMD_SLOTS];
    uint32_t mmd_count;
    uint32_t unimp_logged[VSC8514_NPAGES];
    bool page_logged;
    bool csr_full_logged;
    bool mmd_full_logged;
} VSC8514Regs;

uint16_t vsc8514_core_read(VSC8514Regs *r, unsigned reg);
void vsc8514_core_write(VSC8514Regs *r, unsigned reg, uint16_t val);
void vsc8514_core_reset(VSC8514Regs *r);
void vsc8514_core_set_link(VSC8514Regs *r, bool up);
bool vsc8514_core_link_is_up(VSC8514Regs *r);
/* The CSR word at (target, address), 0 if never written. */
uint32_t vsc8514_core_csr(VSC8514Regs *r, unsigned target, unsigned addr);

struct VSC8514State {
    DeviceState parent_obj;
    VSC8514Regs r;
};

/* The MAC-facing interface, in the shape of ti-dp83867's. */
uint16_t vsc8514_read(VSC8514State *s, unsigned reg);
void vsc8514_write(VSC8514State *s, unsigned reg, uint16_t val);
void vsc8514_reset(VSC8514State *s);
void vsc8514_set_link(VSC8514State *s, bool up);
bool vsc8514_link_is_up(VSC8514State *s);

#endif /* HW_NET_VSC8514_H */
