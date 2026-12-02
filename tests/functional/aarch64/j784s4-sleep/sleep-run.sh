#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# One suspend/resume cycle of TI's Linux on the j784s4-evm through TI's own
# boot chain, driven on the console by a steps file, with a QMP helper
# (sleep-qmp.py) that makes the wake from outside and logs QEMU's events.
#   sleep-run.sh WHAT CHAIN STEPS TIMEOUT WAKE [extra qemu args...]
#   CHAIN  tispl    TI's tispl.bin (TF-A, OP-TEE, U-Boot), QEMU stands in
#                   for the R5 SPL, also at the resume
#          tiboot3  TI's tiboot3.bin first: the R5 SPL boots and resumes
#   WAKE   none     the guest's own wake (RTC alarm)
#          button   QMP system_wakeup 8 s after the SUSPEND event (the
#                   EVM's push button on the PMIC, SW15)
#          pad      QOM /machine/wkup-pad-wake47 level = true 8 s after the
#                   SUSPEND event (3.3 V on MCU_MCAN0_RX; needs
#                   -machine wake-pads=w47 in the extra args)
# Run one guest at a time (32 GiB of guest RAM).
# Reports: logs/<ts>-WHAT.log (console), -qmp.log (events, wake), -qemu.log
# (-d unimp,guest_errors and the low-power traces).  The last line says
# PASS or FAIL: PASS when every step matched and no C<n>=FAIL was printed.
#   TOP    the project top folder (out/, logs/, tools/console-drive.py), required
#   TI_BOOT_FILES  the folder with TI's SDK 11.02.02.05 boot files
#          (tispl.bin, tiboot3-j784s4-gp-evm.bin), required
#   BUILD  QEMU build dir [this tree's build]
what=${1:?what}; chain=${2:?tispl or tiboot3}; steps=$(realpath "${3:?steps}")
tmo=${4:?timeout}; wake=${5:?none, button or pad}; shift 5
here=$(cd "$(dirname "$0")" && pwd)
top=${TOP:?the project top folder}
B=${BUILD:-$(cd "$here/../../../.." && pwd)/build}
Q=$B/qemu-system-aarch64
ts=$(date +%Y-%m-%d-%H%M%S)
LOG=$top/logs/$ts-$what.log
tmp=$(mktemp -d /tmp/j784s4-sleep.XXXXXX)
cp --sparse=always "$top/out/uboot-emmc.img" "$tmp/emmc.img" || exit 1
boot=${TI_BOOT_FILES:?the folder of TI's SDK boot files}
case $chain in
tispl)   M="j784s4-evm,tispl=$boot/tispl.bin,bootmode=emmc";;
tiboot3) M="j784s4-evm,tiboot3=$boot/tiboot3-j784s4-gp-evm.bin";;
*) echo "chain: tispl or tiboot3" >&2; exit 2;;
esac
ARGS="-M $M -m 32G -object memory-backend-ram,id=ram,size=32G,reserve=off \
-machine memory-backend=ram -display none -nodefaults -serial mon:stdio \
-qmp unix:$tmp/qmp,server=on,wait=off -d unimp,guest_errors \
-D $top/logs/$ts-$what-qemu.log -trace ti_j784s4_lpm -trace dmsc_lpm \
-trace tps6594_fsm -trace arm_psci_system_resume $* \
-drive if=sd,index=0,file=$tmp/emmc.img,format=raw"
{ echo "build: $B ($(git -C "$B/.." log --oneline -1))"; echo "chain: $chain, wake: $wake"
  echo "steps ($steps):"; sed 's/^/  /' "$steps"; echo "cmd: $Q $ARGS"; echo; } > "$LOG"
python3 -I "$here/sleep-qmp.py" "$tmp/qmp" "$top/logs/$ts-$what-qmp.log" "$wake" 8 &
helper=$!
cd "$top" || exit 1
setsid nice prlimit --core=1 timeout $((tmo + 30)) python3 -I \
    "$top/tools/console-drive.py" "$LOG" "$tmo" "$steps" -- $Q $ARGS &
pid=$!
wait $pid; rc=$?
kill $helper 2>/dev/null; wait $helper 2>/dev/null
rm -rf "$tmp"
if grep -q "all [0-9]* steps matched" "$LOG" && ! grep -a -q "^C[0-9]*=FAIL" "$LOG"; then
    res=PASS
else
    res=FAIL
fi
echo "[sleep-run: $what, chain $chain, wake $wake: $res; driver exit $rc]" >> "$LOG"
tail -1 "$LOG"; echo "$LOG"
[ $res = PASS ]
