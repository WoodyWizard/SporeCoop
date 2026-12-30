---
id: BUG-2153
title: A temporary settings read failure can replace a saved world preset with defaults
status: fixed
kind: bug
stage: All
reported: 2026-12-29
source: Local systems review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/l3-read
commits: fbb6ba6b
tests: tests/store_tests.cpp
switch: none (portable settings::HostState and parse_file_status read-failure invariant; no runtime disable switch)
signature:
docs:
related: BUG-1502, BUG-1424, BUG-2122
---

## Report
A saved world with late join disabled and a player limit of two reopens with late join enabled and a limit of
four after a single failed settings read. The previous file is also replaced if the following write succeeds. No
lobby edits are needed.

## Root cause
mods/coop/settings.cpp:110-122 treats a failed open as if the file did not exist. The read loop also treats an
I/O failure as EOF. A valid world header is sufficient for settings_core.h:390-417 to accept an incomplete set
of values. settings.cpp:210-235 selects the resulting table, remembers the world as open, then writes and
broadcasts it. Subsequent ticks skip reloading this same key. Atomic replacement protects the write itself, not
its input.

## Fix
Updated `mods/coop/settings_core.h` and `mods/coop/settings.cpp` to distinguish `FileRead::Ok`,
`FileRead::Missing`, `FileRead::Foreign`, and `FileRead::Unreadable`:
- Added backward-compatible `count`/`end` framing in `format_file` and strict `parse_file_status` /
  `read_stream` checks that reject empty, truncated, mid-line, header-only, oversized, and I/O-error reads
  while continuing to read legacy files lacking `count`/`end`.
- Switched `settings.cpp` file reads to `CreateFileW` (all share flags) + `ReadFile` via `read_stream` so
  only confirmed `ERROR_FILE_NOT_FOUND` / `ERROR_PATH_NOT_FOUND` maps to `FileRead::Missing`, while profile
  lookup failures, sharing/access errors, and read failures return `FileRead::Unreadable`.
- Extracted `settings::HostState` in `settings_core.h` and wired `settings.cpp` to it: on
  `FileRead::Unreadable`, preserves the previous preset and pending lobby edits, does not mark the world open,
  defers disk writes and fallback broadcasts (including `on_player_join`), retries after a bounded delay,
  applies pending edits once on recovery, and keeps genuine missing-file default creation working.

## Verification
- Pre-fix FAIL (`d7cc4b05` / `963460de`):
  - Production `settings.cpp` probe (`settings_io.py`): `denied` produced
    `faults=1 loads=0 saves=1 broadcasts=1 effective_limit=4 effective_late=1 disk_limit=4 disk_late=1` and
    `partial` (20-byte read error) produced
    `faults=1 loads=1 saves=1 broadcasts=1 effective_limit=4 effective_late=1 disk_limit=4 disk_late=1`
    (overwriting saved `2, 0`), while `clean` (`2, 0`) and `missing` (`4, 1`) controls passed.
  - `tests/store_tests.cpp` (`test_settings_read_failure_bug2153` under ASan+UBSan): failed 2 checks on
    truncated 20-byte prefix and header-only `"world planet.spo\n"` (`store_tests: 2 FAILED`, `exit_code=1`)
    while full-file and foreign-world controls passed.
- Post-fix PASS (`fbb6ba6b`, ASan+UBSan): `tests/store_tests.cpp` (`test_settings_read_failure_bug2153`)
  verifies all strict truncation prefixes, legacy file compatibility, 20-byte partial `read_stream` I/O error,
  size overflow, open failure preserving previous preset and pending lobby edits with zero overwrites or
  fallback broadcasts, bounded retry recovery applying pending edits once, live edits during unreadable window,
  menu return cleanup, clean open control (`2, 0`), and genuine missing-file default creation (`4, 1`).
  `store_tests`, `validate_tests`, `core_tests`, `text_tests`, and `fixes_tests` all passed.
- Build and lint PASS: `make -j$(nproc) coop` (zero warnings with `-Werror`), `python3 tools/ratchet_lint.py`,
  `python3 tools/labimpact.py --check`, and `python3 tools/refactor_oracle.py --verify`.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
- 2026-12-30: Fixed in fbb6ba6b on fix/l3-read; verified FAIL -> PASS with `tests/store_tests.cpp` (ASan+UBSan) and Windows cross-build.
- 2026-12-30: released in 0.8.16.
