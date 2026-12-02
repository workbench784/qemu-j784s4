<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Bringing your own partial J784S4 model onto this one

For you if you already have QEMU code for some of TI's J784S4 family (TDA4VH88, TDA4VP88, AM69, J742S2 parts): a few
devices, a board of your own, perhaps a SoC file. This page shows how to move onto this model without losing what
yours does better: map your blocks by address, choose per block, then move your tests onto ours.

The model as a whole: [../soc/overview.md](../soc/overview.md). Every block's page: [../blocks/README.md](../blocks/README.md).

## 1. Put both trees side by side

Fetch this model as a branch next to your own work, in your QEMU clone:

```sh
git remote add j784s4 https://github.com/workbench784/qemu-j784s4.git
git fetch j784s4
git switch -c merge-onto-j784s4 j784s4/main
```

No network on the machine? Fetch from a release bundle instead ([offline.md](offline.md)).

Keep your old branch untouched; you will read from it, not merge it wholesale. Both trees are upstream QEMU
underneath, so most of your non-J784S4 changes carry over with `git cherry-pick`.

Build ours once before changing anything:

```sh
mkdir build && cd build
../configure --target-list=aarch64-softmmu --enable-slirp --disable-docs
make -j$(nproc)
```

## 2. Map your blocks by address

The address is what ties a block in your model to one in ours: names differ between models, TI's addresses do
not. Make a list with one row per region your model maps.

**From a running QEMU.** Start each model paused with a monitor and print the flat memory tree:

```sh
./qemu-system-aarch64 -M j784s4-evm -S -display none -monitor stdio
(qemu) info mtree -f
```

Do the same with your build and your machine, save both outputs, and compare them by address. In ours, a block
with no device behind it shows as an unimplemented region named after TI's label for it; those regions read as
zero and log each access under `-d unimp`.

**From your source.** If your model does not run yet, grep for where it maps regions:

```sh
git grep -n 'sysbus_mmio_map\|memory_region_add_subregion' -- hw/
```

**Then look each address up here:**

- [../soc/memory-map.md](../soc/memory-map.md): what sits at each base address, and which block page covers it.
- `../blocks/<block>/model.md`: what our model of that block does and does not do.
- `../blocks/<block>/registers.md`: every register of the block in TI's register workbook and whether we model it.
- `../blocks/<block>/status.md`: coverage, and the behaviour still to confirm on real hardware.
- `../blocks/<block>/tests.md`: the qtests that show the block's behaviour.

A worked row of the list could read:

| Address | Yours | Ours | Notes |
|---|---|---|---|
| 0x02800000 | your UART | [uart](../blocks/uart/model.md), 16550-style with TI's extra registers | ours models the TI extras |
| 0x47050000 | your OSPI | [ospi-fss](../blocks/ospi-fss/model.md) | both use upstream `m25p80` flashes |
| 0x... | your device | unimplemented region | only you have it |

## 3. Choose per block

For each row, pick one of four:

| Choice | When | What to do |
|---|---|---|
| **Keep ours** | ours covers what your guest software uses | drop your device; move your tests (step 4) |
| **Fill a gap** | the address is an unimplemented region in ours | add your device at that address (below) |
| **Improve ours** | both exist, yours handles something ours does not | port that behaviour into our device, with a qtest |
| **Swap** | yours differs throughout and you must keep it | replace ours at that address in your branch only |

Weigh them on evidence, not on which code you know:

- **What TI documents.** The block's `status.md` lists the registers modelled and the readings still open. A block
  that answers as TI's J784S4 TRM (SPRUJ52) says is the one to keep.
- **What your software touches.** Run your guest on our model with `-d unimp,guest_errors` and see which addresses
  it reaches that we do not model. Those are your gaps.
- **What tests show.** A behaviour with a qtest stays shown when the tree moves on; one without will drift.

Swapping is the costly choice: every later release can change the code around the device you replaced, and your
branch carries that difference for good ([sync.md](sync.md)). Prefer improving ours.

### Adding a device where ours has none

The SoC is built in `hw/arm/ti-j784s4.c`. Unmodelled addresses are covered by three layers at low priority: the blocks
named by TI's device tree (-1000), TI's bus windows (-2000) and the catch-all memory map (-2500). The catch-all also
serves the stub table, TI's reset values for some unmodelled blocks, so a gap may already read non-zero
([extending.md](extending.md)). A real device mapped at normal priority (0) sits on top of all three, so you add
yours without removing anything:

```c
/* in the SoC's realize, beside the other devices */
sysbus_realize(SYS_BUS_DEVICE(&s->mydev), &error_fatal);
sysbus_mmio_map(SYS_BUS_DEVICE(&s->mydev), 0, 0x0XXXXXXX);
sysbus_connect_irq(SYS_BUS_DEVICE(&s->mydev), 0, <the GIC SPI TI gives>);
```

Interrupt numbers: [../soc/interrupts.md](../soc/interrupts.md). Check with `info mtree -f` that your region now
wins at that address.

### Devices on a board, not on the SoC

Sensors, PMICs, PHYs, flashes and other parts outside the SoC do not belong in the SoC file. Most boards here need
no C code at all: a configuration file read with `-readconfig` sets the machine properties and adds `-device`
lines for the parts on the I2C, SPI, MDIO and CAN buses. If your model has its own machine for your board, try
expressing it that way first: [own-board.md](own-board.md). The parts already available are under
[../chips/README.md](../chips/README.md).

A part we lack goes in as its own QEMU device type (an I2C slave, an SSI peripheral, a PHY), with its own qtest,
then into your board's configuration file.

### Which part

The machines take a `part=` property that selects the TI part number and with it which blocks exist (for example
`-M j784s4-evm,part=tda4vp88`: three C7x cores, three DDR subsystems, one video codec). If your model targets a
smaller part, start from that `part=` value rather than removing blocks by hand. Each machine's choices:
[../boards/README.md](../boards/README.md).

## 4. Move your tests onto ours

A qtest starts QEMU with no guest code and drives the registers from the test program, so it runs in seconds and
needs no images. Every behaviour of the model is shown by one; yours should be too.

1. **Put the file in `tests/qtest/`** named for the block, e.g. `tests/qtest/j784s4-<block>-<what>-test.c`.
2. **Register it** in `tests/qtest/meson.build`: add the name to one of the `qtests_aarch64` lists guarded by `CONFIG_J784S4_EVM`. A test that needs more
   than the default 60 s gets an entry in `ti_qtest_timeouts` at the top of that file.
3. **Start the right machine** in the test, with the same options your guest uses:

   ```c
   QTestState *qts = qtest_init("-M j784s4-evm");
   g_assert_cmphex(qtest_readl(qts, BASE + REG), ==, RESET_VALUE);
   qtest_quit(qts);
   ```

4. **Change the expected values only on evidence.** Where your test and our model disagree, look the register up
   in TI's TRM and the block's `registers.md`. If ours is wrong, fix ours and keep your test. If yours was written
   against your model rather than the hardware, fix the test.
5. **Run it:**

   ```sh
   cd build
   make -j$(nproc) qemu-system-aarch64 tests/qtest/j784s4-<block>-<what>-test
   pyvenv/bin/meson test --num-processes 4 qtest-aarch64/j784s4-<block>-<what>-test
   ```

   One case alone, with its output:

   ```sh
   QTEST_QEMU_BINARY=./qemu-system-aarch64 tests/qtest/j784s4-<block>-<what>-test -p /aarch64/<case>
   ```

6. **Run the whole suite** before you rely on the merge: `pyvenv/bin/meson test --suite qtest-aarch64 --suite unit`.

Tests that boot a guest (Linux, U-Boot) belong in `tests/functional/aarch64/` as Python functional tests; the
existing `test_j784s4_evm*.py` files show the pattern of fetching an image by hash and waiting for console lines.

## 5. Keep it merged

Once your branch builds on ours and your tests pass, stay on our releases rather than drifting:
[sync.md](sync.md). If a fix or device of yours would help everyone using the model, it is welcome upstream of your
branch: one change per block, each with its qtest.

## Checklist

- [ ] Both memory trees saved; a list with one row per region.
- [ ] A choice per row, with the reason (status, software use, tests).
- [ ] Gaps filled at normal priority; `info mtree -f` shows yours on top.
- [ ] Board parts moved into a `-readconfig` file where possible.
- [ ] Your tests in `tests/qtest/`, registered, passing; the whole suite passing.
