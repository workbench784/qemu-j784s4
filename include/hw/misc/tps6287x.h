/*
 * TI TPS6287x / TPS6287x-Q1 I2C step-down converters (hw/misc/tps6287x.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TPS6287X_H
#define HW_MISC_TPS6287X_H

#include "qom/object.h"

#define TYPE_TPS6287X "tps6287x"
OBJECT_DECLARE_TYPE(TPS6287xState, TPS6287xClass, TPS6287X)

/* The family members (abstract parent TYPE_TPS6287X) */
#define TYPE_TPS62872 "tps62872"        /* 12 A */
#define TYPE_TPS62873 "tps62873"        /* 15 A */

/* The output voltage in microvolts (0: not switching) */
uint32_t tps6287x_microvolt(TPS6287xState *s);

#endif
