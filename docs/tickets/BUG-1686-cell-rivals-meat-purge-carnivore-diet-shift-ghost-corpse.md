---
id: BUG-1686
title: "Cell Rivals: stray purge deletes Guest meat loot, hardcoded o_AddFood(diff, false) shifts plant eaters to Carnivore, cell body revert, dead puppet ghost, and infinite food bite"
status: fixed
kind: desync
stage: Cell
reported: 2026-12-09
source: YouTube VOD (-xqGYWL9n-Q 01:00:24, 01:09:10, 01:09:50, 01:10:29, 01:12:19, 01:19:31, 01:19:55) + cellsync audit
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: f5fb69af, 9331a44f, bcf3f675, f9f4b22c
tests: cell_coop, rivals_cell, cell_rivals_wscale_fault, tests/cell_tests.cpp, tests/cell_rivals_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1649, BUG-1682
---

## Report
Five verified Cell Stage Guest/Rivals bugs from YouTube VOD `-xqGYWL9n-Q`:
1. **Killed NPCs drop ZERO meat for Guest (`01:09:10`, `01:10:29`) + giant Host-tier meat gives 0 DNA (`01:12:19`):** `cellsync_combat.cpp:1008-1010` allows local loot in Rivals, but stray purge (`cellsync_guest.cpp:430-436`) deletes all local cells outside `g_host_of`/`mate`/`g_tut_loot` on the very next `MSG_CELL_STATE` packet! Meanwhile `cellsync_guest.cpp:283` only switches to `g_scale_solo` above `3.5x` divergence, leaving lagging Guests swimming in Host's oversized tier where late-eaten mirrored food triggers `kSubFoodRollback`.
2. **Diet / consequence bar shifts toward Carnivore when eating plants (`01:09:50`):** Three places hardcode `plant = false` (`meat`) in `o_AddFood(diff, false)`: `cellsync.cpp:1954` (`MSG_CELL_FOOD`), `cellsync.cpp:2298` (`set_food_total`, used by `cell_rivals.cpp` & `own_progress.cpp`), and `cell_rivals.cpp:770` (`kSubFoodRollback`). Every food sync or rollback pushes the player's diet axis toward Carnivore!
3. **Evolved Guest cell (`Бобёль`) reverts / wrong cell shown (`01:00:24`):** On Cell Editor exit or respawn (`creations.cpp:3488-3495`), Spore reverts `cell_key()` to Host's cell if `species_line` / local creation cache races with `MSG_CELL_STATE`.
4. **Dead Guest 2 puppet corpse ghost on Guest 1 (`01:19:55`):** `modes::cell_is_puppet(c)` is excluded from `cellsync_guest.cpp:430` stray purge and death cleanup, leaving a dead puppet corpse lying in front of Guest 1 while Guest 2 is alive elsewhere.
5. **Infinite eating of a single food chunk (`01:19:31`):** `EatChunkA/B` (`cellsync_combat.cpp:672`) runs locally on a mirrored food chunk without a local tombstone/cooldown while waiting for Host removal.

## Root cause
- Missing `g_rivals_local_loot` protection in `cellsync_guest.cpp:430`, hardcoded `plant = false` in `o_AddFood` sync paths, high `3.5x` scale-solo threshold, missing dead-puppet cleanup, and missing local eat tombstone.

## Fix
- Protected Guest local Rivals meat loot from stray purge via TTL map `g_rivals_local_loot` (`note_rivals_local_loot()` in `mods/coop/cellsync_guest.cpp`, `cellsync_tiles.cpp`), tightened `scale_diverged` threshold to `>2.2x / <0.45x` (`mods/coop/cell_rivals_logic.h`), cleaned up orphaned dead puppet corpses (`modes::cell_forget_one()`, clearing stale dead/dying flags in `cell_drive()` in `mods/coop/modes.cpp` & `cellsync_guest.cpp`), and added `g_chunk_cd` / `g_chunk_killed` tombstones to stop infinite chunk biting (`mods/coop/cellsync.cpp`, `cellsync_combat.cpp`, `f5fb69af`).
- Preserved the plant/meat diet axis on food sync/restore/rollback via `preserve_plant_food()` (`mods/coop/cell_logic.h`, `cellsync.cpp`) and `FoodRollbackMsg::plant` (`mods/coop/cell_rivals_logic.h`, `cell_rivals.cpp`, `f5fb69af`).
- Adopted newly evolved Guest cell models on Cell Editor exit in `apply_own_cell()` (`mods/coop/creations.cpp`, `bcf3f675`).
- Verification scope: New C++ unit tests in `tests/cell_tests.cpp` and `tests/cell_rivals_tests.cpp` (`f5fb69af`: `preserve_plant_food`, 2.2x/0.45x divergence, `FoodRollbackMsg::plant`) + `make test` + live SPORE-lab PASS (`out/lab/20261209-144554` `cell_coop`, `cell_rivals_wscale_fault`; `150122` `rivals_cell`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (cell_coop, cell_rivals_wscale_fault), out/lab/20261209-150122 (rivals_cell).

## History
- 2026-12-09: opened from YouTube VOD `-xqGYWL9n-Q` and Cell cluster audit.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
