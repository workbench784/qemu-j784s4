<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# How to extend the model: a register, a device, and its qtest

This page takes one register from TI's description to a model register with TI's reset value, its read and write
behaviour and a qtest that shows them. A new device in the SoC and a new board chip follow the same steps. The rule
throughout: every behaviour you add is shown by a qtest.

The worked example is a register the model already has: **VTM_CFG1_VD_OPPVID_j** of WKUP_VTM0, the voltage and
temperature monitor (base 0x42040000, offset 0x104, one copy per voltage domain 0x20 apart, four 8-bit R/W fields,
reset from eFuse). Read the real source file in your tree for the names; the code below is a sketch.

## 1. Find the register and what TI says it does

- **Which block, which status.** [../blocks/README.md](../blocks/README.md) lists the blocks; each block's
  `registers.md` gives every register with its offset, reset value and how far the model covers it, and its
  `status.md` what is left. Start there, not from scratch.
- **Already done?** Grep the model and the qtests for the name and the offset before you start:
  `git grep -n -i -e VD_OPPVID -e 0x104 -- hw include/hw tests/qtest`. If a qtest already shows TI's behaviour,
  there is nothing to add.
- **TI's facts.** The register's fields, access types and reset in TI's J784S4 TRM (SPRUJ52) and its register
  workbook; what it does in the TRM section of its module. A register whose description only repeats its field
  names, an analog trim or a bus priority has no behaviour QEMU can show: it is served as storage with its reset
  value.

## 2. Which kind of model serves it

Find the block's base address in the SoC source (lower case, all digits, e.g. `0x42040000`):

```
git grep -n -i '0x42040000' hw/arm/ti-j784s4*.c
```

| Kind | Where the register lives | Example |
|---|---|---|
| A model of its own | a device `hw/<class>/ti-k3-*.c` with a `MemoryRegionOps` read/write and a reset handler | WKUP_VTM0, `hw/misc/ti-k3-vtm.c` |
| A model with generated tables | as above, with reset values or masks from a generated `.c.inc` | CTRL_MMR, DDRSS, SERDES |
| The stub table | `hw/arm/ti-j784s4-unmodelled.c` serves the block from rows of `hw/arm/ti-j784s4-stub-regs.c.inc`: TI's reset values, writes stored, no behaviour | McASP, DSS, ePWM |
| Nothing | a region of the TRM memory map: reads 0, writes ignored, each access logged under `-d unimp` | blocks not yet modelled |

Never edit a generated `.c.inc` by hand: its header names the script that writes it; change the script,
regenerate, and commit both. Most of these scripts read TI's public register workbook
(`J784S4_Registers_Public_20250808`) split into one Markdown file per register; the split is not in the tree. Each
`.c.inc` header names its script, the workbook and its sheets; each script's header gives the input format and the
command, e.g. `scripts/ti-j784s4-stub-regs.py <split-dir> <sheet-dir>... > hw/arm/ti-j784s4-stub-regs.c.inc`. When a block leaves the stub table for a model of its own, add its register prefix to
`MODELLED` in `scripts/ti-j784s4-stub-regs.py` and drop its `RAZ`, `STRIDE` and `SKIP` entries (the script stops on
an entry that matches nothing), then regenerate: `git diff --stat` should show only your block's rows gone.

**Which region answers.** Real devices are mapped at priority 0. Below them sit the unimplemented blocks named by
TI's device tree (-1000), TI's bus windows (-2000) and the catch-all memory map with the stub rows (-2500). A new
device at 0 therefore covers the stub rows at its address on its own. Plain subregions must not overlap each other;
use `memory_region_add_subregion_overlap()` only where a device must sit over another real one.
[../soc/memory-map.md](../soc/memory-map.md) and [../soc/model-structure.md](../soc/model-structure.md) say more.

## 3. Reset, read, write: in the model

One register touches four places in a model's source file:

```c
/* 1. state: one field per register (an array for the _j copies) */
uint32_t vd_oppvid[3];

/* 2. reset: TI's reset value (here from a property, as the eFuse gives it) */
static void vtm_reset_hold(Object *obj, ResetType type)
{
    for (int v = 0; v < 3; v++) {
        s->vd_oppvid[v] = s->prop_oppvid[v];
    }
}

/* 3. read: the offset's case returns the state */
case 0x104 ... 0x104 + 2 * 0x20:
    if (((addr - 0x104) % 0x20) == 0) {
        return s->vd_oppvid[(addr - 0x104) / 0x20];
    }
    break;

/* 4. write: keep only the bits TI marks writable; act on those that do something */
    s->vd_oppvid[v] = val;
```

Then, in the same file:

- **Migration state.** Add the field to the device's `VMStateDescription`; bump its version or add a subsection.
- **Access sizes.** `.valid` and `.impl` as TI allows. Many K3 blocks are 32-bit, but a guest may still read 8, 16
  or 64 bits: accept them (e.g. `.valid` 1 to 8 over `.impl` 4) and answer with the register's bytes.
- **What is not modelled.** A register stored but not acted on logs a write with `qemu_log_mask(LOG_UNIMP, ...)`;
  a guest breaking TI's rules gets `LOG_GUEST_ERROR`.
- **Readings TI leaves open.** Where TI does not say outright, put a one-line comment in the source marking it as
  an open hardware reading: what is assumed, the TI section (or that TI is silent), and how to check it on a board.
  The form: a comment starting `HW-VERIFY`, the area in brackets, then `: <what the model assumes>; TI: <the section,
  or that TI is silent>; check: <what to read on a board>`, as the marks already in the file. These are the open readings each block's `status.md` lists.
- **Behaviour in time** (a delay, a count, a timeout): a `QEMUTimer` on the virtual clock.
  `timer_new_ns(QEMU_CLOCK_VIRTUAL, cb, s)` in init, `timer_mod(t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + ns)` to
  arm, `timer_del(t)` in reset, `VMSTATE_TIMER_PTR` in the migration state. The GPIO debounce in
  `hw/gpio/ti-k3-gpio.c` is one to copy. Where TI gives a clock only as a maximum, use it and mark it as an open reading.
- **The header comment.** Say what the file models and what not.

## 4. A new device in the SoC

Copy a small existing one (the spinlock, `git grep -n -i hwspinlock -- hw include`). A device `ti-k3-<name>` touches:

| File | What |
|---|---|
| `hw/misc/ti-k3-<name>.c`, `include/hw/misc/ti-k3-<name>.h` | the device, its state struct and type name |
| `hw/misc/Kconfig` | `config TI_K3_<NAME>` with `bool` |
| `hw/arm/Kconfig` | `select TI_K3_<NAME>` under `config TI_J784S4` |
| `hw/misc/meson.build` | `system_ss.add(when: 'CONFIG_TI_K3_<NAME>', if_true: files('ti-k3-<name>.c'))` |
| `hw/misc/trace-events` | its trace points, if any ([debugging.md](debugging.md)) |
| `include/hw/arm/ti-j784s4.h` | the include and a member in `TIJ784S4State` |
| `hw/arm/ti-j784s4.c` | `object_initialize_child()` in init; `sysbus_realize()` and `memory_region_add_subregion()` at its base in a realize helper |
| `tests/qtest/j784s4-<name>-test.c`, `tests/qtest/meson.build` | its qtest |

A **board chip** (on I2C, SPI or GPIO) is a device of its own outside the SoC, made with `-device` from a board
config, never wired in by a machine's C code for one board. Give it properties for what differs between boards
(variant, start-up value), named GPIOs for its pins, and a chip page ([../chips/README.md](../chips/README.md)).
Then add it to a board config as [own-board.md](own-board.md) shows.

## 5. The qtest

A qtest starts the machine with no guest and reads and writes the bus from the test program. Each behaviour gets a
case: at least the reset values and a write with readback.

```c
#include "qemu/osdep.h"
#include "libqtest.h"

#define VD_OPPVID(v) (0x42040000 + 0x104 + (v) * 0x20)

static void test_oppvid(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, VD_OPPVID(0)), ==, 0x0);         /* reset value */
    qtest_writel(qts, VD_OPPVID(0), 0x11223344);
    g_assert_cmphex(qtest_readl(qts, VD_OPPVID(0)), ==, 0x11223344);  /* R/W fields kept */
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vtm/oppvid", test_oppvid);
    return g_test_run();
}
```

- **Where.** Extend the block's `tests/qtest/j784s4-<block>-test.c` if it has one, else add a file and list it in
  `tests/qtest/meson.build`, in one of the `qtests_aarch64` lists guarded by `CONFIG_J784S4_EVM`.
- **Read-only fields:** write all ones, read the reset value back. **W1C bits:** set them as the hardware would,
  write 1, read 0. **A reset value from a property:** a case with the property set (`-global` or `-machine ...,<prop>=`).
- **Time.** The virtual clock stands still under qtest until the test moves it: `qtest_clock_step(qts, ns)` runs
  every timer that falls due, so a case can read just before and just after a deadline (see
  `/j784s4-gpio/debounce` in `tests/qtest/j784s4-gpio-test.c`).
- **Locks.** Many CTRL_MMR partitions are locked at reset: write the kick registers first, or a write seems ignored.
- **The independent tests** in `tests/qtest/indep/` are written from TI's documents alone, apart from the model.
  Run them (`git grep -n -i <block> -- tests/qtest/indep/` finds those that touch your block); never change one to
  make a model pass. If you think one is wrong, say why with TI's section.

## 6. Build and run

```
mkdir build && cd build
../configure --target-list=aarch64-softmmu
make -j$(nproc) qemu-system-aarch64 tests/qtest/j784s4-vtm-test
pyvenv/bin/meson test qtest-aarch64/j784s4-vtm-test
```

Before you send the change, run both suites: `pyvenv/bin/meson test --suite qtest-aarch64 --suite unit`
(or `make check-qtest check-unit`). A failure is read as [debugging.md](debugging.md) shows.

## 7. Send it

One change per commit, its subject in the tree's form, `<file path>: <summary>`. Say in the message which registers
now follow TI fully, which in part (and what is missing), and which qtest shows it.
