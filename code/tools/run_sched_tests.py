#!/usr/bin/env python3
"""Run scheduler workloads in QEMU and retain the guest console output."""

import argparse
from pathlib import Path
import re
import subprocess
from time import monotonic, sleep


ROOT = Path(__file__).resolve().parent.parent
POLICIES = ("rr", "stride", "fifo", "sjf", "cfs")
CLASS_NAMES = {"rr": "RR", "stride": "stride", "fifo": "FIFO", "sjf": "SJF", "cfs": "CFS"}
BENCH_ROW = re.compile(
    r"^BENCH (\S+) job=(\d+) work=(\d+) arrival=(\d+) start=(\d+) finish=(\d+)$",
    re.MULTILINE,
)


def run_qemu(qemu, workload, timeout, log_path):
    command = [
        qemu, "-machine", "virt", "-nographic", "-monitor", "none",
        "-bios", "default", "-kernel", "bin/ucore.img",
    ]
    if workload == "schedbench":
        command += ["-icount", "shift=0"]
    with log_path.open("wb") as serial:
        guest = subprocess.Popen(command, cwd=ROOT, stdout=serial, stderr=subprocess.STDOUT)
        try:
            deadline = monotonic() + timeout
            while True:
                console = log_path.read_text(encoding="utf-8", errors="replace")
                if ("init check memory pass." in console or "kernel panic" in console
                        or guest.poll() is not None or monotonic() >= deadline):
                    break
                sleep(0.05)
        finally:
            if guest.poll() is None:
                guest.terminate()
                try:
                    guest.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    guest.kill()
                    guest.wait()
    log_path.write_text(console, encoding="utf-8", newline="\n")
    if "init check memory pass." not in console or "user panic" in console:
        raise SystemExit(f"QEMU did not complete {workload}. See {log_path}")
    return console


def report_bench(console):
    grouped = {}
    for case, job, work, arrival, start, finish in BENCH_ROW.findall(console):
        grouped.setdefault(case, []).append(tuple(map(int, (job, work, arrival, start, finish))))
    if set(grouped) != {"long-first", "short-first", "equal"}:
        raise SystemExit("Missing benchmark scenarios in the guest output")
    for case, jobs in grouped.items():
        if sorted(job[0] for job in jobs) != [1, 2, 3, 4]:
            raise SystemExit(f"Incomplete job list for {case}")
        if any(not arrival <= start <= finish for _, _, arrival, start, finish in jobs):
            raise SystemExit(f"Invalid timestamps for {case}")
        response = sum(start - arrival for _, _, arrival, start, _ in jobs) / len(jobs)
        turnaround = sum(finish - arrival for _, _, arrival, _, finish in jobs) / len(jobs)
        makespan = max(job[4] for job in jobs) - min(job[2] for job in jobs)
        order = ",".join(str(job[0]) for job in sorted(jobs, key=lambda job: (job[3], job[0])))
        print(f"{case:12} start={order} response={response:.1f}ms "
              f"turnaround={turnaround:.1f}ms makespan={makespan}ms "
              f"throughput={len(jobs) * 1000 / makespan:.2f} jobs/s", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workload", choices=("priority", "schedbench"))
    parser.add_argument("policies", nargs="+", choices=POLICIES)
    parser.add_argument("--qemu", default="qemu-system-riscv64")
    parser.add_argument("--timeout", type=float, default=45)
    args = parser.parse_args()
    evidence = ROOT / "evidence"
    evidence.mkdir(exist_ok=True)
    for policy in args.policies:
        print(f"=== {policy} / {args.workload} ===", flush=True)
        subprocess.run(
            ["make", "-s", "-j4", f"build-{args.workload}", f"SCHED={policy}"],
            cwd=ROOT, check=True,
        )
        path = evidence / f"{args.workload}-{policy}.log"
        console = run_qemu(args.qemu, args.workload, args.timeout, path)
        expected_class = f"sched class: {CLASS_NAMES[policy]}_scheduler"
        if expected_class not in console:
            raise SystemExit(f"Unexpected scheduler. See {path}")
        if args.workload == "schedbench":
            report_bench(console)
        else:
            result = re.search(r"^sched result: (.+)$", console, re.MULTILINE)
            if result is None:
                raise SystemExit(f"Missing priority result. See {path}")
            print(result.group(0), flush=True)


if __name__ == "__main__":
    main()
