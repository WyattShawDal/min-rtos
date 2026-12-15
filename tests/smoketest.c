/*
 * smoketest.c - Minimal bare-metal boot & arch_a9.S bring-up smoke test
 *
 * Links directly against rtos-core/arch_a9.S (without requiring rtos.c,
 * zynq_hw.c, or sched_fpp.c) to verify:
 *   1. Reset bring-up on CPU0 in SVC mode with VBAR pointed at _vectors
 *   2. .bss zero-initialization (__bss_start .. __bss_end)
 *   3. VFPv3-D32 hardware floating-point enabled (CPACR + FPEXC.EN)
 *   4. Zynq-7000 PERIPHBASE (0xF8F00000) & Cortex-A9 Private Timer ticking
 *   5. USR-mode entry via rtos_restore_cur(), SVC #0 round-trip via vec_svc,
 *      and task return trampoline (SYS_TASK_EXIT)
 *
 * UART selection:
 *   - QEMU xilinx-zynq-a9 with `-serial mon:stdio` uses PS UART0 (0xE0000000)
 *   - RealDigital Blackboard PS USB-UART uses PS UART1 (0xE0001000);
 *     build with UART_BASE=0xE0001000 (and on QEMU pass `-serial null -serial mon:stdio`)
 */

#include <stdint.h>
#include <stddef.h>
#include "rtos.h"

/* ---- Zynq-7000 Cadence PS UART (minimal polled TX) ---- */
#ifndef UART_BASE
#define UART_BASE   0xE0000000u   /* UART0 = 0xE0000000, UART1 = 0xE0001000 */
#endif

#define UART_CR     (*(volatile uint32_t *)(UART_BASE + 0x00u))
#define UART_SR     (*(volatile uint32_t *)(UART_BASE + 0x2Cu))
#define UART_FIFO   (*(volatile uint32_t *)(UART_BASE + 0x30u))
#define UART_SR_TXFULL  (1u << 4)
#define UART_SR_TXEMPTY (1u << 3)

/* ---- Zynq-7000 Cortex-A9 Private Timer (PERIPHBASE + 0x600) ---- */
#define PTIMER_BASE    0xF8F00600u
#define PTIMER_LOAD    (*(volatile uint32_t *)(PTIMER_BASE + 0x00u))
#define PTIMER_COUNTER (*(volatile uint32_t *)(PTIMER_BASE + 0x04u))
#define PTIMER_CONTROL (*(volatile uint32_t *)(PTIMER_BASE + 0x08u))

extern uint32_t _vectors[];
extern void rtos_restore_cur(void) __attribute__((noreturn));
extern void rtos_task_exit_trampoline(void);

/* Globals referenced by arch_a9.S */
RtosTask *rtos_cur = NULL;

/* Smoke test state */
static RtosTask  smoke_task;
static uint64_t  smoke_stack[256] __attribute__((aligned(8))); /* 2 KB USR stack */
static uint32_t  bss_canary[16];
static volatile int svc_ticks_seen = 0;

/* ---- Minimal UART output helpers ---- */
static void uart_init(void) {
    /* Ensure TX and RX are enabled without disturbing FSBL/ps7_init baud rate */
    UART_CR = (1u << 4) | (1u << 2); /* TXEN | RXEN */
}

static void uart_putc(char c) {
    if (c == '\n') {
        while (UART_SR & UART_SR_TXFULL) {}
        UART_FIFO = '\r';
    }
    while (UART_SR & UART_SR_TXFULL) {}
    UART_FIFO = (uint32_t)(uint8_t)c;
}

static void uart_puts(const char *s) {
    while (*s) {
        uart_putc(*s++);
    }
}

static void uart_puthex(uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    uart_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        uart_putc(hex[(v >> shift) & 0xFu]);
    }
}

static void uart_flush(void) {
    while ((UART_SR & UART_SR_TXEMPTY) == 0u) {}
}

static void halt(void) __attribute__((noreturn));
static void halt(void) {
    uart_flush();
    for (;;) {
        __asm__ volatile("wfi");
    }
}

static void fail(const char *msg) __attribute__((noreturn));
static void fail(const char *msg) {
    uart_puts("  [FAIL] ");
    uart_puts(msg);
    uart_puts("\n");
    halt();
}

/* ---- Fault & IRQ hooks referenced by arch_a9.S ---- */
void rtos_fault_handler(uint32_t kind, uint32_t pc, uint32_t spsr, uint32_t fsr) {
    uart_puts("\n[FAULT] kind=");
    uart_puthex(kind);
    uart_puts(" pc=");
    uart_puthex(pc);
    uart_puts(" spsr=");
    uart_puthex(spsr);
    uart_puts(" fsr=");
    uart_puthex(fsr);
    uart_puts("\n");
    halt();
}

void rtos_irq_handler(void) {
    /* Unused in this minimal boot smoke test */
}

/* ---- Minimal SVC handler exercising the arch_a9.S ABI ---- */
void rtos_svc_handler(void) {
    uint32_t num = rtos_cur->ctx.r[12];
    switch (num) {
    case SYS_TICKS:
        svc_ticks_seen = 1;
        rtos_cur->ctx.r[0] = 0xCAFEBABEu;
        break;
    case SYS_TASK_EXIT:
        if (!svc_ticks_seen) {
            fail("SYS_TASK_EXIT reached before SYS_TICKS");
        }
        uart_puts("  [PASS] USR mode -> SVC #0 (SYS_TICKS) -> return trampoline (SYS_TASK_EXIT)\n");
        uart_puts("\n=== ALL SMOKETESTS PASSED ===\n");
        halt();
    default:
        fail("Unexpected syscall number");
    }
}

/* ---- Unprivileged USR-mode task ---- */
static void smoke_usr_task(void *arg) {
    uint32_t cpsr;
    __asm__ volatile("mrs %0, cpsr" : "=r"(cpsr));

    if ((uintptr_t)arg != 0x12345678u) {
        for (;;) {} /* triggers visibly if arg passing broke */
    }
    if ((cpsr & 0x1Fu) != 0x10u) {
        for (;;) {} /* not in USR mode */
    }

    /* Exercise VFP inside USR mode too */
    volatile double u = 2.5;
    volatile double v = 4.0;
    if ((u * v) != 10.0) {
        for (;;) {}
    }

    /* Exercise SVC #0 syscall round-trip and return value propagation */
    uint32_t t = rtos_ticks();
    if (t != 0xCAFEBABEu) {
        for (;;) {}
    }

    /* Returning from task hits rtos_task_exit_trampoline -> SYS_TASK_EXIT */
}

int main(void) {
    uart_init();
    uart_puts("\n=== min-rtos Zynq-7000 (Cortex-A9) Smoketest ===\n");

    /* 1. Verify CPU0, SVC mode, and VBAR */
    uint32_t mpidr, cpsr, vbar;
    __asm__ volatile("mrc p15, 0, %0, c0, c0, 5" : "=r"(mpidr));
    __asm__ volatile("mrs %0, cpsr"              : "=r"(cpsr));
    __asm__ volatile("mrc p15, 0, %0, c12, c0, 0": "=r"(vbar));

    if ((mpidr & 3u) != 0u) {
        fail("Not running on CPU0");
    }
    if ((cpsr & 0x1Fu) != 0x13u) {
        fail("Not in SVC mode (0x13)");
    }
    if (vbar != (uint32_t)(uintptr_t)_vectors) {
        fail("VBAR does not match _vectors");
    }
    uart_puts("  [PASS] CPU0 SVC boot, VBAR=");
    uart_puthex(vbar);
    uart_puts("\n");

    /* 2. Verify .bss was zero-initialized by arch_a9.S */
    for (size_t i = 0; i < 16; ++i) {
        if (bss_canary[i] != 0u) {
            fail(".bss not zeroed");
        }
    }
    uart_puts("  [PASS] .bss zero-initialized\n");

    /* 3. Verify VFPv3-D32 hardware floating-point */
    volatile double a = 3.5;
    volatile double b = 4.0;
    volatile double c = 0.25;
    if ((a * b + c) != 14.25) {
        fail("VFPv3 arithmetic mismatch");
    }
    uart_puts("  [PASS] VFPv3-D32 floating-point enabled\n");

    /* 4. Verify Zynq PERIPHBASE and Private Timer ticking */
    uint32_t periphbase;
    __asm__ volatile("mrc p15, 4, %0, c15, c0, 0" : "=r"(periphbase));
    if (periphbase != 0xF8F00000u) {
        fail("Unexpected PERIPHBASE (expected 0xF8F00000)");
    }
    PTIMER_CONTROL = 0u;
    PTIMER_LOAD    = 0x00FFFFFFu;
    PTIMER_CONTROL = 1u; /* enable timer (no IRQ) */
    uint32_t t0 = PTIMER_COUNTER;
    for (volatile int i = 0; i < 10000; ++i) {}
    uint32_t t1 = PTIMER_COUNTER;
    PTIMER_CONTROL = 0u;
    if (t1 == t0) {
        fail("Private Timer counter did not decrement");
    }
    uart_puts("  [PASS] PERIPHBASE=0xF8F00000, Private Timer ticked (");
    uart_puthex(t0);
    uart_puts(" -> ");
    uart_puthex(t1);
    uart_puts(")\n");

    /* 5. Enter USR mode via arch_a9.S rtos_restore_cur() and test SVC #0 */
    smoke_task.ctx.r[0] = 0x12345678u;
    smoke_task.ctx.sp   = (uint32_t)(uintptr_t)&smoke_stack[256];
    smoke_task.ctx.lr   = (uint32_t)(uintptr_t)rtos_task_exit_trampoline;
    smoke_task.ctx.pc   = (uint32_t)(uintptr_t)smoke_usr_task;
    smoke_task.ctx.cpsr = 0x50u; /* USR (0x10), ARM, IRQ enabled, FIQ masked */
    rtos_cur = &smoke_task;

    rtos_restore_cur();
}
