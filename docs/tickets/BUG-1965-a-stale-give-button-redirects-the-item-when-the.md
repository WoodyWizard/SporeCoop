---
id: BUG-1965
title: A stale Give button redirects the item when the selected partner changes before the redraw
status: fixed
kind: bug
stage: All
reported: 2026-12-19
source: F9 recipient audit following BUG-0075 and BUG-1050
role: both
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 5cf8d2f1, 2a018fa1
tests: give_changed, space_give_pick, ui_cargo
switch: give.recipient
signature:
docs:
related: BUG-0075, BUG-0234, BUG-1050, BUG-1945
---

## Report
A three-player session has a selected partner who leaves between two redraws. The old button names the departing player while its callback already pays the first remaining partner.

## Root cause
When a player leaves, the roster correctly falls back to the first possible recipient. The callbacks recomputed that default without comparing it to the displayed selection. Caption fallback clicks could also run after a new caption had replaced the original.

## Fix
Remember the displayed recipient and stage. Invalidate the id on departure or reuse. Recheck it in Give, Jump and the Civ wallet action. Cancel a locked click if the recipient caption has changed. The holdlobby test setting temporarily delays the redraw so the race is repeatable.

## Verification
- FAIL in out/lab/20261219-140048. With the lobby redraw held, the real button still named the departed player. The two remaining cargo counts changed from 20/20 to 10/30.
- PASS in out/lab/20261219-140227. The stale click kept both holds at 20/20. The next click after the redraw transferred exactly 10 to the displayed partner. No caught faults on any machine. The same guard on jumps and cash transfers was reviewed in code.

## History
- 2026-12-19: opened, corrected in 5cf8d2f1, 2a018fa1 and verified.
- 2026-12-19: released in 0.8.9.
