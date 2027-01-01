---
id: BUG-2254
title: Missing Cell spawn invulnerability on respawn/teleport and combat hooks ignoring kInvuln
status: fixed
kind: bug
stage: Cell
reported: 2026-12-31
source: YouTube playthrough audit (yZVymRQZivs)
role: both
versions: 0.8.16
fixed_in: 0.8.17
branch: fix-0817-cell
commits: fc943fab
tests: tests/cell_tests.cpp
switch: cell.spawn_invuln
signature: "instant death on Cell hatch/respawn or join_after_load teleport"
docs:
related: BUG-0237, BUG-0352, BUG-0792
---

## Report
Players in Cell stage (especially Guests hatching after vanilla `RebuildLevel` respawn or teleporting to Host via `join_after_load()`) could be instantly bitten, chunk-eaten, broken, swallowed, or zapped by predators waiting directly on the spawn spot (W1A-27).

## Root cause
1. `g_invuln_until` (`kInvuln = 1`) was only granted on Symbiosis KO revive/timeout, never on fresh live `avatar_idx()` after `RebuildLevel` respawn or after `join_after_load()` / `join_partner()` teleports.
2. `h_Destroy` in `mods/coop/cellsync_combat.cpp` blocks native hatch-zone clearing (`0xE78B20`) on Host mirrors to preserve pool authority, leaving hostile mirrors right on top of the hatching Guest cell.
3. `chunk` (`EatChunkA`/`EatChunkB`), `h_Break`, `h_Swallow`, `h_Zap`, `h_ExecInter` (predator swallow/proboscis), and `avatar_can_take_hit` did not enforce `kInvuln (+0x111)` / `g_invuln_until` for `victim == avatar()`.
4. `spawn_spot_named` always placed players at a fixed slot offset around the anchor without checking for adjacent predators or poison clouds.

## Fix
- Added `cell_logic::kSpawnInvulnSec` (3.0 s), `spawn_invuln_active`, and 8-angle `pick_safe_spawn_offset` (maximizing distance to nearest hostile/carnivore/poison cell while preserving 3-4p peer slot spacing) in `mods/coop/cell_logic.h`.
- Registered `COOP_FIX("cell.spawn_invuln", "BUG-2254", ...)` in `mods/coop/cellsync.cpp`, granted 3.0 s `kInvuln` whenever `avatar_idx()` transitions to a fresh live cell in `symbiosis_tick`, in `join_partner()`, and in `join_after_load()` (`mods/coop/cellsync_guest.cpp`) on both fresh avatar detection and teleport-to-Host.
- Enforced `avatar_invulnerable` across `avatar_can_take_hit`, `h_DamageCell`, `chunk`, `h_Break`, `h_Swallow`, `h_ExecInter`, and `h_Zap` (preserving normal NPC-vs-NPC and player-vs-NPC combat) in `mods/coop/cellsync_combat.cpp`.
- Updated `spawn_spot_named` in `mods/coop/cellsync.cpp` to sample 8 angles around the anchor via `safe_spawn_point` / `pick_safe_spawn_offset`.
- Added unit tests in `tests/cell_tests.cpp`.

## Verification
- no-fail-run: live Wine lab run deferred to lead agent post-merge; unit tests verify OFF-path failure (`spawn_invuln_active(..., false)` ignores timer, `pick_safe_spawn_offset(..., false)` spawns directly on predator) and ON-path PASS.
- Unit PASS: `cell_tests` under ASan/UBSan (`make test`).

## History
- 2026-12-31: opened from playthrough audit (W1A-27).
- 2026-12-31: fixed in `fc943fab` on branch `fix-0817-cell`.
- 2026-12-31: released in 0.8.17.
