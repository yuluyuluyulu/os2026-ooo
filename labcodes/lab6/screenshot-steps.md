# Lab 6 截图步骤

以下命令在 Linux 或 WSL 中运行，工作目录为 `labcodes/lab6`。如使用本项目的 Windows 路径，可先执行 `cd /mnt/d/cc-dp/os/labcodes/lab6`。保存图片时可按下 Windows 的 Win + Shift + S 框选终端。每张图保留可见的命令和测试结果。

## 01 · RR 自动评分

```bash
make grade SCHED=rr 2>&1 | tee evidence/grade-rr.log
```

截取末尾的 RR 单元测试、Stride 单元测试、用户程序输出检查和 `Total Score`。课程的 `grade` 会注入两套类的单元测试，即使本次上机选择的是 RR。

## 02 · Stride 自动评分

```bash
make grade SCHED=stride 2>&1 | tee evidence/grade-stride.log
```

截取命令中的 `SCHED=stride`、两套单元测试和总分。评分时 QEMU 和 GDB 默认使用 1234 端口，两条命令应依次运行。

## 03 · RR 和 Stride 的 QEMU 输出

```bash
python3 tools/run_sched_tests.py priority rr stride
for policy in rr stride; do
    echo "=== $policy ==="
    grep -E 'sched class:|main: pid|sched result:|init check memory pass' "evidence/priority-$policy.log"
done
```

截取两种调度器的名称、五个子任务的积累计数和 `sched result`。如需截取 QEMU 实时终端，可以依次执行 `make build-priority SCHED=rr` 与 `make qemu SCHED=rr`，看到内存回收检查后用 Ctrl+A，再按 X 退出。Stride 同样执行，将两条命令的 `rr` 都改成 `stride`。

## 04 · Challenge 1 的完成时间对照

```bash
python3 tools/run_sched_tests.py schedbench fifo sjf rr cfs
```

截取各策略的 `long-first`、`short-first` 和 `equal` 行。把 FIFO 与 SJF 的 `long-first` 放在同一张图，便于比较首跑顺序、平均响应和平均周转。可在下一张图展示 `evidence/schedbench-fifo.log` 与 `evidence/schedbench-sjf.log` 中的原始 `BENCH` 行。

## 05 · Challenge 2 的权重分配

```bash
python3 tools/run_sched_tests.py priority cfs
grep -E 'sched class:|main: pid|sched result:|init check memory pass' evidence/priority-cfs.log
```

截取 CFS 类名、五个子任务的计数和比例。输出为一次 QEMU 运行的观测，重复运行的计数可能有小幅变化。
