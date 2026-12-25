# Lab 6 实验报告：进程调度与批处理调度

> 小组成员：林永圣（2412930）、尹天宇（2414063）、王泽鼎（2412763）
> 实验环境：WSL Ubuntu-22.04、RISC-V 交叉工具链、单 hart QEMU、uCore Lab 6

## 一、实验整体逻辑与实现顺序

本实验的主线是把“进程能够被创建、运行和回收”推进到“由内核决定哪个进程运行、何时切换以及 CPU 时间怎样分配”。

整体实现顺序可以分为四层：

1. **前序实验依赖恢复**先保证 Lab 2～Lab 5 的物理页分配、Sv39 页表、trap 入口与恢复、`fork/exec/wait/exit`、系统调用和上下文切换在 Lab 6 工程中可正常工作。没有这些基础，调度器即使选出了下一个进程，也无法完成地址空间切换和用户态返回。
2. **调度器框架建立**在 `struct proc_struct` 中补齐调度字段，在 `struct sched_class` 中定义统一调度接口，在 `struct run_queue` 中提供公共运行队列存储，并通过 `sched_init()` 在启动时选择具体调度类。核心调度流程固定为：

   ```text
   时钟/系统调用/阻塞退出
     → need_resched 或直接调用 schedule()
     → 当前仍可运行则 enqueue
     → pick_next 选择下一个进程
     → dequeue 选中进程
     → proc_run 切换页表和上下文
   ```
3. **具体调度策略实现**先实现 RR：用双向链表维护就绪队列，用时间片驱动轮转。再实现 Stride：保留时间片作为一次运行额度，把选择依据改为斜堆中累计 stride（pass）最小的进程，从而按权重分配 CPU 时间。
4. **Challenge 1 批处理调度**
   在相同 `sched_class` 接口下实现 FIFO 和非抢占 SJF，并用自定义 `schedbench` 测试程序对比不同任务到达顺序下的响应时间和周转时间。

本实验固定使用单核 QEMU，通过 `SCHED=rr`、`SCHED=stride`、`SCHED=fifo`、`SCHED=sjf` 在编译时选择调度策略。策略选择发生在 `sched_init()`，后续的时钟中断、唤醒、调度和上下文切换都复用同一套框架。

---

## 二、核心功能模块与关键函数理解

### 2.1 调度器框架

#### 2.1.1 进程控制块与队列字段

`alloc_proc()` 除完成 Lab 4/Lab 5 的进程基本字段和链表节点初始化外，Lab 6 还要初始化调度相关字段：

| 字段              | 作用                                                  |
| ----------------- | ----------------------------------------------------- |
| `rq`            | 指向当前进程所在运行队列，运行中或未就绪时为 `NULL` |
| `run_link`      | RR/FIFO/SJF 使用的链表节点                            |
| `time_slice`    | 当前剩余时间片                                        |
| `lab6_run_pool` | Stride 使用的斜堆节点                                 |
| `lab6_stride`   | Stride 中的累计 pass 值                               |
| `lab6_priority` | Stride 权重，同时可作为 `fork` 时 SJF 的提示来源    |
| `job_hint`      | SJF 使用的任务长度提示                                |
| `need_resched`  | 延迟重调度请求标志                                    |

`alloc_proc()` 分配失败时返回 `NULL`，不能解引用未分配的 PCB；所有新增字段的初始化都放在分配成功后的路径中。

#### 2.1.2 时钟中断与 `need_resched`

`clock_init()` 设置第一次时钟事件，`clock_set_next_event()` 每次通过 `sbi_set_timer(clock_read_time() + CLOCK_TICK_CYCLES)` 预约下一次约 10ms 的定时器中断。

`interrupt_handler()` 处理 `IRQ_S_TIMER` 时：

```c
case IRQ_S_TIMER:
    clock_set_next_event();
    ++ticks;
    if (current != NULL) {
        sched_class_proc_tick(current);
    }
    break;
```

`sched_class_proc_tick()` 是框架提供的统一包装：

- 当前进程不是 `idleproc` 时，调用当前调度类的 `proc_tick()`；
- 当前进程是 `idleproc` 时，直接将 `need_resched` 置为 1，以便尽快切换到就绪任务。

`proc_tick()` 本身不直接切换上下文，只负责判断是否应该让出 CPU，并通过 `need_resched` 通知 trap 返回路径。

#### 2.1.3 `wakeup_proc()` 与 `schedule()`

`wakeup_proc()` 的关键逻辑：

1. 断言目标进程不是僵尸态；
2. 关本地中断；
3. 如果进程不是 `PROC_RUNNABLE`，将其设为 `PROC_RUNNABLE` 并清除 `wait_state`；
4. 如果被唤醒的进程不是 `current`，先调用可选的 `place_waking` 钩子，再通过 `sched_class_enqueue()` 入队；
5. 如果已经可运行则给出警告，避免重复入队破坏队列结构。

`schedule()` 的关键逻辑：

1. 关本地中断，清除 `current->need_resched`；
2. 必要时调用 `put_prev` 结算当前进程已经运行的时间；
3. 如果当前进程仍为 `PROC_RUNNABLE`，重新入就绪队列；睡眠或僵尸进程不入队；
4. 调用 `pick_next` 选择下一个进程，非空则立即 `dequeue`，为空则退回 `idleproc`；
5. 更新 `runs`，若目标不是当前进程，调用 `proc_run()` 完成切换；
6. 恢复中断。

#### 2.1.4 上下文切换

`proc_run()` 在关中断状态下：

```c
struct proc_struct *prev = current;
current = proc;
activate_pgdir(proc->pgdir);
switch_to(&prev->context, &proc->context);
```

- `activate_pgdir()` 写入 `satp` 并刷新 TLB，切换地址空间；
- `switch_to()` 保存和恢复 `ra`、`sp`、`s0~s11` 等内核上下文寄存器；
- 新进程首次运行时通过 `forkrets` 恢复构造好的 trapframe，再执行 `sret` 进入用户态或线程入口。

#### 2.1.5 Trap 与异常路径

`trapentry.S` 的 `__alltraps` 在陷入时保存完整 trapframe，包括通用寄存器和 `sstatus/sepc/stval/scause`，然后调用 C 函数 `trap(tf)`。`trap()` 根据 `in_kernel` 判断陷入来源，调用 `trap_dispatch()` 分发中断/异常，并在返回用户态前处理 `PF_EXITING` 和 `need_resched`。

`exception_handler()` 处理：

- 用户态 `ecall`：`sepc += 4` 后调用 `syscall()`；
- 内核态 `kernel_execve` 的 `ebreak`：跳过指令并调用 `syscall()`；
- 用户态写缺页：尝试 `resolve_cow()`；
- 其他用户异常：打印并 `do_exit(-E_KILLED)`。

### 2.2 Round Robin 调度模块

RR 实现在 `kern/schedule/default_sched.c`，核心是五个接口：

| 接口             | 实现要点                                                                                                                                                    |
| ---------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `RR_init`      | `list_init(&rq->run_list)`，`proc_num=0`，`max_time_slice=MAX_TIME_SLICE`                                                                             |
| `RR_enqueue`   | 断言 `proc->rq == NULL` 且 `run_link` 为空；`list_add_before` 插到链表哨兵前（队尾）；时间片非法或耗尽时重置为上限；更新 `proc->rq` 和 `proc_num` |
| `RR_pick_next` | 取 `list_next(&rq->run_list)`，若等于哨兵说明队列为空，返回 `NULL`；否则 `le2proc` 返回队首进程                                                       |
| `RR_dequeue`   | 断言队列归属和计数；`list_del_init` 摘下节点；清空 `proc->rq`；`proc_num--`                                                                           |
| `RR_proc_tick` | 若 `time_slice > 0` 递减；若 `time_slice <= 0` 设置 `need_resched=1`                                                                                  |

关键点：RR 的 `time_slice` 重置发生在入队时；保留正数时间片，不把未用完的时间片无条件重置，避免时间片被反复刷新。

### 2.3 Stride 调度模块

Stride 实现在 `kern/schedule/default_sched_stride.c`。

核心思想：

```text
step = BIG_STRIDE / weight
每次选中 stride/pass 最小的进程
该进程被选中后：lab6_stride += step
```

代码中：

- `BIG_STRIDE = 0x7fffffffU`；
- `proc->lab6_stride` 实际存储累计的 pass；
- `stride_step(weight)` 负责计算步长，权重为 0 时按 1 处理，步长至少为 1；
- `proc_stride_comp_f()` 使用无符号模差比较，避免 `lab6_stride` 溢出后顺序错乱；
- `stride_enqueue/dequeue` 通过 `skew_heap_insert/remove` 维护斜堆；
- `stride_pick_next()` 读取堆顶进程，记录 `stride_floor`，在返回前按当前权重累加一次步长，框架随后调用 `dequeue` 移除该根节点；
- `place_waking` 将休眠唤醒任务的 `lab6_stride` 对齐到当前窗口下界；
- `reweight` 在运行中改变权重时，扣除旧步长、补入新步长，避免一次调度中权重切换造成偏差。

Stride 的斜堆比较器、插入、删除和取根节点共同实现了按权重比例的 CPU 分配。

### 2.4 Challenge 1：FIFO 与非抢占 SJF

Challenge 1 实现在 `kern/schedule/batch_sched.c`，两种策略复用 RR 的链表入队、出队逻辑：

| 策略 | 选择逻辑                                                   | 特点                                           |
| ---- | ---------------------------------------------------------- | ---------------------------------------------- |
| FIFO | `fifo_pick_next()` 取就绪链表队首                        | O(1)，先到先服务，可能队首阻塞                 |
| SJF  | `sjf_pick_next()` 扫描链表，选择 `job_hint` 最小的进程 | 入队 O(1)，选择 O(n)，同长度按入队顺序，非抢占 |

SJF 的 `job_hint` 来源：

1. 用户在 `fork` 前调用 `lab6_setpriority(work[i])`；
2. 系统调用进入 `sched_set_priority()`，更新父进程 `current->lab6_priority`；
3. `do_fork()` 中执行：

   ```c
   proc->job_hint = current->lab6_priority;
   ```
4. 子进程自己的 `lab6_priority` 仍由 `alloc_proc()` 初始化为 1；
5. `sjf_pick_next()` 比较 `proc->job_hint < shortest->job_hint`，严格小于保证同长度不颠倒先后。

`batch_tick()` 为空实现，因此 FIFO/SJF 不因为普通时间片耗尽而抢占，任务会运行到退出、阻塞或主动让出。

用户测试程序 `user/schedbench.c` 构造三组负载：

```text
long-first  = {8, 2, 2, 2}
short-first = {2, 2, 2, 8}
equal       = {4, 4, 4, 4}
```

每个子进程记录首次执行和结束时间，父进程通过 `waitpid` 收集结果并打印 `BENCH` 行。

---

## 三、每个练习的 Spec 与 Prompt 写法

本实验对每个练习都采用“先明确接口职责与不变量，再描述允许复用的数据结构、边界条件和验证方式”的方式编写 Spec 与 Prompt。Prompt 主要包含四个部分：

- `[PROMPT]`：任务目标、操作步骤；
- `[RELY]`：可依赖的已有结构、函数和约束；
- `[GUARANTEE]`：必须保持的不变量和正确性条件；
- `[SPECIFICATION]`：前置条件、分支情况和后置条件。

### 3.1 练习一：前序依赖迁移与调度框架接入

对应提示词 1。

**Spec 写法要点**：

- `alloc_proc`：

  - Pre-Condition：内核堆已初始化；
  - Case 1 分配成功：初始化 `rq=NULL`、`run_link` 为独立节点、斜堆节点为空、`time_slice=0`、`lab6_stride=0`、`lab6_priority=1` 等字段；
  - Case 2 分配失败：返回 `NULL`，不访问未分配 PCB；
  - Post-Condition：返回的 PCB 能交给原进程创建路径。
- `interrupt_handler`：

  - Pre-Condition：`tf` 保存本次中断原因，`current` 可能为空；
  - Case 1 定时器且 `current` 有效：预约下一次事件、`ticks++`、调用一次 `sched_class_proc_tick(current)`；
  - Case 2 定时器且 `current == NULL`：只预约事件和累加 `ticks`；
  - Case 3 其他中断：保留原分支处理；
  - Post-Condition：定时器分支统一通过调度类节拍入口处理。

**Prompt 写法**：强调先补齐 Lab2～Lab5 的占位符，保留原有接口和评分注入位置；要求使用单 hart QEMU 验证并记录真实的编译、运行故障，而不是只给出静态代码。

### 3.2 练习二：Round Robin

对应提示词 3，完整 Prompt 见第五章 5.1 节。

**Spec 写法要点**：

- Pre-Condition：队列存储有效，新进程 `run_link` 已初始化；
- Case 1 空队列：`RR_pick_next` 返回 `NULL`；
- Case 2 多任务：队尾入、队首出，按到达顺序轮转；
- Case 3 时间片耗尽：设置 `need_resched`，下次入队恢复完整时间片；
- Case 4 独立测试：对清零后的局部队列调用 `RR_init`，最大时间片也必须为标准值；
- Post-Condition：`make grade SCHED=rr` 通过，等权 CPU 密集任务在 QEMU 中计数接近。

**Prompt 写法**：逐个列出五个接口的职责、链表操作、断言条件和边界情况；明确要求保留合法正时间片、拒绝重复入队和错误出队，并要求用官方评分和 `priority` 程序验证。

### 3.3 练习三：Stride Scheduling

对应提示词 5，完整 Prompt 见第六章 6.1 节。

**Spec 写法要点**：

- Pre-Condition：活动 `lab6_stride` 的差处于有效半环内，运行队列由框架维护；
- Case 1 空堆：返回 `NULL`；
- Case 2 持续就绪：每次选择最小 stride，并按权重增加正步长；
- Case 3 数值回绕：用无符号模差比较，相等返回 0；
- Case 4 零或极大权重：仍然产生正步长，避免除零或步长停滞；
- Case 5 长时间睡眠后唤醒：通过 `place_waking` 对齐当前窗口；
- Post-Condition：官方评分通过，`priority` 测试呈现权重与 CPU 份额的关系。

**Prompt 写法**：明确要求斜堆插入/删除保存新根、比较器返回 `-1/0/1`、`BIG_STRIDE=0x7fffffffU`、选择后立即增加步长并依赖框架随后 `dequeue`；要求说明零权重、回绕和动态改权重的处理。

### 3.4 Challenge 1：FIFO 与非抢占 SJF

对应提示词 4。

**Spec 写法要点**：

- Pre-Condition：每组四个任务，任务长度通过测试程序声明；
- Case 1 长任务先到：FIFO 先运行长任务，SJF 先运行短任务；
- Case 2 短任务先到或全部等长：两种策略首跑顺序一致；
- Case 3 相同隔离配置对照：分别报告响应时间、周转时间、批次完工时间和吞吐率；
- Post-Condition：据实分析队首阻塞、同长度场景和 SJF 适用条件。

**Prompt 写法**：要求复用 RR 的侵入式链表维护，FIFO 取队首，SJF 按 `job_hint` 严格小于选择；要求测试父进程在 `fork` 前设置长度，构造三组工作负载，并记录到达、首次执行和结束时间。

### 3.5 任务三：理解调度器框架的实现

对应提示词 2，完整 Prompt 见第七章 7.1 节。它要求在阅读实际代码后完成接口、运行队列、启动流程、调度流程和算法切换机制的分析，并强调“分析要与实际函数调用顺序一致”，不能只复述教材概念。

---

## 四、AI 生成代码过程中的 Bug 与解决

| 现象或 Bug                                                       | 定位原因                                                                                                      | 解决方法                                                                                                                              |
| ---------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| AI 草稿把 Lab 6 新增 PCB 字段初始化放在 `kmalloc` 成功分支之外 | 分配失败时仍然解引用空指针，存在崩溃风险                                                                      | 将 `rq`、`run_link`、斜堆节点、时间片和优先级字段的初始化全部移回分配成功后的路径，失败直接返回 `NULL`                          |
| 汇编器报错 `csrw sscratch, t01:`，同时出现声明不匹配           | 局部标签 `1:` 与上一条指令粘在同一行；移植时缺少必要的头文件和声明                                          | 将 `1:` 独立成行，补回 `proc.h` 引用，统一 `free_area` 等声明与定义                                                             |
| 首次 QEMU 启动停在 OpenSBI，串口显示 `Next Address: 0`         | 初始启动参数用 `-device loader` 把镜像放入内存，但没有给固件提供正确的下一阶段入口                          | 改用 `-kernel bin/ucore.img`，让 QEMU 的 RISC-V 启动路径加载并设置入口，同时保留临时物理映射以完成高地址跳转                        |
| 启动修复后，官方评分缺少 RR/Stride 通过记录                      | 官方测试会将局部 `run_queue` 清零后直接调用 `RR_init`，只在 `sched_init` 中设置最大时间片会导致断言失败 | 在 `RR_init` 和 `stride_init` 中独立设置 `rq->max_time_slice = MAX_TIME_SLICE`                                                  |
| FIFO/SJF 测试中，同长度任务的顺序偶尔颠倒                        | SJF 扫描时误用了 `<=`，后到的同长度任务覆盖了先到者                                                         | 改为严格 `<` 比较，相等时保留当前候选，保证与 FIFO 一致的平局顺序                                                                   |
| 切换 `SCHED` 后串口显示的调度类与预期不符                      | 增量构建沿用了上一次的镜像或目标文件                                                                          | 在 Makefile 中让 `SCHED` 参与构建依赖检查，并在切换策略时执行 `make clean` 或重新构建目标程序                                     |
| `schedbench` 初次运行时 FIFO 与 SJF 输出没有差别               | 父进程未在每次 `fork` 前设置本轮负载长度，或运行的不是长任务先到场景                                        | 检查 `schedbench.c` 中 `lab6_setpriority(work[i])` 是否位于 `fork()` 之前，并用 `SCHED=fifo/sjf` 显式构建验证 `sched class` |

---

## 五、功能模块二：Round Robin 调度算法

### 5.1 本任务使用的完整 Prompt

```text[PROMPT]
任务：在 kern/schedule/default_sched.c 的 lab6 function2 实现 RR，并通过 default_sched_class 注册五个接口。

操作要求：
1. RR_init 初始化链表哨兵、proc_num 与 max_time_slice。
2. RR_enqueue 检查 rq 和 run_link，使用 list_add_before 入队尾，
   更新所属队列和数量。时间片无效或耗尽时恢复标准值。
3. RR_pick_next 使用 list_next 和 le2proc 返回队首。
4. RR_dequeue 使用 list_del_init，清空 proc->rq 并减少计数。
5. RR_proc_tick 只递减正时间片，耗尽时设置 need_resched。
6. 用 make grade SCHED=rr 和用户程序 priority 验证。记录真实输出。

[RELY]
- struct sched_class、struct run_queue、struct proc_struct。
- list.h、le2proc、assert、MAX_TIME_SLICE。
- schedule 的先选后摘除约定，idle 由通用框架处理。

[GUARANTEE]
- 导出名为 RR_scheduler 的调度类。
- 链表、proc_num 和 proc->rq 始终表示相同的成员关系。
- 保留合法剩余时间片，拒绝重复入队和错误出队。

[SPECIFICATION]
Pre-Condition：传入的队列存储有效，新进程的 run_link 已初始化。
Case 1（空队列）：RR_pick_next 返回 NULL。
Case 2（多个任务）：按队尾进、队首选的顺序轮转。
Case 3（时间片耗尽）：提出重调度请求，下次入队恢复完整时间片。
Case 4（独立测试）：对清零后的局部队列调用 RR_init，最大时间片为标准值。
Post-Condition：官方测试通过，等权 CPU 密集任务在 QEMU 中有相近的计数。
```
### 5.2 一个 Lab5 与 Lab6 实现不同的函数：`schedule()`

Lab5 的调度实现围绕全局 `proc_list`：`schedule()` 在进程总表中线性扫描可运行进程并选取下一个，`wakeup_proc()` 主要修改进程状态。这种做法在只有一种轮转策略时可以工作，但存在以下问题：

1. 进程总表包含正在运行、睡眠、僵尸等所有进程，每次选择都需要扫描和跳过不可运行项；
2. 没有独立就绪队列，无法维护“哪些进程正在等待 CPU”以及就绪数量；
3. 无法自然支持按优先级或虚拟时间排序的队列结构；
4. 当前进程是否重新入队、入到哪里、下一次选择谁，语义混在一起。

Lab6 的 `schedule()` 改为：

- 当前仍可运行的进程通过 `sched_class->enqueue()` 入队；
- `sched_class->pick_next()` 按策略选下一个；
- `dequeue()` 将选中进程移出就绪队列；
- 没有候选时使用 `idleproc`。

如果不改为队列式流程：

- 会绕过 RR 的队尾顺序和 Stride 的斜堆顶选择，导致算法要求失效；
- `proc_num`、`proc->rq` 等队列状态会不一致；
- 难以支持 FIFO/SJF 等不同策略，新增算法需要不断修改核心 `schedule()`；
- 当前进程和就绪队列成员可能混淆，重复入队或遗漏入队难以发现。

### 5.3 Prompt 生成的 RR 模块实现分析

五个接口的具体行为和边界处理：

- `RR_init`：初始化链表哨兵并将 `proc_num` 清零，同时设置 `max_time_slice`；
- `RR_enqueue`：
  - 用 `assert(proc->rq == NULL && list_empty(&proc->run_link))` 防止重复入队；
  - `list_add_before(&rq->run_list, &proc->run_link)` 插到哨兵前，即链队列的队尾；
  - 如果 `time_slice <= 0` 或超过 `max_time_slice` 则恢复为上限，合法的正余额保留；
  - 更新 `proc->rq` 并增加 `proc_num`。
- `RR_dequeue`：
  - 断言进程属于当前队列、节点非空且 `proc_num > 0`；
  - `list_del_init` 删除节点并把它重置为独立节点，便于后续再次入队；
  - 清空 `proc->rq`，减少 `proc_num`。
- `RR_pick_next`：
  - `list_next` 得到队首，如果指向哨兵说明队列为空，返回 `NULL`；
  - 否则通过 `le2proc` 从 `run_link` 反推出进程；
  - 框架在 `pick_next` 之后会立刻 `dequeue`，所以 `pick_next` 不需要自己删除节点。
- `RR_proc_tick`：只在 `time_slice > 0` 时递减，归零后设置 `need_resched`，不直接调用 `schedule()`。

### 5.4 `make grade` 输出与 QEMU 现象

评分环境为 WSL 下的 RISC-V 工具链与单 hart QEMU。实际结果：

```bash
make grade SCHED=rr
# ...
priority: (约 3.1s)
  -check result: -RR Scheduler: OK
  -Stride Scheduler: OK
OK
  -check output: OK
Total Score: 60/60
```

![图 1 RR 配置的课程评分](image/01-grade-rr.png)

```bash
make grade SCHED=stride
# ...
priority: (约 3.0s)
  -check result: -RR Scheduler: OK
  -Stride Scheduler: OK
OK
  -check output: OK
Total Score: 60/60
```

![图 2 Stride 配置的课程评分](image/02-grade-stride.png)

在 QEMU 中观察到的现象：

- 启动时打印 `sched class: stride_scheduler`（默认构建）或 `sched class: RR_scheduler`（`SCHED=rr`）；
- 用户测试 `priority` 中，五个分别设置权重 1～5 的子进程：
  - RR 下累计循环数约为 `944000、944000、928000、952000、900000`，结果近似 `1 1 1 1 1`，符合等权轮转；
  - Stride 下累计循环数约为 `340000、608000、984000、1304000、1588000`，这轮对照测试输出 `1 2 3 4 5`，权重越大的进程获得越多 CPU 时间；
- 所有用户进程退出后出现 `all user-mode processes have quit.`，随后 `init check memory pass.` 表明内存回收检查通过；
- FIFO/SJF 的 `schedbench` 会打印每个任务的 `arrival/start/finish` 与三组 `BENCH` 汇总行。

单独启动 Stride 时，内核完成内存和页表自检后运行 `priority`。按权重 1 至 5，五个子进程的累计循环数为 `380000、636000、1008000、1368000、1636000`，这次输出 `sched result: 1 2 3 4 4`。进程退出后，内存回收检查通过。

![图 3 Stride 独立启动与内存回收](image/03-stride-boot.png)

同一组对照测试分别运行 RR 和 Stride，图 4 中的累计循环数对应上文列出的两组数据。

![图 4 RR 与 Stride 的 priority 对照](image/04-priority-rr-stride.png)

### 5.5 RR 调度算法的优缺点与时间片影响

**优点**：

- 等权 CPU 密集型任务获得近似均等的 CPU 时间；
- 就绪队列操作简单，入队和选择都是常数时间；
- 不会因为固定优先级或任务长度差异导致饥饿；
- 实现清晰，便于验证调度框架。

**缺点**：

- 不区分任务重要程度和优先级；
- 对短任务平均响应和周转不如 SJF；
- 时间片较小时上下文切换频繁，增加寄存器保存、页表切换和 TLB/缓存开销；
- 时间片较大时切换开销降低，但交互型任务可能等待较久，响应变差。

**时间片大小的影响**：

- 时间片应明显大于一次上下文切换和调度开销，否则系统把大部分时间花在切换上；
- 时间片过大，RR 退化为接近 FIFO，短任务必须等待前面的长任务；
- 本实验每 tick 约 10ms，默认 `MAX_TIME_SLICE=5`，即约 50ms 的时间片；该值在实验环境中兼顾了响应和切换开销。

### 5.6 拓展思考

#### 1. 生成支持优先级的 RR 调度器的 Prompt 修改

如果希望 AI 生成带优先级的 RR，需要在 Prompt 中增加：

```text
在现有 RR 基础上增加优先级支持：
1. 定义多个优先级队列或按优先级分层的就绪链表，优先级越大越优先；
2. 同优先级任务内部使用 RR：队尾入队、队首取出、时间片轮转；
3. pick_next 只从最高非空优先级队列取任务；
4. 入队时重置该任务的时间片，tick 只递减当前任务时间片；
5. 明确高优先级任务到达时是否立即抢占当前低优先级任务；
6. 增加 aging 或优先级衰减机制，说明如何避免低优先级任务饥饿；
7. 说明动态修改优先级时如何从原队列迁移到新队列，并保持 proc_num 和 proc->rq 一致；
8. 补充边界测试：空队列、同优先级多任务、动态提升优先级、低优先级长期等待。
```

#### 2. 当前实现是否支持多核调度

不支持。原因包括：

- 只有全局唯一的 `current`、`cpu_idle` 调度循环和全局静态 `__rq`；
- `sched_class` 也是单个全局指针；
- `local_intr_save/restore` 只关闭当前 hart 的本地中断；
- 没有每 CPU 运行队列、跨核锁、IPI 重调度、任务迁移和负载均衡。

如果 Prompt 要求支持 SMP，还需要补充：

```text
请把调度器扩展为多 hart 版本：
1. 为每个 hart 建立独立的 current、idleproc 和 run_queue，避免共享单一全局队列；
2. 为每个 CPU 的运行队列和全局进程表设计锁，明确加锁顺序，避免死锁；
3. 规定任务跨 CPU 迁移时的原子操作：暂停、出队、修改归属、重新入队；
4. 实现远端核重调度通知（IPI 或等价机制），使其他 hart 及时响应新就绪任务和迁移请求；
5. 实现负载均衡策略，例如周期性 pull/push 或 work stealing；
6. 指定 CPU 亲和性、迁移条件和 NUMA/缓存亲和性约束；
7. 定义多核启动顺序、次 hart 初始化入口和单核退化为多核时的同步协议；
8. 增加 `-smp 2/4` 等 QEMU 测试和并发断言，验证无重复入队、无丢失唤醒和无死锁。
```

---

## 六、功能模块三：Stride Scheduling 调度算法

### 6.1 本任务使用的完整 Prompt

```text
[PROMPT]
任务：在 kern/schedule/default_sched_stride.c 的 lab6 function3 实现 Stride，导出 stride_sched_class，并让默认启动使用 Stride。

操作要求：
1. 使用斜堆维护可运行进程，插入和删除均保存操作返回的新根。
2. 比较器返回 -1、0 或 1，依据 32 位无符号模差判断先后。
   BIG_STRIDE 使用 0x7fffffffU。
3. 选取堆顶，并在框架将它立即移除之前增加步长。
   步长为 max(1, BIG_STRIDE / max(1, priority))。
4. 新进程或睡眠唤醒的进程由放置钩子对齐队列基线。运行中改变优先级时，
   修正当前这次已经计入的步长。
5. 复用时间片节拍逻辑。保留 SCHED=rr 选项，运行评分和 priority。

[RELY]
- skew_heap_init、skew_heap_insert、skew_heap_remove、le2proc。
- lab6_stride、lab6_priority、lab6_run_pool、proc_num。
- 选择后立即出队的框架约定，以及 active stride 差小于半环的条件。

[GUARANTEE]
- 导出名为 stride_scheduler 的调度类。
- 计数、斜堆根和所属队列一致，摘除后清理节点。
- 无符号回绕不会改变有效窗口内的正确顺序。

[SPECIFICATION]
Pre-Condition：活动 stride 的差处于有效半环，运行队列由调度框架维护。
Case 1（空堆）：返回 NULL。
Case 2（进程持续就绪）：每次选择最小 stride，按权重增加正步长。
Case 3（遇到数值回绕）：以模差比较，相等返回 0。
Case 4（零或极大权重）：仍产生正步长。
Case 5（长时间睡眠后唤醒）：按基线重新进入有效窗口。
Post-Condition：官方测试通过，priority 的数据呈现权重与 CPU 份额的关系。
```

### 6.2 Prompt 对 Stride 调度规则和框架接口的描述

Prompt 对 Stride 的描述分为四个层面：

1. **调度规则**Prompt 明确要求“选择堆顶最小 stride 的进程”，并在框架移除该进程之前给它增加一次步长，步长公式为：

   ```text
   stride_step = max(1, BIG_STRIDE / max(1, priority))
   ```

   这样权重越大的进程每次被选中后 pass 增长越慢，就会更频繁地位于堆顶；同时，0 权重和极大权重也被限制为至少产生正步长，避免除零或步长停滞。
2. **运行队列数据结构**Prompt 指定使用斜堆维护就绪进程：

   - `rq->lab6_run_pool` 保存斜堆根；
   - `proc->lab6_run_pool` 是进程内嵌的斜堆节点；
   - `lab6_stride` 作为堆的排序键，`lab6_priority` 作为权重；
   - 插入、删除都必须接住并保存斜堆函数返回的新根；
   - 摘除后清理节点、`proc->rq` 和 `proc_num`，保持队列状态一致。
3. **stride 溢出处理**Prompt 要求比较器返回精确的 `-1/0/1`，并依据 32 位无符号模差判断顺序，`BIG_STRIDE` 使用 `0x7fffffffU`。具体实现中：

   ```c
   uint32_t delta = left - right;
   if (delta == 0) return 0;
   return delta > BIG_STRIDE ? -1 : 1;
   ```

   由于所有活动进程的 stride 都保持在半个无符号空间（`BIG_STRIDE`）以内，`delta > BIG_STRIDE` 表示发生了无符号回绕，此时 `left` 实际比 `right` 更小；通过差值比较可以避免 stride 自然溢出后堆序突然反转。
4. **调度框架接口**Prompt 要求导出 `stride_sched_class`，实现并注册：

   - `init`：初始化斜堆根和 `stride_floor`；
   - `enqueue/dequeue`：维护斜堆和队列计数；
   - `pick_next`：读取堆顶，记录 `stride_floor`，在返回前累加步长；
   - `proc_tick`：复用 RR 时间片节拍逻辑；
   - 可选 `place_waking`：唤醒任务入队前对齐 `stride_floor`；
   - 可选 `reweight`：修改权重时扣除旧步长并补入新步长。

### 6.3 AI 生成结果是否满足 Prompt 要求

总体满足，逐项核对如下：

| Prompt 要求                          | AI 生成结果                                                                                                                   | 是否满足 |
| ------------------------------------ | ----------------------------------------------------------------------------------------------------------------------------- | -------- |
| 使用斜堆维护就绪进程                 | `stride_enqueue()` 调用 `skew_heap_insert()`，`stride_dequeue()` 调用 `skew_heap_remove()`，每次都保存返回的新根      | 满足     |
| 比较器按无符号模差返回 `-1/0/1`    | `proc_stride_comp_f()` 用 `delta = left - right`，相等返回 0，`delta > BIG_STRIDE` 返回 -1，否则返回 1                  | 满足     |
| `BIG_STRIDE=0x7fffffffU`，步长为正 | 宏定义为 `0x7fffffffU`；`stride_step()` 对 0 权重按 1 处理，结果至少为 1                                                  | 满足     |
| 选堆顶并在移除前增加步长             | `stride_pick_next()` 取根节点，记录 `stride_floor`，`lab6_stride += stride_step(priority)` 后返回，框架随后 `dequeue` | 满足     |
| 新进程/唤醒任务对齐基线              | `stride_place_waking()` 将 `lab6_stride` 设为 `stride_floor`                                                            | 满足     |
| 运行中改权重修正已计步长             | `stride_reweight()` 先减去旧权重步长，再加新权重步长                                                                        | 满足     |
| 复用时间片节拍                       | `stride_proc_tick()` 调用 `default_sched_class.proc_tick()`，即 RR 时间片递减逻辑                                         | 满足     |
| 导出 `stride_scheduler`            | `struct sched_class stride_sched_class` 的 `.name = "stride_scheduler"`，并在 `sched_init()` 默认分支绑定               | 满足     |
| 官方评分和权重测试                   | `make grade SCHED=stride` 60/60；`priority` 中权重 1～5 的计数递增，独立启动输出 `1 2 3 4 4`，对照测试输出 `1 2 3 4 5`                              | 满足     |

需要说明的是：有限 2 秒采样窗口、每 4000 次循环检查一次时间、首次启动时多个子进程的先后以及整数步长截断，都会导致权重 1～5 的循环数比例不会精确等于 `1:2:3:4:5`，实测约为 `1.00:1.79:2.89:3.84:4.67`，但递增趋势和调度类行为符合 Stride 的设计要求。

### 6.4 为什么足够长时间后各进程获得的时间片数与优先级成正比

设系统中持续就绪的进程集合为 `1,2,...,n`，第 `i` 个进程的权重为 `w_i`，步长为：

```text
s_i = BIG_STRIDE / w_i
```

忽略整数除法的取整误差，第 `i` 个进程被调度 `n_i` 次后，其累计 pass 为：

```text
P_i = P_i^0 + n_i * s_i
```

Stride 每次从就绪队列中选择 `P_i` 最小的进程，并让它增加自己的 `s_i`。这带来两个性质：

1. **低 pass 进程会被优先补上**：某一个进程的 pass 越大，它被选中的机会越少；pass 越小，越先被选中。
2. **各进程的 pass 差距有界**：每次被选中的都是当前最小值，给它增加步长后最多追到当前最大值附近，因此任意时刻最大 pass 与最小 pass 的差不会无限增大，只会保持在最大单步长 `max(s_i)` 的量级内。

随着调度次数不断增加，所有进程的 pass 都会围绕一个共同的水平线 `P*` 附近波动。也就是说，每个进程被选中的次数 `n_i` 必须使自己的累计 pass 大致达到同一个值：

```text
P_i^0 + n_i * s_i ≈ P*
```

代入 `s_i = BIG_STRIDE / w_i`：

```text
n_i ≈ (P* - P_i^0) * w_i / BIG_STRIDE
```

当初始 pass 相近或时间足够长、初始项影响可忽略时：

```text
n_i ∝ w_i
```

由于每次调度给进程分配的时间片长度相同（本实验复用 RR 的 5 tick 时间片），所以进程获得的 CPU 时间片总数与 `n_i` 成正比，即：

```text
进程 i 的时间片数 / 进程 j 的时间片数 ≈ w_i / w_j
```

CPU 时间份额近似为：

```text
CPU_i ≈ w_i / (w_1 + w_2 + ... + w_n)
```

直观理解：权重越大，`stride_step` 越小，进程每次运行后 pass 增长越慢，于是更快再次成为最小值；权重为 1 的进程每被选中一次增加 `BIG_STRIDE`，权重为 2 的进程增加 `BIG_STRIDE/2`，后者在相同总调度次数中会被选中约两倍次数，长期比例趋近 `1:2`。

这一结论依赖以下理想条件：

- 所有进程持续就绪，没有长时间睡眠或提前阻塞；
- 权重在统计窗口内保持稳定；
- 每次获得的时间片长度相同；
- 忽略整数除法的取整误差以及 `max(1, ...)` 对极端权重的修正。

本实验的 `priority` 测试中权重 1～5 的计数呈明显递增，且归一化后接近权重比例，验证了这一性质；有限窗口内的波动来自时钟粒度、采样时刻和取整误差。

---

## 七、任务三：理解调度器框架的实现

> 说明：RR 模块的完整 Prompt、Lab5/Lab6 函数对比、RR 接口实现、`make grade` 输出、RR 优缺点与拓展思考已统一放在第五章；本章聚焦调度器框架本身的六个分析问题。


### 7.1 本任务使用的完整 Prompt

```text
[PROMPT]
任务：对照 Lab5 与 Lab6 代码，回答调度框架理解题，并绘制调度流程图。

操作要求：
1. 逐项解释 sched_class 成员的职责、调用时机和函数指针带来的策略切换能力。
2. 比较 Lab5 的进程总表与 Lab6 的独立运行队列，解释链表和斜堆的用途。
3. 从 kern_entry 和 kern_init 追踪到 sched_init、proc_init、clock_init 和 cpu_idle。
4. 跟踪定时器事件、proc_tick 和 need_resched，以及 schedule 的入队、选择、
   出队、idle 兜底和 proc_run。补充 yield、wait 和 exit 路径。
5. 用一个前后实现不同的函数说明 Lab6 改动的必要性，并解释新增策略的接入方式。

[RELY]
- Lab5/Lab6 的 kern/schedule/sched.c 与 sched.h。
- kern/init/init.c、kern/process/proc.c 和 switch.S、kern/trap/trap.c。
- default_sched_class、stride_sched_class、run_queue 和 proc_struct。

[GUARANTEE]
- 分析与实际函数调用顺序一致。
- 说明 RUNNABLE、current、候选队列及 idle 的关系。
- 说明用户态返回前如何处理重调度，以及本地关中断的单核限定。

[SPECIFICATION]
Pre-Condition：框架已接入 PCB 初始化、时钟及两种调度类。
Case 1（有候选）：可运行的当前任务按需入队，选中任务摘除，必要时切换。
Case 2（无候选）：使用 idle 作为后备执行对象。
Case 3（切换调度类）：替换 sched_init 中所选实现，保持通用调用流程。
Post-Condition：报告包含接口表、Lab5 对照、流程图和切换说明。
```

### 7.2 调度类结构体分析

`struct sched_class` 定义在 `kern/schedule/sched.h`，其中 `name` 是策略名称，其余下列成员是函数指针：

| 函数指针                 | 作用                                                           | 调用时机                                                                        |
| ------------------------ | -------------------------------------------------------------- | ------------------------------------------------------------------------------- |
| `init`                 | 初始化该策略的运行队列和策略元数据                             | `sched_init()` 选定调度类后调用一次                                           |
| `enqueue`              | 把就绪进程插入策略对应的队列                                   | `wakeup_proc()` 唤醒时，或 `schedule()` 中当前进程仍为 `PROC_RUNNABLE` 时 |
| `dequeue`              | 把下一个要运行的进程从就绪队列移除                             | `schedule()` 中 `pick_next` 返回非空进程之后、真正切换之前                  |
| `pick_next`            | 按策略选择下一个进程，队列为空时返回 `NULL`                  | `schedule()` 中当前进程重新入队之后                                           |
| `proc_tick`            | 处理一次时钟 tick：递减时间片或执行策略记账                    | 定时器中断 → `sched_class_proc_tick()` → 当前非 idle 进程的 `proc_tick()` |
| `place_waking`（可选） | 进程唤醒入队前修正调度位置，例如 Stride 对齐到当前 stride 窗口 | `wakeup_proc()` 中，即将 `enqueue` 之前                                     |
| `put_prev`（可选）     | 当前任务离开 CPU 或修改权重前结算已运行时间                    | `schedule()` 当前进程入队前，以及 `sched_set_priority()` 修改权重前         |
| `reweight`（可选）     | 修改权重时修正已记录的调度量，例如 Stride 调整已累加的 pass    | `sched_set_priority()` 中，`put_prev` 之后、更新 `lab6_priority` 之前     |

使用函数指针组织接口而不是写死固定函数的原因：

1. **机制与策略分离**：`schedule()`、`wakeup_proc()` 只负责状态流转和通用步骤，不包含 RR、Stride、FIFO、SJF 的条件分支。
2. **统一多态调用**：`sched_class` 相当于 C 语言实现的虚函数表，不同策略提供不同的函数实现。
3. **便于扩展和切换**：新增算法只需新增一个 `sched_class` 实例并在 `sched_init()` 注册，不需要修改核心调度函数。
4. **可选能力隔离**：`place_waking`、`put_prev`、`reweight` 为空时跳过，不需要无关策略实现额外逻辑。

### 7.3 运行队列结构体分析

Lab5 的 `struct run_queue` 只需要支持 RR，核心字段是：

```c
list_entry_t run_list;      // 就绪链表
unsigned int proc_num;      // 就绪进程数
int max_time_slice;         // 最大时间片
```

Lab6 的 `struct run_queue` 在此基础上增加：

```c
skew_heap_entry_t *lab6_run_pool;  // Stride 斜堆根
uint32_t stride_floor;             // Stride 唤醒窗口下界
```

`proc_struct` 同时保留两套节点：

```c
list_entry_t run_link;              // RR/FIFO/SJF 链表节点
skew_heap_entry_t lab6_run_pool;    // Stride 斜堆节点
```

需要同时支持链表和斜堆的原因：

- RR、FIFO、SJF 适合链表：队尾入队、队首出队是 O(1)，SJF 扫描 `job_hint` 也直接遍历链表；
- Stride 需要反复选择 `lab6_stride` 最小的进程，斜堆插入/删除/取最小为均摊 O(log n)，比每次扫描链表更符合优先队列的需求；
- 所有调度类共用同一个 `struct run_queue` 定义，某个策略只初始化和使用自己需要的字段，其余字段闲置不影响正确性。

### 7.4 调度器框架函数在 Lab6 中的变化

#### `sched_init()`

Lab5 中调度初始化主要面对固定的就绪队列；Lab6 改为根据 `LAB6_SCHED_*` 编译宏选择 `sched_class`，初始化全局 `rq`，再调用 `sched_class->init(rq)`：

```c
#if defined(LAB6_SCHED_rr)
    sched_class = &default_sched_class;
#elif defined(LAB6_SCHED_fifo)
    sched_class = &fifo_sched_class;
#elif defined(LAB6_SCHED_sjf)
    sched_class = &sjf_sched_class;
#else
    sched_class = &stride_sched_class;
#endif

rq = &__rq;
rq->max_time_slice = MAX_TIME_SLICE;
sched_class->init(rq);
```

它只负责“选定策略对象 + 调用统一初始化接口”，不关心 RR 怎样初始化链表或 Stride 怎样初始化斜堆。

#### `wakeup_proc()`

Lab6 在唤醒流程中增加 `place_waking` 可选钩子，并通过 `sched_class_enqueue()` 入队，不再直接操作固定的就绪链表。这样唤醒逻辑不需要知道 Stride 的窗口基线或队列的底层表示。

#### `schedule()`

Lab6 的 `schedule()` 增加 `put_prev` 结算钩子，并通过 `sched_class->enqueue/pick_next/dequeue` 完成队列操作，最后用 `proc_run()` 切换。核心流程不考虑当前策略是 RR 还是 Stride，调度策略只通过函数指针参与。

解耦的关键是：**核心框架只依赖 `struct sched_class` 接口和统一的 `struct run_queue` 字段，具体排序、记账和 tick 行为由调度类自行实现。**

### 7.5 调度类初始化流程与 `default_sched_class`

内核启动流程：

```text
entry.S: kern_entry
  → 建立启动页表并跳转高地址 kern_init()
  → kern_init()
      → 清 bss、控制台、dtb_init
      → pmm_init：物理页管理、启动页表、kmalloc
      → pic_init、idt_init、vmm_init
      → sched_init()
          → 选择 sched_class
          → rq = &__rq
          → rq->max_time_slice = MAX_TIME_SLICE
          → sched_class->init(rq)
          → 打印 sched class: xxx_scheduler
      → proc_init()
          → 创建 idleproc，current = idleproc
          → kernel_thread(init_main)
              → do_fork → wakeup_proc → enqueue(initproc)
      → clock_init()
      → intr_enable()
      → cpu_idle()：检查 need_resched 并调用 schedule()
```

`default_sched_class` 的关联方式：

1. `kern/schedule/default_sched.c` 定义全局实例：

   ```c
   struct sched_class default_sched_class = {
       .name = "RR_scheduler",
       .init = RR_init,
       .enqueue = RR_enqueue,
       .dequeue = RR_dequeue,
       .pick_next = RR_pick_next,
       .proc_tick = RR_proc_tick,
   };
   ```
2. `default_sched.h` 中提供 `extern struct sched_class default_sched_class;`；
3. `sched.c` 包含 `default_sched.h`；
4. `sched_init()` 在 `LAB6_SCHED_rr` 宏生效时执行 `sched_class = &default_sched_class`；
5. 之后所有通用调度调用都通过 `sched_class->xxx()` 间接调用 `RR_xxx` 函数。

当前 Makefile 默认 `SCHED=stride`，因此不传 `SCHED` 时绑定的是 `stride_sched_class`；只有 `SCHED=rr` 构建时才会绑定 `default_sched_class`。

### 7.6 完整进程调度流程与 `need_resched`

```text
用户态进程运行
   │ 10ms 时钟中断
   ▼
trapentry.S: SAVE_ALL 保存用户 trapframe，切到内核栈
   ▼
trap(tf)
   ├─ current->tf = tf
   ├─ in_kernel = trap_in_kernel(tf)
   └─ trap_dispatch(tf)
        │ cause < 0
        ▼
interrupt_handler()
   ├─ clock_set_next_event()
   ├─ ++ticks
   └─ sched_class_proc_tick(current)
        ├─ current == idleproc → need_resched = 1
        └─ 否则 sched_class->proc_tick(rq, current)
             ├─ RR/Stride：time_slice--，耗尽置 need_resched = 1
             ├─ FIFO/SJF：batch_tick 空实现，不抢占
             └─ 其他策略按自身规则设置 need_resched
   │
   ▼
trap() 返回前：
   if (!in_kernel) {
       若 PF_EXITING → do_exit(-E_KILLED)
       若 current->need_resched → schedule()
   }
   ▼
schedule()
   ├─ 关本地中断，current->need_resched = 0
   ├─ 可选的 put_prev 结算
   ├─ current 仍为 RUNNABLE → sched_class_enqueue(current)
   ├─ next = sched_class_pick_next(rq)
   ├─ next 非空 → dequeue(next)，否则 next = idleproc
   ├─ next->runs++
   └─ next != current → proc_run(next)
        ├─ current = next
        ├─ activate_pgdir(next->pgdir)  // 切换 satp 并刷新 TLB
        └─ switch_to(&prev->context, &next->context)
   ▼
恢复现场：trapentry.S 的 RESTORE_ALL 恢复目标 trapframe，sret 返回用户态
        （新进程首次运行则通过 forkrets → __trapret 恢复新建 trapframe）
```

除时钟中断外，以下路径也会进入调度：

- `yield()`：`do_yield()` 设置 `need_resched=1`，系统调用返回用户态前由 `trap()` 调用 `schedule()`；
- `wait()`：子进程未结束时当前进程设为 `PROC_SLEEPING`，直接调用 `schedule()`；
- `exit()`：进程设为 `PROC_ZOMBIE`，唤醒父进程后调用 `schedule()`；
- `cpu_idle()`：循环检查 `current->need_resched`，必要时调用 `schedule()`。

`need_resched` 的作用是把“发现需要切换”和“真正切换上下文”分开：中断和 `proc_tick` 只设置标志，trap 返回用户态或主动阻塞等安全点再调用 `schedule()`。`schedule()` 入口负责清除该标志，避免重复触发。内核态 trap 不立即抢占，符合本实验非抢占式内核的简化设计。


---

## 八、Challenge 1：FIFO 与非抢占 SJF

### 8.1 实现概述

Challenge 1 在 `kern/schedule/batch_sched.c` 中实现，复用 RR 的链表入队和出队逻辑：

- `batch_init()`：初始化链表、清零 `proc_num`、设置 `max_time_slice`；
- `batch_enqueue()`：把进程插入链表队尾，重置非法时间片并更新计数；
- `batch_dequeue()`：从链表删除并清理 `proc->rq` 和 `proc_num`；
- `batch_tick()`：空实现，表示非抢占；
- `fifo_pick_next()`：返回队首；
- `sjf_pick_next()`：遍历就绪链表，严格按 `job_hint` 最小值选择，相等时保留先入队者。

SJF 的任务长度提示 `job_hint` 来自父进程在 `fork` 前通过 `lab6_setpriority()` 声明的值，`do_fork()` 中直接复制为子进程的 `job_hint`。这不是内核通过运行历史动态预测的长度，而是测试程序事先提供的任务长度估计。

### 8.2 实测结果

三组负载分别为 `[8,2,2,2]`、`[2,2,2,8]`、`[4,4,4,4]`：

| 工况       | 策略 | 首跑顺序 | 平均响应 ms | 平均周转 ms | 批次完工 ms | jobs/s |
| ---------- | ---- | -------- | ----------: | ----------: | ----------: | -----: |
| 长任务先到 | FIFO | 1,2,3,4  |       255.0 |       375.0 |         480 |   8.33 |
| 短任务先到 | FIFO | 1,2,3,4  |        97.5 |       215.0 |         470 |   8.51 |
| 等长       | FIFO | 1,2,3,4  |       205.0 |       342.5 |         550 |   7.27 |
| 长任务先到 | SJF  | 2,3,4,1  |       100.0 |       220.0 |         480 |   8.33 |
| 短任务先到 | SJF  | 1,2,3,4  |        97.5 |       215.0 |         470 |   8.51 |
| 等长       | SJF  | 1,2,3,4  |       205.0 |       342.5 |         550 |   7.27 |

![图 5 FIFO 与 SJF 在三组负载下的响应和周转时间](image/05-challenge-fifo-sjf.png)

长任务先到时，FIFO 先执行长任务，后面的短任务必须等待较长一段时间；SJF 先执行短任务，把平均响应从 255ms 降到 100ms，平均周转从 375ms 降到 220ms，而四种任务总工作量固定，批次完工时间仍为 480ms。短任务先到或等长场景中，两种策略首跑顺序与指标相同，说明 SJF 的优势主要体现在长任务排在前面且服务长度差异明显的批次中。

### 8.3 FIFO 与 SJF 的适用场景分析

FIFO 和非抢占 SJF 的差别，并不只是“选队首”还是“选最短”这么简单，它们适合的任务环境有比较明显的区别。

**FIFO 适合的场景：**

FIFO 最大的优点是行为可预测、实现简单，并且严格按照到达顺序服务，不会因为任务长短不同而改变先后关系。因此它比较适合以下情况：

- 一批任务的服务时间比较接近，例如同类的数据校验、日志压缩、批量文件处理，等待时间主要由任务数量决定，队首阻塞不明显；
- 系统更看重“先来先处理”的顺序公平性，例如打印队列、命令队列、流水线上的请求处理，后到的任务不能插队；
- 操作系统或设备侧希望调度开销尽量低，不希望每次都遍历队列比较任务长度；
- 任务长度未知，无法可靠估计，只能按照到达顺序推进。

但 FIFO 的弱点也很清楚：一旦一个很长的任务排在队首，后面所有短任务都会被堵住，这就是 convoy effect（队首阻塞）。如果有交互请求或紧急短任务排在长任务后面，用户的等待体验会明显变差。因此 FIFO 更适合同质化、长度接近、对到达顺序敏感的批量任务，而不是长短差异很大的混合负载。

**SJF 适合的场景：**

SJF 的目标是让短任务先完成，从而降低平均等待时间和平均周转时间。它更适合：

- 离线批处理任务，例如编译任务、视频转码、批量报表生成、科学计算作业，任务的 CPU 工作量大都能提前估算；
- 任务的服务时间可以从历史记录或用户声明中得到合理估计，例如 `schedbench` 中父进程在 `fork` 前明确给出 `work` 长度；
- 系统更关心整批任务的平均响应和平均周转，而不是严格按到达顺序执行；
- 任务之间没有强依赖顺序，允许短作业越过长作业先执行。

SJF 的局限也需要正视：它依赖长度估计，估计偏小会让长任务被误判为短任务，效果下降；如果短任务持续不断到达，长任务可能长期得不到执行，出现饥饿；此外本实验实现的是**非抢占 SJF**，如果长任务已经开始运行，后到的短任务仍然必须等长任务主动结束或让出 CPU，无法立即抢占。因此它更适合作业长度相对明确、批量提交、允许一定重排顺序的离线场景，而不适合要求严格到达顺序或交互响应的环境。

如果把它放进真实操作系统，通常会看到两种改进方向：一是用指数平均等方法根据历史运行时间动态估计下一次 CPU burst，而不是完全依赖用户声明；二是采用抢占式最短剩余时间优先（SRT）或在调度中引入 aging，降低长任务饥饿的风险。本实验选择非抢占、用户声明 `job_hint` 的简化形式，主要是为了在 uCore 的调度框架内清楚观察“任务长度信息如何影响平均响应与周转”。

### 8.4 补充验证 · 简化 CFS 的权重测试

使用 `python3 tools/run_sched_tests.py priority cfs` 运行教学版 CFS。按权重 1 至 5，五个子进程的累计循环数分别为 `296000、556000、892000、1204000、1464000`。以第一个进程为基准，比例约为 `1.00 : 1.88 : 3.01 : 4.07 : 4.95`。程序输出 `sched result: 1 2 3 4 5`，内存回收检查通过。

![图 6 简化 CFS 的权重测试与内存回收](image/06-challenge-cfs.png)

---

## 九、重要知识点与 OS 原理的对应

| 实验知识点                                       | 对应 OS 原理               | 含义、关系与差异                                                                                                                                   |
| ------------------------------------------------ | -------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `PROC_RUNNABLE`、`current`、`rq`           | 进程状态机与就绪队列       | 实验中 RUNNABLE 包括等待运行和正在运行；`current` 指向正在运行的进程，通常不在就绪队列中。原理中会进一步区分新建、就绪、运行、阻塞、终止等状态。 |
| `proc_list` 与 `run_queue`                   | 进程管理与调度队列分离     | `proc_list` 维护系统全部进程，`run_queue` 只维护等待 CPU 的进程；分离使调度器不必扫描全部进程。                                                |
| 时钟 tick 与 `need_resched`                    | 抢占式调度与延迟调度       | 时钟中断只设置重调度请求，trap 返回用户态前再调用 `schedule()`。原理中还会讨论抢占内核、实时抢占和调度延迟。                                     |
| `switch_to`、`trapframe`、`satp`           | 上下文切换和地址空间切换   | 实验分别保存内核上下文和用户 trapframe，并在切换时更新 satp、刷新 TLB。原理中还包括 FPU/SIMD 状态、缓存和 TLB 代价。                               |
| RR 链表与时间片                                  | 时间片轮转调度             | 实验用离散 tick 实现等权任务近似均分；原理中时间片大小、响应时间和切换开销之间的权衡更一般。                                                       |
| Stride、`lab6_stride`（pass）、`stride_step` | 比例份额调度               | 权重决定步长，累计 pass 最小者优先；实验通过整数除法和模差比较实现，原理中常以更一般的公平队列、加权公平排队和虚拟时间讨论。                       |
| 斜堆                                             | 优先队列/最小堆            | 实验用斜堆作为 Stride 的最小键优先队列；原理中可用二叉堆、红黑树等实现，斜堆特点是无平衡因子、靠合并自调整。                                       |
| `struct sched_class`                           | 调度机制与策略分离         | 实验中一次启动选择一种调度策略；真实操作系统可同时为不同任务类别提供多种调度类。                                                                   |
| FIFO/SJF 与 `job_hint`                         | 批处理调度与任务长度估计   | 实验用用户声明长度演示 SJF 对平均周转的改善；原理中 SJF 需要估计 CPU burst，并存在饥饿、非抢占与抢占式变体（SRT）等讨论。                          |
| 异常/trap 路径                                   | 中断、系统调用与特权级切换 | 实验中用户态通过 `ecall` 进入内核、写时复制通过页异常处理；原理中还包括中断上半部/下半部、缺页处理和信号等机制。                                 |

---

## 十、OS 原理中重要但本实验未对应的知识点

1. **多核调度与 SMP 同步**包括每 CPU 运行队列、跨核迁移、IPI 重调度、负载均衡、CPU 亲和性、锁顺序和缓存一致性。本实验只有单 hart、全局 `current` 和 `__rq`，不涉及多核竞争。
2. **实时调度与可调度性分析**如 EDF、RMS、截止时间保证、优先级反转、优先级继承和优先级天花板。本实验的 RR、Stride、FIFO、SJF 都是通用分时/批处理策略，没有时间约束和实时保证。
3. **现代公平调度器与组调度**如 Linux CFS/EEVDF 的红黑树、虚拟运行时间、唤醒抢占、任务组层级和 cgroup CPU 配额。本实验的 Stride 体现了比例份额思想，但没有实现生产级公平调度器的完整机制。
4. **交互式调度与睡眠奖励**原理中会根据进程睡眠/IO 等待情况调整优先级或虚拟时间，以改善桌面交互体验；本实验的 `place_waking` 只做窗口/基线修正，没有完整的交互启发式。
5. **动态任务长度预测**SJF 在真实系统中很难提前获得准确 CPU burst，通常需要用历史运行时间做指数平均预测，或采用多级反馈队列；本实验使用用户声明的 `job_hint` 简化了问题。
6. **调度器性能与可观测性**包括上下文切换耗时、调度延迟、每进程运行时间统计、缓存/NUMA 迁移代价和调度器 trace。本实验只通过 `ticks` 和用户计时观察调度现象，没有独立测量切换成本和硬件性能计数器。
7. **优先级老化、饥饿避免和公平性指标**
   原理中会讨论 aging、多级反馈队列、公平性度量和响应比；本实验的 FIFO/SJF 非抢占实现没有 aging 机制，SJF 在持续短任务到达时可能使长任务饥饿。

---

## 十一、总结

本实验先恢复 Lab 2～Lab 5 的内存、页表、trap 和进程管理基础，再通过 `struct sched_class` 和 `struct run_queue` 建立统一调度框架。RR 展示了链表加时间片的基本轮转，Stride 通过斜堆和累计 pass 实现权重比例分配；Challenge 1 则在相同框架下实现 FIFO 与非抢占 SJF，并通过 `schedbench` 对比了任务长度信息对响应和周转的影响。

从工程实现看，最重要的收获是：调度器核心流程应保持稳定，具体策略通过函数指针表接入；从原理理解看，RR、Stride 和 SJF 分别体现了公平轮转、比例份额和最短作业优先三种不同的调度目标，而真实操作系统还需要进一步考虑多核、实时性、交互响应、任务长度预测和饥饿避免等问题。
