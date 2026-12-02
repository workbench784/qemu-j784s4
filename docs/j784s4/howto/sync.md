<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Keeping your branch on our releases

You have your own branch on top of this model: a board, a device, a fix. This page shows how to move it onto each
new release with little work, which parts of the model are meant to stay stable for you to build on, and how a
change that could break you is announced.

## How releases come

- A release is a commit on the `main` branch of our repository, with a version `<V>`. Each one is a single commit
  on top of the previous release, so `main` has one commit per release and its history never changes.
- What changed is in [../CHANGELOG.md](../CHANGELOG.md), one entry per release.
- Each release is also published as files for offline use (a git bundle, a source tarball and checksums):
  [offline.md](offline.md).

## Following a release

Fetch it and rebase your branch onto it:

```sh
git remote add j784s4 https://github.com/workbench784/qemu-j784s4.git     # once
git fetch j784s4
git switch my-board
git rebase j784s4/main
```

If you share your branch with others, merge instead of rebasing, so their clones stay valid:

```sh
git merge j784s4/main
```

Then build and run the tests, ours and yours:

```sh
cd build
make -j$(nproc)
pyvenv/bin/meson test --num-processes 4 --suite qtest-aarch64 --suite unit
```

Read the release's CHANGELOG entry before you resolve any conflict: a **Breaking** line (below) says what moved and
what to do.

## What stays stable

Build on these and a release seldom costs you more than a rebase:

| Extension point | Where | Promise |
|---|---|---|
| **Machine names** | `j784s4-evm`, `j742s2-evm`, `am69-sk`, `aquila-am69-dev`, `aquila-am69-clover` | kept |
| **`part=` values** | the machine property choosing TI's part number | a value, once listed, keeps its meaning |
| **Board configuration files** | your file for `-readconfig`: machine properties, `-device` lines, pin links | keys and their meaning kept |
| **Device type names and properties** | the parts in [../chips/README.md](../chips/README.md), e.g. `-device tmp1075,bus=...,address=0x4f` | names, properties and defaults kept |
| **Guest-visible behaviour** | what a qtest shows for a register or block | changes only to match TI's documents better |
| **Example boards** | `docs/config/j7/*.cfg` and `.dts` in the QEMU tree | kept as working examples, see [../boards/README.md](../boards/README.md) |

So the cheapest branch is one that is mostly configuration: a board described in a file
([own-board.md](own-board.md)) touches no model code at all.

What is **not** stable, so expect conflicts if you change it:

- The C code of the SoC (`hw/arm/ti-j784s4*.c`) and of the machines (`hw/arm/j784s4-*.c`): their internal
  structures, function names and the order things are created in.
- The layout of headers under `include/hw/` for J784S4 devices.
- Generated tables included as `.c.inc` files: they are rebuilt from TI's documents.
- Default values that do not match the hardware yet: when we correct one, a guest that relied on the old value sees
  the new one. These fixes are listed in the CHANGELOG but are not breaking changes.

If you need a hook that is not in the table, ask for it: a new property or a configuration key is cheaper for both
of us than a patch in your branch that conflicts every release.

## How a breaking change is announced

A change is **breaking** if a branch or configuration that used a stable extension point above no longer builds,
no longer starts, or behaves differently for a reason other than matching TI's documents.

- It is listed in the release's CHANGELOG entry under its own **Breaking** heading, before everything else, each
  line saying what changed and what to do instead.
- Where it can, the old form keeps working for at least one release with a warning on startup naming the new form.
  Watch QEMU's standard error after each upgrade.
- A removed or renamed property, device type, machine or `part=` value is always breaking.

Example of a CHANGELOG entry with one:

```markdown
## [<V>]
### Breaking
- `-device <type>`: the property `<old>` is now `<new>` (values unchanged). `<old>` still works in this release
  and prints a warning.
### Added
- ...
```

## When a rebase conflicts

1. **Read the release's CHANGELOG entry** first: the conflict usually has a line there.
2. **Keep our side for anything TI documents.** If your change was a fix to a register's behaviour, check whether
   the release now does the same: the block's `status.md` and `tests.md` under [../blocks/](../blocks/README.md)
   say what is covered.
3. **Move what you can into configuration.** A conflict in a machine's C code is often a sign that the change
   belongs in a `-readconfig` file.
4. **Run your own qtests.** They are the check that your board still does what it did before the release.

## Staying informed

- Watch the repository's `main` branch; every release is one commit there.
- [../status.md](../status.md) shows the model's coverage as of the release.
- Behaviour you rely on that no qtest shows can change without notice; add a qtest for it in your branch, or offer
  it to us, and it is covered from then on.
