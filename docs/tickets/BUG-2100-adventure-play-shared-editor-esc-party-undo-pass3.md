---
id: BUG-2100
title: adventure: fix 9 Galactic Adventures Play and Shared Editor bugs including Esc goal softlock, 4x-9x GA damage scaling, and RemoveClass Undo wipe (Pass 3)
status: fixed
kind: crash
stage: Adventure
reported: 2026-12-26
source: Pass 3 full-codebase audit (SGA-05, SGA-21..SGA-25, SGA-34..SGA-36, PRB-08 adventure)
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: ca0f2b07 eff55aae 8bceb885
tests: make test, make test-win, adventure_duo, adventure_save, adv_editor
signature: 0x00F1ACF6
docs:
related: BUG-2093
---

## Report
Pass 3 auditing of `mods/coop/adventure*.{cpp,h}` and `mods/coop/adv_editor*.{cpp,h}` uncovered 9 verified bugs (including 1 P0 permanent mission softlock and 3 v0.8.12 regressions):
- `SGA-05` (P0) + `SGA-22` + `PRB-08` (P1): Under `core.no_mp_pause on`, opening Esc (`[pm+0x90] == 4`) continued executing `K_HIT`, `tick_poison_dots`, `KillBuilding`, `PROP_EXPLODE`, `PROP_COLLECT_DESTROY`, `VehicleKill`, and `AbilityFx` (and several paths mutated engine state synchronously inside `Present()`), while EP1 `ScenarioCreditGoal` (`0x00F1ACF6`), `OnObjectKilled` (`0x00F1C7C9`), `OnBefriend` (`0x00F1D316`), `OnAlly` (`0x00F1D3E6`), and `OnLoseAlly` (`0x00F1B474`) require `[pm+0x90] == 3` -> targets died/befriended with zero credit (permanent mission softlock); `drain_adv_jobs_task` also broke FIFO ordering.
- `SGA-21` (P1, v0.8.12 cross-commit regression): `npc::damage_filter` (`ga_npc_hits_player`) and `adventure::damage_filter` (`scale_npc_hit_player_compensation`) double-multiplied GA NPC->avatar damage (`1.56x-9.0x`) and broke the `1.25x` Epic cap whenever `core.party_tuning` was off on Guests or participant counts lagged.
- `SGA-23` (P1, v0.8.12 regression): Native `Ctrl+Z`/`Ctrl+Y` after `h_RemoveClass` ran `reconcile_snapshot_native_now` Pass C, deleting every restored marker and broadcasting the marker-less `BLOB_RESOURCE`.
- `SGA-24` (P1): Cancelled Follower in-flight creates sent a normal `OP_DELETE_MARKER` after Leader pushed `OP_CREATE_MARKER`, leaving phantom undo entries that resurrected invalid-drop markers on `Ctrl+Z`.
- `SGA-25` (P1): Retail EP1 `ScenarioSpawner_Spawn` (`0x00F21EE1`) stamps the spawner's single `cScenarioMarker*` onto every spawned instance, colliding `marker_sig` hashes in `g_goal_visited` and dropping 2nd+ Follower Move-To (`Kind 1`) and Give/Deliver (`Kind 9`) proposals.
- `SGA-34..36` (P2): Leader `OP_SET_CAPTAIN` desynced `mbLockCaptain (+0x14C)` and denied Followers did not re-post `0x07A12A49`; `apply_terraform_props_blob` restored `orig_parent` on parentless themes; `player_rules::h_AbilityUse` allowed downed GA captains to use Jetpack/Sprint/abilities.

## Root cause
`g_adv_jobs` was not held FIFO-intact during Esc (`state == 4`), poison DoT / `K_HIT` / `K_ACTOR_ANIMS` / `K_VEHICLES` ran inside `Present()`, GA damage compensation double-scaled with `npc::damage_filter`, Undo/Redo ran destructive reconciliation instead of marker rebinding, and spawner instances shared a single `cScenarioMarker*`.

## Fix
1. Froze `PoisonDotTracker` on `state == 4`, routed `K_HIT`, poison DoT, mirrored actor deaths, `K_ACTOR_ANIMS`, and `K_VEHICLES` through FIFO-held `g_adv_jobs` (with `TimeSync` coalescing and `death_queued` reset), and preserved `core.no_mp_pause` (`ca0f2b07`, `eff55aae`).
2. Unified GA party-difficulty scaling via `adventure::current_ga_party_percent()` wired into `npc.cpp` (`8bceb885`) and exported `adventure::local_downed()` into `player_rules.cpp` (`8bceb885`).
3. Fixed `h_Undo`/`h_Redo` marker rebinding (`SGA-23`), backward-compatible `OpExtra::cancel_create` (`SGA-24`), spawner instance identity for Kind 1 / Kind 9 goals (`SGA-25`), `mbLockCaptain` / `0x07A12A49` UI refresh (`SGA-34`), and `PropertyList::HasProperty(0x00B2CCCB)` theme parent check (`SGA-35`), with unit tests in `tests/adventure_tests.cpp` and `tests/adv_editor_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and all 3 GA live lab tests (`adventure_duo`, `adventure_save`, `adv_editor`; 0 faults, 0 hook errors).
no-fail-run: verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, C++ unit/sanitizer suites, and live multi-instance Spore lab runs.

## History
- 2026-12-26: identified in Pass 3 audit and fixed in `ca0f2b07`, `eff55aae`, and `8bceb885`.
- 2026-12-26: released in 0.8.13.
