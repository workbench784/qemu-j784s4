/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: single cases of TI's documented J784S4 behaviour
 * (j784s4-evm machine, registers and the PVU's probe property only):
 *
 * - dcc-all-instances (TRM 5.5.7, 5.2.2):
 *   DCC0-9 at 0x00800000 + 0x4000 i and MCU_DCC0-2 at 0x40100000 +
 *   0x10000 i each answer with DCCGCTRL 5555h and DCCREV, and each keeps
 *   its own DCCCNTSEED0.
 * - pvu-chain-first (TRM 8.3.2.12, 8.3.2.20): a miss through
 *   TLB 0 chained to TLB 5 is logged once; a second one while the first is
 *   held sets FAULT in CHAIN_0 and not in CHAIN_5; LOG_DIS of CHAIN_0 (not
 *   of CHAIN_5) stops the log.
 * - qos-no-infra (TRM 3.2.1 note): in the QoS space
 *   0x45D00000-0x45DCFFFF a MAP0 register (EPRIORITY 14:12 read back)
 *   answers only inside the twelve blocks the register workbook gives,
 *   none of which is INFRA_CBASS0's or INFRA_NS_CBASS0's.
 * - region-counts: each of the 103 firewall IDs of the CBASS
 *   sheets answers with its number of regions (203 in all) and no further
 *   one, the 22 ISC ports with 82 regions and 22 default regions, and 24
 *   QoS MAP0 registers read 7000h.
 * - cpts-add-val-32bit (TRM 11.1.2.3; trm-11.1.2-cpts C12): TI wants
 *   TS_ADD_VAL 0 in 32-bit mode and does not say what another value does;
 *   the model's answer is shown: the value applies (ADD_VAL + 1 counts
 *   per RCLK tick).
 * - r5-ecc-every-ram (TRM 6.3.1.1, 6.3.2.8 Table 6-24, 6.3.2.12;
 *   trm-rest-t4-6.3 F3): a single-bit and a double-bit error injected
 *   through MCU R5FSS0 core 0's ECC aggregator on each of the RAM IDs
 *   0-26 (caches and TCMs) is counted in the cluster's EVNT_BUS, in the
 *   event of that RAM's kind. Which event a RAM raises is the model's
 *   reading where TI is silent (HW-VERIFY(r5f) in hw/arm/ti-j784s4.c).
 * - udma-rx-ignore-short, udma-rx-ignore-long (TRM 10.1.3.20.2.5,
 *   10.1.3.20.2.6; row 34): a third-party (split TR) Rx channel
 *   with RCFG RX_IGNORE_SHORT and RX_IGNORE_LONG set takes a short and a
 *   long packet without the transfer exception (the cases with the bits
 *   clear are /dma-indep/main/udma/split-tr and
 *   j784s4-dma-op-rx-doc-behav-test's long packet case). Where the data
 *   goes then is the model's reading: a short packet leaves the TR
 *   waiting for more, the rest of a long one goes into the next TR.
 *
 * Copyright (c) 2026 Vectorfield
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

/* ------------------------------------------------------------------ DCC */

#define DCC_GCTRL       0x00
#define DCC_REV         0x04
#define DCC_CNTSEED0    0x08
#define NUM_DCC         13

static uint64_t dcc_base(int i)
{
    return i < 10 ? 0x00800000ULL + 0x4000ULL * i
                  : 0x40100000ULL + 0x10000ULL * (i - 10);
}

static void test_dcc_all_instances(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < NUM_DCC; i++) {
        uint64_t b = dcc_base(i);

        g_assert_cmphex(qtest_readl(q, b + DCC_GCTRL), ==, 0x5555);
        g_assert_cmphex(qtest_readl(q, b + DCC_REV), ==, 0x40010300);
    }
    /* thirteen instances, not aliases of one: each keeps its own seed */
    for (int i = 0; i < NUM_DCC; i++) {
        qtest_writel(q, dcc_base(i) + DCC_CNTSEED0, 0x1000 + i);
    }
    for (int i = 0; i < NUM_DCC; i++) {
        g_assert_cmphex(qtest_readl(q, dcc_base(i) + DCC_CNTSEED0), ==,
                        0x1000 + i);
    }
    qtest_quit(q);
}

/* ------------------------------------------------------------------ PVU */

#define PVU0_MMRS       0x30f80000ULL
#define PVU0_TLB        0x36000000ULL
#define PVU0_PATH       "/machine/soc/pvu0"
#define PVU_ENABLE      0x010
#define PVU_HEADER0     0x124
#define PVU_HEADER1     0x128
#define PVU_DATA0       0x12c
#define PVU_PEND_SET    0x140
#define PVU_PEND_CLEAR  0x144
#define CHAIN(j)        (PVU0_TLB + 0x1000ULL * (j))
#define CHAIN_EN        0x80000000u
#define CHAIN_LOG_DIS   0x40000000u
#define CHAIN_FAULT     0x20000000u

static char *pvu_probe(QTestState *q, const char *txn)
{
    QDict *rsp;
    char *res;

    qtest_qmp_assert_success(q, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': %s, 'property': 'translate', "
                             "'value': %s } }", PVU0_PATH, txn);
    rsp = qtest_qmp(q, "{ 'execute': 'qom-get', 'arguments': "
                    "{ 'path': %s, 'property': 'probe-result' } }",
                    PVU0_PATH);
    res = g_strdup(qdict_get_str(rsp, "return"));
    qobject_unref(rsp);
    return res;
}

static void pvu_expect(QTestState *q, const char *txn, const char *want)
{
    g_autofree char *got = pvu_probe(q, txn);

    g_assert_cmpstr(got, ==, want);
}

static void test_pvu_chain_first(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS ",offscope-alarm=off");
    const char *miss = "addr=0x10000000,virtid=0";
    uint64_t e = CHAIN(5) + 0x20;       /* TLB 5 entry 0 */

    qtest_writel(q, PVU0_MMRS + PVU_ENABLE, 1);
    qtest_writel(q, CHAIN(0), CHAIN_EN | 5);
    qtest_writel(q, CHAIN(5), CHAIN_EN);
    g_assert_cmphex(qtest_readl(q, CHAIN(0)), ==, CHAIN_EN | 5);
    g_assert_cmphex(qtest_readl(q, CHAIN(5)), ==, CHAIN_EN);

    /* a miss in TLB 0 and in TLB 5, where the chain ends: logged */
    pvu_expect(q, miss, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
               "entry=-1 code=0 logged=1");
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_PEND_SET), ==, 1);
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_HEADER1), ==, 0);
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_DATA0), ==, 0x10000000);
    g_assert_cmphex(qtest_readl(q, CHAIN(0)), ==, CHAIN_EN | 5);
    /* a second one while the first is held: FAULT in the first TLB only */
    pvu_expect(q, miss, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
               "entry=-1 code=0 logged=0");
    g_assert_cmphex(qtest_readl(q, CHAIN(0)), ==,
                    CHAIN_EN | CHAIN_FAULT | 5);
    g_assert_cmphex(qtest_readl(q, CHAIN(5)), ==, CHAIN_EN);
    /* FAULT is sticky over PEND_CLEAR; software writes it 0 */
    qtest_writel(q, PVU0_MMRS + PVU_PEND_CLEAR, 1);
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(q, CHAIN(0)), ==,
                    CHAIN_EN | CHAIN_FAULT | 5);
    qtest_writel(q, CHAIN(0), CHAIN_EN | 5);
    g_assert_cmphex(qtest_readl(q, CHAIN(0)), ==, CHAIN_EN | 5);

    /* LOG_DIS of the last TLB searched plays no part */
    qtest_writel(q, CHAIN(5), CHAIN_EN | CHAIN_LOG_DIS);
    pvu_expect(q, miss, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
               "entry=-1 code=0 logged=1");
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_PEND_SET), ==, 1);
    qtest_writel(q, PVU0_MMRS + PVU_PEND_CLEAR, 1);
    /* LOG_DIS of the chain's first TLB stops the log (and sets no FAULT) */
    qtest_writel(q, CHAIN(5), CHAIN_EN);
    qtest_writel(q, CHAIN(0), CHAIN_EN | CHAIN_LOG_DIS | 5);
    pvu_expect(q, miss, "faulted addr=0x10000000 atype=0 secure=0 tlb=5 "
               "entry=-1 code=0 logged=0");
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(q, PVU0_MMRS + PVU_HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(q, CHAIN(0)), ==,
                    CHAIN_EN | CHAIN_LOG_DIS | 5);
    g_assert_cmphex(qtest_readl(q, CHAIN(5)), ==, CHAIN_EN);

    /* the chain is searched: a page in TLB 5 entry 0 translates */
    qtest_writel(q, CHAIN(0), CHAIN_EN | 5);
    qtest_writel(q, e + 0x00, 0x10000000);
    qtest_writel(q, e + 0x04, 0);
    qtest_writel(q, e + 0x10, 0x90000000);
    qtest_writel(q, e + 0x14, 0);
    qtest_writel(q, e + 0x08, 0x80000000u | 0x3fu << 10);   /* 4 KB, all */
    pvu_expect(q, "addr=0x10000010,virtid=0",
               "translated addr=0x90000010 atype=0 secure=0 tlb=5 entry=0 "
               "code=0 logged=0");
    qtest_quit(q);
}

/* ------------------------------------------------------------------ QoS */

#define QOS_SPACE       0x45d00000ULL
#define QOS_SPACE_END   0x45dd0000ULL
#define QOS_PAGE        0x400
#define QOS_MAP0        0x100
#define QOS_EPRI_MASK   0x7000u

/*
 * The QoS blocks of the register workbook (sheet, window) and how many of
 * their 0x400 pages hold a MAP0 with an EPRIORITY field. No sheet of
 * INFRA_CBASS0 or INFRA_NS_CBASS0 has a QoS region (TRM 3.2.1: they have
 * no initiators).
 */
static const struct {
    const char *cbass;
    uint64_t base;
    uint32_t size;
    int map0;
} qos_blocks[] = {
    { "WKUP_CBASS0",                  0x45d00000,  0x800,  2 },
    { "MCU_CBASS0",                   0x45d10000, 0x3400,  7 },
    { "MCU_NAVSS0_MODSS",             0x45d20000,  0x800,  2 },
    { "NAVSS0_MODSS_CFG_0",           0x45d40000,  0x800,  2 },
    { "CBASS_IPPHY_SAFE0",            0x45d78000, 0x1000,  4 },
    { "CBASS_RC0",                    0x45d82000, 0x4800,  4 },
    { "CBASS_HC2_0",                  0x45d98000, 0x6000, 15 },
    { "CBASS_DATADEBUG0",             0x45da0000,  0x800,  2 },
    { "pulsar1_mem_cbass0",           0x45da8000, 0x2000,  8 },
    { "CBASS_AC_NONSAFE0",            0x45dc0000, 0x5c00, 12 },
    { "pulsar0_mem_cbass0",           0x45dc8000, 0x1000,  4 },
    { "pulsar1_periph_switch_cbass0", 0x45dca000, 0x2000,  8 },
};

/* TRM 3.2.1's probe: an implemented priority field reads back */
static bool qos_map0_answers(QTestState *q, uint64_t a)
{
    uint32_t v5, v2;

    qtest_writel(q, a, 0x5000);
    v5 = qtest_readl(q, a) & QOS_EPRI_MASK;
    qtest_writel(q, a, 0x2000);
    v2 = qtest_readl(q, a) & QOS_EPRI_MASK;
    return v5 == 0x5000 && v2 == 0x2000;
}

static void test_qos_no_infra(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);
    int found[ARRAY_SIZE(qos_blocks)] = { 0 };
    int total = 0;

    for (uint64_t p = QOS_SPACE; p < QOS_SPACE_END; p += QOS_PAGE) {
        int b;

        if (!qos_map0_answers(q, p + QOS_MAP0)) {
            continue;
        }
        for (b = 0; b < ARRAY_SIZE(qos_blocks); b++) {
            if (p >= qos_blocks[b].base &&
                p < qos_blocks[b].base + qos_blocks[b].size) {
                break;
            }
        }
        /* a MAP0 outside every block the workbook gives: none */
        if (b == ARRAY_SIZE(qos_blocks)) {
            g_test_message("a QoS MAP0 answers at 0x%" PRIx64,
                           p + QOS_MAP0);
        }
        g_assert_cmpint(b, <, ARRAY_SIZE(qos_blocks));
        g_assert_null(strstr(qos_blocks[b].cbass, "INFRA"));
        found[b]++;
        total++;
    }
    for (int b = 0; b < ARRAY_SIZE(qos_blocks); b++) {
        g_assert_cmpint(found[b], ==, qos_blocks[b].map0);
    }
    g_assert_cmpint(total, ==, 70);
    qtest_quit(q);
}

/* ---------------------------------------------------------- region counts */

#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define FW_REG(id, r, w) (FW(id) + (r) * 0x20 + (w))
#define R_CONTROL       0x00
#define R_END_L         0x18

/* The firewall IDs of the CBASS sheets: first..last, regions of each */
static const struct {
    int first, last, regions;
} cbass_fw[] = {
    /* 9_WKUP_CBASS0: 15 IDs, 32 regions */
    { 129, 130, 1 }, { 131, 131, 16 }, { 132, 133, 1 }, { 135, 135, 3 },
    { 136, 137, 1 }, { 144, 144, 1 }, { 160, 160, 1 }, { 168, 168, 1 },
    { 176, 179, 1 },
    /* 19_CBASS_INFRA_NON_SAFE0: 29 IDs, 32 regions */
    { 64, 73, 1 }, { 82, 84, 1 }, { 86, 86, 1 }, { 96, 97, 1 },
    { 98, 98, 4 }, { 99, 102, 1 }, { 104, 108, 1 }, { 114, 116, 1 },
    /* 23_CBASS_RC_CFG0: 2 IDs, 5 regions */
    { 2400, 2400, 4 }, { 2401, 2401, 1 },
    /* 13_CBASS_CSI0: 13 IDs, 31 regions */
    { 2432, 2434, 4 }, { 2436, 2438, 2 }, { 2440, 2441, 4 },
    { 2442, 2444, 1 }, { 2446, 2446, 1 }, { 2463, 2463, 1 },
    /* 14_CBASS_DATADEBUG0: 9 IDs, 10 regions */
    { 2464, 2464, 2 }, { 2465, 2469, 1 }, { 2472, 2472, 1 },
    { 2494, 2495, 1 },
    /* 18_CBASS_HC_CFG0: 11 IDs, 48 regions */
    { 2576, 2577, 7 }, { 2578, 2578, 5 }, { 2579, 2580, 4 },
    { 2581, 2581, 1 }, { 2582, 2582, 4 }, { 2583, 2584, 7 },
    { 2585, 2586, 1 },
    /* 10_CBASS_AC_CFG0: 18 IDs, 18 regions */
    { 2817, 2820, 1 }, { 2822, 2834, 1 }, { 2836, 2836, 1 },
    /* 226_pulsar0_mem_cbass0: 1 ID, 8 regions */
    { 2880, 2880, 8 },
    /* 228_pulsar1_mem_cbass0: 5 IDs, 19 regions */
    { 2944, 2944, 8 }, { 2945, 2947, 1 }, { 2948, 2948, 8 },
};

/* The ISC ports of the CBASS sheets: 0x400 apart, regions of each */
static const struct {
    uint64_t base;
    int ports, regions;
} cbass_isc[] = {
    { 0x458a0000, 2, 1 },   /* 14_CBASS_DATADEBUG0 */
    { 0x458c8000, 4, 4 },   /* 226_pulsar0_mem_cbass0 */
    { 0x458d8000, 8, 4 },   /* 228_pulsar1_mem_cbass0 */
    { 0x458ca000, 8, 4 },   /* 229_pulsar1_periph_switch_cbass */
};

/* The QoS MAP0 registers of the CBASS sheets: one per 0x400 page */
static const struct {
    uint64_t base;
    int ports;
} cbass_qos[] = {
    { 0x45d00000, 2 },      /* 9_WKUP_CBASS0 */
    { 0x45da0000, 2 },      /* 14_CBASS_DATADEBUG0 */
    { 0x45dc8000, 4 },      /* 226_pulsar0_mem_cbass0 */
    { 0x45da8000, 8 },      /* 228_pulsar1_mem_cbass0 */
    { 0x45dca000, 8 },      /* 229_pulsar1_periph_switch_cbass */
};

/* END_ADDRESS_L 11:0 read FFFh in a region that exists, 0 past the last */
static int count_regions(QTestState *q, uint64_t base, int max)
{
    int n = 0;

    while (n < max &&
           (qtest_readl(q, base + n * 0x20 + R_END_L) & 0xfff) == 0xfff) {
        n++;
    }
    return n;
}

static void test_region_counts(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);
    int ids = 0, regions = 0, ports = 0, isc_regions = 0, maps = 0;

    for (int i = 0; i < ARRAY_SIZE(cbass_fw); i++) {
        for (int id = cbass_fw[i].first; id <= cbass_fw[i].last; id++) {
            int n = count_regions(q, FW(id), 32);

            if (n != cbass_fw[i].regions) {
                g_test_message("firewall %d: %d regions", id, n);
            }
            g_assert_cmpint(n, ==, cbass_fw[i].regions);
            /* no further one: the next region's words read 0 */
            g_assert_cmphex(qtest_readl(q, FW_REG(id, n, R_END_L)), ==, 0);
            g_assert_cmphex(qtest_readl(q, FW_REG(id, n, R_CONTROL)), ==,
                            0);
            ids++;
            regions += n;
        }
    }
    g_assert_cmpint(ids, ==, 103);
    g_assert_cmpint(regions, ==, 203);

    for (int i = 0; i < ARRAY_SIZE(cbass_isc); i++) {
        for (int p = 0; p < cbass_isc[i].ports; p++) {
            uint64_t b = cbass_isc[i].base + 0x400ULL * p;
            int n = count_regions(q, b, 8);
            uint32_t ctl = qtest_readl(q, b + R_CONTROL);
            uint32_t def = qtest_readl(q, b + n * 0x20);

            g_assert_cmpint(n, ==, cbass_isc[i].regions);
            /* then the default region: DEF 1, ENABLE Ah, the Priv-ID */
            g_assert_cmphex(ctl & 0xff00, !=, 0);
            g_assert_cmphex(def, ==, (ctl & 0xff00) | 0x4a);
            ports++;
            isc_regions += n;
        }
    }
    g_assert_cmpint(ports, ==, 22);
    g_assert_cmpint(isc_regions, ==, 82);

    for (int i = 0; i < ARRAY_SIZE(cbass_qos); i++) {
        for (int p = 0; p < cbass_qos[i].ports; p++) {
            g_assert_cmphex(qtest_readl(q, cbass_qos[i].base + 0x400ULL * p +
                                        QOS_MAP0), ==, 0x7000);
            maps++;
        }
        /* and no further port in the block */
        g_assert_false(qos_map0_answers(q, cbass_qos[i].base +
                                        0x400ULL * cbass_qos[i].ports +
                                        QOS_MAP0));
    }
    g_assert_cmpint(maps, ==, 24);
    qtest_quit(q);
}

/* ----------------------------------------------------------------- CPTS */

#define CPTS            0x310d0000ULL
#define CPTS_CONTROL    0x04
#define CPTS_TS_PUSH    0x0c
#define CPTS_TS_LOAD_VAL 0x10
#define CPTS_TS_LOAD_EN 0x14
#define CPTS_INTSTAT_RAW 0x20
#define CPTS_EVENT_POP  0x30
#define CPTS_EVENT_0    0x34
#define CPTS_EVENT_1    0x38
#define CPTS_EVENT_3    0x40
#define CPTS_TS_ADD_VAL 0x4c

/* a software time stamp push: the 32-bit value (EVENT_3 reads 0) */
static uint32_t cpts_now32(QTestState *q)
{
    uint32_t t;

    qtest_writel(q, CPTS + CPTS_TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(q, CPTS + CPTS_INTSTAT_RAW), ==, 1);
    g_assert_cmpuint(qtest_readl(q, CPTS + CPTS_EVENT_1) >> 20 & 0xf, ==, 0);
    g_assert_cmphex(qtest_readl(q, CPTS + CPTS_EVENT_3), ==, 0);
    t = qtest_readl(q, CPTS + CPTS_EVENT_0);
    qtest_writel(q, CPTS + CPTS_EVENT_POP, 1);
    return t;
}

static void test_cpts_add_val_32bit(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);
    uint32_t t1, t2;

    /* 32-bit mode (MODE 0) with TS_ADD_VAL 3, which TI rules out */
    qtest_writel(q, CPTS + CPTS_TS_ADD_VAL, 3);
    qtest_writel(q, CPTS + CPTS_CONTROL, 0x5);  /* CPTS_EN, polarity */
    g_assert_cmphex(qtest_readl(q, CPTS + CPTS_TS_ADD_VAL), ==, 3);
    qtest_writel(q, CPTS + CPTS_TS_LOAD_VAL, 0x1000);
    qtest_writel(q, CPTS + CPTS_TS_LOAD_EN, 1);
    t1 = cpts_now32(q);
    qtest_clock_step(q, 4000);                  /* 1000 RCLK ticks */
    t2 = cpts_now32(q);
    /* the model: the value applies, 4 counts per 250 MHz RCLK tick */
    g_assert_cmpuint(t2 - t1, >=, 3996);
    g_assert_cmpuint(t2 - t1, <=, 4004);
    /* back to TI's 0: one count per tick */
    qtest_writel(q, CPTS + CPTS_TS_ADD_VAL, 0);
    t1 = cpts_now32(q);
    qtest_clock_step(q, 4000);
    t2 = cpts_now32(q);
    g_assert_cmpuint(t2 - t1, >=, 999);
    g_assert_cmpuint(t2 - t1, <=, 1001);
    qtest_quit(q);
}

/* ------------------------------------------------- R5F ECC, every RAM ID */

#define SBL_ADDR        0x41c00000
#define R5_RESULT       (SBL_ADDR + 0x100)
#define MCU_R5_ECC0     0x40080000ULL
#define MCU_EVNTBUS     0x4072f000ULL
#define EB_CPU0_SB      0x04    /* CPU0_SB_ERR_CNT_STATUS: 2 bits per event */
#define EB_CPU0_MB      0x0c    /* CPU0_MB_ERR_CNT_STATUS */
#define EB_ESM_CLR      0x1c    /* one count down per write: SB 8:0, MB 15:9 */
#define ECC_FORCE_SEC   0x08
#define ECC_FORCE_DED   0x10
#define ECC_CTRL_BASE   0x07    /* ECC_ENABLE, ECC_CHECK, ENABLE_RMW */
#define EB(k)           (1u << (2 * (k)))

/* ARM (A32) instruction words for the R5 */
#define A_MOVW(rd, v)       (0xe3000000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_MOVT(rd, v)       (0xe3400000 | (((v) & 0xf000) << 4) | \
                             ((rd) << 12) | ((v) & 0xfff))
#define A_STR(rt, rn, off)  (0xe5800000 | ((rn) << 16) | ((rt) << 12) | (off))
#define A_MCR_ACTLR_R3      0xee013f30  /* mcr p15, 0, r3, c1, c0, 1 */
#define A_MCR_PMCR_R3       0xee093f1c  /* mcr p15, 0, r3, c9, c12, 0 */
#define A_B_SELF            0xeafffffe  /* b . */

/* A DER element: tag, definite length, content. */
static void der(GByteArray *out, uint8_t tag, const uint8_t *data,
                size_t len)
{
    uint8_t hdr[6] = { tag };
    size_t n = 1;

    if (len < 0x80) {
        hdr[n++] = len;
    } else {
        hdr[n++] = 0x82;
        hdr[n++] = len >> 8;
        hdr[n++] = len;
    }
    g_byte_array_append(out, hdr, n);
    g_byte_array_append(out, data, len);
}

static void der_int(GByteArray *out, uint32_t v)
{
    uint8_t b[5] = { 0, v >> 24, v >> 16, v >> 8, v };

    der(out, 0x02, b, 5);       /* leading 0: always positive */
}

/* a tiboot3 image of one component at SBL_ADDR (as j784s4-r5spl-test) */
static char *write_tiboot3(const uint8_t *sbl, size_t sbl_len)
{
    static const uint8_t oid[] = {
        0x2b, 0x06, 0x01, 0x04, 0x01, 0x82, 0x26, 0x01, 0x09
    };
    g_autoptr(GByteArray) comp = g_byte_array_new();
    g_autoptr(GByteArray) info = g_byte_array_new();
    g_autoptr(GByteArray) infoseq = g_byte_array_new();
    g_autoptr(GByteArray) ext = g_byte_array_new();
    g_autoptr(GByteArray) cert = g_byte_array_new();
    g_autoptr(GError) err = NULL;
    char *path;
    int fd;

    /* compType, bootCore, compOpts, destAddr, compSize */
    der_int(comp, 1);
    der_int(comp, 16);
    der_int(comp, 0);
    der_int(comp, SBL_ADDR);
    der_int(comp, sbl_len);
    der_int(info, sbl_len);     /* extImgSize */
    der_int(info, 1);           /* numComp */
    der(info, 0x30, comp->data, comp->len);
    der(infoseq, 0x30, info->data, info->len);
    der(ext, 0x06, oid, sizeof(oid));
    der(ext, 0x04, infoseq->data, infoseq->len);
    der(cert, 0x30, ext->data, ext->len);
    g_byte_array_append(cert, sbl, sbl_len);

    fd = g_file_open_tmp("j784s4-tiboot3-XXXXXX.bin", &path, &err);
    g_assert_no_error(err);
    g_assert_cmpint(write(fd, cert->data, cert->len), ==, cert->len);
    close(fd);
    return path;
}

static void r5_ecc_force(QTestState *q, uint32_t ram, uint32_t force)
{
    qtest_writel(q, MCU_R5_ECC0 + 0x08, ram);       /* ECC_VECTOR */
    qtest_writel(q, MCU_R5_ECC0 + 0x18, 0);         /* ECC_ERR_CTRL1: row */
    qtest_writel(q, MCU_R5_ECC0 + 0x14, ECC_CTRL_BASE | force);
}

/*
 * The EVNT_BUS event of a RAM ID (TRM Tables 6-25, 6-26; CPU0): single-bit
 * events 0 ITAG, 1 IDATA, 2 DTAG / DDIRTY, 3 DDATA, 4-6 ATCM / B0TCM /
 * B1TCM with 7 (load / store unit); multi-bit events 3 DTAG / DDIRTY,
 * 2 DDATA, 4-6 the TCMs with 1. An instruction cache double-bit error
 * counts as single-bit (no multi-bit instruction cache event in Table
 * 6-26).
 */
static void r5_ecc_want(int ram, bool ded, uint32_t *sb, uint32_t *mb)
{
    *sb = *mb = 0;
    if (ram < 8) {
        *sb = EB(ram < 4 ? 0 : 1);
    } else if (ram < 21) {
        if (ded) {
            *mb = EB(ram < 13 ? 3 : 2);
        } else {
            *sb = EB(ram < 13 ? 2 : 3);
        }
    } else {
        int t = (ram - 21) / 2;

        if (ded) {
            *mb = EB(4 + t) | EB(1);
        } else {
            *sb = EB(4 + t) | EB(7);
        }
    }
}

static void test_r5_ecc_every_ram(void)
{
    static const uint32_t prog[] = {
        A_MOVW(5, 0x0100), A_MOVT(5, 0x41c0),   /* r5 = R5_RESULT */
        /* ACTLR: ATCMPCEN, B0TCMPCEN, B1TCMPCEN (27:25), CEC b100 */
        A_MOVW(3, 0x0020), A_MOVT(3, 0x0e00),
        A_MCR_ACTLR_R3,
        A_MOVW(3, 0x10), A_MCR_PMCR_R3,         /* PMCR.X: export events */
        A_MOVW(3, 0xd0e), A_STR(3, 5, 0x3c),    /* done */
        A_B_SELF,
    };
    uint8_t sbl[sizeof(prog)];
    g_autofree char *path = NULL;
    gint64 end;
    QTestState *q;

    for (size_t i = 0; i < ARRAY_SIZE(prog); i++) {
        stl_le_p(sbl + 4 * i, prog[i]);
    }
    path = write_tiboot3(sbl, sizeof(sbl));
    q = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,tiboot3=%s "
                    "-accel tcg", path);
    unlink(path);
    end = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (qtest_readl(q, R5_RESULT + 0x3c) != 0xd0e &&
           g_get_monotonic_time() < end) {
        g_usleep(10000);
    }
    g_assert_cmphex(qtest_readl(q, R5_RESULT + 0x3c), ==, 0xd0e);
    g_assert_cmphex(qtest_readl(q, MCU_EVNTBUS + EB_CPU0_SB), ==, 0);
    g_assert_cmphex(qtest_readl(q, MCU_EVNTBUS + EB_CPU0_MB), ==, 0);

    for (int ram = 0; ram <= 26; ram++) {
        for (int ded = 0; ded <= 1; ded++) {
            uint32_t sb, mb;

            r5_ecc_want(ram, ded, &sb, &mb);
            r5_ecc_force(q, ram, ded ? ECC_FORCE_DED : ECC_FORCE_SEC);
            if (qtest_readl(q, MCU_EVNTBUS + EB_CPU0_SB) != sb ||
                qtest_readl(q, MCU_EVNTBUS + EB_CPU0_MB) != mb) {
                g_test_message("RAM ID %d %s", ram, ded ? "DED" : "SEC");
            }
            g_assert_cmphex(qtest_readl(q, MCU_EVNTBUS + EB_CPU0_SB), ==,
                            sb);
            g_assert_cmphex(qtest_readl(q, MCU_EVNTBUS + EB_CPU0_MB), ==,
                            mb);
            /* the force off again, then every counter one down: all 0 */
            r5_ecc_force(q, ram, 0);
            qtest_writel(q, MCU_EVNTBUS + EB_ESM_CLR, 0xffff);
            g_assert_cmphex(qtest_readl(q, MCU_EVNTBUS + EB_CPU0_SB), ==,
                            0);
            g_assert_cmphex(qtest_readl(q, MCU_EVNTBUS + EB_CPU0_MB), ==,
                            0);
        }
    }
    qtest_quit(q);
}

/* ------------------------------------- UDMA split TR: RX_IGNORE_SHORT/LONG */

/* MAIN NAVSS0 (TRM Table 2-1), the harness of j784s4-dma-op-rx-doc-behav */
#define RA_CFG      0x31080000ULL
#define RA_RT       0x3c000000ULL
#define RA_FIFO     0x38000000ULL
#define UD_TCHAN    0x30b00000ULL
#define UD_RCHAN    0x30c00000ULL
#define UD_RFLOW    0x30d00000ULL
#define UD_TCHANRT  0x35000000ULL
#define UD_RCHANRT  0x34000000ULL
#define PSILCFG     0x31f78000ULL
#define PSIL_BASE   0x1000      /* TI Linux k3-udma.c j721e main data */
#define MEM         0x90000000ULL
#define RINGMEM(i)  (MEM + 0x00000 + (uint64_t)(i) * 0x2000)
#define DESC(i)     (MEM + 0x100000 + (uint64_t)(i) * 0x400)
#define BUF(i)      (MEM + 0x200000 + (uint64_t)(i) * 0x1000)
#define QM_RING     0u
#define QM_MSG      1u
#define ES8         1u
#define CTL_EN      (1u << 31)
#define CHAN_3RDP   10          /* third party (split TR), by reference */
#define RCFG_IGNORE_SHORT (1u << 15)
#define RCFG_IGNORE_LONG  (1u << 14)
#define TRF_TYPE(t) ((uint32_t)(t))
#define TRF_EOP     (1u << 31)  /* CSF bit 7 */
#define FIFO_TAIL   0x200

static QTestState *qts;

static uint32_t rd(uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

static void run(int steps)
{
    for (int i = 0; i < steps; i++) {
        qtest_clock_step(qts, 10000);
    }
}

#define WAIT_FOR(cond) \
    do { for (int _i = 0; _i < 400 && !(cond); _i++) { run(1); } } while (0)

static void ring_setup(uint32_t r, uint64_t ba, uint32_t mode)
{
    wr(RA_CFG + r * 0x100ULL + 0x40, (uint32_t)ba);
    wr(RA_CFG + r * 0x100ULL + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(RA_CFG + r * 0x100ULL + 0x48, (mode << 30) | (ES8 << 24) | 64);
}

static uint32_t ring_occ(uint32_t r)
{
    return rd(RA_RT + r * 0x1000ULL + 0x18);
}

static uint32_t psil_cmd(uint32_t thread, uint32_t addr, bool read,
                         uint32_t val)
{
    if (!read) {
        wr(PSILCFG + 0x108, val);
    }
    wr(PSILCFG + 0x104, (0xfu << 28) | addr);
    wr(PSILCFG + 0x100, (1u << 31) | (read ? 1u << 30 : 0) | thread);
    for (int i = 0; i < 400 && (rd(PSILCFG + 0x100) & (1u << 31)); i++) {
        run(1);
    }
    g_assert_cmphex(rd(PSILCFG + 0x100) & ((1u << 31) | (1u << 29)), ==, 0);
    return read ? rd(PSILCFG + 0x140) : 0;
}

static void fill(uint64_t a, int len, uint8_t seed)
{
    for (int i = 0; i < len; i++) {
        qtest_writeb(qts, a + i, (uint8_t)(seed + i * 7));
    }
}

static bool same(uint64_t a, uint64_t b, int len)
{
    g_autofree uint8_t *x = g_malloc(len);
    g_autofree uint8_t *y = g_malloc(len);

    qtest_memread(qts, a, x, len);
    qtest_memread(qts, b, y, len);
    return memcmp(x, y, len) == 0;
}

static bool all(uint64_t a, int len, uint8_t v)
{
    for (int i = 0; i < len; i++) {
        if (qtest_readb(qts, a + i) != v) {
            return false;
        }
    }
    return true;
}

/*
 * The loopback pair: Tx channel 10 (its ring 10 in RINGMEM(2), return
 * queue 600) paired over PSI-L to Rx channel 11 (flow 11: destination
 * queue 601, free queue 602, a message-mode ring).
 */
#define CH_TX  10
#define CH_RX  11
#define Q_TXRET  600u
#define Q_RXDST  601u
#define Q_FREE  602u

static int ntx;

static void pair_setup(uint32_t rcfg_extra)
{
    uint32_t src = PSIL_BASE + CH_TX, dst = (PSIL_BASE + CH_RX) | 0x8000, cap;

    ntx = 0;
    ring_setup(CH_TX, RINGMEM(2), QM_RING);
    ring_setup(Q_TXRET, RINGMEM(3), QM_RING);
    ring_setup(Q_RXDST, RINGMEM(4), QM_RING);
    ring_setup(Q_FREE, RINGMEM(5), QM_MSG);
    wr(UD_RFLOW + CH_RX * 0x40ULL + 0x00, Q_RXDST);                 /* RFA */
    wr(UD_RFLOW + CH_RX * 0x40ULL + 0x0c, (Q_FREE << 16) | Q_FREE);    /* RFD */
    wr(UD_RFLOW + CH_RX * 0x40ULL + 0x10, (Q_FREE << 16) | Q_FREE);    /* RFE */
    wr(UD_TCHAN + CH_TX * 0x100ULL + 0x00, (CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(UD_TCHAN + CH_TX * 0x100ULL + 0x14, Q_TXRET);
    wr(UD_TCHAN + CH_TX * 0x100ULL + 0x68, dst);
    wr(UD_RCHAN + CH_RX * 0x100ULL + 0x00,
       rcfg_extra | (CHAN_3RDP << 16) | (1u << 10) | 16);
    wr(UD_RCHAN + CH_RX * 0x100ULL + 0x14, Q_RXDST);
    wr(UD_RCHAN + CH_RX * 0x100ULL + 0x68, src);
    /* the pairing, as TISCI RM_PSIL_PAIR describes it */
    cap = psil_cmd(dst, 0x40, true, 0);
    psil_cmd(src, 0x0, false, (cap & 0x1f000000) | dst);
    psil_cmd(src, 0x1, false, cap & 0xff);
    psil_cmd(dst, 0x2, false, 0x80000000);
    psil_cmd(src, 0x2, false, 0x80000000);
    wr(UD_RCHANRT + CH_RX * 0x1000ULL, CTL_EN);
    wr(UD_TCHANRT + CH_TX * 0x1000ULL, CTL_EN);
}

/* TR packet descriptor: 64-byte records from +64, then the responses */
static void trpd(uint64_t d, int ntr, uint32_t retq)
{
    qtest_memset(qts, d, 0, 0x400);
    wr(d + 0, (3u << 30) | (uint32_t)(ntr - 1));
    wr(d + 4, (2u << 24) | 0x3fff);
    wr(d + 8, retq & 0xffff);
    for (int i = 0; i < ntr; i++) {
        wr(d + 64 + 64 * ntr + 4 * i, 0xffffffff);
    }
}

static uint32_t trpd_resp(uint64_t d, int ntr, int i)
{
    return rd(d + 64 + 64 * ntr + 4 * i);
}

/* TR i of a descriptor: a type 1 TR of one row of icnt0 bytes */
static void trpd_tr(uint64_t d, int i, uint32_t flags, uint64_t addr,
                    uint16_t icnt0)
{
    uint64_t a = d + 64 + 64 * i;

    wr(a + 0, flags);
    wr(a + 4, icnt0 | (1u << 16));
    qtest_writeq(qts, a + 8, addr);
}

/* a Tx descriptor of one TR: EOP comes with its last byte */
static void tx_tr(uint64_t d, uint64_t src, uint16_t len)
{
    trpd(d, 1, Q_TXRET);
    trpd_tr(d, 0, TRF_TYPE(1), src, len);
    qtest_writeq(qts, RINGMEM(2) + 8 * ntx++, d);
    wr(RA_RT + CH_TX * 0x1000ULL + 0x10, 1);           /* doorbell */
}

static void fq_push(uint64_t d)
{
    qtest_writeq(qts, RA_FIFO + Q_FREE * 0x1000ULL + FIFO_TAIL + 0x1f8, d);
}

static void test_udma_rx_ignore_short(void)
{
    qts = qtest_init(MACHINE_ARGS);
    pair_setup(RCFG_IGNORE_SHORT | RCFG_IGNORE_LONG);
    g_assert_cmphex(rd(UD_RCHAN + CH_RX * 0x100ULL) & 0xc000, ==, 0xc000);
    fill(BUF(0), 128, 3);
    qtest_memset(qts, BUF(8), 0xee, 0x1000);
    /* the Rx TR expects 128 bytes; the packet is 64 bytes long */
    trpd(DESC(8), 1, Q_RXDST);
    trpd_tr(DESC(8), 0, TRF_TYPE(1), BUF(8), 128);
    fq_push(DESC(8));
    tx_tr(DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(Q_TXRET) == 1);
    g_assert_cmpuint(ring_occ(Q_TXRET), ==, 1);
    run(20);
    /* no exception: the TR is not ended, its data is placed */
    g_assert_cmpuint(ring_occ(Q_RXDST), ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0), ==, 0xffffffff);
    g_assert_true(same(BUF(0), BUF(8), 64));
    g_assert_true(all(BUF(8) + 64, 64, 0xee));
    /* the next packet's 64 bytes complete it, with no error */
    tx_tr(DESC(1), BUF(0) + 64, 64);
    WAIT_FOR(ring_occ(Q_RXDST) == 1);
    g_assert_cmpuint(ring_occ(Q_RXDST), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(8), 1, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(8), 128));
    qtest_quit(qts);
    qts = NULL;
}

static void test_udma_rx_ignore_long(void)
{
    qts = qtest_init(MACHINE_ARGS);
    pair_setup(RCFG_IGNORE_SHORT | RCFG_IGNORE_LONG);
    fill(BUF(0), 64, 3);
    fill(BUF(1), 64, 77);
    qtest_memset(qts, BUF(8), 0xee, 0x2000);
    /* TR 0 (32 bytes) is marked EOP; the packet is 64 bytes long */
    trpd(DESC(8), 2, Q_RXDST);
    trpd_tr(DESC(8), 0, TRF_TYPE(1) | TRF_EOP, BUF(8), 32);
    trpd_tr(DESC(8), 1, TRF_TYPE(1), BUF(9), 64);
    fq_push(DESC(8));
    tx_tr(DESC(0), BUF(0), 64);
    WAIT_FOR(ring_occ(Q_TXRET) == 1);
    g_assert_cmpuint(ring_occ(Q_TXRET), ==, 1);
    run(20);
    /* no "long packet" exception on TR 0; the rest is not thrown away */
    g_assert_cmphex(trpd_resp(DESC(8), 2, 0) & 0xff, ==, 0);
    g_assert_true(same(BUF(0), BUF(8), 32));
    g_assert_true(all(BUF(8) + 32, 32, 0xee));
    g_assert_true(same(BUF(0) + 32, BUF(9), 32));
    g_assert_true(all(BUF(9) + 32, 32, 0xee));
    /* TR 1 has 32 of its 64 bytes: no "short packet" either, it waits */
    g_assert_cmpuint(ring_occ(Q_RXDST), ==, 0);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 1), ==, 0xffffffff);
    tx_tr(DESC(1), BUF(1), 32);
    WAIT_FOR(ring_occ(Q_RXDST) == 1);
    g_assert_cmpuint(ring_occ(Q_RXDST), ==, 1);
    g_assert_cmphex(trpd_resp(DESC(8), 2, 1) & 0xff, ==, 0);
    g_assert_true(same(BUF(1), BUF(9) + 32, 32));
    qtest_quit(qts);
    qts = NULL;
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-single-cases/dcc-all-instances",
                   test_dcc_all_instances);
    qtest_add_func("/j784s4-single-cases/pvu-chain-first",
                   test_pvu_chain_first);
    qtest_add_func("/j784s4-single-cases/qos-no-infra", test_qos_no_infra);
    qtest_add_func("/j784s4-single-cases/region-counts", test_region_counts);
    qtest_add_func("/j784s4-single-cases/cpts-add-val-32bit",
                   test_cpts_add_val_32bit);
    qtest_add_func("/j784s4-single-cases/r5-ecc-every-ram",
                   test_r5_ecc_every_ram);
    qtest_add_func("/j784s4-single-cases/udma-rx-ignore-short",
                   test_udma_rx_ignore_short);
    qtest_add_func("/j784s4-single-cases/udma-rx-ignore-long",
                   test_udma_rx_ignore_long);
    return g_test_run();
}
