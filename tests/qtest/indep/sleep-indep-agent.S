/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * A72 "agent" for tests/qtest/indep/sleep-indep-test.c (test-writer's own
 * code, written from TI's documents only).
 *
 * PSCI is a call a CPU makes (SMC), so a qtest cannot issue it from outside.
 * This small AArch64 program runs on the A72 cores under TCG (given to QEMU
 * as -kernel, an arm64 Image; further cores enter it at "resume" by PSCI
 * CPU_ON), and makes one call per command from the test through a mailbox in
 * DDR that both sides see.  Each core has its own mailbox at
 * 0x90000000 + 0x100 * n, n = MPIDR Aff0 | Aff1 << 2 (dts cpu-map: cluster0
 * cpu0-3 reg 0x000-0x003, cluster1 cpu4-7 reg 0x100-0x103).
 *
 * Mailbox, offsets in bytes:
 *   0x00 CMD (sequence number, the test bumps it)   0x04 DONE (= CMD when done)
 *   0x08 FID/x0   0x10 x1   0x18 x2   0x20 x3
 *   0x28 KIND: 0 smc, 1 hvc, 2 wfi,
 *        3 set up the GIC for this core the way Linux's irq-gic-v3 does
 *          (gic_dist_init, gic_enable_redist, gic_cpu_config, gic_cpu_sys_reg_
 *          init): GICD_CTLR = ARE_NS | G1A | G1, GICR_WAKER awake, all SGIs
 *          and PPIs group 1 at priority 0xa0, GICR_ISENABLER0 = x1, ICC_SRE,
 *          ICC_PMR 0xf0, ICC_IGRPEN1 1 (dts gic500: GICD 0x01800000, GICR
 *          0x01900000, 0x20000 per core); RESULT = GICR_ISENABLER0 read back,
 *          AUX = GICR_TYPER[63:32] (the frame's affinity),
 *        4 start the EL1 physical timer (dts armv8-timer cntpnsirq, PPI 14 =
 *          INTID 30): CNTP_TVAL = x1, CNTP_CTL = 1; RESULT = CNTP_CVAL, AUX =
 *          CNTFRQ,
 *        5 acknowledge: RESULT = ICC_IAR1_EL1, the timer is stopped, then
 *          ICC_EOIR1_EL1 (not for a spurious id),
 *        6 send an SGI: ICC_SGI1R_EL1 = x1,
 *        7 RESULT = GICR_ISPENDR0 of this core, 8 RESULT = CNTPCT_EL0
 *   0x30 RESULT (x0 after the call; 0xdead if an exception was taken)
 *   0x38 RESUME_CTX (x0 at the resume entry, low 32 bits)   0x3c RESUME_COUNT
 *   0x40 EL (CurrentEL at entry)   0x44 ALIVE   0x50 EXC_COUNT   0x54 EXC_ESR
 *   0x58 BASE (the address the image runs at; the resume entry is BASE+0x48)
 *   0x60, 0x68: CNTPCT_EL0 just before and just after the smc/hvc/wfi
 *   0x70 AUX   0x78 MPIDR_EL1
 * Interrupts are never taken (DAIF stays masked as the arm64 boot protocol
 * hands over); a pending one only ends a WFI, and kind 5 acknowledges it.
 *
 * Build (not part of QEMU's build; the words are in sleep-indep-test.c):
 *   aarch64-linux-gnu-gcc -c -march=armv8-a sleep-indep-agent.S -o a.o
 *   aarch64-linux-gnu-objcopy -O binary -j .text a.o a.bin
 * The test places the words before the padding at 0 (main_end), sixteen
 * "b exc" at 0x800 + 0x80 * n (the vector table) and the words of exc at
 * 0x1000.
 */
    .text
    /* x19 = this core's mailbox, x23 = its index; uses x0-x2 */
    .macro  mbox
    mrs     x0, mpidr_el1
    and     x1, x0, #3
    ubfx    x2, x0, #8, #1
    orr     x23, x1, x2, lsl #2
    movz    x19, #0x9000, lsl #16
    add     x19, x19, x23, lsl #8
    .endm
    /* _start stays a local symbol: "adr x20, _start" must be resolved here */
_start:
    b       1f
    .word   0
    .quad   0x80000          /* text_offset */
    .quad   0x1000           /* image_size */
    .quad   0x2              /* flags: 4K pages, LE */
    .quad   0, 0, 0
    .ascii  "ARM\x64"
    .word   0
1:  mov     x21, #0          /* 0: first entry */
    b       common
resume:
    mov     x21, #1
    mov     x22, x0
common:
    adr     x20, _start
    mbox
    str     x0, [x19, #0x78]
    mrs     x0, CurrentEL
    lsr     x0, x0, #2
    str     w0, [x19, #0x40]
    mov     x24, x0
    adr     x1, vectors
    cmp     x0, #3
    b.ne    2f
    msr     vbar_el3, x1
    b       4f
2:  cmp     x0, #2
    b.ne    3f
    msr     vbar_el2, x1
    b       4f
3:  msr     vbar_el1, x1
4:  isb
    str     x20, [x19, #0x58]
    cbz     x21, 5f
    str     w22, [x19, #0x38]
    ldr     w1, [x19, #0x3c]
    add     w1, w1, #1
    str     w1, [x19, #0x3c]
    ldr     w0, [x19, #0]
    str     w0, [x19, #4]
5:  mov     w0, #1
    str     w0, [x19, #0x44]
loop:
    ldr     w0, [x19, #0]
    ldr     w1, [x19, #4]
    cmp     w0, w1
    b.eq    loop
    ldr     x0, [x19, #0x08]
    ldr     x1, [x19, #0x10]
    ldr     x2, [x19, #0x18]
    ldr     x3, [x19, #0x20]
    ldr     w4, [x19, #0x28]
    mrs     x5, cntpct_el0
    str     x5, [x19, #0x60]
    cbnz    w4, 6f
    smc     #0
    b       8f
6:  cmp     w4, #1
    b.ne    7f
    hvc     #0
    b       8f
7:  cmp     w4, #2
    b.ne    k3
    wfi
    mov     x0, #0
8:  mrs     x5, cntpct_el0
    str     x5, [x19, #0x68]
9:  str     x0, [x19, #0x30]
    ldr     w0, [x19, #0]
    str     w0, [x19, #4]
    b       loop

k3: cmp     w4, #3
    b.ne    k4
    movz    x5, #0x180, lsl #16         /* GICD */
    mov     w0, #0x13
    str     w0, [x5]
    movz    x5, #0x190, lsl #16         /* GICR frame of this core */
    add     x5, x5, x23, lsl #17
    ldr     w0, [x5, #0xc]              /* GICR_TYPER[63:32] */
    str     x0, [x19, #0x70]
    ldr     w0, [x5, #0x14]             /* GICR_WAKER */
    bic     w0, w0, #2
    str     w0, [x5, #0x14]
    mov     w6, #0x10000
1:  ldr     w0, [x5, #0x14]
    tbz     w0, #2, 2f
    subs    w6, w6, #1
    b.ne    1b
2:  add     x5, x5, #0x10000            /* SGI_base */
    mov     w0, #-1
    str     w0, [x5, #0x180]            /* ICENABLER0 */
    str     w0, [x5, #0x280]            /* ICPENDR0 */
    str     w0, [x5, #0x380]            /* ICACTIVER0 */
    str     w0, [x5, #0x80]             /* IGROUPR0 */
    movz    w0, #0xa0a0
    movk    w0, #0xa0a0, lsl #16
    add     x6, x5, #0x400              /* IPRIORITYR0-7 */
    mov     w7, #8
3:  str     w0, [x6], #4
    subs    w7, w7, #1
    b.ne    3b
    str     w1, [x5, #0x100]            /* ISENABLER0 */
    cmp     x24, #3
    b.ne    4f
    mrs     x0, S3_6_C12_C12_5          /* ICC_SRE_EL3 */
    orr     x0, x0, #0xf
    msr     S3_6_C12_C12_5, x0
    b       6f
4:  cmp     x24, #2
    b.ne    5f
    mrs     x0, S3_4_C12_C9_5           /* ICC_SRE_EL2 */
    orr     x0, x0, #0xf
    msr     S3_4_C12_C9_5, x0
    b       6f
5:  mrs     x0, S3_0_C12_C12_5          /* ICC_SRE_EL1 */
    orr     x0, x0, #7
    msr     S3_0_C12_C12_5, x0
6:  isb
    mov     x0, #0xf0
    msr     S3_0_C4_C6_0, x0            /* ICC_PMR_EL1 */
    msr     S3_0_C12_C12_3, xzr         /* ICC_BPR1_EL1 */
    msr     S3_0_C12_C12_4, xzr         /* ICC_CTLR_EL1 */
    mov     x0, #1
    msr     S3_0_C12_C12_7, x0          /* ICC_IGRPEN1_EL1 */
    isb
    ldr     w0, [x5, #0x100]
    b       9b

k4: cmp     w4, #4
    b.ne    k5
    msr     cntp_tval_el0, x1
    mov     x0, #1
    msr     cntp_ctl_el0, x0
    isb
    mrs     x0, cntfrq_el0
    str     x0, [x19, #0x70]
    mrs     x0, cntp_cval_el0
    b       9b

k5: cmp     w4, #5
    b.ne    k6
    mrs     x5, S3_0_C12_C12_0          /* ICC_IAR1_EL1 */
    msr     cntp_ctl_el0, xzr
    isb
    and     x0, x5, #0xffffff
    cmp     x0, #1020
    b.hs    1f
    msr     S3_0_C12_C12_1, x5          /* ICC_EOIR1_EL1 */
    isb
1:  mov     x0, x5
    b       9b

k6: cmp     w4, #6
    b.ne    k7
    msr     S3_0_C12_C11_5, x1          /* ICC_SGI1R_EL1 */
    isb
    mov     x0, #0
    b       9b

k7: cmp     w4, #7
    b.ne    k8
    movz    x5, #0x191, lsl #16         /* SGI_base of this core */
    add     x5, x5, x23, lsl #17
    ldr     w0, [x5, #0x200]            /* GICR_ISPENDR0 */
    b       9b

k8: mrs     x0, cntpct_el0
    b       9b
main_end:
    .balign 0x800
vectors:
    .rept 16
    b       exc
    .balign 0x80
    .endr
exc:
    mbox
    ldr     w1, [x19, #0x50]
    add     w1, w1, #1
    str     w1, [x19, #0x50]
    mrs     x0, CurrentEL
    lsr     x0, x0, #2
    cmp     x0, #3
    b.ne    1f
    mrs     x1, esr_el3
    b       3f
1:  cmp     x0, #2
    b.ne    2f
    mrs     x1, esr_el2
    b       3f
2:  mrs     x1, esr_el1
3:  str     w1, [x19, #0x54]
    movz    x0, #0xdead
    str     x0, [x19, #0x30]
    ldr     w0, [x19, #0]
    str     w0, [x19, #4]
    b       loop
exc_end:
