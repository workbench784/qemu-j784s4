/*
 * QTest: J784S4 TRM SPRUJ52E 3.2.3 behaviour cases
 * that no other test shows.
 *
 * TRM SPRUJ52E 3.2.3, 3.2.3.1: the ISCs are configured only by the
 * DMSC. The four ISC blocks (CBASS_DATADEBUG0 0x458A0000, pulsar0_mem
 * 0x458C8000, pulsar1_periph_switch 0x458CA000, pulsar1_mem 0x458D8000)
 * lie in the DMSC's private space, firewall 639 (WKUP_SMS0_FWMGR_0)
 * region 6 (0x45800000-0x458FFFFF, TISCI "tifs,rwcd" alone). TIFS
 * (Priv-ID 202, secure) reads the workbook's resets and writes; the A72
 * (Priv-ID 1, non-secure and secure) and the MCU R5F (Priv-ID 96) are
 * refused: a read gives 0, a write is dropped, each is logged in
 * WKUP_SMS0_CBASS_GLB (Table 3-2 code 3, Priv-ID in no slot) and raised
 * to the DMSC. qtest's accesses are checked (check-other) as the master
 * other-privid / -secure / -user name, as in j784s4-fwl-test.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define REG(id, r, w)   (FW(id) + (r) * 0x20 + (w) * 4)
#define FW_CONTROL      0
#define FW_PERM0        1
#define FW_START_L      4
#define FW_END_L        6

#define GLB_SMS         0x45b00000ULL   /* WKUP_SMS0_CBASS_GLB: 639 */
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA2           0x34
#define DATA3           0x38
#define PEND_SET        0x40

/* An ISC region: CONTROL, START_ADDRESS_L (R/W), END_ADDRESS_L */
#define ISC_CTL         0x00
#define ISC_START_L     0x10
#define ISC_END_L       0x18

static const struct {
    uint64_t base;
    uint32_t privid;            /* the port's default Priv-ID (reset) */
} cbass_isc[] = {
    { 0x458a0000, 0xb1 },       /* CBASS_DATADEBUG0, DEBUGSS VBUSMR */
    { 0x458c8000, 0xd4 },       /* pulsar0_mem, R5FSS0 CPU0 RMST */
    { 0x458ca000, 0xd6 },       /* pulsar1_periph_switch, PBDG RMST0 */
    { 0x458d8000, 0xd6 },       /* pulsar1_mem, R5FSS1 CPU0 RMST */
};

/* The refused masters: Priv-ID, secure */
static const struct {
    int privid;
    bool secure;
} host[] = {
    { 1, false },               /* A72, EL1/EL2 non-secure */
    { 1, true },                /* A72, TF-A / OP-TEE */
    { 96, true },               /* MCU R5FSS0 core 0 */
};

static void who(QTestState *qts, int privid, bool secure)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", false);
}

static uint64_t blocked(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc/fwl', "
                         "'property': 'blocked' } }");
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/* DATA2 of a refused access: PRIV_ID 7:0, SECURE 8, PRIV 9, READ/WRITE */
static uint32_t data2(int privid, bool secure, bool write)
{
    return (uint32_t)privid | (secure ? 1u << 8 : 0) | 1u << 9 |
           (write ? 1u << 13 : 1u << 12);
}

static void test_isc_dmsc_only(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t n = 0;

    who(qts, 202, true);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, FW_CONTROL)), ==, 0x20a);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, FW_PERM0)), ==, 0xcabbbb);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, FW_START_L)), ==,
                    0x45800000);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, FW_END_L)), ==, 0x458fffff);

    for (int e = 0; e < ARRAY_SIZE(cbass_isc); e++) {
        uint64_t ctl = cbass_isc[e].base + ISC_CTL;
        uint64_t start = cbass_isc[e].base + ISC_START_L;
        uint32_t pid = cbass_isc[e].privid << 8;

        g_test_message("ISC 0x%" PRIx64, cbass_isc[e].base);
        /* TIFS: the resets, then its write lands */
        who(qts, 202, true);
        g_assert_cmphex(qtest_readl(qts, ctl), ==, pid);
        g_assert_cmphex(qtest_readl(qts, cbass_isc[e].base + ISC_END_L), ==,
                        0xfff);
        qtest_writel(qts, start, 0x12345000);
        g_assert_cmphex(qtest_readl(qts, start), ==, 0x12345000);
        g_assert_cmpuint(blocked(qts), ==, n);

        for (int h = 0; h < ARRAY_SIZE(host); h++) {
            int id = host[h].privid;
            bool sec = host[h].secure;

            who(qts, id, sec);
            /* a read: 0, logged with the address */
            g_assert_cmphex(qtest_readl(qts, ctl), ==, 0);
            g_assert_cmpuint(blocked(qts), ==, ++n);
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER0), ==,
                            1u << 24 | 639u << 8);
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER1), ==,
                            3u << 16);
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA0), ==,
                            (uint32_t)ctl);
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==,
                            data2(id, sec, false));
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + PEND_SET), ==, 1);
            qtest_readl(qts, GLB_SMS + DATA3);
            /* a write: dropped, logged */
            qtest_writel(qts, start, 0);
            g_assert_cmpuint(blocked(qts), ==, ++n);
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA0), ==,
                            (uint32_t)start);
            g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==,
                            data2(id, sec, true));
            qtest_readl(qts, GLB_SMS + DATA3);
        }

        /* nothing a host wrote landed */
        who(qts, 202, true);
        g_assert_cmphex(qtest_readl(qts, start), ==, 0x12345000);
        g_assert_cmphex(qtest_readl(qts, ctl), ==, pid);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-3.2.3-isc/isc-dmsc-only",
                   test_isc_dmsc_only);
    return g_test_run();
}
