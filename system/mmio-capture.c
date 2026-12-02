/*
 * MMIO capture: the QMP command mmio-capture and HMP mmio_capture
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The recording itself is the machine's (hw/arm/ti-j784s4-capture.c,
 * docs/j784s4/soc/model-structure.md); this only dispatches to it.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qapi/util.h"
#include "qapi/qapi-commands-misc.h"
#include "qobject/qdict.h"
#include "monitor/hmp.h"
#include "monitor/monitor.h"
#include "system/mmio-capture.h"

static MmioCaptureFn capture_fn;
static void *capture_opaque;

void mmio_capture_register(MmioCaptureFn fn, void *opaque)
{
    capture_fn = fn;
    capture_opaque = opaque;
}

MmioCaptureStatus *qmp_mmio_capture(MmioCaptureAction action,
                                    const char *file, const char *format,
                                    const char *blocks, const char *ranges,
                                    Error **errp)
{
    if (!capture_fn) {
        error_setg(errp, "this machine has no MMIO capture");
        return NULL;
    }
    return capture_fn(capture_opaque, action, file, format, blocks, ranges,
                      errp);
}

void hmp_mmio_capture(MonitorHMP *hmp, const QDict *qdict)
{
    const char *act = qdict_get_str(qdict, "action");
    const char *file = qdict_get_try_str(qdict, "file");
    Error *err = NULL;
    MmioCaptureStatus *st;
    int action = qapi_enum_parse(&MmioCaptureAction_lookup, act, -1, NULL);

    if (action < 0) {
        monitor_hmp_printf(hmp, "Error: action is start, stop, flush or "
                           "status\n");
        return;
    }
    st = qmp_mmio_capture(action, file, NULL, NULL, NULL, &err);
    if (!st) {
        monitor_hmp_printf(hmp, "Error: %s\n", error_get_pretty(err));
        error_free(err);
        return;
    }
    monitor_hmp_printf(hmp, "capture %s, file '%s' (%s), %" PRId64
                       " records; blocks '%s', ranges '%s', %" PRId64
                       " map parts\n", st->active ? "on" : "off", st->file,
                       st->format, st->records, st->blocks, st->ranges,
                       st->segments);
    qapi_free_MmioCaptureStatus(st);
}
