---
id: BUG-2154
title: A departed Adventure captain can revive the leader through a lingering puppet
status: open
kind: bug
stage: Adventure
reported: 2026-12-29
source: Local gameplay review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1816, BUG-2050
---

## Report
In a three-player adventure, let one captain leave the mission while staying connected to the co-op session. A
leader downed near that captain can recover without spending a shared life even when the remaining teammate is
far away.

## Root cause
The departure handler removes the visitor and clears the active bit (adventure.cpp:6217-6220, 1561-1564). The
refresh at 1201-1244 explicitly excludes departed puppets. The recovery search at 5288-5305 checks downed state,
listing and death, but never requires party membership. It can still use a listed puppet from the previous
update. The callback in coop.cpp:3834-3837 uses puppet_now, which checks object and world lifetime in
puppets.cpp:590-599. Neither of those checks implies mission membership.

## Fix
Open. Filter candidates by the refreshed party mask and departure status before measuring distance. Keep genuine
teammate rescues and re-entry through a new welcome working. Use the same filter for selecting the respawn
destination.

## Verification
An isolated C++ check ran RunVisitors::presence, the active-bit removal, refresh_party_active_members and
tick_captain_respawn with simulated avatars and session. Captain 0 started downed at 1 of 100 HP with four
lives. Captain 1 stood 1 m away, captain 2 stood 30 m away. After 1 left the mission, the mask was 5 (only 0 and
2). Leaving the old puppet listed for just the recovery tick at 0.55 s restored 50 HP and kept four lives.
Removing it before the tick or moving it to 15 m left the leader downed until the automatic recovery at 5.1 s
with three lives. Keeping 1 in the party correctly revived the leader at 0.55 s. The test does not measure how
often the stale puppet spans the recovery tick in a game.

## History
- 2026-12-29: Opened from the local review of c4c41e0d. No live game test yet.
