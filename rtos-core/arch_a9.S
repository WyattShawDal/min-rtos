/*
 * arch_a9.S - ARM Cortex-A9 (ARMv7-A) boot, vectors, and context switch
 *
 * Assumptions:
 *   - DDR and clocks are already initialized (FSBL / JTAG ps7_init / QEMU).
 *   - Tasks run in USR mode (0x10); kernel & ISRs run in SVC mode (0x13)
 *     with IRQs masked.
 *   - RtosContext sits at offset 0 of RtosTask (see rtos.h):
 *       +0..48  r0-r12
 *       +52     sp_usr
 *       +56     lr_usr
 *       +60     pc
 *       +64     cpsr
 *       +68     fpscr
 *       +72     d0-d31 (VFPv3/NEON, 8-byte aligned)
 */

.syntax unified
.arch armv7-a
.fpu vfpv3
.arm

.extern rtos_cur
.extern rtos_svc_handler
.extern rtos_irq_handler
.extern main
.extern __bss_start
.extern __bss_end

/* ---- Exception Vector Table (place at 0x0 or any 32-byte aligned VBAR) ---- */
.section .vectors, "ax"
.balign 32
.global _vectors
_vectors:
    ldr pc, =_start
    ldr pc, =vec_undef
    ldr pc, =vec_svc
    ldr pc, =vec_pabt
    ldr pc, =vec_dabt
    b   .                       /* reserved */
    ldr pc, =vec_irq
    ldr pc, =vec_fiq
.ltorg

/* ---- Save interrupted USR context into rtos_cur->ctx ---- */
.macro SAVE_CTX
    push   {r0, r1}             /* stash user r0, r1 on current mode stack */
    ldr    r0, =rtos_cur
    ldr    r0, [r0]             /* r0 = &rtos_cur->ctx */
    add    r1, r0, #8           /* &ctx.r[2] */
    stmia  r1, {r2-r12}         /* save r2..r12 */
    pop    {r2, r3}             /* recover original user r0, r1 */
    stmia  r0, {r2, r3}         /* save r0, r1 */
    add    r1, r0, #52          /* &ctx.sp */
    stmia  r1, {sp, lr}^        /* save USR sp & lr (no writeback) */
    add    r1, r0, #60          /* &ctx.pc */
    str    lr, [r1], #4         /* save pc */
    mrs    r2, spsr
    str    r2, [r1], #4         /* save cpsr */
    vmrs   r2, fpscr
    str    r2, [r1], #4         /* save fpscr -> r1 is now +72 (8B aligned) */
    vstmia r1!, {d0-d15}        /* save VFPv3/NEON d0..d15 */
    vstmia r1!, {d16-d31}       /* save VFPv3/NEON d16..d31 */
.endm

/* ---- Reset & CPU0 Bring-Up ---- */
.section .text
.global _start
_start:
    cpsid  if, #0x13            /* mask IRQ/FIQ, enter SVC mode */

    /* Park CPU1 (MPIDR[1:0] != 0) */
    mrc    p15, 0, r0, c0, c0, 5
    ands   r0, r0, #3
    bne    cpu_park

    /* Use low vectors (SCTLR.V = 0) and point VBAR at _vectors */
    mrc    p15, 0, r0, c1, c0, 0
    bic    r0, r0, #(1 << 13)
    mcr    p15, 0, r0, c1, c0, 0
    ldr    r0, =_vectors
    mcr    p15, 0, r0, c12, c0, 0
    isb

    /* Enable VFPv3-D32 / NEON for PL1 and PL0 (USR) */
    mrc    p15, 0, r0, c1, c0, 2
    orr    r0, r0, #(0xF << 20) /* CP10 & CP11 full access */
    mcr    p15, 0, r0, c1, c0, 2
    isb
    mov    r0, #(1 << 30)       /* FPEXC.EN = 1 */
    vmsr   fpexc, r0

    /* Initialize per-mode stacks (IRQs/FIQs stay masked) */
    cps    #0x12                /* IRQ */
    ldr    sp, =_irq_stack_top
    cps    #0x17                /* ABT */
    ldr    sp, =_exc_stack_top
    cps    #0x1B                /* UND */
    ldr    sp, =_exc_stack_top
    cps    #0x11                /* FIQ */
    ldr    sp, =_exc_stack_top
    cps    #0x13                /* SVC */
    ldr    sp, =_svc_stack_top

    /* Zero .bss */
    ldr    r0, =__bss_start
    ldr    r1, =__bss_end
    mov    r2, #0
1:  cmp    r0, r1
    strlo  r2, [r0], #4
    blo    1b

    bl     main
cpu_park:
    wfe
    b      cpu_park

/* ---- SVC & IRQ Entry ---- */
vec_svc:
    SAVE_CTX
    ldr    sp, =_svc_stack_top
    bl     rtos_svc_handler
    b      rtos_restore_cur

vec_irq:
    sub    lr, lr, #4           /* ARM IRQ lr points to next_insn + 4 */
    SAVE_CTX
    cps    #0x13                /* handle IRQ in SVC mode (IRQs still masked) */
    ldr    sp, =_svc_stack_top
    bl     rtos_irq_handler
    b      rtos_restore_cur

/* ---- Restore rtos_cur->ctx and atomically return to USR mode ---- */
.global rtos_restore_cur
rtos_restore_cur:
    ldr    r0, =rtos_cur
    ldr    r0, [r0]             /* r0 = &rtos_cur->ctx */
    add    r1, r0, #72          /* &ctx.d[0] */
    vldmia r1!, {d0-d15}
    vldmia r1!, {d16-d31}
    ldr    r2, [r0, #68]        /* ctx.fpscr */
    vmsr   fpscr, r2
    ldr    r2, [r0, #64]        /* ctx.cpsr */
    msr    spsr_cxsf, r2
    ldr    lr, [r0, #60]        /* ctx.pc -> lr_svc */
    add    r1, r0, #52          /* &ctx.sp */
    ldmia  r1, {sp, lr}^        /* restore USR sp & lr */
    nop                         /* ARMv7-A: no banked reg access right after ldm^ */
    ldmia  r0, {r0-r12}         /* restore r0..r12 */
    movs   pc, lr               /* pc = lr_svc, cpsr = spsr_svc -> back to USR */

/* ---- Default task return trampoline (loaded into initial ctx.lr) ---- */
.global rtos_task_exit_trampoline
rtos_task_exit_trampoline:
    mov    r12, #4              /* SYS_TASK_EXIT */
    svc    #0
    b      .

/* ---- Fault Traps (r0=kind, r1=pc, r2=spsr, r3=fsr) ---- */
vec_undef:
    mov    r0, #0
    mov    r3, #0
    b      fault_common
vec_pabt:
    mov    r0, #1
    mrc    p15, 0, r3, c5, c0, 1 /* IFSR */
    b      fault_common
vec_dabt:
    mov    r0, #2
    mrc    p15, 0, r3, c5, c0, 0 /* DFSR */
    b      fault_common
vec_fiq:
    mov    r0, #3
    mov    r3, #0
fault_common:
    mov    r1, lr
    mrs    r2, spsr
    bl     rtos_fault_handler
    b      .

.weak rtos_fault_handler
rtos_fault_handler:
    b      .

/* ---- Kernel Mode Stacks (8-byte aligned in .bss) ---- */
.section .bss.stacks, "aw", %nobits
.balign 8
    .space 256
_irq_stack_top:
.balign 8
    .space 512
_exc_stack_top:
.balign 8
    .space 4096
_svc_stack_top:
