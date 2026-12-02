#!/usr/bin/env python3
#
# Functional test of a MAIN-domain-only reset on the j784s4-evm machine
# started with -kernel: the two checks of test_j784s4_evm_mainrst.py's
# J784s4EvmMainResetKernel (main-reset-kernel=restart, and the default
# halt) as a meson test of their own (a short work unit).  The checks'
# bodies and their description are in test_j784s4_evm_mainrst.py
# (do_kernel_main_reset_restart, do_kernel_main_reset_halt); nothing of
# them is changed here.
#
# SPDX-License-Identifier: GPL-2.0-or-later

from qemu_test import LinuxKernelTest, skipBigDataTest

import test_j784s4_evm as evm
import test_j784s4_evm_mainrst as mainrst


class J784s4EvmMainResetKernelTests(mainrst.J784s4EvmMainResetKernel):

    # named here so that the asset precache step finds it
    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS

    @skipBigDataTest()
    def test_kernel_main_reset_restart(self):
        self.do_kernel_main_reset_restart()

    @skipBigDataTest()
    def test_kernel_main_reset_halt(self):
        self.do_kernel_main_reset_halt()


if __name__ == '__main__':
    LinuxKernelTest.main()
