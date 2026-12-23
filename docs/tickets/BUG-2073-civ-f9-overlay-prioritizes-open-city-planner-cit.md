---
id: BUG-2073
title: civ: F9 overlay prioritizes open City Planner city over off-screen selected vehicles
status: fixed
kind: bug
stage: Civ
reported: 2026-12-23
source: player report (Civ stage)
role: both
versions: 0.8.10.1
fixed_in: 0.8.10.2
branch: main
commits: 0de562a4
tests: make test
signature:
docs:
related:
---

## Report
Entering the Civ stage City Planner while one or more vehicles are selected on the map and then pressing F9 (Co-op overlay) prompted the player to transfer ownership of the selected vehicles instead of the city currently open in the City Planner.

## Root cause
`own_selection()` in `mods/coop/civ.cpp` always collected own vehicles with `kVSelected` first and only fell back to `g_ui_city` when `vehicles.empty()`. Spore keeps `kVSelected` set on map vehicles while `cCommunityEditor` (City Planner) is open, and `own_selection()` never consulted `planner_city()`.

## Fix
Added pure helper `civlogic::choose_give_target()` in `mods/coop/civ_logic.h` and checked `planner_city()` first in `own_selection()` (`mods/coop/civ.cpp`): when the City Planner is open, F9 targets the edited city if owned by the local player, and hides off-screen selected map vehicles otherwise (e.g. when editing the shared capital `kShared`).

## Verification
PASS: `make test` (`civ_tests` unit coverage for `choose_give_target` + ASan/UBSan/TSan + `coop.dll` build).
no-fail-run: deterministic selection-priority bug confirmed by code inspection and covered by unit tests in `tests/civ_tests.cpp`.

## History
- 2026-12-23: opened from Civ stage player report and fixed in `0de562a4`.
- 2026-12-23: released in 0.8.10.2.
