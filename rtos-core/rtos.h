#pragma once
#include <stdint.h>
#include <stddef.h>

/* ---- Config (override via -D) ---- */
#ifndef RTOS_MAX_TASKS
#define RTOS_MAX_TASKS   32
#endif
#ifndef RTOS_MAX_QUEUES
#define RTOS_MAX_QUEUES  16
#endif
#ifndef RTOS_NUM_PRIOS
#define RTOS_NUM_PRIOS   32   /* 31 = highest, 0 = idle */
#endif
#ifndef RTOS_RR_TICKS
#define RTOS_RR_TICKS    5    /* default RR time slice in ticks */
#endif
#ifndef RTOS_TICK_HZ
#define RTOS_TICK_HZ     1000
#endif

#define RTOS_FOREVER     0xFFFFFFFFu

/* ---- Return codes ---- */
enum {
    RTOS_OK          =  0,
    RTOS_ERR_TIMEOUT = -1,
    RTOS_ERR_FULL    = -2,
    RTOS_ERR_EMPTY   = -3,
    RTOS_ERR_INVAL   = -4,
    RTOS_ERR_NOMEM   = -5,
};

/* ---- Task state ---- */
typedef enum {
    TASK_FREE = 0,
    TASK_READY,
    TASK_BLOCKED,
} TaskState;

/* Must stay at offset 0 of RtosTask (matches offsets in arch_a9.S) */
typedef struct {
    uint32_t r[13];     /* +0..48  r0-r12 */
    uint32_t sp;        /* +52     sp_usr */
    uint32_t lr;        /* +56     lr_usr */
    uint32_t pc;        /* +60     return pc */
    uint32_t cpsr;      /* +64     saved cpsr */
    uint32_t fpscr;     /* +68     VFP status */
    uint64_t d[32];     /* +72     VFPv3/NEON d0-d31 (8-byte aligned) */
} RtosContext;

typedef struct RtosTask  RtosTask;
typedef struct RtosQueue RtosQueue;
typedef void (*rtos_fn_t)(void *arg);
typedef void (*rtos_isr_t)(void *arg);

typedef struct {
    const char *name;
    rtos_fn_t   fn;
    void       *arg;
    void       *stack;
    size_t      stack_bytes;
    uint8_t     prio;       /* 1..RTOS_NUM_PRIOS-1 (0 reserved for idle) */
    uint16_t    slice_cfg;  /* 0 = default RTOS_RR_TICKS */
} RtosTaskCfg;

struct RtosTask {
    RtosContext ctx;            /* MUST be first */

    uint8_t     id;
    uint8_t     state;          /* TaskState */
    uint8_t     prio;           /* 0..RTOS_NUM_PRIOS-1 (higher = more urgent) */
    uint8_t     has_timeout;

    /* Scheduler fields (used by active sched_*.c) */
    uint16_t    slice_rem;      /* RR ticks left */
    uint16_t    slice_cfg;      /* RR quantum */
    uint32_t    period;         /* optional: RM / periodic tasks */
    uint32_t    deadline;       /* optional: EDF absolute tick */

    /* Sleep / Queue wait state */
    uint32_t    wake_tick;      /* wrap-safe: (int32_t)(now - wake_tick) >= 0 */
    RtosTask  **wait_head;      /* head of priority wait queue blocked on, or NULL */
    void       *ipc_buf;        /* user buffer for pending send/recv */

    /* Intrusive links: ready queue OR wait queue (mutually exclusive) */
    RtosTask   *next;
    RtosTask   *prev;

    const char *name;           /* debug label */
};

struct RtosQueue {
    uint8_t    *buf;            /* caller-provided ring buffer (NULL if elem_size==0) */
    uint16_t    elem_size;      /* 0 = counting/binary semaphore */
    uint16_t    cap;
    uint16_t    head;
    uint16_t    tail;
    uint16_t    count;
    uint8_t     used;
    RtosTask   *send_wait;      /* priority-ordered blocked senders */
    RtosTask   *recv_wait;      /* priority-ordered blocked receivers */
};

/* ---- Boot-time / Kernel setup API (called in SVC mode before rtos_start) ---- */
void rtos_init(void);
void rtos_start(void) __attribute__((noreturn));

int  rtos_k_task_create(const RtosTaskCfg *cfg);
int  rtos_queue_create(void *buf, uint16_t elem_size, uint16_t cap);

/* Zynq GIC IRQ API (IRQ IDs 0..95; Private Timer is 29) */
int  rtos_irq_register(uint32_t irq_id, rtos_isr_t fn, void *arg);
void rtos_irq_enable(uint32_t irq_id);
void rtos_irq_disable(uint32_t irq_id);

/* ISR-safe Queue & tick calls (non-blocking, callable from registered ISRs) */
int      rtos_queue_send_isr(int qid, const void *item);
int      rtos_queue_recv_isr(int qid, void *item);
uint32_t rtos_ticks_isr(void);

/* ---- Syscall numbers (USR -> SVC #0, id in r12) ---- */
enum {
    SYS_YIELD       = 0,
    SYS_SLEEP       = 1,
    SYS_TICKS       = 2,
    SYS_TASK_CREATE = 3,
    SYS_TASK_EXIT   = 4,
    SYS_TASK_SELF   = 5,
    SYS_QUEUE_SEND  = 6,
    SYS_QUEUE_RECV  = 7,
};

/* ---- User-mode API (inline SVC wrappers) ---- */
static inline int _rtos_svc(uint32_t num, uint32_t a0, uint32_t a1, uint32_t a2) {
    register uint32_t r0  __asm__("r0")  = a0;
    register uint32_t r1  __asm__("r1")  = a1;
    register uint32_t r2  __asm__("r2")  = a2;
    register uint32_t r12 __asm__("r12") = num;
    __asm__ volatile("svc #0"
        : "+r"(r0)
        : "r"(r1), "r"(r2), "r"(r12)
        : "memory");
    return (int)r0;
}

static inline void     rtos_yield(void)                              { _rtos_svc(SYS_YIELD, 0, 0, 0); }
static inline void     rtos_sleep(uint32_t ticks)                    { _rtos_svc(SYS_SLEEP, ticks, 0, 0); }
static inline uint32_t rtos_ticks(void)                              { return (uint32_t)_rtos_svc(SYS_TICKS, 0, 0, 0); }
static inline int      rtos_task_create(const RtosTaskCfg *cfg)      { return _rtos_svc(SYS_TASK_CREATE, (uint32_t)(uintptr_t)cfg, 0, 0); }
static inline void     rtos_task_exit(void)                          { _rtos_svc(SYS_TASK_EXIT, 0, 0, 0); }
static inline int      rtos_self(void)                               { return _rtos_svc(SYS_TASK_SELF, 0, 0, 0); }
static inline int      rtos_queue_send(int qid, const void *item, uint32_t timeout) {
    return _rtos_svc(SYS_QUEUE_SEND, (uint32_t)qid, (uint32_t)(uintptr_t)item, timeout);
}
static inline int      rtos_queue_recv(int qid, void *item, uint32_t timeout) {
    return _rtos_svc(SYS_QUEUE_RECV, (uint32_t)qid, (uint32_t)(uintptr_t)item, timeout);
}

/* ---- Pluggable Scheduler Interface (implemented by sched_*.c) ---- */
void      sched_init(void);
void      sched_ready(RtosTask *t);
void      sched_unready(RtosTask *t);
void      sched_yield(RtosTask *cur);
void      sched_tick(RtosTask *cur);
RtosTask *sched_pick(void);
