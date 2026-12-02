<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# GPU and video codecs

The J784S4 has an Imagination BXS-4-64 GPU behind a TI wrapper, and two Chips&Media WAVE521CL video codecs (CODEC0,
CODEC1) for H.264 and HEVC encode and decode, each run by its own small processor (the V-CPU) under TI's firmware.
VBUSM bandwidth limiters sit on the codecs' bus ports. TI's J784S4 TRM (SPRUJ52), sections 6.5 (GPU) and 6.6
(Video Accelerator).

## What the model does

None of the three renders, encodes or decodes. They give a guest's drivers the register behaviour they probe for.

**GPU wrapper** (`ti-j784s4-gpu`, `hw/misc/ti-j784s4-gpu.c`):
- The 933 64-bit RGX_CR registers of TI's workbook at 0x4E20000000, at TI's reset values; read-write bits stored,
  read-only bits fixed; any access width acts on its byte lanes.
- Event and safety-event status with their clear registers and enables; safety faults drive GPU_SAFETY_IRQ_OUT_0.
- Per-OS host interrupts: OS 0-3 drive OS_IRQ_OUT_0-3.
- The general-purpose and power-control handshakes with MAIN CTRL_MMR0 (GPU0_GP_*, GPU0_PWR_REQ/ACK).
- Clock status following the forced clock modes; TIMER counting core clock / 256; SOC_TIMER_GRAY showing the GTC
  count Gray coded; ECC RAM initialisation and cache maintenance done at once.

**Video codecs** (`ti-k3-wave521`, `hw/misc/ti-k3-wave521.c`):
- CODEC0 at 0x04210000, CODEC1 at 0x04220000, 64 KB each.
- Host registers at TI's reset 0; product code 0x521C at +0x1044 (property `product-code`); the fast-IO bus
  registers complete at once.
- V-CPU boot (REMAP_CORE_START), reset, INIT/WAKEUP, QUERY GET_VPU_INFO (H.264 and HEVC decode and encode, firmware
  version from property `fw-version`) and SLEEP answered at once; any other command fails with SYSERR_UNKNOWN_CMD.
- Interrupts: a completed command sets its VINT_REASON bit; enabled reasons drive the line, which goes to GIC SPI
  182/183, MAIN2MCU_LVL_INTRTR0 and the MAIN R5F cores' inputs.
- TI's Linux `wave5` driver probes; a guest can open the device but gets no frames.

**Bandwidth limiters** (`ti-k3-bwlim`, `hw/misc/ti-k3-bwlim.c`): CODEC0's read and write limiters at 0x48000000 /
0x48001000, CODEC1's at 0x4800E000 / 0x4800F000. Every register at its reset; statistics windows count in QEMU
virtual time; as no traffic flows, byte and transaction counts stay 0.

## Parts

`part=` choices that cut the GPU (`tda4ah88`, `tda4ap88`, `am69a78` and others) leave its window unmapped (reads
0); `tda4vp88` and the parts without codec 1 create only CODEC0. See [../../soc/overview.md](../../soc/overview.md).

## How to use and test it

- Created by the SoC (`hw/arm/ti-j784s4.c`); no option beyond `part=`.
- Tests: [tests.md](tests.md) (`j784s4-gpu-test`, `j784s4-codec-test`, `j784s4-bwlim-test`). Registers:
  [registers.md](registers.md). Coverage and open readings: [status.md](status.md).

## Known limits

No GPU cores, firmware processor or MMU; no codec firmware, V-COREs or DMA; the codecs' power gates (LPSC) do not
gate their windows. Both blocks are outside the model's main scope: the out-of-scope alarm names them when a guest
drives them. The V-CPU's program counter, bus status words, command answers and the limiters' 250 MHz clock are
readings still to check on a board: [status.md](status.md).
