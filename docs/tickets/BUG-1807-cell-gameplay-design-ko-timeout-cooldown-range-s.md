---
id: BUG-1807
title: "Cell gameplay design: KO timeout cooldown/range, symmetric Rivals PvP scale guard, meat-farm CD, combat regen gate, and Host DNA parity"
status: fixed
kind: bug
stage: Cell
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-04, GD-05, GD-24, GD-25, GD-53)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, cell_coop, rivals_cell
signature:
docs:
related:
---

## Report
Five Cell stage gameplay and game-design flaws audited on v0.8.8.1:
1. GD-04: Cell knockout timeout respawn had no cooldown, respawned at full HP, and had no distance cap on partner rescue.
2. GD-05: Cell Rivals PvP lacked a symmetric 1-tier growth-scale guard so oversized cells could one-shot smaller rivals without HUD feedback.
3. GD-24: Repeated PvP kills dropped unlimited physical meat chunks (farming loop) and duplicated shared-pool DNA on simultaneous pickups.
4. GD-25: Partner proximity regeneration ticked continuously in active combat with an oversized radius.
5. GD-53: Losing Host food adjustments could wipe earned DNA instead of preserving DNA parity.

## Root cause
Verified across mods/coop/cellsync*.cpp, mods/coop/cell_rivals.cpp, and mods/coop/cell_rivals_logic.h on v0.8.8.1 (fe1af7a4): KO respawn omitted cooldown/HP/distance caps, Rivals hit paths lacked symmetric tier comparison, meat drops had no per-victim diminishing limiter, and symbiosis regeneration lacked an out-of-combat gate.

## Fix
Implemented all five Cell design fixes in mods/coop/cellsync*.cpp, mods/coop/cell_rivals.cpp, and mods/coop/cell_rivals_logic.h:
- GD-04: 45 s KO timeout cooldown, 3 HP respawn health, and 80 m rescue distance cap.
- GD-05: Symmetric 1-tier Cell Rivals PvP scale guard with HUD hint.
- GD-24: Per-victim PvP meat limiter (3 -> 1 -> 0 chunks per 60 s window) and shared-pool pickup deduplication.
- GD-25: 5 s out-of-combat gate and 8 m radius for partner proximity regeneration.
- GD-53: Preserve DNA via set_food_preserve_dna on Host food parity updates.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-04, GD-05, GD-24, GD-25, GD-53) verified with dedicated portable unit tests in tests/cell_rivals_tests.cpp and live two-instance Wine lab tests.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts including ASan/TSan/fuzz) + mcp_selftest.py.
- PASS: SPORE-lab cell_coop (out/lab/20261211-193500) and rivals_cell (out/lab/20261211-195738, confirming GD-05 tier guard and GD-24 diminishing meat drops), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
