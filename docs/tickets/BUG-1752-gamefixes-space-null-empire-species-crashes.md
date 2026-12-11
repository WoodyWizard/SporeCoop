---
id: BUG-1752
title: "Space GameFixes: Guard Null cStarManager::GetEmpire, cPlanet::GetEmpire / GetActivePlanet, and Null GetSpeciesProfile in UpdateAndGetColor"
status: fixed
kind: crash
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, UI, i18n, GameFixes, SporeKit, Loader & Updater, Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 74d67ba3
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-1544, BUG-1567, BUG-1626, BUG-1703, BUG-1729
---

## Report
Independent `objdump` verification of GOG 2024 `SporeApp.exe` (`dc04aee5`) against `mods/coop/gamefixes.cpp` confirmed 3 remaining unguarded Space null-dereference engine crash sites triggered by orphaned tech-5 planets or empires with missing species profiles:
1. **[CRITICAL - `C2-1`] Two unguarded `SpaceGameUI` tech-5 loops crash on null `cStarManager::GetEmpire` (`SporeApp.exe` `0x0107342E -> 0x01073433`, `0x0107355E -> 0x01073565`; `mods/coop/gamefixes.cpp:2291-2306`):**
   - `objdump` confirms Loop 1 (`0x010733FF..0x01073433`) checks `cPlanetRecord::GetTechLevel() == 5`, calls `GetActiveStarRecord()` (`0x010210F0`) -> `GetEmpireID()` (`0x00B1FD00`) -> `cStarManager::GetEmpire()` (`0x00BA94C0` at `0x0107342E`), and immediately executes `0x01073433: mov esi, DWORD PTR [eax+0x84]` with no null check.
   - Loop 2 (`0x0107352F..0x01073565`) repeats the same sequence (`call 0xba94c0` at `0x0107355E`, then `0x01073563: mov esi, eax; 0x01073565: mov edi, DWORD PTR [esi+0x84]`) with no null check.
   - `sm_get_empire_guard()` (`gamefixes.cpp:2296`) whitelists only `g_galaxy_cursor_ra` and `g_galaxy_click_ra`, leaving both return addresses (`0x01073433` and `0x01073563`) unguarded and crashing with `0xC0000005` reading `[0x00000084]` in solar systems with an orphaned tech-5 planet.
2. **[CRITICAL - `C2-2`] Unguarded `SpaceGameUI` handler crashes on null `GetActivePlanet` (`0x01067C31`) and null `cPlanet::GetEmpire` (`0x01067C37`) (`SporeApp.exe` `0x01067B90..0x01067C53`; `mods/coop/gamefixes.cpp`):**
   - `objdump` confirms `0x01067C1D: call 0x1021110` (`GetActivePlanet`), `mov esi, eax; xor eax, eax; test esi, esi; je 0x1067c31`; `0x01067C2A: mov ecx, esi; call 0xc71fd0` (`cPlanet::GetEmpire`); `0x01067C31: mov ecx, DWORD PTR [esi+0x13c]`; `0x01067C37: mov esi, DWORD PTR [eax+0x84]`.
   - If `GetActivePlanet()` returns `nullptr`, `je 0x1067c31` jumps directly into `[esi+0x13C]` (`0x0000013C`). If `cPlanet::GetEmpire()` returns `nullptr` on an orphaned tech-5 planet, `[eax+0x84]` faults at `0x00000084`. Neither `0x00C71FD0` nor the enclosing handler is hooked in `gamefixes.cpp`.
3. **[HIGH - `C2-3`] `cEmpire::UpdateAndGetColor` (`0x00C32E30`) crashes at `0x00C32EC0` and `0x00C3308F` when `home_star` or `fallback_sid` has null `GetSpeciesProfile` (`SporeApp.exe` `0x00C32E30..0x00C3309A`; `mods/coop/gamefixes.cpp:2308-2355`):**
   - `objdump` confirms BOTH uncached color paths dereference `GetSpeciesProfile` without null checks:
     - Player-empire branch (`ebp == GetPlayerEmpire()`, `0x00C32E94..0x00C32EC7`): calls `cStarRecord::GetSpeciesProfile` (`0x00BBA670` at `0x00C32EB7`) and executes `0x00C32EC0: movss xmm0, DWORD PTR [eax+0x4ec]`.
     - Non-player-empire branch (`ebp != GetPlayerEmpire()`, `0x00C32FF5..0x00C33095`): calls `cEmpire::GetSpeciesProfile` (`0x00C30DE0` at `0x00C3308A`, tail-calling `0x00BBA670`) and executes `0x00C3308F: fld DWORD PTR [eax+0x4ec]`.
   - `empire_update_color_guard()` (`gamefixes.cpp:2310-2353`) checks only `if (!home_star)` and selects `fallback_sid` at line 2326 without verifying `cStarRecord::GetSpeciesProfile(star) != nullptr`. Any empire whose `home_star` (or chosen fallback star) exists with a missing species profile crashes reading `[0x000004EC]`.

## Root cause
Spore's Space UI and empire color lookup assume every tech-5 planet and empire home star has a live `cEmpire` and loaded `cSpeciesProfile`. Existing `gamefixes.cpp` guards (`BUG-1567`, `BUG-1626`, `BUG-1703`) only whitelisted earlier observed call sites and checked star existence rather than species profile availability.

## Fix
1. Extend `sm_get_empire_guard()` (`mods/coop/gamefixes.cpp:2291-2306`) to verify via `verify_rel32_call` and whitelist return addresses `0x01073433` and `0x01073563`, returning `g_null_empire_sentinel` (which supplies `0xFFFFFFFE` at `+0x84`).
2. Guard `0x01067C1D..0x01067C37` in `mods/coop/gamefixes.cpp` (either by hooking the enclosing SpaceGameUI handler entry verified from `SporeApp.exe` to return `true` when `GetActivePlanet()` or `cPlanet::GetEmpire(planet)` is null, or by hooking `cPlanet_GetEmpire` + handling the null-planet path cleanly).
3. In `empire_update_color_guard()` (`mods/coop/gamefixes.cpp:2310-2355`), verify not only `home_star != nullptr` but also `cStarRecord::GetSpeciesProfile(home_star) != nullptr` (and require non-null `GetSpeciesProfile` when choosing `fallback_sid`); if no owned star has a valid species profile, assign the deterministic fallback palette `0x53DBCF3u + (pol % 12u)` at `emp + 0x10` before invoking `g_update_color_orig`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire with probe1752=ok (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- Verify call-site return addresses (`0x01073433`, `0x01073563`, `0x01067C31`) via `verify_rel32_call` diagnostics on startup.
- Extend `tools/tests/coop_space_null_empire.py` and add a live probe command exercising null `cStarManager::GetEmpire`, null `cPlanet::GetEmpire`, and `UpdateAndGetColor` on an empire whose home star has `{0,0,0}` species key with 0 faults.
- Run `make -j$(nproc) all && make -j$(nproc) test` plus Space lab tests (`space_null_empire`, `rivals_space`, `space_allies`).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
