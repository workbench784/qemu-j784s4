<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Using a release without network

Each release of the model is also published as files you can carry to a machine with no network: a git bundle, a
source tarball and their checksums. This page shows how to check them, fetch the release from the bundle, and build
QEMU without downloading anything.

## What a release folder holds

For a release `<V>`:

| File | What it is |
|---|---|
| `qemu-j784s4-<V>.bundle` | a git bundle with the whole history of the release line up to `<V>` |
| `qemu-j784s4-<V>.tar.gz` | the source tree of `<V>`, unpacking into `qemu-j784s4-<V>/` |
| `diffstat.txt` | the files changed since the release before |
| `manifest.json` | version, commit, parent release, tree and the checksum of each file |
| `content-check.json` | the result of the check that the release's files hold nothing that must not be published |
| `SHA256SUMS` | SHA-256 sums of all the above, in `sha256sum` format |

Take the whole folder with you.

## 1. Check the files

In the release folder:

```sh
sha256sum -c SHA256SUMS
```

Every line must say `OK`. Do not use a file that fails. If you got `SHA256SUMS` from a separate, trusted channel
than the rest, that check also tells you the files are the ones we published.

## 2a. Get the source from the bundle (git)

The bundle carries one ref, the release tag `v<V>`. Check it, then fetch that tag:

```sh
git bundle verify qemu-j784s4-<V>.bundle
git bundle list-heads qemu-j784s4-<V>.bundle
```

A new clone:

```sh
git init qemu-j784s4 && cd qemu-j784s4
git fetch ../qemu-j784s4-<V>.bundle refs/tags/v<V>:refs/tags/v<V>
git switch -c main v<V>
```

An existing clone, e.g. your own branch on top of an earlier release:

```sh
git fetch /path/to/qemu-j784s4-<V>.bundle refs/tags/v<V>:refs/remotes/j784s4/main
git rebase j784s4/main          # or merge; see sync.md
```

The bundle holds the whole release line, so a later bundle fetches cleanly onto a clone made from an earlier one.

## 2b. Or unpack the tarball

```sh
tar xzf qemu-j784s4-<V>.tar.gz
cd qemu-j784s4-<V>
```

The tarball is a plain tree with no git history. Use it to build; use the bundle if you keep a branch of your own.

## 3. Build with no network

Neither the bundle nor the tarball contains the source of QEMU's optional subprojects (they are fetched at configure
time by default). For an offline build, either have the libraries installed from your distribution, or fetch the
subprojects once on a machine with network and carry them along.

**Libraries from the distribution** (Debian and Ubuntu names; other distributions have the same libraries):

```sh
sudo apt install build-essential ninja-build python3-venv pkg-config \
    libglib2.0-dev libpixman-1-dev libfdt-dev libslirp-dev
```

**Or the subprojects, fetched once with network**, in a copy of the same tree:

```sh
mkdir build && cd build
../configure --target-list=aarch64-softmmu --enable-slirp --disable-docs
pyvenv/bin/meson subprojects download --sourcedir .. dtc slirp keycodemapdb \
    berkeley-softfloat-3 berkeley-testfloat-3
cd .. && tar czf subprojects-<V>.tar.gz subprojects/
```

Unpack `subprojects-<V>.tar.gz` over the tree on the offline machine.

**Then configure with downloads off** and build:

```sh
mkdir build && cd build
../configure --target-list=aarch64-softmmu --enable-slirp --disable-docs --disable-download
make -j$(nproc)
```

`--disable-download` makes configure stop with a message naming any subproject it would have fetched, instead of
reaching for the network. QEMU's own build tools (meson) come with the tree, so nothing else is downloaded.
`--disable-docs` avoids needing Sphinx.

## 4. Test offline

The qtests need no guest images and run offline:

```sh
pyvenv/bin/meson test --num-processes 4 --suite qtest-aarch64 --suite unit
```

The functional tests under `tests/functional/aarch64/` boot TI's SDK images and download them on first use. Run
them once on a machine with network to fill the download cache (`~/.cache/qemu/download` by default), and carry that
folder along; with the cache in place they run offline.

## Next

- Running a board: [../boards/README.md](../boards/README.md).
- Keeping your branch on our releases: [sync.md](sync.md).
