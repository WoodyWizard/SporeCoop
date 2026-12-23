---
id: BUG-2005
title: Core, Civ, Tribe, Space: Save & Quit drops async store flush, crashes guest at 0xBF2BF2, and skips save entity stripping after mode exit
status: fixed
kind: crash
stage: All
reported: 2026-12-22
source: Wave 2 save/reload lifecycle audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 5648ff01
tests: make test, tribe_epic_reload, civ_owners_reload, civ_owners_session
signature: 0xBF2BF2
docs:
switch: none (data-loss and Quit-Save crash fix; always on)
related: BUG-1988, BUG-1992
---

## Report
Four Save & Quit / Editor-exit save hazards were identified when the game runs `after_save()` or `before_save()` after `mode_id()` has already begun leaving the active stage:
1. `store::after_save()` deferred writing per-player store files via `run_outside_frame`, which `drop_tasks_in()` cancelled during Save & Quit, silently losing persisted per-player progression/owners/rivals state.
2. In `mods/coop/civ_guest.cpp`, guest Quit-Save could leave invalid/transient pointers or skip cleanup when saving during Civ exit, risking a `0xBF2BF2` crash on reload.
3. `npc.cpp`, `tribe_epic.cpp`, `tribe_animals.cpp`, `spacecoop.cpp`, `squadron.cpp`, `civ.cpp`, and `tribe.cpp` gated save-time entity stripping and store flushing solely on `mode_id() == kStage`, so Save & Quit or Editor-exit saves (where `mode_id()` has already transitioned while tracked co-op entities are still alive in the simulator) leaked co-op entities into `.spo` saves or skipped flushing stage state.

## Root cause
Save hooks assumed `mode_id()` still equals the stage being saved and assumed `run_outside_frame` callbacks survive Quit-Save teardown.

## Fix
- Changed `mods/coop/store.cpp` (`after_save()`) to write synchronously during save completion and added `store::flush_pending()` invoked from `mods/coop/coop.cpp` (`on_unload()`) so Save & Quit never drops persisted store state.
- Hardened `mods/coop/civ_guest.cpp` Quit-Save cleanup and finite coordinate guards to prevent `0xBF2BF2` reload faults.
- Updated Quit-Save / Editor-exit save guards in `mods/coop/npc.cpp`, `mods/coop/tribe.cpp`, `mods/coop/tribe_host.cpp` (`member_claims_save`), `mods/coop/tribe_epic.cpp`, `mods/coop/tribe_animals.cpp`, `mods/coop/civ.cpp`, `mods/coop/civ_host.cpp` (`claims_save`), `mods/coop/civ_rivals.cpp`, `mods/coop/creature_rivals.cpp` (`store_save`), `mods/coop/spacecoop.cpp`, and `mods/coop/squadron.cpp` to flush and strip tracked co-op objects whenever they are still listed/live, even after `mode_id()` has started transitioning.

## Verification
- no-fail-run: Save & Quit race verified statically via `drop_tasks_in()` teardown order and live save-reload tests.
- PASS `make test` and live lab verification `out/lab/20261222-105725` (`tribe_epic_reload`, `save_restart_slot_cache`) and `out/lab/20261222-111122` (`civ_owners_reload`, `civ_owners_session`, `tribe_owners_reload`, `rivals_creature`).

## History
- 2026-12-22: filed and fixed during Wave 2 save/reload audit.
- 2026-12-22: released in 0.8.10.
