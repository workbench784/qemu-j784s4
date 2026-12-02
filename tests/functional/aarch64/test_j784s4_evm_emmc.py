#!/usr/bin/env python3
#
# Functional test of the j784s4-evm machine, one of the four checks of
# test_j784s4_evm.py as a meson test of its own (a short work unit):
# TI's Linux twice on one eMMC image: GPT, ext4, a file and a boot
# partition pattern written in run 1, found by the host and by run 2.
# The check's body and its description are in test_j784s4_evm.py
# (do_emmc_persistence); nothing of it is changed here.
#
# SPDX-License-Identifier: GPL-2.0-or-later

from qemu_test import LinuxKernelTest, skipBigDataTest

import test_j784s4_evm as evm


class J784s4EvmEmmc(evm.J784s4EvmMachine):

    # named here so that the asset precache step finds it
    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS

    @skipBigDataTest()
    def test_emmc_persistence(self):
        self.do_emmc_persistence()


if __name__ == '__main__':
    LinuxKernelTest.main()
