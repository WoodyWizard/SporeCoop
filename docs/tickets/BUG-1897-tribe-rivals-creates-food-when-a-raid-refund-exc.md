---
id: BUG-1897
title: Tribe Rivals creates food when a raid refund exceeds the bundle and stock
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
A village with zero food after a raid received 10 back when the carried bundle held 2 and the raider had 1. The combined food total rose by 7.

## Root cause
The compensation helper deducted as much as possible from both sources but returned the entire shortfall to the victim. The host also rounded fractional bundle contents up to whole units.

## Fix
Limit the refund to the sum of both deductions. Recheck the bundle before debiting it and count only whole units. A village below the floor can recover only the amount available.

## Verification
- FAIL in `out/dec19/tribe/tribe_rivals-before.log` for the shortfall, empty-source and conservation checks.
- PASS in `out/dec19/tribe/tribe_rivals-after.log` with ASan and UBSan. The portable test covers 2,197 combinations of victim stock, bundle contents and raider stock.

## History
- 2026-12-19 Opened, reproduced and fixed.
- 2026-12-19: released in 0.8.9.
