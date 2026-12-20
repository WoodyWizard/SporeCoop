---
id: BUG-1917
title: Cell Rivals late meal correction can deduct food in the next world
status: fixed
kind: desync
stage: Cell
reported: 2026-12-19
source: Native world reload during BUG-1912 correction delivery
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 3663ff69
tests: tests/cell_rivals_tests.cpp
switch: cell.rivals_food_ack
signature:
docs: docs/re/cell.md
related: BUG-1907, BUG-1912, BUG-1916
---

## Report
A correction for a rejected plant arrived after loading another save in the same slot.
The new save lost six food and six plant points. The host then saved that lower total.

## Root cause
Resetting the queue on world change discarded corrections already received. A packet still
in flight carried only the meal and receipt number and entered the new world's queue.

## Fix
Echo the guest world reported to the host in the optional Cell rollback suffix. Reject
a correction addressed to a previous local world before queuing it. Both editor modes
keep the world open, so an edit continues to preserve a legitimate pending correction.
A missing world serial keeps the legacy behavior. Both peers must support the suffix.

## Verification
- FAIL on `47644c2e` in `out/dec19b/cell/before.log`. The new world went from 260 food and 88
  plant points to 254 and 82.
- PASS in `out/dec19b/cell/reload.log`. The new world kept 260 and 88 and its next
  progress report cleared the old wait. Slot reuse and legacy packets have separate tests.
  The 121 native checks exercise production handlers with simulated engine calls and transport.
- PASS in `out/dec19b/cell/test-after.log` with 402 ASan/UBSan checks. Mixed builds passed
  20 cases each against `41a9c0d7` and `47644c2e` in `out/dec19b/cell/interop.log` and
  `out/dec19b/cell/interop_476.log`.

## History
- 2026-12-19: Reproduced offline, fixed and verified.
- 2026-12-19: released in 0.8.9.
