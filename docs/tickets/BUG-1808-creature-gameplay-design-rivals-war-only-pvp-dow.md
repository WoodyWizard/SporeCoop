---
id: BUG-1808
title: "Creature gameplay design: Rivals War-only PvP, downed aggro/CD loop/rescue cap, packmate difficulty scaling, out-of-combat heal, and Summon Flock"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-02, GD-07, GD-25, GD-26, GD-52)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53
tests: make test, creature, creature_revive, rivals_creature
signature:
docs:
related:
---

## Report
Five Creature combat and co-op teamplay design flaws audited on v0.8.8.1:
1. GD-02: Creature Rivals allowed PvP/hostility outside War status.
2. GD-07: Downed creatures retained NPC aggro, ticked revive cooldown while downed, bypassed pack_rescue cross-cooldown, reset cooldown on disconnect, and dropped death fees while Host was in Editor.
3. GD-25: Packmates bypassed party_difficulty scaling, teamplay ran outside Creature stage, and pack_heal ticked during active combat.
4. GD-26: Revive/rescue had no partner distance cap, shared-pool death fees were uncapped, and DNA debt could stall the own_progress bar.
5. GD-52: Summon Flock gave no feedback when overlapping an active summon.

## Root cause
Verified across mods/coop/revive.cpp, mods/coop/teamplay.cpp, mods/coop/npc.cpp, mods/coop/creature_rivals.cpp, and mods/coop/party_difficulty.cpp: downed state did not exclude aggro or pause CD, revive cooldown lived only in volatile session memory, and teamplay lacked combat/stage/range guards.

## Fix
Implemented all five Creature combat/teamplay fixes:
- GD-02: Enforced War-only PvP and hostility checks in Creature Rivals.
- GD-07: Excluded downed creatures from NPC aggro, paused 90 s revive CD while downed, cross-triggered pack_rescue, persisted CD across reconnects, and deferred death fees when Host is in Editor.
- GD-25: Applied party_difficulty scaling to packmates, guarded teamplay with in_creature(), and added 5 s out-of-combat gate to pack_heal.
- GD-26: Added 60 m rescue partner cap, 25 DNA shared-pool cap, and prevented DNA debt from blocking own_progress evolution bars.
- GD-52: Added Summon Flock overlap user notice.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-02, GD-07, GD-25, GD-26, GD-52) verified via portable unit tests and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab creature, creature_revive (out/lab/20261211-193500) and rivals_creature (out/lab/20261211-195738), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
