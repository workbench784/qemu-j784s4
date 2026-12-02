/*
 * Microchip (Microsemi) VSC8514 quad QSGMII gigabit PHY: the register
 * file of one of its four PHYs
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project; the shape (register file behind read/write
 * functions the MAC model calls, link from the NIC) is this project's
 * hw/net/ti-dp83867.c. Register numbers and what Linux does with them:
 * TI's ti-linux-kernel 11.02.18 drivers/net/phy/mscc/mscc.h and
 * mscc_main.c (read as references): PHY_ID_VSC8514 0x00070670 (mask
 * 0xfffffff0), page register 31 (MSCC_EXT_PAGE_ACCESS) with the pages
 * standard 0, extended 1-3, extended 4 (CSR control), GPIO 0x10, test
 * 0x2a30, token ring 0x52b5; vsc8514_config_init() and its helpers
 * (vsc8584_cmd(): PROC_CMD GPIO 18, polls NCOMPLETED bit 15 clear and
 * checks FAILED bit 14; vsc85xx_csr_read/write(): ext4 registers 17-20,
 * CSR_CNTL_19 bit 15 set means done; the MCB triggers poll CSR bits 31/30
 * clear; vsc8584_get_base_addr(): EXT_PHY_CNTL_4 ext1 23 bits 15:11 the
 * PHY's address in the package, ACTIPHY ext1 20 bit 9 reversed order).
 * The 6G SERDES calibration polls: TI's 11.02.18 mscc_serdes.c
 * (vsc85xx_sd6g_config_v2(): MCB target 0x07, PHY_S6G_IB_STATUS0 0x2f bit
 * 8 waited set, PHY_S6G_PLL_STATUS 0x31 bit 12 waited clear, mscc.h).
 * Clause 22 registers: QEMU's include/hw/net/mii.h; registers 13/14 as
 * IEEE 802.3 clause 22.2.4.3.11/12 (MMD access control, address/data).
 *
 * Measured: nothing on a board (TI's EVM quad-port board is taken to
 * carry a VSC8514 from TI's board documents, from memory, inferred; the
 * overlay names no compatible). Reset values from Microchip's data sheet
 * VMDS-10446 rev 4.0:
 * BMCR 0x1040, BMSR 0x79c9, ANAR 0x01e1, CTRL1000 0x0700, ESTATUS 0x3000,
 * the paged defaults in vsc8514_defaults[]. Inferred: on the extended pages
 * 1-4 registers 0-15 stay the standard ones, the GPIO, test and token
 * ring pages page all of 0-30.
 *
 * Modelled
 * --------
 * - Clause 22 and link as ti-dp83867: the link follows the NIC; with
 *   autonegotiation on it completes at once, the partner offering
 *   everything (ANLPAR 0x45e1, STAT1000 0x3c00); power-down and isolate
 *   take the link down; BMCR reset and restart self-clear.
 * - Every paged register reads back what was written, per page.
 * - EXT_PHY_CNTL_4 reads the "port" property in bits 15:11, ACTIPHY's
 *   reversed bit 0: Linux's base address is phy address - port.
 * - Micro-commands (GPIO 18) complete at once: NCOMPLETED and FAILED read
 *   clear. They do nothing else.
 * - CSR access (ext4 17-20): a command (CSR_CNTL_19 bit 15) reads or
 *   writes a 32-bit word at (target, address) in a 64-word store, and
 *   bit 15 reads set (done). Words written to the MCB target 7 keep bits
 *   31:30 clear, so MCB read/write triggers read as done.
 * - The 6G SERDES status words behind the MCB target read calibration
 *   done: IB_STATUS0 (0x2f) bit 8 set, PLL_STATUS (0x31) bit 12 clear,
 *   whatever was stored (TI's mscc_serdes.c vsc85xx_sd6g_config_v2 polls
 *   them for 500 ms each, else -ETIMEDOUT and the first ifup fails).
 * - Clause 45 indirect MMD access (registers 13/14, functions address,
 *   data, data with post-increment on reads and writes, on writes only):
 *   a (devad, address) word store of VSC8514_MMD_SLOTS words, reading 0
 *   until written, no MMD register acts (EEE 3.20, 7.60/61 read 0).
 * - Not modelled, writes logged as unimplemented once per register: the
 *   micro-commands' and token ring's effects, the 8051 and its patch RAM,
 *   SERDES and LCPLL settings, SMI broadcast (each PHY is its own
 *   instance; broadcast writes go to the addressed PHY only), the 1588
 *   and MACsec blocks, interrupts (phylib polls), LEDs, statistics.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/net/mii.h"
#include "hw/net/vsc8514.h"

/* HW-VERIFY(board): TI's quad-port Ethernet expansion board (QSGMII on CPSW9G ports 5-8) carries a Microchip VSC8514 at MDIO addresses 10h-13h (PHY id 0007067xh); TI: TI's overlay k3-j784s4-evm-quad-port-eth-exp1 gives the four MDIO addresses and QSGMII but names no PHY compatible; the part is from TI's board documents as remembered, not from a document held; check: on the EVM with the expansion board under Linux: cat /sys/bus/mdio_bus/devices/c000f00.mdio:10/phy_id expects 0x0007067x (or U-Boot mdio read of registers 2 and 3 at address 0x10: 0007h and 067xh) */
#define VSC8514_PHYID1      0x0007
#define VSC8514_PHYID2      0x0670

#define VSC8514_BMCR_RESET  0x1040
#define VSC8514_BMSR_BASE   0x79c9    /* VMDS-10446 Table 14: bit 7 1 */
#define VSC8514_ANAR_RESET  0x01e1
#define VSC8514_C1000_RESET 0x0700    /* Table 22: port type 1 */
#define VSC8514_ESTATUS     0x3000
#define VSC8514_LPA         0x45e1
#define VSC8514_STAT1000    0x3c00

enum {
    PG_STD, PG_EXT1, PG_EXT2, PG_EXT3, PG_EXT4, PG_GPIO, PG_TEST, PG_TR,
};

#define REG_PAGE            31
#define EXT_PHY_CNTL_1      23      /* standard */
#define EXT_CNTL_STATUS     22      /* standard */
#define ACTIPHY_CNTL        20      /* ext1 */
#define EXT_PHY_CNTL_4      23      /* ext1 */
#define CNTL_4_ADDR_POS     11
#define SERDES_PCS_CTRL     16      /* ext3 */
#define CSR_CNTL_17         17      /* ext4 */
#define CSR_CNTL_18         18
#define CSR_CNTL_19         19
#define CSR_CNTL_20         20
#define CSR_19_CMD          0x8000
#define CSR_19_READ         0x4000
#define CSR_TARGET_MCB      0x07
#define MCB_BUSY            0xc0000000u
#define PROC_CMD            18      /* GPIO */
#define PROC_CMD_NCOMPLETED 0x8000
#define PROC_CMD_FAILED     0x4000
#define MAC_CFG_FASTLINK    19      /* GPIO */
/* 6G SERDES status words behind the MCB target (mscc.h) */
#define S6G_IB_STATUS0      0x2f
#define S6G_IB_CAL_DONE     0x100   /* bit 8: sd6g_config_v2 step 8 */
#define S6G_PLL_STATUS      0x31
#define S6G_PLL_CAL_BUSY    0x1000  /* bit 12: steps 3 and 14 */
#define MMD_CTRL            13      /* standard */
#define MMD_DATA            14
#define MMD_FUNC_SHIFT      14
#define MMD_DEVAD_MASK      0x1f

static int vsc8514_page_index(uint16_t page)
{
    switch (page) {
    case 0x0000: return PG_STD;
    case 0x0001: return PG_EXT1;
    case 0x0002: return PG_EXT2;
    case 0x0003: return PG_EXT3;
    case 0x0004: return PG_EXT4;
    case 0x0010: return PG_GPIO;
    case 0x2a30: return PG_TEST;
    case 0x52b5: return PG_TR;
    }
    return -1;
}

/* The page a register access reaches, -1 for an unknown page. */
/* HW-VERIFY(board): on the VSC8514 registers 0-15 stay the IEEE standard registers while page register 31 selects an extended page (1-4), and the GPIO (10h), test (2A30h) and token ring (52B5h) pages replace all of registers 0-30; TI: not a TI part; not established in this pass from Microchip's data sheet VMDS-10446 (the model's header calls it inferred); check: on the quad-port board with phytool under Linux (interface down) or U-Boot mdio at address 0x10: write register 31 = 1 and read register 2 (expects 0007h), write 31 = 0x10 and read register 2 (expects something other than 0007h), then write 31 = 0 */
static int vsc8514_reg_page(VSC8514Regs *r, unsigned reg)
{
    int pg = vsc8514_page_index(r->page);

    if (pg >= PG_EXT1 && pg <= PG_EXT4 && reg < 16) {
        return PG_STD;
    }
    return pg;
}

bool vsc8514_core_link_is_up(VSC8514Regs *r)
{
    return r->link_up && !(r->bmcr & (MII_BMCR_PDOWN | MII_BMCR_ISOLATE));
}

static bool vsc8514_an_done(VSC8514Regs *r)
{
    return vsc8514_core_link_is_up(r) && (r->bmcr & MII_BMCR_AUTOEN);
}

static void vsc8514_log_unimp(VSC8514Regs *r, int pg, unsigned reg,
                              uint16_t val)
{
    if (!(r->unimp_logged[pg] & BIT(reg))) {
        r->unimp_logged[pg] |= BIT(reg);
        qemu_log_mask(LOG_UNIMP, "vsc8514: port %u: page 0x%04x register "
                      "%u written (0x%04x): stored, not acted on\n",
                      r->port, r->page, reg, val);
    }
}

static int vsc8514_csr_slot(VSC8514Regs *r, uint32_t key, bool add)
{
    for (unsigned i = 0; i < r->csr_count; i++) {
        if (r->csr_key[i] == key) {
            return i;
        }
    }
    if (!add) {
        return -1;
    }
    if (r->csr_count >= VSC8514_CSR_SLOTS) {
        if (!r->csr_full_logged) {
            r->csr_full_logged = true;
            qemu_log_mask(LOG_UNIMP, "vsc8514: port %u: CSR store full "
                          "(%u words), CSR 0x%x dropped\n", r->port,
                          VSC8514_CSR_SLOTS, key);
        }
        return -1;
    }
    r->csr_key[r->csr_count] = key;
    r->csr_val[r->csr_count] = 0;
    return r->csr_count++;
}

/*
 * What a CSR read returns: the stored word, but the 6G SERDES status words
 * report calibration done at once (input buffer done, PLL not busy).
 */
static uint32_t vsc8514_csr_status(unsigned target, unsigned addr, uint32_t v)
{
    if (target == CSR_TARGET_MCB && addr == S6G_IB_STATUS0) {
        /* HW-VERIFY(board): the VSC8514's micro-commands (GPIO page register 18) and its 6G SERDES calibration finish at once: PROC_CMD NCOMPLETED and FAILED read 0, and through the MCB PHY_S6G_IB_STATUS0 (2Fh) bit 8 reads 1 and PHY_S6G_PLL_STATUS (31h) bit 12 reads 0 always; TI: not a TI part; the bit meanings are from TI Linux 11.02.18 mscc_main.c and mscc_serdes.c vsc85xx_sd6g_config_v2() and their comments only, which poll each for up to 500 ms; check: no register check needed beyond Linux on the EVM with the quad-port board bringing eth1-eth4 up with no -ETIMEDOUT from vsc8514_config_init in dmesg; the real completion times show with a debug print around the driver's polls */
        v |= S6G_IB_CAL_DONE;
    } else if (target == CSR_TARGET_MCB && addr == S6G_PLL_STATUS) {
        v &= ~S6G_PLL_CAL_BUSY;
    }
    return v;
}

uint32_t vsc8514_core_csr(VSC8514Regs *r, unsigned target, unsigned addr)
{
    int i = vsc8514_csr_slot(r, (target << 16) | addr, false);

    return i < 0 ? 0 : r->csr_val[i];
}

static void vsc8514_csr_cmd(VSC8514Regs *r, uint16_t val)
{
    uint16_t *e4 = r->regs[PG_EXT4];
    unsigned target = ((e4[CSR_CNTL_20] & 0xf) << 2) | ((val >> 12) & 3);
    uint32_t key = (target << 16) | (val & 0xfff);
    int i;

    if (val & CSR_19_READ) {
        i = vsc8514_csr_slot(r, key, false);
        uint32_t v = vsc8514_csr_status(target, val & 0xfff,
                                        i < 0 ? 0 : r->csr_val[i]);
        e4[CSR_CNTL_17] = v & 0xffff;
        e4[CSR_CNTL_18] = v >> 16;
        return;
    }
    i = vsc8514_csr_slot(r, key, true);
    if (i >= 0) {
        uint32_t v = (e4[CSR_CNTL_18] << 16) | e4[CSR_CNTL_17];
        if (target == CSR_TARGET_MCB) {
            v &= ~MCB_BUSY;
        }
        r->csr_val[i] = v;
    }
}

/* The MMD word (devad, address) indirect access reaches, or NULL. */
static uint16_t *vsc8514_mmd_word(VSC8514Regs *r, bool add)
{
    uint32_t key = ((r->mmd_ctrl & MMD_DEVAD_MASK) << 16) | r->mmd_addr;

    for (unsigned i = 0; i < r->mmd_count; i++) {
        if (r->mmd_key[i] == key) {
            return &r->mmd_val[i];
        }
    }
    if (!add) {
        return NULL;
    }
    if (r->mmd_count >= VSC8514_MMD_SLOTS) {
        if (!r->mmd_full_logged) {
            r->mmd_full_logged = true;
            qemu_log_mask(LOG_UNIMP, "vsc8514: port %u: MMD store full "
                          "(%u words), MMD %u.0x%x dropped\n", r->port,
                          VSC8514_MMD_SLOTS, key >> 16, key & 0xffff);
        }
        return NULL;
    }
    r->mmd_key[r->mmd_count] = key;
    r->mmd_val[r->mmd_count] = 0;
    return &r->mmd_val[r->mmd_count++];
}

/*
 * Register 14 in a data function (13 bits 15:14 = 1-3): the word, stored
 * only; then the address post-increments (2 always, 3 on writes).
 */
static uint16_t vsc8514_mmd_data(VSC8514Regs *r, bool write, uint16_t val)
{
    unsigned func = r->mmd_ctrl >> MMD_FUNC_SHIFT;
    uint16_t *w;
    uint16_t ret = 0;

    if (func == 0) {
        if (write) {
            r->mmd_addr = val;
        }
        return r->mmd_addr;
    }
    w = vsc8514_mmd_word(r, write);
    if (write) {
        if (w) {
            *w = val;
        }
    } else {
        ret = w ? *w : 0;
    }
    if (func == 2 || (func == 3 && write)) {
        r->mmd_addr++;
    }
    return ret;
}

static const struct {
    uint8_t pg, reg;
    uint16_t val;
} vsc8514_defaults[] = {
    { PG_STD, 18, 0x0088 },     /* Bypass Control, Table 29 */
    { PG_STD, 22, 0x3200 },     /* Extended Control and Status, Table 33 */
    { PG_STD, 24, 0x2000 },     /* Extended PHY Control 2, Table 35 */
    { PG_STD, 28, 0x0004 },     /* Auxiliary Control and Status, Table 38 */
    { PG_STD, 29, 0x8021 },     /* LED Mode Select, Table 39 */
    { PG_STD, 30, 0x0400 },     /* LED Behavior, Table 40 */
    { PG_EXT1, 20, 0xa004 },    /* Extended PHY Control 3, Table 45 */
    { PG_EXT1, 29, 0x0040 },    /* EPG Control 1, Table 51 */
    { PG_EXT2, 16, 0x02be },    /* Cu PMD Transmit Control, Table 54 */
    { PG_EXT3, 16, 0x0100 },    /* MAC SerDes PCS Control, Table 57 */
    { PG_GPIO, 14, 0x2400 },    /* GPIO Control 2, Table 64 */
    { PG_GPIO, 19, 0x000f },    /* MAC Configuration, Table 69 */
};

static void vsc8514_reset_std(VSC8514Regs *r)
{
    r->bmcr = VSC8514_BMCR_RESET;
    r->anar = VSC8514_ANAR_RESET;
    r->ctrl1000 = VSC8514_C1000_RESET;
    r->page = 0;
}

void vsc8514_core_reset(VSC8514Regs *r)
{
    vsc8514_reset_std(r);
    memset(r->regs, 0, sizeof(r->regs));
    /*
     * The non-zero defaults of Microchip's data sheet VMDS-10446 rev 4.0
     * (downloads/vsc8514-2026-11-29/vsc8514.txt, Tables 29-71); the rest
     * of the paged registers default to 0 there too.
     */
    for (int i = 0; i < ARRAY_SIZE(vsc8514_defaults); i++) {
        r->regs[vsc8514_defaults[i].pg][vsc8514_defaults[i].reg] =
            vsc8514_defaults[i].val;
    }
    memset(r->csr_key, 0, sizeof(r->csr_key));
    memset(r->csr_val, 0, sizeof(r->csr_val));
    r->csr_count = 0;
    r->mmd_ctrl = 0;
    r->mmd_addr = 0;
    memset(r->mmd_key, 0, sizeof(r->mmd_key));
    memset(r->mmd_val, 0, sizeof(r->mmd_val));
    r->mmd_count = 0;
}

void vsc8514_core_set_link(VSC8514Regs *r, bool up)
{
    r->link_up = up;
}

uint16_t vsc8514_core_read(VSC8514Regs *r, unsigned reg)
{
    int pg;

    reg &= 0x1f;
    if (reg == REG_PAGE) {
        return r->page;
    }
    pg = vsc8514_reg_page(r, reg);
    if (pg < 0) {
        return 0;
    }
    if (pg == PG_STD) {
        switch (reg) {
        case MII_BMCR:
            return r->bmcr;
        case MII_BMSR:
            return VSC8514_BMSR_BASE |
                   (vsc8514_core_link_is_up(r) ? MII_BMSR_LINK_ST : 0) |
                   (vsc8514_an_done(r) ? MII_BMSR_AN_COMP : 0);
        case MII_PHYID1:
            return VSC8514_PHYID1;
        case MII_PHYID2:
            return VSC8514_PHYID2;
        case MII_ANAR:
            return r->anar;
        case MII_ANLPAR:
            return vsc8514_an_done(r) ? VSC8514_LPA : 0;
        case MII_ANER:
            return vsc8514_an_done(r) ? MII_ANER_NWAY : 0;
        case MII_CTRL1000:
            return r->ctrl1000;
        case MII_STAT1000:
            return vsc8514_an_done(r) ? VSC8514_STAT1000 : 0;
        case MII_EXTSTAT:
            return VSC8514_ESTATUS;
        case MMD_CTRL:
            return r->mmd_ctrl;
        case MMD_DATA:
            return vsc8514_mmd_data(r, false, 0);
        }
        if (reg < 16) {
            return 0;
        }
    }
    if (pg == PG_EXT1 && reg == EXT_PHY_CNTL_4) {
        return (r->port << CNTL_4_ADDR_POS) |
               (r->regs[pg][reg] & ((1u << CNTL_4_ADDR_POS) - 1));
    }
    if (pg == PG_EXT4 && reg == CSR_CNTL_19) {
        return r->regs[pg][reg] | CSR_19_CMD;
    }
    return r->regs[pg][reg];
}

void vsc8514_core_write(VSC8514Regs *r, unsigned reg, uint16_t val)
{
    int pg;

    reg &= 0x1f;
    if (reg == REG_PAGE) {
        r->page = val;
        if (vsc8514_page_index(val) < 0 && !r->page_logged) {
            r->page_logged = true;
            qemu_log_mask(LOG_UNIMP, "vsc8514: port %u: page 0x%04x not "
                          "modelled: reads 0, writes ignored\n", r->port, val);
        }
        return;
    }
    pg = vsc8514_reg_page(r, reg);
    if (pg < 0) {
        return;
    }
    if (pg == PG_STD && reg < 16) {
        switch (reg) {
        case MII_BMCR:
            if (val & MII_BMCR_RESET) {
                vsc8514_reset_std(r);
                return;
            }
            r->bmcr = val & ~MII_BMCR_ANRESTART;
            return;
        case MII_ANAR:
            r->anar = val;
            return;
        case MII_CTRL1000:
            r->ctrl1000 = val;
            return;
        case MMD_CTRL:
            r->mmd_ctrl = val & (0xc000 | MMD_DEVAD_MASK);
            return;
        case MMD_DATA:
            vsc8514_mmd_data(r, true, val);
            return;
        }
        /* HW-VERIFY(board): a write to register 12 on the VSC8514's standard page changes nothing (TI Linux vsc8514_config_host_serdes() reads and writes MSCC_INT_MEM_CNTL, register 12, after vsc8584_micro_assert_reset() has gone back to the standard page: mscc_main.c l.943 and l.1968-1971, so the write lands there and not on the GPIO page); TI: not a TI part; not established in this pass from Microchip's data sheet (not held) what register 12 of the standard page is or does when written; check: Linux on the EVM with the quad-port board, interfaces down: phytool read eth1/0x10/N for N = 0 to 15, phytool write eth1/0x10/12 0, read the sixteen registers again and bring the link up: the same values and a normal link mean the model is right */
        qemu_log_mask(LOG_GUEST_ERROR, "vsc8514: port %u: write 0x%04x to "
                      "read-only register %u ignored\n", r->port, val, reg);
        return;
    }
    r->regs[pg][reg] = val;
    switch (pg) {
    case PG_STD:
        if (reg == EXT_PHY_CNTL_1 || reg == EXT_CNTL_STATUS) {
            return;     /* media mode: copper, all that is modelled */
        }
        break;
    case PG_EXT1:
        if (reg == EXT_PHY_CNTL_4 || reg == ACTIPHY_CNTL) {
            return;
        }
        break;
    case PG_EXT3:
        if (reg == SERDES_PCS_CTRL) {
            return;     /* in-band autonegotiation: stored */
        }
        break;
    case PG_EXT4:
        if (reg == CSR_CNTL_19) {
            if (val & CSR_19_CMD) {
                vsc8514_csr_cmd(r, val);
            }
            return;
        }
        if (reg >= CSR_CNTL_17 && reg <= CSR_CNTL_20) {
            return;
        }
        break;
    case PG_GPIO:
        if (reg == PROC_CMD) {
            r->regs[pg][reg] &= ~(PROC_CMD_NCOMPLETED | PROC_CMD_FAILED);
        } else if (reg == MAC_CFG_FASTLINK) {
            return;     /* the MAC interface: stored */
        }
        break;
    }
    vsc8514_log_unimp(r, pg, reg, val);
}
