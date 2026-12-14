---
id: BUG-1832
title: Cell plant mirrors keep their old bite level when another player eats first
status: fixed
kind: desync
stage: Cell
reported: 2026-12-13
source: Regression audit of BUG-1514 and BUG-1705
role: guest
versions: 0.8.8.3
fixed_in: unreleased
branch: fix/ticket-regressions
commits: 2f650a9f
tests: cell_plant_shrink, tests/cell_tests.cpp
switch: cell.plant_shrink
signature:
docs:
related: BUG-1514, BUG-1705
---

## Report
A host took one bite out of a level-two plant. The guest saw a smaller plant but still read
level two. The guest's next bite failed to bring the shared plant to level zero.

## Root cause
The host already sent the level. The guest initialized it on creation but only updated size
on subsequent snapshots. EatFood uses the current level to calculate the next shrink. The older
guest-first test covered only the opposite direction.

## Fix
Apply lower host levels to existing live plant mirrors. Accept skipped levels and ignore stale
increases so a packet in flight cannot undo a local bite. Ignore dead cells, other resource types
and levels outside the game's table.

## Verification
- FAIL in out/lab/20261213-214048. The guest-first check passed, but after the host's bite the
  guest stayed at two. The next bite did not bring both games to zero.
- PASS in out/lab/20261213-214302. The test used a separate plant for the host-first sequence.
  Both games went from two to one to zero, with zero reported faults. Unit cases check skipped
  levels, invalid bounds and older snapshots.

## History
- 2026-12-13: opened, reproduced, fixed in 2f650a9f and checked during the ticket audit.
