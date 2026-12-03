# Lab 5 提示词

## 统一提示词

你正在协作完成 2026 版 ucore RISC-V Lab 5。请使用我的 Lab 5 压缩包作为框架，按课程指导书练习、Challenge 和 GDB 分支依次实现。在独立的 Lab 5 目录工作。以课程现有函数、类型和 ABI 为约束，复用 workspace 内已有的 Lab 2–4 实现，并对照标注核对依赖和完成范围。记录所有兼容性修正和失败原因。课程要求在代码中保留 lab5 模块标记并填写成员学号，优先沿用小组已有分工，待确认的内容放入报告。

## 模块一 · 系统调用规格（林永圣）

以 `user/libs/syscall.c` 和 `libs/unistd.h` 为准，核对 `a0` 调用号、`a1–a5` 参数和 `a0` 返回值。实现 `exception_handler`、`syscall` 及 exit、fork、wait、exec、yield、kill、getpid、putc、pgdir 的内核包装。用户 `ecall` 精确推进 `epc` 4 字节，分发表先检查越界和空槽。用户指针同时按 VMA 和实际页表权限验证。验收合法 `getpid`、空槽编号、用户态异常和不可写的退出状态地址。

## 模块二 · 首个用户进程规格（林永圣）

明确 `proc_init → init_main → user_main → kernel_execve → do_execve → load_icode → sret` 每一步的输入、状态与失败处理。内核过渡入口需要进入 Trap 返回链，保留 SBI 原调用路径。ELF 校验要在读取程序头、文件段和入口之前检查大小与范围；按 `PT_LOAD` 设置权限、复制已初始化数据、清零 BSS，并设置栈顶和保护页。装载失败回收新映射并保留原程序，成功才切换页表和 Trapframe。恢复宏根据 SPP 处理 U/S 返回栈，并为下一次用户陷入设置 `sscratch`。验证用户入口、BSS、程序退出和 init 的资源回收。

## 模块三 · 用户进程复制规格（尹天宇）

用 `do_fork → copy_mm → dup_mmap → copy_range` 分层说明所有权。内核线程沿用内核映射，`CLONE_VM` 增加现有 mm 引用，普通 fork 构建新的 PCB、内核栈、Trapframe、VMA 和用户页表。父进程返回新 PID，子进程返回 0。所有资源准备成功后，在关中断区注册 PID、哈希和亲属关系，再唤醒。失败按逆序回收。保留逐页复制路径以独立验证基础模块。

## 模块四 · 退出、等待和调度规格（尹天宇）

定义 RUNNABLE、SLEEPING 和 ZOMBIE 状态变化。退出先切出待回收页表，释放最后一个 mm 引用，记录退出码，唤醒等待者，孤儿交给 init。wait 支持指定子 PID 或任意孩子，在检查与睡眠之间避免丢唤醒，写回成功后才摘链和回收栈。yield 设置调度标志。kill 标记退出并唤醒可中断目标，时钟和用户 Trap 返回路径应能处理忙循环中的目标。验收 `badarg`、`exit`、`spin`、`forktest` 及资源基线。

## COW Challenge 规格（王泽鼎）

默认使用 COW，另外保留 eager 构建开关。fork 共享物理页，并将原可写映射在双方设置成带软件 COW 位的只读映射，同时更新引用计数并刷新旧的父 TLB 翻译。页故障需要验证 VMA 写权限和 PTE 的 COW 位。多引用时复制，单引用时复用，内核向用户缓冲区写回同样走该权限转换。检查 OOM、fork 回滚、退出和只读代码页。增加可运行的用户测试，覆盖父写、子写、跨进程隔离、合法 copyout、只读拒绝和回收。报告用状态迁移表说明路径，结合 Dirty COW 的权限一致性问题设计防御性回归，并说明本实验单 hart、内核调度和文件系统接口的范围。

## GDB、验收与交付（王泽鼎）

使用实机环境的 RISC-V GDB 通过 stub 调试客户机，用带符号的宿主 GDB 调试 QEMU。给当前用户 ELF 加载符号，在真实 `ecall` 和 `sret` 指令处停住，记录 `pc`、`a0`、`scause`、`sepc`、`sstatus`、`sscratch`，在 QEMU 同一次运行中观察异常 helper、异常投递和返回 helper。阅读匹配 QEMU 版本的源码，解释 TCG 的翻译块和 Lab 2 地址翻译分支的联系。运行课程评分及 COW 专项验证，保留实际输出。交付一份 Markdown 报告、一份统一提示词和一份按顺序执行的截图步骤，明确记载源码或测试兼容性改动、实际分数、测试覆盖和任何验证限制。
