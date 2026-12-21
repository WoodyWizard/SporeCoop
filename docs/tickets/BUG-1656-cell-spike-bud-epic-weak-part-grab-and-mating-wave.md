---
id: BUG-1656
title: "Cell: ExecuteInteraction kinds 0x06 (spike bud), 0x14 (epic weak part), 0x15 (special grab), and mating call wave unhooked"
status: fixed
kind: desync
stage: Cell
reported: 2026-12-09
source: Pass 3 exhaustive unhooked-actions census of Simulator::Cell::ExecuteInteraction (0x00E7E7F0) and 0x00E76320
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: f5fb69af, 9331a44f
tests: cell_coop, rivals_cell, tests/cell_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1649
---

## Report
Four Cell Stage player interactions in `SporeApp.exe` are unhooked in `mods/coop/cellsync_combat.cpp` and `cellsync_mate.cpp`:
1. **`ExecuteInteraction` kind `0x06` (`0x00E777A0` -> `0x00E76AF0`):** Spike piercing a giant plant, egg, or cyst spawns a new attached food/bud cell (`CreateCellObject` of `res+0xCC`), bypassing `DamageCell`/`KillCell`/`DestroyCell`/`EatFood`. On Guests, this creates an orphan local bud not tracked in `g_host_of`, while Host and Guest 2 never see the bud or food.
2. **`ExecuteInteraction` kind `0x14` (`0x00E732D0` -> `0x00E730D0`):** Spike or Proboscis piercing an epic/mega cell's weak part (`0xB`) mutates only the Guest's local mirror and never notifies Host or Guest 2.
3. **`ExecuteInteraction` kind `0x15` (`0x00E73140` -> `0x00E6A090`):** Jaw grabbing a special cell mutates only the Guest's local mirror and bypasses `DamageCell`/`Bite`/`KillCell`/`DestroyCell`.
4. **Mating call acoustic heart wave (`0x00E76320` -> `0x00E760F0`):** `cellsync_mate.cpp` syncs the mate cell copy, but the call's visual heart wave and audio pulse are local-only.

## Root cause
- `h_ExecInter` (`mods/coop/cellsync_combat.cpp:1098`) only guards KO swallows and PvP puppet contacts and does not relay kinds `0x06`, `0x14`, or `0x15` to Host.
- `0x00E76320` / `0x00E760F0` is not hooked to mirror the call wave FX on partner puppets.

## Fix
- Added symbols `Simulator::Cell::PlayAnimation` (`0x00E6D200`), `Cell_SpikeBud` (`0x00E777A0`), `Cell_EpicWeakPart` (`0x00E732D0`), `Cell_SpecialGrab` (`0x00E73140`), and `Cell_MatingCall` (`0x00E760F0`) in `data/symbols/overrides_dc04aee5.sym`.
- Relayed Guest `ExecuteInteraction` kinds `0x06` (spike bud), `0x14` (epic weak part), and `0x15` (special grab) from `h_ExecInter` (`mods/coop/cellsync_combat.cpp`) via `send_cell_interact()` / `mate_in(kind == 3)` (`mods/coop/cellsync_mate.cpp`) to execute authoritatively on Host.
- Hooked `Cell_MatingCall` (`h_CellMatingCall` in `mods/coop/cellsync.cpp`) and added `mate_send_call_wave()` / `play_partner_call_wave()` (`mate_in(kind == 2)` in `mods/coop/cellsync_mate.cpp`) to mirror the mating call heart wave on partner puppets.
- Verification scope: `make test` + broad live SPORE-lab PASS (`out/lab/20261209-144554` `cell_coop`; `150122` `rivals_cell`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-144554 (cell_coop), out/lab/20261209-150122 (rivals_cell).

## History
- 2026-12-09: opened from Pass 3 exhaustive unhooked-actions census.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
