/*
 * QTest: the TI K3 CPSW registers that only keep their value in the
 * model (ti-k3-cpsw), on every instance: MCU_CPSW0 (0x46000000) and main
 * CPSW1 (0x0c200000), the CPSW2G layout of the register workbook's sheet
 * 69, and main CPSW0 (CPSW9G, 0x0c000000), sheet 70. Each register's
 * reset value and access as the sheets give them: the writable bits
 * (R/W, W1TC/W1TS) read back what was written, read-only bits keep their
 * reset value, write-1-to-clear bits that are clear stay clear. Plus the
 * two SGMII registers whose writes act (TRM SPRUJ52E 12.2.1.2.9 / sheet
 * 70 CPSGMII_CONTROL, CPSGMII_SOFT_RESET).
 *
 * These registers have no effect the model can show (EEE/LPI, FIFO block
 * and threshold settings, rate shaping, inter-packet gap, back-off test,
 * emulation suspend, SyncE clock selection, the SerDes lane words, the
 * PCS-R test patterns and FEC): docs/j784s4/blocks/cpsw/registers.md grades them partial
 * with that reason; this test is the measurement of what they do keep.
 * The rows are those docs/j784s4/blocks/cpsw/registers.md listed as stub on 2026-12-01
 * (TI reset and write mask columns). Columns: offset, TI reset, TI
 * writable bits, of them write-1-to-clear.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCU_CPSW            0x46000000ULL
#define MAIN_CPSW1          0x0c200000ULL
#define CPSW9G              0x0c000000ULL

#define SS_IDVER            0x00000
#define SGMII(n)            (0x100u * (n))      /* port n's CPSGMII block */
#define SGMII_SOFT_RESET    0x04
#define SGMII_CONTROL       0x10
#define SGMII_ADV_ABILITY   0x18

typedef struct CpswRegCase {
    uint32_t off;
    uint32_t reset;
    uint32_t wmask;
    uint32_t w1c;
} CpswRegCase;

static const CpswRegCase cpsw2g_regs[] = {
    { 0x00004, 0x0, 0xffffffff, 0x0 },          /* SYNCE_COUNT */
    { 0x00008, 0x0, 0x3f, 0x0 },                /* SYNCE_MUX */
    { 0x0000c, 0x0, 0x3, 0x0 },                 /* CONTROL */
    { 0x00010, 0x1, 0x1, 0x0 },                 /* SGMII_MODE */
    { 0x0001c, 0x0, 0x0, 0x0 },                 /* SUBSSYSTEM_STATUS */
    { 0x00f3c, 0x0, 0xffffffff, 0x0 },          /* MDIO_CLAUS45 */
    { 0x00f40, 0x0, 0xffff, 0x0 },              /* MDIO_USER_ADDRn */
    { 0x00f44, 0x0, 0xffff, 0x0 },              /* MDIO_USER_ADDRn */
    { 0x20010, 0x0, 0x3, 0x0 },                 /* NU_EM_CONTROL */
    { 0x20018, 0x0, 0x1ff1f, 0x0 },             /* NU_PTYPE */
    { 0x20020, 0x3001, 0xf00f, 0x0 },           /* NU_THRU_RATE */
    { 0x20024, 0xb, 0x1f, 0x0 },                /* NU_GAP_THRESH */
    { 0x20028, 0x8, 0x7ff, 0x0 },               /* NU_TX_START_WDS */
    { 0x2002c, 0x0, 0xfff, 0x0 },               /* NU_EEE_PRESCALE */
    { 0x20030, 0xffffffff, 0xffffffff, 0x0 },   /* NU_TX_G_OFLOW_THRESH_SET */
    { 0x20034, 0x0, 0xffffffff, 0x0 },          /* NU_TX_G_OFLOW_THRESH_CLR */
    { 0x20038, 0xffffffff, 0xffffffff, 0x0 },   /* NU_TX_G_BUF_THRESH_SET_L */
    { 0x2003c, 0xffffffff, 0xffffffff, 0x0 },   /* NU_TX_G_BUF_THRESH_SET_H */
    { 0x20040, 0x0, 0xffffffff, 0x0 },          /* NU_TX_G_BUF_THRESH_CLR_L */
    { 0x20044, 0x0, 0xffffffff, 0x0 },          /* NU_TX_G_BUF_THRESH_CLR_H */
    { 0x20050, 0x88a88100, 0xffffffff, 0x0 },   /* NU_VLAN_LTYPE */
    { 0x20054, 0x0, 0xff, 0x0 },                /* NU_EST_TS_DOMAIN */
    { 0x21004, 0x0, 0x7c007, 0x0 },             /* P0 CONTROL */
    { 0x21008, 0x0, 0x3fff, 0x0 },              /* P0 FLOW_ID_OFFSET */
    { 0x21010, 0x1, 0x0, 0x0 },                 /* P0 BLK_CNT */
    { 0x21014, 0x0, 0xffff, 0x0 },              /* P0 PORT_VLAN */
    { 0x21018, 0x76543210, 0x77777777, 0x0 },   /* P0 TX_PRI_MAP */
    { 0x2101c, 0x0, 0xff0100, 0x0 },            /* P0 PRI_CTL */
    { 0x21020, 0x76543210, 0x77777777, 0x0 },   /* P0 RX_PRI_MAP */
    { 0x21024, 0x5ee, 0x3fff, 0x0 },            /* P0 RX_MAXLEN */
    { 0x21028, 0x1245678, 0xffffffff, 0x0 },    /* P0 TX_BLKS_PRI */
    { 0x21030, 0x0, 0xffffff, 0x0 },            /* P0 IDLE2LPI */
    { 0x21034, 0x0, 0xffffff, 0x0 },            /* P0 LPI2WAKE */
    { 0x21038, 0x60, 0x0, 0x0 },                /* P0 EEE_STATUS */
    { 0x2103c, 0x0, 0xffffffff, 0x0 },          /* P0 RX_PKTS_PRI */
    { 0x2104c, 0x1000000, 0x3ff00ff, 0x0 },     /* P0 RX_GAP */
    { 0x21050, 0x0, 0x0, 0x0 },                 /* P0 FIFO_STATUS */
    { 0x21120, 0x0, 0x77777777, 0x0 },          /* P0 RX_DSCP_MAP */
    { 0x21140, 0x0, 0xfffffff, 0x0 },           /* P0 PRI_CIR */
    { 0x21160, 0x0, 0xfffffff, 0x0 },           /* P0 PRI_EIR */
    { 0x21180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_D_THRESH_SET_L */
    { 0x21184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_D_THRESH_SET_H */
    { 0x21188, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_THRESH_CLR_L */
    { 0x2118c, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_THRESH_CLR_H */
    { 0x21190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_G_BUF_THRESH_SET_L */
    { 0x21194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_G_BUF_THRESH_SET_H */
    { 0x21198, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_G_BUF_THRESH_CLR_L */
    { 0x2119c, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_G_BUF_THRESH_CLR_H */
    { 0x21320, 0x0, 0xffffffff, 0x0 },          /* P0 HOST_BLKS_PRI */
    { 0x22008, 0x1004, 0xffff, 0x0 },           /* ETH_MAC_PN_MAX_BLKS */
    { 0x22010, 0x1, 0x0, 0x0 },                 /* ETH_MAC_PN_BLK_CNT */
    { 0x22014, 0x0, 0xffff, 0x0 },              /* ETH_MAC_PN_PORT_VLAN */
    { 0x22018, 0x76543210, 0x77777777, 0x0 },   /* ETH_MAC_PN_TX_PRI_MAP */
    { 0x22020, 0x76543210, 0x77777777, 0x0 },   /* ETH_MAC_PN_RX_PRI_MAP */
    { 0x22028, 0x1245678, 0xffffffff, 0x0 },    /* ETH_MAC_PN_TX_BLKS_PRI */
    { 0x2202c, 0x40, 0x1ff, 0x0 },              /* ETH_MAC_PN_RX_FLOW_THRESH */
    { 0x22030, 0x0, 0xffffff, 0x0 },            /* ETH_MAC_PN_IDLE2LPI */
    { 0x22034, 0x0, 0xffffff, 0x0 },            /* ETH_MAC_PN_LPI2WAKE */
    { 0x22038, 0x62, 0x0, 0x0 },                /* ETH_MAC_PN_EEE_STATUS */
    { 0x22120, 0x0, 0x77777777, 0x0 },          /* ETH_MAC_PN_RX_DSCP_MAP */
    { 0x22140, 0x0, 0xfffffff, 0x0 },           /* ETH_MAC_PN_PRI_CIR */
    { 0x22160, 0x0, 0xfffffff, 0x0 },           /* ETH_MAC_PN_PRI_EIR */
    { 0x22180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* ETH_MAC_PN_TX_D_THRESH_SET */
    { 0x22184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* ETH_MAC_PN_TX_D_THRESH_SET */
    { 0x22188, 0x0, 0x1f1f1f1f, 0x0 },          /* ETH_MAC_PN_TX_D_THRESH_CLR */
    { 0x2218c, 0x0, 0x1f1f1f1f, 0x0 },          /* ETH_MAC_PN_TX_D_THRESH_CLR */
    { 0x22190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* ETH_MAC_PN_TX_G_BUF_THRESH */
    { 0x22194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* ETH_MAC_PN_TX_G_BUF_THRESH */
    { 0x22198, 0x0, 0x1f1f1f1f, 0x0 },          /* ETH_MAC_PN_TX_G_BUF_THRESH */
    { 0x2219c, 0x0, 0x1f1f1f1f, 0x0 },          /* ETH_MAC_PN_TX_G_BUF_THRESH */
    { 0x22300, 0x0, 0x1f1f1f1f, 0x0 },          /* ETH_MAC_PN_TX_D_OFLOW_ADDV */
    { 0x22304, 0x0, 0x1f1f1f1f, 0x0 },          /* ETH_MAC_PN_TX_D_OFLOW_ADDV */
    { 0x2233c, 0x0, 0x7fff0000, 0x0 },          /* ETH_MAC_PN_MAC_BOFFTEST */
    { 0x22340, 0x0, 0xffff, 0x0 },              /* ETH_MAC_PN_MAC_RX_PAUSETIM */
    { 0x22350, 0x0, 0xffff, 0x0 },              /* ETH_MAC_PN_MAC_RXN_PAUSETI */
    { 0x223a0, 0x0, 0x3, 0x0 },                 /* ETH_MAC_PN_MAC_EMCONTROL */
    { 0x223a4, 0xc, 0xffff, 0x0 },              /* ETH_MAC_PN_MAC_TX_GAP */
    { 0x223a8, 0x204, 0x0, 0x0 },               /* ETH_MAC_PN_MAC_PORT_CONFIG */
    { 0x3e0c4, 0x0, 0x3, 0x0 },                 /* NU_ALE_I1_ALE_MSK_MUX1_j */
};

static const CpswRegCase cpsw9g_regs[] = {
    { 0x00004, 0x0, 0xffffffff, 0x0 },          /* SYNCE_COUNT */
    { 0x00008, 0x0, 0x3f, 0x0 },                /* SYNCE_MUX */
    { 0x0000c, 0x0, 0x3, 0x0 },                 /* CONTROL */
    { 0x00010, 0xff, 0xff, 0x0 },               /* SGMII_NON_FIBER_MODE */
    { 0x00014, 0x0, 0xff, 0x0 },                /* SERDES_RESET_ISO */
    { 0x0001c, 0x0, 0x0, 0x0 },                 /* SUBSSYSTEM_STATUS */
    { 0x00060, 0x0, 0x3, 0x0 },                 /* QSGMII_CONTROL */
    { 0x00080, 0x3, 0x17, 0x0 },                /* SUBSYSTEM_USXGMIIn_CONTROL */
    { 0x00084, 0x3, 0x17, 0x0 },                /* SUBSYSTEM_USXGMIIn_CONTROL */
    { 0x00f3c, 0x0, 0xffffffff, 0x0 },          /* MDIO_CLAUS45 */
    { 0x00f40, 0x0, 0xffff, 0x0 },              /* MDIO_USER_ADDRn */
    { 0x00f44, 0x0, 0xffff, 0x0 },              /* MDIO_USER_ADDRn */
    { 0x02100, 0x100, 0x1ff, 0x0 },             /* PCSR_PCSR_TX_CTL */
    { 0x02104, 0x0, 0x100, 0x100 },             /* PCSR_PCSR_TX_STATUS */
    { 0x02108, 0x0, 0x1ff, 0x0 },               /* PCSR_PCSR_RX_CTL */
    { 0x02110, 0x0, 0xffffffff, 0x0 },          /* PCSR_PCSR_SEED_A_LO */
    { 0x02114, 0x0, 0x3ffffff, 0x0 },           /* PCSR_PCSR_SEED_A_HI */
    { 0x02118, 0x0, 0xffffffff, 0x0 },          /* PCSR_PCSR_SEED_B_LO */
    { 0x0211c, 0x0, 0x3ffffff, 0x0 },           /* PCSR_PCSR_SEED_B_HI */
    { 0x02120, 0x0, 0x3, 0x0 },                 /* PCSR_PCSR_FEC */
    { 0x02124, 0x0, 0x3, 0x0 },                 /* PCSR_PCSR_CTL */
    { 0x02128, 0x0, 0xffffffff, 0xffffffff },   /* PCSR_PCSR_FEC_CNT */
    { 0x0212c, 0x0, 0x1, 0x1 },                 /* PCSR_PCSR_ERROR_FIFO */
    { 0x20010, 0x0, 0x3, 0x0 },                 /* NU_EM_CONTROL */
    { 0x20018, 0x0, 0x1ff1f, 0x0 },             /* NU_PTYPE */
    { 0x20020, 0x3001, 0xf00f, 0x0 },           /* NU_THRU_RATE */
    { 0x20024, 0xb, 0x1f, 0x0 },                /* NU_GAP_THRESH */
    { 0x20028, 0x8, 0x7ff, 0x0 },               /* NU_TX_START_WDS */
    { 0x2002c, 0x0, 0xfff, 0x0 },               /* NU_EEE_PRESCALE */
    { 0x20030, 0xffffffff, 0xffffffff, 0x0 },   /* NU_TX_G_OFLOW_THRESH_SET */
    { 0x20034, 0x0, 0xffffffff, 0x0 },          /* NU_TX_G_OFLOW_THRESH_CLR */
    { 0x20038, 0xffffffff, 0xffffffff, 0x0 },   /* NU_TX_G_BUF_THRESH_SET_L */
    { 0x2003c, 0xffffffff, 0xffffffff, 0x0 },   /* NU_TX_G_BUF_THRESH_SET_H */
    { 0x20040, 0x0, 0xffffffff, 0x0 },          /* NU_TX_G_BUF_THRESH_CLR_L */
    { 0x20044, 0x0, 0xffffffff, 0x0 },          /* NU_TX_G_BUF_THRESH_CLR_H */
    { 0x20054, 0x0, 0xff, 0x0 },                /* NU_EST_TS_DOMAIN */
    { 0x21004, 0x0, 0x7c007, 0x0 },             /* P0 CONTROL */
    { 0x21008, 0x0, 0x3fff, 0x0 },              /* P0 FLOW_ID_OFFSET */
    { 0x21010, 0x1, 0x0, 0x0 },                 /* P0 BLK_CNT */
    { 0x21014, 0x0, 0xffff, 0x0 },              /* P0 PORT_VLAN */
    { 0x21018, 0x76543210, 0x77777777, 0x0 },   /* P0 TX_PRI_MAP */
    { 0x2101c, 0x0, 0xff0100, 0x0 },            /* P0 PRI_CTL */
    { 0x21020, 0x76543210, 0x77777777, 0x0 },   /* P0 RX_PRI_MAP */
    { 0x21024, 0x5ee, 0x3fff, 0x0 },            /* P0 RX_MAXLEN */
    { 0x21028, 0x1245678, 0xffffffff, 0x0 },    /* P0 TX_BLKS_PRI */
    { 0x21030, 0x0, 0xffffff, 0x0 },            /* P0 IDLE2LPI */
    { 0x21034, 0x0, 0xffffff, 0x0 },            /* P0 LPI2WAKE */
    { 0x21038, 0x60, 0x0, 0x0 },                /* P0 EEE_STATUS */
    { 0x21050, 0x0, 0x0, 0x0 },                 /* P0 FIFO_STATUS */
    { 0x21120, 0x0, 0x77777777, 0x0 },          /* P0 RX_DSCP_MAP */
    { 0x21140, 0x0, 0xfffffff, 0x0 },           /* P0 PRI_CIR */
    { 0x21160, 0x0, 0xfffffff, 0x0 },           /* P0 PRI_EIR */
    { 0x21180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_D_THRESH_SET_L */
    { 0x21184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_D_THRESH_SET_H */
    { 0x21188, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_THRESH_CLR_L */
    { 0x2118c, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_THRESH_CLR_H */
    { 0x21190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_G_BUF_THRESH_SET_L */
    { 0x21194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_G_BUF_THRESH_SET_H */
    { 0x21198, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_G_BUF_THRESH_CLR_L */
    { 0x2119c, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_G_BUF_THRESH_CLR_H */
    { 0x21320, 0x0, 0xffffffff, 0x0 },          /* P0 HOST_BLKS_PRI */
    { 0x22008, 0x1004, 0xffff, 0x0 },           /* P0 MAX_BLKS */
    { 0x22010, 0x1, 0x0, 0x0 },                 /* P0 BLK_CNT */
    { 0x22028, 0x1245678, 0xffffffff, 0x0 },    /* P0 TX_BLKS_PRI */
    { 0x22030, 0x0, 0xffffff, 0x0 },            /* P0 IDLE2LPI */
    { 0x22034, 0x0, 0xffffff, 0x0 },            /* P0 LPI2WAKE */
    { 0x22038, 0x62, 0x0, 0x0 },                /* P0 EEE_STATUS */
    { 0x22140, 0x0, 0xfffffff, 0x0 },           /* P0 PRI_CIR */
    { 0x22160, 0x0, 0xfffffff, 0x0 },           /* P0 PRI_EIR */
    { 0x22180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_D_THRESH_SET_L */
    { 0x22184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_D_THRESH_SET_H */
    { 0x22188, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_THRESH_CLR_L */
    { 0x2218c, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_THRESH_CLR_H */
    { 0x22190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_G_BUF_THRESH_SET_L */
    { 0x22194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P0 TX_G_BUF_THRESH_SET_H */
    { 0x22198, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_G_BUF_THRESH_CLR_L */
    { 0x2219c, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_G_BUF_THRESH_CLR_H */
    { 0x22300, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_OFLOW_ADDVAL_L */
    { 0x22304, 0x0, 0x1f1f1f1f, 0x0 },          /* P0 TX_D_OFLOW_ADDVAL_H */
    { 0x2233c, 0x0, 0x7fff0000, 0x0 },          /* P0 MAC_BOFFTEST */
    { 0x22340, 0x0, 0xffff, 0x0 },              /* P0 MAC_RX_PAUSETIMER */
    { 0x22350, 0x0, 0xffff, 0x0 },              /* P0 MAC_RXN_PAUSETIMER */
    { 0x223a0, 0x0, 0x3, 0x0 },                 /* P0 MAC_EMCONTROL */
    { 0x223a4, 0xc, 0xffff, 0x0 },              /* P0 MAC_TX_GAP */
    { 0x223a8, 0x310, 0x0, 0x0 },               /* P0 MAC_PORT_CONFIG */
    { 0x23008, 0x1004, 0xffff, 0x0 },           /* P1 MAX_BLKS */
    { 0x23010, 0x1, 0x0, 0x0 },                 /* P1 BLK_CNT */
    { 0x23028, 0x1245678, 0xffffffff, 0x0 },    /* P1 TX_BLKS_PRI */
    { 0x23030, 0x0, 0xffffff, 0x0 },            /* P1 IDLE2LPI */
    { 0x23034, 0x0, 0xffffff, 0x0 },            /* P1 LPI2WAKE */
    { 0x23038, 0x62, 0x0, 0x0 },                /* P1 EEE_STATUS */
    { 0x23140, 0x0, 0xfffffff, 0x0 },           /* P1 PRI_CIR */
    { 0x23160, 0x0, 0xfffffff, 0x0 },           /* P1 PRI_EIR */
    { 0x23180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P1 TX_D_THRESH_SET_L */
    { 0x23184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P1 TX_D_THRESH_SET_H */
    { 0x23188, 0x0, 0x1f1f1f1f, 0x0 },          /* P1 TX_D_THRESH_CLR_L */
    { 0x2318c, 0x0, 0x1f1f1f1f, 0x0 },          /* P1 TX_D_THRESH_CLR_H */
    { 0x23190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P1 TX_G_BUF_THRESH_SET_L */
    { 0x23194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P1 TX_G_BUF_THRESH_SET_H */
    { 0x23198, 0x0, 0x1f1f1f1f, 0x0 },          /* P1 TX_G_BUF_THRESH_CLR_L */
    { 0x2319c, 0x0, 0x1f1f1f1f, 0x0 },          /* P1 TX_G_BUF_THRESH_CLR_H */
    { 0x23300, 0x0, 0x1f1f1f1f, 0x0 },          /* P1 TX_D_OFLOW_ADDVAL_L */
    { 0x23304, 0x0, 0x1f1f1f1f, 0x0 },          /* P1 TX_D_OFLOW_ADDVAL_H */
    { 0x2333c, 0x0, 0x7fff0000, 0x0 },          /* P1 MAC_BOFFTEST */
    { 0x23340, 0x0, 0xffff, 0x0 },              /* P1 MAC_RX_PAUSETIMER */
    { 0x23350, 0x0, 0xffff, 0x0 },              /* P1 MAC_RXN_PAUSETIMER */
    { 0x233a0, 0x0, 0x3, 0x0 },                 /* P1 MAC_EMCONTROL */
    { 0x233a4, 0xc, 0xffff, 0x0 },              /* P1 MAC_TX_GAP */
    { 0x233a8, 0x310, 0x0, 0x0 },               /* P1 MAC_PORT_CONFIG */
    { 0x24008, 0x1004, 0xffff, 0x0 },           /* P2 MAX_BLKS */
    { 0x24010, 0x1, 0x0, 0x0 },                 /* P2 BLK_CNT */
    { 0x24028, 0x1245678, 0xffffffff, 0x0 },    /* P2 TX_BLKS_PRI */
    { 0x24030, 0x0, 0xffffff, 0x0 },            /* P2 IDLE2LPI */
    { 0x24034, 0x0, 0xffffff, 0x0 },            /* P2 LPI2WAKE */
    { 0x24038, 0x62, 0x0, 0x0 },                /* P2 EEE_STATUS */
    { 0x24140, 0x0, 0xfffffff, 0x0 },           /* P2 PRI_CIR */
    { 0x24160, 0x0, 0xfffffff, 0x0 },           /* P2 PRI_EIR */
    { 0x24180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P2 TX_D_THRESH_SET_L */
    { 0x24184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P2 TX_D_THRESH_SET_H */
    { 0x24188, 0x0, 0x1f1f1f1f, 0x0 },          /* P2 TX_D_THRESH_CLR_L */
    { 0x2418c, 0x0, 0x1f1f1f1f, 0x0 },          /* P2 TX_D_THRESH_CLR_H */
    { 0x24190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P2 TX_G_BUF_THRESH_SET_L */
    { 0x24194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P2 TX_G_BUF_THRESH_SET_H */
    { 0x24198, 0x0, 0x1f1f1f1f, 0x0 },          /* P2 TX_G_BUF_THRESH_CLR_L */
    { 0x2419c, 0x0, 0x1f1f1f1f, 0x0 },          /* P2 TX_G_BUF_THRESH_CLR_H */
    { 0x24300, 0x0, 0x1f1f1f1f, 0x0 },          /* P2 TX_D_OFLOW_ADDVAL_L */
    { 0x24304, 0x0, 0x1f1f1f1f, 0x0 },          /* P2 TX_D_OFLOW_ADDVAL_H */
    { 0x2433c, 0x0, 0x7fff0000, 0x0 },          /* P2 MAC_BOFFTEST */
    { 0x24340, 0x0, 0xffff, 0x0 },              /* P2 MAC_RX_PAUSETIMER */
    { 0x24350, 0x0, 0xffff, 0x0 },              /* P2 MAC_RXN_PAUSETIMER */
    { 0x243a0, 0x0, 0x3, 0x0 },                 /* P2 MAC_EMCONTROL */
    { 0x243a4, 0xc, 0xffff, 0x0 },              /* P2 MAC_TX_GAP */
    { 0x243a8, 0x208, 0x0, 0x0 },               /* P2 MAC_PORT_CONFIG */
    { 0x25008, 0x1004, 0xffff, 0x0 },           /* P3 MAX_BLKS */
    { 0x25010, 0x1, 0x0, 0x0 },                 /* P3 BLK_CNT */
    { 0x25028, 0x1245678, 0xffffffff, 0x0 },    /* P3 TX_BLKS_PRI */
    { 0x25030, 0x0, 0xffffff, 0x0 },            /* P3 IDLE2LPI */
    { 0x25034, 0x0, 0xffffff, 0x0 },            /* P3 LPI2WAKE */
    { 0x25038, 0x62, 0x0, 0x0 },                /* P3 EEE_STATUS */
    { 0x25140, 0x0, 0xfffffff, 0x0 },           /* P3 PRI_CIR */
    { 0x25160, 0x0, 0xfffffff, 0x0 },           /* P3 PRI_EIR */
    { 0x25180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P3 TX_D_THRESH_SET_L */
    { 0x25184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P3 TX_D_THRESH_SET_H */
    { 0x25188, 0x0, 0x1f1f1f1f, 0x0 },          /* P3 TX_D_THRESH_CLR_L */
    { 0x2518c, 0x0, 0x1f1f1f1f, 0x0 },          /* P3 TX_D_THRESH_CLR_H */
    { 0x25190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P3 TX_G_BUF_THRESH_SET_L */
    { 0x25194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P3 TX_G_BUF_THRESH_SET_H */
    { 0x25198, 0x0, 0x1f1f1f1f, 0x0 },          /* P3 TX_G_BUF_THRESH_CLR_L */
    { 0x2519c, 0x0, 0x1f1f1f1f, 0x0 },          /* P3 TX_G_BUF_THRESH_CLR_H */
    { 0x25300, 0x0, 0x1f1f1f1f, 0x0 },          /* P3 TX_D_OFLOW_ADDVAL_L */
    { 0x25304, 0x0, 0x1f1f1f1f, 0x0 },          /* P3 TX_D_OFLOW_ADDVAL_H */
    { 0x2533c, 0x0, 0x7fff0000, 0x0 },          /* P3 MAC_BOFFTEST */
    { 0x25340, 0x0, 0xffff, 0x0 },              /* P3 MAC_RX_PAUSETIMER */
    { 0x25350, 0x0, 0xffff, 0x0 },              /* P3 MAC_RXN_PAUSETIMER */
    { 0x253a0, 0x0, 0x3, 0x0 },                 /* P3 MAC_EMCONTROL */
    { 0x253a4, 0xc, 0xffff, 0x0 },              /* P3 MAC_TX_GAP */
    { 0x253a8, 0x208, 0x0, 0x0 },               /* P3 MAC_PORT_CONFIG */
    { 0x26008, 0x1004, 0xffff, 0x0 },           /* P4 MAX_BLKS */
    { 0x26010, 0x1, 0x0, 0x0 },                 /* P4 BLK_CNT */
    { 0x26028, 0x1245678, 0xffffffff, 0x0 },    /* P4 TX_BLKS_PRI */
    { 0x26030, 0x0, 0xffffff, 0x0 },            /* P4 IDLE2LPI */
    { 0x26034, 0x0, 0xffffff, 0x0 },            /* P4 LPI2WAKE */
    { 0x26038, 0x62, 0x0, 0x0 },                /* P4 EEE_STATUS */
    { 0x26140, 0x0, 0xfffffff, 0x0 },           /* P4 PRI_CIR */
    { 0x26160, 0x0, 0xfffffff, 0x0 },           /* P4 PRI_EIR */
    { 0x26180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P4 TX_D_THRESH_SET_L */
    { 0x26184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P4 TX_D_THRESH_SET_H */
    { 0x26188, 0x0, 0x1f1f1f1f, 0x0 },          /* P4 TX_D_THRESH_CLR_L */
    { 0x2618c, 0x0, 0x1f1f1f1f, 0x0 },          /* P4 TX_D_THRESH_CLR_H */
    { 0x26190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P4 TX_G_BUF_THRESH_SET_L */
    { 0x26194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P4 TX_G_BUF_THRESH_SET_H */
    { 0x26198, 0x0, 0x1f1f1f1f, 0x0 },          /* P4 TX_G_BUF_THRESH_CLR_L */
    { 0x2619c, 0x0, 0x1f1f1f1f, 0x0 },          /* P4 TX_G_BUF_THRESH_CLR_H */
    { 0x26300, 0x0, 0x1f1f1f1f, 0x0 },          /* P4 TX_D_OFLOW_ADDVAL_L */
    { 0x26304, 0x0, 0x1f1f1f1f, 0x0 },          /* P4 TX_D_OFLOW_ADDVAL_H */
    { 0x2633c, 0x0, 0x7fff0000, 0x0 },          /* P4 MAC_BOFFTEST */
    { 0x26340, 0x0, 0xffff, 0x0 },              /* P4 MAC_RX_PAUSETIMER */
    { 0x26350, 0x0, 0xffff, 0x0 },              /* P4 MAC_RXN_PAUSETIMER */
    { 0x263a0, 0x0, 0x3, 0x0 },                 /* P4 MAC_EMCONTROL */
    { 0x263a4, 0xc, 0xffff, 0x0 },              /* P4 MAC_TX_GAP */
    { 0x263a8, 0x208, 0x0, 0x0 },               /* P4 MAC_PORT_CONFIG */
    { 0x27008, 0x1004, 0xffff, 0x0 },           /* P5 MAX_BLKS */
    { 0x27010, 0x1, 0x0, 0x0 },                 /* P5 BLK_CNT */
    { 0x27028, 0x1245678, 0xffffffff, 0x0 },    /* P5 TX_BLKS_PRI */
    { 0x27030, 0x0, 0xffffff, 0x0 },            /* P5 IDLE2LPI */
    { 0x27034, 0x0, 0xffffff, 0x0 },            /* P5 LPI2WAKE */
    { 0x27038, 0x62, 0x0, 0x0 },                /* P5 EEE_STATUS */
    { 0x27140, 0x0, 0xfffffff, 0x0 },           /* P5 PRI_CIR */
    { 0x27160, 0x0, 0xfffffff, 0x0 },           /* P5 PRI_EIR */
    { 0x27180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P5 TX_D_THRESH_SET_L */
    { 0x27184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P5 TX_D_THRESH_SET_H */
    { 0x27188, 0x0, 0x1f1f1f1f, 0x0 },          /* P5 TX_D_THRESH_CLR_L */
    { 0x2718c, 0x0, 0x1f1f1f1f, 0x0 },          /* P5 TX_D_THRESH_CLR_H */
    { 0x27190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P5 TX_G_BUF_THRESH_SET_L */
    { 0x27194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P5 TX_G_BUF_THRESH_SET_H */
    { 0x27198, 0x0, 0x1f1f1f1f, 0x0 },          /* P5 TX_G_BUF_THRESH_CLR_L */
    { 0x2719c, 0x0, 0x1f1f1f1f, 0x0 },          /* P5 TX_G_BUF_THRESH_CLR_H */
    { 0x27300, 0x0, 0x1f1f1f1f, 0x0 },          /* P5 TX_D_OFLOW_ADDVAL_L */
    { 0x27304, 0x0, 0x1f1f1f1f, 0x0 },          /* P5 TX_D_OFLOW_ADDVAL_H */
    { 0x2733c, 0x0, 0x7fff0000, 0x0 },          /* P5 MAC_BOFFTEST */
    { 0x27340, 0x0, 0xffff, 0x0 },              /* P5 MAC_RX_PAUSETIMER */
    { 0x27350, 0x0, 0xffff, 0x0 },              /* P5 MAC_RXN_PAUSETIMER */
    { 0x273a0, 0x0, 0x3, 0x0 },                 /* P5 MAC_EMCONTROL */
    { 0x273a4, 0xc, 0xffff, 0x0 },              /* P5 MAC_TX_GAP */
    { 0x273a8, 0x208, 0x0, 0x0 },               /* P5 MAC_PORT_CONFIG */
    { 0x28008, 0x1004, 0xffff, 0x0 },           /* P6 MAX_BLKS */
    { 0x28010, 0x1, 0x0, 0x0 },                 /* P6 BLK_CNT */
    { 0x28028, 0x1245678, 0xffffffff, 0x0 },    /* P6 TX_BLKS_PRI */
    { 0x28030, 0x0, 0xffffff, 0x0 },            /* P6 IDLE2LPI */
    { 0x28034, 0x0, 0xffffff, 0x0 },            /* P6 LPI2WAKE */
    { 0x28038, 0x62, 0x0, 0x0 },                /* P6 EEE_STATUS */
    { 0x28140, 0x0, 0xfffffff, 0x0 },           /* P6 PRI_CIR */
    { 0x28160, 0x0, 0xfffffff, 0x0 },           /* P6 PRI_EIR */
    { 0x28180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P6 TX_D_THRESH_SET_L */
    { 0x28184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P6 TX_D_THRESH_SET_H */
    { 0x28188, 0x0, 0x1f1f1f1f, 0x0 },          /* P6 TX_D_THRESH_CLR_L */
    { 0x2818c, 0x0, 0x1f1f1f1f, 0x0 },          /* P6 TX_D_THRESH_CLR_H */
    { 0x28190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P6 TX_G_BUF_THRESH_SET_L */
    { 0x28194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P6 TX_G_BUF_THRESH_SET_H */
    { 0x28198, 0x0, 0x1f1f1f1f, 0x0 },          /* P6 TX_G_BUF_THRESH_CLR_L */
    { 0x2819c, 0x0, 0x1f1f1f1f, 0x0 },          /* P6 TX_G_BUF_THRESH_CLR_H */
    { 0x28300, 0x0, 0x1f1f1f1f, 0x0 },          /* P6 TX_D_OFLOW_ADDVAL_L */
    { 0x28304, 0x0, 0x1f1f1f1f, 0x0 },          /* P6 TX_D_OFLOW_ADDVAL_H */
    { 0x2833c, 0x0, 0x7fff0000, 0x0 },          /* P6 MAC_BOFFTEST */
    { 0x28340, 0x0, 0xffff, 0x0 },              /* P6 MAC_RX_PAUSETIMER */
    { 0x28350, 0x0, 0xffff, 0x0 },              /* P6 MAC_RXN_PAUSETIMER */
    { 0x283a0, 0x0, 0x3, 0x0 },                 /* P6 MAC_EMCONTROL */
    { 0x283a4, 0xc, 0xffff, 0x0 },              /* P6 MAC_TX_GAP */
    { 0x283a8, 0x208, 0x0, 0x0 },               /* P6 MAC_PORT_CONFIG */
    { 0x29008, 0x1004, 0xffff, 0x0 },           /* P7 MAX_BLKS */
    { 0x29010, 0x1, 0x0, 0x0 },                 /* P7 BLK_CNT */
    { 0x29028, 0x1245678, 0xffffffff, 0x0 },    /* P7 TX_BLKS_PRI */
    { 0x29030, 0x0, 0xffffff, 0x0 },            /* P7 IDLE2LPI */
    { 0x29034, 0x0, 0xffffff, 0x0 },            /* P7 LPI2WAKE */
    { 0x29038, 0x62, 0x0, 0x0 },                /* P7 EEE_STATUS */
    { 0x29140, 0x0, 0xfffffff, 0x0 },           /* P7 PRI_CIR */
    { 0x29160, 0x0, 0xfffffff, 0x0 },           /* P7 PRI_EIR */
    { 0x29180, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P7 TX_D_THRESH_SET_L */
    { 0x29184, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P7 TX_D_THRESH_SET_H */
    { 0x29188, 0x0, 0x1f1f1f1f, 0x0 },          /* P7 TX_D_THRESH_CLR_L */
    { 0x2918c, 0x0, 0x1f1f1f1f, 0x0 },          /* P7 TX_D_THRESH_CLR_H */
    { 0x29190, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P7 TX_G_BUF_THRESH_SET_L */
    { 0x29194, 0x1f1f1f1f, 0x1f1f1f1f, 0x0 },   /* P7 TX_G_BUF_THRESH_SET_H */
    { 0x29198, 0x0, 0x1f1f1f1f, 0x0 },          /* P7 TX_G_BUF_THRESH_CLR_L */
    { 0x2919c, 0x0, 0x1f1f1f1f, 0x0 },          /* P7 TX_G_BUF_THRESH_CLR_H */
    { 0x29300, 0x0, 0x1f1f1f1f, 0x0 },          /* P7 TX_D_OFLOW_ADDVAL_L */
    { 0x29304, 0x0, 0x1f1f1f1f, 0x0 },          /* P7 TX_D_OFLOW_ADDVAL_H */
    { 0x2933c, 0x0, 0x7fff0000, 0x0 },          /* P7 MAC_BOFFTEST */
    { 0x29340, 0x0, 0xffff, 0x0 },              /* P7 MAC_RX_PAUSETIMER */
    { 0x29350, 0x0, 0xffff, 0x0 },              /* P7 MAC_RXN_PAUSETIMER */
    { 0x293a0, 0x0, 0x3, 0x0 },                 /* P7 MAC_EMCONTROL */
    { 0x293a4, 0xc, 0xffff, 0x0 },              /* P7 MAC_TX_GAP */
    { 0x293a8, 0x208, 0x0, 0x0 },               /* P7 MAC_PORT_CONFIG */
};

static const CpswRegCase cpsw2g_sgmii_regs[] = {
    { 0x00018, 0x0, 0xffff, 0x0 },              /* CPSGMII_MR_ADV_ABILITY */
    { 0x0001c, 0x0, 0xffff, 0x0 },              /* CPSGMII_MR_NP_TX */
    { 0x00024, 0x0, 0x0, 0x0 },                 /* CPSGMII_MR_LP_NP_RX */
    { 0x00030, 0x0, 0xffffffff, 0x0 },          /* CPSGMII_TX_CFG */
    { 0x00034, 0x0, 0xffffffff, 0x0 },          /* CPSGMII_RX_CFG */
    { 0x00038, 0x0, 0xffffffff, 0x0 },          /* CPSGMII_AUX_CFG */
    { 0x00040, 0x0, 0x1, 0x0 },                 /* CPSGMII_DIAG_CLEAR */
    { 0x00044, 0x0, 0x73, 0x0 },                /* CPSGMII_DIAG_CONTROL */
    { 0x00048, 0x0, 0x0, 0x0 },                 /* CPSGMII_DIAG_STATUS */
};

static const CpswRegCase cpsw9g_sgmii_regs[] = {
    { 0x00018, 0x0, 0xffff, 0x0 },              /* CPSGMII_MR_ADV_ABILITY */
    { 0x0001c, 0x0, 0xffff, 0x0 },              /* CPSGMII_MR_NP_TX */
    { 0x00024, 0x0, 0x0, 0x0 },                 /* CPSGMII_MR_LP_NP_RX */
    { 0x00040, 0x0, 0x1, 0x0 },                 /* CPSGMII_DIAG_CLEAR */
    { 0x00044, 0x0, 0x73, 0x0 },                /* CPSGMII_DIAG_CONTROL */
    { 0x00048, 0x0, 0x0, 0x0 },                 /* CPSGMII_DIAG_STATUS */
};

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm -nic user,id=mcunet "
                      "-nic user,id=mainnet");
}

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t v)
{
    qtest_writel(qts, base + off, v);
}

/*
 * Reset value; all ones written: the writable bits that are not
 * write-1-to-clear read 1, the others keep their reset value (a W1C bit
 * that was clear stays clear); zero written: the read-only bits' reset
 * value; then the reset value back.
 */
static void check_regs(QTestState *qts, const char *what, uint64_t base,
                       const CpswRegCase *t, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint32_t ro = t[i].reset & ~t[i].wmask;

        g_test_message("%s 0x%05x", what, t[i].off);
        g_assert_cmphex(rd(qts, base, t[i].off), ==, t[i].reset);
        wr(qts, base, t[i].off, 0xffffffff);
        g_assert_cmphex(rd(qts, base, t[i].off), ==,
                        ro | (t[i].wmask & ~t[i].w1c));
        wr(qts, base, t[i].off, 0);
        g_assert_cmphex(rd(qts, base, t[i].off), ==, ro);
        wr(qts, base, t[i].off, t[i].reset);
        g_assert_cmphex(rd(qts, base, t[i].off), ==, t[i].reset);
    }
}

static bool have_cpsw(QTestState *qts, uint64_t base)
{
    return rd(qts, base, SS_IDVER) != 0;
}

static void test_cpsw2g(void)
{
    static const struct {
        const char *name;
        uint64_t base;
    } inst[] = {
        { "mcu_cpsw0", MCU_CPSW },
        { "main_cpsw1", MAIN_CPSW1 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        if (!have_cpsw(qts, inst[i].base)) {
            g_test_message("%s: not on this machine", inst[i].name);
            continue;
        }
        check_regs(qts, inst[i].name, inst[i].base, cpsw2g_regs,
                   ARRAY_SIZE(cpsw2g_regs));
        check_regs(qts, inst[i].name, inst[i].base + SGMII(1),
                   cpsw2g_sgmii_regs, ARRAY_SIZE(cpsw2g_sgmii_regs));
    }
    qtest_quit(qts);
}

static void test_cpsw9g(void)
{
    QTestState *qts = start();

    check_regs(qts, "cpsw9g", CPSW9G, cpsw9g_regs, ARRAY_SIZE(cpsw9g_regs));
    for (unsigned n = 1; n <= 8; n++) {
        check_regs(qts, "cpsw9g sgmii", CPSW9G + SGMII(n), cpsw9g_sgmii_regs,
                   ARRAY_SIZE(cpsw9g_sgmii_regs));
    }
    qtest_quit(qts);
}

/*
 * CPSGMII_CONTROL MR_AN_RESTART (bit 1) is done at once and reads 0;
 * CPSGMII_SOFT_RESET SOFT_RESET / RT_SOFT_RESET put the block back to its
 * reset values, the reset itself done at once (reads 0).
 */
static void check_sgmii_resets(QTestState *qts, uint64_t b)
{
    g_assert_cmphex(rd(qts, b, SGMII_CONTROL), ==, 0);
    wr(qts, b, SGMII_CONTROL, 0x7f);
    g_assert_cmphex(rd(qts, b, SGMII_CONTROL), ==, 0x7d);
    wr(qts, b, SGMII_ADV_ABILITY, 0x1234);
    g_assert_cmphex(rd(qts, b, SGMII_SOFT_RESET), ==, 0);
    wr(qts, b, SGMII_SOFT_RESET, 1);
    g_assert_cmphex(rd(qts, b, SGMII_SOFT_RESET), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII_CONTROL), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII_ADV_ABILITY), ==, 0);
    wr(qts, b, SGMII_CONTROL, 1);
    wr(qts, b, SGMII_SOFT_RESET, 2);
    g_assert_cmphex(rd(qts, b, SGMII_SOFT_RESET), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII_CONTROL), ==, 0);
}

static void test_sgmii_resets(void)
{
    QTestState *qts = start();

    if (have_cpsw(qts, MCU_CPSW)) {
        check_sgmii_resets(qts, MCU_CPSW + SGMII(1));
    }
    check_sgmii_resets(qts, MAIN_CPSW1 + SGMII(1));
    for (unsigned n = 1; n <= 8; n++) {
        check_sgmii_resets(qts, CPSW9G + SGMII(n));
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw-regs/cpsw2g", test_cpsw2g);
    qtest_add_func("/ti-k3-cpsw-regs/cpsw9g", test_cpsw9g);
    qtest_add_func("/ti-k3-cpsw-regs/sgmii-resets", test_sgmii_resets);
    return g_test_run();
}
