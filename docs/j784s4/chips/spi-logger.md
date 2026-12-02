<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# spi-logger: an SPI target stub that logs every transfer

Not a model of any chip. It stands in for an SPI peripheral that has no register model (for example a part
without a public register map), so the guest's driver finds something on the bus, and every transfer can be
watched. Board SPI devices are attached by `-device` or `-readconfig`, not in machine code.

## QEMU type

`spi-logger` (`hw/ssi/spi-logger.c`), an SSI peripheral; one device per chip select.

```
-device spi-logger,bus=<ssi bus>,cs=<N>[,chardev=<id>][,pattern=HEX | addr-bytes=1..4,...]
```

## Logging

- Trace events `spi_logger_cs`, `spi_logger_byte`, `spi_logger_addr` and `spi_logger_transaction`
  (`-trace 'spi_logger_*'`).
- An optional chardev gets one line per transaction, chip select to deselect:
  `cs=N len=L tx=<hex> rx=<hex>`, cut after 4096 bytes. Use a separate chardev per device.
- Read-only QOM properties `transactions`, `last-tx` and `last-rx`, for tests.

## Read data

| Property | Default | Meaning |
|---|---|---|
| `pattern` | `ff` | pattern mode: byte i of a transaction is answered with byte i mod n of the pattern (hex) |
| `addr-bytes` | 0 | 1-4 selects memory mode: the first N bytes are a big-endian address |
| `read-mask` | 0 | if set and the address matches it, the transaction is a read and the mask bits are dropped |
| `addr-shift` | 0 | the address is shifted right by this many bits |
| `size` | 256 | memory size; the address is taken modulo it |
| `dummy-bytes` | 0 | bytes between the address and the data |
| `fill` | 0 | initial memory contents |
| `table` | | `ADDR=HEX[,ADDR=HEX...]`: initial bytes on top of `fill` |

In memory mode each data byte is answered from memory and, unless the transaction is a read, replaced by the
byte written. This is enough for a simple register-file device that reads back what was written.

## On the boards

[Rico](../boards/rico.md) has one on main_spi0, chip select 0, answering "RICO" in ASCII; Linux binds `spidev`
to it:

```
[device "spi-target"]
  driver = "spi-logger"
  bus = "main_spi0"
  cs = "0"
  pattern = "5249434f"
```

With a log of each transfer on a file:

```
-chardev file,id=spilog,path=spi.log
-device spi-logger,bus=main_spi0,cs=1,chardev=spilog,addr-bytes=1,read-mask=0x80
```

## Tests

- qtests `j784s4-mcspi-behav-test` and `j784s4-mcspi-dma-test`: transfers through the SoC's SPI controller,
  with and without DMA, checked against the stub's answers and its logged transfers.
- qtest `j742s2-rico-test` and the functional test of Rico (`spidev` reading the pattern).

See also [the SPI block](../blocks/mcspi/model.md) and [all chips](README.md).
