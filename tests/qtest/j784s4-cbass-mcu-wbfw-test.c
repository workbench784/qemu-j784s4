/*
 * QTest: the three firewalls of MCU_CBASS0 and WKUP_CBASS0 that the
 * register workbook has and the TRM appendix's firewall sheets leave out
 * (TRM SPRUJ52E 3.2.4; register workbook 20250808): 1269
 * IVDC_INFRA_SAFEG_VBUSP_32B_REF_MCU2MAIN_INFRA_SAFEG_CFG and 1270
 * IVDC_SOC_FW_SAFEG_VBUSP_32B_REF_FWMCU2MAIN_SAFEG_CFG (6_MCU_CBASS0), 179
 * IVDC_INFRA_SAFEG_VBUSP_32B_REF_WKUP2MAIN_INFRA_SAFEG_CFG (9_WKUP_CBASS0):
 * one region and three Priv-ID slots each.
 *
 * - resets: all 24 registers at the workbook's resets (generated table,
 *   j784s4-cbass-mcu-wbfw-regs.c.inc; region 0 resets to the safety
 *   gaskets' config blocks 0x40731000, 0x40732000, 0x42900000)
 * - fields: each register's R/W bits take ones and zeros, R bits keep
 *   their value (END_ADDRESS_L 11:0 = FFFh, START_ADDRESS_L 11:0 = 0),
 *   reserved bits read 0
 * - lock: CONTROL.LOCK (R/W1TS) freezes the region, LOCK included
 * - enforce: the region enabled for TIFS alone (Priv-ID 202) blocks an A72
 *   non-secure access (Priv-ID 1) to the firewall's range (its region
 *   resets, WORKBOOK_COVER in scripts/ti-dmsc-gen-fwl.py), logs it in the
 *   CBASS's _GLB (MCU_CBASS0_GLB 0x45B06000, WKUP_CBASS0_GLB 0x45B02000:
 *   HEADER0 firewall ID, HEADER1 code 3: no Priv-ID slot, DATA0 the
 *   address); TIFS passes; disabled, all pass.
 *
 * qtest's accesses are checked as TIFS's (check-other, Priv-ID 202,
 * secure, privileged) unless the test says otherwise, as in
 * j784s4-fwl-test.c.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

typedef struct {
    uint16_t fid;
    uint8_t rg;
    uint32_t addr, reset, rw, ro, w1ts;
} WbfwReg;

#include "j784s4-cbass-mcu-wbfw-regs.c.inc"

#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define REG(id, r, w)   (FW(id) + (r) * 0x20 + (w) * 4)
#define CONTROL 0
#define PERM0   1
#define START_L 4

#define GLB_WKUP        0x45b02000ULL   /* WKUP_CBASS0_GLB */
#define GLB_MCU         0x45b06000ULL   /* MCU_CBASS0_GLB */
#define HEADER0 0x24
#define HEADER1 0x28
#define DATA0   0x2c
#define DATA3   0x38

static void who(QTestState *qts, int privid, bool secure, bool user)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", user);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    who(qts, 202, true, false);
    return qts;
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

static bool is_control(const WbfwReg *r)
{
    return (r->addr & 0x1f) == 0;
}

static void test_resets(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(wbfw_regs); i++) {
        const WbfwReg *r = &wbfw_regs[i];
        uint32_t v = qtest_readl(qts, r->addr);

        if (v != r->reset) {
            g_test_message("firewall %u region %u 0x%08x: 0x%08x, "
                           "workbook 0x%08x", r->fid, r->rg, r->addr, v,
                           r->reset);
        }
        g_assert_cmphex(v, ==, r->reset);
    }
    qtest_quit(qts);
}

static void test_fields(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(wbfw_regs); i++) {
        const WbfwReg *r = &wbfw_regs[i];
        /* LOCK is tested in /lock: setting it would freeze the region */
        uint32_t ones = is_control(r) ? ~r->w1ts : 0xffffffffu;

        qtest_writel(qts, r->addr, ones);
        g_assert_cmphex(qtest_readl(qts, r->addr), ==, r->rw | r->ro);
        qtest_writel(qts, r->addr, 0);
        g_assert_cmphex(qtest_readl(qts, r->addr), ==, r->ro);
        qtest_writel(qts, r->addr, r->reset);
        g_assert_cmphex(qtest_readl(qts, r->addr), ==, r->reset);
    }
    qtest_quit(qts);
}

static void test_lock(void)
{
    static const int ids[] = { 1269, 1270, 179 };
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(ids); i++) {
        uint32_t s = qtest_readl(qts, REG(ids[i], 0, START_L));

        qtest_writel(qts, REG(ids[i], 0, CONTROL), 0x10);
        g_assert_cmphex(qtest_readl(qts, REG(ids[i], 0, CONTROL)), ==, 0x10);
        qtest_writel(qts, REG(ids[i], 0, START_L), s + 0x1000);
        g_assert_cmphex(qtest_readl(qts, REG(ids[i], 0, START_L)), ==, s);
        qtest_writel(qts, REG(ids[i], 0, PERM0), 0xc3ffff);
        g_assert_cmphex(qtest_readl(qts, REG(ids[i], 0, PERM0)), ==, 0);
        /* LOCK is write-1-to-set: 0 does not clear it */
        qtest_writel(qts, REG(ids[i], 0, CONTROL), 0);
        g_assert_cmphex(qtest_readl(qts, REG(ids[i], 0, CONTROL)), ==, 0x10);
    }
    qtest_quit(qts);
}

static void test_enforce(void)
{
    static const struct {
        int fid;
        uint64_t addr, glb;
    } c[] = {
        { 1269, 0x40731000, GLB_MCU },
        { 1270, 0x40732000, GLB_MCU },
        {  179, 0x42900000, GLB_WKUP },
    };
    QTestState *qts = start();

    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        uint64_t n = blocked(qts);
        uint32_t h0;

        /* disabled (reset): everyone passes */
        who(qts, 1, false, false);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(blocked(qts), ==, n);
        /* one slot, TIFS alone */
        who(qts, 202, true, false);
        qtest_writel(qts, REG(c[i].fid, 0, PERM0), 202u << 16 | 0xffff);
        qtest_writel(qts, REG(c[i].fid, 0, CONTROL), 0x20a);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(blocked(qts), ==, n);
        who(qts, 1, false, false);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(blocked(qts), ==, n + 1);
        who(qts, 202, true, false);
        h0 = qtest_readl(qts, c[i].glb + HEADER0);
        g_assert_cmphex(h0 >> 24, ==, 1);
        g_assert_cmpuint((h0 >> 8) & 0xffff, ==, c[i].fid);
        g_assert_cmphex(qtest_readl(qts, c[i].glb + HEADER1), ==, 3u << 16);
        g_assert_cmphex(qtest_readl(qts, c[i].glb + DATA0), ==,
                        (uint32_t)c[i].addr);
        qtest_readl(qts, c[i].glb + DATA3);     /* releases the logger */
        /* disabled again: passes */
        qtest_writel(qts, REG(c[i].fid, 0, CONTROL), 0);
        who(qts, 1, false, false);
        qtest_readl(qts, c[i].addr);
        g_assert_cmpuint(blocked(qts), ==, n + 1);
        who(qts, 202, true, false);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-mcu-wbfw/resets", test_resets);
    qtest_add_func("/j784s4-cbass-mcu-wbfw/fields", test_fields);
    qtest_add_func("/j784s4-cbass-mcu-wbfw/lock", test_lock);
    qtest_add_func("/j784s4-cbass-mcu-wbfw/enforce", test_enforce);
    return g_test_run();
}
