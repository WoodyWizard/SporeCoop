---
id: BUG-2088
title: cell: fix 15 Cell Stage and Cell Rivals bugs from Pass 2 spore-decomp audit (AddFood OOB crash, poison/electric/proboscis/spike, Rivals rejoin & diet)
status: fixed
kind: crash
stage: Cell
reported: 2026-12-24
source: spore-decomp Pass 2 cross-audit (VA-P0-05, VA-P1-08..VA-P1-12, #316 P1 #6/#7/#10, VA-P2-03/#05/#06, #316 P2 #1/#4)
role: both
versions: 0.8.11
fixed_in: 0.8.12
branch: main
commits: b345f390 87f62418
tests: make test, make test-win, cell_coop, rivals_cell
signature: 0x00E7CE10
docs:
related: BUG-2053, BUG-2081
---

## Report
Pass 2 deep cross-auditing uncovered 15 confirmed Cell Stage and Cell Rivals bugs (including 1 P0 OOB crash):
- `VA-P0-05`: `food_drain` and deferred `food_in_step` lambdas invoked `o_AddFood` (`0x00E7CE10`) while `avatar() == nullptr` (`mAvatarCellIndex == 0`), indexing `mCells.At(0xFFFFFFFF)` (+60.4 MB OOB deref crash).
- `VA-P1-08`..`VA-P1-12`: Guest mirrors emitted local poison/electric clouds before `kAiLock` and `h_KillCell` sent `ACT_KILL` for non-player kills; global `cell_ff_damageable_on` let NPC electric cells zap puppets; `h_SoftLod` `mGoldenCell` guard was Host-only (hiding 2nd part token on Guests); proboscis (`11/12/13`) lacked `victim_is_puppet` downgrade in PvP; `FUN_00E63BF0` clamped partner/mate call waves to screen edge instead of world space.
- `#316 P1 #6/#7/#10`: `cCellSerializableData` overflow counters `S+0x24`/`S+0x28` polluted Guest diet cards; `cell_rivals` one-sided `saved->food > pm.food` allowed trailing Guests to clone Host's higher food/parts on rejoin; Host dropped Guest Cell Editor part-sale DNA refunds (`d < 0`).
- `VA-P2-03/#05/#06` & `#316 P2 #1/#4`: Guest `0x1B` Epic leak attachments, `sub_kind 0x15` `GetSpecialRes` / local downgrade, missing `S+0x69` (`mHasMatingCall`) on synced food >= 150, `h_KillCell` logging suicide instead of attacker puppet in Cell Timeline, and `kSubPvpKill` dropping Guest-vs-Guest poison kills while Host is in Editor or scale-diverged.

## Root cause
Missing `avatar()` null gates around `AddFoodPoints`, Host-only `mGoldenCell` & `kAiLock` guards, one-sided rejoin restore checks, unsigned spent-DNA clamping, and missing EP1 hooks for Spike (`h_Spike`), `sCreateLeakAttachment`, and `UpdateCallWave`.

## Fix
1. Gated `food_drain` and all `food_in_step` paths on `avatar() != nullptr` (`VA-P0-05`).
2. Added EP1-verified hooks for `h_Spike`, `h_CreateLeakAttachment`, and `h_UpdateCallWave`, extended `mGoldenCell` protection to Guests, added `victim_is_puppet` proboscis & `0x15` downgrades, gated Guest mirror combat clouds & `ACT_KILL`, synced `S+0x24`/`S+0x28` and `S+0x69`, allowed signed part-sale DNA refunds (`dna_own.h`, `cellsync.cpp`), fixed exact rejoin restore latch and plant-only tracking (`cell_rivals.cpp`, `87f62418`), fixed Cell Timeline killer attribution, and preserved Guest-vs-Guest `kSubPvpKill` during Host Editor/scale divergence.
3. Added comprehensive unit tests in `tests/cell_tests.cpp` and `tests/rivals_tests.cpp`.

## Verification
PASS: `make -j$(nproc)`, `make test` (all 10 suites), `make test-win`, `make release-dry`, and live multi-instance lab runs `cell_coop` & `rivals_cell` in `out/lab/20261224-151259` (0 faults, 0 hook errors).
no-fail-run: engine-internal Pass 2 audit fixes verified against retail EP1 disassembly, C++ unit/sanitizer suites, and live multi-instance Cell lab runs.

## History
- 2026-12-24: identified in Pass 2 spore-decomp audit and fixed in `b345f390` and `87f62418`.
- 2026-12-24: released in 0.8.12.
