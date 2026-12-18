---
id: BUG-1872
title: Boot: RTSS crash dialog locks exclusive-fullscreen displays and calls GetModuleHandleExW on the crashed thread before lock-free short crash report
status: open
kind: freeze
stage: Boot
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regression of BUG-1853)
role: both
versions: 0.8.8.5
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
When RTSSHooks.dll crashed Spore in exclusive D3D9 fullscreen, the frozen game window covered the modal MessageBoxW for up to 5 minutes (or forever in exit_report), and checking RTSS on the faulting thread risked Loader Lock deadlock before writing the short crash report.

## Root cause
sporekit/diag.cpp:925-961,1124-1174 called is_rtss_fault() (which invokes GetModuleHandleExW) on the faulting thread before the lock-free short report, did not hide/minimize game_window() before MessageBoxW, and blocked indefinitely in exit_report.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
