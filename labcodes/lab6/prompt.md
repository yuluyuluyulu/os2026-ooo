# Lab 6 Spec 与完整提示词

本文记录本次 AI 协作所用的实现规格和可复用的完整提示词。规格先写接口、输入和状态不变量，再给出验收条件。提示词在规格基础上补充目录、允许复用的接口和需要回答的观察问题。

## 前序实验补全

**Spec**
逐个核对 Lab 6 压缩包中前序实验的占位符。页分配、Sv39、进程切换、系统调用与用户程序装载来自已有通过测试的 Lab 5 实现。Lab 6 的新增字段、定时器接口、系统调用号和默认用户程序必须保留。

**Prompt**

> 阅读本组 Lab 2 至 Lab 5 已有代码、提示词及 Lab 6 指导书。以 `labcodes/lab6` 为修改范围，找出 `lab2` 到 `lab5` 标记的缺失实现。补齐 first-fit 页分配、物理页初始化、页表映射与复制、trap 入口与返回、上下文切换、系统调用、PCB 和 fork/exec/wait/exit。逐项检查 `sscratch` 与用户栈切换、S/U 态 trap 返回、COW 写缺页、页引用及资源回收。保留 Lab 6 已有的定时器、优先级系统调用、默认 `priority` 工作负载以及评分注入接口。对已有实现和框架差异只做兼容性改动，保留课程注释，编译后记录真实报错和修正。

## 模块一 · 调度框架

### 任务一 · PCB 初始化

**Spec**
`alloc_proc()` 分配失败返回 `NULL`。成功时保持前序 PCB 字段初始化，设置 `rq=NULL`、独立的 `run_link`、零时间片、空斜堆节点、零 stride 与默认权重 1。入队由首次唤醒触发。

**Prompt**

> 在 `kern/process/proc.c` 的 `lab6 function1-1` 位置补齐 `alloc_proc()`。阅读 `proc.h`、`list.h` 和 `skew_heap.h`，在成功分配 PCB 的路径上把 `rq` 置空，用 `list_init` 和 `skew_heap_init` 初始化节点，把 `time_slice`、`lab6_stride` 置零，把 `lab6_priority` 设为 1。分配失败时直接返回原结果。保留已有 PCB 初始化、函数签名和注释，使用学号 2412930。初始化阶段不调用入队接口。给出创建到首次入队的调用路径。

### 任务二 · 时钟中断

**Spec**
每次 `IRQ_S_TIMER` 都重新设定定时器并累加一次 `ticks`。当 `current` 有效时调用 `sched_class_proc_tick(current)`。非定时器中断及统一 trap 返回逻辑继续走原有路径。

**Prompt**

> 在 `kern/trap/trap.c` 的 `lab6 function1-2` 标记处恢复并更新 `interrupt_handler()`，保留 Lab 3 的其他中断分支。Supervisor timer 分支依次调用 `clock_set_next_event()`、递增 `ticks`、在 `current != NULL` 时调用 `sched_class_proc_tick(current)`。保留周期统计输出和 trap 退出点的 `need_resched` 判断，不在中断分支直接切换。保留课程标记并填写 2412930。结合 idle、用户态时钟抢占和内核态 trap 说明入口差异。

### 任务三 · 框架理解

**Spec**
对照 Lab 5 代码与 Lab 6 源码，给出调度类所有回调、队列字段和实际调用时机，描述启动、唤醒、时钟抢占、切换策略和 idle 兜底路径。

**Prompt**

> 对照本组 Lab 5 的 `sched.c/.h` 与 Lab 6 的 `sched.c/.h`、`init.c`、`proc.c`、`trap.c`。说明调度类中各函数指针的作用、直接调用者和约束，指出 Lab 5 是否存在独立的 `run_queue`，解释 Lab 6 两种队列的数据结构和对应策略。按照代码顺序绘制启动与调度流程图，覆盖定时器的重设、节拍转发、`need_resched`、当前任务重新入队、选择与出队、idle 兜底、`proc_run` 与 trap 返回。说明增加新策略需修改的最小位置，并区分启动时选择和运行时切换。

## 模块二 · Round Robin

**Spec**
提供五个课程接口。队尾入、队首选、摘除时重置侵入式节点。`rq` 指针与计数同步。时间片耗尽或超限时补足，否则保留剩余时间。重复入队和错误出队触发断言。空队列返回 `NULL`。idle 由框架处理。

**Prompt**

> 在 `kern/schedule/default_sched.c` 的 `lab6 function2` 标记处实现 `RR_init`、`RR_enqueue`、`RR_dequeue`、`RR_pick_next` 和 `RR_proc_tick`，以 `RR_scheduler` 名称导出 `default_sched_class`，标记填 2414063。使用已有 doubly linked list 和 `le2proc`。队列初始为空，入队用 `list_add_before` 放在尾部，要求节点独立且 `proc->rq == NULL`。若 `time_slice <= 0` 或大于 `max_time_slice` 则恢复最大时间片，其余情况保存余额。选择时只读队首，出队用 `list_del_init` 并清理 `rq` 和计数。tick 只递减正时间片并在耗尽时设置 `need_resched`。保证 idle 由通用框架处理，不能改评分断言。以 RR 启动运行 `make grade` 和 `priority`，记录评分与五个相同 CPU 工作负载的轮转现象。说明优先级 RR 的多队列、同级 FIFO、饥饿控制和 SMP 需要的同步接口。

## 模块三 · Stride Scheduling

**Spec**
维护斜堆根、进程入队状态及计数。每次选当前最小 stride，给中选任务累加正步长，再由框架出队。32 位模差需要保持活动队列半环不变量。新进程和睡眠唤醒按当前基线放置。零权重视为 1，极大权重也至少推进 1。

**Prompt**

> 在 `kern/schedule/default_sched_stride.c` 的 `lab6 function3` 实现 `proc_stride_comp_f`、`stride_init/enqueue/dequeue/pick_next/proc_tick`，导出名为 `stride_scheduler` 的 `stride_sched_class`，标记填 2412763。使用 `skew_heap_insert/remove/init`，所有修改都保存返回的新根。比较器必须返回 -1、0 或 1，采用无符号模差判断先后，`BIG_STRIDE=0x7fffffffU` 约束活跃 stride 差值。使用正步长 `max(1,BIG_STRIDE/max(1,priority))`。仅更新即将由框架摘除的根节点，摘除后清理节点和 `rq`。解释长时间睡眠的旧 stride 如何失效，给出可选唤醒钩子按队列基线重新放置。节拍延续剩余时间片机制。把 Stride 设为默认调度类，同时可用构建参数回到 RR。以官方评分和 `priority.c` 的实际输出验收，解释固定权重且持续就绪时运行片数为何趋近权重比例。

## 扩展练习

### Challenge 1 · FIFO 和 SJF

**Spec**
提供可独立选择的非抢占 FIFO 与 SJF。FIFO 依照就绪顺序，SJF 根据显式的 CPU burst 提示选择最短项，等提示按 FIFO。用长任务先到、短任务先到和等长批次对照，计算响应、周转、完工时间与吞吐率。

**Prompt**

> 在现有调度类框架中增加 FIFO 与非抢占 SJF。复用 RR 的侵入式链表状态维护，tick 仍递增全局时间，但不因时间片强制抢占这两个策略。SJF 使用 fork 时已知的正整数任务长度提示，同值保持队列顺序。提供三组用户态固定工作量程序与统一 QEMU 运行脚本，保证每组各策略的任务输入和计时口径相同。输出每个任务的创建、首跑和结束时间，定量分析长任务先到时的队首阻塞、等长任务和短任务先到时的差异。

### Challenge 2 · CFS

**Spec**
实现以虚拟运行时间为主键的单核简化 CFS。根据实际运行时长和权重更新虚拟时间。基于单调最小运行时间安置唤醒任务。平值稳定排序，使用抢占粒度控制切换。

**Prompt**

> 阅读 Linux 官方 CFS 调度器设计文档，在 uCore 增加可编译切换的教学版 CFS。用 RISC-V 时间计数器在 tick 和离开 CPU 时对 `vruntime` 记账，保证同段时间只累计一次。按最小 `vruntime` 选任务，同值按入队序号排序。维护单调 `min_vruntime`，防止长睡任务持有过早的虚拟时间。用斜堆维护就绪任务，并解释与 Linux 红黑树和更精细抢占规则的差异。运行原 `priority` 权重工作负载及统一批量测试，将实现、原理与实际量化结果写进本地 `challenge.md`。
