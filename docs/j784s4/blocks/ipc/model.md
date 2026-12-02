<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Inter-processor communication: mailboxes and hardware spinlock

The J784S4's cores talk to each other through two hardware helpers in the MAIN NAVSS. The mailboxes are small
message queues: one core writes a 32-bit word into a queue and the core on the other side gets an interrupt. The
spinlock is a bank of hardware semaphores: a read takes a lock in one bus access, a write frees it. TI's J784S4
TRM (SPRUJ52), sections 7.1 (Mailbox) and 7.2 (Spinlock).

## What the model does

**Mailboxes** (`ti-mailbox`, `hw/misc/ti-mailbox.c`):
- Two modules of twelve clusters each: mailbox0 clusters 0-11 at 0x31F80000 + 0x1000 k, mailbox1 clusters 0-11 at
  0x31F90000 + 0x1000 k, 0x200 bytes each. REVISION 0x66FCA100, 4 users, 16 queues of depth 4.
- Every cluster is also reachable at its ALIAS64K view (0x4A1F800000 / 0x4A1F900000 + 0x10000 k) and its sixteen
  VIRT_ALIAS views (0x4B01F80000 / 0x4B01F90000 + 0x10000000 n + 0x1000 k): the same registers, not copies.
- Queue status is computed from the queue contents: "new message" while a queue holds a word, "not full" while it
  has room. A fifth write to a full queue is dropped.
- One interrupt line per user, a level that is the OR of the user's enabled events. Clearing a status bit whose
  event is still pending drops and raises the line (a fresh edge), and so does an EOI write while the line is high,
  so edge-triggered consumers see a second interrupt as on the chip.
- User lines go to NAVSS0_INTR_0 inputs 436 - 4k + u (mailbox0) and 484 - 4k + u (mailbox1), and to the main INTA
  event inputs; the guest routes them to the GIC or to an R5F VIM through the system firmware's RM_IRQ_SET.
- A main domain warm reset or a system reset empties every queue.
- Accesses are 32-bit only; a byte or halfword access is refused with a bus error (see Known limits).
- For a core whose code the model does not run (the C7x), a queue can be held: words stay queued, with the status
  and interrupt state the chip would show, until that core starts.

**Hardware spinlock** (`ti-k3-hwspinlock`, `hw/misc/ti-k3-hwspinlock.c`):
- NAVSS0_SPINLOCK_0 at 0x30E00000, 256 locks (`num-locks` property: 32, 64, 128 or 256). REVISION 0x66FA6100.
- Lock j at 0x800 + 4 j: a read returns the old value and takes the lock; writing 0 frees it, writing 1 does nothing.
- SYSSTATUS reports the lock count and one in-use flag per group of 32 locks; SYSCONFIG bit 1 is a soft reset.
- The sixteen VIRT_ALIAS views (0x4B00E00000 + 0x10000000 n) act on the same 256 locks.
- The locks are lost when the spinlock's power domain (LPSC) is switched off, and on a main warm or system reset.

**Guest software:** TI's Linux `omap-mailbox` and `omap_hwspinlock` drivers probe and run; the A72 to MAIN R5F
mailbox link used by TI's Ethernet firmware passes its messages.

## How to use and test it

- Created by the SoC (`hw/arm/ti-j784s4.c`) on every machine of the family; no option to set.
- Tests: [tests.md](tests.md) (the qtests `j784s4-ipc-test`, `j784s4-ipc-intr-behav-test`,
  `j784s4-spinlock-lpsc-test` and the independent `ipc-indep-test`).
- Registers: [registers.md](registers.md). Coverage and open readings: [status.md](status.md).

## Known limits

- The isolation a hypervisor gets from the VIRT_ALIAS views (NAVSS firewalls) is not modelled: every view reaches
  every queue and lock.
- A raw-status bit set by a write of 1 stays set until cleared; on the chip it lasts only a couple of cycles.
- Byte and halfword accesses end in a bus error; TI says partial writes are ignored and does not describe a bus
  error.
- Open readings on a board (a VIRT_ALIAS view sharing the locks, the re-fire after an acknowledge): in
  [status.md](status.md).
