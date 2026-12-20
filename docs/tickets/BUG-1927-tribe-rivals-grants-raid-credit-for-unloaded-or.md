---
id: BUG-1927
title: Tribe Rivals grants raid credit for unloaded or recycled villagers
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Regression audit of BUG-1811
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c781e9d8
tests: tests/tribe_rivals_tests.cpp
switch: none (native lifecycle probe compared with the source at 47644c2e)
signature:
docs:
related: BUG-1811, BUG-1928
---

## Report
A War raid could bypass the two-attacker requirement after a previously hit villager disappeared, even without an observed kill.

## Root cause
The check counted a failed live-reference lookup as a death. It ran only when testing a raid, so the credited time could be much later than the actual death.

## Fix
Drop expired and mismatched references without reading the current occupant. Check the original citizen for death during settled host ticks and on raid requests. Record the first observed death and consume the hit once.

## Verification
- FAIL at 47644c2e in `out/dec19b/tribe/probe-before.log`. Removing a hit villager from the simulated list or replacing it with a new serial granted a recent kill in both cases.
- PASS in `out/dec19b/tribe/probe-after.log` under ASan and UBSan. Both stale cases are ignored and a listed dead villager still grants credit. The portable suite also checks expired hits and verifies that stale references trigger no health reads in `out/dec19b/tribe/tribe_rivals-after.log`.

## History
- 2026-12-19 Reproduced on a native harness with simulated game objects and fixed.
- 2026-12-19: released in 0.8.9.
