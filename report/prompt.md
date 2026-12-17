# Lab 6 AI 协作提示词汇总

| 成员 | 负责内容 | 对应提示词 |
|---|---|---|
| 2412930-林永圣 | 前序代码迁移、调度框架、PCB 与时钟中断 | 提示词 1～2 |
| 2414063-尹天宇 | Round Robin、FIFO 与 SJF 调度对照 | 提示词 3～4 |
| 2412763-王泽鼎 | Stride Scheduling、简化 CFS | 提示词 5～6 |

---

## 提示词 1：补齐前序实验并接入调度框架

**负责人：2412930-林永圣**

```text
[PROMPT]
任务：以课程 lab6.zip 为基线，迁移 Lab2～Lab5 的依赖，完成 proc.c 的
lab6 function1-1 与 trap.c 的 lab6 function1-2。这两处均标注学号 2412930。

操作要求：
1. 检查 Lab2～Lab5 占位符，补齐物理页分配、Sv39 映射、Trap 入口和恢复、
   fork/exec/wait/exit、系统调用和上下文切换。
2. 保留 Lab6 的优先级和计时系统调用、调度类接口及评分注入位置。
3. alloc_proc 成功时初始化 rq、run_link、time_slice、lab6_run_pool、
   lab6_stride 和 lab6_priority。分配失败时返回 NULL。
4. IRQ_S_TIMER 每次重新设定事件并只增加一次 ticks。只有 current 有效时才
   调用 sched_class_proc_tick(current)。保留其他中断分支。
5. 使用单 hart QEMU 编译和启动验证。记录移植中的真实编译和运行故障。

[RELY]
- 前序实验已通过的 first-fit、页表、Trap、COW 和进程控制实现。
- struct proc_struct、struct trapframe、list_init、skew_heap_init。
- clock_set_next_event、ticks、sched_class_proc_tick 和 trap 返回路径。

[GUARANTEE]
- 恢复前序接口，保留课程注释和测试断言。
- PCB 的新字段有确定初值，分配阶段不会将进程加入运行队列。
- 定时器能够连续触发，时钟处理通过框架分派节拍。

[SPECIFICATION]
alloc_proc：
Pre-Condition：内核堆接口已初始化。
Case 1（分配成功）：rq=NULL，run_link 为独立节点，斜堆节点为空，
time_slice=0，lab6_stride=0，lab6_priority=1。
Case 2（分配失败）：返回 NULL，未访问未分配的 PCB。
Post-Condition：返回值可交给原进程创建路径。

interrupt_handler：
Pre-Condition：tf 保存本次中断原因，current 可能为空。
Case 1（定时器且 current 有效）：预约下一次事件，ticks 加 1，转发一次节拍。
Case 2（定时器且 current 为空）：只预约事件和更新 ticks。
Case 3（其他中断）：保留相应分支原来的处理。
Post-Condition：无论选择 RR 或 Stride，定时器分支使用同一个节拍入口。
```

## 提示词 2：解释启动、就绪队列和调度流程

**负责人：2412930-林永圣**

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

## 提示词 3：Round Robin 调度算法

**负责人：2414063-尹天宇**

```text
[PROMPT]
任务：在 kern/schedule/default_sched.c 的 lab6 function2 实现 RR，
用学号 2414063 保留标记，并通过 default_sched_class 注册五个接口。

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

## 提示词 4：FIFO、SJF 与定量对照

**负责人：2414063-尹天宇**

```text
[PROMPT]
任务：在现有调度类接口下实现非抢占 FIFO 和 SJF，加入同负载的 QEMU 对照测试。

操作要求：
1. 复用 RR 的侵入式链表维护。FIFO 选择队首，SJF 选择已知 CPU burst 提示最短
   的任务，提示长度相同则按入队顺序。
2. 让测试程序在 fork 前声明长度，使子任务首跑前已有提示。
3. 构建长任务先到、短任务先到和同长三组工作负载。记录到达、首跑与结束时间。
4. 计算平均响应、平均周转、批次完工时间和吞吐率，说明计时粒度。

[RELY]
- 默认调度类的链表接口、do_fork、gettime_msec 和 waitpid。
- 单 hart QEMU、schedbench 的定长计算循环。

[GUARANTEE]
- 两种调度器使用同一组输入，节拍不会因时间片耗尽强制抢占批处理任务。
- 测试结果可重跑，保留足以核算指标的原始数据。

[SPECIFICATION]
Pre-Condition：每组有四个任务，服务长度已通过测试程序声明。
Case 1（长任务先到）：FIFO 先运行长任务，SJF 先运行短任务。
Case 2（短任务先到或全部等长）：首跑顺序一致。
Case 3（同隔离配置对照）：分别报告两种算法的响应和周转。
Post-Condition：据实分析队首阻塞、同长度场景与 SJF 的适用条件。
```

## 提示词 5：Stride Scheduling 调度算法

**负责人：2412763-王泽鼎**

```text
[PROMPT]
任务：在 kern/schedule/default_sched_stride.c 的 lab6 function3 实现 Stride，
标记填 2412763，导出 stride_sched_class，并让默认启动使用 Stride。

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

## 提示词 6：简化 CFS 与权重验证

**负责人：2412763-王泽鼎**

```text
[PROMPT]
任务：依据 Linux 内核的经典 CFS 设计，为单核 uCore 增加可选择的教学实现。

操作要求：
1. 使用 rdtime 计量运行时间，tick 与离开 CPU 时更新 vruntime。
   按参考权重除以任务权重进行归一化，防止重复结算同一段时间。
2. 按最小 vruntime 选择任务，相同值按入队编号排序。
3. 维护单调 min_vruntime，新任务和睡眠唤醒任务用该基线约束累计值。
4. 为定时抢占设粒度，避免非常小的虚拟时间差立即触发切换。
5. 用 priority 和 schedbench 验证权重及响应，说明与 Linux 实现的差异。

[RELY]
- Linux 官方 CFS 设计文档、RISC-V 时间计数器。
- uCore 调度类、斜堆和现有用户态测试程序。

[GUARANTEE]
- 高权重进程在同样的实际运行时长下积累较少的虚拟时间。
- 等待堆保存稳定的排序键，运行任务在出队后记账。

[SPECIFICATION]
Pre-Condition：单核系统采用同一个时间计数源，运行任务的权重为正。
Case 1（存在多个任务）：选择最小 vruntime，粒度达到时再触发重调度。
Case 2（睡眠任务变为就绪）：旧值低于基线时提升至 min_vruntime。
Case 3（运行中修改权重）：先按旧权重结算已运行区间，再使用新权重。
Post-Condition：完成 QEMU 权重与批量实验，独立说明实现、原理和实测限制。
```
