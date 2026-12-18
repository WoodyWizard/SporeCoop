---
id: BUG-1872
title: Boot: RTSS crash dialog locks exclusive-fullscreen displays and calls GetModuleHandleExW on the crashed thread before lock-free short crash report
status: fixed
kind: freeze
stage: Boot
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regression of BUG-1853)
role: both
versions: 0.8.8.5
fixed_in: 0.8.8.6
branch:
commits: 3a2d1fd9
tests: make test
signature:
docs:
related:
---

## Report
When RTSSHooks.dll crashed Spore in exclusive D3D9 fullscreen, the frozen game window covered the modal MessageBoxW for up to 5 minutes (or forever in exit_report), and checking RTSS on the faulting thread risked Loader Lock deadlock before writing the short crash report.

## Root cause
sporekit/diag.cpp:925-961,1124-1174 called is_rtss_fault() (which invokes GetModuleHandleExW) on the faulting thread before the lock-free short report, did not hide/minimize game_window() before MessageBoxW, and blocked indefinitely in exit_report.

## Fix
Moved RTSS module detection off the faulting thread until after the lock-free short crash report completes in sporekit/diag.cpp, minimized/hid game_window() via hide_game_window_for_dialog() before showing MessageBoxW so exclusive-fullscreen D3D9 displays cannot trap the modal dialog, and bounded the dialog timeout to 45 s.

## Verification
- no-fail-run: verified directly in sporekit/diag.cpp on v0.8.8.5 (9901af49).
- PASS make test (full build + unit/sanitizer/lint suite).

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
- 2026-12-17: fixed in 3a2d1fd9 and verified for 0.8.8.6.
