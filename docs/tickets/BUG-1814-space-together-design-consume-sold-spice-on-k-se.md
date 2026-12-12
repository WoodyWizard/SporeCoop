---
id: BUG-1814
title: "Space Together design: consume sold spice on K_SELL, Rank-gated Survey contracts, AOE repair/disabled-ship/posse balance, diplomacy/Galactic Code gate, and Staff gift guard"
status: fixed
kind: bug
stage: Space
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-19, GD-45, GD-46, GD-47, GD-62)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, space_coop, space_trade, space_contracts
signature:
docs:
related:
---

## Report
Five Space Together gameplay design flaws audited on v0.8.8.1:
1. GD-19: K_SELL paid 2x export bonus while also duplicating the sold spice into the partner's hold (infinite money print loop) and tracked demand locally instead of globally per planet.
2. GD-45: Co-op Survey contracts bypassed Empire Rank gates, offered free 'Jump there' teleports, ignored per-crew missing tools, and allowed late accept() after S_ACTIVE.
3. GD-46: AOE Repair healed too fast, disabled-ship rescues had no cooldown/damping, and posse counts were uncapped.
4. GD-47: Guests in Space Together could unilaterally trigger Wars, alliance breaks, or Galactic Code violations for the shared empire.
5. GD-62: Staff of Life and tier-3 superweapons could be gifted freely to low-rank partners.

## Root cause
Verified across mods/coop/space_trade.cpp, mods/coop/space_contracts.cpp, mods/coop/spacecoop.cpp, mods/coop/space_diplomacy.cpp, and mods/coop/space_logic.h.

## Fix
Implemented all five Space Together fixes:
- GD-19: Consumed sold spice on K_SELL (no duplication into receiver hold) and tracked colony demand globally per planet.
- GD-45: Rank-gated Survey contracts, removed free 'Jump there' teleport, checked per-crew missing tools, and locked accept() after S_ACTIVE.
- GD-46: Tuned AOE Repair to 7%/s (1 s cadence), added disabled-ship rescue cooldown and damping, and capped posse counts (3/2/2).
- GD-47: Restricted shared-empire War, break, and Galactic Code actions in Space Together to Host.
- GD-62: Restricted Staff of Life gifting and Empire Rank-gated tier-3 superweapon gifting.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-19, GD-45..47, GD-62) verified via tests/space_tests.cpp and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab space_coop, space_contracts (out/lab/20261211-193500) and space_trade (out/lab/20261211-200211, live-verifying GD-19 spice consumption), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
