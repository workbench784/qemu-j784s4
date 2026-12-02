<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# C7x DSP subsystems

Four C71x DSP subsystems (C71SS0-3, each with its matrix multiply accelerator) in the compute cluster, on MSMC
ports 4-7. Each has L1D and L2 SRAM, its own DRU and memory-mapped configuration, and is started by the A72s
through the system firmware's processor control. TI's J784S4 TRM (SPRUJ52), section 6.4.

## What the model does

**No C7x code runs.** The model lets TI's Linux load, start and stop the four cores and talk to them over rpmsg;
a stand-in answers at protocol level what TI's firmware would.

- **Memories** (core k at + 16 MB x k): L2 SRAM 512 KB at 0x64800000, L1D SRAM 48 KB at 0x64E00000, plain RAM
  zeroed at power-on. The rest of each 16 MB window reads 0 (logged under `-d unimp`).
- **Configuration registers** at 0x68800000 + 16 MB x k (MSMC1 configuration and the subsystem DRU): TI's reset
  values, R/W bits stored. The DRU is the shared DRU model (see [navss-dma](../navss-dma/model.md)).
- **Processor control** (TISCI processors 0x30-0x33, devices 30, 33, 37, 40): request, release and handover with
  one owner; SET_CONFIG with the boot vector alignment and the C7x latency-field checks; SET_CTRL acknowledged;
  GET_STATUS reports WFI (no code runs); the authenticated boot path applies a certificate's boot extension.
- **Power**: a core is on exactly while its PSC0 LPSC (74, 76, 89, 91) is enabled, by whichever path moved it.
- **Mailbox stand-in** (property `fw`): as TI's ipc_echo_test firmware, it announces `ti.ipc4.ping-pong` (13)
  and `rpmsg_chrdev` (14) and echoes messages ("ping N" gets "pong N"); as TI's vision_apps firmware it announces
  that image's endpoints; `fw=none` is a firmware without IPC (no word read). Properties `shutdown`, `suspend`,
  `echo-reply` choose the control-word answers; `crashed` and `crash-word` play a dead core.
- **Mock link** (property `mock`, a chardev): an outside program takes the C7x side of the IPC per core (messages,
  control words, guest memory access) with a framed protocol (version 2, [Mock protocol](#mock-protocol) below);
  `tests/qtest/j784s4-c7x-test.c` drives it. QEMU never waits on it.
  Migration is refused while `mock` is set unless `mock-migrate=on`.

## Mock protocol

One chardev serves all four cores; QEMU is the server, the client connects:
`-chardev socket,id=c7xm,path=/tmp/c7x.sock,server=on,wait=off -global ti-j784s4-c7x.mock=c7xm` (`wait=on` holds
the guest until a client is there; with `wait=off` a client may come and go at any time). Keep the socket local.

**Frames**, both ways, little-endian: `u32 length` (bytes after this field: 4 to 4 + 16 + 65536), `u16 type`,
`u8 core` (0-3 for C71SS0-3, 0xff for HELLO and DROPPED), `u8 0`, then the payload. Frames are handled in order,
so a MEM_DATA reply also means every earlier client frame is done. Skip unknown types by `length`.

| Type | Name | Way | Payload, in order |
|---|---|---|---|
| 1 | HELLO | QEMU -> client, on connect | `u16 version` 2, `u16 cores` 4, `u16 min_version` 1, `u16 caps` offered 0x3 |
| 1 | HELLO | client -> QEMU | `u16 version` (1 or 2), `u16 caps` wanted (0 in version 1), `u32 core mask` (bit k claims C71SSk); may be resent |
| 2 | STATE | QEMU -> client | `u32 event`, `u32 vring buffers`, `u64 resource table`, `u64 rx vring` (Linux's vring 0), `u64 tx vring` (vring 1), `u32 rx notify id`, `u32 tx notify id`, `u64 boot vector`; version 2 adds `u32 flags`, `u32 endpoints` (48 or 56 bytes) |
| 3 | NS | client -> QEMU | `u32 endpoint`, `u32 flags` (0 create, 1 destroy), name (up to 31 bytes): a name-service announcement to Linux |
| 4 | TO_C7X | QEMU -> client | `u32 src`, `u32 dst`, `u16 length`, `u16 rpmsg flags`, data: a message Linux sent on vring 1 |
| 5 | FROM_C7X | client -> QEMU | `u32 src` (the C7x endpoint), `u32 dst` (Linux's address), data (0-496 bytes): into vring 0 and kicked |
| 6 | MEM_READ | client -> QEMU | `u32 tag`, `u64 address`, `u32 length` (1-65536): guest RAM only |
| 7 | MEM_DATA | QEMU -> client | `u32 tag`, `u32 status` (0 done, 1 bad length, 2 not RAM), the data read (none for a write) |
| 8 | MEM_WRITE | client -> QEMU | `u32 tag`, `u64 address`, data (1-65536 bytes) |
| 9 | MBOX_TO_C7X | QEMU -> client | `u32 word`, `u32 reply`: a mailbox word Linux sent; `reply` is what QEMU answered (0: none) |
| 10 | MBOX_TO_A72 | client -> QEMU | `u32 word`: posted as is to the core's A72 mailbox queue |
| 11 | ERROR | QEMU -> client | `u32 code`, text |
| 12 | EPT | QEMU -> client (v2) | `u32 endpoint`, `u32 owner` (1 stand-in, 2 a client), `name[32]` NUL-padded |
| 13 | DROPPED | QEMU -> client (v2) | `u32 count` of frames dropped since the last DROPPED |

**STATE events:** 1 STARTED (TISCI turned the core on; boot vector from SET_CONFIG), 2 STOPPED, 3 SHUTDOWN
(Linux sent the shutdown control word), 4 VDEV_READY (Linux's resource table and vrings found: announce your
endpoints now), 5 ATTACHED (v2: the core was just claimed), 6 CRASHED (v2: property `crashed` set). The vring
fields are valid only with flag VDEV. **Flags** (v2): 0x1 RUNNING, 0x2 VDEV, 0x4 SILENT, 0x8 CRASHED. A boot ends at
SHUTDOWN, STOPPED or fresh vrings; the endpoints known are forgotten then.

**Capabilities** (v2): 0x1 KICKS reports every mailbox word Linux sends, vring kicks (word = notify id) included,
before the TO_C7X frames they bring; without it only control words (0xffffff00 and up) are reported. 0x2 CTRL
leaves the control words to the client: QEMU reports them with `reply` 0 and the client answers by MBOX_TO_A72
(SHUTDOWN -> 0xffffff15, ECHO_REQUEST -> 0xffffff04, SUSPEND -> 0xffffff12 or 0xffffff13), or stays silent to play
a C7x that does not answer. Without CTRL QEMU answers them as the stand-in's `fw` and `shutdown` say.

**Errors:** 1 version not spoken, 2 core not claimed, 3 message over 496 bytes, 4 1024 messages already wait for
Linux's buffers, 5 unknown type, 6 frame too short, 7 bad length (QEMU drops its input buffer), 8 the core is
crashed (NS, FROM_C7X and MBOX_TO_A72 refused until its next start or stop; memory access still works).

**Attaching, leaving, flow:**
- A version-2 client claiming a core gets STATE ATTACHED (vring fields if the core runs with vrings), one EPT per
  endpoint already announced this boot, then VDEV_READY if the vrings exist. Announce only the endpoints not yet
  there: Linux refuses a second channel with the same name and address.
- FROM_C7X and NS wait (up to 1024 per core) while Linux has no free buffer or no vrings yet; TO_C7X buffers are
  given back to Linux at once.
- When the client leaves or drops a core from its mask, the stand-in takes the core back: at once if nothing was
  announced this boot, otherwise the core is SILENT (Linux's messages dropped, nothing answered) until its next
  boot. Queued messages are dropped; a control word still owed under CTRL is answered by QEMU.
- QEMU never waits for the client: frames go through a 1 MB send queue; what does not fit is dropped and counted
  in DROPPED (version 1: logged under `-d guest_errors` only). Migration is refused while `mock` is set
  unless `mock-migrate=on` (the client reconnects at the destination).

**Example:** QEMU's HELLO is `0c 00 00 00 01 00 ff 00 02 00 04 00 01 00 03 00`; a client claiming all four cores
with KICKS and CTRL sends `0c 00 00 00 01 00 ff 00 02 00 03 00 0f 00 00 00`. A minimal echo client claims its
cores, waits for VDEV_READY, sends NS for endpoint 14 `rpmsg_chrdev`, and answers each TO_C7X by a FROM_C7X with
`src` and `dst` swapped; `tests/qtest/indep/c7x-indep-test.c` runs such a client as `python3 -I <client> <socket>
<core mask>` when `C7X_INDEP_MOCK` names it.

## How to use and test it

- `-global ti-j784s4-c7x.<property>=...` (the same for the four cores; `crashed` per core at run time).
- Source: `hw/misc/ti-j784s4-c7x.c`, its register table `hw/misc/ti-j784s4-c7x-regs.c.inc`, the processor state
  in `hw/misc/ti-dmsc-proc.c`, the mailbox hook in `hw/misc/ti-mailbox.c`; wiring in `hw/arm/ti-j784s4.c`.
- The qtests: [tests.md](tests.md); registers: [registers.md](registers.md); coverage and open readings:
  [status.md](status.md).

## Known limits

- No C7x or MMA instruction runs; TIOVX kernels need a mock client to answer them.
- No cache modes for L1D/L2, no timing of a real core, no flow control on rpmsg (replies come as soon as Linux has
  a buffer). Messages of 256 bytes or more are echoed whole, where TI's firmware is undefined.
- The silicon defaults of the L2 latency fields are not in TI's public documents.
- The firmware-side behaviours (shutdown and suspend answers, vision_apps endpoints) are our reading of TI's
  sources; [status.md](status.md) lists the hardware checks.
