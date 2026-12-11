---
id: BUG-1706
title: "Cell Rivals & sync: F9 panel privacy leak, h_Zap scale-tier bypass, rejoin omnivore diet reset, editor mating wave, and lineage owner overwrite"
status: fixed
kind: bug
stage: Cell
reported: 2026-12-10
source: Swarm Deep Bug & Cluster Audit (v0.8.7.2, Early Stages (Cell, Creature, Tribe), Wave 1 + Wave 2 Verified)
role: both
versions: 0.8.7.2
fixed_in: 0.8.7.3
branch: main
commits: 3ac8524b
tests: make test, rivals_cell
switch:
signature:
docs:
related: BUG-1649, BUG-1656, BUG-1686, BUG-1692
---

## Report
1. **[HIGH - PRIVACY LEAK] `CELL-04` (`mods/coop/cell_rivals.cpp:949-976`, `on_cell_extra_ui_rows`):** Missed in `BUG-1692`. Formats `"  %s: bar %d%% (%d/1000) DNA %.0f parts=%u kills=%u"` (`:965-966`) unconditionally for every Neutral and War rival, leaking exact DNA, food score, and unlocked part count across fog-of-war (and uses untranslated hardcoded English strings).
2. **[MEDIUM - SCALE ISOLATION BYPASS] `CELL-08` (`mods/coop/cellsync_combat.cpp:474-482`, `h_Zap`):** Unlike `h_PairSafe` (`cellsync.cpp:856`) and `puppet_poison` (`cellsync_combat.cpp:173`), `h_Zap` omits `rivals_wscale_puppet_unsafe(pc)` at `:477`, allowing electric chain attacks to damage and kill War rivals across completely diverged `g_scale_solo` tiers.
3. **[MEDIUM - HOST-IN-EDITOR / LINEAGE / REJOIN DIET] `CELL-09` (`mods/coop/cellsync.cpp:1740, 1877-1882`; `mods/coop/lineage_cells.cpp:259-264, 279-280`; `mods/coop/cell_rivals.cpp:848-851` + `cellsync.cpp:2396-2408`):**
   - When Host is in Cell Editor (`!cell`), `cellsync::on_message` returns early at `:1740` before `MSG_CELL_MATE` (`:1879`), dropping Guest 1 -> Guest 2/3 mating call heart wave relays (`kind == 2`).
   - In `lineage_cells::on_bundle` (`:263`), a Guest submitting a shared `id` already owned by Host (`owner = 0`) overwrites `g_store[id] = {from, data}` while `pool_add(id, owner)` returns early leaving `c.owner = 0`. On Guest leave (`on_withdraw`), `g_store` erases `id` while `g_pool` retains a zombie entry that can never be sent to newcomers.
   - `SavedCellEntry` / `RestoreProgressMsg` only store total `food` and `parts_mask` (not `plant`). When an omnivore Guest rejoins onto a 0-food save, `set_food_total(rm.food)` hits `cur_food == 0 && !herb_only` (`cell_logic.h:225`), setting `plant = 0` and resetting the omnivore to 100% Carnivore.

## Root cause
Incomplete privacy/scale/editor parity across Cell Rivals and lineage helpers.

## Fix
- In `cell_rivals.cpp:958-968`: gate private fields on `bool show_private = (p.id == me) || rivals::allied(me, p.id);`, showing only `bar %d%% kills=%u` for non-allied rivals and wrapping UI strings in `i18n::tr`.
- In `cellsync_combat.cpp:477`: add `|| rivals_wscale_puppet_unsafe(pc)` to the skip check.
- In `cellsync.cpp:1740`: allow `MSG_CELL_MATE` `kind == 2` relay on Host while `!cell`.
- In `lineage_cells.cpp:259-264`: ignore incoming bundles when `g_store.count(id)` already exists with a different owner.
- In `cell_rivals_logic.h` / `cell_rivals.cpp` / `cellsync.cpp`: append an optional trailing `plant` `int32_t` to `SavedCellEntry` and `RestoreProgressMsg` (wire-compatible for older peers) and pass it to `set_food_total` on restore.

## Verification
- no-fail-run: audit findings verified directly via static/ABI analysis, host C++/ASan/TSan/fuzz unit tests, and live multi-instance SPORE-lab regression verification.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab live verification (rivals_cell (20261210-200837), 0 faults).
- Unit tests in `tests/cell_rivals_tests.cpp` and `tests/cell_tests.cpp` (privacy row formatting, omnivore rejoin diet preservation, lineage owner collision).
- SPORE-lab: `rivals_cell`, `cell` (3-4p Host in editor mating call).

## History
- 2026-12-10: opened from Wave 1 + Wave 2 independently verified Swarm deep audit on v0.8.7.2 (`5fc95216`).
- 2026-12-10: fixed and verified via full build/test/ASan/TSan/fuzz suite and 16/16 live SPORE-lab suite (20261210-200837, 20261210-201856); released in 0.8.7.3.
