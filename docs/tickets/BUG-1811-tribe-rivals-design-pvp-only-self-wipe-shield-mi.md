---
id: BUG-1811
title: "Tribe Rivals design: PvP-only self-wipe shield, min-NPC win & fair tie-break, allied NPC Influence cap, food raid cooldown, and Protect conquest defense"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-10, GD-12, GD-32, GD-33, GD-57)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, rivals_tribe, rivals_tribe_wipe, rivals_core
signature:
docs:
related:
---

## Report
Five Tribe Rivals design flaws audited on v0.8.8.1:
1. GD-10: Wipe protection shield fired on self-wipes/NPC wipes with unlimited 300 s duration and reset chief KO state.
2. GD-12 / GD-43: Stage win lacked a minimum NPC floor, miscounted non-conquered tribes, used biased player-index tie-breaking, and omitted Tribe NPC Chronicle points.
3. GD-32: Repeated NPC interactions farmed unlimited Influence even on already-allied tribes.
4. GD-33: Single-unit drive-by hits triggered repeated food raids without cooldown.
5. GD-57: Protect on an allied NPC tribe provided no conquest defense or ally alert.

## Root cause
Verified across mods/coop/tribe_rivals.cpp, mods/coop/tribe_rivals_logic.h, and mods/coop/tribe.cpp: wipe shield did not check PvP attacker or decay duration, win evaluation lacked min-NPC floor and tie-break parity, and NPC Influence/raids lacked limiters.

## Fix
Implemented all five Tribe Rivals fixes:
- GD-10: PvP-only wipe shield with diminishing returns (300 -> 120 -> 60 -> 0 s), broken on NPC conquest, without self-wipe chief KO reset.
- GD-12 / GD-43: Minimum NPC floor, conquered-only free_npc count, fair tie-breaker, and +15 Tribe NPC ally/conquer Chronicle points.
- GD-32: NpcInfluenceLimiter (60 s window / 30 Influence cap, 0 on already-allied NPCs).
- GD-33: 20 s food raid cooldown requiring >=2 attackers or a kill.
- GD-57: 50% damage reduction and ally alert when a Protected NPC tribe is attacked.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-10, GD-12, GD-32, GD-33, GD-43, GD-57) verified via unit tests and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab rivals_tribe, rivals_tribe_wipe (out/lab/20261211-193500) and rivals_core (out/lab/20261211-195738, verifying +15 tribe allied Chronicle points), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
