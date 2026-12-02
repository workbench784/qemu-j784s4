<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# gpio-wire: a board wire between GPIO lines

Not a chip: it stands for a copper net on a board. QEMU has no command-line way to connect a GPIO output of one
device to the input of another once the machine has made them; `gpio-wire` does that from `-device` or a
`-readconfig` `[device]` section, so a board's pins can be wired in its config file instead of in C.

## QEMU type

`gpio-wire` (`hw/core/gpio-wire.c`).

## Naming a line

`PATH:N` is the device's unnamed GPIO line N; `PATH:NAME:N` its named GPIO list NAME, line N. PATH is a QOM path,
absolute (`/machine/soc/main-gpio0`) or a partial path if it is unambiguous. Devices made by `-device` live under
`/machine/peripheral/<id>`.

## Properties

| Property | Meaning |
|---|---|
| `from` (`from1` ... `from15` with `wired-and`) | the output line(s) that drive the net |
| `to`, `to1` ... `to7` | the input lines the net drives (fan-out up to 8) |
| `wired-and` | bool, default off: an open-drain net of up to 16 active-low outputs with a pull-up |
| `inputs` | uint32, default 0 = as many as `from*` given: the wire's own input lines |

## What it does

- Plain wire: at realize it takes `from` and drives every `to*` with the same level, unchanged.
- Wired-AND (`wired-and=on`): the net is low while any source drives 0 and high once all release; it reads high
  from realize on, before any source drives it. With `inputs=` set, `from` may be left out and the wire's own
  input lines are driven by something else (a machine, a test).
- Errors at realize: no `from` (or `inputs`), no `to`, a path that names no device or several, a line the device
  does not have, a `to*` that is not an input, an output already wired, an output named twice, more than one
  source without `wired-and`. Every source is checked before any is wired.
- Migration state (vmstate): the input levels.

Limits:
- No inversion and no pull; pulls are the GPIO module's (the wired-AND net's pull-up is the one exception).
- Made once at start-up: not hotpluggable.
- Changes are forwarded; a level the source drove before the wire existed passes on at its next change.
- A device named in `from` or `to*` must be created before the wire (earlier on the command line or in the file).
- A QOM path that itself contains `:` cannot be named.

A wire to `main-gpio0:N` drives pad N's outside level, which every GPIO module sharing that pad reads; see
[the GPIO block](../blocks/gpio/model.md).

## Examples

A CAN transceiver's standby input on a wake-up domain GPIO, as on [Kowalski](../boards/kowalski.md):

```
[device "can0-stb-n"]
  driver = "gpio-wire"
  from = "/machine/soc/wkup-gpio0:69"
  to = "/machine/mcan-mcu0-transceiver:stb-n:0"
```

An expander pin to an LED, as on [Private](../boards/private.md):

```
-device gpio-wire,from=/machine/peripheral/pexp:1,to=/machine/peripheral/led:0
```

Two error outputs on one shared net (pin made up):

```
-device gpio-wire,id=can-err,wired-and=on,from=/machine/mcan-main0-transceiver:err-n:0,from1=/machine/mcan-main1-transceiver:err-n:0,to=/machine/soc/main-gpio0:45
```

## Tests

No qtest of its own; it is exercised by `j784s4-can-trcv-test` (including a wired-AND net and a bare `inputs=`
wire), `ti-k3-cpsw-test`, `j784s4-gpio-fan-test` and the example boards' qtests and functional tests.

See also [all chips](README.md).
