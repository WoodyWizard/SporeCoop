---
id: BUG-1891
title: Cell Rivals PvP meat penalties follow recycled slots instead of players
status: fixed
kind: bug
stage: Cell
reported: 2026-12-19
source: Native replay of BUG-1807 GD-24 with player slot reuse
role: host
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: c3affe61
tests: tests/cell_rivals_tests.cpp
switch: none (the native replay compares old and new player identity tracking)
signature:
docs: docs/re/cell.md
related: BUG-1705, BUG-1807
---

## Report
A replacement guest received one meat chunk on the first kill of the host. The original guest
then rejoined in another slot and received three chunks on a second kill within the same minute.

## Root cause
The 60-second diminishing return window was indexed by killer and victim slot numbers.
Reusing either slot transferred the previous player's penalty. Changing slots bypassed it.

## Fix
Key each ordered pair by the players' stable identities, with a slot fallback for missing keys.
Keep active pairs across disconnects, discard expired pairs on each kill and clear all on world reset.

## Verification
- FAIL on `41a9c0d7` in `out/dec19/cell/before.log`. The observed drops were 3, 1 and 3.
- PASS in `out/dec19/cell/crossing-after.log`. The same kills yielded 3, 3 and 1.
  Unit cases also move the victim, reverse the pair and check expiration after 60 seconds.
- PASS in the native Cell Rivals suite (374 checks under ASan/UBSan, `out/dec19/cell/test-ack.log`).
  The packet replays use the production handlers with simulated game and transport calls.

## History
- 2026-12-19: Reproduced offline, fixed and covered by regression tests.
- 2026-12-19: released in 0.8.9.
