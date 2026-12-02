/*
 * QTest: J784S4 TRM SPRUJ52E 3.2.1 behaviour case
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * /j784s4-trm-3.2.1-qos/qos-no-infra: TRM
 * 3.2.1's note puts no initiators, so no QoS, on INFRA_CBASS0 and
 * INFRA_NS_CBASS0. The SoC has exactly the twelve QoS blocks of the
 * workbook's sheets (hw/misc/ti-k3-cbass-qos.c.inc, children
 * "cbass-qos-<instance>" of /machine/soc), none of them an INFRA CBASS,
 * and the first MAP0 of WKUP_CBASS0 (0x45D00100) and MCU_CBASS0
 * (0x45D10100) reads its reset 7000h.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

static const char *const qos_blocks[] = {
    "WKUP_CBASS0", "MCU_CBASS0", "MCU_NAVSS0_MODSS", "NAVSS0_MODSS_CFG_0",
    "CBASS_IPPHY_SAFE0", "CBASS_RC0", "CBASS_HC2_0", "CBASS_DATADEBUG0",
    "pulsar1_mem_cbass0", "CBASS_AC_NONSAFE0", "pulsar0_mem_cbass0",
    "pulsar1_periph_switch_cbass0",
};

static void test_qos_no_infra(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    QDict *resp = qtest_qmp(qts, "{ 'execute': 'qom-list', 'arguments': "
                            "{ 'path': '/machine/soc' } }");
    QList *list = qdict_get_qlist(resp, "return");
    const QListEntry *e;
    bool seen[ARRAY_SIZE(qos_blocks)] = { false };
    int n = 0;

    g_assert_nonnull(list);
    QLIST_FOREACH_ENTRY(list, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));
        const char *name = qdict_get_str(d, "name");
        g_autofree char *up = NULL;

        if (!g_str_has_prefix(name, "cbass-qos-")) {
            continue;
        }
        n++;
        up = g_ascii_strup(name, -1);
        g_assert_null(strstr(up, "INFRA"));
        for (int i = 0; i < ARRAY_SIZE(qos_blocks); i++) {
            if (!strcmp(name + strlen("cbass-qos-"), qos_blocks[i])) {
                g_assert_false(seen[i]);
                seen[i] = true;
            }
        }
    }
    g_assert_cmpint(n, ==, ARRAY_SIZE(qos_blocks));
    for (int i = 0; i < ARRAY_SIZE(qos_blocks); i++) {
        g_assert_true(seen[i]);
    }
    qobject_unref(resp);
    g_assert_cmphex(qtest_readl(qts, 0x45d00100), ==, 0x7000);
    g_assert_cmphex(qtest_readl(qts, 0x45d10100), ==, 0x7000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-3.2.1-qos/qos-no-infra", test_qos_no_infra);
    return g_test_run();
}
