---
id: BUG-2051
title: "UI: missing Civ/GA partner minimap blips, overlay/toast clipping over Comm/modals/GA screens, and F9 z-order drop on stage loads"
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: UI audit + binary census
role: Both
versions: 0.8.9.1
fixed_in: 0.8.9.1
branch: main
commits: a454c512 f13fbbbf
tests: coop_ui_status.py, coop_ui_modal_tribe.py, coop_civ_capture_credit.py, coop_adventure_shared.py
signature:
docs:
related: BUG-0155, BUG-0949, BUG-0985, BUG-1693, BUG-1885
---

## Report
Three cross-stage Shared HUD / Minimap / F9 UI rendering defects affected multiple stages:
1. Partner minimap blips (`pfind` in `find.cpp`) only worked in Creature and Tribe stages; Civilization (`cCivUI+0xF0`) and Galactic Adventures Play (`cScenarioUI+0x2E0`) minimaps showed no partner blips.
2. D3D9 overlays (partner labels, arrows, status box) and always-in-front UTFWin notification toasts leaked on top of Civ/Space Diplomacy Comm screens (`cCommManager::IsCommScreenActive`), GA Intro/Cutscenes/Victory/Defeat (`play_state != 3`), Pause menus, Planners, and F9.
3. If the F9 Co-op modal was open during a stage transition, newly constructed stage HUD windows could render in front of the F9 window, partially obscuring it.

## Root cause
1. `find.cpp`'s `minimap_now()` and `tick()` only handled `kModeCreature` and `kModeTribe`.
2. `coop.cpp` did not poll `cCommManager::IsCommScreenActive`, did not gate GA overlays on `adventure::play_state_now() == 3` or `cinematic_holds_labels()` for `kScenario`, and `notify::set_covered` only checked `guide || history`.
3. `coop_ui.cpp`'s `refresh()` never triggered `g_raise = true` when `g_mode` changed while `g_want_open` was true.

## Fix
Added `ui.minimap_civ_ga`, `ui.overlay_clip_screens`, and `ui.f9_stage_reraise` (`BUG-2051`, default `true`) in `mods/coop/find.cpp`, `mods/coop/coop.cpp`, and `mods/coop/coop_ui.cpp`:
- Extended `find.cpp` to resolve `cMinimap*` for `modes::kCiv` (`GameCiv_Get()+0xEC -> cCivUI+0xF0`, verified at `0xCE903B`) and `modes::kScenario` Play (`*cScenarioMode::ptr+0x6C -> cScenarioUI+0x2E0`, verified at `0xF115FA`), guarded with `skg::readable`.
- Polled `Simulator::cCommManager::IsCommScreenActive` in `coop.cpp` `menu_check_task`, folded `g_comm_active` and GA `play_state != 3` / `kScenario` cinematics into overlay/status-box suppression, and extended `notify::set_covered(...)` to `guide || history || coop_ui::is_open() || pm || comm_active || civ::planner_open()`.
- Tracked `s_last_mode` in `coop_ui.cpp` `refresh()` and raised the F9 window (`g_raise = true`) on stage transitions while open.
- Disable switches: `coop.fix ui.minimap_civ_ga off`, `coop.fix ui.overlay_clip_screens off`, `coop.fix ui.f9_stage_reraise off`.

## Verification
- Live `SPORE-lab` verification (lanes 2, 5, 7, 0 faults on Host & Guest): `coop_ui_status.py`, `coop_ui_modal_tribe.py`, `coop_civ_capture_credit.py`, `coop_rivals_civ.py`, and `coop_adventure_shared.py` all `RESULT: OK`.
- no-fail-run: cross-stage minimap/overlay/z-order gaps discovered by UI audit and verified in `SporeApp.exe`; legacy behavior preserved behind the three `COOP_FIX` switches.

## History
- 2026-12-22: opened and fixed (`ui.minimap_civ_ga`, `ui.overlay_clip_screens`, `ui.f9_stage_reraise`).
