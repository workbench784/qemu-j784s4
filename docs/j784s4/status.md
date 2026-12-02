<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# Status of the J784S4 model

Coverage of TI's J784S4 TRM (SPRUJ52) by the model, per block, and the real-hardware readings still open. The terms used here (captured, documented behaviour, open reading) are explained under "Reading `status.md`" in [the blocks overview](blocks/README.md).

- Registers in scope: 68180 of 76826 (the rest not applicable to the model); captured 67167 (98.5 %).
- Documented behaviours in scope: 9438; covered 7710 (81.7 %).
- TRM sections: 64; fully captured 46, partly 18.
- Open real-hardware readings: 2244 (2012 on block pages).

| Block | TRM sections | Registers in scope | Captured | Captured % | Open readings |
|---|---|---|---|---|---|
| [a72-compute](blocks/a72-compute/status.md) | 6.1, 6.2 | 1442 | 1438 | 99.7 % | 54 |
| [adc](blocks/adc/status.md) | 12.1, 12.1.1 | 40 | 39 | 97.5 % | 0 |
| [audio](blocks/audio/status.md) | 12.5, 12.5.1, 12.5.2 | 12 | 3 | 25.0 % | 0 |
| [c7x](blocks/c7x/status.md) | 6.4 | 371 | 371 | 100.0 % | 81 |
| [camera](blocks/camera/status.md) | 12.7, 12.7.1, 12.7.2, 12.7.3 | 251 | 251 | 100.0 % | 215 |
| [clocks-reset-power](blocks/clocks-reset-power/status.md) | 5.1, 5.2, 5.3, 5.4, 5.4.8, 5.5 | 2329 | 2137 | 91.8 % | 264 |
| [cpsw](blocks/cpsw/status.md) | 12.2, 12.2.1, 12.2.2 | 1078 | 965 | 89.5 % | 89 |
| [ddrss](blocks/ddrss/status.md) | 8.2 | 1584 | 1584 | 100.0 % | 0 |
| [debug](blocks/debug/status.md) | 13.1, 13.2, 13.3, 13.4, 13.5, 13.6, 13.7 | 1508 | 1508 | 100.0 % | 0 |
| [dmpac](blocks/dmpac/status.md) | 6.8 | 1302 | 1302 | 100.0 % | 0 |
| [dmsc-security](blocks/dmsc-security/status.md) | - | 66 | 66 | 100.0 % | 167 |
| [dss](blocks/dss/status.md) | 12.6, 12.6.3, 12.6.4, 12.6.5, 12.8 | 344 | 334 | 97.1 % | 0 |
| [epwm-ecap-eqep](blocks/epwm-ecap-eqep/status.md) | 12.4, 12.4.1, 12.4.2, 12.4.3 | 58 | 58 | 100.0 % | 0 |
| [gpio](blocks/gpio/status.md) | 12.1, 12.1.2 | 53 | 53 | 100.0 % | 26 |
| [gpu-codec](blocks/gpu-codec/status.md) | 6.5, 6.6 | 121 | 111 | 91.7 % | 0 |
| [i2c-i3c](blocks/i2c-i3c/status.md) | 12.1, 12.1.3, 12.1.4 | 66 | 65 | 98.5 % | 51 |
| [interconnect](blocks/interconnect/status.md) | 3.1, 3.2, 3.2.7 | 11389 | 11069 | 97.2 % | 278 |
| [interrupts](blocks/interrupts/status.md) | 9.1, 9.2, 9.2.1, 9.2.2, 9.3, 9.4 | 3240 | 3240 | 100.0 % | 21 |
| [ipc](blocks/ipc/status.md) | 7.1, 7.2 | 4388 | 4388 | 100.0 % | 0 |
| [mcan](blocks/mcan/status.md) | 12.4, 12.4.4 | 75 | 75 | 100.0 % | 36 |
| [mcspi](blocks/mcspi/status.md) | 12.1, 12.1.5 | 34 | 34 | 100.0 % | 35 |
| [mmc](blocks/mmc/status.md) | 12.3, 12.3.6 | 240 | 240 | 100.0 % | 132 |
| [msmc](blocks/msmc/status.md) | 8.1 | 132 | 132 | 100.0 % | 0 |
| [navss-dma](blocks/navss-dma/status.md) | 10.1, 10.2, 10.2.3, 10.2.4, 10.2.5, 10.2.6, 10.2.7, 10.2.8, 10.2.9, 10.2.10, 10.2.11, 10.3, 10.3.1.3.1, 10.3.1.3.2, 10.4 | 30159 | 30073 | 99.7 % | 209 |
| [ospi-fss](blocks/ospi-fss/status.md) | 12.3, 12.3.1, 12.3.2, 12.3.3, 12.3.4, 12.3.5 | 349 | 222 | 63.6 % | 0 |
| [pcie-usb-serdes](blocks/pcie-usb-serdes/status.md) | 12.2, 12.2.3, 12.2.4, 12.2.5 | 414 | 299 | 72.2 % | 39 |
| [periph-misc](blocks/periph-misc/status.md) | - | 0 | 0 | - | 0 |
| [r5f](blocks/r5f/status.md) | 6.3, 6.3.3, 6.3.4 | 102 | 102 | 100.0 % | 57 |
| [rat-pvu](blocks/rat-pvu/status.md) | 2.5, 8.3, 8.4 | 1510 | 1510 | 100.0 % | 0 |
| [safety](blocks/safety/status.md) | 12.10, 12.10.1, 12.10.2, 12.10.3, 12.10.5, 12.10.6, 12.10.6.3 | 1012 | 991 | 97.9 % | 108 |
| [timers](blocks/timers/status.md) | 12.9, 12.9.1, 12.9.2, 12.9.3 | 73 | 73 | 100.0 % | 93 |
| [timesync](blocks/timesync/status.md) | 11.1, 11.2, 11.3, 11.3.2 | 994 | 994 | 100.0 % | 0 |
| [uart](blocks/uart/status.md) | 12.1, 12.1.6 | 59 | 57 | 96.6 % | 57 |
| [ufs](blocks/ufs/status.md) | 12.3, 12.3.7 | 19 | 17 | 89.5 % | 0 |
| [vpac](blocks/vpac/status.md) | 6.7 | 3366 | 3366 | 100.0 % | 0 |

Readings not on a block page (boot and board level): 232.
