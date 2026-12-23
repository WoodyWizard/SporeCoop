---
id: BUG-2075
title: civ: match Guest City Planner building palette tiles to shared capital designs and clarify building plan ownership toast
status: fixed
kind: bug
stage: Civ
reported: 2026-12-23
source: player report (Civ stage)
role: guest
versions: 0.8.10.1
fixed_in: 0.8.10.2
branch: main
commits: 0de562a4
tests: make test
signature:
docs:
related: BUG-1274, BUG-1275
---

## Report
In Civ stage Together mode while both players shared the capital city (before assigning the Guest a separate city), saving new building plans as Guest made them appear in Host's Sporepedia/Creations page, not in Host's City Planner or on the shared capital, while Guest's City Planner palette still displayed Guest's own building thumbnails, creating confusion about why Guest building plans did not sync to the capital.

## Root cause
By design (`BUG-1274` / `BUG-1275`), the shared civilization `cCultureSet` and shared capital (`kShared = 0xFD`) always render the Host's building designs, while `civ_own_designs::sweep()` applies a Guest's personal species-line building designs only to cities owned by that Guest (`owner_of_city == guest_id`). However, `civedit::h_Tile` (`mods/coop/civ_editors.cpp`) overrode building palette tiles with Guest's own designs even when editing the shared capital (`kShared`), and the post-save toast did not distinguish building designs vs vehicle designs or explain that personal building designs apply to the Guest's own cities (captured or received via F9).

## Fix
1. Added `civlogic::is_civ_building_design()` and `civlogic::should_override_planner_tile_with_own_design()` (`mods/coop/civ_logic.h`) and exposed `civ::planner_city()`, `civ::owner_of_city()`, and `civ::player_owns_any_city()` (`mods/coop/civ.h`, `mods/coop/civ.cpp`).
2. Updated `civedit::h_Tile` (`mods/coop/civ_editors.cpp`) in Together mode to inspect the edited city (`planner+0x40` with readability guard / `civ::planner_city()`): building tiles only override with Guest's own designs in Guest-owned cities, while shared capital building tiles match the Host's capital designs (vehicle tiles continue to show Guest's own designs everywhere since purchased vehicles belong to the buyer).
3. Improved the Together-mode saved-design feed notice in `mods/coop/civ_editors.cpp` with clear bilingual (EN + RU) messages explaining building vs vehicle scope and noting how to apply building plans via capturing or receiving a city in F9 when the Guest owns no city yet.

## Verification
PASS: `make test` (`civ_tests` unit coverage for `is_civ_building_design` and `should_override_planner_tile_with_own_design` + ASan/UBSan/TSan + `coop.dll` build).
no-fail-run: UX/palette consistency fix verified by code inspection and unit tests in `tests/civ_tests.cpp`.

## History
- 2026-12-23: opened from Civ stage player report (Variant A chosen) and fixed in `0de562a4`.
- 2026-12-23: released in 0.8.10.2.
