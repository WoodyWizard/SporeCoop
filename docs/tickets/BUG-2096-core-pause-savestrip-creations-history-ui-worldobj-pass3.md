---
id: BUG-2096
title: core, creations, pause, ui: fix 18 Core, PauseGuard, SaveStrip, Creations, History, Designs, Parts, WorldObj, and UI bugs (Pass 3)
status: fixed
kind: crash
stage: All
reported: 2026-12-26
source: Pass 3 full-codebase audit (CORE-01..CORE-15 incl. NET-05, CC-02 POSSE_ATTR::Read, PRB-04 modes.cpp, SGA-21 party_difficulty) + live-lab BUG-1848/BUG-0076 rejoin restore fix
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: 5fafd1b9 c3f2b3e5 8bceb885 589d6299
tests: make test, make test-win, creations_rejoin, editor_depth, ui, creature, tribe_coop, civ_coop, space_coop, save_hygiene
signature: 0x00D0FE52
docs:
related: BUG-0076, BUG-1848, BUG-2086, BUG-2087
---

## Report
Pass 3 auditing of `worldobj.cpp`, `pause_guard.cpp`, `game.cpp`, `editor_depth.cpp`, `coop_ui.cpp`, `creations*.cpp`, `species_line.cpp`, `own_captain.cpp`, `history.cpp`, `designs.cpp`, `parts.cpp`, `savestrip.cpp`, `modes.cpp`, and `party_difficulty.cpp` plus live-lab verification uncovered 18 verified bugs (including 1 P0 heap-corruption crash and 6 v0.8.12 regressions):
- `CORE-01` (P0): `worldobj.cpp::tool_place_now` and `tool_buy_now` moved existing Tribe tool shacks via raw `game::set_object_position` without syncing `cTribe::mToolLayout` (`+0x3B4/+0x404`), causing `cCommunityEditor::StartObjectPlacement` (`0x00D0FE52`) to hit `mSlots[-1]` heap underflow on the next Village Planner click.
- P1 fixes (`CORE-02..11`, plus `CC-02` read backstop & `creations_rejoin` fix): hooked EP1 `cGameTimeManager::SetSpeedMultiplier` (`0x00B323D0`) to prevent inlined `kReasonUserToggle` pause leaks; guarded `game::set_brain_level()` against synchronous UTFWin/scale mutations inside `Present()` with prologue check on `0x00D2B6E0` and `cCreatureBase::UpdateScale` (`0x00C0BD40`) outside frame (`CORE-03`/`NET-05`); fixed `editor_depth` `h_OnMouseUp` drag release (`CommitEditHistory`), `SM_SWAPBUTTON`, and deferred `tick()` commits (`CORE-04`); fixed `coop_ui::native_modal_holds_focus` to query keyboard focus context `0` and require `UTFWin::ITextEdit` (`CORE-05`); fixed shadowed `own_captain` `.prop` disk-first resolution and `0x7B`/`0x7C` bundle packing (`CORE-06`); stopped mapping remote private IDs in `g_ephemeral_orig` and delegated `0x7B`/`0x7C` save keys to species-line/design filters (`CORE-07`); posted `kMsgInventoryChanged` (`0x057F3749`) after rebuilding Space passives (`CORE-08`); deferred `SpaceGame_SetArchetype` (`0x01005C20`), `AbilityBar_Rebuild`, and DBPF/line/outfit writes out of `Present()` (`CORE-09`, `CORE-10`); gated `parts::guest_tick()` in Own Progress and cleared stale Cell->Creature carryover on world switches (`CORE-11`); added prologue-verified read-side null-compaction hook on `POSSE_ATTR::Read` (`0x00ACDE50`, `CC-02`); prevented `creations::restore_world_creature()` from overriding an explicit in-run `none` ("world's own") pick or active starter-tier reset (`589d6299`).
- P2 fixes (`CORE-12..15`, `PRB-04`, `SGA-21`): post-vote `g_keep_herds` computation in `savestrip.cpp`, read-only `-1` precondition checks in `worldobj` fruit/bundle spawns, `g_guest_space_cap_*` reset in `captain_end()`, `kWorldChange` live-object ephemeral key restoration in `designs.cpp`, `CALL_GUARD_DEPTH(modes.cell_scope)` paired with `game.cpp` guard reset, and `party::tuning_enabled()`.

## Root cause
Direct position/DBPF/UTFWin mutations bypassed retail invariants (`mToolLayout`, `SetSpeedMultiplier`, keyboard focus context `0`, `kMsgInventoryChanged`, outside-frame deferral), and `restore_world_creature()` did not distinguish an explicit in-run `none` choice from a stale boot-loaded `choices.ini`.

## Fix
1. Wired `wobj::set_tool_layout_sync_fn(tribe::sync_tool_layout_for)` (`5fafd1b9`, `8bceb885`) so relocated shacks keep `cTribe::mToolLayout` coherent.
2. Implemented all `CORE-02..15`, `CC-02` `POSSE_ATTR::Read`, `PRB-04` (`modes.cpp`), and `SGA-21` (`party_difficulty`) fixes (`5fafd1b9`, `c3f2b3e5`) plus pure `creations::should_restore_world_creature()` (`589d6299`), with unit tests across `tests/core_tests.cpp`, `tests/species_tests.cpp`, and `tests/editor_depth_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live lab suites (`creations_rejoin`, `editor_depth`, `ui`, `creature`, `tribe_coop`, `civ_coop`, `space_coop`, `save_hygiene`; 0 faults, 0 hook errors).
no-fail-run: verified via retail EP1 disassembly checks, C++ unit/sanitizer tests, and live multi-instance Spore lab runs (including direct reproduction and fix verification of `creations_rejoin` in `out/lab/20261226-030051`).

## History
- 2026-12-26: identified in Pass 3 audit and live-lab verification; fixed in `5fafd1b9`, `c3f2b3e5`, `8bceb885`, and `589d6299`.
- 2026-12-26: released in 0.8.13.
