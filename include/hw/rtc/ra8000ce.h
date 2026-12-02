/*
 * Epson RA8000CE real-time clock, I2C interface (hw/rtc/ra8000ce.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_RTC_RA8000CE_H
#define HW_RTC_RA8000CE_H

#define TYPE_RA8000CE "ra8000ce"

/* Its fixed 7-bit I2C address (Epson ETM64E-03, 3.1.2) */
#define RA8000CE_I2C_ADDR 0x32

#endif
