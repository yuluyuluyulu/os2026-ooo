#!/usr/bin/env python3
"""Build and run the independent Lab4 tests; retain actual output."""
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / '.test-output'
OUT.mkdir(exist_ok=True)


def main():
    for name, args in [('clean', ['clean']), ('build', ['-j4', 'DEFS=-DLAB4_SELFTEST'])]:
        result = subprocess.run(['make', *args], cwd=ROOT, capture_output=True, text=True)
        (OUT / ('lab4-selftest-' + name + '.log')).write_text(result.stdout + result.stderr)
        if result.returncode:
            raise SystemExit('Selftest build failed; see .test-output')
    try:
        result = subprocess.run(['qemu-system-riscv64', '-machine', 'virt', '-nographic',
                                 '-bios', 'default', '-kernel', 'bin/ucore.img'],
                                cwd=ROOT, capture_output=True, text=True, timeout=15)
    except subprocess.TimeoutExpired as exc:
        (OUT / 'lab4-selftest.log').write_bytes((exc.stdout or b'') + (exc.stderr or b''))
        raise SystemExit('FAIL: QEMU did not shut down within 15 seconds')
    output = result.stdout + result.stderr
    (OUT / 'lab4-selftest.log').write_text(output)
    required = ['[Selftest OOM rollback] PASS',
                '[Selftest switch and interrupt state] PASS', 'LAB4 SELFTEST ALL PASS']
    if result.returncode != 0 or 'panic' in output or not all(x in output for x in required):
        print(output)
        raise SystemExit('FAIL: independent Lab4 tests')
    print('\n'.join(required))
    print('QEMU exited normally (status 0)')


if __name__ == '__main__':
    main()
