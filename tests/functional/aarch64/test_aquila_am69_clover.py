#!/usr/bin/env python3
#
# Functional test of the aquila-am69-clover machine (the Toradex Aquila
# AM69 SoM on the Clover carrier) with Toradex's own, unmodified BSP
# 7.8.0+build.17: test_aquila_am69.py's chain, image and checks (its
# header says what is checked) with one difference: the test stops
# Toradex's U-Boot at its prompt and sets fdt_board=clover and
# fdtfile=k3-am69-aquila-clover.dtb (U-Boot's default is dev, and the
# board code has already made fdtfile from it before the prompt; Toradex's
# boot.scr keeps a set fdtfile; the blank carrier config block names no
# carrier), so that Linux gets k3-am69-aquila-clover.dtb.  A file
# of its own so that each guest run is one short piece.
#
# SPDX-License-Identifier: GPL-2.0-or-later

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import exec_command

import test_aquila_am69 as aq


class AquilaAm69Clover(aq.AquilaAm69):

    test_aquila_dev = None      # the Development Board's file runs it

    @skipBigDataTest()
    def test_aquila_clover(self):
        self.launch('aquila-am69-clover', 'aquila-clover')
        self.to_uboot()
        self.wait('Hit any key')
        exec_command(self, '')
        self.wait(self.UBOOT_PROMPT)
        exec_command(self, 'setenv fdt_board clover; '
                     'setenv fdtfile k3-am69-aquila-clover.dtb; boot')
        self.to_login('clover')
        self.check_linux('clover')
        self.finish()



if __name__ == '__main__':
    LinuxKernelTest.main()
