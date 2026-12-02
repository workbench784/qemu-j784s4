/*
 * QTest: the twelve _GLB exception loggers of register sheet
 * 61_COMPUTE_CLUSTER0_DMSC_WRAP_0 on the j784s4-evm machine: CPAC0/1_FW_GLB
 * (the A72SS0/1 initiator firewalls' loggers, 0x45BC0400, 0x45BC0C00),
 * fw_main_glb
 * (the DRU0 and DRU4-7 initiator firewalls' loggers, 0x45BC7000,
 * 0x45BD0000-0x45BD0C00) and cbass_glb (the DRU0 and DRU4-7 MMR
 * firewalls' loggers, 0x45BC8000, 0x45BD8000, 0x45BE0000, 0x45BE8000,
 * 0x45BF0000).
 *
 * TI's text: the register workbook 20250808 sheet 061 (CPAC0/1_FW_GLB_*,
 * FW_MAIN_GLB_* and CBASS_GLB_*: PID resets 66083101h / 66084901h /
 * 66000102h, DESTINATION_ID 7:0 R/W,
 * EXCEPTION_LOGGING_CONTROL 1:0 R/W, HEADER0/1 and DATA0-3 R 0,
 * PEND_SET R/W1TS, PEND_CLEAR R/W1TC); TRM SPRUJ52E 3.2.4.2.1 (the
 * logger records a firewall violation, DATA3's read clears the pending
 * bit) and Table 3-2 (code 3: no Priv-ID slot matches); TRM Table 2-1
 * (which logger serves which DRU firewall). The model: hw/arm/ti-j784s4-
 * fwl.c glb_read/glb_write, j784s4_fwl_glbs[] and the DRU MMR firewalls'
 * cover rows in hw/arm/ti-j784s4-fwl.c.inc.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define REG(id, r, w)   (FW(id) + (r) * 0x20 + (w) * 4)
#define CONTROL 0
#define PERM0   1
#define START_L 4
#define END_L   6

#define PID         0x00
#define DEST_ID     0x04
#define LOG_CTRL    0x20
#define HEADER0     0x24
#define HEADER1     0x28
#define DATA0       0x2c
#define DATA1       0x30
#define DATA2       0x34
#define DATA3       0x38
#define PEND_SET    0x40
#define PEND_CLR    0x44

#define PID_CPAC    0x66083101u     /* CPAC0/1_FW_GLB_PID reset (sheet 061) */
#define PID_FW_MAIN 0x66084901u     /* FW_MAIN_GLB_PID reset (sheet 061) */
#define PID_CBASS   0x66000102u     /* CBASS_GLB_PID reset (sheet 061) */

static const struct {
    uint64_t base;
    uint32_t pid;
} glbs[] = {
    { 0x45bc0400, PID_CPAC },       /* A72SS0 initiator firewall 257 */
    { 0x45bc0c00, PID_CPAC },       /* A72SS1 259 */
    { 0x45bc7000, PID_FW_MAIN },    /* DRU0 initiator firewall 284 */
    { 0x45bd0000, PID_FW_MAIN },    /* DRU4 320 */
    { 0x45bd0400, PID_FW_MAIN },    /* DRU5 321 */
    { 0x45bd0800, PID_FW_MAIN },    /* DRU6 322 */
    { 0x45bd0c00, PID_FW_MAIN },    /* DRU7 323 */
    { 0x45bc8000, PID_CBASS },      /* DRU0 MMR firewall 288 */
    { 0x45bd8000, PID_CBASS },      /* DRU4 MMR 352 */
    { 0x45be0000, PID_CBASS },      /* DRU5 MMR 384 */
    { 0x45be8000, PID_CBASS },      /* DRU6 MMR 416 */
    { 0x45bf0000, PID_CBASS },      /* DRU7 MMR 448 */
};

/* the DRU MMR firewalls, their MMR_CFG_DRU base and their logger */
static const struct {
    int id;
    uint64_t mmr;
    uint64_t glb;
} drus[] = {
    { 288, 0x6d000000, 0x45bc8000 },
    { 352, 0x68a00000, 0x45bd8000 },
    { 384, 0x69a00000, 0x45be0000 },
    { 416, 0x6aa00000, 0x45be8000 },
    { 448, 0x6ba00000, 0x45bf0000 },
};

static void who(QTestState *qts, int privid, bool secure, bool user)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", user);
}

/* qtest's accesses checked, as TIFS's (Priv-ID 202, secure, privileged) */
static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    who(qts, 202, true, false);
    return qts;
}

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/*
 * Every register of every logger: the workbook's reset, the R/W fields'
 * widths, the read-only log words, PEND_SET / PEND_CLEAR as W1S / W1C
 * with EXCEPTION_LOGGING_CONTROL.DISABLE_PEND (bit 1) masking the
 * pending bit, and no logger's write reaching another.
 */
static void test_regs(void)
{
    QTestState *qts = start();

    for (size_t i = 0; i < G_N_ELEMENTS(glbs); i++) {
        uint64_t b = glbs[i].base;

        g_assert_cmphex(qtest_readl(qts, b + PID), ==, glbs[i].pid);
        g_assert_cmphex(qtest_readl(qts, b + DEST_ID), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + LOG_CTRL), ==, 0);
        for (unsigned o = HEADER0; o <= DATA3; o += 4) {
            g_assert_cmphex(qtest_readl(qts, b + o), ==, 0);
        }
        g_assert_cmphex(qtest_readl(qts, b + PEND_SET), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + PEND_CLR), ==, 0);
    }

    for (size_t i = 0; i < G_N_ELEMENTS(glbs); i++) {
        uint64_t b = glbs[i].base;

        /* PID and the log words take no write */
        qtest_writel(qts, b + PID, 0);
        g_assert_cmphex(qtest_readl(qts, b + PID), ==, glbs[i].pid);
        for (unsigned o = HEADER0; o < DATA3; o += 4) {
            qtest_writel(qts, b + o, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + o), ==, 0);
        }
        qtest_writel(qts, b + DEST_ID, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + DEST_ID), ==, 0xff);
        qtest_writel(qts, b + LOG_CTRL, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + LOG_CTRL), ==, 3);

        /* DISABLE_PEND set: a set pending bit reads 0 */
        qtest_writel(qts, b + PEND_SET, 1);
        g_assert_cmphex(qtest_readl(qts, b + PEND_SET), ==, 0);
        qtest_writel(qts, b + LOG_CTRL, 0);
        g_assert_cmphex(qtest_readl(qts, b + PEND_SET), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + PEND_CLR), ==, 1);
        qtest_writel(qts, b + PEND_SET, 0);     /* 0 does nothing */
        g_assert_cmphex(qtest_readl(qts, b + PEND_SET), ==, 1);
        qtest_writel(qts, b + PEND_CLR, 0);
        g_assert_cmphex(qtest_readl(qts, b + PEND_SET), ==, 1);
        qtest_writel(qts, b + PEND_CLR, 1);
        g_assert_cmphex(qtest_readl(qts, b + PEND_SET), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + PEND_CLR), ==, 0);

        /* only this logger changed */
        for (size_t j = 0; j < G_N_ELEMENTS(glbs); j++) {
            if (j > i) {
                g_assert_cmphex(qtest_readl(qts, glbs[j].base + DEST_ID),
                                ==, 0);
            }
        }
    }
    qtest_quit(qts);
}

/*
 * A DRU MMR firewall's violation lands in its own cbass_glb logger
 * (TRM Table 2-1): region 0 of firewall id covers the DRU's MMR_CFG_DRU
 * base with its one Priv-ID slot for Priv-ID 96; Priv-ID 1's read is
 * blocked (Table 3-2 code 3) and logged with SRC_ID id and the address;
 * the pending bit is set until DATA3 is read (3.2.4.2.1); the other
 * loggers stay empty.
 */
static void test_dru_mmr_log(void)
{
    for (size_t k = 0; k < G_N_ELEMENTS(drus); k++) {
        QTestState *qts = start();
        int id = drus[k].id;
        uint64_t a = drus[k].mmr;
        uint64_t g = drus[k].glb;

        qtest_writel(qts, REG(id, 0, START_L), (uint32_t)a);
        qtest_writel(qts, REG(id, 0, END_L), (uint32_t)a);
        qtest_writel(qts, REG(id, 0, PERM0), 0x60ffff);
        qtest_writel(qts, REG(id, 0, CONTROL), 0x20a);

        who(qts, 1, false, false);
        qtest_readl(qts, a);
        who(qts, 202, true, false);
        g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
        g_assert_cmphex(qtest_readl(qts, g + HEADER0), ==,
                        1u << 24 | (uint32_t)id << 8);
        g_assert_cmphex(qtest_readl(qts, g + HEADER1), ==, 3u << 16);
        g_assert_cmphex(qtest_readl(qts, g + DATA0), ==, (uint32_t)a);
        g_assert_cmphex(qtest_readl(qts, g + DATA1), ==, 0);
        /* READ, PRIV, non-secure, Priv-ID 1 (ROUTEID 27:16 not checked) */
        g_assert_cmphex(qtest_readl(qts, g + DATA2) & 0xffff, ==,
                        1u << 12 | 1u << 9 | 1);
        g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 1);
        g_assert_cmphex(qtest_readl(qts, g + DATA3), ==, 4);    /* BYTECNT */
        g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 0);
        for (size_t i = 0; i < G_N_ELEMENTS(glbs); i++) {
            if (glbs[i].base != g) {
                g_assert_cmphex(qtest_readl(qts, glbs[i].base + HEADER0),
                                ==, 0);
            }
        }

        /* Priv-ID 96 (slot 0) passes */
        who(qts, 96, true, false);
        qtest_readl(qts, a);
        who(qts, 202, true, false);
        g_assert_cmpuint(qom_u64(qts, "/machine/soc/fwl", "blocked"), ==, 1);
        qtest_quit(qts);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/cc-dmsc-glb/regs", test_regs);
    qtest_add_func("/j784s4/cc-dmsc-glb/dru-mmr-log", test_dru_mmr_log);
    return g_test_run();
}
