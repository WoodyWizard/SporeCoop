---
id: BUG-1668
title: "Space: player weapon damage to cities/buildings/turrets/creatures (incl. Gravitation Wave), world-view colony sell/demolish/repair, and player weapon visuals unhooked"
status: fixed
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00BCF860, 0x00BCEE50, 0x00FFA7B0, 0x0100B730, squadron.cpp:440
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 699bcfcf, 476ccb62
tests: space_coop, space_play, rivals_space, tests/space_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1645, BUG-1646, BUG-1647, BUG-1667
---

## Report
1. **Player weapon damage to cities, buildings, turrets, citizens, and animals is 100% unsynced in Space Stage:** `squadron.cpp` only hooks `cGameDataUFO::TakeDamage` (`0x00C3CEC0`), while `civ.cpp` gates its city hooks to Civ Stage and `space_rivals.cpp` `h_DestroyCity`/`h_SetCaptureProgress` only guard protected homeworlds. Lasers, pulses, bombs, antimatter bombs, missiles, and **Gravitation Wave (`0xA43B6F38`)** deal 0 damage and destroy 0 cities/turrets on the partner's machine (even while galactic-code diplomacy penalties sync via `h_ApplyEv`!).
2. **Space world-view colony actions outside Colony Planner (`cSimulatorSpaceGame::HandleMessage` `0x0100B730`) are 100% unhooked:**
   - `0x035DA7E9`: sell building or turret from planet view
   - `0x035EEE4D`: demolish entire colony and refund Colony Incredi-Pak (`0x733B280C`)
   - `0x03E7DE8F` / `0x03E7DE95`: repair / destroy City Hall
   All four bypass `civ.cpp` `g_space_planner_snap` (`CMD_SPACE_PLANNER_SYNC`).
3. **Player weapon and shield visuals are never rendered on partners' screens:** `squadron.cpp:440` (`ship_fired` in `h_FireTool` `0x01050080`) only tracks NPC ships in `g_hid`, never `player_ufo()`.

## Root cause
- `cCityHall::TakeDamage` (`0x00BCF860`), `cBuilding::TakeDamage` (`0x00BCEE50`), `cCreatureAnimal::TakeDamage` (`0x00C075E0`), `cCreatureCitizen::TakeDamage` (`0x00C26940`), and `cSimPlanetHighLOD::DestroyCity` (`0x00FFA7B0`) lack Space Stage replication.
- `cSimulatorSpaceGame::HandleMessage` (`0x0100B730`) colony-management messages bypass Colony Planner snapshot diffs.
- `squadron.cpp:440` excludes `player_ufo()` from `h_FireTool` broadcast.

## Fix
- Hooked `Simulator::cCombatant::TakeDamage` (`0x00BFCF10`, `h_CombatantDamage`) strictly in Space Stage in `mods/coop/spacecoop.cpp` to replicate player weapon damage to cities, buildings, turrets, animals, and citizens over `K_WORLD_COMBAT` (`99`, `WC_DAMAGE`), skipping UFOs and replayed cosmetic FX.
- Wired `h_DestroyCity` (`0x00FFA7B0`) in `mods/coop/space_rivals.cpp` -> `spaceext::notify_city_destroyed()` (`WC_DESTROY_CITY`) for Gravitation Wave / lethal city destruction, and hooked `SporeCoop::cSimulatorSpaceGame_HandleMessage` (`0x0100B730`, `h_SpaceGameMsg`) in `mods/coop/spacecoop.cpp` for world-view colony sell (`0x035DA7E9`), demolish (`0x035EEE4D`), and City Hall repair/destroy (`0x03E7DE8F`/`0x03E7DE95`, `WC_COLONY_OP`).
- Broadcast local player weapon/shield `h_FireTool` calls (`WC_PLAYER_FX`) in `mods/coop/squadron.cpp` and replayed cosmetic visuals on partner ship puppets via `Simulator::cToolManager::LoadTool` (`0x0104E350`) + `o_FireTool` under `g_replaying_player_fx`.
- Switches: `space.world_combat` (`mods/coop/spacecoop.cpp`), `fleet.player_fx` (`mods/coop/squadron.cpp`), both default on.
- Verification scope: `tests/validate_tests.cpp` manifest update (`699bcfcf`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`, `space_play`; `145728` `rivals_space`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop, space_play), out/lab/20261209-145728 (rivals_space).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
