---
id: BUG-2071
title: space: enforce solo Space save isolation (own_world::space_other) across Space sync, colonies, diplomacy, contracts, trade, allies, and squadron
status: fixed
kind: bug
stage: Space
reported: 2026-12-23
source: teamwork-audit-0.8.10
role: both
versions: 0.8.10
fixed_in: 0.8.10.1
branch: main
commits: 3811ba6a
tests: make test
signature:
docs:
related:
---

## Report
A guest loading their own separate Space save while connected to a lobby still exchanged Space world/star/planet/terraforming sync, roster/colony/city layouts, gifts/contracts/allies, and Squadron/puppet fleet sync (because kSpace PlayerState::world carries StarID/PlanetID rather than save CRC), and remained subject to Together-mode guest diplomacy/superweapon/tribute restrictions in their solo save.

## Root cause
Missing own_world::space_other() checks across space_ext.cpp, spacecoop.cpp, spacecoop_terra.cpp, space_planets.cpp, space_map.cpp, space_diplomacy.cpp, space_rivals.cpp, space_contracts.cpp, space_trade.cpp, space_allies.cpp, squadron.cpp, coop.cpp, and puppets.cpp (plus thread-unsafe worker checks).

## Fix
Added space_msg_allowed_in_other_save(), main-thread atomic g_cached_space_other for worker hooks, clean K_GIFT_BACK/trade refusals without item loss, spacemap_allows_roster_and_cities(), space_other parameter on guest_together_diplo_blocked()/guest_together_superweapon_blocked(), and allow_space_fleet_sync()/effective_with_host() across Squadron, coop.cpp, and puppets.cpp.

## Verification
PASS: make test (space_tests all passed, ASan/UBSan/TSan).
no-fail-run: Teamwork audit fixes verified via unit tests and Gate 1/2.

## History
- 2026-12-23: opened and fixed in the post-0.8.10 Teamwork audit pass.
- 2026-12-23: released in 0.8.10.1.
