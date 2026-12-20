---
id: BUG-1890
title: Cell Rivals late progress restore overwrites a newer diet and editor spend
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native replay of BUG-1706 and BUG-1771 restore ordering
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 626acc96
tests: tests/cell_rivals_tests.cpp
switch: rivals.cell_rejoin_progress
signature:
docs: docs/re/cell.md
related: BUG-1603, BUG-1706, BUG-1771
---

## Report
A guest reached 260 food, 130 plant points and 5 spent DNA before an earlier restore
arrived for 220 food, 100 plant points and 20 spent DNA. The bar stayed at 260 but the diet
and spent DNA went back to 100 and 20.

## Root cause
The guest rejected the lower food total but still applied the packet's larger spend through
the combined food and diet setter. That copied an older plant count over the current diet.

## Fix
Only repair a missing spend independently when the food totals match. Still grant missing parts
from an older report and keep the full restore path for a guest that is behind. Count a food
restore only when the setter accepts it.

## Verification
- FAIL on `41a9c0d7` in `out/dec19/cell/before.log`. Both diet and editor spend regressed.
- PASS in `out/dec19/cell/crossing-after.log`. The guest retained 130 plant points and 5 spent
  DNA and still gained the missing part. Equal-food spend repair remains covered.
- PASS in the native Cell Rivals suite (374 checks under ASan/UBSan, `out/dec19/cell/test-ack.log`).
  The packet replays use the production handlers with simulated game and transport calls.

## History
- 2026-12-19: Reproduced offline, fixed and covered by regression tests.
- 2026-12-19: released in 0.8.9.
