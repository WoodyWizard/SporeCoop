---
id: BUG-1945
title: Space Jump to is offered for a nearby player when another player is far away
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Space controls audit following BUG-0072 and BUG-1654
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5362d3d1, 5243367e
tests: space_give_pick
switch: space.jump_selected
signature:
docs:
related: BUG-0072, BUG-1050, BUG-1562, BUG-1654
---

## Report
In a three-player game the selected partner stayed nearby while another player
flew away. F9 offered a jump to the nearby player, which cannot succeed.

## Root cause
can_jump checked whether any partner was away. The lobby overwrote that name
with the current recipient and the click targeted the selected player regardless
of whose location had enabled the action.

## Fix
Check the selected ID against the jump destination and alliance rules before
showing Jump. Suppress it when the ship is disabled. Keep the picker available
even when neither Give nor Jump applies to the selected player.

## Verification
- FAIL in out/lab/20261219-134413. Jump was visible for the player in the same system.
- PASS in out/lab/20261219-134721. Jump was hidden until the picker switched to
  the remote partner. Clicking the enabled button reached that partner's system.
  All three games reported zero faults.

## History
- 2026-12-19: reproduced, fixed and verified on fix/stability-dec19.
- 2026-12-19: released in 0.8.9.
