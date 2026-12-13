---
id: BUG-1822
title: Cell Rivals: client cannot collect part fragments already unlocked by host because SpawnLoot and SoftBodyLod suppress type-6 tokens using host unlockedParts
status: fixed
kind: bug
stage: Cell
reported: 2026-12-13
source: GitHub #228 (2026-12-12, 0.8.8.2)
role: guest
versions: 0.8.8.2
fixed_in: 0.8.8.3
branch: main
commits: e7cb327b
tests: cell_rivals_tests, v0883_guards, rivals_cell, cell_part_token
signature:
docs:
related: BUG-1546
---

## Report
In Cell Rivals, once the host unlocked a cell part from a dropped fragment, connected guests could no longer obtain that part from the shared world because no further fragments of that part dropped or survived for them.

## Root cause
Observed in GOG 2024 (`dc04aee5`) Cell disassembly:
- Only the host simulates the shared Cell world's `SpawnLoot` (`0x00E771D0`) and `SoftBodyLod` (`0x00E78C00`).
- Both `SpawnLoot` (`0x00E772D8`) and `SoftBodyLod` (`0x00E78C57`) check `S->unlockedParts[unlockType]` (`[S + 0x34 + unlockType*4]`). Once the host unlocks part `k`, `SpawnLoot` skips spawning type-6 part tokens for `k` and `SoftBodyLod` immediately destroys any existing type-6 token for `k`.
- Additionally, if the host swam into a preserved fragment for a part the host already had, `ExecuteInteraction` kind `0x12` (`0x00E7B630`) would vacuum and destroy the fragment before the guest could collect it.

## Fix
- Added pure helper `cell_rivals_logic::peer_needed_parts_mask()` in `mods/coop/cell_rivals_logic.h` computing the bitmask of part slots unlocked by the host that at least one connected guest still lacks (conservatively treating unreported connected guests as needing all parts).
- Added `COOP_FIX("cell.rivals_peer_parts", "BUG-1822")` and `PeerPartsUnlockMaskScope` in `mods/coop/cell_rivals.cpp` / `mods/coop/cellsync_internal.h`.
- Wrapped `o_SpawnLoot` in `mods/coop/cellsync_tiles.cpp` and added a hook on `Simulator::Cell::SoftBodyLod` (`0x00E78C00`) in `mods/coop/cellsync_physics.cpp` / `mods/coop/cellsync.cpp` with `PeerPartsUnlockMaskScope` on the host in Cell Rivals (temporarily zeroing only peer-needed slots and restoring immediately).
- In `mods/coop/cellsync_combat.cpp` (`h_ExecInter`), downgraded host-avatar kind `0x12` (`CollectPartToken`) collisions on peer-needed type-6 fragments to contact push (`1`) so the host does not vacuum the guest's fragment.

## Verification
no-fail-run: host-already-unlocked peer fragment masking logic verified deterministically in ASan/UBSan host unit tests and live Cell Rivals + part token regression runs.
- Unit tests (`make test`): `tests/cell_rivals_tests.cpp` verifies `peer_needed_parts_mask` across partial guest unlocks, full convergence, unreported guests, and solo host.
- PASS `rivals_cell` (`out/lab/20261213-174422`), `cell_part_token` (`out/lab/20261213-174731`), and `v0883_guards` (`out/lab/20261213-175310`), 0 caught faults.

## History
- 2026-12-13: opened from GitHub #228 Cell Rivals gameplay report.
- 2026-12-13: fixed in `e7cb327b` (`0.8.8.3`), verified via unit tests and live SPORE-lab runs (`out/lab/20261213-174422`, `out/lab/20261213-174731`, `out/lab/20261213-175310`).
