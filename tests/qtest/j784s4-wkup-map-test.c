/*
 * QTest: the J784S4's WKUP memory map (TRM SPRUJ52E 2.3, Table 2-3)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every region of Table 2-3, and the three WKUP_* regions only Table
 * 2-1 lists, is read at its first and last word with the MMIO capture on
 * (docs/j784s4/soc/model-structure.md), which names the TRM region the model's
 * map
 * puts at each address and the offset into it, whichever model answers:
 * both are the region TI's tables give there (j784s4-wkup-map.h,
 * generated from Tables 2-1 to 2-3 by scripts/ti-j784s4-wkup-map-test.py),
 * the smallest one where regions nest (WKUP_SMS0_TIFS_DMSS_HSM and
 * WKUP_SMS0_FW hold MCU_SA3_SS0 and firewall regions) and, of two with
 * the same range (0x43702000, 0x4580B000), the first by name; and no bus
 * decode error answers there. The word before the base and the word at
 * the end are never the region's: base and size are TI's. A Table 2-3
 * hole outside TI's dtb WKUP bus window (0x42020000) is the hole.
 * The HSM SRAM (WKUP_SMS0_HSM_SRAM0_0..SRAM1, 0x43C00000-0x43C3FFFF) is
 * RAM now: the capture does not see RAM, so its words are not
 * probed here; j784s4-trm-2.3-hsm-sram-test reads them back.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qjson.h"
#include "qobject/qobject.h"
#include "qapi/error.h"

#define MACHINE_ARGS "-machine j784s4-evm"

/* WKUP_PLLCTRL0 .. WKUP_VTM0_MMR_VBUSP_CFG1: in no table, no dtb window */
#define WKUP_HOLE   0x42020000ULL

/* RAM-backed (not captured): WKUP_SMS0_HSM_SRAM0_0 .. HSM_SRAM1 */
#define HSM_SRAM_BASE   0x43c00000ULL
#define HSM_SRAM_END    0x43c40000ULL

static bool in_ram(uint64_t addr)
{
    return addr >= HSM_SRAM_BASE && addr < HSM_SRAM_END;
}

typedef struct WkupRegion {
    const char *name;
    int table;
    uint64_t base, size;
    const char *first_block;
    uint64_t first_off;
    const char *last_block;
    uint64_t last_off;
    uint64_t alone;     /* first address where the region is the smallest */
} WkupRegion;

static const WkupRegion regions[] = {
#include "j784s4-wkup-map.h"
};

static char *tmpfile_name(const char *tmpl)
{
    char *path = NULL;
    int fd = g_file_open_tmp(tmpl, &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    return path;
}

/* address -> first read record at it */
static GHashTable *read_jsonl(const char *path)
{
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    GHashTable *recs = g_hash_table_new_full(
        g_int64_hash, g_int64_equal, g_free,
        (GDestroyNotify)qobject_unref_impl);

    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    lines = g_strsplit(text, "\n", -1);
    for (char **l = lines; *l; l++) {
        QDict *d;
        gint64 *key;

        if (!**l) {
            continue;
        }
        d = qobject_to(QDict, qobject_from_json(*l, &error_abort));
        g_assert_nonnull(d);
        if (qdict_haskey(d, "schema") ||
            strcmp(qdict_get_str(d, "op"), "r")) {
            qobject_unref(d);
            continue;
        }
        key = g_new(gint64, 1);
        *key = g_ascii_strtoull(qdict_get_str(d, "addr"), NULL, 16);
        if (g_hash_table_contains(recs, key)) {
            g_free(key);
            qobject_unref(d);
            continue;
        }
        g_hash_table_insert(recs, key, d);
    }
    return recs;
}

static QDict *rec_at(GHashTable *recs, uint64_t addr, const char *what)
{
    gint64 key = addr;
    QDict *d = g_hash_table_lookup(recs, &key);

    if (!d) {
        g_printerr("no capture record at 0x%" PRIx64 " (%s)\n", addr, what);
    }
    g_assert_nonnull(d);
    return d;
}

static void expect_block(GHashTable *recs, uint64_t addr, const char *block,
                         uint64_t off, const char *what)
{
    QDict *d;
    const char *b;
    uint64_t o;

    if (in_ram(addr)) {
        return;
    }
    d = rec_at(recs, addr, what);
    b = qdict_get_str(d, "block");
    o = g_ascii_strtoull(qdict_get_str(d, "offset"), NULL, 16);

    if (strcmp(b, block) || o != off) {
        g_printerr("%s: 0x%" PRIx64 " is %s+0x%" PRIx64 ", TI: %s+0x%"
                   PRIx64 "\n", what, addr, b, o, block, off);
    }
    g_assert_cmpstr(b, ==, block);
    g_assert_cmphex(o, ==, off);
    g_assert_cmpstr(qdict_get_str(d, "result"), !=, "decode-error");
}

static void expect_not(GHashTable *recs, uint64_t addr, const char *name)
{
    QDict *d;

    if (in_ram(addr)) {
        return;
    }
    d = rec_at(recs, addr, name);

    if (!strcmp(qdict_get_str(d, "block"), name)) {
        g_printerr("0x%" PRIx64 " is still %s\n", addr, name);
    }
    g_assert_cmpstr(qdict_get_str(d, "block"), !=, name);
}

static void test_wkup_map(void)
{
    g_autofree char *path = tmpfile_name("j784s4-wkup-map-XXXXXX.jsonl");
    g_autoptr(GHashTable) recs = NULL;
    QTestState *qts;
    QDict *r;
    int t3 = 0, t1 = 0;

    qts = qtest_initf(MACHINE_ARGS " -global ti-j784s4.capture-file=%s"
                      " -global ti-j784s4.capture-ranges=0x41f00000-0x46100000",
                      path);
    for (size_t i = 0; i < ARRAY_SIZE(regions); i++) {
        const WkupRegion *w = &regions[i];

        qtest_readl(qts, w->base - 4);
        qtest_readl(qts, w->base);
        qtest_readl(qts, w->base + w->size - 4);
        qtest_readl(qts, w->base + w->size);
        if (w->alone) {
            qtest_readl(qts, w->alone);
        }
    }
    qtest_readl(qts, WKUP_HOLE);
    r = qtest_qmp(qts, "{ 'execute': 'mmio-capture',"
                  " 'arguments': { 'action': 'flush' } }");
    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);

    recs = read_jsonl(path);
    for (size_t i = 0; i < ARRAY_SIZE(regions); i++) {
        const WkupRegion *w = &regions[i];

        t3 += w->table == 3;
        t1 += w->table == 1;
        expect_block(recs, w->base, w->first_block, w->first_off, w->name);
        expect_block(recs, w->base + w->size - 4, w->last_block,
                     w->last_off, w->name);
        if (w->alone) {
            expect_block(recs, w->alone, w->name, w->alone - w->base,
                         w->name);
        }
        expect_not(recs, w->base - 4, w->name);
        expect_not(recs, w->base + w->size, w->name);
    }
    /* TRM 2.3: 49 regions; TRM 2.1: three more WKUP_* ones */
    g_assert_cmpint(t3, ==, 49);
    g_assert_cmpint(t1, ==, 3);

    r = rec_at(recs, WKUP_HOLE, "hole");
    g_assert_cmpstr(qdict_get_str(r, "block"), ==, "hole");
    g_assert_cmpstr(qdict_get_str(r, "result"), ==, "decode-error");

    qtest_quit(qts);
    unlink(path);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-wkup-map/regions", test_wkup_map);
    return g_test_run();
}
