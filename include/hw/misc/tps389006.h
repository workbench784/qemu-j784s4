/*
 * TI TPS389006-Q1 multichannel voltage supervisor (hw/misc/tps389006.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TPS389006_H
#define HW_MISC_TPS389006_H

#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_TPS389006 "tps389006"
OBJECT_DECLARE_SIMPLE_TYPE(TPS389006State, TPS389006)

#endif
