/*
 * TI DMSC model: per-SoC data lookups and the AM64x descriptor
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

/*
 * The AM64x keeps the series' behaviour: 168 device ids all answered, the
 * fixed clock answers and the CPU side effects in ti-dmsc.c.
 */
const TIDmscSocData ti_dmsc_soc_am64x = {
    .name = "am64x",
    .fw_description = "QEMU_TI_DMSC (Wadims DMSC)", /* the AM64x series' */
    .fw_revision = 0x000a,                           /* the series' */
    .am64x_side_effects = true,
    .dev_id_limit = 168,
};

/* AM64x: A53SS0 cores 0 and 1, processor ids 0x20, 0x21, devices 135, 136. */
static const TIDmscCore am64x_cores[] = {
    { 0x20, 135, 0 },
    { 0x21, 136, 1 },
};

static const TIDmscCoreTable am64x_core_table = {
    .cores = am64x_cores,
    .num_cores = ARRAY_SIZE(am64x_cores),
    .firmware_like = false,
};

/*
 * J784S4: A72SS0 cores 0-3 and A72SS1 cores 0-3 are processor ids 32-39
 * and devices 202-209 (TF-A e0c4d3903b plat/ti/k3/board/j784s4/include/
 * board_def.h: PLAT_PROC_START_ID 32, PLAT_PROC_DEVICE_START_ID 202; TI's
 * TISCI J784S4 processor and device pages agree); MPIDR Aff1 is the
 * cluster, Aff0 the core (hw/arm/ti-j784s4.c). The cluster devices 198
 * and 200 and the board device 157 have no side effect here.
 */
static const TIDmscCore j784s4_cores[] = {
    { 0x20, 202, 0x000 }, { 0x21, 203, 0x001 },
    { 0x22, 204, 0x002 }, { 0x23, 205, 0x003 },
    { 0x24, 206, 0x100 }, { 0x25, 207, 0x101 },
    { 0x26, 208, 0x102 }, { 0x27, 209, 0x103 },
};

static const TIDmscCoreTable j784s4_core_table = {
    .cores = j784s4_cores,
    .num_cores = ARRAY_SIZE(j784s4_cores),
    .firmware_like = true,
};

/*
 * J784S4: the eight R5F cores, processor and device ids from TI's TISCI
 * J784S4 processor and device pages (ti-dmsc-j784s4.c) and TI Linux
 * 11.02.18's dts (k3-j784s4-j742s2-mcu-wakeup-common.dtsi and
 * -main-common.dtsi: ti,sci-proc-ids, ti,sci-dev-id). The AM64x has
 * none: its processor messages are the series'.
 */
static const TIDmscR5 j784s4_r5s[] = {
    { 0x01, 346, 0 }, { 0x02, 347, 0 },     /* MCU_R5FSS0 */
    { 0x06, 339, 1 }, { 0x07, 340, 1 },     /* R5FSS0 */
    { 0x08, 341, 2 }, { 0x09, 342, 2 },     /* R5FSS1 */
    { 0x0a, 343, 3 }, { 0x0b, 344, 3 },     /* R5FSS2 */
};

static const TIDmscR5Table j784s4_r5_table = {
    .r5s = j784s4_r5s,
    .num_r5s = ARRAY_SIZE(j784s4_r5s),
};

const TIDmscR5Table *ti_dmsc_soc_r5s(const TIDmscSocData *soc)
{
    return soc == &ti_dmsc_soc_j784s4 ? &j784s4_r5_table : NULL;
}

const TIDmscCoreTable *ti_dmsc_soc_cores(const TIDmscSocData *soc)
{
    if (soc == &ti_dmsc_soc_am64x) {
        return &am64x_core_table;
    }
    if (soc == &ti_dmsc_soc_j784s4) {
        return &j784s4_core_table;
    }
    return NULL;
}

const TIDmscSocData *ti_dmsc_soc_find(const char *name)
{
    if (!name || !strcmp(name, ti_dmsc_soc_am64x.name)) {
        return &ti_dmsc_soc_am64x;
    }
    if (!strcmp(name, ti_dmsc_soc_j784s4.name)) {
        return &ti_dmsc_soc_j784s4;
    }
    return NULL;
}

const TIDmscDevice *ti_dmsc_soc_device(const TIDmscSocData *soc, uint32_t id)
{
    size_t lo = 0, hi = soc->num_devices;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;

        if (soc->devices[mid].id == id) {
            return &soc->devices[mid];
        }
        if (soc->devices[mid].id < id) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return NULL;
}

static int ti_dmsc_clock_cmp(const TIDmscClock *c, uint32_t dev, uint32_t clk)
{
    if (c->dev != dev) {
        return c->dev < dev ? -1 : 1;
    }
    if (c->clk != clk) {
        return c->clk < clk ? -1 : 1;
    }
    return 0;
}

int ti_dmsc_soc_clock_index(const TIDmscSocData *soc, uint32_t dev,
                            uint32_t clk)
{
    size_t lo = 0, hi = soc->num_clocks;

    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int cmp = ti_dmsc_clock_cmp(&soc->clocks[mid], dev, clk);

        if (cmp == 0) {
            return mid;
        }
        if (cmp < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return -1;
}

bool ti_dmsc_soc_clock_has_parent(const TIDmscSocData *soc, int mux,
                                  uint32_t parent)
{
    const TIDmscClock *m;
    int idx;

    if (mux < 0 || (size_t)mux >= soc->num_clocks) {
        return false;
    }
    m = &soc->clocks[mux];
    if (!(m->flags & TI_DMSC_CLK_MUX) || parent <= m->clk ||
        parent > (uint32_t)m->clk + m->num_parents) {
        return false;
    }
    /* Parent ids follow their mux, so every entry in the span is one. */
    idx = ti_dmsc_soc_clock_index(soc, m->dev, parent);
    return idx >= 0 && (soc->clocks[idx].flags & TI_DMSC_CLK_PARENT);
}

const TIDmscHost *ti_dmsc_soc_host(const TIDmscSocData *soc, uint32_t id)
{
    for (size_t i = 0; i < soc->num_hosts; i++) {
        if (soc->hosts[i].id == id) {
            return &soc->hosts[i];
        }
    }
    return NULL;
}

const TIDmscProc *ti_dmsc_soc_proc(const TIDmscSocData *soc, uint32_t id)
{
    for (size_t i = 0; i < soc->num_procs; i++) {
        if (soc->procs[i].id == id) {
            return &soc->procs[i];
        }
    }
    return NULL;
}

bool ti_dmsc_soc_pick_rate(const TIDmscClock *c, uint64_t cur, uint64_t min,
                           uint64_t target, uint64_t max, uint64_t *rate)
{
    uint64_t r = (c->flags & TI_DMSC_CLK_FIXED) ? cur : target;

    if (r < min || r > max) {
        return false;
    }
    *rate = r;
    return true;
}

bool ti_dmsc_soc_rm_range(const TIDmscSocData *soc, uint16_t dev,
                          uint8_t subtype, uint8_t host, TIDmscRmAnswer *ans)
{
    return ti_dmsc_rm_table_range(soc->rm, dev, subtype, host, ans);
}

int ti_dmsc_rm_table_holders(const TIDmscRmTable *rm, uint16_t type,
                             uint32_t index, uint8_t *hosts, int max)
{
    size_t lo = 0, hi;
    int n = 0;

    if (!rm) {
        return 0;
    }
    hi = rm->num_ranges;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;

        if (rm->ranges[mid].type < type) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    for (size_t i = lo; i < rm->num_ranges && rm->ranges[i].type == type;
         i++) {
        const TIDmscRmRange *r = &rm->ranges[i];
        bool dup = false;

        if (index < r->start || index - r->start >= r->num) {
            continue;
        }
        for (int k = 0; k < n; k++) {
            dup |= hosts[k] == r->host;
        }
        if (!dup && n < max) {
            hosts[n++] = r->host;
        }
    }
    return n;
}

bool ti_dmsc_rm_table_range(const TIDmscRmTable *rm, uint16_t dev,
                            uint8_t subtype, uint8_t host,
                            TIDmscRmAnswer *ans)
{
    uint16_t type = ((dev & 0x3ff) << 6) | (subtype & 0x3f);
    size_t lo = 0, hi;
    int found = 0;

    memset(ans, 0, sizeof(*ans));
    if (!rm) {
        return false;
    }
    for (size_t i = 0; i < rm->num_nak_devs; i++) {
        bool held = rm->num_nak_hosts == 0;

        for (size_t j = 0; j < rm->num_nak_hosts; j++) {
            held |= rm->nak_hosts[j] == host;
        }
        if (rm->nak_devs[i] == (dev & 0x3ff) && held) {
            return false;
        }
    }
    /* The first row of (type, host). */
    hi = rm->num_ranges;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const TIDmscRmRange *r = &rm->ranges[mid];

        if (r->type < type || (r->type == type && r->host < host)) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    for (size_t i = lo; i < rm->num_ranges && found < 2; i++) {
        const TIDmscRmRange *r = &rm->ranges[i];

        if (r->type != type || r->host != host) {
            break;
        }
        /* HW-VERIFY(tisci): RM_GET_RESOURCE_RANGE for a host with two rows of one type answers the row with the lower start as range_start/range_num and the other as range_start_sec/range_num_sec; TI: not established in this pass (the model note says "with two rows the lower start comes first (inferred)"; the order in TI's RM board configuration is the other candidate); check: on an EVM booted with TI's rm-cfg, RM_GET_RESOURCE_RANGE (0x1500) from host 12 for a type rm-cfg.yaml gives host 12 two rows of, and compare which row comes back as the primary range (Linux prints both ranges with ti_sci debug on) */
        if (found++ == 0) {
            ans->start = r->start;
            ans->num = r->num;
        } else {
            ans->start_sec = r->start;
            ans->num_sec = r->num;
        }
    }
    return found > 0;
}

bool ti_dmsc_soc_rm_owns(const TIDmscSocData *soc, uint16_t dev,
                         uint8_t subtype, uint8_t host, uint32_t index)
{
    return ti_dmsc_rm_table_owns(soc->rm, dev, subtype, host, index);
}

bool ti_dmsc_rm_table_owns(const TIDmscRmTable *rm, uint16_t dev,
                           uint8_t subtype, uint8_t host, uint32_t index)
{
    uint16_t type = ((dev & 0x3ff) << 6) | (subtype & 0x3f);

    if (!rm) {
        return false;
    }
    for (size_t i = 0; i < rm->num_ranges; i++) {
        const TIDmscRmRange *r = &rm->ranges[i];

        if (r->type == type && r->host == host && index >= r->start &&
            index - r->start < r->num) {
            return true;
        }
    }
    return false;
}
