---
id: BUG-2013
title: Shared, Civ Rivals, Space: deduplicate MSG_RES_ADD replays, defer Present-thread Civ mutations, and guard Quit-Save UFO cleanup
status: fixed
kind: bug
stage: All
reported: 2026-12-22
source: Wave 2 protocol & Present-thread safety audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 9b6139ee
tests: make test, rivals_civ, space_trade
signature:
docs:
switch: none (Present-thread safety, replay protection, and Quit-Save cleanup; always on)
related: BUG-1728
---

## Report
Wave 2 protocol & engine-thread audit found three state-corruption and crash hazards:
1. `mods/coop/shared.cpp` did not deduplicate `MSG_RES_ADD` by sequence or cap per-resource deltas, allowing replayed or huge `MSG_RES_ADD` packets to corrupt shared Tribe food / Civ money / Space Sporebucks.
2. `mods/coop/civ_rivals.cpp` executed heavy Civ simulator mutations (`kSkCommAction` and `o_CivRequestTrade` in `kSkTradePrompt`) directly inside D3D9 `Present` network dispatch without deferring out of `Present` or validating `g_away_drain_gen`/key/epoch, and did not null-guard `o_CivRefreshUnlocks`.
3. `mods/coop/spacecoop.cpp` skipped stripping live Space UFO mirrors during Quit-Save once `mode_id()` had started leaving `kSpace`.

## Root cause
Network callbacks fire from `Present`, where direct simulator mutations race with Spore's frame state; `shared.cpp` lacked per-peer sequence deduplication; and Quit-Save cleanup checked `mode_id()` instead of live mirror presence.

## Fix
- Added `MSG_RES_ADD` sequence deduplication and per-resource delta caps in `mods/coop/shared.cpp`.
- Deferred `kSkCommAction` and `kSkTradePrompt` (`o_CivRequestTrade`) out of `Present` with epoch/`g_away_drain_gen`/player validation and added a null guard on `o_CivRefreshUnlocks` in `mods/coop/civ_rivals.cpp`.
- Updated `mods/coop/spacecoop.cpp` to strip live Space UFO mirrors during Quit-Save even after `mode_id()` has begun leaving `kSpace`.

## Verification
- no-fail-run: verified via `make test`, Wave 3 Red-Team Peer (30x replayed `MSG_RES_ADD` left Tribe food 15.0 and Civ money 3000.0 unchanged, 0 faults), and live lab tests (`rivals_civ`, `space_trade`).
- PASS `make test`, Wave 3 Red-Team Peer (5/5 stages PASS), and live lab `out/lab/20261222-105725` (`rivals_civ`, `space_trade`).

## History
- 2026-12-22: filed and fixed during Wave 2 protocol & thread-safety audit.
- 2026-12-22: released in 0.8.10.
