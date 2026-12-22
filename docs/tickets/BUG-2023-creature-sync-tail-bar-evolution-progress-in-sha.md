---
id: BUG-2023
title: Creature: sync tail.bar evolution progress in Shared DNA pool, repair cascading nest migration and stale mpMate, and smoothly interpolate post-editor time of day
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 6c6ea6b2, 0be70679
tests: nest_follow, pack_editor_cap
switch: wsync.creature_nest
signature:
docs:
related:
---

## Report
In Creature Stage Together mode, Guests could get permanently stranded on an older home nest after Host migrated (with their mate stuck back at the old nest), missed `kKindMigrate` packets while in the Editor or before the target nest streamed in, and saw an abrupt 1-frame day/night sky snap after Host exited the Creature Editor. (Shared DNA pool `tail.bar` sync is handled in `session_glue.cpp`.)

## Root cause
1. `wsync.cpp` (`s_nest`) aborted whenever Host was settled (`hst == 0`) at a different home nest whose coordinates did not match Guest's local `target_nest` (for example after a brain-level mismatch).
2. `nest.cpp` dropped `kKindMigrate` whenever `!game::in_creature_stage()` or the target `cNest` object was not streamed in yet, and neither `nest.cpp` nor `wsync.cpp` cleared stale `cDramaManager::mpMate` pointers after changing `avatar_herd`.
3. `wsync.cpp` (`s_tod`) snapped `game::set_time_of_day()` directly to Host's sky quaternion in a single frame regardless of jump magnitude.

## Fix
- In `mods/coop/wsync.cpp` (`s_nest`), when Host is settled (`hst == 0`) at a different home nest and local `target_nest` disagrees, look up Host's `cNest` (`0x52AA6122`) within 30 m and join it directly via `CreatureGame_JoinNestHerd`.
- In `mods/coop/nest.cpp`, accept `kKindMigrate` outside Creature Stage, stash pending migration coordinates when not yet in Creature Stage or when `cNest` is not streamed yet, and retry in `nest::tick()` (60 s TTL, 0.5 s cadence).
- Added `clear_stale_mate_near()` in both `mods/coop/wsync.cpp` and `mods/coop/nest.cpp`: after changing `avatar_herd`, if `drama::mate()` is > 40 m from the new nest, clear bit `0x10` on `+kFlagsOff` so `cDramaManager::Update` releases the ref-counted `mpMate` cleanly on the next frame and picks a mate at the new nest.
- Replaced the post-Editor sky snap in `mods/coop/wsync.cpp` (`s_tod` + `tod_slew_tick`) with a 2.5 s shortest-arc quaternion slerp (keeping immediate snap on initial load and tiny drift).

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (01:37:56-01:58:53) reproduction + live lab verification
- Host `make test HOSTCXX=clang++` (10/10 parts): PASS
- Live SPORE-lab PASS: `20261222-130347` (`nest_follow` cleared stale drama mate 378.3 m away & synced home nest + heal; `pack_editor_cap`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 6c6ea6b2, 0be70679; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
