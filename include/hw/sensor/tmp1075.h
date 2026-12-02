/*
 * TI TMP1075 temperature sensor, I2C/SMBus interface (hw/sensor/tmp1075.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_SENSOR_TMP1075_H
#define HW_SENSOR_TMP1075_H

#define TYPE_TMP1075 "tmp1075"

/* The SMBus Alert Response Address: SBOS854F 7.3.2.6 (0001 100 + R) */
#define TMP1075_SMBUS_ARA 0x0c

#endif
