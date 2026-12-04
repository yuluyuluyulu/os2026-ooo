# Lab 6 实验报告 · 进程调度

小组成员为林永圣（2412930）、尹天宇（2414063）、王泽鼎（2412763）。三人平均分工，分别负责调度框架、Round Robin、Stride Scheduling，共同核对扩展实验与测试证据。

课程任务与验收要求见 [Lab 6 练习](http://oslab.mobisys.top/lab2026/_book/lab6/lab6_2_1_exercises.html) 和 [实验报告要求](http://oslab.mobisys.top/lab2026/_book/lab6/lab6_5_labs_requirement.html)。

## 一、实验整体逻辑

我把本实验理解为从「进程可以运行」逐步过渡到「决定哪个进程运行、何时换人、CPU 如何分配」。先补齐 Lab 2–5 的页分配、页表、trap、fork/exec/wait/exit 和上下文切换，使测试程序可以创建、运行和回收。再给 PCB 和时钟中断接入调度框架，建立进程在等待队列、CPU 和就绪队列之间移动的规则。RR 用 FIFO 队列和时间片展示轮流执行。Stride 保留时间片驱动，把选人规则改为最小累计 stride，让 CPU 份额随权重变化。最后再沿用相同接口验证 FIFO、SJF 和简化 CFS。

本实验固定使用单核 QEMU。默认采用 Stride，也可用 `SCHED=rr`、`fifo`、`sjf`、`cfs` 构建。策略选择发生在内核启动时。

## 二、模块一 · 调度器框架

### PCB、定时器与上下文切换

| 核心函数 | 行为和约束 |
| --- | --- |
| `alloc_proc()` | 初始化状态、PID、页表和全局进程链表节点。Lab 6 再把 `rq` 置空，把 `run_link` 初始化成自环，把斜堆节点清空，设置 `time_slice=0`、`lab6_stride=0`、`lab6_priority=1`。分配失败返回空指针。 |
| `interrupt_handler()` | S 态时钟事件先预约下一次中断，再递增 `ticks`。存在 `current` 时把节拍交给 `sched_class_proc_tick()`。idle 中断路径只提出重调度请求。 |
| `wakeup_proc()` | 关本地中断，把阻塞或新建进程标记成可运行，清除 `wait_state`。当前进程无需入队，其他进程按策略放置后加入就绪队列。对已可运行的任务保留原有诊断，避免重复入队。 |
| `schedule()` | 关本地中断，清除当前任务的 `need_resched`，按需结算 CPU 时间，将仍可运行的当前任务放回队列。选中的任务出队，空队列选 idle。更新被选任务的 `runs`，需要切换时调用 `proc_run()`。 |
| `proc_run()` / `switch_to()` | `proc_run()` 更新 `current` 并切换 `satp`、刷新 TLB。汇编 `switch_to()` 保存和恢复内核上下文。若从 trap 返回，`trapentry.S` 根据 trapframe 恢复寄存器与返回地址，最后执行 `sret`。 |

### 调度类与队列

| `struct sched_class` 成员 | 调用时机 |
| --- | --- |
| `name` | 策略名称，启动时打印。 |
| `init` | `sched_init()` 选定策略和队列后调用，初始化策略的数据结构及状态。 |
| `enqueue` | 非 idle 进程唤醒时，或仍可运行的当前任务进入 `schedule()` 时调用。 |
| `dequeue` | `schedule()` 选出某个队列内的进程后立即调用，使运行中的进程与就绪队列成员分开。 |
| `pick_next` | 当前进程按需重新入队后调用。没有就绪任务时返回 `NULL`。Stride 在这里给即将被移除的根增加步长。 |
| `proc_tick` | 时钟中断经统一包装转发给当前非 idle 任务。用完时间片或满足策略抢占条件时置位 `need_resched`。 |
| `place_waking` | 本实现的可选接口，在新就绪进程入队前处理策略相关的基线。 |
| `put_prev` | 本实现的可选接口，CFS 在离开 CPU 和改变权重前结算已运行时长。 |
| `reweight` | 本实现的可选接口，Stride 在当前进程更改权重时调整本次已经收取的步长。 |

前序 Lab 5 的两个接口 `wakeup_proc()` 和 `schedule()` 已有实现。唤醒只修改进程状态，调度时从 `proc_list` 对候选进程做线性扫描，没有单独的 `struct run_queue`。Lab 6 的 `proc_list` 继续管理进程生命周期，运行队列只维护待运行成员。它使用 `proc_num` 统计就绪数，`max_time_slice` 保存时间片上限。RR 用 `run_list` 在常数时间内实现队尾进、队首选。Stride 用 `lab6_run_pool` 的斜堆根直接取得最小值，插入与删除则通过合并子堆实现。两种表示共存于队列结构，每个策略只维护自己的表示。

以 `schedule()` 为例，Lab 5 从进程总表中扫描下一项。Lab 6 改为当前可运行任务入队、策略选人、所选任务出队。沿用旧扫描会绕过 RR 的稳定队尾顺序与 Stride 堆顶，也无法让运行队列准确反映等待 CPU 的进程。函数指针把框架的状态流转与策略的排序规则放在不同层。新增策略时实现约定接口、导出调度类，并在 `sched_init()` 与构建参数中注册即可。陷入处理和上下文切换继续用同一条路径。

### 启动与调度流程

`kern_entry` 设置 Sv39 页表和栈后跳到 `kern_init()`。初始化顺序为控制台、DTB、物理内存、中断控制器与 trap 向量、虚拟内存、`sched_init()`、`proc_init()`、时钟，然后打开中断并进入 `cpu_idle()`。`sched_init()` 设置全局 `rq` 指向静态队列，选择要安装的调度类。RR 构建取 `&default_sched_class`，Stride 构建取 `&stride_sched_class`。随后调用类的 `init()`。`proc_init()` 创建 idle，并通过启动 init 线程触发首个普通任务入队。

```mermaid
flowchart TD
    A["S 态定时器中断"] --> B["trapentry 保存 trapframe"]
    B --> C["trap 分派到 interrupt_handler"]
    C --> D["预约下次事件并递增 ticks"]
    D --> E["sched_class_proc_tick"]
    E --> F["普通任务执行 proc_tick，idle 请求重调度"]
    F --> G{"回到用户态且 need_resched 已置位？"}
    G -- 否 --> H["恢复现场并 sret，idle 可在自己的循环中调度"]
    G -- 是 --> I["schedule 关本地中断并清除请求"]
    P["首次启动 idle、主动 yield、wait 阻塞、exit"] --> I
    I --> J["结算已运行时间，可运行的非 idle 当前任务入队"]
    J --> K["pick_next"]
    K --> L{"找到就绪任务？"}
    L -- 是 --> M["dequeue"]
    L -- 否 --> N["选择 idleproc"]
    M --> O["更新 runs，若目标不同则 proc_run"]
    N --> O
    O --> Q["switch_to。恢复该任务的内核续点或 trap 返回"]
```

`need_resched` 是延迟处理的请求位。对用户态的时钟抢占发生在 `trap()` 返回用户态之前，内核态 trap 本身不强制切换。主动让出、等待阻塞和退出也能从各自流程进入调度。

## 三、模块二 · Round Robin

`RR_init` 建立链表哨兵并将计数清零。入队用 `list_add_before` 把任务加在哨兵前，也就是队尾。新任务或耗尽、超限的时间片恢复为 5 tick。合法的正余额保留。入队断言要求 `rq == NULL` 且节点处于独立状态。选人用 `list_next` 看队首，遇到哨兵时返回 `NULL`。出队用 `list_del_init` 摘下并重置节点，同时清空 PCB 的 `rq`，再减少计数。tick 只递减正时间片，耗尽时提出重调度。通用框架处理 idle 和空队列。

RR 的优点是等权 CPU 密集型任务轮流获得服务，队列操作简单。比如同时有四个持续就绪任务，最后入队任务通常要等前面三段时间片。缩短时间片可改善首次响应，但会增加上下文切换及缓存、TLB 重建成本。延长时间片可减少这些开销，交互任务却可能长时间等待。优先级 RR 的提示词可加上「按优先级分层、同级队尾入和队首出、先选最高非空级、规定唤醒抢占与 aging」。当前实现只有全局 `current`、全局队列和本地关中断。若要支持 SMP，提示词还须指定每 hart 的 `current/idle`、队列锁和锁顺序、跨核心迁移原子性、负载均衡及远端重调度通知。

## 四、模块三 · Stride Scheduling

`stride_enqueue/dequeue` 通过斜堆函数维护根及计数。选择时读出根进程，按 `pass_i=max(1, BIG_STRIDE/max(1, priority_i))` 累加。框架随即移除该根，使已改变的键不参与下一次选人。在斜堆实现中，比较器需要返回精确的 `-1/0/1`。可以用 32 位无符号差比较环上的顺序，前提是活动键之间的距离小于半环。这里的最大步长为 `0x7fffffff`。每次只有最小键前进至多一个最大步长，因此已有任务保持在这一区间。新任务和睡醒任务放在队列基线，旧的模值不会破坏这个不变量。例如比较 `0xfffffffe` 与 `0x00000002` 时，前者离后者差 4，应优先选前者。

在一组固定权重、持续就绪且用完整时间片的进程中，设第 `i` 个任务被选 `n_i` 次，它的累计值约为 `初值 + n_i * BIG_STRIDE / priority_i`。由于最大和最小累计值的差受单步上界约束，运行时间足够长时，这个有限差在总累计量中的占比趋近零。于是 `n_i / priority_i` 近似相等。极大权重导致的步长取整、动态到达和提前阻塞均会影响有限窗口内的计数。当前进程在首个时间片内修改权重时，调度类会修正该次已经记账的步长，避免五个子进程一开始就一律按权重 1 支付整步。

## 五、Spec、Prompt 与调试记录

本次对每个练习先写接口职责和不变量，再把允许复用的结构、边界输入和验收命令加进提示词。模块一把分配失败路径、idle 和 trap 安全点写清楚。RR 明确 FIFO 队列与链表字段同步。Stride 明确模差、斜堆比较器返回值、零权重和入队基线。完整文本可在 [Spec 与提示词](prompt.md) 中逐项核对。

| 复现现象 | 定位与修正 |
| --- | --- |
| AI 草稿把 Lab 6 PCB 字段放在分配成功分支之外 | 静态检查发现 `kmalloc` 失败会解引用空指针。把新增字段和节点初始化移回成功分支。 |
| 交叉汇编拒绝 `csrw sscratch, t01:`，C 编译报告声明不匹配 | 移植时发现局部标签与上一条指令粘在同一行。将 `1:` 独立成行，补回 Lab 6 的 `proc.h` 引用，并统一 `free_area` 的声明和定义。 |
| 首次 QEMU 评分没有进入内核，串口停在 OpenSBI | 启动参数使用通用 loader 写入镜像，固件报告下一阶段地址为 0。使用 `-kernel` 把镜像交给 QEMU 的 RISC-V 启动路径，并沿用 Lab 5 的临时物理映射让写入 `satp` 后仍能完成高地址跳转。 |
| 启动修复后，官方评分仍缺少两套调度器的通过记录 | 官方评分将局部 `run_queue` 清零后直接调用 `RR_init` 并断言最大时间片。仅在 `sched_init` 设置上限会触发断言。让 RR 和 Stride 的 `init` 在独立运行时也设置标准上限。 |
| 原始 `priority.c` 读到未初始化的局部变量 | 给循环负载中的 `volatile int j` 初始化为 0，保留计算与采样流程。 |

## 六、实测结果及截图

两种启动配置均运行课程 `make grade`。两套调度类的注入单元测试、用户态 `priority` 测试和启动及回收输出检查均通过。

| 评分命令 | 实际输出 |
| --- | --- |
| `make grade SCHED=rr` | RR Scheduler OK，Stride Scheduler OK，`Total Score: 60/60` |
| `make grade SCHED=stride` | RR Scheduler OK，Stride Scheduler OK，`Total Score: 60/60` |

[RR 评分日志](evidence/grade-rr.log) · [Stride 评分日志](evidence/grade-stride.log)

| QEMU 调度器 | 权重 1 到 5 的五个子进程累计循环数 | `sched result` |
| --- | --- | --- |
| RR | 868000、880000、892000、884000、816000 | `1 1 1 1 1` |
| Stride | 316000、532000、852000、1124000、1392000 | `1 2 3 4 4` |

RR 的五个计数相近，体现出同类 CPU 密集任务轮流获得时间片，`lab6_priority` 对 RR 的入队次序没有影响。Stride 的循环数随权重增加，原始计数以权重 1 为基准约为 `1.00 : 1.68 : 2.70 : 3.56 : 4.41`。窗口约 2 秒，计数每 4000 次检查一次时间，结果体现的是有限窗口下的比例趋势。增加测试时长可减少首次调度和结束采样所占的比例。两次均出现 `all user-mode processes have quit.` 和 `init check memory pass.`。

[RR QEMU 日志](evidence/priority-rr.log) · [Stride QEMU 日志](evidence/priority-stride.log)

两个 Challenge 均在 QEMU 验证。FIFO、SJF、RR、Stride、CFS 分别运行长任务先到、短任务先到和等长三组批次。长任务先到时，FIFO 和 SJF 的平均周转分别为 375 ms 和 220 ms，CFS 的权重试验输出 `1 2 3 4 4`。

[FIFO 原始日志](evidence/schedbench-fifo.log) · [SJF 原始日志](evidence/schedbench-sjf.log) · [CFS 权重日志](evidence/priority-cfs.log)

测试用的是 WSL 下的 RISC-V 交叉工具链及 QEMU 7.0.0。截图命令、保留输出和实时 QEMU 操作见 [截图步骤](screenshot-steps.md)。

## 七、与 OS 原理的对应

| 实验知识点 | 对应原理与差异 |
| --- | --- |
| `state`、`run_queue`、`proc_list` | 进程状态机和就绪队列描述了进程可运行、阻塞、退出时的流转。实验中的 `PROC_RUNNABLE` 包含待运行和正在运行，后者由 `current` 表示并通常不在就绪队列里。 |
| `need_resched` 与时钟 tick | 周期中断推动抢占，标志把提出请求与真正进行上下文切换分开。本实验把用户抢占放到 trap 返回前，内核线程在约定的安全点调度。 |
| `proc_run`、`switch_to` 与 trapframe | 上下文切换保存执行所需的状态。实验将调度器使用的内核上下文和 trap 保存的用户寄存器分开。切换地址空间还需要更新页表并刷新 TLB。 |
| RR 的 FIFO 链表和时间片 | 对等权、长时间就绪任务实现近似均分。实验按离散节拍计量，短于一个 tick 的活动难以从 RR 计数中分辨。 |
| Stride 的步长与最小值堆 | 比例份额调度以权重决定长期 CPU 服务率。Stride 用确定的累计步长逼近比例。理论推导假设权重稳定且任务持续就绪。 |
| 调度类接口 | 调度机制处理状态和切换，调度策略决定候选顺序。本实验每次启动安装一种策略，真实系统可对多种进程类型同时提供不同策略。 |

本次没有对照实现的 OS 知识点包括多核调度的跨 CPU 迁移、负载均衡和亲和性，实时调度中的 EDF/RMS 与可调度性证明，带锁进程间的优先级反转与继承，以及 CGroup 层级配额与跨组 CPU 公平性。缓存和 TLB 在本实验中涉及切换代价，但未独立测量 NUMA、缓存亲和性或迁移开销。
