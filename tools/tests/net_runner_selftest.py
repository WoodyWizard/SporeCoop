#!/usr/bin/env python3
"""Exercise the real net test selectors, including misspellings and empty shard runs."""
import os
import subprocess
import sys


def main(binary):
    runner = os.path.join(os.path.dirname(__file__), 'shards.py')
    cases = [
        ([binary, '--only', 'test_buffer'], 0),
        ([binary, '--only', 'test_bufferr'], 2),
        ([binary, '--only', 'test_buffer,test_bufferr'], 2),
        ([binary, '--only', ''], 2),
        ([binary, '--shard', '1/2typo', '--only', 'test_buffer'], 2),
        ([binary, '--shard', '999/999'], 2),
        ([sys.executable, runner, '1', binary, '--only', 'test_buffer'], 0),
        ([sys.executable, runner, '0', binary], 2),
        ([sys.executable, runner, '-1', binary], 2),
    ]
    failures = 0
    for cmd, code in cases:
        p = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
        if p.returncode != code or (code == 0 and 'buffer roundtrip' not in p.stdout):
            failures += 1
            print(f'FAIL {cmd!r}: expected exit {code}, got {p.returncode}, {p.stdout!r} {p.stderr!r}')
    print(f'net_runner_selftest: {len(cases)} cases, {failures} failures')
    return int(failures != 0)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1]))
