---
id: BUG-1940
title: Switching the native Tribe leader leaves the old size on both guest citizens
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-19
source: Follow-up to BUG-0067 and BUG-0652 after the separate save regression BUG-1935
role: guest
versions: 0.8.8.7
fixed_in: 0.8.9
branch: fix/stability-dec19
commits: 2eec3e97
tests: tribe_leader_scale, tribe_epic, tribe_leader_sync
switch: tribe.leader_scale
signature:
docs:
related: BUG-0067, BUG-0652, BUG-1856, BUG-1935
---

## Report
After a guest promoted a different adult, leader replication returned the staff to the correct citizen. The old leader still had the large size. The new leader lost its co-op bonus and could return to an ordinary size on leave.

## Root cause
SetChieftain sets the incoming leader to its native leader scale. It leaves the previous adult at the old size. The co-op marker kept a base chosen before the transition. The save correction in BUG-1935 did not cover this separate in-memory change.

## Fix
Track both citizens and their tribe by serial across SetChieftain. Once the game confirms the new leader, resample the former leader as an adult and refresh any active co-op bonuses and their stored bases. Check live membership, age and leader state before changing scale.

## Verification
- FAIL in out/lab/20261219-131616. The Tribe epic test logged a handoff from 14 to 12. On leaving, 14 kept 2.19 and 12 shrank to 1.58. The focused case in out/lab/20261219-131955 left both citizens at 2.19 with no bonus on the active leader.
- PASS in out/lab/20261219-132117. During play the active leader measured 2.84 and the former leader 1.59. After leaving only the native leader had leader size, 2.19. Neither game reported faults.

## History
- 2026-12-19: opened, corrected in 2eec3e97 and verified.
- 2026-12-19: released in 0.8.9.
