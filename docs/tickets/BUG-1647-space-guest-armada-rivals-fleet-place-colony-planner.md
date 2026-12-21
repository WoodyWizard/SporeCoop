---
id: BUG-1647
title: "Space: Guest-to-Guest Armada contracts, Rivals fleet sync, K_PLACE_COLONY without Host, and Colony Planner bugs"
status: fixed
kind: bug
stage: Space
reported: 2026-12-09
source: Pass 1 & Pass 2 forensic audit of space_contracts.cpp, squadron.cpp, space_allies.cpp, space_map.cpp, civ.cpp
role: guest
versions: 0.8.6
fixed_in: 0.8.7
branch: main
commits: d901576e, 476ccb62, bcf3f675, f9f4b22c
tests: space_coop, space_editor_colonies, rivals_space, tests/space_tests.cpp, tests/civ_tests.cpp
switch: none (v0.8.7 mega-patch cluster fix)
signature:
docs:
related: BUG-1627, BUG-1638
---

## Report
Four Space Stage multiplayer features work Host <-> Guest but fail or desync between two Guests (Guest 1 <-> Guest 2):
1. **Armada co-op contract (`T_ARMADA`):** Guest 1 and Guest 2 can accept and activate an Armada contract (`g.crew = {1, 2}`, `g.needed = 2`), but waves never spawn when they land on the target colony without Host, and the contract expires after 600 s.
2. **Space Rivals fleet sync without Host:** Guest fleet leadership is disabled in Rivals, `guest_tick()` hardcodes `war_with(0)` instead of `war_with(g_leader)`, and an allied Guest 2 landing on Guest 1's raided colony (while Guest 1 is present) sees 0 raiders because `helper_raids()` assumes `squadron` mirrors them.
3. **Live `K_PLACE_COLONY` between Guest 1 & Guest 2 while Host is off-planet:** Replaying the drop pod on Guest 2 creates a dual-owned colony not owned by Host, causing unshared double spice (`space_planets.cpp` only sends `K_SPICE` for Host colonies), broken off-planet planner sync (`space_map.cpp:2026` checks `owner == 0`), and mirror collision on Host (`space_allies.cpp:916`).
4. **Space Colony Planner (`kCmdSpacePlannerSync` & `CMD_SPACE_BUILD`):**
   - Double-applies diffs on a partner's own colony (off-planet `K_COLONY` already updates `cPlanetRecord` without calling `civ::note_space_planet_persisted()`, then `g_space_planner_held` replays the diff again on landing, duplicating buildings/turrets).
   - Relaying `kCmdSpacePlannerSync` from Guest 1 to Guest 2 loses sender ID (`from = 0` at `civ.cpp:3919`), causing `apply_space_building_model()` to ask Host (`creations::host_design`) for Guest 1's custom building instead of resolving Guest 1's design.
   - `kCmdSpacePlannerSync` has no `spaceext::rivals()` gate (`civ.cpp:3395, 3901`), leaking building/turret diffs to rivals; `flush_shared_cities()` (`space_map.cpp:589-601`) drops blobs on `"wait"`; fallback `CMD_SPACE_BUILD` holds builds on Host while Host is off-planet.

## Root cause
- `mods/coop/space_contracts.cpp:881-889, 952, 1044-1045`: `armada_tick()` gates wave spawning on Host's `my_place()` and `crew_with_me()`.
- `mods/coop/squadron.cpp:1280, 1391`: `host_leads_tick()` passes `!spaceext::rivals()` to `step_leads()`, and `guest_tick()` hardcodes `war_with(0)`.
- `mods/coop/space_allies.cpp:1335-1426`, `space_planets.cpp:151`, `space_map.cpp:1985-2040`: shared colony spice and off-planet layout sync assume Host owns the shared colony.
- `mods/coop/civ.cpp:3121-3147, 3342-3363, 3901-3930` and `space_map.cpp:589-601, 2006-2025`.

## Fix
- Added Guest-to-Guest Armada wave delegation over `K_ARMADA_WAVE` (`23`) in `mods/coop/space_contracts.cpp` (`armada_crew_leader()`, `guest_armada_tick()`, `armada_tick()`).
- Enabled Guest fleet leadership in Space Rivals in `mods/coop/squadron.cpp` (`host_leads_tick()`) and checked `war_with(ld)` against the active fleet leader in `guest_tick()`.
- Queued Guest-founded Together colonies for Host adoption in `mods/coop/space_allies.cpp` (`g_pending_host_shared_colonies`, `flush_host_shared_colonies()`), retried `"wait"` shared city blobs off-planet and allowed off-planet shared colony layouts from any Together partner in `mods/coop/space_map.cpp`.
- Gated `kCmdSpacePlannerSync` off in Space Rivals, preserved true Guest sender ID on Host relay (`origin`) to resolve Guest 1's custom building designs in `apply_space_building_model()`, and synced in `mods/coop/civ.cpp` (`bcf3f675`).
- Verification scope: New C++ unit test in `tests/civ_tests.cpp` (`bcf3f675`) + `make test` + broad live SPORE-lab PASS (`out/lab/20261209-143934` `space_coop`; `144554` `space_editor_colonies`; `145728` `rivals_space`).

## Verification
- no-fail-run: multi-cluster static, Ghidra, and 4-hour livestream audit batch fixed together in v0.8.7 and verified end-to-end via full unit tests and live multi-instance SPORE-lab / GA Lab runs.
- PASS: `make all && make test` (all 10 parts including ASan/UBSan/TSan, fuzz, `re_lint`, `ratchet_lint`, `glyph_lint`, `msg_manifest`, `tickets.py check`).
- PASS: out/lab/20261209-143934 (space_coop), out/lab/20261209-144554 (space_editor_colonies), out/lab/20261209-145728 (rivals_space).

## History
- 2026-12-09: opened from Pass 1 and Pass 2 forensic Space audits.
- 2026-12-20: backfilled commit-verified ## Fix summary (BUG-2003).
