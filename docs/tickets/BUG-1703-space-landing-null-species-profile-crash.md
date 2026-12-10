---
id: BUG-1703
title: "Space Landing Crash 0xC0000005 in cSpeciesProfile::GetSpeciesName+0x1F (0x004DA3AF) and Civ_SetSpeciesKey (0x00BEBF20) on Orphaned Tech-5 Planet"
status: fixed
kind: crash
stage: Space
reported: 2026-12-10
source: Discord #bug-reports (thread Coop bugs/crashes, randomhulyegyerek, v0.8.7.1, crash-20261210-164620.txt / .dmp)
role: host
versions: 0.8.7.1
fixed_in: 0.8.7.2
branch: main
commits: 0e4cbcc7
tests: tests/core_tests.cpp, tools/tests/coop_space_null_empire.py
switch: space.null_species_land
signature: 0xC0000005 at 0x004DA3AF Simulator::cSpeciesProfile::GetSpeciesName+0x1F (read 0x00000520, ecx=0x0000051C)
docs:
related: BUG-1544, BUG-1567, BUG-1626
---

## Report
In Space Rivals on v0.8.7.1 (Host `M0ng0r`, Guest `Zadla`), when landing on planet `0x00B23020` (an orphaned tech-5 planet whose `cStarRecord` has no `cEmpire` and already triggered `BUG-1544` badge hide and `BUG-1626` `GetCultureSetCopy` null-empire guard 1.2 s earlier), the game crashed with `0xC0000005` at `Simulator::cSpeciesProfile::GetSpeciesName+0x1F` (`0x004DA3AF`, reading `[0x00000520]`, `this == nullptr`).
Stack: `cSpeciesProfile::GetSpeciesName+0x1F` <- `PlanetCiv_FromRecord+0xE2` (`0x00FF69E2`) <- `cSimPlanetHighLOD_Load+0x227` (`0x00FF98D7`) <- `cAppModeSpace_LandOnActivePlanet+0x266`.

## Root cause
1. `cSimPlanetHighLOD_Load` (`0x00FF96B0`) calls `cPlanet::GetSpeciesProfile` (`0x00C70A00` -> `cStarRecord_GetSpeciesProfile` `0x00BBA670`) at `0x00FF981E` and stores the returned `cSpeciesProfile*` into `esp+0x20`, then passes it as arg2 to `PlanetCiv_FromRecord` (`0x00FF6900`) at `0x00FF98D2`.
2. On an orphaned tech-5 planet whose star record has `{0,0,0}` species key and tech <= 1, `cStarRecord_GetSpeciesProfile` returns `nullptr`.
3. Inside `PlanetCiv_FromRecord`:
   - At `0x00FF69D6`, `cPlanet::GetSpeciesProfile` returns `nullptr` and `0x00FF69DD` calls `Simulator::cSpeciesProfile::GetSpeciesName(nullptr, &str)` (`0x004DA390`), faulting at `0x004DA3AF` reading `[this + 0x520]`.
   - At `0x00FF6A87` (160 bytes later), `PlanetCiv_FromRecord` computes `arg2 + 0x504` (`0x00000504`) and passes it unchecked to `Civ_SetSpeciesKey` (`0x00BEBF20`), which would fault immediately reading `[0x00000504]`.
4. Additionally, `spacecoop.cpp` (`h_SpeciesProfile`, `0x00BBA670`) passed null `star` through to `o_SpeciesProfile`, and `space_allies.cpp` (`add_star`) left `s+0x74` zeroed on newly mirrored empty stars until `apply_mirror_appearance` ran.

## Fix
1. In `mods/coop/gamefixes.cpp` (switch `space.null_species_land`, default on):
   - Hook `SporeCoop::cPlanet_GetSpeciesProfile` (`0x00C70A00`): when the original returns `nullptr` at verified call sites `cSimPlanetHighLOD_Load+0x173` (`0x00FF9823`) or `PlanetCiv_FromRecord+0xDB` (`0x00FF69DB`), fall back to `cEmpire::GetSpeciesProfile(GetPlayerEmpire())` so both `GetSpeciesName` and `PlanetCiv_FromRecord`'s `arg2 + 0x504` receive a valid loaded `cSpeciesProfile*`.
   - Hook `Simulator::cSpeciesProfile::GetSpeciesName` (`0x004DA390`): return early when `this == nullptr` or unreadable (leaving the caller-initialized empty `eastl::string16` intact).
   - Hook `SporeCoop::Civ_SetSpeciesKey` (`0x00BEBF20`): substitute a static zero `ResourceKey` when `key == nullptr` or unreadable (such as `nullptr + 0x504`).
   - Add `coop.speciesguard [probe]` live diagnostic command to verify the guards directly in-game.
2. In `mods/coop/spacecoop.cpp` (`h_SpeciesProfile`): return `nullptr` early when `star == nullptr`.
3. In `mods/coop/space_allies.cpp` (`add_star`): when attaching an unowned star (`z.emp == 0xFFFFFFFFu`) to a mirror empire with `s+0x74 == 0` and valid `m.species_set`, copy the 12-byte species key from `m.species_set + 0x504` into `s+0x74` immediately (already snapshotted in `z.species` for `restore_star`).

## Verification
- no-fail-run: crash guard hooks verified directly via live probe (`coop.speciesguard probe` calling `GetSpeciesName(nullptr)` and `Civ_SetSpeciesKey(fake_civ, 0x504)` with 0 faults) and verified call-site return addresses (`load_ra=00FF9823`, `civ_ra=00FF69DB`).
- PASS: `space_null_empire` (lane 2, run `20261210-103058`: `planet_hook=1 name_hook=1 key_hook=1`, `GetSpeciesName_null=ok Civ_SetSpeciesKey_504=ok`, 0 faults).
- PASS: `rivals_space`, `space_allies`, `space_rivals_rejoin_jump` (lanes 2/3/4, run `20261210-103058`).
- PASS: `make -j$(nproc) all && make -j$(nproc) test`.

## History
- 2026-12-10: opened from Discord crash report `crash-20261210-164620.txt` / `.dmp` on v0.8.7.1.
- 2026-12-10: fixed and verified via live `SPORE-lab` (`space_null_empire`, `rivals_space`, `space_allies`, `space_rivals_rejoin_jump`) and full unit/lint suite; released in 0.8.7.2.
