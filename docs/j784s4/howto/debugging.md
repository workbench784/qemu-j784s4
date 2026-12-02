<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# How to debug the model and a guest on it

How to stop the J784S4 machine and look inside it: the gdb stub, the QEMU monitor, a qtest probe of one register,
QEMU's trace events and `-d` log items, and how to read a failing qtest or an abort. For a reader who knows Linux
and embedded work but not QEMU. Building and running: [../README.md](../README.md) and [../start.md](../start.md).

Give a by-hand run a small `-m` (a paused `j784s4-evm -m 1G` holds about 0.9 GB; with `r5f=all` it holds several
GB), and keep every listening socket on `127.0.0.1` or a UNIX socket.

## Start paused, with a gdb stub

- `-S` starts with every CPU stopped; nothing runs until gdb's `continue` or the monitor's `cont`.
- `-gdb tcp:127.0.0.1:<port>` opens the stub (`-s` is `-gdb tcp::1234`, on every interface).
- `-nodefaults -display none -serial null` keeps a by-hand run quiet.

```
qemu-system-aarch64 -M j784s4-evm,r5f=all -m 1G -S -display none -nodefaults -serial null \
    -gdb tcp:127.0.0.1:<port> \
    -qmp unix:/tmp/<dir>/qmp.sock,server=on,wait=off \
    -monitor unix:/tmp/<dir>/hmp.sock,server=on,wait=off
```

`r5f=all` adds the eight R5F cores; leave it out unless you need them.

## One CPU or cluster at a time in gdb

Use `gdb-multiarch` (it knows AArch64 and 32-bit ARM). QEMU's stub shows each CPU as a thread and each CPU
cluster as a process (an inferior):

- inferior 1 is the A72 cluster: threads 1.1-1.8 are A72 cores 0-7;
- with `r5f=all`, inferiors 2-9 are the R5F cores, one cluster each: MCU R5FSS0 cores 0 and 1, then MAIN R5FSS0,
  1, 2, cores 0 and 1 each.

gdb attaches to inferior 1 only; add the others by hand:

```
gdb-multiarch -nx
(gdb) target extended-remote 127.0.0.1:<port>
(gdb) info threads            # the eight A72s; 1.2-1.8 halted until PSCI CPU_ON
(gdb) x/2wx 0x43000014        # JTAGID, as this CPU sees memory
(gdb) add-inferior
(gdb) inferior 2
(gdb) attach 2                # MCU R5FSS0 core 0
(gdb) p/x $pc
(gdb) detach inferiors 1 2
```

Memory reads go through the selected CPU's address space: an R5 has its own view (TCMs at 0, its address
translator, its interrupt controller), so one address can read differently from an A72 and an R5. Load the guest's
symbols with `file <ELF>` (TI's R5 firmware images are ELF) or `add-symbol-file <vmlinux> -o <offset>`. While gdb
has the machine stopped, every CPU is stopped.

## The monitor: HMP and QMP

HMP is the human monitor, one text command per line; QMP is the same in JSON. Over a UNIX socket with `socat`:

```
printf '%s\n' 'info status' | socat -t 3 - UNIX-CONNECT:/tmp/<dir>/hmp.sock
printf '%s\n' '{"execute":"qmp_capabilities"}' '{"execute":"query-status"}' \
    | socat -t 3 - UNIX-CONNECT:/tmp/<dir>/qmp.sock
```

Any HMP command runs over QMP too, with clean text instead of readline's echo:
`{"execute":"human-monitor-command","arguments":{"command-line":"info registers"}}`.

| Command | What it gives |
| --- | --- |
| `info status` | running or paused (`paused (prelaunch)` under `-S`) |
| `info cpus`, `cpu <n>` | each CPU; make CPU n current |
| `info registers` (`-a`: all CPUs) | the current CPU's registers |
| `xp /<n>wx <addr>`, `x /<n>wx <addr>` | physical, virtual memory as the current CPU sees it |
| `info mtree -f` | the flat memory map: which device answers which address |
| `info qtree`, `info qom-tree` | the device tree as QEMU built it; every object's path for `qom-get`/`qom-set` |
| `stop`, `cont`, `system_reset`, `quit` | pause, run, reset button, end |

`info mtree -f` answers "is anything at this address" fastest: grep it for the address. A block with no model shows
as an unimplemented region named after the TRM's memory map ([../soc/memory-map.md](../soc/memory-map.md)).
`qom-set` on a GPIO-driven device (a board chip's property, a pin) changes the board under a running guest.

## A qtest probe of one register

The qtest accelerator runs no CPU: lines on stdin read and write the bus directly.

```
printf 'readl 0x43000014\n' | qemu-system-aarch64 -M j784s4-evm -accel qtest \
    -qtest stdio -display none -nodefaults
```

The reply is `OK 0x000000000bb8002f`, the JTAGID in WKUP_CTRL_MMR0. Other lines: `writel <addr> <val>`, `readq`,
`writeq`, `clock_step <ns>`. A kept test is a C qtest ([extending.md](extending.md)). A write that seems ignored may
be a locked CTRL_MMR partition: write its kick registers first.

## A qtest fails on a value

1. Run that test alone from the build dir: `pyvenv/bin/meson test --print-errorlogs qtest-aarch64/<test>`.
   Without `--print-errorlogs`, grep meson's test log (`testlog.txt` in the build's meson log folder) for `ERROR:\|not ok` (that file also holds the test's
   environment: copy only the lines you need from it).
2. Read the assert line, in GLib's form:

   ```
   ERROR:../tests/qtest/j784s4-gpio-test.c:163:test_registers: assertion failed (qtest_readl(qts, b + 0x00) == 0x44832906): (0x44832905 == 0x44832906)
   ```

   File and line, the function, the expression, then the values: left is what QEMU returned, right what the test
   expects.
3. Rerun one case: `QTEST_QEMU_BINARY=./qemu-system-aarch64 tests/qtest/<test> -p /aarch64/<case>`
   (`-l` lists the case paths).
4. Name the register from the test's base and offset; its row is in the block's `registers.md`
   ([../blocks/README.md](../blocks/README.md)).
5. Find the source line that sets the value: grep the block's source for the name, offset macro or reset value
   (`grep -n PID hw/gpio/ti-k3-gpio.c` finds the define and its `case`). A register with no model is served by the
   stub table ([extending.md](extending.md), section 2).
6. Judge who is right: TI's J784S4 TRM (SPRUJ52) decides. Fix the model or the model's own test, whichever is wrong.
   A test in `tests/qtest/indep/` is never weakened to make a model pass. Where TI is silent, mark the reading
   as an open hardware reading in the source.

## When QEMU aborts

- An abort shows as `assertion failed` or a signal on QEMU's stderr; in a qtest:

  ```
  ERROR:../target/arm/cpu.c:154:arm_cpu_has_work: assertion failed: (halt_reason == HALT_PSCI)
  ../tests/qtest/libqtest.c:215: kill_qemu() detected QEMU death from signal 6 (Aborted)
  ```

  The first line is the failed check's file and line; the second is the harness seeing QEMU die.
- For a backtrace, run the same command under the host's gdb (`gdb --args qemu-system-aarch64 ...`) and `bt`.
- A kill by the out-of-memory killer is not the model: rerun alone first.
- An abort seen once under a loaded suite: run the one test alone, then several times in a row. Passing every time
  points at a race; note it and watch for it rather than guessing a fix.

## Trace events

Named probe points in the C code, declared in the `trace-events` file of each `hw/` directory, off until turned on.

- `-trace 'PATTERN'` turns on every matching event (quote the `*`); repeat for more. `-trace events=FILE` reads
  patterns from a file; `-trace help` lists every event.
- With the `log` trace backend (the default), events go with the `-d` items to stderr or to `-D FILE`. A line is
  the event's name and its text, e.g. `serial_write [0x00] <- 0x5b`. `-msg timestamp=on` adds a time stamp.

The J784S4 devices' events, by prefix:

| Prefix | Block |
|---|---|
| `j784s4_evm_`, `k3_bootrom_` | the board, boot mode, boot images; the ROM boot |
| `j784s4_psc_gate_`, `ti_k3_psc_` | accesses to powered-down blocks; PSC |
| `ti_j784s4_lpm_`, `ti_j784s4_pad_`, `ti_k3_pad_` | low power modes; pad config and wake |
| `dmsc_`, `ti_sec_proxy_` | the system firmware's TISCI messages; the secure proxy that carries them |
| `ti_mailbox_`, `ti_k3_hwspinlock_`, `rat_` | mailboxes, spinlocks, the R5F address translator |
| `ti_k3_udmap_`, `ti_k3_ringacc_`, `ti_k3_pdma_`, `ti_k3_psil_` | DMA |
| `ti_k3_inta_`, `ti_k3_intr_`, `ti_k3_clec_` | interrupt aggregator, router, C7x event controller |
| `serial_`, `ti_uart_dma_` | UARTs |
| `ti_k3_i2c_`, `ti_mcspi_`, `ti_k3_gpio_` | I2C, McSPI, GPIO |
| `ti_k3_dmtimer_`, `ti_k3_rti_`, `ti_k3_adc_` | timers, watchdogs, ADC |
| `ti_k3_cpsw_`, `ti_dp83867_` | CPSW, the DP83867 PHY |
| `ti_j7_ddrss_`, `ti_j7_serdes10g_`, `ti_j784s4_c7x_`, `ti_k3_sdhci_`, `ti_k3_trng_` | DDR, SERDES, C7x, SDHCI PHY, TRNG |

Find a block's events with `grep -n '^ti_k3_udmap' hw/dma/trace-events`. Fine-grained events (each UART byte, each
ring push) write millions of lines in a Linux boot: trace the narrowest pattern that answers your question.

**A block with no events of its own:** QEMU's core events `memory_region_ops_read` and `_write` fire for every MMIO
access, with the region's name and the offset in it. Find the region's name with `info mtree -f`, then
`-trace 'memory_region_ops_*' -D /tmp/mr.log` and `grep "name '<region>'" /tmp/mr.log`. Start them late (`-S`,
then the monitor's `trace-event memory_region_ops_* on`) or use a qtest, which makes only the accesses you write.

## The -d log items

- `-d unimp,guest_errors`: keep these on, they are cheap and they are where the model says what it does not do.
- `unimp`: every access no model answers. The line names the region, the TRM region and offset, read or write,
  size, value, and who made it (a CPU's name, PC, exception level and security; a DMA master's module and route).
  A read served by the stub table adds ` TI <REGISTER> -> 0x<value>`:

  ```
  mcasp0: unimplemented device read  (size 4, offset 0x0074) unmodelled block at 0x2b00074 (TRM MCASP0_CFG+0x74) TI MCASP_AHCLKRCTL -> 0x00008000 [log] by a72-0 ...
  ```

  Models log registers they store but do not act on too, path first:
  `/machine/soc/main-ctrlmmr: read @0x4154 (EPWM5_CTRL): register stored with its reset and access, its function not modelled (logged once)`.
- `guest_errors`: the guest broke a rule the model knows (a read-only write, a bad TISCI message, a locked
  partition). The first such line is often the cause of a guest's later failure.
- `-d int` (every interrupt and exception) is moderate; `-d in_asm` and `-d exec` slow QEMU a great deal: only for
  one fault, with `-dfilter` on an address range.

Count a log's lines by their first word: `awk '{print $1}' FILE | sort | uniq -c | sort -rn | head`. Grep a QEMU
log, never read it whole.

## Traces and logs in a qtest

A qtest starts QEMU itself; two environment variables reach it:

- `QTEST_QEMU_ARGS` is added to every QEMU the test starts (through `sh -c`, so quote patterns):
  `QTEST_QEMU_ARGS="-trace 'ti_k3_gpio_*' -d unimp,guest_errors -D /tmp/<dir>/q.log"`. A test that passes its own
  `-D` loses its log to yours.
- `QTEST_LOG=1` prints each qtest command and reply with a time stamp (`[R +0.001234] readl 0x600000`,
  `[S +0.001240] OK 0x0000000044832905`) and the QMP messages; `QTEST_LOG=qtest` or `qmp` for one kind.

```
env QTEST_LOG=1 QTEST_QEMU_BINARY=./qemu-system-aarch64 \
    tests/qtest/j784s4-gpio-test -p /aarch64/<case> 2> /tmp/<dir>/qtest.err
```

## Worked example: the first UART byte of a Linux boot

Boot TI's SDK kernel on `j784s4-evm` with `-trace serial_write -d unimp,guest_errors -D qemu.log` and
`earlycon=ns16550a,mmio32,0x02880000`. The first lines of `qemu.log`:

```
serial_write [0x01] <- 0x00
serial_write [0x00] <- 0x5b
serial_write [0x00] <- 0x20
```

earlycon drives MAIN_UART8 at 0x02880000 (ttyS2 on the EVM). Register 1 (IER) gets 0: interrupts off. Register 0
(THR) gets `[`, the first character of `[    0.000000] Booting Linux`. The bracketed number is the 16550 register
index, not the byte offset: with `mmio32` the registers are 4 bytes apart. Nearly every line of a 45 s boot's log
is such a byte, so trace narrower for longer runs.

## Ways that found real faults

- **Measure before reading code.** The first `-d guest_errors` line named a refused write to a locked CTRL_MMR
  partition; TI's firmware source then showed which power state it expects before unlocking it.
- **Follow the levels.** A mailbox "send failed" in TI's firmware: `ti_mailbox_*` traces showed the FIFO full and
  its interrupt held high as TI says, and the guest not reading it: a load order in the guest, not the model.
- **Bisect.** A guest that printed nothing: a PC sample and a UART register read pointed at the console UART; a
  bisect with short boots, judged by the first banner, named the change.

The pattern: make it happen again in the smallest run, measure (traces, `-d guest_errors`, registers), then read
TI's driver for what it expects of the hardware. Open hardware readings the model rests on are listed per block in
its `status.md`.
