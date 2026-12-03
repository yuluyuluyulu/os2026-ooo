# Lab 5 运行与截图步骤

代码目录是 `D:\cc-dp\os\lab5`。下面的命令在 WSL Ubuntu 22.04 中执行。用 Windows 的 `Win+Shift+S` 截取终端区域，按各步骤的文件名保存。可以先对照 [已保存的实际日志](evidence/) 确认截图应包含的字段。

## 1. 课程评分

PowerShell 中打开 WSL。

```powershell
wsl -d Ubuntu-22.04
```

在 WSL 执行评分并显示末尾结果。默认运行 COW 版。评分脚本在临时副本注入课程测试。

```bash
cd /mnt/d/cc-dp/os/lab5
set -o pipefail
make grade 2>&1 | tee /tmp/lab5-grade-cow.log
tail -n 28 /tmp/lab5-grade-cow.log
```

截取 `exit`、`spin`、`forktest` 的 `OK` 和总分，保存为 `lab5-01-grade.png`。需要同时展示基础逐页复制实现时，运行下面命令并另存 `lab5-01b-grade-eager.png`。

```bash
make grade EAGER=1 2>&1 | tee /tmp/lab5-grade-eager.log
tail -n 28 /tmp/lab5-grade-eager.log
```

## 2. 默认程序启动、退出和等待

```bash
make clean
make -j8
make qemu
```

截取 `kernel_execve: pid = 2, name = "exit".`、子进程输出、`waitpid 3 ok.`、`exit pass.` 和 `init check memory pass.`，保存为 `lab5-02-exit.png`。QEMU 会继续运行。先按 `Ctrl+A`，松开后按 `X` 返回 shell。

## 3. COW Challenge

```bash
make build-cow
make qemu
```

- 截取 `child write isolated`、`read-only copyout rejected` 和 `kernel copyout isolated`，保存为 `lab5-03-cow-isolation.png`。
- 截取 `mappings before exclusive write` 和 `mappings after exclusive write` 的数据段。当前构建中，`0x803000–0x804000` 从 `0x113` 变为 `0x17`。同时记录 `parent write isolated`、`cow pass.` 和 `init check memory pass.`，保存为 `lab5-04-cow-permission.png`。

结束后按 `Ctrl+A`、`X`。相同流程的实测输出见 [COW 串口日志](evidence/cow.log)。

## 4. 双 GDB 准备

关闭第一至三步的 QEMU，避免端口冲突。在 WSL 的终端 A 构建 `hello`，确认用户态 `ecall` 地址。64 位宿主 GDB 调试 QEMU，RISC-V 交叉 GDB 调试客户机。

```bash
cd /mnt/d/cc-dp/os/lab5
make build-hello
riscv64-unknown-elf-nm obj/__user_hello.out | grep ' user_ecall$'
qemu_bin=$(readlink -f "$(command -v qemu-system-riscv64)")
file "$qemu_bin"
```

实测的 `user_ecall` 位于 `0x800074`，下一条指令为 `0x800078`。下面宿主断点中的 `0x800078` 用当前构建地址加 4 替换。若本机已有原生 `gdb`，用它启动以下 QEMU。当前工作区也保留验证时临时解包的宿主 GDB，见后面的备用命令。

```bash
gdb -nx --args "$qemu_bin" -machine virt -display none -monitor none \
  -serial file:/tmp/lab5-serial.log -bios default -kernel bin/ucore.img \
  -gdb tcp:127.0.0.1:1234 -S
```

当前工作区中若 `gdb` 不在 PATH，可在终端 A 使用这份已经解包并验证的本地副本。

```bash
host_tools=/mnt/d/cc-dp/os/.local-backup/lab5-host-tools/root/usr
LD_LIBRARY_PATH="$host_tools/lib/x86_64-linux-gnu" \
  "$host_tools/bin/gdb" -nx --args "$qemu_bin" -machine virt -display none \
  -monitor none -serial file:/tmp/lab5-serial.log -bios default \
  -kernel bin/ucore.img -gdb tcp:127.0.0.1:1234 -S
```

在终端 A 的宿主 `(gdb)` 输入这些命令，`run` 后 QEMU 等待客户机连接。

```gdb
set pagination off
set disable-randomization off
tbreak helper_raise_exception if exception == 8 && env->priv == 0 && env->gpr[10] == 18
tbreak riscv_cpu_do_interrupt if cs->exception_index == 8 && ((RISCVCPU *)cs)->env.priv == 0 && ((RISCVCPU *)cs)->env.gpr[10] == 18
tbreak helper_sret if env->priv == 1 && env->sepc == 0x800078 && env->gpr[10] == 2
run
```

## 5. 截取 ecall、异常投递及 sret

在终端 B 打开另一个 WSL 终端并连接客户机。

```bash
cd /mnt/d/cc-dp/os/lab5
make gdb
```

1. 在终端 B 加载用户符号并停到具体的 `getpid` 调用。截取 `ecall`、`pc`、`a0=18` 和 `sp`，保存为 `lab5-05-guest-ecall.png`。

   ```gdb
   set pagination off
   set confirm off
   add-symbol-file obj/__user_hello.out
   hbreak *user_ecall if $a0 == 18
   continue
   x/i $pc
   info registers pc a0 sp
   delete 1
   si
   ```

2. 终端 B 的 `si` 会等待宿主断点继续。到终端 A 查看 `helper_raise_exception` 的参数，保存为 `lab5-06-host-ecall.png`。在终端 A 输入 `continue` 即可停在第二个宿主断点。

   ```gdb
   bt 2
   p exception
   p env->priv
   p/x env->pc
   continue
   ```

3. 终端 A 查看异常投递的寄存器，保存为 `lab5-07-host-delegation.png`，然后在 A 输入 `continue`。

   ```gdb
   set $state = &((RISCVCPU *)cs)->env
   p cs->exception_index
   p/x $state->medeleg
   p/x $state->stvec
   continue
   ```

4. 回到终端 B，上一条 `si` 将停在 `__alltraps`。此处截取 `scause=8`、`sepc` 和 `stvec`，保存为 `lab5-08-guest-trap.png`。继续到 `trap_sret`，截图应显示 `sepc=原 PC+4` 和 `a0=2`，保存为 `lab5-09-guest-sret.png`。然后在 B 单步执行 `sret`。

   ```gdb
   x/i $pc
   info registers pc scause sepc stvec sstatus sscratch
   hbreak *trap_sret
   continue
   x/i $pc
   info registers pc sepc sstatus a0 sscratch
   delete 2
   si
   ```

5. 回到终端 A 的 `helper_sret`。截取 `priv=1`、`sepc`、`SPP=0` 和 `SPIE=1`，保存为 `lab5-10-host-sret.png`。输入 `continue` 后，终端 B 的 `si` 结束。

   ```gdb
   bt 2
   p env->priv
   p/x env->sepc
   p (env->mstatus >> 8) & 1
   p (env->mstatus >> 5) & 1
   continue
   ```

6. 终端 B 查看返回点，截取 PC 在用户地址 `0x800078` 附近、`a0=2`，以及恢复的用户 `sp`。保存为 `lab5-11-guest-return.png`，执行 `detach` 后退出客户机 GDB。最后在终端 A 按 `Ctrl+C` 停住该调试会话，再用 `kill` 和 `quit` 关闭本次启动的 QEMU。

   ```gdb
   x/i $pc
   info registers pc a0 sp
   detach
   quit
   ```

7. 可用以下命令展示同一次双 GDB 调试中保存的 TCG 指令块，截图保留 `call raise_exception` 和 `call sret`，保存为 `lab5-12-tcg.png`。

   ```bash
   cd /mnt/d/cc-dp/os/lab5
   cat evidence/gdb-tcg.log
   ```

宿主断点期间，客户机控制台等待属于正常现象。在宿主继续后再操作客户机。完整的双端观测见 [宿主 GDB 日志](evidence/gdb-host.log) 和 [客户机 GDB 日志](evidence/gdb-guest.log)。
