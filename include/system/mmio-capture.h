/*
 * MMIO capture: the QMP/HMP command's backend
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SYSTEM_MMIO_CAPTURE_H
#define SYSTEM_MMIO_CAPTURE_H

#include "qapi/qapi-types-misc.h"

/*
 * A machine's capture (hw/arm/ti-j784s4-capture.c) registers one; QMP
 * mmio-capture and HMP mmio_capture call it. Only one at a time.
 */
typedef MmioCaptureStatus *(*MmioCaptureFn)(void *opaque,
                                            MmioCaptureAction action,
                                            const char *file,
                                            const char *format,
                                            const char *blocks,
                                            const char *ranges,
                                            Error **errp);

void mmio_capture_register(MmioCaptureFn fn, void *opaque);

#endif
