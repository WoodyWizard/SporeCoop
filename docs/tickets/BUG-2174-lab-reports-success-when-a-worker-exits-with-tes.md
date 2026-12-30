---
id: BUG-2174
title: Lab reports success when a worker exits with tests left unreported
status: fixed
kind: test
stage: Tools
reported: 2026-12-29
source: Isolated lab runner audit
role: both
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: f34023af
tests: tools/tests/lab_selftest.py
signature:
docs:
related: BUG-1177, BUG-0073
---

## Report
Select three parallel cases on one lane. If opening the second test log fails, the thread can exit while the third case remains queued. After a passing first result, `lab.py run` prints `PASSED: 1/1`, writes `ok=true` and `**all passed**`, and returns 0.

## Root cause
In `tools/lab.py`, `cmd_run.take()` removes a case before `worker()` calls `gated()`. `run_one()` opens the log at line 726. An uncaught exception bypasses `report()`. `Thread.join()` waits for termination without forwarding the error. The final verdict checks `all(r["ok"] for r in results)` and derives its denominator from the rows received.

## Fix
Updated `tools/lab.py` `cmd_run()` to catch and record uncaught worker and exclusive-loop exceptions (`record_worker_error`), emit a `FAIL` row for the affected test, track every expected selected test instance (including `#N` repeat suffixes) against `results` and intentional `dropped_repeats`, synthesize `FAIL` rows for any unaccounted tests, record `expected`, `dropped_repeats`, `unaccounted`, and `worker_errors` in `results.json` and `summary.md`, fail nonzero on any worker error or unaccounted test, and always release lane flocks via `release_lanes()` in `finally`.

## Verification
- Pre-fix FAIL (`c9e49a0e`, `tools/tests/lab_selftest.py --case worker_accounting_case`): injecting `IsADirectoryError` on `second.log` returned `rc=0`, `ok=True`, only `[('first', True)]`, and left lane 10's lock held after exit.
- Post-fix PASS (`f34023af`, `make unit-lab unit-verdict`): the same fault returns `rc=1`, `ok=False`, identifies `first=ok`, `second=failed`, `third=unrun`, and frees lane 10's lock; all-green control passes `3/3` with lock freed; early `--repeat` stop cleanly records `dropped_repeats=['alt#3', 'alt#4', 'alt#5']` with `unaccounted=[]`.

## History
- 2026-12-29: Opened during the isolated review of c4c41e0d.
- 2026-12-30: Fixed in f34023af on fix/coop-815-integration; verified with `make unit-lab unit-verdict`.
- 2026-12-30: released in 0.8.16.
