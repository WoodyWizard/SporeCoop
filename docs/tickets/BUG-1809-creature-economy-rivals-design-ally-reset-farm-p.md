---
id: BUG-1809
title: "Creature economy & Rivals design: Ally reset farm & predator rewards, away-DNA cap, Own-Progress sharing, nest-camp guard, Draft labels, nest eviction, and late-join DNA"
status: fixed
kind: bug
stage: Creature
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-08, GD-09, GD-27, GD-29, GD-53, GD-54, GD-55)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, creature, dna_away, rivals_creature
signature:
docs:
related:
---

## Report
Seven Creature economy and Rivals progression design flaws audited on v0.8.8.1:
1. GD-08: Repeatedly attacking and re-impressing an allied wild species farmed infinite Influence and Chronicle points.
2. GD-09: Away-play DNA had no rate or session cap.
3. GD-27: Own Progress lacked migration and Goal Card sharing parity.
4. GD-29: War nest-camping allowed farming DNA on rival home-family kills and lacked Host anti-extinction parity.
5. GD-53/54/55: Creature Draft labels showed raw IDs, Host nest eviction was asymmetric, and late-joining guests lacked a brain-level DNA floor.

## Root cause
Verified across mods/coop/creature_rivals*.{h,cpp}, mods/coop/dna.cpp, mods/coop/own_progress.cpp, and mods/coop/nest.cpp: Ally/Extinct rewards lacked one-time tracking and impressed-count reset on attack, away DNA had no AwayDnaCap, and nest/late-join paths had Host/Guest asymmetry.

## Fix
Implemented all seven fixes:
- GD-08: One-time Ally/Extinct Influence and Chronicle grants per species, plus unconditional impressed=0 reset on attack.
- GD-09: Added AwayDnaCap (75 DNA/min, 300 DNA max).
- GD-27: Added Own Progress migration and Goal Card sharing.
- GD-29: Added 30 m War nest-camping pause, blocked home-family kill DNA farming, and enforced symmetric Host anti-extinction protection.
- GD-53/54/55: Readable Creature Draft labels, symmetric Host nest eviction block, and brain-level late-join DNA floor.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-08, GD-09, GD-27, GD-29, GD-53..55) verified via unit tests and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab creature, dna_away (out/lab/20261211-193500) and rivals_creature (out/lab/20261211-195738), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
