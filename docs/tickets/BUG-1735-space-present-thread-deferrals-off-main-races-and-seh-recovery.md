---
id: BUG-1735
title: "Space Thread Safety & SEH: Present-thread deferrals (escorts/colour/rename/badges/armada), off-main star-gen data races, and g_applying_place_colony SEH recovery"
status: fixed
kind: bug
stage: Space
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Late Stages (Civ, Space, Squadron, GA), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, space_null_empire, rivals_space, space_rivals_rejoin_jump
switch:
signature:
docs:
related: BUG-1675, BUG-1700, BUG-1747
---

## Report
Four verified Space thread-safety, Present-thread deferral, and SEH-recovery bugs (siblings of `BUG-1700`; `savestrip.cpp` `g_save_game_hooks` SEH recovery tracked separately in `BUG-1747`):
1. **[HIGH - `squadron::on_escort_state` SPAWNS/DESTROYS UFOS IN `Present`] `mods/coop/squadron.cpp:1656-1726`, `mods/coop/spacecoop.cpp:4478` (`C5-1`):** Invokes `a_SpawnUFO`, `set_object_position`, `Teleport`, and `destroy_mirror` synchronously inside `on_message` (`Present` thread).
2. **[HIGH - `civ.cpp` SPACE EMPIRE RENAME `a_StrAssign` IN `Present`] `mods/coop/civ.cpp:5113-5123` (`C5-2` civ/space part):** `kCmdNameAnthem` sub 2 mutates `cEmpire + 0x3C` via `a_StrAssign` synchronously inside `on_message` (`Present`).
3. **[MEDIUM - REMAINING SPACE `Present` CALLS & SEH-UNSAFE `g_applying_place_colony`] `mods/coop/spacecoop.cpp:3650-3664, 4465-4474`, `mods/coop/space_badges.cpp:405-407`, `mods/coop/space_contracts.cpp:1489`, `mods/coop/space_allies.cpp:176, 1430-1447` (`SP-A19` confirmed parts, `C5-2`, `C5-4`):** `K_COLOUR` (`o_SetColors`), `K_ENTITY_RENAME` (`o_StarSetName`/`o_PlanetSetName`), `K_BADGES_KEPT` (`write_badges` -> `o_Progress`), and `K_ARMADA_WAVE` (`start_raid`) run synchronously inside `Present`. In `space_allies.cpp:1430, 1447`, `g_applying_place_colony` uses manual `true`/`false` toggling without `CALL_GUARD` or `callguard::Hold` (a Win32 SEH fault permanently disables live colony relay).
4. **[MEDIUM - OFF-MAIN-THREAD DATA RACES IN `h_SpeciesProfile` & `h_RequirePlanets`] `mods/coop/spacecoop.cpp:1170-1235, 1452-1534` (`SP-A25`):** Both hooks can run on Spore's background galaxy/worker threads (`off_main(...)`), yet unsynchronizedly mutate `g_star_species_cache`, `g_star_species_pending`, and `g_star_gen` and call `send()` directly from the worker thread, racing with the main thread.

## Root cause
Incomplete deferral coverage in `BUG-1700`, unregistered manual bool guard in `space_allies.cpp`, and missing mutex/main-thread dispatch for background star-generation hooks.

## Fix
- Defer `on_escort_state`, `K_COLOUR`, `K_ENTITY_RENAME`, `K_BADGES_KEPT`, `K_ARMADA_WAVE`, and `civ.cpp` `kCmdNameAnthem` sub 2 via `H->run_outside_frame` with `world_epoch` checks.
- Register `g_applying_place_colony` with `CALL_GUARD` and replace manual toggles with `callguard::Hold`.
- Guard `g_star_species_cache`, `g_star_species_pending`, and `g_star_gen` with a `std::mutex` and enqueue outbound `K_STAR_SPECIES`/`K_STAR_GEN` notifications for main-thread flush in `tick()`.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (space_null_empire (20261210-200837); rivals_space, space_rivals_rejoin_jump (20261210-201856), 0 faults).
- `make test` (`test-tsan`, `test-asan`, `space_tests`); live SPORE-lab `space`, `space_fleet_leader`, `space_contracts`, and `rivals_space` runs.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
