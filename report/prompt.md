# Lab 4 AI 协作提示词汇总

| 成员 | 负责内容 | 对应提示词 |
|---|---|---|
| 2412930-林永圣 | 页映射管理与引用计数 | 提示词 1 |
| 2414063-尹天宇 | 进程创建与初始化 | 提示词 2 |
| 2412763-王泽鼎 | 进程调度与上下文切换 | 提示词 3 |

---

## 提示词 1：页映射管理与引用计数

**负责人：2412930-林永圣**

```text
[PROMPT]
任务：在 kern/mm/pmm.c 的 Lab4 功能一位置实现 page_insert 和 page_remove，
维护三级页表中的 4 KiB 页映射、物理页引用计数及 TLB 一致性。

操作要求：
1. 使用 get_pte、pte_create 和既有 Page 接口，不改变公共函数签名与 Page 布局。
2. page_insert 应区分原地址无映射、映射同一页、映射其他页三种情况。
3. 先取得页表项，再增加新页引用；同页重插只改权限，不释放该页。
4. 替换其他页时撤销旧引用，旧页引用归零才释放；写入后使对应 TLB 失效。
5. page_remove 用 create=0 查询，未映射或重复撤销时直接返回。
6. 中间页表分配失败时，只回滚本次新建的页表页，不破坏原有页表。
7. 保持 Sv39 非叶项 U/A/D 位为零，不把启动根级大页当作下一级页表。

[RELY]
- pmm_init 已完成物理内存登记，alloc_page/free_page 可以正常使用。
- pgdir 为有效、页对齐且可通过内核虚拟地址访问的 Sv39 根页表。
- page 为有效、已经分配且不在空闲链表中的物理页描述符。
- 目标地址位于由 get_pte 管理的三级 4 KiB 映射区域；不要求拆分现有大页。
- perm 为调用者提供的权限位；实际硬件访问须满足 RISC-V 的合法权限组合。
- get_pte、pte_create、pte2page、page2ppn、page_ref_inc/page_ref_dec、
  free_page、tlb_invalidate，以及 PTE_V/R/W/U/A/D。
- 本实验为单 hart，页表修改调用之间已串行化，不处理跨核并发更新。

[GUARANTEE]
- 实现 int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm)。
- 实现 void page_remove(pde_t *pgdir, uintptr_t la)。
- 成功后 PTE、引用计数与对应 TLB 状态一致。
- 分配失败不增加目标页引用，不遗留本次新建的半成品页表。
- 不修改课程注入测试、分配器自检、评分断言与期望输出。

[SPECIFICATION]
page_insert：
Pre-Condition：输入页表、目标物理页有效；现有映射的引用计数与实际引用一致。
Case 1（无旧映射）：建立映射，目标页引用增加 1，返回 0。
Case 2（旧映射为同一页）：更新权限，引用计数和空闲页数不变，返回 0。
Case 3（旧映射为其他页）：减少旧页引用，必要时释放；新页引用增加 1。
Case 4（页表分配失败）：返回 -E_NO_MEM，目标引用不变，回滚本次新建页表页。
Post-Condition：目标项指向指定物理页，权限按 perm 写入，对应 TLB 已失效。

page_remove：
Pre-Condition：pgdir 有效；若目标项有效，其物理页引用大于 0。
Case 1（存在映射）：引用减 1，归零才释放，清空 PTE，刷新对应 TLB。
Case 2（不存在映射）：无副作用返回，不新建页表，不重复释放。
Post-Condition：目标地址不再保留有效叶项；其他映射和引用不受影响。
```

## 提示词 2：进程创建与初始化

**负责人：2414063-尹天宇**

```text
[PROMPT]
任务：在 kern/process/proc.c 的 Lab4 功能二位置实现进程创建与初始化模块，
包括 alloc_proc、proc_init、kernel_thread、do_fork、copy_thread 和 copy_mm，当前实验只创建共享内核地址空间的内核线程。

操作要求：
1. alloc_proc 分配并清零 PCB，state=PROC_UNINIT，pid=-1，pgdir=boot_pgdir_pa。
2. proc_init 初始化进程链表和 PID 哈希；idleproc 使用启动栈、PID 0，成为 current。
3. idleproc 不加入普通进程链表；通过 kernel_thread 创建 PID 1 的 initproc。
4. kernel_thread 构造初始 trapframe：s0=fn，s1=arg，epc=kernel_thread_entry；
   SPP/SPIE 置位、SIE 清零，保证 sret 后进入 S 态并开启中断。
5. do_fork 依次准备 PCB、内核栈、mm 和现场，准备完毕后再分配 PID、登记并唤醒。
6. copy_thread 将 trapframe 放在新栈顶，a0=0；stack=0 时恢复 sp 指向 trapframe。
   context.ra=forkret，context.sp=trapframe，不混淆 context.ra 和 tf.epc。
7. 失败时逆序释放资源；PID/哈希/链表登记与数量更新放在关闭中断的临界区。
8. copy_mm 保持用户 mm 为空，不扩展为用户进程 fork 或完整退出回收。

[RELY]
- pmm_init、kmalloc_init 和 idt_init 已完成，内核页表与 Trap 恢复路径有效。
- proc_init 在启动阶段调用一次；创建普通线程前 current 指向有效父线程。
- 当前阶段 current->mm == NULL，各内核线程共用 boot_pgdir_pa。
- 内核栈为 KSTACKPAGE 个连续页，栈顶和 trapframe 布局满足 RV64 ABI 对齐。
- fn 为有效的 int (*)(void *) 内核函数；arg 在子线程使用期间保持有效。
- 输入 tf 指向可读的完整 trapframe；非零 stack 由调用者保证可用且正确对齐。
- struct proc_struct/context/trapframe、kmalloc/kfree、setup_kstack/put_kstack、
  get_pid/hash_proc/find_proc、wakeup_proc、bootstack、forkret/forkrets。

[GUARANTEE]
- PCB 字段有确定初值，idleproc、current 和 initproc 关系正确。
- 新线程拥有独立内核栈，并沿 forkret → forkrets → __trapret →
  sret → kernel_thread_entry 到达指定函数，参数正确。
- 失败对象不进入可调度链表；已经获得的 PCB 和内核栈得到回收。
- 保持现有接口与课程测试不变，保留 do_exit 的本阶段占位语义。

[SPECIFICATION]
alloc_proc：
Pre-Condition：内核堆可用；内核根页表已建立。
Post-Condition：成功时返回 UNINIT、pid=-1、mm/tf/parent=NULL 的 PCB，
context/name/flags/runs 清零，链表节点初始化；失败返回 NULL。

proc_init/kernel_thread/copy_thread：
Pre-Condition：启动栈有效，初始化顺序正确，函数及参数满足生命周期要求。
Post-Condition：idleproc.pid=0，current=idleproc，initproc.pid=1 且 parent=idleproc；
initproc 为 runnable，新栈中的 tf 和 context 能支持首次运行。

do_fork：
Pre-Condition：current 有效，current->mm=NULL，tf 完整且可读。
Case 1（成功）：资源与现场准备完毕后登记线程，返回正 PID。
Case 2（数量达到 MAX_PROCESS）：返回 -E_NO_FREE_PROC，不分配新资源。
Case 3（PCB 或栈分配失败）：返回 -E_NO_MEM，不留下可见的未完成线程。
Case 4（copy_mm 返回错误）：释放已获得的栈与 PCB，返回错误。
Post-Condition：成功线程可由 find_proc 查询且状态为 PROC_RUNNABLE；
失败不改变进程数量、PID 哈希和进程链表，调用前中断状态得到恢复。
```

## 提示词 3：进程调度与上下文切换

**负责人：2412763-王泽鼎**

```text
[PROMPT]
任务：实现 proc.c 中的 cpu_idle/proc_run、sched.c 中的 schedule 和
kern/process/switch.S 中的 switch_to，保留 Lab4 function3 标记。
使用简单环形扫描完成内核线程调度，按 RV64 ABI 保存和恢复软件上下文。

操作要求：
1. cpu_idle 循环检测 need_resched，需要调度时调用 schedule。
2. schedule 清除当前重调度标记，从当前线程后继开始环形查找 runnable 线程；
   current=idleproc 时从链表头开始，无候选则使用 idleproc。
3. 跳过链表头和非 runnable 线程，选中后增加 runs，必要时调用 proc_run。
4. schedule 和 proc_run 保存并关闭中断，完成后只恢复原来的中断状态。
5. proc_run 先更新 current，再设置目标 satp 并刷新 TLB，最后调用 switch_to。
6. satp 使用 RV64 Sv39 的 MODE 和物理页号，不使用框架的 Sv32 lsatp 实现。
7. switch_to 按 context 布局保存和恢复 ra、sp、s0～s11，最后 ret；
   不把完整 Trap frame 的保存职责混入该函数。

[RELY]
- proc_init 已完成；current、idleproc、proc_list 和线程状态均有效。
- idleproc 不在普通进程链表中；其他可调度线程的 list_link 已登记且链表无损坏。
- proc_run 的目标为可运行线程，其内核栈、context 和页表已准备好。
- context.ra 对首次运行线程指向 forkret，对已运行线程指向原切换调用的返回位置。
- 各线程页表均保留调度代码、PCB 和相关内核栈的有效内核映射。
- struct context 字段顺序为 ra、sp、s0～s11，每项 8 字节，总计 112 字节。
- RISC-V 调用约定保证调用者保存寄存器由调用现场处理，gp/tp 不作为线程私有值切换。
- 单 hart、协作式调度；关闭本 hart 中断即可保护切换阶段，不代替多核互斥。
- local_intr_save/restore、list_next/le2proc、write_csr、flush_tlb、switch_to。

[GUARANTEE]
- 仅选择 PROC_RUNNABLE 线程，无其他候选时使用 idleproc。
- current、satp 与实际寄存器现场按顺序切换，中间不被本 hart 中断打断。
- switch_to 保存旧现场、恢复目标现场，使线程从正确的返回位置继续执行。
- 调度返回后恢复调用前 SIE；不无条件打开中断，不增加时间片抢占策略。

[SPECIFICATION]
schedule：
Pre-Condition：当前线程有效，进程链表结构正确，idleproc 可作为兜底。
Case 1（存在其他 runnable）：从后继开始选择第一个满足条件的线程。
Case 2（只有当前线程 runnable）：允许扫描一圈后再次选择自身。
Case 3（没有普通 runnable）：选择 idleproc，不把链表头转换成 PCB。
Post-Condition：need_resched 已清除，所选线程 runs 增加，必要时完成切换。

proc_run/switch_to：
Pre-Condition：from/to 指向有效且互相独立的 context，目标地址空间映射必要内核资源。
Case 1（目标就是 current）：无需更换页表或寄存器现场。
Case 2（切换到其他线程）：先记录旧线程，再更新 current、satp、TLB 和寄存器。
Case 3（首次运行）：ret 到 forkret，继而恢复人工构造的 trapframe。
Case 4（再次运行）：ret 回原调用路径，原线程的栈与被调用者保存寄存器恢复。
Post-Condition：ra/sp/s0～s11 与目标 context 一致；切换前 SIE=0/1，
线程再次返回后分别保持为 0/1，嵌套临界区不会提前开启中断。
```
