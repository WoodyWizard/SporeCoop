---
id: BUG-1910
title: Cell Rivals overwrites a returning diet or DNA refund when food and parts match
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Equal-total regression audit of BUG-1603, BUG-1706, BUG-1890 and BUG-1903
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2c78567f
tests: tests/cell_rivals_tests.cpp, rivals_cell
switch: rivals.cell_rejoin_progress
signature:
docs:
related: BUG-1603, BUG-1706, BUG-1771, BUG-1890, BUG-1903, BUG-1907
---

## Report
A returning player and the host both had 250 food and the same unlocked parts. The first
report replaced 100 plant points with 35, a DNA refund of 40 with a cost of 15, or both.

## Root cause
The host decided that a restore was necessary only when food or unlocks were missing.
An equal total does not identify a diet. The next normal report then overwrote the saved
editor balance and the saved plant count.

## Fix
On a returning player's first report, compare the known plant count and signed spend even
when food and parts match. For a peer with the new Cell receipt, include the reported pair
as an optional suffix on this restore. The guest compares all three current values before
applying it. A delayed reply cannot overwrite a newer meal or edit. Ordinary reports after
the first one keep their usual meaning. The full behavior requires both peers to be updated.

## Verification
- FAIL in out/dec19/cell/equal-before.log on dd0858e3. Four host checks failed across
  three equal-total cases using the real message handlers with simulated engine state.
- PASS in out/dec19/cell/equal-after.log. All 59 checks passed, including three equal-total
  round trips and replays after the guest edited its diet and DNA. The permanent native
  suite passed 381 checks under ASan and UBSan in out/dec19/cell/final-unit.log.
- PASS in out/lab/20261219-123811 for the two-instance rivals_cell regression. The native
  replay above covers the specific equal-total case.

## History
- 2026-12-19: opened, corrected in 2c78567f and verified.
- 2026-12-19: released in 0.8.9.
