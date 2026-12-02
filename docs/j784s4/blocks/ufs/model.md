<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# UFS (UFS0)

UFS0 is the J784S4's Universal Flash Storage host: a Cadence UFS host controller (UFSHCI) with its M-PHY, behind a
small TI wrapper that holds the subsystem control bits. TI's J784S4 TRM (SPRUJ52), section 12.3.7.

## What the model does

- The wrapper at 0x04E80000 (0x100) and the host at 0x04E84000 (64 KiB). Interrupt on GIC SPI 17, and to the C7x
  CLEC, the MAIN2MCU level router and the R5F VIMs at TI's input numbers.
- The model covers the host controller with no UFS device on its link. TI's Linux binds its `ti-j721e-ufs` and
  `cdns-ufshcd` drivers, then link startup fails cleanly, as on a board with no device fitted.
- Wrapper: PID read-only; control bits 5:0 read/write. Bit 0 (the PCS reset) is a GPIO output `rst-n-pcs`.
- Host registers 0x000-0x104: every register with TI's reset value and its read/write, write-1-to-clear and
  read-only bits (CAP 1587031Fh, VER 210h, among others).
- HCE: writing 1 resets the run state; HCE reads 0 for 10 us of virtual time, then 1 with UIC command ready.
  Writing 0 disables at once (status, doorbells, run/stop, UIC error codes and local DME attributes reset;
  configuration kept).
- Interrupts: IS (write 1 to clear) and IE; the line is high while an enabled status bit is set.
- UIC commands complete at once with IS.UCCS: DME_GET/DME_SET on a local attribute store, DME_RESET clears it;
  link startup, endpoint reset and hibernate report failure (no device); peer accesses report a peer communication
  failure; reserved opcodes fail with a guest error.
- Transfer and task lists: base address masks, run/stop, doorbells settable only while run/stop is 1, list clear,
  run/stop 0 clears the doorbells, interrupt aggregation register write rules. No request is executed.
- Crypto configuration (two slots): key words write-only, configuration stored.
- ASF safety block: masked status, test register, fault status; pending status drives ESM0 event 95 (fatal) or 94
  (non-fatal) as selected.
- M-PHY registers: identity and debug read-only, status 0, configuration read/write.
- Migration with a bound check on the attribute store.

Not modelled: a UFS device and its logical units, UTP transfer and task request processing (the list ready bits
stay 0), interrupt aggregation timing, auto-hibernate, inline encryption, UniPro/M-PHY behaviour beyond the DME
commands, the C-Port direct path, the ASF fault sources and its error injection register. The ECC aggregator is
part of the safety model.

## How to use and test it

- QEMU types: `cdns-ufshc` and `ti-j721e-ufs-ss` (Kconfig `CDNS_UFSHC`).
- Source files: `hw/ufs/cdns-ufshc.c`, `include/hw/ufs/cdns-ufshc.h`; mapped in `hw/arm/ti-j784s4.c`.
- TI's EVM device tree enables the UFS node, so TI's Linux probes it on `j784s4-evm`.
- The tests: [tests.md](tests.md). The registers: [registers.md](registers.md). Coverage and open readings:
  [status.md](status.md).

## Known limits and open hardware readings

- No storage behind UFS0 yet; a device model (QEMU's own UFS logical-unit code could serve) is the next step.
- The HCE init time (10 us), the result codes with no link or device, dropped doorbell writes while stopped, and
  the read value of the ASF test register are readings TI does not state; each has a board check in
  [status.md](status.md).
