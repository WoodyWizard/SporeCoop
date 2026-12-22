---
id: BUG-2034
title: Eliminate unwanted global multiplayer pauses across City/Tribe/Colony Planners, Esc, P, Sporepedia, Diplomacy, tutorials, and Cell
status: fixed
kind: freeze
stage: All
reported: 2026-12-22
source: user audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: 5774ec28
tests: coop_no_mp_pause.py, coop_civ_planner.py, coop_civ_planner_build.py, coop_share_pause_guard.py, coop_rp_rivals_planners.py, core_tests.cpp
signature:
docs:
related: BUG-1086, BUG-1142, BUG-1175, BUG-1217, BUG-1577, BUG-1636, BUG-1690, BUG-1817, BUG-2033
---

## Report
Players repeatedly reported that opening a city (City Planner), village planner, diplomacy/comm screen, Sporepedia, Escape pause menu, pressing `P`, or triggering tutorials/modals paused gameplay for everyone in multiplayer sessions (both Host and Guests, across both Together and Rivals modes). Earlier work (`BUG-2033`) only debounced the City Planner feed toast while leaving the actual global pause intact.

## Root cause
Binary census of GOG 2024 `SporeApp.exe` (`dc04aee5`) and `mods/coop/` identified all 10 registered `Simulator::cGameTimeManager` pause reasons plus Cell Stage's independent `[cCellGame+0x515C]` (`Cell_SetPauseBit 0x00E53640`) and all mod-side pause forwarders:
1. `cCommunityEditor::Enter` (`0x00D0E170` -> `Pause(0x04BF38A6)` at `0x00D0E221`, shared by Tribe Village Planner, Civ City Planner, and Space Colony Planner) froze the Host's authoritative simulation; `host_busy.cpp:493-508` additionally paused all Civ Guests (`civ_planner_wait`), and `host_busy.cpp:180` misclassified Tribe Planner as `kWhySporepedia` (`civ::planner_open()` only cast `+0x40` to `cCity*`).
2. `host_busy.cpp` + `busy_model.h` (`BUG-1142`), `tribe.cpp` (`kHostPauseKind` kind 21), and `adventure.cpp` (`K_TIME_SYNC` `TIME_PAUSE` + `scenario_wait` double-pause) froze Guests whenever Host opened Esc (`0x04BF38A4`), `P` (`0x04BF38A8`), Sporepedia (`0x04BF38A6` @ `0x00E040E0`), tutorials (`0x064BEB65`), modals (`0x04BF38A9`), Comm Screen (`0x04D02E35`), Space Captain dialog (`0x07E9E4B7`), or Cell Esc/`P`.
3. `host_busy.cpp:196` (`r.saving`) only checked mod-triggered saves (`world::save_busy() || world::saved_box_up()`), missing manual `Ctrl+S` saves (`!world::save_may_start()`).
4. `cGameTimeManager::Resume` (`0x00B32360`) decrements signed `[tm+0x68]` refcounts without clamping at 0, and unpaused `cCommunityEditor` / `cCommManager` hold raw pointers (`mMovedObjects +0x118`, `+0xC0`, `+0xC8`, `mpCity +0x40`, `cCommEvent +0x20/+0x28`) that would crash if target buildings, turrets, cities, civs, empires, or Space UFOs were destroyed or changed owner while open.

## Fix
Added `core.no_mp_pause` (`BUG-2034`, default `true`) via portable `mods/coop/pause_guard.h` + runtime `mods/coop/pause_guard.cpp` (with `mods/coop/pause_guard_rt.h`):
- Single hook owner on `Simulator::cGameTimeManager::{Pause,Resume,Toggle}`, `GameTimeManager_ClearAllPauses`, `GlobalUI_HandleMessage`, `Cell_SetPauseBit`, `CommunityEditor_{Enter,Exit}`, `cCity_ShowSpecialtyBox`, `cCity::DestroyBuilding`, and `City_RemoveTurret` (routing `coop.pauses trace` in `debug.cpp` through `pause_guard` to avoid duplicate MinHook hooks).
- In active multiplayer sessions (`g_sess.connected() && core.no_mp_pause`), suppresses pauses for Esc/UI menus (`0x04BF38A4`), `P`/backtick/HUD pause (`0x04BF38A8` `Toggle` 0->1 only, always allowing 1->0 unpause), Sporepedia (`0x04BF38A6` in `GlobalUI_HandleMessage 0x539A4CE`), Tribe/Civ/Space Planners (`0x04BF38A6` in `CommunityEditor_Enter`), Diplomacy/Comm screens (`0x04D02E35`), tutorials (`0x064BEB65`), Space Captain dialogs (`0x07E9E4B7`), non-save modals (`0x04BF38A9`), whitelisted `0x04BF38A7` UI popups (`cCity_ShowSpecialtyBox` on Host and Guest, Civ Buy/Capture confirmation `0x4E52FDA`, Planner hints, GA Esc menu), and Cell `Cell_SetPauseBit` (`bit 1 & 2`). Single-player (`!g_sess.connected()`) remains 100% vanilla.
- NEVER suppresses engine-critical pauses: `SaveGame` / `SaveGame_MessageHandler` (`ScopedSaveGame`), stage entry/bake gates, real external Editor transitions (`SubmitEditorRequest`), Space planet transitions, Level Editor, or cinematics.
- Interleaving-safe `PauseTracker` tracks suppressed counts per reason ID and clamps `Resume` at 0 so signed refcounts never underflow to `-1` and concurrent real pauses (e.g. launching an external building editor from City Planner) are never swallowed or stranded.
- Live overlay crash-safety guards: before `DestroyInstance`, `Vehicle_Remove`, `cCity::DestroyBuilding`, `City_RemoveTurret`, or `cCity::ChangeOwner` mutates an edited community, building/turret, or `mMovedObjects`/`+0xC0`/`+0xC8` entry (outside `ScopedPlannerOp`), `pause_guard` cleanly calls `CommunityEditor_Exit(ed, 0, 1)` first; `pause_guard::tick()` also auto-closes `cCommunityEditor` / `cCommManager` (`CloseCommScreen`) if a Space UFO dies/leaves planet or a Civ/Space speaker civ/empire/city is eliminated or changes owner. Host `h_CityListener` also guards against stale specialty answers after enemy city recapture.
- Updated `host_busy.cpp` (disable Guest wait-freeze when `core.no_mp_pause` is on, classify Tribe Planner via `any_planner_open()`, cover manual `Ctrl+S` via `!world::save_may_start()`, preserve `BUG-1577` `local_ui_pause_why()` for Pause Menu share-save deferral), `tribe.cpp` (suppress legacy kind 21 pause while keeping kind 20 defeat), and `adventure.cpp` (stop broadcasting/applying `TIME_PAUSE` and fix GA double-pause).
- Disable switch: `coop.fix core.no_mp_pause off`.

## Verification
- Unit tests (`tests/core_tests.cpp` under ASan/UBSan): verifies single-player passthrough, all 10 pause reasons, SaveGame/leaving-stage overrides, Cell pause bits, and all 6 `PauseTracker` interleavings + underflow clamp.
- Live `SPORE-lab` verification (0 faults on Host & Guest across all 8 runs):
  - `coop_no_mp_pause.py --stage civ` (lane 2): Host City Planner (`paused=0`, `pauses=1`, `matched=1`), Host Esc (`paused=0`, `pauses=2`, `matched=2`), Host `P` (`paused=0`, `toggles=1`), Guest City Planner (`paused=0`, `pauses=1`, `matched=1`), `underflows=0`, `RESULT: OK`.
  - `coop_no_mp_pause.py --stage cell` (lane 3): Host Esc keeps Host `tile_passes` advancing (`640->848`, `cell=1`) and Guest cell swimming (`5.1 m`), `RESULT: OK`.
  - `coop_no_mp_pause.py --stage tribe` (lane 4): Host Esc & `P` keep both Host and Guest `paused=0`, `RESULT: OK`.
  - `coop_civ_planner.py` (lane 5), `coop_civ_planner_build.py` (lane 4), `coop_share_pause_guard.py` (lane 6), `coop_rp_rivals_planners.py` (lane 7), `coop_host_pause.py --stage tribe --host-save` (lane 3): all `RESULT: OK`, 0 faults.
- no-fail-run: previous behavior intentionally paused Host/Guests by design (`BUG-1142` / `BUG-1690` / `BUG-1817`), verified by legacy `SPORE_FIX_OFF=core.no_mp_pause` suite entries.

## History
- 2026-12-22: opened and implemented (`core.no_mp_pause`).
