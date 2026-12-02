/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * R5F "agent" for tests/qtest/indep/r5f-indep-test.c (test-writer's own code,
 * written from TI's documents only).
 *
 * The VIM and RAT of an R5F are private to that core (TRM SPRUJ52E Table 6-27
 * and Table 6-72 footnotes: "only accessible by its associated R5F core; it is
 * not accessible by any other SoC master"), so a qtest cannot reach them from
 * the A72's address space.  This small ARM-mode program runs on the R5F core
 * under TCG and performs loads and stores in the R5F's own memory view on
 * command from the test, through a mailbox in DDR that both sides see.
 *
 * Layout at the boot vector (TRM 6.3.2.9: the 32 bytes of exception vectors at
 * R5F address 0 are remapped to the boot vector when no TCM is at 0).  Only 32
 * bytes are remapped, so every vector that is used loads an absolute address
 * from inside those 32 bytes; the slots of vectors never taken here (undef,
 * SVC, prefetch abort, reserved) hold the absolute addresses, patched by the
 * test as base + offset (offsets in r5f-indep-test.c, AGENT_OFF_*).
 *
 * Build (not part of QEMU's build; the words are in r5f-indep-test.c):
 *   clang --target=armv7r-none-eabi -mcpu=cortex-r5 -c r5f-agent.S -o a.o
 * then take .text and the symbol offsets, applying the two bl relocations.
 *
 * Mailbox (r4), offsets in bytes:
 *   0x00 CMD   0x04 ADDR  0x08 VAL   0x0c RES   0x10 RES2  0x14 ALIVE
 *   0x18 DONE  0x1c VAL2  0x20 IRQ_COUNT 0x24 IRQ_VEC 0x28 IRQ_ACT
 *   0x2c IRQ_PRI (PRIIRQ read in the handler, after IRQVEC)
 *   0x30 VIMBASE 0x34 ABT_COUNT 0x38 ABT_DFSR 0x3c ABT_DFAR
 *   0x40 FIQ_COUNT 0x44 FIQ_VEC 0x48 FIQ_ACT 0x4c IRQ_ACT_AFTER
 *   0x50 BOOT_PC 0x54 BOOT_CPSR 0x58 SCTLR 0x5c MPIDR 0x60 ATCMRR 0x64 BTCMRR
 *   0x68 ABT_LR 0x6c VIC_COUNT 0x70 VIC_ACT (ACTIRQ on entry, no IRQVEC
 *   read) 0x74 VIC_ACT_AFTER 0x78 VIC_PRI (PRIIRQ on entry)
 * Commands: 1 ldr, 2 str, 3 cpsie i, 4 cpsid i, 5 cpsie f, 6 cpsid f,
 *   7 ldrd, 8 strd, 9 re-read CP15 (SCTLR, MPIDR, TCM region regs), 10 wfi,
 *   11 ldrh, 12 ldrb, 13 SCTLR.VE=1 (IRQ vector from the VIC port),
 *   14 SCTLR.VE=0.
 */
    .syntax unified
    .arm
    .text
    .global agent_start
agent_start:
v_reset:    ldr pc, [pc, #-4]       @ 0x00 -> lit_reset (0x04)
lit_reset:  .word 0                 @ 0x04 (undef slot): base + reset
lit_fiq:    .word 0                 @ 0x08 (svc slot): base + fiq_handler
lit_dabt:   .word 0                 @ 0x0c (pabort slot): base + dabt_handler
v_dabt:     ldr pc, [pc, #-12]      @ 0x10 -> lit_dabt (0x0c)
lit_irq:    .word 0                 @ 0x14 (reserved slot): base + irq_handler
v_irq:      ldr pc, [pc, #-12]      @ 0x18 -> lit_irq (0x14)
v_fiq:      ldr pc, [pc, #-28]      @ 0x1c -> lit_fiq (0x08)
mbox_ptr:   .word 0                 @ 0x20: mailbox address

    .global reset
reset:
    sub     r0, pc, #8              @ where this instruction runs
    ldr     r4, mbox_ptr
    str     r0, [r4, #0x50]
    mrs     r0, cpsr
    str     r0, [r4, #0x54]
    cps     #0x12                   @ IRQ mode stack
    add     sp, r4, #0x800
    cps     #0x11                   @ FIQ mode stack
    add     sp, r4, #0x900
    cps     #0x17                   @ abort mode stack
    add     sp, r4, #0xa00
    cps     #0x13                   @ back to SVC
    add     sp, r4, #0xb00
    bl      read_cp15
    ldr     r0, =0x5a5a0001
    str     r0, [r4, #0x14]
loop:
    ldr     r1, [r4, #0x00]
    cmp     r1, #0
    beq     loop
    ldr     r2, [r4, #0x04]
    ldr     r3, [r4, #0x08]
    cmp     r1, #1
    beq     c_ldr
    cmp     r1, #2
    beq     c_str
    cmp     r1, #3
    beq     c_cpsie_i
    cmp     r1, #4
    beq     c_cpsid_i
    cmp     r1, #5
    beq     c_cpsie_f
    cmp     r1, #6
    beq     c_cpsid_f
    cmp     r1, #7
    beq     c_ldrd
    cmp     r1, #8
    beq     c_strd
    cmp     r1, #9
    beq     c_cp15
    cmp     r1, #10
    beq     c_wfi
    cmp     r1, #11
    beq     c_ldrh
    cmp     r1, #12
    beq     c_ldrb
    cmp     r1, #13
    beq     c_ve_on
    cmp     r1, #14
    beq     c_ve_off
    b       done
c_ldr:
    ldr     r3, [r2]
    str     r3, [r4, #0x0c]
    b       done
c_str:
    str     r3, [r2]
    dsb
    b       done
c_cpsie_i:
    cpsie   i
    b       done
c_cpsid_i:
    cpsid   i
    b       done
c_cpsie_f:
    cpsie   f
    b       done
c_cpsid_f:
    cpsid   f
    b       done
c_ldrd:
    ldrd    r6, r7, [r2]
    str     r6, [r4, #0x0c]
    str     r7, [r4, #0x10]
    b       done
c_strd:
    ldr     r7, [r4, #0x1c]
    mov     r6, r3
    strd    r6, r7, [r2]
    dsb
    b       done
c_cp15:
    bl      read_cp15
    b       done
c_wfi:
    dsb
    wfi
    b       done
c_ldrh:
    ldrh    r3, [r2]
    str     r3, [r4, #0x0c]
    b       done
c_ldrb:
    ldrb    r3, [r2]
    str     r3, [r4, #0x0c]
    b       done
c_ve_on:
    mrc     p15, 0, r0, c1, c0, 0
    orr     r0, r0, #0x01000000     @ SCTLR.VE
    mcr     p15, 0, r0, c1, c0, 0
    isb
    b       done
c_ve_off:
    mrc     p15, 0, r0, c1, c0, 0
    bic     r0, r0, #0x01000000
    mcr     p15, 0, r0, c1, c0, 0
    isb
    b       done
done:
    ldr     r0, [r4, #0x18]
    add     r0, r0, #1
    str     r0, [r4, #0x18]
    mov     r1, #0
    str     r1, [r4, #0x00]
    b       loop

read_cp15:
    mrc     p15, 0, r0, c1, c0, 0   @ SCTLR
    str     r0, [r4, #0x58]
    mrc     p15, 0, r0, c0, c0, 5   @ MPIDR
    str     r0, [r4, #0x5c]
    mrc     p15, 0, r0, c9, c1, 1   @ ATCM region register
    str     r0, [r4, #0x60]
    mrc     p15, 0, r0, c9, c1, 0   @ BTCM region register
    str     r0, [r4, #0x64]
    bx      lr

    .global irq_handler
irq_handler:                        @ TRM 6.3.2.6.9.2, servicing IRQ via MMR
    push    {r0-r3, r12, lr}
    ldr     r0, mbox_ptr
    ldr     r1, [r0, #0x30]         @ VIM base
    ldr     r2, [r1, #0x18]         @ IRQVEC read: acknowledge
    str     r2, [r0, #0x24]
    ldr     r3, [r1, #0x20]         @ ACTIRQ
    str     r3, [r0, #0x28]
    ldr     r2, [r1, #0x08]         @ PRIIRQ while active
    str     r2, [r0, #0x2c]
    ldr     r2, [r0, #0x20]
    add     r2, r2, #1
    str     r2, [r0, #0x20]
    ubfx    r3, r3, #0, #10         @ NUM
    lsr     r12, r3, #5             @ group
    and     r3, r3, #31
    mov     r2, #1
    lsl     r2, r2, r3
    add     r12, r1, r12, lsl #5
    str     r2, [r12, #0x404]       @ STS_j W1C: clear the raw status
    str     r2, [r1, #0x18]         @ write IRQVEC: end of interrupt
    ldr     r3, [r1, #0x20]
    str     r3, [r0, #0x4c]         @ ACTIRQ after the write
    dsb
    pop     {r0-r3, r12, lr}
    subs    pc, lr, #4

    .global fiq_handler
fiq_handler:                        @ TRM 6.3.2.6.9.4, servicing FIQ
    push    {r0-r3, r12, lr}
    ldr     r0, mbox_ptr
    ldr     r1, [r0, #0x30]
    ldr     r2, [r1, #0x1c]         @ FIQVEC read
    str     r2, [r0, #0x44]
    ldr     r3, [r1, #0x24]         @ ACTFIQ
    str     r3, [r0, #0x48]
    ldr     r2, [r0, #0x40]
    add     r2, r2, #1
    str     r2, [r0, #0x40]
    ubfx    r3, r3, #0, #10
    lsr     r12, r3, #5
    and     r3, r3, #31
    mov     r2, #1
    lsl     r2, r2, r3
    add     r12, r1, r12, lsl #5
    str     r2, [r12, #0x404]
    str     r2, [r1, #0x1c]         @ write FIQVEC
    dsb
    pop     {r0-r3, r12, lr}
    subs    pc, lr, #4

    .global dabt_handler
dabt_handler:
    push    {r0-r1}
    ldr     r0, mbox_ptr
    ldr     r1, [r0, #0x34]
    add     r1, r1, #1
    str     r1, [r0, #0x34]
    mrc     p15, 0, r1, c5, c0, 0   @ DFSR
    str     r1, [r0, #0x38]
    mrc     p15, 0, r1, c6, c0, 0   @ DFAR
    str     r1, [r0, #0x3c]
    str     lr, [r0, #0x68]
    pop     {r0-r1}
    subs    pc, lr, #4              @ skip the faulting instruction

    .global vic_handler
vic_handler:                        @ TRM 6.3.2.6.9.1, IRQ through the VIC port
    push    {r0-r3, r12, lr}        @ entered at the VIM's vector address
    ldr     r0, mbox_ptr
    ldr     r1, [r0, #0x30]         @ VIM base
    ldr     r3, [r1, #0x20]         @ ACTIRQ, loaded by the handshake
    str     r3, [r0, #0x70]
    ldr     r2, [r1, #0x08]         @ PRIIRQ on entry
    str     r2, [r0, #0x78]
    ldr     r2, [r0, #0x6c]
    add     r2, r2, #1
    str     r2, [r0, #0x6c]
    ubfx    r3, r3, #0, #10         @ NUM
    lsr     r12, r3, #5
    and     r3, r3, #31
    mov     r2, #1
    lsl     r2, r2, r3
    add     r12, r1, r12, lsl #5
    str     r2, [r12, #0x404]       @ STS_j W1C
    str     r2, [r1, #0x18]         @ write IRQVEC: end of interrupt
    ldr     r3, [r1, #0x20]
    str     r3, [r0, #0x74]
    dsb
    pop     {r0-r3, r12, lr}
    subs    pc, lr, #4
    .ltorg
    .global agent_end
agent_end:
