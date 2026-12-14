# min-rtos Specification (Cortex-A9 / Zynq-7000)

## 1. Design Principles

1. **Flat, inspectable state:** Static fixed-size kernel arrays (`RtosTask[MAX_TASKS]`, `RtosQueue[MAX_QUEUES]`, `IrqEntry[96]`). No heap allocation in the kernel. Every kernel object is trivially inspectable in GDB/JTAG.
2. **Real hardware isolation:** Tasks run unprivileged in ARM `USR` mode (`0x10`); the kernel runs in `SVC` mode (`0x13`) via `SVC #0`.
3. **Zero lock nesting inside the kernel:** IRQs remain masked while executing inside `SVC` or `IRQ` handlers and are atomically re-enabled on exception return (`movs pc, lr`) to `USR` mode.
4. **Full VFPv3-D32 / NEON support without lazy-FPU complexity:** Eagerly save/restore `d0–d31` + `fpscr` on every switch (+2 instructions each way).
5. **Bare-metal from `0x0`, zero Xilinx BSP (`libxil`):** Assumes DDR/clocks are initialized by FSBL or JTAG `ps7_init.tcl`, then owns everything from the ARM reset vector onward. Runs identically on Zynq-7000 boards (Zybo/ZedBoard/PYNQ) and `qemu-system-arm -M xilinx-zynq-a9`.
6. **One universal IPC primitive:** A fixed-capacity `RtosQueue` handles channels, mailboxes (`cap = 1`), binary/counting semaphores (`elem_size = 0`), and basic mutexes.
7. **Pluggable scheduler:** A 6-function scheduler boundary isolates policy (`sched_fpp.c`) from mechanism (`rtos.c` / `arch_a9.S`) so alternative policies (EDF, RM, MLFQ, Stride, Lottery) can be swapped in ~50 LOC.

---

## 2. File Layout & LOC Budget

| File | Responsibility | Target LOC |
|---|---|---|
| `rtos.h` | Public API, inline `SVC` wrappers, exposed structs, scheduler interface | ~120 |
| `arch_a9.S` | `0x0` vector table, CPU0 bring-up, CPU1 park, VFP enable, `SVC`/`IRQ` context save/restore | ~110 |
| `zynq_hw.c` | Optional 1:1 MMU + caches (~30 LOC), GIC PL390 + 96-entry IRQ table, Private Timer | ~85 |
| `sched_fpp.c` | Default Fixed-Priority Preemptive + Round-Robin scheduler (`CLZ` bitmap) | ~50 |
| `rtos.c` | Task pool, syscall dispatch, tick/timeouts, universal Queue, idle task | ~180 |

---

## 3. Boot & CPU Bring-Up (`arch_a9.S`, from `0x0`)

1. **Vector table at `0x0`:** Reset, Undefined, SVC, Prefetch Abort, Data Abort, Reserved, IRQ, FIQ. Write `VBAR` (`MCR p15, 0, r0, c12, c0, 0`) to vector table base so the image can also relocate if needed.
2. **Park CPU1:** Read `MPIDR` (`MRC p15, 0, r0, c0, c0, 5`); if `(r0 & 3) != 0`, loop on `WFE`.
3. **Enable VFPv3-D32 / NEON:** Set CP10 & CP11 full access in `CPACR` (`c1, c0, 2` |= `0xF << 20`), `ISB`, then set `FPEXC.EN` (`0x40000000`).
4. **Mode stacks:** Initialize small dedicated stacks for `IRQ`, `ABT`, `UND`, and the 4 KB kernel `SVC` stack. Stay in `SVC` mode with IRQs masked.
5. **C runtime prep:** Zero `.bss`, call optional 1:1 flat MMU + I/D-cache setup, jump to `main()`.
6. **Fault handlers (`UND`, `PABT`, `DABT`):** Capture faulting `lr`, `spsr`, `DFSR`/`DFAR`/`IFSR`/`IFAR`, and `rtos_cur->id`, invoke a minimal C fault hook, and halt (ready to extend into per-task fault containment).

---

## 4. Privilege Model, Context Frame & Syscall ABI

### Execution Modes
- **Tasks:** Run in `USR` (`0x10`, initial `cpsr = 0x50`: `USR`, ARM state, IRQ enabled `I=0`, FIQ masked `F=1`).
- **Idle task:** Normal priority-`0` `USR` task running `for (;;) __asm__ volatile("wfi");`. Because `WFI` is valid at PL0 on Cortex-A9, every `IRQ` interrupts a `USR` task—no special-case `SVC`-interrupted path.
- **Kernel & ISRs:** Run in `SVC` (`0x13`) with IRQs masked on a single kernel stack.

### Context Frame (stored inside `RtosTask` at offset `0`)
Storing `RtosContext` directly in kernel memory (rather than on the user stack) prevents user stack overflow/tampering from corrupting `cpsr`, keeps user stacks pure, and makes GDB inspection (`p rtos_tasks[i].ctx`) trivial.

| Offset | Field | Size | Notes |
|---|---|---|---|
| `+0` | `r[0..12]` | 52 B | General-purpose registers |
| `+52` | `sp` | 4 B | `sp_usr` (8-byte aligned on init) |
| `+56` | `lr` | 4 B | `lr_usr` (initialized to `rtos_task_exit` trampoline) |
| `+60` | `pc` | 4 B | Return address (`lr_svc` on SVC, `lr_irq - 4` on IRQ) |
| `+64` | `cpsr` | 4 B | Saved `spsr` |
| `+68` | `fpscr` | 4 B | VFP status/control register |
| `+72` | `d[0..31]` | 256 B | VFPv3/NEON registers (8-byte aligned) |
| **Total** | | **328 B** | 8-byte aligned |

### Unified Save / Restore (`arch_a9.S`)
- **Save (on `SVC` or `IRQ` entry):** Save `r0–r12`, use `stmia r1, {sp, lr}^` to capture `USR` `sp`/`lr`, store `pc` (`lr` or `lr - 4`), `spsr`, `fpscr`, and `vstmia {d0-d15}` + `vstmia {d16-d31}` into `rtos_cur->ctx`. On `IRQ`, switch to `SVC` mode (`cps #0x13`) with clean `sp_svc` before calling C.
- **Restore (`rtos_restore(RtosTask *next)` in `SVC` mode):** Load `d0–d31`, `fpscr`, `spsr_cxsf`, `lr_svc = ctx.pc`, `ldmia r1, {sp, lr}^`, `nop`, `ldmia r0, {r0-r12}`, then `movs pc, lr` to atomically resume `USR` mode.

### Syscall ABI (`USR` -> `SVC #0`)
- Syscall number in `r12` (scratch register—no callee-saved spills; avoids reading user instruction memory so ARM and Thumb-2 work identically).
- Arguments in `r0–r2` (up to `r3`).
- Return value written by kernel into `task->ctx.r[0]` (even when a task resumes later after blocking).

### Task Lifecycle
- **Runtime task creation:** `rtos_task_create(&cfg)` (`SYS_TASK_CREATE`) is callable from running `USR` tasks (and `rtos_k_task_create(&cfg)` is callable from `SVC` mode before `rtos_start()`). Both share the same kernel path, validate inputs (`RTOS_ERR_INVAL`), allocate a `TASK_FREE` slot (returning `RTOS_ERR_NOMEM` if all `RTOS_MAX_TASKS` slots are in use), and immediately preempt if the new task outranks the caller.
- **Task exit & slot recycling:** `SYS_TASK_EXIT` removes the current task from the scheduler and immediately marks its slot `TASK_FREE` before restoring `sched_pick()`, so exited task slots are recycled with zero zombie state (only 3 task states: `TASK_FREE`, `TASK_READY`, `TASK_BLOCKED`).
- **Task creation config (`RtosTaskCfg`):** Passing a pointer to `RtosTaskCfg` keeps `SYS_TASK_CREATE` to a single register argument (`r0`), stays within the 4-register `SVC` ABI, and allows scheduling labs to add fields without changing the syscall signature.

---

## 5. Zynq-7000 Hardware Surface (`zynq_hw.c`)

Base `PERIPHBASE = 0xF8F00000` (`MRC p15, 4, r0, c15, c0, 0`):

- **GIC PL390 CPU Interface (`0xF8F00100`):** `ICCICR (+0x00)`, `ICCPMR (+0x04)`, `ICCIAR (+0x0C)`, `ICCEOIR (+0x10)`.
- **GIC PL390 Distributor (`0xF8F01000`):** `ICDDCR (+0x000)`, `ICDISERn (+0x100)`, `ICDICERn (+0x180)`, `ICDIPRn (+0x400)`, `ICDIPTRn (+0x800)`, `ICDICFRn (+0xC00)`.
- **IRQ Dispatch Table:** Flat 96-entry array (`0–15` SGI, `16–31` PPI, `32–95` SPI including PL-to-PS `IRQ_F2P` lines `61–68` and `84–91`).
  - `rtos_irq_handler()` reads `ICCIAR`, ignores spurious ID `1023`, dispatches `irq_table[id].fn(arg)`, writes `ICCEOIR`, and runs `sched_pick()` before returning to `USR`.
- **Cortex-A9 Private Timer (`0xF8F00600`, PPI IRQ #29):** `LOAD (+0x00)`, `COUNTER (+0x04)`, `CONTROL (+0x08)`, `ISR (+0x0C)`. Clocked at `CPU_CLK / 2` (333.333 MHz on standard 667 MHz Zynq-7000). Registered on IRQ #29 via `rtos_irq_register()`—no special-case timer path in the GIC handler.
- **1:1 MMU + Caches (optional, ~30 LOC):** 4096-entry L1 section table (`16 KB` aligned). Maps DDR as cacheable Normal memory and `0xE0000000–0xFFFFFFFF` (PS peripherals / SCU / GIC) as Device memory. Enables clean future lab on user/kernel AP bit isolation.

---

## 6. Scheduler & Timekeeping

### Pluggable Scheduler Contract
Core `rtos.c` calls only these 6 functions (implemented in `sched_fpp.c`):
- `sched_init(void)` — initialize scheduler state.
- `sched_ready(RtosTask *t)` — mark `t` runnable and enqueue it.
- `sched_unready(RtosTask *t)` — remove `t` from runnable set.
- `sched_yield(RtosTask *cur)` — voluntary yield (e.g., rotate `cur` to tail of its priority ring).
- `sched_tick(RtosTask *cur)` — called once per system tick; decrements `slice_rem` and rotates on expiry (or updates deadlines/vruntime).
- `sched_pick(void)` — return highest-priority / next runnable `RtosTask *` (always at least the idle task).

### Default Policy (`sched_fpp.c`): FPP + Round-Robin
- `RTOS_NUM_PRIOS = 32` (`31` highest, `0` reserved for idle).
- `uint32_t ready_mask` + intrusive circular doubly-linked list `RtosTask *ready_head[32]`.
- O(1) selection: `int p = 31 - __builtin_clz(ready_mask); return ready_head[p];`.
- Equal-priority tasks rotate when `slice_rem` hits `0` (reset to `slice_cfg`, or `0` for run-to-completion).
- `RtosTask` includes `period` and `deadline` fields so students can drop in EDF, RM, MLFQ, or Stride by replacing only `sched_fpp.c`.

### Timekeeping & Timeouts
- Monotonic 32-bit `rtos_tick` incremented in IRQ #29.
- Both `rtos_sleep(ticks)` and timed queue waits put the task in `TASK_BLOCKED` with `has_timeout = 1` and `wake_tick = rtos_tick + ticks`.
- Each tick scans `rtos_tasks[0..RTOS_MAX_TASKS-1]` for blocked tasks where `has_timeout && (int32_t)(rtos_tick - t->wake_tick) >= 0` (wraparound-safe up to $2^{31}$ ticks). If `t->wait_head != NULL`, it unlinks `t` in O(1) via `prev`/`next` and sets `t->ctx.r[0] = RTOS_ERR_TIMEOUT`.

---

## 7. Universal IPC: `RtosQueue`

- Kernel-owned static table `RtosQueue rtos_queues[RTOS_MAX_QUEUES]` addressed by integer handle `int qid` (`0..RTOS_MAX_QUEUES-1`), keeping queue wait-list pointers in kernel memory (ready for MMU isolation).
- Fixed-size ring buffer of `cap` elements of `elem_size` bytes using caller-provided `buf` (`buf = NULL` when `elem_size == 0`, acting as a pure counting/binary semaphore).
- Two **priority-ordered** wait lists per queue: `send_wait` and `recv_wait`. Insertion keeps descending `prio` order with FIFO tie-breaking among equal priorities; waking the highest-priority waiter is O(1) (`pop` head).
- Storing `RtosTask **wait_head` on `RtosTask` makes timeout removal completely generic across `send_wait`, `recv_wait`, and any future blocking primitives.
- **Direct handoff / wake:**
  - `send` with a waiting receiver copies directly into `waiter->ipc_buf` (if `elem_size > 0`), wakes the highest-priority `waiter` with `RTOS_OK`, and returns `RTOS_OK`.
  - `send` on a full queue: if `timeout == 0` (or `_isr`), returns `RTOS_ERR_FULL`; otherwise blocks on `send_wait` with optional timeout.
  - `recv` is symmetric (`RTOS_ERR_EMPTY` when non-blocking/ISR).

---

## 8. Public Header & ABI (`rtos.h`)

The canonical public API, exposed kernel structs, `SVC #0` inline wrappers, and 6-function pluggable scheduler interface live in [`rtos.h`](rtos.h).

### Syscall Table (`USR` -> `SVC #0`, ID in `r12`, args in `r0..r2`, return in `r0`)

| ID | Name | Args | Returns |
|---|---|---|---|
| `0` | `SYS_YIELD` | — | `0` |
| `1` | `SYS_SLEEP` | `r0 = ticks` | `0` |
| `2` | `SYS_TICKS` | — | `uint32_t` current tick |
| `3` | `SYS_TASK_CREATE` | `r0 = const RtosTaskCfg *cfg` | `tid` (`>= 0`) or `RTOS_ERR_INVAL` / `RTOS_ERR_NOMEM` |
| `4` | `SYS_TASK_EXIT` | — | *(does not return)* |
| `5` | `SYS_TASK_SELF` | — | `tid` |
| `6` | `SYS_QUEUE_SEND` | `r0 = qid, r1 = item, r2 = timeout` | `RTOS_OK` / `RTOS_ERR_*` |
| `7` | `SYS_QUEUE_RECV` | `r0 = qid, r1 = item, r2 = timeout` | `RTOS_OK` / `RTOS_ERR_*` |

---

## 9. Natural Course Lab Extensions

- **Scheduling labs:** Swap `sched_fpp.c` for EDF, Rate Monotonic, MLFQ, or Stride/Lottery (and add `sleep_until` / `set_deadline` syscalls as part of the lab).
- **Memory isolation lab:** Toggle L1 MMU section AP bits so `USR` tasks fault on kernel memory (`DABT` handler).
- **Priority inversion & inheritance lab:** Demonstrate inversion with a binary queue, then add a priority-inheriting mutex.
- **Peripherals & FPGA PL lab:** Hook Zynq UART / GPIO / `IRQ_F2P` via `rtos_irq_register()` + `rtos_queue_send_isr()`.
- **Profiling lab:** Read Cortex-A9 PMU cycle counter (`PMCCNTR`) on context switches to measure latency/utilization.
- **SMP lab:** Unpark CPU1, add spinlock (`LDREX`/`STREX`) around scheduler/queues, and use GIC SGIs for cross-core reschedule.
