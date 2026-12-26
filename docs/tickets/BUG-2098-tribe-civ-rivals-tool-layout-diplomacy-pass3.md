---
id: BUG-2098
title: tribe, civ: fix 18 Tribal and Civilization Stage & Rivals bugs including mToolLayout heap underflow, geyser VFX, turret-move tax, and trade/diplomacy leaks (Pass 3)
status: fixed
kind: crash
stage: Civ
reported: 2026-12-26
source: Pass 3 full-codebase audit (TC-01..TC-14, PRB-03, PRB-08 civ_shots, NET-13 civ_arrival, NET-16 civ_rivals/civ_shots, PRB-11 tribe*)
role: both
versions: 0.8.12
fixed_in: 0.8.13
branch: main
commits: 7cd0155e 315baae1 8bceb885
tests: make test, make test-win, tribe_coop, rivals_tribe, rivals_tribe_abilities_pets, civ_coop, civ_planner, civ_planner_build, rivals_civ, rivals_civ_spec_sw
signature: 0x00D0FE52
docs:
related: BUG-2090, BUG-2091
---

## Report
Pass 3 auditing of `mods/coop/tribe*` and `mods/coop/civ*` uncovered 18 verified bugs (including 1 P0 heap-corruption crash and 5 v0.8.12 regressions):
- `TC-01` (P0, incomplete Pass 2): `tribe_buildings.cpp::h_CommunityEditorDrop` ignored `editor+0xC8` (`mpSwapObject`), and `sync_tool_layout_slot` blindly overwrote occupied slots returned by `FindSlotIndex`, evicting live tools from `cTribe::mToolLayout` so the next Village Planner pickup hit EP1 `0x00D0FE52` `mSlots[-1]` heap underflow.
- P1 fixes (`TC-02..10`, `PRB-08` `civ_shots`, `NET-13`, `NET-16`): fixed `civ_guest.cpp` `exists(node)` using `game::listed(node, kNodeNoun)` so `BUG-2043` Guest spice geyser claiming beam VFX (`0x00BFE590`) and derrick takeover bars actually run (`TC-02`); added `"TMV1"` turret-move encoding so free City Planner turret moves are no longer taxed by Pass 2 sell ratios (`TC-03`); fixed Civ Rivals `h_CivRequestTrade` prompt sweep, `kPlayerLeave`/editor/city-flip/vehicle-death cleanup, and raw `cCity*` safety (`TC-04`); added RAII `ScopedUnflooredRel` so temporary DiploDervish floors no longer poison `g_npc_rels` / `peak_rel` / Influence (`TC-05`); hardened `ScopedTribeLeader` with `prev_still_valid` checks and static-pool Win32 SEH `game::swap_open` (`TC-06`); classified `0.0f` post-sentinel writes to `npc_tribe+0x2CC` to cancel Rival Guest gift decay on winning social performances (`TC-07`); gated `h_CivPieCmd` with `civlogic::guest_holds() && !local_play()` so Guest own-planet Pie Menu actions work (`TC-08`); deferred synchronous `Present()` Simulator/D3D9 mutations in `tribe_rivals.cpp`, `tribe_epic.cpp`, `tribe.cpp`, and `civ_shots.cpp` (`TC-09`, `PRB-08`); added wild-animal food raid alert `0xE2DEF8B4` to `is_relayed_tribe_event` (`TC-10`); fixed `civ_arrival` Space Rivals UFO restoration order on `kSessionEnd` (`NET-13`) and `civ_rivals`/`civ_shots` lifecycle `needs_game` separation (`NET-16`).
- P2 fixes (`TC-11..14`, `PRB-03`, `PRB-11`): fixed `h_MilitaryCapture`/`h_ReligiousCapture` own-world gating (`TC-11`), Beastmaster `kPlayerLeave` deferred unenchantment (`TC-12`), fallback chieftain surface teleport out of `(0,0,0)` planet core (`TC-13`), Fanatical Uprising world VFX (`TC-14`), LIFO `GuestParitySpoof` destructor order (`PRB-03`), and real Tribe residual-state checkers (`PRB-11`).

## Root cause
Tool-slot relocation and `mpSwapObject` swaps were not planned atomically; `exists()` queried only vehicles instead of commodity nodes; City Planner turret moves were serialized as delete+add; temporary DiploDervish floors leaked into persistent relation snapshots; several Tribe/Civ callbacks ran native mutations synchronously inside `Present()` or `SESSION_STATE`.

## Fix
Implemented all 18 fixes across `tribe*.{cpp,h}` and `civ*.{cpp,h}` (`7cd0155e`, `315baae1`), wired `tribe::sync_tool_layout_for` into `worldobj` (`8bceb885`), and added comprehensive unit tests in `tests/tribe_tests.cpp` and `tests/civ_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and all 8 Tribe & Civ live multi-instance lab tests (`tribe_coop`, `rivals_tribe`, `rivals_tribe_abilities_pets`, `civ_coop`, `civ_planner`, `civ_planner_build`, `rivals_civ`, `rivals_civ_spec_sw`; 0 faults, 0 hook errors, 0 swap-ledger warnings).
no-fail-run: verified against retail EP1 `SporeApp.exe` (`dc04aee5`) disassembly, C++ unit/sanitizer tests, and live multi-instance Spore lab runs.

## History
- 2026-12-26: identified in Pass 3 audit and fixed in `7cd0155e`, `315baae1`, and `8bceb885`.
- 2026-12-26: released in 0.8.13.
