---
id: BUG-1618
title: Space Rivals guest stranded at host star after emigration jump refusal and stuck dead ship without cinematic
status: fixed
kind: bug
stage: Space
reported: 2026-11-29
source: GitHub issue #225 (Akasaka-boi) and Space Rivals AI playtest (PLAYTEST-026 guest3)
role: guest
versions: 0.8.2.7
fixed_in: 0.8.2.8
branch: main
commits: d1fcf3fc
tests: coop_v0828_guards, coop_space_rivals_rejoin_jump, make test
signature: Space Rivals guest stays in host star system after emigration; dead ship with hp=0 and cin=0 never respawns
switch: rivals.space_emig_teleport_verify
docs: docs/re/space.md
related: BUG-1555 BUG-1582 BUG-1567
---

## Report
1. GitHub issue #225 (`Akasaka-boi`, `SporeCoop-report-20261129-155829.zip`, Space Rivals `v0.8.2.7`): at Space Rivals start, the guest's homeworld emigrated to a distant star (`00A97007`), yet the guest's ship remained in the host's star system (`80A1601B`), unable to jump back or reach home.
2. Space Rivals AI playtest (`PLAYTEST-026`, `guest3`): after ship destruction, `guest3` remained dead indefinitely (`hp=0/1500`, `kCinematic=0`, `respawns_forced=0`).

## Root cause
1. In `mods/coop/space_rivals.cpp` (`apply_guest_emigration_task`), `teleport_to_new_home_now()` ran **before** `apply_emig_unlocks()` (which unlocks the guest's starter interstellar drive). `spacecoop::travel_to_star()` returned `"the flight was refused"` (`jumps=0`), but `teleport_to_new_home_now()` ignored the return value and unconditionally set `g_emig_sm.teleported = true`, preventing any retry.
2. In `mods/coop/spacecoop.cpp`, `respawn_tick()` only posted the native respawn retry message `0x67B2A95` when `kState == 2 && kCinematic != 0`, missing destroyed ships whose `kCinematic` had already been cleared to `0` or whose `hp <= 0`.

## Fix
- Reordered `apply_guest_emigration_task()` in `mods/coop/space_rivals.cpp` to run `apply_emig_unlocks()` before `teleport_to_new_home_now()`.
- Added `COOP_FIX("rivals.space_emig_teleport_verify", "BUG-1618", ...)` in `mods/coop/space_rivals.cpp`: `teleport_to_new_home_now()` now defers while cinematics play, checks both `err.empty()` and actual `active_star_id()` arrival before marking `teleported = true`, and retries every 0.5 s until the ship leaves the host's star.
- Added `COOP_FIX("space.dead_no_cinematic_respawn", "BUG-1618", ...)` in `mods/coop/spacecoop.cpp`: `respawn_tick()` now also triggers native respawn `0x67B2A95` after 5 s when a ship is stuck at `state == 2` or `hp <= 0` (`!g_down`) with no cinematic playing even if `kCinematic == 0`.

## Verification
- PASS run: `SPORE_LANE=4 python3 tools/tests/coop_v0828_guards.py` and `SPORE_LANE=4 python3 tools/tests/coop_space_rivals_rejoin_jump.py` (guest unlocked starter kit `emig_unlocks=4`, emigrated and arrived at its new home star `4587573 -> 4325393`, `teleported=1`, 0 faults).
- no-fail-run: reproduced pre-fix in GitHub #225 guest log (`SporeCoop-report-20261129-155829.zip`, `jumps=0` while `teleported=1` stranded guest at host star `80A1601B`) and Space Rivals AI playtest `20261128-230004` (`PLAYTEST-026`, `guest3` stuck dead at `hp=0/1500` with `respawns_forced=0`).
- Unit tests and linters: `make test` PASS.
