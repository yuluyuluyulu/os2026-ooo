# Lab 5 实验报告 · 用户程序

| 项目 | 内容 |
| --- | --- |
| 小组成员 | 2412930 林永圣、2414063 尹天宇、2412763 王泽鼎 |
| 环境 | WSL Ubuntu 22.04、GCC 15.1.0（RV64）、QEMU 7.0.0 virt、OpenSBI 1.0、单 hart |
| 相关材料 | [统一提示词](prompt.md)、[运行与截图步骤](screenshot-steps.md) |

## 1. 实验主线

启动时，OpenSBI 将控制权交给 ucore，内核初始化 Sv39、内存管理、Trap 入口以及 idle/init 内核线程。init 创建过渡线程，过渡线程借助 S 态断点异常走进装载入口。ELF 装载成功后，Trap 返回把该线程送到 U 态。用户进程用 `ecall` 请求内核服务，随后用 `fork` 创建子进程。进程退出时释放用户地址空间，父进程用 `wait` 领取退出码并回收 PCB 和内核栈。COW 在保持这一生命周期的前提下，将物理页复制延迟到首次写入。

## 2. 四个模块的规格与实现

| 模块 | 规格如何写 | 实现与验收 |
| --- | --- | --- |
| 一 · 系统调用 | 从用户库读取真实 ABI，列出寄存器、合法调用号、异常来源、返回值和用户指针校验条件 | 用户库用 `a0` 传编号、`a1–a5` 传参数。内核在 `CAUSE_USER_ECALL` 时将保存的 `epc` 加 4，用有界分发表调用对应 `sys_*`，将返回值写回 `a0`。空槽及越界编号返回 `-E_INVAL`。`getpid` 和非法编号均有课程断言 |
| 二 · 首个用户进程 | 定义从 `proc_init` 到 ELF 入口的控制流，以及装载的输入边界、资源所有权和失败条件 | `idleproc → init_main → user_main → kernel_execve`。用专用 `ebreak` 进入 S 态异常返回通道。装载成功后提交新地址空间，设置 U 态栈、`sepc`、`SPP=0`、`SPIE=1`，再由 `sret` 进入用户入口 |
| 三 · 复制进程 | 将发布新进程作为提交点，列出 PID、PCB、栈、Trapframe、VMA、页表和引用计数的一致性要求 | `do_fork` 先完成创建和 `copy_mm`，然后在关中断区注册 PID、哈希和进程树并唤醒子进程。父进程返回子 PID，子进程返回 0。内核线程沿用内核页表，`CLONE_VM` 路径共享已有 `mm`，普通 `fork` 有 eager 和 COW 两种构建模式 |
| 四 · 进程控制 | 用状态迁移规定退出、等待、唤醒、让出和终止，明确谁拥有最后的回收责任 | `do_exit` 切回内核页表，再释放末引用的 `mm`，记录退出码并变为僵尸。孤儿由 init 收养。父进程在 `do_wait` 完成退出码写回后回收子进程；`do_yield` 设置重调度标志；`do_kill` 标记退出并唤醒可中断等待，用户态忙循环在时钟 Trap 返回路径响应 |

### Trap、栈和地址空间

`SAVE_ALL` 用 `sscratch` 与 `sp` 交换。来自 U 态时，`sscratch` 预存内核栈顶，用户栈指针保存到 Trapframe。来自 S 态时沿用当前内核栈。保存后清零 `sscratch`，使嵌套的 S 态 Trap 使用正确的栈。`RESTORE_ALL` 根据保存的 SPP 判断目标特权级，返回 U 态时为下一次 Trap 写入内核栈顶。恢复 `sstatus`、`sepc` 和通用寄存器后，最后恢复 `sp` 并执行 `sret`。Trap 入口只对专用内核断点位置开放引导用 `SYS_exec`。用户异常根据原因解决 COW 或终止相应进程。

### ELF 装载与预加载时机

构建时，用户程序先由 `tools/user.ld` 链接成独立 ELF。内核链接时用 `--format=binary` 把 ELF 的字节放入内核映像，生成 `_binary_obj___user_*_out_start` 和 `_size` 符号。QEMU 加载内核映像时，嵌入的字节已随之进入 RAM。`exec` 发生后，`load_icode` 才按 `PT_LOAD` 建立用户映射，检查 ELF 标头、段边界和入口权限，复制文件字节、将 BSS 清零，配置用户栈和无映射的保护页。

常见 Linux 用户程序从文件系统获得可执行文件，内核根据 ELF 建立文件映射，许多页面按需加载，动态链接程序还可能装载解释器和共享库。本实验启动链使用静态链接的镜像内 ELF，装载时主动分配和填充用户页。这样可以在后续文件系统与完整按需调页机制尚未实现时验证 `exec` 和 U/S 切换。用户程序也可以通过 Lab 5 的 `exec(name, len, binary, size)` 传入自己可读的 ELF 字节。

### 回收、失败和调度

`do_execve` 保留旧 mm，直到新 ELF 全部验证和装载完成。这让用户态传入的 ELF 在读取期间保持可达，装载失败时也能返回旧程序。成功后先换页表并执行 `sfence.vma`，再降低旧 mm 引用。fork 失败时释放未发布的映射、页表、栈和 PCB。页表清理先删除叶子映射，再检查整张下级页表是否为空。

`do_wait` 在同一关中断区内检查子进程、设置 `WT_CHILD` 并调度，避免子进程在检查和入睡之间退出造成丢唤醒。回收前先完成退出码写回，写回失败仍可再次等待。init 结束检查同时核对 PCB 链表、物理空闲页与 SLOB 保留页之和、SLOB 活跃分配量。SLOB 扩展保留的空闲小对象页继续供分配器复用，单独统计可以区分这类缓存和实际泄漏。

### 启动与回收截图

![exit 测试的启动、等待和回收输出](evidence/screenshots/02-exit.png)

*图 1　默认程序 exit 由 PID 2 启动，父进程等待 PID 3 成功。最后出现 `exit pass.` 和 `init check memory pass.`。*

## 3. Challenge · Copy on Write

### 设计

使用 Sv39 PTE 软件保留位 bit 8 表示 `PTE_COW`。普通 fork 的用户可写页在父、子页表都清除 W 并标为 COW，物理页引用计数增加，对父进程原翻译执行 `sfence.vma`。原本只读的映射只增加引用，保留只读权限。`copy_range` 保留 eager 路径，使用 `make grade EAGER=1` 验证基础模块的逐页复制实现。

| 映射状态 | 触发事件 | 下一状态与处理 |
| --- | --- | --- |
| 独占可写，W=1、COW=0 | 普通 fork | 双方进入共享 COW，W=0、COW=1，物理页引用增加 |
| 共享 COW，引用大于 1 | fork | 新进程继续共享同一物理页，原映射保持只读 COW |
| 共享 COW，引用大于 1 | 用户 store 或内核合法写回 | 写入方分配并复制一页，换为独占可写映射，旧页引用减 1 |
| 独占 COW，引用等于 1 | 用户 store 或内核合法写回 | 原物理页保留，清 COW、置 W、刷新对应 TLB 项 |
| 原生只读，W=0、COW=0 | 写请求 | 用户非法写按异常退出，系统调用写回返回错误 |
| 任意有效映射 | 退出、解除映射或 fork 回滚 | 解除映射并降低物理页引用，最后一个引用释放该页 |

COW 缺页成功后保留原 `epc`，由 CPU 重试 store。`copy_to_user` 根据 VMA 与实际 PTE 检查全部目标页，先解除 COW 再写入。内存不足时，用户 store 失败会终止当前进程，系统调用写回失败向调用者报告错误。fork 中途失败可能留下父进程的独占 COW 映射，下一次写入即可恢复该页的 W 位。实验在单 hart、内核执行 COW 页表更新时不调度的条件下成立。多核扩展需要页表锁、并发引用管理和跨 hart TLB shootdown。

### Dirty COW 分析与防御回归

Dirty COW（CVE-2016-5195）是 Linux 在 COW 与涉及用户页面引用的路径之间发生竞态，导致写入落到原本只读的映射所对应的共享页。Lab 5 的页由内核静态 ELF 装载路径建立，框架没有 Linux 文件页缓存、`get_user_pages` 和相应的多线程地址空间变更接口。这里用只读页写回拒绝及跨进程隔离断言验证相同的权限原则。写入方必须确认 VMA 可写，只有带显式 COW 标记的 PTE 才能转为私有可写映射，内核写回也遵守同样的转换规则。[CVE-2016-5195](https://nvd.nist.gov/vuln/detail/cve-2016-5195)

`user/cow.c` 覆盖父子两个方向的写入隔离、对只读区的 `waitpid` 写回拒绝、`waitpid` 写回时旁观子进程保留原页内容，以及独占 COW 恢复写权限。日志显示数据页标志由 `0x113` 变为 `0x17`，分别代表含 COW 的用户只读页和可写用户页。测试还检查无效 ELF 的 `exec` 失败后原程序继续运行，退出后内核通过资源基线检查。[COW 串口日志](evidence/cow.log)

### COW 验证截图

![子进程写入隔离、只读页拒写和内核写回隔离](evidence/screenshots/03-cow-isolation.png)

*图 2　子进程写入保留了父进程原值，`waitpid` 拒绝向只读页写回。合法写回也保留了旁观子进程所见的原值。*

![独占 COW 页写入前后的页表映射和回收结果](evidence/screenshots/04-cow-permissions.png)

*图 3　虚拟页 `0x803000–0x804000` 的 PTE 标志从 `0x113` 变为 `0x17`。末尾显示父进程写入隔离、COW 测试通过及内存回收检查通过。*

## 4. 双 GDB 分支任务

客户机 GDB 加载 `bin/kernel` 与 `obj/__user_hello.out`，在用户库 `user_ecall` 上按 `a0=18` 筛选 `SYS_getpid`。宿主 GDB 同时调试带符号的 x86-64 QEMU 进程。两边记录来自同一次 QEMU 运行。[课程双 GDB 指导](http://oslab.mobisys.top/lab2026/_book/lab5/lab5_4_gdb_ecall.html)

| 阶段 | 实际观测 |
| --- | --- |
| 客户机发起调用 | `pc=0x800074`，当前指令为 `ecall`，`a0=18` |
| 宿主执行和投递异常 | `helper_raise_exception` 收到异常 8、`priv=0`。随后 `riscv_cpu_do_interrupt` 读取 `medeleg=0xf0b509` 和 `stvec=0xffffffffc0200db8` |
| 客户机进入 Trap | `pc=__alltraps`，`scause=8`，`sepc=0x800074`，SPP 为 0 |
| 执行返回 | 客户机停在 `trap_sret` 时 `sepc=0x800078`、`a0=2`。宿主 `helper_sret` 看到 `priv=1`、`SPP=0`、`SPIE=1` |
| 回到 U 态 | 客户机 PC 为 `0x800078`，跳过 4 字节 `ecall`，`a0=2`，`sp` 恢复为调用前的 `0x7fffffe0` |

QEMU 的 TCG 把客体指令翻译为中间操作，再生成宿主代码。`trans_ecall` 通过 `generate_exception` 写入该指令的客体 PC，生成对异常 helper 的调用。运行到 helper 时，CPU 退出 TB，`riscv_cpu_do_interrupt` 根据来源特权级确定异常号并按 `medeleg` 委托，保存 `sepc`、更新 `scause` 和 `sstatus`，转到 S 态 `stvec`。`trans_sret` 生成 `helper_sret` 调用并退出 TB，helper 从 SPP 决定返回级别，从 SPIE 恢复 SIE，返回 `sepc` 作为下一个 PC。宿主回溯显示两个执行 helper 都从生成的 `code_gen_buffer` 进入。Lab 2 的地址翻译观测也发生在 TCG 系统模拟路径，客体访存先查询模拟 TLB，未命中时才由 SoftMMU 进入 RISC-V 的页表遍历。[QEMU 7.0.0 指令翻译](https://github.com/qemu/qemu/blob/v7.0.0/target/riscv/insn_trans/trans_privileged.c.inc) · [异常投递](https://github.com/qemu/qemu/blob/v7.0.0/target/riscv/cpu_helper.c) · [返回 helper](https://github.com/qemu/qemu/blob/v7.0.0/target/riscv/op_helper.c) · [TCG 文档](https://www.qemu.org/docs/master/devel/tcg.html)

原始证据见 [客户机 GDB](evidence/gdb-guest.log)、[宿主 GDB](evidence/gdb-host.log) 和 [同一次运行摘取的 TCG 指令块](evidence/gdb-tcg.log)。

### 双 GDB 调试截图

![宿主 GDB 加载 QEMU 符号并设置三个临时断点](evidence/screenshots/05-host-breakpoints.png)

*图 4　首次输入第三个断点时，`run` 被一并解析为断点条件的一部分，触发语法错误。将断点和 `run` 分开执行后，三个临时断点均设置成功，QEMU 启动并等待客户机连接。*

![客户机 GDB 在 getpid 的 ecall 前停住](evidence/screenshots/06-guest-ecall.png)

*图 5　加载 `hello` 的用户 ELF 符号后，客户机在 `pc=0x800074` 的 `ecall` 停住，`a0=18`，用户栈指针为 `0x7fffffe0`。*

![QEMU 命中异常 helper 并进入异常投递函数](evidence/screenshots/07-host-ecall.png)

*图 6　宿主在 `helper_raise_exception` 观察到异常号 8、`priv=0` 和用户 PC `0x800074`，继续后命中 `riscv_cpu_do_interrupt`。宿主 GDB 能显示断点和参数，但找不到调试信息所指向的本地源码文件。*

![宿主 GDB 显示异常委托寄存器和异常入口地址](evidence/screenshots/08-host-delegation.png)

*图 7　异常号仍为 8，`medeleg=0xf0b509` 的第 8 位为 1，将该异常委托给 S 态。此时 `stvec=0xffffffffc0200db8`。*

![客户机在 __alltraps 入口和 trap_sret 返回前的寄存器](evidence/screenshots/09-guest-trap-sret.png)

*图 8　进入 `__alltraps` 时 `scause=8`、`sepc=0x800074`。到达 `trap_sret` 时，内核已将 `sepc` 加 4，并把返回值 2 写入 `a0`。*

![宿主在 helper_sret 检查特权级和返回 PC](evidence/screenshots/10-host-sret.png)

*图 9　执行 `helper_sret` 时，当前为 S 态（`priv=1`），`SPP=0` 指定返回 U 态，`SPIE=1`，返回地址为 `0x800078`。*

![客户机执行 sret 后回到用户代码](evidence/screenshots/11-guest-return.png)

*图 10　返回后 PC 为 `0x800078`，`a0=2`，用户栈指针恢复到 `0x7fffffe0`。*

## 5. 提示词写法与实际修正

先把指导书的函数清单、输入输出、资源所有权和验收条件拆成四段规格，再在同一份提示词中串联依赖、COW、实测与报告要求。每段给出可阅读的源文件和应保持的 ABI，从最小测试逐步进入全量评分。下列记录汇总本次与 AI 协作时实际出现的问题和验证过程。[统一提示词](prompt.md)

| 现象 | 如何定位及修正 |
| --- | --- |
| OpenSBI 输出后停住 | 首次串口显示 `Next Address=0`，将裸镜像改用 `-kernel`。客户机 GDB 又观察到开启 Sv39 后对低地址 `0x80200038` 取指缺页，移植 Lab 4 临时恒等映射，重新编译入口，并在启动完成后移除该映射 |
| `exit` 能跑，但 `hello` 等进入普通内核断点分支 | 评分失败和串口断点地址指向 `kernel_execve` 的寄存器准备。固定 `a0` 后调用 `strlen` 会使用同一个调用方保存寄存器。调用者先算程序名字面量长度，汇编入口只负责传参和触发异常 |
| `divzero` 没得到预期的 `-1` | C 整数除零没有定义，优化生成的代码可能省去目标除法。用例改为执行 RV64 `divw`，保留评分期望，最终串口观察到 `value is -1.` |
| eager 版的一次评分缺少 spin 的完整父进程输出行 | 字符输出经独立系统调用逐字提交，父子都可运行时，宿主负载会影响时钟抢占落点。评分启动选项改为 QEMU guest 指令计时，课程断言、注入脚本和评分预期保持一致，两个模式重跑均通过 |
| 交叉 GDB 无法按 x86-64 调试 QEMU | 检查其支持的架构和 QEMU DWARF 信息。先用客户机 GDB 连 RISC-V stub，再将独立 x86-64 GDB 解包到工作区备份目录，实际命中 QEMU 的投递和返回 helper |
| 用户 `syscall` 调试符号和内核同名 | 加载对应用户 ELF，给 `ecall` 和 `sret` 各保留明确的汇编符号，用硬件断点定位具体指令，并按调用编号筛选 `getpid` |

## 6. 与操作系统原理的对应

| OS 原理 | 本实验的对应关系 |
| --- | --- |
| 受控陷入和特权级 | U 态 `ecall` 经 S 态 Trap 入口验证参数和编号，`sret` 恢复权限与执行位置。Lab 5 的寄存器 ABI 由实验用户库约定 |
| 进程上下文和调度 | Trapframe 描述异常前现场，`context` 保存内核切换所需的调用约定寄存器，PCB 保存资源与关系。时钟和 `yield` 设重调度标志，调度器选择可运行进程 |
| 进程与程序映像 | `fork` 产生新 PID 和执行上下文，`exec` 在同一进程内换映像，`exit` 与 `wait` 分担退出和最终回收 |
| 虚拟内存和延迟复制 | VMA 表示区域权限，PTE 控制硬件访问；TLB 需要随映射权限变化刷新。COW 通过写异常把复制成本转移到实际写入时 |
| 保护和资源所有权 | 用户指针先验证区域和页权限。PCB、地址空间和物理页分别由进程生命周期、mm 引用和映射引用管理 |

本实验未展开的 OS 原理包括文件描述符及文件系统语义、页缓存和支持磁盘 I/O 的缺页、换页策略、动态链接、信号和 POSIX 线程接口、多核抢占调度以及跨核 TLB 一致性。

## 7. 验证与提交材料

| 验证项 | 命令及结果 |
| --- | --- |
| 默认 COW | `make grade`，13 个程序，**130/130**。[课程评分日志](evidence/grade-cow.log) |
| eager 完整复制 | `make grade EAGER=1`，13 个程序，**130/130**。[课程评分日志](evidence/grade-eager.log) |
| COW 专项 | `make build-cow` 后运行 `make qemu`，出现 `cow pass.` 与 `init check memory pass.`。[COW 串口日志](evidence/cow.log) |
| 用户态成功 exec | 在临时副本构建 `execprobe`，由 PID 2 传入嵌在只读数据中的 `hello` ELF。新程序打印 `I am process 2.` 和 `hello pass.`，随后完成资源回收。[用户 exec 串口日志](evidence/user-exec.log) |
| 双 GDB | 同一次运行记录 `ecall → __alltraps → sret → 用户下一条指令`，对应宿主异常处理和返回 helper 均命中。[客户机](evidence/gdb-guest.log) · [宿主](evidence/gdb-host.log) |

### 课程评分截图

![两次 Lab 5 课程评分均显示 130/130](evidence/screenshots/01-grade.png)

*图 11　截图保留了两次评分的总分；COW 与 eager 两种模式的完整输出分别见上表链接。*

评分脚本的 QEMU 启动参数使用 `-kernel` 和 `-icount shift=3,align=off,sleep=off`。构建时课程自带的 `testbss` 仍因有意越界写触发 GCC 警告，该用例在 QEMU 中通过。截图的复现命令和应保留字段见 [运行与截图步骤](screenshot-steps.md)。
