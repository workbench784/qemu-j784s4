/*
 * TI J784S4: the MMIO capture
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * His words (2026-11-29 13:18, README "Decisions"): "if they do we need
 * our very nice/good infrastructure to capture what they read/write in
 * those areas to quickly understand what is happening". Records every
 * guest read and write to a chosen set of the SoC's blocks, whether a
 * model answers them or the unmodelled catch-all does, to a file: time
 * (virtual and host ns), the master (CPU with PC, EL and security state,
 * or the DMA master by its TI Route ID), address, block (the smallest
 * region of the TRM's map, SPRUJ52E Tables 2-1 to 2-3, or the dtb name
 * where the TRM has none), offset, size, read or write, the value (a
 * read's as returned) and the result. docs/j784s4/soc/model-structure.md.
 *
 * Where: a memory access hook (system/memory.c), called for the region that
 * answered an access dispatched through memory_region_dispatch_read/
 * write: CPU MMIO (TCG's I/O path), DMA through address_space_rw, qtest.
 * The address recorded is the system memory's (the A72s' view): for a
 * region outside it that an alias in it maps (the C71SS DRU4-7, the
 * ti-k3-dru child's region, hw/misc/ti-j784s4-c7x.c ti_c7x_dru_realize),
 * whose address in its own root the hook gets, the alias's address, from
 * a table of those aliases walked at the first start
 * (ti-j784s4-alias-map.c, shared with the out-of-scope alarm).
 * Not seen: RAM-backed regions (TCG reads RAM directly), debug accesses
 * (gdbstub; attrs.debug). With no capture running the hook is unset: one
 * load and branch per access.
 *
 * Selection (capture-blocks): a comma list of case-insensitive globs over
 * the TRM's region names and the dtb-named unmodelled regions (all the
 * segments of the map a match covers); "unmodelled" for every access the
 * catch-all or a dtb-named unmodelled region answers (holes included);
 * "-GLOB" takes a match out (also out of "unmodelled"); later items win.
 * capture-ranges: BASE+SIZE or BASE-END (END the first address past),
 * comma-separated, recorded whatever the blocks say.
 *
 * Formats: "jsonl" (one object per line, schema "j784s4-capture-1": a
 * header line, then one line per access with every key always present)
 * or "bin" (the magic "J7CAPv1\n", then name records and 64-byte access
 * records, little-endian; tools/capture-summary.py reads both). The
 * layout of both is in docs/j784s4/soc/model-structure.md.
 *
 * Properties (aliased on the SoC: -global ti-j784s4.capture-file=FILE,
 * .capture-format=jsonl|bin, .capture-blocks=LIST, .capture-ranges=LIST,
 * .capture-start=on|off) and QMP mmio-capture / HMP mmio_capture
 * start|stop|flush|status during a run (system/mmio-capture.c).
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qapi/qapi-types-misc.h"
#include "qemu/cutils.h"
#include "qemu/error-report.h"
#include "qemu/timer.h"
#include "hw/arm/ti-j784s4-unmodelled.h"
#include "system/memory.h"
#include "system/mmio-capture.h"
#include "system/system.h"

#define CAP_DEFAULT_BLOCKS \
    "unmodelled,*GPU*,CODEC*,*WAVE521*,DSS*,PCIE*,USB*,UFS*,MCASP*"
#define CAP_MAGIC "J7CAPv1\n"
#define CAP_BUF (1 << 20)

typedef struct TIJ784S4CaptureRange {
    hwaddr lo, hi;          /* [lo, hi) */
} TIJ784S4CaptureRange;

/* the record types of the binary format */
enum { CAP_REC_NAME = 1, CAP_REC_ACCESS = 2 };
/* the kinds of a name record */
enum { CAP_NAME_BLOCK = 0, CAP_NAME_MASTER = 1, CAP_NAME_MODEL = 2 };
/* access record flags */
#define CAP_F_WRITE     0x01
#define CAP_F_CPU       0x02
#define CAP_F_PC_EXACT  0x04
#define CAP_F_SECURE    0x08
#define CAP_F_UNMOD     0x10

typedef struct CapRecord {     /* naturally aligned: no padding */
    uint8_t type;           /* CAP_REC_ACCESS */
    uint8_t flags;
    uint8_t size;
    uint8_t el;             /* 0xff: not a CPU */
    uint16_t block;         /* name ids */
    uint16_t master;
    uint16_t route;
    uint8_t privid;
    uint8_t result;         /* MemTxResult */
    int16_t cpu;            /* -1: not a CPU */
    uint16_t model;
    uint64_t t_ns;
    uint64_t host_ns;
    uint64_t addr;
    uint64_t offset;
    uint64_t value;
    uint64_t pc;
} CapRecord;

QEMU_BUILD_BUG_ON(sizeof(CapRecord) != 64);

/* The one capturing SoC: a memory access hook has no opaque. */
static TIJ784S4Unmodelled *cap_soc;

static const char *result_name(MemTxResult r)
{
    switch (r) {
    case MEMTX_OK:
        return "ok";
    case MEMTX_ERROR:
        return "error";
    case MEMTX_DECODE_ERROR:
        return "decode-error";
    case MEMTX_ACCESS_ERROR:
        return "access-error";
    default:
        return "other";
    }
}

static void sel_free(TIJ784S4CaptureSel *sel)
{
    if (sel) {
        g_free(sel->seg);
        g_array_free(sel->ranges, true);
        g_free(sel->blocks);
        g_free(sel->ranges_str);
        g_free(sel);
    }
}

/* Mark the segments of [@base, @base + @size) with @v. */
static void sel_mark(TIJ784S4Unmodelled *s, TIJ784S4CaptureSel *sel,
                     hwaddr base, uint64_t size, uint8_t v)
{
    size_t first, last;

    if (ti_j784s4_unmodelled_seg_range(s, base, size, &first, &last)) {
        for (size_t i = first; i <= last && i < sel->n_seg; i++) {
            sel->seg[i] = v;
        }
    }
}

static bool name_match(const char *pat_up, const char *name)
{
    g_autofree char *up = g_ascii_strup(name, -1);

    return g_pattern_match_simple(pat_up, up);
}

static TIJ784S4CaptureSel *sel_build(TIJ784S4Unmodelled *s,
                                     const char *blocks, const char *ranges,
                                     Error **errp)
{
    TIJ784S4CaptureSel *sel = g_new0(TIJ784S4CaptureSel, 1);
    g_auto(GStrv) items = g_strsplit(blocks ? blocks : "", ",", -1);

    sel->n_seg = s->n_segs;
    sel->seg = g_new0(uint8_t, sel->n_seg ? sel->n_seg : 1);
    sel->ranges = g_array_new(false, false, sizeof(TIJ784S4CaptureRange));
    sel->blocks = g_strdup(blocks ? blocks : "");
    sel->ranges_str = g_strdup(ranges ? ranges : "");

    for (char **it = items; *it; it++) {
        char *item = g_strstrip(*it);
        bool out = item[0] == '-';
        uint8_t v = out ? 2 : 1;
        g_autofree char *pat = g_ascii_strup(item + out, -1);
        unsigned n = 0;

        if (!*pat) {
            continue;
        }
        if (!strcmp(pat, "UNMODELLED")) {
            sel->unmod = !out;
            continue;
        }
        for (size_t i = 0; i < s->n_trm; i++) {
            if (name_match(pat, s->trm[i].name)) {
                sel_mark(s, sel, s->trm[i].base, s->trm[i].size, v);
                n++;
            }
        }
        for (unsigned i = 0; i < s->regions->len; i++) {
            TIJ784S4UnmodRegion *r = g_ptr_array_index(s->regions, i);

            if (name_match(pat, r->e.name)) {
                sel_mark(s, sel, r->e.base, r->e.size, v);
                n++;
            }
        }
        if (!n) {
            error_setg(errp, "capture-blocks '%s': no block of the map is "
                       "named so", item);
            sel_free(sel);
            return NULL;
        }
    }
    for (size_t i = 0; i < sel->n_seg; i++) {
        sel->n_in += sel->seg[i] == 1;
    }

    g_auto(GStrv) rs = g_strsplit(ranges ? ranges : "", ",", -1);
    for (char **it = rs; *it; it++) {
        char *item = g_strstrip(*it);
        const char *end;
        uint64_t a, b;
        TIJ784S4CaptureRange r;

        if (!*item) {
            continue;
        }
        if (qemu_strtou64(item, &end, 0, &a) < 0 ||
            (*end != '+' && *end != '-') ||
            qemu_strtou64(end + 1, NULL, 0, &b) < 0) {
            goto bad;
        }
        r.lo = a;
        r.hi = *end == '+' ? a + b : b;
        if (r.hi <= r.lo) {
            goto bad;
        }
        g_array_append_val(sel->ranges, r);
        continue;
bad:
        error_setg(errp, "capture-ranges '%s': not BASE+SIZE or BASE-END",
                   item);
        sel_free(sel);
        return NULL;
    }
    return sel;
}

/* The id of @name in the binary file, writing its name record if new. */
static uint16_t cap_id(TIJ784S4Capture *c, uint8_t kind, const char *name)
{
    g_autofree char *key = g_strdup_printf("%u:%s", kind, name);
    gpointer v = g_hash_table_lookup(c->ids, key);
    uint16_t id, len = strlen(name);
    uint8_t hdr[6];

    if (v) {
        return GPOINTER_TO_UINT(v) - 1;
    }
    id = g_hash_table_size(c->ids);
    g_hash_table_insert(c->ids, g_steal_pointer(&key),
                        GUINT_TO_POINTER(id + 1));
    hdr[0] = CAP_REC_NAME;
    hdr[1] = kind;
    stw_le_p(&hdr[2], id);
    stw_le_p(&hdr[4], len);
    fwrite(hdr, 1, sizeof(hdr), c->f);
    fwrite(name, 1, len, c->f);
    return id;
}

static uint64_t host_now_ns(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec * 1000000000ULL + ts.tv_nsec;
}

static void master_name(const TIJ784S4Who *w, char *buf, size_t len)
{
    switch (w->kind) {
    case TI_J784S4_WHO_DMA:
        if (w->module) {
            snprintf(buf, len, "dma %s %s", w->module, w->iface);
        } else {
            snprintf(buf, len, "dma route %u", w->routeid);
        }
        break;
    case TI_J784S4_WHO_CPU:
    case TI_J784S4_WHO_QTEST:
        pstrcpy(buf, len, w->name);
        break;
    case TI_J784S4_WHO_REQ:
        snprintf(buf, len, "dma requester 0x%x", w->requester);
        break;
    default:
        pstrcpy(buf, len, "dma/unknown");
        break;
    }
}

static void cap_hook(MemoryRegion *mr, hwaddr addr, hwaddr abs_addr,
                     uint64_t value, MemOp op, MemTxAttrs attrs,
                     bool is_write, MemTxResult result)
{
    TIJ784S4Unmodelled *s = qatomic_read(&cap_soc);
    TIJ784S4Capture *c;
    TIJ784S4CaptureSel *sel;
    const TIJ784S4AliasTable *al;
    bool unmod, in = false;
    size_t seg = 0;
    const char *block = NULL;
    hwaddr base = 0;
    bool have;
    TIJ784S4Who w;
    char master[96];
    const char *model;
    uint64_t t_ns, host_ns;

    if (!s || attrs.debug) {
        return;
    }
    c = &s->cap;
    sel = qatomic_read(&c->sel);
    if (!sel) {
        return;
    }
    /* a region outside the system memory: at its alias's address */
    al = qatomic_load_acquire(&c->aliases);
    if (al && al->n && !ti_j784s4_in_system_memory(mr)) {
        ti_j784s4_alias_table_find(al, mr, addr, &abs_addr);
    }
    unmod = mr->owner == OBJECT(s);
    have = ti_j784s4_unmodelled_lookup(s, abs_addr, &seg, &block, &base);
    if (have && seg < sel->n_seg) {
        in = sel->seg[seg] == 1 || (sel->seg[seg] == 0 && unmod && sel->unmod);
    } else {
        in = unmod && sel->unmod;
    }
    for (guint i = 0; !in && i < sel->ranges->len; i++) {
        TIJ784S4CaptureRange *r = &g_array_index(sel->ranges,
                                                 TIJ784S4CaptureRange, i);

        in = abs_addr >= r->lo && abs_addr < r->hi;
    }
    if (!in) {
        return;
    }

    t_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    host_ns = host_now_ns();
    ti_j784s4_who(attrs, is_write, &w);
    master_name(&w, master, sizeof(master));
    model = memory_region_name(mr);
    if (!have || !strcmp(block, "hole")) {
        /* no TRM region: a dtb-named region's or the model's own name */
        if (unmod && mr != &s->catchall) {
            TIJ784S4UnmodRegion *r = container_of(mr, TIJ784S4UnmodRegion,
                                                  mr);
            block = r->e.name;
            base = r->e.base;
        } else if (!unmod) {
            block = model;
            base = abs_addr - addr;
        } else if (!have) {
            block = "hole";
        }
    }

    qemu_mutex_lock(&c->lock);
    if (!c->active || !c->f) {
        qemu_mutex_unlock(&c->lock);
        return;
    }
    c->records++;
    if (c->bin) {
        CapRecord rec = {
            .type = CAP_REC_ACCESS,
            .flags = (is_write ? CAP_F_WRITE : 0) |
                     (w.kind == TI_J784S4_WHO_CPU ? CAP_F_CPU : 0) |
                     (w.pc_exact ? CAP_F_PC_EXACT : 0) |
                     (attrs.secure ? CAP_F_SECURE : 0) |
                     (unmod ? CAP_F_UNMOD : 0),
            .size = memop_size(op),
            .el = w.el < 0 ? 0xff : w.el,
            .privid = w.privid,
            .result = result,
        };
        uint16_t bid = cap_id(c, CAP_NAME_BLOCK, block);
        uint16_t mid = cap_id(c, CAP_NAME_MASTER, master);
        uint16_t did = cap_id(c, CAP_NAME_MODEL, model ? model : "");

        stw_le_p(&rec.block, bid);
        stw_le_p(&rec.master, mid);
        stw_le_p(&rec.route, w.routeid);
        stw_le_p(&rec.cpu, w.cpu_index);
        stw_le_p(&rec.model, did);
        stq_le_p(&rec.t_ns, t_ns);
        stq_le_p(&rec.host_ns, host_ns);
        stq_le_p(&rec.addr, abs_addr);
        stq_le_p(&rec.offset, abs_addr - base);
        stq_le_p(&rec.value, value);
        stq_le_p(&rec.pc, w.kind == TI_J784S4_WHO_CPU ? w.pc : 0);
        fwrite(&rec, 1, sizeof(rec), c->f);
    } else {
        char pc[24], cpu[8], el[8], route[8], privid[8];

        if (w.kind == TI_J784S4_WHO_CPU) {
            snprintf(pc, sizeof(pc), "\"0x%" PRIx64 "\"", w.pc);
            snprintf(cpu, sizeof(cpu), "%d", w.cpu_index);
            snprintf(el, sizeof(el), "%d", w.el);
        } else {
            pstrcpy(pc, sizeof(pc), "null");
            pstrcpy(cpu, sizeof(cpu), "null");
            pstrcpy(el, sizeof(el), "null");
        }
        if (w.routeid) {
            snprintf(route, sizeof(route), "%u", w.routeid);
        } else {
            pstrcpy(route, sizeof(route), "null");
        }
        if (w.privid) {
            snprintf(privid, sizeof(privid), "%u", w.privid);
        } else {
            pstrcpy(privid, sizeof(privid), "null");
        }
        /* names are TRM, dtb and QEMU region names: no quotes in them */
        fprintf(c->f,
                "{\"seq\":%" PRIu64 ",\"t_ns\":%" PRIu64
                ",\"host_ns\":%" PRIu64 ",\"master\":\"%s\",\"cpu\":%s"
                ",\"pc\":%s,\"pc_exact\":%s,\"el\":%s,\"secure\":%s"
                ",\"route\":%s,\"priv_id\":%s,\"op\":\"%c\""
                ",\"addr\":\"0x%" HWADDR_PRIx "\",\"block\":\"%s\""
                ",\"offset\":\"0x%" HWADDR_PRIx "\",\"size\":%u"
                ",\"value\":\"0x%" PRIx64 "\",\"result\":\"%s\""
                ",\"model\":\"%s\",\"unmodelled\":%s}\n",
                c->records, t_ns, host_ns, master, cpu, pc,
                w.kind == TI_J784S4_WHO_CPU ?
                    (w.pc_exact ? "true" : "false") : "null",
                el, attrs.secure ? "true" : "false", route, privid,
                is_write ? 'w' : 'r', abs_addr, block, abs_addr - base,
                memop_size(op), value, result_name(result),
                model ? model : "", unmod ? "true" : "false");
    }
    qemu_mutex_unlock(&c->lock);
}

/* With c->lock held. */
static void cap_close(TIJ784S4Capture *c)
{
    if (c->f) {
        fclose(c->f);
        c->f = NULL;
    }
}

/* Open @file (truncated unless @append) with c->lock held. */
static bool cap_open(TIJ784S4Capture *c, const char *file, bool bin,
                     bool append, Error **errp)
{
    FILE *f = fopen(file, append ? "ab" : "wb");

    if (!f) {
        error_setg_errno(errp, errno, "capture-file %s", file);
        return false;
    }
    cap_close(c);
    setvbuf(f, NULL, _IOFBF, CAP_BUF);
    c->f = f;
    c->bin = bin;
    if (c->cur_file != file) {
        g_free(c->cur_file);
        c->cur_file = g_strdup(file);
    }
    if (!append) {
        c->records = 0;
    }
    /* a binary file's names are per file: a new file, new ids */
    g_hash_table_remove_all(c->ids);
    if (bin) {
        if (ftell(f) == 0) {
            fwrite(CAP_MAGIC, 1, strlen(CAP_MAGIC), f);
        }
    } else {
        fprintf(f, "{\"schema\":\"j784s4-capture-1\",\"host_ns\":%" PRIu64
                ",\"t_ns\":%" PRIu64 ",\"blocks\":\"%s\",\"ranges\":\"%s\"}\n",
                host_now_ns(), qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
                c->sel ? c->sel->blocks : "",
                c->sel ? c->sel->ranges_str : "");
    }
    return true;
}

static bool parse_format(const char *fmt, bool *bin, Error **errp)
{
    if (!fmt || !*fmt || !strcmp(fmt, "jsonl")) {
        *bin = false;
    } else if (!strcmp(fmt, "bin")) {
        *bin = true;
    } else {
        error_setg(errp, "capture-format '%s': jsonl or bin", fmt);
        return false;
    }
    return true;
}

static MmioCaptureStatus *cap_status(TIJ784S4Capture *c)
{
    MmioCaptureStatus *st = g_new0(MmioCaptureStatus, 1);

    st->active = c->active;
    st->file = g_strdup(c->cur_file ? c->cur_file : "");
    st->format = g_strdup(c->bin ? "bin" : "jsonl");
    st->records = c->records;
    st->blocks = g_strdup(c->sel ? c->sel->blocks : "");
    st->ranges = g_strdup(c->sel ? c->sel->ranges_str : "");
    st->segments = c->sel ? c->sel->n_in : 0;
    return st;
}

static MmioCaptureStatus *cap_command(void *opaque, MmioCaptureAction action,
                                      const char *file, const char *format,
                                      const char *blocks, const char *ranges,
                                      Error **errp)
{
    TIJ784S4Unmodelled *s = opaque;
    TIJ784S4Capture *c = &s->cap;
    MmioCaptureStatus *st = NULL;
    TIJ784S4CaptureSel *sel = NULL;
    bool bin = c->bin;

    if (action == MMIO_CAPTURE_ACTION_START) {
        if (format && !parse_format(format, &bin, errp)) {
            return NULL;
        }
        if (format && !file && c->f && bin != c->bin) {
            error_setg(errp, "a new format needs a new file");
            return NULL;
        }
        if (blocks || ranges || !c->sel) {
            sel = sel_build(s, blocks ? blocks :
                            (c->sel ? c->sel->blocks : c->blocks),
                            ranges ? ranges :
                            (c->sel ? c->sel->ranges_str : c->ranges), errp);
            if (!sel) {
                return NULL;
            }
        }
    }

    qemu_mutex_lock(&c->lock);
    switch (action) {
    case MMIO_CAPTURE_ACTION_START:
        if (sel) {
            /* the hook may still read the old one: kept until exit */
            if (c->sel) {
                g_ptr_array_add(c->old_sels, c->sel);
            }
            qatomic_set(&c->sel, sel);
        }
        if (file) {
            if (!cap_open(c, file, bin, false, errp)) {
                goto out;
            }
        } else if (!c->f) {
            if (!c->cur_file) {
                error_setg(errp, "no capture file: give one");
                goto out;
            }
            if (!cap_open(c, c->cur_file, bin, true, errp)) {
                goto out;
            }
        }
        if (!c->aliases) {
            /* the machine is built: walked once, kept */
            TIJ784S4AliasTable *t = g_new0(TIJ784S4AliasTable, 1);

            ti_j784s4_alias_table_build(t, NULL, NULL);
            qatomic_store_release(&c->aliases, t);
        }
        c->active = true;
        qatomic_set(&cap_soc, s);
        if (!memory_access_hook_add(cap_hook)) {
            error_setg(errp, "no free memory access hook");
            c->active = false;
            goto out;
        }
        break;
    case MMIO_CAPTURE_ACTION_STOP:
        memory_access_hook_remove(cap_hook);
        c->active = false;
        cap_close(c);
        break;
    case MMIO_CAPTURE_ACTION_FLUSH:
        if (c->f) {
            fflush(c->f);
        }
        break;
    default:
        break;
    }
    st = cap_status(c);
out:
    qemu_mutex_unlock(&c->lock);
    return st;
}

static void cap_exit(Notifier *n, void *data)
{
    TIJ784S4Capture *c = container_of(n, TIJ784S4Capture, exit);

    memory_access_hook_remove(cap_hook);
    qemu_mutex_lock(&c->lock);
    c->active = false;
    cap_close(c);
    qemu_mutex_unlock(&c->lock);
}

/* At machine init done: the TRM map is built, the guest not yet run. */
static void cap_init_done(Notifier *n, void *data)
{
    TIJ784S4Capture *c = container_of(n, TIJ784S4Capture, init_done);
    TIJ784S4Unmodelled *s = container_of(c, TIJ784S4Unmodelled, cap);
    Error *err = NULL;
    MmioCaptureStatus *st;

    if (!c->file || !*c->file || !c->start) {
        return;
    }
    st = cap_command(s, MMIO_CAPTURE_ACTION_START, c->file, c->format,
                     NULL, NULL, &err);
    if (!st) {
        error_report_err(err);
        exit(1);
    }
    qapi_free_MmioCaptureStatus(st);
}

void ti_j784s4_capture_init(TIJ784S4Unmodelled *s)
{
    TIJ784S4Capture *c = &s->cap;

    qemu_mutex_init(&c->lock);
    c->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    c->old_sels = g_ptr_array_new_with_free_func(
                      (GDestroyNotify)sel_free);
    /* string properties have no default: before -global applies */
    c->blocks = g_strdup(CAP_DEFAULT_BLOCKS);
}

void ti_j784s4_capture_realize(TIJ784S4Unmodelled *s, Error **errp)
{
    TIJ784S4Capture *c = &s->cap;
    bool bin;

    if (!parse_format(c->format, &bin, errp)) {
        return;
    }
    c->bin = bin;
    if (c->file && *c->file) {
        c->cur_file = g_strdup(c->file);
    }
    c->init_done.notify = cap_init_done;
    qemu_add_machine_init_done_notifier(&c->init_done);
    c->exit.notify = cap_exit;
    qemu_add_exit_notifier(&c->exit);
    mmio_capture_register(cap_command, s);
}
