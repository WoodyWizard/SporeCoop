---
id: BUG-1812
title: "Civ Together design: weighted own-money income & windfalls, Governor role trade/PvE combat, vehicle slot floor, capital ownership, and City Alarm cooldown"
status: fixed
kind: bug
stage: Civ
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-15, GD-39, GD-58, GD-59, GD-60)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, civ_coop, civ_own_money, host_pause_civ
signature:
docs:
related:
---

## Report
Five Civilization Together design flaws audited on v0.8.8.1:
1. GD-15: Civ superweapon votes failed open when vote checks were skipped.
2. GD-39: civ.own_money split city income unweighted, left windfalls 100% on Host, charged newcomers solely to Host, and lacked a player-to-player Sporebucks transfer.
3. GD-58: Trade tick selection was biased and Military role lacked its +25% PvE vehicle combat bonus.
4. GD-59: Vehicle slot caps could lock out partners and gifted capitals lost ownership persistence.
5. GD-60: City Alarm could be spammed outside combat with no cooldown or owner defense boost.

## Root cause
Verified across mods/coop/civ_wallet.cpp, mods/coop/civ_wallet_logic.h, mods/coop/civ_host.cpp, and mods/coop/civ.cpp: passive city income split equally per city ignoring factories/spice, newcomer shares deducted only from Host, and City Alarm lacked combat/CD gates.

## Fix
Implemented all five Civ Together fixes:
- GD-15: Fail-closed Civ superweapon vote enforcement.
- GD-39: Factory+spice weighted civ.own_money income split, equal windfall sharing, proportional newcomer funding across all wallet holders, and K_TRANSFER (Send $500) peer transfers.
- GD-58: Deterministic fair trade_tick, 120 s Civ role change cooldown, and Military +25% PvE vehicle damage bonus.
- GD-59: Vehicle slot floor per player and persistent gifted capital ownership.
- GD-60: 60 s combat-only City Alarm cooldown with +25% owner defense boost.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-15, GD-39, GD-58..60) verified via unit tests in tests/civ_tests.cpp and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab civ_coop, host_pause_civ (out/lab/20261211-193500) and civ_own_money (out/lab/20261211-195738, live-verifying K_TRANSFER), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
