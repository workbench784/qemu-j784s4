/*
 * Epson RX8130CE real-time clock, I2C interface (hw/rtc/rx8130.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_RTC_RX8130_H
#define HW_RTC_RX8130_H

#define TYPE_RX8130 "rx8130"

/*
 * Its fixed 7-bit I2C address: Epson ETM50E-10 section 19.4 "Slave
 * address" (0110 010 + R/W)
 */
#define RX8130_I2C_ADDR 0x32

#endif
