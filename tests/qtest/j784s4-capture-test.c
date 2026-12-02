/*
 * QTest: the J784S4's MMIO capture (docs/j784s4/soc/model-structure.md)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The implementer's tests. With -global ti-j784s4.capture-file= and the
 * default block set, a write to the GPU (AEP_GPU_BXS464_WRAP0_CORE_MMRS,
 * TRM SPRUJ52E Table 2-1, 0x4e20000000) and a read of the video codec
 * (CODEC0_VPU, 0x4210000) are in the JSONL file with block, offset,
 * value, master and the answering region; a modelled block outside the
 * set (GPIO0) is not. QMP mmio-capture starts a binary capture of GPIO0
 * by name and an address range, the values read as returned, stops it;
 * HMP mmio_capture reports it; a block name that names nothing is refused.
 * A region outside the system memory that only an alias maps (C71SS0's
 * DRU4, the ti-k3-dru child "dru4", which hw/misc/ti-j784s4-c7x.c
 * ti_c7x_dru_realize maps by two aliases, registers and channels) is
 * recorded at the alias's bus address, selected by its TRM block and by
 * an address range there, not at its offset in its own region.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qjson.h"
#include "qobject/qobject.h"
#include "qapi/error.h"
#include "qemu/bswap.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"

#define GPU_BASE    0x4e20000000ULL     /* AEP_GPU_BXS464_WRAP0_CORE_MMRS */
#define VPU_BASE    0x04210000ULL       /* CODEC0_VPU */
#define GPIO0_BASE  0x00600000ULL       /* GPIO0, modelled */
/* C71SS0's DRU4: COMPUTE_CLUSTERHP0_AW4_DRU_DRU, its CHNRT at +0x40000 */
#define DRU4_BASE   0x68a00000ULL
#define DRU4_CHNRT  0x68a40000ULL

static char *tmpfile_name(const char *tmpl)
{
    char *path = NULL;
    int fd = g_file_open_tmp(tmpl, &path, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    return path;
}

static QDict *capture_cmd(QTestState *qts, const char *args)
{
    g_autofree char *json = g_strdup_printf("{ %s }", args);
    QObject *a = qobject_from_json(json, &error_abort);

    /* %p takes the reference */
    return qtest_qmp(qts, "{ 'execute': 'mmio-capture', 'arguments': %p }",
                     a);
}

/* The JSONL access lines of @path, header checked. */
static GPtrArray *read_jsonl(const char *path)
{
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    GPtrArray *recs = g_ptr_array_new_with_free_func(
                          (GDestroyNotify)qobject_unref_impl);
    bool header = false;

    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    lines = g_strsplit(text, "\n", -1);
    for (char **l = lines; *l; l++) {
        QDict *d;

        if (!**l) {
            continue;
        }
        d = qobject_to(QDict, qobject_from_json(*l, &error_abort));
        g_assert_nonnull(d);
        if (qdict_haskey(d, "schema")) {
            g_assert_cmpstr(qdict_get_str(d, "schema"), ==,
                            "j784s4-capture-1");
            header = true;
            qobject_unref(d);
            continue;
        }
        g_ptr_array_add(recs, d);
    }
    g_assert_true(header);
    return recs;
}

static uint64_t hexval(QDict *d, const char *key)
{
    return g_ascii_strtoull(qdict_get_str(d, key), NULL, 16);
}

static QDict *find(GPtrArray *recs, uint64_t addr, const char *op)
{
    for (unsigned i = 0; i < recs->len; i++) {
        QDict *d = g_ptr_array_index(recs, i);

        if (hexval(d, "addr") == addr && !strcmp(qdict_get_str(d, "op"), op)) {
            return d;
        }
    }
    return NULL;
}

static void test_default_set(void)
{
    g_autofree char *path = tmpfile_name("j784s4-cap-XXXXXX.jsonl");
    g_autoptr(GPtrArray) recs = NULL;
    QTestState *qts;
    QDict *r, *st, *d;
    uint32_t vpu;

    qts = qtest_initf(MACHINE_ARGS " -global ti-j784s4.capture-file=%s",
                      path);
    qtest_writel(qts, GPU_BASE + 0x10, 0x12345678);
    vpu = qtest_readl(qts, VPU_BASE + 0x4);
    qtest_readl(qts, GPIO0_BASE);
    r = capture_cmd(qts, "'action': 'flush'");
    st = qdict_get_qdict(r, "return");
    g_assert_true(qdict_get_bool(st, "active"));
    g_assert_cmpstr(qdict_get_str(st, "file"), ==, path);
    g_assert_cmpstr(qdict_get_str(st, "format"), ==, "jsonl");
    g_assert_cmpint(qdict_get_int(st, "records"), >=, 2);
    g_assert_cmpint(qdict_get_int(st, "segments"), >, 0);
    g_assert_nonnull(strstr(qdict_get_str(st, "blocks"), "*GPU*"));
    qobject_unref(r);

    recs = read_jsonl(path);
    d = find(recs, GPU_BASE + 0x10, "w");
    g_assert_nonnull(d);
    g_assert_cmpstr(qdict_get_str(d, "block"), ==,
                    "AEP_GPU_BXS464_WRAP0_CORE_MMRS");
    g_assert_cmphex(hexval(d, "offset"), ==, 0x10);
    g_assert_cmphex(hexval(d, "value"), ==, 0x12345678);
    g_assert_cmpint(qdict_get_int(d, "size"), ==, 4);
    g_assert_cmpstr(qdict_get_str(d, "master"), ==, "qtest");
    g_assert_cmpstr(qdict_get_str(d, "model"), ==, "ti-j784s4-gpu");
    g_assert_cmpstr(qdict_get_str(d, "result"), ==, "ok");
    g_assert_false(qdict_get_bool(d, "unmodelled"));
    g_assert_true(qdict_haskey(d, "pc"));          /* null: not a CPU */
    g_assert_true(qdict_haskey(d, "t_ns"));
    g_assert_true(qdict_haskey(d, "host_ns"));
    g_assert_cmpint(qdict_get_int(d, "host_ns"), >, 0);

    d = find(recs, VPU_BASE + 0x4, "r");
    g_assert_nonnull(d);
    g_assert_cmpstr(qdict_get_str(d, "block"), ==, "CODEC0_VPU");
    g_assert_cmphex(hexval(d, "offset"), ==, 0x4);
    g_assert_cmphex(hexval(d, "value"), ==, vpu);

    /* GPIO0 is modelled and not in the default set */
    g_assert_null(find(recs, GPIO0_BASE, "r"));

    qtest_quit(qts);
    unlink(path);
}

/* The binary file's access records (docs/j784s4/soc/model-structure.md). */
typedef struct {
    uint64_t addr, offset, value;
    bool write;
    char model[64], block[64];
} BinRec;

static GArray *read_bin(const char *path)
{
    g_autofree char *d = NULL;
    gsize len, pos = 8;
    GArray *out = g_array_new(false, true, sizeof(BinRec));
    g_autoptr(GHashTable) names = g_hash_table_new_full(g_direct_hash,
                                                        g_direct_equal, NULL,
                                                        g_free);

    g_assert_true(g_file_get_contents(path, &d, &len, NULL));
    g_assert_cmpint(len, >=, 8);
    g_assert_cmpint(memcmp(d, "J7CAPv1\n", 8), ==, 0);
    while (pos < len) {
        if (d[pos] == 1) {
            unsigned kind = (uint8_t)d[pos + 1];
            unsigned id = lduw_le_p(d + pos + 2);
            unsigned n = lduw_le_p(d + pos + 4);

            g_hash_table_insert(names, GUINT_TO_POINTER(kind << 16 | id),
                                g_strndup(d + pos + 6, n));
            pos += 6 + n;
        } else {
            BinRec r = { 0 };

            g_assert_cmpint(d[pos], ==, 2);
            g_assert_cmpint(pos + 64, <=, len);
            r.write = d[pos + 1] & 1;
            g_strlcpy(r.block, g_hash_table_lookup(names,
                          GUINT_TO_POINTER(0 << 16 | lduw_le_p(d + pos + 4))),
                      sizeof(r.block));
            g_strlcpy(r.model, g_hash_table_lookup(names,
                          GUINT_TO_POINTER(2 << 16 | lduw_le_p(d + pos + 14))),
                      sizeof(r.model));
            r.addr = ldq_le_p(d + pos + 32);
            r.offset = ldq_le_p(d + pos + 40);
            r.value = ldq_le_p(d + pos + 48);
            g_array_append_val(out, r);
            pos += 64;
        }
    }
    return out;
}

static void test_qmp_bin(void)
{
    g_autofree char *path = tmpfile_name("j784s4-cap-XXXXXX.bin");
    g_autofree char *args = NULL;
    g_autoptr(GArray) recs = NULL;
    QTestState *qts;
    QDict *r;
    char *hmp;
    uint32_t v0;

    qts = qtest_init(MACHINE_ARGS);
    /* nothing recorded before a start: no file yet */
    r = capture_cmd(qts, "'action': 'status'");
    g_assert_false(qdict_get_bool(qdict_get_qdict(r, "return"), "active"));
    qobject_unref(r);

    /* a name that names nothing is refused */
    r = capture_cmd(qts, "'action': 'start', 'file': '/dev/null',"
                         " 'blocks': 'NO_SUCH_BLOCK*'");
    g_assert_true(qdict_haskey(r, "error"));
    qobject_unref(r);

    args = g_strdup_printf("'action': 'start', 'file': '%s', 'format': 'bin',"
                           " 'blocks': 'gpio0', 'ranges': '0x4210000+0x10'",
                           path);
    r = capture_cmd(qts, args);
    g_assert_true(qdict_get_bool(qdict_get_qdict(r, "return"), "active"));
    qobject_unref(r);

    v0 = qtest_readl(qts, GPIO0_BASE);
    qtest_writel(qts, GPU_BASE, 1);         /* not chosen now */
    qtest_readl(qts, VPU_BASE + 0x8);       /* in the range */
    qtest_readl(qts, VPU_BASE + 0x10);      /* past it */

    hmp = qtest_hmp(qts, "mmio_capture status");
    g_assert_nonnull(strstr(hmp, "capture on"));
    g_assert_nonnull(strstr(hmp, "2 records"));
    g_free(hmp);

    r = capture_cmd(qts, "'action': 'stop'");
    g_assert_false(qdict_get_bool(qdict_get_qdict(r, "return"), "active"));
    g_assert_cmpint(qdict_get_int(qdict_get_qdict(r, "return"), "records"),
                    ==, 2);
    qobject_unref(r);
    qtest_readl(qts, GPIO0_BASE);           /* stopped: not recorded */
    qtest_quit(qts);

    recs = read_bin(path);
    g_assert_cmpint(recs->len, ==, 2);
    g_assert_cmphex(g_array_index(recs, BinRec, 0).addr, ==, GPIO0_BASE);
    g_assert_cmpstr(g_array_index(recs, BinRec, 0).block, ==, "GPIO0");
    g_assert_cmphex(g_array_index(recs, BinRec, 0).value, ==, v0);
    g_assert_false(g_array_index(recs, BinRec, 0).write);
    g_assert_cmpstr(g_array_index(recs, BinRec, 0).model, !=, "unmodelled");
    g_assert_cmphex(g_array_index(recs, BinRec, 1).addr, ==, VPU_BASE + 0x8);
    g_assert_cmpstr(g_array_index(recs, BinRec, 1).block, ==, "CODEC0_VPU");
    g_assert_cmphex(g_array_index(recs, BinRec, 1).offset, ==, 0x8);
    unlink(path);
}

static void test_alias(void)
{
    g_autofree char *path = tmpfile_name("j784s4-cap-XXXXXX.jsonl");
    g_autofree char *args = NULL;
    g_autoptr(GPtrArray) recs = NULL;
    QTestState *qts;
    QDict *r, *d;
    uint32_t pid, cfg;

    qts = qtest_init(MACHINE_ARGS);
    args = g_strdup_printf("'action': 'start', 'file': '%s',"
                           " 'blocks': 'COMPUTE_CLUSTERHP0_AW4_DRU_DRU',"
                           " 'ranges': '0x%llx+0x8'", path,
                           (unsigned long long)DRU4_CHNRT);
    r = capture_cmd(qts, args);
    g_assert_true(qdict_get_bool(qdict_get_qdict(r, "return"), "active"));
    qobject_unref(r);

    pid = qtest_readl(qts, DRU4_BASE);          /* alias c71ss-dru-regs */
    cfg = qtest_readl(qts, DRU4_CHNRT);         /* alias c71ss-dru-chan */
    qtest_readl(qts, DRU4_CHNRT + 0x8);         /* past the range */

    r = capture_cmd(qts, "'action': 'stop'");
    g_assert_cmpint(qdict_get_int(qdict_get_qdict(r, "return"), "records"),
                    ==, 2);
    qobject_unref(r);
    qtest_quit(qts);

    recs = read_jsonl(path);
    g_assert_cmpint(recs->len, ==, 2);
    d = find(recs, DRU4_BASE, "r");
    g_assert_nonnull(d);
    g_assert_cmpstr(qdict_get_str(d, "block"), ==,
                    "COMPUTE_CLUSTERHP0_AW4_DRU_DRU");
    g_assert_cmphex(hexval(d, "offset"), ==, 0);
    g_assert_cmphex(hexval(d, "value"), ==, pid);
    g_assert_cmpstr(qdict_get_str(d, "model"), ==, "dru4");
    g_assert_false(qdict_get_bool(d, "unmodelled"));

    d = find(recs, DRU4_CHNRT, "r");
    g_assert_nonnull(d);
    g_assert_cmpstr(qdict_get_str(d, "block"), ==,
                    "COMPUTE_CLUSTERHP0_AW4_DRU_DRU_CHNRT");
    g_assert_cmphex(hexval(d, "offset"), ==, 0);
    g_assert_cmphex(hexval(d, "value"), ==, cfg);
    g_assert_cmpstr(qdict_get_str(d, "model"), ==, "dru4");

    /* not at the offsets in the DRU's own region */
    g_assert_null(find(recs, 0x0, "r"));
    g_assert_null(find(recs, 0x40000, "r"));
    unlink(path);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-capture/default-set", test_default_set);
    qtest_add_func("/j784s4-capture/qmp-bin", test_qmp_bin);
    qtest_add_func("/j784s4-capture/alias", test_alias);
    return g_test_run();
}
