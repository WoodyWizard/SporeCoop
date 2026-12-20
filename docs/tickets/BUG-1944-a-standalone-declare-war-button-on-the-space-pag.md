---
id: BUG-1944
title: A standalone Declare war button on the Space page omits the target player
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Space controls audit following BUG-1050 and BUG-1786
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 09efd363
tests: space_trade_war
switch: space.war_target
signature:
docs:
related: BUG-1050, BUG-1952
---

## Report
A neutral player's Declare war button had no name beside it. Across a page break
the player could see the action without any indication of who would be attacked.

## Root cause
The Space page put the name on the preceding alliance row only. Every neutral
target then received an identical standalone row with an empty text field.

## Fix
Print the target name on the same row as Declare war, using the roster entry
whose ID is bound to the action.

## Verification
- FAIL in out/lab/20261219-134327. The only declaration was `2:  | Declare war`.
- PASS in out/lab/20261219-134721. The declaration row identified its intended
  recipient in the two-player fixture.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
