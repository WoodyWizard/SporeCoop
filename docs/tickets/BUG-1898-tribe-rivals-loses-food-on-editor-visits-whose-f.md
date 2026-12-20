---
id: BUG-1898
title: Tribe Rivals loses food on editor visits whose first delta lands in the grace period
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Regression audit of BUG-1717
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2e5fe971
tests: tests/tribe_rivals_tests.cpp
switch: none (native regression compared with the pre-fix implementation)
signature:
docs:
related: BUG-1717
---

## Report
After a player used a full 150-food editor allowance, a later short visit could lose all the food first reported during its five-second grace period.

## Root cause
The host started an allowance only when receiving a packet inside the editor. The grace path reused the ended visit counters. Starting a visit also left the previous grace counter in place.

## Fix
Start a visit lazily on the first eligible positive delta. Reset both sets of counters together and keep the same limits for subsequent updates in that visit.

## Verification
- FAIL in `out/dec19/tribe/tribe_rivals-before.log` when the first two late deltas returned 0 instead of 40 and 10.
- PASS in `out/dec19/tribe/tribe_rivals-after.log` with ASan and UBSan, including repeated entry calls and both limits.

## History
- 2026-12-19 Opened, reproduced and fixed.
- 2026-12-19: released in 0.8.9.
