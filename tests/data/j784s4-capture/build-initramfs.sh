#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Build out/capture-gpu-initramfs.cpio: the test initramfs plus TI's
# DSS (tidss), VPU (wave5) and GPU (pvrsrvkm) modules with their
# dependencies and firmware, and /load-gpu.sh. Run from the project top
# (the folder holding tools/ and out/), with TI_ROOTFS the rootfs folder of
# TI's SDK 11.02.02.05:
#   TI_ROOTFS=<rootfs> bash <qemu tree>/tests/data/j784s4-capture/build-initramfs.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
R=${TI_ROOTFS:?the rootfs folder of TI's SDK 11.02.02.05}
M=$R/lib/modules/6.12.57-ti-01391-gca77f7291a4f-dirty
ex=()
for k in kernel/drivers/gpu/drm/drm_panel_orientation_quirks.ko \
         kernel/drivers/video/backlight/backlight.ko \
         kernel/drivers/gpu/drm/drm.ko kernel/drivers/gpu/drm/drm_kms_helper.ko \
         kernel/drivers/gpu/drm/drm_dma_helper.ko \
         kernel/drivers/gpu/drm/display/drm_display_helper.ko \
         kernel/drivers/gpu/drm/tidss/tidss.ko kernel/drivers/media/mc/mc.ko \
         kernel/drivers/media/common/videobuf2/videobuf2-common.ko \
         kernel/drivers/media/common/videobuf2/videobuf2-memops.ko \
         kernel/drivers/media/common/videobuf2/videobuf2-dma-contig.ko \
         kernel/drivers/media/v4l2-core/videodev.ko \
         kernel/drivers/media/common/videobuf2/videobuf2-v4l2.ko \
         kernel/drivers/media/v4l2-core/v4l2-mem2mem.ko \
         kernel/drivers/media/platform/chips-media/wave5/wave5.ko \
         updates/pvrsrvkm.ko; do
    ex+=(--extra "$M/$k:/lib/modules/$(basename "$k")")
done
for f in rgx.fw.36.53.104.796 rgx.sh.36.53.104.796 cnm/wave521c_k3_codec_fw.bin; do
    ex+=(--extra "$R/lib/firmware/$f:/lib/firmware/$f")
done
ex+=(--extra "$here/load-gpu.sh:/load-gpu.sh")
python3 -I tools/mkinitramfs.py --rootfs "$R" --out out/capture-gpu-initramfs.cpio \
    --prog /bin/busybox "${ex[@]}"
