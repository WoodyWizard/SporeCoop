---
id: BUG-1813
title: "Civ Rivals design: unspawned-site win math, usable global superweapons & narrowed 120m guard, one-time specialty pick, Influence farm caps, and PvP capital building guard"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-14, GD-36, GD-37, GD-38, GD-61)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, rivals_civ, rivals_civ_spec_sw, host_pause_rivals
signature:
docs:
related:
---

## Report
Five Civilization Rivals design flaws audited on v0.8.8.1:
1. GD-14: Stage win counted only already-spawned cities, triggering premature victories while cCivExpansion still had unspawned city sites.
2. GD-36: Global Tier-3 superweapons were hard-blocked whenever any rival capital existed, while the 120 m guard blocked non-hostile abilities.
3. GD-37: Starting Civ specialty pick could be changed repeatedly and was asymmetric for Host vs Guest.
4. GD-38: Trade deliveries, NPC relation resets, and reciprocal ally gifts farmed unlimited Influence.
5. GD-61: PvP raiders could raze all buildings inside a rival's protected capital.

## Root cause
Verified across mods/coop/civ_rivals.cpp and mods/coop/civ_rivals_logic.h: evaluate_stage_win ignored expansion_sites_left in cities_needed_to_win, global superweapons were blocked wholesale rather than protecting capitals inside capture/convert hooks, and Influence triggers lacked cooldowns/high-water marks.

## Fix
Implemented all five Civ Rivals fixes:
- GD-14: Computed need = cities_needed_to_win(total + remaining) and required remaining == 0 for tie-breaker win; added exp_left diagnostic and exp_done test command.
- GD-36: Made Tier-3 global superweapons usable while protecting capitals and non-War cities inside hooks, and restricted the 120 m guard to hostile targeted superweapons.
- GD-37: Enforced one-time starting specialty pick with symmetric Host access.
- GD-38: Added 30 s trade delivery Influence CD, NPC relation high-water mark, and 180 s reciprocal Ally gift block.
- GD-61: Enforced PvP capital 2-building minimum protection.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-14, GD-36..38, GD-61) verified via unit tests and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab rivals_civ_spec_sw, host_pause_rivals (out/lab/20261211-193500) and rivals_civ (out/lab/20261211-195738, verifying GD-14 unspawned-site win hold and GD-41 SmoothOver), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
