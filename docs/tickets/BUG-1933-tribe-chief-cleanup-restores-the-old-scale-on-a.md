---
id: BUG-1933
title: Tribe chief cleanup restores the old scale on a replacement citizen at the same address
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Regression audit of BUG-0081 and BUG-0951
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 84b42e85
tests: tribe_chief_removed
switch: none (native hook comparison against ef54c285, forced reuse with coop.tribe stale_chief)
signature:
docs:
related: BUG-0081, BUG-0951, BUG-1934
---

## Report
After a chief disappeared, another tribe's citizen at the same address received the former chief's size. The lifetime counter still reported zero invalid calls.

## Root cause
The scale table held a float indexed by pointer. A replacement citizen could be in a valid tribe, so membership alone passed. A newly elected chief at the recycled address could also keep an unrelated base size.

## Fix
Keep the original citizen serial with the local base. Verify current membership, noun and serial before keeping or restoring a scale. Guard the chief aura and size diagnostics against stale identities. The debug command injects a different serial into the recorded entry without modifying the game object.

## Verification
- FAIL in `out/lab/20261219-131134/tribe_chief_removed.log`. The forced replacement changed citizen 4 from 2.54 to 2.00. The standalone native probe at ef54c285 also failed three of six checks in `out/dec19b/tribe/chief-before.log`.
- PASS in `out/dec19b/tribe/chief-after.log`. The same restoration function passed six simulated membership and serial cases under ASan and UBSan, including a newly selected chief at a recycled address. Both translation units passed the MinGW syntax check.

- PASS in out/lab/20261219-131616. Both guest chiefs measured 1.30 against their local bases. The replacement stayed at 2.54, with zero invalid calls and zero game faults.

## History
- 2026-12-19 Reproduced and fixed.
- 2026-12-19: released in 0.8.9.
