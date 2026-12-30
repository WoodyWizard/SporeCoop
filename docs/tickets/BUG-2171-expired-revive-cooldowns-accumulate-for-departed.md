---
id: BUG-2171
title: Expired revive cooldowns accumulate for departed guests until the world or host session changes
status: open
kind: bug
stage: Creature
reported: 2026-12-29
source: Local systems review, December 29
role: host
versions: 0.8.15 (c4c41e0d)
fixed_in:
branch:
commits:
tests:
signature:
docs:
related: BUG-1808, BUG-1923, BUG-1924
---

## Report
In a long Creature host session, different guests leaving while downed leave one cooldown entry each even after
those cooldowns expire. This is low-priority memory retention under churn. No performance regression was
measured in a typical party.

## Root cause
mods/coop/revive.cpp:76,405-423 records a deadline by stable player key. The host checks per-player deadlines
and erases specific keys on other events such as death at 904 or a cooldown verdict at 1286-1291. Passing the
deadline merely makes the test false in revive_logic.h:78-85. Nothing visits expired keys of departed players
for cleanup before the full reset at revive.cpp:371-395.

## Fix
Open. Prune expired entries on an infrequent host operation such as inserting a new deadline. Keep unexpired
return penalties. Test the last instant of a live penalty, reuse of the same key, normal departures and world
reset.

## Verification
A native probe used the actual on_player_leave and Watch state with simulated time, one reused slot, a host and
stubbed price and logging callbacks. Distinct downed guests left 91 seconds apart, all deadlines had passed at
inspection. Eight departures retained eight keys and 32 retained 32. Returning under the same identity retained
one key, 32 ordinary departures retained none. This checks container counts, not process memory, frame time or a
running game.

## History
- 2026-12-29: Opened during the systems review of main at c4c41e0d.
