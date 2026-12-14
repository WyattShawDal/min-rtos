/**
 * file: sched_fpp.c
 * author: Wyatt Shaw
 * date: 2026-12-14
 * info: This file contains the 6 core functions for scheduling of the RTOS kernel
 */

#include "rtos.h"

static uint32_t ready_mask;
static RtosTask* ready_head[RTOS_NUM_PRIOS];

void      sched_init(void) {
    return;
}
void      sched_ready(RtosTask *t) {
    if (t == NULL) {return;}

    uint8_t p = t->prio;
    t->state = TASK_READY;
    t->slice_rem = t->slice_cfg;
    RtosTask *head = ready_head[p];

    if (!head) {t->next = t->prev = t;} // no tasks at this priority are ready
    else {
        RtosTask *tail = head->prev;
        t->next = head;
        t->prev = tail;
        tail->next = t;
        head->prev = t;
    }
    ready_mask |= 1<<p;
    return;
}
void      sched_unready(RtosTask *t) {
    return;
}
void      sched_yield(RtosTask *cur) {
    return;
}
void      sched_tick(RtosTask *cur) {
    return;
}
RtosTask *sched_pick(void) {
    return ret;
}
