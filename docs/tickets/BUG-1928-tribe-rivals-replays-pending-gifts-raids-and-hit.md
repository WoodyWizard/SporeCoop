---
id: BUG-1928
title: Tribe Rivals replays pending gifts, raids and hit records against a reused slot
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Regression audit of BUG-1681 and BUG-1811
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c781e9d8
tests: tests/tribe_rivals_tests.cpp
switch: none (native lifecycle probe compared with the source at 47644c2e)
signature:
docs:
related: BUG-1681, BUG-1717, BUG-1811, BUG-1927
---

## Report
An incoming gift, food raid or NPC influence action queued during a host editor visit could target a different player after slot reuse. The new occupant could also inherit the food allowance or a pending hit.

## Root cause
Disconnect cleanup discarded only operations sent by the departing player. Clearing the kill timestamps left unresolved hit records in memory. The fallback stable-key replacement path did not clear the same queues.

## Fix
Use the same cleanup on disconnect and key replacement. Drop operations from the slot and those explicitly targeting it, remove pending hits on either side and clear its food budget and combat timers.

## Verification
- FAIL at 47644c2e in `out/dec19b/tribe/probe-before.log`. Removing slot 2 retained an incoming gift, a raid and a pending hit. Slot 2 also inherited an exhausted food allowance.
- PASS in `out/dec19b/tribe/probe-after.log` under ASan and UBSan. The other pair keeps its order, and slot 2 can gather food again. The native suite additionally covers Turn Against in `out/dec19b/tribe/tribe_rivals-after.log`.

## History
- 2026-12-19 Reproduced on a native harness with simulated game objects and fixed.
- 2026-12-19: released in 0.8.9.
