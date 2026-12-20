---
id: BUG-1926
title: Tribe teardown can destroy a replacement animal or silence a reused herd
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Regression audit of BUG-0951, BUG-0121 and BUG-1858
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: b9a7fa72
tests: unit (native epic lifecycle probe), tests/tribe_tests.cpp
switch: none (native lifecycle probe compared with the source at 47644c2e)
signature:
docs:
related: BUG-0121, BUG-0171, BUG-0951, BUG-1858
---

## Report
Between epic ticks the game can reuse the address of the co-op epic or its herd. A save or session end could then remove an unrelated animal or suppress an unrelated herd.

## Root cause
The regular tick checked the animal serial. The separate cleanup predicate accepted any listed object at the animal address. The herd check only matched the address and noun. Damage and relationship hooks could also act before the next tick.

## Fix
Check the tracked animal and herd against the live object list, expected noun and original serial. Remember the herd serial on spawn and Outfitter restoration. Discard it with the tracked herd.

## Verification
- FAIL at 47644c2e in `out/dec19b/tribe/probe-before.log`. With a simulated object list, the production epic predicate accepted a new animal serial and a different noun. The herd cleanup called the quiet function for a replacement herd. No live crash was induced.
- PASS in `out/dec19b/tribe/probe-after.log` under ASan and UBSan. The original animal and herd still match. Replacement objects are left alone. The general Tribe suite also passed in `out/dec19b/tribe/tribe-after.log`.

## History
- 2026-12-19 Reproduced on a native harness with simulated game objects and fixed.
- 2026-12-19: released in 0.8.9.
