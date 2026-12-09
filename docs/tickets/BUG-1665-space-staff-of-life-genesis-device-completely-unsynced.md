---
id: BUG-1665
title: "Space: Staff of Life / Genesis Device (0x72E076A7) is 100% unsynced (bypasses terra hooks and drops all eco species)"
status: open
kind: desync
stage: Space
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of cGenesisDeviceToolStrategy::OnHit (0x0105BF20 -> 0x00FF6300 -> 0x00FF73E0)
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
