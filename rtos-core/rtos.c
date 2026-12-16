/**
 * file: rtos.c
 * author: Wyatt Shaw
 * date: 2026-12-15
 * info: This file contains the 6 core functions for scheduling of the RTOS kernel
 */
#include "rtos.h"
#include "string.h"

/* Externs from asm */
extern void rtos_restore_cur(void) __attribute__((noreturn));
extern void rtos_task_exit_trampoline(void);

/* Globals */
RtosTask *rtos_cur = NULL;
RtosTask rtos_tasks[RTOS_MAX_TASKS];
RtosQueue rtos_queues[RTOS_MAX_QUEUES];
static volatile uint32_t rtos_tick;
static uint8_t idle_stack[256] __attribute__((aligned(8)));
static void idle_task(void* arg);

/* Internals */
static int task_create_raw(const RtosTaskCfg* cfg){
    if (!cfg || cfg->fn == NULL ||cfg->stack == NULL || cfg->stack_bytes < 64 || 
        cfg->prio >= RTOS_NUM_PRIOS) 
    return RTOS_ERR_INVAL;

    for(size_t i = 0; i < RTOS_MAX_TASKS; ++i){
        RtosTask *cur = &rtos_tasks[i];
        if (cur->state == TASK_FREE)
        {
            memset(cur,0, sizeof(RtosTask));
            cur->id = (uint8_t)i;
            cur->prio = cfg->prio;
            cur->name = cfg->name;
            // priority is idle, slice cfg is 0, else use slice cfg if it is defined
            cur->slice_cfg = (cfg->prio == 0) ? 0 : (cfg->slice_cfg ? cfg->slice_cfg : RTOS_RR_TICKS);

            cur->ctx.r[0] = (uint32_t)(uintptr_t)cfg->arg;
            cur->ctx.sp = ((uintptr_t)cfg->stack + cfg->stack_bytes) & ~(uintptr_t)7u;
            cur->ctx.lr = (uint32_t)(uintptr_t)rtos_task_exit_trampoline;
            uintptr_t fn = (uintptr_t)cfg->fn;
            cur->ctx.pc   = (uint32_t)(fn & ~(uintptr_t)1u);
            cur->ctx.cpsr = 0x50u | ((fn & 1u) ? 0x20u : 0u);

            sched_ready(cur);
            return cur->id;
        }
    } return RTOS_ERR_NOMEM;
}

/* ---- Boot-time / Kernel setup API (called in SVC mode before rtos_start) ---- */
void rtos_init(void) {


void rtos_start(void) {

}

int  rtos_k_task_create(const RtosTaskCfg *cfg) {

}
int  rtos_queue_create(void *buf, uint16_t elem_size, uint16_t cap) {

}

/* ISR-safe Queue & tick calls (non-blocking, callable from registered ISRs) */
int      rtos_queue_send_isr(int qid, const void *item) {

}
int      rtos_queue_recv_isr(int qid, void *item) {

}
uint32_t rtos_ticks_isr(void) {

}
