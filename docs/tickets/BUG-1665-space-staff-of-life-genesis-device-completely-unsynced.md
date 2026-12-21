---
id: BUG-1665
title: "Space: Staff of Life / Genesis Device (0x72E076A7) is 100% unsynced (bypasses terra hooks and drops all eco species)"
status: fixed
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of cGenesisDeviceToolStrategy::OnHit (0x0105BF20 -> 0x00FF6300 -> 0x00FF73E0)
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 7b4224cd, 476ccb62
tests: space_coop, space_play, rivals_space, tests/space_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1646, BUG-1648
---

## Report
Using the Staff of Life / Genesis Device (`0x72E076A7`) on any planet (by Host or Guest) is completely unsynchronized:
1. `cGenesisDeviceToolStrategy::OnHit` (`0x0105BF20`) -> `FUN_00FF6300` -> `FUN_00FF73E0` sets planet T3 atmosphere and temperature directly via `FUN_00BBD070(planet, atmo, temp, 0)`, completely bypassing `AddAtmosphereDelta` (`0x00BBC4B0`), `AddWaterDelta` (`0x00BBC4E0`), and `AddTemperatureDelta` (`0x00BBC530`). `spacecoop.cpp` never emits `K_TERRA` or `K_TERRA_REC`.
2. Ecosystem seeding calls `PlanetEco_AddPlant` (`0x00C81C50`) and `PlanetEco_AddAnimal` (`0x00C82590`) with `player_flag = 0`. `space_eco.cpp:451` checks `!(player & 0xFF)` and drops all 18 added species!
Result: the user gets an instant T3 planet with 9 plants and 9 animals, while partners still see a barren T0 rock. (Only *obtaining* the Staff at the Galactic Core is synced by `space_finale.cpp`, not using it.)

## Root cause
- `0x0105BF20` / `0x00FF73E0` / `0x00BBD070` is unhooked.
- `mods/coop/space_eco.cpp:451` rejects `PlanetEco_AddPlant`/`AddAnimal` calls where `player_flag == 0`.

## Fix
- Hooked `Simulator::cGenesisDeviceToolStrategy::OnHit` (`0x0105BF20`, `h_GenesisHit`) and `SporeCoop::cSimPlanetHighLOD_UpdateGenesis` (`0x00FF73E0`, `h_GenesisUpdate`) in `mods/coop/spacecoop.cpp` to broadcast `SW_GENESIS` over `K_SUPERWEAPON` (`97`), stream `K_TERRA_REC` T3 terraforming immediately to off-planet partners, and replay `cSimPlanetHighLOD_StartGenesis` (`0x00FF6300`) on on-planet partners.
- Added `spaceext::set_genesis_eco_active()` (`g_genesis_active` in `mods/coop/space_eco.cpp` / `space_ext.h`) so `PlanetEco_AddPlant` / `PlanetEco_AddAnimal` calls with `player_flag == 0` during Genesis Device are captured and synced over `K_ECO`.
- Verification scope: `tests/validate_tests.cpp` manifest update (`7b4224cd`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`, `space_play`; `145728` `rivals_space`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop, space_play), out/lab/20261209-145728 (rivals_space).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
