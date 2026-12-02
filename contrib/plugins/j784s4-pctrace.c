/*
 * j784s4-pctrace: the last N PCs of every vCPU, dumped when a vCPU
 * touches an unmodelled part of the SoC's map
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Shows which code made an access to an unmodelled region, from a
 * buffer of the recent PCs of each vCPU.
 * Plugin API only
, no core change. A plugin cannot hook a device region:
 * a memory callback gives the access's virtual address and, through
 * qemu_plugin_get_hwaddr(), whether it went to I/O and its physical
 * address. The SoC writes its unmodelled regions as dispatched (the flat
 * view of the A72s' address space) with
 *   -global ti-j784s4.unmodelled-map=FILE
 * and the plugin matches every I/O access against that file.
 *
 * Arguments:
 *   map=FILE       the SoC's unmodelled map (required for the matching)
 *   n=N            PCs kept per vCPU (default 64)
 *   mode=insn|tb   record every instruction (default) or every TB start
 *   limit=K        dumps at most (default 64; later matches are counted)
 *   trigger=PA     an access to physical address PA (any region) dumps
 *                  every vCPU's buffer: the "on request" dump, made by
 *                  the guest, a debugger's write or qtest-like tooling
 *   exitdump=on    dump every vCPU's buffer at exit
 * Output: qemu_plugin_outs(), so -D FILE (with -d plugin) or stderr.
 *
 * Limits: an access that faults (the "fault" policy) raises its abort
 * before the memory callback runs, so it is not dumped; its PC is the
 * newest entry of the buffer, and the SoC's -d unimp line names it. The
 * map is the A72s' view: an R5's access through its RAT or to its TCMs
 * has another physical address and is matched only where the R5's view
 * is the SoC's (below 4 GiB, outside TCM, RAT and VIM).
 */

#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

typedef struct {
    uint64_t start;
    uint64_t len;
    uint64_t offset;    /* of start in the region */
    char *name;
} Range;

typedef struct {
    uint64_t *pcs;
    uint64_t count;     /* PCs recorded so far */
} Ring;

static struct qemu_plugin_scoreboard *rings;
static unsigned ring_n = 64;
static bool mode_tb;
static unsigned limit = 64;
static bool have_trigger;
static uint64_t trigger_pa;
static bool exitdump;
static char *map_path;

static GArray *ranges;      /* of Range, sorted by start */
static GOnce map_once = G_ONCE_INIT;
static GMutex out_lock;
static uint64_t dumps, matches;

static gint range_cmp(gconstpointer a, gconstpointer b)
{
    const Range *ra = a, *rb = b;

    return ra->start < rb->start ? -1 : ra->start > rb->start;
}

/* Read lazily: the SoC writes the file once the machine is built. */
static gpointer load_map(gpointer unused)
{
    g_autofree char *text = NULL;
    g_auto(GStrv) lines = NULL;
    GError *err = NULL;

    ranges = g_array_new(false, false, sizeof(Range));
    if (!map_path) {
        return NULL;
    }
    if (!g_file_get_contents(map_path, &text, NULL, &err)) {
        g_autofree char *msg = g_strdup_printf("pctrace: map %s: %s\n",
                                               map_path, err->message);
        qemu_plugin_outs(msg);
        g_error_free(err);
        return NULL;
    }
    lines = g_strsplit(text, "\n", -1);
    for (char **l = lines; *l; l++) {
        Range r;
        char name[256], kind[32], policy[32];

        if (**l == '#' || !**l) {
            continue;
        }
        if (sscanf(*l, "%" SCNx64 " %" SCNx64 " %255s %31s %31s %" SCNx64,
                   &r.start, &r.len, name, kind, policy, &r.offset) == 6) {
            r.name = g_strdup(name);
            g_array_append_val(ranges, r);
        }
    }
    g_array_sort(ranges, range_cmp);
    return NULL;
}

static const Range *find_range(uint64_t pa)
{
    guint lo = 0, hi = ranges->len;

    while (lo < hi) {
        guint mid = (lo + hi) / 2;
        const Range *r = &g_array_index(ranges, Range, mid);

        if (pa < r->start) {
            hi = mid;
        } else if (pa - r->start >= r->len) {
            lo = mid + 1;
        } else {
            return r;
        }
    }
    return NULL;
}

static Ring *ring_of(unsigned int vcpu)
{
    Ring *r = qemu_plugin_scoreboard_find(rings, vcpu);

    if (!r->pcs) {
        r->pcs = g_new0(uint64_t, ring_n);
    }
    return r;
}

static void record(unsigned int vcpu, void *udata)
{
    Ring *r = ring_of(vcpu);

    r->pcs[r->count++ % ring_n] = (uint64_t)(uintptr_t)udata;
}

/* Oldest first; the caller holds out_lock. */
static void dump_ring(GString *s, unsigned int vcpu)
{
    Ring *r = ring_of(vcpu);
    uint64_t n = r->count < ring_n ? r->count : ring_n;

    g_string_append_printf(s, "pctrace: vcpu %u last %" PRIu64
                           " of %" PRIu64 " PCs (oldest first):", vcpu, n,
                           r->count);
    for (uint64_t i = r->count - n; i < r->count; i++) {
        g_string_append_printf(s, " 0x%" PRIx64, r->pcs[i % ring_n]);
    }
    g_string_append_c(s, '\n');
}

static void dump_all(GString *s)
{
    for (int v = 0; v < qemu_plugin_num_vcpus(); v++) {
        dump_ring(s, v);
    }
}

static void mem_access(unsigned int vcpu, qemu_plugin_meminfo_t info,
                       uint64_t vaddr, void *udata)
{
    struct qemu_plugin_hwaddr *hw = qemu_plugin_get_hwaddr(info, vaddr);
    const Range *r;
    uint64_t pa;

    if (!hw || !qemu_plugin_hwaddr_is_io(hw)) {
        return;
    }
    pa = qemu_plugin_hwaddr_phys_addr(hw);
    g_once(&map_once, load_map, NULL);
    r = find_range(pa);
    if (r || (have_trigger && pa == trigger_pa)) {
        g_autoptr(GString) s = g_string_new(NULL);
        bool store = qemu_plugin_mem_is_store(info);
        unsigned size = 1u << qemu_plugin_mem_size_shift(info);

        g_mutex_lock(&out_lock);
        if (r) {
            matches++;
        }
        if (have_trigger && pa == trigger_pa) {
            g_string_append_printf(s, "pctrace: trigger 0x%" PRIx64
                                   " by vcpu %u pc 0x%" PRIx64 "\n",
                                   pa, vcpu, (uint64_t)(uintptr_t)udata);
            dump_all(s);
        } else if (dumps < limit) {
            dumps++;
            g_string_append_printf(s, "pctrace: vcpu %u %s %s+0x%" PRIx64
                                   " (pa 0x%" PRIx64 ") size %u pc 0x%"
                                   PRIx64 "\n", vcpu,
                                   store ? "write" : "read", r->name,
                                   pa - r->start + r->offset, pa, size,
                                   (uint64_t)(uintptr_t)udata);
            dump_ring(s, vcpu);
        }
        g_mutex_unlock(&out_lock);
        if (s->len) {
            qemu_plugin_outs(s->str);
        }
    }
}

static void tb_trans(struct qemu_plugin_tb *tb, void *unused)
{
    size_t n = qemu_plugin_tb_n_insns(tb);

    if (mode_tb) {
        qemu_plugin_register_vcpu_tb_exec_cb(
            tb, record, QEMU_PLUGIN_CB_NO_REGS,
            (void *)(uintptr_t)qemu_plugin_tb_vaddr(tb));
    }
    for (size_t i = 0; i < n; i++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        void *pc = (void *)(uintptr_t)qemu_plugin_insn_vaddr(insn);

        if (!mode_tb) {
            qemu_plugin_register_vcpu_insn_exec_cb(insn, record,
                                                   QEMU_PLUGIN_CB_NO_REGS, pc);
        }
        qemu_plugin_register_vcpu_mem_cb(insn, mem_access,
                                         QEMU_PLUGIN_CB_NO_REGS,
                                         QEMU_PLUGIN_MEM_RW, pc);
    }
}

static void plugin_exit(void *p)
{
    g_autoptr(GString) s = g_string_new(NULL);

    g_mutex_lock(&out_lock);
    g_string_append_printf(s, "pctrace: %" PRIu64 " unmodelled accesses seen,"
                           " %" PRIu64 " dumped\n", matches, dumps);
    if (exitdump) {
        dump_all(s);
    }
    g_mutex_unlock(&out_lock);
    qemu_plugin_outs(s->str);
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id,
                                           const qemu_info_t *info,
                                           int argc, char **argv)
{
    for (int i = 0; i < argc; i++) {
        g_auto(GStrv) kv = g_strsplit(argv[i], "=", 2);

        if (!kv[1]) {
            goto bad;
        }
        if (!strcmp(kv[0], "map")) {
            map_path = g_strdup(kv[1]);
        } else if (!strcmp(kv[0], "n")) {
            ring_n = g_ascii_strtoull(kv[1], NULL, 0);
            if (!ring_n) {
                goto bad;
            }
        } else if (!strcmp(kv[0], "mode")) {
            if (!strcmp(kv[1], "tb")) {
                mode_tb = true;
            } else if (strcmp(kv[1], "insn")) {
                goto bad;
            }
        } else if (!strcmp(kv[0], "limit")) {
            limit = g_ascii_strtoull(kv[1], NULL, 0);
        } else if (!strcmp(kv[0], "trigger")) {
            trigger_pa = g_ascii_strtoull(kv[1], NULL, 0);
            have_trigger = true;
        } else if (!strcmp(kv[0], "exitdump")) {
            if (!qemu_plugin_bool_parse(kv[0], kv[1], &exitdump)) {
                goto bad;
            }
        } else {
            goto bad;
        }
        continue;
bad:
        fprintf(stderr, "j784s4-pctrace: bad option %s\n", argv[i]);
        return -1;
    }
    if (!info->system_emulation) {
        fprintf(stderr, "j784s4-pctrace: system emulation only\n");
        return -1;
    }
    rings = qemu_plugin_scoreboard_new(sizeof(Ring));
    qemu_plugin_register_vcpu_tb_trans_cb(id, tb_trans, NULL);
    qemu_plugin_register_atexit_cb(id, plugin_exit, NULL);
    return 0;
}
