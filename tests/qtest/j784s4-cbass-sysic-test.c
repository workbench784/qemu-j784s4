/*
 * QTest: the J784S4 CBASS initiator-side security controls (_ISC) and QoS
 * maps (_QOS) of MCU_CBASS0, WKUP_CBASS0, CBASS_IPPHY_SAFE0, CBASS_RC0,
 * CBASS_DATADEBUG0 and pulsar0_mem_cbass0: every register of these
 * sheets' _ISC and _QOS regions (TRM SPRUJ52E 3.2 System Interconnect).
 * j784s4-cbass-isc-test covers CBASS_AC_NONSAFE0, CBASS_HC2_0 and the
 * PULSAR1 CBASSes, and the ISC function (Priv-ID, secure and privilege
 * rewriting) for the masters the model gives a Route ID.
 *
 * TI's text: TRM 3.2.3.1 and Figure 3-3 (ISC: per region by address or
 * channel, ENABLE Ah, LOCK, a default region when none matches; the
 * fields PRIV_ID, PASS, SEC, NONSEC, PRIV, NOPRIV), 3.2.1 (QoS: per
 * master and channel MAP ORDERID 7:4 and EPRIORITY 14:12, GRP_MAP1/2
 * ORDERIDx; a register that reads back 0 after a write is not
 * implemented); the register workbook 20250808 sheets 6_MCU_CBASS0,
 * 9_WKUP_CBASS0, 21_CBASS_IPPHY_SAFE0, 22_CBASS_RC0, 14_CBASS_DATADEBUG0
 * and 226_pulsar0_mem_cbass0 (offsets, resets, access types per field):
 * the tables below are those sheets' values, not the model's.
 *
 * - isc-resets: all 351 ISC registers of the 21 endpoints at their
 *   resets (CONTROL PRIV_ID = the endpoint's default Priv-ID, END_L
 *   FFFh, DEF_CONTROL Priv-ID << 8 | 4Ah), the reserved words of each
 *   region reading 0;
 * - isc-access: in every region of every endpoint the R/W fields of
 *   CONTROL (0F3FFF2Fh; DEF 6 read-only 0), START_L, START_H and END_H
 *   (15:0), END_L (31:12; 11:0 read FFFh), DEF_CONTROL (0F3FFF00h R/W,
 *   DEF 1, CH_MODE 0 and ENABLE Ah read-only); LOCK (R/W1TS) freezing
 *   its region and not the next; a system reset back to the resets;
 * - qos: all 47 QoS registers: resets, the R/W mask read back, 0 read
 *   back after writing 0 (TRM 3.2.1's read-back check), offsets with no
 *   register reading 0, a system reset back to the resets;
 * - qos-subword: 8- and 16-bit accesses to the two NAVSS MODSS DMSC_QOS
 *   maps (PROXY0_DST_MAP0, SEC_PROXY0_DST_MAP0) read the addressed bytes
 *   of the 32-bit register and a sub-word write keeps the other bytes
 *   (TI silent: HW-VERIFY(bus) in hw/misc/ti-k3-cbass-qos.c);
 * - isc-dmsc-only: TRM 3.2.3 / 3.2.3.1, the ISCs are configured by the
 *   DMSC only. Every endpoint above lies in firewall 639
 *   (WKUP_SMS0_FWMGR_0) region 6, 0x45800000-0x458FFFFF, TIFS alone:
 *   TIFS (Priv-ID 202, secure) reads the resets and its write lands; the
 *   A72 (Priv-ID 1, non-secure and secure) and the MCU R5F (Priv-ID 96)
 *   are refused (read 0, write dropped, logged in WKUP_SMS0_CBASS_GLB
 *   with Table 3-2 code 3 and the address). qtest's accesses are checked
 *   as the master check-other / other-privid / -secure name (as the
 *   firewall qtests of the other TIFS-only blocks do).
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

#define CTL             0x00
#define START_L         0x10
#define START_H         0x14
#define END_L           0x18
#define END_H           0x1c
#define CTL_RW          0x0f3fff2fu
#define DEF_RW          0x0f3fff00u
#define DEF_FIXED       0x4au           /* DEF 1, ENABLE Ah */
#define LOCK            0x10u

/* The ISC endpoints: base, address regions, default Priv-ID (reset) */
static const struct {
    uint64_t base;
    uint32_t regions;
    uint32_t privid;
} isc[] = {
    { 0x45810000, 4, 0x60 }, /* MCU_CBASS0 MCU R5F CPU0 RMST */
    { 0x45810400, 4, 0x60 }, /* CPU0 WMST */
    { 0x45810800, 4, 0x60 }, /* CPU0 PMST */
    { 0x45811000, 4, 0x61 }, /* CPU1 RMST */
    { 0x45811400, 4, 0x61 }, /* CPU1 WMST */
    { 0x45811800, 4, 0x61 }, /* CPU1 PMST */
    { 0x45813000, 4, 0x98 }, /* MCU_CBASS0 SA3SS CTXCACH_EXT_DMA */
    { 0x45878000, 4, 0xd4 }, /* IPPHY_SAFE0 MAIN R5FSS0 PBDG RMST0 */
    { 0x45878400, 4, 0xd4 }, /* PBDG WMST0 */
    { 0x45878800, 4, 0xd5 }, /* PBDG RMST1 */
    { 0x45878c00, 4, 0xd5 }, /* PBDG WMST1 */
    { 0x45882800, 1, 0x81 }, /* RC0 MMCSD1 EMMCSDSS_RD */
    { 0x45882c00, 1, 0x81 }, /* RC0 MMCSD1 EMMCSDSS_WR */
    { 0x45886000, 1, 0x9a }, /* RC0 compute cluster GIC_MEM_RD_VBUSM */
    { 0x45886400, 1, 0x9a }, /* RC0 GIC_MEM_WR_VBUSM */
    { 0x458a0000, 1, 0xb1 }, /* DATADEBUG0 DEBUGSS VBUSMR */
    { 0x458a0400, 1, 0xb1 }, /* DATADEBUG0 DEBUGSS VBUSMW */
    { 0x458c8000, 4, 0xd4 }, /* pulsar0_mem R5FSS0 CPU0 RMST */
    { 0x458c8400, 4, 0xd4 }, /* CPU0 WMST */
    { 0x458c8800, 4, 0xd5 }, /* CPU1 RMST */
    { 0x458c8c00, 4, 0xd5 }, /* CPU1 WMST */
};

/* The QoS registers: address, reset, R/W mask */
static const struct {
    uint64_t a;
    uint32_t reset, rw;
} qos[] = {
    { 0x45d00100, 0x7000, 0x00007f00 }, /* WKUP TIFS_VBUSP_M MAP0 */
    { 0x45d00500, 0x7000, 0x00007f00 }, /* WKUP HSM_VBUSP_M MAP0 */
    { 0x45d10100, 0x7000, 0x3fff7ff0 }, /* MCU R5F CPU0 RMST MAP0 */
    { 0x45d10500, 0x7000, 0x3fff7ff0 }, /* CPU0 WMST MAP0 */
    { 0x45d10900, 0x7000, 0x00007ff0 }, /* CPU0 PMST MAP0 */
    { 0x45d11100, 0x7000, 0x3fff7ff0 }, /* CPU1 RMST MAP0 */
    { 0x45d11500, 0x7000, 0x3fff7ff0 }, /* CPU1 WMST MAP0 */
    { 0x45d11900, 0x7000, 0x00007ff0 }, /* CPU1 PMST MAP0 */
    { 0x45d13100, 0x7000, 0x00007ff0 }, /* MCU SA3SS CTXCACH MAP0 */
    { 0x45d78100, 0x7000, 0x3fff7ff0 }, /* IPPHY_SAFE PBDG RMST0 MAP0 */
    { 0x45d78500, 0x7000, 0x3fff7ff0 }, /* PBDG WMST0 MAP0 */
    { 0x45d78900, 0x7000, 0x3fff7ff0 }, /* PBDG RMST1 MAP0 */
    { 0x45d78d00, 0x7000, 0x3fff7ff0 }, /* PBDG WMST1 MAP0 */
    { 0x45d82800, 0, 0xffffffff },      /* RC eMMC RD SLV_GRP_0 MAP1 */
    { 0x45d82804, 0, 0xffffffff },      /* SLV_GRP_0 MAP2 */
    { 0x45d82808, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP1 */
    { 0x45d8280c, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP2 */
    { 0x45d82810, 0, 0xffffffff },      /* SLV_GRP_1 MAP1 */
    { 0x45d82814, 0, 0xffffffff },      /* SLV_GRP_1 MAP2 */
    { 0x45d82900, 0x7000, 0x3fff7ff0 }, /* RC eMMC RD MAP0 */
    { 0x45d82c00, 0, 0xffffffff },      /* RC eMMC WR SLV_GRP_0 MAP1 */
    { 0x45d82c04, 0, 0xffffffff },      /* SLV_GRP_0 MAP2 */
    { 0x45d82c08, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP1 */
    { 0x45d82c0c, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP2 */
    { 0x45d82c10, 0, 0xffffffff },      /* SLV_GRP_1 MAP1 */
    { 0x45d82c14, 0, 0xffffffff },      /* SLV_GRP_1 MAP2 */
    { 0x45d82d00, 0x7000, 0x3fff7ff0 }, /* RC eMMC WR MAP0 */
    { 0x45d86000, 0, 0xffffffff },      /* RC GIC_MEM RD SLV_GRP_0 MAP1 */
    { 0x45d86004, 0, 0xffffffff },      /* SLV_GRP_0 MAP2 */
    { 0x45d86008, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP1 */
    { 0x45d8600c, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP2 */
    { 0x45d86010, 0, 0xffffffff },      /* SLV_GRP_1 MAP1 */
    { 0x45d86014, 0, 0xffffffff },      /* SLV_GRP_1 MAP2 */
    { 0x45d86100, 0x7000, 0x00007ff0 }, /* RC GIC_MEM RD MAP0 */
    { 0x45d86400, 0, 0xffffffff },      /* RC GIC_MEM WR SLV_GRP_0 MAP1 */
    { 0x45d86404, 0, 0xffffffff },      /* SLV_GRP_0 MAP2 */
    { 0x45d86408, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP1 */
    { 0x45d8640c, 0, 0xffffffff },      /* SLV_LINKGRP_0 MAP2 */
    { 0x45d86410, 0, 0xffffffff },      /* SLV_GRP_1 MAP1 */
    { 0x45d86414, 0, 0xffffffff },      /* SLV_GRP_1 MAP2 */
    { 0x45d86500, 0x7000, 0x00007ff0 }, /* RC GIC_MEM WR MAP0 */
    { 0x45da0100, 0x7000, 0x00007ff0 }, /* DATADEBUG VBUSMR MAP0 */
    { 0x45da0500, 0x7000, 0x00007ff0 }, /* DATADEBUG VBUSMW MAP0 */
    { 0x45dc8100, 0x7000, 0x3fff7ff0 }, /* pulsar0_mem CPU0 RMST MAP0 */
    { 0x45dc8500, 0x7000, 0x3fff7ff0 }, /* CPU0 WMST MAP0 */
    { 0x45dc8900, 0x7000, 0x3fff7ff0 }, /* CPU1 RMST MAP0 */
    { 0x45dc8d00, 0x7000, 0x3fff7ff0 }, /* CPU1 WMST MAP0 */
};

/* Offsets inside the QoS blocks with no register: read 0, writes ignored */
static const uint64_t qos_holes[] = {
    0x45d00000, 0x45d00104, 0x45d10104, 0x45d78000, 0x45d78104,
    0x45d82818, 0x45d82904, 0x45d86018, 0x45da0000, 0x45dc8104,
};

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static uint64_t region(int e, uint32_t r)
{
    return isc[e].base + r * 0x20;
}

static void check_isc_resets(QTestState *qts)
{
    for (int e = 0; e < ARRAY_SIZE(isc); e++) {
        uint32_t pid = isc[e].privid << 8;

        for (uint32_t r = 0; r < isc[e].regions; r++) {
            uint64_t b = region(e, r);

            g_assert_cmphex(rd(qts, b + CTL), ==, pid);
            g_assert_cmphex(rd(qts, b + START_L), ==, 0);
            g_assert_cmphex(rd(qts, b + START_H), ==, 0);
            g_assert_cmphex(rd(qts, b + END_L), ==, 0xfff);
            g_assert_cmphex(rd(qts, b + END_H), ==, 0);
        }
        g_assert_cmphex(rd(qts, region(e, isc[e].regions)), ==,
                        pid | DEF_FIXED);
    }
}

static void test_isc_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_isc_resets(qts);
    /* the words 0x04-0x0C of a region hold no register */
    for (int e = 0; e < ARRAY_SIZE(isc); e++) {
        for (uint32_t w = 0x04; w <= 0x0c; w += 4) {
            g_assert_cmphex(rd(qts, isc[e].base + w), ==, 0);
        }
    }
    qtest_quit(qts);
}

static void test_isc_access(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int e = 0; e < ARRAY_SIZE(isc); e++) {
        uint32_t pid = isc[e].privid << 8;
        uint64_t def = region(e, isc[e].regions);

        for (uint32_t r = 0; r < isc[e].regions; r++) {
            uint64_t b = region(e, r);

            /* all ones but LOCK: the R/W fields; DEF reads 0 */
            qtest_writel(qts, b + CTL, ~LOCK);
            g_assert_cmphex(rd(qts, b + CTL), ==, CTL_RW);
            qtest_writel(qts, b + START_L, 0xffffffff);
            g_assert_cmphex(rd(qts, b + START_L), ==, 0xffffffff);
            qtest_writel(qts, b + START_H, 0xffffffff);
            g_assert_cmphex(rd(qts, b + START_H), ==, 0xffff);
            qtest_writel(qts, b + END_L, 0);
            g_assert_cmphex(rd(qts, b + END_L), ==, 0xfff);
            qtest_writel(qts, b + END_L, 0xffffffff);
            g_assert_cmphex(rd(qts, b + END_L), ==, 0xffffffff);
            qtest_writel(qts, b + END_H, 0xffffffff);
            g_assert_cmphex(rd(qts, b + END_H), ==, 0xffff);
            /* the reserved words stay 0 */
            qtest_writel(qts, b + 0x08, 0xffffffff);
            g_assert_cmphex(rd(qts, b + 0x08), ==, 0);
            /* zeros */
            qtest_writel(qts, b + CTL, 0);
            g_assert_cmphex(rd(qts, b + CTL), ==, 0);
            qtest_writel(qts, b + START_L, 0);
            g_assert_cmphex(rd(qts, b + START_L), ==, 0);
            qtest_writel(qts, b + START_H, 0);
            g_assert_cmphex(rd(qts, b + START_H), ==, 0);
            qtest_writel(qts, b + END_H, 0);
            g_assert_cmphex(rd(qts, b + END_H), ==, 0);
        }
        /* DEF_CONTROL: DEF 1, CH_MODE 0, ENABLE Ah whatever is written */
        qtest_writel(qts, def, ~LOCK);
        g_assert_cmphex(rd(qts, def), ==, DEF_RW | DEF_FIXED);
        qtest_writel(qts, def, 0);
        g_assert_cmphex(rd(qts, def), ==, DEF_FIXED);

        /* LOCK (W1TS) on region 0: frozen until a reset */
        qtest_writel(qts, region(e, 0) + CTL, pid | LOCK | 0xa);
        g_assert_cmphex(rd(qts, region(e, 0) + CTL), ==, pid | LOCK | 0xa);
        qtest_writel(qts, region(e, 0) + CTL, 0);
        qtest_writel(qts, region(e, 0) + START_L, 0x1000);
        qtest_writel(qts, region(e, 0) + END_L, 0x2000);
        g_assert_cmphex(rd(qts, region(e, 0) + CTL), ==, pid | LOCK | 0xa);
        g_assert_cmphex(rd(qts, region(e, 0) + START_L), ==, 0);
        g_assert_cmphex(rd(qts, region(e, 0) + END_L), ==, 0xffffffff);
        /* ... and the default region by its own LOCK */
        qtest_writel(qts, def, pid);
        qtest_writel(qts, def, pid | LOCK);
        qtest_writel(qts, def, 0);
        g_assert_cmphex(rd(qts, def), ==, pid | LOCK | DEF_FIXED);
        /* the next region is not locked by region 0's LOCK */
        if (isc[e].regions > 1) {
            qtest_writel(qts, region(e, 1) + START_L, 0x3000);
            g_assert_cmphex(rd(qts, region(e, 1) + START_L), ==, 0x3000);
        }
    }

    /* a system reset: back to the workbook's resets, LOCK cleared */
    qtest_system_reset(qts);
    check_isc_resets(qts);
    qtest_quit(qts);
}

static void test_qos(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(qos); i++) {
        g_assert_cmphex(rd(qts, qos[i].a), ==, qos[i].reset);
        qtest_writel(qts, qos[i].a, 0xffffffff);
        g_assert_cmphex(rd(qts, qos[i].a), ==, qos[i].rw);
        qtest_writel(qts, qos[i].a, 0);
        g_assert_cmphex(rd(qts, qos[i].a), ==, 0);
        /* EPRIORITY 3 where the map has it: read back, so implemented */
        qtest_writel(qts, qos[i].a, 0x3000);
        g_assert_cmphex(rd(qts, qos[i].a), ==, 0x3000);
    }
    for (int i = 0; i < ARRAY_SIZE(qos_holes); i++) {
        qtest_writel(qts, qos_holes[i], 0xffffffff);
        g_assert_cmphex(rd(qts, qos_holes[i]), ==, 0);
    }
    qtest_system_reset(qts);
    for (int i = 0; i < ARRAY_SIZE(qos); i++) {
        g_assert_cmphex(rd(qts, qos[i].a), ==, qos[i].reset);
    }
    qtest_quit(qts);
}

static void test_qos_subword(void)
{
    /* NAVSS0, MCU_NAVSS0 MODSS_DMSC_QOS (TRM 2.1); R/W masks as in qos[] */
    static const struct {
        uint64_t a;
        uint32_t rw;
    } m[] = {
        { 0x45d40100, 0x30007ff7 }, { 0x45d40500, 0x30007f07 },
        { 0x45d20100, 0x30007ff7 }, { 0x45d20500, 0x30007f07 },
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(m); i++) {
        uint64_t a = m[i].a;

        g_assert_cmphex(rd(qts, a), ==, 0x7000);
        g_assert_cmphex(qtest_readb(qts, a), ==, 0x00);
        g_assert_cmphex(qtest_readb(qts, a + 1), ==, 0x70);
        g_assert_cmphex(qtest_readb(qts, a + 2), ==, 0x00);
        g_assert_cmphex(qtest_readb(qts, a + 3), ==, 0x00);
        g_assert_cmphex(qtest_readw(qts, a), ==, 0x7000);
        g_assert_cmphex(qtest_readw(qts, a + 2), ==, 0x0000);
        /* a byte write keeps the other bytes: EPRIORITY 14:12 stays 7 */
        qtest_writeb(qts, a, 0xff);
        g_assert_cmphex(rd(qts, a), ==, 0x7000 | (m[i].rw & 0xff));
        qtest_writeb(qts, a + 1, 0x30);
        g_assert_cmphex(rd(qts, a), ==, 0x3000 | (m[i].rw & 0xff));
        qtest_writeb(qts, a + 3, 0xff);
        g_assert_cmphex(rd(qts, a), ==,
                        0x30000000 | 0x3000 | (m[i].rw & 0xff));
        g_assert_cmphex(qtest_readb(qts, a + 3), ==, 0x30);
        g_assert_cmphex(qtest_readw(qts, a + 2), ==, 0x3000);
        qtest_writew(qts, a + 2, 0);
        g_assert_cmphex(rd(qts, a), ==, 0x3000 | (m[i].rw & 0xff));
        qtest_writew(qts, a, 0x7000);
        g_assert_cmphex(rd(qts, a), ==, 0x7000);
        /* an offset with no register: 0 at every width, write ignored */
        qtest_writeb(qts, a + 5, 0xff);
        g_assert_cmphex(qtest_readb(qts, a + 5), ==, 0);
        g_assert_cmphex(qtest_readw(qts, a + 6), ==, 0);
        g_assert_cmphex(rd(qts, a), ==, 0x7000);
    }
    qtest_quit(qts);
}

/* isc-dmsc-only: firewall 639 and its logger WKUP_SMS0_CBASS_GLB */
#define FW639_R6        (0x45000000ULL + 639 * 0x400ULL + 6 * 0x20)
#define GLB_SMS         0x45b00000ULL
#define GLB_HEADER0     0x24
#define GLB_HEADER1     0x28
#define GLB_DATA0       0x2c
#define GLB_DATA2       0x34
#define GLB_DATA3       0x38

static void as_master(QTestState *qts, int privid, bool secure)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", false);
}

static uint64_t fwl_blocked(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc/fwl', "
                         "'property': 'blocked' } }");
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/* A refused access, logged: code 3, the address, Priv-ID / secure / R-W */
static void check_refused(QTestState *qts, uint64_t a, int privid,
                          bool secure, bool write)
{
    g_assert_cmphex(rd(qts, GLB_SMS + GLB_HEADER0), ==, 1u << 24 | 639u << 8);
    g_assert_cmphex(rd(qts, GLB_SMS + GLB_HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_SMS + GLB_DATA0), ==, (uint32_t)a);
    g_assert_cmphex(rd(qts, GLB_SMS + GLB_DATA2), ==,
                    (uint32_t)privid | (secure ? 1u << 8 : 0) | 1u << 9 |
                    (write ? 1u << 13 : 1u << 12));
    rd(qts, GLB_SMS + GLB_DATA3);           /* clears the notification */
}

static void test_isc_dmsc_only(void)
{
    static const struct {
        int privid;
        bool secure;
    } host[] = {
        { 1, false },           /* A72, EL1/EL2 non-secure */
        { 1, true },            /* A72, TF-A / OP-TEE */
        { 96, true },           /* MCU R5FSS0 core 0 */
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t n = 0;

    /* region 6 of firewall 639: TIFS only over the ISC space */
    as_master(qts, 202, true);
    g_assert_cmphex(rd(qts, FW639_R6), ==, 0x20a);
    g_assert_cmphex(rd(qts, FW639_R6 + 4), ==, 0xcabbbb);
    g_assert_cmphex(rd(qts, FW639_R6 + 0x10), ==, 0x45800000);
    g_assert_cmphex(rd(qts, FW639_R6 + 0x18), ==, 0x458fffff);

    for (int e = 0; e < ARRAY_SIZE(isc); e++) {
        uint32_t pid = isc[e].privid << 8;
        uint64_t ctl = isc[e].base + CTL;
        uint64_t start = isc[e].base + START_L;
        uint64_t def = region(e, isc[e].regions);

        g_test_message("ISC 0x%" PRIx64, isc[e].base);
        as_master(qts, 202, true);
        g_assert_cmphex(rd(qts, ctl), ==, pid);
        g_assert_cmphex(rd(qts, def), ==, pid | DEF_FIXED);
        qtest_writel(qts, start, 0x12345000);
        g_assert_cmphex(rd(qts, start), ==, 0x12345000);
        g_assert_cmpuint(fwl_blocked(qts), ==, n);

        for (int h = 0; h < ARRAY_SIZE(host); h++) {
            int id = host[h].privid;
            bool sec = host[h].secure;

            as_master(qts, id, sec);
            g_assert_cmphex(rd(qts, ctl), ==, 0);
            g_assert_cmpuint(fwl_blocked(qts), ==, ++n);
            check_refused(qts, ctl, id, sec, false);
            qtest_writel(qts, start, 0);
            g_assert_cmpuint(fwl_blocked(qts), ==, ++n);
            check_refused(qts, start, id, sec, true);
            /* a write to CONTROL: no Priv-ID of the host's own lands */
            qtest_writel(qts, ctl, (uint32_t)id << 8 | 0xa);
            g_assert_cmpuint(fwl_blocked(qts), ==, ++n);
            check_refused(qts, ctl, id, sec, true);
        }

        /* nothing a host wrote landed */
        as_master(qts, 202, true);
        g_assert_cmphex(rd(qts, start), ==, 0x12345000);
        g_assert_cmphex(rd(qts, ctl), ==, pid);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-sysic/isc-resets", test_isc_resets);
    qtest_add_func("/j784s4-cbass-sysic/isc-access", test_isc_access);
    qtest_add_func("/j784s4-cbass-sysic/qos", test_qos);
    qtest_add_func("/j784s4-cbass-sysic/qos-subword", test_qos_subword);
    qtest_add_func("/j784s4-cbass-sysic/isc-dmsc-only", test_isc_dmsc_only);
    return g_test_run();
}
