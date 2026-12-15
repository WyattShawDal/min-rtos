/**
 * file: sched_fpp.c
 * author: Wyatt Shaw
 * date: 2026-12-14
 * info: This file contains the 6 core functions for scheduling of the RTOS kernel
 */

#include "rtos.h"

static uint32_t ready_mask;
static RtosTask* ready_head[RTOS_NUM_PRIOS];

void sched_init(void) {
    ready_mask = 0;
    for(size_t i = 0; i < RTOS_NUM_PRIOS; ++i) {
        ready_head[i] = NULL;
    }
    return;
}

/* Add a new task to the ready queue for it's priority*/
void sched_ready(RtosTask *t) {
    if (t == NULL) return; 

    uint8_t p = t->prio;
    t->state = TASK_READY;
    t->slice_rem = t->slice_cfg;
    RtosTask *head = ready_head[p];

    if (!head) {
        t->next = t->prev = t;
        ready_head[p] = t;
    } // no tasks at this priority are ready
    else {
        RtosTask *tail = head->prev;
        t->next = head;
        t->prev = tail;
        tail->next = t;
        head->prev = t;
    }
    ready_mask |= 1u<<p;
    return;
}

/* Remove a task from the ready queue for its priority.*/
void sched_unready(RtosTask *t) {
    if(!t || !t->next) return;
    
    uint8_t p = t->prio;
    RtosTask *head = ready_head[p];
    // t is the only task at this priority
    if(t->next == t) { 
        ready_mask &= ~(1u << p);
        ready_head[p] = NULL;
    }
    else { 
        t->prev->next = t->next;
        t->next->prev = t->prev;
        if (head == t) ready_head[p] = t->next;
    }
    t->next = t->prev = NULL;
    return;
}

void sched_yield(RtosTask *cur) {
    if (!cur) return;

    if(ready_head[cur->prio] == cur) {
        ready_head[cur->prio] = cur->next;
        cur->slice_rem = cur->slice_cfg;
    }
    
    return;
}

void sched_tick(RtosTask *cur) {
    if (!cur || cur->slice_cfg == 0) return;

    if (cur->slice_rem > 0) cur->slice_rem--;
    //intentionally rolled into after decremenet
    if (cur->slice_rem == 0) sched_yield(cur);
    return;
}

RtosTask *sched_pick(void) {
    if (ready_mask == 0)
    {
        return NULL;
    }
    uint8_t p = 31 - __builtin_clz(ready_mask);
    
    return ready_head[p];
}
