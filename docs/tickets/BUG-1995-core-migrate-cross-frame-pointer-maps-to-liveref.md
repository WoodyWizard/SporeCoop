---
id: BUG-1995
title: Core: migrate cross-frame pointer maps to LiveRef and reduce object_alive usage across stage modules
status: fixed
kind: bug
stage: All
reported: 2026-12-20
source: 0.8.9.1 architecture & stability audit (Stage 7)
role: host, guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 066b248d
tests: tests/core_tests.cpp, make test
signature:
docs:
related: BUG-0426, BUG-0842, BUG-0951
---

## Report
Cross-frame pointer tables in stage modules still stored raw `void*` pointers and checked liveness via `game::object_alive()` (which reads memory at potentially freed or reused addresses). Specifically, `tribe.cpp` stored `std::unordered_map<void*, void*> g_detached`, `g_test_vel`, `g_ours_c`/`g_ours_t`, and raw chief pointers in `spread_chiefs`/`place_chiefs`; `nest.cpp` validated `Mirror` and `OwnEgg` via `object_alive`; `spacecoop.cpp` validated `DownShip` via `object_alive`; and `worldobj.cpp` / `npc.cpp` had raw `object_alive` checks across cross-frame lookups and object-list walks (`ratchet_baseline.json` stood at 134 `object_alive` calls).

## Root cause
Legacy cross-frame tables predated `game::LiveRef` (`mods/coop/game.h`) and `game::listed()`, and `game::for_each_object` did not offer a live-filtered walk helper, leaving dozens of scattered `object_alive()` calls.

## Fix
- `mods/coop/game.h`, `mods/coop/game.cpp`: added `game::for_each_live_object()` (single internal `object_alive` check during the O(N) `mNouns` walk).
- `mods/coop/tribe_internal.h`, `mods/coop/tribe.cpp`, `mods/coop/tribe_mirrors.cpp`, `mods/coop/tribe_debug.cpp`: migrated `g_detached` to `DetachedBody { game::LiveRef citizen; game::LiveRef tribe; }` (verifying BOTH endpoints' identity in `h_CitizenTeardown`, `remove_member`, and `on_session_end`), added `game::LiveRef` to `TestVel`, migrated `g_ours_c`/`g_ours_t` to `LiveRef` values, used `current_chief_ref` in `spread_chiefs`/`place_chiefs`, switched `member_brief` and `chiefs_tick` to `listed`, dropped redundant `object_alive` in `grab_spot_tick`, and switched `all_tribes`/`game_epic_damage_mult`/`spawn_epic` to `for_each_live_object`.
- `mods/coop/nest.cpp`: migrated `OwnEgg` and `Mirror::egg_ref()` liveness checks to `game::LiveRef` (`game::alive`/`game::live`), switched `c_nest eat` to `game::listed`, and migrated 4 walks to `for_each_live_object`.
- `mods/coop/spacecoop.cpp`: migrated `DownShip` (`down_ship_here`, `note_down_ship`, `down_owed_tick`, `debug downstate`) to `game::LiveRef` and `nav_entries` to `game::listed`.
- `mods/coop/worldobj.cpp`, `mods/coop/npc.cpp`: switched `bundle_remove`, `debug move`, `debug bundle take`, `own_kind_herd`, and `puppet_tuning_tick` to `game::listed`, and migrated 11 `for_each_object` walks to `for_each_live_object`.
- `mods/coop/mirror_registry.h`, `tests/core_tests.cpp`: added portable `mirror::LinkTable` (dual-endpoint `Ref` association map with world-epoch auto-invalidation) and a 500-iteration destroy + same-address-reuse stress test covering both `LinkTable` and `mirror::Registry::adopt()`.
- `tools/ratchet_baseline.json`: lowered `object_alive` ratchet baseline from 134 to 91 (-43 calls).

## Verification
- no-fail-run: lifetime hardening verified with `make -j$(nproc) all`, ASan/UBSan destroy+reuse stress test in `tests/core_tests.cpp`, and `python3 tools/ratchet_lint.py` (91/91, 0 problems).
- PASS `make -j$(nproc) all`, `./build/host/asan-ubsan/core_tests`, `python3 tools/ratchet_lint.py` (object_alive 91, baseline 91).

## History
- 2026-12-20: opened from 0.8.9.1 stability audit (Stage 7), fixed in `066b248d`, lowered ratchet baseline 134 -> 91.
- 2026-12-22: released in 0.8.10.
