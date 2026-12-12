---
id: BUG-1810
title: "Tribe Together design: healer food cap, persistent ability CDs, real duet multiplier, Chief rescue HP & gift CD, Co-op Epic fairness, pop quota, and shack ownership"
status: fixed
kind: bug
stage: Tribe
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-11, GD-13, GD-30, GD-31, GD-34, GD-56)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, tribe, tribe_duet, tribe_epic, guest_befriend_tribe
signature:
docs:
related:
---

## Report
Six Tribe Together gameplay design flaws audited on v0.8.8.1:
1. GD-11: Healing staff farmed unlimited food even on friendly-fire or near-full-HP citizens.
2. GD-13: Consequence ability cooldowns reset on reconnect, were not shared/scaled in Together mode, and allowed Host chief hijack.
3. GD-30: Duet passively auto-filled social performance bars with zero player notes played.
4. GD-31: Chief rescue lacked owner-keyed tracking, 30% HP floor, i-frames, and combat gift guard.
5. GD-34: Co-op Epic awarded full food to non-participants, lacked party damage cap, and triggered too soon after load.
6. GD-56: Together mode lacked population quota enforcement and tool shack ownership clarity.

## Root cause
Verified across mods/coop/tribe.cpp, mods/coop/tribe_logic.h, and mods/coop/tribe_host.cpp: duet_tick unconditionally added +8%/s regardless of player input, healer food had no patient cooldown or minute cap, and cooldown maps were keyed by transient session id.

## Fix
Implemented all six Tribe Together fixes:
- GD-11: Added HealerFoodLimiter (target >=25% missing HP, no friendly-fire, 35 s per-patient CD, +20 food/min cap).
- GD-13: Keyed ConsCooldowns by stable player key, added scaled shared Together CD, and blocked Host chief hijack.
- GD-30: Replaced passive duet auto-fill with +35% bonus strictly on real positive note progress delta.
- GD-31: Owner-keyed Chief rescue with 30% HP floor, 1.5 s invulnerability frames, and combat gift guard.
- GD-34: Co-op Epic >=20%/10% damage participation gate, 1.25x party damage cap, and 300 s save/load spawn delay.
- GD-56: Together population quota and tool shack ownership enforcement.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-11, GD-13, GD-30, GD-31, GD-34, GD-56) verified via unit tests and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab tribe, tribe_epic (out/lab/20261211-193500), tribe_duet (out/lab/20261211-200438, real notes + 33 active duet ticks), guest_befriend_tribe (out/lab/20261211-200643), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
