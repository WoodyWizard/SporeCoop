---
id: BUG-1693
title: "HUD & Overlays: nametags/arrows bleed over black loading screens, 3D cutscenes, City Planner & Diplomacy modals, 6-15+ stacked Civ/Tribe unit nametags, Civ vehicle rail HUD overlap, and missing local stage tag"
status: fixed
kind: bug
stage: All
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 02:25:04, 03:03:48-03:47:00, 03:07:24, 03:09:48, 03:24:35, 03:35:24) + VOD Cluster Expander 2
role: both
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: c51d194c, 2e1e876c
tests: ui, ui_privacy_i18n, civ_coop, tests/text_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1692, BUG-1694
---

## Report
Four overlay layering and clutter bugs verified on `main` (`0.8.6`) and confirmed on 720p VOD frames:
1. **Floating nametags & directional arrows render over pitch-black world-loading screens (`coop.cpp:1765-1770`, VOD `02:25:04`, `03:35:24`):** `on_overlay` checks only `g_mode == modes::kLoad` and ignores `(game_busy() & busy::kLoading)`, `world::load_queued()`, and `mode_switch_pending()`.
2. **Nametags, arrows & top-right HUD bleed over 3D cutscenes, City Planner, and Diplomacy modals (`coop.cpp:1560-1567, 1752-1770, 1860`, `find.cpp:448`, VOD `03:07:24`, `03:09:48`, `03:24:35`):** `on_overlay` never checks `civ::planner_open()` or `coop_ui::game_modal_up()`, and `cinematic_holds_labels()` requires `input_lock_now() > 0 || world::time_paused()` so non-paused 3D Civ cutscenes draw nametags right over the cutscene.
3. **6-15+ identical stacked `DERMOGEN` unit nametags (`coop.cpp:1518-1535` `draw_civ_tags`, `1465-1484` `draw_owner_tags`, VOD `03:03:48..03:47:00`):** Every vehicle/citizen emits an individual tag with zero screen-space clustering.
4. **Right-edge vanilla Civ vehicle icon rail overlaps Co-op HUD & toasts (`coop.cpp:1873`, `notify.cpp:213`, VOD `03:28:12-03:30:48`), and local player omits `[stage]` tag in top-right HUD (`coop.cpp:1893-1900`).**

## Root cause
- Incomplete overlay suppression gate in `coop.cpp:1752-1860`, missing screen-space tag clustering, missing Civ right-edge HUD/toast inset, and `p.id != g_sess.my_id()` exclusion at `coop.cpp:1896`.

## Fix
- Added a unified overlay/HUD suppression gate in `mods/coop/coop.cpp` (`on_overlay()`, `cinematic_holds_labels()`) covering `kLoad`, `busy::kLoading`, `world::load_queued()`, `mode_switch_pending()`, `civ::planner_open()`, `coop_ui::game_modal_up()`, and non-paused 3D cutscenes.
- Implemented 110 px screen-space unit tag clustering (`emit_clustered_unit_tags()`, max 3 clusters per owner, e.g. `"Name x6"`) for Civ vehicles and Tribe citizens in `mods/coop/coop.cpp` (`draw_civ_tags()`, `draw_owner_tags()`).
- Added 88 px right-edge Civ inset for HUD and toasts (`notify::set_right_inset()` in `mods/coop/notify.cpp` / `notify.h`, `coop.cpp`) to clear the vanilla Civ vehicle rail, and added `[stage]` tag to the local player's HUD line.
- Verification scope: `make test` + live SPORE-lab PASS (`out/lab/20261209-143934` `ui`, `civ_coop`; `144554` `ui_privacy_i18n`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (ui, civ_coop), out/lab/20261209-144554 (ui_privacy_i18n).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and VOD Cluster Expander 2 audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
