<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: a72-compute

5 test files, 52 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## a72-indep-test

Source: `tests/qtest/indep/a72-indep-test.c`

Covers: Independent qtests of the A72 cluster side as software sees it.

Cases (38):

- `/a72-indep/gtc/reset-values`
- `/a72-indep/gtc/ids-ro`
- `/a72-indep/gtc/pushevt-rw`
- `/a72-indep/gtc/disabled-at-por`
- `/a72-indep/gtc/cntcr-fields`
- `/a72-indep/gtc/enable-counts`
- `/a72-indep/gtc/disable-holds`
- `/a72-indep/gtc/load-when-disabled`
- `/a72-indep/gtc/carry-64bit`
- `/a72-indep/gtc/cntsr-ro`
- `/a72-indep/gtc/cntfid0-rw`
- `/a72-indep/gtc/rate-independent-of-fid0`
- `/a72-indep/gtc/cntfid1-ro`
- `/a72-indep/gtc/cntcvs-ro`
- `/a72-indep/gtc/cnttidr-ro`
- `/a72-indep/gtc/clksel-reset`
- `/a72-indep/gtc/clksel`
- `/a72-indep/gtc/rate-sysclk0`
- `/a72-indep/gtc/system-reset`
- `/a72-indep/msmc/reset-values`
- `/a72-indep/msmc/rw-masks`
- `/a72-indep/msmc/unimplemented`
- `/a72-indep/msmc/cache-resize`
- `/a72-indep/msmc/resize-busy`
- `/a72-indep/msmc/sram`
- `/a72-indep/msmc/cache-carveout`
- `/a72-indep/msmc/wbinv`
- `/a72-indep/msmc/wbinv-busy`
- `/a72-indep/msmc/irq-regs`
- `/a72-indep/msmc/null-slave`
- `/a72-indep/msmc/system-reset`
- `/a72-indep/nb/pids`
- `/a72-indep/nb/threadmap`
- `/a72-indep/nb/virtid`
- `/a72-indep/nb/system-reset`
- `/a72-indep/ccb/reset-values`
- `/a72-indep/ccb/rw-masks`
- `/a72-indep/ccb/pm-status-running`

## j784s4-a72ss-doc-behav-test

Source: `tests/qtest/j784s4-a72ss-doc-behav-test.c`

Cases (7):

- `/j784s4-a72ss-doc-behav/two-quad-clusters`
- `/j784s4-a72ss-doc-behav/exec-states`
- `/j784s4-a72ss-doc-behav/neon-crypto`
- `/j784s4-a72ss-doc-behav/caches`
- `/j784s4-a72ss-doc-behav/gicv3-cpuif`
- `/j784s4-a72ss-doc-behav/pmuv3`
- `/j784s4-a72ss-doc-behav/midr-r1p0`

## j784s4-cc-cfg-test

Source: `tests/qtest/j784s4-cc-cfg-test.c`

Covers: The J784S4 compute cluster's control registers that have no function the machine can show.

Cases (2):

- `/j784s4/cc-cfg/cc`
- `/j784s4/cc-cfg/msmc-cache-ctrls`

## j784s4-cc-cfgwrap-test

Source: `tests/qtest/j784s4-cc-cfgwrap-test.c`

Cases (2):

- `/j784s4/cc-cfgwrap/resets`
- `/j784s4/cc-cfgwrap/msmc1-ecc-esm`

## j784s4-trm-6.1-compute-cluster-test

Source: `tests/qtest/j784s4-trm-6.1-compute-cluster-test.c`

Covers: Behaviour cases of TRM section 6.1 Compute Cluster.

Cases (3):

- `/j784s4-trm-6.1-compute-cluster/e4-route`
- `/j784s4-trm-6.1-compute-cluster/e5-route`
- `/j784s4-trm-6.1-compute-cluster/e5-or`

