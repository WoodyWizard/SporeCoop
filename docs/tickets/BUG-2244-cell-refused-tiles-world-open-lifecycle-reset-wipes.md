---
id: BUG-2244
title: Cell refused_tiles world-open lifecycle reset wipes RebuildLevel tiles before solo_refill_start
status: fixed
kind: bug
stage: Cell
reported: 2026-12-30
source: Full nightly live lab sweep (20261230-050716 own_cell_steady)
role: guest
versions: 0.8.15 (c4c41e0d)
fixed_in: 0.8.16
branch: fix/coop-815-integration
commits: adc981f7
tests: tests/cell_tests.cpp, own_cell_steady
switch: none (pool-bound RefusedTiles lifetime invariant; cell.solo_refill still governs refill enablement)
signature: "solo_refill=0/0 due=0 refused=0"
docs:
related: BUG-1408, BUG-1707
---

## Report
When a guest enters its own Cell world while connected to a host in another world (`own_cell_steady`, BUG-1408), `solo_refill` reports `solo_refill=0/0 due=0 refused=0` and the initial ~40 tiles created during `RebuildLevel` stay empty.

## Root cause
`mods/coop/cellsync_tiles.cpp` registered `LIFECYCLE_STATE("cell.refused_tiles", lifecycle::kSession | lifecycle::kWorld, ...)` to prevent generation-1 tile-pool ABA across worlds (BUG-1707). During Cell entry, Spore runs `RebuildLevel`'s `PopulateTiles` first (recording all ~40 refused tiles into `g_refused.idx`), and ~10 ms later `world: none -> Cell` fires `lifecycle::kWorld`, wiping `g_refused.idx` 1 ms before `solo_refill_start()` reads it.

## Fix
- Added `RefusedTiles::bind_pool(uintptr_t cur_pool)` in `mods/coop/cell_logic.h` so switching to a different `cCellGame*` (or leaving Cell with `0`) automatically clears stale tile indices (preserving BUG-1707 ABA safety).
- Changed `cell.refused_tiles` in `mods/coop/cellsync_tiles.cpp` to `lifecycle::kSession` (while `partner_tiles_reset(false)` continues clearing `g_refused` and `pool_id` on leaving Cell, and `h_PopTile` / `solo_refill_start_ex` / `solo_refill` call `g_refused.bind_pool((uintptr_t)G())`), so `world: none -> Cell` no longer wipes tiles recorded 10 ms earlier during `RebuildLevel`.
- Added unit tests in `tests/cell_tests.cpp` covering same-pool preservation, cross-pool reset, and leave-and-reenter at a reused address.

## Verification
- Pre-fix live FAIL: `out/lab/20261230-050716/own_cell_steady.log` (`BUG-1408: read 4 of 18: [0, 0, 0, 28]`, `solo_refill=0/0 due=0 refused=0`).
- Post-fix unit PASS: `build/host/asan-ubsan/cell_tests` (`cell_tests: all passed`).
- Post-fix live Wine PASS: `out/lab/20261230-144823/own_cell_steady.log` (`RESULT: OK` in 175 s, 0 faults, 0 unallowed log-gate findings).

## History
- 2026-12-30: Discovered and root-caused during full 1,270-test nightly sweep (`20261230-050716/own_cell_steady`).
- 2026-12-30: Fixed in `adc981f7` via `RefusedTiles::bind_pool` in `mods/coop/cell_logic.h` and `mods/coop/cellsync_tiles.cpp`.
- 2026-12-30: released in 0.8.16.
