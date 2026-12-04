/*
 * TI J784S4: device MMIO gated on its PSC LPSC (machine psc-gate)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * On silicon a module whose LPSC is not in Enable (MDSTAT.STATE 3), or
 * whose power domain is off, has its clock gated (and in SwRstDisable or
 * SyncReset its module reset asserted): software that forgets to power a
 * module on does not reach it. The PSC model (hw/misc/ti-k3-psc.c) moves
 * the LPSC states but leaves every device reachable. This gate puts that
 * check in front of the device windows of the table below:
 *   psc-gate=off  (default) nothing is mapped; the model as before.
 *   psc-gate=log  an access while the module is off goes through
 *                 unchanged, with one trace event (j784s4_psc_gate) and
 *                 one LOG_GUEST_ERROR line per window, the first one.
 *                 The gate stays mapped and forwards every access: it is
 *                 not unmapped from inside its own access (that lost the
 *                 first access: a read gave 0).
 *   psc-gate=on   an access while the module is off reads 0 and its
 *                 write is dropped (and is logged as in log mode, once).
 * HW-VERIFY(psc): an access to a module whose LPSC is not Enable or whose PD is off reads 0 and drops writes (psc-gate=on); TI: silent (TRM SPRUJ52E 5.2 has no PSC functional chapter, the psc register sheets give fields only, TI U-Boot/Linux say nothing); check: on a board, from the A72 with UART2 (LPSC 44, PD 1) left in SwRstDisable, read 0x02820050 (MVR): 0, a hang, or a data abort
 *
 * The map: each row is a device register window (base in the system
 * map, TRM SPRUJ52E Table 2-1) and the LPSC of its module: (psc, pd,
 * lpsc) as hw/misc/ti-dmsc-j784s4-psc.c gives the TISCI device (TRM
 * 5.2.2 Tables 5-11 PSC0, 5-12 BOLTON_PSC0, 5-13 WKUP_PSC0; psc numbers
 * as TI U-Boot's r5/j784s4/dev-data.c: 0 WKUP_PSC0, 1 BOLTON_PSC0,
 * 2 PSC0). Modules of the always-on LPSC 0 (PD 0) are not in it, nor
 * RAM-like windows (an XIP or SRAM window cannot sit behind an I/O gate).
 * The gate is mapped over the subregion of the system memory that starts
 * at the row's base (the device's window, all its size); a row with no
 * such window is skipped (trace j784s4_psc_gate_map). Every view that
 * reaches the device through the system memory (A72, R5F, DMA) meets it.
 * The LPSC's power domain is the PSC's own ("lpsc-pd"); the row's pd is
 * the TRM's, kept for the reader (a mismatch is reported at realize).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qemu/bswap.h"
#include "system/memory.h"
#include "system/address-spaces.h"
#include "hw/arm/ti-j784s4.h"
#include "hw/arm/ti-j784s4-unmodelled.h"
#include "hw/misc/ti-k3-psc.h"
#include "trace.h"

typedef struct J784S4PscGateMap {
    const char *module;     /* TISCI device name (ti-dmsc-j784s4-psc.c) */
    hwaddr base;            /* the window's start, TRM Table 2-1 */
    uint8_t psc;            /* 0 WKUP_PSC0, 1 BOLTON_PSC0, 2 PSC0 */
    uint8_t pd;             /* TRM Tables 5-11 to 5-13 */
    uint8_t lpsc;
} J784S4PscGateMap;

/* BEGIN TABLE (rows: module, base, psc, pd, lpsc) */
/*
 * J784S4 MMIO windows gated on their module's LPSC state:
 *   { TISCI device name, window base (A72/system view), psc, pd, lpsc }
 * psc: 0 WKUP_PSC0, 1 BOLTON_PSC0, 2 PSC0 (MAIN), U-Boot's numbering.
 *
 * (psc, pd, lpsc) and device names/ids copied from
 * hw/misc/ti-dmsc-j784s4-psc.c (j784s4 a10f9d41c2); where a device has
 * two rows (MCU_FSS0_OSPI_0/1, MCU_FSS0_HYPERBUS1P0_0: LPSC 0 and its
 * own), the row that is not PD 0 / LPSC 0 is taken. Devices whose only
 * LPSC is PD 0 / LPSC 0 are left out.
 *
 * Bases: the start of the window the model maps in get_system_memory()
 * (hw/arm/ti-j784s4.c), each checked against TRM SPRUJ52E Tables
 * 2-1 (MAIN), 2-2 (MCU) and 2-3 (WKUP), read from the TRM split into
 *   files: T2-1 pNN = 2.1-memory-map.partNN.md, T2-2 =
 *   2.2-memory-map.md, T2-3 = 2.3-memory-map.md

 * (Table 2-1 spans 16 split parts, hence "pNN"; MCU/WKUP peripherals
 * are in Tables 2-2/2-3 only, at the same addresses in the A72 view.)
 * "l.<n>" is the row's line in that file; "+0x<off>" marks a model
 * window that starts inside that TRM row (a separate subregion of the
 * system memory at that offset).
 */
static const J784S4PscGateMap j784s4_psc_gate_map[] = {
    { "UART0", 0x02800000ULL, 2, 1, 43 },  /* T2-1 p01 l.202; dev 146 */
    { "UART1", 0x02810000ULL, 2, 1, 43 },  /* T2-1 p01 l.203; dev 388 */
    { "UART2", 0x02820000ULL, 2, 1, 44 },  /* T2-1 p01 l.204; dev 389 */
    { "UART3", 0x02830000ULL, 2, 1, 44 },  /* T2-1 p01 l.205; dev 390 */
    { "UART4", 0x02840000ULL, 2, 1, 45 },  /* T2-1 p01 l.206; dev 391 */
    { "UART5", 0x02850000ULL, 2, 1, 45 },  /* T2-1 p01 l.207; dev 392 */
    { "UART6", 0x02860000ULL, 2, 1, 45 },  /* T2-1 p02 l.9; dev 393 */
    { "UART7", 0x02870000ULL, 2, 1, 45 },  /* T2-1 p02 l.10; dev 394 */
    { "UART8", 0x02880000ULL, 2, 1, 45 },  /* T2-1 p02 l.11; dev 395 */
    { "UART9", 0x02890000ULL, 2, 1, 45 },  /* T2-1 p02 l.12; dev 396 */
    { "WKUP_UART0", 0x42300000ULL, 0, 0, 3 },  /* T2-3 l.17; dev 397 */
    { "I2C0", 0x02000000ULL, 2, 0, 7 },  /* T2-1 p01 l.73; dev 270 */
    { "I2C1", 0x02010000ULL, 2, 1, 46 },  /* T2-1 p01 l.74; dev 271 */
    { "I2C2", 0x02020000ULL, 2, 1, 46 },  /* T2-1 p01 l.75; dev 272 */
    { "I2C3", 0x02030000ULL, 2, 1, 46 },  /* T2-1 p01 l.76; dev 273 */
    { "I2C4", 0x02040000ULL, 2, 1, 47 },  /* T2-1 p01 l.77; dev 274 */
    { "I2C5", 0x02050000ULL, 2, 1, 47 },  /* T2-1 p01 l.78; dev 275 */
    { "I2C6", 0x02060000ULL, 2, 1, 47 },  /* T2-1 p01 l.79; dev 276 */
    { "WKUP_I2C0", 0x42120000ULL, 0, 0, 3 },  /* T2-3 l.15; dev 279 */
    { "MCSPI0", 0x02100000ULL, 2, 1, 41 },  /* T2-1 p01 l.80; dev 376 */
    { "MCSPI1", 0x02110000ULL, 2, 1, 41 },  /* T2-1 p01 l.81; dev 377 */
    { "MCSPI2", 0x02120000ULL, 2, 1, 41 },  /* T2-1 p01 l.82; dev 378 */
    { "MCSPI3", 0x02130000ULL, 2, 1, 41 },  /* T2-1 p01 l.83; dev 379 */
    { "MCSPI4", 0x02140000ULL, 2, 1, 42 },  /* T2-1 p01 l.84; dev 380 */
    { "MCSPI5", 0x02150000ULL, 2, 1, 42 },  /* T2-1 p01 l.85; dev 381 */
    { "MCSPI6", 0x02160000ULL, 2, 1, 42 },  /* T2-1 p01 l.86; dev 382 */
    { "MCSPI7", 0x02170000ULL, 2, 1, 42 },  /* T2-1 p01 l.87; dev 383 */
    { "GPIO2", 0x00610000ULL, 2, 0, 9 },  /* T2-1 p01 l.15; dev 164 */
    { "GPIO4", 0x00620000ULL, 2, 0, 9 },  /* T2-1 p01 l.16; dev 165 */
    { "GPIO6", 0x00630000ULL, 2, 0, 9 },  /* T2-1 p01 l.17; dev 166 */
    { "WKUP_GPIO0", 0x42110000ULL, 0, 0, 3 },  /* T2-3 l.14; dev 167 */
    { "WKUP_GPIO1", 0x42100000ULL, 0, 0, 3 },  /* T2-3 l.13; dev 168 */
    { "MCAN0", 0x02700000ULL, 2, 1, 34 },  /* T2-1 p01 l.152; dev 245 */
    { "MCAN0", 0x02701000ULL, 2, 1, 34 },  /* T2-1 p01 l.153; dev 245 */
    { "MCAN0", 0x02708000ULL, 2, 1, 34 },  /* T2-1 p01 l.154; dev 245 */
    { "MCAN1", 0x02710000ULL, 2, 1, 35 },  /* T2-1 p01 l.155; dev 246 */
    { "MCAN1", 0x02711000ULL, 2, 1, 35 },  /* T2-1 p01 l.161; dev 246 */
    { "MCAN1", 0x02718000ULL, 2, 1, 35 },  /* T2-1 p01 l.162; dev 246 */
    { "MCAN2", 0x02720000ULL, 2, 1, 36 },  /* T2-1 p01 l.163; dev 247 */
    { "MCAN2", 0x02721000ULL, 2, 1, 36 },  /* T2-1 p01 l.164; dev 247 */
    { "MCAN2", 0x02728000ULL, 2, 1, 36 },  /* T2-1 p01 l.165; dev 247 */
    { "MCAN3", 0x02730000ULL, 2, 1, 37 },  /* T2-1 p01 l.166; dev 248 */
    { "MCAN3", 0x02731000ULL, 2, 1, 37 },  /* T2-1 p01 l.167; dev 248 */
    { "MCAN3", 0x02738000ULL, 2, 1, 37 },  /* T2-1 p01 l.168; dev 248 */
    { "MCAN4", 0x02740000ULL, 2, 1, 38 },  /* T2-1 p01 l.169; dev 249 */
    { "MCAN4", 0x02741000ULL, 2, 1, 38 },  /* T2-1 p01 l.170; dev 249 */
    { "MCAN4", 0x02748000ULL, 2, 1, 38 },  /* T2-1 p01 l.171; dev 249 */
    { "MCAN5", 0x02750000ULL, 2, 1, 38 },  /* T2-1 p01 l.172; dev 250 */
    { "MCAN5", 0x02751000ULL, 2, 1, 38 },  /* T2-1 p01 l.173; dev 250 */
    { "MCAN5", 0x02758000ULL, 2, 1, 38 },  /* T2-1 p01 l.174; dev 250 */
    { "MCAN6", 0x02760000ULL, 2, 1, 38 },  /* T2-1 p01 l.175; dev 251 */
    { "MCAN6", 0x02761000ULL, 2, 1, 38 },  /* T2-1 p01 l.176; dev 251 */
    { "MCAN6", 0x02768000ULL, 2, 1, 38 },  /* T2-1 p01 l.177; dev 251 */
    { "MCAN7", 0x02770000ULL, 2, 1, 38 },  /* T2-1 p01 l.178; dev 252 */
    { "MCAN7", 0x02771000ULL, 2, 1, 38 },  /* T2-1 p01 l.179; dev 252 */
    { "MCAN7", 0x02778000ULL, 2, 1, 38 },  /* T2-1 p01 l.180; dev 252 */
    { "MCAN8", 0x02780000ULL, 2, 1, 38 },  /* T2-1 p01 l.181; dev 253 */
    { "MCAN8", 0x02781000ULL, 2, 1, 38 },  /* T2-1 p01 l.182; dev 253 */
    { "MCAN8", 0x02788000ULL, 2, 1, 38 },  /* T2-1 p01 l.183; dev 253 */
    { "MCAN9", 0x02790000ULL, 2, 1, 38 },  /* T2-1 p01 l.184; dev 254 */
    { "MCAN9", 0x02791000ULL, 2, 1, 38 },  /* T2-1 p01 l.185; dev 254 */
    { "MCAN9", 0x02798000ULL, 2, 1, 38 },  /* T2-1 p01 l.186; dev 254 */
    { "MCAN10", 0x027A0000ULL, 2, 1, 39 },  /* T2-1 p01 l.187; dev 255 */
    { "MCAN10", 0x027A1000ULL, 2, 1, 39 },  /* T2-1 p01 l.188; dev 255 */
    { "MCAN10", 0x027A8000ULL, 2, 1, 39 },  /* T2-1 p01 l.189; dev 255 */
    { "MCAN11", 0x027B0000ULL, 2, 1, 39 },  /* T2-1 p01 l.190; dev 256 */
    { "MCAN11", 0x027B1000ULL, 2, 1, 39 },  /* T2-1 p01 l.191; dev 256 */
    { "MCAN11", 0x027B8000ULL, 2, 1, 39 },  /* T2-1 p01 l.192; dev 256 */
    { "MCAN12", 0x027C0000ULL, 2, 1, 39 },  /* T2-1 p01 l.193; dev 257 */
    { "MCAN12", 0x027C1000ULL, 2, 1, 39 },  /* T2-1 p01 l.194; dev 257 */
    { "MCAN12", 0x027C8000ULL, 2, 1, 39 },  /* T2-1 p01 l.195; dev 257 */
    { "MCAN13", 0x027D0000ULL, 2, 1, 39 },  /* T2-1 p01 l.196; dev 258 */
    { "MCAN13", 0x027D1000ULL, 2, 1, 39 },  /* T2-1 p01 l.197; dev 258 */
    { "MCAN13", 0x027D8000ULL, 2, 1, 39 },  /* T2-1 p01 l.198; dev 258 */
    { "MCAN14", 0x02680000ULL, 2, 1, 39 },  /* T2-1 p01 l.140; dev 259 */
    { "MCAN14", 0x02681000ULL, 2, 1, 39 },  /* T2-1 p01 l.141; dev 259 */
    { "MCAN14", 0x02688000ULL, 2, 1, 39 },  /* T2-1 p01 l.142; dev 259 */
    { "MCAN15", 0x02690000ULL, 2, 1, 39 },  /* T2-1 p01 l.143; dev 260 */
    { "MCAN15", 0x02691000ULL, 2, 1, 39 },  /* T2-1 p01 l.144; dev 260 */
    { "MCAN15", 0x02698000ULL, 2, 1, 39 },  /* T2-1 p01 l.145; dev 260 */
    { "MCAN16", 0x026A0000ULL, 2, 1, 39 },  /* T2-1 p01 l.146; dev 261 */
    { "MCAN16", 0x026A1000ULL, 2, 1, 39 },  /* T2-1 p01 l.147; dev 261 */
    { "MCAN16", 0x026A8000ULL, 2, 1, 39 },  /* T2-1 p01 l.148; dev 261 */
    { "MCAN17", 0x026B0000ULL, 2, 1, 39 },  /* T2-1 p01 l.149; dev 262 */
    { "MCAN17", 0x026B1000ULL, 2, 1, 39 },  /* T2-1 p01 l.150; dev 262 */
    { "MCAN17", 0x026B8000ULL, 2, 1, 39 },  /* T2-1 p01 l.151; dev 262 */
    { "MCU_MCAN0", 0x40500000ULL, 0, 0, 8 },  /* T2-2 l.71; dev 263 */
    { "MCU_MCAN0", 0x40520000ULL, 0, 0, 8 },  /* T2-2 l.72; dev 263 */
    { "MCU_MCAN0", 0x40528000ULL, 0, 0, 8 },  /* T2-2 l.73; dev 263 */
    { "MCU_MCAN1", 0x40540000ULL, 0, 0, 9 },  /* T2-2 l.74; dev 264 */
    { "MCU_MCAN1", 0x40560000ULL, 0, 0, 9 },  /* T2-2 l.75; dev 264 */
    { "MCU_MCAN1", 0x40568000ULL, 0, 0, 9 },  /* T2-2 l.76; dev 264 */
    { "TIMER0", 0x02400000ULL, 2, 11, 70 },  /* T2-1 p01 l.109; dev 97 */
    { "TIMER1", 0x02410000ULL, 2, 11, 71 },  /* T2-1 p01 l.110; dev 98 */
    { "TIMER2", 0x02420000ULL, 2, 11, 72 },  /* T2-1 p01 l.111; dev 99 */
    { "TIMER3", 0x02430000ULL, 2, 11, 73 },  /* T2-1 p01 l.112; dev 100 */
    { "TIMER8", 0x02480000ULL, 2, 0, 11 },  /* T2-1 p01 l.117; dev 105 */
    { "TIMER9", 0x02490000ULL, 2, 0, 11 },  /* T2-1 p01 l.118; dev 106 */
    { "TIMER10", 0x024A0000ULL, 2, 0, 11 },  /* T2-1 p01 l.119; dev 107 */
    { "TIMER11", 0x024B0000ULL, 2, 0, 11 },  /* T2-1 p01 l.120; dev 108 */
    { "TIMER12", 0x024C0000ULL, 2, 0, 11 },  /* T2-1 p01 l.121; dev 109 */
    { "TIMER13", 0x024D0000ULL, 2, 0, 11 },  /* T2-1 p01 l.122; dev 110 */
    { "TIMER14", 0x024E0000ULL, 2, 0, 11 },  /* T2-1 p01 l.123; dev 111 */
    { "TIMER15", 0x024F0000ULL, 2, 0, 11 },  /* T2-1 p01 l.124; dev 112 */
    { "TIMER16", 0x02500000ULL, 2, 0, 11 },  /* T2-1 p01 l.125; dev 113 */
    { "TIMER17", 0x02510000ULL, 2, 0, 11 },  /* T2-1 p01 l.126; dev 114 */
    { "TIMER18", 0x02520000ULL, 2, 0, 11 },  /* T2-1 p01 l.127; dev 115 */
    { "TIMER19", 0x02530000ULL, 2, 0, 11 },  /* T2-1 p01 l.128; dev 116 */
    { "RTI0", 0x02200000ULL, 2, 15, 80 },  /* T2-1 p01 l.88; dev 348 */
    { "RTI1", 0x02210000ULL, 2, 16, 81 },  /* T2-1 p01 l.89; dev 349 */
    { "RTI2", 0x02220000ULL, 2, 30, 108 },  /* T2-1 p01 l.90; dev 350 */
    { "RTI3", 0x02230000ULL, 2, 31, 109 },  /* T2-1 p01 l.91; dev 351 */
    { "RTI4", 0x02240000ULL, 2, 18, 84 },  /* T2-1 p01 l.92; dev 352 */
    { "RTI5", 0x02250000ULL, 2, 19, 85 },  /* T2-1 p01 l.93; dev 353 */
    { "RTI6", 0x02260000ULL, 2, 32, 110 },  /* T2-1 p01 l.94; dev 354 */
    { "RTI7", 0x02270000ULL, 2, 33, 111 },  /* T2-1 p01 l.95; dev 355 */
    { "RTI15", 0x022F0000ULL, 2, 20, 86 },  /* T2-1 p01 l.96; dev 360 */
    { "RTI16", 0x02300000ULL, 2, 12, 74 },  /* T2-1 p01 l.97; dev 356 */
    { "RTI17", 0x02310000ULL, 2, 13, 76 },  /* T2-1 p01 l.98; dev 357 */
    { "RTI18", 0x02320000ULL, 2, 22, 89 },  /* T2-1 p01 l.99; dev 358 */
    { "RTI19", 0x02330000ULL, 2, 23, 91 },  /* T2-1 p01 l.100; dev 359 */
    { "RTI28", 0x023C0000ULL, 2, 24, 93 },  /* T2-1 p01 l.101; dev 361 */
    { "RTI29", 0x023D0000ULL, 2, 24, 94 },  /* T2-1 p01 l.102; dev 362 */
    { "RTI30", 0x023E0000ULL, 2, 25, 96 },  /* T2-1 p01 l.103; dev 363 */
    { "RTI31", 0x023F0000ULL, 2, 25, 97 },  /* T2-1 p01 l.104; dev 364 */
    { "RTI32", 0x02540000ULL, 2, 39, 122 },  /* T2-1 p01 l.129; dev 365 */
    { "RTI33", 0x02550000ULL, 2, 39, 123 },  /* T2-1 p01 l.130; dev 366 */
    { "MCU_RTI0", 0x40600000ULL, 0, 1, 19 },  /* T2-2 l.77; dev 367 */
    { "MCU_RTI1", 0x40610000ULL, 0, 1, 20 },  /* T2-2 l.78; dev 368 */
    { "MMCSD0", 0x04F80000ULL, 2, 0, 25 },  /* T2-1 p04 l.35; dev 140 */
    { "MMCSD0", 0x04F80080ULL, 2, 0, 25 },  /* T2-1 p04 l.35 +0x80; dev 140 */
    { "MMCSD0", 0x04F80100ULL, 2, 0, 25 },  /* T2-1 p04 l.35 +0x100; dev 140 */
    { "MMCSD0", 0x04F80200ULL, 2, 0, 25 },  /* T2-1 p04 l.35 +0x200; dev 140 */
    { "MMCSD0", 0x04F88000ULL, 2, 0, 25 },  /* T2-1 p04 l.36; dev 140 */
    { "MMCSD1", 0x04FB0000ULL, 2, 0, 23 },  /* T2-1 p04 l.37; dev 141 */
    { "MMCSD1", 0x04FB0080ULL, 2, 0, 23 },  /* T2-1 p04 l.37 +0x80; dev 141 */
    { "MMCSD1", 0x04FB0100ULL, 2, 0, 23 },  /* T2-1 p04 l.37 +0x100; dev 141 */
    { "MMCSD1", 0x04FB0200ULL, 2, 0, 23 },  /* T2-1 p04 l.37 +0x200; dev 141 */
    { "MMCSD1", 0x04FB8000ULL, 2, 0, 23 },  /* T2-1 p04 l.38; dev 141 */
    /* T2-2 l.158; dev 160 */
    { "MCU_FSS0_HYPERBUS1P0_0", 0x47030000ULL, 0, 0, 12 },
    /* T2-2 l.159; dev 160 */
    { "MCU_FSS0_HYPERBUS1P0_0", 0x47034000ULL, 0, 0, 12 },
    { "MCU_FSS0_OSPI_0", 0x47040000ULL, 0, 0, 10 },  /* T2-2 l.160; dev 161 */
    { "MCU_FSS0_OSPI_0", 0x47044000ULL, 0, 0, 10 },  /* T2-2 l.161; dev 161 */
    { "MCU_FSS0_OSPI_1", 0x47050000ULL, 0, 0, 11 },  /* T2-2 l.162; dev 162 */
    { "MCU_FSS0_OSPI_1", 0x47054000ULL, 0, 0, 11 },  /* T2-2 l.163; dev 162 */
    { "MCU_ADC12FC_16FFC0", 0x40200000ULL, 0, 0, 15 },  /* T2-2 l.53; dev 0 */
    { "MCU_ADC12FC_16FFC1", 0x40210000ULL, 0, 0, 16 },  /* T2-2 l.55; dev 1 */
    { "CPSW1", 0x0C200000ULL, 2, 37, 119 },  /* T2-1 p04 l.76; dev 62 */
    /* T2-1 p04 l.75; dev 64 */
    { "CPSW_9XUSS_J7AM0", 0x0C000000ULL, 2, 4, 63 },
    { "SERDES_10G0", 0x05060000ULL, 2, 5, 64 },  /* T2-1 p04 l.41; dev 404 */
    { "SERDES_10G1", 0x05070000ULL, 2, 6, 65 },  /* T2-1 p04 l.42; dev 405 */
    { "SERDES_10G2", 0x05020000ULL, 2, 10, 69 },  /* T2-1 p04 l.39; dev 406 */
    { "SERDES_10G4", 0x05050000ULL, 2, 9, 68 },  /* T2-1 p04 l.40; dev 407 */
    { "DSS_EDP0", 0x0A000000ULL, 2, 2, 51 },  /* T2-1 p04 l.74; dev 217 */
    /* T2-1 p04 l.74 +0x30A00; dev 217 */
    { "DSS_EDP0", 0x0A030A00ULL, 2, 2, 51 },
    { "CSI_RX_IF0", 0x04500000ULL, 2, 2, 53 },  /* T2-1 p03 l.266; dev 72 */
    { "DPHY_RX0", 0x04580000ULL, 2, 2, 58 },  /* T2-1 p03 l.275; dev 212 */
    { "CSI_RX_IF1", 0x04510000ULL, 2, 2, 54 },  /* T2-1 p03 l.269; dev 73 */
    { "DPHY_RX1", 0x04590000ULL, 2, 2, 59 },  /* T2-1 p03 l.277; dev 213 */
    { "CSI_RX_IF2", 0x04520000ULL, 2, 2, 55 },  /* T2-1 p03 l.272; dev 74 */
    { "DPHY_RX2", 0x045A0000ULL, 2, 2, 60 },  /* T2-1 p03 l.279; dev 214 */
    /*
     * Modules modelled after the table was made (TRM 5.2.2 Table 5-11:
     * LPSC_PER_ATL 4, LPSC_PER_motor 6, LPSC_DSI 50, LPSC_CSITX_0 56,
     * LPSC_TX_DPHY 57, LPSC_CSITX_1 116 with DSS_DSI1, 117 DPHY_TX1)
     */
    { "ATL0", 0x031F0000ULL, 2, 0, 4 },  /* T2-1 p02 l.165; dev 2 */
    { "EPWM0", 0x03000000ULL, 2, 0, 6 },  /* T2-1 p02 l.151; dev 219 */
    { "EPWM1", 0x03010000ULL, 2, 0, 6 },  /* T2-1 p02 l.152; dev 220 */
    { "EPWM2", 0x03020000ULL, 2, 0, 6 },  /* T2-1 p02 l.153; dev 221 */
    { "EPWM3", 0x03030000ULL, 2, 0, 6 },  /* T2-1 p02 l.154; dev 222 */
    { "EPWM4", 0x03040000ULL, 2, 0, 6 },  /* T2-1 p02 l.155; dev 223 */
    { "EPWM5", 0x03050000ULL, 2, 0, 6 },  /* T2-1 p02 l.156; dev 224 */
    { "ECAP0", 0x03100000ULL, 2, 0, 6 },  /* T2-1 p02 l.157; dev 126 */
    { "ECAP1", 0x03110000ULL, 2, 0, 6 },  /* T2-1 p02 l.158; dev 127 */
    { "ECAP2", 0x03120000ULL, 2, 0, 6 },  /* T2-1 p02 l.164; dev 128 */
    { "EQEP0", 0x03200000ULL, 2, 0, 6 },  /* T2-1 p02 l.166; dev 142 */
    { "EQEP1", 0x03210000ULL, 2, 0, 6 },  /* T2-1 p02 l.167; dev 143 */
    { "EQEP2", 0x03220000ULL, 2, 0, 6 },  /* T2-1 p02 l.168; dev 144 */
    { "CSI_TX_IF0", 0x04400000ULL, 2, 2, 56 },  /* T2-1 p03 l.258; dev 75 */
    { "CSI_TX_IF1", 0x04410000ULL, 2, 36, 116 },  /* T2-1 p03 l.261; dev 76 */
    { "DPHY_TX0", 0x04480000ULL, 2, 2, 57 },  /* T2-1 p03 l.264; dev 402 */
    { "DPHY_TX1", 0x04481000ULL, 2, 36, 117 },  /* T2-1 p03 l.265; dev 403 */
    { "DSS_DSI0", 0x04710000ULL, 2, 2, 50 },  /* T2-1 p03 l.283; dev 215 */
    { "DSS_DSI0", 0x04800000ULL, 2, 2, 50 },  /* T2-1 p03 l.285; dev 215 */
    { "DSS_DSI1", 0x04720000ULL, 2, 36, 116 },  /* T2-1 p03 l.284; dev 216 */
    { "DSS_DSI1", 0x04900000ULL, 2, 36, 116 },  /* T2-1 p03 l.286; dev 216 */
    /* LPSC_SAUL (Table 5-11): SA2_UL0's MMRS+MMRA window and its EIP-76 */
    { "SA2_UL0", 0x04E00000ULL, 2, 0, 32 },  /* T2-1 p04 l.27-28; dev 369 */
    { "SA2_UL0", 0x04E10000ULL, 2, 0, 32 },  /* T2-1 p04 l.29; dev 369 */
    /*
     * Debug (TRM 5.2.2 Table 5-11: LPSC_main_debug 13, PD 0, with STM0,
     * DEBUGSS_WRAP0, DEBUGSUSPENDRTR0; TRM 13.3.12: the debug modules are
     * not powered by default). DEBUGSS_WRAP0 and DEBUGSUSPENDRTR0 have no
     * window of their own in the system memory (they answer from the
     * unmodelled map), so only STM0's two windows are gated.
     */
    { "STM0", 0x09000000ULL, 2, 0, 13 },  /* T2-1 p04 l.73; dev 77 */
    { "STM0", 0x4C3D200000ULL, 2, 0, 13 },  /* T2-1 p15 l.26; dev 77 */
    /*
     * Added for TRM 5.5 integration rows (unit integ55-fix; (psc, pd,
     * lpsc) from ti-dmsc-j784s4-psc.c, windows as hw/arm/ti-j784s4.c maps
     * them): DSS0 (LPSC 48, the register stub block "dss"), CODEC0/1
     * (114, 99), USB0 (LPSC_USB_0 20: USBSS_CMN, RAMS_INJ_CFG, the OTG
     * block and the xHC), McASP0-4 (LPSC_per_audio 3: CFG and DATA
     * ports), PCIE0-3 (LPSC 28-31: INTD_CFG, CPTS, USER_CFG, the core)
     */
    { "DSS0", 0x04A00000ULL, 2, 2, 48 },  /* T2-1; dev 218 */
    { "CODEC0", 0x04210000ULL, 2, 35, 114 },  /* T2-1; dev 241 */
    { "CODEC1", 0x04220000ULL, 2, 26, 99 },  /* T2-1; dev 242 */
    { "USB0", 0x04104000ULL, 2, 0, 20 },  /* T2-1 USBSS_CMN; dev 398 */
    { "USB0", 0x02A10000ULL, 2, 0, 20 },  /* T2-1 RAMS_INJ_CFG; dev 398 */
    { "USB0", 0x06000000ULL, 2, 0, 20 },  /* T2-1 OTG; dev 398 */
    { "USB0", 0x06010000ULL, 2, 0, 20 },  /* T2-1 +0x10000 xHC; dev 398 */
    { "MCASP0", 0x02B00000ULL, 2, 0, 3 },  /* T2-1 CFG; dev 265 */
    { "MCASP0", 0x02B08000ULL, 2, 0, 3 },  /* T2-1 DATA; dev 265 */
    { "MCASP1", 0x02B10000ULL, 2, 0, 3 },  /* T2-1 CFG; dev 266 */
    { "MCASP1", 0x02B18000ULL, 2, 0, 3 },  /* T2-1 DATA; dev 266 */
    { "MCASP2", 0x02B20000ULL, 2, 0, 3 },  /* T2-1 CFG; dev 267 */
    { "MCASP2", 0x02B28000ULL, 2, 0, 3 },  /* T2-1 DATA; dev 267 */
    { "MCASP3", 0x02B30000ULL, 2, 0, 3 },  /* T2-1 CFG; dev 268 */
    { "MCASP3", 0x02B38000ULL, 2, 0, 3 },  /* T2-1 DATA; dev 268 */
    { "MCASP4", 0x02B40000ULL, 2, 0, 3 },  /* T2-1 CFG; dev 269 */
    { "MCASP4", 0x02B48000ULL, 2, 0, 3 },  /* T2-1 DATA; dev 269 */
    { "PCIE0", 0x02900000ULL, 2, 0, 28 },  /* T2-1 INTD; dev 332 */
    { "PCIE0", 0x02906000ULL, 2, 0, 28 },  /* T2-1 CPTS; dev 332 */
    { "PCIE0", 0x02907000ULL, 2, 0, 28 },  /* T2-1 USER; dev 332 */
    { "PCIE0", 0x0D000000ULL, 2, 0, 28 },  /* T2-1 core; dev 332 */
    { "PCIE1", 0x02910000ULL, 2, 0, 29 },  /* T2-1 INTD; dev 333 */
    { "PCIE1", 0x02916000ULL, 2, 0, 29 },  /* T2-1 CPTS; dev 333 */
    { "PCIE1", 0x02917000ULL, 2, 0, 29 },  /* T2-1 USER; dev 333 */
    { "PCIE1", 0x0D800000ULL, 2, 0, 29 },  /* T2-1 core; dev 333 */
    { "PCIE2", 0x02920000ULL, 2, 0, 30 },  /* T2-1 INTD; dev 334 */
    { "PCIE2", 0x02926000ULL, 2, 0, 30 },  /* T2-1 CPTS; dev 334 */
    { "PCIE2", 0x02927000ULL, 2, 0, 30 },  /* T2-1 USER; dev 334 */
    { "PCIE2", 0x0E000000ULL, 2, 0, 30 },  /* T2-1 core; dev 334 */
    { "PCIE3", 0x02930000ULL, 2, 0, 31 },  /* T2-1 INTD; dev 335 */
    { "PCIE3", 0x02936000ULL, 2, 0, 31 },  /* T2-1 CPTS; dev 335 */
    { "PCIE3", 0x02937000ULL, 2, 0, 31 },  /* T2-1 USER; dev 335 */
    { "PCIE3", 0x0E800000ULL, 2, 0, 31 },  /* T2-1 core; dev 335 */
    /*
     * Added for TRM 5.5.17.2 / 5.5.18.2 rows s5b-3 and s5b-7
     * ((psc, pd, lpsc)
     * from ti-dmsc-j784s4-psc.c, windows as hw/arm/ti-j784s4.c maps
     * them): GPMC0's register file and data window and ELM0 share
     * LPSC_main_gpmc 8 (TISCI devices 169 and 130); the GPU wrapper is
     * LPSC_gpucom 86 in PD_GPUCOM 20 (device 181, GPU_SS).
     */
    { "GPMC0", 0x05390000ULL, 2, 0, 8 },  /* T2-1 GPMC0_CFG; dev 169 */
    { "GPMC0", 0x20000000ULL, 2, 0, 8 },  /* T2-1 GPMC0_DATA; dev 169 */
    { "ELM0", 0x05380000ULL, 2, 0, 8 },  /* T2-1 ELM0; dev 130 */
    { "GPU0", 0x4E20000000ULL, 2, 20, 86 },  /* T2-1 GPU0; dev 181 */
};
/* END TABLE */

struct J784S4PscGate {
    const J784S4PscGateMap *map;
    TIK3PscState *psc;
    unsigned pd;
    J784S4PscGateMode mode;
    bool logged;
    MemoryRegion ovl;           /* the gate, over the device's window */
    MemoryRegion fwd_root;      /* the path past it: the window alone */
    MemoryRegion fwd_alias;     /* the window, at fwd_off in fwd_root */
    AddressSpace fwd;
    hwaddr fwd_off;
    bool mapped;                /* ovl is over a window */
};

static const char *const j784s4_psc_names[3] = {
    "WKUP_PSC0", "BOLTON_PSC0", "PSC0"
};

static bool j784s4_psc_gate_open(J784S4PscGate *g, hwaddr addr,
                                 bool is_write, MemTxAttrs attrs)
{
    unsigned state = ti_k3_psc_module_state(g->psc, g->map->lpsc);
    bool pd_on = ti_k3_psc_domain_on(g->psc, g->pd);
    TIJ784S4Who w;

    if (state == 3 && pd_on) {
        return true;
    }
    /*
     * Closed: first let the DMSC bring an LPSC that follows an A72 core
     * up to date (a core QEMU's PSCI started, RTIn in its core's LPSC)
     */
    ti_k3_psc_refresh(g->psc);
    state = ti_k3_psc_module_state(g->psc, g->map->lpsc);
    pd_on = ti_k3_psc_domain_on(g->psc, g->pd);
    if (state == 3 && pd_on) {
        return true;
    }
    if (!g->logged) {
        g->logged = true;
        /* the accessor: a CPU's name, cpu index and pc (unwound by TCG) */
        ti_j784s4_who(attrs, is_write, &w);
        trace_j784s4_psc_gate(g->map->module, g->map->base, addr, is_write,
                              g->map->lpsc, state, pd_on,
                              w.name, w.cpu_index, w.pc);
        qemu_log_mask(LOG_GUEST_ERROR,
                      "psc-gate: %s (window 0x%" HWADDR_PRIx ") %s at +0x%"
                      HWADDR_PRIx " while %s LPSC %u is in state %u, PD %u "
                      "%s%s; by %s cpu %d pc %s0x%" PRIx64 "\n",
                      g->map->module, g->map->base,
                      is_write ? "written" : "read", addr,
                      j784s4_psc_names[g->map->psc], g->map->lpsc, state,
                      g->pd, pd_on ? "on" : "off",
                      g->mode == J784S4_PSC_GATE_ON ?
                      " (read 0, write dropped)" : "",
                      w.name[0] ? w.name : "-", w.cpu_index,
                      w.pc_exact ? "" : "~", w.pc);
    }
    return g->mode != J784S4_PSC_GATE_ON;
}

static MemTxResult j784s4_psc_gate_read(void *opaque, hwaddr addr,
                                        uint64_t *data, unsigned size,
                                        MemTxAttrs attrs)
{
    J784S4PscGate *g = opaque;
    uint8_t buf[8];
    MemTxResult r;

    if (!j784s4_psc_gate_open(g, addr, false, attrs)) {
        *data = 0;
        return MEMTX_OK;
    }
    r = address_space_read(&g->fwd, g->fwd_off + addr, attrs, buf, size);
    *data = ldn_le_p(buf, size);
    return r;
}

static MemTxResult j784s4_psc_gate_write(void *opaque, hwaddr addr,
                                         uint64_t data, unsigned size,
                                         MemTxAttrs attrs)
{
    J784S4PscGate *g = opaque;
    uint8_t buf[8];

    if (!j784s4_psc_gate_open(g, addr, true, attrs)) {
        return MEMTX_OK;
    }
    stn_le_p(buf, size, data);
    return address_space_write(&g->fwd, g->fwd_off + addr, attrs, buf, size);
}

/* Every size and alignment passes: the device behind applies its own. */
static const MemoryRegionOps j784s4_psc_gate_ops = {
    .read_with_attrs = j784s4_psc_gate_read,
    .write_with_attrs = j784s4_psc_gate_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8,
               .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8,
              .unaligned = true },
};

/* The device's window: the highest-priority subregion starting at base. */
static MemoryRegion *j784s4_psc_gate_window(MemoryRegion *sysmem,
                                            hwaddr base)
{
    MemoryRegion *sub;

    QTAILQ_FOREACH(sub, &sysmem->subregions, subregions_link) {
        if (sub->addr == base && sub->enabled) {
            return sub;
        }
    }
    return NULL;
}

void ti_j784s4_psc_gate_init(TIJ784S4State *s)
{
    TIK3PscState *pscs[3] = { &s->wkup_psc, &s->main_psc1, &s->main_psc };
    MemoryRegion *sysmem = get_system_memory();
    size_t n = ARRAY_SIZE(j784s4_psc_gate_map);

    if (s->psc_gate == J784S4_PSC_GATE_OFF) {
        return;
    }
    s->psc_gates = g_new0(J784S4PscGate, n);   /* as the SoC: never freed */
    for (size_t i = 0; i < n; i++) {
        J784S4PscGate *g = &s->psc_gates[i];
        const J784S4PscGateMap *m = &j784s4_psc_gate_map[i];
        MemoryRegion *dev = j784s4_psc_gate_window(sysmem, m->base);
        uint64_t size;
        g_autofree char *name = NULL, *fwd = NULL, *alias = NULL;

        g->map = m;
        g->psc = pscs[m->psc];
        g->pd = ti_k3_psc_lpsc_domain(g->psc, m->lpsc);
        g->mode = s->psc_gate;
        if (g->pd != m->pd) {
            warn_report("psc-gate: %s: %s LPSC %u is in PD %u, the table "
                        "says %u", m->module, j784s4_psc_names[m->psc],
                        m->lpsc, g->pd, m->pd);
        }
        if (!dev || memory_region_is_ram(dev) || memory_region_is_romd(dev)) {
            trace_j784s4_psc_gate_map(m->module, m->base, 0, 0);
            continue;
        }
        size = memory_region_size(dev);
        trace_j784s4_psc_gate_map(m->module, m->base, size, 1);
        name = g_strdup_printf("psc-gate.%s@%" HWADDR_PRIx, m->module,
                               m->base);
        fwd = g_strconcat(name, "-fwd", NULL);
        alias = g_strconcat(name, "-dev", NULL);
        /*
         * The window sits at offset size of a root twice its size, not at
         * 0: a root whose only child is a whole alias at 0 is flattened
         * from the alias target (memory_region_get_flatview_root), which
         * renders the device at its own system address (0x2820000 for
         * UART2), so the forward found nothing and read 0.
         */
        g->fwd_off = size;
        memory_region_init(&g->fwd_root, OBJECT(s), fwd, 2 * size);
        memory_region_init_alias(&g->fwd_alias, OBJECT(s), alias, dev, 0,
                                 size);
        memory_region_add_subregion(&g->fwd_root, g->fwd_off, &g->fwd_alias);
        address_space_init(&g->fwd, &g->fwd_root, fwd);
        memory_region_init_io(&g->ovl, OBJECT(s), &j784s4_psc_gate_ops, g,
                              name, size);
        /* the SoC owns it, and the device behind may be the SoC's too */
        g->ovl.disable_reentrancy_guard = true;
        memory_region_add_subregion_overlap(sysmem, m->base, &g->ovl,
                                            dev->priority + 1);
        g->mapped = true;
    }
}

/* A machine reset: each window logs its first access again. */
void ti_j784s4_psc_gate_reset(TIJ784S4State *s)
{
    if (!s->psc_gates) {
        return;
    }
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_psc_gate_map); i++) {
        J784S4PscGate *g = &s->psc_gates[i];

        g->logged = false;
    }
}
