/*
 * QTest: J784S4 firewalls on the j784s4-evm machine (the implementer's
 * tests): system firmware's boot configuration as the CBASS_FW
 * registers show it, enforcement by Priv-ID, security and privilege, the
 * _GLB exception logger and its notification to the DMSC.
 *
 * TI's text: TRM SPRUJ52E 3.2.4.2.1 and Table 3-2; TISCI 12.02.03 J784S4
 * Firewall Descriptions; the register
 * workbook's CBASS_FW and _GLB sheets. qtest's own accesses are checked
 * (check-other) as TIFS's (Priv-ID 202, secure, privileged) unless
 * other-privid/-secure/-user say otherwise; /j784s4-fwl/secproxy-host
 * runs with check-other off, where qtest plays a host on the secure
 * proxies' RT/SCFG firewalls (qtest-host-fwls).
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "indep/firewall-indep-stub.h"

#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define REG(id, r, w)   (FW(id) + (r) * 0x20 + (w) * 4)
#define CONTROL 0
#define PERM0   1
#define PERM1   2
#define START_L 4
#define START_H 5
#define END_L   6
#define END_H   7

#define GLB_SMS         0x45b00000ULL   /* WKUP_SMS0_CBASS_GLB: 639 */
#define GLB_WKUP        0x45b02000ULL   /* WKUP_CBASS0_GLB */
#define HEADER0 0x24
#define HEADER1 0x28
#define DATA0   0x2c
#define DATA1   0x30
#define DATA2   0x34
#define DATA3   0x38
#define PEND_SET 0x40
#define PEND_CLR 0x44

#define WKUP_UART0      0x42300000ULL   /* firewall 160 */

static void who(QTestState *qts, int privid, bool secure, bool user);

/* qtest's accesses checked, as TIFS's (Priv-ID 202, secure, privileged) */
static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm %s", extra);

    who(qts, 202, true, false);
    return qts;
}

static void who(QTestState *qts, int privid, bool secure, bool user)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", user);
}

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/* TISCI soc_firewalls: 639 regions 0-2, 5140 region 0, an unlisted one */
static void test_boot_config(void)
{
    QTestState *qts = start("");

    g_assert_cmphex(qtest_readl(qts, REG(639, 0, CONTROL)), ==, 0x30a);
    g_assert_cmphex(qtest_readl(qts, REG(639, 0, PERM0)), ==, 0xcabbbb);
    g_assert_cmphex(qtest_readl(qts, REG(639, 0, START_L)), ==, 0x45000000);
    g_assert_cmphex(qtest_readl(qts, REG(639, 0, END_L)), ==, 0x45ffffff);
    g_assert_cmphex(qtest_readl(qts, REG(639, 1, CONTROL)), ==, 0x20a);
    g_assert_cmphex(qtest_readl(qts, REG(639, 1, PERM1)), ==, 0xc3ffff);
    g_assert_cmphex(qtest_readl(qts, REG(639, 1, START_L)), ==, 0x45d00000);
    g_assert_cmphex(qtest_readl(qts, REG(639, 2, PERM1)), ==, 0xc32222);
    /* CACHE_MODE 0 after boot (TI PDK safety-checker dump) */
    g_assert_cmphex(qtest_readl(qts, REG(5140, 0, CONTROL)), ==, 0x10a);
    g_assert_cmphex(qtest_readl(qts, REG(5140, 0, END_L)), ==, 0x707effff);
    /* U-Boot's CLEC region: not configured at boot */
    g_assert_cmphex(qtest_readl(qts, REG(5140, 3, CONTROL)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(5140, 3, END_L)), ==, 0xfff);
    /* workbook reset of an unconfigured region (DCC0, ID 64) */
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, START_L)), ==, 0x800000);
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, END_L)), ==, 0x800fff);
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, CONTROL)), ==, 0);
    /* START_ADDRESS_L 11:0 read 0, END_ADDRESS_L 11:0 FFFh; LOCK sticks */
    qtest_writel(qts, REG(64, 0, START_L), 0x12345678);
    qtest_writel(qts, REG(64, 0, END_L), 0x12346000);
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, START_L)), ==, 0x12345000);
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, END_L)), ==, 0x12346fff);
    qtest_writel(qts, REG(64, 0, CONTROL), 0xfffffc10);
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, CONTROL)), ==, 0x10);
    qtest_writel(qts, REG(64, 0, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(64, 0, CONTROL)), ==, 0x10);
    qtest_quit(qts);
}

/*
 * An A72 at EL1 non-secure (Priv-ID 1) reads the firewall registers,
 * TIFS's alone (639 region 3, "tifs,rwd"): dropped (reads 0), logged
 * in WKUP_SMS0_CBASS_GLB (Table 3-2), the notification raised to the
 * DMSC; reading DATA3 clears it. QoS (region 1, everyone) stays open;
 * the loggers are readable by everyone (region 2), not writable.
 */
static void test_block_and_log(void)
{
    QTestState *qts = start("");
    uint32_t pid = qtest_readl(qts, 0x45dc2000);

    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, REG(639, 1, CONTROL)), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER0), ==,
                    1u << 24 | 639u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA0), ==,
                    (uint32_t)REG(639, 1, CONTROL));
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA1), ==, 0);
    /* PRIV_ID 1, PRIV, READ */
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==, 0x1201);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + PEND_SET), ==, 1);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/dmsc", "fwl-exceptions"),
                     ==, 1);
    /* a second one is held while the first is pending */
    qtest_writel(qts, REG(639, 1, CONTROL), 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "held"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA3), ==, 4);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + PEND_CLR), ==, 0);
    /* now a write is logged: WRITE, code 7 is not it: Priv-ID first */
    qtest_writel(qts, REG(639, 1, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==, 0x2201);
    qtest_readl(qts, GLB_SMS + DATA3);
    /* QoS open to everyone; a logger read but not written */
    g_assert_cmphex(qtest_readl(qts, 0x45dc2000), ==, pid);
    qtest_writel(qts, GLB_SMS + 0x04, 0x55);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER1), ==, 7u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + 0x04), ==, 0);
    qtest_readl(qts, GLB_SMS + DATA3);
    /* TIFS writes the registers; the blocked write changed nothing */
    who(qts, 202, true, false);
    g_assert_cmphex(qtest_readl(qts, REG(639, 1, CONTROL)), ==, 0x20a);
    qtest_quit(qts);
}

/*
 * Regions programmed through the registers. WKUP_UART0 (firewall 160,
 * one region, three Priv-ID slots, protecting 0x42300000-0x423001ff):
 * Priv-ID slots, read/write, the secure/user groups. WKUP_CTRL_MMR0 (131,
 * 16 regions, 0x43000000-0x4301ffff): a foreground region over a
 * background one. The logger controls (DISABLE_F, DISABLE_PEND,
 * PEND_SET/CLEAR, DEST_ID) on WKUP_CBASS0_GLB.
 */
static void test_region_rules(void)
{
    QTestState *qts = start("");
    uint32_t lsr = qtest_readl(qts, WKUP_UART0 + 0x14);
    uint32_t pid = qtest_readl(qts, 0x43000000);

    /* UART: Priv-ID 96 (MCU R5) all, Priv-ID 1 non-secure privileged read */
    qtest_writel(qts, REG(160, 0, START_L), WKUP_UART0);
    qtest_writel(qts, REG(160, 0, END_L), WKUP_UART0);
    qtest_writel(qts, REG(160, 0, PERM0), 0x60ffff);
    qtest_writel(qts, REG(160, 0, PERM1), 0x010200);
    qtest_writel(qts, REG(160, 0, CONTROL), 0x20a);
    g_assert_cmphex(qtest_readl(qts, REG(160, 0, END_L)), ==, 0x42300fff);

    /* TIFS has no slot: code 3; PRIV_ID 202, SECURE, PRIV, READ */
    g_assert_cmphex(qtest_readl(qts, WKUP_UART0 + 0x14), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER0), ==,
                    1u << 24 | 160u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA0), ==,
                    (uint32_t)WKUP_UART0 + 0x14);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA2), ==, 0x13ca);
    qtest_readl(qts, GLB_WKUP + DATA3);

    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, WKUP_UART0 + 0x14), ==, lsr);
    qtest_writel(qts, WKUP_UART0 + 0x1c, 0x5a);         /* SCR */
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 7u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA2), ==, 0x2201);
    qtest_readl(qts, GLB_WKUP + DATA3);
    /* user mode: slot 1 has no non-secure user bits */
    who(qts, 1, false, true);
    qtest_readl(qts, WKUP_UART0 + 0x14);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 6u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA2), ==, 0x1001);
    qtest_readl(qts, GLB_WKUP + DATA3);
    /* MCU R5 (Priv-ID 96) secure: everything */
    who(qts, 96, true, false);
    qtest_writel(qts, WKUP_UART0 + 0x1c, 0x5a);
    g_assert_cmphex(qtest_readl(qts, WKUP_UART0 + 0x1c), ==, 0x5a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 3);

    /* CTRL_MMR: background everyone read, foreground page 0 Priv-ID 96 */
    who(qts, 202, true, false);
    qtest_writel(qts, REG(131, 1, START_L), 0x43000000);
    qtest_writel(qts, REG(131, 1, END_L), 0x4301ffff);
    qtest_writel(qts, REG(131, 1, PERM0), 0xc32222);
    qtest_writel(qts, REG(131, 1, CONTROL), 0x30a);
    qtest_writel(qts, REG(131, 2, START_L), 0x43000000);
    qtest_writel(qts, REG(131, 2, END_L), 0x43000000);
    qtest_writel(qts, REG(131, 2, PERM0), 0x60ffff);
    qtest_writel(qts, REG(131, 2, CONTROL), 0x20a);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, 0x43000000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER0), ==,
                    1u << 24 | 131u << 8);
    qtest_readl(qts, GLB_WKUP + DATA3);
    qtest_readl(qts, 0x43001000);
    qtest_writel(qts, 0x43001000, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 7u << 16);
    qtest_readl(qts, GLB_WKUP + DATA3);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 5);
    who(qts, 202, true, false);
    qtest_writel(qts, REG(131, 2, CONTROL), 0);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, 0x43000000), ==, pid);

    /* DISABLE_PEND: logged, no notification; DISABLE_F: not logged */
    who(qts, 202, true, false);
    qtest_writel(qts, GLB_WKUP + 0x20, 2);
    qtest_readl(qts, WKUP_UART0 + 0x14);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 3u << 16);
    qtest_writel(qts, GLB_WKUP + 0x20, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + PEND_SET), ==, 1);
    qtest_writel(qts, GLB_WKUP + PEND_CLR, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + PEND_SET), ==, 0);
    qtest_writel(qts, GLB_WKUP + 0x20, 1);
    qtest_writel(qts, GLB_WKUP + 0x04, 0x3c);           /* DEST_ID */
    qtest_readl(qts, WKUP_UART0 + 0x14);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA0), ==,
                    (uint32_t)WKUP_UART0 + 0x14);
    qtest_writel(qts, GLB_WKUP + 0x20, 0);
    qtest_writel(qts, GLB_WKUP + PEND_SET, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + PEND_CLR), ==, 1);
    qtest_writel(qts, GLB_WKUP + PEND_CLR, 1);
    qtest_readl(qts, WKUP_UART0 + 0x18);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER0), ==,
                    1u << 24 | 160u << 8 | 0x3c);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA0), ==,
                    (uint32_t)WKUP_UART0 + 0x18);
    qtest_readl(qts, GLB_WKUP + DATA3);

    /* region disabled again: open */
    qtest_writel(qts, REG(160, 0, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_UART0 + 0x14), ==, lsr);

    /* a system reset: boot configuration again, regions and logs cleared */
    qtest_writel(qts, REG(160, 0, CONTROL), 0x20a);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, REG(160, 0, CONTROL)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(131, 1, CONTROL)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + 0x04), ==, 0);
    qtest_quit(qts);
}

/* -global ti-j784s4-fwl.enforce=off: nothing checked */
/*
 * TRM 3.2.4.2.1 "All regions are disabled": code 1 once a region's ENABLE
 * holds a value other than 0 and 0xA; every ENABLE at 0 (reset, and U-Boot's
 * remove_fwl_configs writing CONTROL 0) passes (HW-VERIFY(bus) in
 * hw/arm/ti-j784s4-fwl.c fwl_armed()).
 */
static void test_all_disabled(void)
{
    QTestState *qts = start("");
    uint32_t lsr = qtest_readl(qts, WKUP_UART0 + 0x14);

    /* firewall 160: every region at reset, ENABLE 0: open */
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);
    qtest_writel(qts, REG(160, 0, CONTROL), 0x5);
    g_assert_cmphex(qtest_readl(qts, REG(160, 0, CONTROL)), ==, 0x5);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, WKUP_UART0 + 0x14), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER0), ==,
                    1u << 24 | 160u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 1u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + DATA0), ==,
                    (uint32_t)WKUP_UART0 + 0x14);
    qtest_readl(qts, GLB_WKUP + DATA3);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    who(qts, 202, true, false);
    qtest_writel(qts, REG(160, 0, CONTROL), 0);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, WKUP_UART0 + 0x14), ==, lsr);

    /* U-Boot's removal of 1050 region 1 (boot 0x20a, everyone): still open */
    who(qts, 202, true, false);
    qtest_writel(qts, 0x41c00100, 0x5eed0001);
    qtest_writel(qts, REG(1050, 1, CONTROL), 0);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, 0x41c00100), ==, 0x5eed0001);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    qtest_quit(qts);
}

static void test_enforce_off(void)
{
    QTestState *qts = start("-global ti-j784s4-fwl.enforce=off");

    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, REG(639, 1, CONTROL)), ==, 0x20a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);
    qtest_quit(qts);
}

/* the _GLB loggers' PIDs from the workbook */
static void test_glb_pids(void)
{
    QTestState *qts = start("");

    g_assert_cmphex(qtest_readl(qts, 0x45b24000), ==, 0x6600d101);
    g_assert_cmphex(qtest_readl(qts, 0x45b22800), ==, 0x66000902);
    g_assert_cmphex(qtest_readl(qts, 0x45bc0400), ==, 0x66083101);
    g_assert_cmphex(qtest_readl(qts, 0x45b04000), ==, 0x66008901);
    g_assert_cmphex(qtest_readl(qts, 0x45b24000 + HEADER0), ==, 0);
    qtest_quit(qts);
}

/*
 * The secure proxies' RT and SCFG: firewalls 4688 / 4704 (NAVSS0) and
 * 6152 / 6156 (MCU NAVSS0), TIFS's from boot with "tifs,rwcd" and
 * "everyone,r" (TISCI 12.02.03 J784S4 Firewall Descriptions). With
 * check-other off, qtest plays a TISCI host there (qtest-host-fwls; Priv
 * ID 1, non-secure, privileged): its reads pass, its writes are blocked
 * (code 7) and logged in NAVSS0_MODSS_DMSC_GLB / MCU_NAVSS0_MODSS_DMSC_GLB
 * with that identity. The target data's per-thread firewall (4720: thread
 * 343 TIFS's) stays unchecked for qtest. qtest-host-fwls "" gives qtest's
 * old unchecked writes back; through check-other an A72's write is
 * blocked the same way and TIFS's lands.
 */
#define SP0_RT(t)       (0x32400000ULL + 0x1000ULL * (t))
#define SP0_CTL(t)      (0x32801000ULL + 0x1000ULL * (t))
#define SP0_DATA(t, w)  (0x32c00000ULL + 0x1000ULL * (t) + 4 * (w))
#define SPM_CTL(t)      (0x2a401000ULL + 0x1000ULL * (t))
#define GLB_NAVSS0      0x45b0a000ULL   /* NAVSS0_MODSS_DMSC_GLB: 4704 */
#define GLB_MCU_NAVSS   0x45b04000ULL   /* MCU_NAVSS0_MODSS_DMSC_GLB: 6156 */

static void host_fwls(QTestState *qts, const char *v, bool ok)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc/fwl', 'property': "
                         "'qtest-host-fwls', 'value': %s } }", v);

    g_assert_cmpint(qdict_haskey(r, "error"), ==, !ok);
    qobject_unref(r);
}

static void test_secproxy_host(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t rt13;
    uint64_t chk;
    uint32_t thr14 = qtest_readl(qts, SP0_RT(14) + 4);
    uint32_t ctl13 = qtest_readl(qts, SP0_CTL(13));

    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);
    /* SCFG THREAD_CTL of a free thread (200): blocked, logged by 4704 */
    qtest_writel(qts, SP0_CTL(200), 0x80050003);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(200)), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_NAVSS0 + HEADER0), ==,
                    1u << 24 | 4704u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_NAVSS0 + HEADER1), ==, 7u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_NAVSS0 + DATA0), ==,
                    (uint32_t)SP0_CTL(200));
    /* PRIV_ID 1, non-secure, PRIV, WRITE */
    g_assert_cmphex(qtest_readl(qts, GLB_NAVSS0 + DATA2), ==, 0x2201);
    g_assert_cmphex(qtest_readl(qts, GLB_NAVSS0 + DATA3), ==, 4);
    /*
     * RT: thread 13 put in error (a read of the outbound thread, through
     * the target data): the host's write of 0 does not clear it; THR of
     * thread 14 stays too
     */
    qtest_readl(qts, SP0_DATA(13, 1));
    rt13 = qtest_readl(qts, SP0_RT(13));
    g_assert_cmphex(rt13 >> 31, ==, 1);
    qtest_writel(qts, SP0_RT(13), 0);
    qtest_writel(qts, SP0_RT(14) + 4, 0x5);
    g_assert_cmphex(qtest_readl(qts, SP0_RT(13)), ==, rt13);
    g_assert_cmphex(qtest_readl(qts, SP0_RT(14) + 4), ==, thr14);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(13)), ==, ctl13);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 3);
    qtest_readl(qts, GLB_NAVSS0 + DATA3);
    /* MCU NAVSS0: SCFG THREAD_CTL of free thread 40, logged by 6156 */
    qtest_writel(qts, SPM_CTL(40), 0x80050003);
    g_assert_cmphex(qtest_readl(qts, SPM_CTL(40)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU_NAVSS + HEADER0), ==,
                    1u << 24 | 6156u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU_NAVSS + DATA2), ==, 0x2201);
    qtest_readl(qts, GLB_MCU_NAVSS + DATA3);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 4);
    /*
     * target data: not checked for qtest (nor counted in "checked"),
     * TIFS's thread 343 included; RT (4688 and 4704) counts once
     */
    chk = qom_u64(qts, "/machine/soc/fwl", "checked");
    qtest_writel(qts, SP0_DATA(343, 1), 0x1234);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 4);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "checked"), ==, chk);
    qtest_readl(qts, SP0_RT(14) + 4);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "checked"), ==,
                     chk + 1);

    /* a bad or unmapped Firewall ID is refused, the list kept */
    host_fwls(qts, "x", false);
    host_fwls(qts, "4688,4703", false);
    qtest_writel(qts, SP0_CTL(200), 0x00050003);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(200)), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 5);
    qtest_readl(qts, GLB_NAVSS0 + DATA3);

    /* the list emptied: qtest unchecked again, the write lands */
    host_fwls(qts, "", true);
    qtest_writel(qts, SP0_CTL(200), 0x00050003);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(200)), ==, 0x00050003);
    qtest_writel(qts, SP0_CTL(200), 0);
    host_fwls(qts, "4688, 4704,6152,6156", true);
    qtest_writel(qts, SP0_CTL(200), 0x00050003);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(200)), ==, 0);

    /* check-other: an A72 is blocked the same way, TIFS writes */
    who(qts, 1, false, false);
    qtest_writel(qts, SP0_CTL(200), 0x00050003);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(200)), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 7);
    who(qts, 202, true, false);
    qtest_writel(qts, SP0_CTL(200), 0x00050003);
    g_assert_cmphex(qtest_readl(qts, SP0_CTL(200)), ==, 0x00050003);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 7);
    qtest_quit(qts);
}

/*
 * TI's k3conf as host 14 (A72_4) from Linux user space: qtest plays an
 * A72 at EL0 non-secure (Priv ID 1, user) through firewall 4720, the
 * main proxy's target data. TISCI VERSION (0x0002, ACK requested) on
 * thread 23 (A72_4 low_priority) gets its answer on thread 21 (A72_4
 * response). A72_2's thread 13 (TISCI: a72_non_secure_supervisor,
 * "rwcd") takes the user write too: CONTROL is 0xA after boot (CACHE_MODE
 * 0, TI PDK's dump), and a supervisor C bit opens the world's read and
 * write checks (TRM 3.2.4.2.1); TIFS's thread 343 blocks it (Priv-ID).
 */
static void test_k3conf_host14(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t blocked = qom_u64(qts, "/machine/soc/fwl", "blocked");
    uint32_t hdr;

    host_fwls(qts, "4720", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'qtest-host-privid', 'value': 1 } }"));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "qtest-host-secure", false);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "qtest-host-user", true);
    g_assert_cmphex(qtest_readl(qts, SP0_RT(21)) & 0xff, ==, 0);
    qtest_writel(qts, SP0_DATA(23, 1), 0x0002 | 14u << 16 | 0x5au << 24);
    qtest_writel(qts, SP0_DATA(23, 2), 1u << 1);
    for (int w = 3; w < 16; w++) {
        qtest_writel(qts, SP0_DATA(23, w), 0);
    }
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);
    /* the answer comes in virtual time, as tisci-indep waits for it */
    for (int i = 0; i < 50 && !(qtest_readl(qts, SP0_RT(21)) & 0xff); i++) {
        qtest_clock_step(qts, 100000);
    }
    g_assert_cmphex(qtest_readl(qts, SP0_RT(21)) & 0xff, ==, 1);
    hdr = qtest_readl(qts, SP0_DATA(21, 1));
    g_assert_cmphex(hdr & 0xffff, ==, 0x0002);
    g_assert_cmphex((hdr >> 16) & 0xff, ==, 14);
    g_assert_cmphex(hdr >> 24, ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, SP0_DATA(21, 2)) & (1u << 1), ==,
                    1u << 1);
    for (int w = 3; w < 16; w++) {
        qtest_readl(qts, SP0_DATA(21, w));
    }
    g_assert_cmphex(qtest_readl(qts, SP0_RT(21)) & 0xff, ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);
    /* A72_2's thread 13: its slot's C bit lets the user write through */
    qtest_writel(qts, SP0_DATA(13, 1), 0x0002 | 12u << 16);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked);
    /* TIFS's thread 343: another Priv-ID, blocked */
    qtest_writel(qts, SP0_DATA(343, 1), 0x0002 | 14u << 16);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==,
                     blocked + 1);
    qtest_quit(qts);
}

/*
 * After boot, as TI's PDK safety-checker dump (safety_checkers_regcfg.h)
 * reads the registers: CACHE_MODE 0, 4394 locked, INTA 4320 VINTs 0-1
 * TIFS's alone; the RM board configuration's grants (TISCI BOARDCFG_RM):
 * Linux's (host 12, Priv-ID 1, non-secure supervisor) tchan 4, VINT 56 and
 * ring 878; tchan 10 (no host in the RM table) keeps TISCI's "tifs,r";
 * ring monitors TISCI's "everyone,r".
 */
static void test_after_boot(void)
{
    QTestState *qts = start("");

    g_assert_cmphex(qtest_readl(qts, REG(4160, 0, CONTROL)), ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, REG(4394, 0, CONTROL)), ==, 0x1a);
    qtest_writel(qts, REG(4394, 0, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(4394, 0, CONTROL)), ==, 0x1a);
    g_assert_cmphex(qtest_readl(qts, REG(5140, 19, 3)), ==, 0x600b0b);
    for (int ch = 0; ch < 2; ch++) {
        g_assert_cmphex(qtest_readl(qts, REG(4320, ch, CONTROL)), ==, 0xa);
        g_assert_cmphex(qtest_readl(qts, REG(4320, ch, PERM0)), ==, 0xcabbbb);
        g_assert_cmphex(qtest_readl(qts, REG(4320, ch, PERM1)), ==, 0xc30000);
    }
    g_assert_cmphex(qtest_readl(qts, REG(4320, 56, CONTROL)), ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, REG(4320, 56, PERM0)), ==, 0x010b00);
    g_assert_cmphex(qtest_readl(qts, REG(4320, 56, PERM1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4368, 4, PERM0)), ==, 0x010b00);
    /* tchan 1 is the main R5F core 0's (host 35, Priv-ID 212) */
    g_assert_cmphex(qtest_readl(qts, REG(4368, 1, PERM0)), ==, 0xd4bb00);
    g_assert_cmphex(qtest_readl(qts, REG(4368, 10, CONTROL)), ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, REG(4368, 10, PERM0)), ==, 0xca2222);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 878, PERM0)), ==, 0x010b00);
    g_assert_cmphex(qtest_readl(qts, REG(4128, 878, PERM0)), ==, 0x010b00);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 1024, PERM0)), ==, 0xc32222);
    /* channels have no address words */
    g_assert_cmphex(qtest_readl(qts, REG(4320, 0, END_L)), ==, 0);

    /* Linux reads its VINT 56's status; tchan 10's page is TIFS's */
    who(qts, 1, false, false);
    qtest_readl(qts, 0x33d00000ULL + 56 * 0x1000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);
    qtest_readl(qts, 0x35000000ULL + 10 * 0x1000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    /* the main R5F core 0 (host 35, Priv-ID 212, non-secure) its tchan 14 */
    who(qts, 212, false, false);
    qtest_readl(qts, 0x35000000ULL + 14 * 0x1000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    qtest_readl(qts, 0x35000000ULL + 4 * 0x1000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 2);
    qtest_quit(qts);
}

/* The workbook's firewalls the appendix sheets lack: their resets */
static void test_workbook_only(void)
{
    QTestState *qts = start("");
    static const struct { int id; uint32_t lo; } fw[] = {
        { 179, 0x42900000 }, { 2444, 0x033b0000 }, { 2586, 0x02afe000 },
        { 2817, 0x02610000 }, { 2818, 0x02612000 }, { 2819, 0x02614000 },
        { 2824, 0x03330000 },
    };

    for (int i = 0; i < ARRAY_SIZE(fw); i++) {
        g_assert_cmphex(qtest_readl(qts, REG(fw[i].id, 0, START_L)), ==,
                        fw[i].lo);
        g_assert_cmphex(qtest_readl(qts, REG(fw[i].id, 0, END_L)), ==,
                        fw[i].lo | 0xfff);
        qtest_writel(qts, REG(fw[i].id, 0, PERM0), 0xc3ffff);
        g_assert_cmphex(qtest_readl(qts, REG(fw[i].id, 0, PERM0)), ==,
                        0xc3ffff);
    }
    /* 2551 has 24 regions; 2713 12 */
    g_assert_cmphex(qtest_readl(qts, REG(2713, 11, END_L)) & 0xfff, ==,
                    0xfff);
    qtest_writel(qts, REG(2551, 23, 3), 0xc31111);
    g_assert_cmphex(qtest_readl(qts, REG(2551, 23, 3)), ==, 0xc31111);
    qtest_quit(qts);
}

/* TRM 3.2.4.1: an access to two overlapping regions of a kind is an error */
static void test_overlap(void)
{
    QTestState *qts = start("");
    const uint64_t a = 0x43001000;     /* a WKUP CTRL_MMR page (131) */

    for (int r = 1; r < 3; r++) {
        qtest_writel(qts, REG(131, r, START_L), a);
        qtest_writel(qts, REG(131, r, END_L), a);
        qtest_writel(qts, REG(131, r, PERM0), 0xc3ffff);
    }
    qtest_writel(qts, REG(131, 1, CONTROL), 0x20a);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);
    who(qts, 202, true, false);
    qtest_writel(qts, REG(131, 2, CONTROL), 0x20a);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_WKUP + HEADER1), ==, 2u << 16);
    qtest_readl(qts, GLB_WKUP + DATA3);
    /* one of them background: the foreground decides */
    who(qts, 202, true, false);
    qtest_writel(qts, REG(131, 2, CONTROL), 0x30a);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    /* two background regions and no foreground: an error */
    who(qts, 202, true, false);
    qtest_writel(qts, REG(131, 1, CONTROL), 0x30a);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 2);
    qtest_quit(qts);
}

/*
 * TRM 3.2.4.2 (intro): a Memory/Data firewall has 1 or 3 Priv-ID slots per
 * region, by its placement. Appendix 20250628 sheet 005: firewall 288
 * (COMPUTE_CLUSTER0_DRU0, MMR_DRU0_MMR_CFG_DRU 0x6D000000-0x6D003FFF, 2
 * regions) has 1, firewall 160 (WKUP_UART0) 3. The same slot words on both:
 * slot 0 for Priv-ID 96, slot 1 for Priv-ID 1. Firewall 160 lets Priv-ID 1
 * in through slot 1; 288 has no slot 1, so Priv-ID 1 is not authorized
 * (Table 3-2 code 3), logged in 288's logger (Table 2-1
 * COMPUTE_CLUSTERHP0_VBUSP_DRU0_MMR_FW_DRU_MMR_FW_GLB 0x45BC8000) with
 * SRC_ID 288; Priv-ID 96 (slot 0) passes.
 */
#define GLB_DRU0        0x45bc8000ULL

static void test_one_slot(void)
{
    QTestState *qts = start("");
    const uint64_t a = 0x6d000000;

    for (int k = 0; k < 2; k++) {
        int id = k ? 288 : 160;
        uint32_t lo = k ? (uint32_t)a : (uint32_t)WKUP_UART0;

        qtest_writel(qts, REG(id, 0, START_L), lo);
        qtest_writel(qts, REG(id, 0, END_L), lo);
        qtest_writel(qts, REG(id, 0, PERM0), 0x60ffff);
        qtest_writel(qts, REG(id, 0, PERM1), 0x01ffff);
        qtest_writel(qts, REG(id, 0, CONTROL), 0x20a);
    }
    who(qts, 1, false, false);
    qtest_readl(qts, WKUP_UART0 + 0x14);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);
    qtest_readl(qts, a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER0), ==,
                    1u << 24 | 288u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA0), ==, (uint32_t)a);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    who(qts, 96, true, false);
    qtest_readl(qts, a);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 10.4.1: a channel firewall guards each DRU channel; appendix
 * 20250628 sheet 006: channelized firewalls 304 (DRU0, 0x4504C000), 368,
 * 400, 432, 464 (DRU4-7), 32 channels of 256 bytes over DRU_ATOMIC
 * 0x80000-0x81FFF of the DRU (CHATOMIC, 0x100 a channel), one Priv-ID slot.
 * A disabled channel passes; an enabled one checks its slot (Table 3-2
 * code 3) and logs in the DRU's MMR_FW _GLB (HW-VERIFY(bus) in
 * scripts/ti-dmsc-gen-fwl.py); its neighbours stay open, and the region
 * firewall 288 over the same words, all its regions disabled, passes.
 */
#define GLB_DRU4        0x45bd8000ULL

static void test_dru_atomic(void)
{
    QTestState *qts = start("");
    const uint64_t a = 0x6d080000 + 3 * 0x100;     /* DRU0 channel 3 */
    const uint64_t a4 = 0x68a80000 + 31 * 0x100;   /* DRU4 channel 31 */

    who(qts, 1, false, false);
    qtest_readl(qts, a);
    qtest_readl(qts, a4);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 0);

    who(qts, 202, true, false);
    qtest_writel(qts, REG(304, 3, PERM0), 0x60ffff);
    qtest_writel(qts, REG(304, 3, CONTROL), 0x20a);
    qtest_writel(qts, REG(368, 31, PERM0), 0x60ffff);
    qtest_writel(qts, REG(368, 31, CONTROL), 0x20a);
    g_assert_cmphex(qtest_readl(qts, REG(304, 3, PERM0)), ==, 0x60ffff);

    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, a + 0x10), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER0), ==,
                    1u << 24 | 304u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA0), ==,
                    (uint32_t)(a + 0x10));
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA2), ==, 0x1201);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    /* a write is blocked too (WRITE); channels 2 and 4 stay open */
    qtest_writel(qts, a, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 2);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA2), ==, 0x2201);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    qtest_readl(qts, a - 0x100);
    qtest_readl(qts, a + 0x100);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 2);
    /* DRU4's firewall 368, logged in DRU4's MMR_FW _GLB */
    qtest_readl(qts, a4 + 0xfc);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 3);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU4 + HEADER0), ==,
                    1u << 24 | 368u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU4 + DATA0), ==,
                    (uint32_t)(a4 + 0xfc));
    qtest_readl(qts, GLB_DRU4 + DATA3);
    qtest_readl(qts, a4 - 0x100);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 3);

    /* the slot's Priv-ID 96 passes */
    who(qts, 96, true, false);
    qtest_readl(qts, a + 0x10);
    qtest_readl(qts, a4);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 3);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 10.4.3.6: the DRU's channelized firewall guards, per channel,
 * DRU_CHRT_CTL_j and DRU_CHRT_SWTRIG_j and the TR submission registers (the
 * atomic set, test_dru_atomic, and the nonatomic sets
 * DRU_SUBMIT_WORD0_1_j_k to WORD14_15_j_k); where the region firewall
 * overlaps it, both checks must pass for the register update; a refused
 * access gets a protection error, which wins over the DRU's own address
 * error. DRU0 (0x6D000000): CHRT channel j at +0x60000 + 0x100 j (CTL +0,
 * SWTRIG +8, STATUS_DET +0x10 unguarded), CHCORE at +0xA0000 + 0x100 j
 * (sets at +0, +0x40, +0x80; the fourth 0x40 slot is no register and
 * unguarded). HW-VERIFY(bus) in scripts/ti-dmsc-gen-fwl.py (DRU_CHAN_GUARD).
 */
#define DRU0_CHRT(j)    (0x6d060000ULL + (j) * 0x100)
#define DRU0_CHCORE(j)  (0x6d0a0000ULL + (j) * 0x100)

static void test_dru_chan_regs(void)
{
    QTestState *qts = start("");

    /* firewall 304 channel 3: one slot, Priv-ID 96 only */
    qtest_writel(qts, REG(304, 3, PERM0), 0x60ffff);
    qtest_writel(qts, REG(304, 3, CONTROL), 0x20a);

    /* Priv-ID 1: channel 3's CTL, SWTRIG and set 0-2 are refused */
    who(qts, 1, false, false);
    qtest_writel(qts, DRU0_CHRT(3), 0x80000000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER0), ==,
                    1u << 24 | 304u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA0), ==,
                    (uint32_t)DRU0_CHRT(3));
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA2), ==, 0x2201);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    qtest_writel(qts, DRU0_CHRT(3) + 8, 1);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 2);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    /*
     * word 0 of set 2: the channel is not enabled, so the DRU would answer
     * with an address error; the firewall's protection error comes first
     * and is logged with SRC_ID 304
     */
    qtest_writel(qts, DRU0_CHCORE(3) + 0x80, 0x8);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 3);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER0), ==,
                    1u << 24 | 304u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + DATA0), ==,
                    (uint32_t)(DRU0_CHCORE(3) + 0x80));
    qtest_readl(qts, GLB_DRU0 + DATA3);
    qtest_readl(qts, DRU0_CHCORE(3) + 0x3c);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 4);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    /* not guarded: STATUS_DET, the fourth slot, channels 2 and 4 */
    qtest_readl(qts, DRU0_CHRT(3) + 0x10);
    qtest_writel(qts, DRU0_CHCORE(3) + 0xc0, 0);
    qtest_readl(qts, DRU0_CHRT(2));
    qtest_readl(qts, DRU0_CHRT(4));
    qtest_readl(qts, DRU0_CHCORE(4));
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 4);
    /* the refused CTL write never reached the DRU */
    who(qts, 96, true, false);
    g_assert_cmphex(qtest_readl(qts, DRU0_CHRT(3)), ==, 0);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 4);

    /*
     * Region firewall 288 region 0 over the CHRT block, one slot for
     * Priv-ID 1 only: now 288 refuses Priv-ID 96 (304 lets it in) and
     * 304 refuses Priv-ID 1 (288 lets it in)
     */
    who(qts, 202, true, false);
    qtest_writel(qts, REG(288, 0, START_L), 0x6d060000);
    qtest_writel(qts, REG(288, 0, END_L), 0x6d07f000);
    qtest_writel(qts, REG(288, 0, PERM0), 0x01ffff);
    qtest_writel(qts, REG(288, 0, CONTROL), 0x20a);
    who(qts, 96, true, false);
    qtest_writel(qts, DRU0_CHRT(3), 0x80000000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 5);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER0), ==,
                    1u << 24 | 288u << 8);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    who(qts, 1, false, false);
    qtest_writel(qts, DRU0_CHRT(3), 0x80000000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 6);
    g_assert_cmphex(qtest_readl(qts, GLB_DRU0 + HEADER0), ==,
                    1u << 24 | 304u << 8);
    qtest_readl(qts, GLB_DRU0 + DATA3);
    /* channel 2 (no 304 check) under 288: Priv-ID 1 passes */
    qtest_readl(qts, DRU0_CHRT(2));
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 6);

    /* both pass: 288's slot opened to every Priv-ID (C3h) */
    who(qts, 202, true, false);
    qtest_writel(qts, REG(288, 0, PERM0), 0xc3ffff);
    who(qts, 96, true, false);
    qtest_writel(qts, DRU0_CHRT(3), 0x80000000);
    g_assert_cmphex(qtest_readl(qts, DRU0_CHRT(3)), ==, 0x80000000);
    g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 6);
    qtest_quit(qts);
}

/* NAVSS0 MSRAM: 64 KB of RAM at 0x30000000, 0 after reset (workbook) */
static void test_navss_msram(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, 0x30000000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x30008000), ==, 0);
    g_assert_cmphex(qtest_readl(qts, 0x3000fffc), ==, 0);
    qtest_writel(qts, 0x30000000, 0x12345678);
    qtest_writel(qts, 0x3000fffc, 0x9abcdef0);
    g_assert_cmphex(qtest_readl(qts, 0x30000000), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, 0x3000fffc), ==, 0x9abcdef0);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 3.2.4: a transaction a firewall refuses is dropped; 3.2.4.2.1:
 * the firewall gives the host (the CBASS or bridge that presents the
 * transaction) a block indication, so the initiator gets an error response
 * and no completion. An A72 load that firewall 1050 (MCU_MSRAM_1MB0, RAM
 * 0x41C00000-0x41CFFFFF, appendix 20250628 sheet 005) refuses for its
 * Priv-ID (1; the region's one slot holds Priv-ID 96) takes a synchronous
 * external abort (Arm ARM: ESR_EL3 EC 25h, a data abort taken without a
 * change of EL; DFSC 10h, synchronous external abort; WnR 0), returns no
 * data, and is logged in MCU_CBASS0_GLB (0x45B06000, Table 2-2) with
 * Table 3-2 code 3. With Priv-ID 1 in the slot the same load completes.
 * The A72 runs the firewall-indep EL3 stub (tests/qtest/indep/
 * gen-firewall-indep-stub.py), mode 0: secure EL3, MMU off.
 * HW-VERIFY(bus): the A72 reports a load a firewall refuses as a synchronous external abort (ESR EC 25h at EL3, DFSC 10h); TI: TRM 3.2.4.2.1 says the firewall gives the host a block indication, silent on what the A72 sees; check: in TF-A at EL3 on the EVM, set MCU MSRAM firewall 1050 region 1 to a single slot for Priv-ID 96 (0x45106820 CONTROL 0, 0x45106824 = 0x0060FFFF, 0x45106828/2C = 0, CONTROL 0x20A), load from 0x41C00100 and read ESR_EL3 in the synchronous exception handler, then 0x45B06024/0x45B06028 (HEADER0 0x01041A00, HEADER1 0x00030000)
 */
#define MSRAM           0x41c00000ULL
#define GLB_MCU         0x45b06000ULL

static char *a72_stub;

static uint32_t a72_load(QTestState *qts, uint64_t addr, uint32_t *esr,
                         uint32_t *val)
{
    uint32_t st = 0;
    gint64 end;

    qtest_writel(qts, FWS_MBOX + FWS_MODE, 0);          /* S-EL3 */
    qtest_writel(qts, FWS_MBOX + FWS_OP, 0);            /* read */
    qtest_writel(qts, FWS_MBOX + FWS_VALUE, 0);
    qtest_writeq(qts, FWS_MBOX + FWS_ADDR, addr);
    qtest_writel(qts, FWS_MBOX + FWS_GO, 1);
    end = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (!st && g_get_monotonic_time() < end) {
        g_usleep(1000);
        st = qtest_readl(qts, FWS_MBOX + FWS_STATUS);
    }
    *esr = qtest_readl(qts, FWS_MBOX + FWS_ESR);
    *val = qtest_readl(qts, FWS_MBOX + FWS_RDVAL);
    return st;
}

static void test_a72_abort(void)
{
    for (int allow = 0; allow < 2; allow++) {
        QTestState *qts;
        uint32_t st, esr, val;
        gint64 end;

        qts = qtest_initf("-machine j784s4-evm -accel tcg -device loader,"
                          "file=%s,addr=0x%" PRIx64 ",cpu-num=0", a72_stub,
                          (uint64_t)FWS_BASE);
        end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
        while (qtest_readl(qts, FWS_MBOX + FWS_MAGIC) != 0x600df00du) {
            g_assert(g_get_monotonic_time() < end);
            g_usleep(2000);
        }
        /* qtest's own accesses are not checked (check-other off) */
        qtest_writel(qts, MSRAM + 0x100, 0x5eed1234);
        qtest_writel(qts, REG(1050, 1, CONTROL), 0);
        qtest_writel(qts, REG(1050, 1, START_L), (uint32_t)MSRAM);
        qtest_writel(qts, REG(1050, 1, START_H), 0);
        qtest_writel(qts, REG(1050, 1, END_L), 0x41cfffff);
        qtest_writel(qts, REG(1050, 1, END_H), 0);
        qtest_writel(qts, REG(1050, 1, PERM0), allow ? 0x01ffff : 0x60ffff);
        qtest_writel(qts, REG(1050, 1, PERM1), 0);
        qtest_writel(qts, REG(1050, 1, 3), 0);            /* PERMISSION_2 */
        qtest_writel(qts, REG(1050, 1, CONTROL), 0x20a);
        st = a72_load(qts, MSRAM + 0x100, &esr, &val);
        if (allow) {
            g_assert_cmphex(st, ==, 1);
            g_assert_cmphex(val, ==, 0x5eed1234);
            g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER0), ==, 0);
        } else {
            g_assert_cmphex(st, ==, 0xfa17);
            g_assert_cmphex(esr >> 26, ==, 0x25);
            g_assert_cmphex(esr & 0x3f, ==, 0x10);
            g_assert_cmphex(esr & (1u << 6), ==, 0);            /* WnR */
            g_assert_cmphex(val, !=, 0x5eed1234);
            g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER0), ==,
                            1u << 24 | 1050u << 8);
            g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER1), ==,
                            3u << 16);
            g_assert_cmphex(qtest_readl(qts, GLB_MCU + DATA0), ==,
                            (uint32_t)MSRAM + 0x100);
        }
        qtest_quit(qts);
    }
}

/*
 * TRM SPRUJ52E 8.1.2.12: the MSMC has no firewall of its own; it gets a
 * pass/fail from the system firewalls on each entry point and routes a
 * failing transaction to its null slave, which answers "Protection Error"
 * with no side effect; 8.1.2.5, Table 8-4: "Firewall Flush: Protection
 * Error", "Invalid Memory Range: Addressing Error", protection error
 * first when both apply, and only the faulted responses "(except firewall
 * failures)" raise the null slave event and capture. A72 core 0 (cluster
 * 0, Priv-ID 1) loads from 0x70800000, past the 8 MB SRAM in the MSMC's
 * SRAM window (an invalid memory range), behind its cluster's MSMC port
 * firewall 257 (A72SS0 CPU_0_CPU_0_MSMC, every address): region 0 a
 * background region open to every Priv-ID, region 1 the 4 KB there, one
 * slot. A slot for Priv-ID 96: the firewall fails the load, the A72 takes
 * the synchronous external abort, and the MSMC's SMIRSTAT NULL_SLV,
 * NULL_SLV_CNT and NULL_SLV_STAT0 stay 0 (no null slave event). A slot for
 * Priv-ID 1: the load passes the firewall and the null slave answers the
 * invalid range (an abort too), sets SMIRSTAT NULL_SLV, counts 1 and
 * captures the address.
 */
#define MSMC_CFG        0x6e000000ULL
#define MSMC_SMIRSTAT   (MSMC_CFG + 0x5008)
#define MSMC_NULL_STAT0 (MSMC_CFG + 0xa000)
#define MSMC_NULL_CNT   (MSMC_CFG + 0xa018)
#define MSMC_PAST_SRAM  0x70800000ULL

static void test_msmc_fw_fail(void)
{
    for (int allow = 0; allow < 2; allow++) {
        QTestState *qts;
        uint32_t st, esr, val;
        gint64 end;

        qts = qtest_initf("-machine j784s4-evm -accel tcg -device loader,"
                          "file=%s,addr=0x%" PRIx64 ",cpu-num=0", a72_stub,
                          (uint64_t)FWS_BASE);
        end = g_get_monotonic_time() + 60 * G_USEC_PER_SEC;
        while (qtest_readl(qts, FWS_MBOX + FWS_MAGIC) != 0x600df00du) {
            g_assert(g_get_monotonic_time() < end);
            g_usleep(2000);
        }
        /* region 0: background, every address, open to every Priv-ID */
        qtest_writel(qts, REG(257, 0, CONTROL), 0);
        qtest_writel(qts, REG(257, 0, START_L), 0);
        qtest_writel(qts, REG(257, 0, START_H), 0);
        qtest_writel(qts, REG(257, 0, END_L), 0xffffffff);
        qtest_writel(qts, REG(257, 0, END_H), 0xffff);
        qtest_writel(qts, REG(257, 0, PERM0), 0xc3ffff);
        qtest_writel(qts, REG(257, 0, PERM1), 0);
        qtest_writel(qts, REG(257, 0, 3), 0);             /* PERMISSION_2 */
        qtest_writel(qts, REG(257, 0, CONTROL), 0x30a);
        /* region 1: the 4 KB past the SRAM, one slot */
        qtest_writel(qts, REG(257, 1, CONTROL), 0);
        qtest_writel(qts, REG(257, 1, START_L), (uint32_t)MSMC_PAST_SRAM);
        qtest_writel(qts, REG(257, 1, START_H), 0);
        qtest_writel(qts, REG(257, 1, END_L),
                     (uint32_t)MSMC_PAST_SRAM + 0xfff);
        qtest_writel(qts, REG(257, 1, END_H), 0);
        qtest_writel(qts, REG(257, 1, PERM0), allow ? 0x01ffff : 0x60ffff);
        qtest_writel(qts, REG(257, 1, PERM1), 0);
        qtest_writel(qts, REG(257, 1, 3), 0);
        qtest_writel(qts, REG(257, 1, CONTROL), 0x20a);
        g_assert_cmphex(qtest_readl(qts, MSMC_SMIRSTAT) & 1, ==, 0);
        g_assert_cmphex(qtest_readl(qts, MSMC_NULL_CNT), ==, 0);

        st = a72_load(qts, MSMC_PAST_SRAM + 0x40, &esr, &val);
        g_assert_cmphex(st, ==, 0xfa17);
        g_assert_cmphex(esr >> 26, ==, 0x25);
        g_assert_cmphex(esr & 0x3f, ==, 0x10);
        if (allow) {
            g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"),
                             ==, 0);
            g_assert_cmphex(qtest_readl(qts, MSMC_SMIRSTAT) & 1, ==, 1);
            g_assert_cmphex(qtest_readl(qts, MSMC_NULL_CNT), ==, 1);
            g_assert_cmphex(qtest_readl(qts, MSMC_NULL_STAT0), ==,
                            (uint32_t)MSMC_PAST_SRAM + 0x40);
        } else {
            g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"),
                             ==, 1);
            g_assert_cmphex(qtest_readl(qts, MSMC_SMIRSTAT) & 1, ==, 0);
            g_assert_cmphex(qtest_readl(qts, MSMC_NULL_CNT), ==, 0);
            g_assert_cmphex(qtest_readl(qts, MSMC_NULL_STAT0), ==, 0);
        }
        qtest_quit(qts);
    }
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    int fd, ret;

    g_test_init(&argc, &argv, NULL);
    fd = g_file_open_tmp("j784s4-fwl-stub-XXXXXX", &a72_stub, &err);
    g_assert_no_error(err);
    g_assert(write(fd, fws_code, sizeof(fws_code)) == sizeof(fws_code));
    close(fd);
    qtest_add_func("/j784s4-fwl/boot-config", test_boot_config);
    qtest_add_func("/j784s4-fwl/block-and-log", test_block_and_log);
    qtest_add_func("/j784s4-fwl/region-rules", test_region_rules);
    qtest_add_func("/j784s4-fwl/all-disabled", test_all_disabled);
    qtest_add_func("/j784s4-fwl/enforce-off", test_enforce_off);
    qtest_add_func("/j784s4-fwl/glb-pids", test_glb_pids);
    qtest_add_func("/j784s4-fwl/after-boot", test_after_boot);
    qtest_add_func("/j784s4-fwl/workbook-only", test_workbook_only);
    qtest_add_func("/j784s4-fwl/overlap", test_overlap);
    qtest_add_func("/j784s4-fwl/one-slot", test_one_slot);
    qtest_add_func("/j784s4-fwl/dru-atomic", test_dru_atomic);
    qtest_add_func("/j784s4-fwl/dru-chan-regs", test_dru_chan_regs);
    qtest_add_func("/j784s4-fwl/navss-msram", test_navss_msram);
    qtest_add_func("/j784s4-fwl/secproxy-host", test_secproxy_host);
    qtest_add_func("/j784s4-fwl/k3conf-host14", test_k3conf_host14);
    qtest_add_func("/j784s4-fwl/a72-abort", test_a72_abort);
    qtest_add_func("/j784s4-fwl/msmc-fw-fail", test_msmc_fw_fail);
    ret = g_test_run();
    unlink(a72_stub);
    g_free(a72_stub);
    return ret;
}
