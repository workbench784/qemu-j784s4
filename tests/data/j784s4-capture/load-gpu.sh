#!/bin/busybox sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Load TI's DSS, VPU and GPU drivers (SDK 11.02.02.05 modules) in the
# order of their modules.dep, for the MMIO capture's functional run
# (docs/j784s4/soc/model-structure.md). Then dump /proc/kallsyms for the summary.
cd /lib/modules
for m in drm_panel_orientation_quirks backlight drm drm_kms_helper \
         drm_dma_helper drm_display_helper tidss mc videobuf2-common \
         videobuf2-memops videobuf2-dma-contig videodev videobuf2-v4l2 \
         v4l2-mem2mem wave5 pvrsrvkm; do
    insmod ./$m.ko && echo "load-gpu: $m loaded" || echo "load-gpu: $m FAILED"
done
sleep 3
echo 0 > /proc/sys/kernel/kptr_restrict
echo "load-gpu: kallsyms begin"
cat /proc/kallsyms
echo "load-gpu: kallsyms end"
dmesg | grep -iE "tidss|wave5|pvr|rgx|dss|vpu|gpu" | tail -40
echo "load-gpu: done"
