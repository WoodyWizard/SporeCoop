---
id: BUG-1793
title: "World, Save & Transitions: GA content key stale cache (GAW-06), world load overwrites Shared Adv Editor (GAW-13), guest slot false own-mark (GAW-14), wsync cross-world leak (GAW-15), history & species_line store corruption (GAW-16/17), Cell Rivals invisible respawn (GAW-18)"
status: fixed
kind: bug
stage: All
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (GAW-06, GAW-13, GAW-14, GAW-15, GAW-16, GAW-17, GAW-18)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: 2810c387
tests: make test, adv_editor, adventure_duo, rivals_cell, rivals_history, old_species, creations_rejoin
switch:
signature:
docs:
related:
---

## Report
1. GAW-06 (`modes.cpp:690`): `adventure_content_key()` returns stale cached key across Edit -> Test Play cycles.
2. GAW-13 (`world.cpp:2010,2093,3236`): world load does not defer when Guest is in Shared Adventure Editor (`kScenario` `sub==1`).
3. GAW-14 (`world.cpp:2306`): 1s `slot_tick` poll falsely marks co-op slot as own save if Guest leaves right after save.
4. GAW-15 (`wsync.cpp:1628,1827`): `kWorldChange` does not clear `g_guest`/`g_host`, leaking World A values/nests onto World B.
5. GAW-16 (`history.cpp:176-203`): missing `Feature::opened` and world-name check overwrites World B store with World A history.
6. GAW-17 (`species_line.cpp:635,667`): `g_offered` set while Host in Galaxy Menu never clears when save opens, wiping saved outfits/designs.
7. GAW-18 (`modes.cpp:1751`): Cell Rivals respawn leaves `opacity == 0.f` permanently invisible.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Invalidate `adventure_content_key()` cache in/after Edit Mode; defer world loads when `kScenario && adventure_sub_mode() == 1`; refresh `g_sw.base` on session end / `guest` flip; clear `g_guest`/`g_host` and set `g_force=true` on `kWorldChange`; add `Feature::opened` + world check in `history.cpp`; reset `g_offered` on store serial change in `species_line.cpp`; restore `opacity = 1.f` when `!PF_DEAD` in `modes::cell_drive`.

## Verification
- no-fail-run: code/unit-verified World/Modes/WSync/History/SpeciesLine/Cell opacity fixes (`GAW-06,13..18`) covered in `tests/history_rivals_tests.cpp` & `tests/species_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `adv_editor`, `adventure_duo`, `old_species`, `creations_rejoin` (`20261211-014143`), `rivals_history` (`20261211-014940`), `rivals_cell` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (2810c387) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
