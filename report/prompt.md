# Lab 5 AI 协作提示词汇总

| 成员 | 负责内容 | 对应提示词 |
|---|---|---|
| 2412930-林永圣 | 系统调用、首个用户进程与 ELF 装载 | 提示词 1～2 |
| 2414063-尹天宇 | 用户进程复制、退出等待与调度 | 提示词 3～4 |
| 2412763-王泽鼎 | COW Challenge、双 GDB 调试与验收 | 提示词 5～6 |

---

## 提示词 1：系统调用与异常分派

**负责人：2412930-林永圣**

```text
[PROMPT]
你正在协作完成 2026 版 ucore RISC-V Lab 5。请使用我的 Lab 5 压缩包作为框架，按课程指导书练习、Challenge 和 GDB 分支依次实现。在独立的 Lab 5 目录工作。以课程现有函数、类型和 ABI 为约束，复用 workspace 内已有的 Lab 2–4 实现，并对照标注核对依赖和完成范围。记录所有兼容性修正和失败原因。课程要求在代码中保留 lab5 模块标记并填写成员学号，优先沿用小组已有分工，待确认的内容放入报告。

任务：系统调用与异常分派。
以 `user/libs/syscall.c` 和 `libs/unistd.h` 为准，核对 `a0` 调用号、`a1–a5` 参数和 `a0` 返回值。实现 `exception_handler`、`syscall` 及 exit、fork、wait、exec、yield、kill、getpid、putc、pgdir 的内核包装。用户 `ecall` 精确推进 `epc` 4 字节，分发表先检查越界和空槽。用户指针同时按 VMA 和实际页表权限验证。验收合法 `getpid`、空槽编号、用户态异常和不可写的退出状态地址。

[RELY]
- 用户库调用约定、libs/unistd.h 的调用编号、current->tf 和异常入口已存在。

[GUARANTEE]
- 保留调用编号和入口签名。为有效调用返回结果，为越界与空槽返回 -E_INVAL。

[SPECIFICATION]
Pre-Condition：用户 ecall 已保存到 Trapframe。
Case 1：合法 getpid 返回当前 PID，保存的 epc 加 4。
Case 2：调用号无效或未注册时返回 -E_INVAL。
Case 3：涉及用户指针时，相关服务根据 VMA 与 PTE 验证权限。
Post-Condition：返回值在保存的 a0，用户从 ecall 的下一条指令继续。
```

## 提示词 2：首个用户进程与 ELF 装载

**负责人：2412930-林永圣**

```text
[PROMPT]
任务：首个用户进程与 ELF 装载。
明确 `proc_init → init_main → user_main → kernel_execve → do_execve → load_icode → sret` 每一步的输入、状态与失败处理。内核过渡入口需要进入 Trap 返回链，保留 SBI 原调用路径。ELF 校验要在读取程序头、文件段和入口之前检查大小与范围；按 `PT_LOAD` 设置权限、复制已初始化数据、清零 BSS，并设置栈顶和保护页。装载失败回收新映射并保留原程序，成功才切换页表和 Trapframe。恢复宏根据 SPP 处理 U/S 返回栈，并为下一次用户陷入设置 `sscratch`。验证用户入口、BSS、程序退出和 init 的资源回收。

[RELY]
- Lab 2–4 的物理页管理、Sv39 映射和上下文切换已经接入。用户 ELF 由构建系统嵌入镜像。

[GUARANTEE]
- 正确建立用户地址空间与返回现场。加载失败时释放新资源并保留旧映像。

[SPECIFICATION]
Pre-Condition：初始内核线程有有效的内核栈和 Trapframe。
Case 1：合法 ELF 的 PT_LOAD 段按权限装载，BSS 清零，用户栈带保护页。
Case 2：头部、范围或入口无效时返回错误，旧地址空间仍可用。
Post-Condition：成功时切换到新页表，sret 从 ELF 入口进入 U 态。
```

## 提示词 3：fork 与用户地址空间复制

**负责人：2414063-尹天宇**

```text
[PROMPT]
任务：fork 与用户地址空间复制。
用 `do_fork → copy_mm → dup_mmap → copy_range` 分层说明所有权。内核线程沿用内核映射，`CLONE_VM` 增加现有 mm 引用，普通 fork 构建新的 PCB、内核栈、Trapframe、VMA 和用户页表。父进程返回新 PID，子进程返回 0。所有资源准备成功后，在关中断区注册 PID、哈希和亲属关系，再唤醒。失败按逆序回收。保留逐页复制路径以独立验证基础模块。

[RELY]
- 使用 alloc_proc、setup_kstack、copy_thread、mm_create、dup_mmap、copy_range 与现有进程表。

[GUARANTEE]
- 新进程发布前完成资源准备。父进程收到子 PID，子进程收到 0。

[SPECIFICATION]
Pre-Condition：父进程和 Trapframe 有效。
Case 1：内核线程沿用内核页表，CLONE_VM 共享已有 mm 并增加引用。
Case 2：普通 fork 建立独立 PCB、内核栈和地址空间，eager 模式逐页复制。
Case 3：分配失败时逆序释放资源，失败对象不进入调度器。
Post-Condition：PID、哈希、亲属链表以及可调度状态一致。
```

## 提示词 4：退出、等待与调度

**负责人：2414063-尹天宇**

```text
[PROMPT]
任务：退出、等待与调度。
定义 RUNNABLE、SLEEPING 和 ZOMBIE 状态变化。退出先切出待回收页表，释放最后一个 mm 引用，记录退出码，唤醒等待者，孤儿交给 init。wait 支持指定子 PID 或任意孩子，在检查与睡眠之间避免丢唤醒，写回成功后才摘链和回收栈。yield 设置调度标志。kill 标记退出并唤醒可中断目标，时钟和用户 Trap 返回路径应能处理忙循环中的目标。验收 `badarg`、`exit`、`spin`、`forktest` 及资源基线。

[RELY]
- 已有调度器、时钟 Trap、父子进程链表、页表切换和用户写回接口。

[GUARANTEE]
- 退出、等待、唤醒和回收各有明确责任；空闲页和活跃分配在回收后恢复基线。

[SPECIFICATION]
Pre-Condition：目标 PID 和用户写回地址由内核检查。
Case 1：退出保存退出码、唤醒等待者并将孤儿转交 init。
Case 2：无可回收子进程时按等待条件睡眠，写回成功后再回收。
Case 3：yield 标记需要调度；kill 请求退出并唤醒可中断等待。
Post-Condition：badarg、exit、spin、forktest 与内存回收检查通过。
```

## 提示词 5：COW 实现与防御验证

**负责人：2412763-王泽鼎**

```text
[PROMPT]
任务：COW 实现与防御验证。
默认使用 COW，另外保留 eager 构建开关。fork 共享物理页，并将原可写映射在双方设置成带软件 COW 位的只读映射，同时更新引用计数并刷新旧的父 TLB 翻译。页故障需要验证 VMA 写权限和 PTE 的 COW 位。多引用时复制，单引用时复用，内核向用户缓冲区写回同样走该权限转换。检查 OOM、fork 回滚、退出和只读代码页。增加可运行的用户测试，覆盖父写、子写、跨进程隔离、合法 copyout、只读拒绝和回收。报告用状态迁移表说明路径，结合 Dirty COW 的权限一致性问题设计防御性回归，并说明本实验单 hart、内核调度和文件系统接口的范围。

[RELY]
- 单 hart；Sv39 叶子 PTE 有软件保留位，物理页具有引用计数。用户写故障和 copy_to_user 都可以调用 resolve_cow。

[GUARANTEE]
- 原本可写的共享页写入前须私有化；原生只读页保持只读。提供 cow.c、状态迁移和实测证据。

[SPECIFICATION]
Pre-Condition：父子映射及物理页引用计数一致。
Case 1：fork 清除父子 W 位、记录 COW 标记、增加引用并刷新父进程的 TLB。
Case 2：共享引用大于 1 时复制一页并替换写入方映射。
Case 3：引用等于 1 时复用原页并恢复写权限。
Case 4：内核写回与用户写入均遵守 VMA/PTE 权限，拒绝写入原生只读页。
Post-Condition：父子独立写入、内核写回隔离、只读页拒写和回收测试通过。
```

## 提示词 6：双 GDB 调试、验收与证据整理

**负责人：2412763-王泽鼎**

```text
[PROMPT]
任务：双 GDB 调试、验收与证据整理。
使用实机环境的 RISC-V GDB 通过 stub 调试客户机，用带符号的宿主 GDB 调试 QEMU。给当前用户 ELF 加载符号，在真实 `ecall` 和 `sret` 指令处停住，记录 `pc`、`a0`、`scause`、`sepc`、`sstatus`、`sscratch`，在 QEMU 同一次运行中观察异常 helper、异常投递和返回 helper。阅读匹配 QEMU 版本的源码，解释 TCG 的翻译块和 Lab 2 地址翻译分支的联系。运行课程评分及 COW 专项验证，保留实际输出。交付一份 Markdown 报告、一份统一提示词和一份按顺序执行的截图步骤，明确记载源码或测试兼容性改动、实际分数、测试覆盖和任何验证限制。

[RELY]
- 使用带符号的宿主 QEMU、RISC-V GDB、bin/kernel、用户 ELF 与对应版本的 QEMU 源码。

[GUARANTEE]
- 保留实际寄存器与评分输出，提供可重复的命令、截图步骤和实验说明。

[SPECIFICATION]
Pre-Condition：QEMU GDB stub 可连接，内核与用户调试符号已加载。
Case 1：捕获用户 ecall、异常投递和 S 态入口，记录调用号及 PC。
Case 2：捕获 sret helper 和返回后的用户寄存器，说明 TCG 与 Lab 2 的联系。
Case 3：执行课程评分与 COW 专项，分别保存实际证据。
Post-Condition：报告、编号提示词、截图和实测日志可以交叉核对。
```
