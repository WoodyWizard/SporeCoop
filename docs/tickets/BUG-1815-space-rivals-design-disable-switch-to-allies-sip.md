---
id: BUG-1815
title: "Space Rivals design: disable Switch-to-allies siphon, block Allies co-op/Core snipe, War/homeworld gates, colony capture loss, Influence debt/CD, emigration parity & Chronicle"
status: fixed
kind: bug
stage: Space
reported: 2026-12-11
source: Gameplay & Game-Design Swarm Audit v0.8.8.1 (GD-01, GD-16, GD-20, GD-21, GD-22, GD-23, GD-43, GD-48)
role: both
versions: 0.8.8.1
fixed_in: unreleased
branch: main
commits: e2c10d53, cc1b730f
tests: make test, rivals_space, space_rivalry, ui_golden
signature:
docs:
related:
---

## Report
Eight Space Rivals design flaws audited on v0.8.8.1:
1. GD-01: Space Rivals disabled space.allies and space.finale features needed for rival colony mirroring and Core finale.
2. GD-16: Legacy F9 Space [Switch to allies]/[Switch to rivals] button allowed Host budget-siphon loops in Space Rivals and broken half-mode switches mid-session.
3. GD-20: Allies in Space Rivals leaked Together co-op bonuses and allowed Drive-1 Core fly_to sniping.
4. GD-21: Hostile Space world packets lacked War/homeworld gates and broke PvE Grox/pirate targeting.
5. GD-22: War colony captures did not transfer/destroy off-planet colonies cleanly.
6. GD-23: Guest Space Influence buys lacked debt tracking, trade/gift actions lacked 60 s CD, base price was too cheap, and TurnAgainst hit unmet empires.
7. GD-43/48: Space Chronicle lacked colony/ally/war scoring, colony_pack_granted was not persisted, and guest emigration lacked Red spice and Core-distance parity.

## Root cause
Verified across mods/coop/space_ext.cpp, mods/coop/space_rivalry.cpp, mods/coop/space_rivals*.{h,cpp}, mods/coop/space_finale.cpp, and mods/coop/spacecoop.cpp.

## Fix
Implemented all eight Space Rivals fixes:
- GD-01: Enabled space.allies and space.finale in Space Rivals via space_ext::feature_allowed.
- GD-16: Hid and rejected legacy A_RIVALS/A_ALLIES switches whenever unified Rivals manages Space or Space stage mode is locked mid-session.
- GD-20: Blocked Together co-op bonuses and Drive-1 Core fly_to sniping in Space Rivals.
- GD-21: Added War and homeworld protection gates on hostile Space packets while preserving PvE Grox/pirate combat.
- GD-22: Added OP_COLONY_CAPTURED = 7 War colony loss handling and queued off-planet WC_DESTROY_CITY.
- GD-23: Added Guest Influence debt tracking, 60 s trade/gift CD, $50k Space Influence base price, and met-only TurnAgainst.
- GD-43/48: Added Space Chronicle colony/ally/war points, persisted colony_pack_granted, and enforced Red spice and Core-distance emigration parity.

## Verification
- no-fail-run: gameplay/game-design audit cluster (GD-01, GD-16, GD-20..23, GD-43, GD-48) verified via tests/space_rivals_tests.cpp and live two-instance Wine lab runs.
- PASS: make -j$(nproc) all && make -j$(nproc) test (10/10 parts) + mcp_selftest.py.
- PASS: SPORE-lab rivals_space (out/lab/20261211-193500), ui_golden (out/lab/20261211-195834), space_rivalry (out/lab/20261211-200643), 0 faults.

## History
- 2026-12-11: opened from Gameplay & Game-Design Swarm Audit v0.8.8.1 (fe1af7a4).
- 2026-12-11: fixed (e2c10d53, cc1b730f) and verified via full make test (10/10), mcp_selftest.py, and 32/32 live SPORE-lab tests (0 faults).
