---
id: BUG-2015
title: Rivals, Space, Civ, Adventure: persist creature.rivals, gate K_MERGE_FIX/trade replays/0xFFFE/K_PARTY_LIVES, and cap Civ build refunds
status: fixed
kind: bug
stage: Creature, Civ, Space, Adventure
reported: 2026-12-22
source: Wave 2 economy & authority audit
role: host,guest
versions: 0.8.9.1
fixed_in: 0.8.10
branch: main
commits: 9b6139ee
tests: make test, tests/adventure_tests.cpp, rivals_creature, space_trade, adventure_shared
signature:
docs:
switch: none (persistence and authoritative economy/anti-replay hardening; always on)
related: BUG-1724, BUG-1871
---

## Report
Wave 2 economy, persistence, and authority audit found seven exploitable or state-losing bugs across Creature Rivals, Space, Civ, and Galactic Adventures:
1. `creature_rivals.cpp` had no `store::add("creature.rivals", ...)` persistence (losing Creature Rivals progress/ownership on Save & Reload), allowed `Buy Influence` inside Creature Editor, and lacked `kSkChargeDna` sequence dedup and out-of-stage deferral.
2. `space_rivalry.cpp` allowed repeated/unsolicited `K_MERGE_FIX` money grants and invoked `add_money` directly from `Present`.
3. `space_trade.cpp` lacked trade-ID replay deduplication; `space_contracts.cpp` and `space_rivals.cpp` lacked per-peer validation/rate limits.
4. `civ_host.cpp` refunded up to `max_catalog` even when the failed building had a lower authoritative native cost or the city had 0 building slots.
5. `npc.cpp` accepted `0xFFFE` enemy-hit forwarding without verifying `adventure::is_leader_of` and active scenario stage (`coop.cpp` `peer_mode`), and `adventure.cpp` accepted `LIFE_RESPAWNED` even when the sender was not downed (allowing duplicate life drain).

## Root cause
Several economy and authority messages lacked one-time tokens, FIFO deduplication, or authoritative stage/role verification, and `creature_rivals` had never been wired to `store.cpp`.

## Fix
- Wired `store::add("creature.rivals", ...)` v1 persistence, added Creature Editor guard on `Buy Influence`, and added `kSkChargeDna` sequence deduplication + out-of-stage deferral in `mods/coop/creature_rivals.cpp`.
- Added one-time `g_merge_fix_pending` token and deferred `add_money` outside `Present` in `mods/coop/space_rivalry.cpp`; added 256-entry FIFO trade deduplication in `mods/coop/space_trade.cpp`; hardened `mods/coop/space_contracts.cpp` and `mods/coop/space_rivals.cpp`.
- Capped Civ build failure refunds to the exact authoritative native cost `g_build_fail_cost` (and `0` when the city has 0 building slots) in `mods/coop/civ_host.cpp`.
- Added `adventure::is_leader_of` + `peer_mode` validation for `0xFFFE` forwarding in `mods/coop/npc.cpp`, `mods/coop/coop.cpp`, and `mods/coop/adventure.h`, and gated `LIFE_RESPAWNED` on the sender being downed in `mods/coop/adventure.cpp` + unit test in `tests/adventure_tests.cpp`.

## Verification
- no-fail-run: verified via `make test` (`adventure_tests`, `rivals_tests`), Wave 3 Red-Team Peer (0 faults, 0 economy corruption across all 5 stages), and live lab tests (`rivals_creature`, `space_trade`, `adventure_shared`).
- PASS `make test`, Wave 3 Red-Team Peer (5/5 stages PASS), and live lab `out/lab/20261222-105725` (`rivals_creature`, `space_trade`, `adventure_shared`) and `out/lab/20261222-111122` (`rivals_creature`).

## History
- 2026-12-22: filed and fixed during Wave 2 economy & authority audit.
- 2026-12-22: released in 0.8.10.
