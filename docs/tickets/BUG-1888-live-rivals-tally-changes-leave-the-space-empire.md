---
id: BUG-1888
title: Live Rivals tally changes leave the Space empire on the previous archetype
status: fixed
kind: bug
stage: Space
reported: 2026-12-19
source: Regression audit of BUG-1557 and BUG-1817
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: f75ea2e6, 7c5d171a
tests: tests/history_rivals_tests.cpp, rivals_history, rivals_midgame_history
switch: space.own_archetype
signature:
docs:
related: BUG-1470, BUG-1557, BUG-1565, BUG-1817
---

## Report
After the guest's Tribe and Civ outcomes changed, the Space card changed to Ecologist and
then Bard. The empire stayed on Warrior until the guest left and loaded the world again.

## Root cause
The first seeded card consumed the native archetype call. GD-40 prevents duplicate tool
grants, but its early return also blocked later updates to the empire's index. The test
could sample the outgoing world after reconnecting and treated a stale index as expected.

## Fix
Follow a changed, valid Space card only after it is in cPlayer. Update the cEmpire index
only when it matches our previous or next card. Leave unrelated mission indices alone.
Keep the native tool grant limit and the explicit mid-game choice. The test checks the
native calculation after a fresh world opens and checks the number of setter calls.

## Verification
- FAIL in out/lab/20261219-121916 and out/lab/20261219-122305. Index 9 stayed set during
  both changes. Reloading in the second run finally produced 13.
- PASS in out/lab/20261219-122439. The guest followed 9, 16 and 13 with one native call.
  Host 17 stayed intact. Both history tests passed after reload with zero faults. The
  second philosophy remained locked. The native unit suite passed under ASan and UBSan.

## History
- 2026-12-19: opened, corrected in f75ea2e6 and verified.
- 2026-12-19: released in 0.8.9.
