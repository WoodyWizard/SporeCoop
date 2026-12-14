---
id: BUG-1830
title: Cell Rivals: PvP scale checks disagree near the growth threshold and at full food
status: fixed
kind: desync
stage: Cell
reported: 2026-12-13
source: Ticket regression audit
role: both
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 626aac31
tests: tests/cell_rivals_tests.cpp, rivals_cell, cell_rivals_wscale_fault
switch: none (the portable threshold and food-level checks run against the original and corrected code)
signature:
docs: docs/re/cell.md#cell-kin-test-units
related: BUG-1552, BUG-1568, BUG-1686, BUG-1807
---

## Report
When one cell grew to 2.21 times the other's scale, reversing the players changed the decision
for both PvP hits and puppet collisions. In a separate test a guest at 999 food and a finisher at
1000 were treated as a full tier apart when the exact peer scale was unavailable.

## Root cause
The PvP and collision checks used the local pool's directional thresholds. A ratio of 2.21 exceeds
2.2, but its reciprocal is about 0.4525, above the lower cutoff of 0.45. The food fallback used
`food / 100` as a zero-based tier, counting a further step at 1000. Existing game measurements in
`docs/re/cell.md#cell-kin-test-units` show that 900 and 1000 food both use world scale 15000.
In a three- or four-player session the fallback estimates another guest's scale before a live
measurement arrives.

## Fix
Compare the larger scale to the smaller one for both PvP hits and puppet collisions. The exact
2.2 boundary remains playable. Leave the local pool's entry and return thresholds unchanged.
Use `cell_logic::level_of_food` for the fallback so the final growth tier stops at level 10.

## Verification
- FAIL on `15503125` with the regression cases in `test_bug1807_rivals_gameplay` (6 failures in
  `out/ticket-audit/cell-before/cell_rivals_tests.log`).
- PASS with the fix in `out/ticket-audit/cell-after/cell_rivals_tests.log` (304 checks, ASan/UBSan).
  Cases include both argument orders at 2.2, the next representable float above it, 2.21 and 2.3,
  plus the food boundaries at 899, 900, 999 and 1000.
- PASS in out/lab/20261213-214302 and out/lab/20261213-215510 for ordinary and extreme scale gameplay. Exact near-threshold comparisons run in the native test.

## History
- 2026-12-13: reproduced during the ticket audit and verified the fix with native unit tests.
