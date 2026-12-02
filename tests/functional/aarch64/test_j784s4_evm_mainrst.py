#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Functional test of the MAIN-domain-only reset (docs/j784s4/blocks/clocks-reset-power/model.md):
# an error in ESM0 drives SOC_SAFETY_ERRORn, the EVM's PMIC-A (TPS6594)
# ESM_SOC counts it out and pulls nRSTOUT_SOC, which is the SoC's PORz:
# the MAIN domain is reset, the MCU safety island and the DMSC run on.
#
# Case 1, test_tiboot3_main_reset: TI's whole chain from tiboot3 (as
# test_j784s4_evm_tiboot3.py, whose set-up this class inherits) to the
# Linux shell, TI's DM firmware (tispl.bin's "dm" image) on MCU R5FSS0
# core 0.  TI's software sets up the whole ESM_SOC path itself: the R5
# SPL enables ESM0 events 688-695 (pin, interrupt, priority) and
# ESM_EN, TI's Linux tps6594-esm driver starts the PMIC's ESM_SOC
# (ESM_SOC_MODE_CFG 0x60, ESM_SOC_START 1); set_up_esm_soc logs and
# checks it.  The R5 SPL also starts ESM_MCU and enables MCU_ESM0 95 and
# WKUP_ESM0 63, so the fault would go on to MCU_SAFETY_ERRORn and
# ESM_MCU would reset the whole SoC a few seconds later; the test clears
# WKUP_ESM0's pin enable of event 63 in U-Boot (standing in for MCU
# software handling the fault).  ESM0 event 690 is then raised by QMP
# (qom-set /machine/soc/esm0 inject-event 690).  It checks:
# - RESET_SRC_STAT (0x43000050) reads PORZ_PIN (0x800): a PORz, no
#   MCU_PORz;
# - Linux stops: no console output in 10 s after a typed command, and
#   the A72s are held (their PCs from "info registers -a" do not move);
# - the MCU R5 runs on: words of its DDR (0xa0000000, 16 MiB) change in
#   10 s (it idles in WFI, so its PC alone shows little), the DM's trace
#   buffer (.tracebuf at 0xa0100400, the read of
#   test_j784s4_evm_tiboot3_lockstep.py on branch j784s4-m16fix, copied)
#   is kept (TI's DM prints nothing more once started, so it does not
#   grow);
# - MCU_ESM0 (event 95, ESM0's pin) and WKUP_ESM0 (event 63, MCU_ESM0's
#   pin) keep the fault in their RAW registers.
#
# Case 2, test_tispl_main_reset: the tispl= path (QEMU stands in for the
# R5 SPL, test_j784s4_evm_uboot.py's eMMC set-up; the R5 SPL's ESM0
# writes for event 690 are typed into U-Boot): the same injection,
# then the model restarts A72 core 0 at TF-A and Linux boots again to
# the shell; RESET_SRC_STAT reads 0x800 in the second Linux.
#
# Cases 3 and 4, J784s4EvmMainResetKernel: TI's Linux by -kernel (the
# kernel, dtb and BusyBox initramfs of test_j784s4_evm.py), where no boot
# software is modelled to restart the A72s after a MAIN reset.  No R5 SPL
# runs, so ESM0 event 690's set-up (the four writes of UBOOT_ESM0) is
# made from the guest's shell with TI's devmem2 (from the SDK tarball,
# packed into the initramfs); TI's Linux tps6594-esm driver starts
# the PMIC's ESM_SOC itself, as on the tiboot3 path.  MCU_ESM0 95,
# WKUP_ESM0 63 and the PMIC's ESM_MCU are left as reset (nothing enables
# them on this path), so no full SoC reset follows; esm_state logs it.
# - do_kernel_main_reset_restart, -machine main-reset-kernel=restart:
#   after the injection Linux boots a second time to the shell, there
#   RESET_SRC_STAT reads 0x800; QEMU's stderr has the warning naming the
#   PORz pin as the cause and the restart. A -device loader blob
#   (0x5a000001) at 0xab100000 (c71_3_memory_region, no-map in TI's dtb,
#   outside the kernel's images) is overwritten by devmem2 in the first
#   Linux and still holds the new value in the second: the restart
#   reloads only arm_load_kernel()'s images;
# - do_kernel_main_reset_halt, the default: the same warning saying the
#   A72s stay off, no console output in 10 s after a typed command, the
#   A72s' PCs do not move, and QMP still answers (query-status running).

import re
import socket
import time

from qemu_test import LinuxKernelTest, skipBigDataTest
from qemu_test import skipIfMissingCommands
from qemu_test import exec_command, exec_command_and_wait_for_pattern
from qemu_test import wait_for_console_pattern

import test_j784s4_evm as evm
# The modules, not the classes: a TestCase class among this module's
# names would be collected and run again here.
import test_j784s4_evm_uboot as uboot
import test_j784s4_evm_tiboot3 as tiboot3

RESET_SRC_STAT = 0x43000050
PORZ_PIN = 0x800
DM_TRACEBUF = 0xa0100400
DM_TRACEBUF_SIZE = 0x2000
# mcu1_0's DDR (TI's dtb: IPC 0xa0000000 1 MiB, then its 15 MiB code
# and data), where the DM's PC and trace buffer are
DM_MEM = 0xa0000000
DM_MEM_SIZE = 0x1000000
MAIN_ESM = 0x00700000
MCU_ESM = 0x40800000
WKUP_ESM = 0x42080000
ESM_EN = 0x08
# TI's R5 SPL's ESM0 set-up for event 690 only: PIN_EN_SET, INTR_EN_SET,
# INT_PRIO of group 21 bit 18, then ESM_EN (ti-k3-esm.c layout)
UBOOT_NO_ESCALATION = 'mw.l 0x%x 0x80000000; ' % (WKUP_ESM + 0x438)
UBOOT_ESM0 = ('mw.l 0x7006b4 0x40000; mw.l 0x7006a8 0x40000; '
              'mw.l 0x7006b0 0x40000; mw.l 0x700008 0xf; ')


def grp(g, reg):
    '''An ESM group register: RAW 0x00, INTR_EN 0x08, PRIO 0x10, PIN_EN
    0x14 (ti-k3-esm.c).'''
    return 0x400 + g * 0x20 + reg


class MainResetHelpers:
    '''Reads, the ESM set-up check and the injection, shared by the
    tiboot3/tispl class and the -kernel class (needs wait(pattern) and
    PROMPT from the test class).'''

    def read_phys(self, addr, size, name):
        path = self.scratch_file(name)
        self.vm.cmd('pmemsave', val=addr, size=size, filename=path)
        with open(path, 'rb') as f:
            return f.read()

    def readl(self, addr):
        return int.from_bytes(self.read_phys(addr, 4, 'readl'), 'little')

    def dm_trace(self):
        buf = self.read_phys(DM_TRACEBUF, DM_TRACEBUF_SIZE, 'dmtrace')
        return [m.decode() for m in re.findall(rb'[\x20-\x7e]{4,}', buf)]

    @staticmethod
    def words_changed(old, new):
        out = []
        for off in range(0, len(old), 4):
            if old[off:off + 4] != new[off:off + 4]:
                out.append((DM_MEM + off,
                            int.from_bytes(old[off:off + 4], 'little'),
                            int.from_bytes(new[off:off + 4], 'little')))
        return out

    def hmp(self, line):
        return self.vm.cmd('human-monitor-command', command_line=line)

    def cpu_pcs(self):
        '''{cpu index: PC} from "info registers -a" (A72: PC=, R5: R15=).'''
        out = self.hmp('info registers -a')
        pcs = {}
        for block in re.split(r'\n(?=CPU#\d+)', out):
            m = re.match(r'CPU#(\d+)', block)
            pc = re.search(r'\bPC=([0-9a-f]+)', block) or \
                re.search(r'\bR15=([0-9a-f]+)', block)
            if m and pc:
                pcs[int(m.group(1))] = int(pc.group(1), 16)
        return pcs

    def esm_state(self):
        return {
            'esm0 EN': self.readl(MAIN_ESM + ESM_EN),
            'esm0 g21 PIN_EN': self.readl(MAIN_ESM + grp(21, 0x14)),
            'esm0 g21 INTR_EN': self.readl(MAIN_ESM + grp(21, 0x08)),
            'mcu_esm0 EN': self.readl(MCU_ESM + ESM_EN),
            'mcu_esm0 g2 PIN_EN': self.readl(MCU_ESM + grp(2, 0x14)),
            'mcu_esm0 g2 RAW': self.readl(MCU_ESM + grp(2, 0x00)),
            'wkup_esm0 EN': self.readl(WKUP_ESM + ESM_EN),
            'wkup_esm0 g1 PIN_EN': self.readl(WKUP_ESM + grp(1, 0x14)),
            'wkup_esm0 g1 RAW': self.readl(WKUP_ESM + grp(1, 0x00)),
        }

    def guest_out(self, command, marker):
        '''Run command in the guest shell, return its output lines
        between two markers.'''
        exec_command(self, f'echo {marker}-B; {command}; echo {marker}-E')
        lines, seen = [], False
        while True:
            line = self.vm.console_socket.recv(1)
            buf = line
            while not buf.endswith(b'\n'):
                c = self.vm.console_socket.recv(1)
                if not c:
                    break
                buf += c
            text = buf.decode(errors='replace').strip()
            if text == f'{marker}-E':
                break
            if seen:
                lines.append(text)
            if text == f'{marker}-B':
                seen = True
        self.wait(self.PROMPT)
        return lines

    def pmic_esm_regs(self):
        '''PMIC-A's ESM_SOC_START (0x98) and ESM_SOC_MODE_CFG (0x9b), and
        ESM_MCU's (0x8f, 0x92), from the guest's regmap in debugfs.'''
        lines = self.guest_out(
            'mount -t debugfs none /sys/kernel/debug 2>/dev/null; '
            'for f in /sys/kernel/debug/regmap/*48*/registers; do '
            'echo "F $f"; grep -E "^0?(8f|92|98|9b):" $f; done', 'PMICREGS')
        regs = {}
        for line in lines:
            m = re.match(r'0?([0-9a-f]{2}): ([0-9a-f]{2})$', line)
            if m:
                regs[int(m.group(1), 16)] = int(m.group(2), 16)
        self.log.info('PMIC regmap lines: %s', lines)
        return regs

    def set_up_esm_soc(self):
        '''Log what TI's software (and the test's U-Boot writes on the
        tispl= path) left of the pmic-path qtest's set-up, and fail if a
        part is missing: ESM0 event 690's pin and interrupt enable and
        ESM_EN, the PMIC's ESM_SOC enable and start (TI's Linux
        tps6594-esm driver).'''
        state = self.esm_state()
        self.log.info('ESM state as TI software left it: %s',
                      {k: hex(v) for k, v in state.items()})
        drv = self.guest_out('ls /sys/bus/platform/drivers | grep -i '
                             '-e esm -e tps; dmesg | grep -i esm',
                             'ESMDRV')
        self.log.info('guest ESM drivers and messages: %s', drv)
        regs = self.pmic_esm_regs()
        self.log.info('PMIC ESM regs as left: %s',
                      {hex(k): hex(v) for k, v in regs.items()})
        bit = 1 << 18
        missing = []
        if not state['esm0 g21 PIN_EN'] & bit:
            missing.append('ESM0 690 PIN_EN')
        if not state['esm0 g21 INTR_EN'] & bit:
            missing.append('ESM0 690 INTR_EN')
        if state['esm0 EN'] != 0xf:
            missing.append('ESM0 EN')
        if regs.get(0x9b, 0) & 0x60 != 0x60:
            missing.append('PMIC ESM_SOC_MODE_CFG EN|ENDRV')
        if not regs.get(0x98, 0) & 1:
            missing.append('PMIC ESM_SOC_START')
        if missing:
            self.fail(f'ESM_SOC path not set up: {missing}')
        self.log.info('set by the test: %s',
                      getattr(self, 'set_by_test', None) or 'nothing')

    def inject690(self):
        self.vm.cmd('qom-set', path='/machine/soc/esm0',
                    property='inject-event', value=690)

    def wait_porz(self, timeout=30):
        timeout = evm.scaled(timeout)
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            v = self.readl(RESET_SRC_STAT)
            if v & PORZ_PIN:
                return v
            time.sleep(0.2)
        got = self.console_silent(5)
        self.fail('no PORz within %d s: RESET_SRC_STAT 0x%x, console %r'
                  % (timeout, v, got[-600:]))
        return None

    def console_silent(self, seconds):
        '''Bytes read from the console in seconds.'''
        sock = self.vm.console_socket
        got = b''
        end = time.monotonic() + seconds
        sock.settimeout(0.5)
        try:
            while time.monotonic() < end:
                try:
                    c = sock.recv(1)
                except socket.timeout:
                    continue
                if not c:
                    break
                got += c
        finally:
            sock.settimeout(evm.scaled(300.0))
        return got


class J784s4EvmMainReset(MainResetHelpers, tiboot3.J784s4EvmTiboot3):

    # not collected here (unittest only takes callable test* attributes)
    test_tiboot3_emmc_boot = None

    def boot_vm(self, machine_arg, name):
        self.vm.set_console()
        self.vm.add_args('-machine', machine_arg,
                         '-m', '32G',
                         '-object', 'memory-backend-ram,id=ram,size=32G,'
                         'reserve=off',
                         '-machine', 'memory-backend=ram',
                         '-drive', f'if=sd,index=0,format=raw,'
                         f'file={self.image}',
                         *evm.qemu_log_args(self, name))
        self.vm.launch()

    def prepare(self):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        boot = self.read_boot_files()
        stage, kernel_size = self.stage_root()
        self.image = self.make_emmc(boot, stage)
        return boot, kernel_size

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs')
    def test_tiboot3_main_reset(self):
        _, kernel_size = self.prepare()
        tib = self.scratch_file('tiboot3.bin')
        with open(tib, 'wb') as f:
            f.write(self.read_tiboot3())
        self.boot_vm(f'tiboot3={tib}', 'mainrst-tiboot3')
        # TI's R5 SPL starts the PMIC's ESM_MCU and enables MCU_ESM0 95
        # and WKUP_ESM0 63: ESM0's error then also reaches
        # MCU_SAFETY_ERRORn and ESM_MCU resets the whole SoC (seen in a
        # run of this test).  Standing in for MCU
        # software that handles the fault, WKUP_ESM0's pin is not driven
        # by event 63 (PIN_EN_CLR, typed into U-Boot): the event is still
        # latched, MCU_SAFETY_ERRORn stays high.
        self.set_by_test = UBOOT_NO_ESCALATION
        self.EMMC_BOOTCMD = (UBOOT_NO_ESCALATION +
                             uboot.J784s4EvmUboot.EMMC_BOOTCMD)

        self.r5_stage()
        self.a72_stage(kernel_size)
        self.check_shell('CPUS', '%08x-01' % self.DISK_ID_EMMC)
        self.assertEqual(self.readl(RESET_SRC_STAT) & PORZ_PIN, 0)
        self.set_up_esm_soc()
        trace0 = self.dm_trace()
        self.log.info('DM trace before (%d strings): %s', len(trace0),
                      trace0[-5:])
        self.assertIn('Starting Sciserver..... PASSED', '\n'.join(trace0))

        self.inject690()
        src = self.wait_porz()
        self.log.info('RESET_SRC_STAT 0x%x', src)
        self.assertEqual(src & 0xffff, PORZ_PIN, 'not a PORz alone')

        pcs0 = self.cpu_pcs()
        mem0 = self.read_phys(DM_MEM, DM_MEM_SIZE, 'dmmem0')
        exec_command(self, 'echo "ALIVE=$((40 + 2))."')
        got = self.console_silent(10)
        self.log.info('console in 10 s after the reset: %r', got)
        self.assertEqual(got, b'', 'console output after the MAIN reset')
        pcs1 = self.cpu_pcs()
        mem1 = self.read_phys(DM_MEM, DM_MEM_SIZE, 'dmmem1')
        changed = self.words_changed(mem0, mem1)
        self.log.info('DM memory words changed in 10 s: %d, first %s',
                      len(changed), [(hex(a), hex(x), hex(y))
                                     for a, x, y in changed[:8]])
        self.log.info('PCs after the reset %s, 10 s later %s',
                      {k: hex(v) for k, v in pcs0.items()},
                      {k: hex(v) for k, v in pcs1.items()})
        for cpu in range(8):
            self.assertEqual(pcs0[cpu], pcs1[cpu], f'A72 {cpu} moved')
        # the DM idles in WFI (the same PC each time): that the MCU R5
        # runs on shows in its memory, which only it writes now
        self.assertTrue(changed, 'MCU R5 core 0 wrote nothing in 10 s')
        trace1 = self.dm_trace()
        self.log.info('DM trace after (%d strings): %s', len(trace1),
                      trace1[-5:])
        state = self.esm_state()
        self.log.info('ESM state after: %s',
                      {k: hex(v) for k, v in state.items()})
        self.assertTrue(state['mcu_esm0 g2 RAW'] & (1 << 31),
                        'MCU_ESM0 lost event 95')
        self.assertTrue(state['wkup_esm0 g1 RAW'] & (1 << 31),
                        'WKUP_ESM0 lost event 63')
        self.assertEqual(state['esm0 g21 PIN_EN'], 0, 'ESM0 not reset')
        self.assertEqual(self.readl(RESET_SRC_STAT) & 0xffff, PORZ_PIN)
        self.assertEqual(trace1[:len(trace0)], trace0, 'DM trace lost')
        self.vm.shutdown()
        self.check_console_clean()
        evm.check_qemu_log(self, uboot.UBOOT_UNIMP_ALLOWED)

    @skipBigDataTest()
    @skipIfMissingCommands('mke2fs', 'debugfs')
    def test_tispl_main_reset(self):
        boot, kernel_size = self.prepare()
        tispl = self.scratch_file('tispl.bin')
        with open(tispl, 'wb') as f:
            f.write(boot['tispl.bin'])
        self.boot_vm(f'tispl={tispl},bootmode=emmc', 'mainrst-tispl')
        # QEMU stands in for TI's R5 SPL, which enables ESM0 events
        # 688-695 (seen in a trace of its boot): typed into
        # U-Boot instead, before the boot command (QMP writes no memory)
        self.set_by_test = UBOOT_ESM0
        self.EMMC_BOOTCMD = UBOOT_ESM0 + uboot.J784s4EvmUboot.EMMC_BOOTCMD

        self.boot_chain('MMC1', True, kernel_size)
        self.check_shell('FIRST', '%08x-01' % self.DISK_ID_EMMC)
        self.set_up_esm_soc()
        self.inject690()
        self.boot_chain('MMC1', True, kernel_size)
        self.check_shell('SECOND', '%08x-01' % self.DISK_ID_EMMC)
        src = self.readl(RESET_SRC_STAT)
        self.log.info('RESET_SRC_STAT in the second Linux 0x%x', src)
        self.assertEqual(src & 0xffff, PORZ_PIN)
        exec_command_and_wait_for_pattern(self,
                                          'echo o > /proc/sysrq-trigger',
                                          'reboot: Power down', self.PANIC)
        self.vm.wait(timeout=evm.scaled(60))
        self.check_console_clean()
        evm.check_qemu_log(self, uboot.UBOOT_UNIMP_ALLOWED)


# ESM0 event 690's set-up (UBOOT_ESM0's writes) for devmem2 in the guest
ESM0_WRITES = ((0x7006b4, 0x40000), (0x7006a8, 0x40000),
               (0x7006b0, 0x40000), (0x700008, 0xf))
WARN_MAIN_RESET = ('j784s4-evm: the MAIN domain was reset (cause: PORz pin '
                   '(PMIC nRSTOUT_SOC, e.g. an ESM_SOC error)); ')
# -device loader blob in DDR outside the kernel's images:
# c71_3_memory_region (k3-j784s4-evm.dts, no-map, no C7x modelled)
BLOB_ADDR = 0xab100000
BLOB_VAL = 0x5a000001
BLOB_NEW = 0x0000beef
WARN_RESTART = 'main-reset-kernel=restart: the A72s start the kernel again'
WARN_HALT = 'no boot software is modelled to restart the A72s'


class J784s4EvmMainResetKernel(MainResetHelpers, evm.J784s4EvmMachine):

    # The two -kernel checks (do_kernel_main_reset_restart, _halt) run as
    # the meson test of their own, test_j784s4_evm_mainrst_kernel.py, so
    # that each work unit stays short; this class has no test method.

    # not collected here (unittest only takes callable test* attributes)
    test_ti_linux_shell = None
    test_emmc_persistence = None
    test_sd_card = None
    test_ospi_persistence = None

    DEVMEM2 = 'usr/bin/devmem2'
    # make_initramfs(mtd=True) packs MTD_PROGS: here TI's devmem2 alone
    MTD_PROGS = [DEVMEM2]

    def wait(self, pattern):
        wait_for_console_pattern(self, pattern, self.PANIC)

    def wait_linux(self):
        self.wait('Booting Linux on physical CPU 0x0000000000')
        self.wait('j784s4-initramfs: init started')
        self.wait(self.PROMPT)

    def boot_kernel(self, machine_args, name, extra_args=()):
        self.require_accelerator('tcg')
        self.set_machine('j784s4-evm')
        files = self.read_members([self.KERNEL, self.DTB, self.BUSYBOX,
                                   self.DEVMEM2] + list(self.LIBS.values()))
        kernel = self.scratch_file('Image')
        dtb = self.scratch_file('k3-j784s4-evm.dtb')
        initrd = self.scratch_file('initramfs.cpio')
        with open(kernel, 'wb') as f:
            f.write(files[self.KERNEL])
        with open(dtb, 'wb') as f:
            f.write(files[self.DTB])
        with open(initrd, 'wb') as f:
            f.write(self.make_initramfs(files, mtd=True))
        self.vm.set_console()
        self.vm.add_args(*machine_args,
                         '-m', '2G',
                         '-kernel', kernel,
                         '-dtb', dtb,
                         '-initrd', initrd,
                         '-append', 'console=ttyS2,115200n8 '
                         'earlycon=ns16550a,mmio32,0x02880000 '
                         'rdinit=/init',
                         *evm.qemu_log_args(self, name), *extra_args)
        self.vm.launch()
        self.wait_linux()

    def set_up_and_inject(self):
        '''ESM0 690's set-up by devmem2, the check, the injection; return
        RESET_SRC_STAT once the PORz is seen.'''
        self.assertEqual(self.readl(RESET_SRC_STAT) & PORZ_PIN, 0)
        for addr, val in ESM0_WRITES:
            self.run_cmd(f'devmem2 0x{addr:x} w 0x{val:x} >/dev/null && '
                         f'echo "DM-{addr:x}-$((6*7))"', f'DM-{addr:x}-42')
        self.set_by_test = 'devmem2: ' + ', '.join(
            '0x%x=0x%x' % w for w in ESM0_WRITES)
        self.set_up_esm_soc()
        self.inject690()
        src = self.wait_porz()
        self.log.info('RESET_SRC_STAT 0x%x', src)
        self.assertEqual(src & 0xffff, PORZ_PIN, 'not a PORz alone')
        return src

    def qemu_stderr(self):
        log = self.vm.get_log() or ''
        self.log.info('QEMU stdout/stderr: %s', log)
        return log

    def do_kernel_main_reset_restart(self):
        blob = self.scratch_file('blob.bin')
        with open(blob, 'wb') as f:
            f.write(BLOB_VAL.to_bytes(4, 'little'))
        self.boot_kernel(['-machine', 'main-reset-kernel=restart'],
                         'mainrst-kernel-restart',
                         ['-device', f'loader,file={blob},'
                          f'addr=0x{BLOB_ADDR:x},force-raw=on'])
        self.assertEqual(self.readl(BLOB_ADDR), BLOB_VAL)
        self.run_cmd(f'devmem2 0x{BLOB_ADDR:x} w 0x{BLOB_NEW:x} >/dev/null '
                     f'&& echo "BLOB-$((6*7))"', 'BLOB-42')
        self.assertEqual(self.readl(BLOB_ADDR), BLOB_NEW)
        self.set_up_and_inject()
        self.wait_linux()
        blob_after = self.readl(BLOB_ADDR)
        self.log.info('loader blob after the restart 0x%x', blob_after)
        self.assertEqual(blob_after, BLOB_NEW,
                         'the restart reloaded the -device loader blob')
        self.run_cmd('echo "SECOND=$(grep -c ^processor /proc/cpuinfo)."',
                     'SECOND=8.')
        src = self.readl(RESET_SRC_STAT)
        self.log.info('RESET_SRC_STAT in the second Linux 0x%x', src)
        self.assertEqual(src & 0xffff, PORZ_PIN)
        self.log.info('ESM state after: %s',
                      {k: hex(v) for k, v in self.esm_state().items()})
        self.vm.shutdown()
        log = self.qemu_stderr()
        self.assertIn(WARN_MAIN_RESET + WARN_RESTART, log)
        self.assertEqual(log.count('the MAIN domain was reset'), 1)
        self.check_console_clean()
        evm.check_qemu_log(self)

    def do_kernel_main_reset_halt(self):
        self.boot_kernel([], 'mainrst-kernel-halt')
        self.set_up_and_inject()
        pcs0 = self.cpu_pcs()
        exec_command(self, 'echo "ALIVE=$((40 + 2))."')
        got = self.console_silent(10)
        self.log.info('console in 10 s after the reset: %r', got)
        self.assertEqual(got, b'', 'console output after the MAIN reset')
        pcs1 = self.cpu_pcs()
        self.log.info('PCs after the reset %s, 10 s later %s',
                      {k: hex(v) for k, v in pcs0.items()},
                      {k: hex(v) for k, v in pcs1.items()})
        for cpu in range(8):
            self.assertEqual(pcs0[cpu], pcs1[cpu], f'A72 {cpu} moved')
        status = self.vm.cmd('query-status')
        self.log.info('query-status after the reset: %s', status)
        self.assertEqual(status['status'], 'running')
        self.log.info('ESM state after: %s',
                      {k: hex(v) for k, v in self.esm_state().items()})
        self.vm.shutdown()
        log = self.qemu_stderr()
        self.assertIn(WARN_MAIN_RESET + WARN_HALT, log)
        self.assertEqual(log.count('the MAIN domain was reset'), 1)
        self.check_console_clean()
        evm.check_qemu_log(self)


if __name__ == '__main__':
    LinuxKernelTest.main()
