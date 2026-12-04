/*
 * Independent CPSW tests: shared definitions.
 *
 * Written from TI's documents only: the
 * J784S4 TRM SPRUJ52E section 12.2.1 (MCU_CPSW0, CPSW_2G) and 12.2.2
 * (CPSW0, CPSW_9G), Table 2-1 (memory map), the register workbook
 * J784S4_Registers_Public_20250808 sheets 70 (CPSW1 / MCU_CPSW0) and 71
 * (cpsw_9xuss_j7am0), 72 (CPSW_PSILSS0), 166 (NAVSS0_CPTS_0), and the
 * interrupt appendix J784S4_Appendix_Public_20250628 sheet 1.  TI's
 * drivers (ti-linux-kernel 11.02.18 am65-cpsw-nuss.c, cpsw_ale.c,
 * davinci_mdio.c, am65-cpts.c) are the third reading where a case fails.
 * The model's sources were never read.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CPSW_INDEP_COMMON_H
#define CPSW_INDEP_COMMON_H

#include "qemu/osdep.h"
#include "libqtest.h"

/* TRM Table 2-1 (SPRUJ52E 2.1): instance bases. */
#define MCU_CPSW0_BASE      0x46000000ULL   /* MCU_CPSW0_NUSS, 2 MB */
#define CPSW1_BASE          0x0C200000ULL   /* CPSW1_NUSS (main CPSW2G) */
#define CPSW9G_BASE         0x0C000000ULL   /* CPSW_9XUSSM0_CPSW_NUSS_VBUSP */
#define MCU_CPSW0_ECC_BASE  0x40709000ULL   /* MCU_CPSW0_ECC */
#define CPSW1_ECC_BASE      0x02A22000ULL   /* CPSW1_ECC */
#define CPSW9G_ECC_BASE     0x02A21000ULL   /* CPSW_9XUSSM0_..._VBUSP_ECC */
#define CPSW_PSILSS0_BASE   0x03404000ULL   /* CPSW_PSILSS0_MMRS */
#define NAVSS0_CPTS_BASE    0x310D0000ULL   /* NAVSS0_CPTS (main_cpts) */
#define GICD_BASE           0x01800000ULL   /* COMPUTE_CLUSTERHP0_GIC_DISTRIBUTOR */

/*
 * Appendix sheet 1 (interrupt inputs of COMPUTE_CLUSTER0_GIC500SS):
 * SPI_IN_n is GIC INTID n (UART0 is SPI_IN_224 = Linux GIC_SPI 192).
 * QEMU's GICv3 numbers its gpio inputs from the first SPI, INTID 32.
 */
#define GIC_IN(intid)       ((intid) - 32)
#define MCU_CPSW0_STAT_INTID 888
#define MCU_CPSW0_MDIO_INTID 889
#define MCU_CPSW0_EVNT_INTID 890
#define CPSW9G_STAT_INTID    46
#define CPSW9G_MDIO_INTID    47
#define CPSW9G_EVNT_INTID    48
#define CPSW1_STAT_INTID     51
#define CPSW1_MDIO_INTID     52
#define CPSW1_EVNT_INTID     53

/* Workbook sheets 70/71: sub-block offsets inside a CPSW_NUSS. */
#define NUSS_IDVER          0x0000
#define NUSS_CONTROL        0x000C
#define MDIO_OFF            0x0F00
#define INTD_OFF            0x1000
#define NU_OFF              0x20000         /* CPSW_NU switch core */
#define P0_OFF              0x21000         /* CPPI host port 0 */
#define PN_OFF(n)           (0x22000 + 0x1000 * ((n) - 1)) /* port n >= 1 */
#define STAT_OFF(p)         (0x3A000 + 0x200 * (p)) /* TRM 12.2.1.2.6.18 */
#define CPTS_OFF            0x3D000
#define ALE_OFF             0x3E000

/* MDIO (sheet 70/71 rows MDIO_*; TRM 12.2.2.3.9, 12.2.2.4.3) */
#define MDIO_VERSION        0x00
#define MDIO_CONTROL        0x04
#define   MDIO_CONTROL_IDLE     (1u << 31)
#define   MDIO_CONTROL_ENABLE   (1u << 30)
#define   MDIO_CONTROL_PREAMBLE (1u << 20)
#define MDIO_ALIVE          0x08
#define MDIO_LINK           0x0C
#define MDIO_LINK_INT_RAW   0x10
#define MDIO_LINK_INT_MASKED 0x14
#define MDIO_LINK_INT_MASK_SET 0x18
#define MDIO_LINK_INT_MASK_CLR 0x1C
#define MDIO_USER_INT_RAW   0x20
#define MDIO_USER_INT_MASKED 0x24
#define MDIO_USER_INT_MASK_SET 0x28
#define MDIO_USER_INT_MASK_CLR 0x2C
#define MDIO_MANUAL_IF      0x30
#define   MANUAL_MDCLK_O        (1u << 2)
#define   MANUAL_OE             (1u << 1)
#define   MANUAL_PIN            (1u << 0)
#define MDIO_POLL           0x34
#define   POLL_MANUALMODE       (1u << 31)
#define   POLL_STATECHANGEMODE  (1u << 30)
#define MDIO_POLL_EN        0x38
#define MDIO_CLAUS45        0x3C
#define MDIO_USER_ADDR0     0x40
#define MDIO_USER_ADDR1     0x44
#define MDIO_USER_ACCESS(k) (0x80 + 8 * (k))
#define   UA_GO                 (1u << 31)
#define   UA_WRITE              (1u << 30)
#define   UA_ACK                (1u << 29)
#define   UA_REGADR(r)          (((r) & 0x1f) << 21)
#define   UA_PHYADR(p)          (((p) & 0x1f) << 16)
#define MDIO_USER_PHY_SEL(k) (0x84 + 8 * (k))
#define   PHYSEL_LINKSEL        (1u << 7)
#define   PHYSEL_LINKINT_EN     (1u << 6)

/* INTD (sheet 71 rows INTD_*) */
#define INTD_REVISION       0x000
#define INTD_EOI            0x010
#define INTD_ENABLE_SET     0x100
#define INTD_ENABLE_CLR     0x300
#define INTD_STATUS         0x500
#define   INTD_EVNT             (1u << 0)
#define   INTD_MDIO             (1u << 1)
#define   INTD_STAT             (1u << 2)

/* CPSW_NU core (offsets from NU_OFF) */
#define NU_ID_VER           0x000
#define NU_CONTROL          0x004
#define   NU_CTL_S_CN_SWITCH    (1u << 0)
#define   NU_CTL_VLAN_AWARE     (1u << 1)
#define   NU_CTL_P0_ENABLE      (1u << 2)
#define   NU_CTL_P0_RX_PAD      (1u << 14)
#define   NU_CTL_P0_TX_CRC_REMOVE (1u << 13)
#define NU_EM_CONTROL       0x010
#define NU_STAT_PORT_EN     0x014
#define NU_PTYPE            0x018
#define NU_SOFT_IDLE        0x01C
#define NU_VLAN_LTYPE       0x050

/* Ethernet port n (offsets from PN_OFF(n)) */
#define PN_CONTROL          0x004
#define PN_MAX_BLKS         0x008
#define PN_BLK_CNT          0x010
#define PN_PORT_VLAN        0x014
#define PN_TX_PRI_MAP       0x018
#define PN_PRI_CTL          0x01C
#define PN_RX_PRI_MAP       0x020
#define PN_RX_MAXLEN        0x024
#define PN_SA_L             0x308
#define PN_SA_H             0x30C
#define PN_TS_CTL           0x310
#define PN_TS_SEQ_LTYPE     0x314
#define PN_TS_VLAN_LTYPE    0x318
#define PN_TS_CTL_LTYPE2    0x31C
#define PN_TS_CTL2          0x320
#define PN_MAC_CONTROL      0x330
#define   MACCTL_FULLDUPLEX     (1u << 0)
#define   MACCTL_LOOPBACK       (1u << 1)
#define   MACCTL_GMII_EN        (1u << 5)
#define   MACCTL_GIG            (1u << 7)
#define   MACCTL_CMD_IDLE       (1u << 11)
#define   MACCTL_EXT_EN         (1u << 18)
#define   MACCTL_RX_CEF_EN      (1u << 22)
#define   MACCTL_RX_CSF_EN      (1u << 23)
#define   MACCTL_RX_CMF_EN      (1u << 24)
#define PN_MAC_STATUS       0x334
#define   MACSTS_IDLE           (1u << 31)
#define   MACSTS_EXT_FULLDUPLEX (1u << 3)
#define   MACSTS_EXT_GIG        (1u << 4)
#define PN_MAC_SOFT_RESET   0x338
#define PN_MAC_EMCONTROL    0x3A0

/* CPTS (offsets from CPTS_OFF) */
#define CPTS_IDVER          0x00
#define CPTS_CONTROL        0x04
#define   CPTS_EN               (1u << 0)
#define   CPTS_INT_TEST         (1u << 1)
#define   CPTS_COMP_POLARITY    (1u << 2)
#define   CPTS_MODE64           (1u << 5)
#define   CPTS_COMP_TOG         (1u << 6)
#define   CPTS_HW_PUSH_EN(n)    (1u << (7 + (n)))   /* n = 1..8 */
#define CPTS_RFTCLK_SEL     0x08
#define CPTS_TS_PUSH        0x0C
#define CPTS_TS_LOAD_VAL    0x10
#define CPTS_TS_LOAD_EN     0x14
#define CPTS_TS_COMP_VAL    0x18
#define CPTS_TS_COMP_LEN    0x1C
#define CPTS_INTSTAT_RAW    0x20
#define CPTS_INTSTAT_MASKED 0x24
#define CPTS_INT_ENABLE     0x28
#define CPTS_TS_COMP_NUDGE  0x2C
#define CPTS_EVENT_POP      0x30
#define CPTS_EVENT_0        0x34
#define CPTS_EVENT_1        0x38
#define CPTS_EVENT_2        0x3C
#define CPTS_EVENT_3        0x40
#define CPTS_TS_LOAD_HIGH   0x44
#define CPTS_TS_COMP_HIGH   0x48
#define CPTS_TS_ADD_VAL     0x4C
#define CPTS_TS_PPM_LOW     0x50
#define CPTS_TS_PPM_HIGH    0x54
#define CPTS_TS_NUDGE_VAL   0x58
#define CPTS_GENF(n)        (0xE0 + 0x20 * (n))
#define   GENF_COMP_LOW         0x00
#define   GENF_COMP_HIGH        0x04
#define   GENF_CONTROL          0x08
#define   GENF_LENGTH           0x0C
#define   GENF_PPM_LOW          0x10
#define   GENF_PPM_HIGH         0x14
#define   GENF_NUDGE            0x18
/* EVENT_1 fields */
#define EV1_TYPE(v)         (((v) >> 20) & 0xf)
#define EV1_PORT(v)         (((v) >> 24) & 0x1f)
#define EV1_MSGTYPE(v)      (((v) >> 16) & 0xf)
#define EV1_SEQID(v)        ((v) & 0xffff)
/*
 * Event types, in the order TRM 12.2.2.3.7.13 lists them (push,
 * rollover, half rollover, hardware push, Ethernet receive, Ethernet
 * transmit, compare, host transmit); the codes 0..7 are the order (third
 * reading: am65-cpts.c AM65_CPTS_EV_PUSH .. AM65_CPTS_EV_HOST).
 */
enum { EV_PUSH = 0, EV_ROLL, EV_HALF, EV_HW, EV_RX, EV_TX, EV_COMP, EV_HOST };

/* ALE (offsets from ALE_OFF), sheet 71 rows CPSW_NU_ALE_* */
#define ALE_MOD_VER         0x000
#define ALE_STATUS          0x004
#define ALE_CONTROL         0x008
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
#define   ALE_AGE_OUT_NOW       (1u << 29)
#define   ALE_EN_HOST_UNI_FLOOD (1u << 8)
#define   ALE_LEARN_NO_VLANID   (1u << 7)
#define   ALE_EN_VID0_MODE      (1u << 6)
#define   ALE_EN_OUI_DENY       (1u << 5)
#define   ALE_BYPASS            (1u << 4)
#define   ALE_BCAST_MCAST_CTL   (1u << 3)
#define   ALE_VLAN_AWARE        (1u << 2)
#define   ALE_AUTH_MODE         (1u << 1)
#define   ALE_RATE_LIMIT        (1u << 0)
#define ALE_CTRL2           0x00C
#define ALE_PRESCALE        0x010
#define ALE_AGING_CTRL      0x014
#define ALE_NXT_HDR         0x01C
#define ALE_TBLCTL          0x020
#define   TBLCTL_WRITE          (1u << 31)
#define ALE_TBLW2           0x034
#define ALE_TBLW1           0x038
#define ALE_TBLW0           0x03C
#define ALE_PORTCTL(p)      (0x040 + 4 * (p))
#define   PORTSTATE_DISABLED    0
#define   PORTSTATE_BLOCKED     1
#define   PORTSTATE_LEARN       2
#define   PORTSTATE_FORWARD     3
#define   PORTCTL_DROP_UNTAGGED (1u << 2)
#define   PORTCTL_VID_INGRESS   (1u << 3)
#define   PORTCTL_NO_LEARN      (1u << 4)
#define   PORTCTL_NO_SA_UPDATE  (1u << 5)
#define   PORTCTL_MIRROR_SP     (1u << 7)
#define   PORTCTL_MACONLY       (1u << 11)
#define ALE_UVLAN_MEMBER    0x090
#define ALE_UVLAN_URCAST    0x094
#define ALE_UVLAN_RMCAST    0x098
#define ALE_UVLAN_UNTAG     0x09C
#define ALE_STAT_DIAG       0x0B8
#define ALE_OAM_LB_CTRL     0x0BC
#define ALE_MSK_MUX(i)      (0x0C0 + 4 * (i))
#define ALE_EGRESSOP        0x0FC
#define ALE_POLICECFG(i)    (0x100 + 4 * (i))
#define ALE_POLICETBLCTL    0x120
#define ALE_POLICECONTROL   0x124
#define ALE_POLICETESTCTL   0x128
#define ALE_POLICEHSTAT     0x12C
#define ALE_THREADMAPDEF    0x134
#define ALE_THREADMAPCTL    0x138
#define ALE_THREADMAPVAL    0x13C

/* Statistics (offsets from STAT_OFF(p)), TRM 12.2.2.3.6.19 */
#define ST_RXGOOD           0x000
#define ST_RXBCAST          0x004
#define ST_RXMCAST          0x008
#define ST_RXCRCERR         0x010
#define ST_RXOVERSIZE       0x018
#define ST_RXUNDERSIZE      0x020
#define ST_ALE_DROP         0x028
#define ST_RXOCTETS         0x030
#define ST_TXGOOD           0x034
#define ST_TXBCAST          0x038
#define ST_TXMCAST          0x03C
#define ST_TXOCTETS         0x064
#define ST_OCT64            0x068
#define ST_OCT65_127        0x06C
#define ST_NETOCTETS        0x080
#define ST_PORTMASK_DROP    0x088
#define ST_ALE_VID_INGRESS_DROP 0x094
#define ST_ALE_DA_EQ_SA_DROP 0x098
#define ST_ALE_BLOCK_DROP   0x09C
#define ST_ALE_SECURE_DROP  0x0A0
#define ST_ALE_AUTH_DROP    0x0A4
#define ST_ALE_UNKN_UNI     0x0A8
#define ST_ALE_UNKN_MLT     0x0B0
#define ST_ALE_UNKN_BRD     0x0B8

static inline uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static inline void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

/* Let the machine run a little virtual time (MDIO, CPTS clocks, ...). */
static inline void tick(QTestState *qts, uint64_t ns)
{
    qtest_clock_step(qts, ns);
}

#endif
