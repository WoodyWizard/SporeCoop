---
id: BUG-1690
title: "Civ Rivals: Host City Planner freezes Guests & evaporates tanks on unpause, building slot scramble, Guest ship auto-sell on design sync, VehicleSlotsMax +3 mismatch (5/4, 8/7), nuked city owner leak, and unfair landlocked starts"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 02:31:42-03:51:37, 720p frame 03:24:35) + host_busy.cpp / civ_guest.cpp / civ_rivals.cpp / 0x00BF2110 audit
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: 3ec3e930, ef65d895, 83de8e81, f9f4b22c
tests: host_pause_civ, rivals_civ, rp_rivals_planners, tests/core_tests.cpp, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1636, BUG-1641, BUG-1663, BUG-1688, BUG-1689
---

## Report
Six verified Civilization Rivals bugs from YouTube VOD `-xqGYWL9n-Q` still open on `main` (`0.8.6`):
1. **Host opening City Planner in Civ Rivals freezes Guests, drops orders, and causes Guest tanks in combat to instantly evaporate on unpause (`03:37:46`, `03:47:06`, `03:51:08`):** `host_busy.cpp:153` (`BUG-1636`) only handles `r.mode == modes::kSpace && civ::planner_open()`, omitting `r.mode == modes::kCiv`. Guests are not notified of Host's planner pause, their orders are not held in `g_held`, and accumulated combat damage wipes their tanks on unpause.
2. **City building slots scramble on building death (`02:33:47`):** `reconcile_buildings` (`civ_guest.cpp:34-128`) and `guest_turrets` (`civ.cpp:2755-2761`) recreate buildings/turrets via `SnapToSlot`/`o_AddTurret` in arbitrary free slots instead of Host's exact slot indices/coords.
3. **Guest ship auto-sold/vanished on Host `new design` (`02:34:29`) & Military Guest able to pick unarmed Religious/Economic vehicle designs (`02:31:42`):** `h_VehicleRemove` (`civ.cpp:1538`) can emit `kCmdSellVehicle` during non-UI vehicle rebuilds/redesigns, and Guest design pickers lack city-specialty filtering (`civ_editors.cpp`).
4. **Vehicle cap mismatch (`5/4`, `8/7` on frame `03:24:35`):** `VehicleSlotsMax` (`0x00BF2110..0x00BF2231`) grants `+3` base slots when `civ+0x8A == 0 && purpose == primary_specialty_of_cPlayer (0x00BF1080)`. `h_SlotsLeft` (`civ.cpp:1514-1528`) only spoofs `civ+0x89`, not `civ+0x8A` or Host's `cPlayer` specialty, causing Host and Guest to compute different caps when their specialties differ.
5. **Nuked/captured city shows mixed old/new owner buildings (`[Vlaid18]` hall + `[DERMOGEN]` buildings on `03:24:35`):** `civ_guest.cpp:465-471` (`ChangeOwner`) never invalidates `g_bld_rekeyed` (`639`) or `civ_own_designs` for the captured city's buildings.
6. **Unfair starting capitals (tiny landlocked 2-vehicle city vs big coastal cities, `03:35:31`, `03:37:05`):** `civ_rivals_logic.h:77-143` (`select_base_nation`) ignores coastal/harbor access (`is_coastal`), and `civ_rivals.cpp:1980` filters by matching specialty BEFORE city size/coast, forcing Guests into tiny landlocked NPC towns even though `apply_city_specialty` can convert any large coastal city.

## Root cause
- `host_busy.cpp:153` missing `kCiv`; `civ_guest.cpp` slot/rekey handling; `civ.cpp:1514, 1538`; `civ_rivals.cpp:1980` & `civ_rivals_logic.h:77`.

## Fix
- Extended City Planner busy/pause detection to `modes::kCiv` (including Civ Rivals) in `mods/coop/host_busy.cpp` and held Guest commands in `mods/coop/civ.cpp` while Host's City Planner is open (`83de8e81`).
- Fixed building/turret slot scrambling via two-pass matching + `Layout_ClearObject` detach in `mods/coop/civ_guest.cpp` (`reconcile_buildings()`) and exact wall-slot placement (`find_free_turret_slot_near()` + `CivCity_PlaceTurretSlot` `0x00BE3AE0`) in `mods/coop/civ.cpp` (`3ec3e930`).
- Restricted `h_VehicleRemove` (`mods/coop/civ.cpp`) to explicit UI sells (`VehicleSell_WorldUI_Ret` `0x00CF5BBE` or planner drop), added specialty filtering in `mods/coop/civ_editors.cpp` (`rivals_owns_vehicle_specialty()`, `1c3a1842`), spoofed both `civ+0x89 = 1` and `civ+0x8A = 0` (`kCivIsSmall`) in `h_SlotsLeft` / `civ_rivals.cpp` for `+3` `VehicleSlotsMax` parity, invalidated `g_bld_rekeyed` & `own_designs_invalidate_city()` on capture (`mods/coop/civ_guest.cpp`, `civ_own_designs.cpp`), and prioritized `!is_small -> is_coastal -> top building_slots` before specialty in `select_base_nation()` (`mods/coop/civ_rivals_logic.h`, `civ_rivals.cpp`) (`3ec3e930`).
- Verification scope: New C++ unit tests in `tests/civ_rivals_tests.cpp` (`1c3a1842`, `3ec3e930`: `test_coastal_capital_and_air_unlock_guards`) and `tests/core_tests.cpp` (`bcf3f675`: `busy_model`) + `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `host_pause_civ`; `145728` `rivals_civ`, `rp_rivals_planners`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (host_pause_civ), out/lab/20261209-145728 (rivals_civ, rp_rivals_planners).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and Civ cluster audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
