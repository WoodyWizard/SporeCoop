---
id: BUG-2085
title: space, adventure: fix 22 Space Stage and Galactic Adventures bugs from spore-decomp audit
status: fixed
kind: bug
stage: Space, Adventure
reported: 2026-12-23
source: spore-decomp cross-audit (P0-16..P0-23, P1-38..P1-47, P2-06, P2-07, P2-08, P2-11)
role: both
versions: 0.8.10.2
fixed_in: 0.8.11
branch: main
commits: c473b91c 96155f24 17092fc1 8c9474c2 7c7e1c63
tests: make test, space_coop, adventure_save
signature:
docs:
related: BUG-0863, BUG-1474
---

## Report
Cross-auditing Space Stage and Galactic Adventures (Play + Shared Editor) against `spore-decomp` uncovered 22 confirmed bugs:
- Space Wave 1 (`P0-16..P0-20`): `ExitToSpace` cleanup (`P0-16`), `cSPSimulatorPlayerUFO::mHandler` (`+0x1C`) UAF on Interstellar Drive changes (`P0-17`), `apply_inv` + Armada dropping upgraded tools without prerequisites and compounding `+5` cargo slots per rejoin (`P0-18`), `WC_COLONY_OP` bypassing `cCity::RemoveBuilding` and broadcasting failed repairs (`P0-19`), and dead `h_BuyStar` (`TryPurchaseOffer` defers star transfer to `CommManager::OnShutdown0`, `P0-20`).
- GA Wave 1 (`P0-21..P0-23`): `h_CommitHistory` jamming `g_016065f8 = 0` and causing silent reverts on `UndoRoute::Synced` (`P0-21`), `PROP_GATE_OPEN` skipping `cScenarioPlayMode::Unlink` / `DropItem` causing Kind 6/8 goal softlocks (`P0-22`), and `h_CreatureAbilityHit` checking `!res` on `ApplyAttackEffect` (`bTargetDead`), dropping 100% of non-lethal captain abilities (`P0-23`).
- Space Wave 2 (`P1-38..P1-42`, `P2-06`, `P2-07`, `P2-11`): `mWaterScore` `-1.0f` sentinel clamped to `0.0f` (`P1-38`), dead `h_AbductHit` (`P1-39`), unhooked `ResetRelationship` reverting Guest-bought peace (`P1-40`), uncached `.adventure` silent substitution and bounce-back (`P1-41`), `SW_MONOLITH` missing ornament persistence and T1 uplifted species (`P1-42`), `write_badges` missing `MarkNPCStores(true)` (`P2-06`), `teleport_in_galaxy`/`travel_to` lacking pause/`cur==target` guards (`P2-07`), and `cPlanetCivData+0x3C` leaking `cCityData*` (`P2-11`).
- GA Wave 2 (`P1-43..P1-47`, `P2-08`): `PROP_PAD_FX` teleporters moving local player's entire posse (`P1-43`), `h_MatchesBehaviorTarget` rejecting `kind == 8` Captain and missing Retaliate/Follow/Flee/Socialize return VAs (`P1-44`), blank Follower defeat banners for reasons 2/3 (`P1-45`), `SpawnMissingActor` missing `mTabA`/`mTabB` registration and act cleanup (`P1-46`), `h_ShowTalkBubble` dropping non-creature scenario objects (`P1-47`), and `h_CreateMarker`/`h_CloneMarker` returning `nullptr` at marker limit causing immediate `0x228` deref crash (`P2-08`).

## Root cause
Space trading/inventory/comm deferral, deferred abduction/monolith side effects, GA undo history state machine, and `cScenarioPlayMode` / `cScenarioData` invariants had subtle engine preconditions revealed by `spore-decomp`.

## Fix
1. Wave 1 Space (`c473b91c`, `96155f24`): Fixed `ExitToSpace` (`0x00C38440`), `CalcMaxTravelDistance` (`0x00FFC580`), prerequisite-ordered tool restoration + post-tool cargo slot reconcile + Armada prereq filtering, `RemoveBuilding`/`RemoveTurret`/`Update` + post-condition checks, and deferred `TryPurchaseOffer` (`commMgr+0x74` -> `OnShutdown0` mode=2), all ASLR-rebased via `H->rebase(...)`.
2. Wave 1 GA (`17092fc1`): Invoked `CancelHistoryEntry` (`0x00F3BF50`) + dirty bump on `UndoRoute::Synced` (`P0-21`), called `DropItem` + `Unlink` (`0x00F1B140`) on `PROP_GATE_OPEN` (`P0-22`), and removed `!res` drop + synced Mind Meld (`+0xE68/+0xE6C`) and Cone Stun (`effectType == 4`) (`P0-23`).
3. Wave 2 Space (`8c9474c2`): Preserved negative `mWaterScore` (`P1-38`), tracked beamed abductions across ticks (`P1-39`), hooked `ResetRelationship` + cleared war flag `0x20` (`P1-40`), gated `a_MissionAccept` on local `.adventure` presence and tagged remote missions (`P1-41`), synced Monolith `pos`/`species_key`/`mPlanetObjects`/ornament (`P1-42`), called `MarkNPCStores(true)` (`P2-06`), added pause/`rec != active_rec` guards (`P2-07`), and called shared `free_city_data` (`P2-11`).
4. Wave 2 GA (`7c7e1c63`): Replaced teleporter `o_ReactToPowerup` with direct puppet teleport (`0x00F231D0`, `P1-43`), enabled `twords[0] == 8u` + Retaliate/Follow return VAs (`P1-44`), transmitted failed `goal_slot` + called `SetFailMode` (`0x00F1B610`, `P1-45`), registered/cleaned up `SpawnMissingActor` (`P1-46`), allowed non-creature talk bubbles (`P1-47`), and gated marker limits at `CanPlaceClass`/`CanCloneObject` (`0x00F3EB30`/`0x00F40D40`, `P2-08`).
5. Added unit tests in `tests/space_tests.cpp`, `tests/space_rivals_tests.cpp`, `tests/adventure_tests.cpp`, and `tests/adv_editor_tests.cpp`.

## Verification
PASS: `make test` (all 10 suites including Space & GA unit tests) and live 2-instance lab runs `out/lab/20261223-203616` (`space_coop` PASS in 35 s) and `out/lab/20261223-204323` (`adventure_save` PASS in 119 s, 0 faults).
no-fail-run: engine audit fixes verified against retail EP1 disassembly, unit tests, and live `space_coop` + `adventure_save` runs.

## History
- 2026-12-23: identified via spore-decomp audit and fixed in `c473b91c`, `96155f24`, `17092fc1`, `8c9474c2`, and `7c7e1c63`.
- 2026-12-23: released in 0.8.11.
