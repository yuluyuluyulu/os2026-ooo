# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
|------|------|
| **实验名称** | Lab 4：页映射管理与内核线程管理 |
| **小组成员** | 2412930-林永圣、2414063-尹天宇、2412763-王泽鼎 |
| **实验日期** | 2026-11-10 |

### 小组分工

| 成员 | 负责的练习/模块 |
|------|----------------|
| 2412930-林永圣 | Lab2/Lab3 依赖接入；页映射、引用计数及分配失败回滚 |
| 2414063-尹天宇 | PCB 初始化、内核线程创建与首次运行现场构造 |
| 2412763-王泽鼎 | 调度、上下文切换及运行验证 |

---

## 一、实验目的

本实验的主要目的是：

1. 理解 Sv39 多级页表，完成物理页与虚拟地址之间的映射维护。
2. 理解页引用计数和 TLB 失效的作用，正确处理映射替换、重复撤销和内存不足。
3. 理解进程控制块、内核栈、Trap frame 与软件上下文的分工。
4. 掌握 idleproc 和 initproc 的初始化，以及内核线程的创建流程。
5. 理解协作式调度与 RISC-V 上下文切换，完成内核线程首次启动和多次切换。
6. 通过明确前提、依赖、不变量与失败分支编写 spec 和提示词，并以实际运行结果检验实现。

---

## 二、实验环境

### 2.1 软件与工具链

| 组件 | 版本/配置 |
|------|-----------|
| 宿主环境 | Windows + WSL2 Ubuntu 22.04 |
| 交叉编译器 | `riscv64-unknown-elf-gcc 15.1.0` |
| 模拟器 | `qemu-system-riscv64 7.0.0`，virt，单 hart，默认 128 MiB |
| 固件 | OpenSBI v1.0 |
| 目标架构 | RV64，Sv39，4 KiB 基本页 |
| 构建与调试 | GNU Make、Python 3、`riscv64-unknown-elf-gdb` |
| 实验代码 | 课程提供的 `lab4.zip`，内部目录为 `lab4_new/` |

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

本实验围绕“如何让已有内存管理和异常处理能力的内核创建并运行多条内核线程”展开。

```text
Lab2 页分配器与 Lab3 Trap 处理
    ↓ 接入 Lab4 框架
page_insert / page_remove 维护页映射和引用计数
    ↓ 为线程提供可靠的内存基础
alloc_proc / do_fork 分配 PCB 与独立内核栈
    ↓ copy_thread 构造 context 和 trapframe
proc_init 建立 idleproc，并创建 initproc
    ↓ cpu_idle 检查 need_resched
schedule 选择可运行线程
    ↓ proc_run 更新 current、satp 和 TLB
switch_to 保存旧 context、恢复新 context
    ↓ 首次 ret 到 forkret
forkrets → __trapret → sret → kernel_thread_entry
    ↓ 根据 s0/s1 调用线程函数
init_main
```

### 3.2 功能的逐步实现

1. **迁移基础代码**：补齐物理内存初始化、Best-Fit 和 Trap 恢复，保留 Lab4 新增的 `forkrets`、SUM 设置及内存操作的中断保护。
2. **维护页映射**：同步管理 PTE、Page 引用和 TLB；既要处理正常映射，也要处理同页重插、旧页替换和分配失败。
3. **创建线程对象**：建立 PCB、内核栈和初始现场，资源准备完成后才登记并唤醒线程。
4. **完成调度与切换**：从 runnable 线程中选择后继，并在关闭本 hart 中断的条件下更新 current、地址空间和寄存器。
5. **验证首次与再次运行**：首次运行依赖人工构造的现场，再次运行依赖先前保存的现场，两条路径都需要验证。

### 3.3 正式功能与基础支撑的关系

本次必做内容分为页映射管理、线程创建与初始化、调度与上下文切换三组。Lab2 的 `page_init`、Best-Fit，以及 Lab3 的 `RESTORE_ALL`、异常入口和时钟处理属于基础支撑。

内核启动顺序保持为 `pmm_init → pic_init/idt_init → vmm_init → proc_init → clock_init/intr_enable → cpu_idle`。当前阶段只创建内核线程，它们共享内核地址空间，没有实现用户进程地址空间复制，也没有实现完整的退出回收与时钟抢占。

---

## 四、实验内容与实现

### 功能模块一：页映射管理与引用计数

**负责人：** 2412930-林永圣

#### 模块功能描述

**涉及的函数：**

```c
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm);
void page_remove(pde_t *pgdir, uintptr_t la);
```

**功能说明：** 在 `kern/mm/pmm.c` 中建立、替换和撤销映射，使页引用计数与页表状态一致。实现保留 `//LAB4 function1 2412930` 标记。

#### 设计前提与注意事项

物理内存初始化与页分配器必须先完成；输入根页表必须有效，目标物理页必须已经分配且不在空闲表中。现有映射的引用计数应与实际映射一致，否则不能安全判断何时释放。

`get_pte` 处理三级 4 KiB 页表，目标路径不能把启动根级 1 GiB 叶项当成下一级页表。页表修改在本实验单 hart 环境中串行执行；这里的 TLB 失效不包含跨核同步。

#### page_insert 的实现

先通过 `get_pte(pgdir, la, 1)` 找到或创建目标页表项，失败返回 `-E_NO_MEM`，不改变目标物理页的引用计数。

成功取得页表项后，先增加新页引用计数，再检查旧映射：旧映射指向同一页时抵消刚增加的引用，仅更新权限；指向不同页时撤销旧页引用，引用归零才释放旧页。最后写入新的 PTE，并使目标虚拟地址对应的 TLB 失效。

先增引用再处理旧映射，可防止“同一页重新插入”时先把页释放，又把已经进入空闲表的页重新映射。引用计数统计映射数量；多个虚拟地址可以引用同一个物理页。

#### page_remove 的实现

查询时传 `create=0`，无页表项或无有效映射时直接返回。有效映射则减少页引用，归零释放，清空 PTE 并执行 `sfence.vma`。因此重复撤销同一地址不会重复释放。

本接口不负责递归回收已空的中间页表；已有框架自检会在需要时显式回收页表页。也不把本接口描述为任意大页的拆分器，当前修改目标是由 `get_pte` 管理的三级 4 KiB 映射。

#### 中间页表创建失败的处理

原 `get_pte` 在新建上层页表后、分配下层页表失败时会留下半成品。本次记录本次新分配的上层页，失败时清除父项、归零该页引用并释放。若上层原本就存在，则保留它，不误删原有映射。

#### 实现迭代过程

##### 第一次迭代

**遇到的问题：** 页表结构检查通过，但向 `0x100` 写入时发生 store page fault。QEMU 日志中的 stval 为 `0x100`，GDB 显示中间 PTE 为 `0x20103c11` 和 `0x20104011`，均带有 U 位。

**问题解决策略：** 按 Sv39 规则将非叶项设置为 V-only，并将内核内部“上层项应带 U 位”的断言改为验证 V=1 且 U/A/D=0。此处是架构修正，课程注入测试未作修改。规则依据见 [RISC-V Supervisor ISA](https://docs.riscv.org/reference/isa/priv/supervisor.html)。

##### 第二次迭代

**关键改进点：** 为中间页表分配增加回滚；将启动映射检查中的 int 地址循环改为 uintptr_t，实际检查根级大页覆盖范围，避免高地址截断导致循环被跳过。

**最终结果：** 页表结构和实际别名访问自检通过；课程 PMM 项通过；独立 OOM 测试验证“无空闲页”和“只剩一页”两种失败路径，目标引用、根项和空闲页数符合预期。

---

### 功能模块二：进程创建与初始化

**负责人：** 2414063-尹天宇

#### 模块功能描述

**涉及的函数：**

```c
static struct proc_struct *alloc_proc(void);
void proc_init(void);
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf);
static void copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf);
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc);
```

**功能说明：** 在 `kern/process/proc.c` 中分配线程资源、构造首次运行现场并登记线程，保留 `//LAB4 function2 2414063` 标记。

#### 设计前提与注意事项

创建线程前，页分配器、内核堆和异常恢复入口必须可用；`proc_init` 在启动时调用一次，之后 `current` 指向有效父线程。

当前阶段 `current->mm == NULL`，所有内核线程共用内核页表，`copy_mm` 只是该前提下的占位接口。线程函数地址必须有效，参数在子线程使用期间不能失效；内核栈和 Trap frame 需要满足 RV64 的 16 字节栈对齐要求。

#### 核心函数与创建流程

| 函数 | 核心职责与约束 |
|---|---|
| alloc_proc | 分配并清零 PCB，设置 UNINIT、pid=-1、内核页表地址，初始化链表节点 |
| proc_init | 初始化进程链表和 PID 哈希，建立 pid=0 的 idleproc，再创建 pid=1 的 initproc |
| kernel_thread | 构造初始 trapframe，把函数放入 s0、参数放入 s1，epc 指向 kernel_thread_entry |
| do_fork | 按 PCB、内核栈、mm、现场、PID、登记、唤醒的顺序完成创建；失败按逆序释放 |
| copy_thread | 把 trapframe 放到新内核栈顶，a0=0，设置返回栈和 context.ra/context.sp |
| copy_mm | 断言当前线程没有用户 mm；本阶段保持新线程 mm=NULL |

`idleproc` 复用启动栈和当前执行流，并非通过普通 fork 启动。它不加入普通进程链表，作为无其他线程可运行时的兜底。`initproc` 拥有自己的两页内核栈，parent 指向 idleproc，通过哈希表按 PID 查询。

创建线程时 `tf.status` 设置 SPP 和 SPIE，清除 SIE。第一次恢复时，在 `sret` 前保持关闭中断；执行 `sret` 后进入 S 态并从 SPIE 恢复中断使能。`copy_thread` 中的 `context.ra=forkret` 负责首次软件上下文切换，`tf.epc=kernel_thread_entry` 负责随后 `sret` 的目标，两者不能混淆。

只有资源准备成功后才在关闭中断的临界区内分配 PID、挂入哈希与链表、增加数量并设置 runnable，失败对象不会被调度器看到。`set_proc_name` 按实际字符串长度、最多 15 字节拷贝，避免固定读取短字符串末尾之后的内存。

#### 实现迭代过程

##### 第一次迭代

**遇到的问题：** 接入内核堆后，GCC 15 对 `kva2page` 的整数实参报类型错误。

**问题解决策略：** 在调用点显式转换为 `void *`，保持地址换算接口原有类型；同时明确 PCB、内核栈、mm 和首次现场的资源准备顺序。

##### 第二次迭代

**关键改进点：** 将 PID、哈希表、进程链表和 runnable 状态的更新集中在资源准备之后，失败路径按逆序释放；进程名称按实际长度、最多 15 字节复制。

**最终结果：** 课程 Process Create 项通过，idleproc 与 initproc 的字段和父子关系正确。独立测试在内核栈不足时得到 `-E_NO_MEM`，进程链表与空闲页计数保持一致。进程数上限和 PID 回绕属于实现边界，本次未通过耗尽进程数进行实测。

---

### 功能模块三：进程调度与上下文切换

**负责人：** 2412763-王泽鼎

#### 模块功能描述

**涉及的函数：**

```c
void cpu_idle(void);
void schedule(void);
void proc_run(struct proc_struct *proc);
void switch_to(struct context *from, struct context *to);
```

**功能说明：** 在 `proc.c`、`sched.c` 和 `switch.S` 中完成线程选择与执行现场迁移，保留 `LAB4 function3 2412763` 标记。

#### 设计前提与注意事项

进程链表和 current 必须有效；idleproc 不属于普通进程链表，其他可调度线程的节点已经登记。传给 `proc_run` 的目标线程应为 runnable，内核栈、context 和页表均已准备好。

切换页表后，调度代码、PCB 和相关内核栈仍须可访问。`switch_to` 是符合 ABI 的普通函数调用：只保存 ra、sp 和被调用者保存寄存器，调用者保存寄存器由调用现场处理。本实验在单 hart 上采用协作式调度，局部关闭中断不能代替多核互斥。

#### 调度选择与寄存器切换

`cpu_idle` 检查 `need_resched`，需要时调用 `schedule`。调度器先清除当前重调度标记，从当前位置的后继开始环形扫描 `proc_list`，选择 `PROC_RUNNABLE` 线程；从 idle 出发则从表头开始，没有候选时回到 idle。每次选中线程增加其 `runs`。

`schedule` 和 `proc_run` 都保存并关闭本 hart 的 S 态中断，离开时按原状态恢复。`proc_run` 先更新 current，再写入目标页表并刷新 TLB，最后调用 `switch_to`。框架 `lsatp(unsigned int)` 使用 Sv32 编码，会截断 RV64 地址，因此实际路径直接写入 `(Sv39 << 60) | (pgdir >> 12)`。

`struct context` 包含 ra、sp 和 s0～s11，共 14×8=112 字节。汇编严格按这一顺序保存旧线程并恢复新线程，最后 `ret`。调用者保存寄存器由 C ABI 和调用现场负责；Trap frame 则承担完整异常现场恢复，两种现场用途不同。

本实验的基本启动调度发生在 idle 中；独立测试通过线程主动调用 schedule 验证多次切换。时钟处理器没有实现时间片耗尽后触发抢占，不能将此实现描述为完整的抢占式调度器。

#### 实现迭代过程

##### 第一次迭代

**设计中需注意的问题：** 框架的 `lsatp(unsigned int)` 使用 Sv32 编码，不能用于当前 RV64 Sv39 页表切换；软件 context 也不能按完整 Trap frame 的布局恢复。

**处理方法：** 直接按 Sv39 模式位和目标物理页号写 satp；汇编严格使用 ra、sp、s0～s11 的 112 字节布局，保持 current、页表、寄存器的切换顺序。

##### 第二次迭代

**关键改进点：** 用两条线程主动让出 CPU，检查多轮进度、睡眠状态和 SIE=0/1 下的返回状态；用 GDB 分别观察首次软件返回和 sret 返回。

**最终结果：** 课程 Schedule 项通过；独立线程各完成四轮，睡眠后不再被选中；GDB 中 context.ra、context.sp、tf.epc、函数和参数的比较均为真。

---

## 五、扩展练习 Challenge

### 5.1 local_intr_save / local_intr_restore 如何实现开关中断

**涉及的代码：** `kern/sync/sync.h`、`kern/driver/intr.c`。

```c
bool intr_flag;
local_intr_save(intr_flag);
/* 临界区操作 */
local_intr_restore(intr_flag);
```

`local_intr_save` 将 `__intr_save()` 的返回值保存到调用者的局部变量中。`__intr_save()` 读取 `sstatus.SIE`：如果原先为 1，就调用 `intr_disable()` 清除该位并返回 1；如果原先为 0，就直接返回 0。因而进入临界区后，S 态中断处于关闭状态，`intr_flag` 记录的是进入前的状态。

`local_intr_restore` 调用 `__intr_restore(flag)`，只有 flag 为 1 时才调用 `intr_enable()`，将 SIE 重新置位；flag 为 0 时不执行操作。两种正常调用情况如下：

| 进入前 SIE | 保存的 flag | 临界区内 SIE | 配对恢复后的 SIE |
|---|---|---|---|
| 1 | 1 | 0 | 1 |
| 0 | 0 | 0 | 0 |

这样可以避免在原本关中断的上下文中，无条件调用 `intr_enable()` 而错误开启中断。这里恢复的是 SIE 的使能状态，不是保存并写回整个 `sstatus`，也不是修改 `sie` 中各个中断源的屏蔽位。SIE 的架构含义见 [RISC-V Supervisor ISA：sstatus](https://docs.riscv.org/reference/isa/v20260120/priv/supervisor.html)。

**嵌套临界区的处理：** 外层进入时若 SIE=1，保存 outer_flag=1 并关中断；内层进入时看到 SIE=0，保存 inner_flag=0。内层退出不打开中断，外层退出才恢复 SIE=1。每层必须使用独立的保存变量，并按进入顺序的逆序配对恢复，否则会覆盖外层状态。

**适用前提：** 临界区内不能自行打开中断，因为 flag=0 的恢复分支不会主动再次清除 SIE。这套接口还只作用于当前 hart 的 S 态可屏蔽中断，不能阻止同步异常，也不能阻止其他 hart 访问共享数据。因此，它适合本实验单 hart 下保护页分配和线程切换；多核系统仍需要锁等同步机制。

本实验在 `schedule` 和 `proc_run` 中嵌套使用这组接口。发生切换后，原线程恢复运行时，使用自己栈上的 flag 完成恢复；新线程首次运行的中断状态则由其人工构造的 trapframe 与 `sret` 决定。已有独立测试分别验证了 SIE=0 和 SIE=1 时跨线程调度后的状态。

### 5.2 比较 Sv32、Sv39、Sv48，解释 get_pte 两段代码为何相似

三种分页模式都将虚拟地址拆成多级虚拟页号和页内偏移，通过根页表逐级定位下一级页表或叶子映射。基本页均为 4 KiB，页内偏移为 12 位；差别主要在页表层数、索引宽度和 PTE 大小。

| 分页模式 | 适用架构 | 虚拟地址有效位数 | 页表层数 | 每级索引位数 | PTE 大小 | 每个页表页的项数 |
|---|---|---|---|---|---|---|
| Sv32 | RV32 | 32 | 2 | 10 | 4 字节 | 1024 |
| Sv39 | RV64 | 39 | 3 | 9 | 8 字节 | 512 |
| Sv48 | RV64 | 48 | 4 | 9 | 8 字节 | 512 |

Sv39/Sv48 在 RV64 寄存器中使用规范形式的虚拟地址，高位须分别与 bit 38/47 一致，不能简单认为其余高位可以任意使用。分页模式及地址格式依据见 [RISC-V Supervisor ISA：Sv32、Sv39、Sv48](https://docs.riscv.org/reference/isa/v20260120/priv/supervisor.html)。

本实验采用 Sv39，`mmu.h` 的实际宏按以下方式划分索引：

```text
VPN[2] = VA[38:30]   → PDX1(la)，根页表索引
VPN[1] = VA[29:21]   → PDX0(la)，中间页表索引
VPN[0] = VA[20:12]   → PTX(la)，末级页表索引
offset = VA[11:0]    → PGOFF(la)，页内偏移
```

`get_pte` 第一段定位 `pgdir[PDX1(la)]`，确认通往中间页表的根项存在；第二段通过根项中的物理地址取得中间页表，再定位 `[PDX0(la)]`，确认通往末级页表的项存在。最后返回末级页表中 `[PTX(la)]` 的地址。这说明两段代码并非重复处理同一项，而是在不同层重复执行同一种操作。

每一层都需要“检查有效位 → 判断是否允许创建 → 分配页表页 → 设置引用 → 清零新页 → 将物理页号写入父项”。页表的递归结构相同，所以代码形式相似；变化的是当前层的表地址和虚拟页号索引。

若处理普通 4 KiB 映射，Sv32 只需确保一层下级页表存在，Sv39 需要两层，Sv48 需要三层。可以将重复逻辑抽成按层遍历，但不能只增加循环次数：还必须同时处理不同 PTE 宽度、索引规则、地址合法性、权限与错误回滚。

**本实现的边界：** `get_pte` 面向三级 4 KiB 映射路径，没有实现遇到上层大页叶项时的拆分。合法的上层叶项不能直接解释成下一级页表地址；因此启动根级大页映射通过专门的检查逻辑验证。`mmu.h` 顶部仍有 Sv32 的历史示意注释，判断当前实现应以实际索引宏和 satp 配置为准。

### 5.3 是否应该拆分页表项查找与页表页分配

**当前设计：** `get_pte(pgdir, la, create)` 用 create 区分查询和按需创建。create=0 时不分配缺失的页表页，create=1 时可沿途分配；它返回 PTE 地址，具体物理页映射仍由 `page_insert` 写入。

**合并的优点：** 调用入口统一，页表遍历规则集中，`page_insert` 可以一次完成“定位或准备目标项”，减少查询与创建代码的重复。对于本实验固定的 Sv39 结构和较少的调用者，接口较直接。

**合并的不足：** 同一个函数可能有不同副作用，调用者容易忽略 create 的含义；返回 NULL 既可能表示查询不到，也可能表示创建时内存不足。查询逻辑还要承担分配、引用维护与失败回滚，增加测试和维护的复杂度。本次新增的“下层分配失败时回滚本次新建上层页”就是这种复杂度的具体表现。

一种可选的拆分方式是：

```c
/* 只查询，不申请物理页。 */
pte_t *lookup_pte(pde_t *pgdir, uintptr_t la);

/* 确保路径存在，使用错误码区分失败原因。 */
int ensure_pte(pde_t *pgdir, uintptr_t la, pte_t **result);
```

两个接口可以共用内部按层遍历或分配辅助函数，避免把相同遍历逻辑复制两遍。创建接口应记录本次新增的页表页，在失败时回滚；多核下还必须设计同步，不能把“先查询、再创建”视为天然原子操作。上述接口仅为设计方案，本实验没有新增这些函数。

**本实验的选择：** 没有必要为了思考题强制改动现有公共接口。保留 get_pte 的 create 参数，明确 create=0 的无分配语义、create=1 的失败回滚责任，已经能够满足当前功能要求。若以后需要支持更多分页层级、大页或更复杂的并发访问，再拆分查询与创建接口会更有价值。是否拆分应依据职责清晰度和扩展需求决定，而非仅凭两段代码相似。

---

## 六、测试与验证

### 6.1 编译与默认运行

```bash
make clean
make -j4
make qemu
```

编译生成 `bin/kernel` 和 `bin/ucore.img`。本机使用 `-kernel` 启动，保留临时恒等映射并正确设置栈顶，保证分页开启后的启动过程。

**图 1：编译与产物生成。** 链接、objcopy 完成，产物列表显示 `bin/kernel` 和 `bin/ucore.img` 已生成。

![图 1：Lab4 编译与产物生成](image/lab4-01-build.png)

默认构建显示内存和 VMA 自检通过，initproc 打印 PID、名称、`Hello world!!` 和告别语，然后进入 `do_exit` 的 `process exit!!.` panic 与 monitor。该 `do_exit` 是压缩包原有占位实现，本次要求的三个模块不含退出回收。它是当前阶段的预期终点，不能将默认 QEMU 描述为已正常退出。独立测试的 SBI 正常关机是另一条启用宏的路径。

**图 2：默认内核启动与 initproc 执行。** 内存和 VMA 自检通过，PID 1 的 init 线程输出问候与告别信息，随后进入框架原有的退出占位处理。

![图 2：Lab4 默认启动与线程执行](image/lab4-02-boot.png)

### 6.2 课程随包评分

`make grade` 在临时副本中注入课程测试，不直接向工作代码插入测试钩子。

| 项目 | 实测 |
|---|---|
| PMM：插入、替换、同页重插、权限和重复撤销 | 10/10 |
| Process Create：idle/init 状态及初始化 | 10/10 |
| Schedule：两条线程均获执行并完成 init 输出 | 10/10 |
| 总分 | **30/30** |

执行 `make grade`，实测三项 OK、总分 30/30。GCC 15 将课程测试中 void 回调传给 int 回调接口的写法视为错误，因此仅在评分副本中使用 `-Wno-error=incompatible-pointer-types`，保留警告而不修改测试源码。评分脚本改为首次构建失败即退出，避免继续等待无效的 GDB 连接。

`test_lab4.c`、`test_lab4.h` 和 `inject.py` 与压缩包逐字节一致；分配器原自检函数、评分分值和期望输出不变。

**图 3：课程随包评分。** 保留原始回调类型警告；后续链接及镜像生成成功，三项检查均为 OK，总分 30/30。警告不代表此次构建或评分失败。

![图 3：Lab4 课程评分 30/30](image/lab4-03-grade.png)

### 6.3 独立边界测试

`make selftest` 干净构建并启用 `LAB4_SELFTEST`，不改课程测试：

- 耗尽空闲物理页，验证映射首次分配失败返回 `-E_NO_MEM` 且不增加引用。
- 只释放一页，制造下层页表 OOM，验证根项回滚和页数守恒。
- 此时创建线程，验证两页栈分配失败，进程链表未变化，资源恢复后空闲页数回到测试前。
- 创建两条线程各执行四轮并主动让出 CPU，检查 parent、mm、栈对齐和初始 trapframe；进入睡眠后不再被选中。
- 分别在 SIE=0 和 SIE=1 时执行调度，验证切回后恢复原状态；核对 satp 的 Sv39 模式与页表号。
- 所有检查通过后通过 SBI 关机；运行器要求 15 秒内真实退出、退出码 0、无 panic 且三个通过标记均出现。

实测输出为 `[Selftest OOM rollback] PASS`、`[Selftest switch and interrupt state] PASS`、`LAB4 SELFTEST ALL PASS`，QEMU 正常退出。该测试没有声称逐个注入并检查所有 s 寄存器的任意值，也没有覆盖 MAX_PROCESS/PID 回绕或用户地址空间。

**图 4：独立边界测试。** OOM 回滚和线程切换检查通过，运行器确认 QEMU 以状态 0 正常退出。

![图 4：Lab4 独立测试通过](image/lab4-04-selftest.png)

### 6.4 GDB 调试验证

`make gdb-evidence` 使用默认构建，依次停在 switch_to、forkret、kernel_thread_entry 和 init_main。实测 context 大小 112，切换前 current.pid=1、SIE=0；forkret 的 PC/SP 与 context 一致；sret 后入口 PC、SP、s0/s1 与预构造值一致，SIE=1；init_main 收到 `Hello world!!`，parent.pid=0，最后输出 `LAB4 GDB ALL PASS`。

本次默认构建的一次调试中 satp=`0x8000000000080208`、context.ra=`0xffffffffc02031b0`、context.sp=`0xffffffffc0411ee0`。这些地址会随编译变化，复核应以本次 ELF 和表达式比较为准。

**图 5：GDB 首次启动验证。** context 大小为 112 字节，PC、SP、函数及参数比较均为真；initproc 的 PID 为 1、父线程 PID 为 0，最终输出 `LAB4 GDB ALL PASS`。

![图 5：Lab4 GDB 首次启动与上下文验证](image/lab4-05-gdb.png)

本节五张截图均由小组实际运行后提供，原图保存于 `report/image/`，通过相对路径引用，随报告一并纳入后续 GitHub 提交内容。此前实验的图片未作为本次证据。运行日志保存在 `code/.test-output/`，该目录被 Git 忽略，仅供本地复核。

### 6.5 验证范围

上述结果结合此前运行日志、2026-11-17 的复测结果和本次小组提供的五张截图核对。本次插图仅更新报告及图片文件，没有修改实验代码或重新运行测试。课程测试、独立测试和 GDB 分别覆盖映射操作、失败回滚、多线程运行和首次入口，不等同于已验证全部异常路径。独立测试初次构建曾遗漏 `riscv.h`，补充后通过。

---

## 七、实验总结与收获

### 7.1 对操作系统的理解

| 实验中的知识点 | 对应原理及联系、差异 |
|---|---|
| PTE 与 sfence.vma | 页表是内存中的映射，TLB 是缓存；更新内存不等于缓存立即一致。本实验只需单 hart 刷新，未实现跨核 TLB shootdown |
| Page.ref | 引用计数决定共享页何时可释放；不同于仅统计空闲页数，也不包含通用对象生命周期管理 |
| PCB、内核栈、context | PCB 管理身份和资源，栈承载调用链，context 保存切换点；三者合作形成可恢复的执行实体 |
| Trap frame 与 context | 异常入口保存完整硬件执行现场，软件切换按 ABI 保存被调用者寄存器；首次启动人为构造两层现场 |
| Runnable 与 Running | 本实验用 PROC_RUNNABLE 同时表达就绪和运行，再由 current 区分；理论模型常单独列出 RUNNING |
| 轮转扫描 | 从当前后继寻找 runnable，体现协作调度的公平轮转；尚未引入优先级、时间片和动态负载 |
| 关闭中断 | 保护单 hart 上 current、页表和寄存器切换的一致性；不是多核互斥锁，也不能阻止其他 CPU 访问 |

尚未覆盖的重要原理包括用户态隔离、系统调用、fork/exec 地址空间复制与写时复制、完整 exit/wait 回收、抢占式优先级调度、睡眠唤醒竞态处理、死锁、多核同步、按需分页和页面置换。当前 `copy_mm`、`do_exit` 的占位实现不能作为这些功能已完成的证据。

### 7.2 各模块的 spec 与提示词设计

页映射模块首先约束根页表、目标物理页和现有引用计数有效，再按无旧映射、同页重插、不同页替换及 OOM 划分情况。后置条件同时检查 PTE、引用和 TLB，避免只判断返回值。

线程创建模块以“基础初始化完成、父线程有效、无用户 mm、函数参数生命周期有效”为前提。spec 区分资源准备与登记两阶段，规定创建成功后的 PID、父子关系和首次现场，也规定各失败点的逆序回收。

调度模块以链表完整、目标线程可运行、目标页表仍映射必要内核资源为前提。spec 分别处理其他线程可运行、只有自身可运行和 idle 兜底，约束 context 的 ABI 布局与 SIE 恢复，避免把关中断误写成无条件开中断。

三条提示词沿用 `PROMPT / RELY / GUARANTEE / SPECIFICATION` 结构：任务限定文件和功能，RELY 写明可依赖的状态和接口，GUARANTEE 规定必须保持的不变量，SPECIFICATION 将正常与失败分支写成可检查条件。完整文本见 [prompt.md](prompt.md)。

### 7.3 AI 协作开发的经验

1. **先明确前提。** 已初始化的页分配器、有效父线程、共享内核页表等不是实现中可以省略的背景，而是每个函数正确工作的条件。
2. **区分两种现场。** context 用于函数调用边界的软件切换，trapframe 用于异常返回；首次线程启动需要同时构造两者。
3. **把失败状态写进规格。** 内存不足不仅应返回错误，还应保证页引用、进程链表和资源数量没有遗留变化。
4. **用实际执行验证推理。** 页表结构检查通过仍可能发生硬件缺页，需要结合 stval、PTE 和实际访问定位原因。
5. **明确验证边界。** 共享内核地址空间、协作调度和单 hart 关中断保护不能被描述为完整用户进程、抢占调度或多核同步。

本实验完成了页映射维护、内核线程创建和调度切换。课程随包测试为 30/30，独立测试验证了部分 OOM 回滚和多线程切换，GDB 验证了首次运行的上下文恢复路径。

---
