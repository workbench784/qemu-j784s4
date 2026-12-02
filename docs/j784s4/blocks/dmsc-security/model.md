<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# DMSC and security

On a real J784S4 the device management and security controller (DMSC) runs TI's system firmware (TIFS and the
device manager). Other cores ask it, through TISCI messages over the secure proxies, to power devices, set clocks,
assign DMA and interrupt resources, configure firewalls, authenticate boot images and read fuses. Around it sit
the bus firewalls, the eFuses, and the SA2UL/SA3UL security accelerators with their random number generators. TI's
J784S4 TRM (SPRUJ52), sections 3.2.3-3.2.4 (firewalls), 5.2.2 (power and sleep controllers), 5.3 (eFuse load),
Tables 2-1 and 2-2 (the SA2UL and SA3UL regions); TI's TISCI documentation for the protocol.

## What the model does

QEMU runs no firmware on the DMSC: the `ti-dmsc` device answers the TISCI messages itself.

- **Clients:** every host of TI's host table on the main and MCU secure proxies, high and low priority write
  threads answered on their response thread, each with its queue depth; the secure hosts with their header word.
  Requests queue per client and are answered in order while the VM runs.
- **Devices and power:** 413 device IDs with hardware and software state apart, resets, and each device's LPSCs
  in the PSCs. Unknown IDs are refused (NAK).
- **Clocks:** 2869 clocks on 346 devices, 174 muxes with their parent lists, rates from a clock tree driven by the
  PLL and divider registers; QEMU clock outputs for the timers and RTIs.
- **Resource management:** TI's resource board configuration for the main and MCU DMA subsystems: rings, UDMA
  channels and flows, PSI-L pairing, interrupt routes and event maps, ownership checks per host.
- **Processors:** A72, R5F and C7x control (request, release, configuration, boot vector, status, lockstep), held
  in the SEC_MMR registers; R5F cores run when their device, reset and halt bits allow.
- **Secure boot:** on an HS part (the machine's `device-type` hs-fs or hs-se), PROC_AUTH_BOOT_IMAGE and PROC_REPLAY_CERT check the X.509
  certificate, signature, key hash and software revision and place the payload.
- **Other messages:** VERSION, QUERY_FW_CAPS, QUERY_MSMC, GET_TRACE_CONFIG, LPM_SAVE_ADDR, BOARD_CONFIG, system
  reset and power-off.
- **Firewalls:** region and channel firewalls (483 IDs) with TI's resets and the boot configuration system
  firmware applies, the RM grants, FWL_SET/GET/CHANGE_OWNER by owner only. An overlay enforces them: a refused
  access gets a bus error and is logged in one of 51 `_GLB` exception loggers (0x45B00000-0x45BFFFFF), whose
  notification goes to the DMSC. The CBASS_FW registers at 0x45000000 read and write the same store.
- **eFuses and OTP:** the fuse-loaded CTRL_MMR registers (device ID, features, MAC IDs) set by the machine's
  `efuse=` option, per `part=`; read-only copies ignore writes; MAC_ID0/1 take one write per reset. TISCI extended
  OTP rows, software revision and key count messages on HS parts; DKEK and the SoC UID.
- **SA2UL / SA3UL:** the main SA2UL (0x04E00000) and MCU SA3UL (0x40900000): ENGINE_ENABLE_CONTROL and
  ENGINE_STATUS; on the main SA2UL the hash, cipher and authentication engines over PSI-L, as TI's Linux crypto
  driver uses them; security-context fetches through its initiator's ISC.
- **TRNGs:** an EIP-76 at 0x40910000 and 0x04E10000; READY while enabled, output from QEMU's random source.

**Not modelled:** the HSM, the SA3UL's own DMA subsystem, the PKA, KEY_WRITER and the CRYPTO_AES messages (NAK),
the TRNG alarms and interrupt, per-clock minimum and maximum rates, low-power modes.

## How to use and test it

- QOM types `ti-dmsc` (property `soc` picks the SoC data), `ti.sec-proxy`,
  `ti-j784s4-fwl` (`-global ti-j784s4-fwl.enforce=off` turns enforcement off), `ti-sa2ul`, `ti-sa2ul-trng`.
- Machine options on `j784s4-evm`: `efuse=NAME=value,,...` or `efuse=@file`, `ext-otp=`, `keycnt=`, `keyrev=`,
  `swrev-brdcfg=`, `r5-lockstep=`, `device-type=`, `part=`.
- Sources: `hw/misc/ti-dmsc.c` (dispatcher), `ti-dmsc-soc.c`, `ti-dmsc-j784s4*.c` (tables), `ti-dmsc-navss.c`
  (resource management), `ti-dmsc-otp.c`, `ti-dmsc-auth.c`, `ti-k3-cert.c`, `ti-sec-proxy.c`, `ti-sa2ul*.c`, all in
  `hw/misc/`; `hw/arm/ti-j784s4-fwl.c` (enforcement and loggers).
- The test cases: [tests.md](tests.md). The register list: [registers.md](registers.md). Coverage and open
  readings: [status.md](status.md).

## Known limits and open readings

- Clock rates TI gives nowhere are inferred (from the PLL page, TI's U-Boot, a rate in the clock's name, or a
  default); all devices start off.
- Firewall choices where TI is silent or self-contradicting: a firewall with every region disabled passes all
  traffic; CACHE_MODE follows the TRM's polarity; overlapping regions are refused with code 2.
- The TRNGs do not follow their SA2UL's TRNG_EN bit.
- The full list of readings to make on a board is in [status.md](status.md).
