---
id: BUG-1649
title: "Cell: missing mate protection for Host's mate and Guest 2 -> Guest 1 mate, plus Rivals poison/meat loss when Host diverges"
status: open
kind: bug
stage: Cell
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of cellsync.cpp, cellsync_mate.cpp, cellsync_host.cpp, cellsync_combat.cpp, cell_rivals.cpp
role: both
versions: 0.8.6
fixed_in:
branch:
commits:
tests:
switch:
signature:
docs:
related: BUG-1432, BUG-1568
---

## Report
1. **Guest 2 can bite Guest 1's mate copy for infinite food (Together & Rivals):** Host cannot touch Guest 1's mate copy, but Guest 2 collides with Guest 1's mate mirror, repeatedly chunk-eats it for free food/DNA, while Host refuses `MSG_CELL_HIT` so the mate never dies.
2. **Guest can kill or swallow Host's own mate (`mate_idx()`):** While Host is blocked from hurting a Guest's mate copy, a Guest can kill Host's own mate via `MSG_CELL_HIT` (`t == 6`) or delete it via `MSG_CELL_EAT` (`ACT_GONE`).
3. **Cell Rivals poison clouds & PvP kill meat drops lost for Guest 1 <-> Guest 2 when Host is in Editor or 2+ tiers behind:** When Guest 1 and Guest 2 fight at War in the same tier while Host is in Cell Editor or diverged >3.5x in `world_scale` (`g_solo`), neither Guest sees or takes damage from the other's poison clouds, and killing the rival drops 0 meat chunks.

## Root cause
1. `mods/coop/cellsync_mate.cpp:83-95` (`mate_copy_cell`, `mate_copy_refuse`) returns `false` on Guests (`!is_host()`), and `cellsync_host.cpp:133-139` sends Guest 1's mate copy to Guest 2 in `MSG_CELL_STATE` as an ordinary mirror cell without a mate flag.
2. `mate_copy_refuse(c)` only checks `g_copies` (guests' mate copies) and never checks Host's own `mate_idx()` (`G+0x51D4`); neither `cellsync.cpp:1723` (`MSG_CELL_HIT`) nor `cellsync.cpp:1829` (`MSG_CELL_EAT`) guards `idx == mate_idx()`.
3. `mods/coop/cellsync_combat.cpp:155-179` (`puppet_poison`) and `mods/coop/cell_rivals.cpp:302-331` (`drop_rival_meat`) run exclusively on Host (`if (!is_host() || !in_cell()) return;`) and distribute via `MSG_CELL_STATE`, which Guests drop while `g_solo` is active (`cellsync.cpp:1790`).

## Fix
Pending.

## Verification
Pending.

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Cell audits.
