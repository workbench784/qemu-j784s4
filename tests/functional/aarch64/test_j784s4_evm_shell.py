#!/usr/bin/env python3
#
# Functional test of the j784s4-evm machine, one of the four checks of
# test_j784s4_evm.py as a meson test of its own (a short work unit):
# TI's Linux to a BusyBox shell: TISCI, the interrupt routers, eight
# CPUs, three of TI's modules, CPU hotplug and the RTI watchdog's reset.
# The check's body and its description are in test_j784s4_evm.py
# (do_ti_linux_shell); nothing of it is changed here.
#
# SPDX-License-Identifier: GPL-2.0-or-later

from qemu_test import LinuxKernelTest, skipBigDataTest

import test_j784s4_evm as evm


class J784s4EvmShell(evm.J784s4EvmMachine):

    # named here so that the asset precache step finds it
    ASSET_ROOTFS = evm.J784s4EvmMachine.ASSET_ROOTFS

    @skipBigDataTest()
    def test_ti_linux_shell(self):
        self.do_ti_linux_shell()


if __name__ == '__main__':
    LinuxKernelTest.main()
