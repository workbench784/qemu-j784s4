<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# gpio-fan: fan with a switched supply and a tachometer

A generic 3- or 4-wire brushless DC fan: a GPIO switches its supply, and its open-collector tachometer output,
pulled up on the board, gives two pulses per revolution as the common fan specifications describe (for example
Intel's 4-wire PWM fan specification, revision 1.3). No particular part is modelled; QEMU had no fan device of
its own.

## QEMU type

`gpio-fan` (`hw/misc/gpio-fan.c`), a plain device made with `-device`, wired to the board with
[gpio-wire](gpio-wire.md).

## Properties

| Property | Type | Default | Meaning |
|---|---|---|---|
| `rpm` | uint32, 0-1000000 | 0 | speed while powered; can be changed at any time (`qom-set`) |
| `pulses-per-rev` | uint32, 1-16 | 2 | tachometer pulses per revolution; set before the device is realized |
| `powered`, `tach` | bool, read-only | | the current levels, for tests |

## What is modelled

- Supply: input line `power`, 1 = on (active high). Any 1 is full speed.
- Tachometer: output line `tach`. While powered with `rpm` above 0 it toggles every
  30e9 / (rpm x pulses-per-rev) ns of virtual time, a 50 % square wave; edge times are counted from the start of
  the run, so there is no drift. Each run starts high, first edge falling. Stopped or unpowered, the line is high
  (open collector off, board pull-up).
- Spin-up and run-down are immediate.
- Reset restarts the run; the `power` level (the wire's) and `rpm` (a board setting) are kept.
- Migration state (vmstate), trace events `gpio_fan_power` and `gpio_fan_rpm`.

Not modelled: a PWM speed input, stall or locked rotor, spin-up time, speed ripple, tachometer jitter,
undervoltage.

## GPIO lines

| Line | Direction | Meaning |
|---|---|---|
| `power` 0 | in | supply, 1 = on |
| `tach` 0 | out | tachometer |

## On the boards

[Rico](../boards/rico.md) has one at 3600 rpm (a 120 Hz square wave on the tachometer), its supply on a
[TCA6424](tca6424.md) pin, its tachometer on main_gpio0 30:

```
[device "fan"]
  driver = "gpio-fan"
  rpm = "3600"

[device "fan-power"]
  driver = "gpio-wire"
  from = "/machine/peripheral/ioexp:8"
  to = "/machine/peripheral/fan:power:0"

[device "fan-tach"]
  driver = "gpio-wire"
  from = "/machine/peripheral/fan:tach:0"
  to = "/machine/soc/main-gpio0:30"
```

Change the speed while running from the monitor: `qom-set /machine/peripheral/fan rpm 1500`.

## Tests

- qtest `j784s4-gpio-fan-test`: power off, pulse count at a speed, pulses per revolution, a speed change, reset.
- qtest `j742s2-rico-test` and the functional test of Rico (Linux's `gpio-fan` driver on the board).

See also [the GPIO block](../blocks/gpio/model.md) and [all chips](README.md).
