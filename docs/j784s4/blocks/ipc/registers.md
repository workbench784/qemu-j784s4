<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# ipc: registers

The registers of this block that the model holds, from TI's J784S4 TRM (SPRUJ52): 22 rows.
Offsets are from the instance base; resets and access as TI gives them.

| Instance (base) | Register | Offset | Access | Reset | Fields |
|---|---|---|---|---|---|
| NAVSS0_MAILBOX1_0 | REVISION | 0x000 | R | 66FCA100h | SCHEME; BU; FUNCTION; RTL_VER; MAJOR_REV; CUSTOM; MINOR_REV |
| NAVSS0_MAILBOX1_0 | SYSCONFIG | 0x010 | R/W | 0h | SOFT_RESET 0 |
| NAVSS0_MAILBOX1_0 | MESSAGE_j | 0x040 + 4j, j 0-15 | R/W | 0h | MESSAGE_VALUE 31:0 |
| NAVSS0_MAILBOX1_0 | FIFO_STATUS_j | 0x080 + 4j | R | 0h | FIFO_FULL 0 |
| NAVSS0_MAILBOX1_0 | MSG_STATUS_j | 0x0C0 + 4j | R | 0h | NUM_MESSAGES 2:0 |
| NAVSS0_MAILBOX1_0 | USERS_IRQ_STATUS_RAW_u | 0x100 + 0x10·u, u 0-3 | R/W1S | AAAAAAAAh |  |
| NAVSS0_MAILBOX1_0 | USERS_IRQ_STATUS_CLR_u | 0x104 + 0x10·u | R/W1C | 0h |  |
| NAVSS0_MAILBOX1_0 | USERS_IRQ_ENABLE_SET_u | 0x108 + 0x10·u | R/W1S | 0h |  |
| NAVSS0_MAILBOX1_0 | USERS_IRQ_ENABLE_CLR_u | 0x10C + 0x10·u | R/W1C | 0h |  |
| NAVSS0_MAILBOX1_0 | IRQ_EOI | 0x140 | W | 0h |  |
|  | REVISION | 0x000 | R | 66FCA100h | SCHEME 31:30; BU 29:28; FUNCTION 27:16; RTL_VER 15:11; MAJOR_REV 10:8; CUSTOM 7:6; MINOR_REV 5:0 |
|  | MESSAGE_y | 0x040 + 4y (y 0-15) | R/W | 0h | MESSAGE_VALUE 31:0 |
|  | FIFO_STATUS_y | 0x080 + 4y | R | 0h | FIFO_FULL 0 |
|  | MSG_STATUS_y | 0x0C0 + 4y | R | 0h | NUM_MESSAGES 2:0 |
|  | IRQ_STATUS_RAW_j | 0x100 + 0x10 j (j 0-3) | R/W | AAAAAAAAh |  |
|  | IRQ_STATUS_CLR_j | 0x104 + 0x10 j | R/W | 0h |  |
|  | IRQ_ENABLE_SET_j | 0x108 + 0x10 j | R/W | 0h |  |
|  | IRQ_ENABLE_CLR_j | 0x10C + 0x10 j | R/W | 0h |  |
|  | REVISION | 0x000 | R | 66FA6100h | SCHEME 1; BU 2; FUNCTION 6FAh; RTL_VER Ch; MAJOR_REV 1; CUSTOM 0; MINOR_REV 0 |
|  | SYSCONFIG | 0x010 | R/W | 0h | SOFT_RESET 1 |
|  | SYSTATUS | 0x014 | R | 08000000h | NUM_LOCKS 31:24 |
|  | LOCK_REG_y | 0x800 + 4y (y 0-255) | R/W | 0h | TAKEN 0 |
