---
id: BUG-1693
title: "HUD & Overlays: nametags/arrows bleed over black loading screens, 3D cutscenes, City Planner & Diplomacy modals, 6-15+ stacked Civ/Tribe unit nametags, Civ vehicle rail HUD overlap, and missing local stage tag"
status: open
kind: bug
stage: All
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 02:25:04, 03:03:48-03:47:00, 03:07:24, 03:09:48, 03:24:35, 03:35:24) + VOD Cluster Expander 2
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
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
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and VOD Cluster Expander 2 audit.
