---
id: BUG-1866
title: Creature: starter-tier guard checks wrong social IDs (0x31..0x34), misreads +0x3C damage as level, and Brain 0 guard wipes evolved guest creatures on reload
status: open
kind: bug
stage: Creature
reported: 2026-12-17
source: Deep binary-truth & UX audit on v0.8.8.5 (9901af49, regression of BUG-1849)
role: guest
versions: 0.8.8.5
fixed_in:
branch:
commits:
tests:
signature:
docs:
related:
---

## Report
Guests' legitimately evolved creatures were wiped back to host species on reload/rejoin, valid Level 1 Strike creatures were rejected, while Level 5 Social and Level 3-4 Bite/Charge/Spit creatures bypassed starter checks.

## Root cause
(1) creations.cpp:5236 checked 0x31..0x34 (Roar/Siren/Flock/Traps) instead of 0x22..0x25 (Dance/Pose/Charm/Sing); (2) creations.cpp:5238 and creature_rivals.cpp:2446 compared cCreatureAbility+0x3C (damage magnitude 0x01B8346A: Strike Lv1=3.0, Bite/Charge Lv3=2.0, Spit Lv4=2.0) against kMaxStarterCombatLevel=2.0f; (3) creations.cpp:4023-4040 ran Brain-0 tier checks before own_progress::guest_synced() and on reload without accounting for spent DNA.

## Fix
Planned for v0.8.8.6.

## Verification
Pending implementation and test runs.

## History
- 2026-12-17: filed from v0.8.8.5 binary-truth and UX deep audit.
