---
id: BUG-2010
title: SporeKit: prevent watchdog SuspendThread deadlock under modal dialogs and lower SetThreadStackGuarantee to 16 KB with native Win unit tests
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 2 Wine/Proton deadlock & stack audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 0ef6844e
tests: make test, tools/tests/win_unit.py
signature:
docs:
switch: none (deadlock prevention and stack-budget fix; `stack_guarantee_kb` configurable in ini)
related: BUG-0056, BUG-0246
---

## Report
Audit of `sporekit/watchdog.cpp` and `sporekit/diag.cpp` found two reliability hazards:
1. Under Wine/Proton or Windows modal `#32770` dialogs (e.g. startup/save prompts), `watchdog.cpp` could call `SuspendThread` + `GetThreadContext` on the main thread while it held user32/loader locks inside a visible modal dialog, causing a deadlock or false-positive freeze report.
2. `sporekit/diag.cpp` reserved a hardcoded 64 KB via `SetThreadStackGuarantee` out of `SporeApp.exe`'s 1024 KB main-thread stack reserve, even though `veh` + `crash_filter` needs under 10 KB, unnecessarily shrinking available main-thread stack by 48 KB.

## Root cause
`watchdog.cpp` did not check whether the main thread currently owned a visible `#32770` dialog window, and `diag.cpp` used an overly large hardcoded stack guarantee without real-query logging or native Win32 test coverage.

## Fix
- Added a `main_has_visible_dialog()` guard in `sporekit/watchdog.cpp` to skip `SuspendThread` + `GetThreadContext` while a modal `#32770` dialog is visible on the main thread.
- Lowered the default `SetThreadStackGuarantee` in `sporekit/diag.cpp` to a configurable 16 KB (`stack_guarantee_kb`) and logged the actual OS-returned guarantee size.
- Added `test_native_win_stack_and_unicode_paths` to `tests/win_tests.cpp` verifying `SetThreadStackGuarantee` and Cyrillic/space `slotfs`/`inifile` handling under native Win32/Wine.

## Verification
- no-fail-run: verified directly under Wine via `SPORE_LANE=9 python3 tools/tests/win_unit.py` (`test_native_win_stack_and_unicode_paths` PASS) and `make test`.
- PASS `SPORE_LANE=9 python3 tools/tests/win_unit.py` and `make test`.

## History
- 2026-12-22: filed and fixed during Wave 2 Wine/Proton audit.
- 2026-12-22: released in 0.8.10.
