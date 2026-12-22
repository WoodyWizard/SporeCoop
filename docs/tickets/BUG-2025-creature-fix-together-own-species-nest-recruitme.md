---
id: BUG-2025
title: Creature: fix Together Own-Species nest recruitment and bogus 0/6 party-species quests, prevent Rivals home nest mutating into wild species, and bind Rivals away_locals to avatar_herd
status: fixed
kind: bug
stage: Creature
reported: 2026-12-22
source: YouTube stream KxAADnVfWVk audit (2026-12-21)
role: both
versions: 0.8.8.7, 0.8.9
fixed_in: 0.8.10
branch: main
commits: 0be70679
tests: tests/social_tests.cpp, social_sing, rivals_creature
switch: none (species recruitment/goal/nest guard)
signature:
docs:
related:
---

## Report
In Together Own-Species mode, Guests could not recruit adult nestmates from the shared home nest and received bogus `0/6` friendship quests targeting party species (including prior evolved generations). In Creature Rivals, Guest's home healing nest could mutate or spawn neutral wild species when `creations::player_species(pid)` was temporarily null, and Guest own-family away-play spawns created empty untuned herds instead of binding to `avatar_herd()`.

## Root cause
1. `social_logic::together_guest_can_recruit_target()` rejected all Host herd / Host species targets whenever Guest used Own Species, blocking mode-4 pack recruitment from the shared nest.
2. `creature_hp.cpp` (`h_IsPlayerSpecies`) only handled `GetRelationship` and `CreatureSocialMode` return sites, so `cCreatureGoalManager::Update` and species discovery treated partner / prior-generation species as wild and generated `0/6` `cSpeciesGoal` entries.
3. `creature_rivals.cpp` only checked `herd_species(herd) != gsp` (missing stray wild members inside `herd+0x40..+0x44`) and fell back to `game::herd_species(herd)` when `gsp == nullptr`, spawning wild species inside Guest's home nest.
4. `npc.cpp` (`away_locals`) did not bind Rivals own-family away spawns to `game::avatar_herd()`.

## Fix
- Updated `social_logic::together_guest_can_recruit_target()` (`mods/coop/social_logic.h`) and `is_recruit_candidate()` (`mods/coop/social.cpp`) to allow Together Own-Species Guests to recruit non-player adult nestmates from the shared home nest while still blocking babies, player avatars/puppets, and non-recruit DNA farming.
- Extended `mods/coop/creature_hp.cpp` (`h_IsPlayerSpecies` + `tick()`) to cover `cCreatureGoalManager::Update` and species discovery call sites using a session/world party-species history across evolved generations in Together mode (preserving Rivals rival-species visibility).
- Hardened `mods/coop/creature_rivals.cpp` to inspect every live member in `herd+0x40..+0x44` against `gsp` and skip `ensure_herd_populated()` whenever `creations::player_species(pid)` is null.
- Updated `mods/coop/npc.cpp` (`away_snapshot` / `away_locals`) to bind Rivals own-family away spawns directly to `game::avatar_herd()`.
- Updated `tests/npc_tests.cpp` and `tests/social_tests.cpp`.

## Verification
no-fail-run: live YouTube stream KxAADnVfWVk (00:58:49, 01:19:51-01:58:41) + unit & live lab verification
- Host `make test HOSTCXX=clang++` (10/10 parts incl. `social_tests`): PASS
- Live SPORE-lab PASS: `20261222-125529` (`social_sing`, `rivals_creature`)

## History
- 2026-12-22: opened.
- 2026-12-22: fixed in 0be70679; verified via `make test HOSTCXX=clang++` and live SPORE-lab (`20261222-125529`, `20261222-130347`, `20261222-130733`).
