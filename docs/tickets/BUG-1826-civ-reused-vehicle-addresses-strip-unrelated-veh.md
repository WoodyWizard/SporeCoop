---
id: BUG-1826
title: Civ: reused vehicle addresses strip unrelated vehicles from guest saves
status: fixed
kind: bug
stage: Civ
reported: 2026-12-13
source: Regression audit of BUG-0951 and BUG-1416
role: guest
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 9160b99d
tests: tests/core_tests.cpp, civ_save_took
signature:
docs:
related: BUG-0951, BUG-1416, BUG-0493
---

## Report
A guest save can omit a local vehicle if the game creates it at the address of a retired mirror before the next registry sweep. The same problem affects vehicles waiting for removal during a cinematic or in the planner. The native test reproduced the filter error. Actual save loss was not observed in a player report.

## Root cause
The registry recorded the vehicle's serial when binding or deferring it. The save filter compared only the address and noun. The separate civilization vehicle and selectable lists used address membership alone. All three checks could accept a replacement of the same type. BUG-1416 checked identity when putting entries back, after the save had already been written.

## Fix
Use the registry's liveness check for bound and deferred matches. The list compaction and serialization paths now use the same read-only predicate. Only the serialization path counts stripped objects. No switch was added because the regression can run against the original header without exposing a save-loss option.

## Verification
- FAIL on 15503125, `out/ticket-audit/core-before.log`. The expanded `registry_save_filter` in `tests/core_tests.cpp` rejected the results for three reused addresses and the inflated strip count.
- PASS with the fix, `out/ticket-audit/core-after.log`. The same ASan/UBSan test also confirms that explicitly rebinding the replacement makes it eligible for filtering again.
- The Windows x86 build of `civ_guest.cpp` passed with warnings treated as errors.
- PASS in out/lab/20261213-214302. All six listed vehicles survived the guest save with zero stale list entries. The address reuse itself was simulated in the native test.

## History
- 2026-12-13: opened after reviewing mirror removal and save restoration. Reproduced and corrected the native filter.
