---
id: BUG-1664
title: "Civ: superweapon SW 5/8 global launch hooks, all 12 SW visual FX, SW 1/2 hostility 0x05776D99, and City Planner ornaments/walls/anthem"
status: fixed
kind: desync
stage: Civ
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of 0x00BE5D30, 0x00BDC4A0, 0x00BE4550, civ_shots.cpp, 0x00D130D0
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: fe447ca2, ef65d895
tests: civ_coop, rivals_civ, rivals_civ_spec_sw, tests/civ_tests.cpp, tests/civ_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1639, BUG-1640, BUG-1602
---

## Report
1. **Superweapons `0..11` (`0x00BF8BB0` -> `0x00BE5D30`) gaps:**
   - `h_LaunchGlobalSW` (`civ_rivals.cpp:1689, 3363`) only hooks SW 2 (`0x00BE4300` Military ICBM), not SW 5 (`0x00BDC4A0` Religious Fanatical Frenzy) or SW 8 (`0x00BE4550` Economic Global Merger), leaving NPC-launched SW 5/8 unblocked at launch in Rivals.
   - **Visual FX are never synced to Guests for ANY of the 12 superweapons:** `civ_shots.cpp:229-250` (`fire_observed`) only observes `cToolManager::FireTool` calls where `owner` is a tracked vehicle or turret (`0x0436F342`), ignoring `cCity` (`city+0x34`) and Swarm effects (`0xB332DE96`, `0xBBC37988`). Guests never see beams, bombs, blasts, or holograms.
   - Gadget Bomb (SW 1) and ICBM (SW 2) emit planet-wide hostility `ApplyRelationship(..., 0x05776D99, 1.0)`, which is not listed in `is_native_civ_war_event` (`civ_rivals_logic.h:1165`).
2. **City Planner ornaments (`0x4D863C8B` -> `0x00BE1FD0`), city wall style (`0x2B885DF4` -> `0x00BE7090`), and anthem composer (`0x44EF2B8` -> `0x00E9FFF0`/`0x00EA0E80`):** Completely unhooked; `PlannerSnap` only diffs buildings and turrets.

## Root cause
- `civ_rivals.cpp:1689` hooks only `0x00BE4300`.
- `civ_shots.cpp:229-250` filters out `cCity` owners.
- `civ_rivals_logic.h:1165` omits `0x05776D99`.
- `PlannerSnap` (`civ.cpp:926-1132`) omits ornaments (`+0x308`), city wall styles, and anthem changes.

## Fix
- Hooked `SporeCoop::City_LaunchFanaticalFrenzy` (`0x00BDC4A0`) and `City_LaunchGlobalMerger` (`0x00BE4550`) via shared `block_global_sw_launch()` in `mods/coop/civ_rivals.cpp`, and added superweapon hostility `0x05776D99u` to `is_native_civ_war_event()` in `mods/coop/civ_rivals_logic.h` (`1c3a1842`).
- Hooked `SporeCoop::City_LaunchSuperweapon` (`0x00BE5D30`, `sw_fx_init()` / `h_LaunchSuperweapon`) in `mods/coop/civ_shots.cpp` to broadcast all 12 superweapon visual FX over `kSwFxChunk = 0xF7` (`guest_sw_fx()`), guarding `b_damage` / `h_TTakeDamage` / `h_VTakeDamage` with `g_in_guest_sw_fx` so replayed visuals deal zero local damage.
- Added City Planner ornament (`cCity+0x308`, `City_AddOrnament`, `City_PlaceInLayout`, `cOrnament_SetModel`) and wall-style (`0x2B885DF4` in `civ_editors.cpp`, `City_RebuildWalls`) sync via `PlannerSyncMsg` optional `kPlannerOrnMagic` (`"ORN1"`) tail and periodic `kOrnamentChunk = 0xF6` in `mods/coop/civ.cpp` and `mods/coop/civ_rivals_logic.h` (Anthem sync completed in `bcf3f675` / `BUG-1672`).
- Verification scope: New C++ unit assertions in `tests/civ_rivals_tests.cpp` (`1c3a1842`, `fe447ca2`: `test_planner_ornaments_and_stance_loco`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `civ_coop`; `144554` `rivals_civ_spec_sw`; `145728` `rivals_civ`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (civ_coop), out/lab/20261209-144554 (rivals_civ_spec_sw), out/lab/20261209-145728 (rivals_civ).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
