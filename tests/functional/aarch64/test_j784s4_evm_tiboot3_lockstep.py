#!/usr/bin/env python3
#
# Functional test: TI's whole boot chain from tiboot3 (as
# test_j784s4_evm_tiboot3.py) with MCU R5FSS0 in lockstep,
# -M j784s4-evm,r5-lockstep=mcu: TI's R5 SPL, then after the A72 start
# TI's DM firmware (ipc_echo_testb, mcu1_0, tispl.bin's "dm" image) on the
# same cluster, and Linux on the A72s to a shell with eight CPUs.
#
# At the shell it checks, by QMP pmemsave (the system address space):
# - MCU_R5FSS0 CLSTR0_CFG (0x45a50040, the qtest /j784s4-r5cores/lockstep
#   reads it) is 0x9, LOCKSTEP_EN and LOCKSTEP: the cluster ran in
#   lockstep (in the model core 1 is held, core 0 has both TCMs);
# - the DM firmware's trace buffer (.tracebuf at 0xa0100400, where the
#   DM prints) holds "Starting Sciserver..... PASSED" and
#   "IPC_echo_test (core : mcu1_0)": TI's application on the MCU R5 ran,
#   in lockstep.
# Then sysrq power-off ends QEMU by itself. Bad console lines and new
# unimplemented accesses fail it as in the split-mode test.
#
# SPDX-License-Identifier: GPL-2.0-or-later

import re

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import skipIfMissingCommands
from qemu_test import exec_command_and_wait_for_pattern

import test_j784s4_evm as evm
# The modules, not the classes: a TestCase class among this module's
# names would be collected and run again here.
import test_j784s4_evm_uboot as uboot
import test_j784s4_evm_tiboot3 as tiboot3

MCU_CLSTR0_CFG = 0x45a50040
DM_TRACEBUF = 0xa0100400
DM_TRACEBUF_SIZE = 0x2000


class J784s4EvmTiboot3Lockstep(tiboot3.J784s4EvmTiboot3):

    # not collected here (unittest only takes callable test* attributes)
    test_tiboot3_emmc_boot = None

    def read_phys(self, addr, size, name):
        path = self.scratch_file(name)
        self.vm.cmd('pmemsave', val=addr, size=size, filename=path)
        with open(path, 'rb') as f:
            return f.read()

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs')
    def test_tiboot3_lockstep_emmc_boot(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        image = self.make_emmc(boot, stage)
        tib = self.scratch_file('tiboot3.bin')
        with open(tib, 'wb') as f:
            f.write(self.read_tiboot3())

        self.vm.set_console()
        self.vm.add_args('-machine', f'tiboot3={tib},r5-lockstep=mcu',
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,file={image}',
                         *evm.qemu_log_args(self, 'tiboot3-lockstep'))
        self.vm.launch()

        self.r5_stage()
        self.a72_stage(kernel_size)
        self.run_cmd('echo "REL=$(uname -r)."',
                     f'REL={evm.J784s4EvmMachine.KVER}.')
        self.check_shell('CPUS', '%08x-01' % self.DISK_ID_EMMC)

        cfg = int.from_bytes(self.read_phys(MCU_CLSTR0_CFG, 4, 'clstr0'),
                             'little')
        self.log.info('MCU_R5FSS0 CLSTR0_CFG 0x%x', cfg)
        self.assertEqual(cfg, 0x9, 'MCU R5FSS0 not in lockstep')
        buf = self.read_phys(DM_TRACEBUF, DM_TRACEBUF_SIZE, 'dmtrace')
        text = '\n'.join(m.decode() for m in
                         re.findall(rb'[\x20-\x7e]{4,}', buf))
        self.log.info('DM trace buffer:\n%s', text)
        self.assertIn('Starting Sciserver..... PASSED', text)
        self.assertIn('IPC_echo_test (core : mcu1_0)', text)

        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=evm.scaled(60))
        self.check_console_clean()
        evm.check_qemu_log(self, uboot.UBOOT_UNIMP_ALLOWED)


if __name__ == '__main__':
    LinuxKernelTest.main()
