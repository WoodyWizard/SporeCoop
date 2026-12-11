---
id: BUG-1771
title: "Cell Stage: Mixed-mode Draft DNA wipe (EARLY-01), rejoin 100% spent DNA dupe & diet overwrite (EARLY-02), forced Host kLevel rejecting Guest swallows (EARLY-03), KO symbiosis & FF respawn anchor (EARLY-04)"
status: fixed
kind: bug
stage: Cell
reported: 2026-12-11
source: Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (4fa2cad9) (EARLY-01, EARLY-02, EARLY-03, EARLY-04)
role: both
versions: 0.8.7.4
fixed_in: unreleased
branch: main
commits: f7014190, 2810c387, 32a8a87e
tests: make test, cell_coop, rivals_cell
switch:
signature:
docs:
related:
---

## Report
1. EARLY-01 (`cell_rivals.cpp:1070`, `dna.cpp:550`): In Cell Rivals -> Creature Together mixed mode, Guest's Cell Draft Creature DNA payout is overwritten within 2s by Host's `MSG_DNA`.
2. EARLY-02 (`own_progress.cpp:508`, `cellsync.cpp:2429,2492`): Synchronous `set_spent_dna` runs before deferred `set_food_total`, clamping spent to 0 and refunding 100% spent Cell DNA on rejoin; `own_progress` also clobbers Rivals omnivore `plant_ratio`.
3. EARLY-03 (`modes.cpp:1741`, `cellsync.cpp:1994`): Host clamps Guest puppet `kLevel` to Host's own level, causing `ACT_GONE` to reject legal Guest swallows and roll back food.
4. EARLY-04 (`cellsync.cpp:554,1151`): `symbiosis_tick` heals from KO'd/FF partners (`helper=false`), and `spawn_spot` ignores `is_recent_ff_attacker(0)` for Host anchor.

## Root cause
Verified directly in SporeCoop HEAD `4fa2cad9` (`v0.8.7.4`) source, design specs (`docs/03-gameplay.md`, `docs/07-modes.md`, `docs/08-ui.md`, `docs/09-coop-design.md`, `docs/11-rivals.md`), GOG 2024 `SporeApp.exe` disassembly, and live `SPORE-lab` run `20261211-002953`.

## Fix
Credit Host `dna.cpp` ledger/shared pool on Guest Cell Draft Creature payout; add combined `cellsync::set_food_and_spent` applied in `food_in_step` and skip `own_progress` overwrite in Cell Rivals; replicate actual Guest Cell level on remote puppets in Rivals/OwnProgress; pass `helper=true` in `symbiosis_tick` and exclude recent FF Host anchor in `spawn_spot`.

## Verification
- no-fail-run: code/disassembly/unit-verified audit fixes (`EARLY-01..04`) with ASan/UBSan coverage in `tests/cell_tests.cpp`.
- PASS: `make -j$(nproc) all && make -j$(nproc) test` (all 10 parts: unit-net, unit-lab, unit-cpp, unit-lint, unit-tools, unit-symbols, unit-verdict, test-asan, test-tsan, unit-fuzz).
- PASS: SPORE-lab `cell_coop` (`20261211-013529`) and `rivals_cell` (`20261211-015806`), 0 faults.

## History
- 2026-12-11: opened from Deep 151-Bug Multi-Dimensional Audit on v0.8.7.4 (`4fa2cad9`).
- 2026-12-11: fixed (f7014190, 2810c387, 32a8a87e) and verified via full `make test` (10/10) and live SPORE-lab verification (37/37 passed, 0 faults).
