#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Independent functional check of sleep: one suspend/wake cycle through
# TI's own chain with the black-box probe beside it (sleep-indep-wake-probe.py).
#   sleep-indep-wake-run.sh gpio|rtc|qmp [TIMEOUT_S [extra qemu args...]]
# Run it as one guest at a time, from anywhere:
#   <top>/tools/ftest-all.sh <this file> gpio
# Reports: logs/<ts>-sleep-indep-wake-<mode>.log (console, by
# tools/uboot-console-run.sh) and logs/<ts>-sleep-indep-wake-<mode>-probe.log
# (the probe's samples, then a digest of QEMU's -d unimp,guest_errors log and
# what the other serial ports printed).  TOP is the session's top folder.
mode=${1:?gpio, rtc or qmp}; tmo=${2:-240}; shift; shift
here=$(cd "$(dirname "$0")" && pwd)
top=${TOP:?set TOP to the top folder}
d=$(mktemp -d /tmp/sleep-wake.XXXXXX)
rep=$top/logs/$(date +%Y-%m-%d-%H%M%S)-sleep-indep-wake-$mode-probe.log
case $mode in
rtc) steps=$here/sleep-indep-suspend.steps; extra="-machine pmic-rtc-running=on";;
*)   steps=$here/sleep-indep-suspend-gpio.steps; extra="";;
esac
echo "sleep-indep-wake-run: mode $mode, steps $steps, qemu tree $(git -C "$here" log --oneline -1)" > "$rep"
python3 -I "$here/sleep-indep-wake-probe.py" "$d/qmp" "$d/qtest" "$rep" "$mode" 60 90 &
probe=$!
BUILD=$(cd "$here/../../.." && pwd)/build "$top/tools/uboot-console-run.sh" \
    sleep-indep-wake-$mode "$tmo" "$steps" emmc $extra \
    -qmp unix:$d/qmp,server=on,wait=off -qtest unix:$d/qtest,server=on,wait=off \
    -d unimp,guest_errors -D "$d/dlog" \
    -serial file:$d/serial1 -serial file:$d/serial2 -serial file:$d/serial3 "$@"
kill $probe 2>/dev/null; wait $probe 2>/dev/null
{
  echo; echo "==== QEMU -d unimp,guest_errors: $(wc -l < "$d/dlog" 2>/dev/null) lines; the 40 most frequent (digits folded) ===="
  sed 's/0x[0-9a-fA-F]*/0xN/g; s/[0-9][0-9]*/N/g' "$d/dlog" 2>/dev/null | sort | uniq -c | sort -rn | head -40
  echo "==== its last 60 lines ===="; tail -60 "$d/dlog" 2>/dev/null
  for s in serial1 serial2 serial3; do
    echo "==== $s: $(wc -c < "$d/$s" 2>/dev/null) bytes; last 80 lines ===="; tail -80 "$d/$s" 2>/dev/null
  done
} >> "$rep"
rm -rf "$d"
echo "$rep"
