---
id: BUG-2174
title: Lab reports success when a worker exits with tests left unreported
status: open
kind: test
stage: Tools
reported: 2026-12-29
source: Isolated lab runner audit
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1177, BUG-0073
---

## Report
Select three parallel cases on one lane. If opening the second test log fails, the thread can exit while the third case remains queued. After a passing first result, `lab.py run` prints `PASSED: 1/1`, writes `ok=true` and `**all passed**`, and returns 0.

## Root cause
In `tools/lab.py`, `cmd_run.take()` removes a case before `worker()` calls `gated()`. `run_one()` opens the log at line 726. An uncaught exception bypasses `report()`. `Thread.join()` waits for termination without forwarding the error. The final verdict checks `all(r["ok"] for r in results)` and derives its denominator from the rows received.

## Fix
Open. Record exceptions against the current test and lane, propagate worker errors after cleanup and fail the run if any selected case remains unaccounted for. Track intentional early stops from the repeat policy separately.

## Verification
Isolated `lab_scheduler.py` probe on c4c41e0d. Exercise the real argument parser, worker loop, log open and summary writers with simulated tests, gates and lane operations. Make `second.log` a directory in a temporary run to force `IsADirectoryError`. The first case alone appears in the successful JSON. Three passing controls return 0 with 3/3. Returning a normal failure for the second case returns 1 with 2/3. No game or subprocess ran. The injected filesystem error tests exception handling, not the frequency of real disk failures.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
