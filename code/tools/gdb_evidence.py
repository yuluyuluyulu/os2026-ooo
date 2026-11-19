#!/usr/bin/env python3
"""Verify the first thread entry using the real QEMU GDB stub."""
from pathlib import Path
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / '.test-output'


def main():
    OUT.mkdir(exist_ok=True)
    subprocess.run(['make', 'clean'], cwd=ROOT, check=True, stdout=subprocess.DEVNULL)
    build = subprocess.run(['make', '-j4'], cwd=ROOT, capture_output=True, text=True)
    (OUT / 'lab4-gdb-build.log').write_text(build.stdout + build.stderr)
    build.check_returncode()
    with (OUT / 'lab4-gdb-qemu.log').open('w') as serial:
        qemu = subprocess.Popen(['qemu-system-riscv64', '-machine', 'virt', '-nographic',
                                 '-bios', 'default', '-kernel', 'bin/ucore.img', '-S',
                                 '-gdb', 'tcp:127.0.0.1:1235'], cwd=ROOT,
                                stdout=serial, stderr=serial)
        try:
            time.sleep(0.5)
            if qemu.poll() is not None:
                raise RuntimeError('QEMU startup failed; check port 1235 and the log')
            result = subprocess.run(['riscv64-unknown-elf-gdb', '-q', '-batch',
                                     '-x', 'tools/lab4_entry.gdb'], cwd=ROOT,
                                    capture_output=True, text=True, timeout=20)
            output = result.stdout + result.stderr
            (OUT / 'lab4-gdb.log').write_text(output)
            print(output)
            if result.returncode or 'LAB4 GDB ALL PASS' not in output:
                raise SystemExit('FAIL: GDB entry verification')
        finally:
            qemu.kill()
            qemu.wait()


if __name__ == '__main__':
    main()
