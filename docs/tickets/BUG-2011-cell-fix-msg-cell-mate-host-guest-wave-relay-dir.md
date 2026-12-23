---
id: BUG-2011
title: Cell: fix MSG_CELL_MATE host->guest wave relay direction and harden EatChunk validation, meal replay dedup, and editor spend guards
status: fixed
kind: bug
stage: Cell
reported: 2026-12-22
source: Wave 2 wire decoder & protocol audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 2366168f
tests: make test, party_cell_ko, cell_spawn_slots
signature:
docs: docs/04-netcode.md
switch: none (protocol direction fix and anti-replay/validation guards)
related: BUG-1246, BUG-1249, BUG-1656
---

## Report
Wave 2 wire & Cell protocol audit uncovered four bugs in Cell stage messaging and validation:
1. `MSG_CELL_MATE` (id 72) was declared `Guest`/`Host` in `mods/coop/net/messages.def`, causing Host -> Guest kind-2 mating-call heart wave relays to be dropped at dispatch.
2. `EatChunk` (`type == 6`) in `mods/coop/cellsync.cpp` did not verify that the target was an edible resource/chunk or non-ally solid cell, nor reject `kInvuln`/locked/dead targets or clamp damage.
3. Same-frame duplicate/replayed `MSG_CELL_FOOD` meal sequences could apply food deltas multiple times, and negative own-editor spends or out-of-stage `MSG_CELL_FOOD` messages were not rejected.
4. Minor boundary/tile guards in `mods/coop/cellsync_tiles.cpp` and `mods/coop/cellsync_mate.cpp` needed hardening.

## Root cause
`messages.def` was not updated when kind-2 Host -> Guest mating wave relay was added to `MSG_CELL_MATE`, and Cell host handlers lacked per-guest `meal` sequence deduplication, `g_host_in_cell_session` gating, and strict `EatChunk` target checks.

## Fix
- Changed `MSG_CELL_MATE` in `mods/coop/net/messages.def` (and updated `messages.lock` + `docs/04-netcode.md`) to `Any` / `Both` so Host -> Guest kind-2 mating call heart waves are delivered.
- Hardened `mods/coop/cellsync.cpp`: validated `EatChunk` targets (edible/non-ally, not invulnerable/locked/dead, clamped damage), added per-guest `g_food_seen_meal` sequence deduplication, forbade negative editor spends (`m.spent >= 0 && m.spent < 10000`), and gated `spend_in` on `g_host_in_cell_session`.
- Tightened `mods/coop/cellsync_tiles.cpp` and `mods/coop/cellsync_mate.cpp`.

## Verification
- no-fail-run: verified via `tools/msg_manifest.py check`, `make test`, Wave 3 Red-Team Peer (`cell` 744/744 hostile packets, 0 faults), and live Cell lab tests (`party_cell_ko`, `cell_spawn_slots`).
- PASS `make test`, Wave 3 Red-Team (`cell`), and live Cell lab `out/lab/20261222-105725` (`party_cell_ko`, `cell_spawn_slots`).

## History
- 2026-12-22: filed and fixed during Wave 2 wire/Cell audit.
- 2026-12-22: released in 0.8.10.
