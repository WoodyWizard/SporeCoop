---
id: BUG-1707
title: "Cell lifecycle: unbounded g_meals.unacked / MSG_CELL_FOOD spam in Rivals/Own Progress and g_refused tile-pool ABA double-population"
status: open
kind: bug
stage: Cell
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in:
branch: main
commits:
tests:
switch:
signature:
docs:
related: BUG-1682, BUG-1699
---

## Report
1. **[MEDIUM - UNBOUNDED GROWTH / FOOD JUMP] `CELL-05` (`mods/coop/cellsync_host.cpp:51`, `mods/coop/cellsync_combat.cpp:59, 67-82`, `mods/coop/cellsync.cpp:2031-2034, 2084`):** When `own_progress::active() || rivals_active()` is true, Host never sends `MSG_CELL_FOOD` totals (`cellsync_host.cpp:51`), yet Guest `send_act()` (`:59`) and `flush_food()` (`:75`) still push into `g_meals.unacked` and transmit reliable `MSG_CELL_FOOD` packets that Host ignores (`cellsync.cpp:2010`). `g_meals.diff()` never runs and `g_meals` is never cleared on `kWorldChange`, so `g_meals.unacked` grows unbounded and causes an instant food jump if `own_progress` is later toggled off.
2. **[MEDIUM - TILE POOL ABA] `CELL-06` (`mods/coop/cellsync_tiles.cpp:36, 302-304, 320-359, 747-764`):** `static cell_logic::RefusedTiles g_refused` is never cleared in `partner_tiles_reset()`, `solo_refill_stop()`, `on_session_end()`, or any `LIFECYCLE_STATE`. When a Guest enters a fresh Cell world/session, the tile pool (`cCellGame+0x38`) restarts at generation 1 and reuses `(1 << 16) | slot` indices; `solo_refill()` sees those stale indices as alive and calls `h_PopTile(t, 0)` a second time on already-populated tiles, doubling local entity density.

## Root cause
Missing own-progress/Rivals gating on Guest food-ack tracking and missing `kSession | kWorld` lifecycle resets for `g_meals` and `g_refused`.

## Fix
- Skip `g_meals.sent()` accumulation (send `meal = 0`) and suppress `MSG_CELL_FOOD` emission in `flush_food()` when `own_progress::active() || rivals_active()`; reset `g_meals`, `g_food_ack`, `g_food_tx`, and `g_pend_food` on `kWorldChange`.
- Clear `g_refused.idx` and `g_refill_due` in `partner_tiles_reset()` and register `LIFECYCLE_STATE("cell.refused_tiles", lifecycle::kSession | lifecycle::kWorld, ...)`.

## Verification
- Unit tests in `tests/cell_tests.cpp` verifying `g_meals` stays empty under `own_progress`/Rivals and `g_refused` resets across worlds.
- SPORE-lab: `rivals_cell`, `cell` world reload.

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
